/* SPDX-License-Identifier: GPL-3.0-or-later
 * Steamworks layer (task 52): swaps a game's steam_api(64).dll for the
 * gbe_fork "regular" build (LGPL-3.0, shipped unmodified by the runtime
 * package) and writes steam_settings/ beside it from the signed-in
 * account's real licences (owned DLC only, unlock_all=0, offline, no LAN).
 * The original DLL is kept as "<name>.orig" and put back by restore.
 * Pure filesystem code (no network, no mbedTLS): safe for every build.
 * Every call must run while the game is stopped, on a worker thread.
 * Links are never followed; nothing personal reaches diagnostics. */
#ifndef PS5PCGL_STEAMWORKS_LAYER_H
#define PS5PCGL_STEAMWORKS_LAYER_H
#include <stddef.h>
#include <stdint.h>
#include "steam_appinfo.h"
#include "steam_input.h"

#define STEAMWORKS_PATH_MAX 1024
#define STEAMWORKS_FOUND_MAX 16          /* steam_api DLLs per game */
#define STEAMWORKS_DEPTH_MAX 10          /* folder depth searched below the install root */
#define STEAMWORKS_DLL_MAX (32u*1024u*1024u)
#define STEAMWORKS_DLC_MAX 4096u
#define STEAMWORKS_DEPOTS_MAX 256u
#define STEAMWORKS_OWNED_APPS_MAX 16u    /* owned_app_ids.txt entries */
#define STEAMWORKS_TICKET_MAX 4096u
#define STEAMWORKS_INTERFACES_MAX 128u
#define STEAMWORKS_INTERFACE_LEN 64u     /* bytes incl. NUL */
/* Where gbe keeps ISteamRemoteStorage files ("bare" Steam Cloud names):
 * <local_save_path>/<appid>/remote/. local_save_path is the real Steam
 * layout userdata/<Steam3AccountID>; steam_cloud maps the same folder. */
#define STEAMWORKS_USERDATA_WINDOWS "C:\\Program Files (x86)\\Steam\\userdata"
#define STEAMWORKS_USERDATA_PREFIX "drive_c/Program Files (x86)/Steam/userdata"
/* steamclient mode: folder below the install root with gbe's steamclient + steam_settings. */
#define STEAMWORKS_CLIENT_DIR ".ps5steam-steamclient"

enum {
    STEAMWORKS_OK=0,
    STEAMWORKS_E_ARGUMENT=1,   /* invalid identity / paths */
    STEAMWORKS_E_LICENSE=2,    /* no confirmed licence for this account and app: nothing touched */
    STEAMWORKS_E_EMULATOR=3,   /* gbe steam_api(64).dll missing or not a PE of the right arch */
    STEAMWORKS_E_READ=4,       /* the game's DLL could not be read */
    STEAMWORKS_E_BACKUP=5,     /* the original could not be kept as .orig */
    STEAMWORKS_E_ORIGINAL=6,   /* the game's own DLL is lost (.orig missing/damaged) */
    STEAMWORKS_E_WRITE=7,      /* swapping or restoring the DLL failed */
    STEAMWORKS_E_SETTINGS=8,   /* steam_settings/ could not be written */
    STEAMWORKS_E_LIMIT=9,      /* too many DLLs / too deep / path too long / file too large */
    STEAMWORKS_E_UNSAFE=10,    /* link or non-regular file where a file was expected */
    STEAMWORKS_E_COUNT
};

/* Result of the caller's licence check for the signed-in account. The
 * layer refuses to act unless confirmed==1 and appid/steamid match the identity. */
typedef struct {uint32_t appid;uint64_t steamid;uint8_t confirmed;} SteamworksLicense;

