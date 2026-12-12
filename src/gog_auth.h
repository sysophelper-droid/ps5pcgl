/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_GOG_AUTH_H
#define PS5PCGL_GOG_AUTH_H
/* GOG OAuth with the Galaxy client (docs/research/GOG_DESIGN.md §1): login page URL for the phone, the code from the
 * pasted redirect address (embed.gog.com/on_login_success?origin=client&code=...), code -> tokens and refresh
 * (GET auth.gog.com/token, parameters in the query), the game client token for Cloud (without_new_session=1),
 * userData.json (username + checksum.games only) and the encrypted session record GOGS1 in session_store (PS5GOG01).
 * Every network call is blocking (worker threads) and honours GogAuthCall.cancelled / deadline_ms (np_milliseconds;
 * 0 = 15 s per request). Nothing is logged: tokens, codes, user id, username and the game client secret stay in the
 * structures below (wipe with gog_token_wipe). Diagnostics use only GogAuthCall.stage, http_status and return codes. */
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#define GOG_CLIENT_ID "46899977096215655"
#define GOG_REDIRECT "https://embed.gog.com/on_login_success?origin=client"
#define GOG_AUTH_LAYOUT "galaxy"            /* G0 trial: "client2" when galaxy looks wrong on the phone */
#define GOG_USER_AGENT "GOGGalaxyClient/2.0.75.1 (Windows_32bit)"   /* UNVERIFIED exact version (GOG_DESIGN §2.4) */
#define GOG_AUTH_HOST "auth.gog.com"
#define GOG_EMBED_HOST "embed.gog.com"
#define GOG_TOKEN_MAX 2048                  /* access token (~190 B seen in docs) */
#define GOG_REFRESH_MAX 1024
#define GOG_AUTH_CODE_MIN 16
#define GOG_AUTH_CODE_MAX 256               /* redirect code (~128 of [A-Za-z0-9_-]) */
#define GOG_AUTH_PASTE_MAX 4096             /* pasted text accepted by gog_auth_code_extract */
#define GOG_USER_ID_MAX 20                  /* 1..20 digits, no leading zero */
#define GOG_NAME_MAX 128
#define GOG_CHECKSUM_MAX 64                 /* userData.json checksum.games ([A-Za-z0-9]) */
#define GOG_GAME_CLIENT_MAX 128             /* game clientId / clientSecret from build meta ([A-Za-z0-9]) */
#define GOG_LOGIN_URL_MAX 200               /* qr_generate_https limit */
#define GOG_AUTH_RESPONSE_LIMIT (64u*1024u)
/* Return codes. Transport failures pass through as STEAM_IO_* (-1..-8, steam_transport.h). */
enum {GOG_AUTH_OK=0,
 GOG_AUTH_E_INPUT=-70,      /* invalid argument / code; no request sent */
 GOG_AUTH_E_RESPONSE=-71,   /* malformed or unexpected response */
 GOG_AUTH_E_REJECTED=-72,   /* 400/401/403 (invalid_grant, expired refresh token): new login needed */
 GOG_AUTH_E_THROTTLED=-73,  /* 429; GogAuthCall.retry_after_s */
 GOG_AUTH_E_SERVER=-74,     /* 5xx */
 GOG_AUTH_E_STORE=-75};     /* session record I/O / integrity */
/* Diagnostic stages (gog.auth). */
enum {GOG_AUTH_STAGE_CODE=1,GOG_AUTH_STAGE_REFRESH=2,GOG_AUTH_STAGE_USER=3,GOG_AUTH_STAGE_GAME_TOKEN=4,GOG_AUTH_STAGE_STORE=5};
typedef struct {atomic_int *cancelled;uint64_t deadline_ms;int stage,http_status;unsigned retry_after_s;} GogAuthCall;
typedef struct {char access_token[GOG_TOKEN_MAX+1],refresh_token[GOG_REFRESH_MAX+1],user_id[GOG_USER_ID_MAX+1],
                username[GOG_NAME_MAX+1];int64_t expires_at;   /* Unix seconds; 0 = unknown */} GogToken;
void gog_token_wipe(GogToken *);
void gog_auth_call_reset(GogAuthCall *);    /* clears the out fields (keeps cancelled/deadline_ms) */
/* 1 when the access token is missing or expires within margin_s of now. */
int gog_token_access_stale(const GogToken *,int64_t now,int64_t margin_s);
/* 1/0: 1..20 decimal digits without a leading zero (also the cache owner format of cover_cache/metadata_cache). */
int gog_user_id_valid(const char *);
/* Login page for the phone (§1.1 step 1). Returns the length (<= GOG_LOGIN_URL_MAX) or -1 (small buffer). */
int gog_auth_login_url(char *out,size_t capacity);
/* §1.5: pasted redirect address or bare code -> code. 0, or GOG_AUTH_E_INPUT (out wiped): other host, no code,
 * length outside 16..256, a character outside [A-Za-z0-9_-], bad %XX, text over GOG_AUTH_PASTE_MAX. */
int gog_auth_code_extract(const char *text,char out[GOG_AUTH_CODE_MAX+1]);
/* authorization_code grant: *out gets access + refresh token, user id, expires_at (username empty). */
int gog_auth_exchange_code(GogAuthCall *,const char *code,GogToken *out);
/* refresh_token grant (account client). On 0 *inout gets the new access and (possibly rotated) refresh token;
 * user id must match when set, username kept. On failure *inout is unchanged. */
int gog_auth_refresh(GogAuthCall *,GogToken *inout);
/* Game client token for Cloud: refresh_token grant with the game clientId/clientSecret and without_new_session=1.
 * access receives the game access token, user_id the user id of the answer (both secrets: wipe after use). */
int gog_auth_game_token(GogAuthCall *,const char *refresh,const char *client_id,const char *client_secret,
                        char *access,size_t capacity,char *user_id,size_t user_capacity);
/* GET embed.gog.com/userData.json: username (may be "" when absent) and checksum.games ("" when absent). Everything
 * else (e-mail, country, ...) is dropped and wiped. isLoggedIn false -> GOG_AUTH_E_REJECTED. */
int gog_auth_user(GogAuthCall *,const char *access,char *username,size_t capacity,char games_checksum[GOG_CHECKSUM_MAX+1]);
/* Session record GOGS1 in session_store(PROVIDER_GOG): refresh token, user id, username, saved_at. The access token
 * is never stored. Load: 0 (access token empty, expires_at 0), 1 absent, 2 logout pending, -1 invalid/IO. */
int gog_auth_store_save(const char *directory,const GogToken *);
int gog_auth_store_load(const char *directory,GogToken *);
int gog_auth_store_begin_logout(const char *directory);
int gog_auth_store_clear_credentials(const char *directory);
int gog_auth_store_finish_logout(const char *directory);
#ifdef GOG_AUTH_TEST
extern int64_t gog_test_now;       /* Unix time for expires_in / saved_at (0 = time()) */
#endif
#endif
