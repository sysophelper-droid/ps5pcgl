/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(ui): Console operations of the UI bridge (network, downloads, storage) | Operacje konsolowe mostu UI (sieć, pobieranie, nośniki)
 * Console operations of the UI bridge (docs/UI_2.md section 5): NetworkClient
 * (catalog, covers), the download manager (queue, install/manage actions,
 * install sizes), storage targets, the install scan, game profiles and the
 * favourites file in the private root. Depends on network_client.c,
 * download_manager.c, game_profile.c and private_store.c, so it is compiled
 * only into the interactive/native builds: the non-interactive payload
 * (build_info.h PS5PCGL_INTERACTIVE 0) gets an empty translation unit.
 *
 * The catalog goes through network_catalog_set_filter/window/find/lookup.
 * Calls whose service API does not exist yet are marked "INTEGRATION:"; each
 * has a working fallback over the current public API or reports ENOSYS so the
 * UI shows "not available yet" instead of pretending to work.
 *
 * WP-J2: Steam Cloud status/sync/decision through the download manager hooks
 * (download_cloud_*), the control profile editor (game_profile load/save/
 * presets) and the UI preferences file.
 *
 * Integration (step 2): the launch pipeline of game_launch.c on the bridge's
 * "ui-io" worker (preflight = stages 1-8: runtime, install, licence, PE +
 * executable, SteamStub, Steamworks, prefix, profile; start = profiles.lst +
 * runtime_launch_start; the Cloud step runs between them in the bridge),
 * progress/cancel for the launch screen, the session result with the
 * profile update (game_launch_finish), the launch asked by the app's
 * arguments (Home tile) and the per-game Home tile (game_launch_tile).
 *
 * Wave 4: the "Zainstalowane" tab and the carousel read the download
 * manager's install table (download_install_table, no drive scan here), the
 * game language preference goes to the download manager (depots) and the
 * launch pipeline (Steamworks configs.user.ini), the Steamworks layer also
 * gets owned DLC without depots (download_app_dlc), and a start-up job checks
 * the runtime (state + capabilities for the screens) and drops stale
 * profiles.lst entries (game_launch_profiles_cleanup).
 *
 * 2026-10-28 (docs/UI_2.md section 5c): parallel cover fetchers, "Pobierz
 * wszystkie okładki", "Wyczyść cache" (images client + Epic's caches), kept
 * titles of the installed games (network_titles_keep/network_title_lookup),
 * Home tile state and "Usuń kafelek" (psfwd_tile_status/remove_user, the
 * player's "Utwórz kafelek" clears the opt-out first), "Język gry"
 * (game_launch_languages, app_languages from the download manager). */
#if defined(__has_include)
#if __has_include("build_info.h")
#include "build_info.h"
#endif
#endif
#if !defined(PS5PCGL_INTERACTIVE) || PS5PCGL_INTERACTIVE
#include "ui_bridge.h"
#include "app_paths.h"
#include "cover_image.h"
#include "download_manager.h"
#include "epic_overlay.h"
#include "game_data.h"
#include "game_launch.h"
#include "local_games.h"
#include "game_profile.h"
#include "game_preset.h"
#include "game_config.h"
#include "memory_budget.h"
#include "private_store.h"
#include "runtime_launch.h"
#include "runtime_prospero.h"
#include "steam_cloud.h"
#include "steamworks_layer.h"
#include "steamgriddb.h"
#include "epic_account.h"
#include "gog_account.h"
#include "gog_cloud.h"
#include "gog_launch.h"
#include "gog_playtime.h"
#include "local_library.h"
#include "lan_web.h"
#include "game_meta.h"
#include "diagnostics.h"
#include "epic_install.h"
#include "epic_launch.h"
#include "epic_playtime.h"
#include "epic_cloud.h"
#include "epic_library.h"
#include "network_client.h"
#include "steam_native.h"
#include "psfwd_tile.h"
#include "qr_code.h"
#include "smp_client.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* A launch asked by the app's arguments waits this long for the account and
 * the download manager's install table, then starts anyway (it fails with a
 * clear reason when the licence cannot be confirmed). */
#define UI_NET_AUTO_LAUNCH_WAIT_MS 60000u
#define UI_NET_TILE_WANTED 8u

typedef struct {
    NetworkClient *network, *images;
    DownloadManager *downloads;
    DownloadStatus queue;   /* scratch for download_status (UI thread only) */
    uint32_t cover_wanted;  /* last cover_request without an images client */
    uint32_t cover_revision;
    uint32_t size_queried;  /* last appid whose install size was requested */
    int queue_active;       /* DownloadStatus.active seen last frame */
    DownloadCloudStatus cloud; /* scratch for download_cloud_status (UI thread only) */
    /* launch pipeline: progress written by the worker, read by the UI thread */
    pthread_mutex_t progress_lock; int progress_ready;
    UiLaunchProgress progress;
    char report_runtime_version[32];    /* protected by progress_lock */
    atomic_int cancel;          /* launch_cancel -> game_launch_prepare */
#if PS5PCGL_STEAM_ONLINE
    atomic_int steam_online,polish;
    OnlinePanel panel; /* ui-io only, lent to the session worker during a blocking call */
#endif
    atomic_int runtime_state;   /* UI_RUNTIME_* from the last preparation */
    GameLaunchReport prepared; uint32_t prepared_appid; /* worker only: caps + digest for the start */
    GameLaunchHandoff handoff; /* published with recovery, consumed only by the automatic preflight */
    /* launch asked by the app's arguments (UI thread) */
    uint32_t auto_appid; int auto_exit, auto_pending; uint64_t auto_since;
    /* "tile after install" (UI thread): installs seen DONE, finished installs not yet asked for */
    uint32_t done_seen[2u * DOWNLOAD_QUEUE_MAX]; unsigned done_seen_count, done_seen_next; int done_primed;
    uint32_t tile_wanted[UI_NET_TILE_WANTED]; unsigned tile_wanted_count;
    int tile_template;          /* <app0>/psfwd/eboot.bin exists (checked once at creation) */
    atomic_uint language;       /* steamworks_language_choice index, 0 = console language */
    atomic_uint perf;           /* UI_PERF_PACK_PREFS of Ustawienia (runtime .37): frame limit, overlay corner and size, keys, 120 Hz */
    atomic_ullong cover_light;  /* 1.4.5: appid << 32 | 0x00RRGGBB of the menu's light bar, or GAME_COVER_LIGHT_NONE (no game) */
    atomic_uint runtime_caps; atomic_int runtime_caps_known, runtime_pad_switch; /* RUNTIME_CAP_* from the last runtime check */
    /* Epic Games account (UI thread): the worker's status and the QR modules made from its payloads (secrets: wiped) */
    EpicAccount *epic; EpicAccountStatus epic_status;
    int epic_clearing;          /* "Wyczyść cache" queued EPIC_CMD_CLEAR_CACHE (UI thread) */
    char epic_qr_text[PROVIDER_QR_MAX]; SteamQRCode epic_qr, epic_code_qr; int epic_code_qr_ready;
    /* GOG account (UI thread, docs/GOG.md): status, the LAN page QR (secret: wiped) and the GOG login page QR */
    GogAccount *gog; GogAccountStatus gog_status; int gog_clearing;
    char gog_qr_text[GOG_URL_BYTES]; SteamQRCode gog_qr, gog_login_qr; int gog_login_qr_ready;
    /* Local games (docs/LOCAL_GAMES.md): the "Lokalne" worker; the install table = the download manager's copy + local entries */
    LocalLibrary *local;
    /* 1.4.5 "Dostęp przez sieć" (docs/LAN_ACCESS.md): the server of this run (UI thread starts/stops it; net_release stops it) */
    LanWeb *lan_web; int lan_web_failed; char lan_web_url[LAN_WEB_URL_MAX], lan_web_code[LAN_WEB_CODE_DIGITS + 1]; SteamQRCode lan_web_qr;
    GameMeta *meta;             /* descriptions, store search, local games' metadata (docs/GAME_DESCRIPTIONS.md) */
    uint32_t dm_revision; unsigned dm_count; int dm_valid;
    uint32_t local_overflow;    /* present local games left out of the install table (UI thread) */
    InstallScanEntry dm_table[UI_INSTALLED_MAX];
    StorageTargetList dm_targets;
    uint32_t targets_revision;
    /* "Wyczyść dane odinstalowanych gier…" (docs/GAME_DATA_CLEANUP.md): one thread per scan or removal; data (state) under
     * data_lock; found[] written by a scan thread, read by the next thread / the UI only after the previous one was joined. */
    pthread_mutex_t data_lock; int data_ready, data_started, data_job; pthread_t data_thread;
    atomic_int data_cancel, data_running;
    UiDataClean data;
    uint32_t found[GAME_DATA_MAX]; unsigned found_count;
    /* Night 2026-11-15 L2: the DLC list with the library's names, rebuilt when the download manager's list changes. */
    uint32_t dlc_revision, dlc_appid; int dlc_have;
    UiDlcList dlc;
    /* 2026-12-13 Ustawienia "Runtime" / "Aktualizacja aplikacji" (system_update.c): the service (NULL none) */
    const UiSystemService *system;
} NetOps;
_Static_assert(UI_EPIC_CMD_LOGIN == EPIC_CMD_LOGIN && UI_EPIC_CMD_CANCEL == EPIC_CMD_CANCEL && UI_EPIC_CMD_CODE == EPIC_CMD_CODE &&
               UI_EPIC_CMD_LOGOUT == EPIC_CMD_LOGOUT && UI_EPIC_CMD_SYNC == EPIC_CMD_SYNC, "Epic commands");
_Static_assert(UI_EPIC_PHASE_LOGOUT == EPIC_PHASE_LOGOUT && UI_EPIC_SYNC_FAILED == EPIC_SYNC_FAILED && UI_EPIC_ERR_COUNT == EPIC_ERR_COUNT &&
               UI_EPIC_NAME_BYTES == EPIC_NAME_BYTES && UI_EPIC_FAILED == PROVIDER_AUTH_FAILED && UI_EPIC_RECONNECTING == PROVIDER_AUTH_RECONNECTING,
               "Epic states");
_Static_assert(UI_GOG_CMD_LOGIN == GOG_CMD_LOGIN && UI_GOG_CMD_CANCEL == GOG_CMD_CANCEL && UI_GOG_CMD_CODE == GOG_CMD_CODE &&
               UI_GOG_CMD_LOGOUT == GOG_CMD_LOGOUT && UI_GOG_CMD_SYNC == GOG_CMD_SYNC && UI_GOG_PHASE_LOGOUT == GOG_PHASE_LOGOUT &&
               UI_GOG_SYNC_FAILED == GOG_SYNC_FAILED && UI_GOG_ERR_COUNT == GOG_ERR_COUNT && UI_GOG_NAME_BYTES == GOG_NAME_BYTES &&
               UI_GOG_URL_BYTES == GOG_URL_BYTES && UI_GOG_PHASE_RESTORE == UI_EPIC_PHASE_RESTORE && UI_GOG_PHASE_LOGOUT == UI_EPIC_PHASE_LOGOUT &&
               (int)GOG_CLEAR_FAILED == (int)EPIC_CLEAR_FAILED && (int)GOG_CLEAR_RUNNING == (int)EPIC_CLEAR_RUNNING, "GOG states");
static GogAccount *gog_request;
/* GOG playtime (docs/GOG_CLOUD.md "Czas gry"): the after-session hook of the GOG Cloud thread and its HTTPS transport. */
void ui_bridge_net_set_gog(GogAccount *gog)
{
    gog_request = gog;
#ifndef UI_BRIDGE_NET_TEST
    if (gog) { gog_playtime_set_transport(gog_cloud_http); download_set_gog_playtime_hook(gog_playtime_after_session); }
#endif
}
/* Epic account of the app (ui_bridge_net_set_epic, set once before the bridge exists). */
static EpicAccount *epic_request;
static LocalLibrary *local_request;
void ui_bridge_net_set_local(LocalLibrary *local) { local_request = local; }
static GameMeta *meta_request;
void ui_bridge_net_set_meta(GameMeta *meta) { meta_request = meta; }
static const UiSystemService *system_request;
void ui_bridge_net_set_system(const UiSystemService *service) { system_request = service; }
_Static_assert(UI_DESC_ERROR == GAME_META_DESC_ERROR && UI_DESC_FULL_BYTES == GAME_META_FULL_MAX, "full descriptions");
_Static_assert(UI_DESC_READY == GAME_META_DESC_READY && UI_DESC_MISSING == GAME_META_DESC_MISSING && UI_DESC_LOADING == GAME_META_DESC_LOADING &&
               UI_DESC_BYTES == STEAM_STORE_DESCRIPTION_MAX && UI_META_RESULTS == STEAM_STORE_RESULTS_MAX &&
               UI_META_QUERY_BYTES == GAME_META_QUERY_MAX + 1 && UI_META_READY == GAME_META_SEARCH_READY && UI_META_FAILED == GAME_META_SEARCH_FAILED &&
               UI_META_SEARCHING == GAME_META_SEARCH_RUNNING && UI_LOCAL_MATCH_MANUAL == LOCAL_MATCH_MANUAL && UI_LOCAL_MATCH_FILE == LOCAL_MATCH_FILE,
               "description and metadata codes");
/* "Dane gier" (UI thread, non-blocking copies). */
static void net_meta_status(void *context, UiMetaSearch *out)
{
    NetOps *o = context;
    GameMetaSearch s;
    game_meta_search_status(o->meta, &s);
    out->state = (uint8_t)s.state; out->appid = s.id; out->count = s.count < UI_META_RESULTS ? s.count : UI_META_RESULTS;
    memcpy(out->query, s.query, sizeof(out->query)); out->query[sizeof(out->query) - 1] = 0;
    for (unsigned i = 0; i < out->count; ++i) { out->results[i].appid = s.results[i].appid; memcpy(out->results[i].name, s.results[i].name, sizeof(out->results[i].name)); }
    uint32_t epoch = 0; int job = game_meta_job_state(o->meta, NULL, &epoch);
    out->busy = job == GAME_META_JOB_RUNNING; out->job_epoch = epoch; out->job_failed = job == GAME_META_JOB_FAILED;
}
static int net_meta_search(void *context, uint32_t appid, const char *query) { NetOps *o = context; return game_meta_search(o->meta, appid, query); }
static int net_meta_rename(void *context, uint32_t appid, const char *name) { NetOps *o = context; return game_meta_rename(o->meta, appid, name); }
static void net_wipe(void *data, size_t size) { volatile unsigned char *p = data; while (size--) *p++ = 0; }
/* Return arguments of the patched runtime (ui_bridge_net_set_return, set
 * once before the bridge exists; read by its worker). */
static RuntimeReturnArgs return_args;
static int return_set;
/* Launch asked by the app's arguments (ui_bridge_net_set_launch). */
static uint32_t launch_request_appid;
static int launch_request_exit;

static int net_favorites_read(void *context, const char *name, unsigned char *buffer, size_t capacity, size_t *size);

/* Catalog of the NetworkClient (network_catalog_*): one lock per call over
 * the worker-built LibraryIndex, so a window anywhere in 20 000 entries costs
 * O(rows), and "DLC i inne" is the index's "not games" filter. */
_Static_assert(UI_FILTER_NOT_GAMES == NETWORK_FILTER_NOT_GAMES, "UI and NetworkClient filter codes");
_Static_assert(UI_LANGUAGE_CHOICES == STEAMWORKS_LANGUAGE_CHOICES, "language preference indices");
_Static_assert(UI_RUNTIME_CAP_DEADZONE == RUNTIME_CAP_DEADZONE && UI_RUNTIME_CAP_STICK_KEYS == RUNTIME_CAP_STICK_KEYS &&
               UI_RUNTIME_CAP_GAME_LOCALE == RUNTIME_CAP_GAME_LOCALE &&
               UI_RUNTIME_CAP_DUALSENSE == RUNTIME_CAP_DUALSENSE && UI_RUNTIME_CAP_WINE_DEBUG == RUNTIME_CAP_WINE_DEBUG &&
               UI_RUNTIME_CAP_MOUSE_WHEEL == RUNTIME_CAP_MOUSE_WHEEL && UI_RUNTIME_CAP_CHILD_PROCESSES == RUNTIME_CAP_CHILD_PROCESSES &&
               UI_RUNTIME_CAP_WINE_D3D_CONFIG == RUNTIME_CAP_WINE_D3D_CONFIG && UI_RUNTIME_CAP_DXVK3 == RUNTIME_CAP_DXVK3, "runtime capability bits");
static int net_catalog_filter(void *context, int filter)
{
    NetOps *o = context;
    return network_catalog_set_filter(o->network, filter);
}
static int net_catalog_providers(void *context, unsigned providers)
{
    NetOps *o = context;
    return network_catalog_set_providers(o->network, providers);
}
static int net_catalog_select(void *context, int filter, unsigned providers)
{
    NetOps *o = context;
    return network_catalog_set_view(o->network, filter, providers);
}
static int net_catalog_window(void *context, uint32_t first, uint32_t count, ContractApp *out, uint32_t *total)
{
    NetOps *o = context;
    if (!out || !total) { errno = EINVAL; return -1; }
    return network_catalog_window(o->network, first, count, out, total);
}
static int net_catalog_find(void *context, uint32_t appid)
{
    NetOps *o = context;
    return network_catalog_find(o->network, appid);
}
/* 0 found, 1 absent (also while no catalog is committed). */
static int net_catalog_lookup(void *context, uint32_t appid, ContractApp *out)
{
    NetOps *o = context;
    return network_catalog_lookup(o->network, appid, out) == 0 ? 0 : 1;
}

