/* SPDX-License-Identifier: GPL-3.0-or-later
 * Authenticated CM requests needed to install an owned app. All functions
 * run on the thread that owns the SteamNative session (network worker) and
 * require an authenticated session (state 3). Return 0 or STEAM_IO_*; a
 * Steam-side refusal (eresult != 1) is STEAM_IO_PROTOCOL with *eresult set
 * when the pointer is non-NULL. Keys/tickets are secrets: never logged. */
#ifndef PS5PCGL_STEAM_DEPOT_H
#define PS5PCGL_STEAM_DEPOT_H
#include <stddef.h>
#include <stdint.h>
#include "steam_appinfo.h"
#include "steam_native.h"
typedef struct {char host[128],vhost[128];uint8_t https;uint32_t weighted_load,cell_id;char type[16];} SteamCdnServer;
#define STEAM_CDN_SERVERS_MAX 16
/* PICS appinfo for one owned app (uses the app access token) -> install info. */
int steam_native_app_info(SteamNative *s,uint32_t appid,SteamAppInstallInfo *out,int *eresult);
/* Raw appinfo text (KeyValues) for callers needing other sections; memory_free(*text). */
int steam_native_app_info_text(SteamNative *s,uint32_t appid,unsigned char **text,size_t *size);
/* reuse (O2, docs/research/PEERS_2026-12-12.md): the requests of one game launch share one PICS answer for 60 s of the same
 * sign-in; 0 (the plain calls: installs, update checks) always asks the CM and leaves the shared copy alone. */
int steam_native_app_info_ex(SteamNative *s,uint32_t appid,SteamAppInstallInfo *out,int *eresult,int reuse);
int steam_native_app_info_text_ex(SteamNative *s,uint32_t appid,unsigned char **text,size_t *size,int reuse);
/* Same PICS request. Optional list is independent of the selected branch (NULL/empty = public). */
int steam_native_app_branch(SteamNative *s,uint32_t appid,SteamAppInstallInfo *out,int *eresult,int reuse,const char *branch,SteamBranchList *list);
int steam_appinfo_branch(const unsigned char *text,size_t size,uint32_t appid,SteamAppInstallInfo *out,const char *branch,SteamBranchList *list);
/* Owner of depotfromapp references. Missing named manifests use public, 228980 always uses public. */
int steam_native_depot_owner(SteamNative *s,uint32_t appid,SteamAppInstallInfo *out,const char *branch);
/* Package ownership: is depot listed in any owned package's depotids? 1 yes, 0 no, <0 error. */
int steam_native_owns_depot(SteamNative *s,uint32_t depot_id);
/* Package ownership: is appid (a DLC) listed in any owned package's appids? 1 yes, 0 no, <0 error. */
int steam_native_owns_app(SteamNative *s,uint32_t appid);
/* family: 1 shared, 0 personal or unlisted. A shared game needs a live matching copy. owner is only for the presence report, zero for personal games. */
int steam_native_access(SteamNative *s,uint32_t appid,int family,int playing,uint32_t *owner);
int steam_native_personal_app(SteamNative *s,uint32_t appid);
/* Only the selected copy's depots and included DLC, never the family's package union. */
int steam_native_copy_content(SteamNative *s,uint32_t appid,uint32_t dlc,uint32_t depot);
/* EMsg 5438/5439. */
int steam_native_depot_key(SteamNative *s,uint32_t appid,uint32_t depot_id,unsigned char key[32],int *eresult);
/* ContentServerDirectory.GetManifestRequestCode#1. branch NULL/"" = public. */
int steam_native_manifest_code(SteamNative *s,uint32_t appid,uint32_t depot_id,uint64_t gid,const char *branch,uint64_t *code,int *eresult);
/* ContentServerDirectory.GetServersForSteamPipe#1 (cell from logon). Sorted by weighted load, HTTPS-capable first. */
int steam_native_cdn_servers(SteamNative *s,SteamCdnServer *out,unsigned capacity,unsigned *count);
/* EMsg 857/858 app ownership ticket (owned apps only); memory_free(*ticket) after steam_secure_zero. */
int steam_native_ownership_ticket(SteamNative *s,uint32_t appid,unsigned char **ticket,size_t *size,int *eresult);
/* Pure helpers (host-testable, no session). */
/* Parses an appinfo text blob into install info. 0 ok, STEAM_IO_PROTOCOL malformed. */
int steam_appinfo_parse(const unsigned char *text,size_t size,uint32_t appid,SteamAppInstallInfo *out);
/* Selects depots to install for Windows: language (fallback "english"; callers pass
 * steamworks_language_effective of the game's language), arch preference 64-bit
 * with 32-bit fallback, owned DLC only (owned_dlc callback may be NULL = base only), skips
 * lowviolence/optional/shared-redistributables except Visual C++ (steam_depot_vc_redist) and depots of another Steam realm
 * (SteamDepotInfo.other_realm: a Steam China build, Magicraft). Writes indices into out; returns count or -1. */
/* 1 when a depot's config/realm value is the global realm (NULL, "", or a comma list naming "steamglobal", any case),
 * 0 otherwise ("steamchina"). */
int steam_depot_global_realm(const char *realm);
int steam_depot_select(const SteamAppInstallInfo *info,const char *language,int (*owned_dlc)(void *ctx,uint32_t appid),void *ctx,uint32_t *out,unsigned capacity);
/* Visual C++ redistributable depots of "Steamworks Common Redistributables" (docs/VC_REDIST.md): shared depots of app
 * 228980 named "VC <year> Redist" (or, without a name, ids 228981-228989), at most STEAM_REDIST_DEPOT_MAX. They are
 * installed into the game's folder (_CommonRedist/...) so vc_redist can take the DLLs Wine lacks; the other shared
 * redistributables (DirectX, .NET, ...) are still skipped. */
#define STEAM_REDIST_APP 228980u
#define STEAM_REDIST_VC_FIRST 228981u
#define STEAM_REDIST_VC_LAST 228989u   /* 228981-228989: VC++ 2005, 2008, 2010, 2012, 2013, 2015, 2017, 2019, 2022; 228990 DirectX */
#define STEAM_REDIST_DEPOT_MAX (128ull<<20)
int steam_depot_vc_redist(const SteamDepotInfo *depot);
#endif
