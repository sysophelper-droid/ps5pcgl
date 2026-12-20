/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Harness of the runtime job's progress through the console's own path (tests/test_runtime_progress.py, 1.4.3 review): the real
 * UiBridge (ui_bridge.c) with the real system_update.c service behind ops.system_* (as video_ps5.c wires it through
 * ui_bridge_net.c), app_shell (Play -> "Pobierz", Ustawienia > Runtime) and the UI 2.0 screens drawn from ui_bridge_model() like
 * the console's frame loop; runtime_fetch_* / app_update_* / diagnostics are fakes (a job held in its download stage).
 * Checks the top-bar line, the Play row and the pixels of the header while the job runs. Exit 0 = every check passed. */
#include "app_shell.h"
#include "app_update.h"
#include "diagnostics.h"
#include "draw_cpu.h"
#include "navigation.h"
#include "runtime_fetch.h"
#include "system_update.h"
#include "ui_bridge.h"
#include "ui_render.h"
#include "ui_screens.h"
#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(cond, code) do { if (!(cond)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #cond); return code; } } while (0)

/* ---- fakes of the service's dependencies (as tests/system_update_harness.c) ---- */
static const RuntimeFetchPin pin = {"0.2.0-ps5pcgl.37", "z.zip", "", "", "", "", 374019138ull, 1098088376ull, 2487u, 2475u,
                                   "t.zip", "", "", 136936308ull, 382372968ull, 1933u, 1932u, NULL};
const RuntimeFetchPin *runtime_fetch_pin(void) { return &pin; }
int runtime_fetch_status(unsigned mode, RuntimeFetchStatus *out) { (void)mode; memset(out, 0, sizeof(*out)); out->state = RUNTIME_FETCH_STATE_MISSING; return RUNTIME_FETCH_STATE_MISSING; }
int runtime_fetch_auto_error(void) { return 0; }
void runtime_fetch_needed(uint64_t *download, uint64_t *unpacked) { *download = 511005984ull; *unpacked = 1480461344ull; }
/* O11: the base layer job of runtime_prospero.c is not part of this harness (started/stopped by the service only). */
int runtime_base_background_start(const char *runtime_dir, const char *version, const char *sha) { (void)runtime_dir; (void)version; (void)sha; return 0; }
void runtime_base_background_wait(void) {}
void runtime_base_background_cancel(void) {}
void runtime_base_background_stop(void) {}
static atomic_int gate;
int runtime_fetch_run(const RuntimeFetchJob *job, RuntimeFetchReport *report)
{
    memset(report, 0, sizeof(*report));
    job->stage(job->ctx, RUNTIME_FETCH_STAGE_CHECK); job->stage(job->ctx, RUNTIME_FETCH_STAGE_SPACE);
    job->stage(job->ctx, RUNTIME_FETCH_STAGE_DOWNLOAD); if (job->part) job->part(job->ctx, RUNTIME_FETCH_PART_RUNTIME);
    job->progress(job->ctx, 204472320ull, 511005984ull);
    while (atomic_load(&gate)) { if (atomic_load(job->cancel)) { report->stage = RUNTIME_FETCH_STAGE_DOWNLOAD; return RELEASE_FETCH_E_CANCELLED; } usleep(1000); }
    job->stage(job->ctx, RUNTIME_FETCH_STAGE_COMMIT);
    report->stage = RUNTIME_FETCH_STAGE_DONE; report->downloaded = 1; report->parts = RUNTIME_FETCH_PART_RUNTIME | RUNTIME_FETCH_PART_TEMPLATE;
    return 0;
}
int app_update_check(int channel, int force, AppUpdateInfo *info) { (void)channel; (void)force; memset(info, 0, sizeof(*info)); return APP_UPDATE_E_ARG; }
int app_update_install(const AppUpdateInfo *info, atomic_int *cancel, AppUpdateProgress progress, void *ctx) { (void)info; (void)cancel; (void)progress; (void)ctx; return APP_UPDATE_E_ARG; }
int app_update_rollback(atomic_int *cancel, AppUpdateProgress progress, void *ctx) { (void)cancel; (void)progress; (void)ctx; return APP_UPDATE_E_ARG; }
int app_update_prev_version(char out[16]) { (void)out; return 1; }
int app_update_folder_read(uint32_t *v) { (void)v; return -1; }
void app_update_detached(void) {}
int app_update_resume_failures(void) { return 0; }
int app_update_parse_version(const char *text, uint32_t *packed) { (void)text; *packed = 1004003u; return 0; }
void app_update_format_version(uint32_t packed, char out[16]) { snprintf(out, 16, "%u.%u.%u", packed / 1000000u, packed / 1000u % 1000u, packed % 1000u); }
void app_update_last_status(AppUpdateStatus *out) { memset(out, 0, sizeof(*out)); }
void diag_emit(diag_event event, int result, int error) { (void)event; (void)result; (void)error; }

