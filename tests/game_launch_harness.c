/* SPDX-License-Identifier: GPL-3.0-or-later
 * End-to-end host harness of the launch pipeline (src/game_launch.c) over the
 * real wave 1/2 modules (app_paths, install_store, pe_image, steamstub,
 * game_profile, steamworks_layer, runtime_prospero, runtime_launch,
 * psfwd_tile, smp_client) with fake services: the download manager's
 * locate/appinfo, the catalog licence, the console launch backend and the
 * 127.0.0.1 network (ShadowMountPlus unreachable). tests/test_game_launch.py.
 *   game_launch_harness <work> <command> [key=value ...]
 * <work>: download0/ps5steam (legacy), data/ps5steam (private root after the
 * grant), homebrew (PPSA99995 + tiles), prospero (/data/prospero-win), app0.
 * Commands: record <game> <files...> | override | prepare | start | recover [words...]
 *           | release <reason> | forget | tile | profile | cleanup
 * Options: appid, game, nodata, locate, owns, owns_stub, steamid, appinfo,
 *          exe (launch option, Windows separators), args, dlc, dlc_owned,
 *          name, cancel_stage, backend, lnc, now, installed (comma list),
 *          prefer_override (executable override in the profile), compat
 *          (user compat override), input (profile input mode), graphics,
 *          deadzone (override), land_graphics/land_ddraw/land_deadzone (an
 *          editor save written to the store during the launch), listdlc (owned_dlc op: comma list, "fail" = op
 *          fails), language ("-" = NULL: console language), noinstalled, langdepots (comma list: language
 *          depots of the appinfo), applangs (app_languages op: comma list, "fail" = op fails, "none" = empty list),
 *          game_language (override/edit: profile "Język gry" settings index). Commands languages [network=1] and
 *          langchoice print game_launch_languages / game_launch_language_choice.
 * Epic games (appid with provider 1 in the top 4 bits): epicrecord <game> <files...> writes the install record, the
 * stored Epic manifest and epic-game.bin (options app, ns, catalog, launch_exe, command, extra, epicflags, eos);
 * epic=1 sets the Epic hooks: epic_session (1 signed in, 0 not), exchange (code text or "fail"), ovt (token text or
 * "fail"). The report adds exchange_calls/ownership_calls.
 * stdout: one JSON line. Exit 0 = ran (the JSON tells the result). */
#include "app_paths.h"
#include "diagnostics.h"
#include "epic_overlay.h"
#include "epic_playtime.h"
#include "game_launch.h"
#if PS5PCGL_STEAM_ONLINE
int fixture_panel(const char *,uint64_t);
int fixture_online_call(void *,uint64_t,int (*)(void *,SteamNative *),void *,atomic_int *);
#endif
#include "game_fixes.h"
#include "game_id.h"
#include "game_profile.h"
#include "install_store.h"
#include "memory_budget.h"
#include "private_store.h"
#include "runtime_launch.h"
#include "steamworks_layer.h"
#include "epic_games.h"
#include "epic_install.h"
#include "gog_launch.h"
#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>
#include <fcntl.h>

/* ---- diagnostics recorder: codes in range, never more than a bounded count ---- */
static int diag_bad, option_errors, diag_count, stage_trace[64], stage_count, failed_code = -1, failed_error = -1;
static int registry_trace[8], registry_count, registry_error = -1, graphics_fallback_events, tuning_events;
/* Runtime .5 (docs/RUNTIME_05.md section 0): profile.stage 7 of the launch (pad signals, >= 128), runtime 859 / 860. */
static int pad_diag = -1, ds_stage = -1, ds_failed = -1, switch_stage = -1, detected_stage7, local_prepared = -1;
/* Runtime .6 (docs/GAME_PAD.md section 8): runtime 863 - mouse side buttons / wheel bindings written / left out. */
static int wheel_stage = -1, wheel_failed = -1;
/* Night 2026-11-15 P1/P3: runtime 880 (session reason code, 1000000 + Visual C++ year) / 881 ("Reset Windows"). */
static int reason_stage = -1, reason_vc = -1, reset_stage = -1, reset_failed = -1;
static int handoff_stage = -1, handoff_failed = -1;
static int memfix_stage = -1, memfix_failed = -1;   /* 1.4.5: runtime 906 (memory fix offer) */
static int guard_stage = -1, guard_failed = -1, base_mask = 0, base_failed = -1;   /* runtime .19: 884 / 885 */
static int deploy_stage = -1, deploy_failed = 0;   /* runtime .20 R2: 887 */
static int steam2_stage = -1, steam2_failed = -1, sibling_stage = -1;   /* 1.1.6: 888 Steam2 stand-in, 889 graphics beside a packed program */
static int gog_script_stage = -1, gog_script_failed = -1;   /* 1.2.8: 870 GOG install script (values + 1000 * folders; errno or 1000 + skipped) */
/* night 2026-11-16: 890 engine rule, 891 processors, 892 Steam env, 893 UDK, 894 recipe, 895 LC_ALL; night 2026-11-16/17: 896
 * WINE_D3D_CONFIG, 897 runtime .23 switches, 898 libcef.dll proxy (C39 P0), 899 MSI packages (C38), 900 per-game fixes table (C40),
 * 901 DXVK 3.1.1 of the profile (C37) - stages in order, last failure */
static int peer_stage[12][8], peer_count[12], peer_failed[12] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
/* 1.4.5 task P: 920 file systems at the DXVK 3 check (O10), 921/922 the start file list (O8): stage, failed errno, time seen. */
static int fs_stage[4], fs_count, start_files[4], start_files_count, start_files_failed = -1, start_files_ms;
/* PEERS 33: 5106 local copy verdict*10+source, 5108 its licence gate, 5110+status Steam Input map (value: sets / lost / errno). */
static int steam_local = -1, steam_gate = -1, steam_input = -1, steam_input_value = -1;
void diag_emit(diag_event event, int result, int error)
{
    ++diag_count;
    if (event == DIAG_RUNTIME_STAGE && result == 861) local_prepared = error;   /* local game prepared: root kind */
    if (event == DIAG_RUNTIME_STAGE && result == 5106) steam_local = error;
    if (event == DIAG_RUNTIME_STAGE && result == 5108) steam_gate = error;
    if (event == DIAG_RUNTIME_STAGE && result >= 5110 && result <= 5113) { steam_input = result - 5110; steam_input_value = error; }
    if (event == DIAG_RUNTIME_FAILED && result == 923) { ++option_errors; if(error!=1)++diag_bad; }
    if (result < 0 || result > 1000000) ++diag_bad;
    if (event == DIAG_RUNTIME_STAGE && result >= 800 && result < 810 && stage_count < 64) stage_trace[stage_count++] = result - 800;
    if (event == DIAG_RUNTIME_FAILED && result >= 800 && result < 850) { failed_code = result; failed_error = error; }
    if (event == DIAG_RUNTIME_STAGE && result == 855 && registry_count < 8) registry_trace[registry_count++] = error;   /* prefix registry */
    if (event == DIAG_RUNTIME_FAILED && result == 855) registry_error = error;
    if (event == DIAG_RUNTIME_STAGE && result == 856) ++tuning_events;
    if (event == DIAG_RUNTIME_STAGE && result == 857) ++graphics_fallback_events;
    if (event == DIAG_PROFILE_STAGE && result == 7) { if (error >= 128) pad_diag = error; else ++detected_stage7; }
    if (event == DIAG_RUNTIME_STAGE && result == 859) ds_stage = error;
    if (event == DIAG_RUNTIME_FAILED && result == 859) ds_failed = error;
    if (event == DIAG_RUNTIME_STAGE && result == 860) switch_stage = error;
    if (event == DIAG_RUNTIME_STAGE && result == 863) wheel_stage = error;
    if (event == DIAG_RUNTIME_FAILED && result == 863) wheel_failed = error;
    if (event == DIAG_RUNTIME_STAGE && result == 869) handoff_stage = error;
    if (event == DIAG_RUNTIME_FAILED && result == 869) handoff_failed = error;
    if (result == 906) { if (event == DIAG_RUNTIME_STAGE) memfix_stage = error; else memfix_failed = error; }
    if (event == DIAG_RUNTIME_STAGE && result == 880) { if (error >= 1000000) reason_vc = error - 1000000; else reason_stage = error; }
    if (event == DIAG_RUNTIME_STAGE && result == 884) guard_stage = error;
    if (event == DIAG_RUNTIME_FAILED && result == 884) guard_failed = error;
    if (event == DIAG_RUNTIME_STAGE && result == 885 && error > 0 && error < 10) base_mask |= 1 << error;
    if (event == DIAG_RUNTIME_FAILED && result == 885) base_failed = error;
    if (event == DIAG_RUNTIME_STAGE && result == 881) reset_stage = error;
    if (event == DIAG_RUNTIME_FAILED && result == 881) reset_failed = error;
    if (event == DIAG_RUNTIME_STAGE && result == 887) deploy_stage = error;    /* R2 Epic deployment id */
    if (event == DIAG_RUNTIME_STAGE && result == 888) steam2_stage = error;
    if (event == DIAG_RUNTIME_STAGE && result == 870) gog_script_stage = error;
    if (event == DIAG_RUNTIME_FAILED && result == 870) gog_script_failed = error;
    if (event == DIAG_RUNTIME_FAILED && result == 888) steam2_failed = error;
    if (event == DIAG_RUNTIME_STAGE && result == 889) sibling_stage = error;
    if (event == DIAG_RUNTIME_FAILED && result == 887) deploy_failed = error;
    if (event == DIAG_RUNTIME_STAGE && result == 920 && fs_count < 4) fs_stage[fs_count++] = error;
    if (event == DIAG_RUNTIME_STAGE && result == 921 && start_files_count < 4) start_files[start_files_count++] = error;
    if (event == DIAG_RUNTIME_FAILED && result == 921) start_files_failed = error;
    if (event == DIAG_RUNTIME_STAGE && result == 922 && error >= 0) ++start_files_ms;
    if (result >= 890 && result <= 901) {
        int k = result - 890;
        if (event == DIAG_RUNTIME_STAGE && peer_count[k] < 8) peer_stage[k][peer_count[k]++] = error;
        if (event == DIAG_RUNTIME_FAILED) peer_failed[k] = error;
    }
}
static unsigned long long managed(void) { MemoryStats m; memory_stats(&m); return (unsigned long long)m.current; }

