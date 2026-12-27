/*
 * Module(platform): Payload entry point: start-up order, stores, workers and the frame loop | Punkt wejścia payloadu: kolejność startu, magazyny, wątki i pętla klatek
 * PS5 PC Game Launcher (formerly PS5Steam) payload entry point.
 * Notification ABI follows ps5-payload-sdk's hello_world example:
 * Copyright (C) 2023 John Tornblom, GPL-3.0-or-later.
 * See THIRD_PARTY.md and LICENSE.
 */
#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "build_info.h"
#include "app_version.h"
#include "diagnostics.h"
#if PS5PCGL_SCREEN_ENABLED
#include "memory_budget.h"
#include "video_ps5.h"
#include "input_keyboard.h"
#endif
#if PS5PCGL_SCREEN_ENABLED && PS5PCGL_INTERACTIVE
#include "app_paths.h"
#if PS5PCGL_STEAM_ONLINE
#include "steam_online_app.h"
#endif
#include "app_update.h"
#include "download_manager.h"
#include "i18n_store.h"
#include "issue_report.h"
#include "storage_targets.h"
#include "runtime_launch.h"
#include "runtime_prospero.h"
#include "runtime_fetch.h"
#include "system_update.h"
#include "psfwd_tile.h"
#include "ui_bridge.h"
#endif
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
#include "net_platform.h"
#include <unistd.h>
#include <time.h>
#include "lapy_client.h"
#endif

typedef struct {
    char reserved[45];
    char message[3075];
} notification_request;

int sceKernelSendNotificationRequest(int, notification_request *, size_t, int);

#if PS5PCGL_SCREEN_ENABLED && PS5PCGL_INTERACTIVE
/* Start-up order (docs/DOWNLOADS.md section 2), single-threaded, before any
 * store or worker exists:
 * 1. native app only: Lapy /data grant (helper <app0>/lapy.elf; an existing
 *    grant is reused without the helper);
 * 2. download_prepare_root: item 67 rename (/data/ps5steam ->
 *    /data/ps5pcgamelauncher, docs/REBRAND.md), private root selection,
 *    /download0 -> /data migration after a grant, root folder 0700. Without a
 *    grant the root stays /download0/ps5steam exactly as before;
 *    then app_update_resume_on_start finishes or undoes an app update swap a power cut interrupted (docs/NIGHT_PLAN_2026-12-13.md
 *    row 1b; runtime.stage 1130 + APP_UPDATE_RESUME_*, runtime.failed 1130 with -result);
 * 3. return arguments of the patched runtime (from=prospero-win session=...)
 *    for the session result; the bridge's worker runs runtime_launch_recover;
 * 4. a launch asked by our own arguments (psfwd Home tile: "--launch
 *    steam:<appid> --exit-after-game"); the bridge starts it once the
 *    account is ready. A malformed --launch is only reported (runtime.failed
 *    850) and the app starts normally.
 * Failures only degrade: the stores report their own errors on screen. */