/* ---- the bridge's glue (ui_bridge_net.c net_system_*: straight calls) ---- */
static void sys_status(void *c, UiSysUpdate *out) { (void)c; system_update_status(out); }
static int sys_command(void *c, uint32_t value) { (void)c; return system_update_command(value); }
static int sys_install(void *c, const char *version, const char *sha256) { (void)c; return system_update_install(version, sha256); }
static int window(void *c, uint32_t first, uint32_t count, ContractApp *out, uint32_t *total) { (void)c; (void)first; (void)count; (void)out; *total = 0; return 0; }
static void cover_request(void *c, const NetworkStatus *account, uint32_t appid) { (void)c; (void)account; (void)appid; }
static void cover_view(void *c, CoverView *v) { (void)c; memset(v, 0, sizeof(*v)); }
static int installed_game;   /* the details step: game 501 reported installed (the downloads list: its Play row) */
static void downloads(void *c, UiModel *m)
{
    (void)c; m->downloads_feature = UI_FEATURE_READY;
    if (installed_game) { m->download_count = 1; memset(&m->downloads[0], 0, sizeof(m->downloads[0])); m->downloads[0].appid = 501; m->downloads[0].state = UI_INSTALL_INSTALLED; m->downloads[0].progress = 100; }
}
static void features(void *c, UiModel *m) { (void)c; m->launch_feature = UI_FEATURE_READY; m->runtime = UI_RUNTIME_MISSING; }

static UiBridge *bridge; static Navigation nav; static AppShell shell; static UiViewState view; static NetworkStatus net;
static UiRender *render; static uint64_t clock_ms = 1000;
#define W 1920
#define H 1080
static uint32_t pixels[W * H];
static int texture_lookup(void *context, uint32_t texture, DlTexture *out) { (void)context; (void)texture; (void)out; return -1; }

/* One frame of the console's loop (video_ps5.c): request, sync, app_shell, draw from ui_bridge_model(). */
static const UiModel *frame(unsigned buttons, int draw)
{
    clock_ms += 40;
    UiViewRequest request;
    ui_view_request(&view, &nav, &shell, ui_bridge_model(bridge), clock_ms, &request);
    ui_bridge_sync(bridge, &net, &request, clock_ms);
    const UiModel *m = ui_bridge_model(bridge);
    nav_grid(&nav, m->total, UI_GRID_COLUMNS); nav_carousel(&nav, m->carousel_count); nav_list(&nav, app_shell_list_count(&shell, &nav, m));
    Navigation before = nav;
    InputSample in = {buttons, 128, 128, 1};
    nav_update(&nav, &in, clock_ms);
    AppActions a = app_shell_update_ui(&shell, &nav, &before, &net, m);
    for (unsigned i = 0; i < a.intent_count; ++i) (void)ui_bridge_intent(bridge, &a.intents[i], clock_ms);
    if (draw) {
        DrawList *dl = ui_render_begin(render);
        UiFrameInput fi = {.dl = dl, .atlas = ui_render_atlas(render), .nav = &nav, .shell = &shell, .model = ui_bridge_model(bridge),
                           .build = "abcdef123456", .now = clock_ms, .controller = 1, .network = &net, .wall_seconds = 1761300000u};
        UiFrameResult res;
        if (ui_screen_draw(&view, &fi, &res)) { fprintf(stderr, "draw failed %d\n", errno); exit(3); }
        DrawCpuSources sources = {ui_render_atlas(render), texture_lookup, NULL};
        if (ui_render_cpu(render, pixels, W, H, &sources) < 0) { fprintf(stderr, "raster failed\n"); exit(4); }
    }
    return ui_bridge_model(bridge);
}
/* Light pixels (text) of the header between x0 and x1 (the status left of the account badges). */
static unsigned header_text(unsigned x0, unsigned x1)
{
    unsigned n = 0;
    for (unsigned y = 100; y < 134; ++y) for (unsigned x = x0; x < x1; ++x) {
        uint32_t p = pixels[(size_t)y * W + x], r = p >> 16 & 255u, g = p >> 8 & 255u, b = p & 255u; if ((r * 3 + g * 6 + b) / 10 > 150) ++n; }
    return n;
}
static int find_item(int item) { for (unsigned i = 0; i < shell.item_count; ++i) if ((int)shell.items[i].item == item) return (int)i; return -1; }

