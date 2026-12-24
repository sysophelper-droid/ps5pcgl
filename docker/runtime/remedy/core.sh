#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# In the vkd3d build image: the pinned VKD3D-Proton with 0001-0002 (as runtime04_pe.py vkd3d-build) and remedy's 0003.
set -euo pipefail
work=/build/vkd3d-proton            # __FILE__ and debug strings
rm -rf /build; mkdir -p /build; cp -a /src "$work"; cd "$work"
git config --global --add safe.directory '*'
[[ $(git rev-parse HEAD) == 3b10bd7a7ec6a7347e616cf8bea59333afec2255 ]] || { echo "not the pinned commit" >&2; exit 1; }
git reset -q --hard; git submodule foreach -q --recursive 'git reset -q --hard; git clean -qfdx'; git clean -qfdx
export GIT_COMMITTER_NAME=sysophelper GIT_COMMITTER_EMAIL=sysophelper@gmail.com
git am -q --committer-date-is-author-date /patches/vkd3d-proton/000[12]-*.patch
git apply --whitespace=nowarn /patches/remedy/vkd3d-0003-*.patch     # uncommitted: the version string says "+"
t=x86_64-w64-mingw32
cat > /build/cross.txt <<EOF
[binaries]
c = '$t-gcc-posix'
cpp = '$t-g++-posix'
ar = '$t-ar'
strip = '$t-strip'
widl = '$t-widl'
[properties]
needs_exe_wrapper = true
[built-in options]
c_link_args = ['-Wl,--no-insert-timestamp']
cpp_link_args = ['-Wl,--no-insert-timestamp']
[host_machine]
system = 'windows'
cpu_family = 'x86_64'
cpu = 'x86_64'
endian = 'little'
EOF
meson setup --cross-file /build/cross.txt --buildtype release --strip --prefix /build/install --bindir x64 --libdir x64 /build/build.x64 > /tmp/log 2>&1 &&
  ninja -j3 -C /build/build.x64 install >> /tmp/log 2>&1 || { tail -30 /tmp/log; exit 1; }
cp /build/install/x64/d3d12core.dll /out/