typedef struct {
    uint32_t appid;
    uint64_t steamid;                     /* SteamID64 of the signed-in owner */
    const char *account_name;             /* local display name; NULL/"" -> "PS5 PC Game Launcher" */
    const char *language;                 /* Steam API language code; unknown -> "english" */
    uint32_t languages;                   /* the game's languages (steamworks_language_bit mask) for
                                           * supported_languages.txt; 0 = unknown: every gbe language */
    const char *country;                  /* ISO 3166 alpha-2 or NULL (gbe default) */
    const uint32_t *owned_dlc;size_t owned_dlc_count; /* DLC of this app the account owns */
    const uint32_t *depots;size_t depot_count;        /* installed depots (depots.txt) */
    /* Other apps the account owns that the game asks Steam about (steamworks_source_sdk_owned: the Source SDK Base
     * apps; Black Mesa stops with "A Source engine game is required to run mods" without 215). They go to
     * steam_settings/owned_app_ids.txt (read by a gbe_fork with leolobato's 7100368e/ca45922c) and to depots.txt,
     * whose entries the stock gbe_fork BIsSubscribedApp also reports as owned (release-2026_09_27, steam_apps.cpp);
     * never to the DLC list. At most STEAMWORKS_OWNED_APPS_MAX; the game's own appid is ignored. */
    const uint32_t *owned_apps;size_t owned_app_count;
    const SteamCloudRule *cloud;size_t cloud_count;   /* optional: save dirs gbe creates on start */
    /* Optional, secret-ish, wiped by the caller. Ownership ticket (EMsg 858) goes to
     * steam_settings/app_ownership_ticket.bin, which only a patched gbe reads (task 52a);
     * the encrypted app ticket goes to configs.user.ini "ticket=" (stock gbe key). */
    const unsigned char *ownership_ticket;size_t ownership_ticket_size;
    const unsigned char *encrypted_ticket;size_t encrypted_ticket_size;
    /* Quantic Dream's engine with the "GamepadSetting" action set (PE_HINT_QD_INPUT + PE_HINT_QD_GAMEPAD): gbe's
     * Steam Input gets steam_settings/controller/GamepadSetting.txt (the game's 15 digital and 2 analog actions on
     * an XInput pad), else that file is removed. Used when the runtime keeps Steam Input (PW_QD_STEAM_INPUT=1,
     * docs/RUNTIME_13.md); runtime 0.2.0-ps5steam.13 otherwise turns the game's Steam Input off. */
    uint8_t qd_gamepad;
    /* The game's Steam Input map (steam_input_load, PEERS item 33a; NULL or count 0 = none): one
     * steam_settings/controller/<set>.txt per set, their names in steam_settings/ps5steam-input.txt. Files an earlier
     * launch wrote and this map lacks are removed; a file of that name the layer did not write (the player's own) is kept
     * and its set skipped. A set named GamepadSetting replaces the Quantic Dream map above. */
    const SteamInputMap *input;
    const char *lobby_override;           /* PW_STEAM_LOBBY value (1/on, 0/off); NULL or unknown = per-AppID default */
    const char *branch;                  /* validated Steam branch; NULL or empty = public */
} SteamworksIdentity;

typedef struct {
    unsigned found;        /* steam_api DLLs found */
    unsigned swapped;      /* replaced by the emulator during this call */
    unsigned current;      /* already the current emulator */
    unsigned restored;     /* originals put back */
    unsigned skipped;      /* not a PE of the arch its name promises: left alone */
    unsigned interfaces;   /* interface names written (last DLL) */
    int status;            /* STEAMWORKS_* */
    int error;             /* errno of the failing step, 0 if none */
    char path[STEAMWORKS_PATH_MAX]; /* failing DLL, relative to the install root */
    unsigned input_sets;   /* Steam Input set files written (last folder) */
    unsigned added;        /* steam_api DLLs put beside the start file of a local copy (steamworks_apply_local) */
} SteamworksResult;

/* steam_api.dll / steam_api64.dll below install_root (any case, no links, no hidden
 * folders, depth <= STEAMWORKS_DEPTH_MAX), relative with '/', sorted. 0 ok, -1 errno. */
int steamworks_find(const char *install_root,char paths[][STEAMWORKS_PATH_MAX],unsigned capacity,unsigned *count);
/* Swap every found DLL for the emulator (keeping the original as .orig) and write
 * steam_settings/ beside it. Idempotent. No DLL found: ok with found==0.
 * Returns the STEAMWORKS_* status (also in result->status). */
int steamworks_apply(const char *install_root,const char *emulator_dir,const SteamworksIdentity *identity,const SteamworksLicense *license,SteamworksResult *result);
/* Put each .orig back over a DLL that is the emulator, verify it, then remove the
 * .orig, the layer state and the files the layer wrote in steam_settings/. */
