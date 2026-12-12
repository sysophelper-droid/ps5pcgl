"""The Registry section of Steam install scripts into the prefix (src/install_script.c, docs/GAME_LAUNCH.md step 7):
Fallout: New Vegas's launcher needs HKLM\\SOFTWARE\\Bethesda Softworks\\FalloutNV "Installed Path" (from Playden).
HKLM\\Software values in both registry views, %INSTALLDIR% replaced, strings escaped, dwords; another %TOKEN%, HKCU and
other value kinds skipped; merged once (runtime_prefix_registry's stamp)."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
SRC = ['tests/install_script_harness.c', 'src/install_script.c', 'src/runtime_prospero.c', 'src/app_paths.c', 'src/steam_vdf.c',
       'src/steam_wire.c', 'src/steam_artwork.c', 'src/memory_budget.c']
DIR = 'Z:\\data\\ps5pcgamelauncher\\games\\steam-22380'
FNV = r'''"InstallScript"
{
	"Registry"
	{
		"HKEY_LOCAL_MACHINE\\Software\\Bethesda Softworks\\FalloutNV"
		{
			"string"
			{
				"Installed Path"		"%INSTALLDIR%\\"
				"Quoted"		"say \"hi\""
				"Other"		"%USER_MYDOCS%"
			}
			"dword"
			{
				"Language"		"0x0409"
			}
			"binary" { "Blob" "00" }
		}
		"HKEY_CURRENT_USER\\Software\\Example" { "string" { "a" "b" } }
	}
	"Run Process" { "DirectX" { "process 1" "%INSTALLDIR%\\DirectX\\DXSETUP.exe" } }
}
'''


class InstallScriptTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); cls.exe = Path(cls.tmp.name) / 'iscript'
        r = subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                            '-fno-sanitize-recover=undefined', '-DAPP_PATHS_TEST', '-I', str(ROOT / 'src'), *[str(ROOT / s) for s in SRC], '-o', str(cls.exe)],
                           capture_output=True, text=True)
        assert r.returncode == 0, r.stderr[-3000:]

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_tool(self, *args):
        r = subprocess.run([str(self.exe), *map(str, args)], capture_output=True, text=True, env=ENV, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr[-2000:])
        return r.stdout

    def test_fragment(self):
        f = Path(self.tmp.name) / 'installscript.vdf'; f.write_text(FNV)
        head, _, body = self.run_tool('fragment', DIR, f).partition('\n')
        self.assertEqual(head, '0 1 3 3')      # 3 values (path, quoted, dword); skipped: %USER_MYDOCS%, binary, HKCU
        expect = ('\n[Software\\\\Bethesda Softworks\\\\FalloutNV] 1700000000\n'
                  '"Installed Path"="Z:\\\\data\\\\ps5pcgamelauncher\\\\games\\\\steam-22380\\\\"\n'
                  '"Language"=dword:00000409\n"Quoted"="say \\"hi\\""\n')
        self.assertEqual(body, expect + expect.replace('[Software\\\\', '[Software\\\\Wow6432Node\\\\'))

    def test_steam_signature_block_after_the_script(self):
        """The Witcher: Enhanced Edition: Steam's scripts end with a second root object, "kvsignatures"; the whole script
        was refused and InstallFolder never reached the registry. The script before it counts."""
        f = Path(self.tmp.name) / 'installscript_witcher.vdf'
        f.write_text('"InstallScript"\n{\n\t"registry"\n\t{\n\t\t"HKEY_LOCAL_MACHINE\\\\SOFTWARE\\\\CD Projekt Red\\\\The Witcher"\n'
                     '\t\t{\n\t\t\t"string"\n\t\t\t{\n\t\t\t\t"InstallFolder"\t\t"%INSTALLDIR%"\n\t\t\t}\n\t\t}\n\t}\n}\n'
                     '"kvsignatures"\n{\n\t"InstallScript"\t\t"6d6d83ed"\n}\n')
        head, _, body = self.run_tool('fragment', DIR, f).partition('\n')
        self.assertEqual(head, '0 1 1 0')
        self.assertIn('[SOFTWARE\\\\CD Projekt Red\\\\The Witcher] 1700000000\n"InstallFolder"="Z:\\\\data', body)

    def test_apply_once(self):
        game = Path(tempfile.mkdtemp(dir=self.tmp.name)); prefix = game / 'pfx'; prefix.mkdir()
        hive = prefix / 'system.reg'; hive.write_text('WINE REGISTRY Version 2\n;; All keys relative to \\\\Machine\n\n[Software\\\\Wine] 1\n"a"="b"\n')
        r = json.loads(self.run_tool('apply', game, DIR, prefix)); self.assertEqual(r['rc'], 1)        # no script
        (game / 'installscript.vdf').write_text(FNV)
        r = json.loads(self.run_tool('apply', game, DIR, prefix))
        self.assertEqual((r['rc'], r['values'], r['memory']), (0, 3, 0), r)
        text = hive.read_text()
        self.assertIn('[Software\\\\Wow6432Node\\\\Bethesda Softworks\\\\FalloutNV] 1700000000\n"Installed Path"=', text)
        self.assertIn('[Software\\\\Wine] 1\n"a"="b"\n', text)
        self.assertEqual(json.loads(self.run_tool('apply', game, DIR, prefix))['rc'], 1)                 # once
        self.assertEqual(hive.read_text(), text)


    # ---- item 23c (PEERS_2026-11-16, idea from Playden install_script.cpp): language subkeys and duplicates ----
    FC3 = r""""InstallScript"
{
	"Registry"
	{
		"HKEY_LOCAL_MACHINE\\Software\\Ubisoft\\Far Cry 3"
		{
			"string"
			{
				"InstallDir"		"%INSTALLDIR%"
				"Language"		"plain"
				"english" { "Language" "English" "Only English" "e" }
				"polish" { "Language" "Polish" }
				"french" { "Language" "French" }
			}
			"dword"
			{
				"Version"		"1"
				"Version"		"2"
			}
		}
		"HKEY_LOCAL_MACHINE\\Software\\Ubisoft\\Far Cry 3"
		{
			"string" { "InstallDir" "%INSTALLDIR%\\second" }
		}
		"HKEY_LOCAL_MACHINE\\Software\\Ubisoft\\Other"
		{
			"string" { "english" { "Lang" "en" } "Name" "x" }
		}
	}
}
"""

    def fc3(self, language=None, files=None):
        files = files or [('installscript.vdf', self.FC3)]
        paths = []
        for name, text in files:
            f = Path(self.tmp.name) / name; f.write_text(text); paths.append(f)
        head, _, body = self.run_tool('fragment@' + language if language else 'fragment', DIR, *paths).partition('\n')
        rc, scripts, values, skipped = map(int, head.split())
        native = body.split('[Software\\\\Wow6432Node\\\\')[0]
        return rc, values, skipped, native, body

    def test_language_subkey_of_the_game_language_else_english(self):
        rc, values, _, native, body = self.fc3('polish')
        self.assertEqual(rc, 0)
        self.assertIn('"Language"="Polish"\n', native)
        self.assertNotIn('English', native); self.assertNotIn('"Only English"', native)   # Steam takes one language's subkey
        self.assertNotIn('French', body); self.assertNotIn('"plain"', native)               # a language's value replaces the plain one
        self.assertIn('[Software\\\\Ubisoft\\\\Other] 1700000000\n"Lang"="en"\n"Name"="x"\n', native)  # no polish subkey there: English
        rc, values, _, native, _ = self.fc3('german')                                          # the game has no German subkey
        self.assertIn('"Language"="English"\n', native); self.assertIn('"Only English"="e"\n', native)
        rc, _, _, native_default, _ = self.fc3(None)                                           # install_script_fragment: English
        self.assertEqual(native_default, native)
        rc, _, _, native_fr, _ = self.fc3('FRENCH')                                            # any case
        self.assertIn('"Language"="French"\n', native_fr)

    def test_duplicate_keys_and_values_give_one_value_deterministically(self):
        rc, values, _, native, body = self.fc3('english')
        fc3 = native.split('[Software\\\\Ubisoft\\\\Far Cry 3] 1700000000\n')[1].split('\n[')[0]
        self.assertEqual(fc3.count('"InstallDir"='), 1); self.assertEqual(fc3.count('"Version"='), 1)
        self.assertIn('"InstallDir"="Z:\\\\data\\\\ps5pcgamelauncher\\\\games\\\\steam-22380\\\\second"\n', fc3)   # the later one
        self.assertIn('"Version"=dword:00000002\n', fc3)
        self.assertEqual(native.count('[Software\\\\Ubisoft\\\\Far Cry 3]'), 1)
        self.assertEqual(values, 6)   # Far Cry 3: InstallDir, Language, Only English, Version; Other: Lang, Name
        self.assertEqual(body, self.fc3('english')[4])                                         # the same text every time
        # A "string" and a "dword" of one name: one value (a registry key holds one of a name), the later in the text.
        mixed = '"InstallScript" { "Registry" { "HKEY_LOCAL_MACHINE\\\\Software\\\\X" { "dword" { "A" "1" } "string" { "a" "s" } } } }'
        _, values, _, native, _ = self.fc3('english', [('installscript_mixed.vdf', mixed)])
        self.assertEqual((values, native.count('=')), (1, 1)); self.assertIn('"a"="s"', native)

    def test_several_scripts_in_file_name_order_the_later_wins(self):
        a = '"InstallScript" { "Registry" { "HKEY_LOCAL_MACHINE\\\\Software\\\\X" { "string" { "polish" { "V" "a-pl" } "W" "a" } } } }'
        b = '"InstallScript" { "Registry" { "HKEY_LOCAL_MACHINE\\\\Software\\\\X" { "string" { "V" "b" } } } }'
        _, values, _, native, _ = self.fc3('polish', [('installscript_a.vdf', a), ('installscript_b.vdf', b)])
        self.assertEqual(values, 2); self.assertIn('"V"="b"\n', native); self.assertIn('"W"="a"\n', native)
        # apply: the scripts are read in file-name order whatever readdir says; another language merges a new fragment.
        game = Path(tempfile.mkdtemp(dir=self.tmp.name)); prefix = game / 'pfx'; prefix.mkdir()
        hive = prefix / 'system.reg'; hive.write_text('WINE REGISTRY Version 2\n;; All keys relative to \\\\Machine\n\n[Software\\\\Wine] 1\n"a"="b"\n')
        (game / 'installscript_b.vdf').write_text(b); (game / 'installscript_a.vdf').write_text(a)
        (game / 'installscript.vdf').write_text(self.FC3)
        r = json.loads(self.run_tool('apply', game, DIR, prefix, 'polish'))
        self.assertEqual((r['rc'], r['memory']), (0, 0), r)
        text = hive.read_text()
        self.assertIn('"V"="b"\n', text); self.assertIn('"Language"="Polish"\n', text)
        self.assertEqual(json.loads(self.run_tool('apply', game, DIR, prefix, 'polish'))['rc'], 1)    # once
        self.assertEqual(json.loads(self.run_tool('apply', game, DIR, prefix, 'french'))['rc'], 0)    # language changed
        self.assertIn('"Language"="French"\n', hive.read_text()); self.assertNotIn('"Language"="Polish"', hive.read_text())


    def test_apply_takes_the_first_scripts_in_file_name_order(self):
        # Review of 23c: more scripts than INSTALL_SCRIPT_FILES (4) - the first four by file name, whatever order readdir
        # gives (created in reverse here), and of those the last by name wins; the fifth is not read.
        game = Path(tempfile.mkdtemp(dir=self.tmp.name)); prefix = game / 'pfx'; prefix.mkdir()
        hive = prefix / 'system.reg'; hive.write_text('WINE REGISTRY Version 2\n;; All keys relative to \\\\Machine\n\n[Software\\\\Wine] 1\n"a"="b"\n')
        for tag in 'edcba':
            (game / f'installscript_{tag}.vdf').write_text(
                '"InstallScript" { "Registry" { "HKEY_LOCAL_MACHINE\\\\Software\\\\X" { "string" { "V" "%s" "only_%s" "1" } } } }' % (tag, tag))
        r = json.loads(self.run_tool('apply', game, DIR, prefix, 'english'))
        self.assertEqual((r['rc'], r['memory'], r['values']), (0, 0, 5), r)
        text = hive.read_text()
        self.assertIn('"V"="d"\n', text); self.assertNotIn('"only_e"', text)
        for tag in 'abcd': self.assertIn('"only_%s"="1"\n' % tag, text)


if __name__ == '__main__':
    unittest.main()
