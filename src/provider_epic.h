/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_PROVIDER_EPIC_H
#define PS5PCGL_PROVIDER_EPIC_H
/* Epic Games behind ProviderOps (docs/EPIC_ACCOUNT.md, docs/research/DESIGN_H.md section 3). The instance owns the
 * OAuth state of one Epic account (epic_auth.c): QR login = device code of the Switch client exchanged to the
 * launcher client, authorization-code fallback, refresh on start (restore + reconnect), logout. library() runs
 * epic_library_refresh, numbers the games through the appName registry (epic-ids.bin) and returns ContractApp
 * records tagged PROVIDER_EPIC. Artwork (keyImages URLs) lives in a process-wide table bound to the account id, so
 * the images client can fetch covers without the instance. Nothing is logged here: tokens, codes, account id,
 * display name, appNames and titles never leave the structures; callers report provider_epic_trace() codes. */
#include "provider.h"
#include "contract.h"
#include "epic_games.h"
#include <stddef.h>
#include <stdint.h>
/* ContractApp.source_type of an Epic game that needs its publisher's launcher (Ubisoft Connect, EA app): shown as
 * "Nieobsługiwane: wymaga launchera wydawcy", never installable (decision DESIGN_H 0a.3). */
#define EPIC_SOURCE_THIRD_PARTY "third_party"
/* Library stages of provider_epic_trace (diagnostics epic.library result codes 20..29). */
enum {EPIC_TRACE_LIBRARY=20,EPIC_TRACE_REGISTRY=21,EPIC_TRACE_TOKEN=22};
typedef struct {
    int stage;      /* EPIC_AUTH_STAGE_* (1..9) of the last auth call, or EPIC_TRACE_* */
    int rc;         /* return code of that step (EPIC_AUTH_E_*, EPIC_E_*, STEAM_IO_*), 0 ok */
    int http;       /* HTTP status of the last auth response, 0 none */
} EpicProviderTrace;
typedef struct {uint32_t games,dlc,unsupported,dropped,no_metadata,facts_failed;} EpicLibraryStats;   /* facts_failed: epic-games.bin not written */
const ProviderOps *provider_epic_ops(void);
/* Catalog locale of the app language (any thread): "pl-PL" for Polish, "en-US" otherwise (docs/GAME_DESCRIPTIONS.md). */
const char *provider_epic_locale(void);
/* Fallback login: authorization code typed by the player (32 hex characters, spaces/quotes/case tolerated). The
 * typed text is never stored. 0 signed in (session saved), else STEAM_IO_* / EPIC_AUTH_E_* (trace). */
int provider_epic_code_login(Provider *,const char *typed);
void provider_epic_trace(const Provider *,EpicProviderTrace *out);
/* Display name of the signed-in account for the UI (never logged); "" when unknown. */
void provider_epic_display_name(const Provider *,char *out,size_t capacity);
/* Signed-in session copy for other threads (secret: caller wipes with epic_session_wipe). 0, or -1 when not signed in. */
int provider_epic_session(const Provider *,EpicSession *out);
/* Counts of the last library() result. */
void provider_epic_library_stats(const Provider *,EpicLibraryStats *out);
/* Artwork table seeded from the cached library: the URLs come from epic-art.bin in dir (written by every library sync,
 * bound to the account; item 3), so covers missing from the disk cache are fetched without a sync. dir NULL, no file or
 * another account's file: no URLs (disk cache only until the next sync). owner: 32 lowercase hex. 0 or -1 (EINVAL, ENOMEM). */
int provider_epic_artwork_seed(const char *dir,const char *owner,const ContractApp *apps,uint32_t count);
/* Removes epic-art.bin (logout; also done by logout()). 0 (also when absent) or -1. */
int provider_epic_artwork_forget(const char *dir);
void provider_epic_artwork_clear(void);
#endif
