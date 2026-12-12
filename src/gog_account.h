/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_GOG_ACCOUNT_H
#define PS5PCGL_GOG_ACCOUNT_H
/* GOG account of the app (docs/GOG.md): one worker thread owns the GOG provider instance (provider_gog.c) and drives it:
 * refresh of the saved session on start (the cached library is attached first), login through the one-time LAN page
 * (default) or the typed code (fallback), token refresh (5 min before expiry), reconnect (5, 10, 20, 40, 60 s), logout
 * (session forgotten, the GOG library caches removed; covers, cover choices, titles of installed games and the registry
 * gog-ids.bin kept) and the library sync into the aggregated library of the NetworkClient (network_catalog_attach, with or
 * without Steam / Epic accounts). Every call here is non-blocking. Diagnostics gog.state / gog.auth / gog.library / gog.lan
 * carry fixed codes and counts only (never tokens, codes, user ids, names, titles, product ids or addresses). */
#include "network_client.h"
#include "provider.h"
#include "gog_auth.h"
#include <stdint.h>
enum {GOG_CMD_LOGIN=1,   /* start the LAN page login; a running one starts over */
      GOG_CMD_CANCEL,    /* cancel the login in progress (the LAN page closes) */
      GOG_CMD_CODE,      /* fallback: sign in with the redirect address / code typed by the player (text) */
      GOG_CMD_LOGOUT,    /* durable logout */
      GOG_CMD_SYNC,      /* synchronize the library again */
      GOG_CMD_CLEAR_CACHE}; /* "Wyczyść cache": gog-catalog.bin and metadata-gog.bin (rebuilt by a sync); session, library in
                          * RAM and the registry stay. Result: gog_account_cache_clear_state */
enum {GOG_CLEAR_NONE,GOG_CLEAR_RUNNING,GOG_CLEAR_DONE,GOG_CLEAR_FAILED};
enum {GOG_PHASE_IDLE,GOG_PHASE_RESTORE,GOG_PHASE_LOGIN,GOG_PHASE_CODE,GOG_PHASE_SYNC,GOG_PHASE_LOGOUT};
enum {GOG_SYNC_NONE,GOG_SYNC_LOADING,GOG_SYNC_READY,GOG_SYNC_FAILED};
/* Fixed failure classes shown in Polish by the UI (never server text). */
enum {GOG_ERR_NONE,GOG_ERR_NETWORK,GOG_ERR_CERTIFICATE,GOG_ERR_SERVICE,GOG_ERR_SESSION,GOG_ERR_CODE /* code refused or expired */,
      GOG_ERR_ADDRESS /* not a GOG login address / code */,GOG_ERR_STORAGE,GOG_ERR_LIBRARY,GOG_ERR_MEMORY,
      GOG_ERR_LAN /* the LAN page could not start */,GOG_ERR_LOCKED /* too many refused posts on the LAN page */,GOG_ERR_COUNT};
/* gog.lan result codes (GOG_DESIGN 8). */
enum {GOG_LAN_START=1,GOG_LAN_REFUSED=2,GOG_LAN_BAD_TOKEN=3,GOG_LAN_BAD_POST=4,GOG_LAN_REJECTED=5,GOG_LAN_ACCEPTED=6,GOG_LAN_EXPIRED=7,
      GOG_LAN_SOCKET=8,GOG_LAN_LOCKED=9,GOG_LAN_OVERSIZED=10};
#define GOG_NAME_BYTES (GOG_NAME_MAX+1)
#define GOG_URL_BYTES 64     /* LAN page address (LAN_PASTE_URL_MAX) */
typedef struct {
    int state;                 /* PROVIDER_AUTH_* */
    int phase;                 /* GOG_PHASE_* of the job in progress */
    int error;                 /* GOG_ERR_* of the last failure, 0 none */
    int storage;               /* PROVIDER_STORE_* */
    int sync;                  /* GOG_SYNC_* */
    uint64_t expires_at;       /* WAITING: Unix seconds when the LAN page closes */
    uint64_t synchronized_at;  /* last library sync (Unix seconds), 0 never in this run (cache only) */
    uint32_t games,dlc,unsupported,dropped,attached;   /* entries of the last library; attached = in the aggregated library */
    uint32_t revision;         /* grows with every change */
    uint32_t sync_step,sync_done,sync_total;   /* sync LOADING: gog_library_progress */
    uint32_t lan_posts;        /* refused posts of the current LAN page (0..5) */
    char qr[GOG_URL_BYTES];    /* WAITING: LAN page address for the QR (secret: shown, never logged) */
    char display_name[GOG_NAME_BYTES];   /* signed in: GOG username, shown in Ustawienia only */
} GogAccountStatus;
typedef struct GogAccount GogAccount;
/* store_dir: private root (sessions, registry gog-ids.bin, caches); library: the account NetworkClient whose catalog
 * receives the GOG part (NULL: no attach, tests). Registers the GOG provider. NULL with errno. */
GogAccount *gog_account_create(const char *store_dir,NetworkClient *library);
/* Queues a command (GOG_CMD_*; text for GOG_CMD_CODE, copied and wiped after use). A queued logout is never replaced (a
 * later sync/cancel is dropped, a later login runs after it). 0, or -1 with errno (EINVAL). */
int gog_account_command(GogAccount *,int command,const char *text);
void gog_account_status(GogAccount *,GogAccountStatus *out);
/* ---- contract for installs / launches / GOG Cloud (part B; any thread, non-blocking) ----
 * 1 while a signed-in session with a usable access token is available (download queue gate for GOG games). */
int gog_account_ready(GogAccount *);
/* Copy of the signed-in session: access token valid for at least 60 s more (the worker refreshes it 5 min before expiry),
 * refresh token (game client token for Cloud), user_id, username. 0, or -1 errno ENOTCONN (not signed in, reconnecting,
 * token about to expire). The caller wipes *out with gog_token_wipe. */
int gog_account_session(GogAccount *,GogToken *out);
/* Private directory holding the GOG facts: the registry GOG_REGISTRY_FILE ("gog-ids.bin", gog_library.h) that maps
 * GAME_ID(PROVIDER_GOG,n) <-> product id (gog_registry_load(dir) + gog_registry_key / gog_registry_product) and
 * GOG_CATALOG_FILE. It is the store_dir given to gog_account_create (app_paths_private_root() in the app); stable for the
 * account's lifetime. NULL for NULL. */
const char *gog_account_facts_dir(GogAccount *);
/* 1 while the GOG account is known: signed in, or reconnecting with its saved session. */
int gog_account_known(GogAccount *);
/* GOG_CLEAR_* of the last GOG_CMD_CLEAR_CACHE. */
int gog_account_cache_clear_state(GogAccount *);
/* Stops the worker (a request in flight is cancelled, the LAN page closes) and wipes everything. */
void gog_account_destroy(GogAccount *);
/* GOG login page for the fallback QR (not secret). */
const char *gog_account_login_url(void);
/* Adapter identity of metadata-gog.bin (not a credential). */
extern const char gog_account_cache_binding[65];
#ifdef GOG_ACCOUNT_TEST
extern unsigned gog_account_test_second_ms;   /* reconnect backoff unit (default 1000) */
#endif
#endif
