/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(ui): UI 2.0 main screens: Start, library grid, details, lists | Główne ekrany UI 2.0: Start, siatka biblioteki, szczegóły, listy */
#include "ui_screens_internal.h"
#include "app_version.h"
#include "cover_image.h"
#include "game_details.h"
#include "library_sort.h"
#include "playtime_display.h"
#include "session_reason.h"
#include "i18n.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>

/* ---------- fixed texts (active language, lang/pl.lang and lang/en.lang) ---------- */
const char *ui_notice_text(int notice)
{
    static const unsigned texts[UI_NOTICE_COUNT] = {I18N_KEY_COUNT,
        I18N_NOTICE_UNAVAILABLE, I18N_NOTICE_FAVORITE_ADDED, I18N_NOTICE_FAVORITE_REMOVED, I18N_NOTICE_FAVORITES_FULL,
        I18N_NOTICE_SAVE_FAILED, I18N_NOTICE_QUEUED, I18N_NOTICE_NO_TARGET, I18N_NOTICE_NO_SPACE, I18N_NOTICE_FAILED,
        I18N_NOTICE_REFRESHING, I18N_NOTICE_STARTED, I18N_NOTICE_DLC, I18N_NOTICE_BUSY, I18N_NOTICE_PAUSED,
        I18N_NOTICE_RESUMED, I18N_NOTICE_CANCELLED, I18N_NOTICE_PROFILE_SAVED, I18N_NOTICE_PROFILE_FAILED,
        I18N_NOTICE_SETTINGS_SAVED, I18N_NOTICE_SETTINGS_FAILED, I18N_NOTICE_RESTART, I18N_NOTICE_CLOUD_STARTED,
        I18N_NOTICE_CLOUD_DONE, I18N_NOTICE_CLOUD_FAILED, I18N_NOTICE_NOT_INSTALLED, I18N_NOTICE_OFFLINE,
        I18N_NOTICE_TILE_CREATED, I18N_NOTICE_TILE_PENDING, I18N_NOTICE_TILE_FAILED, I18N_NOTICE_TILE_NO_DATA,
        I18N_NOTICE_SAME_TARGET, I18N_NOTICE_PROFILE_RESET, I18N_NOTICE_PROFILE_INVALID, I18N_NOTICE_FPS_HUD,
        I18N_NOTICE_FILES_MISSING, I18N_NOTICE_COVER_SAVED, I18N_NOTICE_COVER_RESTORED, I18N_NOTICE_COVER_FAILED,
        I18N_NOTICE_SGDB_SAVED, I18N_NOTICE_SGDB_REMOVED, I18N_NOTICE_SGDB_FAILED, I18N_NOTICE_EPIC_CLOUD_STARTED,
        I18N_NOTICE_EPIC_CLOUD_DONE, I18N_NOTICE_EPIC_CLOUD_FAILED, I18N_NOTICE_COVERS_STARTED, I18N_NOTICE_COVERS_DONE,
        I18N_NOTICE_COVERS_CANCELLED, I18N_NOTICE_COVERS_EMPTY, I18N_NOTICE_CACHE_CLEARED, I18N_NOTICE_CACHE_FAILED,
        I18N_NOTICE_SIGN_IN_STEAM, I18N_NOTICE_SIGN_IN_EPIC, I18N_NOTICE_TILE_REMOVED, I18N_NOTICE_TILE_GONE,
        I18N_NOTICE_TILE_REMOVE_FAILED, I18N_NOTICE_META_SAVED, I18N_NOTICE_META_FAILED, I18N_NOTICE_LOCAL_QUEUED,
        I18N_NOTICE_SIGN_IN_GOG, I18N_NOTICE_GOG_SOON, I18N_NOTICE_GOG_CLOUD_STARTED, I18N_NOTICE_GOG_CLOUD_DONE,
        I18N_NOTICE_GOG_CLOUD_FAILED, I18N_NOTICE_DATA_CLEANED, I18N_NOTICE_DATA_FAILED, I18N_NOTICE_DATA_EMPTY,
        I18N_NOTICE_WINDOWS_RESET, I18N_NOTICE_WINDOWS_RESET_NONE, I18N_NOTICE_WINDOWS_RESET_FAILED,
        I18N_NOTICE_DLC_QUEUED, I18N_NOTICE_STEAM_PATH,
        I18N_NOTICE_PRESET_SAVED, I18N_NOTICE_PRESET_APPLIED, I18N_NOTICE_PRESET_UPDATED, I18N_NOTICE_PRESET_PARTIAL, I18N_NOTICE_PRESET_RENAMED,
        I18N_NOTICE_PRESET_DELETED, I18N_NOTICE_PRESET_UNLINKED, I18N_NOTICE_PRESET_EXPORTED, I18N_NOTICE_PRESET_IMPORTED,
        I18N_NOTICE_PRESET_IMPORTED_GAME, I18N_NOTICE_PRESET_EXISTS, I18N_NOTICE_PRESET_FULL, I18N_NOTICE_PRESET_FAILED, I18N_NOTICE_PRESET_DAMAGED,
        I18N_APP_UPDATE_NOTICE_AVAILABLE, I18N_RUNTIME_FETCH_NOTICE_INSTALLED, I18N_RUNTIME_FETCH_NOTICE_FAILED, I18N_APP_UPDATE_NOTICE_FAILED,
        I18N_APP_UPDATE_NOTICE_RESTART_REQUIRED, I18N_APP_UPDATE_NOTICE_CHANGED, I18N_RUNTIME_FETCH_NOTICE_READY,
        I18N_NOTICE_CLOUD_PREFS_UNREADABLE, I18N_VALVE_DONE, I18N_ONLINE_UNSUPPORTED, I18N_VALVE_RESTORED, I18N_VALVE_LOAD_FAILED, I18N_VALVE_INCOMPATIBLE, I18N_VALVE_FAILED, I18N_VALVE_CURRENT};
    _Static_assert(sizeof(texts) / sizeof(texts[0]) == UI_NOTICE_COUNT, "one text per notice");
    return notice > 0 && notice < UI_NOTICE_COUNT ? i18n_text(texts[notice]) : "";
}
/* "Ostatnia sesja: ..." of a session reason (session_reason.h codes kept in the model; text in the active language). 1 written. */
static int last_session_text(const UiGameDetail *d, char *out, size_t size)
{
    static const unsigned keys[SESSION_REASON_COUNT] = {I18N_KEY_COUNT, I18N_DETAILS_LAST_SESSION_MISSING_DLL, I18N_DETAILS_LAST_SESSION_MISSING_MFC,
        I18N_DETAILS_LAST_SESSION_WRONG_ARCH, I18N_DETAILS_LAST_SESSION_INSTALLER, I18N_DETAILS_LAST_SESSION_OPENGL, I18N_DETAILS_LAST_SESSION_CRASH_AT,
        I18N_DETAILS_LAST_SESSION_CRASH, I18N_DETAILS_LAST_SESSION_NO_FRAME, I18N_DETAILS_LAST_SESSION_START_FAILED,
        I18N_DETAILS_LAST_SESSION_CLOSE_TIMEOUT, I18N_DETAILS_LAST_SESSION_NO_LOG, I18N_DETAILS_LAST_SESSION_UNKNOWN,
        I18N_DETAILS_LAST_SESSION_GUARD_MEMORY, I18N_DETAILS_LAST_SESSION_GUARD_NO_FRAME, I18N_PROFILE_DENUVO_LAST_SESSION};
    int code = d->last_code; char name[48], extra[24];
    if (code <= SESSION_REASON_NONE || code >= SESSION_REASON_COUNT) return 0;
    snprintf(name, sizeof(name), "%s", d->last_name[0] ? d->last_name : "?");
    switch (code) {
    case SESSION_REASON_MISSING_DLL: case SESSION_REASON_WRONG_ARCH: I18N_FORMAT(out, size, keys[code], I18N_ARG_STR("dll", name)); break;
    case SESSION_REASON_MISSING_MFC:
        session_reason_vc_label(d->last_vc, extra);
        I18N_FORMAT(out, size, keys[code], I18N_ARG_STR("dll", name), I18N_ARG_STR("version", extra[0] ? extra : "?")); break;
    case SESSION_REASON_INSTALLER: I18N_FORMAT(out, size, keys[code], I18N_ARG_STR("program", name)); break;
    case SESSION_REASON_CRASH_AT:
        snprintf(extra, sizeof(extra), "0x%llX", (unsigned long long)d->last_offset);
        I18N_FORMAT(out, size, keys[code], I18N_ARG_STR("module", name), I18N_ARG_STR("offset", extra)); break;
    case SESSION_REASON_GUARD_NO_FRAME:
        if (d->last_seconds) I18N_FORMAT(out, size, keys[code], I18N_ARG_UINT("seconds", d->last_seconds));
        else snprintf(out, size, "%s", i18n_text(I18N_DETAILS_LAST_SESSION_GUARD_NO_FRAME_ANY));
        break;
    default: snprintf(out, size, "%s", i18n_text(keys[code])); break;
    }
    return out[0] != 0;
}
static const char *install_text(int state)
{
    static const unsigned texts[UI_INSTALL_STATE_COUNT] = {I18N_STATE_INSTALL_NONE, I18N_STATE_INSTALL_QUEUED, I18N_STATE_INSTALL_DOWNLOADING,
        I18N_STATE_INSTALL_PAUSED, I18N_STATE_INSTALL_VERIFYING, I18N_STATE_INSTALL_INSTALLED, I18N_STATE_INSTALL_UPDATE,
        I18N_STATE_INSTALL_BROKEN, I18N_STATE_INSTALL_REMOVING, I18N_STATE_INSTALL_UNKNOWN};
    return i18n_text(state >= 0 && state < UI_INSTALL_STATE_COUNT ? texts[state] : I18N_STATE_INSTALL_UNKNOWN);
}
static uint32_t install_color(const UiCanvas *c, int state)
{
    return state == UI_INSTALL_INSTALLED ? c->colors->success : state == UI_INSTALL_BROKEN ? c->colors->danger :
           state == UI_INSTALL_UPDATE || state == UI_INSTALL_PAUSED ? c->colors->warning : c->colors->accent;
}
static const char *type_text(int type)
{
    static const unsigned texts[] = {I18N_STATE_TYPE_GAME, I18N_STATE_TYPE_DLC, I18N_STATE_TYPE_TOOL, I18N_STATE_TYPE_DEMO,
                                     I18N_STATE_TYPE_OTHER, I18N_STATE_TYPE_UNKNOWN};
    return i18n_text(type >= 0 && type <= 5 ? texts[type] : texts[5]);
}
static const char *compat_text(int v)
{
    static const unsigned texts[] = {I18N_STATE_COMPAT_UNKNOWN, I18N_STATE_COMPAT_WORKS, I18N_STATE_COMPAT_ISSUES, I18N_STATE_COMPAT_UNSUPPORTED};
    return i18n_text(v >= 0 && v <= 3 ? texts[v] : texts[0]);
}
static const char *drm_text(int v)
{
    static const unsigned texts[] = {I18N_STATE_DRM_UNKNOWN, I18N_STATE_DRM_NONE, I18N_STATE_DRM_STEAMWORKS, I18N_STATE_DRM_STEAMSTUB,
                                     I18N_STATE_DRM_STEAMSTUB_REMOVED, I18N_STATE_DRM_UNSUPPORTED};
    return i18n_text(v >= 0 && v <= 5 ? texts[v] : texts[0]);
}
static const char *cloud_text(int v)
{
    static const unsigned texts[] = {I18N_STATE_CLOUD_UNKNOWN, I18N_STATE_CLOUD_SYNCED, I18N_STATE_CLOUD_CONFLICT, I18N_STATE_CLOUD_UNAVAILABLE,
                                     I18N_STATE_CLOUD_SYNCING, I18N_STATE_CLOUD_ERROR};
    return i18n_text(v >= 0 && v <= 5 ? texts[v] : texts[0]);
}
static const char *input_text(int v)
{
    static const unsigned texts[] = {I18N_STATE_INPUT_XBOX, I18N_STATE_INPUT_DUALSENSE, I18N_STATE_INPUT_KBM, I18N_STATE_INPUT_MIXED};
    return i18n_text(v >= 0 && v <= 3 ? texts[v] : texts[0]);
}
static const char *storage_text(int status)
{
    static const unsigned texts[] = {I18N_STATE_STORAGE_READY, I18N_STATE_STORAGE_MISSING, I18N_STATE_STORAGE_NO_WRITE,
                                     I18N_STATE_STORAGE_READ_ONLY, I18N_STATE_STORAGE_FAT32, I18N_STATE_STORAGE_READ_ERROR, I18N_STATE_STORAGE_FULL};
    return i18n_text(status >= 0 && status <= 6 ? texts[status] : I18N_STATE_STORAGE_UNKNOWN);
}
static const char *account_text(int account)
{
    static const unsigned texts[] = {I18N_STATE_ACCOUNT_SIGNED_OUT, I18N_STATE_ACCOUNT_CONNECTING, I18N_STATE_ACCOUNT_ONLINE,
                                     I18N_STATE_ACCOUNT_RECONNECTING, I18N_STATE_ACCOUNT_ERROR, I18N_STATE_ACCOUNT_LOGOUT};
    return i18n_text(account >= 0 && account <= 5 ? texts[account] : texts[0]);
}
/* Item 15 (no provider is required): Steam's and Epic's accounts shown together (top bar, "Konta" tile and menu row) - the
 * better state of the two (Online > Ponowne łączenie > Wylogowywanie > Łączenie > Błąd > Niezalogowano). */
static int provider_account(int feature, int state)
{
    return feature != UI_FEATURE_READY ? UI_ACCOUNT_SIGNED_OUT : state == UI_EPIC_SIGNED_IN ? UI_ACCOUNT_READY :
           state == UI_EPIC_RECONNECTING ? UI_ACCOUNT_RECONNECTING : state == UI_EPIC_WAITING || state == UI_EPIC_CONNECTING ? UI_ACCOUNT_CONNECTING :
           state == UI_EPIC_INVALID || state == UI_EPIC_FAILED ? UI_ACCOUNT_ERROR : UI_ACCOUNT_SIGNED_OUT;
}
/* GOG joins the comparison (docs/GOG.md): the best state of Steam, Epic Games and GOG. */
static int accounts_state(const UiModel *m)
{
    int epic = provider_account(m->epic.feature, m->epic.state), gog = provider_account(m->gog.feature, m->gog.state);
    static const int rank[6] = {0, 2, 5, 4, 1, 3};   /* by UI_ACCOUNT_* */
    int steam = m->account >= 0 && m->account <= UI_ACCOUNT_LOGOUT_PENDING ? m->account : UI_ACCOUNT_SIGNED_OUT;
    int best = rank[epic] > rank[steam] ? epic : steam;
    return rank[gog] > rank[best] ? gog : best;
}
/* B2 (2026-10-29): one badge per platform in the top bar (logo + coloured dot + short text), UI_BADGE_*. */
static int badge_raw(const UiModel *m, unsigned provider)
{
    if (provider == PROVIDER_STEAM) {
        static const int map[6] = {UI_BADGE_SIGNED_OUT, UI_BADGE_CONNECTING, UI_BADGE_ONLINE, UI_BADGE_OFFLINE, UI_BADGE_ERROR,
                                   UI_BADGE_LOGOUT};   /* by UI_ACCOUNT_* */
        return m->account >= 0 && m->account <= UI_ACCOUNT_LOGOUT_PENDING ? map[m->account] : UI_BADGE_SIGNED_OUT;
    }
    /* Epic and GOG: the same account states (PROVIDER_AUTH_*) and phases (UI_EPIC_PHASE_* = UI_GOG_PHASE_*). */
    int feature, state, phase;
    if (provider == PROVIDER_EPIC) { feature = m->epic.feature; state = m->epic.state; phase = m->epic.phase; }
    else if (provider == PROVIDER_GOG) { feature = m->gog.feature; state = m->gog.state; phase = m->gog.phase; }
    else return UI_BADGE_HIDDEN;
    if (feature != UI_FEATURE_READY) return UI_BADGE_HIDDEN;
    if (phase == UI_EPIC_PHASE_LOGOUT) return UI_BADGE_LOGOUT;
    return state == UI_EPIC_SIGNED_IN ? UI_BADGE_ONLINE : state == UI_EPIC_RECONNECTING ? UI_BADGE_OFFLINE :
           state == UI_EPIC_WAITING || state == UI_EPIC_CONNECTING || phase == UI_EPIC_PHASE_RESTORE ? UI_BADGE_CONNECTING :
           state == UI_EPIC_INVALID || state == UI_EPIC_FAILED ? UI_BADGE_ERROR : UI_BADGE_SIGNED_OUT;
}
/* A signed-out platform with no games in the library was never used here (an Epic-only or Steam-only console): hidden, unless
 * no platform would be left - then every available one shows "Wylogowano". */
int ui_scr_account_badge(const UiModel *m, unsigned provider)
{
    if (!m || provider > PROVIDER_GOG) return UI_BADGE_HIDDEN;
    int raw[3] = {badge_raw(m, PROVIDER_STEAM), badge_raw(m, PROVIDER_EPIC), badge_raw(m, PROVIDER_GOG)}, shown[3], any = 0;
    for (unsigned p = 0; p < 3; ++p) { shown[p] = raw[p] != UI_BADGE_HIDDEN && (raw[p] != UI_BADGE_SIGNED_OUT || (m->providers >> p & 1u)); any |= shown[p]; }
    return any ? (shown[provider] ? raw[provider] : UI_BADGE_HIDDEN) : raw[provider];
}
const char *ui_scr_badge_text(int badge)
{
    static const unsigned texts[UI_BADGE_COUNT] = {I18N_STATE_BADGE_ONLINE, I18N_STATE_BADGE_OFFLINE, I18N_STATE_BADGE_CONNECTING,
                                                   I18N_STATE_BADGE_LOGOUT, I18N_STATE_BADGE_ERROR, I18N_STATE_BADGE_SIGNED_OUT};
    return badge >= 0 && badge < UI_BADGE_COUNT ? i18n_text(texts[badge]) : "";
}
static uint32_t badge_color(const UiCanvas *c, int badge)
{
    return badge == UI_BADGE_ONLINE ? c->colors->success : badge == UI_BADGE_ERROR ? c->colors->danger :
           badge == UI_BADGE_SIGNED_OUT ? c->colors->muted : c->colors->warning;
}
/* The connected platforms ("Steam, Epic Games"), else the state of the accounts. */
static void accounts_line(const UiModel *m, char *out, size_t capacity)
{
    int steam = m->account == UI_ACCOUNT_READY || m->account == UI_ACCOUNT_RECONNECTING;
    int epic = m->epic.feature == UI_FEATURE_READY && (m->epic.state == UI_EPIC_SIGNED_IN || m->epic.state == UI_EPIC_RECONNECTING);
    int gog = m->gog.feature == UI_FEATURE_READY && (m->gog.state == UI_EPIC_SIGNED_IN || m->gog.state == UI_EPIC_RECONNECTING);
    /* 1.4.3: five Start tiles - with all three accounts "Epic" (the line fits the narrower tile) */
    if (steam || epic || gog) snprintf(out, capacity, "%s%s%s%s%s", steam ? "Steam" : "", steam && (epic || gog) ? ", " : "", epic ? (steam && gog ? "Epic" : "Epic Games") : "",
                                       epic && gog ? ", " : "", gog ? "GOG" : "");
    else snprintf(out, capacity, "%s", account_text(accounts_state(m)));
}

