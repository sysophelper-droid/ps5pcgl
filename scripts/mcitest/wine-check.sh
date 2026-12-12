#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# mcitest.exe under the template's host Wine (ps5steam-runtime-wine:1, linux/amd64, ps5steam-runtime-work read-only at
# /work), with Wine's null display driver (MCI AVI needs a window). /in (ro): mcitest.exe, mismatch.avi; /out (rw):
# mcitest.txt, wine.txt, exit.txt. The patched mciavi32.dll is bind-mounted by the caller over
# /work/wine-cross/install/usr/lib/wine/x86_64-windows/mciavi32.dll: the builtin of the library folder wins over the
# prefix's copy in system32 (as on the console), while WINEDLLPATH comes after that folder. DBG=+loaddll shows which.
set -uo pipefail
wine=/work/wine-cross/install/usr/bin/wine
server=/work/wine-cross/install/usr/bin/wineserver
prefix=/tmp/prefix; rm -rf $prefix; cp -a /work/template/prefix $prefix
find "$prefix" -name .pw-symlinks | while read -r table; do
    while IFS=$'\t' read -r name target; do ln -sfn "$target" "$(dirname "$table")/$name"; done < "$table"
done
mkdir -p $prefix/drive_c/game; cp /in/mcitest.exe /in/mismatch.avi $prefix/drive_c/game/; chown -R prospero:prospero $prefix
as_wine() { runuser -u prospero -- env -i PATH=/usr/bin:/bin HOME=/home/prospero USER=prospero WINEPREFIX=$prefix \
    WINEDEBUG=${DBG:--all} WINEDLLOVERRIDES="winemenubuilder.exe=d;mshtml=" "$@"; }
as_wine $wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /d null /f > /dev/null 2>&1
as_wine $server -w
as_wine timeout 300 $wine 'C:\game\mcitest.exe' 'C:\game\mismatch.avi' 10 12 > /out/mcitest.txt 2> /out/wine.txt
echo "exit $?" > /out/exit.txt
as_wine $server -w
