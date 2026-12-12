#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# PS5Steam - builds the RADV release archive for the --gpu native flavour
# inside the pinned container (docker/radv/Dockerfile). Driven by
# scripts/radv_build.py; never run on the Mac directly.
#
# Steps follow PS5_Vulkan f410e67 tools/setup-native-dependencies.sh and
# tools/build-radv.sh ("release" variant), re-implemented here so that every
# pin comes from our lock (third_party/radv/UPSTREAM.json) instead of the
# upstream scripts' own constants:
#   1. fetch PS5_Vulkan, PS5_Mesa and PS5_PayloadSDK at exact commits;
#   2. install the SDK fork (upstream v0.42 zip + fork headers +
#      libps5platform.a) with the fork's platform/tools/setup-sdk.sh;
#   3. build Mesa's host tools mesa_clc and vtn_bindgen2 (LLVM 18);
#   4. cross-build src/amd/vulkan/libvulkan_radeon.a with prospero-clang
#      (meson cross file from PS5_Vulkan tooling/radv/ps5-cross.ini);
#   5. fetch the Linux clang_rt builtins (Ubuntu deb, sha256 pinned);
#   6. export archive, headers, platform library, link inputs, PROVENANCE
#      and SHA256SUMS into /out.
#
# Inputs (environment): MESA_REVISION SDK_REVISION VULKAN_REVISION
# BUILTINS_URL BUILTINS_DEB_SHA256 BUILTINS_SHA256 JOBS. /work is a cache
# volume (sources, build trees); /out is the export directory.
set -euo pipefail

: "${MESA_REVISION:?}" "${SDK_REVISION:?}" "${VULKAN_REVISION:?}"
: "${BUILTINS_URL:?}" "${BUILTINS_DEB_SHA256:?}" "${BUILTINS_SHA256:?}"
jobs=${JOBS:-6}
work=/work
out=/out
src=$work/src
log=$work/logs
mkdir -p "$src" "$log" "$out"

stage() { printf '==> [radv %s] %s\n' "$(date -u +%H:%M:%S)" "$*"; }

# fetch NAME URL REVISION: a shallow fetch of exactly REVISION.
fetch() {
    local name=$1 url=$2 rev=$3 dir=$src/$1
    if [[ -d $dir/.git ]] && [[ $(git -C "$dir" rev-parse HEAD 2>/dev/null) == "$rev" ]]; then
        return 0
    fi
    rm -rf "$dir"
    git init -q "$dir"
    git -C "$dir" remote add origin "$url"
    local attempt
    for attempt in 1 2 3; do
        git -C "$dir" fetch -q --depth 1 origin "$rev" && break
        [[ $attempt == 3 ]] && { echo "fetch of $name failed" >&2; exit 3; }
        sleep 5
    done
    git -C "$dir" -c advice.detachedHead=false checkout -q FETCH_HEAD
    [[ $(git -C "$dir" rev-parse HEAD) == "$rev" ]] || { echo "$name is not at $rev" >&2; exit 3; }
}

stage "fetch sources"
fetch PS5_Vulkan https://github.com/mihawk-99/PS5_Vulkan.git "$VULKAN_REVISION"
fetch PS5_Mesa https://github.com/mihawk-99/PS5_Mesa.git "$MESA_REVISION"
fetch PS5_PayloadSDK https://github.com/mihawk-99/PS5_PayloadSDK.git "$SDK_REVISION"

# GPL source offer: keep exact source tarballs of every revision beside the
# binaries (plan section 2).
mkdir -p "$out/sources"
for name in PS5_Vulkan PS5_Mesa PS5_PayloadSDK; do
    rev=$(git -C "$src/$name" rev-parse HEAD)
    tarball=$out/sources/$name-$rev.tar.gz
    [[ -f $tarball ]] || git -C "$src/$name" archive --format=tar.gz --prefix="$name-$rev/" -o "$tarball" HEAD
done

stage "SDK fork $SDK_REVISION"
sdk=$work/sdk
if [[ ! -f $sdk/.ps5-sdk-revision || $(<"$sdk/.ps5-sdk-revision") != "$SDK_REVISION" ]]; then
    tree=$(mktemp -d)
    git -C "$src/PS5_PayloadSDK" archive HEAD | tar -x -C "$tree"
    bash "$tree/platform/tools/setup-sdk.sh" "$sdk" "$SDK_REVISION" "$work/cache" > "$log/sdk.log" 2>&1 ||
        { tail -40 "$log/sdk.log" >&2; exit 4; }
    rm -rf "$tree"
