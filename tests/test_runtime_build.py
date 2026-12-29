# SPDX-License-Identifier: GPL-3.0-or-later
"""WP-K runtime artifacts: manifests, package, template post-processing,
locks and fork patches (scripts/runtime_build.py, docker/runtime/*).

No network and no Docker: the long builds (title, Lapy, host Wine, template)
are documented with their evidence in docs/RUNTIME_BUILD_VERIFICATION.md;
here every piece of logic around them runs on synthetic inputs, and the
console-side parser of WP-F (src/runtime_prospero.c) checks our output when it
compiles."""
from __future__ import annotations

import argparse
import hashlib
import io
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(ROOT / "docker/runtime"))
import runtime_build as rb  # noqa: E402
import runtime_manifest as rm  # noqa: E402
import make_template as mt  # noqa: E402

FIXTURES = ROOT / "tests/fixtures/runtime_build"
# Progress lines of the build tools are not test output.
mt.log = rb.say = lambda message: None
SHA_A = "a" * 64


def sha(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def entry(path: str, **extra) -> dict:
    return {"path": path, "sha256": SHA_A, "exec": False, "size": 1, **extra}


# The capability bits the console code (src/runtime_prospero.c) reads from a 0.2.0-ps5steam.5 manifest: return, exit,
# stick_keys, dualsense, library128, vkd3d, deadzone, wine_debug (implied by 0.2.0-*), media, dotnet, ds_extras,
# ds_summary, input_switch (RUNTIME_CAP_* in src/runtime_prospero.h).
FIVE_CAPS = 1 | 2 | 4 | 8 | 32 | 64 | 256 | 512 | 1024 | 2048 | 4096 | 8192 | 16384
# 0.2.0-ps5steam.6 adds mouse_wheel (1 << 15, docs/RUNTIME_06.md section 0): the caps of the pinned (current) manifest.
SIX_CAPS = FIVE_CAPS | 32768 | 65536 | 131072   # .15 adds amd_ags (1 << 16), .16 vkd3d_env (1 << 17, docs/RUNTIME_16.md)
# .19 (docs/RUNTIME_INTEGRATION_19.md): memory_guard .. base_layers = bits 18-24, known to the app since the integration
SIX_CAPS |= sum(1 << b for b in range(18, 25))
# .20 (docs/RUNTIME_20.md section 0): stall_text = bit 25, url_open = bit 26 (R2)
SIX_CAPS |= 1 << 25 | 1 << 26
# .21 (docs/RUNTIME_21.md section 0): chromium_memory = bit 27 (fork 0062, Wine 1089/1090), game_locale = bit 28 (fork 0072)
SIX_CAPS |= 1 << 27 | 1 << 28
# .23 (docs/RUNTIME_23.md section 0): bits of the capabilities a lock or package adds after .22, by name; dxvk3 = bit 31
# (PEERS C37, components.dxvk3: DXVK 3.1.1 beside the title, opt-in per game). Bit 29 stays child_processes (C39).
LATER_CAPS = {"wine_d3d_config": 1 << 30, "dxvk3": 1 << 31,   # 0.2.0-ps5steam.23 (fork 0074; component dxvk3)
              "child_processes": 1 << 29,                         # .23 (fork 0089, C39: pw_child.elf, PW_CHILDREN=1)
              "hud": 1 << 7}                                      # .37 (fork 0107: [hud], [display] fps_limit)


def pending_release(pw: dict) -> str | None:
    """The release before the lock's current one when that one is on its way: bumped (runtime_build.py bump) and its
    title, build id, pw_child.elf and template all still unpinned together, the release before pinned in full under
    previous - else None, and the current release's own pins must be there. The pins of the release on its way are
    written by runtime_build.py pin at integration (0.2.0-ps5steam.37: after task T5)."""
    fork, template = pw["fork"], pw["build"]["template"]
    if any(fork.get(key) for key in ("eboot_sha256", "eboot_build_id", "child_loader_sha256")) or template.get("zip_sha256"):
        return None
    base, number = fork["runtime_version"].rsplit(".", 1)
    before = f"{base}.{int(number) - 1}"
    title = fork.get("previous", {}).get(before, {})
    pinned = (re.fullmatch(r"[0-9a-f]{64}", title.get("eboot_sha256", "")) and re.fullmatch(r"[0-9a-f]{40}", title.get("eboot_build_id", ""))
              and re.fullmatch(r"[0-9a-f]{64}", template.get("previous_zip_sha256", {}).get(before, "")))
    return before if pinned and fork["previous_runtime_versions"][-1:] == [before] else None


def caps_of(names) -> int:
    """SIX_CAPS plus the bits of the later capabilities a manifest names (as src/runtime_prospero.c parses them)."""
    return SIX_CAPS | sum(LATER_CAPS.get(name, 0) for name in names)


class ManifestRules(unittest.TestCase):
    def test_paths_the_console_accepts(self):
        for good in ("eboot.bin", "sce_module/libc.prx", "a b/c d", "LICENSES/llvm-mingw/COPYING.MinGW-w64.txt",
                     "x+y/.pw-symlinks", "a" * 512, "drive_c/Program Files (x86)/Common Files/x.dll",
                     "a@b,c#!$%&'()[]{}~^`=;", "a."):
            self.assertIsNone(rm.path_problem(good), good)
        for bad in ("", "/abs", "dir/", "a//b", "./a", "a/./b", "a/../b", "..", " a", "a/ b", "a /b",
                    "zażółć", "a\\b", "a\x00b", "a\tb", "a\x7fb", "a" * 513, "dosdevices/c:", "a*b", "a?b",
                    'a"b', "a<b", "a>b", "a|b"):
            self.assertIsNotNone(rm.path_problem(bad), bad)
        self.assertIn("characters |", rm.path_problem("a|b"))

    def test_versions(self):
        for good in ("0.2.0", "0.2.0-ps5steam.1", "a+b_c", "x" * 31):
            self.assertTrue(rm.version_ok(good), good)
        for bad in ("", "x" * 32, "0.2 0", "v/1", None, 1):
            self.assertFalse(rm.version_ok(bad), bad)

    def test_document_problems(self):
        good = rm.document("1.0", [entry("a"), entry("b", exec=True)], capabilities=["return", "library128"])
        self.assertEqual(rm.check_document(good), [])
        cases = {
            "format": dict(good, format="other"),
            "version": dict(good, version="bad version"),
            "capabilities": dict(good, capabilities=["return", "return"]),
            "unknown cap": dict(good, capabilities=["teleport"]),
            "files": dict(good, files={}),
            "duplicate": dict(good, files=[entry("Bin/A.dll"), entry("bin/a.DLL")]),
            "sha upper": dict(good, files=[dict(entry("a"), sha256="A" * 64)]),
            "sha short": dict(good, files=[dict(entry("a"), sha256="a" * 63)]),
            "exec": dict(good, files=[dict(entry("a"), exec=1)]),
            "size bool": dict(good, files=[dict(entry("a"), size=True)]),
            "size negative": dict(good, files=[dict(entry("a"), size=-1)]),
            "path": dict(good, files=[entry("../a")]),
            "no path": dict(good, files=[{"sha256": SHA_A}]),
            "not object": dict(good, files=["a"]),
            "dirs": dict(good, dirs=["/x"]),
        }
        for name, doc in cases.items():
            self.assertTrue(rm.check_document(doc), name)
        self.assertEqual(rm.check_document([]), ["not an object"])
        with mock.patch.object(rm, "FILES_LIMIT", 2):
            self.assertTrue(any("more than" in p for p in rm.check_document(
                rm.document("1", [entry("a"), entry("b"), entry("c")]))))
        with mock.patch.object(rm, "MANIFEST_LIMIT", 100):
            self.assertTrue(any("8 MiB" in p for p in rm.check_document(good)))

    def test_dumps_round_trip_and_one_file_per_line(self):
        doc = rm.document("1.0", [entry("a"), entry("b")], dirs=["d"], capabilities=["exit"], extra={"kind": "k"})
        text = rm.dumps(doc)
        self.assertEqual(json.loads(text), doc)
        self.assertEqual(text, rm.dumps(json.loads(text)))
        self.assertEqual(sum(1 for line in text.splitlines() if '"path"' in line), 2)
        self.assertLess(text.index('"version"'), text.index('"files"'))
        self.assertTrue(text.isascii())


class ScanAndZip(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.tmp)

    def test_scan_files_dirs_exec(self):
        tree = self.tmp / "t"
        (tree / "b/c").mkdir(parents=True)
        (tree / "empty").mkdir()
        (tree / "b/c/x.prx").write_bytes(b"prx")
        (tree / "b/c/x.prx").chmod(0o755)
        (tree / "a.txt").write_bytes(b"")
        (tree / "skip.json").write_bytes(b"{}")
        files, dirs = rm.scan(tree, exclude={"skip.json"})
        self.assertEqual([f["path"] for f in files], ["a.txt", "b/c/x.prx"])
        self.assertEqual(files[1], {"path": "b/c/x.prx", "sha256": sha(b"prx"), "exec": True, "size": 3})
        self.assertEqual(files[0]["sha256"], sha(b""))
        self.assertEqual(dirs, ["b", "b/c", "empty"])
        files, _ = rm.scan(tree, exclude={"skip.json"}, exec_paths=lambda path, mode: path == "a.txt")
        self.assertEqual([f["exec"] for f in files], [True, False])

    def test_scan_refuses_links_and_specials(self):
        tree = self.tmp / "t"
        tree.mkdir()
        (tree / "f").write_text("x")
        os.symlink("f", tree / "link")
        with self.assertRaises(rm.ManifestError):
            rm.scan(tree)
        os.unlink(tree / "link")
        os.symlink("/", tree / "dirlink")
        with self.assertRaises(rm.ManifestError):
            rm.scan(tree)
        os.unlink(tree / "dirlink")
        os.mkfifo(tree / "fifo")
        with self.assertRaises(rm.ManifestError):
            rm.scan(tree)

    def test_zip_is_reproducible_and_keeps_modes(self):
        a, b = self.tmp / "a.bin", self.tmp / "b.sh"
        a.write_bytes(os.urandom(70000))
        b.write_bytes(b"#!/bin/sh\n")
        members = [("x/b.sh", b, 0o755), ("x/a.bin", a, 0o644)]
        first = rm.write_zip(self.tmp / "one.zip", members)
        second = rm.write_zip(self.tmp / "two.zip", list(reversed(members)))
        self.assertEqual(first, second)
        with zipfile.ZipFile(self.tmp / "one.zip") as z:
            self.assertEqual(z.namelist(), ["x/a.bin", "x/b.sh"])
            info = z.getinfo("x/b.sh")
            self.assertEqual(info.external_attr >> 16, stat.S_IFREG | 0o755)
            self.assertEqual(info.date_time, (1980, 1, 1, 0, 0, 0))
            self.assertEqual(z.read("x/a.bin"), a.read_bytes())
            self.assertIsNone(z.testzip())
        self.assertFalse(list(self.tmp.glob("*.part")))

    def test_zip_interrupted_leaves_nothing(self):
        good = self.tmp / "good"
        good.write_bytes(b"x")
        for members in ([("a", good, 0o644), ("b", self.tmp / "missing", 0o644)],
                        [("a", good, 0o644), ("a", good, 0o644)],
                        [("../evil", good, 0o644)], [("/abs", good, 0o644)]):
            with self.assertRaises((OSError, rm.ManifestError)):
                rm.write_zip(self.tmp / "out.zip", members)
            self.assertFalse((self.tmp / "out.zip").exists())
            self.assertFalse((self.tmp / "out.zip.part").exists())
        self.assertIsNone(rm.zip_name_problem("ps5steam/runtime/template/v/drive_c/Program Files (x86)/a"))

    def test_atomic_text_write(self):
        target = self.tmp / "m.json"
        rm.write_text_atomic(target, "one")
        with self.assertRaises(UnicodeEncodeError):
            rm.write_text_atomic(target, "zażółć")
        self.assertEqual(target.read_text(), "one")
        self.assertFalse((self.tmp / "m.json.part").exists())


def fake_release(path: Path, extra: dict | None = None) -> dict:
    """A miniature prospero-win release zip: (member -> (bytes, mode))."""
    members = {"PPSA99995/eboot.bin": (b"upstream-eboot", 0o755),
               "PPSA99995/sce_module/libc.prx": (b"libc", 0o755),
               "PPSA99995/lapy.elf": (b"\x7fELFlapy", 0o664),
               "PPSA99995/sce_sys/param.json": (b'{"titleId":"PPSA99995"}', 0o644),
               "PPSA99995/win/wine/lib/wine/x86_64-unix/ntdll.prx": (b"ntdll", 0o755),
               "PPSA99995/win/wine/lib/wine/x86_64-windows/wowprospero.dll": (b"MZwowprospero", 0o644),
               "PPSA99995/LICENSES/wine/COPYING.LIB": (b"lgpl", 0o644)}
    members.update(extra or {})
    with zipfile.ZipFile(path, "w") as z:
        z.writestr(zipfile.ZipInfo("PPSA99995/"), b"")
        for name, (data, mode) in members.items():
            info = zipfile.ZipInfo(name)
            info.create_system = 3
            info.external_attr = (stat.S_IFREG | mode) << 16
            z.writestr(info, data)
    return members


def fake_gbe(directory: Path, tag: str) -> Path:
    directory.mkdir(parents=True)
    (directory / "steam_api.dll").write_bytes(b"MZ32")
    (directory / "steam_api64.dll").write_bytes(b"MZ64")
    (directory / "LICENSE").write_text("LGPL-3.0")
    files, _ = rm.scan(directory, exec_paths=lambda p, m: False)
    rm.write_text_atomic(directory / "gbe.json", rm.dumps(rm.document(tag, files)))
    return directory


# The loader of programs a game starts (PEERS C39), beside eboot.bin: package ships it once child_processes is declared.
FAKE_LOADER = b"\x7fELF fake pw_child.elf"

class Package(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.tmp)
        self.pw, self.gbe = rb.locks()
        self.release = self.tmp / "release.zip"
        self.members = fake_release(self.release)
        self.eboot = self.tmp / "eboot.bin"
        self.eboot.write_bytes(b"fork-eboot")
        (self.tmp / "pw_child.elf").write_bytes(FAKE_LOADER)   # child_processes (C39) ships it
        self.gbe_dir = fake_gbe(self.tmp / "gbe", self.gbe["tag"])

    def build(self, out: str, eboot=True, **kw):
        return rb.build_package(release_zip=kw.get("release", self.release), eboot=self.eboot if eboot else None,
                                gbe_dir=self.gbe_dir, out_dir=self.tmp / out, pw=self.pw, gbe=self.gbe)

    def test_child_loader(self):
        """PEERS C39: with child_processes the loader beside eboot.bin goes to homebrew/PPSA99995/pw_child.elf (0644, in
        the manifest); a package that declares child_processes without it is refused."""
        pw = json.loads(json.dumps(self.pw))
        if "child_processes" not in pw["fork"]["capabilities"]:
            pw["fork"]["capabilities"].append("child_processes")
        package = rb.build_package(release_zip=self.release, eboot=self.eboot, gbe_dir=self.gbe_dir, out_dir=self.tmp / "c1",
                                   pw=pw, gbe=self.gbe)
        self.assertIn("child_processes", package["capabilities"])
        with zipfile.ZipFile(self.tmp / "c1" / package["zip"]) as z:
            info = z.getinfo("homebrew/PPSA99995/pw_child.elf")
            self.assertEqual(z.read(info), FAKE_LOADER)
            self.assertEqual((info.external_attr >> 16) & 0o777, 0o644)
        manifest = json.loads((self.tmp / "c1" / package["runtime_manifest"]).read_text())
        entry = next(f for f in manifest["files"] if f["path"] == "pw_child.elf")
        self.assertEqual((entry["sha256"], entry["exec"]), (sha(FAKE_LOADER), False))
        pw["fork"]["capabilities"].remove("child_processes")                    # not declared: not shipped, even when built
        package = rb.build_package(release_zip=self.release, eboot=self.eboot, gbe_dir=self.gbe_dir, out_dir=self.tmp / "c3",
                                   pw=pw, gbe=self.gbe)
        with zipfile.ZipFile(self.tmp / "c3" / package["zip"]) as z:
            self.assertNotIn("homebrew/PPSA99995/pw_child.elf", z.namelist())
        pw["fork"]["capabilities"].append("child_processes")
        (self.tmp / "pw_child.elf").unlink()
        with self.assertRaisesRegex(rb.BuildError, "child_processes is declared but title-build has no pw_child.elf"):
            rb.build_package(release_zip=self.release, eboot=self.eboot, gbe_dir=self.gbe_dir, out_dir=self.tmp / "c2",
                             pw=pw, gbe=self.gbe)

    def test_fork_package(self):
        package = self.build("p1")
        version = self.pw["fork"]["runtime_version"]
        self.assertEqual(package["version"], version)
        self.assertEqual(package["capabilities"], ["return", "exit", "stick_keys", "dualsense", "library128", "vkd3d"] +
                         (["hud"] if "hud" in self.pw["fork"]["capabilities"] else []) + [   # .37 (fork 0107)
                                                   "deadzone", "media", "dotnet", "ds_extras", "ds_summary",
                                                   "input_switch", "mouse_wheel", "amd_ags", "vkd3d_env",
                                                   "memory_guard", "audio_surround", "refresh_120",
                                                   "players4", "pad_playstation", "overlay", "base_layers",
                                                   "stall_text", "url_open", "chromium_memory", "game_locale"] +
                         sorted(set(self.pw["fork"]["capabilities"]) & {"dxvk3", "wine_d3d_config", "child_processes",
                                                                         "hud_xl", "stall_hint", "pad_switch", "debug_registers", "steam_online"},
                                key=rm.CAPABILITIES.index))
        self.assertEqual(package["eboot_sha256"], sha(b"fork-eboot"))
        zip_path = self.tmp / "p1" / package["zip"]
        self.assertEqual(rm.sha256_file(zip_path), package["zip_sha256"])
        with zipfile.ZipFile(zip_path) as z:
            names = z.namelist()
            root = rm.zip_root(version)                                         # ps5pcgl/ from 0.2.0-ps5pcgl.37
            self.assertTrue(all(n.startswith(("homebrew/PPSA99995/", root + "runtime/gbe/")) for n in names))
            self.assertEqual(z.read("homebrew/PPSA99995/eboot.bin"), b"fork-eboot")
            modes = {n: (z.getinfo(n).external_attr >> 16) & 0o777 for n in names}
            self.assertEqual(modes["homebrew/PPSA99995/eboot.bin"], 0o755)
            self.assertEqual(modes["homebrew/PPSA99995/win/wine/lib/wine/x86_64-unix/ntdll.prx"], 0o755)
            self.assertEqual(modes["homebrew/PPSA99995/lapy.elf"], 0o644)
            for patch in self.pw["fork"]["patches"]:
                data = z.read("homebrew/PPSA99995/ps5steam-source/" + patch["file"])
                self.assertEqual(sha(data), patch["sha256"])
            manifest = json.loads(z.read("homebrew/PPSA99995/" + rm.manifest_name(version)))
            self.assertEqual(package["runtime_manifest"], rm.manifest_name(version))
            gbe_names = [n for n in names if n.startswith(root + "runtime/gbe/")]
            self.assertEqual(sorted(n.rsplit("/", 1)[1] for n in gbe_names),
                             ["LICENSE", "gbe.json", "steam_api.dll", "steam_api64.dll"])
            self.assertTrue(all(f"/gbe/{self.gbe['tag']}/" in n for n in gbe_names))
        self.assertEqual(rm.check_document(manifest), [])
        by_path = {f["path"]: f for f in manifest["files"]}
        self.assertFalse(set(rm.MANIFEST_NAMES) & set(by_path))
        self.assertEqual(by_path["eboot.bin"], {"path": "eboot.bin", "sha256": sha(b"fork-eboot"), "exec": True,
                                                "size": len(b"fork-eboot")})
        self.assertTrue(by_path["sce_module/libc.prx"]["exec"])
        self.assertFalse(by_path["lapy.elf"]["exec"])
        self.assertEqual(manifest["eboot"], "fork")
        self.assertEqual(manifest["template"], version)
        loader = "child_processes" in self.pw["fork"]["capabilities"]                # .23: pw_child.elf beside eboot.bin
        self.assertEqual("pw_child.elf" in by_path, loader)
        self.assertEqual(len(manifest["files"]), len(self.members) + len(self.pw["fork"]["patches"]) + 1 + loader)
        # Same inputs, same bytes.
        self.assertEqual(self.build("p2")["zip_sha256"], package["zip_sha256"])

    def test_upstream_package_has_no_capabilities(self):
        package = self.build("up", eboot=False)
        self.assertEqual(package["version"], self.pw["fork"]["upstream_runtime_version"])
        self.assertEqual(package["capabilities"], [])
        manifest = json.loads((self.tmp / "up/ps5steam-runtime.json").read_text())
        self.assertEqual(manifest["capabilities"], [])
        self.assertEqual(manifest["eboot"], "release")
        self.assertFalse(any(f["path"].startswith("ps5steam-source/") for f in manifest["files"]))
        self.assertEqual(next(f for f in manifest["files"] if f["path"] == "eboot.bin")["sha256"], sha(b"upstream-eboot"))

    def test_bad_inputs(self):
        for extra in ({"PPSA99995/../escape": (b"x", 0o644)}, {"OTHER/file": (b"x", 0o644)},
                      {"PPSA99995/ps5steam-runtime.json": (b"{}", 0o644)}, {"PPSA99995/ps5pcgl-runtime.json": (b"{}", 0o644)},
                      {"PPSA99995/a|b": (b"x", 0o644)}):
            release = self.tmp / f"bad{len(list(self.tmp.iterdir()))}.zip"
            fake_release(release, extra)
            with self.assertRaises(rb.BuildError, msg=str(extra)):
                self.build("bad", release=release)
        link = self.tmp / "link.zip"
        fake_release(link)
        with zipfile.ZipFile(link, "a") as z:
            info = zipfile.ZipInfo("PPSA99995/symlink")
            info.create_system = 3
            info.external_attr = (stat.S_IFLNK | 0o777) << 16
            z.writestr(info, "/etc/passwd")
        with self.assertRaises(rb.BuildError):
            self.build("bad", release=link)
        (self.gbe_dir / "steam_api.dll").write_bytes(b"tampered")
        with self.assertRaises(rb.BuildError):
            self.build("bad")
        self.assertFalse(list((self.tmp / "bad").glob("*.zip")))


class TemplatePrefix(unittest.TestCase):
    """make_template.py after wineboot, on a synthetic prefix."""

    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.tmp)
        self.prefix = p = self.tmp / "prefix"
        for d in ("drive_c/windows/system32", "drive_c/windows/syswow64", "drive_c/users/Public",
                  "drive_c/users/prospero/AppData/Roaming", "drive_c/Program Files (x86)/Common Files",
                  "dosdevices", "drive_c/windows/temp"):
            (p / d).mkdir(parents=True)
        (p / "drive_c/windows/system32/kernel32.dll").write_bytes(b"MZk")
        (p / "drive_c/Program Files (x86)/Internet Explorer.exe").write_bytes(b"MZie")
        (p / "system.reg").write_bytes(b'WINE REGISTRY Version 2\n\n[Software\\\\Microsoft\\\\Wow64\\\\x86] 1\n'
                                       b'@="wow64cpu.dll"\n\n[Software\\\\Other] 1\n@="wow64cpu.dll"\n')
        (p / "user.reg").write_bytes(b"WINE REGISTRY Version 2\n")
        os.symlink("../drive_c", p / "dosdevices/c:")
        os.symlink("/", p / "dosdevices/z:")
        os.symlink("/dev/ttyS0", p / "dosdevices/com1")
        home = self.tmp / "home"
        (home / "Documents").mkdir(parents=True)
        (home / "font.ttf").write_bytes(b"font")
        os.symlink(home / "Documents", p / "drive_c/users/prospero/Documents")
        os.symlink(home / "font.ttf", p / "drive_c/windows/system32/font.ttf")
        (p / "drive_c/.ps5steam-template").write_text("old\n")
        (p / ".update-timestamp").write_text("1")
        self.release = self.tmp / "release.zip"
        fake_release(self.release)
        self.dxvk = self.tmp / "dxvk.tar.gz"
        with tarfile.open(self.dxvk, "w:gz") as tar:
            for bits in ("x64", "x32"):
                for dll in mt.DXVK_DLLS:
                    data = f"{bits}-{dll}".encode()
                    info = tarfile.TarInfo(f"dxvk-9.9/{bits}/{dll}.dll")
                    info.size = len(data)
                    tar.addfile(info, io.BytesIO(data))

    def finish(self):
        mt.finish_prefix(self.prefix, self.release, self.dxvk, "9.9")

    def test_console_form(self):
        self.finish()
        p = self.prefix
        self.assertEqual((p / "dosdevices/.pw-symlinks").read_text(), "c:\t../drive_c\nz:\t/\n")
        self.assertFalse(any(x.is_symlink() for x in p.rglob("*")))
        documents = p / "drive_c/users/prospero/Documents"
        self.assertTrue(documents.is_dir() and not documents.is_symlink())
        self.assertEqual((p / "drive_c/windows/system32/font.ttf").read_bytes(), b"font")
        for sub in mt.USER_DIRS:
            self.assertTrue((p / "drive_c/users/prospero" / sub).is_dir(), sub)
        reg = (p / "system.reg").read_bytes()
        self.assertIn(b'[Software\\\\Microsoft\\\\Wow64\\\\x86] 1\n@="wowprospero.dll"', reg)
        self.assertIn(b'[Software\\\\Other] 1\n@="wow64cpu.dll"', reg)   # only the WoW64 key changes
        self.assertEqual((p / "drive_c/windows/system32/wowprospero.dll").read_bytes(), b"MZwowprospero")
        self.assertEqual((p / "drive_c/windows/system32/d3d11.dll").read_bytes(), b"x64-d3d11")
        self.assertEqual((p / "drive_c/windows/syswow64/dxgi.dll").read_bytes(), b"x32-dxgi")
        self.assertFalse((p / "drive_c/.ps5steam-template").exists())
        self.assertFalse((p / ".update-timestamp").exists())
        self.assertTrue((p / "drive_c/windows/temp" / rm.KEEP).is_file())
        self.assertTrue((p / "drive_c/users/prospero/Documents" / rm.KEEP).is_file())

    def test_refusals(self):
        (self.prefix / "drive_c/users/root").mkdir()
        with self.assertRaises(SystemExit):
            self.finish()
        shutil.rmtree(self.prefix / "drive_c/users/root")
        (self.prefix / "system.reg").write_bytes(b"WINE REGISTRY Version 2\n")
        with self.assertRaises(SystemExit):
            self.finish()

    def test_export(self):
        self.finish()
        out = self.tmp / "out"
        args = argparse.Namespace(prefix=str(self.prefix), version="0.2.0-ps5steam.1", wine_commit="w" * 40,
                                  pw_commit="p" * 40, dxvk_version="9.9", out=str(out))
        mt.export(args)
        doc = json.loads((out / "template.json").read_text())
        self.assertEqual(doc, json.loads((self.prefix / "template.json").read_text()))
        self.assertEqual(doc["version"], "0.2.0-ps5steam.1")
        paths = {f["path"] for f in doc["files"]}
        self.assertIn("dosdevices/.pw-symlinks", paths)
        self.assertNotIn("drive_c/.ps5steam-template", paths)
        self.assertNotIn("template.json", paths)
        self.assertFalse(any(f["exec"] for f in doc["files"]))
        self.assertEqual(rm.check_document(doc), [])     # the console takes "Program Files (x86)"
        self.assertIn("drive_c/Program Files (x86)/Internet Explorer.exe", paths)
        report = json.loads((out / "path-report.json").read_text())
        self.assertEqual(report, {"refused_by_console_parser": [], "characters": ["(", ")"]})
        name = "ps5steam-template-0.2.0-ps5steam.1.zip"
        with zipfile.ZipFile(out / name) as z:
            names = z.namelist()
            self.assertTrue(all(n.startswith("ps5steam/runtime/template/0.2.0-ps5steam.1/") for n in names))
            self.assertIn("ps5steam/runtime/template/0.2.0-ps5steam.1/template.json", names)
            self.assertEqual(len(names), len(doc["files"]) + 1)
        self.assertIn(rm.sha256_file(out / name), (out / "SHA256SUMS").read_text())
        (self.prefix / "drive_c/.ps5steam-template").write_text("x\n")
        with self.assertRaises(SystemExit):
            mt.export(args)
        args.version = "bad version"
        with self.assertRaises(SystemExit):
            mt.export(args)

    def test_export_refuses_what_the_console_refuses(self):
        """One entry runtime_manifest_parse refuses makes the console refuse
        the whole template.json: nothing is exported, the report names it."""
        self.finish()
        out = self.tmp / "out"
        args = argparse.Namespace(prefix=str(self.prefix), version="0.2.0-ps5steam.1", wine_commit="w" * 40,
                                  pw_commit="p" * 40, dxvk_version="9.9", out=str(out))
        # (Names equal ignoring case: ManifestRules - APFS folds case itself.)
        for name in ("drive_c/windows/a|b.dll", "drive_c/windows/zażółć.txt", "drive_c/windows/a*.dll"):
            (self.prefix / name).write_bytes(b"x")
            with self.assertRaises(SystemExit, msg=name):
                mt.export(args)
            report = json.loads((out / "path-report.json").read_text())
            self.assertEqual(len(report["refused_by_console_parser"]), 1, report)
            self.assertFalse(list(out.glob("*.zip")), name)
            self.assertFalse((self.prefix / "template.json").exists(), name)
            (self.prefix / name).unlink()
        mt.export(args)
        self.assertEqual(len(list(out.glob("*.zip"))), 1)
        self.assertEqual(json.loads((out / "path-report.json").read_text())["refused_by_console_parser"], [])


