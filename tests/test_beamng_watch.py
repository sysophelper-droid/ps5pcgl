# SPDX-License-Identifier: GPL-3.0-or-later
"""Replay USB directory renumbering against the actual Wine 1293 comparison and queue."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

from tests.beamng_patches import PATCHES, replay_beamng

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / 'tests/fixtures/beamng_watch/changes.c'


class BeamNGWatch(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        patch, = PATCHES.glob('0134-*.patch')
        with tempfile.TemporaryDirectory() as tmp:
            subprocess.run(['git', 'apply', '--whitespace=nowarn', str(patch)], cwd=tmp, check=True)
            wine, = (Path(tmp) / 'wine/patches').glob('1293-*.patch')
            cls.diff = wine.read_text()

    def test_compare_and_bound_unread_events(self):
        # The extended context of the change.c hunk carries the complete functions.
        hunk, = [h for h in self.diff.split('\n@@ -') if '+static void poll_overflow(' in h]
        after = '\n'.join(line[1:] for line in hunk.splitlines() if line.startswith((' ', '+')))
        source = after[after.index('#define PS5_NOTIFY_BYTES'):]
        self.assertIn('static void poll_compare_lists(', source)
        with tempfile.TemporaryDirectory() as tmp:
            (Path(tmp) / 'watch-body.h').write_text(source + '\n')
            exe = Path(tmp) / 'watch'
            subprocess.run(['clang', '-std=gnu11', '-O1', '-Wall', '-Wextra', '-Werror',
                            '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                            '-I', tmp, str(FIXTURE), '-o', str(exe)], check=True)
            self.assertEqual(subprocess.check_output([exe], text=True, timeout=30).strip(), 'watch replay OK')

    def test_overflow_is_delivered_once_and_rearms(self):
        self.assertIn('watch->usb = poll_usb_path( get_fd_unix_name( dir->fd ) );', self.diff)
        self.assertIn('|| (dir->poll && dir->poll->overflow)', self.diff)
        handler = self.diff.split('DECL_HANDLER(read_change)\n', 1)[1]
        reset = handler.index('dir->poll->queued_bytes = 0;')
        clear = handler.index('dir->poll->overflow = 0;')
        error = handler.index('set_error( STATUS_BUFFER_TOO_SMALL );')
        drain = handler.index('list_move_tail( &events, &dir->change_records );')
        self.assertTrue(reset < clear < error < drain)

    def test_sliced_snapshot_is_atomic_and_releases_the_stream(self):
        with tempfile.TemporaryDirectory() as tmp:
            replay_beamng(tmp, 'wine/patches/1294-*')
            wine, = (Path(tmp) / 'wine/patches').glob('1294-*.patch')
            diff = wine.read_text()
            added = '\n'.join(line[1:] for line in diff.splitlines() if line.startswith('+'))
            start = added.index('struct poll_slice\n')
            end = added.index('    if (watch->slice ||')
            self.assertIn('watch->count >= 4096', added)
            self.assertIn('PW_CEF_BUDGET', added)
            self.assertIn('vnode_remove( watch );\n+    poll_slice_drop( watch );', diff)
            (Path(tmp) / 'watch-slice.h').write_text(added[start:end])
            tree = Path(tmp) / 'tree'
            (tree / 'nested').mkdir(parents=True)
            (tree / 'top').touch()
            for i in range(513):
                (tree / 'nested' / f'n{i:04d}').touch()
            exe = Path(tmp) / 'slices'
            subprocess.run(['clang', '-std=gnu11', '-O1', '-Wall', '-Wextra', '-Werror',
                            '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                            '-I', tmp, str(FIXTURE.with_name('slices.c')), '-o', str(exe)], check=True)
            self.assertEqual(subprocess.check_output([exe], cwd=tmp, text=True, timeout=30).strip(), 'watch slices OK')

    def test_small_trees_do_not_hold_the_server(self):
        """Wine 1305 (fork 0159): three seconds of the real timer over folders whose entries cost what they do on the console.
        The code before it holds the server longer than a grain of sound dozens of times; now none, and changes are still seen."""
        with tempfile.TemporaryDirectory() as tmp:
            replay_beamng(tmp, 'wine/patches/1305-*', last='0159')
            wine, = (Path(tmp) / 'wine/patches').glob('1305-*.patch')
            diff = wine.read_text()
            hunk = diff[diff.index('\n@@ -'):]
            for name, signs in (('before', ' -'), ('after', ' +')):
                body = '\n'.join(line[1:] for line in hunk.splitlines() if line and line[0] in signs)
                body = body[body.index('#define PS5_SLICE_ENTRIES'):]
                tick = body.index('static void poll_tick( void *private )\n{')
                (Path(tmp) / 'watch-small.h').write_text(body[:body.index('\n}\n', tick) + 3])
                exe, trees = Path(tmp) / name, Path(tmp) / ('trees-' + name)
                trees.mkdir()
                subprocess.run(['clang', '-std=gnu11', '-O1', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter',
                                '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                                '-I', tmp, str(FIXTURE.with_name('small_trees.c')), '-o', str(exe)], check=True)
                for attempt in range(3):       # the clock is real: a busy host may need another go
                    for folder in trees.iterdir():
                        shutil.rmtree(folder)
                    run = subprocess.run([exe, trees, name], capture_output=True, text=True, timeout=60)
                    if run.returncode == 0:
                        break
                self.assertEqual(run.returncode, 0, run.stdout + run.stderr[-800:])
                self.assertIn('changes 1 1 1 1', run.stdout)



if __name__ == '__main__':
    unittest.main()
