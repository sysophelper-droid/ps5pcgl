#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime release steps on the prospero-win lock (third_party/prospero-win/UPSTREAM.json), used by
scripts/runtime_build.py bump and pin (docs/RUNTIME_BUILD.md, "Wydanie runtime: bump i pin").

bump  moves fork.runtime_version to the next release: the old version joins previous_runtime_versions, its title
      (eboot_sha256, eboot_build_id) goes to fork.previous and its template zip to build.template.previous_zip_sha256;
      the new release's pins are left empty ("") until pin; patches/ files not in the lock are appended to fork.patches
      (sha256, origin, capabilities).
unpin reopens the current release's pins (title, pw_child.elf, template zip) for a rebuild of that same version before it
      ships: refused when it was deployed (runtime_deploy.py's deploy-state: its pinned eboot.bin, its in-title pw.bin
      or any file of its pw-<version>/), when its release tag is published, or when nothing is pinned.
      --version renames that never shipped release (same number, the new family: 0.2.0-ps5steam.37 -> 0.2.0-ps5pcgl.37,
      docs/REBRAND.md) with its derivation_/files_ and wine_ps5.checks.runtime_ entries - only an old-family
      0.2.0-ps5steam.N with N >= 37 (RENAME_FLOOR: .36 and older are published and keep their names).
pin   after title, template-overlay and package: the title's eboot.bin digest and build id, the template zip digest
      with derivation_<v>/files_<v>, wine_ps5.checks.runtime_<v>, and the lock copied into package/<v>/UPSTREAM-<v>.json.

