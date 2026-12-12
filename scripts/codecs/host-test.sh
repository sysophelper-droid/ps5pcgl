#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# PS5 PC Game Launcher - host test of the runtime .4 preparation (scripts/codecs_build.py
# host-test) in scripts/codecs/Dockerfile.mfhost (linux/amd64): the template's own host
# Wine (490f6d5 + prospero-win, the ps5steam-runtime-work volume, read-only at /work)
# in a copy of the template prefix.
#
#   media    test.mp4 (H.264 High yuv420p + AAC-LC 48 kHz, 2 s, 1280x720 30 fps, as
#            Unity exports) and test.webm (VP8 + Vorbis), bit-exact flags
#   mftest   mftest.exe (MinGW, scripts/codecs/mftest.c; no link time stamp)
#   ffmpeg   the pinned FFmpeg with the PS5 build's components (ffmpeg-components.sh),
#            natively for Linux x86-64, and Wine's winedmo.so linked against it
#   run      mftest.exe in four configurations, each in a fresh copy of the prefix:
#              base   as runtime 0.2.0-ps5steam.3 (no winedmo Unix side, no value)
#              dmo    + winedmo.so
#              gst    + winedmo.so + DisableGstByteStreamHandler=1 (the .4 value,
#                     imported from the prepared .reg file)
#              webm   as gst, with test.webm
#            and Wine Mono 11.3.0 from the shared folder in Wine's data directory
#            (the runtime package's layout): mcs.exe compiles hello.cs, then hello.exe
#            runs as x86-64 and as x86 (WoW64 through the IA-32 DBT); without Mono first.
# Mounts: /work (ro), /scripts (ro), /downloads (ro), /out (rw: .toolchain/codecs).
# Inputs (environment): FFMPEG_TARBALL FFMPEG_SHA256 MONO_TARBALL MONO_SHA256 MONO_VERSION
# JOBS. Results: /out/host-test/*.txt and summary.json; codes and counts only.
set -euo pipefail

