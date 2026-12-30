/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(ui): UI 2.0 system screens: account, dialogs, settings, help, keyboard | Ekrany systemowe UI 2.0: konto, okna dialogowe, ustawienia, pomoc, klawiatura
 * UI 2.0 screens of WP-J2 (docs/UI_2.md section 3a): Konto Steam (QR code
 * recorded as rectangles on the draw list), Wylogowanie and Zakończenie
 * dialogs, Połączenie, Diagnostyka sieci, Ustawienia (groups, then a group),
 * Pomoc (topics, then a topic: the button legend with pad icons or its text), the search keyboard, the control
 * profile editor with its key picker, the Steam Cloud decision dialog and the
 * launch screen. The texts and the focus meaning of the account,
 * connection, diagnostics and keyboard screens are the ones of renderer.c
 * (shared controller rules in app_shell.c); only the look changes. Pure
 * recording, no IO; untrusted text (names, the typed query) always through
 * ui_text_fit / ui_text_wrap. */
#include "ui_screens_internal.h"
#include "game_details.h"
#include "game_id.h"
#include "game_profile.h"
#include "prospero_env.h"
#include "session_reason.h"
#include "library_search.h"
#include <stdio.h>
#include <string.h>

/* ---------- shared pieces ---------- */
static void title(UiCanvas *c, const char *text, const char *sub)
{
    (void)ui_text(c, UI_FONT_POLISH, text, UI_MARGIN_X, 230, c->colors->text);
    if (sub && *sub) (void)ui_text_fit(c, UI_FONT_SMALL, sub, UI_MARGIN_X + 4, 280, 1680, c->colors->muted);
}
void ui_scr_cdn(UiCanvas *c, const UiFrameInput *in, int overlay)
{
    const UiModel *m = in->model;
    unsigned p = in->shell->cdn_provider, focus = ui_scr_focus(in,NAV_CDN);
    const CdnView *v = m->cdn_provider == p+1 ? &m->cdn : NULL;
    int online = v && v->connected;
    unsigned status = v && v->waiting ? I18N_CDN_WAITING : v && v->testing ? I18N_CDN_TESTING : !online ? I18N_CDN_OFFLINE :
                      !v || !v->count ? I18N_CDN_NO_HOSTS : I18N_KEY_COUNT;
    ui_scr_top_bar(c,in,NULL);
    title(c,i18n_text(I18N_CDN_TITLE),status==I18N_KEY_COUNT?"":i18n_text(status));
    unsigned count = UI_CDN_ACTIONS + (v?v->count:0), first = ui_updates_first(count,focus);
    for (unsigned row=first; row<count && row<first+UI_UPDATES_ROWS; ++row) {
        DlRect r = dl_make_rect(UI_MARGIN_X,322+(float)(row-first)*83,1330,70);
        const char *label, *value = NULL; char speed[48], fraction[3]; int enabled = 1, selected = 0;
        if (!row) {label=i18n_text(I18N_CDN_PROVIDER);value=ui_provider_label(p);}
        else if (row == 1) {label=i18n_text(v&&v->testing?I18N_CDN_CANCEL:I18N_CDN_TEST);enabled=online||(v&&v->testing);}
        else if (row == 2) {label=i18n_text(I18N_CDN_AUTOMATIC);value=v?v->winner:"";selected=v&&!v->manual.host[0];}
        else {
            const CdnHost *h=&v->hosts[row-UI_CDN_ACTIONS];label=h->host;selected=!strcmp(v->manual.host,h->host);
            if (h->bytes_per_second) {
                unsigned hundredths=(h->bytes_per_second+5000ull)/10000u;
                snprintf(fraction,sizeof(fraction),"%02u",hundredths%100u);
                I18N_FORMAT(speed,sizeof(speed),I18N_CDN_SPEED,I18N_ARG_UINT("whole",hundredths/100u),I18N_ARG_STR("fraction",fraction));
                value=speed;
            } else value=i18n_text(I18N_UPDATES_UNKNOWN);
        }
        ui_button(c,r,label,value,!overlay&&row==focus,enabled);
        if (selected) ui_scr_rec(c,dl_circle(c->dl,r.x+r.w+28,r.y+r.h/2,7,dl_rgb(c->colors->accent)));
    }
    if (!overlay) {
        UiHint hints[]={{{UI_ICON_DPAD_LEFT,UI_ICON_DPAD_RIGHT},i18n_text(I18N_CDN_PROVIDER)},
                        {{UI_ICON_CROSS,UI_ICON_NONE},i18n_text(I18N_HINT_SELECT)},
                        {{UI_ICON_CIRCLE,UI_ICON_NONE},i18n_text(I18N_HINT_BACK)}};
        ui_scr_finish(c,in,hints+(focus!=0),focus?2:3);
    }
}
static void buttons(UiCanvas *c, const char *const *labels, const int *enabled, unsigned count, unsigned columns, float x,
                    float y, float w, float h, float gap_x, float gap_y, unsigned focus, int active)
{
    for (unsigned i = 0; i < count; ++i) {
        DlRect r = dl_make_rect(x + (float)(i % columns) * (w + gap_x), y + (float)(i / columns) * (h + gap_y), w, h);
        ui_button(c, r, labels[i], NULL, active && i == focus, enabled ? enabled[i] : 1);
    }
}
/* Panel with a status sentence (accent), an optional second line and a spinner while busy. */
static void status_panel(UiCanvas *c, DlRect r, const char *status, uint32_t color, const char *line, int busy)
{
    ui_panel(c, r, UI_RADIUS_LARGE, c->colors->panel, 0.92f);
    float x = r.x + 40;
    if (busy) { ui_spinner(c, r.x + 52, r.y + 58, 18); x += 52; }
    (void)ui_text_fit(c, UI_FONT_BODY, status, x, r.y + 72, r.x + r.w - 40 - x, color);
    if (line && *line) (void)ui_text_wrap(c, UI_FONT_SMALL, line, r.x + 40, r.y + 128, r.w - 80, 2, 38, c->colors->text);
}
static void back_hints(UiCanvas *c, const UiFrameInput *in, const char *accept)
{
    UiHint hints[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, accept}, {{UI_ICON_OPTIONS, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_MENU)},
                      {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_BACK)}};
    ui_scr_finish(c, in, accept ? hints : hints + 1, accept ? 3 : 2);
}
/* Hints "Wybierz / Menu / Wstecz" of the account screens. */
static void select_hints(UiCanvas *c, const UiFrameInput *in)
{
    UiHint hints[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_SELECT)}, {{UI_ICON_OPTIONS, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_MENU)},
                      {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_BACK)}};
    ui_scr_finish(c, in, hints, 3);
}
static const char *game_name(const UiModel *m, uint32_t appid)
{
    if (!appid) return "";
    if (m->detail.game.appid == appid && m->detail.game.name[0]) return m->detail.game.name;
    if (m->launch.appid == appid && m->launch.name[0]) return m->launch.name;
    for (uint32_t i = 0; i < m->download_count && i < UI_DOWNLOAD_MAX; ++i)
        if (m->downloads[i].appid == appid && m->downloads[i].name[0]) return m->downloads[i].name;
    for (uint32_t i = 0; i < m->carousel_count && i < UI_CAROUSEL_MAX; ++i)
        if (m->carousel[i].appid == appid && m->carousel[i].name[0]) return m->carousel[i].name;
    return "";
}
/* Count with the thousands separator of the language (i18n_number: "20 000" / "20,000"); for {number} of the plural keys
 * below, whose form follows the "count" argument. */
static const char *count_number(uint32_t n, char out[16])
{
    (void)i18n_number(n, out, 16);
    return out;
}
/* Small dialog panel centred on the screen; returns its rectangle. */
static DlRect dialog(UiCanvas *c, float w, float h)
{
    ui_scrim(c, UI_ALPHA_SCRIM);
    DlRect r = dl_make_rect(0.5f * (DL_VIRTUAL_WIDTH - w), 0.5f * (940.0f - h) + 20.0f, w, h);
    ui_panel(c, r, UI_RADIUS_LARGE, c->colors->overlay, 0.98f);
    return r;
}
static void two_choices(UiCanvas *c, DlRect r, const char *no, const char *yes, unsigned focus)
{
    float bw = 0.5f * (r.w - 96 - 24);
    ui_button(c, dl_make_rect(r.x + 48, r.y + r.h - 108, bw, 68), no, NULL, focus == 0, 1);
    ui_button(c, dl_make_rect(r.x + 48 + bw + 24, r.y + r.h - 108, bw, 68), yes, NULL, focus == 1, 1);
}

/* ---------- Pomoc (1.4.3 UX round: a list of topics, each its own page) ---------- */
/* Button legend (topic APP_HELP_CONTROLS) inside the page panel. */
static void help_controls(UiCanvas *c, const UiModel *m, DlRect panel)
{
    static const struct { UiIcon a, b; unsigned action, text; } rows[] = {
        {UI_ICON_CROSS, UI_ICON_NONE, I18N_SYS_HELP_SELECT, I18N_SYS_HELP_SELECT_TEXT},
        {UI_ICON_CIRCLE, UI_ICON_NONE, I18N_SYS_HELP_BACK, I18N_SYS_HELP_BACK_TEXT},
        {UI_ICON_TRIANGLE, UI_ICON_NONE, I18N_SYS_HELP_SEARCH, I18N_SYS_HELP_SEARCH_TEXT},
        {UI_ICON_SQUARE, UI_ICON_NONE, I18N_SYS_HELP_OPTIONS, I18N_SYS_HELP_OPTIONS_TEXT},
        {UI_ICON_L1, UI_ICON_R1, I18N_SYS_HELP_TABS, I18N_SYS_HELP_TABS_TEXT},
        {UI_ICON_L2, UI_ICON_R2, I18N_SYS_HELP_LETTER, I18N_SYS_HELP_LETTER_TEXT},
        {UI_ICON_R3, UI_ICON_NONE, I18N_SYS_HELP_FAVORITES, I18N_SYS_HELP_FAVORITES_TEXT},
        {UI_ICON_OPTIONS, UI_ICON_NONE, I18N_SYS_HELP_MENU, I18N_SYS_HELP_MENU_TEXT},
        {UI_ICON_DPAD, UI_ICON_LEFT_STICK, I18N_SYS_HELP_MOVE, I18N_SYS_HELP_MOVE_TEXT},
        /* docs/TEXT_INPUT.md: the keyboard's own shortcuts are in its footer */
        {UI_ICON_L3, UI_ICON_R3, I18N_SYS_HELP_TYPING, I18N_SYS_HELP_TYPING_TEXT},
        {UI_ICON_OPTIONS, UI_ICON_CREATE, I18N_SYS_HELP_IN_GAME, I18N_SYS_HELP_IN_GAME_TEXT},
        /* runtime .5 (input_switch): the control mapping shortcut (including Sony with live pad switching), shown when the installed runtime has it */
        {UI_ICON_CREATE, UI_ICON_TRIANGLE, I18N_SYS_HELP_CONTROL_MODE, I18N_SYS_HELP_CONTROL_MODE_TEXT}};
    unsigned count = sizeof(rows) / sizeof(rows[0]);
    if (!m || !m->runtime_caps_known || !(m->runtime_caps & UI_RUNTIME_CAP_INPUT_SWITCH)) --count;
    float pitch = count > 11 ? 50.0f : count > 10 ? 54.0f : 60.0f;   /* 12 rows still inside the 618 px panel */
    for (unsigned i = 0; i < count; ++i) {
        float y = panel.y + 14.0f + (float)i * pitch, x = panel.x + 40.0f;
        ui_scr_rec(c, ui_icon_draw(c->dl, c->colors, rows[i].a, x, y + 6, 44, UI_ICON_STYLE_COLOR));
        if (rows[i].b != UI_ICON_NONE)
            ui_scr_rec(c, ui_icon_draw(c->dl, c->colors, rows[i].b, x + ui_icon_width(rows[i].a, 44) + 10, y + 6, 44, UI_ICON_STYLE_COLOR));
        (void)ui_text(c, UI_FONT_BODY, i18n_text(rows[i].action), panel.x + 280, y + 44, c->colors->text);
        (void)ui_text_fit(c, UI_FONT_SMALL, i18n_text(rows[i].text), panel.x + 520, y + 42, panel.w - 560, c->colors->muted);
    }
}
void ui_scr_help(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay)
{
    (void)v;
    ui_scr_top_bar(c, in, NULL);
    title(c, i18n_text(I18N_SYS_HELP_TITLE), i18n_text(I18N_HELPDOC_SUBTITLE));
    unsigned focus = ui_scr_focus(in, NAV_DETAIL), shown = APP_HELP_ROWS > 8 ? 8 : APP_HELP_ROWS, first = 0;
    if (focus >= APP_HELP_ROWS) focus = 0;
    if (APP_HELP_ROWS > shown && focus + 2 > shown) first = focus + 2 - shown;
    if (first + shown > APP_HELP_ROWS) first = APP_HELP_ROWS - shown;
    for (unsigned i = first; i < first + shown; ++i)
        ui_button(c, dl_make_rect(UI_MARGIN_X, 320 + (float)(i - first) * 76, 900, 64), app_shell_help_title(i), NULL, !overlay && i == focus, 1);
    if (APP_HELP_ROWS > shown) {   /* scroll bar: the visible part of the list */
        float track = (float)shown * 76 - 12, bar = track * (float)shown / (float)APP_HELP_ROWS;
        DlRect t = dl_make_rect(UI_MARGIN_X + 916, 320, 6, track);
        ui_scr_rec(c, dl_rounded_rect(c->dl, t, 3, dl_rgba(c->colors->overlay, 0.6f)));
        ui_scr_rec(c, dl_rounded_rect(c->dl, dl_make_rect(t.x, t.y + (track - bar) * (float)first / (float)(APP_HELP_ROWS - shown), 6, bar), 3,
                                      dl_rgb(c->colors->muted)));
    }
    /* The focused topic's first paragraph (the legend: what it shows). */
    DlRect panel = dl_make_rect(1070, 320, DL_VIRTUAL_WIDTH - 1070 - UI_MARGIN_X, 540);
    ui_panel(c, panel, UI_RADIUS_LARGE, c->colors->panel, 0.7f);
    const char *para[APP_HELP_PARAGRAPHS];
    unsigned n = app_shell_help_paragraphs(focus, para);
    (void)ui_text_wrap(c, UI_FONT_SMALL, n ? para[0] : i18n_text(focus == APP_HELP_REPORT ? I18N_REPORT_SCAN : I18N_SYS_HELP_SUBTITLE),
                      panel.x + 32, panel.y + 60, panel.w - 64, 11, 40, c->colors->text);
    if (overlay) return;
    back_hints(c, in, i18n_text(I18N_SYS_HINT_SELECT));
}
void ui_scr_help_page(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay)
{
    (void)v;
    const AppShell *s = in->shell;
    unsigned topic = s && s->help_topic < APP_HELP_COUNT ? s->help_topic : 0;
    char sub[96];
    I18N_FORMAT(sub, sizeof(sub), I18N_HELPDOC_PAGE, I18N_ARG_UINT("page", topic + 1), I18N_ARG_UINT("total", APP_HELP_COUNT));
    ui_scr_top_bar(c, in, NULL);
    title(c, app_shell_help_title(topic), sub);
    DlRect panel = dl_make_rect(UI_MARGIN_X, 312, DL_VIRTUAL_WIDTH - 2 * UI_MARGIN_X, 618);
    ui_panel(c, panel, UI_RADIUS_LARGE, c->colors->panel, 0.6f);
    const char *para[APP_HELP_PARAGRAPHS];
    unsigned n = app_shell_help_paragraphs(topic, para), first = ui_scr_focus(in, NAV_HELP_PAGE);
    if (topic == APP_HELP_CONTROLS || !n) help_controls(c, in->model, panel);
    else {
        /* Paragraphs from the focused one down, each whole while it fits (up/down scroll by a paragraph). */
        if (first >= n) first = n - 1;
        float y = panel.y + 56, bottom = panel.y + panel.h - 24, width = panel.w - 120;
        unsigned last = first;
        for (unsigned i = first; i < n; ++i) {
            uint16_t starts[17];
            unsigned lines = ui_text_layout(c, UI_FONT_SMALL, para[i], width, starts, 16);
            if (i > first && y + (float)(lines ? lines - 1 : 0) * 40 > bottom) break;
            unsigned drawn = 0;
            for (unsigned l = 0; l < lines && y <= bottom; ++l, y += 40, ++drawn)
                ui_text_line(c, UI_FONT_SMALL, para[i], starts, l, panel.x + 48, y, width, c->colors->text);
            dl_text_capture_emit(para[i], drawn < lines);   /* a catalogue text, whole (the text capture of the tests and i18n.py) */
            y += 22; last = i;
        }
        if (n > 1) {   /* scroll bar: the paragraphs shown */
            float track = panel.h - 64, bar = track * (float)(last - first + 1) / (float)n;
            DlRect t = dl_make_rect(panel.x + panel.w - 30, panel.y + 32, 6, track);
            ui_scr_rec(c, dl_rounded_rect(c->dl, t, 3, dl_rgba(c->colors->overlay, 0.6f)));
            ui_scr_rec(c, dl_rounded_rect(c->dl, dl_make_rect(t.x, t.y + track * (float)first / (float)n, 6, bar), 3, dl_rgb(c->colors->muted)));
        }
    }
    if (overlay) return;
    UiHint hints[] = {{{UI_ICON_DPAD_HORIZONTAL, UI_ICON_NONE}, i18n_text(I18N_HELPDOC_HINT_TOPIC)}, {{UI_ICON_DPAD_VERTICAL, UI_ICON_NONE}, i18n_text(I18N_HELPDOC_HINT_SCROLL)},
                      {{UI_ICON_OPTIONS, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_MENU)}, {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_BACK)}};
    int scroll = topic != APP_HELP_CONTROLS && n > 1;
    if (scroll) ui_scr_finish(c, in, hints, 4);
    else { UiHint h3[] = {hints[0], hints[2], hints[3]}; ui_scr_finish(c, in, h3, 3); }
}

/* ---------- Zakończenie / Wylogowanie ---------- */
void ui_scr_exit(UiCanvas *c, const UiFrameInput *in)
{
    /* 1.4.3: a runtime job does not hold the exit - before its install it stops (the downloaded part stays for the next download,
     * runtime_fetch's Range resume), during the install the teardown waits for it (system_update_stop). */
    /* 1.4.3 review: past the commit point (no cancel any more) the exit waits for the install - the line says so as soon as it
     * happens; the paused-and-resumed sentence of the body only with a game download (a runtime download continues when the
     * player chooses "Pobierz runtime" again). */
    const UiModel *m = in->model;
    const UiSysUpdate *y = &m->system;
    int rt = y->feature == UI_FEATURE_READY && y->rt_state == UI_RTF_RUNNING, games = m->downloads_feature == UI_FEATURE_READY && m->download_count;
    DlRect r = dialog(c, 1000, rt ? 500 : 400);
    (void)ui_text(c, UI_FONT_POLISH, i18n_text(I18N_SYS_EXIT_TITLE), r.x + 48, r.y + 92, c->colors->text);
    (void)ui_text_wrap(c, UI_FONT_SMALL, i18n_text(rt && !games ? I18N_RUNTIME_FETCH_EXIT_BODY : I18N_SYS_EXIT_BODY), r.x + 48, r.y + 156, r.w - 96, 3, 38, c->colors->muted);
    if (rt) (void)ui_text_wrap(c, UI_FONT_SMALL, i18n_text(y->can_cancel || y->cancelling ? I18N_RUNTIME_FETCH_EXIT_RESUME : I18N_RUNTIME_FETCH_EXIT_FINISH),
                               r.x + 48, r.y + 270, r.w - 96, 2, 38, c->colors->warning);
    two_choices(c, r, i18n_text(I18N_SYS_EXIT_STAY), i18n_text(I18N_SYS_EXIT_QUIT), in->nav->exit_choice);
    UiHint hints[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_SELECT)}, {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_CANCEL)}};
    ui_scr_finish(c, in, hints, 2);
}
void ui_scr_logout(UiCanvas *c, const UiFrameInput *in)
{
    int native = !in->network || in->network->native_backend;
    DlRect r = dialog(c, 1100, 460);
    (void)ui_text(c, UI_FONT_POLISH, i18n_text(native ? I18N_SYS_LOGOUT_TITLE : I18N_SYS_LOGOUT_TITLE_SERVICE), r.x + 48, r.y + 92, c->colors->text);
    (void)ui_text_fit(c, UI_FONT_SMALL, i18n_text(I18N_SYS_LOGOUT_BODY), r.x + 48, r.y + 156, r.w - 96,
                      c->colors->text);
    (void)ui_text_fit(c, UI_FONT_SMALL, i18n_text(native ? I18N_SYS_LOGOUT_NEXT_QR : I18N_SYS_LOGOUT_NEXT_SERVICE),
                      r.x + 48, r.y + 200, r.w - 96, c->colors->muted);
    (void)ui_text_fit(c, UI_FONT_SMALL, i18n_text(I18N_SYS_LOGOUT_KEEPS), r.x + 48, r.y + 244,
                      r.w - 96, c->colors->muted);
    two_choices(c, r, i18n_text(I18N_SYS_EXIT_STAY), i18n_text(native ? I18N_SYS_LOGOUT_CONFIRM : I18N_SYS_LOGOUT_CONFIRM_SERVICE), in->nav->exit_choice);
    UiHint hints[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_SELECT)}, {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_CANCEL)}};
    ui_scr_finish(c, in, hints, 2);
}

/* ---------- Konto Steam ---------- */
/* QR modules as horizontal runs of dark rectangles on a white quiet zone of
 * 4 modules, integer pixel module size (crisp on both backends). */
static void draw_qr_modules(UiCanvas *c, unsigned size, const uint8_t *modules, DlRect area)
{
    unsigned side = size + 8u, scale = (unsigned)area.w / side;
    if ((unsigned)area.h / side < scale) scale = (unsigned)area.h / side;
    if (!scale) return;
    unsigned total = side * scale;
    float left = (float)((int)area.x + ((int)area.w - (int)total) / 2), top = (float)((int)area.y + ((int)area.h - (int)total) / 2);
    ui_scr_rec(c, dl_rect(c->dl, dl_make_rect(left, top, (float)total, (float)total), dl_rgb(0xffffff)));
    for (unsigned y = 0; y < size; ++y)
        for (unsigned x = 0; x < size;) {
            if (!modules[y * size + x]) { ++x; continue; }
            unsigned end = x;
            while (end < size && modules[y * size + end]) ++end;
            ui_scr_rec(c, dl_rect(c->dl, dl_make_rect(left + (float)((x + 4u) * scale), top + (float)((y + 4u) * scale),
                                                     (float)((end - x) * scale), (float)scale), dl_rgb(0x000000)));
            x = end;
        }
}
static void draw_qr(UiCanvas *c, const SteamQRCode *q, DlRect area) { draw_qr_modules(c, q->size, q->modules, area); }

void ui_scr_report(UiCanvas *c, const UiFrameInput *in)
{
    const IssueReportView *r = in->report;
    unsigned mode = in->shell->report_mode;
    ui_scr_top_bar(c, in, NULL);
    title(c, i18n_text(mode == ISSUE_REPORT_WORKS ? I18N_REPORT_WORKS : mode == ISSUE_REPORT_BUG ? I18N_REPORT_BUG : I18N_REPORT_PROBLEM), NULL);
    DlRect qr = dl_make_rect(1024, 146, 780, 780);  /* Version 25 plus quiet zone: at least 6 pixels per module at 1080p. */
    if (r && r->qr.size >= 21u && r->qr.size <= QR_ISSUE_MAX_SIDE)
        draw_qr_modules(c, r->qr.size, r->qr.modules, qr);
    else {
        char error[128];
        I18N_FORMAT(error, sizeof(error), I18N_REPORT_UNAVAILABLE, I18N_ARG_UINT("code", r && r->failure ? r->failure : ISSUE_REPORT_STAGE_MEMORY));
        ui_message(c, qr, error, i18n_text(I18N_REPORT_MANUAL), 0);
    }
    (void)ui_text_wrap(c, UI_FONT_BODY, i18n_text(I18N_REPORT_SCAN), UI_MARGIN_X, 345, 790, 3, 50, c->colors->text);
    (void)ui_text_wrap(c, UI_FONT_SMALL, i18n_text(I18N_REPORT_PUBLIC), UI_MARGIN_X, 502, 790, 4, 40, c->colors->muted);
    if (mode != ISSUE_REPORT_BUG) {
        int available = r && r->name_available;
        if (available)
            ui_button(c, dl_make_rect(UI_MARGIN_X, 686, 790, 68), i18n_text(I18N_REPORT_INCLUDE_NAME),
                      i18n_text(r->name_included ? I18N_REPORT_NAME_ON : I18N_REPORT_NAME_OFF), 1, 1);
        else (void)ui_text_wrap(c, UI_FONT_SMALL, i18n_text(I18N_REPORT_NAME_MANUAL), UI_MARGIN_X, 730, 790, 2, 40, c->colors->muted);
        if (r && r->profile_omitted)
            (void)ui_text_wrap(c, UI_FONT_SMALL, i18n_text(I18N_REPORT_PROFILE_OMITTED), UI_MARGIN_X, 824, 790, 2, 40, c->colors->muted);
    }
    UiHint hints[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_REPORT_TOGGLE)},
                      {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_BACK)}};
    int toggle = mode != ISSUE_REPORT_BUG && r && r->name_available;
    ui_scr_finish(c, in, toggle ? hints : hints + 1, toggle ? 2 : 1);
}
static const char *login_state(const NetworkStatus *n, int expired)
{
    static const unsigned states[] = {I18N_SYS_STEAM_STATE_SIGNED_OUT, I18N_SYS_STEAM_STATE_SCAN, I18N_SYS_STEAM_STATE_CONNECTING,
        I18N_SYS_STEAM_STATE_ACTIVE, I18N_SYS_STEAM_STATE_REJECTED, I18N_SYS_STEAM_STATE_CANCELLED, I18N_SYS_STEAM_STATE_EXPIRED,
        I18N_SYS_STEAM_STATE_RECONNECTING, I18N_SYS_STEAM_STATE_SESSION_EXPIRED, I18N_SYS_STEAM_STATE_UNFINISHED};
    unsigned state = I18N_SYS_STEAM_STATE_START;
    if (n->auth_present && n->auth_state >= 0 && n->auth_state < 10) state = states[n->auth_state];
    if (n->pairing == PAIR_DENIED) state = I18N_SYS_STEAM_STATE_PAIR_FIRST;
    else if (n->phase == NET_ERROR) state = n->native_backend ? I18N_SYS_STEAM_STATE_NET_ERROR : I18N_SYS_STEAM_STATE_MAC_UNREACHABLE;
    else if (n->phase == NET_TIMEOUT) state = I18N_SYS_STEAM_STATE_TIMEOUT;
    else if (n->phase == NET_BAD_RESPONSE) state = I18N_SYS_STEAM_STATE_BAD_RESPONSE;
    else if (n->phase == NET_CERT_REJECTED) state = n->native_backend ? I18N_SYS_STEAM_CERT_FAILED : I18N_SYS_STEAM_STATE_MAC_CERT;
    else if (n->busy && !n->auth_present) state = I18N_SYS_STEAM_STATE_CONNECTING;
    if (n->auth_cancel_pending) state = I18N_SYS_STEAM_STATE_CANCELLING;
    else if (n->auth_retries) state = I18N_SYS_STEAM_STATE_RETRYING;
    else if (n->auth_error == 1) state = I18N_SYS_STEAM_STATE_STALE;
    else if (n->auth_error == 2) state = I18N_SYS_STEAM_STATE_RATE_LIMIT;
    if (n->metadata_error && n->phase == NET_ERROR && n->mode == 8) state = I18N_SYS_STEAM_STATE_LIBRARY_WRITE;
    if (n->logout_state == LOGOUT_COMPLETE) state = n->native_backend ? I18N_SYS_STEAM_STATE_LOGGED_OUT : I18N_SYS_STEAM_STATE_LOGGED_OUT_SERVICE;
    else if (n->logout_state == LOGOUT_PENDING || n->logout_state == LOGOUT_ERROR)
        state = n->busy ? I18N_SYS_STEAM_STATE_LOGOUT_FINISHING : n->metadata_error ? I18N_SYS_STEAM_STATE_LOGOUT_DATA : I18N_SYS_STEAM_STATE_LOGOUT_UNFINISHED;
    if (expired) state = I18N_SYS_STEAM_STATE_EXPIRED;
    return i18n_text(state);
}
/* Konto Steam "Synchronizuj bibliotekę" (docs/STEAM_LIBRARY_SYNC.md): every text of the Steam library sync. Counts and dates
 * only. Errors by LIBERR_* (network_client.h). */