The lock is rewritten in its own format (json.dumps indent 2, key order kept, trailing newline, its ensure_ascii); a lock
that does not round-trip byte for byte, or whose pins disagree, is refused before anything is written."""
from __future__ import annotations

import copy
import datetime
import difflib
import hashlib
import json
import os
import re
import sys
import zipfile
from pathlib import Path

if __package__:
    from .patch_mail import patch_subject
else:
    from patch_mail import patch_subject

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "docker/runtime"))
import runtime_manifest as rm  # noqa: E402

HEX64, HEX40 = re.compile(r"^[0-9a-f]{64}$"), re.compile(r"^[0-9a-f]{40}$")
# <upstream>-ps5pcgl.<n> from 0.2.0-ps5pcgl.37, <upstream>-ps5steam.<n> before (docs/REBRAND.md); one numbering.
VERSION_RE = rm.FAMILY_RE
PATCH_RE = re.compile(r"^(?P<n>[0-9]{4})-.+\.patch$")
OWN_AUTHOR = "sysophelper <sysophelper@gmail.com>"
OWN_ORIGIN = "PS5 PC Game Launcher (sysophelper), LGPL-2.1-or-later: "
PENDING = ""                                        # a pin bump leaves for pin to write


class ReleaseError(Exception):
    pass


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    return sha256_bytes(Path(path).read_bytes())


# ---- the lock's own format ----------------------------------------------------------------------------------------------
def dumps(doc: dict, ensure_ascii: bool) -> str:
    return json.dumps(doc, indent=2, ensure_ascii=ensure_ascii) + "\n"


def load(path: Path) -> tuple[dict, str, bool]:
    """(document, text, ensure_ascii) of a lock whose text dumps() gives back byte for byte."""
    text = Path(path).read_text(encoding="utf-8")
    doc = json.loads(text)
    for ensure_ascii in (False, True):
        if dumps(doc, ensure_ascii) == text:
            return doc, text, ensure_ascii
    raise ReleaseError(f"{path}: not in the lock's format (json indent 2, newline at the end); a rewrite would change "
                       f"more than the release")


def write_atomic(path: Path, text: str) -> None:
    path = Path(path)
    temporary = path.with_name(path.name + ".part")
    temporary.write_text(text, encoding="utf-8")
    os.replace(temporary, path)


def diff(old: str, new: str, name: str) -> str:
    return "".join(difflib.unified_diff(old.splitlines(True), new.splitlines(True), f"a/{name}", f"b/{name}"))


# ---- versions and patches ------------------------------------------------------------------------------------------------
def version_number(version: str) -> tuple[str, int]:
    """(base, n): base "<upstream>-ps5pcgl." for both families, so 0.2.0-ps5steam.36 and 0.2.0-ps5pcgl.37 are one series
    ordered by n; family() tells them apart."""
    try:
        upstream, n = rm.version_key(version)
    except ValueError:
        raise ReleaseError(f"runtime version {version!r} is not <upstream>-ps5pcgl.<n> (or the old <upstream>-ps5steam.<n>)") from None
    return f"{upstream}-{rm.FAMILY}.", n


def family(version: str) -> str:
    return rm.runtime_family(version)


def next_version(version: str) -> str:
    """The next release, always of the new family (0.2.0-ps5steam.36 -> 0.2.0-ps5pcgl.37)."""
    base, n = version_number(version)
    return f"{base}{n + 1}"


def patch_header(path: Path) -> tuple[str, str]:
    """(author, subject) from a git format-patch file; the subject without [PATCH] and the ps5steam: prefix."""
    lines = Path(path).read_text(encoding="utf-8", errors="replace").splitlines()
    author = ""
    for line in lines:
        if not line:
            break
        if line.startswith("From: "):
            author = line[6:].strip()
            if author:
                break
    subject = re.sub(r"^\[PATCH[^\]]*\]\s*", "", patch_subject(lines))
    subject = re.sub(r"^ps5steam:\s*", "", subject)
    if not author or not subject:
        raise ReleaseError(f"{Path(path).name}: no From:/Subject: header (git format-patch)")
    return author, subject


def paired_pe(doc: dict) -> dict:
    """A title-only bump inherits the most recent pair without copying history."""
    fork = doc["fork"]
    template = doc.get("build", {}).get("template", {})
    # As in version_key, a release keeps its number across a family rename.
    pairs = {key[8:].replace("-ps5steam.", "-ps5pcgl."): spec
             for key, spec in template.items() if key.startswith("wine_pe_")}
    for version in [fork["runtime_version"], *reversed(fork.get("previous_runtime_versions", []))]:
        key = version.replace("-ps5steam.", "-ps5pcgl.")
        if key in pairs:
            return pairs[key]
    return {}


def wine_pe_problems(doc: dict, *, pinned: bool) -> list[str]:
    """One pin per DLL, shared by the runtime and the two Windows directories."""
    fork = doc["fork"]
    pair = paired_pe(doc)
    if not pair and not any(p.get("file", "").startswith("0186-wine-wintrust-") for p in fork.get("patches", [])):
        return []
    expected = {"x86_64-windows/wintrust.dll": "drive_c/windows/system32/wintrust.dll",
                "i386-windows/wintrust.dll": "drive_c/windows/syswow64/wintrust.dll"}
    if set(pair) != expected.keys() or set(pair).intersection(doc["wine_ps5"]["ship"]):
        return ["expected exactly two separate wintrust PE replacements"]
    pending = {spec.get("sha256") == PENDING for spec in pair.values()}
    if len(pending) != 1 or (True in pending and pinned):
        return ["record both wintrust PE hashes together before pin"]
    errors = []
    for name, spec in pair.items():
        size, sha = spec.get("size"), spec.get("sha256")
        if (spec.get("template") != expected[name] or not isinstance(size, int) or
                (size != 0 if sha == PENDING else size <= 0 or not HEX64.fullmatch(sha or ""))):
            errors.append(f"invalid paired Wine PE pin for {name}")
    return errors


def problems(doc: dict, patch_dir: Path, capabilities: tuple[str, ...], *, pinned: bool) -> list[str]:
    """What makes the lock unfit for a release step. pinned: the current release must carry its title and template pins
    (bump); otherwise they may be pending (pin)."""
    out = []
    try:
        fork, template = doc["fork"], doc["build"]["template"]
        version, previous = fork["runtime_version"], fork["previous_runtime_versions"]
        base, n = version_number(version)
    except (KeyError, TypeError) as error:
        return [f"lock lacks {error}"]
    except ReleaseError as error:
        return [str(error)]
    numbers, families = [], []
    for v in previous:
        try:
            b, k = version_number(v)
        except ReleaseError as error:
            out.append(f"previous_runtime_versions: {error}"); continue
        if b != base:
            out.append(f"previous_runtime_versions: {v} is not a {base}<n> version")
        numbers.append(k)
        families.append(family(v))
    if numbers != sorted(set(numbers)) or (numbers and numbers[-1] >= n):
        out.append(f"previous_runtime_versions is not in ascending order below {version}")
    # The old family only before the new one: no ps5steam release after a ps5pcgl one (docs/REBRAND.md).
    families.append(family(version))
    if rm.FAMILY in families and rm.OLD_FAMILY in families[families.index(rm.FAMILY):]:
        out.append(f"a {rm.OLD_FAMILY} version follows a {rm.FAMILY} one in previous_runtime_versions / {version}")
    if version in previous:
        out.append(f"{version} is both current and previous")
    for key in fork.get("previous", {}):
        if key not in previous:
            out.append(f"fork.previous names {key}, which is not a previous runtime version")
    for key in template.get("previous_zip_sha256", {}):
        if key == version:
            out.append(f"build.template.previous_zip_sha256 names the current {version}")
    eboot, build_id, zip_sha = fork.get("eboot_sha256"), fork.get("eboot_build_id"), template.get("zip_sha256")
    for name, value, form in (("fork.eboot_sha256", eboot, HEX64), ("fork.eboot_build_id", build_id, HEX40),
                              ("build.template.zip_sha256", zip_sha, HEX64)):
        if value is None:
            out.append(f"{name} missing")
        elif value == PENDING:
            if pinned:
                out.append(f"{name} of {version} is not pinned yet: runtime_build.py pin first")
        elif not form.match(value):
            out.append(f"{name} {value!r} is not a digest")
    if (eboot == PENDING) != (build_id == PENDING):
        out.append("fork.eboot_sha256 and fork.eboot_build_id are not pinned together")
    # PEERS C39: the loader of programs a game starts (pw_child.elf, built with the title) for child_processes
    loader = fork.get("child_loader_sha256")
    if loader not in (None, PENDING) and not HEX64.match(loader):
        out.append(f"fork.child_loader_sha256 {loader!r} is not a digest")
    elif pinned and "child_processes" in fork.get("capabilities", []) and loader in (None, PENDING):
        out.append(f"fork.child_loader_sha256 of {version} is not pinned yet: runtime_build.py pin first")
    if pinned and previous and zip_sha in template.get("previous_zip_sha256", {}).values():
        out.append("build.template.zip_sha256 is a previous release's")
    # This layer handles generic template archives too. Require built PE
    # hashes when binding a Windows prefix below and in verify_tree.
    out += wine_pe_problems(doc, pinned=False)
    listed = [p.get("file", "") for p in fork.get("patches", [])]
    if listed != sorted(listed) or len(set(listed)) != len(listed):
        out.append("fork.patches is not in file order (git am order)")
    for entry in fork.get("patches", []):
        path = Path(patch_dir) / entry.get("file", "")
        if not entry.get("file") or not path.is_file():
            out.append(f"patches: {entry.get('file')} missing")
        elif sha256_file(path) != entry.get("sha256"):
            out.append(f"patches: {entry['file']} changed since the lock")
        for cap in entry.get("capabilities", []):
            if cap not in capabilities:
                out.append(f"patches: {entry['file']} names the unknown capability {cap}")
    caps = fork.get("capabilities", [])
    if len(set(caps)) != len(caps) or any(c not in capabilities for c in caps):
        out.append("fork.capabilities repeats a name or names an unknown capability")
    patch_caps = {c for p in fork.get("patches", []) for c in p.get("capabilities", [])}
    if not patch_caps <= set(caps):
        out.append("fork.capabilities lacks a capability its patches give: " + ", ".join(sorted(patch_caps - set(caps))))
    return out


def new_patches(doc: dict, patch_dir: Path) -> list[Path]:
    """patches/ files the lock does not list; they must come after its last one (a new release appends)."""
    listed = {p["file"] for p in doc["fork"]["patches"]}
    last = max(listed) if listed else ""
    extra = sorted(p for p in Path(patch_dir).glob("*.patch") if p.name not in listed)
    for path in extra:
        if not PATCH_RE.match(path.name):
            raise ReleaseError(f"patches: {path.name} is not NNNN-<name>.patch")
        if path.name < last:
            raise ReleaseError(f"patches: {path.name} sorts before the locked {last}; a release only appends patches")
    numbers = [int(PATCH_RE.match(p.name)["n"]) for p in extra]
    if len(set(numbers)) != len(numbers) or (listed and last[:4] in [p.name[:4] for p in extra]):
        raise ReleaseError("patches: two patches share a number")
    return extra


def patch_capabilities(spec: list[str], extra: list[Path], capabilities: tuple[str, ...]) -> dict[str, list[str]]:
    """--capability values ('cap' with one new patch, or 'NNNN:cap') -> file name -> capabilities."""
    out: dict[str, list[str]] = {p.name: [] for p in extra}
    for item in spec or []:
        number, _, cap = item.rpartition(":")
        if not number:
            if len(extra) != 1:
                raise ReleaseError(f"--capability {cap}: name the patch (NNNN:{cap}) when {len(extra)} patches are new")
            name = extra[0].name
        else:
            names = [p.name for p in extra if p.name.startswith(f"{int(number):04d}-")] if number.isdigit() else []
            if len(names) != 1:
                raise ReleaseError(f"--capability {item}: {number} is no new patch")
            name = names[0]
        if cap not in capabilities:
            raise ReleaseError(f"--capability {item}: unknown capability (docker/runtime/runtime_manifest.py CAPABILITIES)")
        if cap in out[name]:
            raise ReleaseError(f"--capability {item} given twice")
        out[name].append(cap)
    return out


def patch_origins(spec: list[str], extra: list[Path]) -> dict[str, str]:
    """--origin values ('text' with one new patch, or 'NNNN=text'); otherwise the project's own origin from the Subject
    of a patch sysophelper wrote. A peer's patch needs --origin (its author, project and commit)."""
    given: dict[str, str] = {}
    for item in spec or []:
        m = re.match(r"^([0-9]{1,4})=(.+)$", item, re.S)
        if m:
            names = [p.name for p in extra if p.name.startswith(f"{int(m[1]):04d}-")]
            if len(names) != 1:
                raise ReleaseError(f"--origin {m[1]}=...: {m[1]} is no new patch")
            given[names[0]] = m[2].strip()
        elif len(extra) == 1:
            given[extra[0].name] = item.strip()
        else:
            raise ReleaseError(f"--origin: name the patch (NNNN=text) when {len(extra)} patches are new")
    out = {}
    for path in extra:
        if path.name in given:
            out[path.name] = given[path.name]; continue
        author, subject = patch_header(path)
        if author != OWN_AUTHOR:
            raise ReleaseError(f"{path.name} is by {author}: give its origin (--origin {path.name[:4]}=...)")
        out[path.name] = OWN_ORIGIN + subject
    return out