/* ---- options ---- */
static const char *opt(int argc, char **argv, const char *key, const char *fallback)
{
    size_t n = strlen(key);
    for (int i = 3; i < argc; ++i) if (!strncmp(argv[i], key, n) && argv[i][n] == '=') return argv[i] + n + 1;
    return fallback;
}
static long long num(int argc, char **argv, const char *key, long long fallback)
{
    const char *v = opt(argc, argv, key, NULL);
    return v ? strtoll(v, NULL, 0) : fallback;
}
typedef struct {
    uint32_t appid, dlc, stub_appid, installed[16], listdlc[16];
    unsigned installed_count, listdlc_count;
    int listdlc_fail, listdlc_calls;
    int locate, owns, owns_stub, appinfo, dlc_owned, cancel_stage, progress_calls, prefix_progress;
    const char *land_exe;
    int land_graphics, land_ddraw, land_deadzone, landed;   /* an editor save landing during the launch */
    uint64_t steamid, last_done, last_total;
    const char *game, *exe, *args, *name, *langdepots, *applangs;
    int applangs_calls;
    const char *branch;
    const char *installdir;          /* L2: appinfo config/installdir */
    int cloud_calls; uint64_t cloud_steamid; char cloud_prefix[1024];   /* L2: cloud_folders op */
    atomic_int *cancel;
} Fake;
static Fake fake;
/* ---- Epic hooks ---- */
static int epic_signed = 1, exchange_calls, ownership_calls;
static const char *exchange_text = "0123456789abcdef0123456789abcdef", *ovt_text = "OVT-TOKEN-BYTES";
static int f_epic_session(void *c, EpicSession *out)
{
    (void)c; memset(out, 0, sizeof(*out));
    if (!epic_signed) return -1;
    snprintf(out->access_token, sizeof(out->access_token), "eg1~LAUNCH-TOKEN");
    snprintf(out->account_id, sizeof(out->account_id), "0123456789abcdef0123456789abcdef");
    snprintf(out->display_name, sizeof(out->display_name), "Gracz Epic");
    return 0;
}
static int f_epic_exchange(void *c, const EpicSession *s, char *code, size_t capacity, atomic_int *cancel)
{
    (void)c; (void)cancel; ++exchange_calls;
    if (strcmp(s->access_token, "eg1~LAUNCH-TOKEN") || !strcmp(exchange_text, "fail")) return -1;
    snprintf(code, capacity, "%s", exchange_text); return 0;
}
static const char *overlay_mode = "none"; static int overlay_calls;
static int epic_record(const char *game, uint32_t appid, int count, char **names, int argc, char **argv);
/* EOS overlay hook: overlay=ok installs a fake overlay (its DLL + stored manifest) in dir, fail fails, none = no hook. */
static int f_epic_overlay(void *c, const EpicSession *s, const char *dir, atomic_int *cancel)
{
    (void)c; (void)cancel; ++overlay_calls;
    if (strcmp(s->access_token, "eg1~LAUNCH-TOKEN") || !strcmp(overlay_mode, "fail")) return -3;
    char path[2048]; (void)mkdir(dir, 0777); snprintf(path, sizeof(path), "%s/" EPIC_OVERLAY_DLL, dir);
    FILE *f = fopen(path, "wb"); if (!f) return -12; fputs("MZ overlay", f); fclose(f);
    char *names[1] = {EPIC_OVERLAY_DLL}; char *none[1] = {NULL};
    return epic_record(dir, 1, 1, names, 0, none) ? -12 : 0;
}
/* R2 deployment id hook: deployment=<id> answers it, absent = none named (1), fail = no answer (-7), none = no hook. */
static const char *deployment_mode = "none"; static int deployment_calls;
static int f_epic_deployment(void *c, const EpicSession *s, const char *ns, const char *catalog, const char *app, char *out, size_t capacity,
                             atomic_int *cancel)
{
    (void)c; (void)ns; (void)catalog; (void)app; (void)cancel; ++deployment_calls; out[0] = 0;
    if (strcmp(s->access_token, "eg1~LAUNCH-TOKEN") || !strcmp(deployment_mode, "fail")) return -7;
    if (!strcmp(deployment_mode, "absent")) return 1;
    snprintf(out, capacity, "%s", deployment_mode); return 0;
}
static int f_epic_ownership(void *c, const EpicSession *s, const char *ns, const char *catalog, unsigned char **token, size_t *size, atomic_int *cancel)
{
    (void)c; (void)s; (void)ns; (void)catalog; (void)cancel; ++ownership_calls;
    *token = NULL; *size = 0;
    if (!strcmp(ovt_text, "fail")) return -1;
    size_t n = strlen(ovt_text); unsigned char *t = memory_alloc(n);
    if (!t) return -1;
    memcpy(t, ovt_text, n); *token = t; *size = n; return 0;
}
/* Install record + stored Epic manifest + epic-game.bin of a game folder (files already on disk). */
static int epic_record(const char *game, uint32_t appid, int count, char **names, int argc, char **argv);
static int profile_read(uint32_t appid, GameProfile *p);
static int profile_write(const GameProfile *p);
/* The player's editor save lands while the launch holds its loaded copy (between the
 * stage 4 load and the detection save): written straight to the store, as another
 * writer would. */
static void land_editor_save(uint32_t appid)
{
    if (fake.land_graphics < 0 || fake.landed) return;
    GameProfile *p = memory_calloc(1, sizeof(*p));
    if (p && profile_read(appid, p) >= 0) {
        p->graphics = (uint8_t)fake.land_graphics; p->overrides |= GAME_OVERRIDE_GRAPHICS;
        if (fake.land_ddraw >= 0) p->ddraw = (uint8_t)fake.land_ddraw;
        if (fake.land_deadzone >= 0) { p->deadzone = (uint8_t)fake.land_deadzone; p->overrides |= GAME_OVERRIDE_INPUT; }
        fake.landed = profile_write(p) ? -1 : 1;
    }
    memory_free(p);
}
/* Local games (local=1): the scan's entry - local_exe ("" none), local_arch, local_problem; local_fail=1: unknown game. */
static const char *local_exe = ""; static int local_arch = 64, local_problem, local_fail, local_calls;
static int f_local_info(void *c, uint32_t id, char *exe, size_t capacity, uint8_t *arch, uint8_t *problem)
{
    (void)c; ++local_calls;
    if (local_fail || id != fake.appid) return -1;
    snprintf(exe, capacity, "%s", local_exe); *arch = (uint8_t)local_arch; *problem = (uint8_t)local_problem; return 0;
}
/* Item 33b: local_steam=<appid> - the library's Steam AppID of the local game (ops.local_steam_appid). */
static uint32_t local_steam;
static uint32_t f_local_steam_appid(void *c, uint32_t id) { (void)c; return id == fake.appid ? local_steam : 0; }
static int f_locate(void *c, uint32_t appid, char *dir, size_t capacity)
{
    (void)c;
    if (appid != fake.appid || fake.locate) return fake.locate ? fake.locate : 1;
    snprintf(dir, capacity, "%s", fake.game);
    return 0;
}
static int f_owns(void *c, uint32_t appid) { (void)c; return appid == fake.appid ? fake.owns : appid == fake.stub_appid ? fake.owns_stub : 0; }
static uint64_t f_steamid(void *c) { (void)c; return fake.steamid; }
static int f_app_info(void *c, uint32_t appid, SteamAppInstallInfo *info, uint8_t owned[STEAM_APPINFO_DEPOTS], atomic_int *cancel)
{
    (void)c;
    memset(info, 0, sizeof(*info)); memset(owned, 0, STEAM_APPINFO_DEPOTS);
    if (cancel && atomic_load(cancel)) return -1;
    snprintf(info->branch,sizeof(info->branch),"%s",fake.branch);
    if (fake.appinfo) return fake.appinfo;
    land_editor_save(appid);
    info->appid = appid; info->public_build_id = 7;
    if (fake.installdir) snprintf(info->install_dir, sizeof(info->install_dir), "%s", fake.installdir);
    info->depots[0].depot_id = appid + 1; info->depots[0].os_windows = 1; info->depots[0].manifest_gid = 77;
    info->depot_count = 1;
    if (fake.dlc) {
        info->depots[1].depot_id = appid + 2; info->depots[1].dlc_appid = fake.dlc; info->depots[1].os_windows = 1;
        owned[1] = (uint8_t)fake.dlc_owned; info->depot_count = 2;
    }
    for (const char *p = fake.langdepots ? fake.langdepots : ""; *p && info->depot_count < 8;) {   /* language depots */
        SteamDepotInfo *d = &info->depots[info->depot_count]; size_t n = strcspn(p, ",");
        d->depot_id = appid + 10 + info->depot_count; d->os_windows = 1; d->manifest_gid = 78;
        snprintf(d->language, sizeof(d->language), "%.*s", (int)(n < 31 ? n : 31), p); ++info->depot_count;
        p += n; if (*p) ++p;
    }
    if (fake.exe && fake.exe[0]) {
        SteamLaunchOption *l = &info->launch[0];
        snprintf(l->executable, sizeof(l->executable), "%s", fake.exe);
        snprintf(l->arguments, sizeof(l->arguments), "%s", fake.args ? fake.args : "");
        l->os_windows = 1; l->is_default = 1;
        info->launch_count = 1;
    }
    return 0;
}
/* L2 (docs/STEAM_INSTALL_L2.md): the save folders op - records the call (prefix must exist by then). */
static int f_cloud_folders(void *c, uint32_t appid, uint64_t steamid, const char *game, const char *prefix, const SteamAppInstallInfo *info, unsigned *created)
{
    (void)c; (void)appid; (void)game; (void)info; ++fake.cloud_calls; fake.cloud_steamid = steamid;
    struct stat st; if (stat(prefix, &st)) return -1;
    snprintf(fake.cloud_prefix, sizeof(fake.cloud_prefix), "%s", prefix); *created = 3; return 0;
}
static int f_app_languages(void *c, uint32_t appid, uint32_t *mask, atomic_int *cancel)
{
    (void)c; (void)appid; (void)cancel; ++fake.applangs_calls; *mask = 0;
    if (!strcmp(fake.applangs, "fail")) return -1;
    char word[32];
    for (const char *p = fake.applangs; *p;) {
        size_t n = strcspn(p, ","); snprintf(word, sizeof(word), "%.*s", (int)(n < 31 ? n : 31), p);
        *mask |= steamworks_language_bit(word); p += n; if (*p) ++p;
    }
    return 0;
}
static int f_name(void *c, uint32_t appid, char *out, size_t capacity)
{
    (void)c; (void)appid;
    if (!fake.name) return -1;
    snprintf(out, capacity, "%s", fake.name);
    return 0;
}
static unsigned f_installed(void *c, uint32_t *appids, unsigned capacity)
{
    (void)c;
    unsigned n = fake.installed_count < capacity ? fake.installed_count : capacity;
    memcpy(appids, fake.installed, n * sizeof(*appids));
    return n;
}
static int f_owned_dlc(void *c, uint32_t appid, uint32_t *dlc, unsigned capacity, unsigned *count, atomic_int *cancel)
{
    (void)c; (void)appid; (void)cancel;
    ++fake.listdlc_calls; *count = 0;
    if (fake.listdlc_fail) return -1;
    unsigned n = fake.listdlc_count < capacity ? fake.listdlc_count : capacity;
    memcpy(dlc, fake.listdlc, n * sizeof(*dlc)); *count = n;
    return 0;
}
static void f_progress(void *c, int stage, uint64_t done, uint64_t total)
{
    (void)c;
    ++fake.progress_calls;
    if (stage == GAME_LAUNCH_STAGE_DRM && fake.land_exe && !fake.landed) {
        GameProfile *p = memory_calloc(1, sizeof(*p));
        if (p && profile_read(fake.appid, p) >= 0 && !game_profile_set_executable(p, fake.land_exe, 64))
            fake.landed = profile_write(p) ? -1 : 1;
        memory_free(p);
    }
    if (stage == GAME_LAUNCH_STAGE_PREFIX && total) { ++fake.prefix_progress; fake.last_done = done; fake.last_total = total; }
    if (fake.cancel_stage && stage == fake.cancel_stage && fake.cancel) atomic_store(fake.cancel, 1);
}
/* ---- console launch backend (LncUtil accepts unless lnc= says otherwise) ---- */
static uint32_t lnc_code, launches;
static char launch_argv[1024];
static uint32_t b_init(void *c) { (void)c; return 0; }
static uint32_t b_lnc(void *c, const char *t, const char **argv, RuntimeLaunchParameters *p)
{
    (void)c; (void)t; (void)p;
    ++launches; launch_argv[0] = 0;
    for (int i = 0; argv[i]; ++i) { size_t n = strlen(launch_argv); snprintf(launch_argv + n, sizeof(launch_argv) - n, "%s%s", i ? " " : "", argv[i]); }
    return lnc_code;
}
static uint32_t b_system(void *c, const char *t, const char **argv, RuntimeLaunchParameters *p) { (void)c; (void)t; (void)argv; (void)p; return 0x80020003u; }
static uint32_t b_user(void *c, int32_t *u) { (void)c; *u = 1; return 0; }
static uint64_t now_value = 1700000000;
static uint64_t b_now(void *c) { (void)c; return now_value; }
static int b_random(void *c, unsigned char *d, size_t n) { (void)c; for (size_t i = 0; i < n; ++i) d[i] = (unsigned char)(i * 29 + 3); return 0; }
static uint32_t b_exec(void *c, const char *path, const char **argv)
{
    if (strcmp(path, "/app0/pw.bin") || !argv[3] || argv[4]) abort();
    if (!strncmp(argv[0], "profile=epic-", 13)) {
        EpicPlaytimeQueueInfo q;
        if (epic_playtime_queue_info(app_paths_private_root(), 0, &q) || q.open != 1) abort();
    }
    return b_lnc(c, path, argv, NULL);  /* even a zero return means the process was not replaced */
}
static const RuntimeLaunchBackend fake_backend = {NULL, b_init, b_lnc, b_system, b_user, NULL, b_now, b_random, b_exec};
/* ---- 127.0.0.1: nothing listens (ShadowMountPlus absent) ---- */
static int n_connect(void *c, unsigned port, unsigned timeout) { (void)c; (void)port; (void)timeout; errno = ECONNREFUSED; return -1; }
static int n_send(void *c, int fd, const void *d, size_t n, unsigned t) { (void)c; (void)fd; (void)d; (void)n; (void)t; errno = EPIPE; return -1; }
static long n_recv(void *c, int fd, void *d, size_t n, unsigned t) { (void)c; (void)fd; (void)d; (void)n; (void)t; errno = ECONNRESET; return -1; }
static int n_shutdown(void *c, int fd) { (void)c; (void)fd; return 0; }
static void n_close(void *c, int fd) { (void)c; (void)fd; }
static void n_sleep(void *c, unsigned ms) { (void)c; (void)ms; }
static const LocalNetOps fake_net = {NULL, n_connect, n_send, n_recv, n_shutdown, n_close, n_sleep};

