#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""PS5 PC Game Launcher runtime artifacts (formerly PS5Steam; zip roots and image names kept): prospero-win (pinned release + our fork patches),
the Wine prefix template, gbe_fork and the Lapy helper for PPSA99587
(docs/RUNTIME_BUILD.md).

Commands (everything lands under .toolchain/runtime/, never in src/):
  fetch      download every pinned input into downloads/ (SHA-256 checked;
             a file already there is checked, not downloaded again)
  verify     check downloads, licences and fork patches against the locks
             (third_party/prospero-win/UPSTREAM.json, third_party/gbe_fork/...)
  gbe        unpack gbe_fork's regular steam_api(64).dll and the experimental steamclient
             (steamclient(64).dll, GameOverlayRenderer(64).dll, loaders) into gbe/<tag>/
             with gbe.json (bsdtar or 7z reads the .7z)
  title      Docker (linux, native arch): prospero-win v0.2.0 + patches ->
             title-build/title/eboot.bin; --control builds unpatched v0.2.0
             and compares it with the release's eboot.bin
  lapy       Docker: Lapy one-shot helper for PPSA99587 -> lapy/PPSA99587/
  wine-ps5   Docker (linux, native arch): the PS5 Wine modules (PRX and the
             PE modules the patches change) with prospero-win's own
             tools/build_wine_ps5.sh from v0.2.0 plus the pinned upstream
             patches (third_party/prospero-win/upstream-patches: #688, the
             title's memory budget; #470 and #727, the Unix heap in direct
             memory, the 512 GiB high area and stacks committed as Windows
             does) and the fork's series (patches/: PC5
             0004, dualsense mode) -> wine-ps5/patched/; --control builds
             v0.2.0 alone and compares its modules with the release's
  template   Docker: host Wine 490f6d5 + prospero-win patches, then the
             template prefix -> template-build/. --wine-build cross (default
             on arm64 hosts) cross-compiles Wine for x86-64 on the native
             architecture (~1 h) and adds the IA-32 DBT, then runs wineboot in
             a linux/amd64 container; upstream builds it with
             tools/build_host_wine.sh in the amd64 container (emulated on
             Apple Silicon: many hours). Resumable: the build trees live in
             the volume ps5steam-runtime-work; run again to continue.
             --detach returns at once (a background runner, log
             template-build/runner.log); --stop-after-wine builds Wine only
  status     progress of the template build and the artifacts present (JSON)
  template-retag
             the prefix template of build.template.content_version under the
             runtime version (same files, new template.json): for a runtime
             whose Wine changes nothing a host Wine writes into the prefix
  components the runtime's components that no Docker build here makes
             (UPSTREAM.json "components", since 0.2.0-ps5steam.4): Wine Mono
             from its pinned tarball without lib/mono/*-api and its links,
             VKD3D-Proton's DLLs and winemono-support's
             Microsoft.NET folder from --from (scripts/runtime04_pe.py's
             output) -> components/, each checked against its pins
  template-overlay
             the prefix template of build.template.content_version plus the
             overlay (VKD3D-Proton, winegstreamer.dll, Microsoft.NET) and the
             registry fragments (docker/runtime/prefix-media.reg,
             prefix-dotnet.reg merged into system.reg) under the runtime
             version, without wineboot (reproducible)
  package    the runtime package: zip rooted at the console's /data with
             homebrew/PPSA99995 (fork eboot.bin unless --upstream, the
             rebuilt Wine modules of wine_ps5.ship (PRX and PE; those in
             wine_ps5.added are new to the release), the components' files
             (Wine Mono, licences, the registry fragments the app merges into
             older prefixes), plus its manifest <family>-runtime.json) and
             <family>/runtime/gbe/<tag> -> package/<version>/ (family ps5pcgl
             from 0.2.0-ps5pcgl.37, ps5steam before: docs/REBRAND.md)
  upload-dir a folder mirroring the console's /data with what changed
             since an earlier package (manual FTP upload)
  manifest   write a manifest for any directory (--version, --capability)
  publish    the GitHub release of the in-title package (docs/NIGHT_PLAN_2026-12-13.md 1a):
             dist/release/runtime-<version>/ with the runtime zip WITHOUT pw.bin
             (it ships in the app's zip; reproducible: sorted, fixed timestamps),
             its manifest, SHA256SUMS, SOURCES.txt (LGPL: fork patch series and
             pinned upstream revisions), release.json, pw.bin for the app
             release, and the app's pin src/runtime_pin_data.h
  bump       start the next release in the lock (--version, default the next
             number): the current version, its title and template pins move
             to previous*, the new pins are left empty for pin, patches/ files
             not in the lock are appended (--origin, --capability); --dry-run
             prints the diff
  pin        after title, template-overlay/-retag and package: the new title's
             eboot.bin digest and build id, the template zip digest
             (derivation_/files_<v>, --derivation), wine_ps5.checks.runtime_<v>
             (--changed) and the lock's copy in package/<v>/UPSTREAM-<v>.json;
             run again after package when the package was not built yet
"""
from __future__ import annotations

import argparse
import hashlib
import io
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DOCKER_DIR = ROOT / "docker/runtime"
sys.path.insert(0, str(DOCKER_DIR))
import runtime_manifest as rm  # noqa: E402
import make_template as mt  # noqa: E402
sys.path.insert(0, str(ROOT / "scripts"))
import ps5  # noqa: E402  (the payload SDK check)
import runtime_release as rr  # noqa: E402
import native_imports  # noqa: E402

PW_LOCK = ROOT / "third_party/prospero-win/UPSTREAM.json"
GBE_LOCK = ROOT / "third_party/gbe_fork/UPSTREAM.json"
PATCH_DIR = ROOT / "third_party/prospero-win/patches"
UPSTREAM_PATCH_DIR = ROOT / "third_party/prospero-win/upstream-patches"
OUT = ROOT / ".toolchain/runtime"
DOWNLOADS = OUT / "downloads"
TITLE_IMAGE, WINE_IMAGE = "ps5steam-runtime-title:1", "ps5steam-runtime-wine:1"
CROSS_IMAGE = "ps5steam-runtime-winecross:1"
# :2 since 0.2.0-ps5steam.4 (nasm for FFmpeg; scripts/codecs/Dockerfile.media still builds on :1).
WINEPS5_IMAGE, WINEPS5_DEPS_VOLUME = "ps5steam-runtime-wineps5:2", "ps5steam-runtime-wineps5-deps"
WINE_LIB_DIR = "win/wine/lib/wine"                # Wine's modules in the release, under PPSA99995/
WINE_UNIX_DIR = WINE_LIB_DIR + "/x86_64-unix"     # the PRX modules
WINE_PE_ARCHS = ("i386-windows", "x86_64-windows")  # the PE modules
TITLE_VOLUME, WINE_VOLUME = "ps5steam-runtime-title-work", "ps5steam-runtime-work"
TEMPLATE_CONTAINER, CROSS_CONTAINER = "ps5steam-runtime-template", "ps5steam-runtime-winecross"
# src/runtime_prospero.h RUNTIME_MANIFEST_NAME / RUNTIME_MANIFEST_OLD_NAME: rm.manifest_name(version) of each release
RUNTIME_MANIFEST = rm.MANIFEST_NAMES[0]
COMPONENTS = OUT / "components"
REGISTRY_DIR = DOCKER_DIR                       # prefix-media.reg, prefix-dotnet.reg (UPSTREAM.json components)
WINE_LICENSE_DIR = "win/wine/share/wine/licenses"  # beside fonts/ (codecs stage, already on the console)
TITLE_ID = "PPSA99995"
IN_TITLE_ID = "PPSA99587"            # docs/research/RUNTIME_PRIVATE.md: the host is /app0/pw.bin of the app's title
IN_TITLE_DROPPED = {"eboot.bin", "lapy.elf"}
# Progress of the host Wine build: PE modules linked so far against the
# modules the tree has (two architectures each). Shell run in the container.
WINE_PROGRESS = ("cd /work/wine-host/build 2>/dev/null || { echo 0 0; exit 0; }; "
                 "done=$(ls dlls/*/*-windows/*.dll dlls/*/*-windows/*.drv dlls/*/*-windows/*.sys "
                 "programs/*/*-windows/*.exe 2>/dev/null | wc -l); "
                 "total=$(ls -d ../source/dlls/*/ ../source/programs/*/ | wc -l); echo $done $((total * 2))")
CROSS_PROGRESS = WINE_PROGRESS.replace("/work/wine-host/build", "/work/wine-cross/build")


class BuildError(Exception):
    pass


def locks() -> tuple[dict, dict]:
    return json.loads(PW_LOCK.read_text()), json.loads(GBE_LOCK.read_text())


def say(message: str) -> None:
    print(f"runtime_build: {message}", flush=True)


def downloads_list(pw: dict, gbe: dict) -> list[tuple[str, str, str]]:
    """(file, url, sha256) of every pinned input."""
    build = pw["build"]
    return [(pw["release"]["file"], pw["release"]["url"], pw["release"]["sha256"]),
            (gbe["release"]["file"], gbe["release"]["url"], gbe["release"]["sha256"]),
            (build["payload_sdk"]["file"], build["payload_sdk"]["url"], build["payload_sdk"]["sha256"]),
            (build["zlib"]["file"], build["zlib"]["url"], build["zlib"]["sha256"]),
            (build["dxvk"]["file"], build["dxvk"]["url"], build["dxvk"]["sha256"]),
            (build["lapy"]["release_elf"]["file"], build["lapy"]["release_elf"]["url"],
             build["lapy"]["release_elf"]["sha256"])] + \
        ([(pw["wine_ps5"]["freetype"]["file"], pw["wine_ps5"]["freetype"]["url"], pw["wine_ps5"]["freetype"]["sha256"])]
         if "wine_ps5" in pw else []) + \
        ([(mono["file"], mono["url"], mono["sha256"]), (mono["copying"]["file"], mono["copying"]["url"],
                                                        mono["copying"]["sha256"])]
         if (mono := pw.get("components", {}).get("wine_mono")) else []) + \
        ([(oal["file"], oal["url"], oal["sha256"])] if (oal := pw.get("components", {}).get("openal_soft")) else []) + \
        ([(lib["file"], lib["url"], lib["sha256"]), (lib["license_file"]["file"], lib["license_file"]["url"],
                                                     lib["license_file"]["sha256"])]
         if (lib := pw.get("components", {}).get("liberation_fonts")) else []) + \
        ([(item["file"], item["url"], item["sha256"]) for item in (cjk["font"], cjk["license_file"])]
         if (cjk := pw.get("components", {}).get("cjk_fonts")) else [])


def fetch_one(name: str, url: str, sha256: str, directory: Path = DOWNLOADS, opener=urllib.request.urlopen) -> Path:
    directory.mkdir(parents=True, exist_ok=True)
    path = directory / name
    if path.is_file() and rm.sha256_file(path) == sha256:
        return path
    say(f"downloading {url}")
    part = path.with_name(name + ".part")
    digest = hashlib.sha256()
    try:
        with opener(url) as response, part.open("wb") as handle:
            for block in iter(lambda: response.read(1 << 20), b""):
                digest.update(block)
                handle.write(block)
    except BaseException:
        part.unlink(missing_ok=True)        # an interrupted download never looks like a file
        raise
    if digest.hexdigest() != sha256:
        part.unlink()
        raise BuildError(f"{name}: SHA-256 {digest.hexdigest()} is not the pinned {sha256}")
    os.replace(part, path)
    return path


def fetch(_args=None) -> int:
    pw, gbe = locks()
    for name, url, digest in downloads_list(pw, gbe):
        fetch_one(name, url, digest)
    say(f"{len(downloads_list(pw, gbe))} pinned downloads in {DOWNLOADS}")
    return 0


def verify_tree(downloads: Path = DOWNLOADS, *, need_downloads: bool = True) -> list[str]:
    """Problems with the locks, licences, patches and (optionally) downloads."""
    pw, gbe = locks()
    problems = []
    for lock_path, lock in ((PW_LOCK, pw), (GBE_LOCK, gbe)):
        for name, digest in lock.get("files_sha256", {}).items():
            path = lock_path.parent / name
            if not path.is_file() or rm.sha256_file(path) != digest:
                problems.append(f"{path.relative_to(ROOT)}: missing or changed")
    listed = {p["file"]: p["sha256"] for p in pw["fork"]["patches"]}
    present = {p.name for p in PATCH_DIR.glob("*.patch")}
    for name in sorted(present ^ set(listed)):
        problems.append(f"patches: {name} is {'not in the lock' if name in present else 'missing'}")
    for name in sorted(present & set(listed)):
        if rm.sha256_file(PATCH_DIR / name) != listed[name]:
            problems.append(f"patches: {name} changed (update UPSTREAM.json after review)")
    if "wine_ps5" in pw:
        wine = pw["wine_ps5"]
        listed = {p["file"]: p["sha256"] for p in wine["upstream_patches"]}
        present = {p.name for p in UPSTREAM_PATCH_DIR.glob("*.patch")}
        for name in sorted(present ^ set(listed)):
            problems.append(f"upstream-patches: {name} is {'not in the lock' if name in present else 'missing'}")
        for name in sorted(present & set(listed)):
            if rm.sha256_file(UPSTREAM_PATCH_DIR / name) != listed[name]:
                problems.append(f"upstream-patches: {name} changed (update UPSTREAM.json after review)")
        if any(not ship_name_ok(name) for name in wine["ship"]) or set(wine["modules_sha256"]) != set(wine["ship"]):
            problems.append("wine_ps5: ship names x86_64-unix/*.prx(.elf) or {i386,x86_64}-windows/*.dll of the release's "
                            "win/wine/lib/wine, each pinned in modules_sha256")
    problems += rr.wine_pe_problems(pw, pinned=bool(pw["fork"].get("eboot_sha256")))
    components = pw.get("components", {})
    for name, spec in components.items():
        for entry in spec.get("files_in_repo", []):
            path = ROOT / entry["path"]
            if not path.is_file() or rm.sha256_file(path) != entry["sha256"]:
                problems.append(f"components.{name}: {entry['path']} missing or changed (update UPSTREAM.json after review)")
    if (zink := components.get("zink")) is not None:
        # 0.2.0-ps5steam.23: patches/zink (runtime_build.py zink applies them) is exactly components.zink.patches.
        problems += zink_patch_problems(zink)
    caps = sorted({c for p in pw["fork"]["patches"] for c in p["capabilities"]} |
                  {c for spec in components.values() for c in spec.get("capabilities", [])})
    if caps != sorted(pw["fork"]["capabilities"]) or any(c not in rm.CAPABILITIES for c in caps):
        problems.append("fork capabilities do not match the patches' and components' capabilities")
    if "wine_ps5" in pw and not set(pw["wine_ps5"].get("added", [])) <= set(pw["wine_ps5"]["ship"]):
        problems.append("wine_ps5: added names a module that is not shipped")
    for version in (pw["fork"]["runtime_version"], pw["fork"]["upstream_runtime_version"],
                    pw["build"]["template"].get("content_version", pw["fork"]["runtime_version"])):
        if not rm.version_ok(version):
            problems.append(f"runtime version {version!r} is not a console version string")
    if need_downloads:
        if sdk := components.get("deathloop", {}).get("heap_source"):
            archive = ROOT / sdk["archive"]
            if archive.is_symlink() or not archive.is_file() or rm.sha256_file(archive) != sdk["sha256"]:
                problems.append(f"{archive}: missing or changed SDK sources (scripts/radv_build.py build)")
        for name, _url, digest in downloads_list(pw, gbe):
            path = downloads / name
            if not path.is_file():
                problems.append(f"downloads/{name}: missing (runtime_build.py fetch)")
            elif rm.sha256_file(path) != digest:
                problems.append(f"downloads/{name}: SHA-256 is not the pinned {digest}")
    return problems


def ship_name_ok(name: str) -> bool:
    """A shipped Wine module: x86_64-unix/<name>.prx or <arch>-windows/<name>.dll
    (relative to the release's win/wine/lib/wine); 0.2.0-ps5steam.26: also x86_64-unix/<name>.prx.elf, a module's
    unsigned ELF that pw_child.elf maps itself (docs/RUNTIME_26.md)."""
    folder, _, base = name.partition("/")
    return bool(base) and "/" not in base and not rm.path_problem(name) and (
        (folder == "x86_64-unix" and (base.endswith(".prx") or base.endswith(".prx.elf"))) or
        (folder in WINE_PE_ARCHS and base.endswith(".dll")))


def verify(args) -> int:
    problems = verify_tree(need_downloads=not args.locks_only)
    for problem in problems:
        print(f"runtime_build: {problem}", file=sys.stderr)
    if not problems:
        say("locks, licences, patches" + ("" if args.locks_only else " and downloads") + " verified")
    return 1 if problems else 0


# ---- gbe_fork -------------------------------------------------------------------

def gbe_extract(archive: Path, target: Path, gbe: dict) -> Path:
    """Unpack only the shipped DLLs, check them against the lock, write gbe.json."""
    tool = shutil.which("bsdtar") or (shutil.which("tar") if sys.platform == "darwin" else None)
    seven = shutil.which("7z") or shutil.which("7za")
    with tempfile.TemporaryDirectory(dir=OUT if OUT.is_dir() else None) as scratch:
        members = list(gbe["ship"])
        if tool:
            command = [tool, "-xf", str(archive), "-C", scratch, *members]
        elif seven:
            command = [seven, "x", "-y", f"-o{scratch}", str(archive), *members]
        else:
            raise BuildError("no bsdtar or 7z to read the gbe_fork .7z archive")
        subprocess.run(command, check=True, capture_output=True)
        staging = target.with_name(target.name + ".part")
        shutil.rmtree(staging, ignore_errors=True)
        staging.mkdir(parents=True)
        for member, spec in gbe["ship"].items():
            source = Path(scratch) / member
            if not source.is_file() or source.is_symlink():
                raise BuildError(f"gbe archive lacks {member}")
            if source.stat().st_size != spec["size"] or rm.sha256_file(source) != spec["sha256"]:
                raise BuildError(f"gbe {member} does not match its pin")
            shutil.copyfile(source, staging / spec["to"])
    shutil.copyfile(GBE_LOCK.parent / "LICENSE", staging / "LICENSE")
    (staging / "SOURCE.txt").write_text(
        f"gbe_fork {gbe['tag']} ({gbe['revision']}), {gbe['license']}\n"
        f"source: {gbe['repository']}/tree/{gbe['revision']}\n"
        f"binaries: {gbe['release']['url']} (SHA-256 {gbe['release']['sha256']}), unmodified\n")
    files, _dirs = rm.scan(staging, exec_paths=lambda path, mode: False)
    doc = rm.document(gbe["tag"], files, extra={"kind": "gbe_fork-regular+steamclient"})
    problems = rm.check_document(doc)
    if problems:
        raise BuildError("gbe manifest: " + "; ".join(problems))
    rm.write_text_atomic(staging / "gbe.json", rm.dumps(doc))
    shutil.rmtree(target, ignore_errors=True)
    os.replace(staging, target)
    return target


def gbe_cmd(_args) -> int:
    _pw, gbe = locks()
    target = gbe_extract(DOWNLOADS / gbe["release"]["file"], OUT / "gbe" / gbe["tag"], gbe)
    say(f"gbe_fork {gbe['tag']} (steam_api + steamclient) in {target}")
    return 0


# ---- Docker builds ----------------------------------------------------------------

def docker(*args: str, **kwargs) -> subprocess.CompletedProcess:
    if not shutil.which("docker"):
        raise BuildError("Brak Dockera: budowa runtime wymaga Linuksa w kontenerze.")
    return subprocess.run(["docker", *args], **kwargs)


def native_platform() -> str:
    return "linux/arm64" if os.uname().machine in ("arm64", "aarch64") else "linux/amd64"


def title_env(pw: dict) -> list[str]:
    build = pw["build"]
    env = {"PW_REPOSITORY": pw["repository"] + ".git", "PW_COMMIT": pw["revision"],
           "FOUNDATION_REPOSITORY": build["foundation"]["repository"] + ".git",
           "FOUNDATION_COMMIT": build["foundation"]["revision"],
           "SDK_ZIP": build["payload_sdk"]["file"], "SDK_SHA256": build["payload_sdk"]["sha256"],
           "ZLIB_TARBALL": build["zlib"]["file"],
           "LAPY_REPOSITORY": build["lapy"]["repository"] + ".git", "LAPY_COMMIT": build["lapy"]["revision"],
           "LAPY_TITLE": build["lapy"]["target_title"],
           "PAYLOAD_SDK_REPOSITORY": build["lapy"]["sdk"]["repository"] + ".git",
           "PAYLOAD_SDK_COMMIT": build["lapy"]["sdk"]["revision"]}
    return [part for key, value in env.items() for part in ("-e", f"{key}={value}")]


def build_image(recipe: str, image: str) -> list[str]:
    """Air-gapped rebuilds require the existing images and populated source volumes."""
    if os.environ.get("PS5PCGL_RUNTIME_OFFLINE") == "1":
        return ["--pull=never", "--network=none", "-e", "GIT_ALLOW_PROTOCOL=file"]
    docker("build", "--platform", native_platform(), "-f", str(DOCKER_DIR / recipe), "-t", image,
           str(DOCKER_DIR), check=True)
    return []


def run_title_container(mode: str, pw: dict) -> None:
    platform = native_platform()
    options = build_image("Dockerfile.title", TITLE_IMAGE)
    out = OUT / "title-build"
    out.mkdir(parents=True, exist_ok=True)
    docker("run", "--rm", *options, "--platform", platform, "-v", f"{TITLE_VOLUME}:/work",
           "-v", f"{DOCKER_DIR}:/scripts:ro", "-v", f"{DOWNLOADS}:/downloads:ro",
           "-v", f"{PATCH_DIR}:/patches:ro", "-v", f"{out}:/out", *title_env(pw),
           TITLE_IMAGE, "bash", "/scripts/build-title.sh", mode, check=True)


def check_title_imports(directory: Path, *, child: bool = False) -> list[str]:
    """Fail closed for both fork titles and the unpatched control build."""
    prefix = "PW_CHILD" if child else "PW"
    try:
        imports = (directory / f"{prefix}_DYNAMIC_IMPORTS.txt").read_text().split()
        exports = (directory / f"{prefix}_EXPORTS.txt").read_text().splitlines()
        pairs = (row.split() for row in exports)
        if child:
            # Only the payload SDK stubs matching this ELF's DT_NEEDED.
            # The payload CRT can select libkernel_web or libkernel_sys.
            return native_imports.check_providers("pw_child.elf", imports, (symbol for _, symbol in pairs))
        binary = "pw.bin" if directory.name == "intitle" else "PPSA99995/eboot.bin"
        return native_imports.check_title_providers(binary, imports, pairs)
    except (OSError, ValueError, RuntimeError) as error:
        raise BuildError(f"{directory.name} import check: {error}") from error


def title_cmd(args) -> int:
    pw, _gbe = locks()
    problems = verify_tree()
    if problems:
        raise BuildError("verify first: " + "; ".join(problems))
    mode = "control" if args.control else "intitle" if getattr(args, "in_title", False) else "title"
    run_title_container(mode, pw)
    eboot = OUT / "title-build" / mode / "eboot.bin"
    imports = check_title_imports(eboot.parent)
    digest = rm.sha256_file(eboot)
    say(f"{mode} eboot.bin {digest} ({len(imports)} imports with title providers)")
    # pw_child.elf is an elfldr payload. Its SDK CRT has additional kernel
    # providers. Keep the payload CRT check separate from the title ABI.
    if not args.control and (eboot.parent / "pw_child.elf").is_file():
        check_title_imports(eboot.parent, child=True)
        ps5.check_payload(eboot.parent / "pw_child.elf")
    pinned = pw["fork"].get("control_eboot_sha256" if args.control else "in_title_eboot_sha256" if mode == "intitle"
                            else "eboot_sha256")
    if pinned and digest != pinned:
        # The build is reproducible: another digest means other inputs.
        raise BuildError(f"{mode} eboot.bin {digest} is not the locked {pinned}; review the change and update "
                         f"third_party/prospero-win/UPSTREAM.json")
    if args.control:
        with zipfile.ZipFile(DOWNLOADS / pw["release"]["file"]) as release:
            upstream = release.read(f"{TITLE_ID}/eboot.bin")
        ours = eboot.read_bytes()
        report = compare_eboots(ours, upstream)
        (OUT / "title-build/control/compare.json").write_text(json.dumps(report, indent=2) + "\n")
        say(f"control vs release: {json.dumps(report)}")
    return 0


def compare_eboots(ours: bytes, upstream: bytes) -> dict:
    """How far a rebuilt eboot.bin (or PRX module) is from the release's:
    same size, and which 4 KiB pages differ (import tables and the
    signature cover only a few)."""
    pages = sorted({i // 4096 for i in range(min(len(ours), len(upstream))) if ours[i] != upstream[i]})
    return {"identical": ours == upstream, "same_size": len(ours) == len(upstream),
            "size": len(ours), "release_size": len(upstream),
            "different_bytes": sum(1 for a, b in zip(ours, upstream) if a != b),
            "different_pages": pages}


def lapy_cmd(_args) -> int:
    pw, _gbe = locks()
    problems = verify_tree()
    if problems:
        raise BuildError("verify first: " + "; ".join(problems))
    run_title_container("lapy", pw)
    title = pw["build"]["lapy"]["target_title"]
    built = OUT / "title-build/lapy" / title
    manifest = json.loads((built / "lapy-manifest.json").read_text())
    if manifest.get("target_title") != title or manifest.get("mode") != "elf-helper" or \
            manifest.get("elf_sha256") != rm.sha256_file(built / "lapy.elf") or \
            "root_layout_probe_retry" not in manifest.get("features", []):
        raise BuildError("the Lapy helper's manifest does not describe its ELF")
    ps5.check_payload(built / "lapy.elf")
    if manifest["elf_sha256"] != pw["build"]["lapy"].get("helper_sha256", manifest["elf_sha256"]) or \
            manifest.get("protocol_sha256") != pw["build"]["lapy"].get("protocol_sha256", manifest.get("protocol_sha256")):
        raise BuildError(f"Lapy helper {manifest['elf_sha256']} or its protocol is not the locked one; review and "
                         f"update third_party/prospero-win/UPSTREAM.json")
    target = OUT / "lapy" / title
    shutil.rmtree(target, ignore_errors=True)
    shutil.copytree(built, target)
    shutil.copyfile(OUT / "title-build/lapy/PROVENANCE.txt", target / "PROVENANCE.txt")
    say(f"Lapy helper for {title}: {target / 'lapy.elf'} {manifest['elf_sha256']}")
    return 0


# ---- PS5 Wine modules (tools/build_wine_ps5.sh) --------------------------------------

WINE_PS5_VARIANTS = ("patched", "control")


def wine_ps5_env(pw: dict, jobs: int) -> list[str]:
    build, wine = pw["build"], pw["wine_ps5"]
    env = {"PW_REPOSITORY": pw["repository"] + ".git", "PW_COMMIT": pw["revision"],
           "WINE_REPOSITORY": build["wine"]["repository"], "WINE_COMMIT": build["wine"]["revision"],
           "PRX_FOUNDATION_REPOSITORY": wine["prx_foundation"]["repository"] + ".git",
           "PRX_FOUNDATION_COMMIT": wine["prx_foundation"]["revision"],
           "SDK_ZIP": build["payload_sdk"]["file"], "SDK_SHA256": build["payload_sdk"]["sha256"],
           "ZLIB_TARBALL": build["zlib"]["file"], "FREETYPE_TARBALL": wine["freetype"]["file"],
           "FREETYPE_SHA256": wine["freetype"]["sha256"], "UPSTREAM_ROOT": wine["upstream_root"],
           "JOBS": str(jobs)}
    if "ffmpeg" in wine:                      # since 0.2.0-ps5steam.4 (fork 0006 = PC5 0009)
        env.update(FFMPEG_REPOSITORY=wine["ffmpeg"]["repository"], FFMPEG_COMMIT=wine["ffmpeg"]["commit"])
    return [part for key, value in env.items() for part in ("-e", f"{key}={value}")]


def wine_ps5_container(variant: str) -> str:
    """Container name, and the name of the variant's volume (its build tree)."""
    return f"ps5steam-runtime-wineps5-{variant}"


def clang_rt_builtins() -> Path:
    """LLVM 18's x86-64 compiler-rt builtins, which RADV's link wants (tools/radv-link.sh) and the arm64 image lacks: the
    member of the Ubuntu deb third_party/radv/UPSTREAM.json pins, as scripts/radv_build.py exports it."""
    pin = json.loads((ROOT / "third_party/radv/UPSTREAM.json").read_text())["sources"]["clang_rt_builtins"]
    target = DOWNLOADS / "libclang_rt.builtins-x86_64.a"
    if target.is_file() and rm.sha256_file(target) == pin["member_sha256"]:
        return target
    for candidate in sorted((ROOT / ".toolchain/radv").glob("*/radv/lib/libclang_rt.builtins-x86_64.a")):
        if rm.sha256_file(candidate) == pin["member_sha256"]:
            DOWNLOADS.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(candidate, target)
            return target
    raise BuildError("no pinned libclang_rt.builtins-x86_64.a: run scripts/radv_build.py first (third_party/radv/UPSTREAM.json)")