# ---- bump ---------------------------------------------------------------------------------------------------------------
def bump(doc: dict, *, patch_dir: Path, capabilities: tuple[str, ...], version: str | None = None,
         origins: list[str] | None = None, patch_caps: list[str] | None = None) -> tuple[dict, dict]:
    """The lock of the next release (a new document) and a summary."""
    found = problems(doc, patch_dir, capabilities, pinned=True)
    if found:
        raise ReleaseError("the lock is not a pinned release: " + "; ".join(found))
    fork = doc["fork"]
    old = fork["runtime_version"]
    new = version or next_version(old)
    base, n = version_number(old)
    nbase, nn = version_number(new)
    if nbase != base or nn <= n or family(new) != rm.FAMILY:
        raise ReleaseError(f"--version {new} does not follow {old} (a new release is <upstream>-{rm.FAMILY}.<n>)")
    if new in fork["previous_runtime_versions"] or new in fork.get("previous", {}):
        raise ReleaseError(f"{new} is already a previous release")
    extra = new_patches(doc, patch_dir)
    caps, origin = patch_capabilities(patch_caps or [], extra, capabilities), patch_origins(origins or [], extra)
    out = copy.deepcopy(doc)
    f, t = out["fork"], out["build"]["template"]
    f["runtime_version"] = new
    f["previous_runtime_versions"].append(old)
    f.setdefault("previous", {})[old] = {"eboot_sha256": fork["eboot_sha256"], "eboot_build_id": fork["eboot_build_id"]}
    f["eboot_sha256"] = f["eboot_build_id"] = PENDING
    if "child_loader_sha256" in fork:
        # PEERS C39: pw_child.elf (beside eboot.bin) is built with the title, so it moves with it
        f["previous"][old]["child_loader_sha256"] = fork["child_loader_sha256"]
        f["child_loader_sha256"] = PENDING
    for path in extra:
        f["patches"].append({"file": path.name, "sha256": sha256_file(path), "origin": origin[path.name],
                             "capabilities": caps[path.name]})
    added_caps = [c for c in capabilities if c not in f["capabilities"] and any(c in v for v in caps.values())]
    f["capabilities"].extend(added_caps)
    t.setdefault("previous_zip_sha256", {})[old] = t["zip_sha256"]
    t["zip_sha256"] = PENDING
    return out, {"from": old, "to": new, "patches": [p.name for p in extra], "capabilities": added_caps}


