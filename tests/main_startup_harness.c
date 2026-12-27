/* SPDX-License-Identifier: GPL-3.0-or-later
 * Start-up order of src/main.c (tests/test_main_startup.py): main.c is built
 * with -Dmain=ps5steam_main (as payload or with PS5PCGL_NATIVE_APP=1) and
 * linked with the real app_paths.c and runtime_launch.c; the platform calls
 * (Lapy, the download manager's download_prepare_root, the bridge, the screen)
 * are recorders. Usage:
 *   main_startup_harness <legacy> <data> <app0> <lapy: ok|denied|data-hidden> [app args...]
 * stdout: one JSON line with the recorded calls in order. */
#include "app_paths.h"
#include "diagnostics.h"
#include "lapy_client.h"
#include "runtime_launch.h"
#include "runtime_fetch.h"
#include "system_update.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int ps5steam_main(int argc, char **argv);

static char trace[4096];
static int step, lapy_mode;
static int lapy_step = -1, prepare_step = -1, return_step = -1, video_step = -1, prepare_granted = -1, return_exit = 0, return_has_exit = 0;
static int root_failed = 0, launch_step = -1, launch_exit = -1, launch_bad = 0;
static unsigned launch_appid = 0;
static char helper_seen[APP_PATHS_MAX], root_at_video[APP_PATHS_MAX], session_seen[64];
static void add(const char *what) { size_t n = strlen(trace); snprintf(trace + n, sizeof(trace) - n, "%s\"%s\"", n ? "," : "", what); }

void diag_init(const char *build, const char *sdk, const char *host, int port) { (void)build; (void)sdk; (void)host; (void)port; add("diag_init"); }
void diag_emit(diag_event event, int result, int error)
{
    (void)error;
    if (event == DIAG_RUNTIME_FAILED && result == 101) root_failed = 1;
    if (event == DIAG_RUNTIME_FAILED && result == 850) launch_bad = 1;
}
void diag_finish(int exit_code) { (void)exit_code; }
int np_init(void) { add("np_init"); return 0; }
typedef struct { char reserved[45]; char message[3075]; } notification_request;
static char notified[3100];
int sceKernelSendNotificationRequest(int kind, notification_request *r, size_t size, int flags) {
    (void)kind; (void)size; (void)flags; size_t n = 0;   /* kept JSON-safe: newline as \n */
    for (const char *c = r->message; *c && n + 3 < sizeof(notified); ++c) { if (*c == '\n') { notified[n++] = '\\'; notified[n++] = 'n'; } else if (*c != '"' && *c != '\\') notified[n++] = *c; }
    notified[n] = 0; return 0; }