int steamworks_restore(const char *install_root,const char *emulator_dir,SteamworksResult *result);
/* ---- steamclient mode (games that verify steam_api.dll's signature, e.g. DiRT Rally) ----
 * The game's own steam_api stays (a swapped one is restored from .orig); gbe_fork's experimental
 * steamclient(64).dll + GameOverlayRenderer(64).dll of arch are copied into <root>/STEAMWORKS_CLIENT_DIR
 * with steam_settings/ beside them, and steam_appid.txt is created in appid_dir (install-relative
 * folder the game starts in, "" = root) when the game has none. Valve's steam_api then loads that
 * steamclient through HKCU\Software\Valve\Steam\ActiveProcess (runtime_prefix_steamclient).
 * steamworks_apply (library mode) and steamworks_restore remove the folder again. */
/* 1 when emulator_dir holds steamclient(64).dll (gbe, arch) and GameOverlayRenderer(64).dll. */
int steamworks_client_ready(const char *emulator_dir,int arch);
int steamworks_apply_client(const char *install_root,const char *emulator_dir,int arch,const char *appid_dir,const SteamworksIdentity *identity,const SteamworksLicense *license,SteamworksResult *result);
/* 1 when the steamclient folder exists below install_root. */
int steamworks_client_present(const char *install_root);
/* Logout: remove per-account files (configs.user.ini, ownership ticket) beside every
 * found DLL; DLLs stay swapped and the next apply rewrites them. */
int steamworks_forget(const char *install_root,SteamworksResult *result);
/* Source SDK Base apps (2006 215, 2007 218, 2013 Singleplayer 243730, 2013 Multiplayer 243750): a Source engine game
 * or mod may ask Steam whether the account owns one before it starts. The idea follows Playden's kSourceSdkBaseApps
 * (leolobato/playden-ps5 98cb2d9 src/runtime/steamworks.h, reimplemented). */
#define STEAMWORKS_SOURCE_SDK_APPS 4u
extern const uint32_t steamworks_source_sdk_apps[STEAMWORKS_SOURCE_SDK_APPS];
/* The Source SDK Base apps owns(ctx, id) answers 1 for (GameLaunchOps.owns: 1 owned; 0, -1, -2 not taken), except appid
 * itself, into out (capacity >= STEAMWORKS_SOURCE_SDK_APPS); returns the count (0 when owns is NULL). */
unsigned steamworks_source_sdk_owned(int (*owns)(void *ctx,uint32_t appid),void *ctx,uint32_t appid,uint32_t *out,unsigned capacity);
/* ---- local copies of Steam games (PEERS_2026-11-16 item 33b, docs/STEAMWORKS_LAYER.md "Lokalne kopie gier Steam") ----
 * A local game (docs/LOCAL_GAMES.md) that is a copy of a Steam game the signed-in account owns gets the same layer as an
 * installed Steam game when the player turned it on for that game (profile env PW_LOCAL_STEAM=1, game_launch). steamworks_local_inspect only looks (no writes); the caller then checks the licence of the
 * candidates in order (owns()==1 for the signed-in account) and calls steamworks_apply_local with the first owned one.
 * Left alone (verdict FOREIGN/UNSIGNED): a copy with another Steam emulator or fix (its files beside the game, or a
 * steam_api that carries gbe's marker without the layer's .orig / added note) and a steam_api without Valve's signature.
 * ColdClientLoader (gbe's loader; it starts the game as a second process with its own Steam client, which the console
 * cannot): its ColdClientLoader.ini names the real start file and the AppID; the copy gets the library layer instead.
 * The ideas (copy's own appid, missing steam_api, ColdClientLoader, other emulators left alone) follow PC5
 * title/pc5_steam.c (bornaradusin/PC5 3a2decc, LGPL-2.1+); the code is our own. */
#define STEAMWORKS_ADDED_SUFFIX ".ps5steam-added"   /* note beside a steam_api the layer put where the copy had none */
#define STEAMWORKS_LOCAL_APPIDS 4u
/* Diagnostic of the caller's licence gate for a local copy (game_launch): DIAG_RUNTIME_STAGE, this result, value
 * 1 owned (layer applied), 2 no candidate owned (an earlier layer put back), 3 licence unknown (left as it is),
 * 4 the start file verifies steam_api's signature (steamclient mode: not for local copies, left as it is), 5 no account,
 * 6 the profile's PW_LOCAL_STEAM=0 (an earlier layer put back). Without PW_LOCAL_STEAM=1 in the game's profile the caller never
 * applies the layer: it writes into the copy's own folder (docs/LOCAL_GAMES.md, review 2026-11-16/17). */
