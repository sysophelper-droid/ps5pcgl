/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_STEAM_NATIVE_H
#define PS5PCGL_STEAM_NATIVE_H
#include "steam_cm.h"
#include "metadata_cache.h"
/* States intentionally match the existing UI contract. Tokens never leave this object. */
typedef struct SteamNative SteamNative;
enum {STEAM_STORE_RAM,STEAM_STORE_EMPTY,STEAM_STORE_SAVED,STEAM_STORE_PENDING,STEAM_STORE_ERROR};
/* persona: Steam display name (ClientAccountInfo, EMsg 768) of the logged-on account, kept in RAM only (shown, never
 * logged); "" until Steam sends it, wiped with the session (cancel/logout/invalid), kept across a reconnect (7). */
typedef struct {int state,result;unsigned poll_ms;uint64_t expires_at;char steamid[21],challenge[256],persona[129];} SteamNativeStatus;
/* Single-use binding from the private presence request, consumed by the payload's only session. */
void steam_native_presence_bind(uint32_t app,uint32_t player,uint32_t owner);
SteamNative *steam_native_create(atomic_int *cancelled);
void steam_native_destroy(SteamNative *);
int steam_native_begin(SteamNative *);
int steam_native_poll(SteamNative *);
int steam_native_reconnect(SteamNative *);
/* steam_native_restore without the reconnect (O1): 2 a saved session was read now (state 7 with its owner; the caller
 * reconnects), 1 durable pending logout, 0 nothing to do (nothing saved, or already checked: retries stay with
 * steam_native_poll), or an error. */
int steam_native_restore_saved(SteamNative *);
int steam_native_renew(SteamNative *);
void steam_native_interrupt(SteamNative *);
void steam_native_cancel(SteamNative *);
int steam_native_logout(SteamNative *);
int steam_native_set_store(SteamNative *,const char *directory);
/* Returns 1 for durable pending logout, otherwise a transport result or 0. */
int steam_native_restore(SteamNative *);
int steam_native_finish_logout(SteamNative *);
int steam_native_storage_state(const SteamNative *);
void steam_native_status(const SteamNative *,SteamNativeStatus *);
int steam_native_catalog(SteamNative *,MetadataSnapshot *snapshot);
/* Progress of steam_native_catalog for Konto Steam (docs/STEAM_LIBRARY_SYNC.md): step STEAM_SYNC_*, done/total licences
 * (LICENSES) or apps (APPS) handled of all, 0/0 for the steps without a count. Called on the worker thread that runs the
 * catalog, never under its own locks; counts only (no ids, no names). NULL progress: none (default). */
enum {STEAM_SYNC_CONNECT=1,STEAM_SYNC_LICENSES,STEAM_SYNC_APPS,STEAM_SYNC_PLAYTIME,STEAM_SYNC_OWNED};
typedef void (*SteamSyncProgress)(void *context,unsigned step,uint32_t done,uint32_t total);
typedef void (*SteamCatalogPreview)(void *,const MetadataSnapshot *);
void steam_native_set_preview(SteamNative *,SteamCatalogPreview,void *);
void steam_native_set_progress(SteamNative *,SteamSyncProgress progress,void *context);
int steam_native_cover(const char *owner,uint32_t appid,atomic_int *cancelled,unsigned char **body,size_t *size);
/* Play session of the signed-in account (docs/PLAYTIME.md): CMsgClientGamesPlayed (EMsg 5410, game_id = appid) so
 * Steam counts playtime and shows "in game"; appid 0 = nothing played (empty list). Only with a logged-on CM (state 3):
 * offline nothing is sent (STEAM_IO_PROTOCOL) and nothing is queued - Steam has no way to add playtime afterwards.
 * A reconnect sends the current game again. 0 or STEAM_IO_*. */
int steam_native_games_played(SteamNative *,uint32_t appid);
/* Last ClientPlayingSessionState: 1 when Steam says another session plays (this one is not counted), else 0. */
int steam_native_playing_blocked(const SteamNative *);
/* AppID reported on the current logged-on CM session (0 none, or not online; a failed re-report after a reconnect is 0). */
uint32_t steam_native_playing_app(const SteamNative *);
/* ClientLogOff (EMsg 706) when logged on, then the RAM session is wiped (state 0). The saved session (store) is kept:
 * unlike steam_native_logout this is not a sign-out (presence payload end, docs/PLAYTIME.md section 2). */
void steam_native_log_off(SteamNative *);
/* One public library asset of appid (shared.fastly.steamstatic.com /store_item_assets/steam/apps/<appid>/<path>,
 * path as steam_artwork_path_valid): no credentials, no redirects, at most limit (<= 2 MiB) bytes.
 * 0 (*body managed, caller frees), STEAM_IO_NOT_FOUND (404/410), other STEAM_IO_* errors. */
int steam_native_asset(uint32_t appid,const char *path,size_t limit,atomic_int *cancelled,unsigned char **body,size_t *size);
/* B3 (docs/PLAYTIME.md "Czas gry po sesji"): playtime of the games played since `since` (Unix s;
 * Player.ClientGetLastPlayedTimes#1 min_last_played): out[i] = {appid, minutes} for every game with playtime_forever
 * (field 4), at most capacity (STEAM_PLAYTIME_MAX; the rest is skipped, not an error). Needs the logged-on CM (state 3,
 * else STEAM_IO_PROTOCOL without traffic); a transport error interrupts the session. Same validation as the catalog
 * (duplicate/zero/oversized ids, minutes > INT32_MAX -> STEAM_IO_PROTOCOL). 0 or STEAM_IO_*. */
#define STEAM_PLAYTIME_MAX 64u
typedef struct SteamPlaytime {uint32_t appid,minutes;} SteamPlaytime;
int steam_native_playtime_since(SteamNative *,uint32_t since,SteamPlaytime *out,size_t capacity,size_t *count);
#endif
