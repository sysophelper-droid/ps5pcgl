# SPDX-License-Identifier: GPL-3.0-or-later
"""Replay USB directory renumbering against the actual Wine 1293 comparison and queue."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
PATCHES = ROOT / 'third_party/prospero-win/patches'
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
        patch, = PATCHES.glob('0135-*.patch')
        with tempfile.TemporaryDirectory() as tmp:
            subprocess.run(['git', 'apply', '--whitespace=nowarn', str(patch)], cwd=tmp, check=True)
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
