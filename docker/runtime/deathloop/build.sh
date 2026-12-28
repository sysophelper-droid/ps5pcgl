#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# DEATHLOOP only. Read the pinned source and the stock .45/.46 build volumes without changing them.
set -euo pipefail
root=$(cd "$(dirname "$0")/../../.." && pwd)
patches=$root/third_party/prospero-win/patches
tools=$root/docker/runtime/deathloop
out=$root/.local/runtime04/pe/dlls/deathloop
mkdir -p "$out"; out=$(cd "$out" && pwd -P)
what=${1:-all}
case "$what" in all|core|driver) ;; *) exit 2;; esac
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
    grep -q "heap_info->allocated_vram = driver;" src/amd/vulkan/radv_physical_device.c
    GIT_CEILING_DIRECTORIES=/w/PS5_Vulkan/.deps/work git apply --whitespace=nowarn \
      /patches/deathloop/radv-0022-count-visible-once.patch \
      /patches/deathloop/radv-0023-reclaim-idle-sparse-pieces.patch \
      /patches/deathloop/radv-0024-completion-snapshot.patch \
      /patches/deathloop/radv-0025-queue-stats.patch
    cd ..; ninja -j3 -C radv-build-ps5-release src/amd/vulkan/libvulkan_radeon.a
    cp radv-build-ps5-release/src/amd/vulkan/libvulkan_radeon.a ../native/radv-release/lib/libvulkan_radeon.ps5.a'
  docker run --rm --network none -v "$volume:/w:ro" -v ps5steam-runtime-wineps5-patched:/p:ro -v ps5steam-runtime-wineps5-deps:/d:ro -v "$out:/out" \
    -v "$builtins:/usr/lib/llvm-18/lib/clang/18/lib/linux/libclang_rt.builtins-x86_64.a:ro" ps5steam-runtime-wineps5:2 bash -ec '
    b=/p/main-console-build-r5; cp -a "$b/.deps/wine-ps5/prx" /tmp/prx; rm -f /tmp/prx/sce_module/libvulkan.prx /tmp/prx/libvulkan.link.log
    bash "$b/tools/link_radv_prx.sh" /w/PS5_Vulkan /tmp/prx /d/prx-foundation/build/host/ps5-native-tool /d/prx-foundation/tooling/native/ps5-pie.ld
    cp /tmp/prx/sce_module/libvulkan.prx /out/libvulkan-deathloop.prx'
fi
cd "$out"
if [[ $what != driver ]]; then shasum -a 256 d3d12core.dll; fi
if [[ $what != core ]]; then shasum -a 256 libvulkan-deathloop.prx; fi