static void net_cover_request(void *context, const NetworkStatus *account, uint32_t appid)
{
    NetOps *o = context;
    if (o->images) network_cover_update(o->images, account, appid);
    else o->cover_wanted = appid;
}
static void net_cover_view(void *context, CoverView *view)
{
    NetOps *o = context;
    if (o->images) { network_cover_view(o->images, view); return; }
    if (view->appid != o->cover_wanted) {
        view->appid = o->cover_wanted; view->state = o->cover_wanted ? COVER_UNAVAILABLE : COVER_NONE;
        view->revision = ++o->cover_revision;
    }
}

/* High-resolution covers on the images client (native backend; without it nothing is fetched). */
static void net_large_request(void *context, const NetworkStatus *account, uint32_t appid, int kind)
{
    NetOps *o = context;
    if (o->images) network_large_update(o->images, account, appid, kind);
}
static int net_large_take(void *context, uint32_t appid, int kind, uint32_t **pixels, unsigned *width, unsigned *height)
{
    NetOps *o = context;
    *pixels = NULL;
    return o->images ? network_large_take(o->images, appid, kind, pixels, width, height) : COVER_UNAVAILABLE;
}

/* Custom covers on the images client (native backend). */
_Static_assert(UI_PICK_COVERS == NETWORK_PICK_MAX && UI_COVER_RESTORE == NETWORK_COVER_RESTORE, "picker sizes");
_Static_assert(UI_SGDB_KEY_MAX == SGDB_KEY_MAX && UI_SGDB_KEY_MIN == SGDB_KEY_MIN, "SteamGridDB key bounds");
_Static_assert(UI_PICK_KIND_SGDB == NET_PICK_SGDB && UI_SGDB_LISTING == NET_SGDB_LISTING, "picker codes");
static void net_cover_pick(void *context, const NetworkStatus *account, uint32_t appid)
{
    NetOps *o = context;
    if (o->images) network_cover_pick(o->images, account, appid);
}
static void net_cover_pick_status(void *context, NetworkPickStatus *out)
{
    NetOps *o = context;
    if (o->images) network_cover_pick_status(o->images, out);
    else memset(out, 0, sizeof(*out));
}
static int net_cover_pick_pixels(void *context, unsigned index, uint32_t *pixels)
{
    NetOps *o = context;
    return o->images ? network_cover_pick_pixels(o->images, index, pixels) : (errno = ENOSYS, -1);
}
static int net_cover_apply(void *context, const NetworkStatus *account, uint32_t appid, uint32_t index)
{
    NetOps *o = context;
    return o->images ? network_cover_apply(o->images, account, appid, index) : (errno = ENOSYS, -1);
}
static int net_cover_apply_state(void *context, uint32_t *appid, uint32_t *epoch, uint32_t *changed)
{
    NetOps *o = context;
    return o->images ? network_cover_apply_state(o->images, appid, epoch, changed) : NET_APPLY_NONE;
}
/* 2026-10-29: SteamGridDB for games outside Steam (docs/GAME_COVERS.md "SteamGridDB dla gier spoza Steam"). */
_Static_assert(UI_SGDB_NO_MATCH == NET_SGDB_NO_MATCH && UI_SGDB_RATE == NET_SGDB_RATE && UI_SGDB_TITLE_BYTES == NETWORK_SGDB_TITLE &&
               UI_SGDB_QUERY_BYTES == NETWORK_SGDB_QUERY && NETWORK_SGDB_TITLE == SGDB_NAME_MAX && NETWORK_SGDB_QUERY == SGDB_QUERY_MAX + 1,
               "SteamGridDB title search sizes");
static int net_cover_pick_query(void *context, uint32_t appid, const char *query)
{
    NetOps *o = context;
    return o->images ? network_cover_pick_query(o->images, appid, query) : (errno = ENOSYS, -1);
}
static void net_cover_sgdb_auto(void *context, int on) { NetOps *o = context; if (o->images) network_cover_sgdb_auto(o->images, on); }
/* Titles for the search (images worker threads): the account client's catalog or kept title (network_title_lookup, RAM
 * only). context = that client, destroyed after the images client (video_ps5.c). */
static int net_sgdb_title(void *context, uint32_t appid, char *out, size_t capacity)
{
    ContractApp app; int rc = network_title_lookup(context, appid, &app);
    if ((rc != 0 && rc != 2) || !app.name[0]) return 1;
    snprintf(out, capacity, "%s", app.name); memset(&app, 0, sizeof(app));
    return 0;
}
/* SteamGridDB key in the private root (worker). */
static int net_sgdb_key_state(void *context)
{
    (void)context;
    char key[SGDB_KEY_MAX + 1];
    int rc = sgdb_key_load(app_paths_private_root(), key);
    /* Volatile wipe: a plain memset of a dead buffer is dropped at -O2 and would leave the key on the stack. */
    volatile char *wipe = key; for (size_t i = 0; i < sizeof(key); ++i) wipe[i] = 0;
    return rc;
}
static int net_sgdb_key_save(void *context, const char *key)
{
    (void)context;
    return sgdb_key_save(app_paths_private_root(), key);
}
static int net_sgdb_key_remove(void *context)
{
    (void)context;
    return sgdb_key_remove(app_paths_private_root());
}
/* Covers on the disk for good (docs/GAME_COVERS.md "Okładki na dysku"): parallel fetchers, the whole library, cache. */
_Static_assert(UI_PREFETCH_MAX == NETWORK_PREFETCH_MAX && UI_BULK_CANCELLED == NET_BULK_CANCELLED && UI_CLEAR_FAILED == NET_CLEAR_FAILED &&
               UI_CLEAR_FAILED == EPIC_CLEAR_FAILED && UI_CLEAR_RUNNING == EPIC_CLEAR_RUNNING, "cover bulk and cache codes");
static void net_cover_prefetch(void *context, const NetworkStatus *account, const uint32_t *appids, unsigned count)
{
    NetOps *o = context;
    if (o->images) network_cover_prefetch(o->images, account, appids, count);
}
static int net_cover_fetch_all(void *context, const NetworkStatus *account)
{
    NetOps *o = context;
    return o->images ? network_cover_fetch_all(o->images, o->network, account) : (errno = ENOSYS, -1);
}
static void net_cover_fetch_cancel(void *context) { NetOps *o = context; if (o->images) network_cover_fetch_cancel(o->images); }
static void net_cover_fetch_status(void *context, UiCoverBulk *out)
{
    NetOps *o = context;
    NetworkCoverBulk st;
    memset(&st, 0, sizeof(st)); memset(out, 0, sizeof(*out));
    if (o->images) network_cover_fetch_status(o->images, &st);
    out->state = (uint8_t)(st.state >= NET_BULK_IDLE && st.state <= NET_BULK_CANCELLED ? st.state : NET_BULK_IDLE);
    out->total = st.total; out->done = st.done; out->failed = st.failed; out->skipped = st.skipped;
}
/* "Wyczyść cache": the images client (covers + metadata of every provider), then Epic's catalog answers and art. */
static int net_cache_clear(void *context)
{
    NetOps *o = context;
    if (!o->images) { errno = ENOSYS; return -1; }
    if (network_cache_clear(o->images)) return -1;
    o->epic_clearing = o->epic && !epic_account_command(o->epic, EPIC_CMD_CLEAR_CACHE, NULL);
    o->gog_clearing = o->gog && !gog_account_command(o->gog, GOG_CMD_CLEAR_CACHE, NULL);
    return 0;
}
static int net_cache_clear_state(void *context)
{
    NetOps *o = context;
    int error = 0, state = o->images ? network_cache_clear_state(o->images, &error) : NET_CLEAR_NONE;
    int epic = o->epic_clearing ? epic_account_cache_clear_state(o->epic) : EPIC_CLEAR_DONE;
    int gog = o->gog_clearing ? gog_account_cache_clear_state(o->gog) : GOG_CLEAR_DONE;
    if (state == NET_CLEAR_RUNNING || epic == EPIC_CLEAR_RUNNING || gog == GOG_CLEAR_RUNNING) return UI_CLEAR_RUNNING;
    if (state == NET_CLEAR_FAILED || epic == EPIC_CLEAR_FAILED || gog == GOG_CLEAR_FAILED) return UI_CLEAR_FAILED;
    return state == NET_CLEAR_DONE ? UI_CLEAR_DONE : UI_CLEAR_NONE;
}
/* Titles of installed games (docs/LIBRARY_PROVIDERS.md "Tytuły zainstalowanych gier"). */
static int net_title_lookup(void *context, uint32_t appid, ContractApp *out)
{
    NetOps *o = context;
    int rc = network_title_lookup(o->network, appid, out);
    return rc == 0 || rc == 2 ? 0 : 1;
}
static int net_titles_keep(void *context, const uint32_t *appids, unsigned count)
{
    NetOps *o = context;
    return network_titles_keep(o->network, appids, count);
}

/* ---------- download manager ---------- */
_Static_assert(UI_DOWNLOAD_MAX >= DOWNLOAD_QUEUE_MAX, "every queue entry is visible and controllable in the downloads view");
static int ui_state(const DownloadEntryStatus *e)
{
    switch (e->state) {
    case DL_STATE_QUEUED: case DL_STATE_WAITING: return UI_INSTALL_QUEUED;
    case DL_STATE_PAUSED: return UI_INSTALL_PAUSED;
    case DL_STATE_RUNNING:
        if (e->op == DL_OP_UNINSTALL || e->op == DL_OP_LOCAL_DELETE) return UI_INSTALL_REMOVING;
        if (e->op == DL_OP_VERIFY || e->phase == DL_PHASE_VERIFY || e->phase == DL_PHASE_VALIDATE) return UI_INSTALL_VERIFYING;
        return UI_INSTALL_DOWNLOADING;
    case DL_STATE_DONE: return UI_INSTALL_INSTALLED;
    default: return UI_INSTALL_UNKNOWN; /* failed/cancelled: never overrides the install record */
    }
}
static void net_updates(void *context, GameUpdates *out)
{
    NetOps *o=context;download_updates_status(o->downloads,out);
}
static void net_cdn(void *context, unsigned provider, CdnView *out)
{
    NetOps *o=context;download_cdn_status(o->downloads,provider,out);
}
static int net_background_busy(void *context)
{
    const NetOps *o = context;
    return (o->downloads && o->queue.busy) || o->auto_pending;
}
static void net_downloads(void *context, UiModel *model)
{
    NetOps *o = context;
    model->download_count = 0;
    if (!o->downloads) { model->downloads_feature = UI_FEATURE_MISSING; return; }
    model->downloads_feature = UI_FEATURE_READY;
    download_status(o->downloads, &o->queue);
    /* The manager restores the default image cache (64) after a job; the UI
     * keeps its own copies, so put the smaller cache back. */
    if (o->queue.active < 0 && o->queue_active >= 0 && o->images) network_cover_capacity(o->images, UI_NET_IMAGE_SLOTS);
    o->queue_active = o->queue.active;
    /* Installs that finished while the app runs (for the "tile after install" preference);
     * entries already DONE in the restored queue are only remembered. */
    for (uint32_t i = 0; i < o->queue.count && i < DOWNLOAD_QUEUE_MAX; ++i) {
        const DownloadEntryStatus *e = &o->queue.entries[i];
        if (e->op != DL_OP_INSTALL || e->state != DL_STATE_DONE || !e->appid) continue;
        int seen = 0;
        for (unsigned k = 0; k < o->done_seen_count && !seen; ++k) seen = o->done_seen[k] == e->appid;
        if (seen) continue;
        o->done_seen[o->done_seen_next] = e->appid;
        o->done_seen_next = (o->done_seen_next + 1u) % (sizeof(o->done_seen) / sizeof(o->done_seen[0]));
        if (o->done_seen_count < sizeof(o->done_seen) / sizeof(o->done_seen[0])) ++o->done_seen_count;
        if (o->done_primed && o->tile_wanted_count < UI_NET_TILE_WANTED) o->tile_wanted[o->tile_wanted_count++] = e->appid;
    }
    if (o->queue.ready) o->done_primed = 1;
    /* Unfinished entries first (queue order), then failures; done/cancelled are hidden. */
    for (int pass = 0; pass < 2; ++pass)
        for (uint32_t i = 0; i < o->queue.count && i < DOWNLOAD_QUEUE_MAX && model->download_count < UI_DOWNLOAD_MAX; ++i) {
            const DownloadEntryStatus *e = &o->queue.entries[i];
            int unfinished = e->state == DL_STATE_QUEUED || e->state == DL_STATE_RUNNING || e->state == DL_STATE_PAUSED ||
                             e->state == DL_STATE_WAITING;
            if (pass == 0 ? !unfinished : e->state != DL_STATE_FAILED) continue;
            UiDownload *d = &model->downloads[model->download_count++];
            memset(d, 0, sizeof(*d));
            d->appid = e->appid; d->state = (uint8_t)ui_state(e); d->op = e->op;
            d->active = (int)i == o->queue.active;
            d->target_id = (e->op == DL_OP_MOVE || e->op == DL_OP_LOCAL_COPY || e->op == DL_OP_LOCAL_MOVE) && e->dest_id ? e->dest_id : e->target_id;
            d->bytes_done = e->op == DL_OP_OFFLINE_INSTALL ? e->write_done : e->bytes_done;
            d->bytes_total = e->op == DL_OP_OFFLINE_INSTALL ? e->write_total : e->bytes_total;
            /* Verification, commit, copies: the phase's own bytes, progress, speed and ETA (not "nieznany"). */
            if (e->state == DL_STATE_RUNNING && e->phase_total) {
                d->local = (uint8_t)(e->phase == DL_PHASE_REUSE ? UI_LOCAL_REUSE : e->phase == DL_PHASE_VALIDATE ? UI_LOCAL_VALIDATE :
                                     e->phase == DL_PHASE_COMMIT ? UI_LOCAL_COMMIT : e->phase == DL_PHASE_VERIFY ? UI_LOCAL_CHECK :
                                     e->phase == DL_PHASE_MOVE ? UI_LOCAL_MOVE : UI_LOCAL_NONE);
                if (d->local) { d->bytes_done = e->phase_done; d->bytes_total = e->phase_total; }
            }
            d->progress = d->bytes_total ? (uint8_t)(d->bytes_done >= d->bytes_total ? 100u : d->bytes_done * 100u / d->bytes_total)
                                         : UI_PROGRESS_UNKNOWN;
            d->rate = e->speed; d->eta_seconds = e->eta_known ? e->eta_seconds : UI_UNKNOWN;
            d->retry_seconds = e->state == DL_STATE_WAITING ? e->retry_seconds : 0;
            d->error = e->error;
            d->verify_failed = e->state == DL_STATE_FAILED && e->op == DL_OP_VERIFY &&
                               (e->error == DL_ERR_DAMAGED || e->error == DL_ERR_MANIFEST);
            /* A later successful repair supersedes an older failure still in the queue history. */
            for (unsigned j = i + 1; d->verify_failed && j < o->queue.count && j < DOWNLOAD_QUEUE_MAX; ++j) {
                const DownloadEntryStatus *next = &o->queue.entries[j];
                if (next->appid == e->appid && next->state == DL_STATE_DONE) d->verify_failed = 0;
            }
            d->stopping = e->state == DL_STATE_RUNNING ? e->stopping : 0;
            /* Local jobs (docs/LOCAL_GAMES.md section 11): their own words for the shared phases. */
            int local = e->op == DL_OP_LOCAL_COPY || e->op == DL_OP_LOCAL_MOVE || e->op == DL_OP_LOCAL_DELETE;
            /* Texts in the active language (UI thread, docs/I18N.md): re-made at every sync, so a language change shows at
             * the next frame. The operation/phase/state/error texts still come from download_manager (stage E3 turns them
             * into codes resolved here). */
            const char *phase = e->op == DL_OP_OFFLINE_INSTALL && e->phase == DL_PHASE_MOVE ? i18n_text(I18N_OFFLINE_EXTRACT) : local && e->phase == DL_PHASE_MOVE ? i18n_text(I18N_BRIDGE_DOWNLOAD_LOCAL_COPY) : local && e->phase == DL_PHASE_PLAN ?
                                i18n_text(I18N_BRIDGE_DOWNLOAD_LOCAL_PLAN) : local && e->phase == DL_PHASE_REMOVE ? i18n_text(I18N_BRIDGE_DOWNLOAD_LOCAL_REMOVE) :
                                download_phase_text(e->phase);
            I18N_FORMAT(d->status, sizeof(d->status), I18N_BRIDGE_DOWNLOAD_STATUS, I18N_ARG_STR("operation", download_op_text(e->op)),
                        I18N_ARG_STR("state", d->stopping == 1 ? i18n_text(I18N_BRIDGE_DOWNLOAD_PAUSING) : d->stopping == 2 ? i18n_text(I18N_BRIDGE_DOWNLOAD_CANCELLING) :
                                     e->state == DL_STATE_RUNNING ? phase : download_state_text(e->state)));
            if (e->error && e->hint)
                I18N_FORMAT(d->hint, sizeof(d->hint), I18N_BRIDGE_DOWNLOAD_ERROR_ADVICE, I18N_ARG_STR("error", download_error_text_for(e->error, e->appid)),
                            I18N_ARG_STR("advice", download_hint_text_for(e->hint, e->appid)));
            else if (e->error) snprintf(d->hint, sizeof(d->hint), "%s", download_error_text_for(e->error, e->appid));
            else if (e->skipped_depots)   /* a note, not an error: depots without a licence were left out */
                i18n_count(d->hint, sizeof(d->hint), I18N_BRIDGE_DOWNLOAD_SKIPPED_DEPOTS, e->skipped_depots);
            d->dl_state = (uint8_t)e->state; d->dl_phase = (uint8_t)e->phase; d->dl_hint = (uint8_t)e->hint;
            /* DOWNLOAD_NAME_MAX < UI_NAME_BYTES; the name is cut on a character boundary by the manager. */
            size_t n = strnlen(e->name, sizeof(e->name) - 1);
            memcpy(d->name, e->name, n);
            if(!n&&e->op==DL_OP_UPDATE){ContractApp a={0};if(network_title_lookup(o->network,e->appid,&a)!=1&&a.appid==e->appid)
                snprintf(d->name,sizeof(d->name),"%s",a.name);}
        }
}
static void net_features(void *context, UiModel *model)
{
    NetOps *o = context;
    int dm = o->downloads != NULL;
    model->install_feature = model->manage_feature = dm ? UI_FEATURE_READY : UI_FEATURE_MISSING;
    /* Steam Cloud: the download manager's hooks (WP-D) + the decision dialog (WP-J2). */
    model->cloud_feature = dm ? UI_FEATURE_READY : UI_FEATURE_MISSING;
    /* Launching needs the download manager (install table, appinfo) and the
     * console launch backend (native app); tiles need the /data grant and the
     * psfwd template shipped with the app. */
    model->launch_feature = dm && runtime_launch_native_backend() ? UI_FEATURE_READY : UI_FEATURE_MISSING;
    model->tile_feature = dm && o->tile_template && app_paths_root_kind() == APP_ROOT_DATA ? UI_FEATURE_READY : UI_FEATURE_MISSING;
    model->runtime = atomic_load(&o->runtime_state);
#if PS5PCGL_STEAM_ONLINE
    atomic_store(&o->polish,!strcmp(i18n_language(),"pl"));
    model->steam_online=dm&&model->runtime==UI_RUNTIME_READY&&atomic_load(&o->steam_online);
    model->online_warning=online_warning();
#endif
    model->runtime_caps_known = (uint8_t)(atomic_load(&o->runtime_caps_known) != 0);
    model->runtime_pad_switch = model->runtime == UI_RUNTIME_READY && model->runtime_caps_known && atomic_load(&o->runtime_pad_switch);
    model->runtime_caps = model->runtime_caps_known ? atomic_load(&o->runtime_caps) : 0;
    if (o->progress_ready) {
        pthread_mutex_lock(&o->progress_lock);
        memcpy(model->report_runtime_version, o->report_runtime_version, sizeof(model->report_runtime_version));
        pthread_mutex_unlock(&o->progress_lock);
    }
    snprintf(model->data_root, sizeof(model->data_root), "%s", app_paths_private_root());
}