def run_wine_ps5_container(variant: str, pw: dict, jobs: int, *, wintrust_only=False) -> None:
    platform = native_platform()
    options = build_image("Dockerfile.wineps5", WINEPS5_IMAGE)
    if wintrust_only:
        options += ["-e", "PROSPERO_WINTRUST_ONLY=1"]
    out = OUT / "wine-ps5"
    out.mkdir(parents=True, exist_ok=True)
    name = wine_ps5_container(variant)
    state = container_state(name)
    if state and state.startswith("running"):
        raise BuildError(f"{name} is already running; see runtime_build.py status")
    if state:
        docker("rm", name, check=True, capture_output=True)
    # The variant's volume is mounted at the parent of the release's build
    # root, so __FILE__ strings and the build_wine_ps5.sh layout match.
    parent = pw["wine_ps5"]["upstream_root"].rstrip("/").rsplit("/", 1)[0]
    # 0.2.0-ps5steam.15: RADV with PC5's patches (runtime_build.py radv) linked into libvulkan.prx (build_wine_ps5.sh --radv).
    radv = pw["wine_ps5"].get("radv") if variant == "patched" and not wintrust_only else None
    radv_args = ["-v", f"{radv['volume']}:/radv:ro", "-e", "PROSPERO_RADV=/radv/PS5_Vulkan",
                 "-v", f"{clang_rt_builtins()}:/usr/lib/llvm-18/lib/clang/18/lib/linux/libclang_rt.builtins-x86_64.a:ro"] if radv else []
    docker("run", "--name", name, *options, "--platform", platform, "-v", f"{WINEPS5_DEPS_VOLUME}:/work", *radv_args,
           "-v", f"{name}:{parent}", "-v", f"{DOCKER_DIR}:/scripts:ro", "-v", f"{DOWNLOADS}:/downloads:ro",
           "-v", f"{UPSTREAM_PATCH_DIR}:/upstream-patches:ro", "-v", f"{PATCH_DIR}:/patches:ro",
           "-v", f"{out}:/out", *wine_ps5_env(pw, jobs),
           # bash reads a script as it runs: a private copy keeps an edit of
           # docker/runtime from reaching a running build.
           WINEPS5_IMAGE, "bash", "-c", 'cp /scripts/build-wine-ps5.sh /tmp/build.sh && exec bash /tmp/build.sh "$0"',
           variant, check=True)
    docker("rm", name, check=True, capture_output=True)


def release_modules(release_zip: Path, folder: str = "x86_64-unix", suffix: str = ".prx") -> dict[str, bytes]:
    """The release's Wine modules of one folder of win/wine/lib/wine (the
    PRX modules of the Unix side by default), by file name."""
    prefix = f"{TITLE_ID}/{WINE_LIB_DIR}/{folder}/"
    with zipfile.ZipFile(release_zip) as archive:
        return {info.filename[len(prefix):]: archive.read(info) for info in archive.infolist()
                if info.filename.startswith(prefix) and info.filename.endswith(suffix)
                and "/" not in info.filename[len(prefix):]}


def pe_normalized(data: bytes) -> bytes:
    """A PE file with its COFF link time stamp and its optional header's
    checksum (which covers the stamp) set to 0: what tells two links of the
    same objects apart."""
    if len(data) < 0x40 or data[:2] != b"MZ":
        raise BuildError("not a PE file")
    pe = int.from_bytes(data[0x3c:0x40], "little")
    if pe + 24 + 68 > len(data) or data[pe:pe + 4] != b"PE\0\0":
        raise BuildError("not a PE file")
    out = bytearray(data)
    out[pe + 8:pe + 12] = bytes(4)                 # IMAGE_FILE_HEADER.TimeDateStamp
    out[pe + 24 + 64:pe + 24 + 68] = bytes(4)      # IMAGE_OPTIONAL_HEADER.CheckSum (PE32 and PE32+)
    return bytes(out)


def pe_sections(data: bytes) -> dict[str, tuple[int, bytes]]:
    """A PE file's sections as loaded: name -> (RVA, contents up to the
    virtual size, trailing zeros dropped). Independent of the file alignment
    and of the debug sections a strip removes."""
    pe_normalized(data)                            # a PE file at all
    pe = int.from_bytes(data[0x3c:0x40], "little")
    count = int.from_bytes(data[pe + 6:pe + 8], "little")
    optional = int.from_bytes(data[pe + 20:pe + 22], "little")
    sections = {}
    for i in range(count):
        at = pe + 24 + optional + 40 * i
        if at + 40 > len(data):
            raise BuildError("not a PE file")
        name = data[at:at + 8].rstrip(b"\0").decode("ascii", "replace")
        vsize, rva, rsize, raw = (int.from_bytes(data[at + 8 + 4 * k:at + 12 + 4 * k], "little") for k in range(4))
        sections[name] = (rva, data[raw:raw + min(vsize, rsize)].rstrip(b"\0"))
    return sections


# Sections that differ between two builds of the same code: the build id
# (a hash over the debug information) and the debug information itself.
PE_BUILD_SECTIONS = (".buildid",)


def pe_code_identical(ours: bytes, theirs: bytes) -> bool:
    """Same sections at the same addresses with the same contents, debug
    information and the build id aside (a stripped build against an
    unstripped one of the same code is identical this way)."""
    def loaded(data: bytes) -> dict:
        return {k: v for k, v in pe_sections(data).items()
                if k not in PE_BUILD_SECTIONS and not k.startswith((".debug", "/"))}
    return loaded(ours) == loaded(theirs)


def compare_pe_modules(built: Path, release_zip: Path, *, host_form: Path | None = None) -> dict:
    """Each built PE module (built/<arch>-windows/*.dll) against the
    release's: identical, or identical but for the link stamp and checksum
    (normalized). host_form: the same modules stripped as a host Wine install
    strips them, for the release's modules that come from its host Wine."""
    report = {}
    for arch in WINE_PE_ARCHS:
        release = release_modules(release_zip, arch, ".dll")
        for path in sorted((built / arch).glob("*.dll")):
            ours = path.read_bytes()
            entry = {"sha256": hashlib.sha256(ours).hexdigest(), "size": len(ours)}
            upstream = release.get(path.name)
            if upstream is not None:
                entry["release_sha256"] = hashlib.sha256(upstream).hexdigest()
                entry["release_size"] = len(upstream)
                entry["identical"] = ours == upstream
                entry["normalized_identical"] = pe_normalized(ours) == pe_normalized(upstream)
                entry["code_identical"] = pe_code_identical(ours, upstream)
                stripped = host_form / arch / path.name if host_form else None
                if stripped and stripped.is_file():
                    entry["stripped_normalized_identical"] = pe_normalized(stripped.read_bytes()) == pe_normalized(upstream)
            report[f"{arch}/{path.name}"] = entry
    return report


def compare_modules(built: Path, release: dict[str, bytes]) -> dict:
    """Each built module against the release's module of the same name."""
    report = {}
    for path in sorted(built.glob("*.prx")):
        ours = path.read_bytes()
        entry = {"sha256": hashlib.sha256(ours).hexdigest(), "size": len(ours)}
        if path.name in release:
            upstream = release[path.name]
            entry["release_sha256"] = hashlib.sha256(upstream).hexdigest()
            entry.update({k: v for k, v in compare_eboots(ours, upstream).items() if k != "different_pages"})
        report[path.name] = entry
    return report


def built_module(built: Path, name: str) -> Path:
    """Where a finished build keeps a module named as wine_ps5.ship names it."""
    folder, _, base = name.partition("/")
    return built / "prx" / base if folder == "x86_64-unix" else built / "pe" / folder / base


def wine_ps5_outputs(pw: dict, variant: str = "patched") -> dict[str, Path]:
    """The shipped modules of a finished build, checked against their pins."""
    built = OUT / "wine-ps5" / variant
    modules, changes = {}, []
    for name in pw["wine_ps5"]["ship"]:
        path = built_module(built, name)
        if not path.is_file():
            raise BuildError(f"no {path.relative_to(OUT)}: run runtime_build.py wine-ps5")
        pinned = pw["wine_ps5"]["modules_sha256"].get(name)
        digest = rm.sha256_file(path)
        if pinned and digest != pinned:
            changes.append(f"{name} {pinned} -> {digest}")
        modules[name] = path
    if changes:
        raise BuildError("unexpected Wine changes:\n" + "\n".join(changes))
    return modules


paired_pe = rr.paired_pe


def paired_path(name: str) -> Path:
    folder = OUT / "wine-ps5/patched"
    if (folder / "wintrust").is_dir():
        folder /= "wintrust"
    return built_module(folder, name)


