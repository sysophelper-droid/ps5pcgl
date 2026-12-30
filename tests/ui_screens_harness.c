/* SPDX-License-Identifier: GPL-3.0-or-later
 * UI 2.0 screens harness (tests/test_ui_screens.py): records every UI 2.0
 * view from synthetic models, rasterises it with ui_render (CPU backend) and
 * reports JSON. No network, no files except the requested PPM images.
 *
 *   ui_screens_harness views <dir>        every view -> <dir>/<name>.ppm + stats
 *   ui_screens_harness virtual            20 000 vs 60 entries: same per-frame cost
 *   ui_screens_harness perf <entries> <frames>   library scroll, CPU backend timing
 *   ui_screens_harness damage             partial redraw == full redraw
 *   ui_screens_harness geometry           grid rows/targets/window bounds
 *   ui_screens_harness flow               app_shell + screens: grid -> details -> install dialog
 *   ui_screens_harness flow2              WP-J2: settings, profile editor + key picker, Cloud dialog, launch
 */
#include "app_shell.h"
#include "cover_image.h"
#include "draw_cpu.h"
#include "game_profile.h"
#include "memory_budget.h"
#include "navigation.h"
#include "prospero_env.h"
#include "session_reason.h"
#include "ui_render.h"
#include "ui_screens.h"
#include "ui_forest.h"
#include "ui_screens_internal.h"
#include "i18n.h"
#ifdef UI_SCREENS_LANGUAGE_TEXTS
#include "steamworks_layer.h"
#endif
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* diagnostics stub: count ui.renderer events */
static int diag_count;
void diag_emit(int event, int result, int error) { (void)event; (void)result; (void)error; ++diag_count; }

#define W 1920u
#define H 1080u
static uint32_t pixels[W * H], reference[W * H];
static UiModel model;
static NetworkStatus net;
static Navigation nav;
static AppShell shell;
static UiViewState view;
static UiRender *render;
static UiForest forest;
static uint32_t catalog_total = 60;
static SettingsStatus fake_settings;
static unsigned settings_draft;
static int controller = 1;
static int transitions;   /* item 60: UiFrameInput.transitions of frame() (the Vulkan backend animates view changes) */
static const IssueReportView *report;
static const char *const names[] = {"Hollow Knight", "Celeste", "Wiedźmin 3: Dziki Gon — Edycja Kompletna Gry Roku",
    "Stardew Valley", "Hades", "Dead Cells", "Ori and the Will of the Wisps", "Terraria", "Żółw Ninja", "Factorio",
    "RimWorld", "Slay the Spire", "Into the Breach", "FTL: Faster Than Light", "Undertale", "Cuphead", "Disco Elysium",
    "Inside", "日本語のゲーム", "Ąę ółż test"};
#define NAME_COUNT (sizeof(names) / sizeof(names[0]))

static uint64_t now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

/* ---------- synthetic covers ---------- */
static uint32_t cover_pixels[4][COVER_PIXELS];
static void make_covers(void)
{
    static const uint32_t tops[4] = {0x2a4b8d, 0x7b2d4f, 0x2b6b3a, 0x4a2d7b}, bottoms[4] = {0xe8a33d, 0x4fc1b0, 0xe8dcc0, 0xf06a5a};
    for (int k = 0; k < 4; ++k)
        for (int y = 0; y < COVER_HEIGHT; ++y)
            for (int x = 0; x < COVER_WIDTH; ++x) {
                uint32_t a = tops[k], b = bottoms[k], out = 0;
                for (int s = 0; s < 24; s += 8) {
                    uint32_t ca = a >> s & 255u, cb = b >> s & 255u;
                    uint32_t v = (ca * (uint32_t)(COVER_HEIGHT - y) + cb * (uint32_t)y) / COVER_HEIGHT;
                    if (((x / 15) + (y / 15)) % 2 && y > 60) v = v * 3 / 4;
                    out |= v << s;
                }
                if (y > 20 && y < 36 && x > 20 && x < 160) out = 0xf0f0f0;
                cover_pixels[k][y * COVER_WIDTH + x] = out;
            }
}
/* Strict covers (views after a return from a game): like the bridge, only a cover that
 * ui_view_covers asked for this frame is ready; the others stay placeholders. */
static int strict_covers;
static uint32_t requested[48];
static unsigned requested_count;
static int cover_lookup(const void *context, uint32_t appid, uint32_t *texture)
{
    (void)context;
    if (strict_covers) {
        int asked = 0;
        for (unsigned i = 0; i < requested_count; ++i) asked |= requested[i] == appid;
        if (!asked) return COVER_LOADING;
    }
    if (appid % 9 == 0) return COVER_UNAVAILABLE;
    if (appid % 11 == 0) return COVER_LOADING;
    *texture = 0x100u + appid % 4u;
    return COVER_READY;
}
/* High-resolution covers (details 420x630, carousel 300x450, hero 960x310): fine detail a thumbnail lacks
 * (1-pixel lines, a text-like stripe), only in the views that turn them on. */
static int large_covers;
static int cloud_pending_view;   /* details: an upload after a session still waits */
static int providers_view;       /* item 66: aggregated library (Steam, Epic, GOG, local ids) */
static int local_view;           /* docs/LOCAL_GAMES.md: only local games (USB Games folder), no account */
static int desc_view;            /* docs/GAME_DESCRIPTIONS.md: 1 a description, 2 "Brak opisu", 3 local game matched automatically,
                                  * 4 loading, 5 none, 6 failed (tab "Opis", 2026-10-30) */
/* Cover picker: five Steam assets and two SteamGridDB grids (previews from the synthetic covers). */
static void pick_model(int state, int sgdb, int chosen)
{
    UiCoverPick *p = &model.cover_pick;
    memset(p, 0, sizeof(*p));
    p->appid = 1006; p->state = (uint8_t)state; p->sgdb = (uint8_t)sgdb;
    if (state != UI_PICK_READY) return;
    static const uint8_t kinds[] = {UI_PICK_KIND_STEAM_2X, UI_PICK_KIND_STEAM_1X, UI_PICK_KIND_STEAM_HEADER, UI_PICK_KIND_STEAM_CAPSULE,
                                    UI_PICK_KIND_STEAM_HERO, UI_PICK_KIND_SGDB, UI_PICK_KIND_SGDB};
    p->count = sgdb == UI_SGDB_OK ? 7u : 5u;
    for (unsigned i = 0; i < p->count; ++i) {
        UiCoverCandidate *c = &p->items[i];
        c->kind = kinds[i]; c->state = i == 3 ? COVER_UNAVAILABLE : COVER_READY;
        c->texture = c->state == COVER_READY ? (i % 2 ? 0x200u : 0x100u + i % 4u) : 0;
        if (c->kind == UI_PICK_KIND_SGDB) { c->width = i == 5 ? 600 : 660; c->height = i == 5 ? 900 : 930; }
        c->chosen = (int)i == chosen;
    }
    p->custom = chosen >= 0;
}
static uint32_t large_pixels[3][COVER_HERO_WIDTH * COVER_HERO_HEIGHT];
static const unsigned large_size[3][2] = {{COVER_DETAIL_WIDTH, COVER_DETAIL_HEIGHT}, {COVER_CAROUSEL_WIDTH, COVER_CAROUSEL_HEIGHT},
                                          {COVER_HERO_WIDTH, COVER_HERO_HEIGHT}};
static void make_large_covers(void)
{
    for (unsigned k = 0; k < 3; ++k) {
        unsigned w = large_size[k][0], h = large_size[k][1];
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < w; ++x) {
                uint32_t r = 40u + 180u * x / w, g = 30u + 150u * y / h, b = k == 2 ? 140u : 90u + 60u * (x + y) / (w + h);
                if ((x + y) % 7u == 0) r = g = b = 235u;                       /* hairlines */
                if (y > h / 10u && y < h / 10u + 24u && x > w / 8u && x < w - w / 8u && (x / 3u) % 3u) r = g = b = 250u;   /* "title" */
                large_pixels[k][y * w + x] = r << 16 | g << 8 | b;
            }
    }
}
static int large_lookup(const void *context, uint32_t appid, int kind, uint32_t *texture)
{
    (void)context;
    if (!large_covers || appid % 9 == 0 || appid % 11 == 0) return COVER_NONE;
    if (kind < COVER_KIND_DETAIL || kind > COVER_KIND_HERO) return COVER_NONE;
    *texture = 0x200u + (uint32_t)kind - 1u;
    return COVER_READY;
}
static int texture_lookup(void *context, uint32_t texture, DlTexture *out)
{
    (void)context;
    if (texture >= 0x200u && texture <= 0x202u) {
        unsigned k = texture - 0x200u;
        out->pixels = large_pixels[k]; out->width = large_size[k][0]; out->height = large_size[k][1];
        out->stride = large_size[k][0] * 4u; out->format = DL_TEXTURE_XRGB32;
        return 0;
    }
    if (texture < 0x100u || texture > 0x103u) return -1;
    out->pixels = cover_pixels[texture - 0x100u];
    out->width = COVER_WIDTH; out->height = COVER_HEIGHT; out->stride = COVER_WIDTH * 4; out->format = DL_TEXTURE_XRGB32;
    return 0;
}

/* ---------- synthetic model ---------- */
static void game(UiGame *g, uint32_t index)
{
    memset(g, 0, sizeof(*g));
    g->appid = 1000u + index;
    if (providers_view) g->appid = GAME_ID(index % 3 == 1 ? PROVIDER_EPIC : index % 7 == 5 ? PROVIDER_GOG : index == 9 ? PROVIDER_LOCAL : PROVIDER_STEAM, 1000u + index);
    if (local_view) g->appid = GAME_ID(PROVIDER_LOCAL, 1000u + index);
    snprintf(g->name, sizeof(g->name), "%s", index < NAME_COUNT ? names[index] : "");
    if (index >= NAME_COUNT) snprintf(g->name, sizeof(g->name), "%c gra %05u", 'A' + (int)(index * 26u / (catalog_total ? catalog_total : 1u)), index);
    g->has_playtime = index % 5 != 0; g->playtime_minutes = index * 37u;
    g->app_type = index % 13 == 12 ? 1 : 0;
    g->favorite = index % 7 == 3;
    g->install = index % 5 == 1 ? UI_INSTALL_INSTALLED : index == 4 ? UI_INSTALL_DOWNLOADING : index == 10 ? UI_INSTALL_PAUSED :
                 index == 15 ? UI_INSTALL_BROKEN : UI_INSTALL_NONE;
    g->progress = index == 4 ? 42 : index == 10 ? 77 : UI_PROGRESS_UNKNOWN;
    if (local_view) { g->install = UI_INSTALL_INSTALLED; g->progress = UI_PROGRESS_UNKNOWN; g->has_playtime = 0; g->playtime_minutes = 0; g->app_type = 0; }
}
static void base_model(void)
{
    memset(&model, 0, sizeof(model));
    model.account = UI_ACCOUNT_READY; model.online = 1; model.library = UI_LIBRARY_READY;
    model.tab = UI_TAB_ALL; model.sort = 1; /* SORT_NAME_ASC */
    model.total = catalog_total;
    for (int i = 0; i < UI_TAB_COUNT; ++i) model.tab_counts[i] = catalog_total / (uint32_t)(i + 1);
    model.tab_counts[UI_TAB_ATTENTION] = 0;
    model.tab_counts[UI_TAB_INSTALLED] = 4; model.tab_counts[UI_TAB_FAVORITES] = 3; model.tab_counts[UI_TAB_OTHER] = 12;   /* item 2 */
    model.carousel_kind = UI_CAROUSEL_RECENT; model.carousel_count = 8;
    for (uint32_t i = 0; i < 8; ++i) game(&model.carousel[i], i * 5u + 1u);
    model.downloads_feature = UI_FEATURE_READY; model.download_count = 3;
    for (uint32_t i = 0; i < 3; ++i) {
        UiDownload *d = &model.downloads[i];
        d->appid = 1004u + i * 6u; d->state = i == 0 ? UI_INSTALL_DOWNLOADING : i == 1 ? UI_INSTALL_PAUSED : UI_INSTALL_QUEUED;
        d->target_id = i == 1 ? 1u : 16u;
        d->progress = i == 0 ? 42 : i == 1 ? 77 : UI_PROGRESS_UNKNOWN; d->active = i == 0;
        d->bytes_total = i == 2 ? 0 : 12ull << 30; d->bytes_done = d->bytes_total / 100u * d->progress;
        d->rate = i == 0 ? 23u << 20 : 0; d->eta_seconds = i == 0 ? 3725 : UI_UNKNOWN;
        snprintf(d->status, sizeof(d->status), "%s", i == 0 ? "Instalacja · Pobieranie plików" : i == 1 ? "Instalacja · Wstrzymane" : "Instalacja · W kolejce");
        snprintf(d->name, sizeof(d->name), "%s", names[(4 + i * 6) % NAME_COUNT]);
        if (i == 2) { d->error = 2; d->retry_seconds = 25; snprintf(d->hint, sizeof(d->hint), "Błąd sieci — sprawdź połączenie"); }
    }
    model.install_feature = model.manage_feature = UI_FEATURE_READY;
    model.favorites_loaded = 1; model.storage_ready = 1; model.target_count = 3;
    static const char *const labels[] = {"Pamięć wewnętrzna", "USB 1", "USB 2"};
    for (uint32_t i = 0; i < 3; ++i) {
        UiTarget *t = &model.targets[i];
        t->id = i ? 16u + i - 1u : 1u; t->kind = i ? 2 : 1; t->status = i == 2 ? 3 : 0; t->fs = i ? 1 : 3;
        t->total_bytes = i == 1 ? 1000ull << 30 : 825ull << 30; t->free_bytes = i == 1 ? 640ull << 30 : 12ull << 30;
        t->is_default = i == 1; snprintf(t->label, sizeof(t->label), "%s", labels[i]);
    }
    model.default_target = 16;
}
/* Bridge stand-in: window + detail from the request. */
static int size_unknown_view;   /* wave 4: the size query timed out ("Rozmiar nieznany") */
static int unsupported_view;    /* Epic A: a game of a publisher's launcher ("Nieobsługiwane: wymaga launchera wydawcy") */
static int eos_view;            /* Epic B: an installed Epic game built on Epic Online Services */
static int gog_view;            /* GOG A: a GOG game without a Windows version ("Zainstaluj…" disabled: wkrótce) */
static int family_case,family_install;
static int tile_view;           /* 2026-10-28: UI_TILE_* of the game on the details screen */
static int last_view;           /* night 2026-11-15 P1: the details show "Ostatnia sesja: ..." (missing MFC) */
static void sync_model(const UiViewRequest *r)
{
    uint32_t first = r->window_first, count = r->window_count;
    if (first > model.total) first = model.total;
    if (count > model.total - first) count = model.total - first;
    if (count > UI_WINDOW_MAX) count = UI_WINDOW_MAX;
    model.window_first = first; model.window_count = count;
    for (uint32_t i = 0; i < count; ++i) game(&model.window[i], first + i);
    if (model.tab == UI_TAB_ATTENTION)
        for (uint32_t i = 0; i < count; ++i) model.window[i].attention = (uint8_t)(1 + (first+i) % (UI_CHECK_COUNT-1));
    if (family_install && count) {
        model.window[0].install = family_install;
        model.window[0].family = family_case == 1;
    }
    if (r->detail_appid && r->detail_appid != model.detail.game.appid) {
        memset(&model.detail, 0, sizeof(model.detail));
        game(&model.detail.game, GAME_ID_LOCAL(r->detail_appid) - 1000u);
        if (family_install) model.detail.game.install = family_install;
        model.detail.game.family = family_case == 1; model.detail.game.no_access = family_case == 2;
        model.detail.valid = 1; model.detail.has_sync = 1; model.detail.synchronized_at = 1761300000;
        model.detail.required_bytes = 23ull << 30; model.detail.has_profile = 1; model.detail.compat = 1;
        model.detail.drm = 2; model.detail.cloud = 1; model.detail.last_played = 1761200000;
        if (model.detail.game.install == UI_INSTALL_INSTALLED) { model.detail.target_id = 16; model.detail.size_on_disk = 21ull << 30; }
        if (size_unknown_view) { model.detail.required_bytes = 0; model.detail.size_unknown = 1; }
        if (cloud_pending_view) { model.detail.cloud = 0; model.detail.cloud_pending = 1; }
        if (unsupported_view) { model.detail.unsupported = 1; model.detail.required_bytes = 0; }
        if (eos_view) model.detail.eos = 1;
        if (gog_view) { model.detail.unsupported = 2; model.detail.required_bytes = 0; model.detail.size_unknown = 1; model.detail.drm = 0; model.detail.cloud = 0; }
        if (local_view) { model.detail.drm = 1; model.detail.cloud = 0; model.detail.has_sync = 0; model.detail.required_bytes = 0;
                          model.detail.target_id = 17; model.detail.size_on_disk = 3ull << 30; }
        if (desc_view == 1 || desc_view == 3) {
            model.detail.desc_state = UI_DESC_READY;
            snprintf(model.detail.description, sizeof(model.detail.description), "%s",
                     "Przemierzaj rozległy, ręcznie malowany świat, poznawaj nowych przyjaciół i stawiaj czoła potężnym wrogom w opowieści "
                     "o odwadze i przeznaczeniu. Zmierz się z wymagającymi walkami, rozwiązuj zagadki i odkrywaj sekrety Niwen — krainy pełnej "
                     "tajemnic, w której każdy wybór ma znaczenie. Zażółć gęślą jaźń: polskie znaki w opisie gry.");
            /* The tab "Opis": paragraphs, a list and more lines than the panel shows (scroll bar). */
            model.detail.full_state = UI_DESC_READY; model.detail.full_revision = 7;
            snprintf(model.detail.full_description, sizeof(model.detail.full_description), "%s",
                     "O grze\n\nPrzemierzaj rozległy, ręcznie malowany świat, poznawaj nowych przyjaciół i stawiaj czoła potężnym wrogom w "
                     "opowieści o odwadze i przeznaczeniu. Zmierz się z wymagającymi walkami, rozwiązuj zagadki i odkrywaj sekrety Niwen — "
                     "krainy pełnej tajemnic, w której każdy wybór ma znaczenie.\n\nNajważniejsze cechy:\n"
                     "– Ręcznie malowana grafika i orkiestrowa ścieżka dźwiękowa\n– Ponad 30 umiejętności do odkrycia\n"
                     "– Zażółć gęślą jaźń — ZAŻÓŁĆ GĘŚLĄ JAŹŃ: polskie znaki w opisie gry\n– Dziesiątki ukrytych miejsc i wyzwań\n\n"
                     "Nowa przygoda\nOri wyrusza w podróż, by odkryć prawdziwe przeznaczenie. Każda kraina skrywa nowe zagrożenia, "
                     "sojuszników i sekrety, a decyzje gracza zmieniają losy mieszkańców lasu.\n\nWymagania: kontroler zalecany.");
        } else if (desc_view == 2) model.detail.desc_state = UI_DESC_MISSING;
        else if (desc_view >= 4) {
            static const uint8_t states[3] = {UI_DESC_LOADING, UI_DESC_MISSING, UI_DESC_ERROR};
            model.detail.desc_state = model.detail.full_state = states[desc_view - 4];
        }
        if (desc_view == 3) { model.detail.local_match = UI_LOCAL_MATCH_AUTO; model.detail.local_steam_appid = 1057090; model.detail.local_root = 1; }
        model.detail.tile = (uint8_t)tile_view;
        if (last_view) { model.detail.last_code = SESSION_REASON_MISSING_MFC; model.detail.last_vc = 2005;
                         snprintf(model.detail.last_name, sizeof(model.detail.last_name), "%s", "MFC80.DLL"); }
    }
    ++model.revision;
}

typedef struct { int missing, errors, animating; uint32_t instances, dropped, invalid; uint64_t record_us, raster_us; int kind; uint32_t stack; } Frame;
static Frame frame(uint64_t now)
{
    Frame f;
    memset(&f, 0, sizeof(f));
    UiViewRequest request;
    ui_view_request(&view, &nav, &shell, &model, now, &request);
    sync_model(&request);
    nav_grid(&nav, model.total, UI_GRID_COLUMNS);
    nav_carousel(&nav, model.carousel_count);
    nav_list(&nav, app_shell_list_count(&shell, &nav, &model));
    requested_count = ui_view_covers(&view, &nav, &shell, &model, requested, 48u);
    uint64_t t0 = now_us();
    DrawList *dl = ui_render_begin(render);
    UiFrameInput in = {.dl = dl, .forest_texture = ui_forest_prepare(&forest, ui_prefs_theme(&model.prefs)), .atlas = ui_render_atlas(render), .nav = &nav, .shell = &shell, .model = &model,
                       .cover = cover_lookup, .cover_context = NULL, .cover_large = large_lookup, .build = "abcdef123456", .now = now,
                       .controller = controller, .network = &net, .settings = &fake_settings,
                       .settings_draft = settings_draft, .wall_seconds = 1761300000u, .transitions = transitions, .report = report};
    UiFrameResult res;
    if (ui_screen_draw(&view, &in, &res)) { fprintf(stderr, "draw failed %d\n", errno); exit(3); }
    uint64_t t1 = now_us();
    DrawCpuSources sources = {ui_render_atlas(render), texture_lookup, NULL};
    ui_forest_sources(&forest, &sources);
    if (ui_render_cpu(render, pixels, W, H, &sources) < 0) { fprintf(stderr, "raster failed\n"); exit(4); }
    uint64_t t2 = now_us();
    DlStats ds;
    dl_stats(dl, &ds);
    UiRenderStats rs;
    ui_render_stats(render, &rs);
    f.missing = res.missing; f.errors = res.errors; f.animating = res.animating;
    f.instances = ds.instances; f.dropped = ds.dropped; f.invalid = ds.invalid + rs.last_cpu.invalid;
    f.record_us = t1 - t0; f.raster_us = t2 - t1; f.kind = rs.last_kind; f.stack = ds.stack_errors + ds.depth;
    return f;
}
/* app_shell over the synthetic model (UI 2.0) */
static AppActions tick(unsigned buttons, uint64_t *clock)
{
    *clock += 40;
    UiViewRequest request;
    ui_view_request(&view, &nav, &shell, &model, *clock, &request);
    sync_model(&request);
    nav_grid(&nav, model.total, UI_GRID_COLUMNS);
    nav_carousel(&nav, model.carousel_count);
    nav_list(&nav, app_shell_list_count(&shell, &nav, &model));
    Navigation before = nav;
    InputSample in = {buttons, 128, 128, 1};
    nav_update(&nav, &in, *clock);
    return app_shell_update_ui(&shell, &nav, &before, &net, &model);
}
static AppActions press(unsigned b, uint64_t *clock) { (void)tick(0, clock); return tick(b, clock); }

static void write_ppm(const char *dir, const char *name)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s.ppm", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) { perror("ppm"); exit(5); }
    fprintf(f, "P6\n%u %u\n255\n", W, H);
    static unsigned char row[W * 3];
    for (uint32_t y = 0; y < H; ++y) {
        for (uint32_t x = 0; x < W; ++x) {
            uint32_t p = pixels[y * W + x];
            row[x * 3] = (unsigned char)p; row[x * 3 + 1] = (unsigned char)(p >> 8); row[x * 3 + 2] = (unsigned char)(p >> 16);
        }
        fwrite(row, 1, sizeof(row), f);
    }
    fclose(f);
}
/* docs/I18N.md: capture of the texts drawn (dl_text_capture) per view - in xx-long every catalogue text starts with '[',
 * in en a text with Polish letters did not come from the catalogue. */
static char capture_lang[16];
#define CAPTURE_TEXTS 256u
static char capture_texts[CAPTURE_TEXTS][160];
static uint8_t capture_cut[CAPTURE_TEXTS];
static unsigned capture_count, capture_truncated;
static void capture_text(void *context, const char *text, int cut)
{
    (void)context;
    if (!text[0]) return;
    for (unsigned i = 0; i < capture_count; ++i) {
        size_t n = strlen(capture_texts[i]);   /* a long text is kept shortened: the same prefix is the same text */
        if (!strncmp(capture_texts[i], text, n) && (!text[n] || n + 8 >= sizeof(capture_texts[i]))) { capture_cut[i] |= (uint8_t)cut; return; }
    }
    if (capture_count >= CAPTURE_TEXTS) return;
    char *s = capture_texts[capture_count];
    snprintf(s, sizeof(capture_texts[0]), "%s", text);
    size_t n = strlen(s);
    if (n == sizeof(capture_texts[0]) - 1) {   /* cut at a character boundary (the report is JSON) */
        while (n && ((unsigned char)s[n - 1] & 0xc0u) == 0x80u) --n;
        if (n && (unsigned char)s[n - 1] >= 0xc0u) --n;
        s[n] = 0;
    }
    capture_cut[capture_count++] = (uint8_t)cut;
}
static int capture_in_catalog(const char *text)
{
    if (!strcmp(capture_lang, "xx-long")) return text[0] == '[';
    static const char *const polish[] = {"ą", "ć", "ę", "ł", "ń", "ó", "ś", "ź", "ż", "Ą", "Ć", "Ę", "Ł", "Ń", "Ó", "Ś", "Ź", "Ż"};
    for (unsigned i = 0; i < sizeof(polish) / sizeof(polish[0]); ++i) if (strstr(text, polish[i])) return 0;
    return 1;
}
static void json_string(FILE *f, const char *s)
{
    fputc('"', f);
    for (; *s; ++s) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') fprintf(f, "\\%c", c);
        else if (c == '\n') fputs("\\n", f);
        else if (c < 0x20) fprintf(f, "\\u%04x", c);
        else fputc(c, f);
    }
    fputc('"', f);
}
static char *capture_json; static size_t capture_json_size; static FILE *capture_out;   /* open_memstream of the report */
static void capture_view(const char *name, int first)
{
    if (!capture_out) return;
    fprintf(capture_out, "%s{\"name\":", first ? "" : ","); json_string(capture_out, name);
    for (int pass = 0; pass < 2; ++pass) {
        fprintf(capture_out, pass ? ",\"catalog\":[" : ",\"literals\":[");
        int any = 0;
        for (unsigned i = 0; i < capture_count; ++i) {
            if (capture_in_catalog(capture_texts[i]) != pass) continue;
            if (any) fputc(',', capture_out);
            json_string(capture_out, capture_texts[i]); any = 1;
            if (pass && capture_cut[i]) ++capture_truncated;
        }
        fputc(']', capture_out);
    }
    fprintf(capture_out, ",\"cut\":[");   /* catalogue texts drawn shortened (ui_text_fit and friends) */
    for (unsigned i = 0, any = 0; i < capture_count; ++i) {
        if (!capture_cut[i] || !capture_in_catalog(capture_texts[i])) continue;
        if (any) fputc(',', capture_out);
        json_string(capture_out, capture_texts[i]); any = 1;
    }
    fputc(']', capture_out);
    fputc('}', capture_out);
    capture_count = 0;
}
/* Texts the bridge makes in the active language (docs/I18N.md section 9). Polish: the fixed texts the goldens were made
 * with; any other language (en views, capture): through the catalogue, the way ui_bridge does it (download status and
 * hint, storage names, game language names and the automatic choice). */