class WineSetupChecks(unittest.TestCase):
    """wineboot's 32-bit step (make_template.check_wow64) and the host Wine's
    wine.inf pointed at the DBT (build-host-dbt.sh --point-inf)."""

    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.tmp)

    def prefix(self, files=mt.WOW64_FILES, key=True) -> Path:
        p = self.tmp / "prefix"
        (p / "drive_c/windows/syswow64").mkdir(parents=True)
        for name in files:
            (p / "drive_c/windows/syswow64" / name).write_bytes(b"MZ")
        reg = b"WINE REGISTRY Version 2\n\n[Software\\\\Microsoft\\\\Windows\\\\CurrentVersion] 1\n"
        if key:
            reg += b"\n[Software\\\\Wow6432Node\\\\Microsoft\\\\Windows\\\\CurrentVersion] 1\n"
        (p / "system.reg").write_bytes(reg)
        return p

    def test_wow64_ran(self):
        mt.check_wow64(self.prefix())

    def test_wow64_missing_syswow64_files(self):
        with self.assertRaisesRegex(SystemExit, "syswow64 lacks kernel32.dll"):
            mt.check_wow64(self.prefix(files=("ntdll.dll",)))

    def test_wow64_missing_32_bit_registry(self):
        with self.assertRaisesRegex(SystemExit, "32-bit CurrentVersion"):
            mt.check_wow64(self.prefix(key=False))

    def test_cpu_already_the_dbt(self):
        """A prefix made through the DBT already names wowprospero.dll."""
        reg = self.tmp / "system.reg"
        reg.write_bytes(b'[Software\\\\Microsoft\\\\Wow64\\\\x86] 1\n@="wowprospero.dll"\n')
        self.assertTrue(mt.console_cpu(self.tmp))
        self.assertEqual(reg.read_bytes().count(b"wowprospero.dll"), 1)

    def point(self, text: str) -> tuple[int, str, str]:
        inf = self.tmp / "wine.inf"
        inf.write_text(text)
        result = subprocess.run(["sh", str(rb.DOCKER_DIR / "build-host-dbt.sh"), "--point-inf", str(inf)],
                                capture_output=True, text=True)
        return result.returncode, inf.read_text(), result.stderr

    INF = ('[CurrentVersionWow64.ntamd64]\n'
           'HKLM,%CurrentVersion%,"ProgramFilesDir (x86)",,"%16426%"\n'
           'HKLM,Software\\Microsoft\\Wow64\\x86,,2,"wow64cpu.dll"\n\n'
           '[CurrentVersionWow64.ntarm64]\n'
           'HKLM,Software\\Microsoft\\Wow64\\x86,,2,"xtajit.dll"\n\n'
           '[Other]\nHKLM,Software\\Microsoft\\Wow64\\x86,,2,"wow64cpu.dll"\n')

    def test_point_inf_changes_only_the_amd64_line(self):
        rc, text, err = self.point(self.INF)
        self.assertEqual(rc, 0, err)
        self.assertEqual(text, self.INF.replace('x86,,2,"wow64cpu.dll"\n\n[CurrentVersionWow64.ntarm64]',
                                                'x86,,2,"wowprospero.dll"\n\n[CurrentVersionWow64.ntarm64]'))
        self.assertIn('[Other]\nHKLM,Software\\Microsoft\\Wow64\\x86,,2,"wow64cpu.dll"', text)
        self.assertIn('"xtajit.dll"', text)
        rc2, again, err = self.point(text)                  # idempotent
        self.assertEqual((rc2, again), (0, text), err)

    def test_point_inf_refuses_unexpected_sections(self):
        for bad in (self.INF.replace("[CurrentVersionWow64.ntamd64]", "[Renamed]"),
                    self.INF.replace('x86,,2,"wow64cpu.dll"\n\n[CurrentVersionWow64.ntarm64]',
                                     'x86,,2,"wow64cpu.dll"\nHKLM,Software\\Microsoft\\Wow64\\x86,,2,'
                                     '"wow64cpu.dll"\n\n[CurrentVersionWow64.ntarm64]')):
            rc, text, err = self.point(bad)
            self.assertNotEqual(rc, 0)
            self.assertEqual(text, bad)                     # untouched
            self.assertIn("build-host-dbt:", err)


