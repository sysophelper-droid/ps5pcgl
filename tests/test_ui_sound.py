"""Interface sounds (src/ui_sound.c, docs/UI_SOUNDS.md): the synthesized tick (cursor move) and two-tone click (tab change)
are short, start without a click, never clip, are mono in both channels, silent after their end and identical however the
worker splits them into grains; unknown kinds are silence. On the host the object is silent (no AudioOut port).
ASan/UBSan harness; the native AudioOut path needs the console (docs/UI_SOUNDS.md section 5)."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}


class UiSoundTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); exe = Path(cls.tmp.name) / 'ui_sound'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-pthread',
                        '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined', '-I', str(ROOT / 'src'),
                        str(ROOT / 'tests/ui_sound_harness.c'), str(ROOT / 'src/ui_sound.c'), '-lm', '-o', str(exe)], check=True)
        run = subprocess.run([str(exe)], capture_output=True, text=True, env=ENV, timeout=60)
        assert run.returncode == 0, run.stderr[-2000:]
        cls.rows = [json.loads(line) for line in run.stdout.splitlines()]

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def kind(self, k):
        return next(r for r in self.rows if r.get('kind') == k)

    def test_move_and_tab_are_short_audible_and_clean(self):
        for k, longest in ((1, 2400), (2, 4096)):
            r = self.kind(k)
            self.assertGreater(r['frames'], 480)            # at least 10 ms
            self.assertLessEqual(r['frames'], longest)      # move ~30 ms, tab ~85 ms (UI_SOUND_FRAMES_MAX)
            self.assertEqual(r['live'], r['frames'])
            self.assertGreater(r['peak'], 1500)             # audible
            self.assertLess(r['peak'], 32767 * 0.5)         # quiet, never clipping
            self.assertLess(r['first'], 200)                # 1 ms attack: no click at the start
            self.assertEqual(r['tail'], 0)                  # silence after the end
            self.assertEqual(r['mono'], 1)
            self.assertEqual(r['same'], 1)                  # grain split does not change the samples
        self.assertGreater(self.kind(2)['energy'], self.kind(1)['energy'])   # the tab click is the stronger one

    def test_none_and_unknown_kinds_are_silence(self):
        for k in (0, 3):
            r = self.kind(k)
            self.assertEqual((r['frames'], r['live'], r['peak'], r['energy']), (0, 0, 0, 0))

    def test_host_object_is_silent(self):
        self.assertEqual(self.rows[-1], {'host': 'silent'})


if __name__ == '__main__':
    unittest.main()