def check_paired(name: str, spec: dict, path: Path) -> Path:
    if (not spec["sha256"] or path.is_symlink() or not path.is_file() or
            path.stat().st_size != spec["size"] or rm.sha256_file(path) != spec["sha256"]):
        raise BuildError(f"unrecorded or changed {name}, run runtime47.py record")
    return path


def paired_outputs(pw: dict) -> dict[str, Path]:
    return {name: check_paired(name, spec, paired_path(name)) for name, spec in paired_pe(pw).items()}


def wine_ps5_cmd(args) -> int:
    pw, _gbe = locks()
    if "wine_ps5" not in pw:
        raise BuildError("UPSTREAM.json has no wine_ps5 section")
    problems = verify_tree()
    if problems:
        raise BuildError("verify first: " + "; ".join(problems))
    variant = "control" if args.control else "patched"
    if args.wintrust_only:
        if args.control or not paired_pe(pw):
            raise BuildError("--wintrust-only needs the patched wintrust overlay")
        run_wine_ps5_container(variant, pw, args.jobs, wintrust_only=True)
        return 0
    run_wine_ps5_container(variant, pw, args.jobs)
    built = OUT / "wine-ps5" / variant
    release_zip = DOWNLOADS / pw["release"]["file"]
    report = compare_modules(built / "prx", release_modules(release_zip))
    (built / "compare.json").write_text(json.dumps(report, indent=2) + "\n")
    for name, entry in report.items():
        say(f"{variant} {name} {entry['sha256'][:12]} " + (
            "identical to the release" if entry.get("identical") else
            f"vs release: {entry.get('different_bytes', '-')} bytes differ, size {entry['size']} "
            f"(release {entry.get('release_size', '-')})"))
    pe = compare_pe_modules(built / "pe", release_zip, host_form=built / "pe-stripped")
    (built / "compare-pe.json").write_text(json.dumps(pe, indent=2) + "\n")
    for name, entry in pe.items():
        say(f"{variant} {name} {entry['sha256'][:12]} " + (
            "identical to the release" if entry.get("identical") else
            "the release's but for the link stamp" if entry.get("normalized_identical") else
            "stripped: the release's but for the link stamp" if entry.get("stripped_normalized_identical") else
            "the release's code (debug information and build id aside)" if entry.get("code_identical") else
            "differs from the release" if "release_sha256" in entry else "not in the release"))
    if variant == "patched":
        for name, path in wine_ps5_outputs(pw, variant).items():
            say(f"ship {name} {rm.sha256_file(path)}")
    return 0


def template_env(pw: dict, jobs: int, stop_after_wine: bool, wine_build: str = "upstream") -> list[str]:
    build = pw["build"]
    env = {"PW_REPOSITORY": pw["repository"] + ".git", "PW_COMMIT": pw["revision"],
           "WINE_REPOSITORY": build["wine"]["repository"], "WINE_COMMIT": build["wine"]["revision"],
           "TEMPLATE_VERSION": pw["fork"]["runtime_version"], "DXVK_ARCHIVE": build["dxvk"]["file"],
           "DXVK_VERSION": build["dxvk"]["version"], "RELEASE_ZIP": pw["release"]["file"], "JOBS": str(jobs),
           "WINE_BUILD": wine_build}
    if stop_after_wine:
        env["STOP_AFTER"] = "wine"
    return [part for key, value in env.items() for part in ("-e", f"{key}={value}")]


def wine_build_choice(requested: str) -> str:
    """cross on an arm64 host (an emulated Wine build takes many hours),
    upstream elsewhere."""
    if requested != "auto":
        return requested
    return "cross" if native_platform() == "linux/arm64" else "upstream"


def container_state(name: str) -> str | None:
    result = docker("inspect", "-f", "{{.State.Status}} {{.State.ExitCode}}", name, capture_output=True, text=True)
    return result.stdout.strip() if result.returncode == 0 else None


RUNNER_PID = "runner.pid"


def runner_command(pid: int) -> str:
    """Command line of a process ("" when it is gone or ps fails)."""
    try:
        result = subprocess.run(["ps", "-p", str(pid), "-o", "command="], capture_output=True, text=True, timeout=10)
    except (OSError, subprocess.SubprocessError):
        return ""
    return result.stdout.strip() if result.returncode == 0 else ""


def runner_alive(out: Path) -> int | None:
    """PID of a running background template runner, if any. runner.pid
    outlives its runner, and the system reuses PIDs: the process must still
    be this script's template command."""
    try:
        pid = int((out / RUNNER_PID).read_text().split()[0])
        if pid <= 0:
            return None
        os.kill(pid, 0)
    except (OSError, ValueError, IndexError):
        return None
    line = runner_command(pid)
    return pid if "runtime_build.py" in line and " template" in line else None


def run_cross_wine(pw: dict, jobs: int, out: Path) -> None:
    """The cross-built host Wine plus the DBT, in the native-architecture
    container; waits for an instance that is already running."""
    state = container_state(CROSS_CONTAINER)
    if state and state.startswith("running"):
        say(f"{CROSS_CONTAINER} is already running; waiting for it")
        result = docker("wait", CROSS_CONTAINER, capture_output=True, text=True, check=True)
        if result.stdout.strip() != "0":
            raise BuildError(f"{CROSS_CONTAINER} exited with {result.stdout.strip()}; see "
                             f"docker logs {CROSS_CONTAINER}")
    platform = native_platform()
    docker("build", "--platform", platform, "-f", str(DOCKER_DIR / "Dockerfile.winecross"), "-t", CROSS_IMAGE,
           str(DOCKER_DIR), check=True)
    if container_state(CROSS_CONTAINER):
        docker("rm", CROSS_CONTAINER, check=True, capture_output=True)
    # Both scripts are idempotent: a finished Wine and DBT return at once.
    docker("run", "--name", CROSS_CONTAINER, "--platform", platform, "-v", f"{WINE_VOLUME}:/work",
           "-v", f"{DOCKER_DIR}:/scripts:ro", "-v", f"{out}:/out", *template_env(pw, jobs, False, "cross"),
           CROSS_IMAGE, "sh", "-c", "sh /scripts/build-host-wine-cross.sh && sh /scripts/build-host-dbt.sh",
           check=True)


def template_cmd(args) -> int:
    pw, _gbe = locks()
    problems = verify_tree()
    if problems:
        raise BuildError("verify first: " + "; ".join(problems))
    out = OUT / "template-build"
    out.mkdir(parents=True, exist_ok=True)
    state = container_state(TEMPLATE_CONTAINER)
    if state and state.startswith("running"):
        say(f"{TEMPLATE_CONTAINER} is already running; see runtime_build.py status")
        return 0
    wine_build = wine_build_choice(args.wine_build)
    if args.detach:
        pid = runner_alive(out)
        if pid and pid != os.getpid():
            say(f"a template runner (pid {pid}) is already working; see runtime_build.py status")
            return 0
        argv = [sys.executable, str(Path(__file__).resolve()), "template", "--jobs", str(args.jobs),
                "--wine-build", wine_build] + (["--stop-after-wine"] if args.stop_after_wine else [])
        with (out / "runner.log").open("ab") as log:
            child = subprocess.Popen(argv, stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT,
                                     start_new_session=True, cwd=ROOT)
        (out / RUNNER_PID).write_text(f"{child.pid} {wine_build}\n")
        say(f"template runner started in the background (pid {child.pid}, Wine {wine_build}); "
            f"runtime_build.py status, log {out / 'runner.log'}")
        return 0
    say(f"template: Wine build {wine_build}")
    if wine_build == "cross":
        run_cross_wine(pw, args.jobs, out)
    docker("build", "--platform", "linux/amd64", "-f", str(DOCKER_DIR / "Dockerfile.wine"), "-t", WINE_IMAGE,
           str(DOCKER_DIR), check=True)
    if container_state(TEMPLATE_CONTAINER):
        docker("rm", TEMPLATE_CONTAINER, check=True, capture_output=True)
    mounts, extra_env = [], []
    if "components" in pw and not args.stop_after_wine:
        # The same overlay and registries template-overlay adds to the previous template's files.
        overlay = out / "overlay"
        shutil.rmtree(overlay, ignore_errors=True)
        for rel, source in complete_overlay(pw).items():
            (overlay / rel).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, overlay / rel)
        mounts = ["-v", f"{overlay}:/overlay:ro"]
        extra_env = ["-e", "TEMPLATE_REGISTRIES=" + " ".join(p.name for p in template_registries(pw))]
    docker("run", "--name", TEMPLATE_CONTAINER, "--platform", "linux/amd64", "-v", f"{WINE_VOLUME}:/work",
           "-v", f"{DOCKER_DIR}:/scripts:ro", "-v", f"{DOWNLOADS}:/downloads:ro", "-v", f"{out}:/out", *mounts,
           *template_env(pw, args.jobs, args.stop_after_wine, wine_build), *extra_env, WINE_IMAGE,
           "sh", "/scripts/build-template.sh", check=True)
    version = pw["fork"]["runtime_version"]
    if not args.stop_after_wine:
        zip_path = out / rm.template_zip_name(version)
        if not zip_path.is_file():
            raise BuildError(f"the template build finished without {zip_path.name}")
        say(f"template {zip_path.name} {rm.sha256_file(zip_path)}")
    return 0


