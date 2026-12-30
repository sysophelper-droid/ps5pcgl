#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# PS5Steam - prospero-win's PS5 Wine modules (ntdll.prx, win32u.prx, ...)
# built with upstream's UNCHANGED tools/build_wine_ps5.sh inside
# docker/runtime/Dockerfile.wineps5 (scripts/runtime_build.py wine-ps5).
#
#   build-wine-ps5.sh patched  prospero-win PW_COMMIT + /upstream-patches/*.patch
#                              + /patches/*.patch, the fork's series (git am,
#                              fixed identity and dates) -> /out/patched/
#   build-wine-ps5.sh control  PW_COMMIT alone -> /out/control/ (compared with
#                              the release's modules: is this environment
#                              faithful to upstream's?)
#
# Layout. The prospero-win tree lives at UPSTREAM_ROOT, the directory the
# release's modules were built in (their __FILE__ strings name it), with
# build_wine_ps5.sh's default .deps layout under it: the work tree
# .deps/wine-ps5 and the payload SDK of the title's foundation
# .deps/ps5-native-app-boilerplate/.deps/native/ps5-payload-sdk. The variant's
# volume is mounted at UPSTREAM_ROOT's parent, so both variants see the same
# paths and each keeps its own resumable build tree. Shared inputs live in
# /work (another volume): the Wine checkout, Wine's host tools (none of the
# patches touch tools/), the PRX foundation and its ps5-native-tool.
#
# Mounts: /downloads (read-only: SDK zip, zlib and FreeType tarballs),
# /upstream-patches (read-only: third_party/prospero-win/upstream-patches),
# /patches (read-only: third_party/prospero-win/patches; since 0.2.0-ps5steam.3
# PC5 0004 there changes Wine too), /scripts (read-only), /out.
#
# PE modules: the MinGW linker stamps each DLL with the time it links it,
# the only difference between this environment's PE modules and the
# release's (checked by runtime_build.py for the control build, with that
# stamp and the checksum it covers set aside). SOURCE_DATE_EPOCH (v0.2.0's
# commit time) makes the stamp fixed, so the PE modules a build ships are
# reproducible; the PRX modules do not use it (the control build stays the
# release's byte for byte). Inputs (environment): PW_REPOSITORY PW_COMMIT
# WINE_REPOSITORY WINE_COMMIT PRX_FOUNDATION_REPOSITORY PRX_FOUNDATION_COMMIT
# SDK_ZIP SDK_SHA256 ZLIB_TARBALL FREETYPE_TARBALL FREETYPE_SHA256
# UPSTREAM_ROOT JOBS, and for the patched variant FFMPEG_REPOSITORY
# FFMPEG_COMMIT.
#
# Media (since 0.2.0-ps5steam.4, the fork's 0006-0008 = PC5 0009/0011/0037):
# the patched build_wine_ps5.sh builds FFmpeg's LGPL parts from a git
# checkout at the commit its tools/build_ffmpeg_ps5.sh pins (checked against
# UPSTREAM.json) and links winedmo.prx and winegstreamer.prx; the PE side of
# winegstreamer.dll (which build_wine_ps5.sh does not make: PC5 takes it from
# its host Wine) is built here from the same patched source, in a configure
# tree of its own with --enable-winegstreamer. dnsapi.dll (0014, PC5 0021's
# Wine patch 0919) is one more of build_wine_ps5.sh's PE modules.
set -euo pipefail

fail() { echo "build-wine-ps5: $*" >&2; exit 1; }
log() { printf '%s %s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$*" | tee -a /out/progress.log; }
: "${PW_REPOSITORY:?}" "${PW_COMMIT:?}" "${WINE_REPOSITORY:?}" "${WINE_COMMIT:?}"
: "${PRX_FOUNDATION_REPOSITORY:?}" "${PRX_FOUNDATION_COMMIT:?}" "${SDK_ZIP:?}" "${SDK_SHA256:?}"
: "${ZLIB_TARBALL:?}" "${FREETYPE_TARBALL:?}" "${FREETYPE_SHA256:?}" "${UPSTREAM_ROOT:?}"
variant=${1:?usage: build-wine-ps5.sh patched|control}
JOBS=${JOBS:-8}
case $variant in patched|control) ;; *) fail "unknown variant $variant" ;; esac
mkdir -p /out /work
out=/out/$variant
root=$UPSTREAM_ROOT

fetch() { # fetch DIR REPOSITORY COMMIT: DIR's HEAD is exactly COMMIT (shallow)
    local dir=$1 repo=$2 commit=$3
    if [[ $(git -C "$dir" rev-parse HEAD 2>/dev/null || true) != "$commit" ]]; then
        rm -rf "$dir"; git init -q "$dir"
        git -C "$dir" fetch -q --depth 1 "$repo" "$commit" || fail "cannot fetch $commit from $repo"
        git -C "$dir" checkout -q --detach FETCH_HEAD
    fi
    [[ $(git -C "$dir" rev-parse HEAD) == "$commit" ]] || fail "$repo: checkout is not $commit"
}

# ---- shared inputs (/work) ---------------------------------------------------------
log "$variant: inputs"
echo "$SDK_SHA256  /downloads/$SDK_ZIP" | sha256sum --check --strict --quiet || fail "SDK zip hash"
echo "$FREETYPE_SHA256  /downloads/$FREETYPE_TARBALL" | sha256sum --check --strict --quiet || fail "FreeType hash"
fetch /work/wine-source "$WINE_REPOSITORY" "$WINE_COMMIT"

# Wine's tools, natively, from the pinned revision (the series changes no file
# under tools/; checked below for the variant's series).
tools=/work/wine-tools
if [[ ! -x $tools/tools/winebuild/winebuild || $(cat "$tools/.stamp" 2>/dev/null) != "$WINE_COMMIT" ]]; then
    log "$variant: native Wine tools"
    rm -rf "$tools"; mkdir -p "$tools"
    (cd "$tools" && /work/wine-source/configure --enable-archs=none --without-x --without-freetype \
        --disable-tests > configure.log 2>&1) || { tail -20 "$tools/configure.log" >&2; fail "tools configure"; }
    make -C "$tools" -j"$JOBS" __tooldeps__ > "$tools/make.log" 2>&1 || { tail -30 "$tools/make.log" >&2; fail "tools make"; }
    echo "$WINE_COMMIT" > "$tools/.stamp"
fi
# wrc and winebuild look for nls/locale.nls beside their build tree.
mkdir -p "$tools/nls"; cp /work/wine-source/nls/locale.nls "$tools/nls/locale.nls"

# The PRX foundation (module exports, name-form export hashes) and its
# ps5-native-tool, compiled exactly as its tools/build.sh does.
prxf=/work/prx-foundation
if [[ ${PROSPERO_WINTRUST_ONLY:-0} != 1 ]]; then
    fetch "$prxf" "$PRX_FOUNDATION_REPOSITORY" "$PRX_FOUNDATION_COMMIT"
    if [[ ! -x $prxf/build/host/ps5-native-tool || $(cat "$prxf/build/host/.stamp" 2>/dev/null) != "$PRX_FOUNDATION_COMMIT" ]]; then
        log "$variant: ps5-native-tool of $PRX_FOUNDATION_COMMIT"
        mkdir -p "$prxf/.deps/native/zlib"
        cp "/downloads/$ZLIB_TARBALL" "$prxf/.deps/native/zlib/$ZLIB_TARBALL"
        bash "$prxf/tools/setup-native-dependencies.sh" --skip-sdk > /work/prx-foundation-deps.log 2>&1 ||
            { tail -20 /work/prx-foundation-deps.log >&2; fail "PRX foundation zlib"; }
        zlib_root=$prxf/.deps/native/zlib/root
        zlib_archive=$(find "$zlib_root" -type f -name libz.a -print -quit)
        mkdir -p "$prxf/build/host"
        clang++-18 -std=c++20 -O2 -Wall -Wextra -Werror -I "$zlib_root/usr/include" \
            "$prxf/tooling/native/native_app_builder.cpp" "$prxf/tooling/native/self_container.cpp" \
            "$prxf/tooling/native/elf_object.cpp" "$prxf/tooling/native/sce_module_writer.cpp" \
            "$zlib_archive" -o "$prxf/build/host/ps5-native-tool" || fail "ps5-native-tool"
        echo "$PRX_FOUNDATION_COMMIT" > "$prxf/build/host/.stamp"
    fi
fi

