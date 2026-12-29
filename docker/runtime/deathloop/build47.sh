#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# DEATHLOOP only. Read the pinned source and the stock .45/.46 build volumes without changing them.
set -euo pipefail
root=$(cd "$(dirname "$0")/../../.." && pwd)
patches=$root/third_party/prospero-win/patches
tools=$root/docker/runtime/deathloop
out=$root/.local/runtime04/pe/dlls/deathloop-47
mkdir -p "$out"; out=$(cd "$out" && pwd -P)
what=${1:-all}
case "$what" in all|core|driver) ;; *) exit 2;; esac
if [[ $what != driver ]]; then
  rm -f "$out/core.sha256"
  src=${VKD3D_SRC:-$root/.local/runtime04/pe/build/vkd3d-proton-src}
  docker run --rm --pull=never --network none -v "$(cd "$src" && pwd -P):/src:ro" -v "$patches:/patches:ro" -v "$tools:/tools:ro" -v "$out:/out" \
    -e SOURCE_DATE_EPOCH=1778067327 ps5steam-runtime04-vkd3d:1 bash /tools/core47.sh
fi
if [[ $what != core ]]; then
  rm -f "$out/driver.sha256"
  volume=$(docker volume create); trap 'docker volume rm "$volume" >/dev/null' EXIT
  builtins=$(cd "$root/.toolchain/runtime/downloads" && pwd -P)/libclang_rt.builtins-x86_64.a
  heap=$root/third_party/prospero-win/patches/deathloop
  sdk_src=$root/.toolchain/radv/1ba9874f4786/sources/PS5_PayloadSDK-611893fc25ef3e138f5bc2c90d829d8b58174cd2.tar.gz
  [[ -f $sdk_src && -f $builtins ]] || { echo "Need scripts/radv_build.py build sources and Wine builtins" >&2; exit 2; }
  echo "3b9dc1eade09e07180c7ae87cf2f5b6480f38fbd15e0196ba0bdc485154adaad  $sdk_src" | shasum -a 256 -c -
  echo "61002d0f8fa316a09db9c97f47744cfa5866862e9dc3fdd554d7cf6fdc3c2566  $builtins" | shasum -a 256 -c -
  docker run --rm --pull=never --network none -v "$sdk_src:/sdk.tar.gz:ro" -v "$heap:/heap:ro" \
    -v ps5steam-pc5-radv:/from:ro -v "$volume:/w" -v "$patches:/patches:ro" ps5steam-radv:1 bash -ec '
    echo "f19dd9c2f65f35a010e424d64a405b222c0f87ec641153cf5f09bc4025ea9da5  /from/PS5_Vulkan/.deps/native/radv-release/lib/libvulkan_radeon.ps5.a" | sha256sum -c -
    cp -a /from/. /w/; cd /w/PS5_Vulkan/.deps/work/radv-src
    # Only replace mspace.o in the temporary copy. Keep the platform
    # mapping implementation, heap interface and linker wraps from .46.
    (
      sdk=/w/PS5_Vulkan/.deps/native/ps5-payload-sdk
      lib=$sdk/target/lib/libps5platform.a
      test "$(llvm-ar t "$lib" | grep -cx mspace.o)" = 1
      mkdir /tmp/dl47; cd /tmp/dl47
      llvm-ar p "$lib" mspace.o > original.o
      llvm-nm --defined-only "$lib" | grep " T ps5p_heap_map$"
      llvm-nm --defined-only "$lib" | grep " T ps5p_heap_unmap$"
      tar -xzf /sdk.tar.gz --strip-components=4 --wildcards "*/platform/src/dlmalloc/*.c"
      echo "be7be56b40b4b31417e74e77687f9b96127ea6cae534cf236aee40a4c739508d  malloc.c
fe483dc1f5b3ee6691432724e96a0ac733517a485d947cb6cc0e82b4b62169a5  mspace.c" | sha256sum -c -
      git apply --whitespace=nowarn /heap/heap-0001-mspace.patch
      "$sdk/bin/prospero-clang" -std=c11 -O2 -fPIC -w -c mspace.c -o mspace.o
      llvm-nm -g --defined-only -j original.o | sort > before
      llvm-nm -g --defined-only -j mspace.o | grep -vx pw_dl_heap_sample | sort > after
      test -s before && cmp before after || exit 2
      # An import the stock object lacks may be NULL on the console (a call to
      # pthread_mutexattr_init froze DEATHLOOP at its start).
      llvm-nm -u -j original.o | sort -u > imports
      llvm-nm -u -j mspace.o | sort -u | cmp imports - || exit 2
      llvm-ar rcs "$lib" mspace.o
      llvm-nm --defined-only "$lib" | grep " T pw_dl_heap_sample$"
    )
    grep -q "heap_info->allocated_vram = driver;" src/amd/vulkan/radv_physical_device.c
    GIT_CEILING_DIRECTORIES=/w/PS5_Vulkan/.deps/work git apply --whitespace=nowarn \
      /patches/deathloop/radv-0022-count-visible-once.patch \
      /patches/deathloop/radv-0023-reclaim-idle-sparse-pieces.patch \
      /patches/deathloop/radv-0024-completion-snapshot.patch \
      /patches/deathloop/radv-0025-queue-stats.patch \
      /patches/deathloop/radv-0026-physical-and-sparse-accounting.patch
    cd ..; ninja -j3 -C radv-build-ps5-release src/amd/vulkan/libvulkan_radeon.a
    cp radv-build-ps5-release/src/amd/vulkan/libvulkan_radeon.a ../native/radv-release/lib/libvulkan_radeon.ps5.a'
  docker run --rm --pull=never --network none -v "$volume:/w:ro" -v ps5steam-runtime-wineps5-patched:/p:ro -v ps5steam-runtime-wineps5-deps:/d:ro -v "$out:/out" \
    -v "$builtins:/usr/lib/llvm-18/lib/clang/18/lib/linux/libclang_rt.builtins-x86_64.a:ro" ps5steam-runtime-wineps5:2 bash -ec '
    b=/p/main-console-build-r5; cp -a "$b/.deps/wine-ps5/prx" /tmp/prx; rm -f /tmp/prx/sce_module/libvulkan.prx /tmp/prx/libvulkan.link.log
    bash "$b/tools/link_radv_prx.sh" /w/PS5_Vulkan /tmp/prx /d/prx-foundation/build/host/ps5-native-tool /d/prx-foundation/tooling/native/ps5-pie.ld
    llvm-nm-18 --defined-only /tmp/prx/libvulkan.shared.elf | grep " [Tt] pw_dl_heap_sample$"
    cp /tmp/prx/sce_module/libvulkan.prx /out/libvulkan-deathloop.prx'
fi
# Keep separate receipts. A new driver cannot attest to an old core, or vice versa.
cd "$root"
p=third_party/prospero-win/patches
if [[ $what != driver ]]; then
  shasum -a 256 docker/runtime/deathloop/{build47,core47}.sh "$p"/vkd3d-proton/000[12]-*.patch \
    "$p"/deathloop/vkd3d-000[3-8]-*.patch > "$out/core.sha256"
  (cd "$out" && shasum -a 256 d3d12core.dll) >> "$out/core.sha256"
  tail -1 "$out/core.sha256"
fi
if [[ $what != core ]]; then
  shasum -a 256 docker/runtime/deathloop/build47.sh "$p"/deathloop/radv-002[2-6]-*.patch \
    "$p"/deathloop/heap-0001-mspace.patch > "$out/driver.sha256"
  (cd "$out" && shasum -a 256 libvulkan-deathloop.prx) >> "$out/driver.sha256"
  tail -1 "$out/driver.sha256"
fi
