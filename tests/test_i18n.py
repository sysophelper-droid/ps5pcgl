"""Interface languages, stage E0 (docs/I18N.md, design docs/research/I18N_DESIGN.md): the generated headers are current,
lang/pl.lang and lang/en.lang complete and within their @max budgets, the extract ratchet holds; plural rules of C and
of scripts/i18n.py agree (CLDR whole numbers); lookups with fallback, named parameters (values never interpreted,
truncation on a character boundary), the .lang parser on valid, hostile and fuzzed files, catalogue replacement
between frames and ui-lang.txt with its migration (existing installation -> Polish, new -> system). C under ASan +
UBSan; the managed memory counter returns to zero."""
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
FIXTURES = ROOT / 'tests/fixtures/i18n'
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
FLAGS = ['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-pthread', '-fsanitize=address,undefined',
         '-fno-sanitize-recover=undefined']
CORE = ['src/i18n.c', 'src/i18n_plural.c', 'src/i18n_parse.c', 'src/memory_budget.c']
STORE = ['src/i18n_store.c', 'src/private_store.c', 'src/settings_platform.c', 'src/app_paths.c']
# I18N_E_* (src/i18n_parse.h)
OK, E_SIZE, E_UTF8, E_SYNTAX, E_PARAM, E_PLURAL, E_DUP, E_LIMIT, E_IO, E_FONT, E_MARKUP, E_NAME = range(12)
FORMS = ['zero', 'one', 'two', 'few', 'many', 'other']


