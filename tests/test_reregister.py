"""Home tile re-registration payload (console/reregister_screen.c, docs/REBRAND.md "Kafelek na Home").

The real payload is compiled for the host with every console root moved into a temporary folder and a fake
ShadowMountPlus API (127.0.0.1, scripted registration state) in place of port 10101."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import hashlib
import json
import os
import re
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import unittest

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'scripts'))
import native_app

TITLE = 'PPSA99587'
NEW_PARAM = json.dumps({"titleId": TITLE, "localizedParameters": {"defaultLanguage": "pl-PL",
                        "pl-PL": {"titleName": "PS5 PC Game Launcher"}, "en-US": {"titleName": "PS5 PC Game Launcher"}}},
                       indent=2).encode()
OLD_PARAM = NEW_PARAM.replace(b'PS5 PC Game Launcher', b'PS5Steam')
NEW_ICON = b'\x89PNG\r\n\x1a\n' + b'new icon' * 64
NEW_PIC = b'DDS ' + b'home background' * 40   # pic0.dds = pic1.dds (docs/PACKAGING.md)
OLD_PIC = b'DDS ' + b'old background' * 30
OLD_ICON = b'\x89PNG\r\n\x1a\n' + b'old icon' * 50
META = ['user/appmeta/PPSA99587/param.json', 'user/appmeta/PPSA99587/icon0.png', 'user/app/PPSA99587/sce_sys/param.json',
        'user/app/PPSA99587/sce_sys/icon0.png', 'user/app/PPSA99587/icon0.png', 'system_data/priv/appmeta/PPSA99587/param.json',
        'user/appmeta/PPSA99587/pic0.dds', 'user/appmeta/PPSA99587/pic1.dds', 'user/app/PPSA99587/sce_sys/pic0.dds',
        'user/app/PPSA99587/sce_sys/pic1.dds']
MODES = {'meta': 1, 'full': 2, 'restore': 3}


class FakeSmp:
    """Scripted /api/v1 routes; registration follows the real scanner (uninstall -> tombstone -> scan re-adds)."""
    def __init__(self, app):
        self.app, self.routes, self.registered, self.tombstone = str(app), [], True, False
        self.rescan, self.manual_registers, self.uninstall_status, self.path = True, True, 0, str(app)
        self.on_uninstall, self.drop_uninstall_answer = None, False
        fake = self

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, *args): pass

            def do_POST(self):
                body = self.rfile.read(int(self.headers.get('Content-Length', 0)))
                fake.routes.append((self.path, json.loads(body or b'{}')))
                answer = fake.answer(self.path)
                if self.path == '/api/v1/games/uninstall' and fake.drop_uninstall_answer:
                    self.close_connection = True
                    return  # done, but the answer is lost
                data = json.dumps(answer).encode()
                self.send_response(200)
                self.send_header('Content-Type', 'application/json')
                self.send_header('Content-Length', str(len(data)))
                self.end_headers()
                self.wfile.write(data)
        self.server = ThreadingHTTPServer(('127.0.0.1', 0), Handler)
        self.port = self.server.server_address[1]
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def answer(self, route):
        if route == '/api/v1/games':
            games = [{"title_id": "PPSA99200", "path": "/data/homebrew/PPSA99200", "managed": True, "installed": True,
                      "mounted": True, "source_available": True, "source_type": "folder"}]
            if self.registered:
                games.append({"title_id": TITLE, "path": self.path, "managed": True, "installed": True, "mounted": True,
                              "source_available": True, "source_type": "folder", "runtime_path": self.path})
            elif self.tombstone:
                games.append({"title_id": TITLE, "path": self.path, "managed": False, "installed": False, "mounted": False,
                              "source_available": False, "source_type": "folder", "runtime_path": self.path})
            return {"status": 0, "games": games}
        if route == '/api/v1/games/uninstall':
            if self.uninstall_status:
                return {"status": self.uninstall_status}
            self.registered, self.tombstone = False, True
            if self.on_uninstall: self.on_uninstall()
            return {"status": 0}
        if route == '/api/v1/scan':
            if self.rescan and not self.registered: self.registered = True
            return {"status": 0}
        if route == '/api/v1/manual/add':
            if self.manual_registers: self.registered = True
            return {"status": 0}
        return {"status": 1}

    def close(self):
        self.server.shutdown()
        self.server.server_close()


class ReregisterTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.work = Path(self.tmp.name)
        self.app = self.work / 'homebrew' / TITLE
        self.files = {name: f'{name} v2'.encode() for name in native_app.PACKAGE_FILES}
        self.files['sce_sys/param.json'], self.files['sce_sys/icon0.png'] = NEW_PARAM, NEW_ICON
        self.files['sce_sys/pic0.dds'] = self.files['sce_sys/pic1.dds'] = NEW_PIC
        for name, data in self.files.items():
            (self.app / name).parent.mkdir(parents=True, exist_ok=True)
            (self.app / name).write_bytes(data)
        (self.app / 'user-note').write_text('keep')
        # Cached copies from the first registration (old name and icon).
        for name in META:
            (self.work / name).parent.mkdir(parents=True, exist_ok=True)
            (self.work / name).write_bytes(OLD_ICON if name.endswith('.png') else OLD_PIC if name.endswith('.dds') else OLD_PARAM)
            (self.work / name).chmod(0o640)
        (self.work / 'user/app/PPSA99587/mount.lnk').write_text(str(self.app))
        self.data = self.work / 'data/ps5pcgamelauncher'
        self.data.mkdir(parents=True)
        (self.data / 'session.bin').write_bytes(b'secret session')
        package = {"build_id": "0123456789ab", "files_sha256": {n: hashlib.sha256(d).hexdigest() for n, d in self.files.items()}}
        self.embedded = native_app.write_reregister_data(self.work / 'reregister_data.h', self.app, package)
        (self.work / 'build_info.h').write_text(
            '#define PS5PCGL_BUILD_ID "0123456789ab"\n#define PS5PCGL_SDK_VERSION "v0.44"\n'
            '#define PS5PCGL_LOG_HOST ""\n#define PS5PCGL_LOG_PORT 9022\n')
        (self.work / 'stub.c').write_text('''
#undef rename
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
int test_rename(const char *from,const char *to) {
 static int count=0;++count;const char *fail=getenv("PS5PCGL_TEST_FAIL_RENAME");
 if(fail && count==atoi(fail)){errno=EIO;return -1;} return rename(from,to);
}
int sceKernelSendNotificationRequest(int a,void*b,size_t c,int d){(void)a;(void)c;(void)d;
 printf("NOTIFY %s\\n",(char*)b+45);return 0;}
int sceSystemServiceParamGetInt(int id,int *v){const char *e=getenv("PS5PCGL_TEST_SCE_LANG");if(id!=1)return -1;*v=e?atoi(e):16;return 0;}
''')
        self.smp = FakeSmp(self.app)
        self.addCleanup(self.smp.close)
        self.built = {}

    def tearDown(self):
        self.tmp.cleanup()

    def binary(self, mode):
        if mode in self.built: return self.built[mode]
        w = self.work
        args = ['/usr/bin/clang', '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-I', str(w), '-I', str(ROOT / 'src'),
                f'-DINSTALL_ROOT="{w}/homebrew"', f'-DUSER_ROOT="{w}/user"', f'-DSYSTEM_DATA_ROOT="{w}/system_data"',
                f'-DDATA_ROOT="{w}/data"', f'-DREREG_SMP_PORT={self.smp.port}', '-DREREG_POLL_MS=20', '-DREREG_WAIT_MS=1000',
                f'-DREREGISTER_MODE={MODES[mode]}']
        obj, out = w / f'{mode}.o', w / f'reregister-{mode}'
        subprocess.run([*args, '-Drename=test_rename', '-c', str(ROOT / 'console/reregister_screen.c'), '-o', str(obj)], check=True)
        subprocess.run([*args, str(obj), str(ROOT / 'src/diagnostics.c'), str(ROOT / 'src/i18n.c'), str(ROOT / 'src/i18n_plural.c'),
                        str(w / 'stub.c'), '-o', str(out)], check=True)
        self.built[mode] = out
        return out

    def run_mode(self, mode, fail_rename=None):
        env = os.environ.copy()
        if fail_rename: env['PS5PCGL_TEST_FAIL_RENAME'] = str(fail_rename)
        return subprocess.run([self.binary(mode)], capture_output=True, text=True, env=env, timeout=60)

    def events(self, run):
        return [json.loads(line) for line in run.stdout.splitlines() if line.startswith('{')]

    def stage(self, run, code):
        return [e['error'] for e in self.events(run) if e['event'] == 'install.stage' and e['result'] == code]

    def failed(self, run):
        return [(e['result'], e['error']) for e in self.events(run) if e['event'] == 'install.failed']

    def meta_bytes(self):
        return {name: (self.work / name).read_bytes() for name in META}

    def assert_untouched_user_data(self):
        self.assertEqual((self.data / 'session.bin').read_bytes(), b'secret session')
        self.assertEqual((self.app / 'user-note').read_text(), 'keep')
        for name, data in self.files.items():
            self.assertEqual((self.app / name).read_bytes(), data, name)
        self.assertEqual((self.work / 'user/app/PPSA99587/mount.lnk').read_text(), str(self.app))

    # --- META -------------------------------------------------------------------------------------------
    def test_header_embeds_metadata_and_package_digests(self):
        text = (self.work / 'reregister_data.h').read_text()
        self.assertEqual(self.embedded, len(NEW_PARAM) + len(NEW_ICON) + len(NEW_PIC))
        for name, data in self.files.items():
            self.assertIn(f'{{"{name}","{hashlib.sha256(data).hexdigest()}",{len(data)}}}', text)

    def test_generator_refuses_package_with_old_name_or_wrong_digest(self):
        (self.app / 'sce_sys/param.json').write_bytes(OLD_PARAM)
        package = {"build_id": "x", "files_sha256": {n: hashlib.sha256((self.app / n).read_bytes()).hexdigest()
                                                       for n in native_app.PACKAGE_FILES}}
        with self.assertRaisesRegex(RuntimeError, 'PS5 PC Game Launcher'):
            native_app.write_reregister_data(self.work / 'x.h', self.app, package)
        package['files_sha256']['eboot.bin'] = '0' * 64
        with self.assertRaisesRegex(RuntimeError, 'eboot.bin'):
            native_app.write_reregister_data(self.work / 'x.h', self.app, package)

    def test_meta_replaces_cached_copies_with_backups_and_is_idempotent(self):
        run = self.run_mode('meta')
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        for name in META:
            self.assertEqual((self.work / name).read_bytes(), NEW_ICON if name.endswith('.png') else NEW_PIC if name.endswith('.dds') else NEW_PARAM, name)
            self.assertEqual((self.work / name).stat().st_mode & 0o777, 0o640, name)  # mode kept
        state = self.work / 'data/ps5pcgl-reregister'
        for i, name in enumerate(META):
            self.assertEqual((state / f'meta-{i}.bak').read_bytes(), OLD_ICON if name.endswith('.png') else OLD_PIC if name.endswith('.dds') else OLD_PARAM)
        self.assertEqual(self.stage(run, 905), [10])
        self.assertFalse((state / '.lock').exists())
        self.assertFalse(list(self.work.rglob('*.ps5pcgl-tmp')))
        self.assertEqual(self.smp.routes, [])  # META never talks to SMP
        self.assert_untouched_user_data()
        self.assertIn('NOTIFY PS5 PC Game Launcher: ELF dziala! Build 0123456789ab', run.stdout)
        again = self.run_mode('meta')
        self.assertEqual(again.returncode, 0, again.stdout)
        self.assertEqual(self.stage(again, 905), [0])
        # The original backups survive a repeated run.
        self.assertEqual((state / 'meta-0.bak').read_bytes(), OLD_PARAM)

    def test_notification_is_in_the_console_language_with_the_fixed_marker(self):
        """console/console_lang.h with CONSOLE_LANG_SYSTEM_ONLY: never opens the private root, only the PS5 language."""
        self.assertIn('#define CONSOLE_LANG_SYSTEM_ONLY 1', (ROOT / 'console/reregister_screen.c').read_text())
        marker = 'NOTIFY PS5 PC Game Launcher: ELF dziala! Build 0123456789ab\n'
        run = self.run_mode('meta')
        self.assertRegex(run.stdout, re.escape(marker) + r'Metadane kafelka odswiezone \(zmienione pliki: 10\)\.\n'
                         r'Uruchom ponownie konsole, aby Home wczytal nazwe i ikone\.\n')
        env = {**os.environ, 'PS5PCGL_TEST_SCE_LANG': '1'}
        again = subprocess.run([self.binary('meta')], capture_output=True, text=True, env=env, timeout=60)
        self.assertIn(marker + 'Tile metadata refreshed (files changed: 0).\nRestart the console so Home loads the name and icon.\n', again.stdout)

    def test_meta_skips_missing_folders_and_creates_missing_files(self):
        (self.work / 'system_data/priv/appmeta/PPSA99587/param.json').unlink()
        (self.work / 'system_data/priv/appmeta/PPSA99587').rmdir()
        (self.work / 'user/app/PPSA99587/icon0.png').unlink()
        run = self.run_mode('meta')
        self.assertEqual(run.returncode, 0, run.stdout)
        self.assertEqual(self.stage(run, 903), [1])
        self.assertEqual(self.stage(run, 904), [1])
        self.assertFalse((self.work / 'system_data/priv/appmeta/PPSA99587').exists())
        self.assertEqual((self.work / 'user/app/PPSA99587/icon0.png').read_bytes(), NEW_ICON)
        self.assertTrue((self.work / 'data/ps5pcgl-reregister/meta-4.none').exists())

    def test_meta_refuses_symlinked_cache_without_any_change(self):
        outside = self.work / 'outside.png'
        outside.write_bytes(b'foreign')
        target = self.work / META[1]
        target.unlink()
        target.symlink_to(outside)
        before = self.meta_bytes()
        run = self.run_mode('meta')
        self.assertEqual(run.returncode, 1)
        self.assertEqual(self.failed(run), [(952, 22)])
        self.assertEqual(outside.read_bytes(), b'foreign')
        self.assertTrue(target.is_symlink())
        self.assertEqual(self.meta_bytes(), before)
        self.assertIn('rejestracja nieudana (etap 952', run.stdout)

    def test_meta_refuses_package_that_differs_from_the_embedded_one(self):
        (self.app / 'eboot.bin').write_bytes(b'other build')
        before = self.meta_bytes()
        run = self.run_mode('meta')
        self.assertEqual(run.returncode, 1)
        self.assertEqual(self.failed(run)[0][0], 951)
        self.assertEqual(self.meta_bytes(), before)
        self.assertFalse((self.work / 'data/ps5pcgl-reregister/meta-0.bak').exists())

    def test_meta_failure_mid_write_rolls_every_file_back(self):
        before = self.meta_bytes()
        # Renames 1-10 publish the backups, 11-12 the first two replacements; 13 fails the third.
        run = self.run_mode('meta', fail_rename=13)
        self.assertEqual(run.returncode, 1)
        self.assertEqual(self.failed(run), [(954, 5)])
        self.assertEqual(self.meta_bytes(), before)
        self.assertNotIn('install.rollback_failed', run.stdout)
        self.assertFalse(list(self.work.rglob('*.ps5pcgl-tmp')))

    def test_stale_lock_refuses_to_run(self):
        (self.work / 'data/ps5pcgl-reregister/.lock').mkdir(parents=True)
        before = self.meta_bytes()
        run = self.run_mode('meta')
        self.assertEqual(run.returncode, 1)
        self.assertEqual(self.failed(run), [(950, 17)])
        self.assertEqual(self.meta_bytes(), before)

    # --- RESTORE ----------------------------------------------------------------------------------------
    def test_restore_brings_back_the_original_metadata(self):
        (self.work / 'user/app/PPSA99587/icon0.png').unlink()
        before = {n: (self.work / n).read_bytes() for n in META if (self.work / n).exists()}
        self.assertEqual(self.run_mode('meta').returncode, 0)
        run = self.run_mode('restore')
        self.assertEqual(run.returncode, 0, run.stdout)
        self.assertEqual({n: (self.work / n).read_bytes() for n in META if (self.work / n).exists()}, before)
        self.assertFalse((self.work / 'user/app/PPSA99587/icon0.png').exists())  # created by META, removed
        self.assertFalse(list((self.work / 'data/ps5pcgl-reregister').glob('meta-*')))
        self.assertEqual(self.stage(run, 920), [10])
        self.assert_untouched_user_data()

    # --- FULL -------------------------------------------------------------------------------------------
    def test_full_uninstalls_waits_for_new_registration_and_refreshes_metadata(self):
        run = self.run_mode('full')
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        routes = [route for route, _ in self.smp.routes]
        self.assertEqual(routes[:2], ['/api/v1/games', '/api/v1/games/uninstall'])
        self.assertEqual(self.smp.routes[1][1], {"title_id": TITLE})
        self.assertIn('/api/v1/scan', routes)
        self.assertNotIn('/api/v1/manual/add', routes)
        self.assertEqual(self.stage(run, 910), [2])
        self.assertEqual(self.stage(run, 912), [0])
        self.assertEqual(len(self.stage(run, 916)), 1)
        for name in META:
            self.assertEqual((self.work / name).read_bytes(), NEW_ICON if name.endswith('.png') else NEW_PIC if name.endswith('.dds') else NEW_PARAM)
        state = self.work / 'data/ps5pcgl-reregister'
        for i, name in enumerate(native_app.PACKAGE_FILES):
            self.assertEqual((state / f'package-{i}.bak').read_bytes(), self.files[name])
        self.assert_untouched_user_data()

    def test_full_restores_package_files_the_uninstall_deleted(self):
        def damage():
            (self.app / 'eboot.bin').unlink()
            (self.app / 'sce_sys/param.json').write_bytes(b'')
            for name in ['psfwd/sce_module/libc.prx', 'psfwd/eboot.bin', 'psfwd/launcher.elf']:
                (self.app / name).unlink()
            (self.app / 'psfwd/sce_module').rmdir()
            (self.app / 'psfwd').rmdir()
        self.smp.on_uninstall = damage
        run = self.run_mode('full')
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertEqual(self.stage(run, 914), [5])
        self.assert_untouched_user_data()
        self.assertEqual((self.app / 'eboot.bin').stat().st_mode & 0o777, 0o755)

    def test_full_submits_manual_source_once_when_the_scanner_does_not_readd(self):
        self.smp.rescan = False
        run = self.run_mode('full')
        self.assertEqual(run.returncode, 0, run.stdout)
        adds = [body for route, body in self.smp.routes if route == '/api/v1/manual/add']
        self.assertEqual(adds, [{"path": str(self.app)}])
        self.assertEqual(len(self.stage(run, 915)), 1)

    def test_full_times_out_without_registration_and_keeps_the_package(self):
        self.smp.rescan = self.smp.manual_registers = False
        run = self.run_mode('full')
        self.assertEqual(run.returncode, 1)
        self.assertEqual(self.failed(run), [(959, 60)])
        self.assert_untouched_user_data()

    def test_full_with_lost_uninstall_answer_checks_the_list_before_rescanning(self):
        self.smp.drop_uninstall_answer = True
        run = self.run_mode('full')
        self.assertEqual(run.returncode, 0, run.stdout)
        self.assertEqual(len(self.stage(run, 913)), 1)
        routes = [route for route, _ in self.smp.routes]
        self.assertEqual(routes[1:4], ['/api/v1/games/uninstall', '/api/v1/games', '/api/v1/scan'])
        self.assert_untouched_user_data()

    def test_full_refuses_without_app_data_in_data(self):
        (self.data / 'session.bin').unlink()
        self.data.rmdir()
        run = self.run_mode('full')
        self.assertEqual(run.returncode, 1)
        self.assertEqual(self.failed(run), [(957, 2)])
        self.assertEqual(self.smp.routes, [])

    def test_full_refuses_when_smp_is_unavailable(self):
        self.smp.close()
        run = self.run_mode('full')
        self.assertEqual(run.returncode, 1)
        self.assertEqual(self.failed(run)[0][0], 955)
        self.assertFalse((self.work / 'data/ps5pcgl-reregister/package-0.bak').exists())

    def test_full_refuses_unknown_or_foreign_registration(self):
        self.smp.registered = False
        run = self.run_mode('full')
        self.assertEqual(self.failed(run), [(956, 2)])
        self.smp.registered, self.smp.path = True, '/mnt/usb0/homebrew/PPSA99587'
        run = self.run_mode('full')
        self.assertEqual(self.failed(run), [(956, 17)])
        self.assertNotIn('/api/v1/games/uninstall', [route for route, _ in self.smp.routes])

    def test_full_stops_when_smp_refuses_the_uninstall(self):
        self.smp.uninstall_status = 3
        before = self.meta_bytes()
        run = self.run_mode('full')
        self.assertEqual(self.failed(run), [(958, 3)])
        self.assertEqual(self.meta_bytes(), before)
        self.assertNotIn('/api/v1/scan', [route for route, _ in self.smp.routes])


class NativeAppTests(unittest.TestCase):
    def test_icon_shows_the_new_name(self):
        self.assertIn("'PC GAME LAUNCHER'", native_app.ICON_SCRIPT)
        self.assertNotIn('STEAM', native_app.ICON_SCRIPT)

    def test_payload_prefix_is_tracked_by_the_retention_pool(self):
        import ps5
        prefix = native_app.pldmgr_prefix('reregister')
        self.assertTrue(ps5.PLDMGR_OURS.fullmatch(f'{prefix}0123456789ab.elf'))
        self.assertEqual(native_app.pldmgr_prefix('update'), 'ps5pcglupdate')

    def test_tile_name_check(self):
        self.assertTrue(native_app.tile_name_ok(NEW_PARAM))
        self.assertFalse(native_app.tile_name_ok(OLD_PARAM))
        self.assertTrue(native_app.tile_name_ok((ROOT / 'packaging/sce_sys/param.json').read_bytes()))


if __name__ == '__main__':
    unittest.main()