/* Returns 1 when both data folders exist (item 67 conflict: shown in the start notification). */
#if defined(PS5PCGL_LOADEXEC_PROBE) && PS5PCGL_LOADEXEC_PROBE
void native_loadexec_probe(int argc, char **argv);
#endif
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
void native_exit_home(void);
#endif
static int prepare_data_root(int argc, char **argv, UiDataAccess *access)
{
    int granted = 0;
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
    kbd_preload();   /* before the grant: afterwards the console refuses the keyboard module (docs/TEXT_INPUT.md) */
    char helper[APP_PATHS_MAX];
    if (app_paths_app0(helper, sizeof(helper))) snprintf(helper, sizeof(helper), "/app0");
    size_t used = strlen(helper);
    access->key = I18N_STATE_STORAGE_CHECK_ACCESS;
    if (used + sizeof("/lapy.elf") <= sizeof(helper)) {
        memcpy(helper + used, "/lapy.elf", sizeof("/lapy.elf"));
        LapyResult grant;
        memset(&grant, 0, sizeof(grant));
        int rc = lapy_grant_data(local_net_default(), lapy_native_host(), helper, LAPY_DATA_WAIT_MS, &grant);
        if (rc) {
            access->stage = grant.failure_stage ? grant.failure_stage : 201;
            access->error = grant.helper_errno ? grant.helper_errno : errno;
            if (access->stage == 201 && grant.status == UINT32_MAX && access->error != EPROTO)
                access->key = I18N_STATE_STORAGE_NO_REPLY;
        } else if (!grant.data_after || storage_data_access()) {
            /* A visible mount can still deny the app access. Keep the legacy store in that case. */
            access->stage = 203;
            access->error = grant.data_after ? errno : EACCES;
            diag_emit(DIAG_RUNTIME_FAILED, 203, access->error);
        } else granted = 1;
    } else {
        access->stage = 200;
        access->error = ENAMETOOLONG;
        diag_emit(DIAG_RUNTIME_FAILED, 200, access->error);
    }
    if (!granted) {
        uint32_t fw = issue_report_system_firmware();
        if (!issue_report_firmware_text(fw, access->firmware) && (fw >> 16) > 0x1442u)
            access->key = I18N_STATE_STORAGE_UNSUPPORTED_FW;
        else if (access->stage == 200) access->key = I18N_STATE_STORAGE_HELPER_FILE;
    }
#endif
    AppPathsReport report;
    memset(&report, 0, sizeof(report));
    if (download_prepare_root(granted, &report) < 0) diag_emit(DIAG_RUNTIME_FAILED, 101, errno);
    int resumed = app_update_resume_on_start();   /* before any worker; nothing to do without a /data root */
    if (resumed < 0) diag_emit(DIAG_RUNTIME_FAILED, 1130, -resumed);
    else if (resumed) diag_emit(DIAG_RUNTIME_STAGE, 1130 + resumed, 0);
    RuntimeReturnArgs back;
    memset(&back, 0, sizeof(back));
    int returned = runtime_launch_parse_return(argc, argv, &back) == 1;
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP && !PS5PCGL_GPU_PROBE && !PS5PCGL_LOADEXEC_PROBE
    /* Migration and update recovery must precede the language, renderer and assets.
     * A tile return exits to Home without opening the display. */
    if (!returned || !back.home) video_loading_start();
#endif
    /* The runtime download's recovery (a swap of pw-<version> a power cut interrupted: .old-* / journal, when it gets the install
     * lock) runs before the selection, so the generation it leaves is the one selected. Both results reach Ustawienia. */
    RuntimeFetchStatus fetched;
    memset(&fetched, 0, sizeof(fetched));
    int runtime_state = runtime_fetch_status(RUNTIME_FETCH_QUICK, &fetched);
    system_update_startup(resumed, runtime_state);   /* a failed resume blocks games; an older program asks for a restart */
    if (access->stage) system_update_data_access(access);
    (void)runtime_launch_init();   /* R2: select package and migrate Wine data before any worker */
    system_update_base_start(runtime_state, fetched.template_state);   /* O11: the checked template's Wine base, before any Play */
    if (granted) (void)psfwd_tile_refresh(NULL, NULL);   /* existing Home tiles get the current forwarder program */
    int conflict = report.rebrand.state == APP_REBRAND_CONFLICT;
#if defined(PS5PCGL_LOADEXEC_PROBE) && PS5PCGL_LOADEXEC_PROBE
    if (granted) native_loadexec_probe(argc, argv);   /* docs/research/RUNTIME_PRIVATE.md R1, test build only */
#endif
#if PS5PCGL_STEAM_ONLINE
    if(!conflict)online_startup(); /* also before a Home tile exits without opening the UI */
#endif
    if (returned) {
        /* A game a Home tile started (fork 0106): close at once, as the old separate runtime title left the app closed;
         * the journal still says LAUNCHED, so the next start reads the session's log (runtime_launch_recover). */
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
        if (back.home
#if PS5PCGL_STEAM_ONLINE
            && !online_warning()
#endif
        ) {diag_emit(DIAG_RUNTIME_STAGE, 605, 0); native_exit_home();}
#endif
        ui_bridge_net_set_return(back.from_runtime, back.session, back.has_exit, back.exit_code);
    }
    memset(&back, 0, sizeof(back));
    RuntimeAppArgs launch;
    memset(&launch, 0, sizeof(launch));
    int asked = runtime_launch_parse_app_args(argc, argv, &launch);
    if (asked == 1) ui_bridge_net_set_launch(launch.appid, launch.exit_after_game);
    else if (asked < 0) diag_emit(DIAG_RUNTIME_FAILED, 850, EINVAL);
    return conflict;
}
#endif

