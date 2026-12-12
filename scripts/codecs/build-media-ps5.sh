#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# PS5 PC Game Launcher - runtime .4 video, host build of PC5's Media Foundation port
# (PC5 v1.8.7 0009/0011/0037 as the fork's 0006-0008, .local/runtime04/video/;
# scripts/codecs_build.py media). Runs in scripts/codecs/Dockerfile.media (native arch).
#
# The whole fork tree, as the next runtime_build.py wine-ps5 would build it: prospero-win
# PW_COMMIT + /upstream-patches + /patches (0001-0005) + /video-patches (0006-0008), applied
# with git am, then the tree's own tools/build_wine_ps5.sh (as 0006 leaves it) with
# --ffmpeg-source: FFmpeg 8.1.3 (LGPL parts only) is built by the tree's
# tools/build_ffmpeg_ps5.sh and linked into winedmo.prx and winegstreamer.prx. Then:
#   - the report's checks of both PRX (unresolved, title_unbound, webkit_unbound, raw
#     syscalls), and scripts/codecs/prx_report.py on each;
#   - every other PRX compared with the deployed series' build (/ref, read-only): adding
#     the media modules must not change ntdll.prx & co.;
#   - winegstreamer.dll (PE, i386 + x86_64) from the patched source with
#     --enable-winegstreamer, to show 0490 leaves the PE side as it was;
#   - the patched dlls/winegstreamer sources copied out for the host test (media-host-test).
#
# Its own volume (ps5steam-codecs-media) holds UPSTREAM_ROOT and its build trees: nothing
# of runtime_build.py's volumes is written (the shared inputs volume is read-only at /work:
# the Wine checkout, Wine's host tools, the PRX foundation and its ps5-native-tool).
# Mounts: /downloads (ro: SDK zip, FreeType tarball; runtime_build.py's downloads),
# /codecs-downloads (ro: the FFmpeg release tarball, compared with the git checkout),
# /upstream-patches /patches /video-patches /scripts /ref (ro), /out (rw: .toolchain/codecs).
# Inputs (environment): UPSTREAM_ROOT PW_REPOSITORY PW_COMMIT WINE_COMMIT SDK_ZIP SDK_SHA256
# FREETYPE_TARBALL FREETYPE_SHA256 FFMPEG_REPOSITORY FFMPEG_COMMIT FFMPEG_TARBALL
# FFMPEG_TARBALL_SHA256 JOBS.
set -euo pipefail