fi
find "$sdk/bin" -maxdepth 1 -type f -exec chmod +x {} +
[[ -x $sdk/bin/prospero-clang && -f $sdk/target/lib/libps5platform.a ]] || { echo "SDK fork incomplete" >&2; exit 4; }

stage "Mesa source tree"
mesa=$work/mesa-src
if [[ ! -f $mesa/.revision || $(<"$mesa/.revision") != "$MESA_REVISION" ]]; then
    rm -rf "$mesa.new"
    mkdir -p "$mesa.new" "$mesa"
    git -C "$src/PS5_Mesa" archive HEAD | tar -x -C "$mesa.new"
    rsync -rlp --checksum --delete --exclude=/.revision --exclude=/subprojects/packagecache/ \
        --exclude=/subprojects/zlib-*/ "$mesa.new/" "$mesa/"
    rm -rf "$mesa.new"
    printf '%s\n' "$MESA_REVISION" > "$mesa/.revision"
fi

stage "host tools mesa_clc, vtn_bindgen2"
clc_build=$work/clc-build
clc_bin=$work/clc-bin
if [[ ! -f $clc_build/build.ninja ]]; then
    meson setup "$clc_build" "$mesa" -Dbuildtype=release -Dmesa-clc=enabled -Dinstall-mesa-clc=true \
        -Dgallium-drivers= -Dvulkan-drivers= -Dplatforms= -Dglx=disabled -Degl=disabled -Dgbm=disabled \
        -Dopengl=false -Dgles1=disabled -Dgles2=disabled -Dllvm=enabled -Dshared-llvm=enabled \
        -Dbuild-tests=false -Dvalgrind=disabled -Dlibunwind=disabled -Dzstd=disabled -Dxmlconfig=disabled \
        -Dtools= > "$log/clc-setup.log" 2>&1 || { tail -40 "$log/clc-setup.log" >&2; rm -rf "$clc_build"; exit 5; }
fi
ninja -C "$clc_build" -j "$jobs" src/compiler/clc/mesa_clc src/compiler/spirv/vtn_bindgen2 > "$log/clc.log" 2>&1 ||
    { grep -E "error|FAILED" "$log/clc.log" | head -40 >&2; exit 5; }
mkdir -p "$clc_bin"
ln -sf "$clc_build/src/compiler/clc/mesa_clc" "$clc_bin/mesa_clc"
ln -sf "$clc_build/src/compiler/spirv/vtn_bindgen2" "$clc_bin/vtn_bindgen2"
export PATH="$clc_bin:$PATH"

stage "cross build libvulkan_radeon.a (release, assertions off)"
build=$work/radv-build-release
constants=$work/radv-cross-constants.ini
printf "[constants]\nsdk = '%s'\n" "$sdk" > "$constants"
options=(-Dvulkan-drivers=amd -Dgallium-drivers= -Dplatforms= -Dradv-winsys=ps5
    -Dllvm=disabled -Damd-use-llvm=false -Dvideo-codecs=
    -Dbuildtype=debugoptimized -Db_ndebug=true
    -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=false -Dgles1=disabled -Dgles2=disabled
    -Dvalgrind=disabled -Dlibunwind=disabled -Dzstd=disabled -Dzlib=enabled --force-fallback-for=zlib
    -Dexpat=disabled -Dxmlconfig=disabled -Dshader-cache=enabled -Dbuild-tests=false -Dvulkan-layers= -Dtools=
    -Dmesa-clc=system
    # Clang 18 on the PS5 target overrides source visibility of extern
    # declarations with -fvisibility-externs-nodllstorageclass=default, so
    # Mesa's weak entry points (declared hidden, NULL when absent) would turn
    # into default-visibility weak imports that the title converter cannot
    # resolve. "keep" restores the source visibility (newer clang behaviour).
    "-Dc_args=-fvisibility-externs-nodllstorageclass=keep"
    "-Dcpp_args=-fvisibility-externs-nodllstorageclass=keep")
if [[ ! -f $build/build.ninja || $(cat "$build/.radv-options" 2>/dev/null) != "${options[*]} $MESA_REVISION" ]]; then
    wipe=()
    [[ -f $build/build.ninja ]] && wipe=(--wipe)
    meson setup "${wipe[@]}" "$build" "$mesa" --cross-file "$constants" \
        --cross-file "$src/PS5_Vulkan/tooling/radv/ps5-cross.ini" \
        "${options[@]}" -Dradv-build-id="$MESA_REVISION" > "$log/radv-setup.log" 2>&1 ||
        { tail -60 "$log/radv-setup.log" >&2; exit 6; }
    printf '%s\n' "${options[*]} $MESA_REVISION" > "$build/.radv-options"