/* ---------- Steam Cloud (download manager hooks, UI thread) ---------- */
static void net_cloud(void *context, UiCloud *out)
{
    NetOps *o = context;
    memset(out, 0, sizeof(*out));
    if (!o->downloads) return;
    download_cloud_status(o->downloads, &o->cloud);
    const DownloadCloudStatus *c = &o->cloud;
    const SteamCloudSummary *s = &c->summary;
    out->state = c->state == DL_CLOUD_RUNNING ? UI_CLOUD_RUNNING : c->state == DL_CLOUD_DECISION ? UI_CLOUD_DECISION :
                 c->state == DL_CLOUD_DONE ? UI_CLOUD_DONE : c->state == DL_CLOUD_FAILED ? UI_CLOUD_FAILED : UI_CLOUD_IDLE;
    out->appid = c->appid; out->revision = c->revision; out->phase = (uint8_t)c->phase;
    out->choice = (uint8_t)(c->state != DL_CLOUD_DECISION ? UI_CLOUD_CHOICE_NONE :
                            s->status == STEAM_CLOUD_CONFLICT ? UI_CLOUD_CHOICE_CONFLICT : UI_CLOUD_CHOICE_ACCOUNT);
    out->needs_account = s->needs_account; out->first_overwrite = s->first_overwrite;
    out->local_files = s->local_files; out->remote_files = s->remote_files; out->conflicts = s->conflicts;
    out->downloads = s->downloads; out->uploads = s->uploads;
    out->local_bytes = s->local_bytes; out->remote_bytes = s->remote_bytes;
    out->local_latest = s->local_latest; out->remote_latest = s->remote_latest;
    out->done = c->done; out->total = c->total; out->pending_remote = c->pending_remote;
    /* Fixed sentences (Steam/Epic/GOG Cloud wording; never server text, never file names) as a catalogue key: message_code
     * is drawn in the active language; message keeps the built-in Polish text for older readers (deprecated). */
    unsigned key = c->state == DL_CLOUD_FAILED || c->state == DL_CLOUD_DONE ? download_cloud_message_key(c) : I18N_KEY_COUNT;
    if (key < I18N_KEY_COUNT) {
        i18n_code_set(&out->message_code, key);
        (void)i18n_code_builtin(I18N_LANG_PL, &out->message_code, out->message, sizeof(out->message));
    }
    out->offline = c->state == DL_CLOUD_FAILED && (c->failure == STEAM_CLOUD_E_TRANSPORT || c->failure == STEAM_CLOUD_E_NOT_READY);
}
static int net_provider_ready(void *context, uint32_t appid)
{
    NetOps *o = context;
    return o->downloads ? download_provider_ready(o->downloads, appid) : 0;
}
static int net_cloud_sync(void *context, uint32_t appid, int phase)
{
    NetOps *o = context;
    if (!o->downloads) { errno = ENOSYS; return -1; }
    return download_cloud_sync(o->downloads, appid, phase == UI_CLOUD_PHASE_BEFORE ? DL_CLOUD_BEFORE_LAUNCH : DL_CLOUD_AFTER_SESSION);
}
static int net_cloud_resolve(void *context, int resolution, int confirm)
{
    NetOps *o = context;
    if (!o->downloads) { errno = ENOSYS; return -1; }
    int r = resolution == UI_CLOUD_KEEP_LOCAL ? STEAM_CLOUD_KEEP_LOCAL : resolution == UI_CLOUD_KEEP_CLOUD ? STEAM_CLOUD_KEEP_CLOUD :
            STEAM_CLOUD_AUTOMATIC;
    return download_cloud_resolve(o->downloads, r, confirm);
}
static void net_cloud_dismiss(void *context)
{
    NetOps *o = context;
    if (o->downloads) download_cloud_dismiss(o->downloads);
}

static unsigned net_cloud_pending(void *context, uint32_t *out, unsigned capacity)
{
    NetOps *o = context;
    return o->downloads ? download_cloud_pending(o->downloads, out, capacity) : 0;
}
static int net_cloud_pending_add(void *context, uint32_t appid)
{
    NetOps *o = context;
    if (!o->downloads) { errno = ENOSYS; return -1; }
    /* The account may not be signed in yet right after the return: the upload's own sync binds it. */
    return download_cloud_pending_add(o->downloads, appid, "");
}

/* ---------- game profiles (editor) ---------- */
static int net_profile_preset(void *context, GameProfile *profile, int preset)
{
    (void)context;
    return game_profile_apply_preset(profile, preset);
}
static int profiles_open(PrivateStore *store)
{
    char dir[APP_PATHS_MAX];
    if (app_paths_build(APP_PATH_GAME_PROFILES, 0, NULL, dir, sizeof(dir))) return -1;
    return game_profile_store_open(store, dir);
}
static int net_profile_change(void *context, GameProfile *p, int change, const char *text, uint32_t value)
{
    (void)context;
    switch (change) {
    case UI_PCHANGE_INPUT_AUTO: game_profile_reset_overrides(p, GAME_OVERRIDE_INPUT); return 0;
    case UI_PCHANGE_EXECUTABLE: return game_profile_set_executable(p, text, (uint8_t)value);
    case UI_PCHANGE_WORKDIR: return game_profile_set_working_dir(p, text);
    case UI_PCHANGE_ARGUMENTS: return game_profile_set_arguments(p, text);
    case UI_PCHANGE_ENV: return game_profile_set_env(p, value, text, NULL);
    default: errno = EINVAL; return -1;
    }
}
static int net_profile_load(void *context, uint32_t appid, GameProfile *out)
{
    (void)context;
    PrivateStore store;
    if (profiles_open(&store)) return -1;
    int rc = game_profile_load(&store, appid, out), error = errno;
    private_store_close(&store);
    errno = error;
    return rc;
}
/* The editor's snapshot is merged into the stored profile under the launch
 * pipeline's lock (the release/forget hooks rewrite the same record). */
static int presets_dir(char *out, size_t capacity)
{
    char root[APP_PATHS_MAX];
    if (app_paths_build(APP_PATH_PRIVATE_ROOT, 0, NULL, root, sizeof(root))) return -1;
    int n = snprintf(out, capacity, "%s/presets", root);
    if (n < 0 || (size_t)n >= capacity) { errno = ENAMETOOLONG; return -1; }
    return 0;
}
static int net_profile_save(void *context, const GameProfile *profile)
{
    (void)context;
    int rc = game_launch_profile_edit(profile);
    /* L3 (docs/GAME_PRESETS.md): the player's own change of a covered setting takes the game out of its preset. */
    char dir[APP_PATHS_MAX];
    if (!rc && !presets_dir(dir, sizeof(dir))) { int error = errno; (void)game_preset_saved(dir, profile, NULL); errno = error; }
    return rc;
}
/* Night 2026-11-15 L3 "Moje presety" (docs/GAME_PRESETS.md): one command on the ui-io worker. */
_Static_assert(UI_PRESET_MAX == GAME_PRESET_MAX && UI_PRESET_NAME_BYTES == GAME_PRESET_NAME && UI_PRESET_FILES == GAME_PRESET_SCAN_MAX &&
               UI_PRESET_PATH_BYTES == GAME_PRESET_PATH && UI_PRESET_CMD_COUNT == GAME_PRESET_CMD_COUNT &&
               UI_PRESET_CMD_IMPORT == GAME_PRESET_CMD_IMPORT && UI_PRESET_CMD_EXPORT_GAME == GAME_PRESET_CMD_EXPORT_GAME &&
               UI_PRESET_FILE_GAME == GAME_PRESET_FILE_GAME && GAME_PRESET_MOUNTS == STORAGE_TARGET_MAX, "UiPresets mirrors game_preset.h");
static int net_preset_load(void *context, uint32_t game, GameProfile *out) { return net_profile_load(context, game, out); }
static int net_preset_save(void *context, const GameProfile *profile) { (void)context; return game_launch_profile_edit(profile); }
static int net_preset_run(void *context, const UiPresetJob *job, const GameProfile *profile, UiPresets *out, UiPresetReport *report)
{
    char dir[APP_PATHS_MAX];
    memset(out, 0, sizeof(*out)); memset(report, 0, sizeof(*report));
    out->appid = job->appid;
    StorageTargetList *list = memory_calloc(1, sizeof(*list));
    GamePresetSet *set = memory_calloc(1, sizeof(*set));
    GamePresetResult *r = memory_calloc(1, sizeof(*r));
    int rc = -1, error = ENOMEM;
    if (!list || !set || !r) goto done;
    if (presets_dir(dir, sizeof(dir))) { error = errno; goto done; }
    GamePresetEnv env;
    memset(&env, 0, sizeof(env));
    env.context = context; env.profile_load = net_preset_load; env.profile_save = net_preset_save; env.store_dir = dir;
    /* Drives for export / import: every mounted one (a read-only USB stick still lists and imports). */
    if (job->command == UI_PRESET_CMD_EXPORT_PRESET || job->command == UI_PRESET_CMD_EXPORT_GAME || job->command == UI_PRESET_CMD_SCAN ||
        job->command == UI_PRESET_CMD_IMPORT) {
        (void)storage_targets_refresh(list);
        for (uint32_t i = 0; i < list->count && i < STORAGE_TARGET_MAX && env.mount_count < GAME_PRESET_MOUNTS; ++i) {
            const StorageTarget *t = &list->targets[i];
            if (!t->mount[0] || t->status == STORAGE_STATUS_ABSENT || t->status == STORAGE_STATUS_IO_ERROR) continue;
            env.mounts[env.mount_count] = t->mount; env.targets[env.mount_count] = t->id; ++env.mount_count;
        }
    }
    GamePresetCommand cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.command = job->command; cmd.game = job->appid; cmd.preset = job->preset; cmd.target = job->target; cmd.profile = profile;
    memcpy(cmd.name, job->name, sizeof(cmd.name)); cmd.name[sizeof(cmd.name) - 1] = 0;
    memcpy(cmd.path, job->path, sizeof(cmd.path)); cmd.path[sizeof(cmd.path) - 1] = 0;
    /* A damaged / newer presets file is reported as such and never replaced (game_preset_run refuses it). */
    out->damaged = game_preset_store_load(dir, set) < 0;
    rc = game_preset_run(&env, &cmd, set, r); error = r->error;
    out->state = out->damaged ? UI_PRESETS_FAILED : UI_PRESETS_READY;
    out->linked = game_preset_linked(set, job->appid);
    out->count = set->count < UI_PRESET_MAX ? set->count : UI_PRESET_MAX;
    for (uint32_t i = 0; i < out->count; ++i) {
        UiPresetEntry *e = &out->entries[i];
        unsigned games = game_preset_followers(set, set->presets[i].id, NULL, 0);
        e->id = set->presets[i].id; e->games = (uint16_t)(games < 0xffffu ? games : 0xffffu);
        memcpy(e->name, set->presets[i].name, sizeof(e->name));
    }
    out->file_count = r->file_count < UI_PRESET_FILES ? r->file_count : UI_PRESET_FILES;
    for (uint32_t i = 0; i < out->file_count; ++i) {
        UiPresetFile *f = &out->files[i];
        memcpy(f->path, r->files[i].path, sizeof(f->path)); memcpy(f->name, r->files[i].name, sizeof(f->name));
        f->game = r->files[i].game; f->target = r->files[i].target; f->kind = r->files[i].kind;
    }
    report->preset = r->preset; report->followers = r->followers; report->failed = r->followers_failed;
    report->game_changed = r->game_changed; report->import_kind = r->import_kind; report->import_other = r->import_other;
done:
    report->rc = rc; report->error = rc ? error : 0;
    memory_free(list); if (set) { memset(set, 0, sizeof(*set)); memory_free(set); } memory_free(r);
    errno = error;
    return rc;
}
/* Night 2026-11-15 P3 "Resetuj Windows…" (docs/WINDOWS_RESET.md): the prefix waits for the next launch to be rebuilt. */
static int net_windows_reset(void *context, uint32_t appid)
{
    (void)context;
    if (app_paths_root_kind() != APP_ROOT_DATA) { errno = EACCES; return -1; }   /* no /data grant: no runtime, no prefix */
    return game_launch_reset_windows(appid);
}
/* Night 2026-11-15 L2 (docs/STEAM_INSTALL_L2.md): DLC of an installed Steam game and its "Ścieżka Steam" (UI thread, no IO). */
static int net_branch_command(void *context, const UiIntent *in)
{
    NetOps *o = context;
    if (in->kind == UI_INTENT_BRANCH_LIST) return download_query_branches(o->downloads, in->appid);
    if (in->kind == UI_INTENT_BRANCH_PREVIEW) return download_preview_branch(o->downloads, in->appid, in->value);
    return download_set_branch(o->downloads, in->appid, in->value);
}
static void net_branch_status(void *context, SteamBranchView *out)
{
    NetOps *o = context;
    unsigned previous = out->state;
    download_branch_status(o->downloads, out);
    if (out->state == BRANCH_SAVED && previous != BRANCH_SAVED && o->size_queried == out->appid) o->size_queried = 0;
}
static int net_dlc_query(void *context, uint32_t appid)
{
    NetOps *o = context;
    return o->downloads ? download_query_dlc(o->downloads, appid) : (errno = ENOSYS, -1);
}
static void net_dlc_status(void *context, UiDlcList *out)
{
    NetOps *o = context;
    DownloadDlcStatus st;
    download_dlc_status(o->downloads, &st);
    if (!o->dlc_have || st.revision != o->dlc_revision || st.appid != o->dlc_appid) {
        UiDlcList *d = &o->dlc;
        memset(d, 0, sizeof(*d));
        d->appid = st.appid; d->state = (uint8_t)(st.state <= DL_DLC_FAILED ? st.state : DL_DLC_FAILED);
        d->count = st.count < UI_DLC_MAX ? st.count : UI_DLC_MAX; d->cut = st.count > UI_DLC_MAX;
        for (uint32_t i = 0; i < d->count; ++i) {
            UiDlcEntry *e = &d->entries[i]; const DownloadDlcEntry *x = &st.entries[i];
            e->appid = x->appid; e->enabled = x->enabled; e->installed = x->installed; e->size = x->size;
            ContractApp app;   /* the library's name of an owned DLC ("" when the library does not list it); shown, never logged */
            if (!network_catalog_lookup(o->network, x->appid, &app)) { size_t n = strnlen(app.name, sizeof(e->name) - 1); memcpy(e->name, app.name, n); e->name[n] = 0; }
        }
        o->dlc_revision = st.revision; o->dlc_appid = st.appid; o->dlc_have = 1;
    }
    *out = o->dlc;
    out->pending = st.pending;
}
static int net_dlc_set(void *context, uint32_t appid, uint32_t dlc, int enabled)
{
    NetOps *o = context;
    return o->downloads ? download_set_dlc(o->downloads, appid, dlc, enabled) : (errno = ENOSYS, -1);
}
static int net_steam_path_set(void *context, uint32_t appid, int on)
{
    NetOps *o = context;
    return o->downloads ? download_set_steam_path(o->downloads, appid, on) : (errno = ENOSYS, -1);
}
static int net_profile_reset(void *context, uint32_t appid)
{
    (void)context;
    return game_launch_profile_reset(appid);
}

