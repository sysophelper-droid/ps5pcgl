#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# PS5 PC Game Launcher - host test of runtime .4 video, PC5's Media Foundation port
# (scripts/codecs_build.py media-host-test; .local/runtime04/video/INTEGRATION.md) in the
# host-test image (scripts/codecs/Dockerfile.mfhost, linux/amd64): the template's host Wine
# (ps5steam-runtime-work, read-only at /work) in copies of the template prefix, with
#   - winegstreamer.so: the Unix sources Wine patches 0490 + 0491 make (copied out by the
#     media stage: /out/media-ps5/winegstreamer-src), compiled for Linux x86-64;
#   - winedmo.so: Wine's own, as in the earlier host test;
#   - both linked with FFmpeg 8.1.3 (the media stage's checkout, /mw read-only, commit
#     FFMPEG_COMMIT) built here for Linux with the decoders and demuxers the test media and
#     the usual game formats need, --disable-x86asm (emulated build; the PS5 build has all
#     of FFmpeg's demuxers, decoders, parsers and bitstream filters, with assembly);
#   - winegstreamer.dll (PE, i386 + x86_64) from the media stage, in Wine's library folders
#     and, as PC5's template has them, in the prefix's system32 and syswow64;
#   - /video/prefix-media.reg appended to system.reg (PC5's way, title/pc5_game.c).
# Configurations, each in a fresh copy of the template prefix:
#   media       the .4 target: everything above, no DisableGstByteStreamHandler
#   media-nv12  as media, video output NV12
#   media-dmo   as media + DisableGstByteStreamHandler=1 (the two console prefixes that
#               kept the value from the 2026-10-27 winedmo trial): winedmo demuxes
#   media-nofile as media without winegstreamer.dll in system32/syswow64
#   media-noreg as media without prefix-media.reg (control: no decoder registered)
#   media-webm  as media with test.webm (VP8 + Vorbis)
#   media-x86   as media with a 32-bit mftest.exe (WoW64: the Wow6432Node registrations)
# Also: regsvr32 winegstreamer.dll (64- and 32-bit) in a copy of the prefix, and the
# system.reg sections it adds compared with prefix-media.reg (reg-compare.json).
# Every copy has .update-timestamp "disable": no wineboot update, as on the console.
# Mounts: /work (ro), /mw (ro), /scripts (ro), /video (ro), /out (rw: .toolchain/codecs).
# Inputs (environment): FFSRC FFMPEG_COMMIT JOBS. Results: /out/media-host/; codes and counts.
set -euo pipefail

