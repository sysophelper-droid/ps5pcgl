# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime .4 preparation on the host: FFmpeg (LGPL) for the PS5, winedmo.prx, the
DisableGstByteStreamHandler value, mftest.exe and Wine Mono (scripts/codecs_build.py,
scripts/codecs/*). No network and no Docker: the builds themselves are recorded in
docs/research/VIDEO_CODECS.md ("Postęp nocy 2026-10-27") and docs/research/WINE_MONO.md;
here the logic around them runs on synthetic inputs."""
from __future__ import annotations

import io
import json
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(ROOT / "scripts/codecs"))
import codecs_build as cb  # noqa: E402
import prx_report as pr  # noqa: E402

cb.say = lambda message: None
SCRIPTS = ROOT / "scripts/codecs"


class Pins(unittest.TestCase):
    def test_every_input_is_pinned(self):
        for name, url, digest in cb.pinned():
            self.assertTrue(url.startswith("https://"), url)
            self.assertTrue(name and "/" not in name, name)
            if not name.endswith(".asc"):           # the signature is verified with gpg instead
                self.assertRegex(digest, r"^[0-9a-f]{64}$", name)

    def test_mono_version_is_wine_11_17s(self):
        # dlls/mscoree/mscoree_private.h WINE_MONO_VERSION and appwiz.cpl's MONO_SHA at 490f6d5.
        self.assertEqual(cb.WINE_MONO["version"], "11.3.0")
        self.assertEqual(cb.WINE_MONO["msi_sha256"], "df2dfc1665c2511882e7cabd56eafd0c0a3d94e5a7e86f969277f6c189d418d3")
        self.assertIn(cb.WINE_MONO["version"], cb.WINE_MONO["file"])

    def test_pins_are_in_third_party(self):
        text = (ROOT / "THIRD_PARTY.md").read_text()
        for digest in (cb.FFMPEG["sha256"], cb.WINE_MONO["sha256"], cb.WINE_MONO["copying_sha256"]):
            self.assertIn(digest, text)

    def test_runtime_versions(self):
        self.assertEqual(cb.DEPLOYED_VERSION, "0.2.0-ps5steam.3")
        self.assertEqual(cb.RUNTIME_VERSION, "0.2.0-ps5steam.4")

    def test_fetch_refuses_a_wrong_digest(self):
        with tempfile.TemporaryDirectory() as tmp:
            opener = lambda url: io.BytesIO(b"not the release")  # noqa: E731
            with self.assertRaises(cb.BuildError):
                cb.fetch_one("x.tar.xz", "https://example.invalid/x", "0" * 64, Path(tmp), opener)
            self.assertEqual(list(Path(tmp).iterdir()), [])     # nothing half-written stays

    def test_fetch_keeps_a_matching_file(self):
        with tempfile.TemporaryDirectory() as tmp:
            data = b"pinned"
            digest = __import__("hashlib").sha256(data).hexdigest()
            path = cb.fetch_one("x", "https://example.invalid/x", digest, Path(tmp), lambda url: io.BytesIO(data))
            self.assertEqual(path.read_bytes(), data)
            cb.fetch_one("x", "https://example.invalid/x", digest, Path(tmp), lambda url: self.fail("downloaded again"))


class FFmpegConfiguration(unittest.TestCase):
    def components(self) -> str:
        text = (SCRIPTS / "ffmpeg-components.sh").read_text()
        return re.search(r'FFMPEG_COMPONENTS="([^"]*)"', text).group(1)

    def test_lgpl_only(self):
        args = self.components().split()
        for forbidden in ("--enable-gpl", "--enable-nonfree", "--enable-version3"):
            self.assertNotIn(forbidden, args)
        script = (SCRIPTS / "build-codecs-ps5.sh").read_text()
        for check in ("CONFIG_GPL 0", "CONFIG_NONFREE 0", "CONFIG_VERSION3 0", "LGPL version 2.1 or later"):
            self.assertIn(check, script)

    def test_components(self):
        args = dict(a.split("=", 1) for a in self.components().split() if "=" in a)
        self.assertEqual(set(args["--enable-decoder"].split(",")), {"h264", "aac", "vp8", "vp9"})
        self.assertEqual(set(args["--enable-demuxer"].split(",")), {"mov", "matroska"})
        # What winedmo's demuxer asks for by name (dlls/winedmo/unix_demuxer.c).
        self.assertIn("h264_mp4toannexb", args["--enable-bsf"].split(","))
        self.assertIn("null", args["--enable-bsf"].split(","))
        flags = self.components().split()
        for flag in ("--disable-everything", "--disable-autodetect", "--disable-network", "--disable-programs", "--disable-x86asm"):
            self.assertIn(flag, flags)

    def test_webkit_only_libc_is_turned_off(self):
        text = (SCRIPTS / "build-codecs-ps5.sh").read_text()
        off = re.search(r'FFMPEG_CONFIG_OFF="([^"]*)"', text).group(1).split()
        self.assertEqual(set(off), {"HAVE_ARC4RANDOM_BUF", "HAVE_MKSTEMP", "HAVE_TEMPNAM"})

    def test_runtime_trees_are_mounted_read_only(self):
        command = cb.container_command("winedmo", 4)
        mounts = [command[i + 1] for i, part in enumerate(command) if part == "-v"]
        self.assertIn(f"{cb.WINEPS5_PATCHED_VOLUME}:{cb.upstream_root().rsplit('/', 1)[0]}:ro", mounts)
        self.assertIn(f"{cb.WINEPS5_DEPS_VOLUME}:/work:ro", mounts)
        self.assertIn(f"{cb.SCRIPTS}:/scripts:ro", mounts)
        self.assertEqual(command[-1], "winedmo")

    def test_shell_scripts_parse(self):
        for name in ("build-codecs-ps5.sh", "host-test.sh", "ffmpeg-components.sh"):
            subprocess.run(["bash", "-n", str(SCRIPTS / name)], check=True)


class Registry(unittest.TestCase):
    def test_reg_file(self):
        text = cb.registry_text()
        self.assertTrue(text.startswith("Windows Registry Editor Version 5.00\r\n"))
        self.assertIn("[HKEY_CURRENT_USER\\Software\\Wine\\MediaFoundation]\r\n", text)
        self.assertIn('"DisableGstByteStreamHandler"=dword:00000001\r\n', text)

    def test_user_reg_fragment(self):
        fragment = cb.user_reg_fragment(1700000000)
        self.assertTrue(fragment.startswith("[Software\\\\Wine\\\\MediaFoundation] 1700000000\n"))
        self.assertIn('"DisableGstByteStreamHandler"=dword:00000001\n', fragment)

    def test_mono_fallback(self):
        text = cb.mono_registry_text()
        self.assertIn("[HKEY_CURRENT_USER\\Software\\Wine\\Mono]\r\n", text)
        self.assertIn('"RuntimePath"="Z:\\\\app0\\\\win\\\\wine\\\\share\\\\wine\\\\mono\\\\wine-mono-11.3.0"', text)

    def test_registry_files(self):
        with tempfile.TemporaryDirectory() as tmp:
            old = cb.OUT
            cb.OUT = Path(tmp)
            try:
                cb.registry_cmd(None)
            finally:
                cb.OUT = old
            out = Path(tmp) / f"template-{cb.RUNTIME_VERSION}"
            data = (out / "disable-gst-byte-stream-handler.reg").read_bytes()
            self.assertEqual(data[:2], b"\xff\xfe")
            self.assertEqual(data[2:].decode("utf-16-le"), cb.registry_text())
            meta = json.loads((out / "registry.json").read_text())
            self.assertEqual((meta["value"], meta["data"], meta["deployed"]), ("DisableGstByteStreamHandler", 1, False))


class Stage(unittest.TestCase):
    def test_stage_layout(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            winedmo = tmp / "winedmo.prx"; winedmo.write_bytes(b"prx")
            ff = tmp / "ff"; (ff / "licenses").mkdir(parents=True)
            for name in ("COPYING.LGPLv2.1", "LICENSE.md", "CREDITS"):
                (ff / "licenses" / name).write_text(name)
            (ff / "PROVENANCE.txt").write_text("ffmpeg")
            top = f"wine-mono-{cb.WINE_MONO['version']}"
            mono = tmp / "mono.tar.xz"
            with tarfile.open(mono, "w:xz") as archive:
                for name, data in ((f"{top}/bin/libmono-2.0-x86_64.dll", b"MZ"), (f"{top}/lib/mono/4.5/mscorlib.dll", b"MZ")):
                    info = tarfile.TarInfo(name); info.size = len(data); archive.addfile(info, io.BytesIO(data))
            copying = tmp / "COPYING"; copying.write_text("licences")
            reg = tmp / "reg"; reg.mkdir(); (reg / "registry.json").write_text("{}")
            manifest = cb.stage_files(winedmo, ff, mono, copying, reg, tmp / "stage")
            files = manifest["files"]
            self.assertIn("data/homebrew/PPSA99995/win/wine/lib/wine/x86_64-unix/winedmo.prx", files)
            self.assertIn(f"data/homebrew/PPSA99995/win/wine/share/wine/mono/{top}/bin/libmono-2.0-x86_64.dll", files)
            self.assertIn("data/homebrew/PPSA99995/win/wine/share/wine/licenses/ffmpeg/COPYING.LGPLv2.1", files)
            self.assertIn("data/homebrew/PPSA99995/win/wine/share/wine/licenses/wine-mono/COPYING", files)
            self.assertIn("template/registry.json", files)
            self.assertFalse(manifest["deployed"])
            self.assertEqual(manifest["runtime_version"], "0.2.0-ps5steam.4")
            self.assertEqual(json.loads((tmp / "stage/stage.json").read_text())["count"], len(files))

    def test_stage_refuses_unsafe_tar(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            winedmo = tmp / "w.prx"; winedmo.write_bytes(b"x")
            ff = tmp / "ff"; (ff / "licenses").mkdir(parents=True)
            for name in ("COPYING.LGPLv2.1", "LICENSE.md", "CREDITS"):
                (ff / "licenses" / name).write_text("x")
            (ff / "PROVENANCE.txt").write_text("x")
            mono = tmp / "m.tar"
            with tarfile.open(mono, "w") as archive:
                info = tarfile.TarInfo(f"wine-mono-{cb.WINE_MONO['version']}/../../escape"); info.size = 1
                archive.addfile(info, io.BytesIO(b"x"))
            reg = tmp / "reg"; reg.mkdir()
            with self.assertRaises(cb.BuildError):
                cb.stage_files(winedmo, ff, mono, None, reg, tmp / "stage")


class PrxReport(unittest.TestCase):
    def test_raw_syscalls(self):
        listing = ("0000000000001000 <__wine_syscall_dispatcher>:\n    1000:\tsyscall\n"
                   "0000000000002000 <av_thing>:\n    2000:\tmovq %rax, %rbx\n"
                   "0000000000003000 <bad_function>:\n    3000:\tsyscall\n")
        self.assertEqual(pr.raw_syscalls(listing), ["bad_function"])

    def test_report_without_files(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            log = tmp / "link.log"
            log.write_text("ld.lld: warning: undefined symbol: gmtime_r\nerror: no public SDK stub exports required symbol gmtime_r\n")
            entry = pr.report(tmp, tmp / "none.prx", tmp / "none.elf", log, tmp / "ntdll.elf")
            self.assertEqual(entry["unresolved"], ["gmtime_r"])
            self.assertFalse(entry["ok"])
            self.assertFalse(entry["built"])


def added_file(patch_text: str, path: str) -> bytes:
    """The bytes a mail-formatted patch gives a file it creates (its '+' lines)."""
    lines, inside = [], False
    for line in patch_text.split("\n"):
        if line.startswith("diff --git "):
            if inside:
                break
            inside = line == f"diff --git a/{path} b/{path}"
        elif inside and line.startswith("+") and not line.startswith("+++ "):
            lines.append(line[1:])
    return ("\n".join(lines) + "\n").encode()


class VideoPort(unittest.TestCase):
    """Runtime .4 video: PC5 v1.8.7 0009/0011/0037 carried as the fork's 0006-0008
    (.local/runtime04/video, outside the shipped tree: skipped where it is absent)."""

    def test_ffmpeg_pins(self):
        pin = cb.FFMPEG_PC5
        self.assertEqual((pin["version"], pin["tag"]), ("8.1.3", "n8.1.3"))
        self.assertRegex(pin["commit"], r"^[0-9a-f]{40}$")
        self.assertRegex(pin["sha256"], r"^[0-9a-f]{64}$")
        self.assertTrue(pin["url"].startswith("https://ffmpeg.org/releases/") and pin["url"].endswith(pin["file"]))
        self.assertIn("LGPL-2.1-or-later", pin["license"])

    def test_series_table(self):
        self.assertEqual([s[0][:4] for s in cb.VIDEO_SERIES], ["0006", "0007", "0008"])
        self.assertEqual([s[1][:4] for s in cb.VIDEO_SERIES], ["0009", "0011", "0037"])
        for _, _, digest, _ in cb.VIDEO_SERIES:
            self.assertRegex(digest, r"^[0-9a-f]{64}$")
        self.assertEqual(sorted(cb.VIDEO_WINE_PATCHES)[0][:4], "0490")

    @unittest.skipUnless(cb.VIDEO_PATCHES.is_dir(), "no .local/runtime04/video/patches")
    def test_patches_keep_pc5_authorship_and_provenance(self):
        cb.check_video_patches()
        authors = {"0006": "bornaradusin", "0007": "bornaradusin", "0008": "SuperLeiyan"}
        for ours, theirs, digest, _ in cb.VIDEO_SERIES:
            text = (cb.VIDEO_PATCHES / ours).read_text()
            self.assertRegex(text.splitlines()[1], rf"^From: {authors[ours[:4]]} <")
            self.assertIn(f"Origin: bornaradusin/PC5 {cb.PC5_COMMIT} patches/prospero-win/{theirs} (sha256 {digest})", text)

    @unittest.skipUnless(cb.VIDEO_PATCHES.is_dir(), "no .local/runtime04/video/patches")
    def test_wine_patches_are_pc5s_bytes(self):
        texts = {p.name[:4]: p.read_text() for p in cb.VIDEO_PATCHES.glob("*.patch")}
        for (name, digest), carrier in zip(sorted(cb.VIDEO_WINE_PATCHES.items()), ("0006", "0008")):
            data = added_file(texts[carrier], f"wine/patches/{name}")
            self.assertEqual(__import__("hashlib").sha256(data).hexdigest(), digest, name)

    @unittest.skipUnless(cb.VIDEO_PATCHES.is_dir(), "no .local/runtime04/video/patches")
    def test_build_ffmpeg_script_is_lgpl_and_pinned(self):
        script = added_file((cb.VIDEO_PATCHES / cb.VIDEO_SERIES[0][0]).read_text(), "tools/build_ffmpeg_ps5.sh").decode()
        self.assertIn(f"FFMPEG_COMMIT={cb.FFMPEG_PC5['commit']}", script)
        self.assertIn(f"FFMPEG_VERSION={cb.FFMPEG_PC5['version']}", script)
        configure = re.search(r'FFMPEG_CONFIGURE="([^"]*)"', script).group(1).split()
        for forbidden in ("--enable-gpl", "--enable-nonfree", "--enable-version3"):
            self.assertNotIn(forbidden, configure)
        self.assertIn("CONFIG_$licence 0", script)

    def test_media_reg_keeps_classes_only(self):
        text = ("\n[Software\\\\Classes\\\\CLSID\\\\{1F1E273D-12C0-4B3A-8E9B-1933C2498AEA}\\\\InprocServer32] 1\n#time=1\n"
                "@=\"C:\\\\windows\\\\system32\\\\winegstreamer.dll\"\n\"ThreadingModel\"=\"Both\"\n"
                "\n[System\\\\ControlSet001\\\\Enum\\\\HID\\\\VID_845E&PID_0001\\\\x] 1\n\"Class\"=\"HIDClass\"\n"
                "\n[Software\\\\Classes\\\\Wow6432Node\\\\CLSID\\\\{1F1E273D-12C0-4B3A-8E9B-1933C2498AEA}\\\\InprocServer32] 1\n"
                "@=\"C:\\\\windows\\\\system32\\\\winegstreamer.dll\"\n")
        kept = cb.media_reg(text)
        self.assertNotIn("HIDClass", kept)
        summary = cb.media_reg_summary(kept)
        self.assertEqual((summary["sections"], summary["inproc_64"], summary["inproc_32"]), (2, 1, 1))
        self.assertEqual(summary["clsids"], ["{1F1E273D-12C0-4B3A-8E9B-1933C2498AEA}"])
        with self.assertRaises(cb.BuildError):
            cb.media_reg("\n[Software\\\\Classes\\\\CLSID\\\\{x}] 1\n@=\"other.dll\"\n")

    @unittest.skipUnless((cb.VIDEO / "prefix-media.reg").is_file(), "no .local/runtime04/video/prefix-media.reg")
    def test_prefix_media_reg(self):
        summary = cb.media_reg_summary((cb.VIDEO / "prefix-media.reg").read_text(encoding="latin-1"))
        self.assertEqual((summary["inproc_servers"], summary["inproc_64"], summary["inproc_32"]), (30, 15, 15))
        for clsid in ("{1F1E273D-12C0-4B3A-8E9B-1933C2498AEA}",     # wg_h264_decoder
                      "{E7889A8A-2083-4844-8370-5EE349B14503}",     # wg_aac_decoder
                      "{F9D8D64E-A144-47DC-8EE0-F53498372C29}",     # GStreamer splitter filter
                      "{317DF618-5E5A-468A-9F15-D827A9A08162}"):    # the byte stream handler
            self.assertIn(clsid, summary["clsids"])
        self.assertEqual(summary["winegstreamer_paths"], ['"C:\\\\windows\\\\system32\\\\winegstreamer.dll"'])
        meta = json.loads((cb.VIDEO / "prefix-media.json").read_text())
        self.assertEqual(meta["source_sha256"], cb.PC5_MEDIA_REG_SHA256)

    def test_media_container_writes_only_its_own_volume(self):
        pw = json.loads(cb.PW_LOCK.read_text())
        command = cb.media_command(pw, 4)
        mounts = [command[i + 1] for i, part in enumerate(command) if part == "-v"]
        writable = [m for m in mounts if not m.endswith(":ro")]
        parent = pw["wine_ps5"]["upstream_root"].rstrip("/").rsplit("/", 1)[0]
        self.assertEqual(writable, [f"{cb.MEDIA_VOLUME}:{parent}", f"{cb.OUT}:/out"])
        self.assertIn(f"{cb.WINEPS5_DEPS_VOLUME}:/work:ro", mounts)
        self.assertFalse(any(m.startswith(cb.WINEPS5_PATCHED_VOLUME + ":") for m in mounts))
        self.assertIn(f"{cb.VIDEO_PATCHES}:/video-patches:ro", mounts)
        self.assertIn(cb.MEDIA_IMAGE, command)
        env = dict(command[i + 1].split("=", 1) for i, part in enumerate(command) if part == "-e")
        self.assertEqual(env["FFMPEG_COMMIT"], cb.FFMPEG_PC5["commit"])
        self.assertEqual(env["PW_COMMIT"], pw["revision"])

    def test_media_scripts_parse(self):
        for name in ("build-media-ps5.sh", "media-host-test.sh"):
            subprocess.run(["bash", "-n", str(SCRIPTS / name)], check=True)
        self.assertIn("nasm", (SCRIPTS / "Dockerfile.media").read_text())


class Sources(unittest.TestCase):
    def test_spdx_headers(self):
        for path in [ROOT / "scripts/codecs_build.py", *sorted(SCRIPTS.iterdir())]:
            if path.is_file() and path.suffix in (".py", ".sh", ".c", ".cs", ""):
                self.assertIn("SPDX-License-Identifier:", "".join(path.read_text().splitlines()[:3]), path.name)

    def test_mftest_reports_codes_only(self):
        source = (SCRIPTS / "mftest.c").read_text()
        self.assertIn("MAX_FRAMES", source)
        self.assertIn("MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING", source)
        # Never the file name or path in the report: only codes and counts.
        for line in re.findall(r'out\("([^"]*)"', source):
            self.assertNotIn("%ls", line.replace("mode %ls", ""))

    @unittest.skipUnless(shutil.which("x86_64-w64-mingw32-gcc"), "no MinGW on this host")
    def test_mftest_compiles(self):
        with tempfile.TemporaryDirectory() as tmp:
            subprocess.run(["x86_64-w64-mingw32-gcc", "-O2", "-municode", "-Wall", "-Werror", "-o", f"{tmp}/mftest.exe",
                            str(SCRIPTS / "mftest.c"), "-lmfplat", "-lmfreadwrite", "-lmfuuid", "-lole32"], check=True)


if __name__ == "__main__":
    unittest.main()