RENAME_FLOOR = 37   # unpin --version: 0.2.0-ps5steam.36 and older were published under their names - never renamed


def unpin(doc: dict, *, patch_dir: Path, capabilities: tuple[str, ...], deployed: set[str],
          version: str | None = None, deployed_paths: set[str] = frozenset(), host_sha256: str | None = None,
          published: set[str] = frozenset()) -> tuple[dict, dict]:
    """The lock with the current release's title, loader and template pins reset to pending (a new document) and a
    summary, so pin can take the builds of a changed patch series for the same, never deployed, version. version: the
    same release under the new family's name (0.2.0-ps5steam.37 -> 0.2.0-ps5pcgl.37, never published): the version,
    build.template derivation_<v>/files_<v> and wine_ps5.checks.runtime_<v> move to it, the old name in their texts too;
    previous releases keep their names. Shipment evidence refuses both: deployed (eboot.bin/pw.bin digests in deployed,
    host_sha256 = the in-title package's pw.bin, any deployed path in pw-<version>/) or published (release tags)."""
    old = doc["fork"]["runtime_version"]
    if version is not None and version != old:
        base, n = version_number(old)
        nbase, nn = version_number(version)
        if (nbase, nn) != (base, n) or family(version) != rm.FAMILY or family(old) == rm.FAMILY:
            raise ReleaseError(f"--version {version}: only the same release under the new name "
                               f"({base}{n}) renames {old}")
        if n < RENAME_FLOOR:
            raise ReleaseError(f"--version {version}: {old} is below {base}{RENAME_FLOOR} - published releases keep their "
                               f"names (docs/REBRAND.md)")
    if f"runtime-{old}" in published:
        raise ReleaseError(f"runtime-{old} is published: a shipped release does not move (runtime_build.py bump for a new one)")
    shipped = sorted(p for p in deployed_paths if f"/pw-{old}/" in p)
    if shipped or (host_sha256 and host_sha256 in deployed):
        raise ReleaseError(f"pw.bin of {old} was deployed in-title ({shipped[0] if shipped else host_sha256}): a shipped "
                           f"release does not move (runtime_build.py bump for a new one)")
    found = problems(doc, patch_dir, capabilities, pinned=True)
    if found:
        raise ReleaseError("the lock is not a pinned release: " + "; ".join(found))
    f, t = doc["fork"], doc["build"]["template"]
    if f["eboot_sha256"] in deployed:
        raise ReleaseError(f"eboot.bin {f['eboot_sha256']} of {f['runtime_version']} was deployed: a shipped release does "
                           f"not move (runtime_build.py bump for a new one)")
    out = copy.deepcopy(doc)
    of, ot = out["fork"], out["build"]["template"]
    summary = {"version": f["runtime_version"], "eboot_sha256": f["eboot_sha256"], "eboot_build_id": f["eboot_build_id"],
               "template_zip_sha256": t["zip_sha256"], "child_loader_sha256": f.get("child_loader_sha256")}
    of["eboot_sha256"] = of["eboot_build_id"] = ot["zip_sha256"] = PENDING
    if "child_loader_sha256" in of:
        of["child_loader_sha256"] = PENDING
    if version is not None and version != old:
        if version in f["previous_runtime_versions"] or version in f.get("previous", {}) or \
                version in ot.get("previous_zip_sha256", {}):
            raise ReleaseError(f"{version} is already a previous release")
        of["runtime_version"] = version
        rename = lambda text: text.replace(old, version) if isinstance(text, str) else text
        ot_items = list(ot.items())
        ot.clear()
        for key, value in ot_items:
            ot[{f"derivation_{old}": f"derivation_{version}", f"files_{old}": f"files_{version}",
                f"wine_pe_{old}": f"wine_pe_{version}"}.get(key, key)] = \
                rename(value) if key == f"derivation_{old}" else value
        checks = (out.get("wine_ps5") or {}).get("checks")
        if isinstance(checks, dict) and f"runtime_{old}" in checks:
            items = list(checks.items())
            checks.clear()
            for key, value in items:
                if key == f"runtime_{old}":
                    key, value = f"runtime_{version}", {k: rename(v) for k, v in value.items()}
                checks[key] = value
        summary["renamed_from"], summary["version"] = old, version
    return out, summary


