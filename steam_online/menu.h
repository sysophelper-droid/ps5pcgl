/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_ONLINE_MENU_H
#define PS5PCGL_ONLINE_MENU_H
#include "online.h"
/* UI-thread value types. Resolve returned keys in the UI catalog. A confirmation
 * must be a response to this exact operation, never a setting from a recipe. */
enum { SO_MENU_MODE,SO_MENU_KEEP,SO_MENU_INVITES,SO_MENU_VISIBLE,SO_MENU_NOTICE,SO_MENU_CHAIN,SO_MENU_COUNT };
typedef struct { const char *label,*value;int enabled; } SoRow;
typedef struct { SoOptions options; SoSocial social; uint64_t owner;uint32_t app;int ceg; } SoMenu;
int so_menu_change(SoMenu *,unsigned row,int confirmed,const char **question);
SoRow so_menu_row(const SoMenu *,unsigned row);
int so_menu_friend(SoMenu *,uint64_t owner,const SoFriend *,int join);
const char *so_message(int result);
#endif