/* ---------- launch pipeline (game_launch.c) ---------- */
_Static_assert(GAME_LAUNCH_STAGE_COUNT == UI_LAUNCH_STAGE_COUNT && GAME_LAUNCH_STAGE_PREFIX == UI_LAUNCH_STAGE_PREFIX &&
               GAME_LAUNCH_STAGE_START == UI_LAUNCH_STAGE_START, "launch stage codes");
_Static_assert(DL_OP_MOVE == 5, "game_launch_release expects DL_OP_MOVE == 5");
_Static_assert(DL_OP_UNINSTALL == 4, "game_launch_release expects DL_OP_UNINSTALL == 4");
static int launch_error(int e)
{
    static const uint8_t map[GAME_LAUNCH_E_COUNT] = {UI_LAUNCH_OK, UI_LAUNCH_E_UNAVAILABLE, UI_LAUNCH_E_RUNTIME_MISSING,
        UI_LAUNCH_E_RUNTIME_DAMAGED, UI_LAUNCH_E_NO_DATA, UI_LAUNCH_E_NOT_INSTALLED, UI_LAUNCH_E_BUSY, UI_LAUNCH_E_LICENSE,
        UI_LAUNCH_E_OFFLINE, UI_LAUNCH_E_EXECUTABLE, UI_LAUNCH_E_UNSUPPORTED, UI_LAUNCH_E_DRM, UI_LAUNCH_E_STEAMWORKS,
        UI_LAUNCH_E_PREFIX, UI_LAUNCH_E_SPACE, UI_LAUNCH_E_PROFILE, UI_LAUNCH_E_LIBRARY_FULL, UI_LAUNCH_E_REFUSED,
        UI_LAUNCH_E_CANCELLED, UI_LAUNCH_E_FAILED};
    return e > 0 && e < GAME_LAUNCH_E_COUNT ? map[e] : UI_LAUNCH_E_FAILED;
}
/* GameLaunchOps over the NetworkClient and the download manager (worker thread). */
static int gl_locate(void *context, uint32_t appid, char *dir, size_t capacity)
{
    NetOps *o = context;
    if (GAME_ID_PROVIDER(appid) == PROVIDER_LOCAL) return o->local ? local_library_locate(o->local, appid, dir, capacity) : 1;   /* in place */
    DownloadAppState st;
    if (!o->downloads || download_app_state(o->downloads, appid, &st)) return 1;
    if (st.queued >= 0) return 2;
    if (st.install_state != INSTALL_INSTALLED) return 1;
    StorageTargetList list;
    download_storage_targets(o->downloads, &list);
    const StorageTarget *t = storage_targets_find(&list, st.target_id);
    if (!storage_target_listable(t)) return 3;
    return install_game_dir(t->games, appid, dir, capacity) ? 1 : 0;
}
static int gl_owns(void *context, uint32_t appid)
{
    NetOps *o = context;
    return network_owns_app_live(o->network, appid);
}
static uint64_t gl_steamid(void *context)
{
    NetOps *o = context;
    NetworkStatus *st = memory_alloc(sizeof(*st));
    if (!st) return 0;
    network_status(o->network, st);
    uint64_t id = 0;
    /* 7: reconnecting with the saved session (offline play keeps the account's SteamID). */
    if ((st->auth_state == 3 || st->auth_state == 7) && st->logout_state != LOGOUT_PENDING && st->logout_state != LOGOUT_ERROR) {
        char *end = NULL;
        unsigned long long v = strtoull(st->auth_steam_id, &end, 10);
        if (end && end != st->auth_steam_id && !*end) id = v;
    }
    memset(st, 0, sizeof(*st));
    memory_free(st);
    return id;
}
static int gl_access(void *context,uint32_t appid,uint64_t player,uint32_t *owner,int *family,atomic_int *cancel)
{
    NetOps *o=context;
    return o->downloads?download_steam_access(o->downloads,appid,player,owner,family,cancel?cancel:&o->cancel):STEAM_ACCESS_UNKNOWN;
}
static int gl_app_info(void *context, uint32_t appid, SteamAppInstallInfo *info, uint8_t owned[STEAM_APPINFO_DEPOTS], atomic_int *cancel)
{
    NetOps *o = context;
    return o->downloads ? download_app_info(o->downloads, appid, info, owned, cancel) : -1;
}
static int gl_name(void *context, uint32_t appid, char *out, size_t capacity)
{
    NetOps *o = context;
    ContractApp app;
    if (network_catalog_lookup(o->network, appid, &app) || !capacity) return -1;
    size_t n = strnlen(app.name, sizeof(app.name) - 1);
    if (n >= capacity) n = capacity - 1;
    while (n && ((unsigned char)app.name[n] & 0xc0) == 0x80) --n;   /* character boundary */
    memcpy(out, app.name, n); out[n] = 0;
    return 0;
}
static int gl_owned_dlc(void *context, uint32_t appid, uint32_t *dlc, unsigned capacity, unsigned *count, atomic_int *cancel)
{
    NetOps *o = context;
    return o->downloads ? download_app_dlc(o->downloads, appid, dlc, capacity, count, cancel) : -1;
}
static unsigned gl_installed(void *context, uint32_t *appids, unsigned capacity)
{
    NetOps *o = context;
    unsigned n = o->downloads ? download_installed(o->downloads, appids, capacity) : 0;
    if (o->local && n < capacity) n += local_library_ids(o->local, appids + n, capacity - n);   /* present local games keep their profiles.lst line */
    return n;
}
/* Local games: the scan's executable choice, architecture and problem (docs/LOCAL_GAMES.md section 5). */
static int gl_local_info(void *context, uint32_t id, char *exe, size_t capacity, uint8_t *arch, uint8_t *problem)
{
    NetOps *o = context;
    LocalGame *g = memory_alloc(sizeof(*g));
    if (!g || !o->local || local_library_info(o->local, id, g) || strlen(g->exe) >= capacity) { memory_free(g); return -1; }
    memcpy(exe, g->exe, strlen(g->exe) + 1); *arch = g->arch; *problem = g->problem;
    memset(g, 0, sizeof(*g)); memory_free(g);
    return 0;
}
/* Item 33b: the Steam AppID of a local game (steam_appid.txt or the cover match) for the Steamworks layer of an owned copy. */
static uint32_t gl_local_steam_appid(void *context, uint32_t id)
{
    NetOps *o = context;
    return o->local ? local_library_steam_appid(o->local, id) : 0;
}
static void gl_progress(void *context, int stage, uint64_t done, uint64_t total)
{
    NetOps *o = context;
    if (!o->progress_ready) return;
    pthread_mutex_lock(&o->progress_lock);
    o->progress.stage = (uint8_t)(stage > 0 && stage < UI_LAUNCH_STAGE_COUNT ? stage : 0);
    o->progress.done = done; o->progress.total = total;
    pthread_mutex_unlock(&o->progress_lock);
}
/* Epic games (epic_account.c): session copy, exchange code and ownership token for the launch. */
/* GOG games start without an account (DRM-free); the session only serves GOG Cloud and playtime (docs/GOG_LAUNCH.md). */
static int gl_gog_session(void *context, GogToken *out) { NetOps *o = context; return o->gog ? gog_account_session(o->gog, out) : -1; }
static int gl_epic_session(void *context, EpicSession *out) { NetOps *o = context; return o->epic ? epic_account_session(o->epic, out) : -1; }
static int gl_epic_exchange(void *context, const EpicSession *s, char *code, size_t capacity, atomic_int *cancel)
{ (void)context; return epic_account_exchange(s, code, capacity, cancel); }
static int gl_epic_ownership(void *context, const EpicSession *s, const char *ns, const char *catalog, unsigned char **token, size_t *size, atomic_int *cancel)
{ (void)context; return epic_account_ownership(s, ns, catalog, token, size, cancel); }
static int gl_epic_overlay(void *context, const EpicSession *s, const char *dir, atomic_int *cancel)
{ (void)context; return epic_overlay_ensure(dir, s->access_token, cancel); }
/* R2: the installed game's deployment id from assets/v2 (docs/EPIC_LAUNCH.md section 7). */
static int gl_epic_deployment(void *context, const EpicSession *s, const char *ns, const char *catalog, const char *app,
                              char *out, size_t capacity, atomic_int *cancel)
{
    char id[EPIC_DEPLOYMENT_MAX + 1];
    (void)context;
    if (!out || capacity < sizeof(id)) return EPIC_INSTALL_E_ARGUMENT;
    int rc = epic_install_deployment_id(s->access_token, ns, catalog, app, cancel, id);
    memcpy(out, id, strlen(id) + 1);
    return rc;
}
/* "Język gry": the languages of a Steam game's appinfo (blocking; offline answers at once). */
static int gl_app_languages(void *context, uint32_t appid, uint32_t *mask, atomic_int *cancel)
{
    NetOps *o = context;
    return o->downloads ? download_app_languages(o->downloads, appid, mask, cancel) : -1;
}
/* Night 2026-11-15 L2: the folders of a Steam game's save rules before it starts (docs/STEAM_INSTALL_L2.md section 4). */
static int gl_cloud_folders(void *context, uint32_t appid, uint64_t steamid, const char *game_dir, const char *prefix_dir,
                            const SteamAppInstallInfo *info, unsigned *created)
{
    (void)context;
    SteamCloudLocation loc = { appid, steamid, game_dir, prefix_dir, NULL };
    return steam_cloud_prepare_folders(&loc, info, created);
}
#if PS5PCGL_STEAM_ONLINE
static int online_call(void *context,uint64_t owner,int (*fn)(void *,SteamNative *),void *arg,atomic_int *cancel)
{
    NetOps *o=context;NetworkNativeCall call={.run=fn,.context=arg,.interruptible=1};
    snprintf(call.owner,sizeof(call.owner),"%llu",(unsigned long long)owner);
    int rc=network_native_call(o->network,&call,cancel);
    net_wipe(&call,sizeof(call));
    if(cancel&&atomic_load(cancel))return SO_CANCEL;
    return rc==NETWORK_CALL_OFFLINE?SO_AUTH:rc&&rc>SO_IO?SO_NET:rc;
}
static int online_reserve(void *context,int acquire)
{
    NetOps *o=context;return download_online_reserve(o->downloads,acquire);
}
static void online_progress(void *ctx,uint64_t done,uint64_t total)
{
    atomic_uint *percent=ctx;atomic_store(percent,total?(unsigned)(done*100/total):0u);
}
static int system_blocks(NetOps *o);
static void net_online(void *ctx,uint32_t app,unsigned cmd,UiOnline *out,atomic_int *cancel,atomic_uint *percent)
{
    NetOps *o=ctx;char game[STORAGE_PATH_MAX],prefix[APP_PATHS_MAX];RuntimeInfo info;
    uint64_t owner=gl_steamid(o);
    if(!owner)out->status="online.account_error";
    else if(system_blocks(o)||runtime_check(NULL,RUNTIME_CHECK_QUICK,&info)!=RUNTIME_STATUS_OK||
            !info.steam_online||!(info.capabilities&RUNTIME_CAP_CHILD_PROCESSES))out->status="online.runtime_error";
    else if(gl_locate(o,app,game,sizeof(game))||app_paths_build(APP_PATH_PW_PREFIX,app,NULL,prefix,sizeof(prefix))||
            online_reserve(o,1))out->status="online.conflict";
    else{
        OnlineTask task={&o->panel,out,{prefix,app,owner,cancel,online_progress,percent},game,cmd,info.debug_registers};
        game_online_menu(&task,o,online_call);
        online_reserve(o,0);
    }
    if(!out->count){out->count=1;out->rows[0]=(UiOnlineRow){.label="online.retry",.command=ONLINE_OPEN};}
}
#endif
static void gl_ops(NetOps *o, GameLaunchOps *ops)
{
    memset(ops, 0, sizeof(*ops));
#if PS5PCGL_STEAM_ONLINE
    ops->online_call=online_call;ops->online_reserve=online_reserve;ops->polish=atomic_load(&o->polish);
#endif
    ops->context = o; ops->locate = gl_locate; ops->owns = gl_owns; ops->steamid = gl_steamid; ops->app_info = gl_app_info;
    ops->name = gl_name; ops->installed = gl_installed; ops->progress = gl_progress; ops->owned_dlc = gl_owned_dlc;
    ops->backend = runtime_launch_native_backend();
    ops->steam_access = gl_access;
    ops->presence = game_launch_presence_native;   /* Steam presence payload (docs/PLAYTIME.md section 2) */
    ops->app_languages = gl_app_languages;         /* "Język gry": the game's languages from its appinfo */
    ops->cloud_folders = gl_cloud_folders;         /* L2: save folders before the start (docs/STEAM_INSTALL_L2.md) */
    if (o->local) { ops->local_info = gl_local_info; ops->local_steam_appid = gl_local_steam_appid; }
    if (o->epic) { ops->epic_session = gl_epic_session; ops->epic_exchange = gl_epic_exchange; ops->epic_ownership = gl_epic_ownership; ops->epic_overlay = gl_epic_overlay;
                  ops->epic_deployment = gl_epic_deployment; }
    if (o->gog) ops->gog_session = gl_gog_session;
    unsigned language = atomic_load(&o->language);
    ops->language = language ? steamworks_language_choice(language) : NULL;   /* NULL: console language */
    unsigned perf = atomic_load(&o->perf);   /* runtime .37: Ustawienia's defaults (docs/PERF_OVERLAY.md) */
    static const uint8_t limits[UI_FPS_LIMIT_PREF_COUNT] = {GAME_FPS_LIMIT_OFF, GAME_FPS_LIMIT_30, GAME_FPS_LIMIT_40, GAME_FPS_LIMIT_60};
    ops->fps_limit = limits[(perf & 15u) < UI_FPS_LIMIT_PREF_COUNT ? perf & 15u : 0u];
    ops->hud_corner = (uint8_t)((perf >> 4 & 15u) < UI_HUD_PREF_COUNT ? perf >> 4 & 15u : 0u);
    ops->hud_small = (uint8_t)(perf >> 8 & 1u);
    ops->hud_xl = (uint8_t)(perf >> 12 & 1u);
    ops->switch_preset = (uint8_t)((perf >> 9 & 3u) < UI_SWITCH_KEYS_COUNT ? perf >> 9 & 3u : 0u);   /* 1.4.3: "Klawisze po Create + trójkąt" */
    ops->refresh_120 = (uint8_t)(perf >> 11 & 1u);   /* 1.4.4: "Wyjście 120 Hz" of games on Domyślne */
    unsigned long long light = atomic_load(&o->cover_light);   /* 1.4.5: the cover's colour for "Light bar: Jak konsola" */
    ops->cover_light_appid = (uint32_t)(light >> 32); ops->cover_light = (uint32_t)light;
    if (ops->cover_light > 0xFFFFFFu) ops->cover_light_appid = 0, ops->cover_light = GAME_COVER_LIGHT_NONE;
}
static void publish_failure(NetOps *o, const GameLaunchReport *r)
{
    if (!o->progress_ready) return;
    pthread_mutex_lock(&o->progress_lock);
    o->progress.stage = (uint8_t)(r->stage > 0 && r->stage < UI_LAUNCH_STAGE_COUNT ? r->stage : 0);
    o->progress.done = o->progress.total = 0;
    snprintf(o->progress.reason, sizeof(o->progress.reason), "%s", r->reason);
    o->progress.online_stage = r->online_stage;
    o->progress.reason_code = r->reason_code;   /* resolved in the active language by the screens (i18n_code_text) */
    pthread_mutex_unlock(&o->progress_lock);
}
static void publish_note(NetOps *o, const GameLaunchReport *r)
{
    if (!o->progress_ready) return;
    pthread_mutex_lock(&o->progress_lock);
    o->progress.note = (uint8_t)(r->online_ceg ? UI_LAUNCH_NOTE_CEG : r->online_scan_hint ? UI_LAUNCH_NOTE_SCAN :
                                  r->aow3_launcher ? UI_LAUNCH_NOTE_AOW3_GUEST :
                                  r->epic_offline ? UI_LAUNCH_NOTE_EPIC_OFFLINE : r->licence_cached || r->appinfo_cached ? UI_LAUNCH_NOTE_CACHED_LICENCE : UI_LAUNCH_NOTE_NONE);
    pthread_mutex_unlock(&o->progress_lock);
}
static void progress_reset(NetOps *o)
{
    if (!o->progress_ready) return;
    pthread_mutex_lock(&o->progress_lock);
    memset(&o->progress, 0, sizeof(o->progress));
    pthread_mutex_unlock(&o->progress_lock);
}
/* Serialize with download jobs (including verify and local moves) and LAN writers only for the IO command. */
static int net_config_run(void *context, GameConfig *editor, const GameConfigJob *job)
{
    NetOps *o = context;
    RuntimeJournal pending;
    /* Also cover an accepted launch after the UI timed out waiting for the title to close. */
    if (runtime_journal_pending(&pending) != 1 || !o->downloads || download_online_reserve(o->downloads, 1)) return CONFIG_BUSY;
    int rc = CONFIG_BUSY;
    if (!lan_fs_try_write()) {
        char game[STORAGE_PATH_MAX], prefix[APP_PATHS_MAX];
        DownloadAppState state;
        if (!download_app_state(o->downloads, job->appid, &state) && state.queued < 0) {
            rc = CONFIG_MISSING;
            if (!gl_locate(o, job->appid, game, sizeof(game)) &&
                !app_paths_build(APP_PATH_PW_PREFIX, job->appid, NULL, prefix, sizeof(prefix)))
                rc = game_config_run(editor, job, game, prefix, app_paths_private_root());
        }
        lan_fs_end_write();
    }
    (void)download_online_reserve(o->downloads, 0);
    return rc;
}
/* "Profil gry" pickers (worker): .exe files and folders of the installed game. */
_Static_assert(UI_PICK_MAX == GAME_LAUNCH_PICK_MAX, "picker sizes");
static int net_profile_files(void *context, uint32_t appid, UiProfileFiles *out)
{
    NetOps *o = context;
    GameLaunchOps ops;
    gl_ops(o, &ops);
    GameLaunchFiles *f = memory_calloc(1, sizeof(*f));
    if (!f) { errno = ENOMEM; return -1; }
    int rc = game_launch_list_files(&ops, appid, f), error = errno;
    memset(out, 0, sizeof(*out));
    if (!rc) {
        out->file_count = f->file_count; out->dir_count = f->dir_count; out->files_total = f->files_total; out->dirs_total = f->dirs_total;
        for (unsigned i = 0; i < f->file_count && i < UI_PICK_MAX; ++i) {
            memcpy(out->files[i].path, f->files[i].path, sizeof(out->files[i].path));
            out->files[i].size = f->files[i].size; out->files[i].role = f->files[i].role; out->files[i].arch = f->files[i].arch;
        }
        for (unsigned i = 0; i < f->dir_count && i < UI_PICK_MAX; ++i) memcpy(out->dirs[i], f->dirs[i], sizeof(out->dirs[i]));
    }
    memory_free(f);
    errno = error;
    return rc;
}
/* "Język gry" (worker): the game's languages for the picker (game_launch_languages; the stored list of the last online
 * start, the language depots of the launch data, else Steam's appinfo). */