static const char *steam_sync_error(int failure)
{
    static const unsigned texts[] = {I18N_KEY_COUNT, I18N_SYS_STEAM_SYNC_ERROR_SERVICE, I18N_SYS_STEAM_SYNC_ERROR_TIMEOUT,
        I18N_SYS_STEAM_CERT_FAILED, I18N_SYS_STEAM_SYNC_ERROR_RESPONSE,
        I18N_SYS_STEAM_SYNC_ERROR_NETWORK, I18N_SYS_STEAM_SYNC_ERROR_RATE,
        I18N_SYS_STEAM_SYNC_ERROR_INCOMPLETE, I18N_SYS_STEAM_SYNC_ERROR_SESSION,
        I18N_SYS_STEAM_SYNC_ERROR_PAIRING, I18N_SYS_STEAM_SYNC_ERROR_WRITE, I18N_SYS_STEAM_SYNC_ERROR_VERSION,
        I18N_SYS_STEAM_SYNC_ERROR_INTERNAL, I18N_SYS_STEAM_SYNC_ERROR_MEMORY};
    _Static_assert(sizeof(texts) / sizeof(texts[0]) == LIBERR_MEMORY + 1, "one text per LIBERR_*");
    return failure > 0 && failure <= LIBERR_MEMORY ? i18n_text(texts[failure]) : "";
}
static void steam_sync_line(const UiSteamSync *y, char *out, size_t capacity)
{
    /* Whole sentences per step (no pieces glued together): without a count, then with "x/y" where the step has one. */
    static const unsigned steps[UI_STEAM_STEP_COUNT] = {I18N_SYS_STEAM_SYNC_STEP_CONNECT, I18N_SYS_STEAM_SYNC_STEP_CONNECT,
        I18N_SYS_STEAM_SYNC_STEP_LICENSES, I18N_SYS_STEAM_SYNC_STEP_APPS, I18N_SYS_STEAM_SYNC_STEP_PLAYTIME,
        I18N_SYS_STEAM_SYNC_STEP_OWNED, I18N_SYS_STEAM_SYNC_STEP_SAVE};
    static const unsigned counted[UI_STEAM_STEP_COUNT] = {I18N_KEY_COUNT, I18N_KEY_COUNT,
        I18N_SYS_STEAM_SYNC_STEP_LICENSES_COUNT, I18N_SYS_STEAM_SYNC_STEP_APPS_COUNT, I18N_KEY_COUNT, I18N_KEY_COUNT, I18N_KEY_COUNT};   /* I18N_KEY_COUNT: none */
    char date[32] = "", games[48] = "";
    unsigned step = y->step < UI_STEAM_STEP_COUNT ? y->step : 0;
    char number[16];
    if (y->games != UI_UNKNOWN)
        I18N_FORMAT(games, sizeof(games), I18N_SYS_STEAM_SYNC_GAMES, I18N_ARG_UINT("count", y->games), I18N_ARG_STR("number", count_number(y->games, number)));
    int dated = y->synchronized_at && !game_details_date(y->synchronized_at, date);
    if (y->state == UI_STEAM_SYNC_LOADING && y->retry_seconds)
        I18N_FORMAT(out, capacity, I18N_SYS_STEAM_SYNC_RETRY, I18N_ARG_UINT("seconds", y->retry_seconds));
    else if (y->state == UI_STEAM_SYNC_LOADING && counted[step] != I18N_KEY_COUNT && y->total)
        I18N_FORMAT(out, capacity, counted[step], I18N_ARG_UINT("done", y->done < y->total ? y->done : y->total), I18N_ARG_UINT("total", y->total));
    else if (y->state == UI_STEAM_SYNC_LOADING) snprintf(out, capacity, "%s", i18n_text(steps[step]));
    else if (y->state == UI_STEAM_SYNC_FAILED)
        snprintf(out, capacity, "%s", i18n_text(games[0] ? I18N_SYS_SYNC_FAILED_CACHED : I18N_SYS_STEAM_SYNC_FAILED));
    else if (y->state == UI_STEAM_SYNC_READY && y->from_disk && dated)
        I18N_FORMAT(out, capacity, I18N_SYS_STEAM_SYNC_DISK_DATED, I18N_ARG_STR("games", games), I18N_ARG_STR("date", date));
    else if (y->state == UI_STEAM_SYNC_READY && y->from_disk) I18N_FORMAT(out, capacity, I18N_SYS_STEAM_SYNC_DISK, I18N_ARG_STR("games", games));
    else if (y->state == UI_STEAM_SYNC_READY && dated)
        I18N_FORMAT(out, capacity, I18N_SYS_STEAM_SYNC_DONE_DATED, I18N_ARG_STR("games", games), I18N_ARG_STR("date", date));
    else if (y->state == UI_STEAM_SYNC_READY) I18N_FORMAT(out, capacity, I18N_SYS_STEAM_SYNC_DONE, I18N_ARG_STR("games", games));
    else snprintf(out, capacity, "%s", i18n_text(I18N_SYS_STEAM_SYNC_NEVER));
}
void ui_scr_login(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay)
{
    (void)v;
    const NetworkStatus *n = in->network;
    ui_scr_top_bar(c, in, NULL);
    if (!n) {
        title(c, i18n_text(I18N_SYS_STEAM_TITLE), NULL);
        ui_message(c, dl_make_rect(UI_MARGIN_X, 320, 1680, 560), i18n_text(I18N_SYS_STEAM_NO_DATA), NULL, 1);
        if (!overlay) back_hints(c, in, NULL);
        return;
    }
    int ready = n->auth_state == 3;
    title(c, i18n_text(I18N_SYS_STEAM_TITLE), i18n_text(ready ? I18N_SYS_STEAM_SUB_READY : I18N_SYS_STEAM_SUB_SIGN_IN));
    int expired = n->auth_present && n->auth_state == 1 && n->auth_expires_at <= in->wall_seconds;
    DlRect qr = dl_make_rect(UI_MARGIN_X, 320, 560, 560);
    ui_panel(c, qr, UI_RADIUS_LARGE, c->colors->panel, 0.92f);
    int showing = !expired && n->auth_present && n->auth_state == 1 && n->qr.size >= 21 && n->qr.size <= STEAM_QR_MAX_SIDE;
    if (!in->controller && showing)
        /* The sign-in challenge is hidden while no controller is connected. */
        ui_message(c, qr, i18n_text(I18N_SYS_QR_HIDDEN), i18n_text(I18N_SYS_QR_CONNECT_CONTROLLER), 0);
    else if (showing) draw_qr(c, &n->qr, dl_make_rect(qr.x + 20, qr.y + 20, qr.w - 40, qr.h - 40));
    else if (ready) {
        (void)ui_text_aligned(c, UI_FONT_HEADING, "Steam", qr.x + 0.5f * qr.w, qr.y + 290, UI_ALIGN_CENTER, c->colors->text);
        /* B1: the persona name (RAM only, never logged), as the Epic screen shows its account. */
        const char *who = in->model->steam_name[0] ? in->model->steam_name : i18n_text(I18N_SYS_ACCOUNT_CONNECTED);
        if (ui_text_measure(c, UI_FONT_SMALL, who) <= qr.w - 80)
            (void)ui_text_aligned(c, UI_FONT_SMALL, who, qr.x + 0.5f * qr.w, qr.y + 350, UI_ALIGN_CENTER, c->colors->accent);
        else (void)ui_text_fit(c, UI_FONT_SMALL, who, qr.x + 40, qr.y + 350, qr.w - 80, c->colors->accent);
    } else (void)ui_text_aligned(c, UI_FONT_SMALL, i18n_text(I18N_SYS_QR_PLACEHOLDER), qr.x + 0.5f * qr.w, qr.y + 290, UI_ALIGN_CENTER,
                                 c->colors->muted);
    float x = 760, w = 1040;
    /* Signed in: "Synchronizuj bibliotekę" under the 2x2 buttons, its status in the first line (docs/STEAM_LIBRARY_SYNC.md). */
    const UiSteamSync *y = &in->model->steam_sync;
    int sync = app_shell_steam_sync_row(in->model), syncing = sync && y->state == UI_STEAM_SYNC_LOADING;
    int busy = n->busy || n->auth_state == 2 || n->auth_state == 7 || syncing;
    if (busy) ui_spinner(c, x + 18, 360, 16);
    (void)ui_text_fit(c, UI_FONT_BODY, login_state(n, expired), x + (busy ? 48 : 0), 374, w - (busy ? 48 : 0), c->colors->accent);
    char sync_text[160] = "";
    const char *lines[3];
    if (sync) {
        const char *error = y->state == UI_STEAM_SYNC_FAILED || y->retry_seconds ? steam_sync_error(y->failure) : "";
        if (*error) (void)ui_text_fit(c, UI_FONT_SMALL, error, x, 420, w, c->colors->warning);
        else if (n->family_state == NET_FAMILY_UNCONFIRMED)
            (void)ui_text_fit(c, UI_FONT_SMALL, i18n_text(I18N_FAMILY_UNCONFIRMED), x, 420, w, c->colors->muted);
        steam_sync_line(y, sync_text, sizeof(sync_text));
        lines[0] = syncing && n->family_state == NET_FAMILY_CHECKING ? i18n_text(I18N_FAMILY_CHECKING) : sync_text;
    } else if (ready) lines[0] = i18n_text(I18N_SYS_STEAM_OWN_APPS);
    if (ready) {
        lines[1] = i18n_text(n->session_store_error ? I18N_SYS_STEAM_SESSION_NOT_SAVED : n->session_memory_only ? I18N_SYS_STEAM_SESSION_MEMORY :
                             I18N_SYS_STEAM_SESSION_SAVED);
        lines[2] = i18n_text(I18N_SYS_STEAM_LOGOUT_REMOVES);
    } else {
        lines[0] = n->auth_state == 7 && n->family_state == NET_FAMILY_UNCONFIRMED ?
                   i18n_text(I18N_FAMILY_UNCONFIRMED) : i18n_text(I18N_SYS_STEAM_STEP1);
        lines[1] = i18n_text(I18N_SYS_STEAM_STEP2);
        lines[2] = i18n_text(I18N_SYS_STEAM_STEP3);
    }
    /* With the sync row the text moves up a little (five buttons below). */
    float top = sync ? 470 : 440, id_y = sync ? 626 : 610;
    for (unsigned i = 0; i < 3; ++i) (void)ui_text_fit(c, UI_FONT_SMALL, lines[i], x, top + (float)i * (sync ? 54 : 46), w, c->colors->text);
    if (syncing && y->total && !y->retry_seconds && (y->step == UI_STEAM_STEP_LICENSES || y->step == UI_STEAM_STEP_APPS))
        ui_progress(c, dl_make_rect(x, top + 16, 500, 6), (float)(y->done < y->total ? y->done : y->total) / (float)y->total, c->colors->accent);
    char line[96];
    if (showing) {
        uint64_t remaining = n->auth_expires_at - in->wall_seconds;
        if (remaining > 120) remaining = 120;
        I18N_FORMAT(line, sizeof(line), I18N_SYS_STEAM_CODE_VALID, I18N_ARG_UINT("seconds", remaining));
        (void)ui_text_fit(c, UI_FONT_SMALL, line, x, 610, w, c->colors->muted);
        ui_progress(c, dl_make_rect(x, 626, 500, 6), (float)remaining / 120.0f, c->colors->accent);
    } else if (n->auth_present && ready) {
        char id[21];
        snprintf(id, sizeof(id), "%.20s", n->auth_steam_id);
        I18N_FORMAT(line, sizeof(line), I18N_SYS_STEAM_ID_LINE, I18N_ARG_STR("id", id));
        (void)ui_text_fit(c, UI_FONT_SMALL, line, x, id_y, w, c->colors->muted);
    }
    const char *labels[4] = {
        i18n_text(n->pairing == PAIR_DENIED || (!n->native_backend && n->logout_state == LOGOUT_COMPLETE) ? I18N_SYS_STEAM_BUTTON_PAIR :
            ready ? I18N_SYS_STEAM_BUTTON_SIGN_IN_AGAIN : I18N_SYS_STEAM_BUTTON_START),
        i18n_text(n->auth_state == 9 || n->auth_state == 5 ? I18N_SYS_STEAM_BUTTON_RECONNECT : I18N_SYS_STEAM_BUTTON_CHECK),
        i18n_text(ready ? I18N_SYS_STEAM_BUTTON_LIBRARY : n->auth_state == 7 ? I18N_SYS_STEAM_BUTTON_PAUSE : I18N_SYS_STEAM_BUTTON_CANCEL),
        i18n_text(n->logout_state == LOGOUT_PENDING || n->logout_state == LOGOUT_ERROR ? I18N_SYS_STEAM_BUTTON_FINISH_LOGOUT :
            n->native_backend ? I18N_SYS_STEAM_BUTTON_LOGOUT : I18N_SYS_STEAM_BUTTON_LOGOUT_SERVICE)};
    unsigned focus = ui_scr_focus(in, NAV_LOGIN);
    if (!sync) buttons(c, labels, NULL, 4, 2, x, 676, 510, 88, 20, 20, focus, !overlay);
    else {
        buttons(c, labels, NULL, 4, 2, x, 662, 510, 66, 20, 12, focus, !overlay);
        char value[48];
        const char *label = app_shell_steam_sync_label(in->model, value, sizeof(value));
        ui_button(c, dl_make_rect(x, 818, w, 66), label, value, !overlay && focus == APP_LOGIN_SYNC, y->state != UI_STEAM_SYNC_LOADING);
    }
    if (!overlay) back_hints(c, in, i18n_text(I18N_SYS_HINT_SELECT));
}

/* ---------- Konto Epic Games ---------- */
static const char *epic_error_text(int error)
{
    static const unsigned texts[UI_EPIC_ERR_COUNT] = {I18N_KEY_COUNT, I18N_SYS_EPIC_ERROR_NETWORK, I18N_SYS_EPIC_ERROR_CERT, I18N_SYS_EPIC_ERROR_RESPONSE,
        I18N_SYS_EPIC_ERROR_SESSION, I18N_SYS_EPIC_ERROR_CODE, I18N_SYS_EPIC_ERROR_WRITE, I18N_SYS_EPIC_ERROR_LIBRARY, I18N_SYS_EPIC_ERROR_MEMORY,
        I18N_SYS_EPIC_ERROR_ACTION};
    return error > 0 && error < UI_EPIC_ERR_COUNT ? i18n_text(texts[error]) : "";
}
static const char *epic_state_text(const UiEpic *e)
{
    static const unsigned states[] = {I18N_SYS_EPIC_STATE_SIGNED_OUT, I18N_SYS_ACCOUNT_SCAN_QR, I18N_SYS_EPIC_STATE_CONNECTING,
        I18N_SYS_EPIC_STATE_SIGNED_IN, I18N_SYS_ACCOUNT_REJECTED, I18N_SYS_ACCOUNT_CANCELLED, I18N_SYS_EPIC_STATE_EXPIRED,
        I18N_SYS_EPIC_STATE_RECONNECTING, I18N_SYS_EPIC_STATE_SESSION_EXPIRED, I18N_SYS_ACCOUNT_FAILED};
    if (e->feature != UI_FEATURE_READY) return i18n_text(I18N_SYS_EPIC_STATE_UNAVAILABLE);
    switch (e->phase) {
    case UI_EPIC_PHASE_RESTORE: return i18n_text(I18N_SYS_EPIC_PHASE_RESTORE);
    case UI_EPIC_PHASE_LOGIN: return i18n_text(I18N_SYS_EPIC_PHASE_LOGIN);
    case UI_EPIC_PHASE_CODE: return i18n_text(I18N_SYS_ACCOUNT_CHECKING_CODE);
    case UI_EPIC_PHASE_SYNC: return i18n_text(I18N_SYS_EPIC_PHASE_SYNC);
    case UI_EPIC_PHASE_LOGOUT: return i18n_text(I18N_SYS_ACCOUNT_SIGNING_OUT);
    default: break;
    }
    return i18n_text(e->state < sizeof(states) / sizeof(states[0]) ? states[e->state] : states[0]);
}
void ui_scr_epic(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay)
{
    (void)v;
    const AppShell *s = in->shell;
    const UiEpic *e = &in->model->epic;
    int ready = e->state == UI_EPIC_SIGNED_IN || e->state == UI_EPIC_RECONNECTING;
    int waiting = e->state == UI_EPIC_WAITING && e->qr.size >= 21 && e->qr.size <= STEAM_QR_MAX_SIDE;
    int expired = waiting && e->expires_at <= in->wall_seconds;
    int code = !ready && !waiting && s->epic_code_view && e->code_qr.size >= 21 && e->code_qr.size <= STEAM_QR_MAX_SIDE;
    ui_scr_top_bar(c, in, i18n_text(I18N_SYS_TOPBAR_SETTINGS));
    title(c, i18n_text(I18N_SYS_EPIC_TITLE), i18n_text(ready ? I18N_SYS_EPIC_SUB_READY : code ? I18N_SYS_EPIC_SUB_CODE : I18N_SYS_EPIC_SUB_QR));
    DlRect qr = dl_make_rect(UI_MARGIN_X, 320, 560, 560);
    ui_panel(c, qr, UI_RADIUS_LARGE, c->colors->panel, 0.92f);
    if ((waiting && !expired) || code) {
        /* Sign-in codes are hidden while no controller is connected (as Konto Steam). */
        if (!in->controller) ui_message(c, qr, i18n_text(I18N_SYS_QR_HIDDEN), i18n_text(I18N_SYS_QR_CONNECT_CONTROLLER), 0);
        else draw_qr(c, code ? &e->code_qr : &e->qr, dl_make_rect(qr.x + 20, qr.y + 20, qr.w - 40, qr.h - 40));
    } else if (ready) {
        ui_scr_rec(c, ui_provider_logo(c->dl, c->colors, PROVIDER_EPIC, qr.x + 0.5f * qr.w - 80, qr.y + 140, 160, UI_ICON_STYLE_MONO));
        (void)ui_text_aligned(c, UI_FONT_HEADING, "Epic Games", qr.x + 0.5f * qr.w, qr.y + 380, UI_ALIGN_CENTER, c->colors->text);
        (void)ui_text_aligned(c, UI_FONT_SMALL, i18n_text(e->state == UI_EPIC_SIGNED_IN ? I18N_SYS_ACCOUNT_CONNECTED : I18N_SYS_ACCOUNT_RECONNECTING), qr.x + 0.5f * qr.w,
                              qr.y + 440, UI_ALIGN_CENTER, c->colors->accent);
    } else (void)ui_text_aligned(c, UI_FONT_SMALL, i18n_text(I18N_SYS_QR_PLACEHOLDER), qr.x + 0.5f * qr.w, qr.y + 290, UI_ALIGN_CENTER, c->colors->muted);
    float x = 760, w = 1040;
    int busy = e->phase != UI_EPIC_PHASE_IDLE || e->state == UI_EPIC_CONNECTING || e->state == UI_EPIC_RECONNECTING ||
               e->sync == UI_EPIC_SYNC_LOADING;
    if (busy) ui_spinner(c, x + 18, 360, 16);
    (void)ui_text_fit(c, UI_FONT_BODY, expired ? i18n_text(I18N_SYS_EPIC_STATE_EXPIRED) : epic_state_text(e), x + (busy ? 48 : 0), 374,
                      w - (busy ? 48 : 0), c->colors->accent);
    const char *error = epic_error_text(e->error);
    if (*error) (void)ui_text_fit(c, UI_FONT_SMALL, error, x, 420, w, c->colors->warning);
    char lines[3][160];
    if (ready) {
        I18N_FORMAT(lines[0], sizeof(lines[0]), I18N_SYS_ACCOUNT_NAME_LINE, I18N_ARG_STR("name", e->display_name[0] ? e->display_name : "Epic Games"));
        I18N_FORMAT(lines[1], sizeof(lines[1]), I18N_SYS_EPIC_COUNTS, I18N_ARG_UINT("games", e->games), I18N_ARG_UINT("dlc", e->dlc),
                    I18N_ARG_UINT("unsupported", e->unsupported));
        char date[32];
        if (e->sync == UI_EPIC_SYNC_LOADING) {
            if (e->sync_step == 1) I18N_FORMAT(lines[2], sizeof(lines[2]), I18N_SYS_EPIC_SYNC_STEP1, I18N_ARG_UINT("count", e->sync_done));
            else if (e->sync_step == 2) snprintf(lines[2], sizeof(lines[2]), "%s", i18n_text(I18N_SYS_EPIC_SYNC_STEP2));
            else if (e->sync_step == 3 && e->sync_total)
                I18N_FORMAT(lines[2], sizeof(lines[2]), I18N_SYS_EPIC_SYNC_STEP3, I18N_ARG_UINT("percent", e->sync_done * 100u / e->sync_total),
                            I18N_ARG_UINT("done", e->sync_done), I18N_ARG_UINT("total", e->sync_total));
            else snprintf(lines[2], sizeof(lines[2]), "%s", i18n_text(I18N_SYS_ACCOUNT_SYNC_LIBRARY));
        }
        else if (e->sync == UI_EPIC_SYNC_FAILED) snprintf(lines[2], sizeof(lines[2]), "%s", i18n_text(I18N_SYS_SYNC_FAILED_CACHED));
        else if (e->synchronized_at && !game_details_date(e->synchronized_at, date)) I18N_FORMAT(lines[2], sizeof(lines[2]), I18N_SYS_ACCOUNT_SYNCED, I18N_ARG_STR("date", date));
        else snprintf(lines[2], sizeof(lines[2]), "%s", i18n_text(I18N_SYS_ACCOUNT_LIBRARY_CACHED));
    } else if (code) {
        snprintf(lines[0], sizeof(lines[0]), "%s", i18n_text(I18N_SYS_EPIC_CODE_STEP1));
        snprintf(lines[1], sizeof(lines[1]), "%s", i18n_text(I18N_SYS_EPIC_CODE_STEP2));
        snprintf(lines[2], sizeof(lines[2]), "%s", i18n_text(I18N_SYS_EPIC_CODE_STEP3));
    } else if (waiting) {
        snprintf(lines[0], sizeof(lines[0]), "%s", i18n_text(I18N_SYS_EPIC_QR_STEP1));
        snprintf(lines[1], sizeof(lines[1]), "%s", i18n_text(I18N_SYS_EPIC_QR_STEP2));
        snprintf(lines[2], sizeof(lines[2]), "%s", i18n_text(I18N_SYS_EPIC_QR_STEP3));
    } else {
        snprintf(lines[0], sizeof(lines[0]), "%s", i18n_text(I18N_SYS_EPIC_INFO1));
        snprintf(lines[1], sizeof(lines[1]), "%s", i18n_text(I18N_SYS_EPIC_INFO2));
        snprintf(lines[2], sizeof(lines[2]), "%s", i18n_text(I18N_SYS_EPIC_INFO3));
    }
    for (unsigned i = 0; i < 3; ++i) (void)ui_text_fit(c, UI_FONT_SMALL, lines[i], x, 476 + (float)i * 46, w, c->colors->text);
    if (waiting && !expired && in->controller) {
        (void)ui_text(c, UI_FONT_HEADING, e->user_code, x, 660, c->colors->text);
        uint64_t remaining = e->expires_at - in->wall_seconds;
        if (remaining > 600) remaining = 600;
        char line[96];
        I18N_FORMAT(line, sizeof(line), I18N_SYS_EPIC_CODE_VALID, I18N_ARG_UINT("seconds", remaining));
        (void)ui_text_fit(c, UI_FONT_SMALL, line, x + 420, 652, w - 420, c->colors->muted);
        ui_progress(c, dl_make_rect(x + 420, 668, 500, 6), (float)remaining / 600.0f, c->colors->accent);
    }
    unsigned focus = ui_scr_focus(in, NAV_EPIC);
    for (unsigned i = 0; i < s->item_count && i < 3; ++i) {
        char value[64];
        const char *label = app_shell_item_label(s, in->model, i, value, sizeof(value));
        ui_button(c, dl_make_rect(x, 716 + (float)i * 84.0f, w, 70), label, value, !overlay && i == focus, s->items[i].enabled);
    }
    if (overlay) return;
    select_hints(c, in);
}