static const LocalNetOps fake_net;
static const LapyHostOps fake_host;
uint32_t startup_firmware(void) { return (uint32_t)strtoul(getenv("STARTUP_FW"), NULL, 16); }
/* input_keyboard.c: the keyboard module loads before the Lapy grant (after it the console refuses it, PS5 2026-10-30). */
void kbd_preload(void) { add("kbd_preload"); }
const LocalNetOps *local_net_default(void) { return &fake_net; }
const LapyHostOps *lapy_native_host(void) { return &fake_host; }
int lapy_grant_data(const LocalNetOps *net, const LapyHostOps *host, const char *helper, unsigned wait_ms, LapyResult *out)
{
    if (net != &fake_net || host != &fake_host || wait_ms != LAPY_DATA_WAIT_MS || !out) exit(20);
    lapy_step = step++; add("lapy");
    snprintf(helper_seen, sizeof(helper_seen), "%s", helper);
    memset(out, 0, sizeof(*out));
    if (lapy_mode == 0) { out->data_after = out->elevated_after = 1; return 0; }
    if (lapy_mode == 2) return 0;   /* reported success but /data still hidden: no grant */
    out->status = UINT32_MAX;
    out->failure_stage = lapy_mode == 4 ? 200 : lapy_mode == 5 ? 202 : 201;
    errno = lapy_mode == 3 ? 54 : lapy_mode == 5 ? ETIMEDOUT : ENOENT;
    return -1;
}
/* download_manager.c body (app_paths selection + migration, root folder 0700). */
int download_prepare_root(int data_granted, AppPathsReport *report)
{
    prepare_step = step++; prepare_granted = data_granted; add("prepare_root");
    int result = app_paths_init(data_granted, report);
    if (app_paths_mkdirs(app_paths_private_root(), 0700) && errno != EEXIST) return -1;
    return result;
}
/* app_update.c: an interrupted update swap is finished/undone right after the data root exists, before the runtime selection. */
static int resume_step = -1, resume_result = 0, startup_resume = 99, startup_runtime = 99, restart_wanted = 0, restart_calls = 0;
int app_update_resume_on_start(void) { resume_step = step++; add("update_resume"); return resume_result; }
/* runtime_fetch.c: the runtime swap's recovery and state, before the runtime selection; system_update.c gets both results. */
int runtime_fetch_status(unsigned mode, RuntimeFetchStatus *out)
{
    if (mode != RUNTIME_FETCH_QUICK || !out) exit(23);
    add("runtime_recover"); out->template_state = getenv("STARTUP_TEMPLATE_BAD") ? RUNTIME_FETCH_STATE_CORRUPT : RUNTIME_FETCH_STATE_OK;
    return RUNTIME_FETCH_STATE_MISSING;
}
void system_update_startup(int resume, int runtime) { add("system_startup"); startup_resume = resume; startup_runtime = runtime; }
void system_update_data_access(const UiDataAccess *a) { if (!a->stage || !a->error) exit(24); add("access_failure"); }
/* O11 (1.4.5): the base layer job right after the runtime selection, with the start-up check's states. */
static int base_runtime = 99, base_template = 99;
void system_update_base_start(int runtime, int template_state) { add("base_start"); base_runtime = runtime; base_template = template_state; }
/* "Uruchom ponownie": LoadExec only after the screen (its teardown) returned. */
int system_update_restart_requested(void) { return restart_wanted; }
int app_update_restart(void) { add("restart"); ++restart_calls; return -1; }
void native_exit_home(void) { add("exit_home");printf("{\"order\":[%s]}\n",trace);exit(0); }   /* fork 0106: home=1 closes the app before the UI */
int psfwd_tile_refresh(const char *template_dir, unsigned *updated) { (void)template_dir; if (updated) *updated = 0; return 0; }
void ui_bridge_net_set_return(int from_runtime, const char *session, int has_exit, int exit_code)
{
    if (!from_runtime) exit(21);
    return_step = step++; add("set_return");
    snprintf(session_seen, sizeof(session_seen), "%s", session);
    return_has_exit = has_exit; return_exit = exit_code;
}
void ui_bridge_net_set_launch(uint32_t appid, int exit_after_game)
{
    launch_step = step++; add("set_launch");
    launch_appid = appid; launch_exit = exit_after_game;
}
void video_loading_start(void) { add("loading"); }
int video_show_screen(unsigned seconds, const char *build, int interactive)
{
    (void)seconds; (void)build;
    if (!interactive) exit(22);
    video_step = step++; add("video");
    snprintf(root_at_video, sizeof(root_at_video), "%s", app_paths_private_root());
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 5) return 2;
    lapy_mode = !strcmp(argv[4], "ok") || !strcmp(argv[4], "visible-only") ? 0 : !strcmp(argv[4], "data-hidden") ? 2 :
                !strcmp(argv[4], "reset") ? 3 : !strcmp(argv[4], "missing") ? 4 : !strcmp(argv[4], "timeout") ? 5 : 1;
    char mount[APP_PATHS_MAX]; snprintf(mount, sizeof(mount), "%s", argv[2]);
    char *leaf = strrchr(mount, '/'); if (!leaf) return 2; *leaf = 0;
    storage_targets_set_roots_for_test(mount, NULL, 0);
    if (!strcmp(argv[4], "visible-only")) storage_targets_set_open_fault_for_test(0, EACCES);
    if (getenv("STARTUP_RESUME")) resume_result = atoi(getenv("STARTUP_RESUME"));
    restart_wanted = getenv("STARTUP_RESTART") != NULL;
    app_paths_set_roots_for_test(argv[1], argv[2], NULL, NULL, argv[3]);
    char *app_argv[16] = {"eboot.bin"};
    int app_argc = 1;
    for (int i = 5; i < argc && app_argc < 15; ++i) app_argv[app_argc++] = argv[i];
    int rc = ps5steam_main(app_argc, app_argv);
    printf("{\"rc\":%d,\"order\":[%s],\"lapy_step\":%d,\"prepare_step\":%d,\"return_step\":%d,\"video_step\":%d,"
           "\"granted\":%d,\"helper\":\"%s\",\"root_at_video\":\"%s\",\"root_kind\":%d,\"session\":\"%s\",\"has_exit\":%d,\"exit\":%d,"
           "\"root_failed\":%d,\"resume_step\":%d,\"startup_resume\":%d,\"startup_runtime\":%d,\"restart_calls\":%d,\"launch_step\":%d,\"launch_appid\":%u,\"launch_exit\":%d,\"launch_bad\":%d,\"notification\":\"%s\",\"base_runtime\":%d,\"base_template\":%d}\n",
           rc, trace, lapy_step, prepare_step, return_step, video_step, prepare_granted, helper_seen, root_at_video,
           app_paths_root_kind(), session_seen, return_has_exit, return_exit, root_failed, resume_step, startup_resume, startup_runtime, restart_calls, launch_step, launch_appid, launch_exit, launch_bad, notified, base_runtime, base_template);
    return 0;
}
