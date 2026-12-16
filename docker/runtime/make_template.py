#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Make the Wine prefix template the console copies for every game.

Runs inside docker/runtime/Dockerfile.wine (build-template.sh), never on the
console: a PS5 title cannot run wineboot (prospero-win patch 0550) or make
symbolic links, and the prefix must come from the same Wine revision and
patch series as the runtime (prospero-win tools/build_host_wine.sh).

  make_template.py prefix --wine W --release-zip Z --dxvk T --dxvk-version V --out DIR
      wineboot --init as the Unix user "prospero" (the console's Windows user,
      prospero-win native/wine64_main.c), a check that its 32-bit step ran
      (syswow64 and the registry's 32-bit view; with the cross-built Wine
      under Rosetta that step runs through the DBT, build-host-dbt.sh), then
      the console's form of the prefix, as prospero-win tools/pw_prefix.py
      pushes it:
        - links out of the prefix (Desktop, Documents, ... into $HOME) become
          empty folders; the user's AppData/Documents/Saved Games exist;
        - links inside it (dosdevices c: and z:) become dosdevices/.pw-symlinks
          ("NAME<TAB>TARGET" lines, prospero-win wine/ps5/pw_wine_cwd.h);
        - system.reg's WoW64 CPU (Wow64\\x86 default) is wowprospero.dll, and
          drive_c/windows/system32/wowprospero.dll comes from the runtime
          release (prospero-win v0.2.0 win/wine/lib/wine/x86_64-windows);
        - DXVK (d3d8, d3d9, d3d10core, d3d11, dxgi) in system32 (x64) and
          syswow64 (x32), WITHOUT a registry override: a profile that wants
          DXVK names them in dll_overrides (=n), every other game keeps Wine's
          builtin Direct3D;
        - since runtime 0.2.0-ps5steam.4, with --overlay/--registry: the
          overlay's files (drive_c/windows/...: VKD3D-Proton's d3d12/d3d12core,
          winegstreamer.dll, Microsoft.NET of winemono-support) copied in, and
          each registry fragment (prefix-media.reg, prefix-dotnet.reg: Wine's
          own registry text relative to HKLM) merged into system.reg the way
          the app merges it into older prefixes (src/runtime_prospero.c
          runtime_prefix_registry: same keys replaced, HKLM\\System left out);
        - empty folders get a .ps5steam-keep file (the console copies files).
  make_template.py export --prefix DIR --version V ... --out OUT
      template.json (docker/runtime/runtime_manifest.py format) beside the
      tree, <family>-template-<V>.zip whose root is the /data partition
      (<family>/runtime/template/<V>/...: ps5pcgl from 0.2.0-ps5pcgl.37, ps5steam
      before; runtime_manifest.zip_root), files.txt, SHA256SUMS,
      path-report.json (problems the console parser would refuse - any one
      stops the export - and the characters beyond [A-Za-z0-9/._+ -]).

The template carries no stamp: runtime_prefix_prepare (src/runtime_prospero.c)
writes drive_c/.ps5steam-template itself after a complete copy.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import runtime_manifest as rm  # noqa: E402

USER = "prospero"
USER_DIRS = ("AppData/Local/Temp", "AppData/LocalLow", "AppData/Roaming", "Desktop", "Documents", "Saved Games")
LINK_TABLE = ".pw-symlinks"
CPU_KEY = b"[Software\\\\Microsoft\\\\Wow64\\\\x86]"
PC_CPU, CONSOLE_CPU = b'@="wow64cpu.dll"', b'@="wowprospero.dll"'
DXVK_DLLS = ("d3d8", "d3d9", "d3d10core", "d3d11", "dxgi")
RELEASE_CPU_DLL = "PPSA99995/win/wine/lib/wine/x86_64-windows/wowprospero.dll"
STAMP = "drive_c/.ps5steam-template"
SKIP = {".wineserver", ".update-timestamp"}
# Made only by wineboot's 32-bit step (wine.inf BaseWow64Install).
WOW64_FILES = ("kernel32.dll", "ntdll.dll", "user32.dll", "rundll32.exe", "msvcrt.dll")
WOW64_KEY = b"[Software\\\\Wow6432Node\\\\Microsoft\\\\Windows\\\\CurrentVersion]"
# Characters beyond these in a template path are legal on the console (the
# report lists them for review: "Program Files (x86)" brings "(" and ")").
PLAIN_PATH = re.compile(r"^[A-Za-z0-9/._+ -]+$")