static const char *view_lang;    /* views(): language of the English pass, NULL = Polish */
static int harness_pl(void) { return !strcmp(i18n_language(), "pl"); }
static void download_status(UiDownload *d, unsigned state)
{
    I18N_FORMAT(d->status, sizeof(d->status), I18N_BRIDGE_DOWNLOAD_STATUS, I18N_ARG_STR("operation", i18n_text(I18N_MOD_DOWNLOAD_OP_INSTALL)),
                I18N_ARG_STR("state", i18n_text(state)));
}
static void bridge_texts(void)
{
    static const unsigned language_keys[] = {I18N_KEY_COUNT, I18N_MOD_GAME_LANGUAGE_POLISH, I18N_MOD_GAME_LANGUAGE_ENGLISH,
                                             I18N_MOD_GAME_LANGUAGE_GERMAN, I18N_MOD_GAME_LANGUAGE_FRENCH, I18N_MOD_GAME_LANGUAGE_SPANISH};
    static const char *const names[] = {"", "polski", "angielski", "niemiecki", "francuski", "hiszpański"};
    int pl = harness_pl();
    for (unsigned i = 1; i < sizeof(names) / sizeof(names[0]); ++i)
        snprintf(model.language_names[i], sizeof(model.language_names[i]), "%s", pl ? names[i] : i18n_text(language_keys[i]));
    if (pl) { snprintf(model.language_label, sizeof(model.language_label), "Automatycznie (polski)"); return; }
    I18N_FORMAT(model.language_label, sizeof(model.language_label), I18N_BRIDGE_GAME_LANGUAGE_AUTO,
                I18N_ARG_STR("language", i18n_text(I18N_MOD_GAME_LANGUAGE_POLISH)));
    download_status(&model.downloads[0], I18N_MOD_DOWNLOAD_PHASE_DOWNLOAD);
    download_status(&model.downloads[1], I18N_MOD_DOWNLOAD_STATE_PAUSED);
    download_status(&model.downloads[2], I18N_MOD_DOWNLOAD_STATE_QUEUED);
    I18N_FORMAT(model.downloads[2].hint, sizeof(model.downloads[2].hint), I18N_BRIDGE_DOWNLOAD_ERROR_ADVICE,
                I18N_ARG_STR("error", i18n_text(I18N_MOD_DOWNLOAD_ERROR_NETWORK)), I18N_ARG_STR("advice", i18n_text(I18N_MOD_DOWNLOAD_HINT_CHECK_NETWORK)));
    for (uint32_t i = 0; i < model.target_count && i < 3; ++i) {
        UiTarget *t = &model.targets[i];
        if (!i) (void)i18n_format(t->label, sizeof(t->label), I18N_MOD_STORAGE_TARGET_INTERNAL, NULL, 0);
        else I18N_FORMAT(t->label, sizeof(t->label), I18N_MOD_STORAGE_TARGET_USB, I18N_ARG_UINT("number", i));
    }
}
static void setup(uint32_t total)
{
    catalog_total = total;
    nav_init(&nav); nav_set_ui2(&nav, 1); nav.connected = nav.armed = 1;
    app_shell_init(&shell); shell.startup_checked = 1;
    ui_view_init(&view);
    base_model();
    memset(&net, 0, sizeof(net));
    net.auth_state = 3; net.catalog = 1; net.licenses_state = 2; net.licenses_total = total; net.native_backend = 1;
    net.auth_present = 1; net.phase = NET_READY; net.elapsed_ms = 412; net.dns_ok = 1;
    snprintf(net.auth_steam_id, sizeof(net.auth_steam_id), "76561190000000001");
    memset(&fake_settings, 0, sizeof(fake_settings));
    fake_settings.state = SETTINGS_LOADED; fake_settings.startup_tile = 2; fake_settings.free_mib = 4096;
    fake_settings.directory_mode = 0700; fake_settings.file_mode = 0600; fake_settings.generation = 3; fake_settings.revision = 1;
    settings_draft = 2; controller = 1;
    i18n_set_system(16 /* SCE: Polish */); (void)i18n_set_preference("auto");   /* "Język aplikacji": Systemowy (Polski) */
    if (capture_lang[0]) (void)i18n_set_language(capture_lang);                  /* capture: every view in that language */
    else if (view_lang) (void)i18n_set_language(view_lang);                       /* views(): the English pass ("-en") */
    model.prefs.state = UI_PREFS_LOADED; model.profile_feature = UI_FEATURE_READY; model.cloud_feature = UI_FEATURE_READY;
    model.cover_feature = UI_FEATURE_READY; model.sgdb_key = UI_SGDB_KEY_NONE;
    model.renderer_backend = 0; snprintf(model.data_root, sizeof(model.data_root), "/data/ps5steam");
    /* 2026-10-28: covers/cache rows */
    model.covers_feature = model.cache_feature = UI_FEATURE_READY;
    bridge_texts();
}
/* Synthetic QR-like pattern (finder squares + noise); qr_code.c is not needed here. */
static void fake_qr(SteamQRCode *q, unsigned size)
{
    memset(q, 0, sizeof(*q));
    q->size = size;
    uint32_t seed = 0x12345u;
    for (unsigned y = 0; y < size; ++y)
        for (unsigned x = 0; x < size; ++x) {
            seed = seed * 1103515245u + 12345u;
            int finder = (x < 7 && y < 7) || (x >= size - 7 && y < 7) || (x < 7 && y >= size - 7);
            unsigned fx = x >= size - 7 ? x - (size - 7) : x, fy = y >= size - 7 ? y - (size - 7) : y;
            q->modules[y * size + x] = finder ? (uint8_t)(fx == 0 || fy == 0 || fx == 6 || fy == 6 || (fx >= 2 && fx <= 4 && fy >= 2 && fy <= 4))
                                              : (uint8_t)(seed >> 16 & 1u);
        }
}
static void profile_model(uint32_t appid)
{
    UiProfileEdit *p = &model.profile;
    memset(p, 0, sizeof(*p));
    p->appid = appid; p->state = UI_PROFILE_READY; p->mode = 2; p->preset = 2; p->mouse_stick = 2; p->deadzone = 20; p->trigger_deadzone = 0; p->rumble = 100; p->mouse_speed = 1200;
    p->existed = 1; p->dirty = 1;
    static const uint16_t binds[UI_BIND_COUNT] = {0x20, 'C', 'R', 'E', 'Q', 'F', 0x101, 0x100, 0x10, 0x102, '1', '2', '3', '4', 0x1b, 0x09, 'M',
                                                  'W', 'S', 'A', 'D', 0, 0, 0, 0};
    memcpy(p->bindings, binds, sizeof(binds));
    p->input_auto = 0; p->auto_mode = 0; p->arch = 64; p->exe_auto = p->args_auto = p->dir_auto = 1;
    snprintf(p->executable, sizeof(p->executable), "bin/x64/Witcher3.exe"); memcpy(p->detected_executable, p->executable, sizeof(p->executable));
    snprintf(p->arguments, sizeof(p->arguments), "-skipintro -lang=pl"); memcpy(p->detected_arguments, p->arguments, sizeof(p->arguments));
    snprintf(p->working_dir, sizeof(p->working_dir), "bin/x64"); memcpy(p->detected_dir, p->working_dir, sizeof(p->working_dir));
    p->detected = 1; p->detected_graphics = 1;
    /* "Język gry": automatic, the game has English, German, French (no Polish: a launch uses English) */
    p->language_state = UI_GAME_LANG_READY; p->language_count = 3; p->language_choices[0] = 2; p->language_choices[1] = 3; p->language_choices[2] = 4;
    p->language_wanted = 1; p->language_effective = 2; p->language_reason = 2;
}
/* Installed files of the game for the pickers. */
static void files_model(uint32_t appid)
{
    UiProfileFiles *f = &model.profile_files;
    memset(f, 0, sizeof(*f));
    f->appid = appid; f->state = UI_FILES_READY;
    static const struct { const char *path; uint64_t size; uint8_t role, arch; } files[] = {
        {"bin/x64/Witcher3.exe", 74ull << 20, 0, 64}, {"bin/x86/Witcher3_dx11.exe", 61ull << 20, 0, 32},
        {"bin/config/r4Launcher.exe", 3ull << 20, 1, 64}, {"redkit/RedKitConfig.exe", 9ull << 20, 1, 64},
        {"_CommonRedist/vcredist_x64.exe", 14ull << 20, 4, 64}};
    for (unsigned i = 0; i < sizeof(files) / sizeof(files[0]); ++i) {
        snprintf(f->files[i].path, sizeof(f->files[i].path), "%s", files[i].path);
        f->files[i].size = files[i].size; f->files[i].role = files[i].role; f->files[i].arch = files[i].arch;
    }
    f->file_count = f->files_total = 5;
    static const char *const dirs[] = {"", "bin/x64", "bin/x86", "bin/config", "redkit", "_CommonRedist", "content", "content/content0"};
    for (unsigned i = 0; i < sizeof(dirs) / sizeof(dirs[0]); ++i) snprintf(f->dirs[i], sizeof(f->dirs[i]), "%s", dirs[i]);
    f->dir_count = 8; f->dirs_total = 42;
}
static int check(const Frame *f, const char *name)
{
    if (f->missing || f->errors || f->dropped || f->invalid) {
        fprintf(stderr, "%s: missing %d errors %d dropped %u invalid %u\n", name, f->missing, f->errors, f->dropped, f->invalid);
        return 1;
    }
    return 0;
}

/* Item 66: the library of three platforms with their tabs (Steam, Epic, GOG). */
static void providers_model(void)
{
    providers_view = 1; model.providers = (1u << PROVIDER_STEAM) | (1u << PROVIDER_EPIC) | (1u << PROVIDER_GOG);
    model.tab_counts[UI_TAB_STEAM] = 31; model.tab_counts[UI_TAB_EPIC] = 20; model.tab_counts[UI_TAB_GOG] = 9;
    for (uint32_t i = 0; i < 8; ++i) game(&model.carousel[i], i * 5u + 1u);
}
/* Konto Steam (docs/STEAM_LIBRARY_SYNC.md): a library of 523 games synchronized on 2026-10-29. */
static void steam_synced(void)
{
    memset(&model.steam_sync, 0, sizeof(model.steam_sync));
    model.steam_sync.state = UI_STEAM_SYNC_READY; model.steam_sync.games = 523; model.steam_sync.synchronized_at = 1793232000u;
}
/* 1.4.3 UX round: the console state of the first 1.4.3 trial - Steam, Epic Games and GOG signed in, every feature of the build
 * (offline installers, updates and download servers, data cleanup, covers, tiles), runtime .37 with every capability, the test
 * channel on: every row of every group and of Konta is drawn. */
static void full_state(void)
{
    model.account = UI_ACCOUNT_READY; snprintf(model.steam_name, sizeof(model.steam_name), "%s", "Gracz Steam");
    model.epic.feature = UI_FEATURE_READY; model.epic.state = UI_EPIC_SIGNED_IN; model.epic.sync = UI_EPIC_SYNC_READY;
    snprintf(model.epic.display_name, sizeof(model.epic.display_name), "%s", "Gracz Żółw");
    model.gog.feature = UI_FEATURE_READY; model.gog.state = UI_EPIC_SIGNED_IN; model.gog.sync = UI_GOG_SYNC_READY;
    snprintf(model.gog.display_name, sizeof(model.gog.display_name), "%s", "Gracz Łoś");
    model.offline.feature = model.updates_feature = model.data_feature = model.covers_feature = model.cache_feature = model.tile_feature = UI_FEATURE_READY;
    model.prefs.state = UI_PREFS_LOADED; model.prefs.fps_limit = UI_FPS_LIMIT_60; model.prefs.hud_corner = UI_HUD_TOP_RIGHT;
    model.prefs.default_target = 16; model.runtime_caps_known = 1; model.runtime_caps = 0xffffffffu;
    UiSysUpdate *y = &model.system; memset(y, 0, sizeof(*y));
    y->feature = UI_FEATURE_READY; y->rt_state = UI_RTF_OK; y->rt_zip = 374069675ull; y->rt_unpacked = 1098088376ull;
    snprintf(y->rt_version, sizeof(y->rt_version), "%s", "0.2.0-ps5pcgl.37"); y->up_state = UI_UPD_CURRENT;
    snprintf(y->up_current, sizeof(y->up_current), "%s", "1.4.3"); snprintf(y->up_prev, sizeof(y->up_prev), "%s", "1.4.2");
}
static void open_group(unsigned group) { nav_open(&nav, NAV_SETTINGS); nav_focus(&nav, group); shell.settings_group = group; nav_open(&nav, NAV_SETTINGS_GROUP); }
static const char *const help_names[APP_HELP_COUNT] = {"help-controls", "help-accounts", "help-install", "help-local", "help-offline", "help-profiles",
                                                       "help-perf", "help-runtime", "help-move", "help-cloud", "help-reset", "help-trouble"};
/* 1.4.3 (docs/RUNTIME_FETCH.md "Postęp na każdym ekranie"): the runtime job of the clean-console trial - 487 MB of runtime and
 * Windows template - at a stage (RUNTIME_FETCH_STAGE_*), part 1 runtime / 2 template, done of total bytes. */
static void runtime_job(int stage, int part, uint64_t done, uint64_t total)
{
    UiSysUpdate *y = &model.system;
    y->rt_state = UI_RTF_RUNNING; y->busy = 1; y->job = UI_SYS_CMD_RUNTIME; y->can_cancel = stage < 6; y->rt_stage = (uint8_t)stage;
    y->rt_part = (uint8_t)part; y->rt_done = done; y->rt_total = total; y->rt_zip = 511005984ull;
}
static void runtime_end(int state, int error_class, int recover)   /* how the job ended (system_update.c rt_end_*) */
{
    UiSysUpdate *y = &model.system;
    y->rt_state = y->rt_end_state = (uint8_t)state; y->rt_end_class = (uint8_t)error_class; y->rt_end_recover = (uint8_t)recover; y->rt_end_seq = 1;
    if (recover) { y->restart_pending = UI_RESTART_RUNTIME; y->restart_seq = 1; shell.update_seen = 1; }
}
static void runtime_launch(void)   /* the start of the installed game 1006 failed: no runtime */
{
    UiLaunch *l = &model.launch;
    l->appid = 1006; l->session = 11; snprintf(l->name, sizeof(l->name), "%s", names[6]);
    l->state = UI_LAUNCH_FAILED; l->steps[0] = UI_STEP_FAILED; l->error = UI_LAUNCH_E_RUNTIME_MISSING; l->stage = UI_LAUNCH_STAGE_RUNTIME;
    model.launch_feature = UI_FEATURE_READY; model.runtime = UI_RUNTIME_MISSING; shell.runtime_for = 1006; shell.runtime_seq = 0;
    nav_open(&nav, NAV_LAUNCH);
}
#define VIEW_STEPS 215   /* the Polish views; VIEW_TOTAL below adds the English pass */
/* docs/I18N.md: the English pass - these steps again with the app language English, named "<view>-en" (goldens of the English
 * texts: start, library, details and Opis, search keyboard, downloads, Ustawienia, Konta, Steam/Epic/GOG sign-in, game profile,
 * Sterowanie, launch with errors, questions, Pomoc, Cloud). Step numbers = positions in VIEWS of tests/test_ui_screens.py. */
static const int en_steps[] = {0, 1, 2, 82, 6, 7, 105, 8, 9, 10, 11, 12, 41, 13, 14, 15, 16, 17, 24, 25, 26, 28, 29, 31, 32, 36, 61, 45,
                               90, 91, 77, 70, 71, 112, 113, 120, 121, 108, 54, 161, 23, 80, 172, 178, 179, 187, 191, 194, 196, 198, 199, 200, 201, 202, 203, 204, 205, 206, 207, 208, 212, 213, 214};
