/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_EPIC_PLAYTIME_H
#define PS5PCGL_EPIC_PLAYTIME_H
/* Epic Games playtime (docs/PLAYTIME.md, plan 2026-10-27 item 8): the library service's playtime of the account
 *   GET  https://library-service.live.use1a.on.epicgames.com/library/api/public/playtime/account/{accountId}/all
 *        -> [{"accountId","artifactId","totalTime"(seconds)},...]
 *   GET  .../playtime/account/{accountId}/artifact/{artifactId} -> {"accountId","artifactId","totalTime"}
 *   PUT  .../playtime/account/{accountId} {"machineId","artifactId","startTime","endTime","startSegment","endSegment"} -> 204
 * (artifactId = appName). Read: every library sync (epic_library playtime hook) -> a process-wide table game id ->
 * seconds, kept in EPIC_PLAYTIME_FILE for the offline start, applied to the Epic part of the library (network_client
 * playtime hook). A game absent from a valid answer has no data (not zero). Write: the launch opens a queue entry,
 * the end of the session (game_launch_finish) closes it with the session log's start and end, the after-session
 * hook (download manager, Epic session known) and every library sync send the closed entries (PUT) and read the
 * game's new total. Offline the entries wait (EPIC_PLAYTIME_QUEUE_MAX, EPIC_PLAYTIME_QUEUE_AGE_S).
 * Tokens, accountId and appNames are secrets for diagnostics: nothing here logs; results are counts and codes. */
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include "contract.h"
#include "epic_cloud.h"
#include "epic_library.h"
#define EPIC_PLAYTIME_HOST EPIC_LIBRARY_HOST
#define EPIC_PLAYTIME_JSON_MAX (2u*1024u*1024u)  /* /all answer */
#define EPIC_PLAYTIME_ONE_MAX 4096u               /* one artifact / error body */
#define EPIC_PLAYTIME_RECORDS_MAX 20000u          /* records of one /all answer */
#define EPIC_PLAYTIME_TABLE_MAX EPIC_LIBRARY_ITEMS_MAX
#define EPIC_PLAYTIME_QUEUE_MAX 64u               /* sessions waiting (the oldest goes when full) */
#define EPIC_PLAYTIME_QUEUE_AGE_S (30u*86400u)    /* closed sessions older than this are dropped unsent */
#define EPIC_PLAYTIME_OPEN_AGE_S (2u*86400u)      /* a launch never closed (app killed, no log) goes after this */
#define EPIC_PLAYTIME_SESSION_MAX_S (24u*3600u)   /* longer sessions are not reported (clock jump, stale log) */
#define EPIC_PLAYTIME_ATTEMPTS_MAX 10u            /* failed sends (server/transport) before an entry is dropped */
#define EPIC_PLAYTIME_FILE "epic-playtime.bin"
#define EPIC_PLAYTIME_QUEUE_FILE "epic-playtime-queue.bin"
#define EPIC_PLAYTIME_LOCK "epic-playtime.lock"
enum {EPIC_PLAYTIME_E_ARGUMENT=-60,EPIC_PLAYTIME_E_AUTH=-61 /* 401/403 */,EPIC_PLAYTIME_E_RESPONSE=-62,
      EPIC_PLAYTIME_E_SERVER=-63 /* 429/5xx */,EPIC_PLAYTIME_E_STORE=-64,EPIC_PLAYTIME_E_NO_TRANSPORT=-65};

/* ---- pure helpers (tests) ---- */
typedef int (*EpicPlaytimeVisit)(void *ctx,const char *artifact,uint32_t seconds);
/* /all answer: every record needs artifactId (1..63 of [A-Za-z0-9._-]) and totalTime (integer 0..UINT32_MAX);
 * accountId, when present, must equal account_id. Duplicates, other shapes, more than EPIC_PLAYTIME_RECORDS_MAX
 * records: EPIC_PLAYTIME_E_RESPONSE (no partial map). Returns the record count or a negative code (or the visitor's). */
