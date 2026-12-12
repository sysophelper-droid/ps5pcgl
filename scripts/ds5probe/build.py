#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""ds5probe.exe - the DualSense test program for the PS5 (docs/research/DS5PROBE.md). Host only: nothing here
touches the console, the deployed runtime or src/.

Commands:
  image       docker build docker/ds5probe -> ps5steam-ds5probe:1 (MinGW-w64 x86-64 + Pillow, native arch)
  build       the program in that image (scripts/ds5probe/build.sh: glyphs from assets/fonts, MinGW, strip,
              no link time stamp) -> .toolchain/runtime/ds5probe/{ds5probe.exe,SHA256SUMS,toolchain.txt}
  wine-check  ds5probe.exe --check / --window --seconds 3 / --render under the template's host Wine
              (ps5steam-runtime-wine:1, ps5steam-runtime-work volume read-only; scripts/ds5probe/wine-check.sh)
              -> .toolchain/runtime/ds5probe/wine-check/ (or --out DIR), screen.bmp as screen.png on macOS
  status      what is built (JSON)
"""
from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
SRC = ROOT / "scripts/ds5probe"
FONTS = ROOT / "assets/fonts"
OUT = ROOT / ".toolchain/runtime/ds5probe"
IMAGE = "ps5steam-ds5probe:1"
WINE_IMAGE, RUNTIME_WORK_VOLUME = "ps5steam-runtime-wine:1", "ps5steam-runtime-work"


def docker(*args, **kw) -> subprocess.CompletedProcess:
    return subprocess.run(["docker", *args], **kw)


def image(_args=None) -> int:
    if docker("image", "inspect", IMAGE, capture_output=True).returncode == 0:
        return 0
    return docker("build", "-t", IMAGE, str(ROOT / "docker/ds5probe")).returncode


def build(_args=None) -> int:
    if image():
        print("ds5probe: image build failed", file=sys.stderr)
        return 1
    OUT.mkdir(parents=True, exist_ok=True)
    rc = docker("run", "--rm", "-v", f"{SRC}:/src:ro", "-v", f"{FONTS}:/fonts:ro", "-v", f"{OUT}:/out", IMAGE, "sh", "/src/build.sh").returncode
    if rc:
        return rc
    digest = hashlib.sha256((OUT / "ds5probe.exe").read_bytes()).hexdigest()
    print(f"ds5probe.exe {digest} ({(OUT / 'ds5probe.exe').stat().st_size} B)")
    return 0


def wine_check(args) -> int:
    out = Path(args.out).resolve() if args.out else OUT / "wine-check"
    out.mkdir(parents=True, exist_ok=True)
    if not (OUT / "ds5probe.exe").is_file() and build():
        return 1
    if docker("volume", "inspect", RUNTIME_WORK_VOLUME, capture_output=True).returncode:
        print(f"ds5probe: no {RUNTIME_WORK_VOLUME} volume (scripts/runtime_build.py template)", file=sys.stderr)
        return 1
    mounts = ["-v", f"{RUNTIME_WORK_VOLUME}:/work:ro", "-v", f"{SRC}:/src:ro", "-v", f"{OUT}:/exe:ro", "-v", f"{out}:/out"]
    rc = docker("run", "--rm", "--platform", "linux/amd64", *mounts, WINE_IMAGE, "bash", "/src/wine-check.sh",
                capture_output=True, text=True)
    sys.stdout.write(rc.stdout[-2000:]); sys.stderr.write(rc.stderr[-2000:])
    if rc.returncode:
        return rc.returncode
    bmp = out / "screen.bmp"
    if bmp.is_file() and shutil.which("sips"):
        subprocess.run(["sips", "-s", "format", "png", str(bmp), "--out", str(out / "screen.png")], capture_output=True)
    for name in ("ds5probe-check.log", "ds5probe-window.log", "ds5probe-render.log"):
        if not (out / name).is_file():
            print(f"ds5probe: no {name}", file=sys.stderr)
            return 1
    exits = {p.stem: p.read_text().strip() for p in sorted(out.glob("exit-*.txt"))}
    print(json.dumps(exits, sort_keys=True))
    return 0 if all(v == "exit 0" for v in exits.values()) else 1


def status(_args=None) -> int:
    exe = OUT / "ds5probe.exe"
    print(json.dumps({"exe": str(exe.relative_to(ROOT)) if exe.is_file() else None,
                      "sha256": hashlib.sha256(exe.read_bytes()).hexdigest() if exe.is_file() else None,
                      "image": docker("image", "inspect", IMAGE, capture_output=True).returncode == 0,
                      "wine_check": sorted(p.name for p in (OUT / "wine-check").glob("*.log")) if (OUT / "wine-check").is_dir() else []},
                     indent=2))
    return 0


def main(argv=None) -> int:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="command", required=True)
    sub.add_parser("image"); sub.add_parser("build"); sub.add_parser("status")
    w = sub.add_parser("wine-check"); w.add_argument("--out")
    args = p.parse_args(argv)
    return {"image": image, "build": build, "wine-check": wine_check, "status": status}[args.command](args)


if __name__ == "__main__":
    sys.exit(main())
