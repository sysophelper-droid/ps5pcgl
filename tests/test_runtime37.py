# SPDX-License-Identifier: GPL-3.0-or-later
"""Runtime 0.2.0-ps5pcgl.37 (until 2026-12-14 0.2.0-ps5steam.37, never published; docs/RUNTIME_37.md, docs/REBRAND.md, docs/PERF_OVERLAY.md): fork 0107 - the performance overlay on VideoOut's second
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
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LOCK = ROOT / 'third_party/prospero-win/UPSTREAM.json'
PATCHES = ROOT / 'third_party/prospero-win/patches'
OUT = ROOT / '.toolchain/runtime'
# The first release of the new public names (docs/REBRAND.md): 0.2.0-ps5pcgl.37 follows the published 0.2.0-ps5steam.36.
VERSION, PREVIOUS = '0.2.0-ps5pcgl.37', '0.2.0-ps5steam.36'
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
        self.assertIn('0.2.0-ps5pcgl.37: 0016 of PS5 PC Game Launcher', radv['origin'])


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
        after a stall, also for a late flip submitted right after a vblank, before a vblank wait would have returned (the wake-up
        delay, Codex verify of T4); the clock mode keeps 25 ms."""
        harness = r'''
#include <assert.h>
#include <stdio.h>
#include "wsi_common_videoout_limit.h"
/* A simulated display: vblanks every period P from 0; a flip submitted at t shows at the first vblank after t; a vblank
 * wait returns 30 us after the vblank, the submit 10 us later. The game renders each frame in render_ns (stall_ns for
 * frame stall_at). gaps[f]: between the shows of frames f-1 and f, from the second frame on. */
/* land_ns (when not ~0): the stalled frame is submitted land_ns after a real vblank, a few periods on (Codex verify of T4:
 * 10 us after it, before a 30 us vblank wait would have returned, gave a one-vblank gap at 30 fps). */
static uint64_t land_ns = ~UINT64_C(0);
static unsigned run(uint32_t fps, uint32_t mhz, uint64_t t0, uint64_t render_ns, unsigned stall_at, uint64_t stall_ns,
                    unsigned frames, uint64_t *gaps, struct wsi_videoout_limit *out)
{
   struct wsi_videoout_limit l; wsi_videoout_limit_init(&l, fps, mhz);
   uint64_t P = l.period_ns ? l.period_ns : UINT64_C(1000000000000) / mhz, t = t0, last = 0; unsigned shows = 0;
   for (unsigned f = 0; f < frames; f++) {
      if (f == stall_at && land_ns != ~UINT64_C(0)) t = (t / P + 6) * P + land_ns - 10000;
      else t += f == stall_at ? stall_ns : render_ns;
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
   /* a stalled frame submitted at any point of a period (10 us after a real vblank, before the 30 us wait would have
    * returned, among them): never a shorter gap; the frame after it N vblanks after it, or one more when it came in the
    * last eighth before a vblank (counted from that vblank) */
   for (unsigned i = 0; i < 4; i++) {
      const uint64_t P = UINT64_C(1000000000000) / cases[i].mhz, N = cases[i].n;
      static const uint64_t lands[] = {10000, 20000, 29000, 31000, 100000};
      for (unsigned k = 0; k < 5 + 64; k++) {
         land_ns = k < 5 ? lands[k] : 10000 + (k - 5) * (P / 64);
         const unsigned frames = run(cases[i].fps, cases[i].mhz, 1000 + k * 977, 2000000, 50, 0, 120, gaps, &l);
         const int last_eighth = land_ns + P / 8 > P - 20000;
         for (unsigned f = 1; f < frames; f++) {
            assert(gaps[f] >= N * P);
            if (f == 51) assert(gaps[f] == N * P || (last_eighth && gaps[f] == (N + 1) * P));
            else if (f != 50) assert(gaps[f] == N * P);
         }
         assert(l.late == 1);
      }
      land_ns = ~UINT64_C(0);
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
        # only tracked documents: the *_VERIFICATION.md notes are private (.gitignore), absent from a clean checkout
        for path in ('docs/RUNTIME_37.md', 'docs/en/RUNTIME_37.md'):
            text = (ROOT / path).read_text()
            for needle in ('1260', 'PW_PS5_VIRTUAL_LIMIT', 'DeathStranding.exe'):
                self.assertIn(needle, text, (path, needle))
            self.assertNotIn('_VERIFICATION.md](', text, path)   # no links to the private notes
        for path in ('docs/RUNTIME_37.md', 'docs/en/RUNTIME_37.md'):   # T5: 0108-0110, the pins and the release's assets
            text = (ROOT / path).read_text()
            for needle in ('0108', '0109', '0110', TITLE_EBOOT, TITLE_BUILD_ID, PW_BIN, TEMPLATE_ZIP, PACKAGE_ZIP,
                           f'ps5pcgl-template-{VERSION}.zip', 'MemoryRegionInformation', 'A.2'):
                self.assertIn(needle, text, (path, needle))
        self.assertIn('jeden przebieg (bez porównania powtarzalności)', (ROOT / 'docs/RUNTIME_37.md').read_text())
        self.assertIn('single run (no reproducibility comparison)', (ROOT / 'docs/en/RUNTIME_37.md').read_text())


PACKAGE = OUT / f'package/{VERSION}-in-title'      # the in-title release form (as .36: package --in-title, then publish)
RELEASE = ROOT / f'dist/release/runtime-{VERSION}'
# The pins of T5's single run (2026-12-14, after review round 2): title eboot.bin + build id, in-title host pw.bin; template and in-title
# package zip of the rename's single run (2026-12-14, the same files under 0.2.0-ps5pcgl.37: template-overlay, package --in-title).
TITLE_EBOOT, TITLE_BUILD_ID = '54c606a8defa111ac006259ecef12dfeae6af5bca3a8e9df8b234f004c81c818', '218102cfc339afbc62f5dfb80031c619e660f3f7'
PW_BIN = '2c256dbee1a4eae17932082f0c06842a3f4017755ac73b61bff1a9da7018571f'
TEMPLATE_ZIP = 'c819845ac1fcc016c90bb394e7c694072bb5facf84ab5e7d0dcab01303a23386'
PACKAGE_ZIP = 'd87860eb39f5528cf4e9af22ee047eacc0ed048f390f210b0fe01ef68a904108'
TEMPLATE_BUILD = OUT / f'template-build/ps5pcgl-template-{VERSION}.zip'   # runtime_manifest.template_zip_name (ps5pcgl/ root)
T5_PATCHES = {'0108-ps5pcgl-on-request-the-address-space-a-game-is-told-.patch':
              ['tests/test_pw_wine_vm.c', 'wine/patches/1260-ntdll-ps5-the-virtual-address-space-reported-to-windows-ends-where-the-'
               'title-can-map.patch', 'wine/ps5/memory/pw_wine_vm.h'],
              '0109-ps5pcgl-a-failed-overlay-hide-is-tried-again-while-a.patch':
              ['native/wine64_main.c', 'tests/test_pw_videoout_overlay_hide.py', 'wine/ps5/pw_vulkan_radv.c'],
              '0110-ps5pcgl-the-in-game-menu-on-VideoOut-s-cursor-where-.patch':
              ['native/pw_overlay.c', 'native/pw_overlay.h', 'native/pw_perf_hud.c', 'native/pw_perf_hud.h', 'native/wine64_main.c',
               'tests/test_pw_overlay.c', 'tests/test_pw_perf_hud.c']}


class PatchesT5(unittest.TestCase):
    """Task T5 (2026-12-14): 0108 - Wine 1260 (opt-in PW_PS5_VIRTUAL_LIMIT=1: the address space reported to Windows ends where
    the title can map; Death Stranding's game rule in the app); 0109 - a failed HUD hide for a web address is retried and the
    full-frame QR picture waits for it; 0110 - the in-game menu on VideoOut's cursor for VKD3D-Proton, Zink and GDI games."""
    def test_pinned_author_and_files(self):
        fork = lock()['fork']
        for name, files in T5_PATCHES.items():
            text = (PATCHES / name).read_text()
            entry = next(p for p in fork['patches'] if p['file'] == name)
            self.assertEqual((entry['sha256'], entry['capabilities']), (sha256(PATCHES / name), []), name)
            self.assertIn('From: sysophelper <sysophelper@gmail.com>', text)
            self.assertEqual(sorted(parts(text)), files, name)

    def test_wine_1260_opt_in(self):
        text = (PATCHES / '0108-ps5pcgl-on-request-the-address-space-a-game-is-told-.patch').read_text()
        wine = '\n'.join(added(text, T5_PATCHES['0108-ps5pcgl-on-request-the-address-space-a-game-is-told-.patch'][1]))
        for needle in ('PW_PS5_VIRTUAL_LIMIT', 'virtual_ps5_report_system_info', 'pw_wine_vm_reported_region',
                       'address space reported to Windows ends at', 'lies beyond the title', 'From: sysophelper'):
            self.assertIn(needle, wine, needle)
        vm = '\n'.join(added(text, 'wine/ps5/memory/pw_wine_vm.h'))
        self.assertIn('PW_WINE_VM_KERNEL_TOP', vm)
        self.assertIn('reported_space', '\n'.join(added(text, 'tests/test_pw_wine_vm.c')))

    def test_hud_hide_retried(self):
        main = '\n'.join(added((PATCHES / '0109-ps5pcgl-a-failed-overlay-hide-is-tried-again-while-a.patch').read_text(),
                               'native/wine64_main.c'))
        for needle in ('if (hid == 0) hud_where = 0;', '"PW_WINE64 hud hide for=url again rc=%d"',
                       'if (url_overlay.visible && vk && hud_where != 2 && vulkan_frames.tiled',
                       'if (rc == 0 && hud_where == 2) hud_where = 0;', 'hide_failed=%u'):
            self.assertIn(needle, main, needle)
        self.assertNotIn('if (url_overlay.visible) hud_where = 0;', main)
        # review: libvulkan.prx's overlay hide reports a disable VideoOut refuses (the retry above depends on it)
        text = (PATCHES / '0109-ps5pcgl-a-failed-overlay-hide-is-tried-again-while-a.patch').read_text()
        radv = '\n'.join(added(text, 'wine/ps5/pw_vulkan_radv.c'))
        for needle in ('rc = sceVideoOutCursorDisable(handle, 1);', 'if (rc == 0) overlay.enabled = 0;',
                       'return rc == 0 ? 0 : -2;', 'if (overlay.enabled && overlay.handle != handle) overlay.enabled = 0;'):
            self.assertIn(needle, radv, needle)
        self.assertIn('def test_refused_disable_is_retried', '\n'.join(added(text, 'tests/test_pw_videoout_overlay_hide.py')))

    def test_menu_on_the_cursor(self):
        text = (PATCHES / '0110-ps5pcgl-the-in-game-menu-on-VideoOut-s-cursor-where-.patch').read_text()
        main = '\n'.join(added(text, 'native/wine64_main.c'))
        for needle in ('drawable || on_cursor, &ov);', 'vulkan_frames.overlay(menu_image, PW_VIDEOOUT_PLACE_CENTRE, 1)',
                       'pw_videoout_ps5_overlay(&video, menu_image,', 'pw_overlay_cursor(&overlay, &lines);',
                       '} else if (menu_where) {', 'cursor_shows=%u cursor_failed=%u'):
            self.assertIn(needle, main, needle)
        self.assertIn('void pw_overlay_cursor(const PwOverlay *o, PwOverlayCursor *c)', '\n'.join(added(text, 'native/pw_overlay.c')))
        self.assertIn('void pw_perf_hud_text(', '\n'.join(added(text, 'native/pw_perf_hud.c')))
        self.assertIn('static void test_cursor_lines(void)', '\n'.join(added(text, 'tests/test_pw_overlay.c')))
        # review: the pad is the menu's only once its picture is up, Cross acts on the drawn selection, repeated failed draws
        # close it; a web address closes it and its picture leaves the cursor before the full-frame QR (both outputs)
        for needle in ('pw_overlay_cursor_path(&overlay, !drawable);', 'pw_overlay_cursor_drawn(&overlay);',
                       'pw_overlay_cursor_failed(&overlay, PW_WINE64_MENU_DRAW_TRIES)', '"PW_WINE64 overlay closed by=url"',
                       '"PW_WINE64 overlay cursor hide for=url rc=%d"', 'if (rc == 0 && menu_where == 2) menu_where = 0;',
                       'hud_where != 2 && menu_where != 2 && vulkan_frames.tiled', 'cursor_refused=%u cursor_closes=%u'):
            self.assertIn(needle, main, needle)
        self.assertNotIn('if (shown && menu_where == 2) menu_where = 0;', main)
        overlay = '\n'.join(added(text, 'native/pw_overlay.c'))
        for needle in ('go_main(o, o->cursor_path ? PW_OVERLAY_ENTRY_CLOSE : PW_OVERLAY_ENTRY_EXIT);',
                       'if ((o->open && !o->unseen) || toggled || view->action) o->withheld |= held;',
                       'int pw_overlay_cursor_failed(PwOverlay *o, unsigned limit)'):
            self.assertIn(needle, overlay, needle)
        self.assertIn('static void test_cursor_path(void)', '\n'.join(added(text, 'tests/test_pw_overlay.c')))

    def test_review_2(self):
        # review 2 (2026-12-14): (1) the neutral pad only while an address shows over the closed menu's picture; (2) a
        # refused QR hide is retried; (3) libvulkan.prx reports a refused new picture (-3) even after a position update;
        # (4) a menu open on DXVK's HUD that moves to the cursor is unseen until its first cursor draw
        t110 = (PATCHES / '0110-ps5pcgl-the-in-game-menu-on-VideoOut-s-cursor-where-.patch').read_text()
        t109 = (PATCHES / '0109-ps5pcgl-a-failed-overlay-hide-is-tried-again-while-a.patch').read_text()
        main = '\n'.join(added(t110, 'native/wine64_main.c'))
        for needle in ('if (url_overlay.visible && menu_where) {', 'const int hid = url_cursor(NULL, 0, 0);',
                       'if (!url_cursor || hud_where == 2 || menu_where == 2) cursor_shown = 0;',
                       '"PW_WINE64 url cursor hide rc=%d"', 'cursor_shown = rc == 0 || rc == -10;', 'hud_where = rc == 0 || (rc == -3 && hud_where == 2) ? 2 : 0;', 'hide_failed=%u", (unsigned)taken'):
            self.assertIn(needle, main, needle)
        self.assertNotIn('cursor_shown = rc == 0 || rc == -3;', main)
        self.assertNotIn('                if (menu_where) {   /* the closed menu', main)
        radv = '\n'.join(added(t109, 'wine/ps5/pw_vulkan_radv.c'))
        for needle in ('else image_rc = -3;', 'return image_rc ? image_rc : rc == 0 ? 0 : -2;',
                       'overlay.handle = handle, memcpy(overlay.shown, argb, sizeof(overlay.shown));'):
            self.assertIn(needle, radv, needle)
        self.assertIn('pw_videoout_overlay(other, 1, 0) == -3', '\n'.join(added(t109, 'tests/test_pw_videoout_overlay_hide.py')))
        self.assertIn('if (on && !o->cursor_path && o->open) o->unseen = 1, o->draw_failures = 0;',
                      '\n'.join(added(t110, 'native/pw_overlay.c')))
        self.assertIn("open on DXVK's HUD, then it stops drawing", '\n'.join(added(t110, 'tests/test_pw_overlay.c')))

    def test_automatic_menu_on_runtimes_with_the_cursor(self):
        launch = (ROOT / 'src/game_launch.c').read_text()
        # Behaviour across APIs is covered by test_game_launch.test_runtime_37_automatic_menu_for_every_api.
        profile = (ROOT / 'src/game_profile.h').read_text()
        editor = (ROOT / 'src/ui_screens_system.c').read_text()
        self.assertIn('setting==GAME_OVERLAY_AUTO&&(dxvk||hud)', profile)
        self.assertIn('game_overlay_enabled(p->overlay,s->graphics==RUNTIME_GFX_DXVK,caps&RUNTIME_CAP_HUD,', launch)
        self.assertIn('game_overlay_enabled(m->profile.overlay,', editor)

    def test_death_stranding_rule(self):
        launch = (ROOT / 'src/game_launch.c').read_text()
        self.assertIn('{0,"DeathStranding.exe",NULL,0,0,NULL,NULL,NULL,NULL,NULL,0,NULL,0,DS_ENV,NULL},', launch)
        self.assertIn('#define DS_ENV "PW_PS5_HIGH_RESERVE_SHIFT=1\\nPW_PS5_VIRTUAL_LIMIT=1"', launch)   # 1.4.4: shift first (Wine 1266)
        # 1.4.5: the generic ds.exe only together with its traits (version resource, size, arch); behaviour in tests.test_game_launch
        self.assertIn('{0,"ds.exe",NULL,0,0,NULL,NULL,NULL,NULL,NULL,0,NULL,0,DS_ENV,&ds_exe},', launch)


def app_pins_this() -> bool:
    """The app pins .37 (1.4.3); a later app pins a later release (.38: tests/test_runtime38.py) and .37 is the way back."""
    return f'#define RUNTIME_PIN_VERSION "{VERSION}"' in (ROOT / 'src/runtime_pin_data.h').read_text()


class Runtime37Pins(unittest.TestCase):
    """Source only (a clean checkout): the app pins .37 with the template asset (or a later release, .37 in the lock's
    previous releases)."""
    def test_app_pins_the_release(self):
        if not app_pins_this():
            self.assertIn(VERSION, lock()['fork']['previous_runtime_versions'])
            self.assertNotIn(f'"{VERSION}"', (ROOT / 'src/runtime_prospero.h').read_text())
            return
        pin = (ROOT / 'src/runtime_pin_data.h').read_text()
        self.assertIn(f'#define RUNTIME_PIN_VERSION "{VERSION}"', pin)
        self.assertIn(f'#define RUNTIME_PIN_TEMPLATE_ZIP "ps5pcgl-template-{VERSION}.zip"', pin)
        self.assertRegex(pin, r'#define RUNTIME_PIN_TEMPLATE_ZIP_SHA256 "[0-9a-f]{64}"')
        self.assertRegex(pin, r'#define RUNTIME_PIN_ZIP_SHA256 "[0-9a-f]{64}"')
        self.assertIn(f'#define PS5PCGL_PRIVATE_RUNTIME_VERSION "{VERSION}"', (ROOT / 'src/runtime_prospero.h').read_text())


PACKAGED = (PACKAGE / 'package.json').is_file()
RELEASED = (RELEASE / 'release.json').is_file()


class Runtime37Package(unittest.TestCase):
    """The in-title package (runtime_build.py package --in-title) and its GitHub release (publish): the runtime zip without
    pw.bin, and since 1.4.2 the prefix template as its own asset, both in SHA256SUMS, release.json and the app's pin. Each
    check runs once its artifacts are there (.toolchain, dist/ are not in a checkout)."""
    @unittest.skipUnless(PACKAGED, f'package {VERSION} (in-title) not built')
    def test_lock_copy(self):
        copy = json.loads((PACKAGE / f'UPSTREAM-{VERSION}.json').read_text())   # the rollback handle, as .36's
        self.assertEqual(copy['fork']['runtime_version'], VERSION)
        self.assertIn('hud', copy['fork']['capabilities'])
        self.assertIn(RADV_PATCH, [p['file'] for p in copy['wine_ps5']['radv']['patches']])
        fork = copy['fork']
        self.assertEqual((fork['eboot_sha256'], fork['eboot_build_id'], fork['child_loader_sha256']),
                         (TITLE_EBOOT, TITLE_BUILD_ID, PREVIOUS_CHILD))
        self.assertEqual(copy['build']['template']['zip_sha256'], TEMPLATE_ZIP)

    @unittest.skipUnless(PACKAGED, f'package {VERSION} (in-title) not built')
    def test_in_title_package(self):
        package = json.loads((PACKAGE / 'package.json').read_text())
        self.assertEqual((package['version'], package['layout'], package['host_dir']), (VERSION, 'in-title', f'pw-{VERSION}'))
        self.assertEqual(sha256(PACKAGE / package['zip']), package['zip_sha256'])
        self.assertEqual((package['eboot_sha256'], package['zip_sha256']), (PW_BIN, PACKAGE_ZIP))   # pw.bin, in-title host
        self.assertEqual(package['template_version'], VERSION)

    @unittest.skipUnless(RELEASED and TEMPLATE_BUILD.is_file(),
                         f'release {VERSION} not published locally (runtime_build.py publish)')
    def test_release_with_the_template_asset(self):
        info = json.loads((RELEASE / 'release.json').read_text())
        self.assertEqual((info['version'], info['tag']), (VERSION, f'runtime-{VERSION}'))
        self.assertEqual((info['pw_bin_sha256'], sha256(RELEASE / 'pw.bin')), (PW_BIN, PW_BIN))
        self.assertEqual(info['template_zip_sha256'] and sha256(TEMPLATE_BUILD), TEMPLATE_ZIP)
        with zipfile.ZipFile(TEMPLATE_BUILD) as z:                             # the build's zip under the new root
            self.assertTrue(all(n.startswith(f'ps5pcgl/runtime/template/{VERSION}/') for n in z.namelist()))
        self.assertEqual((info['zip'], info['template_zip']), (f'ps5pcgl-runtime-{VERSION}.zip', f'ps5pcgl-template-{VERSION}.zip'))
        # docs/REBRAND.md: the manifest asset and the one in the zip are ps5pcgl-runtime.json; no old name anywhere.
        self.assertEqual(info['manifest'], 'ps5pcgl-runtime.json')
        self.assertEqual(sha256(RELEASE / 'ps5pcgl-runtime.json'), info['manifest_sha256'])
        self.assertFalse((RELEASE / 'ps5steam-runtime.json').exists())
        self.assertEqual(json.loads((RELEASE / 'ps5pcgl-runtime.json').read_text())['version'], VERSION)
        with zipfile.ZipFile(RELEASE / info['zip']) as z:
            names = z.namelist()
            self.assertIn(f'pw-{VERSION}/ps5pcgl-runtime.json', names)
            self.assertFalse([n for n in names if 'ps5steam-runtime.json' in n or '0.2.0-ps5steam.37' in n])
        sums = dict(reversed(line.split('  ', 1)) for line in (RELEASE / 'SHA256SUMS').read_text().splitlines() if line)
        for name, key in ((info['zip'], 'zip_sha256'), (info['template_zip'], 'template_zip_sha256')):
            self.assertEqual(sha256(RELEASE / name), info[key], name)
            self.assertEqual(sums[name], info[key], name)
        self.assertEqual((RELEASE / info['template_zip']).stat().st_size, info['template_zip_size'])
        self.assertEqual(info['template_entries'], info['template_files'] + 1)   # template.json too
        self.assertEqual(info['template_zip_sha256'] != '', True)
        with zipfile.ZipFile(RELEASE / info['template_zip']) as z:
            self.assertTrue(all(n.startswith(f'runtime/template/{VERSION}/') for n in z.namelist()))
        if not app_pins_this():   # a later app pins a later release (.38); .37's assets stay as published
            return
        pin = (ROOT / 'src/runtime_pin_data.h').read_text()
        for line in (f'#define RUNTIME_PIN_VERSION "{VERSION}"', f'#define RUNTIME_PIN_ZIP_SHA256 "{info["zip_sha256"]}"',
                     f'#define RUNTIME_PIN_TEMPLATE_ZIP "{info["template_zip"]}"',
                     f'#define RUNTIME_PIN_TEMPLATE_ZIP_SIZE {info["template_zip_size"]}ull',
                     f'#define RUNTIME_PIN_TEMPLATE_ZIP_SHA256 "{info["template_zip_sha256"]}"',
                     f'#define RUNTIME_PIN_TEMPLATE_MANIFEST_SHA256 "{info["template_manifest_sha256"]}"',
                     f'#define RUNTIME_PIN_TEMPLATE_ENTRIES {info["template_entries"]}u',
                     f'#define RUNTIME_PIN_TEMPLATE_FILES {info["template_files"]}u'):
            self.assertIn(line, pin)
        self.assertIn(f'#define PS5PCGL_PRIVATE_RUNTIME_VERSION "{VERSION}"', (ROOT / 'src/runtime_prospero.h').read_text())

    @unittest.skipUnless(RELEASED, f'release {VERSION} not published locally (runtime_build.py publish)')
    def test_from_scratch_on_the_host(self):
        """Issue #1 (hotfix 1.4.2) for .37: an empty data folder -> the app's runtime_fetch downloads this release's runtime
        AND template assets (a local fake GitHub serving the real zips) -> the runtime check passes (full digests) -> a
        game's prefix is prepared from the installed template (game_launch stage 7)."""
        import tests.test_runtime_fetch as t
        info = json.loads((RELEASE / 'release.json').read_text())
        base = f'/sysophelper-droid/ps5pcgl/releases/download/runtime-{VERSION}/'
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            source, archive = t.network_deps.build(host=True)
            exe = work / 'h'
            subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', *SAN,
                            '-DRELEASE_FETCH_TEST=1', '-DRUNTIME_FETCH_TEST=1', '-DAPP_PATHS_TEST=1',
                            f'-DPS5PCGL_PRIVATE_RUNTIME_VERSION="{VERSION}"', '-I', str(ROOT / 'src'), '-I', str(source / 'include'),
                            '-DMBEDTLS_CONFIG_FILE="tls_config.h"', str(ROOT / 'tests/runtime_fetch_harness.c'),
                            *[str(ROOT / 'src' / f) for f in t.SOURCES], str(archive), '-o', str(exe)], check=True, timeout=600)
            pin = work / 'pin.txt'
            pin.write_text(''.join(f'{k}={info[k]}\n' for k in (
                'version', 'zip', 'zip_sha256', 'manifest_sha256', 'gbe', 'gbe_sha256', 'zip_size', 'unpacked', 'entries', 'files',
                'template_zip', 'template_zip_sha256', 'template_manifest_sha256', 'template_zip_size', 'template_unpacked',
                'template_entries', 'template_files')))
            s = t.FakeGitHub()
            try:
                s.routes[base + info['zip']] = dict(kind='redirect', to=f'https://release-assets.githubusercontent.com{t.CDN}')
                s.routes[t.CDN] = dict(kind='data', body=(RELEASE / info['zip']).read_bytes())
                s.routes[base + info['template_zip']] = dict(kind='redirect',
                                                             to=f'https://release-assets.githubusercontent.com{t.TEMPLATE_CDN}')
                s.routes[t.TEMPLATE_CDN] = dict(kind='data', body=(RELEASE / info['template_zip']).read_bytes())
                data = work / 'ps5pcgamelauncher'

                def h(*a):
                    r = subprocess.run([str(exe), *map(str, a)], capture_output=True, text=True, env=t.ENV, timeout=3600)
                    self.assertEqual(r.returncode, 0, r.stdout + r.stderr[-4000:])
                    lines = [json.loads(x) for x in r.stdout.splitlines()]
                    self.assertEqual(lines[-1], {'memory_current': 0})
                    return lines[0]
                st = h('status', data, pin, 0)
                self.assertEqual((st['state'], st['runtime_state'], st['template_state']), (1, 1, 1), st)   # missing
                r = h('fetch', '127.0.0.1', s.port, data, pin, 0)
                self.assertEqual((r['rc'], r['stage'], r['parts']), (0, 8, 3), r)     # DONE, runtime + template
                self.assertEqual(r['extracted'], info['entries'] + info['template_entries'], r)
                st = h('status', data, pin, 1)                                         # FULL: every file's digest
                self.assertEqual((st['state'], st['template_bad'], st['gbe_ok']), (0, 0, 1), st)
                self.assertEqual(st['template_files'], info['template_files'], st)
                p = h('prefix', data, pin, work / 'prefixes/steam-1')
                self.assertEqual((p['found'], p['rc'], p['files']), (1, 0, info['template_files']), p)
                self.assertTrue(p['template'].endswith(f'/runtime/template/{VERSION}'), p)
                self.assertEqual(sorted({q[0] for q in s.requests if q[0].startswith(base)}),
                                 sorted([base + info['zip'], base + info['template_zip']]))
            finally:
                s.close()


if __name__ == '__main__':
    unittest.main()
