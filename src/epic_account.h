/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_EPIC_ACCOUNT_H
#define PS5PCGL_EPIC_ACCOUNT_H
/* Epic Games account of the app (docs/EPIC_ACCOUNT.md): one worker thread owns the Epic provider instance
 * (provider_epic.c) and drives it: refresh of the saved session on start (the cached library is attached first),
 * QR login (device code), the authorization-code fallback, token refresh, logout (session killed, the library caches
 * of Epic removed; covers, cover choices and titles of installed games kept), library sync into the aggregated library of the NetworkClient
 * (network_catalog_attach; with or without a Steam account - item 15 - and attached again whenever it is missing). Every call here is non-blocking and
 * meant for the UI thread. Diagnostics: epic.state / epic.auth / epic.library with fixed codes only (never tokens,
 * codes, account ids, names or titles). */
#include "network_client.h"
#include "provider.h"
#include "epic_games.h"
#include <stdint.h>
enum {EPIC_CMD_LOGIN=1,   /* start a QR (device code) login; a running one starts over */
      EPIC_CMD_CANCEL,    /* cancel the QR login in progress */
      EPIC_CMD_CODE,      /* fallback: sign in with the authorization code typed by the player (text) */
      EPIC_CMD_LOGOUT,    /* durable logout */
      EPIC_CMD_SYNC,      /* synchronize the library again */
      EPIC_CMD_CLEAR_CACHE}; /* "Wyczyść cache": the Epic catalog answers, epic-art.bin and metadata-epic.bin (rebuilt by a
                          * sync); session, library in RAM, install/launch facts stay. Result: epic_account_cache_clear_state */
enum {EPIC_CLEAR_NONE,EPIC_CLEAR_RUNNING,EPIC_CLEAR_DONE,EPIC_CLEAR_FAILED};
enum {EPIC_PHASE_IDLE,EPIC_PHASE_RESTORE,EPIC_PHASE_LOGIN,EPIC_PHASE_CODE,EPIC_PHASE_SYNC,EPIC_PHASE_LOGOUT};
enum {EPIC_SYNC_NONE,EPIC_SYNC_LOADING,EPIC_SYNC_READY,EPIC_SYNC_FAILED};
/* Fixed failure classes shown in Polish by the UI (never server text). */
enum {EPIC_ERR_NONE,EPIC_ERR_NETWORK,EPIC_ERR_CERTIFICATE,EPIC_ERR_SERVICE,EPIC_ERR_SESSION,EPIC_ERR_CODE,EPIC_ERR_STORAGE,
      EPIC_ERR_LIBRARY,EPIC_ERR_MEMORY,EPIC_ERR_CORRECTIVE,EPIC_ERR_COUNT};
#define EPIC_NAME_BYTES 129   /* display name (EPIC_DISPLAY_NAME_MAX + 1) */
typedef struct {
    int state;                 /* PROVIDER_AUTH_* */
    int phase;                 /* EPIC_PHASE_* of the job in progress */
    int error;                 /* EPIC_ERR_* of the last failure, 0 none */
    int storage;               /* PROVIDER_STORE_* */
    int sync;                  /* EPIC_SYNC_* */
    uint64_t expires_at;       /* WAITING: Unix seconds when the device code expires */
    uint64_t synchronized_at;  /* last library sync (Unix seconds), 0 never in this run (cache only) */
    uint32_t games,dlc,unsupported,dropped,attached;   /* entries of the last library; attached = in the aggregated library */
    uint32_t revision;         /* grows with every change */
    uint32_t sync_step,sync_done,sync_total;   /* sync LOADING: EPIC_PROGRESS_* and its counters (live) */
    char qr[PROVIDER_QR_MAX];  /* WAITING: verification URL for the QR (secret: shown, never logged) */
    char user_code[PROVIDER_USER_CODE_MAX];
    char display_name[EPIC_NAME_BYTES];   /* signed in: shown in Ustawienia only */
} EpicAccountStatus;
typedef struct EpicAccount EpicAccount;
/* store_dir: private root (sessions, registry, caches); library: the account NetworkClient whose catalog receives the
 * Epic part (NULL: no attach, tests). Registers the Epic provider. NULL with errno. */
EpicAccount *epic_account_create(const char *store_dir,NetworkClient *library);
/* Queues a command (EPIC_CMD_*; text for EPIC_CMD_CODE, copied and wiped after use). A newer command replaces a
 * queued one, except a queued logout: it is never replaced (a later sync/cancel is dropped, a later login runs after
 * it). 0, or -1 with errno (EINVAL). */
int epic_account_command(EpicAccount *,int command,const char *text);
void epic_account_status(EpicAccount *,EpicAccountStatus *out);
/* Any thread, non-blocking: a copy of the signed-in session (launcher access token, account id, display name) for
 * installs, launches and Epic Cloud. The worker keeps the token at least 5 min from expiry. 0, or -1 errno ENOTCONN (not
 * signed in, reconnecting, or the token is about to expire). The caller wipes *out (epic_session_wipe). */
int epic_account_session(EpicAccount *,EpicSession *out);
/* Launch helpers (any worker thread, blocking, instance-free): a one-time exchange code for the session's token
 * (GET oauth/exchange) and the ownership token of namespace:catalog (managed memory; caller wipes and frees). Secrets are
 * never logged; diagnostics epic.auth 4 / 10 carry only result codes. 0 or -1. */
int epic_account_exchange(const EpicSession *session,char *code,size_t capacity,atomic_int *cancel);
int epic_account_ownership(const EpicSession *session,const char *ns,const char *catalog,unsigned char **token,size_t *size,atomic_int *cancel);
/* 1 while the Epic account is known: signed in, or reconnecting with its saved session (launch gate of installed Epic
 * games: network_launch_sign_in with 1u<<PROVIDER_EPIC). Non-blocking. */
int epic_account_known(EpicAccount *);
/* EPIC_CLEAR_* of the last EPIC_CMD_CLEAR_CACHE. */
int epic_account_cache_clear_state(EpicAccount *);
/* 1 while a signed-in session is available (download queue gate for Epic games). */
int epic_account_ready(EpicAccount *);
/* B3 (docs/PLAYTIME.md "Czas gry po sesji"): after an Epic game session the queued play sessions are reported and the
 * game's total read again (hook, epic_playtime_after_session in the app) - also when Epic Cloud is off for the game. A
 * flag, not a command (it never replaces a queued one): the account worker runs it once signed in (SIGNED_IN), a sign-out
 * drops it; result 1 (a total changed) refreshes the attached Epic part (network_catalog_playtime_refresh). A second
 * report of the same sessions (the Cloud step after the session) cannot happen: the flush is serialized and removes what
 * was sent. Non-blocking. */
typedef int (*EpicAfterSession)(const char *dir,const char *token,const char *account_id,atomic_int *cancel);
void epic_account_set_playtime_hook(EpicAfterSession hook);   /* process-wide, atomic; NULL = nothing is reported */
void epic_account_playtime_after_session(EpicAccount *);
/* Stops the worker (a request in flight is cancelled) and wipes everything. */
void epic_account_destroy(EpicAccount *);
/* Login page of the authorization-code fallback (launcherAppClient2 redirect showing authorizationCode), for its QR. */
const char *epic_account_code_url(void);
/* Account key of the cache files ("epic:" owner) is the account id; the adapter identity of the metadata cache. */
extern const char epic_account_cache_binding[65];
#endif
