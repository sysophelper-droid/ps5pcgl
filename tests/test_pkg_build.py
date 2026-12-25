"""PS5 .pkg packaging (scripts/pkg_build.py, docs/PACKAGING.md) and the app version (scripts/ps5.py, docs/VERSIONING.md):
VERSION format, param.json contentVersion and package version mapping, the staged folder (exactly the package files, no
links), refusals before the library is touched (log host, stale param.json, changed files). The real package build needs
the .NET SDK and the pinned LibProsperoPkg; it is checked by `native_app.py pkg` (evidence in PROGRESS.md)."""
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'scripts'))
import native_app
import pkg_build
import ps5


class VersionTests(unittest.TestCase):
    def test_repository_version_is_valid(self):
        self.assertRegex(ps5.app_version(), r'^\d+\.\d+\.\d+$')

    def test_version_file_format(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'VERSION'
            for good in ('1.0.0', '2.13.7\n', '99.999.999', '0.1.0'):
                path.write_text(good); self.assertEqual(ps5.app_version(path), good.strip())
            for bad in ('1.0', 'v1.0.0', '1.0.0-beta', '01.0.0', '100.0.0', '1.1000.0', '', '1.0.0.0'):
                path.write_text(bad)
                with self.assertRaises(RuntimeError): ps5.app_version(path)

    def test_content_and_package_versions(self):
        self.assertEqual(ps5.content_version('1.0.0'), '01.000.000')
        self.assertEqual(ps5.content_version('1.2.3'), '01.002.003')
        self.assertEqual(ps5.content_version('12.345.6'), '12.345.006')
        self.assertEqual(pkg_build.pkg_version('1.0.0'), '01.00')
        self.assertEqual(pkg_build.pkg_version('2.17.4'), '02.17')
        with self.assertRaises(RuntimeError): pkg_build.pkg_version('1.100.0')

    def test_param_template_has_the_rebranded_name(self):
        param = json.loads((ROOT / 'packaging/sce_sys/param.json').read_text())
        self.assertTrue(native_app.tile_name_ok(json.dumps(param).encode()))
        self.assertEqual(param['contentId'][7:16], native_app.TITLE)


class StageTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(); root = Path(self.tmp.name)
        self.app = root / 'app'; self.files = native_app.PACKAGE_FILES
        for name in self.files:
            (self.app / name).parent.mkdir(parents=True, exist_ok=True); (self.app / name).write_bytes(name.encode())
        (self.app / 'stray.txt').write_text('not packaged')
        self.patch = mock.patch.object(pkg_build, 'STAGE', root / 'stage'); self.patch.start()

    def tearDown(self):
        self.patch.stop(); self.tmp.cleanup()

    def test_stage_holds_exactly_the_package_files(self):
        stage = pkg_build.stage(self.app, self.files)
        staged = sorted(str(p.relative_to(stage)) for p in stage.rglob('*') if p.is_file())
        self.assertEqual(staged, sorted(self.files))
        self.assertIn('sce_sys/pic0.dds', staged); self.assertIn('sce_sys/pic1.dds', staged)
        pkg_build.stage(self.app, self.files)   # again: replaced, not merged

    def test_stage_refuses_missing_files_and_links(self):
        (self.app / 'lapy.elf').unlink()
        with self.assertRaises(RuntimeError): pkg_build.stage(self.app, self.files)
        (self.app / 'lapy.elf').symlink_to(self.app / 'eboot.bin')
        with self.assertRaises(RuntimeError): pkg_build.stage(self.app, self.files)

    def package(self, **extra):
        files = {n: ps5.sha256(self.app / n) for n in self.files}
        return {'version': '1.0.0', 'build_id': '0123456789ab', 'files_sha256': files, 'diagnostics': {'log_host': ''}, **extra}

    def write_param(self, version):
        (self.app / 'sce_sys/param.json').write_text(json.dumps({'contentVersion': version, 'contentId': 'x'}))

    def test_build_refuses_before_touching_the_library(self):
        with mock.patch.object(pkg_build, 'library', side_effect=AssertionError('library used')):
            self.write_param('01.000.003')
            with self.assertRaisesRegex(RuntimeError, 'contentVersion'): pkg_build.build_pkg(self.app, self.package(), self.files)
            self.write_param('01.000.000')
            with self.assertRaisesRegex(RuntimeError, 'log-host'):
                pkg_build.build_pkg(self.app, self.package(diagnostics={'log_host': '192.0.2.32'}), self.files)
            package = self.package(); (self.app / 'eboot.bin').write_bytes(b'changed')
            with self.assertRaisesRegex(RuntimeError, 'eboot.bin'): pkg_build.build_pkg(self.app, package, self.files)

    def test_variant_b_needs_the_raw_elfs_of_this_build(self):
        raw = Path(self.tmp.name) / 'raw'; raw.mkdir()
        (raw / 'eboot.elf').write_bytes(b'\x7fELF eboot'); (raw / 'libc.raw.elf').write_bytes(b'\x7fELF libc')
        good = {'eboot.elf': ps5.sha256(raw / 'eboot.elf'), 'libc.raw.elf': ps5.sha256(raw / 'libc.raw.elf')}
        self.write_param('01.000.000')
        with mock.patch.object(pkg_build, 'library', side_effect=AssertionError('library used')):
            with self.assertRaisesRegex(RuntimeError, 'libc.raw.elf'):
                pkg_build.build_pkg(self.app, self.package(raw_sha256={**good, 'libc.raw.elf': '0' * 64}), self.files, raw_dir=raw)
            with self.assertRaisesRegex(RuntimeError, 'eboot.elf'):
                pkg_build.build_pkg(self.app, self.package(), self.files, raw_dir=raw)   # an older build: no raw hashes
            with self.assertRaisesRegex(AssertionError, 'library used'):   # everything matches: the library is next
                pkg_build.build_pkg(self.app, self.package(raw_sha256=good), self.files, raw_dir=raw)
            with self.assertRaisesRegex(AssertionError, 'library used'):   # variant "a" needs no raw ELFs
                pkg_build.build_pkg(self.app, self.package(), self.files, sign='a')
            with self.assertRaisesRegex(RuntimeError, 'log-host'):         # only a diagnostic package may carry a log host
                pkg_build.build_pkg(self.app, self.package(diagnostics={'log_host': '192.0.2.32'}), self.files, sign='a')
            with self.assertRaisesRegex(AssertionError, 'library used'):
                pkg_build.build_pkg(self.app, self.package(diagnostics={'log_host': '192.0.2.32'}), self.files, sign='a', diagnostic=True)

    def test_package_names(self):
        self.assertEqual(pkg_build.package_name('1.0.1'), 'PS5-PC-Game-Launcher-1.0.1.pkg')
        self.assertEqual(pkg_build.package_name('1.0.1', 'a'), 'PS5-PC-Game-Launcher-1.0.1-a.pkg')
        self.assertEqual(pkg_build.package_name('1.0.1', 'b', True), 'PS5-PC-Game-Launcher-1.0.1-diag-b.pkg')
        self.assertEqual(pkg_build.package_name('1.0.1', 'a', True), 'PS5-PC-Game-Launcher-1.0.1-diag-a.pkg')

    def test_package_files_keep_param_last_and_fit_the_console_tools(self):
        self.assertEqual(native_app.PACKAGE_FILES[-1], 'sce_sys/param.json')
        self.assertEqual(set(native_app.ONLINE_HOSTS), {'steam-online/steam.exe', 'steam-online/steam-ceg.exe'})
        self.assertLessEqual(len(native_app.PACKAGE_FILES), 12)   # console/update_screen.c MAX_FILES, reregister MAX_PACKAGE 12


if __name__ == '__main__':
    unittest.main()
