/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(ui): UI bridge: model of the UI 2.0 screens fed from the backend | Most UI: model ekranów UI 2.0 zasilany z backendu */
#include "ui_bridge.h"
#include "cover_image.h"
#include "i18n.h"
#include "library_sort.h"
#include "memory_budget.h"
#include "steamworks_layer.h"
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

enum { JOB_SAVE = 1, JOB_LOAD = 2, JOB_STORAGE = 4, JOB_PROFILES = 8,
       JOB_PREFS_LOAD = 16, JOB_PREFS_SAVE = 32, JOB_EDIT_LOAD = 64, JOB_EDIT_SAVE = 128,
       JOB_PREFLIGHT = 256, JOB_LAUNCH = 512, JOB_RECOVER = 1024, JOB_TILE = 2048, JOB_CLEANUP = 4096, JOB_EDIT_RESET = 8192,
       JOB_FILES = 16384, JOB_SGDB_STATE = 32768, JOB_SGDB_SAVE = 65536, JOB_SGDB_REMOVE = 131072,
       /* 2026-10-28: Home tile state, kept titles of the installed games, the game's languages ("Język gry") */
       JOB_TILE_STATUS = 262144, JOB_TITLES = 524288, JOB_LANGUAGES = 1048576,
       /* docs/I18N.md: ui-lang.txt after a change of "Język aplikacji" */
       JOB_LANG_SAVE = 2097152,
       /* night 2026-11-15 P3: "Resetuj Windows…" (docs/WINDOWS_RESET.md) */
       JOB_WINDOWS_RESET = 4194304,
       /* night 2026-11-15 L3: "Moje presety" (docs/GAME_PRESETS.md) */
       JOB_PRESET = 8388608,
       /* 1.4.3 review: the cloud mode of one game read afresh for a deferred upload; ui-perf.bin read again after a failed read */
       JOB_CLOUD_MODE = 16777216, JOB_PERF_READ = 33554432,
       /* 1.4.5: the result screen's memory fix answer (docs/GAME_PROFILES.md "Poprawka pamięci po awarii") */
       JOB_ONLINE = 67108864, JOB_ABANDON = 134217728,
       JOB_CONFIG = 268435456, JOB_MEMORY_FIX = 536870912 };
/* Jobs that write game profiles (a cloud mode read before they land is stale: cloud_mode_fresh). */
#define JOB_PROFILE_WRITES (JOB_EDIT_SAVE | JOB_EDIT_RESET | JOB_PRESET)
#define PERF_RETRY_MS 30000u   /* ui-perf.bin unreadable: the next read (prefs_poll) */
/* The preferences files a JOB_PREFS_SAVE writes: ui-prefs.bin, ui-perf.bin (runtime .37). */
enum { PREFS_FILE_MAIN = 1, PREFS_FILE_PERF = 2, PREFS_FILE_HZ = 4, PREFS_FILE_EXT = 8 };
/* Tile jobs (one at a time): "tile after install", "Utwórz kafelek", "Usuń kafelek". */
enum { TILE_AUTO, TILE_USER, TILE_REMOVE };
_Static_assert(sizeof(((UiGameDetail *)0)->last_name) == sizeof(((UiProfileSummary *)0)->last_name), "session reason name");
_Static_assert(UI_PATH_BYTES == GAME_PROFILE_PATH && UI_ARGS_BYTES == GAME_PROFILE_ARGUMENTS && UI_ENV_MAX == GAME_PROFILE_ENV &&
               UI_ENV_BYTES == GAME_PROFILE_ENV_ENTRY && UI_WINE_CHANNELS_BYTES == GAME_WINE_CHANNELS, "UiProfileEdit mirrors GameProfile");
/* Jobs that still run when the bridge stops: pending writes reach the disk. */
#define JOB_WRITES (JOB_CONFIG | JOB_ABANDON | JOB_SAVE | JOB_PREFS_SAVE | JOB_EDIT_SAVE | JOB_SGDB_SAVE | JOB_SGDB_REMOVE | JOB_LANG_SAVE)
enum { FAV_NONE, FAV_LOADING, FAV_LOADED, FAV_READONLY };

typedef struct {
    uint32_t appid, texture, used, state;
    uint64_t until;     /* UNAVAILABLE: retry after */
    uint32_t *pixels;   /* COVER_PIXELS, READY only */
    int wanted;         /* 0 not in the wish list, else its position + 1 (1 = most wanted) */
} CoverSlot;
typedef struct {
    uint32_t appid, texture, used, state;
    uint64_t until;     /* UNAVAILABLE: retry after */
    uint32_t *pixels;   /* width x height 0x00RRGGBB, READY only (handed over by the images worker) */
    unsigned width, height;
    uint8_t kind;       /* COVER_KIND_* */
    int wanted;
} LargeSlot;

struct UiBridge {
    UiBridgeOps ops;
    UiModel model, previous;
    uint64_t now;
    /* catalog window */
    uint64_t catalog_key, window_key;
    ContractApp rows[UI_WINDOW_MAX];
    /* installed + favourites tabs */
    UiGame *local;
    uint32_t local_count;
    uint64_t local_key;
    uint64_t carousel_key;
    /* favourites */
    UiFavorite *favorites;
    uint32_t favorite_count, favorite_revision;
    int favorite_state;
    char favorite_owner[21], favorite_file[40];
    /* installs and targets (published by the worker) */
    InstallScanEntry installed[UI_INSTALLED_MAX];
    unsigned installed_count;
    uint32_t installed_revision;
    uint64_t attention_key;
    uint8_t attention[UI_INSTALLED_MAX]; /* UI_CHECK_* by install table index */
    StorageTargetList targets;
    int targets_valid, storage_pending;
    uint64_t storage_at;
    /* covers */
    CoverSlot slots[UI_COVER_SLOTS];
    unsigned slot_limit;
    uint32_t cover_clock, texture_counter, want;
    uint64_t want_at;
    char cover_owner[21];
    CoverView *view;
    UiCoverStats stats;
    LargeSlot large[UI_LARGE_SLOTS];
    char large_owner[21];
    uint32_t large_want; uint8_t large_kind; uint64_t large_since;
    /* jump cache */
    uint32_t jump_first, jump_count;
    uint64_t jump_key;
    /* worker */
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t condition;
    int thread_started, stop;
    atomic_uint jobs;           /* written under lock, also sampled by the UI sync gate */
    unsigned char *save_buffer; size_t save_size; char save_file[40];
    char load_file[40]; unsigned char *load_buffer; size_t load_size; int load_rc, load_errno, load_done;
    int save_done, save_rc;
    StorageTargetList worker_targets;
    InstallScanEntry worker_scan[UI_INSTALLED_MAX];
    unsigned worker_scan_count;
    int storage_done, storage_rc;
    /* game profile summaries (details, "Ostatnio grane") */
    UiProfileSummary profiles[UI_PROFILE_MAX];
    uint32_t profile_count, profile_revision;
    uint64_t profile_key;
    int profile_pending;
    uint32_t worker_profile_ids[UI_PROFILE_MAX];
    unsigned worker_profile_request;
    UiProfileSummary worker_profiles[UI_PROFILE_MAX];
    unsigned worker_profile_count;
    int profiles_done;
    /* ---- WP-J2 ---- */
    int renderer_backend, gpu_build;
    /* preferences (ui-prefs.bin) */
    UiPrefs prefs;
    unsigned char prefs_out[UI_PREFS_FILE_SIZE], prefs_in[UI_PREFS_FILE_SIZE];
    size_t prefs_in_size;
    /* ui-perf.bin (runtime .37): the same, read with ui-prefs.bin; prefs_save_files: PREFS_FILE_* to write (under the lock) */
    unsigned char perf_out[UI_PREFS_FILE_SIZE], perf_in[UI_PREFS_FILE_SIZE];
    size_t perf_in_size;
    int perf_load_rc; unsigned prefs_save_files;
    /* ui-hz.bin (1.4.4): the same again for "Wyjście 120 Hz" */
    unsigned char hz_out[UI_PREFS_FILE_SIZE], hz_in[UI_PREFS_FILE_SIZE];
    size_t hz_in_size; int hz_load_rc;
    /* ui-ext.bin (1.4.5): the same for UiPrefs.ext_flags ("Podświetlenie pada") */
    unsigned char ext_out[UI_PREFS_FILE_SIZE], ext_in[UI_PREFS_FILE_SIZE];
    size_t ext_in_size; int ext_load_rc;
    int prefs_load_rc, prefs_load_errno, prefs_load_done, prefs_save_rc, prefs_save_done, prefs_notice;
    /* interface language (ui-lang.txt, docs/I18N.md): the line to write (under the lock) and its result */
    char ui_lang_out[I18N_CODE_BYTES + 1];
    size_t ui_lang_out_size;
    int ui_lang_save_done, ui_lang_save_rc;
    /* profile editor: edit = UI copy; edit_out = save snapshot and edit_in =
     * load result (both only under the lock); worker_edit = the worker's own
     * IO buffer (never touched by the UI thread). edit_loaded_appid tells which
     * game a load result belongs to (a late result of another load is ignored). */
    GameProfile *edit, *edit_out, *edit_in, *worker_edit;
    uint32_t edit_job_appid, edit_pending_load, edit_loaded_appid, edit_saved_appid;
    uint8_t edit_saved_mode, edit_saved_default, edit_saved_chosen, edit_saved_native, edit_saved_cloud;
    int edit_load_rc, edit_load_errno, edit_load_done, edit_save_rc, edit_save_done, edit_close_after_save;
    /* Cloud */
    uint32_t cloud_manual;      /* appid of a sync started from the details screen (notice when it ends) */
    int cloud_notice_pending, notice_next;   /* protect the manual result through presentation */
    /* launch flow */
    uint32_t launch_counter;    /* UiLaunch.session source */
    uint32_t continuation_session; /* only the automatic follow-up can consume the launcher's command */
    uint32_t job_session, job_appid; unsigned job_kind; int job_rc, job_error, job_done;
    UiLaunchReport report; int recover_rc, recover_done;
    uint64_t launch_at;         /* CLOUD: step start; STARTING: LAN stop deadline; WAITING: deadline; RESULT: result time */
    uint64_t after_at;          /* RESULT: next attempt to start the Cloud upload */
    uint64_t name_at;           /* RESULT: last name lookup */
    int cloud_started;          /* CLOUD step: the sync was accepted */
    unsigned launch_waiting;    /* launch job held for the editor's save or LAN stop acknowledgement */
    /* integration: Home tiles (one job at a time) and the launch asked by the app's arguments */
    uint32_t tile_appid; char tile_name[UI_NAME_BYTES]; uint32_t *tile_cover; int tile_has_cover;
    int tile_busy, tile_done, tile_rc, tile_errno;
    uint32_t tile_queue[8]; unsigned tile_queued;   /* "tile after install" requests waiting for the job */
    int recovered;              /* the start-up session result was picked up (an auto launch waits for it) */
    /* ---- wave 4 ---- */
    uint32_t table_revision; int table_valid;   /* install_table op: last revision seen, a table was received */
    InstallScanEntry table[UI_INSTALLED_MAX];   /* install_table scratch (UI thread) */
    uint32_t size_appid; uint64_t size_since;   /* detail whose install size is awaited, since (ms) */
    int cleanup_state; uint64_t cleanup_at;     /* 0 pending, 1 running, 2 finished */
    int cleanup_done, cleanup_rc;               /* worker result (under the lock) */
    int language_applied;                       /* prefs.language passed to ops.language, -1 none yet */
    int perf_applied;                           /* UI_PERF_PACK passed to ops.perf, -1 none yet (runtime .37) */
    uint32_t light_appid, light_rgb;            /* 1.4.5: last ops.cover_light (0 / GAME_COVER_LIGHT_NONE: none) */
    /* ---- wave 4 review fixes ---- */
    int find_stale;                             /* tab/sort changed since the last sync: ui_bridge_find waits */
    uint32_t after_appid;                       /* Cloud upload of a session result closed before it started */
    int job_cloud_mode;                         /* worker: GAME_CLOUD_* of the launched game's profile (the UI thread adds Ustawienia's) */
    int cloud_default_off;                      /* Ustawienia's "Zapisy w chmurze" for the worker (under the lock): -1 not loaded, 0 on, 1 off */
    uint32_t pending[UI_PENDING_CLOUD_MAX]; unsigned pending_count;      /* uploads waiting (download manager) */
    uint32_t pending_tried[UI_PENDING_CLOUD_MAX]; unsigned pending_tried_count; /* retried in this run */
    uint64_t pending_next;
    /* custom covers: the open picker, its preview textures, the last apply, the cover change counter */
    uint32_t pick_appid;
    uint32_t pick_refused;   /* picker of a game whose artwork source is offline: shown as failed, never as loading */
    int meta_epoch_known;    /* the "Dane gier" change counter was seen once (no notice for changes before this run's UI) */
    uint32_t *pick_pixels[UI_PICK_COVERS]; uint32_t pick_textures[UI_PICK_COVERS];
    uint32_t apply_appid, apply_index; int apply_waiting, apply_request; uint32_t cover_epoch; int cover_epoch_known;
    /* 2026-10-29: "Szukaj inną nazwą…" of one game (RAM only; handed to the images worker at the next sync) and the
     * "Okładki SteamGridDB dla GOG i Epic" value the images worker has */
    char pick_query[UI_SGDB_QUERY_BYTES]; uint32_t pick_query_appid; int pick_query_pending, sgdb_auto_applied;
    /* SteamGridDB key: worker jobs; sgdb_out holds the typed key only until its save job ran (then wiped) */
    char sgdb_out[UI_SGDB_KEY_MAX + 1];
    int sgdb_state_rc, sgdb_state_done, sgdb_save_rc, sgdb_save_done, sgdb_remove_rc, sgdb_remove_done, sgdb_busy;
    uint8_t after_step;                         /* UI_STEP_* of that upload */
    uint64_t after_since, after_next;           /* give-up base and next attempt (ms) */
    uint8_t result_cloud_mode;                  /* 1.4.3: GAME_CLOUD_* of the session result's game (its upload checks Ustawienia when it starts) */
    uint8_t launch_cloud_wait;                  /* 1.4.3: the preflight is done, the Cloud step waits for the preferences (rare: a start-up launch) */
    uint8_t launch_cloud_mode;                  /* GAME_CLOUD_* of the launched game (its preflight's profile read) */
    /* 1.4.3 review: a deferred upload (session result, kept upload, pending of earlier sessions) asks its game's stored cloud mode
     * afresh (JOB_CLOUD_MODE), one game at a time; an answer counts until the next profile write (profile_writes). */
    uint32_t mode_job_appid;                    /* worker: game to read (under the lock) */
    int mode_done, mode_done_value; uint32_t mode_done_appid, mode_done_writes;   /* worker result (under the lock) */
    int mode_asked, mode_known, mode_value; uint32_t mode_known_appid, mode_writes;   /* UI: the last answer */
    uint32_t profile_writes; int profile_writing;   /* worker: profile writes finished / one running (under the lock) */
    uint32_t pending_skip[UI_PENDING_CLOUD_MAX]; unsigned pending_skip_count; uint64_t pending_skip_key;   /* off for now: not asked again */
    /* ui-perf.bin exists but could not be read: read again every PERF_RETRY_MS (worker result under the lock) */
    uint64_t perf_retry_at; int perf_retry_busy, perf_retry_done, perf_retry_rc; size_t perf_retry_size;
    unsigned char perf_retry_in[UI_PREFS_FILE_SIZE];
    int edit_reset_rc;                          /* worker: profile_reset result of the last reset job (under the lock) */
    int edit_resetting;                         /* UI: a reset + load is on its way (notice when it ends) */
    /* ---- night 2026-11-15 P3 "Resetuj Windows…": one job at a time (worker result under the lock) ---- */
    uint32_t abandon_app,online_app,online_cmd;
    UiOnline online_result;
    atomic_int online_cancel;
    atomic_uint online_percent;
    int online_done,online_dirty;
    uint32_t winreset_appid; int winreset_done, winreset_rc, winreset_busy;
    /* ---- 1.4.5 memory fix answer: one at a time (worker result under the lock) ---- */
    uint32_t memfix_appid; int memfix_accept, memfix_done, memfix_rc, memfix_busy;
    /* ---- night 2026-11-15 L3 "Moje presety": one command at a time; job/profile written by the UI only while no command
     * runs, preset_work is the worker's own, preset_out/preset_report its result (under the lock) ---- */
    UiPresetJob preset_job; GameProfile *preset_profile; int preset_has_profile, preset_done, preset_command;
    UiPresets preset_work, preset_out; UiPresetReport preset_report;
    /* ---- "Profil gry" ---- */
    GameConfig *config; GameConfigJob config_job;
    int config_done, config_rc, config_closing;
    uint32_t files_appid;                       /* worker: game whose files are listed (under the lock) */
    UiProfileFiles *files_out;                  /* worker result (under the lock), copied to the model by files_poll */
    int files_done, files_rc;
    /* ---- 2026-10-28 (docs/UI_2.md section 5c) ---- */
    int tile_kind;                              /* TILE_* of the tile job (under the lock while it runs) */
    uint32_t tile_info_appid; int tile_info;    /* UI_TILE_* of the game on the details screen (tile_info_appid 0: none) */
    uint32_t tile_status_appid; int tile_status_pending, tile_status_done, tile_status_rc;   /* worker request/result */
    uint32_t titles_ids[UI_INSTALLED_MAX]; unsigned titles_count;   /* worker request (under the lock) */
    int titles_pending, titles_done; uint64_t titles_key; uint32_t titles_revision;
    uint32_t lang_appid; int lang_done; UiGameLanguages lang_out, lang;   /* "Język gry": request, result, shown */
    uint8_t edit_language_base, edit_saved_language;   /* language of the loaded/saved profile (download update check) */
    uint64_t prefetch_key;                      /* last list handed to cover_prefetch (0: none yet) */
    int bulk_request, bulk_seen;                /* "Pobierz wszystkie okładki": start at the next sync; RUNNING seen */
    int clear_waiting, clear_result;            /* "Wyczyść cache" asked in this run; UI_CLEAR_* of its end */
    int data_waiting;                           /* "Wyczyść dane odinstalowanych gier" removal started: its end shows a notice */
    uint32_t detail_titles;                     /* titles_revision of the details' lookup */
    uint32_t detail_catalog;                    /* B3: NetworkStatus.catalog_revision of the details' playtime */
    unsigned names_generation;                  /* i18n_generation() of model.language_names (docs/I18N.md: re-made on a change) */
    /* 2026-12-13 Ustawienia "Runtime" / "Aktualizacja aplikacji" (ops.system_*): the start-up check (once, then retried while the
     * network is not up), the last state seen (notices on job ends), a check the player asked for (no "update available" notice) */
    uint32_t valve_seen; int valve_loaded,valve_started,valve_pending,returned;
    uint64_t system_first, system_retry_at; unsigned system_tries, system_start_fails; int system_started, system_user_check;
    uint8_t system_up_seen; uint32_t system_cancelled_seen, system_restart_seen;
    uint32_t system_rt_end_seen;                /* 1.4.3 review: UiSysUpdate.rt_end_seq already consumed */
    uint64_t system_rt_ended_at;                /* 1.4.3: b->now when model.system_rt_ended was set (top bar) */
    /* PEERS O7 (ui_bridge_sync_due): inputs of the last full sync; sync_forced = a model change outside the sync since then */
    UiViewRequest sync_request; uint64_t sync_at; uint32_t sync_net_revision, sync_steam_retry; unsigned sync_i18n; int sync_known, sync_forced;
    int sync_iteration_done;                    /* a sync ran since the last UI_SYNC_IDLE call (= in this loop iteration) */
    atomic_uint worker_gen; atomic_int worker_running; unsigned sync_worker_gen;   /* bridge worker: batches finished / one runs */
};

