#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# wine_file_modes.exe in docker/ds5probe's image (MinGW-w64 x86-64): /src (ro) scripts/filetest, /out (rw).
set -eu
x86_64-w64-mingw32-gcc -std=c11 -O2 -s -Wall -Wextra -Werror -Wl,--no-insert-timestamp -Wl,--build-id=none \
    -ffile-prefix-map=/src=. -o /out/wine_file_modes.exe /src/wine_file_modes.c
(cd /out && sha256sum wine_file_modes.exe > SHA256SUMS)