/* ---------- Konto GOG (docs/GOG.md) ---------- */
static const char *gog_error_text(int error)
{
    static const unsigned texts[UI_GOG_ERR_COUNT] = {I18N_KEY_COUNT, I18N_SYS_GOG_ERROR_NETWORK, I18N_SYS_GOG_ERROR_CERT, I18N_SYS_GOG_ERROR_RESPONSE,
        I18N_SYS_GOG_ERROR_SESSION, I18N_SYS_GOG_ERROR_CODE, I18N_SYS_GOG_ERROR_ADDRESS, I18N_SYS_GOG_ERROR_WRITE, I18N_SYS_GOG_ERROR_LIBRARY,
        I18N_SYS_GOG_ERROR_MEMORY, I18N_SYS_GOG_ERROR_LAN, I18N_SYS_GOG_ERROR_ATTEMPTS};
    return error > 0 && error < UI_GOG_ERR_COUNT ? i18n_text(texts[error]) : "";
}
static const char *gog_state_text(const UiGog *g)
{
    static const unsigned states[] = {I18N_SYS_GOG_STATE_SIGNED_OUT, I18N_SYS_ACCOUNT_SCAN_QR, I18N_SYS_GOG_STATE_CHECKING,
        I18N_SYS_GOG_STATE_SIGNED_IN, I18N_SYS_ACCOUNT_REJECTED, I18N_SYS_ACCOUNT_CANCELLED, I18N_SYS_GOG_STATE_EXPIRED,
        I18N_SYS_GOG_STATE_RECONNECTING, I18N_SYS_GOG_STATE_SESSION_EXPIRED, I18N_SYS_ACCOUNT_FAILED};
    if (g->feature != UI_FEATURE_READY) return i18n_text(I18N_SYS_GOG_STATE_UNAVAILABLE);
    switch (g->phase) {
    case UI_GOG_PHASE_RESTORE: return i18n_text(I18N_SYS_GOG_PHASE_RESTORE);
    case UI_GOG_PHASE_LOGIN: return i18n_text(I18N_SYS_GOG_PHASE_LOGIN);
    case UI_GOG_PHASE_CODE: return i18n_text(I18N_SYS_ACCOUNT_CHECKING_CODE);
    case UI_GOG_PHASE_SYNC: return i18n_text(I18N_SYS_GOG_PHASE_SYNC);
    case UI_GOG_PHASE_LOGOUT: return i18n_text(I18N_SYS_ACCOUNT_SIGNING_OUT);
    default: break;
    }
    return i18n_text(g->state < sizeof(states) / sizeof(states[0]) ? states[g->state] : states[0]);
}
static int qr_ok(const SteamQRCode *q) { return q->size >= 21 && q->size <= STEAM_QR_MAX_SIDE; }
void ui_scr_gog(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay)
{
    (void)v;
    const AppShell *s = in->shell;
    const UiGog *g = &in->model->gog;
    int ready = g->state == UI_EPIC_SIGNED_IN || g->state == UI_EPIC_RECONNECTING;
    int lan = (g->state == UI_EPIC_WAITING || g->state == UI_EPIC_CONNECTING) && qr_ok(&g->qr);
    int expired = lan && g->expires_at <= in->wall_seconds;
    int code = !ready && !lan && s->gog_code_view && qr_ok(&g->login_qr);
    ui_scr_top_bar(c, in, i18n_text(I18N_SYS_TOPBAR_SETTINGS));
    title(c, i18n_text(I18N_SYS_GOG_TITLE), i18n_text(ready ? I18N_SYS_GOG_SUB_READY : code ? I18N_SYS_GOG_SUB_CODE : I18N_SYS_GOG_SUB_LAN));
    float x = 960, w = 840;
    if (lan && !expired) {
        /* Two codes: the console's LAN page (main) and GOG's login page (the same link is also on the LAN page). */
        DlRect q1 = dl_make_rect(UI_MARGIN_X, 300, 440, 440), q2 = dl_make_rect(UI_MARGIN_X + 470, 300, 330, 330);
        ui_panel(c, q1, UI_RADIUS_LARGE, c->colors->panel, 0.92f);
        ui_panel(c, q2, UI_RADIUS_LARGE, c->colors->panel, 0.92f);
        if (!in->controller) {
            ui_message(c, q1, i18n_text(I18N_SYS_QR_HIDDEN), i18n_text(I18N_SYS_QR_CONNECT_CONTROLLER), 0); ui_message(c, q2, i18n_text(I18N_SYS_QR_HIDDEN), NULL, 0);
        }
        else {
            draw_qr(c, &g->qr, dl_make_rect(q1.x + 16, q1.y + 16, q1.w - 32, q1.h - 32));
            if (qr_ok(&g->login_qr)) draw_qr(c, &g->login_qr, dl_make_rect(q2.x + 14, q2.y + 14, q2.w - 28, q2.h - 28));
            (void)ui_text_fit(c, UI_FONT_SMALL, g->lan_url, q1.x, q1.y + q1.h + 84, q1.w + 360, c->colors->muted);
        }
        (void)ui_text_aligned(c, UI_FONT_SMALL, i18n_text(I18N_SYS_GOG_QR_CONSOLE_PAGE), q1.x + 0.5f * q1.w, q1.y + q1.h + 40, UI_ALIGN_CENTER, c->colors->text);
        (void)ui_text_aligned(c, UI_FONT_SMALL, i18n_text(I18N_SYS_GOG_QR_LOGIN), q2.x + 0.5f * q2.w, q2.y + q2.h + 40, UI_ALIGN_CENTER, c->colors->muted);
    } else {
        DlRect qr = dl_make_rect(UI_MARGIN_X, 320, 560, 560);
        ui_panel(c, qr, UI_RADIUS_LARGE, c->colors->panel, 0.92f);
        if (code) {
            if (!in->controller) ui_message(c, qr, i18n_text(I18N_SYS_QR_HIDDEN), i18n_text(I18N_SYS_QR_CONNECT_CONTROLLER), 0);
            else draw_qr(c, &g->login_qr, dl_make_rect(qr.x + 20, qr.y + 20, qr.w - 40, qr.h - 40));
        } else if (ready) {
            ui_scr_rec(c, ui_provider_logo(c->dl, c->colors, PROVIDER_GOG, qr.x + 0.5f * qr.w - 80, qr.y + 140, 160, UI_ICON_STYLE_MONO));
            (void)ui_text_aligned(c, UI_FONT_HEADING, "GOG", qr.x + 0.5f * qr.w, qr.y + 380, UI_ALIGN_CENTER, c->colors->text);
            (void)ui_text_aligned(c, UI_FONT_SMALL, i18n_text(g->state == UI_EPIC_SIGNED_IN ? I18N_SYS_ACCOUNT_CONNECTED : I18N_SYS_ACCOUNT_RECONNECTING), qr.x + 0.5f * qr.w,
                                  qr.y + 440, UI_ALIGN_CENTER, c->colors->accent);
        } else (void)ui_text_aligned(c, UI_FONT_SMALL, i18n_text(I18N_SYS_QR_PLACEHOLDER_MANY), qr.x + 0.5f * qr.w, qr.y + 290, UI_ALIGN_CENTER, c->colors->muted);
        x = 760; w = 1040;
    }
    int busy = g->phase != UI_GOG_PHASE_IDLE || g->state == UI_EPIC_CONNECTING || g->state == UI_EPIC_RECONNECTING || g->sync == UI_GOG_SYNC_LOADING;
    if (busy) ui_spinner(c, x + 18, 340, 16);
    (void)ui_text_fit(c, UI_FONT_BODY, expired ? i18n_text(I18N_SYS_GOG_STATE_EXPIRED) : gog_state_text(g), x + (busy ? 48 : 0), 354,
                      w - (busy ? 48 : 0), c->colors->accent);
    const char *error = gog_error_text(g->error);
    if (*error) (void)ui_text_fit(c, UI_FONT_SMALL, error, x, 400, w, c->colors->warning);
    char lines[4][200];
    memset(lines, 0, sizeof(lines));
    if (ready) {
        I18N_FORMAT(lines[0], sizeof(lines[0]), I18N_SYS_ACCOUNT_NAME_LINE, I18N_ARG_STR("name", g->display_name[0] ? g->display_name : "GOG"));
        I18N_FORMAT(lines[1], sizeof(lines[1]), I18N_SYS_GOG_COUNTS, I18N_ARG_UINT("games", g->games), I18N_ARG_UINT("dlc", g->dlc),
                    I18N_ARG_UINT("unsupported", g->unsupported));
        char date[32];
        if (g->sync == UI_GOG_SYNC_LOADING) {
            if (g->sync_step == 1) snprintf(lines[2], sizeof(lines[2]), "%s", i18n_text(I18N_SYS_GOG_SYNC_STEP1));
            else if (g->sync_step == 2) snprintf(lines[2], sizeof(lines[2]), "%s", i18n_text(I18N_SYS_GOG_SYNC_STEP2));
            else if (g->sync_step == 3 && g->sync_total) I18N_FORMAT(lines[2], sizeof(lines[2]), I18N_SYS_GOG_SYNC_STEP3, I18N_ARG_UINT("count", g->sync_total));
            else snprintf(lines[2], sizeof(lines[2]), "%s", i18n_text(I18N_SYS_ACCOUNT_SYNC_LIBRARY));
        }
        else if (g->sync == UI_GOG_SYNC_FAILED) snprintf(lines[2], sizeof(lines[2]), "%s", i18n_text(I18N_SYS_SYNC_FAILED_CACHED));
        else if (g->synchronized_at && !game_details_date(g->synchronized_at, date)) I18N_FORMAT(lines[2], sizeof(lines[2]), I18N_SYS_ACCOUNT_SYNCED, I18N_ARG_STR("date", date));
        else snprintf(lines[2], sizeof(lines[2]), "%s", i18n_text(I18N_SYS_ACCOUNT_LIBRARY_CACHED));
        snprintf(lines[3], sizeof(lines[3]), "%s", i18n_text(I18N_SYS_GOG_INSTALL_LATER));
        if (UI_GOG_INSTALL_READY) lines[3][0] = 0;
    } else if (code) {
        snprintf(lines[0], sizeof(lines[0]), "%s", i18n_text(I18N_SYS_GOG_CODE_STEP1));
        snprintf(lines[1], sizeof(lines[1]), "%s", i18n_text(I18N_SYS_GOG_CODE_STEP2));
        snprintf(lines[2], sizeof(lines[2]), "%s", i18n_text(I18N_SYS_GOG_CODE_STEP3));
        snprintf(lines[3], sizeof(lines[3]), "%s", i18n_text(I18N_SYS_GOG_CODE_NOTE));
    } else if (lan && !expired) {
        snprintf(lines[0], sizeof(lines[0]), "%s", i18n_text(I18N_SYS_GOG_LAN_STEP1));
        snprintf(lines[1], sizeof(lines[1]), "%s", i18n_text(I18N_SYS_GOG_LAN_STEP2));
        snprintf(lines[2], sizeof(lines[2]), "%s", i18n_text(I18N_SYS_GOG_LAN_STEP3));
        snprintf(lines[3], sizeof(lines[3]), "%s", i18n_text(I18N_SYS_GOG_LAN_STEP4));
    } else {
        snprintf(lines[0], sizeof(lines[0]), "%s", i18n_text(I18N_SYS_GOG_INFO1));
        snprintf(lines[1], sizeof(lines[1]), "%s", i18n_text(I18N_SYS_GOG_INFO2));
        snprintf(lines[2], sizeof(lines[2]), "%s", i18n_text(I18N_SYS_GOG_INFO3));
        snprintf(lines[3], sizeof(lines[3]), "%s", i18n_text(I18N_SYS_GOG_INFO4));
    }
    for (unsigned i = 0; i < 4; ++i) if (lines[i][0]) (void)ui_text_fit(c, UI_FONT_SMALL, lines[i], x, 452 + (float)i * 44, w, i == 3 && ready ? c->colors->muted : c->colors->text);
    if (lan && !expired && in->controller) {
        uint64_t remaining = g->expires_at - in->wall_seconds;
        if (remaining > 600) remaining = 600;
        char line[96];
        char time[16];
        snprintf(time, sizeof(time), "%u:%02u", (unsigned)(remaining / 60), (unsigned)(remaining % 60));
        if (g->lan_posts) I18N_FORMAT(line, sizeof(line), I18N_SYS_GOG_LAN_TIME_FAILED, I18N_ARG_STR("time", time), I18N_ARG_UINT("count", g->lan_posts));
        else I18N_FORMAT(line, sizeof(line), I18N_SYS_GOG_LAN_TIME, I18N_ARG_STR("time", time));
        (void)ui_text_fit(c, UI_FONT_SMALL, line, x, 640, w, c->colors->muted);
        ui_progress(c, dl_make_rect(x, 662, w, 6), (float)remaining / 600.0f, c->colors->accent);
    }
    unsigned focus = ui_scr_focus(in, NAV_GOG);
    for (unsigned i = 0; i < s->item_count && i < 3; ++i) {
        char value[64];
        const char *label = app_shell_item_label(s, in->model, i, value, sizeof(value));
        ui_button(c, dl_make_rect(x, 716 + (float)i * 84.0f, w, 70), label, value, !overlay && i == focus, s->items[i].enabled);
    }
    if (overlay) return;
    select_hints(c, in);
}

/* ---------- Konta (item 15: no provider is required; 1.4.3: each account with its download servers under it) ---------- */
void ui_scr_accounts(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay)
{
    (void)v;
    const AppShell *s = in->shell;
    ui_scr_top_bar(c, in, NULL);
    title(c, i18n_text(I18N_SYS_ACCOUNTS_TITLE), i18n_text(in->model->gog.feature == UI_FEATURE_READY ? I18N_SYS_ACCOUNTS_SUB_GOG : I18N_SYS_ACCOUNTS_SUB));
    unsigned focus = ui_scr_focus(in, NAV_ACCOUNTS), count = s->items_view == NAV_ACCOUNTS ? s->item_count : 0, block = 0;
    int servers = 0;
    for (unsigned i = 0; i < count; ++i) servers |= s->items[i].item == APP_ITEM_ACCOUNT_CDN;
    /* A provider block: its logo, the account row, then (with the update service) "Serwery pobierania" right under it. */
    float pitch = servers ? 196.0f : 150.0f, y = 330.0f;
    for (unsigned i = 0; i < count; ++i) {
        int item = s->items[i].item;
        char value[64];
        const char *label = app_shell_item_label(s, in->model, i, value, sizeof(value));
        if (item == APP_ITEM_ACCOUNT_CDN) {
            ui_button(c, dl_make_rect(UI_MARGIN_X + 190, y - pitch + 112, 900, 64), label, value, !overlay && i == focus, s->items[i].enabled);
            continue;
        }
        if (block == 3) break;
        unsigned provider = item == APP_ITEM_SET_GOG ? PROVIDER_GOG : item == APP_ITEM_SET_EPIC ? PROVIDER_EPIC : PROVIDER_STEAM;
        ui_panel(c, dl_make_rect(UI_MARGIN_X, y, 120, 120), UI_RADIUS_LARGE, c->colors->panel, 0.92f);
        ui_scr_rec(c, ui_provider_logo(c->dl, c->colors, provider, UI_MARGIN_X + 20, y + 20, 80, UI_ICON_STYLE_MONO));
        ui_button(c, dl_make_rect(UI_MARGIN_X + 150, y + (servers ? 6 : 15), 940, servers ? 92 : 90), label, value, !overlay && i == focus, s->items[i].enabled);
        y += pitch; ++block;
    }
    DlRect info = dl_make_rect(1300, 340, DL_VIRTUAL_WIDTH - 1300 - UI_MARGIN_X, servers ? 400 : 270);
    ui_panel(c, info, UI_RADIUS_LARGE, c->colors->panel, 0.6f);
    static const unsigned lines[] = {I18N_SYS_ACCOUNTS_INFO1, I18N_SYS_ACCOUNTS_INFO2, I18N_SYS_ACCOUNTS_INFO3, I18N_ACCOUNTS_CDN_INFO};
    for (unsigned i = 0; i < (servers ? 4u : 3u); ++i)
        (void)ui_text_wrap(c, UI_FONT_SMALL, i18n_text(lines[i]), info.x + 32, info.y + 62 + (float)i * 84, info.w - 64, 2, 34, i ? c->colors->muted : c->colors->text);
    if (overlay) return;
    back_hints(c, in, i18n_text(I18N_SYS_HINT_SELECT));
}

/* ---------- Połączenie ---------- */
void ui_scr_connection(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay)
{
    (void)v;
    const NetworkStatus *n = in->network;
    ui_scr_top_bar(c, in, NULL);
    int native = !n || n->native_backend;
    title(c, i18n_text(native ? I18N_SYS_CONNECTION_TITLE : I18N_SYS_CONNECTION_TITLE_MAC),
          i18n_text(native ? I18N_SYS_CONNECTION_SUB : I18N_SYS_CONNECTION_SUB_MAC));
    const char *status = i18n_text(I18N_SYS_COMMON_NO_DATA), *detail = "";
    char line[160] = "";
    if (n) {
        status = i18n_text(n->busy ? I18N_SYS_CONNECTION_CHECKING : n->pairing == PAIR_PENDING ? I18N_SYS_CONNECTION_APPROVE_ON_MAC :
                 n->pairing == PAIR_DENIED ? I18N_SYS_CONNECTION_PAIR_FOR_ACCESS :
                 n->pairing == PAIR_STORAGE_ERROR ? I18N_SYS_CONNECTION_PAIRING_UNREADABLE :
                 n->phase == NET_ERROR || n->phase == NET_TIMEOUT || n->phase == NET_BAD_RESPONSE || n->phase == NET_CERT_REJECTED ?
                     I18N_SYS_CONNECTION_MAC_UNREACHABLE :
                 n->pairing == PAIR_GRANTED || n->auth_state == 3 ? I18N_SYS_CONNECTION_CONSOLE_CONNECTED :
                 I18N_SYS_CONNECTION_CHOOSE);
        if (native) status = i18n_text(n->busy ? I18N_SYS_CONNECTION_CHECKING_STEAM : n->auth_state == 3 ? I18N_SYS_STEAM_STATE_ACTIVE :
                                       I18N_SYS_CONNECTION_SIGN_IN_GUARD);
        char code[7];
        snprintf(code, sizeof(code), "%.6s", n->pairing_code);
        if (n->pairing == PAIR_PENDING && !native) I18N_FORMAT(line, sizeof(line), I18N_SYS_CONNECTION_PAIRING_CODE, I18N_ARG_STR("code", code));
        else detail = i18n_text(native ? (n->session_store_error ? I18N_SYS_CONNECTION_SESSION_STORE_ERROR :
                                n->auth_state == 3 && n->session_memory_only ? I18N_SYS_CONNECTION_SESSION_MEMORY :
                                n->auth_state == 3 ? I18N_SYS_CONNECTION_SESSION_SAVED :
                                I18N_SYS_CONNECTION_SESSION_AFTER_GUARD)
                             : I18N_SYS_CONNECTION_PAIRING_ALLOWS);
        if (!line[0]) snprintf(line, sizeof(line), "%s", detail);
    }
    status_panel(c, dl_make_rect(UI_MARGIN_X, 320, 1680, 210), status, c->colors->accent, line, n && n->busy);
    const char *labels[4] = {i18n_text(native ? I18N_SYS_STEAM_BUTTON_CHECK : I18N_SYS_CONNECTION_BUTTON_ACCESS),
                             i18n_text(native ? I18N_SYS_CONNECTION_BUTTON_STEAM_SIGN_IN : I18N_SYS_CONNECTION_BUTTON_PAIR),
                             i18n_text(I18N_SYS_STEAM_TITLE), i18n_text(I18N_SYS_NETWORK_TITLE)};
    buttons(c, labels, NULL, 4, 2, UI_MARGIN_X, 600, 828, 96, 24, 24, ui_scr_focus(in, NAV_CONNECTION), !overlay);
    if (!overlay) back_hints(c, in, i18n_text(I18N_SYS_HINT_SELECT));
}

/* ---------- Diagnostyka sieci ---------- */
void ui_scr_network(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay)
{
    (void)v;
    const NetworkStatus *n = in->network;
    ui_scr_top_bar(c, in, NULL);
    unsigned focus = ui_scr_focus(in, NAV_NETWORK);
    int valid = n && n->phase >= NET_IDLE && n->phase <= NET_CANCELLED;
    char line[200];
    if (!n || n->native_backend) {
        title(c, i18n_text(I18N_SYS_NETWORK_TITLE), i18n_text(I18N_SYS_NETWORK_SUB));
        const char *state = i18n_text(!valid ? I18N_SYS_COMMON_NO_DATA : n->busy ? I18N_SYS_NETWORK_BUSY :
            n->phase == NET_CERT_REJECTED ? I18N_SYS_STEAM_CERT_FAILED :
            n->phase == NET_TIMEOUT ? I18N_SYS_NETWORK_TIMEOUT :
            n->phase == NET_ERROR || n->phase == NET_BAD_RESPONSE ? I18N_SYS_NETWORK_FAILED :
            n->phase == NET_CANCELLED ? I18N_SYS_NETWORK_CANCELLED : n->mode == 0 && n->phase == NET_READY ? I18N_SYS_NETWORK_STEAM_OK :
            n->auth_state == 3 ? I18N_SYS_STEAM_STATE_ACTIVE : I18N_SYS_NETWORK_NEEDS_GUARD);
        line[0] = 0;
        if (valid) I18N_FORMAT(line, sizeof(line), I18N_SYS_NETWORK_LAST_ATTEMPT, I18N_ARG_UINT("ms", n->elapsed_ms), I18N_ARG_INT("result", n->result),
                               I18N_ARG_UINT("tls", n->verify_flags),
                               I18N_ARG_STR("dns", i18n_text(n->dns_ok ? I18N_SYS_NETWORK_DNS_OK : n->phase == NET_IDLE ? I18N_SYS_NETWORK_DNS_UNCHECKED : I18N_SYS_NETWORK_DNS_ERROR)));
        status_panel(c, dl_make_rect(UI_MARGIN_X, 320, 1680, 210), state, c->colors->accent, line, valid && n->busy);
        const char *labels[4] = {i18n_text(I18N_SYS_NETWORK_BUTTON_STEAM), i18n_text(I18N_SYS_NETWORK_BUTTON_HTTPS), i18n_text(I18N_SYS_STEAM_BUTTON_RECONNECT),
                                 i18n_text(I18N_SYS_NETWORK_BUTTON_CANCEL)};
        buttons(c, labels, NULL, 4, 2, UI_MARGIN_X, 600, 828, 96, 24, 24, focus, !overlay);
    } else {
        static const unsigned phases[] = {I18N_SYS_NETWORK_PHASE_IDLE, I18N_SYS_NETWORK_PHASE_DNS, I18N_SYS_NETWORK_PHASE_CONNECT,
            I18N_SYS_NETWORK_PHASE_TLS, I18N_SYS_NETWORK_PHASE_WAIT, I18N_SYS_NETWORK_PHASE_READY,
            I18N_SYS_NETWORK_PHASE_CERT, I18N_SYS_NETWORK_PHASE_TIMEOUT, I18N_SYS_NETWORK_PHASE_BAD_RESPONSE,
            I18N_SYS_NETWORK_PHASE_ERROR, I18N_SYS_NETWORK_PHASE_CANCELLED};
        title(c, i18n_text(I18N_SYS_NETWORK_TITLE), i18n_text(I18N_SYS_NETWORK_SUB_MAC));
        ui_panel(c, dl_make_rect(UI_MARGIN_X, 320, 1680, 210), UI_RADIUS_LARGE, c->colors->panel, 0.92f);
        if (n->busy) ui_spinner(c, UI_MARGIN_X + 52, 378, 18);
        (void)ui_text_fit(c, UI_FONT_BODY, i18n_text(valid ? phases[n->phase] : I18N_SYS_COMMON_NO_DATA), UI_MARGIN_X + (n->busy ? 92 : 40), 392, 1560,
                          valid && n->phase == NET_READY ? c->colors->accent : c->colors->text);
        line[0] = 0;
        if (n->pairing >= PAIR_PENDING && n->pairing <= PAIR_STORAGE_ERROR) {
            static const unsigned pairing[] = {I18N_KEY_COUNT, I18N_SYS_NETWORK_PAIRING_CODE, I18N_SYS_NETWORK_PAIRING_GRANTED,
                I18N_SYS_NETWORK_PAIRING_DENIED, I18N_SYS_NETWORK_PAIRING_REVOKED, I18N_SYS_NETWORK_PAIRING_STORAGE};
            char code[7];
            snprintf(code, sizeof(code), "%.6s", n->pairing_code);
            I18N_FORMAT(line, sizeof(line), pairing[n->pairing], I18N_ARG_STR("code", code));
        } else if (n->contract_ok)
            I18N_FORMAT(line, sizeof(line), I18N_SYS_NETWORK_CONTRACT, I18N_ARG_UINT("items", n->contract_items),
                        I18N_ARG_UINT("zero", n->contract_zero_minutes), I18N_ARG_UINT("unknown", n->contract_unknown_minutes));
        (void)ui_text_fit(c, UI_FONT_SMALL, line, UI_MARGIN_X + 40, 446, 1600, c->colors->accent);
        I18N_FORMAT(line, sizeof(line), I18N_SYS_NETWORK_DETAILS,
                    I18N_ARG_STR("dns", i18n_text(n->dns_ok ? I18N_SYS_NETWORK_DNS_OK : n->phase == NET_IDLE || n->phase == NET_DNS ? I18N_SYS_NETWORK_DNS_WAITING :
                                                  I18N_SYS_NETWORK_DNS_ERROR)),
                    I18N_ARG_INT("dns_code", n->dns_code), I18N_ARG_UINT("ms", n->elapsed_ms), I18N_ARG_INT("result", n->result),
                    I18N_ARG_UINT("tls", n->verify_flags), I18N_ARG_UINT("moves", in->nav->moves), I18N_ARG_UINT("accepts", in->nav->accepts),
                    I18N_ARG_UINT("backs", in->nav->backs));
        (void)ui_text_fit(c, UI_FONT_SMALL, line, UI_MARGIN_X + 40, 494, 1600, c->colors->muted);
        const char *labels[8] = {i18n_text(I18N_SYS_NETWORK_BUTTON_CONTRACT), i18n_text(I18N_SYS_NETWORK_BUTTON_UNTRUSTED), i18n_text(I18N_SYS_NETWORK_BUTTON_TIMEOUT),
            i18n_text(I18N_SYS_NETWORK_BUTTON_CANCEL), i18n_text(I18N_SYS_NETWORK_BUTTON_PAIR), i18n_text(I18N_SYS_CONNECTION_BUTTON_ACCESS),
            i18n_text(I18N_SYS_NETWORK_BUTTON_UNPAIR), i18n_text(I18N_SYS_NETWORK_BUTTON_NO_RIGHTS)};
        buttons(c, labels, NULL, 8, 2, UI_MARGIN_X, 560, 828, 72, 24, 14, focus, !overlay);
    }
    if (!overlay) back_hints(c, in, i18n_text(I18N_SYS_HINT_RUN));
}

/* ---------- Ustawienia ---------- */
static const char *renderer_text(int backend)
{
    return i18n_text(backend == 0 ? I18N_SYS_SETTINGS_RENDERER_CPU : backend == 1 ? I18N_SYS_SETTINGS_RENDERER_GPU : backend == 2 ? I18N_SYS_SETTINGS_RENDERER_CPU_VULKAN :
           I18N_SYS_COMMON_NO_DATA);
}
/* Ustawienia (NAV_SETTINGS: the groups) and one group (NAV_SETTINGS_GROUP, 1.4.3 UX round): the same list with the description
 * of the focused row on the right. */
