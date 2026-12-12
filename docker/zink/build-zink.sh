#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# PS5 PC Game Launcher - Mesa WGL/Zink (opengl32.dll, libgallium_wgl.dll; win/mesa-zink of the runtime package) at
# Playden's PS5_Mesa 4778ff0 (a context destroyed before its end-of-frame flush no longer keeps its swapchain: Balatro,
# LÖVE), with the fork's tools/build_mesa_zink.sh naming that commit (as leolobato/prospero-win 46a3203 does). Runs in
# linux/amd64 ubuntu:24.04 (llvm-mingw's pinned archive is x86-64). Driven by scripts/runtime_build.py zink.
# 0.2.0-ps5steam.23: our patches/zink (in /patches, applied in order) as one commit on that pin, of fixed names and
# dates as RADV's, so the same patches give the same revision; the build tool then builds that revision. Without
# patches the revision is the pin and the work directory /w/zink as before.
# Inputs (environment): MESA_URL MESA_COMMIT LLVM_MINGW_URL JOBS. /w volume; /fork the fork's Zink tools (docker/zink/tools,
# read-only); /patches (optional, read-only) third_party/prospero-win/patches/zink.
set -euo pipefail
export DEBIAN_FRONTEND=noninteractive
command -v ninja >/dev/null || { apt-get update -qq && apt-get install -y -qq --no-install-recommends ca-certificates git xz-utils \
    python3 python3-venv ninja-build bison flex pkg-config wget >/dev/null; }
cd /w
[[ -x venv/bin/meson ]] || { python3 -m venv venv && venv/bin/pip install -q -r /fork/mesa_zink_requirements.txt; }
archive=/w/$(basename "$LLVM_MINGW_URL")
[[ -f $archive ]] || wget -q -O "$archive.part" "$LLVM_MINGW_URL" && { [[ -f $archive ]] || mv "$archive.part" "$archive"; }
[[ -d mesa/.git ]] || { git init -q mesa && git -C mesa remote add origin "$MESA_URL"; }
git -C mesa cat-file -e "$MESA_COMMIT^{commit}" 2>/dev/null || git -C mesa fetch -q --depth 1 origin "$MESA_COMMIT"
shopt -s nullglob; patches=(/patches/*.patch); shopt -u nullglob
rev=$MESA_COMMIT
if (( ${#patches[@]} )); then
    index=/w/zink-patched.index
    rm -f "$index"
    GIT_INDEX_FILE=$index git -C mesa read-tree "$MESA_COMMIT"
    GIT_INDEX_FILE=$index git -C mesa apply --cached "${patches[@]}"
    tree=$(GIT_INDEX_FILE=$index git -C mesa write-tree)
    rm -f "$index"
    rev=$(GIT_AUTHOR_NAME=sysophelper GIT_AUTHOR_EMAIL=sysophelper@gmail.com GIT_COMMITTER_NAME=sysophelper \
          GIT_COMMITTER_EMAIL=sysophelper@gmail.com GIT_AUTHOR_DATE='2026-11-16T00:00:00Z' GIT_COMMITTER_DATE='2026-11-16T00:00:00Z' \
          git -C mesa commit-tree "$tree" -p "$MESA_COMMIT" -m "patches/zink (PS5 PC Game Launcher runtime)")
fi
echo "Zink: PS5_Mesa $MESA_COMMIT with ${#patches[@]} patches is $rev"
work=/w/zink; [[ $rev == "$MESA_COMMIT" ]] || work=/w/zink-${rev:0:12}
mkdir -p tools
cp /fork/build_mesa_zink.sh /fork/mesa_zink_manifest.py /fork/mesa_zink_requirements.txt tools/
sed -i "s/^MESA_COMMIT=.*/MESA_COMMIT=$rev/" tools/build_mesa_zink.sh
# 0.2.0-ps5steam.23: reproducible DLLs. lld's MinGW driver stamps the link time into the PE header and the debug directory,
# so two builds of the same revision differed in those bytes only; without the stamp (0) they are the same byte for byte.
grep -qx 'needs_exe_wrapper = true' tools/build_mesa_zink.sh || { echo "build_mesa_zink.sh: no [properties] line to follow" >&2; exit 1; }
sed -i "s/^needs_exe_wrapper = true\$/needs_exe_wrapper = true\n[built-in options]\nc_link_args = ['-Wl,--no-insert-timestamp']\ncpp_link_args = ['-Wl,--no-insert-timestamp']/" \
    tools/build_mesa_zink.sh
MESON=/w/venv/bin/meson PATH="/w/venv/bin:$PATH" bash tools/build_mesa_zink.sh --work "$work" --mesa /w/mesa \
    --llvm-mingw "$archive" --jobs "${JOBS:-2}"
ls -l "$work"/artifacts/*-windows/
sha256sum "$work"/artifacts/*-windows/*.dll
# The artifacts for runtime_build.py components (bind-mounted /out).
if [[ -d /out ]]; then rm -rf /out/artifacts && cp -a "$work/artifacts" /out/artifacts; fi