def status_report() -> dict:
    pw, gbe = locks()
    report: dict = {"downloads_ok": not verify_tree(), "artifacts": {}}
    out = OUT / "template-build"
    progress = (out / "progress.log").read_text().splitlines() if (out / "progress.log").is_file() else []
    report["template"] = {"progress": progress[-6:]}
    pid = runner_alive(out)
    report["template"]["runner"] = f"running (pid {pid})" if pid else None
    if shutil.which("docker"):
        for key, name, script in (("container", TEMPLATE_CONTAINER, WINE_PROGRESS),
                                  ("cross_container", CROSS_CONTAINER, CROSS_PROGRESS)):
            state = container_state(name)
            report["template"][key] = state
            if not (state and state.startswith("running")):
                continue
            counts = docker("exec", name, "sh", "-c", script, capture_output=True, text=True).stdout.split()
            if len(counts) == 2 and all(c.isdigit() for c in counts) and int(counts[1]) and int(counts[0]):
                done, total = map(int, counts)
                report["template"]["wine_modules"] = f"{done}/{total}"
                report["template"]["estimate_percent"] = min(99, done * 100 // total)
    wine_log = OUT / "wine-ps5/progress.log"
    report["wine_ps5"] = {"progress": wine_log.read_text().splitlines()[-4:] if wine_log.is_file() else []}
    if shutil.which("docker"):
        for variant in WINE_PS5_VARIANTS:
            report["wine_ps5"][variant] = container_state(wine_ps5_container(variant))
    version = pw["fork"]["runtime_version"]
    for name, path in {"title_eboot": OUT / "title-build/title/eboot.bin",
                       "wine_ps5_ntdll": OUT / "wine-ps5/patched/prx/ntdll.prx",
                       "lapy": OUT / "lapy" / pw["build"]["lapy"]["target_title"] / "lapy.elf",
                       "gbe": OUT / "gbe" / gbe["tag"] / "gbe.json",
                       "template_zip": out / rm.template_zip_name(version),
                       "components": COMPONENTS / "vkd3d-proton/x64/d3d12.dll",
                       "package_zip": OUT / "package" / version / f"{rm.runtime_family(version)}-runtime-{version}.zip"}.items():
        report["artifacts"][name] = rm.sha256_file(path) if path.is_file() else None
    return report


def status_cmd(_args) -> int:
    print(json.dumps(status_report(), indent=2))
    return 0


# ---- components (0.2.0-ps5steam.4: Wine Mono, VKD3D-Proton, winemono-support's .NET) -------

def tree_files(root: Path) -> dict[str, str]:
    """Relative path -> SHA-256 of every file of a tree (a link or special file is an error)."""
    files, _dirs = rm.scan(root, exec_paths=lambda path, mode: False)
    return {f["path"]: f["sha256"] for f in files}


def tree_digest(files: dict[str, str]) -> str:
    """One digest for a tree: SHA-256 of its sorted "sha256  path" lines (as sha256sum prints them)."""
    return hashlib.sha256("".join(f"{files[k]}  {k}\n" for k in sorted(files)).encode()).hexdigest()


def check_tree(root: Path, spec: dict, what: str) -> dict[str, str]:
    files = tree_files(root)
    if len(files) != spec["files"] or tree_digest(files) != spec["tree_sha256"]:
        raise BuildError(f"{what}: {len(files)} files, tree {tree_digest(files)}; the pin is {spec['files']} files, "
                         f"{spec['tree_sha256']} (review and update UPSTREAM.json)")
    return files


def mono_api(rel: str) -> bool:
    """lib/mono/*-api: the compiler's reference assemblies, never loaded at run time (docs/research/WINE_MONO.md §9)."""
    parts = rel.split("/")
    return len(parts) >= 3 and parts[0] == "lib" and parts[1] == "mono" and parts[2].endswith("-api")


def mono_extract(archive: Path, target: Path, spec: dict) -> dict[str, str]:
    """Wine Mono from its pinned tarball without lib/mono/*-api and without its symbolic links. Checked against
    the pin."""
    top = f"wine-mono-{spec['version']}"
    staging = target.with_name(target.name + ".part")
    shutil.rmtree(staging, ignore_errors=True)
    staging.mkdir(parents=True)
    links = {}
    with tarfile.open(archive) as tar:
        for member in tar:
            name = member.name.rstrip("/")
            if name == top or member.isdir():
                continue
            if not name.startswith(top + "/"):
                raise BuildError(f"Wine Mono member {member.name!r} is outside {top}/")
            rel = name[len(top) + 1:]
            if rm.path_problem(rel):
                raise BuildError(f"Wine Mono member {member.name!r} is not a safe path")
            if mono_api(rel):
                continue
            if member.issym():
                links[rel] = member.linkname
            elif member.isfile():
                (staging / rel).parent.mkdir(parents=True, exist_ok=True)
                with tar.extractfile(member) as source, (staging / rel).open("wb") as handle:
                    shutil.copyfileobj(source, handle, 1 << 20)
            else:
                raise BuildError(f"Wine Mono member {member.name!r} is neither a file nor a link")
    # The links (156: lib/mono/4.0 and 4.5 facades into the GAC or *-api, msbuild/xbuild tools) are left out, as
    # in the copy on the console since 2026-10-27 (codecs_build.py stage): the console has no links and Mono
    # finds those strong-named assemblies in its GAC (lib/mono/gac). Recorded in the pin (links_dropped).
    if len(links) != spec.get("links_dropped", len(links)):
        raise BuildError(f"Wine Mono has {len(links)} links, the pin says {spec['links_dropped']}")
    files = check_tree(staging, spec, "Wine Mono")
    shutil.rmtree(target, ignore_errors=True)
    os.replace(staging, target)
    return files


def component_dirs() -> dict[str, Path]:
    return {"wine_mono": COMPONENTS / "wine-mono", "vkd3d_proton": COMPONENTS / "vkd3d-proton",
            "dotnet": COMPONENTS / "dotnet", "openal_soft": COMPONENTS / "openal-soft", "dxvk": COMPONENTS / "dxvk",
            "dxvk3": COMPONENTS / "dxvk3", "beamng_dxvk": COMPONENTS / "beamng-dxvk", "remedy": COMPONENTS / "remedy",
            "deathloop": COMPONENTS / "deathloop",
            "zink": COMPONENTS / "zink", "liberation_fonts": COMPONENTS / "liberation-fonts"}


def deb_members(archive: Path) -> dict[str, bytes]:
    """The members of a Debian package (an ar archive): debian-binary, control.tar.*, data.tar.*."""
    data = archive.read_bytes()
    if not data.startswith(b"!<arch>\n"):
        raise BuildError(f"{archive.name} is not a Debian package")
    members, at = {}, 8
    while at + 60 <= len(data):
        header = data[at:at + 60]
        name, size = header[:16].decode("ascii").strip().rstrip("/"), int(header[48:58].decode("ascii").strip())
        if header[58:60] != b"`\n" or at + 60 + size > len(data):
            raise BuildError(f"{archive.name}: a malformed member header")
        members[name] = data[at + 60:at + 60 + size]
        at += 60 + size + (size & 1)
    return members


def liberation_extract(archive: Path, spec: dict) -> dict[str, bytes]:
    """0.2.0-ps5steam.19 (M1): the Liberation fonts of the pinned fonts-liberation package, each under the Windows
    name it stands in for (arial.ttf = LiberationSans-Regular.ttf, ...), checked against the pin."""
    members = deb_members(archive)
    if "data.tar.zst" not in members:
        raise BuildError(f"{archive.name} has no data.tar.zst")
    try:
        from compression import zstd       # Python 3.14
    except ImportError:
        raise BuildError("the Liberation fonts need Python 3.14 (compression.zstd) for the package's data.tar.zst") from None
    wanted = {f"./{spec['folder']}/{entry['from']}": name for name, entry in spec["fonts"].items()}
    fonts = {}
    with tarfile.open(fileobj=io.BytesIO(zstd.decompress(members["data.tar.zst"]))) as tar:
        for member in tar:
            if member.name in wanted and member.isfile():
                data = tar.extractfile(member).read()
                name = wanted[member.name]
                if hashlib.sha256(data).hexdigest() != spec["fonts"][name]["sha256"]:
                    raise BuildError(f"Liberation fonts: {member.name} is not the pinned {spec['fonts'][name]['sha256']}")
                fonts[name] = data
    if set(fonts) != set(spec["fonts"]):
        raise BuildError(f"Liberation fonts: {sorted(set(spec['fonts']) - set(fonts))} missing from {archive.name}")
    return fonts


def stage_copy(source: Path, target: Path, files: dict[str, str], what: str) -> None:
    """Copy listed files (relative path -> pinned SHA-256) from source to a fresh target."""
    staging = target.with_name(target.name + ".part")
    shutil.rmtree(staging, ignore_errors=True)
    for rel, digest in files.items():
        src = source / rel
        if not src.is_file() or src.is_symlink() or rm.sha256_file(src) != digest:
            raise BuildError(f"{what}: {src} missing or not the pinned {digest}")
        (staging / rel).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(src, staging / rel)
    shutil.rmtree(target, ignore_errors=True)
    os.replace(staging, target)


ZINK_PATCH_DIR = PATCH_DIR / "zink"


def zink_patch_problems(zink: dict) -> list[str]:
    """patches/zink against components.zink.patches ([{file: "zink/NNNN-*.patch", sha256, origin}], applied in order)."""
    listed = {p["file"]: p["sha256"] for p in zink.get("patches", [])}
    present = {f"zink/{p.name}" for p in ZINK_PATCH_DIR.glob("*.patch")}
    problems = [f"components.zink: {name} is {'not in the lock' if name in present else 'missing'}"
                for name in sorted(present ^ set(listed))]
    problems += [f"components.zink: {name} changed (update UPSTREAM.json after review)"
                 for name in sorted(present & set(listed)) if rm.sha256_file(PATCH_DIR / name) != listed[name]]
    if list(listed) != sorted(listed):
        problems.append("components.zink: patches are not listed in the order they apply")
    if bool(listed) != bool(zink.get("patched_revision")):
        problems.append("components.zink: patched_revision goes with patches (the pin with patches/zink as one commit)")
    return problems


def zink_cmd(args) -> int:
    """Mesa WGL/Zink at Playden's PS5_Mesa revision (0.2.0-ps5steam.15) by the fork's tools/build_mesa_zink.sh, in
    linux/amd64 ubuntu (llvm-mingw's pinned archive is x86-64), into .toolchain/runtime/components/zink-build.
    0.2.0-ps5steam.23: with our patches/zink (components.zink.patches) as one commit on that pin (patched_revision)."""
    pw, _gbe = locks()
    zink = pw.get("components", {}).get("zink")
    if not zink:
        raise BuildError("UPSTREAM.json has no components.zink")
    if (problems := zink_patch_problems(zink)):
        raise BuildError("; ".join(problems))
    patches = ["-v", f"{ZINK_PATCH_DIR}:/patches:ro"] if zink.get("patches") else []
    out = COMPONENTS / "zink-build"
    out.mkdir(parents=True, exist_ok=True)
    log = ROOT / ".local/zink.log"
    with log.open("w") as handle:
        result = subprocess.run(["docker", "run", "--rm", "--platform", "linux/amd64", "-v", f"{zink['volume']}:/w",
                                 "-v", f"{ROOT / 'docker/zink/tools'}:/fork:ro", "-v", f"{ROOT / 'docker/zink/build-zink.sh'}:/build.sh:ro",
                                 *patches, "-v", f"{out}:/out", "-e", f"MESA_URL={zink['repository']}", "-e", f"MESA_COMMIT={zink['commit']}",
                                 "-e", f"LLVM_MINGW_URL={zink['llvm_mingw']['url']}", "-e", f"JOBS={args.jobs}",
                                 zink["image"], "bash", "/build.sh"], stdout=handle, stderr=subprocess.STDOUT)
    if result.returncode:
        raise BuildError(f"the Zink build failed: see {log.relative_to(ROOT)}")
    revision = zink.get("patched_revision") or zink["commit"]
    if f"Zink: PS5_Mesa {zink['commit']} with {len(zink.get('patches', []))} patches is {revision}" not in log.read_text():
        raise BuildError(f"Zink is not the pinned {revision[:12]}: see {log.relative_to(ROOT)}")
    for rel, digest in zink["dlls"].items():
        got = rm.sha256_file(out / "artifacts" / rel)
        if digest and got != digest:
            raise BuildError(f"Zink {rel} {got} is not the pinned {digest}")
        say(f"Zink {rel} {got}")
    return 0


def radv_cmd(args) -> int:
    """RADV for libvulkan.prx (0.2.0-ps5steam.15): PS5_Vulkan + PS5_Mesa with PC5's patches/radv, in the ps5steam-radv
    image (scripts/radv_build.py builds it), into the wine_ps5.radv volume that wine-ps5 links from."""
    pw, _gbe = locks()
    radv = pw["wine_ps5"].get("radv")
    if not radv:
        raise BuildError("UPSTREAM.json has no wine_ps5.radv")
    for entry in radv["patches"]:
        if rm.sha256_file(PATCH_DIR / entry["file"]) != entry["sha256"]:
            raise BuildError(f"{entry['file']} is not the pinned {entry['sha256']}")
    log = ROOT / ".local/radv-title.log"
    log.parent.mkdir(parents=True, exist_ok=True)
    with log.open("w") as out:
        result = subprocess.run(["docker", "run", "--rm", "-v", f"{radv['volume']}:/w", "-v", f"{PATCH_DIR / 'radv'}:/patches:ro",
                                 "-v", f"{ROOT / 'docker/radv-title/build-radv-title.sh'}:/build.sh:ro",
                                 "-e", f"VULKAN_REVISION={radv['ps5_vulkan']['revision']}", "-e", f"VULKAN_URL={radv['ps5_vulkan']['repository']}",
                                 "-e", f"MESA_URL={radv['ps5_mesa']['repository']}", "-e", f"SDK_URL={radv['payload_sdk']['repository']}",
                                 "-e", f"JOBS={args.jobs}", "ps5steam-radv:1", "bash", "/build.sh"], stdout=out, stderr=subprocess.STDOUT)
    text = log.read_text()
    if result.returncode:
        raise BuildError(f"the RADV build failed: see {log.relative_to(ROOT)}")
    if f"revision: {radv['ps5_mesa']['patched_revision']}" not in text or f"archive sha256: {radv['archive_sha256']}" not in text:
        raise BuildError(f"RADV is not the pinned {radv['ps5_mesa']['patched_revision'][:12]} / {radv['archive_sha256'][:12]}: see {log.name}")
    say(f"RADV {radv['ps5_mesa']['patched_revision'][:12]}: archive {radv['archive_sha256']}")
    return 0


def components_cmd(args) -> int:
    pw, _gbe = locks()
    comps = pw.get("components")
    if not comps:
        raise BuildError("UPSTREAM.json has no components")
    dirs = component_dirs()
    source = Path(args.source).resolve()
    mono = comps["wine_mono"]
    files = mono_extract(DOWNLOADS / mono["file"], dirs["wine_mono"] / f"wine-mono-{mono['version']}", mono)
    shutil.copyfile(DOWNLOADS / mono["copying"]["file"], dirs["wine_mono"] / "COPYING")
    say(f"Wine Mono {mono['version']}: {len(files)} files (without lib/mono/*-api)")
    vkd3d = comps["vkd3d_proton"]
    stage_copy(source / vkd3d["from"], dirs["vkd3d_proton"],
               {**vkd3d["dlls"], **{f"licenses/{k}": v for k, v in vkd3d["licenses"].items()}}, "VKD3D-Proton")
    say(f"VKD3D-Proton {vkd3d['version']}: {len(vkd3d['dlls'])} DLLs")
    dotnet = comps["dotnet"]
    tree = source / dotnet["from"]
    stage_copy(tree, dirs["dotnet"] / dotnet["to"], check_tree(tree, dotnet, "Microsoft.NET"), "Microsoft.NET")
    say(f"winemono-support Microsoft.NET: {dotnet['files']} files")
    if (oal := comps.get("openal_soft")):
        # 0.2.0-ps5steam.15: OpenAL Soft's release DLLs (soft_oal.dll as OpenAL32.dll) and licences, from the pinned zip.
        staging = dirs["openal_soft"].with_name("openal-soft.part")
        shutil.rmtree(staging, ignore_errors=True)
        with zipfile.ZipFile(DOWNLOADS / oal["file"]) as archive:
            for rel, entry in {**oal["dlls"], **{f"licenses/{k}": v for k, v in oal["licenses"].items()}}.items():
                data = archive.read(entry["from"])
                if hashlib.sha256(data).hexdigest() != entry["sha256"]:
                    raise BuildError(f"OpenAL Soft: {entry['from']} is not the pinned {entry['sha256']}")
                (staging / rel).parent.mkdir(parents=True, exist_ok=True)
                (staging / rel).write_bytes(data)
        shutil.rmtree(dirs["openal_soft"], ignore_errors=True)
        os.replace(staging, dirs["openal_soft"])
        say(f"OpenAL Soft {oal['version']}: {len(oal['dlls'])} DLLs")
    if (dxvk := comps.get("dxvk")):
        # 0.2.0-ps5steam.15: DXVK prospero3 with PC5's patches (runtime04_pe.py dxvk-build) in place of prospero2.
        stage_copy(source / dxvk["from"], dirs["dxvk"],
                   {**dxvk["dlls"], **{f"licenses/{k}": v for k, v in dxvk["licenses"].items()}}, "DXVK")
        say(f"DXVK {dxvk['build']}: {len(dxvk['dlls'])} DLLs")
    if (dxvk3 := comps.get("dxvk3")):
        # 0.2.0-ps5steam.23 (C37, capability dxvk3): DXVK 3.1.1 + patches/dxvk3 (runtime04_pe.py dxvk3-build), not in
        # the template: beside the title (<title>/dxvk3/{x64,x86}), the launcher copies it into a prefix whose profile asks.
        stage_copy(source / dxvk3["from"], dirs["dxvk3"],
                   {**dxvk3["dlls"], **{f"licenses/{k}": v for k, v in dxvk3["licenses"].items()}}, "DXVK 3")
        say(f"DXVK {dxvk3['build']}: {len(dxvk3['dlls'])} DLLs")
    if (beam := comps.get("beamng_dxvk")):
        # 0.2.0-ps5pcgl.43: BeamNG's own x64 d3d11.dll beside the title; the launcher copies it into that game's prefix.
        stage_copy(source / beam["from"], dirs["beamng_dxvk"], beam["dlls"], "BeamNG DXVK")
        say(f"BeamNG DXVK {beam['build']}: {len(beam['dlls'])} DLL")
    for name in ("remedy", "deathloop"):
        if (kit := comps.get(name)):
            stage_copy(source / kit["from"], dirs[name], {k: v["sha256"] for k, v in kit["files"].items()}, name)
            say(f"{name} {kit['build']}: {len(kit['files'])} files")
    if (zink := comps.get("zink")):
        # 0.2.0-ps5steam.15: Mesa WGL/Zink at Playden's PS5_Mesa revision (runtime_build.py zink) in place of the release's.
        stage_copy(COMPONENTS / "zink-build/artifacts", dirs["zink"], zink["dlls"], "Zink")
        say(f"Zink {(zink.get('patched_revision') or zink['commit'])[:12]}: {len(zink['dlls'])} DLLs")
    if (lib := comps.get("liberation_fonts")):
        # 0.2.0-ps5steam.19 (M1): Liberation as Arial, Times New Roman and Courier New, from the pinned package.
        staging = dirs["liberation_fonts"].with_name("liberation-fonts.part")
        shutil.rmtree(staging, ignore_errors=True)
        (staging / "fonts").mkdir(parents=True)
        for name, data in liberation_extract(DOWNLOADS / lib["file"], lib).items():
            (staging / "fonts" / name).write_bytes(data)
        shutil.copyfile(DOWNLOADS / lib["license_file"]["file"], staging / "LICENSE")
        shutil.rmtree(dirs["liberation_fonts"], ignore_errors=True)
        os.replace(staging, dirs["liberation_fonts"])
        say(f"Liberation fonts {lib['version']}: {len(lib['fonts'])} fonts")
    return 0


def components_ready(pw: dict) -> dict[str, Path]:
    """The staged components, checked again against their pins."""
    comps, dirs = pw["components"], component_dirs()
    mono = comps["wine_mono"]
    try:
        check_tree(dirs["wine_mono"] / f"wine-mono-{mono['version']}", mono, "Wine Mono")
        for rel, digest in comps["vkd3d_proton"]["dlls"].items():
            if rm.sha256_file(dirs["vkd3d_proton"] / rel) != digest:
                raise BuildError(f"VKD3D-Proton {rel} is not the pinned {digest}")
        check_tree(dirs["dotnet"] / comps["dotnet"]["to"], comps["dotnet"], "Microsoft.NET")
        if rm.sha256_file(dirs["wine_mono"] / "COPYING") != mono["copying"]["sha256"]:
            raise BuildError("Wine Mono COPYING is not the pinned one")
        oal = comps.get("openal_soft")
        for rel, entry in ({**oal["dlls"], **{f"licenses/{k}": v for k, v in oal["licenses"].items()}}.items() if oal else ()):
            if rm.sha256_file(dirs["openal_soft"] / rel) != entry["sha256"]:
                raise BuildError(f"OpenAL Soft {rel} is not the pinned {entry['sha256']}")
        for rel, digest in comps.get("dxvk", {}).get("dlls", {}).items():
            if rm.sha256_file(dirs["dxvk"] / rel) != digest:
                raise BuildError(f"DXVK {rel} is not the pinned {digest}")
        for rel, digest in comps.get("dxvk3", {}).get("dlls", {}).items():
            if rm.sha256_file(dirs["dxvk3"] / rel) != digest:
                raise BuildError(f"DXVK 3 {rel} is not the pinned {digest}")
        for rel, digest in comps.get("beamng_dxvk", {}).get("dlls", {}).items():
            if rm.sha256_file(dirs["beamng_dxvk"] / rel) != digest:
                raise BuildError(f"BeamNG DXVK {rel} is not the pinned {digest}")
        for name in ("remedy", "deathloop"):
            for rel, entry in comps.get(name, {}).get("files", {}).items():
                if rm.sha256_file(dirs[name] / rel) != entry["sha256"]:
                    raise BuildError(f"{name} {rel} is not the pinned {entry['sha256']}")
        for rel, digest in comps.get("zink", {}).get("dlls", {}).items():
            if rm.sha256_file(dirs["zink"] / rel) != digest:
                raise BuildError(f"Zink {rel} is not the pinned {digest}")
        if (lib := comps.get("liberation_fonts")):
            for name, entry in lib["fonts"].items():
                if rm.sha256_file(dirs["liberation_fonts"] / "fonts" / name) != entry["sha256"]:
                    raise BuildError(f"Liberation fonts {name} is not the pinned {entry['sha256']}")
            if rm.sha256_file(dirs["liberation_fonts"] / "LICENSE") != lib["license_file"]["sha256"]:
                raise BuildError("Liberation fonts LICENSE is not the pinned one")
    except FileNotFoundError as error:
        raise BuildError(f"components not staged ({error.filename}): run runtime_build.py components") from None
    return dirs


def template_cjk_files(pw: dict) -> dict[str, Path]:
    """The pinned, unmodified CJK face and its license for the standalone template."""
    cjk = pw["components"].get("cjk_fonts")
    if not cjk:
        return {}
    files = {}
    for entry in (cjk["font"], cjk["license_file"]):
        source = DOWNLOADS / entry["file"]
        if not source.is_file() or rm.sha256_file(source) != entry["sha256"]:
            raise BuildError(f"CJK {source.name} missing or changed: run runtime_build.py fetch")
        files[entry["template"]] = source
    return files


def template_overlay_files(pw: dict) -> dict[str, Path]:
    """Prefix path -> source of every file the components add to the template: VKD3D-Proton's DLLs, the PE
    winegstreamer.dll of the patched Wine build (both beside DXVK: x64 in system32, x86 in syswow64) and
    winemono-support's Microsoft.NET."""
    comps, dirs = pw["components"], components_ready(pw)
    files = {}
    for rel in comps["vkd3d_proton"]["dlls"]:
        arch, name = rel.split("/")
        files[f"{comps['vkd3d_proton']['template'][arch]}/{name}"] = dirs["vkd3d_proton"] / rel
    modules = wine_ps5_outputs(pw)
    for module, folder in comps["media"]["template"].items():
        files[f"{folder}/{module.split('/')[1]}"] = modules[module]
    dotnet_root = dirs["dotnet"] / comps["dotnet"]["to"]
    for rel in tree_files(dotnet_root):
        files[f"{comps['dotnet']['to']}/{rel}"] = dotnet_root / rel
    for rel in comps.get("openal_soft", {}).get("dlls", {}):
        arch, name = rel.split("/")
        files[f"{comps['openal_soft']['template'][arch]}/{name}"] = dirs["openal_soft"] / rel
    for rel in comps.get("dxvk", {}).get("dlls", {}):
        arch, name = rel.split("/")
        files[f"{comps['dxvk']['template'][arch]}/{name}"] = dirs["dxvk"] / rel
    for name in comps.get("liberation_fonts", {}).get("fonts", {}):
        files[f"{comps['liberation_fonts']['template']}/{name}"] = dirs["liberation_fonts"] / "fonts" / name
    files.update(template_cjk_files(pw))
    for name, spec in paired_pe(pw).items():
        files[spec["template"]] = paired_path(name)
    return files


def complete_overlay(pw: dict) -> dict[str, Path]:
    """Check the selected Wine PE files before staging either kind of template."""
    files = template_overlay_files(pw)
    pins = {spec["template"]: (name, spec) for name, spec in paired_pe(pw).items()}
    for target, path in files.items():
        if target in pins:
            check_paired(*pins[target], path)
    return files


def template_registries(pw: dict) -> list[Path]:
    return [REGISTRY_DIR / name for name in pw["build"]["template"]["registries"]]


def template_user_registries(pw: dict) -> list[Path]:
    """0.2.0-ps5steam.19: fragments merged into the template's user.reg (prefix-fonts.reg)."""
    return [REGISTRY_DIR / name for name in pw["build"]["template"].get("user_registries", [])]


# 0.2.0-ps5steam.19 (M1, base_layers): how the launcher makes a thin prefix of the template, recorded in
# template.json (docs/RUNTIME_19.md section 0.6). Files below base_root are served read-only from the base layer
# (the template's drive_c/windows copied once to /data/prospero-win/base/<version>/windows); keep lists those below
# it a thin prefix still copies; every other file and every folder is the prefix's own.
THIN_LAYOUT = {"format": "ps5pcgl-thin/1", "base_root": "drive_c/windows/", "stamp": "thin/1:<version>",
               "keep": ["drive_c/windows/win.ini", "drive_c/windows/system.ini"], "keep_names": [".ps5steam-keep"]}


def thin_split(files: list[dict], layout: dict = THIN_LAYOUT) -> tuple[list[str], list[str]]:
    """(the prefix's own files, the base layer's files) of a template's file list, as the launcher splits it."""
    own, base = [], []
    for entry in files:
        path = entry["path"]
        layer = (path.startswith(layout["base_root"]) and path not in layout["keep"]
                 and path.rsplit("/", 1)[-1] not in layout["keep_names"])
        (base if layer else own).append(path)
    return own, base


def package_extras(pw: dict) -> tuple[dict[str, Path], list[str]]:
    """Files the components add to the title folder (relative path -> source) and lines for SOURCE.txt."""
    comps, dirs = pw["components"], components_ready(pw)
    extras: dict[str, Path] = {}
    mono = comps["wine_mono"]
    root = dirs["wine_mono"] / f"wine-mono-{mono['version']}"
    for rel in tree_files(root):
        extras[f"{mono['to']}/{rel}"] = root / rel
    extras[f"{WINE_LICENSE_DIR}/wine-mono/COPYING"] = dirs["wine_mono"] / "COPYING"
    for name in comps["vkd3d_proton"]["licenses"]:
        extras[f"{WINE_LICENSE_DIR}/vkd3d-proton/{name}"] = dirs["vkd3d_proton"] / "licenses" / name
    for name in comps.get("openal_soft", {}).get("licenses", {}):
        extras[f"{WINE_LICENSE_DIR}/openal-soft/{name}"] = dirs["openal_soft"] / "licenses" / name
    for name in comps.get("dxvk", {}).get("licenses", {}):
        extras[f"{WINE_LICENSE_DIR}/dxvk/{name}"] = dirs["dxvk"] / "licenses" / name
    if "liberation_fonts" in comps:
        extras[f"{WINE_LICENSE_DIR}/liberation-fonts/LICENSE"] = dirs["liberation_fonts"] / "LICENSE"
    for rel in comps.get("zink", {}).get("dlls", {}):
        extras[f"{comps['zink']['to']}/{rel}"] = dirs["zink"] / rel      # replaces the release's (build_package)
    for rel in comps.get("dxvk3", {}).get("dlls", {}):
        extras[f"{comps['dxvk3']['to']}/{rel}"] = dirs["dxvk3"] / rel    # <title>/dxvk3/{x64,x86}: src/dxvk_select.c
    for rel in comps.get("beamng_dxvk", {}).get("dlls", {}):
        extras[f"{comps['beamng_dxvk']['to']}/{rel}"] = dirs["beamng_dxvk"] / rel    # src/dxvk_select.c; DXVK's licence
    for name in ("remedy", "deathloop"):
        for rel, entry in comps.get(name, {}).get("files", {}).items():
            extras[entry["to"]] = dirs[name] / rel      # src/remedy_games.c
    for name in comps.get("dxvk3", {}).get("licenses", {}):
        extras[f"{WINE_LICENSE_DIR}/dxvk3/{name}"] = dirs["dxvk3"] / "licenses" / name
    licences = OUT / "wine-ps5/patched/licenses-ffmpeg"
    for name, digest in pw["wine_ps5"]["ffmpeg"]["licenses"].items():
        if rm.sha256_file(licences / name) != digest:
            raise BuildError(f"FFmpeg licence {name} is not the pinned one: run runtime_build.py wine-ps5")
        extras[f"{WINE_LICENSE_DIR}/ffmpeg/{name}"] = licences / name
    for spec in comps.values():
        for entry in spec.get("files_in_repo", []):
            if entry.get("to"):
                extras[entry["to"]] = ROOT / entry["path"]
    ff, vk = pw["wine_ps5"]["ffmpeg"], comps["vkd3d_proton"]
    vk_files = [Path(p["file"]).name for p in vk.get("patches") or [vk["patch"]]]
    vk_patches = vk_files[0] if len(vk_files) == 1 else f"{vk_files[0][:4]}-{vk_files[-1][:4]}"
    notes = [f"FFmpeg {ff['version']} ({ff['repository']} {ff['commit']}, {ff['license']}): linked statically into\n"
             f"winedmo.prx and winegstreamer.prx by tools/build_ffmpeg_ps5.sh of the patches in this folder;",
             f"VKD3D-Proton {vk['version']} ({vk['repository']} {vk['commit']}, {vk['license']}) with\n"
             f"vkd3d-proton/{vk_patches}: d3d12.dll and d3d12core.dll of the prefix template;",
             f"Wine Mono {mono['version']} ({mono['url']}, SHA-256 {mono['sha256']}), unmodified but\n"
             f"for lib/mono/*-api left out: {mono['to']};"]
    if (dxvk := comps.get("dxvk")):
        notes.append(f"DXVK {dxvk['version']} ({dxvk['repository']} {dxvk['commit']}, {dxvk['license']}) with\n"
                     f"dxvk/0001-{len(dxvk['patches']):04d}: d3d8-d3d11 and dxgi.dll of the prefix template;")
    if (dxvk3 := comps.get("dxvk3")):
        # 0.2.0-ps5steam.23 (C37, capability dxvk3): DXVK 3.1.1 beside the title, not in the template.
        notes.append(f"DXVK {dxvk3['version']} ({dxvk3['repository']} {dxvk3['commit']}, {dxvk3['license']}) with\n"
                     f"dxvk3/0001-{len(dxvk3['patches']):04d}: {dxvk3['to']}/, for the games whose profile asks for it;")
    if (beam := comps.get("beamng_dxvk")):
        notes.append(f"DXVK {beam['version']} with dxvk/0001-0007 and the two BeamNG patches 0008-0009: {beam['to']}/x64/d3d11.dll, for\n"
                     f"BeamNG.drive's own prefix (the fork's tools/build_beamng_dxvk.sh);")
    if comps.get("remedy"):
        notes.append("remedy/d3d12core.dll (VKD3D-Proton as above with remedy/vkd3d-0003 too) and libvulkan-remedy.prx (RADV as\n"
                     "libvulkan.prx with remedy/radv-0022 too), for CONTROL Resonant and Alan Wake 2 (remedy/build.sh);")
    if kit := comps.get("deathloop"):
        last = max(p["file"].split("-")[1] for p in kit["patches"] if p["file"].startswith("deathloop/vkd3d-"))
        radv_last = max(p["file"].split("-")[1] for p in kit["patches"] if p["file"].startswith("deathloop/radv-"))
        recipe = kit['built_by'] if kit.get('heap_source') else kit['built_by'] + ', driver via deathloop/build.sh'
        notes.append(f"deathloop/d3d12core.dll (VKD3D-Proton with deathloop/vkd3d-0003 through {last}) and libvulkan-deathloop.prx "
                     f"(RADV with deathloop/radv-0022 through {radv_last}, sparse reclaim by Leonardo Lobato, Playden), "
                     f"for DEATHLOOP only ({recipe});")
        if kit.get("heap_source"):
            notes += deathloop_sources(kit)
    if (zink := comps.get("zink")) and zink.get("patches"):
        # 0.2.0-ps5steam.23: Zink is no longer the unmodified pin (its patches ship as files_in_repo, as DXVK's).
        notes.append(f"Mesa WGL/Zink ({zink['repository']} {zink['commit']}, {zink['license']}) with\n"
                     f"zink/0001-{len(zink['patches']):04d}: opengl32.dll and libgallium_wgl.dll of {zink['to']};")
    if paired_pe(pw):
        notes += [p["origin"] for p in pw["fork"]["patches"] if p["file"].startswith(("0185-", "0186-"))]
        notes.append("Wine 1323 builds wintrust.dll for i386 and x86_64. The other pinned modules can be "
                     "reused unchanged from Wine 1322. See ps5steam-source/deathloop/NOTICE.txt.")
    return extras, notes


def deathloop_sources(kit: dict) -> list[str]:
    sdk = kit["heap_source"]
    return [f"Private driver only: {sdk['repository']} {sdk['revision']} platform/src/dlmalloc "
            f"({sdk['license']}). Source archive SHA-256 {sdk['sha256']}. Apply deathloop/heap-0001 to malloc.c.",
            "See ps5steam-source/deathloop/NOTICE.txt for Playden, PC5, DXVK and allocator provenance and licences.",
            *[f"  {item['file']}  sha256 {item['sha256']}  {item['origin']}" for item in kit["patches"]]]


# ---- package ------------------------------------------------------------------------

def release_members(release_zip: Path) -> list[zipfile.ZipInfo]:
    with zipfile.ZipFile(release_zip) as archive:
        infos = [i for i in archive.infolist() if not i.is_dir()]
    prefix = f"{TITLE_ID}/"
    for info in infos:
        rel = info.filename[len(prefix):] if info.filename.startswith(prefix) else None
        if not rel or rm.path_problem(rel) or (info.external_attr >> 16) & 0o170000 not in (0, stat.S_IFREG):
            raise BuildError(f"release member {info.filename!r} is not a plain file under {prefix}")
    return infos


def build_package(*, release_zip: Path, eboot: Path | None, gbe_dir: Path, out_dir: Path, pw: dict, gbe: dict,
                  template_version: str | None = None, wine_modules: dict[str, Path] | None = None,
                  extras: dict[str, Path] | None = None, source_notes: list[str] | None = None,
                  in_title: bool = False) -> dict:
    """Assemble the runtime package. eboot None = the release's own title
    (no capabilities). wine_modules: rebuilt Wine modules (name -> path) that
    replace the release's in win/wine/lib/wine: x86_64-unix/<x>.prx or
    <arch>-windows/<x>.dll as wine_ps5.ship names them, a bare <x>.prx
    meaning x86_64-unix (fork only; their upstream patches travel in
    ps5steam-source/upstream, the fork's beside them); a module the release
    lacks only when wine_ps5.added names it. extras: files the components
    add (path under the title folder -> source; never one of the release's),
    source_notes: their lines in ps5steam-source/SOURCE.txt. in_title
    (docs/research/RUNTIME_PRIVATE.md): the host runs inside the app's title
    PPSA99587 as /app0/pw.bin - the zip is rooted at
    /data/ps5pcgamelauncher-runtime with pw-<version>/ (Wine files, pw.bin,
    pw_child.elf, the manifest) and runtime/gbe/<tag>/, and carries none of
    PPSA99995's title files (eboot.bin, sce_sys/, sce_module/, its lapy.elf):
    no second title, no tile. Returns the package description."""
    fork = eboot is not None
    if in_title and not fork:
        raise BuildError("the in-title package needs the fork's in-title host (runtime_build.py title --in-title)")
    wine_modules, extras = dict(wine_modules or {}), dict(extras or {})
    if (wine_modules or extras) and not fork:
        raise BuildError("rebuilt Wine modules and components belong to the fork package")
    added = set(pw.get("wine_ps5", {}).get("added", []))
    version = pw["fork"]["runtime_version"] if fork else pw["fork"]["upstream_runtime_version"]
    capabilities = sorted(pw["fork"]["capabilities"], key=rm.CAPABILITIES.index) if fork else []
    manifest = rm.manifest_name(version)          # ps5pcgl-runtime.json from 0.2.0-ps5pcgl.37 (docs/REBRAND.md)
    out_dir.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out_dir) as scratch:
        title = Path(scratch) / (f"pw-{version}" if in_title else f"homebrew/{TITLE_ID}")
        modes = {}
        with zipfile.ZipFile(release_zip) as archive:
            for info in release_members(release_zip):
                rel = info.filename[len(TITLE_ID) + 1:]
                if in_title and (rel in IN_TITLE_DROPPED or rel.startswith(("sce_sys/", "sce_module/"))):
                    continue   # the launcher's own title files serve the host (same libc.prx, its own lapy.elf)
                target = title / rel
                target.parent.mkdir(parents=True, exist_ok=True)
                with archive.open(info) as source, target.open("wb") as handle:
                    shutil.copyfileobj(source, handle, 1 << 20)
                modes[rel] = 0o755 if (info.external_attr >> 16) & 0o111 else 0o644
        if any(name in modes for name in rm.MANIFEST_NAMES):
            raise BuildError(f"the release already has a {' or '.join(rm.MANIFEST_NAMES)}")
        patches, wine_patches, wine_files = [], [], []
        for name, source in sorted(wine_modules.items()):
            rel = f"{WINE_UNIX_DIR}/{name}" if "/" not in name else f"{WINE_LIB_DIR}/{name}"
            if "/" in name and not ship_name_ok(name):
                raise BuildError(f"{name} is not a Wine module the package can replace")
            if rel not in modes:
                if name not in added:
                    raise BuildError(f"the release has no {rel} to replace")
                modes[rel] = 0o755 if rel.endswith(".prx") else 0o644
            shutil.copyfile(source, title / rel)
            wine_files.append({"path": rel, "sha256": rm.sha256_file(title / rel),
                               **({"added": True} if name in added else {})})
        if fork:
            host = "pw.bin" if in_title else "eboot.bin"
            shutil.copyfile(eboot, title / host)
            modes[host] = 0o755
            # PEERS C39 (children): the loader of programs a game starts, which the title sends to elfldr; built
            # beside eboot.bin (docker/runtime/build-title.sh), required once child_processes is declared.
            child_loader = eboot.parent / "pw_child.elf"
            if "child_processes" in capabilities and not child_loader.is_file():
                raise BuildError("child_processes is declared but title-build has no pw_child.elf: run runtime_build.py title")
            if "child_processes" in capabilities:          # the title reads it only with PW_CHILDREN=1, the app's for it
                shutil.copyfile(child_loader, title / "pw_child.elf")
                modes["pw_child.elf"] = 0o644
            source_dir = title / "ps5steam-source"
            source_dir.mkdir()
            for patch in pw["fork"]["patches"]:
                shutil.copyfile(PATCH_DIR / patch["file"], source_dir / patch["file"])
                modes[f"ps5steam-source/{patch['file']}"] = 0o644
                patches.append({"file": patch["file"], "sha256": patch["sha256"]})
            text = (f"prospero-win {pw['tag']} ({pw['revision']}), {pw['license']}: {pw['repository']}\n"
                    f"eboot.bin is built from that revision with the patches in this folder applied in order\n"
                    f"(PS5Steam scripts/runtime_build.py title, docker/runtime/build-title.sh); ")
            if wine_modules:
                (source_dir / "upstream").mkdir()
                for patch in pw["wine_ps5"]["upstream_patches"]:
                    shutil.copyfile(UPSTREAM_PATCH_DIR / patch["file"], source_dir / "upstream" / patch["file"])
                    modes[f"ps5steam-source/upstream/{patch['file']}"] = 0o644
                    wine_patches.append({"file": patch["file"], "sha256": patch["sha256"], "commit": patch["commit"]})
                text += (f"{', '.join(f['path'] for f in wine_files)} are built from that revision with\n"
                         f"the upstream commits in upstream/ and then the patches in this folder applied in\n"
                         f"order, by prospero-win's own tools/build_wine_ps5.sh as those patches leave it\n"
                         f"(PS5Steam scripts/runtime_build.py wine-ps5, docker/runtime/build-wine-ps5.sh); ")
            for note in source_notes or []:
                text += "\n" + note + "\n"
            text += f"\neverything else\nis the unmodified release {pw['release']['url']}.\n"
            (source_dir / "SOURCE.txt").write_text(text)
            modes["ps5steam-source/SOURCE.txt"] = 0o644
        # Component files are new paths, but for the ones a component replaces (Zink: win/mesa-zink).
        replaced = {f"{z['to']}/{rel}" for z in [pw.get("components", {}).get("zink")] if z for rel in z["dlls"]}
        for rel, source in sorted(extras.items()):
            if rm.path_problem(rel) or (rel in modes and rel not in replaced) or rel in rm.MANIFEST_NAMES:
                raise BuildError(f"component file {rel} is not a new path of the title folder")
            (title / rel).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, title / rel)
            modes[rel] = 0o755 if rel.endswith(".prx") else 0o644      # a module of ours (libvulkan-remedy.prx), as the release's
        files, _dirs = rm.scan(title, exec_paths=lambda path, mode: bool(modes.get(path, 0o644) & 0o111))
        doc = rm.document(version, files, capabilities=capabilities, extra={
            "kind": "prospero-win", "title_id": IN_TITLE_ID if in_title else TITLE_ID,
            **({"layout": "in-title", "host": "pw.bin"} if in_title else {}), "base": pw["tag"], "base_revision": pw["revision"],
            "release_sha256": pw["release"]["sha256"], "eboot": "fork" if fork else "release",
            "patches": patches, **({"wine": "rebuilt", "wine_patches": wine_patches, "wine_modules": wine_files}
                                   if wine_files else {}),
            **({"components": sorted(pw.get("components", {}))} if extras else {}),
            "template": template_version or pw["fork"]["runtime_version"], "gbe": gbe["tag"]})
        problems = rm.check_document(doc)
        if problems:
            raise BuildError("runtime manifest: " + "; ".join(problems[:10]))
        rm.write_text_atomic(title / manifest, rm.dumps(doc))
        modes[manifest] = 0o644
        root = f"pw-{version}" if in_title else f"homebrew/{TITLE_ID}"
        members = [(f"{root}/{rel}", title / rel, mode) for rel, mode in modes.items()]
        gbe_base = f"runtime/gbe/{gbe['tag']}/" if in_title else f"{rm.zip_root(version)}runtime/gbe/{gbe['tag']}/"
        gbe_doc = json.loads((gbe_dir / "gbe.json").read_text())
        for entry in gbe_doc["files"]:
            source = gbe_dir / entry["path"]
            if rm.sha256_file(source) != entry["sha256"]:
                raise BuildError(f"gbe {entry['path']} changed since gbe.json")
            members.append((gbe_base + entry["path"], source, 0o644))
        members.append((gbe_base + "gbe.json", gbe_dir / "gbe.json", 0o644))
        name = f"ps5pcgl-runtime-{version}.zip" if in_title else f"{rm.runtime_family(version)}-runtime-{version}.zip"
        digest = rm.write_zip(out_dir / name, members)
        shutil.copyfile(title / manifest, out_dir / manifest)
    package = {"format": "ps5steam-runtime-package/1", "version": version, "zip": name, "zip_sha256": digest,
               "zip_root": "/data/ps5pcgamelauncher-runtime" if in_title else "/data", "capabilities": capabilities,
               "eboot": doc["eboot"], **({"layout": "in-title", "host_dir": f"pw-{version}"} if in_title else {}),
               "eboot_sha256": next(f["sha256"] for f in files if f["path"] == ("pw.bin" if in_title else "eboot.bin")),
               "runtime_manifest": manifest, "runtime_manifest_sha256": rm.sha256_file(out_dir / manifest),
               "files": len(files), "bytes": sum(f["size"] for f in files),
               "gbe": {"tag": gbe["tag"], "dir": gbe_base.rstrip("/")},
               "template_version": doc["template"]}
    if wine_files:
        package["wine_modules"] = {f["path"]: f["sha256"] for f in wine_files}
        package["wine_patches"] = wine_patches
    if extras:
        package["component_files"] = len(extras)
    (out_dir / "package.json").write_text(json.dumps(package, indent=2) + "\n")
    (out_dir / "SHA256SUMS").write_text(f"{digest}  {name}\n{package['runtime_manifest_sha256']}  {manifest}\n")
    return package