#define EN_TOTAL ((int)(sizeof(en_steps) / sizeof(en_steps[0])))
#define VIEW_TOTAL (VIEW_STEPS + EN_TOTAL)
static uint64_t transition_mid;   /* views(): a transition step's golden frame, ms after its start (0: settled view) */
static int focus_item;            /* views(): focus this APP_ITEM_* row of the settings (0: none) */
static unsigned item_row(int item)
{
    for (unsigned i = 0; i < shell.item_count; ++i) if (shell.items[i].item == item) return i;
    return shell.item_count ? shell.item_count - 1 : 0;
}
static unsigned language_row(void) { return item_row(APP_ITEM_SET_APP_LANGUAGE); }
static int views(const char *dir)
{
    int failed = 0;
    uint64_t clock = 1000;
    printf("{\"views\":[");
    struct { const char *name; void (*prepare)(void); } cases[16];
    (void)cases;
    char en_name[64];
    for (int k = 0; k < VIEW_TOTAL; ++k) {
        int step = k < VIEW_STEPS ? k : en_steps[k - VIEW_STEPS];
        view_lang = k < VIEW_STEPS ? NULL : "en";
        setup(60);
        const char *name = "";
        model.prefs.show_dlc_tab = 1;   /* views before 2026-10-30 show "DLC i inne"; library-dlc-hidden the default */
        if (step == 0) { name = "start"; nav.selected = 1; }
        else if (step == 1) { name = "start-carousel"; nav_carousel(&nav, 8); nav_focus(&nav, NAV_CAROUSEL_FOCUS + 2); }
        else if (step == 2) { name = "library"; nav_open(&nav, NAV_LICENSES); nav_grid(&nav, 60, 6); nav_focus(&nav, 7); }
        else if (step == 3) { name = "library-scrolled"; nav_open(&nav, NAV_LICENSES); nav_grid(&nav, 60, 6); nav_focus(&nav, 33); }
        else if (step == 4) { name = "library-letter"; nav_open(&nav, NAV_LICENSES); nav_grid(&nav, 60, 6); nav_focus(&nav, 25); ui_view_letter(&view, clock + 1); }
        else if (step == 5) { name = "library-empty-favorites"; model.tab = UI_TAB_FAVORITES; model.total = 0; model.tab_counts[UI_TAB_FAVORITES] = 0;
                              nav_open(&nav, NAV_LICENSES); }
        else if (step == 6) { name = "details"; shell.game_appid = 1004; nav_open(&nav, NAV_LICENSES); nav_open(&nav, NAV_GAME); }
        else if (step == 7) { name = "details-installed"; shell.game_appid = 1006; nav_open(&nav, NAV_LICENSES); nav_open(&nav, NAV_GAME); }
        else if (step == 8) { name = "install"; shell.game_appid = 1002; nav_open(&nav, NAV_LICENSES); nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_INSTALL); nav_list(&nav, 3); nav_focus(&nav, 1); }
        else if (step == 9) { name = "context"; nav_open(&nav, NAV_LICENSES); nav_grid(&nav, 60, 6); nav_focus(&nav, 8); shell.game_appid = 1008; shell.menu_kind = APP_MENU_LIBRARY; nav_open(&nav, NAV_CONTEXT); }
        else if (step == 10) { name = "main-menu"; nav_open(&nav, NAV_MAIN_MENU); nav_list(&nav, NAV_MAIN_COUNT); nav_focus(&nav, 2); }
        else if (step == 11) { name = "confirm"; shell.game_appid = 1006; shell.confirm_kind = APP_CONFIRM_UNINSTALL; shell.confirm_appid = 1006; nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_CONFIRM); }
        else if (step == 12) { name = "downloads"; nav_open(&nav, NAV_DOWNLOADS); nav_list(&nav, 3); nav_focus(&nav, 1); }
        else if (step == 13) { name = "start-signed-out"; model.account = UI_ACCOUNT_SIGNED_OUT; model.library = UI_LIBRARY_SIGNED_OUT; model.carousel_count = 0; model.notice = UI_NOTICE_UNAVAILABLE; }
        /* ---- WP-J2 screens ---- */
        else if (step == 14) { name = "help"; nav_open(&nav, NAV_DETAIL); }
        else if (step == 15) { name = "exit"; nav_open(&nav, NAV_EXIT); nav_focus(&nav, 1); }
        else if (step == 16 || step == 18) {
            name = step == 16 ? "login-qr" : "login-hidden";
            net.auth_state = 1; net.phase = NET_IDLE; memset(net.auth_steam_id, 0, sizeof(net.auth_steam_id));
            fake_qr(&net.qr, 37); net.auth_expires_at = 1761300000u + 87u;
            model.account = UI_ACCOUNT_CONNECTING; nav_open(&nav, NAV_LOGIN); nav_focus(&nav, 2);
            if (step == 18) controller = 0;
        }
        else if (step == 17) { name = "login-signed-in"; snprintf(model.steam_name, sizeof(model.steam_name), "Gracz Łódź"); steam_synced(); nav_open(&nav, NAV_LOGIN); nav_focus(&nav, 2); }
        else if (step == 19) { name = "logout"; nav_open(&nav, NAV_LOGIN); nav_focus(&nav, 3); nav_open(&nav, NAV_LOGOUT); }
        else if (step == 20) { name = "connection"; nav_open(&nav, NAV_CONNECTION); nav_focus(&nav, 3); }
        else if (step == 21) { name = "network"; net.busy = 1; net.mode = 0; nav_open(&nav, NAV_NETWORK); nav_focus(&nav, 1); }
        else if (step == 22) {
            name = "network-service"; net.native_backend = 0; net.pairing = PAIR_PENDING; snprintf(net.pairing_code, sizeof(net.pairing_code), "482913");
            net.phase = NET_TIMEOUT; nav_open(&nav, NAV_NETWORK); nav_focus(&nav, 5);
        }
        /* 1.4.3 UX round: the group Ogólne (was: Diagnostyka zapisu, which left Ustawienia), the list of groups */
        else if (step == 23) { name = "settings-general"; full_state(); open_group(APP_GROUP_GENERAL); focus_item = APP_ITEM_SET_RENDERER; }
        else if (step == 24) { name = "settings"; full_state(); nav_open(&nav, NAV_SETTINGS); nav_list(&nav, APP_GROUP_COUNT); nav_focus(&nav, APP_GROUP_GAMES); }
        else if (step == 25) {
            name = "search"; nav_open(&nav, NAV_LICENSES); search_editor_begin(&shell.search, "wiedźmin ąę"); shell.search_active = 1;
            shell.search.cursor = (unsigned)strlen("wiedźmin"); shell.search.shift = 1;   /* caret inside the text, one-shot Shift on */
            nav_open(&nav, NAV_SEARCH); nav_focus(&nav, 22);
        }
        else if (step == 26) { name = "profile"; shell.game_appid = 1006; profile_model(1006); nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE); nav_open(&nav, NAV_PROFILE); nav_list(&nav, APP_PROFILE_ROWS); nav_focus(&nav, 7); }
        else if (step == 27) { name = "profile-loading"; shell.game_appid = 1006; model.profile.appid = 1006; model.profile.state = UI_PROFILE_LOADING; nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE); }
        else if (step == 28) {
            name = "keys"; shell.game_appid = 1006; profile_model(1006); nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE); nav_open(&nav, NAV_PROFILE);
            nav_list(&nav, APP_PROFILE_ROWS); nav_focus(&nav, 8); shell.bind_slot = 3; nav_open(&nav, NAV_KEYS); nav_focus(&nav, 30);
        }
        else if (step == 29 || step == 30) {
            name = step == 29 ? "cloud-conflict" : "cloud-account";
            UiCloud *k = &model.cloud;
            k->state = UI_CLOUD_DECISION; k->appid = 1006; k->choice = step == 29 ? UI_CLOUD_CHOICE_CONFLICT : UI_CLOUD_CHOICE_ACCOUNT;
            k->local_files = 4; k->remote_files = 6; k->conflicts = 2; k->local_bytes = 3u << 20; k->remote_bytes = 5u << 20;
            k->local_latest = 1761300000; k->remote_latest = 1761200000; k->first_overwrite = step == 29; k->needs_account = step == 30;
            k->revision = 5; shell.game_appid = 1006; nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_CLOUD);
        }
        else if (step >= 31 && step <= 34) {
            static const char *const launch_names[] = {"launch-progress", "launch-failed", "launch-waiting", "launch-result"};
            name = launch_names[step - 31];
            UiLaunch *l = &model.launch;
            l->appid = 1006; l->session = 7; snprintf(l->name, sizeof(l->name), "%s", names[6]);
            l->steps[0] = UI_STEP_DONE;
            if (step == 31) { l->state = UI_LAUNCH_CLOUD; l->steps[1] = UI_STEP_ACTIVE; model.cloud.appid = 1006; model.cloud.state = UI_CLOUD_RUNNING; model.cloud.done = 3u << 20; model.cloud.total = 8u << 20; }
            else if (step == 32) { l->state = UI_LAUNCH_FAILED; l->steps[1] = UI_STEP_FAILED; l->error = UI_LAUNCH_E_CLOUD; l->cloud_failed = 1;
                                   model.cloud.appid = 1006; model.cloud.state = UI_CLOUD_FAILED;
                                   if (harness_pl()) snprintf(model.cloud.message, sizeof(model.cloud.message), "Nie udało się połączyć ze Steam Cloud.");
                                   else i18n_code_set(&model.cloud.message_code, I18N_MOD_CLOUD_FAILURE_TRANSPORT); }
            else if (step == 33) { l->state = UI_LAUNCH_WAITING; l->steps[1] = UI_STEP_SKIPPED; l->steps[2] = UI_STEP_ACTIVE; l->wait_seconds = 17; }
            else { l->state = UI_LAUNCH_RESULT; l->steps[1] = l->steps[2] = UI_STEP_DONE; l->outcome = UI_OUTCOME_CRASH; l->started_at = 1761300000; l->ended_at = 1761303725; l->after_cloud = UI_STEP_ACTIVE;
                   model.cloud.appid = 1006; model.cloud.state = UI_CLOUD_RUNNING; model.cloud.done = 1; model.cloud.total = 4; }
            model.launch_feature = UI_FEATURE_READY;
            nav_open(&nav, NAV_LAUNCH);
        }
        else if (step == 35 || step == 36) {
            /* integration: preparation stage with the prefix copy bar; a DRM refusal with its detail line */
            name = step == 35 ? "launch-prepare" : "launch-drm";
            UiLaunch *l = &model.launch;
            l->appid = 1006; l->session = 9; snprintf(l->name, sizeof(l->name), "%s", names[6]);
            if (step == 35) { l->state = UI_LAUNCH_PREFLIGHT; l->steps[0] = UI_STEP_ACTIVE; l->stage = UI_LAUNCH_STAGE_PREFIX;
                              l->stage_done = 135u << 20; l->stage_total = 300u << 20; }
            else { l->state = UI_LAUNCH_FAILED; l->steps[0] = UI_STEP_FAILED; l->error = UI_LAUNCH_E_DRM; l->stage = UI_LAUNCH_STAGE_DRM;
                   if (harness_pl()) snprintf(l->reason, sizeof(l->reason), "niewspierane: SteamStub 2.1 (x86): układ nagłówka nie jest opisany");
                   else { i18n_code_set(&l->reason_code, I18N_MOD_LAUNCH_REASON_STEAMSTUB_WHY); i18n_code_str(&l->reason_code, "variant", "2.1");
                          i18n_code_str(&l->reason_code, "arch", "x86"); i18n_code_key_arg(&l->reason_code, "why", I18N_MOD_STEAMSTUB_REASON_VARIANT); } }
            model.launch_feature = UI_FEATURE_READY;
            nav_open(&nav, NAV_LAUNCH);
        }
        else if (step == 37) {
            /* wave 4: the install size never arrived */
            name = "install-size-unknown"; size_unknown_view = 1; shell.game_appid = 1002;
            nav_open(&nav, NAV_LICENSES); nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_INSTALL); nav_list(&nav, 3); nav_focus(&nav, 1);
        }
        else if (step == 38) {
            /* wave 4: the pinned runtime (return, exit, stick_keys, library128) has no dead zone key */
            name = "profile-runtime"; shell.game_appid = 1006; profile_model(1006); model.runtime_caps_known = 1; model.runtime_caps = 0x27u;
            nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE); nav_open(&nav, NAV_PROFILE); nav_list(&nav, APP_PROFILE_ROWS); nav_focus(&nav, APP_PROFILE_DEADZONE);
        }
        else if (step == 39) {
            /* graphics row on automatic with the detection of a DirectDraw game, Wine's own DirectDraw chosen */
            name = "profile-graphics"; shell.game_appid = 1006; profile_model(1006);
            model.profile.detected = 1; model.profile.detected_graphics = 2; model.profile.ddraw = 1;
            nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE); nav_list(&nav, APP_GP_ROWS); nav_focus(&nav, APP_GP_GRAPHICS);
        }
        else if (step == 40) {
            /* Direct3D 12 chosen while the installed runtime has no VKD3D: warning under the help text */
            name = "profile-d3d12"; shell.game_appid = 1006; profile_model(1006); model.profile.graphics = 4;
            model.runtime_caps_known = 1; model.runtime_caps = 0x27u;
            nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE); nav_list(&nav, APP_GP_ROWS); nav_focus(&nav, APP_GP_GRAPHICS);
        }
        else if (step == 41) {
            /* console finding: verification before the commit shows its phase with bytes, a bar, speed and time
             * (it showed 34,7 z 35,1 GB and "zostało nieznany"); the second entry is being paused */
            name = "downloads-verify"; UiDownload *d = &model.downloads[0];
            d->state = UI_INSTALL_VERIFYING; d->local = UI_LOCAL_VALIDATE; d->bytes_total = 34700ull << 20; d->bytes_done = 12100ull << 20;
            d->progress = 34; d->rate = 410u << 20; d->eta_seconds = 55;
            snprintf(d->status, sizeof(d->status), "Instalacja · Weryfikacja");
            UiDownload *p = &model.downloads[1]; p->state = UI_INSTALL_DOWNLOADING; p->stopping = 1; p->active = 0;
            snprintf(p->status, sizeof(p->status), "Instalacja · Wstrzymywanie…");
            if (!harness_pl()) { download_status(d, I18N_MOD_DOWNLOAD_PHASE_VALIDATE); download_status(p, I18N_BRIDGE_DOWNLOAD_PAUSING); }
            nav_open(&nav, NAV_DOWNLOADS); nav_list(&nav, 3); nav_focus(&nav, 0);
        }
        else if (step == 42 || step == 43) {
            /* console finding: back from the game the app starts fresh; the session result with the Steam Cloud
             * upload (and its account dialog over it) showed only the cover placeholder */
            name = step == 42 ? "launch-return" : "launch-return-cloud"; strict_covers = 1;
            UiLaunch *l = &model.launch;
            l->appid = 1006; l->session = 11; snprintf(l->name, sizeof(l->name), "%s", names[6]);
            l->state = UI_LAUNCH_RESULT; l->steps[0] = l->steps[1] = l->steps[2] = UI_STEP_DONE; l->outcome = UI_OUTCOME_CLEAN;
            l->started_at = 1761300000; l->ended_at = 1761302400; l->after_cloud = step == 42 ? UI_STEP_ACTIVE : UI_STEP_PENDING;
            model.cloud.appid = 1006; model.cloud.state = step == 42 ? UI_CLOUD_RUNNING : UI_CLOUD_DECISION; model.cloud.done = 3; model.cloud.total = 4;
            model.launch_feature = UI_FEATURE_READY;
            nav_open(&nav, NAV_LAUNCH);
            if (step == 43) {
                UiCloud *k = &model.cloud;
                k->choice = UI_CLOUD_CHOICE_ACCOUNT; k->needs_account = 1; k->local_files = 3; k->remote_files = 0; k->revision = 9;
                nav_open(&nav, NAV_CLOUD);
            }
        }
        else if (step == 44) {
            /* DualSense chosen while the installed runtime has no "dualsense" capability: the launch falls back to the
             * Xbox pad, the editor says so under the mode row */
            name = "profile-dualsense"; shell.game_appid = 1006; profile_model(1006); model.profile.mode = 1;
            model.runtime_caps_known = 1; model.runtime_caps = 0x27u;
            nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE); nav_open(&nav, NAV_PROFILE); nav_list(&nav, APP_PROFILE_ROWS); nav_focus(&nav, APP_PROFILE_MODE);
        }
        /* ---- "Profil gry" ---- */
        else if (step == 45) {
            /* hub: another executable chosen (32-bit), own arguments, runtime options changed */
            name = "game-profile"; shell.game_appid = 1006; profile_model(1006); files_model(1006);
            UiProfileEdit *p = &model.profile;
            p->exe_auto = 0; snprintf(p->executable, sizeof(p->executable), "bin/x86/Witcher3_dx11.exe"); p->arch = 32; p->working_dir[0] = 0;
            p->args_auto = 0; snprintf(p->arguments, sizeof(p->arguments), "-net -debugscripts \"-mod dir\"");
            p->desktop_width = 1600; p->desktop_height = 900; p->show_fps = 1; p->env_count = 1; snprintf(p->env[0], sizeof(p->env[0]), "DXVK_LOG_LEVEL=none");
            p->input_auto = 1; p->auto_mode = 1; model.runtime_caps_known = 1; model.runtime_caps = 0x2fu;
            nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE); nav_list(&nav, APP_GP_ROWS); nav_focus(&nav, APP_GP_EXECUTABLE);
        }
        else if (step == 46 || step == 47) {
            name = step == 46 ? "game-profile-pick" : "game-profile-dirs"; shell.game_appid = 1006; profile_model(1006); files_model(1006);
            shell.pick_kind = step == 46 ? APP_PICK_EXECUTABLE : APP_PICK_WORKDIR;
            nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE); nav_open(&nav, NAV_PICK);
            nav_list(&nav, app_shell_pick_count(&model, shell.pick_kind)); nav_focus(&nav, 2);
        }
        else if (step == 48) {
            name = "game-profile-runtime"; shell.game_appid = 1006; profile_model(1006);
            UiProfileEdit *p = &model.profile;
            p->desktop_width = 1280; p->desktop_height = 720; p->scaling = 1; p->view = 1; p->cpu = 2; p->arch = 32; p->thread_scheduling = 1;
            p->env_count = 2; snprintf(p->env[0], sizeof(p->env[0]), "PW_NATIVE_PROFILE=1"); snprintf(p->env[1], sizeof(p->env[1]), "MESA_DEBUG=silent");
            nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE); nav_open(&nav, NAV_RUNTIME); nav_list(&nav, APP_RT_ROWS); nav_focus(&nav, APP_RT_CPU);
        }
        else if (step == 49 || step == 50) {
            name = step == 49 ? "game-profile-text-args" : "game-profile-text-env"; shell.game_appid = 1006; profile_model(1006);
            nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE);
            if (step == 49) { shell.text_field = UI_PTEXT_ARGUMENTS; text_editor_begin(&shell.text, "-skipintro -lang=pl \"-x", 511); shell.text.error = APP_TEXT_ARGS_ERROR + 3; }
            else { nav_open(&nav, NAV_RUNTIME); shell.text_field = UI_PTEXT_ENV + 1; text_editor_begin(&shell.text, "WINEDEBUG=+all", 143); shell.text.page = 1; shell.text.cursor = 9;
                   shell.text.error = 3; /* PROSPERO_ENV_FAMILY */ }
            nav_open(&nav, NAV_TEXT); nav_focus(&nav, 23);
        }
        else if (step == 51) {
            /* controls editor on automatic: "Automatycznie: DualSense" for a game with native support */
            name = "profile-auto"; shell.game_appid = 1006; profile_model(1006); model.profile.input_auto = 1; model.profile.auto_mode = 1;
            model.profile.mode = 1; model.profile.preset = 1; model.runtime_caps_known = 1; model.runtime_caps = 0x2fu;
            nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE); nav_open(&nav, NAV_PROFILE); nav_list(&nav, APP_PROFILE_ROWS); nav_focus(&nav, APP_PROFILE_MODE);
        }
        else if (step == 52) {
            /* high-resolution cover and the hero background on the details screen */
            name = "details-hd"; large_covers = 1; shell.game_appid = 1006; nav_open(&nav, NAV_LICENSES); nav_open(&nav, NAV_GAME);
        }
        else if (step == 53) {
            name = "start-carousel-hd"; large_covers = 1; nav_carousel(&nav, 8); nav_focus(&nav, NAV_CAROUSEL_FOCUS + 2);
        }
        /* ---- custom covers, SteamGridDB key, Steam Cloud switch / pending upload ---- */
        else if (step == 54 || step == 55 || step == 56) {
            static const char *const pick_names[] = {"cover-pick", "cover-pick-nokey", "cover-pick-loading"};
            name = pick_names[step - 54]; shell.game_appid = 1006; large_covers = 1;
            if (step == 54) pick_model(UI_PICK_READY, UI_SGDB_OK, 5);
            else if (step == 55) pick_model(UI_PICK_READY, UI_SGDB_NO_KEY, -1);
            else pick_model(UI_PICK_LISTING, UI_SGDB_LISTING, -1);
            nav_open(&nav, NAV_LICENSES); nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_COVER);
            nav_list(&nav, app_shell_cover_rows(&model)); nav_focus(&nav, step == 54 ? 6 : step == 55 ? 5 : 0);
            if (step == 55) model.cover_pick.apply = UI_APPLY_FAILED;
        }
        else if (step == 57) { name = "settings-sgdb"; model.sgdb_key = UI_SGDB_KEY_SAVED; open_group(APP_GROUP_LIBRARY); focus_item = APP_ITEM_SET_SGDB; }
        else if (step == 58) {
            name = "text-sgdb-key"; open_group(APP_GROUP_LIBRARY); shell.text_field = UI_PTEXT_SGDB_KEY;
            text_editor_begin(&shell.text, "0123456789abcdef01234", UI_SGDB_KEY_MAX_CHARS); shell.text.error = APP_TEXT_KEY_ERROR;
            nav_open(&nav, NAV_TEXT); nav_focus(&nav, 12);
        }
        else if (step == 59) {
            name = "game-profile-cloud"; shell.game_appid = 1006; profile_model(1006); model.profile.cloud_off = 1;
            nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE); nav_list(&nav, APP_GP_ROWS); nav_focus(&nav, APP_GP_CLOUD);
        }
        else if (step == 60 || step == 61) {
            name = step == 60 ? "launch-cloud-off" : "launch-result-pending";
            UiLaunch *l = &model.launch;
            l->appid = 1006; l->session = 11; snprintf(l->name, sizeof(l->name), "%s", names[6]);
            l->steps[0] = UI_STEP_DONE;
            if (step == 60) { l->state = UI_LAUNCH_WAITING; l->cloud_off = 1; l->steps[1] = UI_STEP_SKIPPED; l->steps[2] = UI_STEP_ACTIVE; l->wait_seconds = 18; }
            else { l->state = UI_LAUNCH_RESULT; l->steps[1] = l->steps[2] = UI_STEP_DONE; l->outcome = UI_OUTCOME_CLEAN; l->started_at = 1761300000;
                   l->ended_at = 1761302000; l->after_cloud = UI_STEP_FAILED;
                   model.cloud.appid = 1006; model.cloud.state = UI_CLOUD_FAILED;
                   if (harness_pl()) snprintf(model.cloud.message, sizeof(model.cloud.message), "Wysyłanie zapisów do Steam Cloud nie powiodło się.");
                   else i18n_code_set(&model.cloud.message_code, I18N_MOD_CLOUD_FAILURE_UPLOAD); }
            model.launch_feature = UI_FEATURE_READY;
            nav_open(&nav, NAV_LAUNCH);
        }
        else if (step == 62) { name = "details-cloud-pending"; cloud_pending_view = 1; shell.game_appid = 1006; nav_open(&nav, NAV_LICENSES); nav_open(&nav, NAV_GAME); }
        else if (step == 63) {   /* "Emulacja Steam": automatic, the last check found a signature check (DiRT Rally) */
            name = "game-profile-steam"; shell.game_appid = 1006; profile_model(1006); model.profile.steam_detected = 1;
            nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE); nav_list(&nav, APP_GP_ROWS); nav_focus(&nav, APP_GP_STEAM);
        }
        else if (step == 64 || step == 65) {
            /* "Log diagnostyczny Wine": Podstawowy on a runtime with [debug] winedebug (0.2.0-ps5steam.3 implies it), then
             * Szczegółowy on a runtime that has no such key (note under the help text) */
            name = step == 64 ? "game-profile-wine-debug" : "game-profile-wine-debug-unsupported"; shell.game_appid = 1006; profile_model(1006);
            model.profile.wine_debug = step == 64 ? 1 : 2; model.runtime_caps_known = 1; model.runtime_caps = step == 64 ? 0x22fu : 0x2fu;
            nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE); nav_open(&nav, NAV_RUNTIME); nav_list(&nav, APP_RT_ROWS); nav_focus(&nav, APP_RT_WINE_DEBUG);
        }
        else if (step == 66) { name = "grid-providers"; providers_model(); nav_open(&nav, NAV_LICENSES); nav_grid(&nav, 60, 6); nav_focus(&nav, 7); }
        else if (step == 67) { name = "carousel-providers"; providers_model(); nav_carousel(&nav, 8); nav_focus(&nav, NAV_CAROUSEL_FOCUS + 1); }
        else if (step == 68) { name = "details-epic"; providers_model(); shell.game_appid = GAME_ID(PROVIDER_EPIC, 1004); nav_open(&nav, NAV_LICENSES); nav_open(&nav, NAV_GAME); }
        /* ---- Epic A: Konto Epic Games (Ustawienia row, QR, code fallback, signed in, code keyboard, logout question), unsupported game ---- */
        else if (step >= 69 && step <= 72) {
            static const char *const epic_names[] = {"settings-library", "epic-qr", "epic-code", "epic-signed-in"};
            name = epic_names[step - 69]; model.epic.feature = UI_FEATURE_READY;
            fake_qr(&model.epic.code_qr, 49);
            if (step == 70) { model.epic.state = UI_EPIC_WAITING; fake_qr(&model.epic.qr, 33); model.epic.expires_at = 1761300000u + 412u;
                              snprintf(model.epic.user_code, sizeof(model.epic.user_code), "ABCD1234"); }
            if (step == 71) shell.epic_code_view = 1;
            if (step == 72 || step == 69) {
                model.epic.state = UI_EPIC_SIGNED_IN; model.epic.sync = UI_EPIC_SYNC_READY; model.epic.synchronized_at = 1761299000;
                model.epic.games = 42; model.epic.dlc = 7; model.epic.unsupported = 2; model.epic.attached = 49;
                snprintf(model.epic.display_name, sizeof(model.epic.display_name), "Gracz Żółw");
            }
            if (step == 69) { full_state(); open_group(APP_GROUP_LIBRARY); focus_item = APP_ITEM_SET_TARGET; }   /* 1.4.3: Biblioteka i pobieranie */
            else { nav_open(&nav, NAV_ACCOUNTS); nav_open(&nav, NAV_EPIC); nav_list(&nav, 2); nav_focus(&nav, step == 72 ? 1 : 0); }
        }
        else if (step == 73) {
            name = "text-epic-code"; model.epic.feature = UI_FEATURE_READY; nav_open(&nav, NAV_ACCOUNTS); nav_open(&nav, NAV_EPIC);
            shell.text_field = UI_PTEXT_EPIC_CODE; text_editor_begin(&shell.text, "0123456789abcdef0123", UI_EPIC_CODE_CHARS + 8u);
            shell.text.error = APP_TEXT_CODE_ERROR; nav_open(&nav, NAV_TEXT); nav_focus(&nav, 12);
        }
        else if (step == 74) {
            name = "confirm-epic-logout"; model.epic.feature = UI_FEATURE_READY; model.epic.state = UI_EPIC_SIGNED_IN;
            nav_open(&nav, NAV_ACCOUNTS); nav_open(&nav, NAV_EPIC); shell.confirm_kind = APP_CONFIRM_EPIC_LOGOUT; nav_open(&nav, NAV_CONFIRM);
        }
        else if (step == 75) { name = "details-unsupported"; providers_model(); unsupported_view = 1; shell.game_appid = GAME_ID(PROVIDER_EPIC, 1004);
                               nav_open(&nav, NAV_LICENSES); nav_open(&nav, NAV_GAME); }
        else if (step == 76) { name = "details-epic-eos"; providers_model(); eos_view = 1; shell.game_appid = GAME_ID(PROVIDER_EPIC, 1001);
                               nav_open(&nav, NAV_LICENSES); nav_open(&nav, NAV_GAME); }
        /* Item 15: "Konta" (nobody signed in; Epic alone) and Start with only an Epic account. */
        else if (step == 77 || step == 78) {
            name = step == 77 ? "accounts" : "accounts-epic"; model.epic.feature = UI_FEATURE_READY; model.account = UI_ACCOUNT_SIGNED_OUT;
            if (step == 78) { model.epic.state = UI_EPIC_SIGNED_IN; snprintf(model.epic.display_name, sizeof(model.epic.display_name), "Gracz Żółw"); }
            else model.library = UI_LIBRARY_SIGNED_OUT;
            nav_open(&nav, NAV_ACCOUNTS); nav_list(&nav, 2); nav_focus(&nav, step == 78 ? 1 : 0);
        }
        else if (step == 79) { name = "start-epic-only"; model.epic.feature = UI_FEATURE_READY; model.epic.state = UI_EPIC_SIGNED_IN;
                               model.account = UI_ACCOUNT_SIGNED_OUT; nav.selected = NAV_TILE_ACCOUNT; }
        /* Items 4 and 7: "Konto Steam" in Ustawienia (the list scrolls), "Synchronizuj biblioteki przy starcie" turned on. */
        else if (step == 80 || step == 81) {
            /* 1.4.3: Domyślne ustawienia gier (full console state, "Zapisy w chmurze" focused), "Synchronizuj biblioteki przy starcie" */
            name = step == 80 ? "settings-games" : "settings-sync"; model.epic.feature = UI_FEATURE_READY; model.prefs.sync_start = step == 81;
            if (step == 80) { full_state(); open_group(APP_GROUP_GAMES); focus_item = APP_ITEM_SET_CLOUD; }
            else { open_group(APP_GROUP_LIBRARY); focus_item = APP_ITEM_SET_SYNC; }
        }
        /* Item 2: tab counters with a search (the matches next to the sort; the counters keep the whole library). */
        else if (step == 82) { name = "library-query"; providers_model(); snprintf(model.query, sizeof(model.query), "%s", "wied");
                               model.total = 7; nav_open(&nav, NAV_LICENSES); nav_grid(&nav, 7, 6); nav_focus(&nav, 1);
                               /* large counters (the row tightens before anything overlaps) */
                               model.tab_counts[UI_TAB_ALL] = 1567; model.tab_counts[UI_TAB_STEAM] = 1040; model.tab_counts[UI_TAB_EPIC] = 518;
                               model.tab_counts[UI_TAB_GOG] = 9; model.tab_counts[UI_TAB_OTHER] = 2310; model.tab_counts[UI_TAB_FAVORITES] = 18; }
        /* Item 54 (K12): Xbox pad chosen, a binding row focused: the pad mode is the pad alone (note under the help). */
        else if (step == 83) { name = "profile-pad-keys"; shell.game_appid = 1006; profile_model(1006); model.profile.mode = 0;
                               model.runtime_caps_known = 1; model.runtime_caps = 0x2fu;
                               nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE); nav_open(&nav, NAV_PROFILE); nav_list(&nav, APP_PROFILE_ROWS);
                               nav_focus(&nav, APP_PROFILE_FIXED); }
        /* 2026-10-28: Ustawienia "Pobierz wszystkie okładki" running and the "Wyczyść cache" question; the details with a Home
         * tile and its removal question; an installed game of a signed-out Steam account and its sign-in question; "Język gry"
         * (hub row with the fallback note, the picker of the game's languages). */
        else if (step == 84) { name = "settings-covers"; model.cover_bulk.state = UI_BULK_RUNNING; model.cover_bulk.total = 360; model.cover_bulk.done = 117;
                               model.cover_bulk.failed = 3; open_group(APP_GROUP_LIBRARY); focus_item = APP_ITEM_SET_COVERS; }
        else if (step == 85) { name = "confirm-cache"; open_group(APP_GROUP_LIBRARY); nav_list(&nav, 7); nav_focus(&nav, 6);
                               shell.confirm_kind = APP_CONFIRM_CLEAR_CACHE; nav_open(&nav, NAV_CONFIRM); nav_focus(&nav, 1); }
        else if (step == 86 || step == 87) {
            name = step == 86 ? "details-tile" : "confirm-tile"; tile_view = UI_TILE_READY; model.tile_feature = UI_FEATURE_READY;
            shell.game_appid = 1006; nav_open(&nav, NAV_LICENSES); nav_open(&nav, NAV_GAME);
            if (step == 87) { shell.confirm_kind = APP_CONFIRM_TILE_REMOVE; shell.confirm_appid = 1006; nav_open(&nav, NAV_CONFIRM); nav_focus(&nav, 1); }
        }
        else if (step == 88 || step == 89) {
            name = step == 88 ? "details-signed-out" : "confirm-sign-in";
            net.auth_state = 0; memset(net.auth_steam_id, 0, sizeof(net.auth_steam_id)); net.library_providers = 1u << PROVIDER_EPIC;
            model.account = UI_ACCOUNT_SIGNED_OUT; model.epic.feature = UI_FEATURE_READY; model.epic.state = UI_EPIC_SIGNED_IN;
            model.launch_feature = UI_FEATURE_READY;
            shell.game_appid = 1006; nav_open(&nav, NAV_LICENSES); nav_open(&nav, NAV_GAME);
            if (step == 89) { shell.confirm_kind = APP_CONFIRM_SIGN_IN; shell.confirm_appid = 1006; nav_open(&nav, NAV_CONFIRM); nav_focus(&nav, 1); }
        }
        else if (step == 90) { name = "game-profile-language"; shell.game_appid = 1006; profile_model(1006); files_model(1006);
                               nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE); nav_list(&nav, app_shell_game_profile_rows(&model)); nav_focus(&nav, app_shell_game_profile_visible(&model, APP_GP_LANGUAGE)); }
        else if (step == 91) { name = "pick-language"; shell.game_appid = 1006; profile_model(1006); shell.pick_kind = APP_PICK_LANGUAGE;
                               nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE); nav_open(&nav, NAV_PICK); nav_list(&nav, 4); nav_focus(&nav, 1); }
        /* B2 (2026-10-29): one account badge per platform in the top bar (logo, dot, short text); a signed-out platform without
         * games in the library is hidden unless no platform would be left. */
        else if (step >= 92 && step <= 96) {
            static const char *const bar_names[] = {"topbar-steam-online-epic-offline", "topbar-epic-only", "topbar-signed-out",
                                                    "topbar-error-connecting", "topbar-offline-logout"};
            name = bar_names[step - 92]; model.epic.feature = UI_FEATURE_READY;
            model.providers = (1u << PROVIDER_STEAM) | (1u << PROVIDER_EPIC);
            if (step == 92) { model.epic.state = UI_EPIC_RECONNECTING; nav_open(&nav, NAV_LICENSES); nav_grid(&nav, 60, 6); }
            else if (step == 93) { model.account = UI_ACCOUNT_SIGNED_OUT; model.online = 0; model.providers = 1u << PROVIDER_EPIC;
                                   model.epic.state = UI_EPIC_SIGNED_IN; model.download_count = 0; }
            else if (step == 94) { model.account = UI_ACCOUNT_SIGNED_OUT; model.online = 0; model.epic.state = UI_EPIC_SIGNED_OUT; controller = 0; }
            else if (step == 95) { model.account = UI_ACCOUNT_ERROR; model.online = 0; model.epic.state = UI_EPIC_WAITING; nav_open(&nav, NAV_DETAIL); }
            else { model.account = UI_ACCOUNT_RECONNECTING; model.online = 0; model.epic.state = UI_EPIC_SIGNED_IN; model.epic.phase = UI_EPIC_PHASE_LOGOUT;
                   controller = 0; shell.game_appid = 1006; nav_open(&nav, NAV_LICENSES); nav_open(&nav, NAV_GAME); }
        }
        /* Runtime .5 (items 54/56, docs/GAME_PAD.md section 8): "Sterowanie" with the trigger, light bar and switch rows (Xbox pad, the
         * switch preset row focused: the profile has no keyboard preset), the DualSense mode (note on the trigger row), Pomoc with
         * Create + Triangle, "Nakładka wydajności: Rozszerzona" for an OpenGL game (note: the counter instead). */
        else if (step >= 97 && step <= 100) {
            static const char *const ds_names[] = {"profile-ds5", "profile-ds5-dualsense", "help-switch", "game-profile-overlay"};
            name = ds_names[step - 97]; shell.game_appid = 1006; profile_model(1006);
            model.runtime_caps_known = 1; model.runtime_caps = 0x27u | UI_RUNTIME_CAP_DUALSENSE | UI_RUNTIME_CAP_DEADZONE | UI_RUNTIME_CAP_DS_EXTRAS |
                                                         UI_RUNTIME_CAP_INPUT_SWITCH;
            UiProfileEdit *p = &model.profile;
            p->trigger_rumble = 40; p->light_bar = 4 /* GAME_LIGHT_ORANGE */; p->input_switch = 1;
            if (step == 97) { p->mode = 0 /* GAME_INPUT_XINPUT */; p->preset = 1 /* GAME_PRESET_XINPUT */; }
            if (step == 98) { p->mode = 1 /* GAME_INPUT_DUALSENSE */; p->preset = 1; }
            if (step <= 98) {
                nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE); nav_open(&nav, NAV_PROFILE); nav_list(&nav, app_shell_profile_rows(&model));
                nav_focus(&nav, step == 97 ? APP_PROFILE_FIXED + 4u : APP_PROFILE_FIXED);
            } else if (step == 99) { nav_open(&nav, NAV_DETAIL); shell.help_topic = APP_HELP_CONTROLS; nav_open(&nav, NAV_HELP_PAGE); }   /* the legend page */
            else { p->show_fps = 2 /* GAME_FPS_EXTENDED */; p->graphics = 2 /* GAME_GRAPHICS_OPENGL */;
                   nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE); nav_open(&nav, NAV_RUNTIME); nav_list(&nav, APP_RT_ROWS); nav_focus(&nav, APP_RT_FPS); }
        }
        /* Local games (docs/LOCAL_GAMES.md): the details of a game from USB 2 (Graj only, no Cloud), a library of local games only
         * (no account: Steam signed out, no Epic). */
        else if (step == 101 || step == 102) {
            name = step == 101 ? "details-local" : "library-local-only"; local_view = 1;
            model.account = UI_ACCOUNT_SIGNED_OUT; model.online = 0; model.providers = 1u << PROVIDER_LOCAL;
            model.accounts_known = 1u << PROVIDER_LOCAL; model.launch_feature = UI_FEATURE_READY; model.local.feature = UI_FEATURE_READY;
            model.local.ready = 1; model.local.games = 60; model.local.roots_usb = 2; model.download_count = 0;
            if (step == 101) { shell.game_appid = GAME_ID(PROVIDER_LOCAL, 1006); nav_open(&nav, NAV_LICENSES); nav_open(&nav, NAV_GAME); }
            else { nav_open(&nav, NAV_LICENSES); nav_grid(&nav, 60, 6); nav_focus(&nav, 7); }
        }
        /* Backlog 2026-10-29: the focused card of the last row, its zoomed name above the hint bar. */
        else if (step == 103) { name = "library-last-row"; nav_open(&nav, NAV_LICENSES); nav_grid(&nav, 60, 6); nav_focus(&nav, 57); }
        /* 2026-10-29: game descriptions (docs/GAME_DESCRIPTIONS.md) and local games stage 2 (docs/LOCAL_GAMES.md section 11): a
         * description under the facts, the whole description (triangle), a local game matched automatically ("Brak opisu" on a
         * local game without a match), its "Zarządzaj…", the search keyboard, the store results and the delete question. */
        else if (step == 104 || step == 105) {
            name = step == 104 ? "details-description" : "details-description-open"; desc_view = 1;
            shell.game_appid = 1004; nav_open(&nav, NAV_LICENSES); nav_open(&nav, NAV_GAME); shell.desc_open = step == 105;
        }
        else if (step >= 106 && step <= 110) {
            static const char *const local_names[] = {"details-local-matched", "details-local-no-description", "local-manage", "local-meta-results",
                                                      "local-delete-confirm"};
            name = local_names[step - 106]; local_view = 1; desc_view = step == 107 ? 2 : 3;
            model.account = UI_ACCOUNT_SIGNED_OUT; model.online = 0; model.providers = 1u << PROVIDER_LOCAL;
            model.accounts_known = 1u << PROVIDER_LOCAL; model.launch_feature = UI_FEATURE_READY; model.local.feature = UI_FEATURE_READY;
            model.local.ready = 1; model.local.games = 60; model.local.roots_usb = 2; model.download_count = 0; model.meta_feature = UI_FEATURE_READY;
            uint32_t id = GAME_ID(PROVIDER_LOCAL, 1006);
            shell.game_appid = id; nav_open(&nav, NAV_LICENSES); nav_open(&nav, NAV_GAME);
            if (step == 108) { shell.menu_kind = APP_MENU_MANAGE; nav_open(&nav, NAV_CONTEXT); }
            if (step == 109) {
                UiMetaSearch *q = &model.meta; memset(q, 0, sizeof(*q)); q->appid = id; q->state = UI_META_READY; q->count = 3;
                snprintf(q->query, sizeof(q->query), "Ori and the Will of the Wisps");
                static const char *const names[] = {"Ori and the Will of the Wisps", "Ori and the Blind Forest: Definitive Edition", "Ori and the Will of the Wisps Soundtrack"};
                for (unsigned i = 0; i < 3; ++i) { q->results[i].appid = 1057090u + i; snprintf(q->results[i].name, sizeof(q->results[i].name), "%s", names[i]); }
                nav_open(&nav, NAV_META); nav_list(&nav, 3); nav_focus(&nav, 1);
            }
            if (step == 110) { shell.confirm_kind = APP_CONFIRM_LOCAL_DELETE; shell.confirm_appid = id; nav_open(&nav, NAV_CONFIRM); nav_focus(&nav, 0); }
        }
        /* GOG A (docs/GOG.md): Ustawienia row, LAN page login (two QR codes, countdown, refused posts), typed-code fallback,
         * signed in, the code keyboard with its error, the logout question, "Konta" with GOG alone, a GOG game without Windows. */
        else if (step >= 111 && step <= 114) {
            static const char *const gog_names[] = {"settings-runtime", "gog-lan", "gog-code", "gog-signed-in"};
            name = gog_names[step - 111]; model.gog.feature = UI_FEATURE_READY; model.epic.feature = UI_FEATURE_READY;
            fake_qr(&model.gog.login_qr, 37);
            if (step == 112) { model.gog.state = UI_EPIC_WAITING; fake_qr(&model.gog.qr, 29); model.gog.expires_at = 1761300000u + 412u; model.gog.lan_posts = 2;
                               model.gog.error = UI_GOG_ERR_CODE; snprintf(model.gog.lan_url, sizeof(model.gog.lan_url), "http://192.168.1.50:9030/g/ABCDEFGHIJKLMNOPQRSTUVWXYZ"); }
            if (step == 113) shell.gog_code_view = 1;
            if (step == 114 || step == 111) {
                model.gog.state = UI_EPIC_SIGNED_IN; model.gog.sync = UI_GOG_SYNC_READY; model.gog.synchronized_at = 1761299000;
                model.gog.games = 118; model.gog.dlc = 23; model.gog.unsupported = 4; model.gog.attached = 141;
                snprintf(model.gog.display_name, sizeof(model.gog.display_name), "Gracz Łoś");
            }
            if (step == 111) { full_state(); open_group(APP_GROUP_RUNTIME); focus_item = APP_ITEM_SET_RUNTIME; }   /* 1.4.3: Runtime */
            else { nav_open(&nav, NAV_ACCOUNTS); nav_open(&nav, NAV_GOG); nav_list(&nav, 2); nav_focus(&nav, step == 114 ? 1 : 0); }
        }
        else if (step == 115) {
            name = "text-gog-code"; model.gog.feature = UI_FEATURE_READY; nav_open(&nav, NAV_ACCOUNTS); nav_open(&nav, NAV_GOG);
            shell.text_field = UI_PTEXT_GOG_CODE; text_editor_begin(&shell.text, "https://embed.gog.com/on_login_success?origin=client&code=Kq3_", TEXT_EDITOR_BYTES);
            shell.text.error = APP_TEXT_GOG_ERROR; nav_open(&nav, NAV_TEXT); nav_focus(&nav, 12);
        }
        else if (step == 116) {
            name = "confirm-gog-logout"; model.gog.feature = UI_FEATURE_READY; model.gog.state = UI_EPIC_SIGNED_IN;
            nav_open(&nav, NAV_ACCOUNTS); nav_open(&nav, NAV_GOG); shell.confirm_kind = APP_CONFIRM_GOG_LOGOUT; nav_open(&nav, NAV_CONFIRM);
        }
        else if (step == 117) {
            name = "accounts-gog"; model.gog.feature = UI_FEATURE_READY; model.epic.feature = UI_FEATURE_READY; model.account = UI_ACCOUNT_SIGNED_OUT;
            model.online = 0; model.gog.state = UI_EPIC_SIGNED_IN; model.providers = 1u << PROVIDER_GOG;
            snprintf(model.gog.display_name, sizeof(model.gog.display_name), "Gracz Łoś");
            nav_open(&nav, NAV_ACCOUNTS); nav_list(&nav, 3); nav_focus(&nav, 2);
        }
        else if (step == 118) { name = "details-gog-no-windows"; providers_model(); gog_view = 1; model.gog.feature = UI_FEATURE_READY;
                                model.gog.state = UI_EPIC_SIGNED_IN; shell.game_appid = GAME_ID(PROVIDER_GOG, 1005);
                                nav_open(&nav, NAV_LICENSES); nav_open(&nav, NAV_GAME); }
        /* docs/GAME_DATA_CLEANUP.md: "Odinstaluj…" with "Usuń grę i dane" focused; Ustawienia after a cleanup (row value + toast
         * "Zwolniono …"); the cleanup question with what the scan found and while it still scans. */
        else if (step == 119) { name = "confirm-uninstall-data"; shell.game_appid = 1006; shell.confirm_kind = APP_CONFIRM_UNINSTALL; shell.confirm_appid = 1006;
                                nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_CONFIRM); nav_list(&nav, 3); nav_focus(&nav, 2); }
        else if (step >= 120 && step <= 122) {
            static const char *const data_names[] = {"settings-data", "confirm-data-clean", "confirm-data-scanning"};
            name = data_names[step - 120]; model.data_feature = UI_FEATURE_READY; memset(&model.data_clean, 0, sizeof(model.data_clean));
            UiDataClean *d = &model.data_clean;
            if (step == 120) { d->state = UI_DATA_DONE; d->games = d->done = 3; d->freed = (5ull << 30) + (1ull << 29); model.notice = UI_NOTICE_DATA_CLEANED; }
            else if (step == 121) { d->state = UI_DATA_READY; d->games = 3; d->bytes = (5ull << 30) + (1ull << 29); d->at_least = 1; }
            else d->state = UI_DATA_SCANNING;
            open_group(APP_GROUP_LIBRARY); nav_list(&nav, 8); nav_focus(&nav, 7);
            if (step > 120) { shell.confirm_kind = APP_CONFIRM_DATA_CLEAN; nav_open(&nav, NAV_CONFIRM); nav_focus(&nav, step == 121 ? 1 : 0); }
        }
        /* 2026-10-29, SteamGridDB for games outside Steam: the picker of an Epic game (its own cover + the grids its title
         * matched, "Szukaj inną nazwą…" focused), nothing found (the typed name under the card), the keyboard of that name,
         * Ustawienia "Okładki SteamGridDB dla GOG i Epic" turned on. */
        else if (step == 123 || step == 124) {
            name = step == 123 ? "cover-pick-epic" : "cover-pick-nomatch"; providers_model(); model.sgdb_key = UI_SGDB_KEY_SAVED;
            uint32_t epic = GAME_ID(PROVIDER_EPIC, 1004); shell.game_appid = epic;
            UiCoverPick *p = &model.cover_pick; memset(p, 0, sizeof(*p)); p->appid = epic; p->state = UI_PICK_READY; p->sgdb_search = 1;
            if (step == 123) {
                p->sgdb = UI_SGDB_OK; p->count = 3; snprintf(p->sgdb_title, sizeof(p->sgdb_title), "Hollow Knight");
                for (unsigned i = 0; i < 3; ++i) { UiCoverCandidate *c = &p->items[i]; c->kind = i ? UI_PICK_KIND_SGDB : UI_PICK_KIND_STEAM_1X; c->state = COVER_READY;
                    c->texture = 0x100u + i; if (i) { c->width = 600; c->height = 900; } }
            } else { p->sgdb = UI_SGDB_NO_MATCH; p->count = 1; p->items[0].kind = UI_PICK_KIND_STEAM_1X; p->items[0].state = COVER_READY; p->items[0].texture = 0x101u;
                     snprintf(p->query, sizeof(p->query), "Wiedźmin 3"); }
            nav_open(&nav, NAV_LICENSES); nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_COVER);
            nav_list(&nav, app_shell_cover_rows(&model)); nav_focus(&nav, (unsigned)app_shell_cover_search_row(&model));
        }
        else if (step == 125) {
            name = "text-sgdb-query"; providers_model(); shell.game_appid = GAME_ID(PROVIDER_EPIC, 1004); nav_open(&nav, NAV_LICENSES); nav_open(&nav, NAV_GAME);
            nav_open(&nav, NAV_COVER); shell.text_field = UI_PTEXT_SGDB_QUERY; text_editor_begin(&shell.text, "Wiedźmin 3", UI_SGDB_QUERY_BYTES - 1u);
            nav_open(&nav, NAV_TEXT); nav_focus(&nav, 12);
        }
        /* Item 60: view transitions (GPU backend; UiFrameInput.transitions). The view state says the previous view was drawn
         * last, so the first frame starts the transition and the golden one is its middle (transition_mid ms later):
         * Start -> Biblioteka and Biblioteka -> details (screens), the library menu and the uninstall question (overlays). */
        else if (step >= 135 && step <= 138) {
            static const char *const transition_names[] = {"transition-library", "transition-details", "transition-context",
                                                           "transition-confirm"};
            static const uint32_t from[] = {NAV_MENU, NAV_LICENSES, NAV_LICENSES, NAV_GAME};
            static const uint64_t mid[] = {60, 90, 50, 70};
            name = transition_names[step - 135];
            if (step == 135) { nav_open(&nav, NAV_LICENSES); nav_grid(&nav, 60, 6); nav_focus(&nav, 7); }
            else if (step == 136) { shell.game_appid = 1004; nav_open(&nav, NAV_LICENSES); nav_open(&nav, NAV_GAME); }
            else if (step == 137) { nav_open(&nav, NAV_LICENSES); nav_grid(&nav, 60, 6); nav_focus(&nav, 8); shell.game_appid = 1008;
                                    shell.menu_kind = APP_MENU_LIBRARY; nav_open(&nav, NAV_CONTEXT); }
            else { shell.game_appid = 1006; shell.confirm_kind = APP_CONFIRM_UNINSTALL; shell.confirm_appid = 1006; nav_open(&nav, NAV_GAME);
                   nav_open(&nav, NAV_CONFIRM); }
            transitions = 1; transition_mid = mid[step - 135];
            view.shown_view = from[step - 135]; view.shown_parent = NAV_VIEW_COUNT; view.shown_valid = 1;
        }
        /* 2026-10-30: the details tab "Opis" (L1/R1): loading, no description, a failure (cross retries), the text scrolled. */
        else if (step >= 131 && step <= 134) {
            static const char *const desc_names[] = {"details-description-loading", "details-description-empty", "details-description-error",
                                                     "details-description-scrolled"};
            name = desc_names[step - 131]; desc_view = step == 134 ? 1 : step - 127;
            shell.game_appid = 1004; nav_open(&nav, NAV_LICENSES); nav_open(&nav, NAV_GAME); shell.desc_open = 1; shell.desc_epoch = 1;
            if (step == 134) shell.desc_moves = 6;
        }
        else if (step == 126) {
            name = "settings-sgdb-auto"; model.epic.feature = UI_FEATURE_READY; model.prefs.sgdb_covers = 1; model.sgdb_key = UI_SGDB_KEY_SAVED;
            open_group(APP_GROUP_LIBRARY); focus_item = APP_ITEM_SET_SGDB_AUTO;
        }
        /* 2026-10-30: the library by default ("DLC i inne" hidden), "Pokaż zakładkę DLC i inne" in Ustawienia, "Własne kanały
         * Wine" in Opcje runtime (set; the level row says so) and its keyboard with an error */
        else if (step == 127) { name = "library-dlc-hidden"; model.prefs.show_dlc_tab = 0; nav_open(&nav, NAV_LICENSES); nav_grid(&nav, 60, 6); nav_focus(&nav, 7); }
        else if (step == 128) {
            name = "settings-dlc-tab"; model.epic.feature = UI_FEATURE_READY; model.prefs.show_dlc_tab = 0;
            open_group(APP_GROUP_GENERAL); focus_item = APP_ITEM_SET_DLC_TAB;
        }
        else if (step == 129 || step == 130) {
            name = step == 129 ? "game-profile-wine-channels" : "text-wine-channels"; shell.game_appid = 1006; profile_model(1006);
            model.profile.wine_debug = 1; snprintf(model.profile.wine_channels, sizeof(model.profile.wine_channels), "%s", "+reg,+seh");
            model.runtime_caps_known = 1; model.runtime_caps = 0x22fu;
            nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE); nav_open(&nav, NAV_RUNTIME); nav_list(&nav, APP_RT_ROWS); nav_focus(&nav, APP_RT_WINE_CHANNELS);
            if (step == 130) { shell.text_field = UI_PTEXT_WINE_CHANNELS; text_editor_begin(&shell.text, "+reg,+SEH", UI_WINE_CHANNELS_BYTES - 1u);
                               shell.text.error = APP_TEXT_WINE_ERROR; nav_open(&nav, NAV_TEXT); nav_focus(&nav, 23); }
        }
        /* Runtime .6 (docs/GAME_PAD.md section 8): the key picker with its mouse row (side buttons, wheel), a wheel binding row
         * on that runtime (help) and the same profile on a runtime without mouse_wheel (note: left out at the launch). */
        else if (step >= 139 && step <= 141) {
            static const char *const mouse_names[3] = {"keys-mouse", "profile-mouse-wheel", "profile-mouse-unsupported"};
            name = mouse_names[step - 139]; shell.game_appid = 1006; profile_model(1006);
            model.profile.bindings[GAME_BUTTON_L1] = GAME_BIND_MOUSE_X1; model.profile.bindings[GAME_BUTTON_R1] = GAME_BIND_MOUSE_WHEEL_DOWN;
            model.runtime_caps_known = 1; model.runtime_caps = step == 141 ? 0x12fu : 0x812fu;
            nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE); nav_open(&nav, NAV_PROFILE); nav_list(&nav, APP_PROFILE_ROWS);
            nav_focus(&nav, APP_PROFILE_FIXED + GAME_BUTTON_R1);
            if (step == 139) { shell.bind_slot = GAME_BUTTON_R1; nav_open(&nav, NAV_KEYS); nav_keys(&nav, NAV_KEY_MAX); nav_focus(&nav, NAV_KEY_MAX - 1); }
        }
        /* 2026-10-30 (docs/STEAM_LIBRARY_SYNC.md): Konto Steam "Synchronizuj bibliotekę" - running (apps 128/560, also started by
         * itself at the start), an automatic retry after a network error, failed (library from the disk), done; "Konta" while
         * Steam and Epic sync (each row shows it) */
        else if (step >= 142 && step <= 146) {
            static const char *const sync_names[5] = {"login-sync-running", "login-sync-retry", "login-sync-failed", "login-sync-done", "accounts-syncing"};
            name = sync_names[step - 142]; snprintf(model.steam_name, sizeof(model.steam_name), "Gracz Łódź"); steam_synced();
            UiSteamSync *y = &model.steam_sync;
            if (step == 142 || step == 146) { y->state = UI_STEAM_SYNC_LOADING; y->step = UI_STEAM_STEP_APPS; y->done = 128; y->total = 560; }
            if (step == 143) { y->state = UI_STEAM_SYNC_LOADING; y->step = UI_STEAM_STEP_LICENSES; y->retry_seconds = 4; y->failure = LIBERR_STEAM; }
            if (step == 144) { y->state = UI_STEAM_SYNC_FAILED; y->failure = LIBERR_INCOMPLETE; y->from_disk = 1; }
            if (step == 146) {
                model.epic.feature = UI_FEATURE_READY; model.epic.state = UI_EPIC_SIGNED_IN; model.epic.sync = UI_EPIC_SYNC_LOADING;
                snprintf(model.epic.display_name, sizeof(model.epic.display_name), "EpicGracz"); nav_open(&nav, NAV_ACCOUNTS);
            } else { nav_open(&nav, NAV_LOGIN); nav_list(&nav, APP_LOGIN_BUTTONS); nav_focus(&nav, step == 143 ? 2 : APP_LOGIN_SYNC); }
        }
        /* docs/I18N.md (stage E0): "Język aplikacji / App language" (the last settings row) on Systemowy, then on English */
        else if (step == 147 || step == 148) {
            name = step == 147 ? "settings-app-language" : "settings-app-language-en";
            if (step == 148) (void)i18n_set_preference("en");
            open_group(APP_GROUP_GENERAL); focus_item = APP_ITEM_SET_APP_LANGUAGE;
        }
        /* 2026-11-02: "Dźwięki interfejsu" (docs/UI_SOUNDS.md) on Włączone with its help, "Wersja aplikacji" (docs/VERSIONING.md) */
        else if (step == 149 || step == 150) {
            name = step == 149 ? "settings-sounds" : "settings-version"; model.prefs.sounds_off = 0;
            open_group(step == 149 ? APP_GROUP_GENERAL : APP_GROUP_APP); focus_item = step == 149 ? APP_ITEM_SET_SOUNDS : APP_ITEM_SET_VERSION;
        }
        /* Night 2026-11-15: the details with "Ostatnia sesja: brak MFC80.DLL (Visual C++ 2005)" (P1, docs/SESSION_REASON.md) and the
         * "Resetuj Windows…" question (P3, docs/WINDOWS_RESET.md) */
        else if (step == 151 || step == 152) {
            name = step == 151 ? "details-last-session" : "confirm-windows-reset"; last_view = step == 151;
            shell.game_appid = 1006; nav_open(&nav, NAV_LICENSES); nav_open(&nav, NAV_GAME);
            if (step == 152) { shell.confirm_kind = APP_CONFIRM_WINDOWS_RESET; shell.confirm_appid = 1006; nav_open(&nav, NAV_CONFIRM); nav_focus(&nav, 1); }
        }
        /* Night 2026-11-15 L3 (docs/GAME_PRESETS.md): "Profil gry" with "Moje presety" focused (the game uses "Klawiatura"), then
         * the menu "Moje presety" over it */
        else if (step == 153 || step == 154) {
            name = step == 153 ? "game-profile-presets" : "presets-menu"; shell.game_appid = 1006; profile_model(1006);
            model.preset_feature = UI_FEATURE_READY; memset(&model.presets, 0, sizeof(model.presets));
            model.presets.appid = 1006; model.presets.state = UI_PRESETS_READY; model.presets.count = 2; model.presets.linked = 8;
            model.presets.entries[0].id = 3; snprintf(model.presets.entries[0].name, UI_PRESET_NAME_BYTES, "Pad");
            model.presets.entries[1].id = 8; model.presets.entries[1].games = 3; snprintf(model.presets.entries[1].name, UI_PRESET_NAME_BYTES, "Klawiatura");
            nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE); nav_list(&nav, app_shell_game_profile_rows(&model)); nav_focus(&nav, app_shell_game_profile_visible(&model, APP_GP_PRESETS));
            if (step == 154) { shell.menu_kind = APP_MENU_PRESETS; nav_open(&nav, NAV_CONTEXT); focus_item = APP_ITEM_PRESET_SAVE; }
        }
        /* 2026-12-13 (docs/NIGHT_PLAN_2026-12-13.md row 2): Ustawienia "Aktualizacja aplikacji" with an update found, the "Runtime" menu
         * while downloading, the "Aktualizacja aplikacji" menu, the install question with its notes, the runtime question before a
         * game, the restart question */
        else if (step >= 155 && step <= 160) {
            static const char *const sys_names[6] = {"settings-app", "settings-runtime-job", "settings-app-install", "confirm-update-install", "confirm-runtime",
                                                     "confirm-update-restart"};
            name = sys_names[step - 155];
            UiSysUpdate *y = &model.system; memset(y, 0, sizeof(*y));
            y->feature = UI_FEATURE_READY; y->rt_state = UI_RTF_MISSING; y->rt_zip = 374019138ull; y->rt_unpacked = 1098088376ull;
            snprintf(y->rt_version, sizeof(y->rt_version), "0.2.0-ps5steam.36"); snprintf(y->up_current, sizeof(y->up_current), "1.3.0");
            y->up_state = UI_UPD_AVAILABLE; snprintf(y->up_version, sizeof(y->up_version), "1.3.1");
            snprintf(y->up_prev, sizeof(y->up_prev), "1.2.21");
            snprintf(y->notes, sizeof(y->notes), "Pobieranie runtime'u z aplikacji (Ustawienia > Runtime).\nSamoaktualizacja z kopią poprzedniej wersji i "
                     "przywracaniem.\n\nPoprawki: kafelki Home znikają po usunięciu gry; dłuższe oczekiwanie na usunięcie kafelka.");
            if (step == 155) { full_state(); y->up_state = UI_UPD_AVAILABLE; snprintf(y->up_version, sizeof(y->up_version), "1.4.4");
                               open_group(APP_GROUP_APP); focus_item = APP_ITEM_UPD_INSTALL; }   /* 1.4.3: Aplikacja */
            else if (step == 156) {
                y->rt_state = UI_RTF_RUNNING; y->busy = 1; y->job = UI_SYS_CMD_RUNTIME; y->can_cancel = 1; y->rt_stage = 3; y->rt_done = 157088037ull; y->rt_total = 374019138ull;
                open_group(APP_GROUP_RUNTIME); focus_item = APP_ITEM_RT_CANCEL;
            } else if (step == 157 || step == 158) {
                open_group(APP_GROUP_APP); focus_item = APP_ITEM_UPD_INSTALL;
                if (step == 158) { shell.confirm_kind = APP_CONFIRM_UPDATE_INSTALL; shell.confirm_appid = 0; nav_open(&nav, NAV_CONFIRM); nav_focus(&nav, 1); focus_item = 0; }
            } else if (step == 159) {
                shell.game_appid = 1006; nav_open(&nav, NAV_LICENSES); nav_open(&nav, NAV_GAME);
                shell.confirm_kind = APP_CONFIRM_RUNTIME; shell.confirm_appid = 1006; nav_open(&nav, NAV_CONFIRM); nav_focus(&nav, 1);
            } else {
                y->up_state = UI_UPD_INSTALLED; y->restart_pending = UI_RESTART_APP; y->restart_seq = 1; snprintf(y->up_installed, sizeof(y->up_installed), "1.3.1"); shell.update_seen = 1; open_group(APP_GROUP_APP);
                shell.confirm_kind = APP_CONFIRM_UPDATE_RESTART; nav_open(&nav, NAV_CONFIRM); nav_focus(&nav, 1);
            }
        }
        /* 1.4.3 UX round: Konta with every account signed in and "Serwery pobierania" under each, Start with the Pomoc tile, every
         * help topic's page (one scrolled), "Domyślne ustawienia gier" with non-default values, the hub row on Domyślnie */
        else if (step == 161) { name = "accounts-full"; full_state(); nav_open(&nav, NAV_ACCOUNTS); nav_list(&nav, 6); nav_focus(&nav, 3); }
        else if (step == 162) { name = "start-help"; full_state(); nav.selected = NAV_TILE_HELP; }
        else if (step >= 163 && step < 163 + (int)APP_HELP_COUNT) {
            unsigned topic = (unsigned)(step - 163); name = help_names[topic]; full_state();
            nav_open(&nav, NAV_DETAIL); nav_list(&nav, APP_HELP_COUNT); nav_focus(&nav, topic); shell.help_topic = topic; nav_open(&nav, NAV_HELP_PAGE);
            if (topic == APP_HELP_TROUBLE) { nav_list(&nav, 6); nav_focus(&nav, 2); }   /* scrolled by two paragraphs */
        }
        else if (step == 175) { name = "settings-games-changed"; full_state(); model.prefs.cloud_off = 1; model.prefs.switch_keys = GAME_SWITCH_PRESET_WASD;
                                model.prefs.hud_small = 1; open_group(APP_GROUP_GAMES); focus_item = APP_ITEM_SET_SWITCH_KEYS; }
        else if (step == 176) { name = "game-profile-cloud-default"; full_state(); model.prefs.cloud_off = 1; shell.game_appid = 1006; profile_model(1006);
                                nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE); nav_list(&nav, APP_GP_ROWS); nav_focus(&nav, APP_GP_CLOUD); }
        /* 1.4.3 review: ui-perf.bin unreadable - "Zapisy w chmurze" paused (row value and help) */
        else if (step == 177) { name = "settings-games-paused"; full_state(); model.prefs.cloud_off = 1; model.prefs.cloud_unknown = 1;
                                open_group(APP_GROUP_GAMES); focus_item = APP_ITEM_SET_CLOUD; }
        /* 1.4.3: the runtime job in the top bar of every screen (full console state; with and without a game download), the Play
         * row, the launch screen of a game that waits for it, the exit question */
        else if (step >= 178 && step <= 192) {
            static const char *const rt_names[15] = {"topbar-runtime-library", "topbar-runtime-start", "topbar-runtime-details", "topbar-runtime-settings",
                "topbar-runtime-downloads", "topbar-runtime-check", "topbar-runtime-ready", "topbar-runtime-restart", "topbar-runtime-failed",
                "launch-runtime-running", "launch-runtime-ready", "launch-runtime-restart", "launch-runtime-failed", "exit-runtime", "exit-runtime-install"};
            name = rt_names[step - 178]; full_state(); model.launch_feature = UI_FEATURE_READY;
            const uint64_t total = 511005984ull;
            if (step == 178) { runtime_job(3, 1, 204472320ull, total); nav_open(&nav, NAV_LICENSES); nav_grid(&nav, 60, 6); nav_focus(&nav, 7); }
            else if (step == 179) { runtime_job(3, 2, 430000000ull, total); model.download_count = 0; nav.selected = 1; }
            else if (step == 180) { runtime_job(5, 0, 600000000ull, 1235024685ull); shell.game_appid = 1006; nav_open(&nav, NAV_LICENSES); nav_open(&nav, NAV_GAME); }
            else if (step == 181) { runtime_job(4, 1, 300000000ull, 1235024685ull); model.download_count = 0; open_group(APP_GROUP_LIBRARY); }
            else if (step == 182) { runtime_job(6, 0, 0, 0); nav_open(&nav, NAV_DOWNLOADS); nav_list(&nav, 3); nav_focus(&nav, 1); }
            else if (step == 183) { runtime_job(1, 0, 0, 0); model.download_count = 0; shell.game_appid = 1006; nav_open(&nav, NAV_LICENSES); nav_open(&nav, NAV_GAME); }
            else if (step == 184) { model.system_rt_ended = UI_RT_ENDED_READY; shell.runtime_for = 1006; shell.game_appid = 1006; nav_open(&nav, NAV_LICENSES); nav_open(&nav, NAV_GAME); }
            else if (step == 185) { model.system.restart_pending = UI_RESTART_RUNTIME; model.system.restart_seq = 1; shell.update_seen = 1; nav_open(&nav, NAV_LICENSES);
                                    nav_grid(&nav, 60, 6); nav_focus(&nav, 7); }
            else if (step == 186) { runtime_end(UI_RTF_FAILED, UI_SYSERR_NETWORK, 0); model.system_rt_ended = UI_RT_ENDED_FAILED;
                                    model.download_count = 0; nav.selected = 1; }
            else if (step == 187) { runtime_job(3, 1, 204472320ull, total); runtime_launch(); }
            else if (step == 188) { runtime_end(UI_RTF_OK, 0, 0); runtime_launch(); }
            else if (step == 189) { model.system.restart_pending = UI_RESTART_RUNTIME; model.system.restart_seq = 1; shell.update_seen = 1; runtime_launch(); }
            else if (step == 190) { runtime_end(UI_RTF_FAILED, UI_SYSERR_NETWORK, 0); model.system.rt_state = UI_RTF_MISSING; runtime_launch(); }   /* a state check after it */
            else { runtime_job(step == 191 ? 3 : 6, 1, step == 191 ? 204472320ull : 0, step == 191 ? total : 0); nav_open(&nav, NAV_EXIT); nav_focus(&nav, 1); }
        }
        /* 1.4.3 review: an install that failed after its commit (the restart recovers: top bar, launch screen); the exit question with
         * only the runtime downloading (no auto-resume sentence); the header's one width budget - three accounts, a game download, the
         * runtime, a long search and the controller warning (Library; English in the second pass) */
        else if (step >= 193 && step <= 196) {
            static const char *const rv_names[4] = {"topbar-runtime-recover", "launch-runtime-recover", "exit-runtime-alone", "library-runtime-search"};
            name = rv_names[step - 193]; full_state(); model.launch_feature = UI_FEATURE_READY;
            if (step == 193) { runtime_end(UI_RTF_FAILED, UI_SYSERR_SPACE, 1); nav_open(&nav, NAV_LICENSES); nav_grid(&nav, 60, 6); nav_focus(&nav, 7); }
            else if (step == 194) { runtime_end(UI_RTF_FAILED, UI_SYSERR_SPACE, 1); runtime_launch(); }
            else if (step == 195) { runtime_job(3, 1, 204472320ull, 511005984ull); model.download_count = 0; nav_open(&nav, NAV_EXIT); nav_focus(&nav, 1); }
            else {
                runtime_job(3, 2, 430000000ull, 511005984ull); controller = 0;
                snprintf(model.query, sizeof(model.query), "%s", "the elder scrolls legendary edition goty");
                model.total = 7; nav_open(&nav, NAV_LICENSES); nav_grid(&nav, 7, 6); nav_focus(&nav, 1);
            }
        }
        /* 1.4.4: "Wyjście 120 Hz" - the row of Domyślne ustawienia gier on (help), a game's runtime options on Domyślne (value with
         * Ustawienia's choice, the note) */
        else if (step == 197) { name = "settings-games-hz"; full_state(); model.prefs.refresh_120 = 1; open_group(APP_GROUP_GAMES); focus_item = APP_ITEM_SET_HZ; }
        /* 1.4.5 "Dostęp przez sieć" (docs/LAN_ACCESS.md): on, with its address, pairing code and QR */
        else if (step == 200) {
            name = "settings-library-lanweb"; full_state(); model.lan_web.feature = UI_FEATURE_READY; model.lan_web.state = UI_LAN_WEB_ON;
            snprintf(model.lan_web.url, sizeof(model.lan_web.url), "%s", "http://198.51.100.20:9040/"); snprintf(model.lan_web.code, sizeof(model.lan_web.code), "%s", "482917");
            (void)qr_generate_lan_web(model.lan_web.url, &model.lan_web.qr); open_group(APP_GROUP_LIBRARY); focus_item = APP_ITEM_SET_LAN_WEB;
        }
        else if (step == 198) {
            name = "runtime-hz-default"; shell.game_appid = 1006; profile_model(1006); model.prefs.refresh_120 = 1;
            model.runtime_caps_known = 1; model.runtime_caps = 0x27u | UI_RUNTIME_CAP_AUDIO_SURROUND | UI_RUNTIME_CAP_REFRESH_120 | UI_RUNTIME_CAP_HUD;
            nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE); nav_open(&nav, NAV_RUNTIME); nav_list(&nav, app_shell_runtime_rows(&model));
            nav_focus(&nav, APP_RT_FAST_CLOCK + 2u);   /* "Szybki zegar (TSC)", "Wyjście dźwięku", then this row */
        }
        /* 1.4.5: Ogólne > "Podświetlenie pada" (docs/LIGHT_BAR.md) focused: its value and help */
        else if (step == 199) { name = "settings-lightbar"; full_state(); open_group(APP_GROUP_GENERAL); focus_item = APP_ITEM_SET_LIGHTBAR; }
        else if (step >= 201 && step <= 203) {
            name = step == 201 ? "launch-relaunch" : step == 202 ? "launch-relaunch-memory" : "launch-relaunch-declined";
            UiLaunch *l = &model.launch;
            l->appid = GAME_ID(PROVIDER_EPIC, 7); l->session = 19; l->state = UI_LAUNCH_RESULT;
            l->outcome = step == 201 ? UI_OUTCOME_CLEAN : UI_OUTCOME_NO_FRAME;   /* the launcher drew a frame before handing off */
            snprintf(l->name, sizeof(l->name), "%s", names[6]);
            l->started_at = 1761300000; l->ended_at = 1761300010; l->after_cloud = UI_STEP_FAILED;
            l->relaunch_changes = SESSION_CHANGE_EXECUTABLE | SESSION_CHANGE_ARGUMENTS | SESSION_CHANGE_WORKDIR | SESSION_CHANGE_EPIC_ARGS;
            l->memory_fix = step == 202 ? UI_MEMFIX_ASK : step == 203 ? UI_MEMFIX_DECLINED : UI_MEMFIX_NONE;
            model.launch_feature = UI_FEATURE_READY;
            nav_open(&nav, NAV_LAUNCH);
        }
        /* 1.4.5 (docs/DENUVO.md): "Denuvo: bezpośrednie wywołania" on for a game detected as Denuvo (help, the detected note), runtime .19 rows */
        else if (step == 204) {
            name = "runtime-denuvo"; shell.game_appid = 1006; profile_model(1006); model.profile.sud = 1; model.profile.denuvo = 1; model.profile.cpu_cores = 3;
            model.runtime_caps_known = 1; model.runtime_caps = 0x27u | UI_RUNTIME_CAP_AUDIO_SURROUND | UI_RUNTIME_CAP_REFRESH_120 | UI_RUNTIME_CAP_HUD;
            nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE); nav_open(&nav, NAV_RUNTIME); nav_list(&nav, app_shell_runtime_rows(&model));
            nav_focus(&nav, app_shell_runtime_rows(&model) - 2u);   /* the next to last row */
        }
        else if (step >= 205 && step <= 207) {
            full_state(); model.runtime = UI_RUNTIME_OUTDATED; shell.runtime_attempted = 1;
            if (step == 205) {
                name = "runtime-auto-dialog"; runtime_job(3, 1, 2000000, 511005984ull); model.system.job = UI_SYS_CMD_RUNTIME_AUTO;
                shell.confirm_kind = APP_CONFIRM_RUNTIME_AUTO; nav_open(&nav, NAV_CONFIRM);
            } else {
                runtime_end(UI_RTF_CANCELLED, UI_SYSERR_CANCELLED, 0);
                if (step == 206) { name = "runtime-auto-library"; nav_open(&nav, NAV_LICENSES); nav_grid(&nav, 60, 6); nav_focus(&nav, 59); }
                else { name = "runtime-auto-settings"; nav_open(&nav, NAV_SETTINGS); nav_list(&nav, APP_GROUP_COUNT); nav_focus(&nav, APP_GROUP_RUNTIME); }
            }
        }
        else if (step >= 208 && step <= 211) {
            static const char *const themes[] = {"theme-steam", "theme-epic", "theme-gog", "theme-christmas"};
            name = themes[step-208]; full_state(); open_group(APP_GROUP_GENERAL); focus_item = APP_ITEM_SET_THEME;
            model.prefs.ext_flags = (uint32_t)(step-208) << UI_EXT_THEME_SHIFT;
        }
        else if (step>=212 && step<=214) {
            UiLaunch *l=&model.launch;
            l->appid=1006;l->session=7;snprintf(l->name,sizeof(l->name),"%s",names[6]);
            if(step==212){
                name="launch-online";l->state=UI_LAUNCH_FAILED;l->steps[0]=UI_STEP_FAILED;
                l->error=UI_LAUNCH_E_STEAMWORKS;l->online_stage=SO_STAGE_LINK;
                i18n_code_set(&l->reason_code,I18N_ONLINE_LIBRARY_LINK);
            }else{
                l->state=UI_LAUNCH_RESULT;l->outcome=UI_OUTCOME_START_FAILED;
                if(step==213){name="launch-online-host";l->online_failure=9;l->online_stage=SO_STAGE_HOST+8;}
                else{name="launch-online-title";l->online_stage=SO_STAGE_TITLE;}
                l->steps[0]=l->steps[1]=l->steps[2]=UI_STEP_DONE;
            }
            model.launch_feature=UI_FEATURE_READY;nav_open(&nav,NAV_LAUNCH);
        }
        if (view_lang) { snprintf(en_name, sizeof(en_name), "%s-en", name); name = en_name; }
        /* list views need their items: one app_shell pass builds them */
        if (nav.view == NAV_GAME || nav.view == NAV_CONTEXT || nav.view == NAV_SETTINGS || nav.view == NAV_SETTINGS_GROUP || nav.view == NAV_CLOUD ||
            nav.view == NAV_LAUNCH || nav.view == NAV_EPIC || nav.view == NAV_ACCOUNTS || nav.view == NAV_GOG ) {
            shell.launch_seen = model.launch.session; shell.cloud_seen = model.cloud.revision; /* already shown */
            Navigation before = nav;
            AppActions a = app_shell_update_ui(&shell, &nav, &before, &net, &model);
            (void)a;
            UiViewRequest r; ui_view_request(&view, &nav, &shell, &model, clock, &r); sync_model(&r);
            before = nav; a = app_shell_update_ui(&shell, &nav, &before, &net, &model);
            if (focus_item && shell.item_count) {
                nav_list(&nav, shell.item_count); nav_focus(&nav, item_row(focus_item));
                before = nav; a = app_shell_update_ui(&shell, &nav, &before, &net, &model);
            }
        }
        focus_item = 0;
        if (capture_out) capture_count = 0;   /* only the texts of this view's frames */
        ui_render_invalidate(render);
        Frame f = frame(clock);
        f = frame(clock + (transition_mid ? transition_mid : 400)); /* animations settled (a transition: its middle) */
        if (transition_mid && !(f.animating & UI_ANIMATING_MOTION)) { fprintf(stderr, "%s: transition not running\n", name); failed = 1; }
        transitions = 0; transition_mid = 0;
        failed |= check(&f, name);
        if (dir) write_ppm(dir, name);
        capture_view(name, k == 0);
        if (!capture_lang[0]) (void)i18n_set_language("pl");
        size_unknown_view = 0; strict_covers = 0; large_covers = 0; cloud_pending_view = 0; providers_view = 0; unsupported_view = 0; eos_view = 0; local_view = 0; gog_view = 0;
        desc_view = 0; memset(&model.meta, 0, sizeof(model.meta)); shell.desc_open = 0; shell.desc_moves = 0;
        model.detail.full_state = UI_DESC_NONE; model.detail.full_description[0] = 0;
        tile_view = 0; last_view = 0; model.preset_feature = UI_FEATURE_MISSING; memset(&model.presets, 0, sizeof(model.presets));
        memset(&model.system, 0, sizeof(model.system)); shell.update_seen = 0;
        printf("%s{\"name\":\"%s\",\"instances\":%u,\"missing\":%d,\"errors\":%d,\"record_us\":%llu,\"raster_us\":%llu}",
               k ? "," : "", name, f.instances, f.missing, f.errors, (unsigned long long)f.record_us, (unsigned long long)f.raster_us);
    }
    view_lang = NULL;
    printf("],\"failed\":%d}\n", failed);
    return failed;
}