#define STEAMWORKS_DIAG_LOCAL_GATE 5108
enum {STEAMWORKS_LOCAL_NONE=0,     /* no steam_api and the start file does not import one: nothing to do */
      STEAMWORKS_LOCAL_READY=1,    /* Valve's steam_api (signed), the layer's, or one to add; appid candidates known */
      STEAMWORKS_LOCAL_NO_APPID=2, /* would be ready, but no steam_appid.txt, ColdClientLoader AppId or cover match */
      STEAMWORKS_LOCAL_FOREIGN=3,  /* another Steam emulator or fix in the copy: left as it is */
      STEAMWORKS_LOCAL_UNSIGNED=4, /* a steam_api without Valve's signature: not provably Valve's, left as it is */
      STEAMWORKS_LOCAL_COUNT};
enum {STEAMWORKS_APPID_FILE=1 /* steam_appid.txt beside the start file, in the root or beside Valve's steam_api */,
      STEAMWORKS_APPID_LOADER=2 /* ColdClientLoader.ini AppId= */,STEAMWORKS_APPID_MATCH=3 /* the library's cover match */};
typedef struct {
    int verdict;                       /* STEAMWORKS_LOCAL_* */
    unsigned dlls,valve,layered,foreign,unsigned_dlls; /* steam_api DLLs found and what they are */
    uint8_t add;                       /* 32/64: the start file imports steam_api(64).dll and its folder has none */
    uint8_t loader;                    /* ColdClientLoader.ini in the root or the start file's folder */
    uint8_t markers;                   /* another emulator's or fix's files seen */
    uint8_t appid_count;
    uint32_t appid[STEAMWORKS_LOCAL_APPIDS];        /* candidates, best first, unique, non-zero */
    uint8_t appid_source[STEAMWORKS_LOCAL_APPIDS];  /* STEAMWORKS_APPID_* */
    char loader_exe[STEAMWORKS_PATH_MAX];           /* install-relative Exe= of ColdClientLoader.ini ("" none/outside) */
} SteamworksLocal;
/* exe: the start file, install-relative with '/'; import_arch: 32/64 when it imports steam_api(64).dll as a regular
 * (not delay-load) import, else 0; match_appid: the library's AppID of the folder (cover match), 0 none. 0 or -1 errno. */
int steamworks_local_inspect(const char *install_root,const char *exe,int import_arch,uint32_t match_appid,SteamworksLocal *out);
/* local->verdict must be READY and identity/licence those of steamworks_apply (confirmed==1 for identity->appid): a
 * missing steam_api goes beside the start file first (STEAMWORKS_ADDED_SUFFIX note written before it, removed with it by
 * steamworks_restore), then steamworks_apply. Status as steamworks_apply; result->added. */
int steamworks_apply_local(const char *install_root,const char *exe,const SteamworksLocal *local,const char *emulator_dir,const SteamworksIdentity *identity,const SteamworksLicense *license,SteamworksResult *result);
/* 1 when a PE file's Authenticode certificate table names Valve (the publisher of steam_api), 0 not signed / other
 * signer, -1 errno. A recognition, not a cryptographic check: it only tells Valve's library from other emulators. */
int steamworks_valve_signed(const char *path);
/* PE header check: 32 (i386 PE32), 64 (AMD64 PE32+) or 0. */
int steamworks_pe_arch(const unsigned char *head,size_t size);
/* Interface versions a steam_api DLL asks for, as gbe_fork's generate_interfaces
 * finds them: newline-separated into out. 0 ok (count may be 0), -1 errno. */
