/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Harness of src/system_update.c (tests/test_system_update.py): runtime_fetch_*, app_update_* and diagnostics are fakes driven
 * by the scenario; the real worker thread runs. Exit 0 = every check passed. */
#include "system_update.h"
#include "app_update.h"
#include "steam_online_app.h"
#include "app_paths.h"
#include "diagnostics.h"
#include "runtime_fetch.h"
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(cond, code) do { if (!(cond)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #cond); return code; } } while (0)

/* ---- fakes ---- */
static atomic_int valve_gate,valve_calls,valve_error,valve_busy,valve_result,repair_gone;
int game_online_exclusive(int acquire){return atomic_exchange(&valve_busy,acquire);}
int online_parent(char *path,size_t cap,int create){(void)create;snprintf(path,cap,"private");return 0;}
int app_paths_app0(char *out,size_t cap){snprintf(out,cap,"pkg");return 0;}
int so_client_query(const char *root,int action,SoOffer *o,atomic_int *stop)
{
    (void)root;(void)stop;atomic_fetch_add(&valve_calls,1);
    *o=(SoOffer){.installed="1",.package={.version="2",.size=100},.untested=1,.available=action==SO_QUERY_MANUAL||action==SO_QUERY_START};
    if(action==SO_QUERY_MANUAL&&atomic_load(&repair_gone)){
        strcpy(o->package.version,"3");o->repair=o->failed_before=1;
    }
    if(action==SO_QUERY_LOCAL){
        int result=atomic_exchange(&valve_result,0);
        o->restored=result==1;o->load_failed=result==3;
        o->incompatible=o->fallback=result==2;o->repair=result==4;o->available=o->fallback||o->repair;
    }
    return atomic_load(&valve_error);
}
int so_client_apply(const char *root,const char *hosts,const SoOffer *o,atomic_int *stop,SoProgress cb,void *ctx,
                    void (*commit)(void),SoClient *result)
{
    if(strcmp(root,"private")||strcmp(hosts,"pkg/steam-online")||strcmp(o->package.version,"2"))return SO_IO;
    if(o->repair){atomic_store(&repair_gone,1);return SO_PACKAGE_GONE;}
    if(!o->exclusive||o->exclusive(1))return SO_CONFLICT;
    o->exclusive(0);
    cb(ctx,50,100);
    while(atomic_load(&valve_gate)==1&&!atomic_load(stop))usleep(1000);
    commit();if(atomic_load(stop))return SO_CANCEL;
    if(o->exclusive(1))return SO_CONFLICT;
    o->exclusive(0);
    cb(ctx,100,100);
    while(atomic_load(&valve_gate)==2)usleep(1000);
    strcpy(result->version,o->package.version);return atomic_load(&valve_error);
}
static const RuntimeFetchPin pin = {"0.2.0-ps5steam.36", "z.zip", "", "", "", "", 374019138ull, 1098088376ull, 2487u, 2475u,
                                   "t.zip", "", "1f0c53d3aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", 136936308ull, 382372968ull, 1933u, 1932u, NULL};
const RuntimeFetchPin *runtime_fetch_pin(void) { return &pin; }
static unsigned status_mode;
static int status_rc = RUNTIME_FETCH_STATE_MISSING, status_template = RUNTIME_FETCH_STATE_OK; static atomic_int status_gate;
int runtime_fetch_status(unsigned mode, RuntimeFetchStatus *out)
{
    status_mode = mode; memset(out, 0, sizeof(*out)); if (status_rc >= 0) out->state = status_rc; out->template_state = status_template;
    while (atomic_load(&status_gate)) usleep(1000);   /* the recovery writes: never detached */
    return status_rc;
}
/* 1.4.2: what a job would fetch (the template alone when only it is missing). */
static uint64_t need_zip = 374019138ull, need_unpacked = 1098088376ull;
static int auto_error;
int runtime_fetch_auto_error(void) { return auto_error; }
void runtime_fetch_needed(uint64_t *download, uint64_t *unpacked) { *download = need_zip; *unpacked = need_unpacked; }
static unsigned run_parts;
static atomic_int gate;                 /* 1: the fake job waits until released (or cancelled while it may be) */
static int run_rc, run_http, run_calls, run_downloaded = 1, run_stage = RUNTIME_FETCH_STAGE_DOWNLOAD, run_deaf, run_early; static unsigned run_flags;
/* Like runtime_fetch_run: cancel honoured before the commit; the STAGE_COMMIT callback, then one read of the flag (the
 * handshake), then the commit ignores it. run_deaf: a download that does not look at the flag (it reaches the commit). */
int runtime_fetch_run(const RuntimeFetchJob *job, RuntimeFetchReport *report)
{
    ++run_calls; run_flags = job->flags; memset(report, 0, sizeof(*report));
    job->stage(job->ctx, run_stage); if (job->part) job->part(job->ctx, RUNTIME_FETCH_PART_TEMPLATE); job->progress(job->ctx, 50, 200);   /* 1.4.3: the part */
    while (atomic_load(&gate)) {
        if (run_stage < RUNTIME_FETCH_STAGE_COMMIT && !run_deaf && atomic_load(job->cancel)) { report->stage = run_stage; return RELEASE_FETCH_E_CANCELLED; }
        usleep(1000);
    }
    if (run_early && run_rc) { report->stage = run_stage; report->error = run_rc; return run_rc; }   /* failed before its commit */
    if (run_stage < RUNTIME_FETCH_STAGE_COMMIT) {
        if (atomic_load(job->cancel)) { report->stage = run_stage; return RELEASE_FETCH_E_CANCELLED; }
        job->stage(job->ctx, RUNTIME_FETCH_STAGE_COMMIT);
        if (atomic_load(job->cancel)) { report->stage = RUNTIME_FETCH_STAGE_COMMIT; return RELEASE_FETCH_E_CANCELLED; }
    }
    report->stage = run_rc ? RUNTIME_FETCH_STAGE_COMMIT : RUNTIME_FETCH_STAGE_DONE; report->error = run_rc; report->http_status = run_http;
    report->downloaded = run_downloaded; report->parts = run_rc ? 0u : run_parts;
    return run_rc;
}
static int check_rc; static AppUpdateInfo check_info; static int check_calls, check_channel, check_force; static atomic_int check_gate;
int app_update_check(int channel, int force, AppUpdateInfo *info)
{
    ++check_calls; check_channel = channel; check_force = force; *info = check_info;
    while (atomic_load(&check_gate)) usleep(1000);   /* a slow API answer (no cancel flag) */
    return check_rc;
}
static int install_rc, rollback_rc, install_calls, rollback_calls, install_stage = APP_UPDATE_STAGE_DOWNLOAD; static char prev[16] = "";
int app_update_install(const AppUpdateInfo *info, atomic_int *cancel, AppUpdateProgress progress, void *ctx)
{
    ++install_calls; if (strcmp(info->version, check_info.version)) return APP_UPDATE_E_ARG;
    progress(ctx, install_stage, 1, 4);
    if (install_stage == APP_UPDATE_STAGE_SWAP && atomic_load(cancel)) return APP_UPDATE_E_CANCELLED;   /* the handshake read */
    while (atomic_load(&gate)) { if (atomic_load(cancel) && install_stage < APP_UPDATE_STAGE_SWAP) return APP_UPDATE_E_CANCELLED; usleep(1000); }
    if (!install_rc) snprintf(prev, sizeof(prev), "1.2.21");
    return install_rc;
}
int app_update_rollback(atomic_int *cancel, AppUpdateProgress progress, void *ctx)
{
    ++rollback_calls; progress(ctx, APP_UPDATE_STAGE_ROLLBACK, 1, 2);
    while (atomic_load(&gate)) { if (atomic_load(cancel)) return APP_UPDATE_E_CANCELLED; usleep(1000); }
    if (!rollback_rc) snprintf(prev, sizeof(prev), "1.3.1");
    return rollback_rc;
}
int app_update_prev_version(char out[16]) { if (!prev[0]) return 1; snprintf(out, 16, "%s", prev); return 0; }
static uint32_t folder_version = 0; static int folder_known = 0, resume_failures = 0, detached_calls = 0;
int app_update_folder_read(uint32_t *v) { if (!folder_known) return -1; *v = folder_version; return 0; }
void app_update_detached(void) { ++detached_calls; }
int app_update_resume_failures(void) { return resume_failures; }
int app_update_parse_version(const char *text, uint32_t *packed) { (void)text; *packed = 1003000u; return 0; }   /* this program: 1.3.0 */
void app_update_format_version(uint32_t packed, char out[16]) { snprintf(out, 16, "%u.%u.%u", packed / 1000000u, packed / 1000u % 1000u, packed % 1000u); }
/* O11: the background base layer job (runtime_prospero.c) - counted, never run here. */
static atomic_int base_starts, base_cancels, base_stops, base_waits, base_seq, base_start_at, base_stop_at, base_gate, base_entered, base_bad_args;
int runtime_base_background_start(const char *runtime_dir, const char *version, const char *sha)
{
    if (runtime_dir || !version || strcmp(version, pin.version) || !sha || strcmp(sha, pin.template_manifest_sha256)) atomic_fetch_add(&base_bad_args, 1);
    atomic_store(&base_entered, 1);
    while (atomic_load(&base_gate)) usleep(1000);   /* the exact hand-off of the start-up job (review finding 5) */
    atomic_fetch_add(&base_starts, 1); atomic_store(&base_start_at, atomic_fetch_add(&base_seq, 1) + 1); return 0;
}
void runtime_base_background_cancel(void) { atomic_fetch_add(&base_cancels, 1); }
void runtime_base_background_wait(void) { atomic_fetch_add(&base_waits, 1); }
void runtime_base_background_stop(void) { atomic_fetch_add(&base_stops, 1); atomic_store(&base_stop_at, atomic_fetch_add(&base_seq, 1) + 1); }
static AppUpdateStatus last;
void app_update_last_status(AppUpdateStatus *out) { *out = last; }
static int diag_codes[256]; static unsigned diag_count; static pthread_mutex_t diag_lock = PTHREAD_MUTEX_INITIALIZER;
void diag_emit(diag_event event, int result, int error)
{ (void)error; pthread_mutex_lock(&diag_lock); if (diag_count < 256) diag_codes[diag_count++] = (event == DIAG_RUNTIME_FAILED ? -1 : 1) * result; pthread_mutex_unlock(&diag_lock); }
static int emitted(int code)
{ int hit = 0; pthread_mutex_lock(&diag_lock); for (unsigned i = 0; i < diag_count; ++i) if (diag_codes[i] == code) hit = 1; pthread_mutex_unlock(&diag_lock); return hit; }
static void diag_clear(void) { pthread_mutex_lock(&diag_lock); diag_count = 0; pthread_mutex_unlock(&diag_lock); }

static UiSysUpdate wait_idle(void)
{
    UiSysUpdate s;
    for (int i = 0; i < 5000; ++i) { system_update_status(&s); if (!s.busy) break; usleep(1000); }
    return s;
}
static UiSysUpdate wait_done(uint64_t done)
{
    UiSysUpdate s;
    for (int i = 0; i < 2000; ++i) { system_update_status(&s); if (s.rt_done == done || s.up_done == done) break; usleep(1000); }
    return s;
}
static void *release_later(void *arg) { atomic_int *g = arg; usleep(200000); atomic_store(g, 0); return NULL; }
static UiSysUpdate start_check_found(void)
{
    check_rc = 0; UiSysUpdate s;
    if (system_update_command(UI_SYS_CMD(UI_SYS_CMD_CHECK, 0))) memset(&s, 0, sizeof(s));
    return wait_idle();
}

int main(void)
{
    UiSysUpdate s;
    system_update_status(&s);
    CHECK(s.feature == UI_FEATURE_READY && !s.busy && s.rt_zip == 374019138ull && s.rt_unpacked == 1098088376ull &&
          !strcmp(s.rt_version, "0.2.0-ps5steam.36") && s.rt_state == UI_RTF_UNKNOWN && s.up_state == UI_UPD_IDLE && !s.restart_pending, 1);
    /* bad commands */
    CHECK(system_update_command(0) == -1 && errno == EINVAL, 2);
    CHECK(system_update_command(UI_SYS_CMD_COUNT) == -1 && errno == EINVAL, 3);
    CHECK(system_update_command(UI_SYS_CMD(UI_SYS_CMD_CHECK, 2)) == -1 && errno == EINVAL, 4);
    CHECK(system_update_command(UI_SYS_CMD(UI_SYS_CMD_CHECK, 0) | 5u << 16) == -1 && errno == EINVAL, 5);
    CHECK(system_update_command(UI_SYS_CMD_INSTALL) == -1 && errno == EINVAL, 6);                 /* only system_update_install */
    CHECK(system_update_command(UI_SYS_CMD_CANCEL) == -1 && errno == ENOENT, 7);
    char sha[65]; snprintf(sha, sizeof(sha), "%064d", 7);
    CHECK(system_update_install("1.3.1", sha) == -1 && errno == ENOENT && !install_calls, 8);   /* nothing found */
    CHECK(system_update_install("1.3.1", "abc") == -1 && errno == EINVAL, 80);
    CHECK(system_update_command(UI_SYS_CMD_ROLLBACK) == -1 && errno == ENOENT && !rollback_calls, 9);   /* no backup */
    /* start-up: the runtime is missing, no backup, an update with notes (cut at a UTF-8 boundary) on the test channel */
    check_rc = 0; snprintf(check_info.version, sizeof(check_info.version), "1.3.1"); snprintf(check_info.current, sizeof(check_info.current), "1.3.0");
    memcpy(check_info.sha256, sha, 65); check_info.prerelease = 1;
    memset(check_info.notes, 'a', UI_UPD_NOTES_BYTES - 2); memcpy(check_info.notes + UI_UPD_NOTES_BYTES - 2, "\xc5\x82xyz", 6);
    CHECK(system_update_command(UI_SYS_CMD(UI_SYS_CMD_STARTUP, 1)) == 0, 10);
    s = wait_idle();
    CHECK(s.rt_state == UI_RTF_MISSING && s.up_state == UI_UPD_AVAILABLE && !strcmp(s.up_version, "1.3.1") && !strcmp(s.up_sha256, sha) &&
          !strcmp(s.up_current, "1.3.0") && s.up_found_seq == 1 && !s.up_prev[0] && check_channel == 1 && check_force == 0, 12);
    CHECK(strlen(s.notes) == UI_UPD_NOTES_BYTES - 2 && s.notes[UI_UPD_NOTES_BYTES - 3] == 'a', 13);   /* the 2-byte letter did not fit */
    CHECK(status_mode == RUNTIME_FETCH_STARTUP && emitted(1101) && emitted(1120), 14);
    CHECK(atomic_load(&base_starts) == 1, 15);   /* O11: the start-up check starts the base layer job */
    /* the runtime download: progress, one job at a time, cancellable before its commit; installed: a restart is needed */
    atomic_store(&gate, 1);
    CHECK(system_update_command(UI_SYS_CMD_RUNTIME) == 0, 20);
    s = wait_done(50);
    CHECK(s.busy && s.job == UI_SYS_CMD_RUNTIME && s.rt_state == UI_RTF_RUNNING && s.rt_stage == RUNTIME_FETCH_STAGE_DOWNLOAD && s.rt_total == 200 && s.can_cancel, 21);
    CHECK(s.rt_part == RUNTIME_FETCH_PART_TEMPLATE, 210);   /* 1.4.3: the part the bytes belong to (top bar: "Windows template") */
    CHECK(system_update_command(UI_SYS_CMD_CHECK) == -1 && errno == EBUSY, 22);
    CHECK(system_update_command(UI_SYS_CMD_RESTART) == -1 && errno == EBUSY && !system_update_restart_requested(), 23);
    atomic_store(&gate, 0);
    s = wait_idle();
    CHECK(s.rt_state == UI_RTF_OK && s.restart_pending == UI_RESTART_RUNTIME && s.restart_seq == 1 && !s.job && run_flags == 0 && emitted(1105) && emitted(1125), 24);
    CHECK(!s.rt_part && !s.rt_done && !s.rt_total, 240);   /* the job's end leaves no part behind */
    CHECK(atomic_load(&base_starts) == 2 && atomic_load(&base_waits) == 1, 242);   /* O11: a job that ended well starts it again; it waited first */
    CHECK(s.rt_end_seq == 1 && s.rt_end_state == UI_RTF_OK && !s.rt_end_recover && !s.rt_end_error, 241);   /* 1.4.3 review: its own end */
    /* a repair that found nothing to download: no new restart reason */
    run_downloaded = 0; CHECK(system_update_command(UI_SYS_CMD_REPAIR) == 0, 25); s = wait_idle(); run_downloaded = 1;
    CHECK(s.rt_state == UI_RTF_OK && s.restart_seq == 1 && run_flags == RUNTIME_FETCH_REPAIR, 26);
    /* 1.4.2: only the template was missing: the sizes shown are the template's, and installing it alone asks no restart */
    need_zip = 136936308ull; need_unpacked = 382372968ull; status_rc = RUNTIME_FETCH_STATE_CORRUPT;
    CHECK(system_update_command(UI_SYS_CMD_RUNTIME_STATUS) == 0, 260); s = wait_idle();
    CHECK(status_mode == RUNTIME_FETCH_QUICK && s.rt_state == UI_RTF_CORRUPT && s.rt_zip == 136936308ull && s.rt_unpacked == 382372968ull, 261);
    need_zip = 374019138ull + 136936308ull; need_unpacked = 1098088376ull + 382372968ull; run_parts = RUNTIME_FETCH_PART_TEMPLATE;
    CHECK(system_update_command(UI_SYS_CMD_RUNTIME) == 0, 262); s = wait_idle();
    CHECK(s.rt_state == UI_RTF_OK && s.restart_seq == 1 && s.rt_zip == 374019138ull + 136936308ull, 263);
    run_parts = RUNTIME_FETCH_PART_RUNTIME | RUNTIME_FETCH_PART_TEMPLATE; status_rc = RUNTIME_FETCH_STATE_MISSING;
    need_zip = 374019138ull; need_unpacked = 1098088376ull;
    /* handshake 1: the commit point passed -> cancel refused (EPERM), the job finishes */
    atomic_store(&gate, 1); run_stage = RUNTIME_FETCH_STAGE_COMMIT;
    CHECK(system_update_command(UI_SYS_CMD_RUNTIME) == 0, 27);
    s = wait_done(50);
    CHECK(s.busy && !s.can_cancel && system_update_command(UI_SYS_CMD_CANCEL) == -1 && errno == EPERM, 28);
    atomic_store(&gate, 0); s = wait_idle(); run_stage = RUNTIME_FETCH_STAGE_DOWNLOAD;
    CHECK(s.rt_state == UI_RTF_OK && !s.cancelled_seq && s.restart_seq == 2, 29);
    /* handshake 2: a cancel accepted while the download did not look at the flag stops the job at its commit point */
    atomic_store(&gate, 1); run_deaf = 1;
    CHECK(system_update_command(UI_SYS_CMD_RUNTIME) == 0, 290);
    wait_done(50);
    CHECK(system_update_command(UI_SYS_CMD_CANCEL) == 0, 291);
    atomic_store(&gate, 0); s = wait_idle(); run_deaf = 0;
    CHECK(s.rt_state == UI_RTF_CANCELLED && s.cancelled_seq == 1 && s.restart_seq == 2, 292);
    int starts = atomic_load(&base_starts);
    /* cancel while downloading: the job's result says so (cancelled_seq), asked once */
    atomic_store(&gate, 1);
    CHECK(system_update_command(UI_SYS_CMD_RUNTIME) == 0, 30);
    wait_done(50);
    CHECK(system_update_command(UI_SYS_CMD_CANCEL) == 0, 31);
    system_update_status(&s); CHECK((s.cancelling && !s.can_cancel) || !s.busy, 32);
    CHECK(!s.busy || (system_update_command(UI_SYS_CMD_CANCEL) == -1 && (errno == EPERM || errno == ENOENT)), 320);
    s = wait_idle(); atomic_store(&gate, 0);
    CHECK(s.rt_state == UI_RTF_CANCELLED && s.rt_error_class == UI_SYSERR_CANCELLED && !s.cancelling && s.cancelled_seq == 2, 33);
    CHECK(s.rt_end_state == UI_RTF_CANCELLED && !s.rt_end_recover, 330);
    /* failures: classes and codes; one after the commit point asks for the restart (its recovery runs at start) */
    run_rc = RELEASE_FETCH_E_NET; CHECK(system_update_command(UI_SYS_CMD_RUNTIME) == 0, 40); s = wait_idle();
    CHECK(s.rt_state == UI_RTF_FAILED && s.rt_error == RELEASE_FETCH_E_NET && s.rt_error_class == UI_SYSERR_NETWORK && s.restart_seq == 3, 41);
    /* 1.4.3 review: past its commit - the restart is its recovery (the UI says the install failed, never "installed") */
    CHECK(s.rt_end_state == UI_RTF_FAILED && s.rt_end_error == RELEASE_FETCH_E_NET && s.rt_end_class == UI_SYSERR_NETWORK && s.rt_end_recover, 410);
    uint32_t ends = s.rt_end_seq;
    run_early = 1; CHECK(system_update_command(UI_SYS_CMD_RUNTIME) == 0, 411); s = wait_idle(); run_early = 0;
    CHECK(s.rt_end_seq == ends + 1 && s.rt_end_state == UI_RTF_FAILED && !s.rt_end_recover && s.restart_seq == 3, 412);   /* before it: no restart */
    run_rc = RELEASE_FETCH_E_HTTP; run_http = 429; CHECK(system_update_command(UI_SYS_CMD_RUNTIME) == 0, 42); s = wait_idle();
    CHECK(s.rt_error_class == UI_SYSERR_LIMIT, 43);
    CHECK(atomic_load(&base_starts) == starts, 44);   /* O11: cancelled or failed jobs start nothing (the launch path stays) */
    run_rc = RUNTIME_FETCH_E_VERIFY; run_http = 0; CHECK(system_update_command(UI_SYS_CMD_RUNTIME) == 0, 44); s = wait_idle();
    CHECK(s.rt_error_class == UI_SYSERR_CHECKSUM, 45);
    run_rc = RELEASE_FETCH_E_SPACE; CHECK(system_update_command(UI_SYS_CMD_RUNTIME) == 0, 46); s = wait_idle();
    CHECK(s.rt_error_class == UI_SYSERR_SPACE, 47);
    run_rc = RUNTIME_FETCH_E_BUSY; CHECK(system_update_command(UI_SYS_CMD_RUNTIME) == 0, 55); s = wait_idle();
    CHECK(s.rt_error_class == UI_SYSERR_BUSY, 56);
    run_rc = RUNTIME_FETCH_E_ROOT; CHECK(system_update_command(UI_SYS_CMD_RUNTIME) == 0, 48); s = wait_idle();
    CHECK(s.rt_error_class == UI_SYSERR_OTHER && s.rt_error == RUNTIME_FETCH_E_ROOT, 49);
    run_rc = 0;
    CHECK(system_update_error_class(1, APP_UPDATE_E_DOWNLOAD, RELEASE_FETCH_E_DIGEST, 0) == UI_SYSERR_CHECKSUM &&
          system_update_error_class(1, APP_UPDATE_E_RATE, 0, 0) == UI_SYSERR_LIMIT && system_update_error_class(1, APP_UPDATE_E_TITLE, 0, 0) == UI_SYSERR_OTHER &&
          system_update_error_class(1, APP_UPDATE_E_HTTP, 0, 403) == UI_SYSERR_LIMIT && system_update_error_class(0, 0, 0, 0) == UI_SYSERR_NONE, 50);
    status_rc = -1; CHECK(system_update_command(UI_SYS_CMD_RUNTIME_STATUS) == 0, 51); s = wait_idle();
    CHECK(s.rt_state == UI_RTF_UNAVAILABLE, 52);
    status_rc = RUNTIME_FETCH_STATE_OTHER; CHECK(system_update_command(UI_SYS_CMD_RUNTIME_STATUS) == 0, 53); s = wait_idle();
    CHECK(s.rt_state == UI_RTF_OTHER, 54);
    CHECK(s.rt_end_state == UI_RTF_FAILED && s.rt_end_error == RUNTIME_FETCH_E_ROOT && s.rt_end_class == UI_SYSERR_OTHER, 540);   /* a state check keeps the end */
    /* install: bound to version + SHA-256 the question showed; cancelled before the swap keeps it offered; then installed */
    char other[65]; memcpy(other, sha, 65); other[63] = '8';
    CHECK(system_update_install("1.3.1", other) == -1 && errno == ESTALE && !install_calls, 59);
    CHECK(system_update_install("1.3.10", sha) == -1 && errno == ESTALE && !install_calls, 590);
    atomic_store(&gate, 1);
    CHECK(system_update_install("1.3.1", sha) == 0, 60);
    s = wait_done(1);
    CHECK(s.up_state == UI_UPD_INSTALLING && s.up_stage == APP_UPDATE_STAGE_DOWNLOAD && s.up_total == 4 && s.can_cancel, 61);
    CHECK(system_update_command(UI_SYS_CMD_CANCEL) == 0, 62);
    s = wait_idle(); atomic_store(&gate, 0);
    CHECK(s.up_state == UI_UPD_AVAILABLE && s.cancelled_seq == 3 && !(s.restart_pending & UI_RESTART_APP), 63);
    CHECK(system_update_install("1.3.1", sha) == 0, 64); s = wait_idle();
    CHECK(s.up_state == UI_UPD_INSTALLED && (s.restart_pending & UI_RESTART_APP) && !strcmp(s.up_installed, "1.3.1") && !s.up_version[0] &&
          !strcmp(s.up_prev, "1.2.21") && install_calls == 2 && emitted(1122), 65);
    CHECK(system_update_install("1.3.1", sha) == -1 && errno == ENOENT, 66);   /* nothing to install again */
    /* a later check keeps the restart pending and the version installed (its own field) */
    uint32_t seq = s.restart_seq;
    check_rc = 1; CHECK(system_update_command(UI_SYS_CMD(UI_SYS_CMD_CHECK, 0)) == 0, 67); s = wait_idle();
    CHECK(s.up_state == UI_UPD_CURRENT && (s.restart_pending & UI_RESTART_APP) && s.restart_seq == seq && !strcmp(s.up_installed, "1.3.1"), 68);
    s = start_check_found(); CHECK(!strcmp(s.up_installed, "1.3.1") && !strcmp(s.up_version, "1.3.1"), 680);
    /* rollback: cancelled while it stages the backup -> the state before it, one cancel; then done; a failure */
    atomic_store(&gate, 1);
    CHECK(system_update_command(UI_SYS_CMD_ROLLBACK) == 0, 69);
    s = wait_done(1); CHECK(s.up_state == UI_UPD_ROLLING_BACK && s.can_cancel, 690);
    CHECK(system_update_command(UI_SYS_CMD_CANCEL) == 0, 691);
    s = wait_idle(); atomic_store(&gate, 0);
    CHECK(s.up_state == UI_UPD_AVAILABLE && s.cancelled_seq == 4, 692);
    CHECK(system_update_command(UI_SYS_CMD_ROLLBACK) == 0, 70); s = wait_idle();
    CHECK(s.up_state == UI_UPD_ROLLED_BACK && !strcmp(s.up_installed, "1.2.21") && !strcmp(s.up_prev, "1.3.1") && s.restart_seq == seq + 1 && emitted(1123), 71);
    rollback_rc = APP_UPDATE_E_IO; last.stage = APP_UPDATE_STAGE_SWAP; last.error = EIO;
    CHECK(system_update_command(UI_SYS_CMD_ROLLBACK) == 0, 72); s = wait_idle();
    CHECK(s.up_state == UI_UPD_JOB_FAILED && s.up_error == APP_UPDATE_E_IO && s.up_error_class == UI_SYSERR_OTHER && s.cancelled_seq == 4 &&
          emitted(-(1140 + UI_SYS_CMD_ROLLBACK)) && emitted(-1151) && !s.resume_error, 73);   /* before its commit: games not blocked */
    rollback_rc = 0;
    /* an install that fails after its commit point (the swap began): games blocked until the restart runs the resume */
    s = start_check_found(); install_stage = APP_UPDATE_STAGE_SWAP; install_rc = APP_UPDATE_E_IO;
    CHECK(system_update_install("1.3.1", sha) == 0, 74); s = wait_idle(); install_stage = APP_UPDATE_STAGE_DOWNLOAD; install_rc = 0;
    CHECK(s.up_state == UI_UPD_JOB_FAILED && s.resume_error == APP_UPDATE_E_IO && (s.restart_pending & UI_RESTART_RESUME) && ui_system_blocks_launch(&s), 75);
    /* checks: GitHub's limit; no /data root (legacy start): unavailable, not "code N"; one cooldown for forced checks */
    check_rc = APP_UPDATE_E_RATE; last.http = 403; last.error = 0;
    system_update_set_clock_for_test(1000000);
    CHECK(system_update_command(UI_SYS_CMD(UI_SYS_CMD_CHECK, 0)) == 0, 81); s = wait_idle();
    CHECK(s.up_state == UI_UPD_FAILED && s.up_error_class == UI_SYSERR_LIMIT && s.up_http == 403 && check_force == 1 && check_channel == 0 && !s.up_version[0], 82);
    system_update_set_clock_for_test(1000000 + SYSTEM_UPDATE_RECHECK_MS - 1);
    CHECK(system_update_command(UI_SYS_CMD(UI_SYS_CMD_CHECK, 0)) == 0, 83); s = wait_idle();
    CHECK(check_force == 0, 84);   /* sooner than the cooldown: a plain check (cache / app_update's own block) */
    system_update_set_clock_for_test(1000000 + 2 * SYSTEM_UPDATE_RECHECK_MS);
    check_rc = APP_UPDATE_E_ROOT; last.http = 0;
    CHECK(system_update_command(UI_SYS_CMD(UI_SYS_CMD_CHECK, 0)) == 0, 85); s = wait_idle();
    CHECK(check_force == 1 && s.up_state == UI_UPD_UNAVAILABLE && !s.up_error_class, 86);
    system_update_set_clock_for_test(0);
    /* restart: only marked (the teardown follows); nothing new starts afterwards */
    CHECK(system_update_command(UI_SYS_CMD_RESTART) == 0 && system_update_restart_requested(), 87);
    system_update_status(&s); CHECK(s.restart_requested, 88);
    CHECK(system_update_command(UI_SYS_CMD(UI_SYS_CMD_CHECK, 0)) == -1 && errno == EBUSY && system_update_install("1.3.1", sha) == -1, 89);
    /* start-up: a real resume failure blocks games (restart offered); from the second start in a row it no longer blocks; leftovers
     * only (CLEANUP) never block; the version on the disk (param.json) against this program's, older ones too, every start */
    system_update_reset_for_test();
    system_update_startup(0, -1);
    system_update_data_access(&(UiDataAccess){201, I18N_STATE_STORAGE_NO_REPLY, 54, "14.42"});
    system_update_status(&s);
    CHECK(s.up_state == UI_UPD_UNAVAILABLE && s.rt_state == UI_RTF_UNAVAILABLE &&
          s.data_access.stage == 201 && s.data_access.error == 54 && !strcmp(s.data_access.firmware, "14.42"), 911);
    system_update_reset_for_test();
    resume_failures = 1; system_update_startup(APP_UPDATE_E_JOURNAL, RUNTIME_FETCH_STATE_OK);
    system_update_status(&s);
    CHECK(s.resume_error == APP_UPDATE_E_JOURNAL && (s.restart_pending & UI_RESTART_RESUME) && s.restart_seq == 1 && s.rt_state == UI_RTF_OK &&
          ui_system_blocks_launch(&s), 90);
    system_update_reset_for_test();
    resume_failures = 2; diag_clear(); system_update_startup(APP_UPDATE_E_JOURNAL, -1);
    system_update_status(&s);
    CHECK(s.resume_error == APP_UPDATE_E_JOURNAL && !s.restart_pending && !ui_system_blocks_launch(&s) && s.rt_state == UI_RTF_UNAVAILABLE && emitted(1135), 91);
    system_update_reset_for_test();
    resume_failures = -1; system_update_startup(APP_UPDATE_E_JOURNAL, -1); system_update_status(&s);   /* not countable: never blocks */
    CHECK(s.resume_error == APP_UPDATE_E_JOURNAL && !ui_system_blocks_launch(&s), 910);
    resume_failures = 0;
    system_update_reset_for_test();
    diag_clear(); system_update_startup(APP_UPDATE_RESUME_CLEANUP, RUNTIME_FETCH_STATE_MISSING); system_update_status(&s);
    CHECK(!s.resume_error && !s.restart_pending && emitted(1134), 92);
    system_update_reset_for_test();
    folder_known = 1;
    folder_version = 1003001u; diag_clear(); system_update_startup(APP_UPDATE_RESUME_NOTHING, RUNTIME_FETCH_STATE_MISSING); system_update_status(&s);
    CHECK(!s.restart_pending && s.version_mismatch && !ui_system_blocks_launch(&s) && !strcmp(s.up_installed, "1.3.1") && emitted(1136), 93);   /* a deploy */
    system_update_reset_for_test();
    folder_version = 1003001u; system_update_startup(APP_UPDATE_RESUME_COMPLETED, RUNTIME_FETCH_STATE_MISSING); system_update_status(&s);
    CHECK(s.restart_pending == UI_RESTART_APP && s.up_state == UI_UPD_INSTALLED && !strcmp(s.up_installed, "1.3.1") && !s.version_mismatch, 930);
    system_update_reset_for_test();
    folder_version = 0; system_update_startup(APP_UPDATE_RESUME_COMPLETED, -1); system_update_status(&s);   /* 0.0.0 is a version */
    CHECK(s.restart_pending == UI_RESTART_APP && s.up_state == UI_UPD_ROLLED_BACK && !strcmp(s.up_installed, "0.0.0"), 931);
    system_update_reset_for_test();
    folder_version = 1002021u; system_update_startup(APP_UPDATE_RESUME_COMPLETED, -1); system_update_status(&s);
    CHECK(s.restart_pending == UI_RESTART_APP && s.up_state == UI_UPD_ROLLED_BACK && !strcmp(s.up_installed, "1.2.21"), 94);   /* older on disk */
    system_update_reset_for_test();
    folder_version = 1003000u; system_update_startup(APP_UPDATE_RESUME_COMPLETED, -1); system_update_status(&s);
    CHECK(!s.restart_pending, 95);
    system_update_reset_for_test();
    folder_known = 0; system_update_startup(APP_UPDATE_RESUME_COMPLETED, -1); system_update_status(&s); CHECK(!s.restart_pending && !s.version_mismatch, 96);
    system_update_reset_for_test(); check_rc = 1; run_rc = 0; run_http = 0; atomic_store(&base_starts, 2);
    /* 1.4.5 review (finding 1): a start-up check whose template failed queues nothing; a repair that ends well does */
    status_template = RUNTIME_FETCH_STATE_CORRUPT;
    CHECK(system_update_command(UI_SYS_CMD(UI_SYS_CMD_STARTUP, 0)) == 0, 243); s = wait_idle();
    CHECK(atomic_load(&base_starts) == 2, 244);
    status_template = RUNTIME_FETCH_STATE_OK;
    CHECK(system_update_command(UI_SYS_CMD_REPAIR) == 0, 245); s = wait_idle();
    CHECK(atomic_load(&base_starts) == 3 && !atomic_load(&base_bad_args), 246);
    system_update_base_start(-1, RUNTIME_FETCH_STATE_OK); system_update_base_start(0, RUNTIME_FETCH_STATE_CORRUPT);
    CHECK(atomic_load(&base_starts) == 3, 247);                        /* main.c: only with a checked template */
    system_update_base_start(0, RUNTIME_FETCH_STATE_OK); CHECK(atomic_load(&base_starts) == 4, 248);
    /* 1.4.3 review: Exit accepted - a runtime job before its commit is cancelled at once (the teardown only waits for it); past its
     * commit it is not (the exit waits for the install); nothing that writes: nothing to do */
    system_update_reset_for_test(); diag_clear();
    CHECK(system_update_exit() == 0 && !emitted(1127), 97);
    atomic_store(&gate, 1);
    CHECK(system_update_command(UI_SYS_CMD_RUNTIME) == 0, 970); wait_done(50);
    int cancels = atomic_load(&base_cancels);
    CHECK(system_update_exit() == 1 && emitted(1127), 971);
    CHECK(atomic_load(&base_cancels) == cancels + 1, 9710);   /* O11: Exit also stops the base layer job */
    system_update_status(&s); CHECK((s.cancelling && !s.can_cancel) || !s.busy, 972);
    s = wait_idle(); atomic_store(&gate, 0);
    CHECK(s.rt_state == UI_RTF_CANCELLED && s.rt_end_state == UI_RTF_CANCELLED && s.cancelled_seq == 1 && !s.restart_pending, 973);
    atomic_store(&gate, 1); run_stage = RUNTIME_FETCH_STAGE_COMMIT;
    CHECK(system_update_command(UI_SYS_CMD_RUNTIME) == 0, 974); s = wait_done(50);
    CHECK(s.busy && !s.can_cancel && system_update_exit() == -1, 975);
    atomic_store(&gate, 0); s = wait_idle(); run_stage = RUNTIME_FETCH_STAGE_DOWNLOAD;
    CHECK(s.rt_state == UI_RTF_OK && s.cancelled_seq == 1 && s.restart_pending == UI_RESTART_RUNTIME, 976);
    /* exit during a slow check (no cancel flag): bounded wait, then detached and silent from then on */
    system_update_reset_for_test(); system_update_set_stop_wait_for_test(50);
    check_rc = 1; atomic_store(&check_gate, 1);
    CHECK(system_update_command(UI_SYS_CMD(UI_SYS_CMD_CHECK, 0)) == 0, 100);
    usleep(20000); diag_clear();
    system_update_stop();
    CHECK(emitted(1126) && detached_calls == 1, 101);
    CHECK(atomic_load(&base_stops) >= 1, 1010);   /* O11: a detached check still stops the base layer job */
    diag_clear(); atomic_store(&check_gate, 0); s = wait_idle();
    CHECK(!s.busy && !emitted(1121), 102);   /* the detached worker no longer logs */
    /* exit during the runtime recovery of the start-up job: waited for (it writes), never detached */
    system_update_reset_for_test(); system_update_set_stop_wait_for_test(50);
    atomic_store(&status_gate, 1); check_rc = 1;
    CHECK(system_update_command(UI_SYS_CMD(UI_SYS_CMD_STARTUP, 0)) == 0, 105);
    usleep(20000); diag_clear();
    pthread_t helper; pthread_create(&helper, NULL, release_later, &status_gate);
    system_update_stop(); pthread_join(helper, NULL);
    system_update_status(&s);
    CHECK(!emitted(1126) && !s.busy && detached_calls == 1, 106);
    /* review finding 5: a stop while the start-up job is between its check and the base queue waits for it (no detach), and
     * the base job is stopped only after it was queued */
    system_update_reset_for_test(); system_update_set_stop_wait_for_test(50); check_rc = 1;
    atomic_store(&base_entered, 0); atomic_store(&base_gate, 1);
    CHECK(system_update_command(UI_SYS_CMD(UI_SYS_CMD_STARTUP, 0)) == 0, 1060);
    for (int i = 0; i < 2000 && !atomic_load(&base_entered); ++i) usleep(1000);
    CHECK(atomic_load(&base_entered), 1061);
    diag_clear(); pthread_create(&helper, NULL, release_later, &base_gate);
    system_update_stop(); pthread_join(helper, NULL);
    CHECK(!emitted(1126) && atomic_load(&base_start_at) < atomic_load(&base_stop_at), 1062);
    int stops = atomic_load(&base_stops);
    system_update_stop(); CHECK(atomic_load(&base_stops) == stops + 1, 107);   /* O11: no worker left: the base job is still joined */
    /* exit during the swap of an install: waited for to the end (no detach) */
    system_update_reset_for_test(); check_rc = 0;
    s = start_check_found(); CHECK(s.up_state == UI_UPD_AVAILABLE, 110);
    install_stage = APP_UPDATE_STAGE_SWAP; atomic_store(&gate, 1); diag_clear();
    CHECK(system_update_install("1.3.1", sha) == 0, 111);
    s = wait_done(1); CHECK(s.busy && !s.can_cancel && system_update_command(UI_SYS_CMD_CANCEL) == -1 && errno == EPERM, 112);
    pthread_create(&helper, NULL, release_later, &gate);
    system_update_stop(); pthread_join(helper, NULL);
    system_update_status(&s);
    CHECK(!emitted(1126) && !s.busy && s.up_state == UI_UPD_INSTALLED, 113);
    system_update_reset_for_test();
    /* Automatic runtime work has the same cancellation boundary. Even a delayed status cannot arm it again. */
    auto_error = RELEASE_FETCH_E_SPACE; system_update_startup(0, RUNTIME_FETCH_STATE_MISSING);
    system_update_status(&s); CHECK(s.rt_auto_error == UI_SYSERR_SPACE && system_update_command(UI_SYS_CMD_RUNTIME_AUTO) == -1, 120);
    auto_error = 0; system_update_startup(0, RUNTIME_FETCH_STATE_OTHER);
    CHECK(system_update_command(UI_SYS_CMD_RUNTIME_AUTO) == -1, 121);
    system_update_startup(0, RUNTIME_FETCH_STATE_MISSING);
    atomic_store(&gate, 1); run_stage = RUNTIME_FETCH_STAGE_DOWNLOAD;
    CHECK(!system_update_command(UI_SYS_CMD_RUNTIME_AUTO), 122);
    s = wait_done(50); CHECK(s.can_cancel && s.job == UI_SYS_CMD_RUNTIME_AUTO && run_flags == RUNTIME_FETCH_AUTO, 123);
    CHECK(!system_update_command(UI_SYS_CMD_CANCEL), 124);
    s = wait_idle(); atomic_store(&gate, 0); CHECK(s.rt_end_state == UI_RTF_CANCELLED && s.rt_end_seq == 1, 125);
    status_rc = RUNTIME_FETCH_STATE_MISSING; CHECK(!system_update_command(UI_SYS_CMD_RUNTIME_STATUS), 126);
    s = wait_idle(); CHECK(s.rt_state == UI_RTF_MISSING && system_update_command(UI_SYS_CMD_RUNTIME_AUTO) == -1, 127);
    system_update_reset_for_test();
    atomic_store(&valve_error,SO_NET);
    CHECK(!system_update_command(UI_SYS_CMD_VALVE_AUTO),130);
    s=wait_idle();CHECK(!s.valve.notice&&!s.valve.available&&s.valve.enabled,131);
    atomic_store(&valve_error,0);
    CHECK(!system_update_command(UI_SYS_CMD_VALVE_CHECK),132);s=wait_idle();
    CHECK(s.valve.available&&s.valve.untested&&s.valve.seq==1&&!strcmp(s.valve.version,"2"),133);
    CHECK(!system_update_command(UI_SYS_CMD_VALVE_CHECK),134);s=wait_idle();
    CHECK(s.valve.seq==2&&atomic_load(&valve_calls)==2,135);
    CHECK(system_update_command(UI_VALVE_DECISION(UI_SYS_CMD_VALVE_INSTALL,1))<0&&errno==ESTALE,136);
    atomic_store(&valve_gate,1);
    CHECK(!system_update_command(UI_VALVE_DECISION(UI_SYS_CMD_VALVE_INSTALL,2)),137);
    do{usleep(1000);system_update_status(&s);}while(s.busy&&s.valve.done!=50);
    CHECK(s.can_cancel&&s.valve.size==100&&ui_system_blocks_launch(&s)&&!atomic_load(&valve_busy),138);
    CHECK(system_update_command(UI_SYS_CMD_RUNTIME)<0&&errno==EBUSY,139);
    CHECK(!system_update_command(UI_SYS_CMD_CANCEL),140);
    s=wait_idle();CHECK(s.valve.notice==UI_NOTICE_CANCELLED&&!strcmp(s.valve.installed,"1"),141);
    CHECK(!system_update_command(UI_SYS_CMD_VALVE_CHECK),142);s=wait_idle();
    atomic_store(&valve_gate,2);
    CHECK(!system_update_command(UI_VALVE_DECISION(UI_SYS_CMD_VALVE_INSTALL,s.valve.seq)),143);
    do{usleep(1000);system_update_status(&s);}while(s.busy&&s.valve.done!=100);
    CHECK(!s.can_cancel&&system_update_command(UI_SYS_CMD_CANCEL)<0&&errno==EPERM,144);
    atomic_store(&valve_gate,0);s=wait_idle();
    CHECK(s.valve.notice==UI_NOTICE_VALVE_DONE&&!strcmp(s.valve.installed,"2"),145);
    CHECK(!system_update_command(UI_SYS_CMD_VALVE_CHECK),146);s=wait_idle();
    atomic_store(&valve_busy,1);
    CHECK(!system_update_command(UI_VALVE_DECISION(UI_SYS_CMD_VALVE_INSTALL,s.valve.seq)),147);
    s=wait_idle();CHECK(s.valve.notice==UI_NOTICE_BUSY,148);
    atomic_store(&valve_result,1);
    CHECK(!system_update_command(UI_SYS_CMD_VALVE_LOCAL),149);
    s=wait_idle();CHECK(s.valve.notice==UI_NOTICE_VALVE_RESTORED&&!s.valve.available,150);
    atomic_store(&valve_result,2);
    CHECK(!system_update_command(UI_SYS_CMD_VALVE_LOCAL),151);
    s=wait_idle();CHECK(s.valve.notice==UI_NOTICE_VALVE_INCOMPATIBLE&&s.valve.fallback&&s.valve.available,152);
    atomic_store(&valve_result,3);CHECK(!system_update_command(UI_SYS_CMD_VALVE_LOCAL),153);
    s=wait_idle();CHECK(s.valve.notice==UI_NOTICE_VALVE_LOAD_FAILED,154);
    atomic_store(&valve_result,4);CHECK(!system_update_command(UI_SYS_CMD_VALVE_LOCAL),155);
    s=wait_idle();CHECK(s.valve.repair&&s.valve.available&&
        system_update_command(UI_VALVE_DECISION(UI_SYS_CMD_VALVE_SKIP,s.valve.seq))<0,156);
    uint32_t previous_offer=s.valve.seq;
    CHECK(!system_update_command(UI_VALVE_DECISION(UI_SYS_CMD_VALVE_INSTALL,previous_offer)),157);
    s=wait_idle();CHECK(s.valve.repair&&s.valve.available&&s.valve.failed_before&&
        s.valve.seq!=previous_offer&&!strcmp(s.valve.version,"3")&&!strcmp(s.valve.installed,"1"),158);
    system_update_reset_for_test();
    printf("{\"system_update\":true}\n");
    return 0;
}
