/* SPDX-License-Identifier: GPL-3.0-or-later
 * Install-relevant subset of one app's PICS appinfo (depots, launch, cloud).
 * Shared contract between steam_depot (parser/producer), the download
 * manager, game profiles and Steam Cloud. Fixed-size, no heap ownership. */
#ifndef PS5PCGL_STEAM_APPINFO_H
#define PS5PCGL_STEAM_APPINFO_H
#include <stdint.h>
/* Terminal licence answers must not fall through to the offline appinfo cache. */
enum {STEAM_ACCESS_LOST=-20,STEAM_ACCESS_BLOCKED=-21,STEAM_ACCESS_UNKNOWN=-22,STEAM_ACCESS_DENIED=-23};
#define STEAM_APPINFO_DEPOTS 64
#define STEAM_APPINFO_LAUNCH 16
#define STEAM_APPINFO_CLOUD 16
#define STEAM_APPINFO_PATH 260
enum {STEAM_ARCH_ANY=0,STEAM_ARCH_32=32,STEAM_ARCH_64=64};
typedef struct {
    uint32_t depot_id;
    uint32_t dlc_appid;          /* config/dlcappid or 0 */
    uint32_t depot_from_app;     /* depotfromapp (shared install) or 0 */
    uint64_t manifest_gid;       /* manifests/public/gid; 0 = none on public branch */
    uint64_t size;               /* manifests/public/size (bytes on disk), 0 = unknown */
    uint64_t download;           /* manifests/public/download (compressed), 0 = unknown */
    uint8_t os_windows,os_other; /* config/oslist contains windows / any other os; both 0 = no oslist */
    uint8_t arch;                /* STEAM_ARCH_* from config/osarch */
    uint8_t lowviolence,optional,shared_install,system_defined;
    uint8_t vc_redist;           /* "name" "VC <year> Redist" (Steamworks Common Redistributables, docs/VC_REDIST.md) */
    char language[31];           /* config/language, "" = all languages */
    uint8_t other_realm;         /* config/realm names no "steamglobal" (e.g. "steamchina": that region's build of the
                                  * same files; Magicraft's overwrote the global ones): never installed. Takes the
                                  * last byte of the former language[32], so the size (appinfo.bin cache) is unchanged
                                  * and an older cache reads 0 = global. */
} SteamDepotInfo;
_Static_assert(sizeof(SteamDepotInfo)==80,"SteamDepotInfo layout (appinfo.bin cache)");
typedef struct {
    char executable[STEAM_APPINFO_PATH];   /* relative to install dir, Windows separators as in PICS */
    char arguments[512];
    char working_dir[STEAM_APPINFO_PATH];
    char description[96];
    uint8_t os_windows,os_other,arch,is_default; /* is_default: config/type absent or "default" */
    char beta_key[32];                      /* config/betakey; launch only valid on that branch */
} SteamLaunchOption;
typedef struct {
    char root[32];               /* e.g. WinMyDocuments, WinAppDataLocal, gameinstall, SteamCloudDocuments */
    char path[STEAM_APPINFO_PATH];/* relative, may contain {64BitSteamID} / {Steam3AccountID} tokens */
    char pattern[128];           /* e.g. "*.sav" */
    uint8_t recursive,os_windows,os_other;
} SteamCloudRule;
typedef struct {
    uint32_t appid;
    uint64_t change_number;
    uint32_t public_build_id;    /* depots/branches/public/buildid */
    char name[257];
    char install_dir[128];       /* config/installdir, sanitized single path component */
    SteamDepotInfo depots[STEAM_APPINFO_DEPOTS]; uint32_t depot_count;
    SteamLaunchOption launch[STEAM_APPINFO_LAUNCH]; uint32_t launch_count;
    SteamCloudRule cloud[STEAM_APPINFO_CLOUD]; uint32_t cloud_count;
    uint64_t cloud_quota; uint32_t cloud_max_files; uint8_t has_cloud;
    uint8_t truncated;           /* more depots/launch/cloud entries existed than fit */
} SteamAppInstallInfo;
#endif
