#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# mcitest.exe and its AVI in docker/ds5probe's image (MinGW-w64 x86-64, Python): /src (ro) scripts/mcitest, /out (rw).
# Runtime 0.2.0-ps5steam.7 (docs/RUNTIME_07.md, Wine patch 0923). Usage: build.sh [FRAMES TOTAL] (default 10 12).
set -eu
x86_64-w64-mingw32-gcc -std=c11 -O2 -s -Wall -Wextra -Werror -Wl,--no-insert-timestamp -Wl,--build-id=none \
    -ffile-prefix-map=/src=. -o /out/mcitest.exe /src/mcitest.c -lwinmm
python3 /src/make_avi.py /out/mismatch.avi "${1:-10}" "${2:-12}"
(cd /out && sha256sum mcitest.exe mismatch.avi > SHA256SUMS)
