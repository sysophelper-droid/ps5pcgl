/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_RENDERER_H
#define PS5PCGL_RENDERER_H
#include <stdint.h>
#include "navigation.h"
#include "network_client.h"
#include "game_details.h"
#include "memory_budget.h"
#include "playtime_display.h"
#include "settings_store.h"
#define UI_WIDTH 1920
#define UI_HEIGHT 1080
/* The video loop owns this buffer and calls only when it needs a CPU frame. */
static inline int ui_raster_buffer_ensure(uint32_t **pixels)
{
    if (!*pixels) *pixels = memory_calloc((size_t)UI_WIDTH * UI_HEIGHT, sizeof(**pixels));
    return *pixels ? 0 : -1;
}
enum { LIBRARY_WAITING,LIBRARY_LOADING,LIBRARY_FAILED,LIBRARY_EMPTY,LIBRARY_NO_GAMES,LIBRARY_FILTER_EMPTY,LIBRARY_READY,LIBRARY_SEARCH_EMPTY };
int ui_library_state(const NetworkStatus *network);
const char *ui_library_message(const NetworkStatus *network);
const char *ui_library_error_hint(int failure);
const char *ui_refresh_error_hint(int failure);

uint32_t ui_next_utf8(const char **text);
int ui_has_glyph(uint32_t code);
int ui_text_width(const char *text, int role);
int ui_draw_screen(uint32_t *pixels, unsigned elapsed_ms, unsigned duration_ms, const char *build);
int ui_draw_navigation(uint32_t *pixels, const Navigation *state, const char *build);
int ui_draw_network(uint32_t *pixels,const Navigation *state,const NetworkStatus *network,const char *build);
int ui_draw_licenses(uint32_t *pixels,const Navigation *state,const NetworkStatus *network,const char *build);
int ui_draw_logout(uint32_t *pixels,const Navigation *state,const char *build);
int ui_draw_login(uint32_t *pixels,const Navigation *state,const NetworkStatus *network,uint64_t now,const char *build);
int ui_draw_settings(uint32_t *pixels,const Navigation *state,const SettingsStatus *settings,unsigned draft,const char *build);
int ui_draw_storage(uint32_t *pixels,const Navigation *state,const SettingsStatus *settings,unsigned draft,const char *build);
int ui_draw_connection(uint32_t *pixels,const Navigation *state,const NetworkStatus *network,const char *build);
int ui_draw_library(uint32_t *pixels,const Navigation *state,const NetworkStatus *network,const char *build);
int ui_draw_search(uint32_t *pixels,const Navigation *state,const SearchEditor *editor,const char *build);
int ui_draw_library_cover(uint32_t *pixels,const Navigation *state,const NetworkStatus *network,const CoverView *cover,const char *build);
/* Full names use measured UTF-8 rows, never a list ellipsis. */
int ui_game_name_rows(const char *name,char rows[7][257]);
int ui_draw_game(uint32_t *pixels,const Navigation *state,const GameDetails *details,int valid,const CoverView *cover,const char *build);
int ui_draw_location(uint32_t *pixels,const Navigation *state,const NetworkStatus *network);

#endif
