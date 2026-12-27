/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef PW_ONLINE_H
#define PW_ONLINE_H
#include "pw_helper_channel.h"
#include <pthread.h>
/* Initialize once before either thread starts. Do not copy a live mutex. */
#define PW_ONLINE_INIT { .lock=PTHREAD_MUTEX_INITIALIZER, .fd=-1 }
enum { PW_ONLINE_PATH=1024, PW_ONLINE_FILES=6 };
typedef struct {
    pthread_mutex_t lock;
    char directory[PW_ONLINE_PATH],path[PW_ONLINE_FILES][PW_ONLINE_PATH];
    int fd,pressed;
    uint64_t next,seen,open,until;
    size_t offset;
    PwHelperSayLimit limit;
} PwOnline;
/* Wine main thread, before starting the helper. Send "say" notifications via
 * title_notify. Both sticks must be newly pressed after the prompt appears. */
int pw_online_begin(PwOnline *state,const char *prefix);
/* 1 permits the title to enter the game. Pass the return of pw_helper_start. */
int pw_online_ready(PwOnline *state,int helper_status);
/* Only 1..13 are recognized host stage codes. Zero means no recognized error. */
int pw_online_error(PwOnline *state);
void pw_online_poll(PwOnline *state,uint64_t now_ms,int both,int (*notify)(const char *));
void pw_online_end(PwOnline *state);
/* While the helper starts: which of its output lines may enter the private log.
 * Only the loader's own numbered records and Wine's loading errors, never what
 * the Valve client or a game prints. */
void pw_online_trace(int on);
int pw_online_trace_line(const char *line);
#endif