def log(message: str) -> None:
    print(f"make_template: {message}", flush=True)


def run(command: list, env: dict, timeout: int = 3600) -> None:
    log("run " + " ".join(str(c) for c in command))
    try:
        result = subprocess.run([str(c) for c in command], env=env, timeout=timeout)
    except subprocess.TimeoutExpired:
        raise SystemExit(f"{command[0]} did not finish in {timeout} s") from None
    if result.returncode:
        raise SystemExit(f"{command[0]} exited with {result.returncode}")


def check_wow64(prefix: Path) -> None:
    """wineboot's 32-bit step (rundll32 Wow64Install, a 32-bit process) ran:
    it alone fills syswow64 and the registry's 32-bit view. Under an x86-64
    emulator without 32-bit mode it fails silently unless the WoW64 CPU is
    the DBT (build-host-dbt.sh)."""
    syswow64 = prefix / "drive_c/windows/syswow64"
    missing = [name for name in WOW64_FILES if not (syswow64 / name).is_file()]
    if missing:
        raise SystemExit("wineboot's 32-bit setup did not run: syswow64 lacks " + ", ".join(missing))
    if WOW64_KEY not in (prefix / "system.reg").read_bytes():
        raise SystemExit("wineboot's 32-bit setup did not run: no 32-bit CurrentVersion key in system.reg")


def wine_env(prefix: Path) -> dict:
    env = {k: v for k, v in os.environ.items() if k in ("PATH", "LANG", "HOME")}
    env.update(USER=USER, LOGNAME=USER, WINEPREFIX=str(prefix), WINEARCH="win64", WINEDEBUG="-all",
               # As pw_install.py's create_prefix without Gecko or Mono; no
               # menu entries; no display (the template is made headless).
               WINEDLLOVERRIDES="winemenubuilder.exe=d;mshtml=;mscoree=")
    env.pop("DISPLAY", None)
    return env


def replace_outside_links(prefix: Path) -> list[str]:
    """Links leaving the prefix: a file is copied in, a folder becomes empty."""
    changed, root = [], prefix.resolve()
    for current, dirs, files in os.walk(prefix):
        for name in dirs + files:
            path = Path(current) / name
            if not path.is_symlink():
                continue
            target = os.readlink(path)
            inside = target == "/" or (not target.startswith("/") and (path.parent / target).resolve().is_relative_to(root))
            if inside:
                continue
            if target.startswith("/dev"):
                path.unlink()                   # serial/parallel ports: nothing on a console
            elif path.is_file():
                data = path.read_bytes()
                path.unlink()
                path.write_bytes(data)
            else:
                path.unlink()
                path.mkdir()
            changed.append(str(path.relative_to(prefix)))
    return changed


def links_to_tables(prefix: Path) -> dict[str, dict[str, str]]:
    """Links that stay inside the prefix -> per-folder .pw-symlinks tables."""
    tables: dict[str, dict[str, str]] = {}
    for current, dirs, files in os.walk(prefix):
        for name in sorted(dirs + files):
            path = Path(current) / name
            if path.is_symlink():
                rel = os.path.relpath(current, prefix)
                tables.setdefault("" if rel == "." else rel, {})[name] = os.readlink(path)
                path.unlink()
    for folder, links in tables.items():
        (prefix / folder / LINK_TABLE).write_text("".join(f"{n}\t{t}\n" for n, t in sorted(links.items())))
    return tables


def console_cpu(prefix: Path) -> bool:
    reg = prefix / "system.reg"
    data = reg.read_bytes()
    start = data.find(CPU_KEY)
    if start < 0:
        return False
    end = data.find(b"\n[", start + 1)
    end = len(data) if end < 0 else end
    section = data[start:end]
    if PC_CPU not in section:
        return CONSOLE_CPU in section
    reg.write_bytes(data[:start] + section.replace(PC_CPU, CONSOLE_CPU) + data[end:])
    return True