_Static_assert(UI_LANGUAGE_CHOICES == GAME_LANGUAGE_CHOICES, "game language indices");
static int net_game_languages(void *context, uint32_t appid, UiGameLanguages *out)
{
    NetOps *o = context;
    GameLaunchOps ops;
    gl_ops(o, &ops);
    GameLanguageInfo *info = memory_calloc(1, sizeof(*info));
    if (!info) { errno = ENOMEM; return -1; }
    int rc = game_launch_languages(&ops, appid, 1, info), error = errno;
    memset(out, 0, sizeof(*out));
    out->appid = appid;
    if (!rc) { out->supported = info->supported; out->source = info->source; }
    memory_free(info);
    errno = error;
    return rc;
}
static void net_language_changed(void *context, uint32_t appid)
{
    NetOps *o = context;
    if (o->downloads) (void)download_game_language_changed(o->downloads, appid);
}
/* Stages 1-8 (worker): everything up to the installed .profile. */
static int system_blocks(NetOps *o);
static int net_launch_preflight(void *context, uint32_t appid, int continuation, int *error)
{
    NetOps *o = context;
    if (system_blocks(o)) { *error = UI_LAUNCH_E_BUSY; return -1; }
    GameLaunchOps ops;
    gl_ops(o, &ops);
#if PS5PCGL_STEAM_ONLINE
    ops.tile=launch_request_appid==appid&&launch_request_exit;
#endif
    progress_reset(o);   /* o->cancel is armed by the bridge for this session (net_launch_arm) */
    o->prepared_appid = 0;
    GameLaunchReport r;
    if (continuation) ops.handoff = &o->handoff;
    int rc = game_launch_prepare(&ops, appid, &o->cancel, &r);
    if (continuation) memset(&o->handoff, 0, sizeof(o->handoff));
    if (r.error == GAME_LAUNCH_E_RUNTIME_MISSING) atomic_store(&o->runtime_state, UI_RUNTIME_MISSING);
    else if (r.error == GAME_LAUNCH_E_RUNTIME_DAMAGED && r.stage == GAME_LAUNCH_STAGE_RUNTIME) atomic_store(&o->runtime_state, UI_RUNTIME_OUTDATED);
    else if (r.stage > GAME_LAUNCH_STAGE_RUNTIME) {
        atomic_store(&o->runtime_pad_switch, r.pad_switch);
        atomic_store(&o->runtime_caps, r.caps); atomic_store(&o->runtime_caps_known, 1);
        atomic_store(&o->runtime_state, UI_RUNTIME_READY);
    }
    if (rc) { publish_failure(o, &r); *error = launch_error(r.error); return -1; }
    o->prepared = r; o->prepared_appid = appid; publish_note(o, &r);
    return 0;
}
/* Stage 9 (worker): profiles.lst + runtime_launch_start. Origin TILE when
 * the app was started by this game's tile with --exit-after-game. */
static int net_launch_start(void *context, uint32_t appid, int *error)
{
    NetOps *o = context;
    if (system_blocks(o)) { *error = UI_LAUNCH_E_BUSY; return -1; }
    if (o->prepared_appid != appid && net_launch_preflight(context, appid, 0, error)) return -1;
    GameLaunchOps ops;
    gl_ops(o, &ops);
    int origin = launch_request_appid == appid && launch_request_exit ? RUNTIME_ORIGIN_TILE : RUNTIME_ORIGIN_LIBRARY;
    GameLaunchReport r;
    int rc = game_launch_start(&ops, appid, origin, &o->prepared, &r);
    if (rc) { publish_failure(o, &r); *error = launch_error(r.error); return -1; }
    o->prepared_appid = 0; publish_note(o, &r);
    return 0;
}
static void net_launch_progress(void *context, UiLaunchProgress *out)
{
    NetOps *o = context;
    memset(out, 0, sizeof(*out));
    if (!o->progress_ready) return;
    pthread_mutex_lock(&o->progress_lock);
    *out = o->progress;
    pthread_mutex_unlock(&o->progress_lock);
}
#if PS5PCGL_STEAM_ONLINE
static void net_abandon(void *ctx,uint32_t app)
{
    NetOps *o=ctx;GameLaunchOps ops;
    if(o->prepared_appid==app&&o->prepared.online){gl_ops(o,&ops);game_launch_abandon(&ops,app);o->prepared_appid=0;}
}
#endif
static void net_launch_cancel(void *context) { NetOps *o = context; atomic_store(&o->cancel, 1); }
static void net_launch_arm(void *context) { NetOps *o = context; atomic_store(&o->cancel, 0); }
/* The launch asked by the app's arguments starts once the account, its
 * catalog and the install table are ready (or after the wait). */
static uint32_t net_launch_auto(void *context, const NetworkStatus *n, uint64_t now)
{
    NetOps *o = context;
    /* Called only after recovery. Keep auto_appid set once dispatched, even on cancellation. */
    if (!o->auto_appid && o->handoff.appid) { o->auto_appid = o->handoff.appid; o->auto_pending = 1; }
    if (!o->auto_pending) return 0;
    if (!o->auto_since) o->auto_since = now ? now : 1;
    /* Items 6/15: the game's provider - a Steam game once its account is known (signed in: with the queue's account;
     * 7 offline: the saved library), another provider's game once the library holds it (no Steam account needed). */
    int steam = GAME_ID_IS_STEAM(o->auto_appid);
    int ready = n && o->downloads && o->queue.ready && network_owns_app(o->network, o->auto_appid) >= 0 &&
                (steam ? network_steam_known(n) && (n->auth_state != 3 || o->queue.account_ready) : network_library_usable(n));
    /* A local game: the "Lokalne" worker's first scan finished and its part holds the game (another provider's catalog
     * committed first answers 0, not -1, for an id the local part has not attached yet). */
    if (ready && GAME_ID_PROVIDER(o->auto_appid) == PROVIDER_LOCAL) {
        LocalStatus ls; local_library_status(o->local, &ls);
        ready = o->local && ls.ready && network_owns_app(o->network, o->auto_appid) == 1;
    }
    if (!ready && now - o->auto_since < UI_NET_AUTO_LAUNCH_WAIT_MS) return 0;
    o->auto_pending = 0;
    return o->auto_appid;
}
/* 1.4.5, worker: the result screen's memory fix answer (docs/GAME_PROFILES.md "Poprawka pamięci po awarii"). */
static int net_memory_fix(void *context, uint32_t appid, int accept) { (void)context; return game_launch_memory_fix(appid, accept); }
static int net_launch_recover(void *context, UiLaunchReport *out)
{
    NetOps *o = context;
    RuntimeJournal journal;
    RuntimeSessionReport report;
    memset(&journal, 0, sizeof(journal));
    memset(&report, 0, sizeof(report));
    /* Back after a game: a running Steam presence payload reports "not playing" and logs off before our session. */
    int blocked = game_launch_presence_stop();
    int rc = runtime_launch_recover(runtime_launch_native_backend(), return_set ? &return_args : NULL, &journal, &report);
    if (rc) return rc;
    /* 1.4.5: the memory fix question (Wine 1260's refusal soon after the start), before the finish rewrites the log */
    int memory_offer = game_launch_memory_offer(NULL, &journal, &report) == 1;   /* NULL: the app's runtime folder (gl_ops sets none) */
    uint8_t console_model = 0, changes = 0;
    /* A pending journal found during an unrelated startup must never launch a game. */
    int returning = return_set && !launch_request_appid && !strcmp(journal.session, return_args.session);
    (void)game_launch_finish(&journal, &report, &console_model, &changes, returning ? &o->handoff : NULL);
    static const uint8_t outcomes[RUNTIME_OUTCOME_COUNT] = {UI_OUTCOME_UNKNOWN, UI_OUTCOME_CLEAN, UI_OUTCOME_CRASH,
        UI_OUTCOME_NO_FRAME, UI_OUTCOME_CLOSE_TIMEOUT, UI_OUTCOME_START_FAILED, UI_OUTCOME_NO_LOG};
    memset(out, 0, sizeof(*out));
    out->playing_blocked = blocked && GAME_ID_IS_STEAM(journal.appid);
    out->appid = journal.appid; out->console_model = console_model; out->memory_offer = (uint8_t)memory_offer;
    out->session_changes = changes;
    out->continuation = o->handoff.appid != 0;
    out->online_start_stage=report.found?report.online_start_stage:0;
    out->online_failure=report.found?report.online_failure:0;
    out->launcher_exit = report.found && report.launcher_exit;
    out->content = report.content;
    out->outcome = journal.outcome >= 0 && journal.outcome < RUNTIME_OUTCOME_COUNT ? outcomes[journal.outcome] : UI_OUTCOME_UNKNOWN;
    if (journal.state == RUNTIME_STATE_FAILED) out->outcome = UI_OUTCOME_START_FAILED;
    out->started_at = journal.started_at; out->ended_at = journal.ended_at;
    /* B3 (docs/PLAYTIME.md "Czas gry po sesji"): the new playtime without "Odśwież bibliotekę" - Steam: a light read on the
     * account worker (~10 s, again ~60 s); Epic: the queued sessions reported also with Epic Cloud off (never twice). */
    if (o && journal.appid && out->outcome != UI_OUTCOME_START_FAILED) {
        if (GAME_ID_IS_STEAM(journal.appid)) {
#if PS5PCGL_STEAM_ONLINE
            if(!online_recent(journal.appid))
#endif
                (void)network_playtime_after_session(o->network, journal.appid, journal.started_at);
        }
        else if (GAME_ID_PROVIDER(journal.appid) == PROVIDER_EPIC && o->epic) epic_account_playtime_after_session(o->epic);
    }
    return 0;
}
/* Start-up upkeep (worker, once the install table exists): runtime state and
 * capabilities for the screens, stale profiles.lst lines. */