static void settings_list(UiCanvas *c, const UiFrameInput *in, int overlay, unsigned view)
{
    static const unsigned states[] = {I18N_SYS_SETTINGS_STATE_DEFAULT, I18N_SYS_SETTINGS_STATE_LOADED,
        I18N_SYS_SETTINGS_STATE_RECOVERED, I18N_SYS_SETTINGS_STATE_SAVED, I18N_SYS_SETTINGS_STATE_KEPT,
        I18N_SYS_SETTINGS_STATE_ERROR, I18N_SYS_SETTINGS_STATE_LOADING};
    const AppShell *s = in->shell;
    const UiModel *m = in->model;
    ui_scr_top_bar(c, in, NULL);
    int group = view == NAV_SETTINGS_GROUP;
    if (group) title(c, app_shell_settings_group_label(s->settings_group), i18n_text(I18N_SYS_SETTINGS_SUBTITLE));
    else title(c, i18n_text(I18N_SYS_TOPBAR_SETTINGS), i18n_text(I18N_SETTINGS_GROUPS_SUBTITLE));
    unsigned focus = ui_scr_focus(in, view);
    /* Up to eight rows end above the hint bar; a longer list scrolls with the focus, which stays one row above the last visible
     * one while rows follow. */
    unsigned count = s->item_count < APP_MENU_MAX ? s->item_count : APP_MENU_MAX, shown, first = 0;
    /* Under a dialog or a menu of its own the items are the dialog's: no rows drawn (items_view names the list they belong to;
     * 1.4.3 console: a test on items[0] blanked every label while the focus still moved through the rows). */
    if (s->items_view != view) count = 0;
    shown = count > 8 ? 8 : count;
    if (count > shown && focus + 2 > shown) first = focus + 2 - shown;
    if (first + shown > count) first = count - shown;
    float step = count > 7 ? 76.0f : 84.0f, height = count > 7 ? 64.0f : 70.0f;
    for (unsigned i = first; i < first + shown; ++i) {
        char value[64];
        const char *label = app_shell_item_label(s, m, i, value, sizeof(value));
        if (s->items[i].item == APP_ITEM_SET_START) snprintf(value, sizeof(value), "%s", ui_start_tile_label(in->settings_draft));
        DlRect row = dl_make_rect(UI_MARGIN_X, 320 + (float)(i - first) * step, 1000, height);
        ui_button(c, row, label, value, !overlay && i == focus, s->items[i].enabled);
        if (!group && s->items[i].index == APP_GROUP_RUNTIME && app_shell_runtime_reminder(s, m)) {
            const char *badge = i18n_text(I18N_RUNTIME_FETCH_AUTO_BADGE);
            float x = row.x + row.w - 56 - ui_text_measure(c, UI_FONT_SMALL, badge);
            (void)ui_badge(c, x, row.y + (height - 36) * 0.5f, badge, c->colors->overlay, c->colors->warning, 1.0f);
        }
    }
    if (count > shown) {   /* scroll bar: the visible part of the list */
        float track = (float)shown * step - (step - height), bar = track * (float)shown / (float)count;
        DlRect t = dl_make_rect(UI_MARGIN_X + 1016, 320, 6, track);
        ui_scr_rec(c, dl_rounded_rect(c->dl, t, 3, dl_rgba(c->colors->overlay, 0.6f)));
        ui_scr_rec(c, dl_rounded_rect(c->dl, dl_make_rect(t.x, t.y + (track - bar) * (float)first / (float)(count - shown), 6, bar), 3,
                                      dl_rgb(c->colors->muted)));
    }
    /* Description of the focused row. */
    DlRect panel = dl_make_rect(1170, 320, 630, 540);
    ui_panel(c, panel, UI_RADIUS_LARGE, c->colors->panel, 0.7f);
    int item = focus < s->item_count ? s->items[focus].item : APP_ITEM_NONE;
    const char *text = "", *extra = "";
    char line[160] = "", help[400] = "";
    int lan_on = 0;
    if (m->system.data_access.stage && (item == APP_ITEM_SET_TARGET || item == APP_ITEM_SET_RUNTIME ||
        item == APP_ITEM_SET_UPDATE || (item >= APP_ITEM_RT_DOWNLOAD && item <= APP_ITEM_RT_CANCEL) ||
        (item >= APP_ITEM_UPD_CHECK && item <= APP_ITEM_UPD_RESTART))) {
        ui_data_access_text(&m->system.data_access, -1, help, sizeof(help));
        text = help;
    } else if (item == APP_ITEM_SET_GROUP) {   /* 1.4.3: what the group holds */
        static const unsigned groups[APP_GROUP_COUNT] = {I18N_SETTINGS_GROUP_GENERAL_HELP, I18N_SETTINGS_GROUP_LIBRARY_HELP, I18N_SETTINGS_GROUP_GAMES_HELP,
            I18N_SETTINGS_GROUP_RUNTIME_HELP, I18N_SETTINGS_GROUP_APP_HELP};
        unsigned g = focus < s->item_count ? s->items[focus].index : 0;
        text = i18n_text(groups[g < APP_GROUP_COUNT ? g : 0]);
        if (g == APP_GROUP_GAMES) extra = i18n_text(I18N_SETTINGS_GROUP_GAMES_EXTRA);
    } else if (item == APP_ITEM_SET_GAME_UPDATES) text = i18n_text(I18N_SETTINGS_GAME_UPDATES_HELP);
    else if (item == APP_ITEM_OFFLINE) text = i18n_text(I18N_SETTINGS_OFFLINE_HELP);
    else if (item == APP_ITEM_SET_SWITCH_KEYS) {
        text = i18n_text(I18N_SETTINGS_SWITCH_KEYS_HELP);
        extra = i18n_text(I18N_SETTINGS_DEFAULTS_EXTRA);
    } else if (item == APP_ITEM_SET_HZ) {   /* 1.4.4 (docs/GAME_PROFILES.md "Wyjście 120 Hz") */
        text = i18n_text(m->prefs.refresh_120 ? I18N_HZ_SETTINGS_HELP_ON : I18N_HZ_SETTINGS_HELP_OFF);
        extra = i18n_text(I18N_HZ_SETTINGS_EXTRA);
    } else if (item == APP_ITEM_SET_LAN_WEB) {   /* 1.4.5 (docs/LAN_ACCESS.md): on = address, code, QR (drawn below) */
        lan_on = m->lan_web.state == UI_LAN_WEB_ON;
        text = lan_on || m->lan_web.state == UI_LAN_WEB_STOPPING ? "" : i18n_text(I18N_SETTINGS_LANWEB_HELP_OFF);
        extra = lan_on || m->lan_web.state == UI_LAN_WEB_STOPPING ? "" :
            i18n_text(m->lan_web.state == UI_LAN_WEB_FAILED ? I18N_SETTINGS_LANWEB_FAILED : I18N_SETTINGS_LANWEB_HTTP);
    } else if (item == APP_ITEM_SET_CLOUD) {
        text = i18n_text(m->prefs.cloud_unknown ? I18N_SETTINGS_CLOUD_HELP_UNKNOWN : m->prefs.cloud_off ? I18N_SETTINGS_CLOUD_HELP_OFF : I18N_SETTINGS_CLOUD_HELP_ON);
        extra = i18n_text(I18N_SETTINGS_CLOUD_EXTRA);
    } else if (item == APP_ITEM_SET_START) {
        text = i18n_text(I18N_SYS_SETTINGS_HELP_START);
        const SettingsStatus *st = in->settings;
        extra = !st ? "" : st->busy ? i18n_text(I18N_SYS_COMMON_SAVING) : st->state >= SETTINGS_DEFAULT && st->state <= SETTINGS_LOADING ? i18n_text(states[st->state]) : "";
    } else if (item == APP_ITEM_SET_TARGET) {
        text = i18n_text(I18N_SYS_SETTINGS_HELP_TARGET);
    } else if (item == APP_ITEM_SET_RENDERER) {
        text = i18n_text(I18N_SYS_SETTINGS_HELP_RENDERER);
        I18N_FORMAT(line, sizeof(line), m->gpu_build ? I18N_SYS_SETTINGS_RENDERER_NOW : I18N_SYS_SETTINGS_RENDERER_NOW_CPU_BUILD,
                    I18N_ARG_STR("renderer", renderer_text(m->renderer_backend)));
        extra = line;
    } else if (item == APP_ITEM_SET_TILES) {
        text = i18n_text(I18N_SYS_SETTINGS_HELP_TILES);
        if (m->tile_feature != UI_FEATURE_READY) extra = i18n_text(I18N_SYS_SETTINGS_TILES_UNAVAILABLE);
    } else if (item == APP_ITEM_SET_SYNC) {
        text = i18n_text(m->gog.feature == UI_FEATURE_READY ? I18N_SYS_SETTINGS_HELP_SYNC_GOG : I18N_SYS_SETTINGS_HELP_SYNC);
        extra = i18n_text(I18N_SYS_SETTINGS_SYNC_EXTRA);
    } else if (item == APP_ITEM_SET_COVERS) {
        text = i18n_text(I18N_SYS_SETTINGS_HELP_COVERS);
        const UiCoverBulk *b = &m->cover_bulk;
        if (b->state == UI_BULK_RUNNING) extra = i18n_text(I18N_SYS_SETTINGS_COVERS_RUNNING);
        else if (b->state == UI_BULK_DONE || b->state == UI_BULK_CANCELLED) {
            unsigned key = b->state == UI_BULK_DONE ? (b->skipped ? I18N_SYS_SETTINGS_COVERS_DONE_SKIPPED : I18N_SYS_SETTINGS_COVERS_DONE)
                                                    : (b->skipped ? I18N_SYS_SETTINGS_COVERS_STOPPED_SKIPPED : I18N_SYS_SETTINGS_COVERS_STOPPED);
            I18N_FORMAT(line, sizeof(line), key, I18N_ARG_UINT("done", b->done), I18N_ARG_UINT("total", b->total), I18N_ARG_UINT("failed", b->failed));
            extra = line;
        } else extra = i18n_text(I18N_SYS_SETTINGS_COVERS_IDLE);
    } else if (item == APP_ITEM_SET_CACHE) {
        text = i18n_text(I18N_SYS_SETTINGS_HELP_CACHE);
        extra = i18n_text(m->cache_clear == UI_CLEAR_FAILED ? I18N_SYS_SETTINGS_CACHE_FAILED : I18N_SYS_SETTINGS_CACHE_KEEPS);
    } else if (item == APP_ITEM_SET_DATA) {   /* docs/GAME_DATA_CLEANUP.md */
        text = i18n_text(I18N_SYS_SETTINGS_HELP_DATA);
        extra = i18n_text(I18N_SYS_SETTINGS_DATA_EXTRA);
    } else if (item == APP_ITEM_SET_SGDB_AUTO) {   /* docs/GAME_COVERS.md "SteamGridDB dla gier spoza Steam" */
        text = i18n_text(I18N_SYS_SETTINGS_HELP_SGDB_AUTO);
        extra = i18n_text(m->sgdb_key == UI_SGDB_KEY_NONE ? I18N_SYS_SETTINGS_SGDB_AUTO_NO_KEY : I18N_SYS_SETTINGS_SGDB_AUTO_MANUAL);
    } else if (item == APP_ITEM_SET_FAMILY) {
        text = i18n_text(I18N_FAMILY_HELP);
    } else if (item == APP_ITEM_SET_DLC_TAB) {   /* 2026-10-30: DLC install with their game */
        text = i18n_text(I18N_SYS_SETTINGS_HELP_DLC_TAB);
        extra = i18n_text(I18N_SYS_SETTINGS_DLC_TAB_EXTRA);
    } else if (item == APP_ITEM_SET_SGDB) {
        text = i18n_text(I18N_SYS_SETTINGS_HELP_SGDB);
        extra = i18n_text(m->sgdb_key == UI_SGDB_KEY_SAVED ? I18N_SYS_SETTINGS_SGDB_SAVED : I18N_SYS_SETTINGS_SGDB_NONE);
    } else if (item == APP_ITEM_SET_FPS_LIMIT) {   /* runtime .37 (docs/PERF_OVERLAY.md) */
        text = i18n_text(I18N_FPS_HELP_DEFAULT);
        extra = i18n_text(I18N_FPS_HELP_DEFAULT_EXTRA);
    } else if (item == APP_ITEM_SET_HUD_CORNER || item == APP_ITEM_SET_HUD_SIZE) {
        text = i18n_text(item == APP_ITEM_SET_HUD_CORNER ? I18N_PERF_HELP_CORNER : I18N_PERF_HELP_SIZE);
        extra = i18n_text(I18N_PERF_HELP_SETTINGS_EXTRA);
    } else if (item == APP_ITEM_SET_APP_LANGUAGE) {   /* docs/I18N.md: own file ui-lang.txt, applied at once */
        text = i18n_text(I18N_SETTINGS_APP_LANGUAGE_HELP);
        extra = i18n_text(I18N_SETTINGS_APP_LANGUAGE_EXTRA);
    } else if (item == APP_ITEM_SET_SOUNDS) {   /* docs/UI_SOUNDS.md */
        text = i18n_text(I18N_SYS_SETTINGS_HELP_SOUNDS);
    } else if (item == APP_ITEM_SET_THEME) {
        text = i18n_text(I18N_SETTINGS_THEME_HELP);
        extra = i18n_text(I18N_SETTINGS_THEME_EXTRA);
    } else if (item == APP_ITEM_SET_LIGHTBAR) {   /* 1.4.5 (docs/LIGHT_BAR.md) */
        text = i18n_text(m->prefs.ext_flags & UI_EXT_LIGHTBAR_OFF ? I18N_SETTINGS_LIGHTBAR_HELP_OFF : I18N_SETTINGS_LIGHTBAR_HELP_ON);
        extra = i18n_text(I18N_SETTINGS_LIGHTBAR_EXTRA);
    } else if (item == APP_ITEM_SET_VERSION) {
        text = i18n_text(I18N_SYS_SETTINGS_HELP_VERSION);
    } else if (item == APP_ITEM_SET_RUNTIME || item == APP_ITEM_RT_DOWNLOAD || item == APP_ITEM_RT_REPAIR || item == APP_ITEM_RT_CANCEL ||
               (item == APP_ITEM_UPD_RESTART && s->settings_group == APP_GROUP_RUNTIME)) {   /* 2026-12-13 (system_update.c) */
        char size[32], unpacked[32];
        app_shell_size_text(m->system.rt_zip, size); app_shell_size_text(m->system.rt_unpacked, unpacked);
        I18N_FORMAT(help, sizeof(help), I18N_RUNTIME_FETCH_HELP, I18N_ARG_STR("size", size), I18N_ARG_STR("unpacked", unpacked));
        text = help;
        extra = i18n_text(m->system.rt_state == UI_RTF_OTHER ? I18N_RUNTIME_FETCH_EXTRA_OTHER : I18N_RUNTIME_FETCH_EXTRA_REPAIR);
    } else if (item >= APP_ITEM_VALVE_ROW && item <= APP_ITEM_VALVE_CANCEL) {
        text = i18n_text(I18N_VALVE_HELP);
    } else if (item == APP_ITEM_SET_UPDATE || (item >= APP_ITEM_UPD_CHECK && item <= APP_ITEM_UPD_RESTART)) {
        text = i18n_text(I18N_APP_UPDATE_HELP);
    }
#ifdef APP_SHELL_LANGUAGE_ROW   /* app_shell.h with the "Język gier" row (wave 4 integration) */
    else if (item == APP_ITEM_SET_LANGUAGE) {
        text = i18n_text(I18N_SYS_SETTINGS_HELP_GAME_LANGUAGE);
        extra = i18n_text(I18N_SYS_SETTINGS_GAME_LANGUAGE_EXTRA);
    }
#endif
    if (m->prefs.state == UI_PREFS_READONLY && group && item != APP_ITEM_SET_START && item != APP_ITEM_SET_APP_LANGUAGE)
        extra = i18n_text(I18N_SYS_SETTINGS_PREFS_READONLY);
    (void)ui_text_wrap(c, UI_FONT_SMALL, text, panel.x + 32, panel.y + 60, panel.w - 64, 5, 40, c->colors->text);
    if (*extra) (void)ui_text_wrap(c, UI_FONT_SMALL, extra, panel.x + 32, panel.y + 300, panel.w - 64, 4, 40, c->colors->accent);
    if (lan_on) {   /* "Dostęp przez sieć" running: address, pairing code, QR of the address with the steps beside it, the state */
        const UiLanWeb *w = &m->lan_web;
        I18N_FORMAT(line, sizeof(line), I18N_SETTINGS_LANWEB_ADDRESS, I18N_ARG_STR("address", w->url));
        (void)ui_text_fit(c, UI_FONT_SMALL, line, panel.x + 32, panel.y + 60, panel.w - 64, c->colors->text);
        if (w->ftp_url[0] || w->ftp_unavailable) {
            if (w->ftp_unavailable) snprintf(line, sizeof(line), "%s", i18n_text(I18N_LAN_FTP_UNAVAILABLE));
            else {
                I18N_FORMAT(line, sizeof(line), I18N_LAN_FTP_ADDRESS, I18N_ARG_STR("address", w->ftp_url));
            }
            (void)ui_text_fit(c, UI_FONT_SMALL, line, panel.x + 32, panel.y + 100, panel.w - 64, c->colors->text);
        }
        int ftp_y = (w->ftp_url[0] || w->ftp_unavailable) ? 40 : 0;
        I18N_FORMAT(help, sizeof(help), I18N_SETTINGS_LANWEB_CODE, I18N_ARG_STR("code", w->code));
        (void)ui_text_fit(c, UI_FONT_BODY, help, panel.x + 32, panel.y + 120 + ftp_y, panel.w - 64, c->colors->accent);
        if (w->qr.size >= 21u && w->qr.size <= STEAM_QR_MAX_SIDE) draw_qr(c, &w->qr, dl_make_rect(panel.x + 32, panel.y + 150 + ftp_y, 230, 230));
        (void)ui_text_wrap(c, UI_FONT_SMALL, i18n_text(I18N_SETTINGS_LANWEB_HELP_ON), panel.x + 286, panel.y + 180 + ftp_y, panel.w - 318, 6, 38, c->colors->text);
        (void)ui_text_wrap(c, UI_FONT_SMALL, i18n_text(w->locked ? I18N_SETTINGS_LANWEB_LOCKED : w->ftp_uploading ? I18N_LAN_FTP_UPLOADING :
                           w->uploading ? I18N_SETTINGS_LANWEB_UPLOADING : w->ftp_url[0] ? I18N_LAN_FTP_PLAIN : I18N_SETTINGS_LANWEB_HTTP),
                           panel.x + 32, panel.y + 425, panel.w - 64, 3, 40, c->colors->accent);
    }
    if (overlay) return;
    if (item == APP_ITEM_SET_SGDB && m->sgdb_key == UI_SGDB_KEY_SAVED) {
        UiHint key[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_NEW_KEY)}, {{UI_ICON_SQUARE, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_DELETE_KEY)},
                        {{UI_ICON_OPTIONS, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_MENU)}, {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_BACK)}};
        ui_scr_finish(c, in, key, 4);
        return;
    }
    if (item == APP_ITEM_SET_GROUP || item == APP_ITEM_SET_GAME_UPDATES || item == APP_ITEM_OFFLINE ||
        (item >= APP_ITEM_RT_DOWNLOAD && item <= APP_ITEM_UPD_RESTART)) {   /* opens a screen / runs an action */
        UiHint act[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_HINT_SELECT)}, {{UI_ICON_OPTIONS, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_MENU)},
                        {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_BACK)}};
        ui_scr_finish(c, in, act, 3);
        return;
    }
    if (item == APP_ITEM_SET_COVERS || item == APP_ITEM_SET_CACHE || item == APP_ITEM_SET_DATA) {   /* actions, no value to step */
        UiHint act[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(item == APP_ITEM_SET_CACHE || item == APP_ITEM_SET_DATA ? I18N_SYS_HINT_CLEAR : m->cover_bulk.state == UI_BULK_RUNNING ? I18N_SYS_HINT_STOP : I18N_SYS_HINT_DOWNLOAD)},
                        {{UI_ICON_OPTIONS, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_MENU)}, {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_BACK)}};
        ui_scr_finish(c, in, act, 3);
        return;
    }
    if (item == APP_ITEM_VALVE_ROW || item == APP_ITEM_SET_VERSION || item == APP_ITEM_SET_RUNTIME || item == APP_ITEM_SET_UPDATE) {   /* information only (docs/VERSIONING.md) */
        UiHint info[] = {{{UI_ICON_OPTIONS, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_MENU)}, {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_BACK)}};
        ui_scr_finish(c, in, info, 2);
        return;
    }
    UiHint hints[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_CHANGE)}, {{UI_ICON_DPAD_HORIZONTAL, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_VALUE)},
                      {{UI_ICON_OPTIONS, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_MENU)}, {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_BACK)}};
    ui_scr_finish(c, in, hints, 4);
}

void ui_scr_settings(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay) { (void)v; settings_list(c, in, overlay, NAV_SETTINGS); }
void ui_scr_settings_group(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay) { (void)v; settings_list(c, in, overlay, NAV_SETTINGS_GROUP); }

/* ---------- Klawiatura wyszukiwania ---------- */
/* Texts of both keyboards (docs/TEXT_INPUT.md), kept together for the later translation catalogue. */
static const struct {
    unsigned type, caret, erase, space, clear, search, save, cancel, steam, shift, limit;
} kbd_text = {I18N_SYS_KEYBOARD_TYPE, I18N_SYS_KEYBOARD_CARET, I18N_SYS_HINT_DELETE, I18N_SYS_KEYBOARD_SPACE, I18N_SYS_HINT_CLEAR, I18N_SYS_HINT_SEARCH,
              I18N_SYS_KEYBOARD_SAVE, I18N_SYS_HINT_CANCEL, I18N_SYS_KEYBOARD_FROM_STEAM, I18N_SYS_KEYBOARD_SHIFT, I18N_SYS_KEYBOARD_LIMIT};
/* Text field with a blinking caret inside the text (byte offset cursor); a long text is shown from where the caret fits. */
static void keyboard_field(UiCanvas *c, const UiFrameInput *in, const char *draft, unsigned cursor, const char *placeholder)
{
    DlRect field = dl_make_rect(UI_MARGIN_X, 306, 1680, 76);
    ui_scr_rec(c, dl_bordered_rect(c->dl, field, UI_RADIUS_MEDIUM, dl_rgb(c->colors->panel), 2, dl_rgb(c->colors->accent)));
    if (draft[0]) {
        size_t at = text_caret(draft, cursor), first = at;
        float width = 0.0f;
        while (first) {   /* characters left of the caret while they fit */
            size_t prev = first - 1;
            while (prev && ((unsigned char)draft[prev] & 0xc0u) == 0x80u) --prev;
            char one[8] = {0};
            memcpy(one, draft + prev, first - prev < sizeof(one) - 1 ? first - prev : sizeof(one) - 1);
            float w = ui_text_measure(c, UI_FONT_BODY, one);
            if (width + w > 1500.0f) break;
            width += w; first = prev;
        }
        char before[TEXT_EDITOR_BYTES + 1];
        size_t n = at - first < sizeof(before) - 1 ? at - first : sizeof(before) - 1;
        memcpy(before, draft + first, n); before[n] = 0;
        float x = field.x + 32;
        if (first) x += ui_text(c, UI_FONT_BODY, "…", x, field.y + 52, c->colors->muted);
        (void)ui_text_fit(c, UI_FONT_BODY, draft + first, x, field.y + 52, field.x + field.w - 24 - x, c->colors->text);
        float caret = x + (n ? ui_text_measure(c, UI_FONT_BODY, before) : 0.0f);
        if ((in->now / 500u) % 2u == 0) ui_scr_rec(c, dl_rect(c->dl, dl_make_rect(caret + (draft[at] ? -2.0f : 4.0f), field.y + 18, 3, 42), dl_rgb(c->colors->accent)));
    } else (void)ui_text(c, UI_FONT_BODY, placeholder, field.x + 32, field.y + 52, c->colors->muted);
}
/* "R3 Shift" left of x (right edge) on the status line: accent while the one-shot Shift is on. Returns its width. */
static float shift_badge(UiCanvas *c, float x, float baseline, int on)
{
    float w = ui_text_aligned(c, UI_FONT_SMALL, i18n_text(kbd_text.shift), x, baseline, UI_ALIGN_RIGHT, on ? c->colors->accent : c->colors->muted);
    float iw = ui_icon_width(UI_ICON_R3, 30);
    ui_scr_rec(c, ui_icon_draw(c->dl, c->colors, UI_ICON_R3, x - w - 10 - iw, baseline - 25, 30, on ? UI_ICON_STYLE_COLOR : UI_ICON_STYLE_MONO));
    return w + 10 + iw;
}
/* The 5x10 keys and the action row of the search keyboard; page < 0: search labels, else text_key_label(page).
 * shift: character keys show the case they will type. */
static void keyboard_keys(UiCanvas *c, unsigned focus, int overlay, int page, int shift, int find)
{
    for (unsigned key = 0; key < SEARCH_KEY_COUNT; ++key) {
        int action = key >= SEARCH_SPACE;
        unsigned col = action ? key - SEARCH_SPACE : key % 10u, row = action ? 5u : key / 10u;
        float w = action ? 320.0f : 150.0f, x = UI_MARGIN_X + (float)col * (action ? 340.0f : 170.0f);
        float y = action ? 826.0f : 406.0f + (float)row * 80.0f, h = 66.0f;
        DlRect r = dl_make_rect(x, y, w, h);
        int focused = !overlay && key == focus;
        if (focused) ui_focus_ring(c, r, UI_RADIUS_MEDIUM);
        uint32_t fill = focused ? c->colors->selected : key == SEARCH_APPLY ? c->colors->apply : c->colors->panel;
        ui_scr_rec(c, dl_rounded_rect(c->dl, r, UI_RADIUS_MEDIUM, dl_rgb(fill)));
        const char *label = page < 0 ? search_key_label(key) : text_key_label((unsigned)page, key);
        if (find && key == SEARCH_APPLY) label = i18n_text(I18N_SYS_HINT_SEARCH);
        if (shift && !action) label = text_case_swap(label);
        int role = action ? UI_FONT_SMALL : UI_FONT_BODY;
        (void)ui_text_aligned(c, role, label, x + 0.5f * w, y + (action ? 44.0f : 48.0f), UI_ALIGN_CENTER, c->colors->text);
    }
}
/* Footer of both keyboards: cross types, L2/R2 caret, L1 erase, R1 space, triangle clear, L3 next page (text only),
 * square restores the detected launch arguments ("Ze Steam", "Wykryte"; square = its key, 0 none), Options applies, circle
 * cancels. At most UI_HINT_LIMIT. */