/* ---------- geometry ---------- */
static uint32_t grid_total_rows(uint32_t total) { return (total + UI_GRID_COLUMNS - 1u) / UI_GRID_COLUMNS; }
#define RUNTIME_BAR_SPACE 64   /* 48 px bar and 8 px above and below */
static float grid_max_scroll(uint32_t total, int bar)
{
    uint32_t rows = grid_total_rows(total);
    /* The last row (cover + name) must end above the clip bottom, also focused: the zoom (UI_FOCUS_SCALE about the
     * card's centre) moves its name ~13 px lower, so the name's descenders need 66 px under the cover, not 50
     * (backlog 2026-10-29: the focused name of the last row was cut by the hint bar, CPU and GPU alike). */
    float fit = (float)(UI_GRID_CLIP_BOTTOM - bar - UI_GRID_TOP - UI_COVER_GRID_H - 66) / (float)UI_GRID_STEP_Y;
    float max = (float)rows - 1.0f - fit;
    return max > 0.0f ? max : 0.0f;
}
static float grid_target(uint32_t focus, uint32_t total, int bar)
{
    if (!total) return 0.0f;
    if (focus >= total) focus = total - 1;
    float row = (float)(focus / UI_GRID_COLUMNS), max = grid_max_scroll(total, bar);
    return row < max ? row : max;
}
float ui_grid_target(uint32_t focus, uint32_t total) { return grid_target(focus, total, 0); }
void ui_grid_rows(float scroll, uint32_t total, uint32_t *first, uint32_t *last)
{
    uint32_t rows = grid_total_rows(total);
    if (!(scroll >= 0.0f)) scroll = 0.0f;
    if (scroll > (float)NAV_GRID_LIMIT) scroll = (float)NAV_GRID_LIMIT;
    uint32_t f = (uint32_t)scroll; /* floor for non-negative values */
    float bottom = scroll + (float)(UI_GRID_CLIP_BOTTOM - UI_GRID_TOP) / (float)UI_GRID_STEP_Y;
    uint32_t l = (uint32_t)bottom;
    if (!rows) { *first = 0; *last = 0; return; }
    if (f >= rows) f = rows - 1;
    if (l >= rows) l = rows - 1;
    *first = f; *last = l < f ? f : l;
}
static int grid_shown(const Navigation *n, unsigned *focus)
{
    if (n->view == NAV_LICENSES) { *focus = n->exit_choice; return 1; }
    if (nav_view_is_overlay(n->view) && nav_parent_view(n) == NAV_LICENSES) {
        *focus = n->depth ? n->history[n->depth - 1].focus : 0;
        return 1;
    }
    return 0;
}
static int start_shown(const Navigation *n)
{
    return n->view == NAV_MENU || (nav_view_is_overlay(n->view) && nav_parent_view(n) == NAV_MENU);
}

void ui_view_init(UiViewState *v) { memset(v, 0, sizeof(*v)); }
void ui_view_letter(UiViewState *v, uint64_t now) { if (v) v->letter_at = now ? now : 1; }

int ui_view_login_clock(const Navigation *n, const UiModel *m)
{
    unsigned view = nav_view_is_overlay(n->view) ? nav_parent_view(n) : n->view;
    return view == NAV_LOGIN || (view == NAV_EPIC && m->epic.state == UI_EPIC_WAITING) ||
           (view == NAV_GOG && (m->gog.state == UI_EPIC_WAITING || m->gog.state == UI_EPIC_CONNECTING));
}

void ui_view_request(UiViewState *v, const Navigation *n, const AppShell *shell, const UiModel *m, uint64_t now,
                     UiViewRequest *out)
{
    if (out) memset(out, 0, sizeof(*out));
    if (!v || !n || !m) return;
    unsigned focus = 0;
    int view_changed = !v->initialized || v->view != n->view;
    if (grid_shown(n, &focus)) {
        float current = ui_anim_step(&v->grid, now, NULL), target = grid_target(focus, m->total, app_shell_runtime_reminder(shell, m) ? RUNTIME_BAR_SPACE : 0);
        float distance = target > current ? target - current : current - target;
        ui_anim_set(&v->grid, target, now, UI_ANIM_SCROLL_MS, !v->initialized || distance > (float)UI_GRID_SNAP_ROWS);
        uint32_t first, last;
        ui_grid_rows(ui_anim_step(&v->grid, now, NULL), m->total, &first, &last);
        /* Visible rows, the rows the animation is still crossing and one page
         * before and after them (cover prefetch, docs/GAME_COVERS.md). */
        uint32_t from = first, to = last + 1u;
        uint32_t tf, tl;
        ui_grid_rows(target, m->total, &tf, &tl);
        if (tf < from) from = tf;
        if (tl + 1u > to) to = tl + 1u;
        uint32_t page = last - first + 1u, pf = from > page ? from - page : 0u, pt = to + page;
        if ((pt - pf + 1u) * UI_GRID_COLUMNS <= UI_WINDOW_MAX) { from = pf; to = pt; }
        uint32_t start = from * UI_GRID_COLUMNS, count = (to - from + 1u) * UI_GRID_COLUMNS;
        if (count > UI_WINDOW_MAX) count = UI_WINDOW_MAX;
        if (out) { out->window_first = start; out->window_count = count; }
    }
    if (start_shown(n)) {
        unsigned card = n->carousel_focus, count = m->carousel_count;
        float start = v->carousel.to;
        if ((float)card < start) start = (float)card;
        if ((float)card > start + (float)(UI_CAROUSEL_VISIBLE - 1)) start = (float)card - (float)(UI_CAROUSEL_VISIBLE - 1);
        float max = count > UI_CAROUSEL_VISIBLE ? (float)(count - UI_CAROUSEL_VISIBLE) : 0.0f;
        if (start > max) start = max;
        if (start < 0.0f) start = 0.0f;
        ui_anim_set(&v->carousel, start, now, UI_ANIM_SCROLL_MS, !v->initialized);
    }
    if (n->view == NAV_DOWNLOADS || n->view == NAV_PROFILE || n->view == NAV_RUNTIME || n->view == NAV_PICK || n->view == NAV_COVER ||
        n->view == NAV_GAME_PROFILE || n->view == NAV_META || n->view == NAV_CONFIG_FILES || n->view == NAV_CONFIG_LINES) {
        /* first visible row: 5 download cards / 8 profile, "Profil gry", runtime or picker rows / 6 cover cards on screen */
        float visible = n->view == NAV_DOWNLOADS ? 4.0f : n->view == NAV_COVER ? (float)(UI_COVER_PICK_VISIBLE - 1) : 7.0f;
        /* back from a dialog over this list: keep the scroll position */
        int fresh = view_changed && !(v->initialized && nav_view_is_overlay(v->view));
        float start = fresh ? 0.0f : v->list.to, row = (float)n->exit_choice;
        if (n->view == NAV_DOWNLOADS && m->updates_feature == UI_FEATURE_READY) {
            visible = 3.0f;
            if (row > 0) row -= 1.0f;
        }
        if (row < start) start = row;
        if (row > start + visible) start = row - visible;
        ui_anim_set(&v->list, start, now, UI_ANIM_SCROLL_MS, view_changed);
    }
    unsigned current = nav_current_focus(n);
    if (view_changed || current != v->focus) {
        ui_anim_set(&v->zoom, 0.0f, now, 0, 1);
        ui_anim_set(&v->zoom, 1.0f, now, UI_ANIM_FOCUS_MS, 0);
    }
    v->view = n->view; v->focus = current; v->initialized = 1;
    if (out) {
        unsigned base=nav_view_is_overlay(n->view)?nav_parent_view(n):n->view;
        if(base==NAV_UPDATES)out->update_focus=ui_scr_focus(&(UiFrameInput){.nav=n},NAV_UPDATES)+1;
        if(base==NAV_CDN&&shell)out->cdn_provider=shell->cdn_provider+1;
        out->detail_appid = app_shell_game(shell, n);
        out->storage_wanted = n->view == NAV_INSTALL || (n->view == NAV_CONTEXT && shell->menu_kind == APP_MENU_PRESET_EXPORT);   /* L3 export drives */
    }
}

static unsigned add_cover(uint32_t *list, unsigned count, unsigned capacity, uint32_t appid)
{
    if (!appid || count >= capacity) return count;
    for (unsigned i = 0; i < count; ++i) if (list[i] == appid) return count;
    list[count] = appid;
    return count + 1;
}
static const UiGame *window_game(const UiModel *m, uint32_t index)
{
    if (index < m->window_first || index - m->window_first >= m->window_count || index - m->window_first >= UI_WINDOW_MAX)
        return NULL;
    const UiGame *g = &m->window[index - m->window_first];
    return g->appid ? g : NULL;
}
unsigned ui_view_covers(const UiViewState *v, const Navigation *n, const AppShell *shell, const UiModel *m,
                        uint32_t *list, unsigned capacity)
{
    if (!v || !n || !m || !list) return 0;
    unsigned count = 0, focus = 0;
    uint32_t game = app_shell_game(shell, n);
    /* The launch / session result screen (also under its Steam Cloud dialog) shows the game's cover:
     * after the return from a game the app starts fresh and nothing else asks for it. */
    unsigned base = nav_view_is_overlay(n->view) ? nav_parent_view(n) : n->view;
    if (base == NAV_LAUNCH) count = add_cover(list, count, capacity, m->launch.appid);
    else if (base == NAV_GAME && shell && n->ui2) count = add_cover(list, count, capacity, shell->game_appid);   /* details under a dialog */
    if (game && n->view != NAV_CONTEXT) count = add_cover(list, count, capacity, game);
    if (grid_shown(n, &focus)) {
        const UiGame *g = window_game(m, focus);
        if (g) count = add_cover(list, count, capacity, g->appid);
        uint32_t first, last;
        ui_grid_rows(v->grid.value, m->total, &first, &last);
        for (uint32_t i = first * UI_GRID_COLUMNS; i < (last + 2u) * UI_GRID_COLUMNS && i < m->total; ++i)
            if ((g = window_game(m, i))) count = add_cover(list, count, capacity, g->appid);
        /* Prefetch: the next page, then the previous one (whatever the window holds). */
        uint32_t page = last - first + 1u, below = last + 2u + page, above = first > page ? first - page : 0u;
        for (uint32_t i = (last + 2u) * UI_GRID_COLUMNS; i < below * UI_GRID_COLUMNS && i < m->total; ++i)
            if ((g = window_game(m, i))) count = add_cover(list, count, capacity, g->appid);
        for (uint32_t i = first * UI_GRID_COLUMNS; i-- > above * UI_GRID_COLUMNS;)
            if ((g = window_game(m, i))) count = add_cover(list, count, capacity, g->appid);
    }
    if (start_shown(n)) {
        unsigned card = n->carousel_focus;
        if (card < m->carousel_count && card < UI_CAROUSEL_MAX) count = add_cover(list, count, capacity, m->carousel[card].appid);
        unsigned first = (unsigned)v->carousel.value;
        for (unsigned i = first; i < first + UI_CAROUSEL_VISIBLE + 1u && i < m->carousel_count && i < UI_CAROUSEL_MAX; ++i)
            count = add_cover(list, count, capacity, m->carousel[i].appid);
        /* Prefetch: every other card of the carousel. */
        for (unsigned i = 0; i < m->carousel_count && i < UI_CAROUSEL_MAX; ++i) count = add_cover(list, count, capacity, m->carousel[i].appid);
    }
    if (game) count = add_cover(list, count, capacity, game);
    return count;
}

/* docs/LIGHT_BAR.md: the one game in focus - its screen (details, profile, a dialog over it), the focused grid tile or the focused
 * card of the start carousel; 0 when no game is in focus (Ustawienia, Konta, an empty grid). */
uint32_t ui_view_focus_game(const Navigation *n, const AppShell *shell, const UiModel *m)
{
    if (!n || !m || !n->ui2) return 0;
    uint32_t game = app_shell_game(shell, n);
    unsigned focus = 0;
    if (game) return game;
    if (grid_shown(n, &focus)) { const UiGame *g = window_game(m, focus); return g ? g->appid : 0; }
    if (start_shown(n)) { unsigned card = n->carousel_focus; return card < m->carousel_count && card < UI_CAROUSEL_MAX ? m->carousel[card].appid : 0; }
    return 0;
}

static unsigned add_large(UiLargeWant *list, unsigned count, unsigned capacity, uint32_t appid, int kind)
{
    if (!appid || count >= capacity) return count;
    for (unsigned i = 0; i < count; ++i) if (list[i].appid == appid && list[i].kind == kind) return count;
    list[count] = (UiLargeWant){appid, (uint8_t)kind, {0, 0, 0}};
    return count + 1;
}
unsigned ui_view_large_covers(const UiViewState *v, const Navigation *n, const AppShell *shell, const UiModel *m,
                              UiLargeWant *list, unsigned capacity)
{
    if (!v || !n || !m || !list) return 0;
    unsigned count = 0;
    unsigned base = nav_view_is_overlay(n->view) ? nav_parent_view(n) : n->view;
    if (base == NAV_GAME && shell && n->ui2 && shell->game_appid) {
        count = add_large(list, count, capacity, shell->game_appid, COVER_KIND_DETAIL);
        count = add_large(list, count, capacity, shell->game_appid, COVER_KIND_HERO);
    }
    if (start_shown(n)) {
        unsigned card = n->carousel_focus;
        if (card < m->carousel_count && card < UI_CAROUSEL_MAX) count = add_large(list, count, capacity, m->carousel[card].appid, COVER_KIND_CAROUSEL);
        unsigned first = (unsigned)v->carousel.value;
        for (unsigned i = first; i < first + UI_CAROUSEL_VISIBLE + 1u && i < m->carousel_count && i < UI_CAROUSEL_MAX; ++i)
            count = add_large(list, count, capacity, m->carousel[i].appid, COVER_KIND_CAROUSEL);
        /* Prefetch: the cards one scroll step before and after the visible ones. */
        if (first) count = add_large(list, count, capacity, m->carousel[first - 1u].appid, COVER_KIND_CAROUSEL);
        for (unsigned i = first + UI_CAROUSEL_VISIBLE + 1u; i < first + 2u * UI_CAROUSEL_VISIBLE && i < m->carousel_count && i < UI_CAROUSEL_MAX; ++i)
            count = add_large(list, count, capacity, m->carousel[i].appid, COVER_KIND_CAROUSEL);
    }
    /* Library grid: the focused game's details cover, so the details screen opens with it (prefetch, last). */
    unsigned focus = 0;
    if (grid_shown(n, &focus)) {
        const UiGame *g = window_game(m, focus);
        if (g) count = add_large(list, count, capacity, g->appid, COVER_KIND_DETAIL);
    }
    return count;
}

/* ---------- shared pieces ---------- */
static int cover_of(const UiFrameInput *in, uint32_t appid, uint32_t *texture)
{
    *texture = 0;
    if (!in->cover || !appid) return COVER_NONE;
    int state = in->cover(in->cover_context, appid, texture);
    if (state != COVER_READY) *texture = 0;
    return state;
}
/* The high-resolution cover of a kind when it is ready, else the thumbnail (upscaled meanwhile). */
static int cover_best(const UiFrameInput *in, uint32_t appid, int kind, uint32_t *texture)
{
    *texture = 0;
    if (in->cover_large && appid && kind != COVER_KIND_THUMB && in->cover_large(in->cover_context, appid, kind, texture) == COVER_READY && *texture)
        return COVER_READY;
    return cover_of(in, appid, texture);
}
static void rec(UiCanvas *c, int rc) { if (rc) ++c->errors; }
void ui_scr_rec(UiCanvas *c, int rc) { rec(c, rc); }
int ui_scr_cover(const UiFrameInput *in, uint32_t appid, uint32_t *texture) { return cover_of(in, appid, texture); }
unsigned ui_scr_focus(const UiFrameInput *in, unsigned view)
{
    const Navigation *n = in->nav;
    if (n->view == view) return nav_current_focus(n);
    for (unsigned i = n->depth; i; --i) if (n->history[i - 1].view == view) return n->history[i - 1].focus;
    return 0;
}

/* The header row: logo text and the screen's title on the left, the status on the right (accounts, downloads, the runtime job,
 * the controller warning). 1.4.3 review: one width budget - reserve keeps that much room after the title free for the Library's
 * search pill (the runtime line takes its short forms first, the controller warning is cut to what is left); returns the left
 * edge of the status (a gap included), the pill ends there. */
static float top_bar_status(UiCanvas *c, const UiFrameInput *in, const char *title, float reserve)
{
    const UiModel *m = in->model;
    rec(c, dl_rect(c->dl, dl_make_rect(UI_MARGIN_X, UI_MARGIN_TOP, 5, 38), dl_rgb(c->colors->accent)));
    float x = 145.0f + ui_text(c, UI_FONT_SMALL, "PS5 PC GAME LAUNCHER", 145, 124, c->colors->text);
    if (title && *title) {
        (void)ui_text(c, UI_FONT_SMALL, "·", x + 14, 124, c->colors->muted);
        x += 36.0f + ui_text(c, UI_FONT_SMALL, title, x + 36, 124, c->colors->muted);
    }
    /* Right side, from the right edge: accounts (B2: GOG, Epic, then Steam - Steam reads first), downloads, controller. */
    float right = DL_VIRTUAL_WIDTH - UI_MARGIN_X, w;
    for (int p = PROVIDER_GOG; p >= PROVIDER_STEAM; --p) {
        int badge = ui_scr_account_badge(m, (unsigned)p);
        if (badge == UI_BADGE_HIDDEN) continue;
        w = ui_text_aligned(c, UI_FONT_SMALL, ui_scr_badge_text(badge), right, 124, UI_ALIGN_RIGHT, c->colors->muted);
        float lx = right - w - 42;   /* 30 px logo, 12 px to the text */
        rec(c, ui_provider_logo(c->dl, c->colors, (unsigned)p, lx, 99, 30, UI_ICON_STYLE_MONO));
        rec(c, dl_circle(c->dl, lx + 27, 126, 8, dl_rgb(c->colors->background_top)));   /* cut-out edge on the logo's corner */
        rec(c, dl_circle(c->dl, lx + 27, 126, 6, dl_rgb(badge_color(c, badge))));
        right = lx - 28;
    }
    right -= 28;
    if (m->downloads_feature == UI_FEATURE_READY && m->download_count) {
        const UiDownload *d = &m->downloads[0];
        for (uint32_t i = 0; i < m->download_count && i < UI_DOWNLOAD_MAX; ++i) if (m->downloads[i].active) d = &m->downloads[i];
        char text[48];
        if (d->local && d->progress <= 100)
            I18N_FORMAT(text, sizeof(text), I18N_UI_PHASE_PROGRESS, I18N_ARG_STR("phase", ui_download_local_text(d->local)), I18N_ARG_UINT("percent", d->progress));
        else if (d->state == UI_INSTALL_DOWNLOADING && d->progress <= 100) I18N_FORMAT(text, sizeof(text), I18N_UI_DOWNLOADING, I18N_ARG_UINT("percent", d->progress));
        else ui_format_plural(I18N_UI_TASKS, m->download_count, text);
        w = ui_text_aligned(c, UI_FONT_SMALL, text, right, 124, UI_ALIGN_RIGHT, c->colors->muted);
        float sweep = d->progress <= 100 ? 6.2831853f * (float)d->progress / 100.0f : 1.5f;
        rec(c, dl_ring(c->dl, right - w - 22, 114, 12, 3, dl_rgba(c->colors->text, 0.15f)));
        rec(c, dl_arc(c->dl, right - w - 22, 114, 12, 3, 0, sweep < 0.1f ? 0.1f : sweep, dl_rgb(c->colors->accent), 1));
        right -= w + 64;
    }
    /* 1.4.3 (docs/RUNTIME_FETCH.md): the runtime job on every screen, left of the games' downloads - phase, percent and bytes, the
     * short form when the full one would reach the title; then how it ended (ready / failed for a while, the restart it needs). */
    char line[128]; float fraction;
    const char *warning = in->controller ? "" : i18n_text(I18N_UI_CONNECT_CONTROLLER);
    float warning_w = warning[0] ? ui_text_measure(c, UI_FONT_SMALL, warning) + 28.0f : 0.0f;
    int rt = app_shell_runtime_line(m, 0, line, sizeof(line), &fraction);
    if (rt) {
        float room = right - x - 48.0f - 34.0f - warning_w - reserve;   /* a gap after the title, the ring, the warning, the search */
        w = ui_text_measure(c, UI_FONT_SMALL, line);
        for (int compact = 1; w > room && compact <= 2; ++compact) { (void)app_shell_runtime_line(m, compact, line, sizeof(line), &fraction); w = ui_text_measure(c, UI_FONT_SMALL, line); }
        uint32_t color = rt == APP_RT_LINE_READY ? c->colors->success : rt == APP_RT_LINE_RUNNING ? c->colors->text : c->colors->warning;
        w = ui_text_aligned(c, UI_FONT_SMALL, line, right, 124, UI_ALIGN_RIGHT, color);
        float sweep = rt != APP_RT_LINE_RUNNING ? 6.2831853f : fraction >= 0.0f ? 6.2831853f * fraction : 1.5f;
        rec(c, dl_ring(c->dl, right - w - 22, 114, 12, 3, dl_rgba(c->colors->text, 0.15f)));
        rec(c, dl_arc(c->dl, right - w - 22, 114, 12, 3, 0, sweep < 0.1f ? 0.1f : sweep, dl_rgb(rt == APP_RT_LINE_RUNNING ? c->colors->accent : color), 1));
        right -= w + 64;
    }
    if (warning[0]) {   /* never under the title: cut when the room left is shorter */
        float room = right - x - 48.0f;
        if (room > 0.0f && warning_w - 28.0f <= room) (void)ui_text_aligned(c, UI_FONT_SMALL, warning, right, 124, UI_ALIGN_RIGHT, c->colors->warning);
        else if (room > 60.0f) (void)ui_text_fit(c, UI_FONT_SMALL, warning, right - room, 124, room, c->colors->warning);
        right -= warning_w;
    }
    return right;
}
static void top_bar(UiCanvas *c, const UiFrameInput *in, const char *title) { (void)top_bar_status(c, in, title, 0.0f); }
static void finish(UiCanvas *c, const UiFrameInput *in, const UiHint *hints, unsigned count)
{
    ui_hints(c, hints, count, in->build);
    const UiModel *m = in->model;
    if (m->notice == UI_NOTICE_DATA_CLEANED || (m->notice == UI_NOTICE_DATA_FAILED && m->data_clean.freed)) {   /* "Zwolniono X GB" */
        char size[32], text[96];
        ui_format_bytes(m->data_clean.freed, size);
        I18N_FORMAT(text, sizeof(text), m->notice == UI_NOTICE_DATA_CLEANED ? I18N_NOTICE_DATA_FREED : I18N_NOTICE_DATA_FREED_PARTIAL, I18N_ARG_STR("size", size));
        ui_toast(c, text);
    } else if (m->notice == UI_NOTICE_VALVE_RESTORED || m->notice == UI_NOTICE_VALVE_LOAD_FAILED) {
        /* Keep the tile sign-in instruction visible, including in Polish. */
        const char *text = ui_notice_text(m->notice);
        if (ui_text_measure(c, UI_FONT_BODY, text) <= 1336) ui_toast(c, text);
        else {
            float x = (DL_VIRTUAL_WIDTH - 1400) * 0.5f;
            ui_panel(c, dl_make_rect(x, 826, 1400, 116), UI_RADIUS_LARGE, c->colors->selected, 0.96f);
            (void)ui_text_wrap(c, UI_FONT_BODY, text, x + 32, 872, 1336, 2, 44, c->colors->text);
        }
    } else if (m->notice) ui_toast(c, ui_notice_text(m->notice));
    else if (m->online_warning) ui_toast(c,i18n_text(I18N_ONLINE_CLEANUP));
}
void ui_scr_top_bar(UiCanvas *c, const UiFrameInput *in, const char *title) { top_bar(c, in, title); }
void ui_scr_finish(UiCanvas *c, const UiFrameInput *in, const UiHint *hints, unsigned count) { finish(c, in, hints, count); }

