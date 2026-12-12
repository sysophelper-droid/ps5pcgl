"""A hard GC heap limit for .NET 7+ games with their own CoreCLR (src/dotnet_heap.c, docs/GAME_LAUNCH.md step 5b): .NET
reserves 256 GiB for its GC regions, which the console refuses (Slay the Spire 2, from Playden). The plain layouts the SDK
writes get "System.GC.HeapHardLimit"; a limit already there, other layouts and folders without coreclr.dll are left alone."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
LIMIT = 2 << 30


class DotnetHeapTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); cls.exe = Path(cls.tmp.name) / 'dotnet'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined', '-I', str(ROOT / 'src'), str(ROOT / 'tests/dotnet_heap_harness.c'),
                        str(ROOT / 'src/dotnet_heap.c'), str(ROOT / 'src/memory_budget.c'), '-o', str(cls.exe)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_tool(self, *args):
        r = subprocess.run([str(self.exe), *map(str, args)], capture_output=True, text=True, env=ENV, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr[-2000:])
        return r.stdout

    def text(self, body):
        f = Path(self.tmp.name) / 'c.json'; f.write_text(body)
        out = self.run_tool('text', f); rc, _, new = out.partition('\n')
        return int(rc), new

    def test_layouts(self):
        rc, new = self.text('{\n  "runtimeOptions": {\n    "tfm": "net8.0",\n    "configProperties": {\n      "System.GC.Server": false\n    }\n  }\n}\n')
        self.assertEqual(rc, 1)
        self.assertEqual(json.loads(new)['runtimeOptions']['configProperties'], {'System.GC.HeapHardLimit': LIMIT, 'System.GC.Server': False})
        rc, new = self.text('{"runtimeOptions": {"tfm": "net7.0"}}')
        self.assertEqual(rc, 1); self.assertEqual(json.loads(new)['runtimeOptions']['configProperties'], {'System.GC.HeapHardLimit': LIMIT})
        rc, new = self.text('{"runtimeOptions": {}}')
        self.assertEqual(rc, 1); self.assertEqual(json.loads(new), {'runtimeOptions': {'configProperties': {'System.GC.HeapHardLimit': LIMIT}}})
        rc, new = self.text('{"runtimeOptions": {"configProperties": {}}}')
        self.assertEqual(rc, 1); json.loads(new)
        self.assertEqual(self.text('{"runtimeOptions": {"configProperties": {"System.GC.HeapHardLimit": 100}}}')[0], 0)   # the game's own
        self.assertEqual(self.text('{"other": 1}')[0], -1)                                                               # not the SDK's layout
        self.assertEqual(self.text('{"configProperties": {}, "runtimeOptions": {}}')[0], -1)

    def test_folder_walk(self):
        root = Path(tempfile.mkdtemp(dir=self.tmp.name))
        (root / 'data_Game').mkdir()
        (root / 'data_Game/coreclr.dll').write_bytes(b'MZ')
        cfg = root / 'data_Game/Game.runtimeconfig.json'; cfg.write_text('{"runtimeOptions": {"tfm": "net8.0"}}')
        (root / 'Tool.runtimeconfig.json').write_text('{"runtimeOptions": {}}')          # no coreclr.dll beside it: left alone
        r = json.loads(self.run_tool('limit', root))
        self.assertEqual((r['rc'], r['found'], r['changed'], r['memory']), (0, 1, 1, 0), r)
        self.assertIn('System.GC.HeapHardLimit', cfg.read_text())
        self.assertEqual((root / 'Tool.runtimeconfig.json').read_text(), '{"runtimeOptions": {}}')
        r = json.loads(self.run_tool('limit', root))
        self.assertEqual((r['found'], r['changed']), (1, 0))                                 # once


if __name__ == '__main__':
    unittest.main()