class TemplateCommand(unittest.TestCase):
    """runtime_build.py template: the Wine build choice and the order of the
    containers, with docker and the background runner mocked."""

    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.tmp)
        self.out = self.tmp / "runtime"
        (self.out / "template-build").mkdir(parents=True)
        self.calls: list[list[str]] = []
        self.states: dict[str, str | None] = {}
        self.wait_code = "0"
        for patcher in (mock.patch.object(rb, "OUT", self.out), mock.patch.object(rb, "verify_tree", lambda: []),
                        mock.patch.object(rb, "docker", self.fake_docker),
                        # 0.2.0-ps5steam.4: the components' overlay (tested in Runtime04) needs built artifacts.
                        mock.patch.object(rb, "template_overlay_files", lambda pw: {})):
            patcher.start()
            self.addCleanup(patcher.stop)

    def fake_docker(self, *args, **kwargs):
        self.calls.append(list(args))
        if args[0] == "inspect":
            state = self.states.get(args[-1])
            return subprocess.CompletedProcess(args, 0 if state else 1, stdout=state or "", stderr="")
        if args[0] == "wait":
            self.states[args[-1]] = f"exited {self.wait_code}"
            return subprocess.CompletedProcess(args, 0, stdout=self.wait_code + "\n", stderr="")
        if args[0] == "run" and "/scripts/build-template.sh" in args:
            version = rb.locks()[0]["fork"]["runtime_version"]
            (self.out / "template-build" / rm.template_zip_name(version)).write_bytes(b"zip")
        return subprocess.CompletedProcess(args, 0, stdout="", stderr="")

    def args(self, **kw):
        base = dict(jobs=4, detach=False, stop_after_wine=False, wine_build="cross")
        base.update(kw)
        return argparse.Namespace(**base)

    def runs(self):
        return [c for c in self.calls if c[0] == "run"]

    def test_choice(self):
        with mock.patch.object(rb, "native_platform", return_value="linux/arm64"):
            self.assertEqual(rb.wine_build_choice("auto"), "cross")
        with mock.patch.object(rb, "native_platform", return_value="linux/amd64"):
            self.assertEqual(rb.wine_build_choice("auto"), "upstream")
        self.assertEqual(rb.wine_build_choice("upstream"), "upstream")
        env = rb.template_env(rb.locks()[0], 3, True, "cross")
        self.assertIn("WINE_BUILD=cross", env)
        self.assertIn("STOP_AFTER=wine", env)
        self.assertIn("WINE_BUILD=upstream", rb.template_env(rb.locks()[0], 3, False))

    def test_cross_runs_wine_then_template(self):
        self.assertEqual(rb.template_cmd(self.args()), 0)
        runs = self.runs()
        self.assertEqual(len(runs), 2)
        self.assertIn(rb.CROSS_CONTAINER, runs[0])
        self.assertIn(rb.native_platform(), runs[0])
        self.assertIn("sh /scripts/build-host-wine-cross.sh && sh /scripts/build-host-dbt.sh", runs[0])
        self.assertIn(rb.TEMPLATE_CONTAINER, runs[1])
        self.assertIn("linux/amd64", runs[1])
        self.assertIn("WINE_BUILD=cross", runs[1])
        builds = [c[c.index("-f") + 1] for c in self.calls if c[0] == "build"]
        self.assertEqual([Path(b).name for b in builds], ["Dockerfile.winecross", "Dockerfile.wine"])

    def test_upstream_skips_the_cross_container(self):
        self.assertEqual(rb.template_cmd(self.args(wine_build="upstream")), 0)
        runs = self.runs()
        self.assertEqual(len(runs), 1)
        self.assertIn("WINE_BUILD=upstream", runs[0])

    def test_waits_for_a_running_cross_build(self):
        self.states[rb.CROSS_CONTAINER] = "running 0"
        self.assertEqual(rb.template_cmd(self.args()), 0)
        self.assertEqual([c[0] for c in self.calls if c[0] in ("wait", "rm")][:2], ["wait", "rm"])
        self.wait_code = "2"
        self.states[rb.CROSS_CONTAINER] = "running 0"
        with self.assertRaisesRegex(rb.BuildError, "exited with 2"):
            rb.template_cmd(self.args())

    def test_running_template_container_is_left_alone(self):
        self.states[rb.TEMPLATE_CONTAINER] = "running 0"
        self.assertEqual(rb.template_cmd(self.args()), 0)
        self.assertEqual(self.runs(), [])

    def test_missing_zip_is_an_error(self):
        def no_zip(*args, **kwargs):
            if args[0] == "run" and "/scripts/build-template.sh" in args:
                return subprocess.CompletedProcess(args, 0, stdout="", stderr="")
            return self.fake_docker(*args, **kwargs)
        with mock.patch.object(rb, "docker", no_zip):
            with self.assertRaisesRegex(rb.BuildError, "without ps5(steam|pcgl)-template-"):
                rb.template_cmd(self.args())

    def test_detach_starts_one_runner(self):
        child = mock.Mock(pid=os.getpid())     # a live pid stands in for the runner
        runner = "python3 /x/scripts/runtime_build.py template --jobs 4 --wine-build cross"
        with mock.patch.object(rb.subprocess, "Popen", return_value=child) as popen, \
                mock.patch.object(rb, "runner_command", return_value=runner):
            self.assertEqual(rb.template_cmd(self.args(detach=True)), 0)
            argv = popen.call_args.args[0]
            self.assertEqual(argv[2:], ["template", "--jobs", "4", "--wine-build", "cross"])
            self.assertTrue(popen.call_args.kwargs["start_new_session"])
            pid_file = self.out / "template-build" / rb.RUNNER_PID
            self.assertEqual(pid_file.read_text(), f"{os.getpid()} cross\n")
            # The pid is alive: a second --detach from another process does not start another runner.
            with mock.patch.object(rb.os, "getpid", return_value=1):
                self.assertEqual(rb.template_cmd(self.args(detach=True)), 0)
            self.assertEqual(popen.call_count, 1)
        self.assertEqual(self.runs(), [])
        # runner.pid outlives its runner and PIDs are reused: a live process
        # that is not the runner does not block a new one.
        with mock.patch.object(rb, "runner_command", return_value="/usr/sbin/somethingelse"):
            self.assertIsNone(rb.runner_alive(self.out / "template-build"))
        self.assertIsNone(rb.runner_alive(self.out / "template-build"))   # the real command of this test process
        for text in ("not a pid\n", "0 cross\n", "-1 cross\n", ""):
            pid_file.write_text(text)
            self.assertIsNone(rb.runner_alive(self.out / "template-build"), text)
        pid_file.unlink()
        self.assertIsNone(rb.runner_alive(self.out / "template-build"))


class LocksAndDownloads(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.tmp)

    def test_repository_locks_are_consistent(self):
        self.assertEqual(rb.verify_tree(need_downloads=False), [])
        pw, gbe = rb.locks()
        self.assertEqual(pw["release"]["title_id"], rb.TITLE_ID)
        self.assertEqual(set(pw["fork"]["capabilities"]) - set(rm.CAPABILITIES), set())
        self.assertEqual(sorted(s["to"] for s in gbe["ship"].values()),
                         ["GameOverlayRenderer.dll", "GameOverlayRenderer64.dll", "steam_api.dll", "steam_api64.dll",
                          "steamclient.dll", "steamclient64.dll", "steamclient_loader_x64.exe", "steamclient_loader_x86.exe"])
        self.assertFalse(set(gbe["never_ship"]) & set(gbe["ship"]))

    def test_tampered_patch_and_download_are_reported(self):
        patches = self.tmp / "patches"
        shutil.copytree(rb.PATCH_DIR, patches)
        first = sorted(patches.glob("*.patch"))[0]
        first.write_bytes(first.read_bytes() + b"\n")
        (patches / "0099-extra.patch").write_text("Subject: x\n")
        with mock.patch.object(rb, "PATCH_DIR", patches):
            problems = rb.verify_tree(need_downloads=False)
        self.assertTrue(any("changed" in p and first.name in p for p in problems))
        self.assertTrue(any("0099-extra.patch is not in the lock" in p for p in problems))
        downloads = self.tmp / "downloads"
        downloads.mkdir()
        (downloads / rb.locks()[0]["release"]["file"]).write_bytes(b"not the release")
        problems = rb.verify_tree(downloads)
        self.assertTrue(any("SHA-256 is not the pinned" in p for p in problems))
        self.assertTrue(any("missing (runtime_build.py fetch)" in p for p in problems))

    def test_fetch_checks_the_pin(self):
        data = b"payload" * 1000

        def opener(url):
            opener.calls += 1
            return io.BytesIO(data)
        opener.calls = 0
        path = rb.fetch_one("x.bin", "https://example.invalid/x", sha(data), self.tmp, opener)
        self.assertEqual(path.read_bytes(), data)
        rb.fetch_one("x.bin", "https://example.invalid/x", sha(data), self.tmp, opener)
        self.assertEqual(opener.calls, 1)            # a verified file is not downloaded again
        with self.assertRaises(rb.BuildError):
            rb.fetch_one("y.bin", "https://example.invalid/y", SHA_A, self.tmp, opener)
        self.assertFalse((self.tmp / "y.bin").exists() or (self.tmp / "y.bin.part").exists())

    def test_fetch_interrupted_leaves_nothing(self):
        class Broken(io.BytesIO):
            def read(self, size=-1):
                if self.tell():
                    raise ConnectionResetError("reset")
                return super().read(4)
        with self.assertRaises(ConnectionResetError):
            rb.fetch_one("z.bin", "https://example.invalid/z", SHA_A, self.tmp, lambda url: Broken(b"partial data"))
        self.assertEqual(list(self.tmp.iterdir()), [])

    def test_compare_eboots(self):
        a = bytes(9000)
        b = bytearray(a)
        b[5000] = 1
        report = rb.compare_eboots(a, bytes(b))
        self.assertEqual((report["identical"], report["same_size"], report["different_bytes"],
                          report["different_pages"]), (False, True, 1, [1]))
        self.assertTrue(rb.compare_eboots(a, a)["identical"])

    def test_manifest_command(self):
        tree = self.tmp / "t"
        tree.mkdir()
        (tree / "eboot.bin").write_bytes(b"e")
        self.assertEqual(rb.main(["manifest", str(tree), "--version", "1.0", "--capability", "exit"]), 0)
        doc = json.loads((tree / "ps5steam-runtime.json").read_text())
        self.assertEqual((doc["capabilities"], [f["path"] for f in doc["files"]]), (["exit"], ["eboot.bin"]))
        (tree / "bad?name").write_bytes(b"x")
        self.assertEqual(rb.main(["manifest", str(tree), "--version", "1.0"]), 1)
        self.assertEqual(rb.main(["manifest", str(tree), "--version", "bad version", "--force"]), 0)
        # docs/REBRAND.md: the default name follows the version's family.
        self.assertEqual(rb.main(["manifest", str(tree), "--version", "0.2.0-ps5pcgl.37"]), 1)   # bad?name still there
        (tree / "bad?name").unlink()
        self.assertEqual(rb.main(["manifest", str(tree), "--version", "0.2.0-ps5pcgl.37"]), 0)
        self.assertEqual(json.loads((tree / "ps5pcgl-runtime.json").read_text())["version"], "0.2.0-ps5pcgl.37")