static void keyboard_hints(UiCanvas *c, const UiFrameInput *in, const char *next_page, unsigned square, const char *apply)
{
    UiHint hints[UI_HINT_LIMIT];
    unsigned h = 0;
    int steam = square != 0;
    if (!steam || !next_page) hints[h++] = (UiHint){{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(kbd_text.type)};
    hints[h++] = (UiHint){{UI_ICON_L2, UI_ICON_R2}, i18n_text(kbd_text.caret)};
    hints[h++] = (UiHint){{UI_ICON_L1, UI_ICON_NONE}, i18n_text(kbd_text.erase)};
    hints[h++] = (UiHint){{UI_ICON_R1, UI_ICON_NONE}, i18n_text(kbd_text.space)};
    hints[h++] = (UiHint){{UI_ICON_TRIANGLE, UI_ICON_NONE}, i18n_text(kbd_text.clear)};
    if (next_page) hints[h++] = (UiHint){{UI_ICON_L3, UI_ICON_NONE}, next_page};
    if (steam) hints[h++] = (UiHint){{UI_ICON_SQUARE, UI_ICON_NONE}, i18n_text(square)};
    hints[h++] = (UiHint){{UI_ICON_OPTIONS, UI_ICON_NONE}, apply};
    if (h < UI_HINT_LIMIT) hints[h++] = (UiHint){{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(kbd_text.cancel)};
    ui_scr_finish(c, in, hints, h);
}
void ui_scr_search(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay)
{
    (void)v;
    const SearchEditor *e = &in->shell->search;
    ui_scr_top_bar(c, in, i18n_text(I18N_SYS_TOPBAR_LIBRARY));
    title(c, i18n_text(I18N_SYS_SEARCH_TITLE), i18n_text(I18N_SYS_SEARCH_SUBTITLE));
    char count[32];
    snprintf(count, sizeof(count), "%u / %u", search_characters(e->draft), (unsigned)SEARCH_MAX_CHARACTERS);
    float right = DL_VIRTUAL_WIDTH - UI_MARGIN_X;
    right -= ui_text_aligned(c, UI_FONT_SMALL, count, right, 280, UI_ALIGN_RIGHT, e->limited ? c->colors->warning : c->colors->muted) + 36;
    (void)shift_badge(c, right, 280, e->shift);
    keyboard_field(c, in, e->draft, e->cursor, i18n_text(I18N_SYS_SEARCH_PLACEHOLDER));
    keyboard_keys(c, ui_scr_focus(in, NAV_SEARCH), overlay, -1, e->shift, 0);
    if (e->limited) (void)ui_text_fit(c, UI_FONT_SMALL, i18n_text(kbd_text.limit), UI_MARGIN_X + 4, 936, 1200, c->colors->warning);
    c->animating |= UI_ANIMATING_AMBIENT; /* caret blink */
    if (overlay) return;
    keyboard_hints(c, in, NULL, 0u, i18n_text(kbd_text.search));
}

/* ---------- Profil sterowania ---------- */
static UiIcon slot_icon(unsigned slot)
{
    static const UiIcon icons[UI_BIND_BUTTONS] = {UI_ICON_CROSS, UI_ICON_CIRCLE, UI_ICON_SQUARE, UI_ICON_TRIANGLE, UI_ICON_L1,
        UI_ICON_R1, UI_ICON_L2, UI_ICON_R2, UI_ICON_L3, UI_ICON_R3, UI_ICON_DPAD_UP, UI_ICON_DPAD_DOWN, UI_ICON_DPAD_LEFT,
        UI_ICON_DPAD_RIGHT, UI_ICON_OPTIONS, UI_ICON_CREATE, UI_ICON_TOUCHPAD};
    if (slot < UI_BIND_BUTTONS) return icons[slot];
    return slot < UI_BIND_BUTTONS + 4u ? UI_ICON_LEFT_STICK : UI_ICON_RIGHT_STICK;
}
static void chevrons(UiCanvas *c, float right, float width, float y)
{
    /* small left/right arrows around a value that left/right changes */
    ui_scr_rec(c, dl_triangle(c->dl, dl_make_rect(right - width - 30, y - 9, 14, 18), dl_rgb(c->colors->accent), 0, -1.5707963f));
    ui_scr_rec(c, dl_triangle(c->dl, dl_make_rect(right + 12, y - 9, 14, 18), dl_rgb(c->colors->accent), 0, 1.5707963f));
}
/* Note under the help text when the installed runtime ignores the row (capability not declared). */
const char *ui_profile_runtime_note(const UiModel *m, unsigned row)
{
    /* Runtime .5 rows (shown only with their capability, docs/GAME_PAD.md section 8). */
    int dualsense = m->profile.mode == GAME_INPUT_DUALSENSE || m->profile.mode == GAME_INPUT_PLAYSTATION;   /* HID pad modes */
    if ((row == APP_PROFILE_TRIGGER_RUMBLE || row == APP_PROFILE_TRIGGER_RESISTANCE) && dualsense)
        return i18n_text(I18N_SYS_CONTROLS_NOTE_DS_TRIGGERS);
    if (row == APP_PROFILE_LIGHT_BAR && dualsense) return i18n_text(I18N_SYS_CONTROLS_NOTE_DS_LIGHT_BAR);
    if (row == APP_PROFILE_SWITCH_PRESET && (dualsense || m->profile.mode == GAME_INPUT_XINPUT) &&
        m->runtime_pad_switch && m->profile.pad_switch && (m->runtime_caps & UI_RUNTIME_CAP_OVERLAY) &&
        game_overlay_enabled(m->profile.overlay, (m->profile.graphics ? m->profile.graphics : m->profile.detected_graphics) == GAME_GRAPHICS_DXVK,
                             m->runtime_caps & UI_RUNTIME_CAP_HUD, m->profile.env, m->profile.env_count))
        return i18n_text(I18N_PAD_SWITCH_NOTE);
    if (row == APP_PROFILE_SWITCH_PRESET && dualsense)
        return i18n_text(I18N_SYS_CONTROLS_NOTE_DS_SWITCH);
    /* Keyboard / mixed modes: the profile's own key lines win over switch_preset (patch 0020), so build_spec leaves it out. */
    if (row == APP_PROFILE_SWITCH_PRESET && (m->profile.mode == GAME_INPUT_KEYBOARD_MOUSE || m->profile.mode == GAME_INPUT_MIXED))
        return i18n_text(I18N_SYS_CONTROLS_NOTE_SWITCH_KEYS);
    /* "Z profilu" with Ustawienia's "Klawisze po Create + trójkąt" naming keys: that layout (the row's value says which), no fallback */
    if (row == APP_PROFILE_SWITCH_PRESET && m->profile.switch_preset == GAME_SWITCH_PRESET_PROFILE &&
        !(m->prefs.switch_keys && m->prefs.switch_keys < UI_SWITCH_KEYS_COUNT) &&
        (m->profile.preset == GAME_PRESET_XINPUT || (m->profile.preset == GAME_PRESET_CUSTOM &&
         (m->profile.mode == GAME_INPUT_XINPUT || dualsense))))   /* own keys: only a pad mode drops them */
        return i18n_text(I18N_SYS_CONTROLS_NOTE_SWITCH_ARROWS);
    if (row >= APP_PROFILE_ROWS) return "";
    if (row == APP_PROFILE_MODE && dualsense && m->runtime_caps_known && (m->runtime_caps & UI_RUNTIME_CAP_DS_EXTRAS))
        return i18n_text(I18N_SYS_CONTROLS_NOTE_HAPTICS);
    /* A pad mode is the pad alone (runtime_preset_dropped, game_launch): keys and the cursor only in the other modes. */
    int tuning = row == APP_PROFILE_DEADZONE || row == APP_PROFILE_TRIGGER || row == APP_PROFILE_RUMBLE;
    if (row >= APP_PROFILE_MOUSE && !tuning && row < APP_PROFILE_ROWS &&
        (m->profile.mode == GAME_INPUT_XINPUT || dualsense))
        return i18n_text(I18N_SYS_CONTROLS_NOTE_PAD_ONLY);
    if (!m->runtime_caps_known) return "";
    /* Runtime .6 mouse values (side buttons, wheel) of a profile saved earlier: build_spec leaves them out (runtime.failed 863). */
    if (row >= APP_PROFILE_FIXED && row < APP_PROFILE_ROWS && game_binding_mouse_wheel(m->profile.bindings[row - APP_PROFILE_FIXED]) &&
        !(m->runtime_caps & UI_RUNTIME_CAP_MOUSE_WHEEL))
        return i18n_text(I18N_SYS_CONTROLS_NOTE_RUNTIME6);
    if (row == APP_PROFILE_MODE && m->profile.mode == GAME_INPUT_DUALSENSE && !(m->runtime_caps & UI_RUNTIME_CAP_DUALSENSE))
        return i18n_text(I18N_SYS_CONTROLS_NOTE_NO_DUALSENSE);
    if (tuning && !(m->runtime_caps & UI_RUNTIME_CAP_DEADZONE))
        return i18n_text(I18N_SYS_CONTROLS_NOTE_RUNTIME4);
    if (row >= APP_PROFILE_FIXED + UI_BIND_BUTTONS && !(m->runtime_caps & UI_RUNTIME_CAP_STICK_KEYS))
        return i18n_text(I18N_SYS_CONTROLS_NOTE_NO_STICK_KEYS);
    return "";
}
static const char *profile_help(const UiProfileEdit *p, unsigned row)
{
    static const unsigned modes[] = {I18N_SYS_CONTROLS_HELP_MODE_XINPUT, I18N_SYS_CONTROLS_HELP_MODE_DUALSENSE, I18N_SYS_CONTROLS_HELP_MODE_KEYBOARD,
        I18N_SYS_CONTROLS_HELP_MODE_MIXED, I18N_SYS_CONTROLS_HELP_MODE_PLAYSTATION};
    if (row == APP_PROFILE_MODE)
        return p->input_auto ? i18n_text(I18N_SYS_CONTROLS_HELP_MODE_AUTO) : p->mode < 5 ? i18n_text(modes[p->mode]) : "";
    if (row == APP_PROFILE_PAD_SWITCH) return i18n_text(I18N_PAD_SWITCH_HELP);
    if (row == APP_PROFILE_PLAYERS) return i18n_text(I18N_SYS_CONTROLS_HELP_PLAYERS);
    if (row == APP_PROFILE_PRESET) return i18n_text(I18N_SYS_CONTROLS_HELP_PRESET);
    if (row == APP_PROFILE_MOUSE) return i18n_text(I18N_SYS_CONTROLS_HELP_MOUSE);
    if (row == APP_PROFILE_SPEED) return i18n_text(I18N_SYS_CONTROLS_HELP_SPEED);
    if (row == APP_PROFILE_DEADZONE) return i18n_text(I18N_SYS_CONTROLS_HELP_DEADZONE);
    if (row == APP_PROFILE_TRIGGER) return i18n_text(I18N_SYS_CONTROLS_HELP_TRIGGER);
    if (row == APP_PROFILE_RUMBLE) return i18n_text(I18N_SYS_CONTROLS_HELP_RUMBLE);
    /* 1.4.5: the in-game menu takes the triggers' effect off (fork 0117); "Jak konsola" = the cover's colour (docs/GAME_PAD.md) */
    if (row == APP_PROFILE_TRIGGER_RUMBLE) return i18n_text(I18N_PROFILE_TRIGGER_HELP_RUMBLE);
    if (row == APP_PROFILE_TRIGGER_RESISTANCE) return i18n_text(I18N_PROFILE_TRIGGER_HELP_RESISTANCE);
    if (row == APP_PROFILE_LIGHT_BAR) return i18n_text(I18N_PROFILE_LIGHTBAR_HELP);
    if (row == APP_PROFILE_SWITCH_PRESET) return i18n_text(I18N_SYS_CONTROLS_HELP_SWITCH_PRESET);
    if (row >= APP_PROFILE_FIXED && row < APP_PROFILE_ROWS && game_binding_mouse_wheel(p->bindings[row - APP_PROFILE_FIXED]))
        return i18n_text(row >= APP_PROFILE_FIXED + UI_BIND_BUTTONS ? I18N_SYS_CONTROLS_HELP_WHEEL_STICK : I18N_SYS_CONTROLS_HELP_WHEEL_BUTTON);
    if (row >= APP_PROFILE_FIXED + UI_BIND_BUTTONS) return i18n_text(I18N_SYS_CONTROLS_HELP_STICK_KEY);
    return i18n_text(I18N_SYS_CONTROLS_HELP_BUTTON_KEY);
}
/* Save state of the profile at the bottom of a help panel. */
static void profile_state_line(UiCanvas *c, const UiProfileEdit *p, DlRect panel)
{
    const char *state = i18n_text(p->state == UI_PROFILE_SAVING ? I18N_SYS_COMMON_SAVING :
                        p->dirty ? I18N_SYS_PROFILE_STATE_DIRTY :
                        p->existed ? I18N_SYS_PROFILE_STATE_SAVED : I18N_SYS_PROFILE_STATE_DEFAULT);
    (void)ui_text_wrap(c, UI_FONT_SMALL, state, panel.x + 32, panel.y + panel.h - 70, panel.w - 64, 2, 38,
                       p->dirty ? c->colors->warning : c->colors->accent);
}
const char *ui_profile_cross_hint(const UiProfileEdit *p, unsigned row)
{
    if (!p) return "";
    if (p->state == UI_PROFILE_FAILED) return i18n_text(I18N_SYS_HINT_RESTORE_DEFAULTS);
    if (p->state != UI_PROFILE_READY && p->state != UI_PROFILE_SAVING) return "";
    if (row >= APP_PROFILE_FIXED && row < APP_PROFILE_ROWS) return i18n_text(I18N_SYS_HINT_CHOOSE_KEY);
    /* Speed, dead zones and percentages change with left/right only (app_shell profile_row). */
    return row == APP_PROFILE_MODE || row == APP_PROFILE_PRESET || row == APP_PROFILE_MOUSE || row == APP_PROFILE_LIGHT_BAR ||
           row == APP_PROFILE_SWITCH_PRESET || row == APP_PROFILE_PAD_SWITCH ? i18n_text(I18N_SYS_HINT_CHANGE) : "";
}
void ui_scr_profile(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay)
{
    const UiModel *m = in->model;
    const UiProfileEdit *p = &m->profile;
    ui_scr_top_bar(c, in, i18n_text(I18N_SYS_TOPBAR_GAME_PROFILE));
    const char *name = game_name(m, p->appid ? p->appid : in->shell->game_appid);
    (void)ui_text(c, UI_FONT_POLISH, i18n_text(I18N_SYS_CONTROLS_TITLE), UI_MARGIN_X, 230, c->colors->text);
    if (name[0]) (void)ui_text_fit(c, UI_FONT_SMALL, name, UI_MARGIN_X + 4, 280, 1040, c->colors->muted);
    DlRect area = dl_make_rect(UI_MARGIN_X, 306, 1060, 582); /* 8 rows of 74 px */
    /* Visible rows (runtime .5 rows only with their capability) -> logical APP_PROFILE_* rows. */
    unsigned rows = app_shell_profile_rows(m), focus = app_shell_profile_logical(m, ui_scr_focus(in, NAV_PROFILE));
    int ready = p->state == UI_PROFILE_READY || p->state == UI_PROFILE_SAVING;
    if (p->state == UI_PROFILE_FAILED)
        ui_message(c, area, i18n_text(I18N_SYS_PROFILE_LOAD_FAILED), i18n_text(I18N_SYS_PROFILE_LOAD_FAILED_BODY), 0);
    else if (!ready) ui_message(c, area, i18n_text(I18N_SYS_PROFILE_LOADING), NULL, 1);
    else {
        float scroll = ui_anim_step(&v->list, in->now, &c->animating);
        ui_scr_rec(c, dl_push_clip(c->dl, dl_make_rect(0, area.y - 8, DL_VIRTUAL_WIDTH, area.h + 14)));
        unsigned first = (unsigned)scroll;
        for (unsigned shown = first; shown < rows && shown < first + 10u; ++shown) {
            float y = area.y + ((float)shown - scroll) * 74.0f;
            if (y > area.y + area.h || y + 64 < area.y) continue;
            unsigned row = app_shell_profile_logical(m, shown);
            DlRect r = dl_make_rect(area.x, y, area.w, 64);
            int focused = !overlay && row == focus;
            if (focused) ui_focus_ring(c, r, UI_RADIUS_MEDIUM);
            ui_scr_rec(c, dl_rounded_rect(c->dl, r, UI_RADIUS_MEDIUM, dl_rgb(focused ? c->colors->selected : c->colors->panel)));
            char value[64];
            const char *label = app_shell_profile_row(m, row, value, sizeof(value));
            float x = r.x + 28;
            if (APP_PROFILE_IS_BINDING(row)) {
                UiIcon icon = slot_icon(row - APP_PROFILE_FIXED);
                ui_scr_rec(c, ui_icon_draw(c->dl, c->colors, icon, r.x + 20, r.y + 12, 40, UI_ICON_STYLE_COLOR));
                x = r.x + 30 + ui_icon_width(icon, 40);
            }
            (void)ui_text_fit(c, UI_FONT_BODY, label, x, r.y + 46, 560, c->colors->text);
            uint16_t binding = APP_PROFILE_IS_BINDING(row) ? p->bindings[row - APP_PROFILE_FIXED] : 1u;
            float w = ui_text_aligned(c, UI_FONT_BODY, value, r.x + r.w - 56, r.y + 46, UI_ALIGN_RIGHT,
                                      binding ? c->colors->accent : c->colors->muted);
            if (focused && !APP_PROFILE_IS_BINDING(row)) chevrons(c, r.x + r.w - 56, w, r.y + 32);
        }
        dl_pop_clip(c->dl);
        float track = area.h, thumb = track * 8.0f / (float)rows, max = (float)(rows - 8u);
        float pos = scroll / max;
        if (pos > 1.0f) pos = 1.0f;
        ui_scr_rec(c, dl_rounded_rect(c->dl, dl_make_rect(area.x + area.w + 14, area.y, 8, track), 4, dl_rgba(c->colors->text, 0.12f)));
        ui_scr_rec(c, dl_rounded_rect(c->dl, dl_make_rect(area.x + area.w + 14, area.y + (track - thumb) * pos, 8, thumb), 4,
                                      dl_rgba(c->colors->text, 0.6f)));
    }
    DlRect panel = dl_make_rect(1240, 306, 560, 582);
    ui_panel(c, panel, UI_RADIUS_LARGE, c->colors->panel, 0.7f);
    if (ready) {
        char value[64];
        const char *label = app_shell_profile_row(m, focus, value, sizeof(value));
        (void)ui_text_fit(c, UI_FONT_BODY, label, panel.x + 32, panel.y + 64, panel.w - 64, c->colors->text);
        (void)ui_text_wrap(c, UI_FONT_SMALL, profile_help(p, focus), panel.x + 32, panel.y + 120, panel.w - 64, 7, 38, c->colors->muted);
        const char *note = ui_profile_runtime_note(m, focus);
        if (*note) (void)ui_text_wrap(c, UI_FONT_SMALL, note, panel.x + 32, panel.y + 300, panel.w - 64, 3, 38, c->colors->warning);
        profile_state_line(c, p, panel);
    }
    if (overlay) return;
    int binding_row = ready && APP_PROFILE_IS_BINDING(focus);
    UiHint hints[5];
    unsigned h = 0;
    const char *cross = ui_profile_cross_hint(p, focus);
    if (*cross) hints[h++] = (UiHint){{UI_ICON_CROSS, UI_ICON_NONE}, cross};
    if (ready) {
        if (binding_row) hints[h++] = (UiHint){{UI_ICON_SQUARE, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_CLEAR)};
        else hints[h++] = (UiHint){{UI_ICON_DPAD_HORIZONTAL, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_VALUE)};
    }
    hints[h++] = (UiHint){{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_BACK)};
    ui_scr_finish(c, in, hints, h);
}
void ui_scr_keys(UiCanvas *c, const UiFrameInput *in)
{
    const UiModel *m = in->model;
    unsigned slot = in->shell->bind_slot < UI_BIND_COUNT ? in->shell->bind_slot : 0;
    /* 6 rows of keys; the runtime .6 mouse row (side buttons, wheel) only with the mouse_wheel capability. */
    unsigned keys = app_shell_key_count(m), key_rows = (keys + NAV_KEY_COLUMNS - 1u) / NAV_KEY_COLUMNS;
    DlRect r = dialog(c, 1560, 680.0f + (float)(key_rows > 6u ? key_rows - 6u : 0u) * 78.0f);
    (void)ui_text(c, UI_FONT_POLISH, i18n_text(I18N_SYS_CONTROLS_KEYS_TITLE), r.x + 48, r.y + 84, c->colors->text);
    char line[96], current[32];
    app_shell_binding_label(m->profile.bindings[slot], current, sizeof(current));
    I18N_FORMAT(line, sizeof(line), I18N_SYS_CONTROLS_KEY_CURRENT, I18N_ARG_STR("button", app_shell_profile_row(NULL, APP_PROFILE_FIXED + slot, NULL, 0)),
                I18N_ARG_STR("key", current));
    (void)ui_text_fit(c, UI_FONT_SMALL, line, r.x + 52, r.y + 130, r.w - 104, c->colors->muted);
    int current_index = app_shell_key_index(m->profile.bindings[slot]);
    unsigned focus = in->nav->exit_choice;
    float x0 = r.x + 0.5f * (r.w - (float)NAV_KEY_COLUMNS * 132.0f + 12.0f), y0 = r.y + 168;
    for (unsigned i = 0; i < keys; ++i) {
        DlRect k = dl_make_rect(x0 + (float)(i % NAV_KEY_COLUMNS) * 132.0f, y0 + (float)(i / NAV_KEY_COLUMNS) * 78.0f, 120, 66);
        int focused = i == focus;
        if (focused) ui_focus_ring(c, k, UI_RADIUS_SMALL);
        if ((int)i == current_index && !focused)
            ui_scr_rec(c, dl_bordered_rect(c->dl, k, UI_RADIUS_SMALL, dl_rgb(c->colors->panel), 2, dl_rgb(c->colors->accent)));
        else ui_scr_rec(c, dl_rounded_rect(c->dl, k, UI_RADIUS_SMALL, dl_rgb(focused ? c->colors->selected : c->colors->panel)));
        const char *label = app_shell_key_label(i);
        int role = strlen(label) <= 3 ? UI_FONT_BODY : UI_FONT_SMALL;
        (void)ui_text_aligned(c, role, label, k.x + 0.5f * k.w, k.y + (role == UI_FONT_BODY ? 48.0f : 44.0f), UI_ALIGN_CENTER,
                              c->colors->text);
    }
    UiHint hints[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_ASSIGN)}, {{UI_ICON_DPAD, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_KEY)},
                      {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_CANCEL)}};
    ui_scr_finish(c, in, hints, 3);
}

/* ---------- Profil gry: hub, wybór pliku/folderu, opcje runtime, edycja tekstu ---------- */
typedef const char *(*UiRowText)(const UiFrameInput *in, unsigned row, char *value, size_t capacity, int *enabled, int *values);
/* Rows of 64 px every 74 px in area (scrolled with v->list when scroll), focus ring, label left, value right
 * (accent; muted when disabled), chevrons around a value that left/right changes. */