static int net_launch_cleanup(void *context)
{
    NetOps *o = context;
    if (!o->downloads) return -1;
    uint32_t revision = 0; unsigned count = 0;
    if (download_install_table(o->downloads, &revision, NULL, 0, &count) == 1) return 1;   /* start-up scan still running */
    if (o->local) { LocalStatus ls; local_library_status(o->local, &ls); if (!ls.ready) return 1; }   /* local games keep their profiles.lst lines */
    if (app_paths_root_kind() != APP_ROOT_DATA) return 0;   /* no /data grant: no runtime, no profiles.lst */
    RuntimeInfo info;
    memset(&info, 0, sizeof(info));
    int status = runtime_check(NULL, RUNTIME_CHECK_QUICK, &info);
    if (status == RUNTIME_STATUS_MISSING) atomic_store(&o->runtime_state, UI_RUNTIME_MISSING);
    else if (status == RUNTIME_STATUS_OK) {
#if PS5PCGL_STEAM_ONLINE
        atomic_store(&o->steam_online,info.steam_online&&(info.capabilities&RUNTIME_CAP_CHILD_PROCESSES));
#endif
        atomic_store(&o->runtime_pad_switch, info.pad_switch);
        atomic_store(&o->runtime_caps, info.capabilities); atomic_store(&o->runtime_caps_known, 1);
        atomic_store(&o->runtime_state, UI_RUNTIME_READY);
        if (o->progress_ready) {
            pthread_mutex_lock(&o->progress_lock);
            memcpy(o->report_runtime_version, info.version, sizeof(o->report_runtime_version));
            pthread_mutex_unlock(&o->progress_lock);
        }
    } else if (status > 0) atomic_store(&o->runtime_state, UI_RUNTIME_OUTDATED);
    GameLaunchOps ops;
    gl_ops(o, &ops);
    unsigned dropped = 0;
    return game_launch_profiles_cleanup(&ops, &dropped) < 0 ? -1 : 0;
}
/* ---------- runtime .37: Ustawienia's frame limit and performance overlay ---------- */
static void net_perf(void *context, unsigned packed)
{
    NetOps *o = context;
    atomic_store(&o->perf, packed);
}
/* 1.4.5: the menu's light bar colour of a game's cover for its next launch (docs/GAME_PAD.md "Light bar w kolorze okładki") */
static void net_cover_light(void *context, uint32_t appid, uint32_t rgb)
{
    NetOps *o = context;
    atomic_store(&o->cover_light, appid && rgb <= 0xFFFFFFu ? (unsigned long long)appid << 32 | rgb : (unsigned long long)GAME_COVER_LIGHT_NONE);
}
/* ---------- game language ---------- */
static void net_language(void *context, const char *language)
{
    NetOps *o = context;
    unsigned index = steamworks_language_index(language);
    atomic_store(&o->language, index);
    if (o->downloads) (void)download_set_language(o->downloads, index ? language : NULL);
}
/* The manager refreshes drives on hot-plug, even when the storage picker is closed. */
static const StorageTargetList *net_install_targets(void *context)
{
    NetOps *o = context;
    if (!o->downloads || !o->queue.ready) return NULL;
    if (!o->dm_targets.count || o->targets_revision != o->queue.revision) {
        download_storage_targets(o->downloads, &o->dm_targets);
        o->targets_revision = o->queue.revision;
    }
    return &o->dm_targets;
}
static int net_install_table(void *context, uint32_t *revision, InstallScanEntry *out, unsigned capacity, unsigned *count)
{
    NetOps *o = context;
    if (!o->local) {
        if (!o->downloads) { *count = 0; return 1; }   /* no download manager: no installs known */
        int rc = download_install_table(o->downloads, revision, out, capacity, count);
        return rc < 0 ? 1 : rc;
    }
    /* With local games: the download manager's last table (kept here) + the present local games, one combined revision. */
    *count = 0;
    if (o->downloads) {
        unsigned n = 0; uint32_t r = o->dm_revision;
        int rc = download_install_table(o->downloads, &r, o->dm_table, UI_INSTALLED_MAX, &n);
        if (rc == 0) { o->dm_revision = r; o->dm_count = n < UI_INSTALLED_MAX ? n : UI_INSTALLED_MAX; o->dm_valid = 1; }
    } else o->dm_valid = 1;
    /* Not before the download manager's start-up scan: a table of the local games alone would make titles_keep drop the
     * kept titles of installed games of a signed-out provider (names that cannot be rebuilt) and hide those installs. */
    if (!o->dm_valid) return 1;
    LocalStatus ls; local_library_status(o->local, &ls);
    uint32_t combined = (o->dm_revision * 2654435761u) ^ (ls.revision * 40503u) ^ ((uint32_t)ls.ready << 30) ^ 0x5a5au;
    if (combined == *revision) return 2;
    unsigned n = o->dm_count < capacity ? o->dm_count : capacity;
    if (n) memcpy(out, o->dm_table, n * sizeof(*out));
    unsigned added = local_library_scan_entries(o->local, out + n, capacity - n);
    /* Local games that do not fit (UI_INSTALLED_MAX shared with the download manager's installs): counted for the
     * details screen and diagnostics (code 14) instead of a game silently left without "Graj". */
    uint32_t overflow = ls.games > added ? ls.games - added : 0;
    if (overflow != o->local_overflow) { if (overflow) diag_emit(DIAG_LOCAL_SCAN, 14, (int)overflow); o->local_overflow = overflow; }
    n += added;
    *count = n; *revision = combined;
    return 0;
}
/* "Lokalne" (UI thread): the worker's state and "Odśwież". */
static void net_local_status(void *context, UiLocal *out)
{
    NetOps *o = context; LocalStatus s; local_library_status(o->local, &s);
    out->scanning = (uint8_t)(s.scanning != 0); out->ready = (uint8_t)(s.ready != 0);
    out->games = s.games; out->roots_usb = s.roots_usb; out->no_exe = s.no_exe; out->unsupported = s.unsupported;
    out->overflow = o->local_overflow;
}
static unsigned net_offline_rows(void *context,OfflineRow *rows,unsigned cap,int *scanning){
    NetOps *o=context;return download_offline_rows(o->downloads,rows,cap,scanning);
}
static int net_local_rescan(void *context) { NetOps *o = context; return local_library_command(o->local, LOCAL_CMD_RESCAN); }
/* ---------- "Dostęp przez sieć" (1.4.5, lan_web.c) ---------- */
/* Server thread: names of the present local games (snapshot copies under the library's lock), cut at a UTF-8 boundary. */
static unsigned net_lan_web_games(void *context, LanWebGame *out, unsigned capacity)
{
    NetOps *o = context; uint32_t ids[LAN_WEB_GAMES_MAX];
    unsigned n = local_library_ids(o->local, ids, capacity < LAN_WEB_GAMES_MAX ? capacity : LAN_WEB_GAMES_MAX), k = 0;
    for (unsigned i = 0; i < n; ++i) {
        LocalMetaInfo info;
        if (local_library_meta_info(o->local, ids[i], &info)) continue;
        size_t len = strnlen(info.name, sizeof(info.name)); if (len >= sizeof(out[k].name)) len = sizeof(out[k].name) - 1;
        while (len && ((unsigned char)info.name[len] & 0xc0u) == 0x80u) --len;   /* never half a character */
        memcpy(out[k].name, info.name, len); out[k].name[len] = 0; out[k].root = info.root_kind == LOCAL_ROOT_DATA ? 0 : 1; ++k;
    }
    return k;
}
static int net_lan_web_rescan(void *context) { NetOps *o = context; return local_library_command(o->local, LOCAL_CMD_RESCAN); }
static void net_lan_web_request_off(NetOps *o)
{
    lan_web_request_stop(o->lan_web);
    net_wipe(o->lan_web_code, sizeof(o->lan_web_code)); memset(o->lan_web_url, 0, sizeof(o->lan_web_url)); memset(&o->lan_web_qr, 0, sizeof(o->lan_web_qr));
}
/* UI thread: harvest one snapshot and join only after the worker has closed all files and sockets. */
static void net_lan_web_poll(NetOps *o, LanWebStats *st)
{
    lan_web_stats(o->lan_web, st);
    if (!o->lan_web) return;
    if (st->error && !st->stopping) {
        diag_emit(DIAG_LOCAL_SCAN, 42, st->error); o->lan_web_failed = 1;
        net_lan_web_request_off(o); st->stopping = 1;
    }
    if (!st->finished) return;
    diag_emit(DIAG_LOCAL_SCAN, 43, (int)(st->files > 1000000u ? 1000000u : st->files));
    lan_web_stop(o->lan_web); o->lan_web = NULL;
    net_lan_web_request_off(o);
}
static int net_lan_web_stop_for_launch(void *context)
{
    NetOps *o = context; LanWebStats st;
    net_lan_web_poll(o, &st);
    if (!o->lan_web) return 0;
    if (!st.stopping) { diag_emit(DIAG_LOCAL_SCAN, 44, 0); net_lan_web_request_off(o); }
    return 1;
}
static int net_lan_web_set(void *context, int on)
{
    NetOps *o = context;
    if (!on) { net_lan_web_request_off(o); o->lan_web_failed = 0; return 0; }
    LanWebStats st; net_lan_web_poll(o, &st);
    if (o->lan_web) { if (st.stopping) { errno = EBUSY; return -1; } return 0; }
    /* internal drive: only with the private local folder on /data (local_library got it); its import root is a sibling */
    const char *local_dir = local_library_local_dir(o->local), *parent = app_paths_private_root();
    LanWebConfig c = {parent, local_dir, i18n_builtin_language() == I18N_LANG_PL ? I18N_LANG_PL : I18N_LANG_EN,
                      net_lan_web_games, net_lan_web_rescan, o};
    o->lan_web = lan_web_start(&c, o->lan_web_url, sizeof(o->lan_web_url), o->lan_web_code, sizeof(o->lan_web_code));
    if (!o->lan_web) {
        int e = errno; o->lan_web_failed = 1; diag_emit(DIAG_LOCAL_SCAN, 40, e);
        net_lan_web_request_off(o);
        errno = e; return -1;
    }
    if (lan_web_enable_ftp(o->lan_web)) diag_emit(DIAG_LOCAL_SCAN, 45, errno);
    o->lan_web_failed = 0;
    if (qr_generate_lan_web(o->lan_web_url, &o->lan_web_qr)) memset(&o->lan_web_qr, 0, sizeof(o->lan_web_qr));
    diag_emit(DIAG_LOCAL_SCAN, 41, 0);   /* 41: lan_web started (no address, no code) */
    return 0;
}
static void net_lan_web_status(void *context, unsigned theme, UiLanWeb *out)
{
    NetOps *o = context; LanWebStats st; net_lan_web_poll(o, &st);
    out->state = o->lan_web ? (st.stopping ? UI_LAN_WEB_STOPPING : UI_LAN_WEB_ON) : o->lan_web_failed ? UI_LAN_WEB_FAILED : UI_LAN_WEB_OFF;
    if (out->state != UI_LAN_WEB_ON) return;
    lan_web_set_theme(o->lan_web, theme);
    memcpy(out->url, o->lan_web_url, sizeof(out->url) < sizeof(o->lan_web_url) ? sizeof(out->url) : sizeof(o->lan_web_url)); out->url[sizeof(out->url) - 1] = 0;
    memcpy(out->code, o->lan_web_code, sizeof(o->lan_web_code)); out->qr = o->lan_web_qr;
    lan_web_ftp_address(o->lan_web, out->ftp_url, sizeof(out->ftp_url));
    out->ftp_uploading = (uint8_t)(st.ftp_uploading != 0);
    out->ftp_unavailable = (uint8_t)!out->ftp_url[0];
    out->uploading = (uint8_t)(st.uploading != 0); out->locked = (uint8_t)(st.locked != 0); out->files = st.files; out->adds = st.adds;
}
/* ---------- Home tiles ---------- */
static int net_tile_create(void *context, uint32_t appid, const char *name, const uint32_t *cover, int user)
{
    NetOps *o = context;
    GameLaunchOps ops;
    gl_ops(o, &ops);
    PsfwdTileReport report;
    /* "Utwórz kafelek": the player's choice ends an earlier "Usuń kafelek" (docs/GAME_TILES.md; game_launch_tile builds the
     * tile as automatic, which an opt-out refuses with ECANCELED). The automatic queue keeps the opt-out. */
    if (user && psfwd_tile_optout_get(appid, NULL) != 0 && psfwd_tile_optout_set(appid, 0, NULL)) return -1;
    return game_launch_tile(&ops, appid, name, cover, cover ? COVER_WIDTH : 0, cover ? COVER_HEIGHT : 0, &report);
}
/* Home tile state (worker; ShadowMountPlus answers in up to 5 s) and "Usuń kafelek" (docs/GAME_TILES.md section 2). */
static int net_tile_status(void *context, uint32_t appid)
{
    (void)context;
    SmpClient smp;
    smp_client_init(&smp, local_net_default());
    PsfwdTileStatus st;
    memset(&st, 0, sizeof(st));
    if (psfwd_tile_status(appid, &smp, &st)) return -1;
    switch (st.state) {
    case PSFWD_TILE_NONE: return st.user_removed == 1 ? UI_TILE_REMOVED : UI_TILE_NONE;
    case PSFWD_TILE_READY: return UI_TILE_READY;
    case PSFWD_TILE_PENDING: case PSFWD_TILE_UNREGISTERED: return UI_TILE_PENDING;
    case PSFWD_TILE_COLLISION: return UI_TILE_COLLISION;
    case PSFWD_TILE_LEFTOVER: return UI_TILE_LEFTOVER;
    default: return UI_TILE_SILENT;
    }
}
static int net_tile_remove(void *context, uint32_t appid)
{
    (void)context;
    if (app_paths_root_kind() != APP_ROOT_DATA) { errno = EACCES; return -1; }
    SmpClient smp;
    smp_client_init(&smp, local_net_default());
    PsfwdTileReport report;
    return psfwd_tile_remove_user(appid, &smp, &report);
}
static uint32_t net_tile_wanted(void *context)
{
    NetOps *o = context;
    if (!o->tile_wanted_count) return 0;
    uint32_t appid = o->tile_wanted[0];
    memmove(o->tile_wanted, o->tile_wanted + 1, (o->tile_wanted_count - 1) * sizeof(o->tile_wanted[0]));
    --o->tile_wanted_count;
    return appid;
}
#ifdef UI_BRIDGE_NET_TEST
/* Host test hook: 0 = launch preflight, 1 = runtime start, with the download manager stub. */
static struct DownloadManager *test_downloads;
static NetworkClient *test_network;
int ui_bridge_net_test_launch(int which, uint32_t appid, int *error)
{
    NetOps o;
    memset(&o, 0, sizeof(o));
    o.downloads = test_downloads; o.network = test_network;
    o.progress_ready = !pthread_mutex_init(&o.progress_lock, NULL);
    int rc = which ? net_launch_start(&o, appid, error) : net_launch_preflight(&o, appid, 0, error);
    if (o.progress_ready) pthread_mutex_destroy(&o.progress_lock);
    return rc;
}
uint32_t ui_bridge_net_test_auto(struct LocalLibrary *local, uint32_t appid, const NetworkStatus *n, uint64_t now)
{
    NetOps o;
    memset(&o, 0, sizeof(o));
    o.downloads = test_downloads; o.network = test_network; o.local = local; o.queue.ready = 1;
    o.auto_pending = 1; o.auto_appid = appid; o.auto_since = now;
    return net_launch_auto(&o, n, now);
}
#endif
/* Epic playtime (docs/PLAYTIME.md): process-wide hooks of the library sync (read), the catalog (apply), the
 * after-session Cloud thread (report) and the HTTPS transport. Set as early as the Epic account is known (its worker may
 * already run: the pointers are atomic; a sync before this only lacks playtime). Host harnesses stub those modules. */