int epic_playtime_parse_all(const char *json,size_t size,const char *account_id,EpicPlaytimeVisit visit,void *ctx);
/* One artifact answer: 0 and *seconds, or EPIC_PLAYTIME_E_RESPONSE. */
int epic_playtime_parse_one(const char *json,size_t size,const char *account_id,const char *artifact,uint32_t *seconds);
/* "YYYY-MM-DDTHH:MM:SS.000Z" (UTC). 0 / -1. */
int epic_playtime_iso8601(uint64_t unix_s,char out[32]);
/* PUT body. Length, or -1 (bad arguments / small buffer). */
int epic_playtime_body(const char *machine_id,const char *artifact,uint64_t start,uint64_t end,char *out,size_t capacity);
int epic_playtime_name_valid(const char *s);    /* 1 / 0 */

/* ---- table: game id -> seconds of the signed-in account (process-wide, thread-safe) ---- */
void epic_playtime_set_dir(const char *dir);    /* private root of EPIC_PLAYTIME_FILE (loaded lazily on first use) */
/* Replaces the table (ids need not be sorted; invalid/duplicate ids are skipped) and saves it when a dir is set. */
int epic_playtime_publish(const char *account_id,const uint32_t *ids,const uint32_t *seconds,unsigned count,uint64_t fetched_at);
int epic_playtime_lookup(uint32_t id,uint32_t *seconds);          /* 1 known, 0 no data */
/* Epic entries of apps: has_playtime/playtime_minutes from the table (absent -> no data). Others untouched. Known count. */
unsigned epic_playtime_apply(ContractApp *apps,uint32_t count);
/* Drops the table (and its file) unless it belongs to account_id (NULL: always). */
void epic_playtime_forget(const char *account_id);
unsigned epic_playtime_revision(void);          /* grows when a session updated one game (not on publish) */
int epic_playtime_table_load(const char *dir);  /* 0 loaded, 1 absent, -1 errno (EBADMSG damaged) */
#ifdef EPIC_PLAYTIME_TEST
void epic_playtime_test_reset(void);
#endif

/* ---- session queue (EPIC_PLAYTIME_QUEUE_FILE in dir; account_id "" = whichever account is signed in at send) ---- */
int epic_playtime_begin(const char *dir,uint32_t id,const char *app_name,const char *account_id,const char *session,uint64_t now);
/* Closes the open entry of session: start < end, end - start <= EPIC_PLAYTIME_SESSION_MAX_S; anything else (0, 0 =
 * unknown end) removes it: no invented sessions. 0 closed, 1 removed / not found, -1 errno. */
int epic_playtime_end(const char *dir,const char *session,uint32_t id,uint64_t start,uint64_t end,uint64_t now);
typedef struct {unsigned open,closed;} EpicPlaytimeQueueInfo;
int epic_playtime_queue_info(const char *dir,uint64_t now,EpicPlaytimeQueueInfo *out);   /* 0 / -1 (now 0 = time(NULL), prunes) */

/* ---- network (worker threads only) ---- */
/* Transport factory (epic_cloud_transport_https in the app; a fake in tests). NULL: no network calls. */
typedef void (*EpicPlaytimeTransport)(EpicCloudTransport *transport,atomic_int *cancelled);
void epic_playtime_set_transport(EpicPlaytimeTransport make);
typedef struct {const char *dir,*token,*account_id;atomic_int *cancel;uint64_t now;} EpicPlaytimeRequest;
typedef struct {unsigned sent,rejected,kept,dropped,updated;int status;} EpicPlaytimeFlush;
/* Sends the closed entries of this account (or of no account): 2xx -> removed and the game's total read back into the
 * table; 401 stops (kept); 403/429/5xx/transport stop (kept, attempts + 1); other 4xx -> dropped (rejected).
 * 0, or the first stopping code (EPIC_PLAYTIME_E_* / STEAM_IO_*). */
int epic_playtime_flush(const EpicPlaytimeRequest *request,EpicPlaytimeFlush *out);
/* GET /all: visitor per record. Record count or a negative code. */
int epic_playtime_fetch_all(const EpicPlaytimeRequest *request,EpicPlaytimeVisit visit,void *ctx);
/* epic_library playtime hook (epic_library_set_playtime): FETCH (end of a refresh: flush + /all, matched to the
 * library by appName) and IDS (after epic_library_assign_ids: publish game id -> seconds). */
void epic_playtime_library_hook(int phase,const EpicLibraryRequest *request,const EpicLibrary *library);
/* After a session (download manager, Epic session known): flush; 1 when the table changed, 0 nothing, < 0 error. */
int epic_playtime_after_session(const char *dir,const char *token,const char *account_id,atomic_int *cancel);
#endif
