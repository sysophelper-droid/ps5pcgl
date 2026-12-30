/* SPDX-License-Identifier: GPL-3.0-or-later
 * ui_bridge_net.c (console glue of the UI bridge) linked against stubbed
 * NetworkClient, DownloadManager, PrivateStore, app_paths and game_profile
 * APIs (tests/test_ui_bridge.py). Checks the mapping of the download queue,
 * the routing of intents, install sizes/updates, the catalog window, find,
 * lookup and "not games" filter API and the image cache size. Exit 0 = pass. */
#include "download_manager.h"
#include "epic_account.h"
#include "epic_install.h"
#include "gog_account.h"
#include "qr_code.h"
#include "game_launch.h"
#include "game_profile.h"
#include "game_preset.h"
#include "memory_budget.h"
#include "private_store.h"
#include "psfwd_tile.h"
#include "smp_client.h"
#include "runtime_launch.h"
#include "runtime_prospero.h"
#include "steam_cloud.h"
#include "steamworks_layer.h"
#include "steamgriddb.h"
#include "ui_bridge.h"
#include "epic_account.h"
#include "epic_install.h"
#include "qr_code.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #cond); exit(1); } } while (0)
void diag_emit(int event, int result, int error) { (void)event; (void)result; (void)error; }
/* "Lokalne" worker (docs/LOCAL_GAMES.md): a fake one (local_object) set only for the review block at the end; the
 * full stack is covered by test_local_only_stack. local_games present games, local_ready its first scan finished. */
#include "local_library.h"
#include "lan_web.h"
static char local_object; static int local_ready; static uint32_t local_games, local_revision = 1;
int local_library_locate(LocalLibrary *l, uint32_t id, char *dir, size_t capacity) { (void)l; (void)id; (void)dir; (void)capacity; return 1; }
int local_library_info(LocalLibrary *l, uint32_t id, LocalGame *out) { (void)l; (void)id; (void)out; errno = ENOENT; return -1; }
uint32_t local_library_steam_appid(LocalLibrary *l, uint32_t id) { (void)l; (void)id; return 0; }   /* PEERS 33b */
unsigned local_library_scan_entries(LocalLibrary *l, InstallScanEntry *out, unsigned capacity)
{
    unsigned n = 0;
    for (; l && n < local_games && n < capacity; ++n) { memset(&out[n], 0, sizeof(out[n])); out[n].appid = GAME_ID(PROVIDER_LOCAL, n + 1); out[n].target_id = 17; out[n].state = INSTALL_INSTALLED; }
    return n;
}
unsigned local_library_ids(LocalLibrary *l, uint32_t *ids, unsigned capacity) { (void)l; (void)ids; (void)capacity; return 0; }
int local_library_command(LocalLibrary *l, int command) { (void)l; (void)command; errno = EINVAL; return -1; }
void local_library_status(LocalLibrary *l, LocalStatus *out)
{ memset(out, 0, sizeof(*out)); if (!l) return; out->ready = local_ready; out->games = local_ready ? local_games : 0; out->revision = local_revision; }
int local_library_meta_info(LocalLibrary *l, uint32_t id, LocalMetaInfo *out) { (void)l; (void)id; memset(out, 0, sizeof(*out)); errno = ENOENT; return -1; }
/* "Dane gier" (game_meta.c): not set in this harness (no descriptions; the ops stay NULL). */
#include "game_meta.h"
int game_meta_description(GameMeta *m, uint32_t id, char *out, size_t cap) { (void)m; (void)id; if (out && cap) out[0] = 0; return GAME_META_DESC_NONE; }
int game_meta_full_description(GameMeta *m, uint32_t id, char *out, size_t cap, uint32_t *rev) { (void)m; (void)id; if (out && cap) out[0] = 0; if (rev) *rev = 0; return GAME_META_DESC_NONE; }
int game_meta_retry(GameMeta *m, uint32_t id) { (void)m; (void)id; errno = ENOSYS; return -1; }
int game_meta_search(GameMeta *m, uint32_t id, const char *q) { (void)m; (void)id; (void)q; errno = ENOSYS; return -1; }
void game_meta_search_status(GameMeta *m, GameMetaSearch *out) { (void)m; memset(out, 0, sizeof(*out)); }
void game_meta_search_clear(GameMeta *m) { (void)m; }
int game_meta_pick(GameMeta *m, uint32_t id, unsigned i) { (void)m; (void)id; (void)i; errno = ENOSYS; return -1; }
int game_meta_unmatch(GameMeta *m, uint32_t id) { (void)m; (void)id; errno = ENOSYS; return -1; }
int game_meta_rename(GameMeta *m, uint32_t id, const char *n) { (void)m; (void)id; (void)n; errno = ENOSYS; return -1; }
int game_meta_job_state(GameMeta *m, uint32_t *id, uint32_t *epoch) { (void)m; if (id) *id = 0; if (epoch) *epoch = 0; return GAME_META_JOB_NONE; }

/* ---------- NetworkClient stub: catalog API over a synthetic selection ----------
 * Row i of filter f has AppID 20000 + base(f) + i (base 100000*(f+1), 700000
 * for "not games"); the legacy page cursor (network_licenses_page,
 * network_catalog_filter) is deliberately not defined: linking fails if the
 * bridge falls back to it. */
struct NetworkClient { int dummy; };
static struct NetworkClient network_object, images_object;
static NetworkStatus status;
static uint32_t games = 300, window_calls, window_rows_max, filter_changes, find_calls, lookup_calls, cover_capacity = 64, cover_requests;
static int catalog_down; /* 1: the API reports "not ready" (-1) */
static uint32_t filter_base(int f) { return f == NETWORK_FILTER_NOT_GAMES ? 700000u : (uint32_t)(f + 1) * 100000u; }
static uint32_t filter_matches(int f) { return f == 0 ? games : f == NETWORK_FILTER_NOT_GAMES ? 120u : 50u; }
static void fill_app(ContractApp *a, int f, uint32_t i)
{
    memset(a, 0, sizeof(*a));
    a->appid = 20000u + filter_base(f) + i; a->app_type = f == 0 ? 0 : f < 0 ? 1 : f;
    snprintf(a->name, sizeof(a->name), "Gra %05u", i);
}
static int decode(uint32_t appid, int *f, uint32_t *i)
{
    if (appid < 20000u) return -1;
    uint32_t base = (appid - 20000u) / 100000u * 100000u;
    *i = (appid - 20000u) % 100000u;
    *f = base == 700000u ? NETWORK_FILTER_NOT_GAMES : (int)(base / 100000u) - 1;
    return *f >= NETWORK_FILTER_NOT_GAMES && *f <= 5 && *i < filter_matches(*f) ? 0 : -1;
}
static void catalog_publish(void) { status.catalog_matches = filter_matches(status.catalog_filter); }
void network_status(NetworkClient *c, NetworkStatus *out) { (void)c; *out = status; }
int network_catalog_set_filter(NetworkClient *c, int filter)
{
    CHECK(c == &network_object);
    if (filter < NETWORK_FILTER_NOT_GAMES || filter > 5) { errno = EINVAL; return -1; }
    if (catalog_down) return -1;
    if (status.catalog_filter != filter) { status.catalog_filter = filter; ++filter_changes; catalog_publish(); }
    return 0;
}
/* Item 66: the bridge always sends the provider selection with the filter (every platform here: one provider). */
static uint32_t provider_calls; static unsigned provider_seen;
int network_catalog_set_providers(NetworkClient *c, unsigned providers)
{
    CHECK(c == &network_object);
    if (catalog_down) return -1;
    ++provider_calls; provider_seen = providers; status.catalog_providers = providers;
    return 0;
}
/* O14: the bridge sends both in one call (network_catalog_set_view); the two above stay for other callers. */
static uint32_t view_calls;
int network_catalog_set_view(NetworkClient *c, int filter, unsigned providers)
{
    CHECK(c == &network_object);
    if (filter < NETWORK_FILTER_NOT_GAMES || filter > 5 || !(providers & LIBRARY_PROVIDERS_ALL) || (providers & ~LIBRARY_PROVIDERS_ALL)) { errno = EINVAL; return -1; }
    if (catalog_down) return -1;
    ++view_calls; ++provider_calls; provider_seen = providers; status.catalog_providers = providers;
    if (status.catalog_filter != filter) { status.catalog_filter = filter; ++filter_changes; catalog_publish(); }
    return 0;
}
int network_catalog_window(NetworkClient *c, uint32_t first, uint32_t count, ContractApp *out, uint32_t *total)
{
    CHECK(c == &network_object && out && total);
    if (catalog_down) return -1;
    ++window_calls; if (count > window_rows_max) window_rows_max = count;
    uint32_t n = filter_matches(status.catalog_filter), copied = 0;
    *total = n;
    for (uint32_t i = first; i < n && copied < count; ++i) fill_app(&out[copied++], status.catalog_filter, i);
    return (int)copied;
}
int network_catalog_find(NetworkClient *c, uint32_t appid)
{
    (void)c; ++find_calls;
    int f; uint32_t i;
    if (catalog_down || decode(appid, &f, &i) || f != status.catalog_filter) return -1;
    return (int)i;
}
int network_catalog_lookup(NetworkClient *c, uint32_t appid, ContractApp *out)
{
    (void)c; ++lookup_calls;
    int f; uint32_t i;
    if (catalog_down) return -1;
    if (decode(appid, &f, &i)) return 1;
    fill_app(out, f, i);
    return 0;
}
void network_cover_update(NetworkClient *c, const NetworkStatus *a, uint32_t appid) { (void)c; (void)a; (void)appid; ++cover_requests; }
void network_cover_view(NetworkClient *c, CoverView *v) { (void)c; v->appid = 0; v->state = COVER_NONE; }
void network_cover_capacity(NetworkClient *c, unsigned slots) { CHECK(c == &images_object); cover_capacity = slots ? slots : 64; }
static int large_requests;
void network_large_update(NetworkClient *c, const NetworkStatus *a, uint32_t appid, int kind) { (void)c; (void)a; (void)appid; (void)kind; ++large_requests; }
int network_large_take(NetworkClient *c, uint32_t appid, int kind, uint32_t **pixels, unsigned *w, unsigned *h)
{ (void)c; (void)appid; (void)kind; (void)w; (void)h; *pixels = NULL; return COVER_LOADING; }
/* custom covers on the images client */
static uint32_t pick_seen, apply_appid_seen, apply_index_seen; static int pick_calls, apply_calls;
void network_cover_pick(NetworkClient *c, const NetworkStatus *a, uint32_t appid) { CHECK(c == &images_object); (void)a; pick_seen = appid; ++pick_calls; }
void network_cover_pick_status(NetworkClient *c, NetworkPickStatus *out)
{
    (void)c; memset(out, 0, sizeof(*out));
    if (!pick_seen) return;
    out->appid = pick_seen; out->state = NET_PICK_READY; out->sgdb = NET_SGDB_NO_KEY; out->count = 2;
    out->items[0] = (NetworkPickItem){NET_PICK_STEAM_2X, COVER_READY, 1200, 1800, 0};
    out->items[1] = (NetworkPickItem){NET_PICK_STEAM_HEADER, COVER_UNAVAILABLE, 0, 0, 0};
}
int network_cover_pick_pixels(NetworkClient *c, unsigned index, uint32_t *pixels)
{ (void)c; if (index) { errno = ENOENT; return -1; } for (unsigned i = 0; i < COVER_PIXELS; ++i) pixels[i] = 0x123456u; return 0; }
int network_cover_apply(NetworkClient *c, const NetworkStatus *a, uint32_t appid, uint32_t index)
{ (void)c; (void)a; apply_appid_seen = appid; apply_index_seen = index; ++apply_calls; return 0; }
int network_cover_apply_state(NetworkClient *c, uint32_t *appid, uint32_t *epoch, uint32_t *changed)
{ (void)c; *appid = apply_appid_seen; *epoch = (uint32_t)apply_calls; *changed = apply_calls ? apply_appid_seen : 0; return apply_calls ? NET_APPLY_DONE : NET_APPLY_NONE; }
/* 2026-10-29: SteamGridDB by title - the title source, "Szukaj inną nazwą…", the automatic covers setting */
static NetworkTitleFn titles_fn; static void *titles_context; static char query_seen[128]; static int query_calls, auto_calls, auto_value = -1;
void network_cover_titles(NetworkClient *c, NetworkTitleFn fn, void *context) { CHECK(c == &images_object); titles_fn = fn; titles_context = context; }
int network_cover_pick_query(NetworkClient *c, uint32_t appid, const char *q)
{ CHECK(c == &images_object && appid == pick_seen); snprintf(query_seen, sizeof(query_seen), "%s", q); ++query_calls; return 0; }
void network_cover_sgdb_auto(NetworkClient *c, int on) { CHECK(c == &images_object); auto_value = on; ++auto_calls; }
/* SteamGridDB key file (the key never reaches the model) */
static char sgdb_saved[80]; static int sgdb_present, sgdb_saves, sgdb_removes;
int sgdb_key_load(const char *dir, char key[SGDB_KEY_MAX + 1]) { (void)dir; memset(key, 0, SGDB_KEY_MAX + 1); if (!sgdb_present) return 1; snprintf(key, SGDB_KEY_MAX + 1, "%s", sgdb_saved); return 0; }
int sgdb_key_save(const char *dir, const char *key) { (void)dir; snprintf(sgdb_saved, sizeof(sgdb_saved), "%s", key); sgdb_present = 1; ++sgdb_saves; return 0; }
int sgdb_key_remove(const char *dir) { (void)dir; sgdb_present = 0; memset(sgdb_saved, 0, sizeof(sgdb_saved)); ++sgdb_removes; return 0; }
static int owns_value = 1;
int network_owns_app(NetworkClient *c, uint32_t appid) { (void)c; (void)appid; return owns_value; }
int network_owns_app_live(NetworkClient *c, uint32_t appid) { (void)c; (void)appid; return owns_value; }