/* ---------- WP-J2 texts ---------- */
const char *ui_start_tile_label(unsigned tile)
{
    return i18n_text(tile == 2 ? I18N_START_TILE_ACCOUNTS : tile == 4 ? I18N_START_TILE_SETTINGS : I18N_START_TILE_LIBRARY);
}
unsigned ui_start_tile_step(unsigned tile, int direction)
{
    static const unsigned order[3] = {0, 2, 4};
    unsigned at = tile == 2 ? 1u : tile == 4 ? 2u : 0u;
    return order[(at + (direction < 0 ? 2u : 1u)) % 3u];
}
const char *ui_launch_error_text(int e)
{
    static const unsigned texts[UI_LAUNCH_E_COUNT] = {I18N_KEY_COUNT,
        I18N_LAUNCH_ERROR_UNAVAILABLE, I18N_LAUNCH_ERROR_RUNTIME_MISSING, I18N_LAUNCH_ERROR_RUNTIME_DAMAGED, I18N_LAUNCH_ERROR_NO_DATA,
        I18N_LAUNCH_ERROR_NOT_INSTALLED, I18N_LAUNCH_ERROR_PROFILE, I18N_LAUNCH_ERROR_LICENSE, I18N_LAUNCH_ERROR_DRM,
        I18N_LAUNCH_ERROR_LIBRARY_FULL, I18N_LAUNCH_ERROR_PREFIX, I18N_LAUNCH_ERROR_CLOUD, I18N_LAUNCH_ERROR_REFUSED,
        I18N_LAUNCH_ERROR_NO_CLOSE, I18N_LAUNCH_ERROR_FAILED, I18N_LAUNCH_ERROR_BUSY, I18N_LAUNCH_ERROR_OFFLINE,
        I18N_LAUNCH_ERROR_EXECUTABLE, I18N_LAUNCH_ERROR_UNSUPPORTED, I18N_LAUNCH_ERROR_STEAMWORKS, I18N_LAUNCH_ERROR_SPACE,
        I18N_LAUNCH_ERROR_CANCELLED};
    return e > 0 && e < UI_LAUNCH_E_COUNT ? i18n_text(texts[e]) : "";
}
const char *ui_launch_stage_text(int stage)
{
    static const unsigned texts[UI_LAUNCH_STAGE_COUNT] = {I18N_KEY_COUNT, I18N_LAUNCH_STAGE_RUNTIME, I18N_LAUNCH_STAGE_INSTALL,
        I18N_LAUNCH_STAGE_LICENSE, I18N_LAUNCH_STAGE_EXECUTABLE, I18N_LAUNCH_STAGE_DRM, I18N_LAUNCH_STAGE_STEAMWORKS, I18N_LAUNCH_STAGE_PREFIX,
        I18N_LAUNCH_STAGE_PROFILE, I18N_LAUNCH_STAGE_START};
    return stage > 0 && stage < UI_LAUNCH_STAGE_COUNT ? i18n_text(texts[stage]) : "";
}
const char *ui_launch_outcome_text(int o)
{
    static const unsigned texts[UI_OUTCOME_COUNT] = {I18N_KEY_COUNT, I18N_LAUNCH_OUTCOME_UNKNOWN, I18N_LAUNCH_OUTCOME_CLEAN,
        I18N_LAUNCH_OUTCOME_CRASH, I18N_LAUNCH_OUTCOME_NO_FRAME, I18N_LAUNCH_OUTCOME_CLOSE_TIMEOUT, I18N_LAUNCH_OUTCOME_START_FAILED,
        I18N_LAUNCH_OUTCOME_NO_LOG};
    return o > 0 && o < UI_OUTCOME_COUNT ? i18n_text(texts[o]) : "";
}
/* Cover card with state badge, progress, favourite star. */
static void card(UiCanvas *c, const UiFrameInput *in, DlRect r, const UiGame *g, int kind)
{
    uint32_t texture = 0;
    int state = g ? cover_best(in, g->appid, kind, &texture) : COVER_NONE;
    ui_cover(c, r, texture, state, g ? g->name : "", UI_RADIUS_COVER);
    if (!g) return;
    int s = g->install;
    int bar = s == UI_INSTALL_DOWNLOADING || s == UI_INSTALL_PAUSED || s == UI_INSTALL_QUEUED;
    if (g->attention && g->attention < UI_CHECK_COUNT) {
        static const unsigned reasons[UI_CHECK_COUNT] = {I18N_KEY_COUNT, I18N_LIBRARY_ATTENTION_INSTALL, I18N_LIBRARY_ATTENTION_UPDATE,
            I18N_LIBRARY_ATTENTION_VERIFY, I18N_LIBRARY_ATTENTION_DAMAGED, I18N_LIBRARY_ATTENTION_MISSING,
            I18N_LIBRARY_ATTENTION_PROFILE, I18N_LIBRARY_ATTENTION_PREFIX};
        bar = 0;
        ui_panel(c, dl_make_rect(r.x + 6, r.y + 6, r.w - 12, 72), UI_RADIUS_SMALL, c->colors->overlay, 0.92f);
        (void)ui_text_wrap(c, UI_FONT_SMALL, i18n_text(reasons[g->attention]), r.x + 14, r.y + 35,
                           r.w - (g->favorite ? 56 : 28), 2, 31, c->colors->warning);
    } else if (s != UI_INSTALL_NONE && s != UI_INSTALL_UNKNOWN && s < UI_INSTALL_STATE_COUNT) {
        char text[32];
        if (s == UI_INSTALL_DOWNLOADING && g->progress <= 100) snprintf(text, sizeof(text), "%u%%", g->progress);
        else snprintf(text, sizeof(text), "%s", install_text(s));
        (void)ui_badge(c, r.x + 10, r.y + 10, text, install_color(c, s), c->colors->overlay, 0.85f);
        if (bar)
            ui_progress(c, dl_make_rect(r.x + 12, r.y + r.h - 26, r.w - 24, 10),
                        g->progress <= 100 ? (float)g->progress / 100.0f : -1.0f, s == UI_INSTALL_PAUSED ? c->colors->warning : c->colors->accent);
    } else bar = 0;
    if (g->family)
        (void)ui_badge(c, r.x + 10, r.y + r.h - UI_PROVIDER_BADGE - 49 - (bar ? 30 : 0), i18n_text(I18N_FAMILY_BADGE), c->colors->accent, c->colors->overlay, 0.9f);
    /* Item 66: platform logo of every game in the lower left corner (the top left holds the install state), above
     * the progress bar while one is shown. */
    if (GAME_ID_PROVIDER(g->appid) < PROVIDER_COUNT)
        rec(c, ui_provider_badge(c->dl, c->colors, GAME_ID_PROVIDER(g->appid), r.x + 10, r.y + r.h - 10 - UI_PROVIDER_BADGE - (bar ? 30 : 0), UI_PROVIDER_BADGE));
    if (g->favorite) rec(c, dl_star(c->dl, r.x + r.w - 26, r.y + 26, 14, dl_rgb(c->colors->warning), 0));
}
static void push_zoom(UiCanvas *c, DlRect r, float zoom)
{
    float scale = 1.0f + (UI_FOCUS_SCALE - 1.0f) * zoom;
    rec(c, dl_push_transform(c->dl, scale, r.x + 0.5f * r.w, r.y + 0.5f * r.h, 0, 0));
}

/* ---------- Start ---------- */
static void tile_icon(UiCanvas *c, int tile, float x, float y, uint32_t color)
{
    DlColor ink = dl_rgb(color);
    if (tile == NAV_TILE_LIBRARY) {
        rec(c, dl_rounded_rect(c->dl, dl_make_rect(x, y + 8, 26, 40), 5, dl_rgba(color, 0.45f)));
        rec(c, dl_rounded_rect(c->dl, dl_make_rect(x + 16, y + 4, 26, 44), 5, dl_rgba(color, 0.7f)));
        rec(c, dl_rounded_rect(c->dl, dl_make_rect(x + 32, y, 26, 48), 5, ink));
    } else if (tile == NAV_TILE_DOWNLOADS) {
        rec(c, dl_capsule(c->dl, x + 29, y + 2, x + 29, y + 26, 8, ink));
        rec(c, dl_triangle(c->dl, dl_make_rect(x + 13, y + 20, 32, 20), ink, 0, 3.1415927f));
        rec(c, dl_capsule(c->dl, x + 8, y + 48, x + 50, y + 48, 6, ink));
    } else if (tile == NAV_TILE_ACCOUNT) {
        rec(c, dl_circle(c->dl, x + 29, y + 14, 12, ink));
        rec(c, dl_rounded_rect(c->dl, dl_make_rect(x + 9, y + 30, 40, 22), 11, ink));
    } else if (tile == NAV_TILE_HELP) {   /* 1.4.3: a question mark in a ring */
        rec(c, dl_ring(c->dl, x + 29, y + 26, 24, 5, ink));
        (void)ui_text_aligned(c, UI_FONT_BODY, "?", x + 29, y + 41, UI_ALIGN_CENTER, color);
    } else {
        rec(c, dl_ring(c->dl, x + 29, y + 26, 18, 7, ink));
        for (int i = 0; i < 6; ++i) {
            float sine, cosine;
            dl_sincos(1.0471976f * (float)i, &sine, &cosine);
            rec(c, dl_circle(c->dl, x + 29 + 22 * sine, y + 26 - 22 * cosine, 5, ink));
        }
    }
}
static void draw_start(UiViewState *v, UiCanvas *c, const UiFrameInput *in)
{
    const Navigation *n = in->nav;
    const UiModel *m = in->model;
    int overlay = n->view != NAV_MENU;
    unsigned selected = overlay && n->depth ? n->history[n->depth - 1].focus : n->selected;
    top_bar(c, in, NULL);
    static const unsigned kinds[] = {I18N_KEY_COUNT, I18N_START_CAROUSEL_RECENT, I18N_START_CAROUSEL_INSTALLED, I18N_START_CAROUSEL_FAVORITES,
                                     I18N_START_CAROUSEL_LIBRARY};
    const char *kind = m->carousel_kind >= 1 && m->carousel_kind <= 4 ? i18n_text(kinds[m->carousel_kind]) : "";
    DlRect area = dl_make_rect(UI_MARGIN_X, UI_CAROUSEL_Y, DL_VIRTUAL_WIDTH - 2 * UI_MARGIN_X, UI_COVER_CAROUSEL_H);
    unsigned count = m->carousel_count < UI_CAROUSEL_MAX ? m->carousel_count : UI_CAROUSEL_MAX;
    if (*kind && count) (void)ui_text(c, UI_FONT_BODY, kind, UI_MARGIN_X, 204, c->colors->text);
    int focus_on_carousel = selected >= NAV_CAROUSEL_FOCUS && !overlay;
    unsigned focus_card = n->carousel_focus;
    if (!count) {
        ui_panel(c, area, UI_RADIUS_LARGE, c->colors->panel, 0.55f);
        const char *title = i18n_text(I18N_START_EMPTY), *body = i18n_text(I18N_START_EMPTY_BODY);
        int spinner = 0;
        if (m->library == UI_LIBRARY_SIGNED_OUT) {
            title = i18n_text(m->gog.feature == UI_FEATURE_READY ? I18N_LIBRARY_SIGN_IN_ALL : I18N_LIBRARY_SIGN_IN_TWO);
            body = i18n_text(I18N_START_SIGNED_OUT_BODY);
        }
        else if (m->library == UI_LIBRARY_LOADING) { title = i18n_text(I18N_LIBRARY_LOADING); body = NULL; spinner = 1; }
        else if (m->library == UI_LIBRARY_FAILED) { title = i18n_text(I18N_LIBRARY_FAILED); body = i18n_text(I18N_START_FAILED_BODY); }
        else if (m->library == UI_LIBRARY_EMPTY) { title = i18n_text(I18N_START_NO_GAMES); body = NULL; }
        ui_message(c, area, title, body, spinner);
    } else {
        float scroll = ui_anim_step(&v->carousel, in->now, &c->animating);
        float zoom = ui_anim_step(&v->zoom, in->now, &c->animating);
        rec(c, dl_push_clip(c->dl, dl_make_rect(0, UI_CAROUSEL_Y - 40, DL_VIRTUAL_WIDTH, UI_COVER_CAROUSEL_H + 80)));
        for (int pass = 0; pass < 2; ++pass)
            for (unsigned i = 0; i < count; ++i) {
                int focused = focus_on_carousel && i == focus_card;
                if ((pass == 0) == focused) continue;
                float x = UI_CAROUSEL_X + ((float)i - scroll) * (float)(UI_COVER_CAROUSEL_W + UI_COVER_CAROUSEL_GAP);
                if (x > DL_VIRTUAL_WIDTH || x + UI_COVER_CAROUSEL_W < 0) continue;
                DlRect r = dl_make_rect(x, UI_CAROUSEL_Y, UI_COVER_CAROUSEL_W, UI_COVER_CAROUSEL_H);
                if (focused) { push_zoom(c, r, zoom); ui_focus_ring(c, r, UI_RADIUS_COVER); }
                card(c, in, r, &m->carousel[i], COVER_KIND_CAROUSEL);
                if (focused) dl_pop_transform(c->dl);
            }
        dl_pop_clip(c->dl);
        if (focus_card < count) {
            const UiGame *g = &m->carousel[focus_card];
            (void)ui_text_fit(c, UI_FONT_BODY, g->name[0] ? g->name : i18n_text(I18N_UI_UNTITLED), UI_MARGIN_X, 740, 1100,
                              focus_on_carousel ? c->colors->text : c->colors->muted);
            char line[PLAYTIME_TEXT_BYTES + 48], time[PLAYTIME_TEXT_BYTES];
            (void)playtime_display_format(g->has_playtime ? 1 : 0, g->playtime_minutes, time);
            I18N_FORMAT(line, sizeof(line), I18N_START_CAROUSEL_LINE, I18N_ARG_STR("state", install_text(g->install)), I18N_ARG_STR("time", time));
            (void)ui_text_aligned(c, UI_FONT_SMALL, line, DL_VIRTUAL_WIDTH - UI_MARGIN_X, 740, UI_ALIGN_RIGHT, c->colors->muted);
        }
    }
    /* Tiles */
    static const unsigned titles[NAV_START_TILES] = {I18N_START_TILE_LIBRARY, I18N_START_TILE_DOWNLOADS, I18N_START_TILE_ACCOUNTS, I18N_START_TILE_SETTINGS,
                                                     I18N_START_TILE_HELP};
    float tile_w = (DL_VIRTUAL_WIDTH - 2 * UI_MARGIN_X - (NAV_START_TILES - 1) * UI_SPACE_M) / (float)NAV_START_TILES, ty = 778, th = 150;
    for (unsigned i = 0; i < NAV_START_TILES; ++i) {
        char sub[64] = "";
        if (i == NAV_TILE_LIBRARY) {
            if (m->library == UI_LIBRARY_READY && m->tab_counts[UI_TAB_ALL] != UI_UNKNOWN)
                ui_format_plural(I18N_START_SUB_GAMES, m->tab_counts[UI_TAB_ALL], sub);
            else snprintf(sub, sizeof(sub), "%s", i18n_text(m->library == UI_LIBRARY_LOADING ? I18N_START_SUB_LOADING :
                          m->library == UI_LIBRARY_SIGNED_OUT ? I18N_START_SUB_SIGN_IN : m->library == UI_LIBRARY_FAILED ?
                          I18N_START_SUB_FAILED : I18N_START_SUB_NO_GAMES));
        } else if (i == NAV_TILE_DOWNLOADS) {
            if (m->downloads_feature != UI_FEATURE_READY) snprintf(sub, sizeof(sub), "%s", i18n_text(I18N_START_SUB_UNAVAILABLE));
            else if (!m->download_count) snprintf(sub, sizeof(sub), "%s", i18n_text(I18N_START_SUB_NO_TASKS));
            else ui_format_plural(I18N_START_SUB_QUEUED, m->download_count, sub);
        } else if (i == NAV_TILE_ACCOUNT) accounts_line(m, sub, sizeof(sub));
        else snprintf(sub, sizeof(sub), "%s", i18n_text(i == NAV_TILE_HELP ? I18N_START_SUB_HELP : I18N_START_SUB_SETTINGS));
        DlRect r = dl_make_rect(UI_MARGIN_X + (float)i * (tile_w + UI_SPACE_M), ty, tile_w, th);
        int focused = !overlay && selected == i;
        if (focused) ui_focus_ring(c, r, UI_RADIUS_LARGE);
        rec(c, dl_rounded_rect(c->dl, r, UI_RADIUS_LARGE, dl_rgb(focused ? c->colors->selected : c->colors->panel)));
        tile_icon(c, (int)i, r.x + r.w - 72, r.y + 30, focused ? c->colors->accent : c->colors->muted);
        (void)ui_text_fit(c, UI_FONT_BODY, i18n_text(titles[i]), r.x + 28, r.y + 66, r.w - 104, c->colors->text);
        (void)ui_text_fit(c, UI_FONT_SMALL, sub, r.x + 28, r.y + 112, r.w - 52, c->colors->muted);
    }
    if (overlay) return;
    UiHint hints[5];
    unsigned h = 0;
    hints[h++] = (UiHint){{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_HINT_SELECT)};
    if (focus_on_carousel) {
        hints[h++] = (UiHint){{UI_ICON_SQUARE, UI_ICON_NONE}, i18n_text(I18N_HINT_OPTIONS)};
        hints[h++] = (UiHint){{UI_ICON_R3, UI_ICON_NONE}, i18n_text(I18N_HINT_FAVORITE)};
    }
    hints[h++] = (UiHint){{UI_ICON_OPTIONS, UI_ICON_NONE}, i18n_text(I18N_HINT_MENU)};
    hints[h++] = (UiHint){{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_HINT_EXIT)};
    finish(c, in, hints, h);
}

