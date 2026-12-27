/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_SYSTEM_UPDATE_H
#define PS5PCGL_SYSTEM_UPDATE_H
/* Ustawienia "Runtime" and "Aktualizacja aplikacji" (docs/NIGHT_PLAN_2026-12-13.md row 2): one worker thread runs the
 * runtime download / repair (runtime_fetch_run), the runtime state check (runtime_fetch_status), the app update check,
 * install and rollback (app_update_*), and Valve client checks and installs, one job at a time. The UI thread only starts jobs and copies the state
 * (UiSysUpdate, under a lock): never blocks, never resolves catalogue texts here (codes only, i18n on the UI thread).
 *
 * Lifecycle: the runtime is selected only at start (runtime_launch_init in main.c), so an installed or repaired runtime, an
 * installed or rolled-back app and a failed start-up resume of an update swap set UiSysUpdate.restart_pending; game starts
 * wait for it and for active jobs except background Valve metadata checks. A restart (UI_SYS_CMD_RESTART) only marks the request:
 * the frame loop ends, the normal teardown stops every worker (this one with system_update_stop), then main.c calls
 * app_update_restart (LoadExec) - never while another worker can still write.
 * Checks: at least SYSTEM_UPDATE_RECHECK_MS between forced requests (a forced check sooner is a plain one, which app_update
 * answers from its cache / its persisted cooldown, 15 min after 403/429).
 * Commit point: runtime_fetch's STAGE_COMMIT and app_update's STAGE_SWAP callbacks take the lock that accepts a cancel; a
 * cancel accepted before leaves the flag set (both read it right after the callback and stop), else cancel and detach are
 * refused from then on. A failure after the commit point blocks games until the restart (its start-up recovery / resume).
 * Exit: system_update_stop cancels a job before its commit and waits for every job that writes and for the runtime recovery;
 * only a check (app_update_check takes no cancel flag: a slow API answer) still running after SYSTEM_UPDATE_STOP_MS is
 * detached - silent from then on (no diagnostics while the logger closes), it holds no file of the app open for writing.
 * Start-up resume: CLEANUP (leftovers only) is logged, never blocking; a real failure blocks games behind the restart question
 * until the second start in a row with the same failure, which lets the player go on (the row still shows it).
 * Diagnostics: runtime.stage 1100+command at a job start, 1120 update found, 1121 up to date, 1122 installed,
 * 1123 rolled back, 1125 restart required (error = UI_RESTART_* bits), 1126 stop detached a check, 1127 exit (system_update_exit), 1134 resume left leftovers,
 * 1135 repeated resume failure no longer blocks (error = starts); runtime.failed 1140+command (error = -result), 1150 HTTP
 * status, 1151 errno of the last app update failure. runtime_fetch.c adds 1000+. */
#include <stdint.h>
#include "ui_model.h"

#define SYSTEM_UPDATE_RECHECK_MS 60000u
#define SYSTEM_UPDATE_STOP_MS 10000u

/* main.c, single-threaded at start, after app_update_resume_on_start (its result) and the runtime recovery
 * (runtime_fetch_status QUICK: its state, or -1 unavailable). A failed resume blocks game starts (see above); a version on the
 * disk (param.json) other than this program's asks for a restart. */
void system_update_startup(int resume_result,int runtime_state);
/* Startup diagnostic, preserved independently of subsequent worker results. */
void system_update_data_access(const UiDataAccess *access);
/* main.c, right after runtime_launch_init (1.4.5, O11): the Wine base layer job of the newly selected runtime starts before any
 * Play can take its slot - only when the start-up runtime_fetch_status (QUICK: template.json against the pin) said the template
 * is OK (runtime_state >= 0, template_state RUNTIME_FETCH_STATE_OK). The start-up job and every good runtime job queue it again
 * (a no-op while it runs or once the layer matches). */
void system_update_base_start(int runtime_state,int template_state);
/* UI thread, non-blocking. UI_SYS_CMD_* with UI_SYS_CMD(command, channel), INSTALL excluded (system_update_install).
 * 0 started (CANCEL: asked; RESTART: requested), -1 errno: EBUSY a job runs / a restart was requested, ENOENT no backup /
 * nothing to cancel, EPERM cancel too late (commit point), EINVAL bad command, EAGAIN no thread. */
int system_update_command(uint32_t value);
/* Valve INSTALL/SKIP use UI_VALVE_DECISION with the exact generation from the window.
 * AUTO only requests metadata for an installed client. LOCAL never uses the network. */
/* UI thread: install the update the question showed - exactly this version string and SHA-256 (hex). 0 started, -1 errno:
 * ESTALE the update offered changed (ask again), ENOENT none offered, EBUSY, EINVAL, EAGAIN. */
int system_update_install(const char *version,const char *sha256);
/* UI thread: the state (feature READY, pinned sizes and versions filled even before the first check). */
void system_update_status(UiSysUpdate *out);
/* 1 once UI_SYS_CMD_RESTART was accepted (the frame loop ends; main.c restarts after the teardown). */
int system_update_restart_requested(void);
/* 1.4.3 review: the player accepted Exit - a job that writes is cancelled at once (under the lock of the commit point) unless it
 * passed its commit; nothing waits here (system_update_stop does, in the teardown). UI thread. 1 cancelled, -1 past its commit
 * (the exit waits for the install), 0 no such job. Diagnostics runtime.stage 1127 (error = the result). */
int system_update_exit(void);
/* Asks the running job to stop and waits for it (bounded, see above). Teardown. */
void system_update_stop(void);
/* UI_SYSERR_* of a result: domain 0 the runtime (RELEASE_FETCH_E_* / RUNTIME_FETCH_E_*), 1 the app update (APP_UPDATE_E_*,
 * fetch = release_fetch code of APP_UPDATE_E_DOWNLOAD); http = last HTTP status (403/429: GitHub's limit). Pure. */
int system_update_error_class(int domain,int error,int fetch,int http);
#ifdef SYSTEM_UPDATE_TEST
void system_update_reset_for_test(void);   /* joins the worker and clears the state */
void system_update_set_clock_for_test(uint64_t ms);   /* 0: the real monotonic clock */
void system_update_set_stop_wait_for_test(unsigned ms);
#endif
#endif