/* ---- Steam presence hook (presence=1 starts, presence=2 fails, presence=3 the console glue) ---- */
static unsigned presence_calls; static char presence_trace[256];
static int presence_mode,shared_mode,access_calls;
static int f_access(void *c,uint32_t app,uint64_t player,uint32_t *owner,int *family,atomic_int *cancel)
{
    (void)c;(void)app;(void)cancel;++access_calls;*family=1;
    *owner=shared_mode==2?0:(uint32_t)player+1;
    if(shared_mode==3)return STEAM_ACCESS_BLOCKED;
    if(shared_mode==4&&access_calls==2)return STEAM_ACCESS_LOST;
    if(shared_mode==5)return STEAM_ACCESS_UNKNOWN;
    return 0;
}
static int f_presence(void *c, uint32_t appid,uint32_t player,uint32_t owner)
{
    if(appid&&shared_mode&&owner!=player+1)abort();
    (void)c; size_t n = strlen(presence_trace);
    snprintf(presence_trace + n, sizeof(presence_trace) - n, "%s%u", presence_calls++ ? "," : "", (unsigned)appid);
    if (presence_mode == 2) { errno = ECONNREFUSED; return -1; }
    return 0;
}
static void ops_init(GameLaunchOps *o, int with_backend)
{
    memset(o, 0, sizeof(*o));
    o->locate = f_locate; o->owns = f_owns; o->steamid = f_steamid; o->app_info = f_app_info; o->name = f_name;
    o->installed = f_installed; o->progress = f_progress; o->backend = with_backend ? &fake_backend : NULL;
    o->language = "polish"; o->net = &fake_net;
}
static void json_text(const char *key, const char *s)
{
    printf("\"%s\":\"", key);
    for (; *s; ++s) { if (*s == '"' || *s == '\\') putchar('\\'); putchar(*s); }
    printf("\"");
}
static void print_report(const char *key, int rc, const GameLaunchReport *r)
{
    printf("\"%s\":{\"rc\":%d,\"stage\":%d,\"error\":%d,\"errno\":%d,", key, rc, r->stage, r->error, r->sys_errno);
#if PS5PCGL_STEAM_ONLINE
    printf("\"online_stage\":%u,",r->online_stage);
    printf("\"online_ceg\":%u,\"online_scan_hint\":%u,",r->online_ceg,r->online_scan_hint);
#endif
    printf("\"aow3_launcher\":%u,", r->aow3_launcher);
    json_text("reason", r->reason);
    {   /* the detail as a code (docs/I18N.md section 9): its Polish text equals reason, English resolves too */
        char pl[256], en[256];
        (void)i18n_code_builtin(I18N_LANG_PL, &r->reason_code, pl, sizeof(pl));
        (void)i18n_code_builtin(I18N_LANG_EN, &r->reason_code, en, sizeof(en));
        printf(",");json_text("reason_pl", pl);printf(",");json_text("reason_en", en);
    }
    printf(",\"version\":\"%s\",\"caps\":%u,\"sha\":\"%s\",\"drm\":%u,\"compat\":%u,\"stub\":%u,\"unwrapped\":%u,\"input_fallback\":%u,"
           "\"steamworks\":%u,\"steam_client\":%u,\"client_fallback\":%u,\"prefix_files\":%u,\"prefix_already\":%d,\"method\":%d,\"session\":\"%s\",\"licence_cached\":%u,\"appinfo_cached\":%u,\"epic_offline\":%u,\"graphics_fallback\":%u,\"tuning\":%u,\"overlay\":%u,\"mouse_dropped\":%u,\"fps_limit\":%u,\"fps_limit_dropped\":%u",
           r->runtime_version, r->caps, r->profile_sha256, r->drm, r->compat, r->stub_variant, r->unwrapped, r->input_fallback,
           r->steamworks_dlls, r->steam_client, r->steam_client_fallback, r->prefix.files_total, r->prefix.already, r->launch.method, r->launch.session,
           r->licence_cached, r->appinfo_cached, r->epic_offline, r->graphics_fallback, r->tuning, r->overlay, r->mouse_dropped, r->fps_limit, r->fps_limit_dropped);
    printf(",\"gog_galaxy\":%u", r->gog_galaxy);
    printf(",\"lang\":{\"language\":\"%s\",\"reason\":%u,", r->language, r->language_reason);
    json_text("note", r->language_note); printf("}}");
}
static int profile_read(uint32_t appid, GameProfile *p)
{
    char dir[APP_PATHS_MAX]; PrivateStore s;
    if (app_paths_build(APP_PATH_GAME_PROFILES, 0, NULL, dir, sizeof(dir)) || game_profile_store_open(&s, dir)) return -1;
    int rc = game_profile_load(&s, appid, p);
    private_store_close(&s);
    return rc;
}
static int profile_write(const GameProfile *p)
{
    char dir[APP_PATHS_MAX]; PrivateStore s;
    if (app_paths_build(APP_PATH_GAME_PROFILES, 0, NULL, dir, sizeof(dir)) || game_profile_store_open(&s, dir)) return -1;
    int rc = game_profile_save(&s, p);
    private_store_close(&s);
    return rc;
}
static void print_profile(uint32_t appid)
{
    GameProfile *p = memory_calloc(1, sizeof(*p));
    int rc = p ? profile_read(appid, p) : -1;
    printf("\"profile\":{\"rc\":%d", rc);
    if (rc >= 0) {
        printf(",\"compat\":%u,\"drm\":%u,\"reason\":%u,\"arch\":%u,\"last_played\":%llu,\"overrides\":%u,\"preset\":%u,\"input\":%u,", p->compat, p->drm,
               p->reason, p->arch, (unsigned long long)p->last_played, p->overrides, p->preset, p->input_mode);
        printf("\"graphics\":%u,\"detected_graphics\":%u,\"ddraw\":%u,\"imports\":%u,\"cloud_off\":%u,\"steam_mode\":%u,\"wine_debug\":%u,", p->graphics, p->detected.graphics, p->ddraw,
               p->detected.import_flags, p->cloud_off, p->steam_mode, p->wine_debug);
        json_text("wine_channels", p->wine_channels); printf(",");
        printf("\"game_language\":%u,\"windows_language\":%u,", p->language, p->windows_language);
        printf("\"trigger_deadzone\":%u,\"rumble\":%u,\"trigger_rumble\":%u,\"trigger_resistance\":%u,\"light_bar\":%u,\"input_switch\":%u,\"switch_preset\":%u,",
               p->trigger_deadzone, p->rumble, p->trigger_rumble, p->trigger_resistance, p->light_bar, p->input_switch, p->switch_preset);
        printf("\"players\":%u,\"audio\":%u,\"refresh\":%u,\"overlay\":%u,\"guard\":%u,\"no_frame\":%u,\"children\":%u,\"dxvk\":%u,",
               p->players, p->audio, p->refresh, p->overlay, p->guard, p->no_frame, p->children, p->dxvk);
        printf("\"d3dx\":%u,\"fps_limit\":%u,", p->d3dx, p->fps_limit);
        json_text("executable", p->executable); printf(",");
        json_text("unwrapped", p->unwrapped); printf(",");
        json_text("arguments", p->arguments); printf(",");
        json_text("working_dir", p->working_dir); printf(",");
        printf("\"desktop\":[%u,%u],\"show_fps\":%u,\"cpu\":%u,\"env\":%u,", p->runtime.desktop_width, p->runtime.desktop_height,
               p->runtime.show_fps, p->runtime.cpu, p->runtime.env_count);
        json_text("note", p->compat_note);
    }
    printf("}");
    memory_free(p);
}
/* O8 review test: the stored manifest replaced (same bytes, a new file and times) between the list's key and its use. */
static void swap_manifests(const char *game)
{
    char meta[2048]; snprintf(meta, sizeof(meta), "%s/" INSTALL_META, game);
    DIR *d = opendir(meta); struct dirent *e;
    while (d && (e = readdir(d))) {
        if (strncmp(e->d_name, "manifest-", 9)) continue;
        char from[2300], to[2300]; snprintf(from, sizeof(from), "%s/%s", meta, e->d_name); snprintf(to, sizeof(to), "%s.swap", from);
        FILE *in = fopen(from, "rb"), *out = fopen(to, "wb"); char buf[4096]; size_t n;
        while (in && out && (n = fread(buf, 1, sizeof(buf), in)) > 0) fwrite(buf, 1, n, out);
        if (in) fclose(in); if (out) fclose(out);
        struct timespec t[2] = {{2000000000, 0}, {2000000000, 0}}; (void)utimensat(AT_FDCWD, to, t, 0); (void)rename(to, from);
    }
    if (d) closedir(d);
}
static uint32_t record_target = 1;
/* Install record + stored manifest of a game folder (files already on disk). */
static int record(const char *game, uint32_t appid, int count, char **names)
{
    SteamManifest m; memset(&m, 0, sizeof(m));
    m.depot_id = appid + 1; m.gid = 77; m.file_count = (uint32_t)count;
    m.files = memory_calloc((size_t)count ? (size_t)count : 1u, sizeof(*m.files));
    size_t strings = 0;
    for (int i = 0; i < count; ++i) strings += strlen(names[i]) + 1;
    m.strings = memory_alloc(strings ? strings : 1); m.strings_size = strings;
    if (!m.files || !m.strings) return -1;
    size_t at = 0;
    for (int i = 0; i < count; ++i) {
        char path[2048]; struct stat st;
        snprintf(path, sizeof(path), "%s/%s", game, names[i]);
        memcpy(m.strings + at, names[i], strlen(names[i]) + 1);
        m.files[i].name = m.strings + at; at += strlen(names[i]) + 1;
        m.files[i].size = !stat(path, &st) ? (uint64_t)st.st_size : 0;
        m.total_original += m.files[i].size;
    }
    char meta[2048];
    snprintf(meta, sizeof(meta), "%s/" INSTALL_META, game);
    (void)mkdir(meta, 0700);
    int rc = install_manifest_save(game, &m);
    memory_free(m.files); memory_free(m.strings);
    if (rc) return -1;
    InstallRecord r; memset(&r, 0, sizeof(r));
    r.appid = appid; r.state = INSTALL_INSTALLED; r.target_id = record_target; r.depot_count = 1; r.build_id = 7;
    r.depots[0].depot_id = appid + 1; r.depots[0].manifest_gid = r.depots[0].target_gid = 77; r.depots[0].size = m.total_original;
    return install_record_save(game, &r);
}

