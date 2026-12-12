#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# PS5Steam - add prospero-win's IA-32 DBT (wine/wowprospero, the console's
# WoW64 CPU) to the cross-built host Wine (build-host-wine-cross.sh), so the
# template prefix can be made under an x86-64 emulator without 32-bit
# compatibility mode (Rosetta in Docker Desktop on Apple Silicon: a far jump
# to the 32-bit code segment 0x23 faults; docs/RUNTIME_BUILD.md, D9).
#
# Same sources, flags and link line as prospero-win tools/build_wowprospero.sh
# at PW_COMMIT, with the cross compilers instead of the build machine's gcc and
# the out-of-tree Wine tools. The DBT is a tool of the template build only:
# nothing built here is shipped (the template's system32/wowprospero.dll is
# the runtime release's own file, make_template.py).
#
# The DBT alone is not enough under Rosetta: Wine's Linux ntdll gives every
# WoW64 thread a 32-bit %fs selector through int $0x80 (set_thread_area,
# modify_ldt), which the emulator does not have either. host-wine-no-fs32.patch
# makes the host ntdll.so do what prospero-win's __PROSPERO__ build does (no
# selector; the backend keeps its own FS base). Only the Unix library
# ntdll.so changes - nothing that is copied into the prefix.
#
# Also points the host Wine's wine.inf at the DBT
# (HKLM\Software\Microsoft\Wow64\x86 = wowprospero.dll, the console's value,
# prospero-win tools/pw_prefix.py), so wineboot's 32-bit setup step
# (rundll32 Wow64Install) already runs through it.
#
# Runs in the ps5steam-runtime-winecross container after
# build-host-wine-cross.sh; idempotent (stamp in the install tree).
set -eu