int steamworks_interfaces(const unsigned char *data,size_t size,char *out,size_t capacity,unsigned *count);
int steamworks_interfaces_file(const char *path,char *out,size_t capacity,unsigned *count);
/* <prefix_root>/drive_c/.../userdata/<Steam3AccountID>/<appid>/remote. 0 ok, -1 EINVAL/ENAMETOOLONG. */
int steamworks_remote_dir(const char *prefix_root,uint64_t steamid,uint32_t appid,char *out,size_t capacity);
/* Steam API language code accepted by gbe (in supported_languages.txt): 1 yes, 0 no. */
int steamworks_language_valid(const char *language);
/* ---- game language (depot selection + configs.user.ini) ----
 * Console system language (SCE_SYSTEM_PARAM_LANG_* value of
 * sceSystemServiceParamGetInt(SCE_SYSTEM_SERVICE_PARAM_ID_LANG)) -> Steam API
 * language name ("polish"); unknown values -> "english". */
const char *steamworks_language_for_system(int sce_language);
/* System language of the console as a Steam name: the native app asks
 * SystemService once (cached); other builds (payload, host) -> "english". */
const char *steamworks_system_language(void);
/* Language actually used: a valid override ("" / NULL / unknown = automatic)
 * wins, otherwise the system language. Never NULL. */
const char *steamworks_language_resolve(const char *override);
/* Settings list: index 0 = automatic (system), 1..count-1 = Steam names in a
 * fixed order (stable across versions: only appended). */
#define STEAMWORKS_LANGUAGE_CHOICES 31u
const char *steamworks_language_choice(unsigned index);    /* "" for 0 / out of range */
unsigned steamworks_language_index(const char *language); /* 0 when unknown/empty */
/* Name of a language ("polski" / "Polish", mod.game_language.*): catalogue key (any thread; I18N_KEY_COUNT unknown) and its
 * text in the active language (UI thread only; "" unknown). */
unsigned steamworks_language_key(const char *language);
const char *steamworks_language_label(const char *language);
/* ---- languages of one game (docs/GAME_PROFILES.md "Język gry") ----
 * Set of Steam API languages as a bit mask (one bit per gbe language, 30 bits); 0 = unknown. */
#define STEAMWORKS_LANGUAGE_COUNT 30u
uint32_t steamworks_language_bit(const char *language);   /* 0 when unknown/empty (case-insensitive) */
/* Languages of the Windows depots that carry a config/language attribute (lowviolence ones and depots of another realm,
 * steam_depot_global_realm, skipped), plus English
 * (the base depots of such games hold it); 0 when no depot names a language (the depots tell nothing). */
uint32_t steamworks_languages_of_depots(const SteamAppInstallInfo *info);
/* Effective language of a game, like the Steam client: wanted (a Steam name; invalid/""/NULL = the console language)
 * when the game lists it or its list is unknown (supported 0), otherwise English, otherwise the game's first language
 * in the settings order (steamworks_language_choice). Never NULL. *reason (optional) = STEAMWORKS_LANGUAGE_*. */
enum {STEAMWORKS_LANGUAGE_CHOSEN=0,    /* the game has the wanted language */
      STEAMWORKS_LANGUAGE_UNKNOWN=1,   /* the game's languages are unknown: the wanted one is used */
      STEAMWORKS_LANGUAGE_ENGLISH=2,   /* not available: English */
      STEAMWORKS_LANGUAGE_FIRST=3};    /* not available and no English: the game's first language */
const char *steamworks_language_effective(const char *wanted,uint32_t supported,int *reason);
/* Built-in Polish note (mod.game_language.note: "polski niedostępny — angielski") for a fallback, "" otherwise; any thread.
 * Deprecated for the UI: it shows language_reason with steamworks_language_label. Returns the length, -1 EINVAL. */
int steamworks_language_note(const char *wanted,const char *effective,int reason,char *out,size_t capacity);
/* Picker: settings indices (1..STEAMWORKS_LANGUAGE_CHOICES-1, settings order) of the languages in supported (every
 * language when 0) into out; returns the count. */
unsigned steamworks_language_choices(uint32_t supported,uint8_t *out,unsigned capacity);
#ifdef STEAMWORKS_TEST
/* Host tests: pretend SystemService answered value (rc 0), or failed (rc != 0). */
void steamworks_test_system_language(int rc,int value);
#endif
/* Sentence for the player: catalogue key (any thread) and its text in the active language (UI thread only). */
unsigned steamworks_message_key(int status);
const char *steamworks_message(int status);
#endif