/* ---------- DownloadManager stub ---------- */
struct DownloadManager { int dummy; };
static struct DownloadManager dm_object;
static DownloadStatus queue;
static DownloadAppState app_state;
static int calls[16], fail_errno, size_queries;
static uint32_t last_appid, last_target;
static char last_name[128];
enum { C_INSTALL, C_UPDATE, C_VERIFY, C_UNINSTALL, C_MOVE, C_PAUSE, C_RESUME, C_CANCEL, C_REFRESH };
static int record(int which, uint32_t appid, uint32_t target)
{
    ++calls[which]; last_appid = appid; last_target = target;
    if (fail_errno) { errno = fail_errno; return -1; }
    return 0;
}
int download_enqueue_install(DownloadManager *d, uint32_t appid, uint32_t target, const char *name)
{ CHECK(d == &dm_object); snprintf(last_name, sizeof(last_name), "%s", name ? name : "(null)"); return record(C_INSTALL, appid, target); }
int download_enqueue_update(DownloadManager *d, uint32_t appid) { (void)d; return record(C_UPDATE, appid, 0); }
int download_enqueue_verify(DownloadManager *d, uint32_t appid) { (void)d; return record(C_VERIFY, appid, 0); }
int download_enqueue_uninstall(DownloadManager *d, uint32_t appid) { (void)d; return record(C_UNINSTALL, appid, 0); }
int download_enqueue_move(DownloadManager *d, uint32_t appid, uint32_t target) { (void)d; return record(C_MOVE, appid, target); }
static unsigned named;   /* download_enqueue_named: a queued non-install job carries the game's title (no "Untitled") */
int download_enqueue_named(DownloadManager *d, uint32_t appid, int op, uint32_t dest, unsigned flags, const char *name)
{
    CHECK(d == &dm_object && name); ++named;
    if (op == DL_OP_UPDATE) return download_enqueue_update(d, appid);
    if (op == DL_OP_VERIFY) return download_enqueue_verify(d, appid);
    if (op == DL_OP_UNINSTALL) return download_enqueue_uninstall_ex(d, appid, flags);
    return download_enqueue_move(d, appid, dest);
}
int download_offline_refresh(DownloadManager *d){(void)d;return -1;}
unsigned download_offline_rows(DownloadManager *d,OfflineRow *rows,unsigned cap,int *scanning){
 (void)d;(void)rows;(void)cap;if(scanning)*scanning=0;return 0;
}
int download_enqueue_offline(DownloadManager *d,uint32_t source,uint32_t target){(void)d;(void)source;(void)target;return -1;}
int download_enqueue_local(DownloadManager *d, uint32_t appid, int op, uint32_t target, const char *name) { (void)d; (void)op; (void)name; return record(C_MOVE, appid, target); }
/* docs/GAME_DATA_CLEANUP.md: the purge flag of "Usuń grę i dane", the cleanup thread's scan / local registry / purge */
static unsigned last_flags;
int download_enqueue_uninstall_ex(DownloadManager *d, uint32_t appid, unsigned flags) { (void)d; last_flags = flags; return record(C_UNINSTALL, appid, 0); }
int download_enqueue_local_ex(DownloadManager *d, uint32_t appid, int op, uint32_t target, const char *name, unsigned flags)
{ (void)d; (void)op; (void)name; last_flags = flags; return record(C_MOVE, appid, target); }
static uint32_t scan_keep[64], purged[8]; static unsigned scan_keep_count, purge_count, scan_calls; static int scan_keep_local, scan_measure;
int local_registry_numbers(const char *dir, uint32_t *ids, unsigned capacity, unsigned *count) { (void)dir; if (capacity < 1) return -1; ids[0] = 7; *count = 1; return 0; }
int game_data_scan(const uint32_t *keep, unsigned n, int keep_local, int measure, GameDataScan *out, atomic_int *cancel)
{
    (void)cancel; ++scan_calls; memset(out, 0, sizeof(*out));
    scan_keep_count = n < 64 ? n : 64; memcpy(scan_keep, keep, scan_keep_count * sizeof(*keep)); scan_keep_local = keep_local; scan_measure = measure;
    out->items[out->count++].appid = 330;
    if (measure) { out->items[out->count++].appid = GAME_ID(PROVIDER_EPIC, 5); out->items[0].bytes = 3000; out->items[1].bytes = 4000; out->bytes = 7000; out->at_least = 1; }
    return 0;   /* the check before the removal: epic-5 was installed meanwhile, only 330 is still a candidate */
}
int game_launch_data_purge(uint32_t appid, GameDataResult *r) { memset(r, 0, sizeof(*r)); if (purge_count < 8) purged[purge_count++] = appid; r->bytes = 1000; return 0; }
int download_pause(DownloadManager *d, uint32_t appid) { (void)d; return record(C_PAUSE, appid, 0); }
int download_resume(DownloadManager *d, uint32_t appid) { (void)d; return record(C_RESUME, appid, 0); }
int download_cancel(DownloadManager *d, uint32_t appid) { (void)d; return record(C_CANCEL, appid, 0); }
static unsigned checks,stopped_checks,bulk_updates,server_tests,server_row;
static uint32_t selected_update,server_provider;
int download_check_updates(DownloadManager *d,uint32_t id){(void)d;CHECK(!id);++checks;return 0;}
int download_updates_cancel(DownloadManager *d){(void)d;++stopped_checks;return 0;}
int download_updates_select(DownloadManager *d,uint32_t id){(void)d;selected_update=id;return 0;}
int download_updates_enqueue(DownloadManager *d,int all){(void)d;bulk_updates=1u+(unsigned)all;return 0;}
void download_updates_status(DownloadManager *d,GameUpdates *out){
    (void)d;memset(out,0,sizeof(*out));out->ready=1u<<PROVIDER_GOG;out->count=1;
    out->games[0]=(GameUpdate){.appid=0x12345u,.selected=selected_update==0x12345u,.download_known=1,.download=4096};
}
void download_cdn_status(DownloadManager *d,unsigned provider,CdnView *out){
    (void)d;memset(out,0,sizeof(*out));if(provider!=PROVIDER_GOG)return;
    out->connected=1;out->count=1;snprintf(out->hosts[0].host,sizeof(out->hosts[0].host),"cdn.example");out->hosts[0].bytes_per_second=1000000;
}
int download_cdn_select(DownloadManager *d,unsigned provider,unsigned row){(void)d;server_provider=provider;server_row=row;return 0;}
int download_cdn_test(DownloadManager *d,unsigned provider){(void)d;server_provider=provider;++server_tests;return 0;}
void download_storage_refresh(DownloadManager *d) { (void)d; ++calls[C_REFRESH]; }
static const char *config_root;
static int reserved, config_blocked, game_running;
int runtime_journal_pending(RuntimeJournal *j) { (void)j; return game_running ? 0 : 1; }
int download_online_reserve(DownloadManager *d,int acquire)
{
    (void)d;
    if (acquire && config_blocked) return -1;
    CHECK(reserved != acquire); reserved = acquire; return 0;
}
void download_status(DownloadManager *d, DownloadStatus *out) { (void)d; *out = queue; }
int download_app_state(DownloadManager *d, uint32_t appid, DownloadAppState *out) { (void)d; *out = app_state; out->appid = appid; return 0; }
int download_query_size(DownloadManager *d, uint32_t appid) { (void)d; (void)appid; ++size_queries; return 0; }
/* Night 2026-11-15 L2 (docs/STEAM_INSTALL_L2.md): a scripted DLC list; the last choice is kept for the checks. */
static DownloadDlcStatus dlc_status_fake; static int dlc_queries, dlc_sets, steam_path_sets; static uint32_t dlc_last; static int dlc_last_on, steam_path_last;
int download_query_branches(DownloadManager *d, uint32_t id) { (void)d; (void)id; return 0; }
int download_preview_branch(DownloadManager *d, uint32_t id, unsigned i) { (void)d; (void)id; (void)i; return 0; }
int download_set_branch(DownloadManager *d, uint32_t id, uint32_t token) { (void)d; (void)id; (void)token; return 0; }
void download_branch_status(DownloadManager *d, SteamBranchView *v) { (void)d; memset(v,0,sizeof(*v)); }
int download_query_dlc(DownloadManager *d, uint32_t appid) { (void)d; ++dlc_queries; dlc_status_fake.appid = appid; return 0; }
void download_dlc_status(DownloadManager *d, DownloadDlcStatus *out) { (void)d; *out = dlc_status_fake; }
int download_set_dlc(DownloadManager *d, uint32_t appid, uint32_t dlc, int enabled) { (void)d; (void)appid; ++dlc_sets; dlc_last = dlc; dlc_last_on = enabled; return 0; }
int download_set_steam_path(DownloadManager *d, uint32_t appid, int on) { (void)d; (void)appid; ++steam_path_sets; steam_path_last = on; return 0; }
int steam_cloud_prepare_folders(const SteamCloudLocation *l,const SteamAppInstallInfo *i,unsigned *c){(void)l;(void)i;if(c)*c=0;return 0;}   /* L2: no Cloud module in this stack */
static char check_root[STORAGE_ROOT_MAX];
static const char *check_exe;
static int check_error;
static int target_status = STORAGE_STATUS_READY, app_info_calls;
void download_storage_targets(DownloadManager *d, StorageTargetList *out)
{
    (void)d; memset(out, 0, sizeof(*out)); out->count = 1; out->ready = 1;
    StorageTarget *t = &out->targets[0];
    t->id = STORAGE_ID_INTERNAL; t->kind = STORAGE_KIND_INTERNAL; t->status = (uint8_t)target_status;
    snprintf(t->mount, sizeof(t->mount), "/data"); snprintf(t->games, sizeof(t->games), "%s", *check_root ? check_root : config_root ? config_root : "/data/ps5steam/games");
}
int download_steam_access(DownloadManager *dm,uint32_t appid,uint64_t player,uint32_t *owner,int *family,atomic_int *cancel){
 (void)dm;(void)appid;(void)player;(void)cancel;*owner=0;*family=0;return 0;
}
int download_app_info(DownloadManager *d, uint32_t appid, SteamAppInstallInfo *info, uint8_t owned[STEAM_APPINFO_DEPOTS], atomic_int *cancel)
{
    (void)d; (void)cancel; ++app_info_calls; memset(info, 0, sizeof(*info)); memset(owned, 0, STEAM_APPINFO_DEPOTS); info->appid = appid; return 0;
}
unsigned download_installed(DownloadManager *d, uint32_t *appids, unsigned capacity) { (void)d; if (capacity < 2) return 0; appids[0] = 120205; appids[1] = 777; return 2; }
/* wave 4: install table, language, owned DLC list */
static InstallScanEntry table[4];
static unsigned table_count, table_copies, language_calls;
static uint32_t table_revision = 1;
static int table_ready;
static char language_seen[32] = "unset";
int download_install_table(DownloadManager *d, uint32_t *revision, InstallScanEntry *out, unsigned capacity, unsigned *count)
{
    (void)d; *count = 0;
    if (!table_ready) { errno = EAGAIN; return 1; }
    if (*revision == table_revision) return 2;
    unsigned n = table_count < capacity ? table_count : capacity;
    if (n) memcpy(out, table, n * sizeof(*out));
    *count = n; *revision = table_revision; if (capacity) ++table_copies;   /* the upkeep job only asks "ready?" */
    return 0;
}
int download_set_language(DownloadManager *d, const char *language)
{
    (void)d; ++language_calls; snprintf(language_seen, sizeof(language_seen), "%s", language ? language : "(auto)"); return 0;
}
int download_app_dlc(DownloadManager *d, uint32_t appid, uint32_t *dlc, unsigned capacity, unsigned *count, atomic_int *cancel)
{
    (void)d; (void)cancel; *count = 0;
    if (appid != 120205u || capacity < 2) return -1;
    dlc[0] = 9001; dlc[1] = 9002; *count = 2; return 0;
}
const char *download_state_text(int s) { static const char *t[] = {"W kolejce", "Trwa", "Wstrzymane", "Oczekuje", "Gotowe", "Błąd", "Anulowane"}; return s >= 0 && s < 7 ? t[s] : "?"; }
const char *download_phase_text(int p) { return p == DL_PHASE_DOWNLOAD ? "Pobieranie plików" : "Przygotowanie"; }
const char *download_op_text(int op) { return op == DL_OP_INSTALL ? "Instalacja" : op == DL_OP_UPDATE ? "Aktualizacja" : "Operacja"; }
const char *download_error_text(int e) { return e == DL_ERR_NETWORK ? "Błąd sieci" : "Błąd"; }
const char *download_hint_text(int h) { return h == DL_HINT_CHECK_NETWORK ? "sprawdź połączenie" : ""; }
const char *download_error_text_for(int e, uint32_t appid) { (void)appid; return download_error_text(e); }
const char *download_hint_text_for(int h, uint32_t appid) { (void)appid; return download_hint_text(h); }
unsigned download_cloud_message_key(const DownloadCloudStatus *c) { return c->state == DL_CLOUD_FAILED ? (c->failure == STEAM_CLOUD_E_TRANSPORT ? I18N_MOD_CLOUD_FAILURE_TRANSPORT : I18N_MOD_CLOUD_FAILURE_UNKNOWN) : c->state == DL_CLOUD_DONE ? I18N_MOD_CLOUD_STATUS_UP_TO_DATE : I18N_KEY_COUNT; }
const char *download_cloud_message(const DownloadCloudStatus *c) { return c->state == DL_CLOUD_FAILED ? steam_cloud_failure_message(c->failure) : c->state == DL_CLOUD_DONE ? steam_cloud_status_message(c->summary.status) : ""; }

/* WP-J2: Cloud hooks of the download manager */
static DownloadCloudStatus cloud;
static int cloud_sync_phase, cloud_resolution, cloud_confirm, cloud_dismissed;
static uint32_t cloud_sync_appid;
int download_cloud_sync(DownloadManager *d, uint32_t appid, int phase) { (void)d; cloud_sync_appid = appid; cloud_sync_phase = phase; return 0; }
int download_provider_ready(DownloadManager *d, uint32_t appid) { (void)d; return appid != 0; }
int download_cloud_resolve(DownloadManager *d, int resolution, int confirm) { (void)d; cloud_resolution = resolution; cloud_confirm = confirm; return 0; }
void download_cloud_dismiss(DownloadManager *d) { (void)d; ++cloud_dismissed; }
void download_cloud_status(DownloadManager *d, DownloadCloudStatus *out) { (void)d; *out = cloud; }
static uint32_t pending_list[4]; static unsigned pending_n; static uint32_t pending_added;
unsigned download_cloud_pending(DownloadManager *d, uint32_t *out, unsigned capacity)
{ (void)d; unsigned n = pending_n < capacity ? pending_n : capacity; memcpy(out, pending_list, n * sizeof(uint32_t)); return n; }
int download_cloud_pending_add(DownloadManager *d, uint32_t appid, const char *steam_id) { (void)d; (void)steam_id; pending_added = appid; return 0; }
const char *steam_cloud_failure_message(int failure) { return failure == STEAM_CLOUD_E_TRANSPORT ? "Błąd połączenia ze Steam Cloud." : "Błąd."; }
const char *steam_cloud_status_message(int status) { return status == STEAM_CLOUD_UP_TO_DATE ? "Zapisy są aktualne." : "Stan."; }
/* WP-J2: runtime and launch journal */
static int runtime_status = RUNTIME_STATUS_OK, recover_rc = 1, recover_args_seen;
static int recover_launcher_exit;
static uint32_t runtime_caps_value;
static RuntimeJournal recover_journal;
int runtime_check(const char *dir, unsigned flags, RuntimeInfo *info)
{ (void)dir; (void)flags; memset(info, 0, sizeof(*info)); info->status = runtime_status; info->capabilities = runtime_caps_value; return runtime_status; }
static int backend_on;
static const RuntimeLaunchBackend fake_backend;
const RuntimeLaunchBackend *runtime_launch_native_backend(void) { return backend_on ? &fake_backend : NULL; }
int runtime_launch_recover(const RuntimeLaunchBackend *b, const RuntimeReturnArgs *r, RuntimeJournal *j, RuntimeSessionReport *rep)
{
    (void)b; memset(rep, 0, sizeof(*rep));
    recover_args_seen = r && r->from_runtime && !strcmp(r->session, "0f1e2d3c-4b5a-4987-8a6b-5c4d3e2f1a0b") && r->has_exit && r->exit_code == 3;
    if (recover_rc) return recover_rc;
    *j = recover_journal;
    if (recover_launcher_exit) rep->found = rep->launcher_exit = 1;
    return 0;
}

/* ---------- stores ---------- */
const char *app_paths_private_root(void) { return config_root ? config_root : "/tmp/none"; }
static int root_kind = APP_ROOT_DATA;
int app_paths_root_kind(void) { return root_kind; }
/* <app0> with or without psfwd/eboot.bin (the tile template shipped with the app). */
static char app0_dir[512];
int app_paths_app0(char *out, size_t capacity) { if (!app0_dir[0]) { errno = ENOENT; return -1; } snprintf(out, capacity, "%s", app0_dir); return 0; }
static void make_app0(int with_template)
{
    const char *tmp = getenv("TMPDIR");
    snprintf(app0_dir, sizeof(app0_dir), "%s/uibn-app0-XXXXXX", tmp && tmp[0] ? tmp : "/tmp");
    CHECK(mkdtemp(app0_dir));
    if (!with_template) return;
    char path[600];
    snprintf(path, sizeof(path), "%s/psfwd", app0_dir); CHECK(!mkdir(path, 0700));
    snprintf(path, sizeof(path), "%s/psfwd/eboot.bin", app0_dir);
    FILE *f = fopen(path, "wb"); CHECK(f); fputs("x", f); fclose(f);
}
static void drop_app0(void)
{
    char path[600];
    snprintf(path, sizeof(path), "%s/psfwd/eboot.bin", app0_dir); (void)unlink(path);
    snprintf(path, sizeof(path), "%s/psfwd", app0_dir); (void)rmdir(path);
    (void)rmdir(app0_dir); app0_dir[0] = 0;
}

