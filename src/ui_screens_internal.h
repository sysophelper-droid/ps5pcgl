/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_UI_SCREENS_INTERNAL_H
#define PS5PCGL_UI_SCREENS_INTERNAL_H
#include "ui_screens.h"
#include "i18n.h"   /* texts of the catalogue (docs/I18N.md): i18n_text, I18N_FORMAT, i18n_count */
/* Pieces shared by ui_screens.c (WP-J1 screens) and ui_screens_system.c
 * (WP-J2 screens). Not a public API: only these two files include it. */

void ui_scr_rec(UiCanvas *c, int rc);
/* Brand bar, title crumb, account/download/controller status. */
void ui_scr_top_bar(UiCanvas *c, const UiFrameInput *in, const char *title);
/* B2: one platform's account badge in the top bar (PROVIDER_STEAM / PROVIDER_EPIC): UI_BADGE_ONLINE, OFFLINE (saved session,
 * cached library), CONNECTING (signing in, restoring), LOGOUT, ERROR, SIGNED_OUT; UI_BADGE_HIDDEN when the platform is not
 * available (Epic feature missing) or signed out with no games in the library while the other platform is shown. */
enum { UI_BADGE_HIDDEN = -1, UI_BADGE_ONLINE, UI_BADGE_OFFLINE, UI_BADGE_CONNECTING, UI_BADGE_LOGOUT, UI_BADGE_ERROR,
       UI_BADGE_SIGNED_OUT, UI_BADGE_COUNT };
int ui_scr_account_badge(const UiModel *m, unsigned provider);
const char *ui_scr_badge_text(int badge);   /* "" outside 0..UI_BADGE_COUNT-1 */
/* Hint bar + toast of the current notice. */
void ui_scr_finish(UiCanvas *c, const UiFrameInput *in, const UiHint *hints, unsigned count);
/* COVER_* of appid (texture set when READY). */
int ui_scr_cover(const UiFrameInput *in, uint32_t appid, uint32_t *texture);
/* Focus of the view drawn under an overlay (history) or of the current view. */
unsigned ui_scr_focus(const UiFrameInput *in, unsigned view);

/* Full-screen views (overlay = 1: drawn dimmed under a dialog, no hints). */
void ui_scr_help(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay);        /* Pomoc: the topics */
void ui_scr_help_page(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay);   /* one topic */
void ui_scr_report(UiCanvas *c, const UiFrameInput *in);
void ui_scr_login(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay);
void ui_scr_connection(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay);
void ui_scr_network(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay);
void ui_scr_cdn(UiCanvas *c, const UiFrameInput *in, int overlay);
void ui_scr_settings(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay);        /* the groups */
void ui_scr_settings_group(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay);  /* one group */
void ui_scr_search(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay);
void ui_scr_profile(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay);
void ui_scr_launch(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay);
void ui_scr_game_profile(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay);
void ui_scr_runtime(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay);
void ui_scr_config(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay, int lines);
void ui_scr_pick(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay);
void ui_scr_text(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay);
void ui_scr_cover_pick(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay);
void ui_scr_epic(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay);
void ui_scr_gog(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay);
void ui_scr_accounts(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay);   /* "Konta" (item 15) */
void ui_scr_meta(UiViewState *v, UiCanvas *c, const UiFrameInput *in, int overlay);       /* "Wyszukaj dane gry…" results */
/* Dialogs. */
void ui_scr_exit(UiCanvas *c, const UiFrameInput *in);
void ui_scr_logout(UiCanvas *c, const UiFrameInput *in);
void ui_scr_keys(UiCanvas *c, const UiFrameInput *in);
void ui_scr_cloud(UiCanvas *c, const UiFrameInput *in);
#endif