/* ---------- Library ---------- */
static void draw_library(UiViewState *v, UiCanvas *c, const UiFrameInput *in)
{
    const Navigation *n = in->nav;
    const UiModel *m = in->model;
    unsigned focus = 0;
    (void)grid_shown(n, &focus);
    int overlay = n->view != NAV_LICENSES;
    /* A search sits in the header next to "Biblioteka" (the tab row is full): its text and the matches, in the room the status
     * leaves (1.4.3 review: the status takes its short forms first, then the pill is cut to what is left). */
    char query[SEARCH_MAX_BYTES + 64], count[48] = "";
    float qx = 0.0f, qw = 0.0f;
    if (m->query[0]) {
        if (m->library == UI_LIBRARY_READY || m->library == UI_LIBRARY_EMPTY) ui_format_plural(I18N_LIBRARY_RESULTS, m->total, count);
        if (count[0]) I18N_FORMAT(query, sizeof(query), I18N_LIBRARY_SEARCH_RESULTS, I18N_ARG_STR("query", m->query), I18N_ARG_STR("results", count));
        else I18N_FORMAT(query, sizeof(query), I18N_LIBRARY_SEARCH, I18N_ARG_STR("query", m->query));
        qx = 145.0f + ui_text_measure(c, UI_FONT_SMALL, "PS5 PC GAME LAUNCHER") + 36.0f + ui_text_measure(c, UI_FONT_SMALL, i18n_text(I18N_START_TILE_LIBRARY)) + 48.0f;
        qw = 1340.0f - qx;
        if (qw > 640.0f) qw = 640.0f;
        float tw = ui_text_measure(c, UI_FONT_SMALL, query) + 32.0f;
        if (tw < qw) qw = tw;
    }
    float status = top_bar_status(c, in, i18n_text(I18N_START_TILE_LIBRARY), qw > 0.0f ? qw : 0.0f);
    if (qw > status - (qx - 16.0f)) qw = status - (qx - 16.0f);
    /* Tabs. Item 2: every tab carries how many entries it holds ("Wszystkie 567", "Steam 49", "Epic 518": games; "DLC i inne":
     * the rest) once known - the whole library, not the search. Platform tabs (item 66) carry their logo before the label. */
    int known = m->library == UI_LIBRARY_READY || m->library == UI_LIBRARY_EMPTY;
    const char *sort = known ? library_sort_label(m->sort) : "";
    char numbers[UI_TAB_COUNT][16];
    float label_w[UI_TAB_COUNT], number_w[UI_TAB_COUNT], tabs_w = 0.0f;
    unsigned shown = 0;
    for (int i = 0; i < UI_TAB_COUNT; ++i) {
        numbers[i][0] = 0; label_w[i] = number_w[i] = 0.0f;
        if (!ui_tab_visible(m, i)) continue;
        if (known && m->tab_counts[i] != UI_UNKNOWN) snprintf(numbers[i], sizeof(numbers[i]), "%u", (unsigned)m->tab_counts[i]);
        label_w[i] = ui_text_measure(c, UI_FONT_SMALL, app_shell_tab_label(i));
        number_w[i] = numbers[i][0] ? ui_text_measure(c, UI_FONT_SMALL, numbers[i]) + 10 : 0.0f;
        tabs_w += label_w[i] + number_w[i] + (UI_TAB_PLATFORM(i) ? 34.0f : 0.0f); ++shown;
    }
    /* Row from L1 (x 190) to R1 and the sort label at the right edge: the padding shrinks before anything overlaps, then the
     * sort label (also in the options menu) gives way. */
    float room = DL_VIRTUAL_WIDTH - UI_MARGIN_X - 190.0f - 56.0f, sort_w = sort[0] ? ui_text_measure(c, UI_FONT_SMALL, sort) + 24.0f : 0.0f,
          pad = 40.0f, gap = 12.0f;
    if (shown && tabs_w + (float)shown * (pad + gap) > room - sort_w) { pad = 24.0f; gap = 6.0f; }
    if (tabs_w + (float)shown * (pad + gap) > room - sort_w) { sort = ""; sort_w = 0.0f; }
    if (tabs_w + (float)shown * (pad + gap) > room && ui_tab_visible(m, UI_TAB_ATTENTION)) {
        for (int i = 0; i < UI_TAB_COUNT; ++i) if (i != m->tab) { numbers[i][0] = 0; number_w[i] = 0; }
    }
    rec(c, ui_icon_draw(c->dl, c->colors, UI_ICON_L1, UI_MARGIN_X, 150, 40, UI_ICON_STYLE_MONO));
    float x = 190;
    for (unsigned at = 0; at < UI_TAB_COUNT; ++at) {
        int i = ui_tab_order(at);
        if (!ui_tab_visible(m, i)) continue;
        float logo = UI_TAB_PLATFORM(i) ? 34.0f : 0.0f, w = label_w[i] + number_w[i] + pad + logo, inset = 0.5f * pad;
        if (i == m->tab) rec(c, dl_rounded_rect(c->dl, dl_make_rect(x, 148, w, 44), 22, dl_rgb(c->colors->accent)));
        if (logo > 0.0f)
            rec(c, ui_provider_logo(c->dl, c->colors, (unsigned)(i - UI_TAB_STEAM), x + inset - 8, 155, 30, i == m->tab ? UI_ICON_STYLE_MONO : UI_ICON_STYLE_INVERSE));
        (void)ui_text(c, UI_FONT_SMALL, app_shell_tab_label(i), x + inset + logo, 180, i == m->tab ? c->colors->overlay : c->colors->text);
        if (numbers[i][0])
            (void)ui_text(c, UI_FONT_SMALL, numbers[i], x + inset + logo + label_w[i] + 10, 180, i == m->tab ? c->colors->panel : c->colors->muted);
        x += w + gap;
    }
    rec(c, ui_icon_draw(c->dl, c->colors, UI_ICON_R1, x + 8, 150, 40, UI_ICON_STYLE_MONO));
    if (sort[0]) (void)ui_text_aligned(c, UI_FONT_SMALL, sort, DL_VIRTUAL_WIDTH - UI_MARGIN_X, 180, UI_ALIGN_RIGHT, c->colors->muted);
    if (m->query[0] && qw >= 200.0f) {
        rec(c, dl_rounded_rect(c->dl, dl_make_rect(qx - 16, 94, qw, 40), 20, dl_rgba(c->colors->panel, 0.9f)));
        (void)ui_text_fit(c, UI_FONT_SMALL, query, qx, 124, qw - 32, c->colors->text);
    } else if (m->query[0]) {   /* 1.4.3 review: the header is full (status) - the pill moves to the tab row, after R1 (before the sort) */
        float px = x + 8.0f + 40.0f + 24.0f, end = (sort[0] ? DL_VIRTUAL_WIDTH - UI_MARGIN_X - sort_w : DL_VIRTUAL_WIDTH - UI_MARGIN_X) - 12.0f,
              pw = ui_text_measure(c, UI_FONT_SMALL, query) + 32.0f;
        if (pw > 640.0f) pw = 640.0f;
        if (pw > end - px) pw = end - px;
        if (pw >= 120.0f) {   /* narrower than a few letters: left out (the search keyboard and the results say it) */
            rec(c, dl_rounded_rect(c->dl, dl_make_rect(px, 150, pw, 40), 20, dl_rgba(c->colors->panel, 0.9f)));
            (void)ui_text_fit(c, UI_FONT_SMALL, query, px + 16, 179, pw - 32, c->colors->text);
        }
    }
    int bar = app_shell_runtime_reminder(in->shell, m) ? RUNTIME_BAR_SPACE : 0;
    DlRect area = dl_make_rect(UI_MARGIN_X, UI_GRID_CLIP_TOP, DL_VIRTUAL_WIDTH - 2 * UI_MARGIN_X, UI_GRID_CLIP_BOTTOM - bar - UI_GRID_CLIP_TOP);
    if ((m->library != UI_LIBRARY_READY && m->tab != UI_TAB_ATTENTION) || !m->total) {
        unsigned title = I18N_LIBRARY_EMPTY, body = I18N_KEY_COUNT;   /* I18N_KEY_COUNT: no body */
        int spinner = 0;
        if (m->library == UI_LIBRARY_SIGNED_OUT) {
            title = m->gog.feature == UI_FEATURE_READY ? I18N_LIBRARY_SIGN_IN_ALL : I18N_LIBRARY_SIGN_IN_TWO; body = I18N_LIBRARY_SIGNED_OUT_BODY;
        }
        else if (m->library == UI_LIBRARY_LOADING) { title = I18N_LIBRARY_LOADING; spinner = 1; }
        else if (m->library == UI_LIBRARY_FAILED) {
            title = I18N_LIBRARY_FAILED;
            body = m->retry_seconds ? I18N_LIBRARY_RETRY_SOON : I18N_LIBRARY_RETRY_HINT;
        } else if (m->query[0]) { title = I18N_LIBRARY_NO_RESULTS; body = I18N_LIBRARY_NO_RESULTS_BODY; }
        else if (m->tab == UI_TAB_INSTALLED) { title = I18N_LIBRARY_NO_INSTALLED; body = I18N_LIBRARY_INSTALL_HINT; }
        else if (m->tab == UI_TAB_FAVORITES) { title = I18N_LIBRARY_NO_FAVORITES; body = I18N_LIBRARY_NO_FAVORITES_BODY; }
        else if (m->tab == UI_TAB_OTHER) { title = I18N_LIBRARY_NO_OTHER; }
        else if (UI_TAB_PLATFORM(m->tab)) { title = I18N_LIBRARY_NO_PLATFORM; body = I18N_LIBRARY_NO_PLATFORM_BODY; }
        ui_message(c, area, i18n_text(title), body < I18N_KEY_COUNT ? i18n_text(body) : NULL, spinner);
    } else {
        float scroll = ui_anim_step(&v->grid, in->now, &c->animating);
        float zoom = ui_anim_step(&v->zoom, in->now, &c->animating);
        uint32_t first, last;
        ui_grid_rows(scroll, m->total, &first, &last);
        rec(c, dl_push_clip(c->dl, dl_make_rect(0, UI_GRID_CLIP_TOP, DL_VIRTUAL_WIDTH, UI_GRID_CLIP_BOTTOM - bar - UI_GRID_CLIP_TOP)));
        for (int pass = 0; pass < 2; ++pass)
            for (uint32_t i = first * UI_GRID_COLUMNS; i < (last + 1u) * UI_GRID_COLUMNS && i < m->total; ++i) {
                int focused = !overlay && i == focus;
                if ((pass == 0) == focused) continue;
                uint32_t row = i / UI_GRID_COLUMNS, col = i % UI_GRID_COLUMNS;
                float cx = UI_GRID_X + (float)col * UI_GRID_STEP_X;
                float cy = UI_GRID_TOP + ((float)row - scroll) * UI_GRID_STEP_Y;
                DlRect r = dl_make_rect(cx, cy, UI_COVER_GRID_W, UI_COVER_GRID_H);
                const UiGame *g = window_game(m, i);
                if (focused) { push_zoom(c, r, zoom); ui_focus_ring(c, r, UI_RADIUS_COVER); }
                card(c, in, r, g, COVER_KIND_THUMB);
                if (g) (void)ui_text_fit(c, UI_FONT_SMALL, g->name[0] ? g->name : i18n_text(I18N_UI_UNTITLED), cx, cy + UI_COVER_GRID_H + 40,
                                         UI_COVER_GRID_W, focused ? c->colors->text : c->colors->muted);
                if (focused) dl_pop_transform(c->dl);
            }
        dl_pop_clip(c->dl);
        /* Scrollbar */
        uint32_t rows = grid_total_rows(m->total);
        float max = grid_max_scroll(m->total, bar), track = 700.0f - bar;
        if (max > 0.0f) {
            float visible = (float)(UI_GRID_CLIP_BOTTOM - bar - UI_GRID_TOP) / (float)UI_GRID_STEP_Y;
            float thumb = track * visible / (float)rows;
            if (thumb < 40.0f) thumb = 40.0f;
            float pos = scroll / max;
            if (pos > 1.0f) pos = 1.0f;
            rec(c, dl_rounded_rect(c->dl, dl_make_rect(1840, UI_GRID_TOP, 8, track), 4, dl_rgba(c->colors->text, 0.12f)));
            rec(c, dl_rounded_rect(c->dl, dl_make_rect(1840, UI_GRID_TOP + (track - thumb) * pos, 8, thumb), 4,
                                   dl_rgba(c->colors->text, 0.6f)));
        }
        /* Letter / position overlay after L2/R2 */
        if (v->letter_at && in->now - v->letter_at < UI_LETTER_MS) {
            float t = (float)(in->now - v->letter_at) / (float)UI_LETTER_MS, alpha = t < 0.6f ? 1.0f : (1.0f - t) / 0.4f;
            char text[48];
            const UiGame *g = window_game(m, focus);
            int by_name = m->sort == SORT_NAME_ASC || m->sort == SORT_NAME_DESC;
            if (by_name && g && g->name[0]) {
                const char *p = g->name, *s = g->name;
                size_t len = font_utf8_next(&p) ? (size_t)(p - s) : 0;
                if (len && len < 8) { memcpy(text, s, len); text[len] = 0; } else snprintf(text, sizeof(text), "#");
            } else snprintf(text, sizeof(text), "%u / %u", focus + 1u, m->total);
            int role = by_name ? UI_FONT_HEADING : UI_FONT_POLISH;
            float w = ui_text_measure(c, role, text) + 96;
            if (w < 200) w = 200;
            rec(c, dl_push_opacity(c->dl, alpha));
            ui_panel(c, dl_make_rect(0.5f * (DL_VIRTUAL_WIDTH - w), 440, w, 200), UI_RADIUS_LARGE, c->colors->overlay, 0.92f);
            (void)ui_text_aligned(c, role, text, 0.5f * DL_VIRTUAL_WIDTH, 540 + 0.35f * (float)font_atlas_ascent(role),
                                  UI_ALIGN_CENTER, c->colors->text);
            dl_pop_opacity(c->dl);
            c->animating |= UI_ANIMATING_MOTION;
        }
    }
    if (bar) {
        float y = UI_GRID_CLIP_BOTTOM - bar + 8;
        ui_panel(c, dl_make_rect(UI_MARGIN_X, y, DL_VIRTUAL_WIDTH - 2 * UI_MARGIN_X, bar - 16), UI_RADIUS_SMALL, c->colors->panel, 0.9f);
        rec(c, ui_icon_draw(c->dl, c->colors, UI_ICON_L3, UI_MARGIN_X + 16, y + 4, 40, UI_ICON_STYLE_MONO));
        (void)ui_text_fit(c, UI_FONT_SMALL, i18n_text(I18N_RUNTIME_FETCH_AUTO_BAR), UI_MARGIN_X + 72, y + 34,
                          DL_VIRTUAL_WIDTH - 2 * UI_MARGIN_X - 96, c->colors->text);
    }
    if (overlay) return;
    int by_name = m->sort == SORT_NAME_ASC || m->sort == SORT_NAME_DESC;
    UiHint hints[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_HINT_DETAILS)}, {{UI_ICON_SQUARE, UI_ICON_NONE}, i18n_text(I18N_HINT_OPTIONS)},
                      {{UI_ICON_TRIANGLE, UI_ICON_NONE}, i18n_text(I18N_HINT_SEARCH)}, {{UI_ICON_L1, UI_ICON_R1}, i18n_text(I18N_HINT_TABS)},
                      {{UI_ICON_L2, UI_ICON_R2}, i18n_text(by_name ? I18N_HINT_LETTER : I18N_HINT_SCROLL)}, {{UI_ICON_R3, UI_ICON_NONE}, i18n_text(I18N_HINT_FAVORITE)},
                      {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_HINT_BACK)}};
    finish(c, in, hints, (unsigned)(sizeof(hints) / sizeof(hints[0])));
}

/* ---------- Game details ---------- */
static void info_block(UiCanvas *c, float x, float y, const char *label, const char *value, uint32_t color)
{
    (void)ui_text(c, UI_FONT_SMALL, label, x, y, c->colors->muted);
    /* Long values switch to the small role before they are shortened. */
    int role = ui_text_measure(c, UI_FONT_BODY, value) > 300.0f ? UI_FONT_SMALL : UI_FONT_BODY;
    (void)ui_text_fit(c, role, value, x, y + 46, 300, color);
}
static void draw_menu_rows(UiCanvas *c, const UiFrameInput *in, float x, float y, float w, float bottom, float pitch, unsigned focus, int active)
{
    const AppShell *s = in->shell;
    /* Rows that fit on the screen; a longer menu (L2 "DLC", up to APP_MENU_MAX rows) scrolls with the focus. Menus that fit
     * draw exactly as before. */
    unsigned count = s->item_count < APP_MENU_MAX ? s->item_count : APP_MENU_MAX;
    unsigned fit = y < bottom ? (unsigned)((bottom - y) / pitch) : 1u, first = 0;
    if (!fit) fit = 1;
    if (count > fit && focus < count) { first = focus > fit / 2 ? focus - fit / 2 : 0; if (first + fit > count) first = count - fit; }
    /* The focused row is drawn last: its focus ring reaches past the row, and the next row drawn over it would hide the
     * ring's bottom edge. */
    unsigned last = count < first + fit ? count : first + fit, hot = active && focus >= first && focus < last ? focus : last;
    for (unsigned n = first; n <= last; ++n) {
        unsigned i = n < last ? n : hot;
        if (i >= last || (n < last && i == hot)) continue;
        char value[64];
        const char *label = app_shell_item_label(s, in->model, i, value, sizeof(value));
        ui_button(c, dl_make_rect(x, y + (float)(i - first) * pitch, w, 62), label, value, i == hot, s->items[i].enabled);
    }
    if (bottom == UI_HINT_BAR_Y && count > fit) {
        float track = (float)(fit - 1) * pitch + 62, thumb = track * (float)fit / (float)count;
        rec(c, dl_rounded_rect(c->dl, dl_make_rect(x + w + 12, y, 6, track), 3, dl_rgb(c->colors->panel)));
        rec(c, dl_rounded_rect(c->dl, dl_make_rect(x + w + 12, y + (track - thumb) * (float)first / (float)(count - fit), 6, thumb), 3,
                              dl_rgb(c->colors->muted)));
    }
}
/* Texts of the details tabs (docs/GAME_DESCRIPTIONS.md section 5), in one place for the later translation catalogue. */
enum { DESC_TAB_INFO, DESC_TAB_TEXT, DESC_LOADING, DESC_MISSING, DESC_ERROR, DESC_ERROR_BODY, DESC_MISSING_BODY, DESC_HINT_SCROLL,
       DESC_HINT_PAGE, DESC_HINT_RETRY, DESC_INLINE_ERROR, DESC_TEXT_COUNT };
static const unsigned desc_keys[DESC_TEXT_COUNT] = {
    I18N_DETAILS_TAB_INFO, I18N_DETAILS_TAB_DESCRIPTION, I18N_DETAILS_DESC_LOADING, I18N_DETAILS_DESC_MISSING, I18N_DETAILS_DESC_ERROR,
    I18N_DETAILS_DESC_ERROR_BODY, I18N_DETAILS_DESC_MISSING_BODY, I18N_HINT_SCROLL, I18N_HINT_PAGE, I18N_HINT_TRY_AGAIN, I18N_DETAILS_DESC_ERROR};
#define desc_texts(i) i18n_text(desc_keys[i])
#define DESC_LINE_HEIGHT 46.0f
/* L1 "Informacje" · "Opis" R1, right-aligned on the platform row; the active tab underlined. */
static void desc_tabs(UiCanvas *c, int open)
{
    float right = 1800.0f, y = 210.0f, gap = 34.0f;
    float w1 = ui_text_measure(c, UI_FONT_SMALL, desc_texts(DESC_TAB_INFO)), w2 = ui_text_measure(c, UI_FONT_SMALL, desc_texts(DESC_TAB_TEXT));
    float r1 = ui_icon_width(UI_ICON_R1, 36), l1 = ui_icon_width(UI_ICON_L1, 36);
    float x2 = right - r1 - 14 - w2, x1 = x2 - gap - w1, xl = x1 - 14 - l1;
    rec(c, ui_icon_draw(c->dl, c->colors, UI_ICON_L1, xl, y - 28, 36, UI_ICON_STYLE_MONO));
    rec(c, ui_icon_draw(c->dl, c->colors, UI_ICON_R1, right - r1, y - 28, 36, UI_ICON_STYLE_MONO));
    (void)ui_text(c, UI_FONT_SMALL, desc_texts(DESC_TAB_INFO), x1, y, open ? c->colors->muted : c->colors->text);
    (void)ui_text(c, UI_FONT_SMALL, desc_texts(DESC_TAB_TEXT), x2, y, open ? c->colors->text : c->colors->muted);
    rec(c, dl_rounded_rect(c->dl, dl_make_rect(open ? x2 : x1, y + 10, open ? w2 : w1, 4), 2, dl_rgb(c->colors->accent)));
}
/* The tab "Opis": the full description in a scrolling panel (AppShell.desc_moves, clamped here), or its state. 1 when the
 * text is longer than the panel. */