REG_HEADER = b"WINE REGISTRY Version 2"


def _reg_lines(data: bytes) -> list[bytes]:
    return data.splitlines(keepends=True)


def _reg_key(line: bytes) -> bytes | None:
    """Key of a section header "[name] time" (lower case: Wine's keys are case-insensitive), or None."""
    text = line.rstrip(b"\r\n")
    if len(text) < 3 or text[:1] != b"[":
        return None
    end = text.rfind(b"]")
    return text[1:end].lower() if end > 1 else None


def registry_fragment(data: bytes) -> list[tuple[bytes, bytes]]:
    """(key, section text) of a fragment in Wine's registry format, HKLM\\System sections left out; the
    checks of runtime_prefix_registry (no NUL, no UTF-16, no regedit header, only comments or Wine's header
    before the first section, at least one section kept)."""
    if not data or b"\0" in data or data[:2] == b"\xff\xfe" or data.startswith((b"REGEDIT", b"Windows Registry Editor")):
        raise ValueError("not Wine registry text")
    sections, key, lines = [], None, []
    for line in _reg_lines(data):
        k = _reg_key(line)
        if k is not None:
            if key is not None:
                sections.append((key, b"".join(lines)))
            key, lines = k, [line]
        elif key is None:
            if line.strip() and not line.startswith((b";", b"#", REG_HEADER)):
                raise ValueError("text before the first section")
        else:
            lines.append(line)
    if key is not None:
        sections.append((key, b"".join(lines)))
    kept = [(k, s.rstrip(b"\r\n") + b"\n") for k, s in sections if not k.startswith(b"system\\\\")]
    if not kept:
        raise ValueError("no section to merge")
    return kept


def merge_registry(hive: bytes, fragment: bytes) -> bytes:
    """system.reg with the fragment's sections replacing the same keys, then appended (blank line between)."""
    if not hive.startswith(REG_HEADER) or b"\0" in hive:
        raise ValueError("not a Wine hive")
    sections = registry_fragment(fragment)
    keys = {k for k, _ in sections}
    out, skip = [], False
    for line in _reg_lines(hive):
        k = _reg_key(line)
        if k is not None:
            skip = k in keys
        if not skip:
            out.append(line)
    text = b"".join(out).rstrip(b"\n") + b"\n"
    return text + b"".join(b"\n" + s for _, s in sections)


_FONT_VALUE = re.compile(rb'(?m)^("(?:[^"\\\r\n]|\\.)*"|@)=((?:[^\r\n]*\\\r?\n)*[^\r\n]*)\r?$')
_FONT_LINK = b"software\\\\microsoft\\\\windows nt\\\\currentversion\\\\fontlink\\\\systemlink"


def _append_font_link(old: re.Match[bytes], new: re.Match[bytes]) -> bytes:
    """Append the fragment's single link to Wine's string-form REG_MULTI_SZ."""
    prefix = b'str(7):"'
    old_value, new_value = old[2], new[2]
    if not all(value.startswith(prefix) and value.endswith(b'"') for value in (old_value, new_value)):
        raise ValueError(f"{old[1]!r}: expected a string-form font link")
    existing = old_value[len(prefix):-1].split(br"\0")
    added = new_value[len(prefix):-1].split(br"\0")
    if len(added) != 2 or not added[0] or added[1] or existing[-1]:
        raise ValueError(f"{old[1]!r}: malformed font links")
    if added[0].lower() in (entry.lower() for entry in existing):
        return old[0]
    links = br"\0".join([*existing[:-1], added[0], b""])
    return old[1] + b"=" + prefix + links + b'"'


def merge_cjk_registry(hive: bytes, fragment: bytes) -> bytes:
    """Overlay CJK values without replacing unrelated font registrations or substitutes."""
    sections = dict(registry_fragment(hive))
    merged = []
    for key, update in registry_fragment(fragment):
        if key in sections:
            values = {match[1].lower(): match for match in _FONT_VALUE.finditer(update)}

            def replace(old: re.Match[bytes]) -> bytes:
                new = values.pop(old[1].lower(), None)
                if new is None:
                    return old[0]
                return _append_font_link(old, new) if key == _FONT_LINK else new[0]

            update = _FONT_VALUE.sub(replace, sections[key])
            update += b"".join(new[0] + b"\n" for new in values.values())
        merged.append(update)
    return merge_registry(hive, b"\n".join(merged))