static int virtual_cost(void)
{
    uint32_t sizes[2] = {60, 20000}, inst[2] = {0, 0};
    for (int k = 0; k < 2; ++k) {
        setup(sizes[k]);
        nav_open(&nav, NAV_LICENSES); nav_grid(&nav, sizes[k], 6); nav_focus(&nav, 30);
        Frame f = frame(1000);
        f = frame(2000);
        if (check(&f, "virtual")) return 1;
        inst[k] = f.instances;
        UiViewRequest r;
        ui_view_request(&view, &nav, &shell, &model, 2000, &r);
        if (r.window_count > UI_WINDOW_MAX || r.window_first > 30 || r.window_first + r.window_count < 42) { fprintf(stderr, "window %u+%u\n", r.window_first, r.window_count); return 1; }
    }
    /* deep in the list: same cost, window near the focus */
    setup(20000);
    nav_open(&nav, NAV_LICENSES); nav_grid(&nav, 20000, 6); nav_focus(&nav, 19999);
    Frame f = frame(1000); f = frame(2000);
    UiViewRequest r;
    ui_view_request(&view, &nav, &shell, &model, 2000, &r);
    int ok = !check(&f, "deep") && r.window_first <= 19999 && r.window_first + r.window_count >= 20000 &&
             r.window_count <= UI_WINDOW_MAX && f.instances <= inst[1] + 200 && inst[1] <= inst[0] + 200;
    uint32_t covers[48u];
    unsigned n = ui_view_covers(&view, &nav, &shell, &model, covers, 48u);
    ok = ok && n >= 1 && covers[0] == 1000u + 19999u;
    printf("{\"instances_60\":%u,\"instances_20000\":%u,\"instances_last\":%u,\"window_first\":%u,\"window_count\":%u,\"covers\":%u,\"ok\":%d}\n",
           inst[0], inst[1], f.instances, r.window_first, r.window_count, n, ok);
    return !ok;
}