static int desc_panel(UiViewState *v, UiCanvas *c, const UiFrameInput *in, uint32_t appid)
{
    const UiGameDetail *d = &in->model->detail;
    const AppShell *s = in->shell;
    DlRect r = dl_make_rect(580, 372, 1240, 568);
    ui_panel(c, r, UI_RADIUS_LARGE, c->colors->overlay, 1.0f);   /* opaque: the facts of "Informacje" stay underneath */
    int state = d->game.appid == appid ? d->full_state : UI_DESC_LOADING;
    if (state != UI_DESC_READY || !d->full_description[0]) {
        DlRect m = dl_make_rect(r.x + 40, r.y + 40, r.w - 80, r.h - 80);
        if (state == UI_DESC_ERROR) ui_message(c, m, desc_texts(DESC_ERROR), desc_texts(DESC_ERROR_BODY), 0);
        else if (state == UI_DESC_MISSING || state == UI_DESC_READY) ui_message(c, m, desc_texts(DESC_MISSING), desc_texts(DESC_MISSING_BODY), 0);
        else ui_message(c, m, desc_texts(DESC_LOADING), NULL, 0);
        return 0;
    }
    float x = r.x + 40, width = r.w - 104, first = r.y + 64;
    if (v->desc_appid != appid || v->desc_revision != d->full_revision || !v->desc_lines) {
        if (v->desc_appid != appid) v->desc_top = 0;
        v->desc_lines = ui_text_layout(c, UI_FONT_BODY, d->full_description, width, v->desc_line, UI_DESC_LINES_MAX);
        v->desc_appid = appid; v->desc_revision = d->full_revision;
    }
    if (v->desc_epoch != s->desc_epoch) { v->desc_epoch = s->desc_epoch; v->desc_top = 0; v->desc_applied = 0; }   /* opened: moves count from 0 */
    int visible = (int)((r.y + r.h - 28 - first) / DESC_LINE_HEIGHT) + 1, lines = (int)v->desc_lines;
    int max_top = lines > visible ? lines - visible : 0, top = v->desc_top + (s->desc_moves - v->desc_applied);
    v->desc_applied = s->desc_moves;
    v->desc_top = top < 0 ? 0 : top > max_top ? max_top : top;
    rec(c, dl_push_clip(c->dl, dl_make_rect(r.x, r.y + 12, r.w, r.h - 24)));
    for (int i = 0; i < visible && v->desc_top + i < lines; ++i)
        ui_text_line(c, UI_FONT_BODY, d->full_description, v->desc_line, (unsigned)(v->desc_top + i), x, first + DESC_LINE_HEIGHT * (float)i, width, c->colors->text);
    dl_pop_clip(c->dl);
    if (max_top > 0) {   /* scroll bar: track and the visible part */
        float track = r.h - 64, ty = r.y + 32, tx = r.x + r.w - 30;
        float h = track * (float)visible / (float)lines, at = ty + (track - h) * (float)v->desc_top / (float)max_top;
        rec(c, dl_rounded_rect(c->dl, dl_make_rect(tx, ty, 6, track), 3, dl_rgb(c->colors->divider)));
        rec(c, dl_rounded_rect(c->dl, dl_make_rect(tx, at, 6, h < 24 ? 24 : h), 3, dl_rgb(c->colors->accent)));
    }
    return max_top > 0;
}
static void draw_game(UiViewState *v, UiCanvas *c, const UiFrameInput *in)
{
    const Navigation *n = in->nav;
    const UiModel *m = in->model;
    const UiGameDetail *d = &m->detail;
    int overlay = n->view != NAV_GAME;
    uint32_t appid = in->shell->game_appid;
    uint32_t texture = 0;
    /* Library hero (960x310, half size) behind the top of the screen, fading into the background. */
    if (in->cover_large && appid && in->cover_large(in->cover_context, appid, COVER_KIND_HERO, &texture) == COVER_READY && texture)
        rec(c, dl_image_gradient(c->dl, texture, dl_make_rect(0, 0, DL_VIRTUAL_WIDTH, DL_VIRTUAL_WIDTH * (float)COVER_HERO_HEIGHT / (float)COVER_HERO_WIDTH),
                                 dl_make_rect(0, 0, 1, 1), dl_rgba(0xffffff, 0.28f), dl_rgba(0xffffff, 0.0f), 0));
    top_bar(c, in, i18n_text(I18N_DETAILS_TITLE));
    int state = cover_best(in, appid, COVER_KIND_DETAIL, &texture);
    ui_cover(c, dl_make_rect(UI_MARGIN_X, 196, UI_COVER_DETAIL_W, UI_COVER_DETAIL_H), texture, state, d->game.name, UI_RADIUS_LARGE);
    if (d->game.appid != appid) { ui_message(c, dl_make_rect(600, 196, 1200, 630), i18n_text(I18N_UI_LOADING), NULL, 1); }
    else {
        const UiGame *g = &d->game;
        /* Item 66: platform of the game (logo + name) above its title. */
        unsigned provider = GAME_ID_PROVIDER(g->appid);
        if (provider < PROVIDER_COUNT) {
            rec(c, ui_provider_logo(c->dl, c->colors, provider, 600, 186, UI_PROVIDER_LOGO_DETAIL, UI_ICON_STYLE_MONO));
            (void)ui_text(c, UI_FONT_SMALL, ui_provider_label(provider), 600 + UI_PROVIDER_LOGO_DETAIL + 10, 210, c->colors->muted);
        }
        if (g->family || g->no_access)
            (void)ui_text_fit(c, UI_FONT_SMALL, i18n_text(g->no_access ? I18N_FAMILY_REMOVED : I18N_FAMILY_DETAIL), 800, 210, 620,
                              g->no_access ? c->colors->warning : c->colors->accent);
        (void)ui_text_wrap(c, UI_FONT_POLISH, g->name[0] ? g->name : i18n_text(I18N_UI_UNTITLED), 600, 272, 1200, 2, 74, c->colors->text);
        if (g->favorite) rec(c, dl_star(c->dl, 1790, 236, 16, dl_rgb(c->colors->warning), 0));
        char time[PLAYTIME_TEXT_BYTES], files[160], size[32], line[96], date[32];
        (void)playtime_display_format(g->has_playtime ? 1 : 0, g->playtime_minutes, time);
        /* Four rows of facts (90 px apart), then the dates, the warning line and the description (docs/GAME_DESCRIPTIONS.md). */
        info_block(c, 600, 410, i18n_text(I18N_DETAILS_LABEL_PLAYTIME), time, c->colors->text);
        info_block(c, 920, 410, i18n_text(I18N_DETAILS_LABEL_TYPE), type_text(g->app_type), c->colors->text);
        const char *where = "";
        for (uint32_t i = 0; i < m->target_count && i < UI_TARGET_MAX; ++i) if (m->targets[i].id == d->target_id) where = m->targets[i].label;
        if (g->install == UI_INSTALL_DOWNLOADING && g->progress <= 100) I18N_FORMAT(files, sizeof(files), I18N_UI_DOWNLOADING, I18N_ARG_UINT("percent", g->progress));
        else if (d->target_id && *where)
            I18N_FORMAT(files, sizeof(files), I18N_DETAILS_FILES_WHERE, I18N_ARG_STR("state", install_text(g->install)), I18N_ARG_STR("drive", where));
        else snprintf(files, sizeof(files), "%s", install_text(g->install));
        info_block(c, 600, 500, i18n_text(I18N_DETAILS_LABEL_FILES), files, install_color(c, g->install));
        if (d->size_on_disk) ui_format_bytes(d->size_on_disk, size);
        else if (d->required_bytes) ui_format_bytes(d->required_bytes, size);
        else snprintf(size, sizeof(size), "%s", i18n_text(d->size_pending ? I18N_DETAILS_SIZE_CHECKING : d->size_unknown ? I18N_DETAILS_SIZE_UNKNOWN : I18N_DETAILS_SIZE_NO_DATA));
        info_block(c, 920, 500, i18n_text(d->size_on_disk ? I18N_DETAILS_LABEL_ON_DISK : I18N_DETAILS_LABEL_INSTALL_SIZE), size, c->colors->text);
        info_block(c, 600, 590, i18n_text(I18N_DETAILS_LABEL_COMPAT), d->has_profile ? compat_text(d->compat) : compat_text(0),
                   d->compat == 1 ? c->colors->success : d->compat == 3 ? c->colors->danger : d->compat == 2 ? c->colors->warning : c->colors->text);
        info_block(c, 920, 590, i18n_text(I18N_DETAILS_LABEL_DRM), drm_text(d->has_profile ? d->drm : 0), c->colors->text);
        /* A running sync of this game first; else an upload left from an earlier session, else the profile's switch. */
        const char *cloud = d->cloud == 4 || d->cloud == 2 ? cloud_text(d->cloud) : d->cloud_pending ? i18n_text(I18N_STATE_CLOUD_PENDING) :
                            d->cloud_off ? i18n_text(I18N_STATE_CLOUD_OFF) : cloud_text(d->cloud);
        if (provider == PROVIDER_LOCAL) info_block(c, 600, 680, i18n_text(I18N_DETAILS_LABEL_CLOUD), i18n_text(I18N_STATE_CLOUD_LOCAL), c->colors->muted);   /* local games: no Cloud */
        else info_block(c, 600, 680, ui_cloud_name(GAME_ID(provider, 1)), cloud,
                        d->cloud == 2 || (d->cloud_pending && d->cloud != 4) ? c->colors->warning : c->colors->text);
        char controls[64];
        if (d->input_auto) I18N_FORMAT(controls, sizeof(controls), I18N_STATE_INPUT_AUTO, I18N_ARG_STR("mode", input_text(d->has_profile ? d->input_mode : 0)));
        else snprintf(controls, sizeof(controls), "%s", input_text(d->has_profile ? d->input_mode : 0));
        info_block(c, 920, 680, i18n_text(I18N_DETAILS_LABEL_CONTROLS), controls, c->colors->text);
        float y = 778;
        if (d->last_played && !game_details_date(d->last_played, date)) I18N_FORMAT(line, sizeof(line), I18N_DETAILS_LAST_PLAYED, I18N_ARG_STR("date", date));
        else snprintf(line, sizeof(line), "%s", i18n_text(I18N_DETAILS_NEVER_PLAYED));
        (void)ui_text_fit(c, UI_FONT_SMALL, line, 600, y, 620, c->colors->muted); y += 36;
        /* Night 2026-11-15 P1 (docs/SESSION_REASON.md): what probably went wrong in the last session. */
        if (d->last_code) { char why[192]; if (last_session_text(d, why, sizeof(why))) { (void)ui_text_fit(c, UI_FONT_SMALL, why, 600, y, 620, c->colors->warning); y += 36; } }
        if (d->has_sync && !game_details_date(d->synchronized_at, date)) {
            I18N_FORMAT(line, sizeof(line), d->cached ? I18N_DETAILS_SYNCED_CACHED : I18N_DETAILS_SYNCED, I18N_ARG_STR("date", date));
            (void)ui_text_fit(c, UI_FONT_SMALL, line, 600, y, 620, c->colors->muted); y += 36;
        }
        /* A local game's data source (docs/LOCAL_GAMES.md section 11): never the AppID itself on this line. */
        if (provider == PROVIDER_LOCAL && (d->local_match || d->local_renamed)) {
            static const unsigned source[] = {I18N_KEY_COUNT, I18N_DETAILS_LOCAL_APPID_FILE, I18N_DETAILS_LOCAL_AUTO, I18N_DETAILS_LOCAL_CHOSEN};
            snprintf(line, sizeof(line), "%s%s%s", d->local_match >= 1 && d->local_match < 4 ? i18n_text(source[d->local_match]) : "",
                     d->local_match && d->local_renamed ? " · " : "", d->local_renamed ? i18n_text(I18N_DETAILS_LOCAL_RENAMED) : "");
            (void)ui_text_fit(c, UI_FONT_SMALL, line, 600, y, 620, c->colors->muted); y += 36;
        }
        const char *warning = NULL; uint32_t warning_color = c->colors->warning;
        /* An installed game of a signed-out platform (its kept title): launching asks to sign in first. */
        int sign_in = app_shell_sign_in_needed(in->network, m, g->appid);
        if (sign_in >= 0 && (g->install == UI_INSTALL_INSTALLED || g->install == UI_INSTALL_UPDATE))
            warning = i18n_text(sign_in == PROVIDER_EPIC ? I18N_DETAILS_WARN_SIGN_IN_EPIC :
                                sign_in == PROVIDER_GOG ? I18N_DETAILS_WARN_SIGN_IN_GOG : I18N_DETAILS_WARN_SIGN_IN_STEAM);
        /* A local game left out of the install table (UI_INSTALLED_MAX shared with the other platforms' installs). */
        else if (provider == PROVIDER_LOCAL && g->install == UI_INSTALL_NONE && m->local.overflow)
            warning = i18n_text(I18N_DETAILS_WARN_LOCAL_LIMIT);
        else if (d->branch_missing) warning = i18n_text(I18N_BRANCH_MISSING);
        else if (d->unsupported)   /* Epic game of a publisher's launcher (DESIGN_H 0a.3); GOG game without Windows (GOG_DESIGN 2.2) */
            warning = i18n_text(d->unsupported == 2 ? I18N_DETAILS_WARN_NO_WINDOWS : I18N_DETAILS_WARN_PUBLISHER);
        /* Installed GOG game built on the Galaxy SDK: starts without the Galaxy service (GOG_DESIGN 4.3). */
        else if (d->galaxy) warning = i18n_text(I18N_DETAILS_WARN_GALAXY);
        else if (d->cloud_pending && d->cloud != 4) warning = i18n_text(I18N_DETAILS_WARN_CLOUD_PENDING);
        /* Installed Epic game built on Epic Online Services (EOS SDK, bootstrapper, Easy Anti-Cheat): DESIGN_H 0a.6. */
        else if (d->eos) warning = i18n_text(d->eos == 2 ? I18N_DETAILS_WARN_EOS_EAC : I18N_DETAILS_WARN_EOS);
        /* Home tile (docs/GAME_TILES.md): the state the worker found, once asked. */
        else if (d->tile > UI_TILE_CHECKING) {
            warning = app_shell_tile_line(d->tile);
            if (d->tile != UI_TILE_COLLISION && d->tile != UI_TILE_LEFTOVER) warning_color = c->colors->muted;
        }
        if (warning) { (void)ui_text_fit(c, UI_FONT_SMALL, warning, 600, y, 620, warning_color); y += 36; }
        /* Description: the lines left above the hint bar; LOADING never spins (the worker always ends in READY/MISSING). */
        y += 8;
        int lines = (int)((944.0f - y) / 34.0f) + 1;
        if (lines > 0 && d->desc_state == UI_DESC_READY)
            (void)ui_text_wrap(c, UI_FONT_SMALL, d->description, 600, y, 620, lines, 34, c->colors->text);
        else if (lines > 0 && d->desc_state == UI_DESC_LOADING) (void)ui_text(c, UI_FONT_SMALL, desc_texts(DESC_LOADING), 600, y, c->colors->muted);
        else if (lines > 0 && d->desc_state == UI_DESC_MISSING) (void)ui_text(c, UI_FONT_SMALL, desc_texts(DESC_MISSING), 600, y, c->colors->muted);
        else if (lines > 0 && d->desc_state == UI_DESC_ERROR) (void)ui_text(c, UI_FONT_SMALL, desc_texts(DESC_INLINE_ERROR), 600, y, c->colors->muted);
    }
    /* Tabs (2026-10-30): L1/R1 "Informacje" | "Opis"; "Opis" covers the facts and the menu with the whole description. */
    int full = in->shell->desc_open && !overlay, scrollable = 0;
    desc_tabs(c, full);
    if (full) scrollable = desc_panel(v, c, in, appid);
    else draw_menu_rows(c, in, 1250, 380, 550, UI_HINT_BAR_Y, 66, n->view == NAV_GAME ? n->exit_choice : 0, !overlay);
    if (overlay) return;
    int installed = d->game.install == UI_INSTALL_INSTALLED || d->game.install == UI_INSTALL_UPDATE;
    UiHint hints[6];
    unsigned h = 0;
    if (full) {
        hints[h++] = (UiHint){{UI_ICON_L1, UI_ICON_R1}, desc_texts(DESC_TAB_INFO)};
        if (scrollable) {
            hints[h++] = (UiHint){{UI_ICON_DPAD, UI_ICON_NONE}, desc_texts(DESC_HINT_SCROLL)};
            hints[h++] = (UiHint){{UI_ICON_L2, UI_ICON_R2}, desc_texts(DESC_HINT_PAGE)};
        }
        if (d->game.appid == appid && d->full_state == UI_DESC_ERROR) hints[h++] = (UiHint){{UI_ICON_CROSS, UI_ICON_NONE}, desc_texts(DESC_HINT_RETRY)};
        hints[h++] = (UiHint){{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_HINT_BACK)};
        finish(c, in, hints, h);
        return;
    }
    hints[h++] = (UiHint){{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_HINT_SELECT)};
    if (installed) hints[h++] = (UiHint){{UI_ICON_SQUARE, UI_ICON_NONE}, i18n_text(I18N_HINT_MANAGE)};
    hints[h++] = (UiHint){{UI_ICON_L1, UI_ICON_R1}, desc_texts(DESC_TAB_TEXT)};
    hints[h++] = (UiHint){{UI_ICON_R3, UI_ICON_NONE}, i18n_text(I18N_HINT_FAVORITE)};
    hints[h++] = (UiHint){{UI_ICON_OPTIONS, UI_ICON_NONE}, i18n_text(I18N_HINT_MENU)};
    hints[h++] = (UiHint){{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_HINT_BACK)};
    finish(c, in, hints, h);
}

/* ---------- Downloads ---------- */
static void draw_downloads(UiViewState *v, UiCanvas *c, const UiFrameInput *in)
{
    const Navigation *n = in->nav;
    const UiModel *m = in->model;
    int overlay = n->view != NAV_DOWNLOADS;
    top_bar(c, in, NULL);
    (void)ui_text(c, UI_FONT_POLISH, i18n_text(I18N_START_TILE_DOWNLOADS), UI_MARGIN_X, 230, c->colors->text);
    unsigned head = m->updates_feature == UI_FEATURE_READY;
    if (head) ui_button(c, dl_make_rect(UI_MARGIN_X, 262, DL_VIRTUAL_WIDTH - 2 * UI_MARGIN_X, 58),
                        i18n_text(I18N_UPDATES_TITLE), NULL, !overlay && !n->exit_choice, 1);
    DlRect area = dl_make_rect(UI_MARGIN_X, 270 + head * 66, DL_VIRTUAL_WIDTH - 2 * UI_MARGIN_X, 640 - head * 66);
    unsigned count = m->download_count < UI_DOWNLOAD_MAX ? m->download_count : UI_DOWNLOAD_MAX;
    unsigned focus = overlay && n->depth ? n->history[n->depth - 1].focus : n->exit_choice;
    focus = focus >= head ? focus - head : count;
    if (m->downloads_feature != UI_FEATURE_READY)
        ui_message(c, area, i18n_text(I18N_DOWNLOADS_UNAVAILABLE), i18n_text(I18N_DOWNLOADS_UNAVAILABLE_BODY), 0);
    else if (!count) ui_message(c, area, i18n_text(I18N_DOWNLOADS_EMPTY), i18n_text(I18N_LIBRARY_INSTALL_HINT), 0);
    else {
        float scroll = ui_anim_step(&v->list, in->now, &c->animating);
        rec(c, dl_push_clip(c->dl, area));
        for (unsigned i = 0; i < count; ++i) {
            const UiDownload *d = &m->downloads[i];
            float y = area.y + ((float)i - scroll) * 126.0f;
            if (y > area.y + area.h || y + 112 < area.y) continue;
            DlRect r = dl_make_rect(area.x + 12, y + 6, area.w - 24, 108);
            int focused = !overlay && i == focus;
            if (focused) ui_focus_ring(c, r, UI_RADIUS_MEDIUM);
            rec(c, dl_rounded_rect(c->dl, r, UI_RADIUS_MEDIUM, dl_rgb(focused ? c->colors->selected : c->colors->panel)));
            (void)ui_text_fit(c, UI_FONT_BODY, d->name[0] ? d->name : i18n_text(I18N_UI_UNTITLED), r.x + 28, r.y + 46, 900, c->colors->text);
            const char *status = d->hint[0] && d->error ? d->hint : d->status[0] ? d->status : install_text(d->state);
            /* WP-J2: the drive of the operation (destination of a move) after the state */
            char with_target[280];
            const char *where = "";
            for (uint32_t t = 0; d->target_id && t < m->target_count && t < UI_TARGET_MAX; ++t)
                if (m->targets[t].id == d->target_id) where = m->targets[t].label;
            if (!d->error && d->hint[0]) {   /* a note (skipped depots) after the state */
                snprintf(with_target, sizeof(with_target), "%s · %s", status, d->hint); status = with_target;
            } else if (!d->hint[0] && *where) { snprintf(with_target, sizeof(with_target), "%s · %s", status, where); status = with_target; }
            char right[96], done[32], total[32], rate[32], eta[32];
            if (d->bytes_total) {
                ui_format_bytes(d->bytes_done, done);
                ui_format_bytes(d->bytes_total, total);
                I18N_FORMAT(right, sizeof(right), I18N_DOWNLOADS_BYTES, I18N_ARG_STR("done", done), I18N_ARG_STR("total", total));
            } else snprintf(right, sizeof(right), "%s", d->progress <= 100 ? "" : i18n_text(I18N_DETAILS_SIZE_UNKNOWN));
            (void)ui_text_aligned(c, UI_FONT_SMALL, right, r.x + r.w - 28, r.y + 46, UI_ALIGN_RIGHT, c->colors->text);
            if ((d->state == UI_INSTALL_DOWNLOADING || d->local) && !d->stopping) {   /* local phases: speed and time of that phase */
                ui_format_rate(d->rate, rate);
                ui_format_duration(d->eta_seconds == UI_UNKNOWN ? UINT32_MAX : d->eta_seconds, eta);
                I18N_FORMAT(right, sizeof(right), I18N_DOWNLOADS_RATE_ETA, I18N_ARG_STR("rate", rate), I18N_ARG_STR("eta", eta));
            } else if (d->retry_seconds) I18N_FORMAT(right, sizeof(right), I18N_DOWNLOADS_RETRY_IN, I18N_ARG_UINT("seconds", d->retry_seconds));
            else right[0] = 0;
            float right_w = ui_text_aligned(c, UI_FONT_SMALL, right, r.x + r.w - 28, r.y + 84, UI_ALIGN_RIGHT, c->colors->muted);
            /* the state line uses the row up to the speed/retry text (an error with its advice is long, also in English) */
            float status_w = r.w - 56 - (right_w > 0 ? right_w + 40 : 0);
            (void)ui_text_fit(c, UI_FONT_SMALL, status, r.x + 28, r.y + 84, status_w > 900 ? status_w : 900, d->error ? c->colors->warning : c->colors->muted);
            if (d->state == UI_INSTALL_DOWNLOADING || d->state == UI_INSTALL_PAUSED || d->state == UI_INSTALL_VERIFYING)
                ui_progress(c, dl_make_rect(r.x + 28, r.y + r.h - 14, r.w - 56, 6),
                            d->progress <= 100 ? (float)d->progress / 100.0f : -1.0f,
                            d->state == UI_INSTALL_PAUSED ? c->colors->warning : c->colors->accent);
        }
        dl_pop_clip(c->dl);
    }
    if (overlay) return;
    UiHint hints[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_HINT_DETAILS)},
                      {{UI_ICON_SQUARE, UI_ICON_NONE}, focus < count ? ui_download_square_hint(&m->downloads[focus]) : i18n_text(I18N_HINT_PAUSE)},
                      {{UI_ICON_TRIANGLE, UI_ICON_NONE}, i18n_text(I18N_HINT_CANCEL)}, {{UI_ICON_OPTIONS, UI_ICON_NONE}, i18n_text(I18N_HINT_MENU)},
                      {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_HINT_BACK)}};
    if (head && focus == count) {
        hints[0].label = i18n_text(I18N_HINT_SELECT); hints[1] = hints[3]; hints[2] = hints[4];
        finish(c, in, hints, 3);
    } else if (count) finish(c, in, hints, 5);
    else finish(c, in, hints + 3, 2); /* only Menu and Back make sense */
}