class WinePs5Pins(unittest.TestCase):
    """0.2.0-ps5steam.2: the PS5 Wine modules rebuilt with upstream's #688
    (the title's memory budget) on v0.2.0, the template re-versioned;
    0.2.0-ps5steam.3: PC5 0004 (dualsense mode) on top, in the title and in
    Wine (PRX and PE modules), and our 0005 (light bar, trigger effects);
    0.2.0-ps5steam.4: video (PC5 0009/0011/0037), the pad's rumble and dead
    zones (#695, 0011-0013), dnsapi (PC5 0021's 0919) and the components."""

    def setUp(self):
        self.pw, self.gbe = rb.locks()
        self.wine = self.pw["wine_ps5"]
        self.tmp = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.tmp)

    def test_version_pin(self):
        # The current release is the lock's (runtime_build.py bump moves it); every earlier one stays a previous pin,
        # one number apart, the title of each with its own digest and build id (rollback through the lock).
        fork = self.pw["fork"]
        current = int(fork["runtime_version"].rsplit(".", 1)[1])
        # docs/REBRAND.md: one numbering, the old family up to .36 (published), ps5pcgl from .37.
        name = lambda n: f"0.2.0-{'ps5pcgl' if n >= 37 else 'ps5steam'}.{n}"
        self.assertEqual(fork["runtime_version"], name(current))
        self.assertGreaterEqual(current, 22)                                        # .22: fork 0073, 2026-11-16
        self.assertEqual(fork["previous_runtime_versions"], [name(n) for n in range(1, current)])
        self.assertEqual(sorted(fork["previous"], key=lambda v: int(v.rsplit(".", 1)[1])),
                         [name(n) for n in range(2, current)])
        self.assertEqual(fork["previous"]["0.2.0-ps5steam.21"]["eboot_build_id"], "6f84ec071d154933159a6034d5c5bac88ff7c69a")
        self.assertEqual(fork["eboot_sha256"] if current == 22 else fork["previous"]["0.2.0-ps5steam.22"]["eboot_sha256"],
                         "1ef231826749855823c04e62ed75f20ce0d7c37ea0977a5f62c09edfc8861839")
        # A release on its way (bumped, not pinned): the release before carries the pins these checks read.
        before = pending_release(self.pw)
        title = fork["previous"][before] if before else fork
        self.assertRegex(title["eboot_build_id"], r"^[0-9a-f]{40}$")
        if not before:
            self.assertNotIn(fork["eboot_sha256"], [p["eboot_sha256"] for p in fork["previous"].values()])
        self.assertEqual(self.pw["tag"], "v0.2.0")
        self.assertEqual(self.pw["revision"], "644e32e400c555e340d507383398c5d21b39b0b0")
        self.assertEqual(self.pw["release"]["sha256"],
                         "7585efc624c2f8077c0d579a045ef808129a7b0bc525a9dd9c5c6db0c51626ca")
        # The title changes with 0004/0005 (the .2 one is kept as the previous pin).
        self.assertEqual(self.pw["fork"]["previous"]["0.2.0-ps5steam.2"]["eboot_sha256"],
                         "49ae1f91e704f356cf42566590af98b5c95286cfd573171a773251efee248431")
        self.assertEqual(len(title["eboot_sha256"]), 64)
        self.assertNotEqual(self.pw["fork"]["eboot_sha256"], self.pw["fork"]["previous"]["0.2.0-ps5steam.2"]["eboot_sha256"])
        # .4 rebuilds the title (pad 0010-0013); the deployed .3 one stays the previous pin, for a rollback.
        self.assertEqual(self.pw["fork"]["previous"]["0.2.0-ps5steam.3"]["eboot_sha256"],
                         "8e0745ca0eeb4b24fc23141b444c01b65d9079aba0f16670050770c4b5458021")
        self.assertNotEqual(self.pw["fork"]["eboot_sha256"], self.pw["fork"]["previous"]["0.2.0-ps5steam.3"]["eboot_sha256"])
        # .5 rebuilds it again (0015-0020); the .4 one (on the console since 2026-10-28) is the rollback pin.
        self.assertEqual(self.pw["fork"]["previous"]["0.2.0-ps5steam.4"]["eboot_sha256"],
                         "9ad8a6b629cd110173b3cf9bf6cfa795751588ee8096ac3e622aa1d539deef71")
        self.assertNotEqual(self.pw["fork"]["eboot_sha256"], self.pw["fork"]["previous"]["0.2.0-ps5steam.4"]["eboot_sha256"])
        # .6 rebuilds it again (0021-0024); the .5 one (on the console since 2026-10-29) is the rollback pin.
        self.assertEqual(self.pw["fork"]["previous"]["0.2.0-ps5steam.5"]["eboot_sha256"],
                         "702deecd366ac2741defada1145da0d169c7323e5c91b0eb2df79523a64210b7")
        self.assertNotEqual(self.pw["fork"]["eboot_sha256"], self.pw["fork"]["previous"]["0.2.0-ps5steam.5"]["eboot_sha256"])
        # The capabilities of .22 (bits the app reads); a later release only appends.
        self.assertEqual(self.pw["fork"]["capabilities"][:26], ["return", "exit", "stick_keys", "dualsense", "library128",
                                                           "vkd3d", "deadzone", "media", "dotnet", "ds_extras",
                                                           "ds_summary", "input_switch", "mouse_wheel", "amd_ags", "vkd3d_env",
                                                           "memory_guard", "audio_surround", "refresh_120",
                                                           "players4", "pad_playstation", "overlay", "base_layers",
                                                           "stall_text", "url_open", "chromium_memory", "game_locale"])
        self.assertEqual(self.gbe["tag"], "release-2026_09_27")

    def test_pending_release_only_when_explicit(self):
        """pending_release: a lock with any pin of its current release written is a pinned one (checked in full); one with
        none written is on its way only when the release before is pinned in full."""
        pw = json.loads(json.dumps(self.pw))
        fork, template = pw["fork"], pw["build"]["template"]
        before = pending_release(pw)
        if before:   # pin the copy by hand: no longer pending
            fork["eboot_sha256"], fork["eboot_build_id"], template["zip_sha256"] = "a" * 64, "b" * 40, "c" * 64
            self.assertIsNone(pending_release(pw))
        else:        # unpin the copy: pending, as after bump
            fork["previous"][fork["runtime_version"]] = {"eboot_sha256": fork["eboot_sha256"], "eboot_build_id": fork["eboot_build_id"]}
            template["previous_zip_sha256"][fork["runtime_version"]] = template["zip_sha256"]
            fork["previous_runtime_versions"].append(fork["runtime_version"])
            base, number = fork["runtime_version"].rsplit(".", 1)
            fork["runtime_version"] = f"{base}.{int(number) + 1}"
            fork["eboot_sha256"] = fork["eboot_build_id"] = template["zip_sha256"] = ""
            fork["child_loader_sha256"] = ""
            self.assertEqual(pending_release(pw), f"{base}.{number}")
        fork["eboot_sha256"], fork["eboot_build_id"], template["zip_sha256"] = "", "", ""
        fork["child_loader_sha256"] = "d" * 64                                       # one pin written: not pending
        self.assertIsNone(pending_release(pw))
        fork["child_loader_sha256"] = ""
        last = fork["previous_runtime_versions"][-1]
        saved = fork["previous"].pop(last)                                            # the release before not pinned
        self.assertIsNone(pending_release(pw))
        fork["previous"][last] = saved

    def test_upstream_memory_patches(self):
        """0.2.0-ps5steam.5: #470 (the Unix heap in direct memory) and #727 (Wine 0982, the high area up to
        512 GiB; 0604, stacks committed as Windows does) after #688, each with its upstream author and commit."""
        first, *memory = self.wine["upstream_patches"]
        self.assertEqual(first["commit"], "083d450b153f187ae38afb6639ae40cb70f23730")
        expected = [("22f0d486867c32cc603efafa47f1b700ffec661b", 470, "Leo Lobato <leo@lobato.org>", []),
                    ("ad7d31372ad057a4eaded41d783a6e7b1cfb1384", 727, "Leonardo Lobato <leo@lobato.org>",
                     ["0982-ntdll-ps5-high-area-as-large-as-the-kernel-grants.patch"]),
                    ("d393828f4194bdca4b70451d7e18cef98f5b5ceb", 727, "Manuel Pereira <manuelpereiralds@gmail.com>",
                     ["0604-ntdll-ps5-commit-stacks-as-windows-does.patch"])]
        self.assertEqual(len(memory), len(expected))
        for patch, (commit, pull, author, wine_patches) in zip(memory, expected):
            with self.subTest(patch=patch["file"]):
                self.assertEqual((patch["commit"], patch["pull"], patch["wine_patches"]), (commit, pull, wine_patches))
                text = (rb.UPSTREAM_PATCH_DIR / patch["file"]).read_text()
                self.assertEqual(sha(text.encode()), patch["sha256"])
                self.assertTrue(text.startswith(f"From {commit} "))
                self.assertIn(f"From: {author}", text)
                self.assertTrue(patch["file"].startswith(f"000{memory.index(patch) + 2}-upstream-{commit[:7]}-"))
                for name in wine_patches:
                    self.assertIn(f"+++ b/wine/patches/{name}", text)
        self.assertIn("PW_PS5_HIGH_RESERVE_GB", (rb.UPSTREAM_PATCH_DIR / memory[1]["file"]).read_text())

    def test_upstream_patch_is_688(self):
        patch = self.wine["upstream_patches"][0]
        self.assertEqual((patch["commit"], patch["pull"]), ("083d450b153f187ae38afb6639ae40cb70f23730", 688))
        text = (rb.UPSTREAM_PATCH_DIR / patch["file"]).read_text()
        self.assertEqual(sha(text.encode()), patch["sha256"])
        self.assertTrue(text.startswith(f"From {patch['commit']} "))
        self.assertIn("+++ b/wine/patches/0603-ntdll-report-the-ps5-title-s-memory.patch", text)
        self.assertIn('MESSAGE( "wine: memory %llu MiB', text)
        self.assertIn("+void __wine_ps5_memory_budget(", text)
        # It touches no title code: the fork's eboot.bin stays the pinned one.
        touched = {line.split()[2][2:] for line in text.splitlines() if line.startswith("diff --git ")}
        self.assertFalse({t for t in touched if t.startswith(("native/", "src/", "include/"))})
        self.assertEqual(patch["wine_patches"], ["0603-ntdll-report-the-ps5-title-s-memory.patch"])
        # 88 + 0603 (#688) + 0474-0476 (PC5 0004) + 0490/0491 (PC5 0009/0037) + 0919 (PC5 0021) + 0920 (fork 0016)
        # + 0604, 0982 (#727) = 98 in .5; + 0921 (fork 0021), 0922 (fork 0023) in .6 (docs/RUNTIME_06.md).
        series = self.wine["wine_series"]
        self.assertEqual(series["control_patches"], 88)
        # current, or previous[.29] once a later release exists (.30: + 1231, fork 0100)
        self.assertEqual(series["previous"].get("0.2.0-ps5steam.29", series)["patches"], 273)   # .29: + 1230 (fork 0099)
        self.assertEqual(self.wine["wine_series"]["previous"]["0.2.0-ps5steam.28"]["patches"], 272)   # .24-.28: + 1163 (fork 0094)
        self.assertEqual(self.wine["wine_series"]["previous"]["0.2.0-ps5steam.23"]["patches"], 271)   # .23: 1122-1186, 1155-1162, the fold 1187 + 1191-1193
        self.assertEqual(self.wine["wine_series"]["previous"]["0.2.0-ps5steam.22"]["patches"], 229)   # .21/.22: 1085-1121
        self.assertEqual(self.wine["wine_series"]["previous"]["0.2.0-ps5steam.20"]["patches"], 194)   # + 1084 in .20
        self.assertEqual(self.wine["wine_series"]["previous"]["0.2.0-ps5steam.19"]["patches"], 193)   # + 1078-1083 in .19
        self.assertEqual(self.wine["wine_series"]["previous"]["0.2.0-ps5steam.18"]["patches"], 187)   # + 1078-1080 (fork 0054) in .19
        self.assertEqual(self.wine["wine_series"]["previous"]["0.2.0-ps5steam.8"]["patches"], 103)   # + 0994 in .9
        self.assertEqual(self.wine["wine_series"]["previous"]["0.2.0-ps5steam.7"]["patches"], 101)   # + 0871, 0993 in .8
        self.assertEqual(self.wine["wine_series"]["previous"]["0.2.0-ps5steam.6"]["patches"], 100)   # + 0923 (fork 0025) in .7
        self.assertEqual(self.wine["wine_series"]["previous"]["0.2.0-ps5steam.5"]["patches"], 98)
        self.assertEqual(self.wine["wine_series"]["previous"]["0.2.0-ps5steam.3"]["patches"], 92)
        self.assertEqual(self.wine["wine_series"]["previous"]["0.2.0-ps5steam.4"]["patches"], 95)
        self.assertEqual(self.wine["wine_series"]["control_sha256"], self.pw["build"]["template"]["wine_series_sha256"])

    def test_build_pins(self):
        self.assertEqual(self.wine["prx_foundation"]["revision"], "30597512539e7edfde079cbcaf4a626bc0a948c5")
        self.assertEqual(self.wine["ship"], ["x86_64-unix/ntdll.prx", "x86_64-unix/xinput1_3.prx",
                                             "x86_64-windows/ntdll.dll", "x86_64-windows/xinput1_3.dll",
                                             "x86_64-windows/wow64win.dll", "i386-windows/ntdll.dll",
                                             "i386-windows/xinput1_3.dll", "x86_64-unix/winedmo.prx",
                                             "x86_64-unix/winegstreamer.prx", "x86_64-windows/winegstreamer.dll",
                                             "i386-windows/winegstreamer.dll", "x86_64-windows/dnsapi.dll",
                                             "i386-windows/dnsapi.dll", "x86_64-unix/win32u.prx"] +
                         [f"{arch}-windows/xaudio2_{i}.dll" for arch in ("x86_64", "i386") for i in range(10)] +
                         ["x86_64-windows/mciavi32.dll", "i386-windows/mciavi32.dll"] +   # .7: Wine 0923 (fork 0025)
                         ["x86_64-unix/wineserver.prx"] +   # .8: Wine 0871, 0993 (fork 0027, 0028)
                         # .15: the PE modules of Wine 1001-1060 (fork 0042), both architectures, and wow64 (x86_64)
                         [f"{arch}-windows/{m}.dll" for m in ("kernelbase", "d3d9", "dxcore", "nsi", "d3dx11_43", "gdi32", "wined3d",
                                                               "rtworkq", "amd_ags_x64", "xlive", "crtdll", "msvcr70", "msvcr71",
                                                               "msvcr80", "msvcr90", "msvcr100", "msvcr110", "msvcr120", "msvcrt",
                                                               "msvcrtd", "ucrtbase") for arch in ("x86_64", "i386")] +
                         ["x86_64-windows/wow64.dll"] +
                         ["x86_64-unix/wineps5.prx"] +   # .15: sound over 8 channels (fork 0048)
                         ["x86_64-unix/libvulkan.prx"] +   # .15: RADV with PC5's patches (wine_ps5.radv)
                         [f"{arch}-windows/{m}.dll" for m in ("dinput", "dinput8", "windows.gaming.input")
                          for arch in ("x86_64", "i386")] +   # .15: the controller for DirectInput and WGI (fork 0050)
                         ["x86_64-windows/mmdevapi.dll", "i386-windows/mmdevapi.dll"] +   # .19: speakers each run (Wine 1078, fork 0054)
                         # .21: the PE modules of Wine 1087-1119 (fork 0061-0070), both architectures
                         [f"{arch}-windows/{m}.dll" for m in ("iphlpapi", "msvcp80", "msvcp90",
                                                               *(f"d3dx9_{i}" for i in range(24, 44)), "dbghelp", "quartz",
                                                               "colorcnv", "msvproc", "mfplat", "mfreadwrite", "mf")
                          for arch in ("x86_64", "i386")] +
                         # .23: the translator (fork 0075-0079) and DirectShow / Media Foundation (Wine 1175-1184, fork 0087)
                         ["x86_64-unix/wowprospero.prx"] +
                         [f"{arch}-windows/{m}.dll" for arch in ("i386", "x86_64") for m in ("amstream", "qasf", "mfmediaengine")] +
                         ["x86_64-unix/ntdll.prx.elf"] +   # .26: ntdll's unsigned ELF for pw_child.elf (fork 0096)
                         ["x86_64-windows/resampledmo.dll", "i386-windows/resampledmo.dll"])   # .43: Spyro's sound (fork 0153)
        # New to the release: the media modules (dnsapi.dll replaces the release's), .15's amd_ags_x64 and xlive, .26's
        # ntdll.prx.elf.
        self.assertEqual(self.wine["added"], self.wine["ship"][7:11] + ["x86_64-windows/amd_ags_x64.dll", "i386-windows/amd_ags_x64.dll",
                                                                       "x86_64-windows/xlive.dll", "i386-windows/xlive.dll",
                                                                       "x86_64-unix/ntdll.prx.elf"])
        self.assertEqual(set(self.wine["modules_sha256"]), set(self.wine["ship"]))
        before = pending_release(self.pw)
        for name, value in self.wine["modules_sha256"].items():
            if before and not value:
                value = self.wine["previous_modules_sha256"][before][name]
            self.assertRegex(value, r"^[0-9a-f]{64}$", name)
        self.assertTrue(all(rb.ship_name_ok(name) for name in self.wine["ship"]))
        self.assertEqual(self.wine["previous_modules_sha256"]["0.2.0-ps5steam.2"],
                         {"x86_64-unix/ntdll.prx": "9c6d95bf40161bbbdbe645a2774c4408d85c0011c11095bd7a740bdf466b93d5"})
        names = [name for name, _url, _sha in rb.downloads_list(self.pw, self.gbe)]
        self.assertIn(self.wine["freetype"]["file"], names)
        env = rb.wine_ps5_env(self.pw, 6)
        values = dict(env[i + 1].split("=", 1) for i in range(0, len(env), 2))
        self.assertEqual(values["UPSTREAM_ROOT"], self.wine["upstream_root"])
        self.assertEqual((values["PW_COMMIT"], values["JOBS"]), (self.pw["revision"], "6"))
        self.assertEqual((values["FFMPEG_COMMIT"], self.wine["ffmpeg"]["tag"]),
                         ("1041abdc962f4cc4f394aa8de9dc5236c0c3b9e7", "n8.1.3"))
        template = self.pw["build"]["template"]
        self.assertEqual(template["content_version"], "0.2.0-ps5steam.1")
        self.assertEqual(template["content_zip_sha256"], template["reference_zip_sha256"])
        before = pending_release(self.pw)   # a release on its way: the template of the release before is pinned
        if before:
            self.assertEqual(len(template["previous_zip_sha256"][before]), 64)
        else:
            self.assertEqual(len(template["zip_sha256"]), 64)
            self.assertNotIn(template["zip_sha256"], template["previous_zip_sha256"].values())

    def test_ship_names(self):
        for good in ("x86_64-unix/ntdll.prx", "i386-windows/xinput1_3.dll", "x86_64-windows/wow64win.dll",
                     "x86_64-unix/ntdll.prx.elf"):
            self.assertTrue(rb.ship_name_ok(good), good)
        for bad in ("ntdll.prx", "x86_64-unix/ntdll.dll", "i386-unix/ntdll.prx", "x86_64-unix/ntdll.elf",
                    "x86_64-windows/ntdll.prx.elf", "x86_64-windows/a/b.dll",
                    "x86_64-windows/../x.dll", "arm64-windows/x.dll", "x86_64-windows/", "x86_64-windows/a|b.dll"):
            self.assertFalse(rb.ship_name_ok(bad), bad)
        pw = json.loads(json.dumps(self.pw))
        pw["wine_ps5"]["ship"].append("x86_64-windows/xinput1_4.dll")         # shipped but not pinned
        with mock.patch.object(rb, "locks", return_value=(pw, self.gbe)):
            self.assertTrue(any(p.startswith("wine_ps5:") for p in rb.verify_tree(need_downloads=False)))

    def test_pe_normalized(self):
        def pe(stamp: int, checksum: int, body: bytes = b"code") -> bytes:
            head = bytearray(0x80)
            head[:2], head[0x3c:0x40] = b"MZ", (0x80).to_bytes(4, "little")
            nt = bytearray(b"PE\0\0" + bytes(20 + 96))
            nt[8:12], nt[24 + 64:24 + 68] = stamp.to_bytes(4, "little"), checksum.to_bytes(4, "little")
            return bytes(head + nt) + body
        a, b = pe(1791636699, 0x56b0f), pe(1792941890, 0x5558a)
        self.assertNotEqual(a, b)
        self.assertEqual(rb.pe_normalized(a), rb.pe_normalized(b))
        self.assertNotEqual(rb.pe_normalized(a), rb.pe_normalized(pe(1, 2, b"codE")))
        for bad in (b"", b"MZ" + bytes(10), b"ELF" + bytes(0x100), pe(1, 2)[:0x90]):
            with self.assertRaises(rb.BuildError):
                rb.pe_normalized(bad)
        release = self.tmp / "release.zip"
        fake_release(release, {"PPSA99995/win/wine/lib/wine/x86_64-windows/xinput1_3.dll": (a, 0o644),
                               "PPSA99995/win/wine/lib/wine/i386-windows/ntdll.dll": (a, 0o644),
                               "PPSA99995/win/wine/lib/wine/x86_64-windows/wow64win.dll": (a, 0o644)})
        built = self.tmp / "pe"
        for name, data in (("x86_64-windows/xinput1_3.dll", b), ("i386-windows/ntdll.dll", pe(5, 6, b"other")),
                           ("x86_64-windows/wow64win.dll", pe(5, 6, b"code-with-debug-info")),
                           ("x86_64-windows/new.dll", b)):
            (built / name).parent.mkdir(parents=True, exist_ok=True)
            (built / name).write_bytes(data)
        stripped = self.tmp / "pe-stripped/x86_64-windows"
        stripped.mkdir(parents=True)
        (stripped / "wow64win.dll").write_bytes(pe(7, 8))
        report = rb.compare_pe_modules(built, release, host_form=self.tmp / "pe-stripped")
        self.assertEqual((report["x86_64-windows/xinput1_3.dll"]["identical"],
                          report["x86_64-windows/xinput1_3.dll"]["normalized_identical"]), (False, True))
        self.assertFalse(report["i386-windows/ntdll.dll"]["normalized_identical"])
        self.assertEqual((report["x86_64-windows/wow64win.dll"]["normalized_identical"],
                          report["x86_64-windows/wow64win.dll"]["stripped_normalized_identical"]), (False, True))
        self.assertNotIn("release_sha256", report["x86_64-windows/new.dll"])

    def test_pe_code_identical(self):
        """Sections compared as loaded: the file alignment, a build id and
        debug sections aside (the release's wow64win.dll is stripped and
        512-aligned, ours unstripped and 4096-aligned)."""
        def pe(sections: list[tuple[str, int, bytes]], align: int) -> bytes:
            head = bytearray(0x80)
            head[:2], head[0x3c:0x40] = b"MZ", (0x80).to_bytes(4, "little")
            nt = bytearray(b"PE\0\0" + bytes(20 + 96))
            nt[6:8], nt[20:22] = len(sections).to_bytes(2, "little"), (96).to_bytes(2, "little")
            table, body = bytearray(), bytearray()
            offset = -(-(len(head) + len(nt) + 40 * len(sections)) // align) * align
            for name, rva, data in sections:
                raw = -(-len(data) // align) * align
                table += name.encode().ljust(8, b"\0") + b"".join(v.to_bytes(4, "little") for v in
                                                                 (len(data), rva, raw, offset + len(body))) + bytes(16)
                body += data.ljust(raw, b"\0")
            out = bytes(head + nt + table)
            return out.ljust(offset, b"\0") + bytes(body)
        code = [(".text", 0x1000, b"\x55\x48\x89\xe5" * 8), (".rdata", 0x2000, b"strings\0")]
        ours = pe(code + [(".buildid", 0x3000, b"RSDS-ours"), ("/4", 0x4000, b"dwarf")], 4096)
        theirs = pe(code + [(".buildid", 0x3000, b"RSDS-theirs")], 512)
        self.assertEqual(rb.pe_sections(ours)[".text"], (0x1000, b"\x55\x48\x89\xe5" * 8))
        self.assertTrue(rb.pe_code_identical(ours, theirs))
        changed = pe([(".text", 0x1000, b"\x55\x48\x89\xe6" * 8), code[1]], 512)
        self.assertFalse(rb.pe_code_identical(ours, changed))
        moved = pe([(".text", 0x1800, code[0][2]), code[1]], 512)
        self.assertFalse(rb.pe_code_identical(ours, moved))

    def test_tampered_upstream_patch_is_reported(self):
        patches = self.tmp / "up"
        shutil.copytree(rb.UPSTREAM_PATCH_DIR, patches)
        first = sorted(patches.glob("*.patch"))[0]
        first.write_bytes(first.read_bytes() + b"\n")
        (patches / "0002-extra.patch").write_text("Subject: x\n")
        with mock.patch.object(rb, "UPSTREAM_PATCH_DIR", patches):
            problems = rb.verify_tree(need_downloads=False)
        self.assertTrue(any("upstream-patches" in p and first.name in p and "changed" in p for p in problems))
        self.assertTrue(any("0002-extra.patch is not in the lock" in p for p in problems))

    def test_container_mounts_the_release_build_root(self):
        calls = []

        def fake_docker(*args, **kwargs):
            calls.append(list(args))
            if args[0] == "inspect":
                return subprocess.CompletedProcess(args, 1, stdout="", stderr="")
            return subprocess.CompletedProcess(args, 0, stdout="", stderr="")
        with mock.patch.object(rb, "docker", fake_docker), mock.patch.object(rb, "OUT", self.tmp):
            rb.run_wine_ps5_container("control", self.pw, 4)
        (run,) = [c for c in calls if c[0] == "run"]
        parent = self.wine["upstream_root"].rsplit("/", 1)[0]
        self.assertIn(f"ps5steam-runtime-wineps5-control:{parent}", run)
        self.assertIn(f"{rb.UPSTREAM_PATCH_DIR}:/upstream-patches:ro", run)
        self.assertIn(f"{rb.PATCH_DIR}:/patches:ro", run)          # since .3 the fork's series changes Wine too
        self.assertEqual(run[-1], "control")
        self.assertIn("/scripts/build-wine-ps5.sh", run[-2])

    def test_compare_modules_and_outputs(self):
        release = self.tmp / "release.zip"
        fake_release(release)
        modules = rb.release_modules(release)
        self.assertEqual(modules, {"ntdll.prx": b"ntdll"})
        built = self.tmp / "wine-ps5/patched/prx"
        built.mkdir(parents=True)
        (built / "ntdll.prx").write_bytes(b"ntdlX")
        (built / "extra.prx").write_bytes(b"x")
        report = rb.compare_modules(built, modules)
        self.assertEqual((report["ntdll.prx"]["identical"], report["ntdll.prx"]["different_bytes"]), (False, 1))
        self.assertNotIn("release_sha256", report["extra.prx"])
        pe = self.tmp / "wine-ps5/patched/pe/i386-windows"
        pe.mkdir(parents=True)
        (pe / "xinput1_3.dll").write_bytes(b"MZxinput")
        pw = json.loads(json.dumps(self.pw))
        pw["wine_ps5"]["ship"] = ["x86_64-unix/ntdll.prx", "i386-windows/xinput1_3.dll"]
        pw["wine_ps5"]["modules_sha256"] = {"x86_64-unix/ntdll.prx": sha(b"ntdlX"),
                                            "i386-windows/xinput1_3.dll": sha(b"MZxinput")}
        with mock.patch.object(rb, "OUT", self.tmp):
            self.assertEqual(rb.wine_ps5_outputs(pw), {"x86_64-unix/ntdll.prx": built / "ntdll.prx",
                                                       "i386-windows/xinput1_3.dll": pe / "xinput1_3.dll"})
            pw["wine_ps5"]["modules_sha256"]["i386-windows/xinput1_3.dll"] = SHA_A
            with self.assertRaises(rb.BuildError):
                rb.wine_ps5_outputs(pw)
            pw["wine_ps5"]["modules_sha256"]["i386-windows/xinput1_3.dll"] = sha(b"MZxinput")
            (built / "ntdll.prx").unlink()
            with self.assertRaises(rb.BuildError):
                rb.wine_ps5_outputs(pw)

    def package(self, out: str, wine: dict | None):
        release = self.tmp / "release.zip"
        if not release.exists():
            fake_release(release)
            (self.tmp / "eboot.bin").write_bytes(b"fork-eboot")
            (self.tmp / "pw_child.elf").write_bytes(FAKE_LOADER)   # child_processes (C39) ships it
            fake_gbe(self.tmp / "gbe", self.gbe["tag"])
        return rb.build_package(release_zip=release, eboot=self.tmp / "eboot.bin", gbe_dir=self.tmp / "gbe",
                                out_dir=self.tmp / out, pw=self.pw, gbe=self.gbe, wine_modules=wine)

    def test_package_carries_the_rebuilt_module(self):
        module = self.tmp / "ntdll-built.prx"
        module.write_bytes(b"ntdll with 0603")
        plain = self.package("plain", None)
        package = self.package("p", {"ntdll.prx": module})
        version = self.pw["fork"]["runtime_version"]                               # the lock's current release
        self.assertTrue(rm.version_ok(version))
        self.assertNotEqual(version, self.pw["fork"]["upstream_runtime_version"])
        self.assertEqual(package["version"], version)
        self.assertEqual(package["template_version"], version)
        self.assertEqual(package["wine_modules"], {f"{rb.WINE_UNIX_DIR}/ntdll.prx": sha(b"ntdll with 0603")})
        manifest = json.loads((self.tmp / "p" / package["runtime_manifest"]).read_text())
        self.assertEqual(rm.check_document(manifest), [])
        self.assertEqual((manifest["wine"], manifest["template"], manifest["gbe"]),
                         ("rebuilt", version, self.gbe["tag"]))
        self.assertIn("dualsense", manifest["capabilities"])
        self.assertEqual([p["commit"] for p in manifest["wine_patches"]], [p["commit"] for p in self.wine["upstream_patches"]])
        by_path = {f["path"]: f for f in manifest["files"]}
        entry = by_path[f"{rb.WINE_UNIX_DIR}/ntdll.prx"]
        self.assertEqual((entry["sha256"], entry["exec"]), (sha(b"ntdll with 0603"), True))
        for patch in self.wine["upstream_patches"]:
            self.assertEqual(by_path[f"ps5steam-source/upstream/{patch['file']}"]["sha256"], patch["sha256"])
        with zipfile.ZipFile(self.tmp / "p" / package["zip"]) as z:
            self.assertEqual(z.read(f"homebrew/PPSA99995/{rb.WINE_UNIX_DIR}/ntdll.prx"), b"ntdll with 0603")
            source = z.read("homebrew/PPSA99995/ps5steam-source/SOURCE.txt")
            self.assertIn(b"tools/build_wine_ps5.sh", source)
            self.assertIn(b"the upstream commits in upstream/ and then the patches in this folder", source)
        plain_files = {f["path"] for f in json.loads((self.tmp / "plain" / plain["runtime_manifest"]).read_text())["files"]}
        self.assertEqual(set(by_path) - plain_files,
                         {f"ps5steam-source/upstream/{p['file']}" for p in self.wine["upstream_patches"]})
        self.assertNotIn("wine_modules", plain)
        with self.assertRaises(rb.BuildError):
            self.package("bad", {"missing.prx": module})
        with self.assertRaises(rb.BuildError):
            self.package("bad1", {"x86_64-windows/../escape.dll": module})
        with self.assertRaises(rb.BuildError):
            rb.build_package(release_zip=self.tmp / "release.zip", eboot=None, gbe_dir=self.tmp / "gbe",
                             out_dir=self.tmp / "bad2", pw=self.pw, gbe=self.gbe, wine_modules={"ntdll.prx": module})


class WinePeModules(unittest.TestCase):
    """0.2.0-ps5steam.3: PE modules (i386/x86_64-windows) replace the
    release's in the package, keep the release's modes, and the console's
    full check accepts the result."""

    def test_package_replaces_pe_modules(self):
        tmp = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, tmp)
        pw, gbe = rb.locks()
        lib = "PPSA99995/win/wine/lib/wine/"
        fake_release(tmp / "release.zip", {lib + "x86_64-windows/xinput1_3.dll": (b"MZold64", 0o644),
                                           lib + "i386-windows/xinput1_3.dll": (b"MZold32", 0o644),
                                           lib + "x86_64-unix/xinput1_3.prx": (b"xinput-old", 0o755)})
        (tmp / "eboot.bin").write_bytes(b"fork-eboot")
        (tmp / "pw_child.elf").write_bytes(FAKE_LOADER)   # child_processes (C39) ships it
        modules = {}
        for name, data in (("x86_64-unix/ntdll.prx", b"ntdll new"), ("x86_64-unix/xinput1_3.prx", b"xinput new"),
                           ("x86_64-windows/xinput1_3.dll", b"MZnew64"), ("i386-windows/xinput1_3.dll", b"MZnew32")):
            modules[name] = tmp / name.replace("/", "_")
            modules[name].write_bytes(data)
        package = rb.build_package(release_zip=tmp / "release.zip", eboot=tmp / "eboot.bin",
                                   gbe_dir=fake_gbe(tmp / "gbe", gbe["tag"]), out_dir=tmp / "pkg", pw=pw, gbe=gbe,
                                   wine_modules=modules)
        self.assertEqual(set(package["wine_modules"]), {f"win/wine/lib/wine/{n}" for n in modules})
        manifest = json.loads((tmp / "pkg" / package["runtime_manifest"]).read_text())
        by_path = {f["path"]: f for f in manifest["files"]}
        self.assertEqual((by_path["win/wine/lib/wine/x86_64-windows/xinput1_3.dll"]["sha256"],
                          by_path["win/wine/lib/wine/x86_64-windows/xinput1_3.dll"]["exec"]), (sha(b"MZnew64"), False))
        self.assertTrue(by_path["win/wine/lib/wine/x86_64-unix/xinput1_3.prx"]["exec"])
        self.assertEqual({w["path"] for w in manifest["wine_modules"]}, set(package["wine_modules"]))
        with zipfile.ZipFile(tmp / "pkg" / package["zip"]) as z:
            self.assertEqual(z.read("homebrew/PPSA99995/win/wine/lib/wine/i386-windows/xinput1_3.dll"), b"MZnew32")
            for patch in pw["fork"]["patches"]:
                self.assertEqual(sha(z.read("homebrew/PPSA99995/ps5steam-source/" + patch["file"])), patch["sha256"])
        with self.assertRaises(rb.BuildError):        # the release has no such module to replace
            rb.build_package(release_zip=tmp / "release.zip", eboot=tmp / "eboot.bin", gbe_dir=tmp / "gbe",
                             out_dir=tmp / "bad", pw=pw, gbe=gbe, wine_modules={"x86_64-windows/new.dll": tmp / "eboot.bin"})


class DualSensePatches(unittest.TestCase):
    """The fork's 0004 is PC5's dualsense mode (title, sink, Wine patches
    0474-0476, the build script), 0005 our light bar and trigger effects in
    the title only."""

    def setUp(self):
        self.pw, _ = rb.locks()
        self.by_file = {p["file"]: p for p in self.pw["fork"]["patches"]}

    def touched(self, text: str) -> set[str]:
        return {line.split()[2][2:] for line in text.splitlines() if line.startswith("diff --git ")}

    def test_0004_is_pc5s(self):
        name = "0004-PC5-dualsense-mode-the-controller-as-the-DualSense-a.patch"
        text = (rb.PATCH_DIR / name).read_text()
        self.assertIn("From: bornaradusin <bornaradusin@users.noreply.github.com>", text)
        self.assertIn("1109437a6d9df903f95bd497273189cb58f5e9d0", text)            # PC5 v1.3.0, named in the commit
        self.assertIn("1109437a6d9df903f95bd497273189cb58f5e9d0", self.by_file[name]["origin"])
        self.assertEqual(self.by_file[name]["capabilities"], ["dualsense"])
        touched = self.touched(text)
        for wine_patch in ("0474-wow64win-convert-the-input-of-a-hardware-message.patch",
                           "0475-xinput-ps5-the-title-controller-as-a-dualsense.patch",
                           "0476-ntdll-load-xinput-for-the-dualsense.patch"):
            self.assertIn(f"wine/patches/{wine_patch}", touched)
        self.assertTrue({"native/wine64_main.c", "wine/ps5/pw_wine_sink.c", "wine/ps5/input/pw_dualsense.h",
                         "tools/build_wine_ps5.sh"} <= touched)
        self.assertIn('PW_DUALSENSE", "1"', text)                                  # the title sets the mode for Wine
        self.assertIn("+        pw_wine_set_dualsense pw_wine_dualsense_output pw_wine_dualsense pw_wine_dualsense_report", text)
        self.assertIn('[ "$arch" != x86_64 ] || modules="$modules wow64 wow64win"', text)
        self.assertNotIn("+#include \"pc5", text)                                 # nothing of PC5's own title code

    def test_0005_is_title_only(self):
        name = "0005-ps5steam-dualsense-mode-the-game-s-light-bar-and-tri.patch"
        text = (rb.PATCH_DIR / name).read_text()
        self.assertIn("From: sysophelper <sysophelper@gmail.com>", text)
        self.assertTrue(all(t.startswith(("native/", "tests/")) for t in self.touched(text)), self.touched(text))
        for symbol in ("scePadSetLightBar", "scePadResetLightBar", "scePadSetTriggerEffect"):
            self.assertIn(f"+extern int {symbol}(", text)
        self.assertIn('_Static_assert(sizeof(PwPadPs5TriggerParam)==120,"ScePadTriggerEffectParam ABI")', text)
        self.assertIn("#ifndef PW_PC5", text)                                       # PC5's own title keeps its path

    def test_not_carried_says_why(self):
        reasons = self.pw["fork"]["not_carried"]
        self.assertNotIn("PC5 0004 mode = dualsense", reasons)
        self.assertIn("xinput mode only", reasons["PC5 0005 Windows.Gaming.Input (Wine patch 0477)"])
        self.assertIn("win32u.prx", reasons["PC5 0013 dialog keys (Wine patch 0911)"])


class TemplateRetag(unittest.TestCase):
    """runtime_build.py template-retag: the same files under a new version."""

    def setUp(self):
        case = TemplatePrefix("test_export")
        case.setUp()
        self.addCleanup(case.doCleanups)
        case.finish()
        self.case, self.out = case, case.tmp / "out"
        mt.export(argparse.Namespace(prefix=str(case.prefix), version="0.2.0-ps5steam.1", wine_commit="w" * 40,
                                     pw_commit="p" * 40, dxvk_version="9.9", out=str(self.out)))
        self.source = self.out / "ps5steam-template-0.2.0-ps5steam.1.zip"

    def test_retag_keeps_the_files(self):
        doc = rb.retag_template(self.source, "0.2.0-ps5steam.1", "0.2.0-ps5steam.2", self.out, "why")
        old = json.loads((self.out / "template.json").read_text())
        self.assertEqual((doc["version"], doc["content_version"], doc["retag_reason"]),
                         ("0.2.0-ps5steam.2", "0.2.0-ps5steam.1", "why"))
        self.assertEqual((doc["files"], doc["dirs"], doc["wine_commit"]), (old["files"], old["dirs"], "w" * 40))
        self.assertEqual(rm.check_document(doc), [])
        new = self.out / "ps5steam-template-0.2.0-ps5steam.2.zip"
        old_members, new_members = rb.zip_contents(self.source), rb.zip_contents(new)
        plan = rb.upload_plan(old_members, new_members, old_base=rb.template_base("0.2.0-ps5steam.1"),
                              new_base=rb.template_base("0.2.0-ps5steam.2"))
        self.assertEqual(plan["upload"], ["ps5steam/runtime/template/0.2.0-ps5steam.2/template.json"])
        self.assertEqual((len(plan["same"]), plan["gone"]), (len(old["files"]), []))
        sums = dict(reversed(line.split()) for line in (self.out / "SHA256SUMS").read_text().splitlines())
        self.assertEqual(sums[new.name], rm.sha256_file(new))
        self.assertEqual(sums[self.source.name], rm.sha256_file(self.source))      # the old entry stays
        first = rm.sha256_file(new)
        rb.retag_template(self.source, "0.2.0-ps5steam.1", "0.2.0-ps5steam.2", self.out, "why")
        self.assertEqual(rm.sha256_file(new), first)                                # reproducible
        self.assertEqual(len((self.out / "SHA256SUMS").read_text().splitlines()), 4)

    def test_refusals(self):
        with self.assertRaises(rb.BuildError):
            rb.retag_template(self.source, "0.2.0-ps5steam.1", "0.2.0-ps5steam.1", self.out, "x")
        with self.assertRaises(rb.BuildError):
            rb.retag_template(self.source, "0.2.0-ps5steam.9", "0.2.0-ps5steam.2", self.out, "x")
        tampered = self.out / "tampered.zip"
        with zipfile.ZipFile(self.source) as z, zipfile.ZipFile(tampered, "w") as t:
            for info in z.infolist():
                data = z.read(info)
                t.writestr(info, data + b"!" if info.filename.endswith("kernel32.dll") else data)
        with self.assertRaises(rb.BuildError):
            rb.retag_template(tampered, "0.2.0-ps5steam.1", "0.2.0-ps5steam.2", self.out, "x")
        self.assertFalse((self.out / "ps5steam-template-0.2.0-ps5steam.2.zip").exists())


class UploadDir(unittest.TestCase):
    """runtime_build.py upload-dir: what changed since the console's runtime,
    at its /data paths."""

    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.tmp)
        self.pw, self.gbe = rb.locks()
        self.v = self.pw["fork"]["runtime_version"]
        self.out = self.tmp / "runtime"
        release = self.tmp / "release.zip"
        fake_release(release)
        (self.tmp / "eboot.bin").write_bytes(b"fork-eboot")
        (self.tmp / "pw_child.elf").write_bytes(FAKE_LOADER)   # child_processes (C39) ships it
        gbe_dir = fake_gbe(self.tmp / "gbe", self.gbe["tag"])
        old_pw = json.loads(json.dumps(self.pw))
        old_pw["fork"]["runtime_version"] = "0.2.0-ps5steam.1"
        rb.build_package(release_zip=release, eboot=self.tmp / "eboot.bin", gbe_dir=gbe_dir,
                         out_dir=self.out / "package/0.2.0-ps5steam.1", pw=old_pw, gbe=self.gbe)
        module = self.tmp / "ntdll.prx"
        module.write_bytes(b"ntdll with 0603")
        rb.build_package(release_zip=release, eboot=self.tmp / "eboot.bin", gbe_dir=gbe_dir,
                         out_dir=self.out / "package" / self.pw["fork"]["runtime_version"], pw=self.pw, gbe=self.gbe,
                         wine_modules={"ntdll.prx": module})
        case = TemplatePrefix("test_export")
        case.setUp()
        self.addCleanup(case.doCleanups)
        case.finish()
        templates = self.out / "template-build"
        mt.export(argparse.Namespace(prefix=str(case.prefix), version="0.2.0-ps5steam.1", wine_commit="w" * 40,
                                     pw_commit="p" * 40, dxvk_version="9.9", out=str(templates)))
        rb.retag_template(templates / "ps5steam-template-0.2.0-ps5steam.1.zip", "0.2.0-ps5steam.1",
                          self.pw["fork"]["runtime_version"], templates, "why")
        patcher = mock.patch.object(rb, "OUT", self.out)
        patcher.start()
        self.addCleanup(patcher.stop)

    def run_cmd(self, mode: str) -> tuple[Path, dict]:
        target = self.tmp / f"upload-{mode}"
        self.assertEqual(rb.main(["upload-dir", "--since", "0.2.0-ps5steam.1", "--out", str(target),
                                  "--template", mode]), 0)
        return target, json.loads((target / "upload.json").read_text())

    def test_rename_plan(self):
        target, plan = self.run_cmd("rename")
        title = "/data/homebrew/PPSA99995/"
        patches = {title + f"ps5steam-source/upstream/{p['file']}" for p in self.pw["wine_ps5"]["upstream_patches"]}
        remotes = [f["remote"] for f in plan["upload"]]
        self.assertEqual(set(remotes), {
            title + f"{rb.WINE_UNIX_DIR}/ntdll.prx", title + "ps5steam-source/SOURCE.txt",
            title + rm.manifest_name(self.v),
            f"/data/ps5pcgamelauncher-runtime/runtime/template/{self.v}/template.json"} | patches)
        self.assertEqual([r.rsplit("/", 1)[1] for r in remotes[-2:]], [rm.manifest_name(self.v), "template.json"])
        self.assertEqual(plan["rename"], [{"from": "/data/ps5pcgamelauncher-runtime/runtime/template/0.2.0-ps5steam.1",
                                           "to": f"/data/ps5pcgamelauncher-runtime/runtime/template/{self.v}"}])
        # From a ps5steam package to a ps5pcgl one (docs/REBRAND.md) the gbe files stay (ps5steam/ and ps5pcgl/ roots are the
        # same console folder) and only the old manifest goes.
        old_manifest = [] if rm.manifest_name(self.v) == "ps5steam-runtime.json" else [title + "ps5steam-runtime.json"]
        self.assertEqual(plan["remove"], old_manifest)
        module = target / ("data/homebrew/PPSA99995/" + rb.WINE_UNIX_DIR + "/ntdll.prx")
        self.assertEqual(module.read_bytes(), b"ntdll with 0603")
        self.assertTrue(module.stat().st_mode & 0o111)
        self.assertFalse(list((target / "data/ps5pcgamelauncher-runtime/runtime").glob("gbe/*/*")))
        text = (target / "UPLOAD.txt").read_text()
        self.assertIn("0.2.0-ps5steam.1", text)
        self.assertLess(text.index("ntdll.prx"), text.index(rm.manifest_name(self.v)))

    def test_console_not_migrated_yet_gets_the_old_runtime_folder(self):
        """Item 67: before the app's first start after the update only /data/ps5steam-runtime exists."""
        target = self.tmp / "upload-old"
        self.assertEqual(rb.main(["upload-dir", "--since", "0.2.0-ps5steam.1", "--out", str(target),
                                  "--console-runtime", "ps5steam-runtime"]), 0)
        plan = json.loads((target / "upload.json").read_text())
        self.assertIn(f"/data/ps5steam-runtime/runtime/template/{self.v}/template.json",
                      [f["remote"] for f in plan["upload"]])
        self.assertTrue(plan["rename"][0]["from"].startswith("/data/ps5steam-runtime/"))

    def test_full_template(self):
        target, plan = self.run_cmd("full")
        self.assertEqual(plan["rename"], [])
        base = target / f"data/ps5pcgamelauncher-runtime/runtime/template/{self.v}"
        doc = json.loads((base / "template.json").read_text())
        self.assertEqual(doc["version"], self.v)
        for entry in doc["files"]:
            self.assertEqual(rm.sha256_file(base / entry["path"]), entry["sha256"])