/* ---------- game_launch.c stub: exercises the GameLaunchOps of the glue ---------- */
static int prepare_error, start_error_code, prepare_calls, finish_calls, tile_calls, tile_result = 1, tile_errno_value;
static atomic_int start_calls, lan_fake_live;
static int guest_setup, resume_seen;
static int locate_seen = -9, owns_seen = -9, start_origin = -1, start_had_prepared, tile_had_cover, cancel_initial = -1, installed_seen;
static uint32_t finish_appid, tile_appid;
#define GAME (20000u + 100000u + 205u)   /* "Gra 00205" in the stub catalog */
static uint64_t steamid_seen;
static char locate_dir[256], name_seen[300], tile_name_seen[300], launch_language_seen[32];
static atomic_int cleanup_calls;
static int cleanup_installed, owned_dlc_seen;
int game_launch_prepare(const GameLaunchOps *o, uint32_t appid, atomic_int *cancel, GameLaunchReport *r)
{
    memset(r, 0, sizeof(*r)); ++prepare_calls;
    r->aow3_launcher = guest_setup;
    if (o->handoff && o->handoff->appid == appid) ++resume_seen;
    CHECK(o && o->backend == runtime_launch_native_backend() && o->progress && cancel);
    cancel_initial = atomic_load(cancel);
    locate_dir[0] = 0; locate_seen = o->locate(o->context, appid, locate_dir, sizeof(locate_dir));
    owns_seen = o->owns(o->context, appid); steamid_seen = o->steamid(o->context);
    SteamAppInstallInfo *info = memory_alloc(sizeof(*info)); uint8_t owned[STEAM_APPINFO_DEPOTS];
    CHECK(info && o->app_info(o->context, appid, info, owned, cancel) == 0 && info->appid == appid);
    memory_free(info);
    name_seen[0] = 0; (void)o->name(o->context, appid, name_seen, sizeof(name_seen));
    uint32_t ids[4]; installed_seen = (int)o->installed(o->context, ids, 4);
    snprintf(launch_language_seen, sizeof(launch_language_seen), "%s", o->language ? o->language : "(auto)");
    { unsigned n = 0; uint32_t dlc[4]; owned_dlc_seen = o->owned_dlc && !o->owned_dlc(o->context, appid, dlc, 4, &n, cancel) ? (int)n : -1; }
    o->progress(o->context, GAME_LAUNCH_STAGE_PREFIX, 25, 100);
    r->stage = GAME_LAUNCH_STAGE_PREFIX; r->pad_switch = 1; r->caps = 3; snprintf(r->profile_sha256, sizeof(r->profile_sha256), "%064d", 7);
    if (prepare_error) {
        r->error = prepare_error; r->stage = GAME_LAUNCH_STAGE_DRM;
        snprintf(r->reason, sizeof(r->reason), "niewspierane: SteamStub 2.1 (x86)");
        return -1;
    }
    return 0;
}
int game_launch_start(const GameLaunchOps *o, uint32_t appid, int origin, const GameLaunchReport *prepared, GameLaunchReport *r)
{
    (void)appid; memset(r, 0, sizeof(*r));
    CHECK(o);
    if (!o->backend) { r->error = GAME_LAUNCH_E_UNAVAILABLE; return -1; }
    CHECK(!atomic_load(&lan_fake_live));  /* handoff may only run after the UI has observed the stop */
    ++start_calls;
    start_origin = origin; start_had_prepared = prepared && prepared->caps == 3 && prepared->profile_sha256[0] == '0';
    r->stage = GAME_LAUNCH_STAGE_START;
    if (start_error_code) { r->error = start_error_code; snprintf(r->reason, sizeof(r->reason), "lista pełna"); return -1; }
    return 0;
}
int game_launch_finish(const RuntimeJournal *j, const RuntimeSessionReport *s, uint8_t *model, uint8_t *changes, GameLaunchHandoff *handoff)
{
    (void)s; if (model) *model = 0;
    if (handoff && j->appid == GAME) handoff->appid = j->appid;
    else if (changes) *changes = SESSION_CHANGE_EXECUTABLE;
    ++finish_calls; finish_appid = j->appid; return 0;
}
/* 1.4.5 memory fix: asked before the finish (the offer reaches the result screen), the answer goes to the launch module */
static int memfix_offer_calls, memfix_offer_before_finish, memfix_fix_calls, memfix_fix_accept = -1; static uint32_t memfix_fix_appid;
int game_launch_memory_offer(const GameLaunchOps *o, const RuntimeJournal *j, const RuntimeSessionReport *s)
{ (void)o; (void)s; ++memfix_offer_calls; memfix_offer_before_finish = !finish_calls; return j && j->appid == 777 && j->state == RUNTIME_STATE_ENDED; }
int game_launch_memory_fix(uint32_t appid, int accept) { ++memfix_fix_calls; memfix_fix_appid = appid; memfix_fix_accept = accept; return 0; }
int game_launch_presence_native(void *c, uint32_t appid,uint32_t player,uint32_t owner) { (void)player;(void)owner;(void)c; (void)appid; return 0; }
int game_launch_presence_stop(void) {return 0;}
int game_launch_profiles_cleanup(const GameLaunchOps *o, unsigned *dropped)
{
    CHECK(o && o->installed); ++cleanup_calls;
    uint32_t ids[4]; cleanup_installed = (int)o->installed(o->context, ids, 4);
    if (dropped) *dropped = 1;
    return 0;
}
int game_launch_tile(const GameLaunchOps *o, uint32_t appid, const char *name, const uint32_t *cover, unsigned w, unsigned h, PsfwdTileReport *r)
{
    (void)o; memset(r, 0, sizeof(*r)); ++tile_calls; tile_appid = appid;
    snprintf(tile_name_seen, sizeof(tile_name_seen), "%s", name ? name : "");
    tile_had_cover = cover && w == 180 && h == 270;
    if (tile_result < 0) errno = tile_errno_value;
    return tile_result;
}
int app_paths_build(AppPath which, uint32_t appid, const char *arg, char *out, size_t capacity)
{ (void)appid; (void)arg; snprintf(out, capacity, "%s", *check_root && which == APP_PATH_PW_PREFIX ? check_root : "/tmp/none/profiles"); return 0; }
int private_store_open(PrivateStore *s, const char *d, const char *l) { (void)d; (void)l; memset(s, 0, sizeof(*s)); return 0; }
void private_store_close(PrivateStore *s) { (void)s; }
/* ui-prefs.bin / ui-perf.bin served from memory (size 0: absent) for ui_bridge_net_prefs_load; everything else absent. */
static unsigned char stub_prefs[UI_PREFS_FILE_SIZE], stub_perf[UI_PREFS_FILE_SIZE];
static size_t stub_prefs_size, stub_perf_size;
int private_store_read(PrivateStore *s, const char *n, void *b, size_t c, size_t *size)
{
    (void)s;
    const unsigned char *d = !strcmp(n, UI_PREFS_FILE) ? stub_prefs : !strcmp(n, UI_PREFS_PERF_FILE) ? stub_perf : NULL;
    size_t z = d == stub_prefs ? stub_prefs_size : d == stub_perf ? stub_perf_size : 0;
    if (!z) return 1;
    if (z > c) { errno = EINVAL; return -1; }
    memcpy(b, d, z); *size = z; return 0;
}
int private_store_write(PrivateStore *s, const char *n, const void *b, size_t size) { (void)s; (void)n; (void)b; (void)size; return 0; }
int game_profile_store_open(PrivateStore *s, const char *d) { (void)d; memset(s, 0, sizeof(*s)); return 0; }
static int profile_drm = GAME_DRM_STEAMWORKS, profile_invalid, profile_saved;
int game_profile_load(PrivateStore *s, uint32_t appid, GameProfile *p)
{ (void)s; memset(p, 0, sizeof(*p)); p->appid = appid;
  if (check_error) { errno = check_error; return -1; }
  if (check_exe) snprintf(p->executable, sizeof(p->executable), "%s", check_exe);
  p->compat = GAME_COMPAT_ISSUES; p->last_played = 1700000000u; p->drm = (uint8_t)profile_drm; return 0; }
int game_profile_validate(const GameProfile *p) { (void)p; if (profile_invalid) { errno = EINVAL; return -1; } return 0; }
int game_profile_save(PrivateStore *s, const GameProfile *p) { (void)s; (void)p; ++profile_saved; return 0; }
/* wave 4: the editor saves through the launch pipeline's lock (merge into the stored profile) */
int game_launch_profile_edit(const GameProfile *p) { (void)p; ++profile_saved; return 0; }
int game_launch_profile_reset(uint32_t appid) { (void)appid; return 0; }
/* Night 2026-11-15 P1/P3: the reason of the last session and "Resetuj Windows…" */
int game_launch_last_session(uint32_t appid, SessionReason *out) { memset(out, 0, sizeof(*out)); if (appid != 220) return 1; out->code = SESSION_REASON_MISSING_MFC; out->vc_year = 2005; snprintf(out->name, sizeof(out->name), "mfc80.dll"); return 0; }
static int windows_resets; static uint32_t windows_reset_appid;
int game_launch_reset_windows(uint32_t appid) { ++windows_resets; windows_reset_appid = appid; return 0; }
/* Night 2026-11-15 L3 "Moje presety": the module is covered by tests/test_game_preset.py; here one preset "Pad" (id 1) used by 220. */
static int preset_runs, preset_saved_checks; static int preset_last_command;
int game_preset_saved(const char *dir, const GameProfile *p, GamePresetSet *scratch) { (void)dir; (void)p; (void)scratch; ++preset_saved_checks; return 0; }
int game_preset_store_load(const char *dir, GamePresetSet *set) { (void)dir; game_preset_set_init(set); return 1; }
void game_preset_set_init(GamePresetSet *set) { memset(set, 0, sizeof(*set)); set->next_id = 1; }
int game_preset_run(const GamePresetEnv *env, const GamePresetCommand *cmd, GamePresetSet *set, GamePresetResult *r)
{
    ++preset_runs; preset_last_command = cmd->command; memset(r, 0, sizeof(*r));
    if (!env->store_dir || !env->profile_load || !env->profile_save) { r->rc = -1; r->error = EINVAL; errno = EINVAL; return -1; }
    game_preset_set_init(set); set->count = 1; set->next_id = 2; set->presets[0].id = 1; snprintf(set->presets[0].name, sizeof(set->presets[0].name), "Pad");
    set->link_count = 1; set->links[0].game = 220; set->links[0].preset = 1;
    if (cmd->command == GAME_PRESET_CMD_SCAN) { r->file_count = 1; snprintf(r->files[0].path, sizeof(r->files[0].path), "x.ps5pcgl"); r->files[0].kind = GAME_PRESET_FILE_PRESET; }
    return 0;
}
uint32_t game_preset_linked(const GamePresetSet *set, uint32_t game) { return set->link_count && set->links[0].game == game ? set->links[0].preset : 0; }
unsigned game_preset_followers(const GamePresetSet *set, uint32_t id, uint32_t *out, unsigned capacity) { (void)out; (void)capacity; return set->link_count && set->links[0].preset == id; }
int game_profile_apply_preset(GameProfile *p, int preset) { if (preset < 1 || preset > 3) { errno = EINVAL; return -1; } p->preset = (uint8_t)preset; return 0; }
/* "Profil gry" setters (the real ones are covered by tests/test_game_profile.py and test_ui_bridge's own harness). */
void game_profile_reset_overrides(GameProfile *p, uint32_t bits) { p->overrides &= ~bits; }
int game_profile_set_executable(GameProfile *p, const char *path, uint8_t arch)
{ if (path) { snprintf(p->executable, sizeof(p->executable), "%s", path); p->arch = arch; p->overrides |= GAME_OVERRIDE_EXECUTABLE; } else p->overrides &= ~(uint32_t)GAME_OVERRIDE_EXECUTABLE; return 0; }
int game_profile_set_arguments(GameProfile *p, const char *a)
{ if (a) { snprintf(p->arguments, sizeof(p->arguments), "%s", a); p->overrides |= GAME_OVERRIDE_ARGUMENTS; } else p->overrides &= ~(uint32_t)GAME_OVERRIDE_ARGUMENTS; return 0; }
int game_profile_set_working_dir(GameProfile *p, const char *d)
{ if (d) { snprintf(p->working_dir, sizeof(p->working_dir), "%s", d); p->overrides |= GAME_OVERRIDE_WORKING_DIR; } else p->overrides &= ~(uint32_t)GAME_OVERRIDE_WORKING_DIR; return 0; }
int game_profile_set_env(GameProfile *p, unsigned slot, const char *e, int *code) { (void)p; (void)slot; (void)e; if (code) *code = 0; return 0; }
static int files_listed;
int game_launch_list_files(const GameLaunchOps *o, uint32_t appid, GameLaunchFiles *out)
{ (void)o; memset(out, 0, sizeof(*out)); ++files_listed; if (appid != 77) return 1; out->file_count = 1; out->files_total = 1; out->dir_count = 1; out->dirs_total = 1;
  snprintf(out->files[0].path, sizeof(out->files[0].path), "bin/Game.exe"); out->files[0].arch = 64; return 0; }

static void entry(uint32_t i, uint32_t appid, int op, int state, int phase, uint64_t done, uint64_t total)
{
    DownloadEntryStatus *e = &queue.entries[i];
    memset(e, 0, sizeof(*e));
    e->appid = appid; e->op = (uint8_t)op; e->state = (uint8_t)state; e->phase = (uint8_t)phase;
    e->bytes_done = done; e->bytes_total = total; e->speed = 1234567; e->eta_known = 1; e->eta_seconds = 90;
    e->target_id = STORAGE_ID_USB(0);
    snprintf(e->name, sizeof(e->name), "Gra %u", appid);
}

/* ---- Konto Epic Games: epic_account.h / qr_code.h stubs ---- */
static int epic_qr_calls, epic_last_command;
static char epic_last_text[64], epic_object;
/* B3: playtime after a session - Steam on the account client, Epic on the account worker. */
static int playtime_steam_calls, playtime_epic_calls; static uint32_t playtime_steam_appid; static uint64_t playtime_steam_started;
int network_playtime_after_session(NetworkClient *c, uint32_t appid, uint64_t started_at)
{ CHECK(c == &network_object); ++playtime_steam_calls; playtime_steam_appid = appid; playtime_steam_started = started_at; return 0; }
void epic_account_playtime_after_session(EpicAccount *a) { CHECK(a == (EpicAccount *)&epic_object); ++playtime_epic_calls; }
static EpicAccountStatus fake_epic_status;
static int epic_ready, gog_ready;
int epic_account_ready(EpicAccount *a) { (void)a; return epic_ready; }
void epic_account_status(EpicAccount *a, EpicAccountStatus *out) { (void)a; *out = fake_epic_status; }
int epic_account_command(EpicAccount *a, int command, const char *text)
{ (void)a; epic_last_command = command; snprintf(epic_last_text, sizeof(epic_last_text), "%s", text ? text : ""); return 0; }
const char *epic_account_code_url(void) { return "https://www.epicgames.com/id/login?redirectUrl=x"; }
int epic_account_session(EpicAccount *a, EpicSession *out) { (void)a; memset(out, 0, sizeof(*out)); errno = ENOTCONN; return -1; }
int epic_account_exchange(const EpicSession *s, char *code, size_t capacity, atomic_int *cancel) { (void)s; (void)cancel; if (capacity) code[0] = 0; return -1; }
int epic_overlay_ensure(const char *dir, const char *token, atomic_int *cancel) { (void)dir; (void)token; (void)cancel; return -1; }
int epic_install_deployment_id(const char *token, const char *ns, const char *catalog, const char *app, atomic_int *cancel, char out[EPIC_DEPLOYMENT_MAX + 1])
{ (void)token; (void)ns; (void)catalog; (void)app; (void)cancel; out[0] = 0; return 1; }   /* R2: no sidecar here */
int epic_account_ownership(const EpicSession *s, const char *ns, const char *catalog, unsigned char **token, size_t *size, atomic_int *cancel)
{ (void)s; (void)ns; (void)catalog; (void)cancel; *token = NULL; *size = 0; return -1; }
int qr_generate_https(const char *uri, SteamQRCode *out)
{ ++epic_qr_calls; memset(out, 0, sizeof(*out)); out->size = 21; out->modules[0] = (uint8_t)strlen(uri); return 0; }
/* GOG account (gog_account.h): the readiness test uses a stub without a LAN login. */
int qr_generate_lan(const char *uri, SteamQRCode *out) { (void)uri; memset(out, 0, sizeof(*out)); return -1; }
int qr_generate_lan_web(const char *uri, SteamQRCode *out) { (void)uri; memset(out, 0, sizeof(*out)); return -1; }
/* 1.4.5 "Dostęp przez sieć": no server in this harness (lan_web.c has its own test) */
const char *local_library_local_dir(LocalLibrary *l) { (void)l; return ""; }
static int lan_fake_on, lan_fake_starts, lan_fake_stops, lan_fake_requested, lan_fake_ack;
static pthread_t lan_fake_owner;
static char lan_fake_object;
LanWeb *lan_web_start(const LanWebConfig *config, char *url, size_t url_capacity, char *code, size_t code_capacity)
{
    (void)config;
    if (!lan_fake_on) { errno = EADDRNOTAVAIL; return NULL; }
    CHECK(pthread_equal(lan_fake_owner, pthread_self()) && !atomic_load(&lan_fake_live));
    ++lan_fake_starts; lan_fake_requested = lan_fake_ack = 0; atomic_store(&lan_fake_live, 1);
    snprintf(url, url_capacity, "http://198.51.100.20:9040/"); snprintf(code, code_capacity, "123456"); return (LanWeb *)(void *)&lan_fake_object;
}
static int lan_fake_ftp_starts, lan_fake_ftp_busy;
void lan_web_set_theme(LanWeb *l, unsigned theme) { (void)l; (void)theme; }
int lan_web_enable_ftp(LanWeb *l) { if (!l) return -1; ++lan_fake_ftp_starts; if (lan_fake_ftp_busy) { errno=EADDRINUSE; return -1; } return 0; }
void lan_web_ftp_address(LanWeb *l,char *out,size_t cap) { if (l) snprintf(out,cap,"%s",lan_fake_ftp_busy?"":"ftp://198.51.100.20:9050"); }
void lan_web_stats(LanWeb *l, LanWebStats *out)
{
    memset(out, 0, sizeof(*out)); if (!l) return;
    CHECK(pthread_equal(lan_fake_owner, pthread_self()) && atomic_load(&lan_fake_live));
    out->stopping = lan_fake_requested; out->finished = lan_fake_ack; out->uploading = !lan_fake_ack;
}
void lan_web_request_stop(LanWeb *l)
{
    if (!l) return; CHECK(pthread_equal(lan_fake_owner, pthread_self()) && atomic_load(&lan_fake_live)); lan_fake_requested = 1;
}
void lan_web_stop(LanWeb *l)
{
    if (!l) return; CHECK(pthread_equal(lan_fake_owner, pthread_self()) && lan_fake_requested && lan_fake_ack);
    ++lan_fake_stops; atomic_store(&lan_fake_live, 0);
}
static char gog_object;
int gog_account_ready(GogAccount *a) { (void)a; return gog_ready; }
void gog_account_status(GogAccount *a, GogAccountStatus *out) { (void)a; memset(out, 0, sizeof(*out)); out->state = PROVIDER_AUTH_SIGNED_IN; }
int gog_account_command(GogAccount *a, int command, const char *text) { (void)a; (void)command; (void)text; return -1; }
int gog_account_session(GogAccount *a, GogToken *out) { (void)a; memset(out, 0, sizeof(*out)); return -1; }
int gog_account_cache_clear_state(GogAccount *a) { (void)a; return GOG_CLEAR_NONE; }
const char *gog_account_login_url(void) { return "https://auth.gog.com/auth"; }