static int perf(uint32_t total, unsigned frames)
{
    setup(total);
    nav_open(&nav, NAV_LICENSES); nav_grid(&nav, total, 6);
    uint64_t clock = 1000, worst = 0, sum = 0, record = 0, raster_sum = 0, worst_raster = 0;
    Frame f = frame(clock);
    unsigned partial = 0;
    uint64_t samples[4096];
    unsigned count = 0;
    for (unsigned i = 0; i < frames; ++i) {
        /* move down one row every 6 frames (scroll animation), right otherwise */
        unsigned focus = nav_current_focus(&nav);
        nav_focus(&nav, i % 6 == 5 ? focus + UI_GRID_COLUMNS : (focus % 6 < 5 ? focus + 1 : focus - 5));
        clock += 33;
        uint64_t t0 = now_us();
        f = frame(clock);
        uint64_t spent = now_us() - t0;
        if (check(&f, "perf")) return 1;
        sum += spent; record += f.record_us; raster_sum += f.raster_us;
        if (spent > worst) worst = spent;
        if (f.raster_us > worst_raster) worst_raster = f.raster_us;
        if (f.kind == 1) ++partial;
        if (count < 4096) samples[count++] = spent;
    }
    /* p95 */
    for (unsigned i = 1; i < count; ++i) { uint64_t k = samples[i]; unsigned j = i; while (j && samples[j-1] > k) { samples[j] = samples[j-1]; --j; } samples[j] = k; }
    uint64_t p95 = count ? samples[(count * 95u) / 100u < count ? (count * 95u) / 100u : count - 1] : 0;
    printf("{\"entries\":%u,\"frames\":%u,\"mean_us\":%llu,\"p95_us\":%llu,\"max_us\":%llu,\"record_mean_us\":%llu,\"raster_mean_us\":%llu,\"raster_max_us\":%llu,\"partial_frames\":%u}\n",
           total, frames, (unsigned long long)(frames ? sum / frames : 0), (unsigned long long)p95, (unsigned long long)worst,
           (unsigned long long)(frames ? record / frames : 0), (unsigned long long)(frames ? raster_sum / frames : 0),
           (unsigned long long)worst_raster, partial);
    return 0;
}

static int damage(void)
{
    setup(60);
    nav_open(&nav, NAV_LICENSES); nav_grid(&nav, 60, 6); nav_focus(&nav, 7);
    uint64_t clock = 1000;
    ui_render_invalidate(render);
    Frame f = frame(clock);
    unsigned partial = 0, compared = 0;
    for (unsigned i = 0; i < 40; ++i) {
        unsigned focus = nav_current_focus(&nav);
        if (i % 3 == 0) nav_focus(&nav, focus % 6 < 5 ? focus + 1 : focus - 5);
        if (i == 20) model.notice = UI_NOTICE_FAVORITE_ADDED;
        clock += 33;
        f = frame(clock);
        if (f.kind == 1) ++partial;
        /* full redraw of the same list into a second buffer */
        memcpy(reference, pixels, sizeof(pixels));
        ui_render_invalidate(render);
        /* re-record the same frame and draw it fully */
        f = frame(clock);
        if (memcmp(reference, pixels, sizeof(pixels))) { fprintf(stderr, "partial != full at %u\n", i); return 1; }
        ++compared;
    }
    printf("{\"compared\":%u,\"partial\":%u}\n", compared, partial);
    return partial ? 0 : 1;
}

static int geometry(void)
{
    uint32_t first, last;
    int ok = 1;
    ui_grid_rows(0.0f, 0, &first, &last); ok &= first == 0 && last == 0;
    ui_grid_rows(0.0f, 60, &first, &last); ok &= first == 0 && last == 1;
    ui_grid_rows(0.5f, 60, &first, &last); ok &= first == 0 && last == 2;
    ui_grid_rows(1e9f, 60, &first, &last); ok &= first == 9 && last == 9;
    ui_grid_rows(-5.0f, 60, &first, &last); ok &= first == 0;
    ok &= ui_grid_target(0, 60) == 0.0f && ui_grid_target(13, 60) == 2.0f;
    float max = ui_grid_target(59, 60);
    ok &= max > 7.0f && max < 9.0f && ui_grid_target(1000, 60) == max && ui_grid_target(5, 6) == 0.0f;
    ok &= ui_grid_target(19999, 20000) < 3334.0f && ui_grid_target(19999, 20000) > 3332.0f;
    printf("{\"ok\":%d,\"max_60\":%.3f}\n", ok, (double)max);
    return !ok;
}

static int flow(void)
{
    setup(60);
    uint64_t clock = 1000;
    AppActions a = press(NAV_ACCEPT, &clock);            /* Start -> Biblioteka */
    if (nav.view != NAV_LICENSES) return 10;
    press(NAV_RIGHT, &clock); press(NAV_DOWN, &clock);   /* focus 7 */
    if (nav.exit_choice != 7 || shell.grid_appid != 1007) return 11;
    a = press(NAV_ACCEPT, &clock);
    if (nav.view != NAV_GAME || shell.game_appid != 1007) return 12;
    (void)tick(0, &clock);
    if (!shell.item_count || shell.items[0].item != APP_ITEM_INSTALL) return 13;
    a = press(NAV_ACCEPT, &clock);                       /* Zainstaluj… */
    if (nav.view != NAV_INSTALL) return 14;
    (void)tick(0, &clock);
    if (nav.exit_choice != 1) return 140;                /* WP-J2: starts on the default drive (USB 1) */
    a = press(NAV_ACCEPT, &clock);                       /* USB 1 */
    if (nav.view != NAV_GAME || a.intent_count != 1 || a.intents[0].kind != UI_INTENT_INSTALL || a.intents[0].appid != 1007 ||
        a.intents[0].value != 16) return 15;
    press(NAV_BACK, &clock);
    if (nav.view != NAV_LICENSES || nav.exit_choice != 7) return 16;
    a = press(NAV_R3, &clock);
    if (a.intent_count != 1 || a.intents[0].kind != UI_INTENT_FAVORITE || a.intents[0].appid != 1007) return 17;
    a = press(NAV_R1, &clock);
    if (a.intent_count != 1 || a.intents[0].kind != UI_INTENT_TAB || a.intents[0].value != UI_TAB_INSTALLED || shell.restore_appid != 1007) return 18;
    a = press(NAV_L1, &clock);   /* "DLC i inne" hidden by default (2026-10-30): L1 wraps to "Ulubione" */
    if (a.intents[0].value != UI_TAB_FAVORITES || ui_tab_visible(&model, UI_TAB_OTHER) || ui_tab_step(&model, UI_TAB_FAVORITES, 1) != UI_TAB_ALL) return 19;
    model.prefs.show_dlc_tab = 1; a = press(NAV_L1, &clock);
    if (a.intents[0].value != UI_TAB_OTHER) return 194;
    /* Item 66: two platforms in the library: their tabs sit between "Ulubione" and "DLC i inne"; GOG (absent) is skipped. */
    model.providers = (1u << PROVIDER_STEAM) | (1u << PROVIDER_EPIC);
    model.tab = UI_TAB_OTHER; a = press(NAV_L1, &clock);
    if (a.intents[0].value != UI_TAB_EPIC) return 190;
    model.tab = UI_TAB_FAVORITES; a = press(NAV_R1, &clock);
    if (a.intents[0].value != UI_TAB_STEAM) return 191;
    model.tab = UI_TAB_EPIC; a = press(NAV_R1, &clock);
    if (a.intents[0].value != UI_TAB_OTHER || ui_tab_step(&model, UI_TAB_OTHER, 1) != UI_TAB_ALL) return 192;
    model.providers = 1u << PROVIDER_EPIC;   /* one platform: no platform tabs, the hidden current tab steps to a visible one */
    if (ui_tab_visible(&model, UI_TAB_EPIC) || ui_tab_step(&model, UI_TAB_EPIC, 1) != UI_TAB_OTHER || ui_tab_step(&model, UI_TAB_FAVORITES, 1) != UI_TAB_OTHER) return 193;
    model.providers = 0; model.tab = UI_TAB_ALL;
    a = press(NAV_R2, &clock);
    if (a.jump != 1) return 20;
    a = press(NAV_SQUARE, &clock);
    if (nav.view != NAV_CONTEXT || shell.menu_kind != APP_MENU_LIBRARY) return 21;
    (void)tick(0, &clock);
    /* Find the sort row and run it twice (menu stays open). */
    unsigned sort_row = 0;
    for (unsigned i = 0; i < shell.item_count; ++i) if (shell.items[i].item == APP_ITEM_SORT) sort_row = i;
    nav_focus(&nav, sort_row);
    a = press(NAV_ACCEPT, &clock);
    if (nav.view != NAV_CONTEXT || a.sort_mode != 2 /* NAME_DESC */ || a.sort_appid != 1007) return 22;
    press(NAV_BACK, &clock);
    a = press(NAV_TRIANGLE, &clock);
    if (nav.view != NAV_SEARCH || !shell.search_active) return 23;
    press(NAV_BACK, &clock);
    if (nav.view != NAV_LICENSES) return 24;
    a = press(NAV_OPTIONS, &clock);
    if (nav.view != NAV_MAIN_MENU) return 25;
    press(NAV_BACK, &clock);
    /* Draw every visited state without errors */
    Frame f = frame(clock);
    if (check(&f, "flow")) return 26;
    printf("{\"flow\":true}\n");
    return 0;
}

/* WP-J2: settings, storage, profile editor + key picker, Cloud dialog, launch
 * screen and help driven through app_shell, every state drawn cleanly. */
static int flow2(void)
{
    setup(60);
    uint64_t clock = 1000;
    /* 1.4.3 UX round: Ustawienia -> Ogólne (start screen, renderer) -> back -> Biblioteka i pobieranie (SteamGridDB key) */
    nav.selected = NAV_TILE_SETTINGS;
    AppActions a = press(NAV_ACCEPT, &clock);
    if (nav.view != NAV_SETTINGS) return 10;
    (void)tick(0, &clock);
    a = press(NAV_ACCEPT, &clock);                                                                          /* Ogólne */
    if (nav.view != NAV_SETTINGS_GROUP || shell.settings_group != APP_GROUP_GENERAL) return 101;
    (void)tick(0, &clock);
    press(NAV_DOWN, &clock); press(NAV_DOWN, &clock);                                                       /* language, sounds, start screen */
    a = press(NAV_RIGHT, &clock);
    if (a.settings_tile != 1) return 11;
    press(NAV_DOWN, &clock);
    a = press(NAV_ACCEPT, &clock);
    if (a.intent_count != 1 || a.intents[0].kind != UI_INTENT_PREF_RENDERER || a.intents[0].value != UI_RENDERER_CPU) return 12;
    Frame f = frame(clock);
    if (check(&f, "settings")) return 13;
    press(NAV_BACK, &clock);
    if (nav.view != NAV_SETTINGS || nav.exit_choice != 0) return 102;
    press(NAV_DOWN, &clock); a = press(NAV_ACCEPT, &clock);                                                 /* Biblioteka i pobieranie */
    if (nav.view != NAV_SETTINGS_GROUP || shell.settings_group != APP_GROUP_LIBRARY) return 103;
    (void)tick(0, &clock);
    while (nav.exit_choice < shell.item_count && shell.items[nav.exit_choice].item != APP_ITEM_SET_SGDB) press(NAV_DOWN, &clock);
    a = press(NAV_SQUARE, &clock);                                                                          /* no key saved: nothing to remove */
    if (a.intent_count || a.notice != UI_NOTICE_UNAVAILABLE) return 141;
    a = press(NAV_ACCEPT, &clock);                                                                          /* the key keyboard */
    if (nav.view != NAV_TEXT || shell.text_field != UI_PTEXT_SGDB_KEY || shell.text.draft[0]) return 142;
    a = press(NAV_BACK, &clock);
    if (nav.view != NAV_SETTINGS_GROUP || a.intent_count) return 143;                                       /* no profile intents */
    while (nav.exit_choice + 1 < shell.item_count) press(NAV_DOWN, &clock);
    f = frame(clock);
    if (check(&f, "settings-scrolled")) return 144;                                                       /* the last row */
    press(NAV_BACK, &clock); press(NAV_BACK, &clock);
    if (nav.view != NAV_MENU) return 16;
    /* Pomoc from its tile: a topic, the next one, back to the topics */
    nav.selected = NAV_TILE_HELP; press(NAV_ACCEPT, &clock);
    if (nav.view != NAV_DETAIL) return 17;
    (void)tick(0, &clock);
    press(NAV_DOWN, &clock); press(NAV_ACCEPT, &clock);
    if (nav.view != NAV_HELP_PAGE || shell.help_topic != APP_HELP_ACCOUNTS) return 18;
    (void)tick(0, &clock); press(NAV_RIGHT, &clock);
    if (shell.help_topic != APP_HELP_INSTALL) return 19;
    f = frame(clock);
    if (check(&f, "help-page")) return 20;
    press(NAV_BACK, &clock);
    if (nav.view != NAV_DETAIL || nav.exit_choice != APP_HELP_INSTALL) return 21;
    press(NAV_BACK, &clock);
    if (nav.view != NAV_MENU) return 22;
    /* Library -> installed game -> Profil sterowania -> key picker */
    nav.selected = NAV_TILE_LIBRARY; press(NAV_ACCEPT, &clock);
    nav_focus(&nav, 6); a = press(NAV_ACCEPT, &clock);
    if (nav.view != NAV_GAME || shell.game_appid != 1006) return 17;
    (void)tick(0, &clock);
    unsigned row = 0;
    for (unsigned i = 0; i < shell.item_count; ++i) if (shell.items[i].item == APP_ITEM_PROFILE) row = i;
    nav_focus(&nav, row);
    a = press(NAV_ACCEPT, &clock);
    if (nav.view != NAV_GAME_PROFILE || a.intent_count != 1 || a.intents[0].kind != UI_INTENT_PROFILE) return 18;
    f = frame(clock);
    if (check(&f, "profile-loading")) return 19;
    profile_model(1006); model.profile.dirty = 0; files_model(1006);
    (void)tick(0, &clock);
    f = frame(clock);
    if (check(&f, "game-profile")) return 38;
    a = press(NAV_ACCEPT, &clock);                               /* Plik uruchomieniowy -> picker */
    if (nav.view != NAV_PICK) return 39;
    (void)tick(0, &clock); f = frame(clock);
    if (check(&f, "pick")) return 40;
    press(NAV_DOWN, &clock); a = press(NAV_ACCEPT, &clock);
    if (nav.view != NAV_GAME_PROFILE || a.intent_count != 1 || a.intents[0].value != UI_PROFILE_VALUE(UI_PFIELD_EXECUTABLE, 1)) return 41;
    press(NAV_DOWN, &clock); a = press(NAV_ACCEPT, &clock);      /* Parametry -> keyboard */
    if (nav.view != NAV_TEXT) return 42;
    f = frame(clock); if (check(&f, "text")) return 43;
    nav_focus(&nav, SEARCH_APPLY); a = press(NAV_ACCEPT, &clock);
    if (nav.view != NAV_GAME_PROFILE || a.text_field != UI_PTEXT_ARGUMENTS || strcmp(a.text, "-skipintro -lang=pl")) return 44;
    nav_focus(&nav, APP_GP_RUNTIME); a = press(NAV_ACCEPT, &clock);
    if (nav.view != NAV_RUNTIME) return 45;
    (void)tick(0, &clock); f = frame(clock); if (check(&f, "runtime")) return 46;
    press(NAV_BACK, &clock);
    nav_focus(&nav, APP_GP_CONTROLS); a = press(NAV_ACCEPT, &clock);
    if (nav.view != NAV_PROFILE) return 47;
    (void)tick(0, &clock);
    for (int i = 0; i < APP_PROFILE_FIXED; ++i) press(NAV_DOWN, &clock);
    if (nav.exit_choice != APP_PROFILE_FIXED) return 20;
    a = press(NAV_ACCEPT, &clock);
    if (nav.view != NAV_KEYS) return 21;
    f = frame(clock);
    if (check(&f, "keys")) return 22;
    press(NAV_RIGHT, &clock);
    a = press(NAV_ACCEPT, &clock);
    if (nav.view != NAV_PROFILE || a.intent_count != 1 || a.intents[0].kind != UI_INTENT_PROFILE_SET) return 23;
    model.profile.bindings[0] = (uint16_t)(a.intents[0].value & 0xffffu); model.profile.dirty = 1; model.profile.preset = 0;
    for (int i = 0; i < 12; ++i) press(NAV_DOWN, &clock);    /* scrolls the row list */
    f = frame(clock); f = frame(clock + 400);
    if (check(&f, "profile")) return 24;
    a = press(NAV_BACK, &clock);
    if (nav.view != NAV_GAME_PROFILE || a.intent_count) return 48;
    a = press(NAV_BACK, &clock);
    if (nav.view != NAV_GAME || a.intent_count != 1 || a.intents[0].kind != UI_INTENT_PROFILE_CLOSE) return 25;
    memset(&model.profile, 0, sizeof(model.profile));
    /* a Cloud decision opens above the details */
    model.cloud.state = UI_CLOUD_DECISION; model.cloud.choice = UI_CLOUD_CHOICE_CONFLICT; model.cloud.appid = 1006; model.cloud.revision = 3;
    (void)tick(0, &clock);
    if (nav.view != NAV_CLOUD) return 26;
    (void)tick(0, &clock);
    f = frame(clock);
    if (check(&f, "cloud")) return 27;
    a = press(NAV_ACCEPT, &clock);
    if (nav.view != NAV_GAME || a.intents[0].kind != UI_INTENT_CLOUD_RESOLVE || a.intents[0].value != UI_CLOUD_KEEP_LOCAL) return 28;
    model.cloud.state = UI_CLOUD_RUNNING;
    /* the launch screen opens for a new flow; circle cancels the checks */
    model.launch.state = UI_LAUNCH_PREFLIGHT; model.launch.appid = 1006; model.launch.session = 1; model.launch.steps[0] = UI_STEP_ACTIVE;
    (void)tick(0, &clock);
    if (nav.view != NAV_LAUNCH) return 29;
    (void)tick(0, &clock);
    f = frame(clock);
    if (check(&f, "launch")) return 30;
    /* The guest setup instruction must fit the existing note even when Cloud is offline. */
    model.launch.note = UI_LAUNCH_NOTE_AOW3_GUEST; model.launch.cloud_offline = 1;
    for (unsigned lang = 0; lang < 2; ++lang) {
        (void)i18n_set_language(lang ? "en" : "pl");
        capture_count = 0; ui_render_invalidate(render); dl_text_capture(capture_text, NULL);
        f = frame(++clock);
        dl_text_capture(NULL, NULL);
        if (check(&f, "guest")) return 49;
        int seen = 0;
        for (unsigned i = 0; i < capture_count; ++i)
            if (!capture_cut[i] && !strcmp(capture_texts[i], i18n_text(I18N_SYS_LAUNCH_NOTE_AOW3_GUEST))) ++seen;
        if (seen != 1) return 50;
    }
    (void)i18n_set_language("pl");
    a = press(NAV_BACK, &clock);
    if (nav.view != NAV_GAME || a.intents[0].kind != UI_INTENT_LAUNCH_CANCEL) return 31;
    memset(&model.launch, 0, sizeof(model.launch));
    /* Options -> Pomoc; Start circle -> Zakończenie (Zostań) */
    press(NAV_OPTIONS, &clock);
    if (nav.view != NAV_MAIN_MENU) return 32;
    (void)tick(0, &clock);
    for (unsigned i = 0; i < NAV_MAIN_HELP; ++i) press(NAV_DOWN, &clock);
    press(NAV_ACCEPT, &clock);
    if (nav.view != NAV_DETAIL) return 33;
    f = frame(clock);
    if (check(&f, "help")) return 34;
    while (nav.view != NAV_MENU) press(NAV_BACK, &clock);
    press(NAV_BACK, &clock);
    if (nav.view != NAV_EXIT) return 35;
    f = frame(clock);
    if (check(&f, "exit")) return 36;
    press(NAV_ACCEPT, &clock);
    if (nav.view != NAV_MENU || nav.exit_requested) return 37;
    printf("{\"flow2\":true}\n");
    return 0;
}

