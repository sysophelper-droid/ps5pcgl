/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_EPIC_AUTH_H
#define PS5PCGL_EPIC_AUTH_H
/* Epic Games OAuth (docs/research/EPIC_RESEARCH.md section 1, DESIGN_H.md section 3):
 *   QR login: client_credentials (Switch client) -> deviceAuthorization -> poll device_code grant
 *   -> GET oauth/exchange with the Switch token -> exchange_code grant for launcherAppClient2
 *   -> kill the temporary Switch session. Fallback: authorization_code grant (32 hex chars typed
 *   by the user after opening epic_auth_code_url()). Refresh, verify, kill session (logout) and the
 *   AES-256-GCM token store (private_store, same scheme as steam_session_store).
 * Every network call is blocking and meant for a worker thread: it honours EpicAuthCall.cancelled
 * and EpicAuthCall.deadline_ms (np_milliseconds clock; 0 = 15 s per request). Nothing is logged:
 * tokens, codes, account id and display name never leave the structures below, which callers
 * wipe with epic_token_wipe / epic_device_wipe. Diagnostics (integration): EpicAuthCall.stage,
 * http_status, numeric_error and the return code are constant, secret-free values. */
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#define EPIC_TOKEN_MAX 8192   /* eg1 launcher access token: 4355 B seen live 2026-10-26 */
#define EPIC_ACCOUNT_ID_LEN 32
#define EPIC_DISPLAY_NAME_MAX 128
#define EPIC_DEVICE_CODE_MAX 256
#define EPIC_USER_CODE_MAX 32
#define EPIC_URL_MAX 512
#define EPIC_EXCHANGE_CODE_MAX 128
#define EPIC_AUTH_CODE_LEN 32
#define EPIC_AUTH_RESPONSE_LIMIT (64u*1024u)
/* Return codes. Transport failures pass through as STEAM_IO_* (-1..-8, steam_transport.h). */
enum {
 EPIC_AUTH_OK=0,EPIC_AUTH_PENDING=1,EPIC_AUTH_SLOW_DOWN=2,
 EPIC_AUTH_E_INPUT=-20,     /* invalid argument; no request sent */
 EPIC_AUTH_E_RESPONSE=-21,  /* malformed or unexpected response */
 EPIC_AUTH_E_REJECTED=-22,  /* grant/token rejected (bad code, invalid refresh token, 401): new login needed */
 EPIC_AUTH_E_EXPIRED=-23,   /* device code expired (server or local expires_in) */
 EPIC_AUTH_E_DENIED=-24,    /* user denied the device authorization */
 EPIC_AUTH_E_THROTTLED=-25, /* 429 / errors.com.epicgames.common.throttled; EpicAuthCall.retry_after_s */
 EPIC_AUTH_E_CORRECTIVE=-26,/* corrective_action_required; EpicAuthCall.continuation_url (show as QR) */
 EPIC_AUTH_E_SERVER=-27,    /* 5xx */
 EPIC_AUTH_E_STORE=-28      /* token store I/O / integrity */
};
/* Diagnostic stages (epic.auth 1..9). */
enum {EPIC_AUTH_STAGE_CLIENT=1,EPIC_AUTH_STAGE_DEVICE=2,EPIC_AUTH_STAGE_POLL=3,EPIC_AUTH_STAGE_EXCHANGE=4,EPIC_AUTH_STAGE_LAUNCHER=5,
 EPIC_AUTH_STAGE_REFRESH=6,EPIC_AUTH_STAGE_VERIFY=7,EPIC_AUTH_STAGE_LOGOUT=8,EPIC_AUTH_STAGE_AUTH_CODE=9,EPIC_AUTH_STAGE_OWNERSHIP=10};
enum {EPIC_CLIENT_LAUNCHER=0,EPIC_CLIENT_SWITCH=1};
typedef struct {
 atomic_int *cancelled;        /* may be NULL */
 uint64_t deadline_ms;         /* absolute np_milliseconds() limit for the whole call; 0 = none (15 s per request) */
 /* out (secret-free except continuation_url, which is shown but never logged): */
 int stage,http_status,numeric_error;unsigned retry_after_s;
 char continuation_url[EPIC_URL_MAX+1];
} EpicAuthCall;
typedef struct {
 char access_token[EPIC_TOKEN_MAX+1],refresh_token[EPIC_TOKEN_MAX+1];
 char account_id[EPIC_ACCOUNT_ID_LEN+1],display_name[EPIC_DISPLAY_NAME_MAX+1];
 int64_t expires_at,refresh_expires_at; /* Unix seconds UTC; 0 = unknown */
 int client;                            /* EPIC_CLIENT_* that issued the token */
} EpicToken;
typedef struct {
 char device_code[EPIC_DEVICE_CODE_MAX+1],user_code[EPIC_USER_CODE_MAX+1];
 char verification_uri[EPIC_URL_MAX+1],verification_uri_complete[EPIC_URL_MAX+1];
 unsigned expires_in,interval;     /* seconds, as granted (interval grows on slow_down) */
 uint64_t started_ms,deadline_ms;  /* np_milliseconds(): start and local expiry */
} EpicDeviceAuth;
void epic_token_wipe(EpicToken *);
void epic_device_wipe(EpicDeviceAuth *);
/* Clears the out fields of a call (keeps cancelled/deadline_ms) and wipes continuation_url. */
void epic_auth_call_reset(EpicAuthCall *);
/* 1 when the access token is missing or expires within margin_s of now (Unix seconds). */
int epic_token_access_stale(const EpicToken *,int64_t now,int64_t margin_s);
/* 1 when a refresh token is present and (refresh_expires_at unknown or > now + margin_s). */
int epic_token_refresh_usable(const EpicToken *,int64_t now,int64_t margin_s);
/* ISO-8601 UTC "YYYY-MM-DDTHH:MM:SS[.fff]Z" -> Unix seconds; -1 on malformed input. */
int64_t epic_parse_time(const char *);

