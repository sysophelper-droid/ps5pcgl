#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# ds5probe.exe in docker/ds5probe (scripts/ds5probe/build.py build): /src (ro) the sources,
# /fonts (ro) assets/fonts (the glyphs, make_font.py), /out (rw) the result: ds5probe.exe, SHA256SUMS and
# toolchain.txt (compiler, Pillow, glyph header digest, imports). Stripped by the linker (-s): a separate
# strip would write a time stamp again; with --no-insert-timestamp the same sources give the same file.
set -eu
cc=x86_64-w64-mingw32-gcc
mkdir -p /out /tmp/gen
python3 /src/make_font.py /fonts /tmp/gen/ds5_font.h
$cc -std=c11 -O2 -s -Wall -Wextra -Werror -municode -mwindows -Wl,--no-insert-timestamp -Wl,--build-id=none \
    -ffile-prefix-map=/src=. -I/tmp/gen -o /tmp/ds5probe.exe /src/ds5probe.c /src/ds5_report.c -lhid -lsetupapi -lgdi32 -luser32
cp /tmp/ds5probe.exe /out/ds5probe.exe
# mouseprobe.exe (runtime 0.2.0-ps5steam.6, docs/RUNTIME_06.md): the mouse's wheel and buttons as a game gets them.
$cc -std=c11 -O2 -s -Wall -Wextra -Werror -municode -mwindows -Wl,--no-insert-timestamp -Wl,--build-id=none \
    -ffile-prefix-map=/src=. -I/tmp/gen -o /tmp/mouseprobe.exe /src/mouseprobe.c -ldinput8 -ldxguid -lgdi32 -luser32
cp /tmp/mouseprobe.exe /out/mouseprobe.exe
(cd /out && sha256sum ds5probe.exe mouseprobe.exe > SHA256SUMS)
{ $cc --version | head -1; python3 -c 'import PIL; print("Pillow", PIL.__version__)'; sha256sum /tmp/gen/ds5_font.h | cut -c1-64; x86_64-w64-mingw32-objdump -p /out/ds5probe.exe | grep -E 'DLL Name|^Subsystem|^Magic' ; } > /out/toolchain.txt
cat /out/SHA256SUMS
