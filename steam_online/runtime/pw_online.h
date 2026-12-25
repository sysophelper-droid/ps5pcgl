/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef PW_ONLINE_H
#define PW_ONLINE_H
#include "pw_helper_channel.h"
typedef struct {
    int fd,pressed;
    uint64_t next,seen,open,until;
    size_t offset;
    PwHelperSayLimit limit;
} PwOnline;
/* Title thread, before starting the helper. Send "say" notifications via
 * title_notify. Both sticks must be newly pressed after the prompt appears. */
int pw_online_begin(PwOnline *state,const char *prefix);
/* 1 permits the title to enter the game. Pass the return of pw_helper_start. */
int pw_online_ready(const PwOnline *state,int helper_status);
void pw_online_poll(PwOnline *state,uint64_t now_ms,int both,int (*notify)(const char *));
void pw_online_end(PwOnline *state);
#endif