static void playtime_hooks(void)
{
#ifndef UI_BRIDGE_NET_TEST
    epic_playtime_set_dir(app_paths_private_root());
    epic_playtime_set_transport(epic_cloud_transport_https);
    epic_library_set_playtime(epic_playtime_library_hook);
    network_set_playtime_hook(epic_playtime_apply);
    download_set_playtime_hook(epic_playtime_after_session);
    epic_account_set_playtime_hook(epic_playtime_after_session);   /* B3: also without Epic Cloud */
#endif
}
void ui_bridge_net_set_epic(EpicAccount *epic) { epic_request = epic; if (epic) playtime_hooks(); }
/* Konto Epic Games (UI thread): the account worker's status; the QR modules are made only when a payload changes. */
static void net_epic_status(void *context, UiEpic *out)
{
    NetOps *o = context;
    EpicAccountStatus *s = &o->epic_status;
    epic_account_status(o->epic, s);
    out->session_ready = s->state == PROVIDER_AUTH_SIGNED_IN && epic_account_ready(o->epic);
    out->state = (uint8_t)s->state; out->phase = (uint8_t)s->phase; out->error = (uint8_t)s->error; out->sync = (uint8_t)s->sync;
    out->storage = (uint8_t)s->storage; out->expires_at = s->expires_at; out->synchronized_at = s->synchronized_at;
    out->games = s->games; out->dlc = s->dlc; out->unsupported = s->unsupported; out->attached = s->attached;
    out->sync_step = s->sync_step; out->sync_done = s->sync_done; out->sync_total = s->sync_total;
    memcpy(out->user_code, s->user_code, sizeof(out->user_code) < sizeof(s->user_code) ? sizeof(out->user_code) : sizeof(s->user_code));
    out->user_code[sizeof(out->user_code) - 1] = 0;
    memcpy(out->display_name, s->display_name, sizeof(out->display_name)); out->display_name[sizeof(out->display_name) - 1] = 0;
    if (strcmp(s->qr, o->epic_qr_text)) {
        memcpy(o->epic_qr_text, s->qr, sizeof(o->epic_qr_text)); o->epic_qr_text[sizeof(o->epic_qr_text) - 1] = 0;
        if (!o->epic_qr_text[0] || qr_generate_https(o->epic_qr_text, &o->epic_qr)) memset(&o->epic_qr, 0, sizeof(o->epic_qr));
    }
    out->qr = o->epic_qr;
    if (!o->epic_code_qr_ready) {
        o->epic_code_qr_ready = 1;
        if (qr_generate_https(epic_account_code_url(), &o->epic_code_qr)) memset(&o->epic_code_qr, 0, sizeof(o->epic_code_qr));
    }
    out->code_qr = o->epic_code_qr;
    net_wipe(s, sizeof(*s));
}
static int net_epic_command(void *context, int command, const char *text)
{
    NetOps *o = context;
    return epic_account_command(o->epic, command, text);
}
/* Konto GOG (UI thread): the account worker's status; the LAN page QR is made only when its address changes. */
static void net_gog_status(void *context, UiGog *out)
{
    NetOps *o = context;
    GogAccountStatus *s = &o->gog_status;
    gog_account_status(o->gog, s);
    out->session_ready = s->state == PROVIDER_AUTH_SIGNED_IN && gog_account_ready(o->gog);
    out->state = (uint8_t)s->state; out->phase = (uint8_t)s->phase; out->error = (uint8_t)s->error; out->sync = (uint8_t)s->sync;
    out->storage = (uint8_t)s->storage; out->expires_at = s->expires_at; out->synchronized_at = s->synchronized_at;
    out->games = s->games; out->dlc = s->dlc; out->unsupported = s->unsupported; out->attached = s->attached;
    out->sync_step = s->sync_step; out->sync_done = s->sync_done; out->sync_total = s->sync_total;
    out->lan_posts = (uint8_t)(s->lan_posts > 255 ? 255 : s->lan_posts);
    memcpy(out->display_name, s->display_name, sizeof(out->display_name)); out->display_name[sizeof(out->display_name) - 1] = 0;
    memcpy(out->lan_url, s->qr, sizeof(out->lan_url)); out->lan_url[sizeof(out->lan_url) - 1] = 0;
    if (strcmp(s->qr, o->gog_qr_text)) {
        memcpy(o->gog_qr_text, s->qr, sizeof(o->gog_qr_text)); o->gog_qr_text[sizeof(o->gog_qr_text) - 1] = 0;
        if (!o->gog_qr_text[0] || qr_generate_lan(o->gog_qr_text, &o->gog_qr)) memset(&o->gog_qr, 0, sizeof(o->gog_qr));
    }
    out->qr = o->gog_qr;
    if (!o->gog_login_qr_ready) {
        o->gog_login_qr_ready = 1;
        if (qr_generate_https(gog_account_login_url(), &o->gog_login_qr)) memset(&o->gog_login_qr, 0, sizeof(o->gog_login_qr));
    }
    out->login_qr = o->gog_login_qr;
    net_wipe(s, sizeof(*s));
}
static int net_gog_command(void *context, int command, const char *text)
{
    NetOps *o = context;
    return gog_account_command(o->gog, command, text);
}
void ui_bridge_net_set_launch(uint32_t appid, int exit_after_game)
{
    launch_request_appid = appid;
    launch_request_exit = appid && exit_after_game ? 1 : 0;
}
void ui_bridge_net_set_return(int from_runtime, const char *session, int has_exit, int exit_code)
{
    memset(&return_args, 0, sizeof(return_args));
    return_set = 0;
    if (!from_runtime || !session || strnlen(session, sizeof(return_args.session)) >= sizeof(return_args.session)) return;
    return_args.from_runtime = 1;
    memcpy(return_args.session, session, strlen(session));
    return_args.has_exit = has_exit ? 1 : 0; return_args.exit_code = exit_code;
    return_set = 1;
}
int ui_bridge_net_prefs_load(UiPrefs *out)
{
    if (!out) { errno = EINVAL; return -1; }
    memset(out, 0, sizeof(*out));
    out->state = UI_PREFS_LOADED;
    unsigned char data[UI_PREFS_FILE_SIZE];
    size_t size = 0;
    UiPrefs read;
    int rc = 1;
    if (!net_favorites_read(NULL, UI_PREFS_FILE, data, sizeof(data), &size) && !ui_prefs_decode(data, size, &read)) { *out = read; rc = 0; }
    /* runtime .37: ui-perf.bin on top, independent of ui-prefs.bin (a missing or invalid ui-prefs.bin keeps a valid
     * ui-perf.bin; absent, newer or corrupt ui-perf.bin: the defaults; decode writes only on success) */
    unsigned char perf[UI_PREFS_FILE_SIZE];
    size_t perf_size = 0;
    if (!net_favorites_read(NULL, UI_PREFS_PERF_FILE, perf, sizeof(perf), &perf_size)) (void)ui_prefs_perf_decode(perf, perf_size, out);
    /* 1.4.4: ui-hz.bin ("Wyjście 120 Hz"); absent or corrupt: off */
    perf_size = 0;
    if (!net_favorites_read(NULL, UI_PREFS_HZ_FILE, perf, sizeof(perf), &perf_size)) (void)ui_prefs_hz_decode(perf, perf_size, out);
    perf_size = 0;
    if (!net_favorites_read(NULL, UI_PREFS_EXT_FILE, perf, sizeof(perf), &perf_size)) (void)ui_prefs_ext_decode(perf, perf_size, out);
    return rc;
}
static int net_action(void *context, const UiIntent *in, const char *name)
{
    NetOps *o = context;
    DownloadManager *dm = o->downloads;
    if (!in) { errno = EINVAL; return -1; }
    switch (in->kind) {
    case UI_INTENT_UPDATES_CHECK: if (!dm) break; return download_check_updates(dm,0);
    case UI_INTENT_UPDATES_CANCEL: if (!dm) break; return download_updates_cancel(dm);
    case UI_INTENT_UPDATES_TOGGLE: if (!dm) break; return download_updates_select(dm,in->appid);
    case UI_INTENT_UPDATES_ENQUEUE: if (!dm) break; return download_updates_enqueue(dm,in->value!=0);
    case UI_INTENT_CDN_SELECT: if (!dm) break; return download_cdn_select(dm,in->appid,in->value);
    case UI_INTENT_CDN_TEST: if (!dm) break; return download_cdn_test(dm,in->appid);
    case UI_INTENT_INSTALL: if (!dm) break; return download_enqueue_install(dm, in->appid, in->value, name);
    /* The queue row keeps the game's title ("Untitled" otherwise, 2026-12-12). */
    case UI_INTENT_UPDATE: if (!dm) break; return download_enqueue_named(dm, in->appid, DL_OP_UPDATE, 0, 0, name);
    case UI_INTENT_VERIFY: if (!dm) break; return download_enqueue_named(dm, in->appid, DL_OP_VERIFY, 0, 0, name);
    case UI_INTENT_UNINSTALL: if (!dm) break;
        return download_enqueue_named(dm, in->appid, DL_OP_UNINSTALL, 0, in->value & UI_REMOVE_PURGE ? DL_ENQUEUE_PURGE : 0u, name);
    case UI_INTENT_MOVE: if (!dm) break; return download_enqueue_named(dm, in->appid, DL_OP_MOVE, in->value, 0, name);
    case UI_INTENT_PAUSE: if (!dm) break; return download_pause(dm, in->appid);
    case UI_INTENT_RESUME: if (!dm) break; return download_resume(dm, in->appid);
    case UI_INTENT_CANCEL: if (!dm) break; return download_cancel(dm, in->appid);
    case UI_INTENT_REFRESH_TARGETS: if (dm) download_storage_refresh(dm); return 0;
    /* Local games, stage 2 (docs/LOCAL_GAMES.md section 11): files through the download manager's queue, data through game_meta. */
    case UI_INTENT_OFFLINE_SCAN: if (!dm) break; return download_offline_refresh(dm);
    case UI_INTENT_OFFLINE_INSTALL: if (!dm) break; return download_enqueue_offline(dm,in->appid,in->value);
    case UI_INTENT_LOCAL_COPY: if (!dm) break; return download_enqueue_local(dm, in->appid, DL_OP_LOCAL_COPY, in->value, name);
    case UI_INTENT_LOCAL_MOVE: if (!dm) break; return download_enqueue_local(dm, in->appid, DL_OP_LOCAL_MOVE, in->value, name);
    case UI_INTENT_LOCAL_DELETE:   /* value UI_REMOVE_PURGE: "Usuń grę i dane" (docs/GAME_DATA_CLEANUP.md) */
        if (!dm) break;
        return download_enqueue_local_ex(dm, in->appid, DL_OP_LOCAL_DELETE, 0, name, in->value & UI_REMOVE_PURGE ? DL_ENQUEUE_PURGE : 0u);
    case UI_INTENT_META_PICK: if (!o->meta) break; return game_meta_pick(o->meta, in->appid, in->value);
    case UI_INTENT_META_UNMATCH: if (!o->meta) break; return game_meta_unmatch(o->meta, in->appid);
    case UI_INTENT_META_CLOSE: if (o->meta) game_meta_search_clear(o->meta); return 0;
    case UI_INTENT_DESC_RETRY: if (!o->meta) break; return game_meta_retry(o->meta, in->appid);
    default: break; /* TILE/PLAY/CLOUD/PROFILE/settings are handled by ui_bridge.c (tile_create, launch ops) */
    }
    errno = ENOSYS;
    return -1;
}
static void net_detail(void *context, uint32_t appid, UiGameDetail *d)
{
    NetOps *o = context;
    /* Description (docs/GAME_DESCRIPTIONS.md): asked once per game shown, cached on the disk; never a pending state for ever
     * (the worker answers MISSING after a failure or when the platform has none). */
    d->desc_state = UI_DESC_NONE; d->description[0] = 0;
    if (o->meta && appid) d->desc_state = (uint8_t)game_meta_description(o->meta, appid, d->description, sizeof(d->description));
    /* The tab "Opis": 16 KiB copied only when its revision changes (d is cleared when another game opens). */
    d->full_state = UI_DESC_NONE;
    if (o->meta && appid) { uint32_t rev = d->full_revision; d->full_state = (uint8_t)game_meta_full_description(o->meta, appid, d->full_description, sizeof(d->full_description), &rev); d->full_revision = rev; }
    else { d->full_revision = 0; d->full_description[0] = 0; }
    if (o->local && appid && GAME_ID_PROVIDER(appid) == PROVIDER_LOCAL) {
        LocalMetaInfo li;
        d->public_local_title = 0;
        if (!local_library_meta_info(o->local, appid, &li)) {
            d->local_match = li.match; d->local_renamed = li.renamed; d->local_no_match = li.no_match; d->local_root = li.root_kind;
            d->local_steam_appid = li.steam_appid;
            d->target_id = li.target_id;
            d->public_local_title = li.steam_appid && !li.renamed && strcmp(li.name, li.folder) && !strcmp(li.name, d->game.name);
        }
    }
    if (!o->downloads || !appid) return;
    DownloadAppState st;
    if (download_app_state(o->downloads, appid, &st)) return;
    if (game_id_steam_appid(appid)) {
        if (strcmp(d->branch, st.branch)) { d->required_bytes = 0; o->size_queried = 0; }
        memcpy(d->branch, st.branch, sizeof(d->branch));
        d->branch_missing = st.branch_missing;
    }
    if (st.size_known) { d->required_bytes = st.install_size; d->size_pending = 0; }
    /* Epic: the size comes with the manifest at install time (no query before it): "Rozmiar nieznany". */
    else if (GAME_ID_PROVIDER(appid) == PROVIDER_EPIC || GAME_ID_PROVIDER(appid) == PROVIDER_GOG) { d->size_pending = 0; d->size_unknown = 1; }
    else if (o->size_queried != appid) {
        /* Asynchronous appinfo query on the network worker; 1 = busy, retried next frame. */
        if (download_query_size(o->downloads, appid) == 0) o->size_queried = appid;
        d->size_pending = 1;
    } else d->size_pending = 1;
    d->update = st.update == DL_UPDATE_AVAILABLE ? 2 : st.update == DL_UPDATE_NONE ? 1 : 0;
    if (st.install_state != INSTALL_NONE) {
        d->target_id = st.target_id;
        if (st.size_on_disk) d->size_on_disk = st.size_on_disk;
        if (GAME_ID_PROVIDER(appid) == PROVIDER_STEAM) d->steam_path = st.steam_path;   /* L2 "Ścieżka Steam" (options.bin) */
        if (GAME_ID_PROVIDER(appid) == PROVIDER_GOG) d->galaxy = (st.epic_eos & GOG_INFO_GALAXY) != 0;   /* gog-game.bin (GOG_DESIGN 4.3) */
        else d->eos = (uint8_t)(st.epic_eos & EPIC_EOS_ANTICHEAT ? 2 : epic_eos_required(st.epic_eos) ? 1 : 0);
    }
    if (d->update == 2 && d->game.install == UI_INSTALL_INSTALLED) d->game.install = UI_INSTALL_UPDATE;
}
/* The default drive is a UI preference (ui-prefs.bin, ui_bridge.c); no other source. */
static uint32_t net_preferred_target(void *context) { (void)context; return 0; }

/* ---------- worker thread (blocking IO) ---------- */
static int net_favorites_read(void *context, const char *name, unsigned char *buffer, size_t capacity, size_t *size)
{
    (void)context;
    PrivateStore store;
    if (private_store_open(&store, app_paths_private_root(), "favorites.lock")) return -1;
    int rc = private_store_read(&store, name, buffer, capacity, size);
    int error = errno;
    private_store_close(&store);
    errno = error;
    return rc;
}
static int net_favorites_write(void *context, const char *name, const unsigned char *buffer, size_t size)
{
    (void)context;
    PrivateStore store;
    if (private_store_open(&store, app_paths_private_root(), "favorites.lock")) return -1;
    int rc = private_store_write(&store, name, buffer, size);
    int error = errno;
    private_store_close(&store);
    errno = error;
    return rc;
}
static int net_storage_refresh(void *context, StorageTargetList *list)
{
    (void)context;
    return storage_targets_refresh(list);
}
/* Profile worker only. Inspect a known path, never enumerate the tree. A missing root, a link in
 * the path or an I/O failure gives no evidence that a file below the game has gone missing. */
static int known_directory(char *path)
{
    struct stat st;
    if (path[0] != '/') return 0;
    for (char *p = path + 1; ; ++p) if (!*p || *p == '/') {
        char save = *p; *p = 0;
        int found = !lstat(path, &st);
        *p = save;
        if (!found) return 0;
        if (!S_ISDIR(st.st_mode)) return save ? 0 : -1;
        if (!save) return 1;
    }
}
static int missing_start_file(void *context, const GameProfile *p)
{
    char game[STORAGE_PATH_MAX], path[STORAGE_PATH_MAX]; struct stat st;
    if (!p->executable[0] && (!p->detected_valid || p->reason != GAME_REASON_NO_EXECUTABLE)) return 0;
    if (gl_locate(context, p->appid, game, sizeof(game)) || known_directory(game) != 1) return 0;
    if (!p->executable[0]) return 1;
    if (storage_relative_path_check(p->executable) != STORAGE_NAME_OK ||
        snprintf(path, sizeof(path), "%s/%s", game, p->executable) >= (int)sizeof(path)) return 0;
    for (char *s = path + strlen(game) + 1; ; ++s) if (*s == '/' || !*s) {
        char save = *s; *s = 0;
        if (lstat(path, &st)) return errno == ENOENT && known_directory(game) == 1;
        if (!save) return !S_ISREG(st.st_mode);
        if (!S_ISDIR(st.st_mode)) return 1;
        *s = save;
    }
}
/* Cloud may have made save directories before the first launch. Only a stamped prefix is
 * expected to contain both hives. A reset waiting for the next launch has no live prefix. */
static int broken_prefix(uint32_t appid)
{
    char root[APP_PATHS_MAX], path[APP_PATHS_MAX]; struct stat st;
    if (app_paths_root_kind() != APP_ROOT_DATA) return 0;
    if (app_paths_build(APP_PATH_PW_PREFIX, appid, NULL, root, sizeof(root))) return errno == EEXIST; /* conflicting prefix */
    int dir = known_directory(root);
    if (dir != 1) return dir < 0;   /* a file or link where the live prefix should be */
    if (snprintf(path, sizeof(path), "%s/drive_c", root) >= (int)sizeof(path)) return 0;
    if (lstat(path, &st)) {
        if (errno != ENOENT || snprintf(path, sizeof(path), "%s/system.reg", root) >= (int)sizeof(path)) return 0;
        return !lstat(path, &st) && S_ISREG(st.st_mode);
    }
    if (!S_ISDIR(st.st_mode)) return 1;
    if (snprintf(path, sizeof(path), "%s/" RUNTIME_STAMP, root) >= (int)sizeof(path) || lstat(path, &st)) return 0;
    if (!S_ISREG(st.st_mode)) return 1;
    const char *hives[] = {"system.reg", "user.reg"};
    for (unsigned i = 0; i < 2; ++i) {
        if (snprintf(path, sizeof(path), "%s/%s", root, hives[i]) >= (int)sizeof(path)) return 0;
        if (lstat(path, &st)) return errno == ENOENT;
        if (!S_ISREG(st.st_mode) || !st.st_size) return 1;
    }
    return 0;
}
static int net_profile_read(void *context, uint32_t appid, UiProfileSummary *out)
{
    char dir[APP_PATHS_MAX];
    if (app_paths_build(APP_PATH_GAME_PROFILES, 0, NULL, dir, sizeof(dir))) return -1;
    PrivateStore store;
    if (game_profile_store_open(&store, dir)) return -1;
    GameProfile *profile = memory_calloc(1, sizeof(*profile));
    int rc = -1, error = ENOMEM;
    if (profile) {
        rc = game_profile_load(&store, appid, profile);
        error = errno;
    }
    private_store_close(&store); /* release the profile lock before checking paths on removable media */
    if (profile) {
        if (rc < 0 && (error == EINVAL || error == ELOOP)) out->attention = UI_CHECK_PROFILE;
        if (rc >= 0) {
            out->attention = missing_start_file(context, profile) ? UI_CHECK_MISSING : broken_prefix(appid) ? UI_CHECK_PREFIX : UI_CHECK_NONE;
            out->appid = appid; out->valid = rc == 0;
            out->compat = profile->compat; out->drm = profile->drm; out->input_mode = profile->input_mode;
            out->input_default = (uint8_t)(rc == 1 || game_profile_input_default(profile));
            out->dualsense_native = (uint8_t)game_profile_dualsense_native(profile);
            out->input_chosen = (uint8_t)((profile->overrides & GAME_OVERRIDE_INPUT) != 0);
            out->last_played = profile->last_played;
            out->cloud_off = profile->cloud_off; out->cloud_on = profile->cloud_on && !profile->cloud_off;
            out->report_profile = issue_report_profile(profile);
            /* Night 2026-11-15 P1: reason of the last session (<private>/launch/<stem>.last; none or damaged: no line). */
            SessionReason why;
            if (!game_launch_last_session(appid, &why)) {
                out->last_code = why.code; out->last_vc = why.vc_year; out->last_seconds = why.seconds; out->last_offset = why.offset;
                memcpy(out->last_name, why.name, sizeof(out->last_name));
            }
        }
        memset(profile, 0, sizeof(*profile));
        memory_free(profile);
    }
    errno = error;
    return rc;
}
#ifdef UI_BRIDGE_NET_TEST
unsigned ui_bridge_net_test_attention(uint32_t appid)
{
    NetOps o = {.downloads = test_downloads};
    UiProfileSummary summary = {0};
    (void)net_profile_read(&o, appid, &summary);
    return summary.attention;
}
#endif
/* ---------- "Wyczyść dane odinstalowanych gier…" (docs/GAME_DATA_CLEANUP.md) ---------- */
enum { DATA_JOB_SCAN = 1, DATA_JOB_CLEAN = 2 };
/* Games whose data stays: every record of the install table (damaged and partial ones too), every queue entry that is not
 * DONE/CANCELLED, every number of the local registry (present or not: a drive may be unplugged). 0, or -1 errno (EAGAIN the
 * start-up scan has not finished, E2BIG the table is full - absence proves nothing then). */
