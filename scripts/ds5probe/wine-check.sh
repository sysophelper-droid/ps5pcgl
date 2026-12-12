#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# ds5probe.exe under the template's host Wine (scripts/ds5probe/build.py wine-check), in
# ps5steam-runtime-wine:1 (linux/amd64) with the ps5steam-runtime-work volume read-only at /work
# (host Wine 490f6d5 + prospero-win, the template prefix), as scripts/codecs/host-test.sh does it.
# The host has no DualSense (the device is the PS5 title's): the check is that the program
# starts, enumerates HID through SetupAPI, builds its reports, opens its window (Wine's null
# display) and exits cleanly with its log. Mounts: /work (ro), /src (ro), /exe (ro: ds5probe.exe),
# /out (rw). Results: /out/ds5probe-{check,window,render}.log, /out/exit-*.txt, /out/screen.bmp
# (the screen with a made-up state, --render).
set -euo pipefail
fail() { echo "wine-check: $*" >&2; exit 1; }
wine=/work/wine-cross/install/usr/bin/wine
[[ -x $wine ]] || fail "no host Wine in the ps5steam-runtime-work volume (scripts/runtime_build.py template)"
[[ -f /work/template/prefix/system.reg ]] || fail "no template prefix in the ps5steam-runtime-work volume"
prefix=/tmp/prefix
rm -rf "$prefix"; cp -a /work/template/prefix "$prefix"
find "$prefix" -name .pw-symlinks | while read -r table; do
    while IFS=$'\t' read -r name target; do ln -sfn "$target" "$(dirname "$table")/$name"; done < "$table"
done
mkdir -p "$prefix/drive_c/game"; cp /exe/ds5probe.exe "$prefix/drive_c/game/"
chown -R prospero:prospero "$prefix"
as_wine() { timeout "$1" runuser -u prospero -- env -i PATH=/usr/bin:/bin HOME=/home/prospero USER=prospero \
        WINEPREFIX="$prefix" WINEDEBUG=-all WINEDLLOVERRIDES="winemenubuilder.exe=d;mshtml=" "$wine" "${@:2}"; }
mkdir -p /out; rm -f /out/ds5probe-*.log /out/exit-*.txt /out/screen.bmp
set +e
as_wine 600 'C:\game\ds5probe.exe' --check > /dev/null 2> /out/wine-check.txt; echo "exit $?" > /out/exit-check.txt
mv "$prefix/drive_c/game/ds5probe.log" /out/ds5probe-check.log 2>/dev/null
as_wine 600 'C:\game\ds5probe.exe' --window --seconds 3 > /dev/null 2> /out/wine-window.txt; echo "exit $?" > /out/exit-window.txt
mv "$prefix/drive_c/game/ds5probe.log" /out/ds5probe-window.log 2>/dev/null
as_wine 600 'C:\game\ds5probe.exe' --render 'C:\game\screen.bmp' > /dev/null 2> /out/wine-render.txt; echo "exit $?" > /out/exit-render.txt
mv "$prefix/drive_c/game/ds5probe.log" /out/ds5probe-render.log 2>/dev/null; cp "$prefix/drive_c/game/screen.bmp" /out/screen.bmp 2>/dev/null
runuser -u prospero -- env -i PATH=/usr/bin:/bin HOME=/home/prospero WINEPREFIX="$prefix" /work/wine-cross/install/usr/bin/wineserver -w
set -e
cat /out/exit-*.txt