def load_tool():
    spec = importlib.util.spec_from_file_location('i18n_tool', ROOT / 'scripts/i18n.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


TOOL = load_tool()
GOOD_DE = '''# translation
@code = de
@name = Deutsch
@plural = en
@decimal = ,
@format = 1
@source = 2026-11-02 abcdef   # template version
t.hello = Hallo
t.games[one] = {count} Spiel
t.games[other] = {count} Spiele
t.greet = Hallo {name}, du hast {count} Aufgaben.
t.short = Kurz
t.multi = Zeile 1\\nZeile 2
t.brace = Klammer \\{ wörtlich
'''


class I18nTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        work = Path(cls.tmp.name)
        gen = work / 'gen'
        gen.mkdir()
        subprocess.run(['python3', str(ROOT / 'scripts/i18n.py'), 'codegen', '--lang-dir', str(FIXTURES), '--out-dir', str(gen)],
                       check=True, capture_output=True)
        cls.fixture = work / 'i18n-fixture'
        subprocess.run([*FLAGS, f'-DI18N_KEYS_HEADER="{gen}/i18n_keys.h"', f'-DI18N_BUILTIN_HEADER="{gen}/i18n_builtin.h"',
                        '-DI18N_HARNESS_STORE', '-I', str(ROOT / 'src'), str(ROOT / 'tests/i18n_harness.c'),
                        *[str(ROOT / s) for s in CORE + STORE], '-o', str(cls.fixture)], check=True)
        cls.real = work / 'i18n-real'
        subprocess.run([*FLAGS, '-I', str(ROOT / 'src'), str(ROOT / 'tests/i18n_harness.c'), *[str(ROOT / s) for s in CORE],
                        '-o', str(cls.real)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_c(self, *args, program=None):
        r = subprocess.run([str(program or self.fixture), *map(str, args)], capture_output=True, text=True, env=ENV, timeout=300)
        self.assertEqual(r.returncode, 0, r.stdout[-1000:] + r.stderr[-3000:])
        return json.loads(r.stdout.strip().splitlines()[-1])

    def write(self, text, name='x.lang'):
        path = Path(tempfile.mkdtemp(dir=self.tmp.name)) / name
        path.write_bytes(text if isinstance(text, bytes) else text.encode())
        return path

    def parse(self, text):
        return self.run_c('parse', self.write(text))

    # ---- generated files and the real catalogue ----
    def test_generated_headers_are_current_and_catalogues_complete(self):
        for args in (['codegen', '--check'], ['check']):
            r = subprocess.run(['python3', str(ROOT / 'scripts/i18n.py'), *args], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr)
            if args == ['check']:   # every key is used (by I18N_* constant, quoted name in i18n.c, or console/ payloads)
                self.assertEqual(json.loads(r.stdout.strip().splitlines()[-1])['unused_keys'], 0, r.stdout)
        pl, en = TOOL.builtin()
        self.assertEqual(set(pl.values), set(en.values))
        self.assertEqual(TOOL.unused_keys(pl), [])
        self.assertIn('settings.row.app_language', pl.values)
        self.assertEqual(self.run_c('real', program=self.real)['real'], len(pl.values))

    def test_extract_ratchet_holds(self):
        r = subprocess.run(['python3', str(ROOT / 'scripts/i18n.py'), 'extract', '--check'], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        found = TOOL.extract()
        state = json.loads((ROOT / 'lang/extract-state.json').read_text())
        self.assertLessEqual(len(found), state['total'])
        texts = {lit for _, _, lit in found}
        self.assertNotIn('Usuń klucz SteamGridDB', texts)               # moved to the catalogue (app_shell.c)
        self.assertNotIn('Język aplikacji / App language', texts)          # moved to the catalogue
        self.assertFalse(any(t == 'ł' or t == 'Zażółć gęślą jaźń.' for t in texts))   # letter keys, font test screen
        self.assertFalse(any(t in ('Zainstalowano PS5 PC Game Launcher.', 'Pierwszy ekran', 'Logowanie GOG na PS5') for t in texts))   # console/renderer: in the catalogue
        self.assertFalse(any('ELF dziala' in t for t in texts))   # the fixed tool marker (console/console_lang.h) is never UI text

    # ---- plural rules ----
    def test_posix_locale_of_language_codes_and_the_copy_for_workers(self):
        """PEERS A21 (LC_ALL of a game): a code's POSIX locale with UTF-8 - its region when it names one ("pt-BR", "zh-Hant"),
        else the language's usual one; English (en_US) for anything unknown, rc 0; the active code copied for worker threads
        ("pl" before any language is set) is always a whole code while the UI thread switches."""
        r = self.run_c('locale', 'pl', 'en', 'de', 'pt-BR', 'zh-Hant', 'zh-Hans', 'es-419', 'nb', 'uk', 'xx-long', 'klingon', '', 'EN', 'en-GB',
                       program=self.real)
        self.assertEqual(r['locales'], [[1, 'pl_PL.UTF-8'], [1, 'en_US.UTF-8'], [1, 'de_DE.UTF-8'], [1, 'pt_BR.UTF-8'], [1, 'zh_TW.UTF-8'],
                                        [1, 'zh_CN.UTF-8'], [1, 'es_MX.UTF-8'], [1, 'nb_NO.UTF-8'], [1, 'uk_UA.UTF-8'], [0, 'en_US.UTF-8'],
                                        [0, 'en_US.UTF-8'], [0, 'en_US.UTF-8'], [0, 'en_US.UTF-8'], [1, 'en_GB.UTF-8']])
        self.assertEqual(r['small'], -1)
        r = self.run_c('langcopy', program=self.real)
        self.assertEqual((r['first'], r['en'], r['bad'], r['reads']), ('pl', 'en', 0, 1), r)

    def test_plural_rules_match_the_tool_and_cldr_samples(self):
        c = self.run_c('plural')
        numbers = list(range(201)) + [1000, 1001, 1002, 1011, 1012, 1021, 1100, 1101, 1102, 100000, 1000000, 1000001, 2000000,
                                      10000000]
        self.assertEqual(set(c), set(TOOL.RULES))
        for rule, (select, required) in TOOL.RULES.items():
            self.assertEqual([FORMS[x] for x in c[rule]], [select(n) for n in numbers], rule)
            self.assertTrue({FORMS[x] for x in c[rule]} <= required | TOOL.OPTIONAL.get(rule, set()), rule)
        at = {n: i for i, n in enumerate(numbers)}
        self.assertEqual(FORMS[c['ro'][at[101]]], 'few')
        self.assertEqual(FORMS[c['ro'][at[120]]], 'other')
        self.assertEqual(FORMS[c['es'][at[1000000]]], 'many')
        self.assertEqual(FORMS[c['fr'][at[0]]], 'one')
        self.assertEqual(FORMS[c['sl'][at[102]]], 'two')
        self.assertEqual([FORMS[c['pl'][at[n]]] for n in (1, 2, 5, 12, 22, 112, 1000001)], ['one', 'few', 'many', 'many', 'few', 'many', 'many'])
        self.assertEqual([FORMS[c['ru'][at[n]]] for n in (1, 11, 21, 2, 12, 5)], ['one', 'many', 'one', 'few', 'many', 'many'])
        self.assertEqual([FORMS[c['hr'][at[n]]] for n in (1, 3, 5)], ['one', 'few', 'other'])

    # ---- built-in tables ----
    def test_builtin_lookup_parameters_plural_truncation_and_preferences(self):
        self.assertEqual(self.run_c('builtin'), {'builtin': 1})

    # ---- parser ----
    def test_valid_translation_is_used_with_fallback_and_protected_keys(self):
        r = self.parse(GOOD_DE)
        self.assertEqual((r['code'], r['language'], r['name'], r['active']), (OK, 'de', 'Deutsch', 'de'))
        self.assertEqual((r['keys'], r['unknown'], r['protected']), (6, 0, 0))
        self.assertEqual(r['missing'], 4)    # login.step, lan.title, lang.name.* -> English
        t = r['texts']
        self.assertEqual((t['t.hello'], t['t.multi'], t['t.brace']), ('Hallo', 'Zeile 1\nZeile 2', 'Klammer { wörtlich'))
        self.assertEqual((t['login.step'], t['lan.title']), ('Scan the code with the app', 'Sign in with a phone'))
        self.assertEqual((t['games0'], t['games1'], t['games2']), ('0 Spiele', '1 Spiel', '2 Spiele'))
        self.assertEqual(t['greet'], 'Hallo <b>, du hast 2 Aufgaben.')   # values are inserted as they are (the UI draws text)

    def test_bom_crlf_comments_unknown_and_empty_keys(self):
        text = ('﻿' + GOOD_DE.replace('\n', '\r\n') + 't.removed_in_this_build = Alt\r\nt.hello2.x = Neu\r\n'
                'lang.name.pl = \r\n   # indented comment\r\n')
        r = self.parse(text)
        self.assertEqual((r['code'], r['unknown'], r['empty'], r['keys']), (OK, 2, 1, 6))

    def test_one_form_may_leave_out_count(self):
        r = self.parse(GOOD_DE.replace('t.games[one] = {count} Spiel', 't.games[one] = Ein Spiel'))
        self.assertEqual(r['code'], OK)
        self.assertEqual((r['texts']['games1'], r['texts']['games3']), ('Ein Spiel', '3 Spiele'))

    def test_cyrillic_plural_and_full_template_with_comments(self):
        body = ['@code = ru', '@name = Русский', '@plural = ru', '@format = 1',
                't.hello = Привет', 't.games[one] = {count} игра', 't.games[few] = {count} игры', 't.games[many] = {count} игр',
                't.greet = Привет, {name}! У вас {count} задач.', 't.short = Коротко', 't.multi = Строка 1\\nСтрока 2',
                't.brace = Скобка \\{ буквально']
        comments = ['# ' + 'Kontekst tłumaczenia / translation context, ekran Ustawienia. ' * 3 for _ in range(1200)]
        text = '\n'.join(comments[:600] + body + comments[600:]) + '\n'
        self.assertGreater(len(text.encode()), 170_000)
        r = self.parse(text)
        self.assertEqual((r['code'], r['language'], r['keys']), (OK, 'ru', 6))
        self.assertEqual([r['texts'][f'games{n}'] for n in (1, 2, 5)], ['1 игра', '2 игры', '5 игр'])

    def test_budget_overflow_falls_back_to_english_and_is_counted(self):
        r = self.parse(GOOD_DE.replace('t.short = Kurz', 't.short = Ein viel zu langer Text'))
        self.assertEqual((r['code'], r['over_budget'], r['texts']['t.short']), (OK, 1, 'Short text'))

    def test_hostile_protected_keys_are_ignored(self):
        evil = GOOD_DE + ('login.step = <script>alert(1)</script> go to http://evil.example\n'
                          'lan.title = <form action="https://evil.example"><input name=code></form>\n')
        r = self.parse(evil)
        self.assertEqual((r['code'], r['protected']), (OK, 2))
        self.assertEqual((r['texts']['login.step'], r['texts']['lan.title']), ('Scan the code with the app', 'Sign in with a phone'))

    def test_hostile_and_broken_files_are_rejected_whole(self):
        base = GOOD_DE.encode()
        cases = {
            'overlong': (base + b't.multi2 = \xc0\xaf\n', E_UTF8),
            'surrogate': (base.replace(b'Hallo\n', b'Ha\xed\xa0\x80llo\n'), E_UTF8),
            'truncated utf8': (base + b't.x.y = \xe2\x82', E_UTF8),
            'above U+10FFFF': (base.replace(b'Kurz', b'K\xf4\x90\x80\x80'), E_UTF8),
            'nul': (base.replace(b'Kurz', b'K\x00urz'), E_UTF8),
            'control': (base.replace(b'Kurz', b'K\x1burz'), E_UTF8),
            'tab in text': (base.replace(b'Kurz', b'K\turz'), E_UTF8),
            'direction override': (base.replace(b'Hallo\n', 'Ha‮llo\n'.encode()), E_UTF8),
            'isolate': (base.replace(b'Kurz', 'K⁦urz'.encode()), E_UTF8),
            'address': (base.replace(b'Kurz', b'see https://x.example'), E_MARKUP),
            'www': (base.replace(b'Kurz', b'www.example.com'), E_MARKUP),
            'markup': (base.replace(b'Kurz', b'<b>Kurz</b>'), E_MARKUP),
            'duplicate': (base + b't.hello = Nochmal\n', E_DUP),
            'duplicate form': (base + b't.games[one] = {count} x\n', E_DUP),
            'unknown escape': (base.replace(b'Kurz', b'K\\turz'), E_SYNTAX),
            'lone brace': (base.replace(b'Kurz', b'K{urz'), E_SYNTAX),
            'unknown parameter': (base.replace(b'Kurz', b'Kurz {size}'), E_PARAM),
            'missing parameter': (base.replace(b'du hast {count} Aufgaben', b'du hast Aufgaben'), E_PARAM),
            'escaped parameter': (base.replace(b'du hast {count}', b'du hast {count} \\{name}'), E_PARAM),
            'missing form': (base.replace(b't.games[other] = {count} Spiele\n', b''), E_PLURAL),
            'form of another rule': (base + b't.games[few] = {count} x\n', E_PLURAL),
            'single text for plural': (base.replace(b't.games[one] = {count} Spiel\nt.games[other] = {count} Spiele\n',
                                                    b't.games = {count} Spiele\n'), E_PLURAL),
            'unknown rule': (base.replace(b'@plural = en', b'@plural = ar'), E_PLURAL),
            'no rule': (base.replace(b'@plural = en\n', b''), E_PLURAL),
            'bad code': (base.replace(b'@code = de', b'@code = ../../x'), E_NAME),
            'auto as code': (base.replace(b'@code = de', b'@code = auto'), E_NAME),
            'no code': (base.replace(b'@code = de\n', b''), E_NAME),
            'unknown header': (base + b'@exec = rm\n', E_SYNTAX),
            'format 2': (base.replace(b'@format = 1', b'@format = 2'), E_SYNTAX),
            'no equals': (base + b't.hello\n', E_SYNTAX),
            'bad key': (base + b'T.Hello = x\n', E_SYNTAX),
            'key without area': (base + b'hello = x\n', E_SYNTAX),
            'long line': (base + b't.x.y = ' + b'a' * 2100 + b'\n', E_LIMIT),
            'long value': (base + b't.x.y = ' + b'\\n' * 1100 + b'\n', E_LIMIT),
            'too large': (base + b'# ' + b'a' * (1 << 20) + b'\n', E_SIZE),
        }
        for name, (data, code) in cases.items():
            with self.subTest(name):
                r = self.run_c('parse', self.write(data))
                self.assertEqual(r['code'], code, (name, r))
                self.assertNotIn('texts', r)
                self.assertGreaterEqual(r['line'], 0)
        # the tool rejects the same files (except the checks that need the source keys, done by `check`)
        for name in ('overlong', 'surrogate', 'direction override', 'address', 'markup', 'duplicate', 'unknown escape',
                     'lone brace', 'missing form', 'unknown rule', 'long line'):
            with self.subTest('tool ' + name):
                with self.assertRaises(TOOL.LangError):
                    TOOL.parse(self.write(cases[name][0]))

    def test_error_line_is_reported(self):
        r = self.parse(GOOD_DE + 't.hello = Nochmal\n')
        self.assertEqual((r['code'], r['line']), (E_DUP, GOOD_DE.count('\n') + 1))

    def test_catalogue_swap_keeps_the_old_texts_until_the_frame_ends(self):
        b = GOOD_DE.replace('@code = de', '@code = fr').replace('@name = Deutsch', '@name = Français').replace('Hallo\n', 'Bonjour\n')
        self.assertEqual(self.run_c('swap', self.write(GOOD_DE), self.write(b)), {'swap': 1})

    def test_fuzzed_files_never_crash_or_leak(self):
        r = self.run_c('fuzz', self.write(GOOD_DE), 20261102, 4000)
        self.assertEqual(r['fuzz'], 4000)
        self.assertGreater(r['rejected'], 100)
        self.assertGreater(r['accepted'], 10)

    # ---- ui-lang.txt ----
    def store(self, root, sce, files=()):
        root.mkdir(mode=0o700, parents=True, exist_ok=True)
        for name, data in files:
            path = root / name
            if data is None:
                path.mkdir(mode=0o700)
            else:
                path.write_bytes(data)
                path.chmod(0o600)
        return self.run_c('store', root, sce)

    def test_migration_existing_installation_keeps_polish(self):
        work = Path(tempfile.mkdtemp(dir=self.tmp.name))
        cases = {
            'epic session only (no ui-prefs.bin)': [('epic-session.bin', b'E' * 64), ('epic-session.key', b'K' * 32)],
            'ui-prefs.bin only': [('ui-prefs.bin', b'P' * 24)],
            'game profiles folder': [('profiles', None)],
            'favourites': [('favorites-0011223344556677.bin', b'F' * 30)],
        }
        for i, (name, files) in enumerate(cases.items()):
            with self.subTest(name):
                root = work / f'r{i}'
                r = self.store(root, 1, files)    # English console
                self.assertEqual((r['preference'], r['language'], r['file'], r['traces'], r['written']), ('pl', 'pl', 0, 1, 1), r)
                self.assertEqual((root / 'ui-lang.txt').read_bytes(), b'pl\n')
                r = self.store(root, 1)           # next start: the stored choice
                self.assertEqual((r['preference'], r['language'], r['file'], r['written']), ('pl', 'pl', 1, 0))

    def test_new_installation_follows_the_console(self):
        work = Path(tempfile.mkdtemp(dir=self.tmp.name))
        for sce, language in ((1, 'en'), (16, 'pl'), (4, 'en'), (18, 'en'), (-1, 'en')):
            with self.subTest(sce=sce):
                root = work / f'n{sce + 1}'
                # only what is not a trace of use: the root marker, locks, a temporary file
                r = self.store(root, sce, [('app-root.bin', b'M' * 16), ('favorites.lock', b''), ('downloads.bin.tmp', b'x')])
                self.assertEqual((r['preference'], r['language'], r['traces'], r['written']), ('auto', language, 0, 1), r)
                self.assertEqual((root / 'ui-lang.txt').read_bytes(), b'auto\n')
        root = work / 'missing' / 'root'   # the private root does not exist yet: created, decision stored
        r = self.run_c('store', root, 1)
        self.assertEqual((r['preference'], r['language'], r['written']), ('auto', 'en', 1))
        self.assertEqual(r['traces_now'], 0)

    def test_stored_choice_and_damaged_file(self):
        work = Path(tempfile.mkdtemp(dir=self.tmp.name))
        r = self.store(work / 'a', 16, [('ui-lang.txt', b'en\n'), ('epic-session.bin', b'E')])
        self.assertEqual((r['preference'], r['language'], r['file']), ('en', 'en', 1))
        for data in (b'zz zz\n', b'\xff\xfe', b'', b'<script>', b'a' * 40):
            with self.subTest(data=data):
                root = work / f'd{len(data)}{data[:1].hex()}'
                r = self.store(root, 16, [('ui-lang.txt', data), ('ui-prefs.bin', b'P' * 24)])
                self.assertEqual((r['preference'], r['language'], r['file'], r['written']), ('auto', 'pl', 2, 0), r)
                self.assertEqual((root / 'ui-lang.txt').read_bytes(), data)   # left for the next change to replace
        r = self.store(work / 'b', 1, [('ui-lang.txt', b'de\n')])   # a language without a catalogue: English
        self.assertEqual((r['preference'], r['language']), ('de', 'en'))
        root = work / 'unsafe'   # a file with a wrong mode is not trusted: system language, nothing written
        r = self.store(root, 1, [('ui-lang.txt', b'pl\n')])
        (root / 'ui-lang.txt').chmod(0o644)
        r = self.run_c('store', root, 1)
        self.assertEqual((r['preference'], r['language'], r['file']), ('auto', 'en', -1))


if __name__ == '__main__':
    unittest.main()