static long long num(int argc, char **argv, const char *key, long long fallback);
static const char *opt(int argc, char **argv, const char *key, const char *fallback);
/* GOG game (docs/GOG_LAUNCH.md): stored GOG package model (format 3), gog-game.bin (options gog_exe, gog_workdir, gog_args,
 * gog_flags, product, gog_lang) and the install record (gog_updated = its updated_utc). */
static int gog_record(const char *game, uint32_t appid, int count, char **names, int argc, char **argv)
{
    EpicManifest m; memset(&m, 0, sizeof(m));
    m.version = 2; m.format = EPIC_MANIFEST_GOG; m.file_count = (uint32_t)count; m.body_sha[0] = 0x47;
    size_t strings = 64;
    for (int i = 0; i < count; ++i) strings += strlen(names[i]) + 1;
    m.files = memory_calloc((size_t)count ? (size_t)count : 1u, sizeof(*m.files));
    m.strings = memory_calloc(1, strings); m.strings_size = strings;
    if (!m.files || !m.strings) return -1;
    size_t at = 1;
    m.app_name = m.build_version = m.launch_exe = m.launch_command = m.strings;
    for (int i = 0; i < count; ++i) {
        char path[2048]; struct stat st;
        snprintf(path, sizeof(path), "%s/%s", game, names[i]);
        memcpy(m.strings + at, names[i], strlen(names[i]) + 1);
        m.files[i].name = m.strings + at; at += strlen(names[i]) + 1; m.files[i].install_tags = m.strings;
        m.files[i].size = !stat(path, &st) ? (uint64_t)st.st_size : 0; m.files[i].flags = EPIC_FILE_HASH_MD5;
    }
    char meta[2048];
    snprintf(meta, sizeof(meta), "%s/" INSTALL_META, game);
    (void)mkdir(meta, 0700);
    int rc = epic_install_manifest_save(game, appid, &m);
    epic_stored_free(&m);
    if (rc) return -1;
    GogInstallInfo *info = memory_calloc(1, sizeof(*info));
    if (!info) return -1;
    info->id = appid; info->flags = (uint32_t)num(argc, argv, "gog_flags", 3); info->product = (uint64_t)num(argc, argv, "product", 1207658930);
    snprintf(info->build_id, sizeof(info->build_id), "5001"); snprintf(info->version_name, sizeof(info->version_name), "1.0");
    snprintf(info->client_id, sizeof(info->client_id), "51153410217180642"); snprintf(info->language, sizeof(info->language), "%s", opt(argc, argv, "gog_lang", "pl-PL"));
    snprintf(info->install_dir, sizeof(info->install_dir), "Sugar Game");
    snprintf(info->launch_exe, sizeof(info->launch_exe), "%s", opt(argc, argv, "gog_exe", "bin/Game.exe"));
    snprintf(info->working_dir, sizeof(info->working_dir), "%s", opt(argc, argv, "gog_workdir", ""));
    snprintf(info->arguments, sizeof(info->arguments), "%s", opt(argc, argv, "gog_args", ""));
    rc = gog_install_info_save(game, info);
    memory_free(info);
    if (rc) return -1;
    InstallRecord r; memset(&r, 0, sizeof(r));
    r.appid = appid; r.state = INSTALL_INSTALLED; r.target_id = 1; r.depot_count = 1; r.build_id = 7;
    r.depots[0].depot_id = appid; r.depots[0].manifest_gid = r.depots[0].target_gid = 0x4747;
    r.updated_utc = (uint64_t)num(argc, argv, "gog_updated", 0);   /* O9: the GOG keys' time stamp (the install's last change) */
    return install_record_save(game, &r);
}
static int epic_record(const char *game, uint32_t appid, int count, char **names, int argc, char **argv)
{
    EpicManifest m; memset(&m, 0, sizeof(m));
    m.version = 18; m.feature_level = 18; m.format = 1; m.file_count = (uint32_t)count;
    m.body_sha[0] = 0x42;
    size_t strings = 64;
    for (int i = 0; i < count; ++i) strings += strlen(names[i]) + 1;
    m.files = memory_calloc((size_t)count ? (size_t)count : 1u, sizeof(*m.files));
    m.strings = memory_calloc(1, strings); m.strings_size = strings;
    if (!m.files || !m.strings) return -1;
    size_t at = 1;
    m.app_name = m.build_version = m.launch_exe = m.launch_command = m.strings;
    for (int i = 0; i < count; ++i) {   /* names sorted by the caller (as the parser keeps them) */
        char path[2048]; struct stat st;
        snprintf(path, sizeof(path), "%s/%s", game, names[i]);
        memcpy(m.strings + at, names[i], strlen(names[i]) + 1);
        m.files[i].name = m.strings + at; at += strlen(names[i]) + 1; m.files[i].install_tags = m.strings;
        m.files[i].size = !stat(path, &st) ? (uint64_t)st.st_size : 0;
    }
    char meta[2048];
    snprintf(meta, sizeof(meta), "%s/" INSTALL_META, game);
    (void)mkdir(meta, 0700);
    int rc = epic_install_manifest_save(game, appid, &m);
    epic_stored_free(&m);
    if (rc) return -1;
    EpicInstallInfo *info = memory_calloc(1, sizeof(*info));
    if (!info) return -1;
    info->id = appid; info->flags = (uint32_t)num(argc, argv, "epicflags", 64); info->eos = (uint32_t)num(argc, argv, "eos", 0);
    snprintf(info->app_name, sizeof(info->app_name), "%s", opt(argc, argv, "app", "Sugar"));
    snprintf(info->namespace_id, sizeof(info->namespace_id), "%s", opt(argc, argv, "ns", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"));
    snprintf(info->catalog_item_id, sizeof(info->catalog_item_id), "%s", opt(argc, argv, "catalog", "cccccccccccccccccccccccccccccccc"));
    snprintf(info->build_version, sizeof(info->build_version), "1.0.0");
    snprintf(info->launch_exe, sizeof(info->launch_exe), "%s", opt(argc, argv, "launch_exe", "Bin/Game.exe"));
    snprintf(info->launch_command, sizeof(info->launch_command), "%s", opt(argc, argv, "command", "-nosplash"));
    snprintf(info->launch_args, sizeof(info->launch_args), "%s", opt(argc, argv, "extra", ""));
    rc = epic_install_info_save(game, info);
    memory_free(info);
    if (rc) return -1;
    InstallRecord r; memset(&r, 0, sizeof(r));
    r.appid = appid; r.state = INSTALL_INSTALLED; r.target_id = 1; r.depot_count = 1; r.build_id = 7;
    r.depots[0].depot_id = appid; r.depots[0].manifest_gid = r.depots[0].target_gid = 0x4242;
    return install_record_save(game, &r);
}

int main(int argc, char **argv)
{
    if (argc < 3) return 2;
    setvbuf(stdout, NULL, _IOLBF, 0);
#if PS5PCGL_STEAM_ONLINE
    shim_tracked=(int)num(argc,argv,"console",1);
#endif
    char legacy[1024], data[1024], homebrew[1024], prospero[1024], app0[1024];
    snprintf(legacy, sizeof(legacy), "%s/download0/ps5steam", argv[1]);
    snprintf(data, sizeof(data), "%s/data/ps5steam", argv[1]);
    snprintf(homebrew, sizeof(homebrew), "%s/homebrew", argv[1]);
    snprintf(prospero, sizeof(prospero), "%s/prospero", argv[1]);
    snprintf(app0, sizeof(app0), "%s/app0", argv[1]);
    app_paths_set_roots_for_test(legacy, data, homebrew, prospero, app0);
    AppPathsReport paths;
    if (app_paths_init(num(argc, argv, "nodata", 0) ? 0 : 1, &paths) < 0) { fprintf(stderr, "app_paths_init %d\n", errno); return 3; }
    (void)runtime_launch_init();
    if (opt(argc, argv, "fs", NULL)) app_paths_fs_name_for_test(opt(argc, argv, "fs", NULL));   /* O10: every statfs answers this */
    if (num(argc, argv, "swap_manifest", 0)) game_launch_start_files_hook_for_test(swap_manifests);
    const char *cmd = argv[2];
    fake.appid = (uint32_t)num(argc, argv, "appid", 220);
    /* fixes=1: a fixes table of our own for Steam 220 in place of the generated one (PEERS C40, src/game_fixes.c). */
    static const GameFix fix_rows[] = {{GAME_FIX_ENV, "DXVK_FIXTEST", "", "1"}, {GAME_FIX_ENV, "MESA_EXTENSION_MAX_YEAR", "", "2003"},
                                       {GAME_FIX_DLL, "winmm", "", "n,b"}, {GAME_FIX_DLL, "d3dx9_43", "", "n"}, {GAME_FIX_DLL, "ddraw", "", "n,b"},
                                       {GAME_FIX_ARGS, "", "", "-fixarg 1"}, {GAME_FIX_ARGS, "", "", "-windowed"},
                                       {GAME_FIX_REG_USER, "Software\\\\Wine", "Version", "\"win7\""},
                                       {GAME_FIX_REG_SYSTEM, "Software\\\\FixTest", "Lang", "dword:00000001"},
                                       {GAME_FIX_ARGS, "", "", "-epicfix"}, {GAME_FIX_ARGS, "", "", "-gogfix"},
                                       {GAME_FIX_REG_USER, "Software\\\\GogFix", "On", "dword:00000001"}, {0, "", "", ""}};
    /* review: an Epic game by its appName (epicrecord: "Sugar") and a GOG game by its product id (gogrecord: 1207658930) */
    static const GameFixGame fix_games[] = {{PROVIDER_STEAM, 220, NULL, 0, 9}, {PROVIDER_EPIC, 0, "Sugar", 9, 1},
                                            {PROVIDER_GOG, 1207658930u, NULL, 10, 2}, {255, 0, NULL, 0, 0}};
    if (num(argc, argv, "fixes", 0)) game_fixes_table_for_test(fix_games, 3, fix_rows);
    fake.game = opt(argc, argv, "game", "");
    fake.locate = (int)num(argc, argv, "locate", 0);
    fake.owns = (int)num(argc, argv, "owns", 1);
    fake.stub_appid = (uint32_t)num(argc, argv, "stub_appid", 0);
    fake.owns_stub = (int)num(argc, argv, "owns_stub", 0);
    fake.steamid = (uint64_t)num(argc, argv, "steamid", 76561198000000001LL);
    fake.branch = opt(argc, argv, "branch", "");
    fake.appinfo = (int)num(argc, argv, "appinfo", 0);
    fake.exe = opt(argc, argv, "exe", "");
    fake.args = opt(argc, argv, "args", "");
    fake.name = opt(argc, argv, "name", NULL);
    fake.langdepots = opt(argc, argv, "langdepots", NULL);
    fake.applangs = opt(argc, argv, "applangs", NULL);
    fake.dlc = (uint32_t)num(argc, argv, "dlc", 0);
    fake.dlc_owned = (int)num(argc, argv, "dlc_owned", 1);
    fake.cancel_stage = (int)num(argc, argv, "cancel_stage", 0);
    fake.land_exe = opt(argc, argv, "land_exe", NULL);
    fake.land_graphics = (int)num(argc, argv, "land_graphics", -1);
    fake.land_ddraw = (int)num(argc, argv, "land_ddraw", -1);
    fake.land_deadzone = (int)num(argc, argv, "land_deadzone", -1);
    lnc_code = (uint32_t)num(argc, argv, "lnc", 0);
    now_value = (uint64_t)num(argc, argv, "now", 1700000000LL);
    if (opt(argc, argv, "ui_lang", NULL)) (void)i18n_set_language(opt(argc, argv, "ui_lang", NULL));   /* runtime .20 [stall] texts */
    for (const char *p = opt(argc, argv, "installed", ""); *p && fake.installed_count < 16;) {
        fake.installed[fake.installed_count++] = (uint32_t)strtoul(p, NULL, 10);
        const char *comma = strchr(p, ','); if (!comma) break; p = comma + 1;
    }
    const char *listdlc = opt(argc, argv, "listdlc", NULL);
    if (listdlc && !strcmp(listdlc, "fail")) fake.listdlc_fail = 1;
    else for (const char *p = listdlc ? listdlc : ""; *p && fake.listdlc_count < 16;) {
        fake.listdlc[fake.listdlc_count++] = (uint32_t)strtoul(p, NULL, 10);
        const char *comma = strchr(p, ','); if (!comma) break; p = comma + 1;
    }
    GameLaunchOps ops;
    ops_init(&ops, (int)num(argc, argv, "backend", 1));
#if PS5PCGL_STEAM_ONLINE
    extern int fixture_blocked;fixture_blocked=(int)num(argc,argv,"playing_blocked",0);
    ops.online_call=fixture_online_call;ops.tile=(int)num(argc,argv,"online_tile",0);
    fixture_links=(int)num(argc,argv,"links",1);fixture_sync=(int)num(argc,argv,"sync_fail",0);
    fixture_race=(int)num(argc,argv,"race",0);ops.polish=fixture_race;
    if(!strcmp(cmd,"online-startup")){
        fixture_load=(int)num(argc,argv,"load",1);online_startup();
        printf("{\"rc\":0,\"warning\":%d,\"diag_bad\":%d,\"managed_end\":%llu}\n",online_warning(),diag_bad,managed());
        return 0;
    }
    if(!strcmp(cmd,"online-panel")){
        fixture_expect_warning=(int)num(argc,argv,"expect_warning",0);
        int rc=fixture_panel(fake.game,fake.steamid);
        printf("{\"rc\":%d,\"diag_bad\":%d,\"managed_end\":%llu}\n",rc,diag_bad,managed());
        return 0;
    }
    if(!strcmp(cmd,"online-recover")||!strcmp(cmd,"online-logout")){
        int rc=!strcmp(cmd,"online-logout")?online_logout():online_recover(fake.steamid);
        printf("{\"rc\":%d,\"warning\":%d,\"diag_bad\":0,\"managed_end\":%zu}\n",rc,online_warning(),(size_t)managed());
        return 0;
    }
#endif
    if (listdlc) ops.owned_dlc = f_owned_dlc;
    fake.installdir = opt(argc, argv, "installdir", NULL);
    if (num(argc, argv, "cloudfolders", 0)) ops.cloud_folders = f_cloud_folders;
    /* L2: options=<steam_path>[/<dlc off>,...] writes the game's .ps5steam/options.bin first */
    const char *options = opt(argc, argv, "options", NULL);
    if (options && fake.game && fake.game[0]) {
        InstallOptions io; memset(&io, 0, sizeof(io)); io.steam_path = (uint32_t)strtoul(options, NULL, 10);
        for (const char *p = strchr(options, '/'); p && *++p;) { (void)install_options_set_dlc(&io, (uint32_t)strtoul(p, NULL, 10), 0); p = strchr(p, ','); if (!p) break; }
        if (install_options_save(fake.game, &io)) { printf("{\"cmd\":\"options\",\"rc\":-1}\n"); return 0; }
    }
    const char *language = opt(argc, argv, "language", NULL);
    if (language) ops.language = strcmp(language, "-") ? language : NULL;
    /* runtime .37: Ustawienia's frame limit (GAME_FPS_LIMIT_*) and the overlay's corner / small size */
    ops.fps_limit = (uint8_t)num(argc, argv, "fpsdefault", 0); ops.hud_corner = (uint8_t)num(argc, argv, "hudcorner", 0);
    ops.switch_preset = (uint8_t)num(argc, argv, "switchdefault", 0);   /* 1.4.3: Ustawienia's keys after Create + Triangle */
    ops.hud_xl = (uint8_t)num(argc, argv, "hudxl", 0);
    ops.hud_small = (uint8_t)num(argc, argv, "hudsmall", 0);
    ops.refresh_120 = (uint8_t)num(argc, argv, "hzdefault", 0);   /* 1.4.4: Ustawienia's "Wyjście 120 Hz" */
    /* 1.4.5: the menu's light bar colour of a cover (coverappid=<appid> coverrgb=<0x00RRGGBB as a decimal>) */
    ops.cover_light_appid = (uint32_t)num(argc, argv, "coverappid", 0); ops.cover_light = (uint32_t)num(argc, argv, "coverrgb", (long long)GAME_COVER_LIGHT_NONE);
    if (num(argc, argv, "noinstalled", 0)) ops.installed = NULL;
    if (fake.applangs) { if (!strcmp(fake.applangs, "none")) fake.applangs = ""; ops.app_languages = f_app_languages; }
    shared_mode=(int)num(argc,argv,"family",0);if(shared_mode){ops.steam_access=f_access;if(fake.owns==1)fake.owns=2;}
    presence_mode = (int)num(argc, argv, "presence", 0);
    if (presence_mode == 1 || presence_mode == 2) ops.presence = f_presence;
    else if (presence_mode == 3) ops.presence = game_launch_presence_native;
    if (num(argc, argv, "epic", 0)) { ops.epic_session = f_epic_session; ops.epic_exchange = f_epic_exchange; ops.epic_ownership = f_epic_ownership; }
    overlay_mode = opt(argc, argv, "overlay", "none"); if (strcmp(overlay_mode, "none") && num(argc, argv, "epic", 0)) ops.epic_overlay = f_epic_overlay;
    deployment_mode = opt(argc, argv, "deployment", "none"); if (strcmp(deployment_mode, "none") && num(argc, argv, "epic", 0)) ops.epic_deployment = f_epic_deployment;
    epic_signed = (int)num(argc, argv, "epic_session", 1);
    if (num(argc, argv, "local", 0)) ops.local_info = f_local_info;
    local_steam = (uint32_t)num(argc, argv, "local_steam", 0); if (local_steam) ops.local_steam_appid = f_local_steam_appid;
    local_exe = opt(argc, argv, "local_exe", ""); local_arch = (int)num(argc, argv, "local_arch", 64);
    local_problem = (int)num(argc, argv, "local_problem", 0); local_fail = (int)num(argc, argv, "local_fail", 0);
    exchange_text = opt(argc, argv, "exchange", exchange_text);
    ovt_text = opt(argc, argv, "ovt", ovt_text);
    atomic_int cancel; atomic_init(&cancel, 0); fake.cancel = &cancel;
    printf("{\"cmd\":\"%s\",\"root_kind\":%d,", cmd, app_paths_root_kind());
    if (!strcmp(cmd, "gogrecord") && argc >= 4) {
        int n = 0; char *names[64];
        for (int i = 4; i < argc && n < 64; ++i) if (!strchr(argv[i], '=')) names[n++] = argv[i];
        printf("\"rc\":%d", gog_record(argv[3], fake.appid, n, names, argc, argv));
    } else if (!strcmp(cmd, "epicrecord") && argc >= 4) {
        int n = 0; char *names[64];
        for (int i = 4; i < argc && n < 64; ++i) if (!strchr(argv[i], '=')) names[n++] = argv[i];
        printf("\"rc\":%d", epic_record(argv[3], fake.appid, n, names, argc, argv));
    } else if (!strcmp(cmd, "record") && argc >= 4) {
        int n = 0; char *names[64];
        for (int i = 4; i < argc && n < 64; ++i) if (!strchr(argv[i], '=')) names[n++] = argv[i];
        record_target = (uint32_t)num(argc, argv, "target", 1);
        printf("\"rc\":%d", record(argv[3], fake.appid, n, names));
    } else if (!strcmp(cmd, "override")) {
        /* Player choices stored in the profile before a launch. */
        GameProfile *p = memory_calloc(1, sizeof(*p));
        int rc = p ? profile_read(fake.appid, p) : -1;
        if (rc >= 0) {
            const char *exe = opt(argc, argv, "exe_override", NULL);
            if (exe) {
                snprintf(p->executable, sizeof(p->executable), "%s", exe);
                p->overrides |= GAME_OVERRIDE_EXECUTABLE;
                p->executable_picked = 0;   /* a record written before the editor stored explicit choices */
            }
            const char *player_args = opt(argc, argv, "arguments", NULL);
            if (player_args && game_profile_set_arguments(p, player_args)) rc = -1;
            const char *dir = opt(argc, argv, "working_dir", NULL);
            if (dir && game_profile_set_working_dir(p, dir)) rc = -1;
            long long compat = num(argc, argv, "compat", -1), input = num(argc, argv, "input", -1), preset = num(argc, argv, "preset", -1);
            if (compat >= 0) { p->compat = (uint8_t)compat; p->overrides |= GAME_OVERRIDE_COMPAT; }
            if (preset >= 0) (void)game_profile_apply_preset(p, (int)preset);
            if (input >= 0) { p->input_mode = (uint8_t)input; p->overrides |= GAME_OVERRIDE_INPUT; }
            long long deadzone = num(argc, argv, "deadzone", -1);
            if (deadzone >= 0) { p->deadzone = (uint8_t)deadzone; p->overrides |= GAME_OVERRIDE_INPUT; }
            long long trigger = num(argc, argv, "trigger_deadzone", -1), rumble = num(argc, argv, "rumble", -1);
            if (trigger >= 0) { p->trigger_deadzone = (uint8_t)trigger; p->overrides |= GAME_OVERRIDE_INPUT; }
            if (rumble >= 0) { p->rumble = (uint8_t)rumble; p->overrides |= GAME_OVERRIDE_INPUT; }
            long long v;   /* runtime .5 fields (record version 9) and the performance overlay */
            if ((v = num(argc, argv, "trigger_rumble", -1)) >= 0) p->trigger_rumble = (uint8_t)v;
            if ((v = num(argc, argv, "trigger_resistance", -1)) >= 0) p->trigger_resistance = (uint8_t)v;
            if ((v = num(argc, argv, "light_bar", -1)) >= 0) p->light_bar = (uint8_t)v;
            if ((v = num(argc, argv, "windows_language", -1)) >= 0) p->windows_language = (uint8_t)v;
            if ((v = num(argc, argv, "pad_switch", -1)) >= 0) p->pad_switch = (uint8_t)v;
            if ((v = num(argc, argv, "input_switch", -1)) >= 0) p->input_switch = (uint8_t)v;
            if ((v = num(argc, argv, "switch_preset", -1)) >= 0) p->switch_preset = (uint8_t)v;
            if ((v = num(argc, argv, "show_fps", -1)) >= 0) p->runtime.show_fps = (uint8_t)v;
            /* runtime .19 fields (record version 12) */
            if ((v = num(argc, argv, "players", -1)) >= 0) p->players = (uint8_t)v;
            if ((v = num(argc, argv, "audio", -1)) >= 0) p->audio = (uint8_t)v;
            if ((v = num(argc, argv, "refresh", -1)) >= 0) p->refresh = (uint8_t)v;
            if ((v = num(argc, argv, "overlay", -1)) >= 0) p->overlay = (uint8_t)v;
            if ((v = num(argc, argv, "guard", -1)) >= 0) p->guard = (uint8_t)v;
            if ((v = num(argc, argv, "no_frame", -1)) >= 0) p->no_frame = (uint8_t)v;
            if ((v = num(argc, argv, "children", -1)) >= 0) p->children = (uint8_t)v;   /* runtime .23 (record version 13) */
            if ((v = num(argc, argv, "dxvk", -1)) >= 0) p->dxvk = (uint8_t)v;           /* runtime .23 (record version 14, C37) */
            if ((v = num(argc, argv, "d3dx", -1)) >= 0) p->d3dx = (uint8_t)v;           /* 1.2.8 (record version 15) */
            if ((v = num(argc, argv, "fps_limit", -1)) >= 0) p->fps_limit = (uint8_t)v; /* runtime .37 (the profile's sidecar) */
            if ((v = num(argc, argv, "sud", -1)) >= 0) p->sud = (uint8_t)v;             /* 1.4.5 ("<stem>.d.bin") */
            if ((v = num(argc, argv, "cpu_cores", -1)) >= 0) p->cpu_cores = (uint8_t)v;
            for (int b = 0; b < GAME_PROFILE_BUTTONS; ++b) {   /* bind_<button>=<binding word>: a player's key (custom preset) */
                char key[32]; snprintf(key, sizeof(key), "bind_%s", game_button_token(b));
                if ((v = num(argc, argv, key, -1)) >= 0) { p->buttons[b] = (uint16_t)v; p->preset = GAME_PRESET_CUSTOM; p->overrides |= GAME_OVERRIDE_INPUT; }
            }
            for (int k = 0; k < GAME_PROFILE_STICK_KEYS; ++k) {
                char key[32]; snprintf(key, sizeof(key), "bind_%s", game_stick_key_token(k));
                if ((v = num(argc, argv, key, -1)) >= 0) { p->stick_keys[k] = (uint16_t)v; p->preset = GAME_PRESET_CUSTOM; p->overrides |= GAME_OVERRIDE_INPUT; }
            }
            if ((v = num(argc, argv, "env_fill", -1)) >= 0)
                for (unsigned i = 0; i < (unsigned)v && i < GAME_PROFILE_ENV; ++i) { int code; char e[32]; snprintf(e, sizeof(e), "PW_FILL%u=1", i); if (game_profile_set_env(p, i, e, &code)) rc = -1; }
            /* night 2026-11-16: the profile's own env lines (env_a, env_b), CPU choice, desktop size */
            const char *env_lines[2] = {opt(argc, argv, "env_a", NULL), opt(argc, argv, "env_b", NULL)};
            for (unsigned i = 0; i < 2; ++i) { int code; if (env_lines[i] && game_profile_set_env(p, i, env_lines[i], &code)) rc = -1; }
            if ((v = num(argc, argv, "cpu", -1)) >= 0) p->runtime.cpu = (uint8_t)v;
            if ((v = num(argc, argv, "desktop_w", -1)) >= 0) p->runtime.desktop_width = (uint16_t)v;
            if ((v = num(argc, argv, "desktop_h", -1)) >= 0) p->runtime.desktop_height = (uint16_t)v;
            long long graphics = num(argc, argv, "graphics", -1);
            if (graphics >= 0) { p->graphics = (uint8_t)graphics; p->overrides |= GAME_OVERRIDE_GRAPHICS; }
            long long ddraw = num(argc, argv, "ddraw", -1);
            if (ddraw >= 0) p->ddraw = (uint8_t)ddraw;
            long long game_language = num(argc, argv, "game_language", -1);
            if (game_language >= 0 && game_profile_set_language(p, (unsigned)game_language)) rc = -1;
            if (rc >= 0) rc = profile_write(p);
        }
        memory_free(p);
        printf("\"rc\":%d", rc);
    } else if (!strcmp(cmd, "move")) {
        /* move src=<target id> dst=<target id>: install_move between <work>/data (internal) and <work>/mnt/{usbN,extN}
         * (plain folders), move transactions in <work>/move-private; prints the game folder on the destination. */
        char internal[1024], mnt[1024], priv[1024], slot[1100];
        snprintf(internal, sizeof(internal), "%s/data", argv[1]); snprintf(mnt, sizeof(mnt), "%s/mnt", argv[1]);
        snprintf(priv, sizeof(priv), "%s/move-private", argv[1]);
        (void)mkdir(mnt, 0755); (void)mkdir(priv, 0700);
        const char *slots[] = {"usb0", "ext0", "ext1"};
        for (unsigned i = 0; i < 3; ++i) { snprintf(slot, sizeof(slot), "%s/%s", mnt, slots[i]); (void)mkdir(slot, 0755); }
        storage_targets_set_roots_for_test(internal, mnt, 0); install_store_set_private_dir(priv);
        StorageTargetList *l = memory_calloc(1, sizeof(*l)); int rc = -1, e = ENOMEM; char dir[1024] = "";
        if (l) {
            (void)storage_targets_refresh(l);
            const StorageTarget *from = storage_targets_find(l, (uint32_t)num(argc, argv, "src", 1)), *to = storage_targets_find(l, (uint32_t)num(argc, argv, "dst", 33));
            rc = install_move(from, to, fake.appid, 0, &cancel); e = errno;
            if (!rc && install_game_dir(to->games, fake.appid, dir, sizeof(dir))) dir[0] = 0;
            memory_free(l);
        }
        printf("\"rc\":%d,\"errno\":%d,", rc, rc ? e : 0); json_text("dir", dir);
    } else if (!strcmp(cmd, "prepare") || !strcmp(cmd, "start")) {
        GameLaunchReport prepared, started;
        memset(&started, 0, sizeof(started));
        int rc = game_launch_prepare(&ops, fake.appid, &cancel, &prepared), rs = -2;
#if PS5PCGL_STEAM_ONLINE
        if(!rc&&num(argc,argv,"late_forget",0))game_launch_forget(NULL,fake.appid,fake.game);
        if(!rc&&num(argc,argv,"stale",0)){
            char path[1200],prefix[1024];assert(!app_paths_build(APP_PATH_PW_PREFIX,fake.appid,NULL,prefix,sizeof(prefix)));
            snprintf(path,sizeof(path),"%s/drive_c/ps5pcgl/online-session.txt",prefix);
            int fd=open(path,O_WRONLY);assert(fd>=0&&pwrite(fd,"1600000000",10,8)==10&&!close(fd));
            snprintf(path,sizeof(path),"%s/drive_c/ps5pcgl/online-launch.txt",prefix);
            const char social[]="written=1600000000\ninvite=42\n";
            assert(runtime_write_atomic(path,social,sizeof(social)-1,0600)>=0);
        }
        printf("\"raced\":%d,\"warning\":%d,\"option_errors\":%d,",fixture_finish_race(),online_warning(),option_errors);
#endif
        print_report("prepare", rc, &prepared);
        if (!strcmp(cmd, "start") && !rc) {
            fake.steamid = (uint64_t)num(argc, argv, "steamid_start", (long long)fake.steamid);   /* signed out meanwhile */
            rs = game_launch_start(&ops, fake.appid, (int)num(argc, argv, "origin", RUNTIME_ORIGIN_LIBRARY), &prepared, &started);
            printf(","); print_report("start", rs, &started);
            printf(",\"launches\":%u,", launches); json_text("argv", launch_argv);
            printf(",\"presence_calls\":%u,", presence_calls); json_text("presence", presence_trace);
        }
        printf(",\"cloud_calls\":%d,\"cloud_steamid\":%llu,\"cloud_prefix\":\"%s\"", fake.cloud_calls, (unsigned long long)fake.cloud_steamid, fake.cloud_prefix);
        printf(",\"listdlc_calls\":%d,\"landed\":%d,\"exchange_calls\":%d,\"ownership_calls\":%d,\"overlay_calls\":%d,\"deployment_calls\":%d,\"deploy_stage\":%d,\"deploy_failed\":%d", fake.listdlc_calls, fake.landed, exchange_calls, ownership_calls, overlay_calls, deployment_calls, deploy_stage, deploy_failed);
        printf(",\"steam2_stage\":%d,\"steam2_failed\":%d,\"sibling_stage\":%d", steam2_stage, steam2_failed, sibling_stage);
        printf(",\"fs\":[");
        for (int i = 0; i < fs_count; ++i) printf("%s%d", i ? "," : "", fs_stage[i]);
        printf("],\"start_files\":[");
        for (int i = 0; i < start_files_count; ++i) printf("%s%d", i ? "," : "", start_files[i]);
        printf("],\"start_files_failed\":%d,\"start_files_ms\":%d", start_files_failed, start_files_ms);
        printf(",\"gog_script\":[%d,%d]", gog_script_stage, gog_script_failed);
        static const char *const peer_names[12] = {"engine_rule", "processors", "steam_env", "udk", "recipe", "locale", "wined3d", "switches",
                                                   "cef_proxy", "redist_msi", "game_fixes", "dxvk3"};
        for (int k = 0; k < 12; ++k) {
            printf(",\"%s\":[", peer_names[k]);
            for (int i = 0; i < peer_count[k]; ++i) printf("%s%d", i ? "," : "", peer_stage[k][i]);
            printf("],\"%s_failed\":%d", peer_names[k], peer_failed[k]);
        }
        printf(",\"stages\":[");
        for (int i = 0; i < stage_count; ++i) printf("%s%d", i ? "," : "", stage_trace[i]);
        printf("],\"registry\":[");
        for (int i = 0; i < registry_count; ++i) printf("%s%d", i ? "," : "", registry_trace[i]);
        printf("],\"registry_error\":%d,\"tuning_events\":%d,\"fallback_events\":%d", registry_error, tuning_events, graphics_fallback_events);
        printf(",\"failed_code\":%d,\"failed_error\":%d,\"prefix_progress\":%d,\"last_done\":%llu,\"last_total\":%llu,", failed_code,
               failed_error, fake.prefix_progress, (unsigned long long)fake.last_done, (unsigned long long)fake.last_total);
        print_profile(fake.appid);
    } else if (!strcmp(cmd, "recover")) {
        RuntimeReturnArgs back; memset(&back, 0, sizeof(back));
        int from = argc > 3 ? runtime_launch_parse_return(argc - 3, argv + 3, &back) : 0;
        RuntimeJournal j; RuntimeSessionReport s; memset(&j, 0, sizeof(j)); memset(&s, 0, sizeof(s));
        int rc = runtime_launch_recover(&fake_backend, from == 1 ? &back : NULL, &j, &s), fr = -2;
        uint8_t console_model = 0, changes = 0;
        int memfix = !rc ? game_launch_memory_offer(&ops, &j, &s) : -1;   /* 1.4.5: before the finish */
        GameLaunchHandoff handoff = {0};
        if (!rc) fr = game_launch_finish(&j, &s, &console_model, &changes, &handoff);
        if (handoff.appid) {
            GameLaunchReport prepared, started;
            ops.handoff = &handoff;
            int pre = game_launch_prepare(&ops, handoff.appid, &cancel, &prepared);
            print_report("continue_prepare", pre, &prepared); printf(",");
            if (!pre) {
                ops.handoff = NULL;
                int start = game_launch_start(&ops, handoff.appid, j.origin, &prepared, &started);
                print_report("continue_start", start, &started); printf(",");
            }
        }
        printf("\"rc\":%d,\"finish\":%d,\"appid\":%u,\"outcome\":%d,\"state\":%d,\"console_model\":%u,\"memfix\":%d,\"changes\":%u,"
               "\"launcher_exit\":%u,", rc, fr, j.appid, j.outcome, j.state, (unsigned)console_model, memfix, (unsigned)changes,
               (unsigned)s.launcher_exit);
        print_profile(j.appid ? j.appid : fake.appid);
    } else if (!strcmp(cmd, "memfix") && argc >= 4) {   /* 1.4.5: the player's answer (1 Yes, 0 No) */
        errno = 0;
        int rc = game_launch_memory_fix(fake.appid, atoi(argv[3]));
        printf("\"rc\":%d,\"errno\":%d,", rc, rc ? errno : 0);
        print_profile(fake.appid);
    } else if (!strcmp(cmd, "memfix_reset")) {
        printf("\"rc\":%d,", game_launch_profile_reset(fake.appid));
        print_profile(fake.appid);
    } else if (!strcmp(cmd, "release") && argc >= 4) {
        int rc = game_launch_release(&ops, fake.appid, fake.game, atoi(argv[3]));
        printf("\"rc\":%d,", rc);
        print_profile(fake.appid);
    } else if (!strcmp(cmd, "forget")) {
        game_launch_forget(&ops, fake.appid, fake.game);
        printf("\"rc\":0,");
        print_profile(fake.appid);
    } else if (!strcmp(cmd, "tile")) {
        static uint32_t cover[180 * 270];
        for (unsigned i = 0; i < 180u * 270u; ++i) cover[i] = 0x00336699u + i % 7u;
        ops.tile_template = opt(argc, argv, "template", NULL);
        PsfwdTileReport r;
        int with_cover = (int)num(argc, argv, "cover", 1);
        errno = 0;
        int rc = game_launch_tile(&ops, fake.appid, fake.name, with_cover ? cover : NULL, with_cover ? 180 : 0, with_cover ? 270 : 0, &r);
        printf("\"rc\":%d,\"errno\":%d,\"title\":\"%s\",\"replaced\":%d,\"smp_state\":%d", rc, rc < 0 ? errno : 0, r.title_id, r.replaced, r.smp_state);
    } else if (!strcmp(cmd, "cleanup")) {
        unsigned dropped = 77;
        errno = 0;
        int rc = game_launch_profiles_cleanup(&ops, &dropped);
        printf("\"rc\":%d,\"errno\":%d,\"dropped\":%u", rc, rc < 0 ? errno : 0, dropped);
    } else if (!strcmp(cmd, "profile")) {
        print_profile(fake.appid);
    } else if (!strcmp(cmd, "languages")) {
        GameLanguageInfo li; errno = 0;
        int rc = game_launch_languages(&ops, fake.appid, (int)num(argc, argv, "network", 1), &li);
        printf("\"rc\":%d,\"errno\":%d,\"supported\":%u,\"source\":%u,\"choice\":%u,\"reason\":%u,\"wanted\":\"%s\",\"effective\":\"%s\",",
               rc, rc ? errno : 0, li.supported, li.source, li.choice, li.reason, li.wanted, li.effective);
        json_text("note", li.note); printf(",\"applangs_calls\":%d,\"choices\":[", fake.applangs_calls);
        for (unsigned i = 0; i < li.choice_count; ++i) printf("%s\"%s\"", i ? "," : "", steamworks_language_choice(li.choices[i]));
        printf("]");
    } else if (!strcmp(cmd, "langchoice")) {
        printf("\"choice\":%u", game_launch_language_choice(NULL, fake.appid));
    } else if (!strcmp(cmd, "edit")) {
        /* Editor snapshot taken before a release hook (verify/update) ran, saved afterwards. */
        GameProfile *snap = memory_calloc(1, sizeof(*snap));
        int rc = snap ? profile_read(fake.appid, snap) : -1;
        if (rc >= 0) {
            if (num(argc, argv, "release", 1)) (void)game_launch_release(&ops, fake.appid, fake.game, 3);
            if (num(argc, argv, "controls", 1)) {
                (void)game_profile_apply_preset(snap, (int)num(argc, argv, "preset", GAME_PRESET_WASD_MOUSE));
                snap->overrides |= GAME_OVERRIDE_INPUT;
            }
            /* As the editor does it (ui_bridge edit_set): 0 = automatic clears the override. */
            long long graphics = num(argc, argv, "graphics", -1), ddraw = num(argc, argv, "ddraw", -1);
            if (graphics == 0) { snap->overrides &= ~(uint32_t)GAME_OVERRIDE_GRAPHICS; snap->graphics = 0; }
            else if (graphics > 0) { snap->graphics = (uint8_t)graphics; snap->overrides |= GAME_OVERRIDE_GRAPHICS; }
            if (ddraw >= 0) snap->ddraw = (uint8_t)ddraw;
            long long cloud_off = num(argc, argv, "cloud_off", -1), steam = num(argc, argv, "steam", -1);
            if (cloud_off >= 0) snap->cloud_off = (uint8_t)cloud_off;
            if (steam >= 0) snap->steam_mode = (uint8_t)steam;
            long long wine_debug = num(argc, argv, "wine_debug", -1);
            if (wine_debug >= 0) snap->wine_debug = (uint8_t)wine_debug;
            const char *channels = opt(argc, argv, "wine_channels", NULL);   /* "-" removes the own list */
            if (channels) { memset(snap->wine_channels, 0, sizeof(snap->wine_channels)); if (strcmp(channels, "-")) snprintf(snap->wine_channels, sizeof(snap->wine_channels), "%s", channels); }
            /* "Profil gry": launch choices and runtime options (game_profile setters, as the bridge). */
            const char *exe = opt(argc, argv, "exe_pick", NULL), *args = opt(argc, argv, "args_text", NULL), *dir = opt(argc, argv, "dir_pick", NULL);
            if (exe && game_profile_set_executable(snap, exe, (uint8_t)num(argc, argv, "exe_arch", 0))) rc = -1;
            if (num(argc, argv, "exe_auto", 0)) (void)game_profile_set_executable(snap, NULL, 0);
            if (args && game_profile_set_arguments(snap, args)) rc = -1;
            if (num(argc, argv, "args_auto", 0)) (void)game_profile_set_arguments(snap, NULL);
            if (dir && game_profile_set_working_dir(snap, dir)) rc = -1;
            if (num(argc, argv, "dir_auto", 0)) (void)game_profile_set_working_dir(snap, NULL);
            const char *desktop = opt(argc, argv, "rt_desktop", NULL);
            if (desktop) { unsigned w = 0, h = 0; sscanf(desktop, "%ux%u", &w, &h); snap->runtime.desktop_width = (uint16_t)w; snap->runtime.desktop_height = (uint16_t)h; }
            long long fps = num(argc, argv, "rt_fps", -1), cpu = num(argc, argv, "rt_cpu", -1), view = num(argc, argv, "rt_view", -1);
            if (fps >= 0) snap->runtime.show_fps = (uint8_t)fps;
            if (cpu >= 0) snap->runtime.cpu = (uint8_t)cpu;
            if (view >= 0) snap->runtime.view = (uint8_t)view;
            const char *env = opt(argc, argv, "env", NULL);
            if (env) { int code = 0; if (game_profile_set_env(snap, (unsigned)num(argc, argv, "env_slot", 0), env, &code)) rc = -1; }
            /* "Sterowanie" (ui_bridge edit_set): dead zone / rumble are control choices, the runtime .5 extras are not. */
            long long v;
            if ((v = num(argc, argv, "trigger_deadzone", -1)) >= 0) { snap->trigger_deadzone = (uint8_t)v; snap->overrides |= GAME_OVERRIDE_INPUT; }
            if ((v = num(argc, argv, "rumble", -1)) >= 0) { snap->rumble = (uint8_t)v; snap->overrides |= GAME_OVERRIDE_INPUT; }
            if ((v = num(argc, argv, "trigger_rumble", -1)) >= 0) snap->trigger_rumble = (uint8_t)v;
            if ((v = num(argc, argv, "trigger_resistance", -1)) >= 0) snap->trigger_resistance = (uint8_t)v;
            if ((v = num(argc, argv, "light_bar", -1)) >= 0) snap->light_bar = (uint8_t)v;
            if ((v = num(argc, argv, "input_switch", -1)) >= 0) snap->input_switch = (uint8_t)v;
            if ((v = num(argc, argv, "switch_preset", -1)) >= 0) snap->switch_preset = (uint8_t)v;
            if (num(argc, argv, "input_auto", 0)) snap->overrides &= ~(uint32_t)GAME_OVERRIDE_INPUT;
            snap->windows_language = (uint8_t)num(argc, argv, "windows_language", snap->windows_language);
            long long game_language = num(argc, argv, "game_language", -1);
            if (game_language >= 0 && game_profile_set_language(snap, (unsigned)game_language)) rc = -1;
            /* "Opcje runtime" of record versions 12-14 (ui_bridge edit_set: players .. no_frame, children, dxvk) */
            if ((v = num(argc, argv, "players", -1)) >= 0) snap->players = (uint8_t)v;
            if ((v = num(argc, argv, "audio", -1)) >= 0) snap->audio = (uint8_t)v;
            if ((v = num(argc, argv, "refresh", -1)) >= 0) snap->refresh = (uint8_t)v;
            if ((v = num(argc, argv, "overlay", -1)) >= 0) snap->overlay = (uint8_t)v;
            if ((v = num(argc, argv, "guard", -1)) >= 0) snap->guard = (uint8_t)v;
            if ((v = num(argc, argv, "no_frame", -1)) >= 0) snap->no_frame = (uint8_t)v;
            if ((v = num(argc, argv, "children", -1)) >= 0) snap->children = (uint8_t)v;
            if ((v = num(argc, argv, "dxvk", -1)) >= 0) snap->dxvk = (uint8_t)v;
            if ((v = num(argc, argv, "d3dx", -1)) >= 0) snap->d3dx = (uint8_t)v;           /* 1.2.8 (merge_edit regression) */
            if ((v = num(argc, argv, "fps_limit", -1)) >= 0) snap->fps_limit = (uint8_t)v; /* runtime .37 */
            if (rc >= 0) rc = game_launch_profile_edit(snap);
        }
        memory_free(snap);
        printf("\"rc\":%d,", rc);
        print_profile(fake.appid);
    } else if (!strcmp(cmd, "files")) {
        GameLaunchFiles *f = memory_calloc(1, sizeof(*f));
        int rc = f ? game_launch_list_files(&ops, fake.appid, f) : -1;
        printf("\"rc\":%d,\"files_total\":%u,\"dirs_total\":%u,\"files\":[", rc, f ? f->files_total : 0, f ? f->dirs_total : 0);
        for (unsigned i = 0; f && i < f->file_count; ++i) {
            printf("%s{", i ? "," : ""); json_text("path", f->files[i].path);
            printf(",\"size\":%llu,\"role\":%u,\"arch\":%u}", (unsigned long long)f->files[i].size, f->files[i].role, f->files[i].arch);
        }
        printf("],\"dirs\":[");
        for (unsigned i = 0; f && i < f->dir_count; ++i) { printf("%s\"", i ? "," : ""); for (const char *c = f->dirs[i]; *c; ++c) putchar(*c); printf("\""); }
        printf("]");
        memory_free(f);
    } else if (!strcmp(cmd, "windows_reset")) {
        errno = 0;
        int rc = game_launch_reset_windows(fake.appid);
        printf("\"rc\":%d,\"errno\":%d,", rc, rc < 0 ? errno : 0);
        print_profile(fake.appid);
    } else if (!strcmp(cmd, "purge")) {
        GameDataResult pr; int rc = game_launch_data_purge(fake.appid, &pr);
        printf("\"rc\":%d,", rc);
        print_profile(fake.appid);
    } else if (!strcmp(cmd, "last")) {
        SessionReason why; memset(&why, 0, sizeof(why));
        int rc = game_launch_last_session(fake.appid, &why);
        printf("\"rc\":%d,\"last\":{\"code\":%u,\"name\":\"%s\",\"vc\":%u,\"seconds\":%u,\"offset\":%llu,\"at\":%llu},", rc, why.code, why.name, why.vc_year, why.seconds,
               (unsigned long long)why.offset, (unsigned long long)why.at);
        print_profile(fake.appid);
    } else if (!strcmp(cmd, "reset")) {
        int rc = game_launch_profile_reset(fake.appid);
        printf("\"rc\":%d,", rc);
        print_profile(fake.appid);
    } else if (!strcmp(cmd, "corrupt")) {
        char dir[APP_PATHS_MAX], path[APP_PATHS_MAX + 40];
        int rc = app_paths_build(APP_PATH_GAME_PROFILES, 0, NULL, dir, sizeof(dir));
        snprintf(path, sizeof(path), "%s/steam-%u.bin", dir, fake.appid);
        FILE *f = rc ? NULL : fopen(path, "r+b");
        if (f) { fseek(f, 20, SEEK_SET); fputc(0x5a, f); fputc(0xa5, f); fclose(f); } else rc = -1;
        printf("\"rc\":%d", rc);
    } else printf("\"error\":\"usage\"");
    printf(",\"pad_diag\":%d,\"detected_stage7\":%d,\"ds_stage\":%d,\"ds_failed\":%d,\"switch_stage\":%d", pad_diag, detected_stage7, ds_stage, ds_failed, switch_stage);
    printf(",\"reason_stage\":%d,\"reason_vc\":%d,\"reset_stage\":%d,\"reset_failed\":%d", reason_stage, reason_vc, reset_stage, reset_failed);
    printf(",\"handoff_stage\":%d,\"handoff_failed\":%d", handoff_stage, handoff_failed);
    printf(",\"memfix_stage\":%d,\"memfix_failed\":%d", memfix_stage, memfix_failed);
    printf(",\"guard_stage\":%d,\"guard_failed\":%d,\"base_mask\":%d,\"base_failed\":%d", guard_stage, guard_failed, base_mask, base_failed);
    printf(",\"wheel_stage\":%d,\"wheel_failed\":%d", wheel_stage, wheel_failed);
    printf(",\"local_prepared\":%d,\"local_calls\":%d", local_prepared, local_calls);
    printf(",\"steam_local\":%d,\"steam_gate\":%d,\"steam_input\":%d,\"steam_input_value\":%d", steam_local, steam_gate, steam_input, steam_input_value);
    printf(",\"diag_bad\":%d,\"managed_end\":%llu}\n", diag_bad, managed());
    return 0;
}