fail() { echo "host-test: $*" >&2; exit 1; }
log() { printf '%s %s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$*" | tee -a /out/progress.log; }
: "${FFMPEG_TARBALL:?}" "${FFMPEG_SHA256:?}" "${MONO_TARBALL:?}" "${MONO_SHA256:?}" "${MONO_VERSION:?}"
JOBS=${JOBS:-8}
. /scripts/ffmpeg-components.sh
out=/out/host-test
mkdir -p "$out" /out/mftest
wine_src=/work/wine-cross/install/usr
[[ -x $wine_src/bin/wine ]] || fail "no host Wine in the ps5steam-runtime-work volume (scripts/runtime_build.py template)"
[[ -f /work/template/prefix/system.reg ]] || fail "no template prefix in the ps5steam-runtime-work volume"

log "host-test: media"
media=/out/mftest
if [[ ! -f $media/test.mp4 || ! -f $media/test.webm ]]; then
    common=(-hide_banner -loglevel error -y -f lavfi -i testsrc2=size=1280x720:rate=30 -f lavfi -i sine=f=440:sample_rate=48000 -t 2 -threads 1 -fflags +bitexact -map_metadata -1)
    ffmpeg "${common[@]}" -c:v libx264 -profile:v high -pix_fmt yuv420p -preset medium -flags +bitexact \
        -c:a aac -b:a 128k -ar 48000 -movflags +faststart "$media/test.mp4"
    ffmpeg "${common[@]}" -c:v libvpx -b:v 1M -c:a libvorbis -ar 48000 "$media/test.webm"
fi
log "host-test: mftest.exe"
x86_64-w64-mingw32-gcc -O2 -municode -Wall -Werror -Wl,--no-insert-timestamp -o "$media/mftest.exe" /scripts/mftest.c \
    -lmfplat -lmfreadwrite -lmfuuid -lole32 || fail "mftest.exe"
x86_64-w64-mingw32-strip "$media/mftest.exe"
(cd "$media" && sha256sum mftest.exe test.mp4 test.webm > SHA256SUMS)

log "host-test: host Wine copy"
rm -rf /opt/wine; cp -a "$wine_src" /opt/wine
wine=/opt/wine/bin/wine
unix=/opt/wine/lib/wine/x86_64-unix

log "host-test: FFmpeg for Linux x86-64"
# Kept under /out between runs (the emulated build takes minutes), keyed by its inputs.
ff=/out/host-ffmpeg
stamp=$(printf '%s\n' "$FFMPEG_SHA256" "$FFMPEG_COMPONENTS" "$(gcc --version | head -1)" | sha256sum | cut -c1-64)
if [[ $(cat "$ff/root/.stamp" 2>/dev/null) != "$stamp" ]]; then
    rm -rf "$ff"; mkdir -p "$ff/src" "$ff/build"
    echo "$FFMPEG_SHA256  /downloads/$FFMPEG_TARBALL" | sha256sum --check --strict --quiet || fail "FFmpeg hash"
    tar -xJf "/downloads/$FFMPEG_TARBALL" -C "$ff/src" --strip-components=1
    # shellcheck disable=SC2086
    (cd "$ff/build" && "$ff/src/configure" --prefix="$ff/root" $FFMPEG_COMPONENTS --pkg-config=false > "$ff/configure.log" 2>&1) ||
        { tail -20 "$ff/build/ffbuild/config.log" >&2; fail "FFmpeg configure"; }
    make -C "$ff/build" -j"$JOBS" install > "$ff/make.log" 2>&1 || { tail -20 "$ff/make.log" >&2; fail "FFmpeg make"; }
    echo "$stamp" > "$ff/root/.stamp"
fi

log "host-test: winedmo.so"
build=/work/wine-cross/build source=/work/wine-cross/source dmo=/tmp/winedmo
mkdir -p "$dmo"; : > "$out/winedmo-build.txt"
flags=(-m64 -I"$build/dlls/winedmo" -I"$source/dlls/winedmo" -I"$build/include" -I"$source/include" -I"$ff/root/include"
       -D__WINESRC__ -DWINE_UNIX_LIB -DHAVE_FFMPEG=1 -DHAVE_LIBAVCODEC_BSF_H=1 -Wall -pipe -fcf-protection=none -fvisibility=hidden
       -fno-stack-protector -fno-strict-aliasing -gdwarf-4 -fPIC -fasynchronous-unwind-tables -g -O2)
for unit in unixlib unix_demuxer unix_media_type; do
    gcc "${flags[@]}" -c -o "$dmo/$unit.o" "$source/dlls/winedmo/$unit.c" 2>> "$out/winedmo-build.txt" || fail "winedmo $unit.c"
done
gcc -m64 -o "$dmo/winedmo.so" -shared -Wl,-Bsymbolic -Wl,-soname,winedmo.so -Wl,-z,defs "$dmo"/*.o "$unix/ntdll.so" \
    -L"$ff/root/lib" -lavformat -lavcodec -lavutil -lm -lpthread 2>> "$out/winedmo-build.txt" || fail "winedmo.so link"

prefix_copy() { # prefix_copy NAME: a fresh copy of the template prefix for the prospero user
    rm -rf "/tmp/prefix-$1"; cp -a /work/template/prefix "/tmp/prefix-$1"
    # The template keeps its in-prefix links as .pw-symlinks tables (make_template.py:
    # dosdevices c: and z:); a host Wine needs them as links again.
    find "/tmp/prefix-$1" -name .pw-symlinks | while read -r table; do
        while IFS=$'\t' read -r name target; do ln -sfn "$target" "$(dirname "$table")/$name"; done < "$table"
    done
    chown -R prospero:prospero "/tmp/prefix-$1"
}
wine_done() { # wine_done PREFIX: wait for its wineserver (it saves the registry) before removing it
    runuser -u prospero -- env -i PATH=/opt/wine/bin:/usr/bin:/bin HOME=/home/prospero WINEPREFIX="$1" /opt/wine/bin/wineserver -w || true
}
as_wine() { # as_wine PREFIX TIMEOUT ARGS...: Wine as the prospero user, codes only on stdout
    local prefix=$1 limit=$2; shift 2
    timeout "$limit" runuser -u prospero -- env -i PATH=/opt/wine/bin:/usr/bin:/bin HOME=/home/prospero USER=prospero \
        WINEPREFIX="$prefix" WINEDEBUG="${WINEDEBUG_TEST:--all}" WINEDLLOVERRIDES="winemenubuilder.exe=d;mshtml=" \
        "$wine" "$@"
}
mf_run() { # mf_run NAME FILE MODE: one mftest configuration
    local name=$1 file=$2 mode=$3 prefix=/tmp/prefix-$1
    rm -f "$out/mftest-$name.txt" "$out/reg-$name.txt"
    prefix_copy "$name"
    cp "$media/mftest.exe" "$media/$file" "$prefix/drive_c/"
    if [[ $name != base ]]; then cp "$dmo/winedmo.so" "$unix/winedmo.so"; else rm -f "$unix/winedmo.so"; fi
    if [[ $name == gst || $name == webm || $name == nv12 ]]; then
        cp "/out/template-0.2.0-ps5steam.4/disable-gst-byte-stream-handler.reg" "$prefix/drive_c/gst.reg"
        as_wine "$prefix" 600 reg import 'C:\gst.reg' > /dev/null 2>&1 || echo "reg import failed" >> "$out/mftest-$name.txt"
        as_wine "$prefix" 600 reg query 'HKCU\Software\Wine\MediaFoundation' /v DisableGstByteStreamHandler \
            > "$out/reg-$name.txt" 2>&1 || true
    fi
    log "host-test: mftest $name"
    set +e
    WINEDEBUG_TEST=err+all,fixme-all as_wine "$prefix" 900 'C:\mftest.exe' "C:\\$file" "$mode" > /dev/null 2> "$out/wine-$name.log"
    echo "exit $?" > "$out/exit-$name.txt"
    set -e
    wine_done "$prefix"
    cp "$prefix/drive_c/mftest.txt" "$out/mftest-$name.txt" 2>/dev/null || echo "no mftest.txt" >> "$out/mftest-$name.txt"
    rm -rf "$prefix"
}
mf_run base test.mp4 rgb32
mf_run dmo test.mp4 rgb32
mf_run gst test.mp4 rgb32
mf_run nv12 test.mp4 nv12
mf_run webm test.webm rgb32

log "host-test: Wine Mono $MONO_VERSION"
echo "$MONO_SHA256  /downloads/$MONO_TARBALL" | sha256sum --check --strict --quiet || fail "Wine Mono hash"
# The runtime's layout: the shared folder in Wine's data directory (<runtime>/win/wine/
# share/wine/mono/wine-mono-<version>), which mscoree finds through WINEDATADIR
# (dlls/mscoree/metahost.c get_mono_path_datadir); no registry value, no msi.
rm -rf /tmp/mono-x /opt/wine/share/wine/mono /opt/hello; mkdir -p /tmp/mono-x /opt/hello
tar -xJf "/downloads/$MONO_TARBALL" -C /tmp/mono-x
cp /scripts/hello.cs /opt/hello/hello.cs; chown -R prospero:prospero /opt/hello; chmod -R a+rX /tmp/mono-x
prefix_copy mono
set +e
# Without Mono (runtime .3): the message Brothers ends with ("Wine Mono is not installed").
WINEDEBUG_TEST=err+all as_wine /tmp/prefix-mono 120 "/tmp/mono-x/wine-mono-$MONO_VERSION/lib/mono/4.5/mcs.exe" > "$out/mono-none.txt" 2>&1
echo "exit $?" >> "$out/mono-none.txt"
mkdir -p /opt/wine/share/wine/mono; mv "/tmp/mono-x/wine-mono-$MONO_VERSION" /opt/wine/share/wine/mono/
mcs='Z:\opt\wine\share\wine\mono\wine-mono-'"$MONO_VERSION"'\lib\mono\4.5\mcs.exe'
log "host-test: mcs.exe"
for bits in 64 32; do
    platform=x64; [[ $bits == 64 ]] || platform=x86
    WINEDEBUG_TEST=err+all as_wine /tmp/prefix-mono 1800 "$mcs" -platform:$platform -out:'Z:\opt\hello\hello'"$bits"'.exe' \
        'Z:\opt\hello\hello.cs' > "$out/mono-mcs$bits.txt" 2>&1
    echo "exit $?" >> "$out/mono-mcs$bits.txt"
done
for bits in 64 32; do
    log "host-test: hello$bits.exe"
    WINEDEBUG_TEST=err+all as_wine /tmp/prefix-mono 1800 'Z:\opt\hello\hello'"$bits"'.exe' > "$out/mono-hello$bits.txt" 2>&1
    echo "exit $?" >> "$out/mono-hello$bits.txt"
done
set -e
wine_done /tmp/prefix-mono
rm -rf /tmp/prefix-mono

python3 - "$out" <<'PY'
import json, re, sys
from pathlib import Path
out = Path(sys.argv[1])
summary = {}
for name in ("base", "dmo", "gst", "nv12", "webm"):
    text = (out / f"mftest-{name}.txt").read_text(errors="replace") if (out / f"mftest-{name}.txt").is_file() else ""
    steps = {m.group(1).strip(): m.group(2) for m in re.finditer(r"^(\S[^\n]*?)\s+(0x[0-9a-f]{8})", text, re.M)}
    frames = re.search(r"^video frames\s+(\d+)", text, re.M)
    summary[f"mftest-{name}"] = {"result": "OK" if "result OK" in text else "FAIL", "steps": steps,
                                 "frames": int(frames.group(1)) if frames else None,
                                 "exit": (out / f"exit-{name}.txt").read_text().strip() if (out / f"exit-{name}.txt").is_file() else None}
for name in ("none", "mcs64", "mcs32", "hello64", "hello32"):
    path = out / f"mono-{name}.txt"
    text = path.read_text(errors="replace") if path.is_file() else ""
    summary[f"mono-{name}"] = {"exit": (re.findall(r"^exit (\d+)", text, re.M) or [None])[-1],
                               "hello": "hello from .NET" in text,
                               "not_installed": "Wine Mono is not installed" in text}
(out / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
print(json.dumps(summary, indent=1))
PY
log "host-test: done"