def package_cmd(args) -> int:
    pw, gbe = locks()
    problems = verify_tree()
    if problems:
        raise BuildError("verify first: " + "; ".join(problems))
    in_title = getattr(args, "in_title", False)
    if in_title and args.upstream:
        raise BuildError("--in-title needs the fork's host")
    eboot = None if args.upstream else OUT / f"title-build/{'intitle' if in_title else 'title'}/eboot.bin"
    if eboot is not None and not eboot.is_file():
        raise BuildError("no fork eboot.bin: run runtime_build.py title (or package --upstream)")
    gbe_dir = OUT / "gbe" / gbe["tag"]
    if not (gbe_dir / "gbe.json").is_file():
        gbe_extract(DOWNLOADS / gbe["release"]["file"], gbe_dir, gbe)
    version = pw["fork"]["runtime_version"] if eboot else pw["fork"]["upstream_runtime_version"]
    wine_modules = wine_ps5_outputs(pw) if eboot and "wine_ps5" in pw else None
    if wine_modules:
        wine_modules.update(paired_outputs(pw))
    extras, notes = package_extras(pw) if eboot and "components" in pw else (None, None)
    pin_key = "in_title_eboot_sha256" if in_title else "eboot_sha256"
    if eboot and pw["fork"].get(pin_key) and rm.sha256_file(eboot) != pw["fork"][pin_key]:
        raise BuildError(f"title-build eboot.bin is not the locked {pw['fork'][pin_key]}: run runtime_build.py title")
    # PEERS C39: the loader beside it is pinned with the title (runtime_build.py pin, fork.child_loader_sha256)
    loader, pinned_loader = (eboot.parent / "pw_child.elf" if eboot else None), pw["fork"].get("child_loader_sha256")
    if loader and pinned_loader and loader.is_file() and rm.sha256_file(loader) != pinned_loader:
        raise BuildError(f"title-build pw_child.elf is not the locked {pinned_loader}: run runtime_build.py title")
    package = build_package(release_zip=DOWNLOADS / pw["release"]["file"], eboot=eboot, gbe_dir=gbe_dir,
                            out_dir=OUT / "package" / (f"{version}-in-title" if in_title else version), pw=pw, gbe=gbe,
                            wine_modules=wine_modules, extras=extras, source_notes=notes, in_title=in_title)
    say(f"package {package['zip']} {package['zip_sha256']} ({package['files']} files, "
        f"capabilities {','.join(package['capabilities']) or 'none'}"
        + (f", Wine modules {','.join(package['wine_modules'])}" if package.get("wine_modules") else "") + ")")
    return 0


