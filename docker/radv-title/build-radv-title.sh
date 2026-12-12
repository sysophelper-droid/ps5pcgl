#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# PS5 PC Game Launcher - RADV for the runtime's libvulkan.prx (0.2.0-ps5steam.15), in the ps5steam-radv image
# (docker/radv/Dockerfile). As PC5 v2.2.2 builds it (tools/build.sh step_radv): PS5_Vulkan at VULKAN_REVISION, its
# pinned PS5_Mesa revision with PC5's patches/radv applied as one commit of fixed names and dates, the payload SDK fork,
# then PS5_Vulkan's own tools/setup-native-dependencies.sh and tools/build-radv.sh release. The checkout in /w/PS5_Vulkan
# is what build_wine_ps5.sh --radv links (tools/link_radv_prx.sh). Driven by scripts/runtime_build.py radv.
#
# Inputs (environment): VULKAN_REVISION, MESA_URL, VULKAN_URL, SDK_URL, JOBS. /w is a volume; /patches the patches.
set -euo pipefail
cd /w
fetch() { # NAME URL [REVISION]
    [[ -d $1/.git ]] || git clone -q "$2" "$1"
    if [[ -n ${3:-} ]]; then git -C "$1" cat-file -e "$3^{commit}" 2>/dev/null || git -C "$1" fetch -q origin "$3"; git -C "$1" checkout -q --detach "$3"; fi
}
fetch PS5_Vulkan "$VULKAN_URL" "$VULKAN_REVISION"
fetch PS5_Mesa "$MESA_URL"
fetch PS5_PayloadSDK "$SDK_URL"
cd PS5_Vulkan
pin=$(sed -n 's/^mesa_revision=//p' tools/build-radv.sh)
git -C ../PS5_Mesa cat-file -e "$pin^{commit}" 2>/dev/null || git -C ../PS5_Mesa fetch -q origin "$pin"
sdk_pin=$(sed -n 's/^sdk_revision=//p' tools/setup-native-dependencies.sh)
git -C ../PS5_PayloadSDK cat-file -e "$sdk_pin^{commit}" 2>/dev/null || git -C ../PS5_PayloadSDK fetch -q origin "$sdk_pin"
# The patches as one commit on the pin: fixed names and dates, so the same patches give the same revision (RADV's build id).
index=/w/radv-patched.index
rm -f "$index"
GIT_INDEX_FILE=$index git -C ../PS5_Mesa read-tree "$pin"
GIT_INDEX_FILE=$index git -C ../PS5_Mesa apply --cached /patches/*.patch
tree=$(GIT_INDEX_FILE=$index git -C ../PS5_Mesa write-tree)
rev=$(GIT_AUTHOR_NAME=sysophelper GIT_AUTHOR_EMAIL=sysophelper@gmail.com GIT_COMMITTER_NAME=sysophelper \
      GIT_COMMITTER_EMAIL=sysophelper@gmail.com GIT_AUTHOR_DATE='2026-11-03T00:00:00Z' GIT_COMMITTER_DATE='2026-11-03T00:00:00Z' \
      git -C ../PS5_Mesa commit-tree "$tree" -p "$pin" -m "PC5's patches/radv (PS5 PC Game Launcher runtime)")
echo "RADV: PS5_Mesa $pin with $(ls /patches/*.patch | wc -l) patches is $rev"
sed "s/^mesa_revision=.*/mesa_revision=$rev/" tools/build-radv.sh > tools/build-radv-patched.sh
bash tools/setup-native-dependencies.sh > /w/setup-native.log 2>&1 || { tail -30 /w/setup-native.log; exit 1; }
NINJA_JOBS=${JOBS:-6} MESON=/usr/local/bin/meson bash tools/build-radv-patched.sh release
sha256sum .deps/native/radv-release/lib/libvulkan_radeon.ps5.a
cat .deps/native/radv-release/PROVENANCE.txt