# ---- pin ----------------------------------------------------------------------------------------------------------------
def title_pins(title_dir: Path, doc: dict) -> tuple[str, str]:
    """(eboot sha256, build id) of runtime_build.py title's output, checked against the lock's patch series."""
    eboot, build_id_file, series = (Path(title_dir) / n for n in ("eboot.bin", "build_id.txt", "patches.txt"))
    if not eboot.is_file() or not build_id_file.is_file():
        raise ReleaseError(f"no {eboot} / build_id.txt: runtime_build.py title first")
    build_id = build_id_file.read_text().strip()
    if not HEX40.match(build_id):
        raise ReleaseError(f"{build_id_file}: {build_id!r} is not a commit id")
    if series.is_file():
        lines = [l for l in series.read_text().splitlines() if l.strip()]
        if len(lines) != len(doc["fork"]["patches"]) or not lines[0].startswith(build_id + " "):
            raise ReleaseError(f"{series}: the title was built from {len(lines)} patches, the lock has "
                               f"{len(doc['fork']['patches'])}: runtime_build.py title again")
    return sha256_file(eboot), build_id


def template_pins(template_zip: Path, version: str, *, doc: dict | None = None) -> tuple[str, int]:
    """(zip sha256, file count) of the template zip of version, its template.json checked."""
    if not Path(template_zip).is_file():
        raise ReleaseError(f"no {template_zip}: runtime_build.py template-overlay (or template-retag) first")
    name = f"{rm.zip_root(version)}runtime/template/{version}/template.json"   # ps5pcgl/ from 0.2.0-ps5pcgl.37
    with zipfile.ZipFile(template_zip) as archive:
        try:
            meta = json.loads(archive.read(name))
        except KeyError:
            raise ReleaseError(f"{Path(template_zip).name} has no {name}") from None
        members = {i.filename for i in archive.infolist() if not i.is_dir()} - {name}
    if meta.get("version") != version or not isinstance(meta.get("files"), list):
        raise ReleaseError(f"{name}: version {meta.get('version')!r} (not {version}) or no file list")
    base = name[:-len("template.json")]
    listed = {base + f.get("path", "") for f in meta["files"]}
    if listed != members:
        raise ReleaseError(f"{Path(template_zip).name}: its files are not those its template.json lists")
    if doc and paired_pe(doc) and (meta.get("kind") == "wine-prefix-template" or
                                   any(p.startswith(base + "drive_c/windows/") for p in members)):
        errors = wine_pe_problems(doc, pinned=True)
        if errors:
            raise ReleaseError("; ".join(errors))
        with zipfile.ZipFile(template_zip) as archive:
            for spec in paired_pe(doc).values():
                member = base + spec["template"]
                if member not in members or sha256_bytes(archive.read(member)) != spec["sha256"]:
                    raise ReleaseError(f"template DLL differs from its Wine pin: {member}")
    return sha256_file(template_zip), len(meta["files"])


