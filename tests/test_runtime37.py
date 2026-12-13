# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5steam.37 (docs/RUNTIME_37.md, docs/PERF_OVERLAY.md): fork 0107 - the performance overlay on VideoOut's second
cursor for every renderer ([hud] show, corner, size; capability hud, bit 7) and a frame limit ([display] fps_limit: PW_FPS_LIMIT
for RADV, a GDI game's frames in the title's present sink); RADV patch 0016 - RADV's flip thread holds a swapchain to
PW_FPS_LIMIT flips a second, every Nth vblank where the rate divides the refresh. libvulkan.prx changes (RADV + the overlay's
corners and its bounded cursor lock, the drain's stop in wine/ps5/pw_vulkan_radv.c), ntdll.prx (pw_wine_set_present_pace: the
GDI limit's wait before the sink's lock, wine/ps5/pw_wine_sink.c) and the title; no Wine patch. The pins of the new release are written by
runtime_build.py pin (after task T5 adds its patches), so these tests check the lock's structure, the patches, the rules of both
host-testable headers (compiled from the patches with ASan/UBSan) and the docs; the package class runs once it is built."""
import hashlib
import json
import re
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LOCK = ROOT / 'third_party/prospero-win/UPSTREAM.json'
PATCHES = ROOT / 'third_party/prospero-win/patches'
OUT = ROOT / '.toolchain/runtime'
VERSION, PREVIOUS = '0.2.0-ps5steam.37', '0.2.0-ps5steam.36'
PATCH = '0107-ps5pcgl-a-performance-overlay-for-every-renderer-and.patch'
RADV_PATCH = 'radv/0016-wsi-videoout-A-game-s-frames-held-to-PW_FPS_LIMIT-a-.patch'
# .36's pins (the way back), as the lock keeps them under previous.
PREVIOUS_EBOOT = ('feea025702ec7f5e26d851fa09b0c1d96935dbb556b771778ba6aaa4080b1b0e', '71cc025dde607e55e967db9ff39085f15a814a1d')
PREVIOUS_CHILD = 'd9f18517206b0f2f171b02e47f34304c7dd79cd102379346d26476b08b7648a5'
PREVIOUS_TEMPLATE = '39dd25883f0dea23ba67aa53ae5a2f147e58fbff0cb25f63a6aefe39afe0161f'
PREVIOUS_RADV = {'patched_revision': '4c20a72f082a48d82351f227ae9f3a0c2a094ca1',
                 'archive_sha256': '546a024309ca241e2dab727b6a8f38dc688c346099fda5696c5ba75a39edac54', 'patches': 15}
SAN = ['-fsanitize=address,undefined', '-fno-sanitize-recover=undefined']
WSI = 'src/vulkan/wsi/'


def lock() -> dict:
    return json.loads(LOCK.read_text())


def is_current() -> bool:
    return lock()['fork']['runtime_version'] == VERSION


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def parts(text: str) -> dict:
    return {part.split()[2][2:]: part for part in re.split(r'(?m)^(?=diff --git )', text)[1:]}


def added(text: str, path: str) -> list:
    return [line[1:] for line in parts(text)[path].split('\n') if line.startswith('+') and not line.startswith('+++')]


def new_file(text: str, path: str) -> str:
    """A file the patch creates: its added lines."""
    part = parts(text)[path]
    assert 'new file mode' in part, path
    return '\n'.join(added(text, path)) + '\n'


def fork_patch() -> str:
    return (PATCHES / PATCH).read_text()


def radv_patch() -> str:
    return (PATCHES / RADV_PATCH).read_text()


def clang(sources, include, output):
    subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', *SAN, '-I', str(include),
                    *map(str, sources), '-o', str(output)], check=True, timeout=300)


class Runtime37Lock(unittest.TestCase):
    def test_version_and_rollback_pins(self):
        fork = lock()['fork']
        self.assertTrue(fork['runtime_version'] == VERSION or VERSION in fork['previous_runtime_versions'])
        self.assertIn(PREVIOUS, fork['previous_runtime_versions'])
        previous = fork['previous'][PREVIOUS]
        self.assertEqual((previous['eboot_sha256'], previous['eboot_build_id']), PREVIOUS_EBOOT)
        self.assertEqual(previous['child_loader_sha256'], PREVIOUS_CHILD)
        self.assertEqual(lock()['build']['template']['previous_zip_sha256'][PREVIOUS], PREVIOUS_TEMPLATE)

    def test_patch_pinned_with_the_hud_capability(self):
        fork = lock()['fork']
        entry = next(p for p in fork['patches'] if p['file'] == PATCH)
        self.assertEqual(entry['sha256'], sha256(PATCHES / PATCH))
        self.assertEqual(entry['capabilities'], ['hud'])
        self.assertIn('sysophelper', entry['origin'])
        self.assertIn('hud', fork['capabilities'])
        manifest = (ROOT / 'docker/runtime/runtime_manifest.py').read_text()
        self.assertIn('"hud"', manifest)

    def test_series_order(self):
        names = sorted(p.name for p in PATCHES.glob('*.patch'))
        self.assertEqual([p['file'] for p in lock()['fork']['patches']], names)
        self.assertEqual(names.index(PATCH), 105)              # 0001..0106 less the gap 0009, then 0107
        self.assertTrue(all(n > PATCH for n in names[106:]))    # T5's 0115.. come after

    def test_radv_patch_and_previous_pins(self):
        radv = lock()['wine_ps5']['radv']
        files = [p['file'] for p in radv['patches']]
        self.assertEqual(files, sorted('radv/' + p.name for p in (PATCHES / 'radv').glob('*.patch')))
        self.assertEqual(files.index(RADV_PATCH), 15)
        entry = next(p for p in radv['patches'] if p['file'] == RADV_PATCH)
        self.assertEqual(entry['sha256'], sha256(PATCHES / RADV_PATCH))
        self.assertEqual(radv['previous'][PREVIOUS], PREVIOUS_RADV)
        self.assertIn('0.2.0-ps5steam.37: 0016 of PS5 PC Game Launcher', radv['origin'])


class Patch0107(unittest.TestCase):
    def test_author_and_files(self):
        text = fork_patch()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
        self.assertIn('Subject: [PATCH] ps5pcgl: a performance overlay for every renderer and a frame\n limit', text)
        self.assertEqual(sorted(parts(text)), sorted([
            'Makefile', 'native/pw_perf_hud.c', 'native/pw_perf_hud.h', 'native/pw_videoout_ps5.c', 'native/pw_videoout_ps5.h',
            'native/wine64_main.c', 'src/pw_game_profile.c', 'src/pw_game_profile.h', 'tests/test_pw_game_profile.c',
            'tests/test_pw_perf_hud.c', 'tests/test_pw_wine_sink.c', 'tools/build_native.sh', 'tools/build_wine_ps5.sh',
            'wine/ps5/pw_vulkan_radv.c', 'wine/ps5/pw_wine_sink.c', 'wine/ps5/pw_wine_sink.h']))

    def test_profile_keys(self):
        code = '\n'.join(added(fork_patch(), 'src/pw_game_profile.c'))
        for needle in ('if (is(key, key_length, "fps_limit")) {', 'static int hud_field(PwGameHud *hud,',
                       '{ "top_left", "top_right", "bottom_left", "bottom_right" }', 'is(begin, (size_t)(end - begin), "hud") ? SECTION_HUD',
                       'parsed.hud.magnify = 1;'):
            self.assertIn(needle, code, needle)

    def test_title_wiring(self):
        code = '\n'.join(added(fork_patch(), 'native/wine64_main.c'))
        for needle in ('setenv("PW_FPS_LIMIT", text, 1);', 'pw_frame_limit_wait(&gdi_limit, now_ns())',
                       'libkernel_symbol("sceKernelGetCpuTemperature")', 'libkernel_symbol("sceKernelGetSocSensorTemperature")',
                       'hud_cursor(hud_image, pw_perf_hud_place(hud_corner), hud_magnify)',
                       'pw_videoout_ps5_overlay(&video, hud_image, x, y, hud_magnify)', 'if (url_overlay.visible) hud_where = 0;',
                       '"PW_WINE64 hud summary show=%d draws=%u failed=%u'):
            self.assertIn(needle, code, needle)
        vk = '\n'.join(added(fork_patch(), 'wine/ps5/pw_vulkan_radv.c'))
        self.assertIn('PW_VIDEOOUT_OVERLAY_TOP_LEFT = 2,', vk)
        title = '\n'.join(added(fork_patch(), 'native/pw_videoout_ps5.c'))
        for needle in ('sceVideoOutCursorEnable(video->handle,CURSOR_INDEX,image)', 'const int cursor_left=cursor_close(video);',
                       'sceVideoOutCursorSet2xMagnify(video->handle,CURSOR_INDEX,magnify?1:0)'):
            self.assertIn(needle, title, needle)

    def test_review_fixes(self):
        """Codex reviews of T4 (2026-12-13): the GDI wait outside the sink's lock, the bounded cursor lock and counts at the end,
        the cursor's memory only after a disable that succeeded (or a closed output), the overlay off the cursor for a QR code,
        CPU time read only when getrusage answered."""
        text = fork_patch()
        sink = '\n'.join(added(text, 'wine/ps5/pw_wine_sink.c'))
        self.assertIn('    if(paced)paced(__atomic_load_n(&pace_context,__ATOMIC_RELAXED));', sink)
        part = parts(text)['wine/ps5/pw_wine_sink.c']
        self.assertLess(part.index('if(paced)paced('), part.index('     pthread_mutex_lock(&lock);\n     if(sink && bgra'))
        self.assertIn('pw_wine_set_present_pace pw_wine_post_input', '\n'.join(added(text, 'tools/build_wine_ps5.sh')))
        self.assertIn('static void test_present_pace(void)', '\n'.join(added(text, 'tests/test_pw_wine_sink.c')))
        main = '\n'.join(added(text, 'native/wine64_main.c'))
        for needle in ('static void wine_present_pace(void *context)', 'pw_prx_lookup(start.descriptor, "pw_wine_set_present_pace")',
                       'if (pthread_mutex_trylock(&gdi_limit_lock) == 0) {', 'PW_WINE64_HUD_END_TRIES = 50',
                       '"PW_WINE64 hud hide for=url rc=%d"', 'pw_videoout_ps5_overlay(&video, NULL, 0, 0, 0)',
                       '                if (r.cpu_ok)\n                    r.cpu_us ='):
            self.assertIn(needle, main, needle)
        self.assertEqual(main.count('if (wait) usleep((useconds_t)(wait / 1000u));'), 1)   # in the pace call only, not the sink
        vk = '\n'.join(added(text, 'wine/ps5/pw_vulkan_radv.c'))
        for needle in ('static int cursor_trylock(void)', 'CURSOR_TRY_SPINS = 1000, CURSOR_TRY_MS = 50',
                       '    if (!cursor_trylock()) return -4;'):
            self.assertIn(needle, vk, needle)
        title = '\n'.join(added(text, 'native/pw_videoout_ps5.c'))
        for needle in ('if(video->handle>=0&&sceVideoOutCursorDisable(video->handle,CURSOR_INDEX)){video->cursor_failures++;return -1;}',
                       'if(cursor_left&&cursor_close(video))status=PW_ERR_STATE;'):
            self.assertIn(needle, title, needle)

    def test_perf_hud_module_on_the_host(self):
        """native/pw_perf_hud.c and its fork test, built from the patch with ASan/UBSan: lines, dashes for unknown values,
        rates over two readings, the image, corner places and the GDI frame limit."""
        text = fork_patch()
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            (t / 'native').mkdir(); (t / 'tests').mkdir()
            for path in ('native/pw_perf_hud.h', 'native/pw_perf_hud.c', 'tests/test_pw_perf_hud.c'):
                (t / path).write_text(new_file(text, path))
            clang([t / 'native/pw_perf_hud.c', t / 'tests/test_pw_perf_hud.c'], t / 'native', t / 'test')
            out = subprocess.run([str(t / 'test')], capture_output=True, text=True, timeout=60)
            self.assertEqual((out.returncode, out.stdout.strip()), (0, 'test_pw_perf_hud: ok'), out.stderr)


class RadvPatch0016(unittest.TestCase):
    def test_author_files_and_flip_thread(self):
        text = radv_patch()
        self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
        self.assertIn("Subject: [PATCH] wsi/videoout: A game's frames held to PW_FPS_LIMIT a second", text)
        self.assertEqual(sorted(parts(text)), [WSI + 'wsi_common_videoout.c', WSI + 'wsi_common_videoout_limit.h'])
        code = '\n'.join(added(text, WSI + 'wsi_common_videoout.c'))
        for needle in ('#include "wsi_common_videoout_limit.h"', 'struct wsi_videoout_limit limit;',
                       'const char *const asked = getenv("PW_FPS_LIMIT");',
                       'sceVideoOutWaitVblank(out->handle) == 0)\n            vblank_ns = os_time_get_nano();',
                       'wsi_videoout_limit_flipped(&out->limit, submit_ns, vblank_ns);',
                       'os_time_sleep((int64_t)(MIN2(sleep_ns, WSI_VIDEOOUT_LIMIT_SLICE_NS) / 1000u));',
                       'const int result = stopped ? -1 : sceVideoOutSubmitFlip(',
                       'wsi_videoout_stop_flips(void)\n{\n   __atomic_store_n(&videoout_output.stopping, true, __ATOMIC_SEQ_CST);\n'
                       '   return __atomic_load_n(&videoout_output.held, __ATOMIC_SEQ_CST);'):
            self.assertIn(needle, code, needle)
        # the wait comes before the lock is taken again for the flip; held from before the wait until after the submit
        part = parts(text)[WSI + 'wsi_common_videoout.c']
        lock_at = part.index('       mtx_lock(&out->lock);\n+      stopped = stopped ||')
        self.assertLess(part.index('vblank_ns = os_time_get_nano();'), lock_at)
        self.assertLess(part.index('__atomic_store_n(&out->held, true, __ATOMIC_SEQ_CST);'), part.index('wsi_videoout_limit_sleep_ns'))
        self.assertLess(part.index('PS5_VIDEO_OUT_FLIP_VSYNC, argument);'),
                        part.index('+      __atomic_store_n(&out->held, false, __ATOMIC_SEQ_CST);\n       out->buffer[present.buffer].pending'))

    def test_drain_waits_for_a_held_flip(self):
        """libvulkan.prx's drain (pw_videoout_quiesce) stops the flip thread and counts its held present as pending (Codex
        review: a flip held by the limit was submitted after the drain had ended)."""
        vk = '\n'.join(added(fork_patch(), 'wine/ps5/pw_vulkan_radv.c'))
        self.assertIn('bool wsi_videoout_stop_flips(void);', vk)
        self.assertIn('    if (wsi_videoout_stop_flips()) return 1;', vk)
        self.assertIn('+    if (wsi_videoout_stop_flips()) return 1;\n     return sceVideoOutIsFlipPending(handle);',
                      parts(fork_patch())['wine/ps5/pw_vulkan_radv.c'])

    def test_limit_rules_on_the_host(self):
        """wsi_common_videoout_limit.h from the patch: the vblank interval for rates that divide the refresh, the clock for 40 at
        59.94 Hz, nothing at or above the refresh; a simulated display (vblanks every period, the flip shows at the vblank after
        its submit) shows a flip every N vblanks with frames on time from the first two frames on, whatever the phase the game
        starts at (Codex review: 30 fps at 59.94 Hz began one vblank apart), never faster for a slow game, N vblanks again right
        after a stall; the clock mode keeps 25 ms."""
        harness = r'''
#include <assert.h>
#include <stdio.h>
#include "wsi_common_videoout_limit.h"
/* A simulated display: vblanks every period P from 0; a flip submitted at t shows at the first vblank after t; a vblank
 * wait returns 30 us after the vblank, the submit 10 us later. The game renders each frame in render_ns (stall_ns for
 * frame stall_at). gaps[f]: between the shows of frames f-1 and f, from the second frame on. */
static unsigned run(uint32_t fps, uint32_t mhz, uint64_t t0, uint64_t render_ns, unsigned stall_at, uint64_t stall_ns,
                    unsigned frames, uint64_t *gaps, struct wsi_videoout_limit *out)
{
   struct wsi_videoout_limit l; wsi_videoout_limit_init(&l, fps, mhz);
   uint64_t P = l.period_ns ? l.period_ns : UINT64_C(1000000000000) / mhz, t = t0, last = 0; unsigned shows = 0;
   for (unsigned f = 0; f < frames; f++) {
      t += f == stall_at ? stall_ns : render_ns;
      t += wsi_videoout_limit_sleep_ns(&l, t);
      uint64_t vblank = 0;
      if (wsi_videoout_limit_wait_vblank(&l, t)) { t = (t / P + 1) * P + 30000; vblank = t; }
      t += 10000;
      uint64_t show = (t / P + 1) * P;
      gaps[f] = last ? show - last : 0;
      last = show; shows++;
      wsi_videoout_limit_flipped(&l, t, vblank);
      t += 50000;
   }
   if (out) *out = l;
   return shows;
}
int main(void)
{
   struct wsi_videoout_limit l;
   static uint64_t gaps[400];
   assert(wsi_videoout_limit_parse("30") == 30 && wsi_videoout_limit_parse("240") == 240 && wsi_videoout_limit_parse("241") == 0);
   assert(!wsi_videoout_limit_parse("0") && !wsi_videoout_limit_parse("off") && !wsi_videoout_limit_parse("") &&
          !wsi_videoout_limit_parse(NULL) && !wsi_videoout_limit_parse("3 0") && !wsi_videoout_limit_parse("-30") &&
          !wsi_videoout_limit_parse("99999999999999999999"));
   wsi_videoout_limit_init(&l, 30, 59940); assert(l.mode == WSI_VIDEOOUT_LIMIT_VBLANK && l.vblanks == 2);
   wsi_videoout_limit_init(&l, 30, 119880); assert(l.mode == WSI_VIDEOOUT_LIMIT_VBLANK && l.vblanks == 4);
   wsi_videoout_limit_init(&l, 40, 119880); assert(l.mode == WSI_VIDEOOUT_LIMIT_VBLANK && l.vblanks == 3);
   wsi_videoout_limit_init(&l, 60, 119880); assert(l.mode == WSI_VIDEOOUT_LIMIT_VBLANK && l.vblanks == 2);
   wsi_videoout_limit_init(&l, 40, 59940); assert(l.mode == WSI_VIDEOOUT_LIMIT_CLOCK && l.interval_ns == 25000000);
   wsi_videoout_limit_init(&l, 50, 119880); assert(l.mode == WSI_VIDEOOUT_LIMIT_CLOCK);
   wsi_videoout_limit_init(&l, 60, 59940); assert(l.mode == WSI_VIDEOOUT_LIMIT_OFF);
   wsi_videoout_limit_init(&l, 120, 119880); assert(l.mode == WSI_VIDEOOUT_LIMIT_OFF);
   wsi_videoout_limit_init(&l, 0, 59940); assert(l.mode == WSI_VIDEOOUT_LIMIT_OFF);
   assert(!wsi_videoout_limit_sleep_ns(&l, 5) && !wsi_videoout_limit_wait_vblank(&l, 5));
   assert(WSI_VIDEOOUT_LIMIT_SLICE_NS <= 2000000u);
   /* the first flip of a VBLANK limit waits for a vblank (its phase), the first of a CLOCK one does not */
   wsi_videoout_limit_init(&l, 30, 59940); assert(wsi_videoout_limit_wait_vblank(&l, 12345));
   wsi_videoout_limit_init(&l, 40, 59940); assert(!wsi_videoout_limit_wait_vblank(&l, 12345));
   static const struct { uint32_t fps, mhz, n; } cases[] = {{30, 59940, 2}, {30, 119880, 4}, {40, 119880, 3}, {60, 119880, 2}};
   for (unsigned i = 0; i < 4; i++) {
      const uint64_t P = UINT64_C(1000000000000) / cases[i].mhz, N = cases[i].n;
      /* a fast game, whatever the phase it starts at: every frame N vblanks apart from the first two on */
      for (unsigned eighth = 0; eighth < 8; eighth++) {
         const uint64_t t0 = 1000 + eighth * (P / 8);
         unsigned frames = run(cases[i].fps, cases[i].mhz, t0, 2000000, ~0u, 0, 200, gaps, &l);
         for (unsigned f = 1; f < frames; f++) assert(gaps[f] == N * P);
         assert(!l.late && l.waited == frames - 1);
      }
      /* slower than the limit: never faster than N */
      unsigned frames = run(cases[i].fps, cases[i].mhz, 777, N * P + P, ~0u, 0, 100, gaps, NULL);
      for (unsigned f = 1; f < frames; f++) assert(gaps[f] >= N * P);
      /* a stall (one frame takes 5 periods more): only its own gap is longer; the frame after it is N vblanks after it */
      for (unsigned eighth = 0; eighth < 8; eighth++) {
         frames = run(cases[i].fps, cases[i].mhz, 1000 + eighth * (P / 8), 2000000, 50, 2000000 + 5 * P, 120, gaps, &l);
         for (unsigned f = 1; f < frames; f++) assert(f == 50 ? gaps[f] > N * P : gaps[f] == N * P);
         assert(l.late == 1);
      }
   }
   /* a failed vblank wait (no phase yet): N - 1 periods from now still lands between the right vblanks */
   wsi_videoout_limit_init(&l, 30, 59940);
   const uint64_t P60 = l.period_ns;
   for (unsigned eighth = 1; eighth < 8; eighth++) {
      const uint64_t t = 10 * P60 + eighth * (P60 / 8);
      wsi_videoout_limit_init(&l, 30, 59940); wsi_videoout_limit_flipped(&l, t, 0);
      assert(l.next_ns > 11 * P60 && l.next_ns < 12 * P60);
   }
   wsi_videoout_limit_init(&l, 40, 59940);   /* the clock: 25 ms apart for a fast game */
   uint64_t t = 0, prev = 0;
   for (unsigned f = 0; f < 50; f++) { t += 1000; t += wsi_videoout_limit_sleep_ns(&l, t); if (f > 1) assert(t - prev == 25000000);
                                       prev = t; wsi_videoout_limit_flipped(&l, t, 0); }
   assert(l.waited >= 48 && !l.late);
   t += 200000000; assert(!wsi_videoout_limit_sleep_ns(&l, t)); wsi_videoout_limit_flipped(&l, t, 0);
   assert(l.late == 1 && l.next_ns == t + 25000000);   /* after a long pause the cadence starts again */
   puts("limit ok");
   return 0;
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            (t / 'wsi_common_videoout_limit.h').write_text(new_file(radv_patch(), WSI + 'wsi_common_videoout_limit.h'))
            (t / 'limit.c').write_text(harness)
            clang([t / 'limit.c'], t, t / 'limit')
            out = subprocess.run([str(t / 'limit')], capture_output=True, text=True, timeout=60)
            self.assertEqual((out.returncode, out.stdout.strip()), (0, 'limit ok'), out.stderr)


class Runtime37Docs(unittest.TestCase):
    def test_docs(self):
        for path in ('docs/RUNTIME_37.md', 'docs/en/RUNTIME_37.md', 'docs/PERF_OVERLAY.md', 'docs/en/PERF_OVERLAY.md'):
            text = (ROOT / path).read_text()
            for needle in ('0107', '0016', 'fps_limit', '[hud]', 'PW_FPS_LIMIT', 'hud'):
                self.assertIn(needle, text, (path, needle))
        for path in ('docs/RUNTIME_37.md', 'docs/en/RUNTIME_37.md'):
            text = (ROOT / path).read_text()
            for needle in ('UPSTREAM-0.2.0-ps5steam.36.json', PREVIOUS_EBOOT[0], PREVIOUS_RADV['archive_sha256'], 'wsi_common_videoout_limit.h'):
                self.assertIn(needle, text, (path, needle))
        self.assertIn('jeden przebieg (bez porównania powtarzalności)', (ROOT / 'docs/RUNTIME_37.md').read_text())
        self.assertIn('single run (no reproducibility comparison)', (ROOT / 'docs/en/RUNTIME_37.md').read_text())


PACKAGE = OUT / f'package/{VERSION}'


@unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'package 0.2.0-ps5steam.37 not built')
class Runtime37Package(unittest.TestCase):
    def test_lock_copy(self):
        copy = json.loads((PACKAGE / f'UPSTREAM-{VERSION}.json').read_text())
        self.assertEqual(copy['fork']['runtime_version'], VERSION)
        self.assertIn('hud', copy['fork']['capabilities'])
        self.assertIn(RADV_PATCH, [p['file'] for p in copy['wine_ps5']['radv']['patches']])


if __name__ == '__main__':
    unittest.main()