# ---- template under a new runtime version ---------------------------------------------

def template_base(version: str) -> str:
    return f"{rm.zip_root(version)}runtime/template/{version}/"     # ps5pcgl/ from 0.2.0-ps5pcgl.37


def retag_template(source_zip: Path, from_version: str, to_version: str, out_dir: Path, reason: str) -> dict:
    """The template of from_version as the template of to_version: every
    file checked against the source's template.json and kept byte for byte,
    template.json rewritten with the new version (the console compares it
    with the runtime version). Returns the new template.json."""
    if not rm.version_ok(to_version) or from_version == to_version:
        raise BuildError(f"bad template version {to_version!r}")
    old_base, new_base = template_base(from_version), template_base(to_version)
    out_dir.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(source_zip) as archive, tempfile.TemporaryDirectory(dir=out_dir) as scratch:
        infos = {i.filename: i for i in archive.infolist() if not i.is_dir()}
        if not all(name.startswith(old_base) for name in infos) or old_base + "template.json" not in infos:
            raise BuildError(f"{source_zip.name} is not a template of {from_version}")
        doc = json.loads(archive.read(old_base + "template.json"))
        if doc.get("version") != from_version or rm.check_document(doc):
            raise BuildError(f"{source_zip.name}: template.json is not a valid template of {from_version}")
        listed = {old_base + f["path"]: f for f in doc["files"]}
        if set(listed) | {old_base + "template.json"} != set(infos):
            raise BuildError(f"{source_zip.name}: members and template.json differ")
        members = []
        for name, entry in listed.items():
            target = Path(scratch) / entry["path"]
            target.parent.mkdir(parents=True, exist_ok=True)
            with archive.open(infos[name]) as source, target.open("wb") as handle:
                shutil.copyfileobj(source, handle, 1 << 20)
            if target.stat().st_size != entry["size"] or rm.sha256_file(target) != entry["sha256"]:
                raise BuildError(f"{name} does not match template.json")
            members.append((new_base + entry["path"], target, (infos[name].external_attr >> 16) & 0o7777 or 0o666))
        extra = {k: v for k, v in doc.items() if k not in ("format", "version", "files", "dirs", "capabilities")}
        extra.update({"content_version": doc.get("content_version", from_version), "retag_reason": reason})
        new_doc = rm.document(to_version, doc["files"], dirs=doc.get("dirs"), extra=extra)
        problems = rm.check_document(new_doc)
        if problems:
            raise BuildError("template manifest: " + "; ".join(problems[:10]))
        manifest = Path(scratch) / "template.json"
        rm.write_text_atomic(manifest, rm.dumps(new_doc))
        members.append((new_base + "template.json", manifest, 0o666))
        name = rm.template_zip_name(to_version)
        digest = rm.write_zip(out_dir / name, members)
        shutil.copyfile(manifest, out_dir / f"template-{to_version}.json")
    sums = out_dir / "SHA256SUMS"
    lines = [line for line in (sums.read_text().splitlines() if sums.is_file() else [])
             if not line.endswith(f"  {name}") and not line.endswith(f"  template-{to_version}.json")]
    lines += [f"{digest}  {name}", f"{rm.sha256_file(out_dir / f'template-{to_version}.json')}  template-{to_version}.json"]
    sums.write_text("\n".join(lines) + "\n")
    return new_doc


def template_retag_cmd(_args) -> int:
    pw, _gbe = locks()
    spec = pw["build"]["template"]
    if spec.get("registries") or "components" in pw:
        raise BuildError("this runtime's template adds the components: runtime_build.py template-overlay")
    version, source = pw["fork"]["runtime_version"], spec.get("content_version")
    if not source or source == version:
        raise BuildError("build.template.content_version names no other template version; build the template")
    out = OUT / "template-build"
    source_zip = out / rm.template_zip_name(source)
    if not source_zip.is_file():
        raise BuildError(f"no {source_zip.relative_to(OUT)}: runtime_build.py template (of {source}) first")
    if spec.get("content_zip_sha256") and rm.sha256_file(source_zip) != spec["content_zip_sha256"]:
        raise BuildError(f"{source_zip.name} is not the locked template {spec['content_zip_sha256']}")
    retag_template(source_zip, source, version, out, spec.get("retag_reason", "same files"))
    name = rm.template_zip_name(version)
    digest = rm.sha256_file(out / name)
    if spec.get("zip_sha256") and digest != spec["zip_sha256"]:
        raise BuildError(f"{name} {digest} is not the locked {spec['zip_sha256']}")
    say(f"template {name} {digest} (files of {source})")
    return 0


def overlay_template(source_zip: Path, from_version: str, to_version: str, out_dir: Path, overlay: dict[str, Path],
                     registries: list[Path], note: dict, user_registries: list[Path] | None = None,
                     thin: dict | None = None) -> dict:
    """The template of from_version (every file checked against its template.json) with the overlay's files
    (prefix path -> source) copied in and the registry fragments merged into system.reg
    (make_template.apply_overlay, as a fresh build does), exported as the template of to_version. No
    wineboot, so the result is reproducible. Returns the new template.json."""
    if not rm.version_ok(to_version) or from_version == to_version:
        raise BuildError(f"bad template version {to_version!r}")
    old_base, new_base = template_base(from_version), template_base(to_version)
    out_dir.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(source_zip) as archive, tempfile.TemporaryDirectory(dir=out_dir) as scratch:
        prefix = Path(scratch) / "prefix"
        infos = {i.filename: i for i in archive.infolist() if not i.is_dir()}
        if old_base + "template.json" not in infos:
            raise BuildError(f"{source_zip.name} is not a template of {from_version}")
        doc = json.loads(archive.read(old_base + "template.json"))
        if doc.get("version") != from_version or rm.check_document(doc):
            raise BuildError(f"{source_zip.name}: template.json is not a valid template of {from_version}")
        listed = {old_base + f["path"]: f for f in doc["files"]}
        if set(listed) | {old_base + "template.json"} != set(infos):
            raise BuildError(f"{source_zip.name}: members and template.json differ")
        for name, entry in listed.items():
            target = prefix / entry["path"]
            target.parent.mkdir(parents=True, exist_ok=True)
            with archive.open(infos[name]) as source, target.open("wb") as handle:
                shutil.copyfileobj(source, handle, 1 << 20)
            if target.stat().st_size != entry["size"] or rm.sha256_file(target) != entry["sha256"]:
                raise BuildError(f"{name} does not match template.json")
        for rel in doc.get("dirs") or []:
            (prefix / rel).mkdir(parents=True, exist_ok=True)
        staged = Path(scratch) / "overlay"
        for rel, source in overlay.items():
            if rm.path_problem(rel) or not rel.startswith("drive_c/windows/"):
                raise BuildError(f"overlay path {rel} is not under drive_c/windows/")
            (staged / rel).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, staged / rel)
        try:
            written = mt.apply_overlay(prefix, staged if overlay else None, registries, user_registries)
        except (ValueError, SystemExit) as error:
            raise BuildError(f"template overlay: {error}") from None
        files, dirs = rm.scan(prefix, exec_paths=lambda path, mode: False)
        if any(f["path"] == mt.STAMP for f in files):
            raise BuildError("the template must not carry the prefix stamp")
        extra = {k: v for k, v in doc.items() if k not in ("format", "version", "files", "dirs", "capabilities",
                                                             "retag_reason", "bytes")}
        replaced = sorted(r for r in written if (old_base + r) in listed)
        extra.update({"content_version": doc.get("content_version", from_version), "bytes": sum(f["size"] for f in files),
                      "overlay": {**note, "files": len(written), "replaced": replaced,
                                  "registries": {r.name: rm.sha256_file(r) for r in registries}}})
        if user_registries:
            extra["overlay"]["user_registries"] = {r.name: rm.sha256_file(r) for r in user_registries}
        if thin:
            own, base = thin_split(files, thin)
            extra["thin"] = {**thin, "own_files": len(own), "base_files": len(base),
                             "base_bytes": sum(f["size"] for f in files if f["path"] in set(base))}
        new_doc = rm.document(to_version, files, dirs=dirs if doc.get("dirs") is not None else None, extra=extra)
        problems = rm.check_document(new_doc)
        if problems:
            raise BuildError("template manifest: " + "; ".join(problems[:10]))
        manifest = Path(scratch) / "template.json"
        rm.write_text_atomic(manifest, rm.dumps(new_doc))
        members = [(new_base + f["path"], prefix / f["path"], 0o666) for f in files]
        members.append((new_base + "template.json", manifest, 0o666))
        name = rm.template_zip_name(to_version)
        digest = rm.write_zip(out_dir / name, members)
        shutil.copyfile(manifest, out_dir / f"template-{to_version}.json")
    sums = out_dir / "SHA256SUMS"
    lines = [line for line in (sums.read_text().splitlines() if sums.is_file() else [])
             if not line.endswith(f"  {name}") and not line.endswith(f"  template-{to_version}.json")]
    lines += [f"{digest}  {name}", f"{rm.sha256_file(out_dir / f'template-{to_version}.json')}  template-{to_version}.json"]
    sums.write_text("\n".join(lines) + "\n")
    return new_doc


def template_overlay_cmd(_args) -> int:
    pw, _gbe = locks()
    spec = pw["build"]["template"]
    version, source = pw["fork"]["runtime_version"], spec.get("content_version")
    if not source or source == version or "components" not in pw:
        raise BuildError("build.template.content_version names no other template version, or no components")
    out = OUT / "template-build"
    source_zip = out / rm.template_zip_name(source)
    if not source_zip.is_file():
        raise BuildError(f"no {source_zip.relative_to(OUT)}: runtime_build.py template (of {source}) first")
    if spec.get("content_zip_sha256") and rm.sha256_file(source_zip) != spec["content_zip_sha256"]:
        raise BuildError(f"{source_zip.name} is not the locked template {spec['content_zip_sha256']}")
    comps = pw["components"]
    note = {"vkd3d_proton": comps["vkd3d_proton"]["version"], "winegstreamer": "wine_ps5 patched (fork 0006-0008)",
            "dotnet": comps["dotnet"]["source"]}
    if paired_pe(pw):
        note["wine_pe"] = {name: data["sha256"] for name, data in paired_pe(pw).items()}
    if "dxvk" in comps:
        note["dxvk"] = comps["dxvk"]["build"]
    if "liberation_fonts" in comps:
        note["liberation_fonts"] = comps["liberation_fonts"]["version"]
    if (cjk := comps.get("cjk_fonts")):
        note["cjk_fonts"] = {"version": cjk["version"], "license": cjk["license"], "sha256": cjk["font"]["sha256"]}
    doc = overlay_template(source_zip, source, version, out, complete_overlay(pw), template_registries(pw), note,
                           template_user_registries(pw), THIN_LAYOUT if "liberation_fonts" in comps else None)
    name = rm.template_zip_name(version)
    digest = rm.sha256_file(out / name)
    say(f"template {name} {digest} ({len(doc['files'])} files: those of {source} + {doc['overlay']['files']} "
        f"from the components, {len(doc['overlay']['replaced'])} replaced; registries "
        f"{', '.join(doc['overlay']['registries'])})")
    if spec.get("zip_sha256") and digest != spec["zip_sha256"]:
        raise BuildError(f"{name} {digest} is not the locked {spec['zip_sha256']}; review and update UPSTREAM.json")
    return 0


# ---- release bump and pins (scripts/runtime_release.py) ----------------------------------

def release_write(args, lock: Path, old_text: str, doc: dict, ensure_ascii: bool) -> str:
    text = rr.dumps(doc, ensure_ascii)
    if args.dry_run:
        print(rr.diff(old_text, text, lock.name) or "(no change)\n", end="")
    elif text != old_text:
        rr.write_atomic(lock, text)
    return text


def bump_cmd(args) -> int:
    lock = Path(args.lock)
    doc, text, ensure_ascii = rr.load(lock)
    new, summary = rr.bump(doc, patch_dir=Path(args.patches), capabilities=rm.CAPABILITIES, version=args.version,
                           origins=args.origin, patch_caps=args.capability)
    release_write(args, lock, text, new, ensure_ascii)
    say(f"{'would bump' if args.dry_run else 'bumped'} {summary['from']} -> {summary['to']}; new patches: "
        f"{', '.join(summary['patches']) or 'none'}; new capabilities: {', '.join(summary['capabilities']) or 'none'}. "
        f"Next: title, wine-ps5 (if Wine changed), template-overlay, package, then pin")
    return 0


def deploy_records(state: Path) -> list[dict[str, str]]:
    """Every console's record runtime_deploy.py kept in deploy-state.json ({console path: sha256} per host:port; none
    when the file is missing). Kept apart: the same path on two consoles may hold different digests."""
    try:
        targets = json.loads(Path(state).read_text()).get("targets", {})
    except FileNotFoundError:
        return []
    return [files for files in targets.values() if isinstance(files, dict)] if isinstance(targets, dict) else []


def deployed_eboots(state: Path) -> set[str]:
    """eboot.bin and pw.bin (in-title host) digests runtime_deploy.py recorded on any console (deploy-state.json)."""
    return {digest for files in deploy_records(state) for name, digest in files.items()
            if name.endswith(("/eboot.bin", "/pw.bin"))}


def deployed_files(state: Path) -> set[str]:
    """Console paths of every file runtime_deploy.py recorded, on any console."""
    return {name for files in deploy_records(state) for name in files}


def remote_release_tags(version: str) -> set[str] | None:
    """runtime-<version> when the repository's origin has that tag (a published GitHub release has one); None when the
    question could not be answered (offline, no git, no origin, git failed)."""
    tag = f"runtime-{version}"
    try:
        r = subprocess.run(["git", "-C", str(ROOT), "ls-remote", "--tags", "origin", f"refs/tags/{tag}"],
                           capture_output=True, text=True, timeout=30)
    except (OSError, subprocess.TimeoutExpired):
        return None
    if r.returncode:
        return None
    return {tag} if r.stdout.strip() else set()


def unpin_cmd(args) -> int:
    lock = Path(args.lock)
    doc, text, ensure_ascii = rr.load(lock)
    current = doc["fork"]["runtime_version"]
    state = Path(args.out) / "deploy-state.json"
    host = None
    try:   # the in-title package's host: its digest is what runtime_deploy.py --in-title records as pw.bin
        host = json.loads((Path(args.out) / "package" / f"{current}-in-title" / "package.json").read_text()).get("eboot_sha256")
    except (FileNotFoundError, ValueError):
        pass
    published = set()
    if getattr(args, "version", None) and args.version != current:   # a rename: is the old name a published release?
        published = remote_release_tags(current)
        if published is None:
            if not getattr(args, "offline_ok", False):
                raise BuildError(f"could not ask origin for tag runtime-{current} (offline? git failed?): a rename needs "
                                 f"that check; retry online, or --offline-ok when you know it was never published")
            say(f"warning: --offline-ok: tag runtime-{current} not checked on origin; relying on deploy-state and the "
                f"version floor")
            published = set()
    new, summary = rr.unpin(doc, patch_dir=Path(args.patches), capabilities=rm.CAPABILITIES,
                            deployed=deployed_eboots(state), version=getattr(args, "version", None),
                            deployed_paths=deployed_files(state), host_sha256=host, published=published)
    release_write(args, lock, text, new, ensure_ascii)
    renamed = f" (renamed from {summary['renamed_from']})" if summary.get("renamed_from") else ""
    say(f"{'would unpin' if args.dry_run else 'unpinned'} {summary['version']}{renamed} (was eboot.bin {summary['eboot_sha256']}, "
        f"template {summary['template_zip_sha256']}). Next: title, wine-ps5 (if Wine changed), template-overlay, package, "
        f"then pin")
    return 0


def pin_cmd(args) -> int:
    lock, out = Path(args.lock), Path(args.out)
    doc, text, ensure_ascii = rr.load(lock)
    version = doc["fork"]["runtime_version"]
    new, summary = rr.pin(doc, patch_dir=Path(args.patches), capabilities=rm.CAPABILITIES,
                          title_dir=out / "title-build/title",
                          template_zip=out / "template-build" / rm.template_zip_name(version),
                          derivation=args.derivation, changed=args.changed, date=args.date)
    new_text = release_write(args, lock, text, new, ensure_ascii)
    package_dir = out / "package" / version
    if args.dry_run:
        copy = (package_dir / "package.json").is_file()
    else:
        copy = rr.lock_copy(package_dir, version, new_text, summary["eboot_sha256"]) is not None
    say(f"{'would pin' if args.dry_run else 'pinned'} {version}: eboot.bin {summary['eboot_sha256']} "
        f"({summary['eboot_build_id']}), template {summary['template_zip_sha256']} ({summary['template_files']} files); "
        + (f"pw_child.elf {summary['child_loader_sha256']}; " if summary.get("child_loader_sha256") else "")
        + (f"lock copy package/{version}/UPSTREAM-{version}.json" if copy
           else "no package yet: runtime_build.py package, then pin again for the lock copy"))
    return 0


# ---- manual upload folder ---------------------------------------------------------------

def zip_contents(path: Path) -> dict[str, tuple[str, int, int]]:
    """member -> (sha256, size, mode) of a zip's files."""
    result = {}
    with zipfile.ZipFile(path) as archive:
        for info in archive.infolist():
            if info.is_dir():
                continue
            digest = hashlib.sha256()
            with archive.open(info) as handle:
                for block in iter(lambda: handle.read(1 << 20), b""):
                    digest.update(block)
            result[info.filename] = (digest.hexdigest(), info.file_size, (info.external_attr >> 16) & 0o7777)
    return result


def upload_plan(old: dict, new: dict, *, old_base: str = "", new_base: str = "") -> dict:
    """What turns the files of old into new: members to upload (new or
    changed after mapping old_base to new_base), members that stay, members
    gone."""
    mapped = {(new_base + name[len(old_base):] if old_base and name.startswith(old_base) else name): value
              for name, value in old.items()}
    changed = sorted(n for n, v in new.items() if mapped.get(n, (None,))[0] != v[0])
    same = sorted(n for n, v in new.items() if mapped.get(n, (None,))[0] == v[0])
    return {"upload": changed, "same": same, "gone": sorted(set(mapped) - set(new))}


