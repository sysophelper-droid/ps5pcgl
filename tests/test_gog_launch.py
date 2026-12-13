"""GOG launch facts and install helpers (docs/GOG_LAUNCH.md, src/gog_launch.c, src/gog_install.c pure parts) under
ASan/UBSan: gog-game.bin round trip and damage, the command line (task arguments first, '\\' kept, 512 bytes / 31 words),
the registry fragment for scriptInterpreter games (exact text, both GOG keys, Wine escapes, stamp), the language mapping
with the en-US fallback, the primary FileTask of goggame-<id>.info (rules 1-3, URLTask skipped, unsafe paths, arguments
checked), the merge of depot manifests into the engine model (later depot wins a name ignoring case, chunks shared,
per-part files, product slots) and the launch facts of an installed folder (exe matched to the manifest's spelling).
The full pipeline (prefix, profile, registry merge) is tests.test_game_launch test_gog_launch_*."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import zlib

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'scripts'))
import network_deps  # noqa: E402

SOURCES = ['gog_install.c', 'gog_task.c', 'gog_launch.c', 'gog_manifest.c', 'gog_json.c', 'gog_cdn.c', 'epic_manifest.c', 'epic_chunk.c', 'steam_cdn.c', 'steam_transport.c',
           'steam_crypto.c', 'steam_inflate.c', 'steam_lzma.c', 'steam_zstd.c', 'steam_wire.c', 'storage_targets.c', 'i18n.c', 'i18n_plural.c', 'memory_budget.c', 'net_platform.c', 'tls_platform.c', 'contract_json.c']
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
GOG_ID = (2 << 28) | 5


def md5(b): return hashlib.md5(b).hexdigest()


def depot(files):
    items = []
    for name, data, chunk in files:
        chunks = []
        for at in range(0, len(data), chunk):
            raw = data[at:at + chunk]; c = zlib.compress(raw)
            chunks.append({'md5': md5(raw), 'size': len(raw), 'compressedMd5': md5(c), 'compressedSize': len(c)})
        it = {'type': 'DepotFile', 'path': name, 'chunks': chunks}
        if len(chunks) == 1: it['md5'] = md5(data)
        items.append(it)
    return zlib.compress(json.dumps({'version': 2, 'depot': {'items': items}}).encode())


class GogLaunchTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); work = Path(cls.tmp.name); source, archive = network_deps.build(host=True)
        cls.exe = work / 'gog_launch_asan'
        (work / 'trust.c').write_text('#include <stddef.h>\nconst unsigned char *steam_test_roots(size_t *n){*n=0;return (const unsigned char *)"";}\n')   # no TLS here
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined',
                        '-pthread', '-I', str(ROOT / 'src'), '-I', str(source / 'include'), '-DMBEDTLS_CONFIG_FILE="tls_config.h"', '-DSTEAM_TRANSPORT_TEST=1',
                        'tests/gog_launch_harness.c', str(work / 'trust.c'), *['src/' + s for s in SOURCES], str(archive), '-o', str(cls.exe)], check=True, cwd=ROOT,
                       stdin=subprocess.DEVNULL)

    @classmethod
    def tearDownClass(cls): cls.tmp.cleanup()

    def h(self, *ops):
        r = subprocess.run([str(self.exe), *map(str, ops)], capture_output=True, text=True, env=ENV, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr[-3000:]); self.assertNotIn('runtime error', r.stderr)
        lines = [json.loads(x) for x in r.stdout.splitlines()]
        self.assertEqual(lines[-1]['memory_current'], 0)
        return lines[:-1]

    def game(self):
        g = Path(tempfile.mkdtemp(dir=self.tmp.name)); (g / '.ps5steam').mkdir(); return g

    def test_info_round_trip_and_damage(self):
        g = self.game()
        r = self.h('info', g, 'bin/Game.exe', 'bin', '-x "a b"')[0]
        self.assertEqual((r['rc'], r['id'], r['exe'], r['workdir'], r['args'], r['build'], r['language'], r['dlc']),
                         (0, GOG_ID, 'bin/Game.exe', 'bin', '-x "a b"', '56452082907692588', 'pl-PL', 1))
        text = (g / '.ps5steam/gog-game.bin').read_text()
        self.assertTrue(text.startswith('gog-install/1\n'))
        self.assertNotIn('secret', text)   # only the client id; the secret is never stored
        (g / '.ps5steam/gog-game.bin').write_text(text.replace('bin/Game.exe', 'bin/Gamf.exe'))
        self.assertEqual(self.h('load', g)[0]['rc'], -1)   # CRC
        self.assertEqual(self.h('info', g, 'bin/Game.exe', '', '-x "unbalanced')[0]['rc'], -1)   # unbalanced quotes refused
        self.assertEqual(self.h('load', self.game())[0]['rc'], 1)

    def test_command_line_limits(self):
        r = self.h('line', '-conf "..\\dosbox game.conf" -noconsole', ' -fullscreen ', 'line', '', '', 'line', ' '.join(['w'] * 31), '',
                   'line', ' '.join(['w'] * 31), 'x', 'line', 'a' * 300, 'b' * 300)
        self.assertEqual((r[0]['rc'], r[0]['line'], r[0]['words']), (0, '-conf "..\\dosbox game.conf" -noconsole -fullscreen', 4))
        self.assertEqual((r[1]['rc'], r[1]['line']), (0, ''))
        self.assertEqual([x['rc'] for x in r[2:]], [0, -1, -1])

    def test_registry_fragment(self):
        r = self.h('reg', 'bin/witcher2.exe', 'bin', '-x "y z"', 'pl-PL', 1, 'Z:\\data\\ps5pcgamelauncher\\games\\gog-5')[0]
        self.assertEqual((r['rc'] > 0, r['stamp']), (True, 'gog5'))
        t = r['text']
        self.assertTrue(t.startswith('WINE REGISTRY Version 2\n'))
        self.assertIn('[Software\\\\GOG.com\\\\Games\\\\1207658930] 1700000000\n', t)
        self.assertIn('[Software\\\\Wow6432Node\\\\GOG.com\\\\Games\\\\1207658930] 1700000000\n', t)
        for line in ['"exe"="Z:\\\\data\\\\ps5pcgamelauncher\\\\games\\\\gog-5\\\\bin\\\\witcher2.exe"', '"workingDir"="Z:\\\\data\\\\ps5pcgamelauncher\\\\games\\\\gog-5\\\\bin"',
                     '"path"="Z:\\\\data\\\\ps5pcgamelauncher\\\\games\\\\gog-5"', '"launchCommand"="\\"Z:\\\\data\\\\ps5pcgamelauncher\\\\games\\\\gog-5\\\\bin\\\\witcher2.exe\\" -x \\"y z\\""',
                     '"language"="Polski"', '"lang_code"="pl-PL"', '"gameID"="1207658930"', '"productID"="1207658930"', '"buildId"="56452082907692588"',
                     '"gameName"="The Witcher 2"', '"ver"="3.5.0.26g"']:
            self.assertIn(line + '\n', t)
        r = self.h('reg', 'bin/ż.exe', '', '', 'en-US', 1, 'Z:\\g')[0]
        self.assertEqual(r['rc'], -1)   # non-ASCII text stays out of the hive

    def test_language_codes(self):
        r = self.h('lang', 'polish', 'lang', 'schinese', 'lang', 'latam', 'lang', 'klingon', 'lang', '-')
        self.assertEqual([x['code'] for x in r], ['pl-PL', 'zh-Hans', 'es-MX', 'en-US', 'en-US'])

    def task(self, doc):
        f = Path(tempfile.mkdtemp(dir=self.tmp.name)) / 'goggame.info'; f.write_text(json.dumps(doc) if not isinstance(doc, str) else doc)
        return self.h('task', f)[0]

    def test_play_task_rules(self):
        url = {'type': 'URLTask', 'link': 'https://gog.com', 'category': 'document', 'isPrimary': True}
        r = self.task({'playTasks': [url, {'type': 'FileTask', 'path': 'other.exe'}, {'type': 'FileTask', 'isPrimary': True, 'path': 'bin\\game.exe', 'workingDir': 'bin\\',
                                                                                      'arguments': '-a "b c"'}]})
        self.assertEqual((r['found'], r['rule'], r['path'], r['workdir'], r['args']), (1, 1, 'bin/game.exe', 'bin', '-a "b c"'))
        r = self.task({'playTasks': [{'type': 'FileTask', 'path': 'hidden.exe', 'category': 'game', 'isHidden': True}, {'type': 'FileTask', 'path': 'tool.exe', 'category': 'tool'},
                                     {'type': 'FileTask', 'path': 'DOSBOX\\dosbox.exe', 'category': 'game', 'arguments': '-conf "x\u0001"'}]})
        self.assertEqual((r['rule'], r['path'], r['args'], r['dropped']), (2, 'DOSBOX/dosbox.exe', '', 1))
        # A.D. 2044 (PS5 trial 2026-10-29): primary "launcher" task + a separate "game" task -> the game; a primary launcher
        # alone (or with a hidden game task only) still starts
        ad = {'type': 'FileTask', 'isPrimary': True, 'path': 'AD2044Start.exe', 'category': 'launcher', 'name': 'A.D. 2044'}
        r = self.task({'playTasks': [ad, {'type': 'FileTask', 'path': 'ad2044.exe', 'category': 'game', 'name': 'A.D. 2044'}, url]})
        self.assertEqual((r['rule'], r['path']), (2, 'ad2044.exe'))
        r = self.task({'playTasks': [ad, {'type': 'FileTask', 'path': 'ad2044.exe', 'category': 'game', 'isHidden': True}]})
        self.assertEqual((r['rule'], r['path']), (1, 'AD2044Start.exe'))
        r = self.task({'playTasks': [url, {'type': 'FileTask', 'path': 'only.exe', 'category': 'tool'}]})
        self.assertEqual((r['rule'], r['path']), (3, 'only.exe'))
        self.assertEqual(self.task({'playTasks': [url]})['found'], 0)
        self.assertEqual(self.task({'playTasks': [{'type': 'FileTask', 'isPrimary': True, 'path': '..\\..\\evil.exe'}]})['found'], 0)
        self.assertEqual(self.task({'playTasks': [{'type': 'FileTask', 'isPrimary': True, 'path': 'C:\\evil.exe'}]})['found'], 0)
        self.assertEqual(self.task('{"playTasks": [')['rc'], -1)

    def write(self, data):
        f = Path(tempfile.mkdtemp(dir=self.tmp.name)) / 'm'; f.write_bytes(data); return f

    def test_model_merge(self):
        shared = os.urandom(5000)
        a = self.write(depot([('Bin\\Game.exe', os.urandom(9000), 4096), ('data\\shared.pak', shared, 8192), ('data\\Lang.txt', b'en', 64)]))
        b = self.write(depot([('DATA\\lang.txt', b'pl', 64), ('data\\copy.pak', shared, 8192)]))
        r = self.h('model', a, b)[0]
        self.assertEqual(r['rc'], 0); self.assertEqual(r['format'], 3)
        files = {f['name']: f for f in r['files']}
        self.assertEqual(sorted(files), ['Bin/Game.exe', 'DATA/lang.txt', 'data/copy.pak', 'data/shared.pak'])   # the later depot's spelling wins
        self.assertEqual(files['DATA/lang.txt']['md5'], md5(b'pl'))
        self.assertEqual(files['Bin/Game.exe']['flags'] & 24, 16)                       # three chunks, no file md5: per part
        self.assertEqual(files['data/shared.pak']['flags'] & 24, 8)
        self.assertEqual(r['chunks'], 3 + 1 + 1)                                       # shared chunk once
        self.assertEqual(sorted(set(r['groups'])), [0, 1])
        self.assertEqual(r['install'], 9000 + 5000 + 5000 + 2)

    def test_launch_facts_of_an_installed_folder(self):
        g = self.game()
        (g / 'Bin').mkdir(); (g / 'Bin/Game.exe').write_bytes(b'MZ')
        info = json.dumps({'gameId': '1207658930', 'playTasks': [{'type': 'FileTask', 'isPrimary': True, 'path': 'bin\\game.exe', 'workingDir': 'BIN', 'arguments': '-w'}]}).encode()
        (g / 'goggame-1207658930.info').write_bytes(info)
        m = self.write(depot([('Bin\\Game.exe', b'MZ', 64), ('goggame-1207658930.info', info, 65536)]))
        r = self.h('build', g, m, '--')[0]
        self.assertEqual((r['rc'], r['exe'], r['workdir'], r['args'], r['flags'] & 2, r['build'], r['language']), (0, 'Bin/Game.exe', 'Bin', '-w', 2, '77', 'pl-PL'))


if __name__ == '__main__':
    unittest.main()
