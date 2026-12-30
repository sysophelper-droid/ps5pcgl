/* SPDX-License-Identifier: GPL-3.0-or-later
 * UI bridge harness (tests/test_ui_bridge.py): ui_bridge.c against fake
 * services (catalog of up to 20 000 apps, cover worker, download queue,
 * storage, install scan, profiles, favourites file kept in memory).
 *   ui_bridge_harness <scenario>   exit 0 = pass, JSON line on stdout */
#include "ui_bridge.h"
#include "i18n.h"
#include "library_sort.h"
#include "memory_budget.h"
#include "steamworks_layer.h"
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define CHECK(cond, code) do { if (!(cond)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #cond); return code; } } while (0)

void diag_emit(int event, int result, int error) { (void)event; (void)result; (void)error; }

/* ---------- fake services ---------- */
static uint32_t catalog_count = 100, window_calls, filter_calls;
static int filter_value = 0, catalog_ok = 1;
static int fake_filter(void *c, int filter) { (void)c; ++filter_calls; filter_value = filter; return catalog_ok ? 0 : -1; }
static unsigned providers_value;
static int fake_providers(void *c, unsigned providers) { (void)c; providers_value = providers; return catalog_ok ? 0 : -1; }
static uint32_t bumped_appid, bumped_minutes, family_id;
static void app(uint32_t i, ContractApp *a)
{
    memset(a, 0, sizeof(*a));
    a->appid = 10000u + i;
    if (a->appid == family_id) a->entitlement = CONTRACT_FAMILY;
    a->app_type = i % 10 == 9 ? 1 : 0;
    a->has_playtime = 1; a->playtime_minutes = i;
    if (a->appid == bumped_appid) a->playtime_minutes = bumped_minutes;   /* B3: playtime after a session */
    /* names sorted by letter blocks: 26 letters spread over the catalog */
    snprintf(a->name, sizeof(a->name), "%c%05u", 'A' + (int)(i * 26u / catalog_count), i);
}
static int fake_window(void *c, uint32_t first, uint32_t count, ContractApp *out, uint32_t *total)
{
    (void)c; ++window_calls;
    if (!catalog_ok) return -1;
    *total = catalog_count;
    uint32_t n = 0;
    for (uint32_t i = first; i < catalog_count && n < count; ++i) app(i, &out[n++]);
    return (int)n;
}
static int fake_find(void *c, uint32_t appid) { (void)c; return appid >= 10000u && appid < 10000u + catalog_count ? (int)(appid - 10000u) : -1; }
static int fake_lookup(void *c, uint32_t appid, ContractApp *out)
{
    (void)c;
    if (appid < 10000u || appid >= 10000u + catalog_count) return 1;
    app(appid - 10000u, out);
    return 0;
}
static uint32_t cover_wanted, cover_ready_after = 1, cover_calls;
static int cover_unavailable;
static void fake_cover_request(void *c, const NetworkStatus *n, uint32_t appid) { (void)c; (void)n; if (appid != cover_wanted) cover_calls = 0; cover_wanted = appid; }
static void fake_cover_view(void *c, CoverView *v)
{
    (void)c;
    ++cover_calls;
    if (!cover_wanted) { v->appid = 0; v->state = COVER_NONE; return; }
    v->appid = cover_wanted;
    v->state = cover_unavailable ? COVER_UNAVAILABLE : cover_calls >= cover_ready_after ? COVER_READY : COVER_LOADING;
    if (v->state == COVER_READY) for (int i = 0; i < 8; ++i) v->pixels[i] = cover_wanted;
    ++v->revision;
}
static UiDownload queue[UI_DOWNLOAD_MAX];
static uint32_t queue_count;
static int downloads_ready = 1;
static void fake_downloads(void *c, UiModel *m)
{
    (void)c;
    m->downloads_feature = downloads_ready ? UI_FEATURE_READY : UI_FEATURE_MISSING;
    m->download_count = queue_count;
    memcpy(m->downloads, queue, sizeof(queue));
}
static int launch_ready, cloud_ready, tile_ready, fake_caps_known;
static uint32_t fake_caps;
static void fake_features(void *c, UiModel *m)
{
    (void)c; m->install_feature = m->manage_feature = UI_FEATURE_READY;
    m->runtime_pad_switch = !!(fake_caps & UI_RUNTIME_CAP_OVERLAY);
    m->runtime_caps_known = (uint8_t)fake_caps_known; m->runtime_caps = fake_caps_known ? fake_caps : 0;
    m->tile_feature = tile_ready ? UI_FEATURE_READY : UI_FEATURE_MISSING;
    m->launch_feature = launch_ready ? UI_FEATURE_READY : UI_FEATURE_MISSING;
    m->cloud_feature = cloud_ready ? UI_FEATURE_READY : UI_FEATURE_MISSING;
}
static int action_rc, action_errno, action_calls;
static UiIntent last_intent;
static char last_name[UI_NAME_BYTES];
static int fake_action(void *c, const UiIntent *in, const char *name)
{
    (void)c; ++action_calls; last_intent = *in;
    snprintf(last_name, sizeof(last_name), "%s", name ? name : "");
    if (action_rc) { errno = action_errno; return -1; }
    return 0;
}
static uint64_t detail_size;
static uint8_t detail_desc, detail_full;
static void fake_detail(void *c, uint32_t appid, UiGameDetail *d)
{
    (void)c; (void)appid; d->required_bytes = detail_size; d->size_pending = !detail_size;
    d->desc_state = detail_desc; d->full_state = detail_full;
}
static uint32_t fake_preferred(void *c) { (void)c; return STORAGE_ID_USB(0); }
/* favourites "file" */
static unsigned char file_data[UI_FAVORITES_FILE_MAX];
static size_t file_size;
static int file_present, read_errno, write_fail, writes;
static char file_name[64];
/* ui-prefs.bin is a second "file" read and written through the same ops */
static unsigned char prefs_data[64];
static size_t prefs_size;
static int prefs_present, prefs_read_errno, prefs_write_fail, prefs_writes;
/* ui-perf.bin (runtime .37): a third one */
static unsigned char perf_data[64];
static size_t perf_size;
static int perf_present, perf_writes, perf_reads, perf_read_errno;
/* ui-hz.bin (1.4.4): a fourth one */
static unsigned char hz_data[64];
static size_t hz_size;
static int hz_present, hz_writes, hz_write_fail;
/* ui-ext.bin (1.4.5, docs/LIGHT_BAR.md): a fifth one */
static unsigned char ext_data[64];
static size_t ext_size;
static int ext_present, ext_writes;
static int fake_read(void *c, const char *name, unsigned char *buffer, size_t capacity, size_t *size)
{
    (void)c;
    if (!strcmp(name, UI_PREFS_EXT_FILE)) {
        if (!ext_present) return 1;
        if (ext_size > capacity) { errno = EFBIG; return -1; }
        memcpy(buffer, ext_data, ext_size); *size = ext_size;
        return 0;
    }
    if (!strcmp(name, UI_PREFS_HZ_FILE)) {
        if (!hz_present) return 1;
        if (hz_size > capacity) { errno = EFBIG; return -1; }
        memcpy(buffer, hz_data, hz_size); *size = hz_size;
        return 0;
    }
    if (!strcmp(name, UI_PREFS_PERF_FILE)) {
        ++perf_reads;
        if (perf_read_errno) { errno = perf_read_errno; return -1; }
        if (!perf_present) return 1;
        if (perf_size > capacity) { errno = EFBIG; return -1; }
        memcpy(buffer, perf_data, perf_size); *size = perf_size;
        return 0;
    }
    if (!strcmp(name, UI_PREFS_FILE)) {
        if (prefs_read_errno) { errno = prefs_read_errno; return -1; }
        if (!prefs_present) return 1;
        if (prefs_size > capacity) { errno = EFBIG; return -1; }
        memcpy(buffer, prefs_data, prefs_size); *size = prefs_size;
        return 0;
    }
    snprintf(file_name, sizeof(file_name), "%s", name);
    if (read_errno) { errno = read_errno; return -1; }
    if (!file_present) return 1;
    if (file_size > capacity) { errno = EFBIG; return -1; }
    memcpy(buffer, file_data, file_size); *size = file_size;
    return 0;
}
/* ui-lang.txt (docs/I18N.md): written through the same op */
static char lang_file[32];
static int lang_writes, lang_write_fail;
/* review N5 (final): the three preference files are written under io_lock; io_done counts finished attempts (signalled on io_cond)
 * so a test waits for an exact number of writes instead of sleeping, and io_gate holds the worker inside a ui-perf.bin write so
 * the next intents land in one coalesced job (deterministic, also under ThreadSanitizer) */
static pthread_mutex_t io_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t io_cond = PTHREAD_COND_INITIALIZER;
static int io_done, io_gate, io_gate_entered;
static int pref_file_write(const char *name, const unsigned char *buffer, size_t size)
{
    if (!strcmp(name, UI_PREFS_PERF_FILE) && io_gate) {
        io_gate_entered = 1; pthread_cond_broadcast(&io_cond);
        while (io_gate) pthread_cond_wait(&io_cond, &io_lock);
    }
    if (!strcmp(name, UI_PREFS_EXT_FILE)) {
        ++ext_writes;
        if (size > sizeof(ext_data)) { errno = EIO; return -1; }
        memcpy(ext_data, buffer, size); ext_size = size; ext_present = 1;
        return 0;
    }
    if (!strcmp(name, UI_PREFS_HZ_FILE)) {
        ++hz_writes;
        if (hz_write_fail || size > sizeof(hz_data)) { errno = EIO; return -1; }
        memcpy(hz_data, buffer, size); hz_size = size; hz_present = 1;
        return 0;
    }
    if (!strcmp(name, UI_PREFS_PERF_FILE)) {
        ++perf_writes;
        if (size > sizeof(perf_data)) { errno = EIO; return -1; }
        memcpy(perf_data, buffer, size); perf_size = size; perf_present = 1;
        return 0;
    }
    ++prefs_writes;
    if (prefs_write_fail || size > sizeof(prefs_data)) { errno = EIO; return -1; }
    memcpy(prefs_data, buffer, size); prefs_size = size; prefs_present = 1;
    return 0;
}
/* waits (bounded, 10 s) until io_done reaches want; 0 reached, -1 not; called with io_lock held */
static int io_wait(int want)
{
    struct timespec until; clock_gettime(CLOCK_REALTIME, &until); until.tv_sec += 10;
    while (io_done < want) if (pthread_cond_timedwait(&io_cond, &io_lock, &until)) return io_done < want ? -1 : 0;
    return 0;
}
/* the same for one file's own counter (hz_writes): a completion signal for the assertions on it, never settle() */
static int io_wait_count(const int *count, int want)
{
    struct timespec until; clock_gettime(CLOCK_REALTIME, &until); until.tv_sec += 10;
    while (*count < want) if (pthread_cond_timedwait(&io_cond, &io_lock, &until)) return *count < want ? -1 : 0;
    return 0;
}
static int fake_write(void *c, const char *name, const unsigned char *buffer, size_t size)
{
    (void)c;
    if (!strcmp(name, UI_PREFS_HZ_FILE) || !strcmp(name, UI_PREFS_PERF_FILE) || !strcmp(name, UI_PREFS_FILE) || !strcmp(name, UI_PREFS_EXT_FILE)) {
        pthread_mutex_lock(&io_lock);
        int rc = pref_file_write(name, buffer, size), error = errno;
        ++io_done; pthread_cond_broadcast(&io_cond);
        pthread_mutex_unlock(&io_lock);
        errno = error; return rc;
    }
    if (!strcmp(name, I18N_PREF_FILE)) {
        ++lang_writes;
        if (lang_write_fail || size >= sizeof(lang_file)) { errno = EIO; return -1; }
        memcpy(lang_file, buffer, size); lang_file[size] = 0;
        return 0;
    }
    ++writes;
    if (write_fail) { errno = EIO; return -1; }
    memcpy(file_data, buffer, size); file_size = size; file_present = 1;
    return 0;
}
static StorageTargetList fake_targets;
static int fake_refresh(void *c, StorageTargetList *list) { (void)c; *list = fake_targets; return (int)fake_targets.ready; }
static InstallScanEntry installed[14];
static unsigned installed_count;
static atomic_int scan_calls;
static int fake_scan(void *c, const StorageTargetList *list, InstallScanEntry *out, unsigned capacity, unsigned *count)
{
    (void)c; (void)list; atomic_fetch_add(&scan_calls, 1);
    *count = installed_count < capacity ? installed_count : capacity;
    memcpy(out, installed, sizeof(InstallScanEntry) * *count);
    return 0;
}
static int profile_calls, profile_summary_default, profile_summary_native;
static _Atomic uint32_t profile_cloud_off_appid;   /* this game's profile turns Steam Cloud off */
static _Atomic uint32_t profile_cloud_on_appid;    /* 1.4.3: this game's profile turns cloud sync on (over Ustawienia's default) */
static int fake_profile(void *c, uint32_t appid, UiProfileSummary *out)
{
    (void)c; ++profile_calls;
    out->cloud_off = (uint8_t)(appid && appid == atomic_load(&profile_cloud_off_appid));
    out->cloud_on = (uint8_t)(appid && appid == atomic_load(&profile_cloud_on_appid) && !out->cloud_off);
    out->appid = appid; out->valid = 1; out->compat = 2; out->drm = 3; out->input_mode = profile_summary_default ? 0 : 1;
    out->input_default = (uint8_t)profile_summary_default; out->dualsense_native = (uint8_t)profile_summary_native;
    out->input_chosen = (uint8_t)!profile_summary_default;
    out->last_played = appid == 10002u ? 1700000300u : appid == 10003u ? 1700000100u : 0;
    /* night 2026-11-15 P1: the last session of 10002 crashed in a module */
    if (appid == 10002u) { out->last_code = SESSION_REASON_CRASH_AT; out->last_offset = 0xF20D; snprintf(out->last_name, sizeof(out->last_name), "xaudio2_7.dll"); }
    return 0;
}
static int released;
static void fake_release(void *c) { (void)c; ++released; }

/* ---------- WP-J2 fakes: Cloud, profile editor, launch ---------- */
static UiCloud cloud_state;
static unsigned cloud_fail_on_read;
static int cloud_sync_rc, cloud_sync_errno, cloud_sync_calls, cloud_phase, cloud_resolve_calls, cloud_resolution, cloud_confirm,
           cloud_dismiss_calls;
static uint32_t cloud_appid;
static void fake_cloud(void *c, UiCloud *out)
{
    (void)c; *out = cloud_state;
    if (cloud_fail_on_read && !--cloud_fail_on_read) { cloud_state.state = UI_CLOUD_FAILED; ++cloud_state.revision; }
}
static int fake_cloud_sync(void *c, uint32_t appid, int phase)
{
    (void)c; ++cloud_sync_calls; cloud_appid = appid; cloud_phase = phase;
    if (cloud_sync_rc < 0) { errno = cloud_sync_errno; return -1; }
    if (cloud_sync_rc == 0) { cloud_state.state = UI_CLOUD_RUNNING; cloud_state.appid = appid; cloud_state.phase = (uint8_t)phase; ++cloud_state.revision; }
    return cloud_sync_rc;
}
static int fake_cloud_resolve(void *c, int resolution, int confirm)
{
    (void)c; ++cloud_resolve_calls; cloud_resolution = resolution; cloud_confirm = confirm;
    cloud_state.state = UI_CLOUD_RUNNING; ++cloud_state.revision;
    return 0;
}
static void fake_cloud_dismiss(void *c) { (void)c; ++cloud_dismiss_calls; cloud_state.state = UI_CLOUD_IDLE; ++cloud_state.revision; }
static int fake_preset(void *c, GameProfile *p, int preset)
{
    (void)c;
    if (preset < GAME_PRESET_XINPUT || preset > GAME_PRESET_ARROWS) { errno = EINVAL; return -1; }
    memset(p->buttons, 0, sizeof(p->buttons)); memset(p->stick_keys, 0, sizeof(p->stick_keys));
    p->preset = (uint8_t)preset; p->input_mode = preset == GAME_PRESET_XINPUT ? GAME_INPUT_XINPUT : GAME_INPUT_KEYBOARD_MOUSE;
    if (preset == GAME_PRESET_WASD_MOUSE) { p->buttons[GAME_BUTTON_CROSS] = 0x20; p->stick_keys[GAME_STICK_LEFT_UP] = 'W'; }
    return 0;
}
static GameProfile stored_profile;
static int profile_exists, profile_load_errno, profile_save_fail, profile_saves, profile_loads, profile_save_delay_ms,
           profile_load_delay_ms;
static int fake_profile_load(void *c, uint32_t appid, GameProfile *out)
{
    (void)c; ++profile_loads;
    if (profile_load_delay_ms) usleep((useconds_t)profile_load_delay_ms * 1000u);
    if (profile_load_errno) { errno = profile_load_errno; return -1; }
    if (!profile_exists || stored_profile.appid != appid) {
        memset(out, 0, sizeof(*out)); out->appid = appid; out->mouse_speed = 1200; out->deadzone = 20; out->preset = GAME_PRESET_XINPUT;
        return 1;
    }
    *out = stored_profile;
    return 0;
}
static int fake_profile_change(void *c, GameProfile *p, int change, const char *text, uint32_t value)
{
    (void)c;
    switch (change) {
    case UI_PCHANGE_INPUT_AUTO: game_profile_reset_overrides(p, GAME_OVERRIDE_INPUT); return 0;
    case UI_PCHANGE_EXECUTABLE: return game_profile_set_executable(p, text, (uint8_t)value);
    case UI_PCHANGE_WORKDIR: return game_profile_set_working_dir(p, text);
    case UI_PCHANGE_ARGUMENTS: return game_profile_set_arguments(p, text);
    case UI_PCHANGE_ENV: return game_profile_set_env(p, value, text, NULL);
    default: return -1;
    }
}
static UiProfileFiles fake_files; static int fake_files_rc, files_calls;
static int fake_profile_files(void *c, uint32_t appid, UiProfileFiles *out)
{ (void)c; ++files_calls; *out = fake_files; out->appid = appid; return fake_files_rc; }
static int fake_profile_save(void *c, const GameProfile *p)
{
    (void)c; ++profile_saves;
    if (profile_save_delay_ms) usleep((useconds_t)profile_save_delay_ms * 1000u);
    if (profile_save_fail) { errno = EIO; return -1; }
    stored_profile = *p; profile_exists = 1;
    /* 1.4.3 review: the summary (fake_profile) follows a saved cloud mode of the game (worker thread, atomics) */
    uint32_t off = atomic_load(&profile_cloud_off_appid), on = atomic_load(&profile_cloud_on_appid);
    if (p->cloud_off) atomic_store(&profile_cloud_off_appid, p->appid); else if (off == p->appid) atomic_store(&profile_cloud_off_appid, 0u);
    if (p->cloud_on) atomic_store(&profile_cloud_on_appid, p->appid); else if (on == p->appid) atomic_store(&profile_cloud_on_appid, 0u);
    return 0;
}
static int preflight_error, start_error, preflight_calls, start_calls, launch_delay_ms, recover_rc = 1;
static UiLaunchReport recover_report;
static uint32_t started_appid;
static int preflight_graphics = -1, preflight_saves = -1;   /* what the stored profile held when the preparation ran */
static int fake_preflight(void *c, uint32_t appid, int continuation, int *error)
{
    (void)c; (void)appid; (void)continuation; ++preflight_calls;
    preflight_graphics = profile_exists && stored_profile.appid == appid ? stored_profile.graphics : -1; preflight_saves = profile_saves;
    if (launch_delay_ms) usleep((useconds_t)launch_delay_ms * 1000u);
    if (preflight_error) { *error = preflight_error; return -1; }
    return 0;
}
static int fake_start(void *c, uint32_t appid, int *error)
{
    (void)c; started_appid = appid; ++start_calls;
    if (start_error) { *error = start_error; return -1; }
    return 0;
}
static int fake_recover(void *c, UiLaunchReport *out) { (void)c; if (!recover_rc) *out = recover_report; return recover_rc; }
/* durable Cloud uploads */
static uint32_t pending_fake[4]; static unsigned pending_fake_count; static _Atomic uint32_t pending_added; static atomic_int pending_add_calls;
static unsigned fake_cloud_pending(void *c, uint32_t *out, unsigned capacity)
{ (void)c; unsigned n = pending_fake_count < capacity ? pending_fake_count : capacity; memcpy(out, pending_fake, n * sizeof(uint32_t)); return n; }
static int fake_cloud_pending_add(void *c, uint32_t appid) { (void)c; atomic_store(&pending_added, appid); atomic_fetch_add(&pending_add_calls, 1); return 0; }
/* ---------- integration fakes: launch progress/cancel, auto launch, tiles ---------- */
static pthread_mutex_t fake_lock = PTHREAD_MUTEX_INITIALIZER;
static UiLaunchProgress fake_progress;
static int cancel_calls, auto_calls, tile_calls, tile_rc, tile_errno, tile_delay_ms, tile_cover_seen;
static uint32_t auto_appid, tile_appid, wanted_appid;
static char tile_name[UI_NAME_BYTES];
static void fake_launch_progress(void *c, UiLaunchProgress *out) { (void)c; pthread_mutex_lock(&fake_lock); *out = fake_progress; pthread_mutex_unlock(&fake_lock); }
static void fake_launch_cancel(void *c) { (void)c; ++cancel_calls; }
static uint32_t fake_launch_auto(void *c, const NetworkStatus *n, uint64_t now)
{
    (void)c; (void)now; ++auto_calls;
    if (!auto_appid || n->auth_state != 3) return 0;
    uint32_t appid = auto_appid; auto_appid = 0;
    return appid;
}
static int tile_user_seen;   /* user flag of the last tile_create (1 "Utwórz kafelek", 0 after install) */
static int fake_tile_create(void *c, uint32_t appid, const char *name, const uint32_t *cover, int user)
{
    (void)c;
    tile_user_seen = user;
    if (tile_delay_ms) usleep((useconds_t)tile_delay_ms * 1000u);
    pthread_mutex_lock(&fake_lock);
    ++tile_calls; tile_appid = appid; snprintf(tile_name, sizeof(tile_name), "%s", name);
    tile_cover_seen = cover && cover[0] == appid;   /* fake covers carry the AppID in the first pixels */
    int rc = tile_rc, error = tile_errno;
    pthread_mutex_unlock(&fake_lock);
    if (rc < 0) errno = error;
    return rc;
}
static uint32_t fake_tile_wanted(void *c) { (void)c; uint32_t a = wanted_appid; wanted_appid = 0; return a; }
/* ---------- wave 4 fakes: install table, game language, start-up upkeep ---------- */
static int table_ready;
static uint32_t table_rev = 1, table_calls, table_copies;
static int fake_table(void *c, uint32_t *revision, InstallScanEntry *out, unsigned capacity, unsigned *count)
{
    (void)c; ++table_calls; *count = 0;
    if (!table_ready) return 1;
    if (*revision == table_rev) return 2;
    *count = installed_count < capacity ? installed_count : capacity;
    memcpy(out, installed, sizeof(InstallScanEntry) * *count);
    *revision = table_rev; ++table_copies;
    return 0;
}
static int language_calls;
static char language_seen[32];
static void fake_language(void *c, const char *language) { (void)c; ++language_calls; snprintf(language_seen, sizeof(language_seen), "%s", language ? language : "(auto)"); }
static int perf_calls; static unsigned perf_seen = 0xffffu;   /* runtime .37: ops.perf */
static void fake_perf(void *c, unsigned packed) { (void)c; ++perf_calls; perf_seen = packed; }
static int light_calls; static uint32_t light_appid_seen, light_rgb_seen;   /* 1.4.5: ops.cover_light */
static void fake_cover_light(void *c, uint32_t appid, uint32_t rgb) { (void)c; ++light_calls; light_appid_seen = appid; light_rgb_seen = rgb; }
static atomic_int cleanup_calls, cleanup_not_ready;
static int fake_cleanup(void *c)
{
    (void)c; atomic_fetch_add(&cleanup_calls, 1);
    if (atomic_load(&cleanup_not_ready) > 0) { atomic_fetch_sub(&cleanup_not_ready, 1); return 1; }
    return 0;
}

static UiBridgeOps ops(void)
{
    UiBridgeOps o = {.context = NULL, .catalog_filter = fake_filter, .catalog_providers = fake_providers, .catalog_window = fake_window, .catalog_find = fake_find,
                     .catalog_lookup = fake_lookup, .cover_request = fake_cover_request, .cover_view = fake_cover_view,
                     .downloads = fake_downloads, .features = fake_features, .action = fake_action, .detail = fake_detail,
                     .preferred_target = fake_preferred, .favorites_read = fake_read, .favorites_write = fake_write,
                     .storage_refresh = fake_refresh, .install_scan = fake_scan, .profile_read = fake_profile,
                     .release = fake_release, .cloud = fake_cloud, .cloud_sync = fake_cloud_sync,
                     .cloud_resolve = fake_cloud_resolve, .cloud_dismiss = fake_cloud_dismiss, .profile_preset = fake_preset, .profile_change = fake_profile_change,
                     .profile_load = fake_profile_load, .profile_save = fake_profile_save, .launch_preflight = fake_preflight,
                     .launch_start = fake_start, .launch_recover = fake_recover};
    return o;
}
static void targets(void)
{
    memset(&fake_targets, 0, sizeof(fake_targets));
    fake_targets.count = STORAGE_TARGET_MAX;
    for (uint32_t i = 0; i < STORAGE_TARGET_MAX; ++i) {
        StorageTarget *t = &fake_targets.targets[i];
        t->id = i ? STORAGE_ID_USB(i - 1) : STORAGE_ID_INTERNAL; t->kind = i ? STORAGE_KIND_USB : STORAGE_KIND_INTERNAL;
        t->slot = (uint8_t)(i ? i - 1 : 0); t->status = i <= 1 ? STORAGE_STATUS_READY : i == 2 ? STORAGE_STATUS_READ_ONLY : STORAGE_STATUS_ABSENT;
        t->fs = i ? STORAGE_FS_EXFAT : STORAGE_FS_POSIX; t->total_bytes = 1000ull << 30; t->free_bytes = i == 1 ? 500ull << 30 : 2ull << 30;
        snprintf(t->label, sizeof(t->label), i ? "USB %u" : "Pamięć wewnętrzna", i);
        /* docs/EXTENDED_STORAGE.md: /mnt/ext0 absent, /mnt/ext1 (M.2) ready with 300 GiB free. */
        if (i >= STORAGE_EXT_INDEX) {
            t->kind = STORAGE_KIND_EXT; t->slot = (uint8_t)(i - STORAGE_EXT_INDEX); t->id = STORAGE_ID_EXT(t->slot); t->fs = STORAGE_FS_POSIX;
            t->status = t->slot == STORAGE_EXT_SLOT_M2 ? STORAGE_STATUS_READY : STORAGE_STATUS_ABSENT; t->free_bytes = 300ull << 30;
        }
    }
    fake_targets.ready = 3;
}
static NetworkStatus net;
static void signed_in(void)
{
    memset(&net, 0, sizeof(net));
    net.auth_state = 3; net.catalog = 1; net.licenses_state = 2; net.catalog_sort = SORT_NAME_ASC;
    net.licenses_total = catalog_count; net.catalog_matches = catalog_count; net.catalog_counts[0] = catalog_count - catalog_count / 10;
    net.catalog_counts[1] = catalog_count / 10;
    snprintf(net.auth_steam_id, sizeof(net.auth_steam_id), "76561190000000042");
    net.library_providers = 1u << PROVIDER_STEAM; net.provider_games[PROVIDER_STEAM] = catalog_count;   /* a Steam library */
}
static uint64_t clock_ms = 1000;
static const UiModel *frame_sync(UiBridge *b, uint32_t first, uint32_t count, uint32_t detail, int storage)
{
    UiViewRequest r = {first, count, detail, storage, 0, 0};
    clock_ms += 16;
    ui_bridge_sync(b, &net, &r, clock_ms);
    return ui_bridge_model(b);
}
/* Waits for the worker (favourites load, storage, profiles). */
static const UiModel *settle(UiBridge *b, uint32_t first, uint32_t count, uint32_t detail)
{
    const UiModel *m = NULL;
    for (int i = 0; i < 200; ++i) { m = frame_sync(b, first, count, detail, 0); usleep(2000); }
    return m;
}

/* ---------- scenarios ---------- */
static int codec(void)
{
    UiFavorite in[3] = {{5, "Pięć"}, {70, ""}, {900, "Gra — 900"}}, out[UI_FAVORITES_MAX];
    unsigned char buffer[UI_FAVORITES_FILE_MAX];
    size_t size = 0;
    uint32_t count = 0;
    CHECK(!ui_favorites_encode(in, 3, buffer, sizeof(buffer), &size), 10);
    CHECK(!ui_favorites_decode(buffer, size, out, UI_FAVORITES_MAX, &count) && count == 3 && out[2].appid == 900 && !strcmp(out[0].name, "Pięć"), 11);
    buffer[size - 1] ^= 1; CHECK(ui_favorites_decode(buffer, size, out, UI_FAVORITES_MAX, &count) && errno == EINVAL, 12); buffer[size - 1] ^= 1;
    buffer[8] = 2; CHECK(ui_favorites_decode(buffer, size, out, UI_FAVORITES_MAX, &count) && errno == ENOTSUP, 13); buffer[8] = 1;
    CHECK(ui_favorites_decode(buffer, size - 1, out, UI_FAVORITES_MAX, &count) && errno == EINVAL, 14);
    CHECK(ui_favorites_decode(buffer, 10, out, UI_FAVORITES_MAX, &count) && errno == EINVAL, 15);
    UiFavorite bad[2] = {{9, "a"}, {9, "b"}};
    CHECK(ui_favorites_encode(bad, 2, buffer, sizeof(buffer), &size) && errno == EINVAL, 16);
    UiFavorite utf[1] = {{9, "\xc3\x28"}};
    CHECK(ui_favorites_encode(utf, 1, buffer, sizeof(buffer), &size) && errno == EINVAL, 17);
    static UiFavorite many[UI_FAVORITES_MAX];
    for (uint32_t i = 0; i < UI_FAVORITES_MAX; ++i) { many[i].appid = i + 1; memset(many[i].name, 'x', UI_NAME_BYTES - 1); many[i].name[UI_NAME_BYTES - 1] = 0; }
    CHECK(!ui_favorites_encode(many, UI_FAVORITES_MAX, buffer, sizeof(buffer), &size) && size == UI_FAVORITES_FILE_MAX, 18);
    CHECK(!ui_favorites_decode(buffer, size, out, UI_FAVORITES_MAX, &count) && count == UI_FAVORITES_MAX, 19);
    CHECK(ui_favorites_decode(buffer, size, out, 10, &count) && errno == EINVAL, 20);
    char name[40];
    CHECK(!ui_favorites_name("76561190000000042", name) && !strncmp(name, "favorites-", 10) && strlen(name) == 30, 21);
    CHECK(ui_favorites_name("", name) && ui_favorites_name("123456789012345678901", name), 22);
    CHECK(ui_bridge_letter("żółw") == 'Z' && ui_bridge_letter("Łódź") == 'L' && ui_bridge_letter("3D") == '#' &&
          ui_bridge_letter("") == '#' && ui_bridge_letter("éclair") == 'E' && ui_bridge_letter("日本") == '#', 23);
    printf("{\"codec\":true}\n");
    return 0;
}

static int favorites(void)
{
    UiBridgeOps o = ops();
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 30);
    signed_in();
    const UiModel *m = settle(b, 0, 12, 0);
    CHECK(m->favorites_loaded && m->tab_counts[UI_TAB_FAVORITES] == 0, 31);
    UiIntent fav = {UI_INTENT_FAVORITE, 10005, 0};
    CHECK(ui_bridge_intent(b, &fav, clock_ms) == 0, 32);
    m = settle(b, 0, 12, 0);
    CHECK(m->notice == UI_NOTICE_NONE || m->notice == UI_NOTICE_FAVORITE_ADDED, 33);
    CHECK(writes == 1 && file_present, 34);
    CHECK(m->window[5].favorite == 1 && m->tab_counts[UI_TAB_FAVORITES] == 1, 35);
    UiIntent tab = {UI_INTENT_TAB, 0, UI_TAB_FAVORITES};
    CHECK(!ui_bridge_intent(b, &tab, clock_ms), 36);
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->tab == UI_TAB_FAVORITES && m->total == 1 && m->window_count == 1 && m->window[0].appid == 10005 &&
          !strcmp(m->window[0].name, "B00005"), 37);
    /* Reload from the file in a new bridge: same favourite with its name. */
    ui_bridge_destroy(b);
    b = ui_bridge_create(&o);
    CHECK(b, 38);
    m = settle(b, 0, 12, 0);
    CHECK(m->favorites_loaded && m->tab_counts[UI_TAB_FAVORITES] == 1 && m->window[5].favorite, 39);
    CHECK(!strncmp(file_name, "favorites-", 10), 40);
    CHECK(!ui_bridge_intent(b, &fav, clock_ms), 41);  /* remove */
    m = settle(b, 0, 12, 0);
    CHECK(!m->window[5].favorite && writes == 2, 42);
    /* Owner change: favourites cleared and reloaded for the new account. */
    snprintf(net.auth_steam_id, sizeof(net.auth_steam_id), "76561190000000043");
    file_present = 0;
    m = settle(b, 0, 12, 0);
    CHECK(m->tab_counts[UI_TAB_FAVORITES] == 0, 43);
    /* Unreadable (newer version) file: read-only, never overwritten. */
    read_errno = ENOTSUP;
    snprintf(net.auth_steam_id, sizeof(net.auth_steam_id), "76561190000000044");
    m = settle(b, 0, 12, 0);
    CHECK(ui_bridge_intent(b, &fav, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_SAVE_FAILED && writes == 2, 44);
    read_errno = 0;
    /* Signed out: no favourites. */
    net.auth_state = 0;
    m = settle(b, 0, 12, 0);
    CHECK(!m->favorites_loaded && m->library == UI_LIBRARY_SIGNED_OUT && m->window_count == 0, 45);
    ui_bridge_destroy(b);
    CHECK(released == 2, 46);
    printf("{\"favorites\":true,\"writes\":%d}\n", writes);
    return 0;
}

static int window(void)
{
    catalog_count = 20000;
    UiBridgeOps o = ops();
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 50);
    signed_in();
    const UiModel *m = frame_sync(b, 19992, 64, 0, 0);
    CHECK(m->library == UI_LIBRARY_READY && m->total == 20000 && m->window_first == 19992 && m->window_count == 8 &&
          m->window[7].appid == 10000u + 19999u, 51);
    m = settle(b, 19992, 64, 0);   /* worker results (profiles) may still change the carousel */
    uint32_t calls = window_calls;
    m = frame_sync(b, 19992, 64, 0, 0);
    CHECK(window_calls == calls, 52); /* unchanged window: no fetch */
    m = frame_sync(b, 600, 100, 0, 0);
    CHECK(m->window_first == 600 && m->window_count == UI_WINDOW_MAX && m->window[63].appid == 10000u + 663u, 53);
    m = frame_sync(b, 30000, 10, 0, 0);
    CHECK(m->window_count == 0, 54);
    /* "DLC i inne" hidden by default (2026-10-30): refused until "Pokaż zakładkę DLC i inne" is on */
    UiIntent tab = {UI_INTENT_TAB, 0, UI_TAB_OTHER}, dlc = {UI_INTENT_PREF_DLC_TAB, 0, 1};
    CHECK(ui_bridge_intent(b, &tab, clock_ms) == -1 && errno == EINVAL && m->tab == UI_TAB_ALL, 2838);
    CHECK(!ui_bridge_intent(b, &dlc, clock_ms) && m->prefs.show_dlc_tab == 1, 2839);
    CHECK(!ui_bridge_intent(b, &tab, clock_ms), 55);
    m = frame_sync(b, 0, 10, 0, 0);
    CHECK(filter_value == UI_FILTER_NOT_GAMES && m->tab_counts[UI_TAB_OTHER] == 2000 && m->tab_counts[UI_TAB_ALL] == 18000, 56);
    /* hidden while open: the next sync shows "Wszystkie" with the games filter */
    dlc.value = 0; CHECK(!ui_bridge_intent(b, &dlc, clock_ms) && !m->prefs.show_dlc_tab, 2840);
    {   /* "Dźwięki interfejsu" (docs/UI_SOUNDS.md): value 1 on, 0 off; anything else refused */
        UiIntent sounds = {UI_INTENT_PREF_SOUNDS, 0, 0};
        CHECK(!m->prefs.sounds_off && !ui_bridge_intent(b, &sounds, clock_ms) && m->prefs.sounds_off == 1, 2858);
        sounds.value = 2; CHECK(ui_bridge_intent(b, &sounds, clock_ms) == -1 && errno == EINVAL && m->prefs.sounds_off == 1, 2859);
        sounds.value = 1; CHECK(!ui_bridge_intent(b, &sounds, clock_ms) && !m->prefs.sounds_off, 2860);
    }
    m = frame_sync(b, 0, 10, 0, 0);
    CHECK(m->tab == UI_TAB_ALL && filter_value == 0 && m->window_count == 10, 2841);
    dlc.value = 1; (void)ui_bridge_intent(b, &dlc, clock_ms);
    tab.value = UI_TAB_COUNT;
    CHECK(ui_bridge_intent(b, &tab, clock_ms) == -1 && errno == EINVAL, 57);
    tab.value = UI_TAB_ALL; (void)ui_bridge_intent(b, &tab, clock_ms);
    m = frame_sync(b, 0, 10, 0, 0);
    CHECK(filter_value == 0, 58);
    /* Item 66: one platform -> no platform tabs; two -> tabs with game counts, the platform sent with the games filter. */
    CHECK(m->providers == 1u && providers_value == LIBRARY_PROVIDERS_ALL && m->tab_counts[UI_TAB_STEAM] == UI_UNKNOWN, 580);
    net.library_providers = 3; net.provider_games[PROVIDER_STEAM] = 17000; net.provider_games[PROVIDER_EPIC] = 1000;
    m = frame_sync(b, 0, 10, 0, 0);
    CHECK(m->providers == 3 && m->tab_counts[UI_TAB_STEAM] == 17000 && m->tab_counts[UI_TAB_EPIC] == 1000 &&
          m->tab_counts[UI_TAB_GOG] == UI_UNKNOWN && providers_value == LIBRARY_PROVIDERS_ALL, 581);
    tab.value = UI_TAB_GOG;
    CHECK(ui_bridge_intent(b, &tab, clock_ms) == -1 && errno == EINVAL, 582);
    tab.value = UI_TAB_EPIC;
    CHECK(!ui_bridge_intent(b, &tab, clock_ms), 583);
    m = frame_sync(b, 0, 10, 0, 0);
    CHECK(m->tab == UI_TAB_EPIC && filter_value == 0 && providers_value == 1u << PROVIDER_EPIC, 584);
    net.library_providers = 1;   /* Epic left the library: back to "Wszystkie" */
    m = frame_sync(b, 0, 10, 0, 0);
    CHECK(m->tab == UI_TAB_ALL && m->providers == 1 && providers_value == LIBRARY_PROVIDERS_ALL, 585);
    net.library_providers = 0; memset(net.provider_games, 0, sizeof(net.provider_games));
    /* Letter jump on a name-sorted catalog: 20 000 / 26 per letter. */
    uint32_t next = ui_bridge_jump(b, 0, 1, 12);
    CHECK(next == 770, 59); /* first index whose name starts with 'B' */
    CHECK(ui_bridge_jump(b, next, -1, 12) == 0, 60);
    CHECK(ui_bridge_jump(b, 1000, -1, 12) == 770 && ui_bridge_jump(b, 19999, 1, 12) == 19999, 61);
    net.catalog_sort = SORT_TIME_DESC;
    m = frame_sync(b, 0, 10, 0, 0);
    CHECK(ui_bridge_jump(b, 100, 1, 12) == 112 && ui_bridge_jump(b, 5, -1, 12) == 0, 62);
    CHECK(ui_bridge_find(b, 10000u + 5u) == 5 && ui_bridge_find(b, 10000u + 15000u) == 15000 && ui_bridge_find(b, 1) == -1, 63);
    catalog_ok = 0;
    net.licenses_total = 19999; /* key change: refetch fails */
    m = frame_sync(b, 0, 10, 0, 0);
    CHECK(m->window_count == 0 && m->total == 0, 64);
    catalog_ok = 1;
    ui_bridge_destroy(b);
    catalog_count = 100;
    printf("{\"window\":true,\"fetches\":%u}\n", window_calls);
    return 0;
}

/* O14: the one-call catalog_select (one recompute of the selection) against filter + providers in two calls: the same
 * tab sequence (type filter and provider mask changing together, alone, not at all, catalog not ready) gives the same
 * filter, mask, window and totals; with catalog_select the two old ops are never called (and may be NULL). */
static uint32_t select_calls;
static int fake_select(void *c, int filter, unsigned providers) { (void)c; ++select_calls; filter_value = filter; providers_value = providers; return catalog_ok ? 0 : -1; }
enum { SELECT_STEPS = 14 };
typedef struct { int tab, filter, library; unsigned providers, model_providers; uint32_t total, count, first_id, last_id; } SelectTrace;
static int select_run(int one_call, SelectTrace *trace)
{
    catalog_count = 20000;
    UiBridgeOps o = ops();
    if (one_call) { o.catalog_select = fake_select; o.catalog_filter = NULL; o.catalog_providers = NULL; }
    UiBridge *b = ui_bridge_create(&o);
    if (!b) return 1;
    signed_in();
    net.library_providers = 1u << PROVIDER_STEAM | 1u << PROVIDER_EPIC; net.provider_games[PROVIDER_STEAM] = 17000; net.provider_games[PROVIDER_EPIC] = 1000;
    const UiModel *m = settle(b, 0, 10, 0);
    UiIntent dlc = {UI_INTENT_PREF_DLC_TAB, 0, 1};
    if (ui_bridge_intent(b, &dlc, clock_ms)) { ui_bridge_destroy(b); return 2; }
    static const int tabs[SELECT_STEPS] = {UI_TAB_ALL, UI_TAB_OTHER, UI_TAB_STEAM, UI_TAB_OTHER, UI_TAB_EPIC, UI_TAB_EPIC, UI_TAB_ALL, UI_TAB_EPIC,
                                           UI_TAB_OTHER, UI_TAB_STEAM, UI_TAB_EPIC, UI_TAB_OTHER, UI_TAB_ALL, UI_TAB_STEAM};
    for (unsigned i = 0; i < SELECT_STEPS; ++i) {
        UiIntent tab = {UI_INTENT_TAB, 0, tabs[i]};
        catalog_ok = i != 9;                                  /* one step with the catalog not ready */
        if (i == 9) net.licenses_total = 19999;    /* new catalog key: the window is fetched again */
        if (ui_bridge_intent(b, &tab, clock_ms)) { ui_bridge_destroy(b); catalog_ok = 1; return 3; }
        m = frame_sync(b, i * 37u, 64, 0, 0);
        trace[i] = (SelectTrace){m->tab, filter_value, (int)m->library, providers_value, m->providers, m->total, m->window_count,
                                 m->window_count ? m->window[0].appid : 0, m->window_count ? m->window[m->window_count - 1].appid : 0};
        if (i == 9) { trace[i].filter = trace[i].providers = 0; net.licenses_total = 20000; catalog_ok = 1; }   /* refused: what was asked is not state */
    }
    catalog_ok = 1; ui_bridge_destroy(b); catalog_count = 100;
    return 0;
}
static int select_view(void)
{
    SelectTrace two[SELECT_STEPS], one[SELECT_STEPS];
    memset(two, 0, sizeof(two)); memset(one, 0, sizeof(one));
    CHECK(!select_run(0, two), 3700);
    uint32_t filters = filter_calls;
    select_calls = 0;
    CHECK(!select_run(1, one), 3701);
    CHECK(filter_calls == filters && select_calls >= SELECT_STEPS, 3702);   /* only the one-call op was used */
    for (unsigned i = 0; i < SELECT_STEPS; ++i) CHECK(!memcmp(&two[i], &one[i], sizeof(two[i])), 3710 + (int)i);
    /* the sequence really moved both: "DLC i inne" = not games over every platform, Epic = games of Epic */
    CHECK(one[1].filter == UI_FILTER_NOT_GAMES && one[1].providers == LIBRARY_PROVIDERS_ALL && one[1].tab == UI_TAB_OTHER, 3730);
    CHECK(one[4].filter == 0 && one[4].providers == 1u << PROVIDER_EPIC && one[4].tab == UI_TAB_EPIC && one[4].model_providers == 3u, 3731);
    CHECK(one[9].total == 0 && one[9].count == 0 && one[10].count == 64, 3732);   /* not ready: no rows, then back */
    printf("{\"select_view\":true,\"steps\":%u,\"select_calls\":%u}\n", SELECT_STEPS, select_calls);
    return 0;
}

static int family_library(void)
{
    targets(); signed_in(); family_id = 10001; net.steam_catalog = 1; net.family_games = 1;
    installed_count = 1; installed[0].appid = family_id; installed[0].state = INSTALL_INSTALLED; installed[0].target_id = STORAGE_ID_USB(0);
    UiBridgeOps o = ops(); o.catalog_select = fake_select;
    UiBridge *b = ui_bridge_create(&o); CHECK(b, 8500);
    const UiModel *m = settle(b, 0, 10, family_id);
    CHECK(m->window[1].family && m->detail.game.family && !m->detail.game.no_access && m->family_games == 1, 8501);
    CHECK(!(m->prefs.ext_flags & UI_EXT_HIDE_FAMILY) && m->carousel_count == 1, 8502);
    UiIntent hide = {UI_INTENT_PREF_FAMILY, 0, 0};
    CHECK(!ui_bridge_intent(b, &hide, clock_ms), 8503);
    m = settle(b, 0, 10, family_id);
    CHECK((providers_value & LIBRARY_HIDE_FAMILY) && !m->carousel_count && m->tab_counts[UI_TAB_ALL] == 89, 8504);
    ui_bridge_destroy(b); b = ui_bridge_create(&o); CHECK(b, 8505);
    m = settle(b, 0, 10, family_id);
    CHECK(m->prefs.ext_flags & UI_EXT_HIDE_FAMILY, 8506);
    UiIntent tab = {UI_INTENT_TAB, 0, UI_TAB_INSTALLED}; CHECK(!ui_bridge_intent(b,&tab,clock_ms),8507);
    m = settle(b,0,10,family_id); CHECK(!m->total,8508);
    net.family_games=0; ++net.catalog_revision; catalog_count=1;
    m = settle(b,0,10,family_id);
    CHECK(m->total==1 && !m->detail.game.family && m->detail.game.no_access && m->detail.game.install==UI_INSTALL_INSTALLED,8509);
    net.steam_from_disk=1; ++net.catalog_revision;
    m=settle(b,0,10,family_id); CHECK(!m->detail.game.no_access,8511); /* old title alone is not a revocation */
    net.steam_from_disk=0;net.auth_state=7; ++net.catalog_revision;
    m=settle(b,0,10,family_id); CHECK(!m->detail.game.no_access,8512);
    net.auth_state=3; ++net.catalog_revision;catalog_count=100;family_id=0;
    m = settle(b,0,10,10001); CHECK(!m->detail.game.no_access && !m->detail.game.family,8510);
    ui_bridge_destroy(b);printf("{\"family\":true}\n");return 0;
}
static StorageTargetList live_targets;
static const StorageTargetList *attention_targets(void *c) { (void)c; return live_targets.count ? &live_targets : NULL; }
static int attention_profile(void *c, uint32_t appid, UiProfileSummary *out)
{
    if (appid == 10006) { out->attention = UI_CHECK_PROFILE; errno = EINVAL; return -1; }
    if (appid == 10007) out->attention = UI_CHECK_PREFIX;
    if (appid == 10005) out->attention = UI_CHECK_MISSING;
    if (appid == 10008) return 1;   /* never started */
    return fake_profile(c, appid, out);
}
static int attention_tab(void)
{
    targets(); signed_in(); table_ready = 1;
    fake_targets.targets[2].status = STORAGE_STATUS_NOT_WRITABLE; fake_targets.targets[2].readable = 1;
    installed_count = 14;
    for (unsigned i = 0; i < installed_count; ++i)
        installed[i] = (InstallScanEntry){.appid=10001+i,.state=INSTALL_INSTALLED,.target_id=STORAGE_ID_INTERNAL};
    installed[0].state = INSTALL_DOWNLOADING;
    installed[1].state = INSTALL_UPDATING;
    installed[2].state = INSTALL_VERIFYING;
    installed[3].record = -1;
    installed[8].record = 1; installed[8].target_id = STORAGE_ID_USB(1); /* mount unconfirmed */
    installed[9].state = INSTALL_BROKEN; installed[9].target_id = STORAGE_ID_USB(2); /* absent */
    installed[10].state = INSTALL_STAGING; installed[10].flags = INSTALL_FLAG_MOVING;
    installed[11].state = INSTALL_BROKEN; installed[12].appid = installed[11].appid; /* good copy wins */
    queue_count = 2;
    queue[0] = (UiDownload){.appid=10014,.state=UI_INSTALL_UNKNOWN,.verify_failed=1};
    queue[1] = (UiDownload){.appid=10001,.state=UI_INSTALL_DOWNLOADING,.active=1};
    UiBridgeOps o = ops(); o.install_table = fake_table; o.profile_read = attention_profile; o.install_targets = attention_targets;
    UiBridge *b = ui_bridge_create(&o); CHECK(b, 1);
    const UiModel *m = settle(b, 0, 16, 0);
    CHECK(!ui_tab_visible(m, UI_TAB_ATTENTION), 2); /* manager still loading */
    live_targets = fake_targets;
    m = frame_sync(b, 0, 16, 0, 0);
    CHECK(m->tab_counts[UI_TAB_ATTENTION] == 7 && ui_tab_visible(m, UI_TAB_ATTENTION), 2);
    live_targets.targets[2].status = STORAGE_STATUS_READY; ++live_targets.generation;
    CHECK(frame_sync(b, 0, 16, 0, 0)->tab_counts[UI_TAB_ATTENTION] == 8, 2);
    live_targets.targets[2].status = STORAGE_STATUS_ABSENT; ++live_targets.generation;
    CHECK(frame_sync(b, 0, 16, 0, 0)->tab_counts[UI_TAB_ATTENTION] == 7, 2);
    UiIntent tab = {UI_INTENT_TAB, 0, UI_TAB_ATTENTION};
    CHECK(!ui_bridge_intent(b, &tab, clock_ms), 3);
    m = frame_sync(b, 0, 16, 0, 0);
    CHECK(m->total == 7 && m->window[0].appid == 10002 && m->window[6].attention == UI_CHECK_VERIFY, 4);
    queue[1].active = 0; queue[1].state = UI_INSTALL_PAUSED;
    CHECK(frame_sync(b, 0, 16, 0, 0)->total == 7, 5);
    queue[1].state = UI_INSTALL_UNKNOWN; /* same queue count, different state */
    m = frame_sync(b, 0, 16, 0, 0);
    CHECK(m->total == 8 && m->window[0].install == UI_INSTALL_PAUSED, 6);
    for (unsigned i = 0; i < 7; ++i) CHECK(m->window[i].attention == i + 1, 7);
    snprintf(net.catalog_query, sizeof(net.catalog_query), "00005");
    m = frame_sync(b, 0, 16, 0, 0);
    CHECK(m->total == 1 && m->window[0].attention == UI_CHECK_MISSING && m->tab_counts[UI_TAB_ATTENTION] == 8, 8);
    net.catalog_query[0] = 0; queue_count = 0;
    installed_count = 1; installed[0] = installed[7]; ++table_rev;
    m = settle(b, 0, 16, 0);
    CHECK(!ui_tab_visible(m, UI_TAB_ATTENTION) && m->tab == UI_TAB_ALL && ui_bridge_intent(b, &tab, clock_ms) == -1, 9);
    ui_bridge_destroy(b);
    printf("{\"attention\":true}\n"); return 0;
}
static int installed_tabs(void)
{
    targets();
    fake_targets.targets[2].status = STORAGE_STATUS_IO_ERROR;
    fake_targets.targets[2].error = EACCES;
    memset(installed, 0, sizeof(installed));
    installed_count = 3;
    for (unsigned i = 0; i < 3; ++i) {
        installed[i].appid = 10001u + i; installed[i].target_id = STORAGE_ID_USB(0); installed[i].state = INSTALL_INSTALLED;
        installed[i].size_on_disk = (uint64_t)(i + 1) << 30; installed[i].updated_utc = 100 + i;
    }
    installed[2].state = INSTALL_DOWNLOADING; /* interrupted install */
    UiBridgeOps o = ops();
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 70);
    signed_in();
    const UiModel *m = settle(b, 0, 12, 10002);
    CHECK(m->tab_counts[UI_TAB_INSTALLED] == 3 && m->window[1].install == UI_INSTALL_INSTALLED &&
          m->window[3].install == UI_INSTALL_PAUSED, 71);
    /* Carousel: recently played first (profiles), then installed. */
    CHECK(m->carousel_kind == UI_CAROUSEL_RECENT && m->carousel_count == 2 && m->carousel[0].appid == 10002 &&
          m->carousel[1].appid == 10001, 72);
    CHECK(profile_calls >= 2, 73);
    /* Detail: profile, download manager size, install record. */
    CHECK(m->detail.game.appid == 10002 && m->detail.has_profile && m->detail.compat == 2 && m->detail.drm == 3 &&
          m->detail.last_played == 1700000300u && m->detail.target_id == STORAGE_ID_USB(0) && m->detail.size_on_disk == 2ull << 30, 74);
    CHECK(m->detail.size_pending && !m->detail.required_bytes, 75);
    /* Targets: absent USB slots hidden, preferred USB 1 default. */
    CHECK(m->storage_ready && m->target_count == 4 && m->default_target == STORAGE_ID_USB(0) && m->targets[1].is_default, 76);
    CHECK(m->targets[2].access_denied && !m->targets[0].access_denied, 760);
    /* docs/I18N.md section 9: drive names in the active language (storage_target_label), made again at every sync */
    CHECK(!strcmp(m->targets[0].label, "Pamięć wewnętrzna") && !strcmp(m->targets[1].label, "USB 1"), 761);
    CHECK(m->targets[3].id == STORAGE_ID_EXT(STORAGE_EXT_SLOT_M2) && m->targets[3].kind == STORAGE_KIND_EXT && !strcmp(m->targets[3].label, "Dysk SSD M.2") &&
          m->targets[3].free_bytes == 300ull << 30 && !m->targets[3].is_default, 763);
    (void)i18n_set_language("en"); m = frame_sync(b, 0, 12, 0, 0);
    CHECK(!strcmp(m->targets[0].label, i18n_builtin_text(I18N_LANG_EN, I18N_MOD_STORAGE_TARGET_INTERNAL)) && !strcmp(m->targets[1].label, "USB 1") &&
          !strcmp(m->targets[3].label, "M.2 SSD"), 762);
    (void)i18n_set_language("pl"); m = frame_sync(b, 0, 12, 0, 0);
    UiIntent tab = {UI_INTENT_TAB, 0, UI_TAB_INSTALLED};
    (void)ui_bridge_intent(b, &tab, clock_ms);
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->total == 3 && m->window[0].appid == 10001 && m->window[2].appid == 10003, 77);
    net.catalog_sort = SORT_NAME_DESC;
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->window[0].appid == 10003, 78);
    snprintf(net.catalog_query, sizeof(net.catalog_query), "00002");
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->total == 1 && m->window[0].appid == 10002, 79);
    net.catalog_query[0] = 0;
    /* An active download overrides the tile state; a failed one does not. */
    memset(queue, 0, sizeof(queue));
    queue[0].appid = 10001; queue[0].state = UI_INSTALL_DOWNLOADING; queue[0].progress = 40;
    queue[1].appid = 10002; queue[1].state = UI_INSTALL_UNKNOWN;
    queue_count = 2;
    tab.value = UI_TAB_ALL; (void)ui_bridge_intent(b, &tab, clock_ms);
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->window[1].install == UI_INSTALL_DOWNLOADING && m->window[1].progress == 40 && m->window[2].install == UI_INSTALL_INSTALLED, 80);
    queue_count = 0;
    ui_bridge_destroy(b);
    printf("{\"installed\":true}\n");
    return 0;
}

static int intents(void)
{
    targets();
    installed_count = 0;
    UiBridgeOps o = ops();
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 90);
    signed_in();
    detail_size = 10ull << 30;
    const UiModel *m = settle(b, 0, 12, 10004);
    CHECK(m->detail.required_bytes == 10ull << 30 && !m->detail.size_pending, 91);
    UiIntent in = {UI_INTENT_INSTALL, 10004, STORAGE_ID_INTERNAL};
    CHECK(ui_bridge_intent(b, &in, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_NO_SPACE && !action_calls, 92);
    in.value = STORAGE_ID_USB(1); /* read-only */
    CHECK(ui_bridge_intent(b, &in, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_NO_TARGET, 93);
    in.value = 999;
    CHECK(ui_bridge_intent(b, &in, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_NO_TARGET, 94);
    in.value = STORAGE_ID_USB(0);
    CHECK(ui_bridge_intent(b, &in, clock_ms) == 0 && ui_bridge_model(b)->notice == UI_NOTICE_QUEUED && action_calls == 1 &&
          last_intent.value == STORAGE_ID_USB(0) && !strcmp(last_name, "B00004"), 95);
    /* Extended storage: an install to the M.2 goes through; its reserve (STORAGE_EXT_RESERVE on the console) counts. */
    in.value = STORAGE_ID_EXT(STORAGE_EXT_SLOT_M2);
    storage_targets_set_ext_reserve(295ull << 30);
    CHECK(ui_bridge_intent(b, &in, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_NO_SPACE && action_calls == 1, 951);
    storage_targets_set_ext_reserve(0);
    CHECK(ui_bridge_intent(b, &in, clock_ms) == 0 && action_calls == 2 && last_intent.value == STORAGE_ID_EXT(STORAGE_EXT_SLOT_M2), 952);
    in.value = STORAGE_ID_USB(0);
    action_rc = 1; action_errno = EEXIST;
    CHECK(ui_bridge_intent(b, &in, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_BUSY, 96);
    action_errno = ENOSYS;
    UiIntent play = {UI_INTENT_TILE, 10004, 0};   /* a service action (PLAY is the WP-J2 launch flow) */
    CHECK(ui_bridge_intent(b, &play, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_UNAVAILABLE, 97);
    action_errno = EIO;
    CHECK(ui_bridge_intent(b, &play, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_FAILED, 98);
    action_rc = 0;
    UiIntent pause = {UI_INTENT_PAUSE, 10004, 0};
    CHECK(!ui_bridge_intent(b, &pause, clock_ms) && ui_bridge_model(b)->notice == UI_NOTICE_PAUSED, 99);
    /* Notices expire after UI_NOTICE_MS. */
    clock_ms += UI_NOTICE_MS;
    m = frame_sync(b, 0, 12, 10004, 0);
    CHECK(m->notice == UI_NOTICE_NONE, 100);
    ui_bridge_notice(b, UI_NOTICE_DLC, clock_ms);
    CHECK(ui_bridge_model(b)->notice == UI_NOTICE_DLC, 101);
    ui_bridge_notice(b, 999, clock_ms);
    CHECK(ui_bridge_model(b)->notice == UI_NOTICE_DLC, 102);
    UiIntent bad = {UI_INTENT_COUNT, 0, 0};
    CHECK(ui_bridge_intent(b, &bad, clock_ms) == -1 && errno == EINVAL, 103);
    /* Moving to the drive it is already on is refused. */
    UiIntent move = {UI_INTENT_MOVE, 10004, STORAGE_ID_USB(0)};
    action_calls = 0;
    CHECK(ui_bridge_intent(b, &move, clock_ms) == 0 && action_calls == 1, 104);
    detail_size = 0;
    ui_bridge_destroy(b);
    printf("{\"intents\":true}\n");
    return 0;
}

/* ---------- high-resolution covers ---------- */
static uint32_t large_selected; static int large_selected_kind, large_frames, large_mode, large_requests_zero;
static void fake_large_request(void *c, const NetworkStatus *n, uint32_t appid, int kind)
{
    (void)c; (void)n;
    if (!appid) ++large_requests_zero;
    if (appid != large_selected || kind != large_selected_kind) large_frames = 0;
    large_selected = appid; large_selected_kind = kind;
}
/* large_mode 0: READY after 3 frames, 1 UNAVAILABLE, 2 wrong size, 3 never answers. */
static int fake_large_take(void *c, uint32_t appid, int kind, uint32_t **pixels, unsigned *w, unsigned *h)
{
    (void)c; *pixels = NULL;
    if (appid != large_selected || kind != large_selected_kind) return COVER_NONE;
    if (large_mode == 1) return COVER_UNAVAILABLE;
    if (large_mode == 3 || ++large_frames < 3) return COVER_LOADING;
    unsigned kw = kind == COVER_KIND_DETAIL ? COVER_DETAIL_WIDTH : kind == COVER_KIND_HERO ? COVER_HERO_WIDTH : COVER_CAROUSEL_WIDTH;
    unsigned kh = kind == COVER_KIND_DETAIL ? COVER_DETAIL_HEIGHT : kind == COVER_KIND_HERO ? COVER_HERO_HEIGHT : COVER_CAROUSEL_HEIGHT;
    if (large_mode == 2) kw = 180;
    *pixels = memory_alloc((size_t)kw * kh * 4u);
    if (!*pixels) return COVER_UNAVAILABLE;
    for (unsigned i = 0; i < kw * kh; ++i) (*pixels)[i] = appid ^ (uint32_t)kind << 24;
    *w = kw; *h = kh;
    return COVER_READY;
}
static void large_frames_run(UiBridge *b, const UiLargeWant *w, unsigned count, int frames)
{
    for (int i = 0; i < frames; ++i) { clock_ms += 16; ui_bridge_covers(b, &net, NULL, 0, clock_ms); ui_bridge_large_covers(b, &net, w, count, clock_ms); }
}
static int large(void)
{
    /* Caps follow the managed budget: 64 MiB at most with 512 MiB, 7 MiB (the MVP sizes this scenario checks) with 64 MiB. */
    CHECK(UI_LARGE_BYTES == 64u * 1024u * 1024u && UI_LARGE_BYTES_DOWNLOADING == 32u * 1024u * 1024u, 2799);
    CHECK(memory_set_limit(176u * 1024u * 1024u) == 176u * 1024u * 1024u && UI_LARGE_BYTES == 23u * 1024u * 1024u &&
          UI_LARGE_BYTES_DOWNLOADING == 11u * 1024u * 1024u, 2799);
    (void)memory_set_limit(APP_MEMORY_LIMIT_MIN);
    CHECK(UI_LARGE_BYTES == 7u * 1024u * 1024u && UI_LARGE_BYTES_DOWNLOADING == 3u * 1024u * 1024u, 2799);
    UiBridgeOps o = ops();
    o.large_request = fake_large_request; o.large_take = fake_large_take;
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 2800);
    signed_in();
    (void)frame_sync(b, 0, 12, 0, 0);
    large_mode = 0;
    UiLargeWant w[3] = {{10003, COVER_KIND_DETAIL, {0}}, {10003, COVER_KIND_HERO, {0}}, {10004, COVER_KIND_CAROUSEL, {0}}};
    large_frames_run(b, w, 3, 20);
    uint32_t texture = 0; DlTexture t;
    CHECK(ui_bridge_large_cover(b, 10003, COVER_KIND_DETAIL, &texture) == COVER_READY && texture, 2801);
    CHECK(!ui_bridge_texture(b, texture, &t) && t.width == COVER_DETAIL_WIDTH && t.height == COVER_DETAIL_HEIGHT &&
          t.stride == COVER_DETAIL_WIDTH * 4u && ((const uint32_t *)t.pixels)[0] == (10003u ^ (uint32_t)COVER_KIND_DETAIL << 24), 2802);
    CHECK(ui_bridge_large_cover(b, 10003, COVER_KIND_HERO, &texture) == COVER_READY &&
          !ui_bridge_texture(b, texture, &t) && t.width == COVER_HERO_WIDTH, 2803);
    CHECK(ui_bridge_large_cover(b, 10004, COVER_KIND_CAROUSEL, &texture) == COVER_READY &&
          !ui_bridge_texture(b, texture, &t) && t.width == COVER_CAROUSEL_WIDTH, 2804);
    CHECK(ui_bridge_large_cover(b, 10004, COVER_KIND_DETAIL, &texture) == COVER_NONE && !texture, 2805);
    UiCoverStats st; ui_bridge_cover_stats(b, &st);
    CHECK(st.large_fetched == 3 && st.large_used == 3 &&
          st.large_bytes == (size_t)(COVER_DETAIL_WIDTH * COVER_DETAIL_HEIGHT + COVER_HERO_WIDTH * COVER_HERO_HEIGHT +
                                     COVER_CAROUSEL_WIDTH * COVER_CAROUSEL_HEIGHT) * 4u, 2806);
    /* Everything ready: nothing selected any more. */
    CHECK(large_selected == 0, 2807);
    /* A thumbnail on its way goes first: the large selection waits. */
    uint32_t thumbs[1] = {10077}; UiLargeWant one[1] = {{10005, COVER_KIND_CAROUSEL, {0}}};
    cover_ready_after = 1000;
    clock_ms += 16; ui_bridge_covers(b, &net, thumbs, 1, clock_ms); ui_bridge_large_covers(b, &net, one, 1, clock_ms);
    CHECK(cover_wanted == 10077 && large_selected == 0, 2808);
    cover_ready_after = 1;
    /* Unavailable: the thumbnail stays, retried after UI_COVER_RETRY_MS only. */
    large_mode = 1;
    large_frames_run(b, one, 1, 3);
    CHECK(ui_bridge_large_cover(b, 10005, COVER_KIND_CAROUSEL, &texture) == COVER_UNAVAILABLE && !texture, 2809);
    large_mode = 0; large_frames_run(b, one, 1, 10);
    CHECK(ui_bridge_large_cover(b, 10005, COVER_KIND_CAROUSEL, &texture) == COVER_UNAVAILABLE, 2810);
    clock_ms += UI_COVER_RETRY_MS; large_frames_run(b, one, 1, 10);
    CHECK(ui_bridge_large_cover(b, 10005, COVER_KIND_CAROUSEL, &texture) == COVER_READY, 2811);
    /* A buffer of the wrong size is refused (freed). A cover that never comes gives up after UI_LARGE_TIMEOUT_MS. */
    large_mode = 2; UiLargeWant odd[1] = {{10006, COVER_KIND_DETAIL, {0}}};
    large_frames_run(b, odd, 1, 6);
    CHECK(ui_bridge_large_cover(b, 10006, COVER_KIND_DETAIL, &texture) != COVER_READY, 2812);
    large_mode = 3; UiLargeWant slow[1] = {{10007, COVER_KIND_DETAIL, {0}}};
    large_frames_run(b, slow, 1, 3);
    CHECK(ui_bridge_large_cover(b, 10007, COVER_KIND_DETAIL, &texture) == COVER_LOADING, 2813);
    clock_ms += UI_LARGE_TIMEOUT_MS; large_frames_run(b, slow, 1, 1);
    CHECK(ui_bridge_large_cover(b, 10007, COVER_KIND_DETAIL, &texture) == COVER_UNAVAILABLE, 2814);
    /* Bounds: many details one after another stay within UI_LARGE_SLOTS and UI_LARGE_BYTES (LRU). */
    large_mode = 0;
    for (uint32_t i = 0; i < 20; ++i) { UiLargeWant d[1] = {{20000u + i, COVER_KIND_DETAIL, {0}}}; large_frames_run(b, d, 1, 6); }
    ui_bridge_cover_stats(b, &st);
    CHECK(st.large_used <= UI_LARGE_SLOTS && st.large_bytes <= UI_LARGE_BYTES && st.large_evictions > 0, 2815);
    CHECK(ui_bridge_large_cover(b, 20019, COVER_KIND_DETAIL, &texture) == COVER_READY, 2816);
    CHECK(ui_bridge_large_cover(b, 20000, COVER_KIND_DETAIL, &texture) == COVER_NONE, 2817);   /* the oldest went first */
    /* Six carousel cards + details + hero wanted at once all fit. */
    UiLargeWant all[8] = {{30000, COVER_KIND_DETAIL, {0}}, {30000, COVER_KIND_HERO, {0}}};
    for (unsigned i = 0; i < 6; ++i) all[2 + i] = (UiLargeWant){30001u + i, COVER_KIND_CAROUSEL, {0}};
    large_frames_run(b, all, 8, 60);
    int ready = 0;
    for (unsigned i = 0; i < 8; ++i) ready += ui_bridge_large_cover(b, all[i].appid, all[i].kind, &texture) == COVER_READY;
    CHECK(ready == 8, 2818);
    /* A download starts: the cap drops to UI_LARGE_BYTES_DOWNLOADING (covers nobody wants go first). */
    queue_count = 1; memset(&queue[0], 0, sizeof(queue[0])); queue[0].appid = 555; queue[0].active = 1; queue[0].state = UI_INSTALL_DOWNLOADING;
    (void)frame_sync(b, 0, 12, 0, 0);
    UiLargeWant two[2] = {{30000, COVER_KIND_DETAIL, {0}}, {30000, COVER_KIND_HERO, {0}}};
    large_frames_run(b, two, 2, 4);
    ui_bridge_cover_stats(b, &st);
    CHECK(st.large_bytes <= UI_LARGE_BYTES_DOWNLOADING && ui_bridge_large_cover(b, 30000, COVER_KIND_DETAIL, &texture) == COVER_READY &&
          ui_bridge_large_cover(b, 30000, COVER_KIND_HERO, &texture) == COVER_READY, 2820);
    queue_count = 0; (void)frame_sync(b, 0, 12, 0, 0);
    /* Account change (logout) drops every large cover. */
    net.auth_state = 0; memset(net.auth_steam_id, 0, sizeof(net.auth_steam_id));
    large_frames_run(b, all, 0, 1);
    ui_bridge_cover_stats(b, &st);
    CHECK(st.large_used == 0 && st.large_bytes == 0 && ui_bridge_large_cover(b, 30000, COVER_KIND_DETAIL, &texture) == COVER_NONE, 2819);
    /* 2026-10-28: covers are public images on the disk - still asked for while signed out (installed games keep theirs). */
    large_frames_run(b, all, 2, 10);
    CHECK(ui_bridge_large_cover(b, 30000, COVER_KIND_DETAIL, &texture) == COVER_READY, 2821);
    signed_in(); large_frames_run(b, all, 2, 10);   /* signed in again: fetched again, then freed by destroy */
    ui_bridge_destroy(b);
    printf("{\"large\":true}\n");
    return 0;
}
static int covers(void)
{
    /* Thumbnail slots follow the managed budget: the whole table with 512 MiB, 32 (MVP) with 64 MiB. */
    CHECK(ui_bridge_cover_slots() == UI_COVER_SLOTS, 109);
    (void)memory_set_limit(176u * 1024u * 1024u);
    CHECK(ui_bridge_cover_slots() == (unsigned)((UI_COVER_SLOTS_MIN * COVER_PIXELS * 4u + 112u * 1024u * 1024u / 7u * 2u) / (COVER_PIXELS * 4u)), 109);
    (void)memory_set_limit(APP_MEMORY_LIMIT_MIN);
    CHECK(ui_bridge_cover_slots() == UI_COVER_SLOTS_MIN, 109);
    UiBridgeOps o = ops();
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 110);
    signed_in();
    (void)frame_sync(b, 0, 12, 0, 0);
    uint32_t wanted[40];
    for (uint32_t i = 0; i < 40; ++i) wanted[i] = 10000u + i;
    /* One cover per frame (the image worker serves one AppID at a time). */
    for (int frame = 0; frame < 60; ++frame) { clock_ms += 16; ui_bridge_covers(b, &net, wanted, 40, clock_ms); }
    UiCoverStats st;
    ui_bridge_cover_stats(b, &st);
    CHECK(st.slots_used == UI_COVER_SLOTS_MIN && st.fetched >= UI_COVER_SLOTS_MIN && st.bytes == UI_COVER_SLOTS_MIN * COVER_PIXELS * 4u, 111);
    uint32_t texture = 0;
    CHECK(ui_bridge_cover(b, 10000, &texture) == COVER_READY && texture, 112);
    DlTexture t;
    CHECK(!ui_bridge_texture(b, texture, &t) && t.width == COVER_WIDTH && ((const uint32_t *)t.pixels)[0] == 10000u, 113);
    CHECK(ui_bridge_texture(b, 12345, &t) == -1, 114);
    /* Review: a wish list longer than the slots (prefetch pages at the 64 MiB budget) must not pin the wanted cover on an
     * entry no slot can hold (that starved the large-cover prefetch): once the first 32 are in, the wanted one is stored. */
    CHECK((!cover_wanted || ui_bridge_cover(b, cover_wanted, &texture) == COVER_READY) && ui_bridge_cover(b, 10035, &texture) == COVER_NONE, 1141);
    /* A new visible cover at the front takes the slot of the entry furthest down the list. */
    uint32_t shifted[40]; shifted[0] = 10070; for (uint32_t i = 1; i < 40; ++i) shifted[i] = 10000u + i - 1u;
    for (int frame = 0; frame < 4; ++frame) { clock_ms += 16; ui_bridge_covers(b, &net, shifted, 40, clock_ms); }
    CHECK(ui_bridge_cover(b, 10070, &texture) == COVER_READY && ui_bridge_cover(b, 10000, &texture) == COVER_READY &&
          ui_bridge_cover(b, 10031, &texture) == COVER_NONE && (!cover_wanted || ui_bridge_cover(b, cover_wanted, &texture) == COVER_READY), 1142);
    /* Focused cover first: a new list puts the new AppID at the front. */
    uint32_t focus[2] = {10050, 10001};
    clock_ms += 16; ui_bridge_covers(b, &net, focus, 2, clock_ms);
    CHECK(cover_wanted == 10050, 115);
    CHECK(ui_bridge_cover(b, 10050, &texture) == COVER_READY, 116);
    /* Limit while downloading: slots freed at once. */
    ui_bridge_cover_limit(b, 8);
    ui_bridge_cover_stats(b, &st);
    CHECK(st.slots_used == 8 && st.slots_limit == 8, 117);
    /* Unavailable covers are retried only after UI_COVER_RETRY_MS. */
    cover_unavailable = 1;
    uint32_t missing[1] = {10099};
    clock_ms += 16; ui_bridge_covers(b, &net, missing, 1, clock_ms);
    CHECK(ui_bridge_cover(b, 10099, &texture) == COVER_UNAVAILABLE && !texture, 118);
    cover_unavailable = 0;
    /* Account change drops every slot. */
    snprintf(net.auth_steam_id, sizeof(net.auth_steam_id), "76561190000000099");
    clock_ms += 16; ui_bridge_covers(b, &net, NULL, 0, clock_ms);
    ui_bridge_cover_stats(b, &st);
    CHECK(st.slots_used == 0 && ui_bridge_cover(b, 10000, &texture) == COVER_NONE, 119);
    ui_bridge_destroy(b);
    printf("{\"covers\":true,\"switches\":%u}\n", st.switches);
    return 0;
}

static int robustness(void)
{
    UiBridgeOps o = ops();
    o.catalog_window = NULL;
    errno = 0;
    CHECK(!ui_bridge_create(&o) && errno == EINVAL, 130);
    CHECK(!ui_bridge_create(NULL) && errno == EINVAL, 131);
    o = ops();
    o.favorites_read = NULL; o.favorites_write = NULL; o.storage_refresh = NULL; o.install_scan = NULL; o.profile_read = NULL;
    o.downloads = NULL; o.features = NULL; o.action = NULL; o.detail = NULL; o.catalog_lookup = NULL; o.catalog_find = NULL;
    o.catalog_filter = NULL; o.release = NULL; o.preferred_target = NULL;
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 132);
    signed_in();
    const UiModel *m = settle(b, 0, 12, 10003);
    CHECK(m->window_count == 12 && m->downloads_feature == UI_FEATURE_MISSING && m->install_feature == UI_FEATURE_MISSING, 133);
    UiIntent in = {UI_INTENT_PLAY, 10003, 0};
    CHECK(ui_bridge_intent(b, &in, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_UNAVAILABLE, 134);
    ui_bridge_sync(NULL, &net, NULL, 0); ui_bridge_sync(b, NULL, NULL, 0); ui_bridge_sync(b, &net, NULL, clock_ms);
    CHECK(ui_bridge_model(NULL) == NULL && ui_bridge_find(NULL, 1) == -1 && ui_bridge_jump(NULL, 3, 1, 1) == 3, 135);
    ui_bridge_destroy(b);
    ui_bridge_destroy(NULL);
    /* Memory failures while creating: with the budget nearly exhausted every
     * allocation point fails cleanly (NULL + ENOMEM, nothing leaked). */
    MemoryStats base;
    memory_stats(&base);
    unsigned failures = 0, successes = 0;
    for (size_t left = 0; left <= 1024u * 1024u; left += 16u * 1024u) {
        void *pressure = memory_alloc(APP_MEMORY_LIMIT - (size_t)base.current - left - 4096u);
        CHECK(pressure, 136);
        o = ops();
        errno = 0;
        b = ui_bridge_create(&o);
        if (!b) { CHECK(errno == ENOMEM, 137); ++failures; }
        else { ++successes; (void)frame_sync(b, 0, 12, 0, 0); ui_bridge_destroy(b); }
        memory_free(pressure);
        MemoryStats now;
        memory_stats(&now);
        CHECK(now.current == base.current, 138);
    }
    CHECK(failures && successes, 139);
    printf("{\"robust\":true,\"oom_failures\":%u,\"oom_successes\":%u}\n", failures, successes);
    return 0;
}

/* ====================== WP-J2 scenarios ====================== */
static uint32_t get_u32(const unsigned char *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
/* docs/I18N.md: "Język aplikacji" applies at once (before ui-prefs.bin is even loaded), the model's generation changes,
 * ui-lang.txt is written by the worker; a failed write is a notice; a bad choice is refused. */
static int app_language(void)
{
    i18n_reset_for_test(); i18n_set_system(1);
    targets(); installed_count = 0; prefs_present = 0; lang_writes = 0; lang_file[0] = 0;
    UiBridgeOps o = ops();
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 300);
    signed_in();
    const UiModel *m = settle(b, 0, 12, 0);
    uint32_t g = m->i18n_generation;
    UiIntent in = {UI_INTENT_PREF_APP_LANGUAGE, 0, 2};
    CHECK(!ui_bridge_intent(b, &in, clock_ms) && !strcmp(i18n_language(), "en") && !strcmp(i18n_preference(), "en"), 301);
    m = settle(b, 0, 12, 0);
    CHECK(m->i18n_generation != g && lang_writes == 1 && !strcmp(lang_file, "en\n"), 302);
    in.value = 0; CHECK(!ui_bridge_intent(b, &in, clock_ms) && !strcmp(i18n_preference(), "auto") && !strcmp(i18n_language(), "en"), 303);
    m = settle(b, 0, 12, 0);
    CHECK(lang_writes == 2 && !strcmp(lang_file, "auto\n"), 304);
    in.value = 3; CHECK(ui_bridge_intent(b, &in, clock_ms) == -1 && errno == EINVAL && !strcmp(i18n_preference(), "auto"), 305);
    lang_write_fail = 1; in.value = 1;
    CHECK(!ui_bridge_intent(b, &in, clock_ms) && !strcmp(i18n_language(), "pl"), 306);   /* shown at once even if not saved */
    for (int i = 0; i < 100 && ui_bridge_model(b)->notice != UI_NOTICE_SETTINGS_FAILED; ++i) { (void)frame_sync(b, 0, 12, 0, 0); usleep(2000); }
    CHECK(lang_writes == 3 && ui_bridge_model(b)->notice == UI_NOTICE_SETTINGS_FAILED, 307);
    lang_write_fail = 0;
    ui_bridge_destroy(b);
    i18n_reset_for_test();
    printf("{\"app_language\":true}\n");
    return 0;
}
static int prefs(void)
{
    UiPrefs in = {STORAGE_ID_USB(1), UI_RENDERER_CPU, UI_TILES_AFTER_INSTALL, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, out;
    perf_present = 0;
    unsigned char data[UI_PREFS_FILE_SIZE];
    CHECK(!ui_prefs_encode(&in, data) && !memcmp(data, UI_PREFS_MAGIC, 8), 200);
    CHECK(!ui_prefs_decode(data, sizeof(data), &out) && out.default_target == STORAGE_ID_USB(1) && out.renderer == UI_RENDERER_CPU &&
          out.tiles == UI_TILES_AFTER_INSTALL && out.state == UI_PREFS_LOADED, 201);
    data[12] ^= 1; CHECK(ui_prefs_decode(data, sizeof(data), &out) && errno == EINVAL, 202); data[12] ^= 1;
    data[8] = 8; CHECK(ui_prefs_decode(data, sizeof(data), &out) && errno == ENOTSUP, 203); data[8] = 1;
    /* wave 4: version 1 while the game language is automatic, version 2 with a language (byte 18) */
    CHECK(get_u32(data + 8) == 1 && data[18] == 0, 221);
    UiPrefs lang = in; lang.language = 5;
    CHECK(!ui_prefs_encode(&lang, data) && get_u32(data + 8) == 2 && data[18] == 5, 222);
    CHECK(!ui_prefs_decode(data, sizeof(data), &out) && out.language == 5 && out.renderer == UI_RENDERER_CPU, 223);
    data[18] = (unsigned char)UI_LANGUAGE_CHOICES; CHECK(ui_prefs_decode(data, sizeof(data), &out) && errno == EINVAL, 224);
    lang.language = (uint8_t)UI_LANGUAGE_CHOICES; CHECK(ui_prefs_encode(&lang, data) && errno == EINVAL, 225);
    {   /* a version-1 file with a non-zero byte 18 (valid CRC) is corrupt */
        lang.language = 5; CHECK(!ui_prefs_encode(&lang, data), 226);
        data[8] = 1; uint32_t c = 0xffffffffu;
        for (int i = 0; i < 20; ++i) { c ^= data[i]; for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u))); }
        c = ~c; data[20] = (unsigned char)c; data[21] = (unsigned char)(c >> 8); data[22] = (unsigned char)(c >> 16); data[23] = (unsigned char)(c >> 24);
        CHECK(ui_prefs_decode(data, sizeof(data), &out) && errno == EINVAL, 227);
    }
    {   /* 2026-10-29: version 4 only with "Okładki SteamGridDB dla GOG i Epic" on (byte 19 bit 1, beside the sync bit) */
        UiPrefs auto_on = in; auto_on.sgdb_covers = 1;
        CHECK(!ui_prefs_encode(&auto_on, data) && get_u32(data + 8) == 4 && data[19] == 2, 260);
        CHECK(!ui_prefs_decode(data, sizeof(data), &out) && out.sgdb_covers == 1 && !out.sync_start, 261);
        auto_on.sync_start = 1; CHECK(!ui_prefs_encode(&auto_on, data) && get_u32(data + 8) == 4 && data[19] == 3, 262);
        CHECK(!ui_prefs_decode(data, sizeof(data), &out) && out.sgdb_covers == 1 && out.sync_start == 1, 263);
        UiPrefs sync_only = in; sync_only.sync_start = 1;
        CHECK(!ui_prefs_encode(&sync_only, data) && get_u32(data + 8) == 3 && !ui_prefs_decode(data, sizeof(data), &out) && !out.sgdb_covers, 264);
        auto_on.sgdb_covers = 2; CHECK(ui_prefs_encode(&auto_on, data) && errno == EINVAL, 265);
        /* byte 19 above 3 in v4, or bit 1 in a v3 file (valid CRC): corrupt */
        for (int v = 3; v <= 4; ++v) {
            CHECK(!ui_prefs_encode(&in, data), 266);
            data[8] = (unsigned char)v; data[19] = v == 4 ? 4 : 2; uint32_t c = 0xffffffffu;
            for (int i = 0; i < 20; ++i) { c ^= data[i]; for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u))); }
            c = ~c; data[20] = (unsigned char)c; data[21] = (unsigned char)(c >> 8); data[22] = (unsigned char)(c >> 16); data[23] = (unsigned char)(c >> 24);
            CHECK(ui_prefs_decode(data, sizeof(data), &out) && errno == EINVAL, 267);
        }
    }
    {   /* 2026-10-30: version 5 only with "Pokaż zakładkę DLC i inne" on (byte 19 bit 2); older files load with the tab hidden */
        UiPrefs dlc = in; dlc.show_dlc_tab = 1;
        CHECK(!ui_prefs_encode(&dlc, data) && get_u32(data + 8) == 5 && data[19] == 4, 2830);
        CHECK(!ui_prefs_decode(data, sizeof(data), &out) && out.show_dlc_tab == 1 && !out.sgdb_covers && !out.sync_start, 2831);
        dlc.sgdb_covers = dlc.sync_start = 1; CHECK(!ui_prefs_encode(&dlc, data) && get_u32(data + 8) == 5 && data[19] == 7, 2832);
        CHECK(!ui_prefs_decode(data, sizeof(data), &out) && out.show_dlc_tab == 1 && out.sgdb_covers == 1 && out.sync_start == 1, 2833);
        UiPrefs v4 = in; v4.sgdb_covers = 1;
        CHECK(!ui_prefs_encode(&v4, data) && get_u32(data + 8) == 4 && !ui_prefs_decode(data, sizeof(data), &out) && !out.show_dlc_tab, 2834);
        dlc.show_dlc_tab = 2; CHECK(ui_prefs_encode(&dlc, data) && errno == EINVAL, 2835);
        /* bit 2 in a v4 file, or byte 19 above 7 in v5 (valid CRC): corrupt */
        for (int v = 4; v <= 5; ++v) {
            CHECK(!ui_prefs_encode(&in, data), 2836);
            data[8] = (unsigned char)v; data[19] = v == 5 ? 8 : 4; uint32_t c = 0xffffffffu;
            for (int i = 0; i < 20; ++i) { c ^= data[i]; for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u))); }
            c = ~c; data[20] = (unsigned char)c; data[21] = (unsigned char)(c >> 8); data[22] = (unsigned char)(c >> 16); data[23] = (unsigned char)(c >> 24);
            CHECK(ui_prefs_decode(data, sizeof(data), &out) && errno == EINVAL, 2837);
        }
    }
    {   /* 2026-11-02 (docs/UI_SOUNDS.md): version 6 only with "Dźwięki interfejsu" off (byte 19 bit 3); older files: sounds on */
        UiPrefs quiet = in; quiet.sounds_off = 1;
        CHECK(!ui_prefs_encode(&quiet, data) && get_u32(data + 8) == 6 && data[19] == 8, 2850);
        CHECK(!ui_prefs_decode(data, sizeof(data), &out) && out.sounds_off == 1 && !out.show_dlc_tab && !out.sgdb_covers, 2851);
        quiet.show_dlc_tab = quiet.sgdb_covers = quiet.sync_start = 1;
        CHECK(!ui_prefs_encode(&quiet, data) && get_u32(data + 8) == 6 && data[19] == 15, 2852);
        CHECK(!ui_prefs_decode(data, sizeof(data), &out) && out.sounds_off == 1 && out.show_dlc_tab == 1 && out.sync_start == 1, 2853);
        UiPrefs v5 = in; v5.show_dlc_tab = 1;
        CHECK(!ui_prefs_encode(&v5, data) && get_u32(data + 8) == 5 && !ui_prefs_decode(data, sizeof(data), &out) && !out.sounds_off, 2854);
        quiet.sounds_off = 2; CHECK(ui_prefs_encode(&quiet, data) && errno == EINVAL, 2855);
        /* byte 19 above 15 in v6 (valid CRC): corrupt */
        CHECK(!ui_prefs_encode(&in, data), 2856);
        data[8] = 6; data[19] = 16; uint32_t c = 0xffffffffu;
        for (int i = 0; i < 20; ++i) { c ^= data[i]; for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u))); }
        c = ~c; data[20] = (unsigned char)c; data[21] = (unsigned char)(c >> 8); data[22] = (unsigned char)(c >> 16); data[23] = (unsigned char)(c >> 24);
        CHECK(ui_prefs_decode(data, sizeof(data), &out) && errno == EINVAL, 2857);
    }
    {   /* 1.4.8: a file of 1.4.0-1.4.7 with "Kanał testowy" on (version 7, byte 19 bit 4) loads with its other settings; never written again */
        UiPrefs old = in; old.sounds_off = old.show_dlc_tab = 1;
        CHECK(!ui_prefs_encode(&old, data) && get_u32(data + 8) == 6 && data[19] == 12, 2860);
        data[8] = 7; data[19] |= 16; uint32_t crc = 0xffffffffu;
        for (int i = 0; i < 20; ++i) { crc ^= data[i]; for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u))); }
        crc = ~crc; data[20] = (unsigned char)crc; data[21] = (unsigned char)(crc >> 8); data[22] = (unsigned char)(crc >> 16); data[23] = (unsigned char)(crc >> 24);
        CHECK(!ui_prefs_decode(data, sizeof(data), &out) && out.sounds_off == 1 && out.show_dlc_tab == 1, 2861);
        CHECK(!ui_prefs_encode(&out, data) && get_u32(data + 8) == 6 && data[19] == 12, 2862);
        /* bit 4 in a v6 file, or byte 19 above 31 in v7 (valid CRC): corrupt */
        for (int v = 6; v <= 7; ++v) {
            CHECK(!ui_prefs_encode(&in, data), 2865);
            data[8] = (unsigned char)v; data[19] = v == 7 ? 32 : 16; uint32_t c = 0xffffffffu;
            for (int i = 0; i < 20; ++i) { c ^= data[i]; for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u))); }
            c = ~c; data[20] = (unsigned char)c; data[21] = (unsigned char)(c >> 8); data[22] = (unsigned char)(c >> 16); data[23] = (unsigned char)(c >> 24);
            CHECK(ui_prefs_decode(data, sizeof(data), &out) && errno == EINVAL, 2866);
        }
    }
    {   /* runtime .37 (docs/PERF_OVERLAY.md): the frame limit and the overlay never in ui-prefs.bin (still version 1-7, which the previous
         * app reads) but in ui-perf.bin; decoding it sets only those three */
        UiPrefs perf = in; perf.fps_limit = UI_FPS_LIMIT_40; perf.hud_corner = UI_HUD_BOTTOM_RIGHT; perf.hud_small = 1;
        CHECK(!ui_prefs_encode(&perf, data) && get_u32(data + 8) == 1 && data[16] == UI_RENDERER_CPU && data[17] == UI_TILES_AFTER_INSTALL, 2870);
        CHECK(!ui_prefs_decode(data, sizeof(data), &out) && !out.fps_limit && !out.hud_corner && !out.hud_small, 2871);
        CHECK(!ui_prefs_perf_encode(&perf, data) && !memcmp(data, UI_PREFS_PERF_MAGIC, 8) && get_u32(data + 8) == 1 && data[12] == UI_FPS_LIMIT_40 &&
              data[13] == UI_HUD_BOTTOM_RIGHT && data[14] == 1 && !data[15] && !data[19], 2872);
        UiPrefs onto = in; onto.language = 3;
        CHECK(!ui_prefs_perf_decode(data, sizeof(data), &onto) && onto.fps_limit == UI_FPS_LIMIT_40 && onto.hud_corner == UI_HUD_BOTTOM_RIGHT &&
              onto.hud_small == 1 && onto.language == 3 && onto.renderer == UI_RENDERER_CPU, 2873);
        UiPrefs keep = in;
        unsigned char bad[UI_PREFS_FILE_SIZE];
        for (int k = 0; k < 7; ++k) {   /* corrupt, newer, short, foreign: refused, nothing set */
            memcpy(bad, data, sizeof(bad));
            size_t n = sizeof(bad);
            if (k == 0) bad[12] = UI_FPS_LIMIT_PREF_COUNT; else if (k == 1) bad[13] = UI_HUD_PREF_COUNT; else if (k == 2) bad[14] = 2;
            else if (k == 3) bad[17] = 1; else if (k == 4) bad[8] = 3; else if (k == 5) n = 23; else memcpy(bad, UI_PREFS_MAGIC, 8);
            if (k <= 4) {   /* a valid CRC: the field itself is refused */
                uint32_t c = 0xffffffffu;
                for (int i = 0; i < 20; ++i) { c ^= bad[i]; for (int t = 0; t < 8; ++t) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u))); }
                c = ~c; bad[20] = (unsigned char)c; bad[21] = (unsigned char)(c >> 8); bad[22] = (unsigned char)(c >> 16); bad[23] = (unsigned char)(c >> 24);
            }
            CHECK(ui_prefs_perf_decode(bad, n, &keep) && errno == (k == 4 ? ENOTSUP : EINVAL) && !keep.fps_limit && !keep.hud_corner && !keep.hud_small, 2874);
        }
        bad[0] = 0; memcpy(bad, data, sizeof(bad)); bad[20] ^= 1; CHECK(ui_prefs_perf_decode(bad, sizeof(bad), &keep) && errno == EINVAL, 2878);
        perf.fps_limit = UI_FPS_LIMIT_PREF_COUNT; CHECK(ui_prefs_perf_encode(&perf, data) && errno == EINVAL, 2875);
        perf.fps_limit = 0; perf.hud_corner = UI_HUD_PREF_COUNT; CHECK(ui_prefs_perf_encode(&perf, data) && errno == EINVAL, 2876);
        perf.hud_corner = 0; perf.hud_small = 2; CHECK(ui_prefs_perf_encode(&perf, data) && errno == EINVAL, 2877);
        /* 1.4.3 UX round: version 2 only with "Zapisy w chmurze" off or "Klawisze po Create + trójkąt" set (bytes 15, 16); a v1 file
         * reads them as their defaults; ui-prefs.bin stays as it was (the previous app reads it unchanged) */
        perf.hud_small = 1; perf.cloud_off = 1; perf.switch_keys = 2;
        CHECK(!ui_prefs_perf_encode(&perf, data) && get_u32(data + 8) == 2 && data[15] == 1 && data[16] == 2 && !data[17], 2880);
        UiPrefs v2 = in; CHECK(!ui_prefs_perf_decode(data, sizeof(data), &v2) && v2.cloud_off == 1 && v2.switch_keys == 2 && v2.hud_small == 1 &&
                               v2.fps_limit == 0 && v2.renderer == UI_RENDERER_CPU, 2881);
        unsigned char main_file[UI_PREFS_FILE_SIZE]; CHECK(!ui_prefs_encode(&perf, main_file) && get_u32(main_file + 8) == 1 && !main_file[19], 2882);
        perf.cloud_off = 0; perf.switch_keys = 0; CHECK(!ui_prefs_perf_encode(&perf, data) && get_u32(data + 8) == 1 && !data[15] && !data[16], 2883);
        UiPrefs v1 = in; v1.cloud_off = 1; v1.switch_keys = 1;
        CHECK(!ui_prefs_perf_decode(data, sizeof(data), &v1) && !v1.cloud_off && !v1.switch_keys, 2884);   /* v1: the defaults */
        for (int k = 0; k < 5; ++k) {   /* v2 with a bad value, v1 with a v2 byte, version 3: refused, nothing set */
            perf.cloud_off = 1; perf.switch_keys = 1; (void)ui_prefs_perf_encode(&perf, data);
            if (k == 0) data[15] = 2; else if (k == 1) data[16] = 3; else if (k == 2) data[17] = 1; else if (k == 3) data[8] = 1; else data[8] = 3;
            uint32_t c = 0xffffffffu;
            for (int i = 0; i < 20; ++i) { c ^= data[i]; for (int t = 0; t < 8; ++t) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u))); }
            c = ~c; data[20] = (unsigned char)c; data[21] = (unsigned char)(c >> 8); data[22] = (unsigned char)(c >> 16); data[23] = (unsigned char)(c >> 24);
            UiPrefs keep2 = in; CHECK(ui_prefs_perf_decode(data, sizeof(data), &keep2) && errno == (k == 4 ? ENOTSUP : EINVAL) && !keep2.cloud_off && !keep2.hud_small, 2885);
        }
        perf.cloud_off = 2; CHECK(ui_prefs_perf_encode(&perf, data) && errno == EINVAL, 2886);
        perf.cloud_off = 0; perf.switch_keys = UI_SWITCH_KEYS_COUNT; CHECK(ui_prefs_perf_encode(&perf, data) && errno == EINVAL, 2887);
        /* 1.4.4: "Wyjście 120 Hz" never touches ui-perf.bin (1.4.3 reads every file 1.4.4 writes: still version 1/2, byte 17 zero);
         * ui-hz.bin holds it alone - decoding sets only refresh_120; corrupt, newer, short or foreign: refused, nothing set */
        perf.switch_keys = 0; perf.cloud_off = 1; perf.refresh_120 = 1;
        CHECK(!ui_prefs_perf_encode(&perf, data) && get_u32(data + 8) == 2 && !data[17], 2888);
        UiPrefs v3 = in; CHECK(!ui_prefs_perf_decode(data, sizeof(data), &v3) && !v3.refresh_120, 2889);
        CHECK(!ui_prefs_hz_encode(&perf, data) && !memcmp(data, UI_PREFS_HZ_MAGIC, 8) && get_u32(data + 8) == 1 && data[12] == 1 && !data[13] && !data[19], 2890);
        v3 = in; v3.fps_limit = UI_FPS_LIMIT_30;
        CHECK(!ui_prefs_hz_decode(data, sizeof(data), &v3) && v3.refresh_120 == 1 && v3.fps_limit == UI_FPS_LIMIT_30 && v3.renderer == UI_RENDERER_CPU && !v3.cloud_off, 2891);
        CHECK(ui_prefs_perf_decode(data, sizeof(data), &v3) && errno == EINVAL, 2892);   /* not a ui-perf.bin */
        perf.refresh_120 = 0; CHECK(!ui_prefs_hz_encode(&perf, data) && data[12] == 0, 2893);
        for (int k = 0; k < 6; ++k) {
            perf.refresh_120 = 1; (void)ui_prefs_hz_encode(&perf, data);
            size_t n = sizeof(data);
            if (k == 0) data[12] = 2; else if (k == 1) data[13] = 1; else if (k == 2) data[8] = 2; else if (k == 3) data[8] = 0; else if (k == 4) n = 23; else data[0] = 'X';
            if (k <= 3) {
                uint32_t c = 0xffffffffu;
                for (int i = 0; i < 20; ++i) { c ^= data[i]; for (int t = 0; t < 8; ++t) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u))); }
                c = ~c; data[20] = (unsigned char)c; data[21] = (unsigned char)(c >> 8); data[22] = (unsigned char)(c >> 16); data[23] = (unsigned char)(c >> 24);
            }
            UiPrefs keep3 = in; CHECK(ui_prefs_hz_decode(data, n, &keep3) && errno == (k == 2 ? ENOTSUP : EINVAL) && !keep3.refresh_120, 2894);
        }
        perf.refresh_120 = 1; (void)ui_prefs_hz_encode(&perf, data); data[20] ^= 1;
        { UiPrefs keep4 = in; CHECK(ui_prefs_hz_decode(data, sizeof(data), &keep4) && errno == EINVAL && !keep4.refresh_120, 2896); }
    }
    {   /* item 7: version 3 only with "Synchronizuj biblioteki przy starcie" on (byte 19); v1/v2 files load with it off */
        UiPrefs sync = in; sync.sync_start = 1;
        CHECK(!ui_prefs_encode(&sync, data) && get_u32(data + 8) == 3 && data[19] == 1, 229);
        CHECK(!ui_prefs_decode(data, sizeof(data), &out) && out.sync_start == 1 && out.default_target == STORAGE_ID_USB(1), 230);
        CHECK(!ui_prefs_encode(&in, data) && get_u32(data + 8) == 1 && !data[19], 231);
        CHECK(!ui_prefs_decode(data, sizeof(data), &out) && out.sync_start == 0, 232);
        sync.sync_start = 2; CHECK(ui_prefs_encode(&sync, data) && errno == EINVAL, 233);
        /* byte 19 set in a v1/v2 file, or > 1 in v3 (valid CRC): corrupt */
        for (int v = 1; v <= 3; ++v) {
            CHECK(!ui_prefs_encode(&in, data), 234);
            data[8] = (unsigned char)v; data[19] = v == 3 ? 2 : 1; uint32_t c = 0xffffffffu;
            for (int i = 0; i < 20; ++i) { c ^= data[i]; for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u))); }
            c = ~c; data[20] = (unsigned char)c; data[21] = (unsigned char)(c >> 8); data[22] = (unsigned char)(c >> 16); data[23] = (unsigned char)(c >> 24);
            CHECK(ui_prefs_decode(data, sizeof(data), &out) && errno == EINVAL, 235);
        }
    }
    CHECK(!ui_prefs_encode(&in, data), 228);
    CHECK(ui_prefs_decode(data, sizeof(data) - 1, &out) && errno == EINVAL, 204);
    in.renderer = 7; CHECK(ui_prefs_encode(&in, data) && errno == EINVAL, 205);
    /* absent file: defaults, loaded; changes are saved and survive a restart */
    targets(); installed_count = 0; prefs_present = 0; prefs_writes = 0;
    UiBridgeOps o = ops();
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 206);
    signed_in();
    const UiModel *m = settle(b, 0, 12, 0);
    CHECK(m->prefs.state == UI_PREFS_LOADED && !m->prefs.default_target && m->prefs.renderer == UI_RENDERER_AUTO, 207);
    CHECK(m->default_target == STORAGE_ID_USB(0), 208);                         /* ops->preferred_target */
    UiIntent t = {UI_INTENT_DEFAULT_TARGET, 0, STORAGE_ID_INTERNAL};
    CHECK(!ui_bridge_intent(b, &t, clock_ms), 209);
    m = settle(b, 0, 12, 0);
    CHECK(m->prefs.default_target == STORAGE_ID_INTERNAL && m->default_target == STORAGE_ID_INTERNAL && prefs_writes == 1, 210);
    t.value = STORAGE_ID_USB(1);                                               /* read-only drive */
    CHECK(ui_bridge_intent(b, &t, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_NO_TARGET && prefs_writes == 1, 211);
    t.kind = UI_INTENT_PREF_RENDERER; t.value = UI_RENDERER_CPU;
    CHECK(!ui_bridge_intent(b, &t, clock_ms), 212);
    m = settle(b, 0, 12, 0);
    CHECK(m->prefs.renderer == UI_RENDERER_CPU && prefs_writes == 2, 213);
    t.value = 9; CHECK(ui_bridge_intent(b, &t, clock_ms) == -1 && errno == EINVAL, 214);
    t.kind = UI_INTENT_PREF_TILES; t.value = UI_TILES_AFTER_INSTALL;
    prefs_write_fail = 1; CHECK(!ui_bridge_intent(b, &t, clock_ms), 215);
    for (int i = 0; i < 100 && ui_bridge_model(b)->notice != UI_NOTICE_SETTINGS_FAILED; ++i) { (void)frame_sync(b, 0, 12, 0, 0); usleep(2000); }
    CHECK(ui_bridge_model(b)->notice == UI_NOTICE_SETTINGS_FAILED, 216);
    prefs_write_fail = 0;
    ui_bridge_set_renderer(b, 1, 1);
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->renderer_backend == 1 && m->gpu_build == 1, 217);
    ui_bridge_destroy(b);
    /* restart: the saved file is read back (the failed save left the previous file) */
    CHECK(prefs_present && !ui_prefs_decode(prefs_data, prefs_size, &out) && out.default_target == STORAGE_ID_INTERNAL &&
          out.renderer == UI_RENDERER_CPU && out.tiles == UI_TILES_NEVER, 218);
    b = ui_bridge_create(&o);
    m = settle(b, 0, 12, 0);
    CHECK(m->prefs.state == UI_PREFS_LOADED && m->prefs.default_target == STORAGE_ID_INTERNAL && m->renderer_backend == -1, 219);
    /* item 7: "Synchronizuj biblioteki przy starcie" saved (v3) and read back; an invalid value is refused */
    CHECK(!m->prefs.sync_start, 236);
    t.kind = UI_INTENT_PREF_SYNC; t.value = 2; CHECK(ui_bridge_intent(b, &t, clock_ms) == -1 && errno == EINVAL, 237);
    t.value = 1; CHECK(!ui_bridge_intent(b, &t, clock_ms), 238);
    m = settle(b, 0, 12, 0);
    CHECK(m->prefs.sync_start == 1 && prefs_present && get_u32(prefs_data + 8) == 3 && prefs_data[19] == 1, 239);
    ui_bridge_destroy(b);
    b = ui_bridge_create(&o);
    m = settle(b, 0, 12, 0);
    CHECK(m->prefs.state == UI_PREFS_LOADED && m->prefs.sync_start == 1 && m->prefs.default_target == STORAGE_ID_INTERNAL, 240);
    ui_bridge_destroy(b);
    /* newer file: read-only, never overwritten */
    prefs_data[8] = 8; prefs_writes = 0;   /* v4 "Okładki SteamGridDB dla GOG i Epic" (2026-10-29), v5 "Pokaż zakładkę DLC i inne", v6 sounds, v7 test channel */
    b = ui_bridge_create(&o);
    m = settle(b, 0, 12, 0);
    t.kind = UI_INTENT_PREF_TILES; t.value = UI_TILES_AFTER_INSTALL;
    CHECK(m->prefs.state == UI_PREFS_READONLY && ui_bridge_intent(b, &t, clock_ms) == 1 && prefs_writes == 0 &&
          ui_bridge_model(b)->notice == UI_NOTICE_SETTINGS_FAILED, 220);
    ui_bridge_destroy(b);
    prefs_present = 0;
    printf("{\"prefs\":true}\n");
    return 0;
}
/* ====================== wave 4 ====================== */
static int wave4(void)
{
    targets(); prefs_present = 0; prefs_writes = 0; detail_size = 0;
    memset(installed, 0, sizeof(installed)); installed_count = 0;
    UiBridgeOps o = ops();
    o.install_table = fake_table; o.language = fake_language; o.launch_cleanup = fake_cleanup; o.perf = fake_perf; perf_calls = 0;
    o.cover_light = fake_cover_light; light_calls = 0;
    table_ready = 0; table_calls = table_copies = 0; atomic_store(&scan_calls, 0); language_calls = 0;
    atomic_store(&cleanup_calls, 0); atomic_store(&cleanup_not_ready, 2);
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 400);
    signed_in();
    const UiModel *m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->tab_counts[UI_TAB_INSTALLED] == UI_UNKNOWN && table_calls == 1, 401);   /* no table yet: unknown, not 0 */
    /* upkeep: retried while not ready, UI_CLEANUP_RETRY_MS apart, then never again */
    for (int i = 0; i < 3; ++i) { usleep(30000); m = frame_sync(b, 0, 12, 0, 0); }
    CHECK(atomic_load(&cleanup_calls) == 1, 404);
    for (int k = 2; k <= 3; ++k) {
        clock_ms += UI_CLEANUP_RETRY_MS;
        for (int i = 0; i < 3; ++i) { m = frame_sync(b, 0, 12, 0, 0); usleep(30000); }
        CHECK(atomic_load(&cleanup_calls) == k, 405);
    }
    m = settle(b, 0, 12, 0);
    /* the drive scan is never used for installs when the table exists */
    CHECK(atomic_load(&scan_calls) == 0 && m->storage_ready && m->tab_counts[UI_TAB_INSTALLED] == UI_UNKNOWN, 402);
    /* preferences absent: automatic language applied once */
    CHECK(language_calls == 1 && !strcmp(language_seen, "(auto)") && !strcmp(m->language_label, "Automatycznie (angielski)"), 403);
    /* docs/I18N.md: the row follows the app language at the next sync; the language names are made again */
    CHECK(!i18n_set_language("en"), 407); m = frame_sync(b, 0, 12, 0, 0);
    CHECK(!strncmp(m->language_label, "Automatic (", 11) && m->i18n_generation == i18n_generation() && language_calls == 1, 407);
    CHECK(!i18n_set_language("pl"), 407); m = frame_sync(b, 0, 12, 0, 0); CHECK(!strcmp(m->language_label, "Automatycznie (angielski)"), 407);
    clock_ms += 10u * UI_CLEANUP_RETRY_MS; m = settle(b, 0, 12, 0);
    CHECK(atomic_load(&cleanup_calls) == 3, 406);
    /* the table arrives: installed tab + damaged record, copied only when its revision changes */
    installed[0].appid = 10002; installed[0].target_id = STORAGE_ID_INTERNAL; installed[0].state = INSTALL_INSTALLED; installed[0].updated_utc = 9;
    installed[1].appid = 10005; installed[1].target_id = STORAGE_ID_USB(0); installed[1].record = -1;
    installed_count = 2; table_ready = 1; ++table_rev;
    m = frame_sync(b, 0, 12, 0, 0); m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->tab_counts[UI_TAB_INSTALLED] == 2 && table_copies == 1, 407);
    UiIntent tab = {UI_INTENT_TAB, 0, UI_TAB_INSTALLED};
    CHECK(!ui_bridge_intent(b, &tab, clock_ms), 408);
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->total == 2 && m->window[0].appid == 10002 && m->window[0].install == UI_INSTALL_INSTALLED &&
          m->window[1].appid == 10005 && m->window[1].install == UI_INSTALL_BROKEN, 409);
    installed[2].appid = 10007; installed[2].target_id = STORAGE_ID_INTERNAL; installed[2].state = INSTALL_INSTALLED;
    installed_count = 3; ++table_rev;
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->total == 3 && table_copies == 2 && m->tab_counts[UI_TAB_INSTALLED] == 3, 410);
    /* 1.4.3 review: a game with a damaged record on one drive and a valid install on another shows the valid install - the
     * download manager's rule (installed_locked: details, launch), not simply the first record of the table */
    installed[3].appid = 10005; installed[3].target_id = STORAGE_ID_INTERNAL; installed[3].state = INSTALL_INSTALLED;
    installed_count = 4; ++table_rev;
    m = frame_sync(b, 0, 12, 0, 0);
    { int seen = 0; for (unsigned i = 0; i < m->window_count; ++i) if (m->window[i].appid == 10005) seen = m->window[i].install == UI_INSTALL_INSTALLED ? 1 : -1;
      CHECK(seen == 1, 4100); }
    memset(&installed[3], 0, sizeof(installed[3])); installed_count = 3; ++table_rev;
    m = frame_sync(b, 0, 12, 0, 0);
    tab.value = UI_TAB_ALL; (void)ui_bridge_intent(b, &tab, clock_ms);
    /* install size that never arrives */
    m = frame_sync(b, 0, 12, 10003, 0);
    CHECK(m->detail.size_pending && !m->detail.size_unknown, 411);
    clock_ms += UI_SIZE_TIMEOUT_MS - 100; m = frame_sync(b, 0, 12, 10003, 0);
    CHECK(m->detail.size_pending && !m->detail.size_unknown, 412);
    clock_ms += 100; m = frame_sync(b, 0, 12, 10003, 0);
    CHECK(!m->detail.size_pending && m->detail.size_unknown, 413);
    m = frame_sync(b, 0, 12, 10004, 0);                                      /* another game: its own wait */
    CHECK(m->detail.size_pending && !m->detail.size_unknown, 414);
    detail_size = 4096; m = frame_sync(b, 0, 12, 10004, 0);
    CHECK(!m->detail.size_pending && !m->detail.size_unknown && m->detail.required_bytes == 4096, 415);
    detail_size = 0;
    /* the game language preference: applied at once, saved as version 2, read back after a restart */
    UiIntent lang = {UI_INTENT_PREF_LANGUAGE, 0, 1};
    CHECK(!ui_bridge_intent(b, &lang, clock_ms) && language_calls == 2 && !strcmp(language_seen, "polish") &&
          !strcmp(ui_bridge_model(b)->language_label, "polski") && ui_bridge_model(b)->prefs.language == 1, 416);
    m = settle(b, 0, 12, 0);
    CHECK(prefs_writes == 1 && prefs_data[8] == 2 && prefs_data[18] == 1 && language_calls == 2, 417);
    lang.value = UI_LANGUAGE_CHOICES; CHECK(ui_bridge_intent(b, &lang, clock_ms) == -1 && errno == EINVAL, 418);
    ui_bridge_destroy(b);
    language_calls = 0; perf_calls = 0;
    b = ui_bridge_create(&o);
    m = settle(b, 0, 12, 0);
    CHECK(language_calls == 1 && !strcmp(language_seen, "polish") && m->prefs.language == 1, 419);
    lang.value = 0; CHECK(!ui_bridge_intent(b, &lang, clock_ms) && !strcmp(language_seen, "(auto)"), 420);
    m = settle(b, 0, 12, 0);
    CHECK(prefs_data[8] == 1 && prefs_data[18] == 0, 421);                   /* automatic: older builds read the file again */
    /* runtime .37 (docs/PERF_OVERLAY.md): Ustawienia's frame limit and overlay corner/size reach the launches (ops.perf) once the
     * preferences are known and on every change, saved in ui-perf.bin alone - ui-prefs.bin stays the file the previous app reads */
    CHECK(perf_calls == 1 && perf_seen == 0 && perf_reads >= 1, 430);
    int before = prefs_writes; unsigned char kept[UI_PREFS_FILE_SIZE]; memcpy(kept, prefs_data, sizeof(kept));
    UiIntent fps = {UI_INTENT_PREF_FPS_LIMIT, 0, UI_FPS_LIMIT_30}, corner = {UI_INTENT_PREF_HUD_CORNER, 0, UI_HUD_TOP_RIGHT},
             size = {UI_INTENT_PREF_HUD_SIZE, 0, 1};
    CHECK(!ui_bridge_intent(b, &fps, clock_ms) && perf_calls == 2 && perf_seen == UI_PERF_PACK(UI_FPS_LIMIT_30, 0, 0), 431);
    CHECK(!ui_bridge_intent(b, &corner, clock_ms) && !ui_bridge_intent(b, &size, clock_ms) &&
          perf_seen == UI_PERF_PACK(UI_FPS_LIMIT_30, UI_HUD_TOP_RIGHT, 1) && ui_bridge_model(b)->prefs.hud_small == 1, 432);
    m = settle(b, 0, 12, 0);
    UiPrefs back; memset(&back, 0, sizeof(back));
    CHECK(perf_writes >= 1 && prefs_writes == before && !memcmp(kept, prefs_data, sizeof(kept)) &&
          !ui_prefs_perf_decode(perf_data, perf_size, &back) && back.fps_limit == UI_FPS_LIMIT_30 && back.hud_corner == UI_HUD_TOP_RIGHT &&
          back.hud_small == 1, 433);
    /* 1.4.4: "Wyjście 120 Hz" of Domyślne ustawienia gier - bit 11 of ops.perf, saved in ui-hz.bin alone (ui-prefs.bin and ui-perf.bin
     * byte for byte as before: what 1.4.3 reads); the next start reads it back */
    UiIntent hz = {UI_INTENT_PREF_HZ, 0, 1};
    unsigned char perf_kept[UI_PREFS_FILE_SIZE]; memcpy(perf_kept, perf_data, sizeof(perf_kept)); int perf_writes_before = perf_writes;
    pthread_mutex_lock(&io_lock); hz_present = 0; hz_writes = 0; pthread_mutex_unlock(&io_lock);
    CHECK(!ui_bridge_intent(b, &hz, clock_ms) && perf_calls == 5 && ui_bridge_model(b)->prefs.refresh_120 == 1 &&
          perf_seen == UI_PERF_PACK_ALL(UI_FPS_LIMIT_30, UI_HUD_TOP_RIGHT, 1, 0, 1) && (perf_seen >> 11 & 1u), 4340);
    m = settle(b, 0, 12, 0);
    memset(&back, 0, sizeof(back));
    {   /* 120 Hz leftovers (1.4.5): the shared fake files are read under io_lock after the write's own completion signal */
        pthread_mutex_lock(&io_lock);
        int ok = !io_wait_count(&hz_writes, 1) && prefs_writes == before && !memcmp(kept, prefs_data, sizeof(kept)) && perf_writes == perf_writes_before &&
                 !memcmp(perf_kept, perf_data, sizeof(perf_kept)) && hz_writes == 1 && hz_present && !ui_prefs_hz_decode(hz_data, hz_size, &back) && back.refresh_120 == 1;
        pthread_mutex_unlock(&io_lock);
        CHECK(ok, 4341);
    }
    hz.value = 2; CHECK(ui_bridge_intent(b, &hz, clock_ms) == -1 && errno == EINVAL && perf_calls == 5, 4342);
    ui_bridge_destroy(b);
    perf_calls = 0; b = ui_bridge_create(&o); m = settle(b, 0, 12, 0);
    CHECK(m->prefs.refresh_120 == 1 && m->prefs.fps_limit == UI_FPS_LIMIT_30 && (perf_seen >> 11 & 1u) && perf_calls == 1, 4345);
    hz.value = 0; CHECK(!ui_bridge_intent(b, &hz, clock_ms) && perf_calls == 2 && perf_seen == UI_PERF_PACK(UI_FPS_LIMIT_30, UI_HUD_TOP_RIGHT, 1), 4343);
    m = settle(b, 0, 12, 0);
    memset(&back, 0x55, sizeof(back)); back.refresh_120 = 1;
    {
        pthread_mutex_lock(&io_lock);
        int ok = !io_wait_count(&hz_writes, 2) && hz_writes == 2 && !ui_prefs_hz_decode(hz_data, hz_size, &back) && !back.refresh_120;
        pthread_mutex_unlock(&io_lock);
        CHECK(ok, 4344);
    }
    ui_bridge_destroy(b); hz_data[20] ^= 1;   /* a corrupt ui-hz.bin: off, the settings still writable (the worker joined first) */
    perf_calls = 0; b = ui_bridge_create(&o); m = settle(b, 0, 12, 0);
    CHECK(!m->prefs.refresh_120 && m->prefs.state == UI_PREFS_LOADED && !m->prefs.cloud_unknown && m->prefs.fps_limit == UI_FPS_LIMIT_30, 4346);
    /* 1.4.5 "Podświetlenie pada" (docs/LIGHT_BAR.md): on by default (no ui-ext.bin), saved in ui-ext.bin alone (the other files
     * byte for byte: what 1.4.4 reads), bits of a later app kept, the next start reads it back; corrupt or newer: the default */
    {
        /* XL is independent of the old small flag, light bar and cloud preferences. */
        UiIntent xl = {UI_INTENT_PREF_HUD_SIZE, 0, 2};
        CHECK(!ui_bridge_intent(b, &xl, clock_ms), 4380);
        pthread_mutex_lock(&io_lock);
        int xl_saved = !io_wait_count(&ext_writes, 1);
        pthread_mutex_unlock(&io_lock);
        CHECK(xl_saved, 4381);
        ui_bridge_destroy(b); b = ui_bridge_create(&o); m = settle(b, 0, 12, 0);
        CHECK((m->prefs.ext_flags & UI_EXT_HUD_XL) && (perf_seen & (1u << 12)), 4382);
        xl.value = 0;
        CHECK(!ui_bridge_intent(b, &xl, clock_ms), 4383);
        pthread_mutex_lock(&io_lock);
        xl_saved = !io_wait_count(&ext_writes, 2);
        pthread_mutex_unlock(&io_lock);
        CHECK(xl_saved, 4384);
        ui_bridge_destroy(b); b = ui_bridge_create(&o); m = settle(b, 0, 12, 0);
        CHECK(!(m->prefs.ext_flags & UI_EXT_HUD_XL) && !m->prefs.hud_small && m->prefs.fps_limit == UI_FPS_LIMIT_30, 4385);
        xl.value = 1;
        pthread_mutex_lock(&io_lock); int target_writes = perf_writes + 1; pthread_mutex_unlock(&io_lock);
        CHECK(!ui_bridge_intent(b, &xl, clock_ms), 4386);
        pthread_mutex_lock(&io_lock); xl_saved = !io_wait_count(&perf_writes, target_writes); pthread_mutex_unlock(&io_lock);
        CHECK(xl_saved, 4387);
        CHECK(!(m->prefs.ext_flags & UI_EXT_LIGHTBAR_OFF), 4360);
        UiPrefs e; memset(&e, 0, sizeof(e)); unsigned char ext[UI_PREFS_FILE_SIZE];
        e.ext_flags = UI_EXT_LIGHTBAR_OFF | 0x40u;
        CHECK(!ui_prefs_ext_encode(&e, ext) && !memcmp(ext, UI_PREFS_EXT_MAGIC, 8) && ext[8] == 1 && ext[12] == 0x41, 4361);
        memset(&e, 0, sizeof(e)); CHECK(!ui_prefs_ext_decode(ext, sizeof(ext), &e) && e.ext_flags == (UI_EXT_LIGHTBAR_OFF | 0x40u), 4362);
        ext[16] = 1; CHECK(ui_prefs_ext_decode(ext, sizeof(ext), &e) && errno == EINVAL, 4363); ext[16] = 0;
        ext[21] ^= 1; CHECK(ui_prefs_ext_decode(ext, sizeof(ext), &e) && errno == EINVAL, 4364); ext[21] ^= 1;
        CHECK(ui_prefs_ext_decode(ext, sizeof(ext) - 1, &e) && errno == EINVAL, 4365);
        ext[8] = 2; CHECK(ui_prefs_ext_decode(ext, sizeof(ext), &e) && errno == ENOTSUP, 4366);
        pthread_mutex_lock(&io_lock); ext_present = 0; ext_writes = 0;
        int prefs_before = prefs_writes, perf_before = perf_writes, hz_before = hz_writes; pthread_mutex_unlock(&io_lock);
        UiIntent light = {UI_INTENT_PREF_LIGHTBAR, 0, 0};
        CHECK(!ui_bridge_intent(b, &light, clock_ms) && (ui_bridge_model(b)->prefs.ext_flags & UI_EXT_LIGHTBAR_OFF), 4367);
        pthread_mutex_lock(&io_lock); memset(&e, 0, sizeof(e));
        int ok = !io_wait_count(&ext_writes, 1) && ext_writes == 1 && prefs_writes == prefs_before && perf_writes == perf_before && hz_writes == hz_before &&
                 !ui_prefs_ext_decode(ext_data, ext_size, &e) && e.ext_flags == UI_EXT_LIGHTBAR_OFF;
        { UiPrefs t; memset(&t, 0, sizeof(t)); t.ext_flags = UI_EXT_LIGHTBAR_OFF | 0x80u; (void)ui_prefs_ext_encode(&t, ext_data); ext_size = UI_PREFS_FILE_SIZE; }   /* a later app's bit: kept */
        pthread_mutex_unlock(&io_lock);
        CHECK(ok, 4368);
        light.value = 2; CHECK(ui_bridge_intent(b, &light, clock_ms) == -1 && errno == EINVAL, 4369);
        ui_bridge_destroy(b); b = ui_bridge_create(&o); m = settle(b, 0, 12, 0);
        CHECK(m->prefs.ext_flags == (UI_EXT_LIGHTBAR_OFF | 0x80u), 4370);
        UiIntent theme = {UI_INTENT_PREF_THEME, 0, UI_THEME_COUNT};
        CHECK(ui_prefs_theme(&m->prefs) == UI_THEME_STEAM && ui_bridge_intent(b, &theme, clock_ms) == -1 && errno == EINVAL, 4390);
        int writes = 1;
        for (unsigned i = 1; i <= UI_THEME_COUNT; ++i) {
            theme.value = i % UI_THEME_COUNT;
            CHECK(!ui_bridge_intent(b, &theme, clock_ms) && ui_prefs_theme(&m->prefs) == theme.value, 4391);
            pthread_mutex_lock(&io_lock);
            ok = !io_wait_count(&ext_writes, ++writes) && !ui_prefs_ext_decode(ext_data, ext_size, &e) &&
                 e.ext_flags == (UI_EXT_LIGHTBAR_OFF | 0x80u | (theme.value << UI_EXT_THEME_SHIFT)) &&
                 prefs_writes == prefs_before && perf_writes == perf_before && hz_writes == hz_before;
            pthread_mutex_unlock(&io_lock);
            CHECK(ok, 4392);
            ui_bridge_destroy(b); b = ui_bridge_create(&o); m = settle(b, 0, 12, 0);
            CHECK(m->prefs.ext_flags == e.ext_flags && ui_prefs_theme(&m->prefs) == theme.value, 4393);
        }
        light.value = 1; CHECK(!ui_bridge_intent(b, &light, clock_ms) && ui_bridge_model(b)->prefs.ext_flags == 0x80u, 4371);
        pthread_mutex_lock(&io_lock); memset(&e, 0, sizeof(e));
        ok = !io_wait_count(&ext_writes, writes + 1) && !ui_prefs_ext_decode(ext_data, ext_size, &e) && e.ext_flags == 0x80u;
        ext_data[20] ^= 1; pthread_mutex_unlock(&io_lock);
        CHECK(ok, 4372);
        ui_bridge_destroy(b); b = ui_bridge_create(&o); m = settle(b, 0, 12, 0);   /* corrupt: the default (on), still writable */
        CHECK(m->prefs.ext_flags == 0 && m->prefs.state == UI_PREFS_LOADED, 4373);
        pthread_mutex_lock(&io_lock); ext_present = 0; pthread_mutex_unlock(&io_lock);
    }
    /* 1.4.5: the focused cover's light bar colour reaches ops.cover_light on a change only; no colour without its game, nothing
     * out of 24 bits; a bridge without the op ignores it */
    light_calls = 0;
    ui_bridge_cover_light(b, 0, GAME_COVER_LIGHT_NONE); CHECK(light_calls == 0, 4374);   /* the starting state: nothing new */
    ui_bridge_cover_light(b, 220, 0x3366CC); ui_bridge_cover_light(b, 220, 0x3366CC);
    CHECK(light_calls == 1 && light_appid_seen == 220 && light_rgb_seen == 0x3366CC, 4375);
    ui_bridge_cover_light(b, 221, 0x3366CC); CHECK(light_calls == 2 && light_appid_seen == 221, 4376);
    ui_bridge_cover_light(b, 221, 0x1000000u); CHECK(light_calls == 3 && light_appid_seen == 0 && light_rgb_seen == GAME_COVER_LIGHT_NONE, 4377);
    ui_bridge_cover_light(b, 0, 0x112233); CHECK(light_calls == 3, 4378);   /* the same "none" */
    ui_bridge_cover_light(b, 221, 0); CHECK(light_calls == 4 && light_rgb_seen == 0, 4379);   /* black is a colour */
    ui_bridge_cover_light(NULL, 1, 1); CHECK(light_calls == 4, 4380);
    /* review N5: each preference file is written on its own - in one coalesced job (the worker held inside a ui-perf.bin write while
     * the next two intents queue), ui-prefs.bin failing still writes ui-hz.bin; a failed file stays pending and goes out with the next
     * preference save. Waits count finished writes (io_wait), no sleeping. */
    {
        UiIntent tiles = {UI_INTENT_PREF_TILES, 0, UI_TILES_AFTER_INSTALL}, on = {UI_INTENT_PREF_HZ, 0, 1}, fps2 = {UI_INTENT_PREF_FPS_LIMIT, 0, UI_FPS_LIMIT_60},
                 back30 = {UI_INTENT_PREF_FPS_LIMIT, 0, UI_FPS_LIMIT_30};
        UiPrefs got; int base, ok;
        pthread_mutex_lock(&io_lock); io_gate = 1; io_gate_entered = 0; pthread_mutex_unlock(&io_lock);
        CHECK(!ui_bridge_intent(b, &fps2, clock_ms), 4347);   /* job 1: ui-perf.bin, held at the gate */
        pthread_mutex_lock(&io_lock);
        { struct timespec until; clock_gettime(CLOCK_REALTIME, &until); until.tv_sec += 10;
          while (!io_gate_entered && !pthread_cond_timedwait(&io_cond, &io_lock, &until)) {} ok = io_gate_entered; }
        prefs_write_fail = 1; base = io_done; int hz_before = hz_writes, prefs_before = prefs_writes;
        pthread_mutex_unlock(&io_lock);
        CHECK(ok && !ui_bridge_intent(b, &tiles, clock_ms) && !ui_bridge_intent(b, &on, clock_ms), 4348);   /* job 2: ui-prefs.bin + ui-hz.bin */
        pthread_mutex_lock(&io_lock); io_gate = 0; pthread_cond_broadcast(&io_cond);
        ok = !io_wait(base + 3); memset(&got, 0, sizeof(got));
        ok = ok && hz_writes == hz_before + 1 && prefs_writes == prefs_before + 1 && !ui_prefs_hz_decode(hz_data, hz_size, &got) && got.refresh_120 == 1;
        prefs_write_fail = 0; hz_write_fail = 1; base = io_done; hz_before = hz_writes;
        pthread_mutex_unlock(&io_lock);
        CHECK(ok, 4349);
        on.value = 0; CHECK(!ui_bridge_intent(b, &on, clock_ms), 4350);   /* job 3: the pending ui-prefs.bin + ui-hz.bin (fails) */
        pthread_mutex_lock(&io_lock);
        ok = !io_wait(base + 2) && hz_writes == hz_before + 1 && !ui_prefs_decode(prefs_data, prefs_size, &got) && got.tiles == UI_TILES_AFTER_INSTALL;
        memset(&got, 0, sizeof(got)); ok = ok && !ui_prefs_hz_decode(hz_data, hz_size, &got) && got.refresh_120 == 1;   /* still the old value */
        hz_write_fail = 0; base = io_done;
        pthread_mutex_unlock(&io_lock);
        CHECK(ok, 4351);
        CHECK(!ui_bridge_intent(b, &back30, clock_ms), 4352);   /* job 4: ui-perf.bin + the pending ui-hz.bin */
        pthread_mutex_lock(&io_lock);
        memset(&got, 0x55, sizeof(got)); got.refresh_120 = 1;
        ok = !io_wait(base + 2) && !ui_prefs_hz_decode(hz_data, hz_size, &got) && !got.refresh_120 && !ui_prefs_perf_decode(perf_data, perf_size, &got) &&
             got.fps_limit == UI_FPS_LIMIT_30;
        pthread_mutex_unlock(&io_lock);
        CHECK(ok, 4353);
        m = settle(b, 0, 12, 0);
    }
    hz_present = 0; perf_calls = 4;
    fps.value = UI_FPS_LIMIT_PREF_COUNT; corner.value = UI_HUD_PREF_COUNT; size.value = 3;
    CHECK(ui_bridge_intent(b, &fps, clock_ms) == -1 && errno == EINVAL && ui_bridge_intent(b, &corner, clock_ms) == -1 &&
          ui_bridge_intent(b, &size, clock_ms) == -1 && perf_calls == 4, 434);
    ui_bridge_destroy(b);
    /* the next start reads them back from ui-perf.bin; an older app's ui-prefs.bin save leaves them */
    perf_calls = 0;
    b = ui_bridge_create(&o);
    m = settle(b, 0, 12, 0);
    CHECK(m->prefs.fps_limit == UI_FPS_LIMIT_30 && m->prefs.hud_corner == UI_HUD_TOP_RIGHT && m->prefs.hud_small == 1 &&
          perf_seen == UI_PERF_PACK(UI_FPS_LIMIT_30, UI_HUD_TOP_RIGHT, 1) && m->prefs.state == UI_PREFS_LOADED, 435);
    fps.value = 0; corner.value = 0; size.value = 0;
    CHECK(!ui_bridge_intent(b, &fps, clock_ms) && !ui_bridge_intent(b, &corner, clock_ms) && !ui_bridge_intent(b, &size, clock_ms) &&
          perf_seen == 0, 436);
    m = settle(b, 0, 12, 0);
    memset(&back, 0x55, sizeof(back));
    CHECK(!ui_prefs_perf_decode(perf_data, perf_size, &back) && !back.fps_limit && !back.hud_corner && !back.hud_small, 437);
    /* a corrupt ui-perf.bin: the defaults, the settings still writable */
    ui_bridge_destroy(b);
    perf_data[12] = 0x7f;
    b = ui_bridge_create(&o);
    m = settle(b, 0, 12, 0);
    CHECK(m->prefs.state == UI_PREFS_LOADED && !m->prefs.fps_limit && m->prefs.language == 0, 438);
    perf_present = 0;
    ui_bridge_destroy(b);
    /* a newer preferences file: read-only, automatic language */
    prefs_data[8] = 8; language_calls = 0;   /* v3 sync (item 7), v4 SteamGridDB covers (2026-10-29), v5 DLC tab (2026-10-30), v6 sounds, v7 test channel */
    b = ui_bridge_create(&o);
    m = settle(b, 0, 12, 0);
    CHECK(m->prefs.state == UI_PREFS_READONLY && language_calls == 1 && !strcmp(language_seen, "(auto)"), 422);
    ui_bridge_destroy(b);
    prefs_present = 0; installed_count = 0; table_ready = 0;
    printf("{\"wave4\":true}\n");
    return 0;
}
static int profile_editor(void)
{
    targets(); installed_count = 0; profile_exists = 0; profile_saves = profile_loads = 0;
    UiBridgeOps o = ops();
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 230);
    signed_in();
    const UiModel *m = settle(b, 0, 12, 10003);
    CHECK(m->profile_feature == UI_FEATURE_READY && m->profile.state == UI_PROFILE_NONE, 231);
    UiIntent in = {UI_INTENT_PROFILE, 10003, 0};
    CHECK(!ui_bridge_intent(b, &in, clock_ms) && ui_bridge_model(b)->profile.state == UI_PROFILE_LOADING, 232);
    m = settle(b, 0, 12, 10003);
    CHECK(m->profile.state == UI_PROFILE_READY && m->profile.appid == 10003 && !m->profile.existed && !m->profile.dirty &&
          m->profile.mouse_speed == 1200 && m->profile.deadzone == 20 && profile_loads == 1, 233);
    uint32_t edit_appid = 10003;
    #define SET(f, v) (in.kind = UI_INTENT_PROFILE_SET, in.appid = edit_appid, in.value = UI_PROFILE_VALUE(f, v), ui_bridge_intent(b, &in, clock_ms))
    CHECK(!SET(UI_PFIELD_MODE, GAME_INPUT_MIXED) && ui_bridge_model(b)->profile.mode == GAME_INPUT_MIXED && ui_bridge_model(b)->profile.dirty, 234);
    CHECK(!SET(UI_PFIELD_PRESET, GAME_PRESET_WASD_MOUSE), 235);
    m = ui_bridge_model(b);
    CHECK(m->profile.preset == GAME_PRESET_WASD_MOUSE && m->profile.bindings[GAME_BUTTON_CROSS] == 0x20 &&
          m->profile.bindings[UI_BIND_BUTTONS + GAME_STICK_LEFT_UP] == 'W' && m->profile.mode == GAME_INPUT_KEYBOARD_MOUSE, 236);
    CHECK(!SET(UI_PFIELD_BIND + GAME_BUTTON_TRIANGLE, 'E') && m->profile.bindings[GAME_BUTTON_TRIANGLE] == 'E' && m->profile.preset == 0, 237);
    CHECK(!SET(UI_PFIELD_BIND + UI_BIND_COUNT - 1, GAME_BIND_MOUSE_RIGHT) && m->profile.bindings[UI_BIND_COUNT - 1] == GAME_BIND_MOUSE_RIGHT, 238);
    CHECK(SET(UI_PFIELD_BIND + 3, 300) == -1 && errno == EINVAL && SET(UI_PFIELD_BIND + UI_BIND_COUNT, 'A') == -1, 239);
    /* runtime .6 mouse values (side buttons, wheel): only for a runtime declaring mouse_wheel (unknown / .5: refused) */
    CHECK(SET(UI_PFIELD_BIND + GAME_BUTTON_R1, GAME_BIND_MOUSE_WHEEL_DOWN) == -1 && errno == EINVAL, 2623);
    fake_caps_known = 1; fake_caps = UI_RUNTIME_CAP_DEADZONE; m = settle(b, 0, 12, 10003);
    CHECK(SET(UI_PFIELD_BIND + GAME_BUTTON_R1, GAME_BIND_MOUSE_X1) == -1 && errno == EINVAL && m->profile.bindings[GAME_BUTTON_R1] != GAME_BIND_MOUSE_X1, 2624);
    fake_caps |= UI_RUNTIME_CAP_MOUSE_WHEEL; m = settle(b, 0, 12, 10003);
    CHECK(!SET(UI_PFIELD_BIND + GAME_BUTTON_R1, GAME_BIND_MOUSE_WHEEL_DOWN) && m->profile.bindings[GAME_BUTTON_R1] == GAME_BIND_MOUSE_WHEEL_DOWN &&
          !SET(UI_PFIELD_BIND + UI_BIND_BUTTONS + GAME_STICK_RIGHT_UP, GAME_BIND_MOUSE_WHEEL_UP) && SET(UI_PFIELD_BIND + GAME_BUTTON_L1, 0x109) == -1, 2625);
    fake_caps_known = 0; fake_caps = 0;
    CHECK(SET(UI_PFIELD_SPEED, 0) == -1 && SET(UI_PFIELD_DEADZONE, 95) == -1 && SET(UI_PFIELD_MODE, 4) == -1 && SET(UI_PFIELD_PRESET, 0) == -1, 240);
    CHECK(!SET(UI_PFIELD_SPEED, 2500) && !SET(UI_PFIELD_DEADZONE, 35) && !SET(UI_PFIELD_MOUSE, GAME_MOUSE_LEFT_STICK), 241);
    /* pad tuning of runtime 0.2.0-ps5steam.4: dead zones 0..50, rumble 0..100 */
    CHECK(!SET(UI_PFIELD_TRIGGER_DEADZONE, 15) && !SET(UI_PFIELD_RUMBLE, 40) && ui_bridge_model(b)->profile.trigger_deadzone == 15 &&
          ui_bridge_model(b)->profile.rumble == 40 && SET(UI_PFIELD_TRIGGER_DEADZONE, 51) == -1 && SET(UI_PFIELD_RUMBLE, 101) == -1 &&
          SET(UI_PFIELD_DEADZONE, 51) == -1, 2622);
    in.appid = 10004; CHECK(ui_bridge_intent(b, &in, clock_ms) == 1, 242);   /* another game's edit is ignored */
    in.kind = UI_INTENT_PROFILE_CLOSE; in.appid = 10003; in.value = 0;
    CHECK(!ui_bridge_intent(b, &in, clock_ms) && ui_bridge_model(b)->profile.state == UI_PROFILE_SAVING, 243);
    m = settle(b, 0, 12, 10003);
    CHECK(profile_saves == 1 && m->profile.state == UI_PROFILE_NONE && stored_profile.appid == 10003 &&
          stored_profile.buttons[GAME_BUTTON_TRIANGLE] == 'E' && stored_profile.mouse_speed == 2500 && stored_profile.deadzone == 35 &&
          stored_profile.trigger_deadzone == 15 && stored_profile.rumble == 40 &&
          stored_profile.mouse_stick == GAME_MOUSE_LEFT_STICK && (stored_profile.overrides & GAME_OVERRIDE_INPUT) &&
          stored_profile.buttons[GAME_BUTTON_R1] == GAME_BIND_MOUSE_WHEEL_DOWN && stored_profile.stick_keys[GAME_STICK_RIGHT_UP] == GAME_BIND_MOUSE_WHEEL_UP, 244);
    /* reopen: the saved profile comes back; closing without edits does not write */
    in.kind = UI_INTENT_PROFILE; CHECK(!ui_bridge_intent(b, &in, clock_ms), 245);
    m = settle(b, 0, 12, 10003);
    CHECK(m->profile.state == UI_PROFILE_READY && m->profile.existed && m->profile.bindings[GAME_BUTTON_TRIANGLE] == 'E', 246);
    in.kind = UI_INTENT_PROFILE_CLOSE; CHECK(!ui_bridge_intent(b, &in, clock_ms) && profile_saves == 1 &&
                                              ui_bridge_model(b)->profile.state == UI_PROFILE_NONE, 247);
    /* save failure keeps the edits and says so */
    in.kind = UI_INTENT_PROFILE; (void)ui_bridge_intent(b, &in, clock_ms); m = settle(b, 0, 12, 10003);
    profile_save_fail = 1;
    CHECK(!SET(UI_PFIELD_DEADZONE, 40), 248);
    in.kind = UI_INTENT_PROFILE_CLOSE; in.value = 0; (void)ui_bridge_intent(b, &in, clock_ms);
    for (int i = 0; i < 200 && ui_bridge_model(b)->notice != UI_NOTICE_PROFILE_FAILED; ++i) { (void)frame_sync(b, 0, 12, 10003, 0); usleep(2000); }
    CHECK(ui_bridge_model(b)->notice == UI_NOTICE_PROFILE_FAILED && stored_profile.deadzone == 35, 249);
    profile_save_fail = 0;
    /* opening another game while a save runs: loaded after the save */
    in.kind = UI_INTENT_PROFILE; in.appid = 10003; (void)ui_bridge_intent(b, &in, clock_ms); m = settle(b, 0, 12, 10003);
    CHECK(!SET(UI_PFIELD_DEADZONE, 45), 250);
    profile_save_delay_ms = 50;
    in.kind = UI_INTENT_PROFILE_CLOSE; in.value = 0; (void)ui_bridge_intent(b, &in, clock_ms);
    in.kind = UI_INTENT_PROFILE; in.appid = 10007; CHECK(!ui_bridge_intent(b, &in, clock_ms), 251);
    m = settle(b, 0, 12, 10007);
    CHECK(m->profile.state == UI_PROFILE_READY && m->profile.appid == 10007 && stored_profile.deadzone == 45, 252);
    profile_save_delay_ms = 0;
    /* opening another game with unsaved edits: they are written first */
    edit_appid = 10007; CHECK(!SET(UI_PFIELD_DEADZONE, 50), 2521);
    in.kind = UI_INTENT_PROFILE; in.appid = 10003; CHECK(!ui_bridge_intent(b, &in, clock_ms), 2522);
    m = settle(b, 0, 12, 10003);
    CHECK(stored_profile.appid == 10007 && stored_profile.deadzone == 50 && m->profile.appid == 10003 &&
          m->profile.state == UI_PROFILE_READY && !m->profile.dirty, 2523);
    /* unsaved edits reach the disk when the bridge is destroyed */
    edit_appid = 10003; CHECK(!SET(UI_PFIELD_MODE, GAME_INPUT_DUALSENSE), 253);
    int saves = profile_saves;
    ui_bridge_destroy(b);
    CHECK(profile_saves == saves + 1 && stored_profile.appid == 10003 && stored_profile.input_mode == GAME_INPUT_DUALSENSE, 254);
    /* graphics and DirectDraw rows: no control override; "automatic" clears the graphics override and the detection is back */
    memset(&stored_profile, 0, sizeof(stored_profile));
    stored_profile.appid = 10011; stored_profile.mouse_speed = 1200; stored_profile.deadzone = 20;
    stored_profile.input_mode = GAME_INPUT_KEYBOARD_MOUSE; stored_profile.preset = GAME_PRESET_ARROWS;   /* detected default, no override */
    stored_profile.detected_valid = 1; stored_profile.detected.graphics = GAME_GRAPHICS_OPENGL; stored_profile.graphics = GAME_GRAPHICS_OPENGL;
    profile_exists = 1; saves = profile_saves;
    b = ui_bridge_create(&o);
    (void)settle(b, 0, 12, 10011);
    edit_appid = 10011; in.kind = UI_INTENT_PROFILE; in.appid = 10011; in.value = 0;
    CHECK(!ui_bridge_intent(b, &in, clock_ms), 2541);
    m = settle(b, 0, 12, 10011);
    CHECK(m->profile.state == UI_PROFILE_READY && m->profile.graphics == 0 && m->profile.detected && m->profile.detected_graphics == GAME_GRAPHICS_OPENGL &&
          m->profile.ddraw == GAME_DDRAW_GAME && m->profile.mode == GAME_INPUT_KEYBOARD_MOUSE, 2542);
    CHECK(!SET(UI_PFIELD_GRAPHICS, GAME_GRAPHICS_GDI) && m->profile.graphics == GAME_GRAPHICS_GDI && m->profile.dirty, 2543);
    CHECK(!SET(UI_PFIELD_DDRAW, GAME_DDRAW_WINE) && m->profile.ddraw == GAME_DDRAW_WINE, 2544);
    CHECK(SET(UI_PFIELD_GRAPHICS, 7) == -1 && errno == EINVAL && SET(UI_PFIELD_DDRAW, 2) == -1 && m->profile.graphics == GAME_GRAPHICS_GDI, 2545);
    /* runtime .23 (record version 13): WineD3D on Vulkan and 2D only are choices; "Procesy pomocnicze" 0/1 */
    CHECK(!SET(UI_PFIELD_GRAPHICS, GAME_GRAPHICS_2D) && m->profile.graphics == GAME_GRAPHICS_2D && !SET(UI_PFIELD_GRAPHICS, GAME_GRAPHICS_WINED3D) &&
          m->profile.graphics == GAME_GRAPHICS_WINED3D && !SET(UI_PFIELD_GRAPHICS, GAME_GRAPHICS_GDI) && m->profile.graphics == GAME_GRAPHICS_GDI, 25451);
    CHECK(SET(UI_PFIELD_CHILDREN, 2) == -1 && errno == EINVAL && !SET(UI_PFIELD_CHILDREN, 1) && m->profile.children == 1 &&
          !SET(UI_PFIELD_CHILDREN, 0) && m->profile.children == 0, 25452);
    /* runtime .23 (record version 14, C37): "DXVK" takes only GAME_DXVK_DEFAULT and GAME_DXVK_3 */
    CHECK(SET(UI_PFIELD_DXVK, 1) == -1 && errno == EINVAL && SET(UI_PFIELD_DXVK, 4) == -1 && !SET(UI_PFIELD_DXVK, GAME_DXVK_3) &&
          m->profile.dxvk == GAME_DXVK_3 && !SET(UI_PFIELD_DXVK, GAME_DXVK_DEFAULT) && m->profile.dxvk == GAME_DXVK_DEFAULT, 25453);
    in.kind = UI_INTENT_PROFILE_CLOSE; in.appid = 10011; in.value = 0; (void)ui_bridge_intent(b, &in, clock_ms);
    m = settle(b, 0, 12, 10011);
    CHECK(profile_saves == saves + 1 && stored_profile.graphics == GAME_GRAPHICS_GDI && stored_profile.overrides == GAME_OVERRIDE_GRAPHICS &&
          stored_profile.ddraw == GAME_DDRAW_WINE && stored_profile.input_mode == GAME_INPUT_KEYBOARD_MOUSE &&
          stored_profile.preset == GAME_PRESET_ARROWS, 2546);
    in.kind = UI_INTENT_PROFILE; (void)ui_bridge_intent(b, &in, clock_ms); m = settle(b, 0, 12, 10011);
    CHECK(m->profile.graphics == GAME_GRAPHICS_GDI && m->profile.ddraw == GAME_DDRAW_WINE, 2547);
    CHECK(!SET(UI_PFIELD_GRAPHICS, GAME_GRAPHICS_DXVK) && !SET(UI_PFIELD_GRAPHICS, 0) && m->profile.graphics == 0, 2548);
    in.kind = UI_INTENT_PROFILE_CLOSE; (void)ui_bridge_intent(b, &in, clock_ms); m = settle(b, 0, 12, 10011);
    CHECK(profile_saves == saves + 2 && stored_profile.graphics == GAME_GRAPHICS_OPENGL && !(stored_profile.overrides & GAME_OVERRIDE_GRAPHICS) &&
          stored_profile.ddraw == GAME_DDRAW_WINE, 2549);
    ui_bridge_destroy(b);
    /* unreadable profile: failed state; no profile service: not available */
    profile_load_errno = ENOTSUP;
    b = ui_bridge_create(&o);
    (void)settle(b, 0, 12, 10003);
    in.kind = UI_INTENT_PROFILE; in.appid = 10003; (void)ui_bridge_intent(b, &in, clock_ms);
    m = settle(b, 0, 12, 10003);
    CHECK(m->profile.state == UI_PROFILE_FAILED, 255);
    ui_bridge_destroy(b);
    profile_load_errno = 0;
    o.profile_load = NULL;
    b = ui_bridge_create(&o);
    m = settle(b, 0, 12, 10003);
    CHECK(m->profile_feature == UI_FEATURE_MISSING && ui_bridge_intent(b, &in, clock_ms) == 1 &&
          ui_bridge_model(b)->notice == UI_NOTICE_UNAVAILABLE, 256);
    ui_bridge_destroy(b);
    printf("{\"profile\":true}\n");
    return 0;
}
/* Verifier (wave 2): loads and saves that overlap on the worker. A stale
 * load result (another game, or an earlier load of the same game) never
 * fails or replaces the editor, and a save queued while a load still runs
 * writes exactly the player's edits. */
static int profile_race(void)
{
    targets(); installed_count = 0; profile_exists = 0; profile_saves = profile_loads = 0; profile_load_errno = 0;
    memset(&stored_profile, 0, sizeof(stored_profile));
    UiBridgeOps o = ops();
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 900);
    signed_in();
    const UiModel *m = settle(b, 0, 12, 10003);
    /* open A, leave while it loads, open B: A's late result is not B's */
    profile_load_delay_ms = 80;
    UiIntent in = {UI_INTENT_PROFILE, 10003, 0};
    CHECK(!ui_bridge_intent(b, &in, clock_ms), 901);
    usleep(10000);                       /* the worker is inside A's load */
    in.kind = UI_INTENT_PROFILE_CLOSE; CHECK(!ui_bridge_intent(b, &in, clock_ms) && ui_bridge_model(b)->profile.state == UI_PROFILE_NONE, 902);
    in.kind = UI_INTENT_PROFILE; in.appid = 10007; CHECK(!ui_bridge_intent(b, &in, clock_ms), 903);
    int failed = 0;
    for (int i = 0; i < 150; ++i) { m = frame_sync(b, 0, 12, 10007, 0); failed |= m->profile.state == UI_PROFILE_FAILED; usleep(2000); }
    CHECK(!failed && m->profile.state == UI_PROFILE_READY && m->profile.appid == 10007 && profile_loads == 2, 904);
    in.kind = UI_INTENT_PROFILE_CLOSE; (void)ui_bridge_intent(b, &in, clock_ms);
    /* open A, leave, reopen A (two loads queued), edit and leave while the
     * second load still runs: the save carries the edit */
    in.kind = UI_INTENT_PROFILE; in.appid = 10003; CHECK(!ui_bridge_intent(b, &in, clock_ms), 905);
    usleep(10000);
    in.kind = UI_INTENT_PROFILE_CLOSE; (void)ui_bridge_intent(b, &in, clock_ms);
    in.kind = UI_INTENT_PROFILE; CHECK(!ui_bridge_intent(b, &in, clock_ms), 906);
    for (int i = 0; i < 400 && ui_bridge_model(b)->profile.state != UI_PROFILE_READY; ++i) { (void)frame_sync(b, 0, 12, 10003, 0); usleep(500); }
    CHECK(ui_bridge_model(b)->profile.state == UI_PROFILE_READY && ui_bridge_model(b)->profile.appid == 10003, 907);
    in.kind = UI_INTENT_PROFILE_SET; in.value = UI_PROFILE_VALUE(UI_PFIELD_DEADZONE, 45);
    CHECK(!ui_bridge_intent(b, &in, clock_ms), 908);
    in.kind = UI_INTENT_PROFILE_CLOSE; in.value = 0; CHECK(!ui_bridge_intent(b, &in, clock_ms), 909);
    for (int i = 0; i < 300 && (ui_bridge_model(b)->profile.state != UI_PROFILE_NONE || !profile_saves); ++i) {
        (void)frame_sync(b, 0, 12, 10003, 0); usleep(2000);
    }
    usleep(100000);                      /* the second load (if any) has finished too */
    for (int i = 0; i < 5; ++i) (void)frame_sync(b, 0, 12, 10003, 0);
    m = ui_bridge_model(b);
    CHECK(profile_saves == 1 && stored_profile.appid == 10003 && stored_profile.deadzone == 45 && stored_profile.mouse_speed == 1200 &&
          m->profile.state == UI_PROFILE_NONE && m->notice == UI_NOTICE_PROFILE_SAVED, 910);
    profile_load_delay_ms = 0;
    ui_bridge_destroy(b);
    printf("{\"profile_race\":true}\n");
    return 0;
}
static int cloud(void)
{
    targets(); installed_count = 0; memset(&cloud_state, 0, sizeof(cloud_state)); cloud_ready = 1; cloud_sync_rc = 0;
    UiBridgeOps o = ops();
    UiBridge *b = ui_bridge_create(&o);
    signed_in();
    const UiModel *m = settle(b, 0, 12, 10003);
    CHECK(m->cloud_feature == UI_FEATURE_READY && m->cloud.state == UI_CLOUD_IDLE, 260);
    UiIntent in = {UI_INTENT_CLOUD, 10003, 0};
    CHECK(!ui_bridge_intent(b, &in, clock_ms) && cloud_appid == 10003 && cloud_phase == UI_CLOUD_PHASE_AFTER &&
          ui_bridge_model(b)->notice == UI_NOTICE_CLOUD_STARTED, 261);
    m = frame_sync(b, 0, 12, 10003, 0);
    CHECK(m->cloud.state == UI_CLOUD_RUNNING && m->detail.cloud == 4, 262);
    cloud_state.state = UI_CLOUD_DONE; snprintf(cloud_state.message, sizeof(cloud_state.message), "Zapisy są aktualne.");
    m = frame_sync(b, 0, 12, 10003, 0);
    CHECK(m->notice == UI_NOTICE_CLOUD_DONE && m->detail.cloud == 1 && !strcmp(m->cloud.message, "Zapisy są aktualne."), 263);
    ui_bridge_frame_presented(b);
    cloud_state.state = UI_CLOUD_DECISION; cloud_state.choice = UI_CLOUD_CHOICE_CONFLICT;
    m = frame_sync(b, 0, 12, 10003, 0);
    CHECK(m->detail.cloud == 2 && m->notice == UI_NOTICE_CLOUD_DONE, 264);     /* no notice for a later state */
    in.kind = UI_INTENT_CLOUD_RESOLVE; in.value = UI_CLOUD_KEEP_CLOUD | 1u << 8;
    CHECK(!ui_bridge_intent(b, &in, clock_ms) && cloud_resolution == UI_CLOUD_KEEP_CLOUD && cloud_confirm == 1, 265);
    in.value = 7; CHECK(ui_bridge_intent(b, &in, clock_ms) == -1 && errno == EINVAL, 266);
    in.kind = UI_INTENT_CLOUD_DISMISS; CHECK(!ui_bridge_intent(b, &in, clock_ms) && cloud_dismiss_calls == 1, 267);
    /* failures of a manual sync */
    in.kind = UI_INTENT_CLOUD; in.value = 0;
    (void)ui_bridge_intent(b, &in, clock_ms); cloud_state.state = UI_CLOUD_FAILED;
    m = frame_sync(b, 0, 12, 10003, 0);
    CHECK(m->notice == UI_NOTICE_CLOUD_FAILED && m->detail.cloud == 5, 268);
    ui_bridge_frame_presented(b);
    cloud_sync_rc = 1; CHECK(ui_bridge_intent(b, &in, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_BUSY, 269);
    cloud_sync_rc = -1; cloud_sync_errno = ENOENT;
    CHECK(ui_bridge_intent(b, &in, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_NOT_INSTALLED, 270);
    cloud_sync_errno = ENOTCONN; CHECK(ui_bridge_intent(b, &in, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_OFFLINE, 271);
    cloud_sync_rc = 0;
    /* another game's sync does not describe this one */
    cloud_state.appid = 10009; cloud_state.state = UI_CLOUD_DONE;
    m = frame_sync(b, 0, 12, 10003, 0);
    CHECK(m->detail.cloud == 0, 272);
    ui_bridge_destroy(b);
    cloud_ready = 0;
    b = ui_bridge_create(&o);
    (void)settle(b, 0, 12, 10003);
    CHECK(ui_bridge_intent(b, &in, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_UNAVAILABLE, 273);
    ui_bridge_destroy(b);
    printf("{\"cloud\":true}\n");
    return 0;
}
static const UiModel *launch_wait(UiBridge *b, int state)
{
    const UiModel *m = NULL;
    for (int i = 0; i < 300; ++i) { m = frame_sync(b, 0, 12, 10003, 0); if (m->launch.state == state) break; usleep(2000); }
    return m;
}
static int launch(void)
{
    targets(); installed_count = 0; memset(&cloud_state, 0, sizeof(cloud_state)); cloud_ready = 1; launch_ready = 1;
    cloud_sync_rc = 0; preflight_error = start_error = 0; recover_rc = 1;
    UiBridgeOps o = ops();
    UiBridge *b = ui_bridge_create(&o);
    signed_in();
    const UiModel *m = settle(b, 0, 12, 10003);
    UiIntent in = {UI_INTENT_PLAY, 10003, 0};
    CHECK(!ui_bridge_intent(b, &in, clock_ms), 280);
    m = ui_bridge_model(b);
    uint32_t first = m->launch.session;
    CHECK(m->launch.state == UI_LAUNCH_PREFLIGHT && first && m->launch.steps[UI_LAUNCH_STEP_CHECK] == UI_STEP_ACTIVE &&
          m->launch.appid == 10003 && m->launch.name[0], 281);
    CHECK(ui_bridge_intent(b, &in, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_BUSY, 282);   /* one flow at a time */
    m = launch_wait(b, UI_LAUNCH_CLOUD);
    CHECK(m->launch.state == UI_LAUNCH_CLOUD && m->launch.steps[UI_LAUNCH_STEP_CHECK] == UI_STEP_DONE, 283);
    m = frame_sync(b, 0, 12, 10003, 0);
    CHECK(cloud_phase == UI_CLOUD_PHASE_BEFORE && cloud_appid == 10003 && m->launch.state == UI_LAUNCH_CLOUD, 284);
    cloud_state.state = UI_CLOUD_DONE;
    m = launch_wait(b, UI_LAUNCH_WAITING);
    CHECK(m->launch.state == UI_LAUNCH_WAITING && m->launch.steps[UI_LAUNCH_STEP_CLOUD] == UI_STEP_DONE && start_calls == 1 &&
          m->launch.wait_seconds >= 19 && m->launch.wait_seconds <= 20 && m->launch.session == first, 285);
    in.kind = UI_INTENT_LAUNCH_CANCEL;
    CHECK(ui_bridge_intent(b, &in, clock_ms) == 1 && ui_bridge_model(b)->launch.state == UI_LAUNCH_WAITING, 286);
    clock_ms += UI_LAUNCH_CLOSE_WAIT_MS;
    m = frame_sync(b, 0, 12, 10003, 0);
    CHECK(m->launch.state == UI_LAUNCH_FAILED && m->launch.error == UI_LAUNCH_E_NO_CLOSE &&
          m->launch.steps[UI_LAUNCH_STEP_START] == UI_STEP_FAILED && !m->launch.cloud_failed, 287);
    /* retry: a new flow; the preflight fails */
    preflight_error = UI_LAUNCH_E_RUNTIME_MISSING;
    in.kind = UI_INTENT_LAUNCH_RETRY; CHECK(!ui_bridge_intent(b, &in, clock_ms), 288);
    CHECK(ui_bridge_model(b)->launch.session != first && ui_bridge_model(b)->launch.state == UI_LAUNCH_PREFLIGHT, 289);
    m = launch_wait(b, UI_LAUNCH_FAILED);
    CHECK(m->launch.error == UI_LAUNCH_E_RUNTIME_MISSING && m->launch.steps[UI_LAUNCH_STEP_CHECK] == UI_STEP_FAILED, 290);
    in.kind = UI_INTENT_LAUNCH_SKIP_CLOUD; CHECK(ui_bridge_intent(b, &in, clock_ms) == 1, 291);  /* only after a Cloud failure */
    in.kind = UI_INTENT_LAUNCH_CLOSE; CHECK(!ui_bridge_intent(b, &in, clock_ms) && ui_bridge_model(b)->launch.state == UI_LAUNCH_IDLE, 292);
    /* Cloud failure -> launch without the sync -> the runtime refuses */
    preflight_error = 0; start_error = UI_LAUNCH_E_REFUSED;
    in.kind = UI_INTENT_PLAY; (void)ui_bridge_intent(b, &in, clock_ms);
    m = launch_wait(b, UI_LAUNCH_CLOUD); m = frame_sync(b, 0, 12, 10003, 0);
    cloud_state.state = UI_CLOUD_FAILED;
    m = launch_wait(b, UI_LAUNCH_FAILED);
    CHECK(m->launch.error == UI_LAUNCH_E_CLOUD && m->launch.cloud_failed && m->launch.steps[UI_LAUNCH_STEP_CLOUD] == UI_STEP_FAILED, 293);
    int dismissed = cloud_dismiss_calls;
    in.kind = UI_INTENT_LAUNCH_SKIP_CLOUD; CHECK(!ui_bridge_intent(b, &in, clock_ms) && cloud_dismiss_calls == dismissed + 1, 294);
    m = launch_wait(b, UI_LAUNCH_FAILED);
    CHECK(m->launch.error == UI_LAUNCH_E_REFUSED && m->launch.steps[UI_LAUNCH_STEP_CLOUD] == UI_STEP_SKIPPED, 295);
    in.kind = UI_INTENT_LAUNCH_CLOSE; (void)ui_bridge_intent(b, &in, clock_ms);
    /* the player skips the Cloud decision: the step is skipped, the start goes on */
    start_error = 0; cloud_state.state = UI_CLOUD_IDLE;
    in.kind = UI_INTENT_PLAY; (void)ui_bridge_intent(b, &in, clock_ms);
    m = launch_wait(b, UI_LAUNCH_CLOUD); m = frame_sync(b, 0, 12, 10003, 0);
    cloud_state.state = UI_CLOUD_DECISION; m = frame_sync(b, 0, 12, 10003, 0);
    CHECK(m->launch.state == UI_LAUNCH_CLOUD, 296);
    in.kind = UI_INTENT_CLOUD_DISMISS; (void)ui_bridge_intent(b, &in, clock_ms);
    m = launch_wait(b, UI_LAUNCH_WAITING);
    CHECK(m->launch.state == UI_LAUNCH_WAITING && m->launch.steps[UI_LAUNCH_STEP_CLOUD] == UI_STEP_SKIPPED, 297);
    clock_ms += UI_LAUNCH_CLOSE_WAIT_MS; (void)frame_sync(b, 0, 12, 10003, 0);
    in.kind = UI_INTENT_LAUNCH_CLOSE; (void)ui_bridge_intent(b, &in, clock_ms);
    /* busy Cloud (another sync) for too long fails the step */
    cloud_sync_rc = 1;
    in.kind = UI_INTENT_PLAY; (void)ui_bridge_intent(b, &in, clock_ms);
    m = launch_wait(b, UI_LAUNCH_CLOUD);
    clock_ms += UI_CLOUD_START_WAIT_MS;
    m = frame_sync(b, 0, 12, 10003, 0);
    CHECK(m->launch.state == UI_LAUNCH_FAILED && m->launch.error == UI_LAUNCH_E_CLOUD, 298);
    in.kind = UI_INTENT_LAUNCH_CLOSE; (void)ui_bridge_intent(b, &in, clock_ms);
    cloud_sync_rc = 0;
    /* Offline (2026-10-26): a Cloud sync that fails for lack of connection, or cannot start (not signed in), is skipped
     * and the game starts; the step says "pominięte (brak połączenia)". */
    start_error = 0; cloud_state.state = UI_CLOUD_IDLE; cloud_state.offline = 0;
    in.kind = UI_INTENT_PLAY; (void)ui_bridge_intent(b, &in, clock_ms);
    m = launch_wait(b, UI_LAUNCH_CLOUD); m = frame_sync(b, 0, 12, 10003, 0);
    cloud_state.state = UI_CLOUD_FAILED; cloud_state.offline = 1;
    m = launch_wait(b, UI_LAUNCH_WAITING);
    CHECK(m->launch.cloud_offline && m->launch.steps[UI_LAUNCH_STEP_CLOUD] == UI_STEP_SKIPPED && !m->launch.cloud_failed, 1298);
    clock_ms += UI_LAUNCH_CLOSE_WAIT_MS; (void)frame_sync(b, 0, 12, 10003, 0);
    in.kind = UI_INTENT_LAUNCH_CLOSE; (void)ui_bridge_intent(b, &in, clock_ms);
    cloud_state.state = UI_CLOUD_IDLE; cloud_state.offline = 0; cloud_sync_rc = -1; cloud_sync_errno = ENOTCONN;
    in.kind = UI_INTENT_PLAY; (void)ui_bridge_intent(b, &in, clock_ms);
    m = launch_wait(b, UI_LAUNCH_WAITING);
    CHECK(m->launch.cloud_offline && m->launch.steps[UI_LAUNCH_STEP_CLOUD] == UI_STEP_SKIPPED, 1299);
    clock_ms += UI_LAUNCH_CLOSE_WAIT_MS; (void)frame_sync(b, 0, 12, 10003, 0);
    in.kind = UI_INTENT_LAUNCH_CLOSE; (void)ui_bridge_intent(b, &in, clock_ms);
    cloud_sync_rc = 0; cloud_sync_errno = 0;
    /* cancel during the checks: the late result is dropped */
    launch_delay_ms = 60;
    in.kind = UI_INTENT_PLAY; (void)ui_bridge_intent(b, &in, clock_ms);
    in.kind = UI_INTENT_LAUNCH_CANCEL; CHECK(!ui_bridge_intent(b, &in, clock_ms) && ui_bridge_model(b)->launch.state == UI_LAUNCH_IDLE, 299);
    m = settle(b, 0, 12, 10003);
    CHECK(m->launch.state == UI_LAUNCH_IDLE, 300);
    launch_delay_ms = 0;
    /* cancel during the Cloud step withdraws the sync */
    in.kind = UI_INTENT_PLAY; (void)ui_bridge_intent(b, &in, clock_ms);
    m = launch_wait(b, UI_LAUNCH_CLOUD); m = frame_sync(b, 0, 12, 10003, 0);
    dismissed = cloud_dismiss_calls;
    in.kind = UI_INTENT_LAUNCH_CANCEL; CHECK(!ui_bridge_intent(b, &in, clock_ms) && cloud_dismiss_calls == dismissed + 1, 301);
    ui_bridge_destroy(b);
    /* without the launch service: "niedostępne" */
    launch_ready = 0;
    b = ui_bridge_create(&o);
    (void)settle(b, 0, 12, 10003);
    in.kind = UI_INTENT_PLAY; CHECK(ui_bridge_intent(b, &in, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_UNAVAILABLE, 302);
    ui_bridge_destroy(b);
    printf("{\"launch\":true}\n");
    return 0;
}
static int tile_count(void) { pthread_mutex_lock(&fake_lock); int n = tile_calls; pthread_mutex_unlock(&fake_lock); return n; }
/* "Synchronizacja Steam Cloud: Wyłączona" (Profil gry) and pending uploads retried at the next start. */
static int cloud_off_pending(void)
{
    targets(); installed_count = 0; memset(&cloud_state, 0, sizeof(cloud_state)); cloud_ready = 1; launch_ready = 1;
    cloud_sync_rc = 0; preflight_error = start_error = 0; recover_rc = 1; cloud_sync_calls = 0;
    UiBridgeOps o = ops();
    o.cloud_pending = fake_cloud_pending; o.cloud_pending_add = fake_cloud_pending_add;
    /* 1. Launch with Cloud off: the step is skipped (no download), the start goes on. */
    atomic_store(&profile_cloud_off_appid, 10003u);
    UiBridge *b = ui_bridge_create(&o);
    signed_in();
    const UiModel *m = settle(b, 0, 12, 10003);
    UiIntent in = {UI_INTENT_PLAY, 10003, 0};
    CHECK(!ui_bridge_intent(b, &in, clock_ms), 3100);
    m = launch_wait(b, UI_LAUNCH_WAITING);
    CHECK(m->launch.state == UI_LAUNCH_WAITING && m->launch.cloud_off && m->launch.steps[UI_LAUNCH_STEP_CLOUD] == UI_STEP_SKIPPED &&
          !cloud_sync_calls && start_calls >= 1, 3101);
    /* the details screen knows the switch too */
    m = frame_sync(b, 0, 12, 10003, 0);
    CHECK(m->detail.cloud_off == 1, 3102);
    ui_bridge_destroy(b);
    /* 2. Back from a game whose Cloud is off: no upload, nothing pending. */
    recover_rc = 0; memset(&recover_report, 0, sizeof(recover_report)); recover_report.appid = 10003; recover_report.outcome = UI_OUTCOME_CLEAN;
    atomic_store(&pending_add_calls, 0);
    b = ui_bridge_create(&o);
    m = launch_wait(b, UI_LAUNCH_RESULT);
    for (int i = 0; i < 20; ++i) m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->launch.state == UI_LAUNCH_RESULT && m->launch.cloud_off && m->launch.after_cloud == UI_STEP_SKIPPED && !cloud_sync_calls &&
          !atomic_load(&pending_add_calls), 3103);
    ui_bridge_destroy(b);
    /* 3. Cloud on: the upload is recorded as pending on the worker before it is tried. */
    atomic_store(&profile_cloud_off_appid, 0u); recover_report.appid = 10005;
    b = ui_bridge_create(&o);
    m = launch_wait(b, UI_LAUNCH_RESULT);
    CHECK(m->launch.after_cloud != UI_STEP_SKIPPED && !m->launch.cloud_off && atomic_load(&pending_add_calls) == 1 &&
          atomic_load(&pending_added) == 10005u, 3104);
    ui_bridge_destroy(b);
    recover_rc = 1;
    /* 4. Next start: uploads left from earlier sessions are retried, one game at a time, once per run. */
    pending_fake[0] = 10007; pending_fake[1] = 10008; pending_fake_count = 2; cloud_sync_calls = 0; memset(&cloud_state, 0, sizeof(cloud_state));
    b = ui_bridge_create(&o);
    m = settle(b, 0, 12, 10007);
    CHECK(cloud_sync_calls == 1 && cloud_appid == 10007 && cloud_phase == UI_CLOUD_PHASE_AFTER && m->detail.cloud_pending == 1, 3105);
    m = frame_sync(b, 0, 12, 10007, 0);
    CHECK(cloud_sync_calls == 1, 3106);                       /* the running sync is not interrupted */
    cloud_state.state = UI_CLOUD_FAILED;                      /* failed: stays pending (download manager), not again in this run */
    clock_ms += UI_PENDING_CLOUD_DELAY_MS;   /* 1.4.3 review: its cloud mode is read afresh first (a worker round trip) */
    for (int i = 0; i < 200 && cloud_sync_calls < 2; ++i) { m = frame_sync(b, 0, 12, 10007, 0); usleep(1000); }
    CHECK(cloud_sync_calls == 2 && cloud_appid == 10008, 3107);
    cloud_state.state = UI_CLOUD_DONE; pending_fake_count = 1;  /* 10008 uploaded: the manager drops it */
    for (int i = 0; i < 5; ++i) { clock_ms += UI_PENDING_CLOUD_DELAY_MS; m = frame_sync(b, 0, 12, 10007, 0); }
    CHECK(cloud_sync_calls == 2 && m->detail.cloud_pending == 1, 3108);
    pending_fake_count = 0; m = frame_sync(b, 0, 12, 10007, 0);
    CHECK(m->detail.cloud_pending == 0, 3109);
    ui_bridge_destroy(b);
    printf("{\"cloud_off_pending\":true}\n");
    return 0;
}
/* Item 15 (no provider is required) and items 6/1 (offline 7): Epic alone, Steam offline with a saved session. */
static UiEpic epic_fake;
static void fake_epic_status(void *c, UiEpic *out) { (void)c; *out = epic_fake; }
static int fake_epic_command(void *c, int command, const char *text) { (void)c; (void)command; (void)text; return 0; }

/* 1.4.3 UX round: Ustawienia -> Domyślne ustawienia gier -> "Zapisy w chmurze" (ui-perf.bin v2) under every game's own choice
 * ("Synchronizacja z chmurą": Domyślnie / Włączona / Wyłączona), for a Steam, an Epic Games and a GOG game alike: the download
 * before a launch, the upload after the session and the pending upload of an earlier session follow the effective value. */
static int fake_gog_ready(void *c, uint32_t appid) { (void)c; (void)appid; return 1; }
static void perf_cloud(int off)
{
    UiPrefs p; memset(&p, 0, sizeof(p)); p.cloud_off = (uint8_t)off;
    (void)ui_prefs_perf_encode(&p, perf_data); perf_size = UI_PREFS_FILE_SIZE; perf_present = 1; prefs_present = 0;
}
static UiBridge *cloud_bridge(UiBridgeOps *o)
{
    UiBridge *b = ui_bridge_create(o);
    signed_in(); net.library_providers |= 1u << PROVIDER_EPIC | 1u << PROVIDER_GOG;
    return b;
}
static int cloud_default(void)
{
    targets(); installed_count = 0; cloud_ready = 1; launch_ready = 1; preflight_error = start_error = 0;
    UiBridgeOps o = ops();
    o.cloud_pending = fake_cloud_pending; o.cloud_pending_add = fake_cloud_pending_add; o.epic_status = fake_epic_status; o.epic_command = fake_epic_command;
    o.provider_ready = fake_gog_ready;
    memset(&epic_fake, 0, sizeof(epic_fake)); epic_fake.state = UI_EPIC_SIGNED_IN;
    const uint32_t games[3] = {10003u, GAME_ID(PROVIDER_EPIC, 7), GAME_ID(PROVIDER_GOG, 9)};
    static const struct { int global_off; unsigned mode; int synced; } cases[5] = {
        {1, GAME_CLOUD_DEFAULT, 0}, {1, GAME_CLOUD_ON, 1}, {0, GAME_CLOUD_OFF, 0}, {0, GAME_CLOUD_DEFAULT, 1}, {1, GAME_CLOUD_OFF, 0}};
    for (unsigned g = 0; g < 3; ++g)
        for (unsigned k = 0; k < 5; ++k) {
            uint32_t id = games[g]; int code = 3700 + (int)(g * 100 + k * 10), synced = cases[k].synced;
            perf_cloud(cases[k].global_off);
            atomic_store(&profile_cloud_off_appid, cases[k].mode == GAME_CLOUD_OFF ? id : 0u);
            atomic_store(&profile_cloud_on_appid, cases[k].mode == GAME_CLOUD_ON ? id : 0u);
            /* 1. the download before the launch */
            memset(&cloud_state, 0, sizeof(cloud_state)); cloud_sync_rc = 0; cloud_sync_calls = 0; recover_rc = 1; pending_fake_count = 0;
            UiBridge *b = cloud_bridge(&o);
            const UiModel *m = settle(b, 0, 12, 10003);
            CHECK(m->prefs.state == UI_PREFS_LOADED && m->prefs.cloud_off == cases[k].global_off, code + 1);
            UiIntent in = {UI_INTENT_PLAY, id, 0};
            CHECK(!ui_bridge_intent(b, &in, clock_ms), code + 2);
            for (int i = 0; i < 300 && !cloud_sync_calls && m->launch.state != UI_LAUNCH_WAITING; ++i) { m = frame_sync(b, 0, 12, 10003, 0); usleep(2000); }
            if (synced) CHECK(cloud_sync_calls == 1 && cloud_phase == UI_CLOUD_PHASE_BEFORE && cloud_appid == id && !m->launch.cloud_off, code + 3);
            else CHECK(!cloud_sync_calls && m->launch.cloud_off && m->launch.steps[UI_LAUNCH_STEP_CLOUD] == UI_STEP_SKIPPED, code + 4);
            ui_bridge_destroy(b);
            /* 2. the upload after the session (the result screen of the next start) */
            recover_rc = 0; memset(&recover_report, 0, sizeof(recover_report)); recover_report.appid = id; recover_report.outcome = UI_OUTCOME_CLEAN;
            atomic_store(&pending_add_calls, 0); memset(&cloud_state, 0, sizeof(cloud_state)); cloud_sync_calls = 0;
            b = cloud_bridge(&o);
            m = launch_wait(b, UI_LAUNCH_RESULT);
            for (int i = 0; i < 40; ++i) { m = frame_sync(b, 0, 12, 10003, 0); usleep(1000); }
            if (synced) CHECK(m->launch.state == UI_LAUNCH_RESULT && !m->launch.cloud_off && cloud_sync_calls >= 1 && cloud_phase == UI_CLOUD_PHASE_AFTER &&
                              cloud_appid == id && atomic_load(&pending_add_calls) == 1, code + 5);
            else CHECK(m->launch.state == UI_LAUNCH_RESULT && m->launch.cloud_off && m->launch.after_cloud == UI_STEP_SKIPPED && !cloud_sync_calls, code + 6);
            /* the game's Off, or Domyślnie under Ustawienia's Off (1.4.3 review: the value this start read, not "not loaded yet"):
             * nothing in the durable queue 1.4.2 would replay after a rollback */
            if (!synced) CHECK(!atomic_load(&pending_add_calls), code + 7);
            ui_bridge_destroy(b); recover_rc = 1;
            /* 3. an upload left pending by an earlier session */
            pending_fake[0] = id; pending_fake_count = 1; memset(&cloud_state, 0, sizeof(cloud_state)); cloud_sync_calls = 0;
            b = cloud_bridge(&o);
            m = settle(b, 0, 12, id);
            for (int i = 0; i < 3; ++i) { clock_ms += UI_PENDING_CLOUD_DELAY_MS; m = frame_sync(b, 0, 12, id, 0); }
            for (int i = 0; i < 100 && !cloud_sync_calls; ++i) { m = frame_sync(b, 0, 12, id, 0); usleep(1000); }   /* mode read afresh */
            if (synced) CHECK(cloud_sync_calls == 1 && cloud_appid == id && cloud_phase == UI_CLOUD_PHASE_AFTER && !m->detail.cloud_off, code + 8);
            else CHECK(!cloud_sync_calls && m->detail.cloud_off == 1, code + 9);
            /* Ustawienia's default turned on again while the app runs: a game on Domyślnie uploads its pending saves now */
            if (cases[k].mode == GAME_CLOUD_DEFAULT && cases[k].global_off) {
                UiIntent on = {UI_INTENT_PREF_CLOUD, 0, 1};
                CHECK(!ui_bridge_intent(b, &on, clock_ms) && !ui_bridge_model(b)->prefs.cloud_off, code + 10);
                for (int i = 0; i < 100 && !cloud_sync_calls; ++i) { clock_ms += 100; m = frame_sync(b, 0, 12, id, 0); usleep(2000); }
                CHECK(cloud_sync_calls == 1 && cloud_appid == id, code + 11);
                for (int i = 0; i < 100 && perf_data[15]; ++i) { m = frame_sync(b, 0, 12, id, 0); usleep(2000); }
                CHECK(get_u32(perf_data + 8) == 1 && !perf_data[15], code + 12);   /* back to the version a v1 reader keeps */
            }
            pending_fake_count = 0;
            ui_bridge_destroy(b);
        }
    atomic_store(&profile_cloud_off_appid, 0u); atomic_store(&profile_cloud_on_appid, 0u); perf_present = 0;
    printf("{\"cloud_default\":true}\n");
    return 0;
}
static void perf_reseal(void)
{
    uint32_t c = 0xffffffffu;
    for (int i = 0; i < 20; ++i) { c ^= perf_data[i]; for (int t = 0; t < 8; ++t) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u))); }
    c = ~c; perf_data[20] = (unsigned char)c; perf_data[21] = (unsigned char)(c >> 8); perf_data[22] = (unsigned char)(c >> 16); perf_data[23] = (unsigned char)(c >> 24);
}
/* 1.4.3 review: (1) an existing ui-perf.bin that cannot be read, is corrupt or of a newer version never turns automatic cloud sync
 * on - games on Domyślnie are paused (notice, "Wstrzymane"), nothing goes to the durable queue 1.4.2 would replay, the file is read
 * again and a choice in Ustawienia writes it anew (a frame-limit change keeps the paused value); (2) a deferred upload decides on
 * the game's mode as stored now: it waits for the editor's unsaved change and its save, and a saved Domyślnie stops an upload the
 * summaries loaded earlier as Włączona would have allowed. */
static int cloud_policy(void)
{
    targets(); installed_count = 0; cloud_ready = 1; launch_ready = 1; preflight_error = start_error = 0;
    UiBridgeOps o = ops();
    o.cloud_pending = fake_cloud_pending; o.cloud_pending_add = fake_cloud_pending_add;
    atomic_store(&profile_cloud_off_appid, 0u); atomic_store(&profile_cloud_on_appid, 0u); profile_exists = 0;
    for (int k = 0; k < 3; ++k) {   /* corrupt (CRC), unreadable (EIO), newer version (valid CRC) */
        int code = 3900 + k * 10;
        perf_cloud(0);
        if (k == 0) perf_data[20] ^= 1; else if (k == 1) perf_read_errno = EIO; else { perf_data[8] = 3; perf_reseal(); }
        recover_rc = 0; memset(&recover_report, 0, sizeof(recover_report)); recover_report.appid = 10003; recover_report.outcome = UI_OUTCOME_CLEAN;
        atomic_store(&pending_add_calls, 0); memset(&cloud_state, 0, sizeof(cloud_state)); cloud_sync_calls = 0; pending_fake_count = 0;
        UiBridge *b = ui_bridge_create(&o);
        signed_in();
        const UiModel *m = NULL; int told = 0;
        for (int i = 0; i < 300; ++i) { m = frame_sync(b, 0, 12, 10003, 0); told |= m->notice == UI_NOTICE_CLOUD_PREFS_UNREADABLE; if (m->launch.state == UI_LAUNCH_RESULT && told) break; usleep(1000); }
        CHECK(m->launch.state == UI_LAUNCH_RESULT && told, code + 1);
        for (int i = 0; i < 40; ++i) { m = frame_sync(b, 0, 12, 10003, 0); usleep(1000); }
        CHECK(m->prefs.cloud_unknown == 1 && m->prefs.cloud_off == 1 && m->launch.cloud_off && m->launch.after_cloud == UI_STEP_SKIPPED &&
              !cloud_sync_calls && !atomic_load(&pending_add_calls), code + 2);
        /* read again later: the file is fine now (Zapisy w chmurze: on) */
        perf_read_errno = 0; perf_cloud(0);
        clock_ms += 30000;
        for (int i = 0; i < 200 && m->prefs.cloud_unknown; ++i) { m = frame_sync(b, 0, 12, 10003, 0); usleep(1000); }
        CHECK(!m->prefs.cloud_unknown && !m->prefs.cloud_off, code + 3);
        ui_bridge_destroy(b); recover_rc = 1;
    }
    {   /* a frame-limit change while unknown writes the paused value; an explicit "Zapisy w chmurze" choice resolves it */
        perf_cloud(0); perf_data[20] ^= 1;
        UiBridge *b = ui_bridge_create(&o);
        signed_in();
        const UiModel *m = settle(b, 0, 12, 10003);
        CHECK(m->prefs.cloud_unknown && m->prefs.cloud_off, 3941);
        UiIntent fps = {UI_INTENT_PREF_FPS_LIMIT, 0, UI_FPS_LIMIT_30};
        CHECK(!ui_bridge_intent(b, &fps, clock_ms) && !ui_bridge_model(b)->prefs.cloud_unknown && ui_bridge_model(b)->prefs.cloud_off, 3942);
        UiPrefs back;   /* the file is read once the save's notice shows (the worker wrote it before: no race with the harness) */
        for (int i = 0; i < 200 && m->notice != UI_NOTICE_SETTINGS_SAVED; ++i) { m = frame_sync(b, 0, 12, 10003, 0); usleep(1000); }
        memset(&back, 0, sizeof(back));
        CHECK(!ui_prefs_perf_decode(perf_data, perf_size, &back) && back.cloud_off == 1 && back.fps_limit == UI_FPS_LIMIT_30, 3943);
        clock_ms += UI_NOTICE_MS; m = frame_sync(b, 0, 12, 10003, 0);   /* the first notice gone */
        UiIntent on = {UI_INTENT_PREF_CLOUD, 0, 1};
        CHECK(m->notice != UI_NOTICE_SETTINGS_SAVED && !ui_bridge_intent(b, &on, clock_ms) && !ui_bridge_model(b)->prefs.cloud_off, 3944);
        for (int i = 0; i < 200 && m->notice != UI_NOTICE_SETTINGS_SAVED; ++i) { m = frame_sync(b, 0, 12, 10003, 0); usleep(1000); }
        memset(&back, 0, sizeof(back));
        CHECK(!ui_prefs_perf_decode(perf_data, perf_size, &back) && !back.cloud_off && back.fps_limit == UI_FPS_LIMIT_30, 3945);
        ui_bridge_destroy(b);
    }
    {   /* missing file: the defaults, the session result is queued and uploaded */
        perf_present = 0; recover_rc = 0; memset(&recover_report, 0, sizeof(recover_report)); recover_report.appid = 10003;
        recover_report.outcome = UI_OUTCOME_CLEAN; atomic_store(&pending_add_calls, 0); memset(&cloud_state, 0, sizeof(cloud_state)); cloud_sync_calls = 0;
        UiBridge *b = ui_bridge_create(&o);
        signed_in();
        const UiModel *m = launch_wait(b, UI_LAUNCH_RESULT);
        for (int i = 0; i < 200 && !cloud_sync_calls; ++i) { m = frame_sync(b, 0, 12, 10003, 0); usleep(1000); }
        CHECK(!m->prefs.cloud_unknown && !m->prefs.cloud_off && atomic_load(&pending_add_calls) == 1 && cloud_sync_calls == 1, 3951);
        ui_bridge_destroy(b); recover_rc = 1;
    }
    {   /* (2) Ustawienia off; a pending upload of a game on Domyślnie waits while the editor holds Włączona unsaved, uploads once saved */
        perf_cloud(1); pending_fake[0] = 10007; pending_fake_count = 1; memset(&cloud_state, 0, sizeof(cloud_state)); cloud_sync_calls = 0;
        cloud_ready = 0;   /* no uploads until the editor is open */
        UiBridge *b = ui_bridge_create(&o);
        signed_in();
        const UiModel *m = settle(b, 0, 12, 10007);
        UiIntent in = {UI_INTENT_PROFILE, 10007, 0};
        CHECK(!ui_bridge_intent(b, &in, clock_ms), 3961);
        for (int i = 0; i < 200 && m->profile.state != UI_PROFILE_READY; ++i) { m = frame_sync(b, 0, 12, 10007, 0); usleep(1000); }
        in = (UiIntent){UI_INTENT_PROFILE_SET, 10007, UI_PROFILE_VALUE(UI_PFIELD_CLOUD, GAME_CLOUD_ON)};
        CHECK(m->profile.state == UI_PROFILE_READY && !ui_bridge_intent(b, &in, clock_ms) && ui_bridge_model(b)->profile.dirty, 3962);
        cloud_ready = 1;
        for (int i = 0; i < 60; ++i) { clock_ms += UI_PENDING_CLOUD_DELAY_MS; m = frame_sync(b, 0, 12, 10007, 0); usleep(1000); }
        CHECK(!cloud_sync_calls, 3963);   /* the unsaved change goes first */
        in = (UiIntent){UI_INTENT_PROFILE_CLOSE, 10007, 0}; (void)ui_bridge_intent(b, &in, clock_ms);
        for (int i = 0; i < 300 && !cloud_sync_calls; ++i) { clock_ms += 100; m = frame_sync(b, 0, 12, 10007, 0); usleep(1000); }
        CHECK(cloud_sync_calls == 1 && cloud_appid == 10007 && cloud_phase == UI_CLOUD_PHASE_AFTER, 3964);
        ui_bridge_destroy(b);
        /* the other way: summaries loaded with Włączona, the game saved back to Domyślnie before the upload could start */
        memset(&cloud_state, 0, sizeof(cloud_state)); cloud_sync_calls = 0; cloud_ready = 0;
        b = ui_bridge_create(&o);
        signed_in();
        m = settle(b, 0, 12, 10007);
        CHECK(atomic_load(&profile_cloud_on_appid) == 10007u && !m->detail.cloud_off, 3965);
        in = (UiIntent){UI_INTENT_PROFILE, 10007, 0}; (void)ui_bridge_intent(b, &in, clock_ms);
        for (int i = 0; i < 200 && m->profile.state != UI_PROFILE_READY; ++i) { m = frame_sync(b, 0, 12, 10007, 0); usleep(1000); }
        in = (UiIntent){UI_INTENT_PROFILE_SET, 10007, UI_PROFILE_VALUE(UI_PFIELD_CLOUD, GAME_CLOUD_DEFAULT)};
        CHECK(m->profile.state == UI_PROFILE_READY && !ui_bridge_intent(b, &in, clock_ms), 3966);
        in = (UiIntent){UI_INTENT_PROFILE_CLOSE, 10007, 0}; (void)ui_bridge_intent(b, &in, clock_ms);
        for (int i = 0; i < 200 && atomic_load(&profile_cloud_on_appid); ++i) { m = frame_sync(b, 0, 12, 10007, 0); usleep(1000); }
        cloud_ready = 1;
        for (int i = 0; i < 100; ++i) { clock_ms += UI_PENDING_CLOUD_DELAY_MS; m = frame_sync(b, 0, 12, 10007, 0); usleep(1000); }
        CHECK(!atomic_load(&profile_cloud_on_appid) && !cloud_sync_calls && m->detail.cloud_off == 1, 3967);
        ui_bridge_destroy(b);
    }
    pending_fake_count = 0; profile_exists = 0; perf_present = 0; perf_read_errno = 0;
    atomic_store(&profile_cloud_off_appid, 0u); atomic_store(&profile_cloud_on_appid, 0u);
    printf("{\"cloud_policy\":true}\n");
    return 0;
}
static int providers(void)
{
    targets(); installed_count = 0; memset(&cloud_state, 0, sizeof(cloud_state)); cloud_ready = 1; cloud_sync_rc = 0; cloud_sync_calls = 0;
    recover_rc = 1; file_present = 0; read_errno = 0; catalog_count = 100; cover_unavailable = 0; cover_wanted = 0;
    UiBridgeOps o = ops();
    o.cloud_pending = fake_cloud_pending; o.epic_status = fake_epic_status; o.epic_command = fake_epic_command;
    memset(&epic_fake, 0, sizeof(epic_fake)); epic_fake.state = UI_EPIC_SIGNED_IN;
    /* 1. No Steam account (state 0): the catalog holds Epic's part alone - names, details, favourites, covers. */
    memset(&net, 0, sizeof(net));
    net.catalog = 1; net.licenses_state = 2; net.catalog_sort = SORT_NAME_ASC; net.licenses_total = net.catalog_matches = catalog_count;
    net.catalog_counts[0] = catalog_count; net.library_providers = 1u << PROVIDER_EPIC; net.provider_games[PROVIDER_EPIC] = catalog_count;
    uint32_t epic_game = GAME_ID(PROVIDER_EPIC, 7);
    pending_fake[0] = 10007; pending_fake[1] = epic_game; pending_fake_count = 2;
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 3500);
    const UiModel *m = settle(b, 0, 12, 10005);
    CHECK(m->library == UI_LIBRARY_READY && m->window_count == 12 && !strcmp(m->window[0].name, "A00000") && m->favorites_loaded, 3501);
    CHECK(m->detail.valid && !strcmp(m->detail.game.name, "B00005") && m->account == UI_ACCOUNT_SIGNED_OUT, 3502);
    char want[40];
    CHECK(!ui_favorites_name(NETWORK_LIBRARY_OTHERS, want) && !strcmp(file_name, want), 3503);
    /* Uploads left from earlier runs: the Epic game's runs (Epic signed in), Steam's waits for a Steam sign-in. */
    CHECK(cloud_sync_calls == 1 && cloud_appid == epic_game, 3504);
    uint32_t ids[2] = {10001, 10002};
    ui_bridge_covers(b, &net, ids, 2, clock_ms);
    CHECK(cover_wanted == 10001, 3505);
    UiIntent fav = {UI_INTENT_FAVORITE, 10003, 0};
    CHECK(ui_bridge_intent(b, &fav, clock_ms) == 0, 3506);
    /* 2. Epic signs out too: no library (signed out); signed in again before its first sync: loading. */
    net.catalog = 0; net.licenses_state = 0; net.library_providers = 0; epic_fake.state = UI_EPIC_SIGNED_OUT;
    m = settle(b, 0, 12, 10005);
    CHECK(m->library == UI_LIBRARY_SIGNED_OUT && !m->favorites_loaded && !m->detail.valid && m->window_count == 0, 3507);
    epic_fake.state = UI_EPIC_SIGNED_IN;
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->library == UI_LIBRARY_LOADING, 3508);
    epic_fake.sync = UI_EPIC_SYNC_FAILED;
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->library == UI_LIBRARY_SIGNED_OUT, 3509);
    ui_bridge_destroy(b);
    /* 3. Offline start (Steam 7 with the saved owner) and Epic's games: the cached names, details and covers. */
    memset(&epic_fake, 0, sizeof(epic_fake)); epic_fake.state = UI_EPIC_RECONNECTING;
    signed_in(); net.auth_state = 7; net.metadata_from_disk = 1; net.library_providers |= 1u << PROVIDER_EPIC;
    pending_fake[0] = 10007; pending_fake[1] = epic_game; pending_fake_count = 2; cloud_sync_calls = 0; cover_wanted = 0;
    b = ui_bridge_create(&o);
    CHECK(b, 3510);
    m = settle(b, 0, 12, 10005);
    CHECK(m->library == UI_LIBRARY_READY && !strcmp(m->window[3].name, "A00003") && m->detail.valid && !strcmp(m->detail.game.name, "B00005") &&
          m->favorites_loaded && !m->online && m->account == UI_ACCOUNT_RECONNECTING, 3511);
    CHECK(cloud_sync_calls == 0, 3512);                  /* uploads need the network: Steam 3, Epic signed in */
    ui_bridge_covers(b, &net, ids, 2, clock_ms);
    CHECK(cover_wanted == 10001, 3513);
    /* 7 without a saved owner is not a known account: Steam's library is not usable. */
    net.auth_steam_id[0] = 0;
    m = settle(b, 0, 12, 10005);
    CHECK(m->library == UI_LIBRARY_SIGNED_OUT && !m->detail.valid && !m->favorites_loaded, 3514);
    ui_bridge_destroy(b);
    pending_fake_count = 0;
    printf("{\"providers\":true}\n");
    return 0;
}
/* 2026-10-29, local games stage 2 (docs/LOCAL_GAMES.md section 11): the cover picker never spins for ever (root cause: a local
 * game's provider was never "online", so the picker was dropped and the screen waited for a listing that never started),
 * the metadata worker's search/rename/notices and the local copy/move/removal intents. */
static uint32_t pick_seen; static int pick_calls, pick_listing, pick_preview;
static void fake_pick(void *c, const NetworkStatus *n, uint32_t appid) { (void)c; (void)n; pick_seen = appid; ++pick_calls; }
static void fake_pick_status(void *c, NetworkPickStatus *out)
{
    (void)c; memset(out, 0, sizeof(*out)); out->appid = pick_seen; out->state = pick_seen ? NET_PICK_READY : NET_PICK_NONE;
    if (pick_seen && pick_listing) out->state = NET_PICK_LISTING;
    if (pick_seen && pick_preview) { out->count = 1; out->items[0].state = COVER_LOADING; }
    if (pick_seen && !GAME_ID_IS_STEAM(pick_seen)) { out->sgdb = NET_SGDB_RATE; out->sgdb_search = 1; snprintf(out->sgdb_title, sizeof(out->sgdb_title), "Ori and the Blind Forest"); }
}
/* 2026-10-29: "Szukaj inną nazwą…" and "Okładki SteamGridDB dla GOG i Epic" reach the images client. */
static char query_seen[128]; static uint32_t query_appid; static int query_calls, auto_calls, auto_on;
static int fake_pick_query(void *c, uint32_t appid, const char *q) { (void)c; query_appid = appid; snprintf(query_seen, sizeof(query_seen), "%s", q); ++query_calls; return 0; }
static void fake_sgdb_auto(void *c, int on) { (void)c; auto_on = on; ++auto_calls; }
static int fake_pick_apply(void *c, const NetworkStatus *n, uint32_t appid, uint32_t index) { (void)c; (void)n; (void)appid; (void)index; return 0; }
static int apply_fake_state; static uint32_t apply_fake_appid;
static int fake_apply_state(void *c, uint32_t *appid, uint32_t *epoch, uint32_t *changed)
{ (void)c; *appid = apply_fake_appid; *epoch = 0; *changed = 0; return apply_fake_state; }
static UiMetaSearch meta_fake; static char meta_query[200], meta_name[300]; static uint32_t meta_appid;
static void fake_meta_status(void *c, UiMetaSearch *out) { (void)c; *out = meta_fake; }
static int fake_meta_search(void *c, uint32_t appid, const char *q) { (void)c; meta_appid = appid; snprintf(meta_query, sizeof(meta_query), "%s", q); return 0; }
static int fake_meta_rename(void *c, uint32_t appid, const char *n) { (void)c; meta_appid = appid; snprintf(meta_name, sizeof(meta_name), "%s", n); return 0; }
static int local_stage2(void)
{
    targets(); installed_count = 0; catalog_count = 100;
    UiBridgeOps o = ops();
    o.cover_pick = fake_pick; o.cover_pick_status = fake_pick_status; o.cover_apply = fake_pick_apply; o.cover_apply_state = fake_apply_state;
    o.cover_pick_query = fake_pick_query; o.cover_sgdb_auto = fake_sgdb_auto; query_calls = auto_calls = 0;
    o.meta_status = fake_meta_status; o.meta_search = fake_meta_search; o.meta_rename = fake_meta_rename;
    signed_in(); net.auth_state = 7;   /* Steam offline (saved session), no Epic */
    memset(&meta_fake, 0, sizeof(meta_fake)); pick_seen = 0; pick_calls = 0;
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 4800);
    const UiModel *m = settle(b, 0, 12, 0);
    uint32_t local = GAME_ID(PROVIDER_LOCAL, 9);
    /* Steam offline: the picker is shown as failed (a final state), never as the endless "Wczytywanie okładek…". */
    UiIntent open = {UI_INTENT_COVER_OPEN, 10005, 0};
    CHECK(ui_bridge_intent(b, &open, clock_ms) == 0, 4801);
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->cover_pick.appid == 10005 && m->cover_pick.state == UI_PICK_FAILED && pick_seen == 0, 4802);
    /* A local game needs no account: the listing is asked for (folder cover, public Steam CDN) and ends READY. */
    clock_ms += UI_NOTICE_MS + 1; m = frame_sync(b, 0, 12, 0, 0);   /* the "offline" notice of Steam's picker is gone */
    UiIntent open_local = {UI_INTENT_COVER_OPEN, local, 0};
    CHECK(ui_bridge_intent(b, &open_local, clock_ms) == 0 && m->notice == UI_NOTICE_NONE, 4803);
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(pick_seen == local && m->cover_pick.appid == local && m->cover_pick.state == UI_PICK_READY, 4804);
    /* 2026-10-29: the title search's state and match reach the model; "Szukaj inną nazwą…" goes to the images client once
     * (trimmed), is kept for the prefill; another game's or a Steam game's name is refused. */
    CHECK(m->cover_pick.sgdb == UI_SGDB_RATE && m->cover_pick.sgdb_search && !strcmp(m->cover_pick.sgdb_title, "Ori and the Blind Forest"), 4830);
    CHECK(ui_bridge_profile_text(b, local, UI_PTEXT_SGDB_QUERY, "  Ori  ", clock_ms) == 0 && !query_calls, 4831);
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(query_calls == 1 && query_appid == local && !strcmp(query_seen, "Ori") && !strcmp(m->cover_pick.query, "Ori"), 4832);
    m = frame_sync(b, 0, 12, 0, 0); CHECK(query_calls == 1 && !strcmp(m->cover_pick.query, "Ori"), 4833);
    CHECK(ui_bridge_profile_text(b, 10005, UI_PTEXT_SGDB_QUERY, "Ori", clock_ms) == 1, 4834);
    CHECK(ui_bridge_profile_text(b, GAME_ID(PROVIDER_EPIC, 3), UI_PTEXT_SGDB_QUERY, "Ori", clock_ms) == 1, 4835);
    CHECK(ui_bridge_profile_text(b, local, UI_PTEXT_SGDB_QUERY, "   ", clock_ms) == 1 && query_calls == 1, 4836);
    UiIntent close = {UI_INTENT_COVER_CLOSE, local, 0};
    CHECK(ui_bridge_intent(b, &close, clock_ms) == 0, 4805);
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->cover_pick.appid == 0 && m->cover_pick.state == UI_PICK_NONE && !m->cover_pick.query[0], 4806);
    /* "Okładki SteamGridDB dla GOG i Epic": saved (ui-prefs v4), handed to the images client once per change. */
    CHECK(!auto_calls && !m->prefs.sgdb_covers, 4837);
    { UiIntent pref = {UI_INTENT_PREF_SGDB_COVERS, 0, 2}; CHECK(ui_bridge_intent(b, &pref, clock_ms) == -1 && errno == EINVAL, 4838); }
    { UiIntent pref = {UI_INTENT_PREF_SGDB_COVERS, 0, 1}; CHECK(ui_bridge_intent(b, &pref, clock_ms) == 0, 4839); }
    m = settle(b, 0, 12, 0);
    CHECK(m->prefs.sgdb_covers == 1 && auto_calls == 1 && auto_on == 1 && prefs_present && get_u32(prefs_data + 8) == 4, 4840);
    m = frame_sync(b, 0, 12, 0, 0); CHECK(auto_calls == 1, 4841);
    { UiIntent pref = {UI_INTENT_PREF_SGDB_COVERS, 0, 0}; CHECK(ui_bridge_intent(b, &pref, clock_ms) == 0, 4842); }
    /* Waits for this save's own notice: the worker finishes it at any time and a later "Zapisano ustawienia" would replace
     * the metadata notices checked below (one notice slot, the newest wins). */
    m = settle(b, 0, 12, 0); CHECK(auto_calls == 2 && auto_on == 0 && get_u32(prefs_data + 8) == 1, 4843);
    /* "Wyszukaj dane gry…" / "Zmień nazwę…": the typed texts reach the worker; never for another provider. */
    CHECK(m->meta_feature == UI_FEATURE_READY, 4807);
    CHECK(ui_bridge_profile_text(b, local, UI_PTEXT_LOCAL_QUERY, "Ori", clock_ms) == 0 && meta_appid == local && !strcmp(meta_query, "Ori"), 4808);
    CHECK(ui_bridge_profile_text(b, local, UI_PTEXT_LOCAL_NAME, "Moja gra", clock_ms) == 0 && !strcmp(meta_name, "Moja gra"), 4809);
    CHECK(ui_bridge_profile_text(b, 10005, UI_PTEXT_LOCAL_NAME, "x", clock_ms) == 1, 4810);
    /* A finished change: one notice ("Zapisano dane gry" / failure). */
    m = frame_sync(b, 0, 12, 0, 0);
    meta_fake.job_epoch = 1; m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->notice == UI_NOTICE_META_SAVED, 4811);
    meta_fake.job_epoch = 2; meta_fake.job_failed = 1; m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->notice == UI_NOTICE_META_FAILED, 4812);
    /* Pick / unmatch / delete of a local game go to the action op; a Steam id is refused. */
    action_calls = 0; action_rc = 0;
    UiIntent pick = {UI_INTENT_META_PICK, local, 2};
    CHECK(ui_bridge_intent(b, &pick, clock_ms) == 0 && action_calls == 1 && last_intent.kind == UI_INTENT_META_PICK && last_intent.value == 2, 4813);
    UiIntent del = {UI_INTENT_LOCAL_DELETE, local, 0};
    CHECK(ui_bridge_intent(b, &del, clock_ms) == 0 && action_calls == 2, 4814);
    m = ui_bridge_model(b);
    CHECK(m->notice == UI_NOTICE_LOCAL_QUEUED, 4815);
    UiIntent bad = {UI_INTENT_META_UNMATCH, 10005, 0};
    CHECK(ui_bridge_intent(b, &bad, clock_ms) == -1 && action_calls == 2, 4816);
    UiIntent copy = {UI_INTENT_LOCAL_COPY, local, STORAGE_ID_INTERNAL};
    CHECK(ui_bridge_intent(b, &copy, clock_ms) == 0 && action_calls == 3 && last_intent.value == STORAGE_ID_INTERNAL, 4817);
    UiIntent nowhere = {UI_INTENT_LOCAL_MOVE, local, STORAGE_ID_USB(5)};   /* absent drive */
    CHECK(ui_bridge_intent(b, &nowhere, clock_ms) == 1 && action_calls == 3, 4818);
    ui_bridge_destroy(b);
    printf("{\"local_stage2\":true}\n");
    return 0;
}
/* "Usuń grę i dane" and "Wyczyść dane odinstalowanych gier…" (docs/GAME_DATA_CLEANUP.md). */
static UiDataClean data_fake; static int data_scans, data_cleans, data_rc, data_errno;
static int fake_data_scan(void *c) { (void)c; ++data_scans; if (data_rc) { errno = data_errno; return -1; } memset(&data_fake, 0, sizeof(data_fake)); data_fake.state = UI_DATA_SCANNING; return 0; }
static int fake_data_clean(void *c) { (void)c; ++data_cleans; if (data_rc) { errno = data_errno; return -1; } data_fake.state = UI_DATA_CLEANING; return 0; }
static void fake_data_status(void *c, UiDataClean *out) { (void)c; *out = data_fake; }
static int data_clean(void)
{
    targets(); installed_count = 0; catalog_count = 100;
    UiBridgeOps o = ops();
    signed_in(); memset(&data_fake, 0, sizeof(data_fake)); data_scans = data_cleans = data_rc = 0;
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 4900);
    const UiModel *m = settle(b, 0, 12, 0);
    /* Without the ops: no feature, the intents are refused with a notice. */
    CHECK(m->data_feature == UI_FEATURE_MISSING, 4901);
    UiIntent scan = {UI_INTENT_DATA_SCAN, 0, 0}, clean = {UI_INTENT_DATA_CLEAN, 0, 0};
    CHECK(ui_bridge_intent(b, &scan, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_UNAVAILABLE && !data_scans, 4902);
    /* The uninstall intent carries the purge value to the action op; anything else is refused. */
    action_calls = 0; action_rc = 0;
    UiIntent un = {UI_INTENT_UNINSTALL, 10004, UI_REMOVE_PURGE};
    CHECK(ui_bridge_intent(b, &un, clock_ms) == 0 && action_calls == 1 && last_intent.kind == UI_INTENT_UNINSTALL && last_intent.value == UI_REMOVE_PURGE &&
          ui_bridge_model(b)->notice == UI_NOTICE_QUEUED, 4903);
    un.value = 0;
    CHECK(ui_bridge_intent(b, &un, clock_ms) == 0 && action_calls == 2 && last_intent.value == 0, 4904);
    un.value = 2;
    CHECK(ui_bridge_intent(b, &un, clock_ms) == -1 && errno == EINVAL && action_calls == 2, 4905);
    uint32_t local = GAME_ID(PROVIDER_LOCAL, 9);
    UiIntent del = {UI_INTENT_LOCAL_DELETE, local, UI_REMOVE_PURGE};
    CHECK(ui_bridge_intent(b, &del, clock_ms) == 0 && action_calls == 3 && last_intent.value == UI_REMOVE_PURGE, 4906);
    del.value = 4;
    CHECK(ui_bridge_intent(b, &del, clock_ms) == -1 && action_calls == 3, 4907);
    ui_bridge_destroy(b);
    /* With the ops: scan -> READY "3 gry, 2 GB" -> clean -> CLEANING -> DONE: one notice ("Zwolniono ..."). */
    o.data_scan = fake_data_scan; o.data_clean = fake_data_clean; o.data_status = fake_data_status;
    b = ui_bridge_create(&o);
    CHECK(b, 4910);
    m = settle(b, 0, 12, 0);
    CHECK(m->data_feature == UI_FEATURE_READY && m->data_clean.state == UI_DATA_IDLE, 4911);
    CHECK(ui_bridge_intent(b, &clean, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_DATA_EMPTY && !data_cleans, 4912);   /* nothing scanned */
    CHECK(ui_bridge_intent(b, &scan, clock_ms) == 0 && data_scans == 1 && ui_bridge_model(b)->data_clean.state == UI_DATA_SCANNING, 4913);
    CHECK(ui_bridge_intent(b, &scan, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_BUSY && data_scans == 1, 4914);
    data_fake.state = UI_DATA_READY; data_fake.games = 3; data_fake.bytes = 2ull << 30;
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->data_clean.state == UI_DATA_READY && m->data_clean.games == 3 && m->data_clean.bytes == 2ull << 30, 4915);
    CHECK(ui_bridge_intent(b, &clean, clock_ms) == 0 && data_cleans == 1 && ui_bridge_model(b)->data_clean.state == UI_DATA_CLEANING, 4916);
    data_fake.done = 2; data_fake.freed = 1ull << 30;
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->data_clean.state == UI_DATA_CLEANING && m->data_clean.done == 2, 4917);
    data_fake.state = UI_DATA_DONE; data_fake.done = 3; data_fake.freed = 2ull << 30;
    clock_ms += UI_NOTICE_MS + 1;
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->notice == UI_NOTICE_DATA_CLEANED && m->data_clean.freed == 2ull << 30, 4918);
    clock_ms += UI_NOTICE_MS + 1;
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->notice == UI_NOTICE_NONE, 4919);   /* once */
    /* A removal that left something: the failure notice; a refused start keeps the state. */
    data_fake.state = UI_DATA_READY; data_fake.games = 1; m = frame_sync(b, 0, 12, 0, 0);
    CHECK(ui_bridge_intent(b, &clean, clock_ms) == 0, 4920);
    data_fake.state = UI_DATA_DONE; data_fake.failed = 1; m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->notice == UI_NOTICE_DATA_FAILED, 4921);
    data_rc = 1; data_errno = EBUSY;
    CHECK(ui_bridge_intent(b, &scan, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_BUSY, 4922);
    ui_bridge_destroy(b);
    printf("{\"data_clean\":true}\n");
    return 0;
}
/* 2026-12-13 Ustawienia "Runtime" / "Aktualizacja aplikacji" (system_update.c behind ops.system_*). */
#define APP_UPDATE_E_JOURNAL_TEST (-21)   /* APP_UPDATE_E_JOURNAL (app_update.h is not linked here) */
static UiSysUpdate sys_fake; static uint32_t sys_commands[16]; static unsigned sys_count; static int sys_rc, sys_errno;
static void fake_sys_status(void *c, UiSysUpdate *out) { (void)c; *out = sys_fake; }
static int sys_fast_fail;   /* 1.4.3 review: the runtime job fails before the bridge reads its state (never seen RUNNING) */
/* A runtime job ends (system_update.c: rt_state and its own record rt_end_*, counted by rt_end_seq). */
static void sys_end(int state, int error_class) { sys_fake.busy = 0; sys_fake.rt_state = sys_fake.rt_end_state = (uint8_t)state; sys_fake.rt_end_class = (uint8_t)error_class; ++sys_fake.rt_end_seq; }
static char sys_install_version[16], sys_install_sha[65];
static int fake_sys_install(void *c, const char *version, const char *sha)
{ (void)c; if (sys_rc) { errno = sys_errno; return -1; } snprintf(sys_install_version, 16, "%s", version); snprintf(sys_install_sha, 65, "%s", sha); sys_fake.busy = 1; return 0; }
static int fake_sys_command(void *c, uint32_t value)
{
    (void)c; if (sys_count < 16) sys_commands[sys_count++] = value;
    if (sys_rc) { errno = sys_errno; return -1; }
    int command = (int)(value & 0xffu);
    if (command == UI_SYS_CMD_STARTUP) { sys_fake.busy = 1; sys_fake.rt_state = UI_RTF_CHECKING; sys_fake.up_state = UI_UPD_CHECKING; }
    else if (command == UI_SYS_CMD_CHECK) { sys_fake.busy = 1; sys_fake.up_state = UI_UPD_CHECKING; }
    else if (command == UI_SYS_CMD_RUNTIME) { sys_fake.busy = 1; sys_fake.rt_state = UI_RTF_RUNNING; if (sys_fast_fail) sys_end(UI_RTF_FAILED, UI_SYSERR_BUSY); }
    return 0;
}
static int system_jobs(void)
{
    targets(); installed_count = 0; catalog_count = 100; launch_ready = 1; recover_rc = 1; preflight_error = start_error = 0;
    memset(&cloud_state, 0, sizeof(cloud_state)); cloud_ready = 1; cloud_sync_rc = 0;
    UiBridgeOps o = ops();
    signed_in(); memset(&sys_fake, 0, sizeof(sys_fake)); sys_count = 0; sys_rc = 0;
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 5000);
    const UiModel *m = settle(b, 0, 12, 0);
    UiIntent check = {UI_INTENT_SYSTEM, 0, UI_SYS_CMD(UI_SYS_CMD_CHECK, 0)};
    /* Without the ops: no feature (no rows), the intent is refused. */
    CHECK(m->system.feature == UI_FEATURE_MISSING && ui_bridge_intent(b, &check, clock_ms) == 1 &&
          ui_bridge_model(b)->notice == UI_NOTICE_UNAVAILABLE, 5001);
    ui_bridge_destroy(b);
    o.system_status = fake_sys_status; o.system_command = fake_sys_command; o.system_install = fake_sys_install;
    sys_fake.feature = UI_FEATURE_READY;
    sys_fake.data_access = (UiDataAccess){201, I18N_STATE_STORAGE_NO_REPLY, 54, "14.42"};
    b = ui_bridge_create(&o);
    m = settle(b, 0, 12, 0);
    clock_ms += 60001; m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->system.data_access.stage == 201 && sys_count == 0, 50010);
    ui_bridge_destroy(b);
    sys_fake.data_access = (UiDataAccess){0};
    b = ui_bridge_create(&o);
    m = settle(b, 0, 12, 0);   /* ~3.2 s: the preferences are loaded, the start-up check waits UI_SYSTEM_START_MS */
    CHECK(m->system.feature == UI_FEATURE_READY && m->prefs.state == UI_PREFS_LOADED && sys_count == 0, 5002);
    for (int i = 0; i < 100 && !sys_count; ++i) m = frame_sync(b, 0, 12, 0, 0);
    CHECK(sys_count == 1 && sys_commands[0] == UI_SYS_CMD(UI_SYS_CMD_STARTUP, 0) && m->system.up_state == UI_UPD_CHECKING, 5003);
    for (int i = 0; i < 300; ++i) m = frame_sync(b, 0, 12, 0, 0);
    CHECK(sys_count == 1, 5004);   /* once */
    /* No network yet: retried UI_SYSTEM_RETRY_MS later (a plain check), at most three tries. */
    sys_fake.busy = 0; sys_fake.up_state = UI_UPD_FAILED; sys_fake.up_error_class = UI_SYSERR_NETWORK; m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->notice != UI_NOTICE_UPDATE_FAILED && sys_count == 1, 5005);   /* the start-up check fails quietly */
    clock_ms += 60001; m = frame_sync(b, 0, 12, 0, 0);
    CHECK(sys_count == 2 && sys_commands[1] == UI_SYS_CMD(UI_SYS_CMD_CHECK, 0), 5006);
    /* It finds an update: one notice pointing to Ustawienia. */
    sys_fake.busy = 0; sys_fake.up_state = UI_UPD_AVAILABLE; snprintf(sys_fake.up_version, sizeof(sys_fake.up_version), "9.9.9");
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->notice == UI_NOTICE_UPDATE_AVAILABLE && !strcmp(m->system.up_version, "9.9.9"), 5007);
    /* A check of the player: no "available" notice, a failure says so; a busy service: "Trwa inna operacja". */
    clock_ms += UI_NOTICE_MS + 1; m = frame_sync(b, 0, 12, 0, 0);
    CHECK(ui_bridge_intent(b, &check, clock_ms) == 0 && sys_count == 3 && ui_bridge_model(b)->system.up_state == UI_UPD_CHECKING, 5008);
    sys_fake.busy = 0; sys_fake.up_state = UI_UPD_AVAILABLE; m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->notice == UI_NOTICE_NONE, 5009);
    CHECK(ui_bridge_intent(b, &check, clock_ms) == 0, 5010);
    sys_fake.busy = 0; sys_fake.up_state = UI_UPD_FAILED; sys_fake.up_error_class = UI_SYSERR_LIMIT; m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->notice == UI_NOTICE_UPDATE_FAILED, 5011);
    UiIntent automatic = {UI_INTENT_SYSTEM, 0, UI_SYS_CMD_RUNTIME_AUTO};
    sys_rc = 1; sys_errno = EPERM;
    CHECK(ui_bridge_intent(b, &automatic, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_UPDATE_FAILED, 50120);
    sys_errno = EBUSY;
    CHECK(ui_bridge_intent(b, &automatic, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_UPDATE_FAILED, 50121);
    CHECK(ui_bridge_intent(b, &check, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_BUSY, 5012);
    sys_rc = 0;
    /* The runtime download: started notice, the end shows "Runtime gotowy" once. */
    UiIntent rt = {UI_INTENT_SYSTEM, 0, UI_SYS_CMD(UI_SYS_CMD_RUNTIME, 0)};
    CHECK(ui_bridge_intent(b, &rt, clock_ms) == 0 && ui_bridge_model(b)->notice == UI_NOTICE_STARTED &&
          ui_bridge_model(b)->system.rt_state == UI_RTF_RUNNING, 5013);
    m = frame_sync(b, 0, 12, 0, 0);
    sys_fake.restart_pending = UI_RESTART_RUNTIME; sys_end(UI_RTF_OK, 0); m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->notice == UI_NOTICE_RUNTIME_INSTALLED, 5014);
    CHECK(m->system_rt_ended == UI_RT_ENDED_NONE, 50145);   /* 1.4.3: the restart it needs is the top bar's line (restart_pending) */
    sys_fake.restart_pending = 0;
    /* 1.4.2: only the template was added (no restart pending): "Runtime ready", games may start at once. */
    CHECK(ui_bridge_intent(b, &rt, clock_ms) == 0, 50140);
    sys_end(UI_RTF_OK, 0); m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->notice == UI_NOTICE_RUNTIME_READY, 50141);
    /* 1.4.3: the top bar says "Runtime gotowy" for UI_RT_ENDED_MS, then nothing */
    CHECK(m->system_rt_ended == UI_RT_ENDED_READY, 50142);
    clock_ms += UI_RT_ENDED_MS - 100; m = frame_sync(b, 0, 12, 0, 0); CHECK(m->system_rt_ended == UI_RT_ENDED_READY, 50143);
    clock_ms += 200; m = frame_sync(b, 0, 12, 0, 0); CHECK(m->system_rt_ended == UI_RT_ENDED_NONE, 50144);
    CHECK(ui_bridge_intent(b, &rt, clock_ms) == 0, 5015);
    sys_end(UI_RTF_FAILED, UI_SYSERR_NETWORK); m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->notice == UI_NOTICE_RUNTIME_FAILED, 5016);
    CHECK(m->system_rt_ended == UI_RT_ENDED_FAILED, 50160);
    /* 1.4.3 review: a retry that fails before the bridge saw it RUNNING - the old end leaves at the start, the new one is consumed
     * by its sequence number (no stale "ready" / "failed" from the last job) */
    clock_ms += UI_NOTICE_MS + 1; sys_end(UI_RTF_OK, 0); m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->system_rt_ended == UI_RT_ENDED_READY, 50161);
    sys_fast_fail = 1;
    CHECK(ui_bridge_intent(b, &rt, clock_ms) == 0 && ui_bridge_model(b)->notice == UI_NOTICE_STARTED && ui_bridge_model(b)->system_rt_ended == UI_RT_ENDED_NONE, 50162);
    sys_fast_fail = 0; m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->notice == UI_NOTICE_RUNTIME_FAILED && m->system_rt_ended == UI_RT_ENDED_FAILED && m->system.rt_end_class == UI_SYSERR_BUSY, 50163);
    m = frame_sync(b, 0, 12, 0, 0); CHECK(m->system_rt_ended == UI_RT_ENDED_FAILED, 50164);   /* consumed once */
    /* a failure after its commit: the restart (its recovery) is the top bar's line, not a "failed" banner beside it */
    CHECK(ui_bridge_intent(b, &rt, clock_ms) == 0, 50165);
    sys_fake.restart_pending = UI_RESTART_RUNTIME; sys_fake.rt_end_recover = 1; sys_end(UI_RTF_FAILED, UI_SYSERR_SPACE); m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->notice == UI_NOTICE_RUNTIME_FAILED && m->system_rt_ended == UI_RT_ENDED_NONE && m->system.rt_end_recover, 50166);
    sys_fake.restart_pending = 0; sys_fake.rt_end_recover = 0;
    sys_end(UI_RTF_FAILED, UI_SYSERR_SPACE); m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->notice == UI_NOTICE_NO_SPACE, 50167);
    clock_ms += UI_NOTICE_MS + 1; m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->notice == UI_NOTICE_NONE, 50168);
    /* A cancel: no notice for the request, one "cancelled" from the job's result; no "failed" notice beside it. */
    clock_ms += UI_NOTICE_MS + 1; m = frame_sync(b, 0, 12, 0, 0);
    CHECK(ui_bridge_intent(b, &rt, clock_ms) == 0, 5020);
    m = frame_sync(b, 0, 12, 0, 0); clock_ms += UI_NOTICE_MS + 1; m = frame_sync(b, 0, 12, 0, 0);
    UiIntent cancel = {UI_INTENT_SYSTEM, 0, UI_SYS_CMD(UI_SYS_CMD_CANCEL, 0)};
    CHECK(ui_bridge_intent(b, &cancel, clock_ms) == 0 && ui_bridge_model(b)->notice == UI_NOTICE_NONE, 5021);
    sys_fake.cancelled_seq = 1; sys_end(UI_RTF_CANCELLED, UI_SYSERR_CANCELLED); m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->notice == UI_NOTICE_CANCELLED, 5022);
    CHECK(m->system_rt_ended == UI_RT_ENDED_NONE, 50220);   /* a new job cleared the last end; a cancel adds none (its notice says it) */
    /* The confirmed install goes with the question's version and SHA-256 (the install text); a change meanwhile: refused,
     * app_shell asks again (system_stale). A malformed text is refused before the service. */
    uint32_t stale = m->system_stale;
    char text[96]; snprintf(text, sizeof(text), "1.3.1 %064d", 3);
    CHECK(ui_bridge_profile_text(b, 0, UI_PTEXT_UPDATE_INSTALL, text, clock_ms) == 0 && !strcmp(sys_install_version, "1.3.1") && sys_install_sha[63] == '3', 5023);
    sys_rc = 1; sys_errno = ESTALE;
    CHECK(ui_bridge_profile_text(b, 0, UI_PTEXT_UPDATE_INSTALL, text, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_UPDATE_CHANGED &&
          ui_bridge_model(b)->system_stale == stale + 1, 5028);
    sys_rc = 0;
    CHECK(ui_bridge_profile_text(b, 0, UI_PTEXT_UPDATE_INSTALL, "1.3.1 abc", clock_ms) == -1 && errno == EINVAL, 5029);
    sys_fake.busy = 0;
    /* Game starts: refused while a job runs (busy) and while a restart is pending - in the bridge, not only in app_shell. */
    UiIntent play = {UI_INTENT_PLAY, 10003, 0};
    sys_fake.busy = 1; m = frame_sync(b, 0, 12, 10003, 0);
    CHECK(ui_bridge_intent(b, &play, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_BUSY && ui_bridge_model(b)->launch.state == UI_LAUNCH_IDLE, 5024);
    sys_fake.busy = 0; sys_fake.restart_pending = UI_RESTART_RUNTIME; sys_fake.restart_seq = 1; m = frame_sync(b, 0, 12, 10003, 0);
    CHECK(ui_bridge_intent(b, &play, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_RESTART_REQUIRED && ui_bridge_model(b)->launch.state == UI_LAUNCH_IDLE, 5025);
    sys_fake.restart_pending = UI_RESTART_RESUME; sys_fake.resume_error = APP_UPDATE_E_JOURNAL_TEST; m = frame_sync(b, 0, 12, 10003, 0);
    CHECK(ui_bridge_intent(b, &play, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_RESTART_REQUIRED, 5026);
    sys_fake.restart_pending = 0; sys_fake.resume_error = 0;
    /* A start queued behind the Cloud step is dropped when a job began meanwhile: the launch fails as busy, nothing starts. */
    clock_ms += UI_NOTICE_MS + 1; m = frame_sync(b, 0, 12, 10003, 0);
    CHECK(!ui_bridge_intent(b, &play, clock_ms), 5030);
    m = launch_wait(b, UI_LAUNCH_CLOUD);
    CHECK(m->launch.state == UI_LAUNCH_CLOUD, 5031);
    m = frame_sync(b, 0, 12, 10003, 0);   /* the Cloud sync before the game starts */
    sys_fake.busy = 1; cloud_state.state = UI_CLOUD_DONE;
    m = launch_wait(b, UI_LAUNCH_FAILED);
    CHECK(m->launch.state == UI_LAUNCH_FAILED && m->launch.error == UI_LAUNCH_E_BUSY, 5032);
    sys_fake.busy = 0; memset(&cloud_state, 0, sizeof(cloud_state));
    ui_bridge_destroy(b);
    /* 1.4.3 review: a runtime job started before the delayed start-up check ends when that check is due - its end is recorded
     * before the check starts (which rewrites rt_state): the failure banner and notice stay. */
    memset(&sys_fake, 0, sizeof(sys_fake)); sys_fake.feature = UI_FEATURE_READY; sys_count = 0; sys_rc = 0;
    b = ui_bridge_create(&o);
    m = settle(b, 0, 12, 0);
    CHECK(sys_count == 0 && ui_bridge_intent(b, &rt, clock_ms) == 0 && sys_count == 1, 5040);
    for (int i = 0; i < 300; ++i) m = frame_sync(b, 0, 12, 0, 0);
    CHECK(sys_count == 1, 5041);   /* the check waits for the job */
    sys_end(UI_RTF_FAILED, UI_SYSERR_NETWORK); m = frame_sync(b, 0, 12, 0, 0);
    CHECK(sys_count == 2 && (sys_commands[1] & 0xffu) == UI_SYS_CMD_STARTUP && m->system.rt_state == UI_RTF_CHECKING, 5042);   /* the test channel saved above */
    CHECK(m->notice == UI_NOTICE_RUNTIME_FAILED && m->system_rt_ended == UI_RT_ENDED_FAILED && m->system.rt_end_state == UI_RTF_FAILED &&
          m->system.rt_end_class == UI_SYSERR_NETWORK, 5043);
    ui_bridge_destroy(b);
    /* A start command refused three times (a job of the player each time): no start-up check in this run. */
    memset(&sys_fake, 0, sizeof(sys_fake)); sys_fake.feature = UI_FEATURE_READY; sys_count = 0; sys_rc = 1; sys_errno = EBUSY;
    b = ui_bridge_create(&o);
    m = settle(b, 0, 12, 0);
    for (int i = 0; i < 2000; ++i) m = frame_sync(b, 0, 12, 0, 0);
    CHECK(sys_count == 3, 5027);
    sys_rc = 0;
    ui_bridge_destroy(b);
    memset(&sys_fake,0,sizeof(sys_fake));sys_fake.feature=UI_FEATURE_READY;sys_fake.valve.enabled=1;sys_count=0;
    b=ui_bridge_create(&o);m=settle(b,0,12,0);
    for(int i=0;i<100&&sys_count<2;i++)m=frame_sync(b,0,12,0,0);
    CHECK(sys_count==2&&sys_commands[0]==UI_SYS_CMD_VALVE_LOCAL&&sys_fake.busy,5050);
    sys_fake.busy=0;sys_fake.up_state=UI_UPD_CURRENT;
    for(int i=0;i<100;i++)m=frame_sync(b,0,12,0,0);
    CHECK(sys_count==3&&sys_commands[2]==UI_SYS_CMD_VALVE_AUTO,5051);
    UiIntent apply={UI_INTENT_SYSTEM,0,UI_VALVE_DECISION(UI_SYS_CMD_VALVE_INSTALL,5)};
    ((UiModel *)m)->steam_panel.busy=1;
    CHECK(ui_bridge_intent(b,&apply,clock_ms)==1&&sys_count==3,5052);
    ((UiModel *)m)->steam_panel.busy=0;((UiModel *)m)->launch.state=UI_LAUNCH_PREFLIGHT;
    CHECK(ui_bridge_intent(b,&apply,clock_ms)==1&&sys_count==3,5053);
    ((UiModel *)m)->launch.state=UI_LAUNCH_IDLE;
    CHECK(!ui_bridge_intent(b,&apply,clock_ms)&&sys_commands[3]==apply.value,5054);
    ui_bridge_destroy(b);
    printf("{\"system\":true}\n");
    return 0;
}
static const UiModel *notice_wait(UiBridge *b, int code)
{
    const UiModel *m = NULL;
    for (int i = 0; i < 300; ++i) { m = frame_sync(b, 0, 12, 10003, 0); if (m->notice == code) break; usleep(2000); }
    return m;
}
/* Integration (step 2): preparation progress and failure detail, cancel, the
 * launch asked by the app's arguments and Home tiles (manual + after install). */
static int pipeline(void)
{
    targets(); installed_count = 0; memset(&cloud_state, 0, sizeof(cloud_state)); cloud_ready = 1; launch_ready = 1; tile_ready = 1;
    cloud_sync_rc = 0; preflight_error = start_error = 0; recover_rc = 1; prefs_present = 0;
    UiBridgeOps o = ops();
    o.launch_progress = fake_launch_progress; o.launch_cancel = fake_launch_cancel; o.launch_auto = fake_launch_auto;
    o.tile_create = fake_tile_create; o.tile_wanted = fake_tile_wanted;
    UiBridge *b = ui_bridge_create(&o);
    signed_in();
    const UiModel *m = settle(b, 0, 12, 10003);
    CHECK(auto_calls > 0, 400);                                         /* polled, nothing asked */
    /* progress of the preparation is mirrored while it runs */
    pthread_mutex_lock(&fake_lock); memset(&fake_progress, 0, sizeof(fake_progress));
    fake_progress.stage = UI_LAUNCH_STAGE_PREFIX; fake_progress.done = 50; fake_progress.total = 200; pthread_mutex_unlock(&fake_lock);
    launch_delay_ms = 80;
    UiIntent in = {UI_INTENT_PLAY, 10003, 0};
    CHECK(!ui_bridge_intent(b, &in, clock_ms), 401);
    m = frame_sync(b, 0, 12, 10003, 0);
    CHECK(m->launch.state == UI_LAUNCH_PREFLIGHT && m->launch.stage == UI_LAUNCH_STAGE_PREFIX && m->launch.stage_done == 50 &&
          m->launch.stage_total == 200 && !m->launch.reason[0], 402);
    /* cancel asks the running preparation to stop */
    in.kind = UI_INTENT_LAUNCH_CANCEL;
    CHECK(!ui_bridge_intent(b, &in, clock_ms) && cancel_calls == 1 && ui_bridge_model(b)->launch.state == UI_LAUNCH_IDLE, 403);
    m = settle(b, 0, 12, 10003);
    CHECK(m->launch.state == UI_LAUNCH_IDLE, 404);
    launch_delay_ms = 0;
    /* a failed preparation carries its stage and the Polish detail line */
    pthread_mutex_lock(&fake_lock); memset(&fake_progress, 0, sizeof(fake_progress)); fake_progress.stage = UI_LAUNCH_STAGE_DRM;
    snprintf(fake_progress.reason, sizeof(fake_progress.reason), "niewspierane: SteamStub 2.1 (x86)");
    i18n_code_set(&fake_progress.reason_code, I18N_MOD_GAME_NOTE_STEAMSTUB);   /* docs/I18N.md section 9: the detail as a code */
    i18n_code_str(&fake_progress.reason_code, "variant", "2.1"); i18n_code_str(&fake_progress.reason_code, "arch", "x86");
    pthread_mutex_unlock(&fake_lock);
    preflight_error = UI_LAUNCH_E_DRM;
    in.kind = UI_INTENT_PLAY; (void)ui_bridge_intent(b, &in, clock_ms);
    m = launch_wait(b, UI_LAUNCH_FAILED);
    CHECK(m->launch.error == UI_LAUNCH_E_DRM && m->launch.stage == UI_LAUNCH_STAGE_DRM && !m->launch.stage_total &&
          !strcmp(m->launch.reason, "niewspierane: SteamStub 2.1 (x86)") && cancel_calls == 1, 405);
    {   /* the code reaches the model and resolves in either language */
        char pl[96], en[96];
        CHECK(i18n_code_key(&m->launch.reason_code) == I18N_MOD_GAME_NOTE_STEAMSTUB && i18n_code_builtin(I18N_LANG_PL, &m->launch.reason_code, pl, sizeof(pl)) > 0 &&
              !strcmp(pl, "niewspierane: SteamStub 2.1 (x86)") && i18n_code_builtin(I18N_LANG_EN, &m->launch.reason_code, en, sizeof(en)) > 0 &&
              strstr(en, "SteamStub 2.1 (x86)") && strcmp(en, pl), 4051);
    }
    pthread_mutex_lock(&fake_lock);fake_progress.online_stage=SO_STAGE_LINK;
    i18n_code_set(&fake_progress.reason_code,I18N_ONLINE_LIBRARY_LINK);pthread_mutex_unlock(&fake_lock);
    preflight_error=UI_LAUNCH_E_STEAMWORKS;
    in.kind=UI_INTENT_LAUNCH_RETRY;CHECK(!ui_bridge_intent(b,&in,clock_ms),4052);
    m=launch_wait(b,UI_LAUNCH_FAILED);
    CHECK(m->launch.online_stage==120&&m->last_launch_codes.online_stage==120&&
          i18n_code_key(&m->launch.reason_code)==I18N_ONLINE_LIBRARY_LINK,4053);
    /* a retry starts clean; a Cloud failure never shows a stale detail */
    preflight_error = 0;
    in.kind = UI_INTENT_LAUNCH_RETRY; CHECK(!ui_bridge_intent(b, &in, clock_ms) && !ui_bridge_model(b)->launch.reason[0] &&
                                            !ui_bridge_model(b)->launch.reason_code.id, 406);
    m = launch_wait(b, UI_LAUNCH_CLOUD); m = frame_sync(b, 0, 12, 10003, 0);
    CHECK(!m->launch.stage, 407);
    cloud_state.state = UI_CLOUD_FAILED;
    m = launch_wait(b, UI_LAUNCH_FAILED);
    CHECK(m->launch.error == UI_LAUNCH_E_CLOUD && !m->launch.reason[0] && !m->launch.online_stage && !m->last_launch_codes.online_stage, 408);
    /* the start step's failure detail (profiles.lst full) */
    pthread_mutex_lock(&fake_lock); memset(&fake_progress, 0, sizeof(fake_progress)); fake_progress.stage = UI_LAUNCH_STAGE_START;
    snprintf(fake_progress.reason, sizeof(fake_progress.reason), "Usuń nieużywane profile."); pthread_mutex_unlock(&fake_lock);
    start_error = UI_LAUNCH_E_LIBRARY_FULL;
    in.kind = UI_INTENT_LAUNCH_SKIP_CLOUD; CHECK(!ui_bridge_intent(b, &in, clock_ms), 409);
    m = launch_wait(b, UI_LAUNCH_FAILED);
    CHECK(m->launch.error == UI_LAUNCH_E_LIBRARY_FULL && m->launch.stage == UI_LAUNCH_STAGE_START &&
          !strcmp(m->launch.reason, "Usuń nieużywane profile."), 410);
    in.kind = UI_INTENT_LAUNCH_CLOSE; (void)ui_bridge_intent(b, &in, clock_ms);
    CHECK(m->launch.state == UI_LAUNCH_IDLE && m->last_launch_appid == 10003 &&
          m->last_launch_codes.stage == UI_LAUNCH_STAGE_START && m->last_launch_codes.error == UI_LAUNCH_E_LIBRARY_FULL, 4101);
    start_error = 0; cloud_state.state = UI_CLOUD_IDLE;
    pthread_mutex_lock(&fake_lock); memset(&fake_progress, 0, sizeof(fake_progress)); pthread_mutex_unlock(&fake_lock);
    /* Home tile from the details: the cover on screen goes with it; the result is a notice */
    m = settle(b, 0, 12, 10003);
    uint32_t want[1] = {10003};
    for (int i = 0; i < 50 && ui_bridge_cover(b, 10003, NULL) != COVER_READY; ++i) { ui_bridge_covers(b, &net, want, 1, clock_ms); m = frame_sync(b, 0, 12, 10003, 0); }
    tile_rc = 1; tile_delay_ms = 40;
    in.kind = UI_INTENT_TILE; in.appid = 10003;
    CHECK(!ui_bridge_intent(b, &in, clock_ms), 411);
    CHECK(ui_bridge_intent(b, &in, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_BUSY, 412);   /* one tile job at a time */
    m = notice_wait(b, UI_NOTICE_TILE_PENDING);
    pthread_mutex_lock(&fake_lock);
    CHECK(m->notice == UI_NOTICE_TILE_PENDING && tile_calls == 1 && tile_appid == 10003 && tile_name[0] && tile_cover_seen, 413);
    pthread_mutex_unlock(&fake_lock);
    tile_delay_ms = 0; tile_rc = 0;
    CHECK(!ui_bridge_intent(b, &in, clock_ms), 414);
    m = notice_wait(b, UI_NOTICE_TILE_CREATED);
    CHECK(m->notice == UI_NOTICE_TILE_CREATED && tile_count() == 2, 415);
    tile_rc = -1; tile_errno = EACCES;
    (void)ui_bridge_intent(b, &in, clock_ms);
    m = notice_wait(b, UI_NOTICE_TILE_NO_DATA);
    CHECK(m->notice == UI_NOTICE_TILE_NO_DATA, 416);
    tile_errno = EIO;
    (void)ui_bridge_intent(b, &in, clock_ms);
    m = notice_wait(b, UI_NOTICE_TILE_FAILED);
    CHECK(m->notice == UI_NOTICE_TILE_FAILED, 417);
    tile_rc = 0;
    /* "tile after install": only while the preference is on */
    int before = tile_count();
    wanted_appid = 10004;
    m = settle(b, 0, 12, 10003);
    CHECK(tile_count() == before && !wanted_appid, 418);                  /* consumed, preference off */
    UiIntent pref = {UI_INTENT_PREF_TILES, 0, UI_TILES_AFTER_INSTALL};
    CHECK(!ui_bridge_intent(b, &pref, clock_ms), 419);
    m = frame_sync(b, 0, 12, 10003, 0);
    CHECK(m->prefs.tiles == UI_TILES_AFTER_INSTALL, 419);
    wanted_appid = 10004;
    m = notice_wait(b, UI_NOTICE_TILE_CREATED);
    pthread_mutex_lock(&fake_lock);
    CHECK(tile_calls == before + 1 && tile_appid == 10004 && !strcmp(tile_name, "B00004"), 420);
    pthread_mutex_unlock(&fake_lock);
    /* without the tile feature: unavailable */
    tile_ready = 0;
    m = frame_sync(b, 0, 12, 10003, 0);
    CHECK(ui_bridge_intent(b, &in, clock_ms) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_UNAVAILABLE, 421);
    tile_ready = 1;
    ui_bridge_destroy(b);
    /* the launch asked by the app's arguments starts once signed in, exactly once */
    memset(&net, 0, sizeof(net));
    auto_appid = 10003; auto_calls = 0; preflight_calls = 0;
    b = ui_bridge_create(&o);
    m = settle(b, 0, 12, 10003);
    CHECK(m->launch.state == UI_LAUNCH_IDLE && auto_appid == 10003, 422);    /* waits for the account */
    signed_in();
    m = frame_sync(b, 0, 12, 10003, 0);
    CHECK(m->launch.state == UI_LAUNCH_PREFLIGHT && m->launch.appid == 10003 && !strcmp(m->launch.name, "A00003") && !auto_appid, 423);
    m = launch_wait(b, UI_LAUNCH_CLOUD);
    CHECK(preflight_calls == 1, 424);
    in.kind = UI_INTENT_LAUNCH_CANCEL; (void)ui_bridge_intent(b, &in, clock_ms);
    ui_bridge_destroy(b);
    /* ... after the start-up session result and its Cloud upload */
    recover_rc = 0; recover_report.appid = 10005; recover_report.outcome = UI_OUTCOME_CLEAN;
    recover_report.started_at = 1761300000; recover_report.ended_at = 1761300100;
    cloud_sync_rc = 0; cloud_state.state = UI_CLOUD_IDLE;
    auto_appid = 10003;
    b = ui_bridge_create(&o);
    m = launch_wait(b, UI_LAUNCH_RESULT);
    CHECK(m->launch.state == UI_LAUNCH_RESULT && m->launch.appid == 10005 && auto_appid == 10003, 425);
    for (int i = 0; i < 200 && m->launch.after_cloud != UI_STEP_ACTIVE; ++i) { m = frame_sync(b, 0, 12, 10003, 0); usleep(1000); }   /* mode read afresh */
    CHECK(m->launch.state == UI_LAUNCH_RESULT && m->launch.after_cloud == UI_STEP_ACTIVE && auto_appid == 10003, 426);
    cloud_state.state = UI_CLOUD_DONE;
    m = frame_sync(b, 0, 12, 10003, 0);
    m = frame_sync(b, 0, 12, 10003, 0);
    CHECK(m->launch.state == UI_LAUNCH_PREFLIGHT && m->launch.appid == 10003 && !auto_appid, 427);
    in.kind = UI_INTENT_LAUNCH_CANCEL; (void)ui_bridge_intent(b, &in, clock_ms);
    ui_bridge_destroy(b);
    /* launching unavailable: the request is dropped with a notice */
    recover_rc = 1; launch_ready = 0; auto_appid = 10003;
    b = ui_bridge_create(&o);
    m = settle(b, 0, 12, 10003);
    CHECK(m->launch.state == UI_LAUNCH_IDLE && !auto_appid, 428);
    ui_bridge_destroy(b);
    launch_ready = 1; cloud_state.state = UI_CLOUD_IDLE;
    printf("{\"pipeline\":true}\n");
    return 0;
}
static int result(void)
{
    targets(); installed_count = 0; memset(&cloud_state, 0, sizeof(cloud_state)); cloud_ready = 1; launch_ready = 1;
    cloud_sync_rc = -1; cloud_sync_errno = ENOTCONN; cloud_sync_calls = 0;
    recover_rc = 0; recover_report.appid = 10005; recover_report.outcome = UI_OUTCOME_CRASH;
    recover_report.started_at = 1761300000; recover_report.ended_at = 1761303725;
    UiBridgeOps o = ops();
    UiBridge *b = ui_bridge_create(&o);
    memset(&net, 0, sizeof(net));                                 /* start-up: not signed in yet */
    const UiModel *m = launch_wait(b, UI_LAUNCH_RESULT);
    CHECK(m->launch.state == UI_LAUNCH_RESULT && m->launch.appid == 10005 && m->launch.outcome == UI_OUTCOME_CRASH &&
          m->launch.session && m->launch.after_cloud == UI_STEP_PENDING && m->launch.ended_at - m->launch.started_at == 3725, 310);
    m = settle(b, 0, 12, 0);
    CHECK(!cloud_sync_calls && m->launch.after_cloud == UI_STEP_PENDING, 311);   /* waits for the session */
    signed_in();
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(cloud_sync_calls == 1 && cloud_phase == UI_CLOUD_PHASE_AFTER && m->launch.after_cloud == UI_STEP_PENDING && m->launch.name[0], 312);
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(cloud_sync_calls == 1, 313);                                           /* retried later, not every frame */
    cloud_sync_rc = 0; clock_ms += UI_AFTER_CLOUD_RETRY_MS;
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(cloud_sync_calls == 2 && m->launch.after_cloud == UI_STEP_ACTIVE, 314);
    cloud_state.state = UI_CLOUD_DONE;
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->launch.after_cloud == UI_STEP_DONE && m->launch.state == UI_LAUNCH_RESULT, 315);
    UiIntent in = {UI_INTENT_LAUNCH_CLOSE, 10005, 0};
    CHECK(!ui_bridge_intent(b, &in, clock_ms) && ui_bridge_model(b)->launch.state == UI_LAUNCH_IDLE, 316);
    ui_bridge_destroy(b);
    /* nothing pending: no result screen; a session that cannot reach Cloud gives up */
    recover_rc = 1;
    b = ui_bridge_create(&o);
    m = settle(b, 0, 12, 0);
    CHECK(m->launch.state == UI_LAUNCH_IDLE, 317);
    ui_bridge_destroy(b);
    recover_rc = 0; cloud_sync_rc = -1; cloud_sync_errno = ENOTCONN;
    b = ui_bridge_create(&o);
    m = launch_wait(b, UI_LAUNCH_RESULT);
    clock_ms += UI_AFTER_CLOUD_GIVE_UP_MS;
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->launch.after_cloud == UI_STEP_FAILED, 318);
    ui_bridge_destroy(b);
    recover_rc = 1; cloud_sync_rc = 0;
    printf("{\"result\":true}\n");
    return 0;
}

/* ---------- wave 4 review fixes ---------- */
static atomic_int arm_calls, reset_calls;
static void fake_launch_arm(void *c) { (void)c; atomic_fetch_add(&arm_calls, 1); }
static int fake_profile_reset(void *c, uint32_t appid)
{
    (void)c; (void)appid; atomic_fetch_add(&reset_calls, 1);
    pthread_mutex_lock(&fake_lock); profile_load_errno = 0; profile_exists = 0; pthread_mutex_unlock(&fake_lock);
    return 0;
}
static int review_launch(void)
{
    targets(); installed_count = 0; memset(&cloud_state, 0, sizeof(cloud_state)); cloud_ready = 1; launch_ready = 1;
    cloud_sync_rc = 0; preflight_error = start_error = 0; recover_rc = 1; preflight_calls = 0; cancel_calls = 0;
    UiBridgeOps o = ops();
    o.launch_cancel = fake_launch_cancel; o.launch_arm = fake_launch_arm; o.profile_reset = fake_profile_reset;
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 400);
    signed_in();
    const UiModel *m = settle(b, 0, 12, 10003);
    /* A launch cancelled while its preparation waits behind another worker job never runs. */
    profile_load_delay_ms = 300;
    UiIntent in = {UI_INTENT_PROFILE, 10003, 0};
    CHECK(!ui_bridge_intent(b, &in, clock_ms), 401);
    usleep(30000);                                  /* the worker is inside the (slow) profile load */
    in = (UiIntent){UI_INTENT_PLAY, 10003, 0};
    CHECK(!ui_bridge_intent(b, &in, clock_ms) && ui_bridge_model(b)->launch.state == UI_LAUNCH_PREFLIGHT, 402);
    in = (UiIntent){UI_INTENT_LAUNCH_CANCEL, 10003, 0};
    CHECK(!ui_bridge_intent(b, &in, clock_ms) && ui_bridge_model(b)->launch.state == UI_LAUNCH_IDLE, 403);
    m = settle(b, 0, 12, 10003);
    CHECK(preflight_calls == 0 && atomic_load(&arm_calls) == 0 && m->launch.state == UI_LAUNCH_IDLE, 404);
    profile_load_delay_ms = 0;
    /* A live preparation is armed once (an earlier cancel never leaks into it). */
    in = (UiIntent){UI_INTENT_PLAY, 10003, 0};
    CHECK(!ui_bridge_intent(b, &in, clock_ms), 405);
    m = launch_wait(b, UI_LAUNCH_CLOUD);
    CHECK(m->launch.state == UI_LAUNCH_CLOUD && preflight_calls == 1 && atomic_load(&arm_calls) == 1, 406);
    in = (UiIntent){UI_INTENT_LAUNCH_CANCEL, 10003, 0};
    CHECK(!ui_bridge_intent(b, &in, clock_ms), 407);
    /* Exiting during a preparation asks it to stop instead of joining it to the end. */
    launch_delay_ms = 300;
    in = (UiIntent){UI_INTENT_PLAY, 10003, 0};
    CHECK(!ui_bridge_intent(b, &in, clock_ms), 408);
    usleep(50000);
    int cancels = cancel_calls;
    ui_bridge_destroy(b);
    CHECK(cancel_calls == cancels + 1, 409);
    launch_delay_ms = 0;

    printf("{\"review_launch\":true}\n");
    return 0;
}
/* Regression (console, 0e41925d7608): "Grafika" changed in the editor and the game started at
 * once; the preparation read the profile before the editor's save landed. The launch now waits
 * for this game's save (and saves edits still open in the editor first). */
static int profile_launch(void)
{
    targets(); installed_count = 0; memset(&cloud_state, 0, sizeof(cloud_state)); cloud_ready = 1; launch_ready = 1;
    cloud_sync_rc = 0; preflight_error = start_error = 0; recover_rc = 1; preflight_calls = 0; cancel_calls = 0;
    memset(&stored_profile, 0, sizeof(stored_profile)); stored_profile.appid = 10003; stored_profile.mouse_speed = 1200;
    stored_profile.deadzone = 20; stored_profile.preset = GAME_PRESET_XINPUT; profile_exists = 1; profile_saves = profile_loads = 0;
    profile_save_fail = 0; profile_load_errno = 0;
    UiBridgeOps o = ops();
    o.launch_cancel = fake_launch_cancel; o.launch_arm = fake_launch_arm;
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 1000);
    signed_in();
    const UiModel *m = settle(b, 0, 12, 10003);
    UiIntent in = {UI_INTENT_PROFILE, 10003, 0};
    CHECK(!ui_bridge_intent(b, &in, clock_ms), 1001);
    m = settle(b, 0, 12, 10003);
    CHECK(m->profile.state == UI_PROFILE_READY && m->profile.appid == 10003, 1002);
    /* 1. Play while the editor still holds unsaved "Grafika" (menu Play / Home tile over the editor). */
    profile_save_delay_ms = 80;
    in = (UiIntent){UI_INTENT_PROFILE_SET, 10003, UI_PROFILE_VALUE(UI_PFIELD_GRAPHICS, GAME_GRAPHICS_GDI)};
    CHECK(!ui_bridge_intent(b, &in, clock_ms) && ui_bridge_model(b)->profile.dirty, 1003);
    in = (UiIntent){UI_INTENT_PLAY, 10003, 0};
    CHECK(!ui_bridge_intent(b, &in, clock_ms) && ui_bridge_model(b)->launch.state == UI_LAUNCH_PREFLIGHT, 1004);
    CHECK(ui_bridge_model(b)->profile.state == UI_PROFILE_SAVING, 1005);
    in = (UiIntent){UI_INTENT_PROFILE_CLOSE, 10003, 0}; (void)ui_bridge_intent(b, &in, clock_ms);   /* the screen closes as the launch opens */
    m = launch_wait(b, UI_LAUNCH_CLOUD);
    CHECK(m->launch.state == UI_LAUNCH_CLOUD && preflight_calls == 1 && profile_saves == 1, 1006);
    CHECK(preflight_saves == 1 && preflight_graphics == GAME_GRAPHICS_GDI, 1007);
    CHECK(stored_profile.graphics == GAME_GRAPHICS_GDI && (stored_profile.overrides & GAME_OVERRIDE_GRAPHICS) &&
          m->profile.state == UI_PROFILE_NONE, 1008);
    in = (UiIntent){UI_INTENT_LAUNCH_CANCEL, 10003, 0}; CHECK(!ui_bridge_intent(b, &in, clock_ms), 1009);
    /* 2. Leave the editor (save on the worker, slow) and press Play at once: the preparation waits. */
    in = (UiIntent){UI_INTENT_PROFILE, 10003, 0}; (void)ui_bridge_intent(b, &in, clock_ms);
    m = settle(b, 0, 12, 10003);
    CHECK(m->profile.state == UI_PROFILE_READY, 1010);
    in = (UiIntent){UI_INTENT_PROFILE_SET, 10003, UI_PROFILE_VALUE(UI_PFIELD_DDRAW, GAME_DDRAW_WINE)}; CHECK(!ui_bridge_intent(b, &in, clock_ms), 1011);
    in = (UiIntent){UI_INTENT_PROFILE_CLOSE, 10003, 0}; CHECK(!ui_bridge_intent(b, &in, clock_ms), 1012);
    in = (UiIntent){UI_INTENT_PLAY, 10003, 0}; CHECK(!ui_bridge_intent(b, &in, clock_ms), 1013);
    m = launch_wait(b, UI_LAUNCH_CLOUD);
    CHECK(m->launch.state == UI_LAUNCH_CLOUD && preflight_calls == 2 && preflight_saves == 2 && stored_profile.ddraw == GAME_DDRAW_WINE &&
          stored_profile.graphics == GAME_GRAPHICS_GDI, 1014);
    in = (UiIntent){UI_INTENT_LAUNCH_CANCEL, 10003, 0}; CHECK(!ui_bridge_intent(b, &in, clock_ms), 1015);
    /* 3. A launch cancelled while it waits for the save never runs; a failed save does not block the next one. */
    in = (UiIntent){UI_INTENT_PROFILE, 10003, 0}; (void)ui_bridge_intent(b, &in, clock_ms);
    m = settle(b, 0, 12, 10003);
    in = (UiIntent){UI_INTENT_PROFILE_SET, 10003, UI_PROFILE_VALUE(UI_PFIELD_DEADZONE, 40)}; CHECK(!ui_bridge_intent(b, &in, clock_ms), 1016);
    profile_save_delay_ms = 150;
    in = (UiIntent){UI_INTENT_PLAY, 10003, 0}; CHECK(!ui_bridge_intent(b, &in, clock_ms), 1017);
    in = (UiIntent){UI_INTENT_LAUNCH_CANCEL, 10003, 0}; CHECK(!ui_bridge_intent(b, &in, clock_ms), 1018);
    m = settle(b, 0, 12, 10003);
    CHECK(preflight_calls == 2 && profile_saves == 3 && stored_profile.deadzone == 40 && m->launch.state == UI_LAUNCH_IDLE, 1019);
    in = (UiIntent){UI_INTENT_PROFILE_SET, 10003, UI_PROFILE_VALUE(UI_PFIELD_DEADZONE, 50)}; CHECK(!ui_bridge_intent(b, &in, clock_ms), 1020);
    profile_save_fail = 1; profile_save_delay_ms = 20;
    in = (UiIntent){UI_INTENT_PLAY, 10003, 0}; CHECK(!ui_bridge_intent(b, &in, clock_ms), 1021);
    m = launch_wait(b, UI_LAUNCH_CLOUD);
    CHECK(m->launch.state == UI_LAUNCH_CLOUD && preflight_calls == 3 && profile_saves == 4 && stored_profile.deadzone == 40 &&
          m->profile.state == UI_PROFILE_READY && m->profile.dirty, 1022);
    profile_save_fail = 0; profile_save_delay_ms = 0;
    in = (UiIntent){UI_INTENT_LAUNCH_CANCEL, 10003, 0}; (void)ui_bridge_intent(b, &in, clock_ms);
    in = (UiIntent){UI_INTENT_PROFILE_CLOSE, 10003, 0}; (void)ui_bridge_intent(b, &in, clock_ms);
    m = settle(b, 0, 12, 10003);
    CHECK(stored_profile.deadzone == 50 && m->profile.state == UI_PROFILE_NONE, 1023);
    ui_bridge_destroy(b);
    printf("{\"profile_launch\":true}\n");
    return 0;
}
static int review_result(void)
{
    targets(); installed_count = 0; memset(&cloud_state, 0, sizeof(cloud_state)); cloud_ready = 1; launch_ready = 1;
    cloud_sync_rc = 0; preflight_error = start_error = 0; recover_rc = 1; preflight_calls = 0; cancel_calls = 0;
    UiBridgeOps o = ops();
    o.launch_cancel = fake_launch_cancel; o.launch_arm = fake_launch_arm; o.profile_reset = fake_profile_reset;
    UiBridge *b;
    const UiModel *m;
    UiIntent in;
    /* The result screen closed before its Cloud upload could start: the upload still runs. */
    recover_rc = 0; recover_report.appid = 10005; recover_report.outcome = UI_OUTCOME_CLEAN;
    cloud_sync_rc = -1; cloud_sync_errno = ENOTCONN; cloud_sync_calls = 0; memset(&cloud_state, 0, sizeof(cloud_state));
    b = ui_bridge_create(&o);
    CHECK(b, 410);
    memset(&net, 0, sizeof(net));
    m = launch_wait(b, UI_LAUNCH_RESULT);
    CHECK(m->launch.state == UI_LAUNCH_RESULT && m->launch.after_cloud == UI_STEP_PENDING, 411);
    in = (UiIntent){UI_INTENT_LAUNCH_CLOSE, 10005, 0};
    CHECK(!ui_bridge_intent(b, &in, clock_ms) && ui_bridge_model(b)->launch.state == UI_LAUNCH_IDLE, 412);
    signed_in();
    for (int i = 0; i < 200 && !cloud_sync_calls; ++i) { m = frame_sync(b, 0, 12, 0, 0); usleep(1000); }   /* 1.4.3 review: mode read afresh */
    CHECK(cloud_sync_calls == 1 && cloud_phase == UI_CLOUD_PHASE_AFTER && cloud_appid == 10005, 413);
    cloud_sync_rc = 0; clock_ms += UI_AFTER_CLOUD_RETRY_MS;
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(cloud_sync_calls == 2 && cloud_appid == 10005 && m->cloud.state == UI_CLOUD_RUNNING, 414);
    cloud_state.state = UI_CLOUD_DONE; m = frame_sync(b, 0, 12, 0, 0); m = frame_sync(b, 0, 12, 0, 0);
    clock_ms += UI_AFTER_CLOUD_RETRY_MS; m = frame_sync(b, 0, 12, 0, 0);
    CHECK(cloud_sync_calls == 2, 415);                       /* done: not started again */
    ui_bridge_destroy(b);
    recover_rc = 1;

    printf("{\"review_result\":true}\n");
    return 0;
}
static int review_reset(void)
{
    targets(); installed_count = 0; memset(&cloud_state, 0, sizeof(cloud_state)); cloud_ready = 1; launch_ready = 1;
    cloud_sync_rc = 0; preflight_error = start_error = 0; recover_rc = 1; preflight_calls = 0; cancel_calls = 0;
    UiBridgeOps o = ops();
    o.launch_cancel = fake_launch_cancel; o.launch_arm = fake_launch_arm; o.profile_reset = fake_profile_reset;
    UiBridge *b;
    const UiModel *m;
    UiIntent in;
    /* Damaged profile: "Przywróć domyślne" removes it and the editor loads the defaults. */
    b = ui_bridge_create(&o);
    CHECK(b, 420);
    signed_in();
    m = settle(b, 0, 12, 10003);
    profile_load_errno = EINVAL;
    in = (UiIntent){UI_INTENT_PROFILE, 10003, 0};
    CHECK(!ui_bridge_intent(b, &in, clock_ms), 421);
    m = settle(b, 0, 12, 10003);
    CHECK(m->profile.state == UI_PROFILE_FAILED, 422);
    in = (UiIntent){UI_INTENT_PROFILE_RESET, 10003, 0};
    CHECK(!ui_bridge_intent(b, &in, clock_ms), 423);
    for (int i = 0; i < 300 && m->profile.state != UI_PROFILE_READY; ++i) { m = frame_sync(b, 0, 12, 10003, 0); usleep(2000); }
    CHECK(atomic_load(&reset_calls) == 1 && m->profile.state == UI_PROFILE_READY && !m->profile.existed && m->profile.appid == 10003 &&
          m->notice == UI_NOTICE_PROFILE_RESET, 424);
    in.kind = UI_INTENT_PROFILE_CLOSE; (void)ui_bridge_intent(b, &in, clock_ms);
    ui_bridge_destroy(b);

    printf("{\"review_reset\":true}\n");
    return 0;
}
static int review_find(void)
{
    targets(); installed_count = 0; memset(&cloud_state, 0, sizeof(cloud_state)); cloud_ready = 1; launch_ready = 1;
    cloud_sync_rc = 0; preflight_error = start_error = 0; recover_rc = 1; preflight_calls = 0; cancel_calls = 0;
    UiBridgeOps o = ops();
    o.launch_cancel = fake_launch_cancel; o.launch_arm = fake_launch_arm; o.profile_reset = fake_profile_reset;
    UiBridge *b;
    const UiModel *m;
    UiIntent in;
    /* Focus restore after a tab change: the old list is never matched. */
    memset(installed, 0, sizeof(installed)); installed_count = 3;
    for (unsigned i = 0; i < 3; ++i) { installed[i].appid = 10050u + 10u * i; installed[i].target_id = STORAGE_ID_USB(0); installed[i].state = INSTALL_INSTALLED; }
    b = ui_bridge_create(&o);
    CHECK(b, 430);
    signed_in();
    m = settle(b, 0, 12, 0);
    in = (UiIntent){UI_INTENT_TAB, 0, UI_TAB_INSTALLED};
    CHECK(!ui_bridge_intent(b, &in, clock_ms), 431);
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->total == 3 && ui_bridge_find(b, 10070) == 2, 432);
    in.value = UI_TAB_ALL;
    CHECK(!ui_bridge_intent(b, &in, clock_ms) && ui_bridge_find(b, 10070) == -1, 433);   /* not the Installed position */
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(ui_bridge_find(b, 10070) == 70, 434);
    ui_bridge_view_changed(b);
    CHECK(ui_bridge_find(b, 10070) == -1, 435);
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(ui_bridge_find(b, 10070) == 70, 436);
    ui_bridge_destroy(b);
    installed_count = 0;

    printf("{\"review_find\":true}\n");
    return 0;
}
static int review_jump(void)
{
    targets(); installed_count = 0; memset(&cloud_state, 0, sizeof(cloud_state)); cloud_ready = 1; launch_ready = 1;
    cloud_sync_rc = 0; preflight_error = start_error = 0; recover_rc = 1; preflight_calls = 0; cancel_calls = 0;
    UiBridgeOps o = ops();
    o.launch_cancel = fake_launch_cancel; o.launch_arm = fake_launch_arm; o.profile_reset = fake_profile_reset;
    UiBridge *b;
    const UiModel *m;
    /* Letter jump after the grid window moved: the jump chunk is never read from the window's rows. */
    catalog_count = 20000;
    b = ui_bridge_create(&o);
    CHECK(b, 440);
    signed_in();
    m = frame_sync(b, 0, 64, 0, 0);
    CHECK(ui_bridge_jump(b, 0, 1, 12) == 770, 441);
    m = frame_sync(b, 800, 64, 0, 0);
    CHECK(m->window_first == 800, 442);
    CHECK(ui_bridge_jump(b, 769, 1, 12) == 770, 443);
    m = frame_sync(b, 1500, 64, 0, 0);
    CHECK(ui_bridge_jump(b, 1541, -1, 12) == 1539, 444);   /* start of the "C" block */
    ui_bridge_destroy(b);
    catalog_count = 100;
    printf("{\"review_jump\":true}\n");
    return 0;
}

/* Runtime 0.2.0-ps5steam.3 declares "dualsense": in mode = dualsense XInput sees no controller, so the default pad of a game
 * without the player's choice is the DualSense only when its last launch check found native support (SDL, libScePad, Unity
 * Input System, Rewired), else the Xbox pad. The editor shows "Automatycznie: ..."; the first control change keeps what was
 * shown; "Automatycznie" (INPUT_AUTO) gives the per-game default back. */
static GameProfile detected_profile(uint32_t imports)
{
    GameProfile g; memset(&g, 0, sizeof(g));
    g.appid = 10003; g.mouse_speed = 1200; g.deadzone = 20; g.preset = GAME_PRESET_XINPUT; g.arch = 64;
    g.detected_valid = 1; strcpy(g.detected.executable, "bin/Game.exe"); strcpy(g.executable, "bin/Game.exe");
    g.detected.arch = 64; g.detected.import_flags = imports;
    return g;
}
static int profile_dualsense(void)
{
    targets(); installed_count = 0; profile_exists = 0; profile_saves = profile_loads = 0;
    memset(&stored_profile, 0, sizeof(stored_profile));
    fake_caps_known = 1; fake_caps = UI_RUNTIME_CAP_DUALSENSE | UI_RUNTIME_CAP_STICK_KEYS; profile_summary_default = 1; profile_summary_native = 0;
    UiBridgeOps o = ops();
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 2600);
    signed_in();
    const UiModel *m = settle(b, 0, 12, 10003);
    /* Details: an XInput-only game keeps the Xbox pad (automatically); a game with native support gets the DualSense. */
    CHECK(m->runtime_caps_known && m->detail.has_profile && m->detail.input_mode == GAME_INPUT_XINPUT && m->detail.input_auto, 2601);
    ui_bridge_destroy(b);
    profile_summary_native = 1;   /* the summary of a game with native DualSense support */
    b = ui_bridge_create(&o);
    CHECK(b, 2619);
    m = settle(b, 0, 12, 10003);
    CHECK(m->detail.input_mode == GAME_INPUT_DUALSENSE && m->detail.input_auto, 2614);
    UiIntent in;
    /* Editor: SDL game with the HIDAPI PS5 driver -> "Automatycznie: DualSense". */
    stored_profile = detected_profile(PE_IMPORT_D3D11 | PE_IMPORT_SDL | PE_HINT_SDL_PS5); profile_exists = 1;
    in = (UiIntent){UI_INTENT_PROFILE, 10003, 0};
    CHECK(!ui_bridge_intent(b, &in, clock_ms), 2602);
    m = settle(b, 0, 12, 10003);
    CHECK(m->profile.state == UI_PROFILE_READY && m->profile.existed && m->profile.mode == GAME_INPUT_DUALSENSE && m->profile.input_auto &&
          m->profile.auto_mode == GAME_INPUT_DUALSENSE && !m->profile.dirty, 2603);
    uint32_t edit_appid = 10003;
    CHECK(!SET(UI_PFIELD_DEADZONE, 30) && ui_bridge_model(b)->profile.mode == GAME_INPUT_DUALSENSE && !ui_bridge_model(b)->profile.input_auto, 2604);
    in.kind = UI_INTENT_PROFILE_CLOSE; (void)ui_bridge_intent(b, &in, clock_ms);
    m = settle(b, 0, 12, 10003);
    CHECK(profile_saves == 1 && stored_profile.input_mode == GAME_INPUT_DUALSENSE && (stored_profile.overrides & GAME_OVERRIDE_INPUT) &&
          stored_profile.deadzone == 30, 2605);
    /* "Automatycznie": the player's choice goes away, the per-game default is back. */
    in.kind = UI_INTENT_PROFILE; (void)ui_bridge_intent(b, &in, clock_ms); m = settle(b, 0, 12, 10003);
    CHECK(!m->profile.input_auto && m->profile.auto_mode == GAME_INPUT_DUALSENSE, 2615);
    CHECK(!SET(UI_PFIELD_INPUT_AUTO, 0), 2616);
    m = ui_bridge_model(b);
    CHECK(m->profile.input_auto && m->profile.mode == GAME_INPUT_DUALSENSE && m->profile.deadzone == 0 && m->profile.dirty, 2617);
    in.kind = UI_INTENT_PROFILE_CLOSE; (void)ui_bridge_intent(b, &in, clock_ms); m = settle(b, 0, 12, 10003);
    CHECK(profile_saves == 2 && !(stored_profile.overrides & GAME_OVERRIDE_INPUT) && stored_profile.input_mode == GAME_INPUT_XINPUT, 2618);
    /* An old SDL2 without the PS5 driver (Trine 2, console 2026-10-27): "Automatycznie: pad Xbox". */
    stored_profile = detected_profile(PE_IMPORT_D3D9 | PE_IMPORT_SDL);
    in.kind = UI_INTENT_PROFILE; (void)ui_bridge_intent(b, &in, clock_ms); m = settle(b, 0, 12, 10003);
    CHECK(m->profile.input_auto && m->profile.mode == GAME_INPUT_XINPUT && m->profile.auto_mode == GAME_INPUT_XINPUT, 2620);
    in.kind = UI_INTENT_PROFILE_CLOSE; (void)ui_bridge_intent(b, &in, clock_ms); m = settle(b, 0, 12, 10003);
    /* A game with no native signal: "Automatycznie: pad Xbox"; a graphics-only change keeps it automatic. */
    stored_profile = detected_profile(PE_IMPORT_D3D11 | PE_IMPORT_XINPUT);
    in.kind = UI_INTENT_PROFILE; (void)ui_bridge_intent(b, &in, clock_ms); m = settle(b, 0, 12, 10003);
    CHECK(m->profile.input_auto && m->profile.mode == GAME_INPUT_XINPUT && m->profile.auto_mode == GAME_INPUT_XINPUT, 2606);
    CHECK(!SET(UI_PFIELD_GRAPHICS, GAME_GRAPHICS_GDI), 2607);
    in.kind = UI_INTENT_PROFILE_CLOSE; (void)ui_bridge_intent(b, &in, clock_ms); m = settle(b, 0, 12, 10003);
    CHECK(profile_saves == 3 && stored_profile.input_mode == GAME_INPUT_XINPUT && !(stored_profile.overrides & GAME_OVERRIDE_INPUT), 2608);
    /* The player's choice is stored. */
    in.kind = UI_INTENT_PROFILE; (void)ui_bridge_intent(b, &in, clock_ms); m = settle(b, 0, 12, 10003);
    CHECK(!SET(UI_PFIELD_MODE, GAME_INPUT_KEYBOARD_MOUSE) && ui_bridge_model(b)->profile.mode == GAME_INPUT_KEYBOARD_MOUSE, 2609);
    in.kind = UI_INTENT_PROFILE_CLOSE; (void)ui_bridge_intent(b, &in, clock_ms); m = settle(b, 0, 12, 10003);
    CHECK(stored_profile.input_mode == GAME_INPUT_KEYBOARD_MOUSE && (stored_profile.overrides & GAME_OVERRIDE_INPUT), 2610);
    CHECK(m->detail.input_mode == GAME_INPUT_KEYBOARD_MOUSE, 2613);
    /* An older runtime (no "dualsense"): the Xbox pad also for the SDL game. */
    fake_caps = UI_RUNTIME_CAP_STICK_KEYS;
    stored_profile = detected_profile(PE_IMPORT_SDL | PE_HINT_SDL_PS5);
    in.kind = UI_INTENT_PROFILE; (void)ui_bridge_intent(b, &in, clock_ms); m = settle(b, 0, 12, 10003);
    CHECK(m->profile.mode == GAME_INPUT_XINPUT && m->profile.auto_mode == GAME_INPUT_XINPUT, 2611);
    CHECK(m->detail.input_mode == GAME_INPUT_KEYBOARD_MOUSE, 2612);   /* the details screen shows the saved choice without a re-read */
    ui_bridge_destroy(b);
    fake_caps_known = 0; fake_caps = 0; profile_summary_default = 0; profile_summary_native = 0; profile_exists = 0; installed_count = 0;
    printf("{\"profile_dualsense\":true}\n");
    return 0;
}

/* "Profil gry": file lists for the pickers (worker job), executable/folder by list index, "Przywróć ze Steam",
 * runtime options, environment variables through ui_bridge_profile_text with the runtime's rules, all saved on close. */
static int profile_game(void)
{
    targets(); installed_count = 0; profile_saves = profile_loads = files_calls = 0;
    stored_profile = detected_profile(PE_IMPORT_D3D11);
    strcpy(stored_profile.arguments, "-windowed"); strcpy(stored_profile.detected.arguments, "-windowed");
    strcpy(stored_profile.working_dir, "bin"); strcpy(stored_profile.detected.working_dir, "bin");
    profile_exists = 1;
    memset(&fake_files, 0, sizeof(fake_files)); fake_files_rc = 0;
    fake_files.file_count = 2; fake_files.files_total = 2; fake_files.dir_count = 3; fake_files.dirs_total = 7;
    strcpy(fake_files.files[0].path, "bin/Game.exe"); fake_files.files[0].arch = 64;
    strcpy(fake_files.files[1].path, "tools/Alt Game.exe"); fake_files.files[1].arch = 32;
    strcpy(fake_files.dirs[1], "bin"); strcpy(fake_files.dirs[2], "tools");
    UiBridgeOps o = ops();
    o.profile_files = fake_profile_files;
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 2700);
    signed_in();
    const UiModel *m = settle(b, 0, 12, 10003);
    UiIntent in = {UI_INTENT_PROFILE, 10003, 0};
    uint32_t edit_appid = 10003;
    CHECK(SET(UI_PFIELD_EXECUTABLE, 2) == 1, 2701);                          /* nothing loaded yet: ignored */
    in.kind = UI_INTENT_PROFILE;
    CHECK(!ui_bridge_intent(b, &in, clock_ms), 2702);
    CHECK(ui_bridge_model(b)->profile_files.state == UI_FILES_LOADING, 2703);
    m = settle(b, 0, 12, 10003);
    CHECK(files_calls == 1 && m->profile_files.state == UI_FILES_READY && m->profile_files.appid == 10003 && m->profile_files.file_count == 2 &&
          m->profile_files.dirs_total == 7, 2704);
    CHECK(m->profile.exe_auto && m->profile.args_auto && m->profile.dir_auto && !strcmp(m->profile.detected_arguments, "-windowed"), 2705);
    /* Executable 2 = tools/Alt Game.exe (32-bit): its own folder while the folder is automatic. */
    CHECK(!SET(UI_PFIELD_EXECUTABLE, 2), 2706);
    m = ui_bridge_model(b);
    CHECK(!m->profile.exe_auto && !strcmp(m->profile.executable, "tools/Alt Game.exe") && m->profile.arch == 32 && !m->profile.working_dir[0], 2707);
    CHECK(SET(UI_PFIELD_EXECUTABLE, 3) == -1 && SET(UI_PFIELD_WORKDIR, 4) == -1, 2708);   /* past the list */
    CHECK(!SET(UI_PFIELD_WORKDIR, 3) && !strcmp(ui_bridge_model(b)->profile.working_dir, "tools") && !ui_bridge_model(b)->profile.dir_auto, 2709);
    CHECK(ui_bridge_profile_text(b, 10003, UI_PTEXT_ARGUMENTS, "-x \"a b\"", clock_ms) == 0 &&
          !strcmp(ui_bridge_model(b)->profile.arguments, "-x \"a b\"") && !ui_bridge_model(b)->profile.args_auto, 2710);
    CHECK(ui_bridge_profile_text(b, 10003, UI_PTEXT_ARGUMENTS, "-x \"open", clock_ms) == 1 &&
          ui_bridge_model(b)->notice == UI_NOTICE_PROFILE_INVALID, 2711);
    for (unsigned i = 6; i <= 8; ++i) {
        CHECK(!SET(UI_PFIELD_DESKTOP, i), 2712);
        CHECK(m->profile.desktop_width == 1024 + (i-6)*128 && m->profile.desktop_height == 768 + (i-6)*96, 2712);
    }
    CHECK(SET(UI_PFIELD_WINDOWS_LANGUAGE, GAME_WINDOWS_LANGUAGES) == -1 && !SET(UI_PFIELD_WINDOWS_LANGUAGE, 8), 2712);
    CHECK(m->profile.windows_language == 8 && !m->profile.language && !m->profile.env_count, 2712);
    CHECK(!SET(UI_PFIELD_DESKTOP, 1) && !SET(UI_PFIELD_SCALING, GAME_SCALING_INTEGER) && !SET(UI_PFIELD_VIEW, 1) && !SET(UI_PFIELD_CPU, 2) &&
          !SET(UI_PFIELD_THREADS, 1) && !SET(UI_PFIELD_SHARED_INPUT, 1) && !SET(UI_PFIELD_FAST_CLOCK, 1), 2712);
    CHECK(SET(UI_PFIELD_DESKTOP, UI_DESKTOP_CHOICES) == -1 && SET(UI_PFIELD_SCALING, 3) == -1 && SET(UI_PFIELD_CPU, 3) == -1, 2713);
    m = ui_bridge_model(b);
    CHECK(m->profile.desktop_width == 1280 && m->profile.desktop_height == 720 && m->profile.scaling == 1 && m->profile.view == 1 &&
          m->profile.cpu == 2 && m->profile.thread_scheduling && m->profile.shared_input && m->profile.fast_clock, 2714);
    /* "Log diagnostyczny Wine": levels 0..2, kept in the profile (record version 6). */
    CHECK(SET(UI_PFIELD_WINE_DEBUG, 3) == -1 && !SET(UI_PFIELD_WINE_DEBUG, GAME_WINE_DEBUG_VERBOSE) &&
          ui_bridge_model(b)->profile.wine_debug == GAME_WINE_DEBUG_VERBOSE, 2741);
    /* Environment: refused by the rules, accepted, HUD vs the FPS counter, removal. */
    CHECK(ui_bridge_profile_text(b, 10003, UI_PTEXT_ENV, "PW_PAD_SWITCH=1", clock_ms) == 1, 2786);
    CHECK(ui_bridge_profile_text(b, 10003, UI_PTEXT_ENV, "WINEDEBUG=+all", clock_ms) == 1, 2715);
    CHECK(!ui_bridge_profile_text(b, 10003, UI_PTEXT_ENV + 3, "DXVK_HUD=fps", clock_ms) && ui_bridge_model(b)->profile.env_count == 1, 2716);
    CHECK(SET(UI_PFIELD_FPS, 1) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_FPS_HUD && !ui_bridge_model(b)->profile.show_fps, 2717);
    CHECK(!ui_bridge_profile_text(b, 10003, UI_PTEXT_ENV, "PW_NATIVE_PROFILE=1", clock_ms), 2718);
    CHECK(ui_bridge_profile_text(b, 10003, UI_PTEXT_ENV + 1, "PW_NATIVE_PROFILE=2", clock_ms) == 1, 2719);   /* duplicate name */
    CHECK(!ui_bridge_profile_text(b, 10003, UI_PTEXT_ENV + 1, "MESA_DEBUG=silent", clock_ms), 2720);
    CHECK(!SET(UI_PFIELD_ENV_CLEAR, 0) && !SET(UI_PFIELD_FPS, 1), 2721);   /* DXVK_HUD removed: the counter is allowed */
    m = ui_bridge_model(b);
    CHECK(m->profile.env_count == 1 && !strcmp(m->profile.env[0], "MESA_DEBUG=silent") && m->profile.show_fps, 2722);
    /* "Nakładka wydajności: Rozszerzona" (GAME_FPS_EXTENDED) and the runtime .5 rows: not control choices (no INPUT override). */
    CHECK(!SET(UI_PFIELD_FPS, GAME_FPS_EXTENDED) && ui_bridge_model(b)->profile.show_fps == GAME_FPS_EXTENDED && SET(UI_PFIELD_FPS, 3) == -1, 2780);
    CHECK(!SET(UI_PFIELD_TRIGGER_RUMBLE, 40) && !SET(UI_PFIELD_TRIGGER_RESISTANCE, 100) && !SET(UI_PFIELD_LIGHT_BAR, GAME_LIGHT_ORANGE) &&
          !SET(UI_PFIELD_SWITCH, 1) && !SET(UI_PFIELD_SWITCH_PRESET, GAME_SWITCH_PRESET_WASD), 2781);
    m = ui_bridge_model(b);
    CHECK(m->profile.trigger_rumble == 40 && m->profile.trigger_resistance == 100 && m->profile.light_bar == GAME_LIGHT_ORANGE &&
          m->profile.input_switch == 1 && m->profile.switch_preset == GAME_SWITCH_PRESET_WASD, 2782);
    CHECK(SET(UI_PFIELD_TRIGGER_RUMBLE, 101) == -1 && SET(UI_PFIELD_TRIGGER_RESISTANCE, 101) == -1 && SET(UI_PFIELD_LIGHT_BAR, GAME_LIGHT_COUNT) == -1 &&
          SET(UI_PFIELD_SWITCH, 2) == -1 && SET(UI_PFIELD_SWITCH_PRESET, 3) == -1, 2783);
    CHECK(SET(UI_PFIELD_PAD_SWITCH, 1) == -1, 2786);
    fake_caps_known = 1; fake_caps = UI_RUNTIME_CAP_OVERLAY;
    (void)settle(b, 0, 12, 10003);
    CHECK(SET(UI_PFIELD_PAD_SWITCH, 2) == -1 && !SET(UI_PFIELD_PAD_SWITCH, 1) && ui_bridge_model(b)->profile.pad_switch, 2785);
    fake_caps_known = 0; fake_caps = 0;
    CHECK(ui_bridge_profile_text(b, 999, UI_PTEXT_ENV, "PW_X=1", clock_ms) == 1 && ui_bridge_profile_text(b, 10003, 99, "x", clock_ms) == -1, 2723);
    in.kind = UI_INTENT_PROFILE_CLOSE; (void)ui_bridge_intent(b, &in, clock_ms);
    CHECK(ui_bridge_model(b)->profile_files.state == UI_FILES_NONE, 2724);
    m = settle(b, 0, 12, 10003);
    const GameProfile *g = &stored_profile;
    CHECK(profile_saves == 1 && !strcmp(g->executable, "tools/Alt Game.exe") && g->arch == 32 && !strcmp(g->working_dir, "tools") &&
          !strcmp(g->arguments, "-x \"a b\"") && (g->overrides & (GAME_OVERRIDE_EXECUTABLE | GAME_OVERRIDE_ARGUMENTS | GAME_OVERRIDE_WORKING_DIR)) == 7 &&
          !(g->overrides & GAME_OVERRIDE_INPUT) && g->pad_switch, 2725);
    CHECK(g->windows_language == 8 && !g->language, 2726);
    CHECK(g->runtime.desktop_width == 1280 && g->runtime.show_fps && g->runtime.env_count == 1 && !strcmp(g->runtime.env[0], "MESA_DEBUG=silent") &&
          g->wine_debug == GAME_WINE_DEBUG_VERBOSE, 2726);
    CHECK(g->runtime.show_fps == GAME_FPS_EXTENDED && g->trigger_rumble == 40 && g->trigger_resistance == 100 && g->light_bar == GAME_LIGHT_ORANGE &&
          g->input_switch == 1 && g->switch_preset == GAME_SWITCH_PRESET_WASD, 2784);
    /* Automatic again: Steam's executable, arguments and folder. */
    in.kind = UI_INTENT_PROFILE; (void)ui_bridge_intent(b, &in, clock_ms); m = settle(b, 0, 12, 10003);
    CHECK(!SET(UI_PFIELD_EXECUTABLE, 0) && !SET(UI_PFIELD_ARGS_RESET, 0) && !SET(UI_PFIELD_WORKDIR, 0), 2727);
    m = ui_bridge_model(b);
    CHECK(m->profile.exe_auto && m->profile.args_auto && m->profile.dir_auto && !strcmp(m->profile.executable, "bin/Game.exe") &&
          m->profile.arch == 64 && !strcmp(m->profile.arguments, "-windowed") && !strcmp(m->profile.working_dir, "bin"), 2728);
    /* Not installed: the pickers have nothing. */
    in.kind = UI_INTENT_PROFILE_CLOSE; (void)ui_bridge_intent(b, &in, clock_ms); m = settle(b, 0, 12, 10003);
    fake_files_rc = 1;
    in.kind = UI_INTENT_PROFILE; (void)ui_bridge_intent(b, &in, clock_ms); m = settle(b, 0, 12, 10003);
    CHECK(m->profile_files.state == UI_FILES_MISSING && !m->profile_files.file_count && SET(UI_PFIELD_EXECUTABLE, 1) == -1, 2729);
    ui_bridge_destroy(b);
    profile_exists = 0; fake_files_rc = 0;
    printf("{\"profile_game\":true}\n");
    return 0;
}

/* ---------- 2026-10-28: covers on the disk, cache, kept titles, sign-in gate, Home tile state/removal, "Język gry" ---------- */
static uint32_t prefetch_seen[UI_PREFETCH_MAX]; static unsigned prefetch_seen_count, prefetch_calls_seen;
static void fake_prefetch(void *c, const NetworkStatus *n, const uint32_t *appids, unsigned count)
{ (void)c; (void)n; ++prefetch_calls_seen; prefetch_seen_count = count; memcpy(prefetch_seen, appids, sizeof(uint32_t) * count); }
static UiCoverBulk bulk_fake; static int bulk_starts, bulk_cancels, bulk_errno; static const NetworkStatus *bulk_account;
static int fake_fetch_all(void *c, const NetworkStatus *n)
{ (void)c; bulk_account = n; if (bulk_errno) { errno = bulk_errno; return -1; } ++bulk_starts; bulk_fake.state = UI_BULK_RUNNING; return 0; }
static void fake_fetch_cancel(void *c) { (void)c; ++bulk_cancels; bulk_fake.state = UI_BULK_CANCELLED; }
static void fake_fetch_status(void *c, UiCoverBulk *out) { (void)c; *out = bulk_fake; }
static int clear_fake = UI_CLEAR_NONE, clear_calls;
static int fake_cache_clear(void *c) { (void)c; ++clear_calls; clear_fake = UI_CLEAR_RUNNING; return 0; }
static int fake_cache_state(void *c) { (void)c; return clear_fake; }
#define KEPT_STEAM 90001u
static int fake_title(void *c, uint32_t appid, ContractApp *out)
{
    (void)c;
    if (appid != KEPT_STEAM && appid != GAME_ID(PROVIDER_EPIC, 5)) return 1;
    memset(out, 0, sizeof(*out)); out->appid = appid; out->app_type = 0;
    snprintf(out->name, sizeof(out->name), "%s", appid == KEPT_STEAM ? "Zachowana gra" : "Gra Epic");
    return 0;
}
static atomic_int keep_calls; static _Atomic unsigned keep_count;
static int fake_keep(void *c, const uint32_t *appids, unsigned count) { (void)c; (void)appids; atomic_store(&keep_count, count); atomic_fetch_add(&keep_calls, 1); return 0; }
static atomic_int tile_state_fake = UI_TILE_READY, tile_status_calls, tile_remove_rc_fake, tile_remove_calls;
static int fake_tile_status(void *c, uint32_t appid) { (void)c; (void)appid; atomic_fetch_add(&tile_status_calls, 1); return atomic_load(&tile_state_fake); }
static int fake_tile_remove(void *c, uint32_t appid)
{ (void)c; (void)appid; atomic_fetch_add(&tile_remove_calls, 1); atomic_store(&tile_state_fake, UI_TILE_REMOVED); return atomic_load(&tile_remove_rc_fake); }
static _Atomic uint32_t languages_fake;
static int fake_languages(void *c, uint32_t appid, UiGameLanguages *out)
{ (void)c; memset(out, 0, sizeof(*out)); out->appid = appid; out->supported = atomic_load(&languages_fake); out->source = 1; return 0; }
static int language_changed_calls; static uint32_t language_changed_appid;
static void fake_language_changed(void *c, uint32_t appid) { (void)c; ++language_changed_calls; language_changed_appid = appid; }
static const UiModel *wait_until(UiBridge *b, uint32_t detail, int (*done)(const UiModel *))
{
    const UiModel *m = NULL;
    for (int i = 0; i < 400; ++i) { m = frame_sync(b, 0, 12, detail, 0); if (done(m)) break; usleep(2000); }
    return m;
}
static int tile_ready_seen(const UiModel *m) { return m->detail.tile == UI_TILE_READY; }
static int tile_removed_seen(const UiModel *m) { return m->notice == UI_NOTICE_TILE_REMOVED && m->detail.tile == UI_TILE_REMOVED; }
static int tile_created_seen(const UiModel *m) { return m->notice == UI_NOTICE_TILE_CREATED; }
static int languages_seen(const UiModel *m) { return m->profile.state == UI_PROFILE_READY && m->profile.language_state == UI_GAME_LANG_READY; }
static int saved_seen(const UiModel *m) { return m->notice == UI_NOTICE_PROFILE_SAVED; }
static int disk_covers(void)
{
    targets(); memset(&cloud_state, 0, sizeof(cloud_state)); recover_rc = 1; prefs_present = 0; file_present = 0; read_errno = 0;
    catalog_count = 100; cover_unavailable = 0; cover_wanted = 0; cover_ready_after = 1; launch_ready = 1; tile_ready = 1; queue_count = 0;
    preflight_calls = 0; preflight_error = start_error = 0; tile_rc = 0; tile_errno = 0; profile_exists = 0; profile_load_errno = 0;
    uint32_t epic_game = GAME_ID(PROVIDER_EPIC, 5);
    memset(installed, 0, sizeof(installed)); installed_count = 3;
    uint32_t ids3[3] = {10001u, KEPT_STEAM, epic_game};
    for (unsigned i = 0; i < 3; ++i) { installed[i].appid = ids3[i]; installed[i].target_id = STORAGE_ID_USB(0); installed[i].state = INSTALL_INSTALLED; installed[i].updated_utc = 10 + i; }
    UiBridgeOps o = ops();
    o.epic_status = fake_epic_status; o.epic_command = fake_epic_command;
    o.cover_prefetch = fake_prefetch; o.cover_fetch_all = fake_fetch_all; o.cover_fetch_cancel = fake_fetch_cancel; o.cover_fetch_status = fake_fetch_status;
    o.cache_clear = fake_cache_clear; o.cache_clear_state = fake_cache_state; o.title_lookup = fake_title; o.titles_keep = fake_keep;
    o.tile_create = fake_tile_create; o.tile_wanted = fake_tile_wanted; o.tile_status = fake_tile_status; o.tile_remove = fake_tile_remove;
    o.game_languages = fake_languages; o.language_changed = fake_language_changed; o.profile_files = fake_profile_files;
    memset(&epic_fake, 0, sizeof(epic_fake)); epic_fake.state = UI_EPIC_SIGNED_IN;
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 5000);
    signed_in(); net.library_providers |= 1u << PROVIDER_EPIC;
    const UiModel *m = settle(b, 0, 12, 0);
    /* Titles of the installed games are kept on the worker; a game outside the library shows its kept title. */
    CHECK(atomic_load(&keep_calls) >= 1 && atomic_load(&keep_count) == 3, 5001);
    /* Local games need no account (docs/LOCAL_GAMES.md): their bit is always set; a bridge without the GOG account never asks
     * to sign in to GOG (docs/GOG.md): its bit too. */
    CHECK(m->accounts_known == ((1u << PROVIDER_STEAM) | (1u << PROVIDER_EPIC) | (1u << PROVIDER_GOG) | (1u << PROVIDER_LOCAL)) && m->covers_feature == UI_FEATURE_READY &&
          m->cache_feature == UI_FEATURE_READY, 5002);
    UiIntent tab = {UI_INTENT_TAB, 0, UI_TAB_INSTALLED};
    (void)ui_bridge_intent(b, &tab, clock_ms);
    m = frame_sync(b, 0, 12, 0, 0);
    int named = 0;
    for (uint32_t i = 0; i < m->window_count; ++i) named += !strcmp(m->window[i].name, "Zachowana gra") || !strcmp(m->window[i].name, "Gra Epic");
    CHECK(m->total == 3 && named == 2, 5003);
    /* Steam signs out (Epic stays): its installed games keep title and cover; Play asks to sign in to Steam. */
    net.auth_state = 0; net.auth_steam_id[0] = 0; net.library_providers = 1u << PROVIDER_EPIC;
    m = settle(b, 0, 12, KEPT_STEAM);
    CHECK(m->accounts_known == ((1u << PROVIDER_EPIC) | (1u << PROVIDER_GOG) | (1u << PROVIDER_LOCAL)) && m->carousel_count == 3, 5004);
    CHECK(m->detail.valid && m->detail.kept_title && !strcmp(m->detail.game.name, "Zachowana gra") && m->detail.game.install == UI_INSTALL_INSTALLED, 5005);
    UiIntent play = {UI_INTENT_PLAY, KEPT_STEAM, 0};
    CHECK(ui_bridge_intent(b, &play, clock_ms) == 1 && m->notice == UI_NOTICE_SIGN_IN_STEAM && m->launch.state == UI_LAUNCH_IDLE, 5006);
    /* Epic signs out too: no library, the Start carousel still lists the installed games with their names and covers. */
    epic_fake.state = UI_EPIC_SIGNED_OUT; net.catalog = 0; net.licenses_state = 0; net.library_providers = 0;
    m = settle(b, 0, 12, epic_game);
    CHECK(m->library == UI_LIBRARY_SIGNED_OUT && m->carousel_count == 3 && m->accounts_known == ((1u << PROVIDER_GOG) | (1u << PROVIDER_LOCAL)), 5007);
    named = 0;
    for (uint32_t i = 0; i < m->carousel_count; ++i) named += !strcmp(m->carousel[i].name, "Zachowana gra") || !strcmp(m->carousel[i].name, "Gra Epic");
    CHECK(named == 2 && m->detail.valid && !strcmp(m->detail.game.name, "Gra Epic"), 5008);
    play.appid = epic_game;
    CHECK(ui_bridge_intent(b, &play, clock_ms) == 1 && m->notice == UI_NOTICE_SIGN_IN_EPIC && !preflight_calls, 5009);
    uint32_t want[3] = {KEPT_STEAM, epic_game, 10001u};
    for (int i = 0; i < 6; ++i) { clock_ms += 16; ui_bridge_covers(b, &net, want, 3, clock_ms); }
    uint32_t texture = 0;
    CHECK(ui_bridge_cover(b, KEPT_STEAM, &texture) == COVER_READY, 5010);   /* covers while nobody is signed in */
    /* Prefetch: covers without a ready slot, priority first; the same list is handed over once. */
    CHECK(prefetch_calls_seen >= 1 && prefetch_seen_count < 3, 5011);
    unsigned calls = prefetch_calls_seen;
    clock_ms += 16; ui_bridge_covers(b, &net, want, 3, clock_ms);
    clock_ms += 16; ui_bridge_covers(b, &net, want, 3, clock_ms);
    CHECK(prefetch_calls_seen <= calls + 1, 5012);
    clock_ms += 16; ui_bridge_covers(b, &net, NULL, 0, clock_ms);
    CHECK(prefetch_seen_count == 0, 5013);
    /* Back signed in. "Pobierz wszystkie okładki": started with the account at the next sync, progress, the end once. */
    signed_in(); net.library_providers |= 1u << PROVIDER_EPIC; epic_fake.state = UI_EPIC_SIGNED_IN;
    m = settle(b, 0, 12, 0);
    UiIntent all = {UI_INTENT_COVERS_ALL, 0, 1};
    CHECK(!ui_bridge_intent(b, &all, clock_ms), 5014);
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(bulk_starts == 1 && bulk_account && m->notice == UI_NOTICE_COVERS_STARTED && m->cover_bulk.state == UI_BULK_RUNNING, 5015);
    CHECK(ui_bridge_intent(b, &all, clock_ms) == 1 && m->notice == UI_NOTICE_BUSY, 5016);
    bulk_fake.total = 40; bulk_fake.done = 39; bulk_fake.failed = 1; bulk_fake.state = UI_BULK_DONE;
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->notice == UI_NOTICE_COVERS_DONE && m->cover_bulk.done == 39, 5017);
    bulk_errno = ENOENT; CHECK(!ui_bridge_intent(b, &all, clock_ms), 5018);
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->notice == UI_NOTICE_COVERS_EMPTY, 5019);
    bulk_errno = 0; bulk_fake.state = UI_BULK_RUNNING; m = frame_sync(b, 0, 12, 0, 0);
    all.value = 0; CHECK(!ui_bridge_intent(b, &all, clock_ms) && bulk_cancels == 1, 5020);
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->notice == UI_NOTICE_COVERS_CANCELLED, 5021);
    /* "Wyczyść cache": running, then done: the decoded covers go (asked again), a notice. */
    for (int i = 0; i < 6; ++i) { clock_ms += 16; ui_bridge_covers(b, &net, want, 3, clock_ms); }
    CHECK(ui_bridge_cover(b, KEPT_STEAM, &texture) == COVER_READY, 5022);
    UiIntent clear = {UI_INTENT_CACHE_CLEAR, 0, 0};
    CHECK(!ui_bridge_intent(b, &clear, clock_ms) && clear_calls == 1 && m->cache_clear == UI_CLEAR_RUNNING, 5023);
    CHECK(ui_bridge_intent(b, &clear, clock_ms) == 1 && m->notice == UI_NOTICE_BUSY, 5024);
    clear_fake = UI_CLEAR_DONE;
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->cache_clear == UI_CLEAR_DONE && m->notice == UI_NOTICE_CACHE_CLEARED && ui_bridge_cover(b, KEPT_STEAM, &texture) != COVER_READY, 5025);
    /* Home tile: its state on the details of an installed game; "Usuń kafelek", "Utwórz kafelek" (the player's). */
    m = wait_until(b, 10001u, tile_ready_seen);
    CHECK(m->detail.tile == UI_TILE_READY && atomic_load(&tile_status_calls) >= 1, 5026);
    UiIntent rm = {UI_INTENT_TILE_REMOVE, 10001u, 0};
    CHECK(!ui_bridge_intent(b, &rm, clock_ms), 5027);
    m = wait_until(b, 10001u, tile_removed_seen);
    CHECK(atomic_load(&tile_remove_calls) == 1 && m->detail.tile == UI_TILE_REMOVED, 5028);
    atomic_store(&tile_remove_rc_fake, 1); (void)ui_bridge_intent(b, &rm, clock_ms);
    m = notice_wait(b, UI_NOTICE_TILE_GONE);
    CHECK(m->notice == UI_NOTICE_TILE_GONE, 5029);
    UiIntent mk = {UI_INTENT_TILE, 10001u, 0};
    CHECK(!ui_bridge_intent(b, &mk, clock_ms), 5030);
    m = wait_until(b, 10001u, tile_created_seen);
    CHECK(m->notice == UI_NOTICE_TILE_CREATED && tile_user_seen == 1, 5031);
    /* "Tile after install" of a game whose tile the player removed: ECANCELED, skipped without a notice. */
    UiIntent pref = {UI_INTENT_PREF_TILES, 0, UI_TILES_AFTER_INSTALL};
    (void)ui_bridge_intent(b, &pref, clock_ms);
    m = notice_wait(b, UI_NOTICE_SETTINGS_SAVED);
    int before = tile_count();
    tile_rc = -1; tile_errno = ECANCELED; wanted_appid = 10001u;
    for (int i = 0; i < 200 && tile_count() == before; ++i) { m = frame_sync(b, 0, 12, 0, 0); usleep(2000); }
    for (int i = 0; i < 20; ++i) { m = frame_sync(b, 0, 12, 0, 0); usleep(2000); }
    CHECK(tile_count() == before + 1 && tile_user_seen == 0 && m->notice != UI_NOTICE_TILE_FAILED, 5032);
    tile_rc = 0; tile_errno = 0;
    /* "Język gry": the game's languages (English, French), Automatycznie with Polish asked -> English; an unlisted language
     * is refused; French is used as chosen; the saved change reaches the download manager once. */
    UiIntent lang = {UI_INTENT_PREF_LANGUAGE, 0, steamworks_language_index("polish")};
    (void)ui_bridge_intent(b, &lang, clock_ms);
    atomic_store(&languages_fake, steamworks_language_bit("english") | steamworks_language_bit("french"));
    UiIntent pr = {UI_INTENT_PROFILE, 10001u, 0};
    CHECK(!ui_bridge_intent(b, &pr, clock_ms), 5033);
    m = wait_until(b, 0, languages_seen);
    unsigned en = steamworks_language_index("english"), fr = steamworks_language_index("french"), de = steamworks_language_index("german");
    CHECK(m->profile.language == 0 && m->profile.language_count == 2 && m->profile.language_effective == en &&
          m->profile.language_wanted == steamworks_language_index("polish") && m->profile.language_reason == STEAMWORKS_LANGUAGE_ENGLISH &&
          !strcmp(m->language_names[fr], "francuski"), 5034);
    UiIntent set = {UI_INTENT_PROFILE_SET, 10001u, UI_PROFILE_VALUE(UI_PFIELD_LANGUAGE, de)};
    CHECK(ui_bridge_intent(b, &set, clock_ms) == -1 && errno == EINVAL, 5035);
    set.value = UI_PROFILE_VALUE(UI_PFIELD_LANGUAGE, fr);
    CHECK(!ui_bridge_intent(b, &set, clock_ms), 5036);
    m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->profile.language == fr && m->profile.language_effective == fr && m->profile.dirty, 5037);
    UiIntent close = {UI_INTENT_PROFILE_CLOSE, 10001u, 0};
    (void)ui_bridge_intent(b, &close, clock_ms);
    m = wait_until(b, 0, saved_seen);
    CHECK(language_changed_calls == 1 && language_changed_appid == 10001u && stored_profile.language == fr, 5038);
    ui_bridge_destroy(b);
    installed_count = 0; tile_ready = 0; launch_ready = 0;
    printf("{\"disk_covers\":true}\n");
    return 0;
}
/* B1 + B3: the Steam persona name in the model while the account is known; a playtime change of the catalog
 * (NetworkStatus.catalog_revision) reloads the window and the playtime of the open details, nothing else of them. */
static int playtime_refresh(void)
{
    targets(); memset(&cloud_state, 0, sizeof(cloud_state)); recover_rc = 1; catalog_count = 100; catalog_ok = 1; installed_count = 0;
    bumped_appid = 0; bumped_minutes = 0;
    signed_in(); snprintf(net.auth_display_name, sizeof(net.auth_display_name), "Gracz Łódź"); net.catalog_revision = 7;
    UiBridgeOps o = ops();
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 6000);
    const UiModel *m = settle(b, 0, 12, 10005u);
    CHECK(m->detail.game.appid == 10005u && m->detail.valid && m->detail.game.has_playtime && m->detail.game.playtime_minutes == 5, 6001);
    CHECK(!strcmp(m->steam_name, "Gracz Łódź") && m->account == UI_ACCOUNT_READY, 6002);
    char name[UI_NAME_BYTES]; snprintf(name, sizeof(name), "%s", m->detail.game.name);
    uint32_t calls = window_calls; m = settle(b, 0, 12, 10005u);
    CHECK(window_calls == calls && m->window[5].playtime_minutes == 5, 6003);   /* nothing changed: no reload */
    bumped_appid = 10005u; bumped_minutes = 125;
    m = settle(b, 0, 12, 10005u);
    CHECK(m->detail.game.playtime_minutes == 5 && window_calls == calls, 6004);   /* same revision: nothing read again */
    ++net.catalog_revision; uint32_t revision = m->revision;
    m = settle(b, 0, 12, 10005u);
    CHECK(window_calls > calls && m->window[5].appid == 10005u && m->window[5].playtime_minutes == 125, 6005);
    CHECK(m->detail.game.appid == 10005u && m->detail.valid && m->detail.game.has_playtime && m->detail.game.playtime_minutes == 125, 6006);
    CHECK(!strcmp(m->detail.game.name, name) && m->revision != revision, 6007);
    /* B1: offline (7, saved session) keeps the name; signed out or an error shows none. */
    net.auth_state = 7; m = settle(b, 0, 12, 0);
    CHECK(m->account == UI_ACCOUNT_RECONNECTING && !strcmp(m->steam_name, "Gracz Łódź"), 6008);
    net.auth_state = 9; m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->account == UI_ACCOUNT_ERROR && !m->steam_name[0], 6009);
    net.auth_state = 0; m = frame_sync(b, 0, 12, 0, 0);
    CHECK(!m->steam_name[0], 6010);
    ui_bridge_destroy(b);
    bumped_appid = 0;
    printf("{\"playtime_refresh\":true}\n");
    return 0;
}
/* docs/STEAM_LIBRARY_SYNC.md: Konto Steam's sync in the model - the step and counts while it runs, the result (games, date,
 * from the disk) after it, the failure and an automatic retry; nothing while Steam's account is not known. */
static int steam_sync(void)
{
    targets(); memset(&cloud_state, 0, sizeof(cloud_state)); recover_rc = 1; catalog_count = 100; catalog_ok = 1; installed_count = 0;
    signed_in(); net.steam_catalog = 1; net.steam_synced_at = 1761782400u; net.steam_from_disk = 1;
    UiBridgeOps o = ops();
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 6100);
    const UiModel *m = settle(b, 0, 12, 0);
    const UiSteamSync *y = &m->steam_sync;
    CHECK(y->state == UI_STEAM_SYNC_READY && y->games == 100 && y->from_disk && y->synchronized_at == 1761782400u && !y->step, 6101);
    uint32_t revision = m->revision;
    net.refresh_state = REFRESH_LOADING; net.sync_step = NET_SYNC_APPS; net.sync_fetched = 128; net.sync_total = 560;
    m = frame_sync(b, 0, 12, 0, 0); y = &m->steam_sync;
    CHECK(y->state == UI_STEAM_SYNC_LOADING && y->step == UI_STEAM_STEP_APPS && y->done == 128 && y->total == 560 && m->revision != revision, 6102);
    CHECK(y->games == 100 && !y->retry_seconds && !y->failure, 6103);   /* the previous library stays while it runs */
    net.sync_step = NET_SYNC_COUNT + 3; m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->steam_sync.step == UI_STEAM_STEP_NONE, 6104);   /* an unknown step is not shown */
    net.sync_step = NET_SYNC_LICENSES; net.licenses_retry_seconds = 4; net.licenses_failure = LIBERR_STEAM; m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->steam_sync.retry_seconds == 4 && m->steam_sync.failure == LIBERR_STEAM && m->steam_sync.state == UI_STEAM_SYNC_LOADING, 6105);
    net.refresh_state = REFRESH_FAILED; net.licenses_retry_seconds = 0; net.licenses_failure = LIBERR_INCOMPLETE; m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->steam_sync.state == UI_STEAM_SYNC_FAILED && m->steam_sync.failure == LIBERR_INCOMPLETE && !m->steam_sync.step && !m->steam_sync.done, 6106);
    net.refresh_state = REFRESH_IDLE; net.licenses_failure = 0; net.steam_from_disk = 0; net.steam_synced_at = 1761868800u; m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->steam_sync.state == UI_STEAM_SYNC_READY && !m->steam_sync.from_disk && m->steam_sync.synchronized_at == 1761868800u, 6107);
    /* offline (7, saved session): the library of the disk, no sync */
    net.auth_state = 7; m = settle(b, 0, 12, 0);
    CHECK(m->account == UI_ACCOUNT_RECONNECTING && m->steam_sync.state == UI_STEAM_SYNC_READY, 6108);
    /* signed out: nothing */
    net.auth_state = 0; m = frame_sync(b, 0, 12, 0, 0);
    CHECK(m->steam_sync.state == UI_STEAM_SYNC_NONE && m->steam_sync.games == UI_UNKNOWN && !m->steam_sync.synchronized_at, 6109);
    ui_bridge_destroy(b);
    printf("{\"steam_sync\":true}\n");
    return 0;
}
/* Night 2026-11-15 P1/P3: "Ostatnia sesja" reaches the details; "Resetuj Windows…" runs on the worker with one notice per result. */
static atomic_int winreset_rc_fake, winreset_calls; static _Atomic uint32_t winreset_seen;
static int fake_windows_reset(void *c, uint32_t appid) { (void)c; atomic_fetch_add(&winreset_calls, 1); atomic_store(&winreset_seen, appid); return atomic_load(&winreset_rc_fake); }
static int windows_reset(void)
{
    targets();
    memset(installed, 0, sizeof(installed)); installed_count = 3;
    for (unsigned i = 0; i < 3; ++i) { installed[i].appid = 10001u + i; installed[i].target_id = STORAGE_ID_USB(0); installed[i].state = INSTALL_INSTALLED; installed[i].updated_utc = 100 + i; }
    UiBridgeOps o = ops();
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 6200);
    signed_in();
    const UiModel *m = settle(b, 0, 12, 10002);
    CHECK(m->detail.game.appid == 10002 && m->detail.last_code == SESSION_REASON_CRASH_AT && m->detail.last_offset == 0xF20D &&
          !strcmp(m->detail.last_name, "xaudio2_7.dll"), 6201);
    CHECK(m->windows_reset_feature == UI_FEATURE_MISSING, 6202);   /* no op: no row */
    UiIntent rs = {UI_INTENT_WINDOWS_RESET, 10002u, 0};
    CHECK(ui_bridge_intent(b, &rs, clock_ms) == 1 && m->notice == UI_NOTICE_UNAVAILABLE, 6203);
    m = settle(b, 0, 12, 10001);
    CHECK(m->detail.game.appid == 10001 && m->detail.last_code == 0 && !m->detail.last_name[0], 6204);
    ui_bridge_destroy(b);
    o.windows_reset = fake_windows_reset;
    b = ui_bridge_create(&o);
    CHECK(b, 6205);
    m = settle(b, 0, 12, 10002);
    CHECK(m->windows_reset_feature == UI_FEATURE_READY, 6206);
    UiIntent bad = {UI_INTENT_WINDOWS_RESET, 0, 0};
    CHECK(ui_bridge_intent(b, &bad, clock_ms) == -1, 6207);
    CHECK(!ui_bridge_intent(b, &rs, clock_ms), 6208);
    CHECK(ui_bridge_intent(b, &rs, clock_ms) == 1 && m->notice == UI_NOTICE_BUSY, 6209);   /* one job at a time */
    m = notice_wait(b, UI_NOTICE_WINDOWS_RESET);
    CHECK(m->notice == UI_NOTICE_WINDOWS_RESET && atomic_load(&winreset_calls) == 1 && atomic_load(&winreset_seen) == 10002u, 6210);
    atomic_store(&winreset_rc_fake, 1);
    CHECK(!ui_bridge_intent(b, &rs, clock_ms), 6211);
    m = notice_wait(b, UI_NOTICE_WINDOWS_RESET_NONE);
    CHECK(m->notice == UI_NOTICE_WINDOWS_RESET_NONE, 6212);
    atomic_store(&winreset_rc_fake, -1);
    CHECK(!ui_bridge_intent(b, &rs, clock_ms), 6213);
    m = notice_wait(b, UI_NOTICE_WINDOWS_RESET_FAILED);
    CHECK(m->notice == UI_NOTICE_WINDOWS_RESET_FAILED && atomic_load(&winreset_calls) == 3, 6214);
    ui_bridge_destroy(b);
    printf("{\"windows_reset\":true}\n");
    return 0;
}
/* 1.4.5 memory fix question: the session result asks (only with the op), the answer runs on the worker once and its state stays
 * on the result screen; a wrong game, a second answer or a closed screen change nothing. */
static atomic_int memfix_calls, memfix_accept_seen, memfix_rc_fake; static _Atomic uint32_t memfix_seen;
static int fake_memory_fix(void *c, uint32_t appid, int accept)
{ (void)c; atomic_fetch_add(&memfix_calls, 1); atomic_store(&memfix_seen, appid); atomic_store(&memfix_accept_seen, accept); usleep(20000);
  return atomic_load(&memfix_rc_fake); }
static const UiModel *memfix_wait(UiBridge *b, int state)
{
    const UiModel *m = NULL;
    for (int i = 0; i < 300; ++i) { m = frame_sync(b, 0, 12, 10003, 0); if (m->launch.memory_fix == state) break; usleep(2000); }
    return m;
}
static int memory_fix(void)
{
    targets(); installed_count = 0; memset(&cloud_state, 0, sizeof(cloud_state)); cloud_ready = 1; launch_ready = 1;
    recover_rc = 0; memset(&recover_report, 0, sizeof(recover_report)); recover_report.appid = 10005; recover_report.outcome = UI_OUTCOME_CRASH;
    recover_report.started_at = 1761300000; recover_report.ended_at = 1761300060; recover_report.memory_offer = 1;
    UiBridgeOps o = ops();
    UiBridge *b = ui_bridge_create(&o);   /* no op: never asked */
    const UiModel *m = launch_wait(b, UI_LAUNCH_RESULT);
    CHECK(m->launch.state == UI_LAUNCH_RESULT && m->launch.memory_fix == UI_MEMFIX_NONE, 6300);
    UiIntent yes = {UI_INTENT_MEMORY_FIX, 10005u, 1}, no = {UI_INTENT_MEMORY_FIX, 10005u, 0}, other = {UI_INTENT_MEMORY_FIX, 10004u, 1};
    CHECK(ui_bridge_intent(b, &yes, clock_ms) == 1, 6301);
    ui_bridge_destroy(b);
    o.memory_fix = fake_memory_fix;
    b = ui_bridge_create(&o);
    m = launch_wait(b, UI_LAUNCH_RESULT);
    CHECK(m->launch.appid == 10005 && m->launch.memory_fix == UI_MEMFIX_ASK, 6302);
    CHECK(ui_bridge_intent(b, &other, clock_ms) == 1 && m->launch.memory_fix == UI_MEMFIX_ASK, 6303);   /* another game */
    CHECK(!ui_bridge_intent(b, &yes, clock_ms) && m->launch.memory_fix == UI_MEMFIX_SAVING, 6304);
    CHECK(ui_bridge_intent(b, &no, clock_ms) == 1, 6305);                                                  /* answered */
    m = memfix_wait(b, UI_MEMFIX_ENABLED);
    CHECK(m->launch.memory_fix == UI_MEMFIX_ENABLED && atomic_load(&memfix_calls) == 1 && atomic_load(&memfix_seen) == 10005u &&
          atomic_load(&memfix_accept_seen) == 1 && m->launch.state == UI_LAUNCH_RESULT, 6306);
    ui_bridge_destroy(b);
    /* No; a failed write; no offer in the report */
    b = ui_bridge_create(&o);
    m = launch_wait(b, UI_LAUNCH_RESULT);
    CHECK(!ui_bridge_intent(b, &no, clock_ms), 6307);
    m = memfix_wait(b, UI_MEMFIX_DECLINED);
    CHECK(m->launch.memory_fix == UI_MEMFIX_DECLINED && atomic_load(&memfix_accept_seen) == 0 && atomic_load(&memfix_calls) == 2, 6308);
    ui_bridge_destroy(b);
    atomic_store(&memfix_rc_fake, -1);
    b = ui_bridge_create(&o);
    m = launch_wait(b, UI_LAUNCH_RESULT);
    CHECK(!ui_bridge_intent(b, &yes, clock_ms), 6309);
    m = memfix_wait(b, UI_MEMFIX_FAILED);
    CHECK(m->launch.memory_fix == UI_MEMFIX_FAILED && atomic_load(&memfix_calls) == 3, 6310);
    /* closed while saving: the screen is gone, the answer still runs */
    ui_bridge_destroy(b);
    atomic_store(&memfix_rc_fake, 0);
    b = ui_bridge_create(&o);
    m = launch_wait(b, UI_LAUNCH_RESULT);
    CHECK(!ui_bridge_intent(b, &yes, clock_ms), 6311);
    UiIntent close = {UI_INTENT_LAUNCH_CLOSE, 10005u, 0};
    (void)ui_bridge_intent(b, &close, clock_ms);
    for (int i = 0; i < 300 && atomic_load(&memfix_calls) < 4; ++i) { m = frame_sync(b, 0, 12, 10003, 0); usleep(2000); }
    m = frame_sync(b, 0, 12, 10003, 0);
    CHECK(atomic_load(&memfix_calls) == 4 && m->launch.state == UI_LAUNCH_IDLE && m->launch.memory_fix == UI_MEMFIX_NONE, 6312);
    ui_bridge_destroy(b);
    recover_report.memory_offer = 0;
    b = ui_bridge_create(&o);
    m = launch_wait(b, UI_LAUNCH_RESULT);
    CHECK(m->launch.memory_fix == UI_MEMFIX_NONE && ui_bridge_intent(b, &yes, clock_ms) == 1, 6313);
    ui_bridge_destroy(b);
    recover_rc = 1;
    printf("{\"memory_fix\":true}\n");
    return 0;
}
static int relaunch(void)
{
    targets(); installed_count = 0; launch_ready = 1; preflight_error = start_error = 0;
    recover_rc = 0; signed_in();
    UiBridgeOps o = ops(); o.cloud_sync = NULL; o.memory_fix = fake_memory_fix;
    const uint32_t appid = 10005;
    UiIntent retry = {UI_INTENT_LAUNCH_RETRY, appid, 0}, other = {UI_INTENT_LAUNCH_RETRY, appid - 1, 0};
    static const struct { uint8_t outcome, saved, launcher_exit, content; unsigned seconds; int shown; } cases[] = {
        {UI_OUTCOME_CRASH, 0, 0, 0, 20, 0},
        {UI_OUTCOME_CLEAN, SESSION_CHANGE_EXECUTABLE, 0, 1, 20, 0},
        {UI_OUTCOME_CLEAN, 0, 1, 0, 20, 0},
        {UI_OUTCOME_NO_LOG, SESSION_CHANGE_EXECUTABLE, 0, 0, 20, 1},
        {UI_OUTCOME_UNKNOWN, SESSION_CHANGE_EXECUTABLE, 0, 0, 20, 1},
        {UI_OUTCOME_NO_LOG, SESSION_CHANGE_ARGUMENTS, 0, 0, 20, 0},
        {UI_OUTCOME_CRASH, SESSION_CHANGE_EXECUTABLE, 0, 1, 300, 1},
        {UI_OUTCOME_NO_FRAME, SESSION_CHANGE_ARGUMENTS, 0, 0, 20, 1},
        {UI_OUTCOME_START_FAILED, SESSION_CHANGE_WORKDIR, 0, 0, 20, 1},
        {UI_OUTCOME_START_FAILED, 0, 0, 0, 0, 0},
        {UI_OUTCOME_CLOSE_TIMEOUT, SESSION_CHANGE_EPIC_ARGS, 0, 0, 20, 1},
        {UI_OUTCOME_CLEAN, SESSION_CHANGE_EXECUTABLE, 1, 1, SESSION_MEMFIX_WINDOW_S - 1, 1},
        {UI_OUTCOME_CLEAN, SESSION_CHANGE_EXECUTABLE, 1, 1, SESSION_MEMFIX_WINDOW_S, 0},
        {UI_OUTCOME_CLEAN, SESSION_CHANGE_EXECUTABLE, 1, 0, 300, 1}};
    for (unsigned i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        recover_report = (UiLaunchReport){.appid = appid, .outcome = cases[i].outcome, .session_changes = cases[i].saved,
                                          .launcher_exit = cases[i].launcher_exit, .content = cases[i].content,
                                          .started_at = 1761300000, .ended_at = 1761300000 + cases[i].seconds};
        if(cases[i].outcome==UI_OUTCOME_START_FAILED){
            if(cases[i].saved)recover_report.online_failure=9;
            else recover_report.online_start_stage=SO_STAGE_TITLE;
        }
        UiBridge *b = ui_bridge_create(&o);
        const UiModel *m = launch_wait(b, UI_LAUNCH_RESULT);
        CHECK(m->launch.online_stage==(recover_report.online_failure?208:recover_report.online_start_stage)&&
              m->last_launch_codes.online_stage==m->launch.online_stage,6319);
        CHECK(m->launch.state == UI_LAUNCH_RESULT && m->launch.relaunch_changes == (cases[i].shown ? cases[i].saved : 0), 6320);
        CHECK(ui_bridge_intent(b, &other, clock_ms) == 1, 6321);
        if (cases[i].shown) {
            uint32_t session = m->launch.session;
            CHECK(!ui_bridge_intent(b, &retry, clock_ms), 6322);
            CHECK(m->launch.state == UI_LAUNCH_PREFLIGHT && m->launch.session != session && !m->launch.relaunch_changes, 6323);
            m = launch_wait(b, UI_LAUNCH_WAITING);
            CHECK(m->launch.state == UI_LAUNCH_WAITING && m->launch.appid == appid && started_appid == appid, 6324);
        } else CHECK(ui_bridge_intent(b, &retry, clock_ms) == 1 && m->launch.state == UI_LAUNCH_RESULT, 6325);
        ui_bridge_destroy(b);
    }

    recover_report = (UiLaunchReport){.appid = appid, .outcome = UI_OUTCOME_CRASH, .session_changes = SESSION_CHANGE_EXECUTABLE,
                                     .memory_offer = 1};
    UiBridge *b = ui_bridge_create(&o);
    const UiModel *m = launch_wait(b, UI_LAUNCH_RESULT);
    CHECK(m->launch.relaunch_changes && m->launch.memory_fix == UI_MEMFIX_ASK, 6326);
    UiIntent yes = {UI_INTENT_MEMORY_FIX, appid, 1};
    CHECK(!ui_bridge_intent(b, &yes, clock_ms) && ui_bridge_intent(b, &retry, clock_ms) == 1, 6327);
    m = memfix_wait(b, UI_MEMFIX_ENABLED);
    CHECK(m->launch.relaunch_changes == SESSION_CHANGE_EXECUTABLE && m->launch.memory_fix == UI_MEMFIX_ENABLED, 6328);
    CHECK(!ui_bridge_intent(b, &retry, clock_ms), 6329);
    ui_bridge_destroy(b);

    recover_report.memory_offer = 0;
    memset(&net, 0, sizeof(net));
    b = ui_bridge_create(&o);
    m = launch_wait(b, UI_LAUNCH_RESULT);
    CHECK(ui_bridge_intent(b, &retry, clock_ms) == 1 && m->notice == UI_NOTICE_SIGN_IN_STEAM &&
          m->launch.state == UI_LAUNCH_RESULT, 6330);
    ui_bridge_destroy(b);

    cloud_ready = 1; cloud_sync_rc = 0; cloud_sync_calls = 0; memset(&cloud_state, 0, sizeof(cloud_state));
    o.cloud_sync = fake_cloud_sync;
    b = ui_bridge_create(&o);
    m = launch_wait(b, UI_LAUNCH_RESULT);
    CHECK(m->launch.after_cloud == UI_STEP_PENDING && ui_bridge_intent(b, &retry, clock_ms) == 1 &&
          m->notice == UI_NOTICE_BUSY && !cloud_sync_calls, 6331);
    signed_in();
    for (int i = 0; i < 200 && m->launch.after_cloud != UI_STEP_ACTIVE; ++i) {
        m = frame_sync(b, 0, 12, 10003, 0); usleep(1000);
    }
    CHECK(m->launch.after_cloud == UI_STEP_ACTIVE && ui_bridge_intent(b, &retry, clock_ms) == 1 &&
          m->launch.state == UI_LAUNCH_RESULT && cloud_sync_calls == 1 && cloud_phase == UI_CLOUD_PHASE_AFTER, 6332);
    cloud_state.state = UI_CLOUD_DONE;
    m = frame_sync(b, 0, 12, 10003, 0);
    CHECK(m->launch.after_cloud == UI_STEP_DONE && !ui_bridge_intent(b, &retry, clock_ms), 6333);
    m = launch_wait(b, UI_LAUNCH_CLOUD);
    CHECK(m->launch.state == UI_LAUNCH_CLOUD && m->launch.appid == appid, 6334);
    m = frame_sync(b, 0, 12, 10003, 0);
    CHECK(cloud_sync_calls == 2 && cloud_phase == UI_CLOUD_PHASE_BEFORE, 6337);
    cloud_state.state = UI_CLOUD_DONE;
    m = launch_wait(b, UI_LAUNCH_WAITING);
    CHECK(m->launch.state == UI_LAUNCH_WAITING && started_appid == appid, 6338);
    ui_bridge_destroy(b);

    o.cloud_sync = NULL; o.epic_status = fake_epic_status; o.epic_command = fake_epic_command;
    epic_fake = (UiEpic){.state = UI_EPIC_SIGNED_IN};
    recover_report.appid = GAME_ID(PROVIDER_EPIC, 7);
    retry.appid = recover_report.appid;
    b = ui_bridge_create(&o);
    m = launch_wait(b, UI_LAUNCH_RESULT);
    CHECK(m->accounts_known & (1u << PROVIDER_EPIC), 6335);
    epic_fake.state = UI_EPIC_EXPIRED;   /* the model still says signed in */
    CHECK(ui_bridge_intent(b, &retry, clock_ms) == 1 && m->notice == UI_NOTICE_SIGN_IN_EPIC &&
          m->launch.state == UI_LAUNCH_RESULT, 6336);
    ui_bridge_destroy(b);
    recover_rc = 1;
    printf("{\"relaunch\":true}\n");
    return 0;
}
/* Night 2026-11-15 L3 (docs/GAME_PRESETS.md): "Moje presety" commands run on the worker one at a time; SAVE/UPDATE take the
 * editor's copy (unsaved changes count), APPLY saves the editor first and reloads it afterwards, names go through the text
 * call, every result gives one notice, a build without the op has no feature. */
static int preset_calls_fake, preset_rc_fake, preset_errno_fake, preset_changed_fake, preset_had_profile, preset_profile_mode, preset_failed_fake;
static UiPresetJob preset_job_fake; static int preset_saves_before;
static int fake_preset_run(void *c, const UiPresetJob *job, const GameProfile *profile, UiPresets *out, UiPresetReport *report)
{
    (void)c; ++preset_calls_fake; preset_job_fake = *job; preset_had_profile = profile != NULL; preset_profile_mode = profile ? profile->input_mode : -1;
    preset_saves_before = profile_saves;
    memset(out, 0, sizeof(*out)); memset(report, 0, sizeof(*report));
    out->appid = job->appid; out->state = UI_PRESETS_READY; out->count = 2; out->linked = 7;
    out->entries[0].id = 4; snprintf(out->entries[0].name, sizeof(out->entries[0].name), "Pad");
    out->entries[1].id = 7; out->entries[1].games = 3; snprintf(out->entries[1].name, sizeof(out->entries[1].name), "Klawiatura");
    if (job->command == UI_PRESET_CMD_SCAN) { out->file_count = 1; snprintf(out->files[0].path, sizeof(out->files[0].path), "preset-pad.ps5pcgl");
        out->files[0].kind = UI_PRESET_FILE_PRESET; out->files[0].target = STORAGE_ID_USB(0); }
    report->game_changed = (uint8_t)preset_changed_fake; report->failed = (unsigned)preset_failed_fake;
    report->import_kind = UI_PRESET_FILE_GAME;
    if (preset_rc_fake) { report->rc = -1; report->error = preset_errno_fake; errno = preset_errno_fake; return -1; }
    return 0;
}
static const UiModel *preset_wait(UiBridge *b)
{
    const UiModel *m = NULL;
    for (int i = 0; i < 300; ++i) { m = frame_sync(b, 0, 12, 10003, 0); if (!m->presets.busy && m->profile.state != UI_PROFILE_LOADING && m->profile.state != UI_PROFILE_SAVING) break; usleep(2000); }
    return m;
}
static int presets_l3(void)
{
    targets(); installed_count = 0; profile_exists = 0; profile_saves = profile_loads = 0;
    UiBridgeOps o = ops();
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 6400);
    signed_in();
    const UiModel *m = settle(b, 0, 12, 10003);
    CHECK(m->preset_feature == UI_FEATURE_MISSING, 6401);
    UiIntent list = {UI_INTENT_PRESET, 10003u, UI_PRESET_VALUE(UI_PRESET_CMD_LIST, 0, 0)};
    CHECK(ui_bridge_intent(b, &list, clock_ms) == 1 && m->notice == UI_NOTICE_UNAVAILABLE, 6402);
    ui_bridge_destroy(b);
    o.preset_run = fake_preset_run;
    b = ui_bridge_create(&o);
    CHECK(b, 6403);
    m = settle(b, 0, 12, 10003);
    CHECK(m->preset_feature == UI_FEATURE_READY, 6404);
    UiIntent bad = {UI_INTENT_PRESET, 10003u, UI_PRESET_VALUE(UI_PRESET_CMD_SAVE, 0, 0)};
    CHECK(ui_bridge_intent(b, &bad, clock_ms) == -1, 6405);   /* SAVE / RENAME only with a typed name */
    bad.value = UI_PRESET_VALUE(UI_PRESET_CMD_APPLY, 0, 0);
    CHECK(ui_bridge_intent(b, &bad, clock_ms) == 1 && m->notice == UI_NOTICE_UNAVAILABLE, 6406);   /* no list yet */
    CHECK(!ui_bridge_intent(b, &list, clock_ms) && m->presets.busy && m->presets.state == UI_PRESETS_LOADING && m->presets.appid == 10003u, 6407);
    CHECK(ui_bridge_intent(b, &list, clock_ms) == 1 && m->notice == UI_NOTICE_BUSY, 6408);   /* one command at a time */
    m = preset_wait(b);
    CHECK(!m->presets.busy && m->presets.state == UI_PRESETS_READY && m->presets.count == 2 && m->presets.linked == 7 &&
          !strcmp(m->presets.entries[1].name, "Klawiatura") && preset_calls_fake == 1 && preset_job_fake.command == UI_PRESET_CMD_LIST, 6409);
    /* the editor of the game: SAVE takes its copy with the unsaved change */
    UiIntent in = {UI_INTENT_PROFILE, 10003, 0};
    CHECK(!ui_bridge_intent(b, &in, clock_ms), 6410);
    m = settle(b, 0, 12, 10003);
    CHECK(m->profile.state == UI_PROFILE_READY, 6411);
    in.kind = UI_INTENT_PROFILE_SET; in.value = UI_PROFILE_VALUE(UI_PFIELD_MODE, GAME_INPUT_MIXED);
    CHECK(!ui_bridge_intent(b, &in, clock_ms) && m->profile.dirty, 6412);
    char long_name[80]; memset(long_name, 'x', 60); long_name[60] = 0;
    CHECK(ui_bridge_profile_text(b, 10003, UI_PTEXT_PRESET_NAME, long_name, clock_ms) == 1 && m->notice == UI_NOTICE_PRESET_FAILED, 6413);
    CHECK(!ui_bridge_profile_text(b, 10003, UI_PTEXT_PRESET_NAME, "Mój pad", clock_ms), 6414);
    m = preset_wait(b);
    CHECK(preset_job_fake.command == UI_PRESET_CMD_SAVE && !strcmp(preset_job_fake.name, "Mój pad") && preset_had_profile &&
          preset_profile_mode == GAME_INPUT_MIXED && m->notice == UI_NOTICE_PRESET_SAVED && m->profile.dirty, 6415);
    /* rename by row, update with a game that could not be written */
    CHECK(!ui_bridge_profile_text(b, 10003, UI_PTEXT_PRESET_RENAME + 1u, "Mysz", clock_ms), 6416);
    m = preset_wait(b);
    CHECK(preset_job_fake.command == UI_PRESET_CMD_RENAME && preset_job_fake.preset == 7 && !strcmp(preset_job_fake.name, "Mysz") &&
          m->notice == UI_NOTICE_PRESET_RENAMED, 6417);
    CHECK(ui_bridge_profile_text(b, 10003, UI_PTEXT_PRESET_RENAME + 5u, "x", clock_ms) == 1, 6418);   /* no such row */
    preset_failed_fake = 1;
    UiIntent cmd = {UI_INTENT_PRESET, 10003u, UI_PRESET_VALUE(UI_PRESET_CMD_UPDATE, 0, 0)};
    CHECK(!ui_bridge_intent(b, &cmd, clock_ms), 6419);
    m = preset_wait(b);
    CHECK(preset_job_fake.command == UI_PRESET_CMD_UPDATE && preset_job_fake.preset == 4 && preset_had_profile && m->notice == UI_NOTICE_PRESET_PARTIAL, 6420);
    preset_failed_fake = 0;
    /* APPLY: the editor's pending change is saved first, the editor reloads what the command wrote */
    preset_changed_fake = 1;
    int saves = profile_saves, loads = profile_loads;
    cmd.value = UI_PRESET_VALUE(UI_PRESET_CMD_APPLY, 1, 0);
    CHECK(!ui_bridge_intent(b, &cmd, clock_ms), 6421);
    m = preset_wait(b);
    for (int i = 0; i < 500 && !(profile_loads == loads + 1 && m->profile.state == UI_PROFILE_READY); ++i) { m = frame_sync(b, 0, 12, 10003, 0); usleep(2000); }
    if (m->notice != UI_NOTICE_PRESET_APPLIED) fprintf(stderr, "dbg cmd %d preset %u had %d saves_before %d saves %d notice %d loads %d/%d state %d dirty %d\n", preset_job_fake.command, preset_job_fake.preset,
            preset_had_profile, preset_saves_before, saves, m->notice, profile_loads, loads, m->profile.state, m->profile.dirty);
    CHECK(preset_job_fake.command == UI_PRESET_CMD_APPLY && preset_job_fake.preset == 7 && !preset_had_profile && preset_saves_before == saves + 1 &&
          m->notice == UI_NOTICE_PRESET_APPLIED && profile_loads == loads + 1 && m->profile.state == UI_PROFILE_READY && !m->profile.dirty, 6422);
    preset_changed_fake = 0;
    /* export of the game's settings to a drive; scan and import of the file found */
    cmd.value = UI_PRESET_VALUE(UI_PRESET_CMD_EXPORT_GAME, 0, STORAGE_ID_USB(0));
    CHECK(!ui_bridge_intent(b, &cmd, clock_ms), 6423);
    m = preset_wait(b);
    CHECK(preset_job_fake.command == UI_PRESET_CMD_EXPORT_GAME && preset_job_fake.target == STORAGE_ID_USB(0) && preset_had_profile &&
          m->notice == UI_NOTICE_PRESET_EXPORTED, 6424);
    cmd.value = UI_PRESET_VALUE(UI_PRESET_CMD_IMPORT, 0, 0);
    CHECK(ui_bridge_intent(b, &cmd, clock_ms) == 1 && m->notice == UI_NOTICE_UNAVAILABLE, 6425);   /* nothing scanned yet */
    cmd.value = UI_PRESET_VALUE(UI_PRESET_CMD_SCAN, 0, 0);
    CHECK(!ui_bridge_intent(b, &cmd, clock_ms) && m->presets.files_state == UI_PRESETS_LOADING, 6426);
    m = preset_wait(b);
    CHECK(m->presets.files_state == UI_PRESETS_READY && m->presets.file_count == 1, 6427);
    cmd.value = UI_PRESET_VALUE(UI_PRESET_CMD_IMPORT, 0, 0);
    CHECK(!ui_bridge_intent(b, &cmd, clock_ms), 6428);
    m = preset_wait(b);
    CHECK(preset_job_fake.command == UI_PRESET_CMD_IMPORT && !strcmp(preset_job_fake.path, "preset-pad.ps5pcgl") &&
          preset_job_fake.target == STORAGE_ID_USB(0) && m->notice == UI_NOTICE_PRESET_IMPORTED_GAME && m->presets.file_count == 1, 6429);
    /* failures: name taken, full, drive gone, damaged file */
    preset_rc_fake = 1; preset_errno_fake = EEXIST;
    CHECK(!ui_bridge_profile_text(b, 10003, UI_PTEXT_PRESET_NAME, "Pad", clock_ms), 6430);
    m = preset_wait(b); CHECK(m->notice == UI_NOTICE_PRESET_EXISTS, 6431);
    preset_errno_fake = ENOSPC;
    CHECK(!ui_bridge_profile_text(b, 10003, UI_PTEXT_PRESET_NAME, "Nowy", clock_ms), 6432);
    m = preset_wait(b); CHECK(m->notice == UI_NOTICE_PRESET_FULL, 6433);
    preset_errno_fake = ENODEV; cmd.value = UI_PRESET_VALUE(UI_PRESET_CMD_EXPORT_PRESET, 0, 99);
    CHECK(!ui_bridge_intent(b, &cmd, clock_ms), 6434);
    m = preset_wait(b); CHECK(m->notice == UI_NOTICE_NO_TARGET, 6435);
    preset_rc_fake = 0;
    ui_bridge_destroy(b);
    printf("{\"presets_l3\":true}\n");
    return 0;
}
/* Night 2026-11-15 L2 (docs/STEAM_INSTALL_L2.md): the DLC list is copied every frame, the three intents reach their ops with one
 * notice per result, and a build without the ops has no feature. */
static int dlc_queries_fake, dlc_sets_fake, steam_paths_fake, dlc_rc_fake, dlc_errno_fake;
static uint32_t dlc_seen_fake; static int dlc_on_fake, steam_on_fake; static uint8_t dlc_state_fake = UI_DLC_READY;
static int fake_dlc_query(void *c, uint32_t appid) { (void)c; (void)appid; ++dlc_queries_fake; if (dlc_rc_fake) errno = dlc_errno_fake; return dlc_rc_fake; }
static void fake_dlc_status(void *c, UiDlcList *out)
{
    (void)c; memset(out, 0, sizeof(*out)); out->appid = 10002; out->state = dlc_state_fake; out->count = 1; out->pending = (uint8_t)(dlc_sets_fake > 0);
    out->entries[0].appid = 401; out->entries[0].enabled = (uint8_t)!dlc_sets_fake; out->entries[0].size = 4096; snprintf(out->entries[0].name, sizeof(out->entries[0].name), "Pakiet");
}
static int fake_dlc_set(void *c, uint32_t appid, uint32_t dlc, int on) { (void)c; (void)appid; if (dlc_rc_fake) { errno = dlc_errno_fake; return -1; } ++dlc_sets_fake; dlc_seen_fake = dlc; dlc_on_fake = on; return 0; }
static int fake_steam_path(void *c, uint32_t appid, int on) { (void)c; (void)appid; if (dlc_rc_fake) { errno = dlc_errno_fake; return -1; } ++steam_paths_fake; steam_on_fake = on; return 0; }
/* 1.4.5 "Dostęp przez sieć" (docs/LAN_ACCESS.md): no ops = no feature; the state is copied every frame; on/off reach the op. */
static int fake_lan_on, fake_lan_calls, fake_lan_rc;
static unsigned fake_lan_theme;
static void fake_lan_status(void *c, unsigned theme, UiLanWeb *out)
{
    (void)c; fake_lan_theme = theme; out->state = fake_lan_on ? UI_LAN_WEB_ON : fake_lan_rc ? UI_LAN_WEB_FAILED : UI_LAN_WEB_OFF;
    if (fake_lan_on) { snprintf(out->url, sizeof(out->url), "http://198.51.100.20:9040/"); snprintf(out->code, sizeof(out->code), "123456"); out->files = 3; }
}
static int fake_lan_set(void *c, int on) { (void)c; ++fake_lan_calls; if (fake_lan_rc && on) { errno = EADDRNOTAVAIL; return -1; } fake_lan_on = on; return 0; }
static int lan_web(void)
{
    targets();
    UiBridgeOps o = ops();
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 6400);
    signed_in();
    const UiModel *m = settle(b, 0, 12, 0);
    UiIntent on = {UI_INTENT_LAN_WEB, 0, 1}, off = {UI_INTENT_LAN_WEB, 0, 0}, bad = {UI_INTENT_LAN_WEB, 0, 2};
    CHECK(m->lan_web.feature == UI_FEATURE_MISSING && ui_bridge_intent(b, &on, clock_ms) == 1 && m->notice == UI_NOTICE_UNAVAILABLE, 6401);
    ui_bridge_destroy(b);
    o.lan_web_status = fake_lan_status; o.lan_web_set = fake_lan_set;
    b = ui_bridge_create(&o);
    CHECK(b, 6402);
    m = settle(b, 0, 12, 0);
    CHECK(m->lan_web.feature == UI_FEATURE_READY && m->lan_web.state == UI_LAN_WEB_OFF && !m->lan_web.url[0], 6403);
    CHECK(!ui_bridge_intent(b, &on, clock_ms) && fake_lan_calls == 1, 6404);
    m = settle(b, 0, 12, 0);
    CHECK(m->lan_web.state == UI_LAN_WEB_ON && !strcmp(m->lan_web.url, "http://198.51.100.20:9040/") && !strcmp(m->lan_web.code, "123456") && m->lan_web.files == 3, 6405);
    UiIntent theme = {UI_INTENT_PREF_THEME, 0, UI_THEME_GOG};
    CHECK(!ui_bridge_intent(b, &theme, clock_ms), 6410);
    m = settle(b, 0, 12, 0);
    CHECK(fake_lan_theme == UI_THEME_GOG && fake_lan_calls == 1 && m->lan_web.state == UI_LAN_WEB_ON, 6411);
    CHECK(!ui_bridge_intent(b, &off, clock_ms) && fake_lan_calls == 2, 6406);
    m = settle(b, 0, 12, 0);
    CHECK(m->lan_web.state == UI_LAN_WEB_OFF && !m->lan_web.code[0] && !m->lan_web.url[0], 6407);   /* nothing stays in the model */
    fake_lan_rc = -1;
    CHECK(!ui_bridge_intent(b, &on, clock_ms) && fake_lan_calls == 3, 6408);
    m = settle(b, 0, 12, 0);
    CHECK(m->lan_web.state == UI_LAN_WEB_FAILED, 6409);
    CHECK(ui_bridge_intent(b, &bad, clock_ms) == -1 && fake_lan_calls == 3, 6410);
    ui_bridge_destroy(b);
    printf("{\"lan_web\":true}\n");
    return 0;
}
static int dlc_l2(void)
{
    targets();
    memset(installed, 0, sizeof(installed)); installed_count = 2;
    for (unsigned i = 0; i < 2; ++i) { installed[i].appid = 10001u + i; installed[i].target_id = STORAGE_ID_USB(0); installed[i].state = INSTALL_INSTALLED; installed[i].updated_utc = 100 + i; }
    UiBridgeOps o = ops();
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 6300);
    signed_in();
    const UiModel *m = settle(b, 0, 12, 10002);
    CHECK(m->dlc_feature == UI_FEATURE_MISSING && !m->dlc.appid, 6301);   /* no ops: no rows */
    UiIntent list = {UI_INTENT_DLC_LIST, 10002u, 0}, off = {UI_INTENT_DLC_SET, 10002u, 401u}, on = {UI_INTENT_DLC_SET, 10002u, 401u | UI_DLC_ENABLE},
             path = {UI_INTENT_STEAM_PATH, 10002u, 1};
    CHECK(ui_bridge_intent(b, &list, clock_ms) == 1 && m->notice == UI_NOTICE_UNAVAILABLE, 6302);
    ui_bridge_destroy(b);
    o.dlc_query = fake_dlc_query; o.dlc_status = fake_dlc_status; o.dlc_set = fake_dlc_set; o.steam_path_set = fake_steam_path;
    b = ui_bridge_create(&o);
    CHECK(b, 6303);
    m = settle(b, 0, 12, 10002);
    CHECK(m->dlc_feature == UI_FEATURE_READY && m->dlc.appid == 10002 && m->dlc.count == 1 && m->dlc.entries[0].enabled && !strcmp(m->dlc.entries[0].name, "Pakiet"), 6304);
    CHECK(!ui_bridge_intent(b, &list, clock_ms) && dlc_queries_fake == 1, 6305);
    CHECK(!ui_bridge_intent(b, &off, clock_ms) && m->notice == UI_NOTICE_DLC_QUEUED && dlc_seen_fake == 401 && !dlc_on_fake, 6306);
    m = settle(b, 0, 12, 10002);
    CHECK(m->dlc.pending && !m->dlc.entries[0].enabled, 6307);
    CHECK(!ui_bridge_intent(b, &on, clock_ms) && dlc_on_fake == 1, 6308);
    CHECK(!ui_bridge_intent(b, &path, clock_ms) && m->notice == UI_NOTICE_STEAM_PATH && steam_on_fake == 1 && m->detail.steam_path == 1, 6309);
    UiIntent bad1 = {UI_INTENT_DLC_SET, 10002u, UI_DLC_ENABLE}, bad2 = {UI_INTENT_STEAM_PATH, 10002u, 2}, bad3 = {UI_INTENT_DLC_LIST, 0, 0};
    CHECK(ui_bridge_intent(b, &bad1, clock_ms) == -1 && ui_bridge_intent(b, &bad2, clock_ms) == -1 && ui_bridge_intent(b, &bad3, clock_ms) == -1, 6310);
    dlc_rc_fake = -1; dlc_errno_fake = EBUSY;
    CHECK(ui_bridge_intent(b, &off, clock_ms) == 1 && m->notice == UI_NOTICE_BUSY, 6311);
    dlc_errno_fake = ENOTCONN;
    CHECK(ui_bridge_intent(b, &list, clock_ms) == 1 && m->notice == UI_NOTICE_OFFLINE, 6312);
    dlc_errno_fake = ENOENT;
    CHECK(ui_bridge_intent(b, &path, clock_ms) == 1 && m->notice == UI_NOTICE_NOT_INSTALLED, 6313);
    dlc_rc_fake = 0;
    ui_bridge_destroy(b);
    printf("{\"dlc_l2\":true}\n");
    return 0;
}
/* PEERS O7: the frame loop (video_ps5.c, one iteration per UI_RENDER_POLL_US = 4 ms when idle) calls ui_bridge_sync only when
 * ui_bridge_sync_due says so. Idle: about one sync per UI_BRIDGE_IDLE_SYNC_MS and no new revision. Every producer still reaches
 * the model: bridge API changes (intent, notice, view change) and a new NetworkStatus.revision / UiViewRequest / language at the
 * next iteration; producers without a revision (downloads progress, runtime progress bar, Cloud sync, account state) within
 * UI_BRIDGE_IDLE_SYNC_MS + one iteration. */
static unsigned gate_syncs;
static const UiModel *gate_step(UiBridge *b, const UiViewRequest *r)
{
    clock_ms += 4;
    if (ui_bridge_sync_due(b, &net, r, clock_ms, UI_SYNC_IDLE)) { ui_bridge_sync(b, &net, r, clock_ms); ++gate_syncs; }
    return ui_bridge_model(b);
}
/* Iterations of the loop until the model revision moves (at most 40 = 160 ms), 0 never. */
static unsigned gate_until_revision(UiBridge *b, const UiViewRequest *r)
{
    uint32_t revision = ui_bridge_model(b)->revision;
    for (unsigned i = 1; i <= 40; ++i) if (gate_step(b, r)->revision != revision) return i;
    return 0;
}
#define GATE_STEPS_MAX (UI_BRIDGE_IDLE_SYNC_MS / 4u + 1u)
static int sync_gate(void)
{
    targets(); installed_count = 0; catalog_count = 20000; queue_count = 0; memset(queue, 0, sizeof(queue));
    memset(&cloud_state, 0, sizeof(cloud_state)); cloud_ready = 1;
    UiBridgeOps o = ops();
    o.system_status = fake_sys_status; o.system_command = fake_sys_command; o.system_install = fake_sys_install;
    memset(&sys_fake, 0, sizeof(sys_fake)); sys_fake.feature = UI_FEATURE_READY; sys_count = 0; sys_rc = 0;
    signed_in();
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 7100);
    UiViewRequest r = {600, UI_WINDOW_MAX, 0, 0, 0, 0};
    CHECK(ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_IDLE) == 1 && ui_bridge_sync_due(NULL, &net, &r, clock_ms, UI_SYNC_IDLE) == 1 &&
          ui_bridge_sync_due(b, NULL, &r, clock_ms, UI_SYNC_IDLE) == 1, 7101);   /* first sync; bad arguments never skip one */
    const UiModel *m = settle(b, 600, UI_WINDOW_MAX, 0);
    for (int i = 0; i < 2000 && sys_count == 0; ++i) m = frame_sync(b, 600, UI_WINDOW_MAX, 0, 0);   /* start-up check done */
    sys_fake.busy = 0; sys_fake.up_state = UI_UPD_CURRENT; sys_fake.rt_state = UI_RTF_OK; m = settle(b, 600, UI_WINDOW_MAX, 0);
    /* Idle second: 250 iterations, at most one sync per UI_BRIDGE_IDLE_SYNC_MS, the revision stays. */
    uint32_t revision = m->revision; gate_syncs = 0;
    for (int i = 0; i < 250; ++i) m = gate_step(b, &r);
    CHECK(m->revision == revision && gate_syncs >= 1000u / (UI_BRIDGE_IDLE_SYNC_MS + 4u) && gate_syncs <= 1000u / UI_BRIDGE_IDLE_SYNC_MS + 1u, 7102);
    unsigned idle_syncs = gate_syncs;
    /* A sync just ran: the same inputs are not due before UI_BRIDGE_IDLE_SYNC_MS; a clock going back is due. */
    ui_bridge_sync(b, &net, &r, clock_ms);
    CHECK(!ui_bridge_sync_due(b, &net, &r, clock_ms + UI_BRIDGE_IDLE_SYNC_MS - 1u, UI_SYNC_IDLE) && ui_bridge_sync_due(b, &net, &r, clock_ms + UI_BRIDGE_IDLE_SYNC_MS, UI_SYNC_IDLE) &&
          ui_bridge_sync_due(b, &net, &r, clock_ms - 1u, UI_SYNC_IDLE) && ui_bridge_sync_due(b, &net, NULL, clock_ms, UI_SYNC_IDLE), 7103);
    /* Immediate (next iteration): another window, a NetworkStatus revision, an intent, a notice, a view change, the language. */
    UiViewRequest moved = r; moved.window_first += 8u;
    CHECK(ui_bridge_sync_due(b, &net, &moved, clock_ms, UI_SYNC_IDLE), 7104);
    ++net.revision; CHECK(ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_IDLE), 7105); ui_bridge_sync(b, &net, &r, clock_ms);
    UiIntent fav = {UI_INTENT_FAVORITE, 10601u, 0};
    CHECK(!ui_bridge_intent(b, &fav, clock_ms) && ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_IDLE), 7106);
    CHECK(gate_until_revision(b, &r) == 1, 7107);
    ui_bridge_notice(b, UI_NOTICE_BUSY, clock_ms);
    CHECK(ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_IDLE) && gate_until_revision(b, &r) == 1 && ui_bridge_model(b)->notice == UI_NOTICE_BUSY, 7108);
    ui_bridge_view_changed(b); CHECK(ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_IDLE), 7109); ui_bridge_sync(b, &net, &r, clock_ms);
    CHECK(!i18n_set_language("en") && ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_IDLE), 7110);
    CHECK(!i18n_set_language("pl"), 7111); ui_bridge_sync(b, &net, &r, clock_ms);
    /* Account state with a new revision: next iteration. */
    net.auth_state = 1; ++net.revision; unsigned steps = gate_until_revision(b, &r);
    CHECK(steps == 1 && ui_bridge_model(b)->library != UI_LIBRARY_READY, 7112);
    signed_in(); net.revision = 77; CHECK(gate_until_revision(b, &r) == 1, 7113); m = settle(b, 600, UI_WINDOW_MAX, 0);
    /* Producers without a revision: within UI_BRIDGE_IDLE_SYNC_MS + one iteration. */
    for (int i = 0; i < 8; ++i) (void)gate_step(b, &r);
    queue_count = 1; queue[0].appid = 10002; queue[0].state = UI_INSTALL_DOWNLOADING; queue[0].progress = 10;   /* download progress */
    steps = gate_until_revision(b, &r); CHECK(steps >= 1 && steps <= GATE_STEPS_MAX && ui_bridge_model(b)->downloads[0].progress == 10, 7114);
    queue[0].progress = 11; steps = gate_until_revision(b, &r); CHECK(steps >= 1 && steps <= GATE_STEPS_MAX && ui_bridge_model(b)->downloads[0].progress == 11, 7115);
    sys_fake.busy = 1; sys_fake.rt_state = UI_RTF_RUNNING; sys_fake.rt_done = 1; sys_fake.rt_total = 100;   /* runtime progress bar */
    steps = gate_until_revision(b, &r); CHECK(steps >= 1 && steps <= GATE_STEPS_MAX && ui_bridge_model(b)->system.rt_done == 1, 7116);
    sys_fake.rt_done = 2; steps = gate_until_revision(b, &r); CHECK(steps >= 1 && steps <= GATE_STEPS_MAX && ui_bridge_model(b)->system.rt_done == 2, 7117);
    cloud_state.state = UI_CLOUD_RUNNING; cloud_state.appid = 10002; cloud_state.done = 1; cloud_state.total = 4;   /* Cloud sync */
    steps = gate_until_revision(b, &r); CHECK(steps >= 1 && steps <= GATE_STEPS_MAX && ui_bridge_model(b)->cloud.done == 1, 7118);
    cloud_state.done = 2; steps = gate_until_revision(b, &r); CHECK(steps >= 1 && steps <= GATE_STEPS_MAX && ui_bridge_model(b)->cloud.done == 2, 7119);
    net.auth_state = 1;   /* account state without a revision (never happens in network_client, still shown) */
    steps = gate_until_revision(b, &r); CHECK(steps >= 1 && steps <= GATE_STEPS_MAX, 7120);
    signed_in(); (void)gate_until_revision(b, &r);
    queue_count = 0; memset(&cloud_state, 0, sizeof(cloud_state)); sys_fake.busy = 0; sys_fake.rt_state = UI_RTF_OK;
    m = settle(b, 600, UI_WINDOW_MAX, 0);
    /* A toast's deadline wakes the loop even just 1 ms after a sync. */
    ui_bridge_notice(b, UI_NOTICE_BUSY, clock_ms);
    clock_ms += UI_NOTICE_MS - 1; ui_bridge_sync(b, &net, &r, clock_ms);
    CHECK(m->notice == UI_NOTICE_BUSY && !ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_IDLE), 7121);
    CHECK(ui_bridge_sync_due(b, &net, &r, ++clock_ms, UI_SYNC_IDLE), 7122);
    ui_bridge_sync(b, &net, &r, clock_ms);
    CHECK(!m->notice, 7123);
    /* A later render refreshes actual changes and the new request in an input iteration. */
    CHECK(!ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_DRAW), 7124);
    CHECK(ui_bridge_sync_due(b, &net, &moved, clock_ms, UI_SYNC_DRAW), 7125);
    ui_bridge_notice(b, UI_NOTICE_BUSY, clock_ms);
    CHECK(ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_DRAW), 7126);
    ui_bridge_sync(b, &net, &moved, clock_ms);
    CHECK(!ui_bridge_sync_due(b, &net, &moved, clock_ms, UI_SYNC_DRAW) && m->window_first == moved.window_first, 7127);
    ui_bridge_destroy(b);
    printf("{\"sync_gate\":true,\"idle_syncs_per_s\":%u,\"iterations_per_s\":250}\n", idle_syncs);
    return 0;
}
/* PEERS O7 review (codex, 2026-12-15): (1) input acts on a fresh model - a skipped iteration with a pad press syncs first, and
 * the Epic session is read again at Play admission; (2) a Cloud result is never replaced unread by the next manual sync; (3) a
 * frame shows the producers' state of its iteration (render timing modelled: 4 ms iterations, 59.94 Hz draws). */
static int sync_review(void)
{
    targets(); installed_count = 0; catalog_count = 100; launch_ready = 1; cloud_ready = 1; cloud_sync_rc = 0; preflight_error = start_error = 0;
    memset(&cloud_state, 0, sizeof(cloud_state)); queue_count = 0;
    UiBridgeOps o = ops();
    o.epic_status = fake_epic_status; o.epic_command = fake_epic_command;
    o.system_status = fake_sys_status; o.system_command = fake_sys_command; o.system_install = fake_sys_install;
    memset(&sys_fake, 0, sizeof(sys_fake)); sys_fake.feature = UI_FEATURE_READY; sys_count = 0; sys_rc = 0;
    memset(&epic_fake, 0, sizeof(epic_fake)); epic_fake.state = UI_EPIC_SIGNED_IN;
    signed_in(); net.library_providers |= 1u << PROVIDER_EPIC;
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 7200);
    UiViewRequest r = {0, 12, 0, 0, 0, 0};
    const UiModel *m = settle(b, 0, 12, 0);
    for (int i = 0; i < 2000 && sys_count == 0; ++i) m = frame_sync(b, 0, 12, 0, 0);
    sys_fake.busy = 0; sys_fake.up_state = UI_UPD_CURRENT; sys_fake.rt_state = UI_RTF_OK; m = settle(b, 0, 12, 0);
    const uint32_t epic = GAME_ID(PROVIDER_EPIC, 7);
    CHECK(m->accounts_known >> PROVIDER_EPIC & 1u, 7201);
    /* (1) The Epic session ends right after a sync; the next iteration is skipped (model still says signed in). */
    ui_bridge_sync(b, &net, &r, clock_ms); epic_fake.state = UI_EPIC_EXPIRED;
    clock_ms += 4; CHECK(!ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_IDLE) && (m->accounts_known >> PROVIDER_EPIC & 1u), 7202);
    /* a pad press in that iteration: the loop syncs before acting (UI_SYNC_ACT), Play then asks to sign in */
    CHECK(ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_ACT), 7203);
    ui_bridge_sync(b, &net, &r, clock_ms);
    CHECK(!(m->accounts_known >> PROVIDER_EPIC & 1u) && !ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_ACT), 7204);   /* once per iteration */
    UiIntent play = {UI_INTENT_PLAY, epic, 0};
    CHECK(ui_bridge_intent(b, &play, clock_ms) == 1 && m->notice == UI_NOTICE_SIGN_IN_EPIC && m->launch.state == UI_LAUNCH_IDLE, 7205);
    /* Admission recheck without any sync between (the bridge reads the Epic session itself). */
    epic_fake.state = UI_EPIC_SIGNED_IN; m = settle(b, 0, 12, 0); CHECK(m->accounts_known >> PROVIDER_EPIC & 1u, 7206);
    epic_fake.state = UI_EPIC_SIGNED_OUT;
    CHECK(ui_bridge_intent(b, &play, clock_ms) == 1 && m->notice == UI_NOTICE_SIGN_IN_EPIC && m->launch.state == UI_LAUNCH_IDLE &&
          !(m->accounts_known >> PROVIDER_EPIC & 1u), 7207);
    epic_fake.state = UI_EPIC_SIGNED_IN; m = settle(b, 0, 12, 0);
    /* (2) Cloud: a manual sync running is background work and syncs each poll. */
    UiIntent cloud = {UI_INTENT_CLOUD, 10003u, 0};
    CHECK(!ui_bridge_intent(b, &cloud, clock_ms), 7208);
    clock_ms += 4; CHECK(ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_IDLE), 7209); ui_bridge_sync(b, &net, &r, clock_ms);
    CHECK(m->cloud.state == UI_CLOUD_RUNNING, 7210);
    for (int i = 0; i < 5; ++i) { clock_ms += 4; CHECK(ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_IDLE), 7211); ui_bridge_sync(b, &net, &r, clock_ms); }
    cloud_state.state = UI_CLOUD_FAILED; clock_ms += 4;
    CHECK(ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_IDLE), 7212); ui_bridge_sync(b, &net, &r, clock_ms);
    CHECK(m->notice == UI_NOTICE_CLOUD_FAILED, 7213);
    ui_bridge_frame_presented(b);
    memset(&cloud_state, 0, sizeof(cloud_state)); m = settle(b, 0, 12, 0);
    /* (3) Render timing with draws scheduled from `dirty` (VULKAN: a changed model is drawn at the next display slot, last draw
     * + 16 683 us; 4 ms iterations). Old loop = a sync every iteration; O7 = ui_bridge_sync_due + UI_SYNC_DRAW before a draw.
     * With a job running (runtime download: progress at 17 ms after a sync, then every 37 ms) the frames are the same (time and
     * value); without a job (a producer with no visible progress) a change is drawn at most UI_BRIDGE_IDLE_SYNC_MS later. */
    enum { TIMING_FRAMES = 128 };
    static uint64_t when[2][TIMING_FRAMES]; static uint64_t shown[2][TIMING_FRAMES]; unsigned count[2][2] = {{0, 0}, {0, 0}};
    unsigned same_job = 0, late_max_us = 0, syncs[2][2] = {{0, 0}, {0, 0}};
    for (int job = 1; job >= 0; --job)
        for (int mode = 0; mode < 2; ++mode) {
            sys_fake.busy = (uint8_t)job; sys_fake.rt_state = job ? UI_RTF_RUNNING : UI_RTF_OK; sys_fake.rt_total = 1000000; sys_fake.rt_done = 0;
            clock_ms = (clock_ms / 1000u + 10u) * 1000u; ui_bridge_sync(b, &net, &r, clock_ms);
            uint64_t t0 = clock_ms * 1000u, t = t0, last_draw = t0, next_change = t0 + 17000u, end = t0 + 1500000u;
            uint32_t seen = ui_bridge_model(b)->revision; int dirty = 0; unsigned n = 0;
            while (t < end) {
                t += 4000u; clock_ms = t / 1000u;
                while (next_change <= t) { ++sys_fake.rt_done; next_change += 37000u; }
                if (!mode || ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_IDLE)) { ui_bridge_sync(b, &net, &r, clock_ms); ++syncs[job][mode]; }
                if (ui_bridge_model(b)->revision != seen) { seen = ui_bridge_model(b)->revision; dirty = 1; }
                if (dirty && t >= last_draw + 16683u) {
                    if (mode && ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_DRAW)) { ui_bridge_sync(b, &net, &r, clock_ms); ++syncs[job][mode]; seen = ui_bridge_model(b)->revision; }
                    if (n < TIMING_FRAMES) { when[mode][n] = t - t0; shown[mode][n] = ui_bridge_model(b)->system.rt_done; }
                    ++n; dirty = 0; last_draw = t;
                }
            }
            count[job][mode] = n;
        }
    /* job = 0 ran last: compare it; job = 1 compared from its own pass below */
    for (unsigned i = 0; i < count[0][0] && i < count[0][1] && i < TIMING_FRAMES; ++i) {
        CHECK(shown[0][i] == shown[1][i] || shown[1][i] + 1u == shown[0][i], 7220);
        if (when[1][i] > when[0][i] && when[1][i] - when[0][i] > late_max_us) late_max_us = (unsigned)(when[1][i] - when[0][i]);
    }
    /* the last change of the window may be drawn after its end by the gated loop: one frame fewer at most */
    CHECK((count[0][0] == count[0][1] || count[0][0] == count[0][1] + 1u) && late_max_us <= UI_BRIDGE_IDLE_SYNC_MS * 1000u + 4000u, 7221);
    /* the job pass again (its arrays were overwritten), now compared frame by frame */
    for (int mode = 0; mode < 2; ++mode) {
        sys_fake.busy = 1; sys_fake.rt_state = UI_RTF_RUNNING; sys_fake.rt_done = 0;
        clock_ms = (clock_ms / 1000u + 10u) * 1000u; ui_bridge_sync(b, &net, &r, clock_ms);
        uint64_t t0 = clock_ms * 1000u, t = t0, last_draw = t0, next_change = t0 + 17000u, end = t0 + 1500000u;
        uint32_t seen = ui_bridge_model(b)->revision; int dirty = 0; unsigned n = 0;
        while (t < end) {
            t += 4000u; clock_ms = t / 1000u;
            while (next_change <= t) { ++sys_fake.rt_done; next_change += 37000u; }
            if (!mode || ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_IDLE)) ui_bridge_sync(b, &net, &r, clock_ms);
            if (ui_bridge_model(b)->revision != seen) { seen = ui_bridge_model(b)->revision; dirty = 1; }
            if (dirty && t >= last_draw + 16683u) {
                if (mode && ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_DRAW)) { ui_bridge_sync(b, &net, &r, clock_ms); seen = ui_bridge_model(b)->revision; }
                if (n < TIMING_FRAMES) { when[mode][n] = t - t0; shown[mode][n] = ui_bridge_model(b)->system.rt_done; }
                ++n; dirty = 0; last_draw = t;
            }
        }
        count[1][mode] = n;
    }
    CHECK(count[1][0] == count[1][1] && count[1][0] >= 30, 7222);
    for (unsigned i = 0; i < count[1][0] && i < TIMING_FRAMES; ++i) same_job += when[0][i] == when[1][i] && shown[0][i] == shown[1][i];
    CHECK(same_job == (count[1][0] < TIMING_FRAMES ? count[1][0] : TIMING_FRAMES) && when[0][0] == 20000u, 7223);   /* first draw at 20 ms */
    /* During a job every iteration syncs once (as before O7), also two iterations in the same millisecond; never a second sync
     * in one iteration (input and a frame after the top sync). */
    clock_ms += 4;
    CHECK(ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_IDLE), 7224); ui_bridge_sync(b, &net, &r, clock_ms);
    CHECK(!ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_ACT) && !ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_DRAW), 7225);
    CHECK(ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_IDLE), 7226); ui_bridge_sync(b, &net, &r, clock_ms);   /* same ms, next iteration */
    CHECK(!ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_ACT), 7227);
    sys_fake.busy = 0; sys_fake.rt_state = UI_RTF_OK; ui_bridge_sync(b, &net, &r, clock_ms);
    ui_bridge_destroy(b);
    printf("{\"sync_review\":true,\"job_frames\":%u,\"job_frames_same_as_old_loop\":%u,\"idle_frames\":%u,\"idle_late_max_us\":%u,"
           "\"job_syncs_old\":%u,\"job_syncs_o7\":%u,\"idle_syncs_old\":%u,\"idle_syncs_o7\":%u}\n", count[1][0], same_job, count[0][1], late_max_us,
           syncs[1][0], syncs[1][1], syncs[0][0], syncs[0][1]);
    return 0;
}
/* Publish each status through the same ops as the frame loop, then test on both sides
 * of the completion. Polls are 1 ms apart so the idle fallback cannot mask a missing gate. */
static UiGog gate_gog;
static UiLocal gate_local;
static GameUpdates gate_updates;
static CdnView gate_cdn;
static int gate_offline;
static void gate_gog_status(void *c, UiGog *out) { (void)c; *out = gate_gog; }
static void gate_local_status(void *c, UiLocal *out) { (void)c; *out = gate_local; }
static int gate_local_rescan(void *c) { (void)c; return 0; }
static unsigned gate_offline_rows(void *c, OfflineRow *rows, unsigned cap, int *scanning)
{ (void)c; (void)rows; (void)cap; *scanning = gate_offline; return 0; }
static void gate_updates_status(void *c, GameUpdates *out) { (void)c; *out = gate_updates; }
static void gate_cdn_status(void *c, unsigned provider, CdnView *out) { (void)c; (void)provider; *out = gate_cdn; }

static int sync_services(void)
{
    signed_in(); targets(); detail_size = 4096;
    UiBridgeOps o = {.catalog_window = fake_window, .catalog_lookup = fake_lookup, .cover_request = fake_cover_request, .cover_view = fake_cover_view,
        .downloads = fake_downloads, .features = fake_features, .install_table = fake_table, .detail = fake_detail,
        .local_status = gate_local_status, .local_rescan = gate_local_rescan, .offline_rows = gate_offline_rows,
        .epic_status = fake_epic_status, .epic_command = fake_epic_command, .gog_status = gate_gog_status, .gog_command = fake_epic_command,
        .meta_status = fake_meta_status, .meta_search = fake_meta_search, .meta_rename = fake_meta_rename,
        .data_scan = fake_data_scan, .data_clean = fake_data_clean, .data_status = fake_data_status,
        .cover_fetch_all = fake_fetch_all, .cover_fetch_cancel = fake_fetch_cancel, .cover_fetch_status = fake_fetch_status,
        .cache_clear = fake_cache_clear, .cache_clear_state = fake_cache_state,
        .cover_pick = fake_pick, .cover_pick_status = fake_pick_status, .cover_apply = fake_pick_apply, .cover_apply_state = fake_apply_state,
        .cdn = gate_cdn_status, .updates = gate_updates_status,
        .dlc_query = fake_dlc_query, .dlc_status = fake_dlc_status, .dlc_set = fake_dlc_set, .steam_path_set = fake_steam_path};
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 7300);
    UiViewRequest r = {0, 12, 10002, 0, 1, 1};
    (void)settle(b, 0, 12, 10002);
    CHECK(ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_IDLE), 7301);   /* table not ready and the request changed */
    ui_bridge_sync(b, &net, &r, clock_ms);
    CHECK(ui_bridge_sync_due(b, &net, &r, clock_ms + 1, UI_SYNC_IDLE), 7302);
    table_ready = 1;
    ui_bridge_sync(b, &net, &r, ++clock_ms);
    CHECK(!ui_bridge_sync_due(b, &net, &r, clock_ms + 1, UI_SYNC_IDLE), 7303);
#define SOURCE(field, active, finished, code) do { \
    (field) = (active); ui_bridge_sync(b, &net, &r, ++clock_ms); \
    CHECK(ui_bridge_sync_due(b, &net, &r, clock_ms + 1, UI_SYNC_IDLE), code); \
    (field) = (finished); ui_bridge_sync(b, &net, &r, ++clock_ms); \
    CHECK(!ui_bridge_sync_due(b, &net, &r, clock_ms + 1, UI_SYNC_IDLE), (code) + 1); \
} while (0)
    queue_count = 1; queue[0].appid = 10002; queue[0].state = UI_INSTALL_QUEUED;
    SOURCE(queue[0].active, 1, 0, 7304);
    SOURCE(queue[0].retry_seconds, 2, 0, 7306);
    SOURCE(queue[0].state, UI_INSTALL_VERIFYING, UI_INSTALL_INSTALLED, 7308);
    SOURCE(dlc_state_fake, UI_DLC_LOADING, UI_DLC_READY, 7310);
    SOURCE(gate_offline, 1, 0, 7312);
    SOURCE(gate_local.scanning, 1, 0, 7314);
    SOURCE(meta_fake.state, UI_META_SEARCHING, UI_META_READY, 7316);
    SOURCE(meta_fake.busy, 1, 0, 7318);
    SOURCE(detail_size, 0, 4096, 7320);
    SOURCE(detail_desc, UI_DESC_LOADING, UI_DESC_READY, 7322);
    SOURCE(detail_full, UI_DESC_LOADING, UI_DESC_READY, 7324);
    SOURCE(data_fake.state, UI_DATA_CLEANING, UI_DATA_DONE, 7326);
    SOURCE(bulk_fake.state, UI_BULK_RUNNING, UI_BULK_DONE, 7328);
    net.auth_present = 1; net.auth_state = 1;
    ui_bridge_sync(b, &net, &r, ++clock_ms);
    CHECK(ui_bridge_sync_due(b, &net, &r, clock_ms + 1, UI_SYNC_IDLE), 7330);
    net.auth_state = 3;   /* returning account schedules the favourites load */
    (void)settle(b, 0, 12, 10002);
    ui_bridge_sync(b, &net, &r, clock_ms);
    CHECK(!ui_bridge_sync_due(b, &net, &r, clock_ms + 1, UI_SYNC_IDLE), 7331);
    SOURCE(net.refresh_state, REFRESH_LOADING, 0, 7332);
    SOURCE(epic_fake.state, UI_EPIC_WAITING, UI_EPIC_SIGNED_IN, 7334);
    SOURCE(gate_gog.state, UI_EPIC_CONNECTING, UI_EPIC_SIGNED_IN, 7336);
    UiIntent picker = {UI_INTENT_COVER_OPEN, 10002, 0};
    CHECK(!ui_bridge_intent(b, &picker, clock_ms), 7338);
    SOURCE(pick_listing, 1, 0, 7340);
    SOURCE(pick_preview, 1, 0, 7342);
    UiIntent apply = {UI_INTENT_COVER_SET, 10002, UI_COVER_RESTORE};
    CHECK(!ui_bridge_intent(b, &apply, clock_ms), 7344);
    apply_fake_appid = 10002;
    SOURCE(apply_fake_state, NET_APPLY_RUNNING, NET_APPLY_DONE, 7345);
    UiIntent clear = {UI_INTENT_CACHE_CLEAR, 0, 0};
    CHECK(!ui_bridge_intent(b, &clear, clock_ms), 7347);
    SOURCE(clear_fake, UI_CLEAR_RUNNING, UI_CLEAR_DONE, 7348);
    SOURCE(gate_updates.checking, 1, 0, 7350);
    SOURCE(gate_cdn.testing, 1, 0, 7352);
#undef SOURCE
    gate_updates.waiting = gate_cdn.waiting = 1;
    ui_bridge_sync(b, &net, &r, ++clock_ms);
    CHECK(ui_bridge_sync_due(b, &net, &r, clock_ms + 1, UI_SYNC_IDLE), 7354);
    r.update_focus = r.cdn_provider = 0;
    ui_bridge_sync(b, &net, &r, ++clock_ms);
    CHECK(!ui_bridge_sync_due(b, &net, &r, clock_ms + 1, UI_SYNC_IDLE), 7355);
    r.update_focus = r.cdn_provider = 1;
    CHECK(ui_bridge_sync_due(b, &net, &r, clock_ms + 1, UI_SYNC_IDLE), 7356);
    ui_bridge_destroy(b);
    printf("{\"sync_services\":true}\n");
    return 0;
}

static atomic_int gate_storage_release;
static int gate_storage_refresh(void *c, StorageTargetList *out)
{
    (void)c;
    while (!atomic_load(&gate_storage_release)) usleep(1000);
    *out = fake_targets;
    return 0;
}
static int sync_worker(void)
{
    targets(); signed_in();
    UiBridgeOps o = {.catalog_window = fake_window, .cover_request = fake_cover_request, .cover_view = fake_cover_view,
        .storage_refresh = gate_storage_refresh};
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 7360);
    UiViewRequest r = {.storage_wanted = 1};
    uint64_t storage_at = clock_ms;
    ui_bridge_sync(b, &net, &r, clock_ms);
    int busy = ui_bridge_sync_due(b, &net, &r, ++clock_ms, UI_SYNC_IDLE);
    atomic_store(&gate_storage_release, 1);
    CHECK(busy, 7361);
    const UiModel *m = ui_bridge_model(b);
    for (unsigned i = 0; i < 250 && !m->storage_ready; ++i) {
        usleep(1000);
        if (ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_IDLE)) ui_bridge_sync(b, &net, &r, clock_ms);
    }
    CHECK(m->storage_ready && m->target_count, 7362);
    clock_ms = storage_at + UI_STORAGE_REFRESH_MS - 1;
    ui_bridge_sync(b, &net, &r, clock_ms);
    CHECK(!ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_IDLE), 7363);
    CHECK(ui_bridge_sync_due(b, &net, &r, clock_ms + 1, UI_SYNC_IDLE), 7364);
    ui_bridge_destroy(b);
    printf("{\"sync_worker\":true}\n");
    return 0;
}

/* Race fix: a worker batch that leaves through a job section's `continue` (here the start-up upkeep alone) must still end the
 * batch for the gate (worker_gen++, worker_running 0). Before the fix worker_running stayed 1 and the idle poll stayed busy. */
static int sync_worker_continue(void)
{
    targets(); signed_in();
    UiBridgeOps o = {.catalog_window = fake_window, .cover_request = fake_cover_request, .cover_view = fake_cover_view,
        .launch_cleanup = fake_cleanup};
    atomic_store(&cleanup_calls, 0); atomic_store(&cleanup_not_ready, 0);
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 7385);
    UiViewRequest r = {0};
    ui_bridge_sync(b, &net, &r, clock_ms);   /* queues JOB_CLEANUP only */
    for (unsigned i = 0; i < 2000 && atomic_load(&cleanup_calls) == 0; ++i) usleep(1000);
    CHECK(atomic_load(&cleanup_calls) == 1, 7386);
    int idle = 0;
    for (unsigned i = 0; i < 2000 && !idle; ++i) {
        usleep(1000);
        if (ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_IDLE)) ui_bridge_sync(b, &net, &r, clock_ms); else idle = 1;
    }
    CHECK(idle && !ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_IDLE), 7387);
    ui_bridge_destroy(b);
    printf("{\"sync_worker_continue\":true}\n");
    return 0;
}

static int sync_cloud(void)
{
    targets(); signed_in(); installed_count = 0; cloud_ready = launch_ready = 1;
    UiBridgeOps o = ops();
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 7370);
    const UiModel *m = settle(b, 0, 12, 10003);
    UiViewRequest r = {0, 12, 10003, 0, 0, 0};
    UiIntent manual = {UI_INTENT_CLOUD, 10003, 0};
    /* Two manual checks that both report up-to-date. A second check while the first
     * result is still visible must display STARTED and refresh the DONE time. */
    for (unsigned attempt = 0; attempt < 2; ++attempt) {
        uint64_t previous = m->notice_at;
        clock_ms += 1500;
        CHECK(!ui_bridge_intent(b, &manual, clock_ms) && m->notice == UI_NOTICE_CLOUD_STARTED, 7420);
        ui_bridge_sync(b, &net, &r, ++clock_ms);
        ui_bridge_frame_presented(b);
        clock_ms += 260;
        cloud_state.state = UI_CLOUD_DONE; ++cloud_state.revision;
        ui_bridge_sync(b, &net, &r, clock_ms);
        CHECK(m->notice == UI_NOTICE_CLOUD_DONE && m->notice_at == clock_ms && m->notice_at > previous, 7421);
        ui_bridge_frame_presented(b);
    }
    CHECK(!ui_bridge_intent(b, &manual, clock_ms), 7371);
    ui_bridge_sync(b, &net, &r, ++clock_ms);
    int starts = cloud_sync_calls;
    cloud_fail_on_read = 1;    /* completion just after the retry reads RUNNING */
    CHECK(ui_bridge_intent(b, &manual, clock_ms) == 1 && cloud_sync_calls == starts, 7372);
    ui_bridge_sync(b, &net, &r, ++clock_ms);
    CHECK(m->notice == UI_NOTICE_CLOUD_FAILED, 7373);
    uint64_t first = m->notice_at;
    /* A retry from the input sync can start immediately. Its STARTED/BUSY message cannot replace the failure.
     * The retry fails before any poll sees its RUNNING state. */
    CHECK(!ui_bridge_intent(b, &manual, clock_ms) && cloud_sync_calls == starts + 1 && m->notice == UI_NOTICE_CLOUD_FAILED, 7374);
    cloud_state.state = UI_CLOUD_FAILED; ++cloud_state.revision;
    CHECK(ui_bridge_sync_due(b, &net, &r, ++clock_ms, UI_SYNC_DRAW), 7375);
    ui_bridge_sync(b, &net, &r, clock_ms);
    CHECK(m->notice == UI_NOTICE_CLOUD_FAILED && m->notice_at == first, 7376);
    ui_bridge_frame_presented(b);
    CHECK(ui_bridge_sync_due(b, &net, &r, ++clock_ms, UI_SYNC_IDLE), 7377);
    ui_bridge_sync(b, &net, &r, clock_ms);
    CHECK(m->notice == UI_NOTICE_CLOUD_FAILED && m->notice_at == clock_ms && m->notice_at > first, 7378);
    manual.appid = 10004;
    CHECK(!ui_bridge_intent(b, &manual, clock_ms) && cloud_appid == manual.appid && m->notice_at == clock_ms, 7379);
    ui_bridge_frame_presented(b);
    /* Pre-launch Cloud waits when the manual sync completes after its guard read. */
    UiIntent play = {UI_INTENT_PLAY, 10003, 0};
    CHECK(!ui_bridge_intent(b, &play, clock_ms), 7380);
    m = launch_wait(b, UI_LAUNCH_CLOUD);
    CHECK(m->launch.state == UI_LAUNCH_CLOUD, 7381);
    starts = cloud_sync_calls;
    cloud_fail_on_read = 2;    /* main poll, then the pre-launch start's guard */
    ui_bridge_sync(b, &net, &r, ++clock_ms);
    CHECK(cloud_sync_calls == starts && m->cloud.state == UI_CLOUD_RUNNING, 7382);
    ui_bridge_sync(b, &net, &r, ++clock_ms);
    CHECK(cloud_sync_calls == starts + 1 && cloud_phase == UI_CLOUD_PHASE_BEFORE && cloud_appid == play.appid &&
          m->notice == UI_NOTICE_CLOUD_FAILED && m->notice_at == clock_ms && !m->cloud.done, 7383);
    ui_bridge_frame_presented(b);
    /* A second launch times out waiting for a manual retry. If that retry completes between the
     * launch's last poll and Skip, the skip must not clear its unread result. */
    UiIntent cancel = {UI_INTENT_LAUNCH_CANCEL, play.appid, 0};
    CHECK(!ui_bridge_intent(b, &cancel, clock_ms), 7410);
    CHECK(!ui_bridge_intent(b, &manual, clock_ms), 7411);
    CHECK(!ui_bridge_intent(b, &play, clock_ms), 7412);
    m = launch_wait(b, UI_LAUNCH_CLOUD);
    CHECK(m->launch.state == UI_LAUNCH_CLOUD, 7413);
    clock_ms += UI_CLOUD_START_WAIT_MS;
    cloud_fail_on_read = 2;
    ui_bridge_sync(b, &net, &r, clock_ms);
    CHECK(m->launch.state == UI_LAUNCH_FAILED && m->launch.cloud_failed && cloud_state.state == UI_CLOUD_FAILED, 7414);
    UiIntent skip = {UI_INTENT_LAUNCH_SKIP_CLOUD, play.appid, 0};
    int dismissed = cloud_dismiss_calls;
    CHECK(!ui_bridge_intent(b, &skip, clock_ms) && cloud_dismiss_calls == dismissed, 7415);
    ui_bridge_sync(b, &net, &r, ++clock_ms);
    CHECK(m->notice == UI_NOTICE_CLOUD_FAILED && m->notice_at == clock_ms &&
          m->launch.steps[UI_LAUNCH_STEP_CLOUD] == UI_STEP_SKIPPED, 7416);
    ui_bridge_destroy(b);
    printf("{\"sync_cloud\":true}\n");
    return 0;
}

/* Review fix: a renderer that never reports a shown frame (draw list overflowing on every frame) must not wedge the
 * Cloud gate. After UI_NOTICE_MS the toast expires, the queued notice shows, the next manual result is read and
 * Cloud starts again. */
static int sync_cloud_unpresented(void)
{
    targets(); signed_in(); installed_count = 0; memset(&cloud_state, 0, sizeof(cloud_state));
    cloud_ready = launch_ready = 1; cloud_sync_rc = 0; cloud_fail_on_read = 0;
    UiBridgeOps o = ops();
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 7390);
    const UiModel *m = settle(b, 0, 12, 10003);
    UiViewRequest r = {0, 12, 10003, 0, 0, 0};
    UiIntent manual = {UI_INTENT_CLOUD, 10003, 0};
    CHECK(!ui_bridge_intent(b, &manual, clock_ms), 7391);
    ui_bridge_sync(b, &net, &r, ++clock_ms);
    cloud_state.state = UI_CLOUD_FAILED; ++cloud_state.revision;
    ui_bridge_sync(b, &net, &r, ++clock_ms);
    CHECK(m->notice == UI_NOTICE_CLOUD_FAILED, 7392);
    uint64_t first = m->notice_at;
    /* A second manual job starts and finishes; its result waits in the service slot behind the gate. */
    int starts = cloud_sync_calls;
    CHECK(!ui_bridge_intent(b, &manual, clock_ms) && cloud_sync_calls == starts + 1, 7393);
    cloud_state.state = UI_CLOUD_DONE; ++cloud_state.revision;
    ui_bridge_sync(b, &net, &r, ++clock_ms);
    CHECK(m->notice == UI_NOTICE_CLOUD_FAILED && m->notice_at == first, 7394);
    /* While the gate holds, another Cloud start is refused (busy) and the slot is kept. */
    starts = cloud_sync_calls;
    CHECK(ui_bridge_intent(b, &manual, clock_ms) == 1 && cloud_sync_calls == starts, 7395);
    /* No ui_bridge_frame_presented at all. Just before UI_NOTICE_MS the toast stays. */
    clock_ms = first + UI_NOTICE_MS - 1;
    ui_bridge_sync(b, &net, &r, clock_ms);
    CHECK(m->notice == UI_NOTICE_CLOUD_FAILED && m->notice_at == first, 7396);
    /* At UI_NOTICE_MS the idle gate wakes the poll and the bridge opens the Cloud gate itself. */
    clock_ms = first + UI_NOTICE_MS;
    CHECK(ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_IDLE), 7397);
    ui_bridge_sync(b, &net, &r, clock_ms);
    CHECK(m->notice_at == clock_ms || m->notice == UI_NOTICE_CLOUD_DONE, 7398);
    /* The waiting manual result reaches the model within the next polls (busy cadence), with no presented frame. */
    for (unsigned i = 0; i < 4 && m->notice != UI_NOTICE_CLOUD_DONE; ++i) ui_bridge_sync(b, &net, &r, ++clock_ms);
    CHECK(m->notice == UI_NOTICE_CLOUD_DONE, 7399);
    uint64_t second = m->notice_at;
    /* That toast also expires on the bridge clock, and Cloud can start again (no permanent busy). */
    clock_ms = second + UI_NOTICE_MS;
    CHECK(ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_IDLE), 7400);
    ui_bridge_sync(b, &net, &r, clock_ms);
    CHECK(m->notice != UI_NOTICE_CLOUD_DONE, 7401);
    cloud_state.state = UI_CLOUD_IDLE; ++cloud_state.revision;
    ui_bridge_sync(b, &net, &r, ++clock_ms);
    starts = cloud_sync_calls;
    CHECK(!ui_bridge_intent(b, &manual, clock_ms) && cloud_sync_calls == starts + 1, 7402);
    ui_bridge_destroy(b);
    printf("{\"sync_cloud_unpresented\":true}\n");
    return 0;
}

/* N7 / PEERS O7 (docs/GPU_RENDERER.md "Pętla UI przy bezczynności"): cost of one idle ui_bridge_sync (nothing changed) on a
 * 20 000-entry catalog with a full window; the revision must stay put. Numbers for NOTES (-O2 build without sanitizers). */
static uint64_t mono_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
static int idle_cost(void)
{
    catalog_count = 20000;
    UiBridgeOps o = ops();
    UiBridge *b = ui_bridge_create(&o);
    CHECK(b, 7000);
    signed_in();
    const UiModel *m = settle(b, 600, UI_WINDOW_MAX, 0);
    uint32_t revision = m->revision, calls = window_calls;
    enum { RUNS = 4000 };
    uint64_t t0 = mono_ns();
    for (int i = 0; i < RUNS; ++i) m = frame_sync(b, 600, UI_WINDOW_MAX, 0, 0);
    uint64_t sync_ns = (mono_ns() - t0) / RUNS;
    CHECK(m->revision == revision && window_calls == calls, 7001);   /* idle: no new revision, no catalog fetch */
    /* One idle second of the frame loop (250 iterations of 4 ms): before O7 every iteration synced, now ui_bridge_sync_due decides. */
    UiViewRequest r = {600, UI_WINDOW_MAX, 0, 0, 0, 0};
    gate_syncs = 0; t0 = mono_ns();
    for (int i = 0; i < RUNS; ++i) m = gate_step(b, &r);
    uint64_t gated_ns = (mono_ns() - t0) / RUNS;
    unsigned gated_syncs = gate_syncs;
    CHECK(m->revision == revision, 7003);
    /* Ambient animation (spinner / indeterminate bar): a frame every 32 ms = every 8th iteration syncs first. */
    gate_syncs = 0;
    for (int i = 0; i < RUNS; ++i) { m = gate_step(b, &r); if (i % 8 == 7 && ui_bridge_sync_due(b, &net, &r, clock_ms, UI_SYNC_DRAW)) { ui_bridge_sync(b, &net, &r, clock_ms); ++gate_syncs; } }
    unsigned ambient_syncs = gate_syncs;
    static UiModel copy; volatile int diff = 0;
    t0 = mono_ns();
    for (int i = 0; i < RUNS; ++i) { copy = *m; diff += memcmp(&copy, m, sizeof(copy)) != 0; }
    uint64_t copy_ns = (mono_ns() - t0) / RUNS;
    CHECK(!diff, 7002);
    ui_bridge_destroy(b);
    printf("{\"idle_cost\":true,\"model_bytes\":%zu,\"sync_ns\":%llu,\"copy_compare_ns\":%llu,\"gated_iteration_ns\":%llu,"
           "\"syncs_per_idle_s_before\":250,\"syncs_per_idle_s_after\":%u,\"syncs_per_ambient_s_after\":%u}\n", sizeof(UiModel), (unsigned long long)sync_ns,
           (unsigned long long)copy_ns, (unsigned long long)gated_ns, gated_syncs * 250u / RUNS, ambient_syncs * 250u / RUNS);
    return 0;
}
int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    int rc = 2;
    if (!strcmp(argv[1], "codec")) rc = codec();
    else if (!strcmp(argv[1], "favorites")) rc = favorites();
    else if (!strcmp(argv[1], "window")) rc = window();
    else if (!strcmp(argv[1], "select_view")) rc = select_view();
    else if (!strcmp(argv[1], "family")) rc = family_library();
    else if (!strcmp(argv[1], "attention")) rc = attention_tab();
    else if (!strcmp(argv[1], "installed")) rc = installed_tabs();
    else if (!strcmp(argv[1], "intents")) rc = intents();
    else if (!strcmp(argv[1], "covers")) rc = covers();
    else if (!strcmp(argv[1], "robust")) rc = robustness();
    else if (!strcmp(argv[1], "providers")) rc = providers();
    else if (!strcmp(argv[1], "prefs")) rc = prefs();
    else if (!strcmp(argv[1], "app_language")) rc = app_language();
    else if (!strcmp(argv[1], "profile")) rc = profile_editor();
    else if (!strcmp(argv[1], "profile_race")) rc = profile_race();
    else if (!strcmp(argv[1], "profile_dualsense")) rc = profile_dualsense();
    else if (!strcmp(argv[1], "profile_game")) rc = profile_game();
    else if (!strcmp(argv[1], "large")) rc = large();
    else if (!strcmp(argv[1], "cloud")) rc = cloud();
    else if (!strcmp(argv[1], "launch")) rc = launch();
    else if (!strcmp(argv[1], "result")) rc = result();
    else if (!strcmp(argv[1], "cloud_off_pending")) rc = cloud_off_pending();
    else if (!strcmp(argv[1], "cloud_default")) rc = cloud_default();
    else if (!strcmp(argv[1], "cloud_policy")) rc = cloud_policy();
    else if (!strcmp(argv[1], "pipeline")) rc = pipeline();
    else if (!strcmp(argv[1], "wave4")) rc = wave4();
    else if (!strcmp(argv[1], "review_launch")) rc = review_launch();
    else if (!strcmp(argv[1], "review_result")) rc = review_result();
    else if (!strcmp(argv[1], "profile_launch")) rc = profile_launch();
    else if (!strcmp(argv[1], "review_reset")) rc = review_reset();
    else if (!strcmp(argv[1], "review_find")) rc = review_find();
    else if (!strcmp(argv[1], "review_jump")) rc = review_jump();
    else if (!strcmp(argv[1], "disk_covers")) rc = disk_covers();
    else if (!strcmp(argv[1], "playtime_refresh")) rc = playtime_refresh();
    else if (!strcmp(argv[1], "steam_sync")) rc = steam_sync();
    else if (!strcmp(argv[1], "windows_reset")) rc = windows_reset();
    else if (!strcmp(argv[1], "memory_fix")) rc = memory_fix();
    else if (!strcmp(argv[1], "relaunch")) rc = relaunch();
    else if (!strcmp(argv[1], "presets_l3")) rc = presets_l3();
    else if (!strcmp(argv[1], "dlc_l2")) rc = dlc_l2();
    else if (!strcmp(argv[1], "lan_web")) rc = lan_web();
    else if (!strcmp(argv[1], "local_stage2")) rc = local_stage2();
    else if (!strcmp(argv[1], "data_clean")) rc = data_clean();
    else if (!strcmp(argv[1], "system")) rc = system_jobs();
    else if (!strcmp(argv[1], "idle_cost")) rc = idle_cost();
    else if (!strcmp(argv[1], "sync_gate")) rc = sync_gate();
    else if (!strcmp(argv[1], "sync_review")) rc = sync_review();
    else if (!strcmp(argv[1], "sync_services")) rc = sync_services();
    else if (!strcmp(argv[1], "sync_worker")) rc = sync_worker();
    else if (!strcmp(argv[1], "sync_worker_continue")) rc = sync_worker_continue();
    else if (!strcmp(argv[1], "sync_cloud")) rc = sync_cloud();
    else if (!strcmp(argv[1], "sync_cloud_unpresented")) rc = sync_cloud_unpresented();
    MemoryStats ms;
    memory_stats(&ms);
    fprintf(stderr, "{\"managed_end\":%llu,\"managed_peak\":%llu}\n", (unsigned long long)ms.current, (unsigned long long)ms.peak);
    if (!rc && ms.current) return 99;
    return rc;
}