/* ---- 2026-10-28: covers on the disk, cache, kept titles, Home tile state/removal, "Język gry" ---- */
static unsigned prefetch_calls, prefetch_count, fetch_all_calls, fetch_cancel_calls, clear_calls, keep_calls, keep_count, lang_changed_calls;
static uint32_t prefetch_first, kept_ids[8], lang_changed_appid;
static int fetch_all_errno, clear_state_value = NET_CLEAR_NONE, epic_clear_value = EPIC_CLEAR_NONE, optout_value, optout_cleared;
static int tile_status_value = PSFWD_TILE_READY, tile_removed_flag, tile_remove_rc, tile_remove_calls;
static NetworkCoverBulk bulk_value;
void network_cover_prefetch(NetworkClient *c, const NetworkStatus *a, const uint32_t *appids, unsigned count)
{ CHECK(c == &images_object); (void)a; ++prefetch_calls; prefetch_count = count; prefetch_first = count ? appids[0] : 0; }
int network_cover_fetch_all(NetworkClient *c, NetworkClient *library, const NetworkStatus *a)
{ CHECK(c == &images_object && library == &network_object && a); ++fetch_all_calls; if (fetch_all_errno) { errno = fetch_all_errno; return -1; } bulk_value.state = NET_BULK_RUNNING; return 0; }
void network_cover_fetch_cancel(NetworkClient *c) { CHECK(c == &images_object); ++fetch_cancel_calls; bulk_value.state = NET_BULK_CANCELLED; }
void network_cover_fetch_status(NetworkClient *c, NetworkCoverBulk *out) { CHECK(c == &images_object); *out = bulk_value; }
int network_cache_clear(NetworkClient *c) { CHECK(c == &images_object); ++clear_calls; clear_state_value = NET_CLEAR_RUNNING; return 0; }
int network_cache_clear_state(NetworkClient *c, int *error) { CHECK(c == &images_object); if (error) *error = 0; return clear_state_value; }
int epic_account_cache_clear_state(EpicAccount *a) { (void)a; return epic_clear_value; }
int network_title_lookup(NetworkClient *c, uint32_t appid, ContractApp *out)
{
    CHECK(c == &network_object);
    if (appid != 0x12345u) return 1;
    memset(out, 0, sizeof(*out)); out->appid = appid; snprintf(out->name, sizeof(out->name), "Zachowany tytuł");
    return 2;
}
int network_titles_keep(NetworkClient *c, const uint32_t *appids, unsigned count)
{ CHECK(c == &network_object); ++keep_calls; keep_count = count; for (unsigned i = 0; i < count && i < 8; ++i) kept_ids[i] = appids[i]; return 0; }
const LocalNetOps *local_net_default(void) { return NULL; }
void smp_client_init(SmpClient *client, const LocalNetOps *net) { memset(client, 0, sizeof(*client)); client->net = net; }
int psfwd_tile_status(uint32_t appid, const SmpClient *smp, PsfwdTileStatus *out)
{ (void)appid; CHECK(smp); memset(out, 0, sizeof(*out)); out->state = tile_status_value; out->user_removed = tile_removed_flag; return 0; }
int psfwd_tile_remove_user(uint32_t appid, const SmpClient *smp, PsfwdTileReport *report)
{ (void)appid; CHECK(smp); memset(report, 0, sizeof(*report)); ++tile_remove_calls; return tile_remove_rc; }
int psfwd_tile_optout_get(uint32_t appid, char title_id[16]) { (void)appid; if (title_id) title_id[0] = 0; return optout_value; }
int psfwd_tile_optout_set(uint32_t appid, int removed, const char *title_id) { (void)appid; (void)title_id; if (!removed) { optout_cleared = 1; optout_value = 0; } return 0; }
static uint32_t languages_mask = 0;
int game_launch_languages(const GameLaunchOps *o, uint32_t appid, int network, GameLanguageInfo *out)
{
    CHECK(o && o->app_languages && network); memset(out, 0, sizeof(*out)); (void)appid;
    out->supported = languages_mask; out->source = languages_mask ? GAME_LANGUAGES_APPINFO : 0;
    return 0;
}
int download_game_language_changed(DownloadManager *d, uint32_t appid) { (void)d; ++lang_changed_calls; lang_changed_appid = appid; return 0; }
int download_app_languages(DownloadManager *d, uint32_t appid, uint32_t *mask, atomic_int *cancel) { (void)d; (void)appid; (void)cancel; *mask = 0; return -1; }

