#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# LLVM 18. Build both hosts without an SDK or a C runtime.
set -eu
cd "$(dirname "$0")"
for home in /opt/homebrew/opt/llvm@18 /usr/local/opt/llvm@18; do
    if test -x "$home/bin/llvm-dlltool"; then PATH="$home/bin:$PATH"; break; fi
done
mkdir -p ../build/steam-online
out=../build/steam-online
build_host() {
    arch=$1 machine=$2 suffix=$3 source=$4 name=$5 entry=$6
    shift 6
    for lib in kernel32 advapi32; do
        llvm-dlltool -m "$machine" -k -d "host/$lib$suffix.def" -l "$out/$lib$suffix.lib"
    done
    for file in core/shc "win/$source"; do
        clang --target="$arch-pc-windows-msvc" -O2 -ffreestanding -fno-builtin -fno-stack-protector \
            -mno-stack-arg-probe -Wall -Wextra -Werror -Ihost/core -c "host/$file.c" -o "$out/$(basename "$file")$suffix.o"
    done
    lld-link /nodefaultlib "/entry:$entry" /subsystem:windows /brepro /opt:ref /debug:none "$@" \
        "/out:$out/$name.exe" "$out/shc$suffix.o" "$out/$source$suffix.o" "$out/kernel32$suffix.lib" "$out/advapi32$suffix.lib"
}
build_host x86_64 i386:x86-64 '' host steam Entry
build_host i686 i386 _x86 ceg_host steam-ceg Entry@0 /safeseh:no /machine:x86
(cd "$out" && shasum -a 256 steam.exe steam-ceg.exe)