int main(void)
{
    render = ui_render_create(&(UiRenderConfig){0});
    if (!render) return 2;
    UiBridgeOps o = {.catalog_window = window, .cover_request = cover_request, .cover_view = cover_view, .system_status = sys_status, .system_command = sys_command, .system_install = sys_install, .features = features, .downloads = downloads};
    bridge = ui_bridge_create(&o);
    CHECK(bridge, 1);
    nav_init(&nav); nav_set_ui2(&nav, 1); nav.connected = nav.armed = 1;
    app_shell_init(&shell); shell.startup_checked = 1; ui_view_init(&view);
    net.auth_state = 3; net.catalog = 0; net.licenses_state = 2; net.native_backend = 1; net.auth_present = 1; net.phase = NET_READY;   /* Steam signed in */
    const UiModel *m = NULL;
    for (int i = 0; i < 200; ++i) { m = frame(0, 0); usleep(1000); }   /* the start-up check (4 s), the runtime found missing */
    UiSysUpdate y; system_update_status(&y);
    for (int i = 0; i < 2000 && (y.busy || y.rt_state != UI_RTF_MISSING); ++i) { usleep(1000); m = frame(0, 0); system_update_status(&y); }
    m = frame(0, 0);
    CHECK(m->system.feature == UI_FEATURE_READY && m->system.rt_state == UI_RTF_MISSING && app_shell_runtime_needed(m), 10);
    nav_open(&nav, NAV_SETTINGS); m = frame(0, 1);
    unsigned idle = header_text(600, 1500);
    /* Library arrives: the real controller launches a cancellable download once. */
    nav_back(&nav);
    atomic_store(&gate, 1);
    net.catalog = 1;
    for (int i = 0; i < 50; ++i) { m = frame(0, 0); usleep(1000); }
    CHECK(nav.view == NAV_CONFIRM && shell.confirm_kind == APP_CONFIRM_RUNTIME_AUTO && m->system.job == UI_SYS_CMD_RUNTIME_AUTO, 11);
    m = frame(NAV_ACCEPT, 1); CHECK(nav.view == NAV_MENU && !m->system.cancelling, 14);
    m = frame(0, 0); CHECK(nav.view == NAV_MENU, 15);
    char line[128]; float f;
    CHECK(m->system.rt_state == UI_RTF_RUNNING && app_shell_runtime_line(m, 0, line, sizeof(line), &f) == APP_RT_LINE_RUNNING, 12);
    CHECK(!strcmp(line, "Pobieranie runtime'u 40% · 195 MB / 487 MB"), 13);
    /* the header of Start, Biblioteka and a Ustawienia screen while it runs: the line is drawn left of the badges */
    unsigned views[] = {NAV_MENU, NAV_LICENSES, NAV_SETTINGS};
    for (unsigned i = 0; i < 3; ++i) {
        nav_init(&nav); nav_set_ui2(&nav, 1); nav.connected = nav.armed = 1;
        if (views[i] != NAV_MENU) nav_open(&nav, views[i]);
        for (int k = 0; k < 3; ++k) m = frame(0, 1);
        unsigned lit = header_text(600, 1500);
        fprintf(stderr, "view %u (now %u): header text %u (idle %u)\n", views[i], nav.view, lit, idle);
        CHECK(nav.view == views[i], 25 + (int)i);
        CHECK(lit > idle + 400, 20 + (int)i);
    }
    /* the details of a game: its Play row's value is the job's short line */
    nav_init(&nav); nav_set_ui2(&nav, 1); nav.connected = nav.armed = 1; installed_game = 1; shell.game_appid = 501; nav_open(&nav, NAV_LICENSES); nav_open(&nav, NAV_GAME);
    for (int k = 0; k < 3; ++k) m = frame(0, 1);
    int play = find_item(APP_ITEM_PLAY); char value[128] = "";
    if (play >= 0) (void)app_shell_item_label(&shell, m, (unsigned)play, value, sizeof(value));
    fprintf(stderr, "details: view %u play %d value \"%s\" header %u\n", nav.view, play, value, header_text(600, 1500));
    CHECK(play >= 0 && !strcmp(value, "Runtime 40% · 195 MB / 487 MB") && header_text(600, 1500) > idle + 400, 30);
    printf("{\"runtime_progress\":true,\"line\":\"%s\",\"play\":\"%s\"}\n", line, value);
    atomic_store(&gate, 0);
    system_update_stop();
    ui_bridge_destroy(bridge);
    ui_render_destroy(render);
    return 0;
}