def write_upload_dir(out: Path, sources: list[tuple[Path, list[str]]], name_map) -> list[dict]:
    """Copy the listed members of each zip to out/data/<console path>."""
    written = []
    for archive_path, members in sources:
        with zipfile.ZipFile(archive_path) as archive:
            for member in members:
                info = archive.getinfo(member)
                remote = "/data/" + name_map(member)
                target = out / remote.lstrip("/")
                target.parent.mkdir(parents=True, exist_ok=True)
                with archive.open(info) as source, target.open("wb") as handle:
                    shutil.copyfileobj(source, handle, 1 << 20)
                mode = (info.external_attr >> 16) & 0o777
                target.chmod(0o755 if mode & 0o111 else 0o644)
                written.append({"remote": remote, "sha256": rm.sha256_file(target), "size": info.file_size,
                                "exec": bool(mode & 0o111)})
    return written


MANIFEST_NAMES = (*rm.MANIFEST_NAMES, "template.json", "gbe.json")


def upload_dir_cmd(args) -> int:
    from runtime_deploy import console_name as deploy_name
    # Item 67: the console's runtime folder (new name, or the old one before the app's first start after the update).
    console_name = lambda name: deploy_name(name, args.console_runtime)
    pw, _gbe = locks()
    version, since = pw["fork"]["runtime_version"], args.since
    package_new = json.loads((OUT / "package" / version / "package.json").read_text())
    package_old = json.loads((OUT / "package" / since / "package.json").read_text())
    zip_new = OUT / "package" / version / package_new["zip"]
    zip_old = OUT / "package" / since / package_old["zip"]
    for path, package in ((zip_new, package_new), (zip_old, package_old)):
        if rm.sha256_file(path) != package["zip_sha256"]:
            raise BuildError(f"{path.name} does not match its package.json")
    # From a ps5steam package to a ps5pcgl one the gbe files move from ps5steam/ to ps5pcgl/ in the zip, not on the console.
    runtime = upload_plan(zip_contents(zip_old), zip_contents(zip_new), old_base=rm.zip_root(since), new_base=rm.zip_root(version))
    t_new, t_old = package_new["template_version"], package_old["template_version"]
    tmpl_dir = OUT / "template-build"
    tzip_new, tzip_old = tmpl_dir / rm.template_zip_name(t_new), tmpl_dir / rm.template_zip_name(t_old)
    sums = {}
    for line in (tmpl_dir / "SHA256SUMS").read_text().splitlines():
        if len(line.split()) == 2:
            sums[line.split()[1]] = line.split()[0]
    if sums.get(tzip_new.name) != rm.sha256_file(tzip_new):
        raise BuildError(f"{tzip_new.name} does not match template-build/SHA256SUMS")
    template = upload_plan(zip_contents(tzip_old), zip_contents(tzip_new),
                           old_base=template_base(t_old), new_base=template_base(t_new))
    rename = t_new != t_old and args.template == "rename"
    template_upload = template["upload"] if rename or t_new == t_old else template["upload"] + template["same"]
    out = Path(args.out).resolve()
    if out.exists():
        shutil.rmtree(out)
    files = write_upload_dir(out, [(zip_new, runtime["upload"]), (tzip_new, sorted(template_upload))], console_name)
    # Manifests are what the console trusts: the list puts them last.
    files.sort(key=lambda f: (f["remote"].rsplit("/", 1)[1] in MANIFEST_NAMES, f["remote"]))
    old_dir = "/data/" + console_name(template_base(t_old)).rstrip("/")
    new_dir = "/data/" + console_name(template_base(t_new)).rstrip("/")
    plan = {"format": "ps5steam-upload/1", "version": version, "since": since,
            "package_zip_sha256": package_new["zip_sha256"], "template_zip_sha256": rm.sha256_file(tzip_new),
            "rename": [{"from": old_dir, "to": new_dir}] if rename else [],
            "upload": files, "unchanged_runtime_files": len(runtime["same"]),
            "unchanged_template_files": len(template["same"]),
            "remove": ["/data/" + console_name(n) for n in runtime["gone"] + template["gone"]]}
    (out / "upload.json").write_text(json.dumps(plan, indent=2) + "\n")
    steps = [f"PS5 PC Game Launcher runtime {version} (na konsoli jest {since}) — ręczne wgranie do /data konsoli",
             "(FTP albo menedżer plików konsoli).",
             f"Zakłada, że na konsoli są pliki pakietu {since} (zip {package_old['zip_sha256'][:16]}…).", ""]
    n = 1
    if rename:
        steps += [f"{n}. Zmień nazwę katalogu szablonu (FTP: RNFR/RNTO; menedżer plików: zmiana nazwy/przeniesienie):",
                  f"     {old_dir}", "   na", f"     {new_dir}",
                  f"   Pliki szablonu ({len(template['same'])}) są te same; runtime {version} szuka szablonu",
                  "   w katalogu swojej wersji. Gdy zmiana nazwy nie jest możliwa: wgraj folder",
                  "   z pełnym szablonem (runtime_build.py upload-dir --template full).", ""]
        n += 1
    steps += [f"{n}. Wgraj zawartość katalogu data/ tego folderu do /data konsoli (nadpisz istniejące pliki);",
              "   najlepiej w tej kolejności (manifesty na końcu):"]
    steps += [f"     {f['remote']}  ({f['size']} B, sha256 {f['sha256'][:16]}…)" for f in files]
    n += 1
    if plan["remove"]:
        steps += ["", f"{n}. Usuń (nie ma ich w {version}):"] + [f"     {r}" for r in plan["remove"]]
        n += 1
    executables = ", ".join(f["remote"].rsplit("/", 1)[1] for f in files if f["exec"]) or "brak"
    steps += ["", f"Pliki wykonywalne: {executables} — prawa 755 (SITE CHMOD; bez tego aplikacja naprawia je sama).",
              f"Pozostałe pliki pakietu ({len(runtime['same'])}, w tym gbe_fork) są bez zmian.",
              f"Spis z pełnymi sumami: upload.json. Aplikacja sprawdza pliki względem {rm.manifest_name(version)}",
              "i template.json przed uruchomieniem gry."]
    (out / "UPLOAD.txt").write_text("\n".join(steps) + "\n")
    say(f"upload folder {out}: {len(files)} files" + (f", rename {old_dir} -> {new_dir}" if rename else ""))
    return 0


def manifest_cmd(args) -> int:
    args.name = args.name or rm.manifest_name(args.version)
    files, dirs = rm.scan(Path(args.directory), exclude={args.name})
    doc = rm.document(args.version, files, dirs=dirs if args.dirs else None,
                      capabilities=args.capability if args.capability else None)
    problems = rm.check_document(doc)
    for problem in problems:
        print(f"runtime_build: {problem}", file=sys.stderr)
    if problems and not args.force:
        return 1
    rm.write_text_atomic(Path(args.directory) / args.name, rm.dumps(doc))
    say(f"{args.name}: {len(files)} files")
    return 0


# ---- GitHub release of the in-title runtime (runtime_fetch.c downloads it) ------------------

RELEASE_REPOSITORY = "sysophelper-droid/ps5pcgl"     # src/release_fetch.h RELEASE_FETCH_OWNER / RELEASE_FETCH_REPO
RELEASE_DIR = ROOT / "dist/release"
PIN_HEADER = ROOT / "src/runtime_pin_data.h"
HOST_NAME = "pw.bin"
# Keys of the lock's pinned sources worth naming in SOURCES.txt (never local paths such as wine_ps5.upstream_root).
SOURCE_KEYS = ("version", "tag", "repository", "commit", "revision", "patched_revision", "url", "sha256", "license")


def release_tag(version: str) -> str:
    return f"runtime-{version}"


def sources_text(pw: dict, doc: dict, package_sources: str) -> str:
    """LGPL corresponding-source note: the base release, our patch series (as shipped in ps5steam-source/ of the zip and
    third_party/prospero-win/patches of the repository) and every pinned upstream revision of the lock."""
    def pinned(spec: dict) -> str:
        return ", ".join(f"{k} {spec[k]}" for k in SOURCE_KEYS if isinstance(spec.get(k), (str, int)) and spec.get(k) != "")
    lines = [f"Corresponding source of the PS5 PC Game Launcher runtime {doc['version']}",
             f"(release {release_tag(doc['version'])} of https://github.com/{RELEASE_REPOSITORY}).", ""]
    if pw:
        lines += [f"Base: prospero-win {pw.get('tag', '?')} ({pw.get('revision', '?')}), {pw.get('license', '?')}",
                  f"  {pw.get('repository', '')}"]
        if isinstance(pw.get("release"), dict):
            lines.append(f"  release {pw['release'].get('url', '')} sha256 {pw['release'].get('sha256', '')}")
    patches = doc.get("patches", [])
    lines += ["", f"Fork patches applied in order with git am ({len(patches)}): pw-{doc['version']}/ps5steam-source/ in the zip,",
              f"  third_party/prospero-win/patches/ at tag {release_tag(doc['version'])} of the repository"]
    lines += [f"  {p['file']}  sha256 {p['sha256']}" for p in patches]
    wine_patches = doc.get("wine_patches", [])
    if wine_patches:
        lines += ["", f"Upstream Wine commits applied before them ({len(wine_patches)}): ps5steam-source/upstream/"]
        lines += [f"  {p['file']}  commit {p.get('commit', '?')}  sha256 {p['sha256']}" for p in wine_patches]
    wine = (pw or {}).get("wine_ps5", {})
    if isinstance(wine.get("wine_series"), dict):
        series = wine["wine_series"]
        lines += ["", f"Wine patch series inside the fork: {series.get('patches', '?')} patches, sha256 {series.get('sha256', '?')}"]
    for key in ("prx_foundation", "freetype", "ffmpeg"):
        if isinstance(wine.get(key), dict) and pinned(wine[key]):
            lines.append(f"{key}: {pinned(wine[key])}")
    radv = wine.get("radv")
    if isinstance(radv, dict):
        for key, spec in sorted(radv.items()):
            if isinstance(spec, dict) and pinned(spec):
                lines.append(f"radv {key}: {pinned(spec)}")
    components = (pw or {}).get("components", {})
    if components:
        lines += ["", "Components:"]
        for name, spec in sorted(components.items()):
            if isinstance(spec, dict) and pinned(spec):
                lines.append(f"  {name}: {pinned(spec)}")
        kit = components.get("deathloop", {})
        if kit.get("heap_source"):
            lines += ["", *deathloop_sources(kit)]
            for item in components["dxvk"]["patches"] + pw["fork"]["patches"]:
                if item["file"].startswith(("dxvk/", "0181-", "0182-", "0183-", "0184-", "0185-", "0186-")):
                    lines.append(f"  {item['file']}  {item['origin']}")
    lines += ["", "The package's own source notes (pw-<version>/SOURCES.txt):", "", package_sources.rstrip(), ""]
    return "\n".join(lines)


def pin_header(info: dict) -> str:
    return ("/* SPDX-License-Identifier: GPL-3.0-or-later */\n"
            "/* Generated by scripts/runtime_build.py publish - do not edit. */\n"
            "#ifndef PS5PCGL_RUNTIME_PIN_DATA_H\n#define PS5PCGL_RUNTIME_PIN_DATA_H\n"
            f"#define RUNTIME_PIN_VERSION \"{info['version']}\"\n"
            f"#define RUNTIME_PIN_ZIP \"{info['zip']}\"\n"
            f"#define RUNTIME_PIN_ZIP_SIZE {info['zip_size']}ull\n"
            f"#define RUNTIME_PIN_ZIP_SHA256 \"{info['zip_sha256']}\"\n"
            f"#define RUNTIME_PIN_MANIFEST_SHA256 \"{info['manifest_sha256']}\"\n"
            f"#define RUNTIME_PIN_MANIFEST \"{info.get('manifest') or rm.manifest_name(info['version'])}\"\n"
            f"#define RUNTIME_PIN_GBE \"{info['gbe']}\"\n"
            f"#define RUNTIME_PIN_GBE_SHA256 \"{info['gbe_sha256']}\"\n"
            f"#define RUNTIME_PIN_ENTRIES {info['entries']}u\n"
            f"#define RUNTIME_PIN_FILES {info['files']}u\n"
            f"#define RUNTIME_PIN_UNPACKED {info['unpacked']}ull\n"
            f"#define RUNTIME_PIN_TEMPLATE_ZIP \"{info['template_zip']}\"\n"
            f"#define RUNTIME_PIN_TEMPLATE_ZIP_SIZE {info['template_zip_size']}ull\n"
            f"#define RUNTIME_PIN_TEMPLATE_ZIP_SHA256 \"{info['template_zip_sha256']}\"\n"
            f"#define RUNTIME_PIN_TEMPLATE_MANIFEST_SHA256 \"{info['template_manifest_sha256']}\"\n"
            f"#define RUNTIME_PIN_TEMPLATE_ENTRIES {info['template_entries']}u\n"
            f"#define RUNTIME_PIN_TEMPLATE_FILES {info['template_files']}u\n"
            f"#define RUNTIME_PIN_TEMPLATE_UNPACKED {info['template_unpacked']}ull\n"
            "#endif\n")


SAFE_COMPONENT = re.compile(r"^[A-Za-z0-9._-]{1,128}$")


def safe_component(value, what: str) -> str:
    """One path component of a URL or folder: [A-Za-z0-9._-] only, never "." or ".."."""
    if not isinstance(value, str) or not SAFE_COMPONENT.match(value) or value in (".", ".."):
        raise BuildError(f"{what} {value!r} is not a safe name ([A-Za-z0-9._-])")
    return value


TEMPLATE_MANIFEST = "template.json"


def template_asset(version: str) -> str:
    return f"ps5pcgl-template-{version}.zip"


def template_source(package: dict, pw: dict, folder: Path | None = None) -> Path:
    """The prefix template zip of the package's runtime (runtime_build.py template / template-retag / template-overlay:
    .toolchain/runtime/template-build/<family>-template-<template_version>.zip), checked against template-build/SHA256SUMS
    and, when the lock names one, its pinned digest (build.template.zip_sha256)."""
    version = package.get("template_version")
    if not isinstance(version, str) or not rm.version_ok(version):
        raise BuildError("package.json names no template_version")
    folder = folder or OUT / "template-build"
    source = folder / rm.template_zip_name(version)
    if not source.is_file():
        raise BuildError(f"{source.name} not found in {folder}: build it (runtime_build.py template / template-overlay)")
    digest = rm.sha256_file(source)
    sums = folder / "SHA256SUMS"
    listed = {}
    if sums.is_file():
        for line in sums.read_text().splitlines():
            if len(line.split()) == 2:
                listed[line.split()[1]] = line.split()[0]
    if listed.get(source.name) != digest:
        raise BuildError(f"{source.name} does not match template-build/SHA256SUMS")
    pinned = (pw or {}).get("build", {}).get("template", {}).get("zip_sha256")
    if pinned and (pw or {}).get("fork", {}).get("runtime_version") == package.get("version") and pinned != digest:
        raise BuildError(f"{source.name} is not the template pinned in the lock ({pinned})")
    return source


def publish_template(source_zip: Path, out: Path, version: str) -> dict:
    """The template asset of a runtime release (1.4.2, GitHub issue #1: the app could not launch games without it). Every
    file of <family>/runtime/template/<version>/ (ps5steam/, ps5pcgamelauncher/ or ps5pcgl/) moved under runtime/template/<version>/ - the
    folder the app installs it to below its runtime root (APP_PATH_TEMPLATE) - checked against template.json, whose bytes
    are kept (the app pins its digest: a template deployed from a Mac with the same file passes too). Reproducible
    (rm.write_zip)."""
    target = f"runtime/template/{version}/"
    with tempfile.TemporaryDirectory(dir=out) as scratch, zipfile.ZipFile(source_zip) as archive:
        infos = [i for i in archive.infolist() if not i.is_dir()]
        bases = [f"{root}runtime/template/{version}/" for root in rm.ZIP_ROOTS]
        base = next((b for b in bases if b + TEMPLATE_MANIFEST in {i.filename for i in infos}), None)
        if base is None:
            raise BuildError(f"{source_zip.name} holds no template of {version} (retag it first: template-retag)")
        names = {i.filename: i for i in infos}
        if len(names) != len(infos) or not all(n.startswith(base) for n in names):
            raise BuildError(f"{source_zip.name}: members outside {base} or duplicated")
        raw = archive.read(base + TEMPLATE_MANIFEST)
        doc = json.loads(raw)
        if doc.get("version") != version or doc.get("kind") != "wine-prefix-template" or rm.check_document(doc):
            raise BuildError(f"{source_zip.name}: template.json is not a valid template of {version}")
        listed = {base + f["path"]: f for f in doc["files"]}
        if len(listed) != len(doc["files"]) or set(listed) | {base + TEMPLATE_MANIFEST} != set(names):
            raise BuildError(f"{source_zip.name}: members and template.json differ")
        members = []
        for name, entry in sorted(listed.items()):
            info = names[name]
            if (info.external_attr >> 16) & 0o170000 not in (0, stat.S_IFREG):
                raise BuildError(f"template member {name!r} is not a regular file")
            rel = target + entry["path"]
            why = rm.zip_name_problem(rel)
            if why:
                raise BuildError(f"template member {rel!r}: {why}")
            path = Path(scratch) / rel
            path.parent.mkdir(parents=True, exist_ok=True)
            with archive.open(info) as source, path.open("wb") as handle:
                shutil.copyfileobj(source, handle, 1 << 20)
            if path.stat().st_size != entry["size"] or rm.sha256_file(path) != entry["sha256"]:
                raise BuildError(f"{name} does not match template.json")
            members.append((rel, path, 0o755 if entry.get("exec") else 0o644))
        manifest = Path(scratch) / target / TEMPLATE_MANIFEST
        manifest.parent.mkdir(parents=True, exist_ok=True)
        manifest.write_bytes(raw)
        members.append((target + TEMPLATE_MANIFEST, manifest, 0o644))
        asset = template_asset(version)
        digest = rm.write_zip(out / asset, members)
        return {"template_zip": asset, "template_zip_size": (out / asset).stat().st_size, "template_zip_sha256": digest,
                "template_manifest_sha256": hashlib.sha256(raw).hexdigest(), "template_entries": len(members),
                "template_files": len(doc["files"]), "template_unpacked": sum(p.stat().st_size for _, p, _ in members),
                "template_url": f"https://github.com/{RELEASE_REPOSITORY}/releases/download/{release_tag(version)}/{asset}",
                "template_source_sha256": rm.sha256_file(source_zip)}