int main(int argc, char **argv)
{
    notification_request request = {0};
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
    int net_result=np_init();
#endif
    diag_init(PS5PCGL_BUILD_ID, PS5PCGL_SDK_VERSION,
              PS5PCGL_LOG_HOST, PS5PCGL_LOG_PORT);
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
    diag_emit(net_result ? DIAG_NET_INIT_FAILED : DIAG_NET_INITIALIZED,net_result,0);
#endif

#if PS5PCGL_SCREEN_ENABLED
    /* Managed budget from the title's free flexible memory, before any managed allocation. */
    (void)memory_budget_probe(NULL);
#endif
    if (PS5PCGL_DIAG_SELFTEST) {
        diag_emit(DIAG_SELFTEST_WARNING, 0, 0);
        diag_emit(DIAG_SELFTEST_ERROR, -1, 22);
    }
    const char *second = "";   /* second line of the notification, language of ui-lang.txt */
#if PS5PCGL_SCREEN_ENABLED && PS5PCGL_INTERACTIVE
    UiDataAccess access = {0};
    char problem[192];
    if (prepare_data_root(argc, argv, &access) || access.stage) {
        /* Resolve the notification language even in builds without the early frame. */
        I18nStartup language;
        memset(&language, 0, sizeof(language));
        (void)i18n_store_startup(app_paths_private_root(), i18n_store_system_language(), &language);
        int lang = strcmp(i18n_language(), "pl") ? I18N_LANG_EN : I18N_LANG_PL;
        if (access.stage) {
            ui_data_access_text(&access, lang, problem, sizeof(problem));
            second = problem;
        } else second = i18n_builtin_text(lang, I18N_MOD_STARTUP_DATA_CONFLICT);
    }
#else
    (void)argc; (void)argv;
#endif

    /* The notification shows the name, version and the private runtime when one was selected (2026-12-13). Tools
     * still find the fixed marker "PS5 PC Game Launcher: ELF dziala! Build" in the ELF (scripts/ps5.py), never on screen. */
    static volatile const char marker[] = "PS5 PC Game Launcher: ELF dziala! Build " PS5PCGL_BUILD_ID;
    (void)marker[0];
#if PS5PCGL_SCREEN_ENABLED && PS5PCGL_INTERACTIVE
    const char *runtime = app_paths_private_runtime() ? "\nRuntime " PS5PCGL_PRIVATE_RUNTIME_VERSION : "";
#else
    const char *runtime = "";   /* headless payload: no runtime selection */
#endif
    snprintf(request.message, sizeof(request.message),
             "PS5 PC Game Launcher v%s%s%s%s", PS5PCGL_VERSION, runtime, second[0] ? "\n" : "", second);
    int result = sceKernelSendNotificationRequest(0, &request, sizeof(request), 0);

    diag_emit(result == 0 ? DIAG_NOTIFICATION_OK : DIAG_NOTIFICATION_FAILED,
              result, 0);
    int exit_code = result == 0 ? 0 : 1;
#if PS5PCGL_SCREEN_ENABLED
    if (video_show_screen(PS5PCGL_SCREEN_SECONDS, PS5PCGL_BUILD_ID, PS5PCGL_INTERACTIVE) != 0)
        exit_code = 1;
#if PS5PCGL_INTERACTIVE
    /* "Uruchom ponownie" (app update / runtime, system_update.c): the frame loop ended and its teardown stopped every worker
     * (bridge, downloads, settings, accounts, the update worker); only now the new program replaces this one. Returns on failure. */
    if (system_update_restart_requested()) { diag_emit(DIAG_RUNTIME_STAGE, 1108, 1); (void)app_update_restart(); exit_code = 1; }
#endif
#endif
    diag_finish(exit_code);
    return exit_code;
}