/* Every fixed Polish text the UI 2.0 screens can show has all glyphs. */
static int texts(void)
{
    DrawList *dl = ui_render_begin(render);
    const FontAtlas *atlas = ui_render_atlas(render);
    int missing = 0, count = 0;
    for (int i = 1; i < UI_NOTICE_COUNT; ++i) { missing += dl_text(dl, atlas, UI_FONT_BODY, ui_notice_text(i), 0, 50, dl_rgb(0xffffff), NULL); ++count; }
    if (ui_notice_text(0)[0] || ui_notice_text(UI_NOTICE_COUNT)[0] || ui_notice_text(-1)[0]) return 1;
    setup(60);
    model.offline.count = 1;
    snprintf(model.offline.rows[0].name, sizeof(model.offline.rows[0].name), "Game");
    snprintf(model.offline.rows[0].version, sizeof(model.offline.rows[0].version), "1.0");
    dl = ui_render_begin(render);   /* All notices plus the menu labels no longer fit one draw list. */
    for (int item = 1; item < APP_ITEM_COUNT; ++item) {
        if (item == APP_ITEM_SET_STORAGE) continue;   /* 1.4.3: left Ustawienia, no row any more */
        shell.items[0] = (AppMenuItem){(uint8_t)item, (uint8_t)(item & 1), 0};
        shell.item_count = 1;
        char value[64];
        const char *label = app_shell_item_label(&shell, &model, 0, value, sizeof(value));
        if (!label[0]) { fprintf(stderr, "item %d has no label\n", item); return 1; }
        missing += dl_text(dl, atlas, UI_FONT_BODY, label, 0, 50, dl_rgb(0xffffff), NULL);
        missing += dl_text(dl, atlas, UI_FONT_SMALL, value, 0, 50, dl_rgb(0xffffff), NULL);
        count += 2;
    }
    for (int tab = 0; tab < UI_TAB_COUNT; ++tab) { missing += dl_text(dl, atlas, UI_FONT_SMALL, app_shell_tab_label(tab), 0, 50, dl_rgb(0xffffff), NULL); ++count; }
    /* WP-J2 texts */
    for (int e = 1; e < UI_LAUNCH_E_COUNT; ++e) {
        if (!ui_launch_error_text(e)[0]) return 1;
        missing += dl_text(dl, atlas, UI_FONT_SMALL, ui_launch_error_text(e), 0, 50, dl_rgb(0xffffff), NULL); ++count;
    }
    for (int o = 1; o < UI_OUTCOME_COUNT; ++o) {
        if (!ui_launch_outcome_text(o)[0]) return 1;
        missing += dl_text(dl, atlas, UI_FONT_BODY, ui_launch_outcome_text(o), 0, 50, dl_rgb(0xffffff), NULL); ++count;
    }
    if (ui_launch_error_text(0)[0] || ui_launch_error_text(UI_LAUNCH_E_COUNT)[0] || ui_launch_outcome_text(-1)[0]) return 1;
    for (int st = 1; st < UI_LAUNCH_STAGE_COUNT; ++st) {
        if (!ui_launch_stage_text(st)[0]) return 1;
        missing += dl_text(dl, atlas, UI_FONT_SMALL, ui_launch_stage_text(st), 0, 50, dl_rgb(0xffffff), NULL); ++count;
    }
    if (ui_launch_stage_text(0)[0] || ui_launch_stage_text(UI_LAUNCH_STAGE_COUNT)[0]) return 1;
    profile_model(1);
    for (unsigned mode = 0; mode < 5; ++mode)   /* + PlayStation (runtime .19); a fresh list per mode (frame arena) */
        for (unsigned row = 0; row < APP_PROFILE_ALL_ROWS; ++row) {   /* + the runtime .5 and .19 rows (logical numbers after the bindings) */
            if (!row && mode) dl = ui_render_begin(render);
            char value[64];
            model.profile.mode = (uint8_t)mode; model.profile.light_bar = (uint8_t)(mode * 2 + 1); model.profile.switch_preset = (uint8_t)(mode % 3); model.profile.preset = (uint8_t)mode; model.profile.mouse_stick = (uint8_t)(mode % 3);
            model.profile.ddraw = (uint8_t)(mode & 1); model.profile.detected = (uint8_t)(mode >= 2); model.profile.detected_graphics = (uint8_t)(mode + 1);
            const char *label = app_shell_profile_row(&model, row, value, sizeof(value));
            if (!label[0] || !value[0]) { fprintf(stderr, "profile row %u empty\n", row); return 1; }
            missing += dl_text(dl, atlas, UI_FONT_BODY, label, 0, 50, dl_rgb(0xffffff), NULL);
            missing += dl_text(dl, atlas, UI_FONT_BODY, value, 0, 50, dl_rgb(0xffffff), NULL); count += 2;
        }
    if (app_shell_profile_row(&model, APP_PROFILE_ALL_ROWS, NULL, 0)[0]) return 1;
    dl = ui_render_begin(render);
    for (unsigned g = 0; g < 5; ++g)
        for (unsigned d = 0; d < 2; ++d) {   /* every graphics value / detected API text */
            char value[64];
            model.profile.graphics = (uint8_t)g; model.profile.detected = 1; model.profile.detected_graphics = (uint8_t)(g + d) % 5u;
            (void)app_shell_game_profile_row(&model, APP_GP_GRAPHICS, value, sizeof(value));
            if (!value[0]) return 1;
            missing += dl_text(dl, atlas, UI_FONT_BODY, value, 0, 50, dl_rgb(0xffffff), NULL); ++count;
        }
    model.profile.graphics = 0; model.profile.detected = 0;
    /* "Profil gry": hub and runtime rows in their states, automatic control modes, the text keyboard pages,
     * the runtime rules' messages. */
    files_model(1);
    dl = ui_render_begin(render);   /* a fresh list: the texts below would overflow one frame's arena */
    for (unsigned state = 0; state < 4; ++state) {
        if (state) dl = ui_render_begin(render);   /* runtime .19 rows: one fresh list per state (frame arena) */
        UiProfileEdit *p = &model.profile;
        p->exe_auto = p->args_auto = p->dir_auto = (uint8_t)(state & 1); p->input_auto = (uint8_t)(state >= 2); p->auto_mode = (uint8_t)state;
        p->arch = state == 3 ? 64 : 32; p->show_fps = (uint8_t)(state & 1); p->scaling = (uint8_t)(state % 3); p->view = (uint8_t)(state & 1);
        p->cpu = (uint8_t)(state % 3); p->desktop_width = state ? 2560 : 0; p->desktop_height = state ? 1440 : 0;
        p->env_count = (uint8_t)state; for (unsigned i = 0; i < state; ++i) snprintf(p->env[i], sizeof(p->env[i]), "PW_X%u=1", i);
        if (state == 1) p->arguments[0] = 0;
        char value[UI_ARGS_BYTES + 32];
        for (unsigned row = 0; row < APP_GP_ROWS; ++row) {
            const char *label = app_shell_game_profile_row(&model, row, value, sizeof(value));
            if (!label[0] || !value[0]) { fprintf(stderr, "hub row %u empty\n", row); return 1; }
            missing += dl_text(dl, atlas, UI_FONT_BODY, label, 0, 50, dl_rgb(0xffffff), NULL);
            missing += dl_text(dl, atlas, UI_FONT_BODY, value, 0, 50, dl_rgb(0xffffff), NULL); count += 2;
        }
        p->audio = (uint8_t)(state % 3); p->refresh = (uint8_t)(state & 1); p->overlay = (uint8_t)(state % 3); p->guard = (uint8_t)(state & 1);
        p->no_frame = (uint8_t)state; p->players = (uint8_t)(state + 1);
        for (unsigned row = 0; row < APP_RT_ALL_ROWS; ++row) {   /* + the runtime .19 rows */
            const char *label = app_shell_runtime_row(&model, row, value, sizeof(value));
            if (!label[0] || !value[0]) { fprintf(stderr, "runtime row %u empty\n", row); return 1; }
            missing += dl_text(dl, atlas, UI_FONT_BODY, label, 0, 50, dl_rgb(0xffffff), NULL);
            missing += dl_text(dl, atlas, UI_FONT_BODY, value, 0, 50, dl_rgb(0xffffff), NULL); count += 2;
        }
        (void)app_shell_profile_row(&model, APP_PROFILE_MODE, value, sizeof(value));
        missing += dl_text(dl, atlas, UI_FONT_BODY, value, 0, 50, dl_rgb(0xffffff), NULL); ++count;
    }
    if (app_shell_game_profile_row(&model, APP_GP_ROWS, NULL, 0)[0] || app_shell_runtime_row(&model, APP_RT_ALL_ROWS, NULL, 0)[0]) return 1;
    dl = ui_render_begin(render);
    for (unsigned page = 0; page < TEXT_PAGES; ++page)
        for (unsigned key = 0; key < SEARCH_KEY_COUNT; ++key) {
            const char *label = text_key_label(page, key);
            if (!label[0]) { fprintf(stderr, "key %u/%u empty\n", page, key); return 1; }
            missing += dl_text(dl, atlas, UI_FONT_BODY, label, 0, 50, dl_rgb(0xffffff), NULL); ++count;
        }
    for (int code = 1; code <= 8; ++code) {
        if (!prospero_env_text(code)[0]) return 1;
        missing += dl_text(dl, atlas, UI_FONT_SMALL, prospero_env_text(code), 0, 50, dl_rgb(0xffffff), NULL); ++count;
    }
    for (int code = 1; code <= 3; ++code) {
        if (!prospero_arguments_text(code)[0]) return 1;
        missing += dl_text(dl, atlas, UI_FONT_SMALL, prospero_arguments_text(code), 0, 50, dl_rgb(0xffffff), NULL); ++count;
    }
    for (int notice = 1; notice < UI_NOTICE_COUNT; ++notice) {
        if (!ui_notice_text(notice)[0]) return 1;
        missing += dl_text(dl, atlas, UI_FONT_SMALL, ui_notice_text(notice), 0, 50, dl_rgb(0xffffff), NULL); ++count;
    }
    memset(&model.profile, 0, sizeof(model.profile)); memset(&model.profile_files, 0, sizeof(model.profile_files));
    for (unsigned k = 0; k < NAV_KEY_MAX; ++k) { missing += dl_text(dl, atlas, UI_FONT_BODY, app_shell_key_label(k), 0, 50, dl_rgb(0xffffff), NULL); ++count; }
    for (unsigned t = 0; t < 5; ++t) { missing += dl_text(dl, atlas, UI_FONT_BODY, ui_start_tile_label(t), 0, 50, dl_rgb(0xffffff), NULL); ++count; }
    if (ui_start_tile_step(0, 1) != 2 || ui_start_tile_step(2, 1) != 4 || ui_start_tile_step(4, 1) != 0 || ui_start_tile_step(0, -1) != 4 ||
        ui_start_tile_step(1, 1) != 2 || ui_start_tile_step(3, -1) != 4) return 1;
    for (int i = 0; i < NAV_VIEW_COUNT; ++i) { missing += dl_text(dl, atlas, UI_FONT_SMALL, nav_title((unsigned)i), 0, 50, dl_rgb(0xffffff), NULL); ++count; }
    if (app_shell_tab_label(UI_TAB_COUNT)[0] || app_shell_tab_label(-1)[0]) return 1;
#ifdef UI_SCREENS_LANGUAGE_TEXTS
    /* wave 4: game language labels of the settings row (bridge model.language_label; build with steamworks_layer.c) */
    for (unsigned i = 1; i < STEAMWORKS_LANGUAGE_CHOICES; ++i) {
        const char *label = steamworks_language_label(steamworks_language_choice(i));
        if (!label[0]) return 1;
        missing += dl_text(dl, atlas, UI_FONT_SMALL, label, 0, 50, dl_rgb(0xffffff), NULL); ++count;
    }
#endif
    char text[48];
    uint64_t sizes[] = {0, 1023, 1024, 1536, 10ull << 20, 23ull << 30, 999ull << 30, 5ull << 40, UINT64_MAX};
    const char *expect[] = {"0 B", "1023 B", "1,0 KB", "1,5 KB", "10,0 MB", "23,0 GB", "999 GB", "5,0 TB", "16777215 TB"};
    for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        ui_format_bytes(sizes[i], text);
        if (strcmp(text, expect[i])) { fprintf(stderr, "bytes %llu -> %s\n", (unsigned long long)sizes[i], text); return 1; }
    }
    ui_format_duration(59, text); if (strcmp(text, "59 s")) return 1;
    ui_format_duration(3725, text); if (strcmp(text, "1 h 02 min")) return 1;
    ui_format_duration(UINT32_MAX, text); if (strcmp(text, "nieznany")) return 1;
    ui_format_rate(0, text); if (strcmp(text, "—")) return 1;
    char count_text[48];
    ui_format_plural(I18N_START_SUB_GAMES, 1, count_text); if (strcmp(count_text, "1 gra")) return 1;
    ui_format_plural(I18N_START_SUB_GAMES, 22, count_text); if (strcmp(count_text, "22 gry")) return 1;
    ui_format_plural(I18N_START_SUB_GAMES, 12, count_text); if (strcmp(count_text, "12 gier")) return 1;
    ui_format_plural(I18N_START_SUB_GAMES, 20000, count_text); if (strcmp(count_text, "20 000 gier")) return 1;
    (void)i18n_set_language("en");   /* the same in English: "1 game", "20,000 games" */
    ui_format_plural(I18N_START_SUB_GAMES, 1, count_text); if (strcmp(count_text, "1 game")) return 1;
    ui_format_plural(I18N_START_SUB_GAMES, 20000, count_text); if (strcmp(count_text, "20,000 games")) return 1;
    ui_format_bytes(2516582, text); if (strcmp(text, "2.4 MB")) return 1;
    (void)i18n_set_language("pl");
    printf("{\"texts\":%d,\"missing\":%d}\n", count, missing);
    return missing != 0;
}

/* wave 4 review fixes: hints and confirmation texts that must match what the buttons do */
static int hints(void)
{
    DrawList *dl = ui_render_begin(render);
    const FontAtlas *atlas = ui_render_atlas(render);
    int missing = 0;
    UiDownload d; memset(&d, 0, sizeof(d));
    d.state = UI_INSTALL_PAUSED; if (strcmp(ui_download_square_hint(&d), "Wznów")) return 1;
    d.state = UI_INSTALL_UNKNOWN; d.error = 4; if (strcmp(ui_download_square_hint(&d), "Ponów")) return 2;   /* failed: square retries */
    d.state = UI_INSTALL_DOWNLOADING; if (strcmp(ui_download_square_hint(&d), "Wstrzymaj")) return 3;
    /* local phases of a running download: short top-bar names */
    for (int l = 1; l < UI_LOCAL_COUNT; ++l) {
        if (!ui_download_local_text(l)[0]) return 6;
        missing += dl_text(dl, atlas, UI_FONT_SMALL, ui_download_local_text(l), 0, 50, dl_rgb(0xffffff), NULL);
    }
    if (ui_download_local_text(0)[0] || ui_download_local_text(UI_LOCAL_COUNT)[0]) return 7;
    missing += dl_text(dl, atlas, UI_FONT_SMALL, "Instalacja · Wstrzymywanie… Anulowanie… Weryfikacja Zatwierdzanie", 0, 50, dl_rgb(0xffffff), NULL);
    const char *t, *b, *k;
    static const char *const titles[6] = {"Anulować pobieranie?", "Anulować pobieranie?", "Anulować aktualizację?", "Anulować sprawdzanie plików?",
                                          "Anulować odinstalowanie?", "Anulować przenoszenie?"};
    for (int op = 0; op < 6; ++op) {
        ui_cancel_texts(op, &t, &b, &k);
        if (strcmp(t, titles[op])) { fprintf(stderr, "op %d: %s\n", op, t); return 4; }
        if ((op == 4 || op == 5) && (strstr(b, "Pobrane") || strstr(k, "pobieranie"))) return 5;   /* nothing is downloaded there */
        missing += dl_text(dl, atlas, UI_FONT_POLISH, t, 0, 50, dl_rgb(0xffffff), NULL) + dl_text(dl, atlas, UI_FONT_SMALL, b, 0, 50, dl_rgb(0xffffff), NULL) +
                   dl_text(dl, atlas, UI_FONT_BODY, k, 0, 50, dl_rgb(0xffffff), NULL);
    }
    UiProfileEdit p; memset(&p, 0, sizeof(p)); p.state = UI_PROFILE_READY;
    if (strcmp(ui_profile_cross_hint(&p, APP_PROFILE_MODE), "Zmień") || strcmp(ui_profile_cross_hint(&p, APP_PROFILE_MOUSE), "Zmień")) return 6;
    if (ui_profile_cross_hint(&p, APP_PROFILE_SPEED)[0] || ui_profile_cross_hint(&p, APP_PROFILE_DEADZONE)[0]) return 7;   /* cross does nothing there */
    if (strcmp(ui_profile_cross_hint(&p, APP_PROFILE_FIXED), "Wybierz klawisz")) return 8;
    p.state = UI_PROFILE_FAILED; if (strcmp(ui_profile_cross_hint(&p, 0), "Przywróć domyślne")) return 9;
    p.state = UI_PROFILE_LOADING; if (ui_profile_cross_hint(&p, 0)[0]) return 10;
    missing += dl_text(dl, atlas, UI_FONT_SMALL, "Ponów Przywróć domyślne", 0, 50, dl_rgb(0xffffff), NULL);
    /* "Klawisze przełączania": in a pad mode "Z profilu" has no keys for the Xbox-pad preset or own keys the mode drops (note 1);
     * keyboard / mixed modes always use the profile's keys - the runtime lays them over switch_preset (note 2, any choice). */
    UiModel *nm = calloc(1, sizeof(*nm)); if (!nm) return 11;
    static const struct { uint8_t mode, preset, sp, note; } sw[] = {
        {GAME_INPUT_KEYBOARD_MOUSE, GAME_PRESET_CUSTOM, GAME_SWITCH_PRESET_PROFILE, 2}, {GAME_INPUT_MIXED, GAME_PRESET_CUSTOM, GAME_SWITCH_PRESET_PROFILE, 2},
        {GAME_INPUT_XINPUT, GAME_PRESET_CUSTOM, GAME_SWITCH_PRESET_PROFILE, 1}, {GAME_INPUT_XINPUT, GAME_PRESET_XINPUT, GAME_SWITCH_PRESET_PROFILE, 1},
        {GAME_INPUT_KEYBOARD_MOUSE, GAME_PRESET_XINPUT, GAME_SWITCH_PRESET_PROFILE, 2}, {GAME_INPUT_MIXED, GAME_PRESET_ARROWS, GAME_SWITCH_PRESET_PROFILE, 2},
        {GAME_INPUT_KEYBOARD_MOUSE, GAME_PRESET_ARROWS, GAME_SWITCH_PRESET_WASD, 2}, {GAME_INPUT_MIXED, GAME_PRESET_WASD_MOUSE, GAME_SWITCH_PRESET_ARROWS, 2},
        {GAME_INPUT_XINPUT, GAME_PRESET_XINPUT, GAME_SWITCH_PRESET_ARROWS, 0}, {GAME_INPUT_XINPUT, GAME_PRESET_ARROWS, GAME_SWITCH_PRESET_PROFILE, 0}};
    for (unsigned i = 0; i < sizeof(sw) / sizeof(sw[0]); ++i) {
        nm->profile.mode = sw[i].mode; nm->profile.preset = sw[i].preset; nm->profile.switch_preset = sw[i].sp;
        const char *text = ui_profile_runtime_note(nm, APP_PROFILE_SWITCH_PRESET);
        int note = strstr(text, "Profil nie ma presetu") ? 1 : strstr(text, "klawiszy tego profilu") ? 2 : 0;
        if (note != sw[i].note) { fprintf(stderr, "switch note case %u: %d\n", i, note); free(nm); return 12; }
        missing += dl_text(dl, atlas, UI_FONT_SMALL, text, 0, 50, dl_rgb(0xffffff), NULL);
    }
    nm->runtime_caps = UI_RUNTIME_CAP_OVERLAY | UI_RUNTIME_CAP_HUD;
    nm->runtime_pad_switch = nm->profile.pad_switch = 1;
    for (unsigned mode = 0; mode <= GAME_INPUT_PLAYSTATION; ++mode) {
        nm->profile.mode = mode;
        int pad = mode == GAME_INPUT_XINPUT || mode == GAME_INPUT_DUALSENSE || mode == GAME_INPUT_PLAYSTATION;
        if (!!strstr(ui_profile_runtime_note(nm, APP_PROFILE_SWITCH_PRESET), "Options + Create") != pad) { free(nm); return 13; }
    }
    nm->profile.overlay = GAME_OVERLAY_OFF;
    if (strstr(ui_profile_runtime_note(nm, APP_PROFILE_SWITCH_PRESET), "Options + Create")) { free(nm); return 14; }
    free(nm);
    printf("{\"hints\":true,\"missing\":%d}\n", missing);
    return missing != 0;
}

/* B2: the top-bar badge of each platform (state mapping, hiding a platform never used, texts with every glyph). */
static int badges(void)
{
    DrawList *dl = ui_render_begin(render);
    const FontAtlas *atlas = ui_render_atlas(render);
    int missing = 0, checks = 0;
#define BADGES(steam, epic) do { ++checks; int s_ = ui_scr_account_badge(&model, PROVIDER_STEAM), e_ = ui_scr_account_badge(&model, PROVIDER_EPIC); \
        if (s_ != (steam) || e_ != (epic)) { fprintf(stderr, "badges line %d: steam %d epic %d\n", __LINE__, s_, e_); return 1; } } while (0)
    base_model();   /* Steam online, a build without the Epic account */
    BADGES(UI_BADGE_ONLINE, UI_BADGE_HIDDEN);
    model.epic.feature = UI_FEATURE_READY; model.providers = 1u << PROVIDER_STEAM;   /* Epic never used here */
    BADGES(UI_BADGE_ONLINE, UI_BADGE_HIDDEN);
    model.providers = 0;   /* library not known yet: the same */
    BADGES(UI_BADGE_ONLINE, UI_BADGE_HIDDEN);
    model.providers |= 1u << PROVIDER_EPIC;   /* Epic games kept from an earlier sign-in */
    BADGES(UI_BADGE_ONLINE, UI_BADGE_SIGNED_OUT);
    model.account = UI_ACCOUNT_SIGNED_OUT; model.epic.state = UI_EPIC_SIGNED_IN; model.providers = 1u << PROVIDER_EPIC;   /* Epic only */
    BADGES(UI_BADGE_HIDDEN, UI_BADGE_ONLINE);
    model.epic.state = UI_EPIC_SIGNED_OUT;   /* both signed out: Epic's games keep it, Steam stays hidden */
    BADGES(UI_BADGE_HIDDEN, UI_BADGE_SIGNED_OUT);
    model.providers = 0;   /* fresh console: nobody signed in, nothing in the library - both shown */
    BADGES(UI_BADGE_SIGNED_OUT, UI_BADGE_SIGNED_OUT);
    model.epic.feature = UI_FEATURE_MISSING;
    BADGES(UI_BADGE_SIGNED_OUT, UI_BADGE_HIDDEN);
    /* Steam: every UI_ACCOUNT_* (Epic signed in next to it) */
    model.epic.feature = UI_FEATURE_READY; model.epic.state = UI_EPIC_SIGNED_IN; model.providers = 3u;
    static const int steam_map[][2] = {{UI_ACCOUNT_SIGNED_OUT, UI_BADGE_SIGNED_OUT}, {UI_ACCOUNT_CONNECTING, UI_BADGE_CONNECTING},
        {UI_ACCOUNT_READY, UI_BADGE_ONLINE}, {UI_ACCOUNT_RECONNECTING, UI_BADGE_OFFLINE}, {UI_ACCOUNT_ERROR, UI_BADGE_ERROR},
        {UI_ACCOUNT_LOGOUT_PENDING, UI_BADGE_LOGOUT}, {-1, UI_BADGE_SIGNED_OUT}, {99, UI_BADGE_SIGNED_OUT}};
    for (unsigned i = 0; i < sizeof(steam_map) / sizeof(steam_map[0]); ++i) { model.account = steam_map[i][0]; BADGES(steam_map[i][1], UI_BADGE_ONLINE); }
    /* Epic: every UI_EPIC_* state, then the restore and logout phases */
    model.account = UI_ACCOUNT_READY;
    static const int epic_map[][2] = {{UI_EPIC_SIGNED_OUT, UI_BADGE_SIGNED_OUT}, {UI_EPIC_WAITING, UI_BADGE_CONNECTING},
        {UI_EPIC_CONNECTING, UI_BADGE_CONNECTING}, {UI_EPIC_SIGNED_IN, UI_BADGE_ONLINE}, {UI_EPIC_DENIED, UI_BADGE_SIGNED_OUT},
        {UI_EPIC_CANCELLED, UI_BADGE_SIGNED_OUT}, {UI_EPIC_EXPIRED, UI_BADGE_SIGNED_OUT}, {UI_EPIC_RECONNECTING, UI_BADGE_OFFLINE},
        {UI_EPIC_INVALID, UI_BADGE_ERROR}, {UI_EPIC_FAILED, UI_BADGE_ERROR}, {200, UI_BADGE_SIGNED_OUT}};
    for (unsigned i = 0; i < sizeof(epic_map) / sizeof(epic_map[0]); ++i) { model.epic.state = (uint8_t)epic_map[i][0]; BADGES(UI_BADGE_ONLINE, epic_map[i][1]); }
    model.epic.state = UI_EPIC_SIGNED_OUT; model.epic.phase = UI_EPIC_PHASE_RESTORE; BADGES(UI_BADGE_ONLINE, UI_BADGE_CONNECTING);
    model.epic.state = UI_EPIC_RECONNECTING; BADGES(UI_BADGE_ONLINE, UI_BADGE_OFFLINE);   /* restore without a connection: offline */
    model.epic.state = UI_EPIC_SIGNED_IN; model.epic.phase = UI_EPIC_PHASE_SYNC; BADGES(UI_BADGE_ONLINE, UI_BADGE_ONLINE);
    model.epic.phase = UI_EPIC_PHASE_LOGOUT; BADGES(UI_BADGE_ONLINE, UI_BADGE_LOGOUT);
    /* arguments outside the two badges */
    ++checks; if (ui_scr_account_badge(&model, PROVIDER_GOG) != UI_BADGE_HIDDEN || ui_scr_account_badge(&model, PROVIDER_LOCAL) != UI_BADGE_HIDDEN ||
                  ui_scr_account_badge(NULL, PROVIDER_STEAM) != UI_BADGE_HIDDEN) return 2;