static int data_keep(NetOps *o, uint32_t *keep, unsigned capacity, unsigned *count, int *keep_local)
{
    *count = 0; *keep_local = 0;
    InstallScanEntry *t = memory_calloc(DOWNLOAD_INSTALLED_MAX, sizeof(*t));
    DownloadStatus *q = memory_calloc(1, sizeof(*q));
    uint32_t *local = memory_calloc(LOCAL_REGISTRY_MAX, sizeof(*local));
    int rc = -1, error = ENOMEM;
    if (t && q && local) {
        uint32_t revision = 0; unsigned n = 0, m = 0;
        int got = download_install_table(o->downloads, &revision, t, DOWNLOAD_INSTALLED_MAX, &n);
        if (got == 2) { revision = 1; got = download_install_table(o->downloads, &revision, t, DOWNLOAD_INSTALLED_MAX, &n); }   /* revision 0 in use */
        if (got == 1) error = EAGAIN;
        else if (got != 0) error = errno ? errno : EIO;
        else if (n >= DOWNLOAD_INSTALLED_MAX) error = E2BIG;
        else {
            for (unsigned i = 0; i < n && *count < capacity; ++i) keep[(*count)++] = t[i].appid;
            download_status(o->downloads, q);
            for (uint32_t i = 0; i < q->count && i < DOWNLOAD_QUEUE_MAX && *count < capacity; ++i)
                if (q->entries[i].state != DL_STATE_DONE && q->entries[i].state != DL_STATE_CANCELLED) keep[(*count)++] = q->entries[i].appid;
            int lr = local_registry_numbers(app_paths_private_root(), local, LOCAL_REGISTRY_MAX, &m);
            if (lr < 0) { *keep_local = 1; diag_emit(DIAG_GAME_DATA, GAME_DATA_D_LOCAL_UNKNOWN, errno); }
            for (unsigned i = 0; !lr && i < m && *count < capacity; ++i) keep[(*count)++] = GAME_ID(PROVIDER_LOCAL, local[i]);
            rc = 0;
        }
    }
    memory_free(t); memory_free(q); memory_free(local);
    if (rc) errno = error;
    return rc;
}
static void *data_main(void *arg)
{
    NetOps *o = arg;
    int job = o->data_job;   /* set before the thread was created */
    unsigned capacity = DOWNLOAD_INSTALLED_MAX + DOWNLOAD_QUEUE_MAX + LOCAL_REGISTRY_MAX, n = 0;
    uint32_t *keep = memory_calloc(capacity, sizeof(*keep));
    GameDataScan *scan = memory_calloc(1, sizeof(*scan));
    int keep_local = 0, rc = keep && scan ? data_keep(o, keep, capacity, &n, &keep_local) : (errno = ENOMEM, -1);
    if (!rc) rc = game_data_scan(keep, n, keep_local, job == DATA_JOB_SCAN, scan, &o->data_cancel);
    int error = rc ? errno : 0;
    if (rc) diag_emit(DIAG_GAME_DATA, GAME_DATA_D_SCAN_FAILED, error);
    if (job == DATA_JOB_SCAN) {
        o->found_count = 0;
        for (uint32_t i = 0; !rc && i < scan->count; ++i) o->found[o->found_count++] = scan->items[i].appid;
        pthread_mutex_lock(&o->data_lock);
        UiDataClean *d = &o->data;
        if (rc) { d->state = UI_DATA_FAILED; d->error = (uint8_t)(error == EAGAIN ? 1 : error == E2BIG ? 2 : 3); }
        else { d->state = UI_DATA_READY; d->games = scan->count; d->bytes = scan->bytes; d->at_least = scan->at_least; d->more = scan->more; }
        pthread_mutex_unlock(&o->data_lock);
    } else {
        /* Only what was confirmed and is still a candidate now (a game installed or queued meanwhile stays). */
        uint32_t kept = 0, failed = 0; uint64_t freed = 0;
        for (unsigned i = 0; i < o->found_count; ++i) {
            int still = 0;
            for (uint32_t k = 0; !rc && k < scan->count && !still; ++k) still = scan->items[k].appid == o->found[i];
            if (!still || atomic_load(&o->data_cancel)) ++kept;
            else { GameDataResult r; if (game_launch_data_purge(o->found[i], &r)) ++failed; freed += r.bytes; }
            pthread_mutex_lock(&o->data_lock);
            ++o->data.done; o->data.failed = failed; o->data.freed = freed;
            pthread_mutex_unlock(&o->data_lock);
        }
        if (rc) failed = o->found_count;   /* the check before the removal failed: nothing was removed */
        diag_emit(DIAG_GAME_DATA, GAME_DATA_D_CLEANED, (int)((freed >> 20) > 1000000u ? 1000000u : freed >> 20));
        if (failed) diag_emit(DIAG_GAME_DATA, GAME_DATA_D_CLEAN_FAILED, (int)failed);
        if (kept) diag_emit(DIAG_GAME_DATA, GAME_DATA_D_CLEAN_KEPT, (int)kept);
        o->found_count = 0;
        pthread_mutex_lock(&o->data_lock);
        o->data.state = rc ? UI_DATA_FAILED : UI_DATA_DONE; o->data.failed = failed; o->data.freed = freed;
        if (rc) o->data.error = (uint8_t)(error == EAGAIN ? 1 : error == E2BIG ? 2 : 3);
        pthread_mutex_unlock(&o->data_lock);
    }
    memory_free(keep); memory_free(scan);
    atomic_store(&o->data_running, 0);
    return NULL;
}
static int data_start(NetOps *o, int job)
{
    if (!o->data_ready || !o->downloads) { errno = ENOSYS; return -1; }
    if (atomic_load(&o->data_running)) { errno = EBUSY; return -1; }
    if (o->data_started) { pthread_join(o->data_thread, NULL); o->data_started = 0; }
    if (job == DATA_JOB_CLEAN && !o->found_count) { errno = ENOENT; return -1; }
    pthread_mutex_lock(&o->data_lock);
    UiDataClean before = o->data;
    if (job == DATA_JOB_SCAN) { memset(&o->data, 0, sizeof(o->data)); o->data.state = UI_DATA_SCANNING; }
    else { o->data.state = UI_DATA_CLEANING; o->data.games = o->found_count; o->data.done = o->data.failed = 0; o->data.freed = 0; }
    pthread_mutex_unlock(&o->data_lock);
    if (job == DATA_JOB_SCAN) diag_emit(DIAG_GAME_DATA, GAME_DATA_D_SCAN, -1);   /* -1: scan started */
    else diag_emit(DIAG_GAME_DATA, GAME_DATA_D_CLEAN, (int)o->found_count);
    o->data_job = job; atomic_store(&o->data_cancel, 0); atomic_store(&o->data_running, 1);
    pthread_attr_t attr;
    int rc = pthread_attr_init(&attr);
    if (!rc) { rc = pthread_attr_setstacksize(&attr, 512u * 1024u); if (!rc) rc = pthread_create(&o->data_thread, &attr, data_main, o); pthread_attr_destroy(&attr); }
    if (rc) {
        atomic_store(&o->data_running, 0);
        pthread_mutex_lock(&o->data_lock); o->data = before; pthread_mutex_unlock(&o->data_lock);
        errno = rc; return -1;
    }
    o->data_started = 1;
    return 0;
}
static int net_data_scan(void *context) { return data_start(context, DATA_JOB_SCAN); }
static int net_data_clean(void *context) { return data_start(context, DATA_JOB_CLEAN); }
static void net_data_status(void *context, UiDataClean *out)
{
    NetOps *o = context;
    memset(out, 0, sizeof(*out));
    if (!o->data_ready) return;
    pthread_mutex_lock(&o->data_lock); *out = o->data; pthread_mutex_unlock(&o->data_lock);
}

/* ---------- 2026-12-13: runtime download and app update (system_update.c) ---------- */
static void net_system_status(void *context, UiSysUpdate *out)
{
    NetOps *o = context;
    o->system->status(out);
}
/* Worker (launch jobs): a runtime / update job runs, or the app must restart first (a new runtime is selected only at start,
 * an updated program only runs after it) - the second gate behind the bridge's launch_begin, for every launch path. */
static int system_blocks(NetOps *o)
{
    if (!o->system) return 0;
    UiSysUpdate y;
    memset(&y, 0, sizeof(y));
    o->system->status(&y);
    return ui_system_blocks_launch(&y);
}
static int net_system_command(void *context, uint32_t value)
{
    NetOps *o=context;
    if(value==UI_SYS_CMD_VALVE_AUTO&&(return_set||launch_request_appid))value=UI_SYS_CMD_VALVE_LOCAL;
    return o->system->command(value);
}
static int net_system_install(void *context, const char *version, const char *sha256)
{ NetOps *o = context; if (!o->system->install) { errno = ENOSYS; return -1; } return o->system->install(version, sha256); }

static void net_release(void *context)
{
    NetOps *o = context;
    if (!o) return;
    if (o->system && o->system->stop) o->system->stop();
    if (o->lan_web) {   /* final teardown: callbacks must finish before freeing NetOps */
        LanWebStats st; net_lan_web_request_off(o); lan_web_stats(o->lan_web, &st); lan_web_stop(o->lan_web);
        diag_emit(DIAG_LOCAL_SCAN, 43, (int)(st.files > 1000000u ? 1000000u : st.files));
    }
    if (o->data_started) { atomic_store(&o->data_cancel, 1); pthread_join(o->data_thread, NULL); o->data_started = 0; }
    if (o->data_ready) pthread_mutex_destroy(&o->data_lock);
    if (o->progress_ready) pthread_mutex_destroy(&o->progress_lock);
    net_wipe(o, sizeof(*o));   /* Epic / GOG QR payloads */
    memory_free(o);
}

UiBridge *ui_bridge_net_create(NetworkClient *network, NetworkClient *images, struct DownloadManager *downloads)
{
    if (!network) { errno = EINVAL; return NULL; }
    NetOps *o = memory_calloc(1, sizeof(*o));
    if (!o) return NULL;
    o->network = network; o->images = images; o->downloads = downloads; o->queue_active = -1;
    o->progress_ready = !pthread_mutex_init(&o->progress_lock, NULL);
    o->data_ready = !pthread_mutex_init(&o->data_lock, NULL);
    atomic_init(&o->data_cancel, 0); atomic_init(&o->data_running, 0);
    atomic_init(&o->cancel, 0); atomic_init(&o->runtime_state, UI_RUNTIME_UNKNOWN);
    atomic_init(&o->runtime_pad_switch, 0);
#if PS5PCGL_STEAM_ONLINE
    atomic_init(&o->steam_online,0);atomic_init(&o->polish,0);
#endif
    atomic_init(&o->runtime_caps, 0); atomic_init(&o->runtime_caps_known, 0);
    {   /* The game language is known before the first download job can pick depots. */
        UiPrefs prefs;
        int loaded = ui_bridge_net_prefs_load(&prefs) == 0;
        unsigned language = loaded && prefs.language < UI_LANGUAGE_CHOICES ? prefs.language : 0;
        atomic_init(&o->language, language);
        if (downloads && language) (void)download_set_language(downloads, steamworks_language_choice(language));
        /* runtime .37: a launch before the UI applies the preferences (a game started from its tile) uses them too;
         * ui-perf.bin counts even without a valid ui-prefs.bin (prefs_load overlays it on the defaults) */
        atomic_init(&o->perf, UI_PERF_PACK_PREFS(&prefs));
    }
    atomic_init(&o->cover_light, (unsigned long long)GAME_COVER_LIGHT_NONE);   /* a game started from its tile: no colour */
    o->auto_appid = launch_request_appid; o->auto_exit = launch_request_exit; o->auto_pending = launch_request_appid != 0;
    o->epic = epic_request;
    o->gog = gog_request;
    o->local = local_request;
    o->meta = meta_request;
    o->system = system_request && system_request->status && system_request->command ? system_request : NULL;
    {   /* One stat at creation (main thread), never per frame. */
        char path[APP_PATHS_MAX];
        struct stat st;
        size_t n = 0;
        if (!app_paths_app0(path, sizeof(path))) n = strlen(path);
        o->tile_template = n && n + sizeof("/psfwd/eboot.bin") <= sizeof(path) &&
                           (memcpy(path + n, "/psfwd/eboot.bin", sizeof("/psfwd/eboot.bin")), !stat(path, &st)) && S_ISREG(st.st_mode);
    }
#ifdef UI_BRIDGE_NET_TEST
    test_downloads = downloads; test_network = network;
#else
    network_set_playtime_reader(steam_native_playtime_since);   /* B3: Steam playtime after a session */
#endif
    UiBridgeOps ops = {
        .context = o,
        .catalog_filter = net_catalog_filter, .catalog_providers = net_catalog_providers, .catalog_select = net_catalog_select, .catalog_window = net_catalog_window,
        .catalog_find = net_catalog_find, .catalog_lookup = net_catalog_lookup,
        .cover_request = net_cover_request, .cover_view = net_cover_view,
        .large_request = net_large_request, .large_take = net_large_take,
        .downloads = net_downloads, .updates = downloads ? net_updates : NULL, .cdn = downloads ? net_cdn : NULL, .background_busy = net_background_busy,
        .features = net_features, .action = net_action, .detail = net_detail,
        .preferred_target = net_preferred_target,
        .favorites_read = net_favorites_read, .favorites_write = net_favorites_write,
        .storage_refresh = net_storage_refresh, .profile_read = net_profile_read,
        .install_table = net_install_table, .install_targets = downloads ? net_install_targets : NULL, .language = net_language, .perf = net_perf, .cover_light = net_cover_light, .launch_cleanup = net_launch_cleanup,
        .release = net_release,
        .cloud = net_cloud, .cloud_sync = net_cloud_sync, .provider_ready = net_provider_ready, .cloud_resolve = net_cloud_resolve, .cloud_dismiss = net_cloud_dismiss,
        .cloud_pending = net_cloud_pending, .cloud_pending_add = net_cloud_pending_add,
        .cover_pick = net_cover_pick, .cover_pick_status = net_cover_pick_status, .cover_pick_pixels = net_cover_pick_pixels,
        .cover_apply = net_cover_apply, .cover_apply_state = net_cover_apply_state,
        .sgdb_key_state = net_sgdb_key_state, .sgdb_key_save = net_sgdb_key_save, .sgdb_key_remove = net_sgdb_key_remove,
        .cover_pick_query = images ? net_cover_pick_query : NULL, .cover_sgdb_auto = images ? net_cover_sgdb_auto : NULL,
        .profile_preset = net_profile_preset, .profile_load = net_profile_load, .profile_save = net_profile_save,
        .profile_reset = net_profile_reset, .profile_files = net_profile_files, .profile_change = net_profile_change,
#if PS5PCGL_STEAM_ONLINE
        .online_menu=net_online,.launch_abandon=net_abandon,
#endif
        .launch_arm = net_launch_arm,
        .launch_preflight = net_launch_preflight, .launch_start = net_launch_start, .launch_recover = net_launch_recover,
        .launch_progress = net_launch_progress, .launch_cancel = net_launch_cancel, .launch_auto = net_launch_auto,
        .tile_create = net_tile_create, .tile_wanted = net_tile_wanted,
        .epic_status = epic_request ? net_epic_status : NULL, .epic_command = epic_request ? net_epic_command : NULL,
        .gog_status = gog_request ? net_gog_status : NULL, .gog_command = gog_request ? net_gog_command : NULL,
        .offline_rows = local_request ? net_offline_rows : NULL,
        .local_status = local_request ? net_local_status : NULL, .local_rescan = local_request ? net_local_rescan : NULL,
        .lan_web_status = local_request ? net_lan_web_status : NULL, .lan_web_set = local_request ? net_lan_web_set : NULL,
        .lan_web_stop_for_launch = local_request ? net_lan_web_stop_for_launch : NULL,
        .meta_status = meta_request ? net_meta_status : NULL, .meta_search = meta_request ? net_meta_search : NULL,
        .meta_rename = meta_request ? net_meta_rename : NULL,
        /* 2026-10-28 */
        .cover_prefetch = images ? net_cover_prefetch : NULL, .cover_fetch_all = images ? net_cover_fetch_all : NULL,
        .cover_fetch_cancel = images ? net_cover_fetch_cancel : NULL, .cover_fetch_status = images ? net_cover_fetch_status : NULL,
        .cache_clear = images ? net_cache_clear : NULL, .cache_clear_state = images ? net_cache_clear_state : NULL,
        .title_lookup = net_title_lookup, .titles_keep = net_titles_keep,
        .tile_status = net_tile_status, .tile_remove = net_tile_remove, .windows_reset = net_windows_reset,
        .game_languages = net_game_languages, .language_changed = downloads ? net_language_changed : NULL,
        .data_scan = downloads ? net_data_scan : NULL, .data_clean = downloads ? net_data_clean : NULL,
        .data_status = downloads ? net_data_status : NULL,
        /* Night 2026-11-15 L2 (docs/STEAM_INSTALL_L2.md) */
        .branch_command = downloads ? net_branch_command : NULL, .branch_status = downloads ? net_branch_status : NULL,
        .dlc_query = downloads ? net_dlc_query : NULL, .dlc_status = downloads ? net_dlc_status : NULL,
        .dlc_set = downloads ? net_dlc_set : NULL, .steam_path_set = downloads ? net_steam_path_set : NULL,
        /* Night 2026-11-15 L3 (docs/GAME_PRESETS.md) */
        .preset_run = net_preset_run, .config_run = downloads ? net_config_run : NULL,
        /* 2026-12-13 (system_update.c) */
        .system_status = o->system ? net_system_status : NULL, .system_command = o->system ? net_system_command : NULL,
        .system_install = o->system ? net_system_install : NULL,
        .memory_fix = net_memory_fix,   /* 1.4.5 */
    };
    UiBridge *b = ui_bridge_create(&ops);
    if (!b) {
        int error = errno;
        if (o->progress_ready) pthread_mutex_destroy(&o->progress_lock);
        if (o->data_ready) pthread_mutex_destroy(&o->data_lock);
        memory_free(o); errno = error; return NULL;
    }
    /* The bridge keeps decoded copies of the covers on screen; the image
     * worker's RAM cache only needs to bridge debounce gaps. */
    if (images) { network_cover_capacity(images, UI_NET_IMAGE_SLOTS); network_cover_titles(images, net_sgdb_title, network); }
    return b;
}
#else
/* Non-interactive payload: no services (ISO C needs a declaration). */
typedef int ui_bridge_net_disabled;
#endif