def apply_overlay(prefix: Path, overlay: Path | None, registries: list[Path],
                  user_registries: list[Path] | None = None) -> list[str]:
    """Copy the overlay tree's files into the prefix (replacing same paths), merge each registry fragment into
    system.reg and each user registry fragment (0.2.0-ps5steam.19: prefix-fonts.reg) into user.reg. Returns the
    prefix paths the overlay wrote."""
    written = []
    if overlay:
        for current, dirs, files in os.walk(overlay):
            dirs.sort()
            for name in sorted(files):
                source = Path(current) / name
                rel = source.relative_to(overlay).as_posix()
                if source.is_symlink() or rm.path_problem(rel) or not rel.startswith("drive_c/"):
                    raise SystemExit(f"overlay file {rel} is not a plain file under drive_c/")
                target = prefix / rel
                target.parent.mkdir(parents=True, exist_ok=True)
                if target.is_symlink() or target.is_dir():
                    raise SystemExit(f"overlay file {rel} would replace a link or folder")
                shutil.copyfile(source, target)
                written.append(rel)
    hive = prefix / "system.reg"
    for fragment in registries:
        merge = merge_cjk_registry if Path(fragment).name == "prefix-cjk.reg" else merge_registry
        hive.write_bytes(merge(hive.read_bytes(), Path(fragment).read_bytes()))
        log(f"registry {Path(fragment).name} merged into system.reg")
    user_hive = prefix / "user.reg"
    for fragment in user_registries or []:
        user_hive.write_bytes(merge_registry(user_hive.read_bytes(), Path(fragment).read_bytes()))
        log(f"registry {Path(fragment).name} merged into user.reg")
    return written


def make_prefix(args: argparse.Namespace) -> None:
    out = Path(args.out)
    if out.exists():
        shutil.rmtree(out)
    out.parent.mkdir(parents=True, exist_ok=True)
    wine = Path(args.wine)
    env = wine_env(out)
    run([wine, "wineboot", "--init"], env)
    run([wine.parent / "wineserver", "-w"], env)
    if not (out / "system.reg").is_file() or not (out / "drive_c/windows/system32").is_dir():
        raise SystemExit("wineboot did not create a prefix")
    check_wow64(out)
    finish_prefix(out, Path(args.release_zip), Path(args.dxvk), args.dxvk_version,
                  overlay=Path(args.overlay) if args.overlay else None, registries=[Path(r) for r in args.registry or []])


def finish_prefix(out: Path, release_zip: Path, dxvk_archive: Path, dxvk_version: str, *,
                  overlay: Path | None = None, registries: list[Path] | None = None) -> None:
    """The console's form of a prefix wineboot has just made (see the module
    docstring); everything here is plain file work, tested on a PC."""
    users = out / "drive_c/users"
    if not (users / USER).is_dir():
        raise SystemExit(f"the prefix has no drive_c/users/{USER}: wineboot did not run as {USER}")
    for other in sorted(p.name for p in users.iterdir()):
        if other not in (USER, "Public"):
            raise SystemExit(f"unexpected Windows user folder {other}")
    for line in replace_outside_links(out):
        log(f"{line}: link out of the prefix replaced")
    for sub in USER_DIRS:
        (users / USER / sub).mkdir(parents=True, exist_ok=True)
    tables = links_to_tables(out)
    log(f"link tables: {json.dumps(tables, sort_keys=True)}")
    if tables.get("dosdevices", {}).get("c:") != "../drive_c" or tables.get("dosdevices", {}).get("z:") != "/":
        raise SystemExit("dosdevices lacks c: -> ../drive_c or z: -> /")
    if not console_cpu(out):
        raise SystemExit("system.reg has no Wow64\\x86 CPU key to point at wowprospero.dll")
    with zipfile.ZipFile(release_zip) as release:
        (out / "drive_c/windows/system32/wowprospero.dll").write_bytes(release.read(RELEASE_CPU_DLL))
    with tarfile.open(dxvk_archive) as dxvk:
        for bits, folder in (("x64", "system32"), ("x32", "syswow64")):
            for dll in DXVK_DLLS:
                member = dxvk.extractfile(f"dxvk-{dxvk_version}/{bits}/{dll}.dll")
                if member is None:
                    raise SystemExit(f"DXVK archive lacks {bits}/{dll}.dll")
                (out / "drive_c/windows" / folder / f"{dll}.dll").write_bytes(member.read())
    for rel in apply_overlay(out, overlay, list(registries or [])):
        log(f"{rel}: from the overlay")
    for name in SKIP:
        if (out / name).exists():
            (out / name).unlink()
    if (out / STAMP).exists():
        (out / STAMP).unlink()
    empty = 0
    for current, dirs, files in os.walk(out):
        if not dirs and not files:
            (Path(current) / rm.KEEP).write_bytes(b"")
            empty += 1
    log(f"prefix ready: {out} ({empty} empty folders kept)")