#undef BADGES
    /* short texts, all different, every glyph in the small font */
    for (int b = 0; b < UI_BADGE_COUNT; ++b) {
        const char *t = ui_scr_badge_text(b);
        if (!t[0] || strlen(t) > 20) return 3;
        for (int k = 0; k < b; ++k) if (!strcmp(t, ui_scr_badge_text(k))) return 4;
        missing += dl_text(dl, atlas, UI_FONT_SMALL, t, 0, 50, dl_rgb(0xffffff), NULL);
    }
    if (ui_scr_badge_text(UI_BADGE_HIDDEN)[0] || ui_scr_badge_text(UI_BADGE_COUNT)[0]) return 5;
    if (strcmp(ui_scr_badge_text(UI_BADGE_ONLINE), "Online") || strcmp(ui_scr_badge_text(UI_BADGE_OFFLINE), "Offline") ||
        strcmp(ui_scr_badge_text(UI_BADGE_SIGNED_OUT), "Wylogowano") || strcmp(ui_scr_badge_text(UI_BADGE_ERROR), "Błąd")) return 6;
    printf("{\"badges\":%d,\"missing\":%d}\n", checks, missing);
    return missing != 0;
}

/* Item 60: view transitions (UiFrameInput.transitions) - off: a view change snaps (nothing animates, the CPU build as
 * before); on: the first frame of the new view starts it, opacity/offset follow the injected clock, it animates until
 * UI_TRANSITION_*_MS and then draws exactly the snapped picture; closing an overlay back to its parent snaps; the same
 * clock gives the same pixels (deterministic); the draw list stays balanced (no stack errors). */
static uint64_t pixels_hash(void)
{
    uint64_t h = 1469598103934665603ull;
    for (uint32_t i = 0; i < W * H; ++i) { h ^= pixels[i]; h *= 1099511628211ull; }
    return h;
}
static int transition_case(unsigned target, unsigned overlay, uint64_t *snapped, uint64_t *mid, int *animating_mid, int *animating_end,
                           unsigned *frames_animating)
{
    setup(60);
    nav_open(&nav, NAV_LICENSES); nav_grid(&nav, 60, 6); nav_focus(&nav, 8);
    shell.game_appid = 1008;
    uint64_t clock = 1000;
    ui_render_invalidate(render); (void)frame(clock); (void)frame(clock += 400);   /* library drawn, settled */
    if (overlay) { shell.menu_kind = APP_MENU_LIBRARY; nav_open(&nav, NAV_CONTEXT); }
    else { shell.game_appid = 1004; nav_open(&nav, target); }
    unsigned length = overlay ? UI_TRANSITION_OVERLAY_MS : UI_TRANSITION_SCREEN_MS;
    Frame f = frame(clock += 1000);
    *frames_animating = 0;
    for (unsigned t = 0; t <= length + 32u; t += 16u) {   /* 60 Hz frames through the transition */
        ui_render_invalidate(render);
        f = frame(clock + t);
        if (check(&f, "transition") || f.stack) return 1;
        if (view.transition && transitions) ++*frames_animating;
        if (t == 64u) { *mid = pixels_hash(); *animating_mid = view.transition; }
    }
    *animating_end = view.transition;
    ui_render_invalidate(render); f = frame(clock + 5000);   /* long after: the settled view */
    *snapped = pixels_hash();
    return f.stack != 0;
}
static int transitions_check(void)
{
    int ok = 1;
    for (unsigned overlay = 0; overlay < 2; ++overlay) {
        uint64_t snapped_off, mid_off, snapped_on, mid_on, mid_again, snapped_again;
        int anim_mid_off, anim_end_off, anim_mid_on, anim_end_on, a, b;
        unsigned frames_off, frames_on, frames_again;
        transitions = 0;
        if (transition_case(NAV_GAME, overlay, &snapped_off, &mid_off, &anim_mid_off, &anim_end_off, &frames_off)) return 1;
        transitions = 1;
        if (transition_case(NAV_GAME, overlay, &snapped_on, &mid_on, &anim_mid_on, &anim_end_on, &frames_on)) return 1;
        if (transition_case(NAV_GAME, overlay, &snapped_again, &mid_again, &a, &b, &frames_again)) return 1;
        transitions = 0;
        unsigned length = overlay ? UI_TRANSITION_OVERLAY_MS : UI_TRANSITION_SCREEN_MS;
        (void)anim_mid_off; (void)anim_end_off;
        int kind = overlay ? UI_TRANSITION_OVERLAY : UI_TRANSITION_SCREEN;
        int case_ok = frames_off == 0 &&                                          /* off: snaps (the CPU build) */
                      anim_mid_on == kind && mid_on != mid_off &&                 /* on: the middle differs from the snap */
                      anim_end_on == UI_TRANSITION_NONE && snapped_on == snapped_off &&   /* ends in the same picture */
                      frames_on >= length / 16u - 1u && frames_on <= length / 16u + 1u &&
                      mid_again == mid_on && snapped_again == snapped_on && frames_again == frames_on;   /* deterministic */
        printf("{\"overlay\":%u,\"frames_animating\":%u,\"ok\":%d}\n", overlay, frames_on, case_ok);
        ok &= case_ok;
    }
    /* closing the menu back to the library snaps; a second open animates again */
    setup(60);
    transitions = 1;
    nav_open(&nav, NAV_LICENSES); nav_grid(&nav, 60, 6); nav_focus(&nav, 8); shell.game_appid = 1008;
    uint64_t clock = 1000;
    (void)frame(clock);
    shell.menu_kind = APP_MENU_LIBRARY; nav_open(&nav, NAV_CONTEXT);
    (void)frame(clock += 1000);
    int open = view.transition;
    (void)frame(clock += 400);
    int open_end = view.transition;
    nav_back(&nav);
    (void)frame(clock += 1000);
    int closed = view.transition, closed_view = (int)nav.view;
    nav_open(&nav, NAV_CONTEXT);
    (void)frame(clock += 1000);
    int again = view.transition;
    transitions = 0;
    int close_ok = open == UI_TRANSITION_OVERLAY && open_end == UI_TRANSITION_NONE && closed_view == NAV_LICENSES &&
                   closed == UI_TRANSITION_NONE && again == UI_TRANSITION_OVERLAY;
    printf("{\"close_snaps\":%d}\n", close_ok);
    ok &= close_ok;
    printf("{\"ok\":%d}\n", ok);
    return !ok;
}

/* docs/I18N.md: every view in lang (xx-long needs -DI18N_PSEUDO) with the texts drawn per view; stdout: the views line,
 * then {"lang","capture":[{"name","literals":[outside the catalogue],"catalog":[...]}],"truncated"}. */
static int capture(const char *lang)
{
    if (i18n_set_language(lang)) { fprintf(stderr, "unknown language %s\n", lang); return 2; }
    snprintf(capture_lang, sizeof(capture_lang), "%s", lang);
    capture_out = open_memstream(&capture_json, &capture_json_size);
    if (!capture_out) return 2;
    dl_text_capture(capture_text, NULL);
    int rc = views(NULL);
    dl_text_capture(NULL, NULL);
    fclose(capture_out); capture_out = NULL;
    printf("{\"lang\":\"%s\",\"truncated\":%u,\"capture\":[%s]}\n", lang, capture_truncated, capture_json ? capture_json : "");
    free(capture_json); capture_json = NULL;
    capture_lang[0] = 0; (void)i18n_set_language("pl");
    return rc;
}
/* The same view started in a language and switched to it at run time gives the same pixels (pl -> en -> pl); the
 * row's intent changes the preference the way ui_bridge does; i18n_generation grows with each change. */
static uint64_t settings_language_view(uint64_t clock)
{
    if (nav.view != NAV_SETTINGS_GROUP) open_group(APP_GROUP_GENERAL);   /* 1.4.3: Ogólne */
    Navigation before = nav; (void)app_shell_update_ui(&shell, &nav, &before, &net, &model);
    nav_list(&nav, shell.item_count); nav_focus(&nav, language_row());
    before = nav; (void)app_shell_update_ui(&shell, &nav, &before, &net, &model);
    ui_render_invalidate(render);
    Frame f = frame(clock); f = frame(clock + 400);
    if (check(&f, "i18n-switch")) exit(6);
    return pixels_hash();
}
/* The frame right after a language change, without invalidating the renderer (its damage must cover every changed text);
 * counts the texts drawn with Polish letters (the bilingual "App language / Język aplikacji" label aside). */
static unsigned switch_texts, switch_polish;
static void switch_capture(void *context, const char *text, int cut)
{
    (void)context; (void)cut;
    if (!text[0]) return;
    ++switch_texts;
    if (!capture_in_catalog(text) && !strstr(text, "Język aplikacji")) ++switch_polish;
}
static uint64_t next_frame(uint64_t *clock, unsigned *polish)
{
    Navigation before = nav; (void)app_shell_update_ui(&shell, &nav, &before, &net, &model);
    switch_texts = switch_polish = 0; dl_text_capture(switch_capture, NULL);
    Frame f = frame(*clock += 400);
    dl_text_capture(NULL, NULL);
    if (check(&f, "i18n-switch") || switch_texts < 10) exit(6);
    *polish = switch_polish;
    return pixels_hash();
}
static int i18n_switch(void)
{
    uint64_t clock = 1000;
    setup(60);
    uint64_t pl = settings_language_view(clock);
    unsigned g0 = i18n_generation();
    /* right on "Język aplikacji": auto -> pl (same texts: no change), right again: en */
    AppActions a = press(NAV_RIGHT, &clock);
    if (a.intent_count != 1 || a.intents[0].kind != UI_INTENT_PREF_APP_LANGUAGE || a.intents[0].value != 1) return 10;
    if (i18n_set_preference(i18n_choice(a.intents[0].value)) || strcmp(i18n_preference(), "pl")) return 11;
    a = press(NAV_RIGHT, &clock);
    if (a.intent_count != 1 || a.intents[0].value != 2 || i18n_set_preference(i18n_choice(a.intents[0].value))) return 12;
    if (strcmp(i18n_language(), "en") || i18n_generation() == g0) return 13;
    unsigned polish_en = 0, polish_pl = 0;
    uint64_t en_next = next_frame(&clock, &polish_en);          /* the next frame is wholly English */
    uint64_t en_live = settings_language_view(clock += 1000);
    (void)i18n_set_preference("auto");
    uint64_t pl_next = next_frame(&clock, &polish_pl);          /* and back: the next frame is the Polish one again */
    uint64_t pl_again = settings_language_view(clock += 1000);
    setup(60); (void)i18n_set_preference("en");
    uint64_t en_start = settings_language_view(clock += 1000);
    setup(60); (void)i18n_set_preference("pl");
    uint64_t pl_pref = settings_language_view(clock += 1000);
    (void)i18n_set_language("pl");
    int ok = pl == pl_again && en_live == en_start && en_live != pl && pl_pref != pl;   /* "Polski" vs "Systemowy (Polski)" */
    int next = en_next == en_start && pl_next == pl && !polish_en && polish_pl > 0;
    printf("{\"switch\":%d,\"next_frame\":%d,\"polish_en\":%u,\"polish_pl\":%u,\"generation\":%u}\n", ok, next, polish_en, polish_pl,
           i18n_generation());
    return !(ok && next);
}

static unsigned updates_unknown_seen, updates_actions_seen, cdn_speed_seen;
static void capture_updates(void *context,const char *label,int cut)
{
    (void)context;(void)cut;
    if(!strcmp(label,i18n_text(I18N_UPDATES_UNKNOWN)))++updates_unknown_seen;
    if(!strcmp(label,i18n_text(I18N_UPDATES_SELECTED)))++updates_actions_seen;
    if(strstr(label,"MB/s"))++cdn_speed_seen;
}
static int updates_screens(void)
{
    setup(3);model.updates_feature=UI_FEATURE_READY;model.updates.ready=7;model.updates.count=3;
    for(unsigned p=0;p<3;++p){
        model.updates.games[p]=(GameUpdate){.appid=GAME_ID(p,p+1),.selected=p==0,.download_known=p!=2,
                                          .disk_known=p==0,.download=1039,.disk_delta=-128};
        snprintf(model.update_names[UI_UPDATES_ACTIONS+p],UI_NAME_BYTES,"Game %u",p+1);
    }
    nav_open(&nav,NAV_UPDATES);nav_list(&nav,UI_UPDATES_ACTIONS+model.updates.count);nav_focus(&nav,UI_UPDATES_ACTIONS);
    dl_text_capture(capture_updates,NULL);Frame a=frame(6000);dl_text_capture(NULL,NULL);
    if(check(&a,"updates")||!updates_unknown_seen||!updates_actions_seen)return 1;
    unsigned p=PROVIDER_EPIC;shell.cdn_provider=p;model.cdn_provider=p+1;model.cdn.connected=1;model.cdn.count=2;
    snprintf(model.cdn.hosts[0].host,SETTINGS_CDN_HOST_BYTES,"fast.example");
    snprintf(model.cdn.hosts[1].host,SETTINGS_CDN_HOST_BYTES,"slow.example");
    model.cdn.hosts[0].bytes_per_second=8910000;
    nav_open(&nav,NAV_CDN);nav_list(&nav,UI_CDN_ACTIONS+model.cdn.count);nav_focus(&nav,3);
    dl_text_capture(capture_updates,NULL);Frame b=frame(7000);dl_text_capture(NULL,NULL);
    if(check(&b,"cdn")||!cdn_speed_seen)return 2;
    printf("{\"updates\":1,\"cdn\":1}\n");return 0;
}
/* Review L6: the offline install target picker shows the installer's {app} size from the scan (not its version) and an
 * unknown size as "size unknown". stdout {"sized":1,"unknown":1,"version_shown":0}. */
static unsigned offline_found_need, offline_found_unknown, offline_found_version;
static char offline_need_text[96];
static void offline_capture(void *context, const char *text, int cut)
{
    (void)context; (void)cut;
    if (!strcmp(text, offline_need_text)) ++offline_found_need;
    if (!strcmp(text, i18n_text(I18N_INSTALL_SIZE_UNKNOWN))) ++offline_found_unknown;
    if (!strcmp(text, "9.8.7")) ++offline_found_version;
}
static int offline_size(void)
{
    uint64_t clock = 1000;
    unsigned need = 0, unknown = 0, version = 0;
    for (int sized = 2; sized >= 0; --sized) {
        setup(60);
        OfflineRow *r = &shell.offline_pick; memset(r, 0, sizeof(*r));
        r->id = OFFLINE_JOB_TAG | 1u; snprintf(r->name, sizeof(r->name), "Game"); snprintf(r->version, sizeof(r->version), "9.8.7");
        r->sized = sized; r->bytes = sized ? 3ull << 30 : 0; r->files = 12;
        char size[32]; ui_format_bytes(r->bytes, size);
        if (sized == 2) {
            char packed[32]; r->packed = 2ull << 30; ui_format_bytes(r->packed, packed);
            I18N_FORMAT(offline_need_text, sizeof(offline_need_text), I18N_OFFLINE_ZIP_SIZES,
                        I18N_ARG_STR("packed", packed), I18N_ARG_STR("unpacked", size));
        } else I18N_FORMAT(offline_need_text, sizeof(offline_need_text), I18N_INSTALL_NEED, I18N_ARG_STR("size", size));
        nav_open(&nav, NAV_INSTALL); nav_list(&nav, 3); nav_focus(&nav, 0);
        Navigation before = nav; (void)app_shell_update_ui(&shell, &nav, &before, &net, &model);
        offline_found_need = offline_found_unknown = offline_found_version = 0;
        ui_render_invalidate(render); dl_text_capture(offline_capture, NULL);
        Frame f = frame(clock += 400);
        dl_text_capture(NULL, NULL);
        if (check(&f, "offline-size")) return 2;
        if (sized == 2 && !offline_found_need) return 2;
        if (sized) need = offline_found_need; else unknown = offline_found_unknown;
        version += offline_found_version;
    }
    printf("{\"sized\":%u,\"unknown\":%u,\"version_shown\":%u}\n", need, unknown, version);
    return !(need && unknown && !version);
}

/* 1.4.3 console: Ustawienia with every feature (offline installers, three accounts signed in, runtime .37 rows, updates,
 * service) showed no label in the left column - "Instalatory offline" came first and the screen took an items[0] test for
 * "a menu of its own over it". Every row is focused in turn; each label (app_shell_item_label) must be drawn.
 * stdout {"rows":N,"first":1 when the offline row leads,"seen":K,"missing":M,"menu_rows":R}. */
static char settings_seen[96][480];
static unsigned settings_seen_count;
static void settings_capture(void *context, const char *text, int cut)
{
    (void)context; (void)cut;
    for (unsigned i = 0; i < settings_seen_count; ++i) if (!strcmp(settings_seen[i], text)) return;
    if (settings_seen_count < 96 && strlen(text) < sizeof(settings_seen[0])) snprintf(settings_seen[settings_seen_count++], sizeof(settings_seen[0]), "%s", text);
}
static int seen_text(const char *text)
{
    for (unsigned i = 0; i < settings_seen_count; ++i) if (!strcmp(settings_seen[i], text)) return 1;
    return 0;
}
static Frame capture_frame(uint64_t *clock)
{
    settings_seen_count = 0; ui_render_invalidate(render); dl_text_capture(settings_capture, NULL);
    Frame f = frame(*clock += 400);
    dl_text_capture(NULL, NULL);
    return f;
}
/* Every row of the current list (settings groups, a group, Konta): its label, and its value when it has one, is drawn. */
static unsigned list_labels(uint64_t *clock, const char *what, unsigned *rows_out, unsigned *values_out)
{
    Navigation before = nav; (void)app_shell_update_ui(&shell, &nav, &before, &net, &model);
    unsigned rows = shell.item_count, missing = 0, values = 0;
    for (unsigned focus = 0; focus < rows; ++focus) {
        nav_list(&nav, rows); nav_focus(&nav, focus);
        before = nav; (void)app_shell_update_ui(&shell, &nav, &before, &net, &model);
        Frame f = capture_frame(clock);
        if (check(&f, what)) return 1000;
        char value[64]; const char *label = app_shell_item_label(&shell, &model, focus, value, sizeof(value));
        if (!label[0] || !seen_text(label)) { ++missing; fprintf(stderr, "%s row %u (item %d) label not drawn\n", what, focus, shell.items[focus].item); }
        if (value[0]) { ++values; if (!seen_text(value)) { ++missing; fprintf(stderr, "%s row %u (item %d) value \"%s\" not drawn\n", what, focus, shell.items[focus].item, value); } }
    }
    *rows_out += rows; *values_out += values;
    return missing;
}
/* Compare the same frame with and without the Family marker. Only its band
 * may change, well away from the top badge, logo, title and file status. */
static int family_pixels(int top,int bottom){
    int changed=0;
    for(int y=0;y<(int)H;++y)if(memcmp(pixels+y*W,reference+y*W,W*sizeof(*pixels))){
        if(y<top||y>=bottom){fprintf(stderr,"unexpected Family pixels at y=%d\n",y);return 0;}
        changed=1;
    }
    return changed;
}
static int attention_labels(const char *dir)
{
    uint64_t clock=1000;
    for (unsigned en=0;en<2;++en) {
        view_lang=en?"en":"pl"; setup(7);
        model.tab=UI_TAB_ATTENTION; model.tab_counts[UI_TAB_ATTENTION]=7; model.providers=15; model.prefs.show_dlc_tab=1;
        nav_open(&nav,NAV_LICENSES); nav_grid(&nav,7,6);
        Frame f=capture_frame(&clock);
        if(check(&f,"attention")||!seen_text(i18n_text(I18N_SHELL_TAB_ATTENTION))||!seen_text(i18n_text(I18N_LIBRARY_ATTENTION_PROFILE)))return 1;
        if(dir)write_ppm(dir,en?"attention-en":"attention-pl");
        setup(7);shell.game_appid=1006;profile_model(1006);
        model.runtime_caps_known=1;model.runtime_caps=UI_RUNTIME_CAP_GAME_LOCALE;
        nav_open(&nav,NAV_GAME);nav_open(&nav,NAV_GAME_PROFILE);nav_list(&nav,app_shell_game_profile_rows(&model));
        nav_focus(&nav,app_shell_game_profile_visible(&model,APP_GP_WINDOWS_LANGUAGE));
        f=capture_frame(&clock);
        if(check(&f,"windows")||!seen_text(i18n_text(I18N_SHELL_GP_WINDOWS_LANGUAGE))||!seen_text(i18n_text(I18N_SHELL_GP_FOLLOW_GAME)))return 2;
        if(dir)write_ppm(dir,en?"windows-en":"windows-pl");
        shell.pick_kind=APP_PICK_WINDOWS_LANGUAGE;nav_open(&nav,NAV_PICK);nav_list(&nav,app_shell_pick_count(&model,shell.pick_kind));
        f=capture_frame(&clock);
        if(check(&f,"windows-list")||!seen_text(i18n_text(I18N_SYS_PICK_CHOSEN))||!seen_text(i18n_text(I18N_MOD_GAME_LANGUAGE_GERMAN)))return 3;
    }
    printf("{\"attention\":true}\n");return 0;
}
static int branch_labels(void)
{
    uint64_t clock=1000;
    for(unsigned en=0;en<2;++en){
        view_lang=en?"en":"pl";setup(60);shell.game_appid=1006;nav_open(&nav,NAV_GAME);
        model.branch_feature=UI_FEATURE_READY;
        SteamBranchView *v=&model.branches;v->appid=1006;v->state=BRANCH_READY;v->list.count=2;v->installed=1;
        strcpy(v->current,"public");strcpy(v->list.rows[0].name,"public");strcpy(v->list.rows[1].name,"legacy");
        strcpy(v->list.rows[1].description,"Previous build");v->list.rows[1].updated=1700000000;
        nav_open(&nav,NAV_CONTEXT);shell.menu_kind=APP_MENU_BRANCH;nav_list(&nav,2);nav_focus(&nav,1);
        Navigation before=nav;(void)app_shell_update_ui(&shell,&nav,&before,&net,&model);
        Frame f=capture_frame(&clock);
        if(check(&f,"branches")||!seen_text("Previous build")||!seen_text("2023-11-14")||!seen_text("public")||!seen_text("legacy"))return 1;
        shell.confirm_appid=1006;shell.confirm_kind=APP_CONFIRM_BRANCH;v->state=BRANCH_CONFIRM;
        v->index=shell.branch_index=1;v->known=1;v->download=1048576;nav_open(&nav,NAV_CONFIRM);
        f=capture_frame(&clock);char size[32],line[160];app_shell_size_text(v->download,size);
        I18N_FORMAT(line,sizeof(line),I18N_BRANCH_SIZE,I18N_ARG_STR("size",size));
        if(check(&f,"confirm-branch")||!seen_text(line)||!seen_text(i18n_text(I18N_BRANCH_APPLY)))return 2;
    }
    printf("{\"branches\":true}\n");return 0;
}
static int family_labels(const char *dir)
{
    uint64_t clock=1000;
    for (unsigned en=0;en<2;++en) {
        view_lang=en?"en":"pl";Frame f;char name[48];
        for(int update=0;update<2;++update){
            family_install=update?UI_INSTALL_UPDATE:UI_INSTALL_INSTALLED;
            unsigned label=update?I18N_STATE_INSTALL_UPDATE:I18N_STATE_INSTALL_INSTALLED;
            setup(60);nav_open(&nav,NAV_LICENSES);nav_grid(&nav,60,6);
            for(int detail=0;detail<2;++detail){
                if(detail){shell.game_appid=1006;nav_open(&nav,NAV_GAME);}
                family_case=0;model.detail.game.appid=0;
                f=capture_frame(&clock);if(check(&f,"personal"))return 1;
                f=capture_frame(&clock);memcpy(reference,pixels,sizeof(pixels));
                family_case=1;model.detail.game.appid=0;f=capture_frame(&clock);
                if(check(&f,"family")||!seen_text(i18n_text(detail?I18N_FAMILY_DETAIL:I18N_FAMILY_BADGE)))return 2;
                if(!detail&&!seen_text(i18n_text(label)))return 3;
                if(dir){snprintf(name,sizeof(name),"%s-%s-%d",view_lang,detail?"details":"grid",update);write_ppm(dir,name);}
                if(!family_pixels(detail?176:455,detail?225:545))return 7;
            }
        }
        family_install=0;
        model.detail.game.appid=0;family_case=2;
        f=capture_frame(&clock);if(check(&f,"revoked")||!seen_text(i18n_text(I18N_FAMILY_REMOVED)))return 4;
        family_case=0;setup(60);steam_synced();nav_open(&nav,NAV_LOGIN);
        net.family_state=NET_FAMILY_CHECKING;model.steam_sync.state=UI_STEAM_SYNC_LOADING;
        f=capture_frame(&clock);if(check(&f,"checking")||!seen_text(i18n_text(I18N_FAMILY_CHECKING)))return 8;
        net.family_state=NET_FAMILY_UNCONFIRMED;model.steam_sync.state=UI_STEAM_SYNC_READY;
        f=capture_frame(&clock);if(check(&f,"unconfirmed")||!seen_text(i18n_text(I18N_FAMILY_UNCONFIRMED)))return 9;
        if(dir){snprintf(name,sizeof(name),"%s-account",view_lang);write_ppm(dir,name);}
        net.auth_state=7;model.account=UI_ACCOUNT_RECONNECTING;
        f=capture_frame(&clock);if(check(&f,"reconnecting")||!seen_text(i18n_text(I18N_FAMILY_UNCONFIRMED)))return 10;
        for(unsigned shared=0;shared<2;++shared){
            setup(60);model.family_games=shared;open_group(APP_GROUP_GENERAL);
            Navigation before=nav;(void)app_shell_update_ui(&shell,&nav,&before,&net,&model);
            unsigned shown=0;for(unsigned i=0;i<shell.item_count;++i)shown+=shell.items[i].item==APP_ITEM_SET_FAMILY;
            if(shown!=shared)return 5;
            if(shared){
                nav_list(&nav,shell.item_count);nav_focus(&nav,item_row(APP_ITEM_SET_FAMILY));
                f=capture_frame(&clock);if(check(&f,"filter")||!seen_text(i18n_text(I18N_FAMILY_SHOW)))return 6;
            }
        }
    }
    printf("{\"family\":true}\n");return 0;
}
static int settings_labels(void)
{
    /* 1.4.3 UX round: the full console state of the first 1.4.3 trial (Steam + Epic + GOG signed in, offline installers,
     * updates and download servers, runtime .37 with every capability, the test channel): the list of groups, every row of
     * every group, Konta with "Serwery pobierania" under each account, every help topic (title, every paragraph shown). */
    uint64_t clock = 1000;
    setup(60);
    full_state(); model.storage_ready = 1;
    nav_open(&nav, NAV_SETTINGS);
    unsigned rows = 0, values = 0, missing = list_labels(&clock, "settings-groups", &rows, &values), group_rows = rows;
    if (group_rows != APP_GROUP_COUNT) { fprintf(stderr, "groups: %u\n", group_rows); return 2; }
    unsigned per_group[APP_GROUP_COUNT] = {0};
    for (unsigned g = 0; g < APP_GROUP_COUNT; ++g) {
        nav_back(&nav); nav_open(&nav, NAV_SETTINGS); nav_focus(&nav, g); shell.settings_group = g; nav_open(&nav, NAV_SETTINGS_GROUP);
        unsigned before_rows = rows;
        missing += list_labels(&clock, "settings-group", &rows, &values);
        per_group[g] = rows - before_rows;
    }
    /* Konta: three accounts, each with its servers */
    setup(60); full_state(); nav_open(&nav, NAV_ACCOUNTS);
    unsigned account_rows = 0, account_values = 0;
    missing += list_labels(&clock, "accounts", &account_rows, &account_values);
    /* Pomoc: the topics, then every topic's page from its first paragraph on, scrolled one paragraph at a time */
    setup(60); full_state(); nav_open(&nav, NAV_DETAIL); nav_list(&nav, APP_HELP_COUNT);
    unsigned help_missing = 0, paragraphs = 0;
    { Frame f = capture_frame(&clock); if (check(&f, "help-topics")) return 2; }
    for (unsigned t = 0; t < APP_HELP_COUNT && t < 8; ++t) if (!seen_text(app_shell_help_title(t))) { ++help_missing; fprintf(stderr, "topic %u title not drawn\n", t); }
    for (unsigned t = 0; t < APP_HELP_COUNT; ++t) {
        setup(60); full_state(); nav_open(&nav, NAV_DETAIL); nav_focus(&nav, t); shell.help_topic = t; nav_open(&nav, NAV_HELP_PAGE);
        const char *p[APP_HELP_PARAGRAPHS]; unsigned n = app_shell_help_paragraphs(t, p);
        for (unsigned first = 0; first < (n ? n : 1u); ++first) {
            nav_list(&nav, n ? n : 1u); nav_focus(&nav, first);
            Frame f = capture_frame(&clock);
            if (check(&f, "help-page")) return 2;
            if (!seen_text(app_shell_help_title(t))) { ++help_missing; fprintf(stderr, "topic %u page title not drawn\n", t); }
            if (n && !seen_text(p[first])) { ++help_missing; fprintf(stderr, "topic %u paragraph %u not drawn\n", t, first); }
            paragraphs += n != 0;
        }
        if (t == APP_HELP_CONTROLS && !seen_text(i18n_text(I18N_SYS_HELP_CONTROL_MODE))) { ++help_missing; fprintf(stderr, "legend without Create + Triangle\n"); }
    }
    /* Start: the fifth tile, Pomoc */
    setup(60); full_state(); nav.selected = NAV_TILE_HELP;
    { Frame f = capture_frame(&clock); if (check(&f, "start-help")) return 2; }
    unsigned help_tile = seen_text(i18n_text(I18N_START_TILE_HELP)) && seen_text(i18n_text(I18N_START_SUB_HELP));
    /* A dialog over a group: the group's rows are not drawn under it (its items are the dialog's). */
    setup(60); full_state(); nav_open(&nav, NAV_SETTINGS); shell.settings_group = APP_GROUP_LIBRARY; nav_open(&nav, NAV_SETTINGS_GROUP);
    { Navigation before = nav; (void)app_shell_update_ui(&shell, &nav, &before, &net, &model); }
    shell.confirm_kind = APP_CONFIRM_CLEAR_CACHE; nav_open(&nav, NAV_CONFIRM);
    { Navigation before = nav; (void)app_shell_update_ui(&shell, &nav, &before, &net, &model); }
    Frame g = capture_frame(&clock);
    if (check(&g, "settings-menu")) return 2;
    unsigned menu_rows = seen_text(i18n_text(I18N_SHELL_ITEM_SET_TARGET));
    /* The other long lists of 1.4.3: "Opcje runtime" with every runtime .37 row (Limit klatek, ...) and Pobieranie with its
     * "Aktualizacje" row - every label drawn too. */
    setup(60);
    shell.game_appid = 1006; profile_model(1006); model.runtime_caps_known = 1; model.runtime_caps = 0xffffffffu;
    nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE); nav_open(&nav, NAV_RUNTIME);
    unsigned rt_rows = app_shell_runtime_rows(&model), rt_missing = 0;
    for (unsigned visible = 0; visible < rt_rows; ++visible) {
        nav_list(&nav, rt_rows); nav_focus(&nav, visible);
        settings_seen_count = 0; ui_render_invalidate(render); dl_text_capture(settings_capture, NULL);
        Frame f = frame(clock += 400);
        dl_text_capture(NULL, NULL);
        if (check(&f, "runtime-labels")) return 2;
        char value[64]; const char *label = app_shell_runtime_row(&model, app_shell_runtime_logical(&model, visible), value, sizeof(value));
        int found = 0;
        for (unsigned i = 0; i < settings_seen_count && !found; ++i) found = !strcmp(settings_seen[i], label);
        if (!found || !label[0]) { ++rt_missing; fprintf(stderr, "runtime row %u label not drawn\n", visible); }
    }
    setup(60);
    model.updates_feature = UI_FEATURE_READY; nav_open(&nav, NAV_DOWNLOADS);
    settings_seen_count = 0; ui_render_invalidate(render); dl_text_capture(settings_capture, NULL);
    Frame d = frame(clock += 400);
    dl_text_capture(NULL, NULL);
    if (check(&d, "downloads-labels")) return 2;
    unsigned updates_row = 0;
    for (unsigned i = 0; i < settings_seen_count; ++i) if (!strcmp(settings_seen[i], i18n_text(I18N_UPDATES_TITLE))) ++updates_row;
    printf("{\"groups\":%u,\"rows\":%u,\"values\":%u,\"general\":%u,\"library\":%u,\"games\":%u,\"runtime\":%u,\"app\":%u,"
           "\"accounts\":%u,\"account_values\":%u,\"missing\":%u,\"help_missing\":%u,\"help_pages\":%u,\"help_tile\":%u,\"menu_rows\":%u,"
           "\"runtime_rows\":%u,\"runtime_missing\":%u,\"updates_row\":%u}\n", group_rows, rows, values, per_group[0], per_group[1], per_group[2],
           per_group[3], per_group[4], account_rows, account_values, missing, help_missing, paragraphs, help_tile, menu_rows, rt_rows, rt_missing, updates_row);
    return missing || rt_missing || help_missing ? 1 : 0;
}

