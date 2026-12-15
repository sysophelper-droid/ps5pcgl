/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Harness of src/pad_lightbar.c (tests/test_pad_lightbar.py): commands print one JSON line. */
#include "pad_lightbar.h"
#include "ui_model.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t *image(uint32_t w, uint32_t h, uint32_t fill)
{
    uint32_t *p = malloc((size_t)w * h * 4u);
    if (!p) exit(2);
    for (size_t i = 0; i < (size_t)w * h; ++i) p[i] = fill;
    return p;
}
/* "color <w> <h> <fill> [<x0> <y0> <x1> <y1> <rgb>]...": an image of fill with rectangles, its colour */
static int color(int argc, char **argv)
{
    uint32_t w = (uint32_t)strtoul(argv[2], NULL, 0), h = (uint32_t)strtoul(argv[3], NULL, 0), *p = image(w, h, (uint32_t)strtoul(argv[4], NULL, 0));
    for (int i = 5; i + 4 < argc; i += 5) {
        uint32_t x0 = (uint32_t)atoi(argv[i]), y0 = (uint32_t)atoi(argv[i + 1]), x1 = (uint32_t)atoi(argv[i + 2]), y1 = (uint32_t)atoi(argv[i + 3]);
        uint32_t c = (uint32_t)strtoul(argv[i + 4], NULL, 0);
        for (uint32_t y = y0; y < y1 && y < h; ++y) for (uint32_t x = x0; x < x1 && x < w; ++x) p[(size_t)y * w + x] = c;
    }
    uint32_t rgb = 0;
    int rc = lightbar_cover_color(p, w, h, w * 4u, &rgb);
    printf("{\"rc\":%d,\"rgb\":%u}\n", rc, rgb);
    free(p);
    return 0;
}
/* invalid inputs: never read out of bounds, -1 */
static int invalid(void)
{
    uint32_t *p = image(8, 8, 0xff0000u), rgb = 0;
    int bad = 0;
    bad += lightbar_cover_color(NULL, 8, 8, 32, &rgb) != -1 || rgb != LIGHTBAR_NONE;
    bad += lightbar_cover_color(p, 0, 8, 32, &rgb) != -1;
    bad += lightbar_cover_color(p, 8, 0, 32, &rgb) != -1;
    bad += lightbar_cover_color(p, 8, 8, 31, &rgb) != -1;    /* stride shorter than a row */
    bad += lightbar_cover_color(p, 8, 8, 34, &rgb) != -1;    /* stride not whole pixels */
    bad += lightbar_cover_color(p, LIGHTBAR_SIDE_MAX + 1u, 1, (LIGHTBAR_SIDE_MAX + 1u) * 4u, &rgb) != -1;
    bad += lightbar_cover_color(p, 8, 8, 32, NULL) != -1;
    /* a wider stride (a sub-image): only the first 4 of 8 columns are read */
    for (int y = 0; y < 8; ++y) for (int x = 4; x < 8; ++x) p[y * 8 + x] = 0x0000ffu;
    bad += lightbar_cover_color(p, 4, 8, 32, &rgb) || rgb != 0xff0000u;
    free(p);
    printf("{\"bad\":%d}\n", bad);
    return 0;
}
/* the cache: one computation per (appid, texture), "no colour" remembered, the oldest replaced */
static int cache(void)
{
    LightBar lb; lightbar_init(&lb);
    uint32_t *red = image(180, 270, 0xc01010u), *grey = image(180, 270, 0x808080u), rgb = 0;
    int bad = 0;
    bad += lightbar_lookup(&lb, 5, 1, red, 180, 270, 720, &rgb) != 0;
    uint32_t first = rgb;
    bad += lightbar_lookup(&lb, 5, 1, NULL, 0, 0, 0, &rgb) != 0 || rgb != first || lb.computed != 1;   /* remembered: pixels not needed */
    bad += lightbar_lookup(&lb, 5, 2, NULL, 0, 0, 0, &rgb) != -1 || lb.computed != 1;   /* a new texture, not decoded: nothing */
    bad += lightbar_lookup(&lb, 6, 3, grey, 180, 270, 720, &rgb) != -1 || rgb != LIGHTBAR_NONE || lb.computed != 2;
    bad += lightbar_lookup(&lb, 6, 3, grey, 180, 270, 720, &rgb) != -1 || lb.computed != 2;   /* grey remembered too */
    bad += lightbar_lookup(&lb, 0, 3, red, 180, 270, 720, &rgb) != -1 || lightbar_lookup(&lb, 7, 0, red, 180, 270, 720, &rgb) != -1;
    for (uint32_t i = 0; i < LIGHTBAR_CACHE; ++i) (void)lightbar_lookup(&lb, 100 + i, 9, red, 180, 270, 720, &rgb);
    unsigned before = lb.computed;
    (void)lightbar_lookup(&lb, 5, 1, NULL, 0, 0, 0, &rgb);   /* the oldest went */
    bad += rgb != LIGHTBAR_NONE || lb.computed != before;
    (void)lightbar_lookup(&lb, 100 + LIGHTBAR_CACHE - 1u, 9, NULL, 0, 0, 0, &rgb);
    bad += rgb == LIGHTBAR_NONE;   /* the newest stays */
    free(red); free(grey);
    printf("{\"bad\":%d,\"computed\":%u}\n", bad, lb.computed);
    return 0;
}
/* the frame decisions with fake pad calls */
static int sets, resets, fail_set, fail_reset;
static uint32_t last_rgb;
static int fake_set(void *c, uint32_t rgb) { (void)c; ++sets; last_rgb = rgb; return fail_set; }
static int fake_reset(void *c) { (void)c; ++resets; return fail_reset; }
static int steps(void)
{
    const LightBarOps ops = {fake_set, fake_reset, NULL};
    LightBar lb; lightbar_init(&lb);
    int bad = 0;
    /* active only in the menu, with the preference known and on, not launching, not in the background */
    LightBarState s = {1, 1, 0, 0, 1};
    bad += !lightbar_active(&s);
    LightBarState off = s; off.enabled = 0; bad += lightbar_active(&off);
    off = s; off.prefs_known = 0; bad += lightbar_active(&off);
    off = s; off.launching = 1; bad += lightbar_active(&off);
    off = s; off.background = 1; bad += lightbar_active(&off);
    off = s; off.menu = 0; bad += lightbar_active(&off);
    bad += lightbar_active(NULL);
    /* nothing to restore at first; no handle: nothing written */
    bad += lightbar_step(&lb, LIGHTBAR_NONE, 7, 1000, &ops, 0) != 0 || resets;
    bad += lightbar_step(&lb, 0xff0000u, -1, 1000, &ops, 0) != 0 || sets;
    /* a colour; the same again: no write */
    bad += lightbar_step(&lb, 0xff0000u, 7, 1000, &ops, 0) != 1 || sets != 1 || last_rgb != 0xff0000u;
    bad += lightbar_step(&lb, 0xff0000u, 7, 1500, &ops, 0) != 0 || sets != 1;
    /* the cursor runs over 40 covers in 1 s (a change every 25 ms): at most one write per 100 ms, the last colour arrives */
    int before = sets;
    for (uint64_t t = 2000; t < 3000; t += 25) (void)lightbar_step(&lb, 0x000100u * (uint32_t)(t / 25 % 200 + 1), 7, t, &ops, 0);
    int burst = sets - before;
    bad += burst > 11 || burst < 9;
    for (uint64_t t = 3000; t <= 3100; t += 10) (void)lightbar_step(&lb, 0x00ff00u, 7, t, &ops, 0);
    bad += last_rgb != 0x00ff00u || lb.shown != 0x00ff00u;
    /* the system colour back at once (a game starts), even right after a write */
    (void)lightbar_step(&lb, 0x0000ffu, 7, 3200, &ops, 0);
    bad += lightbar_step(&lb, LIGHTBAR_NONE, 7, 3201, &ops, 0) != 1 || resets != 1 || lb.custom || lb.shown != LIGHTBAR_NONE;
    bad += lightbar_step(&lb, LIGHTBAR_NONE, 7, 3300, &ops, 0) != 0 || resets != 1;   /* once */
    /* a failed reset is tried again (not before LIGHTBAR_RETRY_MS) */
    (void)lightbar_step(&lb, 0x0000ffu, 7, 4000, &ops, 0);
    fail_reset = -2145255422;
    bad += lightbar_step(&lb, LIGHTBAR_NONE, 7, 4001, &ops, 0) != 1 || resets != 2 || !lb.custom || lb.last_error != fail_reset;
    bad += lightbar_step(&lb, LIGHTBAR_NONE, 7, 4500, &ops, 0) != 0 || resets != 2;
    fail_reset = 0;
    bad += lightbar_step(&lb, LIGHTBAR_NONE, 7, 5001, &ops, 0) != 1 || resets != 3 || lb.custom;
    /* a failed write: tried again after LIGHTBAR_RETRY_MS, a restore still due */
    fail_set = -1;
    bad += lightbar_step(&lb, 0x112233u, 7, 6000, &ops, 0) != 1 || !lb.custom || lb.shown != LIGHTBAR_NONE;
    bad += lightbar_step(&lb, 0x112233u, 7, 6500, &ops, 0) != 0;
    fail_set = 0;
    bad += lightbar_step(&lb, 0x112233u, 7, 7000, &ops, 0) != 1 || lb.shown != 0x112233u;
    /* a new handle (pad reconnected, user switch): its system colour, the colour written again */
    int s0 = sets;
    bad += lightbar_step(&lb, 0x112233u, 9, 7001, &ops, 0) != 1 || sets != s0 + 1;
    /* exit: restore now; nothing when no colour of ours */
    int r0 = resets;
    lightbar_restore(&lb, &ops); bad += resets != r0 + 1 || lb.custom;
    lightbar_restore(&lb, &ops); bad += resets != r0 + 1;
    lightbar_restore(NULL, &ops); (void)lightbar_step(NULL, 0, 1, 0, &ops, 0);
    printf("{\"bad\":%d,\"burst\":%d,\"writes\":%u,\"restores\":%u,\"failures\":%u}\n", bad, burst, lb.writes, lb.restores, lb.failures);
    return 0;
}
/* review 1: a restore before a game never waits for the retry delay of an earlier failure */
static int urgent(void)
{
    const LightBarOps ops = {fake_set, fake_reset, NULL};
    LightBar lb; lightbar_init(&lb);
    int bad = 0; sets = resets = fail_set = fail_reset = 0;
    fail_set = -1;                                                      /* (a) a colour write fails: custom, retry in 1 s */
    bad += lightbar_step(&lb, 0xff0000u, 7, 1000, &ops, 0) != 1 || !lb.custom;
    fail_set = 0;
    bad += lightbar_step(&lb, LIGHTBAR_NONE, 7, 1100, &ops, 0) != 0 || resets;   /* not urgent: waits */
    bad += lightbar_step(&lb, LIGHTBAR_NONE, 7, 1116, &ops, 1) != 1 || resets != 1 || lb.custom;   /* Play pressed: now */
    (void)lightbar_step(&lb, 0x00ff00u, 7, 3000, &ops, 0);              /* (b) the restore on the PREFLIGHT frame fails */
    fail_reset = -2;
    bad += lightbar_step(&lb, LIGHTBAR_NONE, 7, 3100, &ops, 1) != 1 || !lb.custom;
    bad += lightbar_step(&lb, LIGHTBAR_NONE, 7, 3116, &ops, 1) != 1 || resets != 3;   /* tried again the next frame */
    fail_reset = 0;
    bad += lightbar_step(&lb, LIGHTBAR_NONE, 7, 3133, &ops, 1) != 1 || resets != 4 || lb.custom;
    bad += lightbar_step(&lb, LIGHTBAR_NONE, 7, 3150, &ops, 1) != 0 || resets != 4;   /* once restored: nothing more */
    printf("{\"bad\":%d}\n", bad);
    return 0;
}
/* review 2: the frame's state from the model - every launch state of a start is "launching" */
static int state(void)
{
    static UiModel m; memset(&m, 0, sizeof(m));
    int bad = 0;
    m.prefs.state = UI_PREFS_LOADED;
    LightBarState s = lightbar_state(&m, 1, 0);
    bad += !lightbar_active(&s) || !s.enabled || !s.prefs_known || s.launching || s.background || !s.menu;
    for (int st = 0; st < 16; ++st) {
        m.launch.state = st; s = lightbar_state(&m, 1, 0);
        int want = st == UI_LAUNCH_PREFLIGHT || st == UI_LAUNCH_CLOUD || st == UI_LAUNCH_STARTING || st == UI_LAUNCH_WAITING;
        bad += s.launching != want || lightbar_launching(st) != want || lightbar_active(&s) == want;
    }
    m.launch.state = UI_LAUNCH_RESULT; s = lightbar_state(&m, 1, 0); bad += !lightbar_active(&s);   /* back from a game */
    m.launch.state = UI_LAUNCH_IDLE;
    m.prefs.ext_flags = UI_EXT_LIGHTBAR_OFF | 0x80u; s = lightbar_state(&m, 1, 0); bad += s.enabled || lightbar_active(&s);
    m.prefs.ext_flags = 0x80u; s = lightbar_state(&m, 1, 0); bad += !s.enabled;        /* another app's bit: still on */
    m.prefs.state = UI_PREFS_LOADING; s = lightbar_state(&m, 1, 0); bad += s.prefs_known || lightbar_active(&s);
    m.prefs.state = UI_PREFS_READONLY; s = lightbar_state(&m, 1, 0); bad += !lightbar_active(&s);
    s = lightbar_state(&m, 1, 7); bad += !s.background || lightbar_active(&s);
    s = lightbar_state(&m, 0, 0); bad += lightbar_active(&s);
    s = lightbar_state(NULL, 1, 0); bad += lightbar_active(&s);
    printf("{\"bad\":%d}\n", bad);
    return 0;
}
int main(int argc, char **argv)
{
    if (argc >= 5 && !strcmp(argv[1], "color")) return color(argc, argv);
    if (argc == 2 && !strcmp(argv[1], "invalid")) return invalid();
    if (argc == 2 && !strcmp(argv[1], "cache")) return cache();
    if (argc == 2 && !strcmp(argv[1], "steps")) return steps();
    if (argc == 2 && !strcmp(argv[1], "urgent")) return urgent();
    if (argc == 2 && !strcmp(argv[1], "state")) return state();
    return 2;
}
