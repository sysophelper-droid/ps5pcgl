#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Reuse the locked build recipe, with one more patch before configuration.
# Leave the second trial's core.sh, output pair and driver inputs intact.
set -euo pipefail
tools=$(cd "$(dirname "$0")" && pwd -P)
root=$(cd "$tools/../../.." && pwd -P)
src=${VKD3D_SRC:-$root/.local/runtime04/pe/build/vkd3d-proton-src}
base=$root/.local/runtime04/pe/dlls/deathloop
out=${base}-round4
mkdir -p "$out"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
awk '/^t=x86_64-w64-mingw32$/ {
    print "git apply --whitespace=nowarn /patches/deathloop/vkd3d-0007-loading-present.patch"
    n++
} {print} END {if (n != 1) exit 1}' "$tools/core.sh" > "$tmp/core.sh"
docker run --rm --network none -v "$(cd "$src" && pwd -P):/src:ro" \
    -v "$root/third_party/prospero-win/patches:/patches:ro" -v "$(cd "$tmp" && pwd -P):/tools:ro" \
    -v "$out:/out" -e SOURCE_DATE_EPOCH=1778067327 ps5steam-runtime04-vkd3d:1 bash /tools/core.sh
cp "$base/libvulkan-deathloop.prx" "$out/"
(cd "$out" && shasum -a 256 d3d12core.dll libvulkan-deathloop.prx)
