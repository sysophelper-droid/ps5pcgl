#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# wine_file_modes.exe (/in) under the template's host Wine; the caller bind-mounts the server to test over
# /work/wine-cross/install/usr/bin/wineserver (WINESERVER is not looked at). Every mode in MODES (default all) with
# COUNT files (800) and a NOFILE descriptor limit (512) for Wine and its server; one "file-modes ..." line per mode,
# then the server's last "wine-ps5: files" census lines (patch 0994).
set -uo pipefail
wine=/work/wine-cross/install/usr/bin/wine
prefix=/tmp/prefix; rm -rf $prefix; cp -a /work/template/prefix $prefix
find "$prefix" -name .pw-symlinks | while read -r table; do
    while IFS=$'\t' read -r name target; do ln -sfn "$target" "$(dirname "$table")/$name"; done < "$table"
done
mkdir -p $prefix/drive_c/t; cp /in/wine_file_modes.exe $prefix/drive_c/t/; chown -R prospero:prospero $prefix
: > /tmp/census.txt
for mode in ${MODES:-sync ovl ovlnb iocp rw rwwrite ovlwrite wattr delete map}; do
    runuser -u prospero -- env -i PATH=/usr/bin:/bin HOME=/home/prospero WINEPREFIX=$prefix /work/wine-cross/install/usr/bin/wineserver -k 2>/dev/null
    rm -rf $prefix/drive_c/t/d
    out=$(timeout 600 runuser -u prospero -- prlimit --nofile=${NOFILE:-512}:${NOFILE:-512} env -i PATH=/usr/bin:/bin \
      HOME=/home/prospero USER=prospero WINEPREFIX=$prefix WINEDEBUG=-all WINEDLLOVERRIDES="winemenubuilder.exe=d;mshtml=" \
      $wine 'C:\t\wine_file_modes.exe' $mode ${COUNT:-800} 'C:\t\d' 2>/tmp/err.txt | tr -d '\r')
    echo "$out"
    grep -h "wine-ps5: files" /tmp/err.txt | tail -1 | sed "s/^/$mode /" >> /tmp/census.txt
done
cat /tmp/census.txt