fail() { echo "build-media-ps5: $*" >&2; exit 1; }
log() { printf '%s %s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$*" | tee -a /out/progress.log; }
: "${UPSTREAM_ROOT:?}" "${PW_REPOSITORY:?}" "${PW_COMMIT:?}" "${WINE_COMMIT:?}" "${SDK_ZIP:?}" "${SDK_SHA256:?}"
: "${FREETYPE_TARBALL:?}" "${FREETYPE_SHA256:?}" "${FFMPEG_REPOSITORY:?}" "${FFMPEG_COMMIT:?}"
: "${FFMPEG_TARBALL:?}" "${FFMPEG_TARBALL_SHA256:?}"
JOBS=${JOBS:-8}
root=$UPSTREAM_ROOT
out=/out/media-ps5
work=$root/.deps/wine-ps5
git config --global --add safe.directory '*'

log "media: inputs"
echo "$SDK_SHA256  /downloads/$SDK_ZIP" | sha256sum --check --strict --quiet || fail "SDK zip hash"
echo "$FREETYPE_SHA256  /downloads/$FREETYPE_TARBALL" | sha256sum --check --strict --quiet || fail "FreeType hash"
echo "$FFMPEG_TARBALL_SHA256  /codecs-downloads/$FFMPEG_TARBALL" | sha256sum --check --strict --quiet || fail "FFmpeg tarball hash"
[[ $(git -C /work/wine-source rev-parse HEAD) == "$WINE_COMMIT" ]] || fail "/work/wine-source is not $WINE_COMMIT"
[[ -x /work/wine-tools/tools/winebuild/winebuild && -x /work/prx-foundation/build/host/ps5-native-tool ]] ||
    fail "no Wine host tools or ps5-native-tool in /work: run scripts/runtime_build.py wine-ps5 first"
command -v nasm > /dev/null || fail "no nasm (scripts/codecs/Dockerfile.media)"

# ---- the tree: v0.2.0 + upstream + 0001-0005 + 0006-0008 -------------------------------
log "media: prospero-win $PW_COMMIT + series"
[[ -d $root/.git ]] || { mkdir -p "$root"; git init -q "$root"; }
git -C "$root" cat-file -e "$PW_COMMIT^{commit}" 2>/dev/null ||
    git -C "$root" fetch -q --depth 1 "$PW_REPOSITORY" "$PW_COMMIT" || fail "cannot fetch $PW_COMMIT"
git -C "$root" am --abort > /dev/null 2>&1 || true
git -C "$root" checkout -q --force --detach "$PW_COMMIT"
git -C "$root" clean -q -fdx -e /.deps
shopt -s nullglob
patches=(/upstream-patches/*.patch /patches/*.patch /video-patches/*.patch)
shopt -u nullglob
[[ ${#patches[@]} -ge 9 ]] || fail "expected upstream + 0001-0005 + 0006-0008, got ${#patches[@]} patches"
for patch in "${patches[@]}"; do
    GIT_COMMITTER_NAME=sysophelper GIT_COMMITTER_EMAIL=sysophelper@gmail.com \
        git -C "$root" am -q --committer-date-is-author-date "$patch" > /dev/null 2>&1 || fail "patch does not apply: $patch"
done
SOURCE_DATE_EPOCH=$(git -C "$root" log -1 --format=%ct "$PW_COMMIT")
export SOURCE_DATE_EPOCH
series=$(sh "$root/tools/build_wine_ps5.sh" --check-patches) || fail "the Wine patch series is not well-formed"
series_sha=$(for p in $series; do cat "$root/wine/patches/$p"; done | sha256sum | cut -c1-64)
added=$(git -C "$root" diff --name-only --diff-filter=A "HEAD~3" HEAD -- wine/patches | xargs -n1 basename | tr '\n' ' ')
[[ $added == "0490-winegstreamer-the-unix-side-on-ffmpeg.patch 0491-winegstreamer-give-each-read-request-to-the-read-thread-once.patch " ]] ||
    fail "0006-0008 should add Wine patches 0490 and 0491 only, added: $added"
if grep -l '^diff --git a/tools/' "$root"/wine/patches/*.patch; then fail "a Wine patch changes tools/"; fi

sdk=$root/.deps/ps5-native-app-boilerplate/.deps/native/ps5-payload-sdk
if [[ $(cat "$sdk/.ps5steam-sdk" 2>/dev/null) != "$SDK_SHA256" ]]; then
    rm -rf "$sdk"; mkdir -p "$(dirname "$sdk")"
    unzip -q "/downloads/$SDK_ZIP" -d "$(dirname "$sdk")"
    [[ -x $sdk/bin/prospero-clang ]] || fail "SDK incomplete"
    echo "$SDK_SHA256" > "$sdk/.ps5steam-sdk"
fi

# ---- FFmpeg: the commit build_ffmpeg_ps5.sh pins, compared with the signed release ------
ffsrc=$root/.deps/ffmpeg/source
pinned=$(sh "$root/tools/build_ffmpeg_ps5.sh" --print-commit)
[[ $pinned == "$FFMPEG_COMMIT" ]] || fail "build_ffmpeg_ps5.sh pins $pinned, codecs_build.py $FFMPEG_COMMIT"
if [[ $(git -C "$ffsrc" rev-parse HEAD 2>/dev/null || true) != "$FFMPEG_COMMIT" ]]; then
    log "media: FFmpeg $FFMPEG_COMMIT"
    rm -rf "$ffsrc"; git init -q "$ffsrc"
    git -C "$ffsrc" fetch -q --depth 1 "$FFMPEG_REPOSITORY" "$FFMPEG_COMMIT" || fail "cannot fetch FFmpeg $FFMPEG_COMMIT"
    git -C "$ffsrc" checkout -q --detach FETCH_HEAD
fi
[[ $(git -C "$ffsrc" rev-parse HEAD) == "$FFMPEG_COMMIT" ]] || fail "FFmpeg checkout is not $FFMPEG_COMMIT"
git -C "$ffsrc" status --porcelain | grep -q . && fail "the FFmpeg checkout has changes"
rm -rf "$out"; mkdir -p "$out"
tmp=$(mktemp -d)
tar -xJf "/codecs-downloads/$FFMPEG_TARBALL" -C "$tmp"
# The release tarball against the commit: only files git does not track may differ.
(diff -rq -x .git "$tmp"/ffmpeg-* "$ffsrc" || true) > "$out/ffmpeg-tarball-vs-git.txt"
rm -rf "$tmp"

# ---- build_wine_ps5.sh of the patched tree, with FFmpeg ---------------------------------
log "media: build_wine_ps5.sh ($(echo "$series" | wc -l) patches, series $series_sha, -j$JOBS)"
set +e
(cd "$root" && PROSPERO_FREETYPE_TARBALL="/downloads/$FREETYPE_TARBALL" \
    sh tools/build_wine_ps5.sh --source /work/wine-source --host-tools /work/wine-tools \
    --prx-foundation /work/prx-foundation --ffmpeg-source "$ffsrc" --jobs "$JOBS") > "$out/build_wine_ps5.log" 2>&1
status=$?
set -e
cp "$work/report.json" "$work/configure.log" "$out/" 2>/dev/null || true
mkdir -p "$out/prx" "$out/link" "$out/licenses"
cp "$work"/prx/sce_module/*.prx "$out/prx/" 2>/dev/null || true
cp "$work"/prx/*.link.log "$out/link/" 2>/dev/null || true
cp -R "$work/prx/licenses/ffmpeg" "$out/licenses/" 2>/dev/null || true
[[ $status -eq 0 ]] || { tail -30 "$out/build_wine_ps5.log" >&2; fail "build_wine_ps5.sh exited with $status"; }
for name in winedmo winegstreamer; do [[ -f $out/prx/$name.prx ]] || fail "no $name.prx"; done
ff=$work/ffmpeg
for licence in GPL NONFREE VERSION3; do
    grep -q "^#define CONFIG_$licence 0$" "$ff/build/config.h" || fail "FFmpeg: CONFIG_$licence is on"
done
grep -E '^#define (FFMPEG_LICENSE|FFMPEG_CONFIGURATION|CONFIG_GPL|CONFIG_NONFREE|CONFIG_VERSION3|HAVE_X86ASM|HAVE_PTHREADS|HAVE_ARC4RANDOM_BUF|HAVE_MKSTEMP) ' \
    "$ff/build/config.h" > "$out/ffmpeg-config-summary.txt"
(cd "$ff" && sha256sum lib/*.a) > "$out/ffmpeg-SHA256SUMS"

# ---- checks -------------------------------------------------------------------------------
log "media: checks"
for name in winedmo winegstreamer; do
    python3 /scripts/prx_report.py --sdk "$sdk" --prx "$out/prx/$name.prx" --shared "$work/prx/$name.shared.elf" \
        --link-log "$work/prx/$name.link.log" --ntdll "$work/prx/ntdll.shared.elf" --out "$out/prx-report-$name.json" ||
        fail "prx_report.py $name"
done
python3 - "$out" /ref <<'PY'
import hashlib, json, sys
from pathlib import Path
out, ref = Path(sys.argv[1]), Path(sys.argv[2])
report = json.loads((out / "report.json").read_text())
checks = {"prx": {}, "same_as_deployed_series": {}, "problems": []}
for name in ("winedmo", "winegstreamer"):
    entry = report.get("prx", {}).get("modules", {}).get(name)
    ours = json.loads((out / f"prx-report-{name}.json").read_text())
    checks["prx"][name] = {"report": entry, "prx_report": ours}
    if not entry or not entry.get("built"):
        checks["problems"].append(f"{name}: not in report.json")
        continue
    for key in ("unresolved", "errors", "title_unbound", "webkit_unbound", "raw_syscalls"):
        if entry.get(key):
            checks["problems"].append(f"{name}: {key} {entry[key]}")
    if not ours.get("ok"):
        checks["problems"].append(f"{name}: prx_report.py not ok")
digest = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
for prx in sorted((out / "prx").glob("*.prx")):
    if prx.stem in ("winedmo", "winegstreamer"):
        continue
    other = ref / prx.name
    same = other.is_file() and digest(other) == digest(prx)
    checks["same_as_deployed_series"][prx.name] = same if other.is_file() else None
    if other.is_file() and not same:
        checks["problems"].append(f"{prx.name} differs from the deployed series' build")
checks["ok"] = not checks["problems"]
(out / "checks.json").write_text(json.dumps(checks, indent=2) + "\n")
print(json.dumps({"ok": checks["ok"], "problems": checks["problems"],
                  "same": checks["same_as_deployed_series"]}, indent=1))
PY

# ---- the PE side: winegstreamer.dll from the patched source -------------------------------
log "media: winegstreamer.dll (PE)"
args=$(sed -n '/^CONFIGURE_ARGS="/,/"$/p' "$root/tools/build_wine_ps5.sh" | tr -d '"\n' | sed 's/^CONFIGURE_ARGS=//')
[[ $args == *--without-ffmpeg* ]] || fail "no CONFIGURE_ARGS with --without-ffmpeg in build_wine_ps5.sh"
pe=$root/.deps/media-pe
stamp=$(printf '%s\n' "$args" "$series_sha" | sha256sum | cut -c1-64)
if [[ ! -f $pe/Makefile || $(cat "$pe/.media-stamp" 2>/dev/null) != "$stamp" ]]; then
    rm -rf "$pe"; mkdir -p "$pe"
    # shellcheck disable=SC2086
    (cd "$pe" && "$work/source/configure" $args --enable-winegstreamer CC="$sdk/bin/prospero-clang" \
        FREETYPE_CFLAGS="-I$work/freetype/src/include" FREETYPE_LIBS="$work/freetype/libfreetype.a" \
        ac_cv_lib_soname_freetype=libfreetype.so ac_cv_lib_soname_vulkan=libvulkan.so \
        --without-gnutls --with-wine-tools=/work/wine-tools > "$out/configure-pe.log" 2>&1) ||
        { tail -20 "$out/configure-pe.log" >&2; fail "Wine configure (PE)"; }
    echo "$stamp" > "$pe/.media-stamp"
fi
for arch in i386 x86_64; do
    make -C "$pe" -j"$JOBS" "dlls/winegstreamer/$arch-windows/winegstreamer.dll" >> "$out/make-pe.log" 2>&1 ||
        { tail -20 "$out/make-pe.log" >&2; fail "winegstreamer.dll ($arch)"; }
    mkdir -p "$out/pe/$arch-windows"
    strip=x86_64-w64-mingw32-strip; [[ $arch == x86_64 ]] || strip=i686-w64-mingw32-strip
    "$strip" -o "$out/pe/$arch-windows/winegstreamer.dll" "$pe/dlls/winegstreamer/$arch-windows/winegstreamer.dll"
done
(cd "$out" && sha256sum pe/*/winegstreamer.dll > pe/SHA256SUMS)

# The patched winegstreamer Unix sources for the host test (Linux build of the same code).
mkdir -p "$out/winegstreamer-src"
cp "$work"/source/dlls/winegstreamer/{ffmpeg_*.c,ffmpeg_private.h,unixlib.h} "$out/winegstreamer-src/"
cp "$work/source/dlls/winegstreamer/Makefile.in" "$out/winegstreamer-src/"

(cd "$out" && sha256sum prx/*.prx > SHA256SUMS)
{
    echo "prospero-win: $PW_REPOSITORY $PW_COMMIT + ${#patches[@]} patch(es); HEAD $(git -C "$root" rev-parse HEAD)"
    for patch in "${patches[@]}"; do echo "  $(basename "$patch") $(sha256sum "$patch" | cut -c1-64)"; done
    echo "SOURCE_DATE_EPOCH: $SOURCE_DATE_EPOCH"
    echo "wine: $WINE_COMMIT, $(echo "$series" | wc -l) patches (series sha256 $series_sha)"
    for p in 0490 0491; do f=$(ls "$root/wine/patches/$p"-*.patch); echo "  $(basename "$f") $(sha256sum "$f" | cut -c1-64)"; done
    echo "ffmpeg: $FFMPEG_REPOSITORY $FFMPEG_COMMIT (tag n8.1.3; release tarball $FFMPEG_TARBALL $FFMPEG_TARBALL_SHA256)"
    echo "ffmpeg configure: $(sed -n '/^FFMPEG_CONFIGURE="/,/"$/p' "$root/tools/build_ffmpeg_ps5.sh" | tr -d '"\n' | sed 's/^FFMPEG_CONFIGURE=//')"
    echo "nasm: $(nasm -v)"
    echo "sdk: $SDK_ZIP $SDK_SHA256"
    echo "root: $root"
    echo "clang: $(clang-18 --version | head -1)"
} > "$out/PROVENANCE.txt"
log "media: winegstreamer.prx $(sha256sum "$out/prx/winegstreamer.prx" | cut -c1-64) winedmo.prx $(sha256sum "$out/prx/winedmo.prx" | cut -c1-64)"
