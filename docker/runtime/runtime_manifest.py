# SPDX-License-Identifier: GPL-3.0-or-later
"""File manifests of the PS5Steam runtime package (docs/RUNTIME_BUILD.md).

One format for every tree the console checks before it uses it:

    {"format": "ps5steam-runtime/1", "version": "<version>",
     "capabilities": ["return", ...],          (runtime manifest only)
     "files": [{"path": "<relative>", "sha256": "<64 hex>", "exec": false,
                "size": <bytes>}, ...],
     "dirs": ["<relative>", ...], ...}

- the prospero-win folder: pw-<version>/ps5pcgl-runtime.json (from 0.2.0-ps5pcgl.37;
  /data/homebrew/PPSA99995/ps5steam-runtime.json and pw-0.2.0-ps5steam.N before: manifest_name)
  (src/runtime_prospero.h RUNTIME_MANIFEST_NAME, runtime_check);
- the Wine prefix template: <template dir>/template.json
  (RUNTIME_TEMPLATE_MANIFEST, runtime_prefix_prepare);
- the gbe_fork DLLs: <gbe dir>/gbe.json.

The console parser (src/runtime_prospero.c runtime_manifest_parse,
safe_relative) accepts exactly: version 1..31 characters [A-Za-z0-9._+-];
path 1..512 bytes of printable ASCII (0x20..0x7e) without the characters
Windows refuses in names (\\ : * ? " < > |), relative, no empty, "." or ".."
component, no component starting or ending with a space - so a Wine prefix's
"Program Files (x86)" is fine; sha256 64 lower-case hex digits; exec a JSON
boolean; size an unsigned integer; at most 65 536 files and 8 MiB of JSON. One
refused entry makes the console refuse the whole manifest, so
check_document() applies the same rules here (plus: no two paths equal
ignoring case) and a package is refused on the build machine, not on the
console. Extra keys are ignored by the console.

Used by scripts/runtime_build.py (host) and docker/runtime/make_template.py
(inside the template container), standard library only.
"""
from __future__ import annotations

import hashlib
import json
import os
import re
import stat
import zipfile
from pathlib import Path

FORMAT = "ps5steam-runtime/1"
MANIFEST_LIMIT = 8 * 1024 * 1024
FILES_LIMIT = 65536
PATH_LIMIT = 512
VERSION_LIMIT = 31
# Capability names src/runtime_prospero.c knows (runtime_capability_bit).
# wine_debug: [debug] winedebug. The app implies it for runtime versions 0.2.0 / 0.2.0-* (the title's own key since
# v0.2.0, src/runtime_prospero.c runtime_version_capabilities); a runtime of another version declares it.
# Since 0.2.0-ps5steam.4: deadzone ([input] stick_deadzone, trigger_deadzone, rumble; fork 0011/0012), media
# (winegstreamer/winedmo on FFmpeg + <runtime>/prefix-media.reg; fork 0006-0008), dotnet (<runtime>/prefix-dotnet.reg,
# winemono-support's .NET registry), vkd3d (VKD3D-Proton in the template: graphics = d3d12).
# Since 0.2.0-ps5steam.6: mouse_wheel ([input] <button> = mouse_x1, mouse_x2, mouse_wheel_up/_down/_left/_right; fork 0021).
CAPABILITIES = ("return", "exit", "stick_keys", "dualsense", "menu", "library128", "vkd3d", "hud", "deadzone", "media",
                "dotnet", "wine_debug", "ds_extras", "ds_summary", "input_switch", "mouse_wheel", "amd_ags", "vkd3d_env",
                # 0.2.0-ps5steam.19 (fork 0054): [guard], [audio] speakers, [display] refresh = 120
                "memory_guard", "audio_surround", "refresh_120",
                # 0.2.0-ps5steam.19 (fork 0055): [input] players = 2-4, [input] mode = playstation (Wine 1081)
                "players4", "pad_playstation",
                # 0.2.0-ps5steam.19 (fork 0056): [overlay] menu, the in-game menu on Options + Create (Wine 1082)
                "overlay",
                # 0.2.0-ps5steam.19 (fork 0057): [prefix] base, read-only Windows base layers of a thin prefix (Wine 1083)
                "base_layers",
                # 0.2.0-ps5steam.20 (fork 0058): [stall] text_<key>, the stall overlay's words in the launcher's language
                "stall_text",
                # 0.2.0-ps5steam.20 (fork 0059): [url] open, a game's web address as a QR code (Wine 1084)
                "url_open",
                # 0.2.0-ps5steam.21 (fork 0062): PW_CHROMIUM_MEMORY=1, Chromium's decommit clear and commit limit (Wine
                # 1089/1090), which the app sets for NW.js games; (fork 0072): [debug] env LC_ALL, the game's locale
                "chromium_memory", "game_locale",
                # 0.2.0-ps5steam.23 (fork 0074, PEERS 27): [debug] env WINE_D3D_CONFIG, wined3d's renderer=vulkan|gl|no3d,
                # VideoMemorySize and csmt for one game (Wine 1122/1123 act under renderer=vulkan); app bit 30
                "wine_d3d_config",
                # 0.2.0-ps5steam.23 (PEERS C37, component dxvk3): <title>/dxvk3/{x64,x86}, DXVK 3.1.1 for a game whose
                # profile asks for it (src/dxvk_select.c copies it into the prefix; the template keeps DXVK 2.6.2)
                "dxvk3",
                # 0.2.0-ps5steam.23 (PEERS C39, fork children patches, Wine 1155-1162): [debug] env PW_CHILDREN=1, programs
                # a game starts run as processes of their own (pw_child.elf through elfldr); app bit 29
                "child_processes",
                # .40: [hud] size = 3 and [stall] text_hint. Separate flags in the app.
                "hud_xl", "stall_hint", "pad_switch",
                # .45: 0164 (Wine 1307), 0165 (required Steam host). Separate flags in RuntimeInfo.
                "debug_registers", "steam_online")