static void draw_updates(UiCanvas *c, const UiFrameInput *in, int overlay)
{
    const UiModel *m = in->model;
    unsigned focus = ui_scr_focus(in, NAV_UPDATES), count = m->updates.count + UI_UPDATES_ACTIONS;
    unsigned first = ui_updates_first(count, focus);
    top_bar(c, in, NULL);
    (void)ui_text(c, UI_FONT_POLISH, i18n_text(I18N_UPDATES_TITLE), UI_MARGIN_X, 230, c->colors->text);
    unsigned status = m->updates.waiting ? I18N_UPDATES_WAITING : m->updates.checking ? I18N_UPDATES_CHECKING : !m->updates.ready ? I18N_UPDATES_OFFLINE :
                      m->updates.failed ? I18N_UPDATES_INCOMPLETE : !m->updates.count ? I18N_UPDATES_EMPTY : I18N_KEY_COUNT;
    if (status != I18N_KEY_COUNT)
        (void)ui_text_fit(c, UI_FONT_SMALL, i18n_text(status), UI_MARGIN_X, 284, 1650, c->colors->muted);
    if (m->updates.count) {
        (void)ui_text_aligned(c, UI_FONT_SMALL, i18n_text(I18N_UPDATES_DOWNLOAD), 1480, 332, UI_ALIGN_RIGHT, c->colors->muted);
        (void)ui_text_aligned(c, UI_FONT_SMALL, i18n_text(I18N_UPDATES_DISK), 1800, 332, UI_ALIGN_RIGHT, c->colors->muted);
    }
    for (unsigned row = first; row < count && row < first + UI_UPDATES_ROWS; ++row) {
        DlRect r = dl_make_rect(UI_MARGIN_X, 350 + (float)(row - first) * 80, 1720, 67);
        int focused = !overlay && row == focus;
        if (row < UI_UPDATES_ACTIONS) {
            unsigned key = row == 0 ? (m->updates.checking ? I18N_UPDATES_CANCEL : I18N_UPDATES_CHECK) :
                           row == 1 ? I18N_UPDATES_SELECTED : I18N_UPDATES_ALL;
            ui_button(c, r, i18n_text(key), NULL, focused, app_shell_updates_enabled(m,row));
            continue;
        }
        const GameUpdate *g = &m->updates.games[row - UI_UPDATES_ACTIONS];
        if (focused) ui_focus_ring(c,r,UI_RADIUS_MEDIUM);
        rec(c, dl_rounded_rect(c->dl,r,UI_RADIUS_MEDIUM,dl_rgb(focused?c->colors->selected:c->colors->panel)));
        DlRect check = dl_make_rect(r.x+25,r.y+20,26,26);
        rec(c, dl_rounded_rect(c->dl,check,5,dl_rgb(g->selected?c->colors->accent:c->colors->muted)));
        if (g->selected) {
            rec(c, dl_capsule(c->dl,check.x+6,check.y+13,check.x+11,check.y+18,3,dl_rgb(c->colors->panel)));
            rec(c, dl_capsule(c->dl,check.x+11,check.y+18,check.x+20,check.y+7,3,dl_rgb(c->colors->panel)));
        } else rec(c, dl_rounded_rect(c->dl,dl_make_rect(check.x+3,check.y+3,20,20),3,dl_rgb(c->colors->panel)));
        unsigned slot = row >= m->updates_first ? row - m->updates_first : UI_UPDATES_ROWS;
        const char *name = slot < UI_UPDATES_ROWS ? m->update_names[slot] : "";
        (void)ui_text_fit(c, UI_FONT_BODY, *name ? name : i18n_text(I18N_UI_UNTITLED), r.x+72, r.y+46, 825, c->colors->text);
        (void)ui_text_fit(c, UI_FONT_SMALL, ui_provider_label(GAME_ID_PROVIDER(g->appid)), 1035, r.y+46, 220, c->colors->muted);
        char download[32], disk[48], size[32];
        const char *unknown = i18n_text(I18N_UPDATES_UNKNOWN);
        if (g->download_known) ui_format_bytes(g->download,download);
        if (g->disk_known) {
            uint64_t delta = g->disk_delta < 0 ? 0u-(uint64_t)g->disk_delta : (uint64_t)g->disk_delta;
            ui_format_bytes(delta,size);
            if (delta) I18N_FORMAT(disk,sizeof(disk),g->disk_delta<0?I18N_UPDATES_SHRINK:I18N_UPDATES_GROW,I18N_ARG_STR("size",size));
            else snprintf(disk,sizeof(disk),"%s",size);
        }
        (void)ui_text_aligned(c, UI_FONT_SMALL, g->download_known?download:unknown, 1480, r.y+46, UI_ALIGN_RIGHT, c->colors->text);
        (void)ui_text_aligned(c, UI_FONT_SMALL, g->disk_known?disk:unknown, 1800, r.y+46, UI_ALIGN_RIGHT, c->colors->text);
    }
    if (!overlay) {
        UiHint hints[] = {{{UI_ICON_CROSS, UI_ICON_NONE},i18n_text(I18N_HINT_SELECT)},
                          {{UI_ICON_CIRCLE, UI_ICON_NONE},i18n_text(I18N_HINT_BACK)}};
        finish(c,in,hints,2);
    }
}

const char *ui_download_local_text(int local)
{
    static const unsigned t[UI_LOCAL_COUNT] = {I18N_KEY_COUNT, I18N_DOWNLOADS_PHASE_COPY, I18N_DOWNLOADS_PHASE_VALIDATE, I18N_DOWNLOADS_PHASE_COMMIT,
                                               I18N_DOWNLOADS_PHASE_CHECK, I18N_DOWNLOADS_PHASE_MOVE};
    return local > 0 && local < UI_LOCAL_COUNT ? i18n_text(t[local]) : "";
}
const char *ui_download_square_hint(const UiDownload *d)
{
    if (!d) return "";
    return i18n_text(d->state == UI_INSTALL_PAUSED ? I18N_HINT_RESUME : d->state == UI_INSTALL_UNKNOWN ? I18N_HINT_RETRY : I18N_HINT_PAUSE);
}
void ui_cancel_texts(int op, const char **title, const char **body, const char **button)
{
    unsigned t, x, k;
    switch (op) {
    case 2: t = I18N_CANCEL_UPDATE_TITLE; x = I18N_CANCEL_UPDATE_BODY; k = I18N_CANCEL_UPDATE_BUTTON; break;
    case 3: t = I18N_CANCEL_VERIFY_TITLE; x = I18N_CANCEL_VERIFY_BODY; k = I18N_CANCEL_VERIFY_BUTTON; break;
    case 4: t = I18N_CANCEL_UNINSTALL_TITLE; x = I18N_CANCEL_UNINSTALL_BODY; k = I18N_CANCEL_UNINSTALL_BUTTON; break;
    case 5: case 7: t = I18N_CANCEL_MOVE_TITLE; x = I18N_CANCEL_MOVE_BODY; k = I18N_CANCEL_MOVE_BUTTON; break;
    case 6: t = I18N_CANCEL_COPY_TITLE; x = I18N_CANCEL_COPY_BODY; k = I18N_CANCEL_COPY_BUTTON; break;
    case 8: t = I18N_CANCEL_REMOVE_TITLE; x = I18N_CANCEL_UNINSTALL_BODY; k = I18N_CANCEL_REMOVE_BUTTON; break;
    default: t = I18N_CANCEL_DOWNLOAD_TITLE; x = I18N_CANCEL_DOWNLOAD_BODY; k = I18N_CANCEL_DOWNLOAD_BUTTON; break;
    }
    if (title) *title = i18n_text(t);
    if (body) *body = i18n_text(x);
    if (button) *button = i18n_text(k);
}

/* ---------- overlays ---------- */
static void draw_install(UiCanvas *c, const UiFrameInput *in)
{
    const UiModel *m = in->model;
    const AppShell *s = in->shell;
    const UiGameDetail *d = &m->detail;
    ui_scrim(c, UI_ALPHA_SCRIM);
    unsigned rows = m->target_count < UI_TARGET_MAX ? m->target_count : UI_TARGET_MAX;
    const UiDataAccess *access = &m->system.data_access;
    unsigned limit = access->stage ? 5 : 6;
    float warning = access->stage ? 116 : 0;
    float visible = (float)(rows ? (rows < limit ? rows : limit) : 2);
    float w = 1040, h = 236 + warning + visible * 100.0f, x = 0.5f * (DL_VIRTUAL_WIDTH - w), y = 0.5f * (940 - h) + 40;
    ui_panel(c, dl_make_rect(x, y, w, h), UI_RADIUS_LARGE, c->colors->overlay, 0.98f);
    (void)ui_text(c, UI_FONT_POLISH, i18n_text(s->offline_pick.id ? I18N_OFFLINE_INSTALL : s->install_move ? I18N_INSTALL_TITLE_MOVE : I18N_INSTALL_TITLE), x + 48, y + 84, c->colors->text);
    (void)ui_text_fit(c, UI_FONT_BODY, s->offline_pick.id ? s->offline_pick.name : d->game.name[0] ? d->game.name : i18n_text(I18N_UI_UNTITLED), x + 48, y + 138, w - 96, c->colors->muted);
    char need[96], size[32];
    /* Offline installer: the game data total from the scan's header pass; unknown stays "size unknown", never zero. */
    int sized = s->offline_pick.id && s->offline_pick.sized;
    uint64_t required = s->offline_pick.id ? (sized ? s->offline_pick.bytes : 0) : s->install_move ? d->size_on_disk : d->required_bytes;
    int zip = sized && s->offline_pick.packed;
    if (zip) {
        char packed[32]; ui_format_bytes(s->offline_pick.packed, packed); ui_format_bytes(required, size);
        I18N_FORMAT(need, sizeof(need), I18N_OFFLINE_ZIP_SIZES, I18N_ARG_STR("packed", packed), I18N_ARG_STR("unpacked", size));
    } else if (required || sized) { ui_format_bytes(required, size); I18N_FORMAT(need, sizeof(need), I18N_INSTALL_NEED, I18N_ARG_STR("size", size)); }
    else if (s->offline_pick.id) snprintf(need, sizeof(need), "%s", i18n_text(I18N_INSTALL_SIZE_UNKNOWN));
    else snprintf(need, sizeof(need), "%s", i18n_text(d->size_pending ? I18N_INSTALL_SIZE_CHECKING :
                  d->size_unknown ? I18N_INSTALL_SIZE_UNKNOWN_STEAM : I18N_INSTALL_SIZE_UNKNOWN));
    (void)ui_text(c, UI_FONT_SMALL, need, x + 48, y + 186, c->colors->muted);
    if (access->stage) {
        char problem[192];
        ui_data_access_text(access, -1, problem, sizeof(problem));
        (void)ui_text_wrap(c, UI_FONT_SMALL, problem, x + 48, y + 230, w - 96, 3, 36, c->colors->warning);
    }
    DlRect list = dl_make_rect(x + 32, y + 212 + warning, w - 64, visible * 100.0f);
    unsigned focus = in->nav->exit_choice;
    if (!m->storage_ready) ui_message(c, list, i18n_text(I18N_INSTALL_CHECKING), NULL, 1);
    else if (!rows) ui_message(c, list, i18n_text(I18N_INSTALL_NO_DRIVES), i18n_text(I18N_INSTALL_NO_DRIVES_BODY), 0);
    else {
        unsigned first = focus >= limit ? focus + 1 - limit : 0;
        for (unsigned i = first; i < rows && i < first + limit; ++i) {
            const UiTarget *t = &m->targets[i];
            DlRect r = dl_make_rect(list.x, list.y + (float)(i - first) * 100.0f + 6, list.w, 88);
            int focused = i == focus, ready = t->status == 0;
            int fits = zip ? ui_target_usable(t) >= offline_zip_space(&s->offline_pick, t->block_size) :
                       !required || t->free_bytes >= required + 64ull * 1024ull * 1024ull;
            if (focused) ui_focus_ring(c, r, UI_RADIUS_MEDIUM);
            rec(c, dl_rounded_rect(c->dl, r, UI_RADIUS_MEDIUM, dl_rgb(focused ? c->colors->selected : c->colors->panel)));
            char label[64], free_text[32], total_text[32], value[96];
            if (t->is_default) I18N_FORMAT(label, sizeof(label), I18N_INSTALL_DRIVE_DEFAULT, I18N_ARG_STR("drive", t->label));
            else snprintf(label, sizeof(label), "%s", t->label);
            (void)ui_text_fit(c, UI_FONT_BODY, label, r.x + 28, r.y + 42, 520, ready ? c->colors->text : c->colors->muted);
            const char *status = t->access_denied ? i18n_text(I18N_STATE_STORAGE_DENIED) :
                                 !ready ? storage_text(t->status) : !fits ? i18n_text(I18N_INSTALL_TOO_SMALL) : s->install_move &&
                                 t->id == d->target_id ? i18n_text(I18N_INSTALL_CURRENT) : storage_text(0);
            (void)ui_text(c, UI_FONT_SMALL, status, r.x + 28, r.y + 76, ready && fits ? c->colors->success : c->colors->warning);
            if (t->total_bytes) {
                ui_format_bytes(zip ? ui_target_usable(t) : t->free_bytes, free_text);
                ui_format_bytes(t->total_bytes, total_text);
                I18N_FORMAT(value, sizeof(value), I18N_INSTALL_FREE, I18N_ARG_STR("free", free_text), I18N_ARG_STR("total", total_text));
                (void)ui_text_aligned(c, UI_FONT_SMALL, value, r.x + r.w - 28, r.y + 42, UI_ALIGN_RIGHT, c->colors->text);
                float used = 1.0f - (float)((double)t->free_bytes / (double)t->total_bytes);
                ui_progress(c, dl_make_rect(r.x + r.w - 328, r.y + 62, 300, 8), used < 0 ? 0 : used,
                            fits ? c->colors->accent : c->colors->warning);
            }
        }
    }
    UiHint hints[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(s->install_move ? I18N_HINT_MOVE : I18N_HINT_INSTALL)},
                      {{UI_ICON_TRIANGLE, UI_ICON_NONE}, i18n_text(I18N_HINT_REFRESH)}, {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_HINT_CANCEL)}};
    finish(c, in, hints, 3);
}
static void draw_context(UiCanvas *c, const UiFrameInput *in)
{
    const AppShell *s = in->shell;
    const UiModel *m = in->model;
    ui_scrim(c, 0.6f);
    if (s->menu_kind == APP_MENU_BRANCH) {
        const SteamBranchView *v = &m->branches;
        unsigned focus = in->nav->exit_choice;
        ui_panel(c, dl_make_rect(886, -40, 1100, DL_VIRTUAL_HEIGHT + 80), UI_RADIUS_LARGE, c->colors->overlay, 0.98f);
        (void)ui_text(c, UI_FONT_POLISH, i18n_text(I18N_BRANCH_TITLE), 948, 120, c->colors->text);
        if (v->appid == s->game_appid && v->state != BRANCH_FAILED && focus < v->list.count && focus < STEAM_BRANCH_MAX) {
            char current[192];
            I18N_FORMAT(current, sizeof(current), I18N_BRANCH_CURRENT, I18N_ARG_STR("name", v->current));
            (void)ui_text_fit(c, UI_FONT_SMALL, current, 948, 170, 870, c->colors->muted);
            if (v->missing) (void)ui_text_fit(c, UI_FONT_SMALL, i18n_text(I18N_BRANCH_MISSING), 948, 210, 870, c->colors->warning);
            const SteamBranch *row = &v->list.rows[focus];
            (void)ui_text_wrap(c, UI_FONT_SMALL, row->description, 948, 256, 870, 4, 36, c->colors->text);
        }
        draw_menu_rows(c, in, 948, 414, 872, UI_HINT_BAR_Y, 74, focus, 1);
        UiHint hints[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_HINT_SELECT)}, {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_HINT_CLOSE)}};
        finish(c, in, hints, 2);
        return;
    }
    if(s->menu_kind==APP_MENU_ONLINE){
        const UiOnline *u=&m->steam_panel;
        ui_panel(c,dl_make_rect(886,-40,1100,DL_VIRTUAL_HEIGHT+80),UI_RADIUS_LARGE,c->colors->overlay,0.98f);
        const char *heading=u->heading?i18n_text(i18n_key_find(u->heading)):i18n_text(I18N_ONLINE_TITLE);
        (void)ui_text_fit(c,UI_FONT_POLISH,heading,948,120,882,c->colors->text);
        float y=166;char text[512];
        if(u->busy){
            if(u->percent)I18N_FORMAT(text,sizeof(text),I18N_ONLINE_PROGRESS,I18N_ARG_UINT("percent",u->percent));
            (void)ui_text(c,UI_FONT_SMALL,u->percent?text:i18n_text(I18N_ONLINE_WORKING),948,y,c->colors->muted);
            y+=52;
        }else if(u->question){
            y+=38*ui_text_wrap(c,UI_FONT_SMALL,i18n_text(i18n_key_find(u->question)),948,y,870,10,38,c->colors->text)+24;
        }else{
            if(u->status)y+=36*ui_text_wrap(c,UI_FONT_SMALL,i18n_text(i18n_key_find(u->status)),948,y,870,4,36,c->colors->text)+12;
            if(u->report){
                I18N_FORMAT(text,sizeof(text),I18N_ONLINE_REPORT,I18N_ARG_UINT("new",u->downloaded),I18N_ARG_UINT("updated",u->updated),
                    I18N_ARG_UINT("kept",u->kept),I18N_ARG_UINT("removed",u->removed),I18N_ARG_UINT("manual",u->manual),
                    I18N_ARG_UINT("skipped",u->skipped),I18N_ARG_UINT("failed",u->failed));
                y+=36*ui_text_wrap(c,UI_FONT_SMALL,text,948,y,870,4,36,c->colors->muted)+12;
            }
            if(u->pages>1){
                I18N_FORMAT(text,sizeof(text),I18N_ONLINE_PAGE,I18N_ARG_UINT("page",u->page),I18N_ARG_UINT("total",u->pages));
                (void)ui_text(c,UI_FONT_SMALL,text,948,y,c->colors->muted);y+=44;
            }
            unsigned focus=in->nav->exit_choice;
            if(focus<u->count&&focus<ONLINE_ROWS&&u->rows[focus].game[0]){
                (void)ui_text_fit(c,UI_FONT_SMALL,u->rows[focus].game,948,y,870,c->colors->muted);y+=44;
            }
        }
        draw_menu_rows(c,in,948,y+10,872,UI_HINT_BAR_Y,74,in->nav->exit_choice,1);
        UiHint hints[]={{{UI_ICON_CROSS,UI_ICON_NONE},i18n_text(I18N_HINT_SELECT)},{{UI_ICON_CIRCLE,UI_ICON_NONE},i18n_text(I18N_HINT_CLOSE)}};
        finish(c,in,hints,2);return;
    }
    DlRect panel = dl_make_rect(1180, -40, 800, DL_VIRTUAL_HEIGHT + 80);
    ui_panel(c, panel, UI_RADIUS_LARGE, c->colors->overlay, 0.98f);
    const char *title = i18n_text(s->menu_kind == APP_MENU_OFFLINE ? I18N_OFFLINE_TITLE : s->menu_kind == APP_MENU_MANAGE ? I18N_MENU_MANAGE : s->menu_kind == APP_MENU_DLC ? I18N_MENU_DLC :
                                  s->menu_kind == APP_MENU_PRESETS ? I18N_MENU_PRESETS : s->menu_kind == APP_MENU_PRESET ? I18N_MENU_PRESET :
                                  s->menu_kind == APP_MENU_PRESET_EXPORT ? I18N_MENU_PRESET_EXPORT : s->menu_kind == APP_MENU_PRESET_IMPORT ? I18N_MENU_PRESET_IMPORT :
                                  s->menu_kind == APP_MENU_RUNTIME ? I18N_RUNTIME_FETCH_ROW : s->menu_kind == APP_MENU_UPDATE ? I18N_APP_UPDATE_ROW :
                                  I18N_MENU_OPTIONS);
    (void)ui_text(c, UI_FONT_POLISH, title, 1240, 150, c->colors->text);
    const char *name = s->game_appid && m->detail.game.appid == s->game_appid ? m->detail.game.name : "";
    /* L3: one preset's menu (and the export of it) names the preset */
    const UiPresets *ps = &m->presets;
    if ((s->menu_kind == APP_MENU_PRESET || (s->menu_kind == APP_MENU_PRESET_EXPORT && s->preset_export)) && ps->appid == s->game_appid &&
        s->preset_index < ps->count && s->preset_index < UI_PRESET_MAX) name = ps->entries[s->preset_index].name;
    float rows_y = 236;
    if (m->system.data_access.stage && (APP_MENU_IS_SYSTEM(s->menu_kind) || s->menu_kind == APP_MENU_PRESET_EXPORT)) {
        char problem[192];
        ui_data_access_text(&m->system.data_access, -1, problem, sizeof(problem));
        rows_y += 36 * ui_text_wrap(c, UI_FONT_SMALL, problem, 1240, 204, 600, 6, 36, c->colors->warning);
    } else if (APP_MENU_IS_SYSTEM(s->menu_kind)) {   /* 2026-12-13: Ustawienia "Runtime" / "Aktualizacja aplikacji": the row's state */
        char state[96];
        if (s->menu_kind == APP_MENU_RUNTIME) app_shell_runtime_text(m, state, sizeof(state)); else app_shell_update_text(m, state, sizeof(state));
        (void)ui_text_fit(c, UI_FONT_SMALL, state, 1240, 196, 600, c->colors->muted);
    } else if (s->game_appid && name[0]) (void)ui_text_fit(c, UI_FONT_SMALL, name, 1240, 196, 600, c->colors->muted);
    else if (!s->game_appid && s->menu_kind != APP_MENU_OFFLINE) (void)ui_text(c, UI_FONT_SMALL, i18n_text(I18N_START_TILE_LIBRARY), 1240, 196, c->colors->muted);
    draw_menu_rows(c, in, 1240, rows_y, 620, 1080, 74, in->nav->exit_choice, 1);
    UiHint hints[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_HINT_SELECT)}, {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_HINT_CLOSE)}};
    finish(c, in, hints, 2);
}
static void draw_main_menu(UiCanvas *c, const UiFrameInput *in)
{
    static const unsigned labels[NAV_MAIN_COUNT] = {I18N_START_TILE_LIBRARY, I18N_START_TILE_DOWNLOADS, I18N_START_TILE_ACCOUNTS,
                                                    I18N_MENU_CONNECTION, I18N_START_TILE_SETTINGS, I18N_MENU_HELP, I18N_MENU_EXIT};
    ui_scrim(c, 0.6f);
    ui_panel(c, dl_make_rect(-40, -40, 700, DL_VIRTUAL_HEIGHT + 80), UI_RADIUS_LARGE, c->colors->overlay, 0.98f);
    rec(c, dl_rect(c->dl, dl_make_rect(UI_MARGIN_X, UI_MARGIN_TOP, 5, 38), dl_rgb(c->colors->accent)));
    (void)ui_text(c, UI_FONT_SMALL, "PS5 PC GAME LAUNCHER", 145, 124, c->colors->text);
    (void)ui_text(c, UI_FONT_POLISH, i18n_text(I18N_MENU_TITLE), UI_MARGIN_X, 220, c->colors->text);
    char value[48] = "";
    for (unsigned i = 0; i < NAV_MAIN_COUNT; ++i) {
        value[0] = 0;
        if (i == NAV_MAIN_ACCOUNT) accounts_line(in->model, value, sizeof(value));
        if (i == NAV_MAIN_DOWNLOADS && in->model->download_count)
            snprintf(value, sizeof(value), "%u", in->model->download_count);
        ui_button(c, dl_make_rect(UI_MARGIN_X - 20, 262 + (float)i * 78.0f, 500, 64), i18n_text(labels[i]), value,
                  in->nav->exit_choice == i, 1);
    }
    UiHint hints[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_HINT_SELECT)}, {{UI_ICON_OPTIONS, UI_ICON_CIRCLE}, i18n_text(I18N_HINT_CLOSE)}};
    finish(c, in, hints, 2);
}
/* Name of the game a dialog is about (details, carousel or queue), "" unknown. */
static const char *confirm_title(const UiModel *m, uint32_t appid)
{
    const char *title = m->detail.game.appid == appid ? m->detail.game.name : "";
    for (uint32_t i = 0; !title[0] && i < m->carousel_count && i < UI_CAROUSEL_MAX; ++i) if (m->carousel[i].appid == appid) title = m->carousel[i].name;
    for (uint32_t i = 0; !title[0] && i < m->download_count && i < UI_DOWNLOAD_MAX; ++i) if (m->downloads[i].appid == appid) title = m->downloads[i].name;
    return title;
}
/* "Odinstaluj…" (Steam/Epic/GOG) and "Usuń grę…" (local): "Nie" / "Usuń grę" (data kept) / "Usuń grę i dane"
 * (docs/GAME_DATA_CLEANUP.md). */
