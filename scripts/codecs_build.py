#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Video codecs for the prospero-win runtime (docs/research/VIDEO_CODECS.md):
host-only build of what a 0.2.0-ps5steam.4 runtime would add. Nothing here
touches the deployed runtime, the console or src/; everything lands under
.toolchain/codecs/ (logs under logs/codecs/).

Commands:
  fetch      download the pinned inputs into .toolchain/codecs/downloads
             (SHA-256 checked; FFmpeg's release is also signed, see THIRD_PARTY.md)
  ffmpeg     Docker (Dockerfile.wineps5, native arch): FFmpeg LGPL-only static
             archives for the PS5 with the payload SDK -> ffmpeg-ps5/root
  winedmo    Docker: Wine's winedmo Unix side configured with that FFmpeg in a
             private build tree, linked as winedmo.prx -> winedmo-ps5/
             (needs the finished patched build of runtime_build.py wine-ps5,
             whose volumes it mounts read-only)
  winegstreamer-pe
             Docker: winegstreamer.dll (PE, i386 and x86_64) forced on in its own
             build tree -> winegstreamer-pe/ (build output only: no Unix side yet)
  registry   the prefix template's DisableGstByteStreamHandler value as a .reg
             file and a JSON description -> template-0.2.0-ps5steam.4/
  host-test  Docker (linux/amd64, scripts/codecs/Dockerfile.mfhost): mftest.exe
             (MinGW, scripts/codecs/mftest.c), the test media (H.264/AAC .mp4,
             VP8/Vorbis .webm), FFmpeg + winedmo.so for Linux, then mftest.exe and
             Wine Mono under the template's host Wine in copies of the template
             prefix -> mftest/, host-test/ (needs runtime_build.py template's volume)
  stage      the .4 preparation folder: winedmo.prx, Wine Mono (shared folder in
             Wine's data directory), licences, the registry value, stage.json
             -> stage-0.2.0-ps5steam.4/ (build output only: never deployed)
  status     what is built (JSON)

Runtime .4 video, PC5's Media Foundation port (.local/runtime04/video/INTEGRATION.md):
  media-reg --pc5 FILE
             PC5 v1.8.7's pc5/prefix-media.reg without its non-media sections
             -> .local/runtime04/video/prefix-media.{reg,json}
  media      Docker (Dockerfile.media, native arch, own volume ps5steam-codecs-media):
             the fork tree with 0006-0008 (.local/runtime04/video/patches) built by its own
             build_wine_ps5.sh --ffmpeg-source (FFmpeg 8.1.3, LGPL) -> media-ps5/
             (winedmo.prx, winegstreamer.prx, the report's checks, winegstreamer.dll PE)
  media-host-test
             Docker (linux/amd64, the host-test image): the same winegstreamer Unix code
             and winedmo on FFmpeg 8.1.3 for Linux under the template's host Wine, with
             prefix-media.reg, mftest.exe in several configurations -> media-host/
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SCRIPTS = ROOT / "scripts/codecs"
DOCKER_DIR = ROOT / "docker/runtime"
OUT = ROOT / ".toolchain/codecs"
DOWNLOADS = OUT / "downloads"
LOGS = ROOT / "logs/codecs"
PW_LOCK = ROOT / "third_party/prospero-win/UPSTREAM.json"
WINEPS5_IMAGE = "ps5steam-runtime-wineps5:1"
WINEPS5_DEPS_VOLUME, WINEPS5_PATCHED_VOLUME = "ps5steam-runtime-wineps5-deps", "ps5steam-runtime-wineps5-patched"
CODECS_VOLUME = "ps5steam-codecs-work"
RUNTIME_VERSION = "0.2.0-ps5steam.4"           # prepared only; the console keeps .3
DEPLOYED_VERSION = "0.2.0-ps5steam.3"

# Pinned inputs: name -> (file, url, sha256, licence).
FFMPEG = {"version": "8.1.1", "file": "ffmpeg-8.1.1.tar.xz",
          "url": "https://ffmpeg.org/releases/ffmpeg-8.1.1.tar.xz",
          "sha256": "b6863adde98898f42602017462871b5f6333e65aec803fdd7a6308639c52edf3",
          "signature": "ffmpeg-8.1.1.tar.xz.asc", "signing_key": "FCF986EA15E6E293A5644F10B4322F04D67658D8",
          "license": "LGPL-2.1-or-later (configured without --enable-gpl and --enable-nonfree)"}
# Wine Mono for Wine 11.17 (dlls/mscoree/mscoree_private.h WINE_MONO_VERSION and
# dlls/appwiz.cpl/addons.c MONO_SHA of Wine 490f6d5): docs/research/WINE_MONO.md.
# The tarball is what the runtime ships (a shared folder in Wine's data directory);
# the msi is pinned by Wine itself and kept for comparison only.
WINE_MONO = {"version": "11.3.0", "file": "wine-mono-11.3.0-x86.tar.xz",
             "url": "https://dl.winehq.org/wine/wine-mono/11.3.0/wine-mono-11.3.0-x86.tar.xz",
             "sha256": "54a1b0111c3fe4b785eae688af94d27e64995707ad648b6fee8000381b80d298",
             "msi": "wine-mono-11.3.0-x86.msi",
             "msi_url": "https://dl.winehq.org/wine/wine-mono/11.3.0/wine-mono-11.3.0-x86.msi",
             "msi_sha256": "df2dfc1665c2511882e7cabd56eafd0c0a3d94e5a7e86f969277f6c189d418d3",
             "copying": "wine-mono-11.3.0-COPYING",
             "copying_url": "https://gitlab.winehq.org/mono/wine-mono/-/raw/wine-mono-11.3.0/COPYING",
             "copying_sha256": "0265443ffc97c9450dbcf402c2430bf9fe87d7a6c92d5d7684fcecfe749bf75d",
             "license": "several (wine-mono COPYING): Mono MIT/LGPL (SharpZipLib GPL with exception), "
                        "FNA MS-PL/MIT, FAudio/FNA3D/SDL zlib, winforms/WPF/monoDX MIT, the rest MIT"}

# The registry value mfsrcsnk reads (dlls/mfsrcsnk/media_source.c, Wine 490f6d5):
# without it the MP4 source asks for winegstreamer, which the runtime does not have.
GST_KEY = r"HKEY_CURRENT_USER\Software\Wine\MediaFoundation"
GST_VALUE = "DisableGstByteStreamHandler"


class BuildError(Exception):
    pass


def say(message: str) -> None:
    print(f"codecs_build: {message}", flush=True)


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def fetch_one(name: str, url: str, sha256: str, directory: Path = DOWNLOADS, opener=urllib.request.urlopen) -> Path:
    """Download once; a file already there is checked, a mismatch is never kept."""
    directory.mkdir(parents=True, exist_ok=True)
    path = directory / name
    if path.is_file() and (not sha256 or sha256_file(path) == sha256):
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
        part.unlink(missing_ok=True)
        raise
    if sha256 and digest.hexdigest() != sha256:
        part.unlink()
        raise BuildError(f"{name}: SHA-256 {digest.hexdigest()} is not the pinned {sha256}")
    os.replace(part, path)
    return path


def pinned() -> list[tuple[str, str, str]]:
    """(file, url, sha256) of every input; the signature is checked with gpg, not pinned."""
    return [(FFMPEG["file"], FFMPEG["url"], FFMPEG["sha256"]), (FFMPEG["signature"], FFMPEG["url"] + ".asc", ""),
            (WINE_MONO["file"], WINE_MONO["url"], WINE_MONO["sha256"]),
            (WINE_MONO["msi"], WINE_MONO["msi_url"], WINE_MONO["msi_sha256"]),
            (WINE_MONO["copying"], WINE_MONO["copying_url"], WINE_MONO["copying_sha256"])]


def fetch_cmd(_args) -> int:
    for name, url, digest in pinned():
        fetch_one(name, url, digest)
    say(f"{len(pinned())} pinned downloads in {DOWNLOADS}")
    return 0


# ---- Docker ---------------------------------------------------------------------

def docker(*args: str, **kwargs) -> subprocess.CompletedProcess:
    if not shutil.which("docker"):
        raise BuildError("docker is not installed")
    return subprocess.run(["docker", *args], **kwargs)


def native_platform() -> str:
    import platform
    return "linux/arm64" if platform.machine() in ("arm64", "aarch64") else "linux/amd64"


def upstream_root() -> str:
    return json.loads(PW_LOCK.read_text())["wine_ps5"]["upstream_root"].rstrip("/")


def container_command(stage: str, jobs: int) -> list[str]:
    """docker run arguments for one stage of scripts/codecs/build-codecs-ps5.sh."""
    root = upstream_root()
    parent = root.rsplit("/", 1)[0]
    env = {"UPSTREAM_ROOT": root, "FFMPEG_TARBALL": FFMPEG["file"], "FFMPEG_SHA256": FFMPEG["sha256"],
           "FFMPEG_VERSION": FFMPEG["version"], "JOBS": str(jobs)}
    return ["run", "--rm", "--platform", native_platform(),
            # The runtime's build trees: read-only, never changed by this build.
            "-v", f"{WINEPS5_PATCHED_VOLUME}:{parent}:ro", "-v", f"{WINEPS5_DEPS_VOLUME}:/work:ro",
            "-v", f"{CODECS_VOLUME}:/cw", "-v", f"{SCRIPTS}:/scripts:ro", "-v", f"{DOWNLOADS}:/downloads:ro",
            "-v", f"{OUT}:/out", *[p for k, v in env.items() for p in ("-e", f"{k}={v}")],
            WINEPS5_IMAGE, "bash", "-c", 'cp /scripts/build-codecs-ps5.sh /tmp/build.sh && exec bash /tmp/build.sh "$0"',
            stage]


def run_stage(stage: str, jobs: int) -> None:
    fetch_one(FFMPEG["file"], FFMPEG["url"], FFMPEG["sha256"])
    if docker("image", "inspect", WINEPS5_IMAGE, capture_output=True).returncode:
        raise BuildError(f"no {WINEPS5_IMAGE}: run scripts/runtime_build.py wine-ps5 first")
    LOGS.mkdir(parents=True, exist_ok=True)
    with (LOGS / f"{stage}.log").open("w") as log:
        result = docker(*container_command(stage, jobs), stdout=log, stderr=subprocess.STDOUT)
    if result.returncode:
        tail = (LOGS / f"{stage}.log").read_text(errors="replace").splitlines()[-15:]
        raise BuildError(f"{stage} failed (logs/codecs/{stage}.log):\n" + "\n".join(tail))


def ffmpeg_cmd(args) -> int:
    run_stage("ffmpeg", args.jobs)
    root = OUT / "ffmpeg-ps5/root"
    say(f"FFmpeg {FFMPEG['version']}: " + ", ".join(f"{p.name} {p.stat().st_size}" for p in sorted((root / "lib").glob("*.a"))))
    return 0


def winedmo_cmd(args) -> int:
    run_stage("winedmo", args.jobs)
    report = json.loads((OUT / "winedmo-ps5/report.json").read_text())
    say(f"winedmo.prx {report.get('sha256', '-')[:12]} {report.get('bytes', '-')} bytes, unresolved "
        f"{','.join(report.get('unresolved', [])) or 'none'}")
    return 0 if report.get("ok") else 1


def winegstreamer_pe_cmd(args) -> int:
    run_stage("winegstreamer-pe", args.jobs)
    for line in (OUT / "winegstreamer-pe/SHA256SUMS").read_text().splitlines():
        say(f"winegstreamer.dll {line} (PE only: no wg_transform Unix side yet)")
    return 0


# ---- registry ---------------------------------------------------------------------

def registry_text() -> str:
    """A regedit 5 file setting DisableGstByteStreamHandler=1 (what make_template.py
    would apply with `wine reg import` or write into user.reg)."""
    return ("Windows Registry Editor Version 5.00\r\n\r\n"
            f"[{GST_KEY}]\r\n"
            f"\"{GST_VALUE}\"=dword:00000001\r\n")


def user_reg_fragment(stamp: int = 0) -> str:
    """The same value as a Wine user.reg section (HKCU is the file's root)."""
    key = GST_KEY.split("\\", 1)[1].replace("\\", "\\\\")
    return f"[{key}] {stamp}\n#time=0\n\"{GST_VALUE}\"=dword:00000001\n"


# Fallback only (docs/research/WINE_MONO.md section 4): mscoree finds Wine Mono in
# Wine's data directory through WINEDATADIR; this value names the same folder for a
# console where that lookup fails (the title's runtime is /app0, native/wine64_main.c).
MONO_RUNTIME_PATH = r"Z:\app0\win\wine\share\wine\mono\wine-mono-" + WINE_MONO["version"]


def mono_registry_text() -> str:
    return ("Windows Registry Editor Version 5.00\r\n\r\n[HKEY_CURRENT_USER\\Software\\Wine\\Mono]\r\n"
            f"\"RuntimePath\"=\"{MONO_RUNTIME_PATH.replace(chr(92), chr(92) * 2)}\"\r\n")


def registry_cmd(_args) -> int:
    out = OUT / f"template-{RUNTIME_VERSION}"
    out.mkdir(parents=True, exist_ok=True)
    (out / "mono-runtimepath.reg").write_bytes(b"\xff\xfe" + mono_registry_text().encode("utf-16-le"))
    (out / "disable-gst-byte-stream-handler.reg").write_bytes(b"\xff\xfe" + registry_text().encode("utf-16-le"))
    (out / "user.reg.fragment").write_text(user_reg_fragment())
    (out / "registry.json").write_text(json.dumps({
        "runtime_version": RUNTIME_VERSION, "deployed_version": DEPLOYED_VERSION,
        "key": GST_KEY, "value": GST_VALUE, "type": "REG_DWORD", "data": 1,
        "why": "dlls/mfsrcsnk/media_source.c (Wine 490f6d5): without it the MP4 byte stream handler "
               "asks for winegstreamer, which the runtime does not ship; with it winedmo (FFmpeg) demuxes",
        "files": {"disable-gst-byte-stream-handler.reg": "regedit 5 (UTF-16LE with BOM), for wine reg import",
                  "user.reg.fragment": "Wine user.reg section, for the template's user.reg",
                  "mono-runtimepath.reg": "fallback only, not applied: Wine Mono's folder for mscoree when "
                                          "WINEDATADIR does not resolve on the console (docs/research/WINE_MONO.md)"},
        "deployed": False}, indent=2) + "\n")
    say(f"registry value prepared in {out}")
    return 0


# ---- host test ---------------------------------------------------------------------

HOST_IMAGE, RUNTIME_WORK_VOLUME = "ps5steam-codecs-mfhost:1", "ps5steam-runtime-work"


def host_test_cmd(args) -> int:
    """mftest.exe and Wine Mono under the template's host Wine (scripts/codecs/host-test.sh)."""
    for name, url, digest in pinned():
        fetch_one(name, url, digest)
    registry_cmd(args)
    if docker("image", "inspect", "ps5steam-runtime-wine:1", capture_output=True).returncode:
        raise BuildError("no ps5steam-runtime-wine:1: run scripts/runtime_build.py template first")
    LOGS.mkdir(parents=True, exist_ok=True)
    with (LOGS / "host-test-image.log").open("w") as log:
        if docker("build", "--platform", "linux/amd64", "-f", str(SCRIPTS / "Dockerfile.mfhost"), "-t", HOST_IMAGE,
                  str(SCRIPTS), stdout=log, stderr=subprocess.STDOUT).returncode:
            raise BuildError("host test image (logs/codecs/host-test-image.log)")
    env = {"FFMPEG_TARBALL": FFMPEG["file"], "FFMPEG_SHA256": FFMPEG["sha256"], "MONO_TARBALL": WINE_MONO["file"],
           "MONO_SHA256": WINE_MONO["sha256"], "MONO_VERSION": WINE_MONO["version"], "JOBS": str(args.jobs)}
    with (LOGS / "host-test.log").open("w") as log:
        result = docker("run", "--rm", "--platform", "linux/amd64", "-v", f"{RUNTIME_WORK_VOLUME}:/work:ro",
                        "-v", f"{SCRIPTS}:/scripts:ro", "-v", f"{DOWNLOADS}:/downloads:ro", "-v", f"{OUT}:/out",
                        *[p for k, v in env.items() for p in ("-e", f"{k}={v}")], HOST_IMAGE,
                        "bash", "-c", 'cp /scripts/host-test.sh /tmp/t.sh && exec bash /tmp/t.sh',
                        stdout=log, stderr=subprocess.STDOUT)
    if result.returncode:
        tail = (LOGS / "host-test.log").read_text(errors="replace").splitlines()[-15:]
        raise BuildError("host test failed (logs/codecs/host-test.log):\n" + "\n".join(tail))
    summary = json.loads((OUT / "host-test/summary.json").read_text())
    for name, entry in summary.items():
        say(f"{name}: {json.dumps(entry, sort_keys=True)[:200]}")
    return 0


# ---- runtime .4 video: PC5's Media Foundation port (.local/runtime04/video) ------------
# PC5 v1.8.7 (bornaradusin/PC5 cca88973) patches/prospero-win 0009, 0011 and 0037, carried
# as the fork's 0006-0008 (.local/runtime04/video/patches, INTEGRATION.md): winegstreamer's
# Unix side on FFmpeg (Wine patches 0490 + 0491), winedmo.prx and winegstreamer.prx linked
# with FFmpeg 8.1.3 by the tree's own tools/build_ffmpeg_ps5.sh (it pins the git commit; the
# signed release tarball is kept to compare). LGPL-2.1-or-later only (the script checks).
FFMPEG_PC5 = {"version": "8.1.3", "repository": "https://github.com/FFmpeg/FFmpeg.git",
              "commit": "1041abdc962f4cc4f394aa8de9dc5236c0c3b9e7", "tag": "n8.1.3",
              "file": "ffmpeg-8.1.3.tar.xz", "url": "https://ffmpeg.org/releases/ffmpeg-8.1.3.tar.xz",
              "sha256": "7138d28c96d9d3e3af4ee3d8cad72741f8ffb40da90c1112235dea3ecd3178a3",
              "signature": "ffmpeg-8.1.3.tar.xz.asc", "signing_key": FFMPEG["signing_key"],
              "license": FFMPEG["license"]}
PC5_COMMIT = "cca889738e922229d73cd314888c9ce88faef801"
VIDEO = ROOT / ".local/runtime04/video"
VIDEO_PATCHES = VIDEO / "patches"
# Each carried patch: (our file, PC5's file, PC5's SHA-256, what changed when rebasing).
VIDEO_SERIES = [
    ("0006-PC5-games-videos-and-sound-on-FFmpeg-patch-0490.patch",
     "0009-PC5-games-videos-and-sound-on-FFmpeg-patch-0490.patch",
     "8fc0cdbfa8a44e432fda2691af7b8852a1a132d3d43c7f85a502d3c6ab8be2c5",
     "context only: PUBLICATION_ALLOWLIST.txt and docs/WINE_PS5_BUILD.md rows after 0474-0476"),
    ("0007-PC5-the-app-carries-winegstreamer.dll-with-the-FFmpe.patch",
     "0011-PC5-the-app-carries-winegstreamer.dll-with-the-FFmpe.patch",
     "86dbed4611582e11effb985a19a5f5df41f0ebdfdff4cd721ea40d7281678039", "none (hunk offset -10)"),
    ("0008-PC5-the-media-parser-s-read-requests-are-answered-on.patch",
     "0037-PC5-the-media-parser-s-read-requests-are-answered-on.patch",
     "b3a975bf2cdc5a1e3cc6478ba6d07949bb54b5018c9c0196cfd17d145590cd13",
     "context only: PUBLICATION_ALLOWLIST.txt and docs/WINE_PS5_BUILD.md"),
]
# The Wine patches 0006/0008 add, byte for byte PC5's (wine/patches in their tree).
VIDEO_WINE_PATCHES = {
    "0490-winegstreamer-the-unix-side-on-ffmpeg.patch": "b1de74ef0eedee11c8d72b7fe46181d870c76b0ee9481d2bb4aebc3630262d0e",
    "0491-winegstreamer-give-each-read-request-to-the-read-thread-once.patch":
        "8d47b5e3cfd7452abbdc37af5f3921e06e12f4322c9d5dc0ff3d3f69de3f7c06"}
# PC5 v1.8.7's pc5/prefix-media.reg (PPSA11018.zip, made by tools/make-prefix.py
# media_fragment: what regsvr32 winegstreamer.dll, 64- and 32-bit, adds to system.reg).
PC5_MEDIA_REG_SHA256 = "a8657e20511761d5eec2908531ee9d36109c7989700092f7cb94a0e4f55f09af"
MEDIA_IMAGE, MEDIA_VOLUME = "ps5steam-codecs-media:1", "ps5steam-codecs-media"
RUNTIME_DOWNLOADS = ROOT / ".toolchain/runtime/downloads"
DEPLOYED_SERIES_PRX = ROOT / ".toolchain/runtime/wine-ps5/patched/prx"
UPSTREAM_PATCHES = ROOT / "third_party/prospero-win/upstream-patches"
FORK_PATCHES = ROOT / "third_party/prospero-win/patches"


def registry_sections(text: str) -> list[tuple[str, list[str]]]:
    """A Wine registry file's sections in order: (key line without its stamp, lines)."""
    sections: list[tuple[str, list[str]]] = []
    for line in text.splitlines():
        if line.startswith("[") and "]" in line:
            sections.append((line[:line.rindex("]") + 1], [line]))
        elif sections and line:
            sections[-1][1].append(line)
    return sections


def media_reg(pc5_text: str) -> str:
    """PC5's prefix-media.reg without what is not winegstreamer's registration: PC5 takes
    every system.reg section that differs between its template and a copy with
    winegstreamer.dll unregistered, so device enumeration that changed between the two
    Wine runs (System\\ControlSet001\\Enum\\HID|WINEBUS\\VID_845E) came along. Only
    Software\\Classes stays; the text of each kept section is PC5's, in PC5's order."""
    kept = [lines for key, lines in registry_sections(pc5_text) if key.startswith("[Software\\\\Classes\\\\")]
    if not any("winegstreamer.dll" in line for lines in kept for line in lines):
        raise BuildError("prefix-media.reg: no winegstreamer.dll registration")
    return "".join("\n" + "\n".join(lines) + "\n" for lines in kept)


def media_reg_summary(text: str) -> dict:
    """Counts of a prefix-media.reg: sections, InprocServer32 entries per view, the CLSIDs."""
    keys = [key for key, _ in registry_sections(text)]
    servers = [k for k in keys if k.endswith("\\\\InprocServer32]")]
    clsid = lambda k: k.split("\\\\CLSID\\\\", 1)[1].split("\\\\", 1)[0]  # noqa: E731
    return {"sections": len(keys), "inproc_servers": len(servers),
            "inproc_64": len([k for k in servers if "Wow6432Node" not in k]),
            "inproc_32": len([k for k in servers if "Wow6432Node" in k]),
            "clsids": sorted({clsid(k) for k in servers}),
            "winegstreamer_paths": sorted({line.split("=", 1)[1] for _, lines in registry_sections(text)
                                           for line in lines if line.startswith("@=") and "winegstreamer" in line})}


def media_reg_cmd(args) -> int:
    source = Path(args.pc5)
    if sha256_file(source) != PC5_MEDIA_REG_SHA256:
        raise BuildError(f"{source} is not PC5 v1.8.7's prefix-media.reg ({PC5_MEDIA_REG_SHA256[:12]}…)")
    text = media_reg(source.read_text(encoding="latin-1"))
    VIDEO.mkdir(parents=True, exist_ok=True)
    (VIDEO / "prefix-media.reg").write_bytes(text.encode("latin-1"))
    summary = media_reg_summary(text)
    summary.update({"source": f"bornaradusin/PC5 v1.8.7 ({PC5_COMMIT}) PPSA11018.zip pc5/prefix-media.reg",
                    "source_sha256": PC5_MEDIA_REG_SHA256, "sha256": sha256_file(VIDEO / "prefix-media.reg"),
                    "dropped": "System\\ControlSet001\\Enum\\{HID,WINEBUS}\\VID_845E sections (not media)",
                    "license": "LGPL-2.1-or-later (Wine's registration data, PC5's tooling)",
                    "format": "Wine system.reg sections (keys relative to HKLM), appended to system.reg "
                              "before the prefix's wineserver starts; not a regedit file"})
    (VIDEO / "prefix-media.json").write_text(json.dumps(summary, indent=2) + "\n")
    say(f"prefix-media.reg: {summary['sections']} sections, {summary['inproc_servers']} InprocServer32 "
        f"({summary['inproc_64']} + {summary['inproc_32']} Wow6432Node), {len(summary['clsids'])} CLSIDs")
    return 0


def media_env(pw: dict, jobs: int) -> dict:
    build, wine = pw["build"], pw["wine_ps5"]
    return {"UPSTREAM_ROOT": wine["upstream_root"], "PW_REPOSITORY": pw["repository"] + ".git",
            "PW_COMMIT": pw["revision"], "WINE_COMMIT": build["wine"]["revision"],
            "SDK_ZIP": build["payload_sdk"]["file"], "SDK_SHA256": build["payload_sdk"]["sha256"],
            "FREETYPE_TARBALL": wine["freetype"]["file"], "FREETYPE_SHA256": wine["freetype"]["sha256"],
            "FFMPEG_REPOSITORY": FFMPEG_PC5["repository"], "FFMPEG_COMMIT": FFMPEG_PC5["commit"],
            "FFMPEG_TARBALL": FFMPEG_PC5["file"], "FFMPEG_TARBALL_SHA256": FFMPEG_PC5["sha256"], "JOBS": str(jobs)}


def media_command(pw: dict, jobs: int) -> list[str]:
    """docker run arguments of scripts/codecs/build-media-ps5.sh: its own volume at
    UPSTREAM_ROOT's parent; runtime_build.py's shared inputs and patches read-only."""
    parent = media_env(pw, jobs)["UPSTREAM_ROOT"].rstrip("/").rsplit("/", 1)[0]
    mounts = [(f"{MEDIA_VOLUME}", parent, ""), (WINEPS5_DEPS_VOLUME, "/work", ":ro"),
              (str(RUNTIME_DOWNLOADS), "/downloads", ":ro"), (str(DOWNLOADS), "/codecs-downloads", ":ro"),
              (str(UPSTREAM_PATCHES), "/upstream-patches", ":ro"), (str(FORK_PATCHES), "/patches", ":ro"),
              (str(VIDEO_PATCHES), "/video-patches", ":ro"), (str(SCRIPTS), "/scripts", ":ro"),
              (str(DEPLOYED_SERIES_PRX), "/ref", ":ro"), (str(OUT), "/out", "")]
    return ["run", "--rm", "--platform", native_platform(),
            *[p for source, target, mode in mounts for p in ("-v", f"{source}:{target}{mode}")],
            *[p for k, v in media_env(pw, jobs).items() for p in ("-e", f"{k}={v}")],
            MEDIA_IMAGE, "bash", "-c", 'cp /scripts/build-media-ps5.sh /tmp/build.sh && exec bash /tmp/build.sh']


def check_video_patches() -> None:
    files = sorted(p.name for p in VIDEO_PATCHES.glob("*.patch"))
    if files != [ours for ours, *_ in VIDEO_SERIES]:
        raise BuildError(f"{VIDEO_PATCHES}: expected {[s[0] for s in VIDEO_SERIES]}, found {files}")


def media_cmd(args) -> int:
    check_video_patches()
    fetch_one(FFMPEG_PC5["file"], FFMPEG_PC5["url"], FFMPEG_PC5["sha256"])
    if docker("image", "inspect", WINEPS5_IMAGE, capture_output=True).returncode:
        raise BuildError(f"no {WINEPS5_IMAGE}: run scripts/runtime_build.py wine-ps5 first")
    LOGS.mkdir(parents=True, exist_ok=True)
    with (LOGS / "media-image.log").open("w") as log:
        if docker("build", "--platform", native_platform(), "-f", str(SCRIPTS / "Dockerfile.media"), "-t", MEDIA_IMAGE,
                  str(SCRIPTS), stdout=log, stderr=subprocess.STDOUT).returncode:
            raise BuildError("media image (logs/codecs/media-image.log)")
    pw = json.loads(PW_LOCK.read_text())
    with (LOGS / "media.log").open("w") as log:
        result = docker(*media_command(pw, args.jobs), stdout=log, stderr=subprocess.STDOUT)
    if result.returncode:
        tail = (LOGS / "media.log").read_text(errors="replace").splitlines()[-15:]
        raise BuildError("media failed (logs/codecs/media.log):\n" + "\n".join(tail))
    checks = json.loads((OUT / "media-ps5/checks.json").read_text())
    for line in (OUT / "media-ps5/SHA256SUMS").read_text().splitlines():
        if "winedmo" in line or "winegstreamer" in line:
            say(line)
    say(f"checks ok={checks['ok']} {'; '.join(checks['problems'])}")
    return 0 if checks["ok"] else 1


def media_host_test_cmd(args) -> int:
    """mftest.exe with winegstreamer (0490 + 0491) and winedmo on FFmpeg 8.1.3 for Linux under
    the template's host Wine, in copies of the template prefix (scripts/codecs/media-host-test.sh)."""
    if not (OUT / "media-ps5/winegstreamer-src/ffmpeg_main.c").is_file():
        raise BuildError("no patched winegstreamer sources: run codecs_build.py media first")
    if not (VIDEO / "prefix-media.reg").is_file():
        raise BuildError("no .local/runtime04/video/prefix-media.reg: run codecs_build.py media-reg first")
    if docker("image", "inspect", HOST_IMAGE, capture_output=True).returncode:
        raise BuildError(f"no {HOST_IMAGE}: run codecs_build.py host-test once first")
    registry_cmd(args)
    pw = json.loads(PW_LOCK.read_text())
    root = pw["wine_ps5"]["upstream_root"].rstrip("/")
    ffsrc = "/mw/" + root.rsplit("/", 1)[1] + "/.deps/ffmpeg/source"     # the volume is root's parent
    env = {"FFSRC": ffsrc, "FFMPEG_COMMIT": FFMPEG_PC5["commit"], "JOBS": str(args.jobs)}
    LOGS.mkdir(parents=True, exist_ok=True)
    with (LOGS / "media-host-test.log").open("w") as log:
        result = docker("run", "--rm", "--platform", "linux/amd64", "-v", f"{RUNTIME_WORK_VOLUME}:/work:ro",
                        "-v", f"{MEDIA_VOLUME}:/mw:ro", "-v", f"{SCRIPTS}:/scripts:ro", "-v", f"{VIDEO}:/video:ro",
                        "-v", f"{OUT}:/out", *[p for k, v in env.items() for p in ("-e", f"{k}={v}")], HOST_IMAGE,
                        "bash", "-c", 'cp /scripts/media-host-test.sh /tmp/t.sh && exec bash /tmp/t.sh',
                        stdout=log, stderr=subprocess.STDOUT)
    if result.returncode:
        tail = (LOGS / "media-host-test.log").read_text(errors="replace").splitlines()[-15:]
        raise BuildError("media host test failed (logs/codecs/media-host-test.log):\n" + "\n".join(tail))
    summary = json.loads((OUT / "media-host/summary.json").read_text())
    for name, entry in summary.items():
        say(f"{name}: {json.dumps(entry, sort_keys=True)[:240]}")
    return 0


# ---- the .4 preparation ---------------------------------------------------------------

# Where each staged file goes, relative to the console's /data (as runtime_build.py
# package roots its zip): the PRX beside the release's Unix modules, Wine Mono in
# Wine's data directory (found through WINEDATADIR, docs/research/WINE_MONO.md).
STAGE_WINE = "homebrew/PPSA99995/win/wine"
STAGE_PRX = STAGE_WINE + "/lib/wine/x86_64-unix/winedmo.prx"
STAGE_MONO = STAGE_WINE + "/share/wine/mono/wine-mono-" + WINE_MONO["version"]
STAGE_LICENSES = STAGE_WINE + "/share/wine/licenses"


def stage_files(winedmo: Path, ffmpeg_root: Path, mono_tar: Path | None, mono_copying: Path | None,
                registry_dir: Path, out: Path) -> dict:
    """The .4 preparation folder: files under out/data mirroring /data, out/template the
    registry value, out/stage.json every file with its SHA-256. Build output only."""
    shutil.rmtree(out, ignore_errors=True)
    data = out / "data"
    (data / STAGE_PRX).parent.mkdir(parents=True)
    shutil.copy2(winedmo, data / STAGE_PRX)
    licenses = data / STAGE_LICENSES
    (licenses / "ffmpeg").mkdir(parents=True)
    for name in ("COPYING.LGPLv2.1", "LICENSE.md", "CREDITS"):
        shutil.copy2(ffmpeg_root / "licenses" / name, licenses / "ffmpeg" / name)
    shutil.copy2(ffmpeg_root / "PROVENANCE.txt", licenses / "ffmpeg/PROVENANCE.txt")
    if mono_tar:
        import tarfile
        target = (data / STAGE_MONO).parent
        target.mkdir(parents=True)
        with tarfile.open(mono_tar) as archive:
            members = [m for m in archive.getmembers()
                       if m.name.split("/", 1)[0] == "wine-mono-" + WINE_MONO["version"] and (m.isfile() or m.isdir())]
            if any(m.name.startswith("/") or ".." in m.name.split("/") for m in members):
                raise BuildError("Wine Mono tarball has unsafe member names")
            archive.extractall(target, members=members, filter="data")
        (licenses / "wine-mono").mkdir(parents=True)
        if mono_copying:
            shutil.copy2(mono_copying, licenses / "wine-mono/COPYING")
    (out / "template").mkdir(parents=True)
    for path in sorted(registry_dir.iterdir()):
        shutil.copy2(path, out / "template" / path.name)
    files = {str(p.relative_to(out)): {"sha256": sha256_file(p), "size": p.stat().st_size}
             for p in sorted(out.rglob("*")) if p.is_file()}
    manifest = {"runtime_version": RUNTIME_VERSION, "deployed_version": DEPLOYED_VERSION, "deployed": False,
                "ffmpeg": {k: FFMPEG[k] for k in ("version", "file", "sha256", "license")},
                "wine_mono": {k: WINE_MONO[k] for k in ("version", "file", "sha256", "license")} if mono_tar else None,
                "winedmo_prx": {"path": "data/" + STAGE_PRX, "sha256": sha256_file(winedmo)},
                "missing_for_video": ["winegstreamer.dll (PE, i386 and x86_64)", "winegstreamer.prx (wg_transform on FFmpeg)",
                                      "wg_* CLSID registrations in the template"],
                "count": len(files), "bytes": sum(f["size"] for f in files.values()), "files": files}
    (out / "stage.json").write_text(json.dumps(manifest, indent=2) + "\n")
    return manifest


def stage_cmd(args) -> int:
    winedmo = OUT / "winedmo-ps5/winedmo.prx"
    report = OUT / "winedmo-ps5/report.json"
    if not winedmo.is_file() or not json.loads(report.read_text()).get("ok"):
        raise BuildError("no checked winedmo.prx: run codecs_build.py winedmo")
    registry_cmd(args)
    mono = DOWNLOADS / WINE_MONO["file"]
    if mono.is_file() and sha256_file(mono) != WINE_MONO["sha256"]:
        raise BuildError(f"{mono.name} is not the pinned Wine Mono")
    copying = DOWNLOADS / WINE_MONO["copying"]
    manifest = stage_files(winedmo, OUT / "ffmpeg-ps5/root", mono if mono.is_file() and not args.no_mono else None,
                           copying if copying.is_file() else None, OUT / f"template-{RUNTIME_VERSION}",
                           OUT / f"stage-{RUNTIME_VERSION}")
    say(f"stage-{RUNTIME_VERSION}: {manifest['count']} files, {manifest['bytes'] / 1048576:.1f} MiB (not deployed)")
    return 0


def status_cmd(_args) -> int:
    def present(path: Path) -> dict | None:
        return {"sha256": sha256_file(path), "size": path.stat().st_size} if path.is_file() else None
    report = OUT / "winedmo-ps5/report.json"
    print(json.dumps({
        "ffmpeg": {p.name: present(p) for p in sorted((OUT / "ffmpeg-ps5/root/lib").glob("*.a"))},
        "winedmo.prx": present(OUT / "winedmo-ps5/winedmo.prx"),
        "winedmo_ok": json.loads(report.read_text()).get("ok") if report.is_file() else None,
        "mftest.exe": present(OUT / "mftest/mftest.exe"),
        "host_test": json.loads((OUT / "host-test/summary.json").read_text()) if (OUT / "host-test/summary.json").is_file() else None,
        "stage": (json.loads((OUT / f"stage-{RUNTIME_VERSION}/stage.json").read_text())["count"]
                  if (OUT / f"stage-{RUNTIME_VERSION}/stage.json").is_file() else None)}, indent=2))
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("fetch").set_defaults(func=fetch_cmd)
    for name, func in (("ffmpeg", ffmpeg_cmd), ("winedmo", winedmo_cmd), ("winegstreamer-pe", winegstreamer_pe_cmd)):
        p = sub.add_parser(name)
        p.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
        p.set_defaults(func=func)
    sub.add_parser("registry").set_defaults(func=registry_cmd)
    p = sub.add_parser("host-test")
    p.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    p.set_defaults(func=host_test_cmd)
    p = sub.add_parser("stage")
    p.add_argument("--no-mono", action="store_true", help="leave Wine Mono out")
    p.set_defaults(func=stage_cmd)
    sub.add_parser("status").set_defaults(func=status_cmd)
    p = sub.add_parser("media-reg")
    p.add_argument("--pc5", required=True, help="PC5 v1.8.7's pc5/prefix-media.reg (from PPSA11018.zip)")
    p.set_defaults(func=media_reg_cmd)
    for name, func in (("media", media_cmd), ("media-host-test", media_host_test_cmd)):
        p = sub.add_parser(name)
        p.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
        p.set_defaults(func=func)
    args = parser.parse_args(argv)
    try:
        return args.func(args)
    except BuildError as error:
        print(f"codecs_build: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
