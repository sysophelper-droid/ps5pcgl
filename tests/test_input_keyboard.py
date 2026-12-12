import subprocess, tempfile, unittest
from pathlib import Path
ROOT = Path(__file__).resolve().parent.parent
class InputKeyboardTests(unittest.TestCase):
    """USB keyboard of the text fields (docs/TEXT_INPUT.md): HID mapping, repeat, Caps Lock, Polish letters, hot-plug."""
    def run_harness(self, *defines):
        with tempfile.TemporaryDirectory() as tmp:
            program = Path(tmp) / 'keyboard'
            subprocess.run(['/usr/bin/clang', '-std=c11', '-g', '-O1', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                            *defines, '-I', str(ROOT / 'src'), str(ROOT / 'src/input_keyboard.c'), str(ROOT / 'tests/input_keyboard_harness.c'),
                            '-o', str(program)], check=True)
            r = subprocess.run([str(program)], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr[-2000:])
            self.assertEqual(r.stdout.strip(), 'ok')
    def test_mapping_repeat_and_platform_loop(self): self.run_harness()
    def test_console_flavour_with_host_functions(self): self.run_harness('-DPS5PCGL_NATIVE_APP=1', '-DKBD_HOST_TEST=1')
    def test_no_text_reaches_diagnostics(self):
        source = (ROOT / 'src/input_keyboard.c').read_text()
        for line in source.splitlines():
            if 'diag_emit(' in line: self.assertNotIn('text', line.split('diag_emit(')[1]); self.assertNotIn('keys[', line.split('diag_emit(')[1])
if __name__ == '__main__': unittest.main()