fail() { echo "media-host-test: $*" >&2; exit 1; }
log() { printf '%s %s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$*" | tee -a /out/progress.log; }
: "${FFSRC:?}" "${FFMPEG_COMMIT:?}"
JOBS=${JOBS:-8}
out=/out/media-host
media=/out/mftest
src=/out/media-ps5/winegstreamer-src
mkdir -p "$out"
wine_src=/work/wine-cross/install/usr
[[ -x $wine_src/bin/wine ]] || fail "no host Wine in the ps5steam-runtime-work volume (scripts/runtime_build.py template)"
[[ -f /work/template/prefix/system.reg ]] || fail "no template prefix in the ps5steam-runtime-work volume"
[[ -f $media/mftest.exe && -f $media/test.mp4 ]] || fail "no mftest.exe/test.mp4: run codecs_build.py host-test once"
(cd "$media" && sha256sum --check --strict --quiet SHA256SUMS) || fail "mftest files differ from their SHA256SUMS"
[[ -f $src/ffmpeg_main.c && -f /out/media-ps5/pe/x86_64-windows/winegstreamer.dll ]] || fail "run codecs_build.py media first"
[[ -f /video/prefix-media.reg ]] || fail "no /video/prefix-media.reg"
[[ $(cat "$FFSRC/.git/HEAD" 2>/dev/null) == "$FFMPEG_COMMIT" ]] || fail "$FFSRC is not FFmpeg $FFMPEG_COMMIT"

log "media-host-test: FFmpeg $FFMPEG_COMMIT for Linux x86-64"
FFMPEG_HOST="--enable-static --disable-shared --enable-pic --enable-pthreads --disable-autodetect --disable-programs
 --disable-doc --disable-debug --disable-network --disable-avdevice --disable-avfilter --disable-everything
 --enable-swscale --enable-swresample --enable-bsfs --enable-protocol=file
 --enable-demuxer=mov,matroska,asf,avi,wav,mp3,mpegps,mpegts,ogg
 --enable-decoder=h264,aac,mp3,mp3float,vp8,vp9,vorbis,opus,wmv1,wmv2,wmv3,vc1,wmav1,wmav2,mpeg1video,mpeg2video,pcm_s16le,pcm_f32le
 --enable-parser=h264,aac,mpegaudio,vp8,vp9,vc1,mpegvideo,vorbis,opus
 --disable-x86asm --pkg-config=false"
ff=$out/ffmpeg
stamp=$(printf '%s\n' "$FFMPEG_COMMIT" "$FFMPEG_HOST" "$(gcc --version | head -1)" | sha256sum | cut -c1-64)
if [[ $(cat "$ff/root/.stamp" 2>/dev/null) != "$stamp" ]]; then
    rm -rf "$ff"; mkdir -p "$ff/build"
    # shellcheck disable=SC2086
    (cd "$ff/build" && "$FFSRC/configure" --prefix="$ff/root" $FFMPEG_HOST > "$ff/configure.log" 2>&1) ||
        { tail -20 "$ff/build/ffbuild/config.log" >&2; fail "FFmpeg configure"; }
    for licence in GPL NONFREE VERSION3; do grep -q "^#define CONFIG_$licence 0$" "$ff/build/config.h" || fail "CONFIG_$licence"; done
    make -C "$ff/build" -j"$JOBS" install > "$ff/make.log" 2>&1 || { tail -20 "$ff/make.log" >&2; fail "FFmpeg make"; }
    echo "$stamp" > "$ff/root/.stamp"
fi

log "media-host-test: host Wine copy, winegstreamer.so, winedmo.so"
rm -rf /opt/wine; cp -a "$wine_src" /opt/wine
wine=/opt/wine/bin/wine
unix=/opt/wine/lib/wine/x86_64-unix
build=/work/wine-cross/build source=/work/wine-cross/source objs=/tmp/media-objs
rm -rf "$objs"; mkdir -p "$objs/gst" "$objs/dmo"; : > "$out/build.txt"
common=(-m64 -I"$build/include" -I"$source/include" -I"$ff/root/include" -D__WINESRC__ -DWINE_UNIX_LIB -D_REENTRANT
        -DHAVE_FFMPEG=1 -DHAVE_LIBAVCODEC_BSF_H=1 -Wall -pipe -fcf-protection=none -fvisibility=hidden
        -fno-stack-protector -fno-strict-aliasing -gdwarf-4 -fPIC -fasynchronous-unwind-tables -g -O2)
for unit in ffmpeg_format ffmpeg_main ffmpeg_parser ffmpeg_transform; do
    gcc "${common[@]}" -I"$src" -c -o "$objs/gst/$unit.o" "$src/$unit.c" 2>> "$out/build.txt" || fail "winegstreamer $unit.c"
done
for unit in unixlib unix_demuxer unix_media_type; do
    gcc "${common[@]}" -I"$build/dlls/winedmo" -I"$source/dlls/winedmo" -c -o "$objs/dmo/$unit.o" \
        "$source/dlls/winedmo/$unit.c" 2>> "$out/build.txt" || fail "winedmo $unit.c"
done
fflibs=(-L"$ff/root/lib" -lavformat -lavcodec -lswscale -lswresample -lavutil -lm -lpthread)
gcc -m64 -o "$objs/winegstreamer.so" -shared -Wl,-Bsymbolic -Wl,-soname,winegstreamer.so -Wl,-z,defs "$objs"/gst/*.o \
    "$unix/ntdll.so" "${fflibs[@]}" 2>> "$out/build.txt" || fail "winegstreamer.so link"
gcc -m64 -o "$objs/winedmo.so" -shared -Wl,-Bsymbolic -Wl,-soname,winedmo.so -Wl,-z,defs "$objs"/dmo/*.o \
    "$unix/ntdll.so" "${fflibs[@]}" 2>> "$out/build.txt" || fail "winedmo.so link"
nm -D --defined-only "$objs/winegstreamer.so" > "$out/winegstreamer.so.exports"     # (no pipe into grep -q: pipefail)
grep -q ' __wine_unix_call_funcs$' "$out/winegstreamer.so.exports" || fail "winegstreamer.so exports no __wine_unix_call_funcs"
cp "$objs/winegstreamer.so" "$objs/winedmo.so" "$unix/"
for arch in i386 x86_64; do cp "/out/media-ps5/pe/$arch-windows/winegstreamer.dll" "/opt/wine/lib/wine/$arch-windows/"; done

prefix_copy() { # prefix_copy NAME: a fresh copy of the template prefix for the prospero user
    rm -rf "/tmp/prefix-$1"; cp -a /work/template/prefix "/tmp/prefix-$1"
    find "/tmp/prefix-$1" -name .pw-symlinks | while read -r table; do
        while IFS=$'\t' read -r name target; do ln -sfn "$target" "$(dirname "$table")/$name"; done < "$table"
    done
    # No wineboot update, as on the console (a title never runs it): without this the host
    # Wine's first start in the copy (the template has no .update-timestamp) reinstalls
    # wine.inf, which registers winegstreamer.dll by itself and hides what the console lacks.
    echo disable > "/tmp/prefix-$1/.update-timestamp"
    chown -R prospero:prospero "/tmp/prefix-$1"
}
wine_done() {
    runuser -u prospero -- env -i PATH=/opt/wine/bin:/usr/bin:/bin HOME=/home/prospero WINEPREFIX="$1" /opt/wine/bin/wineserver -w || true
}
as_wine() { # as_wine PREFIX TIMEOUT ARGS...
    local prefix=$1 limit=$2; shift 2
    timeout "$limit" runuser -u prospero -- env -i PATH=/opt/wine/bin:/usr/bin:/bin HOME=/home/prospero USER=prospero \
        WINEPREFIX="$prefix" WINEDEBUG="${WINEDEBUG_TEST:--all}" WINEDLLOVERRIDES="winemenubuilder.exe=d;mshtml=" \
        "$wine" "$@"
}
dll_files() { # dll_files PREFIX: winegstreamer.dll where PC5's template has it
    cp /out/media-ps5/pe/x86_64-windows/winegstreamer.dll "$1/drive_c/windows/system32/"
    cp /out/media-ps5/pe/i386-windows/winegstreamer.dll "$1/drive_c/windows/syswow64/"
    chown prospero:prospero "$1"/drive_c/windows/{system32,syswow64}/winegstreamer.dll
}
mf_run() { # mf_run NAME FILE MODE
    local name=$1 file=$2 mode=$3 prefix=/tmp/prefix-$1
    rm -f "$out/mftest-$name.txt"
    prefix_copy "$name"
    cp "$media/mftest.exe" "$media/$file" "$prefix/drive_c/"
    [[ $name != media-x86 ]] || cp "$out/mftest32.exe" "$prefix/drive_c/mftest.exe"
    [[ $name == media-nofile ]] || dll_files "$prefix"
    [[ $name == media-noreg ]] || cat /video/prefix-media.reg >> "$prefix/system.reg"
    if [[ $name == media-dmo ]]; then
        cp "/out/template-0.2.0-ps5steam.4/disable-gst-byte-stream-handler.reg" "$prefix/drive_c/gst.reg"
        as_wine "$prefix" 600 reg import 'C:\gst.reg' > /dev/null 2>&1 || echo "reg import failed" >> "$out/mftest-$name.txt"
    fi
    log "media-host-test: mftest $name"
    set +e
    WINEDEBUG_TEST=err+all,fixme-all as_wine "$prefix" 900 'C:\mftest.exe' "C:\\$file" "$mode" > /dev/null 2> "$out/wine-$name.log"
    echo "exit $?" > "$out/exit-$name.txt"
    set -e
    wine_done "$prefix"
    cp "$prefix/drive_c/mftest.txt" "$out/mftest-$name.txt" 2>/dev/null || echo "no mftest.txt" >> "$out/mftest-$name.txt"
    rm -rf "$prefix"
}
# A 32-bit mftest.exe (WoW64 through the IA-32 DBT): the Wow6432Node registrations.
i686-w64-mingw32-gcc -O2 -municode -Wall -Werror -Wl,--no-insert-timestamp -o "$out/mftest32.exe" /scripts/mftest.c \
    -lmfplat -lmfreadwrite -lmfuuid -lole32 || fail "mftest32.exe"
i686-w64-mingw32-strip "$out/mftest32.exe"
mf_run media test.mp4 rgb32
mf_run media-nv12 test.mp4 nv12
mf_run media-dmo test.mp4 rgb32
mf_run media-nofile test.mp4 rgb32
mf_run media-noreg test.mp4 rgb32
mf_run media-webm test.webm rgb32
mf_run media-x86 test.mp4 rgb32

log "media-host-test: regsvr32 winegstreamer.dll"
prefix_copy reg
dll_files /tmp/prefix-reg
set +e
for regsvr32 in regsvr32 'C:\windows\syswow64\regsvr32.exe'; do
    WINEDEBUG_TEST=err+all as_wine /tmp/prefix-reg 900 "$regsvr32" /s winegstreamer.dll >> "$out/regsvr32.txt" 2>&1
    echo "$regsvr32 exit $?" >> "$out/regsvr32.txt"
done
set -e
wine_done /tmp/prefix-reg
python3 - /work/template/prefix/system.reg /tmp/prefix-reg/system.reg /video/prefix-media.reg "$out" <<'PY'
import json, sys
from pathlib import Path
def sections(text):
    out, cur = {}, None
    for line in text.splitlines():
        if line.startswith("[") and "]" in line:
            cur = line[:line.rindex("]") + 1]; out[cur] = []
        elif cur is not None and line and not line.startswith("#time="):
            out[cur].append(line)
    return out
before, after, pc5 = (sections(Path(p).read_text(encoding="latin-1")) for p in sys.argv[1:4])
added = {k: v for k, v in after.items() if before.get(k) != v}
media = {k: v for k, v in added.items() if k.startswith("[Software\\\\Classes\\\\")}
ours = Path(sys.argv[4]) / "prefix-media.regsvr32.reg"
ours.write_text("".join("\n" + "\n".join([k] + v) + "\n" for k, v in media.items()), encoding="latin-1")
result = {"regsvr32_sections": len(media), "other_sections_changed": sorted(set(added) - set(media)),
          "pc5_sections": len(pc5), "only_regsvr32": sorted(set(media) - set(pc5)), "only_pc5": sorted(set(pc5) - set(media)),
          "different_values": sorted(k for k in set(media) & set(pc5) if media[k] != pc5[k])}
result["same_keys"] = not result["only_regsvr32"] and not result["only_pc5"]
(Path(sys.argv[4]) / "reg-compare.json").write_text(json.dumps(result, indent=2) + "\n")
print(json.dumps({k: (v if not isinstance(v, list) else len(v)) for k, v in result.items()}))
PY
rm -rf /tmp/prefix-reg

python3 - "$out" <<'PY'
import json, re, sys
from pathlib import Path
out = Path(sys.argv[1])
summary = {}
for name in ("media", "media-nv12", "media-dmo", "media-nofile", "media-noreg", "media-webm", "media-x86"):
    text = (out / f"mftest-{name}.txt").read_text(errors="replace") if (out / f"mftest-{name}.txt").is_file() else ""
    failed = {m.group(1).strip(): m.group(2) for m in re.finditer(r"^(\S[^\n]*?)\s+(0x[0-9a-f]{8}) FAIL$", text, re.M)}
    frames = re.search(r"^video frames\s+(\d+)", text, re.M)
    samples = re.search(r"^audio samples per channel\s+(\d+)", text, re.M)
    log = (out / f"wine-{name}.log").read_text(errors="replace") if (out / f"wine-{name}.log").is_file() else ""
    summary[f"mftest-{name}"] = {"result": "OK" if "result OK" in text else "FAIL",
                                 "frames": int(frames.group(1)) if frames else None,
                                 "audio_samples": int(samples.group(1)) if samples else None,
                                 "failed_steps": failed,
                                 "not_registered": sorted(set(re.findall(r"class (\{[0-9a-fA-F-]+\}) not registered", log))),
                                 "exit": (out / f"exit-{name}.txt").read_text().strip() if (out / f"exit-{name}.txt").is_file() else None}
summary["reg-compare"] = json.loads((out / "reg-compare.json").read_text())
(out / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
print(json.dumps(summary, indent=1))
PY
(cd "$out" && sha256sum "$objs/winegstreamer.so" "$objs/winedmo.so" > host-modules.SHA256SUMS)
log "media-host-test: done"