static unsigned valve_sent;
static int valve_cmd(uint32_t value){valve_sent=value;return 0;}
static void valve_status(UiSysUpdate *s){*s=(UiSysUpdate){.feature=UI_FEATURE_READY,.valve={.enabled=1}};}
int main(void)
{
    make_app0(1);
    memset(&status, 0, sizeof(status));
    status.auth_state = 3; status.catalog = 1; status.licenses_state = 2; status.catalog_matches = 300; status.catalog_filter = 0;
    status.licenses_total = 300; status.catalog_counts[0] = 300;
    snprintf(status.auth_steam_id, sizeof(status.auth_steam_id), "76561190000000042");
    UiBridge *b = ui_bridge_net_create(&network_object, &images_object, &dm_object);
    CHECK(b && cover_capacity == UI_NET_IMAGE_SLOTS);
    /* catalog window: one call per window move, never more rows than the window */
    UiViewRequest r = {200, 64, 0, 0, 0, 0};
    ui_bridge_sync(b, &status, &r, 1000);
    const UiModel *m = ui_bridge_model(b);
    CHECK(m->total == 300 && m->window_first == 200 && m->window_count == 64 && m->window[0].appid == 20000u + 100000u + 200u &&
          m->window[63].appid == 20000u + 100000u + 263u && !strcmp(m->window[5].name, "Gra 00205"));
    CHECK(window_calls >= 1 && window_calls <= 3 && window_rows_max <= UI_WINDOW_MAX && filter_changes == 0);
    CHECK(m->updates_feature==UI_FEATURE_READY);
    {
        UiViewRequest req=r;req.update_focus=UI_UPDATES_ACTIONS+1;
        ui_bridge_sync(b,&status,&req,1001);
        CHECK(m->updates.count==1&&m->updates.games[0].download_known&&m->updates.games[0].download==4096);
        CHECK(!strcmp(m->update_names[UI_UPDATES_ACTIONS],"Zachowany tytuł"));
        UiIntent input={UI_INTENT_UPDATES_TOGGLE,0x12345u,0};
        CHECK(!ui_bridge_intent(b,&input,1001)&&selected_update==0x12345u);
        input=(UiIntent){UI_INTENT_UPDATES_CHECK,0,0};CHECK(!ui_bridge_intent(b,&input,1001)&&checks==1);
        input.kind=UI_INTENT_UPDATES_CANCEL;CHECK(!ui_bridge_intent(b,&input,1002)&&stopped_checks==1);
        input=(UiIntent){UI_INTENT_UPDATES_ENQUEUE,0,1};CHECK(!ui_bridge_intent(b,&input,1002)&&bulk_updates==2);
        req.update_focus=0;req.cdn_provider=PROVIDER_GOG+1;ui_bridge_sync(b,&status,&req,1002);
        CHECK(!m->updates.count&&m->cdn.count==1&&!strcmp(m->cdn.hosts[0].host,"cdn.example"));
        input=(UiIntent){UI_INTENT_CDN_TEST,PROVIDER_GOG,0};CHECK(!ui_bridge_intent(b,&input,1003)&&server_tests==1&&server_provider==PROVIDER_GOG);
        input=(UiIntent){UI_INTENT_CDN_SELECT,PROVIDER_GOG,1};CHECK(!ui_bridge_intent(b,&input,1003)&&server_provider==PROVIDER_GOG&&server_row==1);
        ui_bridge_sync(b,&status,&r,1003);
    }

    /* 20 000 games: the last window is reached with one call (no page walk) */
    games = 20000; status.licenses_total = 20000; status.catalog_counts[0] = 20000; catalog_publish();
    uint32_t calls_before = window_calls;
    UiViewRequest last = {19936, 64, 0, 0, 0, 0};
    ui_bridge_sync(b, &status, &last, 1004);
    CHECK(m->total == 20000 && m->window_first == 19936 && m->window_count == 64 &&
          m->window[0].appid == 20000u + 100000u + 19936u && m->window[63].appid == 20000u + 100000u + 19999u);
    CHECK(window_calls - calls_before <= 2);
    /* position of a game outside the window comes from the catalog */
    CHECK(ui_bridge_find(b, 20000u + 100000u + 5000u) == 5000 && find_calls == 1);
    CHECK(ui_bridge_find(b, 20000u + 100000u + 19940u) == 19940 && find_calls == 1);  /* inside the window */
    CHECK(ui_bridge_find(b, 20000u + 700000u + 3u) == -1);                           /* other filter */
    /* "DLC i inne" uses the not-games filter (one change, not a cycle) */
    UiIntent tab = {UI_INTENT_TAB, 0, UI_TAB_OTHER}, show_dlc = {UI_INTENT_PREF_DLC_TAB, 0, 1};
    UiViewRequest top = {0, 64, 0, 0, 0, 0};
    for (unsigned i = 0; i < 500 && m->prefs.state == UI_PREFS_LOADING; ++i) {
        usleep(2000); ui_bridge_sync(b, &status, &last, 1008);
    }
    CHECK(m->prefs.state == UI_PREFS_LOADED);
    CHECK(!ui_bridge_intent(b, &show_dlc, 1009));   /* the tab is hidden by default (2026-10-30) */
    CHECK(!ui_bridge_intent(b, &tab, 1010));
    ui_bridge_sync(b, &status, &top, 1016);
    ui_bridge_sync(b, &status, &top, 1017);
    CHECK(status.catalog_filter == NETWORK_FILTER_NOT_GAMES && filter_changes == 1 && m->total == 120 &&
          m->window_count == 64 && m->window[0].appid == 20000u + 700000u && m->window[63].appid == 20000u + 700000u + 63u);
    CHECK(provider_calls > 0 && provider_seen == LIBRARY_PROVIDERS_ALL && m->providers == 0);   /* one platform: no platform tabs */
    CHECK(view_calls == provider_calls);   /* O14: the console glue uses the one-call path only */
    tab.value = UI_TAB_ALL; (void)ui_bridge_intent(b, &tab, 1020);
    ui_bridge_sync(b, &status, &r, 1032);
    ui_bridge_sync(b, &status, &r, 1033);
    CHECK(status.catalog_filter == 0 && filter_changes == 2 && m->window[0].appid == 20000u + 100000u + 200u);
    /* details of a game outside the window (a DLC): name from the AppID lookup */
    UiViewRequest dlc = {200, 64, 20000u + 700000u + 7u, 0, 0, 0};
    uint32_t lookups = lookup_calls;
    ui_bridge_sync(b, &status, &dlc, 1034);
    CHECK(lookup_calls > lookups && m->detail.valid && !strcmp(m->detail.game.name, "Gra 00007"));
    /* not ready: no rows, lookups absent, filter refused */
    catalog_down = 1;
    UiViewRequest gone = {0, 64, 20000u + 700000u + 8u, 0, 0, 0};
    status.metadata_updated_at = 99; /* new catalog key: the window is fetched again */
    ui_bridge_sync(b, &status, &gone, 1036);
    CHECK(m->total == 0 && m->window_count == 0 && !m->detail.valid);
    catalog_down = 0; status.metadata_updated_at = 0;
    games = 300; status.licenses_total = 300; status.catalog_counts[0] = 300; catalog_publish();
    /* download queue mapping */
    memset(&queue, 0, sizeof(queue));
    entry(0, 501, DL_OP_INSTALL, DL_STATE_DONE, 0, 10, 10);
    entry(1, 502, DL_OP_INSTALL, DL_STATE_FAILED, 0, 0, 0);
    queue.entries[1].error = DL_ERR_NETWORK; queue.entries[1].hint = DL_HINT_CHECK_NETWORK;
    entry(2, 503, DL_OP_INSTALL, DL_STATE_RUNNING, DL_PHASE_DOWNLOAD, 250, 1000);
    entry(3, 504, DL_OP_UPDATE, DL_STATE_WAITING, 0, 0, 0);
    queue.entries[3].retry_seconds = 25; queue.entries[3].eta_known = 0;
    entry(4, 505, DL_OP_VERIFY, DL_STATE_RUNNING, DL_PHASE_VERIFY, 5, 10);
    entry(5, 506, DL_OP_INSTALL, DL_STATE_CANCELLED, 0, 0, 0);
    entry(6, 507, DL_OP_INSTALL, DL_STATE_PAUSED, 0, 0, 0);
    queue.count = 7; queue.active = 2; queue.ready = 1;
    ui_bridge_sync(b, &status, &r, 1048);
    CHECK(m->downloads_feature == UI_FEATURE_READY && m->download_count == 5);
    CHECK(m->downloads[0].appid == 503 && m->downloads[0].state == UI_INSTALL_DOWNLOADING && m->downloads[0].progress == 25 &&
          m->downloads[0].active && m->downloads[0].rate == 1234567 && m->downloads[0].eta_seconds == 90 &&
          !strcmp(m->downloads[0].status, "Instalacja · Pobieranie plików") && !strcmp(m->downloads[0].name, "Gra 503"));
    CHECK(m->downloads[1].appid == 504 && m->downloads[1].state == UI_INSTALL_QUEUED && m->downloads[1].retry_seconds == 25 &&
          m->downloads[1].eta_seconds == UI_UNKNOWN && m->downloads[1].progress == UI_PROGRESS_UNKNOWN);
    CHECK(m->downloads[2].appid == 505 && m->downloads[2].state == UI_INSTALL_VERIFYING);
    CHECK(m->downloads[3].appid == 507 && m->downloads[3].state == UI_INSTALL_PAUSED);
    CHECK(m->downloads[4].appid == 502 && m->downloads[4].state == UI_INSTALL_UNKNOWN &&
          !strcmp(m->downloads[4].hint, "Błąd sieci — sprawdź połączenie"));
    CHECK(m->install_feature == UI_FEATURE_READY && m->manage_feature == UI_FEATURE_READY && m->launch_feature == UI_FEATURE_MISSING &&
          m->tile_feature == UI_FEATURE_READY);   /* no launch backend in this build; tiles need only /data */
    queue.entries[1].op = DL_OP_VERIFY; queue.entries[1].error = DL_ERR_DAMAGED;
    ui_bridge_sync(b, &status, &r, 1049); CHECK(m->downloads[4].verify_failed);
    entry(7, 502, DL_OP_VERIFY, DL_STATE_DONE, 0, 10, 10); ++queue.count;
    ui_bridge_sync(b, &status, &r, 1050); CHECK(!m->downloads[4].verify_failed);
    --queue.count; queue.entries[1].op = DL_OP_INSTALL; queue.entries[1].error = DL_ERR_NETWORK;
    /* the manager put the image cache back to its default: the bridge shrinks it again when the queue idles */
    cover_capacity = 64; queue.active = -1;
    ui_bridge_sync(b, &status, &r, 1064);
    CHECK(cover_capacity == UI_NET_IMAGE_SLOTS);
    /* wave 4: every queue entry reaches Pobieranie (the model used to stop at 8 of 32) */
    { DownloadStatus saved = queue;
      memset(&queue, 0, sizeof(queue));
      for (int i = 0; i < 12; ++i) entry(i, 601u + (uint32_t)i, DL_OP_INSTALL, DL_STATE_QUEUED, 0, 0, 0);
      queue.count = 12; queue.active = -1; queue.ready = 1;
      ui_bridge_sync(b, &status, &r, 1065);
      const UiDownload *last = &m->downloads[m->download_count ? m->download_count - 1 : 0];
      CHECK(m->download_count == 12 && last->appid == 612 && last->state == UI_INSTALL_QUEUED);
      queue = saved; ui_bridge_sync(b, &status, &r, 1066); CHECK(m->download_count == 5); }
    /* console finding: verification/commit report their own bytes, progress, speed and ETA; pause shows at once */
    { DownloadStatus saved = queue;
      memset(&queue, 0, sizeof(queue));
      entry(0, 701, DL_OP_INSTALL, DL_STATE_RUNNING, DL_PHASE_VALIDATE, 34700, 35100);
      queue.entries[0].phase_done = 1210; queue.entries[0].phase_total = 3470; queue.entries[0].eta_seconds = 55;
      entry(1, 702, DL_OP_INSTALL, DL_STATE_RUNNING, DL_PHASE_COMMIT, 10, 20);
      queue.entries[1].phase_done = 5; queue.entries[1].phase_total = 20; queue.entries[1].stopping = 1;
      entry(2, 703, DL_OP_UPDATE, DL_STATE_RUNNING, DL_PHASE_DOWNLOAD, 10, 20);
      queue.entries[2].phase_total = 0; queue.entries[2].stopping = 2;
      queue.count = 3; queue.active = 0; queue.ready = 1;
      ui_bridge_sync(b, &status, &r, 1067);
      const UiDownload *v = &m->downloads[0], *c = &m->downloads[1], *x = &m->downloads[2];
      CHECK(m->download_count == 3 && v->state == UI_INSTALL_VERIFYING && v->local == UI_LOCAL_VALIDATE && v->bytes_done == 1210 &&
            v->bytes_total == 3470 && v->progress == 34 && v->rate == 1234567 && v->eta_seconds == 55 && !v->stopping);
      CHECK(c->state == UI_INSTALL_DOWNLOADING && c->local == UI_LOCAL_COMMIT && c->progress == 25 && c->stopping == 1 &&
            !strcmp(c->status, "Instalacja · Wstrzymywanie…"));
      CHECK(x->local == UI_LOCAL_NONE && x->progress == 50 && x->stopping == 2 && !strcmp(x->status, "Aktualizacja · Anulowanie…"));
      /* docs/I18N.md: the bridge's own words follow the app language at the next sync (operation names: download_manager) */
      CHECK(!i18n_set_language("en")); ui_bridge_sync(b, &status, &r, 1067);
      CHECK(!strcmp(c->status, "Instalacja · Pausing…") && !strcmp(x->status, "Aktualizacja · Cancelling…"));
      CHECK(!i18n_set_language("pl")); ui_bridge_sync(b, &status, &r, 1067); CHECK(!strcmp(c->status, "Instalacja · Wstrzymywanie…"));
      queue = saved; ui_bridge_sync(b, &status, &r, 1068); CHECK(m->download_count == 5); }
    /* intents -> download manager */
    UiIntent in = {UI_INTENT_PAUSE, 503, 0};
    CHECK(!ui_bridge_intent(b, &in, 1070) && calls[C_PAUSE] == 1 && last_appid == 503);
    in.kind = UI_INTENT_RESUME; CHECK(!ui_bridge_intent(b, &in, 1071) && calls[C_RESUME] == 1);
    in.kind = UI_INTENT_CANCEL; CHECK(!ui_bridge_intent(b, &in, 1072) && calls[C_CANCEL] == 1);
    in.kind = UI_INTENT_UPDATE; CHECK(!ui_bridge_intent(b, &in, 1073) && calls[C_UPDATE] == 1);
    in.kind = UI_INTENT_VERIFY; CHECK(!ui_bridge_intent(b, &in, 1074) && calls[C_VERIFY] == 1);
    in.kind = UI_INTENT_UNINSTALL; CHECK(!ui_bridge_intent(b, &in, 1075) && calls[C_UNINSTALL] == 1 && last_flags == 0);
    in.value = UI_REMOVE_PURGE; CHECK(!ui_bridge_intent(b, &in, 1075) && calls[C_UNINSTALL] == 2 && last_flags == DL_ENQUEUE_PURGE); in.value = 0; CHECK(named >= 2);
    { UiIntent del = {UI_INTENT_LOCAL_DELETE, GAME_ID(PROVIDER_LOCAL, 3), UI_REMOVE_PURGE}; int moves = calls[C_MOVE];
      CHECK(!ui_bridge_intent(b, &del, 1075) && calls[C_MOVE] == moves + 1 && last_flags == DL_ENQUEUE_PURGE); }
    in.kind = UI_INTENT_REFRESH_TARGETS; CHECK(!ui_bridge_intent(b, &in, 1076) && calls[C_REFRESH] == 1);
    in.kind = UI_INTENT_PLAY; CHECK(ui_bridge_intent(b, &in, 1077) == 1 && m->notice == UI_NOTICE_UNAVAILABLE); /* no launch backend */
    fail_errno = EEXIST; in.kind = UI_INTENT_PAUSE;
    CHECK(ui_bridge_intent(b, &in, 1079) == 1 && m->notice == UI_NOTICE_BUSY);
    fail_errno = 0;
    /* details: size query once, then the size; update available */
    memset(&app_state, 0, sizeof(app_state)); size_queries = 0; /* the DLC detail above asked once */
    UiViewRequest d = {200, 64, 20000u + 100000u + 205u, 0, 0, 0};
    ui_bridge_sync(b, &status, &d, 1100);
    ui_bridge_sync(b, &status, &d, 1116);
    CHECK(size_queries == 1 && m->detail.size_pending && !m->detail.required_bytes && !strcmp(m->detail.game.name, "Gra 00205"));
    app_state.size_known = 1; app_state.install_size = 5ull << 30; app_state.update = DL_UPDATE_AVAILABLE;
    app_state.install_state = INSTALL_INSTALLED; app_state.target_id = STORAGE_ID_USB(0); app_state.size_on_disk = 4ull << 30;
    ui_bridge_sync(b, &status, &d, 1132);
    CHECK(m->detail.required_bytes == 5ull << 30 && !m->detail.size_pending && m->detail.update == 2 &&
          m->detail.target_id == STORAGE_ID_USB(0) && m->detail.size_on_disk == 4ull << 30);
    /* profiles are read on the worker (stubbed store) */
    for (int i = 0; i < 200 && !m->detail.has_profile; ++i) { usleep(2000); ui_bridge_sync(b, &status, &d, 1200 + (uint64_t)i); }
    CHECK(m->detail.has_profile && m->detail.compat == GAME_COMPAT_ISSUES && m->detail.last_played == 1700000000u);
    /* WP-J2: Cloud status mapping and decisions through the download manager */
    CHECK(m->cloud_feature == UI_FEATURE_READY && m->profile_feature == UI_FEATURE_READY && m->data_root[0]);
    memset(&cloud, 0, sizeof(cloud));
    cloud.state = DL_CLOUD_DECISION; cloud.appid = 20000u + 100000u + 205u; cloud.revision = 4; cloud.phase = DL_CLOUD_BEFORE_LAUNCH;
    cloud.summary.status = STEAM_CLOUD_CONFLICT; cloud.summary.local_files = 3; cloud.summary.remote_files = 5;
    cloud.summary.local_latest = 1761300000; cloud.summary.remote_latest = 1761400000; cloud.summary.remote_bytes = 4096;
    cloud.summary.first_overwrite = 1; cloud.pending_remote = 1;
    ui_bridge_sync(b, &status, &d, 1500);
    CHECK(m->cloud.state == UI_CLOUD_DECISION && m->cloud.choice == UI_CLOUD_CHOICE_CONFLICT && m->cloud.local_files == 3 &&
          m->cloud.remote_files == 5 && m->cloud.remote_latest == 1761400000 && m->cloud.first_overwrite && m->cloud.pending_remote &&
          m->cloud.phase == UI_CLOUD_PHASE_BEFORE && m->detail.cloud == 2 && !m->cloud.message[0]);
    cloud.summary.status = STEAM_CLOUD_NEEDS_ACCOUNT; ui_bridge_sync(b, &status, &d, 1516);
    CHECK(m->cloud.choice == UI_CLOUD_CHOICE_ACCOUNT);
    in.kind = UI_INTENT_CLOUD_RESOLVE; in.value = UI_CLOUD_KEEP_LOCAL | 1u << 8;
    CHECK(!ui_bridge_intent(b, &in, 1520) && cloud_resolution == STEAM_CLOUD_KEEP_LOCAL && cloud_confirm == 1);
    in.kind = UI_INTENT_CLOUD_DISMISS; CHECK(!ui_bridge_intent(b, &in, 1521) && cloud_dismissed == 1);
    in.kind = UI_INTENT_CLOUD; in.appid = 501; CHECK(!ui_bridge_intent(b, &in, 1522) && cloud_sync_appid == 501 && cloud_sync_phase == DL_CLOUD_AFTER_SESSION);
    cloud.state = DL_CLOUD_FAILED; cloud.failure = STEAM_CLOUD_E_TRANSPORT; ui_bridge_sync(b, &status, &d, 1530);
    /* docs/I18N.md section 9: the message as a code (drawn in the active language), message = its built-in Polish text */
    CHECK(m->cloud.state == UI_CLOUD_FAILED && i18n_code_key(&m->cloud.message_code) == I18N_MOD_CLOUD_FAILURE_TRANSPORT &&
          !strcmp(m->cloud.message, i18n_builtin_text(I18N_LANG_PL, I18N_MOD_CLOUD_FAILURE_TRANSPORT)));
    { char en[128]; CHECK(i18n_code_builtin(I18N_LANG_EN, &m->cloud.message_code, en, sizeof(en)) > 0 && strstr(en, "Steam") && strcmp(en, m->cloud.message)); }
    cloud.state = DL_CLOUD_DONE; cloud.summary.status = STEAM_CLOUD_UP_TO_DATE; ui_bridge_sync(b, &status, &d, 1540);
    CHECK(m->cloud.state == UI_CLOUD_DONE && i18n_code_key(&m->cloud.message_code) == I18N_MOD_CLOUD_STATUS_UP_TO_DATE &&
          !strcmp(m->cloud.message, i18n_builtin_text(I18N_LANG_PL, I18N_MOD_CLOUD_STATUS_UP_TO_DATE)) && m->detail.cloud == 1);
    /* WP-J2: the profile editor reads, presets and saves through game_profile */
    in.kind = UI_INTENT_PROFILE; in.appid = 501; CHECK(!ui_bridge_intent(b, &in, 1550));
    for (int i = 0; i < 200 && m->profile.state != UI_PROFILE_READY; ++i) { usleep(2000); ui_bridge_sync(b, &status, &d, 1560 + (uint64_t)i); }
    CHECK(m->profile.state == UI_PROFILE_READY && m->profile.appid == 501 && m->profile.existed);
    /* The real editor behind the worker and queue guard, with a temporary game folder. */
    config_root = getenv("CONFIG_TEST_DIR");
    CHECK(config_root && m->config_feature == UI_FEATURE_READY);
    app_state.target_id = STORAGE_ID_INTERNAL;
    for (unsigned step = 0; step < 7; ++step) {
        game_running = step == 5; config_blocked = step == 3; app_state.queued = step == 0 || step == 4 ? 1 : -1;
        UiIntent request = {UI_INTENT_CONFIG, 501, step < 2 ? CONFIG_SCAN : CONFIG_OPEN};
        if (step < 3) CHECK(!ui_bridge_intent(b, &request, 1760 + step));
        else CHECK(!ui_bridge_profile_text(b, 501, UI_PTEXT_CONFIG_EDIT, "Width=900", 1760 + step));
        CHECK(m->config_busy && !m->config);
        for (int i = 0; i < 500 && m->config_busy; ++i) { usleep(2000); ui_bridge_sync(b, &status, &d, 1760 + step); }
        CHECK(!m->config_busy && !reserved && m->config);
        if (!step || (step >= 3 && step <= 5)) CHECK(m->config_status == CONFIG_BUSY);
        if (step == 1) CHECK(m->config_files == 1);
        if (step >= 2) CHECK(m->config_lines == 1 && !strcmp(game_config_line(&m->config->doc, 0), step == 6 ? "Width=900" : "Width=800"));
        if (step == 6) CHECK(m->config_status == CONFIG_SAVED && m->config->previous);
    }
    CHECK(!ui_bridge_intent(b, &(UiIntent){UI_INTENT_CONFIG, 501, CONFIG_CLOSE}, 1770) && !m->config);
    config_root = NULL;
    in.kind = UI_INTENT_PROFILE_SET; in.value = UI_PROFILE_VALUE(UI_PFIELD_PRESET, 3); CHECK(!ui_bridge_intent(b, &in, 1800) && m->profile.preset == 3);
    in.kind = UI_INTENT_PROFILE_CLOSE; CHECK(!ui_bridge_intent(b, &in, 1801));
    for (int i = 0; i < 200 && m->profile.state != UI_PROFILE_NONE; ++i) { usleep(2000); ui_bridge_sync(b, &status, &d, 1802 + (uint64_t)i); }
    CHECK(profile_saved == 1 && m->notice == UI_NOTICE_PROFILE_SAVED);
    /* install with the display name of the game on screen */
    m = ui_bridge_model(b);
    ui_bridge_destroy(b);
    /* Integration (step 2): the launch pipeline glue (game_launch.c stubbed above). */
    /* GameLaunchOps over the download manager and the client: locate (queued / not installed / drive / folder). */
    memset(&app_state, 0, sizeof(app_state)); app_state.install_state = INSTALL_INSTALLED; app_state.target_id = STORAGE_ID_INTERNAL;
    app_state.queued = -1;
    { /* Profile worker probes only known paths, never a missing game root or an uncreated prefix. */
      char path[512], game[512]; char *dir = realpath(app0_dir, NULL);
      CHECK(dir && strlen(dir) < sizeof(check_root)); strcpy(check_root, dir); free(dir);
      check_error = EINVAL; CHECK(ui_bridge_net_test_attention(220) == UI_CHECK_PROFILE);
      check_error = ENOTSUP; CHECK(!ui_bridge_net_test_attention(220));
      check_error = 0; check_exe = "bin/start.exe"; CHECK(!ui_bridge_net_test_attention(220));
      snprintf(game, sizeof(game), "%s/steam-220", check_root); CHECK(!mkdir(game, 0700));
      CHECK(ui_bridge_net_test_attention(220) == UI_CHECK_MISSING);
      target_status = STORAGE_STATUS_ABSENT; CHECK(!ui_bridge_net_test_attention(220)); target_status = STORAGE_STATUS_READY;
      check_exe = "../psfwd/eboot.bin"; CHECK(!ui_bridge_net_test_attention(220));
      check_exe = "bin/eboot.bin"; snprintf(path, sizeof(path), "%s/steam-220/bin", check_root);
      CHECK(!symlink("../psfwd", path)); CHECK(ui_bridge_net_test_attention(220) == UI_CHECK_MISSING);
      CHECK(!unlink(path) && !rmdir(game)); check_exe = NULL;
      snprintf(path, sizeof(path), "%s/drive_c", check_root); CHECK(!mkdir(path, 0700));
      CHECK(!ui_bridge_net_test_attention(220));
      snprintf(path, sizeof(path), "%s/" RUNTIME_STAMP, check_root);
      FILE *f = fopen(path, "wx"); CHECK(f); fputs("0.2.0-ps5pcgl.46\n", f); fclose(f);
      CHECK(ui_bridge_net_test_attention(220) == UI_CHECK_PREFIX);
      CHECK(!unlink(path)); snprintf(path, sizeof(path), "%s/drive_c", check_root); CHECK(!rmdir(path));
      check_root[0] = 0; }
    { int error = 0; CHECK(ui_bridge_net_test_launch(0, GAME, &error) == 0 && locate_seen == 0 &&
                           !strcmp(locate_dir, "/data/ps5steam/games/steam-120205") && owns_seen == 1 &&
                           steamid_seen == 76561190000000042ull && app_info_calls == 1 && !strcmp(name_seen, "Gra 00205") &&
                           installed_seen == 2 && cancel_initial == 0); }
    owns_value=-1;
    { int error=0; (void)ui_bridge_net_test_launch(0,0x12345u,&error);CHECK(owns_seen==-1); }
    owns_value=-2;status.auth_state=7;
    { int error=0; (void)ui_bridge_net_test_launch(0,GAME,&error);CHECK(owns_seen==-2&&steamid_seen==76561190000000042ull); }
    owns_value=1;status.auth_state=3;
    app_state.queued = 3;
    { int error = 0; (void)ui_bridge_net_test_launch(0, GAME, &error); CHECK(locate_seen == 2); }
    app_state.queued = -1; app_state.install_state = INSTALL_BROKEN;
    { int error = 0; (void)ui_bridge_net_test_launch(0, GAME, &error); CHECK(locate_seen == 1); }
    app_state.install_state = INSTALL_INSTALLED; target_status = STORAGE_STATUS_ABSENT;
    { int error = 0; (void)ui_bridge_net_test_launch(0, GAME, &error); CHECK(locate_seen == 3); }
    target_status = STORAGE_STATUS_READY;
    status.auth_state = 0;
    { int error = 0; (void)ui_bridge_net_test_launch(0, GAME, &error); CHECK(steamid_seen == 0); }
    status.auth_state = 3;
    /* error codes: every pipeline error maps to its own launch-screen text */
    static const int expect[GAME_LAUNCH_E_COUNT] = {0, UI_LAUNCH_E_UNAVAILABLE, UI_LAUNCH_E_RUNTIME_MISSING, UI_LAUNCH_E_RUNTIME_DAMAGED,
        UI_LAUNCH_E_NO_DATA, UI_LAUNCH_E_NOT_INSTALLED, UI_LAUNCH_E_BUSY, UI_LAUNCH_E_LICENSE, UI_LAUNCH_E_OFFLINE, UI_LAUNCH_E_EXECUTABLE,
        UI_LAUNCH_E_UNSUPPORTED, UI_LAUNCH_E_DRM, UI_LAUNCH_E_STEAMWORKS, UI_LAUNCH_E_PREFIX, UI_LAUNCH_E_SPACE, UI_LAUNCH_E_PROFILE,
        UI_LAUNCH_E_LIBRARY_FULL, UI_LAUNCH_E_REFUSED, UI_LAUNCH_E_CANCELLED, UI_LAUNCH_E_FAILED};
    for (int e = 1; e < GAME_LAUNCH_E_COUNT; ++e) {
        prepare_error = e; int error = 0;
        CHECK(ui_bridge_net_test_launch(0, GAME, &error) == -1 && error == expect[e]);
    }
    prepare_error = 0;
    /* start: prepares first when the preparation is not for this game, then the start keeps its caps/digest */
    { int error = 0; CHECK(ui_bridge_net_test_launch(1, GAME, &error) == -1 && error == UI_LAUNCH_E_UNAVAILABLE); }
    backend_on = 1;
    { int calls = prepare_calls, error = 0;
      CHECK(ui_bridge_net_test_launch(1, GAME, &error) == 0 && prepare_calls == calls + 1 && start_calls == 1 && start_had_prepared &&
            start_origin == RUNTIME_ORIGIN_LIBRARY);
      start_error_code = GAME_LAUNCH_E_LIBRARY_FULL;
      CHECK(ui_bridge_net_test_launch(1, GAME, &error) == -1 && error == UI_LAUNCH_E_LIBRARY_FULL);
      start_error_code = 0; }
    /* through the bridge: launch feature with a backend, progress + failure detail on the launch screen */
    backend_on = 1; prepare_error = GAME_LAUNCH_E_DRM;
    b = ui_bridge_net_create(&network_object, &images_object, &dm_object);
    CHECK(b);
    m = ui_bridge_model(b);
    ui_bridge_sync(b, &status, &r, 2500);
    CHECK(m->launch_feature == UI_FEATURE_READY && m->tile_feature == UI_FEATURE_READY);
    {   /* without the template in the app package: no tiles */
        drop_app0(); make_app0(0);
        UiBridge *plain = ui_bridge_net_create(&network_object, &images_object, &dm_object);
        CHECK(plain);
        ui_bridge_sync(plain, &status, &r, 2500);
        CHECK(ui_bridge_model(plain)->tile_feature == UI_FEATURE_MISSING && ui_bridge_model(plain)->launch_feature == UI_FEATURE_READY);
        ui_bridge_destroy(plain);
        drop_app0(); make_app0(1);
    }
    { UiIntent play = {UI_INTENT_PLAY, GAME, 0}; CHECK(!ui_bridge_intent(b, &play, 2501)); }
    for (int i = 0; i < 300 && m->launch.state != UI_LAUNCH_FAILED; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 2502 + (uint64_t)i); }
    CHECK(m->launch.state == UI_LAUNCH_FAILED && m->launch.error == UI_LAUNCH_E_DRM && m->launch.stage == UI_LAUNCH_STAGE_DRM &&
          !strcmp(m->launch.reason, "niewspierane: SteamStub 2.1 (x86)") && m->runtime == UI_RUNTIME_READY);
    CHECK(m->runtime_pad_switch);
    prepare_error = GAME_LAUNCH_E_RUNTIME_MISSING;
    { UiIntent retry = {UI_INTENT_LAUNCH_RETRY, GAME, 0}; CHECK(!ui_bridge_intent(b, &retry, 2810)); }
    for (int i = 0; i < 300 && m->launch.state != UI_LAUNCH_FAILED; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 2811 + (uint64_t)i); }
    CHECK(m->runtime == UI_RUNTIME_MISSING && !m->runtime_pad_switch && m->runtime_caps_known);
    /* a successful preparation, the Cloud step, then the start (library origin) */
    prepare_error = 0; start_calls = 0; guest_setup = 1;
    memset(&cloud, 0, sizeof(cloud));
    { UiIntent retry = {UI_INTENT_LAUNCH_RETRY, GAME, 0}; CHECK(!ui_bridge_intent(b, &retry, 2900)); }
    for (int i = 0; i < 300 && m->launch.state != UI_LAUNCH_CLOUD; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 2901 + (uint64_t)i); }
    CHECK(m->launch.state == UI_LAUNCH_CLOUD && !m->launch.reason[0]);
    CHECK(m->launch.note == UI_LAUNCH_NOTE_AOW3_GUEST);
    guest_setup = 0;
    cloud.state = DL_CLOUD_DONE; cloud.appid = GAME;
    for (int i = 0; i < 300 && m->launch.state != UI_LAUNCH_WAITING; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 3300 + (uint64_t)i); }
    CHECK(m->launch.state == UI_LAUNCH_WAITING && start_calls == 1 && start_origin == RUNTIME_ORIGIN_LIBRARY && start_had_prepared);
    /* Home tile on the worker -> notice; then without /data the feature is off */
    { UiIntent tile = {UI_INTENT_TILE, GAME, 0}; CHECK(!ui_bridge_intent(b, &tile, 3700)); }
    for (int i = 0; i < 300 && m->notice != UI_NOTICE_TILE_PENDING; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 3701 + (uint64_t)i); }
    CHECK(m->notice == UI_NOTICE_TILE_PENDING && tile_calls == 1 && tile_appid == GAME && !strcmp(tile_name_seen, "Gra 00205") && !tile_had_cover);
    root_kind = APP_ROOT_LEGACY;
    ui_bridge_sync(b, &status, &r, 4100);
    CHECK(m->tile_feature == UI_FEATURE_MISSING);
    root_kind = APP_ROOT_DATA;
    /* "tile after install": an install that finishes while the app runs (entries DONE at start are only remembered) */
    memset(&queue, 0, sizeof(queue)); queue.ready = 1; queue.active = -1;
    entry(0, GAME, DL_OP_INSTALL, DL_STATE_DONE, 0, 10, 10);           /* finished before the preference */
    entry(1, 909, DL_OP_INSTALL, DL_STATE_RUNNING, DL_PHASE_DOWNLOAD, 5, 10);
    queue.count = 2;
    int tiles_before = tile_calls;
    ui_bridge_sync(b, &status, &r, 4101);
    { UiIntent pref = {UI_INTENT_PREF_TILES, 0, UI_TILES_AFTER_INSTALL}; CHECK(!ui_bridge_intent(b, &pref, 4102)); }
    for (int i = 0; i < 20; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 4102 + (uint64_t)i); }
    CHECK(tile_calls == tiles_before && m->prefs.tiles == UI_TILES_AFTER_INSTALL);
    /* "Okładki SteamGridDB dla GOG i Epic" reaches the images client once per change (off at start: nothing to tell). */
    CHECK(!auto_calls);
    { UiIntent pref = {UI_INTENT_PREF_SGDB_COVERS, 0, 1}; CHECK(!ui_bridge_intent(b, &pref, 4103)); }
    ui_bridge_sync(b, &status, &r, 4104); ui_bridge_sync(b, &status, &r, 4105);
    CHECK(auto_calls == 1 && auto_value == 1 && m->prefs.sgdb_covers == 1);
    { UiIntent pref = {UI_INTENT_PREF_SGDB_COVERS, 0, 0}; CHECK(!ui_bridge_intent(b, &pref, 4106)); }
    ui_bridge_sync(b, &status, &r, 4107); CHECK(auto_calls == 2 && auto_value == 0);
    queue.entries[1].state = DL_STATE_DONE;
    for (int i = 0; i < 300 && tile_calls == tiles_before; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 4130 + (uint64_t)i); }
    CHECK(tile_calls == tiles_before + 1 && tile_appid == 909);
    for (int i = 0; i < 20; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 4500 + (uint64_t)i); }
    CHECK(tile_calls == tiles_before + 1);                                /* once per finished install */
    memset(&queue, 0, sizeof(queue)); queue.active = -1;
    /* Custom covers: the picker opens on the images client, previews become textures, a choice is applied once. */
    { UiIntent open = {UI_INTENT_COVER_OPEN, GAME, 0}; CHECK(!ui_bridge_intent(b, &open, 4600)); }
    ui_bridge_sync(b, &status, &r, 4601); ui_bridge_sync(b, &status, &r, 4602);
    CHECK(pick_seen == GAME && m->cover_feature == UI_FEATURE_READY && m->cover_pick.appid == GAME && m->cover_pick.state == UI_PICK_READY &&
          m->cover_pick.count == 2 && m->cover_pick.items[0].texture && !m->cover_pick.items[1].texture);
    { DlTexture t; CHECK(!ui_bridge_texture(b, m->cover_pick.items[0].texture, &t) && ((const uint32_t *)t.pixels)[0] == 0x123456u); }
    { UiIntent bad = {UI_INTENT_COVER_SET, GAME, 1}; CHECK(ui_bridge_intent(b, &bad, 4603) == 1 && !apply_calls); }   /* not READY */
    { UiIntent set = {UI_INTENT_COVER_SET, GAME, 0}; CHECK(!ui_bridge_intent(b, &set, 4604)); }
    ui_bridge_sync(b, &status, &r, 4605); ui_bridge_sync(b, &status, &r, 4606);
    CHECK(apply_calls == 1 && apply_appid_seen == GAME && apply_index_seen == 0 && m->notice == UI_NOTICE_COVER_SAVED &&
          m->cover_pick.apply == UI_APPLY_DONE);
    /* The images client reads titles from the account client (kept titles too); a Steam game's picker has no typed name. */
    { char t[128]; CHECK(titles_fn && titles_context == &network_object && !titles_fn(titles_context, 0x12345u, t, sizeof(t)) &&
                         !strcmp(t, "Zachowany tytuł") && titles_fn(titles_context, 7, t, sizeof(t)) == 1); }
    CHECK(ui_bridge_profile_text(b, GAME, UI_PTEXT_SGDB_QUERY, "Inna", 4606) == 1 && !query_calls);
    { UiIntent close = {UI_INTENT_COVER_CLOSE, GAME, 0}; CHECK(!ui_bridge_intent(b, &close, 4607)); }
    ui_bridge_sync(b, &status, &r, 4608);
    CHECK(pick_seen == 0 && m->cover_pick.appid == 0);
    /* SteamGridDB key: saved on the worker, the model only knows "saved"; removed again. */
    CHECK(ui_bridge_profile_text(b, 0, UI_PTEXT_SGDB_KEY, "short", 4609) == 1 && m->notice == UI_NOTICE_SGDB_FAILED && !sgdb_saves);
    CHECK(ui_bridge_profile_text(b, 0, UI_PTEXT_SGDB_KEY, "0123456789abcdef0123456789abcdef", 4610) == 0);
    for (int i = 0; i < 300 && m->sgdb_key != UI_SGDB_KEY_SAVED; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 4611 + (uint64_t)i); }
    CHECK(sgdb_saves == 1 && !strcmp(sgdb_saved, "0123456789abcdef0123456789abcdef") && m->sgdb_key == UI_SGDB_KEY_SAVED);
    { UiIntent rm = {UI_INTENT_SGDB_REMOVE, 0, 0}; CHECK(!ui_bridge_intent(b, &rm, 5000)); }
    for (int i = 0; i < 300 && m->sgdb_key != UI_SGDB_KEY_NONE; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 5001 + (uint64_t)i); }
    CHECK(sgdb_removes == 1 && m->sgdb_key == UI_SGDB_KEY_NONE);
    /* Durable Cloud uploads: the pending list reaches the details screen. */
    pending_list[0] = GAME; pending_n = 1;
    ui_bridge_sync(b, &status, &r, 5400); ui_bridge_sync(b, &status, &r, 5401);
    pending_n = 0;
    ui_bridge_destroy(b);
    /* the launch asked by the app's arguments: waits for the install table and the account, origin TILE */
    ui_bridge_net_set_launch(GAME, 1);
    start_calls = 0; start_origin = -1;
    b = ui_bridge_net_create(&network_object, &images_object, &dm_object);
    m = ui_bridge_model(b);
    queue.ready = 0;
    for (int i = 0; i < 20; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 5000 + (uint64_t)i); }
    CHECK(m->launch.state == UI_LAUNCH_IDLE);
    queue.ready = 1; queue.account_ready = 1;
    memset(&cloud, 0, sizeof(cloud));
    for (int i = 0; i < 300 && m->launch.state != UI_LAUNCH_CLOUD; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 5100 + (uint64_t)i); }
    CHECK(m->launch.state == UI_LAUNCH_CLOUD && m->launch.appid == GAME);
    cloud.state = DL_CLOUD_DONE; cloud.appid = GAME;
    for (int i = 0; i < 300 && m->launch.state != UI_LAUNCH_WAITING; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 5500 + (uint64_t)i); }
    CHECK(m->launch.state == UI_LAUNCH_WAITING && start_origin == RUNTIME_ORIGIN_TILE);
    ui_bridge_destroy(b);
    /* Items 6/15: offline (7 with the saved owner, the queue has no account) the tile's game starts from the saved library
     * at once, not after the wait; an Epic game's tile without any Steam account too. */
    {
        NetworkStatus keep = status;
        status.auth_state = 7; queue.account_ready = 0; start_calls = 0; memset(&cloud, 0, sizeof(cloud));
        ui_bridge_net_set_launch(GAME, 1);
        b = ui_bridge_net_create(&network_object, &images_object, &dm_object);
        m = ui_bridge_model(b);
        for (int i = 0; i < 40 && m->launch.state == UI_LAUNCH_IDLE; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 6000 + (uint64_t)i); }
        CHECK(m->launch.state != UI_LAUNCH_IDLE && m->launch.appid == GAME);   /* 40 frames < UI_NET_AUTO_LAUNCH_WAIT_MS */
        ui_bridge_destroy(b);
        status.auth_steam_id[0] = 0;   /* 7 without an owner: not a known account, the tile waits */
        b = ui_bridge_net_create(&network_object, &images_object, &dm_object);
        m = ui_bridge_model(b);
        for (int i = 0; i < 40; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 6100 + (uint64_t)i); }
        CHECK(m->launch.state == UI_LAUNCH_IDLE);
        ui_bridge_destroy(b);
        uint32_t epic_game = GAME_ID(PROVIDER_EPIC, 9);
        memset(&status, 0, sizeof(status)); status.catalog = 1; status.licenses_state = 2; status.library_providers = 1u << PROVIDER_EPIC;
        ui_bridge_net_set_launch(epic_game, 1);
        b = ui_bridge_net_create(&network_object, &images_object, &dm_object);
        m = ui_bridge_model(b);
        for (int i = 0; i < 40 && m->launch.state == UI_LAUNCH_IDLE; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 6200 + (uint64_t)i); }
        CHECK(m->launch.state != UI_LAUNCH_IDLE && m->launch.appid == epic_game);
        ui_bridge_destroy(b);
        status = keep; queue.account_ready = 1;
    }
    ui_bridge_net_set_launch(0, 0);
    memset(&queue, 0, sizeof(queue)); memset(&cloud, 0, sizeof(cloud)); backend_on = 0;
    app_state.install_state = INSTALL_INSTALLED;
    ui_bridge_net_set_return(1, "0f1e2d3c-4b5a-4987-8a6b-5c4d3e2f1a0b", 1, 3);
    recover_rc = 0; memset(&recover_journal, 0, sizeof(recover_journal));
    recover_journal.appid = 777; recover_journal.state = RUNTIME_STATE_ENDED; recover_journal.outcome = RUNTIME_OUTCOME_CLEAN;
    recover_launcher_exit = 1;
    recover_journal.started_at = 100; recover_journal.ended_at = 160;
    b = ui_bridge_net_create(&network_object, &images_object, &dm_object);
    CHECK(b);
    m = ui_bridge_model(b);
    for (int i = 0; i < 200 && m->launch.state != UI_LAUNCH_RESULT; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 3000 + (uint64_t)i); }
    CHECK(m->launch.state == UI_LAUNCH_RESULT && m->launch.appid == 777 && m->launch.outcome == UI_OUTCOME_CLEAN &&
          m->launch.ended_at == 160 && recover_args_seen && m->launch_feature == UI_FEATURE_MISSING);
    CHECK(finish_calls == 1 && finish_appid == 777);                      /* profile updated after the session */
    CHECK(m->launch.relaunch_changes == SESSION_CHANGE_EXECUTABLE);
    CHECK(memfix_offer_calls == 1 && memfix_offer_before_finish && m->launch.memory_fix == UI_MEMFIX_ASK);   /* 1.4.5 */
    { UiIntent fix = {UI_INTENT_MEMORY_FIX, 777u, 1};
      CHECK(!ui_bridge_intent(b, &fix, 3500));
      for (int i = 0; i < 200 && m->launch.memory_fix != UI_MEMFIX_ENABLED; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 3600 + (uint64_t)i); }
      CHECK(m->launch.memory_fix == UI_MEMFIX_ENABLED && memfix_fix_calls == 1 && memfix_fix_appid == 777 && memfix_fix_accept == 1); }
    CHECK(playtime_steam_calls == 1 && playtime_steam_appid == 777 && playtime_steam_started == 100 && !playtime_epic_calls);   /* B3 */
    ui_bridge_destroy(b);
    recover_launcher_exit = 0;
    ui_bridge_net_set_return(1, "too-long-session-id-0123456789-0123456789", 0, 0);
    recover_journal.state = RUNTIME_STATE_FAILED; recover_journal.outcome = RUNTIME_OUTCOME_UNKNOWN;
    b = ui_bridge_net_create(&network_object, &images_object, &dm_object);
    m = ui_bridge_model(b);
    for (int i = 0; i < 200 && m->launch.state != UI_LAUNCH_RESULT; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 4000 + (uint64_t)i); }
    CHECK(m->launch.outcome == UI_OUTCOME_START_FAILED && !recover_args_seen);
    CHECK(playtime_steam_calls == 1);                                     /* B3: a failed start played nothing */
    ui_bridge_destroy(b);
    /* A launcher return continues once without a result or intermediate Cloud transfer.
     * Finding an old journal on a regular startup cannot start the game. */
    backend_on = 1; queue.ready = queue.account_ready = 1;
    recover_journal.appid = GAME; recover_journal.state = RUNTIME_STATE_ENDED;
    recover_journal.outcome = RUNTIME_OUTCOME_CLEAN;
    strcpy(recover_journal.session, "0f1e2d3c-4b5a-4987-8a6b-5c4d3e2f1a0b");
    for (int returning = 0; returning <= 1; ++returning) {
        int starts = start_calls;
        ui_bridge_net_set_return(returning, recover_journal.session, 1, 0);
        b = ui_bridge_net_create(&network_object, &images_object, &dm_object);
        m = ui_bridge_model(b);
        int wanted = returning ? UI_LAUNCH_WAITING : UI_LAUNCH_RESULT;
        for (int i = 0; i < 300 && m->launch.state != wanted; ++i) {
            usleep(2000); ui_bridge_sync(b, &status, &r, 4500 + (uint64_t)i);
            if (returning) CHECK(m->launch.state != UI_LAUNCH_RESULT && m->launch.state != UI_LAUNCH_CLOUD);
        }
        CHECK(m->launch.state == wanted && m->launch.appid == GAME);
        CHECK(start_calls == starts + returning && resume_seen == returning);
        ui_bridge_destroy(b);
    }
    ui_bridge_net_set_return(0, NULL, 0, 0); backend_on = 0;
    recover_rc = 1;
    /* ---- wave 4: install table, game language, start-up upkeep, owned DLC, size timeout ---- */
    memset(&queue, 0, sizeof(queue)); queue.active = -1; queue.ready = 1; language_calls = 0;
    table_ready = 0; table_count = 0; table_copies = 0; cleanup_calls = 0; runtime_caps_value = 0x2fu; runtime_status = RUNTIME_STATUS_OK;
    b = ui_bridge_net_create(&network_object, &images_object, &dm_object);
    CHECK(b);
    m = ui_bridge_model(b);
    ui_bridge_sync(b, &status, &r, 6000);
    CHECK(m->tab_counts[UI_TAB_INSTALLED] == UI_UNKNOWN && !m->runtime_caps_known);       /* table not ready yet */
    for (int i = 0; i < 300 && language_calls < 1; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 6000); }
    CHECK(!strcmp(m->language_label, "Automatycznie (angielski)") && language_calls == 1 && !strcmp(language_seen, "(auto)"));
    for (int i = 0; i < 30; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 6001 + (uint64_t)i); }
    CHECK(cleanup_calls == 0);                                                          /* upkeep waits for the table */
    memset(table, 0, sizeof(table));
    table[0].appid = GAME; table[0].target_id = STORAGE_ID_INTERNAL; table[0].state = INSTALL_INSTALLED; table[0].updated_utc = 5;
    table[1].appid = 888; table[1].target_id = STORAGE_ID_USB(0); table[1].record = 1;
    table_count = 2; table_ready = 1; ++table_revision;
    for (int i = 0; i < 300 && (!m->runtime_caps_known || m->tab_counts[UI_TAB_INSTALLED] != 2 || !cleanup_calls); ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 7100 + (uint64_t)i * 10u); }
    CHECK(m->tab_counts[UI_TAB_INSTALLED] == 2 && table_copies == 1 && cleanup_calls == 1 && cleanup_installed == 2);
    CHECK(m->runtime_caps_known && m->runtime_caps == 0x2fu && m->runtime == UI_RUNTIME_READY && !(m->runtime_caps & UI_RUNTIME_CAP_DEADZONE));
    for (int i = 0; i < 10; ++i) ui_bridge_sync(b, &status, &r, 11000 + (uint64_t)i);
    CHECK(table_copies == 1 && cleanup_calls == 1);                                     /* unchanged table not copied, upkeep once */
    tab.value = UI_TAB_INSTALLED; CHECK(!ui_bridge_intent(b, &tab, 11010));
    ui_bridge_sync(b, &status, &top, 11011);
    CHECK(m->total == 2 && m->window_count == 2);
    { int seen_broken = 0, seen_game = 0;
      for (uint32_t i = 0; i < m->window_count; ++i) { seen_broken |= m->window[i].appid == 888 && m->window[i].install == UI_INSTALL_BROKEN;
                                                       seen_game |= m->window[i].appid == GAME && m->window[i].install == UI_INSTALL_INSTALLED; }
      CHECK(seen_broken && seen_game); }
    tab.value = UI_TAB_ALL; (void)ui_bridge_intent(b, &tab, 11012);
    /* the game language preference reaches the download manager and the launch pipeline */
    { UiIntent lang = {UI_INTENT_PREF_LANGUAGE, 0, steamworks_language_index("german")};
      CHECK(!ui_bridge_intent(b, &lang, 11020) && !strcmp(language_seen, "german") && language_calls == 2 &&
            m->prefs.language == lang.value && !strcmp(m->language_label, "niemiecki"));
      lang.value = UI_LANGUAGE_CHOICES; CHECK(ui_bridge_intent(b, &lang, 11021) == -1 && errno == EINVAL); }
    for (int i = 0; i < 50 && m->notice != UI_NOTICE_SETTINGS_SAVED; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 11030 + (uint64_t)i); }
    CHECK(m->notice == UI_NOTICE_SETTINGS_SAVED);
    { int error = 0; CHECK(ui_bridge_net_test_launch(0, GAME, &error) == 0); }
    CHECK(!strcmp(launch_language_seen, "(auto)") && owned_dlc_seen == 2);   /* test glue: fresh NetOps, automatic language */
    /* an install size that never arrives: "Rozmiar nieznany" after UI_SIZE_TIMEOUT_MS */
    memset(&app_state, 0, sizeof(app_state)); app_state.queued = -1;
    { UiViewRequest sd = {0, 64, 20000u + 100000u + 207u, 0, 0, 0};
      ui_bridge_sync(b, &status, &sd, 20000);
      CHECK(m->detail.size_pending && !m->detail.size_unknown);
      ui_bridge_sync(b, &status, &sd, 20000 + UI_SIZE_TIMEOUT_MS - 1);
      CHECK(m->detail.size_pending && !m->detail.size_unknown);
      ui_bridge_sync(b, &status, &sd, 20000 + UI_SIZE_TIMEOUT_MS);
      CHECK(!m->detail.size_pending && m->detail.size_unknown);
      app_state.size_known = 1; app_state.install_size = 1000;
      ui_bridge_sync(b, &status, &sd, 20000 + UI_SIZE_TIMEOUT_MS + 1);
      CHECK(!m->detail.size_unknown && m->detail.required_bytes == 1000); }
    ui_bridge_destroy(b);
    table_ready = 0;
    UiPrefs prefs;
    CHECK(ui_bridge_net_prefs_load(&prefs) == 1 && prefs.state == UI_PREFS_LOADED && prefs.renderer == UI_RENDERER_AUTO);
    CHECK(ui_bridge_net_prefs_load(NULL) == -1 && errno == EINVAL);
    {   /* runtime .37 follow-up: a valid ui-perf.bin counts without ui-prefs.bin (early tile launch) and with an invalid
         * or newer one; a corrupt ui-perf.bin leaves the defaults on top of a valid ui-prefs.bin */
        UiPrefs perf = {0}, base = {0};
        perf.fps_limit = UI_FPS_LIMIT_30; perf.hud_corner = UI_HUD_TOP_RIGHT; perf.hud_small = 1;
        CHECK(!ui_prefs_perf_encode(&perf, stub_perf)); stub_perf_size = UI_PREFS_FILE_SIZE;
        CHECK(ui_bridge_net_prefs_load(&prefs) == 1 && prefs.state == UI_PREFS_LOADED && prefs.renderer == UI_RENDERER_AUTO &&
              prefs.fps_limit == UI_FPS_LIMIT_30 && prefs.hud_corner == UI_HUD_TOP_RIGHT && prefs.hud_small == 1);
        memset(stub_prefs, 0x5a, sizeof(stub_prefs)); stub_prefs_size = UI_PREFS_FILE_SIZE;   /* invalid ui-prefs.bin */
        CHECK(ui_bridge_net_prefs_load(&prefs) == 1 && prefs.renderer == UI_RENDERER_AUTO && !prefs.language &&
              prefs.fps_limit == UI_FPS_LIMIT_30 && prefs.hud_corner == UI_HUD_TOP_RIGHT && prefs.hud_small == 1);
        base.state = UI_PREFS_LOADED; base.renderer = UI_RENDERER_CPU;
        CHECK(!ui_prefs_encode(&base, stub_prefs));
        CHECK(ui_bridge_net_prefs_load(&prefs) == 0 && prefs.renderer == UI_RENDERER_CPU && prefs.fps_limit == UI_FPS_LIMIT_30 &&
              prefs.hud_corner == UI_HUD_TOP_RIGHT && prefs.hud_small == 1);
        stub_perf[20] ^= 1;   /* CRC broken: defaults */
        CHECK(ui_bridge_net_prefs_load(&prefs) == 0 && prefs.renderer == UI_RENDERER_CPU && !prefs.fps_limit && !prefs.hud_corner &&
              !prefs.hud_small);
        stub_prefs_size = stub_perf_size = 0;
    }
    MemoryStats ms;
    memory_stats(&ms);
    CHECK(ms.current == 0);
    /* without a download manager: features missing, actions ENOSYS */
    b = ui_bridge_net_create(&network_object, NULL, NULL);
    CHECK(b);
    ui_bridge_sync(b, &status, &r, 2000);
    m = ui_bridge_model(b);
    CHECK(m->downloads_feature == UI_FEATURE_MISSING && m->install_feature == UI_FEATURE_MISSING && m->download_count == 0);
    in.kind = UI_INTENT_PAUSE;
    CHECK(ui_bridge_intent(b, &in, 2001) == 1 && m->notice == UI_NOTICE_UNAVAILABLE);
    /* Konto Epic Games unavailable without an account; the intent is refused with a notice */
    CHECK(m->epic.feature == UI_FEATURE_MISSING);
    UiIntent ep = {UI_INTENT_EPIC, 0, UI_EPIC_CMD_LOGIN};
    CHECK(ui_bridge_intent(b, &ep, 2002) == 1 && m->notice == UI_NOTICE_UNAVAILABLE && !epic_last_command);
    ui_bridge_destroy(b);
    /* With the account: its status (QR modules made once per payload), commands, the typed code passed on at once */
    ui_bridge_net_set_epic((EpicAccount *)&epic_object);
    ui_bridge_net_set_gog((GogAccount *)&gog_object);
    b = ui_bridge_net_create(&network_object, NULL, NULL);
    CHECK(b);
    fake_epic_status.state = 1; fake_epic_status.expires_at = 1793000600u;
    snprintf(fake_epic_status.qr, sizeof(fake_epic_status.qr), "https://www.epicgames.com/activate?userCode=ABCD1234");
    snprintf(fake_epic_status.user_code, sizeof(fake_epic_status.user_code), "ABCD1234");
    ui_bridge_sync(b, &status, &r, 3000);
    m = ui_bridge_model(b);
    CHECK(m->epic.feature == UI_FEATURE_READY && m->epic.state == 1 && m->epic.qr.size == 21 && m->epic.qr.modules[0] == 52 &&
          m->epic.code_qr.size == 21 && !strcmp(m->epic.user_code, "ABCD1234") && m->epic.expires_at == 1793000600u);
    int qr_calls = epic_qr_calls;
    ui_bridge_sync(b, &status, &r, 3001);
    CHECK(epic_qr_calls == qr_calls);   /* same payload, code page once: no new QR */
    memset(&fake_epic_status, 0, sizeof(fake_epic_status));
    fake_epic_status.state = 3; fake_epic_status.games = 2; fake_epic_status.unsupported = 1; fake_epic_status.sync = 2;
    snprintf(fake_epic_status.display_name, sizeof(fake_epic_status.display_name), "Gracz Epic");
    ui_bridge_sync(b, &status, &r, 3002);
    CHECK(m->epic.state == 3 && m->epic.qr.size == 0 && !m->epic.user_code[0] && m->epic.games == 2 && m->epic.unsupported == 1 &&
          !strcmp(m->epic.display_name, "Gracz Epic") && m->epic.code_qr.size == 21);
    CHECK(!m->epic.session_ready && !m->gog.session_ready);
    epic_ready = 1; ui_bridge_sync(b, &status, &r, 3002);
    CHECK(m->epic.session_ready && !m->gog.session_ready);
    epic_ready = 0; gog_ready = 1; ui_bridge_sync(b, &status, &r, 3002);
    CHECK(!m->epic.session_ready && m->gog.session_ready);
    ui_bridge_net_set_gog(NULL);
    ep.value = UI_EPIC_CMD_SYNC;
    CHECK(ui_bridge_intent(b, &ep, 3003) == 0 && epic_last_command == EPIC_CMD_SYNC && !epic_last_text[0]);
    ep.value = UI_EPIC_CMD_CODE;
    CHECK(ui_bridge_intent(b, &ep, 3004) == -1 && errno == EINVAL);   /* the code goes only through the text field */
    ep.value = 9;
    CHECK(ui_bridge_intent(b, &ep, 3004) == -1 && errno == EINVAL);
    CHECK(ui_bridge_profile_text(b, 0, UI_PTEXT_EPIC_CODE, "0123456789abcdef0123456789abcdef", 3005) == 0 &&
          epic_last_command == EPIC_CMD_CODE && !strcmp(epic_last_text, "0123456789abcdef0123456789abcdef"));
    ui_bridge_destroy(b);
    /* 2026-10-28: prefetch list, "Pobierz wszystkie okładki", "Wyczyść cache" (images + Epic), kept titles, tile state and
     * removal, "Utwórz kafelek" clearing the opt-out, "Język gry" through game_launch_languages */
    table_ready = 1; ++table_revision; keep_calls = 0; keep_count = 0;   /* GAME and 888 installed */
    b = ui_bridge_net_create(&network_object, &images_object, &dm_object);
    CHECK(b);
    m = ui_bridge_model(b);
    ui_bridge_sync(b, &status, &r, 4000);
    CHECK(m->covers_feature == UI_FEATURE_READY && m->cache_feature == UI_FEATURE_READY);
    { uint32_t want[3] = {20000u + 100000u + 1u, 20000u + 100000u + 2u, 0x12345u};
      ui_bridge_covers(b, &status, want, 3, 4001);
      CHECK(prefetch_calls == 1 && prefetch_count == 3 && prefetch_first == want[0]);
      ui_bridge_covers(b, &status, want, 3, 4002);
      CHECK(prefetch_calls == 1); }   /* the same list is not handed over again */
    UiIntent all = {UI_INTENT_COVERS_ALL, 0, 1};
    CHECK(!ui_bridge_intent(b, &all, 4003));
    ui_bridge_sync(b, &status, &r, 4004);
    CHECK(fetch_all_calls == 1 && m->cover_bulk.state == UI_BULK_RUNNING && m->notice == UI_NOTICE_COVERS_STARTED);
    bulk_value.total = 10; bulk_value.done = 4; bulk_value.failed = 1;
    ui_bridge_sync(b, &status, &r, 4005);
    CHECK(m->cover_bulk.total == 10 && m->cover_bulk.done == 4 && m->cover_bulk.failed == 1);
    all.value = 0; CHECK(!ui_bridge_intent(b, &all, 4006) && fetch_cancel_calls == 1);
    ui_bridge_sync(b, &status, &r, 4007);
    CHECK(m->cover_bulk.state == UI_BULK_CANCELLED && m->notice == UI_NOTICE_COVERS_CANCELLED);
    fetch_all_errno = ENOENT; all.value = 1; CHECK(!ui_bridge_intent(b, &all, 4008));
    ui_bridge_sync(b, &status, &r, 4009);
    CHECK(m->notice == UI_NOTICE_COVERS_EMPTY); fetch_all_errno = 0;
    UiIntent clear = {UI_INTENT_CACHE_CLEAR, 0, 0};
    CHECK(!ui_bridge_intent(b, &clear, 4010) && clear_calls == 1 && m->cache_clear == UI_CLEAR_RUNNING);
    clear_state_value = NET_CLEAR_DONE;   /* no Epic account in this bridge: the images part decides */
    ui_bridge_sync(b, &status, &r, 4011);
    CHECK(m->cache_clear == UI_CLEAR_DONE && m->notice == UI_NOTICE_CACHE_CLEARED);
    /* kept titles: handed over after the install table, the kept name shown for a game outside the library */
    for (int i = 0; i < 100 && !keep_calls; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 4011); }
    CHECK(keep_calls >= 1 && keep_count == 2 && (kept_ids[0] == GAME || kept_ids[1] == GAME));
    { UiViewRequest kept = {0, 64, 0x12345u, 0, 0, 0};
      ui_bridge_sync(b, &status, &kept, 4012);
      CHECK(m->detail.valid && m->detail.kept_title && !strcmp(m->detail.game.name, "Zachowany tytuł")); }
    /* tile state of an installed game, "Usuń kafelek", "Utwórz kafelek" after a removal */
    memset(&app_state, 0, sizeof(app_state)); app_state.queued = -1; app_state.install_state = INSTALL_INSTALLED;
    { UiViewRequest tile = {0, 64, GAME, 0, 0, 0};
      ui_bridge_sync(b, &status, &tile, 4020);
      for (int i = 0; i < 100 && m->detail.tile != UI_TILE_READY; ++i) { usleep(2000); ui_bridge_sync(b, &status, &tile, 4021 + (uint64_t)i); }
      CHECK(m->detail.game.appid == GAME && m->detail.tile == UI_TILE_READY);
      UiIntent rm = {UI_INTENT_TILE_REMOVE, GAME, 0};
      tile_status_value = PSFWD_TILE_NONE; tile_removed_flag = 1;
      CHECK(!ui_bridge_intent(b, &rm, 4200));
      for (int i = 0; i < 100 && m->notice != UI_NOTICE_TILE_REMOVED; ++i) { usleep(2000); ui_bridge_sync(b, &status, &tile, 4201 + (uint64_t)i); }
      CHECK(tile_remove_calls == 1 && m->notice == UI_NOTICE_TILE_REMOVED);
      for (int i = 0; i < 100 && m->detail.tile != UI_TILE_REMOVED; ++i) { usleep(2000); ui_bridge_sync(b, &status, &tile, 4400 + (uint64_t)i); }
      CHECK(m->detail.tile == UI_TILE_REMOVED);
      tile_remove_rc = 1; CHECK(!ui_bridge_intent(b, &rm, 4600));
      for (int i = 0; i < 100 && m->notice != UI_NOTICE_TILE_GONE; ++i) { usleep(2000); ui_bridge_sync(b, &status, &tile, 4601 + (uint64_t)i); }
      CHECK(m->notice == UI_NOTICE_TILE_GONE);
      optout_value = 1; tile_result = 0; int calls = tile_calls;
      UiIntent mk = {UI_INTENT_TILE, GAME, 0};
      CHECK(!ui_bridge_intent(b, &mk, 4800));
      for (int i = 0; i < 100 && tile_calls == calls; ++i) { usleep(2000); ui_bridge_sync(b, &status, &tile, 4801 + (uint64_t)i); }
      CHECK(tile_calls == calls + 1 && optout_cleared); }
    /* "Język gry": the game's languages from game_launch_languages, a saved change reaches the download manager */
    languages_mask = steamworks_language_bit("english") | steamworks_language_bit("french");
    { UiIntent pr = {UI_INTENT_PROFILE, GAME, 0};
      CHECK(!ui_bridge_intent(b, &pr, 5000));
      UiViewRequest none = {0, 64, 0, 0, 0, 0};
      for (int i = 0; i < 200 && !(m->profile.state == UI_PROFILE_READY && m->profile.language_state == UI_GAME_LANG_READY); ++i)
          { usleep(2000); ui_bridge_sync(b, &status, &none, 5001 + (uint64_t)i); }
      CHECK(m->profile.state == UI_PROFILE_READY && m->profile.language_state == UI_GAME_LANG_READY && m->profile.language_count == 2);
      unsigned fr = steamworks_language_index("french");
      UiIntent set = {UI_INTENT_PROFILE_SET, GAME, UI_PROFILE_VALUE(UI_PFIELD_LANGUAGE, fr)};
      CHECK(!ui_bridge_intent(b, &set, 5300));
      ui_bridge_sync(b, &status, &none, 5301);
      CHECK(m->profile.language == fr && m->profile.language_effective == fr);
      UiIntent close = {UI_INTENT_PROFILE_CLOSE, GAME, 0};
      CHECK(!ui_bridge_intent(b, &close, 5302));
      for (int i = 0; i < 200 && !lang_changed_calls; ++i) { usleep(2000); ui_bridge_sync(b, &status, &none, 5303 + (uint64_t)i); }
      CHECK(lang_changed_calls == 1 && lang_changed_appid == GAME); }
    ui_bridge_destroy(b);
    table_ready = 0;
    {   /* "Wyczyść dane odinstalowanych gier…" (docs/GAME_DATA_CLEANUP.md): the thread keeps installed, queued and local registry
         * games, the dialog gets "2 gry, co najmniej 7000 B", the removal checks again and purges only what is still a candidate. */
        InstallScanEntry table_saved[4]; memcpy(table_saved, table, sizeof(table)); unsigned table_count_saved = table_count;
        table_ready = 1; table_count = 1; memset(table, 0, sizeof(table)); table[0].appid = 220; ++table_revision;
        DownloadStatus saved = queue; memset(&queue, 0, sizeof(queue)); queue.count = 2; queue.active = -1;
        queue.entries[0].appid = 440; queue.entries[0].state = DL_STATE_QUEUED; queue.entries[1].appid = 550; queue.entries[1].state = DL_STATE_DONE;
        b = ui_bridge_net_create(&network_object, &images_object, &dm_object);
        CHECK(b);
        m = ui_bridge_model(b);
        UiViewRequest none = {0, 0, 0, 0, 0, 0};
        ui_bridge_sync(b, &status, &none, 8000);
        CHECK(m->data_feature == UI_FEATURE_READY && m->data_clean.state == UI_DATA_IDLE);
        for (unsigned i = 0; i < 250 && ui_bridge_sync_due(b, &status, &none, 8001, UI_SYNC_IDLE); ++i) {
            usleep(1000); ui_bridge_sync(b, &status, &none, 8000);
        }
        CHECK(!ui_bridge_sync_due(b, &status, &none, 8001, UI_SYNC_IDLE));
        queue.busy = 1;   /* update/CDN/storage activity, with no projected menu or active queue row */
        ui_bridge_sync(b, &status, &none, 8001);
        CHECK(ui_bridge_sync_due(b, &status, &none, 8002, UI_SYNC_IDLE));
        queue.busy = 0;
        ui_bridge_sync(b, &status, &none, 8002);
        CHECK(!ui_bridge_sync_due(b, &status, &none, 8003, UI_SYNC_IDLE));
        UiIntent scan = {UI_INTENT_DATA_SCAN, 0, 0}, clean = {UI_INTENT_DATA_CLEAN, 0, 0};
        CHECK(!ui_bridge_intent(b, &scan, 8003));
        for (int i = 0; i < 500 && m->data_clean.state != UI_DATA_READY; ++i) { usleep(2000); ui_bridge_sync(b, &status, &none, 8004 + (uint64_t)i); }
        CHECK(m->data_clean.state == UI_DATA_READY && m->data_clean.games == 2 && m->data_clean.bytes == 7000 && m->data_clean.at_least && scan_measure == 1);
        int k220 = 0, k440 = 0, k550 = 0, klocal = 0;
        for (unsigned i = 0; i < scan_keep_count; ++i) { k220 |= scan_keep[i] == 220; k440 |= scan_keep[i] == 440; k550 |= scan_keep[i] == 550; klocal |= scan_keep[i] == GAME_ID(PROVIDER_LOCAL, 7); }
        CHECK(k220 && k440 && !k550 && klocal && !scan_keep_local);
        CHECK(!ui_bridge_intent(b, &clean, 9000) && m->data_clean.state == UI_DATA_CLEANING);
        for (int i = 0; i < 500 && m->data_clean.state != UI_DATA_DONE; ++i) { usleep(2000); ui_bridge_sync(b, &status, &none, 9001 + (uint64_t)i); }
        CHECK(m->data_clean.state == UI_DATA_DONE && purge_count == 1 && purged[0] == 330 && scan_measure == 0 && m->data_clean.freed == 1000 &&
              m->data_clean.done == 2 && !m->data_clean.failed && m->notice == UI_NOTICE_DATA_CLEANED);
        CHECK(ui_bridge_intent(b, &clean, 9600) == 1);   /* nothing scanned any more */
        /* The install list not ready yet: the scan fails with its reason, nothing is removed. */
        table_ready = 0;
        CHECK(!ui_bridge_intent(b, &scan, 9700));
        for (int i = 0; i < 500 && m->data_clean.state != UI_DATA_FAILED; ++i) { usleep(2000); ui_bridge_sync(b, &status, &none, 9701 + (uint64_t)i); }
        CHECK(m->data_clean.state == UI_DATA_FAILED && m->data_clean.error == 1 && purge_count == 1);
        ui_bridge_destroy(b);
        queue = saved; table_ready = 0; memcpy(table, table_saved, sizeof(table)); table_count = table_count_saved; ++table_revision;
    }
    {   /* B3: back from an Epic game the account worker reports the sessions (also with Epic Cloud off); Steam is not asked. */
        recover_rc = 0; memset(&recover_journal, 0, sizeof(recover_journal));
        recover_journal.appid = GAME_ID(PROVIDER_EPIC, 9); recover_journal.state = RUNTIME_STATE_ENDED; recover_journal.outcome = RUNTIME_OUTCOME_CLEAN;
        recover_journal.started_at = 500; recover_journal.ended_at = 900; playtime_steam_calls = playtime_epic_calls = 0;
        b = ui_bridge_net_create(&network_object, &images_object, &dm_object);
        CHECK(b);
        m = ui_bridge_model(b);
        for (int i = 0; i < 200 && m->launch.state != UI_LAUNCH_RESULT; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 7000 + (uint64_t)i); }
        CHECK(m->launch.state == UI_LAUNCH_RESULT && playtime_epic_calls == 1 && !playtime_steam_calls);
        ui_bridge_destroy(b); recover_rc = 1;
    }
    {   /* Review (local games): no install table before the download manager's start-up scan, even with the local scan
         * done - titles_keep must never get the local ids alone (kept titles of a signed-out provider would be dropped). */
        ui_bridge_net_set_local((LocalLibrary *)&local_object);
        table_ready = 0; table_count = 2; ++table_revision; local_ready = 1; local_games = 3; keep_calls = 0; keep_count = 0;
        b = ui_bridge_net_create(&network_object, &images_object, &dm_object);
        CHECK(b);
        m = ui_bridge_model(b);
        for (int i = 0; i < 40; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 8000 + (uint64_t)i); }
        CHECK(keep_calls == 0 && m->local.feature == UI_FEATURE_READY && m->local.overflow == 0);
        table_ready = 1; ++table_revision;
        for (int i = 0; i < 200 && !keep_calls; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 8100 + (uint64_t)i); }
        CHECK(keep_calls >= 1 && keep_count == 5);   /* both installs of the download manager + the 3 local games */
        /* Local games beyond UI_INSTALLED_MAX (shared with the other installs): counted, not silently dropped. */
        local_games = UI_INSTALLED_MAX + 10; ++local_revision;
        for (int i = 0; i < 200 && m->local.overflow != 12; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 8400 + (uint64_t)i); }
        CHECK(m->local.overflow == 12);
        local_games = 3; ++local_revision;
        for (int i = 0; i < 200 && m->local.overflow; ++i) { usleep(2000); ui_bridge_sync(b, &status, &r, 8700 + (uint64_t)i); }
        CHECK(m->local.overflow == 0);
        ui_bridge_destroy(b);
        /* Home tile of a local game: not before the "Lokalne" worker's first scan attached it (another provider's catalog
         * committed first answers 0 for the id), then at once; without the worker it waits for the timeout. */
        NetworkStatus ln = status; ln.auth_state = 0; ln.auth_steam_id[0] = 0; ln.catalog = 1; ln.licenses_state = 2; ln.library_providers = 1u << PROVIDER_EPIC;
        uint32_t lid = GAME_ID(PROVIDER_LOCAL, 2);
        local_ready = 0; owns_value = 0;
        CHECK(ui_bridge_net_test_auto((LocalLibrary *)&local_object, lid, &ln, 100) == 0);
        local_ready = 1;
        CHECK(ui_bridge_net_test_auto((LocalLibrary *)&local_object, lid, &ln, 100) == 0);   /* scanned, not attached yet */
        owns_value = 1;
        CHECK(ui_bridge_net_test_auto((LocalLibrary *)&local_object, lid, &ln, 100) == lid);
        CHECK(ui_bridge_net_test_auto(NULL, lid, &ln, 100) == 0);
        CHECK(ui_bridge_net_test_auto((LocalLibrary *)&local_object, GAME_ID(PROVIDER_EPIC, 4), &ln, 100) == GAME_ID(PROVIDER_EPIC, 4));
        local_ready = 0; table_ready = 0; ui_bridge_net_set_local(NULL);
    }
    {   /* A simulated slow media stop interleaves UI polls and intents with the worker's launch. */
        ui_bridge_net_set_local((LocalLibrary *)&local_object);
        lan_fake_owner = pthread_self(); lan_fake_on = backend_on = 1; prepare_error = 0;
        NetworkStatus ln = status; ln.auth_state = 3; queue.account_ready = 1;
        UiIntent on = {UI_INTENT_LAN_WEB, 0, 1}, off = {UI_INTENT_LAN_WEB, 0, 0}, play = {UI_INTENT_PLAY, GAME, 0};
        for (int timeout = 0; timeout < 2; ++timeout) {
            lan_fake_ftp_busy = timeout;
            uint64_t now = 10000; int starts = start_calls, stops = lan_fake_stops;
            memset(&cloud, 0, sizeof(cloud)); b = ui_bridge_net_create(&network_object, &images_object, &dm_object);
            CHECK(b); m = ui_bridge_model(b); ui_bridge_sync(b, &ln, &r, now++);
            CHECK(!ui_bridge_intent(b, &on, now++)); ui_bridge_sync(b, &ln, &r, now++);
            CHECK(m->lan_web.state == UI_LAN_WEB_ON && m->lan_web.uploading && m->lan_web.code[0] &&
                  !strcmp(m->lan_web.url,"http://198.51.100.20:9040/") &&
                  m->lan_web.ftp_unavailable == timeout &&
                  !strcmp(m->lan_web.ftp_url,timeout?"":"ftp://198.51.100.20:9050"));
            CHECK(!ui_bridge_intent(b, &play, now++));
            CHECK(ui_bridge_intent(b, &on, now++) == 1 && m->notice == UI_NOTICE_BUSY);
            for (int i = 0; i < 300 && m->lan_web.state != UI_LAN_WEB_STOPPING; ++i) {
                if (m->launch.state == UI_LAUNCH_CLOUD) { cloud.state = DL_CLOUD_DONE; cloud.appid = GAME; }
                usleep(2000); ui_bridge_sync(b, &ln, &r, now++);
            }
            CHECK(m->launch.state == UI_LAUNCH_STARTING && m->lan_web.state == UI_LAN_WEB_STOPPING && !m->lan_web.code[0]);
            CHECK(lan_fake_requested && start_calls == starts && lan_fake_stops == stops);
            CHECK(ui_bridge_intent(b, &on, now++) == 1 && !ui_bridge_intent(b, &off, now++));
            for (int i = 0; i < 8; ++i) { usleep(1000); ui_bridge_sync(b, &ln, &r, now++); }
            CHECK(m->launch.state == UI_LAUNCH_STARTING && start_calls == starts && lan_fake_stops == stops);
            if (timeout) {
                now += UI_LAN_WEB_STOP_WAIT_MS; ui_bridge_sync(b, &ln, &r, now++);
                CHECK(m->launch.state == UI_LAUNCH_FAILED && m->launch.error == UI_LAUNCH_E_BUSY && start_calls == starts);
            }
            lan_fake_ack = 1;
            for (int i = 0; i < 300; ++i) {
                usleep(1000); ui_bridge_sync(b, &ln, &r, now++);
                if (m->lan_web.state == UI_LAN_WEB_OFF && (timeout || m->launch.state == UI_LAUNCH_WAITING)) break;
            }
            CHECK(m->lan_web.state == UI_LAN_WEB_OFF && lan_fake_stops == stops + 1);
            CHECK(m->launch.state == (timeout ? UI_LAUNCH_FAILED : UI_LAUNCH_WAITING) && start_calls == starts + !timeout);
            ui_bridge_destroy(b);
        }
        CHECK(lan_fake_starts == 2 && lan_fake_ftp_starts == 2 && lan_fake_stops == 2); lan_fake_on = 0; ui_bridge_net_set_local(NULL);
    }
    ui_bridge_net_set_epic(NULL);
    const UiSystemService valve={.status=valve_status,.command=valve_cmd};
    ui_bridge_net_set_system(&valve);
    for(int which=0;which<3;which++){
        ui_bridge_net_set_launch(which==1?GAME:0,which==1);
        ui_bridge_net_set_return(which==2,"return",0,0);
        b=ui_bridge_net_create(&network_object,NULL,NULL);CHECK(b);
        UiIntent request={UI_INTENT_SYSTEM,0,UI_SYS_CMD_VALVE_AUTO};
        CHECK(!ui_bridge_intent(b,&request,2000));
        CHECK(valve_sent==(which?UI_SYS_CMD_VALVE_LOCAL:UI_SYS_CMD_VALVE_AUTO));
        ui_bridge_destroy(b);
    }
    ui_bridge_net_set_system(NULL);ui_bridge_net_set_return(0,NULL,0,0);
    CHECK(!ui_bridge_net_create(NULL, NULL, NULL) && errno == EINVAL);
    memory_stats(&ms);
    CHECK(ms.current == 0);
    drop_app0();
    printf("{\"bridge_net\":true,\"window_calls\":%u}\n", window_calls);
    return 0;
}
