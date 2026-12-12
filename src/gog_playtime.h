/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_GOG_PLAYTIME_H
#define PS5PCGL_GOG_PLAYTIME_H
/* GOG playtime (docs/GOG_CLOUD.md "Czas gry", GOG_DESIGN §6):
 *   GET  https://gameplay.gog.com/games/{productId}/users/{userId}/sessions -> {"time_sum": minutes, ...}
 *   POST https://gameplay.gog.com/games/{productId}/users/{userId}/sessions {"session_date": <start, Unix s>, "time": <minutes>} -> 201
 * The launch opens a queue entry (gog_playtime_begin, game_launch_start), the end of the session closes it with the
 * session log's times (gog_playtime_end, game_launch_finish), the after-session hook of the download manager (GOG session
 * known) sends the closed entries. Sessions under one minute are dropped, longer than GOG_PLAYTIME_SESSION_MAX_S too (no
 * invented data). Offline the entries wait (GOG_PLAYTIME_QUEUE_MAX, GOG_PLAYTIME_QUEUE_AGE_S, GOG_PLAYTIME_ATTEMPTS_MAX).
 * Reading time_sum for the library is gog_playtime_read (the account integration decides when; a missing answer is "no
 * data", never 0). Tokens, user id and product ids: never logged. */
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include "gog_auth.h"
#define GOG_PLAYTIME_HOST "gameplay.gog.com"
#define GOG_PLAYTIME_QUEUE_FILE "gog-playtime-queue.bin"
#define GOG_PLAYTIME_QUEUE_MAX 64u
#define GOG_PLAYTIME_QUEUE_AGE_S (30u*86400u)
#define GOG_PLAYTIME_OPEN_AGE_S (2u*86400u)
#define GOG_PLAYTIME_SESSION_MAX_S (24u*3600u)
#define GOG_PLAYTIME_ATTEMPTS_MAX 10u
#define GOG_PLAYTIME_JSON_MAX (64u*1024u)
#define GOG_PLAYTIME_SESSION_ID 40                /* runtime session id text (as GameLaunchReport.launch.session) */
enum {GOG_PLAYTIME_E_ARGUMENT=-100,GOG_PLAYTIME_E_AUTH=-101,GOG_PLAYTIME_E_RESPONSE=-102,GOG_PLAYTIME_E_SERVER=-103,
      GOG_PLAYTIME_E_STORE=-104,GOG_PLAYTIME_E_NO_TRANSPORT=-105};
/* Transport (the app: gog_cloud_http; tests: a fake). method "GET"/"POST"; headers complete lines; *body managed memory. */
typedef int (*GogPlaytimeHttp)(atomic_int *cancel,const char *method,const char *host,const char *path,const char *headers,
                               const unsigned char *body,size_t size,size_t limit,int *status,unsigned char **out,size_t *out_size);
void gog_playtime_set_transport(GogPlaytimeHttp http);
/* Pure (tests): {"time_sum": n} -> minutes. 0 or GOG_PLAYTIME_E_RESPONSE. */
int gog_playtime_parse(const char *json,size_t size,uint32_t *minutes);
/* Queue (dir = private root). begin: an open entry for session (0 or -1 errno). end: closes it (start < end, at most
 * GOG_PLAYTIME_SESSION_MAX_S, at least 60 s) or removes it: 0 closed, 1 removed / absent, -1 errno. now 0 = time(NULL). */
int gog_playtime_begin(const char *dir,uint32_t id,uint64_t product,const char *session,uint64_t now);
int gog_playtime_end(const char *dir,const char *session,uint32_t id,uint64_t start,uint64_t end,uint64_t now);
typedef struct {unsigned open,closed;} GogPlaytimeQueueInfo;
int gog_playtime_queue_info(const char *dir,uint64_t now,GogPlaytimeQueueInfo *out);
/* Sends the closed entries: 2xx removed; 401/403 stop (kept); 429/5xx/transport stop (attempts + 1, dropped after
 * GOG_PLAYTIME_ATTEMPTS_MAX); other 4xx dropped. Returns the number sent, or a negative code. */
int gog_playtime_flush(const char *dir,const GogToken *session,atomic_int *cancel,uint64_t now);
/* DownloadGogPlaytimeHook: flush; 0 (no library table to refresh here) or < 0. */
int gog_playtime_after_session(const char *dir,const GogToken *session,atomic_int *cancel);
/* time_sum of one product: 1 known (*minutes), 0 no data (404), < 0 error. */
int gog_playtime_read(const GogToken *session,uint64_t product,atomic_int *cancel,uint32_t *minutes);
#endif
