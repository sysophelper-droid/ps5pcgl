/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_UI_ONLINE_H
#define PS5PCGL_UI_ONLINE_H
#include <stdint.h>
/* Only display strings, catalogue keys and opaque row numbers cross into the UI. */
enum { ONLINE_OPEN=1,ONLINE_CANCEL,ONLINE_YES,ONLINE_FRIENDS,ONLINE_WORKSHOP,ONLINE_SYNC,
       ONLINE_PREV,ONLINE_NEXT,ONLINE_TOGGLE,ONLINE_REMOVE,ONLINE_JOIN,ONLINE_INVITE,
       ONLINE_OPTION=16,ONLINE_ENTRY=32,ONLINE_PAGE=8,ONLINE_ROWS=14 };
typedef struct {
    const char *label,*value;
    char title[257],game[257];
    unsigned command;
} UiOnlineRow;
typedef struct {
    uint32_t app;
    unsigned busy,count,percent,page,pages;
    const char *heading,*question,*status;
    UiOnlineRow rows[ONLINE_ROWS];
    unsigned report,downloaded,updated,kept,removed,manual,skipped,failed;
} UiOnline;
#endif
