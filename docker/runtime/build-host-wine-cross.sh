#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# PS5Steam - prospero-win's host Wine, cross-built for x86-64 Linux on the
# native architecture (docker/runtime/Dockerfile.winecross). Same steps as
# prospero-win tools/build_host_wine.sh at PW_COMMIT - the pinned revision,
# the series from build_wine_ps5.sh --check-patches applied in order, the
# staged Vulkan/clock/menu/input sources, configure --prefix=/usr
# --enable-archs=i386,x86_64 --disable-tests, stripped install - with three
# differences, all on the build machine's side:
#   - the Wine tools (winebuild, widl, ...) are built natively first and the
#     tree is configured --host=x86_64-linux-gnu --with-wine-tools=...;
#   - no X11/FreeType for the x86-64 Unix side (the template is made headless,
#     the console brings its own FreeType); pkg-config is off so no arm64
#     library is picked up;
#   - the result is installed in /work/wine-cross/install and marked done for
#     build-template.sh (WINE_INSTALL), which runs it in the amd64 container.
# Resumable: the native tools and the cross build trees stay in /work.
set -eu

fail() { echo "build-host-wine-cross: $*" >&2; exit 1; }
stage() { printf '%s %s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$*" | tee -a /out/progress.log; }
: "${PW_REPOSITORY:?}" "${PW_COMMIT:?}" "${WINE_REPOSITORY:?}" "${WINE_COMMIT:?}"
JOBS=${JOBS:-10}
mkdir -p /out /work

fetch() { # fetch DIR REPOSITORY COMMIT
    dir=$1 repo=$2 commit=$3
    if [ "$(git -C "$dir" rev-parse HEAD 2>/dev/null || true)" = "$commit" ]; then return 0; fi
    rm -rf "$dir"; git init -q "$dir"
    git -C "$dir" fetch -q --depth 1 "$repo" "$commit" || fail "cannot fetch $commit from $repo"
    git -C "$dir" checkout -q --detach FETCH_HEAD
    [ "$(git -C "$dir" rev-parse HEAD)" = "$commit" ] || fail "$repo: fetched commit is not $commit"
}

pw=/work/prospero-win
stage "cross: fetch prospero-win $PW_COMMIT and wine $WINE_COMMIT"
fetch "$pw" "$PW_REPOSITORY" "$PW_COMMIT"
fetch /work/wine-source "$WINE_REPOSITORY" "$WINE_COMMIT"
[ "$(sed -n 's/^WINE_COMMIT=//p' "$pw/tools/build_wine_ps5.sh")" = "$WINE_COMMIT" ] || fail "Wine pin differs"

work=/work/wine-cross
done_mark="$PW_COMMIT $WINE_COMMIT cross"
if [ "$(cat "$work/.ps5steam-done" 2>/dev/null)" = "$done_mark" ] && [ -x "$work/install/usr/bin/wine" ]; then
    stage "cross: already built"; exit 0
fi
mkdir -p "$work"
ordered=$(sh "$pw/tools/build_wine_ps5.sh" --check-patches) || fail "the patch series is not well-formed"
tree=$work/source
[ -d "$tree/.git" ] || git clone -q --shared --no-checkout /work/wine-source "$tree"
git -C "$tree" checkout -q --force "$WINE_COMMIT"
git -C "$tree" clean -q -fdx
for patch in $ordered; do
    git -C "$tree" apply --index "$pw/wine/patches/$patch" || fail "patch does not apply: $patch"
done
python3 "$pw/tools/stage_vk_batch.py" --source "$tree" --repo "$pw" > /dev/null || fail "cannot stage Vulkan runtime"
# What tools/build_host_wine.sh of PW_COMMIT stages (v0.2.0: clock and input
# ABIs; later revisions also stage the title-menu ABI).
cp "$pw/wine/ps5/time/pw_qpc_clock.h" "$tree/dlls/ntdll/pw_qpc_clock.h"
cp "$pw/wine/ps5/input/pw_key_shared.h" "$tree/dlls/win32u/pw_key_shared.h"
if grep -q pw_title_menu.h "$pw/tools/build_host_wine.sh"; then
    cp "$pw/wine/ps5/menu/pw_title_menu.h" "$tree/dlls/ntdll/pw_title_menu.h"
fi
patches_sha=$(for patch in $ordered; do cat "$pw/wine/patches/$patch"; done | sha256sum | cut -c1-64)

tools=$work/tools
if [ ! -x "$tools/tools/winebuild/winebuild" ] || [ "$(cat "$tools/.stamp" 2>/dev/null)" != "$patches_sha" ]; then
    stage "cross: native Wine tools"
    rm -rf "$tools"; mkdir -p "$tools"
    (cd "$tools" && "$tree/configure" --enable-archs=none --without-x --without-freetype --disable-tests \
        > configure.log 2>&1) || { tail -20 "$tools/configure.log" >&2; fail "tools configure"; }
    make -C "$tools" -j"$JOBS" __tooldeps__ > "$tools/make.log" 2>&1 || { tail -30 "$tools/make.log" >&2; fail "tools make"; }
    echo "$patches_sha" > "$tools/.stamp"
fi
# wrc and winebuild look for nls/locale.nls beside their build tree (an
# in-tree build has it): give the out-of-tree tools the source's copy.
mkdir -p "$tools/nls"
cp "$tree/nls/locale.nls" "$tools/nls/locale.nls"

build=$work/build
args="--prefix=/usr --enable-archs=i386,x86_64 --disable-tests --host=x86_64-linux-gnu --with-wine-tools=$tools --without-x --without-freetype"
stamp=$(printf '%s\n%s\n%s\n' "$WINE_COMMIT" "$args" "$patches_sha" | sha256sum | cut -c1-64)
if [ ! -f "$build/Makefile" ] || [ "$(cat "$build/.stamp" 2>/dev/null)" != "$stamp" ]; then
    stage "cross: configure"
    rm -rf "$build"; mkdir -p "$build"
    # shellcheck disable=SC2086
    (cd "$build" && PKG_CONFIG=false "$tree/configure" $args > "$work/configure.log" 2>&1) ||
        { tail -30 "$work/configure.log" >&2; fail "configure"; }
    echo "$stamp" > "$build/.stamp"
fi
grep -E "^configure: (WARNING|OpenGL|Vulkan)|won't be supported" "$work/configure.log" > /out/cross-configure-warnings.txt || true
stage "cross: make -j$JOBS (log $work/make.log)"
make -C "$build" -j"$JOBS" > "$work/make.log" 2>&1 || { tail -40 "$work/make.log" >&2; fail "make"; }

stage "cross: install and strip"
install=$work/install
rm -rf "$install"
make -C "$build" install DESTDIR="$install" > "$work/install.log" 2>&1 || { tail -20 "$work/install.log" >&2; fail "install"; }
lib=$install/usr/lib/wine
find "$lib/i386-windows" -type f -exec i686-w64-mingw32-strip -s {} + 2>/dev/null || true
find "$lib/x86_64-windows" -type f -exec x86_64-w64-mingw32-strip -s {} + 2>/dev/null || true
find "$lib/x86_64-unix" "$install/usr/bin" -type f -exec x86_64-linux-gnu-strip --strip-unneeded {} + 2>/dev/null || true
file "$install/usr/bin/wine" | grep -q "x86-64" || fail "the installed wine is not an x86-64 program"
{
    echo "wine: $WINE_REPOSITORY $WINE_COMMIT, $(echo "$ordered" | wc -l) patches (sha256 of the series $patches_sha)"
    echo "prospero-win: $PW_REPOSITORY $PW_COMMIT"
    echo "configure: $args"
    echo "packages:"; dpkg-query -W -f '  ${Package} ${Version}\n' gcc-mingw-w64-i686 gcc-mingw-w64-x86-64 \
        binutils-mingw-w64-x86-64 gcc-x86-64-linux-gnu libc6-dev-amd64-cross
    echo "installed: $(du -sh "$install" | cut -f1)"
} > /out/WINE-PROVENANCE.txt
echo "$done_mark" > "$work/.ps5steam-done"
stage "cross: done ($(du -sh "$install" | cut -f1))"
