#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The two files of the "remedy" component (CONTROL Resonant, Alan Wake 2; docs/RUNTIME_44.md): build.sh [core|driver]
#   core    d3d12core.dll: VKD3D-Proton 0001-0002 of patches/vkd3d-proton + patches/remedy/vkd3d-0003, x64
#   driver  libvulkan-remedy.prx: the runtime's RADV + patches/remedy/radv-0022, linked as libvulkan.prx is
# Needs what runtime_build.py radv and wine-ps5 and runtime04_pe.py vkd3d-build leave behind; those volumes stay read-only.
set -euo pipefail
root=$(cd "$(dirname "$0")/../../.." && pwd)
patches=$root/third_party/prospero-win/patches
tools=$root/docker/runtime/remedy
out=$root/.local/runtime04/pe/dlls/remedy
mkdir -p "$out"; out=$(cd "$out" && pwd -P)
what=${1:-all}
if [[ $what != driver ]]; then
  src=${VKD3D_SRC:-$root/.local/runtime04/pe/build/vkd3d-proton-src}
  docker run --rm --network none -v "$(cd "$src" && pwd -P):/src:ro" -v "$patches:/patches:ro" -v "$tools:/tools:ro" -v "$out:/out" \
    -e SOURCE_DATE_EPOCH=1778067327 ps5steam-runtime04-vkd3d:1 bash /tools/core.sh
fi
if [[ $what != core ]]; then
  volume=$(docker volume create); trap 'docker volume rm "$volume" >/dev/null' EXIT
  builtins=$(cd "$root/.toolchain/runtime/downloads" && pwd -P)/libclang_rt.builtins-x86_64.a
  docker run --rm --network none -v ps5steam-pc5-radv:/from:ro -v "$volume:/w" -v "$patches:/patches:ro" ps5steam-radv:1 bash -ec '
    cp -a /from/. /w/; cd /w/PS5_Vulkan/.deps/work/radv-src
    GIT_CEILING_DIRECTORIES=/w/PS5_Vulkan/.deps/work git apply --whitespace=nowarn /patches/remedy/radv-0022-*.patch
    cd ..; ninja -j3 -C radv-build-ps5-release src/amd/vulkan/libvulkan_radeon.a
    cp radv-build-ps5-release/src/amd/vulkan/libvulkan_radeon.a ../native/radv-release/lib/libvulkan_radeon.ps5.a'
  docker run --rm --network none -v "$volume:/w:ro" -v ps5steam-runtime-wineps5-patched:/p:ro -v ps5steam-runtime-wineps5-deps:/d:ro -v "$out:/out" \
    -v "$builtins:/usr/lib/llvm-18/lib/clang/18/lib/linux/libclang_rt.builtins-x86_64.a:ro" ps5steam-runtime-wineps5:2 bash -ec '
    b=/p/main-console-build-r5; cp -a "$b/.deps/wine-ps5/prx" /tmp/prx; rm -f /tmp/prx/sce_module/libvulkan.prx /tmp/prx/libvulkan.link.log
    bash "$b/tools/link_radv_prx.sh" /w/PS5_Vulkan /tmp/prx /d/prx-foundation/build/host/ps5-native-tool /d/prx-foundation/tooling/native/ps5-pie.ld
    cp /tmp/prx/sce_module/libvulkan.prx /out/libvulkan-remedy.prx'
fi
cd "$out"; shasum -a 256 -- *.dll *.prx 2>/dev/null || true
