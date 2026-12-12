#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# PS5 PC Game Launcher - video codecs for the prospero-win runtime, host build
# (docs/research/VIDEO_CODECS.md, "Postęp nocy 2026-10-27"; scripts/codecs_build.py).
#
#   build-codecs-ps5.sh ffmpeg   FFmpeg (LGPL-2.1-or-later only: no --enable-gpl, no
#                                --enable-nonfree) as static archives for the PS5,
#                                compiled with the payload SDK's prospero-clang
#                                -> /out/ffmpeg-ps5/root/{include,lib}
#   build-codecs-ps5.sh winedmo  Wine's winedmo Unix side (dlls/winedmo/winedmo.so)
#                                configured with that FFmpeg in a private build tree,
#                                then linked as winedmo.prx the way prospero-win's
#                                tools/build_wine_ps5.sh links its modules (link_prx)
#                                -> /out/winedmo-ps5/{winedmo.prx,report.json,...}
#   build-codecs-ps5.sh winegstreamer-pe
#                                winegstreamer.dll, the PE side only (MinGW, i386 and
#                                x86_64), forced on with --enable-winegstreamer in its own
#                                build tree: step 4 of the .4 plan. Build output only: it
#                                decodes nothing until a winegstreamer.prx implements
#                                wg_transform on FFmpeg (step 3) -> /out/winegstreamer-pe/
#
# Runs in docker/runtime/Dockerfile.wineps5 (native arch) on top of the finished
# patched wine-ps5 build (scripts/runtime_build.py wine-ps5): its volume is mounted
# READ-ONLY at UPSTREAM_ROOT's parent (the patched Wine tree, the payload SDK,
# ntdll.shared.elf, the PRX tools), the shared inputs volume read-only at /work
# (Wine's host tools, the PRX foundation and its ps5-native-tool). Nothing of the
# runtime's build trees is written: the Wine build tree configured with FFmpeg lives
# in its own volume at /cw. Mounts: /downloads (ro: the FFmpeg tarball), /scripts
# (ro), /out (rw). Inputs (environment): UPSTREAM_ROOT FFMPEG_TARBALL FFMPEG_SHA256
# FFMPEG_VERSION JOBS.
set -euo pipefail

