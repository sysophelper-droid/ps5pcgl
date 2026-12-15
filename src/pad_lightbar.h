/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(platform): DualSense light bar in the colour of the focused game's cover (colour, cache, rate limit) | Pasek świetlny DualSense w kolorze okładki wybranej gry (kolor, pamięć, limit zapisów) */
#ifndef PS5PCGL_PAD_LIGHTBAR_H
#define PS5PCGL_PAD_LIGHTBAR_H
#include <stdint.h>
#include "ui_model.h"
/* docs/LIGHT_BAR.md. Pure logic (host-tested): the colour of a decoded thumbnail, a per-cover cache and the decision what the
 * pad shows each frame; the pad calls themselves are LightBarOps (input_ps5.c on the console, fakes in the tests). */
#define LIGHTBAR_NONE 0xffffffffu      /* no colour of ours: the system's (scePadResetLightBar) */
#define LIGHTBAR_GRID 32u              /* samples per axis at most (a 180 x 270 thumbnail: every 5th/8th pixel) */
#define LIGHTBAR_SIDE_MAX 4096u        /* larger images are refused (never read past a bounded thumbnail) */
#define LIGHTBAR_CACHE 64u             /* covers remembered (appid + texture), oldest replaced */
#define LIGHTBAR_WRITE_MS 100u         /* at most one colour write per 100 ms; a restore is never delayed */
#define LIGHTBAR_RETRY_MS 1000u        /* a failed write is tried again after this */
/* ui.lightbar result codes (error = value; never colours or AppIDs) */
enum { LIGHTBAR_D_FAILED = 1,      /* a light bar call failed: error = the negative SCE result (first of a series) */
       LIGHTBAR_D_RESTORED = 2,    /* the system colour back: error 1 a game starts, 2 the app went to the background, 3 exit */
       LIGHTBAR_D_BACKGROUND = 3,  /* the app's background state changed: error 0 foreground / 1 background */
       LIGHTBAR_D_STATUS = 4,      /* sceSystemServiceGetStatus failed (once): error = the SCE result - no background detection */
       LIGHTBAR_D_WRITES = 5 };    /* at exit: colour writes of the run (bounded 1000000) */
typedef struct { uint32_t appid, texture, rgb, used; } LightBarEntry;
typedef struct {
    LightBarEntry cache[LIGHTBAR_CACHE];
    uint32_t clock;
    int handle;          /* the pad handle the state below belongs to (-1 none) */
    uint32_t shown;      /* colour written last (LIGHTBAR_NONE: the system's) */
    int custom;          /* 1: a colour of ours may be on the pad (a restore is due when leaving) */
    uint64_t last_write, retry_at;
    uint32_t computed, writes, restores, failures;   /* counters (tests, aggregates) */
    int last_error;      /* last SCE result of a failed call (0 none) */
} LightBar;
typedef struct {
    int (*set)(void *context, uint32_t rgb);   /* 0 or a negative SCE result */
    int (*reset)(void *context);
    void *context;
} LightBarOps;
/* When the light bar shows a cover's colour (everything else: the system's colour). */
typedef struct {
    int enabled;         /* Ustawienia > Ogólne > "Podświetlenie pada" (default on) */
    int prefs_known;     /* the preferences are read (never a colour before "off" could be known) */
    int launching;       /* a game is being prepared, started or running (UI_LAUNCH_PREFLIGHT..WAITING) */
    int background;      /* the app is not in the foreground (system status) */
    int menu;            /* the app menu (UI 2.0) is on screen */
} LightBarState;

void lightbar_init(LightBar *lb);
int lightbar_active(const LightBarState *s);
/* 1 while a game is being prepared, started or running: UI_LAUNCH_PREFLIGHT..UI_LAUNCH_WAITING (review: one place, host-tested) */
int lightbar_launching(int launch_state);
/* The frame's state from the bridge model (ext_flags, prefs state, launch state), menu = a UI 2.0 view is on screen,
 * background = the app is not in the foreground. model NULL: nothing active. */
LightBarState lightbar_state(const UiModel *model, int menu, int background);
/* Dominant colour of an XRGB32 image (0x00RRGGBB, stride in bytes): a bounded grid of samples, near-black, near-white and grey
 * pixels left out, the strongest hue (with its neighbours) averaged, saturation boosted, full brightness. 0 and *rgb, or -1
 * (no colourful pixels, invalid image). */
int lightbar_cover_color(const uint32_t *pixels, uint32_t width, uint32_t height, uint32_t stride, uint32_t *rgb);
/* The colour of one cover, computed once per (appid, texture) and remembered; pixels NULL = not decoded: -1. */
int lightbar_lookup(LightBar *lb, uint32_t appid, uint32_t texture, const uint32_t *pixels, uint32_t width, uint32_t height,
                    uint32_t stride, uint32_t *rgb);
/* One frame: want = a colour or LIGHTBAR_NONE, handle = the pad's current handle (-1 none: nothing written, the state forgotten -
 * a new handle starts with the system colour). A colour is written when it differs, at most every LIGHTBAR_WRITE_MS; the
 * system colour comes back at once. urgent (a game is starting): a restore ignores the retry delay of an earlier failure and is
 * tried every frame until it succeeds. Returns 1 when something was written. */
int lightbar_step(LightBar *lb, uint32_t want, int handle, uint64_t now_ms, const LightBarOps *ops, int urgent);
/* The system colour back now (exit, before a game): only when a colour of ours may be on the pad. */
void lightbar_restore(LightBar *lb, const LightBarOps *ops);
#endif