# src/runtime_prospero.c safe_relative: printable ASCII minus \ : * ? " < > |
PATH_CHARS = re.compile(r'^[^\x00-\x1f\x7f-\U0010ffff\\:*?"<>|]+$')
VERSION_CHARS = re.compile(r"^[A-Za-z0-9._+-]+$")
SHA256 = re.compile(r"^[0-9a-f]{64}$")
# Placeholder that keeps an empty directory in a tree the console copies file
# by file (runtime_prefix_prepare creates only the parents of files).
KEEP = ".ps5steam-keep"
# A fixed timestamp for every zip entry: same input, same archive bytes.
ZIP_EPOCH = (1980, 1, 1, 0, 0, 0)
CHUNK = 1 << 20


class ManifestError(Exception):
    pass


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with Path(path).open("rb") as handle:
        for block in iter(lambda: handle.read(CHUNK), b""):
            digest.update(block)
    return digest.hexdigest()


def path_problem(path: str) -> str | None:
    """Why the console would refuse this relative path, or None."""
    if not isinstance(path, str) or not path:
        return "empty"
    if len(path) > PATH_LIMIT:
        return "longer than 512"
    if path.startswith("/") or path.endswith("/"):
        return "absolute or trailing slash"
    if not PATH_CHARS.match(path):
        bad = sorted({c for c in path if not PATH_CHARS.match(c)})
        return "characters " + "".join(bad)
    for part in path.split("/"):
        if part in ("", ".", ".."):
            return "empty, . or .. component"
        if part[0] == " " or part[-1] == " ":
            return "component starts or ends with a space"
    return None


def zip_name_problem(name: str) -> str | None:
    """A member name an unzip on the console may write without escaping its
    target folder: relative, "/" separated, no empty, "." or ".." part, no
    backslash or control character. (Looser than path_problem: a template
    may hold "Program Files (x86)".)"""
    if not name or name.startswith("/") or name.endswith("/"):
        return "empty, absolute or a folder"
    if "\\" in name or any(ord(c) < 32 or ord(c) == 127 for c in name):
        return "backslash or control character"
    if any(part in ("", ".", "..") for part in name.split("/")):
        return "empty, . or .. component"
    return None


def version_ok(version: str) -> bool:
    return isinstance(version, str) and 0 < len(version) <= VERSION_LIMIT and bool(VERSION_CHARS.match(version))


# ---- runtime names (docs/REBRAND.md): the public names follow the version's family -----------------------------------
# Published releases up to 0.2.0-ps5steam.36 keep the old family; from 0.2.0-ps5pcgl.37 on the version, its manifest
# (<family>-runtime.json), the template build's zip (<family>-template-<v>.zip) and that zip's root (<family>/) say
# ps5pcgl. Any other version (the upstream release "0.2.0") keeps the old names. Both families are read everywhere.
OLD_FAMILY, FAMILY = "ps5steam", "ps5pcgl"
FAMILY_RE = re.compile(r"^(?P<upstream>.+)-(?P<family>ps5steam|ps5pcgl)\.(?P<n>[1-9][0-9]*)$")
MANIFEST_NAMES = (f"{FAMILY}-runtime.json", f"{OLD_FAMILY}-runtime.json")   # src/runtime_prospero.h, new name first
ZIP_ROOTS = (f"{OLD_FAMILY}/", "ps5pcgamelauncher/", f"{FAMILY}/")          # template/gbe zip roots of every build