fail() { echo "build-codecs-ps5: $*" >&2; exit 1; }
log() { printf '%s %s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$*" | tee -a /out/progress.log; }
: "${UPSTREAM_ROOT:?}" "${FFMPEG_TARBALL:?}" "${FFMPEG_SHA256:?}" "${FFMPEG_VERSION:?}"
stage=${1:?usage: build-codecs-ps5.sh ffmpeg|winedmo|winegstreamer-pe}
JOBS=${JOBS:-8}
root=$UPSTREAM_ROOT
work=$root/.deps/wine-ps5
sdk=$root/.deps/ps5-native-app-boilerplate/.deps/native/ps5-payload-sdk
[[ -x $sdk/bin/prospero-clang ]] || fail "no payload SDK in the wine-ps5 volume: run scripts/runtime_build.py wine-ps5 first"
[[ -f $work/prx/ntdll.shared.elf ]] || fail "no ntdll.shared.elf: the patched wine-ps5 build is not finished"
ff=/out/ffmpeg-ps5
ffroot=$ff/root
# shellcheck source=ffmpeg-components.sh
. /scripts/ffmpeg-components.sh
FFMPEG_ARGS="--enable-cross-compile --target-os=freebsd --arch=x86_64 $FFMPEG_COMPONENTS"
# libc functions the console gives a title only through the WebKit process's
# libraries (libScePosixForWebKit: a call from a title jumps to 0, as getaddrinfo
# did in GTA IV): configure finds them in the SDK's stubs, so they are turned off
# in config.h after configure. FFmpeg then seeds from /dev/urandom or its timer
# (random_seed.c) and has no temporary files (file_open.c: ENOSYS).
FFMPEG_CONFIG_OFF="HAVE_ARC4RANDOM_BUF HAVE_MKSTEMP HAVE_TEMPNAM"

case $stage in
ffmpeg)
    log "ffmpeg: $FFMPEG_VERSION"
    echo "$FFMPEG_SHA256  /downloads/$FFMPEG_TARBALL" | sha256sum --check --strict --quiet || fail "FFmpeg tarball hash"
    stamp=$(printf '%s\n' "$FFMPEG_SHA256" "$FFMPEG_ARGS" "$FFMPEG_CONFIG_OFF" "$(sha256sum "$sdk/bin/prospero-clang" | cut -c1-64)" | sha256sum | cut -c1-64)
    if [[ $(cat "$ffroot/.stamp" 2>/dev/null) == "$stamp" ]]; then log "ffmpeg: up to date"; exit 0; fi
    rm -rf "$ff"; mkdir -p "$ff/src" "$ff/build" "$ff/ps5lib" "$ffroot"
    tar -xJf "/downloads/$FFMPEG_TARBALL" -C "$ff/src" --strip-components=1
    # The SDK's libc carries libm and pthreads; FFmpeg's configure links -lm and
    # -lpthread by name (empty archives, as build_wine_ps5.sh does for Wine).
    for library in libm libpthread; do "$sdk/bin/llvm-ar" rcs "$ff/ps5lib/$library.a"; done
    # shellcheck disable=SC2086
    (cd "$ff/build" && "$ff/src/configure" --prefix="$ffroot" $FFMPEG_ARGS \
        --cc="$sdk/bin/prospero-clang" --ar="$sdk/bin/llvm-ar" --ranlib="$sdk/bin/llvm-ranlib" \
        --nm="$sdk/bin/llvm-nm -g" --strip=true --host-cc=clang-18 --pkg-config=false \
        --extra-cflags="-O2" --extra-ldflags="-L$ff/ps5lib" > "$ff/configure.log" 2>&1) ||
        { tail -30 "$ff/build/ffbuild/config.log" >&2; fail "FFmpeg configure; see $ff/build/ffbuild/config.log"; }
    for name in $FFMPEG_CONFIG_OFF; do
        sed -i "s/^#define $name 1\$/#define $name 0/" "$ff/build/config.h"
        grep -q "^#define $name 0\$" "$ff/build/config.h" || fail "config.h has no $name to turn off"
    done
    grep -q '^#define CONFIG_GPL 0' "$ff/build/config.h" || fail "FFmpeg is configured with GPL parts"
    grep -q '^#define CONFIG_NONFREE 0' "$ff/build/config.h" || fail "FFmpeg is configured with nonfree parts"
    grep -q '^#define CONFIG_VERSION3 0' "$ff/build/config.h" || fail "FFmpeg is configured as (L)GPL version 3"
    grep -q 'LGPL version 2.1 or later' "$ff/build/config.h" || fail "FFmpeg's licence is not LGPL-2.1-or-later"
    log "ffmpeg: make -j$JOBS"
    make -C "$ff/build" -j"$JOBS" > "$ff/make.log" 2>&1 || { tail -40 "$ff/make.log" >&2; fail "FFmpeg make; see $ff/make.log"; }
    make -C "$ff/build" install > "$ff/install.log" 2>&1 || fail "FFmpeg install"
    mkdir -p "$ffroot/licenses"
    cp "$ff/src/COPYING.LGPLv2.1" "$ff/src/LICENSE.md" "$ff/src/CREDITS" "$ffroot/licenses/"
    grep -E '^(#define (CONFIG_GPL|CONFIG_NONFREE|CONFIG_VERSION3|FFMPEG_LICENSE|FFMPEG_CONFIGURATION|HAVE_PTHREADS|HAVE_INLINE_ASM|HAVE_X86ASM|HAVE_SYSCTL|HAVE_POSIX_MEMALIGN|HAVE_CLOCK_GETTIME|HAVE_ARC4RANDOM_BUF|HAVE_MKSTEMP|HAVE_TEMPNAM) )' \
        "$ff/build/config.h" > "$ffroot/config-summary.txt"
    grep -E '^#define CONFIG_[A-Z0-9_]+_(DECODER|DEMUXER|PARSER|BSF|PROTOCOL) 1$' "$ff/build/config_components.h" \
        | awk '{print $2}' > "$ffroot/components.txt"
    (cd "$ffroot" && sha256sum lib/*.a > SHA256SUMS)
    { echo "ffmpeg: $FFMPEG_VERSION $FFMPEG_TARBALL $FFMPEG_SHA256"
      echo "configure: $FFMPEG_ARGS" | tr '\n' ' '; echo
      echo "config.h turned off after configure: $FFMPEG_CONFIG_OFF"
      echo "cc: $sdk/bin/prospero-clang ($("$sdk/bin/clang" --version | head -1))"
      echo "sdk: $(cat "$sdk/.ps5steam-sdk" 2>/dev/null || echo unknown)"; } > "$ffroot/PROVENANCE.txt"
    echo "$stamp" > "$ffroot/.stamp"
    log "ffmpeg: $(du -ch "$ffroot"/lib/*.a | tail -1 | cut -f1) of static archives"
    ;;
winedmo)
    [[ -f $ffroot/lib/libavformat.a ]] || fail "no FFmpeg: run the ffmpeg stage first"
    out=/out/winedmo-ps5
    tree=$work/source
    tools=/work/wine-tools
    prxf=/work/prx-foundation
    tool=$prxf/build/host/ps5-native-tool
    pie=$prxf/tooling/native/ps5-pie.ld
    [[ -x $tool && -f $pie ]] || fail "no ps5-native-tool in /work/prx-foundation"
    [[ -x $tools/tools/winebuild/winebuild ]] || fail "no Wine host tools in /work/wine-tools"
    rm -rf "$out"; mkdir -p "$out/obj"
    # The same configure line as tools/build_wine_ps5.sh (its CONFIGURE_ARGS, read from
    # the script so a change upstream follows), with --without-ffmpeg replaced by our FFmpeg.
    args=$(sed -n '/^CONFIGURE_ARGS="/,/"$/p' "$root/tools/build_wine_ps5.sh" | tr -d '"\n' | sed 's/^CONFIGURE_ARGS=//')
    [[ $args == *--without-ffmpeg* ]] || fail "no CONFIGURE_ARGS with --without-ffmpeg in build_wine_ps5.sh"
    args=${args//--without-ffmpeg/}
    ft=$work/freetype
    build=/cw/build
    ffcflags="-I$ffroot/include"
    fflibs="-L$ffroot/lib -lavformat -lavcodec -lavutil"
    stamp=$(printf '%s\n' "$args" "$(cat "$ffroot/.stamp")" "$(cat "$work/build/.prospero-stamp")" | sha256sum | cut -c1-64)
    if [[ ! -f $build/Makefile || $(cat "$build/.codecs-stamp" 2>/dev/null) != "$stamp" ]]; then
        log "winedmo: configure Wine with FFmpeg"
        rm -rf "$build"; mkdir -p "$build"
        # shellcheck disable=SC2086
        (cd "$build" && "$tree/configure" $args CC="$sdk/bin/prospero-clang" CFLAGS="-g -O2" \
            FREETYPE_CFLAGS="-I$ft/src/include" FREETYPE_LIBS="$ft/libfreetype.a" \
            FFMPEG_CFLAGS="$ffcflags" FFMPEG_LIBS="$fflibs" \
            ac_cv_lib_soname_freetype=libfreetype.so ac_cv_lib_soname_vulkan=libvulkan.so \
            --without-gnutls --with-wine-tools="$tools" > /cw/configure.log 2>&1) ||
            { tail -30 /cw/configure.log >&2; fail "Wine configure; see /cw/configure.log"; }
        echo "$stamp" > "$build/.codecs-stamp"
    fi
    cp /cw/configure.log "$out/configure.log"
    grep -q '^#define HAVE_FFMPEG 1' "$build/include/config.h" ||
        { grep -n -i -A3 'av_log_set_callback\|libavformat' "$build/config.log" | tail -40 > "$out/ffmpeg-probe.txt" || true
          fail "Wine's configure did not take FFmpeg (HAVE_FFMPEG); see $out/ffmpeg-probe.txt"; }
    mkdir -p "$build/ps5lib"
    for library in libm libpthread; do [[ -f $build/ps5lib/$library.a ]] || "$sdk/bin/llvm-ar" rcs "$build/ps5lib/$library.a"; done
    log "winedmo: make dlls/winedmo/winedmo.so"
    rm -f "$build/dlls/winedmo/winedmo.so"
    set +e
    make -C "$build" -k -j"$JOBS" LDFLAGS="-L$build/ps5lib -lunwind -Wl,--warn-unresolved-symbols" \
        dlls/winedmo/winedmo.so > "$out/make.log" 2>&1
    status=$?
    set -e
    [[ -f $build/dlls/winedmo/winedmo.so ]] || { tail -30 "$out/make.log" >&2; fail "no winedmo.so (make exit $status)"; }
    cp "$build/dlls/winedmo/winedmo.so" "$out/winedmo.so"
    # The PRX link: build_wine_ps5.sh's link_prx for one module, with its options.
    objects=$(python3 - "$out/make.log" <<'PY'
import shlex, sys
text = open(sys.argv[1], errors="replace").read().replace("\\\n", " ")
lines = [line for line in text.splitlines() if "-o dlls/winedmo/winedmo.so " in line]
print(" ".join(a for a in shlex.split(lines[-1]) if a.endswith(".o") and not a.startswith("/")) if lines else "")
PY
)
    [[ -n $objects ]] || fail "no ELF link of winedmo.so in make.log"
    python3 "$root/tools/gen_prx_descriptor.py" "$out/obj/winedmo_desc.c" \
        __wine_unix_call_funcs __wine_unix_call_wow64_funcs
    "$sdk/bin/prospero-clang" -std=c11 -O2 -Wall -Wextra -Werror -fPIC -I"$root/wine/ps5" \
        -c "$out/obj/winedmo_desc.c" -o "$out/obj/winedmo_desc.o" || fail "descriptor"
    "$sdk/bin/prospero-clang" -std=c11 -O2 -Wall -Wextra -Werror -fPIC \
        -c /scripts/pw_ffmpeg_libc.c -o "$out/obj/pw_ffmpeg_libc.o" || fail "pw_ffmpeg_libc.c"
    (cd "$out/obj" && "$sdk/bin/llvm-ar" x "$sdk/target/lib/libc.a" emutls.o) || fail "no emutls.o in libc.a"
    name=winedmo; stubs_dir=$sdk/target/lib; log_file=$out/winedmo.link.log
    # shellcheck disable=SC2086
    (cd "$build" && "$sdk/bin/prospero-lld" --shared -Bsymbolic -T "$pie" \
        -T "$root/wine/ps5/prx_eh_frame.ld" --eh-frame-hdr -soname "$name.prx" -z defs \
        --warn-unresolved-symbols -L"$build/ps5lib" -o "$out/$name.shared.elf" $objects \
        "$out/obj/winedmo_desc.o" "$out/obj/pw_ffmpeg_libc.o" "$out/obj/emutls.o" \
        "$ffroot/lib/libavformat.a" "$ffroot/lib/libavcodec.a" "$ffroot/lib/libavutil.a" \
        "$work/prx/ntdll.shared.elf" \
        "$sdk/target/lib/libunwind.a" --as-needed "$stubs_dir"/*.so) > "$log_file" 2>&1 || fail "prospero-lld; see $log_file"
    "$tool" link --module --in "$out/$name.shared.elf" --out "$out/$name.elf" \
        --stub-dir "$stubs_dir" --stub "$work/prx/ntdll.shared.elf" --module-sdk 0x02000009 \
        --companion-sdk 0x08050001 --file-name "$name.prx" >> "$log_file" 2>&1 || fail "ps5-native-tool link; see $log_file"
    "$tool" self --sign --in "$out/$name.elf" --out "$out/$name.prx" >> "$log_file" 2>&1 || fail "self --sign; see $log_file"
    # The checks build_wine_ps5.sh's report makes of every PRX.
    python3 /scripts/prx_report.py --sdk "$sdk" --prx "$out/$name.prx" --shared "$out/$name.shared.elf" \
        --link-log "$log_file" --ntdll "$work/prx/ntdll.shared.elf" --out "$out/report.json"
    (cd "$out" && sha256sum winedmo.prx winedmo.so > SHA256SUMS)
    { echo "wine tree: $tree ($(cat "$work/build/.prospero-stamp"), the patched wine-ps5 build)"
      echo "configure: $args FFMPEG_CFLAGS=$ffcflags FFMPEG_LIBS=$fflibs"
      cat "$ffroot/PROVENANCE.txt"
      echo "prx foundation: $(git -C "$prxf" rev-parse HEAD)"; } > "$out/PROVENANCE.txt"
    log "winedmo: winedmo.prx $(sha256sum "$out/winedmo.prx" | cut -c1-64) $(stat -c %s "$out/winedmo.prx") bytes"
    ;;
winegstreamer-pe)
    out=/out/winegstreamer-pe
    args=$(sed -n '/^CONFIGURE_ARGS="/,/"$/p' "$root/tools/build_wine_ps5.sh" | tr -d '"\n' | sed 's/^CONFIGURE_ARGS=//')
    [[ $args == *--without-ffmpeg* ]] || fail "no CONFIGURE_ARGS with --without-ffmpeg in build_wine_ps5.sh"
    args=${args//--without-ffmpeg/}
    build=/cw/build-pe
    # The PE link stamp: v0.2.0's commit time, as build-wine-ps5.sh fixes it.
    export SOURCE_DATE_EPOCH=1791634165
    stamp=$(printf '%s\n' "$args" "$(cat "$work/build/.prospero-stamp")" | sha256sum | cut -c1-64)
    if [[ ! -f $build/Makefile || $(cat "$build/.codecs-stamp" 2>/dev/null) != "$stamp" ]]; then
        log "winegstreamer-pe: configure"
        rm -rf "$build"; mkdir -p "$build"
        # shellcheck disable=SC2086
        (cd "$build" && "$work/source/configure" $args --enable-winegstreamer CC="$sdk/bin/prospero-clang" \
            FREETYPE_CFLAGS="-I$work/freetype/src/include" FREETYPE_LIBS="$work/freetype/libfreetype.a" \
            ac_cv_lib_soname_freetype=libfreetype.so ac_cv_lib_soname_vulkan=libvulkan.so \
            --without-gnutls --with-wine-tools=/work/wine-tools > /cw/configure-pe.log 2>&1) ||
            { tail -20 /cw/configure-pe.log >&2; fail "Wine configure (PE)"; }
        echo "$stamp" > "$build/.codecs-stamp"
    fi
    rm -rf "$out"; mkdir -p "$out"
    log "winegstreamer-pe: make"
    for arch in i386 x86_64; do
        rm -f "$build/dlls/winegstreamer/$arch-windows/winegstreamer.dll"
        make -C "$build" -j"$JOBS" "dlls/winegstreamer/$arch-windows/winegstreamer.dll" >> "$out/make.log" 2>&1 ||
            { tail -20 "$out/make.log" >&2; fail "winegstreamer.dll ($arch)"; }
        mkdir -p "$out/$arch-windows"
        strip=x86_64-w64-mingw32-strip; [[ $arch == x86_64 ]] || strip=i686-w64-mingw32-strip
        "$strip" -o "$out/$arch-windows/winegstreamer.dll" "$build/dlls/winegstreamer/$arch-windows/winegstreamer.dll"
    done
    (cd "$out" && sha256sum */winegstreamer.dll > SHA256SUMS)
    log "winegstreamer-pe: $(tr '\n' ' ' < "$out/SHA256SUMS")"
    ;;
*) fail "unknown stage $stage" ;;
esac