def publish_release(package_dir: Path, out_root: Path, pw: dict, pin: Path | None, template_zip: Path | None = None) -> dict:
    """The release folder of an in-title package (runtime_build.py package --in-title). The zip keeps the package's
    layout (pw-<version>/, runtime/gbe/<tag>/) without pw.bin; the manifest inside loses pw.bin's entry so the app's
    check of the folder (runtime_check, runtime_fetch) passes without it. Since 1.4.2 the release also carries the prefix
    template as its own asset (publish_template; template_zip None: the package's template from template-build).
    Returns release.json's content."""
    package = json.loads((package_dir / "package.json").read_text())
    version, host = package.get("version"), package.get("host_dir")
    if package.get("layout") != "in-title" or host != f"pw-{version}" or not rm.version_ok(version):
        raise BuildError(f"{package_dir}: not an in-title package (runtime_build.py package --in-title)")
    for value, what in ((version, "version"), (release_tag(version), "tag"), (package["zip"], "asset"),
                        (package["gbe"]["tag"], "gbe tag")):
        safe_component(value, what)
    source_zip = package_dir / package["zip"]
    if rm.sha256_file(source_zip) != package["zip_sha256"]:
        raise BuildError(f"{source_zip.name} is not the package's {package['zip_sha256']}")
    template_zip = template_zip or template_source(package, pw)
    gbe_base = package["gbe"]["dir"].strip("/")
    if gbe_base != f"runtime/gbe/{package['gbe']['tag']}":
        raise BuildError("unexpected gbe folder in package.json")
    # Built and checked in a fresh folder, then moved into place; the pin is written last.
    out_root.mkdir(parents=True, exist_ok=True)
    final = out_root / release_tag(version)
    out = Path(tempfile.mkdtemp(prefix=f".{release_tag(version)}-", dir=out_root))
    try:
        info = publish_build(package, package_dir, source_zip, out, pw, version, host, gbe_base, template_zip)
        publish_check(out, info, version, host)
        if final.exists():
            old = Path(tempfile.mkdtemp(prefix=f".old-{release_tag(version)}-", dir=out_root))
            final.rename(old / "release")
            out.rename(final)
            shutil.rmtree(old)
        else:
            out.rename(final)
    except BaseException:
        shutil.rmtree(out, ignore_errors=True)
        raise
    if pin is not None:
        text = pin_header(info)
        if not pin.is_file() or pin.read_text() != text:
            rm.write_text_atomic(pin, text)
    return info


def publish_check(out: Path, info: dict, version: str, host: str) -> None:
    """The finished folder as the console will see it: the zip's digest and entries, no pw.bin, its manifest the
    published one, and pw.bin the file the package's manifest named."""
    if rm.sha256_file(out / info["zip"]) != info["zip_sha256"] or (out / info["zip"]).stat().st_size != info["zip_size"]:
        raise BuildError("the written zip is not the one described")
    with zipfile.ZipFile(out / info["zip"]) as z:
        names = z.namelist()
        if len(names) != info["entries"] or len(set(names)) != len(names) or f"{host}/{HOST_NAME}" in names:
            raise BuildError("the written zip has other entries than planned")
        manifest = rm.manifest_name(version)
        if z.read(f"{host}/{manifest}") != (out / manifest).read_bytes():
            raise BuildError("the zip's manifest is not the published one")
        if z.testzip() is not None:
            raise BuildError("the written zip fails its CRC check")
    if rm.sha256_file(out / HOST_NAME) != info["pw_bin_sha256"]:
        raise BuildError("pw.bin is not the file of the package's manifest")
    asset = out / info["template_zip"]
    if rm.sha256_file(asset) != info["template_zip_sha256"] or asset.stat().st_size != info["template_zip_size"]:
        raise BuildError("the written template zip is not the one described")
    with zipfile.ZipFile(asset) as z:
        names = z.namelist()
        prefix = f"runtime/template/{version}/"
        if len(names) != info["template_entries"] or len(set(names)) != len(names) or not all(n.startswith(prefix) for n in names):
            raise BuildError("the written template zip has other entries than planned")
        if hashlib.sha256(z.read(prefix + TEMPLATE_MANIFEST)).hexdigest() != info["template_manifest_sha256"]:
            raise BuildError("the template zip's template.json is not the pinned one")
        if z.testzip() is not None:
            raise BuildError("the written template zip fails its CRC check")


def publish_build(package: dict, package_dir: Path, source_zip: Path, out: Path, pw: dict, version: str, host: str,
                  gbe_base: str, template_zip: Path) -> dict:
    asset_manifest = rm.manifest_name(version)    # ps5pcgl-runtime.json from 0.2.0-ps5pcgl.37 (src/runtime_prospero.h)
    manifest_name, host_name = f"{host}/{asset_manifest}", f"{host}/{HOST_NAME}"
    with tempfile.TemporaryDirectory(dir=out) as scratch, zipfile.ZipFile(source_zip) as archive:
        members, doc, host_digest, sources = [], None, None, ""
        for info in archive.infolist():
            name = info.filename
            if name.endswith("/"):
                continue
            # The console extracts with release_fetch_unzip: the manifest's own path rules (no : * ? " < > | either).
            why = rm.zip_name_problem(name) or rm.path_problem(name)
            if why or not (name.startswith(host + "/") or name.startswith(gbe_base + "/")):
                raise BuildError(f"zip member {name!r}: {why or 'outside pw-<version>/ and the gbe folder'}")
            if (info.external_attr >> 16) & 0o170000 not in (0, stat.S_IFREG):
                raise BuildError(f"zip member {name!r} is not a regular file")
            mode = 0o755 if (info.external_attr >> 16) & 0o111 else 0o644
            if name == manifest_name:
                doc = json.loads(archive.read(info))
                continue
            target = (out / HOST_NAME) if name == host_name else Path(scratch) / name
            target.parent.mkdir(parents=True, exist_ok=True)
            with archive.open(info) as source, target.open("wb") as handle:
                shutil.copyfileobj(source, handle, 1 << 20)
            if name == host_name:
                host_digest = rm.sha256_file(target)
                continue
            if name == f"{host}/SOURCES.txt":
                sources = target.read_text(errors="replace")
            members.append((name, target, mode))
        if doc is None or host_digest is None:
            raise BuildError(f"{source_zip.name} has no {manifest_name} or {host_name}")
        if doc.get("version") != version or doc.get("layout") != "in-title":
            raise BuildError(f"{manifest_name} is not the in-title manifest of {version}")
        entry = next((f for f in doc["files"] if f["path"] == HOST_NAME), None)
        if not entry or entry["sha256"] != host_digest:
            raise BuildError(f"{HOST_NAME} differs from its manifest entry")
        doc["files"] = [f for f in doc["files"] if f["path"] != HOST_NAME]
        problems = rm.check_document(doc)
        if problems:
            raise BuildError("runtime manifest: " + "; ".join(problems[:10]))
        # Every file of the manifest is in the zip, unchanged (the console checks the same after extracting).
        present = {name[len(host) + 1:]: path for name, path, _ in members if name.startswith(host + "/")}
        for f in doc["files"]:
            if f["path"] not in present or rm.sha256_file(present[f["path"]]) != f["sha256"] or \
                    ("size" in f and present[f["path"]].stat().st_size != f["size"]):
                raise BuildError(f"{f['path']} differs from the manifest")
        extra = sorted(set(present) - {f["path"] for f in doc["files"]})
        if extra:
            raise BuildError(f"files outside the manifest: {', '.join(extra[:5])}")
        gbe_json = Path(scratch) / gbe_base / "gbe.json"
        if not gbe_json.is_file():
            raise BuildError("no gbe.json in the package")
        # The gbe folder against its own manifest, file by file (runtime_fetch checks the same on the console).
        gbe_doc = json.loads(gbe_json.read_text())
        gbe_present = {name[len(gbe_base) + 1:]: path for name, path, _ in members if name.startswith(gbe_base + "/")}
        gbe_files = gbe_doc.get("files") if isinstance(gbe_doc, dict) else None
        if not isinstance(gbe_files, list) or rm.check_document(gbe_doc):
            raise BuildError("gbe.json is not a valid manifest")
        for f in gbe_files:
            if f["path"] not in gbe_present or rm.sha256_file(gbe_present[f["path"]]) != f["sha256"] or \
                    ("size" in f and gbe_present[f["path"]].stat().st_size != f["size"]):
                raise BuildError(f"gbe {f['path']} differs from gbe.json")
        gbe_extra = sorted(set(gbe_present) - {f["path"] for f in gbe_files} - {"gbe.json"})
        if gbe_extra:
            raise BuildError(f"gbe files outside gbe.json: {', '.join(gbe_extra[:5])}")
        text = rm.dumps(doc)
        manifest_path = Path(scratch) / manifest_name
        rm.write_text_atomic(manifest_path, text)
        members.append((manifest_name, manifest_path, 0o644))
        zip_name = package["zip"]
        digest = rm.write_zip(out / zip_name, members)
        shutil.copyfile(manifest_path, out / asset_manifest)
        info = {"format": "ps5pcgl-runtime-release/1", "version": version, "tag": release_tag(version),
                "url": f"https://github.com/{RELEASE_REPOSITORY}/releases/download/{release_tag(version)}/{zip_name}",
                "zip": zip_name, "zip_size": (out / zip_name).stat().st_size, "zip_sha256": digest,
                "manifest": asset_manifest, "manifest_sha256": rm.sha256_file(out / asset_manifest), "gbe": package["gbe"]["tag"],
                "gbe_sha256": rm.sha256_file(gbe_json), "entries": len(members),
                "files": sum(1 for f in doc["files"] if f["path"] not in rm.MANIFEST_NAMES),
                "unpacked": sum(path.stat().st_size for _, path, _ in members),
                "pw_bin_sha256": host_digest, "pw_bin": HOST_NAME, "source_package_sha256": package["zip_sha256"]}
        (out / "SOURCES.txt").write_text(sources_text(pw, doc, sources))
    info.update(publish_template(template_zip, out, version))
    rm.write_text_atomic(out / "release.json", json.dumps(info, indent=2) + "\n")
    sums = {zip_name: digest, asset_manifest: info["manifest_sha256"], "SOURCES.txt": rm.sha256_file(out / "SOURCES.txt"),
            info["template_zip"]: info["template_zip_sha256"]}
    (out / "SHA256SUMS").write_text("".join(f"{v}  {k}\n" for k, v in sums.items()))
    return info


def publish_cmd(args) -> int:
    lock = Path(args.lock)
    pw = json.loads(lock.read_text()) if lock.is_file() else {}
    version = args.version or pw.get("fork", {}).get("runtime_version")
    package_dir = Path(args.package) if args.package else OUT / "package" / f"{version}-in-title"
    if args.sync_private_version:
        if (args.no_pin or Path(args.pin) != PIN_HEADER or lock != PW_LOCK or Path(args.out) != RELEASE_DIR
                or version != pw["fork"]["runtime_version"] or not pw["fork"]["eboot_sha256"]
                or not pw["build"]["template"]["zip_sha256"] or args.template or args.package):
            raise BuildError("--sync-private-version requires the pinned current release and the default app paths")
        package = json.loads((package_dir / "package.json").read_text())
        if package.get("version") != version or package.get("template_version") != version:
            raise BuildError("the package and template must both match the app's runtime")
        header = ROOT / "src/runtime_prospero.h"
        text, count = re.subn(r'^#define PS5PCGL_PRIVATE_RUNTIME_VERSION "[^"]+"$',
                              f'#define PS5PCGL_PRIVATE_RUNTIME_VERSION "{version}"', header.read_text(), flags=re.M)
        if count != 1:
            raise BuildError(f"expected exactly one private version in {header}")
    info = publish_release(package_dir, Path(args.out), pw, None if args.no_pin else Path(args.pin),
                           Path(args.template) if args.template else None)
    if args.sync_private_version and text != header.read_text():
        rm.write_text_atomic(header, text)
    say(f"release {info['tag']}: {info['zip']} {info['zip_size']} B sha256 {info['zip_sha256']} "
        f"({info['entries']} entries, manifest {info['manifest_sha256']}); pw.bin {info['pw_bin_sha256']}; "
        f"{info['template_zip']} {info['template_zip_size']} B sha256 {info['template_zip_sha256']} "
        f"({info['template_entries']} entries, template.json {info['template_manifest_sha256']})")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("fetch").set_defaults(func=fetch)
    p = sub.add_parser("verify")
    p.add_argument("--locks-only", action="store_true", help="skip the downloads")
    p.set_defaults(func=verify)
    sub.add_parser("gbe").set_defaults(func=gbe_cmd)
    p = sub.add_parser("title")
    p.add_argument("--control", action="store_true", help="unpatched v0.2.0, compared with the release")
    p.add_argument("--in-title", action="store_true",
                   help="the host for /app0/pw.bin of PPSA99587 (docs/research/RUNTIME_PRIVATE.md) -> title-build/intitle/")
    p.set_defaults(func=title_cmd)
    sub.add_parser("lapy").set_defaults(func=lapy_cmd)
    p = sub.add_parser("wine-ps5")
    p.add_argument("--wintrust-only", action="store_true", help="build the two PE targets with a separate receipt")
    p.add_argument("--control", action="store_true", help="v0.2.0 alone, compared with the release's modules")
    p.add_argument("--jobs", type=int, default=8)
    p.set_defaults(func=wine_ps5_cmd)
    p = sub.add_parser("template")
    p.add_argument("--jobs", type=int, default=8)
    p.add_argument("--detach", action="store_true")
    p.add_argument("--stop-after-wine", action="store_true")
    p.add_argument("--wine-build", choices=("auto", "cross", "upstream"), default="auto",
                   help="cross: native cross-compile + DBT (default on arm64); upstream: build_host_wine.sh in amd64")
    p.set_defaults(func=template_cmd)
    sub.add_parser("status").set_defaults(func=status_cmd)
    p = sub.add_parser("package")
    p.add_argument("--upstream", action="store_true", help="the release's own eboot.bin, no capabilities")
    p.add_argument("--in-title", action="store_true",
                   help="package for the host inside PPSA99587 (pw-<version>/, pw.bin, no PPSA99995 title files)")
    p.set_defaults(func=package_cmd)
    sub.add_parser("template-retag").set_defaults(func=template_retag_cmd)
    sub.add_parser("template-overlay").set_defaults(func=template_overlay_cmd)
    p = sub.add_parser("radv")
    p.add_argument("--jobs", type=int, default=6, help="ninja jobs (build-radv-title.sh JOBS; 3 while other builds share Docker)")
    p.set_defaults(func=radv_cmd)
    p = sub.add_parser("zink")
    p.add_argument("--jobs", type=int, default=2)
    p.set_defaults(func=zink_cmd)
    p = sub.add_parser("components")
    p.add_argument("--from", dest="source", default=str(ROOT / ".local/runtime04/pe"),
                   help="scripts/runtime04_pe.py's output (VKD3D-Proton build, Microsoft.NET)")
    p.set_defaults(func=components_cmd)
    p = sub.add_parser("upload-dir")
    p.add_argument("--since", required=True, help="the runtime version on the console")
    p.add_argument("--out", required=True)
    p.add_argument("--console-runtime", choices=("ps5pcgamelauncher-runtime", "ps5steam-runtime"),
                   default="ps5pcgamelauncher-runtime",
                   help="runtime folder on the console's /data (ps5steam-runtime: app not migrated yet, docs/REBRAND.md)")
    p.add_argument("--template", choices=("rename", "full"), default="rename",
                   help="rename: the console renames the old template folder; full: upload the whole template")
    p.set_defaults(func=upload_dir_cmd)
    p = sub.add_parser("manifest")
    p.add_argument("directory")
    p.add_argument("--version", required=True)
    p.add_argument("--capability", action="append", choices=rm.CAPABILITIES)
    p.add_argument("--name", help="manifest file name (default the version's <family>-runtime.json)")
    p.add_argument("--dirs", action="store_true")
    p.add_argument("--force", action="store_true", help="write even when the console would refuse it")
    p.set_defaults(func=manifest_cmd)
    p = sub.add_parser("publish", help="the GitHub release folder of the in-title package and the app's pin")
    p.add_argument("--version", help="runtime version (default: the lock's fork.runtime_version)")
    p.add_argument("--package", help="package folder (default .toolchain/runtime/package/<version>-in-title)")
    p.add_argument("--out", default=str(RELEASE_DIR), help="release root (default dist/release)")
    p.add_argument("--pin", default=str(PIN_HEADER), help="pin header for the app (default src/runtime_pin_data.h)")
    p.add_argument("--sync-private-version", action="store_true", help="also select this runtime in src/runtime_prospero.h")
    p.add_argument("--no-pin", action="store_true", help="write no pin header")
    p.add_argument("--template", help="prefix template zip (default .toolchain/runtime/template-build/"
                                      "<family>-template-<package template_version>.zip)")
    p.add_argument("--lock", default=str(PW_LOCK), help=argparse.SUPPRESS)
    p.set_defaults(func=publish_cmd)
    p = sub.add_parser("bump", help="start the next runtime release in the lock")
    p.add_argument("--version", help="the new runtime version (default: the next number)")
    p.add_argument("--origin", action="append", help="origin of the new patch ('text', or 'NNNN=text' for one of several)")
    p.add_argument("--capability", action="append", help="capability a new patch gives ('cap' or 'NNNN:cap')")
    p.add_argument("--dry-run", action="store_true", help="print the lock's diff, write nothing")
    p.add_argument("--lock", default=str(PW_LOCK), help=argparse.SUPPRESS)
    p.add_argument("--patches", default=str(PATCH_DIR), help=argparse.SUPPRESS)
    p.set_defaults(func=bump_cmd)
    p = sub.add_parser("unpin", help="reopen the pins of the current, never deployed release for a rebuild")
    p.add_argument("--version", help="the same release under the new name (0.2.0-ps5steam.37 -> 0.2.0-ps5pcgl.37)")
    p.add_argument("--offline-ok", action="store_true",
                   help="rename although origin could not be asked whether runtime-<old> is published")
    p.add_argument("--dry-run", action="store_true", help="print the lock's diff, write nothing")
    p.add_argument("--lock", default=str(PW_LOCK), help=argparse.SUPPRESS)
    p.add_argument("--patches", default=str(PATCH_DIR), help=argparse.SUPPRESS)
    p.add_argument("--out", default=str(OUT), help=argparse.SUPPRESS)
    p.set_defaults(func=unpin_cmd)
    p = sub.add_parser("pin", help="pin the built title, template and package of the bumped release")
    p.add_argument("--derivation", help="build.template.derivation_<v>: how the template was made")
    p.add_argument("--changed", help="wine_ps5.checks.runtime_<v>.changed_vs_<previous>: what changed")
    p.add_argument("--date", help="wine_ps5.checks.runtime_<v>.date (default today)")
    p.add_argument("--dry-run", action="store_true", help="print the lock's diff, write nothing")
    p.add_argument("--lock", default=str(PW_LOCK), help=argparse.SUPPRESS)
    p.add_argument("--patches", default=str(PATCH_DIR), help=argparse.SUPPRESS)
    p.add_argument("--out", default=str(OUT), help=argparse.SUPPRESS)
    p.set_defaults(func=pin_cmd)
    args = parser.parse_args(argv)
    try:
        return args.func(args)
    except (BuildError, rr.ReleaseError, rm.ManifestError, subprocess.CalledProcessError, OSError, zipfile.BadZipFile) as error:
        print(f"runtime_build: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