def runtime_family(version: str) -> str:
    m = FAMILY_RE.match(version) if isinstance(version, str) else None
    return m["family"] if m else OLD_FAMILY


def manifest_name(version: str) -> str:
    """The runtime manifest of version: ps5pcgl-runtime.json from 0.2.0-ps5pcgl.37, ps5steam-runtime.json before."""
    return f"{runtime_family(version)}-runtime.json"


def zip_root(version: str) -> str:
    return f"{runtime_family(version)}/"


def template_zip_name(version: str) -> str:
    """The template build's zip of version (.toolchain/runtime/template-build), rooted at zip_root(version)."""
    return f"{runtime_family(version)}-template-{version}.zip"


def version_key(version: str) -> tuple[str, int]:
    """(upstream, n) of <upstream>-ps5steam.<n> / <upstream>-ps5pcgl.<n>: the order of releases across both families
    (0.2.0-ps5pcgl.37 follows 0.2.0-ps5steam.36). ValueError for another version."""
    m = FAMILY_RE.match(version) if isinstance(version, str) else None
    if not m:
        raise ValueError(f"runtime version {version!r} is not <upstream>-ps5pcgl.<n> (or the old -ps5steam.<n>)")
    return m["upstream"], int(m["n"])


def check_document(doc: dict, *, require_format: bool = True) -> list[str]:
    """Every problem the console parser (or our own invariants) would find."""
    problems: list[str] = []
    if not isinstance(doc, dict):
        return ["not an object"]
    if require_format and doc.get("format") != FORMAT:
        problems.append(f"format is not {FORMAT}")
    if not version_ok(doc.get("version")):
        problems.append("version: 1..31 characters [A-Za-z0-9._+-]")
    caps = doc.get("capabilities", [])
    if not isinstance(caps, list) or any(c not in CAPABILITIES for c in caps) or len(set(caps)) != len(caps):
        problems.append(f"capabilities must be distinct names from {CAPABILITIES}")
    files = doc.get("files")
    if not isinstance(files, list):
        return problems + ["files is not a list"]
    if len(files) > FILES_LIMIT:
        problems.append(f"more than {FILES_LIMIT} files")
    seen: dict[str, str] = {}
    for index, entry in enumerate(files):
        where = f"files[{index}]"
        if not isinstance(entry, dict):
            problems.append(f"{where}: not an object")
            continue
        path = entry.get("path")
        why = path_problem(path) if isinstance(path, str) else "missing"
        if why:
            problems.append(f"{where} {path!r}: path {why}")
        elif path.lower() in seen:
            # exFAT and Windows fold case: two names that differ only in case
            # are one file there.
            problems.append(f"{where} {path!r}: duplicate of {seen[path.lower()]!r} ignoring case")
        else:
            seen[path.lower()] = path
        if not isinstance(entry.get("sha256"), str) or not SHA256.match(entry["sha256"]):
            problems.append(f"{where}: sha256 must be 64 lower-case hex digits")
        if "exec" in entry and not isinstance(entry["exec"], bool):
            problems.append(f"{where}: exec must be true or false")
        if "size" in entry and (not isinstance(entry["size"], int) or isinstance(entry["size"], bool) or entry["size"] < 0):
            problems.append(f"{where}: size must be an unsigned integer")
    for directory in doc.get("dirs", []):
        why = path_problem(directory)
        if why:
            problems.append(f"dirs {directory!r}: path {why}")
    if len(dumps(doc).encode()) > MANIFEST_LIMIT:
        problems.append("manifest larger than 8 MiB")
    return problems