/* --- device code (QR) flow, Switch client --- */
int epic_auth_device_start(EpicAuthCall *,EpicDeviceAuth *out);
/* One poll. 0 = Switch user token in *out; EPIC_AUTH_PENDING; EPIC_AUTH_SLOW_DOWN (interval raised by 5 s
 * or Retry-After); EPIC_AUTH_E_EXPIRED / E_DENIED / others. Does not sleep. */
int epic_auth_device_poll(EpicAuthCall *,EpicDeviceAuth *,EpicToken *out);
/* Polls every interval until success, expiry, cancel or the call deadline. Sleeps in short slices
 * honouring cancel. Up to 3 consecutive transient failures (transport, 5xx) are tolerated. */
int epic_auth_device_wait(EpicAuthCall *,EpicDeviceAuth *,EpicToken *out);
/* QR payload: verification_uri_complete when valid (https, *.epicgames.com), else
 * verification_uri + "?userCode=" + user_code. Returns length, or -1. */
int epic_auth_qr_url(const EpicDeviceAuth *,char *out,size_t capacity);

/* --- exchange / launcher --- */
/* GET oauth/exchange with any user token: one-time code (valid ~300 s, used for game launch too). */
int epic_auth_exchange_code(EpicAuthCall *,const EpicToken *,char code[EPIC_EXCHANGE_CODE_MAX+1]);
/* exchange_code grant for launcherAppClient2 (token_type eg1). */
int epic_auth_exchange_login(EpicAuthCall *,const char *exchange_code,EpicToken *out);
/* Switch token -> exchange code -> launcher token; then kills the Switch session (best effort) and
 * wipes *switch_token. Account ids must match. */
int epic_auth_device_to_launcher(EpicAuthCall *,EpicToken *switch_token,EpicToken *out);

/* POST ecommerceintegration .../identities/{accountId}/ownershipToken (nsCatalogItemId=ns:catalog) with a launcher token:
 * the raw ownership token for -epicovt (RequiresOwnershipToken games). 0 with *token (managed memory, secret: wipe and
 * free) and *size, or an error. ns/catalog: [A-Za-z0-9]{1,63}. */
int epic_auth_ownership_token(EpicAuthCall *,const EpicToken *,const char *ns,const char *catalog,unsigned char **token,size_t *size);

/* --- authorization code fallback --- */
/* Login page whose redirect JSON shows the 32-char authorizationCode for launcherAppClient2. */
const char *epic_auth_code_url(void);
/* Normalises a typed code (surrounding spaces/quotes dropped, A-F lowered); 0 when 32 hex chars. */
int epic_auth_code_normalize(const char *typed,char out[EPIC_AUTH_CODE_LEN+1]);
int epic_auth_code_login(EpicAuthCall *,const char *typed_code,EpicToken *out);

/* --- session --- */
/* refresh_token grant for launcherAppClient2. On 0 *token is replaced (account id must match when set). */
int epic_auth_refresh(EpicAuthCall *,EpicToken *token);
/* GET oauth/verify: 0 valid (account/client match; expires_at updated), E_REJECTED when 401. */
int epic_auth_verify(EpicAuthCall *,EpicToken *token);
/* DELETE oauth/sessions/kill/<token>: 0 also when the session is already gone (401/404). */
int epic_auth_logout(EpicAuthCall *,const EpicToken *token);

/* --- encrypted token store (directory = private app root, 0700) ---
 * Keeps only refresh_token, refresh_expires_at, account_id and display_name ("epic-session.bin",
 * key "epic-session.key"). Load: 0 decrypted (access token empty), 1 absent, 2 logout pending,
 * -1 unsafe/invalid/IO. Logout: begin -> epic_auth_logout -> clear -> (cache cleanup) -> finish. */
int epic_auth_store_load(const char *directory,EpicToken *out);
int epic_auth_store_save(const char *directory,const EpicToken *token);
int epic_auth_store_begin_logout(const char *directory);
int epic_auth_store_clear_credentials(const char *directory);
int epic_auth_store_finish_logout(const char *directory);

#ifdef EPIC_AUTH_TEST
/* Test-only: length of one protocol "second" in ms (interval, slow_down, expires_in, Retry-After). */
extern unsigned epic_test_second_ms;
/* Test-only: Unix time used when a response has expires_in but no expires_at (0 = time()). */
extern int64_t epic_test_now;
/* Test-only: non-zero bytes found in released response buffers (must stay 0). */
extern size_t epic_test_residue;
#endif
#endif