fi
started=$(date +%s)
ninja -C "$build" -j "$jobs" src/amd/vulkan/libvulkan_radeon.a > "$log/radv.log" 2>&1 ||
    { grep -E "error|FAILED" "$log/radv.log" | head -60 >&2; exit 6; }
stage "archive built in $(( $(date +%s) - started )) s"

stage "Linux clang_rt builtins"
deb=$work/cache/libclang-rt-dev.deb
if [[ ! -f $deb ]] || ! printf '%s  %s\n' "$BUILTINS_DEB_SHA256" "$deb" | sha256sum --check --strict >/dev/null 2>&1; then
    rm -f "$deb"
    wget -q "$BUILTINS_URL" -O "$deb.download"
    mv "$deb.download" "$deb"
fi
printf '%s  %s\n' "$BUILTINS_DEB_SHA256" "$deb" | sha256sum --check --strict >/dev/null ||
    { echo "builtins deb hash mismatch" >&2; exit 7; }
debx=$(mktemp -d)
dpkg-deb -x "$deb" "$debx"
builtins=$(find "$debx" -path '*/lib/linux/libclang_rt.builtins-x86_64.a' -print -quit)
[[ -n $builtins ]] || { echo "builtins archive missing in deb" >&2; exit 7; }
printf '%s  %s\n' "$BUILTINS_SHA256" "$builtins" | sha256sum --check --strict >/dev/null ||
    { echo "builtins archive hash mismatch" >&2; exit 7; }

stage "export"
stagedir=$(mktemp -d "$out/.staging.XXXXXX")
mkdir -p "$stagedir/lib" "$stagedir/include" "$stagedir/ld"
cp "$build/src/amd/vulkan/libvulkan_radeon.a" "$stagedir/lib/libvulkan_radeon.ps5.a"
cp "$sdk/target/lib/libps5platform.a" "$stagedir/lib/libps5platform.a"
# Fallback link inputs (GPU_RENDERER.md section 1.3): the fork SDK's C++
# runtime, used only if the v0.44 ones misbehave on the console.
for lib in libc++.a libc++abi.a libunwind.a; do cp "$sdk/target/lib/$lib" "$stagedir/lib/fork-$lib"; done
cp "$builtins" "$stagedir/lib/libclang_rt.builtins-x86_64.a"
cp -r "$mesa/include/vulkan" "$stagedir/include/vulkan"
cp -r "$mesa/include/vk_video" "$stagedir/include/vk_video" 2>/dev/null || true
cp -r "$sdk/target/include/ps5platform" "$stagedir/include/ps5platform"
public=$(find "$mesa/src/amd/vulkan" -name 'radv_ps5_winsys_public.h' -print -quit || true)
[[ -n $public ]] && cp "$public" "$stagedir/include/"
cp "$src/PS5_Vulkan/tooling/psbc/ps5-pie-unwind.ld" "$stagedir/ld/ps5-pie-unwind.ld"
"$sdk/bin/llvm-nm" --defined-only "$stagedir/lib/libps5platform.a" > "$stagedir/libps5platform.symbols" 2>/dev/null || true
dpkg-query -W -f='${Package} ${Version} ${Architecture}\n' > "$stagedir/packages.txt"
archive_sha=$(sha256sum "$stagedir/lib/libvulkan_radeon.ps5.a" | cut -d' ' -f1)
platform_sha=$(sha256sum "$stagedir/lib/libps5platform.a" | cut -d' ' -f1)
cat > "$stagedir/PROVENANCE.txt" <<PROV
RADV for the PlayStation 5 (PS5Steam --gpu), built by docker/radv/build-radv.sh
mesa fork: https://github.com/mihawk-99/PS5_Mesa
revision: $MESA_REVISION
assertions: off (release, -Db_ndebug=true, buildtype debugoptimized)
sdk fork: https://github.com/mihawk-99/PS5_PayloadSDK
sdk: $SDK_REVISION
ps5_vulkan: $VULKAN_REVISION
compiler: $(clang --version | head -1)
extern visibility: -fvisibility-externs-nodllstorageclass=keep
meson: $(meson --version)
container arch: $(uname -m)
archive sha256: $archive_sha
platform sha256: $platform_sha
builtins: $BUILTINS_URL ($BUILTINS_SHA256)
PROV
(cd "$stagedir" && find . -type f ! -name SHA256SUMS -print0 | sort -z | xargs -0 sha256sum > SHA256SUMS)
rm -rf "$out/radv"
mv "$stagedir" "$out/radv"
chmod -R a+rX "$out"
stage "done: archive $archive_sha"
