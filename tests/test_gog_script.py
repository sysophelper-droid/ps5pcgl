"""GOG install script actions at a start (src/gog_script.c, docs/GOG_LAUNCH.md "Skrypt instalacyjny") under ASan/UBSan:
setRegistry into the HKLM fragment (both registry views for Software, {app} and user-folder placeholders, Wine escapes,
dword and expandString, a key alone, the later action winning) and HKCU values, supportData folders under {app} or the
prefix's user folders, the "languages" filter, everything skipped that cannot be taken (other placeholders, files from
{supportDir}, other value types, System keys, malformed scripts), the limits, and gog_script_load/apply on real folders
(base and DLC scripts, names matched ignoring case, a file in the way, links not followed). Values used here are made up:
real scripts may carry product keys, which never reach logs."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
SRC = ['tests/gog_script_harness.c', 'src/gog_script.c', 'src/gog_json.c', 'src/runtime_prospero.c', 'src/app_paths.c',
       'src/storage_targets.c', 'src/i18n.c', 'src/i18n_plural.c', 'src/memory_budget.c']
APP = 'Z:\\mnt\\usb0\\ps5pcgamelauncher\\games\\gog-28'


def reg(subkey, name=None, data=None, kind=None, root='HKEY_LOCAL_MACHINE', langs=('*',), **extra):
    args = {'root': root, 'subkey': subkey, **extra}
    if name is not None: args['valueName'] = name
    if data is not None: args['valueData'] = data
    if kind is not None: args['valueType'] = kind
    return {'install': {'action': 'setRegistry', 'arguments': args}, 'languages': list(langs), 'name': 'registryKey'}


def folder(target, source=None, langs=('*',)):
    args = {'target': target, 'type': 'folder'}
    if source is not None: args['source'] = source
    return {'install': {'action': 'supportData', 'arguments': args}, 'languages': list(langs), 'name': 'createFolder'}


def script(*actions, product=1, indent=4):
    return json.dumps({'actions': list(actions), 'productId': str(product)}, indent=indent)


class GogScriptTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); cls.work = Path(cls.tmp.name); cls.exe = cls.work / 'gog_script_asan'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined', '-I', 'src', *SRC, '-o', str(cls.exe)], check=True, cwd=ROOT, stdin=subprocess.DEVNULL)
        cls.n = 0

    @classmethod
    def tearDownClass(cls): cls.tmp.cleanup()

    def plan(self, *texts, lang='pl-PL', app=APP):
        files = []
        for t in texts:
            type(self).n += 1; f = self.work / f's{self.n}.script'; f.write_text(t, encoding='utf-8'); files.append(str(f))
        r = subprocess.run([str(self.exe), 'plan', lang, app, *files], capture_output=True, text=True, env=ENV, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr[-3000:])
        head, _, rest = r.stdout.partition('\n')
        report = dict(kv.split('=') for kv in head.split())
        frag, _, tail = rest.partition('\n--\n')
        user = [l[2:].split('|') for l in tail.splitlines() if l.startswith('U ')]
        folders = [tuple(l[2:].split(' ', 1)) for l in tail.splitlines() if l.startswith('F ')]
        return {k: int(v) for k, v in report.items()}, frag, user, folders

    def test_call_of_juarez_keys_in_both_views(self):
        r, frag, user, folders = self.plan(script(
            {'install': {'action': 'savePath', 'arguments': {'savePath': '{userdocs}/call of juarez', 'type': 'folder'}}, 'languages': ['*']},
            reg('Software\\Techland\\CallOfJuarez\\Keys', deleteSubkeys=True, saveGameData=True),
            reg('Software\\Techland\\CallOfJuarez', 'SerialNumber', 'AAAAA-BBBBB-CCCCC-DDDDD-EEEEE', 'string', deleteSubkeys=True),
            reg('Software\\Techland\\CallOfJuarez', 'DestinationDir', '{app}', 'string'),
            reg('Software\\Techland\\CallOfJuarez', 'WriteDir', 'Call of Juarez\\', 'string'),
            reg('Software\\Techland\\CallOfJuarez', 'FreeDiskSpaceWarningText', 'Out of disk space - volume: %s; "quoted"', 'string')))
        self.assertEqual((r['rc'], r['scripts'], r['values'], r['user'], r['folders'], r['skipped'], r['unsupported']), (0, 1, 4, 0, 0, 0, 1))
        app = APP.replace('\\', '\\\\')
        view = ('[Software\\\\Techland\\\\CallOfJuarez] 1700000000\n'
                f'"DestinationDir"="{app}"\n'
                '"FreeDiskSpaceWarningText"="Out of disk space - volume: %s; \\"quoted\\""\n'
                '"SerialNumber"="AAAAA-BBBBB-CCCCC-DDDDD-EEEEE"\n'
                '"WriteDir"="Call of Juarez\\\\"\n'
                '\n[Software\\\\Techland\\\\CallOfJuarez\\\\Keys] 1700000000\n')
        self.assertEqual(frag, '\n' + view + '\n' + view.replace('[Software\\\\', '[Software\\\\Wow6432Node\\\\'))
        self.assertEqual((user, folders), ([], []))

    def test_gunslinger_folders_and_writedir(self):
        r, frag, user, folders = self.plan(script(
            {'install': {'action': 'savePath', 'arguments': {'savePath': '{localappdata}/Techland/COJGunslinger', 'type': 'folder'}}, 'languages': ['*']},
            folder('{localappdata}/Techland/COJGunslinger/out/save'), folder('{localappdata}/Techland/COJGunslinger/out/profiles'),
            folder('{localappdata}\\Techland\\cojgunslinger\\OUT\\save'),   # the same folder again, spelled otherwise
            reg('Software\\Techland\\cojgunslinger', deleteSubkeys=True),
            reg('Software\\Techland\\cojgunslinger', 'writedir', 'Techland\\CoJGunslinger', 'string')))
        self.assertEqual((r['values'], r['folders'], r['skipped'], r['unsupported']), (1, 2, 0, 1))
        self.assertEqual(folders, [('1', 'users/prospero/AppData/Local/Techland/COJGunslinger/out/save'),
                                   ('1', 'users/prospero/AppData/Local/Techland/COJGunslinger/out/profiles')])
        self.assertIn('[Software\\\\Wow6432Node\\\\Techland\\\\cojgunslinger] 1700000000\n"writedir"="Techland\\\\CoJGunslinger"\n', frag)

    def test_languages_filter(self):
        acts = [reg('Software\\L', 'star', 'x'), reg('Software\\L', 'neutral', 'x', langs=('Neutral',)), reg('Software\\L', 'exact', 'x', langs=('pl-PL',)),
                reg('Software\\L', 'primary', 'x', langs=('PL',)), reg('Software\\L', 'german', 'x', langs=('de-DE',)),
                reg('Software\\L', 'none', 'x', langs=()), {**reg('Software\\L', 'nolist', 'x')}]
        del acts[-1]['languages']
        _, frag, _, _ = self.plan(script(*acts))
        names = [l.split('"')[1] for l in frag.split('[Software\\\\Wow6432Node')[0].splitlines() if l.startswith('"')]
        self.assertEqual(names, ['exact', 'neutral', 'nolist', 'primary', 'star'])
        _, frag, _, _ = self.plan(script(*acts), lang='')   # no installed language: only the neutral ones
        self.assertEqual([l.split('"')[1] for l in frag.split('[Software\\\\Wow6432Node')[0].splitlines() if l.startswith('"')], ['neutral', 'nolist', 'star'])

    def test_value_kinds_placeholders_and_escapes(self):
        r, frag, user, folders = self.plan(script(
            reg('Software\\V', 'dw', 7, 'dword'), reg('Software\\V', 'hex', '0x0409', 'dword'), reg('Software\\V', 'neg', '-1', 'DWORD'),
            reg('Software\\V', 'exp', '%WINDIR%\\x', 'expandString'), reg('Software\\V', 'docs', '{userdocs}\\Saves'),
            reg('Software\\V', 'guid', '{6A1B4E2C-0000-4000-8000-000000000001}'), reg('Software\\V', 'pl', 'Zażółć'),
            reg('Software\\V', 'emoji', '\U0001F600'), reg('Software\\V', '', 'default'),
            reg('Software\\V', 'unknown', '{supportDir}\\a'), reg('Software\\V', 'bin', '00ff', 'binary'), reg('Software\\V', 'bad', 'x', 'dword'),
            reg('Software\\V', 'ctl', 'a\nb'), reg('System\\CurrentControlSet\\X', 'no', '1'), reg('Software\\V', 'other', '1', root='HKEY_USERS'),
            reg('Software\\V\\', 'trail', '1'), reg('Software\\\\V', 'double', '1'), reg('Software\\V', 'dw', 8, 'dword')))
        self.assertEqual((r['values'], r['skipped']), (9, 8))
        first = frag.split('[Software\\\\Wow6432Node')[0]
        for line in ['@="default"', '"docs"="C:\\\\users\\\\prospero\\\\Documents\\\\Saves"', '"dw"=dword:00000008', '"emoji"="\\xd83d\\xde00"',
                     '"exp"=str(2):"%WINDIR%\\\\x"', '"guid"="{6A1B4E2C-0000-4000-8000-000000000001}"', '"hex"=dword:00000409',
                     '"neg"=dword:ffffffff', '"pl"="Za\\x017c\\x00f3\\x0142\\x0107"']:
            self.assertIn('\n' + line + '\n', first)
        self.assertNotIn('System', frag)

    def test_hkcu_values(self):
        r, frag, user, _ = self.plan(script(
            reg('Software\\Game', 'Path', '{app}', root='HKEY_CURRENT_USER'), reg('Software\\Game', '', 'd', root='HKCU'),
            reg('Software\\Game\\Empty', root='HKCU'), reg('Software\\Game', 'q"x', 'y', root='HKCU'), reg('Software\\Game', 'a=b', 'y', root='HKCU')))
        self.assertEqual((r['values'], r['user'], r['skipped']), (0, 2, 2))
        self.assertEqual(frag, '')
        self.assertEqual(user, [['Software\\\\Game', '@', '"d"'], ['Software\\\\Game', 'Path', '"' + APP.replace('\\', '\\\\') + '"'],
                                ['Software\\\\Game\\\\Empty', '-', '-']])

    def test_folders_skipped_and_unsupported(self):
        r, _, _, folders = self.plan(script(
            folder('{app}/saves'), folder('{savedgames}\\My Game'), folder('{commonappdata}/Studio/Shared'),
            folder('{supportDir}/x'), folder('{app}/../escape'), folder('{app}/a:b'), folder('{localappdata}'), folder('C:/abs'),
            folder('{app}/x', source='{supportDir}/app/x'),
            {'install': {'action': 'supportData', 'arguments': {'target': '{app}/f.txt', 'type': 'file'}}, 'languages': ['*']},
            {'install': {'action': 'Execute', 'arguments': {'executable': '{app}/setup.exe'}}, 'languages': ['*']},
            {'uninstall': {'action': 'setRegistry', 'arguments': {'root': 'HKEY_LOCAL_MACHINE', 'subkey': 'Software\\U'}}, 'languages': ['*']}))
        self.assertEqual(folders, [('0', 'saves'), ('1', 'users/prospero/Saved Games/My Game'), ('1', 'ProgramData/Studio/Shared')])
        self.assertEqual((r['skipped'], r['unsupported']), (6, 2))

    def test_malformed_script_skipped_later_wins(self):
        r, frag, _, _ = self.plan('{not json', script(reg('Software\\W', 'v', 'first')), '[1,2]', script(reg('Software\\W', 'v', 'second')))
        self.assertEqual((r['rc'], r['scripts'], r['skipped'], r['values']), (0, 2, 2, 1))
        self.assertIn('"v"="second"', frag); self.assertNotIn('first', frag)

    def test_limits(self):
        r, _, _, _ = self.plan(script(*[reg('Software\\M', f'v{i}', 'x') for i in range(1025)], indent=None))
        self.assertEqual((r['rc'], r['errno']), (-1, 7))   # E2BIG: more actions than GOG_SCRIPT_ACTIONS
        r, frag, _, _ = self.plan(script(*[reg('Software\\M', f'v{i}', 'x') for i in range(300)]))
        self.assertEqual((r['rc'], r['values'], r['skipped']), (0, 256, 44))
        r, _, _, folders = self.plan(script(*[folder(f'{{app}}/f{i}') for i in range(40)]))
        self.assertEqual((len(folders), r['skipped']), (32, 8))
        r, _, _, _ = self.plan(script(folder('{app}/' + '/'.join(['d'] * 17))))
        self.assertEqual(r['skipped'], 1)

    def apply(self, game, prefix, *products, lang='pl-PL'):
        r = subprocess.run([str(self.exe), 'apply', str(game), str(prefix), lang, APP, *map(str, products)], capture_output=True, text=True, env=ENV, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr[-3000:]); out = json.loads(r.stdout); self.assertEqual(out['memory'], 0); return out

    def test_load_and_apply(self):
        with tempfile.TemporaryDirectory() as d:
            game, prefix = Path(d) / 'game', Path(d) / 'prefix'; game.mkdir()
            local = prefix / 'drive_c/users/prospero/AppData/Local'; local.mkdir(parents=True); (local / 'techland').mkdir()
            (prefix / 'system.reg').write_text('WINE REGISTRY Version 2\n;; All keys relative to \\\\Machine\n\n#arch=win64\n')
            self.assertEqual(self.apply(game, prefix, 11)['rc'], 1)   # no script
            (game / 'goggame-11.script').write_text(script(folder('{localappdata}/Techland/COJGunslinger/out/save'), folder('{app}/out/check'),
                                                           reg('Software\\T', 'w', 'x'), reg('Software\\T', 'Path', '{app}', root='HKEY_CURRENT_USER')))
            (game / 'goggame-12.script').write_text(script(folder('{localappdata}/Blocked/inner'), reg('Software\\D', 'dlc', '1')))
            (local / 'Blocked').write_text('a file in the way')
            os.symlink(game / 'goggame-12.script', game / 'goggame-13.script')   # a link is not read
            out = self.apply(game, prefix, 11, 12, 13)
            self.assertEqual((out['rc'], out['folders'], out['values'], out['user'], out['made']), (0, 3, 2, 1, 2))
            self.assertEqual((out['apply'], out['apply_errno']), (-1, 20))   # ENOTDIR: the file in the way, the rest done
            self.assertTrue((local / 'techland/COJGunslinger/out/save').is_dir()); self.assertNotIn('Techland', os.listdir(local))   # the existing spelling
            self.assertTrue((game / 'out/check').is_dir())
            self.assertIn('[Software\\\\T]', (prefix / 'user.reg').read_text())
            self.assertIn('"Path"="Z:\\\\mnt\\\\usb0', (prefix / 'user.reg').read_text())
            out = self.apply(game, prefix, 11)
            self.assertEqual((out['made'], out['apply']), (0, 0))   # all there already


if __name__ == '__main__':
    unittest.main()