static void value_rows(UiViewState *v, UiCanvas *c, const UiFrameInput *in, DlRect area, unsigned rows, unsigned focus, int overlay,
                       int scroll, UiRowText text)
{
    float pos = scroll ? ui_anim_step(&v->list, in->now, &c->animating) : 0.0f;
    ui_scr_rec(c, dl_push_clip(c->dl, dl_make_rect(0, area.y - 8, DL_VIRTUAL_WIDTH, area.h + 14)));
    unsigned first = (unsigned)pos;
    for (unsigned row = first; row < rows && row < first + 10u; ++row) {
        float y = area.y + ((float)row - pos) * 74.0f;
        if (y > area.y + area.h || y + 64 < area.y) continue;
        DlRect r = dl_make_rect(area.x, y, area.w, 64);
        int focused = !overlay && row == focus, enabled = 1, values = 0;
        if (focused) ui_focus_ring(c, r, UI_RADIUS_MEDIUM);
        ui_scr_rec(c, dl_rounded_rect(c->dl, r, UI_RADIUS_MEDIUM, dl_rgb(focused ? c->colors->selected : c->colors->panel)));
        char value[UI_ARGS_BYTES + 32];
        const char *label = text(in, row, value, sizeof(value), &enabled, &values);
        /* A short value leaves its room to a long label ("Synchronizacja Steam Cloud"). */
        float vw = ui_text_measure(c, UI_FONT_BODY, value), lmax = r.w - 28 - 56 - 48 - vw - 24;
        if (lmax < 0.48f * r.w) lmax = 0.48f * r.w;
        float lw = ui_text_fit(c, UI_FONT_BODY, label, r.x + 28, r.y + 46, lmax, enabled ? c->colors->text : c->colors->muted);
        float room = r.w - 28 - lw - 56 - 48;
        if (room > 40) {
            float w = ui_text_measure(c, UI_FONT_BODY, value);
            if (w > room) w = room;
            (void)ui_text_fit(c, UI_FONT_BODY, value, r.x + r.w - 56 - w, r.y + 46, room, enabled ? c->colors->accent : c->colors->muted);
            if (focused && values && enabled) chevrons(c, r.x + r.w - 56, w, r.y + 32);
        }
    }
    dl_pop_clip(c->dl);
    if (scroll && rows > 8u) {
        float track = area.h, thumb = track * 8.0f / (float)rows, max = (float)(rows - 8u), at = pos / max;
        if (at > 1.0f) at = 1.0f;
        ui_scr_rec(c, dl_rounded_rect(c->dl, dl_make_rect(area.x + area.w + 14, area.y, 8, track), 4, dl_rgba(c->colors->text, 0.12f)));
        ui_scr_rec(c, dl_rounded_rect(c->dl, dl_make_rect(area.x + area.w + 14, area.y + (track - thumb) * at, 8, thumb), 4,
                                      dl_rgba(c->colors->text, 0.6f)));
    }
}
/* Title, game name and the loading/failure states shared by the profile screens; 1 when the profile is editable. */
static int profile_screen(UiCanvas *c, const UiFrameInput *in, const char *heading, DlRect area)
{
    const UiModel *m = in->model;
    const UiProfileEdit *p = &m->profile;
    ui_scr_top_bar(c, in, i18n_text(I18N_SYS_TOPBAR_GAME_DETAILS));
    (void)ui_text(c, UI_FONT_POLISH, heading, UI_MARGIN_X, 230, c->colors->text);
    const char *name = game_name(m, p->appid ? p->appid : in->shell->game_appid);
    if (name[0]) (void)ui_text_fit(c, UI_FONT_SMALL, name, UI_MARGIN_X + 4, 280, 1040, c->colors->muted);
    if (p->state == UI_PROFILE_FAILED) {
        ui_message(c, area, i18n_text(I18N_SYS_PROFILE_LOAD_FAILED), i18n_text(I18N_SYS_PROFILE_LOAD_FAILED_BODY), 0);
        return 0;
    }
    if (p->state != UI_PROFILE_READY && p->state != UI_PROFILE_SAVING) { ui_message(c, area, i18n_text(I18N_SYS_PROFILE_LOADING), NULL, 1); return 0; }
    return 1;
}
static DlRect help_panel(UiCanvas *c, const char *heading, const char *help, const char *note)
{
    DlRect panel = dl_make_rect(1240, 306, 560, 582);
    ui_panel(c, panel, UI_RADIUS_LARGE, c->colors->panel, 0.7f);
    int role = ui_text_measure(c, UI_FONT_BODY, heading) > panel.w - 64 ? UI_FONT_SMALL : UI_FONT_BODY;   /* long names stay whole */
    (void)ui_text_fit(c, role, heading, panel.x + 32, panel.y + 64, panel.w - 64, c->colors->text);
    (void)ui_text_wrap(c, UI_FONT_SMALL, help, panel.x + 32, panel.y + 120, panel.w - 64, 6, 38, c->colors->muted);
    if (note && *note) (void)ui_text_wrap(c, UI_FONT_SMALL, note, panel.x + 32, panel.y + 360, panel.w - 64, 3, 38, c->colors->warning);
    return panel;
}
static const char *arch_text(unsigned arch) { return arch == 64 ? "64-bit" : arch == 32 ? "32-bit" : i18n_text(I18N_SYS_PROFILE_ARCH_UNKNOWN); }
static const char *hub_text(const UiFrameInput *in, unsigned visible, char *value, size_t capacity, int *enabled, int *values)
{
    const UiModel *m = in->model;
    unsigned row = app_shell_game_profile_logical(m, visible);   /* 1.4.3: rows of other providers are left out */
    *values = row == APP_GP_GRAPHICS || row == APP_GP_DDRAW || row == APP_GP_CLOUD || row == APP_GP_STEAM || row == APP_GP_LANGUAGE || row == APP_GP_WINDOWS_LANGUAGE;
    *enabled = !((row == APP_GP_EXECUTABLE || row == APP_GP_WORKDIR) && m->profile_files.state == UI_FILES_MISSING &&
                 m->profile_files.appid == m->profile.appid);
    return app_shell_game_profile_row(m, row, value, capacity);
}
static const char *hub_help(const UiModel *m, unsigned row, char *line, size_t capacity, const char **note)
{
    const UiProfileEdit *p = &m->profile;
    unsigned provider = app_shell_profile_provider(p);   /* PROVIDER_*: the texts naming where an automatic value comes from */
    *note = "";
    line[0] = 0;
    switch (row) {
    case APP_GP_EXECUTABLE:
        if (m->profile_files.state == UI_FILES_MISSING && m->profile_files.appid == p->appid) *note = i18n_text(I18N_SYS_PROFILE_NOT_INSTALLED_FILES);
        else if (p->executable[0]) {
            I18N_FORMAT(line, capacity, I18N_SYS_PROFILE_EXECUTABLE_NOW, I18N_ARG_STR("file", p->executable), I18N_ARG_STR("arch", arch_text(p->arch)));
            *note = line;
        }
        {static const unsigned help[PROVIDER_COUNT] = {I18N_SYS_PROFILE_HELP_EXECUTABLE, I18N_SYS_PROFILE_HELP_EXECUTABLE_EPIC,
             I18N_SYS_PROFILE_HELP_EXECUTABLE_GOG, I18N_SYS_PROFILE_HELP_EXECUTABLE_LOCAL};
         return i18n_text(help[provider]);}
    case APP_GP_ARGUMENTS: {
        static const unsigned help[PROVIDER_COUNT] = {I18N_SYS_PROFILE_HELP_ARGUMENTS, I18N_SYS_PROFILE_HELP_ARGUMENTS_EPIC,
            I18N_SYS_PROFILE_HELP_ARGUMENTS_GOG, I18N_SYS_PROFILE_HELP_ARGUMENTS_LOCAL};
        static const unsigned from[PROVIDER_COUNT] = {I18N_SYS_PROFILE_ARGUMENTS_STEAM, I18N_SHELL_GP_ARGS_EPIC, I18N_SHELL_GP_ARGS_GOG,
            I18N_SHELL_GP_ARGS_DETECTED};
        /* Epic / GOG pass their own arguments at every launch: a note only when a check stored some to restore */
        if (provider == PROVIDER_STEAM || p->detected_arguments[0]) {
            I18N_FORMAT(line, capacity, from[provider],
                        I18N_ARG_STR("arguments", p->detected_arguments[0] ? p->detected_arguments : i18n_text(I18N_SYS_PROFILE_NO_ARGUMENTS)));
            *note = line;
        }
        return i18n_text(help[provider]);
    }
    case APP_GP_WORKDIR: {
        static const unsigned help[PROVIDER_COUNT] = {I18N_SYS_PROFILE_HELP_WORKDIR, I18N_SYS_PROFILE_HELP_WORKDIR_EPIC, I18N_SYS_PROFILE_HELP_WORKDIR_GOG,
            I18N_SYS_PROFILE_HELP_WORKDIR_LOCAL};
        return i18n_text(help[provider]);
    }
    case APP_GP_GRAPHICS: {
        static const unsigned gfx[GAME_GRAPHICS_CHOICES] = {I18N_SYS_PROFILE_HELP_GRAPHICS_AUTO, I18N_SYS_PROFILE_HELP_GRAPHICS_DXVK,
            I18N_SYS_PROFILE_HELP_GRAPHICS_OPENGL, I18N_SYS_PROFILE_HELP_GRAPHICS_GDI, I18N_SYS_PROFILE_HELP_GRAPHICS_VKD3D,
            I18N_SYS_PROFILE_HELP_GRAPHICS_WINED3D, I18N_SYS_PROFILE_HELP_GRAPHICS_2D};
        if (m->runtime_caps_known && p->graphics == GAME_GRAPHICS_D3D12 && !(m->runtime_caps & UI_RUNTIME_CAP_VKD3D))
            *note = i18n_text(I18N_SYS_PROFILE_NO_VKD3D);
        if (m->runtime_caps_known && p->graphics >= GAME_GRAPHICS_WINED3D && p->graphics < GAME_GRAPHICS_CHOICES &&
            !(m->runtime_caps & UI_RUNTIME_CAP_WINE_D3D_CONFIG))
            *note = i18n_text(I18N_SYS_PROFILE_NO_WINE_D3D);   /* runtime .23 modes on an older runtime: what happens instead */
        if (!p->graphics && !p->detected) return i18n_text(I18N_SYS_PROFILE_HELP_GRAPHICS_UNDETECTED);
        return p->graphics < GAME_GRAPHICS_CHOICES ? i18n_text(gfx[p->graphics]) : "";
    }
    case APP_GP_DDRAW:
        return i18n_text(p->ddraw ? I18N_SYS_PROFILE_HELP_DDRAW_WINE : I18N_SYS_PROFILE_HELP_DDRAW_GAME);
    case APP_GP_CONFIG:
        *note = i18n_text(I18N_SYS_CONFIG_WARNING);
        return i18n_text(I18N_SYS_CONFIG_HELP);
    case APP_GP_PRESETS:   /* L3 (docs/GAME_PRESETS.md) */
        return i18n_text(I18N_SYS_PROFILE_HELP_PRESETS);
    case APP_GP_CONTROLS:
        return i18n_text(I18N_SYS_PROFILE_HELP_CONTROLS);
    case APP_GP_RUNTIME:
        return i18n_text(I18N_SYS_PROFILE_HELP_RUNTIME);
    case APP_GP_CLOUD: {   /* not shown for local games; 1.4.3: Domyślnie follows Ustawienia's "Zapisy w chmurze" */
        static const unsigned on[PROVIDER_COUNT] = {I18N_SYS_PROFILE_HELP_CLOUD_ON, I18N_SYS_PROFILE_HELP_CLOUD_ON_EPIC, I18N_SYS_PROFILE_HELP_CLOUD_ON_GOG,
            I18N_SYS_PROFILE_HELP_CLOUD_ON},
            offk[PROVIDER_COUNT] = {I18N_SYS_PROFILE_HELP_CLOUD_OFF, I18N_SYS_PROFILE_HELP_CLOUD_OFF_EPIC, I18N_SYS_PROFILE_HELP_CLOUD_OFF_GOG,
            I18N_SYS_PROFILE_HELP_CLOUD_OFF};
        int off = ui_cloud_effective_off(p->cloud_off ? 1u : p->cloud_on ? 2u : 0u, m->prefs.cloud_off);
        if (off) *note = i18n_text(I18N_SYS_PROFILE_CLOUD_OFF_NOTE);
        else if (!p->cloud_off && !p->cloud_on) *note = i18n_text(I18N_SHELL_GP_CLOUD_DEFAULT_NOTE);
        return i18n_text(off ? offk[provider] : on[provider]);
    }
    case APP_GP_WINDOWS_LANGUAGE:
        for (unsigned i = 0; i < p->env_count && i < UI_ENV_MAX; ++i)
            if (!strncmp(p->env[i], "LC_ALL=", 7)) *note = i18n_text(I18N_SYS_PROFILE_WINDOWS_OWN);
        return i18n_text(I18N_SYS_PROFILE_HELP_WINDOWS_LANGUAGE);
    case APP_GP_LANGUAGE: {
        /* What a launch uses, like the Steam client: the chosen language, else English, else the game's first language. */
        const char *wanted = p->language_wanted < UI_LANGUAGE_CHOICES ? m->language_names[p->language_wanted] : "",
                   *used = p->language_effective < UI_LANGUAGE_CHOICES ? m->language_names[p->language_effective] : "";
        if (p->language_state == UI_GAME_LANG_LOADING) *note = i18n_text(I18N_SYS_PROFILE_LANGUAGES_LOADING);
        else if (wanted[0] && used[0] && p->language_wanted != p->language_effective) {
            I18N_FORMAT(line, capacity, I18N_SYS_PROFILE_LANGUAGE_UNAVAILABLE, I18N_ARG_STR("wanted", wanted), I18N_ARG_STR("used", used));
            *note = line;
        }
        else if (p->language_state == UI_GAME_LANG_READY && p->language_count >= UI_LANGUAGE_CHOICES - 1u)
            *note = i18n_text(I18N_SYS_PROFILE_LANGUAGES_UNKNOWN_NOTE);
        {static const unsigned help[PROVIDER_COUNT] = {I18N_SYS_PROFILE_HELP_LANGUAGE, I18N_SYS_PROFILE_HELP_LANGUAGE_EPIC,
             I18N_SYS_PROFILE_HELP_LANGUAGE_GOG, I18N_SYS_PROFILE_HELP_LANGUAGE_LOCAL};
         return i18n_text(help[provider]);}
    }
    case APP_GP_STEAM:
        if (p->steam_mode == GAME_STEAM_API && p->steam_detected) *note = i18n_text(I18N_SYS_PROFILE_STEAM_SIGNATURE_NOTE);
        if (p->steam_mode == GAME_STEAM_CLIENT) return i18n_text(I18N_SYS_PROFILE_HELP_STEAM_CLIENT);
        if (p->steam_mode == GAME_STEAM_API) return i18n_text(I18N_SYS_PROFILE_HELP_STEAM_API);
        return i18n_text(I18N_SYS_PROFILE_HELP_STEAM_AUTO);
    default: return "";
    }
}
void ui_scr_game_profile(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay)
{
    const UiModel *m = in->model;
    const UiProfileEdit *p = &m->profile;
    DlRect area = dl_make_rect(UI_MARGIN_X, 306, 1060, 582);
    unsigned visible = ui_scr_focus(in, NAV_GAME_PROFILE), focus = app_shell_game_profile_logical(m, visible);   /* APP_GP_* of the focused row */
    int ready = profile_screen(c, in, i18n_text(I18N_SYS_TOPBAR_GAME_PROFILE), area);
    if (ready) {
        value_rows(v, c, in, area, app_shell_game_profile_rows(m), visible, overlay, 1, hub_text);   /* scrolls like the runtime options */
        char line[UI_ARGS_BYTES + 32], value[8];
        const char *note = "";
        const char *help = hub_help(m, focus, line, sizeof(line), &note);
        DlRect panel = help_panel(c, app_shell_game_profile_row(m, focus, value, 0), help, note);
        profile_state_line(c, p, panel);
    }
    if (overlay) return;
    UiHint hints[5];
    unsigned h = 0;
    if (p->state == UI_PROFILE_FAILED) hints[h++] = (UiHint){{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_RESTORE_DEFAULTS)};
    else if (ready) {
        int sub = focus == APP_GP_CONTROLS || focus == APP_GP_RUNTIME || focus == APP_GP_EXECUTABLE || focus == APP_GP_WORKDIR ||
                  focus == APP_GP_LANGUAGE || focus == APP_GP_WINDOWS_LANGUAGE || focus == APP_GP_PRESETS || focus == APP_GP_CONFIG;
        hints[h++] = (UiHint){{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(sub ? I18N_SYS_HINT_OPEN : focus == APP_GP_ARGUMENTS ? I18N_SYS_HINT_EDIT : I18N_SYS_HINT_CHANGE)};
        if (focus == APP_GP_GRAPHICS || focus == APP_GP_DDRAW || focus == APP_GP_CLOUD || focus == APP_GP_STEAM || focus == APP_GP_LANGUAGE || focus == APP_GP_WINDOWS_LANGUAGE)
            hints[h++] = (UiHint){{UI_ICON_DPAD_HORIZONTAL, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_VALUE)};
        /* square: Steam's launch options, other detected arguments, or nothing to restore (Epic / GOG pass theirs at launch) */
        unsigned restore = app_shell_profile_provider(p) == PROVIDER_STEAM ? I18N_SYS_HINT_RESTORE_STEAM :
                           p->detected_arguments[0] ? I18N_SYS_HINT_RESTORE_DETECTED : I18N_SYS_HINT_CLEAR;
        if (focus == APP_GP_ARGUMENTS) hints[h++] = (UiHint){{UI_ICON_SQUARE, UI_ICON_NONE}, i18n_text(restore)};
        else if (focus == APP_GP_EXECUTABLE || focus == APP_GP_WORKDIR || focus == APP_GP_GRAPHICS || focus == APP_GP_STEAM || focus == APP_GP_LANGUAGE || focus == APP_GP_WINDOWS_LANGUAGE)
            hints[h++] = (UiHint){{UI_ICON_SQUARE, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_AUTOMATIC)};
    }
    hints[h++] = (UiHint){{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(p->dirty ? I18N_SYS_HINT_SAVE_BACK : I18N_SYS_HINT_BACK)};
    ui_scr_finish(c, in, hints, h);
}
/* Opcje runtime */
static const char *runtime_text(const UiFrameInput *in, unsigned visible, char *value, size_t capacity, int *enabled, int *values)
{
    unsigned row = app_shell_runtime_logical(in->model, visible);   /* runtime .19 rows come after "Szybki zegar (TSC)" */
    *enabled = app_shell_runtime_row_enabled(in->model, row);
    *values = !APP_RT_TEXT_ROW(row);
    return app_shell_runtime_row(in->model, row, value, capacity);
}
static const char *runtime_help(const UiModel *m, unsigned row)
{
    /* runtime .37 (hud): "Nakładka wydajności" is the cursor-plane overlay of every renderer */
    if (row == APP_RT_FPS && m && m->runtime_caps_known && (m->runtime_caps & UI_RUNTIME_CAP_HUD)) return i18n_text(I18N_PERF_HELP_ROW);
    static const unsigned help[APP_RT_ENV] = {I18N_SYS_RUNTIME_HELP_RESOLUTION, I18N_SYS_RUNTIME_HELP_SCALING, I18N_SYS_RUNTIME_HELP_VIEW,
        I18N_SYS_RUNTIME_HELP_FPS, I18N_SYS_RUNTIME_HELP_CPU, I18N_SYS_RUNTIME_HELP_SCHED, I18N_SYS_RUNTIME_HELP_KEYSTATE, I18N_SYS_RUNTIME_HELP_TSC,
        I18N_SYS_RUNTIME_HELP_WINE_DEBUG, I18N_SYS_RUNTIME_HELP_WINE_CHANNELS};
    static const unsigned help19[APP_RT_ALL_ROWS - APP_RT_ROWS] = {I18N_SYS_RUNTIME_HELP_AUDIO, I18N_SYS_RUNTIME_HELP_REFRESH, I18N_SYS_RUNTIME_HELP_OVERLAY,
        I18N_SYS_RUNTIME_HELP_GUARD, I18N_SYS_RUNTIME_HELP_NO_FRAME, I18N_SYS_RUNTIME_HELP_CHILDREN, I18N_SYS_RUNTIME_HELP_DXVK,
        I18N_FPS_HELP_ROW, I18N_SYS_RUNTIME_HELP_D3DX, I18N_PROFILE_DENUVO_HELP, I18N_PROFILE_CPU_HELP};
    if (row >= APP_RT_ROWS && row < APP_RT_ALL_ROWS) return i18n_text(help19[row - APP_RT_ROWS]);
    if (row < APP_RT_ENV) return i18n_text(help[row]);
    return i18n_text(I18N_SYS_RUNTIME_HELP_ENV);
}
void ui_scr_runtime(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay)
{
    const UiModel *m = in->model;
    const UiProfileEdit *p = &m->profile;
    DlRect area = dl_make_rect(UI_MARGIN_X, 306, 1060, 582);
    unsigned visible = ui_scr_focus(in, NAV_RUNTIME), focus = app_shell_runtime_logical(m, visible);
    int ready = profile_screen(c, in, i18n_text(I18N_SYS_RUNTIME_TITLE), area);
    if (ready) {
        value_rows(v, c, in, area, app_shell_runtime_rows(m), visible, overlay, 1, runtime_text);
        char value[8];
        int no_wine_debug = m->runtime_caps_known && !(m->runtime_caps & UI_RUNTIME_CAP_WINE_DEBUG);
        unsigned graphics = p->graphics ? p->graphics : p->detected_graphics;   /* GAME_GRAPHICS_*, 0 unknown */
        unsigned key = focus == APP_RT_CPU && p->arch == 64 ? I18N_SYS_RUNTIME_NOTE_64BIT :
                       focus == APP_RT_FPS && p->show_fps == GAME_FPS_EXTENDED && graphics && graphics != GAME_GRAPHICS_DXVK ?
                           (m->runtime_caps_known && (m->runtime_caps & UI_RUNTIME_CAP_HUD) ? I18N_PERF_NOTE_EXTENDED : I18N_SYS_RUNTIME_NOTE_NO_DXVK) :
                       focus == APP_RT_FPS_LIMIT && !app_shell_profile_120(m) &&
                           (p->fps_limit == GAME_FPS_LIMIT_40 || (p->fps_limit == GAME_FPS_LIMIT_GLOBAL && m->prefs.fps_limit == UI_FPS_LIMIT_40)) ?
                           I18N_FPS_NOTE_NEEDS_120 :
                       (focus == APP_RT_WINE_DEBUG || focus == APP_RT_WINE_CHANNELS) && no_wine_debug ?
                           I18N_SYS_RUNTIME_NOTE_NO_WINE_DEBUG :
                       focus == APP_RT_WINE_DEBUG && p->wine_channels[0] ? I18N_SYS_RUNTIME_NOTE_OWN_CHANNELS :
                       (focus == APP_RT_WINE_DEBUG && p->wine_debug) || (focus == APP_RT_WINE_CHANNELS && p->wine_channels[0]) ?
                           I18N_SYS_RUNTIME_NOTE_LOG_SLOW :
                       focus == APP_RT_OVERLAY && p->overlay != GAME_OVERLAY_OFF && graphics && graphics != GAME_GRAPHICS_DXVK ?
                           I18N_SYS_RUNTIME_NOTE_NO_OVERLAY :
                       focus == APP_RT_REFRESH && p->refresh == GAME_REFRESH_DEFAULT ? I18N_HZ_NOTE_DEFAULT :   /* 1.4.4 */
                       focus == APP_RT_SUD ? (p->denuvo ? I18N_PROFILE_DENUVO_NOTE_DETECTED : I18N_PROFILE_DENUVO_NOTE) :   /* 1.4.5 */
                       focus >= APP_RT_ENV && focus < APP_RT_ROWS ? I18N_SYS_RUNTIME_NOTE_ENV : I18N_KEY_COUNT;
        const char *note = key < I18N_KEY_COUNT ? i18n_text(key) : "";
        DlRect panel = help_panel(c, app_shell_runtime_row(m, focus, value, 0), runtime_help(m, focus), note);
        profile_state_line(c, p, panel);
    }
    if (overlay) return;
    UiHint hints[4];
    unsigned h = 0;
    if (ready) {
        hints[h++] = (UiHint){{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(APP_RT_TEXT_ROW(focus) ? I18N_SYS_HINT_EDIT : I18N_SYS_HINT_CHANGE)};
        if (!APP_RT_TEXT_ROW(focus)) hints[h++] = (UiHint){{UI_ICON_DPAD_HORIZONTAL, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_VALUE)};
        else if (focus == APP_RT_WINE_CHANNELS ? p->wine_channels[0] != 0 : focus < APP_RT_ROWS && focus - APP_RT_ENV < p->env_count)
            hints[h++] = (UiHint){{UI_ICON_SQUARE, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_DELETE)};
    }
    hints[h++] = (UiHint){{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_BACK)};
    ui_scr_finish(c, in, hints, h);
}
/* Wybór pliku / folderu */
static const char *pick_text(const UiFrameInput *in, unsigned row, char *value, size_t capacity, int *enabled, int *values)
{
    const UiModel *m = in->model;
    const UiProfileEdit *p = &m->profile;
    const UiProfileFiles *f = &m->profile_files;
    int exe = in->shell->pick_kind == APP_PICK_EXECUTABLE;
    unsigned current = app_shell_pick_current(m, in->shell->pick_kind);
    *enabled = 1; *values = 0;
    value[0] = 0;
    if (in->shell->pick_kind == APP_PICK_WINDOWS_LANGUAGE) {
        if (row == current) snprintf(value, capacity, "%s", i18n_text(I18N_SYS_PICK_CHOSEN));
        return app_shell_windows_language(m, row);
    }
    if (in->shell->pick_kind == APP_PICK_LANGUAGE) {   /* "Język gry": Automatycznie, then the game's languages */
        if (!row) {
            unsigned fallback = m->prefs.language < UI_LANGUAGE_CHOICES ? m->prefs.language : 0;
            unsigned auto_key = fallback ? I18N_SYS_PICK_AS_SETTINGS : I18N_SYS_PICK_CONSOLE_LANGUAGE;
            if (current) snprintf(value, capacity, "%s", i18n_text(auto_key));
            else I18N_FORMAT(value, capacity, I18N_SYS_PICK_VALUE_CHOSEN, I18N_ARG_STR("value", i18n_text(auto_key)));
            return i18n_text(I18N_SYS_HINT_AUTOMATIC);
        }
        unsigned index = row - 1u < UI_LANGUAGE_CHOICES ? p->language_choices[row - 1u] : 0u;
        snprintf(value, capacity, "%s", row == current ? i18n_text(I18N_SYS_PICK_CHOSEN) : "");
        return index < UI_LANGUAGE_CHOICES ? m->language_names[index] : "";
    }
    if (!row) {
        static const unsigned exe_auto[PROVIDER_COUNT] = {I18N_SYS_PICK_EXE_AUTO, I18N_SYS_PICK_EXE_AUTO_EPIC, I18N_SYS_PICK_EXE_AUTO_GOG,
            I18N_SYS_PICK_EXE_AUTO_LOCAL},
            dir_auto[PROVIDER_COUNT] = {I18N_SYS_PICK_DIR_AUTO, I18N_SYS_PICK_DIR_AUTO_EPIC, I18N_SYS_PICK_DIR_AUTO_GOG, I18N_SYS_PICK_DIR_AUTO_LOCAL};
        unsigned provider = app_shell_profile_provider(p);
        const char *auto_value = exe ? (p->detected_executable[0] ? p->detected_executable : i18n_text(exe_auto[provider]))
                                     : i18n_text(dir_auto[provider]);
        if (current) snprintf(value, capacity, "%s", auto_value);
        else I18N_FORMAT(value, capacity, I18N_SYS_PICK_VALUE_CHOSEN, I18N_ARG_STR("value", auto_value));
        return i18n_text(I18N_SYS_HINT_AUTOMATIC);
    }
    if (exe) {
        static const unsigned roles[] = {I18N_SYS_PICK_ROLE_GAME, I18N_SYS_PICK_ROLE_LAUNCHER, I18N_SYS_PICK_ROLE_EXTERNAL_LAUNCHER, I18N_SYS_PICK_ROLE_ANTI_CHEAT,
                                         I18N_SYS_PICK_ROLE_TOOL};
        const UiProfileFile *x = &f->files[row - 1];
        char size[32];
        ui_format_bytes(x->size, size);
        int detected = !strcmp(x->path, p->detected_executable), chosen = row == current;
        I18N_FORMAT(value, capacity, detected && chosen ? I18N_SYS_PICK_FILE_DETECTED_CHOSEN : detected ? I18N_SYS_PICK_FILE_DETECTED :
                                     chosen ? I18N_SYS_PICK_FILE_CHOSEN : I18N_SYS_PICK_FILE,
                    I18N_ARG_STR("arch", x->arch == 64 ? "x64" : x->arch == 32 ? "x86" : "?"), I18N_ARG_STR("size", size),
                    I18N_ARG_STR("role", x->role < 5 ? i18n_text(roles[x->role]) : "?"));
        return x->path;
    }
    const char *dir = f->dirs[row - 1];
    static const unsigned from[PROVIDER_COUNT] = {I18N_SYS_PICK_FROM_STEAM, I18N_SYS_PICK_FROM_EPIC, I18N_SYS_PICK_FROM_GOG, I18N_SYS_PICK_DETECTED};
    snprintf(value, capacity, "%s", row == current ? i18n_text(I18N_SYS_PICK_CHOSEN) :
                                    !strcmp(dir, p->detected_dir) && p->detected_executable[0] ? i18n_text(from[app_shell_profile_provider(p)]) : "");
    return dir[0] ? dir : i18n_text(I18N_SYS_PICK_GAME_FOLDER);
}
void ui_scr_pick(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay)
{
    const UiModel *m = in->model;
    const UiProfileFiles *f = &m->profile_files;
    int windows = in->shell->pick_kind == APP_PICK_WINDOWS_LANGUAGE;
    int exe = in->shell->pick_kind == APP_PICK_EXECUTABLE, language = in->shell->pick_kind == APP_PICK_LANGUAGE;
    DlRect area = dl_make_rect(UI_MARGIN_X, 306, 1680, 582);
    unsigned focus = ui_scr_focus(in, NAV_PICK);
    int ready = profile_screen(c, in, i18n_text(windows ? I18N_SHELL_GP_WINDOWS_LANGUAGE : language ? I18N_SYS_PICK_TITLE_LANGUAGE : exe ? I18N_SYS_PICK_TITLE_EXECUTABLE : I18N_SYS_PICK_TITLE_WORKDIR), area);
    unsigned rows = app_shell_pick_count(m, in->shell->pick_kind);
    if (ready && windows) {
        value_rows(v, c, in, area, rows, focus, overlay, 1, pick_text);
    } else if (ready && language) {
        value_rows(v, c, in, area, rows, focus, overlay, 1, pick_text);
        const UiProfileEdit *p = &m->profile;
        const char *line = i18n_text(p->language_state == UI_GAME_LANG_LOADING ? I18N_SYS_PROFILE_LANGUAGES_LOADING :
                           p->language_state == UI_GAME_LANG_FAILED || rows >= UI_LANGUAGE_CHOICES ?
                           I18N_SYS_PICK_LANGUAGES_UNKNOWN :
                           app_shell_profile_provider(p) == PROVIDER_STEAM ? I18N_SYS_PICK_LANGUAGES_GAME : I18N_SYS_PICK_LANGUAGES_GAME_OTHER);
        (void)ui_text_fit(c, UI_FONT_SMALL, line, UI_MARGIN_X + 4, 936, 1600, c->colors->muted);
    } else if (ready) {
        value_rows(v, c, in, area, rows, focus, overlay, 1, pick_text);
        const char *line = f->appid != m->profile.appid || f->state == UI_FILES_LOADING ? i18n_text(I18N_SYS_PICK_FILES_LOADING) :
                           f->state == UI_FILES_MISSING ? i18n_text(I18N_SYS_PICK_NOT_INSTALLED) :
                           f->state == UI_FILES_FAILED ? i18n_text(I18N_SYS_PICK_FILES_FAILED) : "";
        char more[96] = "";
        uint32_t total = exe ? f->files_total : f->dirs_total, shown = rows ? rows - 1u : 0u;
        if (!*line && total > shown) { I18N_FORMAT(more, sizeof(more), I18N_SYS_PICK_SHOWN, I18N_ARG_UINT("shown", shown), I18N_ARG_UINT("total", total)); line = more; }
        if (*line) (void)ui_text_fit(c, UI_FONT_SMALL, line, UI_MARGIN_X + 4, 936, 1600, c->colors->muted);
    }
    if (overlay) return;
    UiHint hints[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_SELECT)}, {{UI_ICON_DPAD, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_POSITION)},
                      {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_BACK)}};
    ui_scr_finish(c, in, ready ? hints : hints + 2, ready ? 3 : 1);
}
static const char *config_file(const UiFrameInput *in, unsigned row, char *value, size_t capacity, int *enabled, int *values)
{
    const GameConfigFile *f = &in->model->config->files[row];
    char size[32];
    ui_format_bytes(f->size, size);
    I18N_FORMAT(value, capacity, f->prefix ? I18N_SYS_CONFIG_PREFIX : I18N_SYS_CONFIG_INSTALL, I18N_ARG_STR("size", size));
    *enabled = f->size <= GAME_CONFIG_BYTES; *values = 0;
    return f->path;
}
static const char *config_line(const UiFrameInput *in, unsigned row, char *value, size_t capacity, int *enabled, int *values)
{
    const GameConfigDoc *d = &in->model->config->doc;
    const char *text = game_config_line(d, row);
    I18N_FORMAT(value, capacity, I18N_SYS_CONFIG_LINE, I18N_ARG_UINT("row", row + 1), I18N_ARG_UINT("total", d->count));
    *enabled = strlen(text) <= TEXT_EDITOR_BYTES; *values = 0;
    if (strlen(text) >= FONT_TEXT_LIMIT) return i18n_text(I18N_SYS_CONFIG_LONG);
    return *text ? text : i18n_text(I18N_SYS_CONFIG_BLANK);
}
void ui_scr_config(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay, int lines)
{
    static const unsigned status[CONFIG_STATUS_COUNT] = {0, I18N_SYS_CONFIG_BUSY, I18N_SYS_CONFIG_MISSING, I18N_SYS_CONFIG_IO,
        I18N_SYS_CONFIG_READONLY, I18N_SYS_CONFIG_CHANGED, I18N_SYS_CONFIG_UNSUPPORTED, I18N_SYS_CONFIG_LIMIT,
        I18N_SYS_CONFIG_LEGACY, I18N_SYS_CONFIG_BACKUP, I18N_SYS_CONFIG_ENDING, I18N_SYS_CONFIG_SAVED, I18N_SYS_CONFIG_RESTORED};
    const UiModel *m = in->model;
    const GameConfig *g = m->config;
    int opened = lines && g && g->opened;
    unsigned rows = opened ? g->doc.count : !lines && g ? g->count : 0;
    unsigned focus = ui_scr_focus(in, lines ? NAV_CONFIG_LINES : NAV_CONFIG_FILES);
    unsigned result = (unsigned)m->config_status;
    unsigned message = result && result < CONFIG_STATUS_COUNT ? status[result] : 0;
    DlRect area = dl_make_rect(UI_MARGIN_X, 306, 1680, 582);
    ui_scr_top_bar(c, in, i18n_text(I18N_SYS_TOPBAR_GAME_PROFILE));
    title(c, i18n_text(I18N_SYS_CONFIG_TITLE), opened ? g->files[g->index].path : game_name(m, m->profile.appid));
    UiHint hints[UI_HINT_LIMIT];
    unsigned h = 0;
    if (m->config_busy) ui_message(c, area, i18n_text(lines && m->config_lines ? I18N_SYS_CONFIG_SAVING : I18N_SYS_CONFIG_WORKING), NULL, 1);
    else if (!opened && !rows) ui_message(c, area, i18n_text(message ? message : I18N_SYS_CONFIG_NO_FILES), NULL, 0);
    else {
        if (rows) value_rows(v, c, in, area, rows, focus, overlay, 1, lines ? config_line : config_file);
        else ui_message(c, area, i18n_text(g->readonly ? I18N_SYS_CONFIG_READONLY : I18N_SYS_CONFIG_EMPTY), NULL, 0);
        if (!lines) {
            message = g->partial ? I18N_SYS_CONFIG_PARTIAL : I18N_SYS_CONFIG_LIST;
            hints[h++] = (UiHint){{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_OPEN)};
        } else {
            int long_line = focus < rows && strlen(game_config_line(&g->doc, focus)) > TEXT_EDITOR_BYTES;
            if (!message || result == CONFIG_SAVED || result == CONFIG_RESTORED) {
                if (long_line) message = I18N_SYS_CONFIG_LONG;
                else if (!message) message = g->doc.encoding == CONFIG_BYTES ? I18N_SYS_CONFIG_LEGACY : I18N_SYS_CONFIG_TIP;
            }
            if (!g->readonly) {
                if (rows && !long_line) hints[h++] = (UiHint){{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_EDIT)};
                hints[h++] = (UiHint){{UI_ICON_TRIANGLE, UI_ICON_NONE}, i18n_text(I18N_SYS_CONFIG_ADD)};
                if (rows) hints[h++] = (UiHint){{UI_ICON_SQUARE, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_DELETE)};
                if (g->previous) hints[h++] = (UiHint){{UI_ICON_L1, UI_ICON_NONE}, i18n_text(I18N_SYS_CONFIG_PREVIOUS)};
                if (g->original) hints[h++] = (UiHint){{UI_ICON_R1, UI_ICON_NONE}, i18n_text(I18N_SYS_CONFIG_ORIGINAL)};
            }
            if (rows) hints[h++] = (UiHint){{UI_ICON_OPTIONS, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_SEARCH)};
        }
        (void)ui_text_fit(c, UI_FONT_SMALL, i18n_text(message), UI_MARGIN_X + 4, 936, 1680,
                          lines && result && result < CONFIG_SAVED ? c->colors->warning : c->colors->muted);
    }
    hints[h++] = (UiHint){{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_BACK)};
    if (!overlay) ui_scr_finish(c, in, hints, h);
}
/* Edycja tekstu: parametry albo zmienna środowiska */
void ui_scr_text(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay)
{
    (void)v;
    const AppShell *s = in->shell;
    const TextEditor *e = &s->text;
    int args = s->text_field == UI_PTEXT_ARGUMENTS, gog = s->text_field == UI_PTEXT_GOG_CODE, code = s->text_field == UI_PTEXT_EPIC_CODE,
        key = s->text_field == UI_PTEXT_SGDB_KEY || code || gog,
        rename = s->text_field == UI_PTEXT_LOCAL_NAME, query = s->text_field == UI_PTEXT_LOCAL_QUERY, cover = s->text_field == UI_PTEXT_SGDB_QUERY,
        local = rename || query || cover, wine = s->text_field == UI_PTEXT_WINE_CHANNELS,
        preset = s->text_field == UI_PTEXT_PRESET_NAME || (s->text_field >= UI_PTEXT_PRESET_RENAME && s->text_field < UI_PTEXT_PRESET_RENAME + UI_PRESET_MAX);
    int find = s->text_field == UI_PTEXT_CONFIG_FIND, config = find || s->text_field >= UI_PTEXT_CONFIG_EDIT;
    unsigned slot = s->text_field >= UI_PTEXT_ENV && !key && !local && !wine && !preset ? s->text_field - UI_PTEXT_ENV : 0;
    ui_scr_top_bar(c, in, i18n_text(key ? I18N_SYS_TOPBAR_SETTINGS : local ? I18N_SYS_TOPBAR_GAME_DETAILS : I18N_SYS_TOPBAR_GAME_PROFILE));
    char heading[64];
    if (config) {
        int legacy = in->model->config && in->model->config->doc.encoding == CONFIG_BYTES;
        title(c, i18n_text(find ? I18N_SYS_CONFIG_FIND : s->text_field >= UI_PTEXT_CONFIG_ADD ? I18N_SYS_CONFIG_INSERT : I18N_SYS_CONFIG_EDIT),
              i18n_text(find ? I18N_SYS_CONFIG_FIND_HELP : legacy ? I18N_SYS_CONFIG_LEGACY : I18N_SYS_CONFIG_WRITE));
    } else if (preset) {   /* L3 "Moje presety": the name of a new / renamed preset (docs/GAME_PRESETS.md) */
        title(c, i18n_text(I18N_SYS_EDIT_PRESET_NAME), i18n_text(I18N_SYS_EDIT_PRESET_NAME_HELP));
    } else if (local) {   /* local games, stage 2 (docs/LOCAL_GAMES.md section 11) */
        title(c, i18n_text(rename ? I18N_SYS_EDIT_RENAME : cover ? I18N_SYS_EDIT_COVER_QUERY : I18N_SYS_EDIT_META_QUERY),
              i18n_text(rename ? I18N_SYS_EDIT_RENAME_HELP : cover ? I18N_SYS_EDIT_COVER_QUERY_HELP : I18N_SYS_EDIT_META_QUERY_HELP));
    } else {
    if (gog) snprintf(heading, sizeof(heading), "%s", i18n_text(I18N_SYS_EDIT_GOG_CODE));
    else if (code) snprintf(heading, sizeof(heading), "%s", i18n_text(I18N_SYS_EDIT_EPIC_CODE));
    else if (key) snprintf(heading, sizeof(heading), "%s", i18n_text(I18N_SYS_EDIT_SGDB_KEY));
    else if (args) snprintf(heading, sizeof(heading), "%s", i18n_text(I18N_SYS_EDIT_ARGUMENTS));
    else if (wine) snprintf(heading, sizeof(heading), "%s", i18n_text(I18N_SYS_EDIT_WINE_CHANNELS));
    else I18N_FORMAT(heading, sizeof(heading), I18N_SYS_EDIT_ENV, I18N_ARG_UINT("number", slot + 1u));
    static const unsigned args_help[PROVIDER_COUNT] = {I18N_SYS_EDIT_ARGUMENTS_HELP, I18N_SYS_EDIT_ARGUMENTS_HELP_ADDED, I18N_SYS_EDIT_ARGUMENTS_HELP_ADDED,
        I18N_SYS_EDIT_ARGUMENTS_HELP_DETECTED};   /* 1.4.3: what square inserts, per provider (local: the detected ones, often none) */
    title(c, heading, i18n_text(gog ? I18N_SYS_EDIT_GOG_CODE_HELP : code ? I18N_SYS_EDIT_EPIC_CODE_HELP : key ? I18N_SYS_EDIT_SGDB_KEY_HELP :
                                args ? args_help[app_shell_profile_provider(&in->model->profile)] : wine ? I18N_SYS_EDIT_WINE_CHANNELS_HELP : I18N_SYS_EDIT_ENV_HELP));
    }
    const char *const pages[TEXT_PAGES] = {"abc", "ABC", i18n_text(I18N_SYS_KEYBOARD_PAGE_SYMBOLS)};
    char count[64];
    I18N_FORMAT(count, sizeof(count), I18N_SYS_EDIT_COUNT, I18N_ARG_STR("page", pages[e->page < TEXT_PAGES ? e->page : 0]),
                I18N_ARG_UINT("bytes", strlen(e->draft)), I18N_ARG_UINT("limit", e->limit));
    float right = DL_VIRTUAL_WIDTH - UI_MARGIN_X;
    right -= ui_text_aligned(c, UI_FONT_SMALL, count, right, 280, UI_ALIGN_RIGHT, e->limited ? c->colors->warning : c->colors->muted) + 36;
    (void)shift_badge(c, right, 280, e->shift);
    keyboard_field(c, in, e->draft, e->cursor, config ? "" : preset ? i18n_text(I18N_SYS_EDIT_PLACEHOLDER_PRESET) : local ? i18n_text(I18N_SYS_EDIT_PLACEHOLDER_NAME) :
                                    gog ? "https://embed.gog.com/on_login_success?origin=client&code=…" :
                                    code ? i18n_text(I18N_SYS_EDIT_PLACEHOLDER_EPIC_CODE) : key ? i18n_text(I18N_SYS_EDIT_PLACEHOLDER_SGDB_KEY) :
                                    args ? i18n_text(I18N_SYS_EDIT_PLACEHOLDER_ARGUMENTS) : wine ? "+reg,+seh" : i18n_text(I18N_SYS_EDIT_PLACEHOLDER_ENV));
    keyboard_keys(c, ui_scr_focus(in, NAV_TEXT), overlay, e->page, e->shift, find);
    const char *error = app_shell_text_error(s);
    if (*error) (void)ui_text_fit(c, UI_FONT_SMALL, error, UI_MARGIN_X + 4, 936, 1600, c->colors->warning);
    else if (e->limited) (void)ui_text_fit(c, UI_FONT_SMALL, i18n_text(kbd_text.limit), UI_MARGIN_X + 4, 936, 1200, c->colors->warning);
    c->animating |= UI_ANIMATING_AMBIENT; /* caret blink */
    if (overlay) return;
    (void)key;
    /* 1.4.3: square restores what the launch check found - Steam's launch options, a local game's detected arguments; Epic and
     * GOG store none (they pass their own at launch), so no square hint there unless a check stored some */
    unsigned provider = app_shell_profile_provider(&in->model->profile);
    unsigned square = !args || !app_shell_args_restorable(&in->model->profile) ? 0u : provider == PROVIDER_STEAM ? kbd_text.steam :
                      (unsigned)I18N_SYS_KEYBOARD_DETECTED;   /* same condition as the action (app_shell) */
    keyboard_hints(c, in, pages[(e->page + 1u) % TEXT_PAGES], square, i18n_text(find ? I18N_SYS_HINT_SEARCH : kbd_text.save));
}