fail() { echo "build-host-dbt: $*" >&2; exit 1; }
stage() { printf '%s %s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$*" | tee -a /out/progress.log; }

# point_inf_at_dbt WINE_INF: the amd64 section of wine.inf names the WoW64 CPU
# once; make it the DBT. Idempotent; fails when the section is not as expected.
point_inf_at_dbt() {
    inf=$1
    section='/^\[CurrentVersionWow64\.ntamd64\]/,/^\[/'
    pc=$(sed -n "${section}p" "$inf" | grep -c '^HKLM,Software\\Microsoft\\Wow64\\x86,,2,"wow64cpu\.dll"' || true)
    dbt=$(sed -n "${section}p" "$inf" | grep -c '^HKLM,Software\\Microsoft\\Wow64\\x86,,2,"wowprospero\.dll"' || true)
    if [ "$pc" = 1 ] && [ "$dbt" = 0 ]; then
        sed "${section}"' s/^\(HKLM,Software\\Microsoft\\Wow64\\x86,,2,\)"wow64cpu\.dll"/\1"wowprospero.dll"/' \
            "$inf" > "$inf.ps5steam" && mv "$inf.ps5steam" "$inf"
    elif [ "$pc" != 0 ] || [ "$dbt" != 1 ]; then
        fail "$inf: [CurrentVersionWow64.ntamd64] does not name the WoW64 CPU exactly once"
    fi
    [ "$(sed -n "${section}p" "$inf" | grep -c '^HKLM,Software\\Microsoft\\Wow64\\x86,,2,"wowprospero\.dll"')" = 1 ] ||
        fail "cannot point $inf at wowprospero.dll"
}
if [ "${1:-}" = --point-inf ]; then point_inf_at_dbt "$2"; exit 0; fi

: "${PW_COMMIT:?}" "${WINE_COMMIT:?}"

pw=/work/prospero-win
work=/work/wine-cross
build=$work/build
tools=$work/tools
install=$work/install
source=$work/source
[ "$(cat "$work/.ps5steam-done" 2>/dev/null)" = "$PW_COMMIT $WINE_COMMIT cross" ] || fail "the cross Wine is not built"
[ "$(git -C "$pw" rev-parse HEAD)" = "$PW_COMMIT" ] || fail "prospero-win is not $PW_COMMIT"
[ "$(sed -n 's/^WINE_COMMIT=//p' "$pw/tools/build_wowprospero.sh")" = "$WINE_COMMIT" ] ||
    fail "build_wowprospero.sh pins another Wine"

module=$pw/wine/wowprospero
dbt_sources="src/pw_x86_engine.c src/pw_x86_block.c src/pw_x86_cache.c src/pw_x86_hostexec.c
     src/pw_x86_reencode.c src/pw_x87.c src/pw_guest_fp.c src/pw_vm.c src/pw_vm_posix.c"
host_patch=/scripts/host-wine-no-fs32.patch
inputs=$( (cd "$pw" && cat "$module/unix.c" "$module/cpu.c" "$module/wowprospero.spec" $dbt_sources; cat "$host_patch") |
    sha256sum | cut -c1-64)
stamp="$PW_COMMIT $WINE_COMMIT $inputs"
lib=$install/usr/lib/wine
inf=$install/usr/share/wine/wine.inf
if [ "$(cat "$install/.ps5steam-dbt" 2>/dev/null)" = "$stamp" ] && [ -f "$lib/x86_64-unix/wowprospero.so" ] &&
        [ -f "$lib/x86_64-windows/wowprospero.dll" ] && grep -q '"wowprospero.dll"' "$inf"; then
    stage "dbt: already built"; exit 0
fi

stage "dbt: host ntdll.so without the 32-bit %fs selector"
# The cross build staged the prospero-win series in the index (git apply
# --index): start from that file every time, then add the host change.
git -C "$source" checkout -- dlls/ntdll/unix/signal_x86_64.c
git -C "$source" apply "$host_patch" || fail "host-wine-no-fs32.patch does not apply"
make -C "$build" dlls/ntdll/ntdll.so > "$work/ntdll-host.log" 2>&1 || { tail -30 "$work/ntdll-host.log" >&2; fail "ntdll.so rebuild failed"; }
cp "$build/dlls/ntdll/ntdll.so" "$lib/x86_64-unix/ntdll.so"
x86_64-linux-gnu-strip --strip-unneeded "$lib/x86_64-unix/ntdll.so"

stage "dbt: wowprospero for the host Wine"
out=$work/dbt
rm -rf "$out"; mkdir -p "$out/x86_64-windows"
# shellcheck disable=SC2086
(cd "$pw" && x86_64-linux-gnu-gcc -m64 -O2 -g -fPIC -shared -Wl,-Bsymbolic -Wl,-soname,wowprospero.so \
    -Wl,-z,defs -D__WINESRC__ -DWINE_UNIX_LIB -D_REENTRANT \
    -I"$module" -I"$build/include" -I"$source/include" -Isrc -Iinclude \
    "$module/unix.c" $dbt_sources "$build/dlls/ntdll/ntdll.so" -o "$out/wowprospero.so") \
    > "$out/build.log" 2>&1 || { tail -30 "$out/build.log" >&2; fail "Unix library build failed"; }

x86_64-w64-mingw32-gcc -c -o "$out/x86_64-windows/cpu.o" "$module/cpu.c" \
    -I"$module" -I"$build/include" -I"$source/include" -I"$source/include/msvcrt" \
    -D_MSVCR_VER=0 -D__WINESRC__ -D__WINE_PE_BUILD -Wall -fno-strict-aliasing \
    -mcx16 -mcmodel=small -O2 -g -fno-builtin -fshort-wchar >> "$out/build.log" 2>&1 ||
    { tail -30 "$out/build.log" >&2; fail "PE object build failed"; }

(cd "$build" && "$tools/tools/winegcc/winegcc" -o "$out/x86_64-windows/wowprospero.dll" \
    --wine-objdir . --winebuild "$tools/tools/winebuild/winebuild" \
    --cc-cmd=x86_64-w64-mingw32-gcc -b x86_64-w64-mingw32 \
    -Wl,--wine-builtin -shared "$module/wowprospero.spec" -nodefaultlibs \
    "$out/x86_64-windows/cpu.o" dlls/wow64/x86_64-windows/libwow64.a \
    dlls/ntdll/x86_64-windows/libntdll.a libs/winecrt0/x86_64-windows/libwinecrt0.a \
    dlls/ntdll/x86_64-windows/libntdll.a libs/compiler-rt/x86_64-windows/libcompiler-rt.a) \
    >> "$out/build.log" 2>&1 || { tail -30 "$out/build.log" >&2; fail "PE link failed"; }

file "$out/wowprospero.so" | grep -q "x86-64" || fail "wowprospero.so is not an x86-64 library"
file "$out/x86_64-windows/wowprospero.dll" | grep -q "x86-64" || fail "wowprospero.dll is not a PE32+ x86-64 DLL"
cp "$out/wowprospero.so" "$lib/x86_64-unix/wowprospero.so"
cp "$out/x86_64-windows/wowprospero.dll" "$lib/x86_64-windows/wowprospero.dll"

point_inf_at_dbt "$inf"
[ ! -f /out/WINE-PROVENANCE.txt ] || sed -i '/^dbt: /d' /out/WINE-PROVENANCE.txt
{
    echo "dbt: prospero-win $PW_COMMIT wine/wowprospero (tools/build_wowprospero.sh flags), inputs sha256 $inputs"
    echo "dbt: wowprospero.so $(sha256sum "$out/wowprospero.so" | cut -c1-64)"
    echo "dbt: wowprospero.dll $(sha256sum "$out/x86_64-windows/wowprospero.dll" | cut -c1-64)"
    echo "dbt: wine.inf CurrentVersionWow64.ntamd64 Wow64\\x86 = wowprospero.dll"
    echo "dbt: ntdll.so with host-wine-no-fs32.patch $(sha256sum "$host_patch" | cut -c1-64)"
} >> /out/WINE-PROVENANCE.txt
echo "$stamp" > "$install/.ps5steam-dbt"
stage "dbt: done"