static void draw_remove_confirm(UiCanvas *c, const UiFrameInput *in)
{
    const AppShell *s = in->shell;
    const UiModel *m = in->model;
    int local = s->confirm_kind == APP_CONFIRM_LOCAL_DELETE;
    float w = 1240, h = 470, x = 0.5f * (DL_VIRTUAL_WIDTH - w), y = 240;
    ui_panel(c, dl_make_rect(x, y, w, h), UI_RADIUS_LARGE, c->colors->overlay, 0.98f);
    (void)ui_text(c, UI_FONT_POLISH, i18n_text(local ? I18N_CONFIRM_LOCAL_DELETE : I18N_CONFIRM_UNINSTALL), x + 48, y + 92, c->colors->text);
    const char *title = confirm_title(m, s->confirm_appid);
    if (title[0]) (void)ui_text_fit(c, UI_FONT_BODY, title, x + 48, y + 150, w - 96, c->colors->muted);
    char body[400];
    if (local) snprintf(body, sizeof(body), "%s", i18n_text(I18N_CONFIRM_REMOVE_LOCAL_BODY));
    else I18N_FORMAT(body, sizeof(body), I18N_CONFIRM_REMOVE_BODY, I18N_ARG_STR("cloud", ui_cloud_name(s->confirm_appid)));
    (void)ui_text_wrap(c, UI_FONT_SMALL, body, x + 48, y + 206, w - 96, 3, 38, c->colors->muted);
    static const unsigned labels[APP_CONFIRM_REMOVE_CHOICES] = {I18N_UI_NO, I18N_CONFIRM_DELETE_GAME, I18N_CONFIRM_DELETE_GAME_DATA};
    float gap = 24, bw = (w - 96 - 2 * gap) / 3;
    for (unsigned i = 0; i < APP_CONFIRM_REMOVE_CHOICES; ++i)
        ui_button(c, dl_make_rect(x + 48 + (float)i * (bw + gap), y + h - 100, bw, 64), i18n_text(labels[i]), NULL, in->nav->exit_choice == i, 1);
    UiHint hints[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_HINT_CONFIRM)}, {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_HINT_BACK)}};
    finish(c, in, hints, 2);
}
/* "Wyczyść dane odinstalowanych gier…": the scan result ("N gier, X GB") and the warning about unplugged drives. */
static void draw_data_confirm(UiCanvas *c, const UiFrameInput *in)
{
    const UiDataClean *d = &in->model->data_clean;
    float w = 1240, h = 470, x = 0.5f * (DL_VIRTUAL_WIDTH - w), y = 240;
    ui_panel(c, dl_make_rect(x, y, w, h), UI_RADIUS_LARGE, c->colors->overlay, 0.98f);
    (void)ui_text(c, UI_FONT_POLISH, i18n_text(I18N_CONFIRM_DATA_TITLE), x + 48, y + 92, c->colors->text);
    char line[160], size[32];
    int ready = d->state == UI_DATA_READY && d->games;
    if (d->state == UI_DATA_SCANNING || d->state == UI_DATA_IDLE) snprintf(line, sizeof(line), "%s", i18n_text(I18N_CONFIRM_DATA_SCANNING));
    else if (ready) {
        char amount[64];
        app_shell_size_text(d->bytes, size);
        if (d->at_least) I18N_FORMAT(amount, sizeof(amount), I18N_CONFIRM_DATA_AT_LEAST, I18N_ARG_STR("size", size));
        else snprintf(amount, sizeof(amount), "%s", size);
        I18N_FORMAT(line, sizeof(line), d->more ? I18N_CONFIRM_DATA_FOUND_MORE : I18N_CONFIRM_DATA_FOUND, I18N_ARG_UINT("count", d->games),
                    I18N_ARG_STR("size", amount));
    } else if (d->state == UI_DATA_FAILED)
        snprintf(line, sizeof(line), "%s", i18n_text(d->error == 1 ? I18N_CONFIRM_DATA_LOADING : d->error == 2 ? I18N_CONFIRM_DATA_TOO_MANY :
                                                     I18N_CONFIRM_DATA_FAILED));
    else snprintf(line, sizeof(line), "%s", i18n_text(I18N_CONFIRM_DATA_NONE));
    (void)ui_text_fit(c, UI_FONT_BODY, line, x + 48, y + 150, w - 96, ready ? c->colors->text : c->colors->muted);
    (void)ui_text_wrap(c, UI_FONT_SMALL, i18n_text(I18N_CONFIRM_DATA_BODY), x + 48, y + 206, w - 96, 3, 38, c->colors->muted);
    float bw = 420;
    ui_button(c, dl_make_rect(x + w - 2 * bw - 72, y + h - 100, bw, 64), i18n_text(I18N_UI_NO), NULL, in->nav->exit_choice == 0, 1);
    ui_button(c, dl_make_rect(x + w - bw - 48, y + h - 100, bw, 64), i18n_text(I18N_CONFIRM_CLEAR), NULL, in->nav->exit_choice == 1, ready);
    UiHint hints[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_HINT_CONFIRM)}, {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_HINT_BACK)}};
    finish(c, in, hints, 2);
}
/* 2026-12-13 (system_update.c): download the runtime, install the update found (its release notes, paragraph by paragraph),
 * roll back to the backup, restart after an install / rollback. Two buttons: "Nie" / "Później" and the action. */