/* ---------- Dane gry: wyniki "Wyszukaj dane gry…" (docs/LOCAL_GAMES.md section 11) ---------- */
static const char *meta_text(const UiFrameInput *in, unsigned row, char *value, size_t capacity, int *enabled, int *values)
{
    const UiMetaSearch *s = &in->model->meta;
    *enabled = 1; *values = 0;
    snprintf(value, capacity, "Steam");
    return row < s->count && row < UI_META_RESULTS ? s->results[row].name : "";
}
void ui_scr_meta(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay)
{
    const UiModel *m = in->model;
    const UiMetaSearch *s = &m->meta;
    uint32_t appid = in->shell->game_appid;
    ui_scr_top_bar(c, in, i18n_text(I18N_SYS_TOPBAR_GAME_DETAILS));
    const char *name = game_name(m, appid);
    char heading[UI_NAME_BYTES + 32], sub[UI_META_QUERY_BYTES + 160];
    if (name[0]) I18N_FORMAT(heading, sizeof(heading), I18N_SYS_META_TITLE_NAME, I18N_ARG_STR("name", name));
    else snprintf(heading, sizeof(heading), "%s", i18n_text(I18N_SYS_META_TITLE));
    I18N_FORMAT(sub, sizeof(sub), I18N_SYS_META_SUBTITLE, I18N_ARG_STR("query", s->appid == appid ? s->query : ""));
    title(c, heading, sub);
    DlRect area = dl_make_rect(UI_MARGIN_X, 330, 1680, 560);
    unsigned rows = app_shell_meta_rows(in->shell, m), focus = ui_scr_focus(in, NAV_META);
    /* The worker always ends a search (results, none, failed): the spinner shows only while it runs. */
    if (s->appid != appid || s->state == UI_META_SEARCHING || s->state == UI_META_NONE)
        ui_message(c, area, i18n_text(I18N_SYS_META_SEARCHING), i18n_text(I18N_SYS_META_SEARCHING_BODY), s->appid == appid && s->state == UI_META_SEARCHING);
    else if (s->state == UI_META_FAILED)
        ui_message(c, area, i18n_text(I18N_SYS_META_FAILED), i18n_text(I18N_SYS_META_FAILED_BODY), 0);
    else if (!rows) ui_message(c, area, i18n_text(I18N_SYS_META_NONE), i18n_text(I18N_SYS_META_NONE_BODY), 0);
    else value_rows(v, c, in, area, rows, focus, overlay, 1, meta_text);
    if (overlay) return;
    UiHint hints[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_SELECT)}, {{UI_ICON_TRIANGLE, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_SEARCH_AGAIN)},
                      {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_BACK)}};
    ui_scr_finish(c, in, rows ? hints : hints + 1, rows ? 3 : 2);
}

/* ---------- Okładka: wybór własnej okładki (Steam / SteamGridDB) ---------- */
static const char *sgdb_status(const UiCoverPick *p, char *line, size_t capacity)
{
    /* A title search (a game outside Steam) names the SteamGridDB game it found: a wrong match is fixed with "Szukaj inną nazwą…". */
    if (p->sgdb_search && p->sgdb_title[0] && (p->sgdb == UI_SGDB_OK || p->sgdb == UI_SGDB_EMPTY)) {
        I18N_FORMAT(line, capacity, p->sgdb == UI_SGDB_OK ? I18N_SYS_COVER_SGDB_FOUND : I18N_SYS_COVER_SGDB_FOUND_EMPTY, I18N_ARG_STR("title", p->sgdb_title));
        return line;
    }
    switch (p->sgdb) {
    case UI_SGDB_NO_KEY: return i18n_text(I18N_SYS_COVER_SGDB_NO_KEY);
    case UI_SGDB_KEY_REFUSED: return i18n_text(I18N_SYS_COVER_SGDB_KEY_REFUSED);
    case UI_SGDB_ERROR: return i18n_text(GAME_ID_IS_STEAM(p->appid) ? I18N_SYS_COVER_SGDB_ERROR_STEAM : I18N_SYS_COVER_SGDB_ERROR_PLATFORM);
    case UI_SGDB_EMPTY: return i18n_text(I18N_SYS_COVER_SGDB_EMPTY);
    case UI_SGDB_LISTING: return i18n_text(I18N_SYS_COVER_SGDB_LISTING);
    case UI_SGDB_NO_MATCH: return i18n_text(I18N_SYS_COVER_SGDB_NO_MATCH);
    case UI_SGDB_RATE: return i18n_text(I18N_SYS_COVER_SGDB_RATE);
    default: return "";
    }
}
void ui_scr_cover_pick(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay)
{
    const UiModel *m = in->model;
    const UiCoverPick *p = &m->cover_pick;
    uint32_t appid = in->shell->game_appid;
    ui_scr_top_bar(c, in, i18n_text(I18N_SYS_TOPBAR_GAME_DETAILS));
    const char *name = "";
    if (m->detail.game.appid == appid) name = m->detail.game.name;
    char heading[UI_NAME_BYTES + 32];
    if (name[0]) I18N_FORMAT(heading, sizeof(heading), I18N_SYS_COVER_TITLE_NAME, I18N_ARG_STR("name", name));
    else snprintf(heading, sizeof(heading), "%s", i18n_text(I18N_SYS_COVER_TITLE));
    int steam = GAME_ID_IS_STEAM(appid);   /* other platforms: their own images are labelled with the platform's name */
    const char *platform = steam ? "Steam" : ui_provider_label(GAME_ID_PROVIDER(appid)) ? ui_provider_label(GAME_ID_PROVIDER(appid)) : "";
    title(c, heading, i18n_text(steam ? I18N_SYS_COVER_SUBTITLE_STEAM : I18N_SYS_COVER_SUBTITLE_PLATFORM));
    unsigned rows = app_shell_cover_rows(m), count = p->count < UI_PICK_COVERS ? p->count : UI_PICK_COVERS;
    unsigned focus = ui_scr_focus(in, NAV_COVER);
    int search = app_shell_cover_search_row(m);   /* "Szukaj inną nazwą…" (games outside Steam), -1 none */
    if (p->appid != appid || p->state == UI_PICK_LISTING || p->state == UI_PICK_NONE) {
        ui_message(c, dl_make_rect(UI_MARGIN_X, 330, 1680, 420), i18n_text(I18N_SYS_COVER_LOADING), i18n_text(I18N_SYS_COVER_LOADING_BODY), 1);
    } else {
        const float w = UI_COVER_GRID_W, h = UI_COVER_GRID_H, step = UI_COVER_GRID_W + 48.0f, top = 340.0f;
        /* Whole cards only, inside the TV margins (the strip moves by one card). */
        /* stepped like the other lists (only the value read here never moved: the focus ring left the screen, PS5 2026-10-29) */
        float start = v ? ui_anim_step(&v->list, in->now, &c->animating) : 0.0f;
        unsigned first = start > 0.0f ? (unsigned)(start + 0.5f) : 0u;
        for (unsigned i = first; i < rows && i < first + UI_COVER_PICK_VISIBLE; ++i) {
            float x = UI_MARGIN_X + (float)(i - first) * step;
            DlRect r = dl_make_rect(x, top, w, h);
            int focused = !overlay && i == focus;
            if (i < count) {
                const UiCoverCandidate *k = &p->items[i];
                ui_cover(c, r, k->texture, k->state, "", UI_RADIUS_COVER);
                if (k->chosen) (void)ui_badge(c, r.x + 10, r.y + 10, i18n_text(I18N_SYS_COVER_CHOSEN), c->colors->success, c->colors->overlay, 0.9f);
                /* Source, then what it is (SteamGridDB: the image size), "brak grafiki" for a missing Steam asset. */
                char label[64];
                if (k->kind == UI_PICK_KIND_SGDB && k->width && k->height) snprintf(label, sizeof(label), "%u×%u", k->width, k->height);
                else snprintf(label, sizeof(label), "%s", k->kind == UI_PICK_KIND_SGDB ? i18n_text(I18N_SYS_COVER_KIND_GRID) : app_shell_cover_kind_label(k->kind));
                (void)ui_text_fit(c, UI_FONT_SMALL, k->kind == UI_PICK_KIND_SGDB ? "SteamGridDB" : platform, x, top + h + 40, w, c->colors->muted);
                (void)ui_text_fit(c, UI_FONT_SMALL, label, x, top + h + 78, w, focused ? c->colors->text : c->colors->muted);
                if (k->state == COVER_UNAVAILABLE)
                    (void)ui_text_fit(c, UI_FONT_SMALL, i18n_text(I18N_SYS_COVER_MISSING), x, top + h + 116, w, c->colors->warning);
            } else if ((int)i == search) {
                /* "Szukaj inną nazwą…": SteamGridDB searched with a typed name (the last one shown under it). */
                ui_panel(c, r, UI_RADIUS_COVER, c->colors->panel, 1.0f);
                (void)ui_text_wrap(c, UI_FONT_BODY, i18n_text(I18N_SYS_COVER_SEARCH_OTHER), x + 20, top + h * 0.5f - 20, w - 40, 3, 40, c->colors->text);
                (void)ui_text_fit(c, UI_FONT_SMALL, "SteamGridDB", x, top + h + 40, w, c->colors->muted);
                if (p->query[0]) (void)ui_text_fit(c, UI_FONT_SMALL, p->query, x, top + h + 78, w, focused ? c->colors->text : c->colors->muted);
            } else {
                /* "Przywróć okładkę Steam": a plain card. */
                ui_panel(c, r, UI_RADIUS_COVER, c->colors->panel, 1.0f);
                (void)ui_text_wrap(c, UI_FONT_BODY, i18n_text(steam ? I18N_SYS_COVER_RESTORE_STEAM : I18N_SYS_COVER_RESTORE_DEFAULT), x + 20, top + h * 0.5f - 20, w - 40, 3, 40,
                                   p->custom ? c->colors->text : c->colors->muted);
            }
            if (focused) ui_focus_ring(c, r, UI_RADIUS_COVER);
        }
        const char *status = p->apply == UI_APPLY_RUNNING ? i18n_text(I18N_SYS_COVER_APPLYING) :
                             p->apply == UI_APPLY_FAILED ? i18n_text(I18N_SYS_COVER_APPLY_FAILED) :
                             p->state == UI_PICK_FAILED ? i18n_text(I18N_SYS_COVER_LIST_FAILED) :
                             /* a local game without its own cover.* and without a Steam AppID (docs/LOCAL_GAMES.md section 11) */
                             p->state == UI_PICK_READY && !count && GAME_ID_PROVIDER(appid) == PROVIDER_LOCAL ?
                             i18n_text(I18N_SYS_COVER_LOCAL_NONE) : "";
        if (*status) (void)ui_text_fit(c, UI_FONT_BODY, status, UI_MARGIN_X + 4, 860, 1680,
                                       p->apply == UI_APPLY_FAILED || p->state == UI_PICK_FAILED ? c->colors->warning : c->colors->text);
        char sgdb_line[UI_SGDB_TITLE_BYTES + 96];
        const char *sgdb = sgdb_status(p, sgdb_line, sizeof(sgdb_line));
        if (*sgdb) (void)ui_text_fit(c, UI_FONT_SMALL, sgdb, UI_MARGIN_X + 4, 912, 1680, c->colors->muted);
        if (p->state == UI_PICK_READY && !count) (void)ui_text_fit(c, UI_FONT_SMALL, i18n_text(I18N_SYS_COVER_NONE), UI_MARGIN_X + 4, 952, 1680, c->colors->muted);
    }
    if (overlay) return;
    UiHint hints[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(focus < count ? I18N_SYS_HINT_SELECT : (int)focus == search ? I18N_SYS_HINT_SEARCH : I18N_SYS_HINT_RESTORE)},
                      {{UI_ICON_DPAD_HORIZONTAL, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_POSITION)},
                      {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_BACK)}};
    ui_scr_finish(c, in, rows ? hints : hints + 2, rows ? 3 : 1);
}

/* ---------- Steam Cloud: decyzja ---------- */
static void side_card(UiCanvas *c, DlRect r, const char *heading, uint64_t latest, uint64_t bytes, uint32_t files, int newer)
{
    ui_scr_rec(c, dl_bordered_rect(c->dl, r, UI_RADIUS_MEDIUM, dl_rgb(c->colors->panel), newer ? 3.0f : 1.0f,
                                   dl_rgb(newer ? c->colors->accent : c->colors->divider)));
    (void)ui_text_fit(c, UI_FONT_BODY, heading, r.x + 28, r.y + 54, r.w - 56, c->colors->text);
    char date[32], size[32], line[96];
    if (!latest || game_details_date(latest, date)) snprintf(date, sizeof(date), "%s", i18n_text(I18N_SYS_CLOUD_NO_DATA));
    I18N_FORMAT(line, sizeof(line), I18N_SYS_CLOUD_LAST_CHANGE, I18N_ARG_STR("date", date));
    (void)ui_text_fit(c, UI_FONT_SMALL, line, r.x + 28, r.y + 106, r.w - 56, newer ? c->colors->accent : c->colors->text);
    ui_format_bytes(bytes, size);
    I18N_FORMAT(line, sizeof(line), I18N_SYS_CLOUD_SIZE, I18N_ARG_STR("size", size));
    (void)ui_text_fit(c, UI_FONT_SMALL, line, r.x + 28, r.y + 150, r.w - 56, c->colors->text);
    char number[16];
    I18N_FORMAT(line, sizeof(line), I18N_SYS_CLOUD_SAVES, I18N_ARG_UINT("count", files), I18N_ARG_STR("number", count_number(files, number)));
    (void)ui_text_fit(c, UI_FONT_SMALL, line, r.x + 28, r.y + 194, r.w - 56, c->colors->text);
    if (newer) (void)ui_badge(c, r.x + r.w - 150, r.y + 22, i18n_text(I18N_SYS_CLOUD_NEWER), c->colors->overlay, c->colors->accent, 1.0f);
}
void ui_scr_cloud(UiCanvas *c, const UiFrameInput *in)
{
    const UiModel *m = in->model;
    const UiCloud *k = &m->cloud;
    const AppShell *s = in->shell;
    DlRect r = dialog(c, 1260, 780);
    int conflict = k->choice == UI_CLOUD_CHOICE_CONFLICT;
    unsigned cloud_provider = GAME_ID_PROVIDER(k->appid);   /* Epic / GOG Cloud of their games (docs/EPIC_CLOUD.md, docs/GOG_CLOUD.md) */
    (void)ui_text(c, UI_FONT_POLISH, i18n_text(conflict ? (cloud_provider == PROVIDER_EPIC ? I18N_SYS_CLOUD_CONFLICT_EPIC : cloud_provider == PROVIDER_GOG ?
                  I18N_SYS_CLOUD_CONFLICT_GOG : I18N_SYS_CLOUD_CONFLICT_STEAM) : I18N_SYS_CLOUD_CONFIRM_ACCOUNT),
                  r.x + 48, r.y + 84, c->colors->text);
    const char *name = game_name(m, k->appid);
    if (name[0]) (void)ui_text_fit(c, UI_FONT_BODY, name, r.x + 48, r.y + 140, r.w - 96, c->colors->muted);
    float y = r.y + 172;
    if (k->state != UI_CLOUD_DECISION) {
        ui_message(c, dl_make_rect(r.x, y, r.w, 300), i18n_text(I18N_SYS_CLOUD_SYNCING), NULL, 1);
    } else if (conflict) {
        float w = 0.5f * (r.w - 96 - 24);
        side_card(c, dl_make_rect(r.x + 48, y, w, 224), i18n_text(I18N_SYS_CLOUD_LOCAL), k->local_latest, k->local_bytes, k->local_files,
                  k->local_latest > k->remote_latest);
        side_card(c, dl_make_rect(r.x + 72 + w, y, w, 224), i18n_text(I18N_SYS_CLOUD_REMOTE), k->remote_latest, k->remote_bytes, k->remote_files,
                  k->remote_latest > k->local_latest);
        char line[96];
        I18N_FORMAT(line, sizeof(line), I18N_SYS_CLOUD_CONFLICTS, I18N_ARG_UINT("count", k->conflicts));
        (void)ui_text_fit(c, UI_FONT_SMALL, line, r.x + 52, y + 270, r.w - 104, c->colors->muted);
    } else {
        (void)ui_text_wrap(c, UI_FONT_SMALL, i18n_text(I18N_SYS_CLOUD_FIRST_SYNC), r.x + 52, y + 30, r.w - 104, 3, 40, c->colors->text);
        char line[128], local[48], remote[48];
        char number[16];
        I18N_FORMAT(local, sizeof(local), I18N_SYS_CLOUD_FILES, I18N_ARG_UINT("count", k->local_files),
                    I18N_ARG_STR("number", count_number(k->local_files, number)));
        I18N_FORMAT(remote, sizeof(remote), I18N_SYS_CLOUD_FILES, I18N_ARG_UINT("count", k->remote_files),
                    I18N_ARG_STR("number", count_number(k->remote_files, number)));
        I18N_FORMAT(line, sizeof(line), I18N_SYS_CLOUD_FILES_BOTH, I18N_ARG_STR("local", local), I18N_ARG_STR("remote", remote));
        (void)ui_text_fit(c, UI_FONT_SMALL, line, r.x + 52, y + 170, r.w - 104, c->colors->muted);
    }
    (void)ui_text_fit(c, UI_FONT_SMALL, i18n_text(I18N_SYS_CLOUD_BACKUP), r.x + 52,
                      y + 314, r.w - 104, c->colors->accent);
    const char *warning = k->first_overwrite ? i18n_text(I18N_SYS_CLOUD_FIRST_OVERWRITE) :
                          k->pending_remote ? i18n_text(I18N_SYS_CLOUD_PENDING_REMOTE) : "";
    if (*warning) (void)ui_text_fit(c, UI_FONT_SMALL, warning, r.x + 52, y + 356, r.w - 104, c->colors->warning);
    unsigned focus = in->nav->view == NAV_CLOUD ? in->nav->exit_choice : 0;
    for (unsigned i = 0; i < s->item_count && i < 4; ++i) {
        char value[64];
        const char *label = app_shell_item_label(s, m, i, value, sizeof(value));
        ui_button(c, dl_make_rect(r.x + 48, y + 392 + (float)i * 70.0f, r.w - 96, 60), label, value, i == focus, s->items[i].enabled);
    }
    UiHint hints[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_SELECT)}, {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_NOT_NOW)}};
    ui_scr_finish(c, in, hints, 2);
}