/* ---------- small helpers ---------- */
static void ui_secure_wipe(void *data, size_t size) { volatile unsigned char *p = data; while (size--) *p++ = 0; }
static uint64_t fnv(uint64_t h, const void *data, size_t size)
{
    const unsigned char *p = data;
    for (size_t i = 0; i < size; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}
#define FNV_SEED 14695981039346656037ull
static uint32_t crc32(const unsigned char *data, size_t size)
{
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}
static void put32(unsigned char *p, uint32_t v) { p[0]=(unsigned char)v; p[1]=(unsigned char)(v>>8); p[2]=(unsigned char)(v>>16); p[3]=(unsigned char)(v>>24); }
static uint32_t get32(const unsigned char *p) { return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24; }
/* Strict UTF-8 (no NUL, no overlongs, no surrogates). */
static int utf8_valid(const unsigned char *s, size_t n)
{
    for (size_t i = 0; i < n;) {
        unsigned c = s[i];
        if (!c) return 0;
        if (c < 0x80) { ++i; continue; }
        size_t len = c >= 0xf0 && c <= 0xf4 ? 4 : c >= 0xe0 ? 3 : c >= 0xc2 && c < 0xe0 ? 2 : 0;
        if (!len || i + len > n) return 0;
        uint32_t cp = c & (len == 2 ? 0x1fu : len == 3 ? 0x0fu : 0x07u);
        for (size_t k = 1; k < len; ++k) { if ((s[i+k] & 0xc0u) != 0x80u) return 0; cp = cp << 6 | (s[i+k] & 0x3fu); }
        if ((len == 3 && (cp < 0x800 || (cp >= 0xd800 && cp <= 0xdfff))) || (len == 4 && (cp < 0x10000 || cp > 0x10ffff))) return 0;
        i += len;
    }
    return 1;
}
static uint32_t utf8_first(const char *text)
{
    const unsigned char *s = (const unsigned char *)text;
    if (!s || !*s) return 0;
    if (s[0] < 0x80) return s[0];
    if ((s[0] & 0xe0u) == 0xc0u && (s[1] & 0xc0u) == 0x80u) return (uint32_t)(s[0] & 0x1fu) << 6 | (s[1] & 0x3fu);
    if ((s[0] & 0xf0u) == 0xe0u && (s[1] & 0xc0u) == 0x80u && (s[2] & 0xc0u) == 0x80u)
        return (uint32_t)(s[0] & 0x0fu) << 12 | (uint32_t)(s[1] & 0x3fu) << 6 | (s[2] & 0x3fu);
    return 0xfffd;
}
uint32_t ui_bridge_letter(const char *name)
{
    uint32_t c = utf8_first(name);
    if (c >= 'a' && c <= 'z') return c - 32;
    if (c >= 'A' && c <= 'Z') return c;
    /* Latin-1 and Latin Extended-A letters by their base letter (Polish included). */
    static const struct { uint16_t from, to; char letter; } ranges[] = {
        {0xc0,0xc5,'A'},{0xe0,0xe5,'A'},{0xc7,0xc7,'C'},{0xe7,0xe7,'C'},{0xc8,0xcb,'E'},{0xe8,0xeb,'E'},
        {0xcc,0xcf,'I'},{0xec,0xef,'I'},{0xd1,0xd1,'N'},{0xf1,0xf1,'N'},{0xd2,0xd6,'O'},{0xf2,0xf6,'O'},
        {0xd8,0xd8,'O'},{0xf8,0xf8,'O'},{0xd9,0xdc,'U'},{0xf9,0xfc,'U'},{0xdd,0xdd,'Y'},{0xfd,0xfd,'Y'},
        {0xff,0xff,'Y'},{0xdf,0xdf,'S'},{0x100,0x105,'A'},{0x106,0x10d,'C'},{0x10e,0x111,'D'},{0x112,0x11b,'E'},
        {0x11c,0x123,'G'},{0x124,0x127,'H'},{0x128,0x131,'I'},{0x134,0x135,'J'},{0x136,0x138,'K'},
        {0x139,0x142,'L'},{0x143,0x14b,'N'},{0x14c,0x151,'O'},{0x154,0x159,'R'},{0x15a,0x161,'S'},
        {0x162,0x167,'T'},{0x168,0x173,'U'},{0x174,0x175,'W'},{0x176,0x178,'Y'},{0x179,0x17e,'Z'}};
    for (unsigned i = 0; i < sizeof(ranges)/sizeof(ranges[0]); ++i)
        if (c >= ranges[i].from && c <= ranges[i].to) return (uint32_t)ranges[i].letter;
    return '#';
}
static void copy_name(char *dst, const char *src)
{
    size_t n = src ? strnlen(src, UI_NAME_BYTES - 1) : 0;
    memcpy(dst, src ? src : "", n);
    memset(dst + n, 0, UI_NAME_BYTES - n);
}
static void notice(UiBridge *b, int code)
{
    if (b->cloud_notice_pending) { b->notice_next = code; return; }
    b->notice_next = 0; b->model.notice = code; b->model.notice_at = b->now;
}

/* ---------- favourites codec ---------- */
int ui_favorites_name(const char *steam_id, char out[40])
{
    if (!steam_id || !out || !*steam_id || strnlen(steam_id, 21) > 20) { errno = EINVAL; return -1; }
    uint64_t h = fnv(FNV_SEED, steam_id, strlen(steam_id));
    snprintf(out, 40, "favorites-%016llx.bin", (unsigned long long)h);
    return 0;
}
int ui_favorites_encode(const UiFavorite *e, uint32_t count, unsigned char *out, size_t capacity, size_t *size)
{
    if ((!e && count) || !out || !size || count > UI_FAVORITES_MAX) { errno = EINVAL; return -1; }
    size_t at = UI_FAVORITES_HEADER;
    for (uint32_t i = 0; i < count; ++i) {
        size_t n = strnlen(e[i].name, UI_NAME_BYTES);
        if (!e[i].appid || n >= UI_NAME_BYTES || (i && e[i].appid <= e[i-1].appid) ||
            !utf8_valid((const unsigned char *)e[i].name, n) || at + 6 + n > capacity) { errno = EINVAL; return -1; }
        put32(out + at, e[i].appid); out[at+4] = (unsigned char)n; out[at+5] = (unsigned char)(n >> 8);
        memcpy(out + at + 6, e[i].name, n); at += 6 + n;
    }
    if (capacity < UI_FAVORITES_HEADER) { errno = EINVAL; return -1; }
    memcpy(out, UI_FAVORITES_MAGIC, 8); put32(out + 8, 1); put32(out + 12, count);
    put32(out + 16, (uint32_t)(at - UI_FAVORITES_HEADER)); put32(out + 20, crc32(out + UI_FAVORITES_HEADER, at - UI_FAVORITES_HEADER));
    *size = at;
    return 0;
}
int ui_favorites_decode(const unsigned char *d, size_t size, UiFavorite *e, uint32_t capacity, uint32_t *count)
{
    if (!d || !e || !count || size < UI_FAVORITES_HEADER || size > UI_FAVORITES_FILE_MAX || memcmp(d, UI_FAVORITES_MAGIC, 8)) { errno = EINVAL; return -1; }
    uint32_t version = get32(d + 8), n = get32(d + 12), payload = get32(d + 16);
    if (version > 1) { errno = ENOTSUP; return -1; }
    if (version != 1 || n > UI_FAVORITES_MAX || n > capacity || payload != size - UI_FAVORITES_HEADER ||
        crc32(d + UI_FAVORITES_HEADER, payload) != get32(d + 20)) { errno = EINVAL; return -1; }
    size_t at = UI_FAVORITES_HEADER;
    for (uint32_t i = 0; i < n; ++i) {
        if (at + 6 > size) { errno = EINVAL; return -1; }
        uint32_t appid = get32(d + at); size_t len = (size_t)d[at+4] | (size_t)d[at+5] << 8;
        if (!appid || (i && appid <= e[i-1].appid) || len >= UI_NAME_BYTES || at + 6 + len > size ||
            !utf8_valid(d + at + 6, len)) { errno = EINVAL; return -1; }
        e[i].appid = appid; memcpy(e[i].name, d + at + 6, len); memset(e[i].name + len, 0, UI_NAME_BYTES - len);
        at += 6 + len;
    }
    if (at != size) { errno = EINVAL; return -1; }
    *count = n;
    return 0;
}

/* ---------- worker ---------- */
/* GAME_CLOUD_* of a game's stored profile (game_profile_cloud_mode) / of a session report filled from it. */
static unsigned summary_cloud_mode(const UiProfileSummary *p) { return p->cloud_off ? GAME_CLOUD_OFF : p->cloud_on ? GAME_CLOUD_ON : GAME_CLOUD_DEFAULT; }
static unsigned report_cloud_mode(const UiLaunchReport *r) { return r->cloud_off ? GAME_CLOUD_OFF : r->cloud_on ? GAME_CLOUD_ON : GAME_CLOUD_DEFAULT; }
/* ui-perf.bin as read (rc 0 read, 1 absent, else an error) over p (1.4.3 review): absent - the defaults; valid - its values; existing
 * but unreadable, corrupt or of a newer version - "Zapisy w chmurze" unknown: cloud_off 1 (automatic sync of games on Domyślnie
 * paused, never guessed on) and cloud_unknown 1. The frame limit, overlay and keys keep the defaults then. */
static void perf_apply(UiPrefs *p, int rc, const unsigned char *d, size_t size)
{
    p->cloud_unknown = 0;
    if (rc == 1 || (rc == 0 && !ui_prefs_perf_decode(d, size, p))) return;
    p->cloud_off = 1; p->cloud_unknown = 1;
}
static void *worker(void *context)
{
    UiBridge *b = context;
    pthread_mutex_lock(&b->lock);
    for (;;) {
        /* PEERS O7: a batch ends here too. Each job section leaves with `continue` once its bits are done, which skips the
         * end of the loop body; without this the gate saw worker_running stuck at 1 (busy) until a later batch ran to the end. */
        if (atomic_load(&b->worker_running)) { atomic_fetch_add(&b->worker_gen, 1u); atomic_store(&b->worker_running, 0); }
        while (!b->stop && !b->jobs) pthread_cond_wait(&b->condition, &b->lock);
        unsigned jobs = b->jobs;
        if (b->stop) jobs &= JOB_WRITES; /* pending saves still reach the disk */
        if (!jobs) break;
        atomic_store(&b->worker_running, 1); b->jobs &= ~jobs;
        if (jobs & JOB_TILE) {
            /* The cover copy belongs to the job until tile_done (tile_busy keeps the UI off it). */
            uint32_t appid = b->tile_appid;
            int kind = b->tile_kind;
            char name[UI_NAME_BYTES];
            memcpy(name, b->tile_name, sizeof(name));
            const uint32_t *cover = b->tile_has_cover ? b->tile_cover : NULL;
            pthread_mutex_unlock(&b->lock);
            errno = 0;
            int rc = kind == TILE_REMOVE ? (b->ops.tile_remove ? b->ops.tile_remove(b->ops.context, appid) : (errno = ENOSYS, -1)) :
                     b->ops.tile_create ? b->ops.tile_create(b->ops.context, appid, name, cover, kind == TILE_USER) : (errno = ENOSYS, -1);
            int error = rc < 0 ? (errno ? errno : EIO) : 0;
            pthread_mutex_lock(&b->lock);
            b->tile_done = 1; b->tile_rc = rc; b->tile_errno = error;
            jobs &= ~JOB_TILE;
            if (!jobs) continue;
        }
        if (jobs & JOB_ABANDON) {
            uint32_t app=b->abandon_app;
            pthread_mutex_unlock(&b->lock);
            b->ops.launch_abandon(b->ops.context,app);
            pthread_mutex_lock(&b->lock);
            jobs &= ~JOB_ABANDON;
            if(!jobs)continue;
        }
        if (jobs & JOB_CONFIG) {
            pthread_mutex_unlock(&b->lock);
            int rc = b->ops.config_run(b->ops.context, b->config, &b->config_job);
            pthread_mutex_lock(&b->lock);
            ui_secure_wipe(b->config_job.text, sizeof(b->config_job.text));
            b->config_rc = rc; b->config_done = 1;
            jobs &= ~JOB_CONFIG;
            if (!jobs) continue;
        }
        if (jobs & JOB_ONLINE) {
            uint32_t app=b->online_app,cmd=b->online_cmd;
            pthread_mutex_unlock(&b->lock);
            UiOnline result={.app=app};
            b->ops.online_menu(b->ops.context,app,cmd,&result,&b->online_cancel,&b->online_percent);
            pthread_mutex_lock(&b->lock);
            b->online_result=result;ui_secure_wipe(&result,sizeof(result));b->online_done=1;
            jobs &= ~JOB_ONLINE;
            if(!jobs)continue;
        }
        if (jobs & JOB_WINDOWS_RESET) {
            uint32_t appid = b->winreset_appid;
            pthread_mutex_unlock(&b->lock);
            errno = 0;
            int rc = b->ops.windows_reset ? b->ops.windows_reset(b->ops.context, appid) : (errno = ENOSYS, -1);
            pthread_mutex_lock(&b->lock);
            b->winreset_done = 1; b->winreset_rc = rc;
            jobs &= ~JOB_WINDOWS_RESET;
            if (!jobs) continue;
        }
        if (jobs & JOB_MEMORY_FIX) {
            uint32_t appid = b->memfix_appid; int accept = b->memfix_accept;
            pthread_mutex_unlock(&b->lock);
            errno = 0;
            int rc = b->ops.memory_fix ? b->ops.memory_fix(b->ops.context, appid, accept) : (errno = ENOSYS, -1);
            pthread_mutex_lock(&b->lock);
            b->memfix_done = 1; b->memfix_rc = rc;
            jobs &= ~(unsigned)JOB_MEMORY_FIX;
            if (!jobs) continue;
        }
        if (jobs & (JOB_TILE_STATUS | JOB_TITLES | JOB_LANGUAGES)) {
            /* Home tile state, kept titles, the game's languages: each request copied under the lock, published back. */
            unsigned extra = jobs & (JOB_TILE_STATUS | JOB_TITLES | JOB_LANGUAGES);
            uint32_t tile_appid = b->tile_status_appid, lang_appid = b->lang_appid;
            unsigned count = b->titles_count < UI_INSTALLED_MAX ? b->titles_count : UI_INSTALLED_MAX;
            uint32_t *ids = (extra & JOB_TITLES) ? memory_alloc(sizeof(uint32_t) * (count ? count : 1u)) : NULL;
            if (ids) memcpy(ids, b->titles_ids, sizeof(uint32_t) * count);
            pthread_mutex_unlock(&b->lock);
            int tile = -1;
            if ((extra & JOB_TILE_STATUS) && b->ops.tile_status) tile = b->ops.tile_status(b->ops.context, tile_appid);
            if (ids && b->ops.titles_keep) (void)b->ops.titles_keep(b->ops.context, ids, count);
            memory_free(ids);
            UiGameLanguages lang;
            memset(&lang, 0, sizeof(lang));
            if (extra & JOB_LANGUAGES) {
                int rc = b->ops.game_languages ? b->ops.game_languages(b->ops.context, lang_appid, &lang) : -1;
                lang.appid = lang_appid; lang.state = rc ? UI_GAME_LANG_FAILED : UI_GAME_LANG_READY;
                if (rc) lang.supported = 0;
            }
            pthread_mutex_lock(&b->lock);
            if (extra & JOB_TILE_STATUS) { b->tile_status_done = 1; b->tile_status_rc = tile; b->tile_status_appid = tile_appid; }
            if (extra & JOB_TITLES) b->titles_done = 1;
            if ((extra & JOB_LANGUAGES) && lang_appid == b->lang_appid) { b->lang_out = lang; b->lang_done = 1; }
            jobs &= ~extra;
            if (!jobs) continue;
        }
        if (jobs & JOB_FILES) {
            uint32_t appid = b->files_appid;
            pthread_mutex_unlock(&b->lock);
            UiProfileFiles *list = memory_calloc(1, sizeof(*list));
            int rc = list && b->ops.profile_files ? b->ops.profile_files(b->ops.context, appid, list) : -1;
            pthread_mutex_lock(&b->lock);
            if (appid == b->files_appid) {
                memory_free(b->files_out); b->files_out = list; list = NULL;
                if (b->files_out) b->files_out->appid = appid;
                b->files_done = 1; b->files_rc = rc;
            }
            memory_free(list);
            jobs &= ~(unsigned)JOB_FILES;
            if (!jobs) continue;
        }
        if (jobs & (JOB_SGDB_STATE | JOB_SGDB_SAVE | JOB_SGDB_REMOVE)) {
            /* SteamGridDB key file: the key is copied out of the bridge only for the save and wiped right after. */
            unsigned extra = jobs & (JOB_SGDB_STATE | JOB_SGDB_SAVE | JOB_SGDB_REMOVE);
            char key[UI_SGDB_KEY_MAX + 1];
            memcpy(key, b->sgdb_out, sizeof(key)); ui_secure_wipe(b->sgdb_out, sizeof(b->sgdb_out));
            pthread_mutex_unlock(&b->lock);
            int save = 0, removed = 0, state = 1;
            if (extra & JOB_SGDB_SAVE) save = b->ops.sgdb_key_save ? b->ops.sgdb_key_save(b->ops.context, key) : (errno = ENOSYS, -1);
            ui_secure_wipe(key, sizeof(key));
            if (extra & JOB_SGDB_REMOVE) removed = b->ops.sgdb_key_remove ? b->ops.sgdb_key_remove(b->ops.context) : (errno = ENOSYS, -1);
            state = b->ops.sgdb_key_state ? b->ops.sgdb_key_state(b->ops.context) : -1;
            pthread_mutex_lock(&b->lock);
            b->sgdb_state_rc = state; b->sgdb_state_done = 1;
            if (extra & JOB_SGDB_SAVE) { b->sgdb_save_rc = save; b->sgdb_save_done = 1; }
            if (extra & JOB_SGDB_REMOVE) { b->sgdb_remove_rc = removed; b->sgdb_remove_done = 1; }
            jobs &= ~extra;
            if (!jobs) continue;
        }
        if (jobs & JOB_LANG_SAVE) {
            char line[I18N_CODE_BYTES + 1];
            size_t size = b->ui_lang_out_size < sizeof(line) ? b->ui_lang_out_size : 0;
            memcpy(line, b->ui_lang_out, sizeof(line));
            pthread_mutex_unlock(&b->lock);
            int rc = size && b->ops.favorites_write ? b->ops.favorites_write(b->ops.context, I18N_PREF_FILE, (const unsigned char *)line, size) : -1;
            pthread_mutex_lock(&b->lock);
            b->ui_lang_save_done = 1; b->ui_lang_save_rc = rc;
            jobs &= ~(unsigned)JOB_LANG_SAVE;
            if (!jobs) continue;
        }
        if (jobs & JOB_CLEANUP) {
            pthread_mutex_unlock(&b->lock);
            int rc = b->ops.launch_cleanup ? b->ops.launch_cleanup(b->ops.context) : -1;
            pthread_mutex_lock(&b->lock);
            b->cleanup_done = 1; b->cleanup_rc = rc;
            jobs &= ~(unsigned)JOB_CLEANUP;
            if (!jobs) continue;
        }
        if (jobs & (JOB_PREFS_LOAD | JOB_PREFS_SAVE | JOB_EDIT_LOAD | JOB_EDIT_SAVE | JOB_EDIT_RESET | JOB_PREFLIGHT | JOB_LAUNCH | JOB_RECOVER)) {
            /* WP-J2 jobs, one kind at a time (each publishes under the lock). */
            unsigned extra = jobs & (JOB_PREFS_LOAD | JOB_PREFS_SAVE | JOB_EDIT_LOAD | JOB_EDIT_SAVE | JOB_EDIT_RESET | JOB_PREFLIGHT | JOB_LAUNCH |
                                     JOB_RECOVER);
            unsigned char prefs[UI_PREFS_FILE_SIZE], perf[UI_PREFS_FILE_SIZE], hz[UI_PREFS_FILE_SIZE], ext[UI_PREFS_FILE_SIZE];
            memcpy(prefs, b->prefs_out, sizeof(prefs)); memcpy(perf, b->perf_out, sizeof(perf)); memcpy(hz, b->hz_out, sizeof(hz)); memcpy(ext, b->ext_out, sizeof(ext));
            const unsigned prefs_files = extra & JOB_PREFS_SAVE ? b->prefs_save_files : 0u;
            if (extra & JOB_PREFS_SAVE) b->prefs_save_files = 0;
            uint32_t appid = b->edit_job_appid, launch_appid = b->job_appid, session = b->job_session;
            /* A launch job whose session was cancelled (or replaced) while it
             * waited in the queue does not run; a live one clears any earlier
             * cancel request here, under the lock the cancel is issued with. */
            int launch_live = (extra & (JOB_PREFLIGHT | JOB_LAUNCH)) && session;
            int continuation = launch_live && session == b->continuation_session;
            if (launch_live && b->ops.launch_arm) b->ops.launch_arm(b->ops.context);
            GameProfile *work = b->worker_edit;   /* worker-only buffer */
            if (extra & JOB_EDIT_SAVE) *work = *b->edit_out;
            uint32_t saved_appid = work->appid;
            uint8_t saved_mode = work->input_mode, saved_default = (uint8_t)game_profile_input_default(work);
            uint8_t saved_chosen = (uint8_t)((work->overrides & GAME_OVERRIDE_INPUT) != 0), saved_native = (uint8_t)game_profile_dualsense_native(work);
            uint8_t saved_language = work->language, saved_cloud = (uint8_t)game_profile_cloud_mode(work);
            const int writes = (extra & (JOB_EDIT_SAVE | JOB_EDIT_RESET)) != 0;
            if (writes) b->profile_writing = 1;
            pthread_mutex_unlock(&b->lock);
            int prefs_rc = 0, prefs_errno = 0, save_rc = 0, edit_rc = 0, edit_errno = 0, edit_save = 0, rc = -1, error = UI_LAUNCH_E_UNAVAILABLE;
            unsigned char in[UI_PREFS_FILE_SIZE] = {0}, perf_in[UI_PREFS_FILE_SIZE] = {0}, hz_in[UI_PREFS_FILE_SIZE] = {0}, ext_in[UI_PREFS_FILE_SIZE] = {0};
            size_t in_size = 0, perf_size = 0, hz_size = 0, ext_size = 0;
            int perf_rc = 1, hz_rc = 1, ext_rc = 1;
            UiLaunchReport report;
            memset(&report, 0, sizeof(report));
            /* each file on its own (review N5): a failed one does not skip the others and stays pending - written again with the next
             * preference save (its buffer then holds the newest value) */
            unsigned prefs_failed = 0;
            if ((prefs_files & PREFS_FILE_MAIN) && (b->ops.favorites_write ? b->ops.favorites_write(b->ops.context, UI_PREFS_FILE, prefs, sizeof(prefs)) : -1))
                prefs_failed |= PREFS_FILE_MAIN;
            if ((prefs_files & PREFS_FILE_PERF) && (b->ops.favorites_write ? b->ops.favorites_write(b->ops.context, UI_PREFS_PERF_FILE, perf, sizeof(perf)) : -1))
                prefs_failed |= PREFS_FILE_PERF;
            if ((prefs_files & PREFS_FILE_HZ) && (b->ops.favorites_write ? b->ops.favorites_write(b->ops.context, UI_PREFS_HZ_FILE, hz, sizeof(hz)) : -1))
                prefs_failed |= PREFS_FILE_HZ;
            if ((prefs_files & PREFS_FILE_EXT) && (b->ops.favorites_write ? b->ops.favorites_write(b->ops.context, UI_PREFS_EXT_FILE, ext, sizeof(ext)) : -1))
                prefs_failed |= PREFS_FILE_EXT;
            save_rc = prefs_failed ? -1 : 0;
            if (extra & JOB_PREFS_LOAD) {
                errno = 0;
                prefs_rc = b->ops.favorites_read ? b->ops.favorites_read(b->ops.context, UI_PREFS_FILE, in, sizeof(in), &in_size) : 1;
                prefs_errno = errno;
                perf_rc = b->ops.favorites_read ? b->ops.favorites_read(b->ops.context, UI_PREFS_PERF_FILE, perf_in, sizeof(perf_in), &perf_size) : 1;
                hz_rc = b->ops.favorites_read ? b->ops.favorites_read(b->ops.context, UI_PREFS_HZ_FILE, hz_in, sizeof(hz_in), &hz_size) : 1;
                ext_rc = b->ops.favorites_read ? b->ops.favorites_read(b->ops.context, UI_PREFS_EXT_FILE, ext_in, sizeof(ext_in), &ext_size) : 1;
            }
            if (extra & JOB_EDIT_SAVE) { edit_save = b->ops.profile_save ? b->ops.profile_save(b->ops.context, work) : -1; }
            int reset_rc = 0;
            if (extra & JOB_EDIT_RESET) reset_rc = b->ops.profile_reset ? b->ops.profile_reset(b->ops.context, appid) : (errno = ENOSYS, -1);
            if (extra & JOB_EDIT_LOAD) {
                errno = 0;
                memset(work, 0, sizeof(*work));
                edit_rc = b->ops.profile_load ? b->ops.profile_load(b->ops.context, appid, work) : -1;
                edit_errno = edit_rc < 0 ? (errno ? errno : ENOSYS) : 0;
            }
            int cloud_mode = GAME_CLOUD_DEFAULT;
            UiProfileSummary summary;
            if (!launch_live) error = UI_LAUNCH_E_CANCELLED;
            else if (extra & JOB_PREFLIGHT) {
                rc = b->ops.launch_preflight ? b->ops.launch_preflight(b->ops.context, launch_appid, continuation, &error) : -1;
                /* The stored profile (the editor's save went first) decides the Cloud step of this launch. */
                memset(&summary, 0, sizeof(summary));
                /* 1.4.3 review: a profile that cannot be read gives no automatic download (never a guess) */
                /* Cloud surrounds the whole game, with no transfer between the launcher and the game. */
                if (continuation) cloud_mode = GAME_CLOUD_OFF;
                else if (!rc && b->ops.profile_read)
                    cloud_mode = b->ops.profile_read(b->ops.context, launch_appid, &summary) >= 0 ? (int)summary_cloud_mode(&summary) : GAME_CLOUD_OFF;
            }
            else if (extra & JOB_LAUNCH) rc = b->ops.launch_start ? b->ops.launch_start(b->ops.context, launch_appid, &error) : -1;
            int recover = 1;
            if (extra & JOB_RECOVER) {
                recover = b->ops.launch_recover ? b->ops.launch_recover(b->ops.context, &report) : 1;
                /* Back from a game: its saves wait for the upload in the durable queue (retried at the next start - also by 1.4.2
                 * after a rollback, which checks only the game's own Off) only when cloud sync is known to be on for it: its
                 * profile's Włączona, or Domyślnie with Ustawienia's "Zapisy w chmurze" on. Ustawienia's value is the one this very
                 * batch read (start-up: preferences and recovery go together), else the published one; unknown (-1, an unreadable
                 * ui-perf.bin) or an unreadable profile: nothing queued - the result screen's upload step decides (cloud_mode_fresh,
                 * in memory only; the download manager queues the game itself once an upload starts). */
                memset(&summary, 0, sizeof(summary));
                int profile_rc = !recover && report.appid && b->ops.profile_read ? b->ops.profile_read(b->ops.context, report.appid, &summary) : 1;
                if (profile_rc >= 0) { report.cloud_off = summary.cloud_off; report.cloud_on = summary.cloud_on && !summary.cloud_off; }
                else { report.cloud_off = 1; report.cloud_on = 0; }   /* unreadable: no automatic sync */
                if (!recover && report.appid && GAME_ID_PROVIDER(report.appid) == PROVIDER_LOCAL) { report.cloud_off = 1; report.cloud_on = 0; }   /* no Cloud */
                int default_off;
                if (extra & JOB_PREFS_LOAD) { UiPrefs read; memset(&read, 0, sizeof(read)); perf_apply(&read, perf_rc, perf_in, perf_size); default_off = read.cloud_off; }
                else { pthread_mutex_lock(&b->lock); default_off = b->cloud_default_off; pthread_mutex_unlock(&b->lock); }
                if (!recover && report.appid && !report.continuation && !ui_cloud_effective_off(report_cloud_mode(&report), default_off != 0) && b->ops.cloud_pending_add)
                    (void)b->ops.cloud_pending_add(b->ops.context, report.appid);
            }
            pthread_mutex_lock(&b->lock);
            if (writes) { b->profile_writing = 0; ++b->profile_writes; }
            if (extra & JOB_PREFS_SAVE) { b->prefs_save_done = 1; b->prefs_save_rc = save_rc; b->prefs_save_files |= prefs_failed; }
            if (extra & JOB_PREFS_LOAD) {
                b->prefs_load_done = 1; b->prefs_load_rc = prefs_rc; b->prefs_load_errno = prefs_errno;
                b->prefs_in_size = prefs_rc == 0 && in_size <= sizeof(in) ? in_size : 0;
                memcpy(b->prefs_in, in, sizeof(in));
                b->perf_load_rc = perf_rc; b->perf_in_size = perf_rc == 0 && perf_size <= sizeof(perf_in) ? perf_size : 0;
                memcpy(b->perf_in, perf_in, sizeof(perf_in));
                b->hz_load_rc = hz_rc; b->hz_in_size = hz_rc == 0 && hz_size <= sizeof(hz_in) ? hz_size : 0;
                memcpy(b->hz_in, hz_in, sizeof(hz_in));
                b->ext_load_rc = ext_rc; b->ext_in_size = ext_rc == 0 && ext_size <= sizeof(ext_in) ? ext_size : 0;
                memcpy(b->ext_in, ext_in, sizeof(ext_in));
            }
            if (extra & JOB_EDIT_SAVE) {
                b->edit_save_done = 1; b->edit_save_rc = edit_save; b->edit_saved_appid = saved_appid; b->edit_saved_mode = saved_mode;
                b->edit_saved_default = saved_default; b->edit_saved_chosen = saved_chosen; b->edit_saved_native = saved_native;
                b->edit_saved_language = saved_language; b->edit_saved_cloud = saved_cloud;
            }
            if (extra & JOB_EDIT_RESET) b->edit_reset_rc = reset_rc;
            if (extra & JOB_EDIT_LOAD) {
                b->edit_load_done = 1; b->edit_load_rc = edit_rc; b->edit_load_errno = edit_errno; b->edit_loaded_appid = appid;
                if (edit_rc >= 0) *b->edit_in = *work;
            }
            memset(work, 0, sizeof(*work));
            if ((extra & (JOB_PREFLIGHT | JOB_LAUNCH)) && session && session == b->job_session) {
                b->job_done = 1; b->job_rc = rc; b->job_error = rc ? (error > 0 && error < UI_LAUNCH_E_COUNT ? error : UI_LAUNCH_E_FAILED) : 0;
                if (extra & JOB_PREFLIGHT) b->job_cloud_mode = cloud_mode;
            }
            if (extra & JOB_RECOVER) { b->recover_done = 1; b->recover_rc = recover; b->report = report; }
            jobs &= ~extra;
            if (!jobs) continue;
        }
        if (jobs & JOB_PRESET) {   /* after the editor's save of this wake (APPLY/IMPORT save the editor first) */
            UiPresetJob job = b->preset_job;
            const GameProfile *profile = b->preset_has_profile ? b->preset_profile : NULL;   /* untouched by the UI while busy */
            b->profile_writing = 1;
            pthread_mutex_unlock(&b->lock);
            UiPresetReport report;
            memset(&report, 0, sizeof(report)); memset(&b->preset_work, 0, sizeof(b->preset_work));
            errno = 0;
            int rc = b->ops.preset_run ? b->ops.preset_run(b->ops.context, &job, profile, &b->preset_work, &report) : (errno = ENOSYS, -1);
            report.rc = rc; if (rc && !report.error) report.error = errno ? errno : EIO;
            pthread_mutex_lock(&b->lock);
            b->preset_out = b->preset_work; b->preset_report = report; b->preset_done = 1;
            b->profile_writing = 0; ++b->profile_writes;
            jobs &= ~(unsigned)JOB_PRESET;
            if (!jobs) continue;
        }
        if (jobs & JOB_CLOUD_MODE) {   /* 1.4.3 review: after this wake's profile writes (cloud_mode_fresh) */
            uint32_t appid = b->mode_job_appid, writes = b->profile_writes;
            pthread_mutex_unlock(&b->lock);
            UiProfileSummary one;
            memset(&one, 0, sizeof(one));
            int rc = b->ops.profile_read ? b->ops.profile_read(b->ops.context, appid, &one) : 1;   /* 1 absent: the defaults */
            pthread_mutex_lock(&b->lock);
            b->mode_done = 1; b->mode_done_appid = appid; b->mode_done_writes = writes; b->mode_done_value = rc < 0 ? -1 : (int)summary_cloud_mode(&one);
            jobs &= ~(unsigned)JOB_CLOUD_MODE;
            if (!jobs) continue;
        }
        if (jobs & JOB_PERF_READ) {   /* 1.4.3 review: ui-perf.bin again after a failed read (prefs_poll) */
            pthread_mutex_unlock(&b->lock);
            unsigned char in[UI_PREFS_FILE_SIZE] = {0};
            size_t size = 0;
            int rc = b->ops.favorites_read ? b->ops.favorites_read(b->ops.context, UI_PREFS_PERF_FILE, in, sizeof(in), &size) : 1;
            pthread_mutex_lock(&b->lock);
            b->perf_retry_done = 1; b->perf_retry_rc = rc; b->perf_retry_size = rc == 0 && size <= sizeof(in) ? size : 0;
            memcpy(b->perf_retry_in, in, sizeof(in));
            jobs &= ~(unsigned)JOB_PERF_READ;
            if (!jobs) continue;
        }
        unsigned char *save = NULL; size_t save_size = 0; char save_file[40], load_file[40];
        if (jobs & JOB_SAVE) { save = b->save_buffer; save_size = b->save_size; b->save_buffer = NULL; memcpy(save_file, b->save_file, sizeof(save_file)); }
        memcpy(load_file, b->load_file, sizeof(load_file));
        StorageTargetList list = b->worker_targets;
        uint32_t profile_ids[UI_PROFILE_MAX];
        unsigned profile_request = 0;
        if (jobs & JOB_PROFILES) {
            profile_request = b->worker_profile_request < UI_PROFILE_MAX ? b->worker_profile_request : UI_PROFILE_MAX;
            memcpy(profile_ids, b->worker_profile_ids, sizeof(uint32_t) * profile_request);
        }
        pthread_mutex_unlock(&b->lock);
        UiProfileSummary *read = NULL;
        unsigned read_count = 0;
        if ((jobs & JOB_PROFILES) && b->ops.profile_read && (read = memory_calloc(UI_PROFILE_MAX, sizeof(*read)))) {
            for (unsigned i = 0; i < profile_request; ++i) {
                UiProfileSummary one;
                memset(&one, 0, sizeof(one));
                if (b->ops.profile_read(b->ops.context, profile_ids[i], &one) >= 0 || one.attention == UI_CHECK_PROFILE) {
                    one.appid = profile_ids[i];
                    read[read_count++] = one;
                }
            }
        }
        int save_rc = 0, load_rc = 1, load_errno = 0, storage_rc = -1;
        unsigned char *loaded = NULL; size_t loaded_size = 0; unsigned scanned = 0;
        if (save) {
            save_rc = b->ops.favorites_write ? b->ops.favorites_write(b->ops.context, save_file, save, save_size) : -1;
            memory_free(save);
        }
        if ((jobs & JOB_LOAD) && b->ops.favorites_read) {
            loaded = memory_alloc(UI_FAVORITES_FILE_MAX);
            if (!loaded) { load_rc = -1; load_errno = ENOMEM; }
            else { errno = 0; load_rc = b->ops.favorites_read(b->ops.context, load_file, loaded, UI_FAVORITES_FILE_MAX, &loaded_size); load_errno = errno; }
        }
        InstallScanEntry *scan = NULL;
        if (jobs & JOB_STORAGE) {
            storage_rc = b->ops.storage_refresh ? b->ops.storage_refresh(b->ops.context, &list) : -1;
            scan = memory_calloc(UI_INSTALLED_MAX, sizeof(*scan));
            if (scan && b->ops.install_scan && !b->ops.install_table && storage_rc >= 0)
                (void)b->ops.install_scan(b->ops.context, &list, scan, UI_INSTALLED_MAX, &scanned);
            if (scanned > UI_INSTALLED_MAX) scanned = UI_INSTALLED_MAX;
        }
        pthread_mutex_lock(&b->lock);
        if (save) { b->save_done = 1; b->save_rc = save_rc; }
        if (jobs & JOB_LOAD) {
            if (b->load_buffer) memory_free(b->load_buffer);
            b->load_buffer = loaded; b->load_size = loaded_size; b->load_rc = load_rc; b->load_errno = load_errno;
            b->load_done = !strcmp(load_file, b->load_file); /* stale owner: drop */
            if (!b->load_done) { memory_free(b->load_buffer); b->load_buffer = NULL; b->jobs |= JOB_LOAD; }
        } else memory_free(loaded);
        if (jobs & JOB_STORAGE) {
            b->worker_targets = list; b->storage_done = 1; b->storage_rc = storage_rc;
            b->worker_scan_count = scan ? scanned : 0;
            if (scan) memcpy(b->worker_scan, scan, sizeof(*scan) * b->worker_scan_count);
        }
        if (jobs & JOB_PROFILES) {
            b->worker_profile_count = read ? read_count : 0;
            if (read) memcpy(b->worker_profiles, read, sizeof(*read) * read_count);
            b->profiles_done = 1;
        }
        memory_free(read);
        memory_free(scan);
        atomic_fetch_add(&b->worker_gen, 1u); atomic_store(&b->worker_running, 0);   /* PEERS O7: results ready for the next sync */
    }
    pthread_mutex_unlock(&b->lock);
    return NULL;
}
/* Names of the game languages by settings index ([0] = ""): filled at the start and again when the app language changes
 * (i18n_generation, UI thread), so a translated steamworks_language_label shows without a restart. */
static void language_names(UiBridge *b)
{
    b->names_generation = i18n_generation();
    for (unsigned i = 1; i < UI_LANGUAGE_CHOICES; ++i)
        snprintf(b->model.language_names[i], sizeof(b->model.language_names[i]), "%s", steamworks_language_label(steamworks_language_choice(i)));
}
UiBridge *ui_bridge_create(const UiBridgeOps *ops)
{
    if (!ops || !ops->catalog_window || !ops->cover_request || !ops->cover_view) { errno = EINVAL; return NULL; }
    UiBridge *b = memory_calloc(1, sizeof(*b));
    if (!b) return NULL;
    b->ops = *ops;
    b->view = memory_calloc(1, sizeof(*b->view));
    b->favorites = memory_calloc(UI_FAVORITES_MAX, sizeof(*b->favorites));
    b->local = memory_calloc(UI_FAVORITES_MAX + UI_INSTALLED_MAX, sizeof(*b->local));
    b->edit = memory_calloc(1, sizeof(*b->edit));
    b->edit_out = memory_calloc(1, sizeof(*b->edit_out));
    b->edit_in = memory_calloc(1, sizeof(*b->edit_in));
    b->worker_edit = memory_calloc(1, sizeof(*b->worker_edit));
    b->preset_profile = memory_calloc(1, sizeof(*b->preset_profile));
    if (!b->view || !b->favorites || !b->local || !b->edit || !b->edit_out || !b->edit_in || !b->worker_edit || !b->preset_profile) goto fail;
    b->renderer_backend = -1;
    b->model.renderer_backend = -1;
    b->language_applied = -1; b->perf_applied = -1; b->light_rgb = GAME_COVER_LIGHT_NONE; b->cloud_default_off = b->ops.favorites_read ? -1 : 0;   /* no preferences file: the defaults */
    /* Preferences load once (per device); the session result once per start. */
    b->prefs.state = b->ops.favorites_read ? UI_PREFS_LOADING : UI_PREFS_LOADED;
    atomic_init(&b->jobs, (b->ops.favorites_read ? JOB_PREFS_LOAD : 0u) | (b->ops.launch_recover ? JOB_RECOVER : 0u));
    atomic_init(&b->worker_running, 0); atomic_init(&b->worker_gen, 0u);
    b->recovered = !b->ops.launch_recover;
    if (b->ops.sgdb_key_state) { b->jobs |= JOB_SGDB_STATE; b->sgdb_busy = 1; }
    b->slot_limit = ui_bridge_cover_slots();
    b->model.sort = SORT_NAME_ASC;
    language_names(b);
    for (unsigned i = 0; i < UI_TAB_COUNT; ++i) b->model.tab_counts[i] = UI_UNKNOWN;
    if (pthread_mutex_init(&b->lock, NULL)) goto fail;
    if (pthread_cond_init(&b->condition, NULL)) { pthread_mutex_destroy(&b->lock); goto fail; }
    pthread_attr_t attr;
    int rc = pthread_attr_init(&attr);
    if (!rc) { (void)pthread_attr_setstacksize(&attr, 512u * 1024u); rc = pthread_create(&b->thread, &attr, worker, b); pthread_attr_destroy(&attr); }
    if (rc) { pthread_cond_destroy(&b->condition); pthread_mutex_destroy(&b->lock); errno = rc; goto fail; }
    atomic_init(&b->online_cancel,0);atomic_init(&b->online_percent,0);
    b->thread_started = 1;
    return b;
fail:
    { int error = errno; memory_free(b->view); memory_free(b->favorites); memory_free(b->local); memory_free(b->edit);
      memory_free(b->edit_out); memory_free(b->edit_in); memory_free(b->worker_edit); memory_free(b->preset_profile); memory_free(b);
      errno = error ? error : ENOMEM; }
    return NULL;
}
static void edit_save(UiBridge *b);
static int preset_begin(UiBridge *b, uint32_t appid, int command, uint32_t preset, uint32_t target, const char *name, const char *path);
void ui_bridge_destroy(UiBridge *b)
{
    if (!b) return;
    /* Unsaved profile edits still reach the disk (the worker runs pending writes before it stops). */
    if (b->model.profile.dirty && b->model.profile.state == UI_PROFILE_READY) edit_save(b);
    if (b->thread_started) {
        pthread_mutex_lock(&b->lock);
        /* A preparation still running stops at its next check instead of being joined to the end. */
        if (b->model.launch.state == UI_LAUNCH_PREFLIGHT && b->ops.launch_cancel) b->ops.launch_cancel(b->ops.context);
        atomic_store(&b->online_cancel,1);
        if(b->ops.launch_abandon&&(b->model.launch.state==UI_LAUNCH_PREFLIGHT||b->model.launch.state==UI_LAUNCH_CLOUD||
           b->model.launch.state==UI_LAUNCH_FAILED)){b->abandon_app=b->model.launch.appid;b->jobs|=JOB_ABANDON;}
        b->job_session = 0; b->stop = 1; pthread_cond_signal(&b->condition); pthread_mutex_unlock(&b->lock);
        pthread_join(b->thread, NULL);
        pthread_cond_destroy(&b->condition); pthread_mutex_destroy(&b->lock);
    }
    ui_secure_wipe(&b->model.steam_panel,sizeof(b->model.steam_panel));
    ui_secure_wipe(&b->online_result,sizeof(b->online_result));
    if (b->ops.release) b->ops.release(b->ops.context);
    for (unsigned i = 0; i < UI_COVER_SLOTS; ++i) memory_free(b->slots[i].pixels);
    for (unsigned i = 0; i < UI_LARGE_SLOTS; ++i) memory_free(b->large[i].pixels);
    for (unsigned i = 0; i < UI_PICK_COVERS; ++i) memory_free(b->pick_pixels[i]);
    ui_secure_wipe(b->sgdb_out, sizeof(b->sgdb_out));
    if (b->config) { ui_secure_wipe(b->config, sizeof(*b->config)); memory_free(b->config); }
    memory_free(b->save_buffer); memory_free(b->load_buffer); memory_free(b->tile_cover); memory_free(b->files_out);
    memory_free(b->view); memory_free(b->favorites); memory_free(b->local);
    GameProfile *profiles[] = {b->edit, b->edit_out, b->edit_in, b->worker_edit, b->preset_profile};
    for (unsigned i = 0; i < sizeof(profiles) / sizeof(profiles[0]); ++i)
        if (profiles[i]) { memset(profiles[i], 0, sizeof(*profiles[i])); memory_free(profiles[i]); }
    memset(b, 0, sizeof(*b));
    memory_free(b);
}
const UiModel *ui_bridge_model(const UiBridge *b) { return b ? &b->model : NULL; }

/* ---------- lookups ---------- */
static const UiFavorite *favorite_find(const UiBridge *b, uint32_t appid)
{
    uint32_t lo = 0, hi = b->favorite_count;
    while (lo < hi) { uint32_t mid = lo + (hi - lo) / 2; if (b->favorites[mid].appid < appid) lo = mid + 1; else hi = mid; }
    return lo < b->favorite_count && b->favorites[lo].appid == appid ? &b->favorites[lo] : NULL;
}
/* The same rule as the download manager (installed_locked, which details and launch use): the first valid INSTALLED record in
 * scan order, else the first record (install_scan drops copies on unverified drives that duplicate a verified one). */
static const InstallScanEntry *installed_find(const UiBridge *b, uint32_t appid)
{
    const InstallScanEntry *first = NULL;
    for (unsigned i = 0; i < b->installed_count; ++i)
        if (b->installed[i].appid == appid) {
            if (!b->installed[i].record && b->installed[i].state == INSTALL_INSTALLED) return &b->installed[i];
            if (!first) first = &b->installed[i];
        }
    return first;
}
static int install_state(const InstallScanEntry *e)
{
    if (!e) return UI_INSTALL_NONE;
    if (e->record) return UI_INSTALL_BROKEN;
    switch (e->state) {
    case INSTALL_INSTALLED: return UI_INSTALL_INSTALLED;
    case INSTALL_UPDATING: return UI_INSTALL_UPDATE;
    case INSTALL_VERIFYING: return UI_INSTALL_VERIFYING;
    case INSTALL_STAGING: case INSTALL_DOWNLOADING: return UI_INSTALL_PAUSED; /* interrupted: no active session seen */
    case INSTALL_BROKEN: return UI_INSTALL_BROKEN;
    case INSTALL_REMOVING: return UI_INSTALL_REMOVING;
    default: return UI_INSTALL_NONE;
    }
}
/* The installed runtime offers the native DualSense: the default pad of games without a player's choice. */
static int runtime_dualsense(const UiBridge *b)
{
    return b->model.runtime_caps_known && (b->model.runtime_caps & UI_RUNTIME_CAP_DUALSENSE);
}
static void annotate(const UiBridge *b, UiGame *g)
{
    g->favorite = favorite_find(b, g->appid) != NULL;
    g->install = (uint8_t)install_state(installed_find(b, g->appid));
    g->progress = UI_PROGRESS_UNKNOWN;
    for (uint32_t i = 0; i < b->model.download_count && i < UI_DOWNLOAD_MAX; ++i) {
        const UiDownload *d = &b->model.downloads[i];
        int active = d->state == UI_INSTALL_QUEUED || d->state == UI_INSTALL_DOWNLOADING || d->state == UI_INSTALL_PAUSED ||
                     d->state == UI_INSTALL_VERIFYING || d->state == UI_INSTALL_REMOVING;
        if (d->appid == g->appid && active) { g->install = d->state; g->progress = d->progress; }
    }
}
static const UiProfileSummary *profile_find(const UiBridge *b, uint32_t appid)
{
    for (uint32_t i = 0; i < b->profile_count; ++i) if (b->profiles[i].appid == appid) return &b->profiles[i];
    return NULL;
}
/* 1.4.3 UX round: cloud saves of a game = its profile's choice (GAME_CLOUD_*) over Ustawienia's "Zapisy w chmurze". Every sync
 * path of every provider asks here: the download before a launch (launch_cloud), the upload after the session (RESULT /
 * after_cloud_step), the pending uploads of earlier sessions (pending_poll); each waits until the preferences are loaded (a
 * file that cannot be read gives the defaults: on). Before that "Domyślnie" counts as off (a value never acted on). */
static int cloud_skip(const UiBridge *b, unsigned mode)
{
    return ui_cloud_effective_off(mode, b->prefs.state == UI_PREFS_LOADING || b->prefs.cloud_off);
}
/* 1.4.3 review: GAME_CLOUD_* of appid's stored profile read afresh for a deferred upload (the session result's, the kept one, the
 * pending ones of earlier sessions). -2: not known yet - asked now, or a profile write goes first (the editor's unsaved or saving
 * change of this game, a reset, a preset command: queued or running); -1: the profile cannot be read (no automatic sync). An
 * answer counts until the next profile write; a confirmed absent profile is GAME_CLOUD_DEFAULT. */
static int cloud_mode_fresh(UiBridge *b, uint32_t appid)
{
    const UiProfileEdit *e = &b->model.profile;
    if (GAME_ID_PROVIDER(appid) == PROVIDER_LOCAL) return GAME_CLOUD_OFF;
    if (!b->ops.profile_read) return GAME_CLOUD_DEFAULT;   /* no game profiles in this build */
    if (!b->thread_started) return -1;
    if (b->edit_resetting || (e->appid == appid && (e->dirty || e->state == UI_PROFILE_SAVING))) return -2;
    int rc = -2;
    pthread_mutex_lock(&b->lock);
    if (b->mode_done) {
        b->mode_done = 0; b->mode_asked = 0; b->mode_known = 1;
        b->mode_known_appid = b->mode_done_appid; b->mode_value = b->mode_done_value; b->mode_writes = b->mode_done_writes;
    }
    int busy = (b->jobs & JOB_PROFILE_WRITES) || b->profile_writing;
    if (!busy && b->mode_known && b->mode_known_appid == appid && b->mode_writes == b->profile_writes) rc = b->mode_value;
    else if (!busy && !b->mode_asked) { b->mode_asked = 1; b->mode_job_appid = appid; b->jobs |= JOB_CLOUD_MODE; pthread_cond_signal(&b->condition); }
    pthread_mutex_unlock(&b->lock);
    return rc;
}
/* Profiles of every installed game plus the game on screen, reloaded when
 * either set changes. */
static void profiles_poll(UiBridge *b, uint32_t detail)
{
    if (!b->thread_started || !b->ops.profile_read) return;
    pthread_mutex_lock(&b->lock);
    if (b->profiles_done) {
        b->profiles_done = 0; b->profile_pending = 0;
        b->profile_count = b->worker_profile_count;
        memcpy(b->profiles, b->worker_profiles, sizeof(UiProfileSummary) * b->profile_count);
        ++b->profile_revision;
    }
    uint64_t key = fnv(fnv(FNV_SEED, &b->installed_revision, 4), &detail, 4);
    if (b->installed_count) key = fnv(key, &b->profile_writes, 4);
    /* A repair may put back the executable without changing the install record. */
    for (unsigned i = 0; i < b->model.download_count; ++i)
        if (b->model.downloads[i].state != UI_INSTALL_UNKNOWN) key = fnv(key, &b->model.downloads[i].appid, 4);
    key = fnv(key, b->favorite_owner, strlen(b->favorite_owner));
    if (!b->profile_pending && key != b->profile_key && b->favorite_owner[0]) {
        unsigned n = 0;
        for (unsigned i = 0; i < b->installed_count && n < UI_PROFILE_MAX; ++i)
            if (b->installed[i].appid && !b->installed[i].record) b->worker_profile_ids[n++] = b->installed[i].appid;
        int listed = 0;
        for (unsigned i = 0; i < n; ++i) listed |= b->worker_profile_ids[i] == detail;
        if (detail && !listed && n < UI_PROFILE_MAX) b->worker_profile_ids[n++] = detail;
        b->worker_profile_request = n;
        b->profile_key = key; b->profile_pending = 1; b->jobs |= JOB_PROFILES;
        pthread_cond_signal(&b->condition);
    }
    pthread_mutex_unlock(&b->lock);
}
static void game_from_app(UiGame *g, const ContractApp *a)
{
    memset(g, 0, sizeof(*g));
    g->appid = a->appid; g->app_type = (uint8_t)(a->app_type >= 0 && a->app_type <= 5 ? a->app_type : 5);
    g->family = GAME_ID_IS_STEAM(a->appid) && a->entitlement == CONTRACT_FAMILY;
    g->has_playtime = a->has_playtime != 0; g->playtime_minutes = a->has_playtime ? a->playtime_minutes : 0;
    copy_name(g->name, a->name);
}
/* Display record of appid: the library's, else the kept title of an installed game of a signed-out platform (*kept 1),
 * else the favourite's name. 0 found, 1 unknown. */
static int game_lookup_kept(UiBridge *b, uint32_t appid, UiGame *g, int *kept)
{
    ContractApp app;
    int found = 0;
    if (kept) *kept = 0;
    if (b->ops.catalog_lookup && b->ops.catalog_lookup(b->ops.context, appid, &app) == 0 && app.appid == appid) {
        game_from_app(g, &app); found = 1;
    } else if (b->ops.title_lookup && b->ops.title_lookup(b->ops.context, appid, &app) == 0 && app.appid == appid) {
        game_from_app(g, &app); found = 1;
        g->has_playtime = 0; g->playtime_minutes = 0;   /* a kept title carries no playtime (missing data is not zero) */
        if (kept) *kept = 1;
    } else { memset(g, 0, sizeof(*g)); g->appid = appid; g->app_type = 5; }
    const UiFavorite *f = favorite_find(b, appid);
    if (!g->name[0] && f) { copy_name(g->name, f->name); found = 1; }
    annotate(b, g);
    return found ? 0 : 1;
}
static int game_lookup(UiBridge *b, uint32_t appid, UiGame *g) { return game_lookup_kept(b, appid, g, NULL); }

/* ---------- favourites state ---------- */
static void favorites_owner(UiBridge *b, const NetworkStatus *n)
{
    /* The Steam account while it is known (7: offline, saved session), else a library of other providers only (item 15). */
    const char *owner = network_library_owner(n);
    if (!strcmp(owner, b->favorite_owner)) return;
    if(b->model.steam_panel.app){
        atomic_store(&b->online_cancel,1);b->online_dirty=1;
        ui_secure_wipe(&b->model.steam_panel,sizeof(b->model.steam_panel));
    }
    snprintf(b->favorite_owner, sizeof(b->favorite_owner), "%s", owner);
    memset(b->favorites, 0, sizeof(*b->favorites) * UI_FAVORITES_MAX);
    b->favorite_count = 0; ++b->favorite_revision;
    memset(b->favorite_file, 0, sizeof(b->favorite_file));
    b->favorite_state = FAV_NONE;
    if (owner[0] && !ui_favorites_name(owner, b->favorite_file)) {
        b->favorite_state = FAV_LOADING;
        if (b->thread_started) {
            pthread_mutex_lock(&b->lock);
            memcpy(b->load_file, b->favorite_file, sizeof(b->load_file)); b->load_done = 0; b->jobs |= JOB_LOAD;
            pthread_cond_signal(&b->condition); pthread_mutex_unlock(&b->lock);
        }
    }
}
static void favorites_poll(UiBridge *b)
{
    if (!b->thread_started) return;
    pthread_mutex_lock(&b->lock);
    if (b->load_done) {
        b->load_done = 0;
        if (b->favorite_state == FAV_LOADING && !strcmp(b->load_file, b->favorite_file)) {
            uint32_t count = 0;
            int decoded = -1, error = EIO;
            if (b->load_rc == 0 && b->load_buffer) {
                decoded = ui_favorites_decode(b->load_buffer, b->load_size, b->favorites, UI_FAVORITES_MAX, &count);
                error = decoded ? errno : 0;
            }
            if (b->load_rc == 1 || (b->load_rc == 0 && decoded && error == EINVAL)) {
                /* absent, or corrupt: start empty, the next save replaces the file */
                memset(b->favorites, 0, sizeof(*b->favorites) * UI_FAVORITES_MAX);
                b->favorite_count = 0; b->favorite_state = FAV_LOADED;
            } else if (b->load_rc == 0 && !decoded) {
                b->favorite_count = count; b->favorite_state = FAV_LOADED;
            } else {
                /* unreadable or written by a newer version: never overwrite */
                memset(b->favorites, 0, sizeof(*b->favorites) * UI_FAVORITES_MAX);
                b->favorite_count = 0; b->favorite_state = FAV_READONLY;
            }
            ++b->favorite_revision;
        }
        memory_free(b->load_buffer); b->load_buffer = NULL;
    }
    if (b->save_done) { b->save_done = 0; if (b->save_rc) notice(b, UI_NOTICE_SAVE_FAILED); }
    pthread_mutex_unlock(&b->lock);
}
static void favorites_save(UiBridge *b)
{
    unsigned char *buffer = memory_alloc(UI_FAVORITES_FILE_MAX);
    size_t size = 0;
    if (!buffer || ui_favorites_encode(b->favorites, b->favorite_count, buffer, UI_FAVORITES_FILE_MAX, &size)) {
        memory_free(buffer); notice(b, UI_NOTICE_SAVE_FAILED); return;
    }
    if (!b->thread_started) { memory_free(buffer); return; }
    pthread_mutex_lock(&b->lock);
    memory_free(b->save_buffer); /* an unsent older snapshot is superseded */
    b->save_buffer = buffer; b->save_size = size; memcpy(b->save_file, b->favorite_file, sizeof(b->save_file));
    b->jobs |= JOB_SAVE; pthread_cond_signal(&b->condition);
    pthread_mutex_unlock(&b->lock);
}
static int favorite_toggle(UiBridge *b, uint32_t appid)
{
    if (!appid) { errno = EINVAL; return -1; }
    if (b->favorite_state != FAV_LOADED) { notice(b, b->favorite_state == FAV_READONLY ? UI_NOTICE_SAVE_FAILED : UI_NOTICE_UNAVAILABLE); return 1; }
    uint32_t lo = 0, hi = b->favorite_count;
    while (lo < hi) { uint32_t mid = lo + (hi - lo) / 2; if (b->favorites[mid].appid < appid) lo = mid + 1; else hi = mid; }
    if (lo < b->favorite_count && b->favorites[lo].appid == appid) {
        memmove(&b->favorites[lo], &b->favorites[lo+1], sizeof(UiFavorite) * (b->favorite_count - lo - 1));
        --b->favorite_count; memset(&b->favorites[b->favorite_count], 0, sizeof(UiFavorite));
        notice(b, UI_NOTICE_FAVORITE_REMOVED);
    } else {
        if (b->favorite_count >= UI_FAVORITES_MAX) { notice(b, UI_NOTICE_FAVORITES_FULL); return 1; }
        UiGame g;
        (void)game_lookup(b, appid, &g);
        /* Prefer the name currently shown (window/detail) when the lookup has none. */
        for (uint32_t i = 0; !g.name[0] && i < b->model.window_count; ++i) if (b->model.window[i].appid == appid) copy_name(g.name, b->model.window[i].name);
        if (!g.name[0] && b->model.detail.game.appid == appid) copy_name(g.name, b->model.detail.game.name);
        if (!utf8_valid((const unsigned char *)g.name, strlen(g.name))) g.name[0] = 0;
        memmove(&b->favorites[lo+1], &b->favorites[lo], sizeof(UiFavorite) * (b->favorite_count - lo));
        b->favorites[lo].appid = appid; copy_name(b->favorites[lo].name, g.name); ++b->favorite_count;
        notice(b, UI_NOTICE_FAVORITE_ADDED);
    }
    ++b->favorite_revision;
    favorites_save(b);
    return 0;
}

/* ---------- storage ---------- */
static void storage_poll(UiBridge *b, const UiViewRequest *r)
{
    if (!b->thread_started) return;
    pthread_mutex_lock(&b->lock);
    if (b->storage_done) {
        b->storage_done = 0; b->storage_pending = 0;
        if (b->storage_rc >= 0) {
            b->targets = b->worker_targets; b->targets_valid = 1;
            if (!b->ops.install_table &&
                (b->installed_count != b->worker_scan_count || memcmp(b->installed, b->worker_scan, sizeof(InstallScanEntry) * b->worker_scan_count))) {
                b->installed_count = b->worker_scan_count;
                memcpy(b->installed, b->worker_scan, sizeof(InstallScanEntry) * b->installed_count);
                ++b->installed_revision;
            }
        }
    }
    int due = !b->storage_pending && (!b->storage_at || (r && r->storage_wanted && b->now - b->storage_at >= UI_STORAGE_REFRESH_MS));
    if (due) { b->storage_pending = 1; b->storage_at = b->now ? b->now : 1; b->jobs |= JOB_STORAGE; pthread_cond_signal(&b->condition); }
    pthread_mutex_unlock(&b->lock);
}
/* Installs from the download manager's table (copied only when it changed). */
static void installs_poll(UiBridge *b)
{
    if (!b->ops.install_table) return;
    unsigned count = 0;
    uint32_t revision = b->table_revision;
    InstallScanEntry *t = b->table;
    int rc = b->ops.install_table(b->ops.context, &revision, t, UI_INSTALLED_MAX, &count);
    if (rc != 0) return;   /* 2 unchanged, 1 not ready yet */
    if (count > UI_INSTALLED_MAX) count = UI_INSTALLED_MAX;
    b->table_revision = revision;
    pthread_mutex_lock(&b->lock);
    if (!b->table_valid || b->installed_count != count || memcmp(b->installed, t, sizeof(*t) * count)) {
        memcpy(b->installed, t, sizeof(*t) * count); b->installed_count = count; ++b->installed_revision;
    }
    b->table_valid = 1;
    pthread_mutex_unlock(&b->lock);
}
static int installs_valid(const UiBridge *b) { return b->ops.install_table ? b->table_valid : b->targets_valid; }
static void model_targets(UiBridge *b)
{
    UiModel *m = &b->model;
    m->storage_ready = b->targets_valid;
    m->target_count = 0; m->default_target = 0;
    if (!b->targets_valid) return;
    uint32_t preferred = b->prefs.default_target ? b->prefs.default_target :
                         b->ops.preferred_target ? b->ops.preferred_target(b->ops.context) : 0;
    int chosen = storage_targets_default(&b->targets, preferred, m->detail.required_bytes ? m->detail.required_bytes + INSTALL_SPACE_RESERVE : 0);
    if (chosen < 0) chosen = storage_targets_default(&b->targets, preferred, 0);
    for (uint32_t i = 0; i < b->targets.count && i < STORAGE_TARGET_MAX; ++i) {
        const StorageTarget *t = &b->targets.targets[i];
        if (t->status == STORAGE_STATUS_ABSENT) continue; /* empty USB slots are not shown */
        UiTarget *u = &m->targets[m->target_count++];
        memset(u, 0, sizeof(*u));
        u->id = t->id; u->kind = t->kind; u->status = t->status; u->fs = t->fs; u->free_bytes = t->free_bytes; u->total_bytes = t->total_bytes;
        u->reserve_bytes = storage_target_reserve(t); u->block_size = t->block_size;
        u->access_denied = t->status != STORAGE_STATUS_READY && (t->error == EPERM || t->error == EACCES);
        if (storage_target_label(t, u->label, sizeof(u->label))) { memcpy(u->label, t->label, sizeof(u->label)); u->label[sizeof(u->label) - 1] = 0; }
        u->is_default = chosen >= 0 && (uint32_t)chosen == i;
        if (u->is_default) m->default_target = t->id;
    }
}

/* Only the copy launch would use. In particular neither an absent drive nor a failed
 * queue entry by itself is evidence of a damaged installation. */
static unsigned attention_reason(const UiBridge *b, const StorageTargetList *targets, const InstallScanEntry *e)
{
    if (!e->appid || (e->flags & INSTALL_FLAG_MOVING) || installed_find(b, e->appid) != e) return 0;
    const StorageTarget *t = storage_targets_find(targets, e->target_id);
    if (!t || !storage_target_listable(t) || (t->kind != STORAGE_KIND_INTERNAL && t->status == STORAGE_STATUS_NOT_WRITABLE)) return 0;
    if (GAME_ID_PROVIDER(e->appid) == PROVIDER_LOCAL && b->model.local.scanning) return 0;
    int failed = 0;
    for (unsigned i = 0; i < b->model.download_count; ++i) {
        const UiDownload *d = &b->model.downloads[i];
        if (d->appid != e->appid) continue;
        if (d->active || d->stopping || d->state != UI_INSTALL_UNKNOWN) return 0; /* queued, waiting or paused too */
        if (!d->target_id || d->target_id == e->target_id) failed |= d->verify_failed;
    }
    if (e->record) return UI_CHECK_DAMAGED;
    if (failed) return UI_CHECK_VERIFY;
    switch (e->state) {
    case INSTALL_STAGING: case INSTALL_DOWNLOADING: return UI_CHECK_INSTALL;
    case INSTALL_UPDATING: return UI_CHECK_UPDATE;
    case INSTALL_VERIFYING: return UI_CHECK_VERIFY;
    case INSTALL_BROKEN: return UI_CHECK_DAMAGED;
    case INSTALL_INSTALLED: {
        const UiProfileSummary *p = profile_find(b, e->appid);
        return p ? p->attention : 0;
    }
    default: return 0;
    }
}
/* Key on state changes, never progress bytes. Count before search, like the other tabs. */
static void attention_poll(UiBridge *b)
{
    UiModel *m = &b->model;
    const StorageTargetList *targets = b->ops.install_targets ? b->ops.install_targets(b->ops.context) : b->targets_valid ? &b->targets : NULL;
    uint32_t state[] = {b->installed_revision, b->profile_revision, targets ? targets->generation : 0, targets != NULL,
                        m->local.scanning, m->download_count};
    uint64_t key = fnv(b->catalog_key, state, sizeof(state));
    for (unsigned i = 0; i < m->download_count; ++i) {
        const UiDownload *d = &m->downloads[i];
        uint32_t entry[] = {d->appid, d->target_id, d->active, d->stopping, d->state, d->verify_failed};
        key = fnv(key, entry, sizeof(entry));
    }
    if (key == b->attention_key) return;
    b->attention_key = key;
    m->tab_counts[UI_TAB_ATTENTION] = 0;
    for (unsigned i = 0; i < b->installed_count; ++i) {
        unsigned reason = targets ? attention_reason(b, targets, &b->installed[i]) : 0;
        if (reason && (m->prefs.ext_flags & UI_EXT_HIDE_FAMILY)) {
            UiGame g; (void)game_lookup(b, b->installed[i].appid, &g);
            if (g.family) reason = 0;
        }
        b->attention[i] = (uint8_t)reason;
        if (reason) ++m->tab_counts[UI_TAB_ATTENTION];
    }
}

/* ---------- local tabs (installed / favourites) ---------- */
static int compare_games(const UiGame *a, const UiGame *b, int sort)
{
    int v = 0;
    if (sort == SORT_NAME_ASC || sort == SORT_NAME_DESC) {
        if (!a->name[0] != !b->name[0]) return a->name[0] ? -1 : 1;
        v = search_name_compare(a->name, b->name);
        if (sort == SORT_NAME_DESC) v = -v;
    } else if (sort == SORT_TIME_ASC || sort == SORT_TIME_DESC) {
        if (!a->has_playtime != !b->has_playtime) return a->has_playtime ? -1 : 1;
        if (a->has_playtime && a->playtime_minutes != b->playtime_minutes) v = a->playtime_minutes < b->playtime_minutes ? -1 : 1;
        if (sort == SORT_TIME_DESC) v = -v;
    }
    return v ? v : a->appid < b->appid ? -1 : a->appid > b->appid;
}
static void local_rebuild(UiBridge *b)
{
    UiModel *m = &b->model;
    uint32_t n = 0;
    UiGame g;
    if (m->tab == UI_TAB_FAVORITES) {
        for (uint32_t i = 0; i < b->favorite_count; ++i) { (void)game_lookup(b, b->favorites[i].appid, &g); b->local[n++] = g; }
    } else if (m->tab == UI_TAB_ATTENTION) {
        for (unsigned i = 0; i < b->installed_count; ++i) if (b->attention[i]) {
            (void)game_lookup(b, b->installed[i].appid, &g);
            g.attention = b->attention[i]; b->local[n++] = g;
        }
    } else {
        for (unsigned i = 0; i < b->installed_count && n < UI_INSTALLED_MAX; ++i) { (void)game_lookup(b, b->installed[i].appid, &g); b->local[n++] = g; }
        for (uint32_t i = 0; i < m->download_count && i < UI_DOWNLOAD_MAX; ++i) {
            int seen = 0;
            for (uint32_t k = 0; k < n; ++k) seen |= b->local[k].appid == m->downloads[i].appid;
            if (!seen && m->downloads[i].appid && n < UI_FAVORITES_MAX + UI_INSTALLED_MAX) { (void)game_lookup(b, m->downloads[i].appid, &g); b->local[n++] = g; }
        }
    }
    uint32_t kept = 0;
    SearchPattern pattern;
    int filtered = m->query[0] && !search_pattern_init(&pattern, m->query);
    for (uint32_t i = 0; i < n; ++i) if (!(b->local[i].family && (m->prefs.ext_flags & UI_EXT_HIDE_FAMILY)) &&
        (!filtered || search_pattern_matches(b->local[i].name, &pattern))) b->local[kept++] = b->local[i];
    /* insertion sort: at most 512 entries, stable, no allocation */
    for (uint32_t i = 1; i < kept; ++i) {
        UiGame key = b->local[i]; uint32_t j = i;
        while (j && compare_games(&b->local[j-1], &key, m->sort) > 0) { b->local[j] = b->local[j-1]; --j; }
        b->local[j] = key;
    }
    b->local_count = kept;
}
static int local_tab(int tab) { return tab == UI_TAB_INSTALLED || tab == UI_TAB_FAVORITES || tab == UI_TAB_ATTENTION; }

/* ---------- catalog / model ---------- */
static uint64_t catalog_key(const NetworkStatus *n)
{
    uint64_t h = FNV_SEED;
    int fields[] = {n->auth_state, n->catalog, n->licenses_state, n->catalog_sort, n->catalog_filter, n->metadata_from_disk, n->logout_state,
                    (int)n->library_providers, (int)n->catalog_providers};
    h = fnv(h, fields, sizeof(fields));
    h = fnv(h, n->catalog_query, strnlen(n->catalog_query, sizeof(n->catalog_query)));
    uint32_t counts[] = {n->catalog_matches, n->licenses_total, n->catalog_counts[0], n->catalog_counts[1], n->catalog_counts[2],
                         n->catalog_counts[3], n->catalog_counts[4], n->catalog_counts[5], n->provider_games[0], n->provider_games[1],
                         n->provider_games[2], n->provider_games[3]};
    h = fnv(h, counts, sizeof(counts));
    uint64_t times[] = {n->metadata_updated_at, n->licenses_sync, n->catalog_revision};   /* B3: a playtime change reloads the window */
    h = fnv(h, times, sizeof(times));
    return fnv(h, n->auth_steam_id, strnlen(n->auth_steam_id, sizeof(n->auth_steam_id)));
}
/* Item 15: an operation that needs the network for appid's provider can run now - Steam signed in (3; never the offline
 * 7), Epic signed in. Viewing and launching need only a usable library (network_library_usable). */
static int provider_online(const UiBridge *b, const NetworkStatus *n, uint32_t appid)
{
    if (GAME_ID_IS_STEAM(appid)) return n->auth_state == 3 && n->logout_state == LOGOUT_NONE;
    if (GAME_ID_PROVIDER(appid) == PROVIDER_EPIC) return b->model.epic.feature == UI_FEATURE_READY && b->model.epic.state == UI_EPIC_SIGNED_IN;
    if (GAME_ID_PROVIDER(appid) == PROVIDER_GOG)   /* GOG account: the op when wired, else the account model */
        return b->ops.provider_ready ? b->ops.provider_ready(b->ops.context, appid) == 1 :
               b->model.gog.feature == UI_FEATURE_READY && b->model.gog.state == UI_EPIC_SIGNED_IN;
    return 0;
}
/* The cover picker of appid can list candidates now: its provider online (above), or a local game (its own cover.* and the
 * public Steam CDN of its AppID, no account: docs/LOCAL_GAMES.md section 11). */
static int artwork_online(const UiBridge *b, const NetworkStatus *n, uint32_t appid)
{
    return GAME_ID_PROVIDER(appid) == PROVIDER_LOCAL || provider_online(b, n, appid);
}
/* Konto Steam "Synchronizuj bibliotekę" (docs/STEAM_LIBRARY_SYNC.md): any Steam sync - the row, Options, the start - shows
 * here; its step and counts while it runs, the result or the failure after it. */
_Static_assert(UI_STEAM_STEP_CONNECT == NET_SYNC_CONNECT && UI_STEAM_STEP_APPS == NET_SYNC_APPS && UI_STEAM_STEP_SAVE == NET_SYNC_SAVE &&
               UI_STEAM_STEP_COUNT == NET_SYNC_COUNT, "Steam sync steps");
static void model_steam_sync(UiSteamSync *y, const NetworkStatus *n, int account)
{
    memset(y, 0, sizeof(*y));
    y->games = UI_UNKNOWN;
    if (account != UI_ACCOUNT_READY && account != UI_ACCOUNT_RECONNECTING) return;
    int library = n->steam_catalog && n->licenses_state == 2;
    if (library) { y->games = n->provider_games[PROVIDER_STEAM]; y->synchronized_at = n->steam_synced_at; y->from_disk = n->steam_from_disk != 0; }
    y->state = n->refresh_state == REFRESH_LOADING ? UI_STEAM_SYNC_LOADING :
               n->refresh_state == REFRESH_FAILED || n->licenses_state == 3 ? UI_STEAM_SYNC_FAILED :
               library ? UI_STEAM_SYNC_READY : UI_STEAM_SYNC_NONE;
    if (y->state == UI_STEAM_SYNC_LOADING) {
        y->step = n->sync_step < NET_SYNC_COUNT ? (uint8_t)n->sync_step : 0;
        y->done = n->sync_fetched; y->total = n->sync_total; y->retry_seconds = n->licenses_retry_seconds;
        if (y->retry_seconds) y->failure = n->licenses_failure;
    } else if (y->state == UI_STEAM_SYNC_FAILED) y->failure = n->licenses_failure;
}
static void model_account(UiModel *m, const NetworkStatus *n, int b_has_providers)
{
    m->online = n->auth_state == 3;
    m->account = n->logout_state == LOGOUT_PENDING || n->logout_state == LOGOUT_ERROR ? UI_ACCOUNT_LOGOUT_PENDING :
                 n->auth_state == 3 ? UI_ACCOUNT_READY : n->auth_state == 1 || n->auth_state == 2 ? UI_ACCOUNT_CONNECTING :
                 n->auth_state == 7 ? UI_ACCOUNT_RECONNECTING : n->auth_state >= 4 && n->auth_state <= 9 ? UI_ACCOUNT_ERROR :
                 UI_ACCOUNT_SIGNED_OUT;
    /* B1: Steam's persona name while the account is known (shown, never logged; part of the model's revision memcmp). */
    memset(m->steam_name, 0, sizeof(m->steam_name));
    if (m->account == UI_ACCOUNT_READY || m->account == UI_ACCOUNT_RECONNECTING)
        memcpy(m->steam_name, n->auth_display_name, strnlen(n->auth_display_name, sizeof(m->steam_name) - 1));
    int ready = n->catalog && n->licenses_state == 2;
    /* Offline (reconnecting with the saved session): the cached library stays usable for browsing and playing. Item 15:
     * a library of other providers only is usable without a Steam account; a signed-in Epic account whose games are not
     * in the library yet (first sync) shows it loading. */
    int epic = m->epic.feature == UI_FEATURE_READY && m->epic.state == UI_EPIC_SIGNED_IN && m->epic.sync != UI_EPIC_SYNC_FAILED;
    int gog = m->gog.feature == UI_FEATURE_READY && m->gog.state == UI_EPIC_SIGNED_IN && m->gog.sync != UI_GOG_SYNC_FAILED;
    int usable = n->auth_state == 3 || network_library_usable(n) || epic || gog;
    /* Platform tabs need the provider selection of the catalog; a tab whose platform left the library falls back
     * to "Wszystkie". */
    m->family_games = ready && usable && n->steam_catalog ? n->family_games : 0;
    m->providers = ready && usable && b_has_providers ? n->library_providers & LIBRARY_PROVIDERS_ALL : 0;
    m->library_failure = n->licenses_failure; m->retry_seconds = n->licenses_retry_seconds;
    model_steam_sync(&m->steam_sync, n, m->account);
    m->library = !usable ? UI_LIBRARY_SIGNED_OUT : ready ? (n->licenses_total ? UI_LIBRARY_READY : UI_LIBRARY_EMPTY) :
                 n->licenses_state == 3 || n->refresh_state == REFRESH_FAILED ? UI_LIBRARY_FAILED : UI_LIBRARY_LOADING;
    m->sort = n->catalog_sort >= SORT_NAME_ASC && n->catalog_sort < SORT_COUNT ? n->catalog_sort : SORT_NAME_ASC;
    memset(m->query, 0, sizeof(m->query));
    memcpy(m->query, n->catalog_query, strnlen(n->catalog_query, SEARCH_MAX_BYTES));
}
static void model_window(UiBridge *b, const NetworkStatus *n, const UiViewRequest *r)
{
    UiModel *m = &b->model;
    uint32_t first = r ? r->window_first : 0, count = r ? r->window_count : 0;
    if (count > UI_WINDOW_MAX) count = UI_WINDOW_MAX;
    m->tab_counts[UI_TAB_ALL] = n->catalog && n->licenses_state == 2 ? n->catalog_counts[0] : UI_UNKNOWN;
    m->tab_counts[UI_TAB_OTHER] = n->catalog && n->licenses_state == 2 ?
        n->catalog_counts[1] + n->catalog_counts[2] + n->catalog_counts[3] + n->catalog_counts[4] + n->catalog_counts[5] : UI_UNKNOWN;
    m->tab_counts[UI_TAB_INSTALLED] = installs_valid(b) ? b->installed_count : UI_UNKNOWN;
    m->tab_counts[UI_TAB_FAVORITES] = b->favorite_state == FAV_LOADED || b->favorite_state == FAV_READONLY ? b->favorite_count : UI_UNKNOWN;
    for (unsigned p = 0; p < PROVIDER_COUNT; ++p)
        m->tab_counts[UI_TAB_STEAM + p] = ui_tab_visible(m, (int)(UI_TAB_STEAM + p)) ? n->provider_games[p] : UI_UNKNOWN;
    if (m->family_games && (m->prefs.ext_flags & UI_EXT_HIDE_FAMILY)) {
        if (m->tab_counts[UI_TAB_ALL] >= m->family_games) m->tab_counts[UI_TAB_ALL] -= m->family_games;
        if (m->tab_counts[UI_TAB_STEAM] != UI_UNKNOWN && m->tab_counts[UI_TAB_STEAM] >= m->family_games) m->tab_counts[UI_TAB_STEAM] -= m->family_games;
    }
    m->favorites_loaded = b->favorite_state == FAV_LOADED || b->favorite_state == FAV_READONLY;
    if (m->library != UI_LIBRARY_READY && m->library != UI_LIBRARY_EMPTY) { m->total = 0; m->window_first = m->window_count = 0; b->window_key = 0; return; }
    if (local_tab(m->tab)) {
        uint64_t key = fnv(fnv(fnv(fnv(FNV_SEED, &b->catalog_key, 8), &b->favorite_revision, 4), &b->installed_revision, 4), &b->titles_revision, 4);
        if (m->tab == UI_TAB_ATTENTION) key = fnv(key, &b->attention_key, sizeof(b->attention_key));
        int ints[] = {m->tab, m->sort, (int)m->download_count};
        key = fnv(fnv(key, ints, sizeof(ints)), m->query, strlen(m->query));
        if (key != b->local_key) { b->local_key = key; local_rebuild(b); }
        m->total = b->local_count;
        if (m->family_games && (m->prefs.ext_flags & UI_EXT_HIDE_FAMILY) && !m->query[0])
            m->tab_counts[m->tab] = m->total;
        if (first > m->total) first = m->total;
        if (count > m->total - first) count = m->total - first;
        m->window_first = first; m->window_count = count;
        memcpy(m->window, b->local + first, sizeof(UiGame) * count);
    } else {
        /* "Wszystkie" and the platform tabs show games, "DLC i inne" everything else (every platform). */
        int filter = m->tab == UI_TAB_OTHER ? UI_FILTER_NOT_GAMES : 0;
        unsigned providers = UI_TAB_PLATFORM(m->tab) ? 1u << (m->tab - UI_TAB_STEAM) : LIBRARY_PROVIDERS_ALL;
        if (m->family_games && (m->prefs.ext_flags & UI_EXT_HIDE_FAMILY)) providers |= LIBRARY_HIDE_FAMILY;
        /* O14: one call (one recompute) when the catalog offers it; else filter, then providers */
        if (b->ops.catalog_select ? b->ops.catalog_select(b->ops.context, filter, providers) != 0 :
            (b->ops.catalog_filter && b->ops.catalog_filter(b->ops.context, filter)) ||
            (b->ops.catalog_providers && b->ops.catalog_providers(b->ops.context, providers))) { m->total = 0; m->window_count = 0; return; }
        uint64_t key = b->catalog_key;
        uint32_t range[] = {first, count, (uint32_t)m->tab};
        key = fnv(key, range, sizeof(range));
        if (key != b->window_key) {
            uint32_t total = 0;
            int got = b->ops.catalog_window(b->ops.context, first, count, b->rows, &total);
            b->jump_key = 0;   /* rows[] now holds this window, not the letter-jump chunk */
            if (got < 0) { m->total = 0; m->window_count = 0; return; }
            if ((uint32_t)got > count) got = (int)count;
            m->total = total; m->window_first = first; m->window_count = (uint32_t)got;
            for (uint32_t i = 0; i < (uint32_t)got; ++i) game_from_app(&m->window[i], &b->rows[i]);
            /* a refresh may move the window: re-key from the status seen after the fetch */
            b->window_key = key;
        }
    }
    for (uint32_t i = 0; i < m->window_count; ++i) annotate(b, &m->window[i]);
    for (uint32_t i = m->window_count; i < UI_WINDOW_MAX; ++i) if (m->window[i].appid) memset(&m->window[i], 0, sizeof(UiGame));
}
static void model_carousel(UiBridge *b)
{
    UiModel *m = &b->model;
    uint64_t key = fnv(fnv(fnv(FNV_SEED, &b->catalog_key, 8), &b->favorite_revision, 4), &b->installed_revision, 4);
    key = fnv(fnv(fnv(key, &m->library, sizeof(m->library)), &b->profile_revision, 4), &b->titles_revision, 4);
    if (key == b->carousel_key) goto annotate_only;
    b->carousel_key = key;
    m->carousel_count = 0; m->carousel_kind = UI_CAROUSEL_NONE;
    /* Installed games are shown whatever the accounts (2026-10-28: a signed-out platform's games keep their kept title
     * and their cover from the disk); favourites and the library's first games need a ready library. */
    if (m->library != UI_LIBRARY_READY && !installs_valid(b)) goto annotate_only;
    /* Installed games: most recently played first (game profiles), then
     * most recently installed/updated. */
    unsigned order[UI_INSTALLED_MAX], n = 0;
    uint64_t played[UI_INSTALLED_MAX];
    int any_played = 0;
    for (unsigned i = 0; i < b->installed_count && n < UI_INSTALLED_MAX; ++i)
        if (b->installed[i].state == INSTALL_INSTALLED && !b->installed[i].record) {
            const UiProfileSummary *p = profile_find(b, b->installed[i].appid);
            played[i] = p ? p->last_played : 0;
            any_played |= played[i] != 0;
            order[n++] = i;
        }
    for (unsigned i = 1; i < n; ++i) {
        unsigned k = order[i], j = i;
        while (j && (played[order[j-1]] < played[k] ||
                     (played[order[j-1]] == played[k] && b->installed[order[j-1]].updated_utc < b->installed[k].updated_utc))) {
            order[j] = order[j-1]; --j;
        }
        order[j] = k;
    }
    if (n) {
        m->carousel_kind = any_played ? UI_CAROUSEL_RECENT : UI_CAROUSEL_INSTALLED;
        for (unsigned i = 0; i < n && m->carousel_count < UI_CAROUSEL_MAX; ++i) {
            UiGame *g = &m->carousel[m->carousel_count];
            (void)game_lookup(b, b->installed[order[i]].appid, g);
            if (!g->family || !(m->prefs.ext_flags & UI_EXT_HIDE_FAMILY)) ++m->carousel_count;
        }
    } else if (m->library != UI_LIBRARY_READY) {
        /* nothing installed: the Start screen says what the library needs */
    } else if (b->favorite_count) {
        m->carousel_kind = UI_CAROUSEL_FAVORITES;
        for (uint32_t i = 0; i < b->favorite_count && m->carousel_count < UI_CAROUSEL_MAX; ++i) {
            UiGame *g = &m->carousel[m->carousel_count];
            (void)game_lookup(b, b->favorites[i].appid, g);
            if (!g->family || !(m->prefs.ext_flags & UI_EXT_HIDE_FAMILY)) ++m->carousel_count;
        }
    } else if (m->tab == UI_TAB_ALL) {
        /* First games of the library in the current sort order. */
        uint32_t total = 0;
        int got = b->ops.catalog_window(b->ops.context, 0, UI_CAROUSEL_MAX, b->rows, &total);
        b->jump_key = 0;   /* rows[] overwritten */
        if (got > 0) {
            m->carousel_kind = UI_CAROUSEL_LIBRARY;
            for (int i = 0; i < got && i < (int)UI_CAROUSEL_MAX; ++i) game_from_app(&m->carousel[m->carousel_count++], &b->rows[i]);
        }
    }
annotate_only:
    for (uint32_t i = 0; i < m->carousel_count; ++i) annotate(b, &m->carousel[i]);
    for (uint32_t i = m->carousel_count; i < UI_CAROUSEL_MAX; ++i) if (m->carousel[i].appid) memset(&m->carousel[i], 0, sizeof(UiGame));
}
static void model_detail(UiBridge *b, const NetworkStatus *n, const UiViewRequest *r)
{
    UiModel *m = &b->model;
    uint32_t appid = r ? r->detail_appid : 0;
    /* 7 offline, other providers only; an installed game also without any library (its kept title, the sign-in gate) */
    if (!appid || (!network_library_owner(n)[0] && !installed_find(b, appid))) { if (m->detail.game.appid) memset(&m->detail, 0, sizeof(m->detail)); return; }
    UiGameDetail *d = &m->detail;
    if (d->game.appid != appid || (GAME_ID_IS_STEAM(appid) && b->detail_catalog != n->catalog_revision) || (!d->game.name[0] && b->detail_titles != b->titles_revision)) {
        memset(d, 0, sizeof(*d));
        b->detail_titles = b->titles_revision;   /* a nameless game is looked up again once new titles are kept */
        int found = 0, kept = 0;
        found = !game_lookup_kept(b, appid, &d->game, &kept);
        for (uint32_t i = 0; !found && i < m->window_count; ++i) if (m->window[i].appid == appid && m->window[i].name[0]) { d->game = m->window[i]; found = 1; }
        d->kept_title = (uint8_t)kept;
        /* An Epic game managed by its publisher's launcher (source_type of provider_epic.c): shown, never installable. */
        ContractApp app;
        if (GAME_ID_PROVIDER(appid) == PROVIDER_EPIC && b->ops.catalog_lookup && b->ops.catalog_lookup(b->ops.context, appid, &app) == 0 &&
            app.appid == appid)
            d->unsupported = !strcmp(app.source_type, "third_party");
        /* A GOG game without a Windows version (source_type of provider_gog.c): shown, never installable. */
        else if (GAME_ID_PROVIDER(appid) == PROVIDER_GOG && b->ops.catalog_lookup && b->ops.catalog_lookup(b->ops.context, appid, &app) == 0 &&
                 app.appid == appid)
            d->unsupported = !strcmp(app.source_type, "no_windows") ? 2 : 0;
        /* Opened from the download queue: its record carries the name. */
        for (uint32_t i = 0; !d->game.name[0] && i < m->download_count && i < UI_DOWNLOAD_MAX; ++i)
            if (m->downloads[i].appid == appid && m->downloads[i].name[0]) { copy_name(d->game.name, m->downloads[i].name); found = 1; }
        d->valid = found;
        d->game.appid = appid;
        b->detail_catalog = n->catalog_revision;
    } else if (b->detail_catalog != n->catalog_revision) {
        /* B3: the catalog changed (playtime after a session): only the playtime of the open game is read again. */
        ContractApp app;
        b->detail_catalog = n->catalog_revision;
        if (b->ops.catalog_lookup && b->ops.catalog_lookup(b->ops.context, appid, &app) == 0 && app.appid == appid) {
            d->game.has_playtime = app.has_playtime != 0;
            d->game.playtime_minutes = app.has_playtime ? app.playtime_minutes : 0;
            /* A local game renamed or matched (docs/LOCAL_GAMES.md section 11): its new name while the details are open. */
            if (GAME_ID_PROVIDER(appid) == PROVIDER_LOCAL && app.name[0]) copy_name(d->game.name, app.name);
        }
    }
    annotate(b, &d->game);
    const InstallScanEntry *e = installed_find(b, appid);
    if (GAME_ID_IS_STEAM(appid)) {
        ContractApp listed;
        d->game.no_access = e && n->steam_catalog && !n->steam_from_disk && n->auth_state == 3 && network_steam_known(n) && b->ops.catalog_lookup &&
                            b->ops.catalog_lookup(b->ops.context, appid, &listed) == 1;
    }
    d->target_id = e ? e->target_id : 0; d->size_on_disk = e ? e->size_on_disk : 0;
    d->synchronized_at = n->metadata_updated_at ? n->metadata_updated_at : n->licenses_sync;
    d->has_sync = d->synchronized_at != 0; d->cached = n->metadata_from_disk != 0;
    const UiProfileSummary *p = profile_find(b, appid);
    d->has_profile = p && p->valid; d->compat = p ? p->compat : 0; d->drm = p ? p->drm : 0;
    /* No player's choice: the per-game default (DualSense only for games with native support on a DualSense runtime). */
    d->input_mode = p ? (p->input_default && p->dualsense_native && runtime_dualsense(b) ? GAME_INPUT_DUALSENSE : p->input_mode) : 0;
    d->input_auto = !p || !p->input_chosen;
    d->report_profile = p ? p->report_profile : (IssueReportProfile){0};
    d->report_profile.input = d->input_mode; d->report_profile.input_auto = d->input_auto;
    d->last_played = p ? p->last_played : 0;
    /* Night 2026-11-15 P1: "Ostatnia sesja: ..." (codes + the name; the screen makes the text). */
    d->last_code = p ? p->last_code : 0; d->last_vc = p ? p->last_vc : 0; d->last_seconds = p ? p->last_seconds : 0;
    d->last_offset = p ? p->last_offset : 0;
    memset(d->last_name, 0, sizeof(d->last_name));
    if (p) memcpy(d->last_name, p->last_name, sizeof(d->last_name) - 1);
    /* Download manager: install size, update state, its install record. */
    if (b->ops.detail) b->ops.detail(b->ops.context, appid, d);
    /* A size query that never answers (failed appinfo) turns into "Rozmiar nieznany". */
    d->size_unknown = 0;
    if (d->size_pending && !d->required_bytes) {
        if (b->size_appid != appid) { b->size_appid = appid; b->size_since = b->now; }
        else if (b->now - b->size_since >= UI_SIZE_TIMEOUT_MS) { d->size_pending = 0; d->size_unknown = 1; }
    } else b->size_appid = 0;
    /* Steam Cloud: the download manager runs one sync at a time; its state
     * describes this game only when it is the game of that sync. */
    d->cloud_off = (uint8_t)cloud_skip(b, p ? summary_cloud_mode(p) : GAME_CLOUD_DEFAULT);
    d->cloud_pending = 0;
    for (unsigned i = 0; i < b->pending_count; ++i) d->cloud_pending |= b->pending[i] == appid;
    d->cloud = 0;
    if (m->cloud.appid == appid)
        d->cloud = (uint8_t)(m->cloud.state == UI_CLOUD_DECISION ? 2 : m->cloud.state == UI_CLOUD_DONE ? 1 :
                             m->cloud.state == UI_CLOUD_RUNNING ? 4 : m->cloud.state == UI_CLOUD_FAILED ? 5 : 0);
    /* Home tile (docs/GAME_TILES.md): asked on the worker once per game shown (installed games only: a tile is made for
     * those) and again after a tile job of that game. */
    int installed = d->game.install == UI_INSTALL_INSTALLED || d->game.install == UI_INSTALL_UPDATE;
    d->tile = UI_TILE_UNKNOWN; d->tile_busy = (uint8_t)(b->tile_busy && b->tile_appid == appid);
    if (m->tile_feature == UI_FEATURE_READY && b->ops.tile_status && b->thread_started && installed) {
        if (b->tile_info_appid == appid) d->tile = (uint8_t)b->tile_info;
        else {
            d->tile = UI_TILE_CHECKING;
            pthread_mutex_lock(&b->lock);
            if (!b->tile_status_pending) {
                b->tile_status_pending = 1; b->tile_status_appid = appid; b->tile_status_done = 0;
                b->jobs |= JOB_TILE_STATUS; pthread_cond_signal(&b->condition);
            }
            pthread_mutex_unlock(&b->lock);
        }
    }
}
/* Home tile state picked up from the worker (a late answer for another game only clears the request). */
static void tile_status_poll(UiBridge *b)
{
    if (!b->thread_started) return;
    pthread_mutex_lock(&b->lock);
    if (b->tile_status_done) {
        b->tile_status_done = 0; b->tile_status_pending = 0;
        if (b->tile_status_appid == b->model.detail.game.appid && b->tile_status_appid) {
            b->tile_info_appid = b->tile_status_appid;
            b->tile_info = b->tile_status_rc > UI_TILE_CHECKING && b->tile_status_rc < UI_TILE_COUNT ? b->tile_status_rc : UI_TILE_UNKNOWN;
        }
    }
    pthread_mutex_unlock(&b->lock);
}
/* Kept titles of the installed games (2026-10-28): handed to the worker after every install change and every new library
 * of a provider (catalog revision, Epic sync), so a platform signed out later still shows its installed games' names. */
static void titles_poll(UiBridge *b, const NetworkStatus *n)
{
    if (!b->ops.titles_keep || !b->thread_started) return;
    UiModel *m = &b->model;
    pthread_mutex_lock(&b->lock);
    if (b->titles_done) { b->titles_done = 0; b->titles_pending = 0; ++b->titles_revision; }
    uint64_t key = fnv(FNV_SEED, &b->installed_revision, 4);
    int fields[] = {n->auth_state, n->catalog, n->licenses_state, (int)n->library_providers, m->epic.state, m->epic.sync, m->gog.state, m->gog.sync};
    uint64_t times[] = {n->licenses_sync, n->metadata_updated_at, m->epic.synchronized_at, m->gog.synchronized_at};
    key = fnv(fnv(fnv(key, fields, sizeof(fields)), times, sizeof(times)), n->provider_games, sizeof(n->provider_games));
    if (installs_valid(b) && !b->titles_pending && key != b->titles_key) {
        unsigned count = 0;
        for (unsigned i = 0; i < b->installed_count && count < UI_INSTALLED_MAX; ++i) if (b->installed[i].appid) b->titles_ids[count++] = b->installed[i].appid;
        b->titles_count = count; b->titles_key = key; b->titles_pending = 1;
        b->jobs |= JOB_TITLES; pthread_cond_signal(&b->condition);
    }
    pthread_mutex_unlock(&b->lock);
}
/* Accounts known for launching (network_launch_sign_in): Steam's, Epic's (ui_epic_known). */
static uint32_t accounts_known(const UiModel *m, const NetworkStatus *n)
{
    /* Local games need no account (docs/LOCAL_GAMES.md) and GOG games are DRM-free (docs/GOG_LAUNCH.md: the launch never
     * reads the session; Cloud and playtime wait for it): never a sign-in prompt for either. */
    return (network_steam_known(n) ? 1u << PROVIDER_STEAM : 0u) | (ui_epic_known(&m->epic) ? 1u << PROVIDER_EPIC : 0u) |
           1u << PROVIDER_GOG | 1u << PROVIDER_LOCAL;
}
/* PROVIDER_* the player has to sign in to before appid starts, -1 none. */
static int sign_in_needed(const UiModel *m, uint32_t appid)
{
    unsigned p = GAME_ID_PROVIDER(appid);
    return p < PROVIDER_COUNT && !(m->accounts_known >> p & 1u) ? (int)p : -1;
}
static int sign_in_notice(int provider)
{
    return provider == PROVIDER_EPIC ? UI_NOTICE_SIGN_IN_EPIC : provider == PROVIDER_GOG ? UI_NOTICE_SIGN_IN_GOG :
           provider == PROVIDER_STEAM ? UI_NOTICE_SIGN_IN_STEAM : UI_NOTICE_UNAVAILABLE;
}
/* 2026-12-13 (system_update.c): the start-up check UI_SYSTEM_START_MS after the first sync once the preferences are known,
 * retried UI_SYSTEM_RETRY_MS later up to UI_SYSTEM_TRIES times while it fails for the network
 * (no connection yet at start); notices when a job ends. */
#define UI_SYSTEM_START_MS 4000u
#define UI_SYSTEM_RETRY_MS 60000u
#define UI_SYSTEM_TRIES 3u
static int launch_running(const UiModel *m) { return m->launch.state >= UI_LAUNCH_PREFLIGHT && m->launch.state <= UI_LAUNCH_WAITING; }
static int system_gate_notice(const UiSysUpdate *y) { return y->restart_pending || y->restart_requested ? UI_NOTICE_RESTART_REQUIRED : UI_NOTICE_BUSY; }
static void system_poll(UiBridge *b)
{
    UiModel *m = &b->model;
    if (!b->ops.system_status || !b->ops.system_command) { memset(&m->system, 0, sizeof(m->system)); m->system_rt_ended = 0; return; }
    b->ops.system_status(b->ops.context, &m->system);
    UiSysUpdate *y = &m->system;
    if (!b->system_first) { b->system_first = b->now ? b->now : 1; b->system_cancelled_seen = y->cancelled_seq; b->system_restart_seen = y->restart_seq;
                            b->system_rt_end_seen = y->rt_end_seq; }
    /* Ends of jobs, before anything new starts below (1.4.3 review: the start-up check rewrites rt_state; a runtime job's end is
     * its own record, rt_end_*, consumed by its sequence number - also when no poll saw it RUNNING). A cancelled job (its result,
     * never the request) only says "cancelled"; else the runtime download (ready / failed), an install or rollback that failed,
     * a check of the player that failed, an update found by the start-up check. */
    int cancelled = y->cancelled_seq != b->system_cancelled_seen, rt_end = y->rt_end_seq != b->system_rt_end_seen;
    b->system_rt_end_seen = y->rt_end_seq;
    if (cancelled) { b->system_cancelled_seen = y->cancelled_seq; notice(b, UI_NOTICE_CANCELLED); }
    else {
        if (rt_end && y->rt_end_state != UI_RTF_CANCELLED)
            notice(b, y->rt_end_class == UI_SYSERR_SPACE && !y->rt_end_recover ? UI_NOTICE_NO_SPACE :
                      y->rt_end_state != UI_RTF_OK ? UI_NOTICE_RUNTIME_FAILED :   /* 1.4.2: the template alone needs no restart */
                      y->restart_pending & UI_RESTART_RUNTIME ? UI_NOTICE_RUNTIME_INSTALLED : UI_NOTICE_RUNTIME_READY);
        if ((b->system_up_seen == UI_UPD_INSTALLING || b->system_up_seen == UI_UPD_ROLLING_BACK) && y->up_state == UI_UPD_JOB_FAILED) notice(b, UI_NOTICE_UPDATE_FAILED);
    }
    if (rt_end) {   /* 1.4.3: the top bar says how it ended for a while (a needed restart - also one for the recovery - stays there from restart_pending) */
        m->system_rt_ended = y->rt_end_state == UI_RTF_FAILED && !y->rt_end_recover ? UI_RT_ENDED_FAILED :
                             y->rt_end_state == UI_RTF_OK && !(y->restart_pending & UI_RESTART_RUNTIME) ? UI_RT_ENDED_READY : UI_RT_ENDED_NONE;
        b->system_rt_ended_at = b->now;
    }
    if (b->system_up_seen == UI_UPD_CHECKING && y->up_state != UI_UPD_CHECKING) {
        if (y->up_state == UI_UPD_AVAILABLE && !b->system_user_check) notice(b, UI_NOTICE_UPDATE_AVAILABLE);
        else if (y->up_state == UI_UPD_FAILED && b->system_user_check) notice(b, UI_NOTICE_UPDATE_FAILED);
        b->system_user_check = 0;
    }
    b->system_up_seen = y->up_state;
    const uint32_t channel = 0;   /* 1.4.8: one channel - every version is a release (docs/VERSIONING.md §4) */
    /* Never while a game is being started (its launch jobs refuse to run beside a system job). */
    if(y->valve.end_seq!=b->valve_seen){
        b->valve_seen=y->valve.end_seq;notice(b,y->valve.notice);
        if(y->valve.notice==UI_NOTICE_VALVE_LOAD_FAILED||y->valve.notice==UI_NOTICE_VALVE_INCOMPATIBLE||y->valve.notice==UI_NOTICE_VALVE_RESTORED)b->valve_started=1;
    }
    int idle = !y->busy && !launch_running(m) && !m->steam_panel.busy && !y->restart_requested;
    /* Populate Settings without waiting for the app's network check. A
     * recovered session never schedules the automatic manifest request. */
    if(y->valve.enabled&&idle&&b->recovered&&!y->restart_pending){
        unsigned cmd=b->valve_pending?(unsigned)b->valve_pending:!b->valve_loaded?UI_SYS_CMD_VALVE_LOCAL:
            !b->returned&&!b->valve_started&&b->system_started?UI_SYS_CMD_VALVE_AUTO:0;
        if(cmd&&!b->ops.system_command(b->ops.context,cmd)){
            if(cmd!=UI_SYS_CMD_VALVE_LOCAL)b->valve_started=1;
            b->valve_loaded=1;b->valve_pending=0;b->ops.system_status(b->ops.context,y);idle=0;
        }
    }
    /* A failed startup storage check persists for the session. Don't replace it with a transient "Checking" state. */
    if (!b->system_started && !y->data_access.stage && m->prefs.state != UI_PREFS_LOADING && b->now - b->system_first >= UI_SYSTEM_START_MS && idle) {
        if (!b->ops.system_command(b->ops.context, UI_SYS_CMD(UI_SYS_CMD_STARTUP, channel))) {
            b->system_started = 1; b->system_tries = 1; b->system_user_check = 0; b->ops.system_status(b->ops.context, y);
        } else if (++b->system_start_fails >= UI_SYSTEM_TRIES) b->system_started = 1;   /* refused 3 times: no check in this run */
        else b->system_first = b->now;   /* try again later */
    } else if (b->system_started && idle && y->up_state == UI_UPD_FAILED && y->up_error_class == UI_SYSERR_NETWORK && !b->system_user_check &&
               b->system_tries && b->system_tries < UI_SYSTEM_TRIES) {
        if (!b->system_retry_at) b->system_retry_at = b->now + UI_SYSTEM_RETRY_MS;
        else if (b->now >= b->system_retry_at) {
            ++b->system_tries; b->system_retry_at = 0;   /* counted also when refused: at most UI_SYSTEM_TRIES attempts */
            if (!b->ops.system_command(b->ops.context, UI_SYS_CMD(UI_SYS_CMD_CHECK, channel))) b->ops.system_status(b->ops.context, y);
        }
    }
    if (m->system_rt_ended && (y->rt_state == UI_RTF_RUNNING || b->now - b->system_rt_ended_at >= UI_RT_ENDED_MS)) m->system_rt_ended = UI_RT_ENDED_NONE;
    b->system_up_seen = y->up_state;
}
static void covers_clear(UiBridge *b);
/* "Pobierz wszystkie okładki" (started with the account at the next sync) and "Wyczyść cache" (the covers on screen are
 * dropped once it is done: the next frames load them again). */
static void cache_poll(UiBridge *b, const NetworkStatus *n)
{
    UiModel *m = &b->model;
    m->covers_feature = b->ops.cover_fetch_all && b->ops.cover_fetch_status && b->ops.cover_fetch_cancel ? UI_FEATURE_READY : UI_FEATURE_MISSING;
    m->cache_feature = b->ops.cache_clear && b->ops.cache_clear_state ? UI_FEATURE_READY : UI_FEATURE_MISSING;
    memset(&m->cover_bulk, 0, sizeof(m->cover_bulk));
    if (m->covers_feature == UI_FEATURE_READY) {
        if (b->bulk_request) {
            b->bulk_request = 0;
            errno = 0;
            if (!b->ops.cover_fetch_all(b->ops.context, n)) { notice(b, UI_NOTICE_COVERS_STARTED); b->bulk_seen = 1; }
            else notice(b, errno == ENOENT ? UI_NOTICE_COVERS_EMPTY : errno == EBUSY ? UI_NOTICE_BUSY : errno == ENOSYS ? UI_NOTICE_UNAVAILABLE :
                           UI_NOTICE_FAILED);
        }
        b->ops.cover_fetch_status(b->ops.context, &m->cover_bulk);
        if (m->cover_bulk.state > UI_BULK_CANCELLED) m->cover_bulk.state = UI_BULK_IDLE;
        if (m->cover_bulk.state == UI_BULK_RUNNING) b->bulk_seen = 1;
        else if (b->bulk_seen && (m->cover_bulk.state == UI_BULK_DONE || m->cover_bulk.state == UI_BULK_CANCELLED)) {
            b->bulk_seen = 0;
            notice(b, m->cover_bulk.state == UI_BULK_DONE ? UI_NOTICE_COVERS_DONE : UI_NOTICE_COVERS_CANCELLED);
        }
    }
    m->cache_clear = (uint8_t)b->clear_result;
    if (b->clear_waiting && m->cache_feature == UI_FEATURE_READY) {
        int state = b->ops.cache_clear_state(b->ops.context);
        if (state == UI_CLEAR_DONE || state == UI_CLEAR_FAILED) {
            b->clear_waiting = 0; b->clear_result = state;
            covers_clear(b);   /* also after a partial failure: what is left on the disk loads again */
            notice(b, state == UI_CLEAR_DONE ? UI_NOTICE_CACHE_CLEARED : UI_NOTICE_CACHE_FAILED);
        }
        m->cache_clear = (uint8_t)(b->clear_waiting ? UI_CLEAR_RUNNING : b->clear_result);
    }
    /* "Wyczyść dane odinstalowanych gier…" (docs/GAME_DATA_CLEANUP.md): the glue's state; the end of a removal shows a notice. */
    m->data_feature = b->ops.data_scan && b->ops.data_clean && b->ops.data_status ? UI_FEATURE_READY : UI_FEATURE_MISSING;
    if (m->data_feature == UI_FEATURE_READY) {
        b->ops.data_status(b->ops.context, &m->data_clean);
        if (m->data_clean.state > UI_DATA_FAILED) m->data_clean.state = UI_DATA_IDLE;
        if (b->data_waiting && (m->data_clean.state == UI_DATA_DONE || m->data_clean.state == UI_DATA_FAILED)) {
            b->data_waiting = 0;
            notice(b, m->data_clean.state == UI_DATA_DONE && !m->data_clean.failed ? UI_NOTICE_DATA_CLEANED : UI_NOTICE_DATA_FAILED);
        }
    } else memset(&m->data_clean, 0, sizeof(m->data_clean));
}

/* ====================== WP-J2 ====================== */
/* ---------- preferences ---------- */
int ui_prefs_encode(const UiPrefs *p, unsigned char out[UI_PREFS_FILE_SIZE])
{
    if (!p || !out || p->renderer >= UI_RENDERER_PREF_COUNT || p->tiles >= UI_TILES_PREF_COUNT || p->language >= UI_LANGUAGE_CHOICES) {
        errno = EINVAL; return -1;
    }
    if (p->sync_start > 1 || p->sgdb_covers > 1 || p->show_dlc_tab > 1 || p->sounds_off > 1) { errno = EINVAL; return -1; }
    memset(out, 0, UI_PREFS_FILE_SIZE);
    /* The lowest version that holds the values: earlier builds keep reading a file without the newer settings. */
    memcpy(out, UI_PREFS_MAGIC, 8); put32(out + 8, p->sounds_off ? 6 : p->show_dlc_tab ? 5 : p->sgdb_covers ? 4 : p->sync_start ? 3 : p->language ? 2 : 1); put32(out + 12, p->default_target);
    out[16] = p->renderer; out[17] = p->tiles; out[18] = p->language; out[19] = (unsigned char)(p->sync_start | p->sgdb_covers << 1 | p->show_dlc_tab << 2 | p->sounds_off << 3);
    put32(out + 20, crc32(out, 20));
    return 0;
}
/* Bit 4 of byte 19 (v7, the test channel of 1.4.0-1.4.7) is accepted and ignored since 1.4.8. */
int ui_prefs_decode(const unsigned char *d, size_t size, UiPrefs *p)
{
    if (!d || !p || size != UI_PREFS_FILE_SIZE || memcmp(d, UI_PREFS_MAGIC, 8)) { errno = EINVAL; return -1; }
    uint32_t version = get32(d + 8);
    if (version > 7) { errno = ENOTSUP; return -1; }
    /* v1: no language (byte 18 = 0); v2: + language; v3 (2026-10-27): + byte 19 "Synchronizuj biblioteki przy starcie";
     * v4 (2026-10-29): byte 19 bit 1 "Okładki SteamGridDB dla GOG i Epic"; v5 (2026-10-30): bit 2 "Pokaż zakładkę DLC i inne";
     * v6 (2026-11-02): bit 3 "Dźwięki interfejsu" off; v7 (2026-12-13): bit 4 "Kanał testowy" of the app update. Migration: older files load with the newer settings at their default
     * (off; the sounds on). */
    if (version < 1 || crc32(d, 20) != get32(d + 20) || d[16] >= UI_RENDERER_PREF_COUNT || d[17] >= UI_TILES_PREF_COUNT ||
        (version == 1 ? d[18] != 0 : d[18] >= UI_LANGUAGE_CHOICES) || (version < 3 ? d[19] != 0 : d[19] > (version < 4 ? 1 : version < 5 ? 3 : version < 6 ? 7 : version < 7 ? 15 : 31))) { errno = EINVAL; return -1; }
    memset(p, 0, sizeof(*p));
    p->default_target = get32(d + 12); p->renderer = d[16]; p->tiles = d[17]; p->language = d[18]; p->sync_start = d[19] & 1u; p->sgdb_covers = d[19] >> 1 & 1u;
    p->show_dlc_tab = d[19] >> 2 & 1u; p->sounds_off = d[19] >> 3 & 1u;
    p->state = UI_PREFS_LOADED;
    return 0;
}
/* ui-perf.bin (runtime .37, docs/PERF_OVERLAY.md): Ustawienia's frame limit and performance overlay, beside ui-prefs.bin and not in
 * it - the previous app refuses a ui-prefs.bin of a newer version or with unknown bits, and an app rollback must keep the settings
 * it knows. "PS5UIPF1" @0, u32 version @8, u8 fps_limit (UI_FPS_LIMIT_*) @12, u8 hud_corner (UI_HUD_*) @13, u8 hud_small @14,
 * zero @15..19 (v1), u32 CRC-32 of bytes 0..19 @20. v2 (1.4.3 UX round, Domyślne ustawienia gier): u8 cloud_off @15 (0/1),
 * u8 switch_keys @16 (GAME_SWITCH_PRESET_*), zero @17..19. Written as the lowest version that holds the values (a v1 reader - the
 * first 1.4.3 test builds - keeps the frame limit and the overlay while both new values are at their defaults). Absent, newer or
 * corrupt: the defaults (no limit, top left, 2x, cloud on, keys from the profile), never read-only. 1.4.2 never opens it. 1.4.4 keeps
 * this format as it is (its "Wyjście 120 Hz" is in ui-hz.bin): 1.4.3 reads every ui-perf.bin 1.4.4 writes. */
int ui_prefs_perf_encode(const UiPrefs *p, unsigned char out[UI_PREFS_FILE_SIZE])
{
    if (!p || !out || p->fps_limit >= UI_FPS_LIMIT_PREF_COUNT || p->hud_corner >= UI_HUD_PREF_COUNT || p->hud_small > 1 || p->cloud_off > 1 ||
        p->switch_keys >= UI_SWITCH_KEYS_COUNT) { errno = EINVAL; return -1; }
    memset(out, 0, UI_PREFS_FILE_SIZE);
    memcpy(out, UI_PREFS_PERF_MAGIC, 8); put32(out + 8, p->cloud_off || p->switch_keys ? 2 : 1);
    out[12] = p->fps_limit; out[13] = p->hud_corner; out[14] = p->hud_small; out[15] = p->cloud_off; out[16] = p->switch_keys;
    put32(out + 20, crc32(out, 20));
    return 0;
}
int ui_prefs_perf_decode(const unsigned char *d, size_t size, UiPrefs *p)
{
    if (!d || !p || size != UI_PREFS_FILE_SIZE || memcmp(d, UI_PREFS_PERF_MAGIC, 8)) { errno = EINVAL; return -1; }
    uint32_t version = get32(d + 8);
    if (version != 1 && version != 2) { errno = version > 2 ? ENOTSUP : EINVAL; return -1; }
    if (crc32(d, 20) != get32(d + 20) || d[12] >= UI_FPS_LIMIT_PREF_COUNT || d[13] >= UI_HUD_PREF_COUNT || d[14] > 1 ||
        (version == 1 ? d[15] || d[16] : d[15] > 1 || d[16] >= UI_SWITCH_KEYS_COUNT) || d[17] || d[18] || d[19]) { errno = EINVAL; return -1; }
    /* only these: the rest is ui-prefs.bin's */
    p->fps_limit = d[12]; p->hud_corner = d[13]; p->hud_small = d[14]; p->cloud_off = d[15]; p->switch_keys = d[16];
    return 0;
}
/* ui-hz.bin (1.4.4, docs/GAME_PROFILES.md "Wyjście 120 Hz"): Ustawienia's "Wyjście 120 Hz" of every game on Domyślne, in a file of
 * its own beside ui-perf.bin so that 1.4.3 (which refuses a newer ui-perf.bin) and older never see it and a rollback keeps every
 * setting they know. "PS5UIHZ1" @0, u32 version 1 @8, u8 refresh_120 @12 (0/1), zero @13..19, u32 CRC-32 of bytes 0..19 @20.
 * Absent, newer or corrupt: off (60 Hz, the output of every earlier app), never read-only - the next choice writes it anew. */
int ui_prefs_hz_encode(const UiPrefs *p, unsigned char out[UI_PREFS_FILE_SIZE])
{
    if (!p || !out || p->refresh_120 > 1) { errno = EINVAL; return -1; }
    memset(out, 0, UI_PREFS_FILE_SIZE);
    memcpy(out, UI_PREFS_HZ_MAGIC, 8); put32(out + 8, 1); out[12] = p->refresh_120;
    put32(out + 20, crc32(out, 20));
    return 0;
}
int ui_prefs_hz_decode(const unsigned char *d, size_t size, UiPrefs *p)
{
    if (!d || !p || size != UI_PREFS_FILE_SIZE || memcmp(d, UI_PREFS_HZ_MAGIC, 8)) { errno = EINVAL; return -1; }
    uint32_t version = get32(d + 8);
    if (version != 1) { errno = version > 1 ? ENOTSUP : EINVAL; return -1; }
    if (crc32(d, 20) != get32(d + 20) || d[12] > 1) { errno = EINVAL; return -1; }
    for (int i = 13; i < 20; ++i) if (d[i]) { errno = EINVAL; return -1; }
    p->refresh_120 = d[12];   /* only this */
    return 0;
}
/* ui-ext.bin (1.4.5, docs/LIGHT_BAR.md): app settings added after 1.4.4, in a file of their own beside ui-hz.bin (1.4.4 and older
 * never open it: a rollback keeps every setting they know). "PS5UIEX1" @0, u32 version 1 @8, u32 flags @12 (UI_EXT_*; bits a
 * later app adds are kept as read and written back), zero @16..19, u32 CRC-32 of bytes 0..19 @20. Absent, newer or corrupt:
 * the defaults (flags 0: the light bar on), never read-only - the next choice writes it anew. */
int ui_prefs_ext_encode(const UiPrefs *p, unsigned char out[UI_PREFS_FILE_SIZE])
{
    if (!p || !out) { errno = EINVAL; return -1; }
    memset(out, 0, UI_PREFS_FILE_SIZE);
    memcpy(out, UI_PREFS_EXT_MAGIC, 8); put32(out + 8, 1); put32(out + 12, p->ext_flags);
    put32(out + 20, crc32(out, 20));
    return 0;
}
int ui_prefs_ext_decode(const unsigned char *d, size_t size, UiPrefs *p)
{
    if (!d || !p || size != UI_PREFS_FILE_SIZE || memcmp(d, UI_PREFS_EXT_MAGIC, 8)) { errno = EINVAL; return -1; }
    uint32_t version = get32(d + 8);
    if (version != 1) { errno = version > 1 ? ENOTSUP : EINVAL; return -1; }
    if (crc32(d, 20) != get32(d + 20)) { errno = EINVAL; return -1; }
    for (int i = 16; i < 20; ++i) if (d[i]) { errno = EINVAL; return -1; }
    p->ext_flags = get32(d + 12);   /* only this */
    return 0;
}
static void prefs_poll(UiBridge *b)
{
    if (!b->thread_started) return;
    pthread_mutex_lock(&b->lock);
    if (b->prefs_load_done) {
        b->prefs_load_done = 0;
        UiPrefs loaded;
        int decoded = b->prefs_load_rc == 0 ? ui_prefs_decode(b->prefs_in, b->prefs_in_size, &loaded) : -1, error = errno;
        memset(&b->prefs, 0, sizeof(b->prefs));
        if (b->prefs_load_rc == 0 && !decoded) b->prefs = loaded;
        /* absent or corrupt: defaults (the next save replaces it); unreadable or newer: read-only */
        else if (b->prefs_load_rc == 1 || (b->prefs_load_rc == 0 && error == EINVAL)) b->prefs.state = UI_PREFS_LOADED;
        else b->prefs.state = UI_PREFS_READONLY;
        /* runtime .37: ui-perf.bin on top; absent: the defaults. 1.4.3 review: existing but unreadable, corrupt or newer - the frame
         * limit and overlay keep their defaults, "Zapisy w chmurze" is paused for games on Domyślnie (never on by a guess), said
         * once, and the file is read again every PERF_RETRY_MS until it reads or a choice in Ustawienia writes it anew */
        perf_apply(&b->prefs, b->perf_load_rc, b->perf_in, b->perf_in_size);
        /* 1.4.4: ui-hz.bin on top; absent, unreadable or corrupt: off (60 Hz) */
        b->prefs.refresh_120 = 0; if (b->hz_load_rc == 0) (void)ui_prefs_hz_decode(b->hz_in, b->hz_in_size, &b->prefs);
        /* 1.4.5: ui-ext.bin on top; absent, unreadable or corrupt: the defaults (the light bar on) */
        b->prefs.ext_flags = 0; if (b->ext_load_rc == 0) (void)ui_prefs_ext_decode(b->ext_in, b->ext_in_size, &b->prefs);
        if (b->prefs.cloud_unknown) { notice(b, UI_NOTICE_CLOUD_PREFS_UNREADABLE); b->perf_retry_at = b->now + PERF_RETRY_MS; }
    }
    if (b->perf_retry_done) {
        b->perf_retry_done = 0; b->perf_retry_busy = 0;
        if (b->prefs.cloud_unknown) {   /* still unknown (no choice saved meanwhile) */
            UiPrefs next = b->prefs;
            next.cloud_off = 0; perf_apply(&next, b->perf_retry_rc, b->perf_retry_in, b->perf_retry_size);
            if (!next.cloud_unknown) b->prefs = next;   /* read now (or gone: the defaults) */
            else b->perf_retry_at = b->now + PERF_RETRY_MS;
        }
    }
    if (b->prefs.cloud_unknown && b->prefs.state != UI_PREFS_LOADING && !b->perf_retry_busy && b->now >= b->perf_retry_at && b->ops.favorites_read) {
        b->perf_retry_busy = 1; b->jobs |= JOB_PERF_READ; pthread_cond_signal(&b->condition);
    }
    if (b->prefs_save_done) {
        b->prefs_save_done = 0;
        notice(b, b->prefs_save_rc ? UI_NOTICE_SETTINGS_FAILED : b->prefs_notice ? b->prefs_notice : UI_NOTICE_SETTINGS_SAVED);
    }
    if (b->ui_lang_save_done) { b->ui_lang_save_done = 0; if (b->ui_lang_save_rc) notice(b, UI_NOTICE_SETTINGS_FAILED); }
    pthread_mutex_unlock(&b->lock);
}
/* Applies one preference change and saves the file on the worker. */
static int prefs_change(UiBridge *b, const UiIntent *in)
{
    if (b->prefs.state != UI_PREFS_LOADED) {
        notice(b, b->prefs.state == UI_PREFS_READONLY ? UI_NOTICE_SETTINGS_FAILED : UI_NOTICE_UNAVAILABLE);
        return 1;
    }
    UiPrefs next = b->prefs;
    int code = UI_NOTICE_SETTINGS_SAVED;
    if (in->kind == UI_INTENT_DEFAULT_TARGET) {
        const StorageTarget *t = in->value && b->targets_valid ? storage_targets_find(&b->targets, in->value) : NULL;
        if (in->value && (!t || t->status != STORAGE_STATUS_READY)) { notice(b, UI_NOTICE_NO_TARGET); return 1; }
        next.default_target = in->value;
    } else if (in->kind == UI_INTENT_PREF_RENDERER) {
        if (in->value >= UI_RENDERER_PREF_COUNT) { errno = EINVAL; return -1; }
        next.renderer = (uint8_t)in->value; code = UI_NOTICE_RESTART;
    } else if (in->kind == UI_INTENT_PREF_LANGUAGE) {
        if (in->value >= UI_LANGUAGE_CHOICES) { errno = EINVAL; return -1; }
        next.language = (uint8_t)in->value;
    } else if (in->kind == UI_INTENT_PREF_SYNC) {
        if (in->value > 1) { errno = EINVAL; return -1; }
        next.sync_start = (uint8_t)in->value;   /* applies at the next start (app_shell reads it once) */
    } else if (in->kind == UI_INTENT_PREF_SGDB_COVERS) {
        if (in->value > 1) { errno = EINVAL; return -1; }
        next.sgdb_covers = (uint8_t)in->value;  /* the images worker follows at the next sync (custom_covers_poll) */
    } else if (in->kind == UI_INTENT_PREF_FAMILY) {
        if (in->value > 1) { errno = EINVAL; return -1; }
        next.ext_flags = in->value ? next.ext_flags & ~UI_EXT_HIDE_FAMILY : next.ext_flags | UI_EXT_HIDE_FAMILY;
    } else if (in->kind == UI_INTENT_PREF_DLC_TAB) {
        if (in->value > 1) { errno = EINVAL; return -1; }
        next.show_dlc_tab = (uint8_t)in->value; /* hidden while active: the next sync shows "Wszystkie" (model_account) */
    } else if (in->kind == UI_INTENT_PREF_SOUNDS) {
        if (in->value > 1) { errno = EINVAL; return -1; }
        next.sounds_off = (uint8_t)!in->value;  /* the frame loop reads model->prefs every frame */
    } else if (in->kind == UI_INTENT_PREF_FPS_LIMIT) {   /* runtime .37: the next launches use them (perf_poll) */
        if (in->value >= UI_FPS_LIMIT_PREF_COUNT) { errno = EINVAL; return -1; }
        next.fps_limit = (uint8_t)in->value;
    } else if (in->kind == UI_INTENT_PREF_HUD_CORNER) {
        if (in->value >= UI_HUD_PREF_COUNT) { errno = EINVAL; return -1; }
        next.hud_corner = (uint8_t)in->value;
    } else if (in->kind == UI_INTENT_PREF_HUD_SIZE) {
        if (in->value > 2) { errno = EINVAL; return -1; }
        if (in->value == 2) next.ext_flags |= UI_EXT_HUD_XL;
        else {
            next.ext_flags &= ~UI_EXT_HUD_XL;
            next.hud_small = (uint8_t)in->value;
        }
    } else if (in->kind == UI_INTENT_PREF_CLOUD) {   /* 1.4.3: the next launches and uploads follow it (cloud_skip) */
        if (in->value > 1) { errno = EINVAL; return -1; }
        next.cloud_off = (uint8_t)!in->value;
    } else if (in->kind == UI_INTENT_PREF_SWITCH_KEYS) {   /* the next launches (perf_poll) */
        if (in->value >= UI_SWITCH_KEYS_COUNT) { errno = EINVAL; return -1; }
        next.switch_keys = (uint8_t)in->value;
    } else if (in->kind == UI_INTENT_PREF_HZ) {   /* 1.4.4: the next launches of games on Domyślne (perf_poll) */
        if (in->value > 1) { errno = EINVAL; return -1; }
        next.refresh_120 = (uint8_t)in->value;
    } else if (in->kind == UI_INTENT_PREF_THEME) {
        if (in->value >= UI_THEME_COUNT) { errno = EINVAL; return -1; }
        next.ext_flags = (next.ext_flags & ~UI_EXT_THEME_MASK) | (in->value << UI_EXT_THEME_SHIFT);
    } else if (in->kind == UI_INTENT_PREF_LIGHTBAR) {   /* 1.4.5: the frame loop follows it at once (docs/LIGHT_BAR.md) */
        if (in->value > 1) { errno = EINVAL; return -1; }
        next.ext_flags = in->value ? next.ext_flags & ~UI_EXT_LIGHTBAR_OFF : next.ext_flags | UI_EXT_LIGHTBAR_OFF;
    } else {
        if (in->value >= UI_TILES_PREF_COUNT) { errno = EINVAL; return -1; }
        next.tiles = (uint8_t)in->value;
    }
    /* runtime .37: the frame limit and the overlay go to ui-perf.bin alone, the rest to ui-prefs.bin alone */
    const int size_change = in->kind == UI_INTENT_PREF_HUD_SIZE;
    const int perf = in->kind == UI_INTENT_PREF_FPS_LIMIT || in->kind == UI_INTENT_PREF_HUD_CORNER || (size_change && in->value != 2) ||
                     in->kind == UI_INTENT_PREF_CLOUD || in->kind == UI_INTENT_PREF_SWITCH_KEYS;
    const int hz = in->kind == UI_INTENT_PREF_HZ;   /* 1.4.4: ui-hz.bin alone (ui-perf.bin stays what 1.4.3 reads) */
    const int ext = in->kind == UI_INTENT_PREF_FAMILY || in->kind == UI_INTENT_PREF_LIGHTBAR || in->kind == UI_INTENT_PREF_THEME ||
                    (size_change && (in->value == 2 || (b->prefs.ext_flags & UI_EXT_HUD_XL)));
    /* 1.4.3 review: a ui-perf.bin written while "Zapisy w chmurze" was unknown holds the paused value (off) unless chosen now */
    if (perf) next.cloud_unknown = 0;
    unsigned char out[UI_PREFS_FILE_SIZE];
    unsigned char ext_out[UI_PREFS_FILE_SIZE];
    if ((ext && ui_prefs_ext_encode(&next, ext_out)) ||
        (hz ? ui_prefs_hz_encode(&next, out) : perf ? ui_prefs_perf_encode(&next, out) : !ext && ui_prefs_encode(&next, out)) ||
        !b->ops.favorites_write ||
        !b->thread_started) {
        notice(b, UI_NOTICE_SETTINGS_FAILED); return 1;
    }
    b->prefs = next;
    pthread_mutex_lock(&b->lock);
    if (ext) {
        memcpy(b->ext_out, ext_out, sizeof(ext_out));
        b->prefs_save_files |= PREFS_FILE_EXT;
    }
    if (!ext || perf) {
        memcpy(hz ? b->hz_out : perf ? b->perf_out : b->prefs_out, out, sizeof(out));
        b->prefs_save_files |= hz ? PREFS_FILE_HZ : perf ? PREFS_FILE_PERF : PREFS_FILE_MAIN;
    }
    b->prefs_notice = code;
    b->jobs |= JOB_PREFS_SAVE; pthread_cond_signal(&b->condition);
    pthread_mutex_unlock(&b->lock);
    return 0;
}
/* "Język aplikacji" (docs/I18N.md): the new language shows from the next frame (texts are resolved while drawing);
 * ui-lang.txt is written on the worker. Works before ui-prefs.bin is loaded and without it (separate file). */
static int app_language_change(UiBridge *b, const UiIntent *in)
{
    const char *pref = i18n_choice(in->value);
    if (!pref[0]) { errno = EINVAL; return -1; }
    if (i18n_set_preference(pref)) return -1;
    char line[I18N_CODE_BYTES + 1];
    size_t size = i18n_pref_encode(pref, line);
    if (!size || !b->ops.favorites_write || !b->thread_started) { notice(b, UI_NOTICE_SETTINGS_FAILED); return 1; }
    pthread_mutex_lock(&b->lock);
    memcpy(b->ui_lang_out, line, sizeof(line)); b->ui_lang_out_size = size;
    b->jobs |= JOB_LANG_SAVE; pthread_cond_signal(&b->condition);
    pthread_mutex_unlock(&b->lock);
    return 0;
}
/* Game language: applied once the preferences are known and on every change;
 * the settings row shows the choice ("Automatycznie (<console language>)"), made again at every sync in the active app
 * language (UI thread). The language names still come from steamworks_language_label (stage E3: by code). */
static void language_poll(UiBridge *b)
{
    UiModel *m = &b->model;
    unsigned choice = b->prefs.language < UI_LANGUAGE_CHOICES ? b->prefs.language : 0;
    const char *name = steamworks_language_choice(choice);
    if (b->names_generation != i18n_generation()) language_names(b);
    if (choice) snprintf(m->language_label, sizeof(m->language_label), "%s", steamworks_language_label(name));
    else I18N_FORMAT(m->language_label, sizeof(m->language_label), I18N_BRIDGE_GAME_LANGUAGE_AUTO,
                     I18N_ARG_STR("language", steamworks_language_label(steamworks_system_language())));
    if (b->prefs.state == UI_PREFS_LOADING || b->language_applied == (int)choice) return;
    b->language_applied = (int)choice;
    if (b->ops.language) b->ops.language(b->ops.context, choice ? name : NULL);
}
/* Runtime .37 (docs/PERF_OVERLAY.md): Ustawienia's frame limit and overlay corner/size to the launches, once loaded and on change. */
static void perf_poll(UiBridge *b)
{
    const UiPrefs *p = &b->prefs;
    int packed = (int)UI_PERF_PACK_PREFS(p);
    if (p->state == UI_PREFS_LOADING) return;
    /* 1.4.3: Ustawienia's cloud default for the worker (a session result's pending upload is not recorded while it is off) */
    pthread_mutex_lock(&b->lock); b->cloud_default_off = p->cloud_off ? 1 : 0; pthread_mutex_unlock(&b->lock);
    if (b->perf_applied == packed) return;
    b->perf_applied = packed;
    if (b->ops.perf) b->ops.perf(b->ops.context, (unsigned)packed);
}
void ui_bridge_cover_light(UiBridge *b, uint32_t appid, uint32_t rgb)
{
    if (!b) return;
    if (!appid || rgb > 0xFFFFFFu) appid = 0, rgb = GAME_COVER_LIGHT_NONE;   /* never a colour without its game */
    if (appid == b->light_appid && rgb == b->light_rgb) return;
    b->light_appid = appid; b->light_rgb = rgb;
    if (b->ops.cover_light) b->ops.cover_light(b->ops.context, appid, rgb);
}
/* One-time start-up upkeep on the worker (runtime check, profiles.lst). */
static void cleanup_poll(UiBridge *b)
{
    if (!b->ops.launch_cleanup || !b->thread_started || b->cleanup_state == 2) return;
    pthread_mutex_lock(&b->lock);
    if (b->cleanup_state == 1 && b->cleanup_done) {
        b->cleanup_done = 0;
        if (b->cleanup_rc == 1) { b->cleanup_state = 0; b->cleanup_at = b->now + UI_CLEANUP_RETRY_MS; }
        else b->cleanup_state = 2;
    }
    if (b->cleanup_state == 0 && b->now >= b->cleanup_at) { b->cleanup_state = 1; b->jobs |= JOB_CLEANUP; pthread_cond_signal(&b->condition); }
    pthread_mutex_unlock(&b->lock);
}
void ui_bridge_set_renderer(UiBridge *b, int backend, int gpu_build)
{
    if (!b) return;
    b->renderer_backend = backend; b->gpu_build = gpu_build ? 1 : 0; b->sync_forced = 1;
}

/* ---------- control profile editor ---------- */
static void edit_to_model(UiBridge *b)
{
    UiProfileEdit *e = &b->model.profile;
    const GameProfile *g = b->edit;
    e->mode = (uint8_t)game_profile_input_mode(g, runtime_dualsense(b)); e->preset = g->preset; e->mouse_stick = g->mouse_stick; e->deadzone = g->deadzone;
    e->trigger_deadzone = g->trigger_deadzone; e->rumble = g->rumble;
    e->trigger_rumble = g->trigger_rumble; e->trigger_resistance = g->trigger_resistance; e->light_bar = g->light_bar;
    e->input_switch = g->input_switch; e->switch_preset = g->switch_preset;
    e->pad_switch = g->pad_switch;
    e->players = g->players; e->audio = g->audio; e->refresh = g->refresh; e->overlay = g->overlay; e->guard = g->guard; e->no_frame = g->no_frame;
    e->children = g->children; e->dxvk = g->dxvk; e->d3dx = g->d3dx; e->fps_limit = g->fps_limit;
    e->windows_language = g->windows_language;
    e->sud = g->sud; e->cpu_cores = g->cpu_cores; e->denuvo = g->detected_valid && (g->detected.import_flags & PE_HINT_DENUVO) ? 1 : 0;   /* 1.4.5 */
    e->mouse_speed = g->mouse_speed;
    for (unsigned i = 0; i < UI_BIND_BUTTONS; ++i) e->bindings[i] = g->buttons[i];
    for (unsigned i = 0; i < UI_BIND_STICKS; ++i) e->bindings[UI_BIND_BUTTONS + i] = g->stick_keys[i];
    e->graphics = (g->overrides & GAME_OVERRIDE_GRAPHICS) && g->graphics <= GAME_GRAPHICS_2D ? g->graphics : 0;
    e->detected = g->detected_valid ? 1 : 0;
    e->detected_graphics = g->detected_valid && g->detected.graphics <= GAME_GRAPHICS_D3D12 ? g->detected.graphics : 0;
    e->ddraw = g->ddraw ? GAME_DDRAW_WINE : GAME_DDRAW_GAME;
    e->cloud_off = g->cloud_off; e->cloud_on = g->cloud_on && !g->cloud_off;
    e->steam_mode = g->steam_mode;
    e->wine_debug = g->wine_debug;
    memcpy(e->wine_channels, g->wine_channels, sizeof(e->wine_channels)); e->wine_channels[sizeof(e->wine_channels) - 1] = 0;
    {GameProfile automatic_steam = *g; automatic_steam.steam_mode = GAME_STEAM_AUTO;
     e->steam_detected = (uint8_t)(g->detected_valid && game_profile_steam_client(&automatic_steam, g->detected.import_flags));}
    e->steam_api = (uint8_t)(g->detected_valid && ((g->detected.import_flags & (PE_IMPORT_STEAM_API | PE_IMPORT_STEAM_API64)) ||
                   g->detected.drm == GAME_DRM_STEAMWORKS || g->detected.drm == GAME_DRM_STEAMSTUB || g->detected.drm == GAME_DRM_STEAMSTUB_UNWRAPPED));
    /* "Profil gry" */
    e->input_auto = !(g->overrides & GAME_OVERRIDE_INPUT);
    GameProfile automatic = *g;
    if (!e->input_auto && b->ops.profile_change) (void)b->ops.profile_change(b->ops.context, &automatic, UI_PCHANGE_INPUT_AUTO, NULL, 0);
    e->auto_mode = (uint8_t)game_profile_input_mode(&automatic, runtime_dualsense(b));
    e->arch = g->arch;
    e->exe_auto = !(g->overrides & GAME_OVERRIDE_EXECUTABLE); e->args_auto = !(g->overrides & GAME_OVERRIDE_ARGUMENTS);
    e->dir_auto = !(g->overrides & GAME_OVERRIDE_WORKING_DIR);
    memcpy(e->executable, g->executable, sizeof(e->executable)); memcpy(e->arguments, g->arguments, sizeof(e->arguments));
    memcpy(e->working_dir, g->working_dir, sizeof(e->working_dir));
    const GameProfileDetected *x = &g->detected;
    int detected = g->detected_valid != 0;
    memset(e->detected_executable, 0, sizeof(e->detected_executable)); memset(e->detected_arguments, 0, sizeof(e->detected_arguments));
    memset(e->detected_dir, 0, sizeof(e->detected_dir));
    if (detected) {
        memcpy(e->detected_executable, x->executable, sizeof(e->detected_executable));
        memcpy(e->detected_arguments, x->arguments, sizeof(e->detected_arguments));
        memcpy(e->detected_dir, x->working_dir, sizeof(e->detected_dir));
    }
    const GameRuntimeOptions *o = &g->runtime;
    e->desktop_width = o->desktop_width; e->desktop_height = o->desktop_height; e->scaling = o->scaling; e->view = o->view;
    e->show_fps = o->show_fps; e->cpu = o->cpu; e->thread_scheduling = o->thread_scheduling; e->shared_input = o->shared_input;
    e->fast_clock = o->fast_clock; e->env_count = o->env_count; memcpy(e->env, o->env, sizeof(e->env));
    e->language = g->language < UI_LANGUAGE_CHOICES ? g->language : 0;
}
/* "Język gry" of the editor (every frame while it is open): the game's languages from the worker, the language asked for
 * (the profile's choice, else Ustawienia -> Język gier, else the console's) and the one a launch would use - the same rule
 * as the launch (steamworks_language_effective: the game lacks it -> English -> its first language). */
static void languages_request(UiBridge *b, uint32_t appid)
{
    memset(&b->lang, 0, sizeof(b->lang));
    b->lang.appid = appid;
    if (!b->ops.game_languages || !b->thread_started) { b->lang.state = UI_GAME_LANG_FAILED; return; }
    b->lang.state = UI_GAME_LANG_LOADING;
    pthread_mutex_lock(&b->lock);
    b->lang_appid = appid; b->lang_done = 0; b->jobs |= JOB_LANGUAGES; pthread_cond_signal(&b->condition);
    pthread_mutex_unlock(&b->lock);
}
static void languages_poll(UiBridge *b)
{
    UiProfileEdit *e = &b->model.profile;
    if (b->thread_started) {
        pthread_mutex_lock(&b->lock);
        if (b->lang_done) { b->lang_done = 0; if (b->lang_out.appid == b->lang.appid) b->lang = b->lang_out; }
        pthread_mutex_unlock(&b->lock);
    }
    if (e->state != UI_PROFILE_READY && e->state != UI_PROFILE_SAVING) return;
    const UiGameLanguages *l = &b->lang;
    int listed = l->appid == e->appid && l->state == UI_GAME_LANG_READY;
    uint32_t supported = listed ? l->supported : 0;
    e->language_state = l->appid == e->appid ? l->state : UI_GAME_LANG_NONE;
    unsigned choice = e->language < UI_LANGUAGE_CHOICES ? e->language : 0;
    unsigned fallback = b->prefs.language < UI_LANGUAGE_CHOICES ? b->prefs.language : 0;
    const char *wanted = choice ? steamworks_language_choice(choice) : fallback ? steamworks_language_choice(fallback) : NULL;
    int reason = 0;
    const char *used = steamworks_language_effective(wanted, supported, &reason);
    e->language_wanted = (uint8_t)steamworks_language_index(steamworks_language_resolve(wanted));
    e->language_effective = (uint8_t)steamworks_language_index(used);
    e->language_reason = (uint8_t)reason;
    uint8_t choices[UI_LANGUAGE_CHOICES];
    unsigned count = steamworks_language_choices(supported, choices, UI_LANGUAGE_CHOICES);
    int seen = !choice;
    for (unsigned i = 0; i < count; ++i) seen |= choices[i] == choice;
    if (!seen && count < UI_LANGUAGE_CHOICES) choices[count++] = (uint8_t)choice;   /* the player's own choice stays listed */
    memset(e->language_choices, 0, sizeof(e->language_choices));
    memcpy(e->language_choices, choices, count);
    e->language_count = (uint8_t)count;
}
/* .exe files / folders of the game the editor shows (worker job, result picked up here). */
static void files_request(UiBridge *b, uint32_t appid)
{
    UiProfileFiles *f = &b->model.profile_files;
    memset(f, 0, sizeof(*f));
    f->appid = appid;
    if (!b->ops.profile_files || !b->thread_started) { f->state = UI_FILES_FAILED; return; }
    f->state = UI_FILES_LOADING;
    pthread_mutex_lock(&b->lock);
    b->files_appid = appid; b->files_done = 0; b->jobs |= JOB_FILES; pthread_cond_signal(&b->condition);
    pthread_mutex_unlock(&b->lock);
}
static void files_poll(UiBridge *b)
{
    if (!b->thread_started) return;
    UiProfileFiles *f = &b->model.profile_files;
    pthread_mutex_lock(&b->lock);
    if (b->files_done) {
        b->files_done = 0;
        if (b->files_out && b->files_out->appid == f->appid && f->state == UI_FILES_LOADING) {
            *f = *b->files_out;
            f->state = b->files_rc == 0 ? UI_FILES_READY : b->files_rc == 1 ? UI_FILES_MISSING : UI_FILES_FAILED;
            if (f->file_count > UI_PICK_MAX) f->file_count = UI_PICK_MAX;
            if (f->dir_count > UI_PICK_MAX) f->dir_count = UI_PICK_MAX;
            if (f->state != UI_FILES_READY) f->file_count = f->dir_count = 0;
        }
        memory_free(b->files_out); b->files_out = NULL;
    }
    pthread_mutex_unlock(&b->lock);
}
static void edit_load(UiBridge *b, uint32_t appid)
{
    UiProfileEdit *e = &b->model.profile;
    memset(e, 0, sizeof(*e));
    e->appid = appid; e->state = UI_PROFILE_LOADING;
    pthread_mutex_lock(&b->lock);
    b->edit_job_appid = appid; b->edit_load_done = 0; b->jobs |= JOB_EDIT_LOAD; pthread_cond_signal(&b->condition);
    pthread_mutex_unlock(&b->lock);
}
/* Damaged / newer-version profile: removed on the worker, then the defaults load. */
static int edit_reset(UiBridge *b, uint32_t appid)
{
    UiProfileEdit *e = &b->model.profile;
    if (!b->thread_started || !b->ops.profile_reset) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
    if (e->state != UI_PROFILE_FAILED || e->appid != appid) return 1;
    memset(e, 0, sizeof(*e));
    e->appid = appid; e->state = UI_PROFILE_LOADING;
    pthread_mutex_lock(&b->lock);
    b->edit_job_appid = appid; b->edit_load_done = 0; b->edit_reset_rc = 0; b->jobs |= JOB_EDIT_RESET | JOB_EDIT_LOAD;
    pthread_cond_signal(&b->condition);
    pthread_mutex_unlock(&b->lock);
    b->edit_resetting = 1;
    return 0;
}
static void edit_save(UiBridge *b)
{
    UiProfileEdit *e = &b->model.profile;
    if (!b->thread_started || !b->ops.profile_save) { notice(b, UI_NOTICE_PROFILE_FAILED); return; }
    pthread_mutex_lock(&b->lock);
    *b->edit_out = *b->edit;   /* the worker copies it under the lock */
    b->edit_save_done = 0; b->jobs |= JOB_EDIT_SAVE; pthread_cond_signal(&b->condition);
    pthread_mutex_unlock(&b->lock);
    e->state = UI_PROFILE_SAVING;
}
static void edit_poll(UiBridge *b)
{
    if (!b->thread_started) return;
    UiProfileEdit *e = &b->model.profile;
    pthread_mutex_lock(&b->lock);
    if (b->edit_load_done) {
        b->edit_load_done = 0;
        /* Only the result of this game's load counts: a late result of a load
         * the player already left (another game, or an earlier load of this
         * one while a newer load is queued) is dropped; the queued load follows. */
        if (b->edit_resetting) { b->edit_resetting = 0; notice(b, b->edit_reset_rc ? UI_NOTICE_PROFILE_FAILED : UI_NOTICE_PROFILE_RESET); }
        if (e->state == UI_PROFILE_LOADING && e->appid == b->edit_loaded_appid && e->appid == b->edit_job_appid) {
            if (b->edit_load_rc >= 0 && b->edit_in->appid == e->appid) {
                *b->edit = *b->edit_in;
                if (b->edit->language >= UI_LANGUAGE_CHOICES) b->edit->language = 0;
                b->edit_language_base = b->edit->language;
                e->state = UI_PROFILE_READY; e->existed = b->edit_load_rc == 0; e->dirty = 0;
                edit_to_model(b);
            } else e->state = UI_PROFILE_FAILED;
        }
        memset(b->edit_in, 0, sizeof(*b->edit_in));
    }
    if (b->edit_save_done) {
        b->edit_save_done = 0;
        int ok = b->edit_save_rc == 0;
        notice(b, ok ? UI_NOTICE_PROFILE_SAVED : UI_NOTICE_PROFILE_FAILED);
        /* A new "Język gry": the download manager checks the game's language depots again (update offered). */
        if (ok && b->edit_saved_appid == e->appid && b->edit_saved_language != b->edit_language_base) {
            b->edit_language_base = b->edit_saved_language;
            if (b->ops.language_changed) b->ops.language_changed(b->ops.context, b->edit_saved_appid);
        }
        if (ok) {
            /* The details screen shows the new control mode without a re-read. */
            for (uint32_t i = 0; i < b->profile_count; ++i)
                if (b->profiles[i].appid == b->edit_saved_appid) {
                    b->profiles[i].input_mode = b->edit_saved_mode; b->profiles[i].input_default = b->edit_saved_default; b->profiles[i].valid = 1;
                    b->profiles[i].input_chosen = b->edit_saved_chosen; b->profiles[i].dualsense_native = b->edit_saved_native;
                    /* 1.4.3 review: and its cloud mode (deferred uploads read it afresh anyway: cloud_mode_fresh) */
                    b->profiles[i].cloud_off = b->edit_saved_cloud == GAME_CLOUD_OFF; b->profiles[i].cloud_on = b->edit_saved_cloud == GAME_CLOUD_ON;
                }
            ++b->profile_revision;
        }
        if (e->state == UI_PROFILE_SAVING) {
            e->state = UI_PROFILE_READY;
            if (ok) e->dirty = 0, e->existed = 1;
            if (b->edit_close_after_save) { b->edit_close_after_save = 0; memset(e, 0, sizeof(*e)); }
        }
    }
    pthread_mutex_unlock(&b->lock);
    if (b->edit_pending_load && e->state != UI_PROFILE_SAVING) { uint32_t appid = b->edit_pending_load; b->edit_pending_load = 0; edit_load(b, appid); }
}
/* game_profile_set_* through the op (pure; no link dependency). -1 when missing or refused. */
static int change(UiBridge *b, GameProfile *g, int kind, const char *text, uint32_t value)
{
    if (!b->ops.profile_change) { errno = ENOSYS; return -1; }
    return b->ops.profile_change(b->ops.context, g, kind, text, value) ? -1 : 0;
}
/* The runtime .6 mouse values (side buttons, wheel) only for a runtime declaring mouse_wheel: the picker shows them only then. */
static int binding_valid(const UiBridge *b, uint32_t v)
{
    if (game_binding_mouse_wheel(v)) return b->model.runtime_caps_known && (b->model.runtime_caps & UI_RUNTIME_CAP_MOUSE_WHEEL);
    return v == GAME_BIND_NONE || (v >= 1u && v <= 254u) || v == GAME_BIND_MOUSE_LEFT || v == GAME_BIND_MOUSE_RIGHT ||
           v == GAME_BIND_MOUSE_MIDDLE;
}
static int edit_set(UiBridge *b, const UiIntent *in)
{
    UiProfileEdit *e = &b->model.profile;
    unsigned field = in->value >> 16 & 0xffu, v = in->value & 0xffffu;
    if (e->state != UI_PROFILE_READY || in->appid != e->appid) return 1; /* loading/saving: ignored */
    GameProfile *g = b->edit;
    /* Control fields mark GAME_OVERRIDE_INPUT; the "Profil gry" launch and runtime fields never touch the controls. */
    int controls = field == UI_PFIELD_MODE || field == UI_PFIELD_PRESET || field == UI_PFIELD_MOUSE || field == UI_PFIELD_SPEED ||
                   field == UI_PFIELD_DEADZONE || field == UI_PFIELD_TRIGGER_DEADZONE || field == UI_PFIELD_RUMBLE ||
                   (field >= UI_PFIELD_BIND && field < UI_PFIELD_BIND + UI_BIND_COUNT);
    const UiProfileFiles *files = &b->model.profile_files;
    int listed = files->state == UI_FILES_READY && files->appid == e->appid;
    GameRuntimeOptions *o = &g->runtime;
    /* The first control change keeps the mode the editor showed (DualSense as the runtime default). */
    if (controls && !(g->overrides & GAME_OVERRIDE_INPUT)) g->input_mode = (uint8_t)game_profile_input_mode(g, runtime_dualsense(b));
    switch (field) {
    case UI_PFIELD_GRAPHICS:
        if (v > GAME_GRAPHICS_2D) goto invalid;
        if (v == GAME_GRAPHICS_AUTO) {   /* automatic: back to the detected API, a later detection may change it */
            g->overrides &= ~(uint32_t)GAME_OVERRIDE_GRAPHICS;
            g->graphics = g->detected_valid && g->detected.graphics <= GAME_GRAPHICS_D3D12 ? g->detected.graphics : GAME_GRAPHICS_AUTO;
        } else { g->graphics = (uint8_t)v; g->overrides |= GAME_OVERRIDE_GRAPHICS; }
        break;
    case UI_PFIELD_DDRAW: if (v > GAME_DDRAW_WINE) goto invalid; g->ddraw = (uint8_t)v; break;
    case UI_PFIELD_CLOUD: if (v > GAME_CLOUD_ON) goto invalid; g->cloud_off = v == GAME_CLOUD_OFF; g->cloud_on = v == GAME_CLOUD_ON; break;   /* 1.4.3: + Domyślnie */
    case UI_PFIELD_STEAM: if (v > GAME_STEAM_CLIENT) goto invalid; g->steam_mode = (uint8_t)v; break;
    case UI_PFIELD_WINE_DEBUG: if (v > GAME_WINE_DEBUG_VERBOSE) goto invalid; g->wine_debug = (uint8_t)v; break;
    case UI_PFIELD_INPUT_AUTO:   /* the per-game default */
        if (change(b, g, UI_PCHANGE_INPUT_AUTO, NULL, 0)) goto invalid;
        break;
    case UI_PFIELD_EXECUTABLE:
        if (!v) { if (change(b, g, UI_PCHANGE_EXECUTABLE, NULL, 0)) goto invalid; break; }
        if (!listed || v > files->file_count || change(b, g, UI_PCHANGE_EXECUTABLE, files->files[v - 1].path, files->files[v - 1].arch)) goto invalid;
        break;
    case UI_PFIELD_WORKDIR:
        if (!v) { if (change(b, g, UI_PCHANGE_WORKDIR, NULL, 0)) goto invalid; break; }
        if (!listed || v > files->dir_count || change(b, g, UI_PCHANGE_WORKDIR, files->dirs[v - 1], 0)) goto invalid;
        break;
    case UI_PFIELD_ARGS_RESET: if (change(b, g, UI_PCHANGE_ARGUMENTS, NULL, 0)) goto invalid; break;
    case UI_PFIELD_DESKTOP: {
        if (v >= UI_DESKTOP_CHOICES) goto invalid;
        unsigned w, h; ui_desktop_size(v, &w, &h); o->desktop_width = (uint16_t)w; o->desktop_height = (uint16_t)h;
        break;
    }
    case UI_PFIELD_SCALING: if (v > GAME_SCALING_STRETCH) goto invalid; o->scaling = (uint8_t)v; break;
    case UI_PFIELD_VIEW: if (v > GAME_VIEW_DESKTOP) goto invalid; o->view = (uint8_t)v; break;
    case UI_PFIELD_FPS:   /* GAME_FPS_*: off, the runtime's counter, DXVK's HUD ("Nakładka wydajności") */
        if (v > GAME_FPS_EXTENDED) goto invalid;
        /* show_fps sets the HUD variable itself: the runtime refuses an explicit DXVK_HUD/GALLIUM_HUD next to it. */
        if (v && prospero_env_list_check((const char (*)[GAME_PROFILE_ENV_ENTRY])o->env, o->env_count, 1, NULL)) { notice(b, UI_NOTICE_FPS_HUD); return 1; }
        /* The extended overlay takes one of the five [debug] env lines. */
        if (v == GAME_FPS_EXTENDED && o->env_count >= GAME_PROFILE_ENV) { notice(b, UI_NOTICE_PROFILE_INVALID); return 1; }
        o->show_fps = (uint8_t)v;
        break;
    case UI_PFIELD_CPU: if (v > GAME_CPU_TRANSLATOR) goto invalid; o->cpu = (uint8_t)v; break;
    case UI_PFIELD_THREADS: if (v > 1u) goto invalid; o->thread_scheduling = (uint8_t)v; break;
    case UI_PFIELD_SHARED_INPUT: if (v > 1u) goto invalid; o->shared_input = (uint8_t)v; break;
    case UI_PFIELD_FAST_CLOCK: if (v > 1u) goto invalid; o->fast_clock = (uint8_t)v; break;
    case UI_PFIELD_ENV_CLEAR: if (v >= UI_ENV_MAX || change(b, g, UI_PCHANGE_ENV, NULL, v)) goto invalid; break;
    case UI_PFIELD_MODE:   /* PlayStation (DualShock 4) only for a runtime declaring pad_playstation */
        if (v > GAME_INPUT_PLAYSTATION || (v == GAME_INPUT_PLAYSTATION && !(b->model.runtime_caps_known && (b->model.runtime_caps & UI_RUNTIME_CAP_PAD_PLAYSTATION))))
            goto invalid;
        g->input_mode = (uint8_t)v; break;
    case UI_PFIELD_PRESET:
        if (v < GAME_PRESET_XINPUT || v > GAME_PRESET_ARROWS) goto invalid;
        if (!b->ops.profile_preset) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        if (b->ops.profile_preset(b->ops.context, g, (int)v)) goto invalid;
        break;
    case UI_PFIELD_MOUSE: if (v > GAME_MOUSE_RIGHT_STICK) goto invalid; g->mouse_stick = (uint8_t)v; break;
    case UI_PFIELD_SPEED: if (v < 1u || v > 20000u) goto invalid; g->mouse_speed = (uint16_t)v; break;
    case UI_PFIELD_DEADZONE: if (v > GAME_DEADZONE_MAX) goto invalid; g->deadzone = (uint8_t)v; break;
    case UI_PFIELD_TRIGGER_DEADZONE: if (v > GAME_DEADZONE_MAX) goto invalid; g->trigger_deadzone = (uint8_t)v; break;
    case UI_PFIELD_RUMBLE: if (v > 100u) goto invalid; g->rumble = (uint8_t)v; break;
    /* Runtime .5 (record version 9): not control choices - the default pad mode of the game stays automatic. */
    case UI_PFIELD_TRIGGER_RUMBLE: if (v > GAME_TRIGGER_EFFECT_MAX) goto invalid; g->trigger_rumble = (uint8_t)v; break;
    case UI_PFIELD_TRIGGER_RESISTANCE: if (v > GAME_TRIGGER_EFFECT_MAX) goto invalid; g->trigger_resistance = (uint8_t)v; break;
    case UI_PFIELD_LIGHT_BAR: if (v >= GAME_LIGHT_COUNT) goto invalid; g->light_bar = (uint8_t)v; break;
    case UI_PFIELD_SWITCH: if (v > 1u) goto invalid; g->input_switch = (uint8_t)v; break;
    case UI_PFIELD_SWITCH_PRESET: if (v > GAME_SWITCH_PRESET_WASD) goto invalid; g->switch_preset = (uint8_t)v; break;
    /* Runtime .19 (record version 12): game settings, not control choices (the default pad mode stays automatic). */
    case UI_PFIELD_PAD_SWITCH:
        if (v > 1 || (v && !(b->model.runtime_pad_switch && (b->model.runtime_caps & UI_RUNTIME_CAP_OVERLAY)))) goto invalid;
        g->pad_switch = (uint8_t)v;
        break;
    case UI_PFIELD_PLAYERS: if (v < 1u || v > GAME_PLAYERS_MAX) goto invalid; g->players = (uint8_t)(v > 1u ? v : 0u); break;
    case UI_PFIELD_AUDIO: if (v > GAME_AUDIO_71) goto invalid; g->audio = (uint8_t)v; break;
    case UI_PFIELD_REFRESH: if (v > GAME_REFRESH_OFF) goto invalid; g->refresh = (uint8_t)v; break;   /* 1.4.4: + Wyłączone (DEFAULT follows Ustawienia) */
    case UI_PFIELD_OVERLAY: if (v > GAME_OVERLAY_OFF) goto invalid; g->overlay = (uint8_t)v; break;
    case UI_PFIELD_GUARD: if (v > GAME_GUARD_OFF) goto invalid; g->guard = (uint8_t)v; break;
    case UI_PFIELD_NO_FRAME: if (v > GAME_NO_FRAME_OFF) goto invalid; g->no_frame = (uint8_t)v; break;
    case UI_PFIELD_CHILDREN: if (v > GAME_CHILDREN_ON) goto invalid; g->children = (uint8_t)v; break;   /* runtime .23 */
    case UI_PFIELD_DXVK: if (v != GAME_DXVK_DEFAULT && v != GAME_DXVK_3) goto invalid; g->dxvk = (uint8_t)v; break;   /* runtime .23 (C37) */
    case UI_PFIELD_D3DX: if (v > GAME_D3DX_OFF) goto invalid; g->d3dx = (uint8_t)v; break;   /* 1.2.8 (docs/D3DX_NATIVE.md) */
    case UI_PFIELD_FPS_LIMIT: if (v >= GAME_FPS_LIMIT_COUNT) goto invalid; g->fps_limit = (uint8_t)v; break;   /* runtime .37 */
    case UI_PFIELD_SUD: if (v > GAME_SUD_ON) goto invalid; g->sud = (uint8_t)v; break;   /* 1.4.5 (docs/DENUVO.md) */
    case UI_PFIELD_CPU_CORES: if (v >= GAME_CPU_CORES_COUNT) goto invalid; g->cpu_cores = (uint8_t)v; break;   /* 1.4.5 */
    case UI_PFIELD_WINDOWS_LANGUAGE: if (v >= GAME_WINDOWS_LANGUAGES) goto invalid; g->windows_language = (uint8_t)v; break;
    case UI_PFIELD_LANGUAGE: {   /* Automatycznie, or one of the game's languages (the picker's rows) */
        int listed_language = v == 0 || v == g->language;
        for (unsigned i = 0; i < e->language_count && i < UI_LANGUAGE_CHOICES; ++i) listed_language |= e->language_choices[i] == v;
        if (v >= UI_LANGUAGE_CHOICES || !listed_language) goto invalid;
        g->language = (uint8_t)v;
        break;
    }
    default: {
        if (field < UI_PFIELD_BIND || field >= UI_PFIELD_BIND + UI_BIND_COUNT || !binding_valid(b, v)) goto invalid;
        unsigned slot = field - UI_PFIELD_BIND;
        if (slot < UI_BIND_BUTTONS) g->buttons[slot] = (uint16_t)v; else g->stick_keys[slot - UI_BIND_BUTTONS] = (uint16_t)v;
        g->preset = GAME_PRESET_CUSTOM;
        break;
    }
    }
    if (controls) g->overrides |= GAME_OVERRIDE_INPUT; /* a later detection keeps the player's controls */
    e->dirty = 1;
    edit_to_model(b);
    return 0;
invalid:
    errno = EINVAL;
    return -1;
}

/* A SteamGridDB key typed in Ustawienia: [A-Za-z0-9], UI_SGDB_KEY_MIN..UI_SGDB_KEY_MAX (sgdb_key_valid). */
int ui_sgdb_key_valid(const char *key)
{
    size_t n = key ? strnlen(key, UI_SGDB_KEY_MAX + 1u) : 0;
    if (n < UI_SGDB_KEY_MIN || n > UI_SGDB_KEY_MAX) return 0;
    for (size_t i = 0; i < n; ++i) {
        char c = key[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) return 0;
    }
    return 1;
}
static void pick_textures_free(UiBridge *b);
static int sgdb_key_text(UiBridge *b, const char *text)
{
    if (!b->ops.sgdb_key_save || !b->thread_started) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
    if (!ui_sgdb_key_valid(text)) { notice(b, UI_NOTICE_SGDB_FAILED); return 1; }
    pthread_mutex_lock(&b->lock);
    ui_secure_wipe(b->sgdb_out, sizeof(b->sgdb_out)); memcpy(b->sgdb_out, text, strlen(text));
    b->jobs |= JOB_SGDB_SAVE; pthread_cond_signal(&b->condition);
    pthread_mutex_unlock(&b->lock);
    b->sgdb_busy = 1; b->model.sgdb_key = UI_SGDB_KEY_BUSY;
    return 0;
}
static void config_close(UiBridge *b)
{
    UiModel *m = &b->model;
    m->config = NULL; m->config_files = m->config_lines = 0;
    b->config_closing = m->config_busy;
    if (!m->config_busy && b->config) {
        ui_secure_wipe(b->config, sizeof(*b->config)); memory_free(b->config); b->config = NULL;
    }
}
static void config_poll(UiBridge *b)
{
    UiModel *m = &b->model;
    if (!m->config_busy) return;
    pthread_mutex_lock(&b->lock);
    if (b->config_done) {
        m->config_busy = b->config_done = 0; m->config_status = b->config_rc; ++m->config_epoch;
        if (!b->config_closing) {
            m->config = b->config;
            m->config_files = b->config->count;
            m->config_lines = b->config->opened ? b->config->doc.count : 0;
        }
    }
    pthread_mutex_unlock(&b->lock);
    if (!m->config_busy && b->config_closing) config_close(b);
}
static int config_begin(UiBridge *b, uint32_t appid, unsigned cmd, unsigned row, const char *text)
{
    UiModel *m = &b->model;
    if (cmd == CONFIG_CLOSE) { config_close(b); return 0; }
    if (m->config_busy) { notice(b, UI_NOTICE_BUSY); return 1; }
    if (!b->ops.config_run || !b->thread_started || !game_id_valid(appid) || appid != m->profile.appid ||
        !cmd || cmd > CONFIG_ORIGINAL || ((cmd == CONFIG_EDIT || cmd == CONFIG_ADD) != (text != NULL)) ||
        (text && strlen(text) >= GAME_CONFIG_TEXT)) { m->config_status = CONFIG_IO; return 1; }
    if (cmd == CONFIG_SCAN) config_close(b);
    if (cmd == CONFIG_OPEN && b->config) { b->config->opened = 0; m->config_lines = 0; }
    if (!b->recovered || launch_running(m) || m->steam_panel.busy || b->winreset_busy ||
        (m->cloud.appid == appid && (m->cloud.state == UI_CLOUD_RUNNING || m->cloud.state == UI_CLOUD_DECISION))) {
        m->config_status = CONFIG_BUSY; return 1;
    }
    if (cmd == CONFIG_SCAN) b->config = memory_calloc(1, sizeof(*b->config));
    if (!b->config || (cmd != CONFIG_SCAN && b->config->appid != appid)) { m->config_status = CONFIG_IO; return 1; }
    m->config = NULL; m->config_busy = 1; m->config_status = CONFIG_OK;
    pthread_mutex_lock(&b->lock);
    b->config_job = (GameConfigJob){.appid = appid, .command = cmd, .row = row};
    if (text) memcpy(b->config_job.text, text, strlen(text));
    b->jobs |= JOB_CONFIG; pthread_cond_signal(&b->condition);
    pthread_mutex_unlock(&b->lock);
    return 0;
}
int ui_bridge_profile_text(UiBridge *b, uint32_t appid, unsigned field, const char *text, uint64_t now)
{
    if (!b || !text) { errno = EINVAL; return -1; }
    b->now = now; b->sync_forced = 1;
    if (field >= UI_PTEXT_CONFIG_EDIT && field < UI_PTEXT_CONFIG_ADD + GAME_CONFIG_LINES) {
        int add = field >= UI_PTEXT_CONFIG_ADD;
        return config_begin(b, appid, add ? CONFIG_ADD : CONFIG_EDIT, field - (add ? UI_PTEXT_CONFIG_ADD : UI_PTEXT_CONFIG_EDIT), text);
    }
    if (field == UI_PTEXT_SGDB_KEY) return sgdb_key_text(b, text);
    if (field == UI_PTEXT_UPDATE_INSTALL) {   /* 2026-12-13: the confirmed install, "<version> <sha256>" of the question */
        char version[16], sha[65]; const char *space = strchr(text, ' ');
        if (!space || (size_t)(space - text) >= sizeof(version) || strlen(space + 1) != 64) { errno = EINVAL; return -1; }
        memcpy(version, text, (size_t)(space - text)); version[space - text] = 0; memcpy(sha, space + 1, 65);
        if (!b->ops.system_install) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        if (launch_running(&b->model)) { notice(b, UI_NOTICE_BUSY); return 1; }
        errno = 0;
        if (b->ops.system_install(b->ops.context, version, sha)) {
            if (errno == ESTALE) { ++b->model.system_stale; notice(b, UI_NOTICE_UPDATE_CHANGED); return 1; }
            notice(b, errno == EBUSY ? UI_NOTICE_BUSY : errno == ENOENT || errno == EINVAL ? UI_NOTICE_UNAVAILABLE : UI_NOTICE_FAILED); return 1;
        }
        b->ops.system_status(b->ops.context, &b->model.system);
        b->system_up_seen = b->model.system.up_state;
        return 0;
    }
    if (field == UI_PTEXT_SGDB_QUERY) {   /* "Szukaj inną nazwą…": the open picker of a game outside Steam lists again */
        size_t k = 0, n = strlen(text); while (text[k] == ' ') ++k; while (n > k && text[n - 1] == ' ') --n;
        if (!appid || GAME_ID_IS_STEAM(appid) || appid != b->pick_appid || !b->ops.cover_pick_query || n == k) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        if (n - k >= sizeof(b->pick_query)) { errno = EINVAL; return -1; }
        memset(b->pick_query, 0, sizeof(b->pick_query)); memcpy(b->pick_query, text + k, n - k);
        b->pick_query_appid = appid; b->pick_query_pending = 1; pick_textures_free(b);
        return 0;
    }
    if (field == UI_PTEXT_LOCAL_NAME || field == UI_PTEXT_LOCAL_QUERY) {   /* local game: the "Dane gier" worker (game_meta.c) */
        int (*op)(void *, uint32_t, const char *) = field == UI_PTEXT_LOCAL_NAME ? b->ops.meta_rename : b->ops.meta_search;
        if (GAME_ID_PROVIDER(appid) != PROVIDER_LOCAL || !op) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        if (op(b->ops.context, appid, text)) { notice(b, errno == EBUSY ? UI_NOTICE_BUSY : UI_NOTICE_FAILED); return 1; }
        if (field == UI_PTEXT_LOCAL_QUERY) { b->model.meta.appid = appid; b->model.meta.state = UI_META_SEARCHING; }
        return 0;
    }
    if (field == UI_PTEXT_EPIC_CODE) {   /* the typed code goes to the account worker at once; nothing keeps it here */
        if (!b->ops.epic_command || b->ops.epic_command(b->ops.context, UI_EPIC_CMD_CODE, text)) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        return 0;
    }
    if (field == UI_PTEXT_GOG_CODE) {    /* the same for GOG's redirect address / code */
        if (!b->ops.gog_command || b->ops.gog_command(b->ops.context, UI_GOG_CMD_CODE, text)) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        return 0;
    }
    if (field == UI_PTEXT_PRESET_NAME || (field >= UI_PTEXT_PRESET_RENAME && field < UI_PTEXT_PRESET_RENAME + UI_PRESET_MAX)) {
        /* L3: "Zapisz jako mój preset…" / "Zmień nazwę…" (the name is checked again on the worker) */
        const UiPresets *p = &b->model.presets;
        uint32_t id = 0;
        if (b->model.preset_feature != UI_FEATURE_READY || !appid) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        if (field != UI_PTEXT_PRESET_NAME) {
            unsigned row = field - UI_PTEXT_PRESET_RENAME;
            if (p->appid != appid || p->state != UI_PRESETS_READY || row >= p->count) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
            id = p->entries[row].id;
        }
        return preset_begin(b, appid, field == UI_PTEXT_PRESET_NAME ? UI_PRESET_CMD_SAVE : UI_PRESET_CMD_RENAME, id, 0, text, NULL);
    }
    UiProfileEdit *e = &b->model.profile;
    if (e->state != UI_PROFILE_READY || appid != e->appid) return 1;
    GameProfile *g = b->edit;
    int rc;
    if (field == UI_PTEXT_ARGUMENTS) {
        rc = prospero_arguments_check(text) || strlen(text) >= GAME_PROFILE_ARGUMENTS ? -1 : change(b, g, UI_PCHANGE_ARGUMENTS, text, 0);
    } else if (field >= UI_PTEXT_ENV && field < UI_PTEXT_ENV + UI_ENV_MAX) {
        /* the runtime's rules here too (the op may be missing); empty text removes the variable */
        rc = text[0] && (prospero_env_pad_switch(text) || prospero_env_check(text, g->runtime.show_fps) || strlen(text) >= GAME_PROFILE_ENV_ENTRY) ? -1 :
             change(b, g, UI_PCHANGE_ENV, text[0] ? text : NULL, field - UI_PTEXT_ENV);
    } else if (field == UI_PTEXT_WINE_CHANNELS) {   /* [a-z0-9_+-,]{1,95}; empty text removes the list */
        rc = text[0] && !prospero_winedebug_check(text) ? -1 : 0;
        if (!rc) { memset(g->wine_channels, 0, sizeof(g->wine_channels)); memcpy(g->wine_channels, text, strlen(text)); }
    } else { errno = EINVAL; return -1; }
    if (rc) { notice(b, UI_NOTICE_PROFILE_INVALID); return 1; }
    e->dirty = 1;
    edit_to_model(b);
    return 0;
}

/* ---------- Steam Cloud ---------- */
static void cloud_poll(UiBridge *b)
{
    UiModel *m = &b->model;
    memset(&m->cloud, 0, sizeof(m->cloud));
    if (b->ops.cloud) b->ops.cloud(b->ops.context, &m->cloud);
    m->cloud.message[sizeof(m->cloud.message) - 1] = 0;
    if (!b->cloud_manual) return;
    if (m->cloud.state == UI_CLOUD_IDLE) b->cloud_manual = 0;
    else if (!b->cloud_notice_pending && m->cloud.appid == b->cloud_manual &&
             (m->cloud.state == UI_CLOUD_DONE || m->cloud.state == UI_CLOUD_FAILED)) {
        int code = m->cloud.state == UI_CLOUD_DONE ? UI_NOTICE_CLOUD_DONE : UI_NOTICE_CLOUD_FAILED;
        m->notice = ui_cloud_notice(b->cloud_manual, code); m->notice_at = b->now;
        b->cloud_manual = 0; b->cloud_notice_pending = 1;
    }
}
/* The UI owns slot reuse. While a manual operation is outstanding, keep the slot if it was still
 * running at the read: the worker could complete it before cloud_sync acquires the manager lock. */
static int cloud_start(UiBridge *b, uint32_t appid, int phase)
{
    if (b->model.config_busy && b->config_job.appid == appid) return 1;
    if (b->cloud_manual) {
        cloud_poll(b);
        if (b->cloud_manual) return 1;
    }
    int rc = b->ops.cloud_sync(b->ops.context, appid, phase);
    if (rc == 0) b->model.cloud = (UiCloud){.appid = appid, .state = UI_CLOUD_RUNNING, .phase = (uint8_t)phase};
    return rc;
}
void ui_bridge_frame_presented(UiBridge *b)
{
    if (!b || !b->cloud_notice_pending) return;
    b->cloud_notice_pending = 0;
    if (b->cloud_manual) b->sync_forced = 1;   /* another result may be waiting in the service slot */
}
static int cloud_notice(int error)
{
    return error == ENOENT ? UI_NOTICE_NOT_INSTALLED : error == ENOTCONN ? UI_NOTICE_OFFLINE :
           error == ENOSYS ? UI_NOTICE_UNAVAILABLE : UI_NOTICE_CLOUD_FAILED;
}

/* ---------- launch flow ---------- */
static void launch_fail(UiBridge *b, int error);
static void launch_dispatch(UiBridge *b, unsigned kind)
{
    UiLaunch *l = &b->model.launch;
    b->launch_waiting = 0;
    /* A start queued behind the editor's save (or the Cloud step) is dropped when a system job or a pending restart now blocks
     * games (2026-12-13): the launch fails as busy instead of running beside it. */
    if (ui_system_blocks_launch(&b->model.system)) { launch_fail(b, UI_LAUNCH_E_BUSY); notice(b, system_gate_notice(&b->model.system)); return; }
    if (kind == JOB_LAUNCH && b->ops.lan_web_stop_for_launch) {
        int stopping = b->ops.lan_web_stop_for_launch(b->ops.context);
        if (b->launch_at && b->now >= b->launch_at) { launch_fail(b, UI_LAUNCH_E_BUSY); return; }
        if (stopping) {
            if (!b->launch_at) b->launch_at = b->now + UI_LAN_WEB_STOP_WAIT_MS;
            b->launch_waiting = kind; return;
        }
    }
    pthread_mutex_lock(&b->lock);
    b->job_session = l->session; b->job_appid = l->appid; b->job_kind = kind; b->job_done = 0;
    b->jobs |= kind; pthread_cond_signal(&b->condition);
    pthread_mutex_unlock(&b->lock);
}
/* The launch reads the stored profile: this game's editor save goes first. Unsent edits
 * are saved now; while the save is queued or running the job waits (launch_poll queues
 * it once edit_poll saw the save land, also when it failed). */
static void launch_job(UiBridge *b, unsigned kind)
{
    UiLaunch *l = &b->model.launch;
    UiProfileEdit *e = &b->model.profile;
    if (e->appid == l->appid && e->state == UI_PROFILE_READY && e->dirty) edit_save(b);
    if (e->appid == l->appid && e->state == UI_PROFILE_SAVING) { b->launch_waiting = kind; return; }
    launch_dispatch(b, kind);
}
static void abandon(UiBridge *b,uint32_t app)
{
    if(!b->ops.launch_abandon||!app||!GAME_ID_IS_STEAM(app))return;
    pthread_mutex_lock(&b->lock);b->abandon_app=app;b->jobs|=JOB_ABANDON;
    pthread_cond_signal(&b->condition);pthread_mutex_unlock(&b->lock);
}
static void launch_fail(UiBridge *b, int error)
{
    UiLaunch *l = &b->model.launch;
    for (unsigned i = 0; i < UI_LAUNCH_STEPS; ++i) if (l->steps[i] == UI_STEP_ACTIVE) l->steps[i] = UI_STEP_FAILED;
    l->state = UI_LAUNCH_FAILED; l->error = (uint8_t)(error > 0 && error < UI_LAUNCH_E_COUNT ? error : UI_LAUNCH_E_FAILED);
    if(error!=UI_LAUNCH_E_CLOUD)abandon(b,l->appid);
    l->cloud_failed = error == UI_LAUNCH_E_CLOUD; l->wait_seconds = 0;
    b->model.last_launch_appid = l->appid;
    l->online_stage=0;
    b->model.last_launch_codes = (IssueReportCodes){.stage=l->stage,.error=l->error};
    memset(l->reason, 0, sizeof(l->reason)); i18n_code_clear(&l->reason_code);
    pthread_mutex_lock(&b->lock); b->job_session = 0; pthread_mutex_unlock(&b->lock); /* drop late results */
}
/* A preparation/start job failed: its stage and detail line come from the launch ops. */
static void launch_fail_job(UiBridge *b, int error)
{
    UiLaunch *l = &b->model.launch;
    launch_fail(b, error);
    if (!b->ops.launch_progress) return;
    UiLaunchProgress p;
    memset(&p, 0, sizeof(p));
    b->ops.launch_progress(b->ops.context, &p);
    if (p.stage < UI_LAUNCH_STAGE_COUNT) l->stage = p.stage;
    b->model.last_launch_codes.stage = l->stage;
    b->model.last_launch_codes.online_stage=l->online_stage=(uint8_t)so_stage_code(p.online_stage);
    l->stage_done = l->stage_total = 0;
    p.reason[sizeof(p.reason) - 1] = 0;
    memcpy(l->reason, p.reason, sizeof(l->reason));
    l->reason_code = p.reason_code;
    if(i18n_code_key(&p.reason_code)==I18N_ONLINE_FALLBACK||
       i18n_code_key(&p.reason_code)==I18N_ONLINE_VERIFY_ERROR)b->valve_pending=UI_SYS_CMD_VALVE_FALLBACK;
    else if(b->valve_started&&!*b->model.system.valve.installed)b->valve_pending=UI_SYS_CMD_VALVE_LOCAL;
}
static void launch_runtime(UiBridge *b)
{
    UiLaunch *l = &b->model.launch;
    l->state = UI_LAUNCH_STARTING; l->steps[UI_LAUNCH_STEP_START] = UI_STEP_ACTIVE; l->error = 0; l->cloud_failed = 0;
    b->launch_at = 0;
    launch_job(b, JOB_LAUNCH);
}
static void launch_cloud(UiBridge *b)
{
    UiLaunch *l = &b->model.launch;
    /* off in the game profile; local games have no Cloud (docs/LOCAL_GAMES.md) */
    if (l->cloud_off || GAME_ID_PROVIDER(l->appid) == PROVIDER_LOCAL) { l->steps[UI_LAUNCH_STEP_CLOUD] = UI_STEP_SKIPPED; launch_runtime(b); }
    else if (b->ops.cloud_sync && b->model.cloud_feature == UI_FEATURE_READY) {
        l->state = UI_LAUNCH_CLOUD; l->steps[UI_LAUNCH_STEP_CLOUD] = UI_STEP_ACTIVE; b->cloud_started = 0; b->launch_at = b->now;
    } else { l->steps[UI_LAUNCH_STEP_CLOUD] = UI_STEP_SKIPPED; launch_runtime(b); }
}
/* Cloud upload after a session: PENDING -> ACTIVE (sync started) -> DONE /
 * FAILED / SKIPPED. Retried while the account signs in, given up after
 * UI_AFTER_CLOUD_GIVE_UP_MS from since. */
static void after_cloud_step(UiBridge *b, const NetworkStatus *n, uint32_t appid, uint8_t *step, uint64_t since, uint64_t *next)
{
    UiModel *m = &b->model;
    if (*step == UI_STEP_PENDING) {
        if (b->prefs.state == UI_PREFS_LOADING) return;   /* 1.4.3: Ustawienia's "Zapisy w chmurze" not known yet: wait */
        /* 1.4.3 review: the game's mode as stored now (the editor may have changed it since the session's report) */
        int mode = cloud_mode_fresh(b, appid);
        if (mode == -2) { if (b->now - since >= UI_AFTER_CLOUD_GIVE_UP_MS) *step = UI_STEP_FAILED; return; }
        if (mode < 0 || ui_cloud_effective_off((unsigned)mode, b->prefs.cloud_off)) {
            *step = UI_STEP_SKIPPED; if (m->launch.appid == appid) m->launch.cloud_off = 1;
            return;
        }
        if (m->cloud_feature != UI_FEATURE_READY) *step = UI_STEP_SKIPPED; /* no download manager */
        else if (b->now - since >= UI_AFTER_CLOUD_GIVE_UP_MS) *step = UI_STEP_FAILED;
        else if (provider_online(b, n, appid) && b->now >= *next) {   /* Steam 3 (never 7: an upload needs the network), Epic signed in */
            int started = cloud_start(b, appid, UI_CLOUD_PHASE_AFTER);
            if (started == 0) *step = UI_STEP_ACTIVE;
            else if (started < 0 && errno == ENOENT) *step = UI_STEP_SKIPPED;
            else if (started < 0 && errno != ENOTCONN) *step = UI_STEP_FAILED;
            else *next = b->now + UI_AFTER_CLOUD_RETRY_MS;
        }
    } else if (*step == UI_STEP_ACTIVE && m->cloud.appid == appid) {
        if (m->cloud.state == UI_CLOUD_DONE) *step = UI_STEP_DONE;
        else if (m->cloud.state == UI_CLOUD_FAILED) *step = UI_STEP_FAILED;
        else if (m->cloud.state == UI_CLOUD_IDLE) *step = UI_STEP_SKIPPED;
    }
}
/* The result screen closes (Zamknij, Back, another Play) before its upload
 * could start: the upload goes on without the screen. */
static void after_keep(UiBridge *b)
{
    UiLaunch *l = &b->model.launch;
    if (l->state != UI_LAUNCH_RESULT || l->after_cloud != UI_STEP_PENDING || !l->appid) return;
    b->after_appid = l->appid; b->after_step = UI_STEP_PENDING; b->after_since = b->launch_at; b->after_next = b->after_at;
}
static void after_poll(UiBridge *b, const NetworkStatus *n)
{
    if (!b->after_appid || !b->ops.cloud_sync) { b->after_appid = 0; return; }
    after_cloud_step(b, n, b->after_appid, &b->after_step, b->after_since, &b->after_next);
    if (b->after_step != UI_STEP_PENDING && b->after_step != UI_STEP_ACTIVE) b->after_appid = 0;
}
/* Uploads still pending from earlier sessions (download_cloud_pending, durable): each one is synced once per
 * run of the app, one at a time, while nothing else uses Steam Cloud and no launch flow or result upload of
 * this run is going on. A failure keeps it pending for the next start (or the sync before its next launch). */
static int pending_tried(const UiBridge *b, uint32_t appid)
{
    for (unsigned i = 0; i < b->pending_tried_count; ++i) if (b->pending_tried[i] == appid) return 1;
    return 0;
}
static void pending_mark(UiBridge *b, uint32_t appid)
{
    if (appid && !pending_tried(b, appid) && b->pending_tried_count < UI_PENDING_CLOUD_MAX) b->pending_tried[b->pending_tried_count++] = appid;
}
/* 1.4.3 review: pending uploads whose game is off for now (its mode read afresh): not asked again until a profile write or a change
 * of Ustawienia's "Zapisy w chmurze" (pending_skip_key). */
static int pending_skipped(const UiBridge *b, uint32_t appid)
{
    for (unsigned i = 0; i < b->pending_skip_count; ++i) if (b->pending_skip[i] == appid) return 1;
    return 0;
}
static void pending_poll(UiBridge *b, const NetworkStatus *n)
{
    UiModel *m = &b->model;
    const UiLaunch *l = &m->launch;
    b->pending_count = b->ops.cloud_pending ? b->ops.cloud_pending(b->ops.context, b->pending, UI_PENDING_CLOUD_MAX) : 0;
    if (b->pending_count > UI_PENDING_CLOUD_MAX) b->pending_count = UI_PENDING_CLOUD_MAX;
    /* The session result of this run is uploaded by its own step (and retried at the next start). */
    if (l->state == UI_LAUNCH_RESULT) pending_mark(b, l->appid);
    if (b->after_appid) pending_mark(b, b->after_appid);
    if (!b->pending_count || !b->ops.cloud_sync || m->cloud_feature != UI_FEATURE_READY || !b->recovered || b->now < b->pending_next ||
        b->after_appid || b->prefs.state == UI_PREFS_LOADING) return;   /* 1.4.3: each one checks "Zapisy w chmurze" (below) */
    if (l->state != UI_LAUNCH_IDLE && !(l->state == UI_LAUNCH_RESULT && !ui_launch_upload_pending(l)))
        return;
    if (m->cloud.state == UI_CLOUD_RUNNING || m->cloud.state == UI_CLOUD_DECISION) return;
    pthread_mutex_lock(&b->lock); uint64_t key = (uint64_t)b->profile_writes << 2 | (uint64_t)b->prefs.cloud_off << 1 | b->prefs.cloud_unknown;
    pthread_mutex_unlock(&b->lock);
    if (key != b->pending_skip_key) { b->pending_skip_count = 0; b->pending_skip_key = key; }
    for (unsigned i = 0; i < b->pending_count; ++i) {
        uint32_t appid = b->pending[i];
        if (!appid || pending_tried(b, appid) || pending_skipped(b, appid) || !provider_online(b, n, appid)) continue;   /* its provider online */
        /* 1.4.3 review: cloud sync on for it as stored now (its profile over Ustawienia), never from a summary that may be stale */
        int mode = cloud_mode_fresh(b, appid);
        if (mode == -2) return;   /* asked: a later frame */
        if (mode < 0 || ui_cloud_effective_off((unsigned)mode, b->prefs.cloud_off)) {
            if (b->pending_skip_count < UI_PENDING_CLOUD_MAX) b->pending_skip[b->pending_skip_count++] = appid;
            continue;
        }
        b->pending_next = b->now + UI_PENDING_CLOUD_DELAY_MS;
        int rc = cloud_start(b, appid, UI_CLOUD_PHASE_AFTER);
        if (rc == 0) pending_mark(b, appid);
        else if (rc < 0 && errno != ENOTCONN) pending_mark(b, appid);   /* not installed etc.: not again in this run */
        return;
    }
}
static int launch_begin(UiBridge *b, uint32_t appid, const char *name, int automatic)
{
    UiLaunch *l = &b->model.launch;
    if (!b->ops.launch_preflight || !b->ops.launch_start || !b->thread_started) { errno = ENOSYS; return -1; }
    if (l->state >= UI_LAUNCH_PREFLIGHT && l->state <= UI_LAUNCH_WAITING) { errno = EBUSY; return -1; }
    /* 2026-12-13: no game while a runtime / update job runs (EBUSY) or before the restart they need (EAGAIN). */
    if (ui_system_blocks_launch(&b->model.system)) { errno = b->model.system.busy && !b->model.system.restart_pending ? EBUSY : EAGAIN; return -1; }
    if(b->model.steam_panel.busy||b->model.config_busy){errno=EBUSY;return -1;}
    if(l->state==UI_LAUNCH_FAILED)abandon(b,l->appid);
    after_keep(b);
    memset(l, 0, sizeof(*l)); b->launch_cloud_wait = 0;
    l->state = UI_LAUNCH_PREFLIGHT; l->appid = appid;
    if (!++b->launch_counter) ++b->launch_counter;
    l->session = b->launch_counter;
    if (automatic && b->report.continuation && b->report.appid == appid) {
        pthread_mutex_lock(&b->lock); b->continuation_session = l->session; pthread_mutex_unlock(&b->lock);
    }
    l->steps[UI_LAUNCH_STEP_CHECK] = UI_STEP_ACTIVE;
    copy_name(l->name, name);
    launch_job(b, JOB_PREFLIGHT);
    return 0;
}
static int launch_request(UiBridge *b, uint32_t appid, const char *name)
{
    UiModel *m = &b->model;
    if (m->launch_feature != UI_FEATURE_READY) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
    int provider = sign_in_needed(m, appid);
    if (provider >= 0) { notice(b, sign_in_notice(provider)); return 1; }
    /* PEERS O7 review: the Epic session may end between two model syncs. */
    if (GAME_ID_PROVIDER(appid) == PROVIDER_EPIC && b->ops.epic_status && b->ops.epic_command) {
        UiEpic e; memset(&e, 0, sizeof(e)); b->ops.epic_status(b->ops.context, &e); e.feature = UI_FEATURE_READY;
        if (!ui_epic_known(&e)) {
            m->epic = e; m->accounts_known &= ~(1u << PROVIDER_EPIC);
            notice(b, sign_in_notice(PROVIDER_EPIC)); return 1;
        }
    }
    if (launch_begin(b, appid, name, 0)) {
        notice(b, errno == EBUSY ? UI_NOTICE_BUSY : errno == EAGAIN ? UI_NOTICE_RESTART_REQUIRED : UI_NOTICE_UNAVAILABLE);
        return 1;
    }
    return 0;
}
static void launch_poll(UiBridge *b, const NetworkStatus *n)
{
    UiModel *m = &b->model;
    UiLaunch *l = &m->launch;
    int done = 0, rc = -1, error = 0, recovered = 0;
    unsigned kind = 0;
    UiLaunchReport report;
    if (b->thread_started) {
        pthread_mutex_lock(&b->lock);
        if (b->job_done && b->job_session == l->session) { done = 1; rc = b->job_rc; error = b->job_error; kind = b->job_kind; b->job_done = 0; }
        if (b->recover_done) { b->recover_done = 0; recovered = b->recover_rc == 0; report = b->report; b->recovered = 1; }
        pthread_mutex_unlock(&b->lock);
    }
    /* A held job is retried on the UI thread, including the LAN stop acknowledgement before dispatch. */
    if (b->launch_waiting) {
        if (l->state != UI_LAUNCH_PREFLIGHT && l->state != UI_LAUNCH_STARTING) b->launch_waiting = 0;
        else if (m->profile.appid != l->appid || m->profile.state != UI_PROFILE_SAVING) launch_dispatch(b, b->launch_waiting);
    }
    /* Preparation progress (stage + bytes of the prefix copy). */
    if (b->ops.launch_progress && (l->state == UI_LAUNCH_PREFLIGHT || l->state == UI_LAUNCH_STARTING) && !done) {
        UiLaunchProgress p;
        memset(&p, 0, sizeof(p));
        b->ops.launch_progress(b->ops.context, &p);
        l->stage = p.stage < UI_LAUNCH_STAGE_COUNT ? p.stage : 0;
        l->stage_total = p.total; l->stage_done = p.done <= p.total ? p.done : p.total;
    }
    if (recovered && report.appid) b->returned = 1;
    if (recovered && report.appid && !report.continuation && l->state == UI_LAUNCH_IDLE) {
        /* Back from a game: show how it ended, then upload its saves. */
        memset(l, 0, sizeof(*l));
        l->state = UI_LAUNCH_RESULT; l->appid = report.appid;
        l->outcome = (uint8_t)(report.outcome < UI_OUTCOME_COUNT ? report.outcome : UI_OUTCOME_UNKNOWN);
        m->last_launch_appid = l->appid;
        m->last_launch_codes = (IssueReportCodes){.outcome=l->outcome};
        m->report_console_model = report.console_model;
        l->memory_fix = report.memory_offer && b->ops.memory_fix ? UI_MEMFIX_ASK : UI_MEMFIX_NONE;   /* 1.4.5 */
        int short_session = report.started_at && report.ended_at >= report.started_at &&
                            report.ended_at - report.started_at < SESSION_MEMFIX_WINDOW_S;
        l->online_failure=report.online_failure;l->playing_blocked=report.playing_blocked;
        if(l->online_failure<=1&&report.online_start_stage>=SO_STAGE_TITLE&&report.online_start_stage<=SO_STAGE_SUD)
            m->last_launch_codes.online_stage=l->online_stage=report.online_start_stage;
        else if(l->online_failure&&l->online_failure<=14)
            m->last_launch_codes.online_stage=l->online_stage=(uint8_t)(SO_STAGE_HOST+l->online_failure-1);
        int early_handoff = l->outcome == UI_OUTCOME_CLEAN && report.launcher_exit && (!report.content || short_session);
        int saved_without_outcome = (l->outcome == UI_OUTCOME_NO_LOG || l->outcome == UI_OUTCOME_UNKNOWN) &&
                                    (report.session_changes & SESSION_CHANGE_EXECUTABLE);
        if (l->outcome == UI_OUTCOME_CRASH || l->outcome == UI_OUTCOME_NO_FRAME || l->outcome == UI_OUTCOME_START_FAILED ||
            l->outcome == UI_OUTCOME_CLOSE_TIMEOUT || early_handoff || saved_without_outcome)
            l->relaunch_changes = report.session_changes;
        l->started_at = report.started_at; l->ended_at = report.ended_at;
        for (unsigned i = 0; i < UI_LAUNCH_STEPS; ++i) l->steps[i] = UI_STEP_DONE;
        if (!++b->launch_counter) ++b->launch_counter;
        l->session = b->launch_counter;
        /* preferences still loading (the start-up result): the upload step waits for them (after_cloud_step decides) */
        b->result_cloud_mode = (uint8_t)report_cloud_mode(&report);
        l->cloud_off = (uint8_t)(b->prefs.state == UI_PREFS_LOADING ? b->result_cloud_mode == GAME_CLOUD_OFF : cloud_skip(b, b->result_cloud_mode));
        l->after_cloud = b->ops.cloud_sync && !l->cloud_off ? UI_STEP_PENDING : UI_STEP_SKIPPED;
        b->launch_at = b->now; b->after_at = 0; b->name_at = 0;
    }
    /* Launch asked by the app's arguments (Home tile): once, after the start-up
     * result was picked up and its Cloud upload is no longer pending. */
    if (b->ops.launch_auto && b->recovered && !ui_system_blocks_launch(&m->system) &&
        (l->state == UI_LAUNCH_IDLE || (l->state == UI_LAUNCH_RESULT && !ui_launch_upload_pending(l)))) {
        uint32_t appid = b->ops.launch_auto(b->ops.context, n, b->now);
        if (appid) {
            UiGame g;
            int known = !game_lookup(b, appid, &g), provider = sign_in_needed(m, appid);
            if (m->launch_feature != UI_FEATURE_READY) notice(b, UI_NOTICE_UNAVAILABLE);
            else if (provider >= 0) notice(b, sign_in_notice(provider));   /* a tile of a signed-out platform's game */
            else {
                if (l->state == UI_LAUNCH_RESULT) l->state = UI_LAUNCH_IDLE;
                if (launch_begin(b, appid, known ? g.name : "", 1)) notice(b, UI_NOTICE_UNAVAILABLE);
            }
        }
    }
    after_poll(b, n);
    pending_poll(b, n);
    switch (l->state) {
    case UI_LAUNCH_PREFLIGHT:
        if (done && kind == JOB_PREFLIGHT) {
            if (rc && (error == UI_LAUNCH_E_EXECUTABLE || error == UI_LAUNCH_E_PREFIX || error == UI_LAUNCH_E_PROFILE)) b->profile_key = 0;
            if (rc) launch_fail_job(b, error);
            else {
                l->steps[UI_LAUNCH_STEP_CHECK] = UI_STEP_DONE; l->stage = 0; l->stage_done = l->stage_total = 0;
                if (b->ops.launch_progress) { UiLaunchProgress p; memset(&p, 0, sizeof(p)); b->ops.launch_progress(b->ops.context, &p); l->note = p.note; }
                pthread_mutex_lock(&b->lock); int mode = b->job_cloud_mode; pthread_mutex_unlock(&b->lock);
                b->launch_cloud_mode = (uint8_t)mode; b->launch_cloud_wait = 1;
            }
        }
        /* 1.4.3: the Cloud step once Ustawienia's "Zapisy w chmurze" is known (at once, but for a launch during the start-up) */
        if (l->state == UI_LAUNCH_PREFLIGHT && b->launch_cloud_wait && b->prefs.state != UI_PREFS_LOADING) {
            b->launch_cloud_wait = 0; l->cloud_off = (uint8_t)cloud_skip(b, b->launch_cloud_mode); launch_cloud(b);
        }
        break;
    case UI_LAUNCH_CLOUD:
        if (!b->cloud_started) {
            int started = cloud_start(b, l->appid, UI_CLOUD_PHASE_BEFORE);
            if (started == 0) b->cloud_started = 1;
            /* No connection / not signed in: the game starts without the sync (the upload waits as pending after it). */
            else if (started < 0 && errno == ENOTCONN) { l->steps[UI_LAUNCH_STEP_CLOUD] = UI_STEP_SKIPPED; l->cloud_offline = 1; launch_runtime(b); }
            else if (started < 0 || b->now - b->launch_at >= UI_CLOUD_START_WAIT_MS) {
                if (started < 0 && errno == ENOENT) launch_fail(b, UI_LAUNCH_E_NOT_INSTALLED);
                else launch_fail(b, UI_LAUNCH_E_CLOUD);
            }
        } else if (m->cloud.appid == l->appid) {
            if (m->cloud.state == UI_CLOUD_DONE) { l->steps[UI_LAUNCH_STEP_CLOUD] = UI_STEP_DONE; launch_runtime(b); }
            else if (m->cloud.state == UI_CLOUD_FAILED && m->cloud.offline) {
                if (b->ops.cloud_dismiss) b->ops.cloud_dismiss(b->ops.context);
                l->steps[UI_LAUNCH_STEP_CLOUD] = UI_STEP_SKIPPED; l->cloud_offline = 1; launch_runtime(b);
            }
            else if (m->cloud.state == UI_CLOUD_FAILED) launch_fail(b, UI_LAUNCH_E_CLOUD);
            else if (m->cloud.state == UI_CLOUD_IDLE) { l->steps[UI_LAUNCH_STEP_CLOUD] = UI_STEP_SKIPPED; launch_runtime(b); }
        } else if (m->cloud.state == UI_CLOUD_IDLE) { l->steps[UI_LAUNCH_STEP_CLOUD] = UI_STEP_SKIPPED; launch_runtime(b); }
        break;
    case UI_LAUNCH_STARTING:
        if (done && kind == JOB_LAUNCH) {
            if (rc) launch_fail_job(b, error);
            else {
                l->state = UI_LAUNCH_WAITING; b->launch_at = b->now + UI_LAUNCH_CLOSE_WAIT_MS;
                if (b->ops.launch_progress) { UiLaunchProgress p; memset(&p, 0, sizeof(p)); b->ops.launch_progress(b->ops.context, &p); if (p.note) l->note = p.note; }
            }
        }
        if (l->state != UI_LAUNCH_WAITING) break;
        /* fall through */
    case UI_LAUNCH_WAITING:
        if (b->now >= b->launch_at) { l->wait_seconds = 0; launch_fail(b, UI_LAUNCH_E_NO_CLOSE); }
        else l->wait_seconds = (uint32_t)((b->launch_at - b->now + 999u) / 1000u);
        break;
    case UI_LAUNCH_RESULT:
        if (!l->name[0] && (!b->name_at || b->now - b->name_at >= 1000u)) {
            UiGame g;
            b->name_at = b->now ? b->now : 1;
            if (!game_lookup(b, l->appid, &g)) copy_name(l->name, g.name);
        }
        after_cloud_step(b, n, l->appid, &l->after_cloud, b->launch_at, &b->after_at);
        break;
    default:
        break;
    }
}
static int launch_intent(UiBridge *b, const UiIntent *in)
{
    UiLaunch *l = &b->model.launch;
    switch (in->kind) {
    case UI_INTENT_LAUNCH_CANCEL:
        if (l->state == UI_LAUNCH_PREFLIGHT || l->state == UI_LAUNCH_CLOUD) {
            if (l->state == UI_LAUNCH_CLOUD && b->cloud_started && b->ops.cloud_dismiss) b->ops.cloud_dismiss(b->ops.context);
            /* Under the lock the worker arms a job with: a running preparation
             * stops, a queued one never starts (its session is gone). */
            pthread_mutex_lock(&b->lock);
            if (l->state == UI_LAUNCH_PREFLIGHT && b->ops.launch_cancel) b->ops.launch_cancel(b->ops.context);
            b->job_session = 0;
            pthread_mutex_unlock(&b->lock);
            abandon(b,l->appid);
            memset(l, 0, sizeof(*l));
            return 0;
        }
        if (l->state == UI_LAUNCH_STARTING || l->state == UI_LAUNCH_WAITING) { notice(b, UI_NOTICE_BUSY); return 1; }
        return 0;
    case UI_INTENT_LAUNCH_RETRY:
        if (!l->appid || l->appid != in->appid ||
            (l->state != UI_LAUNCH_FAILED && (l->state != UI_LAUNCH_RESULT || !l->relaunch_changes))) return 1;
        if (l->state == UI_LAUNCH_RESULT && (l->memory_fix == UI_MEMFIX_SAVING || ui_launch_upload_pending(l))) {
            notice(b, UI_NOTICE_BUSY); return 1;
        }
        if (ui_system_blocks_launch(&b->model.system)) {   /* the failed screen stays: a job runs / a restart comes first */
            notice(b, system_gate_notice(&b->model.system)); return 1; }
        { char name[UI_NAME_BYTES]; memcpy(name, l->name, sizeof(name)); return launch_request(b, l->appid, name); }
    case UI_INTENT_LAUNCH_SKIP_CLOUD:
        if (l->state != UI_LAUNCH_FAILED || !l->cloud_failed) return 1;
        if (ui_system_blocks_launch(&b->model.system)) { notice(b, system_gate_notice(&b->model.system)); return 1; }   /* the failed screen stays */
        /* A timeout waiting for the shared slot also offers Skip. Dismissing another sync here
         * could cancel an upload or drop a manual result completed since the last poll. */
        if (b->cloud_started && b->model.cloud.appid == l->appid &&
            b->model.cloud.phase == UI_CLOUD_PHASE_BEFORE && b->ops.cloud_dismiss)
            b->ops.cloud_dismiss(b->ops.context);
        l->steps[UI_LAUNCH_STEP_CLOUD] = UI_STEP_SKIPPED;
        launch_runtime(b);
        return 0;
    default: /* UI_INTENT_LAUNCH_CLOSE */
        if(l->state==UI_LAUNCH_FAILED)abandon(b,l->appid);
        if (l->state == UI_LAUNCH_FAILED || l->state == UI_LAUNCH_RESULT) { after_keep(b); memset(l, 0, sizeof(*l)); }
        return 0;
    }
}

/* ---------- 1.4.5 memory fix answer (result screen; docs/GAME_PROFILES.md "Poprawka pamięci po awarii") ---------- */
static int memfix_intent(UiBridge *b, const UiIntent *in)
{
    UiLaunch *l = &b->model.launch;
    if (l->state != UI_LAUNCH_RESULT || l->memory_fix != UI_MEMFIX_ASK || !in->appid || in->appid != l->appid) return 1;
    if (!b->ops.memory_fix || !b->thread_started || b->memfix_busy) { notice(b, b->memfix_busy ? UI_NOTICE_BUSY : UI_NOTICE_UNAVAILABLE); return 1; }
    pthread_mutex_lock(&b->lock);
    b->memfix_appid = in->appid; b->memfix_accept = in->value ? 1 : 0; b->memfix_done = 0; b->jobs |= JOB_MEMORY_FIX;
    pthread_cond_signal(&b->condition);
    pthread_mutex_unlock(&b->lock);
    b->memfix_busy = 1; l->memory_fix = UI_MEMFIX_SAVING;
    return 0;
}
static void memfix_poll(UiBridge *b)
{
    if (!b->memfix_busy) return;
    int done = 0, rc = 0, accept = 0; uint32_t appid = 0;
    pthread_mutex_lock(&b->lock);
    if (b->memfix_done) { done = 1; rc = b->memfix_rc; accept = b->memfix_accept; appid = b->memfix_appid; b->memfix_done = 0; }
    pthread_mutex_unlock(&b->lock);
    if (!done) return;
    b->memfix_busy = 0;
    UiLaunch *l = &b->model.launch;   /* the screen may have closed meanwhile: the answer is stored all the same */
    if (l->state == UI_LAUNCH_RESULT && l->appid == appid && l->memory_fix == UI_MEMFIX_SAVING)
        l->memory_fix = rc ? UI_MEMFIX_FAILED : accept ? UI_MEMFIX_ENABLED : UI_MEMFIX_DECLINED;
}

/* ---------- "Resetuj Windows…" (night 2026-11-15 P3, docs/WINDOWS_RESET.md) ---------- */
static int winreset_begin(UiBridge *b, uint32_t appid)
{
    if (!b->ops.windows_reset || !b->thread_started) { errno = ENOSYS; return -1; }
    if (b->winreset_busy) { errno = EBUSY; return -1; }
    pthread_mutex_lock(&b->lock);
    b->winreset_appid = appid; b->winreset_done = 0; b->jobs |= JOB_WINDOWS_RESET; pthread_cond_signal(&b->condition);
    pthread_mutex_unlock(&b->lock);
    b->winreset_busy = 1;
    return 0;
}
static void winreset_poll(UiBridge *b)
{
    if (!b->winreset_busy) return;
    int done = 0, rc = 0;
    pthread_mutex_lock(&b->lock);
    if (b->winreset_done) { done = 1; rc = b->winreset_rc; b->winreset_done = 0; }
    pthread_mutex_unlock(&b->lock);
    if (!done) return;
    b->winreset_busy = 0;
    if (!rc) b->profile_key = 0;
    notice(b, rc == 0 ? UI_NOTICE_WINDOWS_RESET : rc > 0 ? UI_NOTICE_WINDOWS_RESET_NONE : UI_NOTICE_WINDOWS_RESET_FAILED);
}
/* ---------- "Moje presety" (night 2026-11-15 L3, docs/GAME_PRESETS.md) ---------- */
static int preset_begin(UiBridge *b, uint32_t appid, int command, uint32_t preset, uint32_t target, const char *name, const char *path)
{
    UiPresets *p = &b->model.presets;
    UiProfileEdit *e = &b->model.profile;
    if (!b->thread_started || !b->ops.preset_run || !appid) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
    if (p->busy) { notice(b, UI_NOTICE_BUSY); return 1; }
    if (name && strlen(name) >= UI_PRESET_NAME_BYTES) { notice(b, UI_NOTICE_PRESET_FAILED); return 1; }
    int edit_here = e->appid == appid && (e->state == UI_PROFILE_READY || e->state == UI_PROFILE_SAVING);
    /* A command that writes the game's stored profile: the editor's pending changes reach the disk first (same worker). */
    if ((command == UI_PRESET_CMD_APPLY || command == UI_PRESET_CMD_IMPORT) && edit_here && e->dirty && e->state == UI_PROFILE_READY) edit_save(b);
    pthread_mutex_lock(&b->lock);
    memset(&b->preset_job, 0, sizeof(b->preset_job));
    b->preset_job.command = command; b->preset_job.appid = appid; b->preset_job.preset = preset; b->preset_job.target = target;
    if (name) memcpy(b->preset_job.name, name, strlen(name));
    if (path) snprintf(b->preset_job.path, sizeof(b->preset_job.path), "%s", path);
    /* SAVE / UPDATE / EXPORT_GAME take the game's settings as the editor shows them (unsaved changes count). */
    b->preset_has_profile = edit_here && (command == UI_PRESET_CMD_SAVE || command == UI_PRESET_CMD_UPDATE || command == UI_PRESET_CMD_EXPORT_GAME);
    if (b->preset_has_profile) *b->preset_profile = *b->edit;
    b->preset_done = 0; b->jobs |= JOB_PRESET; pthread_cond_signal(&b->condition);
    pthread_mutex_unlock(&b->lock);
    if (p->appid != appid) { memset(p, 0, sizeof(*p)); p->appid = appid; }
    p->busy = 1; b->preset_command = command;
    if (p->state == UI_PRESETS_NONE || command == UI_PRESET_CMD_LIST) p->state = UI_PRESETS_LOADING;
    if (command == UI_PRESET_CMD_SCAN) { p->files_state = UI_PRESETS_LOADING; p->file_count = 0; }
    return 0;
}
static void preset_poll(UiBridge *b)
{
    UiPresets *p = &b->model.presets;
    if (!p->busy) return;
    pthread_mutex_lock(&b->lock);
    /* APPLY/IMPORT save the editor first: a save result edit_poll has not taken yet (the worker finished both after
     * edit_poll ran this frame) goes first, else its "profile saved" notice would replace this command's one. */
    if (b->edit_save_done) { pthread_mutex_unlock(&b->lock); return; }
    int done = b->preset_done;
    UiPresetReport r = b->preset_report;
    if (done) {
        b->preset_done = 0;
        UiPresets *o = &b->preset_out;
        uint32_t files = p->file_count; uint8_t files_state = p->files_state;
        p->linked = o->linked; p->count = o->count < UI_PRESET_MAX ? o->count : UI_PRESET_MAX; p->damaged = o->damaged;
        memcpy(p->entries, o->entries, sizeof(p->entries));
        p->state = o->state == UI_PRESETS_READY || o->state == UI_PRESETS_FAILED ? o->state : (r.rc ? UI_PRESETS_FAILED : UI_PRESETS_READY);
        if (b->preset_command == UI_PRESET_CMD_SCAN) {
            p->file_count = o->file_count < UI_PRESET_FILES ? o->file_count : UI_PRESET_FILES; memcpy(p->files, o->files, sizeof(p->files));
            p->files_state = r.rc ? UI_PRESETS_FAILED : UI_PRESETS_READY;
        } else { p->file_count = files; p->files_state = files_state; }
        memset(o, 0, sizeof(*o));
        if (b->preset_has_profile) memset(b->preset_profile, 0, sizeof(*b->preset_profile));
        b->preset_has_profile = 0;
    }
    pthread_mutex_unlock(&b->lock);
    if (!done) return;
    p->busy = 0;
    int c = b->preset_command, ok = r.rc == 0;
    /* The editor shows what the command wrote into the stored profile (a change typed meanwhile is replaced). */
    UiProfileEdit *e = &b->model.profile;
    if (r.game_changed && e->appid == p->appid && (e->state == UI_PROFILE_READY || e->state == UI_PROFILE_SAVING)) b->edit_pending_load = p->appid;
    if (!ok) {
        notice(b, p->damaged ? UI_NOTICE_PRESET_DAMAGED : r.error == EEXIST ? UI_NOTICE_PRESET_EXISTS : r.error == ENOSPC && c != UI_PRESET_CMD_EXPORT_PRESET &&
               c != UI_PRESET_CMD_EXPORT_GAME ? UI_NOTICE_PRESET_FULL : r.error == ENODEV ? UI_NOTICE_NO_TARGET : UI_NOTICE_PRESET_FAILED);
        return;
    }
    switch (c) {
    case UI_PRESET_CMD_LIST: if (p->damaged) notice(b, UI_NOTICE_PRESET_DAMAGED); break;
    case UI_PRESET_CMD_SAVE: notice(b, UI_NOTICE_PRESET_SAVED); break;
    case UI_PRESET_CMD_APPLY: notice(b, UI_NOTICE_PRESET_APPLIED); break;
    case UI_PRESET_CMD_UPDATE: notice(b, r.failed ? UI_NOTICE_PRESET_PARTIAL : UI_NOTICE_PRESET_UPDATED); break;
    case UI_PRESET_CMD_RENAME: notice(b, UI_NOTICE_PRESET_RENAMED); break;
    case UI_PRESET_CMD_DELETE: notice(b, UI_NOTICE_PRESET_DELETED); break;
    case UI_PRESET_CMD_UNLINK: notice(b, UI_NOTICE_PRESET_UNLINKED); break;
    case UI_PRESET_CMD_EXPORT_PRESET: case UI_PRESET_CMD_EXPORT_GAME: notice(b, UI_NOTICE_PRESET_EXPORTED); break;
    case UI_PRESET_CMD_IMPORT: notice(b, r.import_kind == UI_PRESET_FILE_PRESET ? UI_NOTICE_PRESET_IMPORTED : UI_NOTICE_PRESET_IMPORTED_GAME); break;
    default: break;
    }
}
/* ---------- Home tiles ---------- */
static int tile_begin(UiBridge *b, uint32_t appid, const char *name, int kind)
{
    if ((kind == TILE_REMOVE ? !b->ops.tile_remove : !b->ops.tile_create) || !b->thread_started) { errno = ENOSYS; return -1; }
    if (b->tile_busy) { errno = EBUSY; return -1; }
    const CoverSlot *slot = NULL;
    for (unsigned i = 0; kind != TILE_REMOVE && i < UI_COVER_SLOTS; ++i)
        if (b->slots[i].appid == appid && b->slots[i].state == COVER_READY && b->slots[i].pixels) slot = &b->slots[i];
    if (slot && !b->tile_cover) b->tile_cover = memory_alloc(sizeof(uint32_t) * COVER_PIXELS);
    int cover = slot && b->tile_cover;
    if (cover) memcpy(b->tile_cover, slot->pixels, sizeof(uint32_t) * COVER_PIXELS);
    pthread_mutex_lock(&b->lock);
    b->tile_appid = appid; b->tile_kind = kind; copy_name(b->tile_name, name); b->tile_has_cover = cover; b->tile_done = 0;
    b->jobs |= JOB_TILE; pthread_cond_signal(&b->condition);
    pthread_mutex_unlock(&b->lock);
    b->tile_busy = 1;
    return 0;
}
static void tile_poll(UiBridge *b)
{
    UiModel *m = &b->model;
    if (b->tile_busy) {
        int done = 0, rc = 0, error = 0;
        pthread_mutex_lock(&b->lock);
        if (b->tile_done) { done = 1; rc = b->tile_rc; error = b->tile_errno; b->tile_done = 0; }
        pthread_mutex_unlock(&b->lock);
        if (done) {
            b->tile_busy = 0;
            if (b->tile_info_appid == b->tile_appid) b->tile_info_appid = 0;   /* the details ask for the new state */
            if (b->tile_kind == TILE_REMOVE)
                notice(b, rc == 0 ? UI_NOTICE_TILE_REMOVED : rc > 0 ? UI_NOTICE_TILE_GONE : error == EACCES ? UI_NOTICE_TILE_NO_DATA :
                          error == ENOSYS ? UI_NOTICE_UNAVAILABLE : UI_NOTICE_TILE_REMOVE_FAILED);
            /* "Tile after install" of a game whose tile the player removed: skipped without a word (docs/GAME_TILES.md). */
            else if (!(b->tile_kind == TILE_AUTO && rc < 0 && error == ECANCELED))
                notice(b, rc == 0 ? UI_NOTICE_TILE_CREATED : rc > 0 ? UI_NOTICE_TILE_PENDING :
                          error == EACCES ? UI_NOTICE_TILE_NO_DATA : error == ENOSYS ? UI_NOTICE_UNAVAILABLE : UI_NOTICE_TILE_FAILED);
        }
    }
    /* "Tile after install": finished installs queue a tile while the preference is on. */
    uint32_t wanted = b->ops.tile_wanted ? b->ops.tile_wanted(b->ops.context) : 0;
    if (wanted && b->prefs.tiles == UI_TILES_AFTER_INSTALL && m->tile_feature == UI_FEATURE_READY && b->ops.tile_create &&
        b->tile_queued < sizeof(b->tile_queue) / sizeof(b->tile_queue[0])) b->tile_queue[b->tile_queued++] = wanted;
    if (b->tile_queued && !b->tile_busy) {
        uint32_t appid = b->tile_queue[0];
        memmove(b->tile_queue, b->tile_queue + 1, (b->tile_queued - 1) * sizeof(b->tile_queue[0]));
        --b->tile_queued;
        UiGame g;
        int known = !game_lookup(b, appid, &g);
        (void)tile_begin(b, appid, known ? g.name : "", TILE_AUTO);
    }
}

static void custom_covers_poll(UiBridge *b, const NetworkStatus *n);
static void model_updates(UiBridge *b,const UiViewRequest *r)
{
    UiModel *m=&b->model;
    m->updates_feature=b->ops.updates&&b->ops.cdn ? UI_FEATURE_READY : UI_FEATURE_MISSING;
    if(r&&r->update_focus&&b->ops.updates){
        b->ops.updates(b->ops.context,&m->updates);
        if(m->updates.count>GAME_UPDATES_MAX)m->updates.count=GAME_UPDATES_MAX;
        m->updates_first=ui_updates_first(m->updates.count+UI_UPDATES_ACTIONS,r->update_focus-1);
        for(unsigned i=0;i<UI_UPDATES_ROWS;++i){unsigned row=m->updates_first+i;
            memset(m->update_names[i],0,sizeof(m->update_names[i]));
            if(row>=UI_UPDATES_ACTIONS&&row-UI_UPDATES_ACTIONS<m->updates.count){UiGame g;
                (void)game_lookup(b,m->updates.games[row-UI_UPDATES_ACTIONS].appid,&g);copy_name(m->update_names[i],g.name);}}
    }else m->updates.count=0;
    if(r&&r->cdn_provider&&r->cdn_provider<=CDN_PROVIDER_COUNT&&b->ops.cdn){
        m->cdn_provider=r->cdn_provider;
        b->ops.cdn(b->ops.context,r->cdn_provider-1,&m->cdn);
        if(m->cdn.count>CDN_HOST_COUNT)m->cdn.count=CDN_HOST_COUNT;
    }else m->cdn_provider=0;
}
static void sgdb_poll(UiBridge *b);
static int cover_intent(UiBridge *b, const UiIntent *in);
void ui_bridge_sync(UiBridge *b, const NetworkStatus *n, const UiViewRequest *r, uint64_t now)
{
    if (!b || !n) return;
    b->now = now; b->sync_worker_gen = atomic_load(&b->worker_gen);   /* a batch finishing during this sync makes the next one due */
    UiModel *m = &b->model;
    favorites_owner(b, n);
    favorites_poll(b);
    storage_poll(b, r);
    installs_poll(b);
    int tab = m->tab;
    /* Epic Games account (Ustawienia -> Konto Epic Games) first: the library state needs it (item 15). */
    memset(&m->epic, 0, sizeof(m->epic));
    if (b->ops.epic_status && b->ops.epic_command) { b->ops.epic_status(b->ops.context, &m->epic); m->epic.feature = UI_FEATURE_READY; }
    memset(&m->gog, 0, sizeof(m->gog));
    if (b->ops.gog_status && b->ops.gog_command) { b->ops.gog_status(b->ops.context, &m->gog); m->gog.feature = UI_FEATURE_READY; }
    memset(&m->local, 0, sizeof(m->local));
    if (b->ops.local_status && b->ops.local_rescan) { b->ops.local_status(b->ops.context, &m->local); m->local.feature = UI_FEATURE_READY; }
    if (b->ops.offline_rows) {
        m->offline.feature = UI_FEATURE_READY;
        m->offline.count = b->ops.offline_rows(b->ops.context,m->offline.rows,OFFLINE_INSTALL_MAX,&m->offline.scanning);
    }
    memset(&m->lan_web, 0, sizeof(m->lan_web));
    if (b->ops.lan_web_status && b->ops.lan_web_set) { b->ops.lan_web_status(b->ops.context, ui_prefs_theme(&b->prefs), &m->lan_web); m->lan_web.feature = UI_FEATURE_READY; }
    /* "Dane gier": the search of NAV_META and the last change of a local game's data (one notice per finished change). */
    {
        uint32_t epoch = m->meta.job_epoch;
        memset(&m->meta, 0, sizeof(m->meta));
        m->meta_feature = b->ops.meta_status && b->ops.meta_search && b->ops.meta_rename ? UI_FEATURE_READY : UI_FEATURE_MISSING;
        if (m->meta_feature == UI_FEATURE_READY) {
            b->ops.meta_status(b->ops.context, &m->meta);
            if (b->meta_epoch_known && m->meta.job_epoch != epoch) notice(b, m->meta.job_failed ? UI_NOTICE_META_FAILED : UI_NOTICE_META_SAVED);
            b->meta_epoch_known = 1;
        }
    }
    m->accounts_known = accounts_known(m, n);
    model_account(m, n, b->ops.catalog_providers != NULL || b->ops.catalog_select != NULL);
    m->downloads_feature = UI_FEATURE_MISSING; m->download_count = 0;
    if (b->ops.downloads) b->ops.downloads(b->ops.context, m);
    if (m->download_count > UI_DOWNLOAD_MAX) m->download_count = UI_DOWNLOAD_MAX;
    profiles_poll(b, r ? r->detail_appid : 0);
    m->install_feature = m->launch_feature = m->manage_feature = m->cloud_feature = m->tile_feature = UI_FEATURE_MISSING;
    m->runtime = UI_RUNTIME_UNKNOWN;
    if (b->ops.features) b->ops.features(b->ops.context, m);
    /* WP-J2: features follow the ops that exist. */
    if (!b->ops.cloud || !b->ops.cloud_sync) m->cloud_feature = UI_FEATURE_MISSING;
    if (!b->ops.launch_preflight || !b->ops.launch_start) m->launch_feature = UI_FEATURE_MISSING;
    m->profile_feature = b->ops.profile_load && b->ops.profile_save && b->thread_started ? UI_FEATURE_READY : UI_FEATURE_MISSING;
    m->windows_reset_feature = b->ops.windows_reset && b->thread_started ? UI_FEATURE_READY : UI_FEATURE_MISSING;
    /* L2 (docs/STEAM_INSTALL_L2.md): the last DLC list, copied every frame (no IO). */
    m->branch_feature = b->ops.branch_command && b->ops.branch_status ? UI_FEATURE_READY : UI_FEATURE_MISSING;
    if (m->branch_feature == UI_FEATURE_READY) {
        unsigned previous = m->branches.state;
        b->ops.branch_status(b->ops.context, &m->branches);
        if (m->branches.list.count > STEAM_BRANCH_MAX) m->branches.list.count = STEAM_BRANCH_MAX;
        if (previous == BRANCH_SAVING && m->branches.state == BRANCH_SAVED) notice(b, UI_NOTICE_SETTINGS_SAVED);
        if (previous == BRANCH_SAVING && m->branches.state == BRANCH_FAILED) notice(b, UI_NOTICE_SAVE_FAILED);
    }
    m->dlc_feature = b->ops.dlc_query && b->ops.dlc_status && b->ops.dlc_set && b->ops.steam_path_set ? UI_FEATURE_READY : UI_FEATURE_MISSING;
    if (m->dlc_feature == UI_FEATURE_READY) { b->ops.dlc_status(b->ops.context, &m->dlc); if (m->dlc.count > UI_DLC_MAX) m->dlc.count = UI_DLC_MAX; }
    else memset(&m->dlc, 0, sizeof(m->dlc));
    m->config_feature = b->ops.config_run && b->thread_started ? UI_FEATURE_READY : UI_FEATURE_MISSING;
    m->preset_feature = b->ops.preset_run && b->thread_started ? UI_FEATURE_READY : UI_FEATURE_MISSING;   /* L3: m->presets is the UI copy */
    m->renderer_backend = b->renderer_backend; m->gpu_build = b->gpu_build;
    prefs_poll(b);
    system_poll(b);
    m->prefs = b->prefs;
    m->i18n_generation = i18n_generation();   /* texts re-derived below follow the active language */
    language_poll(b);
    perf_poll(b);
    cleanup_poll(b);
    edit_poll(b);
    files_poll(b);
    cloud_poll(b);
    launch_poll(b, n);
    custom_covers_poll(b, n);
    sgdb_poll(b);
    tile_poll(b);
    if(b->ops.online_menu){
        pthread_mutex_lock(&b->lock);
        if(b->online_done){
            if(!b->online_dirty)m->steam_panel=b->online_result;
            ui_secure_wipe(&b->online_result,sizeof(b->online_result));
            b->online_done=b->online_dirty=0;b->online_app=0;
        }
        if(m->steam_panel.busy)m->steam_panel.percent=atomic_load(&b->online_percent);
        pthread_mutex_unlock(&b->lock);
    }
    winreset_poll(b);
    memfix_poll(b);
    preset_poll(b);
    config_poll(b);
    tile_status_poll(b);
    cache_poll(b, n);
    titles_poll(b, n);
    languages_poll(b);
    b->catalog_key = catalog_key(n) ^ (m->prefs.ext_flags & UI_EXT_HIDE_FAMILY);
    attention_poll(b);
    if (!ui_tab_visible(m, m->tab)) m->tab = UI_TAB_ALL;
    if (m->tab != tab) { b->window_key = 0; b->local_key = 0; b->jump_key = 0; b->find_stale = 1; }
    model_window(b, n, r);
    b->find_stale = 0;   /* lists rebuilt for the current tab/sort */
    model_carousel(b);
    model_updates(b,r);
    model_detail(b, n, r);
    model_targets(b);
    /* The Cloud result normally leaves the gate on its first shown frame (ui_bridge_frame_presented). If the renderer
     * never reports one, the gate still opens after UI_NOTICE_MS, so later notices and Cloud jobs cannot wedge. */
    if (m->notice && now >= m->notice_at && now - m->notice_at >= UI_NOTICE_MS) {
        b->cloud_notice_pending = 0; notice(b, b->notice_next);
    }
    m->revision = b->previous.revision;
    if (memcmp(m, &b->previous, sizeof(*m))) { m->revision = b->previous.revision + 1; b->previous = *m; }
    if (r) b->sync_request = *r; else memset(&b->sync_request, 0, sizeof(b->sync_request));
    b->sync_at = now; b->sync_net_revision = n->revision; b->sync_steam_retry = n->licenses_retry_seconds;
    b->sync_i18n = i18n_generation(); b->sync_known = 1; b->sync_forced = 0;
    b->sync_iteration_done = 1;
}
/* Visible progress uses the pre-O7 polling cadence. Keep the 16 ms fallback for services that can start
 * independently between snapshots. See the producer list in docs/GPU_RENDERER.md. */
static int bridge_busy(const UiBridge *b, const NetworkStatus *n)
{
    const UiModel *m = &b->model;
    for (uint32_t i = 0; i < m->download_count && i < UI_DOWNLOAD_MAX; ++i)
        if (m->downloads[i].active || m->downloads[i].stopping || m->downloads[i].retry_seconds ||
            m->downloads[i].state == UI_INSTALL_DOWNLOADING || m->downloads[i].state == UI_INSTALL_VERIFYING ||
            m->downloads[i].state == UI_INSTALL_REMOVING) return 1;
    for (unsigned i = 0; i < m->cover_pick.count && i < UI_PICK_COVERS; ++i)
        if (m->cover_pick.items[i].state == COVER_LOADING) return 1;
    return n->busy || n->auth_cancel_pending || n->logout_state == LOGOUT_PENDING ||
           (n->auth_present && (n->auth_state == 1 || n->auth_state == 2 || n->auth_state == 9)) ||
           n->licenses_state == 1 || n->refresh_state == REFRESH_LOADING ||
           (b->ops.background_busy && b->ops.background_busy(b->ops.context)) ||
           m->epic.phase != UI_EPIC_PHASE_IDLE || m->epic.state == UI_EPIC_WAITING || m->epic.state == UI_EPIC_CONNECTING ||
           m->epic.sync == UI_EPIC_SYNC_LOADING ||
           m->gog.phase != UI_GOG_PHASE_IDLE || m->gog.state == UI_EPIC_WAITING || m->gog.state == UI_EPIC_CONNECTING ||
           m->gog.sync == UI_GOG_SYNC_LOADING ||
           m->local.scanning || m->offline.scanning || m->lan_web.state == UI_LAN_WEB_STOPPING ||
           (b->ops.install_table && !b->table_valid) || m->dlc.state == UI_DLC_LOADING ||
           m->branches.state == BRANCH_LOADING || m->branches.state == BRANCH_ESTIMATING || m->branches.state == BRANCH_SAVING ||
           m->detail.size_pending || m->detail.desc_state == UI_DESC_LOADING || m->detail.full_state == UI_DESC_LOADING ||
           m->meta.busy || m->meta.state == UI_META_SEARCHING || m->data_clean.state == UI_DATA_SCANNING || m->data_clean.state == UI_DATA_CLEANING ||
           m->cover_bulk.state == UI_BULK_RUNNING || b->bulk_request || m->cover_pick.state == UI_PICK_LISTING ||
           b->pick_query_pending || b->apply_waiting || b->clear_waiting ||
           (m->cdn_provider && (m->cdn.testing || m->cdn.waiting)) ||
           (b->sync_request.update_focus && (m->updates.checking || m->updates.waiting)) ||
           m->system.busy || m->system.rt_state == UI_RTF_RUNNING || m->cloud.state == UI_CLOUD_RUNNING ||
           (b->cloud_manual && m->cloud.state != UI_CLOUD_DECISION) || b->after_appid ||
           (m->launch.state == UI_LAUNCH_RESULT && (m->launch.after_cloud == UI_STEP_PENDING || m->launch.after_cloud == UI_STEP_ACTIVE)) ||
           launch_running(m) || atomic_load(&b->jobs) || atomic_load(&b->worker_running) || atomic_load(&b->worker_gen) != b->sync_worker_gen;
}
static int bridge_timer_due(const UiBridge *b, const UiViewRequest *r, uint64_t now)
{
    const UiModel *m = &b->model;
    /* A deadline already checked by the last sync can wait for the next poll (the service may still be offline or busy). */
    return (m->notice && now >= m->notice_at && now - m->notice_at >= UI_NOTICE_MS) ||
           (m->system_rt_ended && now >= b->system_rt_ended_at && now - b->system_rt_ended_at >= UI_RT_ENDED_MS) ||
           (r && r->storage_wanted && !b->storage_pending && now >= b->storage_at && now - b->storage_at >= UI_STORAGE_REFRESH_MS) ||
           (b->ops.system_command && !b->system_started && now >= b->system_first + UI_SYSTEM_START_MS &&
            b->sync_at < b->system_first + UI_SYSTEM_START_MS) ||
           (b->sync_at < b->system_retry_at && now >= b->system_retry_at) ||
           (b->sync_at < b->perf_retry_at && now >= b->perf_retry_at) ||
           (b->sync_at < b->cleanup_at && now >= b->cleanup_at) ||
           (b->pending_count && b->sync_at < b->pending_next && now >= b->pending_next) ||
           (m->launch.state == UI_LAUNCH_RESULT && !m->launch.name[0] && now >= b->name_at && now - b->name_at >= 1000u);
}
int ui_bridge_sync_due(UiBridge *b, const NetworkStatus *n, const UiViewRequest *r, uint64_t now, int act)
{
    if (!b || !n) return 1;
    if (act == UI_SYNC_ACT) return !b->sync_iteration_done;
    if (act == UI_SYNC_IDLE) b->sync_iteration_done = 0;
    if (!b->sync_known || b->sync_forced || n->revision != b->sync_net_revision || n->licenses_retry_seconds != b->sync_steam_retry ||
        i18n_generation() != b->sync_i18n) return 1;
    const UiViewRequest none = {0};
    if (memcmp(r ? r : &none, &b->sync_request, sizeof(none))) return 1;
    if (act == UI_SYNC_DRAW) return !b->sync_iteration_done;
    return now < b->sync_at || now - b->sync_at >= UI_BRIDGE_IDLE_SYNC_MS || bridge_busy(b, n) || bridge_timer_due(b, r, now);
}

/* Display name of a game the screens show (details, window, carousel, downloads), "" unknown. */
static const char *intent_name(const UiBridge *b, uint32_t appid)
{
    const UiModel *m = &b->model;
    const char *name = "";
    if (m->detail.game.appid == appid) name = m->detail.game.name;
    for (uint32_t i = 0; !name[0] && i < m->window_count && i < UI_WINDOW_MAX; ++i) if (m->window[i].appid == appid) name = m->window[i].name;
    for (uint32_t i = 0; !name[0] && i < m->carousel_count && i < UI_CAROUSEL_MAX; ++i) if (m->carousel[i].appid == appid) name = m->carousel[i].name;
    for (uint32_t i = 0; !name[0] && i < m->download_count && i < UI_DOWNLOAD_MAX; ++i) if (m->downloads[i].appid == appid) name = m->downloads[i].name;
    return name;
}
int ui_bridge_intent(UiBridge *b, const UiIntent *in, uint64_t now)
{
    if (!b || !in || in->kind <= UI_INTENT_NONE || in->kind >= UI_INTENT_COUNT) { errno = EINVAL; return -1; }
    b->now = now; b->sync_forced = 1;
    UiModel *m = &b->model;
    switch (in->kind) {
    case UI_INTENT_TAB:
        if (in->value >= UI_TAB_COUNT || !ui_tab_visible(m, (int)in->value)) { errno = EINVAL; return -1; }
        if (m->tab != (int)in->value) { m->tab = (int)in->value; b->window_key = 0; b->local_key = 0; b->jump_key = 0; b->find_stale = 1; }
        return 0;
    case UI_INTENT_FAVORITE:
        return favorite_toggle(b, in->appid); /* 0 done, 1 refused (notice), -1 EINVAL */
    case UI_INTENT_DETAIL:
        return 0;
    /* ---- WP-J2 ---- */
    case UI_INTENT_DEFAULT_TARGET: case UI_INTENT_PREF_RENDERER: case UI_INTENT_PREF_TILES: case UI_INTENT_PREF_LANGUAGE:
    case UI_INTENT_PREF_SYNC: case UI_INTENT_PREF_SGDB_COVERS: case UI_INTENT_PREF_DLC_TAB: case UI_INTENT_PREF_FAMILY: case UI_INTENT_PREF_SOUNDS:
    case UI_INTENT_PREF_FPS_LIMIT: case UI_INTENT_PREF_HUD_CORNER: case UI_INTENT_PREF_HUD_SIZE: case UI_INTENT_PREF_CLOUD: case UI_INTENT_PREF_SWITCH_KEYS:
    case UI_INTENT_PREF_HZ: case UI_INTENT_PREF_LIGHTBAR: case UI_INTENT_PREF_THEME: {
        int rc = prefs_change(b, in);
        if (!rc) { m->prefs = b->prefs; language_poll(b); perf_poll(b); }
        return rc;
    }
    case UI_INTENT_PREF_APP_LANGUAGE: {
        int rc = app_language_change(b, in);
        m->i18n_generation = i18n_generation();
        return rc;
    }
    case UI_INTENT_PROFILE:
        if (!in->appid) { errno = EINVAL; return -1; }
        if (m->profile_feature != UI_FEATURE_READY) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        if (m->profile.state == UI_PROFILE_SAVING) { b->edit_pending_load = in->appid; return 0; }
        if (m->profile.state == UI_PROFILE_READY && m->profile.dirty && m->profile.appid != in->appid) {
            /* another game's unsaved edits are written first */
            b->edit_close_after_save = 0; edit_save(b); b->edit_pending_load = in->appid;
            return 0;
        }
        /* The pickers list the installed files of this game (asked once per opening of "Profil gry"), "Język gry" the
         * game's languages. */
        files_request(b, in->appid);
        languages_request(b, in->appid);
        if (m->profile.appid == in->appid && (m->profile.state == UI_PROFILE_READY || m->profile.state == UI_PROFILE_LOADING)) return 0;
        edit_load(b, in->appid);
        return 0;
    case UI_INTENT_PROFILE_SET:
        return edit_set(b, in);
    case UI_INTENT_PROFILE_RESET:
        if (!in->appid) { errno = EINVAL; return -1; }
        return edit_reset(b, in->appid);
    case UI_INTENT_PROFILE_CLOSE:
        config_close(b);
        if (m->profile.state == UI_PROFILE_READY && m->profile.dirty) { b->edit_close_after_save = 1; edit_save(b); }
        else if (m->profile.state == UI_PROFILE_SAVING) b->edit_close_after_save = 1;
        else if (m->profile.state != UI_PROFILE_LOADING || !in->appid || in->appid == m->profile.appid) memset(&m->profile, 0, sizeof(m->profile));
        memset(&m->profile_files, 0, sizeof(m->profile_files));
        return 0;
    case UI_INTENT_CLOUD: {
        if (!b->ops.cloud_sync || m->cloud_feature != UI_FEATURE_READY || GAME_ID_PROVIDER(in->appid) == PROVIDER_LOCAL) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        int rc = cloud_start(b, in->appid, UI_CLOUD_PHASE_AFTER);
        if (rc == 0) {
            b->cloud_manual = in->appid;
            if (!b->cloud_notice_pending) notice(b, ui_cloud_notice(in->appid, UI_NOTICE_CLOUD_STARTED));
            return 0;
        }
        { int n = rc > 0 ? UI_NOTICE_BUSY : cloud_notice(errno); notice(b, n == UI_NOTICE_CLOUD_FAILED ? ui_cloud_notice(in->appid, n) : n); }
        return 1;
    }
    case UI_INTENT_CLOUD_RESOLVE:
        if (!b->ops.cloud_resolve || (in->value & 0xffu) > UI_CLOUD_KEEP_CLOUD) { errno = EINVAL; return -1; }
        if (b->ops.cloud_resolve(b->ops.context, (int)(in->value & 0xffu), (int)(in->value >> 8 & 1u))) {
            notice(b, cloud_notice(errno)); return 1;
        }
        return 0;
    case UI_INTENT_COVER_OPEN: case UI_INTENT_COVER_SET: case UI_INTENT_COVER_CLOSE: case UI_INTENT_SGDB_REMOVE:
        return cover_intent(b, in);
    case UI_INTENT_LAN_WEB:   /* 1.4.5: a failed start shows in the row's state (UI_LAN_WEB_FAILED), no notice */
        if (in->value > 1u) { errno = EINVAL; return -1; }
        if (!b->ops.lan_web_set) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        if (in->value && (launch_running(m) || m->lan_web.state == UI_LAN_WEB_STOPPING)) { notice(b, UI_NOTICE_BUSY); return 1; }
        if (b->ops.lan_web_set(b->ops.context, (int)in->value) && errno == EBUSY) { notice(b, UI_NOTICE_BUSY); return 1; }
        return 0;
    case UI_INTENT_LOCAL_RESCAN:
        if (!b->ops.local_rescan || b->ops.local_rescan(b->ops.context)) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        return 0;
    case UI_INTENT_EPIC:
        if (in->value < UI_EPIC_CMD_LOGIN || in->value > UI_EPIC_CMD_SYNC || in->value == UI_EPIC_CMD_CODE) { errno = EINVAL; return -1; }
        if (!b->ops.epic_command || b->ops.epic_command(b->ops.context, (int)in->value, NULL)) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        return 0;
    case UI_INTENT_GOG:
        if (in->value < UI_GOG_CMD_LOGIN || in->value > UI_GOG_CMD_SYNC || in->value == UI_GOG_CMD_CODE) { errno = EINVAL; return -1; }
        if (!b->ops.gog_command || b->ops.gog_command(b->ops.context, (int)in->value, NULL)) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        return 0;
    case UI_INTENT_CLOUD_DISMISS:
        if (b->cloud_manual) {
            cloud_poll(b);
            if (b->cloud_manual && m->cloud.state != UI_CLOUD_DECISION) return 1;
        }
        if (b->ops.cloud_dismiss) b->ops.cloud_dismiss(b->ops.context);
        return 0;
    case UI_INTENT_PLAY: {
        const char *name = m->detail.game.appid == in->appid ? m->detail.game.name : "";
        for (uint32_t i = 0; !name[0] && i < m->carousel_count && i < UI_CAROUSEL_MAX; ++i) if (m->carousel[i].appid == in->appid) name = m->carousel[i].name;
        for (uint32_t i = 0; !name[0] && i < m->window_count && i < UI_WINDOW_MAX; ++i) if (m->window[i].appid == in->appid) name = m->window[i].name;
        return launch_request(b, in->appid, name);
    }
    case UI_INTENT_LAUNCH_CANCEL: case UI_INTENT_LAUNCH_RETRY: case UI_INTENT_LAUNCH_SKIP_CLOUD: case UI_INTENT_LAUNCH_CLOSE:
        return launch_intent(b, in);
    case UI_INTENT_MEMORY_FIX:
        return memfix_intent(b, in);
    case UI_INTENT_TILE:
        if (!b->ops.tile_create) break; /* older glue: the action op answers */
        if (!in->appid) { errno = EINVAL; return -1; }
        if (m->tile_feature != UI_FEATURE_READY) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        if (tile_begin(b, in->appid, intent_name(b, in->appid), TILE_USER)) { notice(b, errno == EBUSY ? UI_NOTICE_BUSY : UI_NOTICE_UNAVAILABLE); return 1; }
        return 0;
    case UI_INTENT_ONLINE:
        if(!b->ops.online_menu||!b->thread_started||!GAME_ID_IS_STEAM(in->appid))return 1;
        if(in->value==ONLINE_CANCEL){atomic_store(&b->online_cancel,1);return 0;}
        if(!m->steam_online||launch_running(m)||ui_system_blocks_launch(&m->system)){notice(b,UI_NOTICE_BUSY);return 1;}
        pthread_mutex_lock(&b->lock);
        if(b->online_app){pthread_mutex_unlock(&b->lock);notice(b,UI_NOTICE_BUSY);return 1;}
        b->online_app=in->appid;b->online_cmd=in->value;b->online_dirty=0;
        atomic_store(&b->online_cancel,0);atomic_store(&b->online_percent,0);
        ui_secure_wipe(&m->steam_panel,sizeof(m->steam_panel));m->steam_panel.busy=1;m->steam_panel.app=in->appid;
        b->jobs|=JOB_ONLINE;pthread_cond_signal(&b->condition);pthread_mutex_unlock(&b->lock);
        return 0;
    case UI_INTENT_WINDOWS_RESET:   /* "Resetuj Windows…" (confirmed in app_shell) */
        if (!in->appid) { errno = EINVAL; return -1; }
        if (m->windows_reset_feature != UI_FEATURE_READY) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        if (winreset_begin(b, in->appid)) { notice(b, errno == EBUSY ? UI_NOTICE_BUSY : UI_NOTICE_UNAVAILABLE); return 1; }
        return 0;
    /* L2 (docs/STEAM_INSTALL_L2.md): DLC list, one DLC on/off (an update in the queue), "Ścieżka Steam". */
    case UI_INTENT_BRANCH_LIST: case UI_INTENT_BRANCH_PREVIEW: case UI_INTENT_BRANCH_SET:
        if (!game_id_steam_appid(in->appid)) { errno = EINVAL; return -1; }
        if (m->branch_feature != UI_FEATURE_READY) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        if (b->ops.branch_command(b->ops.context, in)) {
            notice(b, errno == ENOTCONN ? UI_NOTICE_OFFLINE : errno == EBUSY ? UI_NOTICE_BUSY : UI_NOTICE_FAILED);
            return 1;
        }
        if (in->kind == UI_INTENT_BRANCH_SET) {
            if (m->branches.installed) notice(b, UI_NOTICE_QUEUED);
            else m->branches.state = BRANCH_SAVING;
        }
        return 0;
    case UI_INTENT_DLC_LIST:
        if (!in->appid) { errno = EINVAL; return -1; }
        if (m->dlc_feature != UI_FEATURE_READY) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        if (b->ops.dlc_query(b->ops.context, in->appid) < 0) { notice(b, errno == ENOTCONN ? UI_NOTICE_OFFLINE : errno == ENOENT ? UI_NOTICE_NOT_INSTALLED : UI_NOTICE_UNAVAILABLE); return 1; }
        return 0;   /* 1 = another query runs: the menu shows the state row until the list comes */
    case UI_INTENT_DLC_SET:
        if (!in->appid || !(in->value & ~UI_DLC_ENABLE)) { errno = EINVAL; return -1; }
        if (m->dlc_feature != UI_FEATURE_READY) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        if (b->ops.dlc_set(b->ops.context, in->appid, in->value & ~UI_DLC_ENABLE, (in->value & UI_DLC_ENABLE) != 0)) {
            notice(b, errno == EBUSY || errno == EAGAIN ? UI_NOTICE_BUSY : errno == ENOENT ? UI_NOTICE_NOT_INSTALLED : UI_NOTICE_FAILED); return 1; }
        notice(b, UI_NOTICE_DLC_QUEUED);
        return 0;
    case UI_INTENT_STEAM_PATH:
        if (!in->appid || in->value > 1) { errno = EINVAL; return -1; }
        if (m->dlc_feature != UI_FEATURE_READY) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        if (b->ops.steam_path_set(b->ops.context, in->appid, (int)in->value)) { notice(b, errno == ENOENT ? UI_NOTICE_NOT_INSTALLED : UI_NOTICE_FAILED); return 1; }
        m->detail.steam_path = (uint8_t)(in->value ? 1 : 2);   /* shown at once; the next detail refresh confirms it */
        notice(b, UI_NOTICE_STEAM_PATH);
        return 0;
    case UI_INTENT_CONFIG: return config_begin(b, in->appid, in->value & 255u, in->value >> 8, NULL);
    case UI_INTENT_PRESET: {   /* L3 (docs/GAME_PRESETS.md): value = UI_PRESET_VALUE(command, row, drive) */
        unsigned cmd = in->value & 0xffu, row = in->value >> 8 & 0xffu, target = in->value >> 16;
        if (!in->appid || !cmd || cmd >= UI_PRESET_CMD_COUNT || cmd == UI_PRESET_CMD_SAVE || cmd == UI_PRESET_CMD_RENAME) { errno = EINVAL; return -1; }
        if (m->preset_feature != UI_FEATURE_READY) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        const UiPresets *p = &m->presets;
        uint32_t id = 0; const char *path = NULL;
        if (cmd == UI_PRESET_CMD_APPLY || cmd == UI_PRESET_CMD_UPDATE || cmd == UI_PRESET_CMD_DELETE || cmd == UI_PRESET_CMD_EXPORT_PRESET) {
            if (p->appid != in->appid || p->state != UI_PRESETS_READY || row >= p->count) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
            id = p->entries[row].id;
        }
        if (cmd == UI_PRESET_CMD_IMPORT) {
            if (p->appid != in->appid || p->files_state != UI_PRESETS_READY || row >= p->file_count) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
            path = p->files[row].path; target = p->files[row].target;
        }
        return preset_begin(b, in->appid, (int)cmd, id, target, NULL, path);
    }
    case UI_INTENT_TILE_REMOVE:   /* "Usuń kafelek" (confirmed in app_shell) */
        if (!in->appid) { errno = EINVAL; return -1; }
        if (m->tile_feature != UI_FEATURE_READY || !b->ops.tile_remove) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        if (tile_begin(b, in->appid, intent_name(b, in->appid), TILE_REMOVE)) { notice(b, errno == EBUSY ? UI_NOTICE_BUSY : UI_NOTICE_UNAVAILABLE); return 1; }
        return 0;
    case UI_INTENT_COVERS_ALL:   /* value 1 start (with the account, at the next sync), 0 interrupt */
        if (m->covers_feature != UI_FEATURE_READY) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        if (!in->value) { b->bulk_request = 0; b->ops.cover_fetch_cancel(b->ops.context); return 0; }
        if (m->cover_bulk.state == UI_BULK_RUNNING) { notice(b, UI_NOTICE_BUSY); return 1; }
        b->bulk_request = 1;
        return 0;
    case UI_INTENT_CACHE_CLEAR:   /* "Wyczyść cache" (confirmed in app_shell) */
        if (m->cache_feature != UI_FEATURE_READY) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        if (b->clear_waiting) { notice(b, UI_NOTICE_BUSY); return 1; }
        errno = 0;
        if (b->ops.cache_clear(b->ops.context)) { notice(b, errno == EBUSY ? UI_NOTICE_BUSY : errno == ENOSYS ? UI_NOTICE_UNAVAILABLE : UI_NOTICE_CACHE_FAILED); return 1; }
        b->clear_waiting = 1; m->cache_clear = UI_CLEAR_RUNNING;
        return 0;
    case UI_INTENT_SYSTEM: {
        if(m->steam_panel.busy){notice(b,UI_NOTICE_BUSY);return 1;}   /* 2026-12-13: Ustawienia "Runtime" / "Aktualizacja aplikacji" (the questions are app_shell's) */
        if (!b->ops.system_command) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        int command = (int)(in->value & 0xffu);
        if (command != UI_SYS_CMD_CANCEL && launch_running(m)) { notice(b, UI_NOTICE_BUSY); return 1; }   /* a game is being started */
        errno = 0;
        if (b->ops.system_command(b->ops.context, in->value)) {
            if (command == UI_SYS_CMD_RUNTIME_AUTO && (errno == EPERM || errno == EBUSY)) return 1;
            notice(b, errno == EBUSY || errno == EPERM ? UI_NOTICE_BUSY : errno == ENOENT || errno == EINVAL ? UI_NOTICE_UNAVAILABLE : UI_NOTICE_FAILED); return 1;
        }
        if (command == UI_SYS_CMD_CHECK) b->system_user_check = 1;
        if(command>=UI_SYS_CMD_VALVE_AUTO)b->valve_loaded=b->valve_started=1;
        b->ops.system_status(b->ops.context, &m->system);   /* the row shows the job at once; its end is seen by system_poll */
        b->system_up_seen = m->system.up_state;
        /* 1.4.3 review: a new runtime job - the last one's end leaves the top bar (its own end comes by rt_end_seq, even a fast one) */
        if (command == UI_SYS_CMD_RUNTIME || command == UI_SYS_CMD_REPAIR) { m->system_rt_ended = UI_RT_ENDED_NONE; notice(b, UI_NOTICE_STARTED); }
        return 0;
    }
    case UI_INTENT_DATA_SCAN: case UI_INTENT_DATA_CLEAN: {   /* docs/GAME_DATA_CLEANUP.md (both confirmed in app_shell) */
        if (m->data_feature != UI_FEATURE_READY) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        int scan = in->kind == UI_INTENT_DATA_SCAN, state = m->data_clean.state;
        if (state == UI_DATA_SCANNING || state == UI_DATA_CLEANING) { notice(b, UI_NOTICE_BUSY); return 1; }
        if (!scan && (state != UI_DATA_READY || !m->data_clean.games)) { notice(b, UI_NOTICE_DATA_EMPTY); return 1; }
        errno = 0;
        if (scan ? b->ops.data_scan(b->ops.context) : b->ops.data_clean(b->ops.context)) {
            notice(b, errno == EBUSY ? UI_NOTICE_BUSY : errno == ENOENT ? UI_NOTICE_DATA_EMPTY : UI_NOTICE_FAILED); return 1;
        }
        if (scan) { memset(&m->data_clean, 0, sizeof(m->data_clean)); m->data_clean.state = UI_DATA_SCANNING; }
        else { b->data_waiting = 1; m->data_clean.state = UI_DATA_CLEANING; m->data_clean.done = m->data_clean.failed = 0; m->data_clean.freed = 0; }
        return 0;
    }
    case UI_INTENT_UNINSTALL:   /* value UI_REMOVE_PURGE: "Usuń grę i dane" */
        if (in->value & ~UI_REMOVE_PURGE) { errno = EINVAL; return -1; }
        break;
    case UI_INTENT_REFRESH_TARGETS:
        /* Own probe on the worker now; the download manager re-probes too (hot-plug). */
        b->storage_at = 0;
        if (b->ops.action) (void)b->ops.action(b->ops.context, in, "");
        notice(b, UI_NOTICE_REFRESHING);
        return 0;
    case UI_INTENT_OFFLINE_INSTALL: case UI_INTENT_INSTALL: case UI_INTENT_MOVE: case UI_INTENT_LOCAL_COPY: case UI_INTENT_LOCAL_MOVE: {
        /* GOG games: no installs before part B (UI_GOG_INSTALL_READY, docs/GOG.md). */
        if (!UI_GOG_INSTALL_READY && in->kind == UI_INTENT_INSTALL && GAME_ID_PROVIDER(in->appid) == PROVIDER_GOG) { notice(b, UI_NOTICE_GOG_SOON); return 1; }
        int moving = in->kind != UI_INTENT_INSTALL && in->kind != UI_INTENT_OFFLINE_INSTALL;
        if ((in->kind == UI_INTENT_LOCAL_COPY || in->kind == UI_INTENT_LOCAL_MOVE) && GAME_ID_PROVIDER(in->appid) != PROVIDER_LOCAL) { errno = EINVAL; return -1; }
        const StorageTarget *t = b->targets_valid ? storage_targets_find(&b->targets, in->value) : NULL;
        if (!t || t->status != STORAGE_STATUS_READY) { notice(b, UI_NOTICE_NO_TARGET); return 1; }
        uint64_t need = m->detail.game.appid != in->appid ? 0 : moving ? m->detail.size_on_disk : m->detail.required_bytes;
        if (need && storage_target_usable(t) < need + INSTALL_SPACE_RESERVE) { notice(b, UI_NOTICE_NO_SPACE); return 1; }
        if (moving && m->detail.game.appid == in->appid && m->detail.target_id == in->value) { notice(b, UI_NOTICE_SAME_TARGET); return 1; }
        break;
    }
    case UI_INTENT_LOCAL_DELETE: case UI_INTENT_META_PICK: case UI_INTENT_META_UNMATCH: case UI_INTENT_META_CLOSE:
        if (GAME_ID_PROVIDER(in->appid) != PROVIDER_LOCAL || (in->kind == UI_INTENT_LOCAL_DELETE && (in->value & ~UI_REMOVE_PURGE))) { errno = EINVAL; return -1; }
        if (in->kind != UI_INTENT_LOCAL_DELETE && m->meta_feature != UI_FEATURE_READY) { if (in->kind != UI_INTENT_META_CLOSE) notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        break;
    default:
        break;
    }
    errno = 0;
    const char *name = intent_name(b, in->appid);
    int rc = b->ops.action ? b->ops.action(b->ops.context, in, name) : (errno = ENOSYS, -1);
    if (rc) {
        int e = errno;
        notice(b, e == ENOSYS ? UI_NOTICE_UNAVAILABLE : e == EEXIST || e == EBUSY ? UI_NOTICE_BUSY :
                  e == ENODEV ? UI_NOTICE_NO_TARGET : UI_NOTICE_FAILED);
        return 1;
    }
    switch (in->kind) {
    case UI_INTENT_LOCAL_COPY: case UI_INTENT_LOCAL_MOVE: case UI_INTENT_LOCAL_DELETE: notice(b, UI_NOTICE_LOCAL_QUEUED); break;
    case UI_INTENT_PAUSE: notice(b, UI_NOTICE_PAUSED); break;
    case UI_INTENT_RESUME: notice(b, UI_NOTICE_RESUMED); break;
    case UI_INTENT_CANCEL: notice(b, UI_NOTICE_CANCELLED); break;
    case UI_INTENT_OFFLINE_INSTALL: case UI_INTENT_INSTALL: case UI_INTENT_UPDATE: case UI_INTENT_VERIFY: case UI_INTENT_MOVE: case UI_INTENT_UNINSTALL:
    case UI_INTENT_UPDATES_ENQUEUE:
        notice(b, UI_NOTICE_QUEUED); break;
    case UI_INTENT_UPDATES_CHECK: case UI_INTENT_UPDATES_CANCEL: case UI_INTENT_UPDATES_TOGGLE:
    case UI_INTENT_CDN_SELECT: case UI_INTENT_CDN_TEST: break;
    default: notice(b, UI_NOTICE_STARTED); break;
    }
    if (in->kind == UI_INTENT_INSTALL || in->kind == UI_INTENT_UNINSTALL || in->kind == UI_INTENT_MOVE) b->storage_at = 0;
    return 0;
}
void ui_bridge_notice(UiBridge *b, int code, uint64_t now)
{
    if (!b || code <= UI_NOTICE_NONE || code >= UI_NOTICE_COUNT) return;
    b->now = now; b->sync_forced = 1;
    notice(b, code);
}

void ui_bridge_view_changed(UiBridge *b) { if (b) { b->find_stale = 1; b->sync_forced = 1; } }
int ui_bridge_find(UiBridge *b, uint32_t appid)
{
    /* Right after a tab or sort change the lists still hold the old view. */
    if (!b || !appid || b->find_stale) return -1;
    if (local_tab(b->model.tab)) {
        for (uint32_t i = 0; i < b->local_count; ++i) if (b->local[i].appid == appid) return (int)i;
        return -1;
    }
    for (uint32_t i = 0; i < b->model.window_count; ++i) if (b->model.window[i].appid == appid) return (int)(b->model.window_first + i);
    return b->ops.catalog_find ? b->ops.catalog_find(b->ops.context, appid) : -1;
}

/* Name key of entry i (cached in chunks of UI_WINDOW_MAX rows). */
static int jump_key(UiBridge *b, uint32_t i, uint32_t *key)
{
    if (local_tab(b->model.tab)) { if (i >= b->local_count) return -1; *key = ui_bridge_letter(b->local[i].name); return 0; }
    uint64_t k = b->catalog_key ^ (uint64_t)(unsigned)b->model.tab;
    if (b->jump_key != k || i < b->jump_first || i >= b->jump_first + b->jump_count) {
        uint32_t first = i - i % UI_WINDOW_MAX, total = 0;
        int got = b->ops.catalog_window(b->ops.context, first, UI_WINDOW_MAX, b->rows, &total);
        if (got <= 0) { b->jump_key = 0; return -1; }
        b->jump_first = first; b->jump_count = (uint32_t)got; b->jump_key = k;
        if (i >= first + (uint32_t)got) return -1;
    }
    *key = ui_bridge_letter(b->rows[i - b->jump_first].name);
    return 0;
}
uint32_t ui_bridge_jump(UiBridge *b, uint32_t from, int direction, uint32_t page)
{
    if (!b) return from;
    uint32_t total = b->model.total;
    if (!total) return 0;
    if (from >= total) from = total - 1;
    int by_name = b->model.sort == SORT_NAME_ASC || b->model.sort == SORT_NAME_DESC;
    if (!by_name) {
        if (!page) page = 1;
        if (direction < 0) return from > page ? from - page : 0;
        return total - 1 - from > page ? from + page : total - 1;
    }
    uint32_t k0, k;
    if (jump_key(b, from, &k0)) return from;
    if (direction > 0) {
        for (uint32_t i = from + 1; i < total; ++i) { if (jump_key(b, i, &k)) return from; if (k != k0) return i; }
        return total - 1;
    }
    uint32_t i = from;
    while (i && !jump_key(b, i - 1, &k) && k == k0) --i;
    if (i < from || !i) return i;
    uint32_t k1;
    if (jump_key(b, i - 1, &k1)) return i;
    --i;
    while (i && !jump_key(b, i - 1, &k) && k == k1) --i;
    return i;
}

/* ---------- covers ---------- */
unsigned ui_bridge_cover_slots(void)
{
    size_t bytes = memory_share((size_t)UI_COVER_SLOTS_MIN * COVER_PIXELS * 4u, 2u, 7u, UI_COVER_BYTES_MAX);
    size_t slots = bytes / ((size_t)COVER_PIXELS * 4u);
    return slots < UI_COVER_SLOTS_MIN ? UI_COVER_SLOTS_MIN : slots > UI_COVER_SLOTS ? UI_COVER_SLOTS : (unsigned)slots;
}
static CoverSlot *slot_find(UiBridge *b, uint32_t appid)
{
    for (unsigned i = 0; i < UI_COVER_SLOTS; ++i) if (b->slots[i].appid == appid && appid) return &b->slots[i];
    return NULL;
}
static void slot_clear(CoverSlot *s) { memory_free(s->pixels); memset(s, 0, sizeof(*s)); }
/* A slot for appid at wish-list position rank: free, else the least recently used unwanted one, else the wanted one
 * furthest down the list behind rank (the visible rows outrank the prefetched pages). */
static CoverSlot *slot_take(UiBridge *b, uint32_t appid, int rank)
{
    CoverSlot *s = slot_find(b, appid);
    if (s) return s;
    CoverSlot *victim = NULL;
    unsigned used = 0;
    for (unsigned i = 0; i < UI_COVER_SLOTS; ++i) if (b->slots[i].appid) ++used;
    for (unsigned i = 0; i < UI_COVER_SLOTS; ++i) {
        CoverSlot *c = &b->slots[i];
        if (!c->appid) { if (used < b->slot_limit) return c; continue; }
        if (!c->wanted && (!victim || victim->wanted || c->used < victim->used)) victim = c;
        else if (c->wanted && rank && c->wanted > rank && (!victim || (victim->wanted && c->wanted > victim->wanted))) victim = c;
    }
    if (!victim) return NULL;
    slot_clear(victim); ++b->stats.evictions;
    return victim;
}
void ui_bridge_cover_limit(UiBridge *b, unsigned slots)
{
    if (!b) return;
    b->slot_limit = slots > UI_COVER_SLOTS ? UI_COVER_SLOTS : slots;
    unsigned used = 0;
    for (unsigned i = 0; i < UI_COVER_SLOTS; ++i) if (b->slots[i].appid) ++used;
    while (used > b->slot_limit) {
        CoverSlot *victim = NULL;
        for (unsigned i = 0; i < UI_COVER_SLOTS; ++i) if (b->slots[i].appid && (!victim || b->slots[i].used < victim->used)) victim = &b->slots[i];
        slot_clear(victim); --used; ++b->stats.evictions;
    }
}
/* Parallel fetchers (network_cover_prefetch): the wanted covers without a slot (or with an unavailable one due again),
 * priority first, at most UI_PREFETCH_MAX and the slots that can hold them; handed over when the list changes. */
static void covers_prefetch(UiBridge *b, const NetworkStatus *n, const uint32_t *appids, unsigned count)
{
    if (!b->ops.cover_prefetch) return;
    uint32_t list[UI_PREFETCH_MAX];
    unsigned k = 0;
    for (unsigned i = 0; i < count && i < b->slot_limit && k < UI_PREFETCH_MAX; ++i) {
        const CoverSlot *s = appids[i] ? slot_find(b, appids[i]) : NULL;
        if (!appids[i] || (s && (s->state == COVER_READY || b->now < s->until))) continue;
        list[k++] = appids[i];
    }
    uint64_t key = fnv(fnv(FNV_SEED, &k, sizeof(k)), list, sizeof(uint32_t) * k) | 1u;
    if (key == b->prefetch_key) return;
    b->prefetch_key = key;
    b->ops.cover_prefetch(b->ops.context, n, list, k);
}
/* Every decoded cover goes (owner change, "Wyczyść cache"): the screens ask again. */
static void large_clear(LargeSlot *s);
static void covers_clear(UiBridge *b)
{
    for (unsigned i = 0; i < UI_COVER_SLOTS; ++i) slot_clear(&b->slots[i]);
    for (unsigned i = 0; i < UI_LARGE_SLOTS; ++i) large_clear(&b->large[i]);
    b->want = 0; b->large_want = 0; b->prefetch_key = 0;
}
void ui_bridge_covers(UiBridge *b, const NetworkStatus *n, const uint32_t *appids, unsigned count, uint64_t now)
{
    if (!b || !n) return;
    b->now = now;
    /* Covers are public images on the disk (docs/GAME_COVERS.md "Okładki na dysku"): asked for whatever the accounts (a
     * signed-out platform's installed games keep theirs); the slots still start over when the shown library changes. */
    const char *owner = network_library_owner(n);   /* 7: offline, saved session; other providers only (item 15) */
    if (strcmp(owner, b->cover_owner)) {
        for (unsigned i = 0; i < UI_COVER_SLOTS; ++i) slot_clear(&b->slots[i]);
        snprintf(b->cover_owner, sizeof(b->cover_owner), "%s", owner);
        b->want = 0; b->prefetch_key = 0;
    }
    if (!appids) count = 0;
    if (count > UI_COVER_WANT_MAX) count = UI_COVER_WANT_MAX;
    covers_prefetch(b, n, appids, count);
    for (unsigned i = 0; i < UI_COVER_SLOTS; ++i) b->slots[i].wanted = 0;
    uint32_t target = 0;
    /* Only the first slot_limit entries are fetched: a longer wish list (prefetch pages at a small budget) would
     * otherwise pin b->want on a cover no slot can hold, starving the large-cover prefetch. */
    for (unsigned i = 0; i < count; ++i) {
        uint32_t a = appids[i];
        if (!a) continue;
        CoverSlot *s = slot_find(b, a);
        int storable = i < b->slot_limit;
        if (s) { if (!s->wanted) s->wanted = (int)i + 1; s->used = ++b->cover_clock; if (s->state == COVER_UNAVAILABLE && now >= s->until && !target && storable) target = a; }
        else if (!target && storable) target = a;
    }
    int want_listed = 0, want_rank = 0;
    for (unsigned i = 0; i < count && i < b->slot_limit; ++i) want_listed |= appids[i] == b->want && b->want;
    if (target && target != b->want) { b->want = target; b->want_at = now; ++b->stats.switches; }
    else if (!target && !want_listed) b->want = 0;
    for (unsigned i = 0; b->want && i < count && i < b->slot_limit && !want_rank; ++i) if (appids[i] == b->want) want_rank = (int)i + 1;
    b->ops.cover_request(b->ops.context, n, b->want);
    b->ops.cover_view(b->ops.context, b->view);
    if (!b->want || b->view->appid != b->want) return;
    CoverSlot *s = slot_find(b, b->want);
    if (b->view->state == COVER_READY && !(s && s->state == COVER_READY)) {
        s = slot_take(b, b->want, want_rank);
        if (!s) return;
        if (!s->pixels) s->pixels = memory_alloc(sizeof(uint32_t) * COVER_PIXELS);
        if (!s->pixels) { memset(s, 0, sizeof(*s)); return; }
        memcpy(s->pixels, b->view->pixels, sizeof(uint32_t) * COVER_PIXELS);
        s->appid = b->want; s->state = COVER_READY; s->wanted = want_rank ? want_rank : 1; s->used = ++b->cover_clock;
        if (++b->texture_counter > 0xfffffu) b->texture_counter = 1;
        s->texture = UI_COVER_TEXTURE_BASE + b->texture_counter;
        ++b->stats.fetched;
    } else if (b->view->state == COVER_UNAVAILABLE || (b->view->state != COVER_READY && now - b->want_at >= UI_COVER_TIMEOUT_MS)) {
        if (s && s->state == COVER_UNAVAILABLE && s->until > now) return;
        s = slot_take(b, b->want, want_rank);
        if (!s) return;
        memory_free(s->pixels);
        memset(s, 0, sizeof(*s));
        s->appid = b->want; s->state = COVER_UNAVAILABLE; s->until = now + UI_COVER_RETRY_MS; s->wanted = want_rank ? want_rank : 1; s->used = ++b->cover_clock;
        ++b->stats.unavailable;
    }
}
int ui_bridge_cover(const UiBridge *b, uint32_t appid, uint32_t *texture)
{
    if (texture) *texture = 0;
    if (!b || !appid) return COVER_NONE;
    for (unsigned i = 0; i < UI_COVER_SLOTS; ++i) if (b->slots[i].appid == appid) {
        if (b->slots[i].state == COVER_READY && texture) *texture = b->slots[i].texture;
        return (int)b->slots[i].state;
    }
    return appid == b->want ? COVER_LOADING : COVER_NONE;
}
/* ---------- custom covers (picker, apply) and the SteamGridDB key ---------- */
static void pick_textures_free(UiBridge *b)
{
    for (unsigned i = 0; i < UI_PICK_COVERS; ++i) { memory_free(b->pick_pixels[i]); b->pick_pixels[i] = NULL; b->pick_textures[i] = 0; }
}
static void large_clear_appid(UiBridge *b, uint32_t appid);
/* Once per frame: the picker's state and previews, a finished apply (notice), a changed cover (the slots of
 * that game are dropped: the next frame asks for the new thumbnail and large covers). */
static void custom_covers_poll(UiBridge *b, const NetworkStatus *n)
{
    UiModel *m = &b->model;
    UiCoverPick *p = &m->cover_pick;
    m->cover_feature = b->ops.cover_pick && b->ops.cover_pick_status && b->ops.cover_apply ? UI_FEATURE_READY : UI_FEATURE_MISSING;
    /* The picker lists candidates on the network: the game's provider must be online (Steam 3, Epic signed in). */
    /* An offline provider: the picker says so (failed) instead of waiting for a listing that never starts (2026-10-29: a
     * local game's picker spun forever - provider_online was 0 for "local"). */
    if (b->pick_appid && !artwork_online(b, n, b->pick_appid)) { b->pick_refused = b->pick_appid; b->pick_appid = 0; pick_textures_free(b); }
    if (b->ops.cover_pick) b->ops.cover_pick(b->ops.context, n, b->pick_appid);
    /* "Szukaj inną nazwą…" typed this frame: the images worker lists that game again with the name. */
    if (b->pick_query_pending) {
        b->pick_query_pending = 0;
        if (b->pick_query_appid != b->pick_appid || !b->ops.cover_pick_query || b->ops.cover_pick_query(b->ops.context, b->pick_query_appid, b->pick_query))
            notice(b, UI_NOTICE_UNAVAILABLE);
    }
    /* "Okładki SteamGridDB dla GOG i Epic": the images worker follows the saved setting; a change drops the decoded
     * covers here too (GOG/Epic ones come back as the SteamGridDB grid or the provider's cover). */
    if (b->ops.cover_sgdb_auto && b->prefs.state != UI_PREFS_LOADING) {
        int want = b->prefs.sgdb_covers != 0;
        if (want != b->sgdb_auto_applied) { b->ops.cover_sgdb_auto(b->ops.context, want); b->sgdb_auto_applied = want; covers_clear(b); }
    }
    uint8_t apply = p->apply;
    memset(p, 0, sizeof(*p));
    p->apply = b->pick_appid ? apply : UI_APPLY_NONE;
    if (b->pick_appid && b->pick_query_appid == b->pick_appid) memcpy(p->query, b->pick_query, sizeof(p->query));
    if (b->pick_appid && b->ops.cover_pick_status) {
        NetworkPickStatus st;
        b->ops.cover_pick_status(b->ops.context, &st);
        p->appid = b->pick_appid;
        if (st.appid == b->pick_appid) {
            p->state = (uint8_t)(st.state == NET_PICK_LISTING ? UI_PICK_LISTING : st.state == NET_PICK_READY ? UI_PICK_READY :
                                 st.state == NET_PICK_FAILED ? UI_PICK_FAILED : UI_PICK_NONE);
            p->sgdb = (uint8_t)(st.sgdb <= NET_SGDB_RATE ? st.sgdb : UI_SGDB_ERROR);
            p->custom = st.custom; p->sgdb_search = st.sgdb_search;
            memcpy(p->sgdb_title, st.sgdb_title, sizeof(p->sgdb_title)); p->sgdb_title[sizeof(p->sgdb_title) - 1] = 0;
            p->count = st.count < UI_PICK_COVERS ? st.count : UI_PICK_COVERS;
            for (unsigned i = 0; i < p->count; ++i) {
                UiCoverCandidate *c = &p->items[i];
                c->kind = st.items[i].kind < UI_PICK_KIND_COUNT ? st.items[i].kind : UI_PICK_KIND_SGDB;
                c->state = st.items[i].state; c->chosen = st.items[i].chosen; c->width = st.items[i].width; c->height = st.items[i].height;
                if (c->state == COVER_READY && !b->pick_pixels[i] && b->ops.cover_pick_pixels) {
                    uint32_t *px = memory_alloc(sizeof(uint32_t) * COVER_PIXELS);
                    if (px && !b->ops.cover_pick_pixels(b->ops.context, i, px)) {
                        b->pick_pixels[i] = px; px = NULL;
                        if (++b->texture_counter > 0xfffffu) b->texture_counter = 1;
                        b->pick_textures[i] = UI_COVER_TEXTURE_BASE + b->texture_counter;
                    }
                    memory_free(px);
                }
                c->texture = c->state == COVER_READY ? b->pick_textures[i] : 0;
            }
        } else p->state = UI_PICK_LISTING;
    } else if (b->pick_refused) { p->appid = b->pick_refused; p->state = UI_PICK_FAILED; }
    /* A choice made this frame (intent): handed to the images worker with the account it belongs to. */
    if (b->apply_request) {
        b->apply_request = 0;
        int signed_in = artwork_online(b, n, b->apply_appid);
        if (!signed_in || !b->ops.cover_apply || b->ops.cover_apply(b->ops.context, n, b->apply_appid, b->apply_index)) {
            int busy = signed_in && errno == EBUSY;
            b->apply_waiting = 0; if (b->pick_appid == b->apply_appid) p->apply = UI_APPLY_FAILED;
            notice(b, busy ? UI_NOTICE_BUSY : !signed_in ? UI_NOTICE_OFFLINE : UI_NOTICE_COVER_FAILED);
        }
    }
    /* The last apply: notice once, and every changed cover drops its slots (also one changed elsewhere). */
    if (b->ops.cover_apply_state) {
        uint32_t appid = 0, epoch = 0, changed = 0;
        int state = b->ops.cover_apply_state(b->ops.context, &appid, &epoch, &changed);
        if (b->apply_waiting && !b->apply_request && appid == b->apply_appid && (state == NET_APPLY_DONE || state == NET_APPLY_FAILED)) {
            int restore = b->apply_waiting == 2;
            b->apply_waiting = 0;
            if (b->pick_appid == appid) p->apply = state == NET_APPLY_DONE ? UI_APPLY_DONE : UI_APPLY_FAILED;
            notice(b, state == NET_APPLY_FAILED ? UI_NOTICE_COVER_FAILED : restore ? UI_NOTICE_COVER_RESTORED : UI_NOTICE_COVER_SAVED);
        }
        if (b->apply_waiting && b->pick_appid == b->apply_appid) p->apply = UI_APPLY_RUNNING;
        if (b->cover_epoch_known && epoch != b->cover_epoch && changed) {
            CoverSlot *s = slot_find(b, changed);
            if (s) slot_clear(s);
            large_clear_appid(b, changed);
            if (b->want == changed) b->want = 0;
        }
        b->cover_epoch = epoch; b->cover_epoch_known = 1;
    }
}
static void sgdb_poll(UiBridge *b)
{
    UiModel *m = &b->model;
    int state_done = 0, state = 1, save_done = 0, save = 0, remove_done = 0, removed = 0;
    if (b->thread_started) {
        pthread_mutex_lock(&b->lock);
        if (b->sgdb_state_done) { state_done = 1; state = b->sgdb_state_rc; b->sgdb_state_done = 0; }
        if (b->sgdb_save_done) { save_done = 1; save = b->sgdb_save_rc; b->sgdb_save_done = 0; }
        if (b->sgdb_remove_done) { remove_done = 1; removed = b->sgdb_remove_rc; b->sgdb_remove_done = 0; }
        pthread_mutex_unlock(&b->lock);
    }
    if (save_done) notice(b, save ? UI_NOTICE_SGDB_FAILED : UI_NOTICE_SGDB_SAVED);
    if (remove_done) notice(b, removed ? UI_NOTICE_FAILED : UI_NOTICE_SGDB_REMOVED);
    if (state_done) {
        b->sgdb_busy = 0;
        m->sgdb_key = (uint8_t)(state == 0 ? UI_SGDB_KEY_SAVED : state == 1 ? UI_SGDB_KEY_NONE : UI_SGDB_KEY_UNKNOWN);
    } else if (b->sgdb_busy) m->sgdb_key = UI_SGDB_KEY_BUSY;
    else if (!b->ops.sgdb_key_state) m->sgdb_key = UI_SGDB_KEY_UNKNOWN;
}
/* Picker and choices: applied to the images worker at the next ui_bridge_sync (it has the account). */
static int cover_intent(UiBridge *b, const UiIntent *in)
{
    UiModel *m = &b->model;
    switch (in->kind) {
    case UI_INTENT_COVER_OPEN:
        if (m->cover_feature != UI_FEATURE_READY || !in->appid) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        if (b->pick_appid != in->appid) { pick_textures_free(b); b->pick_appid = in->appid; memset(&m->cover_pick, 0, sizeof(m->cover_pick)); }
        b->pick_refused = 0;
        /* The candidates come from the network: offline (Steam 7, Epic/GOG reconnecting) the picker stays empty - say why.
         * Local games need no account (folder cover.*, public Steam CDN). */
        if (GAME_ID_PROVIDER(in->appid) != PROVIDER_LOCAL &&
            (GAME_ID_IS_STEAM(in->appid) ? !m->online : GAME_ID_PROVIDER(in->appid) == PROVIDER_GOG ?
             !(m->gog.feature == UI_FEATURE_READY && m->gog.state == UI_EPIC_SIGNED_IN) : !(m->epic.feature == UI_FEATURE_READY && m->epic.state == UI_EPIC_SIGNED_IN)))
            notice(b, UI_NOTICE_OFFLINE);
        return 0;
    case UI_INTENT_COVER_CLOSE:
        b->pick_appid = 0; b->pick_refused = 0; pick_textures_free(b);
        return 0;
    case UI_INTENT_COVER_SET:
        if (m->cover_feature != UI_FEATURE_READY || !in->appid) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        if (b->apply_waiting) { notice(b, UI_NOTICE_BUSY); return 1; }
        if (in->value != UI_COVER_RESTORE && (in->appid != b->pick_appid || in->value >= m->cover_pick.count ||
                                              m->cover_pick.items[in->value].state != COVER_READY)) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        b->apply_appid = in->appid; b->apply_index = in->value; b->apply_request = 1; b->apply_waiting = in->value == UI_COVER_RESTORE ? 2 : 1;
        if (b->pick_appid == in->appid) m->cover_pick.apply = UI_APPLY_RUNNING;
        return 0;
    default: /* UI_INTENT_SGDB_REMOVE */
        if (!b->ops.sgdb_key_remove || !b->thread_started) { notice(b, UI_NOTICE_UNAVAILABLE); return 1; }
        pthread_mutex_lock(&b->lock); b->jobs |= JOB_SGDB_REMOVE; pthread_cond_signal(&b->condition); pthread_mutex_unlock(&b->lock);
        b->sgdb_busy = 1; m->sgdb_key = UI_SGDB_KEY_BUSY;
        return 0;
    }
}
/* ---------- high-resolution covers ---------- */
/* Size of a large kind (cover_image.h macros; no link dependency on the decoder). */
static int large_size(int kind, unsigned *w, unsigned *h)
{
    switch (kind) {
    case COVER_KIND_DETAIL: *w = COVER_DETAIL_WIDTH; *h = COVER_DETAIL_HEIGHT; return 0;
    case COVER_KIND_CAROUSEL: *w = COVER_CAROUSEL_WIDTH; *h = COVER_CAROUSEL_HEIGHT; return 0;
    case COVER_KIND_HERO: *w = COVER_HERO_WIDTH; *h = COVER_HERO_HEIGHT; return 0;
    default: *w = *h = 0; return -1;
    }
}
static LargeSlot *large_find(UiBridge *b, uint32_t appid, int kind)
{
    for (unsigned i = 0; i < UI_LARGE_SLOTS; ++i) if (b->large[i].appid == appid && b->large[i].kind == kind && appid) return &b->large[i];
    return NULL;
}
static void large_clear(LargeSlot *s) { memory_free(s->pixels); memset(s, 0, sizeof(*s)); }
static void large_clear_appid(UiBridge *b, uint32_t appid)
{
    for (unsigned i = 0; i < UI_LARGE_SLOTS; ++i) if (b->large[i].appid == appid) large_clear(&b->large[i]);
    if (b->large_want == appid) b->large_want = 0;
}
static size_t large_bytes(const UiBridge *b)
{
    size_t n = 0;
    for (unsigned i = 0; i < UI_LARGE_SLOTS; ++i) if (b->large[i].pixels) n += (size_t)b->large[i].width * b->large[i].height * 4u;
    return n;
}
/* Byte cap of the large covers: smaller while the download manager works (its chunk pipelines need the room). */
static size_t large_cap(const UiBridge *b)
{
    for (uint32_t i = 0; i < b->model.download_count && i < UI_DOWNLOAD_MAX; ++i)
        if (b->model.downloads[i].active) return UI_LARGE_BYTES_DOWNLOADING;
    return UI_LARGE_BYTES;
}
/* 1 when bytes more fit: free bytes plus everything evictable (not wanted this frame) and a slot. */
static int large_room(const UiBridge *b, size_t bytes)
{
    size_t kept = 0; unsigned slots = 0;
    for (unsigned i = 0; i < UI_LARGE_SLOTS; ++i) {
        const LargeSlot *c = &b->large[i];
        if (!c->appid || !c->wanted) ++slots;
        else if (c->pixels) kept += (size_t)c->width * c->height * 4u;
    }
    return slots && kept + bytes <= large_cap(b);
}
/* A slot for (appid, kind) with room for bytes more: unused slots first, then the least recently used
 * one nobody wants this frame; NULL when everything is wanted. */
static LargeSlot *large_take_slot(UiBridge *b, uint32_t appid, int kind, size_t bytes)
{
    LargeSlot *s = large_find(b, appid, kind);
    if (s) large_clear(s);
    for (;;) {
        LargeSlot *free_slot = NULL, *victim = NULL;
        for (unsigned i = 0; i < UI_LARGE_SLOTS; ++i) {
            LargeSlot *c = &b->large[i];
            if (!c->appid) { if (!free_slot) free_slot = c; continue; }
            if (!c->wanted && (!victim || c->used < victim->used)) victim = c;
        }
        if (free_slot && large_bytes(b) + bytes <= large_cap(b)) return free_slot;
        if (!victim) return NULL;
        large_clear(victim); ++b->stats.large_evictions;
    }
}
void ui_bridge_large_covers(UiBridge *b, const NetworkStatus *n, const UiLargeWant *wants, unsigned count, uint64_t now)
{
    if (!b || !n) return;
    const char *owner = network_library_owner(n);   /* 7: offline, saved session; other providers only (item 15) */
    if (strcmp(owner, b->large_owner)) {
        for (unsigned i = 0; i < UI_LARGE_SLOTS; ++i) large_clear(&b->large[i]);
        snprintf(b->large_owner, sizeof(b->large_owner), "%s", owner);
        b->large_want = 0;
    }
    if (!wants) count = 0;
    if (count > UI_LARGE_WANT_MAX) count = UI_LARGE_WANT_MAX;
    for (unsigned i = 0; i < UI_LARGE_SLOTS; ++i) b->large[i].wanted = 0;
    uint32_t target = 0; int kind = 0;
    for (unsigned i = 0; i < count; ++i) {
        unsigned w = 0, h = 0;
        if (!wants[i].appid || large_size(wants[i].kind, &w, &h)) continue;
        LargeSlot *s = large_find(b, wants[i].appid, wants[i].kind);
        if (s) {
            s->wanted = 1; s->used = ++b->cover_clock;
            if (s->state == COVER_READY || now < s->until) continue;
            large_clear(s);
        }
        /* Fetched only when it can be kept (cap, wanted covers stay): never a buffer thrown away on arrival. */
        if (!target && large_room(b, (size_t)w * h * 4u)) { target = wants[i].appid; kind = wants[i].kind; }
    }
    /* Over the cap (downloads started): drop covers nobody wants this frame. */
    for (unsigned i = 0; i < UI_LARGE_SLOTS && large_bytes(b) > large_cap(b); ++i) {
        LargeSlot *victim = NULL;
        for (unsigned k = 0; k < UI_LARGE_SLOTS; ++k)
            if (b->large[k].pixels && !b->large[k].wanted && (!victim || b->large[k].used < victim->used)) victim = &b->large[k];
        if (!victim) break;
        large_clear(victim); ++b->stats.large_evictions;
    }
    if (!b->ops.large_request || !b->ops.large_take) return;
    /* The images worker has one job slot: a thumbnail still on its way goes first. */
    const CoverSlot *thumb = b->want ? slot_find(b, b->want) : NULL;
    if (b->want && !(thumb && (thumb->state == COVER_READY || thumb->state == COVER_UNAVAILABLE))) target = 0;
    if (target != b->large_want || kind != b->large_kind) { b->large_want = target; b->large_kind = (uint8_t)kind; b->large_since = now; }
    b->ops.large_request(b->ops.context, n, target, kind);
    if (!target) return;
    uint32_t *pixels = NULL; unsigned width = 0, height = 0, w = 0, h = 0;
    int state = b->ops.large_take(b->ops.context, target, kind, &pixels, &width, &height);
    (void)large_size(kind, &w, &h);
    if (state == COVER_READY && pixels && width == w && height == h) {
        LargeSlot *s = large_take_slot(b, target, kind, (size_t)w * h * 4u);
        if (!s) { memory_free(pixels); return; }
        if (++b->texture_counter > 0xfffffu) b->texture_counter = 1;
        *s = (LargeSlot){target, UI_COVER_TEXTURE_BASE + b->texture_counter, ++b->cover_clock, COVER_READY, 0, pixels, w, h, (uint8_t)kind, 1};
        ++b->stats.large_fetched;
        return;
    }
    memory_free(pixels);
    if (state == COVER_READY || state == COVER_UNAVAILABLE || now - b->large_since >= UI_LARGE_TIMEOUT_MS) {
        /* Unavailable (or no answer): the thumbnail stays on screen, asked again after UI_COVER_RETRY_MS. */
        LargeSlot *s = large_take_slot(b, target, kind, 0);
        if (s) *s = (LargeSlot){target, 0, ++b->cover_clock, COVER_UNAVAILABLE, now + UI_COVER_RETRY_MS, NULL, 0, 0, (uint8_t)kind, 1};
        ++b->stats.large_unavailable;
        b->large_want = 0;
    }
}
int ui_bridge_large_cover(const UiBridge *b, uint32_t appid, int kind, uint32_t *texture)
{
    if (texture) *texture = 0;
    if (!b || !appid) return COVER_NONE;
    for (unsigned i = 0; i < UI_LARGE_SLOTS; ++i) if (b->large[i].appid == appid && b->large[i].kind == kind) {
        if (b->large[i].state == COVER_READY && texture) *texture = b->large[i].texture;
        return (int)b->large[i].state;
    }
    return appid == b->large_want && kind == b->large_kind ? COVER_LOADING : COVER_NONE;
}
int ui_bridge_texture(void *context, uint32_t texture, DlTexture *out)
{
    const UiBridge *b = context;
    if (!b || !out || !texture) return -1;
    for (unsigned i = 0; i < UI_LARGE_SLOTS; ++i) {
        const LargeSlot *s = &b->large[i];
        if (s->texture == texture && s->state == COVER_READY && s->pixels) {
            out->pixels = s->pixels; out->width = s->width; out->height = s->height;
            out->stride = s->width * 4u; out->format = DL_TEXTURE_XRGB32;
            return 0;
        }
    }
    for (unsigned i = 0; i < UI_PICK_COVERS; ++i) if (b->pick_textures[i] == texture && b->pick_pixels[i]) {
        out->pixels = b->pick_pixels[i]; out->width = COVER_WIDTH; out->height = COVER_HEIGHT;
        out->stride = COVER_WIDTH * 4u; out->format = DL_TEXTURE_XRGB32;
        return 0;
    }
    for (unsigned i = 0; i < UI_COVER_SLOTS; ++i) {
        const CoverSlot *s = &b->slots[i];
        if (s->texture == texture && s->state == COVER_READY && s->pixels) {
            out->pixels = s->pixels; out->width = COVER_WIDTH; out->height = COVER_HEIGHT;
            out->stride = COVER_WIDTH * 4u; out->format = DL_TEXTURE_XRGB32;
            return 0;
        }
    }
    return -1;
}
void ui_bridge_cover_stats(const UiBridge *b, UiCoverStats *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!b) return;
    *out = b->stats;
    out->slots_limit = b->slot_limit;
    for (unsigned i = 0; i < UI_COVER_SLOTS; ++i) if (b->slots[i].appid) { ++out->slots_used; if (b->slots[i].pixels) out->bytes += sizeof(uint32_t) * COVER_PIXELS; }
    for (unsigned i = 0; i < UI_LARGE_SLOTS; ++i) if (b->large[i].appid) ++out->large_used;
    out->large_bytes = large_bytes(b);
}