/* 1.4.3 (docs/GAME_PROFILES.md "Wiersze według dostawcy"): "Profil gry" of a Steam, Epic, GOG and local game in a full console
 * state (every runtime capability, presets, Steam + Epic + GOG signed in). Every visible row's label is drawn, and no text with
 * "Steam" appears for a non-Steam game beyond what the screen draws while the profile loads (top bar, title, game name): not in
 * the rows, the help panel, the footer, the pickers nor the arguments keyboard. */
static char prov_seen[256][160];
static unsigned prov_seen_count;
static void prov_capture(void *context, const char *text, int cut)
{
    (void)context; (void)cut;
    for (unsigned i = 0; i < prov_seen_count; ++i) if (!strncmp(prov_seen[i], text, sizeof(prov_seen[0]) - 1)) return;
    if (prov_seen_count < 256) snprintf(prov_seen[prov_seen_count++], sizeof(prov_seen[0]), "%s", text);
}
static int prov_frame(uint64_t *clock, const char *name)
{
    prov_seen_count = 0; ui_render_invalidate(render); dl_text_capture(prov_capture, NULL);
    Frame f = frame(*clock += 400);
    dl_text_capture(NULL, NULL);
    return check(&f, name);
}
static int config_frames(void)
{
    static GameConfig editor;
    uint64_t clock = 1000;
    for (unsigned en = 0; en < 2; ++en) {
        setup(60); (void)i18n_set_language(en ? "en" : "pl");
        profile_model(1006); shell.game_appid = editor.appid = 1006;
        model.config = &editor; model.config_feature = UI_FEATURE_READY;
        model.config_files = editor.count = 1; strcpy(editor.files[0].path, "My Game/settings.ini");
        nav_open(&nav, NAV_GAME_PROFILE); nav_open(&nav, NAV_CONFIG_FILES); nav_list(&nav, 1);
        if (prov_frame(&clock, "config-files")) return 2;
        editor.opened = editor.previous = editor.original = 1; model.config_lines = editor.doc.count = 64;
        memset(editor.doc.text, 'a', 5000); strcpy(editor.doc.text + 5001, "Height=720"); editor.doc.lines[63].display = 5001;
        nav_open(&nav, NAV_CONFIG_LINES); nav_list(&nav, 64); nav_focus(&nav, 63);
        if (prov_frame(&clock, "config-lines")) return 2;
        unsigned seen = 0;
        for (unsigned i = 0; i < prov_seen_count; ++i) seen |= !strcmp(prov_seen[i], "Height=720");
        if (!seen) return 3;
        shell.confirm_kind = APP_CONFIRM_CONFIG_RESTORE; nav_open(&nav, NAV_CONFIRM);
        if (prov_frame(&clock, "config-restore")) return 2;
        nav_back(&nav); shell.text_field = UI_PTEXT_CONFIG_EDIT + 63;
        text_editor_begin(&shell.text, "Height=720", TEXT_EDITOR_BYTES); nav_open(&nav, NAV_TEXT);
        if (prov_frame(&clock, "config-edit")) return 2;
    }
    puts("{\"config\":true}"); return 0;
}
static unsigned prov_leaks(char base[][160], unsigned base_count, unsigned g)
{
    unsigned leaks = 0;
    for (unsigned i = 0; i < prov_seen_count; ++i) {
        if (!strstr(prov_seen[i], "Steam")) continue;
        int known = 0; for (unsigned k = 0; k < base_count && !known; ++k) known = !strcmp(base[k], prov_seen[i]);
        if (!known) { ++leaks; if (g) fprintf(stderr, "provider %u: Steam text \"%s\"\n", g, prov_seen[i]); }
    }
    return leaks;
}
static int profile_providers(void)
{
    uint64_t clock = 1000;
    const uint32_t ids[4] = {1006, GAME_ID(PROVIDER_EPIC, 7), GAME_ID(PROVIDER_GOG, 8), GAME_ID(PROVIDER_LOCAL, 9)};
    static char base[256][160];
    unsigned rows_of[4] = {0}, missing = 0, leaks[4] = {0}, steam_texts = 0;
    for (unsigned g = 0; g < 4; ++g) {
        setup(60);
        model.account = UI_ACCOUNT_READY;
        model.epic.feature = UI_FEATURE_READY; model.epic.state = UI_EPIC_SIGNED_IN; snprintf(model.epic.display_name, sizeof(model.epic.display_name), "EpicGracz");
        model.gog.feature = UI_FEATURE_READY; model.gog.state = UI_EPIC_SIGNED_IN; snprintf(model.gog.display_name, sizeof(model.gog.display_name), "GogGracz");
        model.runtime_caps_known = 1; model.runtime_caps = 0xffffffffu; model.preset_feature = UI_FEATURE_READY; memset(&model.presets, 0, sizeof(model.presets));
        shell.game_appid = ids[g]; profile_model(ids[g]); files_model(ids[g]);
        UiProfileEdit *p = &model.profile;
        if (g == PROVIDER_EPIC || g == PROVIDER_GOG) { p->arguments[0] = 0; p->detected_arguments[0] = 0; }   /* they store none */
        if (g == PROVIDER_LOCAL) p->steam_api = 0;
        /* the screen while the profile loads: its top bar, title and game name are the baseline */
        p->state = UI_PROFILE_LOADING; nav_open(&nav, NAV_GAME); nav_open(&nav, NAV_GAME_PROFILE);
        if (prov_frame(&clock, "profile-providers-base")) return 2;
        unsigned base_count = prov_seen_count; memcpy(base, prov_seen, sizeof(base));
        p->state = UI_PROFILE_READY;
        unsigned rows = rows_of[g] = app_shell_game_profile_rows(&model);
        for (unsigned visible = 0; visible < rows; ++visible) {
            nav_list(&nav, rows); nav_focus(&nav, visible);
            if (prov_frame(&clock, "profile-providers")) return 2;
            char value[UI_ARGS_BYTES + 32]; const char *label = app_shell_game_profile_row(&model, app_shell_game_profile_logical(&model, visible), value, sizeof(value));
            int found = 0; for (unsigned i = 0; i < prov_seen_count && !found; ++i) found = !strcmp(prov_seen[i], label);
            if (!found || !label[0]) { ++missing; fprintf(stderr, "provider %u: profile row %u label not drawn\n", g, visible); }
            leaks[g] += prov_leaks(base, base_count, g);
        }
        /* the pickers (file, folder, language) and the arguments keyboard of the same game */
        for (unsigned kind = 0; kind < 4; ++kind) {
            shell.pick_kind = kind == 0 ? APP_PICK_EXECUTABLE : kind == 1 ? APP_PICK_WORKDIR : kind == 2 ? APP_PICK_LANGUAGE : APP_PICK_WINDOWS_LANGUAGE;
            nav_open(&nav, NAV_PICK); nav_list(&nav, app_shell_pick_count(&model, shell.pick_kind)); nav_focus(&nav, 0);
            if (prov_frame(&clock, "profile-providers-pick")) return 2;
            leaks[g] += prov_leaks(base, base_count, g);
            if (kind == 1 && nav.view == NAV_PICK) { nav_list(&nav, app_shell_pick_count(&model, shell.pick_kind)); nav_focus(&nav, 2);   /* the detected folder's row */
                if (prov_frame(&clock, "profile-providers-pick")) return 2;
                leaks[g] += prov_leaks(base, base_count, g); }
            nav_back(&nav);
        }
        shell.text_field = UI_PTEXT_ARGUMENTS; text_editor_begin(&shell.text, p->arguments, 511); nav_open(&nav, NAV_TEXT); nav_focus(&nav, 23);
        if (prov_frame(&clock, "profile-providers-text")) return 2;
        leaks[g] += prov_leaks(base, base_count, g);
        if (!g) steam_texts = leaks[0];   /* the Steam game names Steam: the check sees such texts */
    }
    printf("{\"steam_rows\":%u,\"epic_rows\":%u,\"gog_rows\":%u,\"local_rows\":%u,\"missing\":%u,\"steam_texts\":%u,"
           "\"epic_leaks\":%u,\"gog_leaks\":%u,\"local_leaks\":%u}\n", rows_of[0], rows_of[1], rows_of[2], rows_of[3], missing, steam_texts,
           leaks[1], leaks[2], leaks[3]);
    return missing || leaks[1] || leaks[2] || leaks[3] ? 1 : 0;
}

static int report_screen(const char *dir, const char *url)
{
    static IssueReportView snapshot;
    if (qr_generate_issue(url, &snapshot.qr)) return 2;
    setup(0); transitions = 1; shell.report_mode = ISSUE_REPORT_PROBLEM;
    snapshot.name_available = 1; snapshot.profile_omitted = 1; report = &snapshot;
    (void)frame(20); nav_open(&nav, NAV_REPORT);
    Frame f = frame(40);   /* even the first frame must draw the whole code at integral scale */
    if (check(&f, "report")) return 2;
    write_ppm(dir, "report");
    printf("{\"size\":%u,\"animating\":%d}\n", snapshot.qr.size, f.animating);
    return 0;
}

static int access_frames(const char *dir)
{
    unsigned frames = 0;
    const UiDataAccess issues[] = {{201, I18N_STATE_STORAGE_NO_REPLY, 54, "14.42"},
        {201, I18N_STATE_STORAGE_UNSUPPORTED_FW, 54, "14.50"}, {203, I18N_STATE_STORAGE_CHECK_ACCESS, 13, ""},
        {200, I18N_STATE_STORAGE_HELPER_FILE, 2, "13.60"}};
    for (unsigned lang = 0; lang < 2; ++lang) for (unsigned theme = 0; theme < UI_THEME_COUNT; ++theme)
    for (unsigned k = 0; k < sizeof(issues)/sizeof(issues[0]); ++k) for (unsigned screen = 0; screen < 8; ++screen) {
        setup(60); full_state();
        (void)i18n_set_language(lang ? "en" : "pl");
        model.prefs.ext_flags = theme << UI_EXT_THEME_SHIFT;
        model.system.data_access = issues[k];
        model.system.rt_state = UI_RTF_UNAVAILABLE; model.system.up_state = UI_UPD_UNAVAILABLE;
        if (!screen || screen == 4) {
            shell.game_appid = 1006; nav_open(&nav, NAV_GAME);
            if (screen == 4) { shell.menu_kind = APP_MENU_PRESET_EXPORT; nav_open(&nav, NAV_CONTEXT); }
            else nav_open(&nav, NAV_INSTALL);
            for (unsigned i = 0; i < model.target_count; ++i) {
                UiTarget *t = &model.targets[i]; t->access_denied = 1; t->status = STORAGE_STATUS_IO_ERROR;
                t->is_default = 0; t->free_bytes = t->total_bytes = 0;
            }
        } else if (screen == 5) {
            runtime_launch(); model.launch.error = UI_LAUNCH_E_NO_DATA; shell.launch_seen = model.launch.session;
        } else if (screen >= 6) {
            shell.menu_kind = screen == 6 ? APP_MENU_RUNTIME : APP_MENU_UPDATE;
            nav_open(&nav, NAV_CONTEXT);
        } else {
            open_group(screen == 1 ? APP_GROUP_RUNTIME : screen == 2 ? APP_GROUP_APP : APP_GROUP_LIBRARY);
            Navigation before = nav; (void)app_shell_update_ui(&shell, &nav, &before, &net, &model);
            nav_list(&nav, shell.item_count);
            nav_focus(&nav, item_row(screen == 1 ? APP_ITEM_SET_RUNTIME : screen == 2 ? APP_ITEM_SET_UPDATE : APP_ITEM_SET_TARGET));
        }
        if (screen >= 4) {
            Navigation before = nav; (void)app_shell_update_ui(&shell, &nav, &before, &net, &model);
            if (screen == 7 && shell.items[item_row(APP_ITEM_UPD_ROLLBACK)].enabled) return 5;
        }
        capture_count = 0; ui_render_invalidate(render); dl_text_capture(capture_text, NULL);
        Frame f = frame(1000 + 500 * frames);
        dl_text_capture(NULL, NULL);
        if (check(&f, "data-access")) return 2;
        char expected[192]; ui_data_access_text(&issues[k], -1, expected, sizeof(expected));
        unsigned matched = 0, denied = 0;
        for (unsigned i = 0; i < capture_count; ++i) {
            if (!strcmp(capture_texts[i], expected) && !capture_cut[i]) ++matched;
            if (!strcmp(capture_texts[i], i18n_text(I18N_STATE_STORAGE_DENIED))) ++denied;
            if (!strcmp(capture_texts[i], i18n_text(I18N_STATE_STORAGE_READ_ERROR))) return 3;
        }
        if (!matched || (!screen && !denied)) {
            fprintf(stderr, "missing or clipped access warning, theme %u screen %u: %s\n", theme, screen, expected);
            return 4;
        }
        if (dir && k == 0 && theme == 0) {
            char name[32]; snprintf(name, sizeof(name), "access-%u-%u", lang, screen); write_ppm(dir, name);
        }
        ++frames;
    }
    printf("{\"frames\":%u}\n", frames);
    return 0;
}

static int theme_frames(void)
{
    setup(60);
    model.download_count = 0;
    (void)frame(1000);
    Frame f = frame(1500);
    if (check(&f, "base") || f.animating || forest.pixels) return 1;
    memcpy(reference, pixels, sizeof(pixels));
    for (unsigned i = 1; i < UI_THEME_COUNT; ++i) {
        model.prefs.ext_flags = i << UI_EXT_THEME_SHIFT;
        f = frame(2000 + i * 500);
        if (check(&f, "theme") || !memcmp(reference, pixels, sizeof(pixels))) return 2;
        if ((i == UI_THEME_CHRISTMAS) != !!(f.animating & UI_ANIMATING_AMBIENT)) return 3;
    }
    if (!forest.pixels) return 4;
    uint32_t *saved = forest.pixels;
    uint32_t at[W];
    memcpy(at, pixels + 30 * W, sizeof(at));
    f = frame(3750);
    if (check(&f, "snow") || saved != forest.pixels || !memcmp(at, pixels + 30 * W, sizeof(at))) return 5;
    model.prefs.ext_flags = 0;
    f = frame(4100);
    if (check(&f, "return") || f.animating || forest.pixels || memcmp(reference, pixels, sizeof(pixels))) return 6;
    model.notice=UI_NOTICE_FAVORITE_ADDED;f=frame(4300);
    if(check(&f,"notice"))return 8;
    memcpy(reference,pixels,sizeof(pixels));
    model.online_warning=1;f=frame(4400);
    if(check(&f,"notice first")||memcmp(reference,pixels,sizeof(pixels)))return 9;
    model.notice=0;f=frame(4500);
    if(check(&f,"cleanup warning")||!memcmp(reference,pixels,sizeof(pixels)))return 10;
    model.online_warning=0;
    shell.menu_kind=APP_MENU_ONLINE;shell.game_appid=1008;
    nav_open(&nav,NAV_CONTEXT);
    model.steam_online=1;
    model.steam_panel=(UiOnline){.app=1008,.count=2,.question="online.warn_keep",
        .rows={{.label="online.no",.command=ONLINE_OPEN},{.label="online.yes",.command=ONLINE_YES}}};
    for(unsigned i=0;i<2*UI_THEME_COUNT;++i){
        (void)i18n_set_language(i<UI_THEME_COUNT?"pl":"en");
        model.prefs.ext_flags=(i%UI_THEME_COUNT)<<UI_EXT_THEME_SHIFT;
        Navigation before=nav;(void)app_shell_update_ui(&shell,&nav,&before,&net,&model);
        f=frame(5000+i*500);
        if(check(&f,"online")||shell.item_count!=2||shell.items[0].item!=APP_ITEM_ONLINE_ROW)return 7;
    }
    nav_back(&nav);
    model.system.feature=UI_FEATURE_READY;
    model.system.valve=(UiValveUpdate){.enabled=1,.untested=1,.installed="1792618285",.version="1797911173",.size=70000000,.done=21000000};
    shell.settings_group=APP_GROUP_APP;nav_open(&nav,NAV_SETTINGS_GROUP);
    for(unsigned i=0;i<2*UI_THEME_COUNT;i++){
        (void)i18n_set_language(i<UI_THEME_COUNT?"pl":"en");
        model.prefs.ext_flags=(i%UI_THEME_COUNT)<<UI_EXT_THEME_SHIFT;
        Navigation before=nav;(void)app_shell_update_ui(&shell,&nav,&before,&net,&model);
        UiCanvas canvas={.atlas=ui_render_atlas(render)};uint16_t starts[4];
        if(ui_text_layout(&canvas,UI_FONT_BODY,ui_notice_text(UI_NOTICE_VALVE_RESTORED),1336,starts,4)>2)return 13;
        model.notice=UI_NOTICE_VALVE_RESTORED;
        f=frame(10000+i*2000);if(check(&f,"Valve settings"))return 11;
        model.notice=0;
        for(int k=0;k<4;k++){
            model.system.valve.fallback=k==1;model.system.valve.untested=k==0;model.system.valve.repair=k==3;
            model.system.valve.failed_before=k==0;
            shell.confirm_kind=k==3?APP_CONFIRM_VALVE_FALLBACK:APP_CONFIRM_VALVE+k;nav_open(&nav,NAV_CONFIRM);nav_focus(&nav,k?1:2);
            f=frame(10400+i*2000+k*400);if(check(&f,"Valve client"))return 12;
            nav_back(&nav);
        }
    }
    puts("{\"themes\":true}");
    return 0;
}
int main(int argc, char **argv)
{
    if (argc < 2) return 2;
    make_covers(); make_large_covers();
    render = ui_render_create(&(UiRenderConfig){0});
    if (!render) { fprintf(stderr, "render: %d\n", errno); return 2; }
    int rc;
    if (!strcmp(argv[1], "views")) rc = views(argc > 2 ? argv[2] : NULL);
    else if (!strcmp(argv[1], "themes")) rc = theme_frames();
    else if (!strcmp(argv[1], "data-access")) rc = access_frames(argc > 2 ? argv[2] : NULL);
    else if (!strcmp(argv[1], "virtual")) rc = virtual_cost();
    else if (!strcmp(argv[1], "perf")) rc = perf(argc > 2 ? (uint32_t)atoi(argv[2]) : 20000, argc > 3 ? (unsigned)atoi(argv[3]) : 120);
    else if (!strcmp(argv[1], "damage")) rc = damage();
    else if (!strcmp(argv[1], "geometry")) rc = geometry();
    else if (!strcmp(argv[1], "flow")) rc = flow();
    else if (!strcmp(argv[1], "flow2")) rc = flow2();
    else if (!strcmp(argv[1], "texts")) rc = texts();
    else if (!strcmp(argv[1], "hints")) rc = hints();
    else if (!strcmp(argv[1], "updates")) rc = updates_screens();
    else if (!strcmp(argv[1], "attention")) rc = attention_labels(argc>2?argv[2]:NULL);
    else if (!strcmp(argv[1], "branches")) rc = branch_labels();
    else if (!strcmp(argv[1], "family")) rc = family_labels(argc>2?argv[2]:NULL);
    else if (!strcmp(argv[1], "badges")) rc = badges();
    else if (!strcmp(argv[1], "transitions")) rc = transitions_check();
    else if (!strcmp(argv[1], "capture") && argc > 2) rc = capture(argv[2]);
    else if (!strcmp(argv[1], "i18n-switch")) rc = i18n_switch();
    else if (!strcmp(argv[1], "offline-size")) rc = offline_size();
    else if (!strcmp(argv[1], "settings-labels")) rc = settings_labels();
    else if (!strcmp(argv[1], "config")) rc = config_frames();
    else if (!strcmp(argv[1], "profile-providers")) rc = profile_providers();
    else if (!strcmp(argv[1], "login-clock")) {
        setup(0); nav_open(&nav, NAV_LOGIN);
        rc = ui_view_login_clock(&nav, &model) ? 0 : 1;
        nav_open(&nav, NAV_EPIC); model.epic.state = UI_EPIC_WAITING;
        if (!ui_view_login_clock(&nav, &model)) rc = 1;
        nav_open(&nav, NAV_EXIT);
        if (!ui_view_login_clock(&nav, &model)) rc = 1;
        model.epic.state = UI_EPIC_SIGNED_IN;
        if (ui_view_login_clock(&nav, &model)) rc = 1;
        nav_open(&nav, NAV_GOG); model.gog.state = UI_EPIC_CONNECTING;
        if (!ui_view_login_clock(&nav, &model)) rc = 1;
        model.gog.state = UI_EPIC_EXPIRED;
        if (ui_view_login_clock(&nav, &model)) rc = 1;
        printf("{\"login_clock\":%s}\n", rc ? "false" : "true");
    }
    else if (!strcmp(argv[1], "report") && argc == 4) rc = report_screen(argv[2], argv[3]);
    else rc = 2;
    ui_forest_prepare(&forest, UI_THEME_STEAM);
    ui_render_destroy(render);
    MemoryStats ms;
    memory_stats(&ms);
    if (ms.current) { fprintf(stderr, "memory leak %llu\n", (unsigned long long)ms.current); return 9; }
    fprintf(stderr, "{\"managed_end\":%llu,\"managed_peak\":%llu}\n", (unsigned long long)ms.current, (unsigned long long)ms.peak);
    return rc;
}