def pin(doc: dict, *, patch_dir: Path, capabilities: tuple[str, ...], title_dir: Path, template_zip: Path,
        derivation: str | None = None, changed: str | None = None, date: str | None = None) -> tuple[dict, dict]:
    """The lock with the new release's pins from its builds (a new document) and a summary. Running it again with the
    same builds changes nothing; other builds than those pinned are refused."""
    found = problems(doc, patch_dir, capabilities, pinned=False)
    extra = [p.name for p in Path(patch_dir).glob("*.patch") if p.name not in {e["file"] for e in doc["fork"]["patches"]}]
    if extra:
        found.append("patches not in the lock: " + ", ".join(sorted(extra)) + " (runtime_build.py bump)")
    if found:
        raise ReleaseError("the lock is inconsistent: " + "; ".join(found))
    out = copy.deepcopy(doc)
    f, t, wine = out["fork"], out["build"]["template"], out.get("wine_ps5")
    version = f["runtime_version"]
    if not f["previous_runtime_versions"]:
        raise ReleaseError("no previous runtime version: pin follows a bump")
    old = f["previous_runtime_versions"][-1]
    eboot, build_id = title_pins(title_dir, doc)
    for key, value in (("eboot_sha256", eboot), ("eboot_build_id", build_id)):
        if f[key] not in (PENDING, value):
            raise ReleaseError(f"fork.{key} is already {f[key]}, the build gives {value}: a pinned release does not move "
                               f"(runtime_build.py bump for a new one)")
        f[key] = value
    if eboot in {p.get("eboot_sha256") for p in f.get("previous", {}).values()}:
        raise ReleaseError(f"title-build eboot.bin {eboot} is a previous release's: runtime_build.py title again")
    loader = Path(title_dir) / "pw_child.elf"
    if "child_processes" in f["capabilities"]:
        # PEERS C39: runtime_build.py package ships title-build's pw_child.elf; the lock names the one it was built as
        if not loader.is_file():
            raise ReleaseError(f"child_processes is declared but there is no {loader}: runtime_build.py title again")
        loader_sha = sha256_file(loader)
        if f.get("child_loader_sha256") not in (None, PENDING, loader_sha):
            raise ReleaseError(f"fork.child_loader_sha256 is already {f['child_loader_sha256']}, the build gives {loader_sha}: "
                               f"a pinned release does not move (runtime_build.py bump for a new one)")
        f["child_loader_sha256"] = loader_sha
    zip_sha, files = template_pins(template_zip, version, doc=doc)
    if t["zip_sha256"] not in (PENDING, zip_sha):
        raise ReleaseError(f"build.template.zip_sha256 is already {t['zip_sha256']}, the zip gives {zip_sha}")
    t["zip_sha256"] = zip_sha
    key = f"derivation_{version}"
    if derivation:
        t[key] = derivation
    elif key not in t:
        raise ReleaseError(f"build.template.{key} missing: --derivation 'how the template of {version} was made'")
    t[f"files_{version}"] = files
    summary = {"version": version, "eboot_sha256": eboot, "eboot_build_id": build_id, "template_zip_sha256": zip_sha,
               "template_files": files}
    if f.get("child_loader_sha256"):
        summary["child_loader_sha256"] = f["child_loader_sha256"]
    if wine is not None:
        checks = wine.setdefault("checks", {})
        key = f"runtime_{version}"
        entry = dict(checks.get(key, {}))
        if changed:
            entry[f"changed_vs_{old}"] = changed
        elif f"changed_vs_{old}" not in entry:
            raise ReleaseError(f"wine_ps5.checks.{key} missing: --changed 'what changed against {old}'")
        entry = {"date": date or entry.get("date") or datetime.date.today().isoformat(), **{k: v for k, v in entry.items() if k != "date"}}
        series = wine.get("wine_series", {})
        if "patches" in series and "sha256" in series:
            entry["wine_series"] = f"{series['patches']} patches, {series['sha256']}"
        checks[key] = entry
    return out, summary


def lock_copy(package_dir: Path, version: str, text: str, eboot_sha256: str) -> Path | None:
    """The lock beside a built package (package/<v>/UPSTREAM-<v>.json, what runtime_deploy.py --lock takes for a rollback);
    None when the package is not built yet. A package of another title is refused."""
    meta_path = Path(package_dir) / "package.json"
    if not meta_path.is_file():
        return None
    meta = json.loads(meta_path.read_text())
    if meta.get("version") != version or meta.get("eboot_sha256") != eboot_sha256:
        raise ReleaseError(f"{meta_path}: version {meta.get('version')}, eboot {meta.get('eboot_sha256')}, not the pinned "
                           f"{version} {eboot_sha256}: runtime_build.py package again")
    target = Path(package_dir) / f"UPSTREAM-{version}.json"
    write_atomic(target, text)
    return target
