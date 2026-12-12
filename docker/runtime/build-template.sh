#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# PS5Steam - build the prospero-win host Wine and the Wine prefix template
# inside the linux/amd64 container (docker/runtime/Dockerfile.wine).
#
# Driven by scripts/runtime_build.py template; every stage is resumable:
#   1. fetch prospero-win at PW_COMMIT and Wine at WINE_COMMIT (shallow, by
#      commit id, verified) into the work volume /work;
#   2. run upstream tools/build_host_wine.sh unchanged (it keeps its build
#      tree between runs when the configure stamp matches, so an interrupted
#      make continues where it stopped);
#   3. make the template prefix as the user "prospero" (make_template.py);
#   4. export template zip, template.json, SHA256SUMS and PROVENANCE.txt to
#      /out (a bind mount of .toolchain/runtime/template/<version>).
#
# Inputs (environment, set by runtime_build.py): PW_REPOSITORY, PW_COMMIT,
# WINE_REPOSITORY, WINE_COMMIT, TEMPLATE_VERSION, DXVK_ARCHIVE, DXVK_VERSION,
# RELEASE_ZIP, JOBS, WINE_BUILD. Read-only downloads are mounted at /downloads.
#
# WINE_BUILD=upstream (default) builds Wine here with tools/build_host_wine.sh
# (step 2); WINE_BUILD=cross skips step 2 and uses the Wine that
# build-host-wine-cross.sh + build-host-dbt.sh made in the same work volume
# on the native architecture (/work/wine-cross/install).
#
# Since runtime 0.2.0-ps5steam.4: TEMPLATE_REGISTRIES (space-separated file
# names under /scripts, e.g. prefix-media.reg prefix-dotnet.reg) are merged
# into system.reg and the tree mounted at /overlay (read-only; VKD3D-Proton,
# winegstreamer.dll, Microsoft.NET) is copied into the prefix
# (make_template.py --overlay/--registry). runtime_build.py template-overlay
# makes the same template from the previous template's files without wineboot.
set -eu