def export(args: argparse.Namespace) -> None:
    prefix, out = Path(args.prefix), Path(args.out)
    if not rm.version_ok(args.version):
        raise SystemExit(f"bad template version {args.version}")
    out.mkdir(parents=True, exist_ok=True)
    files, dirs = rm.scan(prefix, exec_paths=lambda path, mode: False)
    if any(f["path"] == STAMP for f in files):
        raise SystemExit("the template must not carry the prefix stamp")
    doc = rm.document(args.version, files, dirs=dirs, extra={
        "kind": "wine-prefix-template",
        "wine_commit": args.wine_commit, "prospero_win_commit": args.pw_commit,
        "dxvk": args.dxvk_version, "windows_user": USER,
        "bytes": sum(f["size"] for f in files)})
    # One entry the console parser refuses (runtime_manifest_parse) makes it
    # refuse the whole template.json: no template is exported then.
    problems = rm.check_document(doc)
    report = {"refused_by_console_parser": problems,
              "characters": sorted({c for f in files for c in f["path"] if not PLAIN_PATH.match(c)})}
    (out / "path-report.json").write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n")
    if problems:
        raise SystemExit(f"template manifest invalid ({len(problems)} problems, path-report.json): "
                         + "; ".join(problems[:10]))
    text = rm.dumps(doc)
    rm.write_text_atomic(prefix / "template.json", text)
    rm.write_text_atomic(out / "template.json", text)
    (out / "files.txt").write_text("".join(f"{f['sha256']}  {f['size']:>10}  {f['path']}\n" for f in files))
    base = f"{rm.zip_root(args.version)}runtime/template/{args.version}/"   # ps5pcgl/ from 0.2.0-ps5pcgl.37
    members = [(base + f["path"], prefix / f["path"], 0o666) for f in files]
    members.append((base + "template.json", prefix / "template.json", 0o666))
    name = rm.template_zip_name(args.version)
    digest = rm.write_zip(out / name, members)
    (out / "SHA256SUMS").write_text(f"{digest}  {name}\n{rm.sha256_file(out / 'template.json')}  template.json\n")
    log(f"exported {len(files)} files, {doc['bytes']} bytes; {name} {digest}")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = parser.add_subparsers(dest="command", required=True)
    p = sub.add_parser("prefix")
    p.add_argument("--wine", required=True)
    p.add_argument("--release-zip", required=True)
    p.add_argument("--dxvk", required=True)
    p.add_argument("--dxvk-version", required=True)
    p.add_argument("--out", required=True)
    p.add_argument("--overlay", help="tree of drive_c/... files copied into the prefix (runtime 0.2.0-ps5steam.4)")
    p.add_argument("--registry", action="append", help="Wine registry fragment merged into system.reg")
    e = sub.add_parser("export")
    e.add_argument("--prefix", required=True)
    e.add_argument("--version", required=True)
    e.add_argument("--wine-commit", required=True)
    e.add_argument("--pw-commit", required=True)
    e.add_argument("--dxvk-version", required=True)
    e.add_argument("--out", required=True)
    args = parser.parse_args(argv)
    (make_prefix if args.command == "prefix" else export)(args)
    return 0


if __name__ == "__main__":
    sys.exit(main())
