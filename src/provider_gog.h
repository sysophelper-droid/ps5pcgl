/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_PROVIDER_GOG_H
#define PS5PCGL_PROVIDER_GOG_H
/* GOG behind ProviderOps (docs/GOG.md, docs/research/GOG_DESIGN.md 1-2). The instance owns the OAuth state of one GOG
 * account (gog_auth.c): login through the one-time LAN page (lan_paste.c: the phone pastes the redirect address), the
 * typed-code fallback, refresh of the saved session (GOGS1, access token in RAM only), logout. library() runs
 * gog_library_sync (with the catalog cache gog-catalog.bin and the checksum.games short-circuit), numbers the products
 * through the registry gog-ids.bin and returns ContractApp records tagged PROVIDER_GOG. Artwork (GOG image URLs) lives in a
 * process-wide table bound to the user id, seeded from gog-catalog.bin after a restart. Nothing is logged here: tokens,
 * codes, the user id, the username, product ids and titles never leave the structures; callers report
 * provider_gog_trace() codes. */
#include "provider.h"
#include "contract.h"
#include "gog_auth.h"
#include <stddef.h>
#include <stdint.h>
/* ContractApp.source_type of a GOG game without a Windows version: shown as "Nieobsługiwane: brak wersji dla Windows",
 * never installable (GOG_DESIGN 2.2). */
#define GOG_SOURCE_NO_WINDOWS "no_windows"
/* Thumbnail of the store listing: getFilteredProducts "image" has no extension. UNVERIFIED suffix (GOG_DESIGN 2.5):
 * the only place to change it. */
#define GOG_COVER_SUFFIX "_196.jpg"
/* Trace stages besides GOG_AUTH_STAGE_* (1..5): the LAN page, the library steps (diagnostics gog.auth / gog.library). */
enum {GOG_TRACE_LAN=10,GOG_TRACE_LIBRARY=20,GOG_TRACE_REGISTRY=21,GOG_TRACE_TOKEN=22,GOG_TRACE_CATALOG=23};
typedef struct {
    int stage;      /* GOG_AUTH_STAGE_* of the last auth call, or GOG_TRACE_* */
    int rc;         /* return code of that step (GOG_AUTH_E_*, GOG_E_*, STEAM_IO_*, errno for LAN), 0 ok */
    int http;       /* HTTP status of the last auth response, 0 none */
} GogProviderTrace;
typedef struct {uint32_t games,dlc,unsupported,dropped,no_metadata,cached;} GogLibraryStats;   /* cached: 1 = checksum short-circuit */
/* LAN page counters for diagnostics (gog.lan): state LAN_PASTE_* (0 none) and lan_paste_stats. */
typedef struct {int state;unsigned port,connections,refused,bad_token,bad_posts,rejected,oversized;int error;} GogLanStats;
const ProviderOps *provider_gog_ops(void);
/* Fallback login: the redirect address or the bare code typed by the player (gog_auth_code_extract). Never stored.
 * 0 signed in (session saved), else GOG_AUTH_E_INPUT (not a GOG address / code), GOG_AUTH_E_REJECTED, STEAM_IO_*. */
int provider_gog_code_login(Provider *,const char *typed);
void provider_gog_trace(const Provider *,GogProviderTrace *out);
void provider_gog_lan_stats(const Provider *,GogLanStats *out);
/* Login page of GOG for the fallback QR (gog_auth_login_url; static, not secret). */
const char *provider_gog_login_url(void);
/* Signed-in session copy (secret: caller wipes with gog_token_wipe). 0, or -1 when not signed in. */
int provider_gog_session(const Provider *,GogToken *out);
void provider_gog_library_stats(const Provider *,GogLibraryStats *out);
/* Artwork table from gog-catalog.bin + gog-ids.bin of dir for owner (user id); after a restart, before any sync. 0 or -1. */
int provider_gog_artwork_seed(const char *dir,const char *owner);
void provider_gog_artwork_clear(void);
#endif