@unittest.skipUnless(shutil.which("git") and Path("/usr/bin/clang").exists(), "git and /usr/bin/clang needed")
class ForkPatches(unittest.TestCase):
    """The fork patches apply to the pinned v0.2.0 parser sources and change
    exactly what the capabilities promise."""

    def build(self, patched: bool) -> dict:
        tmp = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, tmp)
        parsers = ROOT / "third_party/prospero-win-parsers"
        shutil.copytree(parsers / "src", tmp / "src")
        shutil.copytree(parsers / "include", tmp / "include")
        if patched:
            for patch in sorted((ROOT / "third_party/prospero-win/patches").glob("*.patch")):
                subprocess.run(["git", "apply", "--include=src/pw_wine_launch.*", "--include=src/pw_game_profile.*",
                                "--include=src/pw_profile_catalog.*", "--include=src/pw_overlay_text.h", "--include=src/pw_stall_text.h", "--include=src/pw_url_text.h",
                                "--include=src/pw_wine_d3d_config.h", str(patch)], cwd=tmp, check=True,
                               capture_output=True)
        binary = tmp / "fork_parsers"
        subprocess.run(["/usr/bin/clang", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", *(["-DPS5PCGL_FORK"] if patched else []),
                        "-I", str(tmp / "src"), "-I", str(tmp / "include"), str(FIXTURES / "fork_parsers.c"),
                        *map(str, sorted((tmp / "src").glob("*.c"))), "-o", str(binary)], check=True)
        run = subprocess.run([str(binary)], capture_output=True, text=True, timeout=60,
                             env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0"))
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        return json.loads(run.stdout)

    def test_parsers_before_and_after(self):
        before, after = self.build(False), self.build(True)
        self.assertEqual(before, {"ok": 1, "stick_profile": 0, "list128": 0, "list129": 0, "max": 32})
        self.assertEqual(after, {"ok": 1, "stick_profile": 1, "list128": 1, "list129": 0, "max": 128})


class ConsoleParserContract(unittest.TestCase):
    """WP-F's console code (src/runtime_prospero.c) reads what we write:
    the package manifest, a full file check of the unpacked package, and a
    prefix copied from an exported template. Skipped while that module does
    not compile (it is developed in parallel)."""

    @classmethod
    def setUpClass(cls):
        cls.tmp = Path(tempfile.mkdtemp())
        sources = [ROOT / "tests/runtime_prospero_harness.c", ROOT / "src/runtime_prospero.c",
                   ROOT / "src/app_paths.c", ROOT / "src/memory_budget.c"]
        cls.harness = cls.tmp / "harness"
        if not all(s.is_file() for s in sources):
            raise unittest.SkipTest("WP-F runtime_prospero sources are not in the tree")
        result = subprocess.run(["/usr/bin/clang", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                                 "-fsanitize=address,undefined", "-DAPP_PATHS_TEST", "-DRUNTIME_PROSPERO_TEST",
                                 "-I", str(ROOT / "src"), *map(str, sources), "-o", str(cls.harness)],
                                capture_output=True, text=True)
        if result.returncode:
            raise unittest.SkipTest("WP-F harness does not compile: " + result.stderr[-300:])

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def run_harness(self, *args) -> dict:
        run = subprocess.run([str(self.harness), *map(str, args)], capture_output=True, text=True, timeout=120,
                             env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0"))
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        return json.loads(run.stdout.strip().splitlines()[-1])

    def test_package_manifest_and_full_check(self):
        work = Path(tempfile.mkdtemp(dir=self.tmp))
        pw, gbe = rb.locks()
        fake_release(work / "release.zip")
        (work / "eboot.bin").write_bytes(b"fork-eboot")
        (work / "pw_child.elf").write_bytes(FAKE_LOADER)   # child_processes (C39) ships it
        package = rb.build_package(release_zip=work / "release.zip", eboot=work / "eboot.bin",
                                   gbe_dir=fake_gbe(work / "gbe", gbe["tag"]), out_dir=work / "pkg", pw=pw, gbe=gbe)
        parsed = self.run_harness("manifest", work / "pkg" / package["runtime_manifest"])
        # return, exit, stick_keys, dualsense (RUNTIME_CAP_DUALSENSE 1 << 3), library128; wine_debug (1 << 9) implied by the
        # version 0.2.0-*: [debug] winedebug is the title's own key since v0.2.0; since 0.2.0-ps5steam.4 vkd3d (1 << 6),
        # deadzone (1 << 8), media (1 << 10), dotnet (1 << 11); since .5 ds_extras (1 << 12), ds_summary (1 << 13),
        # input_switch (1 << 14), since .6 mouse_wheel (1 << 15), unmasked: the app writes their keys only when it reads them from the manifest
        self.assertEqual((parsed["rc"], parsed["version"], parsed["caps"]),
                         (0, package["version"], caps_of(package["capabilities"])))
        with zipfile.ZipFile(work / "pkg" / package["zip"]) as z:
            z.extractall(work / "data")
        title = work / "data/homebrew/PPSA99995"
        for info in zipfile.ZipFile(work / "pkg" / package["zip"]).infolist():
            (work / "data" / info.filename).chmod((info.external_attr >> 16) & 0o777)
        check = self.run_harness("check", title, 1)
        self.assertEqual((check["rc"], check["bad"], check["managed_end"]), (0, 0, 0))
        (title / "eboot.bin").write_bytes(b"fork-eboot-changed")
        self.assertNotEqual(self.run_harness("check", title, 1)["rc"], 0)

    def test_rebuilt_wine_package_and_retagged_template(self):
        work = Path(tempfile.mkdtemp(dir=self.tmp))
        pw, gbe = rb.locks()
        fake_release(work / "release.zip")
        (work / "eboot.bin").write_bytes(b"fork-eboot")
        (work / "pw_child.elf").write_bytes(FAKE_LOADER)   # child_processes (C39) ships it
        (work / "ntdll.prx").write_bytes(b"ntdll with 0603")
        package = rb.build_package(release_zip=work / "release.zip", eboot=work / "eboot.bin",
                                   gbe_dir=fake_gbe(work / "gbe", gbe["tag"]), out_dir=work / "pkg", pw=pw, gbe=gbe,
                                   wine_modules={"ntdll.prx": work / "ntdll.prx"})
        parsed = self.run_harness("manifest", work / "pkg" / package["runtime_manifest"])
        self.assertEqual((parsed["rc"], parsed["version"], parsed["caps"]),
                         (0, pw["fork"]["runtime_version"], caps_of(package["capabilities"])))
        with zipfile.ZipFile(work / "pkg" / package["zip"]) as z:
            z.extractall(work / "data")
            for info in z.infolist():
                (work / "data" / info.filename).chmod((info.external_attr >> 16) & 0o777)
        check = self.run_harness("check", work / "data/homebrew/PPSA99995", 1)
        self.assertEqual((check["rc"], check["bad"]), (0, 0))
        case = TemplatePrefix("test_export")
        case.setUp()
        try:
            case.finish()
            out = case.tmp / "out"
            mt.export(argparse.Namespace(prefix=str(case.prefix), version="0.2.0-ps5steam.1", wine_commit="w" * 40,
                                         pw_commit="p" * 40, dxvk_version="9.9", out=str(out)))
            rb.retag_template(out / "ps5steam-template-0.2.0-ps5steam.1.zip", "0.2.0-ps5steam.1",
                              package["template_version"], out, "why")
            with zipfile.ZipFile(out / rm.template_zip_name(package['template_version'])) as z:
                z.extractall(case.tmp / "data")
            template = case.tmp / "data" / rb.template_base(package["template_version"])
            target = case.tmp / "game-prefix"
            self.assertNotEqual(self.run_harness("prefix", template, target, "0.2.0-ps5steam.1")["rc"], 0)
            result = self.run_harness("prefix", template, target, package["template_version"])
            self.assertEqual((result["rc"], result["managed_end"]), (0, 0), result)
            self.assertEqual(self.run_harness("stamp", target)["version"], pw["fork"]["runtime_version"])
        finally:
            case.doCleanups()

    def test_path_rules_match_the_console(self):
        """rm.path_problem refuses exactly what runtime_manifest_parse
        refuses (one bad entry fails the whole manifest on the console)."""
        work = Path(tempfile.mkdtemp(dir=self.tmp))
        paths = ["eboot.bin", "drive_c/Program Files (x86)/a.dll", "a@b,c#!$%&'()[]{}~^`=;", "a.", "a b/c",
                 "a" * 512, "a" * 513, "", "/abs", "dir/", "a//b", "./a", "a/./b", "a/../b", "..", " a", "a/ b",
                 "a /b", "zażółć", "a\\b", "a\tb", "a\x7fb", "dosdevices/c:", "a*b", "a?b", 'a"b', "a<b", "a>b",
                 "a|b", "~/x", "-x", "a/.b"]
        for path in paths:
            doc = {"format": rm.FORMAT, "version": "1.0", "files": [{"path": path, "sha256": SHA_A, "exec": False}]}
            manifest = work / "m.json"
            manifest.write_text(json.dumps(doc, ensure_ascii=False), encoding="utf-8")
            console_ok = self.run_harness("manifest", manifest)["rc"] == 0
            self.assertEqual(rm.path_problem(path) is None, console_ok, repr(path))

    def test_template_copies_into_a_prefix(self):
        case = TemplatePrefix("test_export")
        case.setUp()
        try:
            case.finish()
            out = case.tmp / "out"
            mt.export(argparse.Namespace(prefix=str(case.prefix), version="0.2.0-ps5steam.1", wine_commit="w" * 40,
                                         pw_commit="p" * 40, dxvk_version="9.9", out=str(out)))
            target = case.tmp / "game-prefix"
            result = self.run_harness("prefix", case.prefix, target, "0.2.0-ps5steam.1")
            self.assertEqual((result["rc"], result["managed_end"]), (0, 0), result)
            self.assertEqual((target / "dosdevices/.pw-symlinks").read_text(), "c:\t../drive_c\nz:\t/\n")
            self.assertTrue((target / "drive_c/windows/temp").is_dir())
            self.assertEqual((target / "drive_c/Program Files (x86)/Internet Explorer.exe").read_bytes(), b"MZie")
            self.assertEqual(self.run_harness("stamp", target)["version"], "0.2.0-ps5steam.1")
            again = self.run_harness("prefix", case.prefix, target, "0.2.0-ps5steam.1")
            self.assertEqual(again["already"], 1)
        finally:
            case.doCleanups()


class Runtime04(unittest.TestCase):
    """0.2.0-ps5steam.4: the fork's 0006-0008 (PC5 video), 0010-0013 (pad: #695,
    dead zones, rumble), 0014 (dnsapi, PC5 0021's 0919), the components the
    package and the template carry (Wine Mono, VKD3D-Proton, winemono-support's
    .NET) and the registry fragments (prefix-media.reg, prefix-dotnet.reg)."""

    def setUp(self):
        self.pw, self.gbe = rb.locks()
        self.tmp = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.tmp)
        self.by_file = {p["file"]: p for p in self.pw["fork"]["patches"]}

    def test_series_order_and_provenance(self):
        files = [p["file"] for p in self.pw["fork"]["patches"]]
        self.assertEqual(files, sorted(p.name for p in rb.PATCH_DIR.glob("*.patch")))   # git am order = lock order
        # The series of .22 (0009 never used); a later release appends, numbered on (runtime_build.py bump).
        numbers = [f[:4] for f in files]
        self.assertEqual(numbers[:72], ["0001", "0002", "0003", "0004", "0005", "0006", "0007", "0008",
                                                 "0010", "0011", "0012", "0013", "0014", "0015", "0016", "0017",
                                                 "0018", "0019", "0020", "0021", "0022", "0023", "0024",
                                                 "0025", "0026", "0027", "0028", "0029", "0030",
                                                 "0031", "0032", "0033", "0034", "0035", "0036", "0037", "0038", "0039", "0040", "0041", "0042", "0043", "0044", "0045", "0046", "0047", "0048", "0049", "0050", "0051", "0052", "0053", "0054", "0055", "0056", "0057", "0058", "0059",
                                                 "0060", "0061", "0062", "0063", "0064", "0065", "0066", "0067", "0068",
                                                 "0069", "0070", "0071", "0072", "0073"])
        self.assertEqual([int(n) for n in numbers[72:]], list(range(74, 74 + len(numbers) - 72)))
        # 0015-0020: .5 (test_runtime05_pad); 0021-0024: .6 (test_runtime06)
        pc5 = "cca889738e922229d73cd314888c9ce88faef801"
        for number, author, pc5_file, digest in (
                ("0006", "bornaradusin", "0009", "8fc0cdbfa8a44e432fda2691af7b8852a1a132d3d43c7f85a502d3c6ab8be2c5"),
                ("0007", "bornaradusin", "0011", "86dbed4611582e11effb985a19a5f5df41f0ebdfdff4cd721ea40d7281678039"),
                ("0008", "SuperLeiyan", "0037", "b3a975bf2cdc5a1e3cc6478ba6d07949bb54b5018c9c0196cfd17d145590cd13")):
            (name,) = [f for f in files if f.startswith(number)]
            text = (rb.PATCH_DIR / name).read_text()
            self.assertRegex(text.splitlines()[1], rf"^From: {author} <")                # the author stays PC5's
            self.assertIn(f"Origin: bornaradusin/PC5 {pc5} patches/prospero-win/{pc5_file}-", text)
            self.assertIn(digest, text)
            self.assertIn(digest, self.by_file[name]["origin"])
            self.assertEqual(self.by_file[name]["capabilities"], ["media"])
        pad = (rb.PATCH_DIR / files[8]).read_text()
        self.assertIn("From: Jonathan Litten <", pad)
        self.assertIn("14f106e043098c542e0b14707c8483c7fc1c4869", pad)                    # cherry-pick -x of #695
        self.assertIn("scePadSetVibrationMode", pad)
        for name in files[9:11]:
            self.assertEqual(self.by_file[name]["capabilities"], ["deadzone"])
        dns = (rb.PATCH_DIR / files[12]).read_text()
        self.assertIn("From: sysophelper <sysophelper@gmail.com>", dns)
        self.assertIn("+++ b/wine/patches/0919-dnsapi-report-unavailable-unix-backend.patch", dns)
        self.assertIn('+PE_MODULES="$PE_MODULES dnsapi"', dns)
        # The embedded Wine patch is PC5's byte for byte.
        body = dns.split("+++ b/wine/patches/0919-dnsapi-report-unavailable-unix-backend.patch\n", 1)[1]
        body = body.split("\ndiff --git ", 1)[0]
        lines = [line[1:] for line in body.splitlines() if line.startswith("+")]
        self.assertEqual(sha(("\n".join(lines) + "\n").encode()),
                         "87cad6d86c1f3c98dccee27e226249dbc4ae4218a153f49e2baaa588e054124b")
        vk = self.pw["components"]["vkd3d_proton"]["patch"]
        self.assertEqual(sha((rb.PATCH_DIR / vk["file"]).read_bytes()), vk["sha256"])
        self.assertIn("cca889738e922229d73cd314888c9ce88faef801", vk["origin"])
        # 3.0.1-ps5steam.2: every patch pinned with its own origin (0002: PC5 0002 + MihawkOS 0003).
        vks = self.pw["components"]["vkd3d_proton"]["patches"]
        self.assertEqual(vks[0]["file"], vk["file"])
        self.assertEqual(len({e["origin"] for e in vks}), len(vks))
        self.assertEqual(sorted(e["file"] for e in vks), sorted(f"vkd3d-proton/{p.name}" for p in (rb.PATCH_DIR / "vkd3d-proton").glob("*.patch")))
        for entry in vks:
            self.assertEqual(sha((rb.PATCH_DIR / entry["file"]).read_bytes()), entry["sha256"])
        self.assertIn("fb458e5ea41f767520126b1a32eab617a222f4c4", vks[1]["origin"])
        dx = self.pw["components"]["dxvk"]
        self.assertEqual(sorted(e["file"] for e in dx["patches"]), sorted(f"dxvk/{p.name}" for p in (rb.PATCH_DIR / "dxvk").glob("*.patch")))
        self.assertTrue(all(e.get("origin") for e in dx["patches"]))

    def test_capabilities(self):
        fork = self.pw["fork"]["capabilities"]
        patches = {c for p in self.pw["fork"]["patches"] for c in p["capabilities"]}
        comps = {c for s in self.pw["components"].values() for c in s.get("capabilities", [])}
        self.assertEqual(sorted(fork), sorted(patches | comps))
        self.assertEqual(comps, {"vkd3d", "dotnet", "dxvk3"})                  # .23: dxvk3 (components.dxvk3, C37)
        self.assertTrue({"deadzone", "media", "dotnet", "vkd3d"} <= set(rm.CAPABILITIES))
        self.assertTrue(set(self.pw["components"]["media"]["template"]) <= set(self.pw["wine_ps5"]["added"]))
        self.assertEqual(set(self.pw["components"]["vkd3d_proton"]["template"]),
                         {k.split("/")[0] for k in self.pw["components"]["vkd3d_proton"]["dlls"]})
        self.assertTrue(rb.WINEPS5_IMAGE.endswith(":2"))
        self.assertIn(" nasm ", (rb.DOCKER_DIR / "Dockerfile.wineps5").read_text())
        script = (rb.DOCKER_DIR / "build-wine-ps5.sh").read_text()
        for needle in ('ffmpeg_args=(--ffmpeg-source "$ffsrc")', "--enable-winegstreamer", "no $arch dnsapi.dll (0014)",
                       "winedmo/winegstreamer PRX report not clean", "FFmpeg is not configured LGPL-only"):
            self.assertIn(needle, script)

    def test_registry_fragments(self):
        # 0.2.0-ps5steam.23: prefix-media.reg 64 + 4 (quartz's Color Space Converter, Wine 1177); prefix-wgi.reg (Wine 1138).
        for name, sections, needle in (("prefix-media.reg", 68, b"winegstreamer.dll"),
                                       ("prefix-dotnet.reg", 53, b"[Software\\\\Microsoft\\\\NET Framework Setup\\\\NDP\\\\v4\\\\Full]"),
                                       ("prefix-wgi.reg", 4, b"Windows.Gaming.Input.ArcadeStick")):
            data = (rb.REGISTRY_DIR / name).read_bytes()
            kept = mt.registry_fragment(data)
            self.assertEqual(len(kept), sections, name)
            self.assertFalse(any(k.startswith(b"system\\\\") for k, _ in kept))
            self.assertIn(needle, data)
            (entry,) = [e for s in self.pw["components"].values() for e in s.get("files_in_repo", [])
                        if e["path"] == f"docker/runtime/{name}"]
            self.assertEqual((sha(data), entry["to"]), (entry["sha256"], name))
        self.assertEqual(self.pw["build"]["template"]["registries"], ["prefix-media.reg", "prefix-dotnet.reg",
                                                                  "prefix-vcredist.reg",   # .19 (M1)
                                                                  "prefix-wgi.reg",       # .23 (Wine 1138)
                                                                  "prefix-cjk.reg"])      # .39 (M1)
        self.assertIn(b"{1643E180-90F5-11CE-97D5-00AA0055595A}", (rb.REGISTRY_DIR / "prefix-media.reg").read_bytes())

    def test_merge_registry(self):
        hive = (b'WINE REGISTRY Version 2\n;; All keys relative to \\\\Machine\n\n#arch=win64\n\n'
                b'[Software\\\\A] 1\n#time=1\n"x"="old"\n\n[Software\\\\B] 2\n"y"="2"\n')
        fragment = (b'WINE REGISTRY Version 2\n;; comment\n\n[software\\\\a] 5\n"x"="new"\n\n'
                    b'[System\\\\ControlSet001\\\\Enum\\\\WINEBUS\\\\X] 3\n"d"="1"\n\n[Software\\\\C] 4\n@="c"\n')
        merged = mt.merge_registry(hive, fragment)
        self.assertNotIn(b'"x"="old"', merged)
        self.assertNotIn(b"WINEBUS", merged)                     # HKLM\\System is never taken from a fragment
        self.assertTrue(merged.startswith(b"WINE REGISTRY Version 2\n"))
        self.assertTrue(merged.endswith(b'[Software\\\\C] 4\n@="c"\n'))
        self.assertIn(b'[Software\\\\B] 2\n"y"="2"\n\n[software\\\\a] 5\n"x"="new"\n', merged)
        self.assertEqual(mt.merge_registry(merged, fragment), merged)        # a second merge changes nothing
        for bad in (b"", b"REGEDIT4\n[X]\n", b"\xff\xfe[\0X\0]\0", b"[a\0] 1\n", b"text\n[X] 1\n",
                    b"[System\\\\Only] 1\n"):
            with self.assertRaises(ValueError, msg=bad):
                mt.merge_registry(hive, bad)
        with self.assertRaises(ValueError):
            mt.merge_registry(b"not a hive", fragment)

    def test_cjk_overlay_preserves_registry_and_checks_downloads(self):
        prefix = self.tmp / "prefix"
        prefix.mkdir()
        hive = prefix / "system.reg"
        path = br"Software\\Microsoft\\Windows NT\\CurrentVersion"
        link_key = path + br"\\FontLink\\SystemLink"
        original = (b"WINE REGISTRY Version 2\n\n[" + link_key + br'''] 1
"Tahoma"=str(7):"old.ttf,Old\0"
"Other"=str(7):"other.ttf,Other\0"

[''' + path + br'''\\FontSubstitutes] 1
"MS Shell Dlg"="Tahoma"

[''' + path + br'''\\Fonts] 1
"Other (OpenType)"="other.otf"
''')
        fragment = rb.REGISTRY_DIR / "prefix-cjk.reg"
        hive.write_bytes(original)
        self.assertEqual(mt.apply_overlay(prefix, None, [fragment]), [])
        merged = hive.read_bytes()
        self.assertIn(br'"Tahoma"=str(7):"old.ttf,Old\0NotoSansCJKsc-Regular.otf,Noto Sans CJK SC\0"', merged)
        self.assertIn(br'"Other"=str(7):"other.ttf,Other\0"', merged)
        self.assertIn(b'"MS Shell Dlg"="Tahoma"', merged)
        self.assertIn(b'"Other (OpenType)"="other.otf"', merged)
        self.assertIn(b'"Noto Sans CJK SC (OpenType)"="NotoSansCJKsc-Regular.otf"', merged)
        for family in (b"MS Gothic", b"SimSun", b"Gulim", b"Meiryo", b"Microsoft YaHei"):
            self.assertIn(b'"' + family + b'"="Noto Sans CJK SC"', merged)
        self.assertIn(br'\\PS5Fallback] 0', merged)
        self.assertEqual(mt.merge_cjk_registry(merged, fragment.read_bytes()), merged)

        cjk = self.pw["components"]["cjk_fonts"]
        self.assertEqual(sha(fragment.read_bytes()), cjk["files_in_repo"][0]["sha256"])
        self.assertEqual(cjk["files_in_repo"][0]["to"], "prefix-cjk.reg")
        with mock.patch.object(rb, "DOWNLOADS", self.tmp):
            with self.assertRaises(rb.BuildError):
                rb.template_cjk_files(self.pw)
            for entry in (cjk["font"], cjk["license_file"]):
                (self.tmp / entry["file"]).write_bytes(b"fixture")
                entry["sha256"] = sha(b"fixture")
            self.assertEqual(rb.template_cjk_files(self.pw), {
                entry["template"]: self.tmp / entry["file"] for entry in (cjk["font"], cjk["license_file"])
            })
            (self.tmp / cjk["font"]["file"]).write_bytes(b"changed")
            with self.assertRaises(rb.BuildError):
                rb.template_cjk_files(self.pw)

    def test_apply_overlay(self):
        prefix, overlay = self.tmp / "prefix", self.tmp / "overlay"
        (prefix / "drive_c/windows/system32").mkdir(parents=True)
        (prefix / "drive_c/windows/system32/d3d12.dll").write_bytes(b"MZwine")
        (prefix / "system.reg").write_bytes(b"WINE REGISTRY Version 2\n\n[Software\\\\Old] 1\n")
        (overlay / "drive_c/windows/system32").mkdir(parents=True)
        (overlay / "drive_c/windows/system32/d3d12.dll").write_bytes(b"MZvkd3d")
        (overlay / "drive_c/windows/Microsoft.NET/Framework").mkdir(parents=True)
        (overlay / "drive_c/windows/Microsoft.NET/Framework/fusion.dll").write_bytes(b"MZf")
        reg = self.tmp / "frag.reg"
        reg.write_bytes(b"[Software\\\\New] 2\n@=\"n\"\n")
        written = mt.apply_overlay(prefix, overlay, [reg])
        self.assertEqual(written, ["drive_c/windows/Microsoft.NET/Framework/fusion.dll", "drive_c/windows/system32/d3d12.dll"])
        self.assertEqual((prefix / "drive_c/windows/system32/d3d12.dll").read_bytes(), b"MZvkd3d")
        self.assertIn(b"[Software\\\\New] 2", (prefix / "system.reg").read_bytes())
        (overlay / "outside.txt").write_bytes(b"x")
        with self.assertRaises(SystemExit):
            mt.apply_overlay(prefix, overlay, [])

    def mono_tar(self, path: Path, extra: list | None = None) -> None:
        with tarfile.open(path, "w:xz") as tar:
            def add(name, data=None, link=None):
                info = tarfile.TarInfo(name)
                if link is not None:
                    info.type, info.linkname = tarfile.SYMTYPE, link
                    tar.addfile(info)
                elif data is None:
                    info.type = tarfile.DIRTYPE
                    tar.addfile(info)
                else:
                    info.size = len(data)
                    tar.addfile(info, io.BytesIO(data))
            add("wine-mono-9.9")
            add("wine-mono-9.9/bin/libmono-2.0-x86_64.dll", b"MZmono")
            add("wine-mono-9.9/lib/mono/gac/X/1.0/X.dll", b"MZx")
            add("wine-mono-9.9/lib/mono/4.5-api/Ref.dll", b"MZref")
            add("wine-mono-9.9/lib/mono/4.5/X.dll", link="../gac/X/1.0/X.dll")
            for item in extra or []:
                add(*item)

    def test_mono_extract(self):
        archive = self.tmp / "mono.tar.xz"
        self.mono_tar(archive)
        files = {"bin/libmono-2.0-x86_64.dll": sha(b"MZmono"), "lib/mono/gac/X/1.0/X.dll": sha(b"MZx")}
        spec = {"version": "9.9", "files": 2, "tree_sha256": rb.tree_digest(files), "links_dropped": 1}
        target = self.tmp / "out/wine-mono-9.9"
        self.assertEqual(rb.mono_extract(archive, target, spec), files)
        self.assertFalse((target / "lib/mono/4.5-api").exists() or (target / "lib/mono/4.5").exists())
        with self.assertRaises(rb.BuildError):
            rb.mono_extract(archive, target, {**spec, "tree_sha256": SHA_A})
        self.assertEqual(rb.tree_files(target), files)                      # a refused extraction keeps the old tree
        with self.assertRaises(rb.BuildError):
            rb.mono_extract(archive, target, {**spec, "links_dropped": 0})
        bad = self.tmp / "bad.tar.xz"
        self.mono_tar(bad, [("other/escape.dll", b"MZ")])
        with self.assertRaises(rb.BuildError):
            rb.mono_extract(bad, target, spec)

    def test_package_adds_new_modules_and_components(self):
        release = self.tmp / "release.zip"
        fake_release(release)
        (self.tmp / "eboot.bin").write_bytes(b"fork-eboot")
        (self.tmp / "pw_child.elf").write_bytes(FAKE_LOADER)   # child_processes (C39) ships it
        gbe_dir = fake_gbe(self.tmp / "gbe", self.gbe["tag"])
        module, reg, dll = self.tmp / "winedmo.prx", self.tmp / "prefix-media.reg", self.tmp / "m.dll"
        module.write_bytes(b"winedmo")
        reg.write_bytes(b"[Software\\\\X] 1\n")
        dll.write_bytes(b"MZmono")
        extras = {"prefix-media.reg": reg, "win/wine/share/wine/mono/wine-mono-11.3.0/bin/m.dll": dll}
        package = rb.build_package(release_zip=release, eboot=self.tmp / "eboot.bin", gbe_dir=gbe_dir,
                                   out_dir=self.tmp / "pkg", pw=self.pw, gbe=self.gbe,
                                   wine_modules={"x86_64-unix/winedmo.prx": module}, extras=extras,
                                   source_notes=["FFmpeg 8.1.3 (note)"])
        manifest = json.loads((self.tmp / "pkg" / package["runtime_manifest"]).read_text())
        self.assertEqual(rm.check_document(manifest), [])
        by_path = {f["path"]: f for f in manifest["files"]}
        entry = by_path["win/wine/lib/wine/x86_64-unix/winedmo.prx"]
        self.assertEqual((entry["sha256"], entry["exec"]), (sha(b"winedmo"), True))
        self.assertEqual([w.get("added") for w in manifest["wine_modules"]], [True])
        self.assertEqual(by_path["prefix-media.reg"]["sha256"], sha(reg.read_bytes()))
        self.assertIn("win/wine/share/wine/mono/wine-mono-11.3.0/bin/m.dll", by_path)
        self.assertEqual(manifest["capabilities"], [c for c in rm.CAPABILITIES if c in self.pw["fork"]["capabilities"]])
        self.assertEqual(package["component_files"], 2)
        with zipfile.ZipFile(self.tmp / "pkg" / package["zip"]) as z:
            self.assertIn(b"FFmpeg 8.1.3 (note)", z.read("homebrew/PPSA99995/ps5steam-source/SOURCE.txt"))
        for bad in ({"lapy.elf": dll}, {"../x": dll}, *({name: dll} for name in rm.MANIFEST_NAMES)):
            with self.assertRaises(rb.BuildError, msg=bad):
                rb.build_package(release_zip=release, eboot=self.tmp / "eboot.bin", gbe_dir=gbe_dir,
                                 out_dir=self.tmp / "bad", pw=self.pw, gbe=self.gbe, extras=bad)
        with self.assertRaises(rb.BuildError):                         # components belong to the fork package
            rb.build_package(release_zip=release, eboot=None, gbe_dir=gbe_dir, out_dir=self.tmp / "bad2",
                             pw=self.pw, gbe=self.gbe, extras=extras)

    def test_overlay_template(self):
        case = TemplatePrefix("test_export")
        case.setUp()
        self.addCleanup(case.doCleanups)
        case.finish()
        out = case.tmp / "out"
        mt.export(argparse.Namespace(prefix=str(case.prefix), version="0.2.0-ps5steam.1", wine_commit="w" * 40,
                                     pw_commit="p" * 40, dxvk_version="9.9", out=str(out)))
        source = out / "ps5steam-template-0.2.0-ps5steam.1.zip"
        old = json.loads((out / "template.json").read_text())
        vk, net = self.tmp / "d3d12.dll", self.tmp / "fusion.dll"
        vk.write_bytes(b"MZvkd3d")
        net.write_bytes(b"MZfusion")
        overlay = {"drive_c/windows/system32/d3d12.dll": vk, "drive_c/windows/Microsoft.NET/Framework/fusion.dll": net,
                   "drive_c/windows/system32/kernel32.dll": vk}
        regs = [rb.REGISTRY_DIR / "prefix-media.reg", rb.REGISTRY_DIR / "prefix-dotnet.reg"]
        doc = rb.overlay_template(source, "0.2.0-ps5steam.1", "0.2.0-ps5steam.4", out, overlay, regs, {"why": "test"})
        name = "ps5steam-template-0.2.0-ps5steam.4.zip"
        first = rb.rm.sha256_file(out / name)
        self.assertEqual(rm.check_document(doc), [])
        self.assertEqual((doc["version"], doc["content_version"], doc["overlay"]["files"], doc["overlay"]["replaced"]),
                         ("0.2.0-ps5steam.4", "0.2.0-ps5steam.1", 3, ["drive_c/windows/system32/kernel32.dll"]))
        self.assertEqual(set(doc["overlay"]["registries"]), {"prefix-media.reg", "prefix-dotnet.reg"})
        by_path = {f["path"]: f for f in doc["files"]}
        self.assertEqual(set(by_path) - {f["path"] for f in old["files"]},
                         {"drive_c/windows/system32/d3d12.dll", "drive_c/windows/Microsoft.NET/Framework/fusion.dll"})
        with zipfile.ZipFile(out / name) as z:
            hive = z.read("ps5steam/runtime/template/0.2.0-ps5steam.4/system.reg")
            self.assertTrue(all(n.startswith("ps5steam/runtime/template/0.2.0-ps5steam.4/") for n in z.namelist()))
        self.assertIn(b"winegstreamer.dll", hive)
        self.assertIn(b"NDP\\\\v4\\\\Full", hive)
        self.assertIn(b'@="wowprospero.dll"', hive)                         # the rest of the hive stays
        self.assertNotIn(b"WINEBUS", hive)
        rb.overlay_template(source, "0.2.0-ps5steam.1", "0.2.0-ps5steam.4", out, overlay, regs, {"why": "test"})
        self.assertEqual(rb.rm.sha256_file(out / name), first)               # reproducible
        sums = (out / "SHA256SUMS").read_text()
        self.assertEqual(sums.count(name), 1)
        with self.assertRaises(rb.BuildError):
            rb.overlay_template(source, "0.2.0-ps5steam.1", "0.2.0-ps5steam.4", out,
                                {"drive_c/users/x.dll": vk}, regs, {})
        with self.assertRaises(rb.BuildError):                              # the current lock derives its template
            rb.template_retag_cmd(None)


@unittest.skipUnless(Path("/usr/bin/clang").exists(), "/usr/bin/clang needed")
class Runtime04Artifacts(unittest.TestCase):
    """The built 0.2.0-ps5steam.4 package and template (.toolchain/runtime, skipped when absent) as the console's
    code reads them: the manifest and a full file check of the package, a game prefix from the new template, and a
    prefix of the deployed .3 template refreshed to .4 with the registry fragments merged once."""

    @classmethod
    def setUpClass(cls):
        pw, _gbe = rb.locks()
        cls.version = pw["fork"]["runtime_version"]
        cls.package_dir = rb.OUT / "package" / cls.version
        cls.templates = rb.OUT / "template-build"
        # The refresh with the registry merges is checked from the last template without them (.3); since .5 also
        # a prefix of the deployed .4 template refreshed to the current one.
        cls.previous = "0.2.0-ps5steam.3"
        cls.deployed = pw["fork"]["previous_runtime_versions"][-1]
        needed = [cls.templates / rm.template_zip_name(cls.deployed), cls.package_dir / "package.json", cls.templates / rm.template_zip_name(cls.version),
                  cls.templates / rm.template_zip_name(cls.previous)]
        if not all(path.is_file() for path in needed):
            raise unittest.SkipTest("no built package/template of " + cls.version)
        ConsoleParserContract.setUpClass.__func__(cls)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    run_harness = ConsoleParserContract.run_harness

    def test_package_and_template_on_the_console_code(self):
        package = json.loads((self.package_dir / "package.json").read_text())
        parsed = self.run_harness("manifest", self.package_dir / rm.manifest_name(self.version))
        self.assertEqual((parsed["rc"], parsed["version"], parsed["caps"]),
                         (0, self.version, caps_of(package["capabilities"])))
        data = self.tmp / "data"
        with zipfile.ZipFile(self.package_dir / package["zip"]) as z:
            z.extractall(data)
            for info in z.infolist():
                (data / info.filename).chmod((info.external_attr >> 16) & 0o777)
        title = data / "homebrew/PPSA99995"
        check = self.run_harness("check", title, 1)
        self.assertEqual((check["rc"], check["bad"], check["managed_end"]), (0, 0, 0))
        for name in ("prefix-media.reg", "prefix-dotnet.reg", "win/wine/lib/wine/x86_64-unix/winedmo.prx",
                     "win/wine/lib/wine/x86_64-unix/winegstreamer.prx", "win/wine/share/wine/licenses/ffmpeg/COPYING.LGPLv2.1",
                     "win/wine/share/wine/mono/wine-mono-11.3.0/bin/libmono-2.0-x86_64.dll"):
            self.assertTrue((title / name).is_file(), name)
        for version in (self.previous, self.version):
            with zipfile.ZipFile(self.templates / rm.template_zip_name(version)) as z:
                z.extractall(data / version)
        new_template = data / self.version / rb.template_base(self.version)
        old_template = data / self.previous / rb.template_base(self.previous)
        fresh, old = self.tmp / "fresh", self.tmp / "old"
        result = self.run_harness("prefix", new_template, fresh, self.version)
        self.assertEqual((result["rc"], result["managed_end"]), (0, 0), result)
        self.assertEqual(self.run_harness("prefix", old_template, old, self.previous)["rc"], 0)
        old_hive = (old / "system.reg").read_bytes()
        self.assertNotIn(b"winegstreamer.dll", old_hive)
        result = self.run_harness("prefix", new_template, old, self.version)            # the update: a refresh
        self.assertEqual(result["rc"], 0, result)
        self.assertEqual(self.run_harness("stamp", old)["version"], self.version)
        for rel in ("drive_c/windows/system32/winegstreamer.dll", "drive_c/windows/syswow64/winegstreamer.dll",
                    "drive_c/windows/Microsoft.NET/Framework64/v4.0.30319/mscorlib.dll"):
            self.assertTrue((old / rel).is_file(), rel)
        self.assertEqual((old / "drive_c/windows/system32/d3d12.dll").read_bytes(),
                         (new_template / "drive_c/windows/system32/d3d12.dll").read_bytes())    # VKD3D-Proton
        self.assertEqual((old / "system.reg").read_bytes(), old_hive)          # the refresh keeps the game's registry
        # 0.2.0-ps5steam.19: the template also has prefix-vcredist.reg (Visual C++ 2010-2013) merged; an updated prefix
        # gets those keys only through the same fragment, which the package ships next to the other two.
        fragments = [("media", "prefix-media.reg"), ("dotnet", "prefix-dotnet.reg")]
        fragments += [("vcredist", "prefix-vcredist.reg")] if (title / "prefix-vcredist.reg").is_file() else []
        # 0.2.0-ps5steam.23 (PEERS B32, Wine 1138): prefix-wgi.reg, which the app merges whenever the runtime folder has it
        # (src/game_launch.c prefix_registries, stamp "wgi"; no capability bit).
        fragments += [("wgi", "prefix-wgi.reg")] if (title / "prefix-wgi.reg").is_file() else []
        # Since .39 the launcher also merges font links after refreshing an old prefix.
        def merge_cjk(prefix):
            fragment = title / "prefix-cjk.reg"
            if fragment.is_file():
                self.assertTrue((prefix / "drive_c/windows/Fonts/NotoSansCJKsc-Regular.otf").is_file())
                self.assertEqual(self.run_harness("cjk-registry", prefix, fragment)["rc"], 0)
                self.assertEqual(self.run_harness("cjk-registry", prefix, fragment)["rc"], 1)

        for prefix in (old, fresh):
            for stamp, name in fragments:
                self.assertEqual(self.run_harness("registry", prefix, title / name, stamp)["rc"], 0)
                self.assertEqual(self.run_harness("registry", prefix, title / name, stamp)["rc"], 1)   # once
            merge_cjk(prefix)
        merged = (old / "system.reg").read_bytes()
        self.assertEqual(merged.count(b"winegstreamer.dll"), 30)
        self.assertIn(b"[Software\\\\Microsoft\\\\NET Framework Setup\\\\NDP\\\\v4\\\\Full]", merged)
        self.assertNotIn(b"WINEBUS\\\\VID_845E", merged[len(old_hive):])
        # A prefix of the new template already has every key: the app's merge leaves the same sections.
        def keys(data: bytes) -> list[bytes]:
            return sorted(line.split(b"]")[0].lower() for line in data.splitlines() if line.startswith(b"["))
        self.assertEqual(keys((fresh / "system.reg").read_bytes()),
                         keys((new_template / "system.reg").read_bytes()))
        # The updated .3 prefix ends with the keys of a fresh .4 one.
        self.assertEqual(keys(merged), keys((fresh / "system.reg").read_bytes()))
        if self.deployed != self.previous:
            with zipfile.ZipFile(self.templates / rm.template_zip_name(self.deployed)) as z:
                z.extractall(data / self.deployed)
            deployed, template = self.tmp / "deployed", data / self.deployed / rb.template_base(self.deployed)
            self.assertEqual(self.run_harness("prefix", template, deployed, self.deployed)["rc"], 0)
            hive = (deployed / "system.reg").read_bytes()
            self.assertEqual(self.run_harness("prefix", new_template, deployed, self.version)["rc"], 0)
            self.assertEqual(self.run_harness("stamp", deployed)["version"], self.version)
            self.assertEqual((deployed / "system.reg").read_bytes(), hive)
            # .19: the refresh keeps the game's registry, so the Visual C++ 2010-2013 keys of the new template reach an
            # existing prefix only through prefix-vcredist.reg (not merged into existing prefixes yet: BACKLOG).
            # .23: prefix-media.reg gained the Color Space Converter (4 sections) and prefix-wgi.reg is new; the app's
            # stamp is the fragment's SHA-256, so a changed fragment merges again into a prefix of an older template.
            for stamp, name in fragments:
                self.assertEqual(self.run_harness("registry", deployed, title / name, stamp)["rc"], 0)
            merge_cjk(deployed)
            self.assertEqual(keys((deployed / "system.reg").read_bytes()), keys((fresh / "system.reg").read_bytes()))


class Components23(unittest.TestCase):
    """0.2.0-ps5steam.23 (docs/NIGHT_PLAN_2026-11-16_BC.md, part components): RADV 0013-0015 built with -j3
    (radv --jobs), Zink with our patches/zink as one commit on the pin and reproducible DLLs (no PE link stamp), and
    DXVK 3.1.1 (components.dxvk3) beside the title for the games whose profile asks for it, the template keeping 2.6.2."""

    def setUp(self):
        self.pw, self.gbe = rb.locks()
        self.tmp = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.tmp)

    def fake_run(self, text: str, calls: list, make=None):
        def run(cmd, stdout=None, stderr=None, **_):
            calls.append(cmd)
            stdout.write(text)
            stdout.flush()
            if make:
                make()
            return mock.Mock(returncode=0)
        return run

    def test_radv_lock_and_jobs(self):
        radv = self.pw["wine_ps5"]["radv"]
        files = [e["file"] for e in radv["patches"]]
        self.assertEqual(files, sorted(f"radv/{p.name}" for p in (rb.PATCH_DIR / "radv").glob("*.patch")))
        for entry in radv["patches"]:
            self.assertEqual(sha((rb.PATCH_DIR / entry["file"]).read_bytes()), entry["sha256"])
        self.assertGreaterEqual(len(files), 15)
        calls = []
        text = (f"revision: {radv['ps5_mesa']['patched_revision']}\narchive sha256: {radv['archive_sha256']}\n")
        with mock.patch.object(rb, "ROOT", self.tmp), mock.patch.object(rb.subprocess, "run", self.fake_run(text, calls)), \
                mock.patch("sys.stdout", io.StringIO()):
            self.assertEqual(rb.radv_cmd(argparse.Namespace(jobs=3)), 0)
        self.assertIn("JOBS=3", calls[0])
        self.assertEqual(calls[0][calls[0].index("JOBS=3") - 1], "-e")
        usage = subprocess.run([sys.executable, str(ROOT / "scripts/runtime_build.py"), "radv", "--help"], capture_output=True, text=True)
        self.assertIn("--jobs", usage.stdout)
        # The night's -j3 reaches build-radv-title.sh (NINJA_JOBS=${JOBS:-6}).
        self.assertIn("NINJA_JOBS=${JOBS:-6}", (ROOT / "docker/radv-title/build-radv-title.sh").read_text())

    def test_videoout_takeover_host(self):
        """RADV 0003/0005/0007/0014/0015 takeover rules with both ways back (tests/test_videoout_takeover.c), against
        wsi_common_videoout_takeover.h built from the patches alone (PS5_Mesa is not in the repo; 0005 creates it)."""
        tree = self.tmp / "mesa"
        subprocess.run(["git", "init", "-q", str(tree)], check=True)
        header = "src/vulkan/wsi/wsi_common_videoout_takeover.h"
        used = []
        for patch in sorted((rb.PATCH_DIR / "radv").glob("*.patch")):
            if f"+++ b/{header}" in patch.read_text():
                subprocess.run(["git", "-C", str(tree), "apply", f"--include={header}", str(patch)], check=True)
                used.append(patch.name[:4])
        self.assertEqual(used[0], "0005")                                       # 0005 creates the header
        self.assertTrue({"0007", "0014", "0015"} <= set(used))
        exe = self.tmp / "takeover"
        subprocess.run(["/usr/bin/clang", "-std=c11", "-Wall", "-Wextra", "-Wpedantic", "-Werror", "-fsanitize=address,undefined",
                        "-fno-sanitize-recover=undefined", "-I", str(tree / "src/vulkan/wsi"), str(ROOT / "tests/test_videoout_takeover.c"),
                        "-o", str(exe)], check=True)
        run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
        self.assertEqual((run.returncode, run.stdout.strip()), (0, "test_videoout_takeover: ok"), run.stderr)

    def test_zink_patch_problems(self):
        patches = self.tmp / "patches"
        (patches / "zink").mkdir(parents=True)
        one, two = patches / "zink/0001-a.patch", patches / "zink/0002-b.patch"
        one.write_bytes(b"a")
        listed = {"patches": [{"file": "zink/0001-a.patch", "sha256": sha(b"a")}], "patched_revision": "r" * 40}
        with mock.patch.object(rb, "PATCH_DIR", patches), mock.patch.object(rb, "ZINK_PATCH_DIR", patches / "zink"):
            self.assertEqual(rb.zink_patch_problems(listed), [])
            self.assertEqual(rb.zink_patch_problems({}), ["components.zink: zink/0001-a.patch is not in the lock"])
            self.assertIn("components.zink: patched_revision goes with patches (the pin with patches/zink as one commit)",
                          rb.zink_patch_problems({"patches": listed["patches"]}))
            one.write_bytes(b"changed")
            self.assertEqual(rb.zink_patch_problems(listed),
                             ["components.zink: zink/0001-a.patch changed (update UPSTREAM.json after review)"])
            one.write_bytes(b"a")
            two.write_bytes(b"b")
            both = {"patches": [*listed["patches"], {"file": "zink/0002-b.patch", "sha256": sha(b"b")}], "patched_revision": "r" * 40}
            self.assertEqual(rb.zink_patch_problems(both), [])
            self.assertIn("components.zink: patches are not listed in the order they apply",
                          rb.zink_patch_problems({**both, "patches": both["patches"][::-1]}))
            one.unlink()
            two.unlink()
            self.assertEqual(rb.zink_patch_problems(listed), ["components.zink: zink/0001-a.patch is missing"])
        # The lock and patches/zink agree (verify_tree runs the same check).
        self.assertEqual(rb.zink_patch_problems(self.pw["components"]["zink"]), [])

    def test_zink_lock(self):
        zink = self.pw["components"]["zink"]
        self.assertEqual(zink["commit"], "4778ff0a643eb7eb45d43c412d4d3d776444060c")
        if zink.get("patches"):
            self.assertRegex(zink["patched_revision"], r"^[0-9a-f]{40}$")
            self.assertEqual([e["file"] for e in zink["patches"]], [f"zink/{p.name}" for p in sorted(rb.ZINK_PATCH_DIR.glob("*.patch"))])
            self.assertEqual(sorted(e["to"] for e in zink["files_in_repo"]),
                             sorted(f"ps5steam-source/{e['file']}" for e in zink["patches"]))
            self.assertTrue(all(e.get("origin") for e in zink["patches"]))
        self.assertEqual(sorted(zink["dlls"]), ["i386-windows/libgallium_wgl.dll", "i386-windows/opengl32.dll",
                                                "x86_64-windows/libgallium_wgl.dll", "x86_64-windows/opengl32.dll"])
        self.assertEqual(zink["capabilities"], [])

    def test_zink_cmd_mounts_patches_and_checks_revision(self):
        pw = json.loads(json.dumps(self.pw))
        zink = pw["components"]["zink"]
        zink["dlls"] = {rel: "" for rel in zink["dlls"]}
        if not zink.get("patches"):
            self.skipTest("the lock has no patches/zink")
        out = self.tmp / "components"

        def make():
            for rel in zink["dlls"]:
                (out / "zink-build/artifacts" / rel).parent.mkdir(parents=True, exist_ok=True)
                (out / "zink-build/artifacts" / rel).write_bytes(b"dll")
        for line, ok in ((f"Zink: PS5_Mesa {zink['commit']} with {len(zink['patches'])} patches is {zink['patched_revision']}", True),
                         (f"Zink: PS5_Mesa {zink['commit']} with 0 patches is {zink['commit']}", False)):
            calls = []
            (self.tmp / ".local").mkdir(exist_ok=True)
            with mock.patch.object(rb, "ROOT", self.tmp), mock.patch.object(rb, "COMPONENTS", out), \
                    mock.patch.object(rb, "locks", return_value=(pw, self.gbe)), \
                    mock.patch.object(rb.subprocess, "run", self.fake_run(f"..\n{line}\n", calls, make)), \
                    mock.patch("sys.stdout", io.StringIO()):
                if ok:
                    self.assertEqual(rb.zink_cmd(argparse.Namespace(jobs=3)), 0)
                else:
                    with self.assertRaisesRegex(rb.BuildError, "Zink is not the pinned"):
                        rb.zink_cmd(argparse.Namespace(jobs=3))
            self.assertIn(f"{rb.ZINK_PATCH_DIR}:/patches:ro", calls[0])
            self.assertIn("JOBS=3", calls[0])

    def test_zink_reproducible_dlls(self):
        script = (ROOT / "docker/zink/build-zink.sh").read_text()
        self.assertIn("c_link_args = ['-Wl,--no-insert-timestamp']", script)
        self.assertIn("cpp_link_args = ['-Wl,--no-insert-timestamp']", script)
        self.assertIn("grep -qx 'needs_exe_wrapper = true' tools/build_mesa_zink.sh", script)
        self.assertIn("GIT_INDEX_FILE=$index git -C mesa apply --cached", script)
        # The line the sed follows is in the fork's tool (pinned in components.zink.tools, not changed).
        tool = ROOT / "docker/zink/tools/build_mesa_zink.sh"
        self.assertIn("needs_exe_wrapper = true", tool.read_text().splitlines())
        self.assertEqual(rm.sha256_file(tool), self.pw["components"]["zink"]["tools"]["docker/zink/tools/build_mesa_zink.sh"])

    def test_dxvk3_component(self):
        comps = self.pw["components"]
        if "dxvk3" not in comps:
            self.skipTest("no components.dxvk3")
        d3 = comps["dxvk3"]
        self.assertEqual((d3["version"], d3["commit"], d3["license"], d3["to"], d3["capabilities"]),
                         ("3.1.1", "b1a1c99ab52b687cf950d62c88bc2fa316b41663", "Zlib", "dxvk3", ["dxvk3"]))
        self.assertNotIn("template", d3)                                       # never in the prefix template
        self.assertEqual(sorted(d3["dlls"]), sorted(f"{a}/{n}.dll" for a in ("x64", "x86")
                                                     for n in ("d3d8", "d3d9", "d3d10core", "d3d11", "dxgi")))
        self.assertTrue(all(len(v) == 64 for v in d3["dlls"].values()))
        names = sorted(p.name for p in (rb.PATCH_DIR / "dxvk3").glob("*.patch"))
        self.assertEqual([e["file"] for e in d3["patches"]], [f"dxvk3/{n}" for n in names])
        for entry in d3["patches"]:
            self.assertEqual(sha((rb.PATCH_DIR / entry["file"]).read_bytes()), entry["sha256"])
            self.assertTrue(entry["origin"])
        self.assertEqual(sorted(e["to"] for e in d3["files_in_repo"]), [f"ps5steam-source/dxvk3/{n}" for n in names])
        self.assertIn("dxvk3", rm.CAPABILITIES)
        self.assertIn("dxvk3", self.pw["fork"]["capabilities"])
        # The default stays DXVK 2.6.2 in the template.
        dx = comps["dxvk"]
        self.assertEqual(dx.get("previous", {}).get("0.2.0-ps5pcgl.46", dx)["build"], "2.6.2-prospero3-ps5steam.2")
        self.assertIn("template", comps["dxvk"])

    def test_dxvk3_package_extras_and_template(self):
        pw = json.loads(json.dumps(self.pw))
        if "dxvk3" not in pw["components"]:
            self.skipTest("no components.dxvk3")
        dirs = {k: self.tmp / "c" / k for k in rb.component_dirs()}
        self.assertEqual(dirs["dxvk3"].name, "dxvk3")
        real = rm.sha256_file
        ff = pw["wine_ps5"]["ffmpeg"]["licenses"]
        with mock.patch.object(rb, "components_ready", return_value=dirs), mock.patch.object(rb, "tree_files", return_value=[]), \
                mock.patch.object(rb.rm, "sha256_file", lambda p: ff.get(Path(p).name, "") if "licenses-ffmpeg" in str(p) else real(p)):
            extras, notes = rb.package_extras(pw)
            template = rb.template_overlay_files(pw)
        d3 = pw["components"]["dxvk3"]
        for rel in d3["dlls"]:
            self.assertEqual(extras[f"dxvk3/{rel}"], dirs["dxvk3"] / rel)
        self.assertEqual(extras[f"{rb.WINE_LICENSE_DIR}/dxvk3/dxvk-LICENSE"], dirs["dxvk3"] / "licenses/dxvk-LICENSE")
        for entry in d3["files_in_repo"]:
            self.assertEqual(extras[entry["to"]], ROOT / entry["path"])
        (note,) = [n for n in notes if "dxvk3/0001-" in n]
        self.assertIn(f"dxvk3/0001-{len(d3['patches']):04d}: dxvk3/, for the games whose profile asks for it;", note)
        self.assertFalse([k for k, v in template.items() if dirs["dxvk3"] in v.parents])
        self.assertTrue(any(dirs["dxvk"] in v.parents for v in template.values()))

    def test_dxvk3_build_command(self):
        import runtime04_pe as pe
        self.assertEqual(pe.DXVK3["commit"], "b1a1c99ab52b687cf950d62c88bc2fa316b41663")
        self.assertEqual(pe.DXVK3_NAME, self.pw["components"].get("dxvk3", {}).get("build", pe.DXVK3_NAME))
        self.assertEqual(f"dlls/dxvk-{pe.DXVK3_NAME}", self.pw["components"].get("dxvk3", {}).get("from", f"dlls/dxvk-{pe.DXVK3_NAME}"))
        source = (ROOT / "scripts/runtime04_pe.py").read_text()
        for needle in ('"dxvk3-build": cmd_dxvk3_build', "am -q --keep-non-patch", '-j\\"${JOBS:-3}\\" install',
                       'p.add_argument("--jobs", type=int, default=3)'):
            self.assertIn(needle, source)


if __name__ == "__main__":
    unittest.main()