static void draw_system_confirm(UiCanvas *c, const UiFrameInput *in)
{
    const AppShell *s = in->shell;
    const UiSysUpdate *y = &in->model->system;
    int kind = s->confirm_kind, install = kind == APP_CONFIRM_UPDATE_INSTALL;
    int valve = kind == APP_CONFIRM_VALVE || kind == APP_CONFIRM_VALVE_FALLBACK, work = kind == APP_CONFIRM_VALVE_WORK;
    float w = valve ? 1300 : install ? 1240 : 980, h = valve ? 480 : install ? 640 : 400, x = 0.5f * (DL_VIRTUAL_WIDTH - w), y0 = install ? 180 : 260;
    ui_panel(c, dl_make_rect(x, y0, w, h), UI_RADIUS_LARGE, c->colors->overlay, 0.98f);
    char heading[160] = "", line[200] = "", body[400] = "", size[32], unpacked[32];
    unsigned yes = I18N_RUNTIME_FETCH_CONFIRM_BUTTON, no = I18N_UI_NO;
    if (valve) {
        const UiValveUpdate *v = &y->valve;
        app_shell_size_text(v->size, size);
        I18N_FORMAT(heading, sizeof(heading), v->repair ? I18N_VALVE_REPAIR_TITLE :
                    v->failed_before ? I18N_VALVE_RETRY_OFFER : I18N_VALVE_OFFER, I18N_ARG_STR("version", v->version));
        I18N_FORMAT(line, sizeof(line), I18N_VALVE_SIZE, I18N_ARG_STR("current", *v->installed ? v->installed : i18n_text(I18N_VALVE_NONE)), I18N_ARG_STR("size", size));
        unsigned message = v->repair ? I18N_VALVE_REPAIR_BODY : v->fallback ?
            (*v->installed ? I18N_VALVE_RESCUE : I18N_ONLINE_FALLBACK) : v->untested ?
            (*v->installed ? I18N_VALVE_UNTESTED : I18N_VALVE_UNTESTED_FIRST) : I18N_VALVE_BODY;
        snprintf(body, sizeof(body), "%s", i18n_text(message));
        no = I18N_APP_UPDATE_CONFIRM_RESTART_LATER; yes = v->repair ? I18N_VALVE_REPAIR : I18N_APP_UPDATE_CONFIRM_INSTALL_BUTTON;
    } else if (work) {
        snprintf(heading, sizeof(heading), "%s", i18n_text(I18N_VALVE_PROGRESS));
        app_shell_size_text(y->valve.done, size); app_shell_size_text(y->valve.size, unpacked);
        snprintf(line, sizeof(line), "%s / %s", size, unpacked);
        if (y->valve.done == y->valve.size) snprintf(body, sizeof(body), "%s", i18n_text(I18N_VALVE_VERIFYING));
        no = I18N_VALVE_HIDE; yes = I18N_VALVE_CANCEL;
    } else if (kind == APP_CONFIRM_RUNTIME_AUTO) {
        snprintf(heading, sizeof(heading), "%s", i18n_text(I18N_RUNTIME_FETCH_AUTO_TITLE));
        app_shell_size_text(y->rt_zip, size);
        I18N_FORMAT(body, sizeof(body), I18N_RUNTIME_FETCH_AUTO_BODY, I18N_ARG_STR("version", y->rt_version), I18N_ARG_STR("size", size));
        no = I18N_COMMON_OK; yes = I18N_RUNTIME_FETCH_AUTO_CANCEL;
    } else if (kind == APP_CONFIRM_RUNTIME) {   /* the download, or "Napraw (pełne sprawdzenie)" from Ustawienia */
        int repair = s->confirm_repair;
        snprintf(heading, sizeof(heading), "%s", i18n_text(repair ? I18N_RUNTIME_FETCH_CONFIRM_REPAIR_TITLE : I18N_RUNTIME_FETCH_CONFIRM_TITLE));
        app_shell_size_text(y->rt_zip, size); app_shell_size_text(y->rt_unpacked, unpacked);
        I18N_FORMAT(body, sizeof(body), repair ? I18N_RUNTIME_FETCH_CONFIRM_REPAIR_BODY : I18N_RUNTIME_FETCH_CONFIRM_BODY, I18N_ARG_STR("version", y->rt_version),
                    I18N_ARG_STR("size", size), I18N_ARG_STR("unpacked", unpacked));
        if (repair) yes = I18N_RUNTIME_FETCH_CONFIRM_REPAIR_BUTTON;
        const char *title = s->confirm_appid ? confirm_title(in->model, s->confirm_appid) : "";
        snprintf(line, sizeof(line), "%s", title);
    } else if (install) {
        I18N_FORMAT(heading, sizeof(heading), I18N_APP_UPDATE_CONFIRM_INSTALL_TITLE, I18N_ARG_STR("version", s->confirm_version[0] ? s->confirm_version : y->up_version));
        I18N_FORMAT(line, sizeof(line), I18N_APP_UPDATE_CONFIRM_INSTALL_CURRENT,
                    I18N_ARG_STR("current", y->up_current[0] ? y->up_current : PS5PCGL_VERSION));
        yes = I18N_APP_UPDATE_CONFIRM_INSTALL_BUTTON;
    } else if (kind == APP_CONFIRM_UPDATE_ROLLBACK) {
        I18N_FORMAT(heading, sizeof(heading), I18N_APP_UPDATE_CONFIRM_ROLLBACK_TITLE, I18N_ARG_STR("version", y->up_prev));
        snprintf(body, sizeof(body), "%s", i18n_text(I18N_APP_UPDATE_CONFIRM_ROLLBACK_BODY));
        yes = I18N_APP_UPDATE_CONFIRM_ROLLBACK_BUTTON;
    } else {
        snprintf(heading, sizeof(heading), "%s", i18n_text(I18N_APP_UPDATE_CONFIRM_RESTART_TITLE));
        /* the reason that matters most: an unfinished swap, then the app's new version, then the runtime */
        if (y->restart_pending & UI_RESTART_RESUME) snprintf(body, sizeof(body), "%s", i18n_text(I18N_APP_UPDATE_CONFIRM_RESTART_BODY_RESUME));
        else if (((y->restart_pending & UI_RESTART_APP) || y->version_mismatch) && y->up_installed[0])
            I18N_FORMAT(body, sizeof(body), y->up_state == UI_UPD_ROLLED_BACK ? I18N_APP_UPDATE_CONFIRM_RESTART_BODY_ROLLBACK : I18N_APP_UPDATE_CONFIRM_RESTART_BODY,
                        I18N_ARG_STR("version", y->up_installed));
        else I18N_FORMAT(body, sizeof(body), I18N_APP_UPDATE_CONFIRM_RESTART_BODY_RUNTIME, I18N_ARG_STR("version", y->rt_version));
        yes = I18N_APP_UPDATE_CONFIRM_RESTART_BUTTON; no = I18N_APP_UPDATE_CONFIRM_RESTART_LATER;
    }
    (void)ui_text_fit(c, UI_FONT_POLISH, heading, x + 48, y0 + 92, w - 96, c->colors->text);
    if (line[0]) (void)ui_text_fit(c, UI_FONT_BODY, line, x + 48, y0 + 150, w - 96, c->colors->muted);
    if (install) {   /* release notes: plain text with line breaks (untrusted: drawn, never logged) */
        const char *p = y->notes;
        int left = 8;
        float at = y0 + 206;
        if (!p[0]) (void)ui_text(c, UI_FONT_SMALL, i18n_text(I18N_APP_UPDATE_CONFIRM_INSTALL_NO_NOTES), x + 48, at, c->colors->muted);
        while (*p && left > 0) {
            const char *e = strchr(p, '\n');
            size_t n = e ? (size_t)(e - p) : strlen(p);
            char para[UI_UPD_NOTES_BYTES];
            if (n >= sizeof(para)) n = sizeof(para) - 1;
            memcpy(para, p, n); para[n] = 0;
            if (para[0]) { int used = ui_text_wrap(c, UI_FONT_SMALL, para, x + 48, at, w - 96, left, 38, c->colors->muted); left -= used; at += 38.0f * (float)used; }
            p = e ? e + 1 : p + n;
        }
    } else (void)ui_text_wrap(c, UI_FONT_SMALL, body, x + 48, y0 + (kind == APP_CONFIRM_RUNTIME_AUTO ? 158 : 206), w - 96, 3, 38, c->colors->muted);
    unsigned labels[] = {no, yes, I18N_VALVE_SKIP};
    unsigned choices = app_shell_confirm_choices(kind);
    float bw = choices == 3 ? 380 : 420;
    for (unsigned i = 0; i < choices; ++i)
        ui_button(c, dl_make_rect(x + w - 48 - bw - (choices - i - 1) * (bw + 24), y0 + h - 100, bw, 64),
                  i18n_text(labels[i]), NULL, in->nav->exit_choice == i, !work || i != 1 || y->can_cancel);
    UiHint hints[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_HINT_CONFIRM)}, {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_HINT_BACK)}};
    finish(c, in, hints, 2);
}
static void draw_confirm(UiCanvas *c, const UiFrameInput *in)
{
    const AppShell *s = in->shell;
    const UiModel *m = in->model;
    ui_scrim(c, UI_ALPHA_SCRIM);
    if (s->confirm_kind == APP_CONFIRM_UNINSTALL || s->confirm_kind == APP_CONFIRM_LOCAL_DELETE) { draw_remove_confirm(c, in); return; }
    if (s->confirm_kind == APP_CONFIRM_BRANCH) {
        const SteamBranchView *v = &m->branches;
        int here = v->appid == s->confirm_appid && s->branch_index < v->list.count && s->branch_index < STEAM_BRANCH_MAX;
        int ready = here && v->index == s->branch_index && v->state == BRANCH_CONFIRM;
        ui_panel(c, dl_make_rect(420, 232, 1080, 568), UI_RADIUS_LARGE, c->colors->overlay, 0.98f);
        (void)ui_text(c, UI_FONT_POLISH, i18n_text(I18N_BRANCH_CHANGE), 470, 320, c->colors->text);
        (void)ui_text_fit(c, UI_FONT_SMALL, confirm_title(m, s->confirm_appid), 470, 376, 980, c->colors->muted);
        if (here) (void)ui_text_fit(c, UI_FONT_BODY, v->list.rows[s->branch_index].name, 470, 430, 980, c->colors->text);
        char line[160], size[32];
        const char *body = i18n_text(v->state == BRANCH_ESTIMATING ? I18N_BRANCH_ESTIMATING :
                                     v->state == BRANCH_MISSING ? I18N_BRANCH_MISSING : I18N_BRANCH_FAILED);
        if (ready) {
            body = i18n_text(v->installed ? I18N_BRANCH_UNKNOWN : I18N_BRANCH_INSTALL);
            if (v->known) {
                app_shell_size_text(v->download, size);
                I18N_FORMAT(line, sizeof(line), I18N_BRANCH_SIZE, I18N_ARG_STR("size", size));
                body = line;
            }
        }
        (void)ui_text_wrap(c, UI_FONT_SMALL, body, 470, 486, 980, 2, 36, c->colors->text);
        if (ready && v->installed) (void)ui_text_wrap(c, UI_FONT_SMALL, i18n_text(I18N_BRANCH_WARNING), 470, 578, 980, 3, 36, c->colors->warning);
        ui_button(c, dl_make_rect(470, 690, 470, 64), i18n_text(I18N_UI_NO), NULL, in->nav->exit_choice == 0, 1);
        ui_button(c, dl_make_rect(980, 690, 470, 64), i18n_text(I18N_BRANCH_APPLY), NULL, in->nav->exit_choice == 1, ready);
        UiHint hints[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_HINT_CONFIRM)}, {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_HINT_BACK)}};
        finish(c, in, hints, 2);
        return;
    }
    if (s->confirm_kind == APP_CONFIRM_DATA_CLEAN) { draw_data_confirm(c, in); return; }
    if (APP_CONFIRM_IS_SYSTEM(s->confirm_kind)) { draw_system_confirm(c, in); return; }
    /* 1.4.3 review: "Resetuj Windows" names exactly what it keeps (four lines of body) */
    float w = 980, h = s->confirm_kind == APP_CONFIRM_WINDOWS_RESET ? 480 : 400, x = 0.5f * (DL_VIRTUAL_WIDTH - w), y = 260;
    ui_panel(c, dl_make_rect(x, y, w, h), UI_RADIUS_LARGE, c->colors->overlay, 0.98f);
    int uninstall = s->confirm_kind == APP_CONFIRM_UNINSTALL, epic = s->confirm_kind == APP_CONFIRM_EPIC_LOGOUT;
    /* Cancel: the texts follow the queued operation (uninstall, move, verify, update, download). */
    const char *name = "", *ctitle, *cbody, *cbutton;
    int op = 0;
    int kind = s->confirm_kind;
    if (kind == APP_CONFIRM_CLEAR_CACHE || kind == APP_CONFIRM_TILE_REMOVE || kind == APP_CONFIRM_SIGN_IN || kind == APP_CONFIRM_WINDOWS_RESET ||
        kind == APP_CONFIRM_PRESET_DELETE || APP_CONFIRM_IS_CONFIG(kind)) {
        const char *heading = "", *body = "", *yes = "";
        int provider = kind == APP_CONFIRM_SIGN_IN ? app_shell_sign_in_needed(in->network, m, s->confirm_appid) : -1;
        char question[128];
        if (APP_CONFIRM_IS_CONFIG(kind)) {
            int remove = kind == APP_CONFIRM_CONFIG_DELETE;
            if (remove) I18N_FORMAT(question, sizeof(question), I18N_SYS_CONFIG_DELETE, I18N_ARG_UINT("row", s->config_row + 1));
            heading = remove ? question : i18n_text(kind == APP_CONFIRM_CONFIG_RESTORE ? I18N_SYS_CONFIG_RESTORE_PREVIOUS : I18N_SYS_CONFIG_RESTORE_ORIGINAL);
            body = i18n_text(remove ? I18N_SYS_CONFIG_DELETE_BODY : I18N_SYS_CONFIG_RESTORE_BODY);
            yes = i18n_text(remove ? I18N_SYS_HINT_DELETE : I18N_SYS_CONFIG_RESTORE);
        } else if (kind == APP_CONFIRM_CLEAR_CACHE) {   /* Ustawienia -> Wyczyść cache */
            heading = i18n_text(I18N_CONFIRM_CACHE_TITLE); yes = i18n_text(I18N_CONFIRM_CLEAR); body = i18n_text(I18N_CONFIRM_CACHE_BODY);
        } else if (kind == APP_CONFIRM_TILE_REMOVE) {   /* Szczegóły gry -> Usuń kafelek */
            heading = i18n_text(I18N_CONFIRM_TILE_TITLE); yes = i18n_text(I18N_CONFIRM_TILE_BUTTON); body = i18n_text(I18N_CONFIRM_TILE_BODY);
        } else if (kind == APP_CONFIRM_WINDOWS_RESET) {   /* Zarządzaj -> Resetuj Windows (docs/WINDOWS_RESET.md) */
            heading = i18n_text(I18N_CONFIRM_WINDOWS_RESET_TITLE); yes = i18n_text(I18N_CONFIRM_WINDOWS_RESET_BUTTON);
            body = i18n_text(I18N_CONFIRM_WINDOWS_RESET_BODY);
        } else if (kind == APP_CONFIRM_PRESET_DELETE) {   /* Moje presety -> Usuń preset (docs/GAME_PRESETS.md) */
            heading = i18n_text(I18N_CONFIRM_PRESET_DELETE_TITLE); yes = i18n_text(I18N_CONFIRM_PRESET_DELETE_BUTTON);
            body = i18n_text(I18N_CONFIRM_PRESET_DELETE_BODY);
        } else {   /* an installed game of a signed-out platform */
            heading = i18n_text(provider == PROVIDER_EPIC ? I18N_CONFIRM_SIGN_IN_EPIC : provider == PROVIDER_GOG ? I18N_CONFIRM_SIGN_IN_GOG : I18N_CONFIRM_SIGN_IN_STEAM);
            yes = i18n_text(I18N_CONFIRM_SIGN_IN_BUTTON);
            body = i18n_text(provider == PROVIDER_EPIC ? I18N_CONFIRM_SIGN_IN_EPIC_BODY : provider == PROVIDER_GOG ? I18N_CONFIRM_SIGN_IN_GOG_BODY
                                                                                                                  : I18N_CONFIRM_SIGN_IN_STEAM_BODY);
        }
        if (APP_CONFIRM_IS_CONFIG(kind)) {
            const GameConfig *g = m->config;
            if (g && g->opened) (void)ui_text_fit(c, UI_FONT_BODY, g->files[g->index].path, x + 48, y + 150, w - 96, c->colors->muted);
        } else if (kind == APP_CONFIRM_PRESET_DELETE) {   /* the preset's name, not the game's */
            const UiPresets *ps = &m->presets;
            if (ps->appid == s->confirm_appid && s->preset_index < ps->count && s->preset_index < UI_PRESET_MAX)
                (void)ui_text_fit(c, UI_FONT_BODY, ps->entries[s->preset_index].name, x + 48, y + 150, w - 96, c->colors->muted);
        } else if (kind != APP_CONFIRM_CLEAR_CACHE) {
            const char *title = m->detail.game.appid == s->confirm_appid ? m->detail.game.name : "";
            for (uint32_t i = 0; !title[0] && i < m->carousel_count && i < UI_CAROUSEL_MAX; ++i)
                if (m->carousel[i].appid == s->confirm_appid) title = m->carousel[i].name;
            if (title[0]) (void)ui_text_fit(c, UI_FONT_BODY, title, x + 48, y + 150, w - 96, c->colors->muted);
        }
        (void)ui_text(c, UI_FONT_POLISH, heading, x + 48, y + 92, c->colors->text);
        (void)ui_text_wrap(c, UI_FONT_SMALL, body, x + 48, y + 206, w - 96, kind == APP_CONFIRM_WINDOWS_RESET ? 4 : 2, 38, c->colors->muted);
        float bw = 420;
        ui_button(c, dl_make_rect(x + w - 2 * bw - 72, y + h - 100, bw, 64), i18n_text(I18N_UI_NO), NULL, in->nav->exit_choice == 0, 1);
        ui_button(c, dl_make_rect(x + w - bw - 48, y + h - 100, bw, 64), yes, NULL, in->nav->exit_choice == 1, 1);
        UiHint hints[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_HINT_CONFIRM)}, {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_HINT_BACK)}};
        finish(c, in, hints, 2);
        return;
    }
    if (epic || kind == APP_CONFIRM_GOG_LOGOUT) {   /* Konto Epic Games / Konto GOG -> Wyloguj */
        (void)ui_text(c, UI_FONT_POLISH, i18n_text(epic ? I18N_CONFIRM_LOGOUT_EPIC : I18N_CONFIRM_LOGOUT_GOG), x + 48, y + 92, c->colors->text);
        (void)ui_text_wrap(c, UI_FONT_SMALL, i18n_text(epic ? I18N_CONFIRM_LOGOUT_EPIC_BODY : I18N_CONFIRM_LOGOUT_GOG_BODY),
                           x + 48, y + 206, w - 96, 2, 38, c->colors->muted);
        float bw = 420;
        ui_button(c, dl_make_rect(x + w - 2 * bw - 72, y + h - 100, bw, 64), i18n_text(I18N_UI_NO), NULL, in->nav->exit_choice == 0, 1);
        ui_button(c, dl_make_rect(x + w - bw - 48, y + h - 100, bw, 64), i18n_text(I18N_CONFIRM_LOGOUT_BUTTON), NULL, in->nav->exit_choice == 1, 1);
        UiHint hints[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_HINT_CONFIRM)}, {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_HINT_BACK)}};
        finish(c, in, hints, 2);
        return;
    }
    if (m->detail.game.appid == s->confirm_appid) name = m->detail.game.name;
    for (uint32_t i = 0; i < m->download_count && i < UI_DOWNLOAD_MAX; ++i)
        if (m->downloads[i].appid == s->confirm_appid) { op = m->downloads[i].op; break; }   /* open entries come first */
    for (uint32_t i = 0; !name[0] && i < m->download_count && i < UI_DOWNLOAD_MAX; ++i)
        if (m->downloads[i].appid == s->confirm_appid) name = m->downloads[i].name;
    ui_cancel_texts(op, &ctitle, &cbody, &cbutton);
    (void)ui_text(c, UI_FONT_POLISH, uninstall ? i18n_text(I18N_CONFIRM_UNINSTALL) : ctitle, x + 48, y + 92, c->colors->text);
    if (name[0]) (void)ui_text_fit(c, UI_FONT_BODY, name, x + 48, y + 150, w - 96, c->colors->muted);
    (void)ui_text_wrap(c, UI_FONT_SMALL, uninstall ? i18n_text(I18N_CONFIRM_UNINSTALL_BODY) : cbody,
                       x + 48, y + 206, w - 96, 2, 38, c->colors->muted);
    float bw = 420;
    ui_button(c, dl_make_rect(x + w - 2 * bw - 72, y + h - 100, bw, 64), i18n_text(I18N_UI_NO), NULL, in->nav->exit_choice == 0, 1);
    ui_button(c, dl_make_rect(x + w - bw - 48, y + h - 100, bw, 64), uninstall ? i18n_text(I18N_CONFIRM_UNINSTALL_BUTTON) : cbutton, NULL,
              in->nav->exit_choice == 1, 1);
    UiHint hints[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_HINT_CONFIRM)}, {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_HINT_BACK)}};
    finish(c, in, hints, 2);
}

static void draw_base(UiViewState *v, UiCanvas *c, const UiFrameInput *in, unsigned view)
{
    int overlay = in->nav->view != view;
    if (view == NAV_LICENSES) draw_library(v, c, in);
    else if (view == NAV_GAME) draw_game(v, c, in);
    else if (view == NAV_DOWNLOADS) draw_downloads(v, c, in);
    else if (view == NAV_UPDATES) draw_updates(c, in, overlay);
    else if (view == NAV_CDN) ui_scr_cdn(c, in, overlay);
    else if (view == NAV_MENU) draw_start(v, c, in);
    else if (view == NAV_DETAIL) ui_scr_help(v, c, in, overlay);
    else if (view == NAV_HELP_PAGE) ui_scr_help_page(v, c, in, overlay);
    else if (view == NAV_REPORT) ui_scr_report(c, in);
    else if (view == NAV_LOGIN) ui_scr_login(v, c, in, overlay);
    else if (view == NAV_CONNECTION) ui_scr_connection(v, c, in, overlay);
    else if (view == NAV_NETWORK) ui_scr_network(v, c, in, overlay);
    else if (view == NAV_SETTINGS) ui_scr_settings(v, c, in, overlay);
    else if (view == NAV_SETTINGS_GROUP) ui_scr_settings_group(v, c, in, overlay);
    else if (view == NAV_SEARCH) ui_scr_search(v, c, in, overlay);
    else if (view == NAV_PROFILE) ui_scr_profile(v, c, in, overlay);
    else if (view == NAV_GAME_PROFILE) ui_scr_game_profile(v, c, in, overlay);
    else if (view == NAV_RUNTIME) ui_scr_runtime(v, c, in, overlay);
    else if (view == NAV_PICK) ui_scr_pick(v, c, in, overlay);
    else if (view == NAV_CONFIG_FILES || view == NAV_CONFIG_LINES) ui_scr_config(v, c, in, overlay, view == NAV_CONFIG_LINES);
    else if (view == NAV_TEXT) ui_scr_text(v, c, in, overlay);
    else if (view == NAV_COVER) ui_scr_cover_pick(v, c, in, overlay);
    else if (view == NAV_EPIC) ui_scr_epic(v, c, in, overlay);
    else if (view == NAV_GOG) ui_scr_gog(v, c, in, overlay);
    else if (view == NAV_ACCOUNTS) ui_scr_accounts(v, c, in, overlay);
    else if (view == NAV_META) ui_scr_meta(v, c, in, overlay);
    else if (view == NAV_LAUNCH) ui_scr_launch(v, c, in, overlay);
    else top_bar(c, in, NULL); /* overlay above another overlay: plain background */
}
/* Item 60: notes a view change (start of a transition at in->now) and returns the opacity and vertical offset of the
 * running one (1, 0 when none or transitions are off). Closing an overlay back to its parent snaps. */
static int transition_step(UiViewState *v, const UiFrameInput *in, UiCanvas *c, float *opacity, float *dy)
{
    unsigned view = in->nav->view, parent = nav_view_is_overlay(view) ? nav_parent_view(in->nav) : NAV_VIEW_COUNT;
    if (v->shown_valid && view != v->shown_view) {
        int closing = nav_view_is_overlay(v->shown_view) && view == v->shown_parent;
        v->transition = closing ? UI_TRANSITION_NONE : nav_view_is_overlay(view) ? UI_TRANSITION_OVERLAY : UI_TRANSITION_SCREEN;
        v->transition_at = in->now;
    }
    v->shown_view = view; v->shown_parent = parent; v->shown_valid = 1;
    *opacity = 1.0f; *dy = 0.0f;
    if (!in->transitions || !v->transition || view == NAV_REPORT) return UI_TRANSITION_NONE;
    int overlay = v->transition == UI_TRANSITION_OVERLAY;
    uint64_t length = overlay ? UI_TRANSITION_OVERLAY_MS : UI_TRANSITION_SCREEN_MS;
    uint64_t elapsed = in->now >= v->transition_at ? in->now - v->transition_at : 0;
    if (elapsed >= length) { v->transition = UI_TRANSITION_NONE; return UI_TRANSITION_NONE; }
    float t = ui_ease_out((float)elapsed / (float)length), from = overlay ? 0.0f : UI_TRANSITION_SCREEN_FROM;
    float distance = overlay ? UI_TRANSITION_OVERLAY_DY : UI_TRANSITION_SCREEN_DY, off = distance * (1.0f - t);
    *opacity = from + (1.0f - from) * t;
    *dy = (float)(int)(off + 0.5f);   /* whole pixels */
    c->animating |= UI_ANIMATING_MOTION;
    return v->transition;
}
/* Pushes the transition state around a group (screen or overlay); 1 when something was pushed. */
static int transition_push(UiCanvas *c, float opacity, float dy)
{
    if (dl_push_opacity(c->dl, opacity)) { ++c->errors; return 0; }
    if (dl_push_transform(c->dl, 1.0f, 0.0f, 0.0f, 0.0f, dy)) { ++c->errors; dl_pop_opacity(c->dl); return 0; }
    return 1;
}
static void transition_pop(UiCanvas *c) { dl_pop_transform(c->dl); dl_pop_opacity(c->dl); }
int ui_screen_draw(UiViewState *v, const UiFrameInput *in, UiFrameResult *out)
{
    if (out) memset(out, 0, sizeof(*out));
    if (!v || !in || !in->dl || !in->atlas || !in->nav || !in->shell || !in->model || !nav_view_is_v2(in->nav->view)) {
        errno = EINVAL;
        return -1;
    }
    unsigned theme = in->model->prefs.state == UI_PREFS_LOADING ? in->startup_theme : ui_prefs_theme(&in->model->prefs);
    UiCanvas canvas = {.dl=in->dl, .atlas=in->atlas, .now=in->now, .colors=ui_palette(theme)};
    UiCanvas *c = &canvas;
    ui_background(c, theme, in->forest_texture);
    unsigned view = in->nav->view;
    float fade, dy;
    int transition = transition_step(v, in, c, &fade, &dy), pushed = 0;
    if (nav_view_is_overlay(view)) {
        unsigned parent = nav_parent_view(in->nav);
        draw_base(v, c, in, nav_view_is_v2(parent) && !nav_view_is_overlay(parent) ? parent : NAV_VIEW_COUNT);
        if (transition == UI_TRANSITION_OVERLAY) pushed = transition_push(c, fade, dy);
        if (view == NAV_INSTALL) draw_install(c, in);
        else if (view == NAV_CONTEXT) draw_context(c, in);
        else if (view == NAV_MAIN_MENU) draw_main_menu(c, in);
        else if (view == NAV_EXIT) ui_scr_exit(c, in);
        else if (view == NAV_LOGOUT) ui_scr_logout(c, in);
        else if (view == NAV_KEYS) ui_scr_keys(c, in);
        else if (view == NAV_CLOUD) ui_scr_cloud(c, in);
        else draw_confirm(c, in);
        if (pushed) transition_pop(c);
    } else {
        if (transition == UI_TRANSITION_SCREEN) pushed = transition_push(c, fade, dy);
        draw_base(v, c, in, view);
        if (pushed) transition_pop(c);
    }
    if (out) { out->missing = c->missing; out->errors = c->errors; out->animating = c->animating; }
    return 0;
}