# ---- the variant's tree (UPSTREAM_ROOT, its own volume) ------------------------------
log "$variant: prospero-win $PW_COMMIT"
if [[ ! -d $root/.git ]]; then
    mkdir -p "$root"; git init -q "$root"
fi
if ! git -C "$root" cat-file -e "$PW_COMMIT^{commit}" 2>/dev/null; then
    git -C "$root" fetch -q --depth 1 "$PW_REPOSITORY" "$PW_COMMIT" || fail "cannot fetch $PW_COMMIT"
fi
git -C "$root" checkout -q --force --detach "$PW_COMMIT"
git -C "$root" clean -q -fdx -e /.deps        # keep the resumable build trees
[[ $(git -C "$root" rev-parse HEAD) == "$PW_COMMIT" ]] || fail "prospero-win checkout is not $PW_COMMIT"
patches=()
if [[ $variant == patched ]]; then
    shopt -s nullglob; patches=(/upstream-patches/*.patch); shopt -u nullglob
    [[ ${#patches[@]} -gt 0 ]] || fail "no patches in /upstream-patches"
    # Then the fork's own series, the one the title is built from: the tree
    # whose modules the package ships is the tree its source folder holds.
    shopt -s nullglob; patches+=(/patches/*.patch); shopt -u nullglob
    for patch in "${patches[@]}"; do
        GIT_COMMITTER_NAME=sysophelper GIT_COMMITTER_EMAIL=sysophelper@gmail.com \
            git -C "$root" am -q --committer-date-is-author-date "$patch" || fail "patch does not apply: $patch"
    done
fi
SOURCE_DATE_EPOCH=$(git -C "$root" log -1 --format=%ct "$PW_COMMIT")
export SOURCE_DATE_EPOCH
series=$(sh "$root/tools/build_wine_ps5.sh" --check-patches) || fail "the Wine patch series is not well-formed"
series_sha=$(for p in $series; do cat "$root/wine/patches/$p"; done | sha256sum | cut -c1-64)
if grep -l '^diff --git a/tools/' "$root"/wine/patches/*.patch; then fail "a Wine patch changes tools/: rebuild the tools from the patched tree"; fi

# The payload SDK where build_wine_ps5.sh looks by default (the title's
# foundation pins this SDK release).
sdk=$root/.deps/ps5-native-app-boilerplate/.deps/native/ps5-payload-sdk
if [[ $(cat "$sdk/.ps5steam-sdk" 2>/dev/null) != "$SDK_SHA256" ]]; then
    rm -rf "$sdk"; mkdir -p "$(dirname "$sdk")"
    unzip -q "/downloads/$SDK_ZIP" -d "$(dirname "$sdk")"
    [[ -x $sdk/bin/prospero-clang ]] || fail "SDK incomplete"
    echo "$SDK_SHA256" > "$sdk/.ps5steam-sdk"
fi

# Keep the original PRX/PE build and its receipts intact. A partial
# run owns only the two DLLs in its subdirectory. Publish the receipt
# last, after both targets succeed with the full source series.
write_receipt() {
    echo "prospero-win: $PW_REPOSITORY $PW_COMMIT + ${#patches[@]} patch(es) (upstream, then the fork's); HEAD $(git -C "$root" rev-parse HEAD)"
    echo "SOURCE_DATE_EPOCH: $SOURCE_DATE_EPOCH (PE link stamps)"
    for patch in "${patches[@]}"; do echo "  $(basename "$patch") $(sha256sum "$patch" | cut -c1-64)"; done
    echo "wine: $WINE_REPOSITORY $WINE_COMMIT, $(echo "$series" | wc -l) patches (series sha256 $series_sha)"
    [[ ${PROSPERO_WINTRUST_ONLY:-0} == 1 ]] || echo "prx foundation: $PRX_FOUNDATION_REPOSITORY $PRX_FOUNDATION_COMMIT"
    echo "sdk: $SDK_ZIP $SDK_SHA256"
    echo "freetype: $FREETYPE_TARBALL $FREETYPE_SHA256"
    [[ -z $ffcommit ]] || echo "ffmpeg: ${FFMPEG_REPOSITORY:-} $ffcommit (tools/build_ffmpeg_ps5.sh), nasm $(nasm -v | cut -d' ' -f3)"
    echo "root: $root"
    echo "clang: $(clang-18 --version | head -1)"
    echo "packages:"; dpkg-query -W -f '  ${Package} ${Version}\n' clang-18 lld-18 llvm-18 gcc-mingw-w64-x86-64 gcc-mingw-w64-i686 nasm
}

if [[ ${PROSPERO_WINTRUST_ONLY:-0} == 1 ]]; then
    [[ $variant == patched ]] || fail "wintrust needs the patched tree"
    out=$out/wintrust
    mkdir -p "$out"
    rm -f "$out/PROVENANCE.txt"
    log "wintrust: PS5 Wine $series_sha"
    # Same configure and paths as the full build, even on a retry. The
    # re-applied configure must not rerun under make's host environment.
    rm -rf "$root/.deps/wine-ps5/build"
    (cd "$root" && PROSPERO_FREETYPE_TARBALL="/downloads/$FREETYPE_TARBALL" \
        sh tools/build_wine_ps5.sh --source /work/wine-source --host-tools "$tools" --jobs "$JOBS")
    for arch in i386 x86_64; do
        mkdir -p "$out/pe/$arch-windows"
        cp "$root/.deps/wine-ps5/build/dlls/wintrust/$arch-windows/wintrust.dll" "$out/pe/$arch-windows/"
    done
    (cd "$out" && sha256sum pe/*-windows/wintrust.dll > SHA256SUMS)
    printf 'variant: wintrust\nseries: %s patches, sha256 %s\n' "$(echo "$series" | wc -l)" "$series_sha" > "$out/checks.txt"
    ffcommit=
    write_receipt > "$out/PROVENANCE.txt.tmp"
    mv "$out/PROVENANCE.txt.tmp" "$out/PROVENANCE.txt"
    exit 0
fi

# FFmpeg for the media modules (fork 0006 = PC5 0009): a checkout at the commit
# tools/build_ffmpeg_ps5.sh pins, which must be UPSTREAM.json's. The control
# tree (v0.2.0) knows no --ffmpeg-source.
ffsrc=$root/.deps/ffmpeg/source ffmpeg_args=() ffcommit=
if [[ $variant == patched ]]; then
    : "${FFMPEG_REPOSITORY:?}" "${FFMPEG_COMMIT:?}"
    command -v nasm > /dev/null || fail "no nasm in the image (Dockerfile.wineps5)"
    ffcommit=$(sh "$root/tools/build_ffmpeg_ps5.sh" --print-commit) || fail "no tools/build_ffmpeg_ps5.sh (fork 0006)"
    [[ $ffcommit == "$FFMPEG_COMMIT" ]] || fail "build_ffmpeg_ps5.sh pins $ffcommit, UPSTREAM.json $FFMPEG_COMMIT"
    if [[ $(git -C "$ffsrc" rev-parse HEAD 2>/dev/null || true) != "$ffcommit" ]]; then
        log "$variant: FFmpeg $ffcommit"
        rm -rf "$ffsrc"; mkdir -p "$(dirname "$ffsrc")"; git init -q "$ffsrc"
        git -C "$ffsrc" fetch -q --depth 1 "$FFMPEG_REPOSITORY" "$ffcommit" || fail "cannot fetch FFmpeg $ffcommit"
        git -C "$ffsrc" checkout -q --detach FETCH_HEAD
    fi
    [[ $(git -C "$ffsrc" rev-parse HEAD) == "$ffcommit" ]] || fail "the FFmpeg checkout is not $ffcommit"
    ffmpeg_args=(--ffmpeg-source "$ffsrc")
fi

# ---- build_wine_ps5.sh, unchanged -------------------------------------------------------
rm -rf "$out"; mkdir -p "$out"
log "$variant: build_wine_ps5.sh ($(echo "$series" | wc -l) patches, series $series_sha, -j$JOBS)"
work=$root/.deps/wine-ps5
# A series that changes configure (0.2.0-ps5steam.15: the new xlive and amd_ags_x64 modules) leaves a newer
# configure in the re-made source tree at every run, and make then re-ran it in the old build tree with another
# environment: config.h named macOS and Linux functions (getattrlist, prctl, getauxval) and ntdll did not
# build. Such a series starts from an empty build tree every time (a full configure and build, ~7 min).
if [[ -d $work/build ]] && grep -lq '^diff --git a/configure ' $(for p in $series; do echo "$root/wine/patches/$p"; done); then
    log "$variant: the series changes configure, build tree removed"
    rm -rf "$work/build"
fi
set +e
(cd "$root" && PROSPERO_FREETYPE_TARBALL="/downloads/$FREETYPE_TARBALL" \
    sh tools/build_wine_ps5.sh --source /work/wine-source --host-tools "$tools" \
    --prx-foundation "$prxf" "${ffmpeg_args[@]}" --jobs "$JOBS") > "$out/build_wine_ps5.log" 2>&1
status=$?
set -e
cp "$work/report.json" "$out/" 2>/dev/null || true
cp "$work/configure.log" "$out/" 2>/dev/null || true
grep -E "error:|warning: undefined|undefined symbol" "$work/make.log" > "$out/make-errors.txt" 2>/dev/null || true
mkdir -p "$out/prx" "$out/link"
cp "$work"/prx/sce_module/*.prx "$out/prx/" 2>/dev/null || true
cp "$work"/prx/*.link.log "$out/link/" 2>/dev/null || true
cp "$work"/prx/ntdll.shared.elf "$out/" 2>/dev/null || true
# 0.2.0-ps5steam.26 (PEERS C39): ntdll's unsigned module ELF, the input of the signed ntdll.prx, which pw_child.elf
# maps itself (fork 0096, src/pw_prx_elf.h): shipped as x86_64-unix/ntdll.prx.elf beside ntdll.prx.
cp "$work"/prx/ntdll.elf "$out/prx/ntdll.prx.elf" 2>/dev/null || true
cp -r "$work/pe" "$out/pe" 2>/dev/null || true
[[ $status -eq 0 ]] || { tail -30 "$out/build_wine_ps5.log" >&2; fail "build_wine_ps5.sh exited with $status"; }
[[ -f $out/prx/ntdll.prx ]] || fail "no ntdll.prx"
[[ -f $out/prx/ntdll.prx.elf ]] || fail "no ntdll.elf beside ntdll.prx"
if [[ $variant == patched ]]; then
    # FFmpeg's licences (build_wine_ps5.sh copies them beside the PRX it links).
    [[ -f $work/prx/licenses/ffmpeg/COPYING.LGPLv2.1 ]] || fail "no FFmpeg licences: were winedmo/winegstreamer linked?"
    cp -R "$work/prx/licenses/ffmpeg" "$out/licenses-ffmpeg"
    # LGPL only (build_ffmpeg_ps5.sh refuses otherwise; recorded here for the package's licence notes).
    ffconfig=$work/ffmpeg/build/config.h
    [[ -f $ffconfig ]] && grep -E '^#define (CONFIG_GPL|CONFIG_NONFREE|CONFIG_VERSION3|FFMPEG_LICENSE) ' "$ffconfig" > "$out/ffmpeg-config.txt" ||
        fail "no FFmpeg config.h"
    grep -qE '^#define CONFIG_(GPL|NONFREE|VERSION3) 1' "$out/ffmpeg-config.txt" && fail "FFmpeg is not configured LGPL-only"
    # The PE side of winegstreamer.dll (as scripts/codecs/build-media-ps5.sh): build_wine_ps5.sh's
    # CONFIGURE_ARGS plus --enable-winegstreamer, in a tree of its own, from the patched source.
    log "$variant: winegstreamer.dll (PE)"
    args=$(sed -n '/^CONFIGURE_ARGS="/,/"$/p' "$root/tools/build_wine_ps5.sh" | tr -d '"\n' | sed 's/^CONFIGURE_ARGS=//')
    [[ $args == *--without-ffmpeg* ]] || fail "no CONFIGURE_ARGS with --without-ffmpeg in build_wine_ps5.sh"
    pe=$root/.deps/media-pe
    stamp=$(printf '%s\n' "$args" "$series_sha" | sha256sum | cut -c1-64)
    if [[ ! -f $pe/Makefile || $(cat "$pe/.media-stamp" 2>/dev/null) != "$stamp" ]]; then
        rm -rf "$pe"; mkdir -p "$pe"
        # shellcheck disable=SC2086
        (cd "$pe" && "$work/source/configure" $args --enable-winegstreamer CC="$sdk/bin/prospero-clang" \
            FREETYPE_CFLAGS="-I$work/freetype/src/include" FREETYPE_LIBS="$work/freetype/libfreetype.a" \
            ac_cv_lib_soname_freetype=libfreetype.so ac_cv_lib_soname_vulkan=libvulkan.so \
            --without-gnutls --with-wine-tools="$tools" > "$out/configure-pe.log" 2>&1) ||
            { tail -20 "$out/configure-pe.log" >&2; fail "Wine configure (winegstreamer PE)"; }
        echo "$stamp" > "$pe/.media-stamp"
    fi
    for arch in i386 x86_64; do
        make -C "$pe" -j"$JOBS" "dlls/winegstreamer/$arch-windows/winegstreamer.dll" >> "$out/make-pe.log" 2>&1 ||
            { tail -20 "$out/make-pe.log" >&2; fail "winegstreamer.dll ($arch)"; }
        mkdir -p "$out/pe/$arch-windows"
        strip=x86_64-w64-mingw32-strip; [[ $arch == x86_64 ]] || strip=i686-w64-mingw32-strip
        "$strip" -o "$out/pe/$arch-windows/winegstreamer.dll" "$pe/dlls/winegstreamer/$arch-windows/winegstreamer.dll"
    done
fi
# wow64win: the patched series ships it (PC5 0004, Wine patch 0474), v0.2.0's
# script does not build it (the release's comes from its host Wine, stripped).
# The control build makes it in the same tree, and strips a copy as a host
# Wine install does, to compare with the release's.
if [[ $variant == control ]]; then
    make -C "$work/build" -j"$JOBS" dlls/wow64win/x86_64-windows/wow64win.dll >> "$work/make.log" 2>&1 ||
        fail "control wow64win.dll"
    mkdir -p "$out/pe/x86_64-windows" "$out/pe-stripped/x86_64-windows"
    cp "$work/build/dlls/wow64win/x86_64-windows/wow64win.dll" "$out/pe/x86_64-windows/"
    x86_64-w64-mingw32-strip -o "$out/pe-stripped/x86_64-windows/wow64win.dll" "$out/pe/x86_64-windows/wow64win.dll"
fi

# ---- checks -----------------------------------------------------------------------------
log "$variant: checks"
{
    echo "variant: $variant"
    echo "series: $(echo "$series" | wc -l) patches, sha256 $series_sha"
    echo "ntdll.shared.elf, the memory budget (patch 0603):"
    llvm-nm-18 "$out/ntdll.shared.elf" | grep -E ' (__wine_ps5_memory_budget|sceKernelGetDirectMemorySize|sceKernelAvailableDirectMemorySize)$' || echo "  (none)"
    echo "ntdll.prx strings:"
    strings -a "$out/prx/ntdll.prx" | grep -E 'wine: memory %llu MiB|wine-ps5: direct memory %zu MiB, largest free block' || echo "  (none)"
    echo "ntdll.shared.elf, the DualSense sink (PC5 0004):"
    llvm-nm-18 "$out/ntdll.shared.elf" | grep -E ' (pw_wine_set_dualsense|pw_wine_dualsense|pw_wine_dualsense_output|pw_wine_dualsense_report)$' || echo "  (none)"
    echo "ntdll.shared.elf, controllers 1-3 (players4, fork 0055):"
    llvm-nm-18 "$out/ntdll.shared.elf" | grep -E ' (pw_wine_pad_at|pw_wine_set_pad_at|pw_wine_set_rumble_at|pw_wine_rumble_at|pw_wine_pads_wanted)$' || echo "  (none)"
    # PS5 PC Game Launcher 0.2.0-ps5steam.19 (overlay, fork 0056): the names in ntdll.prx's and libvulkan.prx's export
    # descriptors (pw_prx_lookup and Wine's dlsym find only listed names; 0055's controller calls were not listed).
    echo "ntdll.prx descriptor names (overlay and players4, fork 0056):"
    strings -a "$out/prx/ntdll.prx" | grep -xE 'pw_wine_(set_menu|menu|menu_queries|set_pad_at|rumble_at|pad_at|set_rumble_at|pads_wanted)' | sort -u || echo "  (none)"
    echo "libvulkan.prx descriptor names (overlay, fork 0056):"
    strings -a "$out/prx/libvulkan.prx" 2>/dev/null | grep -xE 'pw_gpu_busy_ns' | sort -u || echo "  (none)"
    # PS5 PC Game Launcher 0.2.0-ps5steam.20 (url_open, fork 0059, Wine 1084): the sink's web address calls and the
    # second cursor in libvulkan.prx; Wine 1084's message (the host only).
    echo "ntdll.prx descriptor names (url_open, fork 0059):"
    strings -a "$out/prx/ntdll.prx" | grep -xE 'pw_wine_(set_url_open|open_url|take_url|url_stats)' | sort -u || echo "  (none)"
    echo "ntdll.prx strings (url_open, Wine 1084):"
    strings -a "$out/prx/ntdll.prx" | grep -E '^wine-ps5: winebrowser: the web address on %s went to the title' | sort -u || echo "  (none)"
    echo "libvulkan.prx descriptor names (url_open, fork 0059):"
    strings -a "$out/prx/libvulkan.prx" 2>/dev/null | grep -xE 'pw_videoout_overlay' | sort -u || echo "  (none)"
    # PS5 PC Game Launcher 0.2.0-ps5steam.21 (fork 0060, upstream #698): libvulkan.prx drains VideoOut's flips for the
    # title before it leaves.
    echo "libvulkan.prx descriptor names (display quiesce, fork 0060):"
    strings -a "$out/prx/libvulkan.prx" 2>/dev/null | grep -xE 'pw_videoout_quiesce' | sort -u || echo "  (none)"
    # PS5 PC Game Launcher 0.2.0-ps5steam.21 (RADV 0011/0012, Wine 1085-1121): RADV's wave64 switch, the switches and
    # messages of the memory (1089-1094), disk (1096) and socket (1088) patches, the GPU's name (1120, win32u.prx).
    echo "libvulkan.prx strings (RADV 0011, wave32 pixel shaders):"
    strings -a "$out/prx/libvulkan.prx" 2>/dev/null | grep -xE 'RADV_PS5_PS_WAVE64' | sort -u || echo "  (none)"
    # 0.2.0-ps5steam.23 (RADV 0013-0015): the ways back of the transfer splits, the never-shown swapchain and the movie's takeover.
    echo "libvulkan.prx strings (RADV 0013-0015):"
    strings -a "$out/prx/libvulkan.prx" 2>/dev/null | grep -xE 'RADV_PS5_(SPLIT_TRANSFERS|HIDDEN_SWAPCHAIN|MOVIE_TAKEOVER)' | sort -u || echo "  (none)"
    # 0.2.0-ps5pcgl.37 (hud, fork 0107; RADV 0016): the GDI frame limit's call outside the sink's lock, the swapchain's.
    echo "ntdll.prx descriptor names (hud, fork 0107):"
    strings -a "$out/prx/ntdll.prx" | grep -xE 'pw_wine_set_present_pace' | sort -u || echo "  (none)"
    echo "libvulkan.prx strings (RADV 0016):"
    strings -a "$out/prx/libvulkan.prx" 2>/dev/null | grep -xE 'PW_FPS_LIMIT' | sort -u || echo "  (none)"
    echo "ntdll.prx strings (Wine 1089-1096):"
    strings -a "$out/prx/ntdll.prx" | grep -E '^(PW_CHROMIUM_MEMORY|PW_PS5_GPU_REGION|WINE_PS5_HIGH_RESERVE_ELSEWHERE|PW_DATA_RESERVE_MB)$|^wine-ps5: the GPU driver.s device memory %p-%p' | sort -u || echo "  (none)"
    echo "wineserver.prx strings (Wine 1088):"
    strings -a "$out/prx/wineserver.prx" | grep -E '^wine-ps5: socket %s of %u bytes refused by the kernel' | sort -u | sed 's/^/server: /' || echo "  (none)"
    # PS5 PC Game Launcher 0.2.0-ps5steam.23 (fork 0079-0086, Wine 1126-1150): the new switches and messages of the Unix
    # modules - descriptor loans and directory watches (1126-1128), the suspend guard and return rewind (1132-1133), the
    # Windows threads' priority ceiling (1134), the window order (1148), small sections (1150), the translator's start over
    # (fork 0076/0079, wowprospero.prx).
    echo "wineserver.prx strings (Wine 1126-1128):"
    strings -a "$out/prx/wineserver.prx" | grep -E '^(PW_FD_LOANS|PW_PARK_LOCKED|PW_DIR_WATCH|PW_POLL_BUDGET_US|release_fd_loan)$|^wine-ps5: directory changes by %s' | sort -u | sed 's/^/server: /' || echo "  (none)"
    echo "ntdll.prx strings (Wine 1132-1133):"
    strings -a "$out/prx/ntdll.prx" | grep -E '^PW_SAFE_SUSPEND$|^wine-ps5: safe suspend on|^wine-ps5: the system call return rewind is off' | sort -u || echo "  (none)"
    echo "wineserver.prx strings (Wine 1134):"
    strings -a "$out/prx/wineserver.prx" | grep -E '^PW_THREAD_PRIORITY_CEILING$|^wine-ps5: thread priority ceiling on' | sort -u | sed 's/^/server: /' || echo "  (none)"
    echo "ntdll.prx strings (Wine 1150):"
    strings -a "$out/prx/ntdll.prx" | grep -E '^PW_SMALL_SECTIONS$|^wine-ps5: PW_SMALL_SECTIONS=1: small anonymous sections in %s memory' | sort -u || echo "  (none)"
    echo "wineserver.prx strings (Wine 1150):"
    strings -a "$out/prx/wineserver.prx" | grep -E '^pw_wineserver_section_callbacks$|^PW_CHILDREN$|^wine-ps5: a small section in direct memory refused to another process' | sort -u | sed 's/^/server: /' || echo "  (none)"
    echo "win32u.prx strings (Wine 1148):"
    strings -a "$out/prx/win32u.prx" | grep -E '^PW_WINDOW_ORDER$|^wine-ps5: PW_WINDOW_ORDER=0' | sort -u | sed 's/^/win32u: /' || echo "  (none)"
    # 0.2.0-ps5pcgl.38 (fork 0113, Wine 1266): fixed reservations beyond the title's space moved by one offset, opt-in.
    echo "ntdll.prx strings (Wine 1266):"
    strings -a "$out/prx/ntdll.prx" | grep -E '^PW_PS5_HIGH_RESERVE_SHIFT$' || fail "ntdll.prx lacks Wine 1266's switch"
    # 0.2.0-ps5pcgl.39 (Wine 1267): a web address opened through rundll32, explorer or cmd goes to the title.
    echo "ntdll.prx strings (Wine 1267):"
    strings -a "$out/prx/ntdll.prx" | grep -E '^fileprotocolhandler$|^wine-ps5: %s: a web address went to the title, as a program that started$' |
        sort -u | grep -c . | grep -qx 2 || fail "ntdll.prx lacks Wine 1267's command lines"
    # 0.2.0-ps5pcgl.39 (fork 0118, Wine 1270): crash reporters a game starts are completed, not handed the title.
    strings -a "$out/prx/ntdll.prx" | grep -x 'wine-ps5: helper: count=%u' > /dev/null || fail "ntdll.prx lacks Wine 1270's helper line"
    # 0.2.0-ps5pcgl.39 (fork 0122, Wine 1290-1292, experimental): kstuff-ng's SUD for a game that asks (PW_SUD), its CPU cores (PW_CPU_CORES).
    echo "ntdll.prx strings (Wine 1290, 1292):"
    strings -a "$out/prx/ntdll.prx" | grep -E '^PW_SUD$|^PW_CPU_CORES$|^wine-ps5: sud: asked, kstuff-ng with SUD answered the probe; libkernel code %#lx bytes$' |
        sort -u | grep -c . | grep -qx 3 || fail "ntdll.prx lacks Wine 1290/1292's switches"
    echo "wowprospero.prx strings (fork 0076, 0079):"
    strings -a "$out/prx/wowprospero.prx" | grep -oE '^PW_WOW_RETIRED_FLUSH$|retired_flushes=' | sort -u | sed 's/^/wow: /' || echo "  (none)"
    # PS5 PC Game Launcher 0.2.0-ps5steam.23 (children, PEERS C39, Wine 1155-1162): programs a game starts as processes
    # of their own on the title's server; every export the title or the loader looks up must be there. (grep without -q:
    # with pipefail, -q's early exit gives strings SIGPIPE and the check fails although the name is there.)
    echo "ntdll.prx strings (children, Wine 1155-1161):"
    strings -a "$out/prx/ntdll.prx" | grep -E '^(PW_CHILDREN|WINE_PS5_SERVER_FD|PW_CHILD=1|WINE_PS5_HEADLESS=1)$|^wine-ps5: (PW_CHILDREN=1: helper processes may run|server in the title.s main process, socket %d|syscall dispatcher slot: a jump of this process|program %08x \(%s\) runs as process %d|signals for started programs. threads go through the title)' | sort -u || echo "  (none)"
    for export in __wine_ps5_set_server_connected_hook __wine_ps5_set_spawn __wine_ps5_set_remote_kill \
                  __wine_ps5_set_thread_registry; do
        strings -a "$out/prx/ntdll.prx" | grep -x "$export" > /dev/null || fail "ntdll.prx does not export $export (children, Wine 1157/1160/1161)"
    done
    echo "win32u.prx strings (children, Wine 1158):"
    strings -a "$out/prx/win32u.prx" | grep -E '^WINE_PS5_HEADLESS$|^wine-ps5: headless helper process' | sort -u | sed 's/^/win32u: /' || echo "  (none)"
    strings -a "$out/prx/ntdll.prx" | grep -F 'PW_CEF_RESERVE ok=%u' > /dev/null ||
        fail "ntdll.prx lacks the CEF reservation result (Wine 1283)"
    # 0.2.0-ps5steam.29 (children, Wine 1230): a helper's free-area search ends (pw_children_rules.h).
    echo "ntdll.prx strings (children, Wine 1230):"
    strings -a "$out/prx/ntdll.prx" | grep -E '^helper process: the search for %p bytes ends after %u refused addresses' ||
        fail "ntdll.prx lacks a helper's free-area stop (Wine 1230)"
    # 0.2.0-ps5steam.30 (children, Wine 1231 and fork 0100): a helper's high area, its refused addresses counted, and
    # Wine's flexible fallback where its direct memory is refused (pw_children_rules.h, pw_wine_dmem_ps5.c).
    echo "ntdll.prx strings (children, Wine 1231, fallback):"
    strings -a "$out/prx/ntdll.prx" | grep -E "^helper process: the search for %p bytes found room at %p after %u refused addresses|^WINE_PS5_HELPER_FLEX_MIB$" | sort -u ||
        fail "ntdll.prx lacks a helper's free-area lines (Wine 1231)"
    # (grep without -q: with pipefail, -q's early exit fails strings with SIGPIPE)
    strings -a "$out/prx/ntdll.prx" | grep "^helper process: the search for %p bytes found room at %p after %u refused addresses" > /dev/null ||
        fail "ntdll.prx lacks Wine 1231's search line"
    strings -a "$out/prx/ntdll.prx" | grep -x "WINE_PS5_HELPER_FLEX_MIB" > /dev/null || fail "ntdll.prx lacks the helper's flexible fallback"
    strings -a "$out/prx/ntdll.prx" | grep -x "__wine_ps5_fallback_stats" > /dev/null ||
        fail "ntdll.prx does not export __wine_ps5_fallback_stats (fork 0100)"
    # 0.2.0-ps5steam.31 (children, Wine 1232): how helpers use the title's sections and descriptors - the server's
    # census version 2 and lines, a helper's counters and its "no descriptor came" line.
    echo "wineserver.prx / ntdll.prx strings (children, Wine 1232):"
    strings -a "$out/prx/wineserver.prx" | grep "^wine-ps5: program pid %d inherited %u handles" > /dev/null ||
        fail "wineserver.prx lacks Wine 1232's inherited-handles line"
    strings -a "$out/prx/wineserver.prx" | grep "^wine-ps5: a descriptor for program pid %d not sent" > /dev/null ||
        fail "wineserver.prx lacks Wine 1232's descriptor line"
    strings -a "$out/prx/ntdll.prx" | grep "^helper process: no descriptor came for handle %p type %u" > /dev/null ||
        fail "ntdll.prx lacks Wine 1232's descriptor line"
    strings -a "$out/prx/ntdll.prx" | grep "^wine-ps5: helper process: native WoW64 caps %#x" > /dev/null ||
        fail "ntdll.prx lacks Wine 1232's native WoW64 line"
    # 0.2.0-ps5steam.32 (children, Wine 1233): a helper takes the child loader's syscall instruction for native WoW64.
    strings -a "$out/prx/ntdll.prx" | grep "^wine-ps5: helper native caps: syscall gadget %#llx from %s" > /dev/null ||
        fail "ntdll.prx lacks Wine 1233's helper native caps line"
    strings -a "$out/prx/ntdll.prx" | grep -x "PW_CHILD_NATIVE_WOW64" > /dev/null || fail "ntdll.prx lacks Wine 1233's switch"
    strings -a "$out/prx/ntdll.prx" | grep -x "__wine_ps5_set_helper_syscall" > /dev/null ||
        fail "ntdll.prx does not export __wine_ps5_set_helper_syscall (Wine 1233)"
    for export in pw_wine_set_remote_kill pw_wineserver_children_census; do
        strings -a "$out/prx/wineserver.prx" | grep -x "$export" > /dev/null || fail "wineserver.prx does not export $export (children, Wine 1161/1162)"
    done
    echo "win32u.prx strings (Wine 1120):"
    strings -a "$out/prx/win32u.prx" | grep -xE 'AMD Radeon PlayStation 5 GPU' | sort -u | sed 's/^/win32u: /' || echo "  (none)"
    # PS5 PC Game Launcher 0.2.0-ps5steam.19 (base_layers, Wine 1083): the base layers read from PW_BASE_DIRS.
    echo "ntdll.prx strings (base layers, Wine 1083):"
    strings -a "$out/prx/ntdll.prx" | grep -E '^PW_BASE_DIRS$|wine-ps5: base layers=%u missing=%u refused=%u' | sort -u || echo "  (none)"
    echo "xinput1_3.prx strings (the sink's DualSense calls it looks up):"
    strings -a "$out/prx/xinput1_3.prx" | grep -E '^pw_wine_dualsense(_report)?$' || echo "  (none)"
    for arch in x86_64 i386; do
        echo "$arch-windows xinput1_3.dll / ntdll.dll strings (patches 0475, 0476):"
        strings -a "$out/pe/$arch-windows/xinput1_3.dll" 2>/dev/null | grep -E 'the controller is a DualSense' || echo "  (none)"
        # PS5 PC Game Launcher 0.2.0-ps5steam.19 (1081, pad_playstation): the same device as a DualShock 4.
        strings -a "$out/pe/$arch-windows/xinput1_3.dll" 2>/dev/null | grep -E 'the controller is a DualShock 4' || echo "  (none)"
        strings -a -el "$out/pe/$arch-windows/xinput1_3.dll" 2>/dev/null | grep -E '^PW_DUALSENSE_PAD$' || echo "  (none)"
        strings -a -el "$out/pe/$arch-windows/xinput1_3.dll" 2>/dev/null | grep -E '^(PW_DUALSENSE|\\Device\\PwDualSense|DualSense Wireless Controller)$' || echo "  (none)"
        strings -a "$out/pe/$arch-windows/ntdll.dll" 2>/dev/null | grep -E 'for the DualSense' || echo "  (none)"
        strings -a -el "$out/pe/$arch-windows/ntdll.dll" 2>/dev/null | grep -E '^PW_DUALSENSE$' || echo "  (none)"
        # PS5 PC Game Launcher 0.2.0-ps5steam.23 (PEERS 32, Wine 1138-1140): the Xbox HID gamepad (PW_XINPUT_HID),
        # Windows.Gaming.Input's arcade and flight sticks, dinput leaving the gamepad to the title's joystick.
        strings -a -el "$out/pe/$arch-windows/xinput1_3.dll" 2>/dev/null | grep -E '^(PW_XINPUT_HID|\\Device\\PwXusbHid)$' | sed 's/^/xinput-hid: /' || echo "  (none)"
        strings -a "$out/pe/$arch-windows/xinput1_3.dll" 2>/dev/null | grep -E "player 0's Xbox controller is also Windows' HID gamepad" || echo "  (none)"
        strings -a -el "$out/pe/$arch-windows/ntdll.dll" 2>/dev/null | grep -E '^PW_XINPUT_HID$' | sed 's/^/ntdll-xinput-hid: /' || echo "  (none)"
        strings -a "$out/pe/$arch-windows/windows.gaming.input.dll" 2>/dev/null | grep -oE 'Windows\.Gaming\.Input\.(ArcadeStick|FlightStick)$' | sort -u | sed 's/^/wgi: /' || echo "  (none)"
        strings -a "$out/pe/$arch-windows/dinput.dll" 2>/dev/null | grep -E "is the PS5 title's Xbox controller, a joystick already" | sed 's/^/dinput: /' || echo "  (none)"
        # 0.2.0-ps5steam.23 (Wine 1123): wined3d presents a front buffer drawn to on its Vulkan renderer.
        strings -a "$out/pe/$arch-windows/wined3d.dll" 2>/dev/null | grep -oE 'Failed to present the front buffer' | sort -u | sed 's/^/wined3d: /' || echo "  (none)"
        # 0.2.0-ps5steam.23 (Wine 1142-1144): PW_REAL_NETTABLES and the console's network from the title.
        { strings -a "$out/pe/$arch-windows/nsi.dll"; strings -a -el "$out/pe/$arch-windows/nsi.dll"; } 2>/dev/null | grep -xE 'PW_REAL_NETTABLES|WINE_PS5_NETCTL' | sort -u | sed 's/^/nsi: /' || echo "  (none)"
        { strings -a "$out/pe/$arch-windows/iphlpapi.dll"; strings -a -el "$out/pe/$arch-windows/iphlpapi.dll"; } 2>/dev/null | grep -xE 'PW_REAL_NETTABLES' | sort -u | sed 's/^/iphlpapi: /' || echo "  (none)"
        # Wine 1187: the TCP/UDP tables from the wineserver, the statistics from a source (PW_REAL_NETTABLES=1; that source is unavailable for now).
        strings -a "$out/pe/$arch-windows/nsi.dll" 2>/dev/null | grep -F 'NSI table %d asked for' > /dev/null && echo "nsi: 1187" || echo "  (no 1187)"
        # Wine 1191-1192: GE-Proton's source reader beside Wine's, chosen with PW_MEDIA_GE=1 (grep reads all input: pipefail).
        strings -a "$out/pe/$arch-windows/mfreadwrite.dll" 2>/dev/null | grep -F "PW_MEDIA_GE=1, GE-Proton's source reader selected" > /dev/null && echo "mfreadwrite: 1192" || echo "  (no 1192)"
        # 0.2.0-ps5steam.23 (Wine 1176-1184): the Color Space Converter (quartz), compressed ASF streams (qasf), the
        # DirectShow decoder's flush lock (winegstreamer PE), mfmediaengine's stream selection.
        strings -a -el "$out/pe/$arch-windows/quartz.dll" 2>/dev/null | grep -xE 'Color Space Converter' | sort -u | sed 's/^/quartz: /' || echo "  (none)"
        strings -a "$out/pe/$arch-windows/qasf.dll" 2>/dev/null | grep -oE 'Failed to set compressed delivery|the reader delivers all streams alike' | sort -u | sed 's/^/qasf: /' || echo "  (none)"
        strings -a "$out/pe/$arch-windows/winegstreamer.dll" 2>/dev/null | grep -oE 'transform\.transform_cs' | sort -u | sed 's/^/winegstreamer: /' || echo "  (none)"
        strings -a "$out/pe/$arch-windows/mfmediaengine.dll" 2>/dev/null | grep -oE 'Live stream selection' | sort -u | sed 's/^/mfmediaengine: /' || echo "  (none)"
    done
    echo "x86_64-windows/wow64win.dll (patch 0474): $(ls "$out/pe/x86_64-windows/wow64win.dll" 2>/dev/null || echo none)"
} > "$out/checks.txt"
if [[ $variant == patched ]]; then
    grep -qE ' [Tt] __wine_ps5_memory_budget$' "$out/checks.txt" || fail "ntdll lacks __wine_ps5_memory_budget"
    grep -q ' U sceKernelGetDirectMemorySize$' "$out/checks.txt" || fail "ntdll does not import sceKernelGetDirectMemorySize"
    grep -q 'wine: memory %llu MiB' "$out/checks.txt" || fail "ntdll.prx lacks patch 0603's message"
    for symbol in pw_wine_set_dualsense pw_wine_dualsense pw_wine_dualsense_output pw_wine_dualsense_report; do
        grep -qE " T $symbol\$" "$out/checks.txt" || fail "ntdll lacks $symbol (PC5 0004)"
    done
    [[ $(grep -cE '^pw_wine_dualsense(_report)?$' "$out/checks.txt") -eq 2 ]] || fail "xinput1_3.prx does not look up the DualSense"
    [[ $(grep -c 'the controller is a DualSense' "$out/checks.txt") -eq 2 ]] || fail "xinput1_3.dll lacks the DualSense (0475)"
    [[ $(grep -c 'the controller is a DualShock 4' "$out/checks.txt") -eq 2 ]] || fail "xinput1_3.dll lacks the DualShock 4 (1081)"
    [[ $(grep -c '^PW_DUALSENSE_PAD$' "$out/checks.txt") -eq 2 ]] || fail "xinput1_3.dll does not read PW_DUALSENSE_PAD (1081)"
    for symbol in pw_wine_pad_at pw_wine_set_pad_at pw_wine_set_rumble_at pw_wine_rumble_at pw_wine_pads_wanted; do
        grep -qE " T $symbol\$" "$out/checks.txt" || fail "ntdll lacks $symbol (players4, fork 0055)"
    done
    for symbol in pw_wine_set_menu pw_wine_menu pw_wine_menu_queries pw_wine_set_pad_at pw_wine_rumble_at pw_wine_pad_at \
                  pw_wine_set_rumble_at pw_wine_pads_wanted; do
        grep -qx "$symbol" "$out/checks.txt" || fail "ntdll lacks $symbol (overlay, fork 0056)"
    done
    if [[ -f $out/prx/libvulkan.prx ]]; then
        grep -qx 'pw_gpu_busy_ns' "$out/checks.txt" || fail "libvulkan.prx lacks pw_gpu_busy_ns (overlay, fork 0056)"
    fi
    for symbol in pw_wine_set_url_open pw_wine_open_url pw_wine_take_url pw_wine_url_stats; do
        grep -qx "$symbol" "$out/checks.txt" || fail "ntdll lacks $symbol (url_open, fork 0059)"
    done
    grep -q '^wine-ps5: winebrowser: the web address on %s went to the title' "$out/checks.txt" || fail "ntdll.prx lacks Wine 1084's message"
    grep -qx 'pw_wine_set_present_pace' "$out/checks.txt" || fail "ntdll lacks pw_wine_set_present_pace (hud, fork 0107)"
    if [[ -f $out/prx/libvulkan.prx ]]; then
        grep -qx 'pw_videoout_overlay' "$out/checks.txt" || fail "libvulkan.prx lacks pw_videoout_overlay (url_open, fork 0059)"
    fi
    if [[ -f $out/prx/libvulkan.prx ]]; then
        grep -qx 'pw_videoout_quiesce' "$out/checks.txt" || fail "libvulkan.prx lacks pw_videoout_quiesce (fork 0060)"
        grep -qx 'RADV_PS5_PS_WAVE64' "$out/checks.txt" || fail "libvulkan.prx lacks RADV_PS5_PS_WAVE64 (RADV 0011)"
        grep -qx 'RADV_PS5_SPLIT_TRANSFERS' "$out/checks.txt" || fail "libvulkan.prx lacks RADV_PS5_SPLIT_TRANSFERS (RADV 0013)"
        grep -qx 'RADV_PS5_HIDDEN_SWAPCHAIN' "$out/checks.txt" || fail "libvulkan.prx lacks RADV_PS5_HIDDEN_SWAPCHAIN (RADV 0014)"
        grep -qx 'RADV_PS5_MOVIE_TAKEOVER' "$out/checks.txt" || fail "libvulkan.prx lacks RADV_PS5_MOVIE_TAKEOVER (RADV 0015)"
        grep -qx 'PW_FPS_LIMIT' "$out/checks.txt" || fail "libvulkan.prx lacks PW_FPS_LIMIT (RADV 0016)"
    fi
    for name in PW_CHROMIUM_MEMORY PW_PS5_GPU_REGION WINE_PS5_HIGH_RESERVE_ELSEWHERE PW_DATA_RESERVE_MB; do
        grep -qx "$name" "$out/checks.txt" || fail "ntdll.prx does not read $name (Wine 1089-1096)"
    done
    grep -q "^wine-ps5: the GPU driver.s device memory" "$out/checks.txt" || fail "ntdll.prx lacks Wine 1094's message"
    grep -q '^server: wine-ps5: socket %s of %u bytes refused by the kernel' "$out/checks.txt" || fail "wineserver.prx lacks Wine 1088's message"
    # PS5 PC Game Launcher 0.2.0-ps5steam.23 (fork 0074-0087): the new patches' switches, messages and markers.
    for name in PW_FD_LOANS PW_PARK_LOCKED PW_DIR_WATCH PW_POLL_BUDGET_US release_fd_loan; do
        grep -qx "server: $name" "$out/checks.txt" || fail "wineserver.prx lacks $name (Wine 1126-1128)"
    done
    grep -q '^server: wine-ps5: directory changes by %s' "$out/checks.txt" || fail "wineserver.prx lacks Wine 1128's message"
    grep -qx 'PW_SAFE_SUSPEND' "$out/checks.txt" || fail "ntdll.prx does not read PW_SAFE_SUSPEND (Wine 1132-1133)"
    grep -q '^wine-ps5: safe suspend on' "$out/checks.txt" || fail "ntdll.prx lacks Wine 1132's message"
    grep -q '^wine-ps5: the system call return rewind is off' "$out/checks.txt" || fail "ntdll.prx lacks Wine 1133's message"
    grep -qx 'server: PW_THREAD_PRIORITY_CEILING' "$out/checks.txt" || fail "wineserver.prx does not read PW_THREAD_PRIORITY_CEILING (Wine 1134)"
    grep -q '^server: wine-ps5: thread priority ceiling on' "$out/checks.txt" || fail "wineserver.prx lacks Wine 1134's message"
    grep -qx 'PW_SMALL_SECTIONS' "$out/checks.txt" || fail "ntdll.prx does not read PW_SMALL_SECTIONS (Wine 1150)"
    grep -q '^wine-ps5: PW_SMALL_SECTIONS=1: small anonymous sections in' "$out/checks.txt" || fail "ntdll.prx lacks Wine 1150's message"
    grep -qx 'server: pw_wineserver_section_callbacks' "$out/checks.txt" || fail "wineserver.prx does not export pw_wineserver_section_callbacks (Wine 1150)"
    grep -q '^server: wine-ps5: a small section in direct memory refused' "$out/checks.txt" || fail "wineserver.prx lacks Wine 1150's message"
    grep -qx 'win32u: PW_WINDOW_ORDER' "$out/checks.txt" || fail "win32u.prx does not read PW_WINDOW_ORDER (Wine 1148)"
    grep -qx 'wow: PW_WOW_RETIRED_FLUSH' "$out/checks.txt" || fail "wowprospero.prx does not read PW_WOW_RETIRED_FLUSH (fork 0079)"
    grep -qx 'wow: retired_flushes=' "$out/checks.txt" || fail "wowprospero.prx's cache report lacks retired_flushes (fork 0076)"
    grep -qx 'win32u: AMD Radeon PlayStation 5 GPU' "$out/checks.txt" || fail "win32u.prx lacks the GPU's name (Wine 1120)"
    grep -qx 'PW_BASE_DIRS' "$out/checks.txt" || fail "ntdll.prx does not read PW_BASE_DIRS (base_layers, Wine 1083)"
    grep -q 'wine-ps5: base layers=%u missing=%u refused=%u' "$out/checks.txt" || fail "ntdll.prx lacks Wine 1083's message"
    [[ $(grep -c 'for the DualSense' "$out/checks.txt") -eq 2 ]] || fail "ntdll.dll does not load xinput1_3 (0476)"
    [[ -f $out/pe/x86_64-windows/wow64win.dll ]] || fail "no wow64win.dll (0474)"
    [[ $(grep -c '^xinput-hid: ' "$out/checks.txt") -eq 4 ]] || fail "xinput1_3.dll lacks the Xbox HID gamepad (Wine 1139)"
    [[ $(grep -c "player 0's Xbox controller is also Windows' HID gamepad" "$out/checks.txt") -eq 2 ]] || fail "xinput1_3.dll lacks Wine 1139's message"
    [[ $(grep -c '^ntdll-xinput-hid: PW_XINPUT_HID$' "$out/checks.txt") -eq 2 ]] || fail "ntdll.dll does not load xinput1_3 for PW_XINPUT_HID (Wine 1139)"
    [[ $(grep -c '^wgi: Windows.Gaming.Input.\(ArcadeStick\|FlightStick\)$' "$out/checks.txt") -eq 4 ]] || fail "windows.gaming.input.dll does not register ArcadeStick/FlightStick (Wine 1138)"
    [[ $(grep -c '^wined3d: Failed to present the front buffer$' "$out/checks.txt") -eq 2 ]] || fail "wined3d.dll lacks Wine 1123"
    [[ $(grep -c '^nsi: PW_REAL_NETTABLES$' "$out/checks.txt") -eq 2 ]] || fail "nsi.dll does not read PW_REAL_NETTABLES (Wine 1142)"
    [[ $(grep -c '^nsi: WINE_PS5_NETCTL$' "$out/checks.txt") -eq 2 ]] || fail "nsi.dll does not read WINE_PS5_NETCTL (Wine 1142)"
    [[ $(grep -c '^iphlpapi: PW_REAL_NETTABLES$' "$out/checks.txt") -eq 2 ]] || fail "iphlpapi.dll does not read PW_REAL_NETTABLES (Wine 1143-1144)"
    [[ $(grep -c '^nsi: 1187$' "$out/checks.txt") -eq 2 ]] || fail "nsi.dll has no TCP/UDP table source plumbing (Wine 1187)"
    [[ $(grep -c '^mfreadwrite: 1192$' "$out/checks.txt") -eq 2 ]] || fail "mfreadwrite.dll lacks GE-Proton's source reader (Wine 1191-1192)"
    [[ $(grep -c '^quartz: Color Space Converter$' "$out/checks.txt") -eq 2 ]] || fail "quartz.dll lacks the Color Space Converter (Wine 1177)"
    [[ $(grep -c '^qasf: ' "$out/checks.txt") -eq 4 ]] || fail "qasf.dll lacks compressed ASF streams (Wine 1180)"
    [[ $(grep -c '^winegstreamer: transform.transform_cs$' "$out/checks.txt") -eq 2 ]] || fail "winegstreamer.dll lacks Wine 1176"
    [[ $(grep -c '^mfmediaengine: Live stream selection$' "$out/checks.txt") -eq 2 ]] || fail "mfmediaengine.dll lacks Wine 1184"
    # Media (0006-0008): both PRX linked and clean in build_wine_ps5.sh's own report (nothing unresolved, no
    # symbol only the title or WebKit binds, no raw syscall); the PE winegstreamer.dll of both architectures.
    # dnsapi (0014): the PE module of both architectures, with 0919's ERROR_NOT_SUPPORTED path.
    for module in winedmo winegstreamer; do [[ -f $out/prx/$module.prx ]] || fail "no $module.prx (0006)"; done
    python3 - "$out/report.json" > "$out/prx-media.txt" <<'PY' || fail "winedmo/winegstreamer PRX report not clean"
import json, sys
modules = json.load(open(sys.argv[1]))["prx"]["modules"]
bad = 0
for name in ("winedmo", "winegstreamer"):
    m = modules.get(name) or {}
    lists = {k: m.get(k) for k in ("unresolved", "errors", "title_unbound", "webkit_unbound", "raw_syscalls")}
    print(name, "built" if m.get("built") else "NOT BUILT", " ".join(f"{k}={','.join(v) if v else 'none'}" for k, v in lists.items()),
          "needed=" + ",".join(m.get("needed") or []), "data_imports=" + ",".join(m.get("data_imports") or []))
    bad |= not m.get("built") or any(v is None or v for v in lists.values())
sys.exit(1 if bad else 0)
PY
    for arch in i386 x86_64; do
        [[ -f $out/pe/$arch-windows/winegstreamer.dll ]] || fail "no $arch winegstreamer.dll"
        [[ -f $out/pe/$arch-windows/wintrust.dll ]] || fail "no $arch wintrust.dll (0186)"
        [[ -f $out/pe/$arch-windows/dnsapi.dll ]] || fail "no $arch dnsapi.dll (0014)"
        # PS5 PC Game Launcher 0.2.0-ps5steam.21 (fork 0061-0070): the PE modules the new Wine patches change.
        for module in iphlpapi msvcp80 msvcp90 dbghelp quartz colorcnv msvproc mfplat mfreadwrite mf \
                      d3dx9_24 d3dx9_25 d3dx9_26 d3dx9_27 d3dx9_28 d3dx9_29 d3dx9_30 d3dx9_31 d3dx9_32 d3dx9_33 \
                      d3dx9_34 d3dx9_35 d3dx9_36 d3dx9_37 d3dx9_38 d3dx9_39 d3dx9_40 d3dx9_41 d3dx9_42 d3dx9_43; do
            [[ -f $out/pe/$arch-windows/$module.dll ]] || fail "no $arch $module.dll (fork 0061-0070)"
        done
        # 0.2.0-ps5steam.23 (fork 0087, Wine 1175-1184): DirectShow / Media Foundation modules now built and shipped.
        for module in amstream qasf mfmediaengine; do
            [[ -f $out/pe/$arch-windows/$module.dll ]] || fail "no $arch $module.dll (fork 0087)"
        done
        [[ $(strings -a "$out/pe/$arch-windows/amd_ags_x64.dll" | grep -c 'PlayStation 5 GPU') -gt 0 ]] ||
            fail "no $arch amd_ags_x64.dll with Wine 1121"
    done
    # What the new Wine patches change with __PROSPERO__ undefined (a host
    # Wine, the one that writes the prefix template): unifdef of each file a
    # new patch touches, after the whole series, against the same file after
    # the control series.
    base=$(mktemp -d) host_effect=0
    mkdir -p "$base/series-control"
    git -C "$root" archive "$PW_COMMIT" wine/patches | tar -x -C "$base/series-control"
    new=$(git -C "$root" diff --name-only --diff-filter=A "$PW_COMMIT" HEAD -- wine/patches)
    files=$(for p in $new; do sed -n 's|^diff --git a/\([^ ]*\) .*|\1|p' "$root/$p"; done | sort -u)
    : > "$out/host-effect.txt"
    for f in $files; do
        for side in control patched; do
            if [[ $side == control ]]; then dir=$base/series-control/wine/patches; else dir=$root/wine/patches; fi
            mkdir -p "$base/$side/$(dirname "$f")"
            # A file a new patch creates is not there before it (git apply
            # makes it), and compares as empty where no patch makes it.
            git -C /work/wine-source show "$WINE_COMMIT:$f" > "$base/$side/$f" 2>/dev/null || rm -f "$base/$side/$f"
            for p in $(cd "$dir" && ls | LC_ALL=C sort); do
                # A patch names its file in a "diff --git" line, or only in "--- a/" (0670 has no
                # git header): either way it is applied here (0.2.0-ps5steam.6: 0921 is the first
                # new patch on ps5drv.c, which 0670 changes).
                if grep -q -e "^diff --git a/$f " -e "^--- a/$f\$" -e "^--- a/$f	" "$dir/$p"; then
                    (cd "$base/$side" && git apply --include="$f" "$dir/$p") || fail "host-effect: $p on $f"
                fi
            done
            [[ -f $base/$side/$f ]] || : > "$base/$side/$f"
            # unifdef reads C (sources, headers, makefile templates); configure and the like (0.2.0-ps5steam.15: the new
            # xlive and amd_ags_x64 modules) are compared as they are.
            # unifdef exits 2 on a file it cannot parse (a .spec's apostrophes): that one is compared as it is.
            case $f in
            *.c|*.h|*.in|*.idl) unifdef -U__PROSPERO__ -o "$base/$side/$f.host" "$base/$side/$f" 2>/dev/null ||
                                    [[ $? -eq 1 ]] || cp "$base/$side/$f" "$base/$side/$f.host" ;;
            *) cp "$base/$side/$f" "$base/$side/$f.host" ;;
            esac
            # unifdef leaves a blank line where a block was and turns a
            # surviving #elif into "#if  ": compare tokens, not layout.
            sed -E 's/[[:space:]]+/ /g; s/ $//' "$base/$side/$f.host" | { grep -v '^ *$' || true; } > "$base/$side/$f.tokens"
        done
        if cmp -s "$base/control/$f.tokens" "$base/patched/$f.tokens"; then
            echo "$f: identical without __PROSPERO__ (ignoring whitespace and blank lines)" >> "$out/host-effect.txt"
        else
            echo "$f: DIFFERS without __PROSPERO__" >> "$out/host-effect.txt"
            diff -u "$base/control/$f.tokens" "$base/patched/$f.tokens" >> "$out/host-effect.txt" || true
            host_effect=1
        fi
        diff -u "$base/control/$f.host" "$base/patched/$f.host" > "$out/host-effect-$(basename "$f").diff" || true
        cmp -s "$base/control/$f" "$base/patched/$f" && fail "host-effect: the new patches do not change $f"
    done
    rm -rf "$base"
    # A host Wine (the template's) would change: see what in the prefix
    # (docs/RUNTIME_BUILD.md D12/D13) before keeping the template's files.
    [[ $host_effect -eq 0 ]] || echo "build-wine-ps5: WARNING: the new Wine patches change a host build; check host-effect.txt against the template (D13)" >&2
    # Upstream's host tests of the change: the helper with kernel stubs and
    # the patched Wine queries with Windows' field conversion.
    make -C "$root" -s CC=clang-18 build/host/test_pw_wine_dmem_ps5 > "$out/host_tests.log" 2>&1 || fail "test_pw_wine_dmem_ps5 did not build"
    "$root/build/host/test_pw_wine_dmem_ps5" >> "$out/host_tests.log" 2>&1 || fail "test_pw_wine_dmem_ps5 failed"
    (cd "$root" && PROSPERO_WINE_SOURCE=/work/wine-source CC=clang-18 python3 tests/test_build_wine_ps5.py) \
        >> "$out/host_tests.log" 2>&1 || fail "tests/test_build_wine_ps5.py failed"
    grep -q "wine memory status integration passed" "$out/host_tests.log" || fail "the Wine memory status integration did not run"
    # PC5 0004's host tests: the DualSense's reports, the sink's DualSense,
    # the title's state and (PS5Steam 0005) light bar and trigger effects.
    for test in test_pw_dualsense test_pw_wine_sink test_pw_wine_display test_pw_pad_ps5; do
        make -C "$root" -s CC=clang-18 "build/host/$test" >> "$out/host_tests.log" 2>&1 || fail "$test did not build"
        "$root/build/host/$test" >> "$out/host_tests.log" 2>&1 || fail "$test failed"
    done
    # PS5 PC Game Launcher 0.2.0-ps5steam.21 (fork 0061-0071): the new Wine patches' rules on the host, and the
    # harnesses that compile the patched functions out of the patches.
    for test in test_pw_net test_pw_wine_vm test_pw_wine_dmem test_pw_disk_space test_pw_wine_cwd test_pw_wine_compat \
                test_pw_ntdll_query test_pw_desktop_send test_pw_console_nowin test_pw_fx_function test_pw_tls_keep \
                test_pw_debug_regs test_pw_wine_dl test_pw_media_rules \
                test_pw_wine_d3d_config test_pw_fd_loans test_pw_suspend_guard test_pw_thread_priority test_pw_wine_heap \
                test_pw_mapvk test_pw_xinput_hid test_pw_hid_ps5 test_pw_netctl test_pw_netctl_ps5 test_pw_nettables test_pw_screen_layout \
                test_pw_small_sections test_pw_wine_sections test_pw_wine_dmem_sections test_pw_media_ge \
                test_pw_cef_budget test_pw_children_rules test_pw_children test_pw_wine_threads test_pw_children_allow test_pw_children_wire \
                test_pw_children_budget test_pw_children_kernel test_pw_children_dmem test_pw_children_log test_pw_url_cmd test_pw_handoff_helper test_pw_dir_name_index test_pw_sud; do
        make -C "$root" -s CC=clang-18 "build/host/$test" >> "$out/host_tests.log" 2>&1 || fail "$test did not build"
        "$root/build/host/$test" >> "$out/host_tests.log" 2>&1 || fail "$test failed"
    done
    for test in test_wine_bsd_control_messages test_wine_sndbuf_zero test_wine_adapters_without_dns \
                test_wine_sock_buffer_halving test_wine_gpu_identity; do
        (cd "$root" && CC=clang-18 python3 "tests/$test.py") >> "$out/host_tests.log" 2>&1 || fail "tests/$test.py failed"
    done
fi
(cd "$out" && sha256sum prx/*.prx prx/*.prx.elf $(ls pe/*-windows/*.dll 2>/dev/null) > SHA256SUMS)
write_receipt > "$out/PROVENANCE.txt"
log "$variant: ntdll.prx $(sha256sum "$out/prx/ntdll.prx" | cut -c1-64)"