def scan(root: Path, *, exclude: set[str] = frozenset(), exec_paths=None) -> tuple[list[dict], list[str]]:
    """Files (sorted by path) and directories of a tree, without following
    links. A symbolic link or special file is an error: the console copies
    plain files only. exec_paths(path, mode) decides the exec flag (default:
    any execute bit)."""
    root = Path(root)
    files, dirs = [], []
    for current, subdirs, names in os.walk(root, followlinks=False):
        subdirs.sort()
        rel_dir = os.path.relpath(current, root)
        rel_dir = "" if rel_dir == "." else rel_dir.replace(os.sep, "/")
        if rel_dir:
            dirs.append(rel_dir)
        for name in sorted(names) + [d for d in subdirs if os.path.islink(os.path.join(current, d))]:
            rel = f"{rel_dir}/{name}" if rel_dir else name
            if rel in exclude:
                continue
            full = os.path.join(current, name)
            info = os.lstat(full)
            if stat.S_ISLNK(info.st_mode) or not stat.S_ISREG(info.st_mode):
                raise ManifestError(f"{rel}: not a regular file (links and devices cannot be copied on the console)")
            executable = exec_paths(rel, info.st_mode) if exec_paths else bool(info.st_mode & 0o111)
            files.append({"path": rel, "sha256": sha256_file(Path(full)), "exec": bool(executable),
                          "size": info.st_size})
    files.sort(key=lambda e: e["path"].encode())
    dirs.sort(key=lambda d: d.encode())
    return files, dirs


def document(version: str, files: list[dict], *, dirs: list[str] | None = None,
             capabilities: list[str] | None = None, extra: dict | None = None) -> dict:
    doc: dict = {"format": FORMAT, "version": version}
    if capabilities is not None:
        doc["capabilities"] = list(capabilities)
    doc.update(extra or {})
    doc["files"] = files
    if dirs is not None:
        doc["dirs"] = dirs
    return doc


def dumps(doc: dict) -> str:
    """Stable text: header keys first, then one file per line (diffable)."""
    head = {k: v for k, v in doc.items() if k not in ("files", "dirs")}
    lines = ["{"]
    for key, value in head.items():
        lines.append(f"  {json.dumps(key)}: {json.dumps(value, sort_keys=True, ensure_ascii=True)},")
    files = doc.get("files", [])
    lines.append('  "files": [')
    for i, entry in enumerate(files):
        lines.append("    " + json.dumps(entry, sort_keys=True, ensure_ascii=True) + ("," if i + 1 < len(files) else ""))
    if "dirs" in doc:
        lines.append("  ],")
        lines.append('  "dirs": [')
        dirs = doc["dirs"]
        for i, directory in enumerate(dirs):
            lines.append("    " + json.dumps(directory, ensure_ascii=True) + ("," if i + 1 < len(dirs) else ""))
    lines.append("  ]")
    lines.append("}")
    return "\n".join(lines) + "\n"


def write_text_atomic(path: Path, text: str) -> None:
    path = Path(path)
    temporary = path.with_name(path.name + ".part")
    try:
        with temporary.open("w", encoding="ascii") as handle:
            handle.write(text)
            handle.flush()
            os.fsync(handle.fileno())
        os.replace(temporary, path)
    except BaseException:
        temporary.unlink(missing_ok=True)
        raise


def write_zip(out: Path, members: list[tuple[str, Path, int]], *, compress: bool = True) -> str:
    """A reproducible zip: members (archive name, source file, mode) sorted
    by name, fixed timestamps, Unix modes kept. Written beside out and
    renamed in; returns its SHA-256."""
    out = Path(out)
    names = [m[0] for m in members]
    if len(set(names)) != len(names):
        raise ManifestError("duplicate zip member")
    temporary = out.with_name(out.name + ".part")
    method = zipfile.ZIP_DEFLATED if compress else zipfile.ZIP_STORED
    try:
        with zipfile.ZipFile(temporary, "w", compression=method, compresslevel=6 if compress else None,
                             allowZip64=True) as archive:
            for name, source, mode in sorted(members, key=lambda m: m[0].encode()):
                if zip_name_problem(name):
                    raise ManifestError(f"zip member {name!r}: {zip_name_problem(name)}")
                info = zipfile.ZipInfo(name, ZIP_EPOCH)
                info.create_system = 3                      # Unix: the modes below are honoured
                info.external_attr = ((stat.S_IFREG | (mode & 0o7777)) << 16)
                info.compress_type = method
                big = Path(source).stat().st_size >= 0x7FFFFFFF
                with Path(source).open("rb") as handle, archive.open(info, "w", force_zip64=big) as target:
                    for block in iter(lambda: handle.read(CHUNK), b""):
                        target.write(block)
        os.replace(temporary, out)
    except BaseException:
        temporary.unlink(missing_ok=True)       # an interrupted archive never looks complete
        raise
    return sha256_file(out)
