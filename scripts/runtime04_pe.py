#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""PE pieces of the prospero-win runtime 0.2.0-ps5steam.4 (docs/research/D3D12.md,
docs/research/WINE_MONO.md section 9): host-only preparation. Nothing here touches
the deployed runtime (.3), the console or src/; everything lands under
.local/runtime04/pe/ (logs in its logs/ folder).

Commands:
  vkd3d-fetch  VKD3D-Proton 3.0.1's GitHub release (SHA-256 pinned) -> downloads/,
               its DLLs -> dlls/vkd3d-proton-3.0.1/{x64,x86}/ (reference, unmodified)
  vkd3d-build  Docker (ubuntu:24.04 by digest, native arch, MinGW-w64 posix): the
               release's source commit + PC5's feature-level 12_0 patch, built twice
               in the same path; both builds must agree byte for byte ->
               dlls/vkd3d-proton-3.0.1-ps5steam.1/{x64,x86}/ + build.json
  mono-trim    Wine Mono 11.3.0 from the codecs stage without lib/mono/*-api (the
               compiler's reference assemblies) -> mono/wine-mono-11.3.0/ + mono-trim.json
  dotnet-reg   Docker (linux/amd64, the codecs host-test image and the template's host
               Wine): winemono-support.msi installed into a copy of the template prefix;
               the registry keys it adds -> dotnet-ndp.reg (regedit 5), system.reg.fragment,
               dotnet-reg.json; its C:\\windows\\Microsoft.NET -> template/Microsoft.NET/
  host-test    Docker (as dotnet-reg): the trimmed Mono compiles and runs hello.cs (x64 and
               x86) in a template copy with the .NET keys, from the share/wine/mono layout
  dxvk-build   DXVK 2.6.2-prospero3 + patches/dxvk -> dlls/dxvk-<DXVK_NAME>/ (two rounds, compared)
  dxvk3-build  DXVK 3.1.1 + patches/dxvk3 (C37, opt-in) -> dlls/dxvk-<DXVK3_NAME>/ (two rounds, compared); --source is a
               clone of doitsujin/dxvk at v3.1.1 with its submodules (dxbc-spirv and its spirv_headers included)
  manifest     SHA-256 of everything in .local/runtime04/pe/ -> manifest.json
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tarfile
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / ".local/runtime04/pe"
DOWNLOADS, LOGS = OUT / "downloads", OUT / "logs"
RUNTIME_VERSION, DEPLOYED_VERSION = "0.2.0-ps5steam.4", "0.2.0-ps5steam.3"

VKD3D = {"version": "3.0.1", "repository": "https://github.com/HansKristian-Work/vkd3d-proton.git",
         "commit": "3b10bd7a7ec6a7347e616cf8bea59333afec2255",          # tag v3.0.1 (the release's build)
         "url": "https://github.com/HansKristian-Work/vkd3d-proton/releases/download/v3.0.1/vkd3d-proton-3.0.1.tar.zst",
         "file": "vkd3d-proton-3.0.1.tar.zst", "size": 5163266,
         "sha256": "3cf2315522af5e43605ef6d3c41dad91387040bf97199934f3f7ab76caaa2f0c",
         "license": "LGPL-2.1-or-later"}
# 0.2.0-ps5steam.21: + 0002, shared resources and fences without VK_KHR_external_memory_win32 (PC5 0002 + MihawkOS 0003).
VKD3D_NAME = "3.0.1-ps5steam.2"
VKD3D_PATCHES = (
    {"file": "vkd3d-proton/0001-vkd3d-Feature-level-12_0-with-tiled-resources-tier-1.patch",
     "sha256": "e7c50f485b42506098c371af7a3c283ceafeb7f5a0450d4cc935e85c3ee6772a",
     "origin": "bornaradusin/PC5 cca889738e922229d73cd314888c9ce88faef801 (v1.8.7) "
               "patches/vkd3d-proton/0001, byte for byte (LGPL-2.1-or-later)"},
    {"file": "vkd3d-proton/0002-vkd3d-Shared-resources-without-VK_KHR_external_memory_win32.patch",
     "sha256": "a89570a8c6caad4786668630fa3a0457ce54156575ac4439ba21e5012ba57932",
     "origin": "bornaradusin/PC5 fb458e5ea41f767520126b1a32eab617a222f4c4 patches/vkd3d-proton/0002 + "
               "mihawk-99/PS5_MihawkOS ee6f5304 (6e3b82a14ec3) platform/vkd3d-proton/patches/0003, adapted "
               "(LGPL-2.1-or-later)"})
VKD3D_DLLS = ("d3d12", "d3d12core")
VKD3D_ARCHES = ("x64", "x86")
# 0.2.0-ps5steam.15: DXVK 2.6.2-prospero3 (prospero-win's pw_install.py pin since #709) with PC5's patches/dxvk 0001-0006
# (bornaradusin/PC5 v2.2.2, zlib as DXVK): textures shared within the process without external memory (Koei Tecmo's and
# Unity's Media Foundation cutscenes), a shared render target sampled, D3D9 Reset to a never-hooked window, the video memory
# budget following dxgi.maxDeviceMemory.
DXVK = {"version": "2.6.2-prospero3", "repository": "https://github.com/mpereiraesaa/dxvk.git",
        "commit": "4228f2e06b410df7ea3f552f07c2fd7c9d368df6", "license": "Zlib"}
# 0.2.0-ps5steam.21: + 0007, a shared D3D11 fence that cannot be exported gives out no handle (leolobato/dxvk, Metro Redux).
DXVK_NAME = "2.6.2-prospero3-ps5pcgl.3"
DXVK_PATCH_ORIGIN = "bornaradusin/PC5 patches/dxvk (Zlib)"
DXVK_PATCH_ORIGINS = {"dxvk/0007-dxvk-A-fence-that-cannot-be-exported-gives-out-no-sh.patch":
                      "leolobato/dxvk 7337645df57b4d0543459a52a146c922c1a53e7b (v2.6.2-fence-fix.1; doitsujin/dxvk#6028), "
                      "adapted (Zlib)",
                      "dxvk/0008-deathloop-dxgi-samples.patch": "PS5 PC Game Launcher (sysophelper), Zlib"}
DXVK_DLLS = ("d3d8", "d3d9", "d3d10core", "d3d11", "dxgi")
# 0.2.0-ps5steam.23 (PEERS C37, docs/NIGHT_PLAN_2026-11-16_BC.md): DXVK 3.1.1 beside the default 2.6.2, for games
# whose profile asks for it (capability dxvk3). patches/dxvk3: the 2.6.2-prospero3 changes (mpereiraesaa/dxvk v2.6.2..4228f2e0;
# abc01f7c, 44ea993f, 50719fec and d3d9.padVsOutputs already in 3.x or gone with DXSO), lavavex/nfs-blackbox-ps5's 3.1.1 port of
# 5fde742b, and our patches/dxvk 0001-0007 adapted. Built as dxvk-build builds 2.6.2 (same image), git am --keep-non-patch.
DXVK3 = {"version": "3.1.1", "repository": "https://github.com/doitsujin/dxvk.git",
         "commit": "b1a1c99ab52b687cf950d62c88bc2fa316b41663", "license": "Zlib"}     # tag v3.1.1
DXVK3_NAME = "3.1.1-ps5steam.1"
DXVK3_SOURCE_DATE_EPOCH = 1789493021   # the v3.1.1 commit's time (2026-09-15)
DXVK_SOURCE_DATE_EPOCH = 1761091200   # 2025-10-22, the v2.6.2-prospero3 tag's day
# The build machine: Ubuntu 24.04 (native architecture), by digest, as docker/runtime/Dockerfile.* and PC5 tools/Dockerfile.
BUILD_BASE = "ubuntu:24.04@sha256:68ee22004a9109b44973313b02ff7b1de250f1de0f5ecb628d73f579aaff33ac"   # as docker/runtime and PC5
BUILD_IMAGE = "ps5steam-runtime04-vkd3d:1"
BUILD_PACKAGES = ("g++-mingw-w64-x86-64-posix gcc-mingw-w64-x86-64-posix g++-mingw-w64-i686-posix "
                  "gcc-mingw-w64-i686-posix mingw-w64-tools meson ninja-build glslang-tools git python3 ca-certificates")
SOURCE_DATE_EPOCH = 1778067327   # the v3.0.1 release (2026-05-06T11:35:27Z)

MONO_VERSION = "11.3.0"
MONO_STAGE = ROOT / ".toolchain/codecs/stage-0.2.0-ps5steam.4/data/homebrew/PPSA99995/win/wine/share/wine/mono" / f"wine-mono-{MONO_VERSION}"
HOST_IMAGE = "ps5steam-codecs-mfhost:1"
RUNTIME_WORK_VOLUME = "ps5steam-runtime-work"

DOCKERFILE = f"""# SPDX-License-Identifier: GPL-3.0-or-later
FROM {BUILD_BASE}
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends {BUILD_PACKAGES} \\
 && rm -rf /var/lib/apt/lists/*
ENV LC_ALL=C.UTF-8 TZ=UTC
"""

# Runs in the build image: /src (ro) the pinned clone with submodules, /patches (ro), /out (rw).
BUILD_SH = r"""#!/bin/bash
set -euo pipefail
: "${COMMIT:?}" "${ROUND:?}" "${SOURCE_DATE_EPOCH:?}"
fail() { echo "vkd3d-build: $*" >&2; exit 1; }
work=/build/vkd3d-proton            # the same path in both rounds (__FILE__, debug strings)
rm -rf /build; mkdir -p /build
cp -a /src "$work"
git config --global --add safe.directory '*'
[[ $(git -C "$work" rev-parse HEAD) == "$COMMIT" ]] || fail "not the pinned commit $COMMIT"
git -C "$work" reset -q --hard; git -C "$work" submodule foreach -q --recursive 'git reset -q --hard; git clean -qfdx'
git -C "$work" clean -qfdx
for p in /patches/*.patch; do
  GIT_COMMITTER_NAME=sysophelper GIT_COMMITTER_EMAIL=sysophelper@gmail.com \
    git -C "$work" am -q --committer-date-is-author-date "$p" || fail "patch does not apply: $p"
done
# MinGW-w64 with the posix thread model (as DXVK and vkd3d-proton recommend), named explicitly.
for a in 64:x86_64 32:i686; do
  bits=${a%%:*} triple=${a##*:}-w64-mingw32
  cpu=${a##*:}; [[ $bits == 64 ]] || cpu=x86
  cat > /build/cross$bits.txt <<EOF
[binaries]
c = '$triple-gcc-posix'
cpp = '$triple-g++-posix'
ar = '$triple-ar'
strip = '$triple-strip'
widl = '$triple-widl'
[properties]
needs_exe_wrapper = true
[built-in options]
c_link_args = ['-Wl,--no-insert-timestamp']
cpp_link_args = ['-Wl,--no-insert-timestamp']
[host_machine]
system = 'windows'
cpu_family = '$cpu'
cpu = '$cpu'
endian = 'little'
EOF
done
out=/out/round$ROUND; rm -rf "$out"; mkdir -p "$out"
for arch in x64 x86; do
  bits=64; [[ $arch == x64 ]] || bits=32
  (cd "$work" && meson setup --cross-file /build/cross$bits.txt --buildtype release --strip \
     --prefix /build/install --bindir "$arch" --libdir "$arch" /build/build.$arch) > "$out/meson-$arch.log" 2>&1 \
     || { tail -30 "$out/meson-$arch.log"; fail "meson setup $arch"; }
  ninja -C /build/build.$arch install > "$out/ninja-$arch.log" 2>&1 || { tail -30 "$out/ninja-$arch.log"; fail "ninja $arch"; }
  mkdir -p "$out/$arch"
  for dll in d3d12 d3d12core; do cp "/build/install/$arch/$dll.dll" "$out/$arch/"; done
done
{
  echo "commit $(git -C "$work" rev-parse HEAD)"
  echo "describe $(git -C "$work" describe --always --tags --dirty=+)"
  for t in x86_64 i686; do echo "$t $($t-w64-mingw32-gcc-posix --version | head -1)"; done
  echo "meson $(meson --version)"; echo "glslang $(glslangValidator --version 2>&1 | head -1)"
  echo "binutils $(x86_64-w64-mingw32-ld --version | head -1)"
  dpkg-query -W -f '${Package} ${Version}\n' gcc-mingw-w64-x86-64-posix gcc-mingw-w64-i686-posix mingw-w64-common binutils-mingw-w64-x86-64 meson glslang-tools
} > "$out/toolchain.txt"
for arch in x64 x86; do
  for dll in d3d12 d3d12core; do
    echo "$arch/$dll.dll imports: $(x86_64-w64-mingw32-objdump -p "$out/$arch/$dll.dll" | sed -n 's/^\tDLL Name: //p' | sort -u | tr '\n' ' ')"
  done
done > "$out/imports.txt"
(cd "$out" && sha256sum x64/*.dll x86/*.dll) > "$out/SHA256SUMS"
"""


class Error(Exception):
    pass


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def docker(*args: str, **kwargs) -> subprocess.CompletedProcess:
    if not shutil.which("docker"):
        raise Error("docker is not installed")
    return subprocess.run(["docker", *args], **kwargs)


def write_json(path: Path, data) -> None:
    path.write_text(json.dumps(data, indent=2, sort_keys=True) + "\n")


def fetch(url: str, path: Path, digest: str) -> Path:
    if path.is_file() and sha256(path) == digest:
        return path
    path.parent.mkdir(parents=True, exist_ok=True)
    part = path.with_name(path.name + ".part")
    with urllib.request.urlopen(url, timeout=120) as response, part.open("wb") as f:
        shutil.copyfileobj(response, f)
    if sha256(part) != digest:
        part.unlink()
        raise Error(f"{path.name}: SHA-256 differs from the pin")
    part.replace(path)
    return path


def cmd_vkd3d_fetch(_args) -> None:
    archive = fetch(VKD3D["url"], DOWNLOADS / VKD3D["file"], VKD3D["sha256"])
    if archive.stat().st_size != VKD3D["size"]:
        raise Error("vkd3d-proton archive size differs")
    data = subprocess.run(["zstd", "-dc", str(archive)], check=True, stdout=subprocess.PIPE).stdout
    dest = OUT / "dlls" / f"vkd3d-proton-{VKD3D['version']}"
    shutil.rmtree(dest, ignore_errors=True)
    import io
    files = {}
    with tarfile.open(fileobj=io.BytesIO(data)) as tar:
        for arch in VKD3D_ARCHES:
            for dll in VKD3D_DLLS:
                member = tar.getmember(f"vkd3d-proton-{VKD3D['version']}/{arch}/{dll}.dll")
                if not member.isfile():
                    raise Error(f"{member.name} is not a file")
                target = dest / arch / f"{dll}.dll"
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(tar.extractfile(member).read())
                files[f"{arch}/{dll}.dll"] = {"sha256": sha256(target), "size": target.stat().st_size}
    write_json(dest / "release.json", {"vkd3d_proton": VKD3D, "files": files, "modified": False})
    print(json.dumps(files, indent=1))


def cmd_dxvk_build(args) -> None:
    """DXVK prospero3 + PC5's patches, as vkd3d-build builds VKD3D-Proton: the same image, two rounds, compared."""
    dxvk_build(args, DXVK, DXVK_NAME, "dxvk", DXVK_SOURCE_DATE_EPOCH)


def cmd_dxvk3_build(args) -> None:
    """DXVK 3.1.1 + patches/dxvk3 (C37, opt-in), the same way; -> dlls/dxvk-3.1.1-ps5steam.N/{x64,x86}."""
    dxvk_build(args, DXVK3, DXVK3_NAME, "dxvk3", DXVK3_SOURCE_DATE_EPOCH)


def dxvk_build(args, spec: dict, name: str, series: str, epoch: int) -> None:
    src = Path(args.source).resolve()
    if subprocess.run(["git", "-C", str(src), "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip() != spec["commit"]:
        raise Error(f"{src} is not DXVK {spec['commit']} (git clone + submodule update --init --recursive)")
    # The old private staging directory stops at 0007. Use the actual release inputs.
    patches = (ROOT / "third_party/prospero-win/patches" if series == "dxvk" else OUT / "patches") / series
    if not sorted(patches.glob("*.patch")):
        raise Error(f"no patches in {patches}")
    LOGS.mkdir(parents=True, exist_ok=True)
    ctx = OUT / "build/docker"
    ctx.mkdir(parents=True, exist_ok=True)
    (ctx / "Dockerfile").write_text(DOCKERFILE)
    script = (BUILD_SH.replace("vkd3d-build:", "dxvk-build:").replace("/build/vkd3d-proton", "/build/dxvk")
              .replace("--bindir \"$arch\" --libdir \"$arch\"", "--bindir \"$arch\" --libdir \"$arch\" -Dbuild_id=false")
              .replace("for dll in d3d12 d3d12core; do", "for dll in " + " ".join(DXVK_DLLS) + "; do")
              .replace("widl = '$triple-widl'", "widl = '$triple-widl'\nwindres = '$triple-windres'"))   # DXVK's version resources
    if series == "dxvk3":
        # keeps "[d3d9] ..." subjects: the commits (and DXVK's git describe version string) are those of the series as made
        script = script.replace("git -C \"$work\" am -q", "git -C \"$work\" am -q --keep-non-patch")
    # --jobs reaches the build (BUILD_SH's ninja took every CPU whatever JOBS said; DXVK 3's units need ~1 GB each)
    script = script.replace("ninja -C /build/build.$arch install", "ninja -C /build/build.$arch -j\"${JOBS:-3}\" install")
    assert script.count("for dll in " + " ".join(DXVK_DLLS)) == 2 and "-Dbuild_id=false" in script
    assert (series == "dxvk3") == ("am -q --keep-non-patch" in script) and script.count('-j"${JOBS:-3}" install') == 1
    (ctx / "build-dxvk.sh").write_text(script)
    offline = os.environ.get("PS5PCGL_RUNTIME_OFFLINE") == "1"
    if not offline:
        with (LOGS / "vkd3d-image.log").open("w") as log:
            if docker("build", "-t", BUILD_IMAGE, str(ctx), stdout=log, stderr=subprocess.STDOUT).returncode:
                raise Error("build image (logs/vkd3d-image.log)")
    work = OUT / f"build/{series}-out"
    for round_ in ("1", "2"):
        with (LOGS / f"{series}-build-{round_}.log").open("w") as log:
            r = docker("run", "--rm", *(["--pull=never", "--network=none"] if offline else []),
                       "-v", f"{src}:/src:ro", "-v", f"{patches}:/patches:ro", "-v", f"{work}:/out",
                       "-v", f"{ctx}:/scripts:ro", "-e", f"COMMIT={spec['commit']}", "-e", f"ROUND={round_}",
                       "-e", f"SOURCE_DATE_EPOCH={epoch}", "-e", f"JOBS={args.jobs}", BUILD_IMAGE,
                       "bash", "/scripts/build-dxvk.sh", stdout=log, stderr=subprocess.STDOUT)
            if r.returncode:
                raise Error(f"{series} build round {round_} (logs/{series}-build-{round_}.log)")
    a, b = (work / "round1/SHA256SUMS").read_text(), (work / "round2/SHA256SUMS").read_text()
    if a != b:
        raise Error("the two builds differ:\n" + a + b)
    dest = OUT / "dlls" / f"dxvk-{name}"
    shutil.rmtree(dest, ignore_errors=True)
    files = {}
    for arch in VKD3D_ARCHES:
        for dll in DXVK_DLLS:
            target = dest / arch / f"{dll}.dll"
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(work / "round1" / arch / f"{dll}.dll", target)
            files[f"{arch}/{dll}.dll"] = {"sha256": sha256(target), "size": target.stat().st_size}
    (dest / "licenses").mkdir(parents=True, exist_ok=True)
    shutil.copyfile(src / "LICENSE", dest / "licenses" / "dxvk-LICENSE")
    write_json(dest / "build.json", {
        "name": name, "dxvk": spec,
        "patches": [{"file": f"{series}/{p.name}", "sha256": sha256(p),
                     "origin": DXVK_PATCH_ORIGINS.get(f"{series}/{p.name}", DXVK_PATCH_ORIGIN if series == "dxvk" else
                                                      "the patch's From and Ported-from lines (Zlib)")}
                    for p in sorted(patches.glob("*.patch"))],
        "files": files, "licenses": {"dxvk-LICENSE": sha256(dest / "licenses" / "dxvk-LICENSE")},
        "image": {"base": BUILD_BASE, "packages": BUILD_PACKAGES}, "source_date_epoch": epoch,
        "reproducible": "two builds in /build/dxvk, byte for byte the same",
        "toolchain": (work / "round1/toolchain.txt").read_text().splitlines(),
        "imports": (work / "round1/imports.txt").read_text().splitlines()})
    print(json.dumps(files, indent=1))


def cmd_vkd3d_build(args) -> None:
    src = Path(args.source).resolve()
    if subprocess.run(["git", "-C", str(src), "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip() != VKD3D["commit"]:
        raise Error(f"{src} is not vkd3d-proton {VKD3D['commit']} (git clone + submodule update --init --recursive)")
    patches = OUT / "patches/vkd3d-proton"
    pinned = {e["file"]: e for e in VKD3D_PATCHES}
    have = {f"vkd3d-proton/{p.name}": sha256(p) for p in sorted(patches.glob("*.patch"))}
    if have != {f: e["sha256"] for f, e in pinned.items()}:
        raise Error(f"{patches} is not the pinned VKD3D_PATCHES ({', '.join(sorted(pinned))})")
    LOGS.mkdir(parents=True, exist_ok=True)
    ctx = OUT / "build/docker"
    ctx.mkdir(parents=True, exist_ok=True)
    (ctx / "Dockerfile").write_text(DOCKERFILE)
    (ctx / "build-vkd3d.sh").write_text(BUILD_SH)
    with (LOGS / "vkd3d-image.log").open("w") as log:
        if docker("build", "-t", BUILD_IMAGE, str(ctx), stdout=log, stderr=subprocess.STDOUT).returncode:
            raise Error("build image (logs/vkd3d-image.log)")
    work = OUT / "build/vkd3d-out"
    for round_ in ("1", "2"):
        with (LOGS / f"vkd3d-build-{round_}.log").open("w") as log:
            r = docker("run", "--rm", "-v", f"{src}:/src:ro", "-v", f"{patches}:/patches:ro", "-v", f"{work}:/out",
                       "-v", f"{ctx}:/scripts:ro", "-e", f"COMMIT={VKD3D['commit']}", "-e", f"ROUND={round_}",
                       "-e", f"SOURCE_DATE_EPOCH={SOURCE_DATE_EPOCH}", "-e", f"JOBS={args.jobs}", BUILD_IMAGE,
                       "bash", "/scripts/build-vkd3d.sh", stdout=log, stderr=subprocess.STDOUT)
            if r.returncode:
                raise Error(f"vkd3d build round {round_} (logs/vkd3d-build-{round_}.log)")
    a, b = (work / "round1/SHA256SUMS").read_text(), (work / "round2/SHA256SUMS").read_text()
    if a != b:
        raise Error("the two builds differ:\n" + a + b)
    dest = OUT / "dlls" / f"vkd3d-proton-{VKD3D_NAME}"
    shutil.rmtree(dest, ignore_errors=True)
    files = {}
    for arch in VKD3D_ARCHES:
        for dll in VKD3D_DLLS:
            target = dest / arch / f"{dll}.dll"
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(work / "round1" / arch / f"{dll}.dll", target)
            files[f"{arch}/{dll}.dll"] = {"sha256": sha256(target), "size": target.stat().st_size}
    # LGPL-2.1+ (vkd3d-proton) and MIT (dxil-spirv, dxbc-spirv, linked into d3d12core.dll).
    licenses = {"vkd3d-proton-LICENSE": "LICENSE", "dxil-spirv-LICENSE.MIT": "subprojects/dxil-spirv/LICENSE.MIT",
                "dxbc-spirv-LICENSE": "subprojects/dxil-spirv/subprojects/dxbc-spirv/LICENSE"}
    for name, rel in licenses.items():
        (dest / "licenses").mkdir(parents=True, exist_ok=True)
        shutil.copyfile(src / rel, dest / "licenses" / name)
    patch_info = [{"file": f, "sha256": digest, "origin": pinned[f]["origin"]} for f, digest in have.items()]
    write_json(dest / "build.json", {
        "name": VKD3D_NAME, "vkd3d_proton": VKD3D, "patches": patch_info, "files": files,
        "licenses": {n: sha256(dest / "licenses" / n) for n in licenses}, "image": {"base": BUILD_BASE, "packages": BUILD_PACKAGES},
        "source_date_epoch": SOURCE_DATE_EPOCH, "reproducible": "two builds in /build/vkd3d-proton, byte for byte the same",
        "toolchain": (work / "round1/toolchain.txt").read_text().splitlines(),
        "imports": (work / "round1/imports.txt").read_text().splitlines()})
    print(json.dumps(files, indent=1))


def cmd_mono_trim(_args) -> None:
    src = MONO_STAGE
    if not (src / "bin").is_dir():
        raise Error(f"no staged Wine Mono at {src} (scripts/codecs_build.py stage)")
    dest = OUT / "mono" / f"wine-mono-{MONO_VERSION}"
    shutil.rmtree(dest, ignore_errors=True)
    kept, dropped, dropped_bytes, links = 0, [], 0, []
    for path in sorted(src.rglob("*")):
        rel = path.relative_to(src)
        api = len(rel.parts) >= 3 and rel.parts[0] == "lib" and rel.parts[1] == "mono" and rel.parts[2].endswith("-api")
        if path.is_symlink():
            target = os.readlink(path)
            if api or "-api" in target:
                links.append({"path": str(rel), "target": target})
                continue
            raise Error(f"unexpected link {rel} -> {target}")
        if api:
            if path.is_file():
                dropped.append(str(rel)); dropped_bytes += path.stat().st_size
            continue
        out = dest / rel
        if path.is_dir():
            out.mkdir(parents=True, exist_ok=True)
        else:
            out.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path, out)
            kept += 1
    # Nothing kept may name an -api folder (a config or a link into it).
    named = []
    for path in dest.rglob("*"):
        if path.is_file() and path.suffix in (".config", ".xml", ".txt", ".targets", ".props", ".rsp", ".pc"):
            if b"-api" in path.read_bytes():
                named.append(str(path.relative_to(dest)))
    files = {str(p.relative_to(dest)): {"sha256": sha256(p), "size": p.stat().st_size}
             for p in sorted(dest.rglob("*")) if p.is_file()}
    api_dirs = sorted({Path(d).parts[2] for d in dropped})
    write_json(OUT / "mono-trim.json", {
        "wine_mono": MONO_VERSION, "source": str(src.relative_to(ROOT)), "dest": str(dest.relative_to(ROOT)),
        "kept_files": kept, "kept_bytes": sum(v["size"] for v in files.values()),
        "dropped_files": len(dropped), "dropped_bytes": dropped_bytes, "dropped_dirs": api_dirs,
        "dropped_links": links, "kept_files_naming_api": named, "files": files})
    print(json.dumps({"kept": kept, "dropped": len(dropped), "dropped_mib": dropped_bytes >> 20,
                      "dropped_dirs": len(api_dirs), "links": links, "naming_api": named}, indent=1))


# Host Wine helpers shared by dotnet-reg and host-test (as scripts/codecs/host-test.sh).
HOST_COMMON = r"""set -euo pipefail
fail() { echo "runtime04: $*" >&2; exit 1; }
: "${MONO_VERSION:?}"
[[ -x /work/wine-cross/install/usr/bin/wine ]] || fail "no host Wine in the ps5steam-runtime-work volume"
rm -rf /opt/wine; cp -a /work/wine-cross/install/usr /opt/wine
wine=/opt/wine/bin/wine
# Wine Mono as the runtime package lays it out (share/wine/mono), the trimmed copy.
mkdir -p /opt/wine/share/wine/mono; cp -a "/out/mono/wine-mono-$MONO_VERSION" /opt/wine/share/wine/mono/
chmod -R a+rX /opt/wine/share/wine/mono
prefix_copy() {
    rm -rf "/tmp/prefix-$1"; cp -a /work/template/prefix "/tmp/prefix-$1"
    find "/tmp/prefix-$1" -name .pw-symlinks | while read -r table; do
        while IFS=$'\t' read -r name target; do ln -sfn "$target" "$(dirname "$table")/$name"; done < "$table"
    done
    chown -R prospero:prospero "/tmp/prefix-$1"
}
# As on the console, wineboot must not run (it would install winemono-support.msi itself from
# mscoree's registration): the prefix is marked up to date with wine.inf (Wine's .update-timestamp).
no_update() { stat -c %Y /opt/wine/share/wine/wine.inf > "$1/.update-timestamp"; chown prospero:prospero "$1/.update-timestamp"; }
wine_done() { runuser -u prospero -- env -i PATH=/opt/wine/bin:/usr/bin:/bin HOME=/home/prospero WINEPREFIX="$1" /opt/wine/bin/wineserver -w || true; }
as_wine() {
    local prefix=$1 limit=$2; shift 2
    timeout "$limit" runuser -u prospero -- env -i PATH=/opt/wine/bin:/usr/bin:/bin HOME=/home/prospero USER=prospero \
        WINEPREFIX="$prefix" WINEDEBUG="${WINEDEBUG_TEST:--all}" WINEDLLOVERRIDES="winemenubuilder.exe=d;mshtml=" \
        "$wine" "$@"
}
"""

# winemono-support.msi into a copy of the template, beside a copy that only starts Wine once.
DOTNET_REG_SH = HOST_COMMON + r"""
work=/out/dotnet-work; rm -rf "$work"; mkdir -p "$work/msi" "$work/base" "$work/installed"
msi=/opt/wine/share/wine/mono/wine-mono-$MONO_VERSION/support/winemono-support.msi
sha256sum "$msi" > "$work/msi.sha256"
apt-get update -qq >/dev/null && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends msitools >/dev/null \
    || fail "msitools"
for table in Registry File MsiFileHash Component Property CustomAction; do
    (cd "$work/msi" && msiinfo export "$msi" "$table" > "$table.idt") || fail "msiinfo $table"
done
# The base is the template as it is: no Wine start (on the console wineboot never runs; a start of
# the host Wine updates the prefix, and with Mono in share/wine/mono mscoree's registration then
# installs this very MSI by itself).
prefix_copy base; prefix_copy installed; no_update /tmp/prefix-installed
{ cat /work/template/prefix/.update-timestamp 2>/dev/null || echo none; stat -c %Y /opt/wine/share/wine/wine.inf; } \
    > "$work/update-timestamp.txt"
set +e
: > "$work/exit.txt"
WINEDEBUG_TEST=err+all,fixme-all as_wine /tmp/prefix-installed 1800 msiexec /i \
    "Z:\\opt\\wine\\share\\wine\\mono\\wine-mono-$MONO_VERSION\\support\\winemono-support.msi" /qn \
    > "$work/msiexec.txt" 2>&1
echo "msiexec $?" >> "$work/exit.txt"
set -e
wine_done /tmp/prefix-installed
for side in base installed; do cp "/tmp/prefix-$side/system.reg" "/tmp/prefix-$side/user.reg" "$work/$side/"; done
[[ -d /tmp/prefix-installed/drive_c/windows/Microsoft.NET ]] && cp -a /tmp/prefix-installed/drive_c/windows/Microsoft.NET "$work/installed/"
[[ -d /tmp/prefix-base/drive_c/windows/Microsoft.NET ]] && echo "base has Microsoft.NET" >> "$work/exit.txt"
(cd /tmp/prefix-installed/drive_c && find . -newer /tmp/prefix-base/system.reg -type f | sort) > "$work/installed-new-files.txt" || true
# The fake DLLs dotnetfakedlls.inf names: the host Wine's builtins, to compare with.
cp "/opt/wine/share/wine/mono/wine-mono-$MONO_VERSION/support/dotnetfakedlls.inf" "$work/"
chown -R "$(stat -c %u /out)":"$(stat -c %g /out)" "$work" 2>/dev/null || true
"""

# The trimmed Mono compiles and runs hello.cs, x64 and x86, in a template copy with the .NET keys.
MONO_TEST_SH = HOST_COMMON + r"""
out=/out/host-test; rm -rf "$out"; mkdir -p "$out" /opt/hello
cat > /opt/hello/hello.cs <<'CS'
using System; using System.Runtime.InteropServices;
class Hello {
    [DllImport("kernel32.dll")] static extern uint GetCurrentProcessId();
    static void Main() {
        long sum = 0; for (int i = 0; i < 1000000; i++) sum += i % 3 + i % 2;
        string root = Microsoft.Win32.Registry.GetValue(@"HKEY_LOCAL_MACHINE\Software\Microsoft\.NETFramework", "InstallRoot", null) as string;
        object release = Microsoft.Win32.Registry.GetValue(@"HKEY_LOCAL_MACHINE\Software\Microsoft\NET Framework Setup\NDP\v4\Full", "Release", null);
        Console.WriteLine("hello from .NET " + Environment.Version + " 64bit=" + Environment.Is64BitProcess +
            " pinvoke=" + (GetCurrentProcessId() != 0) + " sum=" + sum + " installroot=" + (root ?? "none") +
            " ndp4release=" + (release ?? "none"));
        Console.WriteLine("runtime dir " + RuntimeEnvironment.GetRuntimeDirectory());
    }
}
CS
chown -R prospero:prospero /opt/hello
# test: the template + dotnet-ndp.reg + template/Microsoft.NET; control: the template alone.
prefix_copy test; no_update /tmp/prefix-test
cp -a /out/template/drive_c/windows/Microsoft.NET /tmp/prefix-test/drive_c/windows/
cp /out/dotnet-ndp.reg /tmp/prefix-test/drive_c/dotnet.reg; chown -R prospero:prospero /tmp/prefix-test/drive_c
prefix_copy control; no_update /tmp/prefix-control
set +e
as_wine /tmp/prefix-test 900 reg import 'C:\dotnet.reg' > "$out/reg-import.txt" 2>&1; echo "exit $?" >> "$out/reg-import.txt"
mcs='Z:\opt\wine\share\wine\mono\wine-mono-'"$MONO_VERSION"'\lib\mono\4.5\mcs.exe'
for bits in 64 32; do
    platform=x64; [[ $bits == 64 ]] || platform=x86
    WINEDEBUG_TEST=err+all as_wine /tmp/prefix-test 1800 "$mcs" -platform:$platform -out:'Z:\opt\hello\hello'"$bits"'.exe' \
        'Z:\opt\hello\hello.cs' > "$out/mcs$bits.txt" 2>&1
    echo "exit $?" >> "$out/mcs$bits.txt"
done
for bits in 64 32; do
    WINEDEBUG_TEST=err+all as_wine /tmp/prefix-test 1800 'Z:\opt\hello\hello'"$bits"'.exe' > "$out/hello$bits.txt" 2>&1
    echo "exit $?" >> "$out/hello$bits.txt"
    WINEDEBUG_TEST=err+all as_wine /tmp/prefix-control 1800 'Z:\opt\hello\hello'"$bits"'.exe' > "$out/control$bits.txt" 2>&1
    echo "exit $?" >> "$out/control$bits.txt"
done
set -e
wine_done /tmp/prefix-test; wine_done /tmp/prefix-control
{ [[ -d /tmp/prefix-control/drive_c/windows/Microsoft.NET ]] && echo "control Microsoft.NET yes" || echo "control Microsoft.NET no"
  grep -c 'NET Framework Setup' /tmp/prefix-control/system.reg || true; } > "$out/control-state.txt"
python3 - "$out" <<'PY'
import json, re, sys
from pathlib import Path
out = Path(sys.argv[1]); summary = {}
for name in ("reg-import", "mcs64", "mcs32", "hello64", "hello32", "control64", "control32"):
    text = (out / f"{name}.txt").read_text(errors="replace")
    summary[name] = {"exit": (re.findall(r"^exit (\d+)", text, re.M) or [None])[-1],
                     "hello": next((l for l in text.splitlines() if l.startswith("hello from")), None),
                     "installroot_error": "error reading registry key for installroot" in text,
                     "not_installed": "Wine Mono is not installed" in text}
summary["control-state"] = (out / "control-state.txt").read_text().split("\n")
(out / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
PY
chown -R "$(stat -c %u /out)":"$(stat -c %g /out)" "$out" 2>/dev/null || true
"""


def run_host(script: str, text: str, log_name: str) -> None:
    if docker("image", "inspect", HOST_IMAGE, capture_output=True).returncode:
        raise Error(f"no {HOST_IMAGE} image (scripts/codecs_build.py host-test builds it)")
    LOGS.mkdir(parents=True, exist_ok=True)
    scripts = OUT / "build/scripts"
    scripts.mkdir(parents=True, exist_ok=True)
    (scripts / script).write_text(text)
    with (LOGS / log_name).open("w") as log:
        r = docker("run", "--rm", "--platform", "linux/amd64", "-v", f"{RUNTIME_WORK_VOLUME}:/work:ro",
                   "-v", f"{scripts}:/scripts:ro", "-v", f"{OUT}:/out", "-e", f"MONO_VERSION={MONO_VERSION}",
                   HOST_IMAGE, "bash", f"/scripts/{script}", stdout=log, stderr=subprocess.STDOUT)
    if r.returncode:
        tail = (LOGS / log_name).read_text(errors="replace").splitlines()[-20:]
        raise Error(f"{script} failed (logs/{log_name}):\n" + "\n".join(tail))


# winemono-support.msi's product (Wine Mono Windows Support 11.3.0) and upgrade codes, as Windows Installer packs them.
def _packed(guid: str) -> str:
    g = guid.strip("{}").replace("-", "")
    return g[:8][::-1] + g[8:12][::-1] + g[12:16][::-1] + "".join(g[i:i + 2][::-1] for i in range(16, 32, 2))


def wine_reg_blocks(text: str) -> dict:
    """Wine's .reg (system.reg): {key: (header stamp, [value lines])}, continuation lines joined."""
    out, key = {}, None
    lines = text.replace("\\\n  ", "").replace("\\\n", "").split("\n")
    for line in lines:
        if line.startswith("["):
            end = line.index("]") if "] " not in line else line.index("] ")
            key = line[1:end]
            out[key] = []
        elif key is not None and line and not line.startswith("#"):
            out[key].append(line)
    return out


def _under(key: str, prefixes) -> bool:
    k = key.lower()
    return any(k == p or k.startswith(p + "\\\\") for p in prefixes)


def _reg_value_to_regedit(line: str) -> str:
    """A Wine system.reg value line as regedit 5 text (str(2) -> hex(2), the rest as they are)."""
    name, sep, data = line.partition("=")
    if not sep:
        raise Error(f"value line without '=': {line!r}")
    if data.startswith("str(2):"):
        s = data[len("str(2):"):]
        if not (s.startswith('"') and s.endswith('"')):
            raise Error(f"str(2) value: {line!r}")
        raw = s[1:-1].replace('\\\\', '\\').replace('\\"', '"')
        if "\\x" in s:
            raise Error(f"escaped character in {line!r}")
        b = (raw + "\0").encode("utf-16-le")
        return f"{name}=hex(2):" + ",".join(f"{x:02x}" for x in b)
    if data.startswith(('"', "dword:", "hex:", "hex(7):", "hex(2):", "hex(b):", "hex(0):")):
        if data.startswith('"') and "\\x" in data:
            raise Error(f"escaped character in {line!r}")
        return line
    raise Error(f"value type not handled: {line!r}")


def dotnet_extract() -> dict:
    """The keys winemono-support.msi adds (only those its Registry table accounts for, in the 64-bit and the
    Wow6432Node view, plus diasymreader's class), the files it puts in C:\\windows\\Microsoft.NET."""
    work = OUT / "dotnet-work"
    exits = dict(line.split() for line in (work / "exit.txt").read_text().splitlines() if len(line.split()) == 2)
    if exits.get("msiexec") != "0":
        raise Error(f"msiexec ended with {exits.get('msiexec')} (dotnet-work/msiexec.txt)")
    base = wine_reg_blocks((work / "base/system.reg").read_text(encoding="latin-1"))
    inst = wine_reg_blocks((work / "installed/system.reg").read_text(encoding="latin-1"))
    rows = [l.split("\t") for l in (work / "msi/Registry.idt").read_text().split("\n")[3:] if l.strip()]
    allowed = set()
    for r in rows:
        if r[1] != "2" or not r[2].lower().startswith("software\\"):
            raise Error(f"Registry row outside HKLM\\Software: {r[:3]}")
        k = r[2]
        allowed.add(k.replace("\\", "\\\\").lower())
        allowed.add(("Software\\Wow6432Node\\" + k[len("Software\\"):]).replace("\\", "\\\\").lower())
    for k in ("Software\\Classes\\CLSID\\{0ae2deb0-f901-478b-bb9f-881ee8066788}",
              "Software\\Classes\\Wow6432Node\\CLSID\\{0ae2deb0-f901-478b-bb9f-881ee8066788}",
              "Software\\Classes\\CorSymWriter_SxS"):
        allowed.add(k.replace("\\", "\\\\").lower())
    prop = dict(l.split("\t", 1) for l in (work / "msi/Property.idt").read_text().split("\n")[3:] if "\t" in l)
    product, upgrade = prop.get("ProductCode", "").strip(), prop.get("UpgradeCode", "").strip()
    pp, pu = _packed(product), _packed(upgrade) if upgrade else "-"
    installer = [k.replace("\\", "\\\\").lower() for k in (
        f"Software\\Classes\\Installer\\Products\\{pp}", f"Software\\Classes\\Installer\\Features\\{pp}",
        f"Software\\Classes\\Installer\\UpgradeCodes\\{pu}",
        f"Software\\Microsoft\\Windows\\CurrentVersion\\Installer\\UpgradeCodes\\{pu}",
        "Software\\Microsoft\\Windows\\CurrentVersion\\Installer\\UserData\\S-1-5-18\\Components",
        f"Software\\Microsoft\\Windows\\CurrentVersion\\Installer\\UserData\\S-1-5-18\\Products\\{pp}",
        f"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\{product}",
        f"Software\\Wow6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\{product}",
        "Software\\Microsoft\\Windows\\CurrentVersion\\Installer\\Folders",
        "Software\\Wow6432Node\\Microsoft\\Windows\\CurrentVersion\\RunServices",
        "Software\\Microsoft\\Windows\\CurrentVersion\\RunServices")]
    added, skipped, unexpected, changed = {}, [], [], []
    for key, vals in inst.items():
        if key in base:
            if sorted(vals) != sorted(base[key]):
                changed.append({"key": key, "lines": sorted(set(vals) ^ set(base[key]))})
            continue
        if _under(key, installer):
            skipped.append(key)
        elif _under(key, allowed):
            added[key] = vals
        else:
            unexpected.append(key)
    # Every Registry row written in at least one view.
    missing = []
    for r in rows:
        views = [r[2].replace("\\", "\\\\").lower(),
                 ("Software\\Wow6432Node\\" + r[2][len("Software\\"):]).replace("\\", "\\\\").lower()]
        if not any(_under(k, views) or k.lower() in views for k in added):
            missing.append(r[0])
    roots = {}
    for view, key in (("64-bit", "Software\\\\Microsoft\\\\.NETFramework"), ("32-bit", "Software\\\\Wow6432Node\\\\Microsoft\\\\.NETFramework")):
        roots[view] = next((l.split("=", 1)[1] for l in added.get(key, []) if l.startswith('"InstallRoot"=')), None)
    text = "\n".join("\n".join(v) for v in added.values())
    for bad in ("/home/", "/tmp/", "/opt/", "prospero", "\\\\tmp\\\\", "\\\\opt\\\\"):
        if bad.lower() in text.lower():
            raise Error(f"a host path ({bad}) in the new keys")
    order = lambda k: [p.lower() for p in k.split("\\\\")]
    keys = sorted(added, key=order)
    frag = []
    for k in keys:
        frag += [f"[{k}] 0", "#time=0", *added[k], ""]
    (OUT / "system.reg.fragment").write_text("\n".join(frag), encoding="latin-1")
    reg = ["Windows Registry Editor Version 5.00", ""]
    for k in keys:
        reg.append("[HKEY_LOCAL_MACHINE\\" + k.replace("\\\\", "\\") + "]")
        reg += [_reg_value_to_regedit(v) for v in added[k]]
        reg.append("")
    (OUT / "dotnet-ndp.reg").write_bytes(b"\xff\xfe" + "\r\n".join(reg + [""]).encode("utf-16-le"))
    # C:\windows\Microsoft.NET: the MSI's files (by its MD5 table) and Wine's fake DLLs (dotnetfakedlls.inf).
    net_src, net_dst = work / "installed/Microsoft.NET", OUT / "template/drive_c/windows/Microsoft.NET"
    files_idt = {l.split("\t")[0]: l.split("\t") for l in (work / "msi/File.idt").read_text().split("\n")[3:] if l.strip()}
    md5s = set()
    import struct
    for l in (work / "msi/MsiFileHash.idt").read_text().split("\n")[3:]:
        c = l.split("\t")
        if len(c) >= 6:
            md5s.add(struct.pack("<4i", *map(int, c[2:6])).hex())
    shutil.rmtree(net_dst, ignore_errors=True)
    net = {}
    if net_src.is_dir():
        for path in sorted(net_src.rglob("*")):
            if path.is_symlink():
                raise Error(f"link in Microsoft.NET: {path}")
            if not path.is_file():
                continue
            rel = path.relative_to(net_src).as_posix()
            data = path.read_bytes()
            kind = ("msi" if hashlib.md5(data).hexdigest() in md5s else
                    "wine-fake-dll" if b"Wine builtin DLL" in data[:0x100] or b"Wine placeholder DLL" in data[:0x100] else "other")
            out = net_dst / rel
            out.parent.mkdir(parents=True, exist_ok=True)
            out.write_bytes(data)
            net[rel] = {"sha256": hashlib.sha256(data).hexdigest(), "size": len(data), "kind": kind}
    result = {"runtime_version": RUNTIME_VERSION, "deployed": False, "wine_mono": MONO_VERSION,
              "msi": (work / "msi.sha256").read_text().split()[0], "product_code": product, "upgrade_code": upgrade,
              "registry_rows": len(rows), "keys": len(keys), "rows_not_written": missing,
              "install_root": roots, "skipped_installer_keys": sorted(skipped), "unexpected_keys": sorted(unexpected),
              "changed_existing_keys": changed, "microsoft_net_files": len(net),
              "microsoft_net_kinds": {k: sum(1 for v in net.values() if v["kind"] == k) for k in ("msi", "wine-fake-dll", "other")},
              "files": {"dotnet-ndp.reg": sha256(OUT / "dotnet-ndp.reg"), "system.reg.fragment": sha256(OUT / "system.reg.fragment")},
              "microsoft_net": net,
              "approach": "Playden tools/kit-h/update_r6.py (GPL-3.0, idea only): msiexec /i winemono-support.msi /qn in a "
                          "template copy with the template's host Wine; only keys the MSI's Registry table (or diasymreader) "
                          "accounts for are kept; Windows Installer's own product records are left out"}
    write_json(OUT / "dotnet-reg.json", result)
    return {k: v for k, v in result.items() if k not in ("microsoft_net", "skipped_installer_keys")}


def cmd_dotnet_reg(_args) -> None:
    if not (OUT / "mono" / f"wine-mono-{MONO_VERSION}/support/winemono-support.msi").is_file():
        raise Error("run mono-trim first")
    run_host("dotnet-reg.sh", DOTNET_REG_SH, "dotnet-reg.log")
    print(json.dumps(dotnet_extract(), indent=1))


def cmd_host_test(_args) -> None:
    if not (OUT / "dotnet-ndp.reg").is_file():
        raise Error("run dotnet-reg first")
    run_host("mono-test.sh", MONO_TEST_SH, "mono-test.log")
    print((OUT / "host-test/summary.json").read_text())


def cmd_manifest(_args) -> None:
    skip = ("build/", "downloads/", "logs/", "host-test/", "dotnet-work/")
    files = {}
    for p in sorted(OUT.rglob("*")):
        rel = p.relative_to(OUT).as_posix()
        if p.is_file() and not rel.startswith(skip) and rel != "manifest.json" and not rel.startswith("mono/"):
            files[rel] = {"sha256": sha256(p), "size": p.stat().st_size}
    write_json(OUT / "manifest.json", {"runtime_version": RUNTIME_VERSION, "deployed_version": DEPLOYED_VERSION,
                                       "deployed": False, "files": files,
                                       "mono_files": "mono-trim.json (per-file SHA-256)"})
    print(f"{len(files)} files")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("vkd3d-fetch")
    p = sub.add_parser("vkd3d-build")
    p.add_argument("--source", default=str(OUT / "build/vkd3d-proton-src"))
    p.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    p = sub.add_parser("dxvk-build")
    p.add_argument("--source", default=str(OUT / "build/dxvk-src"))
    p.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    p = sub.add_parser("dxvk3-build")
    p.add_argument("--source", default=str(OUT / "build/dxvk3-src"))
    p.add_argument("--jobs", type=int, default=3)
    for name in ("mono-trim", "dotnet-reg", "host-test", "manifest"):
        sub.add_parser(name)
    args = parser.parse_args()
    try:
        {"vkd3d-fetch": cmd_vkd3d_fetch, "vkd3d-build": cmd_vkd3d_build, "dxvk-build": cmd_dxvk_build, "dxvk3-build": cmd_dxvk3_build, "mono-trim": cmd_mono_trim,
         "dotnet-reg": cmd_dotnet_reg, "host-test": cmd_host_test, "manifest": cmd_manifest}[args.command](args)
    except Error as e:
        print(f"runtime04_pe: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