/* ---------- Uruchamianie ---------- */
static void step_marker(UiCanvas *c, float cx, float cy, int state)
{
    DlColor ink = dl_rgb(c->colors->overlay);
    if (state == UI_STEP_ACTIVE) { ui_spinner(c, cx, cy, 14); return; }
    if (state == UI_STEP_DONE) {
        ui_scr_rec(c, dl_circle(c->dl, cx, cy, 16, dl_rgb(c->colors->success)));
        ui_scr_rec(c, dl_capsule(c->dl, cx - 8, cy + 1, cx - 3, cy + 6, 4, ink));
        ui_scr_rec(c, dl_capsule(c->dl, cx - 3, cy + 6, cx + 8, cy - 6, 4, ink));
    } else if (state == UI_STEP_FAILED) {
        ui_scr_rec(c, dl_circle(c->dl, cx, cy, 16, dl_rgb(c->colors->danger)));
        ui_scr_rec(c, dl_capsule(c->dl, cx - 6, cy - 6, cx + 6, cy + 6, 4, ink));
        ui_scr_rec(c, dl_capsule(c->dl, cx - 6, cy + 6, cx + 6, cy - 6, 4, ink));
    } else {
        ui_scr_rec(c, dl_ring(c->dl, cx, cy, 15, 3, dl_rgb(c->colors->muted)));
        if (state == UI_STEP_SKIPPED) ui_scr_rec(c, dl_capsule(c->dl, cx - 6, cy, cx + 6, cy, 4, dl_rgb(c->colors->muted)));
    }
}
/* Step line: the step text alone, or a whole sentence with " — pominięto" / " — błąd" (keys with {step}). */
static void step_line(char *out, size_t capacity, const char *step, int state)
{
    if (state == UI_STEP_SKIPPED) I18N_FORMAT(out, capacity, I18N_SYS_LAUNCH_STEP_SKIPPED, I18N_ARG_STR("step", step));
    else if (state == UI_STEP_FAILED) I18N_FORMAT(out, capacity, I18N_SYS_LAUNCH_STEP_FAILED, I18N_ARG_STR("step", step));
    else snprintf(out, capacity, "%s", step);
}
/* A text the bridge passes as a code (docs/I18N.md section 9): resolved in the active language; without a code the deprecated
 * fixed text (built-in Polish, or a model filled by a test harness). */
static const char *code_text(const I18nCode *code, const char *fallback, char *out, size_t cap)
{
    if (i18n_code_ok(code) && i18n_code_text(code, out, cap) >= 0 && out[0]) return out;
    return fallback ? fallback : "";
}
void ui_scr_launch(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay)
{
    (void)v;
    const UiModel *m = in->model;
    const UiLaunch *l = &m->launch;
    const AppShell *s = in->shell;
    ui_scr_top_bar(c, in, NULL);
    uint32_t texture = 0;
    int cover = ui_scr_cover(in, l->appid, &texture);
    const char *name = l->name[0] ? l->name : game_name(m, l->appid);
    ui_cover(c, dl_make_rect(UI_MARGIN_X, 196, UI_COVER_DETAIL_W, UI_COVER_DETAIL_H), texture, cover, name, UI_RADIUS_LARGE);
    (void)ui_text_wrap(c, UI_FONT_POLISH, name[0] ? name : i18n_text(I18N_SYS_LAUNCH_GAME), 600, 262, 1200, 2, 74, c->colors->text);
    int result = l->state == UI_LAUNCH_RESULT, failed = l->state == UI_LAUNCH_FAILED;
    int adjusted = result && l->relaunch_changes;
    /* 1.4.3: a start that failed for the runtime follows the runtime job (its progress, then "start the game" or the restart) */
    int rt = failed ? app_shell_launch_runtime(s, m) : APP_RT_LINE_NONE;
    if (rt == APP_RT_LINE_RUNNING || rt == APP_RT_LINE_READY || rt == APP_RT_LINE_RESTART || rt == APP_RT_LINE_RECOVER)
        (void)ui_text(c, UI_FONT_BODY, i18n_text(rt == APP_RT_LINE_RUNNING ? I18N_RUNTIME_FETCH_LAUNCH_TITLE : rt == APP_RT_LINE_READY ?
                                                 I18N_RUNTIME_FETCH_LAUNCH_READY_TITLE : rt == APP_RT_LINE_RECOVER ? I18N_RUNTIME_FETCH_LAUNCH_RECOVER_TITLE :
                                                 I18N_RUNTIME_FETCH_LAUNCH_RESTART_TITLE), 600, 410,
                      rt == APP_RT_LINE_READY ? c->colors->success : rt == APP_RT_LINE_RESTART ? c->colors->warning : rt == APP_RT_LINE_RECOVER ? c->colors->danger : c->colors->text);
    else (void)ui_text(c, UI_FONT_BODY, i18n_text(result ? I18N_SYS_LAUNCH_SESSION_ENDED : failed ? I18N_SYS_LAUNCH_FAILED :
                                   l->state == UI_LAUNCH_IDLE ? I18N_SYS_LAUNCH_FINISHED : I18N_SYS_LAUNCH_STARTING), 600, 410,
                  failed ? c->colors->danger : c->colors->text);
    char line[160], detail[256];
    if (result) {
        int launcher_exit = adjusted && l->outcome == UI_OUTCOME_CLEAN;
        const char *outcome = launcher_exit ? i18n_text(I18N_RELAUNCH_LAUNCHER_EXIT) : ui_launch_outcome_text(l->outcome);
        if(l->online_stage>=SO_STAGE_TITLE&&l->online_stage<=SO_STAGE_SUD){
            static const unsigned reasons[]={
                I18N_ONLINE_TITLE_STOPPED,I18N_ONLINE_CHANNEL_FAILED,I18N_ONLINE_REQUEST_FAILED,
                I18N_ONLINE_WAIT_FAILED,I18N_ONLINE_READY_STOPPED,I18N_ONLINE_WAIT_TIMEOUT,
                I18N_ONLINE_HELPER_EXITED,I18N_ONLINE_LOADER_FAILED,I18N_ONLINE_PROGRAM_MISSING,
                I18N_ONLINE_ENV_FAILED,I18N_ONLINE_SERVER_FAILED,I18N_ONLINE_BAD_RESPONSE,I18N_ONLINE_BAD_PATH,I18N_ONLINE_SUD_OFF};
            _Static_assert(sizeof(reasons)/sizeof(reasons[0])==SO_STAGE_SUD-SO_STAGE_TITLE+1,"online startup keys");
            outcome=i18n_text(reasons[l->online_stage-SO_STAGE_TITLE]);
        }else if(l->online_failure){
            unsigned stage=l->online_failure-1;
            outcome=i18n_text(stage==7?I18N_VALVE_INCOMPATIBLE:stage==8?I18N_VALVE_REFUSED:stage==1||stage==9?I18N_ONLINE_ACCOUNT_ERROR:stage==2?I18N_ONLINE_STORAGE_ERROR:
                              stage==3?I18N_ONLINE_VERIFY_ERROR:stage==10?I18N_ONLINE_NETWORK_ERROR:
                              stage>=11?I18N_ONLINE_CEG_ERROR:I18N_ONLINE_HOST_ERROR);
        }
        if(l->online_stage){
            I18N_FORMAT(line,sizeof(line),I18N_ONLINE_LAUNCH_FAILED,I18N_ARG_UINT("code",l->online_stage));
            (void)ui_text_fit(c,UI_FONT_BODY,line,600,464,1200,c->colors->warning);
            (void)ui_text_wrap(c,UI_FONT_SMALL,outcome,600,503,1200,2,34,c->colors->muted);
        }else{
            (void)ui_text_fit(c, UI_FONT_BODY, outcome[0] ? outcome : i18n_text(I18N_SYS_LAUNCH_OUTCOME_UNKNOWN), 600, 470, 1200,
                              l->outcome == UI_OUTCOME_CLEAN && !launcher_exit ? c->colors->success : c->colors->warning);
            char duration[32], date[32];
            if (l->ended_at > l->started_at && l->started_at) {
                ui_format_duration((uint32_t)(l->ended_at - l->started_at > UINT32_MAX - 1u ? UINT32_MAX - 1u : l->ended_at - l->started_at),
                                   duration);
                I18N_FORMAT(line, sizeof(line), I18N_SYS_LAUNCH_SESSION_TIME, I18N_ARG_STR("time", duration));
            } else if (l->started_at && !game_details_date(l->started_at, date)) I18N_FORMAT(line, sizeof(line), I18N_SYS_LAUNCH_STARTED_AT, I18N_ARG_STR("date", date));
            else snprintf(line, sizeof(line), "%s", i18n_text(I18N_SYS_LAUNCH_SESSION_TIME_UNKNOWN));
            (void)ui_text_fit(c, UI_FONT_SMALL, l->playing_blocked ? i18n_text(I18N_FAMILY_BLOCKED) : line, 600, 520, 1200,
                              l->playing_blocked ? c->colors->warning : c->colors->muted);
        }
        float upload_y = adjusted ? 571 : 594;
        step_marker(c, 616, upload_y - 14, l->after_cloud);
        const char *cloud_name = ui_cloud_name(l->appid);
        if (l->cloud_off) I18N_FORMAT(line, sizeof(line), I18N_SYS_LAUNCH_UPLOAD_OFF, I18N_ARG_STR("cloud", cloud_name));
        else {
            char step[96];
            I18N_FORMAT(step, sizeof(step), I18N_SYS_LAUNCH_UPLOAD, I18N_ARG_STR("cloud", cloud_name));
            step_line(line, sizeof(line), step, l->after_cloud);
        }
        (void)ui_text_fit(c, UI_FONT_BODY, line, 652, upload_y, 1150, l->after_cloud == UI_STEP_PENDING ? c->colors->muted : c->colors->text);
        if (l->cloud_off) (void)ui_text_fit(c, UI_FONT_SMALL, i18n_text(I18N_SYS_LAUNCH_SAVES_LOCAL_ONLY),
                                            652, upload_y + 42, 1150, c->colors->muted);
        else if (l->after_cloud == UI_STEP_PENDING) (void)ui_text_fit(c, UI_FONT_SMALL, i18n_text(GAME_ID_PROVIDER(l->appid) == PROVIDER_EPIC ?
                                                                        I18N_SYS_LAUNCH_WAITING_EPIC : GAME_ID_PROVIDER(l->appid) == PROVIDER_GOG ?
                                                                        I18N_SYS_LAUNCH_WAITING_GOG : I18N_SYS_LAUNCH_WAITING_STEAM),
                                                                        652, upload_y + 42, 1150, c->colors->muted);
        else if (l->after_cloud == UI_STEP_FAILED) {
            /* The upload stays pending on disk: retried at the next start or before the next launch. */
            const char *cloud = code_text(&m->cloud.message_code, m->cloud.message, detail, sizeof(detail));
            if (cloud[0]) I18N_FORMAT(line, sizeof(line), I18N_SYS_LAUNCH_UPLOAD_PENDING_MESSAGE, I18N_ARG_STR("message", cloud));
            else snprintf(line, sizeof(line), "%s", i18n_text(I18N_SYS_LAUNCH_UPLOAD_PENDING));
            (void)ui_text_wrap(c, UI_FONT_SMALL, line, 652, upload_y + 42, 1150, 2, 34, c->colors->warning);
        }
        if (l->after_cloud == UI_STEP_ACTIVE && m->cloud.total)
            ui_progress(c, dl_make_rect(652, upload_y + 28, 600, 8), (float)((double)m->cloud.done / (double)m->cloud.total), c->colors->accent);
        if (adjusted) {
            static const struct { uint8_t change; unsigned key; } labels[] = {
                {SESSION_CHANGE_EXECUTABLE, I18N_RELAUNCH_EXECUTABLE}, {SESSION_CHANGE_ARGUMENTS, I18N_RELAUNCH_ARGUMENTS},
                {SESSION_CHANGE_WORKDIR, I18N_RELAUNCH_WORKDIR}, {SESSION_CHANGE_EPIC_ARGS, I18N_RELAUNCH_EPIC_ARGS}};
            (void)ui_text_wrap(c, UI_FONT_BODY, i18n_text(I18N_RELAUNCH_NOTICE), 600, 688, 660, 3, 37, c->colors->warning);
            unsigned row = 0;
            for (unsigned i = 0; i < sizeof(labels) / sizeof(*labels); ++i) if (l->relaunch_changes & labels[i].change) {
                (void)ui_text_fit(c, UI_FONT_SMALL, i18n_text(labels[i].key), 620 + (float)(row % 2) * 320,
                                  802 + (float)(row / 2) * 30, 318, c->colors->text);
                ++row;
            }
        }
        /* 1.4.5: the memory fix question (Yes / No under it), then how the answer went (docs/GAME_PROFILES.md) */
        if (l->memory_fix == UI_MEMFIX_ASK) {
            if (adjusted) {
                (void)ui_text_wrap(c, UI_FONT_SMALL, i18n_text(I18N_CRASH_MEMORY_FIX_QUESTION), 600, 873, 660, 2, 27, c->colors->warning);
                (void)ui_text_fit(c, UI_FONT_SMALL, i18n_text(I18N_CRASH_MEMORY_FIX_DETAIL), 600, 942, 1200, c->colors->muted);
            } else {
                (void)ui_text_fit(c, UI_FONT_BODY, i18n_text(I18N_CRASH_MEMORY_FIX_QUESTION), 600, 714, 1200, c->colors->warning);
                (void)ui_text_fit(c, UI_FONT_SMALL, i18n_text(I18N_CRASH_MEMORY_FIX_DETAIL), 600, 752, 1200, c->colors->muted);
            }
        } else if (l->memory_fix != UI_MEMFIX_NONE) {
            unsigned key = l->memory_fix == UI_MEMFIX_SAVING ? I18N_CRASH_MEMORY_FIX_SAVING : l->memory_fix == UI_MEMFIX_ENABLED ?
                           I18N_CRASH_MEMORY_FIX_ENABLED : l->memory_fix == UI_MEMFIX_DECLINED ? I18N_CRASH_MEMORY_FIX_DECLINED : I18N_CRASH_MEMORY_FIX_FAILED;
            if (adjusted && l->memory_fix == UI_MEMFIX_DECLINED) key = I18N_RELAUNCH_MEMORY_DECLINED;
            uint32_t color = l->memory_fix == UI_MEMFIX_ENABLED ? c->colors->success :
                             l->memory_fix == UI_MEMFIX_FAILED ? c->colors->danger : c->colors->muted;
            if (adjusted) (void)ui_text_wrap(c, UI_FONT_SMALL, i18n_text(key), 600, 873, 660, 2, 27, color);
            else (void)ui_text_fit(c, UI_FONT_BODY, i18n_text(key), 600, 714, 1200, color);
        }
    } else {
        const char *labels[UI_LAUNCH_STEPS] = {i18n_text(I18N_SYS_LAUNCH_STEP_CHECK), i18n_text(GAME_ID_PROVIDER(l->appid) == PROVIDER_EPIC ?
                                               I18N_SYS_LAUNCH_STEP_CLOUD_EPIC : GAME_ID_PROVIDER(l->appid) == PROVIDER_GOG ? I18N_SYS_LAUNCH_STEP_CLOUD_GOG :
                                               I18N_SYS_LAUNCH_STEP_CLOUD_STEAM), i18n_text(I18N_SYS_LAUNCH_STEP_RUNTIME)};
        for (unsigned i = 0; i < UI_LAUNCH_STEPS; ++i) {
            float y = 470.0f + (float)i * 62.0f;
            step_marker(c, 616, y - 14, l->steps[i]);
            if (i == UI_LAUNCH_STEP_CLOUD && l->cloud_off) I18N_FORMAT(line, sizeof(line), I18N_SYS_LAUNCH_STEP_OFF, I18N_ARG_STR("step", labels[i]));
            else if (i == UI_LAUNCH_STEP_CLOUD && l->cloud_offline) I18N_FORMAT(line, sizeof(line), I18N_SYS_LAUNCH_STEP_OFFLINE, I18N_ARG_STR("step", labels[i]));
            else step_line(line, sizeof(line), labels[i], l->steps[i]);
            (void)ui_text_fit(c, UI_FONT_BODY, line, 652, y, 1150, l->steps[i] == UI_STEP_PENDING ? c->colors->muted : c->colors->text);
        }
        if (l->steps[UI_LAUNCH_STEP_CLOUD] == UI_STEP_ACTIVE && m->cloud.appid == l->appid && m->cloud.total)
            ui_progress(c, dl_make_rect(652, 552, 600, 6), (float)((double)m->cloud.done / (double)m->cloud.total), c->colors->accent);
        const char *message = "", *second = "";
        uint32_t color = c->colors->muted;
        char rt_line[256], reason[64];
        if (rt == APP_RT_LINE_RUNNING) {   /* the job's line and bar, what happens next under it */
            float fraction;
            (void)app_shell_runtime_line(m, 0, rt_line, sizeof(rt_line), &fraction);
            ui_progress(c, dl_make_rect(600, 712, 600, 6), fraction, c->colors->accent);
            message = rt_line; color = c->colors->text; second = i18n_text(I18N_RUNTIME_FETCH_LAUNCH_RUNNING);
        } else if (rt == APP_RT_LINE_READY) { message = i18n_text(I18N_RUNTIME_FETCH_NOTICE_READY); color = c->colors->success; }
        else if (rt == APP_RT_LINE_RESTART) { message = i18n_text(I18N_RUNTIME_FETCH_LAUNCH_RESTART); color = c->colors->warning; }
        else if (rt == APP_RT_LINE_FAILED || rt == APP_RT_LINE_RECOVER) {   /* the job's own end (rt_end_*), a later state check keeps it */
            app_shell_system_error(m->system.rt_end_class, m->system.rt_end_error, reason, sizeof(reason));
            I18N_FORMAT(rt_line, sizeof(rt_line), rt == APP_RT_LINE_RECOVER ? I18N_RUNTIME_FETCH_LAUNCH_RECOVER : I18N_RUNTIME_FETCH_LAUNCH_FAILED,
                        I18N_ARG_STR("reason", reason));
            message = rt_line; color = c->colors->warning;
        } else if (failed && (i18n_code_key(&l->reason_code) == I18N_FAMILY_BLOCKED || i18n_code_key(&l->reason_code) == I18N_FAMILY_UNKNOWN ||
                               i18n_code_key(&l->reason_code) == I18N_FAMILY_LOST)) {
            message = i18n_text(i18n_code_key(&l->reason_code)); color = c->colors->warning;
        } else if (failed && l->online_stage) {
            I18N_FORMAT(line,sizeof(line),I18N_ONLINE_LAUNCH_FAILED,I18N_ARG_UINT("code",l->online_stage));
            message=line;color=c->colors->warning;
            /* No free-form notes or profile fields on a Steam Online failure. */
            second=i18n_code_ok(&l->reason_code)&&!l->reason_code.count?
                i18n_text(i18n_code_key(&l->reason_code)):ui_launch_error_text(l->error);
        } else if (failed && l->error == UI_LAUNCH_E_NO_DATA && m->system.data_access.stage) {
            ui_data_access_text(&m->system.data_access, -1, rt_line, sizeof(rt_line));
            message = rt_line; color = c->colors->warning;
        } else if (failed) {
            message = ui_launch_error_text(l->error); color = c->colors->warning;
            if (l->cloud_failed && m->cloud.appid == l->appid) second = code_text(&m->cloud.message_code, m->cloud.message, detail, sizeof(detail));
            else second = code_text(&l->reason_code, l->reason, detail, sizeof(detail));
        } else if (l->state == UI_LAUNCH_WAITING) {
            I18N_FORMAT(line, sizeof(line), I18N_SYS_LAUNCH_WAITING, I18N_ARG_UINT("seconds", l->wait_seconds));
            message = line;
        } else if (l->state == UI_LAUNCH_PREFLIGHT && ui_launch_stage_text(l->stage)[0]) {
            /* Preparation stage (game_launch.c); the prefix copy has a bar. */
            if (l->stage_total && l->stage_done <= l->stage_total) {
                I18N_FORMAT(line, sizeof(line), I18N_SYS_LAUNCH_PREPARING_PERCENT, I18N_ARG_STR("stage", ui_launch_stage_text(l->stage)),
                            I18N_ARG_UINT("percent", l->stage_done * 100u / l->stage_total));
                ui_progress(c, dl_make_rect(600, 712, 600, 6), (float)((double)l->stage_done / (double)l->stage_total), c->colors->accent);
            } else I18N_FORMAT(line, sizeof(line), I18N_SYS_LAUNCH_PREPARING, I18N_ARG_STR("stage", ui_launch_stage_text(l->stage)));
            message = line;
        } else if (l->state == UI_LAUNCH_CLOUD && m->cloud.state == UI_CLOUD_DECISION)
            message = i18n_text(GAME_ID_PROVIDER(l->appid) == PROVIDER_EPIC ? I18N_SYS_LAUNCH_DECISION_EPIC : GAME_ID_PROVIDER(l->appid) == PROVIDER_GOG ?
                      I18N_SYS_LAUNCH_DECISION_GOG : I18N_SYS_LAUNCH_DECISION_STEAM);
        else if (l->state == UI_LAUNCH_CLOUD && m->cloud.pending_remote) message = i18n_text(I18N_SYS_LAUNCH_PENDING_REMOTE);
        /* Per-launch notes use the actual prepared profile. */
        if (!failed && !*second) second = l->note == UI_LAUNCH_NOTE_CEG ? i18n_text(I18N_ONLINE_CEG_ENV) :
                                          l->note == UI_LAUNCH_NOTE_SCAN ? i18n_text(I18N_ONLINE_SCAN_HINT) :
                                          l->note == UI_LAUNCH_NOTE_AOW3_GUEST ? i18n_text(I18N_SYS_LAUNCH_NOTE_AOW3_GUEST) :
                                          l->note == UI_LAUNCH_NOTE_EPIC_OFFLINE ? i18n_text(I18N_SYS_LAUNCH_NOTE_EPIC_OFFLINE) :
                                          l->cloud_offline ? i18n_text(I18N_SYS_LAUNCH_NOTE_CLOUD_OFFLINE) :
                                          l->note == UI_LAUNCH_NOTE_CACHED_LICENCE ? i18n_text(I18N_SYS_LAUNCH_NOTE_CACHED_LICENCE) : "";
        if (*message) (void)ui_text_wrap(c, UI_FONT_SMALL, message, 600, 680, 1200, 2, 36, color);
        if (failed && l->online_stage)
            (void)ui_text_wrap(c, UI_FONT_SMALL, second, 600, 714, 1200, 2, 34, c->colors->muted);
        else if (*second) (void)ui_text_fit(c, UI_FONT_SMALL, second, 600, 752, 1200, c->colors->muted);
    }
    /* The way back from a game (runtime patch 0001: Options + Create held ~1 s), shown while it starts (backlog 2026-10-27). */
    if (!failed && !result && s->item_count < 2) {
        float x = 600.0f + ui_icon_width(UI_ICON_OPTIONS, 30) + 8.0f;
        ui_scr_rec(c, ui_icon_draw(c->dl, c->colors, UI_ICON_OPTIONS, 600, 878, 30, UI_ICON_STYLE_COLOR));
        ui_scr_rec(c, ui_icon_draw(c->dl, c->colors, UI_ICON_CREATE, x, 878, 30, UI_ICON_STYLE_COLOR));
        x += ui_icon_width(UI_ICON_CREATE, 30) + 14.0f;
        (void)ui_text_fit(c, UI_FONT_SMALL, i18n_text(I18N_SYS_LAUNCH_EXIT_HINT), x, 904, 1800 - x,
                          c->colors->muted);
    }
    unsigned focus = ui_scr_focus(in, NAV_LAUNCH);
    for (unsigned i = 0; i < s->item_count && i < (adjusted ? 4u : 3u); ++i) {
        char value[64];
        const char *label = app_shell_item_label(s, m, i, value, sizeof(value));
        ui_button(c, dl_make_rect(adjusted ? 1280 : 600, (adjusted ? 678 : 776) + (float)i * 62.0f, adjusted ? 520 : 760, 54),
                  label, value, !overlay && i == focus, s->items[i].enabled);
    }
    if (overlay) return;
    int running = l->state == UI_LAUNCH_PREFLIGHT || l->state == UI_LAUNCH_CLOUD;
    int closing = l->state == UI_LAUNCH_FAILED || l->state == UI_LAUNCH_RESULT;
    UiHint hints[] = {{{UI_ICON_CROSS, UI_ICON_NONE}, i18n_text(I18N_SYS_HINT_SELECT)},
                      {{UI_ICON_CIRCLE, UI_ICON_NONE}, i18n_text(running ? I18N_SYS_HINT_CANCEL : closing ? I18N_SYS_HINT_CLOSE : I18N_SYS_HINT_BACK)}};
    ui_scr_finish(c, in, s->item_count ? hints : hints + 1, s->item_count ? 2 : 1);
}
