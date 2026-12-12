#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Runtime 0.2.0-ps5steam.9 (docs/RUNTIME_09.md): a host wineserver from the template's host Wine (ps5steam-runtime-wine:1,
# linux/amd64, ps5steam-runtime-work read-only at /work) whose server/fd.c has the Wine patches in /patches (sorted, -p1)
# and is compiled with the given -D flags; the build tree's other objects are linked unchanged. The template's
# server/fd.c is this series' (the same file the PS5 build patches). Usage: build-server.sh NAME [-DFLAG ...] -> /out/NAME
set -euo pipefail
name=$1; shift; defs="$*"
w=/tmp/w; rm -rf $w; mkdir -p $w/server; cp /work/wine-cross/source/server/fd.c $w/server/fd.c
cd $w; for p in $(ls /patches/*.patch 2>/dev/null | sort); do patch -s -p1 < "$p"; done
cd /work/wine-cross/build
objs=$(ls server/*.o | grep -v '^server/fd.o$')
x86_64-linux-gnu-gcc -m64 -c -o /tmp/fd.o $w/server/fd.c -Iserver -I/work/wine-cross/source/server \
  -Iinclude -I/work/wine-cross/source/include -D__WINESRC__ -DWINE_UNIX_LIB -Wall -pipe \
  -fcf-protection=none -fvisibility=hidden -fno-stack-protector -fno-strict-aliasing -g -O2 $defs 2>/tmp/cc.log ||
  { cat /tmp/cc.log >&2; exit 1; }
x86_64-linux-gnu-gcc -m64 -o /out/$name $objs /tmp/fd.o
echo "built /out/$name"
