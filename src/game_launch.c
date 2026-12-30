/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(launch): Launch pipeline of an installed game: preparation stages up to prospero-win | Potok uruchamiania zainstalowanej gry: etapy przygotowania aż do prospero-win */
#include "game_launch.h"
#include "local_games.h"
#include "local_batch.h"
#include "gog_install.h"
#include "app_paths.h"
#include "app_version.h"
#include "storage_targets.h"
#include "epic_overlay.h"
#include "diagnostics.h"
#include "game_data.h"
#include "game_fixes.h"
#include "dxvk_select.h"
#include "game_profile.h"
#include "game_id.h"
#include "i18n_code.h"
#include "epic_games.h"
#include "epic_install.h"
#include "epic_launch.h"
#include "epic_library.h"
#include "epic_playtime.h"
#include "gog_launch.h"
#include "gog_rules.h"
#include "gog_script.h"
#include "d3dx_native.h"
#include "gog_playtime.h"
#include "install_store.h"
#include "memory_budget.h"
#include "pe_image.h"
#include "physx_redist.h"
#include "prefix_reset.h"
#include "session_reason.h"
#include "session_state.h"
#include "redist_pool.h"
#include "i18n.h"
#include "vc_redist.h"
#include "dotnet_heap.h"
#include "install_script.h"
#include "redist_install.h"
#include "remedy_games.h"
#include "private_store.h"
#include "smp_client.h"
#include "steamstub.h"
#include "steam_presence.h"
#include "lapy_client.h"
#include "steamworks_layer.h"
#include "steam_input.h"
#include "steam2_stub_data.h"
#include "cef_proxy.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* runtime.stage/failed codes (docs/GAME_LAUNCH.md section 7). */
enum {DIAG_STAGE=800,DIAG_PREPARED=820,DIAG_STARTED=821,DIAG_DLC_LIST=822,DIAG_FINISHED=830,DIAG_RELEASED=840,DIAG_RELEASE_FAILED=841,DIAG_FORGOTTEN=842,
      DIAG_LIST_CLEANED=843,DIAG_TILE=845,DIAG_STEAM_MODE=846,DIAG_CLIENT_MISSING=847,DIAG_CLIENT_REGISTRY=848,
      DIAG_EPIC_ARGS=849 /* Epic start: 1 with the account arguments, 0 offline line, 3 a launcher's program started without them,
                           * 4 an account-portal game (eos_portal) started without them */,
      DIAG_EOS_OVERLAY=851 /* 0 ready, 1 old build kept, 2 none, 3 off for the game (eos_portal) */,DIAG_EOS_REGISTRY=852,
      DIAG_EPIC_PLAYTIME=853 /* Epic playtime queue (docs/PLAYTIME.md): stage, errno */,
      DIAG_PREFIX_REGISTRY=855 /* registry fragment of the runtime: kind*4 + 0 merged / 1 already / 2 failed */,
      DIAG_TUNING=856 /* pad tuning written: 1 dead zone/rumble keys in the .profile */,
      DIAG_GRAPHICS_FALLBACK=857 /* Direct3D 12 detected without VKD3D: DXVK used */,
      DIAG_LANGUAGE=858 /* game language: STEAMWORKS_LANGUAGE_* reason * 4 + GAME_LANGUAGES_* source (no names) */,
      DIAG_DUALSENSE_SUMMARY=859 /* session's "dualsense summary" (docs/RUNTIME_05.md section 0): stage = use mask, failed = unknown effects */,
      DIAG_INPUT_SWITCH=860 /* session's "input switch count": control mode switches in the game */,
      DIAG_LOCAL_PREPARED=861 /* local game prepared (docs/LOCAL_GAMES.md section 6): root kind 0 /data, 1 USB, 2 extended storage /mnt/ext* */,
      DIAG_GOG_PLAYTIME=862 /* GOG playtime queue (docs/GOG_CLOUD.md "Czas gry"): stage, errno */,
      DIAG_MOUSE_WHEEL=863 /* runtime .6 mouse bindings (docs/GAME_PAD.md section 8): stage = written, failed = left out (no mouse_wheel) */,
      DIAG_PHYSX=864 /* legacy PhysX DLLs (docs/PHYSX.md): stage = DLLs written; failed = PHYSX_* * 1000 + errno (< 1000) */,
      DIAG_VC_REDIST=865 /* Visual C++ DLLs from the game's redist installers (docs/VC_REDIST.md): stage = DLLs written;
                          * failed = VC_REDIST_* * 1000 + missing names (< 1000) */,
      DIAG_COMPUTER_NAME=866 /* ActiveComputerName in system.reg (runtime_prefix_computer_name): stage 0 added, 1 there,
                              * 2 no hive; failed = errno */,
      DIAG_DOTNET_HEAP=867 /* .NET 7+ GC heap limit written into runtimeconfig files (dotnet_heap.h): stage = files changed;
                            * failed = errno of a write */,
      DIAG_INSTALL_SCRIPT=868 /* installscript.vdf Registry values merged into system.reg (install_script.h): stage = values;
                               * failed = errno */,
      DIAG_REDIST_MSI=899 /* redistributables of the install scripts installed without their installers (redist_install.h,
                           * docs/MSI_PACKAGE.md, PEERS C38): stage = packages installed now * 1000 + files written (< 1000);
                           * failed = packages failed * 1000 + errno (< 1000) */,
      DIAG_HANDOFF=869 /* a launcher handed its game over (Wine 1069): stage HANDOFF_DIAG_*;
                        * failed: 0 unusable hand-off, 2 profile write, 3 marker write, 4 repair write */,
      DIAG_GOG_SCRIPT=870 /* GOG install script actions (gog_script.h, docs/GOG_LAUNCH.md): stage = registry values (HKLM + HKCU,
                           * < 1000) + 1000 * folders made; failed = errno (< 1000), or 1000 + actions skipped (< 1000) */,
      DIAG_D3DX_NATIVE=871 /* native D3DX (d3dx_native.h, docs/D3DX_NATIVE.md): stage = DLLs in the prefix + 10 * missing (no cabinet)
                            * + 100 * taken out of cabinets now + 1000 * removed; failed = errno */,
      DIAG_SESSION_REASON=880 /* reason of the last session (docs/SESSION_REASON.md): stage = SESSION_REASON_* code; a missing MFC
                               * adds stage 1000000 + Visual C++ year; failed = errno of the store (no names ever) */,
      DIAG_WINDOWS_RESET=881 /* "Reset Windows" (docs/WINDOWS_RESET.md): stage 1 begun, 2 finished, 3 finished but the old tree
                              * waits (left over), 4 nothing to reset; failed = errno */,
      DIAG_CLOUD_FOLDERS=882 /* L2 Steam Cloud save folders before the start (docs/STEAM_INSTALL_L2.md): stage = folders made; failed = errno */,
      DIAG_STEAM_PATH=883 /* L2 steamapps path: stage 1 the game starts from C:\...\steamapps\common, 2 not possible (Z:\ kept),
                           * 3 off for this game, 4 no installdir in the appinfo; failed = errno */,
      DIAG_GUARD=884 /* M2 session state of the runtime title after a session (docs/RUNTIME_INTEGRATION_19.md): stage =
                      * session_state_diag (guard reason 0-4 + 10 x warnings (max 9) + 100 when the title ended without a word);
                      * failed = errno of reading the file (none: no failure event) */,
      DIAG_BASE_LAYER=885 /* M1 base layer and thin prefix: stage 1 layer installed, 2 layer ready already, 3 new prefix made thin,
                           * 4 thin prefix kept, 5 thin prefix made thick (no layer), 6 DLLs added to the redist pool (+ count x 10),
                           * 7 layer ready after waiting for the background job (O11, runtime_base_shared; the wait: runtime.stage 409);
                           * failed = errno of the layer install (the prefix then stays/becomes thick) */,
      DIAG_EPIC_DEPLOYMENT=887 /* R2 Epic start (docs/EPIC_LAUNCH.md section 7): stage 0 -epicdeploymentid passed, 1 none named,
                                * 2 left out (the line too long), + 10 with -epicovt; failed = the fetch's EPIC_INSTALL_* code */,
      DIAG_STEAM2=888 /* Steam2 stand-in steam.dll in the prefix's syswow64 (docs/STEAM2.md): stage 1 written, 2 already there,
                       * 3 the game has its own steam.dll (ours removed when it was there), 4 a steam.dll not ours kept;
                       * failed = errno */,
      DIAG_GRAPHICS_SIBLING=889 /* graphics API from the DLLs beside a packed start file (docs/GAME_PROFILES.md 2d): stage =
                                 * PE_IMPORT_* graphics bits found (0 none), + 1000 when the file limit was reached */,
      DIAG_ENGINE_RULE=890 /* night 2026-11-16 engine rules (docs/GAME_PROFILES.md 2e): stage = ENGINE_RULE_* (1 NW.js, 2 FNA without
                            * FNA3D, 3 MonoGame DesktopGL, 4 SIL, 5 XNA, 6 CEF, 10 Watcom, 11 OpenGL only, 12 Ren'Py) */,
      DIAG_PROCESSORS=891 /* CentralProcessor keys in system.reg (A21): stage 0 written, 1 there; failed = errno */,
      DIAG_STEAM_ENV=892 /* SteamGameId/SteamAppId in HKCU\Environment of a Steam game (A21): stage 0 written, 1 there; failed = errno */,
      DIAG_UDK_EULA=893 /* UDK EULAAccepted (A22): stage 0 written, 1 there, 2 InstallInfo.xml without one install GUID; failed = errno */,
      DIAG_RECIPE=894 /* per-game recipe (A24): stage = RECIPE_* bits applied (no names); failed = errno of a recipe file/key */,
      DIAG_LOCALE=895 /* LC_ALL of the game (A21): stage 1 written, 2 the runtime lacks game_locale, 3 no free env line, 4 the profile
                       * names LC_ALL itself */,
      DIAG_WINED3D=896 /* WINE_D3D_CONFIG of the game (night 2026-11-16/17, PEERS B27; docs/GAME_PROFILES.md 2g): stage 1 renderer=vulkan
                        * written, 2 renderer=no3d written (+10 with VideoMemorySize), 3 the runtime lacks wine_d3d_config, 4 no free
                        * env line, 5 the profile names WINE_D3D_CONFIG itself */,
      DIAG_SWITCHES=897 /* runtime .23 switches the launch wrote (docs/GAME_PROFILES.md 2g): stage = SWITCH_* bits (no names) */,
      DIAG_CEF_PROXY=898 /* libcef.dll proxy of a CEF game (PEERS C39 P0, src/cef_proxy.c): stage = CEF_PROXY_* (0 unchanged,
                          * 1 installed, 2 updated, 3 restored, 4 stale copy removed, 5 no library, 6 foreign file kept) + 10 when
                          * off ([debug] env PW_CEF_PROXY=0; with helper processes the proxy stays, multi-process) + 100 when the library is Chromium 138 or later
                          * (no --single-process); failed = errno (the real library stays or is put back); the release hook
                          * (verify/update/move/uninstall) restores the real library: stage CEF_PROXY_* + 10 */,
      DIAG_GAME_FIXES=900 /* PEERS C40 per-game fixes table (src/game_fixes.c, docs/GAME_PROFILES.md 2h): stage = GAME_FIXES_* bits of the
                           * launch (build_spec) and of the prefix (registry), never a store id or a name; failed = errno of a registry write
                           * (898 is the CEF proxy, 899 the MSI packages) */,
      DIAG_DXVK3=901 /* PEERS C37 "DXVK" of the profile (dxvk_select.c, capability dxvk3, docs/GAME_PROFILES.md 2g): stage 1 DXVK 3.1.1
                      * copied into the prefix, 2 the template's DXVK back, 3 already as asked, 4 a file not ours in system32/syswow64
                      * (nothing changed), 5 the profile asks for 3.1.1 but the runtime lacks dxvk3, 6 asked but the game does not
                      * draw through DXVK, 7 BeamNG prefix update; + 10 when 3.1.1 was wanted (asked, capability, DXVK graphics); only when 3.1.1 is asked
                      * or something changed; failed = errno (the prefix keeps its DXVK, the start goes on) */,
      DIAG_MEMORY_FIX=906 /* 1.4.5 memory fix offer after a short session with Wine 1260's refusal (session_reason.h SESSION_MEMFIX_*):
                           * stage MEMFIX_DIAG_* (1 offered, 2 answered before, 3 the runtime lacks Wine 1266, 4 the profile or a rule
                           * names PW_PS5_HIGH_RESERVE_SHIFT, 5 the runtime cannot be read, 6 the refusal is there but the session was
                           * not short or its times are unknown, 10 Yes written, 11 No kept); failed = errno
                           * (Yes: ENOSPC no free env line); never a game's name or an address */};
enum {HANDOFF_DIAG_ACCEPTED=1,HANDOFF_DIAG_BLOCKED=2,HANDOFF_DIAG_REPAIRED=3};
enum {MEMFIX_DIAG_OFFERED=1,MEMFIX_DIAG_ANSWERED=2,MEMFIX_DIAG_OLD_RUNTIME=3,MEMFIX_DIAG_NAMED=4,MEMFIX_DIAG_NO_RUNTIME=5,MEMFIX_DIAG_WINDOW=6,
      MEMFIX_DIAG_YES=10,MEMFIX_DIAG_NO=11};
/* profile.stage 7 of the launch: GAME_PAD_SIGNAL_* mask + 64 (DualSense mode written) + 128 (marks this event apart from the
 * detection's profile.stage 7 = compat * 16 + reason, at most 54). */
enum {PROFILE_STAGE_PAD=7,PAD_DIAG_DUALSENSE=64,PAD_DIAG_MARK=128};
enum {MARKER_SDL=1,MARKER_UNITY=2,MARKER_REWIRED=3};
enum {PLAYTIME_BEGIN=1,PLAYTIME_END=2,PLAYTIME_NO_END=3};
/* DownloadOp values of download_manager.h (asserted in ui_bridge_net.c). */
enum {RELEASE_UNINSTALL=4,RELEASE_MOVE=5,DIAG_LOCAL_BATCH=902};
/* 1.4.5 task P (docs/GAME_LAUNCH.md section 7): 920 O10 file systems at the DXVK 3 check (10 x prefix class + game class,
 * app_paths_fs_class), 921 O8 start file list (stage 1 from the kept list, 2 built and kept, 3 built, not kept (local game
 * or no key), 4 built, keeping failed; failed = errno of the list file other than a miss), 922 its time in ms. */
enum {DIAG_FS_TYPE=920,DIAG_START_FILES=921,DIAG_START_FILES_MS=922,DIAG_ONLINE_OPTIONS=923};
#define LIST_LIMIT (64u*1024u)
#define PATH APP_PATHS_MAX

/* One launch's scratch (managed memory, ~0.2 MiB, freed before returning).
 * dlc: owned DLC for the Steamworks layer (depot DLC + the game's listofdlc). */
enum {ENGINE_NONE,ENGINE_UNITY,ENGINE_GODOT,ENGINE_OTHER,ENGINE_NWJS};   /* engine_hints */
typedef struct {
    SteamAppInstallInfo info;uint8_t dlc_owned[STEAM_APPINFO_DEPOTS];
    InstallRecord record;GameProfile profile;
#if PS5PCGL_STEAM_ONLINE
    OnlineLaunch online;
#endif
    PeImage image;PeLaunchChoice choice;SteamStubInfo stub;SteamStubResult unwrap;
    RuntimeLaunchSpec spec;
    PeInstallFile files[GAME_LAUNCH_EXE_MAX];char arena[GAME_LAUNCH_EXE_ARENA];
    char game[STORAGE_PATH_MAX],source[PATH],copy[PATH],emulator[PATH],tmpl[PATH],prefix[PATH],dir[PATH];
    char rel_copy[GAME_PROFILE_PATH],saved_note[GAME_PROFILE_NOTE];GameNote saved_code;
    char handoff_previous[GAME_PROFILE_PATH];
    uint32_t dlc[STEAMWORKS_DLC_MAX],depots[INSTALL_MAX_DEPOTS];
    char text[8193];
    char gbe[48];                 /* gbe_fork tag from the runtime manifest */
    uint32_t shipped;             /* PE_IMPORT_* hints from DLLs shipped with the game (e.g. its own ddraw.dll) */
    uint8_t engine;               /* ENGINE_* of the start file's folder (engine_hints) */
    uint8_t watcom;               /* the start file is a 32-bit program linked by Watcom (engine_hints): x86 translator */
    uint8_t gl_only;              /* OpenGL-only imports or Ren'Py: ignore incidental d3d12.dll markers (engine_hints) */
    uint8_t beam_dxvk;            /* standalone BeamNG x64 engine with the default DXVK */
    uint8_t imports_dxgi;         /* DXGI import of the start file, before engine hints can replace graphics flags */
    char engine_args[192];        /* words build_spec added to the arguments (engine rules, recipes): an Epic line adds them too */
    D3dxNativeSet d3dx;uint32_t d3dx_present;   /* native D3DX wanted / in the prefix (bit i = d3dx.names[i]; d3dx_native_step) */
    char epic_args[PROSPERO_ARGUMENTS_MAX+1];   /* Epic: the profile's arguments and engine_args */
    uint8_t handed;               /* Epic: the start file is a launcher's program (HANDOFF_EPIC_FILE): 1 without Epic's words, 2 with */
    char runtime[PATH];           /* runtime package folder (registry fragments of RUNTIME_CAP_MEDIA / _DOTNET) */
    unsigned marker_count;        /* shipped libraries whose content decides a hint (content_hints) */
    uint8_t marker_kind[GAME_LAUNCH_MARKER_FILES];char marker_path[GAME_LAUNCH_MARKER_FILES][PE_PATH_MAX];
    PeImage image2;               /* the SteamStub-free copy: the stub hides the real import table */
    EpicInstallInfo epic;         /* Epic games: the install's facts (epic-game.bin) */
    EpicSession session;          /* Epic games: signed-in session copy (secret, wiped) */
    EpicLaunchArgs args;          /* Epic games: the command line with the exchange code (secret, wiped) */
    char code[EPIC_LAUNCH_EXCHANGE_MAX];
    char epic_account[33];        /* Epic games: account of the launch for the playtime report ("" offline; secret) */
    GogInstallInfo gog;           /* GOG games: the install's facts (gog-game.bin; client id: secret) */
    InstallOptions opts;          /* L2 Steam games: DLC turned off, steamapps path (".ps5steam/options.bin") */
    char steam_win[260];          /* L2: C:\...\steamapps\common\<installdir> when the game starts from there, else "" */
} Work;
static void engine_hints(Work *w,const char *exe);
static void folder_of(const char *path,char *out,size_t capacity);
static void content_hints(Work *w,const char *exe_path);
static void prefix_registries(Work *w,uint32_t caps,const char *language);
/* Stage 7 after runtime_prefix_prepare: a "Reset Windows" of this game waits -> the new prefix gets the kept folders and
 * the old tree goes (prefix_reset.h). 0 nothing waited / done / only the old tree's removal left over (the next launch
 * retries it), -1 errno: a kept folder did not move (the player's data is still in the old tree: no launch with an empty
 * prefix). The integration of M1 asks prefix_reset_pending before runtime_prefix_prepare to make the new prefix thin. */
static int windows_reset_finish(const char *prefix)
{
    PrefixResetReport rr;int rc=prefix_reset_finish(prefix,&rr);
    if(rc==0&&(rr.kept||rr.filled||rr.removed)) diag_emit(DIAG_RUNTIME_STAGE,DIAG_WINDOWS_RESET,2);
    if(rc>=0) return 0;
    int error=rr.error?rr.error:errno;diag_emit(DIAG_RUNTIME_FAILED,DIAG_WINDOWS_RESET,error);
    if(rr.left_over){diag_emit(DIAG_RUNTIME_STAGE,DIAG_WINDOWS_RESET,3);return 0;}
    errno=error;return -1;
}
static int appinfo_cache_save(const char *game,uint32_t appid,const SteamAppInstallInfo *info,const uint8_t *owned);
static int appinfo_cache_load(const char *game,uint32_t appid,SteamAppInstallInfo *info,uint8_t *owned);
static void work_wipe(Work *w){volatile unsigned char *v=(volatile unsigned char *)w;for(size_t i=0;i<sizeof(*w);++i)v[i]=0;}

static pthread_mutex_t game_lock=PTHREAD_MUTEX_INITIALIZER;

unsigned game_launch_error_key(int e)
{
    static const unsigned short t[GAME_LAUNCH_E_COUNT]={I18N_KEY_COUNT,
        I18N_MOD_LAUNCH_ERROR_UNAVAILABLE,I18N_MOD_LAUNCH_ERROR_RUNTIME_MISSING,I18N_MOD_LAUNCH_ERROR_RUNTIME_DAMAGED,I18N_MOD_LAUNCH_ERROR_NO_DATA,
        I18N_MOD_LAUNCH_ERROR_NOT_INSTALLED,I18N_MOD_LAUNCH_ERROR_BUSY,I18N_MOD_LAUNCH_ERROR_LICENSE,I18N_MOD_LAUNCH_ERROR_OFFLINE,
        I18N_MOD_LAUNCH_ERROR_EXECUTABLE,I18N_MOD_LAUNCH_ERROR_UNSUPPORTED,I18N_MOD_LAUNCH_ERROR_DRM,I18N_MOD_LAUNCH_ERROR_STEAMWORKS,
        I18N_MOD_LAUNCH_ERROR_PREFIX,I18N_MOD_LAUNCH_ERROR_SPACE,I18N_MOD_LAUNCH_ERROR_PROFILE,I18N_MOD_LAUNCH_ERROR_LIBRARY_FULL,
        I18N_MOD_LAUNCH_ERROR_REFUSED,I18N_MOD_LAUNCH_ERROR_CANCELLED,I18N_MOD_LAUNCH_ERROR_FAILED};
    return e>0&&e<GAME_LAUNCH_E_COUNT?t[e]:I18N_KEY_COUNT;
}
const char *game_launch_error_text(int e)
{
    unsigned k=game_launch_error_key(e);
    return k<I18N_KEY_COUNT?i18n_text(k):"";
}

/* ---------- small helpers ---------- */
/* Copy at most capacity-1 bytes, cut on a UTF-8 character boundary. */
static void copy_utf8(char *out,size_t capacity,const char *in)
{
    size_t n=in?strlen(in):0;
    if(n>=capacity){n=capacity-1;while(n&&((unsigned char)in[n]&0xc0)==0x80)--n;}
    if(n) memcpy(out,in,n);
    out[n]=0;
}
/* Games of other providers launch through ProviderOps.launch_prepare (DESIGN_H 1.4 step 7, with Epic). */
#define FOREIGN_PROVIDER I18N_MOD_LAUNCH_REASON_FOREIGN
#define NO_REASON I18N_KEY_COUNT
/* A failure with its detail as a code (report->reason_code, resolved by the UI) and, deprecated, the built-in Polish
 * text in report->reason (worker thread: never the active catalogue). The first detail wins. */
static int fail_code(GameLaunchReport *r,int error,int sys,const I18nCode *reason)
{
    r->error=error;r->sys_errno=sys;
    if(reason&&i18n_code_ok(reason)&&!r->reason[0]&&!r->reason_code.id){
        r->reason_code=*reason;(void)i18n_code_builtin(I18N_LANG_PL,reason,r->reason,sizeof(r->reason));
    }
    diag_emit(DIAG_RUNTIME_FAILED,DIAG_STAGE+r->stage,error);
    errno=sys?sys:EINVAL;
    return -1;
}
static int fail(GameLaunchReport *r,int error,int sys,unsigned reason)
{
    I18nCode c;i18n_code_set(&c,reason);
    return fail_code(r,error,sys,&c);
}
static int access_failure(GameLaunchReport *r,int access){
    if(access==STEAM_ACCESS_BLOCKED)return fail(r,GAME_LAUNCH_E_REFUSED,EBUSY,I18N_FAMILY_BLOCKED);
    if(access==STEAM_ACCESS_UNKNOWN)return fail(r,GAME_LAUNCH_E_OFFLINE,ENOTCONN,I18N_FAMILY_UNKNOWN);
    return fail(r,GAME_LAUNCH_E_LICENSE,EACCES,I18N_FAMILY_LOST);
}
/* The profile's compatibility note as the detail: its code, a note without a code (free text of an older record) as it is,
 * else the fallback key (NO_REASON: none). */
static int fail_note(GameLaunchReport *r,int error,int sys,const GameProfile *p,unsigned fallback)
{
    I18nCode c;
    if(game_note_code(&p->compat_code,&c)){
        if(p->compat_note[0]){i18n_code_set(&c,I18N_MOD_LAUNCH_REASON_NOTE_TEXT);i18n_code_str(&c,"text",p->compat_note);}
        else i18n_code_set(&c,fallback);
    }
    return fail_code(r,error,sys,&c);
}
static void stage(const GameLaunchOps *o,GameLaunchReport *r,int s)
{
    r->stage=s;diag_emit(DIAG_RUNTIME_STAGE,DIAG_STAGE+s,0);
    if(o->progress) o->progress(o->context,s,0,0);
}
static int cancelled(atomic_int *c){return c&&atomic_load(c);}
static int ieq(const char *a,const char *b)
{
    for(;*a&&*b;++a,++b){char x=*a>='A'&&*a<='Z'?(char)(*a|32):*a,y=*b>='A'&&*b<='Z'?(char)(*b|32):*b;if(x!=y)return 0;}
    return !*a&&!*b;
}
static int ends_ci(const char *s,const char *suffix)
{
    size_t n=strlen(s),k=strlen(suffix);
    return n>=k&&ieq(s+n-k,suffix);
}
static const char *leaf(const char *p){const char *s=strrchr(p,'/');return s?s+1:p;}
#define HANDOFF_FILE ".ps5steam-handoff"          /* in the prefix: the program a launcher started (Wine 1069) */
#define HANDOFF_DIR_FILE ".ps5steam-handoff-dir"  /* game folder, plus the expected EXE on a temporary AoW3 launch */
#define HANDOFF_EPIC_FILE ".ps5steam-handoff-epic" /* in the prefix: "<start file>\n<0|1>\n" - the handed program, and whether its
                                                  * launcher gave it Epic's account words (Amnesia: no; Epic adds them only to its own) */
#define UNWRAP_ORIG ".ps5steam-orig"   /* the original program of an in-place unwrap (Unity games) */
/* "<stem>_Data" (any letter case) is a folder next to the program exe (install-relative, '/'): a Unity player, which finds its
 * data by its own file name, so a SteamStub-free copy under another name cannot start ("There should be '<copy>_Data' folder"). */
static int unity_data_dir(const char *game,const char *exe)
{
    char dir[PATH],want[PATH];const char *slash=strrchr(exe,'/'),*base=slash?slash+1:exe;size_t n=strlen(base);
    if(n<5||strcasecmp(base+n-4,".exe"))return 0;
    if(snprintf(want,sizeof(want),"%.*s_Data",(int)(n-4),base)>=(int)sizeof(want))return 0;
    if(slash?snprintf(dir,sizeof(dir),"%s/%.*s",game,(int)(slash-exe),exe)>=(int)sizeof(dir):snprintf(dir,sizeof(dir),"%s",game)>=(int)sizeof(dir))return 0;
    DIR *d=opendir(dir);if(!d)return 0;
    struct dirent *e;int found=0;
    while(!found&&(e=readdir(d))){
        if(strcasecmp(e->d_name,want))continue;
        char path[PATH];struct stat st;
        found=snprintf(path,sizeof(path),"%s/%s",dir,e->d_name)<(int)sizeof(path)&&!lstat(path,&st)&&S_ISDIR(st.st_mode);
    }
    closedir(d);return found;
}
/* A regular file named `want` (any letter case) in dir: 1 yes, 0 no. */
static int dir_has_ci(const char *dir,const char *want)
{
    DIR *d=opendir(dir);if(!d)return 0;
    struct dirent *e;int found=0;
    while(!found&&(e=readdir(d))){
        if(strcasecmp(e->d_name,want))continue;
        char path[PATH];struct stat st;
        found=snprintf(path,sizeof(path),"%s/%s",dir,e->d_name)<(int)sizeof(path)&&!lstat(path,&st)&&S_ISREG(st.st_mode);
    }
    closedir(d);return found;
}
/* The folder `want` (any letter case) in dir, its path in out: 1 found, 0 not. */
static int subdir_ci(const char *dir,const char *want,char *out,size_t capacity)
{
    DIR *d=opendir(dir);if(!d)return 0;
    struct dirent *e;int found=0;
    while(!found&&(e=readdir(d))){
        if(strcasecmp(e->d_name,want))continue;
        struct stat st;
        found=snprintf(out,capacity,"%s/%s",dir,e->d_name)<(int)capacity&&!lstat(out,&st)&&S_ISDIR(st.st_mode);
    }
    closedir(d);return found;
}
/* An Unreal Engine start file (install-relative "[<Project>/]Binaries/<Platform>/<file>.exe") of a game that ships AccelByte's
 * BlackBox SDK: blackbox-core.dll beside the program or the plugin folder <Project>/Plugins/BlackBoxSDK. Looked up at every
 * start (the files beside the game, not the cached install scan). 1 yes, 0 no. */
static int unreal_blackbox(const char *game,const char *exe)
{
    char rel[STORAGE_PATH_MAX],dir[STORAGE_PATH_MAX],a[STORAGE_PATH_MAX],b[STORAGE_PATH_MAX];
    if(strlen(exe)>=sizeof(rel))return 0;
    copy_utf8(rel,sizeof(rel),exe);char *file=strrchr(rel,'/');if(!file)return 0;
    *file=0;char *platform=strrchr(rel,'/');if(!platform)return 0;
    *platform=0;char *bin=strrchr(rel,'/');if(!ieq(bin?bin+1:rel,"Binaries"))return 0;
    *platform='/';
    if(snprintf(dir,sizeof(dir),"%s/%s",game,rel)>=(int)sizeof(dir))return 0;
    if(dir_has_ci(dir,"blackbox-core.dll"))return 1;
    if(bin)*bin=0;
    if(bin?snprintf(dir,sizeof(dir),"%s/%s",game,rel)>=(int)sizeof(dir):snprintf(dir,sizeof(dir),"%s",game)>=(int)sizeof(dir))return 0;
    return subdir_ci(dir,"Plugins",a,sizeof(a))&&subdir_ci(a,"BlackBoxSDK",b,sizeof(b));
}
/* The arguments name a graphics API of Unreal Engine (-dx11, -d3d11, -dx12, -d3d12, -vulkan, -opengl; any case): 1 yes. */
static int unreal_api_named(const char *args)
{
    static const char *const words[]={"-dx11","-d3d11","-dx12","-d3d12","-vulkan","-opengl"};
    char word[32];
    for(const char *p=args;*p;){
        while(*p==' ')++p;
        size_t n=0;while(p[n]&&p[n]!=' ')++n;
        if(n&&n<sizeof(word)){memcpy(word,p,n);word[n]=0;for(unsigned i=0;i<sizeof(words)/sizeof(*words);++i)if(ieq(word,words[i]))return 1;}
        p+=n;
    }
    return 0;
}
/* The PE entry point of a file is `entry` (an unwrapped copy made by today's rules): 1 yes, 0 no or unreadable. */
static int copy_entry_is(const char *path,uint32_t entry)
{
    unsigned char h[0x400];FILE *f=fopen(path,"rb");if(!f)return 0;
    size_t n=fread(h,1,sizeof(h),f);fclose(f);
    if(n<0x40||h[0]!='M'||h[1]!='Z')return 0;
    uint32_t pe=(uint32_t)h[0x3c]|(uint32_t)h[0x3d]<<8|(uint32_t)h[0x3e]<<16|(uint32_t)h[0x3f]<<24;
    if(pe>n-0x2c||memcmp(h+pe,"PE\0\0",4))return 0;
    const unsigned char *e=h+pe+0x28;
    return ((uint32_t)e[0]|(uint32_t)e[1]<<8|(uint32_t)e[2]<<16|(uint32_t)e[3]<<24)==entry;
}
static int join(char *out,size_t capacity,const char *a,const char *b)
{
    int n=snprintf(out,capacity,"%s/%s",a,b);
    if(n<0||(size_t)n>=capacity){out[0]=0;errno=ENAMETOOLONG;return -1;}
    return 0;
}
static int profile_store(PrivateStore *s)
{
    char dir[PATH];
    if(app_paths_build(APP_PATH_GAME_PROFILES,0,NULL,dir,sizeof(dir))) return -1;
    return game_profile_store_open(s,dir);
}
/* 0 loaded, 1 none yet (defaults), -1 errno. */
static int profile_load(uint32_t appid,GameProfile *p)
{
    PrivateStore s;
    if(profile_store(&s)) return -1;
    int rc=game_profile_load(&s,appid,p),error=errno;
    private_store_close(&s);errno=error;return rc;
}
/* Read-modify-write of the stored profile under the store lock (profiles.lock): every
 * writer reloads the newest record and changes only the fields it owns, so a value
 * saved meanwhile by another writer (the player's choice in the editor) is never
 * replaced by an older copy. The launch owns the detection, the status
 * (compatibility unless overridden, DRM), last played and the unwrapped copy; the
 * player owns the overrides and what they cover, the controls and the graphics and
 * DirectDraw choices. *out (may be ctx) = the record saved. 0 or -1 errno. */
typedef void (*ProfileMerge)(GameProfile *stored,const void *ctx);
static int profile_update(uint32_t appid,ProfileMerge merge,const void *ctx,GameProfile *out)
{
    PrivateStore s;
    if(profile_store(&s)) return -1;
    GameProfile *q=memory_calloc(1,sizeof(*q));
    int rc=q?game_profile_load(&s,appid,q):(errno=ENOMEM,-1),error=errno;
    if(rc>=0){merge(q,ctx);rc=game_profile_save(&s,q);error=errno;if(!rc&&out)*out=*q;}
    private_store_close(&s);
    if(q){memset(q,0,sizeof(*q));memory_free(q);}
    errno=error;return rc<0?-1:0;
}
/* Launch (stage 4): the new detection and status; values the player did not choose follow it. */
static int handoff_recorded(uint32_t appid,const GameProfile *p,int *missing);
static int handoff_blocked(int role){return role==PE_ROLE_TOOL||role==PE_ROLE_ANTICHEAT;}
static uint32_t handoff_repair_bits(const GameProfile *p,const char *detected)
{
    const uint32_t launch=GAME_OVERRIDE_EXECUTABLE|GAME_OVERRIDE_ARGUMENTS|GAME_OVERRIDE_WORKING_DIR;
    if(!(p->overrides&GAME_OVERRIDE_EXECUTABLE)||p->executable_picked||!ends_ci(p->executable,".exe")||
       !detected||!*detected||!handoff_blocked(pe_classify_path(p->executable)))return 0;
    int role=pe_classify_path(detected);
    if(handoff_blocked(role))return 0;
    int missing=0;
    if(handoff_recorded(p->appid,p,&missing))return launch;
    if(missing&&role==PE_ROLE_GAME&&(p->overrides&launch)==launch&&pe_crash_reporter_name(p->executable))return launch;
    return 0;
}
static void repair_handoff_override(Work *w,const char *detected)
{
    GameProfile *p=&w->profile;
    uint32_t bits=handoff_repair_bits(p,detected);
    if(!bits)return;
    memcpy(w->handoff_previous,p->executable,sizeof(w->handoff_previous));
    p->overrides&=~bits;   /* game_profile_apply_detection fills these values from the new detection */
}
typedef struct {const Work *work;int *repaired;} DetectionMerge;
static void merge_detection(GameProfile *q,const void *ctx)
{
    const DetectionMerge *merge=ctx;
    const Work *w=merge->work;const GameProfile *p=&w->profile;
    q->detected=p->detected;q->detected_valid=p->detected_valid;q->drm=p->drm;
    memcpy(q->unwrapped,p->unwrapped,sizeof(q->unwrapped));
    uint32_t repair=w->handoff_previous[0]&&!strcmp(q->executable,w->handoff_previous)?
        handoff_repair_bits(q,p->detected.executable):0;
    game_profile_reset_overrides(q,repair);
    *merge->repaired=repair!=0;
    /* The player's executable (unchanged meanwhile): the architecture of its analysed image. */
    if((q->overrides&GAME_OVERRIDE_EXECUTABLE)&&(p->overrides&GAME_OVERRIDE_EXECUTABLE)&&!strcmp(q->executable,p->executable)) q->arch=p->arch;
    if(!(q->overrides&GAME_OVERRIDE_COMPAT)){q->compat=p->compat;q->reason=p->reason;memcpy(q->compat_note,p->compat_note,sizeof(q->compat_note));q->compat_code=p->compat_code;}
}
static void save_detection(Work *w,GameLaunchReport *r)
{
    GameProfile *p=&w->profile;
    int repaired=0;DetectionMerge merge={w,&repaired};
    if(profile_update(p->appid,merge_detection,&merge,p)){
        if(w->handoff_previous[0]){
            diag_emit(DIAG_RUNTIME_FAILED,DIAG_HANDOFF,4);
            if(GAME_ID_PROVIDER(p->appid)==PROVIDER_EPIC){
                r->handoff_detection=p->detected;
                memcpy(r->handoff_previous,w->handoff_previous,sizeof(r->handoff_previous));
            }
        }
    }else if(repaired)diag_emit(DIAG_RUNTIME_STAGE,DIAG_HANDOFF,HANDOFF_DIAG_REPAIRED);
}
/* ---------- "Język gry" (docs/GAME_PROFILES.md) ---------- */
_Static_assert(GAME_LANGUAGE_CHOICES==STEAMWORKS_LANGUAGE_CHOICES,"profile language = settings index");
#define LANGUAGES_MAGIC "PS5LNG1"
#define LANGUAGES_SIZE 16u
#define LANGUAGES_ALL ((1u<<STEAMWORKS_LANGUAGE_COUNT)-1u)
/* <game>/.ps5steam/languages.bin (16 B): magic, u32 mask (steamworks_language_bit), u32 source (GAME_LANGUAGES_*), LE.
 * The game's languages of the last online start, for offline starts and the profile picker. */
static int languages_path(const char *game,char *out,size_t cap){int n=snprintf(out,cap,"%s/" INSTALL_META "/languages.bin",game);return n<0||(size_t)n>=cap?-1:0;}
static int languages_load(const char *game,uint32_t *mask,uint32_t *source)
{
    char path[PATH],*t=NULL;size_t n=0;*mask=*source=0;
    if(languages_path(game,path,sizeof(path))||runtime_read_file(path,LANGUAGES_SIZE,&t,&n)) return -1;
    int ok=n==LANGUAGES_SIZE&&!memcmp(t,LANGUAGES_MAGIC,8);
    if(ok){const unsigned char *b=(const unsigned char *)t;for(int i=3;i>=0;--i){*mask=*mask<<8|b[8+i];*source=*source<<8|b[12+i];}
        *mask&=LANGUAGES_ALL;*source&=GAME_LANGUAGES_APPINFO|GAME_LANGUAGES_DEPOTS;ok=*mask!=0;}
    memory_free(t);if(!ok)*mask=*source=0;
    return ok?0:-1;
}
static void languages_save(const char *game,uint32_t mask,uint32_t source)
{
    char path[PATH];unsigned char b[LANGUAGES_SIZE];uint32_t m=0,s=0;
    if(!mask||languages_path(game,path,sizeof(path))||(!languages_load(game,&m,&s)&&m==mask&&s==source)) return;
    memcpy(b,LANGUAGES_MAGIC,8);for(int i=0;i<4;++i){b[8+i]=(unsigned char)(mask>>8*i);b[12+i]=(unsigned char)(source>>8*i);}
    (void)runtime_write_game_cache(path,b,sizeof(b));   /* best effort: the next online start writes it again */
}
/* Languages of a Steam game: the appinfo list (asked when online) and the language depots; without an answer the list
 * stored by the last online start. 0 = unknown. */
static uint32_t steam_languages(const GameLaunchOps *o,uint32_t appid,const char *game,const SteamAppInstallInfo *info,int online,
                                atomic_int *cancel,uint32_t *source)
{
    uint32_t list=0,depots=info?steamworks_languages_of_depots(info)&LANGUAGES_ALL:0,mask,src,m,st;
    int asked=online&&o->app_languages&&!o->app_languages(o->context,appid,&list,cancel);
    list&=LANGUAGES_ALL;
    if(asked){mask=list|depots;src=(list?GAME_LANGUAGES_APPINFO:0u)|(depots?GAME_LANGUAGES_DEPOTS:0u);languages_save(game,mask,src);}
    else if(!languages_load(game,&m,&st)){mask=m|depots;src=st|(depots?GAME_LANGUAGES_DEPOTS:0u);}
    else{mask=depots;src=depots?GAME_LANGUAGES_DEPOTS:0u;}
    if(source)*source=src;
    return mask;
}
#define STEAM_LOBBY_SWITCH "PW_STEAM_LOBBY"   /* app only: gbe's configs.main.ini, never a runtime or Steam Online option */
/* Value of the profile's [debug] env line NAME=VALUE, NULL if absent. */
static const char *profile_env_value(const GameProfile *p,const char *name)
{
    size_t n=strlen(name);
    for(unsigned i=0;p&&i<p->runtime.env_count&&i<GAME_PROFILE_ENV;++i) if(!strncmp(p->runtime.env[i],name,n)&&p->runtime.env[i][n]=='=') return p->runtime.env[i]+n+1;
    return NULL;
}
/* Item 33a: the game's Steam Input map for gbe (managed, NULL = none; steam_input_load logs the outcome). */
static SteamInputMap *steam_input_map(uint32_t steam_appid,const GameProfile *p,const char *game)
{
    int policy=steam_input_policy(steam_appid,profile_env_value(p,STEAM_INPUT_SWITCH));
    if(policy==STEAM_INPUT_OFF) return NULL;
    SteamInputMap *m=memory_calloc(1,sizeof(*m));
    if(m&&steam_input_load(game,policy,m)!=STEAM_INPUT_R_MAP){memory_free(m);m=NULL;}
    return m;
}
/* Language asked for: the profile's "Język gry", else the settings default (ops->language), else the console's. */
static const char *profile_wanted(const GameLaunchOps *o,const GameProfile *p)
{
    return p&&p->language&&p->language<GAME_LANGUAGE_CHOICES?steamworks_language_choice(p->language):steamworks_language_resolve(o?o->language:NULL);
}
/* Effective language of a launch into the report (+ note and diagnostic, codes only). */
static const char *language_apply(GameLaunchReport *r,const char *wanted,uint32_t supported,uint32_t source)
{
    int reason=0;const char *l=steamworks_language_effective(wanted,supported,&reason);
    copy_utf8(r->language,sizeof(r->language),l);r->language_reason=(uint8_t)reason;
    (void)steamworks_language_note(wanted,l,reason,r->language_note,sizeof(r->language_note));
    diag_emit(DIAG_RUNTIME_STAGE,DIAG_LANGUAGE,reason*4+(int)source);
    return l;
}
static const char *runtime_dir(const GameLaunchOps *o,char *buffer,size_t capacity)
{
    if(o&&o->runtime_dir&&o->runtime_dir[0]) return o->runtime_dir;
    return app_paths_build(APP_PATH_RUNTIME_APP,0,NULL,buffer,capacity)?NULL:buffer;
}
static int profile_exists(uint32_t appid)
{
    char path[PATH];struct stat st;
    return !app_paths_build(APP_PATH_PW_PROFILE,appid,NULL,path,sizeof(path))&&!lstat(path,&st)&&S_ISREG(st.st_mode);
}
static unsigned check_text(int status)
{
    switch(status){
    case RUNTIME_STATUS_MANIFEST:return I18N_MOD_LAUNCH_RUNTIME_MANIFEST;
    case RUNTIME_STATUS_FILE_MISSING:return I18N_MOD_LAUNCH_RUNTIME_MISSING;
    case RUNTIME_STATUS_SIZE:case RUNTIME_STATUS_HASH:return I18N_MOD_LAUNCH_RUNTIME_DAMAGED;
    case RUNTIME_STATUS_EXEC:return I18N_MOD_LAUNCH_RUNTIME_EXEC;
    default:return I18N_MOD_LAUNCH_RUNTIME_READ;
    }
}

/* ---------- prepare ---------- */
/* .exe files and steam_api presence from the stored manifests of the install. */
/* Every entry of the stored manifests of the install: Steam depots (install_manifest_load) or Epic packages
 * (epic_install_manifest_load). Symbolic links are skipped. 0, or -1 when a manifest cannot be read (entries of the
 * manifests before it were visited). */
typedef void (*FileVisit)(void *ctx,const char *name,uint64_t size,int directory);
typedef struct {FileVisit visit;void *ctx;} LocalAdapter;
static int local_visit(void *ctx,const char *relative,unsigned depth,uint64_t size){(void)depth;LocalAdapter *a=ctx;a->visit(a->ctx,relative,size,0);return 0;}
static int each_file(Work *w,FileVisit visit,void *ctx)
{
    /* Local games: the folder itself (bounded read-only walk, links skipped) - there are no manifests. */
    if(GAME_ID_PROVIDER(w->record.appid)==PROVIDER_LOCAL){LocalAdapter a={visit,ctx};return local_games_walk(w->game,local_visit,&a,NULL)<0?-1:0;}
    int epic=GAME_ID_PROVIDER(w->record.appid)==PROVIDER_EPIC||GAME_ID_PROVIDER(w->record.appid)==PROVIDER_GOG;   /* GOG packages: the same stored model */
    for(uint32_t d=0;d<w->record.depot_count&&d<INSTALL_MAX_DEPOTS;++d) {
        if(!w->record.depots[d].manifest_gid) continue;
        if(epic) {
            EpicManifest m;memset(&m,0,sizeof(m));
            if(epic_install_manifest_load(w->game,w->record.depots[d].depot_id,&m)) return -1;
            for(uint32_t i=0;i<m.file_count;++i) if(m.files[i].name&&!m.files[i].link_target) visit(ctx,m.files[i].name,m.files[i].size,0);
            epic_stored_free(&m);continue;
        }
        SteamManifest m;memset(&m,0,sizeof(m));
        if(install_manifest_load(w->game,w->record.depots[d].depot_id,&m)) return -1;
        for(uint32_t i=0;i<m.file_count;++i) {
            const SteamManifestFile *f=&m.files[i];
            if(!f->name||(f->flags&STEAM_FILE_SYMLINK)) continue;
            visit(ctx,f->name,f->size,(f->flags&STEAM_FILE_DIRECTORY)!=0);
        }
        install_manifest_release(&m);
    }
    return 0;
}
typedef struct {Work *w;unsigned n;size_t used;int steam_api;} Collect;
static void collect_one(void *ctx,const char *name,uint64_t size,int directory)
{
    Collect *c=ctx;Work *w=c->w;
    if(directory) return;
    const char *base=leaf(name);
    if(ieq(base,"steam_api.dll")||ieq(base,"steam_api64.dll")) c->steam_api=1;
    /* A bundled DirectDraw wrapper renders through wined3d/OpenGL (seen with Kao 2000). */
    if(ieq(base,"ddraw.dll")) w->shipped|=PE_IMPORT_DDRAW;
    /* Native DualSense signals (default pad of the game): SDL2/SDL3, Sony's libScePad, Unity Input System, Rewired.
     * Only libScePad counts by name; the others are read by content_hints (the DualSense support of that build). */
    uint32_t sdl=(uint32_t)pe_import_flags_for_name(base)&(PE_IMPORT_SDL|PE_IMPORT_SCE_PAD);
    int kind=sdl&PE_IMPORT_SDL?MARKER_SDL:0;
    w->shipped|=sdl;
    if(ieq(base,"Unity.InputSystem.dll")){w->shipped|=PE_HINT_UNITY_INPUT;kind=MARKER_UNITY;}
    if(ieq(base,"Rewired_Core.dll")){w->shipped|=PE_HINT_REWIRED;kind=MARKER_REWIRED;}
    /* The D3D12 Agility SDK (D3D12Core.dll beside the game): Direct3D 12 without an import. */
    if(ieq(base,"D3D12Core.dll")) w->shipped|=PE_HINT_D3D12;
    if(kind&&w->marker_count<GAME_LAUNCH_MARKER_FILES&&strlen(name)<PE_PATH_MAX) {
        w->marker_kind[w->marker_count]=(uint8_t)kind;memcpy(w->marker_path[w->marker_count],name,strlen(name)+1);++w->marker_count;
    }
    size_t k=strlen(name);
    /* Besides the programs, what tells a Unity player from its bootstrap (pe_launch_instead): UnityPlayer.dll and the data
     * files of a "<stem>_Data" folder (non-.exe entries; every user of the list looks at .exe files only). */
    int unity=ieq(base,"UnityPlayer.dll")||ieq(base,"globalgamemanagers")||ieq(base,"data.unity3d")||ieq(base,"mainData");
    if((!ends_ci(name,".exe")&&!unity)||k>=PE_PATH_MAX||c->n>=GAME_LAUNCH_EXE_MAX||c->used+k+1>sizeof(w->arena)) return;
    memcpy(w->arena+c->used,name,k+1);w->files[c->n].path=w->arena+c->used;w->files[c->n].size=size;c->used+=k+1;++c->n;
}
/* O8 (docs/GAME_LAUNCH.md "Wykaz plików startowych"): what collect_one keeps (programs + Unity markers with sizes, steam_api,
 * the PE_* hints by name, the content-hint libraries) is a pure function of the stored manifests and of this build's code, so
 * it is kept in <game>/.ps5steam/startfiles.bin and used again while its key matches. Key (SHA-256): this build's id (any other
 * build rebuilds: collect_one may have changed), the list limits, the game id, every depot of the install record (id, installed
 * and target manifest, bytes) and the stat of every stored manifest file (device, inode, size, mtime and ctime in ns): a new or
 * repaired manifest is written by an atomic replace (new inode, times), so a stale list cannot match. Any doubt -> no key: local
 * games (their folder itself is walked; a file added anywhere would not show in a cheap key), a record without manifests, a
 * manifest that cannot be stat'ed. The file: magic, key, counts, entries, names, markers, SHA-256 of all before it; any size,
 * bound, string or digest error is a miss (rebuilt and written again). Bounded by START_FILES_MAX. */
#define START_FILES_MAGIC "PS5SFL1"
#define START_FILES_MAX (8u+32u+20u+GAME_LAUNCH_EXE_MAX*12u+GAME_LAUNCH_EXE_ARENA+GAME_LAUNCH_MARKER_FILES*(3u+PE_PATH_MAX)+32u)
static uint64_t mono_ms(void){struct timespec t;if(clock_gettime(CLOCK_MONOTONIC,&t))return 0;return (uint64_t)t.tv_sec*1000u+(uint64_t)t.tv_nsec/1000000u;}
static int start_files_path(const char *game,char *out,size_t cap){int n=snprintf(out,cap,"%s/" INSTALL_META "/startfiles.bin",game);return n<0||(size_t)n>=cap?-1:0;}
static void key_stat(RuntimeSha256 *c,const struct stat *st)
{
    int64_t v[7]={(int64_t)st->st_dev,(int64_t)st->st_ino,(int64_t)st->st_size,
#if defined(__APPLE__)
        (int64_t)st->st_mtimespec.tv_sec,(int64_t)st->st_mtimespec.tv_nsec,(int64_t)st->st_ctimespec.tv_sec,(int64_t)st->st_ctimespec.tv_nsec};
#else
        (int64_t)st->st_mtim.tv_sec,(int64_t)st->st_mtim.tv_nsec,(int64_t)st->st_ctim.tv_sec,(int64_t)st->st_ctim.tv_nsec};
#endif
    runtime_sha256_update(c,v,sizeof(v));
}
/* 0 key made, -1 no key (no caching for this launch). 1.4.5 review: only on the console's own storage (record target internal,
 * not an exFAT/FAT file system): removable storage gives no reliable snapshot of the manifests; and only with a real
 * <game>/.ps5steam folder (never a link). */
static int start_files_key(const Work *w,unsigned char key[32])
{
    uint32_t appid=w->record.appid,provider=GAME_ID_PROVIDER(appid),n=w->record.depot_count;
    if(provider==PROVIDER_LOCAL||!n||n>INSTALL_MAX_DEPOTS||w->record.target_id!=STORAGE_ID_INTERNAL) return -1;
    int fs=app_paths_fs_class_of(w->game);
    if(fs==APP_FS_EXFAT||fs==APP_FS_MSDOSFS||fs==APP_FS_UNKNOWN) return -1;
    {char meta[PATH];struct stat st;if(join(meta,sizeof(meta),w->game,INSTALL_META)||lstat(meta,&st)||!S_ISDIR(st.st_mode)) return -1;}
    RuntimeSha256 c;runtime_sha256_init(&c);
    static const char tag[]="ps5pcgl-start-files/1 " PS5PCGL_BUILD_ID;runtime_sha256_update(&c,tag,sizeof(tag));
    uint32_t head[7]={GAME_LAUNCH_EXE_MAX,GAME_LAUNCH_EXE_ARENA,GAME_LAUNCH_MARKER_FILES,PE_PATH_MAX,appid,provider,n};runtime_sha256_update(&c,head,sizeof(head));
    unsigned manifests=0;
    for(uint32_t d=0;d<n;++d) {
        const InstallDepot *x=&w->record.depots[d];
        uint64_t v[4]={x->depot_id,x->manifest_gid,x->target_gid,x->size};runtime_sha256_update(&c,v,sizeof(v));
        if(!x->manifest_gid) continue;
        char path[PATH];struct stat st;int k=provider==PROVIDER_EPIC||provider==PROVIDER_GOG?
            snprintf(path,sizeof(path),"%s/" INSTALL_META "/%s-manifest-%u.bin",w->game,GAME_ID_PROVIDER(x->depot_id)==PROVIDER_GOG?"gog":"epic",(unsigned)x->depot_id):
            snprintf(path,sizeof(path),"%s/" INSTALL_META "/manifest-%u.bin",w->game,(unsigned)x->depot_id);
        if(k<0||(size_t)k>=sizeof(path)||lstat(path,&st)||!S_ISREG(st.st_mode)) return -1;   /* not where the loaders read it: no key */
        key_stat(&c,&st);++manifests;
    }
    if(!manifests) return -1;
    runtime_sha256_final(&c,key);return 0;
}
static void put_bytes(unsigned char *b,size_t *at,const void *v,size_t n){memcpy(b+*at,v,n);*at+=n;}
static int start_files_save(const Work *w,const unsigned char key[32],unsigned count,size_t used,int steam_api)
{
    char path[PATH];if(start_files_path(w->game,path,sizeof(path))){errno=ENAMETOOLONG;return -1;}
    unsigned char *b=memory_alloc(START_FILES_MAX);if(!b) return -1;
    size_t at=0;uint32_t head[5]={count,(uint32_t)used,w->shipped,steam_api?1u:0u,w->marker_count};
    put_bytes(b,&at,START_FILES_MAGIC,8);put_bytes(b,&at,key,32);put_bytes(b,&at,head,sizeof(head));
    for(unsigned i=0;i<count;++i){uint64_t size=w->files[i].size;uint32_t off=(uint32_t)(w->files[i].path-w->arena);put_bytes(b,&at,&size,8);put_bytes(b,&at,&off,4);}
    put_bytes(b,&at,w->arena,used);
    for(unsigned i=0;i<w->marker_count&&i<GAME_LAUNCH_MARKER_FILES;++i){
        uint16_t k=(uint16_t)strnlen(w->marker_path[i],PE_PATH_MAX-1);put_bytes(b,&at,&w->marker_kind[i],1);put_bytes(b,&at,&k,2);put_bytes(b,&at,w->marker_path[i],k);}
    unsigned char d[32];runtime_sha256(b,at,d);put_bytes(b,&at,d,32);
    int rc=runtime_write_atomic(path,b,at,0600)<0?-1:0,error=errno;memory_free(b);errno=error;return rc;
}
/* 1.4.5 review: a kept name is used only when it passes the install plan's name rules (storage_relative_path_check: no "..",
 * no absolute path, valid components) and is a regular file inside the game folder reached without any link. */
static int start_file_present(const char *game,const char *rel)
{
    if(storage_relative_path_check(rel)!=STORAGE_NAME_OK) return 0;
    char path[PATH];size_t base=strlen(game);struct stat st;
    if(join(path,sizeof(path),game,rel)) return 0;
    for(size_t i=base+1;path[i];++i) if(path[i]=='/'){path[i]=0;int ok=!lstat(path,&st)&&S_ISDIR(st.st_mode);path[i]='/';if(!ok) return 0;}
    return !lstat(path,&st)&&S_ISREG(st.st_mode);
}
#ifdef GAME_LAUNCH_TEST
static void (*start_files_between)(const char *game);
void game_launch_start_files_hook_for_test(void (*fn)(const char *game)){start_files_between=fn;}
#endif
/* 0 the kept list is in w (files, arena, hints, markers), 1 miss (absent, another key, damaged: rebuilt), -1 errno (read). */
static int start_files_load(Work *w,const unsigned char key[32],unsigned *count,int *steam_api)
{
    char path[PATH],*text=NULL;size_t n=0;if(start_files_path(w->game,path,sizeof(path))) return 1;
    int rc=runtime_read_file(path,START_FILES_MAX,&text,&n);
    if(rc) return rc==1||errno==EFBIG?1:-1;
    const unsigned char *b=(const unsigned char *)text;uint32_t head[5];size_t at=60;unsigned char d[32];int ok=n>=60+32;
    if(ok){runtime_sha256(b,n-32,d);ok=!memcmp(b,START_FILES_MAGIC,8)&&!memcmp(b+8,key,32)&&!memcmp(d,b+n-32,32);}
    if(ok){memcpy(head,b+40,sizeof(head));ok=head[0]<=GAME_LAUNCH_EXE_MAX&&head[1]<=sizeof(w->arena)&&head[3]<=1&&head[4]<=GAME_LAUNCH_MARKER_FILES&&
                                             (uint64_t)head[0]*12u+head[1]<=n-32-at;}
    if(ok){
        const unsigned char *names=b+at+(size_t)head[0]*12u;
        memcpy(w->arena,names,head[1]);
        if(head[1]&&w->arena[head[1]-1]) ok=0;   /* every name ends inside the arena */
        for(uint32_t i=0;ok&&i<head[0];++i){
            uint64_t size;uint32_t off;memcpy(&size,b+at+12u*i,8);memcpy(&off,b+at+12u*i+8,4);
            if(off>=head[1]||strnlen(w->arena+off,head[1]-off)>=PE_PATH_MAX){ok=0;break;}
            w->files[i].path=w->arena+off;w->files[i].size=size;
        }
        at+=(size_t)head[0]*12u+head[1];
        for(uint32_t i=0;ok&&i<head[4];++i){
            uint16_t k;if(at+3>n-32){ok=0;break;}
            uint8_t kind=b[at];memcpy(&k,b+at+1,2);at+=3;
            if(kind<MARKER_SDL||kind>MARKER_REWIRED||!k||k>=PE_PATH_MAX||at+k>n-32||memchr(b+at,0,k)){ok=0;break;}
            w->marker_kind[i]=kind;memcpy(w->marker_path[i],b+at,k);w->marker_path[i][k]=0;at+=k;
        }
        ok=ok&&at==n-32;
        for(uint32_t i=0;ok&&i<head[0];++i) ok=start_file_present(w->game,w->files[i].path);
        for(uint32_t i=0;ok&&i<head[4];++i) ok=start_file_present(w->game,w->marker_path[i]);
    }
    if(ok){*count=head[0];w->shipped=head[2];*steam_api=(int)head[3];w->marker_count=head[4];}
    else{w->marker_count=0;w->shipped=0;}
    memory_free(text);return ok?0:1;
}
static int collect_files(Work *w,unsigned *count,int *steam_api)
{
    uint64_t t0=mono_ms();unsigned char key[32];int keyed=start_files_key(w,key)==0,kept=1;
    if(keyed){
#ifdef GAME_LAUNCH_TEST
        if(start_files_between) start_files_between(w->game);
#endif
        int lr=start_files_load(w,key,count,steam_api);
        /* 1.4.5 review: the manifests must still be the ones of the key once the list is read (a replacement meanwhile: miss) */
        unsigned char again[32];
        if(!lr&&(start_files_key(w,again)||memcmp(again,key,32))){lr=1;keyed=start_files_key(w,key)==0;}
        if(!lr){diag_emit(DIAG_RUNTIME_STAGE,DIAG_START_FILES,1);diag_emit(DIAG_RUNTIME_STAGE,DIAG_START_FILES_MS,(int)(mono_ms()-t0));return 0;}
        if(lr<0) diag_emit(DIAG_RUNTIME_FAILED,DIAG_START_FILES,errno);
    }
    Collect c={w,0,0,0};*steam_api=0;w->shipped=0;w->marker_count=0;
    int rc=each_file(w,collect_one,&c);
    *steam_api=c.steam_api;*count=c.n;
    if(!rc&&keyed) kept=!start_files_save(w,key,c.n,c.used,c.steam_api);
    if(!rc){diag_emit(DIAG_RUNTIME_STAGE,DIAG_START_FILES,!keyed?3:kept?2:4);diag_emit(DIAG_RUNTIME_STAGE,DIAG_START_FILES_MS,(int)(mono_ms()-t0));}
    return rc;
}
typedef struct {const GameLaunchOps *o;atomic_int *cancel;} PrefixContext;
static int prefix_progress(void *context,const RuntimePrefixProgress *p)
{
    PrefixContext *c=context;
    if(c->o->progress) c->o->progress(c->o->context,GAME_LAUNCH_STAGE_PREFIX,p->bytes_done,p->bytes_total);
    return cancelled(c->cancel);
}
/* Stage 7 (every provider), M1 (docs/RUNTIME_INTEGRATION_19.md): with base_layers the runtime's base layer of this version is
 * installed first when the prefix is new (a new game, or "Reset Windows" moved the old one away: prefix_reset_pending) or
 * already thin; then a new prefix is made thin and a thin one stays thin. Without the capability, or when the layer cannot
 * be installed, every prefix is (or becomes) thick as before. 0 or -1 errno (the caller maps it to a launch error). */
static int prefix_stage(const GameLaunchOps *o,Work *w,GameLaunchReport *r,atomic_int *cancel)
{
    PrefixContext pc={o,cancel};unsigned flags=0;char thin_version[32],base[PATH];struct stat st;
    if((r->caps&RUNTIME_CAP_BASE_LAYERS)&&!app_paths_build(APP_PATH_PW_BASE,0,NULL,base,sizeof(base))) {
        int fresh=lstat(w->prefix,&st)!=0||prefix_reset_pending(w->prefix)==1,thin=runtime_prefix_thin(w->prefix,thin_version)==1;
        if(fresh||thin) {
            /* O11: the background job (runtime_base_background_start) may hold the layer's slot: waited for (its bytes shown),
             * then the marker makes this "already"; after a failed/cancelled job this install resumes it. */
            RuntimePrefixProgress lp;int waited=0;
            if(runtime_base_shared(w->tmpl,base,r->runtime_version,prefix_progress,&pc,&lp,&waited)==0){
                flags=RUNTIME_PREFIX_THIN_OK|(fresh?RUNTIME_PREFIX_THIN_NEW:0u);diag_emit(DIAG_RUNTIME_STAGE,DIAG_BASE_LAYER,lp.already?(waited?7:2):1);}
            else{int error=errno;if(error==ECANCELED)return -1;diag_emit(DIAG_RUNTIME_FAILED,DIAG_BASE_LAYER,error);}
        }
    }
    int was_thin=runtime_prefix_thin(w->prefix,thin_version)==1;
    if(runtime_prefix_prepare_layout(w->tmpl,w->prefix,r->runtime_version,flags,prefix_progress,&pc,&r->prefix)) return -1;
    if(r->prefix.thin) diag_emit(DIAG_RUNTIME_STAGE,DIAG_BASE_LAYER,was_thin?4:3);
    else if(was_thin) diag_emit(DIAG_RUNTIME_STAGE,DIAG_BASE_LAYER,5);
    return 0;
}
/* M1 [prefix] base lines (capability base_layers): the runtime's layer for a thin prefix whose layer is ready, then the shared
 * redist pool when it exists (MFC/PhysX of owned games' installers for every game, thick prefixes too). Stateless (the Epic
 * start renders the profile again with a fresh Work): read from the prefix stamp and the layer marker. */
static void base_lines(uint32_t appid,uint32_t caps,RuntimeLaunchSpec *s)
{
    char prefix[PATH],base[PATH],dir[PATH],v[32];struct stat st;
    s->base_count=0;
    if(!(caps&RUNTIME_CAP_BASE_LAYERS)||app_paths_build(APP_PATH_PW_PREFIX,appid,NULL,prefix,sizeof(prefix))) return;
    if(runtime_prefix_thin(prefix,v)==1&&!app_paths_build(APP_PATH_PW_BASE,0,NULL,base,sizeof(base))&&runtime_base_ready(base,v)==1&&
       snprintf(dir,sizeof(dir),"%s/%s/windows",base,v)<(int)sizeof(dir)&&runtime_profile_path_ok(dir,RUNTIME_BASE_PATH))
        copy_utf8(s->base[s->base_count++],RUNTIME_BASE_PATH,dir);
    if(!app_paths_build(APP_PATH_PW_REDIST,0,NULL,dir,sizeof(dir))&&!stat(dir,&st)&&S_ISDIR(st.st_mode)&&runtime_profile_path_ok(dir,RUNTIME_BASE_PATH))
        copy_utf8(s->base[s->base_count++],RUNTIME_BASE_PATH,dir);
}
/* Catalogue texts for the title in the app's language (worker thread: the built-in table of the active language, English for
 * a community catalogue; docs/I18N.md). A text the title would refuse stays "" (its own English). */
static void title_text(char *out,size_t capacity,unsigned key)
{
    const char *t=i18n_builtin_text(i18n_builtin_language(),key);
    out[0]=0;if(t&&runtime_profile_text_ok(t,capacity)) copy_utf8(out,capacity,t);
}
/* M2/M3 sections of the runtime .19 profile (capabilities memory_guard, overlay, audio_surround, refresh_120, players4). */
static void runtime19_spec(uint32_t appid,uint32_t caps,const GameProfile *p,int refresh_120,RuntimeLaunchSpec *s,GameLaunchReport *r)
{
    static const unsigned short overlay_keys[RUNTIME_OVERLAY_TEXTS]={I18N_OVERLAY_TITLE,I18N_OVERLAY_EXIT,I18N_OVERLAY_STATISTICS,I18N_OVERLAY_CONTROLLER,
        I18N_OVERLAY_MOUSE,I18N_OVERLAY_KEYBOARD,I18N_OVERLAY_CLOSE,I18N_OVERLAY_ON,I18N_OVERLAY_OFF,I18N_OVERLAY_FPS,I18N_OVERLAY_FRAME_TIME,
        I18N_OVERLAY_GPU,I18N_OVERLAY_MEMORY,I18N_OVERLAY_FREE,I18N_OVERLAY_MODE_XINPUT,I18N_OVERLAY_MODE_MIXED,I18N_OVERLAY_MODE_KEYBOARD,
        I18N_OVERLAY_MODE_DUALSENSE,I18N_OVERLAY_MODE_PLAYSTATION,I18N_OVERLAY_MODE_LOCKED,I18N_OVERLAY_BACK,I18N_OVERLAY_KEY_SHIFT,
        I18N_OVERLAY_KEY_SPACE,I18N_OVERLAY_KEY_BACKSPACE,I18N_OVERLAY_KEY_ENTER,I18N_OVERLAY_KEYBOARD_HINT};
    static const unsigned short guard_keys[RUNTIME_GUARD_TEXTS]={I18N_GUARD_WARN,I18N_GUARD_CLOSE,I18N_GUARD_STALL};
    s->players=p->players>1&&p->players<=RUNTIME_PLAYERS_MAX?p->players:0;
    s->speakers=p->audio==GAME_AUDIO_51?6:p->audio==GAME_AUDIO_71?8:0;
    /* 1.4.4: Domyślne follows Ustawienia; off or a runtime without refresh_120: no line (60 Hz) - and so no 40 fps either */
    s->refresh=(caps&RUNTIME_CAP_REFRESH_120)&&game_refresh_effective_120(p->refresh,refresh_120)?120:0;
    /* M2: the guard is on in every game of a runtime that has it (its defaults: MihawkOS marks, 180 s without a frame); the
     * profile turns the memory marks off or changes the frame time; the state file tells the app why the title closed it. */
    if(caps&RUNTIME_CAP_MEMORY_GUARD) {
        char dir[PATH],path[PATH],stem[GAME_ID_STEM_MAX];
        s->guard=1;s->guard_memory=p->guard!=GAME_GUARD_OFF;
        if(p->no_frame!=GAME_NO_FRAME_DEFAULT) s->guard_no_frame_s=(uint16_t)game_no_frame_seconds(p->no_frame);
        if(!app_paths_build(APP_PATH_PW_STATE,0,NULL,dir,sizeof(dir))&&game_id_stem(appid,stem,sizeof(stem))>0&&
           snprintf(path,sizeof(path),"%s/%s.state",dir,stem)<(int)sizeof(path)&&runtime_profile_path_ok(path,RUNTIME_GUARD_PATH)&&!app_paths_mkdirs(dir,0777)) {
            (void)chmod(dir,0777);(void)unlink(path);   /* a state file of an earlier session must not speak for this one */
            copy_utf8(s->guard_state,sizeof(s->guard_state),path);
        }
        for(unsigned i=0;i<RUNTIME_GUARD_TEXTS;++i) title_text(s->guard_text[i],RUNTIME_GUARD_TEXT,guard_keys[i]);
    }
    /* M3: "Nakładka w grze" - automatic = on where the title can draw it: DXVK (Direct3D 8-11) on every runtime with the menu;
     * from runtime .37 (capability hud, which arrived with fork 0110's menu on VideoOut's cursor) every API. Off stays off. */
    if((caps&RUNTIME_CAP_OVERLAY)&&game_overlay_enabled(p->overlay,s->graphics==RUNTIME_GFX_DXVK,caps&RUNTIME_CAP_HUD,s->env,s->env_count)) {
        s->overlay=1;r->menu=1;
        for(unsigned i=0;i<RUNTIME_OVERLAY_TEXTS;++i) title_text(s->overlay_text[i],RUNTIME_OVERLAY_TEXT,overlay_keys[i]);
    }
    /* R1 (runtime .20, docs/RUNTIME_20.md section 0): the stall overlay's words in the app language ({time} stays for the
     * title); a text the title would refuse stays "" (its English). */
    if(caps&RUNTIME_CAP_STALL_TEXT) {
        static const unsigned short stall_keys[RUNTIME_STALL_TEXTS]={I18N_STALL_FIRST,I18N_STALL_FIRST_NOTE,I18N_STALL_FROZEN,I18N_STALL_CLOSE,I18N_STALL_CLOSE_MENU,I18N_STALL_HINT};
        unsigned count=r->stall_hint?RUNTIME_STALL_TEXTS:RUNTIME_STALL_HINT;
        for(unsigned i=0;i<count;++i){const char *t=i18n_builtin_text(i18n_builtin_language(),stall_keys[i]);
            s->stall_text[i][0]=0;if(t&&runtime_stall_text_ok(i,t)) copy_utf8(s->stall_text[i],RUNTIME_STALL_TEXT,t);}
    }
    /* R2 (runtime .20, docs/RUNTIME_20.md section 0.2): every game's web addresses (winebrowser) as a QR code, with the words
     * in the app language ({code} stays for the title); a text the title would refuse stays "" (its English). */
    if(caps&RUNTIME_CAP_URL_OPEN) {
        static const unsigned short url_keys[RUNTIME_URL_TEXTS]={I18N_URL_TITLE,I18N_URL_SCAN,I18N_URL_CODE,I18N_URL_CLOSE};
        s->url_open=1;
        for(unsigned i=0;i<RUNTIME_URL_TEXTS;++i){const char *t=i18n_builtin_text(i18n_builtin_language(),url_keys[i]);
            s->url_text[i][0]=0;if(t&&runtime_url_text_ok(i,t)) copy_utf8(s->url_text[i],RUNTIME_URL_TEXT,t);}
    }
    base_lines(appid,caps,s);
}
enum {ENGINE_RULE_NWJS=1,ENGINE_RULE_FNA=2,ENGINE_RULE_MONOGAME=3,ENGINE_RULE_SIL=4,ENGINE_RULE_XNA=5,ENGINE_RULE_CEF=6,
      ENGINE_RULE_WATCOM=10,ENGINE_RULE_GL_ONLY=11,ENGINE_RULE_RENPY=12};
/* DIAG_SWITCHES bits: what the launch wrote of runtime .23's switches (C36 small sections, C31 safe suspend, C39 helper processes). */
enum {SWITCH_SMALL_SECTIONS=1,SWITCH_SAFE_SUSPEND=2,SWITCH_CHILDREN=4,SWITCH_CHILDREN_NO_RUNTIME=8,SWITCH_CHILDREN_NO_LINE=16,
      SWITCH_CHILDREN_PROCESSES=32,SWITCH_LEFT_OUT=64,SWITCH_HELPER=128,SWITCH_HELPER_LEFT_OUT=256,
      SWITCH_SUD=512,SWITCH_CPU_CORES=1024,SWITCH_DENUVO_LEFT_OUT=2048};   /* 1.4.5: PW_SUD=1, PW_CPU_CORES=N, one of them without a free line */
#define SIL_SCAN_LIMIT (PE_MARKER_SCAN_LIMIT/4)   /* the SIL marker sits in .rdata of a program of a few MiB */
/* NW.js beside the program (install-relative exe): nw.dll / nw_elf.dll (NW.js 0.13+), nw.pak (node-webkit before 0.13: Chromium
 * built into the program), package.nw (the game's own package). Stateless: read at every start (the Epic start too). */
static int nwjs_beside(const char *game,const char *exe)
{
    char rel[PATH],dir[PATH];folder_of(exe,rel,sizeof(rel));
    if(join(dir,sizeof(dir),game,rel[0]?rel:"."))return 0;
    static const char *const files[]={"nw.dll","nw_elf.dll","nw.pak","package.nw"};
    for(unsigned i=0;i<sizeof(files)/sizeof(*files);++i) if(dir_has_ci(dir,files[i])) return 1;
    {char sub[PATH];if(subdir_ci(dir,"package.nw",sub,sizeof(sub)))return 1;}   /* an unpacked package.nw folder */
    return 0;
}
/* Chromium Embedded Framework beside the program (libcef.dll): the app's own Chromium starts helper processes (--type=utility,
 * --type=renderer) as NW.js does. Stateless, every start. The real library alone under our name (CEF_PROXY_REAL_NAME: a sync
 * cut short) counts too, so the next start puts the folder right. */
static int cef_beside(const char *game,const char *exe)
{
    char rel[PATH],dir[PATH];folder_of(exe,rel,sizeof(rel));
    return !join(dir,sizeof(dir),game,rel[0]?rel:".")&&(dir_has_ci(dir,"libcef.dll")||dir_has_ci(dir,CEF_PROXY_REAL_NAME));
}
/* A 32-bit program linked by Watcom: a BEGTEXT or DGROUP section (Playden's PeFacts.watcom). */
static int watcom_image(const PeImage *m){return m->arch==32&&(pe_section_by_name(m,"BEGTEXT")||pe_section_by_name(m,"DGROUP"));}
/* ---------- per-game recipes (night 2026-11-16, PEERS A24; docs/GAME_PROFILES.md 2f) ----------
 * Settings of games we know, given at every start unless the player chose otherwise. Data from PC5 v2.3.13 (bornaradusin/PC5
 * fb458e5, LGPL-2.1+: title/pc5_library.c recipes[] and known_games[], title/pc5_game.c program_versions[] and installer_keys[])
 * and prospero-win-profiles 2db551b (mpereiraesaa, MIT: profiles/gtaiv.profile, blackmesa.profile, gta-san-andreas.profile and
 * their recipes/<name>.yml) - data and ideas, the code is ours. A recipe matches the start file's name (any case), a file beside
 * it, or a Steam app id. RECIPE_* bits say what a launch took (diagnostic DIAG_RECIPE: bits, never names). */
enum {RECIPE_GRAPHICS=1,RECIPE_MEMORY=2,RECIPE_DXVK=4,RECIPE_ARGUMENTS=8,RECIPE_WINDOWS=16,RECIPE_FILE=32,RECIPE_KEYS=64,RECIPE_WINED3D=128,RECIPE_VIEW=256,
      RECIPE_ENV=512};
enum {RECIPE_KEYS_NONE,RECIPE_KEYS_PES6};
#define GAME_DXVK_MEMORY_MIB 4096u    /* DXGI device memory of a DXVK game (PC5 2.1.2): games sized textures to 8 GiB otherwise */
#define GAME_DXVK_MEMORY_MIN 2048u
#define GAME_DXVK_MEMORY_MAX 6144u
#define DXVK_CONF_FILE "drive_c/.ps5pcgl-dxvk.conf"   /* in the prefix (C:): the recipe's DXVK options + the game's own dxvk.conf */
#define DXVK_CONF_ENV "DXVK_CONFIG_FILE=C:/.ps5pcgl-dxvk.conf"   /* the same file as DXVK opens it (Windows path, any prefix) */
#define DXVK_CONF_LIMIT (64u*1024u)
/* 1.4.5: traits of a start file whose name alone is too generic (Death Stranding's ds.exe): PE arch (0 any), file size in MiB
 * (min..max), and a text its version resource's ProductName or FileDescription holds (any case). */
typedef struct {uint8_t arch;uint16_t min_mib,max_mib;const char *product;} RecipeExe;
typedef struct {
    uint32_t steam_appid;     /* 0: none; else a Steam game of this app id matches too */
    const char *program;      /* start file name (any case), NULL: any */
    const char *beside;       /* a file beside the start file (any case), NULL: none needed */
    uint8_t graphics;         /* RUNTIME_GFX_* unless the player chose the graphics, 0 (AUTO): the detection */
    uint16_t dxvk_mib;        /* DXGI device memory of DXVK (GAME_DXVK_MEMORY_MIN..MAX), 0: GAME_DXVK_MEMORY_MIB */
    const char *dxvk;         /* dxvk.conf lines ('\n' between them), NULL: none */
    const char *arguments;    /* words added unless the arguments have them */
    const char *windows;      /* Windows version Wine reports to the program (HKCU\Software\Wine\AppDefaults\<program>) */
    const char *file,*text;   /* written beside the start file when missing ({width} {height}: the desktop) */
    uint8_t keys;             /* RECIPE_KEYS_*: an installer's keys */
    const char *wined3d;      /* B27: wined3d's renderer ("vulkan", "no3d") for WINE_D3D_CONFIG, NULL: none. Taken with the runtime's
                               * wine_d3d_config only, never over the player's graphics; a recipe whose graphics is RUNTIME_GFX_WINED3D
                               * is skipped as a whole without it (the game stays as it was on .22). */
    uint8_t view_desktop;     /* 1.2.9: "Widok: Cały pulpit Wine" while the profile says "Okno gry" (the default) */
    const char *env;          /* 1.4.3: env lines "NAME=value" ('\n' between, 1.4.4), each unless the profile names NAME (an older runtime
                               * ignores them), NULL: none */
    const RecipeExe *exe;     /* 1.4.5: the start file's own traits as well (with program), NULL: its name is enough */
} GameRecipe;
/* The two Northlight games (src/remedy_games.h): the second Vulkan driver, the indirect draws of the runtime's own d3d12core.dll,
 * and what each was played with on the console (runtime .44). Alan Wake 2 needs all five slots (no
 * LC_ALL): without the limit its first start, which compiles every shader, runs out of memory while it loads. */
#define CONTROL_ENV "PW_VK_DRIVER=remedy\nVKD3D_INDIRECT_ROOT=1\nDXVK_CONFIG=dxgi.maxDeviceMemory=6144\nPW_CHILDREN=1"
#define ALAN_ENV "PW_VK_DRIVER=remedy\nVKD3D_INDIRECT_ROOT=1\nVKD3D_DISABLE_EXTENSIONS=VK_EXT_mesh_shader\nDXVK_CONFIG=dxgi.maxDeviceMemory=6144\nPW_CHILDREN=1"
#define DS_ENV "PW_PS5_HIGH_RESERVE_SHIFT=1\nPW_PS5_VIRTUAL_LIMIT=1"
/* Death Stranding and its Director's Cut (Decima, a large 64-bit start file): ds.exe named "DEATH STRANDING" in its version
 * resource (an assumption from the Epic build's traits, not checked on a Steam/DC copy - docs/GAME_PROFILES.md). */
static const RecipeExe ds_exe={64,8,2048,"DEATH STRANDING"};
static const char beam_engine[]="BeamNG.drive.x64.exe";
static const char aow3_engine[]="AoW3.exe",aow3_launcher[]="AoW3Launcher.exe";
static const GameRecipe recipes[]={
    /* Age of Wonders III: the offline command of its Qt launcher, as one unit (build_spec). */
    {226840,aow3_engine,NULL,0,0,NULL,"-profile \"GUEST\" -offline",NULL,NULL,NULL,0,NULL,0,NULL,NULL},
    /* CONTROL Resonant (#14), Alan Wake 2 (#12): the engine only, from any library. Skipped as a whole (d3d12_recipe) on a runtime
     * without the two files, with game fixes off, and when the player chose other graphics than Direct3D 12. */
    {0,"CONTROLResonant.exe",NULL,RUNTIME_GFX_D3D12,0,NULL,NULL,NULL,NULL,NULL,0,NULL,0,CONTROL_ENV,NULL},
    {0,"AlanWake2.exe",NULL,RUNTIME_GFX_D3D12,0,NULL,NULL,NULL,NULL,NULL,0,NULL,0,ALAN_ENV,NULL},
    {0,"Deathloop.exe",NULL,RUNTIME_GFX_D3D12,0,NULL,NULL,NULL,NULL,NULL,0,NULL,0,"PW_VK_DRIVER=deathloop\n" DEATHLOOP_TIER "=1\nPW_SUD_FAST=31",NULL},
    /* #8: CrashRpt waits for a handshake the completed CrashSender cannot send. Engine only, never the launcher. */
    {0,beam_engine,"crashrpt.dll",0,0,NULL,"-nocrashreport",NULL,NULL,NULL,0,NULL,0,DS_ENV,NULL},
    /* Grand Theft Auto IV: The Complete Edition (prospero-win-profiles gtaiv: ~55 fps in the city at 1080p; PC5 known_games):
     * GTAIV.exe (PlayGTAIV.exe only hands over to the Rockstar Games Launcher: pe_select_launch takes GTAIV.exe), the options
     * the game reads from commandline.txt in its folder (the video memory it assumes, settings unlocked, the desktop's size),
     * and DXVK's weak render target flush hint (DXVK 2.6.2-prospero2+), which played more smoothly. */
    {0,"GTAIV.exe",NULL,0,0,"d3d9.weakRenderTargetFlushHint = True",NULL,NULL,"commandline.txt",
     "-availablevidmem 1536\n-nomemrestrict\n-norestrictions\n-width {width}\n-height {height}\n-refreshrate 60\n-fullscreen\n",0,NULL,0,NULL,NULL},
    /* Grand Theft Auto: San Andreas (prospero-win-profiles gta-san-andreas): Proper Shaders' sky readback from the previous
     * frame, padded vertex shader outputs and four compiler threads took most of the hitching away. */
    {0,"gta_sa.exe",NULL,0,0,"d3d9.asyncSmallReadback = True\nd3d9.padVsOutputs = True\ndxvk.numCompilerThreads = 4",NULL,NULL,NULL,NULL,0,NULL,0,NULL,NULL},
    {0,"gta-sa.exe",NULL,0,0,"d3d9.asyncSmallReadback = True\nd3d9.padVsOutputs = True\ndxvk.numCompilerThreads = 4",NULL,NULL,NULL,NULL,0,NULL,0,NULL,NULL},
    /* Black Mesa (prospero-win-profiles blackmesa, Steam 362890): the 2020 menu is a Qt scene shared with the game as a
     * Direct3D texture, which DXVK cannot create without VK_KHR_external_memory_win32 - only its background shows;
     * -oldgameui is the engine's classic menu with the same entries. */
    {362890,"bms.exe",NULL,0,0,NULL,"-oldgameui",NULL,NULL,NULL,0,NULL,0,NULL,NULL},
    /* Splinter Cell: Conviction (PC5 program_versions): its system check refuses Windows 10 ("Operating System not supported"). */
    {0,"Conviction_game.exe",NULL,0,0,NULL,NULL,"win7",NULL,NULL,0,NULL,0,NULL,NULL},
    /* Pro Evolution Soccer 6 and its settings.exe (PC5 installer_keys): "not properly installed" without its installer's keys. */
    {0,NULL,"PES6.exe",0,0,NULL,NULL,NULL,NULL,NULL,RECIPE_KEYS_PES6,NULL,0,NULL,NULL},
    /* Gears of War: E-Day (PC5 recipes #150): plays with 6 GB of video memory; 4 GB runs out. */
    {0,"GoWEDay-Steam.exe",NULL,0,6144,NULL,NULL,NULL,NULL,NULL,0,NULL,0,NULL,NULL},
    /* Heroes of Might and Magic IV (PC5 recipes #255 "wine_2d"): DirectDraw and GDI on one window; only Wine's 2D path shows both -
     * GDI and, with wine_d3d_config (.23), wined3d's DirectDraw in 2D only (renderer=no3d): no flicker between the two pictures. */
    {0,"HEROES4.EXE",NULL,RUNTIME_GFX_GDI,0,NULL,NULL,NULL,NULL,NULL,0,"no3d",0,NULL,NULL},
    /* Deus Ex: Mankind Divided (GOG and Epic). With the default high area the GOG build fails
     * a 64 KiB allocation after PreInit. This is virtual address space, not a RAM budget. */
    {0,"DXMD.exe","Tobii.EyeX.Client.dll",0,0,NULL,NULL,NULL,NULL,NULL,0,NULL,0,"PW_PS5_HIGH_RESERVE_GB=896",NULL},
    /* Icewind Dale II (GOG): the menu flickers with OpenGL/Zink. Use WineD3D
     * on Vulkan for DirectDraw unless the player selected a different renderer. */
    {0,"IWD2.exe","icewind2.ini",RUNTIME_GFX_WINED3D,0,NULL,NULL,NULL,NULL,NULL,0,"vulkan",0,NULL,NULL},
    /* STRETCHER.MEN (PC5 recipes #131): its Direct3D 12 path does not start on the console; Direct3D 11 plays. */
    {0,"stretchermen.exe",NULL,0,0,NULL,"-dx11",NULL,NULL,NULL,0,NULL,0,NULL,NULL},
    /* Night 2026-11-16/17 (PEERS 24 rest, B27; PC5 v2.3.13 recipes "wine_vulkan", issue #120/#162), with wine_d3d_config only:
     * Resident Evil 3 with the Seamless HD mod (its bio3hd.asi beside the program): Wine's own Direct3D 9 on Vulkan, not DXVK - the
     * mod's HD backgrounds and full-size menu need wined3d (layout fix: our Wine 1005); Baldur's Gate II (original release,
     * BGMain.exe; DirectDraw): wined3d draws with Vulkan instead of OpenGL through Zink. 32-bit: VideoMemorySize=2048 as well. */
    {0,NULL,"bio3hd.asi",RUNTIME_GFX_WINED3D,0,NULL,NULL,NULL,NULL,NULL,0,"vulkan",0,NULL,NULL},
    {0,"BGMain.exe",NULL,0,0,NULL,NULL,NULL,NULL,NULL,0,"vulkan",0,NULL,NULL},
    /* Call of Juarez (2006; Chrome Engine 3, GOG 1.2.9 trial): its Java front window is the last GDI frame before DXVK takes the
     * screen, so "Okno gry" keeps that small top-left box as the shown view and the PS5 driver stops the pointer there - the
     * cursor stays in a corner and mouse look stops at its edge (Wine 0430/0670). The whole Wine desktop is the game's 1920x1080. */
    {0,"CoJ.exe","ChromeEngine3.dll",0,0,NULL,NULL,NULL,NULL,NULL,0,NULL,1,NULL,NULL},
    /* Death Stranding (Decima; 1.4.3, Wine 1260, docs/RUNTIME_37.md): it reserves at a fixed ~5.6-7 TiB, past what the title
     * can map, right after asking how much address space there is - the report then ends where the title can map
     * (PW_PS5_VIRTUAL_LIMIT=1, opt-in). 1.4.4 (Wine 1266, runtime .38): the address is not taken from the report, so those
     * reservations are moved by one offset below the title's limit (PW_PS5_HIGH_RESERVE_SHIFT=1, opt-in; first, so that it gets
     * the last free env slot). Keyed by the start file the Epic build runs; a generic name (ds.exe) is not matched. */
    {0,"DeathStranding.exe",NULL,0,0,NULL,NULL,NULL,NULL,NULL,0,NULL,0,DS_ENV,NULL},
    /* 1.4.5: the same engine and env from Steam (Death Stranding 1190460, Director's Cut 1850570: by the app id) and the
     * Director's Cut elsewhere (Epic and any other store: ds.exe, only with the traits of ds_exe - a generic ds.exe is not matched). */
    {1190460,NULL,NULL,0,0,NULL,NULL,NULL,NULL,NULL,0,NULL,0,DS_ENV,NULL},
    {1850570,NULL,NULL,0,0,NULL,NULL,NULL,NULL,NULL,0,NULL,0,DS_ENV,NULL},
    {0,"ds.exe",NULL,0,0,NULL,NULL,NULL,NULL,NULL,0,NULL,0,DS_ENV,&ds_exe},
    /* 1.4.8: Dying Light (#15) and Control Ultimate Edition (#13): Direct3D 11 comes from a renderer DLL the program loads
     * itself, so its imports name no graphics and wined3d crashed at the start. Both draw with DXVK's d3d11; the Direct3D 12
     * choice is the one tested on the console (runtime .43). */
    {0,"DyingLightGame.exe","rd3d11_x64_rwdi.dll",RUNTIME_GFX_D3D12,0,NULL,NULL,NULL,NULL,NULL,0,NULL,0,NULL,NULL},
    {0,"Control_DX11.exe","renderer_rmdwin7_f.dll",RUNTIME_GFX_D3D12,0,NULL,NULL,NULL,NULL,NULL,0,NULL,0,NULL,NULL},
};
#define RECIPE_COUNT (sizeof(recipes)/sizeof(recipes[0]))
/* The recipe of a game: install-relative start file (the profile's executable), its folder in game (absolute). NULL: none. */
/* 1.4.5: a start file of a generic name matches only with its own traits (RecipeExe): arch, size, version resource text. */
static int ci_contains(const char *text,const char *part)
{
    size_t n=strlen(part);
    for(;*text;++text) if(!strncasecmp(text,part,n)) return 1;
    return !n;
}
static int recipe_exe_match(const char *dir,const char *name,const RecipeExe *t)
{
    char path[PATH],text[128];PeReader reader;PeImage image;int ok=0;
    if(join(path,sizeof(path),dir,name)||pe_reader_file(&reader,path)) return 0;
    uint64_t mib=reader.size>>20;
    if(mib>=t->min_mib&&mib<=t->max_mib&&!pe_parse(&reader,&image)&&(!t->arch||image.arch==t->arch))
        ok=(!pe_version_string(&reader,&image,"ProductName",text,sizeof(text))&&ci_contains(text,t->product))||
           (!pe_version_string(&reader,&image,"FileDescription",text,sizeof(text))&&ci_contains(text,t->product));
    pe_reader_close(&reader);return ok;
}
static const GameRecipe *recipe_for(uint32_t appid,const char *game,const char *exe)
{
    if(!exe||!exe[0]) return NULL;
    char rel[PATH],dir[PATH];folder_of(exe,rel,sizeof(rel));
    int have_dir=!join(dir,sizeof(dir),game,rel[0]?rel:".");
    for(size_t i=0;i<RECIPE_COUNT;++i) {
        const GameRecipe *r=&recipes[i];
        /* AoW3 needs the game itself even on Steam: never give the editor or launcher its profile. */
        if(r->program==aow3_engine&&game_id_steam_appid(appid)){
            if(appid!=r->steam_appid)continue;
        }else if(r->steam_appid&&game_id_steam_appid(appid)&&appid==r->steam_appid) return r;
        if(!r->program&&!r->beside) continue;
        if(r->program&&!ieq(leaf(exe),r->program)) continue;
        if(r->beside&&!(have_dir&&dir_has_ci(dir,r->beside))) continue;
        if(r->exe&&!(have_dir&&recipe_exe_match(dir,leaf(exe),r->exe))) continue;
        return r;
    }
    return NULL;
}
/* Opt out of the entire pair when the player disables game fixes or the tier override. */
static int d3d12_recipe(const D3d12Game *g,const GameProfile *p,const char *runtime,uint32_t caps)
{
    if(!(caps&RUNTIME_CAP_VKD3D_ENV)||p->arch!=64||((p->overrides&GAME_OVERRIDE_GRAPHICS)&&
       p->graphics!=GAME_GRAPHICS_D3D12&&p->graphics!=GAME_GRAPHICS_AUTO))return 0;
    for(unsigned i=0;i<p->runtime.env_count&&i<GAME_PROFILE_ENV;++i){
        const char *line=p->runtime.env[i];
        if(game_fixes_off(line)||(!strcmp(g->core,DEATHLOOP_CORE)&&prospero_env_same_name(line,DEATHLOOP_TIER "=1")&&strcmp(line,DEATHLOOP_TIER "=1")))return 0;
    }
    return d3d12_ready(g,runtime);
}
/* Arguments: the word (any case; "--name=value" counts by its name) is there: 1 yes. */
static int args_have(const char *args,const char *word,size_t n)
{
    size_t key=n;if(n>2&&word[0]=='-'&&word[1]=='-'){const char *eq=memchr(word,'=',n);if(eq)key=(size_t)(eq-word);}
    for(const char *p=args;*p;){
        while(*p==' ')++p;
        size_t k=0;while(p[k]&&p[k]!=' ')++k;
        if(k>=key&&!strncasecmp(p,word,key)&&(k==key||(key<n&&p[key]=='=')||(key==n&&k==n))) return 1;
        p+=k;
    }
    return 0;
}
/* The store's own words of the start: an Epic manifest's, or the GOG primary FileTask's (the other is empty) - a word there
 * counts as given. */
static const char *task_args(const Work *w){return w->epic.launch_args[0]?w->epic.launch_args:w->gog.arguments;}
static int aow3_mode(const char *args)
{
    return ci_contains(args,"-profile")||ci_contains(args,"-online")||ci_contains(args,"-offline");
}
/* Wine's guest files belong to the game. Walk from the prefix without following
 * links, including at the intermediate directories. No particular file sizes or IDs. */
static int aow3_guest_ready(const char *prefix)
{
    static const char *const parts[]={"drive_c","users","prospero","Documents","My Games","AoW3","Profiles","GUEST[OFFLINE]"};
    const int flags=O_RDONLY|O_DIRECTORY|O_NOFOLLOW;
    int fd=openat(AT_FDCWD,prefix,flags);
    for(size_t i=0;i<sizeof(parts)/sizeof(*parts);++i){
        if(fd<0)return 0;
        DIR *dir=fdopendir(fd);
        if(!dir){close(fd);return 0;}
        struct dirent *entry;int child=-1;
        while((entry=readdir(dir))){
            if(ieq(entry->d_name,parts[i])&&(child=openat(fd,entry->d_name,flags))>=0)break;
        }
        closedir(dir);fd=child;
    }
    if(fd<0)return 0;
    DIR *dir=fdopendir(fd);
    if(!dir){close(fd);return 0;}
    struct dirent *entry;int aps=0,apd=0;
    while(!(aps&&apd)&&(entry=readdir(dir))){
        const char *name=entry->d_name;
        int is_aps=ieq(name,"GUEST[OFFLINE].APS");
        if(!is_aps&&!ieq(name,"GUEST[OFFLINE].APD"))continue;
        struct stat st;
        if(!fstatat(fd,name,&st,AT_SYMLINK_NOFOLLOW)&&S_ISREG(st.st_mode)&&st.st_size>0){
            if(is_aps)aps=1;else apd=1;
        }
    }
    closedir(dir);return aps&&apd;
}
/* The arguments our compatibility list told players of 1.5.1 to type, or the launcher's own hand-off saved: word for word the
 * automatic ones on Steam, so not a choice that turns the first-start check off (a reinstall would only bounce to the launcher). */
static int aow3_same_words(const GameRecipe *recipe,uint32_t appid,const char *args)
{
    return game_id_steam_appid(appid)&&!strcmp(args,recipe->arguments);
}
/* Keep the detected engine in the game profile. Substitute its actual sibling
 * only in the runtime command, using Z: for Wine's hand-off back into the install. */
static int aow3_first_launch(Work *w)
{
    const GameProfile *p=&w->profile;RuntimeLaunchSpec *s=&w->spec;
    if(aow3_guest_ready(w->prefix)||!start_file_present(w->game,p->executable))return 0;
    char folder[GAME_PROFILE_PATH],dir[PATH];folder_of(p->executable,folder,sizeof(folder));
    if(join(dir,sizeof(dir),w->game,folder[0]?folder:"."))return 0;
    DIR *d=opendir(dir);if(!d)return 0;
    struct dirent *e;int found=0;
    while((e=readdir(d))){
        if(!ieq(e->d_name,aow3_launcher))continue;
        char rel[GAME_PROFILE_PATH];
        if(snprintf(rel,sizeof(rel),"%s%s%s",folder,folder[0]?"/":"",e->d_name)>=(int)sizeof(rel)||!start_file_present(w->game,rel))continue;
        strcpy(s->executable,rel);s->windows_dir[0]=0;
        found=1;break;
    }
    closedir(d);return found;
}
/* The words of add that the arguments lack go to their end and to w->engine_args (the Epic and GOG lines add them as well); a word
 * that does not fit is left out. Returns the words added. */
static unsigned spec_add_words(Work *w,RuntimeLaunchSpec *s,const char *add)
{
    unsigned added=0;
    for(const char *p=add;p&&*p;){
        while(*p==' ')++p;
        size_t k=0;while(p[k]&&p[k]!=' ')++k;
        if(!k) break;
        if(!args_have(s->arguments,p,k)&&!args_have(task_args(w),p,k)) {   /* an Epic manifest's own words count too */
            size_t n=strlen(s->arguments),e=strlen(w->engine_args);
            if(n+1+k<sizeof(s->arguments)&&e+1+k<sizeof(w->engine_args)) {
                snprintf(s->arguments+n,sizeof(s->arguments)-n,"%s%.*s",n?" ":"",(int)k,p);
                snprintf(w->engine_args+e,sizeof(w->engine_args)-e,"%s%.*s",e?" ":"",(int)k,p);
                ++added;
            }
        }
        p+=k;
    }
    return added;
}
/* 1 when one [debug] env line is exactly LINE. */
static int env_is(const RuntimeLaunchSpec *s,const char *line)
{
    for(unsigned i=0;i<s->env_count&&i<RUNTIME_ENV_MAX;++i) if(!strcmp(s->env[i],line)) return 1;
    return 0;
}
static int env_named(const RuntimeLaunchSpec *s,const char *prefix)
{
    size_t n=strlen(prefix);
    for(unsigned i=0;i<s->env_count;++i) if(!strncmp(s->env[i],prefix,n)) return 1;
    return 0;
}
/* C39 P4 (PEERS 2026-11-16, Playden's [helper] idea, written anew): the profile's helper lines as the fork's title takes them
 * (native/pw_children_helper.c; env values take no '\' or spaces): PW_HELPER = C:/dir/x.exe (a drive, '/' parts of [A-Za-z0-9._+-],
 * none empty, "." or "..", ending in .exe); PW_HELPER_READY = [1-120 seconds:]a path below drive_c of such parts. */
static int helper_path_ok(const char *p)
{
    size_t n=strlen(p),part=0;
    for(size_t i=0;i<=n;++i){
        if(i<n&&p[i]!='/'){char c=p[i];if(!(((c|32)>='a'&&(c|32)<='z')||(c>='0'&&c<='9')||c=='.'||c=='-'||c=='_'||c=='+')) return 0;continue;}
        if(i==part||(i-part==1&&p[part]=='.')||(i-part==2&&p[part]=='.'&&p[part+1]=='.')) return 0;
        part=i+1;}
    return n>0;
}
static int helper_program_ok(const char *v)
{
    size_t n=strlen(v);
    return n>=7&&n<=95&&((v[0]|32)>='a'&&(v[0]|32)<='z')&&v[1]==':'&&v[2]=='/'&&helper_path_ok(v+3)&&!strcasecmp(v+n-4,".exe");
}
static int helper_ready_ok(const char *v)
{
    const char *colon=strchr(v,':'),*p=v;unsigned wait=0;
    if(colon){size_t d=(size_t)(colon-v);if(!d||d>3) return 0;
        for(size_t i=0;i<d;++i){if(v[i]<'0'||v[i]>'9') return 0;wait=wait*10+(unsigned)(v[i]-'0');}
        if(!wait||wait>120) return 0;p=colon+1;}
    return strlen(p)+3<=95&&helper_path_ok(p);
}
/* 1.4.5: the lines of "Denuvo: bezpośrednie wywołania" and "Rdzenie CPU" (DIAG_SWITCHES bits 512, 1024; 2048 = no free line). */
static unsigned denuvo_lines(const GameProfile *p,RuntimeLaunchSpec *s)
{
    unsigned bits=0,cores=game_cpu_cores_value(p->cpu_cores);
    if(p->sud==GAME_SUD_ON&&!env_named(s,"PW_SUD=")) {
        if(s->env_count<RUNTIME_ENV_MAX){copy_utf8(s->env[s->env_count++],RUNTIME_ENV_SIZE,"PW_SUD=1");bits|=SWITCH_SUD;}else bits|=SWITCH_DENUVO_LEFT_OUT;
    }
    if(cores&&!env_named(s,"PW_CPU_CORES=")) {
        char line[24];snprintf(line,sizeof(line),"PW_CPU_CORES=%u",cores);
        if(s->env_count<RUNTIME_ENV_MAX){copy_utf8(s->env[s->env_count++],RUNTIME_ENV_SIZE,line);bits|=SWITCH_CPU_CORES;}else bits|=SWITCH_DENUVO_LEFT_OUT;
    }
    return bits;
}
/* 1.4.5: a game refused only because detection found Denuvo (GAME_NOTE_DENUVO; not anti-cheat, a third-party launcher or the
 * player's own "Niewspierana") starts when its "Denuvo: bezpośrednie wywołania" is on and the runtime's Wine handles PW_SUD
 * (0.2.0-ps5pcgl.39 or later: game_runtime_has_sud on the installed runtime's version). */
static int denuvo_only(const GameProfile *p)
{
    const GameProfileDetected *x=&p->detected;
    return p->compat==GAME_COMPAT_UNSUPPORTED&&!(p->overrides&GAME_OVERRIDE_COMPAT)&&p->compat_code.code==GAME_NOTE_DENUVO&&
           (x->import_flags&PE_HINT_DENUVO)&&!(x->import_flags&(PE_IMPORT_ANTICHEAT|PE_IMPORT_UBISOFT))&&x->role!=PE_ROLE_ANTICHEAT&&x->role!=PE_ROLE_THIRD_PARTY;
}
static int denuvo_allowed(const GameProfile *p,const char *runtime_version)
{return p->sud==GAME_SUD_ON&&game_runtime_has_sud(runtime_version)&&denuvo_only(p);}
/* Only Planet Coaster passed the Steam Online trial without SUD. */
static int online_tested(uint32_t appid){return appid==493340;}
/* A compatibility override cannot waive the safety check. A title before
 * .46 can start Steam even after a failed SUD probe. Recheck the rendered
 * options because online and CEG reserve four and five rows respectively. */
static int online_sud_check(const GameProfile *p,GameLaunchReport *r,const RuntimeLaunchSpec *final)
{
    if(!r->online)return 0;
    int on=p->sud==GAME_SUD_ON;
    for(unsigned i=0;i<p->runtime.env_count&&i<GAME_PROFILE_ENV;++i)
        if(!strncmp(p->runtime.env[i],"PW_SUD=",7))on=!strcmp(p->runtime.env[i],"PW_SUD=1");
    int required=(p->detected.import_flags&PE_HINT_DENUVO)&&!online_tested(p->appid);
    if(!required&&!on&&p->sud!=GAME_SUD_ON&&!(final&&env_is(final,"PW_SUD=1")))return 0;
    if(!game_runtime_at_least(r->runtime_version,46))
        return fail(r,GAME_LAUNCH_E_UNSUPPORTED,ENOTSUP,I18N_ONLINE_SUD_RUNTIME);
    if(!on||r->online_ceg||(final&&!env_is(final,"PW_SUD=1")))
        return fail(r,GAME_LAUNCH_E_UNSUPPORTED,ENOTSUP,I18N_ONLINE_SUD_REQUIRED);
    return 0;
}
/* Keeps the profile's PW_HELPER / PW_HELPER_READY lines only next to PW_CHILDREN=1 and when the title would take them (otherwise
 * both go: a helper never starts without helper processes, and a malformed line would only cost a log line in the title).
 * SWITCH_HELPER, SWITCH_HELPER_LEFT_OUT or 0 when the profile names no helper. */
static unsigned helper_lines(RuntimeLaunchSpec *s)
{
    const char *prog=NULL,*ready=NULL;int on=0;unsigned w=0;
    for(unsigned i=0;i<s->env_count;++i){
        if(!strncmp(s->env[i],"PW_HELPER=",10)) prog=s->env[i]+10;
        else if(!strncmp(s->env[i],"PW_HELPER_READY=",16)) ready=s->env[i]+16;
        else on|=!strcmp(s->env[i],"PW_CHILDREN=1");}
    if(!prog&&!ready) return 0;
    if(on&&prog&&helper_program_ok(prog)&&(!ready||helper_ready_ok(ready))) return SWITCH_HELPER;
    for(unsigned i=0;i<s->env_count;++i)
        if(strncmp(s->env[i],"PW_HELPER=",10)&&strncmp(s->env[i],"PW_HELPER_READY=",16)){if(w!=i) memcpy(s->env[w],s->env[i],RUNTIME_ENV_SIZE);++w;}
    for(unsigned i=w;i<s->env_count;++i) s->env[i][0]=0;
    s->env_count=w;
    return SWITCH_HELPER_LEFT_OUT;
}
/* The recipe's DXVK options as a file DXVK reads (DXVK_CONFIG_FILE; [debug] env values cannot hold the ';' of DXVK_CONFIG):
 * the device memory (memory_mib, 0 none), the recipe's lines and, last so they win, the game's own dxvk.conf of its working
 * folder (DXVK reads that one only without DXVK_CONFIG_FILE). <prefix>/drive_c/.ps5pcgl-dxvk.conf, C:/.ps5pcgl-dxvk.conf to the
 * game (short and the same for every prefix); env gets DXVK_CONF_ENV. 0, -1 errno. */
static int dxvk_conf(Work *w,uint32_t appid,const RuntimeLaunchSpec *s,unsigned memory_mib,const char *lines,char env[RUNTIME_ENV_SIZE])
{
    char prefix[PATH],path[PATH],rel[PATH],own[PATH],*game_conf=NULL;size_t game_size=0;
    if(w->prefix[0]) copy_utf8(prefix,sizeof(prefix),w->prefix);
    else if(app_paths_build(APP_PATH_PW_PREFIX,appid,NULL,prefix,sizeof(prefix))) return -1;
    copy_utf8(env,RUNTIME_ENV_SIZE,DXVK_CONF_ENV);
    if(s->working_dir[0]) copy_utf8(rel,sizeof(rel),s->working_dir); else folder_of(s->executable,rel,sizeof(rel));
    for(char *c=rel;*c;++c) if(*c=='\\')*c='/';
    if(!join(own,sizeof(own),w->game,rel[0]?rel:".")&&strlen(own)+10<sizeof(own)) {
        DIR *d=opendir(own);struct dirent *e;char name[256]="";
        if(d){while((e=readdir(d)))if(ieq(e->d_name,"dxvk.conf")){copy_utf8(name,sizeof(name),e->d_name);break;}closedir(d);}
        if(name[0]&&!join(path,sizeof(path),own,name)&&runtime_read_file(path,DXVK_CONF_LIMIT,&game_conf,&game_size)!=0){game_conf=NULL;game_size=0;}
    }
    size_t cap=256+strlen(lines?lines:"")+game_size;char *text=memory_alloc(cap);int rc=-1;
    if(!text){errno=ENOMEM;goto done;}
    int n=snprintf(text,cap,"# PS5 PC Game Launcher: DXVK options of this game (written at every start)\n");
    if(memory_mib) n+=snprintf(text+n,cap-(size_t)n,"dxgi.maxDeviceMemory = %u\n",memory_mib);
    if(lines&&lines[0]) n+=snprintf(text+n,cap-(size_t)n,"%s\n",lines);
    if(game_conf){n+=snprintf(text+n,cap-(size_t)n,"# the game's own dxvk.conf\n");memcpy(text+n,game_conf,game_size);n+=(int)game_size;
                  if(game_size&&text[n-1]!='\n')text[n++]='\n';}
    if(join(path,sizeof(path),prefix,DXVK_CONF_FILE)) goto done;
    rc=runtime_write_atomic(path,text,(size_t)n,0644)<0?-1:0;
    done:{int e=errno;memory_free(text);memory_free(game_conf);errno=e;}
    return rc;
}
/* LC_ALL of a game (PEERS A21): the profile's "Język gry" when the player chose one (Steam language name), else the app
 * language (a community catalogue's code too); POSIX name with UTF-8, English (en_US) for a language without one. */
static void game_locale(const GameProfile *p,char out[32])
{
    static const char *const names[][2]={{"polish","pl"},{"english","en"},{"german","de"},{"french","fr"},{"spanish","es"},
        {"latam","es-419"},{"italian","it"},{"portuguese","pt"},{"brazilian","pt-BR"},{"russian","ru"},{"japanese","ja"},
        {"koreana","ko"},{"schinese","zh-Hans"},{"tchinese","zh-Hant"},{"turkish","tr"},{"czech","cs"},{"dutch","nl"},
        {"swedish","sv"},{"ukrainian","uk"},{"bulgarian","bg"},{"danish","da"},{"finnish","fi"},{"greek","el"},{"hungarian","hu"},
        {"indonesian","id"},{"norwegian","nb"},{"romanian","ro"},{"thai","th"},{"vietnamese","vi"},{"arabic","ar"}};
    char code[I18N_CODE_BYTES];
    unsigned index=p?game_windows_language_index(p->windows_language):0;
    if(!index&&p) index=p->language;
    const char *chosen=index&&index<GAME_LANGUAGE_CHOICES?steamworks_language_choice(index):NULL;
    code[0]=0;
    for(size_t i=0;chosen&&chosen[0]&&i<sizeof(names)/sizeof(names[0]);++i) if(!strcmp(names[i][0],chosen)) copy_utf8(code,sizeof(code),names[i][1]);
    if(!code[0]) i18n_language_copy(code);
    (void)i18n_posix_locale(code,out,32);
}
/* ---------- per-game fixes table (night 2026-11-16/17, PEERS C40; docs/GAME_PROFILES.md 2h) ----------
 * Proton's community knowledge (umu-protonfixes, BSD-2-Clause) as data: src/game_fixes_data.h, made by scripts/game_fixes_gen.py.
 * Keyed by the store's own id: a Steam app id, a GOG product id (gog-game.bin), an Epic appName (epic-game.bin); local games have
 * none. Order: the profile > a recipe > the table > the engine rules. "PW_GAME_FIXES=0" in the profile's env: no row. */
static GameFixKey fixes_key(const Work *w,uint32_t appid)
{
    GameFixKey k={(uint8_t)GAME_ID_PROVIDER(appid),0,NULL};
    if(k.provider==PROVIDER_STEAM) k.number=appid;
    else if(k.provider==PROVIDER_GOG&&w->gog.id==appid) k.number=w->gog.product;
    else if(k.provider==PROVIDER_EPIC&&w->epic.id==appid) k.name=w->epic.app_name;
    else k.provider=PROVIDER_COUNT;   /* nothing to look up */
    return k;
}
/* The game's rows (0 none); *off: the profile turned the table off for this game. */
static unsigned fixes_rows(const Work *w,uint32_t appid,const GameFix **rows,int *off)
{
    const GameProfile *p=&w->profile;*rows=NULL;*off=0;
    for(unsigned i=0;i<p->runtime.env_count&&i<GAME_PROFILE_ENV;++i) *off|=game_fixes_off(p->runtime.env[i]);
    if(*off) return 0;
    GameFixKey k=fixes_key(w,appid);
    return game_fixes_find(&k,rows);
}
/* A native-only ("n") row: <dll>.dll beside the start file, or in the prefix's system folder of the program's bitness (a
 * redistributable the game installed). 1 there. */
static int fixes_present(void *context,const char *dll)
{
    Work *w=context;char name[80],dir[PATH],rel[PATH];
    if(snprintf(name,sizeof(name),"%s.dll",dll)>=(int)sizeof(name)) return 0;
    folder_of(w->spec.executable,rel,sizeof(rel));
    if(!join(dir,sizeof(dir),w->game,rel[0]?rel:".")&&dir_has_ci(dir,name)) return 1;
    return w->prefix[0]&&!join(dir,sizeof(dir),w->prefix,w->spec.arch==32?"drive_c/windows/syswow64":"drive_c/windows/system32")&&dir_has_ci(dir,name);
}
/* A row of the table's words, as a whole: 0 when its first word is already there (the player's or the Epic manifest's words:
 * the row gives way), -1 when it does not fit the arguments or engine_args (the Epic line adds those too), 1 added. */
static int spec_add_row(Work *w,RuntimeLaunchSpec *s,const char *row,size_t k)
{
    size_t first=0;while(first<k&&row[first]!=' ')++first;
    if(!k||args_have(s->arguments,row,first)||args_have(task_args(w),row,first)) return 0;
    size_t n=strlen(s->arguments),e=strlen(w->engine_args);
    if(n+1+k>=sizeof(s->arguments)||e+1+k>=sizeof(w->engine_args)) return -1;
    snprintf(s->arguments+n,sizeof(s->arguments)-n,"%s%.*s",n?" ":"",(int)k,row);
    snprintf(w->engine_args+e,sizeof(w->engine_args)-e,"%s%.*s",e?" ":"",(int)k,row);
    return 1;
}
/* Native D3DX (docs/D3DX_NATIVE.md, 1.2.8): the fixes table's native-only D3DX rows ("d3dx9_29" "n": Call of Juarez) unless
 * the profile says Off, the start file's folder's D3DX imports when it says On; d3dx_native_sync puts them into the prefix
 * from the owned games' DirectX cabinets (this game's folder, then the game folders beside it) and removes those no longer
 * wanted. Before the table: its rows need the DLL there (fixes_present). Best effort, never fatal. */
static void d3dx_native_step(Work *w,uint32_t appid)
{
    const GameProfile *p=&w->profile;memset(&w->d3dx,0,sizeof(w->d3dx));w->d3dx_present=0;
    if(!w->prefix[0]||(p->arch!=32&&p->arch!=64)) return;
    w->d3dx.arch=p->arch;
    if(p->d3dx!=GAME_D3DX_OFF) {
        const GameFix *rows;int off;unsigned n=fixes_rows(w,appid,&rows,&off);
        for(unsigned i=0;i<n;++i) if(rows[i].kind==GAME_FIX_DLL&&!strcmp(rows[i].value,"n")) (void)d3dx_native_add(&w->d3dx,rows[i].key[0]=='*'?rows[i].key+1:rows[i].key);
        char rel[PATH],dir[PATH];folder_of(w->spec.executable,rel,sizeof(rel));
        if(p->d3dx==GAME_D3DX_ON&&!join(dir,sizeof(dir),w->game,rel[0]?rel:".")) (void)d3dx_native_imports(dir,&w->d3dx);
    }
    char cache[PATH],parent[PATH];size_t k;
    if(app_paths_build(APP_PATH_PW_REDIST,0,NULL,cache,sizeof(cache))||(k=strlen(cache))<8||strcmp(cache+k-8,"/windows")||k+5>=sizeof(cache)) return;
    memcpy(cache+k-8,"/d3dx",6);   /* <prospero>/redist/d3dx beside the pool */
    copy_utf8(parent,sizeof(parent),w->game);{char *slash=strrchr(parent,'/');if(slash&&slash>parent)*slash=0;else parent[0]=0;}
    const char *roots[1]={w->game},*siblings[1]={parent};D3dxNativeReport rep;
    int rc=d3dx_native_sync(cache,roots,1,siblings,parent[0]?1u:0u,w->prefix,&w->d3dx,&w->d3dx_present,&rep);
    if(rc) diag_emit(DIAG_RUNTIME_FAILED,DIAG_D3DX_NATIVE,errno>0&&errno<1000?errno:EINVAL);
    if(rep.wanted||rep.removed)
        diag_emit(DIAG_RUNTIME_STAGE,DIAG_D3DX_NATIVE,(int)(rep.present+10u*(rep.missing<10?rep.missing:9)+100u*(rep.extracted<10?rep.extracted:9)+1000u*(rep.removed<10?rep.removed:9)));
}
#if PS5PCGL_STEAM_ONLINE
static int online_fail(GameLaunchReport *r,int rc)
{
    if(online_warning())return fail(r,GAME_LAUNCH_E_STEAMWORKS,EIO,I18N_ONLINE_CLEANUP);
    if(rc==SO_CANCEL)return fail(r,GAME_LAUNCH_E_CANCELLED,ECANCELED,I18N_ONLINE_CANCELLED);
    unsigned reason=i18n_key_find(so_message(rc));
    switch(r->online_stage){
    case SO_STAGE_LINK:reason=I18N_ONLINE_LIBRARY_LINK;break;
    case SO_STAGE_REGISTRY:reason=I18N_ONLINE_REGISTRY;break;
    case SO_STAGE_RESTORE:case SO_STAGE_ORIGINALS:reason=I18N_ONLINE_ORIGINALS;break;
    case SO_STAGE_IDS:case SO_STAGE_OLD_IDS:reason=rc==SO_CONFLICT?I18N_ONLINE_ID_CONFLICT:I18N_ONLINE_IDS;break;
    case SO_STAGE_LIBRARY:reason=I18N_ONLINE_LIBRARY_DATA;break;
    case SO_STAGE_MODE:if(rc==SO_CONFLICT)reason=I18N_ONLINE_MODE_MISMATCH;break;
    case SO_STAGE_HANDOFF:case SO_STAGE_SESSION_DIR:reason=I18N_ONLINE_HANDOFF;break;
    case SO_STAGE_REFRESH:if(rc!=SO_AUTH)reason=I18N_ONLINE_REFRESH_FAILED;break;
    }
    return fail(r,GAME_LAUNCH_E_STEAMWORKS,EIO,reason);
}
#endif
/* game_profile -> RuntimeLaunchSpec (docs/GAME_RUNTIME.md section 5). */
static int build_spec(const GameLaunchOps *o,Work *w,uint32_t appid,uint32_t caps,GameLaunchReport *r)
{
    const GameProfile *p=&w->profile;RuntimeLaunchSpec *s=&w->spec;
    runtime_spec_init(s);s->appid=appid;
    if(o->name){char name[257]={0};if(!o->name(o->context,appid,name,sizeof(name)))copy_utf8(s->name,sizeof(s->name),name);}
    copy_utf8(s->install_dir,sizeof(s->install_dir),w->game);
    copy_utf8(s->windows_dir,sizeof(s->windows_dir),w->steam_win);   /* L2: "" = Z:\<install_dir> */
    copy_utf8(s->executable,sizeof(s->executable),p->unwrapped[0]?p->unwrapped:p->executable);
    copy_utf8(s->working_dir,sizeof(s->working_dir),p->working_dir);
    copy_utf8(s->arguments,sizeof(s->arguments),p->arguments);
    s->arch=p->arch;
    /* Capability-dependent: the generator writes them only for a runtime declaring RUNTIME_CAP_DEADZONE (0.2.0-ps5steam.4). */
    s->deadzone=p->deadzone<=RUNTIME_DEADZONE_MAX?p->deadzone:RUNTIME_DEADZONE_MAX;
    s->trigger_deadzone=p->trigger_deadzone<=RUNTIME_DEADZONE_MAX?p->trigger_deadzone:RUNTIME_DEADZONE_MAX;
    s->rumble=p->rumble<=100?p->rumble:RUNTIME_RUMBLE_DEFAULT;
    r->tuning=(caps&RUNTIME_CAP_DEADZONE)&&(s->deadzone||s->trigger_deadzone||s->rumble!=RUNTIME_RUMBLE_DEFAULT);
    /* Runtime .5 (docs/RUNTIME_05.md section 0): trigger effects and the light bar (ds_extras), the in-game switch (input_switch). */
    s->trigger_rumble=p->trigger_rumble<=100?p->trigger_rumble:100;s->trigger_resistance=p->trigger_resistance<=100?p->trigger_resistance:100;
    {int32_t rgb=game_light_bar_rgb(p->light_bar);if(rgb>=0){s->light_bar=(uint32_t)rgb;s->light_bar_set=1;}
     /* 1.4.5: "Jak konsola" + Ustawienia's "Podświetlenie pada": the cover's colour the menu showed for this very game (the
      * runtime sets it when the pad opens and when it comes back; a dualsense game's own colour wins) */
     else if(p->light_bar==GAME_LIGHT_CONSOLE&&o->cover_light_appid==appid&&appid&&o->cover_light<=0xFFFFFFu&&(caps&RUNTIME_CAP_DS_EXTRAS)){
      s->light_bar=o->cover_light;s->light_bar_set=1;r->tuning|=16;}}
    if((caps&RUNTIME_CAP_DS_EXTRAS)&&(s->trigger_rumble||s->trigger_resistance||s->light_bar_set)) r->tuning|=2;
    static const uint8_t gfx[GAME_GRAPHICS_CHOICES]={RUNTIME_GFX_AUTO,RUNTIME_GFX_DXVK,RUNTIME_GFX_OPENGL,RUNTIME_GFX_GDI,RUNTIME_GFX_D3D12,
                                                     RUNTIME_GFX_WINED3D,RUNTIME_GFX_GDI};
    s->graphics=p->graphics<GAME_GRAPHICS_CHOICES?gfx[p->graphics]:RUNTIME_GFX_AUTO;
    /* B27: "WineD3D na Vulkanie" needs WINE_D3D_CONFIG (wine_d3d_config, runtime .23); without it Wine's own Direct3D draws on
     * OpenGL through Zink (graphics = opengl: wined3d's own default), "Tylko 2D" stays plain GDI. */
    const int d3d_config=(caps&RUNTIME_CAP_WINE_D3D_CONFIG)!=0;
    if(s->graphics==RUNTIME_GFX_WINED3D&&!d3d_config) s->graphics=RUNTIME_GFX_OPENGL;
    /* AccelByte BlackBox SDK in an Unreal Engine game (Epic, UE 4.27): its Direct3D 12 back buffer hook calls address 0 on the
     * render thread ~25 s after the start; with -dx11 it does not. Unless the player chose the graphics or the arguments name
     * an API: DXVK and -dx11 (below; docs/GAME_PROFILES.md 2c). */
    int blackbox=!(p->overrides&GAME_OVERRIDE_GRAPHICS)&&!unreal_api_named(s->arguments)&&!unreal_api_named(task_args(w))&&unreal_blackbox(w->game,s->executable);
    if(blackbox) s->graphics=RUNTIME_GFX_DXVK;
    /* Per-game recipe (A24): of the profile's start file (the player's or the detected one), every start. */
    const GameRecipe *recipe=recipe_for(appid,w->game,p->executable);unsigned took=0;
    if(recipe&&recipe->program==aow3_engine&&(s->arch!=32||r->online))recipe=NULL;
    /* Recheck the target after the install and player settings have been reloaded.
     * A stale continuation must never automatically run a different program. */
    const GameLaunchHandoff *handoff=o->handoff;
    if(handoff&&(!recipe||recipe->program!=aow3_engine||handoff->appid!=appid||!ieq(handoff->exe,p->executable)||
                 ((p->overrides&GAME_OVERRIDE_ARGUMENTS)&&!aow3_same_words(recipe,appid,p->arguments))||!start_file_present(w->game,p->executable)))
        return fail(r,GAME_LAUNCH_E_CANCELLED,ECANCELED,NO_REASON);
    const D3d12Game *kit=recipe?d3d12_game(p->executable):NULL;
    if(kit) {   /* w->runtime is empty when Epic builds its line again */
        char buffer[PATH];if(!d3d12_recipe(kit,p,w->runtime[0]?w->runtime:runtime_dir(o,buffer,sizeof(buffer)),caps)) recipe=NULL;
    }
    if(recipe&&recipe->graphics==RUNTIME_GFX_WINED3D&&!d3d_config) recipe=NULL;   /* B27 recipes need wine_d3d_config (.23) */
    if(recipe&&recipe->graphics&&!(p->overrides&GAME_OVERRIDE_GRAPHICS)){s->graphics=recipe->graphics;took|=RECIPE_GRAPHICS;}
    /* wined3d's renderer (B27): the player's mode, else the recipe's (never over the player's graphics). */
    const char *renderer=p->graphics==GAME_GRAPHICS_WINED3D?"vulkan":p->graphics==GAME_GRAPHICS_2D?"no3d":
                         recipe&&recipe->wined3d&&!(p->overrides&GAME_OVERRIDE_GRAPHICS)?recipe->wined3d:NULL;
    int nwjs=nwjs_beside(w->game,s->executable);   /* A20: NW.js / RPG Maker MV and MZ */
    int cef=!nwjs&&cef_beside(w->game,s->executable);   /* CEF apps (Antstream Arcade) */
    /* C39 "Procesy pomocnicze": helper processes for a runtime that starts them (child_processes, .23); Chromium (NW.js, CEF) then
     * keeps its own processes - the one-process words below are left out. */
    const int beam=recipe&&recipe->program==beam_engine;
    w->beam_dxvk=beam&&s->arch==64;
    /* 1.4.8 (#8): the engine's CEF interface needs helper processes, so they are on for it unless the profile has PW_CHILDREN=0. */
    int want_children=p->children==GAME_CHILDREN_ON||(beam&&cef&&s->arch==64);
    if(beam) for(unsigned i=0;i<p->runtime.env_count&&i<GAME_PROFILE_ENV;++i)
        if(!strncmp(p->runtime.env[i],"PW_CHILDREN=",12)) want_children=!strcmp(p->runtime.env[i],"PW_CHILDREN=1");
    if(r->online)want_children=1;
    const int children=want_children&&(caps&RUNTIME_CAP_CHILD_PROCESSES);unsigned switches=0;
    if(want_children&&!children) switches|=SWITCH_CHILDREN_NO_RUNTIME;
    /* C39 P0 (PEERS 2026-11-16): the libcef.dll proxy (src/cef_proxy.c, pe_helpers/cef/) hands a CEF app the one-process switches
     * through cef_initialize itself - Antstream Arcade compiles its settings in and never reads the program's command line. On
     * for every CEF game unless the profile's [debug] env has PW_CEF_PROXY=0 (rollback: the real libcef.dll back under its name);
     * with helper processes (children) it leaves Chromium its processes and keeps only the GPU in the game's process and off
     * (runtime .30: the GPU process crashed in DXVK in a helper, which has no display; the switches given as arguments never
     * reached Antstream). The library's version also narrows the words below: from Chromium 138 on
     * --single-process crashes (cef issue 4067), one renderer then. Best effort: a failed sync leaves the real library. */
    unsigned cef_chrome=0;
    if(cef) {
        int off=0;char rel[PATH],dir[PATH];
        for(unsigned i=0;i<p->runtime.env_count&&i<GAME_PROFILE_ENV;++i) off|=!strcmp(p->runtime.env[i],CEF_PROXY_ENV "0");
        folder_of(s->executable,rel,sizeof(rel));
        if(!join(dir,sizeof(dir),w->game,rel[0]?rel:".")) {
            int sync=cef_proxy_sync(dir,!off,&cef_chrome);
            if(sync<0) diag_emit(DIAG_RUNTIME_FAILED,DIAG_CEF_PROXY,errno);
            else diag_emit(DIAG_RUNTIME_STAGE,DIAG_CEF_PROXY,sync+(off?10:0)+(cef_proxy_single_process(cef_chrome)?0:100));
        }
    }
    if(s->graphics==RUNTIME_GFX_D3D12&&!(caps&RUNTIME_CAP_VKD3D)) {
        /* Detected Direct3D 12 on a runtime without VKD3D: a game that also imports an older Direct3D (or loads D3D12
         * only on demand: Agility SDK, LoadLibrary) gets DXVK; one that imports d3d12 alone cannot draw. The player's
         * own choice of Direct3D 12 is never replaced. */
        uint32_t f=p->detected_valid?p->detected.import_flags:0;
        const uint32_t older=PE_IMPORT_D3D8|PE_IMPORT_D3D9|PE_IMPORT_D3D10|PE_IMPORT_D3D11;
        if((p->overrides&GAME_OVERRIDE_GRAPHICS)||((f&PE_IMPORT_D3D12)&&!(f&older)))
            return fail(r,GAME_LAUNCH_E_UNSUPPORTED,0,I18N_MOD_LAUNCH_REASON_NO_VKD3D);
        s->graphics=RUNTIME_GFX_DXVK;r->graphics_fallback=1;diag_emit(DIAG_RUNTIME_STAGE,DIAG_GRAPHICS_FALLBACK,1);
    }
    if(r->tuning&1) diag_emit(DIAG_RUNTIME_STAGE,DIAG_TUNING,1);
    if(r->tuning&16) diag_emit(DIAG_RUNTIME_STAGE,DIAG_TUNING,16);   /* 1.4.5: the cover's colour (never the colour itself) */
    /* Horizon Zero Dawn (Steam 1151640) on VKD3D-Proton: black (.15: swapchain busy; .16: ~58 flips/s of black frames):
     * VKD3D-Proton without VK_KHR_present_wait and VK_EXT_descriptor_buffer (RUNTIME_CAP_VKD3D_ENV; the generator writes it
     * only then, and not over the profile's own VKD3D_DISABLE_EXTENSIONS). */
    s->vkd3d_no_present_wait=s->graphics==RUNTIME_GFX_D3D12&&game_id_steam_appid(appid)&&appid==1151640u;
    /* Engine arguments (Playden's game_probe/game_settings): Unity with UnityPlayer.dll (2017.2+) may pick Direct3D 12 from
     * its player settings, which the DXVK path does not draw - Direct3D 11 unless the arguments name a device; Godot 4 does
     * not open its OpenGL window under Zink but runs its Vulkan renderer (Slay the Spire 2; Godot 3 ignores the word). */
    w->engine_args[0]=0;
    /* PEERS C40: the fixes table's words come before the engine rules' (those look at the arguments, so a table's API word wins:
     * table > engine rule) and after the player's own; none when the player chose the arguments or the graphics or a recipe gives
     * words (profile > recipe > table). Its env lines and DLL load orders follow the profile's env below. GOG: the words reach the
     * line through engine_args (gog_launch_line after build_spec: the FileTask's, the player's, then these). */
    d3dx_native_step(w,appid);   /* before the table: its native-only D3DX rows look for the DLL in the prefix */
    const GameFix *fix_rows;int fix_off;unsigned fix_count=fixes_rows(w,appid,&fix_rows,&fix_off),fixes=fix_off?GAME_FIXES_OFF:0u;
    GameFixContext fix_ctx={caps,0,(uint8_t)((p->overrides&(GAME_OVERRIDE_ARGUMENTS|GAME_OVERRIDE_GRAPHICS))||(recipe&&recipe->arguments)),
                            (uint8_t)(recipe&&recipe->dxvk),fixes_present,w};
    if(fix_count) {
        char rows[GAME_FIXES_ARGS_MAX+1];unsigned b=game_fixes_words(fix_rows,fix_count,&fix_ctx,rows,sizeof(rows)),added=0;
        for(const char *r=rows;*r;){const char *end=strchr(r,'\n');size_t k=end?(size_t)(end-r):strlen(r);int a=spec_add_row(w,s,r,k);
                                    if(a>0)++added;else b|=a?GAME_FIXES_LEFT_OUT:GAME_FIXES_YIELDED;r+=k+(end?1:0);}
        if(!added) b&=~GAME_FIXES_ARGS;
        fixes|=b;
    }
    {const char *add=w->engine==ENGINE_UNITY&&s->graphics==RUNTIME_GFX_DXVK&&!strstr(s->arguments,"-force-")&&!strstr(task_args(w),"-force-")?"-force-d3d11":
                     w->engine==ENGINE_GODOT&&!strstr(s->arguments,"--rendering-driver")&&!strstr(task_args(w),"--rendering-driver")?"--rendering-driver vulkan":
                     blackbox?"-dx11":NULL;
     if(add) (void)spec_add_words(w,s,add);}
    /* NW.js (A20; PC5 nwjs_dir, Playden's nwjs defaults - written anew): Chromium starts helper processes, which a PS5 title
     * cannot, so everything runs in the game's process (it waited on its launch screen for helpers that never came: Fear &
     * Hunger, Summer Memories); V8 runs out of heap at ~124 MiB in a 32-bit game without the larger limit. A player's own
     * --single-process set is left alone. */
    if(nwjs&&!children&&!args_have(s->arguments,"--single-process",16)&&!args_have(task_args(w),"--single-process",16))
        (void)spec_add_words(w,s,"--single-process --in-process-gpu --no-sandbox --disable-gpu-sandbox --js-flags=--max-old-space-size=1024");
    else if(nwjs&&children) (void)spec_add_words(w,s,"--js-flags=--max-old-space-size=1024");   /* the V8 limit stays */
    /* CEF (2026-11-16, Antstream Arcade): the same for an app's embedded Chromium - its utility and renderer processes never
     * started ("process creation is not supported"), and CEF then took a lock of an object it never made (an SRW lock at 0xC).
     * CEF passes the program's Chromium switches on unless the app turned that off. */
    if((nwjs||cef)&&children) switches|=SWITCH_CHILDREN_PROCESSES;
    if(cef&&!children&&!args_have(s->arguments,"--single-process",16)&&!args_have(task_args(w),"--single-process",16)) {
        (void)spec_add_words(w,s,!cef_proxy_single_process(cef_chrome)?"--in-process-gpu --no-sandbox --disable-gpu-sandbox --renderer-process-limit=1":
                                 "--single-process --in-process-gpu --no-sandbox --disable-gpu-sandbox");
        diag_emit(DIAG_RUNTIME_STAGE,DIAG_ENGINE_RULE,ENGINE_RULE_CEF);
    }
    /* A recipe's words (Black Mesa -oldgameui; an API word only when the arguments name none, as for BlackBox). */
    /* A launcher handoff also sets GAME_OVERRIDE_ARGUMENTS. Only the opposite word opts out.
     * spec_add_words already skips -nocrashreport in either argument source. */
    const int own_crash_args=beam&&(args_have(s->arguments,"-crashreport",12)||args_have(task_args(w),"-crashreport",12));
    /* The guest profile belongs to offline play. With Steam Online still bypass the launcher, but let the game
     * choose the account. Even an explicitly empty argument line opts out. Never append half a profile switch. */
    if(recipe&&recipe->program==aow3_engine){
        if(handoff){
            /* Play hands over a complete command, even if the profile is still incomplete. */
            r->handoff=*handoff;
            copy_utf8(s->arguments,sizeof(s->arguments),handoff->args);
            if(!(p->overrides&GAME_OVERRIDE_WORKING_DIR))copy_utf8(s->working_dir,sizeof(s->working_dir),handoff->wd);
        }else if(aow3_same_words(recipe,appid,s->arguments)){
            r->aow3_launcher=(uint8_t)aow3_first_launch(w);
            if(r->aow3_launcher)s->arguments[0]=0;
        }else if(!(p->overrides&GAME_OVERRIDE_ARGUMENTS)&&!aow3_mode(s->arguments)&&
                 !aow3_mode(task_args(w))&&!aow3_mode(w->epic.launch_command)){
            r->aow3_launcher=(uint8_t)aow3_first_launch(w);
            if(!r->aow3_launcher&&spec_add_row(w,s,recipe->arguments,strlen(recipe->arguments))>0)took|=RECIPE_ARGUMENTS;
        }
    }else if(recipe&&recipe->arguments&&!own_crash_args&&
       !(unreal_api_named(recipe->arguments)&&(unreal_api_named(s->arguments)||unreal_api_named(task_args(w))))&&
       spec_add_words(w,s,recipe->arguments))
        took|=RECIPE_ARGUMENTS;
    /* 1.4.8: Vulkan is the renderer that plays on the console (the game's own default is Direct3D 12), unless the arguments or
     * the player's graphics name another. */
    if(beam&&children&&s->arch==64&&!(p->overrides&GAME_OVERRIDE_GRAPHICS)&&!args_have(s->arguments,"-gfx",4)&&!args_have(task_args(w),"-gfx",4)&&
       spec_add_words(w,s,"-gfx vk"))
        took|=RECIPE_ARGUMENTS;
    /* MainGEUI needs a second renderer. Put the service switches on the
     * initial command line as well, before CEF's app callback. */
    if(beam&&children&&cef_chrome==150u&&s->arch==64&&
       spec_add_words(w,s,"--in-process-gpu --enable-features=NetworkServiceInProcess2"))
        took|=RECIPE_ARGUMENTS;
    s->ddraw_builtin=p->ddraw==GAME_DDRAW_WINE;   /* dll_overrides ddraw=b: Wine's ddraw over a bundled wrapper */
    /* A DXGI dependency can be independent of the renderer (Detroit draws with Vulkan and loads DXGI_Helper.dll).
     * The sibling import heuristic skips executables with graphics imports; check for the helper on disk at every launch. */
    {char dir[PATH],rel[PATH];folder_of(s->executable,rel,sizeof(rel));
     if(!(p->overrides&GAME_OVERRIDE_GRAPHICS)&&s->graphics!=RUNTIME_GFX_DXVK&&s->graphics!=RUNTIME_GFX_D3D12&&
        (w->imports_dxgi||dir_has_ci(w->game,"DXGI_Helper.dll")||
         (rel[0]&&!join(dir,sizeof(dir),w->game,rel)&&dir_has_ci(dir,"DXGI_Helper.dll"))))
         copy_utf8(s->extra_dll_overrides,sizeof(s->extra_dll_overrides),"dxgi=n");}
    /* AMD's GPU services shipped beside the program (HZD, Spider-Man, TLOU II): Wine's own, which reports a driver, on a
     * runtime that has it (RUNTIME_CAP_AMD_AGS, runtime .15; the generator writes amd_ags_x64=b only then). None shipped
     * and none imported: off (=d), as on Windows - bgfx (Blade of Darkness) loads it on demand, and Wine's copy, without
     * a version resource, loaded itself for agsGetVersionNumber until the stack overflowed. */
    {char dir[STORAGE_PATH_MAX],rel[GAME_PROFILE_PATH];copy_utf8(rel,sizeof(rel),s->executable);char *slash=strrchr(rel,'/');
     if(slash)*slash=0;else rel[0]=0;
     if((caps&RUNTIME_CAP_AMD_AGS)&&(rel[0]?!join(dir,sizeof(dir),w->game,rel):(copy_utf8(dir,sizeof(dir),w->game),1)))
         s->ags_builtin=dir_has_ci(dir,"amd_ags_x64.dll")?1:
             w->image.arch==64&&w->image.imports_valid&&!(w->image.import_flags&PE_IMPORT_AMD_AGS)?2:0;}
    /* Runtime options of the profile ("Profil gry" -> Opcje runtime): [display], [runtime], [debug] env of the
     * pinned parser (no capability needed). cpu applies to 32-bit games only (the title ignores it for pe64). */
    const GameRuntimeOptions *ro=&p->runtime;
    s->desktop_width=ro->desktop_width;s->desktop_height=ro->desktop_height;
    s->scaling=ro->scaling==GAME_SCALING_INTEGER?RUNTIME_SCALING_INTEGER:ro->scaling==GAME_SCALING_STRETCH?RUNTIME_SCALING_STRETCH:RUNTIME_SCALING_FIT;
    s->view_desktop=ro->view==GAME_VIEW_DESKTOP;s->show_fps=ro->show_fps!=0;
    if(recipe&&recipe->view_desktop&&!s->view_desktop){s->view_desktop=1;took|=RECIPE_VIEW;}   /* the recipe's view (Call of Juarez) */
    /* A22: a 32-bit program linked by Watcom runs on the x86 translator unless the player chose the CPU (Fallout 1/2). */
    s->cpu=p->arch!=32?RUNTIME_CPU_DEFAULT:ro->cpu==GAME_CPU_NATIVE?RUNTIME_CPU_NATIVE:ro->cpu==GAME_CPU_TRANSLATOR?RUNTIME_CPU_TRANSLATOR:
           w->watcom?RUNTIME_CPU_TRANSLATOR:RUNTIME_CPU_DEFAULT;
    s->thread_scheduling=ro->thread_scheduling!=0;s->shared_input=ro->shared_input!=0;s->fast_clock=ro->fast_clock!=0;
    s->env_count=0;
    /* VKD3D_ lines only for a parser that takes them (runtime .16, RUNTIME_CAP_VKD3D_ENV): an older one refuses the profile. */
    /* WINE_D3D_CONFIG only for wine_d3d_config, PW_CHILDREN only for child_processes (runtime .23; an older title refuses the first
     * and has no helper processes for the second). */
    /* CEG owns all five rows. Leave the saved profile intact for other starts. */
    for(unsigned i=0;!r->online_ceg&&i<ro->env_count&&i<GAME_PROFILE_ENV&&i<RUNTIME_ENV_MAX;++i)
        if(!prospero_env_same_name(ro->env[i],STEAM_LOBBY_SWITCH "=")&&
           (r->online||strncmp(ro->env[i],"PW_DEBUG_REGS=",14))&&!prospero_env_pad_switch(ro->env[i])&&((caps&RUNTIME_CAP_VKD3D_ENV)||strncmp(ro->env[i],"VKD3D_",6))&&((caps&RUNTIME_CAP_GAME_LOCALE)||strncmp(ro->env[i],"LC_ALL=",7))&&
           (d3d_config||strncmp(ro->env[i],"WINE_D3D_CONFIG=",16))&&((caps&RUNTIME_CAP_CHILD_PROCESSES)||strncmp(ro->env[i],"PW_CHILDREN=",12)))
            copy_utf8(s->env[s->env_count++],RUNTIME_ENV_SIZE,ro->env[i]);
#if PS5PCGL_STEAM_ONLINE
    /* Reserve the exact helper rows after player choices and before any engine defaults.
     * so_plan is idempotent and rejects a conflicting name or exhausted five-row budget. */
    if(r->online){
        r->online_stage=SO_STAGE_PLAN;
        int rc=online_plan(&w->online,s);
        if(rc)return online_fail(r,rc);
    }
#endif
    /* C39: the player's "Procesy pomocnicze" first (an explicit choice), unless the profile names PW_CHILDREN itself. */
    if(children&&!env_named(s,"PW_CHILDREN=")) {
        if(s->env_count<RUNTIME_ENV_MAX){copy_utf8(s->env[s->env_count++],RUNTIME_ENV_SIZE,"PW_CHILDREN=1");switches|=SWITCH_CHILDREN;}
        else switches|=SWITCH_CHILDREN_NO_LINE;
    }
    /* #8: the helpers' memory budget. Reserve a slot before optional engine defaults. */
    if(!r->online_ceg&&beam&&cef&&children&&!env_named(s,"PW_CEF_BUDGET=")) {
        if(s->env_count>=RUNTIME_ENV_MAX) return fail(r,GAME_LAUNCH_E_PROFILE,E2BIG,NO_REASON);
        copy_utf8(s->env[s->env_count++],RUNTIME_ENV_SIZE,"PW_CEF_BUDGET=1");took|=RECIPE_ENV;
    }
    /* C39 P4: the profile's helper (started by the title before the game) only next to PW_CHILDREN=1 (diag 897 bits 128/256). */
    switches|=helper_lines(s);
    /* 1.4.5 (docs/DENUVO.md): "Denuvo: bezpośrednie wywołania" = PW_SUD=1, "Rdzenie CPU" = PW_CPU_CORES=N, unless the profile names the
     * variable itself. Every title passes the PW_ family; runtime .39's Wine 1290/1292 reads them, an older Wine ignores them. */
    switches|=denuvo_lines(p,s);
    /* PEERS C40: the fixes table's env lines after the profile's (a name the profile has stays the player's) and before the engine
     * rules' lines below (they skip a name already there: table > engine rule), keeping lines free for the DXVK budget, LC_ALL
     * and VKD3D's line; its DLL load orders into extra_dll_overrides (the player's Wine ddraw still wins: rendered last). */
    if(fix_count) {
        fix_ctx.reserve=(s->graphics==RUNTIME_GFX_DXVK&&!env_named(s,"DXVK_CONFIG=")&&!env_named(s,"DXVK_CONFIG_FILE="))+
                        ((caps&RUNTIME_CAP_GAME_LOCALE)&&!env_named(s,"LC_ALL="))+(s->vkd3d_no_present_wait?1u:0u);
        fixes|=game_fixes_spec(fix_rows,fix_count,&fix_ctx,s);
    }
    /* Native D3DX in the prefix: "<name>=n" (the table's rows did the same for theirs; the profile's On adds its own). */
    for(unsigned i=0;i<w->d3dx.count;++i) if(w->d3dx_present&(1u<<i)) {
        char text[sizeof(s->extra_dll_overrides)];memcpy(text,s->extra_dll_overrides,sizeof(text));text[sizeof(text)-1]=0;
        if(!runtime_dll_overrides_set(text,sizeof(text),w->d3dx.names[i],"n")) memcpy(s->extra_dll_overrides,text,sizeof(text));
    }
    /* Quantic Dream's engine with its "GamepadSetting" action set (Beyond: Two Souls; Heavy Rain, Detroit): its own pad libraries
     * (libpad, libScePad) find no device under Wine on PS5, Steam Input through gbe's controller map does (PS5 2026-11-02) - so
     * Steam Input stays (PW_QD_STEAM_INPUT=1, docs/RUNTIME_13.md) unless the profile names the variable itself. */
    int qd=(w->image.import_flags&(PE_HINT_QD_INPUT|PE_HINT_QD_GAMEPAD))==(PE_HINT_QD_INPUT|PE_HINT_QD_GAMEPAD);
    if(qd&&s->env_count<RUNTIME_ENV_MAX) {
        int named=0;for(unsigned i=0;i<s->env_count;++i) named|=!strncmp(s->env[i],"PW_QD_STEAM_INPUT=",18);
        if(!named) copy_utf8(s->env[s->env_count++],RUNTIME_ENV_SIZE,"PW_QD_STEAM_INPUT=1");
    }
    /* "Nakładka wydajności: Rozszerzona": DXVK's HUD for Direct3D 8-11 through DXVK (Playden dxvk.hud values); show_fps
     * stays false (the title refuses DXVK_HUD next to it). Other APIs (OpenGL/Zink, GDI, Direct3D 12) get the counter. */
    r->overlay=s->show_fps;
    /* Runtime .37 (hud, docs/PERF_OVERLAY.md): "Włączona" is the title's performance overlay on VideoOut's second cursor, over
     * every renderer (DXVK, VKD3D-Proton, Zink, GDI), in Ustawienia's corner and size; DXVK's counter stays off (r->overlay 3).
     * "Rozszerzona" keeps DXVK's HUD where DXVK draws; elsewhere it is the cursor overlay too. */
    int cursor_hud=(caps&RUNTIME_CAP_HUD)&&(ro->show_fps==GAME_FPS_ON||ro->show_fps==GAME_FPS_EXTENDED);
    if(ro->show_fps==GAME_FPS_EXTENDED&&s->graphics==RUNTIME_GFX_DXVK&&s->env_count<RUNTIME_ENV_MAX) {
        s->show_fps=0;copy_utf8(s->env[s->env_count++],RUNTIME_ENV_SIZE,GAME_FPS_EXTENDED_HUD);r->overlay=2;cursor_hud=0;
    }
    if(cursor_hud) {
        s->show_fps=0;s->hud=1;s->hud_corner=o->hud_corner<RUNTIME_HUD_CORNERS?o->hud_corner:RUNTIME_HUD_TOP_LEFT;s->hud_xl=r->hud_xl;
        s->hud_size=o->hud_xl?(r->hud_xl?3:2):o->hud_small?1:2;
        r->overlay=3;
    }
    /* An OpenGL program built before 2006 (the COFF time stamp; Quake III engine era): its extension string copied into a
     * fixed buffer overflowed with today's list (Return to Castle Wolfenstein, from Playden's game_probe); Mesa then lists
     * only the extensions of 2003 and before, unless the profile sets MESA_EXTENSION_MAX_YEAR itself. */
    if(s->graphics==RUNTIME_GFX_OPENGL&&w->image.timestamp>=631152000u&&w->image.timestamp<1136073600u&&s->env_count<RUNTIME_ENV_MAX) {
        int named=0;for(unsigned i=0;i<s->env_count;++i) named|=!strncmp(s->env[i],"MESA_EXTENSION_MAX_YEAR=",24);
        if(!named) copy_utf8(s->env[s->env_count++],RUNTIME_ENV_SIZE,"MESA_EXTENSION_MAX_YEAR=2003");
    }
    /* NW.js (A20) on a runtime with the V8/Chromium memory rules (runtime .21, chromium_memory: Wine clears freed pages beside
     * guarded ones and answers STATUS_COMMITMENT_LIMIT where V8 expects it - OMORI and NW.js; off for every other game). */
    if((nwjs||cef)&&(caps&RUNTIME_CAP_CHROMIUM_MEMORY)&&s->env_count<RUNTIME_ENV_MAX&&!env_named(s,"PW_CHROMIUM_MEMORY="))
        copy_utf8(s->env[s->env_count++],RUNTIME_ENV_SIZE,"PW_CHROMIUM_MEMORY=1");
    /* A recipe's env lines (1.4.3: Death Stranding's PW_PS5_VIRTUAL_LIMIT=1; 1.4.4: PW_PS5_HIGH_RESERVE_SHIFT=1 before it) after
     * the profile's, in the recipe's order while slots are free: a name the profile has stays the player's (PW_PS5_VIRTUAL_LIMIT=0
     * there turns that one off), each line apart. */
    /* BeamNG's x64 CEF 150 renderer inherits these defaults. Wine 1260 reports
     * 1008 GiB, which V8 rounds to 1 TiB and requires to exceed 1 TiB.
     * Keep Wine 1266's relocation and leave an explicit player limit alone. */
    const char *defaults=recipe?recipe->env:NULL;
    /* 1.4.8: six processors, as in every console trial that played ("Rdzenie CPU" or the profile's own line wins). */
    if(beam&&children&&cef_chrome==150u&&s->arch==64) defaults="PW_PS5_HIGH_RESERVE_SHIFT=1\nPW_CPU_CORES=6";
    for(const char *e=defaults;e&&*e&&s->env_count<RUNTIME_ENV_MAX;) {
        const char *end=strchr(e,'\n'),*eq;size_t len=end?(size_t)(end-e):strlen(e),k;char name[64],line[RUNTIME_ENV_SIZE];
        eq=memchr(e,'=',len);k=eq?(size_t)(eq-e)+1:0;
        if(k>1&&k<sizeof(name)&&len<sizeof(line)){memcpy(name,e,k);name[k]=0;memcpy(line,e,len);line[len]=0;
            if(!env_named(s,name)){copy_utf8(s->env[s->env_count++],RUNTIME_ENV_SIZE,line);took|=RECIPE_ENV;}}
        e=end?end+1:NULL;
    }
    /* B27: wined3d's settings (WINE_D3D_CONFIG, runtime .23 wine_d3d_config): the renderer of the mode or recipe and, for a 32-bit
     * program, 2048 MiB of video memory (PC5's rule: an older game's check misreads the console's 8 GiB in 32 bits). The profile's
     * own WINE_D3D_CONFIG wins. One line; VKD3D's line never comes with wined3d. */
    if(renderer||env_named(s,"WINE_D3D_CONFIG=")) {
        int why;char line[RUNTIME_ENV_SIZE];
        if(env_named(s,"WINE_D3D_CONFIG=")) why=5;
        else if(!d3d_config) why=3;
        else if(s->env_count>=RUNTIME_ENV_MAX) why=4;
        else {
            snprintf(line,sizeof(line),"WINE_D3D_CONFIG=renderer=%s%s",renderer,s->arch==32?",VideoMemorySize=2048":"");
            if(prospero_env_check(line,0)!=PROSPERO_ENV_OK) why=4;
            else{copy_utf8(s->env[s->env_count++],RUNTIME_ENV_SIZE,line);why=(strcmp(renderer,"no3d")?1:2)+(s->arch==32?10:0);
                 if(p->graphics<=GAME_GRAPHICS_D3D12&&recipe&&recipe->wined3d)took|=RECIPE_WINED3D;}
        }
        diag_emit(DIAG_RUNTIME_STAGE,DIAG_WINED3D,why);
    }
    /* Runtime .23 switches of Chromium games (NW.js, CEF; off for every other game): C36 PW_SMALL_SECTIONS=1 (small anonymous
     * sections in direct memory instead of shm objects, ~405 of which exist) and C31 PW_SAFE_SUSPEND=1 (a suspended thread never
     * stops inside Wine's own locks). The profile's own line wins (=0 turns one off). Older runtimes ignore both. A line each only
     * while the DXVK budget, LC_ALL and VKD3D's line still fit after it. NW.js: the launcher hand-off (below) comes after them (an
     * NW.js game is the game, it hands nothing over); CEF: the hand-off keeps its two lines first (a CEF program may be a launcher,
     * as on .22). Never PW_SMALL_SECTIONS with helper processes (PW_CHILDREN=1): a small section lives only in the title's direct
     * memory, and multi-process Chromium shares unnamed sections with its children (sections group C36 NOTES). */
    unsigned reserve=(s->graphics==RUNTIME_GFX_DXVK&&!env_named(s,"DXVK_CONFIG=")&&!env_named(s,"DXVK_CONFIG_FILE="))+
                     ((caps&RUNTIME_CAP_GAME_LOCALE)&&!env_named(s,"LC_ALL="))+(s->vkd3d_no_present_wait?1u:0u);
    if(nwjs||cef) {
        static const struct {const char *name,*line;unsigned bit;} sw[]={{"PW_SMALL_SECTIONS=","PW_SMALL_SECTIONS=1",SWITCH_SMALL_SECTIONS},
                                                                         {"PW_SAFE_SUSPEND=","PW_SAFE_SUSPEND=1",SWITCH_SAFE_SUSPEND}};
        int multi=0;for(unsigned i=0;i<s->env_count;++i) multi|=!strcmp(s->env[i],"PW_CHILDREN=1");
        const unsigned handoff=cef?2u:0u;
        for(unsigned i=0;i<sizeof(sw)/sizeof(*sw);++i) {
            if(env_named(s,sw[i].name)||(multi&&sw[i].bit==SWITCH_SMALL_SECTIONS)) continue;
            if(s->env_count+1u+reserve+handoff<=RUNTIME_ENV_MAX){copy_utf8(s->env[s->env_count++],RUNTIME_ENV_SIZE,sw[i].line);switches|=sw[i].bit;}
            else switches|=SWITCH_LEFT_OUT;
        }
    }
    if(switches) diag_emit(DIAG_RUNTIME_STAGE,DIAG_SWITCHES,(int)switches);
    /* A launcher that starts its game hands it over (runtime .15, Wine 1069-1072 from PC5): the program goes to a file in the
     * prefix and the session ends; game_launch_finish makes it the start file. Two env lines, when two are free; the folder
     * file beside it tells finish which game folder the paths are in. Older runtimes ignore the variables. */
    if(s->env_count+2+(nwjs?reserve:0u)<=RUNTIME_ENV_MAX) {
        char a[RUNTIME_ENV_SIZE],b[RUNTIME_ENV_SIZE],path[PATH];
        if(snprintf(a,sizeof(a),"PW_HANDOFF=%s/" HANDOFF_FILE,w->prefix)<(int)sizeof(a)&&snprintf(b,sizeof(b),"PW_HANDOFF_DIR=%s",w->game)<(int)sizeof(b)&&
           prospero_env_check(a,0)==PROSPERO_ENV_OK&&prospero_env_check(b,0)==PROSPERO_ENV_OK&&!join(path,sizeof(path),w->prefix,HANDOFF_FILE)) {
            /* Only our temporary launcher may request an immediate start of this exact sibling. */
            char folder[PATH];int n=snprintf(folder,sizeof(folder),"%s%s%s",w->game,r->aow3_launcher?"\n":"",r->aow3_launcher?p->executable:"");
            if(n>0&&n<(int)sizeof(folder)&&(!unlink(path)||errno==ENOENT)&&!join(path,sizeof(path),w->prefix,HANDOFF_DIR_FILE)&&
               runtime_write_atomic(path,folder,(size_t)n,0644)>=0) {
                copy_utf8(s->env[s->env_count++],RUNTIME_ENV_SIZE,a);copy_utf8(s->env[s->env_count++],RUNTIME_ENV_SIZE,b);
            }
        }
    }
    /* DXVK's memory budget (from PC5 2.1.2): games sized their textures to the 8 GiB DXGI reported and ran the console's
     * memory out; 4 GiB of device memory unless the profile sets DXVK_CONFIG itself - a recipe's 2-6 GiB for its game (A24).
     * A recipe's dxvk.conf lines (d3d9.*) go with the budget into a file (DXVK_CONFIG_FILE: one env line, no ';' needed),
     * unless the profile names DXVK_CONFIG_FILE itself; the profile's DXVK_CONFIG then still wins over the file's budget. */
    if(s->graphics==RUNTIME_GFX_DXVK&&s->env_count<RUNTIME_ENV_MAX) {
        int named=env_named(s,"DXVK_CONFIG="),file=env_named(s,"DXVK_CONFIG_FILE=");
        unsigned mib=recipe&&recipe->dxvk_mib>=GAME_DXVK_MEMORY_MIN&&recipe->dxvk_mib<=GAME_DXVK_MEMORY_MAX?recipe->dxvk_mib:GAME_DXVK_MEMORY_MIB;
        char line[RUNTIME_ENV_SIZE];
        if(recipe&&recipe->dxvk&&!file&&!dxvk_conf(w,appid,s,named?0:mib,recipe->dxvk,line)) {
            copy_utf8(s->env[s->env_count++],RUNTIME_ENV_SIZE,line);took|=RECIPE_DXVK|(named||mib==GAME_DXVK_MEMORY_MIB?0:RECIPE_MEMORY);
        } else if(!named) {
            if(recipe&&recipe->dxvk&&!file) diag_emit(DIAG_RUNTIME_FAILED,DIAG_RECIPE,errno);
            snprintf(line,sizeof(line),"DXVK_CONFIG=dxgi.maxDeviceMemory=%u",mib);
            copy_utf8(s->env[s->env_count++],RUNTIME_ENV_SIZE,line);if(mib!=GAME_DXVK_MEMORY_MIB)took|=RECIPE_MEMORY;
        }
    }
    /* Horizon Zero Dawn presents black frames (runtime .16): the threads' dump 30 s after the start (runtime .17, fork 0052;
     * an older title ignores the variable), one line kept free for the generator's VKD3D_DISABLE_EXTENSIONS. */
    if(game_id_steam_appid(appid)&&appid==1151640u&&s->env_count+2<=RUNTIME_ENV_MAX) {
        int named=0;for(unsigned i=0;i<s->env_count;++i) named|=!strncmp(s->env[i],"PW_THREAD_DUMP_MS=",18);
        if(!named) copy_utf8(s->env[s->env_count++],RUNTIME_ENV_SIZE,"PW_THREAD_DUMP_MS=30000");
    }
    /* A21: the game's Windows locale (LC_ALL: Wine takes it at start; Unity's systemLanguage, games without a language menu)
     * from the Windows choice, else the game choice, else the app language - for a runtime that takes LC_ALL (runtime .21,
     * game_locale), the last env line (one stays free for the generator's VKD3D_DISABLE_EXTENSIONS of Horizon Zero Dawn). */
    {int need=s->vkd3d_no_present_wait?2:1,why;char locale[32],line[RUNTIME_ENV_SIZE];
     if(env_named(s,"LC_ALL=")) why=4;
     else if(!(caps&RUNTIME_CAP_GAME_LOCALE)) why=2;
     else if(s->env_count+(unsigned)need>RUNTIME_ENV_MAX) why=3;
     else{game_locale(p,locale);snprintf(line,sizeof(line),"LC_ALL=%s",locale);
          if(prospero_env_check(line,0)==PROSPERO_ENV_OK){copy_utf8(s->env[s->env_count++],RUNTIME_ENV_SIZE,line);why=1;}else why=3;}
     diag_emit(DIAG_RUNTIME_STAGE,DIAG_LOCALE,why);}
    if(took) diag_emit(DIAG_RUNTIME_STAGE,DIAG_RECIPE,(int)took);
    if(fixes) diag_emit(DIAG_RUNTIME_STAGE,DIAG_GAME_FIXES,(int)fixes);   /* bits only: no id, no name */
    /* Epic: the account line is built from the profile's arguments - those and the words added above (engine rules, recipes;
     * the profile's own words alone when both do not fit). */
    {size_t a=strlen(p->arguments),e=strlen(w->engine_args);
     if(r->handoff.appid)copy_utf8(w->epic_args,sizeof(w->epic_args),r->handoff.args);
     else if(e&&a+1+e<sizeof(w->epic_args)) snprintf(w->epic_args,sizeof(w->epic_args),"%s%s%s",p->arguments,a?" ":"",w->engine_args);
     else copy_utf8(w->epic_args,sizeof(w->epic_args),p->arguments);}
    /* "Log diagnostyczny Wine" / "Własne kanały Wine" (the own list wins): [debug] winedebug, written by the generator only
     * for RUNTIME_CAP_WINE_DEBUG. The list itself never reaches the diagnostics. */
    {const char *channels=game_profile_wine_channels(p);if(channels)copy_utf8(s->winedebug,sizeof(s->winedebug),channels);
     /* Every log line costs native calls, and SUD makes those dear: DEATHLOOP asked about its process 190 times a second. */
     else if(env_is(s,"PW_SUD=1"))copy_utf8(s->winedebug,sizeof(s->winedebug),"err+all,fixme-all");}
    /* Default pad (no player choice): the native DualSense when the runtime declares it (PC5 0004),
     * else XInput. A chosen DualSense on a runtime without it falls back to XInput with a note. */
    int dualsense=(caps&RUNTIME_CAP_DUALSENSE)!=0,mode=game_profile_input_mode(p,dualsense);
    /* gbe reads the pad through XInput: the Xbox pad mode for that engine unless the player chose the controls. */
    if(qd&&!(p->overrides&GAME_OVERRIDE_INPUT)) mode=GAME_INPUT_XINPUT;
    if(mode==GAME_INPUT_DUALSENSE&&!dualsense){mode=GAME_INPUT_XINPUT;r->input_fallback=1;}
    /* PlayStation (DualShock 4, runtime .19 pad_playstation): on an older runtime the Xbox pad, as the contract says. */
    if(mode==GAME_INPUT_PLAYSTATION&&!(caps&RUNTIME_CAP_PAD_PLAYSTATION)){mode=GAME_INPUT_XINPUT;r->input_fallback=1;}
    int hid=mode==GAME_INPUT_DUALSENSE||mode==GAME_INPUT_PLAYSTATION;   /* the pad is a HID device of the game */
    s->input_mode=(uint8_t)(mode==GAME_INPUT_DUALSENSE?RUNTIME_INPUT_DUALSENSE:mode==GAME_INPUT_PLAYSTATION?RUNTIME_INPUT_PLAYSTATION:
                            mode==GAME_INPUT_KEYBOARD_MOUSE?RUNTIME_INPUT_KEYBOARD_MOUSE:mode==GAME_INPUT_MIXED?RUNTIME_INPUT_MIXED:RUNTIME_INPUT_XINPUT);
    /* The Xbox-pad preset only sets mode = xinput: never under a DualSense profile. */
    int preset=p->preset==GAME_PRESET_XINPUT?(hid?-1:RUNTIME_PRESET_XINPUT):p->preset==GAME_PRESET_ARROWS?RUNTIME_PRESET_ARROWS:
               p->preset==GAME_PRESET_WASD_MOUSE?(caps&RUNTIME_CAP_STICK_KEYS?RUNTIME_PRESET_WASD:RUNTIME_PRESET_MOUSE):-1;
    if(preset>=0) copy_utf8(s->preset,sizeof(s->preset),runtime_preset_name(preset));
    diag_emit(DIAG_PROFILE_STAGE,PROFILE_STAGE_PAD,(int)(game_profile_pad_signals(p)|(hid?PAD_DIAG_DUALSENSE:0)|PAD_DIAG_MARK));
    runtime19_spec(appid,caps,p,o->refresh_120,s,r);
    /* Create + Triangle changes the mapping. A fixed Sony profile keeps the old behaviour. With live
     * controller selection the mapping shortcut works for every controller, including Sony starts.
     * Keys: the chosen keyboard preset, else the profile's own keyboard preset - written as
     * switch_preset when the pad mode leaves the preset line out (runtime_preset_dropped) - else Strzałki. WASD needs stick keys.
     * Keyboard and mixed modes write the profile's own key lines, which the runtime lays over switch_preset (patch 0020):
     * there the switch uses the profile's keys and no switch_preset is written (docs/RUNTIME_05.md section 0). */
    s->pad_switch=s->overlay&&p->pad_switch&&r->pad_switch&&(hid||s->input_mode==RUNTIME_INPUT_XINPUT);
    s->input_switch=!hid||s->pad_switch;
    if(s->input_switch) {
        int keys=s->input_mode==RUNTIME_INPUT_KEYBOARD_MOUSE||s->input_mode==RUNTIME_INPUT_MIXED;
        unsigned swp=p->switch_preset!=GAME_SWITCH_PRESET_PROFILE?p->switch_preset:o->switch_preset;   /* the profile's, else Ustawienia's */
        int sp=keys?-1:swp==GAME_SWITCH_PRESET_ARROWS?RUNTIME_PRESET_ARROWS:swp==GAME_SWITCH_PRESET_WASD?RUNTIME_PRESET_WASD:
               preset>=0&&preset!=RUNTIME_PRESET_XINPUT&&runtime_preset_dropped(s->input_mode,preset)?preset:RUNTIME_PRESET_ARROWS;
        if(sp==RUNTIME_PRESET_WASD&&!(caps&RUNTIME_CAP_STICK_KEYS)) sp=RUNTIME_PRESET_MOUSE;
        if(sp>=0) copy_utf8(s->switch_preset,sizeof(s->switch_preset),runtime_preset_name(sp));
    }
    if(s->input_switch&&(caps&RUNTIME_CAP_INPUT_SWITCH)) r->tuning|=4;
    /* Runtime .37 (hud): "Limit klatek" - the profile's, or Ustawienia's for GLOBAL. 40 only with 120 Hz output (every third vblank
     * at 119.88 Hz); a runtime without hud has no key for it (an older parser refuses the profile): none, and the report says so. */
    {
        unsigned want=p->fps_limit==GAME_FPS_LIMIT_GLOBAL?o->fps_limit:p->fps_limit,fps=game_fps_limit_value(want);
        if(fps&&(!(caps&RUNTIME_CAP_HUD)||(fps==40u&&s->refresh!=120))){fps=0;r->fps_limit_dropped=1;}
        s->fps_limit=(uint8_t)fps;r->fps_limit=(uint8_t)fps;
    }
    if(mode==GAME_INPUT_KEYBOARD_MOUSE||mode==GAME_INPUT_MIXED) {
        static const uint8_t stick[3]={RUNTIME_STICK_NONE,RUNTIME_STICK_LEFT,RUNTIME_STICK_RIGHT};
        s->mouse_stick=p->mouse_stick<3?stick[p->mouse_stick]:RUNTIME_STICK_NONE;
        s->mouse_speed=p->mouse_speed;
        /* Keyboard mode: every button explicit ("none" unbinds what a preset set);
         * mixed mode: only bound buttons, the rest stay pad buttons. The runtime .6 mouse values (side buttons, wheel
         * notches) need RUNTIME_CAP_MOUSE_WHEEL - a .5 parser refuses the whole profile - so without it they are left out as
         * "none" (not the preset's key): nothing in keyboard mode, the pad button in mixed mode; the game still starts. */
        int wheel=(caps&RUNTIME_CAP_MOUSE_WHEEL)!=0;unsigned written=0,dropped=0;
        for(int i=0;i<GAME_PROFILE_BUTTONS&&i<RUNTIME_BUTTONS;++i) {
            uint16_t b=p->buttons[i];int left=0;
            if(game_binding_mouse_wheel(b)){if(wheel)++written;else{++dropped;b=GAME_BIND_NONE;left=1;}}
            if((b||left||mode==GAME_INPUT_KEYBOARD_MOUSE)&&game_binding_token(b,s->buttons[i],RUNTIME_KEY_SIZE))
                return fail(r,GAME_LAUNCH_E_PROFILE,EINVAL,I18N_MOD_LAUNCH_REASON_UNKNOWN_KEY);
        }
        if(caps&RUNTIME_CAP_STICK_KEYS)
            for(int i=0;i<GAME_PROFILE_STICK_KEYS&&i<RUNTIME_STICK_KEYS;++i) {
                uint16_t k=p->stick_keys[i];
                if(game_binding_mouse_wheel(k)){if(wheel)++written;else{++dropped;copy_utf8(s->stick_keys[i],RUNTIME_KEY_SIZE,"none");continue;}}
                if(k&&game_binding_token(k,s->stick_keys[i],RUNTIME_KEY_SIZE))
                    return fail(r,GAME_LAUNCH_E_PROFILE,EINVAL,I18N_MOD_LAUNCH_REASON_UNKNOWN_KEY);
            }
        r->mouse_dropped=(uint8_t)dropped;if(written)r->tuning|=8;
        if(written) diag_emit(DIAG_RUNTIME_STAGE,DIAG_MOUSE_WHEEL,(int)written);
        if(dropped) diag_emit(DIAG_RUNTIME_FAILED,DIAG_MOUSE_WHEEL,(int)dropped);
    }
    if(online_sud_check(p,r,s))return -1;
    if(p->compat==GAME_COMPAT_UNSUPPORTED&&!(r->online&&online_tested(p->appid)&&denuvo_only(p))&&!env_is(s,"PW_SUD=1"))
        return fail_note(r,GAME_LAUNCH_E_UNSUPPORTED,ENOTSUP,p,I18N_MOD_LAUNCH_REASON_UNSUPPORTED);
    return 0;
}
/* Steam2 stand-in (docs/STEAM2.md): a 32-bit Steam game of the Steam2 era (Shadowgrounds, Steam 2006 build) loads the Steam
 * client's steam.dll by name (LoadLibraryA + GetProcAddress SteamStartup/SteamIsAppSubscribed). Without a steam.dll of the
 * game (the start file's folder, or the working folder) ours goes into the prefix's syswow64, which Wine searches after the
 * game's folder - a game's own steam.dll always wins; a game that never loads steam.dll never sees it. Written only when
 * missing or different; a steam.dll without our marker (STEAM2_STUB_MARKER) is never replaced; ours is removed when the game
 * ships its own (a copy in the working folder would lose to the system folder). In the prefix, not in a shared layer: only the
 * games that need it get it, on every runtime; a thin prefix keeps its own syswow64 folder and its files win over layers. */
#define STEAM2_LIMIT (256u*1024u)   /* a larger steam.dll is not ours */
static int has_text(const char *s,size_t n,const char *w);
static void steam2_standin(Work *w,const GameProfile *p)
{
    if(p->arch!=32) return;
    char rel[GAME_PROFILE_PATH],dir[STORAGE_PATH_MAX],path[PATH],*data=NULL;size_t size=0;
    copy_utf8(rel,sizeof(rel),p->unwrapped[0]?p->unwrapped:p->executable);char *slash=strrchr(rel,'/');if(slash)*slash=0;else rel[0]=0;
    int own=(rel[0]?!join(dir,sizeof(dir),w->game,rel):(copy_utf8(dir,sizeof(dir),w->game),1))&&dir_has_ci(dir,"steam.dll");
    if(!own&&p->working_dir[0]&&!join(dir,sizeof(dir),w->game,p->working_dir)) own=dir_has_ci(dir,"steam.dll");
    if(join(dir,sizeof(dir),w->prefix,"drive_c/windows/syswow64")||join(path,sizeof(path),dir,"steam.dll")){diag_emit(DIAG_RUNTIME_FAILED,DIAG_STEAM2,errno);return;}
    int rc=runtime_read_file(path,STEAM2_LIMIT,&data,&size),error=errno;
    int same=rc==0&&size==STEAM2_STUB_SIZE&&!memcmp(data,steam2_stub_dll,size),ours=rc==0&&has_text(data,size,STEAM2_STUB_MARKER);
    memory_free(data);
    if(rc<0&&error!=EFBIG&&error!=EINVAL&&error!=ELOOP){diag_emit(DIAG_RUNTIME_FAILED,DIAG_STEAM2,error);return;}
    if(own){if(ours&&unlink(path))diag_emit(DIAG_RUNTIME_FAILED,DIAG_STEAM2,errno);else diag_emit(DIAG_RUNTIME_STAGE,DIAG_STEAM2,3);return;}
    if(same){diag_emit(DIAG_RUNTIME_STAGE,DIAG_STEAM2,2);return;}
    /* not ours: another program's file, a link, or a name in another letter case (Wine would find that one first) */
    if((rc==0&&!ours)||rc<0||(rc==1&&dir_has_ci(dir,"steam.dll"))){diag_emit(DIAG_RUNTIME_STAGE,DIAG_STEAM2,4);return;}
    if(app_paths_mkdirs(dir,0777)||runtime_write_atomic(path,steam2_stub_dll,STEAM2_STUB_SIZE,0644)<0){diag_emit(DIAG_RUNTIME_FAILED,DIAG_STEAM2,errno);return;}
    diag_emit(DIAG_RUNTIME_STAGE,DIAG_STEAM2,1);
}
/* C37 (capability dxvk3): DXVK 3.1.1 in the prefix of a game whose profile asks for it ("DXVK" = 3.1.1) and that draws through
 * DXVK (the spec's graphics after build_spec); every other start of any game takes a copy of ours back (dxvk_select reads nothing
 * without its marker, so a game that never asked is left as the runtime made its prefix, also on a runtime without dxvk3 after a
 * rollback). Best effort: a failure leaves the prefix's DXVK as it was and never stops the start. Once per prepare. */
static void dxvk_choice(const GameLaunchOps *o,Work *w,const GameLaunchReport *r)
{
    char buffer[PATH];const char *rt=runtime_dir(o,buffer,sizeof(buffer));
    int asked=w->profile.dxvk==GAME_DXVK_3,has=(r->caps&RUNTIME_CAP_DXVK3)!=0;
    int want=asked&&has&&w->spec.graphics==RUNTIME_GFX_DXVK?DXVK_SELECT_3:DXVK_SELECT_DEFAULT;
    DxvkSelectReport rep;memset(&rep,0,sizeof(rep));
    /* O10 (diagnostics only, before any quick path): the file systems of /data (the private data root) and of the game, once
     * per check with 3.1.1 wanted, also when the check fails - runtime.stage 920 = 10 x class(/data) + class(game), APP_FS_* of a
     * fixed list, never a name or path. */
    if(want){char data[PATH];int d=app_paths_build(APP_PATH_PRIVATE_ROOT,0,NULL,data,sizeof(data))?APP_FS_UNKNOWN:app_paths_fs_class_of(data);
             diag_emit(DIAG_RUNTIME_STAGE,DIAG_FS_TYPE,10*d+app_paths_fs_class_of(w->game));}
    /* BeamNG imports D3D12 even when -gfx vk is active. Its D3D11
     * texture cooker still goes through DXVK in that profile. */
    int beam=!asked&&has&&w->beam_dxvk&&
        (w->spec.graphics==RUNTIME_GFX_DXVK||w->spec.graphics==RUNTIME_GFX_D3D12);
    int rc=dxvk_select_apply(rt,w->tmpl,w->prefix,r->prefix.thin,beam?DXVK_SELECT_BEAMNG:want,&rep);
    if(rc<0){diag_emit(DIAG_RUNTIME_FAILED,DIAG_DXVK3,errno);return;}
    int changed=rep.copied||rep.removed;   /* the way back copies the template's file (thick) or removes ours (thin) */
    int stage=rc==1?4:beam&&rep.copied?7:changed?(want?1:2):asked&&!has?5:asked&&!want?6:3;
    if(want||changed||rc==1||asked) diag_emit(DIAG_RUNTIME_STAGE,DIAG_DXVK3,stage+(want?10:0));
}
#if PS5PCGL_STEAM_ONLINE
static void client_progress(void *ctx,uint64_t done,uint64_t total)
{
    const GameLaunchOps *o=ctx;
    if(o->progress)o->progress(o->context,GAME_LAUNCH_STAGE_EXECUTABLE,done,total);
}
static int online_begin(const GameLaunchOps *o,Work *w,GameLaunchReport *r,const RuntimeInfo *info,uint64_t owner,atomic_int *cancel)
{
    OnlineLaunch *x=&w->online;SoLaunch *l=&x->launch;uint32_t app=w->record.appid;
    int rc=online_options(owner,app,&l->options,0);
    if(rc){diag_emit(DIAG_RUNTIME_FAILED,DIAG_ONLINE_OPTIONS,1);l->options=(SoOptions){0};}
    if(!l->options.mode){
        /* Fail closed for consent, not for offline play. Revocation keeps its
         * journal and UI warning on failure and will be tried again. */
        (void)online_forget(app,w->game);return 0;
    }
    l->stage=&r->online_stage;
    so_stage(l,SO_STAGE_CAPS);
    if(!info->steam_online||!(info->capabilities&RUNTIME_CAP_CHILD_PROCESSES))return SO_RUNTIME;
    so_stage(l,SO_STAGE_RECOVERY);
    if(online_recover(owner))return SO_IO;
    so_stage(l,SO_STAGE_OLD_IDS);
    if((rc=online_clear_ids(app,w->game)))return rc;
    so_stage(l,SO_STAGE_ORIGINALS);
    if((rc=game_online_originals(app,w->game)))return rc;
    so_stage(l,SO_STAGE_SCAN);
    if((rc=so_ceg_scan(w->game,&x->scan,cancel)))return rc;
    so_stage(l,SO_STAGE_MODE);
    if(x->scan.count&&!info->debug_registers)return SO_RUNTIME;
    r->online_ceg=x->scan.count!=0;
    r->online_scan_hint=x->scan.incomplete&&!x->scan.count;
    if(r->online_scan_hint&&l->options.mode==SO_CEG){
        /* An uncertain negative must not enable debug registers. A kept CEG
         * handoff is tied to the other client ABI, so use a fresh session. */
        l->options.mode=SO_ONLINE;l->options.keep=0;
    }
    if((x->scan.count!=0)!=(l->options.mode==SO_CEG))return SO_CONFLICT;
    r->online=1;x->cancel=cancel;x->tile=o->tile&&l->options.keep;x->owner=owner;x->spec=&w->spec;
    l->ceg=x->scan.count?&x->scan:NULL;l->debug_registers=info->debug_registers;l->caps=r->caps;
    l->options.polish=o->polish;l->prefix=w->prefix;l->installdir=w->info.install_dir;l->branch=w->info.branch[0]?w->info.branch:"public";
    l->install_bytes=w->record.size_on_disk;l->updated=w->record.updated_utc;
    l->depots=x->depots;l->depot_count=w->record.depot_count;
    for(unsigned i=0;i<l->depot_count;++i){
        const InstallDepot *d=w->record.depots+i;
        x->depots[i]=(SoDepot){d->depot_id,app,d->manifest_gid};
        for(unsigned j=0;j<w->info.depot_count;++j)if(w->info.depots[j].depot_id==d->depot_id&&w->info.depots[j].dlc_appid)
            x->depots[i].owner=w->info.depots[j].dlc_appid;
    }
    return 0;
}
/* Only after the selected executable has passed the online safety check. */
static int online_client_install(const GameLaunchOps *o,Work *w)
{
    OnlineLaunch *x=&w->online;SoLaunch *l=&x->launch;
    game_launch_presence_stop();
    so_stage(l,SO_STAGE_RESERVE);
    if(o->online_reserve&&o->online_reserve(o->context,1))return SO_CONFLICT;
    so_stage(l,SO_STAGE_INSTALL);
    int rc=online_install(x,client_progress,(void *)o);
    if(o->online_reserve)o->online_reserve(o->context,0);
    return rc;
}
#endif
static int prepare_locked(const GameLaunchOps *o,uint32_t appid,atomic_int *cancel,GameLaunchReport *r,Work *w)
{
    /* 1. runtime */
    stage(o,r,GAME_LAUNCH_STAGE_RUNTIME);
    if(app_paths_root_kind()!=APP_ROOT_DATA) return fail(r,GAME_LAUNCH_E_NO_DATA,EACCES,NO_REASON);
    RuntimeInfo info;memset(&info,0,sizeof(info));
    char runtime_buffer[PATH];const char *rt=runtime_dir(o,runtime_buffer,sizeof(runtime_buffer));
    if(!rt) return fail(r,GAME_LAUNCH_E_FAILED,errno,NO_REASON);
    int status=runtime_check(rt,RUNTIME_CHECK_QUICK,&info);
    if(status==RUNTIME_STATUS_MISSING) return fail(r,GAME_LAUNCH_E_RUNTIME_MISSING,ENOENT,NO_REASON);
    if(status!=RUNTIME_STATUS_OK) return fail(r,GAME_LAUNCH_E_RUNTIME_DAMAGED,EIO,check_text(status));
    r->caps=info.capabilities;r->stall_hint=info.stall_hint;r->hud_xl=info.hud_xl;r->pad_switch=info.pad_switch;copy_utf8(r->runtime_version,sizeof(r->runtime_version),info.version);
    memcpy(w->gbe,info.gbe,sizeof(w->gbe));copy_utf8(w->runtime,sizeof(w->runtime),rt);
    /* 2. install */
    stage(o,r,GAME_LAUNCH_STAGE_INSTALL);
    int where=o->locate?o->locate(o->context,appid,w->game,sizeof(w->game)):1;
    if(where==2) return fail(r,GAME_LAUNCH_E_BUSY,EBUSY,I18N_MOD_LAUNCH_REASON_BUSY);
    if(where==3) return fail(r,GAME_LAUNCH_E_NOT_INSTALLED,ENODEV,I18N_MOD_LAUNCH_REASON_DRIVE);
    if(where) return fail(r,GAME_LAUNCH_E_NOT_INSTALLED,ENOENT,NO_REASON);
    if(install_record_load(w->game,&w->record)||w->record.appid!=appid||w->record.state!=INSTALL_INSTALLED||!install_record_complete(&w->record))
        return fail(r,GAME_LAUNCH_E_NOT_INSTALLED,ENOENT,I18N_MOD_LAUNCH_REASON_INCOMPLETE);
    if(install_options_load(w->game,&w->opts)) memset(&w->opts,0,sizeof(w->opts));   /* L2: a damaged file only forgets the choices */
    /* 3. licence */
    stage(o,r,GAME_LAUNCH_STAGE_LICENSE);
    uint64_t steamid=o->steamid?o->steamid(o->context):0;
    int owned=o->owns?o->owns(o->context,appid):-1;
    if(owned==0) return access_failure(r,STEAM_ACCESS_LOST);
    if(owned==2&&!o->steam_access)return access_failure(r,STEAM_ACCESS_UNKNOWN);
    /* A saved personal licence is sufficient. A retained Family row also
     * returns -2, so the adapter checks its marker before asking the CM. */
    if(owned==-2) r->licence_cached=1;
    if((owned<0&&owned!=-2)||!steamid) return fail(r,GAME_LAUNCH_E_OFFLINE,ENOTCONN,I18N_MOD_LAUNCH_REASON_SIGN_IN);
    int family=0;
    if(o->steam_access)r->steam_player=(uint32_t)steamid;
    if(owned!=1&&o->steam_access){
        uint32_t owner=0;
        int access=o->steam_access(o->context,appid,steamid,&owner,&family,cancel);
        if(cancelled(cancel))return fail(r,GAME_LAUNCH_E_CANCELLED,ECANCELED,NO_REASON);
        if(access)return access_failure(r,access);
    }
    /* 4. executable: appinfo launch options + PE analysis */
    stage(o,r,GAME_LAUNCH_STAGE_EXECUTABLE);
    GameProfile *p=&w->profile;
    if(profile_load(appid,p)<0) return fail(r,GAME_LAUNCH_E_PROFILE,errno,I18N_MOD_LAUNCH_REASON_PROFILE_DAMAGED);
    int rc=o->app_info?o->app_info(o->context,appid,&w->info,w->dlc_owned,cancel):-1;
    if(cancelled(cancel)) return fail(r,GAME_LAUNCH_E_CANCELLED,ECANCELED,NO_REASON);
    if(rc==STEAM_ACCESS_LOST||rc==STEAM_ACCESS_UNKNOWN||rc==STEAM_ACCESS_BLOCKED||rc==STEAM_ACCESS_DENIED)return access_failure(r,rc);
    /* Offline: the launch data of the last online start (per game folder and branch). */
    if(!rc) (void)appinfo_cache_save(w->game,appid,&w->info,w->dlc_owned);
    else {
        /* A Home tile can beat the install scan. If the private choice is
         * missing, use the installed beta's own tag for the offline cache. */
        InstallBranch saved;
        if(!w->info.branch[0]&&!install_branch_load(w->game,&saved))strcpy(w->info.branch,saved.name);
        if(!appinfo_cache_load(w->game,appid,&w->info,w->dlc_owned)) {rc=0;r->appinfo_cached=1;}
    }
    /* A withdrawn version stays playable from its own cached launch data. Without them the player chooses again. */
    if(rc==STEAM_BRANCH_UNAVAILABLE) return fail(r,GAME_LAUNCH_E_OFFLINE,ENOENT,I18N_BRANCH_MISSING);
    if(rc) return fail(r,GAME_LAUNCH_E_OFFLINE,ENOTCONN,I18N_MOD_LAUNCH_REASON_STEAM_DATA);
    /* The game's languages (appinfo list + language depots; offline: the stored list) for the language fallback. */
    uint32_t lang_source=0,languages=steam_languages(o,appid,w->game,&w->info,!r->appinfo_cached,cancel,&lang_source);
    if(cancelled(cancel)) return fail(r,GAME_LAUNCH_E_CANCELLED,ECANCELED,NO_REASON);
#if PS5PCGL_STEAM_ONLINE
    if(o->online_call){
        rc=online_begin(o,w,r,&info,steamid,cancel);
        if(rc)return online_fail(r,rc);
        if(r->online)r->online_stage=SO_STAGE_GAME;
        if(r->online&&profile_load(appid,p)<0)return online_fail(r,SO_IO);
    }
#endif
    unsigned files=0;int steam_api=0;
    if(collect_files(w,&files,&steam_api)) return fail(r,GAME_LAUNCH_E_NOT_INSTALLED,errno,I18N_MOD_LAUNCH_REASON_INCOMPLETE);
    int chosen=pe_select_launch(&w->info,w->files,files,64,&w->choice)==0;
    repair_handoff_override(w,chosen?w->choice.executable:NULL);
    const char *exe=(p->overrides&GAME_OVERRIDE_EXECUTABLE)&&p->executable[0]?p->executable:chosen?w->choice.executable:"";
    int have_image=0;
    if(exe[0]) {
        PeReader reader;
        if(join(w->source,sizeof(w->source),w->game,exe)||pe_reader_file(&reader,w->source))
            return fail(r,GAME_LAUNCH_E_EXECUTABLE,errno,I18N_MOD_LAUNCH_REASON_EXE_MISSING);
        if(pe_parse(&reader,&w->image)){pe_reader_close(&reader);return fail(r,GAME_LAUNCH_E_EXECUTABLE,EINVAL,I18N_MOD_LAUNCH_REASON_EXE_INVALID);}
        have_image=1;
        rc=steamstub_detect(&reader,&w->image,&w->stub);int error=errno;
        pe_reader_close(&reader);
        if(rc) return fail(r,GAME_LAUNCH_E_FAILED,error,I18N_MOD_LAUNCH_REASON_READ);
    }
    /* 5. SteamStub: licence-gated unwrap on a copy next to the original — or, for a Unity game ("<name>_Data" next to the
     * program: the engine finds its data by the program's own name), in place: the original kept as "<exe>.ps5steam-orig"
     * and put back by the release hook before updates and verification, like steam_api.dll.orig (docs/STEAMSTUB.md). */
    stage(o,r,GAME_LAUNCH_STAGE_DRM);
    const char *unwrapped=NULL;
    r->stub_variant=w->stub.variant;
    char orig[STORAGE_PATH_MAX+16];struct stat ost;
    int have_orig=exe[0]&&snprintf(orig,sizeof(orig),"%s" UNWRAP_ORIG,w->source)<(int)sizeof(orig)&&!lstat(orig,&ost)&&S_ISREG(ost.st_mode);
    if(r->online){
        /* Original program and Steam API, including Unity games previously swapped in place. */
        p->unwrapped[0]=0;
    }else if(have_image&&w->stub.variant==STEAMSTUB_NONE&&have_orig) {
        /* swapped in place by an earlier launch: the program is the SteamStub-free one; the stub details come from the original */
        copy_utf8(w->rel_copy,sizeof(w->rel_copy),exe);copy_utf8(w->copy,sizeof(w->copy),w->source);unwrapped=w->rel_copy;
        PeReader kept;
        if(!pe_reader_file(&kept,orig)){if(!pe_parse(&kept,&w->image2))(void)steamstub_detect(&kept,&w->image2,&w->stub);pe_reader_close(&kept);}
        r->stub_variant=w->stub.variant;
    } else if(w->stub.variant!=STEAMSTUB_NONE&&w->stub.unwrap_supported&&unity_data_dir(w->game,exe)) {
        copy_utf8(w->rel_copy,sizeof(w->rel_copy),exe);copy_utf8(w->copy,sizeof(w->copy),w->source);
        char side[PATH],side_abs[PATH];   /* the next-to copy of an older launch is no longer used */
        if(!steamstub_unwrapped_path(exe,side,sizeof(side))&&!join(side_abs,sizeof(side_abs),w->game,side))(void)unlink(side_abs);
        if(have_orig&&unlink(orig)) return fail(r,GAME_LAUNCH_E_FAILED,errno,I18N_MOD_LAUNCH_REASON_STUB_COPY);   /* stale: the program was replaced */
        if(rename(w->source,orig)) return fail(r,GAME_LAUNCH_E_FAILED,errno,errno==EBUSY?I18N_MOD_LAUNCH_REASON_FILE_BUSY:I18N_MOD_LAUNCH_REASON_STUB_COPY);
        SteamStubLicence licence;memset(&licence,0,sizeof(licence));licence.appid=appid;licence.confirmed=1;
        if(w->stub.app_id&&w->stub.app_id!=appid&&o->owns&&o->owns(o->context,w->stub.app_id)==1){licence.owned[0]=w->stub.app_id;licence.owned_count=1;}
        rc=steamstub_unwrap_file(orig,w->source,&licence,&w->unwrap);int error=errno;
        if(rc!=STEAMSTUB_UNWRAPPED){(void)unlink(w->source);if(rename(orig,w->source))diag_emit(DIAG_RUNTIME_FAILED,DIAG_RELEASE_FAILED,errno);errno=error;}
        if(rc==STEAMSTUB_UNWRAPPED) unwrapped=w->rel_copy;
        else if(rc==STEAMSTUB_LICENCE_REFUSED) return fail(r,GAME_LAUNCH_E_LICENSE,EACCES,I18N_MOD_LAUNCH_REASON_STUB_LICENCE);
        else if(rc==STEAMSTUB_VERIFY_FAILED) return fail(r,GAME_LAUNCH_E_DRM,EBADMSG,I18N_MOD_LAUNCH_REASON_STUB_VERIFY);
        else if(rc==STEAMSTUB_UNSUPPORTED){w->stub.unwrap_supported=0;if(!w->stub.reason)w->stub.reason=STEAMSTUB_REASON_LAYOUT;}
        else if(rc<0) return fail(r,GAME_LAUNCH_E_FAILED,error,error==EBUSY?I18N_MOD_LAUNCH_REASON_FILE_BUSY:I18N_MOD_LAUNCH_REASON_STUB_COPY);
    } else if(w->stub.variant!=STEAMSTUB_NONE&&w->stub.unwrap_supported) {
        if(steamstub_unwrapped_path(exe,w->rel_copy,sizeof(w->rel_copy))||join(w->copy,sizeof(w->copy),w->game,w->rel_copy))
            return fail(r,GAME_LAUNCH_E_FAILED,errno,NO_REASON);
        struct stat a,b;
        /* Still current (the release hook removes it before updates) — and made by today's rules: its entry point is the one
         * steamstub_detect gives now (a copy from before the 2026-11-02 OEP fix, e.g. Car Mechanic Simulator 2015, is redone). */
        uint32_t want=w->stub.via_tls?w->image.entry_rva:w->stub.oep_rva;
        if(!strcmp(p->unwrapped,w->rel_copy)&&!lstat(w->copy,&b)&&S_ISREG(b.st_mode)&&!stat(w->source,&a)&&b.st_mtime>=a.st_mtime&&
           (!have_image||copy_entry_is(w->copy,want)))
            unwrapped=w->rel_copy;
        else {
            SteamStubLicence licence;memset(&licence,0,sizeof(licence));licence.appid=appid;licence.confirmed=1;
            if(w->stub.app_id&&w->stub.app_id!=appid&&o->owns&&o->owns(o->context,w->stub.app_id)==1){licence.owned[0]=w->stub.app_id;licence.owned_count=1;}
            rc=steamstub_unwrap_file(w->source,w->copy,&licence,&w->unwrap);int error=errno;
            if(rc==STEAMSTUB_UNWRAPPED) unwrapped=w->rel_copy;
            else if(rc==STEAMSTUB_LICENCE_REFUSED) return fail(r,GAME_LAUNCH_E_LICENSE,EACCES,I18N_MOD_LAUNCH_REASON_STUB_LICENCE);
            else if(rc==STEAMSTUB_VERIFY_FAILED) return fail(r,GAME_LAUNCH_E_DRM,EBADMSG,I18N_MOD_LAUNCH_REASON_STUB_VERIFY);
            else if(rc==STEAMSTUB_UNSUPPORTED){w->stub.unwrap_supported=0;if(!w->stub.reason)w->stub.reason=STEAMSTUB_REASON_LAYOUT;}
            else if(rc<0) return fail(r,GAME_LAUNCH_E_FAILED,error,error==EBUSY?I18N_MOD_LAUNCH_REASON_FILE_BUSY:
                                          I18N_MOD_LAUNCH_REASON_STUB_COPY);
        }
    }
    /* The real imports (graphics API) are only visible in the SteamStub-free copy. */
    if(unwrapped&&have_image) {
        PeReader copy;
        if(!pe_reader_file(&copy,w->copy)) {if(!pe_parse(&copy,&w->image2)) w->image.import_flags|=w->image2.import_flags;pe_reader_close(&copy);}
    }
    if(have_image){w->image.import_flags|=w->shipped;engine_hints(w,exe);content_hints(w,unwrapped?w->copy:w->source);}
    uint8_t saved_compat=p->compat,saved_reason=p->reason;memcpy(w->saved_note,p->compat_note,sizeof(w->saved_note));w->saved_code=p->compat_code;
    GameDetection detection={have_image?&w->image:NULL,chosen?&w->choice:NULL,have_image?&w->stub:NULL,unwrapped,(uint8_t)steam_api};
    if(game_profile_apply_detection(p,&detection)) return fail(r,GAME_LAUNCH_E_PROFILE,errno,NO_REASON);
    /* The analysed image is the executable that runs: with the player's choice its architecture is the one to use. */
    if(have_image&&(p->overrides&GAME_OVERRIDE_EXECUTABLE)&&(w->image.arch==32||w->image.arch==64)) p->arch=w->image.arch;
    /* The detection describes Steam's executable ("Automatycznie" brings it back): its own architecture. */
    if(chosen&&(p->overrides&GAME_OVERRIDE_EXECUTABLE)&&strcmp(exe,w->choice.executable)&&!join(w->dir,sizeof(w->dir),w->game,w->choice.executable)) {
        PeReader reader;PeImage *steam=&w->image2;
        if(!pe_reader_file(&reader,w->dir)){if(!pe_parse(&reader,steam))p->detected.arch=steam->arch;pe_reader_close(&reader);}
    }
    /* A session result (works/problems) survives a new detection that found no blocker. */
    if(!(p->overrides&GAME_OVERRIDE_COMPAT)&&p->compat==GAME_COMPAT_UNKNOWN&&(saved_compat==GAME_COMPAT_WORKS||saved_compat==GAME_COMPAT_ISSUES)) {
        p->compat=saved_compat;p->reason=saved_reason;memcpy(p->compat_note,w->saved_note,sizeof(p->compat_note));p->compat_code=w->saved_code;
    }
    /* Status for the details screen, merged into the newest record (a choice the player saved
     * since the load above wins); the launch continues from that record, or from memory when
     * the store cannot be written. */
    save_detection(w,r);
    r->drm=p->drm;r->compat=p->compat;r->unwrapped=unwrapped!=NULL;
    if(!p->executable[0]) return fail_note(r,GAME_LAUNCH_E_EXECUTABLE,ENOENT,p,NO_REASON);
    if(p->compat==GAME_COMPAT_UNSUPPORTED&&(p->overrides&GAME_OVERRIDE_COMPAT))
        return fail(r,GAME_LAUNCH_E_UNSUPPORTED,ENOTSUP,I18N_MOD_LAUNCH_REASON_USER_UNSUPPORTED);
    /* save_detection can merge a newer executable choice. Never approve
     * an online start using the previous executable's PE hints. */
    if(r->online&&(!have_image||join(w->dir,sizeof(w->dir),w->game,p->executable)||strcmp(w->dir,w->source)))
        return fail(r,GAME_LAUNCH_E_PROFILE,EAGAIN,I18N_ONLINE_PROGRAM_CHANGED);
    if(online_sud_check(p,r,NULL))return -1;
    if(p->compat==GAME_COMPAT_UNSUPPORTED&&!(r->online&&p->reason==GAME_REASON_STEAMSTUB)&&
       !(r->online&&denuvo_only(p))&&!denuvo_allowed(p,r->runtime_version)) {
        int error=p->reason==GAME_REASON_STEAMSTUB?GAME_LAUNCH_E_DRM:p->reason==GAME_REASON_NO_EXECUTABLE?GAME_LAUNCH_E_EXECUTABLE:
                  GAME_LAUNCH_E_UNSUPPORTED;
        unsigned why=w->stub.reason?steamstub_reason_key(w->stub.reason):NO_REASON,note=p->compat_code.code;
        if(p->reason==GAME_REASON_STEAMSTUB&&why<I18N_KEY_COUNT&&(note==GAME_NOTE_STEAMSTUB||note==GAME_NOTE_STEAMSTUB_TLS||note==GAME_NOTE_STEAMSTUB_UNKNOWN)) {
            /* "niewspierane: SteamStub 3.1 (x64): <why>" */
            I18nCode c;
            i18n_code_set(&c,note==GAME_NOTE_STEAMSTUB?I18N_MOD_LAUNCH_REASON_STEAMSTUB_WHY:note==GAME_NOTE_STEAMSTUB_TLS?I18N_MOD_LAUNCH_REASON_STEAMSTUB_TLS_WHY:
                             I18N_MOD_LAUNCH_REASON_STEAMSTUB_UNKNOWN_WHY);
            if(note!=GAME_NOTE_STEAMSTUB_UNKNOWN){i18n_code_str(&c,"variant",steamstub_variant_name(p->compat_code.variant));i18n_code_str(&c,"arch",pe_arch_name(p->compat_code.arch));}
            i18n_code_key_arg(&c,"why",why);
            return fail_code(r,error,ENOTSUP,&c);
        }
        return fail_note(r,error,ENOTSUP,p,I18N_MOD_LAUNCH_REASON_UNSUPPORTED);
    }
    if(p->arch!=32&&p->arch!=64) return fail(r,GAME_LAUNCH_E_UNSUPPORTED,ENOTSUP,I18N_MOD_GAME_NOTE_ARCHITECTURE);
    if(cancelled(cancel)) return fail(r,GAME_LAUNCH_E_CANCELLED,ECANCELED,NO_REASON);
#if PS5PCGL_STEAM_ONLINE
    if(r->online){
        if((rc=online_client_install(o,w)))return online_fail(r,rc);
        r->online_stage=SO_STAGE_GAME;
    }
#endif
    /* Game language: the profile's choice or the default, English (or the game's first language) when the game lacks it
     * (DiRT Rally: "polish" without Polish files crashed after the logo; docs/research/DIRT_RALLY.md). */
    const char *language=language_apply(r,profile_wanted(o,p),languages,lang_source);
    /* Legacy PhysX System Software (docs/PHYSX.md): a PhysXCore.dll that needs physxcudart_20.dll, which only NVIDIA's
     * installer shipped with the game (not runnable on the console) puts into system32 — the DLLs are taken from that
     * installer and written next to the program. Every provider; never fatal. */
    {
        char rel[GAME_PROFILE_PATH],dir[STORAGE_PATH_MAX];PhysxReport x;
        copy_utf8(rel,sizeof(rel),p->unwrapped[0]?p->unwrapped:p->executable);
        char *slash=strrchr(rel,'/');if(slash)*slash=0;else rel[0]=0;
        if(rel[0]?!join(dir,sizeof(dir),w->game,rel):(copy_utf8(dir,sizeof(dir),w->game),1)){
            /* M1: the shared redist pool (base layer of every profile with base_layers) gets what owned games' installers had. */
            char pool[PATH];const char *pl=(r->caps&RUNTIME_CAP_BASE_LAYERS)&&!app_paths_build(APP_PATH_PW_REDIST,0,NULL,pool,sizeof(pool))?pool:NULL;
            int px=physx_redist_prepare(w->game,dir,&x);
            if(px==PHYSX_EXTRACTED)diag_emit(DIAG_RUNTIME_STAGE,DIAG_PHYSX,(int)x.files);
            if(px==PHYSX_EXTRACTED&&pl){
                static const char *const physx[]={"physxcudart_20.dll","PhysXDevice.dll"};unsigned added=0;
                for(unsigned i=0;i<2;++i){char f[STORAGE_PATH_MAX];if(!join(f,sizeof(f),dir,physx[i])&&redist_pool_add(pl,f,physx[i],NULL)==REDIST_POOL_ADDED)++added;}
                if(added)diag_emit(DIAG_RUNTIME_STAGE,DIAG_BASE_LAYER,6+10*(int)added);
            }
            else if(px>=PHYSX_NO_INSTALLER)diag_emit(DIAG_RUNTIME_FAILED,DIAG_PHYSX,px*1000+(x.error>0&&x.error<1000?x.error:0));
            /* PhysX System Software (Shadowgrounds: Survivor): the loader beside the program, the engines in the game's
             * .ps5steam/physx/v<version>/ (prefix_registries names that folder for the loader). */
            char exe_path[STORAGE_PATH_MAX],engines[STORAGE_PATH_MAX];
            const char *base=strrchr(p->unwrapped[0]?p->unwrapped:p->executable,'/');base=base?base+1:(p->unwrapped[0]?p->unwrapped:p->executable);
            if(!join(exe_path,sizeof(exe_path),dir,base)&&!join(engines,sizeof(engines),w->game,INSTALL_META "/physx")) {
                px=physx_redist_system(w->game,dir,exe_path,engines,&x);
                if(px==PHYSX_EXTRACTED)diag_emit(DIAG_RUNTIME_STAGE,DIAG_PHYSX,1000+(int)x.files);
                else if(px>=PHYSX_NO_INSTALLER)diag_emit(DIAG_RUNTIME_FAILED,DIAG_PHYSX,100000+px*1000+(x.error>0&&x.error<1000?x.error:0));
            }
            /* Visual C++ runtime DLLs Wine lacks (MFC): from the game's vcredist installers, next to the program. */
            char program[STORAGE_PATH_MAX],builtin[PATH],vwork[STORAGE_PATH_MAX];VcRedistReport v;
            const char *leaf=strrchr(p->unwrapped[0]?p->unwrapped:p->executable,'/');leaf=leaf?leaf+1:(p->unwrapped[0]?p->unwrapped:p->executable);
            if(!join(program,sizeof(program),dir,leaf)&&!join(vwork,sizeof(vwork),w->game,".ps5steam/vcredist")&&
               snprintf(builtin,sizeof(builtin),"%s/win/wine/lib/wine/%s-windows",w->runtime,p->arch==64?"x86_64":"i386")<(int)sizeof(builtin)){
                int vr=vc_redist_prepare_pool(w->game,program,builtin,vwork,pl,&v);
                if(vr==VC_REDIST_EXTRACTED)diag_emit(DIAG_RUNTIME_STAGE,DIAG_VC_REDIST,(int)v.files);
                if(v.pooled)diag_emit(DIAG_RUNTIME_STAGE,DIAG_BASE_LAYER,6+10*(int)v.pooled);
                else if(vr>=VC_REDIST_NO_INSTALLER&&vr!=VC_REDIST_UNCHANGED)diag_emit(DIAG_RUNTIME_FAILED,DIAG_VC_REDIST,vr*1000+(int)(v.missing<1000?v.missing:999));
            }
            /* .NET 7+ with its own CoreCLR: a hard GC heap limit, else its 256 GiB reservation is refused (Slay the Spire 2). */
            DotnetHeapReport dh;
            if(dotnet_heap_limit(w->game,&dh))diag_emit(DIAG_RUNTIME_FAILED,DIAG_DOTNET_HEAP,dh.error);
            else if(dh.changed)diag_emit(DIAG_RUNTIME_STAGE,DIAG_DOTNET_HEAP,(int)dh.changed);
        }
        if(cancelled(cancel)) return fail(r,GAME_LAUNCH_E_CANCELLED,ECANCELED,NO_REASON);
    }
    /* 6. Steamworks layer (gbe_fork from the runtime package) */
    stage(o,r,GAME_LAUNCH_STAGE_STEAMWORKS);
    if(steam_api&&!r->online) {
        /* The runtime package ships gbe_fork in the shared bundle (APP_PATH_GBE/<tag>);
         * a runtime without a "gbe" tag keeps it in <runtime>/steamworks. */
        if(w->gbe[0]?app_paths_build(APP_PATH_GBE,0,w->gbe,w->emulator,sizeof(w->emulator)):join(w->emulator,sizeof(w->emulator),rt,"steamworks"))
            return fail(r,GAME_LAUNCH_E_FAILED,errno,NO_REASON);
        size_t dlc=0,depots=0;
        for(uint32_t i=0;i<w->info.depot_count&&i<STEAM_APPINFO_DEPOTS;++i) {
            uint32_t id=w->info.depots[i].dlc_appid;int seen=0;
            if(!id||!w->dlc_owned[i]||install_options_dlc_off(&w->opts,id)) continue;   /* L2: a DLC turned off is not owned for the game */
            for(size_t k=0;k<dlc;++k) seen|=w->dlc[k]==id;
            if(!seen) w->dlc[dlc++]=id;
        }
        /* Owned DLC without depots (unlocks inside the game files) from the game's
         * listofdlc and the account's licences; a failure keeps the depot list. */
        if(o->owned_dlc&&dlc<STEAMWORKS_DLC_MAX) {
            unsigned extra=0,added=0;uint32_t *more=w->dlc+dlc;
            if(!o->owned_dlc(o->context,appid,more,(unsigned)(STEAMWORKS_DLC_MAX-dlc),&extra,cancel)) {
                if(extra>STEAMWORKS_DLC_MAX-dlc) extra=(unsigned)(STEAMWORKS_DLC_MAX-dlc);
                for(unsigned i=0;i<extra;++i) {
                    uint32_t id=more[i];int seen=!id||id==appid||install_options_dlc_off(&w->opts,id);
                    for(size_t k=0;k<dlc&&!seen;++k) seen=w->dlc[k]==id;
                    if(!seen){w->dlc[dlc++]=id;++added;}   /* compacts in place (dlc <= dlc+i) */
                }
                diag_emit(DIAG_RUNTIME_STAGE,DIAG_DLC_LIST,(int)added);
            }
            if(cancelled(cancel)) return fail(r,GAME_LAUNCH_E_CANCELLED,ECANCELED,NO_REASON);
        }
        for(uint32_t i=0;i<w->record.depot_count&&i<INSTALL_MAX_DEPOTS;++i)if(w->record.depots[i].manifest_gid){
            uint32_t depot=w->record.depots[i].depot_id;
            if(family){
                /* An installed depot can belong to a previously selected copy. */
                unsigned k=0;
                while(k<w->info.depot_count&&k<STEAM_APPINFO_DEPOTS&&w->info.depots[k].depot_id!=depot)++k;
                if(k>=w->info.depot_count||k>=STEAM_APPINFO_DEPOTS)continue;
                uint32_t extra=w->info.depots[k].dlc_appid;
                if(extra&&(!w->dlc_owned[k]||install_options_dlc_off(&w->opts,extra)))continue;
            }
            w->depots[depots++]=depot;
        }
        SteamworksIdentity id;memset(&id,0,sizeof(id));
        uint32_t sdk[STEAMWORKS_SOURCE_SDK_APPS];   /* Source SDK Base apps the account owns (Black Mesa: 215), item 23a */
        id.owned_apps=sdk;id.owned_app_count=steamworks_source_sdk_owned(o->owns,o->context,appid,sdk,STEAMWORKS_SOURCE_SDK_APPS);
        id.appid=appid;id.steamid=steamid;id.language=language;id.languages=languages;id.owned_dlc=w->dlc;id.owned_dlc_count=dlc;
        id.lobby_override=profile_env_value(p,STEAM_LOBBY_SWITCH);
        id.depots=w->depots;id.depot_count=depots;id.branch=w->info.branch;
        id.cloud=w->info.cloud;id.cloud_count=w->info.cloud_count<STEAM_APPINFO_CLOUD?w->info.cloud_count:STEAM_APPINFO_CLOUD;
        id.qd_gamepad=have_image&&(w->image.import_flags&(PE_HINT_QD_INPUT|PE_HINT_QD_GAMEPAD))==(PE_HINT_QD_INPUT|PE_HINT_QD_GAMEPAD);
        SteamInputMap *input=steam_input_map(appid,p,w->game);id.input=input;   /* item 33a; NULL: an earlier map is removed */
        SteamworksLicense licence={appid,steamid,1};
        SteamworksResult result;memset(&result,0,sizeof(result));
        /* Library (steam_api swapped for gbe) or steamclient (the game's signed steam_api kept: games
         * that verify its signature, or the player's choice). A runtime bundle without gbe's
         * steamclient keeps the library mode with a diagnostic. */
        int client=game_profile_steam_client(p,have_image?w->image.import_flags:0);
        if(client&&!steamworks_client_ready(w->emulator,p->arch)){diag_emit(DIAG_RUNTIME_FAILED,DIAG_CLIENT_MISSING,p->arch);client=0;r->steam_client_fallback=1;}
        r->steam_client=(uint8_t)client;diag_emit(DIAG_RUNTIME_STAGE,DIAG_STEAM_MODE,client?2:1);
        int s;
        if(client) {
            /* Valve's steam_api reads steam_appid.txt from the folder the game starts in. */
            const char *run=p->unwrapped[0]?p->unwrapped:p->executable;
            if(p->working_dir[0]) copy_utf8(w->dir,sizeof(w->dir),p->working_dir);
            else {copy_utf8(w->dir,sizeof(w->dir),run);char *slash=strrchr(w->dir,'/');if(slash)*slash=0;else w->dir[0]=0;}
            s=steamworks_apply_client(w->game,w->emulator,p->arch,w->dir,&id,&licence,&result);
        } else s=steamworks_apply(w->game,w->emulator,&id,&licence,&result);
        memory_free(input);
        r->steamworks_dlls=result.found;
        if(s==STEAMWORKS_E_LICENSE) return fail(r,GAME_LAUNCH_E_LICENSE,EACCES,steamworks_message_key(s));
        if(s==STEAMWORKS_E_EMULATOR) return fail(r,GAME_LAUNCH_E_RUNTIME_DAMAGED,ENOENT,steamworks_message_key(s));
        if(s) return fail(r,GAME_LAUNCH_E_STEAMWORKS,result.error?result.error:EIO,steamworks_message_key(s));
    }
    if(cancelled(cancel)) return fail(r,GAME_LAUNCH_E_CANCELLED,ECANCELED,NO_REASON);
    /* 7. Wine prefix from the template of this runtime version */
#if PS5PCGL_STEAM_ONLINE
    if(r->online)r->online_stage=SO_STAGE_PREFIX;
#endif
    stage(o,r,GAME_LAUNCH_STAGE_PREFIX);
    if(app_paths_build(APP_PATH_TEMPLATE,0,r->runtime_version,w->tmpl,sizeof(w->tmpl))||app_paths_build(APP_PATH_PW_PREFIX,appid,NULL,w->prefix,sizeof(w->prefix))||
       app_paths_build(APP_PATH_PW_PREFIXES,0,NULL,w->dir,sizeof(w->dir))) return fail(r,GAME_LAUNCH_E_FAILED,errno,NO_REASON);
    {struct stat st;if(stat(w->tmpl,&st)||!S_ISDIR(st.st_mode)) return fail(r,GAME_LAUNCH_E_RUNTIME_DAMAGED,ENOENT,I18N_MOD_LAUNCH_REASON_NO_TEMPLATE);}
    if(app_paths_mkdirs(w->dir,0777)) return fail(r,GAME_LAUNCH_E_PREFIX,errno,NO_REASON);
    if(prefix_stage(o,w,r,cancel)) {
        int error=errno;
        if(error==ECANCELED) return fail(r,GAME_LAUNCH_E_CANCELLED,error,NO_REASON);
        if(error==ENOSPC) return fail(r,GAME_LAUNCH_E_SPACE,error,NO_REASON);
        return fail(r,GAME_LAUNCH_E_PREFIX,error,error==EIO?I18N_MOD_LAUNCH_REASON_TEMPLATE_DAMAGED:NO_REASON);
    }
    if(windows_reset_finish(w->prefix)) return fail(r,GAME_LAUNCH_E_PREFIX,errno,NO_REASON);   /* 7'. "Reset Windows" (P3) */
#if PS5PCGL_STEAM_ONLINE
    if(r->online){
        char path[PATH],*data=NULL;size_t n=0;
        r->online_stage=SO_STAGE_STEAM2;
        if(join(path,sizeof(path),w->prefix,"drive_c/windows/syswow64/steam.dll"))return online_fail(r,SO_IO);
        int ours=!runtime_read_file(path,STEAM2_LIMIT,&data,&n)&&n==STEAM2_STUB_SIZE&&!memcmp(data,steam2_stub_dll,n);
        memory_free(data);
        if(ours&&unlink(path))return online_fail(r,SO_IO);
        r->online_stage=SO_STAGE_PROFILE;
    }else if(steam_api&&(rc=online_export(steamid,appid,w->prefix,w->game,r->steam_client)))return online_fail(r,rc);
#endif
    if(!r->online)steam2_standin(w,p);   /* 7'a. Steam2 stand-in for 32-bit Steam2-era games: best effort */
    /* 7''. L2 (docs/STEAM_INSTALL_L2.md): the save folders Steam would create, and the steamapps path of the game. */
    if(o->cloud_folders) {
        unsigned made=0;
        if(o->cloud_folders(o->context,appid,steamid,w->game,w->prefix,&w->info,&made)) diag_emit(DIAG_RUNTIME_FAILED,DIAG_CLOUD_FOLDERS,errno);
        else if(made) diag_emit(DIAG_RUNTIME_STAGE,DIAG_CLOUD_FOLDERS,(int)made);
    }
    w->steam_win[0]=0;
    if(r->online){ /* so_prepare publishes the library and keeps the game on Z:. */ }
    else if(w->opts.steam_path!=INSTALL_STEAM_PATH_ON) diag_emit(DIAG_RUNTIME_STAGE,DIAG_STEAM_PATH,3);
    else if(!w->info.install_dir[0]) diag_emit(DIAG_RUNTIME_STAGE,DIAG_STEAM_PATH,4);
    else {
        int sl=runtime_prefix_steam_link_offline(w->prefix,w->info.install_dir,w->game,w->steam_win,sizeof(w->steam_win));
        if(sl<0){diag_emit(DIAG_RUNTIME_FAILED,DIAG_STEAM_PATH,errno);w->steam_win[0]=0;}
        else diag_emit(DIAG_RUNTIME_STAGE,DIAG_STEAM_PATH,sl?2:1);
    }
    /* Valve's steam_api finds gbe's steamclient through the prefix registry (no loader process). */
    if(steam_api&&!r->online) {
        char a[PATH],b[PATH];int rc2;
        if(r->steam_client) {
            if(runtime_windows_path(w->game,STEAMWORKS_CLIENT_DIR "/steamclient.dll",a,sizeof(a))||runtime_windows_path(w->game,STEAMWORKS_CLIENT_DIR "/steamclient64.dll",b,sizeof(b)))
                return fail(r,GAME_LAUNCH_E_STEAMWORKS,ENAMETOOLONG,I18N_MOD_LAUNCH_REASON_CLIENT_PATH);
            rc2=runtime_prefix_steamclient(w->prefix,a,b,RUNTIME_STEAMCLIENT_PID);
            if(rc2<0){int error=errno;diag_emit(DIAG_RUNTIME_FAILED,DIAG_CLIENT_REGISTRY,error);return fail(r,GAME_LAUNCH_E_STEAMWORKS,error,I18N_MOD_LAUNCH_REASON_CLIENT_REGISTRY);}
        } else if(runtime_prefix_steamclient(w->prefix,NULL,NULL,0)<0&&errno!=ENOENT) diag_emit(DIAG_RUNTIME_FAILED,DIAG_CLIENT_REGISTRY,errno);
    }
    prefix_registries(w,r->caps,r->language);   /* 7a. media / .NET registry of the runtime: best effort */
    /* 7b. A21: the Steam ids a Steam client gives its games (Proton's Wine looks a game up by SteamGameId: our Wine 0042's
     * amd_ags hook for 3321460), as HKCU\Environment values - Wine adds them to the game's environment at the start; the
     * title's [debug] env takes no such names. */
    {char id[16],sz[24];snprintf(id,sizeof(id),"%u",appid);
     if(!runtime_reg_sz(sz,sizeof(sz),id)){RuntimeRegValue v[2]={{"Environment","SteamGameId",sz},{"Environment","SteamAppId",sz}};
         int rc3=runtime_prefix_reg_set(w->prefix,"user.reg",v,2);
         if(rc3>=0) diag_emit(DIAG_RUNTIME_STAGE,DIAG_STEAM_ENV,rc3); else diag_emit(DIAG_RUNTIME_FAILED,DIAG_STEAM_ENV,errno);}}
    /* 8. input presets + steam-<appid>.profile */
    stage(o,r,GAME_LAUNCH_STAGE_PROFILE);
    unsigned written=0;
    if(runtime_presets_install(r->caps,&written)) return fail(r,GAME_LAUNCH_E_PROFILE,errno,I18N_MOD_LAUNCH_REASON_PRESETS);
    if(build_spec(o,w,appid,r->caps,r)) return -1;
#if PS5PCGL_STEAM_ONLINE
    if(r->online){
        w->online.launch.language=language;
        r->online_stage=w->online.tile?SO_STAGE_TILE:SO_STAGE_LOGIN;
        rc=online_prepare(&w->online,o->context,o->online_call);
        if(rc&&w->online.blocked&&!cancelled(cancel))return access_failure(r,STEAM_ACCESS_BLOCKED);
        if(rc||cancelled(cancel))return online_fail(r,cancelled(cancel)?SO_CANCEL:rc);
        r->online_stage=SO_STAGE_PROFILE;
    }
#endif
    dxvk_choice(o,w,r);   /* C37: DXVK 3.1.1 or the template's in the prefix (best effort) */
    int render=runtime_profile_render(&w->spec,r->caps,w->text,sizeof(w->text),NULL);
    if(render) {
        I18nCode c;
        if(render==RUNTIME_E_UNSUPPORTED) i18n_code_set(&c,I18N_MOD_LAUNCH_REASON_RUNTIME_OLD);
        else{i18n_code_set(&c,I18N_MOD_LAUNCH_REASON_GENERATOR);i18n_code_int(&c,"code",render);}
        return fail_code(r,GAME_LAUNCH_E_PROFILE,EINVAL,&c);
    }
    if(runtime_profile_install(&w->spec,r->caps,r->profile_sha256)) return fail(r,GAME_LAUNCH_E_PROFILE,errno,I18N_MOD_LAUNCH_REASON_PROFILE_SAVE);
    diag_emit(DIAG_RUNTIME_STAGE,DIAG_PREPARED,r->drm);
    return 0;
}
static void folder_of(const char *path,char *out,size_t capacity);
/* ---------- Epic games (docs/EPIC_LAUNCH.md) ---------- */
#define EPIC_OVT_DIR "drive_c/users/prospero/AppData/Local/Temp"
/* -epiclocale from the game language (Steam API names; the profile's "Język gry" or the default), English otherwise.
 * Epic gives no language list: the language is used as chosen. */
static const char *epic_locale(const GameLaunchOps *o,const GameProfile *profile)
{
    static const char *const map[][2]={{"polish","pl"},{"english","en"},{"german","de"},{"french","fr"},{"spanish","es"},{"latam","es-MX"},
        {"italian","it"},{"portuguese","pt"},{"brazilian","pt-BR"},{"russian","ru"},{"japanese","ja"},{"koreana","ko"},{"schinese","zh-Hans"},
        {"tchinese","zh-Hant"},{"turkish","tr"},{"czech","cs"},{"dutch","nl"},{"swedish","sv"},{"ukrainian","uk"}};
    const char *l=steamworks_language_effective(profile_wanted(o,profile),0,NULL);
    for(size_t i=0;l&&i<sizeof(map)/sizeof(map[0]);++i) if(!strcmp(map[i][0],l)) return map[i][1];
    return EPIC_LAUNCH_DEFAULT_LOCALE;
}
/* The line without the account arguments: manifest launch command, catalog arguments, the profile's arguments (with the words
 * build_spec added: w->epic_args). A program a launcher handed over (handed) gets the profile's words alone: the manifest's
 * command and arguments are its launcher's. */
static int epic_line(const Work *w,int handed,char out[PROSPERO_ARGUMENTS_MAX+1])
{
    const char *part[3]={w->epic.launch_command,w->epic.launch_args,w->epic_args};size_t n=0;out[0]=0;
    for(int i=handed?2:0;i<3;++i) {
        const char *v=part[i];while(*v==' '||*v=='\t')++v;size_t k=strlen(v);while(k&&(v[k-1]==' '||v[k-1]=='\t'))--k;
        if(!k) continue;
        if(n+(n?1:0)+k>PROSPERO_ARGUMENTS_MAX) return -1;
        if(n) out[n++]=' ';
        memcpy(out+n,v,k);n+=k;out[n]=0;
    }
    return epic_launch_count_words(out)<=EPIC_LAUNCH_WORDS_MAX?0:-1;
}
static void epic_params(const GameLaunchOps *o,const Work *w,const EpicSession *s,const char *ovt,EpicLaunchParams *p)
{
    memset(p,0,sizeof(*p));
    p->app_name=w->epic.app_name;p->account_id=s->account_id;p->display_name=s->display_name;p->locale=epic_locale(o,&w->profile);
    p->sandbox_id=w->epic.namespace_id;p->launch_command=w->epic.launch_command;p->extra_command=w->epic.launch_args;
    if(w->handed){p->launch_command=NULL;p->extra_command=NULL;}   /* a launcher's program: the manifest's words are the launcher's */
    p->ovt_path=ovt;p->profile_arguments=w->epic_args;   /* the profile's arguments + engine/recipe words (build_spec) */
}
typedef struct {const GameLaunchOps *o;const EpicSession *s;} ExchangeCtx;
static int epic_exchange_cb(void *ctx,const char *token,char *code,size_t capacity,atomic_int *cancel)
{
    ExchangeCtx *x=ctx;(void)token;
    return x->o->epic_exchange?x->o->epic_exchange(x->o->context,x->s,code,capacity,cancel):-1;
}
/* The catalog asks for the token (required), or the start file has Denuvo, which activates an Epic copy with it: then
 * best effort, the game itself says when it is missing. */
static int epic_ovt_required(const Work *w){return !!(w->epic.flags&EPIC_GAME_OWNERSHIP_TOKEN);}
static int epic_ovt_wanted(const Work *w){return epic_ovt_required(w)||(w->image.import_flags&PE_HINT_DENUVO);}
static int epic_ovt_path(uint32_t appid,char *posix,size_t capacity,char *name,size_t name_capacity)
{
    char prefix[PATH];
    if(app_paths_build(APP_PATH_PW_PREFIX,appid,NULL,prefix,sizeof(prefix))) return -1;
    if(snprintf(name,name_capacity,"ps5pcgl-%u.ovt",(unsigned)GAME_ID_LOCAL(appid))>=(int)name_capacity) return -1;
    return snprintf(posix,capacity,"%s/" EPIC_OVT_DIR,prefix)>=(int)capacity?-1:0;
}
/* Rewrites <stem>.profile without the one-time words (exchange code, ownership token path) and removes the token file.
 * 0 (also when there is nothing to do) or -1 errno. Caller holds game_lock. */
/* Steam launch data cache (<game>/.ps5steam/appinfo.bin): the fixed-size SteamAppInstallInfo and owned-DLC bits of the
 * last online start, so an installed game starts without Steam. A layout/size change of this build makes it a miss. */
#define APPINFO_MAGIC "PS5AIC1"
static int appinfo_path(const char *game,char *out,size_t cap){int n=snprintf(out,cap,"%s/" INSTALL_META "/appinfo.bin",game);return n<0||(size_t)n>=cap?-1:0;}
static int appinfo_cache_save(const char *game,uint32_t appid,const SteamAppInstallInfo *info,const uint8_t *owned){
    /* Keep the pre-branch public cache readable in both directions. */
    size_t bytes=info->branch[0]?sizeof(*info):offsetof(SteamAppInstallInfo,branch);
    char path[PATH];if(appinfo_path(game,path,sizeof(path)))return -1;size_t n=8+12+bytes+STEAM_APPINFO_DEPOTS;
    unsigned char *b=memory_alloc(n);if(!b)return -1;memcpy(b,APPINFO_MAGIC,8);uint32_t h[3]={(uint32_t)bytes,STEAM_APPINFO_DEPOTS,appid};
    memcpy(b+8,h,12);memcpy(b+20,info,bytes);memcpy(b+20+bytes,owned,STEAM_APPINFO_DEPOTS);
    int rc=runtime_write_game_cache(path,b,n)<0?-1:0;memory_free(b);return rc;
}
static int appinfo_cache_load(const char *game,uint32_t appid,SteamAppInstallInfo *info,uint8_t *owned){
    char path[PATH],*text=NULL;size_t size=0;if(appinfo_path(game,path,sizeof(path)))return -1;
    if(runtime_read_file(path,8+12+sizeof(*info)+STEAM_APPINFO_DEPOTS,&text,&size))return -1;
    size_t bytes=info->branch[0]?sizeof(*info):offsetof(SteamAppInstallInfo,branch);
    uint32_t h[3]={0};int ok=size==8+12+bytes+STEAM_APPINFO_DEPOTS&&!memcmp(text,APPINFO_MAGIC,8);
    if(ok){memcpy(h,text+8,12);ok=h[0]==bytes&&h[1]==STEAM_APPINFO_DEPOTS&&h[2]==appid;}
    if(ok&&info->branch[0]){
        const char *tag=text+20+offsetof(SteamAppInstallInfo,branch);
        ok=steam_branch_valid(tag)&&!strcmp(info->branch,tag);
    }
    if(ok){memcpy(info,text+20,bytes);memcpy(owned,text+20+bytes,STEAM_APPINFO_DEPOTS);ok=info->appid==appid||!info->appid;}
    memory_free(text);return ok?0:-1;
}
/* Unity's game .exe is a stub that calls UnityPlayer.dll: the graphics API is only visible in the player next to it
 * (console 2026-10-26: art of rally on "Automatycznie" fell back to wined3d/OpenGL and crashed; DXVK runs it). */
#define GRAPHICS_IMPORTS (PE_IMPORT_D3D8|PE_IMPORT_D3D9|PE_IMPORT_D3D10|PE_IMPORT_D3D11|PE_IMPORT_D3D12|PE_IMPORT_DXGI|PE_IMPORT_OPENGL|PE_IMPORT_VULKAN|PE_IMPORT_DDRAW)
static void unity_player_hint(Work *w,const char *exe){
    if(w->image.import_flags&GRAPHICS_IMPORTS)return;
    char dir[PATH],path[PATH];folder_of(exe,dir,sizeof(dir));
    if(join(path,sizeof(path),w->game,dir[0]?dir:".")||strlen(path)+16>=sizeof(path))return;
    strcat(path,"/UnityPlayer.dll");PeReader reader;if(pe_reader_file(&reader,path))return;
    PeImage *player=memory_alloc(sizeof(*player));
    /* Unity 2021+ players import only OPENGL32 and load Direct3D 11 at run time, their default API (112 Operator, Unity 2022.3,
     * console 2026-11-15: on OpenGL the game got wined3d's d3d11, whose missing IDXGIResource::GetSharedHandle kept its video
     * player - and the loading screen - from ever finishing; DXVK shares the texture). OpenGL alone means Direct3D 11. */
    if(player&&!pe_parse(&reader,player)){uint32_t g=player->import_flags&GRAPHICS_IMPORTS;
        if(g==PE_IMPORT_OPENGL)g=PE_IMPORT_D3D11;
        w->image.import_flags|=g;}
    memory_free(player);pe_reader_close(&reader);
}
/* A packed or encrypted start file (Shadowgrounds: sections .text and .rsrc, imports only kernel32) hides the graphics API its
 * engine library beside it imports (storm3dv2.dll -> d3d9.dll): with no graphics import and at most SIBLING_IMPORTS imported
 * DLLs (not .NET), the import tables of the .dll files in the same folder decide - Direct3D 8-11/DXGI (DXVK), OpenGL, DirectDraw
 * (pe_recommend_graphics as for the program's own imports; Direct3D 12 and Vulkan of a side library are not trusted). Bounded:
 * at most SIBLING_FILES .dll files, each a regular file of at most SIBLING_SIZE bytes, no subfolders. Read at every start (the
 * files on disk, not the install scan); a graphics choice of the player wins over the detection as always. */
#define SIBLING_IMPORTS 4u
#define SIBLING_FILES 64u
#define SIBLING_SIZE (256ull*1024u*1024u)
#define SIBLING_GRAPHICS (PE_IMPORT_D3D8|PE_IMPORT_D3D9|PE_IMPORT_D3D10|PE_IMPORT_D3D11|PE_IMPORT_DXGI|PE_IMPORT_OPENGL|PE_IMPORT_DDRAW)
static void sibling_graphics(Work *w,const char *exe){
    const PeImage *m=&w->image;
    if((m->import_flags&GRAPHICS_IMPORTS)||m->is_dotnet||!m->imports_valid||m->import_dll_count+m->delay_dll_count>SIBLING_IMPORTS)return;
    char rel[PATH],dir[PATH];folder_of(exe,rel,sizeof(rel));
    if(join(dir,sizeof(dir),w->game,rel[0]?rel:"."))return;
    DIR *d=opendir(dir);if(!d)return;
    PeImage *lib=memory_alloc(sizeof(*lib));if(!lib){closedir(d);return;}
    uint32_t found=0;unsigned read=0,full=0;struct dirent *e;
    while((e=readdir(d))){
        if(!ends_ci(e->d_name,".dll"))continue;
        if(read>=SIBLING_FILES){full=1;break;}
        char path[PATH];struct stat st;PeReader reader;
        if(join(path,sizeof(path),dir,e->d_name)||lstat(path,&st)||!S_ISREG(st.st_mode)||(uint64_t)st.st_size>SIBLING_SIZE)continue;
        ++read;
        if(pe_reader_file(&reader,path))continue;
        if(!pe_parse(&reader,lib)&&lib->is_dll)found|=lib->import_flags&SIBLING_GRAPHICS;
        pe_reader_close(&reader);
    }
    closedir(d);memory_free(lib);
    w->image.import_flags|=found;
    diag_emit(DIAG_RUNTIME_STAGE,DIAG_GRAPHICS_SIBLING,(int)(found+(full?1000u:0u)));
}
/* Ren'Py: the stub beside renpy/ hands off to lib/<platform>/<name>.exe. A later start can already point
 * there. Only check those two levels within the installation; neither marker can be a file or a link. */
static int renpy_windows(const char *name)
{
    if(!strncasecmp(name,"py",2)){
        const char *dash=strchr(name+2,'-');
        if(!dash||dash==name+2)return 0;
        name=dash+1;
    }
    return !strncasecmp(name,"windows-",8)&&name[8];
}
static int renpy_layout(const char *game,const char *rel,const char *dir,int marker)
{
    char lib[PATH],path[PATH];struct stat st;
    if(renpy_windows(leaf(rel))){
        char parent[PATH],root[PATH];folder_of(rel,parent,sizeof(parent));
        if(ieq(leaf(parent),"lib")&&!join(lib,sizeof(lib),game,parent)&&!lstat(lib,&st)&&S_ISDIR(st.st_mode)&&
           !lstat(dir,&st)&&S_ISDIR(st.st_mode)){
            folder_of(lib,root,sizeof(root));
            if(subdir_ci(root,"renpy",path,sizeof(path)))return 1;
        }
    }
    if(!marker||!subdir_ci(dir,"renpy",path,sizeof(path))||!subdir_ci(dir,"lib",lib,sizeof(lib)))return 0;
    DIR *d=opendir(lib);if(!d)return 0;
    struct dirent *e;int found=0;
    for(unsigned i=0;i<256&&!found&&(e=readdir(d));++i)
        if(renpy_windows(e->d_name)&&!join(path,sizeof(path),lib,e->d_name)&&!lstat(path,&st)&&S_ISDIR(st.st_mode))found=1;
    closedir(d);return found;
}
/* Engines told by the files beside the start file (from Playden's game_probe.cpp, leolobato/playden-ps5, GPL-3.0: the rules,
 * written anew). Those that load their graphics library at run time get it as an import hint, so the detection picks the path
 * that draws them: LÖVE (love.dll), Java (a jre folder, or java/javaw.exe: LWJGL, libGDX - Slay the Spire) and XNA games on Wine
 * Mono's FNA (an assembly naming XNA's game or graphics parts: Microsoft.Xna.Framework.Game/.Graphics or GraphicsDeviceManager -
 * Celeste; "No matching GL pixel format" otherwise; the framework's name alone is not a game: Borderlands 2's launcher reads
 * the pad through Microsoft.Xna.Framework.Input) draw with OpenGL; HashLink (libhl.dll or hlboot.dat) with what its .hdll
 * beside it names (directx: Dead Cells, sdl: OpenGL); GameMaker (data.win) with Direct3D 11. Unity (UnityPlayer.dll) and Godot
 * (<stem>.pck) are remembered for their arguments (build_spec). A program that names a graphics library itself keeps it.
 * Night 2026-11-16 (PEERS A20/A22): NW.js (nw.dll, nw_elf.dll, nw.pak or package.nw beside the program: RPG Maker MV/MZ) draws
 * WebGL through ANGLE's Direct3D 11 - DXVK, and gets its one-process words in build_spec; FNA without FNA3D (FNA.dll beside, no
 * FNA3D.dll: FNA before 2020 draws only with OpenGL) and MonoGame's DesktopGL (MonoGame.Framework.dll and SDL2.dll, no SharpDX
 * library: the DirectX build has those) - OpenGL (PC5 pc5_gl_framework_beside); SIL (FTL: the SIL_WINDOWS_USE_ settings named in
 * the program) - OpenGL even when the program also names Direct3D (it quits right after setting up video on DXVK); a 32-bit
 * program linked by Watcom (its BEGTEXT or DGROUP section: Fallout 1/2) - the x86 translator (build_spec): Watcom's runtime
 * reloads FS, whose base on the native WoW64 CPU is then not the thread's TEB.
 * Night 2026-11-16/17 (console, ARMA: Cold War Assault Remastered, GOG, Remastered\PoseidonGame.exe: 64-bit, SDL + OpenGL 3.3):
 * a program (32- or 64-bit) whose imports name OPENGL32 and none of d3d8, d3d9, d3d10 (any), d3d11, d3d12, dxgi, ddraw draws with OpenGL
 * - no Direct3D 12 hint from a d3d12.dll name in the file (a statically linked SDL names its renderers) or the Agility SDK
 * beside it; "Automatycznie" gave the Direct3D path and an empty opengl32 ("No matching GL pixel format", a crash), OpenGL
 * (Zink) runs it. Every engine rule above wins (Unity: 112 Operator's UnityPlayer.dll imports only OPENGL32 yet needs
 * Direct3D 11 - unity_player_hint), so the rule looks only at a program no engine rule claimed. */
static void engine_hints(Work *w,const char *exe){
    w->imports_dxgi=(w->image.import_flags&PE_IMPORT_DXGI)!=0;
    w->engine=ENGINE_NONE;w->gl_only=0;w->watcom=(uint8_t)watcom_image(&w->image);unity_player_hint(w,exe);
    char rel[PATH],dir[PATH],stem[PATH];folder_of(exe,rel,sizeof(rel));
    if(join(dir,sizeof(dir),w->game,rel[0]?rel:"."))return;
    copy_utf8(stem,sizeof(stem),leaf(exe));{char *dot=strrchr(stem,'.');if(dot)*dot=0;}
    enum {UNITY=1,PCK=2,LOVE=4,HL=8,HL_DX=16,HL_SDL=32,GM=64,JRE=128,NWJS=256,FNA=512,FNA3D=1024,MONOGAME=2048,SDL2=4096,SHARPDX=8192,RENPY=16384};
    unsigned seen=0;
    DIR *d=opendir(dir);
    if(d){struct dirent *e;
     while((e=readdir(d))){
      const char *n=e->d_name;size_t k=strlen(n),m=strlen(stem);
      if(ieq(n,"UnityPlayer.dll"))seen|=UNITY;else if(ieq(n,"love.dll"))seen|=LOVE;else if(ieq(n,"data.win"))seen|=GM;
      else if(ieq(n,"libhl.dll")||ieq(n,"hlboot.dat"))seen|=HL;else if(ieq(n,"directx.hdll"))seen|=HL_DX;else if(ieq(n,"sdl.hdll"))seen|=HL_SDL;
      else if(ieq(n,"jre"))seen|=JRE;
      else if(ieq(n,"renpy"))seen|=RENPY;
      else if(ieq(n,"nw.dll")||ieq(n,"nw_elf.dll")||ieq(n,"nw.pak")||ieq(n,"package.nw"))seen|=NWJS;
      else if(ieq(n,"FNA.dll"))seen|=FNA;else if(ieq(n,"FNA3D.dll"))seen|=FNA3D;
      else if(ieq(n,"MonoGame.Framework.dll"))seen|=MONOGAME;else if(ieq(n,"SDL2.dll"))seen|=SDL2;
      else if(k>=7&&!strncasecmp(n,"SharpDX",7))seen|=SHARPDX;
      else if(k==m+4&&!strncasecmp(n,stem,m)&&ieq(n+m,".pck"))seen|=PCK;
     }
     closedir(d);}
    uint32_t f=w->image.import_flags,hint=0;int rule=0,force=0;
    const uint32_t direct3d=PE_IMPORT_D3D8|PE_IMPORT_D3D9|PE_IMPORT_D3D10|PE_IMPORT_D3D11|PE_IMPORT_D3D12|PE_IMPORT_DXGI;
    if(seen&UNITY)w->engine=ENGINE_UNITY;
    else if(seen&PCK)w->engine=ENGINE_GODOT;
    else if(seen&HL){w->engine=ENGINE_OTHER;hint=seen&HL_DX?PE_IMPORT_D3D11:seen&HL_SDL?PE_IMPORT_OPENGL:0;}
    else if(seen&GM){w->engine=ENGINE_OTHER;hint=PE_IMPORT_D3D11;}
    else if(seen&LOVE){w->engine=ENGINE_OTHER;hint=PE_IMPORT_OPENGL;}
    else if(ieq(leaf(exe),"java.exe")||ieq(leaf(exe),"javaw.exe")||((seen&JRE)&&!(f&direct3d))){w->engine=ENGINE_OTHER;hint=PE_IMPORT_OPENGL;}
    else if(seen&NWJS){w->engine=ENGINE_NWJS;hint=PE_IMPORT_D3D11;rule=ENGINE_RULE_NWJS;}
    /* pygame_sdl2 loads opengl32 at run time (Steam 877360), even with ANGLE libraries beside the player. */
    else if(renpy_layout(w->game,rel,dir,seen&RENPY)){
        w->engine=ENGINE_OTHER;hint=PE_IMPORT_OPENGL;force=1;rule=ENGINE_RULE_RENPY;w->gl_only=1;}
    else if((seen&FNA)&&!(seen&FNA3D)){w->engine=ENGINE_OTHER;hint=PE_IMPORT_OPENGL;rule=ENGINE_RULE_FNA;}
    else if((seen&(MONOGAME|SDL2))==(MONOGAME|SDL2)&&!(seen&SHARPDX)){w->engine=ENGINE_OTHER;hint=PE_IMPORT_OPENGL;rule=ENGINE_RULE_MONOGAME;}
    else if(w->image.is_dotnet&&!(f&GRAPHICS_IMPORTS)){
        char path[PATH];PeReader reader;
        static const char *const xna[]={"Microsoft.Xna.Framework.Game","Microsoft.Xna.Framework.Graphics","GraphicsDeviceManager"};
        if(!join(path,sizeof(path),w->game,exe)&&!pe_reader_file(&reader,path)){
            if(pe_scan_markers(&reader,PE_MARKER_SCAN_LIMIT/8,xna,3)>0){w->engine=ENGINE_OTHER;hint=PE_IMPORT_OPENGL;rule=ENGINE_RULE_XNA;}
            pe_reader_close(&reader);}
    }
    else if(!w->image.is_dotnet&&!(f&(PE_IMPORT_D3D12|PE_IMPORT_VULKAN))&&(!(f&GRAPHICS_IMPORTS)||((f&PE_IMPORT_OPENGL)&&(f&direct3d)))){
        /* SIL (FTL): its settings' names in the program; OpenGL even over a Direct3D import of the program. Read only where
         * the imports leave the API open: none at all (loaded at run time) or OpenGL next to Direct3D. */
        char path[PATH];PeReader reader;static const char *const sil[]={"SIL_WINDOWS_USE_"};
        if(!join(path,sizeof(path),w->game,exe)&&!pe_reader_file(&reader,path)){
            if(pe_scan_markers(&reader,SIL_SCAN_LIMIT,sil,1)>0){w->engine=ENGINE_OTHER;hint=PE_IMPORT_OPENGL;force=1;rule=ENGINE_RULE_SIL;}
            pe_reader_close(&reader);}
    }
    if(force)w->image.import_flags=(f&~GRAPHICS_IMPORTS)|hint;
    else if(hint&&!(f&GRAPHICS_IMPORTS))w->image.import_flags|=hint;
    if(w->engine==ENGINE_NONE&&!rule&&!hint&&(f&PE_IMPORT_OPENGL)&&!(f&(direct3d|PE_IMPORT_DDRAW))){
        w->gl_only=1;rule=ENGINE_RULE_GL_ONLY;}
    if(w->gl_only)w->image.import_flags&=~(uint32_t)PE_HINT_D3D12;   /* content_hints adds none */
    if(rule)diag_emit(DIAG_RUNTIME_STAGE,DIAG_ENGINE_RULE,rule);
    if(w->watcom)diag_emit(DIAG_RUNTIME_STAGE,DIAG_ENGINE_RULE,ENGINE_RULE_WATCOM);
    if(w->engine==ENGINE_NONE)sibling_graphics(w,exe);
}
/* Content markers of the shipped input libraries and of the executable (pe_image.h PE_HINT_*): the DualSense support of
 * that build and Direct3D 12 loaded on demand. A file that cannot be read gives no hint (the Xbox pad stays). */
static void content_hints(Work *w,const char *exe_path){
    static const char *const sdl[]={"SDL_JOYSTICK_HIDAPI_PS5"},*const unity[]={"DualSenseGamepadHID"},*const rewired[]={"DualSense"};
    for(unsigned i=0;i<w->marker_count&&i<GAME_LAUNCH_MARKER_FILES;++i){
        unsigned kind=w->marker_kind[i];uint32_t bit=kind==MARKER_SDL?PE_HINT_SDL_PS5:kind==MARKER_UNITY?PE_HINT_UNITY_DUALSENSE:PE_HINT_REWIRED_DUALSENSE;
        if(w->image.import_flags&bit) continue;
        char path[PATH];PeReader reader;if(join(path,sizeof(path),w->game,w->marker_path[i])||pe_reader_file(&reader,path)) continue;
        int64_t found=pe_scan_markers(&reader,PE_MARKER_SCAN_LIMIT,kind==MARKER_SDL?sdl:kind==MARKER_UNITY?unity:rewired,1);
        pe_reader_close(&reader);
        if(found>0) w->image.import_flags|=bit;
    }
    /* A statically linked SDL, or d3d12.dll named for LoadLibrary: only when the imports did not say it already. */
    static const char *const exe[]={"SDL_JOYSTICK_HIDAPI_PS5","d3d12.dll"};
    uint32_t f=w->image.import_flags;
    /* Quantic Dream's engine only in a 64-bit executable that imports steam_api64 (its Steam builds). */
    unsigned want=(f&PE_HINT_SDL_PS5?0:1u)|(f&(PE_IMPORT_D3D12|PE_HINT_D3D12)||w->gl_only?0:2u)|(f&PE_IMPORT_STEAM_API64?12u:0);
    if(!exe_path||!exe_path[0]||!want) return;
    PeReader reader;if(pe_reader_file(&reader,exe_path)) return;
    /* The executable is read on every launch: its first 32 MiB (.rdata of a statically linked SDL sits well inside;
     * Beyond: Two Souls' RTTI names at 27.7 MiB). */
    static const char *const qd[]={"SDL_JOYSTICK_HIDAPI_PS5","d3d12.dll",".?AVINPUT_API_STEAM@KINPUT@QDT@@","GamepadSetting"};
    int64_t found=pe_scan_markers(&reader,PE_MARKER_SCAN_LIMIT/2,want&12u?qd:exe,want&12u?4:2);pe_reader_close(&reader);
    if(found>0){if((found&1)&&(want&1))w->image.import_flags|=PE_HINT_SDL_PS5;if((found&2)&&(want&2))w->image.import_flags|=PE_HINT_D3D12;
     if(found&4){w->image.import_flags|=PE_HINT_QD_INPUT;if(found&8)w->image.import_flags|=PE_HINT_QD_GAMEPAD;}}
}
/* A22 (Playden's game_settings AcceptUe3Eula, written anew): a UDK game - its start file in Binaries/Win32 or Binaries/Win64,
 * beside them Binaries/InstallInfo.xml (one <InstallGuidString>) and Binaries/UnSetup.exe - opens
 * HKLM\Software\Microsoft\Windows\CurrentVersion\Uninstall\UDK-<guid> (32-bit view, then 64-bit) for EULAAccepted; without it
 * the game runs "UnSetup.exe /EULA", which the console cannot start. Both views get dword 1. */
#define UDK_INFO_LIMIT (64u*1024u)
static void udk_eula(Work *w,const char *exe)
{
    char rel[PATH],bin[PATH],path[PATH],*text=NULL;size_t size=0;
    folder_of(exe,rel,sizeof(rel));
    for(char *c=rel;*c;++c) if(*c=='\\')*c='/';
    char *platform=strrchr(rel,'/');const char *plat=platform?platform+1:rel;
    if(!ieq(plat,"Win32")&&!ieq(plat,"Win64")) return;
    if(platform)*platform=0;else rel[0]=0;
    const char *binaries=strrchr(rel,'/');binaries=binaries?binaries+1:rel;
    if(!rel[0]||!ieq(binaries,"Binaries")||join(bin,sizeof(bin),w->game,rel)||!dir_has_ci(bin,"UnSetup.exe")) return;
    DIR *d=opendir(bin);struct dirent *e;char name[256]="";
    if(d){while((e=readdir(d)))if(ieq(e->d_name,"InstallInfo.xml")){copy_utf8(name,sizeof(name),e->d_name);break;}closedir(d);}
    if(!name[0]||join(path,sizeof(path),bin,name)||runtime_read_file(path,UDK_INFO_LIMIT,&text,&size)) return;
    static const char open_tag[]="<InstallGuidString>",close_tag[]="</InstallGuidString>";
    char guid[37]="";const char *a=strstr(text,open_tag);
    if(a&&!strstr(a+1,open_tag)){
        a+=sizeof(open_tag)-1;const char *b=strstr(a,close_tag);
        while(b&&a<b&&(*a==' '||*a=='\t'||*a=='\r'||*a=='\n'))++a;
        while(b&&b>a&&(b[-1]==' '||b[-1]=='\t'||b[-1]=='\r'||b[-1]=='\n'))--b;
        int ok=b&&b-a==36;
        for(int i=0;ok&&i<36;++i){char c=a[i];ok=(i==8||i==13||i==18||i==23)?c=='-':((c>='0'&&c<='9')||(c>='a'&&c<='f')||(c>='A'&&c<='F'));}
        if(ok){memcpy(guid,a,36);guid[36]=0;}
    }
    memory_free(text);
    if(!guid[0]){diag_emit(DIAG_RUNTIME_STAGE,DIAG_UDK_EULA,2);return;}
    char k64[160],k32[180];
    snprintf(k64,sizeof(k64),"Software\\\\Microsoft\\\\Windows\\\\CurrentVersion\\\\Uninstall\\\\UDK-%s",guid);
    snprintf(k32,sizeof(k32),"Software\\\\Wow6432Node\\\\Microsoft\\\\Windows\\\\CurrentVersion\\\\Uninstall\\\\UDK-%s",guid);
    RuntimeRegValue v[2]={{k64,"EULAAccepted","dword:00000001"},{k32,"EULAAccepted","dword:00000001"}};
    int rc=runtime_prefix_reg_set(w->prefix,"system.reg",v,2);
    if(rc>=0) diag_emit(DIAG_RUNTIME_STAGE,DIAG_UDK_EULA,rc); else diag_emit(DIAG_RUNTIME_FAILED,DIAG_UDK_EULA,errno);
}
/* PEERS C40: the fixes table's registry values (user.reg, system.reg) before the recipe's, which win on the same value. */
static void fixes_prefix(Work *w)
{
    const GameFix *rows;int off;unsigned n=fixes_rows(w,w->profile.appid,&rows,&off);
    if(!n) return;
    unsigned bits=game_fixes_prefix(rows,n,w->prefix);
    if(bits&GAME_FIXES_FAILED) diag_emit(DIAG_RUNTIME_FAILED,DIAG_GAME_FIXES,errno);
    else if(bits) diag_emit(DIAG_RUNTIME_STAGE,DIAG_GAME_FIXES,(int)bits);
}
/* A24: what a recipe puts into the prefix and beside the game before the start: the Windows version of its program (user.reg
 * AppDefaults; the start file's name and, for a SteamStub-free copy, the copy's), an installer's keys (system.reg, both
 * registry views: Pro Evolution Soccer 6 - its folder as installdir, lang_<c> = 1 for each dat/<c>_text.afs it has, the first
 * when it has none), and a file beside the start file when the game has none (GTA IV's commandline.txt). */
/* 1.4.8 (#8): BeamNG.drive's first start in a prefix finds its own settings files with what plays on the console - 1080p (or the
 * profile's smaller desktop) without a window frame, every quality at Low - and its online features and telemetry off, so that it
 * does not ask. The names and values are those the game saved itself on the console (0.41); it applies what a file has and keeps its
 * defaults for the rest. A file that is there is the player's and is never touched. The game keeps the second file twice (its cloud
 * copy): written only when neither is there. 0 nothing to do, 1 written, -1 (errno). */
#define BEAM_DATA "drive_c/users/prospero/AppData/Local/BeamNG"
#define BEAM_SETTINGS BEAM_DATA "/BeamNG.drive/current/settings"
#define BEAM_CLOUD BEAM_DATA "/BeamNG.drive.cloud/settings/cloud"
static int beam_file(const Work *w,const char *folder,char *dir,char *path)
{
    struct stat st;if(join(dir,PATH,w->prefix,folder)||join(path,PATH,dir,"settings.json")) return -1;
    return !lstat(path,&st)?1:errno==ENOENT||errno==ENOTDIR?0:-1;
}
static int beam_settings(const Work *w,const GameRuntimeOptions *ro)
{
    static const char online[]="{\n  \"onlineFeatures\":\"disable\",\n  \"telemetry\":\"disable\"\n}\n";
    char dir[PATH],path[PATH],cdir[PATH],cpath[PATH],text[1024];int wrote=0;
    unsigned width=ro->desktop_width,height=ro->desktop_height;
    if(!width||!height||width>1920||height>1080){width=1920;height=1080;}
    int there=beam_file(w,BEAM_SETTINGS,dir,path);if(there<0) return -1;
    if(!there) {
        int n=snprintf(text,sizeof(text),"{\n  \"GraphicAnisotropic\":2,\n  \"GraphicAntialias\":4,\n  \"GraphicCloudsQuality\":\"Low\",\n  \"GraphicClusteredQuality\":\"Low\",\n"
            "  \"GraphicDisplayModes\":\"Borderless\",\n  \"GraphicDisplayRefreshRates\":60,\n  \"GraphicDisplayResolutions\":\"%u %u\",\n  \"GraphicDynMirrorsQuality\":\"Disabled\",\n"
            "  \"GraphicGrassDensity\":0.25,\n  \"GraphicLightingQuality\":\"Low\",\n  \"GraphicMaxDecalCount\":3000,\n  \"GraphicMeshQuality\":\"Low\",\n"
            "  \"GraphicOverallQuality\":\"Low\",\n  \"GraphicShadowsQuality\":\"Low\",\n  \"GraphicTerrainQuality\":\"Low\",\n  \"GraphicTextureQuality\":\"Low\",\n"
            "  \"PostFXSSAOGeneralEnabled\":false,\n  \"PostFXSSAOGeneralQuality\":\"Off\",\n  \"PostFXScreenSpaceShadowsEnabled\":false,\n  \"SkipGenerateLicencePlate\":true\n}\n",width,height);
        if(n<0||(size_t)n>=sizeof(text)){errno=ENOSPC;return -1;}
        if(app_paths_mkdirs(dir,0777)||runtime_write_atomic(path,text,(size_t)n,0666)<0) return -1;
        wrote=1;
    }
    there=beam_file(w,BEAM_SETTINGS "/cloud",dir,path);if(there<0) return -1;
    int cloud=beam_file(w,BEAM_CLOUD,cdir,cpath);if(cloud<0) return -1;
    if(!there&&!cloud) {
        if(app_paths_mkdirs(cdir,0777)||runtime_write_atomic(cpath,online,sizeof(online)-1,0666)<0||
           app_paths_mkdirs(dir,0777)||runtime_write_atomic(path,online,sizeof(online)-1,0666)<0) return -1;
        wrote=1;
    }
    return wrote;
}
static void recipe_prefix(Work *w,uint32_t appid,uint32_t caps)
{
    const GameProfile *p=&w->profile;const GameRecipe *r=recipe_for(appid,w->game,p->executable);unsigned took=0;
    const D3d12Game *kit=r?d3d12_game(p->executable):NULL;
    /* Also take our core back if the player changes the start file. */
    char marker[PATH];
    if(kit||(!join(marker,sizeof(marker),w->prefix,"drive_c/windows/" REMEDY_MARKER)&&!access(marker,F_OK))) {
        int on=kit&&d3d12_recipe(kit,p,w->runtime,caps),rc=on&&kit->renderer?remedy_settings(kit,w->prefix):0;
        if(rc>0) took|=RECIPE_FILE; else if(rc<0) diag_emit(DIAG_RUNTIME_FAILED,DIAG_RECIPE,errno);
        char version[32];rc=d3d12_core(w->runtime,w->tmpl,w->prefix,runtime_prefix_thin(w->prefix,version)==1,on?kit:NULL);
        if(rc==1) took|=RECIPE_FILE; else if(rc) diag_emit(DIAG_RUNTIME_FAILED,DIAG_RECIPE,rc==2?EEXIST:errno);
    }
    if(!r) return;
    char rel[PATH],dir[PATH];folder_of(p->executable,rel,sizeof(rel));
    if(join(dir,sizeof(dir),w->game,rel[0]?rel:".")) return;
    if(r->windows) {
        char k1[160],k2[160],version[32];const char *names[2]={leaf(p->executable),p->unwrapped[0]?leaf(p->unwrapped):NULL};
        RuntimeRegValue v[2];unsigned n=0;
        if(!runtime_reg_sz(version,sizeof(version),r->windows)) {
            if(snprintf(k1,sizeof(k1),"Software\\\\Wine\\\\AppDefaults\\\\%s",names[0])<(int)sizeof(k1)) v[n++]=(RuntimeRegValue){k1,"Version",version};
            if(names[1]&&!ieq(names[1],names[0])&&snprintf(k2,sizeof(k2),"Software\\\\Wine\\\\AppDefaults\\\\%s",names[1])<(int)sizeof(k2))
                v[n++]=(RuntimeRegValue){k2,"Version",version};
        }
        if(n&&runtime_prefix_reg_set(w->prefix,"user.reg",v,n)>=0) took|=RECIPE_WINDOWS;
        else diag_emit(DIAG_RUNTIME_FAILED,DIAG_RECIPE,errno);
    }
    if(r->keys==RECIPE_KEYS_PES6) {
        static const char langs[]="efgisp";
        char win[600],sz[700],data[PATH],afs[16];int any=0;uint8_t has[sizeof(langs)-1];
        char names[sizeof(langs)-1][8];
        if(!runtime_windows_path(dir,NULL,win,sizeof(win)-2)) {
            size_t n=strlen(win);if(n&&win[n-1]!='\\'){win[n]='\\';win[n+1]=0;}
            for(unsigned i=0;i<sizeof(langs)-1;++i){snprintf(afs,sizeof(afs),"%c_text.afs",langs[i]);
                has[i]=(uint8_t)(!join(data,sizeof(data),dir,"dat")&&dir_has_ci(data,afs));any|=has[i];snprintf(names[i],sizeof(names[i]),"lang_%c",langs[i]);}
            if(!any) has[0]=1;
            RuntimeRegValue v[2*(sizeof(langs)+1)];unsigned n2=0;
            static const char *const keys[2]={"Software\\\\KONAMIPES6\\\\PES6","Software\\\\Wow6432Node\\\\KONAMIPES6\\\\PES6"};
            static const char *const subs[2]={"Software\\\\KONAMIPES6\\\\PES6\\\\1.0","Software\\\\Wow6432Node\\\\KONAMIPES6\\\\PES6\\\\1.0"};
            if(!runtime_reg_sz(sz,sizeof(sz),win)) {
                for(unsigned k=0;k<2;++k){
                    v[n2++]=(RuntimeRegValue){keys[k],"installdir",sz};
                    for(unsigned i=0;i<sizeof(langs)-1;++i) v[n2++]=(RuntimeRegValue){keys[k],names[i],has[i]?"dword:00000001":"dword:00000000"};
                    v[n2++]=(RuntimeRegValue){subs[k],NULL,NULL};
                }
                if(runtime_prefix_reg_set(w->prefix,"system.reg",v,n2)>=0) took|=RECIPE_KEYS;
                else diag_emit(DIAG_RUNTIME_FAILED,DIAG_RECIPE,errno);
            }
        }
    }
    if(r->program==beam_engine) {
        int rc=beam_settings(w,&p->runtime);
        if(rc>0) took|=RECIPE_FILE; else if(rc<0) diag_emit(DIAG_RUNTIME_FAILED,DIAG_RECIPE,errno);
    }
    if(r->file&&r->text) {
        char path[PATH],text[1024],num[8];struct stat st;size_t o=0;
        unsigned width=p->runtime.desktop_width?p->runtime.desktop_width:1920u,height=p->runtime.desktop_height?p->runtime.desktop_height:1080u;
        int missing=!dir_has_ci(dir,r->file)&&!join(path,sizeof(path),dir,r->file)&&lstat(path,&st)&&errno==ENOENT;
        for(const char *c=r->text;missing&&*c&&o+8<sizeof(text);){
            if(!strncmp(c,"{width}",7)){snprintf(num,sizeof(num),"%u",width);memcpy(text+o,num,strlen(num));o+=strlen(num);c+=7;}
            else if(!strncmp(c,"{height}",8)){snprintf(num,sizeof(num),"%u",height);memcpy(text+o,num,strlen(num));o+=strlen(num);c+=8;}
            else text[o++]=*c++;
        }
        if(missing){if(runtime_write_atomic(path,text,o,0644)>=0)took|=RECIPE_FILE;else diag_emit(DIAG_RUNTIME_FAILED,DIAG_RECIPE,errno);}
    }
    if(took) diag_emit(DIAG_RUNTIME_STAGE,DIAG_RECIPE,(int)took);
}
static int cjk_font_ready(const char *prefix)
{
    char path[PATH], base[PATH], version[32];
    struct stat st;
    if (!join(path,sizeof(path),prefix,"drive_c/windows/Fonts/" RUNTIME_CJK_FONT) && !stat(path,&st))
        return S_ISREG(st.st_mode);
    if (runtime_prefix_thin(prefix,version)!=1 || app_paths_build(APP_PATH_PW_BASE,0,NULL,base,sizeof(base)) ||
        runtime_base_ready(base,version)!=1) return 0;
    int n = snprintf(path,sizeof(path),"%s/%s/windows/Fonts/" RUNTIME_CJK_FONT,base,version);
    return n>0 && n<(int)sizeof(path) && !stat(path,&st) && S_ISREG(st.st_mode);
}

/* Registry fragments of the runtime (RUNTIME_CAP_MEDIA: prefix-media.reg, RUNTIME_CAP_DOTNET: prefix-dotnet.reg) merged
 * once into the prefix's system.reg: prefixes made by an older template get the new classes (wineboot does not run in
 * the title). Runtime .23 (PEERS B32): prefix-wgi.reg (WGI ArcadeStick/FlightStick, Wine 1138) has no capability bit left -
 * merged when the runtime folder carries the file (kind 2; an older runtime has none: nothing, no diag). Runtime .39:
 * prefix-cjk.reg (kind 3, stamp cjk) when the runtime has it and the CJK font is in the prefix or its ready base - missing
 * Fonts/FontSubstitutes values and SystemLink entries added, existing ones win (runtime_prefix_cjk_registry). runtime.stage
 * DIAG_PREFIX_REGISTRY = kind*4 + 0 merged / 1 already / 2 failed (runtime.failed with errno). */
static void prefix_registries(Work *w,uint32_t caps,const char *language){
    static const struct {uint32_t cap;const char *file,*stamp;} list[]={{RUNTIME_CAP_MEDIA,RUNTIME_MEDIA_REG,"media"},{RUNTIME_CAP_DOTNET,RUNTIME_DOTNET_REG,"dotnet"},
                                                                       {0,RUNTIME_WGI_REG,"wgi"}};
    for(unsigned i=0;i<sizeof(list)/sizeof(list[0]);++i){
        if(list[i].cap&&!(caps&list[i].cap)) continue;
        char path[PATH];int bad=join(path,sizeof(path),w->runtime,list[i].file);struct stat st;
        if(!list[i].cap&&(bad||lstat(path,&st)||!S_ISREG(st.st_mode))) continue;   /* the file is the announcement */
        int rc=bad?-1:runtime_prefix_registry(w->prefix,path,list[i].stamp);
        int error=errno;
        diag_emit(DIAG_RUNTIME_STAGE,DIAG_PREFIX_REGISTRY,(int)i*4+(rc<0?2:rc));
        if(rc<0) diag_emit(DIAG_RUNTIME_FAILED,DIAG_PREFIX_REGISTRY,error);
    }
    /* The CJK fragment applies after prefix refresh, while the game lock is held and before Wine opens the hive. */
    {
        char path[PATH];
        struct stat st;
        if (!join(path,sizeof(path),w->runtime,RUNTIME_CJK_REG) && !lstat(path,&st) && S_ISREG(st.st_mode) &&
            cjk_font_ready(w->prefix)) {
            int rc = runtime_prefix_cjk_registry(w->prefix,path), error = errno;
            diag_emit(DIAG_RUNTIME_STAGE,DIAG_PREFIX_REGISTRY,3*4+(rc<0?2:rc));
            if (rc<0) diag_emit(DIAG_RUNTIME_FAILED,DIAG_PREFIX_REGISTRY,error);
        }
    }
    /* ActiveComputerName, which wineboot would make (GetComputerName; Minion Masters) - every runtime. A prefix without a
     * Wine hive (ENOENT, EINVAL) has nothing to fix: stage 2, no failure. */
    int rc=runtime_prefix_computer_name(w->prefix),error=errno;
    diag_emit(DIAG_RUNTIME_STAGE,DIAG_COMPUTER_NAME,rc<0?2:rc);
    if(rc<0&&error!=ENOENT&&error!=EINVAL) diag_emit(DIAG_RUNTIME_FAILED,DIAG_COMPUTER_NAME,error);
    /* PhysX System Software engines in the game's folder (game_launch, physx_redist_system): their folder as AGEIA's
     * "PhysXCore Path", which the loader reads (Shadowgrounds: Survivor). */
    {char engines[PATH],ewin[PATH],frag[1024],fpath[PATH];struct stat st;size_t fsize=0;
     if(!join(engines,sizeof(engines),w->game,INSTALL_META "/physx")&&!stat(engines,&st)&&S_ISDIR(st.st_mode)) {
         size_t k=0;ewin[k++]='Z';ewin[k++]=':';
         for(const char *c=engines;*c&&k+1<sizeof(ewin);++c) ewin[k++]=*c=='/'?'\\':*c;
         ewin[k]=0;
         rc=physx_redist_registry_fragment(ewin,frag,sizeof(frag),&fsize)||join(fpath,sizeof(fpath),w->prefix,".ps5steam-physx.reg")||
            runtime_write_atomic(fpath,frag,fsize,0644)<0?-1:runtime_prefix_registry(w->prefix,fpath,"physx");
         if(rc<0) diag_emit(DIAG_RUNTIME_FAILED,DIAG_PHYSX,200000+(errno>0&&errno<1000?errno:0));
     }}
    /* A21: the processor as Windows describes it, for every game (CentralProcessor\N: wineboot's volatile keys, never written in
     * the title; Pro Evolution Soccer 2013's system test, Unity's quality presets): one key per processor the console gives. */
    {RuntimeCpu cpu;runtime_cpu_describe(&cpu);long cpus=sysconf(_SC_NPROCESSORS_ONLN);
     rc=runtime_prefix_processors(w->prefix,&cpu,cpus>(long)RUNTIME_CPU_KEYS_MAX?RUNTIME_CPU_KEYS_MAX:cpus>0?(unsigned)cpus:8u);error=errno;
     if(rc>=0) diag_emit(DIAG_RUNTIME_STAGE,DIAG_PROCESSORS,rc);
     else if(error!=ENOENT&&error!=EINVAL) diag_emit(DIAG_RUNTIME_FAILED,DIAG_PROCESSORS,error);}
    {const char *exe=w->profile.unwrapped[0]?w->profile.unwrapped:w->profile.executable;
     if(exe[0]){udk_eula(w,exe);fixes_prefix(w);recipe_prefix(w,w->profile.appid,caps);}}
    /* The Registry section of the game's installscript.vdf, which Steam applies at the first start (Fallout: New Vegas). */
    char win[PATH];size_t k=0;win[k++]='Z';win[k++]=':';
    for(const char *c=w->game;*c&&k+1<sizeof(win);++c) win[k++]=*c=='/'?'\\':*c;
    win[k]=0;InstallScriptReport is;
    rc=install_script_apply_language(w->game,win,language,w->prefix,&is);error=errno;
    if(rc==0) diag_emit(DIAG_RUNTIME_STAGE,DIAG_INSTALL_SCRIPT,(int)is.values);
    else if(rc<0&&error!=ENOENT) diag_emit(DIAG_RUNTIME_FAILED,DIAG_INSTALL_SCRIPT,error);
    /* PEERS C38 (docs/MSI_PACKAGE.md): the Run Process redistributables of the scripts (and the .msi packages of the game's
     * redistributable folders) installed into the prefix without running them - Windows Installer packages, WiX Burn bundles,
     * setup programs that carry a package; once per package (stamps in <prefix>/.ps5pcgl-msi). Wine's builtins are never
     * replaced, existing files are kept; <game>/.ps5steam/msi-off is the per-game way back. Never fatal. */
    {char b32[PATH],b64[PATH],prog[PATH];RedistInstallReport rr;
     int ok=snprintf(b32,sizeof(b32),"%s/win/wine/lib/wine/i386-windows",w->runtime)<(int)sizeof(b32)&&
            snprintf(b64,sizeof(b64),"%s/win/wine/lib/wine/x86_64-windows",w->runtime)<(int)sizeof(b64)&&w->runtime[0];
     /* the program decides PhysX System Software: only for one that loads PhysXLoader.dll without one beside it */
     const char *exe=w->profile.unwrapped[0]?w->profile.unwrapped:w->profile.executable;
     int have=exe[0]&&!join(prog,sizeof(prog),w->game,exe);
     if(have)for(char *c=prog;*c;++c)if(*c=='\\')*c='/';
     RedistInstallOptions ro={w->game,win,w->prefix,ok?b32:NULL,ok?b64:NULL,REDIST_INSTALL_SCAN_FOLDERS,have?prog:NULL};
     int n=redist_install_apply(&ro,&rr);
     if(n>0) diag_emit(DIAG_RUNTIME_STAGE,DIAG_REDIST_MSI,n*1000+(int)(rr.files<1000?rr.files:999));
     if(rr.failed) diag_emit(DIAG_RUNTIME_FAILED,DIAG_REDIST_MSI,(int)(rr.failed<1000?rr.failed:999)*1000+(rr.error>0&&rr.error<1000?rr.error:0));}
}
/* The runtime title logs a game's whole argument line ("PW_WINE64 arguments words=N line=...") into its session and
 * issue logs; for an Epic game that is the one-time exchange code, the account id and the display name (console,
 * 2026-10-26). Every log line carrying them goes. 0, or -1 errno (some log could not be rewritten). */
static int has_text(const char *s,size_t n,const char *w){size_t k=strlen(w);for(size_t i=0;i+k<=n;++i)if(!memcmp(s+i,w,k))return 1;return 0;}
static int scrub_log(const char *path)
{
    char *text=NULL;size_t size=0;int r=runtime_read_file(path,8u<<20,&text,&size);
    if(r) return r==1?0:-1;
    size_t n=0;int changed=0;
    for(size_t at=0;at<size;) {
        size_t end=at;while(end<size&&text[end]!='\n')++end;
        if(has_text(text+at,end-at,"-AUTH_PASSWORD=")||has_text(text+at,end-at,"-epicovt=")||has_text(text+at,end-at,"-epicuserid=")) changed=1;
        else {memmove(text+n,text+at,end-at);n+=end-at;if(end<size)text[n++]='\n';}
        at=end+1;
    }
    int rc=changed&&runtime_write_atomic(path,text,n,0666)<0?-1:0,error=errno;
    memset(text,0,size);memory_free(text);errno=error;return rc;
}
static int epic_scrub_logs(void)
{
    char dir[PATH],file[PATH];if(app_paths_build(APP_PATH_PW_LOGS,0,NULL,dir,sizeof(dir))) return -1;
    AppDir *d=app_dir_open(dir);if(!d) return errno==ENOENT?0:-1;
    int rc=0;unsigned type=0;const char *name;
    while((name=app_dir_next(d,&type))) {
        size_t k=strlen(name);if(k<5||strcmp(name+k-4,".log")||join(file,sizeof(file),dir,name)) continue;
        if(scrub_log(file)) rc=-1;
    }
    app_dir_close(d);return rc;
}
static int epic_scrub(uint32_t appid)
{
    char path[PATH],dir[PATH],name[48],file[PATH];int rc=0;dir[0]=0;
    if(!epic_ovt_path(appid,dir,sizeof(dir),name,sizeof(name))&&!join(file,sizeof(file),dir,name)&&unlink(file)&&errno!=ENOENT) rc=-1;
    /* Item 67: a token file of a build before the rename ("ps5steam-<n>.ovt", session never cleaned up) is a secret too. */
    if(!rc&&dir[0]&&snprintf(name,sizeof(name),"ps5steam-%u.ovt",(unsigned)GAME_ID_LOCAL(appid))<(int)sizeof(name)&&
       !join(file,sizeof(file),dir,name)&&unlink(file)&&errno!=ENOENT) rc=-1;
    if(app_paths_build(APP_PATH_PW_PROFILE,appid,NULL,path,sizeof(path))) return -1;
    char *text=NULL;size_t size=0;int r=runtime_read_file(path,LIST_LIMIT,&text,&size);
    if(r) return r==1||errno==ENOENT?rc:-1;
    char *out=memory_alloc(size+1);
    if(!out){memset(text,0,size);memory_free(text);errno=ENOMEM;return -1;}
    size_t n=0;int changed=0;
    for(size_t at=0;at<size;) {
        size_t end=at;while(end<size&&text[end]!='\n')++end;
        if(end-at>12&&!memcmp(text+at,"arguments = ",12)) {
            memcpy(out+n,"arguments =",11);size_t start=n;n+=11;
            /* Words as pw_wine_launch_split sees them: spaces/tabs separate, quotes group. */
            for(size_t i=at+12;i<end;) {
                while(i<end&&(text[i]==' '||text[i]=='\t'))++i;
                if(i>=end) break;
                size_t b=i;int quoted=0;while(i<end&&(quoted||(text[i]!=' '&&text[i]!='\t'))){if(text[i]=='"')quoted=!quoted;++i;}
                if((i-b>=15&&!memcmp(text+b,"-AUTH_PASSWORD=",15))||(i-b>=9&&!memcmp(text+b,"-epicovt=",9))){changed=1;continue;}
                out[n++]=' ';memcpy(out+n,text+b,i-b);n+=i-b;
            }
            if(n==start+11){n=start;changed=1;continue;}   /* nothing left: the line goes */
        } else {memcpy(out+n,text+at,end-at);n+=end-at;}
        if(end<size) out[n++]='\n';
        at=end+1;
    }
    if(changed&&runtime_write_atomic(path,out,n,0666)<0) rc=-1;
    int error=errno;memset(text,0,size);memory_free(text);memset(out,0,size+1);memory_free(out);errno=error;
    return rc;
}
/* EOS overlay (Legendary "eos-overlay"): installed/updated once in <private root>/epic-overlay with the session's token,
 * then the prefix's HKCU\Software\Epic Games\EOS "OverlayPath" names it (forward slashes, as Legendary writes it);
 * no usable overlay removes the value. Diagnostics: runtime.stage 851 (0 ready, 1 old build kept, 2 none, 3 off: eos_portal) and
 * runtime.failed 852 errno of the registry write. Never fails the launch. */
/* Epic games that sign in through Epic's account portal (by the catalog's app name): started without Epic's account words
 * and without the EOS overlay. Alex Kidd in Miracle World DX (2026-11-16): after the exchange code login Epic asked for the
 * scope consent and EOS crashed (EOSSDK+0x20b493, with or without the overlay, whose renderer is a second process the PS5
 * title cannot start). Without an exchange code the game's EpicManager signs in through the account portal, which EOS opens
 * in a browser when there is no overlay - runtime .20 shows the page as a QR code (url_open): sign-in and consent on a phone.
 * A trial: the session log's "url summary taken=" says whether the page came. */
static const char *const eos_portal[]={"90a9dbcace12452ebd9cab6d8d750490" /* Alex Kidd in Miracle World DX */};
static int epic_eos_portal(const char *app)
{
    for(size_t i=0;app&&i<sizeof(eos_portal)/sizeof(eos_portal[0]);++i) if(!strcmp(app,eos_portal[i])) return 1;
    return 0;
}
static void epic_overlay_prepare(const GameLaunchOps *o,Work *w,atomic_int *cancel)
{
    char root[PATH],dir[PATH],win[PATH];int state=2;
    if(epic_eos_portal(w->epic.app_name)) {   /* no install, no OverlayPath: stage 851 = 3 */
        diag_emit(DIAG_RUNTIME_STAGE,DIAG_EOS_OVERLAY,3);
        if(runtime_prefix_eos_overlay(w->prefix,NULL)<0&&errno!=ENOENT) diag_emit(DIAG_RUNTIME_FAILED,DIAG_EOS_REGISTRY,errno);
        return;
    }
    if(app_paths_build(APP_PATH_PRIVATE_ROOT,0,NULL,root,sizeof(root))||join(dir,sizeof(dir),root,EPIC_OVERLAY_DIR)) return;
    if(o->epic_overlay&&o->epic_session&&!o->epic_session(o->context,&w->session)) {
        int rc=o->epic_overlay(o->context,&w->session,dir,cancel);state=rc==0?0:epic_overlay_installed(dir,NULL,0)?1:2;   /* a failed check keeps an installed overlay */
    } else state=epic_overlay_installed(dir,NULL,0)?1:2;
    epic_session_wipe(&w->session);
    diag_emit(DIAG_RUNTIME_STAGE,DIAG_EOS_OVERLAY,state);
    int rc;
    if(state<2&&snprintf(win,sizeof(win),"Z:%s",dir)<(int)sizeof(win)) rc=runtime_prefix_eos_overlay(w->prefix,win);
    else rc=runtime_prefix_eos_overlay(w->prefix,NULL);
    if(rc<0&&errno!=ENOENT) diag_emit(DIAG_RUNTIME_FAILED,DIAG_EOS_REGISTRY,errno);
}
static int prepare_epic_locked(const GameLaunchOps *o,uint32_t appid,atomic_int *cancel,GameLaunchReport *r,Work *w)
{
    /* 1. runtime */
    stage(o,r,GAME_LAUNCH_STAGE_RUNTIME);
    if(app_paths_root_kind()!=APP_ROOT_DATA) return fail(r,GAME_LAUNCH_E_NO_DATA,EACCES,NO_REASON);
    RuntimeInfo info;memset(&info,0,sizeof(info));
    char runtime_buffer[PATH];const char *rt=runtime_dir(o,runtime_buffer,sizeof(runtime_buffer));
    if(!rt) return fail(r,GAME_LAUNCH_E_FAILED,errno,NO_REASON);
    int status=runtime_check(rt,RUNTIME_CHECK_QUICK,&info);
    if(status==RUNTIME_STATUS_MISSING) return fail(r,GAME_LAUNCH_E_RUNTIME_MISSING,ENOENT,NO_REASON);
    if(status!=RUNTIME_STATUS_OK) return fail(r,GAME_LAUNCH_E_RUNTIME_DAMAGED,EIO,check_text(status));
    r->caps=info.capabilities;r->stall_hint=info.stall_hint;r->hud_xl=info.hud_xl;r->pad_switch=info.pad_switch;copy_utf8(r->runtime_version,sizeof(r->runtime_version),info.version);copy_utf8(w->runtime,sizeof(w->runtime),rt);
    /* 2. install */
    stage(o,r,GAME_LAUNCH_STAGE_INSTALL);
    int where=o->locate?o->locate(o->context,appid,w->game,sizeof(w->game)):1;
    if(where==2) return fail(r,GAME_LAUNCH_E_BUSY,EBUSY,I18N_MOD_LAUNCH_REASON_BUSY);
    if(where==3) return fail(r,GAME_LAUNCH_E_NOT_INSTALLED,ENODEV,I18N_MOD_LAUNCH_REASON_DRIVE);
    if(where) return fail(r,GAME_LAUNCH_E_NOT_INSTALLED,ENOENT,NO_REASON);
    if(install_record_load(w->game,&w->record)||w->record.appid!=appid||w->record.state!=INSTALL_INSTALLED||!install_record_complete(&w->record))
        return fail(r,GAME_LAUNCH_E_NOT_INSTALLED,ENOENT,I18N_MOD_LAUNCH_REASON_INCOMPLETE);
    if(epic_install_info_load(w->game,&w->epic)||w->epic.id!=appid)
        return fail(r,GAME_LAUNCH_E_NOT_INSTALLED,ENOENT,I18N_MOD_LAUNCH_REASON_EPIC_INSTALL);
    /* 3. account: the exchange code itself is made at the start (it is valid for minutes and single-use) */
    stage(o,r,GAME_LAUNCH_STAGE_LICENSE);
    if(w->epic.flags&EPIC_GAME_THIRD_PARTY) return fail(r,GAME_LAUNCH_E_UNSUPPORTED,ENOTSUP,I18N_MOD_LAUNCH_REASON_PUBLISHER_LAUNCHER);
    int online=o->epic_session&&!o->epic_session(o->context,&w->session);
    epic_session_wipe(&w->session);
    /* No Epic session (offline / not signed in): the game starts without the login words; some games need them
     * (the player's decision 2026-10-26: installed files must be playable offline). */
    if(!online) r->epic_offline=1;
    /* 4. executable: the manifest's launch executable (or the player's choice) + PE analysis */
    stage(o,r,GAME_LAUNCH_STAGE_EXECUTABLE);
    GameProfile *p=&w->profile;
    if(profile_load(appid,p)<0) return fail(r,GAME_LAUNCH_E_PROFILE,errno,I18N_MOD_LAUNCH_REASON_PROFILE_DAMAGED);
    unsigned files=0;int steam_api=0;
    if(collect_files(w,&files,&steam_api)) return fail(r,GAME_LAUNCH_E_NOT_INSTALLED,errno,I18N_MOD_LAUNCH_REASON_INCOMPLETE);
    memset(&w->choice,0,sizeof(w->choice));int chosen=0;
    if(w->epic.launch_exe[0]&&!pe_normalize_path(w->epic.launch_exe,w->choice.executable,sizeof(w->choice.executable))&&w->choice.executable[0]) {
        struct stat st;
        if(!join(w->source,sizeof(w->source),w->game,w->choice.executable)&&!stat(w->source,&st)&&S_ISREG(st.st_mode)) {
            chosen=1;w->choice.launch_index=-1;w->choice.confidence=2;w->choice.role=(uint8_t)pe_classify_path(w->choice.executable);
            folder_of(w->choice.executable,w->choice.working_dir,sizeof(w->choice.working_dir));   /* Legendary: the executable's folder */
            /* A known starter or a Unity bootstrap (pe_launch_instead): the game's own program, in its folder. */
            long f=pe_launch_instead(w->files,files,w->choice.executable);
            if(f>=0&&!pe_normalize_path(w->files[f].path,w->choice.executable,sizeof(w->choice.executable))){
                w->choice.role=(uint8_t)pe_classify_path(w->choice.executable);folder_of(w->choice.executable,w->choice.working_dir,sizeof(w->choice.working_dir));}
        }
    }
    /* No launch executable in the manifest: the usual heuristic over the installed .exe files. */
    if(!chosen&&pe_select_launch(NULL,w->files,files,64,&w->choice)==0) chosen=1;
    repair_handoff_override(w,chosen?w->choice.executable:NULL);
    const char *exe=(p->overrides&GAME_OVERRIDE_EXECUTABLE)&&p->executable[0]?p->executable:chosen?w->choice.executable:"";
    int have_image=0;
    if(exe[0]) {
        PeReader reader;
        if(join(w->source,sizeof(w->source),w->game,exe)||pe_reader_file(&reader,w->source))
            return fail(r,GAME_LAUNCH_E_EXECUTABLE,errno,I18N_MOD_LAUNCH_REASON_EXE_MISSING);
        if(pe_parse(&reader,&w->image)){pe_reader_close(&reader);return fail(r,GAME_LAUNCH_E_EXECUTABLE,EINVAL,I18N_MOD_LAUNCH_REASON_EXE_INVALID);}
        pe_reader_close(&reader);have_image=1;w->image.import_flags|=w->shipped;engine_hints(w,exe);content_hints(w,w->source);
    }
    /* 5-6. no SteamStub, no Steam layer for Epic builds */
    stage(o,r,GAME_LAUNCH_STAGE_DRM);
    stage(o,r,GAME_LAUNCH_STAGE_STEAMWORKS);
    uint8_t saved_compat=p->compat,saved_reason=p->reason;memcpy(w->saved_note,p->compat_note,sizeof(w->saved_note));w->saved_code=p->compat_code;
    GameDetection detection={have_image?&w->image:NULL,chosen?&w->choice:NULL,NULL,NULL,0};
    if(game_profile_apply_detection(p,&detection)) return fail(r,GAME_LAUNCH_E_PROFILE,errno,NO_REASON);
    if(have_image&&(p->overrides&GAME_OVERRIDE_EXECUTABLE)&&(w->image.arch==32||w->image.arch==64)) p->arch=w->image.arch;
    if(!(p->overrides&GAME_OVERRIDE_COMPAT)&&p->compat==GAME_COMPAT_UNKNOWN&&(saved_compat==GAME_COMPAT_WORKS||saved_compat==GAME_COMPAT_ISSUES)) {
        p->compat=saved_compat;p->reason=saved_reason;memcpy(p->compat_note,w->saved_note,sizeof(p->compat_note));p->compat_code=w->saved_code;
    }
    save_detection(w,r);
    r->drm=p->drm;r->compat=p->compat;
    (void)language_apply(r,profile_wanted(o,p),0,0);   /* Epic: no language list, -epiclocale as chosen */
    if(!p->executable[0]) return fail_note(r,GAME_LAUNCH_E_EXECUTABLE,ENOENT,p,NO_REASON);
    if(p->compat==GAME_COMPAT_UNSUPPORTED&&!denuvo_allowed(p,r->runtime_version)) return fail_note(r,p->reason==GAME_REASON_NO_EXECUTABLE?GAME_LAUNCH_E_EXECUTABLE:GAME_LAUNCH_E_UNSUPPORTED,ENOTSUP,
                                                       p,I18N_MOD_LAUNCH_REASON_UNSUPPORTED);
    if(p->arch!=32&&p->arch!=64) return fail(r,GAME_LAUNCH_E_UNSUPPORTED,ENOTSUP,I18N_MOD_GAME_NOTE_ARCHITECTURE);
    if(cancelled(cancel)) return fail(r,GAME_LAUNCH_E_CANCELLED,ECANCELED,NO_REASON);
    /* 7. Wine prefix */
    stage(o,r,GAME_LAUNCH_STAGE_PREFIX);
    if(app_paths_build(APP_PATH_TEMPLATE,0,r->runtime_version,w->tmpl,sizeof(w->tmpl))||app_paths_build(APP_PATH_PW_PREFIX,appid,NULL,w->prefix,sizeof(w->prefix))||
       app_paths_build(APP_PATH_PW_PREFIXES,0,NULL,w->dir,sizeof(w->dir))) return fail(r,GAME_LAUNCH_E_FAILED,errno,NO_REASON);
    {struct stat st;if(stat(w->tmpl,&st)||!S_ISDIR(st.st_mode)) return fail(r,GAME_LAUNCH_E_RUNTIME_DAMAGED,ENOENT,I18N_MOD_LAUNCH_REASON_NO_TEMPLATE);}
    if(app_paths_mkdirs(w->dir,0777)) return fail(r,GAME_LAUNCH_E_PREFIX,errno,NO_REASON);
    if(prefix_stage(o,w,r,cancel)) {
        int error=errno;
        if(error==ECANCELED) return fail(r,GAME_LAUNCH_E_CANCELLED,error,NO_REASON);
        if(error==ENOSPC) return fail(r,GAME_LAUNCH_E_SPACE,error,NO_REASON);
        return fail(r,GAME_LAUNCH_E_PREFIX,error,error==EIO?I18N_MOD_LAUNCH_REASON_TEMPLATE_DAMAGED:NO_REASON);
    }
    if(windows_reset_finish(w->prefix)) return fail(r,GAME_LAUNCH_E_PREFIX,errno,NO_REASON);   /* 7'. "Reset Windows" (P3) */
    epic_overlay_prepare(o,w,cancel);   /* 7a. EOS overlay: best effort, never fails the launch */
    prefix_registries(w,r->caps,r->language);       /* 7b. media / .NET registry of the runtime: best effort */
    /* 8. presets + .profile without the account words; the full line must fit (checked with a placeholder code) */
    stage(o,r,GAME_LAUNCH_STAGE_PROFILE);
    unsigned written=0;
    if(runtime_presets_install(r->caps,&written)) return fail(r,GAME_LAUNCH_E_PROFILE,errno,I18N_MOD_LAUNCH_REASON_PRESETS);
    if(build_spec(o,w,appid,r->caps,r)) return -1;
    dxvk_choice(o,w,r);   /* C37: DXVK 3.1.1 or the template's in the prefix (best effort) */
    w->handed=r->handoff.appid?(r->handoff.epic_words?2:1):(uint8_t)handoff_recorded(appid,p,NULL);
    if(w->handed==1||epic_eos_portal(w->epic.app_name)) online=0;   /* no account words */
    if(online) {
        EpicSession probe;memset(&probe,0,sizeof(probe));memset(probe.account_id,'0',32);
        char ovt_win[EPIC_LAUNCH_PATH_MAX+1],dir[PATH],name[48];ovt_win[0]=0;
        if(epic_ovt_wanted(w)&&(epic_ovt_path(appid,dir,sizeof(dir),name,sizeof(name))||runtime_windows_path(dir,name,ovt_win,sizeof(ovt_win))))
            return fail(r,GAME_LAUNCH_E_PROFILE,ENAMETOOLONG,NO_REASON);
        EpicLaunchParams params;epic_params(o,w,&probe,ovt_win[0]?ovt_win:NULL,&params);
        char placeholder[EPIC_LAUNCH_EXCHANGE_TYPICAL+1];memset(placeholder,'0',EPIC_LAUNCH_EXCHANGE_TYPICAL);placeholder[EPIC_LAUNCH_EXCHANGE_TYPICAL]=0;
        int e=epic_launch_build(&params,placeholder,&w->args);epic_launch_args_wipe(&w->args);
        if(e) return fail(r,GAME_LAUNCH_E_PROFILE,EINVAL,epic_launch_text_key(e));
    }
    if(epic_line(w,w->handed,w->spec.arguments)) return fail(r,GAME_LAUNCH_E_PROFILE,EINVAL,I18N_MOD_LAUNCH_REASON_ARGS_LONG);
    int render=runtime_profile_render(&w->spec,r->caps,w->text,sizeof(w->text),NULL);
    if(render) {
        I18nCode c;
        if(render==RUNTIME_E_UNSUPPORTED) i18n_code_set(&c,I18N_MOD_LAUNCH_REASON_RUNTIME_OLD);
        else{i18n_code_set(&c,I18N_MOD_LAUNCH_REASON_GENERATOR);i18n_code_int(&c,"code",render);}
        return fail_code(r,GAME_LAUNCH_E_PROFILE,EINVAL,&c);
    }
    if(runtime_profile_install(&w->spec,r->caps,r->profile_sha256)) return fail(r,GAME_LAUNCH_E_PROFILE,errno,I18N_MOD_LAUNCH_REASON_PROFILE_SAVE);
    diag_emit(DIAG_RUNTIME_STAGE,DIAG_PREPARED,r->drm);
    return 0;
}
/* GOG game (docs/GOG_LAUNCH.md): the stages of an Epic game without an account (DRM-free) - exe, working dir and arguments
 * of the primary FileTask (gog-game.bin), the GOG registry keys for games with an install script (best effort), the install
 * script's own keys and folders (gog_script.h), a note for games built with the GOG Galaxy SDK. */
static void gog_registry(Work *w,uint32_t appid)
{
    const size_t cap=GOG_REG_FRAGMENT_MAX+GOG_SCRIPT_FRAGMENT+128;
    char *text=memory_alloc(cap),win[1200],path[PATH],stamp[17];int rc=-1,error=EINVAL,n=0;
    GogScriptPlan plan;GogScriptReport sr;int sc=1;memset(&plan,0,sizeof(plan));memset(&sr,0,sizeof(sr));
    if(text&&!runtime_windows_path(w->game,NULL,win,sizeof(win))&&!gog_registry_stamp(appid,stamp)&&
       snprintf(path,sizeof(path),"%s/.ps5steam/gog-registry.reg",w->game)<(int)sizeof(path)) {
        /* the base product's script, then the installed DLC's */
        uint64_t products[GOG_SCRIPT_FILES];unsigned np=0;products[np++]=w->gog.product;
        for(unsigned i=0;i<w->gog.dlc_count&&np<GOG_SCRIPT_FILES;++i) products[np++]=w->gog.dlc[i];
        sc=gog_script_load(w->game,products,np,w->gog.language,win,&plan,&sr);
        if(sc<0) diag_emit(DIAG_RUNTIME_FAILED,DIAG_GOG_SCRIPT,errno>0&&errno<1000?errno:EINVAL);
        /* Key timestamps = the install record's last update, not the clock: the same install gives the same fragment, so its
         * hash matches and the merge is skipped on the next launch (O9, research/PEERS_2026-12-12.md). */
        if(w->gog.flags&GOG_INFO_SCRIPT){int64_t when=w->record.updated_utc<=(uint64_t)INT64_MAX?(int64_t)w->record.updated_utc:0;
            n=gog_registry_fragment(&w->gog,win,when,text,GOG_REG_FRAGMENT_MAX);error=errno;}
        else n=snprintf(text,cap,"WINE REGISTRY Version 2\n;; GOG install script keys of one game (PS5 PC Game Launcher)\n");
        if(n>0&&!sc&&plan.fragment_size){
            if((size_t)n+plan.fragment_size+1<cap){memcpy(text+n,plan.fragment,plan.fragment_size+1);n+=(int)plan.fragment_size;}else{n=-1;error=E2BIG;}}
        else if(!(w->gog.flags&GOG_INFO_SCRIPT)) n=0;   /* no GOG keys and no script keys: nothing to merge */
        if(n>0){FILE *f=fopen(path,"wb");if(f){int ok=fwrite(text,1,(size_t)n,f)==(size_t)n;ok&=!fclose(f);if(ok){rc=runtime_prefix_registry(w->prefix,path,stamp);error=errno;}else error=errno;}else error=errno;}
        else if(!n) rc=1;
    }
    if(text){memset(text,0,cap);memory_free(text);}
    if(w->gog.flags&GOG_INFO_SCRIPT||(!sc&&plan.fragment_size)) {
        diag_emit(DIAG_RUNTIME_STAGE,DIAG_PREFIX_REGISTRY,8+(rc<0?2:rc));   /* kind 2 (GOG) * 4 + 0 merged / 1 already / 2 failed */
        if(rc<0) diag_emit(DIAG_RUNTIME_FAILED,DIAG_PREFIX_REGISTRY,error>0&&error<1000?error:EINVAL);
    }
    if(!sc) {   /* folders and HKCU values of the script (best effort), then what was taken */
        unsigned made=0;
        if(gog_script_apply(&plan,w->game,w->prefix,&made)) diag_emit(DIAG_RUNTIME_FAILED,DIAG_GOG_SCRIPT,errno>0&&errno<1000?errno:EINVAL);
        unsigned values=sr.values+sr.user_values;
        diag_emit(DIAG_RUNTIME_STAGE,DIAG_GOG_SCRIPT,(int)((values<1000?values:999)+1000u*(made<1000?made:999)));
        if(sr.skipped) diag_emit(DIAG_RUNTIME_FAILED,DIAG_GOG_SCRIPT,1000+(int)(sr.skipped<1000?sr.skipped:999));
    }
    gog_script_plan_free(&plan);
}
/* Invisible War: Ion Launcher expects the program first. On return DX2Main reads the
 * first word as the map, but refuses a lone map. Keep the placeholder AFTER the map
 * (otherwise it opens dummy.gmp). Never rewrite the saved profile or a manual EXE. */
static int gog_profile_line(const Work *w,const char *args,char out[GOG_LAUNCH_LINE_MAX+1])
{
    const GameProfile *p=&w->profile;
    const char *task=w->gog.arguments;
    for(size_t i=0;i<sizeof(gog_rules)/sizeof(*gog_rules);++i){
        const GogRule *r=&gog_rules[i];
        if(r->rule!=GOG_RULE_MAP_HANDOFF||w->gog.product!=r->product||!ieq(task,r->task)||p->executable_picked||
           !(p->overrides&GAME_OVERRIDE_ARGUMENTS)||!p->arguments[0]||!handoff_recorded(p->appid,p,NULL))continue;
        if(ieq(p->executable,r->launcher))task="";
        else if(ieq(p->executable,r->executable)){
            const char *map=!strncasecmp(args,"dummy ",6)?args+6:args;
            if(!strpbrk(map," \t")&&ends_ci(map,".gmp?-LoadTravel"))
                return gog_launch_line(map,"dummy",out);
            if(ends_ci(args,".gmp?-LoadTravel dummy")||args_have(args,task,strlen(task)))task="";
        }
        break;
    }
    return gog_launch_line(task,args,out);
}
static int prepare_gog_locked(const GameLaunchOps *o,uint32_t appid,atomic_int *cancel,GameLaunchReport *r,Work *w)
{
    /* 1. runtime */
    stage(o,r,GAME_LAUNCH_STAGE_RUNTIME);
    if(app_paths_root_kind()!=APP_ROOT_DATA) return fail(r,GAME_LAUNCH_E_NO_DATA,EACCES,NO_REASON);
    RuntimeInfo info;memset(&info,0,sizeof(info));
    char runtime_buffer[PATH];const char *rt=runtime_dir(o,runtime_buffer,sizeof(runtime_buffer));
    if(!rt) return fail(r,GAME_LAUNCH_E_FAILED,errno,NO_REASON);
    int status=runtime_check(rt,RUNTIME_CHECK_QUICK,&info);
    if(status==RUNTIME_STATUS_MISSING) return fail(r,GAME_LAUNCH_E_RUNTIME_MISSING,ENOENT,NO_REASON);
    if(status!=RUNTIME_STATUS_OK) return fail(r,GAME_LAUNCH_E_RUNTIME_DAMAGED,EIO,check_text(status));
    r->caps=info.capabilities;r->stall_hint=info.stall_hint;r->hud_xl=info.hud_xl;r->pad_switch=info.pad_switch;copy_utf8(r->runtime_version,sizeof(r->runtime_version),info.version);copy_utf8(w->runtime,sizeof(w->runtime),rt);
    /* 2. install */
    stage(o,r,GAME_LAUNCH_STAGE_INSTALL);
    int where=o->locate?o->locate(o->context,appid,w->game,sizeof(w->game)):1;
    if(where==2) return fail(r,GAME_LAUNCH_E_BUSY,EBUSY,I18N_MOD_LAUNCH_REASON_BUSY);
    if(where==3) return fail(r,GAME_LAUNCH_E_NOT_INSTALLED,ENODEV,I18N_MOD_LAUNCH_REASON_DRIVE);
    if(where) return fail(r,GAME_LAUNCH_E_NOT_INSTALLED,ENOENT,NO_REASON);
    if(install_record_load(w->game,&w->record)||w->record.appid!=appid||w->record.state!=INSTALL_INSTALLED||!install_record_complete(&w->record))
        return fail(r,GAME_LAUNCH_E_NOT_INSTALLED,ENOENT,I18N_MOD_LAUNCH_REASON_INCOMPLETE);
    if(gog_install_info_load(w->game,&w->gog)||w->gog.id!=appid)
        return fail(r,GAME_LAUNCH_E_NOT_INSTALLED,ENOENT,I18N_MOD_LAUNCH_REASON_GOG_INSTALL);
    /* 3. no account: GOG games are DRM-free (an offline start is always allowed) */
    stage(o,r,GAME_LAUNCH_STAGE_LICENSE);
    /* 4. executable: the primary FileTask (or the player's choice) + PE analysis */
    stage(o,r,GAME_LAUNCH_STAGE_EXECUTABLE);
    GameProfile *p=&w->profile;
    if(profile_load(appid,p)<0) return fail(r,GAME_LAUNCH_E_PROFILE,errno,I18N_MOD_LAUNCH_REASON_PROFILE_DAMAGED);
    unsigned files=0;int steam_api=0;
    if(collect_files(w,&files,&steam_api)) return fail(r,GAME_LAUNCH_E_NOT_INSTALLED,errno,I18N_MOD_LAUNCH_REASON_INCOMPLETE);
    memset(&w->choice,0,sizeof(w->choice));int chosen=0;
    if(w->gog.launch_exe[0]&&!pe_normalize_path(w->gog.launch_exe,w->choice.executable,sizeof(w->choice.executable))&&w->choice.executable[0]) {
        struct stat st;
        if(!join(w->source,sizeof(w->source),w->game,w->choice.executable)&&!stat(w->source,&st)&&S_ISREG(st.st_mode)) {
            chosen=1;w->choice.launch_index=-1;w->choice.confidence=2;w->choice.role=(uint8_t)pe_classify_path(w->choice.executable);
            /* the task's workingDir (relative to the game folder), else the executable's folder (gogdl launch.py) */
            if(w->gog.working_dir[0]) copy_utf8(w->choice.working_dir,sizeof(w->choice.working_dir),w->gog.working_dir);
            else folder_of(w->choice.executable,w->choice.working_dir,sizeof(w->choice.working_dir));
            /* A known starter or a Unity bootstrap (pe_launch_instead): the game's own program, in its folder. */
            long f=pe_launch_instead(w->files,files,w->choice.executable);
            if(f>=0&&!pe_normalize_path(w->files[f].path,w->choice.executable,sizeof(w->choice.executable))){
                w->choice.role=(uint8_t)pe_classify_path(w->choice.executable);folder_of(w->choice.executable,w->choice.working_dir,sizeof(w->choice.working_dir));}
        }
    }
    if(!chosen&&pe_select_launch(NULL,w->files,files,64,&w->choice)==0) chosen=1;
    repair_handoff_override(w,chosen?w->choice.executable:NULL);
    const char *exe=(p->overrides&GAME_OVERRIDE_EXECUTABLE)&&p->executable[0]?p->executable:chosen?w->choice.executable:"";
    int have_image=0;
    if(exe[0]) {
        PeReader reader;
        if(join(w->source,sizeof(w->source),w->game,exe)||pe_reader_file(&reader,w->source))
            return fail(r,GAME_LAUNCH_E_EXECUTABLE,errno,I18N_MOD_LAUNCH_REASON_EXE_MISSING);
        if(pe_parse(&reader,&w->image)){pe_reader_close(&reader);return fail(r,GAME_LAUNCH_E_EXECUTABLE,EINVAL,I18N_MOD_LAUNCH_REASON_EXE_INVALID);}
        pe_reader_close(&reader);have_image=1;w->image.import_flags|=w->shipped;engine_hints(w,exe);content_hints(w,w->source);
        if(w->image.import_flags&PE_IMPORT_GOG_GALAXY) r->gog_galaxy=1;   /* the details screen: no achievements / GOG online play */
    }
    /* 5-6. no SteamStub, no Steam layer */
    stage(o,r,GAME_LAUNCH_STAGE_DRM);
    stage(o,r,GAME_LAUNCH_STAGE_STEAMWORKS);
    uint8_t saved_compat=p->compat,saved_reason=p->reason;memcpy(w->saved_note,p->compat_note,sizeof(w->saved_note));w->saved_code=p->compat_code;
    GameDetection detection={have_image?&w->image:NULL,chosen?&w->choice:NULL,NULL,NULL,0};
    if(game_profile_apply_detection(p,&detection)) return fail(r,GAME_LAUNCH_E_PROFILE,errno,NO_REASON);
    if(have_image&&(p->overrides&GAME_OVERRIDE_EXECUTABLE)&&(w->image.arch==32||w->image.arch==64)) p->arch=w->image.arch;
    if(!(p->overrides&GAME_OVERRIDE_COMPAT)&&p->compat==GAME_COMPAT_UNKNOWN&&(saved_compat==GAME_COMPAT_WORKS||saved_compat==GAME_COMPAT_ISSUES)) {
        p->compat=saved_compat;p->reason=saved_reason;memcpy(p->compat_note,w->saved_note,sizeof(p->compat_note));p->compat_code=w->saved_code;
    }
    save_detection(w,r);
    r->drm=p->drm;r->compat=p->compat;
    (void)language_apply(r,profile_wanted(o,p),0,0);   /* the language was chosen at install (depots) */
    if(!p->executable[0]) return fail_note(r,GAME_LAUNCH_E_EXECUTABLE,ENOENT,p,NO_REASON);
    if(p->compat==GAME_COMPAT_UNSUPPORTED&&!denuvo_allowed(p,r->runtime_version)) return fail_note(r,p->reason==GAME_REASON_NO_EXECUTABLE?GAME_LAUNCH_E_EXECUTABLE:GAME_LAUNCH_E_UNSUPPORTED,ENOTSUP,
                                                       p,I18N_MOD_LAUNCH_REASON_UNSUPPORTED);
    if(p->arch!=32&&p->arch!=64) return fail(r,GAME_LAUNCH_E_UNSUPPORTED,ENOTSUP,I18N_MOD_GAME_NOTE_ARCHITECTURE);
    if(cancelled(cancel)) return fail(r,GAME_LAUNCH_E_CANCELLED,ECANCELED,NO_REASON);
    /* 7. Wine prefix */
    stage(o,r,GAME_LAUNCH_STAGE_PREFIX);
    if(app_paths_build(APP_PATH_TEMPLATE,0,r->runtime_version,w->tmpl,sizeof(w->tmpl))||app_paths_build(APP_PATH_PW_PREFIX,appid,NULL,w->prefix,sizeof(w->prefix))||
       app_paths_build(APP_PATH_PW_PREFIXES,0,NULL,w->dir,sizeof(w->dir))) return fail(r,GAME_LAUNCH_E_FAILED,errno,NO_REASON);
    {struct stat st;if(stat(w->tmpl,&st)||!S_ISDIR(st.st_mode)) return fail(r,GAME_LAUNCH_E_RUNTIME_DAMAGED,ENOENT,I18N_MOD_LAUNCH_REASON_NO_TEMPLATE);}
    if(app_paths_mkdirs(w->dir,0777)) return fail(r,GAME_LAUNCH_E_PREFIX,errno,NO_REASON);
    if(prefix_stage(o,w,r,cancel)) {
        int error=errno;
        if(error==ECANCELED) return fail(r,GAME_LAUNCH_E_CANCELLED,error,NO_REASON);
        if(error==ENOSPC) return fail(r,GAME_LAUNCH_E_SPACE,error,NO_REASON);
        return fail(r,GAME_LAUNCH_E_PREFIX,error,error==EIO?I18N_MOD_LAUNCH_REASON_TEMPLATE_DAMAGED:NO_REASON);
    }
    if(windows_reset_finish(w->prefix)) return fail(r,GAME_LAUNCH_E_PREFIX,errno,NO_REASON);   /* 7'. "Reset Windows" (P3) */
    prefix_registries(w,r->caps,r->language);                          /* 7b. media / .NET registry of the runtime: best effort */
    gog_registry(w,appid);   /* 7c. GOG keys, the install script's keys and folders: best effort */
    /* 8. presets + .profile: the task's arguments, then the player's */
    stage(o,r,GAME_LAUNCH_STAGE_PROFILE);
    unsigned written=0;
    if(runtime_presets_install(r->caps,&written)) return fail(r,GAME_LAUNCH_E_PROFILE,errno,I18N_MOD_LAUNCH_REASON_PRESETS);
    if(build_spec(o,w,appid,r->caps,r)) return -1;
    dxvk_choice(o,w,r);   /* C37: DXVK 3.1.1 or the template's in the prefix (best effort) */
    /* the FileTask's words, the player's, then the words build_spec added (engine rules, the fixes table, a recipe), as an Epic line */
    if(r->handoff.appid){
        if(gog_launch_line(NULL,r->handoff.args,w->spec.arguments))return fail(r,GAME_LAUNCH_E_PROFILE,EINVAL,I18N_MOD_LAUNCH_REASON_ARGS_LONG);
    }else{char words[GOG_LAUNCH_LINE_MAX+1];const char *pa=w->profile.arguments;size_t a=strlen(pa),e=strlen(w->engine_args);
     if(e&&a+1+e<sizeof(words)){snprintf(words,sizeof(words),"%s%s%s",pa,a?" ":"",w->engine_args);pa=words;}
     if(gog_profile_line(w,pa,w->spec.arguments)) return fail(r,GAME_LAUNCH_E_PROFILE,EINVAL,I18N_MOD_LAUNCH_REASON_ARGS_LONG);}
    int render=runtime_profile_render(&w->spec,r->caps,w->text,sizeof(w->text),NULL);
    if(render) {
        I18nCode c;
        if(render==RUNTIME_E_UNSUPPORTED) i18n_code_set(&c,I18N_MOD_LAUNCH_REASON_RUNTIME_OLD);
        else{i18n_code_set(&c,I18N_MOD_LAUNCH_REASON_GENERATOR);i18n_code_int(&c,"code",render);}
        return fail_code(r,GAME_LAUNCH_E_PROFILE,EINVAL,&c);
    }
    if(runtime_profile_install(&w->spec,r->caps,r->profile_sha256)) return fail(r,GAME_LAUNCH_E_PROFILE,errno,I18N_MOD_LAUNCH_REASON_PROFILE_SAVE);
    diag_emit(DIAG_RUNTIME_STAGE,DIAG_PREPARED,r->drm);
    return 0;
}
/* ---- item 33b (docs/STEAMWORKS_LAYER.md "Lokalne kopie gier Steam"): local copies of Steam games ---- */
/* 32/64 when the start file imports steam_api(64).dll as a regular import (a delay-load one starts without it), else 0. */
static int steam_import_visit(void *ctx,const char *dll,int delay)
{
    int *arch=ctx;
    if(!delay&&!strcasecmp(dll,"steam_api64.dll")) *arch=64;
    else if(!delay&&!strcasecmp(dll,"steam_api.dll")&&!*arch) *arch=32;
    return 0;
}
static int start_steam_import(const PeReader *reader,const PeImage *image)
{
    int arch=0;
    if(!(image->import_flags&(PE_IMPORT_STEAM_API|PE_IMPORT_STEAM_API64))||pe_import_names(reader,image,steam_import_visit,&arch)) return 0;
    return arch==image->arch?arch:0;
}
/* gbe's ColdClientLoader (steamclient_loader_x64.exe / _x86.exe, any case) picked as the start file. */
static int loader_named(const char *exe){const char *b=strrchr(exe,'/');b=b?b+1:exe;return !strncasecmp(b,"steamclient_loader",18);}
/* Item 33b switch, the profile's [debug] env line PW_LOCAL_STEAM (read by the app like PW_STEAM_INPUT; the runtime ignores it).
 * The layer writes into the copy's own folder (steam_api swapped, .orig, steam_settings/), which docs/LOCAL_GAMES.md otherwise
 * never lets an automatic step do - so it is the player's choice per game, off by default (review 2026-11-16/17):
 * unset - the copy is not looked at (as before 1.2.0); 1/on - an owned copy gets the layer; 0/off - a layer an earlier launch
 * wrote is put back (the way back). */
#define LOCAL_STEAM_SWITCH "PW_LOCAL_STEAM"
enum {LOCAL_STEAM_UNSET=0,LOCAL_STEAM_ON=1,LOCAL_STEAM_OFF=2};
static int local_steam_switch(const GameProfile *p)
{
    const char *v=profile_env_value(p,LOCAL_STEAM_SWITCH);
    if(v&&(!strcmp(v,"1")||!strcasecmp(v,"on"))) return LOCAL_STEAM_ON;
    if(v&&(!strcmp(v,"0")||!strcasecmp(v,"off"))) return LOCAL_STEAM_OFF;
    return LOCAL_STEAM_UNSET;
}
/* The copy as Steam sees it (managed, NULL: not looked at - switch unset, no account with the switch on, an error). */
static SteamworksLocal *local_steam_inspect(const GameLaunchOps *o,uint32_t appid,Work *w,const char *exe,int steam_import,int mode)
{
    if(mode==LOCAL_STEAM_UNSET) return NULL;
    if(mode==LOCAL_STEAM_ON&&(!o->steamid||!o->owns||!o->steamid(o->context))) return NULL;
    SteamworksLocal *sl=memory_calloc(1,sizeof(*sl));
    uint32_t match=o->local_steam_appid?o->local_steam_appid(o->context,appid):0;
    if(sl&&steamworks_local_inspect(w->game,exe,steam_import,match,sl)){memory_free(sl);sl=NULL;}
    return sl;
}
/* ColdClientLoader.ini's start file in place of the loader: chosen executable, folder, image and hints. 0 or -1 (kept). */
static int local_loader_switch(Work *w,const char *rel,int *steam_import)
{
    char path[PATH];PeReader reader;PeImage *image=memory_calloc(1,sizeof(*image));int rc=-1;
    if(image&&!join(path,sizeof(path),w->game,rel)&&!pe_reader_file(&reader,path)) {
        if(!pe_parse(&reader,image)&&(image->arch==32||image->arch==64)) {
            *steam_import=start_steam_import(&reader,image);
            copy_utf8(w->choice.executable,sizeof(w->choice.executable),rel);w->choice.role=(uint8_t)pe_classify_path(rel);
            folder_of(rel,w->choice.working_dir,sizeof(w->choice.working_dir));copy_utf8(w->source,sizeof(w->source),path);
            w->image=*image;w->image.import_flags|=w->shipped;engine_hints(w,rel);content_hints(w,w->source);rc=0;
        }
        pe_reader_close(&reader);
    }
    memory_free(image);
    return rc;
}
/* Switch on: an owned copy gets the layer of an installed Steam game (its Steam Input map too); a copy no candidate of which
 * the account owns gets an earlier layer put back; an unknown licence leaves the copy as it is. Switch off: an earlier layer
 * put back. Unset: nothing. 0, or fail() of a layer error. */
static int local_steamworks(const GameLaunchOps *o,Work *w,const GameProfile *p,const char *exe,const SteamworksLocal *sl,int mode,GameLaunchReport *r,atomic_int *cancel)
{
    SteamworksResult result;memset(&result,0,sizeof(result));
    if(mode==LOCAL_STEAM_UNSET) return 0;
    if(mode==LOCAL_STEAM_OFF) {
        if(sl&&sl->layered&&(sl->verdict==STEAMWORKS_LOCAL_READY||sl->verdict==STEAMWORKS_LOCAL_NO_APPID)) (void)steamworks_restore(w->game,NULL,&result);
        if(sl&&sl->verdict!=STEAMWORKS_LOCAL_NONE) diag_emit(DIAG_RUNTIME_STAGE,STEAMWORKS_DIAG_LOCAL_GATE,6);
        return 0;
    }
    uint64_t steamid=o->steamid&&o->owns?o->steamid(o->context):0;
    if(!steamid||!sl){if(o->steamid&&!steamid) diag_emit(DIAG_RUNTIME_STAGE,STEAMWORKS_DIAG_LOCAL_GATE,5);return 0;}
    if(sl->verdict!=STEAMWORKS_LOCAL_READY) return 0;   /* nothing to do, another emulator, unsigned, no AppID: as before */
    uint32_t steam_appid=0;int unknown=0;
    for(unsigned i=0;i<sl->appid_count&&!steam_appid;++i){int owned=o->owns(o->context,sl->appid[i]);if(owned==1) steam_appid=sl->appid[i];else if(owned<0) unknown=1;}
    if(!steam_appid) {
        diag_emit(DIAG_RUNTIME_STAGE,STEAMWORKS_DIAG_LOCAL_GATE,unknown?3:2);
        if(!unknown&&sl->layered) (void)steamworks_restore(w->game,NULL,&result);   /* not this account's game (any more) */
        return 0;
    }
    if(game_profile_steam_client(p,w->image.import_flags)&&!sl->add){diag_emit(DIAG_RUNTIME_STAGE,STEAMWORKS_DIAG_LOCAL_GATE,4);return 0;}
    if(w->gbe[0]?app_paths_build(APP_PATH_GBE,0,w->gbe,w->emulator,sizeof(w->emulator)):join(w->emulator,sizeof(w->emulator),w->runtime,"steamworks"))
        return fail(r,GAME_LAUNCH_E_FAILED,errno,NO_REASON);
    size_t dlc=0;unsigned count=0;
    if(o->owned_dlc&&!o->owned_dlc(o->context,steam_appid,w->dlc,STEAMWORKS_DLC_MAX,&count,cancel)) dlc=count<STEAMWORKS_DLC_MAX?count:STEAMWORKS_DLC_MAX;
    SteamworksIdentity id;memset(&id,0,sizeof(id));
    id.appid=steam_appid;id.steamid=steamid;id.language=r->language[0]?r->language:NULL;id.owned_dlc=w->dlc;id.owned_dlc_count=dlc;
    id.lobby_override=profile_env_value(p,STEAM_LOBBY_SWITCH);
    id.qd_gamepad=(w->image.import_flags&(PE_HINT_QD_INPUT|PE_HINT_QD_GAMEPAD))==(PE_HINT_QD_INPUT|PE_HINT_QD_GAMEPAD);
    SteamInputMap *input=steam_input_map(steam_appid,p,w->game);id.input=input;
    SteamworksLicense licence={steam_appid,steamid,1};
    int s=steamworks_apply_local(w->game,exe,sl,w->emulator,&id,&licence,&result);
    memory_free(input);
    if(!s) diag_emit(DIAG_RUNTIME_STAGE,STEAMWORKS_DIAG_LOCAL_GATE,1);
    r->steamworks_dlls=result.found;
    if(s==STEAMWORKS_E_EMULATOR) return fail(r,GAME_LAUNCH_E_RUNTIME_DAMAGED,ENOENT,steamworks_message_key(s));
    if(s) return fail(r,GAME_LAUNCH_E_STEAMWORKS,result.error?result.error:EIO,steamworks_message_key(s));
    return 0;
}
/* Root-level GOG task files are often present alongside manually imported games too. With DLC the folder holds several
 * goggame-<id>.info: the base game (gameId == rootGameId, task.root 2) wins over unknown (1) over DLC (0), then one with a
 * usable FileTask, then the numerically smallest ID. Bounded: TASK_ROOT_MAX entries read, TASK_INFO_MAX files parsed. */
static int local_gog_info(const char *game,const char *name,GogTask *task){
    int fd=local_game_open(game,name,0);if(fd<0)return 0;
    struct stat st;size_t n=0;int ok=0;
    if(!fstat(fd,&st)&&st.st_size>0&&st.st_size<=GOG_INFO_FILE_MAX){
        char *data=memory_alloc((size_t)st.st_size);
        if(data){
            while(n<(size_t)st.st_size){ssize_t k=read(fd,data+n,(size_t)st.st_size-n);if(k<0&&errno==EINTR)continue;if(k<=0)break;n+=(size_t)k;}
            ok=n==(size_t)st.st_size&&!gog_parse_info(data,n,task);
            memory_free(data);
        }
    }
    close(fd);return ok;
}
static int id_less(const char *a,const char *b){size_t x=strlen(a),y=strlen(b);return x!=y?x<y:strcmp(a,b)<0;}
static int local_gog_task(const char *game,GogTask *task,PeImage *image){
    enum {TASK_ROOT_MAX=1024,TASK_INFO_MAX=16};
    DIR *d=opendir(game);if(!d)return 0;
    struct dirent *entry;char names[TASK_INFO_MAX][64];unsigned count=0,seen=0;
    while(seen++<TASK_ROOT_MAX&&count<TASK_INFO_MAX&&(entry=readdir(d))){
        const char *name=entry->d_name;
        if(strncasecmp(name,"goggame-",8))continue;
        size_t digits=strspn(name+8,"0123456789");
        if(digits&&digits<=20&&!strcasecmp(name+8+digits,".info"))strcpy(names[count++],name);
    }
    closedir(d);
    int best=-1,best_score=-1;GogTask *candidate=memory_alloc(sizeof(*candidate));if(!candidate)return 0;
    for(unsigned i=0;i<count;++i){
        if(!local_gog_info(game,names[i],candidate))continue;
        int usable=candidate->found&&(ends_ci(candidate->path,".exe")||local_batch_name(candidate->path));
        int score=candidate->root*2+usable;
        char id[32],old[32];snprintf(id,sizeof(id),"%.*s",(int)strspn(names[i]+8,"0123456789"),names[i]+8);
        if(best>=0)snprintf(old,sizeof(old),"%.*s",(int)strspn(names[best]+8,"0123456789"),names[best]+8);
        if(score>best_score||(score==best_score&&id_less(id,old))){best=(int)i;best_score=score;*task=*candidate;}
    }
    memory_free(candidate);
    if(best<0||!task->found||(!ends_ci(task->path,".exe")&&!local_batch_name(task->path)))return 0;
    int fd=local_game_open(game,task->path,0);if(fd<0)return 0;
    if(!local_batch_name(task->path)){
        struct stat target;if(fstat(fd,&target)||target.st_size<0){close(fd);return 0;}
        PeReader rd={.fd=fd,.size=(uint64_t)target.st_size};
        if(pe_parse(&rd,image)||image->is_dll||(image->arch!=32&&image->arch!=64)){close(fd);return 0;}
    }
    close(fd);
    if(task->working_dir[0]){fd=local_game_open(game,task->working_dir,1);if(fd<0)task->working_dir[0]=0;else close(fd);}
    return 1;
}

/* Local game (docs/LOCAL_GAMES.md section 5): in place, no record, no SteamStub; the Steam layer only for an owned copy of a
 * Steam game whose profile has PW_LOCAL_STEAM=1 (item 33b). */
static int prepare_local_locked(const GameLaunchOps *o,uint32_t appid,atomic_int *cancel,GameLaunchReport *r,Work *w)
{
    /* 1. runtime */
    stage(o,r,GAME_LAUNCH_STAGE_RUNTIME);
    if(app_paths_root_kind()!=APP_ROOT_DATA) return fail(r,GAME_LAUNCH_E_NO_DATA,EACCES,NO_REASON);
    RuntimeInfo info;memset(&info,0,sizeof(info));
    char runtime_buffer[PATH];const char *rt=runtime_dir(o,runtime_buffer,sizeof(runtime_buffer));
    if(!rt) return fail(r,GAME_LAUNCH_E_FAILED,errno,NO_REASON);
    int status=runtime_check(rt,RUNTIME_CHECK_QUICK,&info);
    if(status==RUNTIME_STATUS_MISSING) return fail(r,GAME_LAUNCH_E_RUNTIME_MISSING,ENOENT,NO_REASON);
    if(status!=RUNTIME_STATUS_OK) return fail(r,GAME_LAUNCH_E_RUNTIME_DAMAGED,EIO,check_text(status));
    r->caps=info.capabilities;r->stall_hint=info.stall_hint;r->hud_xl=info.hud_xl;r->pad_switch=info.pad_switch;copy_utf8(r->runtime_version,sizeof(r->runtime_version),info.version);copy_utf8(w->runtime,sizeof(w->runtime),rt);
    memcpy(w->gbe,info.gbe,sizeof(w->gbe));   /* item 33b: gbe_fork for an owned copy of a Steam game */
    /* 2. the game folder (no install record) */
    stage(o,r,GAME_LAUNCH_STAGE_INSTALL);
    int where=o->locate?o->locate(o->context,appid,w->game,sizeof(w->game)):1;
    if(where==3) return fail(r,GAME_LAUNCH_E_NOT_INSTALLED,ENODEV,I18N_MOD_LAUNCH_REASON_DRIVE);
    if(where) return fail(r,GAME_LAUNCH_E_NOT_INSTALLED,ENOENT,I18N_MOD_LAUNCH_REASON_LOCAL_FOLDER);
    memset(&w->record,0,sizeof(w->record));w->record.appid=appid;
    /* 3. no licence; the scan's verdict (anti-cheat, publisher launcher) */
    stage(o,r,GAME_LAUNCH_STAGE_LICENSE);
    char scanned[PE_PATH_MAX];uint8_t arch=0,problem=0;scanned[0]=0;
    if(o->local_info(o->context,appid,scanned,sizeof(scanned),&arch,&problem)) return fail(r,GAME_LAUNCH_E_NOT_INSTALLED,ENOENT,I18N_MOD_LAUNCH_REASON_LOCAL_FOLDER);
    GameProfile *p=&w->profile;
    if(profile_load(appid,p)<0) return fail(r,GAME_LAUNCH_E_PROFILE,errno,I18N_MOD_LAUNCH_REASON_PROFILE_DAMAGED);
    repair_handoff_override(w,scanned);
    /* The verdict concerns the scan's pick. An executable override is judged by its own imports below. */
    int overridden=(p->overrides&GAME_OVERRIDE_EXECUTABLE)&&p->executable[0];
    GogTask task;int have_task=!overridden&&local_gog_task(w->game,&task,&w->image);
    if(have_task)copy_utf8(scanned,sizeof(scanned),task.path);
    if(problem==LOCAL_PROBLEM_UNSUPPORTED&&!overridden&&!have_task) return fail(r,GAME_LAUNCH_E_UNSUPPORTED,ENOTSUP,I18N_MOD_LAUNCH_REASON_LOCAL_UNSUPPORTED);
    /* 4. executable: the player's choice, else the scan's ranking */
    stage(o,r,GAME_LAUNCH_STAGE_EXECUTABLE);
    unsigned files=0;int steam_api=0;
    if(collect_files(w,&files,&steam_api)) return fail(r,GAME_LAUNCH_E_NOT_INSTALLED,errno,I18N_MOD_LAUNCH_REASON_DRIVE);
    long release=pe_release_sibling(w->files,files,scanned);
    if(release>=0)copy_utf8(scanned,sizeof(scanned),w->files[release].path);
    memset(&w->choice,0,sizeof(w->choice));int chosen=0;
    if(scanned[0]&&!pe_normalize_path(scanned,w->choice.executable,sizeof(w->choice.executable))&&w->choice.executable[0]) {
        chosen=1;w->choice.launch_index=-1;w->choice.confidence=1;w->choice.role=(uint8_t)pe_classify_path(w->choice.executable);
        folder_of(w->choice.executable,w->choice.working_dir,sizeof(w->choice.working_dir));
    }
    const char *exe=overridden?p->executable:chosen?w->choice.executable:"";
    if(!exe[0]) return fail(r,GAME_LAUNCH_E_EXECUTABLE,ENOENT,I18N_MOD_LAUNCH_REASON_LOCAL_NO_EXE);
    if(have_task){
        if(task.working_dir[0])copy_utf8(w->choice.working_dir,sizeof(w->choice.working_dir),task.working_dir);
        copy_utf8(w->choice.arguments,sizeof(w->choice.arguments),task.arguments);
    }
    /* A batch file starts in its own folder (as from Explorer) unless the player set a working directory. */
    char batch_cwd[PATH];if(overridden)folder_of(p->executable,batch_cwd,sizeof(batch_cwd));else batch_cwd[0]=0;
    LocalBatch batch;int batch_rc=local_batch_resolve(w->game,exe,
        (p->overrides&GAME_OVERRIDE_WORKING_DIR)?p->working_dir:chosen&&!overridden?w->choice.working_dir:batch_cwd,&batch);
    if(batch_rc<0){
        diag_emit(DIAG_RUNTIME_STAGE,DIAG_LOCAL_BATCH,-batch_rc);
        return fail(r,GAME_LAUNCH_E_EXECUTABLE,EINVAL,I18N_MOD_LAUNCH_REASON_EXE_INVALID);
    }
    if(!batch_rc)exe=batch.executable;
    PeReader reader;
    if(join(w->source,sizeof(w->source),w->game,exe)||pe_reader_file(&reader,w->source))
        return fail(r,GAME_LAUNCH_E_EXECUTABLE,errno,I18N_MOD_LAUNCH_REASON_EXE_MISSING);
    if(pe_parse(&reader,&w->image)){pe_reader_close(&reader);return fail(r,GAME_LAUNCH_E_EXECUTABLE,EINVAL,I18N_MOD_LAUNCH_REASON_EXE_INVALID);}
    int steam_import=start_steam_import(&reader,&w->image);   /* item 33b */
    pe_reader_close(&reader);w->image.import_flags|=w->shipped;engine_hints(w,exe);content_hints(w,w->source);
    /* 5. no SteamStub removal (it would write a copy beside the game). 6. item 33b: what the copy is to Steam (no writes yet);
     * a copy set up for gbe's ColdClientLoader starts the program its ini names (the loader cannot run here). */
    stage(o,r,GAME_LAUNCH_STAGE_DRM);
    stage(o,r,GAME_LAUNCH_STAGE_STEAMWORKS);
    int local_mode=local_steam_switch(p);
    SteamworksLocal *sl=local_steam_inspect(o,appid,w,exe,steam_import,local_mode);
    if(local_mode==LOCAL_STEAM_ON&&sl&&sl->loader_exe[0]&&chosen&&!overridden&&loader_named(exe)&&!local_loader_switch(w,sl->loader_exe,&steam_import)) {
        exe=w->choice.executable;
        if(steamworks_local_inspect(w->game,exe,steam_import,o->local_steam_appid?o->local_steam_appid(o->context,appid):0,sl)) {memory_free(sl);sl=NULL;}
    }
    uint8_t saved_compat=p->compat,saved_reason=p->reason;memcpy(w->saved_note,p->compat_note,sizeof(w->saved_note));w->saved_code=p->compat_code;
    GameDetection detection={&w->image,chosen?&w->choice:NULL,NULL,NULL,0};
    if(game_profile_apply_detection(p,&detection)){memory_free(sl);return fail(r,GAME_LAUNCH_E_PROFILE,errno,NO_REASON);}
    if((p->overrides&GAME_OVERRIDE_EXECUTABLE)&&(w->image.arch==32||w->image.arch==64)) p->arch=w->image.arch;
    if(!(p->overrides&GAME_OVERRIDE_COMPAT)&&p->compat==GAME_COMPAT_UNKNOWN&&(saved_compat==GAME_COMPAT_WORKS||saved_compat==GAME_COMPAT_ISSUES)) {
        p->compat=saved_compat;p->reason=saved_reason;memcpy(p->compat_note,w->saved_note,sizeof(p->compat_note));p->compat_code=w->saved_code;
    }
    save_detection(w,r);
    r->drm=p->drm;r->compat=p->compat;
    (void)language_apply(r,profile_wanted(o,p),0,0);
    if(!p->executable[0]){memory_free(sl);return fail_note(r,GAME_LAUNCH_E_EXECUTABLE,ENOENT,p,NO_REASON);}
    if(p->compat==GAME_COMPAT_UNSUPPORTED&&!denuvo_allowed(p,r->runtime_version)) {memory_free(sl);return fail_note(r,p->reason==GAME_REASON_NO_EXECUTABLE?GAME_LAUNCH_E_EXECUTABLE:GAME_LAUNCH_E_UNSUPPORTED,ENOTSUP,
                                                       p,I18N_MOD_LAUNCH_REASON_UNSUPPORTED);}
    if(p->arch!=32&&p->arch!=64) {memory_free(sl);return fail(r,GAME_LAUNCH_E_UNSUPPORTED,ENOTSUP,I18N_MOD_GAME_NOTE_ARCHITECTURE);}
    {int lr=local_steamworks(o,w,p,exe,sl,local_mode,r,cancel);memory_free(sl);if(lr) return lr;}   /* 6'. item 33b */
    if(cancelled(cancel)) return fail(r,GAME_LAUNCH_E_CANCELLED,ECANCELED,NO_REASON);
    /* 7. Wine prefix */
    stage(o,r,GAME_LAUNCH_STAGE_PREFIX);
    if(app_paths_build(APP_PATH_TEMPLATE,0,r->runtime_version,w->tmpl,sizeof(w->tmpl))||app_paths_build(APP_PATH_PW_PREFIX,appid,NULL,w->prefix,sizeof(w->prefix))||
       app_paths_build(APP_PATH_PW_PREFIXES,0,NULL,w->dir,sizeof(w->dir))) return fail(r,GAME_LAUNCH_E_FAILED,errno,NO_REASON);
    {struct stat st;if(stat(w->tmpl,&st)||!S_ISDIR(st.st_mode)) return fail(r,GAME_LAUNCH_E_RUNTIME_DAMAGED,ENOENT,I18N_MOD_LAUNCH_REASON_NO_TEMPLATE);}
    if(app_paths_mkdirs(w->dir,0777)) return fail(r,GAME_LAUNCH_E_PREFIX,errno,NO_REASON);
    if(prefix_stage(o,w,r,cancel)) {
        int error=errno;
        if(error==ECANCELED) return fail(r,GAME_LAUNCH_E_CANCELLED,error,NO_REASON);
        if(error==ENOSPC) return fail(r,GAME_LAUNCH_E_SPACE,error,NO_REASON);
        return fail(r,GAME_LAUNCH_E_PREFIX,error,error==EIO?I18N_MOD_LAUNCH_REASON_TEMPLATE_DAMAGED:NO_REASON);
    }
    if(windows_reset_finish(w->prefix)) return fail(r,GAME_LAUNCH_E_PREFIX,errno,NO_REASON);   /* 7'. "Reset Windows" (P3) */
    prefix_registries(w,r->caps,r->language);
    /* 8. presets + .profile (install_dir = the folder on the USB drive or in <private>/local) */
    stage(o,r,GAME_LAUNCH_STAGE_PROFILE);
    unsigned written=0;
    if(runtime_presets_install(r->caps,&written)) return fail(r,GAME_LAUNCH_E_PROFILE,errno,I18N_MOD_LAUNCH_REASON_PRESETS);
    if(!batch_rc){
        char args[GAME_PROFILE_ARGUMENTS];
        int n=snprintf(args,sizeof(args),"%s%s%s",batch.arguments,batch.arguments[0]&&p->arguments[0]?" ":"",p->arguments);
        if(n<0||(size_t)n>=sizeof(args)||gog_launch_count_words(args)>GOG_LAUNCH_WORDS_MAX)
            return fail(r,GAME_LAUNCH_E_PROFILE,EINVAL,I18N_MOD_LAUNCH_REASON_ARGS_LONG);
        copy_utf8(p->arguments,sizeof(p->arguments),args);copy_utf8(p->executable,sizeof(p->executable),exe);
        copy_utf8(p->working_dir,sizeof(p->working_dir),batch.working_dir);p->unwrapped[0]=0;
    }
    if(build_spec(o,w,appid,r->caps,r)) return -1;
    w->spec.working_dir_root=(uint8_t)(!batch_rc&&!batch.working_dir[0]);
    dxvk_choice(o,w,r);   /* C37: DXVK 3.1.1 or the template's in the prefix (best effort) */
    int render=runtime_profile_render(&w->spec,r->caps,w->text,sizeof(w->text),NULL);
    if(render) {
        I18nCode c;
        if(render==RUNTIME_E_UNSUPPORTED) i18n_code_set(&c,I18N_MOD_LAUNCH_REASON_RUNTIME_OLD);
        else{i18n_code_set(&c,I18N_MOD_LAUNCH_REASON_GENERATOR);i18n_code_int(&c,"code",render);}
        return fail_code(r,GAME_LAUNCH_E_PROFILE,EINVAL,&c);
    }
    if(runtime_profile_install(&w->spec,r->caps,r->profile_sha256)) return fail(r,GAME_LAUNCH_E_PROFILE,errno,I18N_MOD_LAUNCH_REASON_PROFILE_SAVE);
    diag_emit(DIAG_RUNTIME_STAGE,DIAG_LOCAL_PREPARED,!strncmp(w->game,"/mnt/usb",8)?1:!strncmp(w->game,"/mnt/ext",8)?2:0);
    diag_emit(DIAG_RUNTIME_STAGE,DIAG_PREPARED,r->drm);
    return 0;
}
/* Start of an Epic game (caller holds game_lock): the .profile again, now with the exchange code (and the ownership
 * token) when signed in. r->profile_sha256 = digest of what the runtime will read. */
static int start_epic_profile(const GameLaunchOps *o,uint32_t appid,uint32_t caps,const GameLaunchReport *prepared,GameLaunchReport *r,Work *w)
{
    int where=o->locate?o->locate(o->context,appid,w->game,sizeof(w->game)):1;
    if(where) return fail(r,where==2?GAME_LAUNCH_E_BUSY:GAME_LAUNCH_E_NOT_INSTALLED,where==2?EBUSY:ENOENT,NO_REASON);
    if(install_record_load(w->game,&w->record)||w->record.appid!=appid||epic_install_info_load(w->game,&w->epic)||w->epic.id!=appid)
        return fail(r,GAME_LAUNCH_E_NOT_INSTALLED,ENOENT,I18N_MOD_LAUNCH_REASON_EPIC_INSTALL);
    if(profile_load(appid,&w->profile)<0) return fail(r,GAME_LAUNCH_E_PROFILE,errno,NO_REASON);
    if(prepared&&prepared->handoff_previous[0]&&!strcmp(w->profile.executable,prepared->handoff_previous)){
        uint32_t bits=handoff_repair_bits(&w->profile,prepared->handoff_detection.executable);
        if(bits){
            w->profile.detected=prepared->handoff_detection;w->profile.detected_valid=1;w->profile.unwrapped[0]=0;
            game_profile_reset_overrides(&w->profile,bits);
        }
    }
    /* The prefix as at prepare (a fresh Work): build_spec writes into it - the launcher hand-off (PW_HANDOFF, Wine 1069) and the
     * recipe's DXVK options; without it neither reached an Epic game (Amnesia: Launcher.exe's game was never handed over). */
    if(app_paths_build(APP_PATH_PW_PREFIX,appid,NULL,w->prefix,sizeof(w->prefix))) return fail(r,GAME_LAUNCH_E_FAILED,errno,NO_REASON);
    /* The start file's headers (a fresh Work): the rules of build_spec that read them (Watcom, the OpenGL year) as at prepare. */
    {char path[PATH];PeReader reader;const char *exe=w->profile.unwrapped[0]?w->profile.unwrapped:w->profile.executable;
     if(exe[0]&&!join(path,sizeof(path),w->game,exe)&&!pe_reader_file(&reader,path)){
         if(pe_parse(&reader,&w->image))memset(&w->image,0,sizeof(w->image));pe_reader_close(&reader);
         if(w->image.arch)engine_hints(w,exe);}}   /* the engine's words (Unity, Godot, NW.js) reach the Epic line as at prepare */
    GameLaunchOps launch=*o;launch.handoff=prepared&&prepared->handoff.appid?&prepared->handoff:NULL;
    if(build_spec(&launch,w,appid,caps,r)) return -1;
    int online=o->epic_session&&o->epic_exchange&&!o->epic_session(o->context,&w->session);
    w->handed=r->handoff.appid?(r->handoff.epic_words?2:1):(uint8_t)handoff_recorded(appid,&w->profile,NULL);
    if(w->handed==1) {
        /* Launcher.exe handed this program over without Epic's words: none now either (Amnesia: its command line is a path). */
        epic_session_wipe(&w->session);
        if(epic_line(w,1,w->spec.arguments)) return fail(r,GAME_LAUNCH_E_PROFILE,EINVAL,NO_REASON);
        diag_emit(DIAG_RUNTIME_STAGE,DIAG_EPIC_ARGS,3);
    } else if(epic_eos_portal(w->epic.app_name)) {
        /* An account-portal game: no exchange code, so EOS signs in through its portal (a QR code on the screen). */
        epic_session_wipe(&w->session);
        if(epic_line(w,w->handed,w->spec.arguments)) return fail(r,GAME_LAUNCH_E_PROFILE,EINVAL,NO_REASON);
        diag_emit(DIAG_RUNTIME_STAGE,DIAG_EPIC_ARGS,4);
    } else if(!online) {
        epic_session_wipe(&w->session);r->epic_offline=1;
        if(epic_line(w,w->handed,w->spec.arguments)) return fail(r,GAME_LAUNCH_E_PROFILE,EINVAL,NO_REASON);
        diag_emit(DIAG_RUNTIME_STAGE,DIAG_EPIC_ARGS,0);
    } else {
        char ovt_win[EPIC_LAUNCH_PATH_MAX+1];ovt_win[0]=0;
        memcpy(w->epic_account,w->session.account_id,sizeof(w->epic_account));w->epic_account[sizeof(w->epic_account)-1]=0;
        if(epic_ovt_wanted(w)) {
            /* Ownership token (Denuvo/EOS games): a file in the game's prefix, removed after the session. */
            char dir[PATH],name[48],file[PATH];unsigned char *token=NULL;size_t size=0;
            if(!o->epic_ownership||epic_ovt_path(appid,dir,sizeof(dir),name,sizeof(name))||join(file,sizeof(file),dir,name)||
               o->epic_ownership(o->context,&w->session,w->epic.namespace_id,w->epic.catalog_item_id,&token,&size,NULL)) {
                if(token){memset(token,0,size);memory_free(token);token=NULL;}
                if(epic_ovt_required(w)){epic_session_wipe(&w->session);return fail(r,GAME_LAUNCH_E_LICENSE,EACCES,I18N_MOD_LAUNCH_REASON_EPIC_OWNERSHIP);}
            }
            if(token) {
            int rc=app_paths_mkdirs(dir,0777)&&errno!=EEXIST?-1:runtime_write_atomic(file,token,size,0600)<0?-1:0;int error=errno;
            memset(token,0,size);memory_free(token);
            if(rc||runtime_windows_path(dir,name,ovt_win,sizeof(ovt_win))){epic_session_wipe(&w->session);(void)unlink(file);return fail(r,GAME_LAUNCH_E_FAILED,rc?error:ENAMETOOLONG,NO_REASON);}
            }
        }
        EpicLaunchParams params;epic_params(o,w,&w->session,ovt_win[0]?ovt_win:NULL,&params);
        /* R2: the sidecar's deployment id, as Legendary passes it (-epicdeploymentid); best effort, never fails the start */
        char deployment[EPIC_DEPLOYMENT_MAX+1];deployment[0]=0;
        if(o->epic_deployment) {
            int d=o->epic_deployment(o->context,&w->session,w->epic.namespace_id,w->epic.catalog_item_id,w->epic.app_name,deployment,sizeof(deployment),NULL);
            if(d==0&&deployment[0]) params.deployment_id=deployment;
            if(d==0||d==1) diag_emit(DIAG_RUNTIME_STAGE,DIAG_EPIC_DEPLOYMENT,(d==0?0:1)+(ovt_win[0]?10:0));
            else diag_emit(DIAG_RUNTIME_FAILED,DIAG_EPIC_DEPLOYMENT,d);
        }
        ExchangeCtx x={o,&w->session};int xerr=0;
        int e=epic_launch_prepare(&params,epic_exchange_cb,&x,w->session.access_token,NULL,&w->args,&xerr);
        /* the pre-flight refuses a line too long before any code is made: try again without the deployment id */
        if((e==EPIC_LAUNCH_TOO_LONG||e==EPIC_LAUNCH_TOO_MANY_WORDS)&&params.deployment_id) {
            params.deployment_id=NULL;diag_emit(DIAG_RUNTIME_STAGE,DIAG_EPIC_DEPLOYMENT,2+(ovt_win[0]?10:0));
            e=epic_launch_prepare(&params,epic_exchange_cb,&x,w->session.access_token,NULL,&w->args,&xerr);
        }
        epic_session_wipe(&w->session);
        /* Epic unreachable for the exchange code: start offline instead (a cancel or a bad profile still fails). */
        if(e==EPIC_LAUNCH_EXCHANGE){epic_launch_args_wipe(&w->args);(void)epic_scrub(appid);r->epic_offline=1;
            if(epic_line(w,w->handed,w->spec.arguments)) return fail(r,GAME_LAUNCH_E_PROFILE,EINVAL,NO_REASON);
            diag_emit(DIAG_RUNTIME_STAGE,DIAG_EPIC_ARGS,2);e=0;}
        else if(e){epic_launch_args_wipe(&w->args);(void)epic_scrub(appid);
            return fail(r,e==EPIC_LAUNCH_EXCHANGE?GAME_LAUNCH_E_OFFLINE:e==EPIC_LAUNCH_CANCELLED?GAME_LAUNCH_E_CANCELLED:GAME_LAUNCH_E_PROFILE,
                        e==EPIC_LAUNCH_EXCHANGE?ENOTCONN:EINVAL,e==EPIC_LAUNCH_EXCHANGE?I18N_MOD_LAUNCH_REASON_EPIC_EXCHANGE:epic_launch_text_key(e));}
        if(!r->epic_offline){
            memcpy(w->spec.arguments,w->args.arguments,sizeof(w->spec.arguments)<sizeof(w->args.arguments)?sizeof(w->spec.arguments):sizeof(w->args.arguments));
            w->spec.arguments[sizeof(w->spec.arguments)-1]=0;epic_launch_args_wipe(&w->args);
            diag_emit(DIAG_RUNTIME_STAGE,DIAG_EPIC_ARGS,1);
        }
    }
    if(runtime_profile_install(&w->spec,caps,r->profile_sha256)){int error=errno;(void)epic_scrub(appid);return fail(r,GAME_LAUNCH_E_PROFILE,error,NO_REASON);}
    return 0;
}
int game_launch_prepare(const GameLaunchOps *ops,uint32_t appid,atomic_int *cancel,GameLaunchReport *report)
{
    if(!report){errno=EINVAL;return -1;}
    memset(report,0,sizeof(*report));
    if(!ops||!appid) return fail(report,GAME_LAUNCH_E_FAILED,EINVAL,NO_REASON);
    int epic=GAME_ID_PROVIDER(appid)==PROVIDER_EPIC&&game_id_valid(appid),local=GAME_ID_PROVIDER(appid)==PROVIDER_LOCAL&&game_id_valid(appid),
        gog=GAME_ID_PROVIDER(appid)==PROVIDER_GOG&&game_id_valid(appid);
    if(!game_id_steam_appid(appid)&&!(epic&&ops->epic_session)&&!(local&&ops->local_info)&&!gog) return fail(report,GAME_LAUNCH_E_UNAVAILABLE,ENOTSUP,FOREIGN_PROVIDER);
    if(app_paths_prefix_safe(appid))return fail(report,GAME_LAUNCH_E_PREFIX,errno,I18N_MOD_LAUNCH_REASON_SAVES);
    Work *w=memory_calloc(1,sizeof(*w));
    if(!w) return fail(report,GAME_LAUNCH_E_FAILED,ENOMEM,NO_REASON);
    pthread_mutex_lock(&game_lock);
    int rc=epic?prepare_epic_locked(ops,appid,cancel,report,w):gog?prepare_gog_locked(ops,appid,cancel,report,w):local?prepare_local_locked(ops,appid,cancel,report,w):prepare_locked(ops,appid,cancel,report,w),error=errno;
#if PS5PCGL_STEAM_ONLINE
    if(!rc)report->online_stage=0;
    else if(report->online&&online_forget(appid,w->game))online_fail(report,SO_IO);
#endif
    pthread_mutex_unlock(&game_lock);
    if(epic||gog) work_wipe(w); else memset(&w->info,0,sizeof(w->info));
    memory_free(w);
    errno=error;return rc;
}

/* ---------- start ---------- */
typedef struct {const GameLaunchOps *ops;Work *work;uint32_t appid;int opened;} PlaytimeStart;
static void playtime_start(void *context,const char *session)
{
    PlaytimeStart *ctx=context;const GameLaunchOps *o=ctx->ops;Work *w=ctx->work;uint32_t appid=ctx->appid;
    /* GOG playtime: the session opens now (product of the install) and closes in game_launch_finish; it is sent after the
     * session with the GOG account (DownloadGogPlaytimeHook) or waits in the queue. */
    if(GAME_ID_PROVIDER(appid)==PROVIDER_GOG){char root[PATH],game[STORAGE_PATH_MAX];GogInstallInfo *gi=memory_alloc(sizeof(*gi));int ok=gi&&o->locate&&!o->locate(o->context,appid,game,sizeof(game))&&!gog_install_info_load(game,gi)&&gi->id==appid;
        if(!ok||app_paths_build(APP_PATH_PRIVATE_ROOT,0,NULL,root,sizeof(root))||gog_playtime_begin(root,appid,gi->product,session,0))
            diag_emit(DIAG_RUNTIME_FAILED,DIAG_GOG_PLAYTIME,PLAYTIME_BEGIN*1000+(errno>0&&errno<1000?errno:999));
        else ctx->opened=1;
        if(gi){memset(gi,0,sizeof(*gi));memory_free(gi);}}
    /* Epic playtime: the session opens now (account of the launch, "" offline) and closes in game_launch_finish. */
    if(w){char root[PATH];
        if(app_paths_build(APP_PATH_PRIVATE_ROOT,0,NULL,root,sizeof(root))||epic_playtime_begin(root,appid,w->epic.app_name,w->epic_account[0]?w->epic_account:NULL,session,0))
            diag_emit(DIAG_RUNTIME_FAILED,DIAG_EPIC_PLAYTIME,PLAYTIME_BEGIN*1000+(errno>0&&errno<1000?errno:999));
        else ctx->opened=1;}
}

#if PS5PCGL_STEAM_ONLINE
static void abandon_locked(const GameLaunchOps *o,uint32_t app)
{
    char game[STORAGE_PATH_MAX];
    if(!game_id_steam_appid(app))return;
    (void)online_forget(app,o&&o->locate&&!o->locate(o->context,app,game,sizeof(game))?game:NULL);
}
void game_launch_abandon(const GameLaunchOps *o,uint32_t app)
{
    pthread_mutex_lock(&game_lock);abandon_locked(o,app);pthread_mutex_unlock(&game_lock);
}
#endif
int game_launch_start(const GameLaunchOps *o,uint32_t appid,int origin,const GameLaunchReport *prepared,GameLaunchReport *r)
{
    if(!r){errno=EINVAL;return -1;}
    memset(r,0,sizeof(*r));
    if(!o||!appid) return fail(r,GAME_LAUNCH_E_FAILED,EINVAL,NO_REASON);
    r->stage=GAME_LAUNCH_STAGE_START;
    int epic=GAME_ID_PROVIDER(appid)==PROVIDER_EPIC&&game_id_valid(appid),local=GAME_ID_PROVIDER(appid)==PROVIDER_LOCAL&&game_id_valid(appid),
        gog=GAME_ID_PROVIDER(appid)==PROVIDER_GOG&&game_id_valid(appid);
    if(!game_id_steam_appid(appid)&&!(epic&&o->epic_session)&&!(local&&o->local_info)&&!gog) return fail(r,GAME_LAUNCH_E_UNAVAILABLE,ENOTSUP,FOREIGN_PROVIDER);
#if PS5PCGL_STEAM_ONLINE
    if(prepared&&prepared->online)r->online_stage=SO_STAGE_LIST;
    if(prepared&&prepared->online&&(!o->backend||app_paths_prefix_safe(appid)))game_launch_abandon(o,appid);
#endif
    if(!o->backend) return fail(r,GAME_LAUNCH_E_UNAVAILABLE,ENOSYS,NO_REASON);
    if(app_paths_prefix_safe(appid))return fail(r,GAME_LAUNCH_E_PREFIX,errno,I18N_MOD_LAUNCH_REASON_SAVES);
    Work *w=NULL;
    pthread_mutex_lock(&game_lock);
    stage(o,r,GAME_LAUNCH_STAGE_START);
    int rc=-1;
    uint32_t caps=0;
    if(prepared){caps=prepared->caps;r->stall_hint=prepared->stall_hint;r->hud_xl=prepared->hud_xl;r->pad_switch=prepared->pad_switch;memcpy(r->profile_sha256,prepared->profile_sha256,sizeof(r->profile_sha256));}
    else {
        RuntimeInfo info;memset(&info,0,sizeof(info));char buffer[PATH];const char *rt=runtime_dir(o,buffer,sizeof(buffer));
        if(!rt||runtime_check(rt,RUNTIME_CHECK_QUICK,&info)!=RUNTIME_STATUS_OK){fail(r,GAME_LAUNCH_E_RUNTIME_DAMAGED,EIO,NO_REASON);goto done;}
        caps=info.capabilities;r->stall_hint=info.stall_hint;r->hud_xl=info.hud_xl;r->pad_switch=info.pad_switch;
    }
    r->caps=caps;
    /* Epic: the .profile with the exchange code made now (single-use, valid for minutes). */
    if(epic){
        if(!(w=memory_calloc(1,sizeof(*w)))){fail(r,GAME_LAUNCH_E_FAILED,ENOMEM,NO_REASON);goto done;}
        if(start_epic_profile(o,appid,caps,prepared,r,w)) goto done;
    }
    {
        /* profiles.lst: the game first, then installed games that already have a profile. */
        uint32_t list[GAME_LAUNCH_LIST_MAX],installed[GAME_LAUNCH_LIST_MAX];size_t n=0;
        list[n++]=appid;
        unsigned count=o->installed?o->installed(o->context,installed,GAME_LAUNCH_LIST_MAX):0;
        if(count>GAME_LAUNCH_LIST_MAX) count=GAME_LAUNCH_LIST_MAX;
        for(unsigned i=0;i<count&&n<GAME_LAUNCH_LIST_MAX;++i) if(installed[i]&&installed[i]!=appid&&profile_exists(installed[i])) list[n++]=installed[i];
        RuntimeListReport lr;
        if(runtime_profiles_sync(list,n,caps,&lr)) {
            int error=errno;
            fail(r,error==ENOSPC?GAME_LAUNCH_E_LIBRARY_FULL:GAME_LAUNCH_E_PROFILE,error,error==ENOSPC?NO_REASON:I18N_MOD_LAUNCH_REASON_PROFILES_LIST);
            goto done;
        }
    }
    RuntimeLaunchRequest request;memset(&request,0,sizeof(request));
    PlaytimeStart play={o,w,appid,0};
    if(epic||gog){request.on_launch=playtime_start;request.launch_context=&play;}
    request.runtime_dir=app_paths_private_runtime();
    request.appid=appid;request.origin=origin;memcpy(request.profile_sha256,r->profile_sha256,sizeof(request.profile_sha256));
    /* Steam presence: the payload keeps the account "in game" while our app is closed (docs/PLAYTIME.md section 2). */
    int presence=0,family=0;uint32_t copy=0;
    uint64_t player=!epic&&!local&&!gog&&o->steamid?o->steamid(o->context):0;
    if(!epic&&!local&&!gog&&o->steam_access){
        int listed=o->owns?o->owns(o->context,appid):-1;
        if(!player||(prepared&&prepared->steam_player!=(uint32_t)player)||(listed!=1&&listed!=2&&listed!=-2)){
            access_failure(r,STEAM_ACCESS_LOST);goto done;
        }
        int access=listed==1?0:o->steam_access(o->context,appid,player,&copy,&family,NULL);
        if(access){access_failure(r,access);goto done;}
    }
#if PS5PCGL_STEAM_ONLINE
    if(prepared&&prepared->online){
        r->online=1;
        uint64_t now=o->backend->now?o->backend->now(o->backend->context):(uint64_t)time(NULL);
        r->online_stage=SO_STAGE_REFRESH;
        int handoff=online_refresh(appid,o->steamid?o->steamid(o->context):0,now);
        if(handoff){online_fail(r,handoff);goto done;}
        r->online_stage=SO_STAGE_START;
    }
#endif
    if(!epic&&!local&&!gog&&!r->online&&o->presence){
        if(player&&(!family||copy)){presence=!o->presence(o->context,appid,(uint32_t)player,copy);diag_emit(DIAG_RUNTIME_STAGE,STEAM_PRESENCE_DIAG,presence?PRESENCE_APP_STARTED:0);}
        else diag_emit(DIAG_RUNTIME_STAGE,STEAM_PRESENCE_DIAG,PRESENCE_APP_NO_SESSION);
    }
    if(runtime_launch_start(o->backend,&request,&r->launch)){int error=errno?errno:EIO;
        if(play.opened){
            const char *root=app_paths_private_root();
            if(gog)(void)gog_playtime_end(root,r->launch.session,appid,0,0,0);
            else (void)epic_playtime_end(root,r->launch.session,appid,0,0,0);
        }
        if(presence){(void)o->presence(o->context,0,0,0);diag_emit(DIAG_RUNTIME_STAGE,STEAM_PRESENCE_DIAG,PRESENCE_APP_CANCELLED);}
        fail(r,GAME_LAUNCH_E_REFUSED,error,NO_REASON);goto done;}
    r->online_stage=0;
    diag_emit(DIAG_RUNTIME_STAGE,DIAG_STARTED,origin);
    rc=0;
done:{int error=errno;
#if PS5PCGL_STEAM_ONLINE
    if(rc&&prepared&&prepared->online){abandon_locked(o,appid);if(online_warning())online_fail(r,SO_IO);}
#endif
    if(epic&&rc) (void)epic_scrub(appid);   /* not started: the exchange code leaves the .profile now */
    if(w){work_wipe(w);memory_free(w);}
    pthread_mutex_unlock(&game_lock);errno=error;}
    return rc;
}

/* ---------- after the session ---------- */
/* After a session: last played and the session status only. */
typedef struct {const RuntimeJournal *journal;int outcome;} Finished;
static void merge_session(GameProfile *p,const void *ctx)
{
    const Finished *f=ctx;int outcome=f->outcome;
    game_profile_mark_played(p,f->journal->started_at);
    int note=GAME_NOTE_NONE,compat=-1;
    if(!(p->overrides&GAME_OVERRIDE_COMPAT)&&p->compat!=GAME_COMPAT_UNSUPPORTED) {
        if(outcome==RUNTIME_OUTCOME_CLEAN){compat=GAME_COMPAT_WORKS;note=GAME_NOTE_NONE;}
        else if(outcome==RUNTIME_OUTCOME_CRASH){compat=GAME_COMPAT_ISSUES;note=GAME_NOTE_SESSION_CRASH;}
        else if(outcome==RUNTIME_OUTCOME_NO_FRAME){compat=GAME_COMPAT_ISSUES;note=GAME_NOTE_SESSION_NO_FRAME;}
        else if(outcome==RUNTIME_OUTCOME_START_FAILED){compat=GAME_COMPAT_ISSUES;note=GAME_NOTE_SESSION_START_FAILED;}
        else if(outcome==RUNTIME_OUTCOME_CLOSE_TIMEOUT&&p->compat==GAME_COMPAT_UNKNOWN){compat=GAME_COMPAT_ISSUES;note=GAME_NOTE_SESSION_CLOSE_TIMEOUT;}
    }
    if(compat>=0){p->compat=(uint8_t)compat;p->reason=GAME_REASON_NONE;game_note_set(&p->compat_code,p->compat_note,sizeof(p->compat_note),note,0,0);}
}
/* An Epic portal word a launcher passes on (-AUTH_*, -epic*, -EpicPortal): one-time codes and the account, never kept. */
static int epic_word(const char *w,size_t n){return (n>=6&&!strncasecmp(w,"-AUTH_",6))||(n>=5&&!strncasecmp(w,"-epic",5));}
/* The words of args without Epic's (in place); how many went. Quoted words are kept as they are. */
static int epic_words_strip(char *args)
{
    char out[GAME_PROFILE_ARGUMENTS];size_t n=0;int gone=0;const char *c=args;
    while(*c) {
        while(*c==' ')++c;if(!*c)break;
        const char *b=c;int q=0;while(*c&&(q||*c!=' ')){if(*c=='"')q=!q;++c;}
        size_t k=(size_t)(c-b);
        if(epic_word(b,k)){++gone;continue;}
        if(n+(n?1:0)+k>=sizeof(out))break;
        if(n)out[n++]=' ';memcpy(out+n,b,k);n+=k;
    }
    out[n]=0;memcpy(args,out,n+1);return gone;
}
static int dos_to_rel(const char *dos,const char *game,char *out,size_t cap)
{
    char unix_path[PATH];size_t n=0;
    if((dos[0]!='Z'&&dos[0]!='z')||dos[1]!=':')return -1;
    for(const char *c=dos+2;*c;++c){
        if(n+1==sizeof(unix_path))return -1;
        unix_path[n++]=*c=='\\'?'/':*c;
    }
    unix_path[n]=0;size_t g=strlen(game);
    while(n>1&&unix_path[n-1]=='/')unix_path[--n]=0;
    if(!strcmp(unix_path,game)){if(cap)out[0]=0;return 0;}
    if(strncmp(unix_path,game,g)||unix_path[g]!='/'||strlen(unix_path+g+1)>=cap)return -1;
    if(storage_relative_path_check(unix_path+g+1)!=STORAGE_NAME_OK) return -1;
    memcpy(out,unix_path+g+1,strlen(unix_path+g+1)+1);return 0;
}
/* Wine 1069-1072: consume "<Windows path>\n<command line>\n<working folder>\n" in the prefix.
 * 0 absent, -1 invalid, 1 accepted, 2 blocked, 3 immediate continuation only. */
static int handoff_read(uint32_t appid,GameLaunchHandoff *h)
{
    char prefix[PATH],path[PATH],*text=NULL,*game=NULL;size_t size=0,gsize=0;int rc=-1;
    memset(h,0,sizeof(*h));
    if(app_paths_prefix_safe(appid)||app_paths_build(APP_PATH_PW_PREFIX,appid,NULL,prefix,sizeof(prefix))||join(path,sizeof(path),prefix,HANDOFF_FILE)) return -1;
    int r=runtime_read_file(path,8192,&text,&size);
    if(r) return r==1?0:-1;
    if(unlink(path)) goto done;
    char dirfile[PATH];
    if(join(dirfile,sizeof(dirfile),prefix,HANDOFF_DIR_FILE)||runtime_read_file(dirfile,PATH-1,&game,&gsize)||
       !gsize||game[0]!='/'||memchr(game,0,gsize)||memchr(text,0,size)) goto done;
    char *expected=strchr(game,'\n');
    if(expected)*expected++=0;
    char *line[3]={0};char *p=text;
    for(int i=0;i<3&&p;++i){line[i]=p;char *nl=strchr(p,'\n');if(nl){*nl=0;p=nl+1;}else p=NULL;}
    if(!line[0]||!line[1]) goto done;
    if(dos_to_rel(line[0],game,h->exe,sizeof(h->exe))||!start_file_present(game,h->exe)) goto done;
    {size_t n=strlen(h->exe);if(n<5||strcasecmp(h->exe+n-4,".exe")) goto done;}
    if(handoff_blocked(pe_classify_path(h->exe))){rc=2;goto done;}
    /* A failed AoW3 start can send us back to Qt. Do not save that as the player's next start file. */
    if(ieq(leaf(h->exe),aow3_launcher)){
        char rel[PATH];folder_of(h->exe,rel,sizeof(rel));
        if(!join(path,sizeof(path),game,rel[0]?rel:".")&&dir_has_ci(path,aow3_engine)){rc=2;goto done;}
    }
    if(expected&&(!ieq(h->exe,expected)||!ieq(leaf(h->exe),aow3_engine)||(game_id_steam_appid(appid)&&appid!=226840))){
        rc=2;goto done;
    }
    /* the command line's words after the program's own (quoted or not) */
    const char *c=line[1];while(*c==' ')++c;
    size_t program=strlen(line[0]);
    if(expected&&!strncasecmp(c,line[0],program)&&(!c[program]||c[program]==' '))c+=program;
    else if(*c=='"'){const char *q=strchr(c+1,'"');c=q?q+1:c+strlen(c);}else{while(*c&&*c!=' ')++c;}
    while(*c==' ')++c;
    if(strlen(c)>=sizeof(h->args)) goto done;
    for(const char *k=c;*k;++k) if((unsigned char)*k<0x20) goto done;
    memcpy(h->args,c,strlen(c)+1);h->epic_words=epic_words_strip(h->args);
    if(line[2]&&line[2][0]&&dos_to_rel(line[2],game,h->wd,sizeof(h->wd))) h->wd[0]=0;
    h->appid=appid;rc=expected?3:1;
    done: memory_free(text);memory_free(game);
    return rc;
}
/* Record accepted hand-offs for every provider, including Epic's argument policy. */
static int handoff_note(uint32_t appid,const GameLaunchHandoff *h)
{
    char prefix[PATH],path[PATH],text[GAME_PROFILE_PATH+8];
    if(app_paths_build(APP_PATH_PW_PREFIX,appid,NULL,prefix,sizeof(prefix))||join(path,sizeof(path),prefix,HANDOFF_EPIC_FILE)) return -1;
    int n=snprintf(text,sizeof(text),"%s\n%d\n",h->exe,h->epic_words?1:0);
    if(n<=0||(size_t)n>=sizeof(text)){errno=EINVAL;return -1;}
    return runtime_write_atomic(path,text,(size_t)n,0644);
}
/* The start file as a launcher's program (HANDOFF_EPIC_FILE): 0 not one, 1 handed over without Epic's words (Launcher.exe ->
 * Amnesia.exe, which takes its command line as a config file path: the account words broke it), 2 with them. Either way the
 * manifest's command and arguments are its launcher's, not its own. */
static int handoff_recorded(uint32_t appid,const GameProfile *p,int *missing)
{
    char prefix[PATH],path[PATH],*text=NULL;size_t size=0;int handed=0;
    if(missing)*missing=0;
    if(!p->executable[0]||app_paths_build(APP_PATH_PW_PREFIX,appid,NULL,prefix,sizeof(prefix))||
       join(path,sizeof(path),prefix,HANDOFF_EPIC_FILE))return 0;
    int rc=runtime_read_file(path,GAME_PROFILE_PATH+8,&text,&size);
    if(rc){if(missing)*missing=rc==1;return 0;}
    char *nl=memchr(text,'\n',size);
    if(nl&&(size_t)(nl-text)==strlen(p->executable)&&!memcmp(text,p->executable,(size_t)(nl-text))&&
       text+size-nl==3&&nl[2]=='\n')
        handed=nl[1]=='0'?1:nl[1]=='1'?2:0;
    memory_free(text);return handed;
}
typedef struct {const GameLaunchHandoff *handoff;uint8_t *changes;} HandoffMerge;
static void merge_handoff(GameProfile *p,const void *ctx)
{
    const HandoffMerge *m=ctx;const GameLaunchHandoff *h=m->handoff;
    if(strcmp(p->executable,h->exe)) *m->changes|=SESSION_CHANGE_EXECUTABLE;
    if(strcmp(p->arguments,h->args)) *m->changes|=SESSION_CHANGE_ARGUMENTS;
    if(strcmp(p->working_dir,h->wd)) *m->changes|=SESSION_CHANGE_WORKDIR;
    p->executable_picked=0;
    copy_utf8(p->executable,sizeof(p->executable),h->exe);p->overrides|=GAME_OVERRIDE_EXECUTABLE;
    copy_utf8(p->arguments,sizeof(p->arguments),h->args);p->overrides|=GAME_OVERRIDE_ARGUMENTS;
    copy_utf8(p->working_dir,sizeof(p->working_dir),h->wd);p->overrides|=GAME_OVERRIDE_WORKING_DIR;
}
/* Epic playtime: the session's start (the log's head time, else the launch) and end (the log's last write: prospero-win
 * writes session_end when the game is gone). No log, a refused start or implausible times: the entry goes unreported. */
static void epic_playtime_close(const RuntimeJournal *j,const RuntimeSessionReport *s)
{
    char root[PATH],logs[PATH],file[PATH],name[32];uint64_t start=0,end=0;struct stat st;
    if(app_paths_build(APP_PATH_PRIVATE_ROOT,0,NULL,root,sizeof(root))) return;
    if(s&&s->found&&j->state!=RUNTIME_STATE_FAILED&&j->outcome!=RUNTIME_OUTCOME_START_FAILED&&!app_paths_build(APP_PATH_PW_LOGS,0,NULL,logs,sizeof(logs))&&
       snprintf(name,sizeof(name),"session-%u.log",s->index)<(int)sizeof(name)&&!join(file,sizeof(file),logs,name)&&!stat(file,&st)&&S_ISREG(st.st_mode)&&st.st_mtime>0){
        start=s->report_time?s->report_time:j->started_at;end=(uint64_t)st.st_mtime;}
    int rc=epic_playtime_end(root,j->session,j->appid,start,end,0);
    if(rc<0) diag_emit(DIAG_RUNTIME_FAILED,DIAG_EPIC_PLAYTIME,PLAYTIME_END*1000+(errno>0&&errno<1000?errno:999));
    else diag_emit(DIAG_RUNTIME_STAGE,DIAG_EPIC_PLAYTIME,rc?PLAYTIME_NO_END:PLAYTIME_END);
}
/* GOG playtime: the same times as Epic (the session log); under a minute or implausible: removed unsent. */
static void gog_playtime_close(const RuntimeJournal *j,const RuntimeSessionReport *s)
{
    char root[PATH],logs[PATH],file[PATH],name[32];uint64_t start=0,end=0;struct stat st;
    if(app_paths_build(APP_PATH_PRIVATE_ROOT,0,NULL,root,sizeof(root))) return;
    if(s&&s->found&&j->state!=RUNTIME_STATE_FAILED&&j->outcome!=RUNTIME_OUTCOME_START_FAILED&&!app_paths_build(APP_PATH_PW_LOGS,0,NULL,logs,sizeof(logs))&&
       snprintf(name,sizeof(name),"session-%u.log",s->index)<(int)sizeof(name)&&!join(file,sizeof(file),logs,name)&&!stat(file,&st)&&S_ISREG(st.st_mode)&&st.st_mtime>0){
        start=s->report_time?s->report_time:j->started_at;end=(uint64_t)st.st_mtime;}
    int rc=gog_playtime_end(root,j->session,j->appid,start,end,0);
    if(rc<0) diag_emit(DIAG_RUNTIME_FAILED,DIAG_GOG_PLAYTIME,PLAYTIME_END*1000+(errno>0&&errno<1000?errno:999));
    else diag_emit(DIAG_RUNTIME_STAGE,DIAG_GOG_PLAYTIME,rc?PLAYTIME_NO_END:PLAYTIME_END);
}
/* ---------- Steam presence payload (console) ---------- */
static uint64_t presence_now(void *c){(void)c;time_t t=time(NULL);return t>0?(uint64_t)t:0;}
static void presence_sleep(void *c,unsigned ms){(void)c;usleep(ms*1000u);}
static int presence_send(void *c,const unsigned char *elf,size_t size){(void)c;return elfldr_send_payload(local_net_default(),elf,size,3000);}
static const SteamPresenceLaunchOps presence_ops={NULL,presence_now,presence_sleep,presence_send};
static int presence_root(char root[PATH]){return app_paths_root_kind()==APP_ROOT_DATA&&!app_paths_build(APP_PATH_PRIVATE_ROOT,0,NULL,root,PATH)?0:-1;}
int game_launch_presence_native(void *context,uint32_t appid,uint32_t player,uint32_t owner)
{
    (void)context;char root[PATH];int step=PRESENCE_STEP_REQUEST;
    if(presence_root(root)){diag_emit(DIAG_RUNTIME_FAILED,STEAM_PRESENCE_DIAG,PRESENCE_STEP_REQUEST*1000+EACCES);return -1;}
    if(!appid){steam_presence_cancel(&presence_ops,root);return 0;}
    const unsigned char *elf=NULL;size_t size=0;steam_presence_embedded(&elf,&size);
    if(steam_presence_start_copy(&presence_ops,root,appid,elf,size,&step,player,owner)){diag_emit(DIAG_RUNTIME_FAILED,STEAM_PRESENCE_DIAG,step*1000+(errno>0&&errno<1000?errno:999));return -1;}
    return 0;
}
int game_launch_presence_stop(void)
{
    char root[PATH];if(presence_root(root)) return 0;
    if(steam_presence_stop(&presence_ops,root)) diag_emit(DIAG_RUNTIME_STAGE,STEAM_PRESENCE_DIAG,PRESENCE_APP_STOPPED);
    return steam_presence_take_blocked(root);
}
/* P1 (docs/SESSION_REASON.md): what probably went wrong in this session, kept for the library ("Ostatnia sesja: ...") as
 * <private>/launch/<stem>.last; a clean session stores NONE (the previous reason goes). Diagnostics: the code only. */
static void session_reason_note(const RuntimeJournal *j,const RuntimeSessionReport *s,int outcome,uint8_t *console_model)
{
    SessionReason why;
    if(s&&s->found&&outcome!=RUNTIME_OUTCOME_CLEAN) (void)session_reason_read_log(NULL,s->index,outcome,s->content,&why);
    else session_reason_from_outcome(outcome,&why);
    /* M2 (docs/RUNTIME_INTEGRATION_19.md): the title's session state file ([guard] state, removed before the launch) says
     * whether its memory or frame guard closed the game; such a close wins over what the log says. Codes only in diagnostics. */
    {
        char dir[PATH],path[PATH],stem[GAME_ID_STEM_MAX];SessionState st;
        if(!app_paths_build(APP_PATH_PW_STATE,0,NULL,dir,sizeof(dir))&&game_id_stem(j->appid,stem,sizeof(stem))>0&&
           snprintf(path,sizeof(path),"%s/%s.state",dir,stem)<(int)sizeof(path)) {
            int rc=session_state_read(path,&st);
            if(rc==0){uint32_t seconds=0;int kind=session_state_guard(&st,&seconds);
                if(console_model) *console_model=st.model;
                if(kind)session_reason_guard(&why,kind,seconds);diag_emit(DIAG_RUNTIME_STAGE,DIAG_GUARD,session_state_diag(&st));}
            else if(rc<0) diag_emit(DIAG_RUNTIME_FAILED,DIAG_GUARD,errno);
        }
    }
    why.at=j->started_at;
    if(session_reason_store(j->appid,&why)) diag_emit(DIAG_RUNTIME_FAILED,DIAG_SESSION_REASON,errno);
    diag_emit(DIAG_RUNTIME_STAGE,DIAG_SESSION_REASON,why.code);
    if(why.code==SESSION_REASON_MISSING_MFC&&why.vc_year) diag_emit(DIAG_RUNTIME_STAGE,DIAG_SESSION_REASON,1000000+why.vc_year);
}
int game_launch_last_session(uint32_t appid,SessionReason *out){return session_reason_load(appid,out);}
int game_launch_reset_windows(uint32_t appid)
{
    char prefix[PATH];
    if(!game_id_valid(appid)){errno=EINVAL;return -1;}
    if(app_paths_build(APP_PATH_PW_PREFIX,appid,NULL,prefix,sizeof(prefix))) return -1;
    pthread_mutex_lock(&game_lock);   /* never while this game's launch is being prepared */
#if PS5PCGL_STEAM_ONLINE
    if(online_revoke(appid,NULL)){pthread_mutex_unlock(&game_lock);errno=EIO;return -1;}
#endif
    if(game_id_steam_appid(appid)&&runtime_prefix_steam_unlink(prefix)){pthread_mutex_unlock(&game_lock);return -1;}
    int rc=prefix_reset_begin(prefix),error=errno;
    pthread_mutex_unlock(&game_lock);
    if(rc<0) diag_emit(DIAG_RUNTIME_FAILED,DIAG_WINDOWS_RESET,error);
    else diag_emit(DIAG_RUNTIME_STAGE,DIAG_WINDOWS_RESET,rc==0?1:4);
    errno=error;return rc;
}
int game_launch_finish(const RuntimeJournal *j,const RuntimeSessionReport *session,uint8_t *console_model,uint8_t *changes,
                       GameLaunchHandoff *handoff)
{
    if(handoff)memset(handoff,0,sizeof(*handoff));
    if(console_model)*console_model=0;
    if(changes)*changes=0;
    if(!j||!j->appid){errno=EINVAL;return -1;}
#if PS5PCGL_STEAM_ONLINE
    if(game_id_steam_appid(j->appid)){
        if(session&&(session->online_failure||session->online_start_stage))(void)online_forget(j->appid,NULL);
        online_startup();
    }
#endif
    Finished f={j,j->state==RUNTIME_STATE_FAILED?RUNTIME_OUTCOME_START_FAILED:j->outcome};
    pthread_mutex_lock(&game_lock);
    if(game_id_valid(j->appid)) session_reason_note(j,session,f.outcome,console_model);   /* P1: before the Epic scrub rewrites the session log */
    /* Epic: the session is over, the one-time words leave the .profile (and the ownership token file goes). */
    /* Playtime first: the scrub below rewrites the session log, and its last write is the session's end. */
    if(GAME_ID_PROVIDER(j->appid)==PROVIDER_EPIC&&game_id_valid(j->appid)) epic_playtime_close(j,session);
    if(GAME_ID_PROVIDER(j->appid)==PROVIDER_GOG&&game_id_valid(j->appid)) gog_playtime_close(j,session);
    if(GAME_ID_PROVIDER(j->appid)==PROVIDER_EPIC&&(epic_scrub(j->appid)|epic_scrub_logs())) diag_emit(DIAG_RUNTIME_FAILED,DIAG_EPIC_ARGS,errno);
    /* Runtime .5 session lines (docs/RUNTIME_05.md section 0): counts and masks only; no line, no event. */
    if(session&&session->found&&session->ds_summary) {
        diag_emit(DIAG_RUNTIME_STAGE,DIAG_DUALSENSE_SUMMARY,(int)session->ds_mask);
        if(session->ds_unknown) diag_emit(DIAG_RUNTIME_FAILED,DIAG_DUALSENSE_SUMMARY,session->ds_unknown>INT32_MAX?INT32_MAX:(int)session->ds_unknown);
    }
    if(session&&session->found&&session->switch_seen) diag_emit(DIAG_RUNTIME_STAGE,DIAG_INPUT_SWITCH,session->switch_count>INT32_MAX?INT32_MAX:(int)session->switch_count);
    int rc=profile_update(j->appid,merge_session,&f,NULL),error=errno;
    if(!rc) diag_emit(DIAG_RUNTIME_STAGE,DIAG_FINISHED,f.outcome>=0&&f.outcome<RUNTIME_OUTCOME_COUNT?f.outcome:0);
    /* The launcher's game, handed over (Wine 1069): the next start runs it directly. */
    {GameLaunchHandoff h;int hr=handoff_read(j->appid,&h);
#if PS5PCGL_STEAM_ONLINE
     /* Never import a launcher command line from an authenticated online game. */
     if(online_recent(j->appid)){memset(&h,0,sizeof(h));hr=0;}
#endif
     if(hr==3){
         if(handoff&&j->state==RUNTIME_STATE_ENDED){*handoff=h;diag_emit(DIAG_RUNTIME_STAGE,DIAG_HANDOFF,HANDOFF_DIAG_ACCEPTED);}
     }else if(hr==1){uint8_t saved=0;HandoffMerge merge={&h,&saved};
              if(profile_update(j->appid,merge_handoff,&merge,NULL))diag_emit(DIAG_RUNTIME_FAILED,DIAG_HANDOFF,2);
              else{diag_emit(DIAG_RUNTIME_STAGE,DIAG_HANDOFF,HANDOFF_DIAG_ACCEPTED);
                   int er=handoff_note(j->appid,&h);
                   if(!er&&GAME_ID_PROVIDER(j->appid)==PROVIDER_EPIC)saved|=SESSION_CHANGE_EPIC_ARGS;
                   else if(er<0)diag_emit(DIAG_RUNTIME_FAILED,DIAG_HANDOFF,3);
                   if(changes)*changes=saved;}}
     else if(hr==2)diag_emit(DIAG_RUNTIME_STAGE,DIAG_HANDOFF,HANDOFF_DIAG_BLOCKED);
     else if(hr<0)diag_emit(DIAG_RUNTIME_FAILED,DIAG_HANDOFF,0);}
    pthread_mutex_unlock(&game_lock);
    errno=error;return rc;
}

/* 1.4.5 memory fix offer (docs/GAME_PROFILES.md "Poprawka pamięci po awarii"): after a session that ended within
 * SESSION_MEMFIX_WINDOW_S of its start with Wine 1260's refusal in its log tail, the result screen asks once whether the game's
 * profile should get PW_PS5_HIGH_RESERVE_SHIFT=1 + PW_PS5_VIRTUAL_LIMIT=1 (Wine 1266). Not when the player answered before,
 * the runtime is older than SESSION_MEMFIX_RUNTIME, or the shift was already named (the profile's env, a built-in rule). */
static int memfix_named(uint32_t appid)
{
    static const char shift[]="PW_PS5_HIGH_RESERVE_SHIFT=";
    GameProfile *p=memory_calloc(1,sizeof(*p));int named=0;
    if(p&&profile_load(appid,p)>=0) for(unsigned i=0;i<p->runtime.env_count&&i<GAME_PROFILE_ENV;++i) named|=!strncmp(p->runtime.env[i],shift,sizeof(shift)-1);
    if(p){memset(p,0,sizeof(*p));memory_free(p);}
    /* What the session ran with: a rule's line in the runtime's .profile (Epic: its words are wiped with the buffer). */
    char path[PATH],*text=NULL;size_t size=0;
    if(!named&&!app_paths_build(APP_PATH_PW_PROFILE,appid,NULL,path,sizeof(path))&&!runtime_read_file(path,LIST_LIMIT,&text,&size)){
        for(size_t at=0;at+sizeof(shift)-1<=size&&!named;++at) named=!memcmp(text+at,shift,sizeof(shift)-1);
        memset(text,0,size);memory_free(text);
    }
    return named;
}
int game_launch_memory_offer(const GameLaunchOps *o,const RuntimeJournal *j,const RuntimeSessionReport *s)
{
    if(!j||!s||!s->found||!game_id_valid(j->appid)||j->state==RUNTIME_STATE_FAILED) return 0;
    pthread_mutex_lock(&game_lock);
    errno=0;int found=session_reason_memfix_log(NULL,s->index),error=errno,offer=0,why=0;
    /* The game's own session as the playtime code takes it (epic_playtime_close): the log's head time (else the hand-off) to the
     * log's last write - not the app's hand-off to its late recovery. */
    uint64_t start=s->report_time?s->report_time:j->started_at,end=0;
    {char logs[PATH],file[PATH],name[32];struct stat st;
     if(found==1&&!app_paths_build(APP_PATH_PW_LOGS,0,NULL,logs,sizeof(logs))&&snprintf(name,sizeof(name),"session-%u.log",s->index)<(int)sizeof(name)&&
        !join(file,sizeof(file),logs,name)&&!stat(file,&st)&&S_ISREG(st.st_mode)&&st.st_mtime>0) end=(uint64_t)st.st_mtime;}
    if(found==1&&!session_reason_memfix_window(start,end)){why=MEMFIX_DIAG_WINDOW;diag_emit(DIAG_RUNTIME_STAGE,DIAG_MEMORY_FIX,why);}
    else if(found==1){
        int answer=0;RuntimeInfo info;memset(&info,0,sizeof(info));char buffer[PATH];const char *rt=runtime_dir(o,buffer,sizeof(buffer));
        if(session_reason_memfix_load(j->appid,&answer)!=1) why=MEMFIX_DIAG_ANSWERED;   /* answered, or a damaged record: never asked again */
        else if(!rt||runtime_check(rt,RUNTIME_CHECK_QUICK,&info)!=RUNTIME_STATUS_OK) why=MEMFIX_DIAG_NO_RUNTIME;
        else if(!session_reason_memfix_runtime(info.version)) why=MEMFIX_DIAG_OLD_RUNTIME;
        else if(memfix_named(j->appid)) why=MEMFIX_DIAG_NAMED;
        else{offer=1;why=MEMFIX_DIAG_OFFERED;}
        diag_emit(DIAG_RUNTIME_STAGE,DIAG_MEMORY_FIX,why);
    }else if(found<0&&error!=ENOENT) diag_emit(DIAG_RUNTIME_FAILED,DIAG_MEMORY_FIX,error);
    pthread_mutex_unlock(&game_lock);
    return offer;
}
typedef struct {int rc,error;} MemfixMerge;
static void merge_memfix(GameProfile *q,const void *ctx)
{
    MemfixMerge *m=(MemfixMerge *)ctx;
    static const char *const lines[2]={SESSION_MEMFIX_SHIFT,SESSION_MEMFIX_LIMIT};   /* the shift first: it is the fix */
    for(unsigned k=0;k<2;++k){
        size_t n=(size_t)(strchr(lines[k],'=')-lines[k])+1;int named=0,code=0;
        for(unsigned i=0;i<q->runtime.env_count&&i<GAME_PROFILE_ENV;++i) named|=!strncmp(q->runtime.env[i],lines[k],n);
        if(named) continue;
        if(q->runtime.env_count>=GAME_PROFILE_ENV||game_profile_set_env(q,q->runtime.env_count,lines[k],&code)){if(!k){m->rc=-1;m->error=ENOSPC;}}
    }
}
int game_launch_memory_fix(uint32_t appid,int accept)
{
    if(!game_id_valid(appid)){errno=EINVAL;return -1;}
    pthread_mutex_lock(&game_lock);
    MemfixMerge m={0,0};int rc=0,error=0;
    if(accept){rc=profile_update(appid,merge_memfix,&m,NULL);error=errno;if(!rc&&m.rc){rc=-1;error=m.error;}}
    /* Yes that could not be written (no free env line) keeps no answer: the result screen says why, the next such session asks again. */
    if(!rc&&session_reason_memfix_store(appid,accept?SESSION_MEMFIX_YES:SESSION_MEMFIX_NO)){rc=-1;error=errno;}
    if(rc) diag_emit(DIAG_RUNTIME_FAILED,DIAG_MEMORY_FIX,error);
    else diag_emit(DIAG_RUNTIME_STAGE,DIAG_MEMORY_FIX,accept?MEMFIX_DIAG_YES:MEMFIX_DIAG_NO);
    pthread_mutex_unlock(&game_lock);
    errno=error;return rc;
}

/* ---------- profiles.lst upkeep ---------- */
/* Our steam-<appid>.profile lines of profiles.lst, in order (foreign lines are
 * the merge's business). 0 read (*n, *more = lines beyond capacity), 1 no
 * index, -1 errno. */
static int list_ours(uint32_t *ids,size_t capacity,size_t *n,int *more)
{
    char path[PATH],*text=NULL;size_t size=0;*n=0;*more=0;
    if(app_paths_build(APP_PATH_PW_LIST,0,NULL,path,sizeof(path))) return -1;
    int rc=runtime_read_file(path,LIST_LIMIT,&text,&size);
    if(rc) return rc;
    for(size_t at=0;at<size;) {
        size_t end=at;while(end<size&&text[end]!='\n')++end;
        size_t b=at,e=end;at=end+1;
        while(b<e&&(text[b]==' '||text[b]=='\t'))++b;
        while(e>b&&(text[e-1]==' '||text[e-1]=='\t'||text[e-1]=='\r'))--e;
        /* "<stem>.profile" of any provider (steam-<appid>, epic-<n>). */
        if(e-b<=8||e-b>=64||memcmp(text+e-8,".profile",8)) continue;
        char stem[64];memcpy(stem,text+b,e-8-b);stem[e-8-b]=0;uint32_t id=0;
        if(game_id_parse_stem(stem,&id)!=e-8-b||!id) continue;
        int seen=0;for(size_t k=0;k<*n&&!seen;++k) seen=ids[k]==(uint32_t)id;
        if(seen) continue;
        if(*n<capacity) ids[(*n)++]=(uint32_t)id; else *more=1;
    }
    memory_free(text);
    return 0;
}
/* Rewrite our lines as keep[0..n) (caps of the installed runtime; 0 when it
 * cannot be read, i.e. the 32-entry limit). need_runtime: an unreadable
 * runtime leaves the list alone (1) instead of cutting it to 32 entries. */
static int list_write(const GameLaunchOps *o,const uint32_t *keep,size_t n,int need_runtime)
{
    RuntimeInfo info;memset(&info,0,sizeof(info));char buffer[PATH];const char *rt=runtime_dir(o,buffer,sizeof(buffer));
    int ok=rt&&runtime_check(rt,RUNTIME_CHECK_QUICK,&info)==RUNTIME_STATUS_OK;
    if(!ok&&need_runtime) return 1;
    RuntimeListReport lr;
    return runtime_profiles_sync(n?keep:NULL,n,ok?info.capabilities:0,&lr);
}
/* Drop our line of appid from profiles.lst (other steam-* lines are kept when their profile exists). */
static void list_drop(const GameLaunchOps *o,uint32_t appid)
{
    uint32_t ids[GAME_LAUNCH_LIST_MAX],keep[GAME_LAUNCH_LIST_MAX];size_t n=0,k=0;int more=0,listed=0;
    if(list_ours(ids,GAME_LAUNCH_LIST_MAX,&n,&more)) return;
    for(size_t i=0;i<n;++i){if(ids[i]==appid){listed=1;continue;}if(profile_exists(ids[i])) keep[k++]=ids[i];}
    if(listed&&list_write(o,keep,k,0)<0) diag_emit(DIAG_RUNTIME_FAILED,DIAG_RELEASE_FAILED,errno);
}
int game_launch_profiles_cleanup(const GameLaunchOps *o,unsigned *dropped)
{
    if(dropped) *dropped=0;
    if(app_paths_root_kind()!=APP_ROOT_DATA) return 1;
    uint32_t *ids=memory_calloc(3u*GAME_LAUNCH_LIST_MAX,sizeof(uint32_t));
    if(!ids) return -1;
    uint32_t *keep=ids+GAME_LAUNCH_LIST_MAX,*installed=ids+2u*GAME_LAUNCH_LIST_MAX;
    pthread_mutex_lock(&game_lock);
    size_t n=0,k=0;int more=0,rc=list_ours(ids,GAME_LAUNCH_LIST_MAX,&n,&more),error=errno;
    /* Epic profiles left with an exchange code (the app did not see the session end): rewritten without it. */
    for(size_t i=0;!rc&&i<n;++i) if(GAME_ID_PROVIDER(ids[i])==PROVIDER_EPIC&&epic_scrub(ids[i])) diag_emit(DIAG_RUNTIME_FAILED,DIAG_EPIC_ARGS,errno);
    if(epic_scrub_logs()) diag_emit(DIAG_RUNTIME_FAILED,DIAG_EPIC_ARGS,errno);   /* also logs of sessions the app did not see end */
    unsigned count=0;int known=o&&o->installed;
    if(known){count=o->installed(o->context,installed,GAME_LAUNCH_LIST_MAX);if(count>GAME_LAUNCH_LIST_MAX)count=GAME_LAUNCH_LIST_MAX;}
    if(rc==1) rc=0;           /* no index yet: nothing to clean */
    else if(!rc&&!more) {     /* (more of our lines than we track: left alone) */
        /* Stale: the .profile is gone (uninstalled while the runtime list was not
         * rewritten) or the game is no longer in the install table. Games on a
         * drive that is not plugged in drop out too; their next launch puts them
         * back first. A full table (count == capacity) never removes by absence. */
        int complete=known&&count<GAME_LAUNCH_LIST_MAX;
        for(size_t i=0;i<n;++i) {
            int present=!complete;
            for(unsigned j=0;j<count&&!present;++j) present=installed[j]==ids[i];
            if(present&&profile_exists(ids[i])) keep[k++]=ids[i];
        }
        if(k!=n) {
            rc=list_write(o,keep,k,1);error=errno;
            if(!rc){diag_emit(DIAG_RUNTIME_STAGE,DIAG_LIST_CLEANED,(int)(n-k));if(dropped)*dropped=(unsigned)(n-k);}
            else if(rc<0) diag_emit(DIAG_RUNTIME_FAILED,DIAG_LIST_CLEANED,error);
            else rc=0;   /* runtime unreadable: list left as it is */
        }
    }
    pthread_mutex_unlock(&game_lock);
    memory_free(ids);
    errno=error;return rc<0?-1:0;
}

/* ---------- release hook (download thread) ---------- */
/* The SteamStub-free copy is gone: no copy, DRM back to "SteamStub". */
static void merge_release(GameProfile *p,const void *ctx)
{
    (void)ctx;
    p->unwrapped[0]=0;
    if(p->drm==GAME_DRM_STEAMSTUB_UNWRAPPED) p->drm=GAME_DRM_STEAMSTUB;
    if(p->detected.drm==GAME_DRM_STEAMSTUB_UNWRAPPED) p->detected.drm=GAME_DRM_STEAMSTUB;
}
#if PS5PCGL_STEAM_ONLINE
/* The caller holds game_lock. Recovery must succeed before scanning or submitting a handoff. */
int game_online_originals(uint32_t app,const char *game)
{
    GameProfile *p=memory_calloc(1,sizeof(*p));if(!p)return SO_LIMIT;
    int rc=profile_load(app,p)<0?SO_IO:0;
    char path[PATH],orig[PATH+16],side[PATH];struct stat st;
    if(!rc&&p->unwrapped[0]&&ends_ci(p->unwrapped,".ps5steam.exe")){
        if((steamstub_unwrapped_path(p->executable,side,sizeof(side))||strcmp(side,p->unwrapped))&&
           (!p->detected_valid||steamstub_unwrapped_path(p->detected.executable,side,sizeof(side))||strcmp(side,p->unwrapped)))rc=SO_CONFLICT;
        else if(join(path,sizeof(path),game,p->unwrapped)||(unlink(path)&&errno!=ENOENT))rc=SO_IO;
    }
    const char *exe=p->unwrapped[0]&&!ends_ci(p->unwrapped,".ps5steam.exe")?p->unwrapped:p->executable;
    if(!rc&&exe[0]){
        if(join(path,sizeof(path),game,exe)||snprintf(orig,sizeof(orig),"%s" UNWRAP_ORIG,path)>=(int)sizeof(orig))rc=SO_LIMIT;
        else if(!lstat(orig,&st)){
            if(!S_ISREG(st.st_mode)||rename(orig,path))rc=SO_IO;
        }else if(errno!=ENOENT||exe==p->unwrapped)rc=SO_IO;
    }
    if(!rc&&p->unwrapped[0]&&profile_update(app,merge_release,NULL,NULL))rc=SO_IO;
    memory_free(p);
    SteamworksResult sr;
    if(!rc&&steamworks_restore(game,NULL,&sr))rc=SO_CONFLICT;
    return rc;
}
/* A cancelled preflight or Workshop task may still be unwinding after the
 * screen closed. Do not start a client swap until it has actually finished. */
int game_online_exclusive(int acquire)
{
    return acquire?pthread_mutex_trylock(&game_lock):pthread_mutex_unlock(&game_lock);
}
void game_online_menu(OnlineTask *t,void *context,OnlineCall call)
{
    pthread_mutex_lock(&game_lock);
    online_menu(t,context,call);
    pthread_mutex_unlock(&game_lock);
}
#endif
/* Remove the SteamStub-free copy named in the profile (licence-bound, rebuilt by the next launch). */
static void drop_copy(uint32_t appid,const char *game_dir)
{
    GameProfile *p=memory_calloc(1,sizeof(*p));
    if(p&&profile_load(appid,p)==0&&p->unwrapped[0]) {
        char path[PATH];
        /* Only our own copy name; the profile is validated, but never trust it for unlink. */
        if(ends_ci(p->unwrapped,".ps5steam.exe")){if(!join(path,sizeof(path),game_dir,p->unwrapped)&&unlink(path)&&errno!=ENOENT)
            diag_emit(DIAG_RUNTIME_FAILED,DIAG_RELEASE_FAILED,errno);}
        else if(!join(path,sizeof(path),game_dir,p->unwrapped)) {
            /* In place (Unity): the original goes back over the SteamStub-free program (updates and verification see Steam's file). */
            char orig[PATH+16];struct stat st;
            if(snprintf(orig,sizeof(orig),"%s" UNWRAP_ORIG,path)<(int)sizeof(orig)&&!lstat(orig,&st)&&S_ISREG(st.st_mode)&&rename(orig,path))
                diag_emit(DIAG_RUNTIME_FAILED,DIAG_RELEASE_FAILED,errno);
        }
        if(profile_update(appid,merge_release,NULL,NULL)) diag_emit(DIAG_RUNTIME_FAILED,DIAG_RELEASE_FAILED,errno);
    }
    if(p){memset(p,0,sizeof(*p));memory_free(p);}
}
/* C39 P0: the real libcef.dll back under its name before verify/update/move/uninstall (the providers' file lists know only
 * libcef.dll: verification would download it again over our proxy, an uninstall would leave the 100-250 MiB
 * libcef_pcgl_real.dll behind). Folders: the install root and those of the profile's and the detected start file (the
 * launch puts the proxy beside the start file); the next launch installs the proxy again. */
static void cef_release(uint32_t appid,const char *game_dir)
{
    GameProfile *p=memory_calloc(1,sizeof(*p));
    const char *exe[3]={"",NULL,NULL};
    if(p&&profile_load(appid,p)==0){exe[1]=p->executable;exe[2]=p->detected_valid?p->detected.executable:NULL;}
    for(unsigned i=0;i<3;++i) {
        char rel[PATH],dir[PATH],real[PATH];struct stat st;
        if(!exe[i]||(i&&!exe[i][0])) continue;
        if(i) folder_of(exe[i],rel,sizeof(rel)); else rel[0]=0;
        if(join(dir,sizeof(dir),game_dir,rel[0]?rel:".")||join(real,sizeof(real),dir,CEF_PROXY_REAL_NAME)||lstat(real,&st)) continue;
        int sync=cef_proxy_sync(dir,0,NULL);
        if(sync<0) diag_emit(DIAG_RUNTIME_FAILED,DIAG_CEF_PROXY,errno); else diag_emit(DIAG_RUNTIME_STAGE,DIAG_CEF_PROXY,sync+10);
    }
    if(p){memset(p,0,sizeof(*p));memory_free(p);}
}
int game_launch_release(void *ctx,uint32_t appid,const char *game_dir,int reason)
{
    const GameLaunchOps *o=ctx;
    if(!appid||!game_dir||!game_dir[0]) return 0;
    pthread_mutex_lock(&game_lock);
    SteamworksResult sr;memset(&sr,0,sizeof(sr));
#if PS5PCGL_STEAM_ONLINE
    if(game_id_steam_appid(appid)&&(reason==RELEASE_UNINSTALL?online_revoke(appid,game_dir):online_forget(appid,game_dir))){
        pthread_mutex_unlock(&game_lock);errno=EIO;return -1;
    }
#endif
    if(game_id_steam_appid(appid)&&(reason==RELEASE_MOVE||reason==RELEASE_UNINSTALL)){
        char prefix[PATH];
        if(app_paths_build(APP_PATH_PW_PREFIX,appid,NULL,prefix,sizeof(prefix))||runtime_prefix_steam_unlink(prefix)){
            pthread_mutex_unlock(&game_lock);return -1;
        }
    }
    int s=steamworks_restore(game_dir,NULL,&sr);
    if(s) diag_emit(DIAG_RUNTIME_FAILED,DIAG_RELEASE_FAILED,s);
    drop_copy(appid,game_dir);
    cef_release(appid,game_dir);
    if(reason==RELEASE_UNINSTALL&&app_paths_root_kind()==APP_ROOT_DATA) {
        SmpClient smp;smp_client_init(&smp,o&&o->net?o->net:local_net_default());
        PsfwdTileReport tile;
        if(game_id_valid(appid)&&psfwd_tile_remove(appid,&smp,&tile)<0) diag_emit(DIAG_RUNTIME_FAILED,DIAG_RELEASE_FAILED,errno);   /* tiles of every provider (2026-12-13) */
        if(GAME_ID_PROVIDER(appid)==PROVIDER_EPIC) (void)epic_scrub(appid);
        char path[PATH];
        if(!app_paths_build(APP_PATH_PW_PROFILE,appid,NULL,path,sizeof(path))&&unlink(path)&&errno!=ENOENT)
            diag_emit(DIAG_RUNTIME_FAILED,DIAG_RELEASE_FAILED,errno);
        list_drop(o,appid);
    }
    diag_emit(DIAG_RUNTIME_STAGE,DIAG_RELEASED,reason>=0&&reason<=1000?reason:0);
    pthread_mutex_unlock(&game_lock);
    return 0;
}

static int purge(const GameLaunchOps *o,uint32_t appid,GameDataResult *r)
{
    if(!game_id_valid(appid)){errno=EINVAL;if(r)memset(r,0,sizeof(*r));return -1;}
    pthread_mutex_lock(&game_lock);   /* never while this game's launch is being prepared */
#if PS5PCGL_STEAM_ONLINE
    if(online_revoke(appid,NULL)){if(r)memset(r,0,sizeof(*r));pthread_mutex_unlock(&game_lock);errno=EIO;return -1;}
#endif
    int rc=game_data_purge(appid,r),error=errno;
    (void)session_reason_memfix_forget(appid);   /* 1.4.5: the profile with the memory fix is gone - its answer goes too */
    {char prefix[PATH];if(!app_paths_build(APP_PATH_PW_PREFIX,appid,NULL,prefix,sizeof(prefix))&&prefix_reset_discard(prefix))
        diag_emit(DIAG_RUNTIME_FAILED,DIAG_WINDOWS_RESET,errno);}   /* a "Reset Windows" that never finished */
    if(app_paths_root_kind()==APP_ROOT_DATA)list_drop(o,appid);   /* its profiles.lst line (the .profile is gone) */
    pthread_mutex_unlock(&game_lock);
    errno=error;return rc;
}
int game_launch_purge(void *ctx,uint32_t appid){return purge(ctx,appid,NULL);}
int game_launch_data_purge(uint32_t appid,GameDataResult *r){return purge(NULL,appid,r);}
void game_launch_forget(void *ctx,uint32_t appid,const char *game_dir)
{
    (void)ctx;
    if(!appid||!game_dir||!game_dir[0]) return;
    pthread_mutex_lock(&game_lock);
    SteamworksResult sr;memset(&sr,0,sizeof(sr));
#if PS5PCGL_STEAM_ONLINE
    if(online_current_handoff(appid)){pthread_mutex_unlock(&game_lock);return;}
    (void)online_forget(appid,game_dir);
#endif
    int s=steamworks_forget(game_dir,&sr);
    if(s) diag_emit(DIAG_RUNTIME_FAILED,DIAG_RELEASE_FAILED,s);
    drop_copy(appid,game_dir);
    diag_emit(DIAG_RUNTIME_STAGE,DIAG_FORGOTTEN,0);
    pthread_mutex_unlock(&game_lock);
}

/* ---------- profile editor (ui-io worker) ---------- */
/* The editor's snapshot can be older than the stored profile (a release or
 * forget hook removed the SteamStub copy meanwhile, a launch saved its
 * detection): under the same lock as those writers only the editor's own
 * fields are merged into the stored record. */
static void merge_edit(GameProfile *p,const void *ctx)
{
    const GameProfile *edit=ctx;
    /* Controls only once the player changed them: otherwise the stored ones (detected default) stay. */
    if(edit->overrides&GAME_OVERRIDE_INPUT) {
        p->input_mode=edit->input_mode;p->preset=edit->preset;p->mouse_stick=edit->mouse_stick;p->deadzone=edit->deadzone;
        p->trigger_deadzone=edit->trigger_deadzone;p->rumble=edit->rumble;
        p->mouse_speed=edit->mouse_speed;memcpy(p->buttons,edit->buttons,sizeof(p->buttons));memcpy(p->stick_keys,edit->stick_keys,sizeof(p->stick_keys));
        p->overrides|=GAME_OVERRIDE_INPUT;
    }
    /* "Automatycznie" in the editor: the controls go back to the game's default (detected per game). */
    else if(p->overrides&GAME_OVERRIDE_INPUT) game_profile_reset_overrides(p,GAME_OVERRIDE_INPUT);
    /* Graphics: the editor's choice, or "automatic" = the stored detection (session compatibility untouched). */
    if(edit->overrides&GAME_OVERRIDE_GRAPHICS){p->graphics=edit->graphics;p->overrides|=GAME_OVERRIDE_GRAPHICS;}
    else{p->overrides&=~(uint32_t)GAME_OVERRIDE_GRAPHICS;p->graphics=p->detected_valid?p->detected.graphics:GAME_GRAPHICS_AUTO;}
    p->ddraw=edit->ddraw;p->cloud_off=edit->cloud_off;p->cloud_on=edit->cloud_on;p->steam_mode=edit->steam_mode;p->wine_debug=edit->wine_debug;
    memcpy(p->wine_channels,edit->wine_channels,sizeof(p->wine_channels));
    /* Runtime .5 pad extras (record version 9): not control choices, the editor's values always. */
    p->trigger_rumble=edit->trigger_rumble;p->trigger_resistance=edit->trigger_resistance;p->light_bar=edit->light_bar;
    p->input_switch=edit->input_switch;p->switch_preset=edit->switch_preset;
    p->language=edit->language;
    /* "Opcje runtime" of record versions 12-14 (runtime .19, .23): the editor's values always (PS5 2026-11-17: they were left
     * out, "Procesy pomocnicze" fell back to "Nie" after every save). */
    p->pad_switch=edit->pad_switch;p->windows_language=edit->windows_language;
    p->players=edit->players;p->audio=edit->audio;p->refresh=edit->refresh;p->overlay=edit->overlay;p->guard=edit->guard;
    p->no_frame=edit->no_frame;p->children=edit->children;p->dxvk=edit->dxvk;
    p->d3dx=edit->d3dx;p->fps_limit=edit->fps_limit;   /* record version 15 (1.2.8: was left out, reverting after a save); the sidecar (runtime .37) */
    p->sud=edit->sud;p->cpu_cores=edit->cpu_cores;   /* 1.4.5: "<stem>.d.bin" (docs/DENUVO.md) */
    /* "Profil gry": executable, arguments and working directory (with or without the player's override bit:
     * "automatic" values are refreshed from the stored detection below) and the runtime options. */
    const uint32_t launch=GAME_OVERRIDE_EXECUTABLE|GAME_OVERRIDE_ARGUMENTS|GAME_OVERRIDE_WORKING_DIR;
    p->overrides=(p->overrides&~launch)|(edit->overrides&launch);
    memcpy(p->executable,edit->executable,sizeof(p->executable));p->arch=edit->arch;
    p->executable_picked=edit->executable_picked;
    memcpy(p->arguments,edit->arguments,sizeof(p->arguments));memcpy(p->working_dir,edit->working_dir,sizeof(p->working_dir));
    p->runtime=edit->runtime;
    game_profile_reset_overrides(p,0);
}
int game_launch_profile_edit(const GameProfile *edit)
{
    if(!edit||game_profile_validate(edit)){errno=EINVAL;return -1;}
    pthread_mutex_lock(&game_lock);
    int rc=profile_update(edit->appid,merge_edit,edit,NULL),error=errno;
    pthread_mutex_unlock(&game_lock);
    errno=error;return rc;
}
/* ---------- "Profil gry" pickers (ui-io worker) ---------- */
static unsigned depth_of(const char *p){unsigned d=0;for(;*p;++p)d+=*p=='/';return d;}
static int role_rank(int role){return role==PE_ROLE_GAME?0:role==PE_ROLE_LAUNCHER?1:role==PE_ROLE_TOOL?3:2;}
static int ci_compare(const char *a,const char *b)
{
    for(;*a&&*b;++a,++b){int x=*a>='A'&&*a<='Z'?*a|32:*a,y=*b>='A'&&*b<='Z'?*b|32:*b;if(x!=y)return x-y;}
    return (unsigned char)*a-(unsigned char)*b;
}
static int file_before(const GameLaunchFile *a,const GameLaunchFile *b)
{
    int ra=role_rank(a->role),rb=role_rank(b->role);if(ra!=rb)return ra<rb;
    unsigned da=depth_of(a->path),db=depth_of(b->path);if(da!=db)return da<db;
    if(a->size!=b->size)return a->size>b->size;
    return ci_compare(a->path,b->path)<0;
}
/* Folder of a normalised path ("" for a file at the root). */
static void folder_of(const char *path,char *out,size_t capacity)
{
    const char *slash=strrchr(path,'/');size_t n=slash?(size_t)(slash-path):0;
    if(n>=capacity)n=0;memcpy(out,path,n);out[n]=0;
}
static void add_dir(GameLaunchFiles *o,const char *dir)
{
    for(unsigned i=0;i<o->dir_count;++i)if(!strcmp(o->dirs[i],dir))return;
    ++o->dirs_total;
    if(o->dir_count<GAME_LAUNCH_PICK_MAX&&strlen(dir)<GAME_PROFILE_PATH)strcpy(o->dirs[o->dir_count++],dir);
}
enum {FOLDER_SCRATCH=512};
typedef struct {GameLaunchFiles *out;char (*seen)[GAME_PROFILE_PATH];unsigned seen_count;} Folders;
static void folder_one(void *ctx,const char *name,uint64_t size,int directory)
{
    Folders *c=ctx;GameLaunchFiles *out=c->out;char norm[GAME_PROFILE_PATH],dir[GAME_PROFILE_PATH];(void)size;
    if(pe_normalize_path(name,norm,sizeof(norm))) return;
    if(directory) memcpy(dir,norm,sizeof(dir)); else folder_of(norm,dir,sizeof(dir));
    int known=!dir[0];
    for(unsigned k=0;k<out->dir_count&&!known;++k)known=!strcmp(out->dirs[k],dir);
    for(unsigned k=0;k<c->seen_count&&!known;++k)known=!strcmp(c->seen[k],dir);
    if(known) return;
    ++out->dirs_total;
    if(c->seen_count<FOLDER_SCRATCH) strcpy(c->seen[c->seen_count++],dir);
}
static int list_locked(const GameLaunchOps *o,uint32_t appid,Work *w,GameLaunchFiles *out)
{
    int where=o->locate?o->locate(o->context,appid,w->game,sizeof(w->game)):1;
    if(where) return 1;
    if(GAME_ID_PROVIDER(appid)==PROVIDER_LOCAL){if(!o->local_info) return 1;memset(&w->record,0,sizeof(w->record));w->record.appid=appid;}   /* the folder itself */
    else if(install_record_load(w->game,&w->record)||w->record.appid!=appid) return 1;
    unsigned files=0;int steam_api=0;
    if(collect_files(w,&files,&steam_api)) return -1;
    /* .exe files: normalised, ranked; the first GAME_LAUNCH_PICK_MAX kept (insertion into a sorted list). */
    for(unsigned i=0;i<files;++i) {
        GameLaunchFile f;memset(&f,0,sizeof(f));
        if(pe_normalize_path(w->files[i].path,f.path,sizeof(f.path))||(!ends_ci(f.path,".exe")&&
           !(GAME_ID_PROVIDER(appid)==PROVIDER_LOCAL&&local_batch_name(f.path)))) continue;
        f.size=w->files[i].size;f.role=(uint8_t)pe_classify_path(f.path);
        int dup=0;for(unsigned k=0;k<out->file_count;++k)dup|=!strcmp(out->files[k].path,f.path);
        if(dup) continue;
        ++out->files_total;
        unsigned at=out->file_count;
        while(at&&file_before(&f,&out->files[at-1]))--at;
        if(at>=GAME_LAUNCH_PICK_MAX) continue;
        unsigned last=out->file_count<GAME_LAUNCH_PICK_MAX?out->file_count:GAME_LAUNCH_PICK_MAX-1;
        memmove(&out->files[at+1],&out->files[at],sizeof(out->files[0])*(last-at));
        out->files[at]=f;if(out->file_count<GAME_LAUNCH_PICK_MAX)++out->file_count;
    }
    /* Architecture from each listed file's own header (headers only, no import walk needed). */
    for(unsigned i=0;i<out->file_count;++i) {
        PeReader reader;
        if(join(w->source,sizeof(w->source),w->game,out->files[i].path)||pe_reader_file(&reader,w->source)) continue;
        if(!pe_parse(&reader,&w->image)&&!w->image.is_dll) out->files[i].arch=(uint8_t)w->image.arch;
        pe_reader_close(&reader);
    }
    /* Folders: the game folder, those of the .exe files (rank order), then every other folder of the
     * manifests, shallow first. */
    add_dir(out,"");
    for(unsigned i=0;i<out->file_count;++i){char d[GAME_PROFILE_PATH];folder_of(out->files[i].path,d,sizeof(d));add_dir(out,d);}
    char (*seen)[GAME_PROFILE_PATH]=memory_calloc(FOLDER_SCRATCH,GAME_PROFILE_PATH);
    if(!seen) return -1;
    Folders fc={out,seen,0};
    (void)each_file(w,folder_one,&fc);   /* a manifest that cannot be read ends the folder list there */
    unsigned seen_count=fc.seen_count;
    for(unsigned depth=0;depth<64&&out->dir_count<GAME_LAUNCH_PICK_MAX;++depth)
        for(unsigned k=0;k<seen_count&&out->dir_count<GAME_LAUNCH_PICK_MAX;++k)
            if(depth_of(seen[k])==depth) strcpy(out->dirs[out->dir_count++],seen[k]);
    memory_free(seen);
    return 0;
}
int game_launch_list_files(const GameLaunchOps *ops,uint32_t appid,GameLaunchFiles *out)
{
    if(!ops||!appid||!out){errno=EINVAL;return -1;}
    memset(out,0,sizeof(*out));
    Work *w=memory_calloc(1,sizeof(*w));
    if(!w){errno=ENOMEM;return -1;}
    pthread_mutex_lock(&game_lock);
    int rc=list_locked(ops,appid,w,out),error=errno;
    pthread_mutex_unlock(&game_lock);
    memory_free(w);
    if(rc) memset(out,0,sizeof(*out));
    errno=error;return rc;
}

/* ---------- "Język gry" for the UI and the download manager ---------- */
unsigned game_launch_language_choice(void *ctx,uint32_t appid)
{
    (void)ctx;if(!appid) return 0;
    GameProfile *p=memory_calloc(1,sizeof(*p));if(!p) return 0;
    unsigned c=profile_load(appid,p)==0?p->language:0;
    memory_free(p);return c<GAME_LANGUAGE_CHOICES?c:0;
}
int game_launch_languages(const GameLaunchOps *o,uint32_t appid,int network,GameLanguageInfo *out)
{
    if(!out){errno=EINVAL;return -1;}
    memset(out,0,sizeof(*out));
    if(!o||!appid){errno=EINVAL;return -1;}
    GameProfile *p=memory_calloc(1,sizeof(*p));char *game=memory_alloc(STORAGE_PATH_MAX);
    SteamAppInstallInfo *info=memory_alloc(sizeof(*info));uint8_t *owned=memory_alloc(STEAM_APPINFO_DEPOTS);
    int rc=-1,error=ENOMEM;
    if(!p||!game||!info||!owned) goto done;
    if(profile_load(appid,p)<0){error=errno;goto done;}
    out->choice=p->language<GAME_LANGUAGE_CHOICES?p->language:0;
    const char *wanted=profile_wanted(o,p);
    uint32_t mask=0,src=0;
    if(game_id_steam_appid(appid)) {
        /* Stored list of the last online start, else the language depots of the public launch data cache. */
        info->branch[0]=0;
        pthread_mutex_lock(&game_lock);
        if(o->locate&&!o->locate(o->context,appid,game,STORAGE_PATH_MAX)) {
            if(languages_load(game,&mask,&src)&&!appinfo_cache_load(game,appid,info,owned)) {
                mask=steamworks_languages_of_depots(info)&LANGUAGES_ALL;src=mask?GAME_LANGUAGES_DEPOTS:0u;
            }
        }
        pthread_mutex_unlock(&game_lock);
        uint32_t list=0;
        if(!(src&GAME_LANGUAGES_APPINFO)&&network&&o->app_languages&&!o->app_languages(o->context,appid,&list,NULL)&&(list&=LANGUAGES_ALL)){mask|=list;src|=GAME_LANGUAGES_APPINFO;}
    }
    int reason=0;const char *l=steamworks_language_effective(wanted,mask,&reason);
    out->supported=mask;out->source=(uint8_t)src;out->reason=(uint8_t)reason;
    copy_utf8(out->wanted,sizeof(out->wanted),steamworks_language_resolve(wanted));copy_utf8(out->effective,sizeof(out->effective),l);
    (void)steamworks_language_note(wanted,l,reason,out->note,sizeof(out->note));
    out->choice_count=(uint8_t)steamworks_language_choices(mask,out->choices,GAME_LANGUAGE_CHOICES);
    if(out->choice) {
        int seen=0;for(unsigned i=0;i<out->choice_count;++i) seen|=out->choices[i]==out->choice;
        if(!seen&&out->choice_count<GAME_LANGUAGE_CHOICES) out->choices[out->choice_count++]=out->choice;   /* the player's own choice */
    }
    rc=0;error=0;
done:
    if(info) memset(info,0,sizeof(*info));
    memory_free(p);memory_free(game);memory_free(info);memory_free(owned);
    if(rc) memset(out,0,sizeof(*out));
    errno=error;return rc;
}

/* A damaged or newer-version profile blocks every launch of the game: removed
 * on the player's request, the next load starts from the defaults. */
int game_launch_profile_reset(uint32_t appid)
{
    if(!appid){errno=EINVAL;return -1;}
    PrivateStore s;
    pthread_mutex_lock(&game_lock);
    int rc=profile_store(&s),error=errno;
    if(!rc){rc=game_profile_remove(&s,appid);error=errno;private_store_close(&s);}
    if(!rc) (void)session_reason_memfix_forget(appid);   /* 1.4.5: the default profile may be asked about the memory fix again */
    pthread_mutex_unlock(&game_lock);
    errno=error;return rc?-1:0;
}

/* ---------- Home tile ---------- */
int game_launch_tile(const GameLaunchOps *o,uint32_t appid,const char *name,const uint32_t *cover,unsigned width,unsigned height,
                     PsfwdTileReport *report)
{
    PsfwdTileReport local;PsfwdTileReport *r=report?report:&local;
    memset(r,0,sizeof(*r));r->smp_state=-1;
    if(!appid||(cover&&(!width||!height))){errno=EINVAL;return -1;}
    if(app_paths_root_kind()!=APP_ROOT_DATA){errno=EACCES;return -1;}
    PsfwdTileSpec spec;memset(&spec,0,sizeof(spec));
    spec.appid=appid;copy_utf8(spec.name,sizeof(spec.name),name&&name[0]?name:"");
    if(!spec.name[0]) snprintf(spec.name,sizeof(spec.name),"Steam %u",(unsigned)appid);
    spec.cover=cover;spec.cover_width=cover?width:0;spec.cover_height=cover?height:0;
    SmpClient smp;smp_client_init(&smp,o&&o->net?o->net:local_net_default());
    pthread_mutex_lock(&game_lock);
    int rc=psfwd_tile_install(&spec,o?o->tile_template:NULL,&smp,r),error=errno;
    pthread_mutex_unlock(&game_lock);
    if(rc){errno=error;return -1;}
    diag_emit(DIAG_RUNTIME_STAGE,DIAG_TILE,r->smp_state>=0?r->smp_state:0);
    return r->smp_state==SMP_STAGE_REGISTERED?0:1;
}