fail() { echo "build-template: $*" >&2; exit 1; }
stage() { printf '%s %s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$*" | tee -a /out/progress.log; }

: "${PW_REPOSITORY:?}" "${PW_COMMIT:?}" "${WINE_REPOSITORY:?}" "${WINE_COMMIT:?}"
: "${TEMPLATE_VERSION:?}" "${DXVK_ARCHIVE:?}" "${DXVK_VERSION:?}" "${RELEASE_ZIP:?}"
JOBS=${JOBS:-6}
mkdir -p /out /work

fetch() { # fetch DIR REPOSITORY COMMIT
    dir=$1 repo=$2 commit=$3
    if [ "$(git -C "$dir" rev-parse HEAD 2>/dev/null || true)" = "$commit" ]; then return 0; fi
    rm -rf "$dir"; git init -q "$dir"
    git -C "$dir" fetch -q --depth 1 "$repo" "$commit" || fail "cannot fetch $commit from $repo"
    git -C "$dir" checkout -q --detach FETCH_HEAD
    [ "$(git -C "$dir" rev-parse HEAD)" = "$commit" ] || fail "$repo: fetched commit is not $commit"
}

stage "fetch prospero-win $PW_COMMIT"
fetch /work/prospero-win "$PW_REPOSITORY" "$PW_COMMIT"
pinned=$(sed -n 's/^WINE_COMMIT=//p' /work/prospero-win/tools/build_wine_ps5.sh)
[ "$pinned" = "$WINE_COMMIT" ] || fail "prospero-win pins Wine $pinned, expected $WINE_COMMIT"
stage "fetch wine $WINE_COMMIT"
fetch /work/wine-source "$WINE_REPOSITORY" "$WINE_COMMIT"

WINE_BUILD=${WINE_BUILD:-upstream}
if [ "$WINE_BUILD" = cross ]; then
    wine=/work/wine-cross/install/usr/bin/wine
    [ "$(cat /work/wine-cross/.ps5steam-done 2>/dev/null)" = "$PW_COMMIT $WINE_COMMIT cross" ] && [ -x "$wine" ] ||
        fail "no cross-built Wine for $PW_COMMIT $WINE_COMMIT (runtime_build.py template runs it first)"
    [ -f /work/wine-cross/install/.ps5steam-dbt ] || fail "the cross-built Wine has no DBT (build-host-dbt.sh)"
elif [ "$WINE_BUILD" = upstream ]; then
    wine=/work/wine-host/install/usr/bin/wine
else
    fail "WINE_BUILD must be upstream or cross"
fi
if [ "$WINE_BUILD" = upstream ] && { [ ! -x "$wine" ] || [ "$(cat /work/wine-host/.ps5steam-done 2>/dev/null)" != "$PW_COMMIT $WINE_COMMIT" ]; }; then
    stage "build host wine (jobs $JOBS); log /work/wine-host/make.log"
    rm -f /work/wine-host/.ps5steam-done
    sh /work/prospero-win/tools/build_host_wine.sh --source /work/wine-source --work /work/wine-host --jobs "$JOBS" \
        > /out/build_host_wine.log 2>&1 || { tail -40 /out/build_host_wine.log >&2; tail -60 /work/wine-host/make.log >&2 2>/dev/null; fail "host wine build failed"; }
    echo "$PW_COMMIT $WINE_COMMIT" > /work/wine-host/.ps5steam-done
fi
stage "host wine: $("$wine" --version)"
[ "${STOP_AFTER:-}" != wine ] || { stage "stop after wine"; exit 0; }

stage "make template prefix $TEMPLATE_VERSION"
extra=""
[ ! -d /overlay ] || extra="--overlay /overlay"
for reg in ${TEMPLATE_REGISTRIES:-}; do
    [ -f "/scripts/$reg" ] || fail "no registry fragment /scripts/$reg"
    extra="$extra --registry /scripts/$reg"
done
rm -rf /work/template; mkdir -p /work/template; chown prospero:prospero /work/template
runuser -u prospero -- env -i PATH="$PATH" LANG=C.UTF-8 HOME=/home/prospero USER=prospero LOGNAME=prospero \
    python3 /scripts/make_template.py prefix --wine "$wine" --release-zip "/downloads/$RELEASE_ZIP" \
    --dxvk "/downloads/$DXVK_ARCHIVE" --dxvk-version "$DXVK_VERSION" --out /work/template/prefix $extra \
    > /out/make_template.log 2>&1 || { tail -40 /out/make_template.log >&2; fail "template prefix failed"; }

stage "export template"
python3 /scripts/make_template.py export --prefix /work/template/prefix --version "$TEMPLATE_VERSION" \
    --wine-commit "$WINE_COMMIT" --pw-commit "$PW_COMMIT" --dxvk-version "$DXVK_VERSION" --out /out \
    >> /out/make_template.log 2>&1 || { tail -40 /out/make_template.log >&2; fail "template export failed"; }
{
    echo "image: ps5steam-runtime-wine (docker/runtime/Dockerfile.wine)"
    echo "wine build: $WINE_BUILD"
    [ "$WINE_BUILD" != cross ] || { echo "cross-built Wine:"; sed 's/^/  /' /out/WINE-PROVENANCE.txt; }
    echo "prospero-win: $PW_REPOSITORY $PW_COMMIT"
    echo "wine: $WINE_REPOSITORY $WINE_COMMIT ($("$wine" --version))"
    echo "dxvk: $DXVK_VERSION ($DXVK_ARCHIVE)"
    echo "release: $RELEASE_ZIP"
    echo "patches: $(sh /work/prospero-win/tools/build_wine_ps5.sh --check-patches | wc -l) (prospero-win wine/patches)"
    echo "packages (this container):"; dpkg-query -W -f '  ${Package} ${Version}\n' gcc-mingw-w64-i686 gcc-mingw-w64-x86-64 binutils-mingw-w64-x86-64 gcc libfreetype-dev libx11-dev
} > /out/PROVENANCE.txt
stage "done"
