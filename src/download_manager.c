/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(install): Persistent download queue, download thread, chunk pipeline and Steam Cloud hooks | Trwała kolejka pobierania, wątek pobierania, potok fragmentów i haki Steam Cloud
 * Download manager: persistent queue, download thread, chunk fetchers,
 * network-worker CM calls, Steam Cloud hooks. Design: docs/DOWNLOADS.md.
 * Threads: UI (non-blocking API, copy under dm->lock), download thread (one
 * job at a time, all disk IO, queue persistence), a chunk pipeline per depot
 * session (up to 8 fetchers with one CDN connection each, up to 4 processors
 * decrypting/decompressing/hashing; only the download thread writes into the
 * install session), the network worker (CM requests
 * through network_native_call, Cloud sync, size queries). Lock order:
 * dm->lock -> network client lock (network_native_submit/poll may be called
 * with dm->lock held); code running on the network worker takes dm->lock
 * only while holding nothing else. Pool locks are leaves. */
#include "download_manager.h"
#include "diagnostics.h"
#include "game_data.h"
#include "game_id.h"
#include "i18n.h"
#include "install_store.h"
#include "local_manage.h"
#include "epic_cloud.h"
#include "epic_install.h"
#include "epic_launch.h"
#include "epic_library.h"
#include "gog_cdn.h"
#include "gog_cloud.h"
#include "gog_install.h"
#include "gog_launch.h"
#include "gog_library.h"
#include "memory_budget.h"
#include "net_platform.h"
#include "private_store.h"
#include "steam_cdn.h"
#include "steam_depot.h"
#include "steam_transport.h"
#include "steam_vdf.h"
#include "steamworks_layer.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define DL_RETRY_MAX_MS 300000u          /* backoff cap */
#define DL_CODE_TTL_MS (5u*60u*1000u)    /* manifest request codes are refreshed after 5 min */
#define DL_STALL_PASSES 4u               /* passes over a session without one stored chunk */
#define DL_SERVER_FAILS 3u               /* consecutive failures that mark a server down */
#define DL_SERVER_DOWN_MS 60000u
#define DL_IDLE_REFRESH_MS 10000u        /* hot-plug probe while idle */
#define DL_FINISH_ROUNDS 3u
#define DL_PERMANENT_RETRIES 8u          /* CDN/memory retries before an entry fails */
#define DL_FETCH_STACK (512u*1024u)
#define DL_THREAD_STACK (2u*1024u*1024u)
#define DL_MEMORY_RESERVE memory_share(8u*1024u*1024u,1u,14u,40u*1024u*1024u) /* left to the UI/decoder when sizing fetch buffers */
#define DL_RECORD_HEADER 32u
#define DL_RECORD_ENTRY 128u
#define DL_BRANCH_ENTRY (DL_RECORD_ENTRY+STEAM_BRANCH_BYTES)
#define DL_RECORD_MAX (DL_RECORD_HEADER+DOWNLOAD_QUEUE_MAX*DL_BRANCH_ENTRY)
#define DL_LOCK_FILE "downloads.lock"
#define DL_SIZE_SLOTS 8u
#define DL_CHECK_MAX DOWNLOAD_INSTALLED_MAX
_Static_assert(GAME_UPDATES_MAX>=DOWNLOAD_INSTALLED_MAX,"all installed updates fit");
#define DL_UPDATE_FILE "game-updates.bin"
#define DL_UPDATE_CHECKED 4274
#define DL_UPDATE_ESTIMATE_FAILED 4275
#define DL_UPDATE_STORE_FAILED 4276
#define DL_CDN_TESTED 4277
#define DL_CDN_FALLBACK 4278
#define DL_CDN_PROBE_MS 1200u
#define DL_CDN_TEST_MS 12000u
#define DL_CDN_TEST_MANIFEST (8u*1024u*1024u)   /* Test servers without an installed game: manifest limit */
#define DL_CDN_TEST_PREP_MS 20000u   /* Test servers without an installed game: one budget for finding the sample chunk */
#define DL_CDN_STATE_FILE "cdn-speeds.bin"
#define DL_CLOUD_CONNECT_MS 10000u
#define DL_CLOUD_IO_MS 30000u            /* without progress */
#define DL_CLOUD_HEADER_MAX 16384u
#define DL_PUBLISH_MS 250u
#define DL_SAVE_RETRY_MS 5000u          /* a failed queue save is retried after this (no busy loop) */
#define DL_CLOUD_PENDING_LOCK "cloud-pending.lock"
#define DL_CLOUD_PENDING_MAGIC "PS5CLDP1\n"

static unsigned retry_base_ms=5000,cloud_port=443;
#ifdef DOWNLOAD_MANAGER_TEST
static unsigned cdn_test_timeout;
static atomic_uint test_job_alloc_fail,test_pick_delay_ms;static uint64_t test_reserve;
extern void steam_cdn_test_configure(SteamCdn *c,unsigned port,unsigned connect_ms,unsigned header_ms,unsigned body_ms);
void download_manager_test_config(unsigned retry_base,unsigned cdn_timeout_ms,unsigned port){retry_base_ms=retry_base?retry_base:5000;cdn_test_timeout=cdn_timeout_ms;cloud_port=port?port:443;}
/* The next n Job allocations fail; picked entries wait ms before run_job; console reserve of the internal target. */
void download_manager_test_faults(unsigned job_alloc_failures,unsigned pick_delay_ms,uint64_t internal_reserve){
 atomic_store(&test_job_alloc_fail,job_alloc_failures);atomic_store(&test_pick_delay_ms,pick_delay_ms);test_reserve=internal_reserve;}
#endif

/* ------------------------------------------------------------------ texts */
/* Catalogue keys of the codes (any thread); the *_text functions resolve them in the active language (UI thread). */
unsigned download_state_key(int s){
 static const unsigned short t[DL_STATE_COUNT]={I18N_MOD_DOWNLOAD_STATE_QUEUED,I18N_MOD_DOWNLOAD_STATE_RUNNING,I18N_MOD_DOWNLOAD_STATE_PAUSED,I18N_MOD_DOWNLOAD_STATE_WAITING,
  I18N_MOD_DOWNLOAD_STATE_DONE,I18N_MOD_DOWNLOAD_STATE_FAILED,I18N_MOD_DOWNLOAD_STATE_CANCELLED};
 return s>=0&&s<DL_STATE_COUNT?t[s]:I18N_MOD_DOWNLOAD_STATE_UNKNOWN;
}
unsigned download_phase_key(int p){
 static const unsigned short t[DL_PHASE_COUNT]={I18N_KEY_COUNT,I18N_MOD_DOWNLOAD_PHASE_APPINFO,I18N_MOD_DOWNLOAD_PHASE_DEPOTS,I18N_MOD_DOWNLOAD_PHASE_MANIFEST,I18N_MOD_DOWNLOAD_PHASE_PLAN,
  I18N_MOD_DOWNLOAD_PHASE_REUSE,I18N_MOD_DOWNLOAD_PHASE_DOWNLOAD,I18N_MOD_DOWNLOAD_PHASE_COMMIT,I18N_MOD_DOWNLOAD_PHASE_VERIFY,I18N_MOD_DOWNLOAD_PHASE_REMOVE,I18N_MOD_DOWNLOAD_PHASE_MOVE,
  I18N_MOD_DOWNLOAD_PHASE_VALIDATE};
 return p>=0&&p<DL_PHASE_COUNT?t[p]:I18N_KEY_COUNT;
}
unsigned download_op_key(int op){
 static const unsigned short t[DL_OP_COUNT]={I18N_KEY_COUNT,I18N_MOD_DOWNLOAD_OP_INSTALL,I18N_MOD_DOWNLOAD_OP_UPDATE,I18N_MOD_DOWNLOAD_OP_VERIFY,I18N_MOD_DOWNLOAD_OP_UNINSTALL,
  I18N_MOD_DOWNLOAD_OP_MOVE,I18N_MOD_DOWNLOAD_OP_LOCAL_COPY,I18N_MOD_DOWNLOAD_OP_LOCAL_MOVE,I18N_MOD_DOWNLOAD_OP_LOCAL_DELETE,I18N_OFFLINE_INSTALL};
 return op>=0&&op<DL_OP_COUNT?t[op]:I18N_KEY_COUNT;
}
unsigned download_error_key(int e){
 static const unsigned short t[DL_ERR_COUNT]={I18N_KEY_COUNT,I18N_MOD_DOWNLOAD_ERROR_OFFLINE,I18N_MOD_DOWNLOAD_ERROR_NETWORK,I18N_MOD_DOWNLOAD_ERROR_CDN,
  I18N_MOD_DOWNLOAD_ERROR_NOT_OWNED,I18N_MOD_DOWNLOAD_ERROR_NO_DEPOTS,I18N_MOD_DOWNLOAD_ERROR_MANIFEST,I18N_MOD_DOWNLOAD_ERROR_SPACE,
  I18N_MOD_DOWNLOAD_ERROR_STORAGE,I18N_MOD_DOWNLOAD_ERROR_IO,I18N_MOD_DOWNLOAD_ERROR_PLAN,I18N_MOD_DOWNLOAD_ERROR_MEMORY,
  I18N_MOD_DOWNLOAD_ERROR_DAMAGED,I18N_MOD_DOWNLOAD_ERROR_NOT_INSTALLED,I18N_MOD_DOWNLOAD_ERROR_BUSY,I18N_MOD_DOWNLOAD_ERROR_INTERNAL,
  I18N_MOD_DOWNLOAD_ERROR_EXISTS,I18N_OFFLINE_INVALID,I18N_OFFLINE_VERSION,I18N_OFFLINE_CHECKSUM,
  I18N_OFFLINE_ENCRYPTED,I18N_OFFLINE_BZIP2,I18N_OFFLINE_LIMIT,I18N_FAMILY_LOST,I18N_FAMILY_UNKNOWN,
  I18N_OFFLINE_ZIP_INVALID,I18N_OFFLINE_ZIP_SPLIT,I18N_OFFLINE_ZIP_METHOD,I18N_OFFLINE_ZIP_PATH,
  I18N_OFFLINE_ZIP_LIMIT,I18N_OFFLINE_ZIP_CRC,I18N_OFFLINE_ZIP_NOT_GAME,I18N_BRANCH_MISSING};
 return e>=0&&e<DL_ERR_COUNT?t[e]:I18N_MOD_DOWNLOAD_ERROR_UNKNOWN;
}
unsigned download_hint_key(int h){
 static const unsigned short t[DL_HINT_COUNT]={I18N_KEY_COUNT,I18N_MOD_DOWNLOAD_HINT_SIGN_IN,I18N_MOD_DOWNLOAD_HINT_CHECK_NETWORK,
  I18N_MOD_DOWNLOAD_HINT_RETRY_LATER,I18N_MOD_DOWNLOAD_HINT_FREE_SPACE,I18N_MOD_DOWNLOAD_HINT_CONNECT_DRIVE,I18N_MOD_DOWNLOAD_HINT_CHOOSE_TARGET,
  I18N_MOD_DOWNLOAD_HINT_CHECK_LICENSE,I18N_MOD_DOWNLOAD_HINT_VERIFY_FILES,I18N_MOD_DOWNLOAD_HINT_CLOSE_APPS,
  I18N_MOD_DOWNLOAD_HINT_REPORT};
 return h>=0&&h<DL_HINT_COUNT?t[h]:I18N_KEY_COUNT;
}
unsigned download_error_key_for(int e,uint32_t appid){
 if(GAME_ID_PROVIDER(appid)==PROVIDER_GOG){
  if(e==DL_ERR_OFFLINE)return I18N_MOD_DOWNLOAD_ERROR_GOG_OFFLINE;
  if(e==DL_ERR_CDN)return I18N_MOD_DOWNLOAD_ERROR_GOG_CDN;
  if(e==DL_ERR_NOT_OWNED)return I18N_MOD_DOWNLOAD_ERROR_GOG_NOT_OWNED;
  if(e==DL_ERR_NO_DEPOTS)return I18N_MOD_DOWNLOAD_ERROR_GOG_NO_DEPOTS;
 }
 if(GAME_ID_PROVIDER(appid)==PROVIDER_EPIC){
  if(e==DL_ERR_OFFLINE)return I18N_MOD_DOWNLOAD_ERROR_EPIC_OFFLINE;
  if(e==DL_ERR_CDN)return I18N_MOD_DOWNLOAD_ERROR_EPIC_CDN;
  if(e==DL_ERR_NOT_OWNED)return I18N_MOD_DOWNLOAD_ERROR_EPIC_NOT_OWNED;
 }
 return download_error_key(e);
}
unsigned download_hint_key_for(int h,uint32_t appid){
 if(GAME_ID_PROVIDER(appid)==PROVIDER_GOG){
  if(h==DL_HINT_SIGN_IN)return I18N_MOD_DOWNLOAD_HINT_GOG_SIGN_IN;
  if(h==DL_HINT_CHECK_LICENSE)return I18N_MOD_DOWNLOAD_HINT_GOG_CHECK_LICENSE;
 }
 if(GAME_ID_PROVIDER(appid)==PROVIDER_EPIC){
  if(h==DL_HINT_SIGN_IN)return I18N_MOD_DOWNLOAD_HINT_EPIC_SIGN_IN;
  if(h==DL_HINT_CHECK_LICENSE)return I18N_MOD_DOWNLOAD_HINT_EPIC_CHECK_LICENSE;
 }
 return download_hint_key(h);
}
static const char *key_text(unsigned k){return k<I18N_KEY_COUNT?i18n_text(k):"";}
const char *download_state_text(int s){return key_text(download_state_key(s));}
const char *download_phase_text(int p){return key_text(download_phase_key(p));}
const char *download_op_text(int op){return key_text(download_op_key(op));}
const char *download_error_text(int e){return key_text(download_error_key(e));}
const char *download_hint_text(int h){return key_text(download_hint_key(h));}
const char *download_error_text_for(int e,uint32_t appid){return key_text(download_error_key_for(e,appid));}
const char *download_hint_text_for(int h,uint32_t appid){return key_text(download_hint_key_for(h,appid));}
static int hint_for(int e){
 static const unsigned char h[DL_ERR_COUNT]={DL_HINT_NONE,DL_HINT_SIGN_IN,DL_HINT_CHECK_NETWORK,DL_HINT_RETRY_LATER,DL_HINT_CHECK_LICENSE,DL_HINT_NONE,
  DL_HINT_RETRY_LATER,DL_HINT_FREE_SPACE,DL_HINT_CONNECT_DRIVE,DL_HINT_VERIFY_FILES,DL_HINT_CHOOSE_TARGET,DL_HINT_CLOSE_APPS,DL_HINT_VERIFY_FILES,
  DL_HINT_NONE,DL_HINT_RETRY_LATER,DL_HINT_REPORT,DL_HINT_CHOOSE_TARGET,
  [DL_ERR_ACCESS_LOST]=DL_HINT_CHECK_LICENSE,[DL_ERR_ACCESS_UNKNOWN]=DL_HINT_RETRY_LATER};
 return e>=0&&e<DL_ERR_COUNT?h[e]:DL_HINT_REPORT;
}

/* ------------------------------------------------------------------ types */
typedef struct {
 /* persisted */
 uint32_t appid,target_id,dest_id;uint8_t op,state,error,hint,cleanup;uint64_t added_utc;char name[DOWNLOAD_NAME_MAX];
 char branch[STEAM_BRANCH_BYTES];uint8_t branch_confirmed;
 /* runtime */
 uint8_t phase,eta_known,skipped;uint64_t bytes_done,bytes_total,write_done,write_total,phase_done,phase_total;uint32_t files_done,files_total,speed,eta;
 uint64_t retry_at;unsigned attempts;
 OfflineSource installer;
 uint8_t purge;   /* "Usuń grę i dane" (docs/GAME_DATA_CLEANUP.md): the game's data goes after a successful removal; memory only */
} Entry;
typedef struct {uint32_t appid,target_id,state,build_id;uint64_t size;uint8_t update;uint32_t eos;uint8_t steam_path;GameUpdate estimate;uint8_t update_queued,choose_branch;char installed_branch[STEAM_BRANCH_BYTES];} Installed;
typedef struct {uint32_t appid;uint8_t known;uint64_t install,download;} SizeResult;
enum {CLOUD_STAGE_CHECK=1,CLOUD_STAGE_APPLY=2};
typedef struct {
 NetworkNativeCall call;atomic_int cancel;struct DownloadManager *dm;
 int state,phase,stage,resolution,confirm,failure,submitted;uint32_t appid,pending,revision;
 char game_root[STORAGE_PATH_MAX],prefix_root[APP_PATHS_MAX],state_root[APP_PATHS_MAX];
 SteamCloudPlan *plan;SteamCloudSummary summary;SteamCloudOutcome outcome;uint64_t done,total;
 /* Epic Cloud: its own thread per sync (no CM); a conflict keeps the listing for the decision. */
 pthread_t epic_thread;int epic_started;atomic_int epic_running;
 struct EpicCloudListing *epic_listing;EpicCloudDecision epic_decision;char epic_save[APP_PATHS_MAX];
 /* GOG Cloud (gog_cloud.c) runs on the same provider thread; a conflict is decided by running the sync again with the choice. */
 int gog_decision;
} DmCloud;
typedef struct {
 NetworkNativeCall call;struct DownloadManager *dm;uint32_t appid;int busy,rc;
 SteamAppInstallInfo *info;uint8_t owned[STEAM_APPINFO_DEPOTS];uint64_t install,download;
 char branch[STEAM_BRANCH_BYTES];
} DmQuery;
/* L2 (docs/STEAM_INSTALL_L2.md): DLC list query of one installed Steam game (network worker). */
typedef struct {
 NetworkNativeCall call;struct DownloadManager *dm;uint32_t appid;int busy,rc;char game[STORAGE_PATH_MAX];
 SteamAppInstallInfo *info;uint8_t owned[STEAM_APPINFO_DEPOTS];unsigned count;uint8_t steam_path;DownloadDlcEntry entries[DOWNLOAD_DLC_MAX];
 char branch[STEAM_BRANCH_BYTES];
} DmDlc;
#define DL_OPT_REQ_MAX 32u
enum {OPT_DLC=1,OPT_STEAM_PATH=2};
typedef struct {uint32_t appid,dlc;uint8_t kind,value;} OptRequest;
enum {REQ_NONE=0,REQ_PAUSE=1,REQ_CANCEL=2};
typedef struct {uint32_t appid;char name[STEAM_BRANCH_BYTES];uint8_t missing;} BranchChoice;
struct DownloadManager {
 pthread_mutex_t lock;pthread_cond_t cond;pthread_t thread;int thread_started;
 NetworkClient *net,*images;int (*prepare)(void *,uint32_t,const char *,int);void *prepare_ctx;
 void (*forget)(void *,uint32_t,const char *);char last_owner[21];int forget_req;
 int (*purge)(void *,uint32_t);   /* DownloadConfig.purge_game, ctx = prepare_ctx */
 unsigned (*game_language)(void *,uint32_t);   /* "Język gry" override of a game (profile), ctx = prepare_ctx */
 char state_dir[APP_PATHS_MAX];unsigned connections,processors;
 atomic_uint language;                /* steamworks_language_choice index, 0 = console language */
 Entry q[DOWNLOAD_QUEUE_MAX];unsigned count;uint32_t revision;
 int dirty,persist_error,persist_disabled,ready,refresh_req,refreshing_storage,account_ready,job_req;char owner[21];
 char seen_owner[21];   /* signed in (3) or a saved session offline (7): lists pending Cloud uploads, never for network work */
 uint64_t save_after;                 /* no save attempt before this (after a failure) */
 uint32_t check_list[DL_CHECK_MAX];unsigned check_count,check_request,check_considered,check_failed;
 uint32_t check_active;int check_dirty,check_turn;uint64_t updates_save_after;uint8_t check_manual[DL_CHECK_MAX];unsigned cdn_active;uint64_t check_at[CDN_PROVIDER_COUNT];atomic_int check_cancel,cdn_cancel;
 CdnView cdn[CDN_PROVIDER_COUNT];unsigned cdn_request;int cdn_dirty;uint64_t cdn_test_until;uint8_t cdn_test_seen[CDN_HOST_COUNT];

 atomic_int stopping,job_cancel;uint32_t active_appid;int online_reserved;
 Installed installed[DOWNLOAD_INSTALLED_MAX];unsigned installed_count;
 InstallScanEntry scan_view[DOWNLOAD_INSTALLED_MAX];unsigned scan_view_count;uint32_t scan_revision;int scan_ready; /* UI install table (under lock) */
 StorageTargetList targets_view;      /* UI copy (under lock) */
 StorageTargetList targets;           /* download thread only */
 uint64_t last_refresh;
 DmCloud cloud;DmQuery query;SizeResult sizes[DL_SIZE_SLOTS];unsigned size_next;
 /* Durable post-session uploads (docs/STEAM_CLOUD.md "Zapis oczekujący"): AppID + FNV-1a 64 of the
  * account's SteamID text (0 = not known yet), under lock; the file is written by pending_io holders. */
 struct {uint32_t appid;uint64_t account;} pending[DOWNLOAD_CLOUD_PENDING_MAX];unsigned pending_count;int pending_loaded;
 pthread_mutex_t pending_io;
 DownloadEpicOps epic;int epic_ready,epic_last;     /* Epic account (DownloadConfig.epic), signed in (under lock) */
 DownloadLocalOps local;char local_dir[APP_PATHS_MAX];int local_enabled;   /* local games (DownloadConfig.local) */
 OfflineCatalog offline;uint32_t offline_next;int offline_scanning;
 DownloadGogOps gog;int gog_ready;                  /* GOG account (DownloadConfig.gog), signed in (under lock) */
 /* L2: the player's option changes waiting for the download thread (under lock), the DLC query and its last result. */
 OptRequest opt_req[DL_OPT_REQ_MAX];unsigned opt_req_count;
 DmDlc dlcq;DownloadDlcStatus dlc_view;
 BranchChoice choices[DOWNLOAD_INSTALLED_MAX];unsigned choice_count;int retry_choices;
 SteamBranchView branches;uint32_t branch_serial;char branch_owner[21];
};
static void pending_load(DownloadManager *dm);
static void apply_options(DownloadManager *dm);
static int pending_change(DownloadManager *dm,uint32_t appid,uint64_t account,int add);
static uint64_t account_hash(const char *steam_id);

/* ------------------------------------------------------------------ helpers */
static uint64_t now_ms(void){return np_milliseconds();}
static uint64_t now_utc(void){time_t t=time(NULL);return t>0?(uint64_t)t:0;}
static int clampi(uint64_t v){return v>1000000u?1000000:(int)v;}
static uint32_t crc32_bytes(const unsigned char *p,size_t n){
 uint32_t c=0xffffffffu;for(size_t i=0;i<n;++i){c^=p[i];for(int k=0;k<8;++k)c=(c>>1)^(0xedb88320u&(0u-(c&1u)));}return ~c;
}
static void put32(unsigned char *p,uint32_t v){for(int i=0;i<4;++i)p[i]=(unsigned char)(v>>(8*i));}
static void put64(unsigned char *p,uint64_t v){for(int i=0;i<8;++i)p[i]=(unsigned char)(v>>(8*i));}
static uint32_t get32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static uint64_t get64(const unsigned char *p){return (uint64_t)get32(p)|(uint64_t)get32(p+4)<<32;}
static void wipe(void *p,size_t n){volatile unsigned char *v=p;while(n--)*v++=0;}
/* Display name: printable UTF-8 only, cut on a character boundary. */
static void copy_name(char out[DOWNLOAD_NAME_MAX],const char *in){
 size_t n=0;const unsigned char *p=(const unsigned char *)(in?in:"");
 while(*p&&n+1<DOWNLOAD_NAME_MAX){
  unsigned c=*p,len=c<0x80?1:c>=0xc2&&c<=0xdf?2:c>=0xe0&&c<=0xef?3:c>=0xf0&&c<=0xf4?4:0,ok=len!=0;
  for(unsigned k=1;ok&&k<len;++k)if((p[k]&0xc0)!=0x80)ok=0;
  /* Overlong forms, UTF-16 surrogates, code points above U+10FFFF and C1 controls are replaced. */
  if(ok&&((c==0xe0&&p[1]<0xa0)||(c==0xed&&p[1]>=0xa0)||(c==0xf0&&p[1]<0x90)||(c==0xf4&&p[1]>=0x90)||(c==0xc2&&p[1]<0xa0)))ok=0;
  if(!ok){out[n++]='?';++p;continue;}
  if(n+len>=DOWNLOAD_NAME_MAX)break;
  if(len==1&&(c<32||c==127))out[n++]='?';else{memcpy(out+n,p,len);n+=len;}
  p+=len;
 }
 out[n]=0;
}
static void timed_wait(pthread_cond_t *cond,pthread_mutex_t *lock,unsigned ms){
 struct timespec at;clock_gettime(CLOCK_REALTIME,&at);at.tv_sec+=ms/1000;at.tv_nsec+=(long)(ms%1000)*1000000L;
 if(at.tv_nsec>=1000000000L){at.tv_nsec-=1000000000L;++at.tv_sec;}
 pthread_cond_timedwait(cond,lock,&at);
}
static int finished(const Entry *e){return e->state==DL_STATE_DONE||e->state==DL_STATE_FAILED||e->state==DL_STATE_CANCELLED;}
static Entry *find_open_locked(DownloadManager *dm,uint32_t appid){
 for(unsigned i=0;i<dm->count;++i)if(dm->q[i].appid==appid&&!finished(&dm->q[i]))return &dm->q[i];
 return NULL;
}
/* The install of a game: the first INSTALLED one in scan order (internal drive first; install_scan already dropped copies on
 * unverified drives that duplicate a verified one), else the first record - the same rule as the UI (ui_bridge installed_find). */
static const Installed *installed_locked(const DownloadManager *dm,uint32_t appid){
 const Installed *best=NULL;
 for(unsigned i=0;i<dm->installed_count;++i)if(dm->installed[i].appid==appid){if(dm->installed[i].state==INSTALL_INSTALLED)return &dm->installed[i];if(!best)best=&dm->installed[i];}
 return best;
}
static void changed_locked(DownloadManager *dm){++dm->revision;pthread_cond_broadcast(&dm->cond);}
/* Depot language: the player's choice, else the console language (static strings, any thread). */
static const char *dm_language(DownloadManager *dm){return steamworks_language_resolve(steamworks_language_choice(atomic_load(&dm->language)));}
/* Depot language of one game: its profile override, else the language above, then the game's language depots decide
 * (a language the game lacks: English, else its first language; steamworks_language_effective). Worker threads only. */
static const char *dm_game_language(DownloadManager *dm,uint32_t appid,const SteamAppInstallInfo *info){
 unsigned choice=dm->game_language?dm->game_language(dm->prepare_ctx,appid):0;
 const char *wanted=choice&&choice<STEAMWORKS_LANGUAGE_CHOICES?steamworks_language_choice(choice):dm_language(dm);
 int reason=0;const char *l=steamworks_language_effective(wanted,info?steamworks_languages_of_depots(info):0,&reason);
 if(reason==STEAMWORKS_LANGUAGE_ENGLISH||reason==STEAMWORKS_LANGUAGE_FIRST)diag_emit(DIAG_DEPOT_STAGE,4235,reason);   /* codes only */
 return l;
}
static void diag_state(const Entry *e){diag_emit(DIAG_DOWNLOAD_STATE,(int)e->op*100+(int)e->state,(int)e->error);}
static int needs_account(int op){return op==DL_OP_INSTALL||op==DL_OP_UPDATE;}

/* ------------------------------------------------------------------ persistence
 * downloads.bin: 32-byte header "PS5DLQ1\0", u32 version @8, u32 header size
 * @12, u32 entry size @16, u32 count @20, u32 CRC-32 of the entries @24, u32
 * CRC-32 of bytes 0..27 @28; then count x 128-byte entries: u32 appid @0, u8 op
 * @4, u8 state @5, u8 error @6, u8 hint @7, u32 target @8, u32 dest @12, u64
 * added UTC @16, u8 cleanup @24, 7 zero bytes @25, name[96] @32 (NUL padded).
 * Version 2 appends a 65-byte branch to each entry. Keep writing v1 for public-only queues.
 * No account data, keys or paths. */
static int local_op(int op){return op==DL_OP_LOCAL_COPY||op==DL_OP_LOCAL_MOVE||op==DL_OP_LOCAL_DELETE||op==DL_OP_OFFLINE_INSTALL;}
static size_t encode_queue(const Entry *q,unsigned all,unsigned char *out){
 unsigned stride=DL_RECORD_ENTRY;
 for(unsigned i=0;i<all;++i)if(q[i].branch[0])stride=DL_BRANCH_ENTRY;
 unsigned count=0;for(unsigned i=0;i<all;++i)count+=!local_op(q[i].op);   /* local jobs are never persisted (docs/LOCAL_GAMES.md section 11) */
 memset(out,0,DL_RECORD_HEADER+(size_t)count*stride);
 for(unsigned i=0,k=0;i<all;++i){
  if(local_op(q[i].op))continue;
  unsigned char *p=out+DL_RECORD_HEADER+(size_t)(k++)*stride;const Entry *e=&q[i];
  uint8_t state=e->state==DL_STATE_RUNNING||e->state==DL_STATE_WAITING?DL_STATE_QUEUED:e->state;
  put32(p,e->appid);p[4]=e->op;p[5]=state;p[6]=e->error;p[7]=e->hint;put32(p+8,e->target_id);put32(p+12,e->dest_id);put64(p+16,e->added_utc);p[24]=e->cleanup?1:0;p[25]=e->branch_confirmed;
  if(stride==DL_BRANCH_ENTRY)memcpy(p+DL_RECORD_ENTRY,e->branch,strlen(e->branch));
  memcpy(p+32,e->name,strnlen(e->name,DOWNLOAD_NAME_MAX-1));
 }
 memcpy(out,"PS5DLQ1",8);put32(out+8,stride==DL_RECORD_ENTRY?1:DOWNLOAD_STATE_VERSION);put32(out+12,DL_RECORD_HEADER);put32(out+16,stride);put32(out+20,count);
 put32(out+24,crc32_bytes(out+DL_RECORD_HEADER,(size_t)count*stride));put32(out+28,crc32_bytes(out,28));
 return DL_RECORD_HEADER+(size_t)count*stride;
}
/* 0 ok, -1 errno (EBADMSG corrupt, ENOTSUP newer version). */
static int decode_queue(const unsigned char *in,size_t size,Entry *q,unsigned *count){
 *count=0;
 if(size<DL_RECORD_HEADER||memcmp(in,"PS5DLQ1",8)){errno=EBADMSG;return -1;}
 if(get32(in+8)>DOWNLOAD_STATE_VERSION){errno=ENOTSUP;return -1;}
 uint32_t n=get32(in+20),stride=get32(in+8)==1?DL_RECORD_ENTRY:DL_BRANCH_ENTRY;
 if(!get32(in+8)||get32(in+12)!=DL_RECORD_HEADER||get32(in+16)!=stride||n>DOWNLOAD_QUEUE_MAX||
    size!=DL_RECORD_HEADER+(size_t)n*stride||get32(in+28)!=crc32_bytes(in,28)||
    get32(in+24)!=crc32_bytes(in+DL_RECORD_HEADER,(size_t)n*stride)){errno=EBADMSG;return -1;}
 unsigned kept=0;
 for(uint32_t i=0;i<n;++i){
  const unsigned char *p=in+DL_RECORD_HEADER+(size_t)i*stride;Entry e;memset(&e,0,sizeof(e));
  e.appid=get32(p);e.op=p[4];e.state=p[5];e.error=p[6];e.hint=p[7];e.target_id=get32(p+8);e.dest_id=get32(p+12);e.added_utc=get64(p+16);e.cleanup=p[24];e.branch_confirmed=p[25]==1&&e.op==DL_OP_UPDATE;
  if(!e.appid||e.op<DL_OP_INSTALL||e.op>DL_OP_MOVE||e.state>=DL_STATE_COUNT||e.error>=DL_ERR_COUNT||e.hint>=DL_HINT_COUNT||e.cleanup>1){errno=EBADMSG;return -1;}
  if(stride==DL_BRANCH_ENTRY&&p[DL_RECORD_ENTRY]){
   const char *name=(const char *)p+DL_RECORD_ENTRY;
   if(!game_id_steam_appid(e.appid)||!steam_branch_valid(name)||!strcasecmp(name,"public")){errno=EBADMSG;return -1;}
   strcpy(e.branch,name);}
  char raw[DOWNLOAD_NAME_MAX];memcpy(raw,p+32,DOWNLOAD_NAME_MAX);raw[DOWNLOAD_NAME_MAX-1]=0;copy_name(e.name,raw);
  if(e.state==DL_STATE_RUNNING||e.state==DL_STATE_WAITING)e.state=DL_STATE_QUEUED;
  int dup=0;for(unsigned k=0;k<kept;++k)if(q[k].appid==e.appid&&!finished(&q[k])&&!finished(&e))dup=1;
  if(!dup)q[kept++]=e;
 }
 *count=kept;return 0;
}
static int store_open(DownloadManager *dm,PrivateStore *store){return private_store_open(store,dm->state_dir,DL_LOCK_FILE);}
/* Private sidecar for Steam AppIDs, including games without a launch profile or install folder.
 * Only non-public choices occupy slots. Only the download thread writes. A corrupt file is
 * never interpreted as permission to install public over a beta. */
#define BRANCH_FILE "steam-branches.bin"
#define BRANCH_ROW (4u+STEAM_BRANCH_BYTES)
#define BRANCH_CAP (12u+DOWNLOAD_INSTALLED_MAX*BRANCH_ROW)
static const char *branch_locked(DownloadManager *dm,uint32_t appid){
 for(unsigned i=0;i<dm->choice_count;++i)if(dm->choices[i].appid==appid)return dm->choices[i].name;
 return "";
}
static int needs_branch(const DownloadManager *dm,uint32_t appid){
 const Installed *x=installed_locked(dm,appid);return x&&x->choose_branch;
}
static const char *picker_current(DownloadManager *dm,uint32_t appid){
 if(needs_branch(dm,appid))return "?"; /* allow reselecting either the installed beta or public */
 const char *name=branch_locked(dm,appid);return *name?name:"public";
}
static int branches_decode(DownloadManager *dm,const unsigned char *b,size_t n){
 if(n<12||memcmp(b,"PS5BRN1",8)||(n-12)%BRANCH_ROW||crc32_bytes(b+12,n-12)!=get32(b+8))return -1;
 for(size_t i=12;i<n;i+=BRANCH_ROW){
  const char *name=(const char *)b+i+4;uint32_t id=get32(b+i);
  if(!game_id_steam_appid(id)||!steam_branch_valid(name)||!strcasecmp(name,"public")||*branch_locked(dm,id))return -1;
  BranchChoice *c=&dm->choices[dm->choice_count++];c->appid=id;c->missing=0;strcpy(c->name,name);}
 return 0;
}
/* Read before publishing the manager. Retry I/O failures on the worker. Never
 * publish a prefix of a bad file or follow a link when setting it aside. */
static void branches_load(DownloadManager *dm){
 unsigned char *b=memory_alloc(BRANCH_CAP);size_t n=0;PrivateStore st;
 dm->retry_choices=1;
 if(!b||store_open(dm,&st)){memory_free(b);return;}
 int rc=private_store_read(&st,BRANCH_FILE,b,BRANCH_CAP,&n);
 int bad=rc<0&&(errno==EINVAL||errno==ELOOP||errno==EPERM);
 if(!rc){
  pthread_mutex_lock(&dm->lock);
  bad=branches_decode(dm,b,n);
  if(bad)dm->choice_count=0;
  pthread_mutex_unlock(&dm->lock);
 }
 if(bad){
  char path[1100],aside[1100];struct stat sb;
  snprintf(path,sizeof(path),"%s/" BRANCH_FILE,st.directory);
  snprintf(aside,sizeof(aside),"%s/" BRANCH_FILE ".bad",st.directory);
  rc=-1;
  if(!lstat(path,&sb)&&(S_ISREG(sb.st_mode)||S_ISLNK(sb.st_mode))&&!rename(path,aside)){
   (void)fsync(st.directory_fd);rc=0;}
 }
 dm->retry_choices=rc<0;
 private_store_close(&st);memory_free(b);
}
static int branch_save(DownloadManager *dm,uint32_t appid,const char *name){
 if(!strcmp(name,branch_locked(dm,appid))&&!needs_branch(dm,appid))return 0;
 if(dm->retry_choices){branches_load(dm);if(dm->retry_choices)return -1;}
 unsigned char *b=memory_calloc(1,BRANCH_CAP);if(!b)return -1;
 unsigned at=dm->choice_count;size_t n=12;
 for(unsigned i=0;i<dm->choice_count;++i){const BranchChoice *c=&dm->choices[i];
  if(c->appid==appid){at=i;continue;}
  put32(b+n,c->appid);strcpy((char *)b+n+4,c->name);n+=BRANCH_ROW;}
 if(*name){
  if(n>=BRANCH_CAP||!steam_branch_valid(name)){memory_free(b);return -1;}
  put32(b+n,appid);strcpy((char *)b+n+4,name);n+=BRANCH_ROW;}
 memcpy(b,"PS5BRN1",8);put32(b+8,crc32_bytes(b+12,n-12));PrivateStore st;
 int rc=store_open(dm,&st);if(!rc){rc=private_store_write(&st,BRANCH_FILE,b,n);private_store_close(&st);}
 memory_free(b);if(rc)return -1;
 pthread_mutex_lock(&dm->lock);
 if(!*name){if(at<dm->choice_count)dm->choices[at]=dm->choices[--dm->choice_count];}
 else{dm->choices[at].appid=appid;dm->choices[at].missing=0;strcpy(dm->choices[at].name,name);if(at==dm->choice_count)++dm->choice_count;}
 for(unsigned i=0;i<DL_SIZE_SLOTS;++i)if(dm->sizes[i].appid==appid)dm->sizes[i].appid=0;
 if(dm->dlc_view.appid==appid)memset(&dm->dlc_view,0,sizeof(dm->dlc_view));
 /* Old failed jobs must not resurrect a previous branch through Retry. */
 for(unsigned i=0;i<dm->count;++i)if(dm->q[i].appid==appid&&dm->q[i].state==DL_STATE_FAILED){dm->q[i].state=DL_STATE_CANCELLED;dm->dirty=1;}
 changed_locked(dm);pthread_mutex_unlock(&dm->lock);return 0;
}
static void queue_load(DownloadManager *dm){
 unsigned char *buf=memory_alloc(DL_RECORD_MAX);Entry *q=memory_calloc(DOWNLOAD_QUEUE_MAX,sizeof(Entry));
 int error=0;unsigned count=0;
 if(!buf||!q)error=ENOMEM;
 else{
  PrivateStore store;size_t size=0;
  if(store_open(dm,&store))error=errno?errno:EIO;
  else{int rc=private_store_read(&store,DOWNLOAD_STATE_FILE,buf,DL_RECORD_MAX,&size);
   if(rc<0)error=errno?errno:EIO;else if(!rc&&decode_queue(buf,size,q,&count))error=errno;private_store_close(&store);}
 }
 pthread_mutex_lock(&dm->lock);
 if(!error){memcpy(dm->q,q,count*sizeof(Entry));dm->count=count;}
 /* A corrupt record is replaced on the next save; a newer one is never overwritten. */
 dm->persist_error=error;dm->persist_disabled=error==ENOTSUP;changed_locked(dm);
 pthread_mutex_unlock(&dm->lock);
 diag_emit(DIAG_DOWNLOAD_STATE,4212,error?-error:(int)count);
 memory_free(buf);memory_free(q);
}
/* Download thread: writes the queue when dirty (copy under lock, IO outside). */
static void queue_save(DownloadManager *dm,int force){
 pthread_mutex_lock(&dm->lock);int dirty=dm->dirty&&!dm->persist_disabled&&(force||now_ms()>=dm->save_after);pthread_mutex_unlock(&dm->lock);
 if(!dirty)return;
 unsigned char *buf=memory_alloc(DL_RECORD_MAX);
 pthread_mutex_lock(&dm->lock);
 if(!buf){dm->save_after=now_ms()+DL_SAVE_RETRY_MS;if(dm->persist_error!=ENOMEM){dm->persist_error=ENOMEM;changed_locked(dm);}pthread_mutex_unlock(&dm->lock);return;}
 dm->dirty=0;size_t size=encode_queue(dm->q,dm->count,buf);
 pthread_mutex_unlock(&dm->lock);
 PrivateStore store;int error=0;
 if(store_open(dm,&store))error=errno?errno:EIO;
 else{if(private_store_write(&store,DOWNLOAD_STATE_FILE,buf,size))error=errno?errno:EIO;private_store_close(&store);}
 memory_free(buf);
 if(error)diag_emit(DIAG_DOWNLOAD_STATE,4213,error);
 pthread_mutex_lock(&dm->lock);if(dm->persist_error!=error){dm->persist_error=error;changed_locked(dm);}
 if(error){dm->dirty=1;dm->save_after=now_ms()+DL_SAVE_RETRY_MS;}else dm->save_after=0;
 pthread_mutex_unlock(&dm->lock);
}
/* Download thread wait: a pending save wakes it only when it may be attempted
 * (failed saves back off; a newer queue file is never written). */
static unsigned save_wait_locked(const DownloadManager *dm,unsigned wait){
 if(!dm->dirty||dm->persist_disabled)return wait;
 uint64_t now=now_ms();if(now>=dm->save_after)return 0;
 uint64_t left=dm->save_after-now;return left<wait?(unsigned)left:wait;
}

/* ------------------------------------------------------------------ CM calls
 * Typed CM operations executed by the network worker (network_native_call).
 * job_cancel withdraws a queued request or interrupts a running CM read.
 * Keys and codes are wiped by the caller after use. */
enum {CM_APP_INFO=1,CM_DEPOT_KEY=2,CM_MANIFEST_CODE=3,CM_SERVERS=4,CM_APP_DLC=5,CM_APP_LANGUAGES=6,CM_BRANCHES=7};
typedef struct {
 const char *branch;SteamBranchList *list;
 DownloadManager *dm;int op,unconfirmed;uint32_t appid,depot,containing;uint64_t gid;
 SteamAppInstallInfo *info;uint8_t *dlc_owned;   /* [STEAM_APPINFO_DEPOTS] */
 uint8_t *unlicensed;                            /* CM_APP_INFO, optional [STEAM_APPINFO_DEPOTS] */
 unsigned char key[32];uint64_t code;SteamCdnServer *servers;unsigned count;int eresult;
 uint32_t *dlc;unsigned dlc_capacity,dlc_count;   /* CM_APP_DLC */
 uint32_t languages;                             /* CM_APP_LANGUAGES: steamworks_language_bit mask */
 int reuse;                                      /* O2: a game launch's request may share the last appinfo (60 s) */
} CmRequest;
static int transport_error(int rc){return rc==STEAM_IO_TIMEOUT||rc==STEAM_IO_ERROR||rc==STEAM_IO_CANCELLED||rc==STEAM_IO_DNS||rc==STEAM_IO_CERTIFICATE;}
/* Base depot: the game's own content (no DLC, optional, language, other-app or other-realm depot). Only a base
 * depot whose key Steam refuses fails an install; the others are skipped (console: Trine 2). A depot of another Steam
 * realm (Steam China, item 23b) is never selected and does not tell whether the package lists cover the game. */
static int depot_base(uint32_t appid,const SteamDepotInfo *d){
 return !d->dlc_appid&&!d->optional&&!d->language[0]&&!d->other_realm&&(!d->depot_from_app||d->depot_from_app==appid);
}
static int family_game(DownloadManager *dm,uint32_t appid){
 ContractApp app;return !network_catalog_lookup(dm->net,appid,&app)&&app.entitlement==CONTRACT_FAMILY;
}
static int personal_dlc(DownloadManager *dm,uint32_t appid){
 int live=network_owns_app_live(dm->net,appid);
 return live==1||(live==-2&&!family_game(dm,appid));
}
/* Only an explicit Family marker adds a check to the existing Steam paths.
 * A title missing from the catalog is not evidence of a shared copy. */
static int worker_access(DownloadManager *dm,SteamNative *s,uint32_t appid,int playing,uint32_t *owner){
 *owner=0;
 if(!family_game(dm,appid))return 0;
 return steam_native_access(s,appid,1,playing,owner);
}
/* Worker: appinfo, DLC ownership per depot (catalog first, then package
 * depotids) and branch gids of shared depots taken from the owning app.
 * unlicensed (optional): non-DLC, non-base depots missing from the owned
 * packages' depotids - only when those lists are known to cover this game
 * (some base depot is listed), so packages without depot lists drop nothing. */
static int worker_app_info(DownloadManager *dm,SteamNative *s,uint32_t appid,SteamAppInstallInfo *info,uint8_t owned[STEAM_APPINFO_DEPOTS],uint8_t *unlicensed,int *eresult,int reuse,const char *branch){
 uint32_t copy=0;int rc=worker_access(dm,s,appid,0,&copy);if(rc)return rc;
 rc=steam_native_app_branch(s,appid,info,eresult,reuse,branch,NULL);
 /* Fresh size/update checks can discover a withdrawn version even before the player opens its menu. */
 if(branch&&*branch&&!reuse&&(!rc||rc==STEAM_BRANCH_UNAVAILABLE)){
  pthread_mutex_lock(&dm->lock);
  for(unsigned i=0;i<dm->choice_count;++i){BranchChoice *c=&dm->choices[i];
   if(c->appid==appid&&!strcmp(c->name,branch)&&c->missing!=(rc!=0)){c->missing=rc!=0;changed_locked(dm);}}
  pthread_mutex_unlock(&dm->lock);
 }
 if(rc)return rc;
 if(copy){uint32_t current=0;rc=worker_access(dm,s,appid,0,&current);if(rc||current!=copy)return rc?rc:STEAM_ACCESS_UNKNOWN;}
 if(info->depot_count>STEAM_APPINFO_DEPOTS)return STEAM_IO_PROTOCOL;
 memset(owned,0,STEAM_APPINFO_DEPOTS);
 if(unlicensed){
  memset(unlicensed,0,STEAM_APPINFO_DEPOTS);uint8_t listed[STEAM_APPINFO_DEPOTS];int known=0;
  for(uint32_t i=0;i<info->depot_count;++i){const SteamDepotInfo *d=&info->depots[i];listed[i]=0;if(d->dlc_appid)continue;
   int x=copy?steam_native_copy_content(s,appid,0,d->depot_id):steam_native_owns_depot(s,d->depot_id);
   if(x<0){if(transport_error(x))return x;known=-1;break;}
   listed[i]=x==1;if(x==1&&depot_base(appid,d))known=1;}
  if(known==1)for(uint32_t i=0;i<info->depot_count;++i){const SteamDepotInfo *d=&info->depots[i];
   if(!d->dlc_appid&&!depot_base(appid,d)&&!listed[i])unlicensed[i]=1;}
 }
 for(uint32_t i=0;i<info->depot_count;++i){
  const SteamDepotInfo *d=&info->depots[i];if(!d->dlc_appid)continue;
  if(copy){owned[i]=steam_native_copy_content(s,appid,d->dlc_appid,d->depot_id);continue;}
  /* Licences from the library (live, or the saved list -2 since the library no longer syncs at start-up);
   * a DLC missing there is checked against the CM licence list. */
  int o=personal_dlc(dm,d->dlc_appid);
  if(o!=1){int x=steam_native_owns_depot(s,d->depot_id);if(x<0&&transport_error(x))return x;o=x==1;}
  if(o!=1){int x=steam_native_personal_app(s,d->dlc_appid);if(x<0&&transport_error(x))return x;o=x==1;}   /* the account's packages */
  owned[i]=o==1;
 }
 /* Resolve all references to an owner together, even when interleaved. Only a
  * reference without its own manifests can inherit from the owning app. */
 SteamAppInstallInfo *other=NULL;unsigned lookups=0;
 for(uint32_t i=0;i<info->depot_count;++i){
  SteamDepotInfo *ref=&info->depots[i];uint32_t owner=ref->depot_from_app;
  if(!ref->needs_owner)continue;
  if(lookups>=4||(ref->shared_install&&owner!=STEAM_REDIST_APP)){ref->needs_owner=0;continue;}
  if(!other&&!(other=memory_alloc(sizeof(*other)))){rc=STEAM_IO_LIMIT;break;}
  ++lookups;int x=steam_native_depot_owner(s,owner,other,branch);
  if(transport_error(x)){rc=x;break;}
  for(uint32_t j=i;j<info->depot_count;++j){
   SteamDepotInfo *d=&info->depots[j];
   if(!d->needs_owner||d->depot_from_app!=owner)continue;
   d->needs_owner=0;
   if(x||(d->shared_install&&owner!=STEAM_REDIST_APP))continue;
   for(uint32_t k=0;k<other->depot_count&&k<STEAM_APPINFO_DEPOTS;++k){
    const SteamDepotInfo *src=&other->depots[k];if(src->depot_id!=d->depot_id)continue;
    d->vc_redist|=src->vc_redist;d->encrypted=src->encrypted;
    d->manifest_gid=src->manifest_gid;d->size=src->size;d->download=src->download;
    d->public_manifest=info->branch[0]&&src->manifest_gid&&(owner==STEAM_REDIST_APP||src->public_manifest);
    break;
   }
  }
 }
 memory_free(other);return rc;
}
/* extended/listofdlc ("1,2,3") of an appinfo text. */
typedef struct {uint32_t *out;unsigned capacity,count;int truncated,bad;} DlcParse;
static int dlc_visit(void *ctx,int event,const SteamVdfNode *n){
 DlcParse *p=ctx;
 if(event!=STEAM_VDF_VALUE||n->depth!=2||!steam_vdf_key(n->key,"listofdlc")||
    !(steam_vdf_key(n->path[1],"extended")||steam_vdf_key(n->path[1],"common")))return 0;
 const char *v=n->value;
 while(*v){
  while(*v==' '||*v==',')++v;
  if(!*v)break;
  uint64_t id=0;const char *start=v;
  while(*v>='0'&&*v<='9'&&id<=0xffffffffu)id=id*10u+(uint64_t)(*v++-'0');
  int last=!*v;
  if(v==start||id>0xffffffffu||(*v&&*v!=','&&*v!=' ')){p->bad=1;while(*v&&*v!=',')++v;continue;}
  if(last&&n->truncated){p->truncated=1;break;}   /* cut number: dropped */
  int seen=0;for(unsigned i=0;i<p->count&&!seen;++i)seen=p->out[i]==(uint32_t)id;
  if(!id||seen)continue;
  if(p->count>=p->capacity){p->truncated=1;break;}
  p->out[p->count++]=(uint32_t)id;
 }
 return 0;
}
int download_parse_dlc_list(const unsigned char *text,size_t size,uint32_t *out,unsigned capacity,unsigned *count){
 if(count)*count=0;if(!text||!out||!count){errno=EINVAL;return -1;}
 DlcParse p={out,capacity,0,0,0};
 if(steam_vdf_walk((SteamSlice){text,size},65536,dlc_visit,&p)){*count=0;errno=EINVAL;return -1;}
 *count=p.count;return p.truncated||p.bad?1:0;
}
/* Worker: the game's DLC list, kept only for DLC the signed-in account owns
 * (catalog licences, live or the saved list; DLC without depots included). */
static int worker_app_dlc(DownloadManager *dm,SteamNative *s,CmRequest *r){
 unsigned char *text=NULL;size_t size=0;r->dlc_count=0;
 int rc=steam_native_app_info_text_ex(s,r->appid,&text,&size,r->reuse);if(rc)return rc;
 unsigned n=0;int parsed=download_parse_dlc_list(text,size,r->dlc,r->dlc_capacity,&n);memory_free(text);
 if(parsed<0)return STEAM_IO_PROTOCOL;
 uint32_t copy=0;rc=worker_access(dm,s,r->appid,0,&copy);if(rc)return rc;
 unsigned k=0;for(unsigned i=0;i<n;++i){
  if(copy){if(steam_native_copy_content(s,r->appid,r->dlc[i],0))r->dlc[k++]=r->dlc[i];continue;}
  int o=personal_dlc(dm,r->dlc[i]);
  if(o!=1){o=steam_native_personal_app(s,r->dlc[i]);if(o<0&&transport_error(o))return o;}   /* the saved list holds games, not DLC */
  if(o==1)r->dlc[k++]=r->dlc[i];}
 r->dlc_count=k;return 0;
}
/* common/languages ("english" "1") and common/supported_languages ("english" { "supported" "true" ... }) of an
 * appinfo text as a steamworks_language_bit mask. */
typedef struct {uint32_t mask,block;int block_ok;} LangParse;
static int lang_off(const char *v){return (v[0]=='0'&&!v[1])||!strcasecmp(v,"false");}
static int lang_visit(void *ctx,int event,const SteamVdfNode *n){
 LangParse *p=ctx;
 if(n->depth<3||!steam_vdf_key(n->path[1],"common"))return 0;
 int list=steam_vdf_key(n->path[2],"languages"),blocks=steam_vdf_key(n->path[2],"supported_languages");
 if(event==STEAM_VDF_OPEN&&n->depth==3&&blocks){p->block=steamworks_language_bit(n->key);p->block_ok=1;}
 else if(event==STEAM_VDF_CLOSE&&n->depth==3&&blocks){if(p->block_ok)p->mask|=p->block;p->block=0;}
 else if(event==STEAM_VDF_VALUE&&n->depth==3&&list){if(!lang_off(n->value))p->mask|=steamworks_language_bit(n->key);}
 else if(event==STEAM_VDF_VALUE&&n->depth==4&&blocks&&steam_vdf_key(n->key,"supported")&&lang_off(n->value))p->block_ok=0;
 return 0;
}
int download_parse_languages(const unsigned char *text,size_t size,uint32_t *mask){
 if(mask)*mask=0;if(!text||!mask){errno=EINVAL;return -1;}
 LangParse p={0,0,0};
 if(steam_vdf_walk((SteamSlice){text,size},4096,lang_visit,&p)){errno=EINVAL;return -1;}
 *mask=p.mask;return 0;
}
static int worker_app_languages(SteamNative *s,CmRequest *r){
 unsigned char *text=NULL;size_t size=0;r->languages=0;
 int rc=steam_native_app_info_text_ex(s,r->appid,&text,&size,r->reuse);if(rc)return rc;
 int parsed=download_parse_languages(text,size,&r->languages);memory_free(text);
 return parsed?STEAM_IO_PROTOCOL:0;
}
static int cm_execute(CmRequest *r,SteamNative *s){
 r->eresult=0;
 if(r->op==CM_DEPOT_KEY||r->op==CM_MANIFEST_CODE){
  /* A replacement licence list may arrive between planning and a repair.
   * Check against the game, even when the code is for depotfromapp. */
  uint32_t copy=0;int rc=worker_access(r->dm,s,r->appid,0,&copy);if(rc)return rc;
  if(copy){
   const SteamDepotInfo *d=NULL;
   for(uint32_t i=0;r->info&&i<r->info->depot_count;++i)if(r->info->depots[i].depot_id==r->depot){d=r->info->depots+i;break;}
   if(!d||(d->dlc_appid&&!steam_native_copy_content(s,r->appid,d->dlc_appid,d->depot_id)))return STEAM_ACCESS_LOST;
  }
 }
 switch(r->op){
  case CM_BRANCHES:{
   uint32_t copy=0;int rc=worker_access(r->dm,s,r->appid,0,&copy);if(rc)return rc;
   return steam_native_app_branch(s,r->appid,r->info,&r->eresult,0,NULL,r->list);}
  case CM_APP_INFO:return worker_app_info(r->dm,s,r->appid,r->info,r->dlc_owned,r->unlicensed,&r->eresult,r->reuse,r->branch);
  case CM_DEPOT_KEY:return steam_native_depot_key(s,r->appid,r->depot,r->key,&r->eresult);
  case CM_MANIFEST_CODE:return steam_native_manifest_code(s,r->containing,r->depot,r->gid,r->branch&&*r->branch?r->branch:NULL,&r->code,&r->eresult);
  case CM_SERVERS:return steam_native_cdn_servers(s,r->servers,STEAM_CDN_SERVERS_MAX,&r->count);
  case CM_APP_DLC:return worker_app_dlc(r->dm,s,r);
  case CM_APP_LANGUAGES:return worker_app_languages(s,r);
  default:return STEAM_IO_PROTOCOL;
 }
}
static int cm_run(void *ctx,SteamNative *s){
 CmRequest *r=ctx;int rc=cm_execute(r,s);
 /* The network worker maps a dropped connection to OFFLINE. Keep a failed
  * confirmation terminal for this action, even after a transport timeout. */
 r->unconfirmed=rc==STEAM_ACCESS_UNKNOWN;return rc;
}
static int cm_call(DownloadManager *dm,const char owner[21],CmRequest *r,atomic_int *cancel){
 NetworkNativeCall call;memset(&call,0,sizeof(call));call.run=cm_run;call.context=r;memcpy(call.owner,owner,21);r->dm=dm;
 call.interruptible=1;
 int rc=network_native_call(dm->net,&call,cancel);
 if(r->unconfirmed)return STEAM_ACCESS_UNKNOWN;
 if(rc==-1)return errno==ENOSYS?NETWORK_CALL_OFFLINE:STEAM_IO_ERROR;
 return rc;
}
/* Selected depots with a manifest on this branch (indices into info->depots). */
typedef struct {const SteamAppInstallInfo *info;const uint8_t *owned;const InstallOptions *opts;} DlcContext;
/* Owned DLC whose depots are installed: never one the player turned off (L2, ".ps5steam/options.bin"). */
static int dlc_owned(void *ctx,uint32_t dlc){
 const DlcContext *c=ctx;
 if(install_options_dlc_off(c->opts,dlc))return 0;
 for(uint32_t i=0;i<c->info->depot_count&&i<STEAM_APPINFO_DEPOTS;++i)if(c->info->depots[i].dlc_appid==dlc&&c->owned[i])return 1;
 return 0;
}
/* unlicensed (may be NULL): from worker_app_info; skipped: depots Steam refused for this build
 * (".ps5steam/skipped.bin"; a base depot lands there only when the game's ownership was proven).
 * *dropped (may be NULL): selected depots left out by both. */
static int select_depots(const char *language,const SteamAppInstallInfo *info,const uint8_t *owned,const uint8_t *unlicensed,
                         const uint32_t *skipped,unsigned skipped_count,const InstallOptions *opts,uint32_t out[STEAM_APPINFO_DEPOTS],unsigned *dropped){
 DlcContext c={info,owned,opts};uint32_t idx[STEAM_APPINFO_DEPOTS];if(dropped)*dropped=0;
 int n=steam_depot_select(info,language,dlc_owned,&c,idx,STEAM_APPINFO_DEPOTS);if(n<0)return -1;
 int k=0,base=0;
 for(int i=0;i<n;++i){const SteamDepotInfo *d=&info->depots[idx[i]];if(k>=(int)INSTALL_MAX_DEPOTS)continue;
  int skip=unlicensed&&unlicensed[idx[i]];
  for(unsigned x=0;x<skipped_count&&!skip;++x)skip=skipped[x]==d->depot_id;
  if(skip){if(dropped)++*dropped;continue;}
  if(d->encrypted)return STEAM_BRANCH_UNAVAILABLE;
  if(!d->manifest_gid)continue;
  if(depot_base(info->appid,d))base=1;
  out[k++]=idx[i];}
 return info->branch[0]&&!base?STEAM_BRANCH_UNAVAILABLE:k;
}
static void sizes_of(const SteamAppInstallInfo *info,const uint32_t *sel,int n,uint64_t *install,uint64_t *download){
 *install=*download=0;for(int i=0;i<n;++i){*install+=info->depots[sel[i]].size;*download+=info->depots[sel[i]].download;}
}

/* ------------------------------------------------------------------ job results */
enum {J_DONE=0,J_FAILED=1,J_RETRY=2,J_ABORT=3};
typedef struct {int outcome,error;unsigned retry_ms;} JobResult;
static void set_result(JobResult *r,int outcome,int error,unsigned retry_ms){r->outcome=outcome;r->error=error;r->retry_ms=retry_ms;}
static void cdn_retry_hint(JobResult *r,unsigned seconds){
 if(seconds>STEAM_CDN_INSTALL_RETRY_MAX)seconds=STEAM_CDN_INSTALL_RETRY_MAX;
 if(r->outcome==J_RETRY&&seconds*1000u>r->retry_ms)r->retry_ms=seconds*1000u;
}
/* EResults worth retrying (Busy, Timeout, ServiceUnavailable, TryAnotherCM, RateLimitExceeded). */
static int retryable_eresult(int e){return e==10||e==16||e==20||e==48||e==84;}
/* Maps a CM call result; 0 when rc==0, else -1 with *res set. */
static int cm_result(atomic_int *cancel,int rc,int eresult,int refusal,int not_found_refuses,JobResult *res){
 if(!rc)return 0;
 if(atomic_load(cancel)){set_result(res,J_ABORT,DL_ERR_NONE,0);return -1;}
 diag_emit(DIAG_DEPOT_FAILED,4209,eresult>1&&eresult<=1000000?eresult:rc);
 if(rc==STEAM_BRANCH_UNAVAILABLE)set_result(res,J_FAILED,DL_ERR_BRANCH,0);
 else if(rc==STEAM_ACCESS_LOST)set_result(res,J_FAILED,DL_ERR_ACCESS_LOST,0);
 else if(rc==STEAM_ACCESS_UNKNOWN)set_result(res,J_FAILED,DL_ERR_ACCESS_UNKNOWN,0);
 else if(rc==NETWORK_CALL_OFFLINE)set_result(res,J_RETRY,DL_ERR_OFFLINE,0);
 else if(rc==STEAM_IO_LIMIT)set_result(res,J_RETRY,DL_ERR_MEMORY,0);
 else if(rc==STEAM_IO_PROTOCOL&&eresult>1&&!retryable_eresult(eresult))set_result(res,J_FAILED,refusal,0);
 else if(rc==STEAM_IO_NOT_FOUND&&not_found_refuses)set_result(res,J_FAILED,refusal,0);
 else set_result(res,J_RETRY,rc==STEAM_IO_NOT_FOUND?DL_ERR_CDN:DL_ERR_NETWORK,0);
 return -1;
}

/* ------------------------------------------------------------------ jobs */
typedef struct {
 uint32_t depot_id,containing;uint64_t gid,old_gid;uint8_t public_manifest;
 unsigned char key[32];int have_key;uint64_t code,code_at;int have_code;
 SteamManifest manifest;int have_manifest,stored;  /* target; stored = loaded from the install (install_manifest_release) */
 SteamManifest previous;int have_previous;
 InstallVerifyReport report;int have_report;
 InstallPlan plan;int have_plan;
 int skip;                                   /* nothing to do for this depot */
} DepotWork;
typedef struct {uint64_t down_until;unsigned fails;} ServerState;
typedef struct {
 DownloadManager *dm;atomic_int *cancel;uint32_t appid,target_id,dest_id;int op;char owner[21];
 OfflineSource installer;
 StorageTarget target;char game[STORAGE_PATH_MAX];char branch[STEAM_BRANCH_BYTES];
 SteamAppInstallInfo *info;uint8_t dlc_owned[STEAM_APPINFO_DEPOTS],unlicensed[STEAM_APPINFO_DEPOTS];
 DepotWork *depots;unsigned depot_count;
 /* Depot keys fetched before install_begin; refused non-base depots (remembered per build). */
 uint32_t key_depot[INSTALL_MAX_DEPOTS];unsigned char keys[INSTALL_MAX_DEPOTS][32];unsigned key_count,skipped;
 uint32_t refused[INSTALL_MAX_DEPOTS];unsigned refused_count;int refused_changed;
 SteamCdnServer servers[STEAM_CDN_SERVERS_MAX];ServerState sstate[STEAM_CDN_SERVERS_MAX];unsigned server_count,server_loads,rotation;int have_servers;
 unsigned cdn_order[STEAM_CDN_SERVERS_MAX],cdn_preferred;size_t manifest_cap;   /* Test servers: manifest download limit (0 = none) */
 uint64_t manifest_deadline;   /* Test servers: sample discovery ends by then (now_ms, 0 = none) */
 int phase;uint64_t dl_total,dl_done,write_total,write_done;uint32_t files_total,files_done;
 uint64_t ema,rate_at,rate_bytes,publish_at;int diag_step,diag_phase;
 /* Local phases (reuse, verification, commit, "Sprawdź pliki", move): bytes of the phase from the
  * install store's progress hook, their own speed EMA; base/span make a multi-depot check one bar. */
 uint64_t phase_done,phase_total,lema,lrate_at,lrate_bytes,phase_base,phase_span;int cumulative;
 int covers_shrunk;unsigned diag_failures;    /* per-chunk failure events emitted (bounded) */
 int fresh;                                  /* install with no game folder record before this run */
 InstallOptions opts;                        /* L2 per-install options of a Steam game (DLC off, steamapps path), loaded by job_install */
 int keep_dropped;                           /* L2: removals kept because an earlier unchanged depot lists the path (repair queued) */
 uint64_t epic_dl_base,epic_write_base;      /* Epic: counters of the packages finished before the running one */
 JobResult result;
} Job;
#define DL_DIAG_FAILURES 64u

static void job_free(Job *j){
 for(unsigned i=0;j->depots&&i<j->depot_count;++i){
  DepotWork *w=&j->depots[i];if(w->have_plan)install_plan_free(&w->plan);
  if(w->have_manifest){if(w->stored)install_manifest_release(&w->manifest);else steam_manifest_free(&w->manifest);}
  if(w->have_previous)install_manifest_release(&w->previous);
  if(w->have_report)install_verify_free(&w->report);wipe(w->key,sizeof(w->key));wipe(&w->code,sizeof(w->code));
 }
 memory_free(j->depots);j->depots=NULL;j->depot_count=0;memory_free(j->info);j->info=NULL;
 wipe(j->keys,sizeof(j->keys));j->key_count=0;
}
static int local_phase(int phase){return phase==DL_PHASE_REUSE||phase==DL_PHASE_VALIDATE||phase==DL_PHASE_COMMIT||phase==DL_PHASE_VERIFY||phase==DL_PHASE_MOVE;}
/* Publishes phase/progress into the RUNNING entry (download thread). Speed:
 * EMA over >=1 s samples of network bytes (download) or of the local phase's
 * bytes; ETA only when that speed is known. */
static void publish(Job *j,int force){
 uint64_t now=now_ms();
 if(!force&&now-j->publish_at<DL_PUBLISH_MS)return;
 j->publish_at=now;
 if(!j->rate_at)j->rate_at=now;
 if(now-j->rate_at>=1000){uint64_t rate=j->rate_bytes*1000u/(now-j->rate_at);j->ema=j->ema?(3u*rate+7u*j->ema)/10u:rate;j->rate_bytes=0;j->rate_at=now;}
 if(!j->lrate_at)j->lrate_at=now;
 if(now-j->lrate_at>=1000){uint64_t rate=j->lrate_bytes*1000u/(now-j->lrate_at);j->lema=j->lema?(3u*rate+7u*j->lema)/10u:rate;j->lrate_bytes=0;j->lrate_at=now;}
 uint64_t done=j->dl_done>j->dl_total?j->dl_total:j->dl_done,wdone=j->write_done>j->write_total?j->write_total:j->write_done;
 int local=local_phase(j->phase)&&j->phase_total;uint64_t pdone=local?(j->phase_done>j->phase_total?j->phase_total:j->phase_done):0;
 uint64_t speed=local?j->lema:j->ema,left=local?j->phase_total-pdone:j->dl_total-done;
 pthread_mutex_lock(&j->dm->lock);
 for(unsigned i=0;i<j->dm->count;++i){Entry *e=&j->dm->q[i];if(e->appid!=j->appid||e->state!=DL_STATE_RUNNING)continue;
  e->phase=(uint8_t)j->phase;e->bytes_done=done;e->bytes_total=j->dl_total;e->write_done=wdone;e->write_total=j->write_total;
  e->phase_done=pdone;e->phase_total=local?j->phase_total:0;e->skipped=(uint8_t)(j->skipped>255?255:j->skipped);
  e->files_done=j->files_done;e->files_total=j->files_total;e->speed=speed>UINT32_MAX?UINT32_MAX:(uint32_t)speed;
  e->eta_known=speed>0&&left>0&&(local||j->phase==DL_PHASE_DOWNLOAD);
  uint64_t eta=e->eta_known?(left+speed-1)/speed:0;e->eta=eta>UINT32_MAX?UINT32_MAX:(uint32_t)eta;
  ++j->dm->revision;break;}
 pthread_mutex_unlock(&j->dm->lock);
 /* At most one progress event per 5 % step or phase: bounded diagnostics. */
 int step=j->dl_total?(int)(done*20u/j->dl_total):0;
 if(j->phase!=j->diag_phase||step!=j->diag_step){
  j->diag_phase=j->phase;j->diag_step=step;
  diag_emit(DIAG_DOWNLOAD_PROGRESS,j->dl_total?(int)(done*1000u/j->dl_total):0,clampi(j->ema/1024u));
 }
}
static void set_phase(Job *j,int phase){
 if(phase!=j->phase){j->phase_done=j->phase_total=0;j->lema=0;j->lrate_bytes=0;j->lrate_at=now_ms();}
 j->phase=phase;publish(j,1);
}
/* install_store progress hook (download thread): local phase bytes for the UI (speed, ETA). */
static void store_progress(void *ctx,int phase,uint64_t done,uint64_t total){
 Job *j=ctx;
 int p=phase==INSTALL_PROGRESS_REUSE?DL_PHASE_REUSE:phase==INSTALL_PROGRESS_VERIFY?DL_PHASE_VALIDATE:phase==INSTALL_PROGRESS_COMMIT?DL_PHASE_COMMIT:
       phase==INSTALL_PROGRESS_CHECK?DL_PHASE_VERIFY:DL_PHASE_MOVE;
 if(j->cumulative){done+=j->phase_base;total=j->phase_span>done?j->phase_span:done;}
 if(p!=j->phase){set_phase(j,p);j->phase_done=done;}
 if(done>j->phase_done)j->lrate_bytes+=done-j->phase_done;
 j->phase_done=done;j->phase_total=total;
 publish(j,0);
}
static void shrink_covers(Job *j){if(!j->covers_shrunk&&j->dm->images){network_cover_capacity(j->dm->images,DOWNLOAD_COVER_SLOTS);j->covers_shrunk=1;}}

/* ------------------------------------------------------------------ storage */
/* Checks and saved preferences share the queue's private atomic store. Both files are explicit little-endian records with a
 * magic, a version and a CRC-32 over the file (its own field 0); anything else is ignored (a cache, rebuilt by the next check).
 * game-updates.bin: header DL_UPDATE_HEAD (magic 8, version 4, count 4, crc 4, spare 4, check time per provider 3 x 8), then
 * count x DL_UPDATE_ENTRY (appid, build, target, flags 1 + 3 spare, download 8, disk delta 8).
 * cdn-speeds.bin: header DL_CDN_HEAD (magic 8, version 4, size 4, crc 4, spare 4), per provider DL_CDN_BLOCK (host count 4,
 * spare 4, tested 8, winner 128) followed by count x DL_CDN_ENTRY (last seen 8, bytes per second 4, spare 4, host 128). */
#define DL_UPDATE_HEAD 48u
#define DL_UPDATE_ENTRY 32u
#define DL_UPDATE_BYTES (DL_UPDATE_HEAD+DL_CHECK_MAX*DL_UPDATE_ENTRY)
#define DL_CDN_HEAD 24u
#define DL_CDN_BLOCK (16u+SETTINGS_CDN_HOST_BYTES)
#define DL_CDN_ENTRY (16u+SETTINGS_CDN_HOST_BYTES)
#define DL_CDN_BYTES (DL_CDN_HEAD+CDN_PROVIDER_COUNT*(DL_CDN_BLOCK+CDN_HOST_COUNT*DL_CDN_ENTRY))
#define DL_STATE_FORMAT 1u
typedef struct {uint32_t build,target;GameUpdate game;uint8_t queued;} SavedUpdate;
typedef struct {uint64_t at[CDN_PROVIDER_COUNT];unsigned count;SavedUpdate items[DL_CHECK_MAX];} SavedUpdates;
static uint32_t file_crc(unsigned char *p,size_t n,size_t at){uint32_t keep=get32(p+at);put32(p+at,0);uint32_t c=crc32_bytes(p,n);put32(p+at,keep);return c;}
static size_t updates_encode(const SavedUpdates *u,unsigned char *out){
 size_t n=DL_UPDATE_HEAD+(size_t)u->count*DL_UPDATE_ENTRY;memset(out,0,n);
 memcpy(out,"PS5UPD1",8);put32(out+8,DL_STATE_FORMAT);put32(out+12,u->count);for(unsigned p=0;p<CDN_PROVIDER_COUNT;++p)put64(out+24+8*p,u->at[p]);
 for(unsigned i=0;i<u->count;++i){unsigned char *e=out+DL_UPDATE_HEAD+(size_t)i*DL_UPDATE_ENTRY;const SavedUpdate *x=&u->items[i];
  put32(e,x->game.appid);put32(e+4,x->build);put32(e+8,x->target);
  e[12]=(uint8_t)((x->game.download_known?1:0)|(x->game.disk_known?2:0)|(x->queued?4:0));put64(e+16,x->game.download);put64(e+24,(uint64_t)x->game.disk_delta);}
 put32(out+16,file_crc(out,n,16));return n;
}
static int updates_decode(unsigned char *in,size_t n,SavedUpdates *u){
 memset(u,0,sizeof(*u));
 if(n<DL_UPDATE_HEAD||memcmp(in,"PS5UPD1",8)||get32(in+8)!=DL_STATE_FORMAT)return -1;
 uint32_t count=get32(in+12);
 if(count>DL_CHECK_MAX||n!=DL_UPDATE_HEAD+(size_t)count*DL_UPDATE_ENTRY||get32(in+16)!=file_crc(in,n,16))return -1;
 for(unsigned p=0;p<CDN_PROVIDER_COUNT;++p)u->at[p]=get64(in+24+8*p);
 for(unsigned i=0;i<count;++i){const unsigned char *e=in+DL_UPDATE_HEAD+(size_t)i*DL_UPDATE_ENTRY;SavedUpdate *x=&u->items[i];
  if(e[12]&~7u)return -1;
  x->game.appid=get32(e);x->build=get32(e+4);x->target=get32(e+8);x->game.download_known=e[12]&1;x->game.disk_known=(e[12]>>1)&1;x->queued=(e[12]>>2)&1;
  x->game.download=get64(e+16);x->game.disk_delta=(int64_t)get64(e+24);}
 u->count=count;return 0;
}
static size_t cdn_encode(const CdnView *v,unsigned char *out){
 size_t n=DL_CDN_HEAD;memset(out,0,DL_CDN_BYTES);memcpy(out,"PS5CDN1",8);put32(out+8,DL_STATE_FORMAT);
 for(unsigned p=0;p<CDN_PROVIDER_COUNT;++p){unsigned count=v[p].count>CDN_HOST_COUNT?CDN_HOST_COUNT:v[p].count;
  put32(out+n,count);put64(out+n+8,v[p].tested);memcpy(out+n+16,v[p].winner,SETTINGS_CDN_HOST_BYTES);out[n+16+SETTINGS_CDN_HOST_BYTES-1]=0;n+=DL_CDN_BLOCK;
  for(unsigned i=0;i<count;++i,n+=DL_CDN_ENTRY){put64(out+n,v[p].hosts[i].seen);put32(out+n+8,v[p].hosts[i].bytes_per_second);
   memcpy(out+n+16,v[p].hosts[i].host,SETTINGS_CDN_HOST_BYTES);out[n+16+SETTINGS_CDN_HOST_BYTES-1]=0;}}
 put32(out+12,(uint32_t)n);put32(out+16,file_crc(out,n,16));return n;
}
/* Every host is checked again as a DNS name (settings_cdn_host); v[] is written only when the whole file is valid. */
static int cdn_decode(unsigned char *in,size_t n,CdnView *v){
 if(n<DL_CDN_HEAD||n>DL_CDN_BYTES||memcmp(in,"PS5CDN1",8)||get32(in+8)!=DL_STATE_FORMAT||get32(in+12)!=n||get32(in+16)!=file_crc(in,n,16))return -1;
 memset(v,0,CDN_PROVIDER_COUNT*sizeof(*v));size_t at=DL_CDN_HEAD;SettingsCdnHost h;
 for(unsigned p=0;p<CDN_PROVIDER_COUNT;++p){
  if(n-at<DL_CDN_BLOCK)return -1;uint32_t count=get32(in+at);
  if(count>CDN_HOST_COUNT||(n-at-DL_CDN_BLOCK)/DL_CDN_ENTRY<count||settings_cdn_host(&h,(const char *)in+at+16))return -1;
  v[p].count=count;v[p].tested=get64(in+at+8);memcpy(v[p].winner,h.host,sizeof(h.host));at+=DL_CDN_BLOCK;
  for(unsigned i=0;i<count;++i,at+=DL_CDN_ENTRY){
   if(settings_cdn_host(&h,(const char *)in+at+16)||!h.host[0])return -1;
   v[p].hosts[i].seen=get64(in+at);v[p].hosts[i].bytes_per_second=get32(in+at+8);memcpy(v[p].hosts[i].host,h.host,sizeof(h.host));}
 }
 return at==n?0:-1;
}
static void updates_load(DownloadManager *dm){
 SavedUpdates *saved=memory_calloc(1,sizeof(*saved));CdnView *ratings=memory_calloc(CDN_PROVIDER_COUNT,sizeof(*ratings));
 size_t cap=DL_UPDATE_BYTES>DL_CDN_BYTES?DL_UPDATE_BYTES:DL_CDN_BYTES;unsigned char *buf=memory_alloc(cap);
 PrivateStore st;size_t bytes=0;SettingsCdnHost pref[CDN_PROVIDER_COUNT],raw[CDN_PROVIDER_COUNT];
 if(!saved||!ratings||!buf||store_open(dm,&st)){memory_free(saved);memory_free(ratings);memory_free(buf);return;}
 int got=private_store_read(&st,DL_UPDATE_FILE,buf,DL_UPDATE_BYTES,&bytes)==0&&!updates_decode(buf,bytes,saved);
 int hosts=private_store_read(&st,SETTINGS_CDN_FILE,raw,sizeof(raw),&bytes)==0&&!settings_cdn_decode(pref,CDN_PROVIDER_COUNT,raw,(unsigned)bytes);
 int rates=private_store_read(&st,DL_CDN_STATE_FILE,buf,DL_CDN_BYTES,&bytes)==0&&!cdn_decode(buf,bytes,ratings);
 private_store_close(&st);memory_free(buf);
 pthread_mutex_lock(&dm->lock);
 if(rates)for(unsigned p=0;p<CDN_PROVIDER_COUNT;++p){
  memcpy(dm->cdn[p].winner,ratings[p].winner,sizeof(ratings[p].winner));dm->cdn[p].tested=ratings[p].tested;dm->cdn[p].count=ratings[p].count;
  memcpy(dm->cdn[p].hosts,ratings[p].hosts,sizeof(ratings[p].hosts));}
 if(hosts)for(unsigned p=0;p<CDN_PROVIDER_COUNT;++p)if(!dm->cdn_dirty)dm->cdn[p].manual=pref[p];
 if(got){
  memcpy(dm->check_at,saved->at,sizeof(saved->at));
  for(unsigned i=0;i<dm->installed_count;++i){Installed *dst=&dm->installed[i];
   if(dst->choose_branch||dst->state!=INSTALL_INSTALLED||!dst->build_id||GAME_ID_PROVIDER(dst->appid)>=CDN_PROVIDER_COUNT)continue;
   for(unsigned k=0;k<saved->count;++k){const SavedUpdate *src=&saved->items[k];
    if(src->game.appid!=dst->appid||src->build!=dst->build_id||src->target!=dst->target_id)continue;
    dst->update=DL_UPDATE_AVAILABLE;dst->estimate=src->game;dst->estimate.selected=0;
    dst->update_queued=src->queued?(find_open_locked(dm,dst->appid)?2:1):0;break;
   }
  }
 }
 pthread_mutex_unlock(&dm->lock);memory_free(saved);memory_free(ratings);
}
static void updates_save(DownloadManager *dm,int force){
 pthread_mutex_lock(&dm->lock);
 int wait=!force&&now_ms()<dm->updates_save_after;
 int scan=!wait&&dm->check_dirty&&(force||(!dm->check_active&&!dm->check_count)),cdn=wait?0:dm->cdn_dirty;
 pthread_mutex_unlock(&dm->lock);if(!scan&&!cdn)return;
 SavedUpdates *saved=scan?memory_calloc(1,sizeof(*saved)):NULL;SettingsCdnHost pref[CDN_PROVIDER_COUNT];
 CdnView *ratings=(cdn&2)?memory_calloc(CDN_PROVIDER_COUNT,sizeof(*ratings)):NULL;
 unsigned char *buf=memory_alloc(DL_UPDATE_BYTES>DL_CDN_BYTES?DL_UPDATE_BYTES:DL_CDN_BYTES);
 pthread_mutex_lock(&dm->lock);
 if(!buf||(scan&&!saved)||((cdn&2)&&!ratings)){dm->updates_save_after=now_ms()+DL_SAVE_RETRY_MS;pthread_mutex_unlock(&dm->lock);
  memory_free(saved);memory_free(ratings);memory_free(buf);return;}
 if(saved){
  memcpy(saved->at,dm->check_at,sizeof(saved->at));dm->check_dirty=0;
  for(unsigned i=0;i<dm->installed_count&&saved->count<DL_CHECK_MAX;++i){const Installed *x=&dm->installed[i];if(x->state!=INSTALL_INSTALLED||x->update!=DL_UPDATE_AVAILABLE)continue;
   SavedUpdate *row=&saved->items[saved->count++];row->build=x->build_id;row->target=x->target_id;row->game=x->estimate;row->queued=x->update_queued!=0;}
 }
 if(cdn){dm->cdn_dirty&=~cdn;for(unsigned p=0;p<CDN_PROVIDER_COUNT;++p)pref[p]=dm->cdn[p].manual;
  if(ratings)for(unsigned p=0;p<CDN_PROVIDER_COUNT;++p){ratings[p]=dm->cdn[p];ratings[p].testing=0;memset(&ratings[p].manual,0,sizeof(ratings[p].manual));}}
 pthread_mutex_unlock(&dm->lock);
 PrivateStore st;int failed=store_open(dm,&st),wrote=0;
 if(!failed){
  if(saved&&private_store_write(&st,DL_UPDATE_FILE,buf,updates_encode(saved,buf)))failed|=1;
  if((cdn&1)&&private_store_write(&st,SETTINGS_CDN_FILE,pref,sizeof(pref)))failed|=2;
  if(ratings&&private_store_write(&st,DL_CDN_STATE_FILE,buf,cdn_encode(ratings,buf)))failed|=4;
  private_store_close(&st);wrote=1;
 }
 if(failed){diag_emit(DIAG_DOWNLOAD_STATE,DL_UPDATE_STORE_FAILED,0);
  /* What was not written stays dirty and is tried again after a pause (a lost manual server choice would come back as Automatic). */
  pthread_mutex_lock(&dm->lock);
  if(saved&&(!wrote||(failed&1)))dm->check_dirty=1;
  if((cdn&1)&&(!wrote||(failed&2)))dm->cdn_dirty|=1;
  if((cdn&2)&&(!wrote||(failed&4)))dm->cdn_dirty|=2;
  dm->updates_save_after=now_ms()+DL_SAVE_RETRY_MS;pthread_mutex_unlock(&dm->lock);}
 memory_free(saved);memory_free(ratings);memory_free(buf);
}
static void clear_admitted_update_locked(DownloadManager *dm,uint32_t appid){
 for(unsigned k=0;k<dm->installed_count;++k)if(dm->installed[k].appid==appid&&dm->installed[k].update_queued==2){
  dm->installed[k].update_queued=0;dm->check_dirty=1;}
}
static void note_update(Job *j,int update,GameUpdate data){
 if(atomic_load(j->cancel))return;
 DownloadManager *dm=j->dm;data.appid=j->appid;
 pthread_mutex_lock(&dm->lock);
 if(!atomic_load(j->cancel)){
  if(update==DL_UPDATE_UNKNOWN)++dm->check_failed;
  else for(unsigned i=0;i<dm->installed_count;++i){Installed *x=&dm->installed[i];
   if(x->appid!=j->appid||x->target_id!=j->target.id||x->state!=INSTALL_INSTALLED)continue;
   data.selected=x->estimate.selected&&update==DL_UPDATE_AVAILABLE;
   x->estimate=data;x->update=(uint8_t)update;if(update!=DL_UPDATE_AVAILABLE)x->update_queued=0;dm->check_dirty=1;
  }
  changed_locked(dm);
 }
 pthread_mutex_unlock(&dm->lock);
 diag_emit(DIAG_DOWNLOAD_STATE,DL_UPDATE_CHECKED,update);
 if(update==DL_UPDATE_AVAILABLE&&!data.download_known)diag_emit(DIAG_DOWNLOAD_STATE,DL_UPDATE_ESTIMATE_FAILED,0);
}
static uint64_t old_manifest(const InstallRecord *r,uint32_t depot){
 for(unsigned i=0;i<r->depot_count;++i)if(r->depots[i].depot_id==depot)return r->depots[i].manifest_gid;
 return 0;
}
static void update_delta(GameUpdate *data,uint64_t before,uint64_t after){
 if(before>INT64_MAX||after>INT64_MAX){data->disk_known=0;return;}
 int64_t d=(int64_t)after-(int64_t)before;
 if((d>0&&data->disk_delta>INT64_MAX-d)||(d<0&&data->disk_delta<INT64_MIN-d))data->disk_known=0;
 else data->disk_delta+=d;
}
static void targets_view(DownloadManager *dm){pthread_mutex_lock(&dm->lock);dm->targets_view=dm->targets;changed_locked(dm);pthread_mutex_unlock(&dm->lock);}
static void scan_installed(DownloadManager *dm){
 InstallScanEntry *v=memory_calloc(DOWNLOAD_INSTALLED_MAX,sizeof(*v));Installed *next=memory_calloc(DOWNLOAD_INSTALLED_MAX,sizeof(*next));unsigned n=0,k=0;
 if(!v||!next||install_scan(dm->targets.targets,dm->targets.count,v,DOWNLOAD_INSTALLED_MAX,&n)<0){memory_free(v);memory_free(next);return;}
 pthread_mutex_lock(&dm->lock);
 for(unsigned i=0;i<n&&k<DOWNLOAD_INSTALLED_MAX;++i){
  if(v[i].record!=0||v[i].state==INSTALL_NONE)continue;
  Installed x={.appid=v[i].appid,.target_id=v[i].target_id,.state=v[i].state,.build_id=v[i].build_id,.size=v[i].size_on_disk}; /* build_id from the scan's record read (O19) */
  const StorageTarget *t=storage_targets_find(&dm->targets,x.target_id);char game[STORAGE_PATH_MAX];
  pthread_mutex_unlock(&dm->lock); /* provider files read without the UI lock */
  if(t&&!install_game_dir(t->games,x.appid,game,sizeof(game))){
   /* Epic: EOS flags of the installed files for the details screen (epic-game.bin). */
   EpicInstallInfo *info=GAME_ID_PROVIDER(x.appid)==PROVIDER_EPIC?memory_alloc(sizeof(*info)):NULL;
   if(info){if(!epic_install_info_load(game,info))x.eos=info->eos?info->eos:0;memset(info,0,sizeof(*info));memory_free(info);}
   /* GOG: the same field carries GOG_INFO_GALAXY of gog-game.bin (DownloadAppState.epic_eos: "Galaxy" note). */
   GogInstallInfo *gi=GAME_ID_PROVIDER(x.appid)==PROVIDER_GOG?memory_alloc(sizeof(*gi)):NULL;
   if(gi){if(!gog_install_info_load(game,gi))x.eos=gi->flags&GOG_INFO_GALAXY;memset(gi,0,sizeof(*gi));memory_free(gi);}
   /* Steam: "Ścieżka Steam" of the L2 options (docs/STEAM_INSTALL_L2.md). */
   if(game_id_steam_appid(x.appid)){
    InstallOptions o;if(!install_options_load(game,&o))x.steam_path=(uint8_t)o.steam_path;
    InstallBranch saved;int rc=install_branch_load(game,&saved);
    if(!rc)strcpy(x.installed_branch,saved.name);
    x.choose_branch=rc<0||(!rc&&strcmp(saved.name,branch_locked(dm,x.appid)));
   }}
  pthread_mutex_lock(&dm->lock);
  for(unsigned m=0;m<dm->installed_count;++m)if(dm->installed[m].appid==x.appid&&dm->installed[m].target_id==x.target_id){if(!x.build_id)x.build_id=dm->installed[m].build_id;if(!x.choose_branch&&x.build_id==dm->installed[m].build_id){
    x.update=dm->installed[m].update;x.estimate=dm->installed[m].estimate;x.update_queued=dm->installed[m].update_queued;}}
  next[k++]=x;
 }
 memcpy(dm->installed,next,k*sizeof(*next));dm->installed_count=k;
 /* UI install table: every record seen (damaged ones included), published only when it changed. */
 if(!dm->scan_ready||dm->scan_view_count!=n||memcmp(dm->scan_view,v,n*sizeof(*v))){memcpy(dm->scan_view,v,n*sizeof(*v));dm->scan_view_count=n;++dm->scan_revision;}
 dm->scan_ready=1;changed_locked(dm);
 pthread_mutex_unlock(&dm->lock);
 memory_free(v);memory_free(next);
}
/* Records the build/update state of one installed game (download thread). */
static void note_installed(DownloadManager *dm,uint32_t appid,uint32_t target_id,uint32_t build_id,int update){
 pthread_mutex_lock(&dm->lock);int found=0;
 for(unsigned i=0;i<dm->installed_count;++i)if(dm->installed[i].appid==appid){found=1;if(build_id)dm->installed[i].build_id=build_id;if(update>=0){dm->installed[i].update=(uint8_t)update;memset(&dm->installed[i].estimate,0,sizeof(GameUpdate));dm->installed[i].update_queued=0;dm->check_dirty=1;}}
 /* A fresh install appears in the table at once (size follows with the next scan). */
 if(!found&&target_id&&dm->installed_count<DOWNLOAD_INSTALLED_MAX){
  dm->installed[dm->installed_count++]=(Installed){.appid=appid,.target_id=target_id,.state=INSTALL_INSTALLED,.build_id=build_id,.update=(uint8_t)(update>=0?update:DL_UPDATE_UNKNOWN)};
  /* ... and in the UI table (the next scan brings its size). */
  unsigned at=0;while(at<dm->scan_view_count&&!(dm->scan_view[at].appid==appid&&dm->scan_view[at].target_id==target_id))++at;
  if(at<DOWNLOAD_INSTALLED_MAX){InstallScanEntry *x=&dm->scan_view[at];if(at==dm->scan_view_count){memset(x,0,sizeof(*x));++dm->scan_view_count;}
   x->appid=appid;x->target_id=target_id;x->state=INSTALL_INSTALLED;x->build_id=build_id;x->record=0;x->updated_utc=now_utc();++dm->scan_revision;}
 }
 changed_locked(dm);pthread_mutex_unlock(&dm->lock);
}
/* Hot-plug refresh; recovery + scan on start and whenever the targets changed
 * (install_recover must not run while a session is open: only between jobs). */
static void storage_update(DownloadManager *dm,int force){
 pthread_mutex_lock(&dm->lock);dm->refreshing_storage=1;pthread_mutex_unlock(&dm->lock);
 uint32_t generation=dm->targets.generation;int first=!dm->targets.count;
 (void)storage_targets_refresh(&dm->targets);dm->last_refresh=now_ms();
 if(force||first||generation!=dm->targets.generation){
  unsigned actions=0;(void)install_recover(dm->targets.targets,dm->targets.count,&dm->stopping,&actions);
  if(actions)diag_emit(DIAG_DOWNLOAD_STATE,4211,clampi(actions));
  scan_installed(dm);
  /* Entries waiting for a drive retry at once when the drives changed. */
  pthread_mutex_lock(&dm->lock);
  for(unsigned i=0;i<dm->count;++i)if(dm->q[i].state==DL_STATE_WAITING&&dm->q[i].error==DL_ERR_STORAGE)dm->q[i].retry_at=0;
  pthread_mutex_unlock(&dm->lock);
 }
 targets_view(dm);
 pthread_mutex_lock(&dm->lock);dm->refreshing_storage=0;pthread_mutex_unlock(&dm->lock);
}
static int find_target(DownloadManager *dm,uint32_t id,StorageTarget *out){
 const StorageTarget *t=storage_targets_find(&dm->targets,id);if(!t){errno=ENODEV;return -1;}*out=*t;return 0;
}
static void status_failure(int status,JobResult *res){
 /* Absent or failing drives may come back (USB re-plugged): retry; others are permanent. */
 if(status==STORAGE_STATUS_ABSENT||status==STORAGE_STATUS_IO_ERROR||status==STORAGE_STATUS_NOT_WRITABLE)set_result(res,J_RETRY,DL_ERR_STORAGE,0);
 else if(status==STORAGE_STATUS_FULL)set_result(res,J_FAILED,DL_ERR_SPACE,0);
 else set_result(res,J_FAILED,DL_ERR_STORAGE,0);
}
static void storage_failure(Job *j,JobResult *res){status_failure(j->target.status,res);}
/* File system errors from install_store: classify and re-probe the drive. */
static void io_failure(Job *j,int e,JobResult *res){
 if(atomic_load(j->cancel)){set_result(res,J_ABORT,DL_ERR_NONE,0);return;}
 diag_emit(DIAG_DEPOT_FAILED,4207,e);
 if(e==ENOSPC){set_result(res,J_FAILED,DL_ERR_SPACE,0);return;}
 if(e==ENOMEM){set_result(res,J_RETRY,DL_ERR_MEMORY,0);return;}
 if(e==EBUSY){set_result(res,J_FAILED,DL_ERR_BUSY,0);return;}
 if(storage_target_probe(&j->target)){storage_failure(j,res);return;}
 set_result(res,J_FAILED,DL_ERR_IO,0);
}
static int probe_target(Job *j,JobResult *res){
 if(!storage_target_probe(&j->target))return 0;
 /* Removing or moving a game away is what frees a full drive (a move only reads the source, then removes it). */
 if(j->target.status==STORAGE_STATUS_FULL&&(j->op==DL_OP_UNINSTALL||j->op==DL_OP_MOVE))return 0;
 storage_failure(j,res);return -1;
}
/* Game of the install table -> target + folder (download thread). */
static int locate_installed(Job *j,JobResult *res){
 DownloadManager *dm=j->dm;uint32_t target=0;
 pthread_mutex_lock(&dm->lock);const Installed *x=installed_locked(dm,j->appid);if(x)target=x->target_id;pthread_mutex_unlock(&dm->lock);
 if(!target){set_result(res,J_FAILED,DL_ERR_NOT_INSTALLED,0);return -1;}
 if(find_target(dm,target,&j->target)){set_result(res,J_RETRY,DL_ERR_STORAGE,0);return -1;}
 if(probe_target(j,res))return -1;
 if(install_game_dir(j->target.games,j->appid,j->game,sizeof(j->game))){set_result(res,J_FAILED,DL_ERR_IO,0);return -1;}
 return 0;
}
static int prepare_game(Job *j,int reason,JobResult *res){
 if(!j->dm->prepare||j->dm->prepare(j->dm->prepare_ctx,j->appid,j->game,reason)==0)return 0;
 diag_emit(DIAG_DEPOT_FAILED,4214,reason);set_result(res,J_FAILED,DL_ERR_IO,0);return -1;
}
/* Space needed on the target beyond what install_store reserves: the console
 * keeps 50-60 GB of /data for itself (app_paths.h), extended storage keeps
 * STORAGE_EXT_RESERVE (storage_target_reserve; docs/EXTENDED_STORAGE.md). */
static uint64_t console_reserve(const StorageTarget *t){
#ifdef DOWNLOAD_MANAGER_TEST
 if(test_reserve&&t->kind==STORAGE_KIND_INTERNAL)return test_reserve;
#endif
 return storage_target_reserve(t);
}

/* ------------------------------------------------------------------ CDN servers */
/* Slot of a host the provider offers now (seen = now). A full list replaces the host seen longest ago that is neither the
 * manual choice nor the measured winner, so hosts of a new network or region always get a slot. CDN_HOST_COUNT = invalid name. */
static unsigned cdn_remember_locked(DownloadManager *dm,CdnView *v,const char *name){
 SettingsCdnHost host;if(settings_cdn_host(&host,name)||!host.host[0])return CDN_HOST_COUNT;
 uint64_t now=now_utc();unsigned i=0;while(i<v->count&&strcmp(v->hosts[i].host,host.host))++i;
 if(i==v->count){
  if(v->count<CDN_HOST_COUNT)++v->count;
  else{unsigned old=CDN_HOST_COUNT;
   for(unsigned k=0;k<v->count;++k){const CdnHost *h=&v->hosts[k];if(!strcmp(h->host,v->manual.host)||!strcmp(h->host,v->winner))continue;
    if(old==CDN_HOST_COUNT||h->seen<v->hosts[old].seen)old=k;}
   if(old==CDN_HOST_COUNT)return CDN_HOST_COUNT;
   i=old;dm->cdn_test_seen[i]=0;}
  memset(&v->hosts[i],0,sizeof(v->hosts[i]));memcpy(v->hosts[i].host,host.host,sizeof(host.host));dm->cdn_dirty|=2;
 }
 if(now<v->hosts[i].seen||now-v->hosts[i].seen>=3600u){v->hosts[i].seen=now;dm->cdn_dirty|=2;}   /* hour steps: no save per job */
 return i;
}
static void cdn_discover(DownloadManager *dm,unsigned p,const char *name){
 pthread_mutex_lock(&dm->lock);CdnView *v=&dm->cdn[p];unsigned before=v->count;
 cdn_remember_locked(dm,v,name);if(before!=v->count)changed_locked(dm);
 pthread_mutex_unlock(&dm->lock);
}
static void cdn_invalidate(DownloadManager *dm,unsigned p,const char *host){
 pthread_mutex_lock(&dm->lock);CdnView *v=&dm->cdn[p];int active=v->winner[0]&&!strcasecmp(v->winner,host);
 if(active){v->winner[0]=0;v->tested=0;}
 for(unsigned i=0;i<v->count;++i)if(!strcasecmp(v->hosts[i].host,host)&&v->hosts[i].bytes_per_second){
  v->hosts[i].bytes_per_second=0;active=1;break;}
 if(active){dm->cdn_dirty|=2;changed_locked(dm);diag_emit(DIAG_DEPOT_FAILED,DL_CDN_FALLBACK,0);}
 pthread_mutex_unlock(&dm->lock);
}
typedef uint32_t (*CdnSample)(void *ctx,unsigned i,unsigned ms);
static void cdn_rank(Job *j,unsigned p,const SettingsCdnHost *hosts,unsigned count,CdnSample probe,void *ctx,
                     char manual[128],char automatic[128]){
 DownloadManager *dm=j->dm;CdnView *v=&dm->cdn[p];uint64_t now=now_utc();int forced=dm->cdn_test_until!=0;
 unsigned distinct=0;int winner_available=0;uint32_t best=0;char winner[128]="";unsigned measured=0;
 uint64_t end=forced?dm->cdn_test_until:now_ms()+CDN_TEST_CANDIDATES*DL_CDN_PROBE_MS;
 pthread_mutex_lock(&dm->lock);
 for(unsigned i=0;i<count;++i){if(!hosts[i].host[0])continue;
  cdn_remember_locked(dm,v,hosts[i].host);
  int dup=0;for(unsigned k=0;k<i;++k)dup|=!strcmp(hosts[k].host,hosts[i].host);if(!dup)++distinct;
  winner_available|=v->winner[0]&&!strcmp(v->winner,hosts[i].host);
 }
 int fresh=v->tested&&now>=v->tested&&now-v->tested<(v->winner[0]?CDN_TEST_TTL:60u);
 int test=forced||(distinct>1&&!(fresh&&(winner_available||!v->winner[0])));
 memcpy(manual,v->manual.host,128);if(fresh&&winner_available)memcpy(automatic,v->winner,128);else automatic[0]=0;
 pthread_mutex_unlock(&dm->lock);
 if(!test)return;
 for(unsigned i=0;i<count&&!atomic_load(j->cancel);++i){
  if(!hosts[i].host[0])continue;
  int dup=0;for(unsigned k=0;k<i;++k)dup|=!strcmp(hosts[k].host,hosts[i].host);if(dup)continue;
  uint64_t at=now_ms();if(at>=end||(!forced&&measured==CDN_TEST_CANDIDATES))break;
  if(forced){
   pthread_mutex_lock(&dm->lock);unsigned k=cdn_remember_locked(dm,v,hosts[i].host);pthread_mutex_unlock(&dm->lock);
   if(k>=CDN_HOST_COUNT||dm->cdn_test_seen[k])continue;
   dm->cdn_test_seen[k]=1;
  }
  unsigned budget=(unsigned)(end-at),ms=budget<DL_CDN_PROBE_MS?budget:DL_CDN_PROBE_MS;
  uint32_t rate=probe(ctx,i,ms);++measured;
  pthread_mutex_lock(&dm->lock);unsigned k=cdn_remember_locked(dm,v,hosts[i].host);
  if(k<CDN_HOST_COUNT)v->hosts[k].bytes_per_second=rate;dm->cdn_dirty|=2;changed_locked(dm);pthread_mutex_unlock(&dm->lock);
  if(rate>best){best=rate;memcpy(winner,hosts[i].host,sizeof(winner));}
 }
 if(!measured||atomic_load(j->cancel))return;
 pthread_mutex_lock(&dm->lock);
 /* The explicit test may visit several packages. Keep the fastest measurement of this test. */
 uint32_t previous=0;
 if(forced&&v->tested)for(unsigned i=0;i<v->count;++i)if(!strcmp(v->hosts[i].host,v->winner))previous=v->hosts[i].bytes_per_second;
 if(!forced||best>=previous){memcpy(v->winner,winner,128);v->tested=now;}
 if(best)memcpy(automatic,winner,128);
 dm->cdn_dirty|=2;changed_locked(dm);pthread_mutex_unlock(&dm->lock);
 diag_emit(DIAG_DEPOT_STAGE,DL_CDN_TESTED,(int)measured);
}
static const char *steam_server_name(const SteamCdnServer *s){return s->vhost[0]?s->vhost:s->host;}
static void steam_cdn_order(Job *j,const char *manual,const char *automatic){
 unsigned n=0;j->cdn_preferred=0;
 for(unsigned pass=0;pass<2;++pass){
  const char *name=pass?automatic:manual;if(!*name||(pass&&!strcasecmp(manual,automatic)))continue;
  /* Only an HTTPS host goes first (the CDN client speaks HTTPS only; others stay a last resort in pick_server). */
  for(unsigned i=0;i<j->server_count;++i)if(j->servers[i].https&&!strcasecmp(name,steam_server_name(&j->servers[i]))){j->cdn_order[n++]=i;break;}
 }
 j->cdn_preferred=n;
 for(unsigned i=0;i<j->server_count;++i){int known=0;for(unsigned k=0;k<n;++k)known|=j->cdn_order[k]==i;if(!known)j->cdn_order[n++]=i;}
}
static int servers_load(Job *j,JobResult *res){
 if(j->have_servers&&j->server_count)return 0;
 CmRequest r;memset(&r,0,sizeof(r));r.op=CM_SERVERS;r.servers=j->servers;
 int rc=cm_call(j->dm,j->owner,&r,j->cancel);
 if(!rc&&!r.count)rc=STEAM_IO_NOT_FOUND;
 if(cm_result(j->cancel,rc,r.eresult,DL_ERR_CDN,0,res))return -1;
 j->server_count=r.count>STEAM_CDN_SERVERS_MAX?STEAM_CDN_SERVERS_MAX:r.count;memset(j->sstate,0,sizeof(j->sstate));j->have_servers=1;++j->server_loads;
 CdnView *v=&j->dm->cdn[PROVIDER_STEAM];char manual[128],automatic[128]={0};uint64_t time=now_utc();
 pthread_mutex_lock(&j->dm->lock);memcpy(manual,v->manual.host,128);
 if(v->tested&&time>=v->tested&&time-v->tested<CDN_TEST_TTL)memcpy(automatic,v->winner,128);
 pthread_mutex_unlock(&j->dm->lock);
 for(unsigned i=0;i<j->server_count;++i)if(j->servers[i].https)cdn_discover(j->dm,PROVIDER_STEAM,steam_server_name(&j->servers[i]));   /* choices: HTTPS hosts */
 steam_cdn_order(j,manual,automatic);
 diag_emit(DIAG_DEPOT_STAGE,31,(int)j->server_count);
 return 0;
}
/* First usable server starting at prefer (spreads fetchers over servers). */
static int pick_server(const Job *j,unsigned prefer){
 uint64_t now=now_ms();
 if(j->server_count){unsigned at=prefer%j->server_count;
  if(at<j->cdn_preferred&&j->servers[j->cdn_order[at]].https&&j->sstate[j->cdn_order[at]].down_until<=now)return (int)j->cdn_order[at];}
 /* The CDN client only speaks HTTPS: hosts that did not declare HTTPS support
  * are tried only while no HTTPS host is usable. */
 for(int pass=0;pass<2;++pass)for(unsigned k=0;k<j->server_count;++k){unsigned i=j->cdn_order[(prefer+k)%j->server_count];
  if((j->servers[i].https!=0)==(pass==0)&&j->sstate[i].down_until<=now)return (int)i;}
 return -1;
}
static unsigned soonest_server_ms(const Job *j){
 uint64_t now=now_ms(),best=UINT64_MAX;
 for(unsigned i=0;i<j->server_count;++i)if(j->sstate[i].down_until<best)best=j->sstate[i].down_until;
 return best==UINT64_MAX||best<=now?0:(unsigned)(best-now>DL_RETRY_MAX_MS?DL_RETRY_MAX_MS:best-now);
}
/* retry_after: seconds from Retry-After (503/429) or 0. Consecutive failures
 * mark a server down for a while; requests then go to the next server. */
static void server_failed(Job *j,unsigned i,unsigned retry_after){
 if(i>=j->server_count)return;cdn_invalidate(j->dm,PROVIDER_STEAM,steam_server_name(&j->servers[i]));ServerState *s=&j->sstate[i];uint64_t now=now_ms();++j->rotation;
 if(retry_after){s->down_until=now+(uint64_t)retry_after*1000u;s->fails=0;diag_emit(DIAG_DEPOT_FAILED,4208,(int)retry_after);return;}
 if(++s->fails>=DL_SERVER_FAILS){uint64_t down=(uint64_t)retry_base_ms*12u;if(down>DL_SERVER_DOWN_MS)down=DL_SERVER_DOWN_MS;
  s->down_until=now+down;s->fails=0;diag_emit(DIAG_DEPOT_FAILED,4208,(int)(down/1000u));}
}
static SteamCdn *cdn_open(const Job *j,unsigned i,atomic_int *cancel){
 SteamCdn *c=steam_cdn_create(&j->servers[i],cancel);
#ifdef DOWNLOAD_MANAGER_TEST
 if(c&&j->servers[i].cell_id){unsigned t=cdn_test_timeout?cdn_test_timeout:10000;steam_cdn_test_configure(c,j->servers[i].cell_id,t,t,t*3);}
#endif
 return c;
}
static void cdn_discover_url(DownloadManager *dm,unsigned p,const char *url){
 if(strncmp(url,"https://",8))return;
 const char *start=url+8,*slash=strchr(start,'/');size_t n=slash?(size_t)(slash-start):strlen(start);
 if(!n||n>=SETTINGS_CDN_HOST_BYTES)return;char host[SETTINGS_CDN_HOST_BYTES];memcpy(host,start,n);host[n]=0;
 cdn_discover(dm,p,host);
}
typedef struct {Job *job;const char *path;} SteamSample;
static uint32_t steam_sample(void *ctx,unsigned i,unsigned ms){
 SteamSample *s=ctx;SteamCdn *c=cdn_open(s->job,i,s->job->cancel);
 uint32_t rate=steam_cdn_probe(c,s->path,ms);steam_cdn_destroy(c);return rate;
}
/* The chunk a Steam sample downloads: depot, SHA-1 and compressed size only (no manifest kept while looking for it). */
typedef struct {uint32_t depot,size;unsigned char sha[20];} SteamProbeChunk;
static void steam_measure(Job *j,const SteamProbeChunk *pc){
 if(!pc->depot||!j->server_count)return;
 char path[96],manual[128],automatic[128];
 if(steam_cdn_chunk_path(pc->depot,pc->sha,path,sizeof(path)))return;
 SettingsCdnHost hosts[STEAM_CDN_SERVERS_MAX]={0};
 for(unsigned i=0;i<j->server_count;++i)if(j->servers[i].https)(void)settings_cdn_host(&hosts[i],steam_server_name(&j->servers[i]));
 SteamSample sample={j,path};cdn_rank(j,PROVIDER_STEAM,hosts,j->server_count,steam_sample,&sample,manual,automatic);
 steam_cdn_order(j,manual,automatic);if(j->cdn_preferred)j->rotation=0;
}
static size_t memory_headroom(void){
 MemoryStats m;memory_stats(&m);uint64_t free=APP_MEMORY_LIMIT>m.current?APP_MEMORY_LIMIT-m.current:0;
 return free>DL_MEMORY_RESERVE?(size_t)(free-DL_MEMORY_RESERVE):0;
}
static int depot_key(Job *j,DepotWork *w,JobResult *res){
 if(w->have_key)return 0;
 CmRequest r;memset(&r,0,sizeof(r));r.op=CM_DEPOT_KEY;r.appid=j->appid;r.info=j->info;r.depot=w->depot_id;
 int rc=cm_call(j->dm,j->owner,&r,j->cancel);
 if(!rc){memcpy(w->key,r.key,32);w->have_key=1;}
 wipe(r.key,sizeof(r.key));
 return cm_result(j->cancel,rc,r.eresult,DL_ERR_NOT_OWNED,1,res);
}
static int manifest_code(Job *j,DepotWork *w,JobResult *res){
 if(w->have_code&&now_ms()-w->code_at<DL_CODE_TTL_MS)return 0;
 CmRequest r;memset(&r,0,sizeof(r));r.op=CM_MANIFEST_CODE;r.appid=j->appid;r.info=j->info;r.containing=w->containing;r.depot=w->depot_id;r.gid=w->gid;
 r.branch=w->public_manifest?NULL:j->branch;
 int rc=cm_call(j->dm,j->owner,&r,j->cancel);
 if(!rc&&!r.code)rc=STEAM_IO_PROTOCOL,r.eresult=r.eresult>1?r.eresult:15; /* code 0: Steam refused */
 if(!rc){w->code=r.code;w->code_at=now_ms();w->have_code=1;}
 wipe(&r.code,sizeof(r.code));
 return cm_result(j->cancel,rc,r.eresult,DL_ERR_NOT_OWNED,0,res);
}
/* Manifest via CDN with server failover; a request code older than 5 min or
 * refused (401/403/404/410) is fetched again once per attempt cycle. */
static int fetch_manifest(Job *j,DepotWork *w,JobResult *res){
 SteamCdn *cdn=NULL;int current=-1,refreshed=0,transport=0;unsigned attempts=0,bad=0;
 set_phase(j,DL_PHASE_MANIFEST);
 /* L2 (docs/STEAM_INSTALL_L2.md section 5): a very large manifest (Playden: > 16 MB) and its model need managed memory the
  * cover cache may hold - shrunk first when the headroom is below the manifest limit (restored when the job ends). */
 if(memory_headroom()<STEAM_MANIFEST_MAX_BYTES)shrink_covers(j);
 for(;;){
  if(atomic_load(j->cancel)){set_result(res,J_ABORT,DL_ERR_NONE,0);break;}
  if(j->manifest_deadline&&now_ms()>=j->manifest_deadline){set_result(res,J_RETRY,DL_ERR_NETWORK,0);break;}   /* Test servers: budget spent */
  if(manifest_code(j,w,res))break;
  int i=pick_server(j,attempts);
  if(i<0){set_result(res,J_RETRY,transport?DL_ERR_NETWORK:DL_ERR_CDN,soonest_server_ms(j));break;}
  if(i!=current){steam_cdn_destroy(cdn);cdn=cdn_open(j,(unsigned)i,j->cancel);current=cdn?i:-1;if(!cdn){set_result(res,J_RETRY,DL_ERR_MEMORY,0);break;}}
  steam_cdn_set_deadline(cdn,j->manifest_deadline);
  char path[160];unsigned char *body=NULL;size_t size=0,limit=memory_headroom();int status=0;
  if(limit>STEAM_MANIFEST_MAX_BYTES)limit=STEAM_MANIFEST_MAX_BYTES;
  if(j->manifest_cap&&limit>j->manifest_cap)limit=j->manifest_cap;
  if(limit<65536u){set_result(res,J_RETRY,DL_ERR_MEMORY,0);break;}
  if(steam_cdn_manifest_path(w->depot_id,w->gid,w->code,path,sizeof(path))){set_result(res,J_FAILED,DL_ERR_INTERNAL,0);break;}
  int rc=steam_cdn_get(cdn,path,limit,&body,&size,&status);wipe(path,sizeof(path));
  if(!rc&&status>=200&&status<300){
   int prc=steam_manifest_parse(body,size,w->key,&w->manifest);memory_free(body);
   if(!prc&&(w->manifest.depot_id!=w->depot_id||w->manifest.gid!=w->gid)){steam_manifest_free(&w->manifest);prc=STEAM_IO_PROTOCOL;}
   if(!prc){w->have_manifest=1;w->stored=0;j->sstate[i].fails=0;steam_cdn_destroy(cdn);return 0;}
   diag_emit(DIAG_DEPOT_FAILED,4205,prc);
   if(prc==STEAM_IO_LIMIT){set_result(res,J_RETRY,DL_ERR_MEMORY,0);break;}
   server_failed(j,(unsigned)i,0);
   if(++bad>=3){set_result(res,J_FAILED,DL_ERR_MANIFEST,0);break;}
   ++attempts;continue;
  }
  memory_free(body);
  if(rc){
   if(atomic_load(j->cancel)){set_result(res,J_ABORT,DL_ERR_NONE,0);break;}
   if(j->manifest_deadline&&now_ms()>=j->manifest_deadline){set_result(res,J_RETRY,DL_ERR_NETWORK,0);break;}   /* our budget, not the server's fault */
   diag_emit(DIAG_DEPOT_FAILED,4205,rc);
   if(rc==STEAM_IO_LIMIT){
    if(limit<STEAM_MANIFEST_MAX_BYTES)set_result(res,J_RETRY,DL_ERR_MEMORY,0);else set_result(res,J_FAILED,DL_ERR_MANIFEST,0);
    break;}
   server_failed(j,(unsigned)i,0);steam_cdn_destroy(cdn);cdn=NULL;current=-1;transport=1;
  }else{
   transport=0;
   diag_emit(DIAG_DEPOT_FAILED,4203,status>0&&status<1000?status:0);
   if((status==401||status==403||status==404||status==410)&&!refreshed){w->have_code=0;refreshed=1;continue;}
   unsigned ra=steam_cdn_retry_after(cdn);
   server_failed(j,(unsigned)i,status==429||status==503?(ra?ra:retry_base_ms/1000u+1u):0);
   if(status==401||status==403||status==404||status==410){if(++bad>=3){set_result(res,status==404||status==410?J_FAILED:J_RETRY,status==404||status==410?DL_ERR_MANIFEST:DL_ERR_CDN,0);break;}}
  }
  if(++attempts>=3u*(j->server_count?j->server_count:1u)+3u){set_result(res,J_RETRY,rc?DL_ERR_NETWORK:DL_ERR_CDN,0);break;}
 }
 steam_cdn_destroy(cdn);return -1;
}

/* ------------------------------------------------------------------ chunk pipeline
 * Fetchers (one keep-alive CDN connection each) download compressed chunks
 * into fetch buffers; processors decrypt them in place, decompress into output
 * buffers and check size, Adler-32 and SHA-1 (steam_chunk_process_inplace);
 * the download thread queues chunk indices, writes verified results into the
 * install session (it alone touches the session) and does the failure and
 * server accounting. Everything is bounded: one fetch buffer per fetcher plus
 * a spare, one output buffer per processor plus a spare, DL_TODO queued chunk
 * indices and DL_RESULTS results. A slow LZMA chunk holds one processor; the
 * fetchers go on while fetch buffers are free, the disk write (and its
 * batched fsync) overlaps both. Buffers fit the largest chunk the session
 * still downloads. */
#define DL_TODO 256u
#define DL_FETCH_MAX (DOWNLOAD_CONNECTIONS+1u)
#define DL_OUT_MAX (DOWNLOAD_PROCESSORS+1u)
#define DL_RESULTS (DL_FETCH_MAX+DL_OUT_MAX+2u)
#define DL_PAGE (16u*1024u)              /* mapped-buffer rounding in the memory estimate */
/* Fetchers take contiguous file runs in chunk-index order. In a pass without
 * retries each open partial file has an in-flight chunk, except for the one
 * run that may continue into the queue. */
_Static_assert(INSTALL_STAGING_FDS >= DL_RESULTS+1u, "staging descriptors must cover the pipeline");
typedef struct {uint32_t chunk;SteamChunkRef ref;} Todo;
enum {B_FREE=0,B_FETCHING=1,B_FETCHED=2,B_PROCESSING=3};
typedef struct {unsigned char *data;int state,server;uint32_t chunk;SteamChunkRef ref;size_t size;uint64_t seq;} FetchBuf;
typedef struct {uint32_t chunk;SteamChunkRef ref;int rc,status,processed,server,out;unsigned retry_after;} Result;
typedef struct Pool Pool;
typedef struct {Pool *pool;pthread_t thread;int started;SteamCdn *cdn;int server;unsigned gen;int want;} Fetcher;
typedef struct {Pool *pool;pthread_t thread;int started;} Processor;
struct Pool {
 pthread_mutex_t lock;pthread_cond_t work,done;int quit;atomic_int cancel;
 Fetcher f[DOWNLOAD_CONNECTIONS];unsigned fetchers;Processor pr[DOWNLOAD_PROCESSORS];unsigned processors;
 FetchBuf fb[DL_FETCH_MAX];unsigned fbn;unsigned char *out[DL_OUT_MAX];int out_busy[DL_OUT_MAX];unsigned outn;
 Todo todo[DL_TODO];unsigned todo_head,todo_count;Result res[DL_RESULTS];unsigned res_head,res_count;
 unsigned fetching,inflight;          /* inflight: taken from the queue, result not consumed yet */
 unsigned gen;uint64_t seq;           /* gen: server list generation (indices name new hosts after a reload) */
 const Job *job;uint32_t depot;const unsigned char *key;size_t comp_cap,out_cap;
};
static void push_result_locked(Pool *p,const Result *r){p->res[(p->res_head+p->res_count++)%DL_RESULTS]=*r;pthread_cond_broadcast(&p->done);}
static void *fetcher_main(void *arg){
 Fetcher *f=arg;Pool *p=f->pool;
 pthread_mutex_lock(&p->lock);
 for(;;){
  int b=-1;
  while(!p->quit){
   b=-1;if(f->want>=0&&p->todo_count&&p->inflight<DL_RESULTS)for(unsigned i=0;i<p->fbn&&b<0;++i)if(p->fb[i].state==B_FREE)b=(int)i;
   if(b>=0)break;
   pthread_cond_wait(&p->work,&p->lock);
  }
  if(p->quit)break;
  Todo t=p->todo[p->todo_head];p->todo_head=(p->todo_head+1)%DL_TODO;--p->todo_count;
  FetchBuf *x=&p->fb[b];int want=f->want;x->state=B_FETCHING;x->chunk=t.chunk;x->ref=t.ref;x->server=want;++p->inflight;++p->fetching;
  int reconnect=f->server!=want||f->gen!=p->gen||!f->cdn;f->gen=p->gen;
  pthread_mutex_unlock(&p->lock);
  int rc=0,status=0,processed=0;unsigned ra=0;size_t size=0;
  if(reconnect){steam_cdn_destroy(f->cdn);f->cdn=cdn_open(p->job,(unsigned)want,&p->cancel);f->server=f->cdn?want:-1;}
  if(!f->cdn)rc=STEAM_IO_LIMIT;
  else{
   char path[128];
   if(steam_cdn_chunk_path(p->depot,t.ref.sha,path,sizeof(path)))rc=STEAM_IO_PROTOCOL;
   else rc=steam_cdn_get_into(f->cdn,path,x->data,t.ref.size_compressed,&size,&status);
   if(!rc&&status>=200&&status<300&&size!=t.ref.size_compressed){processed=1;rc=STEAM_IO_PROTOCOL;}
   ra=steam_cdn_retry_after(f->cdn);
   /* A broken connection is replaced on the next request (fresh TLS). */
   if(rc&&!processed){steam_cdn_destroy(f->cdn);f->cdn=NULL;f->server=-1;}
  }
  pthread_mutex_lock(&p->lock);--p->fetching;
  if(!rc&&status>=200&&status<300){x->size=size;x->state=B_FETCHED;x->seq=++p->seq;}
  else{Result r={t.chunk,t.ref,rc,status,processed,want,-1,ra};x->state=B_FREE;push_result_locked(p,&r);}
  pthread_cond_broadcast(&p->work);
 }
 pthread_mutex_unlock(&p->lock);
 steam_cdn_destroy(f->cdn);f->cdn=NULL;return NULL;
}
static void *processor_main(void *arg){
 Processor *w=arg;Pool *p=w->pool;
 pthread_mutex_lock(&p->lock);
 for(;;){
  int b=-1,o=-1;
  while(!p->quit){
   b=-1;o=-1;
   for(unsigned i=0;i<p->fbn;++i)if(p->fb[i].state==B_FETCHED&&(b<0||p->fb[i].seq<p->fb[b].seq))b=(int)i;   /* oldest first */
   for(unsigned i=0;i<p->outn&&o<0;++i)if(!p->out_busy[i])o=(int)i;
   if(b>=0&&o>=0)break;
   pthread_cond_wait(&p->work,&p->lock);
  }
  if(p->quit)break;
  FetchBuf *x=&p->fb[b];x->state=B_PROCESSING;p->out_busy[o]=1;
  pthread_mutex_unlock(&p->lock);
  int rc=steam_chunk_process_inplace(x->data,x->size,p->key,&x->ref,p->out[o]);
  pthread_mutex_lock(&p->lock);
  Result r={x->chunk,x->ref,rc,200,1,x->server,rc?-1:o,0};if(rc)p->out_busy[o]=0;
  x->state=B_FREE;push_result_locked(p,&r);pthread_cond_broadcast(&p->work);
 }
 pthread_mutex_unlock(&p->lock);return NULL;
}
static void pool_stop(Pool *p){
 pthread_mutex_lock(&p->lock);p->quit=1;pthread_cond_broadcast(&p->work);pthread_mutex_unlock(&p->lock);
 for(unsigned i=0;i<p->fetchers;++i)if(p->f[i].started)pthread_join(p->f[i].thread,NULL);
 for(unsigned i=0;i<p->processors;++i)if(p->pr[i].started)pthread_join(p->pr[i].thread,NULL);
 for(unsigned i=0;i<p->fbn;++i){memory_free(p->fb[i].data);p->fb[i].data=NULL;}
 for(unsigned i=0;i<p->outn;++i){memory_free(p->out[i]);p->out[i]=NULL;}
 pthread_cond_destroy(&p->work);pthread_cond_destroy(&p->done);pthread_mutex_destroy(&p->lock);
}
/* Sizes the pipeline: as many fetchers/processors as configured, the buffer
 * budget and the memory headroom allow (spare buffers go first, then
 * processors and fetchers; one of each at least, when that fits). Buffers fit
 * the largest chunk the session still downloads: the plan's downloads plus
 * reused chunks the session converted (unreadable source, redo). */
static int pool_start(Pool *p,const Job *j,const DepotWork *w,InstallSession *s,JobResult *res){
 memset(p,0,sizeof(*p));atomic_init(&p->cancel,0);p->job=j;p->depot=w->depot_id;p->key=w->key;
 const SteamManifest *m=&w->manifest;size_t comp=0,orig=0;uint32_t cursor=0,c=0;
 while(install_session_next(s,&cursor,&c)==1){
  if(m->chunks[c].size_compressed>comp)comp=m->chunks[c].size_compressed;if(m->chunks[c].size_original>orig)orig=m->chunks[c].size_original;}
 if(!comp)comp=16;if(!orig)orig=16;
 size_t room=memory_headroom(),budget=DOWNLOAD_BUFFER_BUDGET,limit=room<budget?room:budget,cost_c=comp+DL_PAGE,cost_o=orig+DL_PAGE;
 unsigned conn=j->dm->connections,proc=j->dm->processors,spare_f=1,spare_o=1;if(proc>conn)proc=conn;
 for(;;){
  if((size_t)(conn+spare_f)*cost_c+(size_t)(proc+spare_o)*cost_o<=limit)break;
  if(spare_o){spare_o=0;continue;}
  if(spare_f){spare_f=0;continue;}
  if(conn==1&&proc==1){set_result(res,J_RETRY,DL_ERR_MEMORY,0);return -1;}
  if(proc>1&&proc*2>=conn)--proc;else --conn;
 }
 if(pthread_mutex_init(&p->lock,NULL)){set_result(res,J_RETRY,DL_ERR_INTERNAL,0);return -1;}
 if(pthread_cond_init(&p->work,NULL)){pthread_mutex_destroy(&p->lock);set_result(res,J_RETRY,DL_ERR_INTERNAL,0);return -1;}
 if(pthread_cond_init(&p->done,NULL)){pthread_cond_destroy(&p->work);pthread_mutex_destroy(&p->lock);set_result(res,J_RETRY,DL_ERR_INTERNAL,0);return -1;}
 p->comp_cap=comp;p->out_cap=orig;
 for(unsigned i=0;i<conn+spare_f;++i){if(!(p->fb[i].data=memory_alloc(comp)))break;p->fbn=i+1;}
 for(unsigned i=0;i<proc+spare_o;++i){if(!(p->out[i]=memory_alloc(orig)))break;p->outn=i+1;}
 if(!p->fbn||!p->outn){pool_stop(p);set_result(res,J_RETRY,DL_ERR_MEMORY,0);return -1;}
 if(conn>p->fbn)conn=p->fbn;if(proc>p->outn)proc=p->outn;
 pthread_attr_t attr;int attr_ok=!pthread_attr_init(&attr);if(attr_ok)(void)pthread_attr_setstacksize(&attr,DL_FETCH_STACK);
 for(unsigned i=0;i<proc;++i){Processor *x=&p->pr[i];x->pool=p;
  if(pthread_create(&x->thread,attr_ok?&attr:NULL,processor_main,x))break;x->started=1;p->processors=i+1;}
 for(unsigned i=0;p->processors&&i<conn;++i){Fetcher *f=&p->f[i];f->pool=p;f->server=-1;f->want=-1;
  if(pthread_create(&f->thread,attr_ok?&attr:NULL,fetcher_main,f))break;f->started=1;p->fetchers=i+1;}
 if(attr_ok)pthread_attr_destroy(&attr);
 if(!p->fetchers||!p->processors){pool_stop(p);set_result(res,J_RETRY,DL_ERR_MEMORY,0);return -1;}
 return 0;
}
/* Backoff/failure accounting for one failed fetch or chunk. */
static void fetch_failed(Job *j,const Result *r,unsigned *corrupt){
 int emit=j->diag_failures<DL_DIAG_FAILURES;if(emit)++j->diag_failures;
 if(r->processed&&r->rc){++*corrupt;if(emit)diag_emit(DIAG_DEPOT_FAILED,4204,r->rc);server_failed(j,(unsigned)r->server,0);return;}
 if(r->rc){if(emit&&r->rc!=STEAM_IO_CANCELLED)diag_emit(DIAG_DEPOT_FAILED,4201,r->rc);server_failed(j,(unsigned)r->server,0);return;}
 int s=r->status;if(emit)diag_emit(DIAG_DEPOT_FAILED,4203,s>0&&s<1000?s:0);
 server_failed(j,(unsigned)r->server,s==429||s==503?(r->retry_after?r->retry_after:retry_base_ms/1000u+1u):0);
}
/* Downloads every chunk still missing in the session. 0 all stored, -1 res set. */
static int session_download(Job *j,DepotWork *w,InstallSession *s,JobResult *res){
 Pool pool;if(pool_start(&pool,j,w,s,res))return -1;
 Pool *p=&pool;uint32_t cursor=0;int exhausted=0,failed=0;unsigned stalls=0,stored_in_pass=0,corrupt=0;
 Result batch[DL_RESULTS];
 for(;;){
  if(atomic_load(j->cancel)&&!failed){set_result(res,J_ABORT,DL_ERR_NONE,0);failed=1;}
  if(failed){atomic_store(&p->cancel,1);break;}
  /* Each fetcher keeps its server (one keep-alive connection); failures rotate. */
  int usable=pick_server(j,0)>=0;Todo add[DL_TODO];unsigned n_add=0;
  pthread_mutex_lock(&p->lock);unsigned room=DL_TODO-p->todo_count;pthread_mutex_unlock(&p->lock);
  while(!exhausted&&n_add<room){uint32_t c=0;if(install_session_next(s,&cursor,&c)!=1){exhausted=1;break;}
   const SteamChunkRef *ref=&w->manifest.chunks[c];
   if(ref->size_compressed>p->comp_cap||ref->size_original>p->out_cap){failed=1;set_result(res,J_FAILED,DL_ERR_INTERNAL,0);break;}
   add[n_add].chunk=c;add[n_add++].ref=*ref;}
  pthread_mutex_lock(&p->lock);
  for(unsigned i=0;i<n_add;++i)p->todo[(p->todo_head+p->todo_count++)%DL_TODO]=add[i];
  for(unsigned i=0;i<p->fetchers;++i)p->f[i].want=usable?pick_server(j,(j->cdn_preferred?0:i)+j->rotation):-1;
  pthread_cond_broadcast(&p->work);
  if(!p->res_count&&!failed)timed_wait(&p->done,&p->lock,200);
  unsigned n=0;while(p->res_count){batch[n++]=p->res[p->res_head];p->res_head=(p->res_head+1)%DL_RESULTS;--p->res_count;}
  pthread_mutex_unlock(&p->lock);
  /* Group ready writes by file and offset. Leave failed results in place for
   * server accounting and keep the pipeline moving past slow or failed chunks. */
  for(unsigned i=1;i<n;++i){
   Result r=batch[i];if(r.out<0)continue;unsigned at=i;
   while(at&&batch[at-1].out>=0&&batch[at-1].chunk>r.chunk){batch[at]=batch[at-1];--at;}
   batch[at]=r;
  }
  for(unsigned i=0;i<n;++i){
   const Result *r=&batch[i];
   if(!failed&&!r->rc&&r->out>=0){
    /* steam_chunk_process checked SHA-1: the store marks the chunk verified (no re-hash at commit). */
    if(install_session_write_verified(s,r->chunk,p->out[r->out],r->ref.size_original)){
     int e=errno;
     /* A chunk the store refuses as damaged is fetched again; anything else stops. */
     if(e==EBADMSG){++corrupt;server_failed(j,(unsigned)r->server,0);}
     else{io_failure(j,e,res);failed=1;}
    }else{
     j->dl_done+=r->ref.size_compressed;j->rate_bytes+=r->ref.size_compressed;j->write_done+=r->ref.size_original;++stored_in_pass;
     if((unsigned)r->server<j->server_count)j->sstate[r->server].fails=0;
    }
   }else if(!failed)fetch_failed(j,r,&corrupt);
   pthread_mutex_lock(&p->lock);if(r->out>=0)p->out_busy[r->out]=0;--p->inflight;pthread_cond_broadcast(&p->work);pthread_mutex_unlock(&p->lock);
  }
  publish(j,0);
  if(failed)continue;
  pthread_mutex_lock(&p->lock);unsigned busy=p->inflight+p->todo_count,fetching=p->fetching;pthread_mutex_unlock(&p->lock);
  if(!busy&&exhausted){
   InstallProgress pr;install_session_progress(s,&pr);
   if(!pr.chunks_download_left)break;
   /* end of a pass: chunks that failed are retried in the next one */
   stalls=stored_in_pass?0:stalls+1;
   if(stalls>=DL_STALL_PASSES){set_result(res,J_RETRY,corrupt?DL_ERR_CDN:DL_ERR_NETWORK,0);failed=1;continue;}
   cursor=0;exhausted=0;stored_in_pass=0;++j->rotation;continue;
  }
  if(!usable&&!fetching){
   /* Every server is down (fetchers idle): refresh the list once, then back off. */
   unsigned wait=soonest_server_ms(j);
   if(j->server_loads<2){j->have_servers=0;if(servers_load(j,res)){failed=1;continue;}
    pthread_mutex_lock(&p->lock);++p->gen;pthread_mutex_unlock(&p->lock);continue;}
   if(wait>30000u||!wait){set_result(res,J_RETRY,DL_ERR_NETWORK,wait?wait:retry_base_ms);failed=1;continue;}
   uint64_t until=now_ms()+wait;while(now_ms()<until&&!atomic_load(j->cancel))usleep(50000);
  }
 }
 pool_stop(p);
 publish(j,1);
 return failed?-1:0;
}

/* ------------------------------------------------------------------ sessions */
static int run_session(Job *j,DepotWork *w,JobResult *res){
 if(probe_target(j,res))return -1;
 InstallSession *s=NULL;
 if(install_session_open(j->game,&w->plan,0,&s)){io_failure(j,errno,res);return -1;}
 install_session_set_progress(s,store_progress,j);
 InstallProgress pr;install_session_progress(s,&pr);
 /* Journal from an earlier run: those bytes are already done. */
 if(w->plan.download_bytes>pr.download_bytes_left)j->dl_done+=w->plan.download_bytes-pr.download_bytes_left;
 if(pr.bytes_done)j->write_done+=pr.bytes_done;
 publish(j,1);
 int rc=-1;
 if(pr.chunks_reuse_left){
  set_phase(j,DL_PHASE_REUSE);uint64_t before=pr.download_bytes_left;
  if(install_session_reuse(s,j->cancel)){io_failure(j,errno,res);goto done;}
  InstallProgress after;install_session_progress(s,&after);
  if(after.download_bytes_left>before)j->dl_total+=after.download_bytes_left-before; /* failed sources become downloads */
  if(after.bytes_done>pr.bytes_done)j->write_done+=after.bytes_done-pr.bytes_done;
 }
 for(unsigned round=0;;++round){
  install_session_progress(s,&pr);
  if(pr.chunks_download_left){
   shrink_covers(j);set_phase(j,DL_PHASE_DOWNLOAD);
   if(!j->have_servers&&servers_load(j,res))goto done;
   if(!round){uint32_t cursor=0,c=0,best=UINT32_MAX;
    for(unsigned n=0;n<16&&install_session_next(s,&cursor,&c)==1;++n)
     if(best==UINT32_MAX||w->manifest.chunks[c].size_compressed>w->manifest.chunks[best].size_compressed)best=c;
    if(best!=UINT32_MAX){SteamProbeChunk pc={w->manifest.depot_id,w->manifest.chunks[best].size_compressed,{0}};
     memcpy(pc.sha,w->manifest.chunks[best].sha,sizeof(pc.sha));steam_measure(j,&pc);}}
   if(session_download(j,w,s,res))goto done;
  }
  /* Verification reads only chunks not verified on download (resumed after a pause), then the commit. */
  set_phase(j,DL_PHASE_VALIDATE);
  int f=install_session_finish(s,j->cancel);
  if(!f)break;
  if(f<0){io_failure(j,errno,res);goto done;}
  /* Verification found bad data: those chunks are downloadable again. */
  if(round+1>=DL_FINISH_ROUNDS){diag_emit(DIAG_DEPOT_FAILED,4206,0);set_result(res,J_RETRY,DL_ERR_DAMAGED,0);goto done;}
  install_session_progress(s,&pr);j->dl_total+=pr.download_bytes_left;
 }
 j->files_done+=w->plan.files_write;diag_emit(DIAG_DEPOT_STAGE,32,clampi(w->plan.files_write));
 rc=0;
done:
 install_session_close(s);publish(j,1);return rc;
}
/* Plans for every depot with work; space check; totals. */
static int plan_error(Job *j,const InstallPlan *plan,int e,JobResult *res){
 diag_emit(DIAG_DEPOT_FAILED,4206,plan->error);
 switch(plan->error){
  case INSTALL_PLAN_NAME:case INSTALL_PLAN_COLLISION:case INSTALL_PLAN_PATH_TOO_LONG:case INSTALL_PLAN_RESERVED:set_result(res,J_FAILED,DL_ERR_PLAN,0);return -1;
  case INSTALL_PLAN_MEMORY:set_result(res,J_RETRY,DL_ERR_MEMORY,0);return -1;
  case INSTALL_PLAN_MANIFEST:case INSTALL_PLAN_DEPOT:set_result(res,J_FAILED,DL_ERR_MANIFEST,0);return -1;
  default:io_failure(j,e?e:EIO,res);return -1;
 }
}
/* Manifest a depot leaves in the folder (later-depot shadowing): its target,
 * or for an unchanged depot the stored one; NULL unknown. */
static const SteamManifest *layer_of(const DepotWork *w){
 if(!w->skip)return &w->manifest;
 return w->have_manifest?&w->manifest:w->have_previous?&w->previous:NULL;
}
/* repair: reports are over the stored manifest (= target); otherwise a report
 * is over the previous manifest of an install that can no longer be trusted. */
static int build_plans(Job *j,int repair,int estimate,JobResult *res){
 set_phase(j,DL_PHASE_PLAN);
 InstallPlan *list[INSTALL_MAX_DEPOTS];unsigned n=0;uint64_t required=0;
 for(unsigned i=0;i<j->depot_count;++i){
  DepotWork *w=&j->depots[i];if(w->skip)continue;
  const SteamManifest *prev=repair?(w->have_report?&w->manifest:NULL):w->have_previous?&w->previous:NULL;
  const InstallVerifyReport *damage=w->have_report&&prev?&w->report:NULL;
  if(install_plan_build(&w->manifest,prev,damage,j->game,j->target.block_size,&w->plan)){int e=errno;w->have_plan=0;return plan_error(j,&w->plan,e,res);}
  /* Unchanged later depots keep their files: they win shared paths. */
  for(unsigned k=i+1;k<j->depot_count;++k){const SteamManifest *later=j->depots[k].skip?layer_of(&j->depots[k]):NULL;
   if(later&&install_plan_shadow(&w->plan,later)){int e=errno;w->have_plan=1;return plan_error(j,&w->plan,e,res);}}
  /* L2: a depot leaving the install never deletes a path an unchanged depot lists. A path an earlier depot lists held this
   * depot's data (last depot wins): the earlier depot's version comes back through a repair queued after this job. */
  if(!w->gid&&!repair)for(unsigned k=0;k<j->depot_count;++k){const SteamManifest *kept=k!=i&&j->depots[k].skip?layer_of(&j->depots[k]):NULL;
   if(!kept)continue;int dropped=install_plan_keep(&w->plan,kept);
   if(dropped<0){int e=errno;w->have_plan=1;return plan_error(j,&w->plan,e,res);}
   if(dropped&&k<i)j->keep_dropped+=dropped;}
  /* Resume: chunks an interrupted session already staged are on the disk, only the rest needs space. */
  uint64_t written=0;if(!estimate&&install_plan_written(j->game,&w->plan,&written))written=0;
  w->have_plan=1;list[n++]=&w->plan;required+=w->plan.required_bytes-(written<w->plan.required_bytes?written:w->plan.required_bytes);
  j->dl_total+=w->plan.download_bytes;j->write_total+=w->plan.write_bytes;j->files_total+=w->plan.files_write;
  diag_emit(DIAG_DEPOT_STAGE,30,clampi(w->plan.chunks_download));
 }
 if(n>1&&install_plans_check(list,n)){
  for(unsigned i=0;i<n;++i)if(list[i]->error)return plan_error(j,list[i],errno,res);
  set_result(res,J_FAILED,DL_ERR_PLAN,0);return -1;
 }
 if(estimate)return 0;
 uint64_t available=0;int rc=n?install_space_check(j->game,required+console_reserve(&j->target),&available):0;
 if(rc==1){diag_emit(DIAG_DEPOT_FAILED,4207,ENOSPC);set_result(res,J_FAILED,DL_ERR_SPACE,0);return -1;}
 if(rc<0){io_failure(j,errno,res);return -1;}
 publish(j,1);return 0;
}
static int run_plans(Job *j,JobResult *res){
 for(unsigned i=0;i<j->depot_count;++i){DepotWork *w=&j->depots[i];if(w->skip)continue;if(run_session(j,w,res))return -1;}
 return 0;
}

/* ------------------------------------------------------------------ install / update */
static int app_info(Job *j,JobResult *res){
 set_phase(j,DL_PHASE_APPINFO);
 if(!j->info&&!(j->info=memory_alloc(sizeof(*j->info)))){set_result(res,J_RETRY,DL_ERR_MEMORY,0);return -1;}
 if(!j->owner[0]){set_result(res,J_RETRY,DL_ERR_OFFLINE,0);return -1;}
 CmRequest r;memset(&r,0,sizeof(r));r.op=CM_APP_INFO;r.appid=j->appid;r.info=j->info;r.dlc_owned=j->dlc_owned;r.unlicensed=j->unlicensed;r.branch=j->branch;
 int rc=cm_call(j->dm,j->owner,&r,j->cancel);
 if(cm_result(j->cancel,rc,r.eresult,DL_ERR_NOT_OWNED,1,res))return -1;
 /* Missing display name: take the one from appinfo. */
 pthread_mutex_lock(&j->dm->lock);Entry *e=find_open_locked(j->dm,j->appid);if(e&&!e->name[0]){copy_name(e->name,j->info->name);j->dm->dirty=1;changed_locked(j->dm);}pthread_mutex_unlock(&j->dm->lock);
 return 0;
}
/* Manifest request codes are asked for the app owning the depot (depotfromapp). */
static void map_containing(const Job *j,DepotWork *w){
 w->containing=j->appid;
 for(uint32_t k=0;j->info&&k<j->info->depot_count&&k<STEAM_APPINFO_DEPOTS;++k)
  if(j->info->depots[k].depot_id==w->depot_id&&j->info->depots[k].depot_from_app){
   w->containing=j->info->depots[k].depot_from_app;w->public_manifest=j->info->depots[k].public_manifest;
  }
}
static int depots_setup(Job *j,const InstallRecord *rec,JobResult *res){
 j->depots=memory_calloc(rec->depot_count?rec->depot_count:1,sizeof(DepotWork));
 if(!j->depots){set_result(res,J_RETRY,DL_ERR_MEMORY,0);return -1;}
 j->depot_count=rec->depot_count;
 for(unsigned i=0;i<rec->depot_count;++i){
  DepotWork *w=&j->depots[i];const InstallDepot *d=&rec->depots[i];
  w->depot_id=d->depot_id;w->gid=d->target_gid;w->old_gid=d->manifest_gid;w->skip=w->gid&&w->gid==w->old_gid;map_containing(j,w);
  for(unsigned k=0;k<j->key_count;++k)if(j->key_depot[k]==w->depot_id){memcpy(w->key,j->keys[k],32);w->have_key=1;}
 }
 return 0;
}
/* Keys of the selected depots that need work, before install_begin: Steam refusing the key of a
 * non-base depot (DLC, language, optional, other app - not covered by the account's packages) skips
 * that depot with a note instead of failing the whole install. A refused base depot is skipped the
 * same way once another base depot of the app is keyed or installed (the account owns the game, its
 * package just leaves that depot out - console: DiRT Rally 310563); with no such proof it fails.
 * The refused depots are kept in j->refused (saved for this build after install_begin). Returns
 * the new depot count or -1 (res set). */
static int keys_first(Job *j,const InstallRecord *rec,int have,InstallDepot *depots,int n,const uint32_t *skipped,unsigned nskip,JobResult *res){
 int k=0,base_ok=0,refused_base=0;j->refused_count=0;j->refused_changed=0;
 for(unsigned i=0;i<nskip;++i)j->refused[j->refused_count++]=skipped[i];
 for(uint32_t x=0;have==0&&x<rec->depot_count;++x)for(uint32_t y=0;y<j->info->depot_count&&y<STEAM_APPINFO_DEPOTS;++y)
  if(j->info->depots[y].depot_id==rec->depots[x].depot_id&&rec->depots[x].manifest_gid&&depot_base(j->appid,&j->info->depots[y]))base_ok=1;
 for(int i=0;i<n;++i){
  InstallDepot d=depots[i];const SteamDepotInfo *info=NULL;
  for(uint32_t x=0;x<j->info->depot_count&&x<STEAM_APPINFO_DEPOTS;++x)if(j->info->depots[x].depot_id==d.depot_id)info=&j->info->depots[x];
  int installed=0;for(uint32_t x=0;have==0&&x<rec->depot_count;++x)if(rec->depots[x].depot_id==d.depot_id&&rec->depots[x].manifest_gid==d.target_gid)installed=1;
  if(!installed&&j->key_count<INSTALL_MAX_DEPOTS){
   CmRequest r;memset(&r,0,sizeof(r));r.op=CM_DEPOT_KEY;r.appid=j->appid;r.info=j->info;r.depot=d.depot_id;
   int rc=cm_call(j->dm,j->owner,&r,j->cancel);
   /* A depot Steam gives a key for may still refuse its manifest request code (AccessDenied: Marvel's Midnight Suns): asked
    * here too, so such a depot is skipped as a refused key is, before the plan, instead of failing the download later. */
   if(!rc&&d.target_gid){
    CmRequest c;memset(&c,0,sizeof(c));c.op=CM_MANIFEST_CODE;c.appid=j->appid;c.info=j->info;c.depot=d.depot_id;c.gid=d.target_gid;
    c.containing=info&&info->depot_from_app?info->depot_from_app:j->appid;
    c.branch=info&&info->public_manifest?NULL:j->branch;
    rc=cm_call(j->dm,j->owner,&c,j->cancel);
    if(!rc&&!c.code)rc=STEAM_IO_PROTOCOL,c.eresult=c.eresult>1?c.eresult:15;   /* code 0: Steam refused */
    if(rc){r.eresult=c.eresult;diag_emit(DIAG_DEPOT_FAILED,4227,c.eresult<=1000000?(int)c.eresult:0);}
    wipe(&c.code,sizeof(c.code));
   }
   if(!rc){j->key_depot[j->key_count]=d.depot_id;memcpy(j->keys[j->key_count++],r.key,32);if(info&&depot_base(j->appid,info))base_ok=1;}
   wipe(r.key,sizeof(r.key));
   if(rc){
    int refusal=rc==STEAM_IO_PROTOCOL&&r.eresult>1&&!retryable_eresult(r.eresult)&&!atomic_load(j->cancel);
    /* A depot already on the disk is never skipped: install_begin would take it for a removed depot and delete its files. */
    int had=0;for(uint32_t x=0;have==0&&x<rec->depot_count;++x)had|=rec->depots[x].depot_id==d.depot_id&&rec->depots[x].manifest_gid!=0;
    if(refusal&&info&&!had){
     int base=depot_base(j->appid,info),later=0;
     for(int x=i+1;base&&!base_ok&&x<n&&!later;++x)for(uint32_t y=0;y<j->info->depot_count&&y<STEAM_APPINFO_DEPOTS;++y)
      if(j->info->depots[y].depot_id==depots[x].depot_id&&depot_base(j->appid,&j->info->depots[y]))later=1;
     if(base&&!base_ok&&!later){cm_result(j->cancel,rc,r.eresult,DL_ERR_NOT_OWNED,1,res);return -1;}   /* nothing left to prove ownership */
     diag_emit(DIAG_DEPOT_FAILED,base?4226:4225,r.eresult<=1000000?r.eresult:0);++j->skipped;
     if(base&&!refused_base)refused_base=r.eresult;
     if(j->refused_count<INSTALL_MAX_DEPOTS){j->refused[j->refused_count++]=d.depot_id;j->refused_changed=1;}
     continue;}
    cm_result(j->cancel,rc,r.eresult,DL_ERR_NOT_OWNED,1,res);return -1;
   }
  }
  else if(installed&&info&&depot_base(j->appid,info))base_ok=1;
  depots[k++]=d;
 }
 /* Every keyed base depot refused and none installed: the account does not own the game. */
 if(refused_base&&!base_ok){cm_result(j->cancel,STEAM_IO_PROTOCOL,refused_base,DL_ERR_NOT_OWNED,1,res);return -1;}
 return k;
}
/* L2 one spelling per folder (Playden #544): a new target manifest takes the folder spellings of the installed manifest of
 * its depot, of the other depots of the install (installed layers, earlier targets) and of the game folder. */
static void spell_manifest(Job *j,unsigned i){
 DepotWork *w=&j->depots[i];const SteamManifest *refs[INSTALL_MAX_DEPOTS];unsigned n=0;
 if(w->have_previous)refs[n++]=&w->previous;
 for(unsigned k=0;k<j->depot_count&&n<INSTALL_MAX_DEPOTS;++k){if(k==i)continue;const DepotWork *o=&j->depots[k];
  if(o->skip){if(o->have_previous)refs[n++]=&o->previous;}
  else if(k<i&&o->have_manifest&&o->gid)refs[n++]=&o->manifest;else if(o->have_previous)refs[n++]=&o->previous;}
 uint32_t changed=0;
 if(install_manifest_spell(&w->manifest,refs,n,j->game,&changed))diag_emit(DIAG_DEPOT_FAILED,4270,errno>0&&errno<1000?errno:0);
 else if(changed)diag_emit(DIAG_DOWNLOAD_STATE,4270,clampi(changed));
}
/* Target manifests (CDN) and previously installed manifests (disk). */
static int cached_manifest(Job *j,DepotWork *w,SteamManifest *out){
 int rc=install_manifest_load(j->game,w->depot_id,out);
 if(!rc&&out->gid!=w->old_gid){install_manifest_release(out);return 1;}
 return rc;
}
static int manifests_load(Job *j,JobResult *res){
 /* A depot leaving the install (DLC turned off) must not delete files that a kept depot lists too: every unchanged depot's
  * stored manifest is loaded then (L2), as it is for the shadowing of an earlier changed depot. */
 int removal=0;for(unsigned i=0;i<j->depot_count;++i)removal|=!j->depots[i].skip&&!j->depots[i].gid;
 for(unsigned i=0;i<j->depot_count;++i){
  DepotWork *w=&j->depots[i];
  if(w->skip){ /* unchanged: its stored manifest only matters for paths an earlier depot shares */
   int earlier=removal;for(unsigned k=0;k<i;++k)earlier|=!j->depots[k].skip;
   if(earlier&&w->old_gid){int rc=cached_manifest(j,w,&w->previous);if(rc<0){io_failure(j,errno,res);return -1;}w->have_previous=rc==0;}
   continue;}
  if(w->old_gid){int rc=cached_manifest(j,w,&w->previous);
   if(rc<0){io_failure(j,errno,res);return -1;}w->have_previous=rc==0;}
 }
 for(unsigned i=0;i<j->depot_count;++i){
  DepotWork *w=&j->depots[i];if(w->skip)continue;
  if(!w->gid){memset(&w->manifest,0,sizeof(w->manifest));w->manifest.depot_id=w->depot_id;continue;} /* depot removed */
  if(servers_load(j,res)||depot_key(j,w,res)||fetch_manifest(j,w,res))return -1;
  spell_manifest(j,i);
 }
 return 0;
}
/* Untrusted install: the previous manifests are checked against the disk and
 * damaged files are rewritten instead of kept (build_plans uses the reports). */
static int verify_previous(Job *j,JobResult *res){
 set_phase(j,DL_PHASE_VERIFY);
 for(unsigned i=0;i<j->depot_count;++i){
  DepotWork *w=&j->depots[i];if(w->skip||!w->have_previous)continue;
  InstallVerifyOptions o;memset(&o,0,sizeof(o));o.cancelled=j->cancel;o.progress=store_progress;o.ctx=j;o.checkpoint=1;
  int vr=install_verify_ex(j->game,&w->previous,NULL,0,&o,&w->report);
  if(vr<0){if(errno==ECANCELED&&atomic_load(j->cancel))set_result(res,J_ABORT,DL_ERR_NONE,0);else io_failure(j,errno,res);return -1;}
  w->have_report=1;
 }
 diag_emit(DIAG_DOWNLOAD_STATE,4216,0);
 return 0;
}
/* 1 when the installed record already matches the selection. */
static int up_to_date(const InstallRecord *rec,const InstallDepot *sel,unsigned n){
 if(rec->state!=INSTALL_INSTALLED||!install_record_complete(rec))return 0;
 unsigned installed=0;for(unsigned i=0;i<rec->depot_count;++i)if(rec->depots[i].manifest_gid)++installed;
 if(installed!=n)return 0;
 for(unsigned i=0;i<n;++i){int ok=0;for(unsigned k=0;k<rec->depot_count;++k)if(rec->depots[k].depot_id==sel[i].depot_id&&rec->depots[k].manifest_gid==sel[i].target_gid)ok=1;if(!ok)return 0;}
 return 1;
}
static int save_installed_branch(Job *j){
 if(!j->branch[0]&&!*branch_locked(j->dm,j->appid)&&!needs_branch(j->dm,j->appid))return 0;
 InstallBranch saved={0};strcpy(saved.name,j->branch);
 unsigned n=0;
 for(unsigned i=0;i<j->info->depot_count&&n<INSTALL_MAX_DEPOTS;++i){
  const SteamDepotInfo *d=&j->info->depots[i];
  if(d->depot_from_app&&d->manifest_gid)saved.shared[n++]=(InstallDepotSource){d->depot_id,d->depot_from_app,d->public_manifest};
 }
 return install_branch_save(j->game,&saved);
}
static void record_build(Job *j){
 InstallRecord rec;if(!j->info||install_record_load(j->game,&rec))return;
 if(rec.build_id!=j->info->build_id){rec.build_id=j->info->build_id;(void)install_record_save(j->game,&rec);}
 note_installed(j->dm,j->appid,j->target.id,j->info->build_id,DL_UPDATE_NONE);
}
static void job_install(Job *j){
 JobResult *res=&j->result;
 if(j->op==DL_OP_UPDATE){if(locate_installed(j,res))return;}
 else{
  if(find_target(j->dm,j->target_id,&j->target)){set_result(res,J_RETRY,DL_ERR_STORAGE,0);return;}
  if(probe_target(j,res))return;
  if(install_game_dir(j->target.games,j->appid,j->game,sizeof(j->game))){set_result(res,J_FAILED,DL_ERR_IO,0);return;}
 }
 InstallRecord rec;int have=install_record_load(j->game,&rec);
 if(have<0&&errno!=EBADMSG){io_failure(j,errno,res);return;}
 j->fresh=j->op==DL_OP_INSTALL&&have==1;
 /* L2 options of the install (DLC turned off, steamapps path): the player's pending changes are written first. */
 apply_options(j->dm);
 if(have==1||install_options_load(j->game,&j->opts))memset(&j->opts,0,sizeof(j->opts));
 /* A commit that was interrupted (or damage found earlier) leaves files that
  * the stored manifests no longer describe: nothing is kept unverified. */
 int pending=have==0?install_commit_pending(j->game):0;
 int untrusted=have==0&&(rec.state==INSTALL_VERIFYING||rec.state==INSTALL_BROKEN||pending!=0);
 if(have==0&&(rec.state==INSTALL_REMOVING||(rec.flags&INSTALL_FLAG_MOVING))){set_result(res,J_FAILED,DL_ERR_BUSY,0);return;}
 if(app_info(j,res))return;
 set_phase(j,DL_PHASE_DEPOTS);
 /* Depots refused for this build earlier are not asked for again (a new build retries them once). */
 uint32_t skipped[INSTALL_MAX_DEPOTS],skip_build=0;unsigned nskip=0,dropped=0;
 if(j->branch[0]||*branch_locked(j->dm,j->appid)||install_skipped_load(j->game,&skip_build,skipped,INSTALL_MAX_DEPOTS,&nskip)||skip_build!=j->info->build_id)nskip=0;
 uint32_t sel[STEAM_APPINFO_DEPOTS];int n=select_depots(dm_game_language(j->dm,j->appid,j->info),j->info,j->dlc_owned,j->unlicensed,skipped,nskip,&j->opts,sel,&dropped);
 j->skipped=dropped;
 if(n==STEAM_BRANCH_UNAVAILABLE){set_result(res,J_FAILED,DL_ERR_BRANCH,0);return;}
 if(n<=0){diag_emit(DIAG_DEPOT_FAILED,4215,n);set_result(res,J_FAILED,DL_ERR_NO_DEPOTS,0);return;}
 InstallDepot depots[INSTALL_MAX_DEPOTS];memset(depots,0,sizeof(depots));
 for(int i=0;i<n;++i){depots[i].depot_id=j->info->depots[sel[i]].depot_id;depots[i].target_gid=j->info->depots[sel[i]].manifest_gid;depots[i].size=j->info->depots[sel[i]].size;}
 if(have==0&&up_to_date(&rec,depots,(unsigned)n)){(void)install_commit_clear(j->game);record_build(j);set_result(res,J_DONE,DL_ERR_NONE,0);return;}
 if(have==0&&rec.state==INSTALL_INSTALLED&&prepare_game(j,DL_OP_UPDATE,res))return;
 if(probe_target(j,res))return;
 n=keys_first(j,&rec,have,depots,n,skipped,nskip,res);
 if(n<0)return;
 if(j->skipped){diag_emit(DIAG_DOWNLOAD_STATE,4225,(int)j->skipped);publish(j,1);}
 if(!n){diag_emit(DIAG_DEPOT_FAILED,4215,0);set_result(res,J_FAILED,DL_ERR_NO_DEPOTS,0);return;}
 if(have==0&&up_to_date(&rec,depots,(unsigned)n)){
  if(!j->branch[0]&&j->refused_changed)(void)install_skipped_save(j->game,j->info->build_id,j->refused,j->refused_count);
  (void)install_commit_clear(j->game);record_build(j);set_result(res,J_DONE,DL_ERR_NONE,0);return;}
 InstallRecord begun;
 if(install_begin(j->target.games,j->appid,j->target.id,depots,(uint32_t)n,&begun)){io_failure(j,errno,res);return;}
 /* L2: a new Steam install starts from steamapps\common\<installdir> (the player may turn it off per game). */
 if(j->fresh&&j->opts.steam_path==INSTALL_STEAM_PATH_UNSET){j->opts.steam_path=INSTALL_STEAM_PATH_ON;
  if(install_options_save(j->game,&j->opts))diag_emit(DIAG_DEPOT_FAILED,4272,errno>0&&errno<1000?errno:0);}
 if(!j->branch[0]&&(j->refused_changed||(nskip==0&&skip_build&&skip_build!=j->info->build_id)))
  (void)install_skipped_save(j->game,j->info->build_id,j->refused,j->refused_count);   /* best effort: a lost list only asks again */
 if(depots_setup(j,&begun,res)||manifests_load(j,res)||(untrusted&&verify_previous(j,res))||build_plans(j,0,0,res)||run_plans(j,res))return;
 InstallRecord done;
 if(install_record_load(j->game,&done)||!install_record_complete(&done)){set_result(res,J_RETRY,DL_ERR_DAMAGED,0);return;}
 if(done.state!=INSTALL_INSTALLED&&install_set_state(j->game,INSTALL_INSTALLED,0)){io_failure(j,errno,res);return;}
 (void)install_commit_clear(j->game);
 record_build(j);set_result(res,J_DONE,DL_ERR_NONE,0);
}

/* ------------------------------------------------------------------ verify / repair */
static void job_verify(Job *j){
 JobResult *res=&j->result;
 if(locate_installed(j,res))return;
 /* Confirm online before touching an installed family copy. An offline
  * hash check still works. Repairs also need the live depot/DLC mapping. */
 if(j->owner[0]&&(j->branch[0]||family_game(j->dm,j->appid))&&app_info(j,res))return;
 if(prepare_game(j,DL_OP_VERIFY,res))return;
 InstallRecord rec;int rc=install_record_load(j->game,&rec);
 if(rc){if(rc==1)set_result(res,J_FAILED,DL_ERR_NOT_INSTALLED,0);else io_failure(j,errno,res);return;}
 if(rec.state==INSTALL_REMOVING||(rec.flags&INSTALL_FLAG_MOVING)){set_result(res,J_FAILED,DL_ERR_BUSY,0);return;}
 set_phase(j,DL_PHASE_VERIFY);
 j->depots=memory_calloc(rec.depot_count?rec.depot_count:1,sizeof(DepotWork));
 if(!j->depots){set_result(res,J_RETRY,DL_ERR_MEMORY,0);return;}
 j->depot_count=rec.depot_count;
 InstallDepot depots[INSTALL_MAX_DEPOTS];unsigned n=0,damaged=0;uint32_t chunks_bad=0;
 for(unsigned i=0;i<rec.depot_count;++i)if(rec.depots[i].manifest_gid)j->dl_total+=rec.depots[i].size?rec.depots[i].size:1;
 for(unsigned i=0;i<rec.depot_count;++i){
  DepotWork *w=&j->depots[i];const InstallDepot *d=&rec.depots[i];
  w->depot_id=d->depot_id;w->gid=w->old_gid=d->manifest_gid;w->containing=j->appid;w->skip=1;
  if(!d->manifest_gid)continue; /* never installed: not part of the game yet */
  depots[n]=*d;depots[n].target_gid=d->manifest_gid;++n;
  int lr=cached_manifest(j,w,&w->manifest);
  if(lr<0){io_failure(j,errno,res);return;}
  if(lr==1){w->skip=0;++damaged;continue;}   /* stored manifest lost: download it, rewrite the depot */
  w->have_manifest=1;w->stored=1;
 }
 /* Each depot is checked without the paths a later depot writes too (last depot wins). A full SHA-1
  * check of every chunk; resumable (checkpoint per depot), one progress bar over all depots. */
 const SteamManifest *later[INSTALL_MAX_DEPOTS];
 j->cumulative=1;j->phase_base=0;j->phase_span=j->dl_total;
 for(unsigned i=0;i<rec.depot_count;++i){
  DepotWork *w=&j->depots[i];const InstallDepot *d=&rec.depots[i];if(!w->have_manifest)continue;
  unsigned layers=0;for(unsigned k=i+1;k<rec.depot_count;++k)if(j->depots[k].have_manifest)later[layers++]=&j->depots[k].manifest;
  InstallVerifyOptions o;memset(&o,0,sizeof(o));o.cancelled=j->cancel;o.progress=store_progress;o.ctx=j;o.checkpoint=1;
  int vr=install_verify_ex(j->game,&w->manifest,later,layers,&o,&w->report);
  if(vr<0){io_failure(j,errno,res);return;}
  w->have_report=1;
  if(vr==1){w->skip=0;++damaged;chunks_bad+=w->report.chunks_bad+w->report.files_missing;}
  j->dl_done+=d->size?d->size:1;j->phase_base+=d->size?d->size:1;publish(j,1);
 }
 j->cumulative=0;
 diag_emit(DIAG_DOWNLOAD_STATE,4216,clampi(chunks_bad));
 if(!damaged){
  if(rec.state!=INSTALL_INSTALLED&&install_record_complete(&rec)&&install_set_state(j->game,INSTALL_INSTALLED,0)){io_failure(j,errno,res);return;}
  (void)install_commit_clear(j->game);   /* the files match the stored manifests again */
  set_result(res,J_DONE,DL_ERR_NONE,0);return;
 }
 (void)install_set_state(j->game,INSTALL_BROKEN,0);
 /* Repair: damaged chunks are downloaded again (needs the account). */
 pthread_mutex_lock(&j->dm->lock);if(j->dm->account_ready)memcpy(j->owner,j->dm->owner,21);pthread_mutex_unlock(&j->dm->lock);
 if(!j->owner[0]){set_result(res,J_RETRY,DL_ERR_OFFLINE,0);return;}
 j->dl_total=j->dl_done=0;
 if(!j->info&&(j->branch[0]||family_game(j->dm,j->appid))&&app_info(j,res))return;
 if(probe_target(j,res))return;
 InstallRecord begun;
 if(install_begin(j->target.games,j->appid,j->target.id,depots,n,&begun)){io_failure(j,errno,res);return;}
 /* A lost stored manifest is downloaded again: its request code is asked for
  * the app owning the depot (depotfromapp), as for installs. */
 int lost=0;for(unsigned i=0;i<j->depot_count;++i)lost|=!j->depots[i].skip&&!j->depots[i].have_manifest;
 if(lost||j->info){
  if(!j->info&&app_info(j,res))return;
  /* Repair requests the installed GID. The owner may have added or dropped a
   * beta manifest since that GID was installed. */
  InstallBranch saved;
  int have=lost&&j->branch[0]&&!install_branch_load(j->game,&saved)&&!strcmp(saved.name,j->branch);
  for(unsigned i=0;i<j->depot_count;++i){
   DepotWork *w=&j->depots[i];map_containing(j,w);
   for(unsigned k=0;have&&k<INSTALL_MAX_DEPOTS&&saved.shared[k].depot_id;++k){
    const InstallDepotSource *src=&saved.shared[k];
    if(src->depot_id==w->depot_id){w->containing=src->owner;w->public_manifest=src->public_manifest;break;}
   }
  }
  set_phase(j,DL_PHASE_VERIFY);
 }
 if(servers_load(j,res))return;
 for(unsigned i=0;i<j->depot_count;++i){
  DepotWork *w=&j->depots[i];if(w->skip)continue;
  if(depot_key(j,w,res))return;
  if(!w->have_manifest&&fetch_manifest(j,w,res))return;
 }
 if(build_plans(j,1,0,res)||run_plans(j,res))return;
 InstallRecord done;
 if(install_record_load(j->game,&done)||!install_record_complete(&done)){set_result(res,J_RETRY,DL_ERR_DAMAGED,0);return;}
 if(done.state!=INSTALL_INSTALLED&&install_set_state(j->game,INSTALL_INSTALLED,0)){io_failure(j,errno,res);return;}
 (void)install_commit_clear(j->game);
 set_result(res,J_DONE,DL_ERR_NONE,0);
}

/* ------------------------------------------------------------------ Epic Games (docs/EPIC_INSTALL.md)
 * One record per game folder "epic-<n>": depot_id = package game id (the game, then each DLC with its own manifest),
 * manifest_gid = first 8 bytes of the manifest SHA-1, build_id = CRC-32 of the build version. Content comes from the
 * launcher assets API and the Epic CDN (epic_install.c) on the download thread; nothing goes through the CM worker. */
static int epic_enabled(const DownloadManager *dm){return dm->epic.session!=NULL;}
static const char *epic_facts_dir(const DownloadManager *dm){return dm->epic.facts_dir&&dm->epic.facts_dir[0]?dm->epic.facts_dir:dm->state_dir;}
static int is_epic(uint32_t appid){return GAME_ID_PROVIDER(appid)==PROVIDER_EPIC;}
/* Signed in for this game's provider (caller holds dm->lock). */
static int is_gog(uint32_t appid){return GAME_ID_PROVIDER(appid)==PROVIDER_GOG;}
static int gog_enabled(const DownloadManager *dm){return dm->gog.session!=NULL;}
static int account_for_locked(const DownloadManager *dm,uint32_t appid){return is_epic(appid)?dm->epic_ready:is_gog(appid)?dm->gog_ready:dm->account_ready;}
typedef struct {
    uint32_t id;int work,have_target,have_previous,have_report;
    EpicGameFacts facts;EpicAssets assets;EpicManifest target,previous;EpicVerifyReport report;uint8_t *rewrite;
} EpicPkg;
static void epic_pkgs_free(EpicPkg *p,unsigned n){
    for(unsigned i=0;p&&i<n;++i){epic_assets_wipe(&p[i].assets);if(p[i].have_target)epic_manifest_free(&p[i].target);if(p[i].have_previous)epic_manifest_free(&p[i].previous);
        if(p[i].have_report)epic_verify_free(&p[i].report);memory_free(p[i].rewrite);memset(&p[i].facts,0,sizeof(p[i].facts));}
    memory_free(p);
}
static void epic_result(Job *j,int rc,int sys,JobResult *res){
    if(rc==EPIC_INSTALL_E_CANCELLED||atomic_load(j->cancel)){set_result(res,J_ABORT,DL_ERR_NONE,0);return;}
    diag_emit(DIAG_DEPOT_FAILED,4230,rc);
    switch(rc){
    case EPIC_INSTALL_E_NETWORK:set_result(res,J_RETRY,DL_ERR_NETWORK,0);break;
    case EPIC_INSTALL_E_AUTH:set_result(res,J_FAILED,DL_ERR_NOT_OWNED,0);break;
    case EPIC_INSTALL_E_NOT_FOUND:set_result(res,J_FAILED,DL_ERR_NO_DEPOTS,0);break;
    case EPIC_INSTALL_E_SERVER:case EPIC_INSTALL_E_CDN:case EPIC_INSTALL_E_RESPONSE:case EPIC_INSTALL_E_MANIFEST:set_result(res,J_RETRY,DL_ERR_CDN,0);break;
    case EPIC_INSTALL_E_KEY:set_result(res,J_FAILED,DL_ERR_MANIFEST,0);break;
    case EPIC_INSTALL_E_SPACE:set_result(res,J_FAILED,DL_ERR_SPACE,0);break;
    case EPIC_INSTALL_E_IO:io_failure(j,sys?sys:EIO,res);break;
    case EPIC_INSTALL_E_PLAN:set_result(res,J_FAILED,DL_ERR_PLAN,0);break;
    case EPIC_INSTALL_E_MEMORY:set_result(res,J_RETRY,DL_ERR_MEMORY,0);break;
    case EPIC_INSTALL_E_DAMAGED:set_result(res,J_RETRY,DL_ERR_DAMAGED,0);break;
    default:set_result(res,J_FAILED,DL_ERR_INTERNAL,0);break;
    }
}
/* Engine progress (download thread) -> the job's counters and phases. */
static void epic_progress(void *ctx,const EpicPackageStats *st){
    Job *j=ctx;
    if(st->phase==EPIC_PROGRESS_DOWNLOAD){
        if(j->phase!=DL_PHASE_DOWNLOAD)set_phase(j,DL_PHASE_DOWNLOAD);
        uint64_t done=j->epic_dl_base+st->download_done;if(done>j->dl_done)j->rate_bytes+=done-j->dl_done;
        j->dl_done=done;j->dl_total=j->epic_dl_base+st->download_total;
        j->write_done=j->epic_write_base+st->write_done;j->write_total=j->epic_write_base+st->write_total;publish(j,0);return;
    }
    int p=st->phase==EPIC_PROGRESS_VALIDATE?INSTALL_PROGRESS_VERIFY:st->phase==EPIC_PROGRESS_COMMIT?INSTALL_PROGRESS_COMMIT:INSTALL_PROGRESS_CHECK;
    store_progress(j,p,st->phase_done,st->phase_total);
}
/* Facts of the game and of its DLC with their own Windows build: packages in install order (game first). */
static int epic_packages(Job *j,EpicPkg **out,unsigned *count,JobResult *res){
    DownloadManager *dm=j->dm;uint32_t dlc[EPIC_DLC_MAX];unsigned ndlc=0;
    EpicPkg *p=memory_calloc(1u+EPIC_DLC_MAX,sizeof(*p));if(!p){set_result(res,J_RETRY,DL_ERR_MEMORY,0);return -1;}
    int rc=epic_games_find(epic_facts_dir(dm),j->appid,&p[0].facts,dlc,EPIC_DLC_MAX,&ndlc);
    if(rc){epic_pkgs_free(p,1u+EPIC_DLC_MAX);
        if(rc==1){diag_emit(DIAG_DEPOT_FAILED,4231,0);set_result(res,J_RETRY,DL_ERR_OFFLINE,0);}   /* library not synchronized yet */
        else io_failure(j,errno?errno:EIO,res);
        return -1;}
    if(p[0].facts.third_party||!(p[0].facts.flags&EPIC_GAME_WINDOWS_ASSET)||(p[0].facts.flags&EPIC_GAME_DLC)){
        epic_pkgs_free(p,1u+EPIC_DLC_MAX);diag_emit(DIAG_DEPOT_FAILED,4215,-2);set_result(res,J_FAILED,DL_ERR_NO_DEPOTS,0);return -1;}
    p[0].id=j->appid;unsigned n=1;
    for(unsigned i=0;i<ndlc;++i){uint32_t none[1];unsigned z=0;
        if(!epic_games_find(epic_facts_dir(dm),dlc[i],&p[n].facts,none,0,&z)&&!p[n].facts.third_party){p[n].id=dlc[i];++n;}}
    *out=p;*count=n;return 0;
}
/* assets/v2 of every package (session token copied, wiped right after). A DLC the API refuses is skipped (note). */
static int epic_assets_all(Job *j,EpicPkg *p,unsigned *count,JobResult *res){
    DownloadManager *dm=j->dm;EpicSession *s=memory_alloc(sizeof(*s));
    if(!s){set_result(res,J_RETRY,DL_ERR_MEMORY,0);return -1;}
    if(dm->epic.session(dm->epic.context,s)){epic_session_wipe(s);memory_free(s);set_result(res,J_RETRY,DL_ERR_OFFLINE,0);return -1;}
    unsigned n=*count,k=0;int rc=0,token_refused=0;
    for(unsigned i=0;i<n;++i){
        int status=0;rc=epic_install_assets(s->access_token,p[i].facts.namespace_id,p[i].facts.catalog_item_id,p[i].facts.app_name,j->cancel,&p[i].assets,&status);
        /* 401: the token itself was refused (expired or revoked early): the entry waits for the account like a signed-out
         * one; never "not owned", and never a reason to drop a DLC's files. */
        if(rc==EPIC_INSTALL_E_AUTH&&status==401){token_refused=1;diag_emit(DIAG_DEPOT_FAILED,4233,status);break;}
        if(rc&&i&&(rc==EPIC_INSTALL_E_AUTH||rc==EPIC_INSTALL_E_NOT_FOUND)){   /* a DLC the API refuses (403/404): skipped (note) */
            diag_emit(DIAG_DEPOT_FAILED,4232,status);++j->skipped;epic_assets_wipe(&p[i].assets);if(p[i].have_report)epic_verify_free(&p[i].report);
            memory_free(p[i].rewrite);memset(&p[i],0,sizeof(p[i]));rc=0;continue;}
        if(rc){diag_emit(DIAG_DEPOT_FAILED,4233,status>0&&status<1000?status:-rc);break;}
        for(unsigned b=0;b<p[i].assets.cdn.count;++b)cdn_discover_url(dm,PROVIDER_EPIC,p[i].assets.cdn.entry[b].base);
        if(k!=i){p[k]=p[i];memset(&p[i],0,sizeof(p[i]));}++k;
    }
    epic_session_wipe(s);memory_free(s);
    if(rc==EPIC_INSTALL_E_AUTH&&token_refused){for(unsigned i=0;i<n;++i)epic_assets_wipe(&p[i].assets);
        if(atomic_load(j->cancel))set_result(res,J_ABORT,DL_ERR_NONE,0);else set_result(res,J_RETRY,DL_ERR_OFFLINE,0);return -1;}
    if(rc){for(unsigned i=0;i<n;++i)epic_assets_wipe(&p[i].assets);epic_result(j,rc,0,res);return -1;}
    *count=k;return 0;
}
typedef struct {Job *job;const EpicManifest *m;uint32_t chunk;const EpicAssets *a;const EpicChunkSource *s;} EpicSample;
static uint32_t epic_sample(void *ctx,unsigned i,unsigned ms){
 EpicSample *sample=ctx;char host[128],path[EPIC_CHUNK_URL_MAX];uint32_t rate=0;
 if(!epic_install_cdn_location(sample->m,sample->chunk,sample->a,sample->s,i,host,path,sizeof(path))){
  SteamCdn *cdn=steam_cdn_create_host(host,sample->job->cancel);rate=steam_cdn_probe(cdn,path,ms);steam_cdn_destroy(cdn);}
 wipe(path,sizeof(path));return rate;
}
static void epic_measure(void *ctx,const EpicManifest *m,uint32_t c,const EpicAssets *a,const EpicChunkSource *src,
                         char manual[128],char automatic[128]){
 Job *j=ctx;unsigned p=GAME_ID_PROVIDER(j->appid),count=epic_install_cdn_count(m,c,a,src);
 char host[128],path[EPIC_CHUNK_URL_MAX];SettingsCdnHost hosts[EPIC_CDN_MAX]={0};
 if(count>EPIC_CDN_MAX)count=EPIC_CDN_MAX;
 for(unsigned i=0;i<count;++i)if(!epic_install_cdn_location(m,c,a,src,i,host,path,sizeof(path)))(void)settings_cdn_host(&hosts[i],host);
 wipe(path,sizeof(path));EpicSample sample={j,m,c,a,src};cdn_rank(j,p,hosts,count,epic_sample,&sample,manual,automatic);
}
static void epic_cdn_failed(void *ctx,const char *host){
 Job *j=ctx;cdn_invalidate(j->dm,GAME_ID_PROVIDER(j->appid),host);
}
/* Install/update (op INSTALL/UPDATE) or repair after "Sprawdź pliki" (reports = damage of the stored manifests). */
static void epic_install_flow(Job *j,EpicPkg *p,unsigned n,const InstallRecord *rec,int have,int untrusted){
    JobResult *res=&j->result;DownloadManager *dm=j->dm;
    InstallDepot depots[INSTALL_MAX_DEPOTS];memset(depots,0,sizeof(depots));
    for(unsigned i=0;i<n;++i){
        EpicManifest probe;memset(&probe,0,sizeof(probe));memcpy(probe.body_sha,p[i].assets.cdn.manifest_sha1,20);
        depots[i].depot_id=p[i].id;depots[i].target_gid=epic_install_gid(&probe);
    }
    int repair=0;for(unsigned i=0;i<n;++i)repair|=p[i].have_report;
    if(have==0&&!repair&&!untrusted&&up_to_date(rec,depots,n)){
        (void)install_commit_clear(j->game);note_installed(dm,j->appid,j->target.id,epic_install_build_id(p[0].facts.build_version),DL_UPDATE_NONE);
        set_result(res,J_DONE,DL_ERR_NONE,0);return;}
    if(have==0&&rec->state==INSTALL_INSTALLED&&prepare_game(j,DL_OP_UPDATE,res))return;
    if(probe_target(j,res))return;
    InstallRecord begun;
    if(install_begin(j->target.games,j->appid,j->target.id,depots,n,&begun)){io_failure(j,errno,res);return;}
    /* Targets and stored manifests: a package changes when its gid differs, its install is untrusted or damaged. */
    set_phase(j,DL_PHASE_MANIFEST);
    size_t limit=memory_headroom();if(limit>EPIC_MANIFEST_MAX_BYTES)limit=EPIC_MANIFEST_MAX_BYTES;
    for(unsigned i=0;i<n;++i){
        uint64_t old=0;for(unsigned k=0;k<begun.depot_count;++k)if(begun.depots[k].depot_id==p[i].id)old=begun.depots[k].manifest_gid;
        p[i].work=old!=depots[i].target_gid||untrusted||(p[i].have_report&&(p[i].report.files_bad||p[i].report.files_missing))||install_commit_pending(j->game)>0;
        if(old||p[i].have_report){int lr=epic_install_manifest_load(j->game,p[i].id,&p[i].previous);
            if(lr<0&&errno!=EBADMSG){io_failure(j,errno,res);return;}p[i].have_previous=lr==0;}
        if(!p[i].work&&p[i].have_previous)continue;   /* unchanged: its stored manifest protects its files */
        p[i].work=1;
        unsigned retry=0;int rc=epic_install_fetch_manifest(&p[i].assets,limit<65536u?65536u:limit,j->cancel,&p[i].target,&retry);
        if(rc){epic_result(j,rc,0,res);cdn_retry_hint(res,retry);return;}
        p[i].have_target=1;
    }
    /* Packages that left (a DLC no longer owned): their files go (unless another package lists them). */
    for(unsigned k=0;k<begun.depot_count;++k){
        const InstallDepot *d=&begun.depots[k];if(d->target_gid)continue;
        EpicManifest gone;memset(&gone,0,sizeof(gone));int lr=epic_install_manifest_load(j->game,d->depot_id,&gone);
        const EpicManifest *keep[1u+EPIC_DLC_MAX];unsigned nk=0;
        for(unsigned i=0;i<n;++i)keep[nk++]=p[i].have_target?&p[i].target:p[i].have_previous?&p[i].previous:NULL;
        if(lr<0&&errno!=EBADMSG){io_failure(j,errno,res);return;}
        int x=epic_install_remove_package(j->game,d->depot_id,lr==0?&gone:NULL,keep,nk);if(lr==0)epic_manifest_free(&gone);
        if(x){io_failure(j,errno,res);return;}
        InstallRecord r;if(install_record_load(j->game,&r)){io_failure(j,errno?errno:EIO,res);return;}
        unsigned m=0;for(unsigned x2=0;x2<r.depot_count;++x2)if(r.depots[x2].depot_id!=d->depot_id)r.depots[m++]=r.depots[x2];
        for(unsigned x2=m;x2<r.depot_count;++x2)memset(&r.depots[x2],0,sizeof(r.depots[x2]));   /* unused slots stay zero (record format) */
        r.depot_count=m;if(install_record_save(j->game,&r)){io_failure(j,errno,res);return;}
    }
    /* Untrusted folder: the stored manifests are checked first; damaged files are rewritten (as Steam's verify_previous). */
    if(untrusted){
        set_phase(j,DL_PHASE_VERIFY);
        for(unsigned i=0;i<n;++i){if(!p[i].work||!p[i].have_previous||p[i].have_report)continue;
            int vr=epic_install_verify(j->game,&p[i].previous,NULL,0,j->cancel,epic_progress,j,&p[i].report);
            if(vr<0){if(errno==ECANCELED&&atomic_load(j->cancel))set_result(res,J_ABORT,DL_ERR_NONE,0);else io_failure(j,errno,res);return;}
            p[i].have_report=1;}
    }
    for(unsigned i=0;i<n;++i){
        if(!p[i].work||!p[i].have_report||!p[i].have_previous)continue;
        if(!(p[i].rewrite=memory_calloc(p[i].target.file_count?p[i].target.file_count:1,1))){set_result(res,J_RETRY,DL_ERR_MEMORY,0);return;}
        for(uint32_t f=0;f<p[i].previous.file_count;++f)if(p[i].report.bad[f]){
            const EpicManifestFile *t=epic_manifest_find(&p[i].target,p[i].previous.files[f].name);if(t)p[i].rewrite[t-p[i].target.files]=1;}
    }
    set_phase(j,DL_PHASE_PLAN);shrink_covers(j);
    for(unsigned i=0;i<n;++i){
        if(!p[i].work)continue;
        const EpicManifest *others[1u+EPIC_DLC_MAX];unsigned no=0;
        for(unsigned k=0;k<n;++k)if(k!=i)others[no++]=p[k].have_target?&p[k].target:p[k].have_previous?&p[k].previous:NULL;
        EpicPackageSpec spec;memset(&spec,0,sizeof(spec));
        spec.game_dir=j->game;spec.package=p[i].id;spec.target=&p[i].target;spec.previous=p[i].have_previous?&p[i].previous:NULL;spec.rewrite=p[i].rewrite;
        spec.others=others;spec.other_count=no;spec.assets=&p[i].assets;spec.workers=dm->connections<EPIC_INSTALL_WORKERS?dm->connections:EPIC_INSTALL_WORKERS;
        spec.buffer_budget=DOWNLOAD_BUFFER_BUDGET;spec.reserve=console_reserve(&j->target);spec.cancel=j->cancel;spec.progress=epic_progress;spec.ctx=j;spec.cdn_prepare=epic_measure;spec.cdn_failed=epic_cdn_failed;
        EpicPackageStats st;j->epic_dl_base=j->dl_done;j->epic_write_base=j->write_done;
        int rc=epic_install_package(&spec,&st);
        j->files_total+=st.files_total;
        if(rc){if(st.chunk_error||st.http_status)diag_emit(DIAG_DEPOT_FAILED,4234,st.http_status?st.http_status:st.chunk_error);epic_result(j,rc,st.sys_errno,res);cdn_retry_hint(res,st.retry_after);return;}
        j->files_done+=st.files_done;j->dl_done=j->epic_dl_base+st.download_done;j->write_done=j->epic_write_base+st.write_done;
        diag_emit(DIAG_DEPOT_STAGE,32,clampi(st.files_done));
        /* The record names the committed manifest, then the marker goes. */
        InstallRecord r;if(install_record_load(j->game,&r)){io_failure(j,errno?errno:EIO,res);return;}
        for(unsigned k=0;k<r.depot_count;++k)if(r.depots[k].depot_id==p[i].id){r.depots[k].manifest_gid=r.depots[k].target_gid;r.depots[k].size=p[i].target.install_size;}
        r.size_on_disk=0;for(unsigned k=0;k<r.depot_count;++k)r.size_on_disk+=r.depots[k].size;
        if(install_record_save(j->game,&r)){io_failure(j,errno,res);return;}
        (void)epic_install_commit_done(j->game,p[i].id);
    }
    /* Launch/Cloud facts of the installed build (launch exe from the game's manifest, EOS scan of every package). */
    EpicInstallInfo *info=memory_calloc(1,sizeof(*info));
    if(!info){set_result(res,J_RETRY,DL_ERR_MEMORY,0);return;}
    epic_install_info_from_facts(info,&p[0].facts);
    const EpicManifest *main=p[0].have_target?&p[0].target:p[0].have_previous?&p[0].previous:NULL;
    if(main){char exe[EPIC_FACT_PATH];snprintf(exe,sizeof(exe),"%s",main->launch_exe?main->launch_exe:"");for(char *c=exe;*c;++c)if(*c=='\\')*c='/';
        if(epic_fact_text_ok(exe,sizeof(info->launch_exe)))memcpy(info->launch_exe,exe,sizeof(exe));
        if(main->launch_command&&epic_fact_text_ok(main->launch_command,sizeof(info->launch_command)))snprintf(info->launch_command,sizeof(info->launch_command),"%s",main->launch_command);
        if(main->build_version&&epic_fact_text_ok(main->build_version,sizeof(info->build_version))&&main->build_version[0])snprintf(info->build_version,sizeof(info->build_version),"%s",main->build_version);}
    for(unsigned i=0;i<n;++i){const EpicManifest *m=p[i].have_target?&p[i].target:p[i].have_previous?&p[i].previous:NULL;if(!m)continue;
        const char **paths=memory_alloc((m->file_count?m->file_count:1)*sizeof(*paths));
        if(paths){for(uint32_t f=0;f<m->file_count;++f)paths[f]=m->files[f].name;info->eos|=epic_eos_paths_flags(paths,m->file_count,i?NULL:info->launch_exe);memory_free(paths);}
        else info->eos|=EPIC_EOS_TRUNCATED;
        if(i&&info->dlc_count<EPIC_DLC_MAX)info->dlc[info->dlc_count++]=p[i].id;}
    int saved=epic_install_info_save(j->game,info),e=errno;memset(info,0,sizeof(*info));memory_free(info);
    if(saved){io_failure(j,e,res);return;}
    InstallRecord done;
    if(install_record_load(j->game,&done)||!install_record_complete(&done)){set_result(res,J_RETRY,DL_ERR_DAMAGED,0);return;}
    uint32_t build=epic_install_build_id(p[0].facts.build_version[0]?p[0].facts.build_version:p[0].assets.build_version);
    if(done.build_id!=build){done.build_id=build;(void)install_record_save(j->game,&done);}
    if(done.state!=INSTALL_INSTALLED&&install_set_state(j->game,INSTALL_INSTALLED,0)){io_failure(j,errno,res);return;}
    (void)install_commit_clear(j->game);
    note_installed(dm,j->appid,j->target.id,build,DL_UPDATE_NONE);
    set_result(res,J_DONE,DL_ERR_NONE,0);
}
static void job_install_epic(Job *j){
    JobResult *res=&j->result;
    if(j->op==DL_OP_UPDATE){if(locate_installed(j,res))return;}
    else{
        if(find_target(j->dm,j->target_id,&j->target)){set_result(res,J_RETRY,DL_ERR_STORAGE,0);return;}
        if(probe_target(j,res))return;
        if(install_game_dir(j->target.games,j->appid,j->game,sizeof(j->game))){set_result(res,J_FAILED,DL_ERR_IO,0);return;}
    }
    InstallRecord rec;int have=install_record_load(j->game,&rec);
    if(have<0&&errno!=EBADMSG){io_failure(j,errno,res);return;}
    j->fresh=j->op==DL_OP_INSTALL&&have==1;
    int pending=have==0?install_commit_pending(j->game):0;
    int untrusted=have==0&&(rec.state==INSTALL_VERIFYING||rec.state==INSTALL_BROKEN||pending!=0);
    if(have==0&&(rec.state==INSTALL_REMOVING||(rec.flags&INSTALL_FLAG_MOVING))){set_result(res,J_FAILED,DL_ERR_BUSY,0);return;}
    set_phase(j,DL_PHASE_APPINFO);
    EpicPkg *p=NULL;unsigned n=0;
    if(epic_packages(j,&p,&n,res))return;
    set_phase(j,DL_PHASE_DEPOTS);
    if(!epic_assets_all(j,p,&n,res)){if(j->skipped){diag_emit(DIAG_DOWNLOAD_STATE,4225,(int)j->skipped);publish(j,1);}epic_install_flow(j,p,n,&rec,have,untrusted);}
    epic_pkgs_free(p,1u+EPIC_DLC_MAX);
}
static void gog_repair(Job *j,EpicPkg *p,unsigned n);
static void job_verify_epic(Job *j){
    JobResult *res=&j->result;
    if(locate_installed(j,res))return;
 /* Confirm online before touching an installed family copy. An offline
  * hash check still works. Repairs also need the live depot/DLC mapping. */
 if(j->owner[0]&&family_game(j->dm,j->appid)&&app_info(j,res))return;
 if(prepare_game(j,DL_OP_VERIFY,res))return;
    InstallRecord rec;int rc=install_record_load(j->game,&rec);
    if(rc){if(rc==1)set_result(res,J_FAILED,DL_ERR_NOT_INSTALLED,0);else io_failure(j,errno,res);return;}
    if(rec.state==INSTALL_REMOVING||(rec.flags&INSTALL_FLAG_MOVING)){set_result(res,J_FAILED,DL_ERR_BUSY,0);return;}
    set_phase(j,DL_PHASE_VERIFY);
    EpicPkg *p=memory_calloc(1u+EPIC_DLC_MAX,sizeof(*p));if(!p){set_result(res,J_RETRY,DL_ERR_MEMORY,0);return;}
    unsigned n=0,damaged=0;uint32_t files_bad=0;
    /* The game's package first (its folder id), then the DLC packages of the record. */
    for(unsigned pass=0;pass<2;++pass)for(unsigned i=0;i<rec.depot_count&&n<1u+EPIC_DLC_MAX;++i){
        const InstallDepot *d=&rec.depots[i];if(!d->manifest_gid||(pass==0)!=(d->depot_id==j->appid))continue;
        EpicPkg *x=&p[n++];x->id=d->depot_id;
        int lr=epic_install_manifest_load(j->game,x->id,&x->previous);
        if(lr<0&&errno!=EBADMSG){epic_pkgs_free(p,1u+EPIC_DLC_MAX);io_failure(j,errno,res);return;}
        x->have_previous=lr==0;if(!x->have_previous)++damaged;   /* stored manifest lost: the package is downloaded again */
    }
    uint64_t total=0;for(unsigned i=0;i<n;++i)if(p[i].have_previous)total+=p[i].previous.install_size?p[i].previous.install_size:1;
    j->cumulative=1;j->phase_base=0;j->phase_span=total;
    for(unsigned i=0;i<n;++i){
        if(!p[i].have_previous)continue;
        const EpicManifest *later[1u+EPIC_DLC_MAX];unsigned nl=0;for(unsigned k=i+1;k<n;++k)if(p[k].have_previous)later[nl++]=&p[k].previous;
        int vr=epic_install_verify(j->game,&p[i].previous,later,nl,j->cancel,epic_progress,j,&p[i].report);
        if(vr<0){int e=errno;j->cumulative=0;epic_pkgs_free(p,1u+EPIC_DLC_MAX);if(e==ECANCELED&&atomic_load(j->cancel))set_result(res,J_ABORT,DL_ERR_NONE,0);else io_failure(j,e,res);return;}
        p[i].have_report=1;if(vr==1){++damaged;files_bad+=p[i].report.files_bad+p[i].report.files_missing;}
        j->phase_base+=p[i].previous.install_size?p[i].previous.install_size:1;publish(j,1);
    }
    j->cumulative=0;diag_emit(DIAG_DOWNLOAD_STATE,4216,clampi(files_bad));
    if(!damaged){
        epic_pkgs_free(p,1u+EPIC_DLC_MAX);
        if(rec.state!=INSTALL_INSTALLED&&install_record_complete(&rec)&&install_set_state(j->game,INSTALL_INSTALLED,0)){io_failure(j,errno,res);return;}
        (void)install_commit_clear(j->game);set_result(res,J_DONE,DL_ERR_NONE,0);return;
    }
    (void)install_set_state(j->game,INSTALL_BROKEN,0);
    /* Repair: the packages are downloaded again where damaged (needs the Epic / GOG account). */
    pthread_mutex_lock(&j->dm->lock);int ready=is_gog(j->appid)?j->dm->gog_ready:j->dm->epic_ready;pthread_mutex_unlock(&j->dm->lock);
    if(!ready){epic_pkgs_free(p,1u+EPIC_DLC_MAX);set_result(res,J_RETRY,DL_ERR_OFFLINE,0);return;}
    if(is_gog(j->appid)){gog_repair(j,p,n);return;}
    /* Facts of every package (the game's DLC list may have changed: the record's packages are kept). */
    EpicPkg *q=NULL;unsigned m=0;
    if(epic_packages(j,&q,&m,res)){epic_pkgs_free(p,1u+EPIC_DLC_MAX);return;}
    for(unsigned i=0;i<m;++i)for(unsigned k=0;k<n;++k)if(p[k].id==q[i].id){
        if(p[k].have_previous){epic_manifest_free(&p[k].previous);p[k].have_previous=0;}   /* reloaded by the flow */
        q[i].report=p[k].report;q[i].have_report=p[k].have_report;p[k].have_report=0;memset(&p[k].report,0,sizeof(p[k].report));
        if(!q[i].have_report){q[i].have_report=1;}   /* lost stored manifest: no report, the package is rewritten */
    }
    epic_pkgs_free(p,1u+EPIC_DLC_MAX);
    j->dl_total=j->dl_done=0;
    InstallRecord again;int have=install_record_load(j->game,&again);
    if(!epic_assets_all(j,q,&m,res))epic_install_flow(j,q,m,&again,have,1);
    epic_pkgs_free(q,1u+EPIC_DLC_MAX);
}
/* The shared Epic/GOG installer requests distinct chunks referenced by files the manifest plan rewrites. */
static void package_estimate(Job *j,uint32_t id,uint64_t old,const EpicManifest *m,GameUpdate *data){
 EpicManifest previous;memset(&previous,0,sizeof(previous));EpicManifestPlan p;
 if((old&&epic_install_manifest_load(j->game,id,&previous))||epic_manifest_plan(m,old?&previous:NULL,&p)){
  data->download_known=data->disk_known=0;epic_manifest_free(&previous);return;
 }
 if(p.fold_conflicts||p.download_bytes>UINT64_MAX-data->download)data->download_known=0;
 else data->download+=p.download_bytes;
 for(uint32_t c=0;c<m->chunk_count;++c)if(p.chunk_needed[c]&&!m->chunks[c].file_size)data->download_known=0;
 update_delta(data,previous.install_size,m->install_size);
 epic_manifest_plan_free(&p);epic_manifest_free(&previous);
}
static size_t epic_manifest_limit(void){
 size_t limit=memory_headroom();return limit>EPIC_MANIFEST_MAX_BYTES?EPIC_MANIFEST_MAX_BYTES:limit;
}
/* Update check of an installed Epic game (download thread, between jobs). */
static void check_epic(Job *j){
 JobResult res={0};InstallRecord rec;EpicPkg *p=NULL;unsigned n=0;GameUpdate data={0};int update=DL_UPDATE_UNKNOWN;
 if(locate_installed(j,&res)||install_record_load(j->game,&rec)||rec.state!=INSTALL_INSTALLED||
    epic_packages(j,&p,&n,&res)||epic_assets_all(j,p,&n,&res))goto done;
 InstallDepot depots[INSTALL_MAX_DEPOTS];memset(depots,0,sizeof(depots));
 for(unsigned i=0;i<n;++i){EpicManifest probe={0};memcpy(probe.body_sha,p[i].assets.cdn.manifest_sha1,20);
  depots[i].depot_id=p[i].id;depots[i].target_gid=epic_install_gid(&probe);}
 update=up_to_date(&rec,depots,n)?DL_UPDATE_NONE:DL_UPDATE_AVAILABLE;
 if(update==DL_UPDATE_AVAILABLE){
  data.download_known=1;data.disk_known=n==1&&rec.depot_count==1;
  for(unsigned i=0;i<n&&!atomic_load(j->cancel);++i){
   uint64_t old=old_manifest(&rec,p[i].id);if(old==depots[i].target_gid)continue;
   EpicManifest m;size_t limit=epic_manifest_limit();
   if(!limit||epic_install_fetch_manifest(&p[i].assets,limit,j->cancel,&m,NULL)){data.download_known=data.disk_known=0;break;}
   package_estimate(j,p[i].id,old,&m,&data);epic_manifest_free(&m);
  }
 }
done:
 note_update(j,update,data);epic_pkgs_free(p,1u+EPIC_DLC_MAX);
}

/* ------------------------------------------------------------------ GOG (docs/GOG_INSTALL.md)
 * One record per game folder "gog-<n>": the game package (depot_id = the game id: base product, owned DLC, Galaxy depots;
 * manifest_gid = first 8 bytes of the MD5 of the selected depot manifest ids) and, when the build needs DOSBox/ScummVM-like
 * dependencies outside __redist, GOG_DEPENDENCY_PACKAGE. build_id = CRC-32 of the GOG build id. Content comes from
 * content-system.gog.com and the GOG CDN (gog_install.c, gog_cdn.c) through the shared engine on the download thread. */
static const char *gog_facts_dir(const DownloadManager *dm){return dm->gog.facts_dir&&dm->gog.facts_dir[0]?dm->gog.facts_dir:dm->state_dir;}
typedef struct {GogPlan plan;int have_plan;GogSource *src,*dep_src;EpicChunkSource source,dep_source;char *dirs[2];size_t dirs_size[2];} GogCtx;
static void gog_ctx_free(GogCtx *g){if(!g)return;if(g->have_plan)gog_plan_free(&g->plan);gog_source_free(g->src);gog_source_free(g->dep_src);
    for(int i=0;i<2;++i)memory_free(g->dirs[i]);memset(g,0,sizeof(*g));memory_free(g);}
/* Fresh account token for a secure link renewal (engine workers). */
static int gog_token_cb(void *ctx,char *token,size_t cap){
    DownloadManager *dm=ctx;GogToken *t=memory_alloc(sizeof(*t));if(!t)return -1;memset(t,0,sizeof(*t));
    int rc=dm->gog.session(dm->gog.context,t)||!t->access_token[0]||strlen(t->access_token)>=cap?-1:0;
    if(!rc)memcpy(token,t->access_token,strlen(t->access_token)+1);gog_token_wipe(t);memory_free(t);return rc;
}
static void gog_result(Job *j,int rc,int sys,JobResult *res){
    if(rc==EPIC_INSTALL_E_CANCELLED||atomic_load(j->cancel)){set_result(res,J_ABORT,DL_ERR_NONE,0);return;}
    if(rc==GOG_INSTALL_E_LEGACY){diag_emit(DIAG_DEPOT_FAILED,4252,1);set_result(res,J_FAILED,DL_ERR_NO_DEPOTS,0);return;}
    if(rc==GOG_INSTALL_E_GENERATION){diag_emit(DIAG_DEPOT_FAILED,4251,1);set_result(res,J_FAILED,DL_ERR_NO_DEPOTS,0);return;}
    if(rc==GOG_INSTALL_E_NO_BUILD){diag_emit(DIAG_DEPOT_FAILED,4253,0);set_result(res,J_FAILED,DL_ERR_NO_DEPOTS,0);return;}
    diag_emit(DIAG_DEPOT_FAILED,4250,rc>0&&rc<1000?rc:999);
    switch(rc){
    case EPIC_INSTALL_E_NETWORK:set_result(res,J_RETRY,DL_ERR_NETWORK,0);break;
    case EPIC_INSTALL_E_AUTH:set_result(res,J_FAILED,DL_ERR_NOT_OWNED,0);break;
    case EPIC_INSTALL_E_NOT_FOUND:set_result(res,J_FAILED,DL_ERR_NO_DEPOTS,0);break;
    case EPIC_INSTALL_E_SERVER:case EPIC_INSTALL_E_CDN:case EPIC_INSTALL_E_RESPONSE:case EPIC_INSTALL_E_MANIFEST:set_result(res,J_RETRY,DL_ERR_CDN,0);break;
    case EPIC_INSTALL_E_SPACE:set_result(res,J_FAILED,DL_ERR_SPACE,0);break;
    case EPIC_INSTALL_E_IO:io_failure(j,sys?sys:EIO,res);break;
    case EPIC_INSTALL_E_PLAN:set_result(res,J_FAILED,DL_ERR_PLAN,0);break;
    case EPIC_INSTALL_E_MEMORY:set_result(res,J_RETRY,DL_ERR_MEMORY,0);break;
    case EPIC_INSTALL_E_DAMAGED:set_result(res,J_RETRY,DL_ERR_DAMAGED,0);break;
    default:set_result(res,J_FAILED,DL_ERR_INTERNAL,0);break;
    }
}
static void gog_discover_links(DownloadManager *dm,const GogCdnList *list){
 char url[GOG_CDN_URL_MAX];unsigned char sample[16]={0};
 for(unsigned i=0;i<list->count;++i)if(gog_cdn_chunk_url(list,i,sample,url,sizeof(url))>=0)cdn_discover_url(dm,PROVIDER_GOG,url);
 wipe(url,sizeof(url));
}
/* Product, session, build/meta/owned/selection, dependencies and (links 1) the secure links of every product. A refused DLC
 * link (403/404) drops that DLC (note); a refused account token (401) waits for the account like a signed-out one. */
static int gog_prepare(Job *j,GogCtx **out,int links,JobResult *res){
    DownloadManager *dm=j->dm;*out=NULL;GogRegistry *reg=NULL;uint64_t product=0;
    if(gog_registry_load(gog_facts_dir(dm),&reg)){io_failure(j,errno?errno:EIO,res);return -1;}
    product=gog_registry_product(reg,j->appid);gog_registry_free(reg);
    if(!product){diag_emit(DIAG_DEPOT_FAILED,4259,0);set_result(res,J_RETRY,DL_ERR_OFFLINE,0);return -1;}   /* library not synchronized yet */
    GogCtx *g=memory_calloc(1,sizeof(*g));GogToken *t=memory_alloc(sizeof(*t));
    if(!g||!t){memory_free(g);memory_free(t);set_result(res,J_RETRY,DL_ERR_MEMORY,0);return -1;}
    memset(t,0,sizeof(*t));
    if(dm->gog.session(dm->gog.context,t)||!t->access_token[0]){gog_token_wipe(t);memory_free(t);memory_free(g);set_result(res,J_RETRY,DL_ERR_OFFLINE,0);return -1;}
    const char *lang=gog_language_code(download_game_language(dm,j->appid,NULL));
    int status=0,stage=0;unsigned retry=0;
    int rc=gog_install_resolve(t->access_token,product,lang,j->cancel,&g->plan,&status,&stage,&retry);
    if(rc){gog_token_wipe(t);memory_free(t);memory_free(g);
        diag_emit(DIAG_DEPOT_FAILED,stage==2?4254:4253,status>0&&status<1000?status:0);
        if(rc==EPIC_INSTALL_E_AUTH&&status==401){if(atomic_load(j->cancel))set_result(res,J_ABORT,DL_ERR_NONE,0);else set_result(res,J_RETRY,DL_ERR_OFFLINE,0);return -1;}
        gog_result(j,rc,0,res);cdn_retry_hint(res,retry);return -1;}
    g->have_plan=1;
    if((rc=gog_install_dependencies(&g->plan,j->cancel,&status,&retry))){gog_token_wipe(t);memory_free(t);diag_emit(DIAG_DEPOT_FAILED,4255,status>0&&status<1000?status:0);gog_ctx_free(g);gog_result(j,rc,0,res);cdn_retry_hint(res,retry);return -1;}
    unsigned depots=0;for(unsigned i=0;i<g->plan.meta.depot_count;++i)depots+=g->plan.meta.depots[i].selected;
    diag_emit(DIAG_DEPOT_STAGE,4260,(int)depots);diag_emit(DIAG_DEPOT_STAGE,4262,(int)g->plan.redist_skipped);diag_emit(DIAG_DEPOT_STAGE,4263,(int)g->plan.dep_count);
    if(links){
        GogCdnList *l=memory_alloc(sizeof(*l));g->src=gog_source_create(gog_token_cb,dm);g->dep_src=gog_source_create(gog_token_cb,dm);
        if(!l||!g->src||!g->dep_src){memory_free(l);gog_token_wipe(t);memory_free(t);gog_ctx_free(g);set_result(res,J_RETRY,DL_ERR_MEMORY,0);return -1;}
        for(unsigned i=0;!rc&&i<g->plan.product_count;){
            uint64_t prod=g->plan.products[i];rc=gog_cdn_secure_link(t->access_token,prod,j->cancel,l,&status);
            if(rc==EPIC_INSTALL_E_AUTH&&status==401){diag_emit(DIAG_DEPOT_FAILED,4256,status);break;}
            if(rc&&i&&(rc==EPIC_INSTALL_E_AUTH||rc==EPIC_INSTALL_E_NOT_FOUND)){   /* a DLC GOG refuses: skipped (note); slots renumbered */
                diag_emit(DIAG_DEPOT_FAILED,4258,status);++j->skipped;rc=gog_install_drop_product(&g->plan,prod);i=0;continue;}
            if(rc){diag_emit(DIAG_DEPOT_FAILED,4256,status>0&&status<1000?status:0);break;}
            gog_discover_links(dm,l);if(gog_source_set(g->src,i,prod,l)){rc=EPIC_INSTALL_E_MEMORY;break;}++i;}
        if(!rc&&g->plan.dep_count){rc=gog_cdn_open_link(j->cancel,l,&status);if(!rc)gog_discover_links(dm,l);if(!rc&&gog_source_set(g->dep_src,0,0,l))rc=EPIC_INSTALL_E_MEMORY;if(rc)diag_emit(DIAG_DEPOT_FAILED,4256,status>0&&status<1000?status:0);}
        gog_cdn_wipe(l);memory_free(l);
        if(rc){gog_token_wipe(t);memory_free(t);gog_ctx_free(g);
            if(rc==EPIC_INSTALL_E_AUTH&&status==401){if(atomic_load(j->cancel))set_result(res,J_ABORT,DL_ERR_NONE,0);else set_result(res,J_RETRY,DL_ERR_OFFLINE,0);}
            else gog_result(j,rc,0,res);return -1;}
        gog_source_bind(g->src,&g->source);gog_source_bind(g->dep_src,&g->dep_source);
    }
    gog_token_wipe(t);memory_free(t);*out=g;return 0;
}
/* Packages of the plan: the game, then the dependencies (when the build has any). */
static unsigned gog_packages(Job *j,const GogCtx *g,EpicPkg *p,InstallDepot *depots){
    unsigned n=0;p[n].id=j->appid;depots[n].depot_id=j->appid;depots[n].target_gid=gog_install_gid(g->plan.digest);++n;
    if(g->plan.dep_count){p[n].id=GOG_DEPENDENCY_PACKAGE;depots[n].depot_id=GOG_DEPENDENCY_PACKAGE;depots[n].target_gid=gog_install_gid(g->plan.dep_digest);++n;}
    return n;
}
/* Install/update, or repair after "Sprawdź pliki" (p[i].have_report: damage of the stored manifests). */
static void gog_flow(Job *j,GogCtx *g,EpicPkg *p,unsigned n,const InstallRecord *rec,int have,int untrusted){
    JobResult *res=&j->result;DownloadManager *dm=j->dm;
    InstallDepot depots[INSTALL_MAX_DEPOTS];memset(depots,0,sizeof(depots));
    {EpicPkg tmp[2];memset(tmp,0,sizeof(tmp));unsigned m=gog_packages(j,g,tmp,depots);(void)m;}
    uint32_t build=epic_install_build_id(g->plan.meta.build_id[0]?g->plan.meta.build_id:g->plan.build.build_id);
    int repair=0;for(unsigned i=0;i<n;++i)repair|=p[i].have_report;
    if(have==0&&!repair&&!untrusted&&up_to_date(rec,depots,n)){
        (void)install_commit_clear(j->game);note_installed(dm,j->appid,j->target.id,build,DL_UPDATE_NONE);set_result(res,J_DONE,DL_ERR_NONE,0);return;}
    if(have==0&&rec->state==INSTALL_INSTALLED&&prepare_game(j,DL_OP_UPDATE,res))return;
    if(probe_target(j,res))return;
    InstallRecord begun;
    if(install_begin(j->target.games,j->appid,j->target.id,depots,n,&begun)){io_failure(j,errno,res);return;}
    set_phase(j,DL_PHASE_MANIFEST);
    for(unsigned i=0;i<n;++i){
        uint64_t old=0;for(unsigned k=0;k<begun.depot_count;++k)if(begun.depots[k].depot_id==p[i].id)old=begun.depots[k].manifest_gid;
        p[i].work=old!=depots[i].target_gid||untrusted||(p[i].have_report&&(p[i].report.files_bad||p[i].report.files_missing))||install_commit_pending(j->game)>0;
        if(old||p[i].have_report){int lr=epic_install_manifest_load(j->game,p[i].id,&p[i].previous);
            if(lr<0&&errno!=EBADMSG){io_failure(j,errno,res);return;}p[i].have_previous=lr==0;}
        if(!p[i].work&&p[i].have_previous)continue;
        p[i].work=1;int dep=p[i].id==GOG_DEPENDENCY_PACKAGE,status=0,parse=0;unsigned retry=0;
        int rc=gog_install_fetch_package(&g->plan,dep,j->cancel,&p[i].target,&g->dirs[dep],&g->dirs_size[dep],&status,&parse,&retry);
        if(rc){diag_emit(DIAG_DEPOT_FAILED,4255,parse?-parse:status>0&&status<1000?status:0);gog_result(j,rc,0,res);cdn_retry_hint(res,retry);return;}
        p[i].have_target=1;
    }
    /* Packages that left (the dependencies of an older build): their files go unless another package lists them. */
    for(unsigned k=0;k<begun.depot_count;++k){
        const InstallDepot *d=&begun.depots[k];if(d->target_gid)continue;
        EpicManifest gone;memset(&gone,0,sizeof(gone));int lr=epic_install_manifest_load(j->game,d->depot_id,&gone);
        const EpicManifest *keep[2];unsigned nk=0;for(unsigned i=0;i<n&&nk<2;++i)keep[nk++]=p[i].have_target?&p[i].target:p[i].have_previous?&p[i].previous:NULL;
        if(lr<0&&errno!=EBADMSG){io_failure(j,errno,res);return;}
        int x=epic_install_remove_package(j->game,d->depot_id,lr==0?&gone:NULL,keep,nk);if(lr==0)epic_manifest_free(&gone);
        if(x){io_failure(j,errno,res);return;}
        InstallRecord r;if(install_record_load(j->game,&r)){io_failure(j,errno?errno:EIO,res);return;}
        unsigned m=0;for(unsigned x2=0;x2<r.depot_count;++x2)if(r.depots[x2].depot_id!=d->depot_id)r.depots[m++]=r.depots[x2];
        for(unsigned x2=m;x2<r.depot_count;++x2)memset(&r.depots[x2],0,sizeof(r.depots[x2]));
        r.depot_count=m;if(install_record_save(j->game,&r)){io_failure(j,errno,res);return;}
    }
    if(untrusted){
        set_phase(j,DL_PHASE_VERIFY);
        for(unsigned i=0;i<n;++i){if(!p[i].work||!p[i].have_previous||p[i].have_report)continue;
            int vr=epic_install_verify(j->game,&p[i].previous,NULL,0,j->cancel,epic_progress,j,&p[i].report);
            if(vr<0){if(errno==ECANCELED&&atomic_load(j->cancel))set_result(res,J_ABORT,DL_ERR_NONE,0);else io_failure(j,errno,res);return;}
            p[i].have_report=1;}
    }
    for(unsigned i=0;i<n;++i){
        if(!p[i].work||!p[i].have_report||!p[i].have_previous)continue;
        if(!(p[i].rewrite=memory_calloc(p[i].target.file_count?p[i].target.file_count:1,1))){set_result(res,J_RETRY,DL_ERR_MEMORY,0);return;}
        for(uint32_t f=0;f<p[i].previous.file_count;++f)if(p[i].report.bad[f]){
            const EpicManifestFile *t=epic_manifest_find(&p[i].target,p[i].previous.files[f].name);if(t)p[i].rewrite[t-p[i].target.files]=1;}
    }
    set_phase(j,DL_PHASE_PLAN);shrink_covers(j);
    for(unsigned i=0;i<n;++i){
        if(!p[i].work)continue;int dep=p[i].id==GOG_DEPENDENCY_PACKAGE;
        const EpicManifest *others[2];unsigned no=0;
        for(unsigned k=0;k<n;++k)if(k!=i)others[no++]=p[k].have_target?&p[k].target:p[k].have_previous?&p[k].previous:NULL;
        EpicPackageSpec spec;memset(&spec,0,sizeof(spec));
        spec.game_dir=j->game;spec.package=p[i].id;spec.target=&p[i].target;spec.previous=p[i].have_previous?&p[i].previous:NULL;spec.rewrite=p[i].rewrite;
        spec.others=others;spec.other_count=no;spec.source=dep?&g->dep_source:&g->source;spec.workers=dm->connections<EPIC_INSTALL_WORKERS?dm->connections:EPIC_INSTALL_WORKERS;
        spec.buffer_budget=DOWNLOAD_GOG_BUFFER_BUDGET;spec.reserve=console_reserve(&j->target);spec.cancel=j->cancel;spec.progress=epic_progress;spec.ctx=j;spec.cdn_prepare=epic_measure;spec.cdn_failed=epic_cdn_failed;
        EpicPackageStats st;j->epic_dl_base=j->dl_done;j->epic_write_base=j->write_done;
        int rc=epic_install_package(&spec,&st);
        j->files_total+=st.files_total;
        if(st.renewals)diag_emit(DIAG_DEPOT_STAGE,4264,(int)st.renewals);
        if(rc){if(st.chunk_error||st.http_status)diag_emit(DIAG_DEPOT_FAILED,4257,st.http_status?st.http_status:-st.chunk_error);gog_result(j,rc,st.sys_errno,res);cdn_retry_hint(res,st.retry_after);return;}
        j->files_done+=st.files_done;j->dl_done=j->epic_dl_base+st.download_done;j->write_done=j->epic_write_base+st.write_done;
        diag_emit(DIAG_DEPOT_STAGE,32,clampi(st.files_done));
        if(gog_install_create_dirs(j->game,g->dirs[dep],g->dirs_size[dep])){io_failure(j,errno,res);return;}
        InstallRecord r;if(install_record_load(j->game,&r)){io_failure(j,errno?errno:EIO,res);return;}
        for(unsigned k=0;k<r.depot_count;++k)if(r.depots[k].depot_id==p[i].id){r.depots[k].manifest_gid=r.depots[k].target_gid;r.depots[k].size=p[i].target.install_size;}
        r.size_on_disk=0;for(unsigned k=0;k<r.depot_count;++k)r.size_on_disk+=r.depots[k].size;
        if(install_record_save(j->game,&r)){io_failure(j,errno,res);return;}
        (void)epic_install_commit_done(j->game,p[i].id);
    }
    /* Launch facts of the installed build (goggame-<id>.info: primary FileTask). */
    GogInstallInfo *info=memory_calloc(1,sizeof(*info));if(!info){set_result(res,J_RETRY,DL_ERR_MEMORY,0);return;}
    const EpicManifest *gm=NULL,*dm2=NULL;
    for(unsigned i=0;i<n;++i){const EpicManifest *m=p[i].have_target?&p[i].target:p[i].have_previous?&p[i].previous:NULL;if(p[i].id==GOG_DEPENDENCY_PACKAGE)dm2=m;else gm=m;}
    int ir=gog_install_info_build(j->game,&g->plan,j->appid,gm,dm2,info),e=errno;
    int saved=ir?-1:gog_install_info_save(j->game,info);if(!ir)e=errno;
    diag_emit(DIAG_DEPOT_STAGE,4261,(info->flags&GOG_INFO_TASK)?1:0);
    memset(info,0,sizeof(*info));memory_free(info);
    if(saved){io_failure(j,e,res);return;}
    InstallRecord done;
    if(install_record_load(j->game,&done)||!install_record_complete(&done)){set_result(res,J_RETRY,DL_ERR_DAMAGED,0);return;}
    if(done.build_id!=build){done.build_id=build;(void)install_record_save(j->game,&done);}
    if(done.state!=INSTALL_INSTALLED&&install_set_state(j->game,INSTALL_INSTALLED,0)){io_failure(j,errno,res);return;}
    (void)install_commit_clear(j->game);
    note_installed(dm,j->appid,j->target.id,build,DL_UPDATE_NONE);
    set_result(res,J_DONE,DL_ERR_NONE,0);
}
static void job_install_gog(Job *j){
    JobResult *res=&j->result;
    if(j->op==DL_OP_UPDATE){if(locate_installed(j,res))return;}
    else{
        if(find_target(j->dm,j->target_id,&j->target)){set_result(res,J_RETRY,DL_ERR_STORAGE,0);return;}
        if(probe_target(j,res))return;
        if(install_game_dir(j->target.games,j->appid,j->game,sizeof(j->game))){set_result(res,J_FAILED,DL_ERR_IO,0);return;}
    }
    InstallRecord rec;int have=install_record_load(j->game,&rec);
    if(have<0&&errno!=EBADMSG){io_failure(j,errno,res);return;}
    j->fresh=j->op==DL_OP_INSTALL&&have==1;
    int pending=have==0?install_commit_pending(j->game):0;
    int untrusted=have==0&&(rec.state==INSTALL_VERIFYING||rec.state==INSTALL_BROKEN||pending!=0);
    if(have==0&&(rec.state==INSTALL_REMOVING||(rec.flags&INSTALL_FLAG_MOVING))){set_result(res,J_FAILED,DL_ERR_BUSY,0);return;}
    set_phase(j,DL_PHASE_APPINFO);
    GogCtx *g=NULL;if(gog_prepare(j,&g,1,res))return;
    if(j->skipped){diag_emit(DIAG_DOWNLOAD_STATE,4225,(int)j->skipped);publish(j,1);}
    set_phase(j,DL_PHASE_DEPOTS);
    EpicPkg *p=memory_calloc(2,sizeof(*p));InstallDepot depots[INSTALL_MAX_DEPOTS];memset(depots,0,sizeof(depots));
    if(!p){gog_ctx_free(g);set_result(res,J_RETRY,DL_ERR_MEMORY,0);return;}
    unsigned n=gog_packages(j,g,p,depots);
    gog_flow(j,g,p,n,&rec,have,untrusted);
    epic_pkgs_free(p,2);gog_ctx_free(g);
}
/* "Sprawdź pliki" found damage: the plan again (account needed) and the damaged files rewritten. */
static void gog_repair(Job *j,EpicPkg *p,unsigned n){
    JobResult *res=&j->result;GogCtx *g=NULL;
    if(gog_prepare(j,&g,1,res)){epic_pkgs_free(p,1u+EPIC_DLC_MAX);return;}
    EpicPkg *q=memory_calloc(2,sizeof(*q));InstallDepot depots[INSTALL_MAX_DEPOTS];memset(depots,0,sizeof(depots));
    if(!q){gog_ctx_free(g);epic_pkgs_free(p,1u+EPIC_DLC_MAX);set_result(res,J_RETRY,DL_ERR_MEMORY,0);return;}
    unsigned m=gog_packages(j,g,q,depots);
    for(unsigned i=0;i<m;++i){int found=0;for(unsigned k=0;k<n;++k)if(p[k].id==q[i].id){found=1;
        if(p[k].have_previous){epic_manifest_free(&p[k].previous);p[k].have_previous=0;}
        q[i].report=p[k].report;q[i].have_report=p[k].have_report;p[k].have_report=0;memset(&p[k].report,0,sizeof(p[k].report));
        if(!q[i].have_report)q[i].have_report=1;}
        if(!found)q[i].have_report=1;}
    epic_pkgs_free(p,1u+EPIC_DLC_MAX);j->dl_total=j->dl_done=0;
    InstallRecord again;int have=install_record_load(j->game,&again);
    gog_flow(j,g,q,m,&again,have,1);
    epic_pkgs_free(q,2);gog_ctx_free(g);
}
/* GOG uses the same package planner on content-system manifests. */
static void check_gog(Job *j){
 JobResult res={0};InstallRecord rec;GogCtx *g=NULL;GameUpdate data={0};int update=DL_UPDATE_UNKNOWN;
 if(locate_installed(j,&res)||install_record_load(j->game,&rec)||rec.state!=INSTALL_INSTALLED||gog_prepare(j,&g,0,&res))goto done;
 InstallDepot depots[INSTALL_MAX_DEPOTS]={0};EpicPkg tmp[2]={0};
 unsigned n=gog_packages(j,g,tmp,depots);
 update=up_to_date(&rec,depots,n)?DL_UPDATE_NONE:DL_UPDATE_AVAILABLE;
 if(update==DL_UPDATE_AVAILABLE){
  data.download_known=1;data.disk_known=n==1&&rec.depot_count==1;
  for(unsigned i=0;i<n&&!atomic_load(j->cancel);++i){
   uint64_t old=old_manifest(&rec,tmp[i].id);if(old==depots[i].target_gid)continue;
   EpicManifest m;char *dirs=NULL;size_t size=0;int status=0,parse=0;
   int rc=gog_install_fetch_package(&g->plan,i!=0,j->cancel,&m,&dirs,&size,&status,&parse,NULL);memory_free(dirs);
   if(rc){data.download_known=data.disk_known=0;break;}
   package_estimate(j,tmp[i].id,old,&m,&data);epic_manifest_free(&m);
  }
 }
done:
 note_update(j,update,data);gog_ctx_free(g);
}

/* ------------------------------------------------------------------ uninstall / move */
static int cloud_idle_locked(DownloadManager *dm);
static void cloud_release(DmCloud *c);
/* A Cloud decision waiting for the player was checked against the game's
 * current folder: once the game moves or goes away it is dropped (failed,
 * "check again") so a later choice never syncs the old path. */
static void cloud_drop_pending(DownloadManager *dm,uint32_t appid){
 pthread_mutex_lock(&dm->lock);DmCloud *c=&dm->cloud;
 if(cloud_idle_locked(dm)&&c->state==DL_CLOUD_DECISION&&c->appid==appid){
  cloud_release(c);c->state=DL_CLOUD_FAILED;c->failure=STEAM_CLOUD_E_LOCAL_CHANGED;++c->revision;changed_locked(dm);
  diag_emit(DIAG_DOWNLOAD_STATE,4223,0);
 }
 pthread_mutex_unlock(&dm->lock);
}
static void job_uninstall(Job *j){
 JobResult *res=&j->result;
 if(locate_installed(j,res))return;
 cloud_drop_pending(j->dm,j->appid);
 if(prepare_game(j,DL_OP_UNINSTALL,res))return;
 set_phase(j,DL_PHASE_REMOVE);
 int rc=install_remove(j->target.games,j->appid,j->cancel);
 if(rc<0){if(errno==ECANCELED&&atomic_load(j->cancel))set_result(res,J_ABORT,DL_ERR_NONE,0);else io_failure(j,errno,res);return;}
 set_result(res,J_DONE,DL_ERR_NONE,0);
}
static void job_move(Job *j){
 JobResult *res=&j->result;
 if(locate_installed(j,res))return;
 if(j->dest_id==j->target.id){set_result(res,J_DONE,DL_ERR_NONE,0);return;}
 cloud_drop_pending(j->dm,j->appid);
 StorageTarget dest;
 if(find_target(j->dm,j->dest_id,&dest)){set_result(res,J_RETRY,DL_ERR_STORAGE,0);return;}
 if(storage_target_probe(&dest)){status_failure(dest.status,res);return;}   /* FULL: no space, not an endless retry */
 if(prepare_game(j,DL_OP_MOVE,res))return;
 set_phase(j,DL_PHASE_MOVE);
 if(install_move_ex(&j->target,&dest,j->appid,console_reserve(&dest),j->cancel,store_progress,j)){
  int e=errno;
  if(e==ECANCELED&&atomic_load(j->cancel)){set_result(res,J_ABORT,DL_ERR_NONE,0);return;}
  if(e==ENOSPC){set_result(res,J_FAILED,DL_ERR_SPACE,0);return;}
  if(storage_target_probe(&dest)){j->target=dest;storage_failure(j,res);return;}
  io_failure(j,e,res);return;
 }
 set_result(res,J_DONE,DL_ERR_NONE,0);
}

/* ------------------------------------------------------------------ cancellation cleanup
 * Download thread. A cancelled fresh install loses its partial folder; a
 * cancelled update keeps the installed version: staging copies and journals
 * of unfinished depots are deleted (install_store layout, docs/INSTALL_STORE.md)
 * and the record points at the installed manifests again. */
static void discard_depot_work(const char *game,uint32_t depot){
 char path[STORAGE_PATH_MAX],prefix[24];
 if(snprintf(path,sizeof(path),"%s/" INSTALL_META "/journal-%u.bin",game,(unsigned)depot)<(int)sizeof(path))(void)unlink(path);
 if(snprintf(path,sizeof(path),"%s/" INSTALL_META "/verified-%u.bin",game,(unsigned)depot)<(int)sizeof(path))(void)unlink(path);
 if(snprintf(path,sizeof(path),"%s/" INSTALL_META "/staging",game)>=(int)sizeof(path))return;
 snprintf(prefix,sizeof(prefix),"%u-",(unsigned)depot);size_t plen=strlen(prefix);
 AppDir *d=app_dir_open(path);if(!d)return;
 char names[16][64];unsigned found;
 /* Collect then delete (the listing buffer is invalidated by changes). */
 do{
  found=0;const char *name;unsigned type;
  while(found<16&&(name=app_dir_next(d,&type))!=NULL)if(!strncmp(name,prefix,plen)&&strlen(name)<64)snprintf(names[found++],64,"%s",name);
  for(unsigned i=0;i<found;++i){char p[STORAGE_PATH_MAX];struct stat st;
   if(snprintf(p,sizeof(p),"%s/%s",path,names[i])<(int)sizeof(p)&&!lstat(p,&st)&&S_ISREG(st.st_mode))(void)unlink(p);}
 }while(found==16);
 app_dir_close(d);
}
static void cleanup_cancelled(DownloadManager *dm,uint32_t appid,int op){
 for(unsigned t=0;t<dm->targets.count;++t){
  const StorageTarget *target=&dm->targets.targets[t];if(target->status!=STORAGE_STATUS_READY&&target->status!=STORAGE_STATUS_FULL)continue;
  char game[STORAGE_PATH_MAX];InstallRecord rec;
  if(install_game_dir(target->games,appid,game,sizeof(game))||install_record_load(game,&rec)||rec.appid!=appid)continue;
  /* A cancelled "Sprawdź pliki" starts from the first file next time. */
  if(op==DL_OP_VERIFY)(void)install_verify_discard(game);
  if(rec.state==INSTALL_REMOVING||(rec.flags&INSTALL_FLAG_MOVING)||rec.state==INSTALL_INSTALLED)continue;
  /* A cancelled repair keeps its staged work (resumed by the next check) and
   * leaves the game marked damaged. */
  if(op==DL_OP_VERIFY){if(rec.state!=INSTALL_BROKEN){(void)install_set_state(game,INSTALL_BROKEN,0);diag_emit(DIAG_DOWNLOAD_STATE,4217,3);}continue;}
  int installed=0;for(unsigned i=0;i<rec.depot_count;++i)if(rec.depots[i].manifest_gid)installed=1;
  /* A first install that never completed goes, even when some of its depots
   * were already committed (it would otherwise look installed without them). */
  int fresh=(rec.flags&INSTALL_FLAG_FRESH)!=0;
  if((!installed||fresh)&&op==DL_OP_INSTALL){(void)install_remove(target->games,appid,&dm->stopping);diag_emit(DIAG_DOWNLOAD_STATE,4217,1);continue;}
  if(!installed||fresh||rec.state==INSTALL_BROKEN)continue; /* a repair or interrupted commit: "Sprawdź pliki" fixes it */
  /* An interrupted commit already replaced or removed files: the old build is
   * gone and its staged successor must stay. Marked damaged for the repair. */
  if(rec.state==INSTALL_VERIFYING||install_commit_pending(game)!=0){(void)install_set_state(game,INSTALL_BROKEN,0);diag_emit(DIAG_DOWNLOAD_STATE,4217,4);continue;}
  InstallRecord r=rec;r.depot_count=0;
  for(unsigned i=0;i<rec.depot_count;++i){
   InstallDepot d=rec.depots[i];
   if(d.target_gid!=d.manifest_gid){discard_depot_work(game,d.depot_id);if(GAME_ID_PROVIDER(appid)==PROVIDER_EPIC||GAME_ID_PROVIDER(appid)==PROVIDER_GOG)(void)epic_install_discard(game,d.depot_id);}
   if(!d.manifest_gid)continue;
   d.target_gid=d.manifest_gid;r.depots[r.depot_count++]=d;
  }
  r.state=INSTALL_INSTALLED;r.updated_utc=now_utc();
  (void)install_record_save(game,&r);diag_emit(DIAG_DOWNLOAD_STATE,4217,2);
 }
}

/* ------------------------------------------------------------------ update checks */
static uint64_t steam_disk_bytes(const SteamManifest *m,GameUpdate *data){
 uint64_t size=0;
 for(unsigned f=0;f<m->file_count;++f){const SteamManifestFile *file=&m->files[f];
  if(file->flags&STEAM_FILE_SYMLINK)data->disk_known=0;
  if(file->flags&(STEAM_FILE_SYMLINK|STEAM_FILE_DIRECTORY))continue;
  if(file->size>UINT64_MAX-size){data->disk_known=0;return 0;}size+=file->size;
 }
 return size;
}
static void steam_estimate(Job *j,const InstallRecord *rec,const InstallDepot *sel,unsigned n,GameUpdate *data,JobResult *res){
 InstallRecord diff={0};
 for(unsigned i=0;i<n;++i){diff.depots[i]=sel[i];diff.depots[i].manifest_gid=old_manifest(rec,sel[i].depot_id);}
 diff.depot_count=n;
 for(unsigned i=0;i<rec->depot_count;++i){const InstallDepot *d=&rec->depots[i];unsigned k=0;
  while(k<n&&sel[k].depot_id!=d->depot_id)++k;
  if(k==n&&d->manifest_gid){if(diff.depot_count==INSTALL_MAX_DEPOTS)return;
   diff.depots[diff.depot_count++]=(InstallDepot){.depot_id=d->depot_id,.manifest_gid=d->manifest_gid};}}
 if(depots_setup(j,&diff,res)||manifests_load(j,res)||atomic_load(j->cancel)||build_plans(j,0,1,res))return;
 data->download_known=1;data->disk_known=n==1&&rec->depot_count==1&&diff.depot_count==1;
 for(unsigned i=0;i<j->depot_count;++i){DepotWork *w=&j->depots[i];if(w->skip)continue;
  if(w->old_gid&&!w->have_previous){data->download_known=data->disk_known=0;return;}
  if(w->plan.download_bytes>UINT64_MAX-data->download)data->download_known=0;
  else data->download+=w->plan.download_bytes;
  uint64_t before=steam_disk_bytes(&w->previous,data),after=steam_disk_bytes(&w->manifest,data);update_delta(data,before,after);
 }
}
/* A preview must not publish the other branch's size, skip list or update in the live caches. */
static void check_one(Job *j,SteamBranchView *preview){
 DownloadManager *dm=j->dm;uint32_t appid=j->appid;JobResult res={0};GameUpdate data={0};int update=DL_UPDATE_UNKNOWN;
 InstallRecord rec;
 if(locate_installed(j,&res)||install_record_load(j->game,&rec))goto done;
 if(rec.state!=INSTALL_INSTALLED&&(!preview||(rec.state!=INSTALL_BROKEN&&rec.state!=INSTALL_UPDATING)))goto done;
 if(!(j->info=memory_alloc(sizeof(*j->info))))goto done;
 CmRequest r;memset(&r,0,sizeof(r));r.op=CM_APP_INFO;r.appid=appid;r.info=j->info;r.dlc_owned=j->dlc_owned;r.unlicensed=j->unlicensed;r.branch=j->branch;
 int rc=cm_call(dm,j->owner,&r,j->cancel);
 if(rc){if(rc==STEAM_BRANCH_UNAVAILABLE)res.error=DL_ERR_BRANCH;goto done;}
 /* Depots Steam refused for this build stay out of the comparison. */
 uint32_t skipped[INSTALL_MAX_DEPOTS],skip_build=0;unsigned nskip=0;
 if(j->branch[0]||*branch_locked(j->dm,j->appid)||install_skipped_load(j->game,&skip_build,skipped,INSTALL_MAX_DEPOTS,&nskip)||skip_build!=j->info->build_id)nskip=0;
 uint32_t sel[STEAM_APPINFO_DEPOTS];InstallOptions opts;if(install_options_load(j->game,&opts))memset(&opts,0,sizeof(opts));
 int n=select_depots(dm_game_language(dm,appid,j->info),j->info,j->dlc_owned,j->unlicensed,skipped,nskip,&opts,sel,NULL);
 if(n==STEAM_BRANCH_UNAVAILABLE)res.error=DL_ERR_BRANCH;
 if(n>0&&n<=(int)INSTALL_MAX_DEPOTS){
  InstallDepot depots[INSTALL_MAX_DEPOTS]={0};
  for(int i=0;i<n;++i){depots[i].depot_id=j->info->depots[sel[i]].depot_id;depots[i].target_gid=j->info->depots[sel[i]].manifest_gid;}
  update=up_to_date(&rec,depots,(unsigned)n)?DL_UPDATE_NONE:DL_UPDATE_AVAILABLE;
  if(!preview){uint64_t install,download;sizes_of(j->info,sel,n,&install,&download);
   pthread_mutex_lock(&dm->lock);SizeResult *s=&dm->sizes[dm->size_next++%DL_SIZE_SLOTS];*s=(SizeResult){appid,1,install,download};pthread_mutex_unlock(&dm->lock);}
  if(update==DL_UPDATE_AVAILABLE){
   /* Keys as the update job asks them (keys_first): a refused key or manifest code of a non-base depot drops that depot and
    * is saved for this build, so neither the estimate nor the following job asks Steam for it again; when only refused
    * depots changed there is no update. A refused base depot without proof of ownership leaves the size unknown. */
   int k=keys_first(j,&rec,0,depots,n,skipped,nskip,&res);
   if(!preview&&!j->branch[0]&&k>=0&&j->refused_changed)(void)install_skipped_save(j->game,j->info->build_id,j->refused,j->refused_count);
   if(k>0&&up_to_date(&rec,depots,(unsigned)k))update=DL_UPDATE_NONE;
   else if(k>0)steam_estimate(j,&rec,depots,(unsigned)k,&data,&res);
  }
 }
done:
 if(preview){
  preview->state=res.error==DL_ERR_BRANCH?BRANCH_MISSING:update==DL_UPDATE_UNKNOWN?BRANCH_FAILED:BRANCH_CONFIRM;
  preview->known=update!=DL_UPDATE_UNKNOWN&&rec.state==INSTALL_INSTALLED&&(update==DL_UPDATE_NONE||data.download_known);
  preview->download=data.download;
 }else{
  if(res.error==DL_ERR_BRANCH){
   pthread_mutex_lock(&dm->lock);
   for(unsigned i=0;i<dm->installed_count;++i)if(dm->installed[i].appid==appid){
    dm->installed[i].update=DL_UPDATE_UNKNOWN;dm->installed[i].update_queued=0;dm->check_dirty=1;}
   pthread_mutex_unlock(&dm->lock);
  }
  note_update(j,update,data);
 }
}
/* The chunk a Steam sample downloads: the largest (compressed) one of the manifest. Chunk 0 - the first file's first chunk,
 * often a few hundred bytes - measured the round trip instead of the link: "0,00 MB/s" for every Steam server (1.4.3).
 * Keeps the larger of best and this manifest's largest; only the metadata, the caller frees the manifest. */
static void probe_pick(const SteamManifest *m,SteamProbeChunk *best){
 if(!m->chunk_count)return;uint32_t c=0;
 for(uint32_t i=1;i<m->chunk_count;++i)if(m->chunks[i].size_compressed>m->chunks[c].size_compressed)c=i;
 if(best->depot&&m->chunks[c].size_compressed<=best->size)return;
 best->depot=m->depot_id;best->size=m->chunks[c].size_compressed;memcpy(best->sha,m->chunks[c].sha,sizeof(best->sha));
}
static void test_steam_cdn(Job *j){
 JobResult res={0};SteamManifest m;InstallRecord rec;SteamProbeChunk best;memset(&best,0,sizeof(best));
 if(servers_load(j,&res)||!j->appid)return;
 if(!locate_installed(j,&res)&&!install_record_load(j->game,&rec)){
  /* Installed: the largest chunk of all depots (one manifest in memory at a time). */
  for(unsigned i=0;i<rec.depot_count&&!atomic_load(j->cancel);++i){
   if(install_manifest_load(j->game,rec.depots[i].depot_id,&m))continue;
   probe_pick(&m,&best);install_manifest_release(&m);
  }
  if(best.depot){if(!atomic_load(j->cancel)){j->dm->cdn_test_until=now_ms()+DL_CDN_TEST_MS;steam_measure(j,&best);}return;}
 }
 if(needs_branch(j->dm,j->appid))return;
 strcpy(j->branch,branch_locked(j->dm,j->appid));
 if(app_info(j,&res))return;
 /* No installed manifest: the smallest selected depots first, manifest at most DL_CDN_TEST_MANIFEST bytes, three tries, all
  * within one DL_CDN_TEST_PREP_MS budget (manifest requests and their retries; checked before each depot and request); the first with a chunk of at least
  * STEAM_CDN_PROBE_MIN bytes is measured, else (or when the budget runs out) the largest chunk found. Each manifest is freed
  * before the next is fetched: only the chosen chunk's metadata is kept (review fix: memory headroom of the next fetch). */
 uint32_t sel[STEAM_APPINFO_DEPOTS];int n=select_depots(dm_game_language(j->dm,j->appid,j->info),j->info,j->dlc_owned,j->unlicensed,NULL,0,NULL,sel,NULL);
 for(int a=1;a<n;++a)for(int b=a;b>0;--b){uint64_t x=j->info->depots[sel[b-1]].size,y=j->info->depots[sel[b]].size;
  if((x?x:UINT64_MAX)<=(y?y:UINT64_MAX))break;uint32_t t=sel[b];sel[b]=sel[b-1];sel[b-1]=t;}
 unsigned prep=DL_CDN_TEST_PREP_MS;
#ifdef DOWNLOAD_MANAGER_TEST
 if(cdn_test_timeout)prep=cdn_test_timeout;   /* harness: the CDN timeout (2 s by default) */
#endif
 j->manifest_cap=DL_CDN_TEST_MANIFEST;j->manifest_deadline=now_ms()+prep;
 for(int i=0;i<n&&i<3&&!atomic_load(j->cancel)&&now_ms()<j->manifest_deadline;++i){
  const SteamDepotInfo *d=&j->info->depots[sel[i]];DepotWork w={.depot_id=d->depot_id,.gid=d->manifest_gid};
  map_containing(j,&w);
  if(depot_key(j,&w,&res)||fetch_manifest(j,&w,&res)){wipe(w.key,sizeof(w.key));wipe(&w.code,sizeof(w.code));if(res.outcome==J_ABORT||atomic_load(j->cancel))break;memset(&res,0,sizeof(res));continue;}
  wipe(w.key,sizeof(w.key));wipe(&w.code,sizeof(w.code));
  probe_pick(&w.manifest,&best);steam_manifest_free(&w.manifest);
  if(best.depot&&best.size>=STEAM_CDN_PROBE_MIN)break;
 }
 j->manifest_deadline=0;
 if(best.depot&&!atomic_load(j->cancel)){j->dm->cdn_test_until=now_ms()+DL_CDN_TEST_MS;steam_measure(j,&best);}
}
static void test_epic_cdn(Job *j){
 JobResult res={0};EpicPkg *p=NULL;unsigned n=0;InstallRecord rec;
 if(!epic_packages(j,&p,&n,&res)&&!epic_assets_all(j,p,&n,&res)){
  EpicManifest m;size_t limit=epic_manifest_limit();if(limit>DL_CDN_TEST_MANIFEST)limit=DL_CDN_TEST_MANIFEST;
  /* An installed, current package needs no manifest download: its stored manifest names the same chunks. */
  EpicManifest probe={0};memcpy(probe.body_sha,p[0].assets.cdn.manifest_sha1,20);
  int stored=!locate_installed(j,&res)&&!install_record_load(j->game,&rec)&&old_manifest(&rec,p[0].id)==epic_install_gid(&probe)&&
             !epic_install_manifest_load(j->game,p[0].id,&m);
  if(stored||(limit&&!epic_install_fetch_manifest(&p[0].assets,limit,j->cancel,&m,NULL))){
   char manual[128],automatic[128];j->dm->cdn_test_until=now_ms()+DL_CDN_TEST_MS;
   if(m.chunk_count)epic_measure(j,&m,0,&p[0].assets,NULL,manual,automatic);
   epic_manifest_free(&m);
  }
 }
 epic_pkgs_free(p,1u+EPIC_DLC_MAX);
}
static void test_gog_cdn(Job *j){
 JobResult res={0};GogCtx *g=NULL;if(gog_prepare(j,&g,1,&res))return;
 for(unsigned i=0;i<1u+(g->plan.dep_count!=0)&&!atomic_load(j->cancel);++i){
  EpicManifest m;int status=0,parse=0;
  if(gog_install_fetch_package(&g->plan,i!=0,j->cancel,&m,&g->dirs[i],&g->dirs_size[i],&status,&parse,NULL))break;
  if(!j->dm->cdn_test_until)j->dm->cdn_test_until=now_ms()+DL_CDN_TEST_MS;
  char manual[128],automatic[128];uint8_t tested[256]={0};
  for(uint32_t c=0;c<m.chunk_count&&now_ms()<j->dm->cdn_test_until&&!atomic_load(j->cancel);++c){
   unsigned group=m.chunks[c].group;if(tested[group])continue;tested[group]=1;
   epic_measure(j,&m,c,NULL,i?&g->dep_source:&g->source,manual,automatic);}
  epic_manifest_free(&m);
 }
 gog_ctx_free(g);
}
static void perform_cdn_test(DownloadManager *dm,unsigned provider,const char owner[21]){
 memset(dm->cdn_test_seen,0,sizeof(dm->cdn_test_seen));
 Job *j=memory_calloc(1,sizeof(*j));
 if(j){j->dm=dm;j->cancel=&dm->cdn_cancel;memcpy(j->owner,owner,sizeof(j->owner));
  pthread_mutex_lock(&dm->lock);
  for(unsigned i=0;i<dm->installed_count&&!j->appid;++i)if(dm->installed[i].state==INSTALL_INSTALLED&&GAME_ID_PROVIDER(dm->installed[i].appid)==provider)j->appid=dm->installed[i].appid;
  CdnView *v=&dm->cdn[provider];v->winner[0]=0;v->tested=0;
  for(unsigned i=0;i<v->count;++i)v->hosts[i].bytes_per_second=0;dm->cdn_dirty|=2;
  pthread_mutex_unlock(&dm->lock);
  if(!j->appid)j->appid=network_provider_sample(dm->net,provider);
  if(provider==PROVIDER_STEAM)test_steam_cdn(j);
  else if(j->appid){if(provider==PROVIDER_EPIC)test_epic_cdn(j);else test_gog_cdn(j);}
  job_free(j);if(j->covers_shrunk&&dm->images)network_cover_capacity(dm->images,0);memory_free(j);
 }
 dm->cdn_test_until=0;
 pthread_mutex_lock(&dm->lock);dm->cdn[provider].testing=0;dm->cdn_active=0;changed_locked(dm);pthread_mutex_unlock(&dm->lock);
}

/* ------------------------------------------------------------------ job runner */
/* ------------------------------------------------------------------ local games (docs/LOCAL_GAMES.md section 11)
 * Only on the player's explicit action. The source is read-only until its copy is verified (size + read-back SHA-256 of
 * every file); a removal renames the folder to a trash name first (the game leaves the library at once) and never follows
 * links; anything outside the recognised roots (<private root>/local, <USB>/Games) is refused. Prefixes and saves of the
 * game (prefixes/local-<n>, its profile) are never touched. Names and paths are never logged. */
static void local_progress(void *ctx,uint64_t done,uint64_t total){
 Job *j=ctx;if(done>j->phase_done)j->lrate_bytes+=done-j->phase_done;j->phase_done=done;j->phase_total=total;publish(j,0);}
/* <mount>/<Games, any case> of a USB target; created when create and missing. 0 or -1 errno. */
static int usb_games_root(const StorageTarget *t,char *out,size_t cap,int create){
 DIR *d=opendir(t->mount);if(!d)return -1;struct dirent *e;char best[256]="";
 while((e=readdir(d)))if(!storage_name_compare_fold(e->d_name,"Games")&&(!best[0]||strcmp(e->d_name,best)<0))snprintf(best,sizeof(best),"%s",e->d_name);
 closedir(d);if(!best[0]){if(!create){errno=ENOENT;return -1;}snprintf(best,sizeof(best),"Games");}
 if(snprintf(out,cap,"%s/%s",t->mount,best)>=(int)cap){errno=ENAMETOOLONG;return -1;}
 struct stat st;if(lstat(out,&st)){if(errno!=ENOENT||!create||mkdir(out,0777))return -1;if(lstat(out,&st))return -1;}
 if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}return 0;
}
/* A folder named like folder (case folded: exFAT, and one registry key) already in root. */
static int name_taken(const char *root,const char *folder){
 DIR *d=opendir(root);if(!d)return 0;struct dirent *e;int taken=0;
 while(!taken&&(e=readdir(d)))taken=!storage_name_compare_fold(e->d_name,folder);closedir(d);return taken;}
static void local_rescan(DownloadManager *dm){if(dm->local.rescan)dm->local.rescan(dm->local.context);}
/* Launcher-owned folder for the staging copy and the trash of a local job, on the file system of the games root (rename):
 * the private local folder on /data, "<mount>/<launcher folder>" on a drive (created; a real directory on the drive, never a
 * link) - never the shared <mount>/Games, whose other entries are not ours (1.4.2 review). 0 or -1 errno. */
static int local_temp_root(DownloadManager *dm,const StorageTarget *t,char *out,size_t cap){
 if(!t||t->kind==STORAGE_KIND_INTERNAL){if(!dm->local_dir[0]){errno=ENOENT;return -1;}if(snprintf(out,cap,"%s",dm->local_dir)>=(int)cap){errno=ENAMETOOLONG;return -1;}return 0;}
 const char *slash=strrchr(t->games,'/');size_t n=slash?(size_t)(slash-t->games):0;
 if(!n||n>=cap){errno=ENAMETOOLONG;return -1;}memcpy(out,t->games,n);out[n]=0;
 struct stat st;if(lstat(out,&st)&&(errno!=ENOENT||(mkdir(out,0777)&&errno!=EEXIST)||lstat(out,&st)))return -1;
 if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}
 if(t->dev&&(uint64_t)st.st_dev!=t->dev){errno=EXDEV;return -1;}
 return 0;
}
/* A managed games folder is shared with the stores. Only a marked offline
 * install on the source device belongs to the local game manager. */
static int offline_local_source(const StorageTarget *t,const char *src){
 char app[STORAGE_PATH_MAX];struct stat st;
 const char *games=t->games;
 if(!local_manage_inside(src,&games,1)||snprintf(app,sizeof(app),"%s/" APP_PATHS_NAME,t->mount)>=(int)sizeof(app)||
    strncmp(games,app,strlen(app))||strcmp(games+strlen(app),"/games")||
    lstat(app,&st)||!S_ISDIR(st.st_mode)||(t->dev&&t->dev!=(uint64_t)st.st_dev)||
    lstat(t->games,&st)||!S_ISDIR(st.st_mode)||(t->dev&&t->dev!=(uint64_t)st.st_dev)||
    lstat(src,&st)||!S_ISDIR(st.st_mode)||(t->dev&&t->dev!=(uint64_t)st.st_dev))return 0;
 int fd=openat(AT_FDCWD,src,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);if(fd<0)return 0;
 int ok=offline_has_marker(fd);close(fd);return ok;
}
/* Offline installs also use their drive's launcher-owned trash, never gameinstall. */
static int local_temp_for(DownloadManager *dm,const char *root,char *out,size_t cap){
 if(dm->local_dir[0]&&!strcmp(root,dm->local_dir))return local_temp_root(dm,NULL,out,cap);
 char games[STORAGE_PATH_MAX];
 for(uint32_t i=0;i<dm->targets.count&&i<STORAGE_TARGET_MAX;++i){const StorageTarget *t=&dm->targets.targets[i];
  if(storage_target_listable(t)&&!strcmp(root,t->games))return local_temp_root(dm,t,out,cap);
  if(storage_kind_drive(t->kind)&&!usb_games_root(t,games,sizeof(games),0)&&!strcmp(games,root))return local_temp_root(dm,t,out,cap);}
 errno=ENOENT;return -1;
}
enum {DL_DIAG_OFFLINE_SCAN=4280,DL_DIAG_OFFLINE_INSTALL=4281,DL_DIAG_OFFLINE_ALIASES=4282};
static void offline_progress(void *ctx,uint64_t done,uint64_t total){
 Job *j=ctx;
 if(j->phase!=DL_PHASE_MOVE)set_phase(j,DL_PHASE_MOVE);
 j->lrate_bytes+=done-j->phase_done;j->phase_done=done;j->phase_total=total;
 j->write_done=done;j->write_total=total;publish(j,done==total);
}
static void job_offline(Job *j){
 DownloadManager *dm=j->dm;set_phase(j,DL_PHASE_PLAN);shrink_covers(j);
 InnoResult result=offline_install_run(&dm->targets,&j->installer,j->target_id,j->cancel,offline_progress,j,NULL);
 diag_emit(DIAG_DOWNLOAD_STATE,DL_DIAG_OFFLINE_INSTALL,result);
 static const unsigned char errors[]={DL_ERR_NONE,DL_ERR_INNO_FORMAT,DL_ERR_INNO_VERSION,DL_ERR_INNO_CHECKSUM,
  DL_ERR_PLAN,DL_ERR_INNO_LIMIT,DL_ERR_INNO_ENCRYPTED,DL_ERR_INNO_BZIP2,DL_ERR_IO,DL_ERR_MEMORY,
  DL_ERR_NONE,DL_ERR_SPACE,DL_ERR_EXISTS,DL_ERR_ZIP_INVALID,DL_ERR_ZIP_SPLIT,DL_ERR_ZIP_METHOD,
  DL_ERR_ZIP_PATH,DL_ERR_ZIP_LIMIT,DL_ERR_ZIP_CRC,DL_ERR_ZIP_NOT_GAME};
 if(!result){local_rescan(dm);set_result(&j->result,J_DONE,0,0);}
 else if(result==INNO_CANCELLED)set_result(&j->result,J_ABORT,0,0);
 else set_result(&j->result,J_FAILED,errors[result],0);
}
static void job_local(Job *j){
 JobResult *res=&j->result;DownloadManager *dm=j->dm;const DownloadLocalOps *o=&dm->local;
 char *src=memory_alloc(5*STORAGE_PATH_MAX);if(!src){set_result(res,J_RETRY,DL_ERR_MEMORY,0);return;}
 char *root=src+STORAGE_PATH_MAX,*dest=root+STORAGE_PATH_MAX,*temp=dest+STORAGE_PATH_MAX,*own=NULL;
 uint32_t source_target=0;int kind=0,rc=o->source(o->context,j->appid,src,STORAGE_PATH_MAX,&source_target,&kind);
 if(rc==3){set_result(res,J_RETRY,DL_ERR_STORAGE,0);goto done;}
 if(rc){set_result(res,J_FAILED,DL_ERR_NOT_INSTALLED,0);goto done;}
 {  /* The recognised roots of this moment: the private local folder and <USB>/Games of every drive present. */
  char usb[STORAGE_TARGET_MAX][STORAGE_PATH_MAX];
  const char *roots[2*STORAGE_TARGET_MAX+1];unsigned n=0;
  if(dm->local_dir[0])roots[n++]=dm->local_dir;
  for(uint32_t i=0;i<dm->targets.count&&i<STORAGE_TARGET_MAX;++i){const StorageTarget *t=&dm->targets.targets[i];
   if(storage_kind_drive(t->kind)&&(storage_target_listable(t)||t->status==STORAGE_STATUS_NOT_WRITABLE)&&!usb_games_root(t,usb[i],STORAGE_PATH_MAX,0))roots[n++]=usb[i];
   if(storage_target_listable(t)&&source_target==t->id&&offline_local_source(t,src))roots[n++]=t->games;}
  if(!local_manage_inside(src,roots,n)){diag_emit(DIAG_DOWNLOAD_STATE,4230,1);set_result(res,J_FAILED,DL_ERR_INTERNAL,0);goto done;}
 }
 const char *slash=strrchr(src,'/'),*folder=slash+1;size_t pl=(size_t)(slash-src);memcpy(root,src,pl);root[pl]=0;own=temp+STORAGE_PATH_MAX;
 if(source_target&&find_target(dm,source_target,&j->target))memset(&j->target,0,sizeof(j->target));
 if(j->op==DL_OP_LOCAL_DELETE){
  set_phase(j,DL_PHASE_REMOVE);
  if(local_temp_for(dm,root,own,STORAGE_PATH_MAX)||local_manage_temp(own,LOCAL_MANAGE_TRASH,j->appid,temp,STORAGE_PATH_MAX)){set_result(res,J_FAILED,DL_ERR_PLAN,0);goto done;}
  (void)local_manage_remove(temp,NULL);   /* a leftover of an interrupted removal */
  if(rename(src,temp)){int e=errno;if(j->target.id)io_failure(j,e,res);else set_result(res,J_FAILED,DL_ERR_IO,0);goto done;}
  local_rescan(dm);   /* the game leaves the library now; its files go below (not interrupted: it is gone already) */
  if(local_manage_remove(temp,NULL))diag_emit(DIAG_DOWNLOAD_STATE,4231,errno);   /* the rest goes with the next local job / start */
  set_result(res,J_DONE,DL_ERR_NONE,0);goto done;
 }
 if(find_target(dm,j->dest_id,&j->target)){set_result(res,J_RETRY,DL_ERR_STORAGE,0);goto done;}
 if(j->dest_id==source_target){set_result(res,J_FAILED,DL_ERR_EXISTS,0);goto done;}
 if(storage_target_probe(&j->target)){storage_failure(j,res);goto done;}
 if(j->target.kind==STORAGE_KIND_INTERNAL){
  if(!dm->local_dir[0]){set_result(res,J_FAILED,DL_ERR_STORAGE,0);goto done;}
  memcpy(dest,dm->local_dir,strlen(dm->local_dir)+1);struct stat st;
  if(lstat(dest,&st)&&(errno!=ENOENT||mkdir(dest,0777))){io_failure(j,errno,res);goto done;}
 }else if(usb_games_root(&j->target,dest,STORAGE_PATH_MAX,1)){io_failure(j,errno,res);goto done;}
 if(name_taken(dest,folder)){set_result(res,J_FAILED,DL_ERR_EXISTS,0);goto done;}   /* never overwritten, never merged */
 if(local_temp_root(dm,&j->target,own,STORAGE_PATH_MAX)){io_failure(j,errno,res);goto done;}
 (void)local_manage_cleanup(own);   /* only our own leftovers, only in our own folder */
 if(local_manage_temp(own,LOCAL_MANAGE_STAGING,j->appid,temp,STORAGE_PATH_MAX)){set_result(res,J_FAILED,DL_ERR_PLAN,0);goto done;}
 set_phase(j,DL_PHASE_PLAN);
 LocalTreeStats tree;
 if(local_manage_measure(src,&tree,j->cancel)){int e=errno;
  if(e==ECANCELED&&atomic_load(j->cancel))set_result(res,J_ABORT,DL_ERR_NONE,0);
  else if(e==ELOOP||e==E2BIG||e==ENOTSUP||e==ENAMETOOLONG)set_result(res,J_FAILED,DL_ERR_PLAN,0);
  else set_result(res,J_RETRY,DL_ERR_STORAGE,0);   /* the source drive went away */
  goto done;}
 /* Allocation estimate with checked arithmetic (a crafted drive can report any sizes): the bytes, up to one block more per
  * file and folder (rounding, directory entries), 64 MiB margin, the target's reserve (60 GiB /data, extended storage). */
 uint64_t blk=j->target.block_size?j->target.block_size:4096u,entries=(uint64_t)tree.files+tree.dirs+1u,need=tree.bytes,reserve=console_reserve(&j->target);
 int wrap=entries>UINT64_MAX/blk;if(!wrap)wrap=need>UINT64_MAX-entries*blk;if(!wrap)need+=entries*blk;
 if(!wrap)wrap=need>UINT64_MAX-64u*1024u*1024u;if(!wrap)need+=64u*1024u*1024u;if(!wrap)wrap=need>UINT64_MAX-reserve;if(!wrap)need+=reserve;
 if(wrap||j->target.free_bytes<need){set_result(res,J_FAILED,DL_ERR_SPACE,0);goto done;}   /* the 60 GiB /data reserve included */
 set_phase(j,DL_PHASE_MOVE);j->phase_done=0;j->phase_total=tree.bytes;publish(j,1);   /* the bar from the first frame */
 if(local_manage_copy(src,temp,&tree,local_progress,j,j->cancel)){int e=errno;
  if(e==ECANCELED&&atomic_load(j->cancel))set_result(res,J_ABORT,DL_ERR_NONE,0);
  else if(e==ENOSPC)set_result(res,J_FAILED,DL_ERR_SPACE,0);
  else if(e==ELOOP||e==E2BIG||e==ENOTSUP)set_result(res,J_FAILED,DL_ERR_PLAN,0);
  else io_failure(j,e,res);
  goto done;}
 /* The reserve again before the copy is published: the estimate may have been short (or others wrote meanwhile). */
 {uint64_t left=0;if(reserve&&(storage_space(temp,&left,NULL,NULL)||left<reserve)){(void)local_manage_remove(temp,NULL);set_result(res,J_FAILED,DL_ERR_SPACE,0);goto done;}}
 if(name_taken(dest,folder)||local_manage_join(dest,folder,root,STORAGE_PATH_MAX)){(void)local_manage_remove(temp,NULL);set_result(res,J_FAILED,DL_ERR_EXISTS,0);goto done;}
 if(rename(temp,root)){int e=errno;(void)local_manage_remove(temp,NULL);io_failure(j,e,res);goto done;}
 /* root now holds the final folder. The game's number (move) or the player's choices (copy) follow it. */
 if(dm->local.placed&&dm->local.placed(dm->local.context,j->appid,j->op==DL_OP_LOCAL_MOVE,root))diag_emit(DIAG_DOWNLOAD_STATE,4232,errno);
 if(j->op==DL_OP_LOCAL_MOVE){
  set_phase(j,DL_PHASE_REMOVE);
  /* Only after the verified copy: the source folder goes to its own trash name, then away. */
  const char *s2=strrchr(src,'/');size_t sl=(size_t)(s2-src);char *src_root=dest;memcpy(src_root,src,sl);src_root[sl]=0;
  if(local_temp_for(dm,src_root,own,STORAGE_PATH_MAX)||local_manage_temp(own,LOCAL_MANAGE_TRASH,j->appid,temp,STORAGE_PATH_MAX)||rename(src,temp)){
   diag_emit(DIAG_DOWNLOAD_STATE,4233,errno);local_rescan(dm);set_result(res,J_FAILED,DL_ERR_IO,0);goto done;}   /* copied; the source stays */
 }
 if(offline_install_moved(src,root))diag_emit(DIAG_DOWNLOAD_STATE,DL_DIAG_OFFLINE_ALIASES,1);
 local_rescan(dm);
 if(j->op==DL_OP_LOCAL_MOVE&&local_manage_remove(temp,NULL))diag_emit(DIAG_DOWNLOAD_STATE,4231,errno);
 set_result(res,J_DONE,DL_ERR_NONE,0);
 done:memory_free(src);
}
static unsigned backoff_ms(unsigned attempts,unsigned hint){
 uint64_t ms=(uint64_t)retry_base_ms<<(attempts>6?6:attempts?attempts-1:0);
 if(hint>ms)ms=hint;if(ms>DL_RETRY_MAX_MS)ms=DL_RETRY_MAX_MS;
 return (unsigned)ms;
}
static Job *job_alloc(void){
#ifdef DOWNLOAD_MANAGER_TEST
 for(unsigned n=atomic_load(&test_job_alloc_fail);n;)if(atomic_compare_exchange_weak(&test_job_alloc_fail,&n,n-1))return NULL;
#endif
 return memory_calloc(1,sizeof(Job));
}
static int enqueue(DownloadManager *dm,uint32_t appid,int op,uint32_t target,uint32_t dest,const char *name,unsigned flags);
static int enqueue_locked(DownloadManager *,uint32_t,int,uint32_t,uint32_t,const char *,unsigned);
static void run_job(DownloadManager *dm,uint32_t appid){
 Job *j=job_alloc();
 pthread_mutex_lock(&dm->lock);
 Entry *e=find_open_locked(dm,appid);
 /* Between pick_locked and here the player may have paused it, the app may be
  * stopping, or a Cloud sync of this game may have started (it works in the
  * game folder): the entry stays as it is. */
 if(dm->online_reserved||!e||(e->state!=DL_STATE_QUEUED&&e->state!=DL_STATE_WAITING)||atomic_load(&dm->stopping)||(!cloud_idle_locked(dm)&&dm->cloud.appid==appid)){
  pthread_mutex_unlock(&dm->lock);memory_free(j);return;}
 if(!j){ /* no memory for the job: a memory failure like any other (backoff, never a busy loop) */
  ++e->attempts;e->error=DL_ERR_MEMORY;e->hint=(uint8_t)hint_for(DL_ERR_MEMORY);
  if(e->attempts>DL_PERMANENT_RETRIES)e->state=DL_STATE_FAILED;else{e->state=DL_STATE_WAITING;e->retry_at=now_ms()+backoff_ms(e->attempts,0);}
  dm->dirty=1;diag_state(e);changed_locked(dm);pthread_mutex_unlock(&dm->lock);return;}
 e->state=DL_STATE_RUNNING;e->phase=DL_PHASE_NONE;e->error=0;e->hint=0;e->bytes_done=e->bytes_total=e->write_done=e->write_total=0;
 e->files_done=e->files_total=0;e->speed=0;e->eta=0;e->eta_known=0;e->phase_done=e->phase_total=0;e->skipped=0;
 dm->active_appid=appid;dm->job_req=REQ_NONE;
 /* download_manager_destroy sets stopping before job_cancel: a shutdown that
  * lands here is never undone by this reset. */
 atomic_store(&dm->job_cancel,0);if(atomic_load(&dm->stopping))atomic_store(&dm->job_cancel,1);
 j->dm=dm;j->cancel=&dm->job_cancel;j->appid=appid;j->op=e->op;j->target_id=e->target_id;j->dest_id=e->dest_id;j->installer=e->installer;strcpy(j->branch,e->branch);
 if(dm->account_ready)memcpy(j->owner,dm->owner,21);
 int choose=!e->branch_confirmed&&j->op<=DL_OP_VERIFY&&needs_branch(dm,appid);
 changed_locked(dm);diag_state(e);
 pthread_mutex_unlock(&dm->lock);
 if(choose)set_result(&j->result,J_FAILED,DL_ERR_BRANCH,0);
 else switch(j->op){
  case DL_OP_INSTALL:case DL_OP_UPDATE:if(is_epic(appid))job_install_epic(j);else if(is_gog(appid))job_install_gog(j);else job_install(j);break;
  case DL_OP_VERIFY:if(is_epic(appid)||is_gog(appid))job_verify_epic(j);else job_verify(j);break;
  case DL_OP_UNINSTALL:job_uninstall(j);break;
  case DL_OP_MOVE:job_move(j);break;
  case DL_OP_LOCAL_COPY:case DL_OP_LOCAL_MOVE:case DL_OP_LOCAL_DELETE:job_local(j);break;
  case DL_OP_OFFLINE_INSTALL:job_offline(j);break;
  default:set_result(&j->result,J_FAILED,DL_ERR_INTERNAL,0);break;
 }
 if(j->result.outcome==J_DONE&&game_id_steam_appid(appid)&&(j->op==DL_OP_INSTALL||j->op==DL_OP_UPDATE||j->op==DL_OP_UNINSTALL)){
  const char *next=j->op==DL_OP_UNINSTALL?"":j->branch;
  if((j->op!=DL_OP_UNINSTALL&&save_installed_branch(j))||branch_save(dm,appid,next))set_result(&j->result,J_FAILED,DL_ERR_IO,0);
  else if(*next){
   /* Retire only a valid launcher skip list from an earlier public build. */
   uint32_t build,depot;unsigned count;
   if(!install_skipped_load(j->game,&build,&depot,1,&count)&&count)(void)install_skipped_save(j->game,0,NULL,0);
  }
 }
 JobResult res=j->result;int op=j->op,phase=j->phase,fresh=j->fresh,repair_after=j->keep_dropped>0;
 if(j->covers_shrunk&&dm->images)network_cover_capacity(dm->images,0);
 job_free(j);memory_free(j);
 /* Disk follow-up first (cancel cleanup, install table), then the final
  * state: a finished entry is always consistent with download_app_state. */
 pthread_mutex_lock(&dm->lock);int req=dm->job_req;pthread_mutex_unlock(&dm->lock);
 int stopping=atomic_load(&dm->stopping);
 int cleanup=!stopping&&req==REQ_CANCEL&&res.outcome!=J_DONE&&(op==DL_OP_INSTALL||op==DL_OP_UPDATE||op==DL_OP_VERIFY);
 /* A fresh install that failed before any data was fetched leaves no stub
  * folder; data of an earlier run (journal after a restart) is never dropped
  * by a failure - "Ponów" resumes it, "Anuluj"/"Odinstaluj" removes it. */
 if(!cleanup&&!stopping&&fresh&&op==DL_OP_INSTALL&&res.outcome==J_FAILED&&res.error!=DL_ERR_SPACE&&phase<DL_PHASE_REUSE)cleanup_cancelled(dm,appid,op);
 if(cleanup)cleanup_cancelled(dm,appid,op);
 if(op==DL_OP_MOVE)storage_update(dm,1);else scan_installed(dm);
 /* "Usuń grę i dane" (docs/GAME_DATA_CLEANUP.md): only after a removal that succeeded and was not cancelled, while the
  * entry is still RUNNING (no other job of the game can be queued meanwhile), never while the game is still installed
  * (a record on another drive). The pending Cloud upload of the game goes too: its saves are being removed. */
 if(res.outcome==J_DONE&&!stopping&&req!=REQ_CANCEL&&(op==DL_OP_UNINSTALL||op==DL_OP_LOCAL_DELETE)){
  pthread_mutex_lock(&dm->lock);int purge=0,still=0;
  for(unsigned i=0;i<dm->count;++i)if(dm->q[i].appid==appid&&dm->q[i].state==DL_STATE_RUNNING)purge=dm->q[i].purge;
  if(purge)still=installed_locked(dm,appid)!=NULL;
  pthread_mutex_unlock(&dm->lock);
  if(purge&&still)diag_emit(DIAG_GAME_DATA,GAME_DATA_D_PURGE_SKIPPED,1);
  else if(purge&&dm->purge){if(op==DL_OP_UNINSTALL)(void)pending_change(dm,appid,0,0);(void)dm->purge(dm->prepare_ctx,appid);}
 }
 pthread_mutex_lock(&dm->lock);
 Entry *e2=NULL;for(unsigned i=0;i<dm->count;++i)if(dm->q[i].appid==appid&&dm->q[i].state==DL_STATE_RUNNING)e2=&dm->q[i];
 req=dm->job_req;dm->job_req=REQ_NONE;dm->active_appid=0;
 if(e2){
  e=e2;e->eta_known=0;e->speed=0;e->phase_done=e->phase_total=0;
  if(res.outcome==J_DONE){e->state=DL_STATE_DONE;e->error=0;e->hint=0;e->attempts=0;e->phase=DL_PHASE_NONE;}
  else if(req==REQ_CANCEL){e->state=DL_STATE_CANCELLED;e->error=0;e->hint=0;
   /* Shutting down: the cleanup runs at the next start (flag is persisted). */
   e->cleanup=(uint8_t)(!cleanup&&(op==DL_OP_INSTALL||op==DL_OP_UPDATE||op==DL_OP_VERIFY));}
  else if(stopping&&res.outcome==J_ABORT){e->state=DL_STATE_QUEUED;}
  else if(req==REQ_PAUSE){e->state=DL_STATE_PAUSED;}
  else if(res.outcome==J_ABORT){e->state=DL_STATE_QUEUED;}
  else if(res.outcome==J_RETRY){
   ++e->attempts;
   int permanent=res.error==DL_ERR_CDN||res.error==DL_ERR_MEMORY||res.error==DL_ERR_DAMAGED||res.error==DL_ERR_INTERNAL;
   if(permanent&&e->attempts>DL_PERMANENT_RETRIES){e->state=DL_STATE_FAILED;}
   else{e->state=DL_STATE_WAITING;e->retry_at=now_ms()+backoff_ms(e->attempts,res.retry_ms);}
   e->error=(uint8_t)res.error;e->hint=(uint8_t)hint_for(res.error);
  }else{ /* J_FAILED: out of space waits for the player */
   e->state=res.error==DL_ERR_SPACE?DL_STATE_PAUSED:DL_STATE_FAILED;e->error=(uint8_t)res.error;e->hint=(uint8_t)hint_for(res.error);
  }
  dm->dirty=1;diag_state(e);
  if(finished(e)&&op==DL_OP_UPDATE)clear_admitted_update_locked(dm,appid);
 }
 changed_locked(dm);
 pthread_mutex_unlock(&dm->lock);
 /* L2: a DLC turned off overlaid files of an earlier depot: "Sprawdź pliki" brings that depot's version back. */
 if(repair_after&&res.outcome==J_DONE&&!stopping){int rc=enqueue(dm,appid,DL_OP_VERIFY,0,0,NULL,0);diag_emit(DIAG_DOWNLOAD_STATE,4271,rc?errno:0);}
}

/* ------------------------------------------------------------------ download thread */
/* forget_account hook for every installed game (download thread). */
static void forget_games(DownloadManager *dm){
 pthread_mutex_lock(&dm->lock);int req=dm->forget_req;dm->forget_req=0;pthread_mutex_unlock(&dm->lock);
 if(!req||!dm->forget)return;
 Installed *list=memory_calloc(DOWNLOAD_INSTALLED_MAX,sizeof(*list));unsigned n=0;
 if(!list){pthread_mutex_lock(&dm->lock);dm->forget_req=1;pthread_mutex_unlock(&dm->lock);return;}
 pthread_mutex_lock(&dm->lock);for(unsigned i=0;i<dm->installed_count&&n<DOWNLOAD_INSTALLED_MAX;++i)list[n++]=dm->installed[i];pthread_mutex_unlock(&dm->lock);
 unsigned done=0;
 for(unsigned i=0;i<n;++i){
  const StorageTarget *t=storage_targets_find(&dm->targets,list[i].target_id);char game[STORAGE_PATH_MAX];
  if(!storage_target_listable(t)||install_game_dir(t->games,list[i].appid,game,sizeof(game)))continue;
  dm->forget(dm->prepare_ctx,list[i].appid,game);++done;
 }
 memory_free(list);diag_emit(DIAG_DOWNLOAD_STATE,4220,(int)done);
}
static void refresh_account(DownloadManager *dm){
 int epic=dm->epic.ready?dm->epic.ready(dm->epic.context)!=0:0,gog=dm->gog.ready?dm->gog.ready(dm->gog.context)!=0:0;
 pthread_mutex_lock(&dm->lock);
 if(gog!=dm->gog_ready){
  dm->gog_ready=gog;   /* GOG signed in: waiting GOG entries go now, GOG games are checked for updates */
  if(gog){for(unsigned i=0;i<dm->count;++i)if(is_gog(dm->q[i].appid)&&dm->q[i].state==DL_STATE_WAITING&&dm->q[i].error==DL_ERR_OFFLINE)dm->q[i].retry_at=0;dm->check_considered&=~(1u<<PROVIDER_GOG);}
  changed_locked(dm);
 }
 if(epic!=dm->epic_ready){
  dm->epic_ready=epic;
  /* Epic signed in: waiting Epic entries go now, Epic games are checked for updates. */
  if(epic){for(unsigned i=0;i<dm->count;++i)if(is_epic(dm->q[i].appid)&&dm->q[i].state==DL_STATE_WAITING&&dm->q[i].error==DL_ERR_OFFLINE)dm->q[i].retry_at=0;dm->check_considered&=~(1u<<PROVIDER_EPIC);}
  changed_locked(dm);
 }
 pthread_mutex_unlock(&dm->lock);
 NetworkStatus s;network_status(dm->net,&s);
 int ready=s.native_backend&&s.auth_state==3&&s.logout_state==LOGOUT_NONE&&s.auth_steam_id[0];
 pthread_mutex_lock(&dm->lock);
 {int known=s.native_backend&&(s.auth_state==3||s.auth_state==7)&&s.logout_state==LOGOUT_NONE&&s.auth_steam_id[0];
  if(known)memcpy(dm->seen_owner,s.auth_steam_id,21);else memset(dm->seen_owner,0,sizeof(dm->seen_owner));}
 /* Per-account files in game folders go when the account logs out or another one signs in
  * (a reconnect that only drops auth_state is not a logout). */
 if(ready){if(dm->last_owner[0]&&strcmp(dm->last_owner,s.auth_steam_id))dm->forget_req=1;memcpy(dm->last_owner,s.auth_steam_id,21);}
 else if(s.logout_state==LOGOUT_COMPLETE&&dm->last_owner[0]){dm->forget_req=1;memset(dm->last_owner,0,sizeof(dm->last_owner));}
 if(ready!=dm->account_ready||(ready&&strcmp(dm->owner,s.auth_steam_id))){
  if(ready){memcpy(dm->owner,s.auth_steam_id,21);
   for(unsigned i=0;i<dm->count;++i)if(dm->q[i].state==DL_STATE_WAITING&&dm->q[i].error==DL_ERR_OFFLINE)dm->q[i].retry_at=0;
   dm->check_considered&=~(1u<<PROVIDER_STEAM);}
  else memset(dm->owner,0,sizeof(dm->owner));
  if(dm->branches.state!=BRANCH_SAVING){
   memset(&dm->branches,0,sizeof(dm->branches));wipe(dm->branch_owner,sizeof(dm->branch_owner));}
  dm->account_ready=ready;changed_locked(dm);
 }
 pthread_mutex_unlock(&dm->lock);
 memset(s.auth_steam_id,0,sizeof(s.auth_steam_id));
}
/* Next runnable entry (queue order). Network operations wait while signed out. */
static int cloud_idle_locked(DownloadManager *dm);
static uint32_t pick_locked(DownloadManager *dm,uint64_t now,unsigned *wait_ms){
 *wait_ms=1000;
 /* A Cloud sync of a game works in its folder: its queue entry waits. */
 uint32_t cloud_app=!cloud_idle_locked(dm)?dm->cloud.appid:0;
 for(unsigned i=0;i<dm->count;++i){
  Entry *e=&dm->q[i];
  if(e->state==DL_STATE_WAITING){
   if(e->retry_at>now){uint64_t w=e->retry_at-now;if(w<*wait_ms)*wait_ms=(unsigned)w;continue;}
  }else if(e->state!=DL_STATE_QUEUED)continue;
  if(cloud_app&&e->appid==cloud_app){if(*wait_ms>100)*wait_ms=100;continue;}
  /* A repair that found damage while signed out waits for the account
   * instead of re-verifying the whole game on every retry. */
  if((needs_account(e->op)||(e->state==DL_STATE_WAITING&&e->error==DL_ERR_OFFLINE))&&!account_for_locked(dm,e->appid)){
   if(e->state!=DL_STATE_WAITING||e->error!=DL_ERR_OFFLINE){e->state=DL_STATE_WAITING;e->error=DL_ERR_OFFLINE;e->hint=DL_HINT_SIGN_IN;changed_locked(dm);}
   e->retry_at=now+5000;continue;
  }
  return e->appid;
 }
 return 0;
}
static unsigned ready_providers_locked(const DownloadManager *dm){
 return (dm->account_ready?1u<<PROVIDER_STEAM:0)|(dm->epic_ready?1u<<PROVIDER_EPIC:0)|(dm->gog_ready?1u<<PROVIDER_GOG:0);
}
/* manual: asked by the player (Check now, one game). Such a check also runs again after the same game's running check (its
 * answer may predate the request) and gets a turn between two download jobs; automatic checks wait for an idle queue. */
static void check_add_locked(DownloadManager *dm,uint32_t id,int manual){
 if(!manual&&dm->check_active==id&&!atomic_load(&dm->check_cancel))return;
 for(unsigned k=0;k<dm->check_count;++k)if(dm->check_list[k]==id){dm->check_manual[k]|=(uint8_t)(manual!=0);return;}
 if(dm->check_count<DL_CHECK_MAX){dm->check_manual[dm->check_count]=(uint8_t)(manual!=0);dm->check_list[dm->check_count++]=id;}
}
static int schedule_checks_locked(DownloadManager *dm){
 unsigned ready=ready_providers_locked(dm),manual=dm->check_request,scheduled=0;uint64_t now=now_utc();int save=0;
 dm->check_request=0;
 for(unsigned p=0;p<CDN_PROVIDER_COUNT;++p){unsigned mask=1u<<p;if(!(ready&mask))continue;
  /* A check time in the future (clock was wrong when it was saved) counts as expired: checked now and overwritten. */
  if(!(manual&mask)&&((dm->check_considered&mask)||(dm->check_at[p]&&now>=dm->check_at[p]&&now-dm->check_at[p]<GAME_UPDATE_INTERVAL)))continue;
  dm->check_considered|=mask;
  for(unsigned i=0;i<dm->installed_count;++i){const Installed *x=&dm->installed[i];
   if(x->state==INSTALL_INSTALLED&&GAME_ID_PROVIDER(x->appid)==p){check_add_locked(dm,x->appid,(manual&mask)!=0);scheduled|=mask;}}
  if((scheduled&mask)&&now){dm->check_at[p]=now;dm->check_dirty=save=1;}
 }
 if(manual||scheduled)changed_locked(dm);
 return save;
}
static void perform_check(DownloadManager *dm,uint32_t id,const char owner[21]){
 Job *j=memory_calloc(1,sizeof(*j));
 int allocated=j!=NULL;
 if(j){j->dm=dm;j->appid=id;j->cancel=&dm->check_cancel;memcpy(j->owner,owner,sizeof(j->owner));
  if(is_epic(id))check_epic(j);else if(is_gog(id))check_gog(j);
  else if(needs_branch(dm,id))note_update(j,DL_UPDATE_UNKNOWN,(GameUpdate){0});
  else{strcpy(j->branch,branch_locked(dm,id));check_one(j,NULL);}
  job_free(j);if(j->covers_shrunk&&dm->images)network_cover_capacity(dm->images,0);memory_free(j);}
 pthread_mutex_lock(&dm->lock);dm->check_active=0;if(!allocated)++dm->check_failed;changed_locked(dm);pthread_mutex_unlock(&dm->lock);
}
/* Feed the normal queue as slots become available, including batches larger than DOWNLOAD_QUEUE_MAX. */
static void admit_updates_locked(DownloadManager *dm){
 for(unsigned i=0;i<dm->installed_count;++i){Installed *x=&dm->installed[i];if(x->update_queued!=1)continue;
  int error=enqueue_locked(dm,x->appid,DL_OP_UPDATE,0,0,NULL,0);if(error==ENOSPC||error==EAGAIN)break;
  x->update_queued=error?0:2;dm->check_dirty=1;
 }
}
static void offline_refresh_worker(DownloadManager *dm){
 OfflineCatalog *next=memory_alloc(sizeof(*next));
 if(next)offline_scan(&dm->targets,&dm->stopping,next);
 pthread_mutex_lock(&dm->lock);
 if(next){
  for(unsigned i=0;i<next->count;++i){
   do{dm->offline_next=(dm->offline_next+1)&GAME_ID_LOCAL_MAX;}while(!dm->offline_next);
   next->sources[i].row.id=OFFLINE_JOB_TAG|dm->offline_next;
  }
  dm->offline=*next;
 }
 dm->offline_scanning=(dm->refresh_req&4)!=0;changed_locked(dm);pthread_mutex_unlock(&dm->lock);
 diag_emit(DIAG_DOWNLOAD_STATE,DL_DIAG_OFFLINE_SCAN,next?(int)next->count:-1);memory_free(next);
}
/* The list, estimate and pre-install save use the download thread, so opening the menu
 * during another transfer waits for that transfer. No disk or CM waits under the UI lock. */
static int branch_busy(const SteamBranchView *v){
 return v->state==BRANCH_LOADING||v->state==BRANCH_ESTIMATING||v->state==BRANCH_SAVING;
}
static const char *branch_name(const SteamBranchView *v){return v->index?v->list.rows[v->index].name:"";}
static void branch_work(DownloadManager *dm){
 pthread_mutex_lock(&dm->lock);SteamBranchView *v=&dm->branches;
 if(!branch_busy(v)){pthread_mutex_unlock(&dm->lock);return;}
 SteamBranchView *next=memory_alloc(sizeof(*next));
 if(!next){v->state=BRANCH_FAILED;changed_locked(dm);pthread_mutex_unlock(&dm->lock);return;}
 *next=*v;char owner[21];memcpy(owner,dm->branch_owner,21);
 pthread_mutex_unlock(&dm->lock);
 uint32_t id=next->appid;
 if(next->state==BRANCH_LOADING){
  CmRequest r={.op=CM_BRANCHES,.appid=id,.list=&next->list,.info=memory_alloc(sizeof(SteamAppInstallInfo))};
  int rc=r.info?cm_call(dm,owner,&r,&dm->stopping):STEAM_IO_LIMIT;
  memory_free(r.info);
  next->state=rc||!next->list.count||next->list.count>STEAM_BRANCH_MAX?BRANCH_FAILED:BRANCH_READY;
  next->missing=1;
  for(unsigned i=0;i<next->list.count&&i<STEAM_BRANCH_MAX;++i)
   if(!strcmp(next->current,next->list.rows[i].name))next->missing=0;
 }else if(next->state==BRANCH_ESTIMATING){
  Job *j=memory_calloc(1,sizeof(*j));next->state=BRANCH_FAILED;
  if(j){
   j->dm=dm;j->appid=id;j->cancel=&dm->stopping;memcpy(j->owner,owner,21);strcpy(j->branch,branch_name(next));
   check_one(j,next);job_free(j);
   if(j->covers_shrunk&&dm->images)network_cover_capacity(dm->images,0);
   memory_free(j);}
 }else{
  next->state=branch_save(dm,id,branch_name(next))?BRANCH_FAILED:BRANCH_SAVED;
  if(next->state==BRANCH_SAVED)strcpy(next->current,next->list.rows[next->index].name);
 }
 pthread_mutex_lock(&dm->lock);
 if(next->state!=BRANCH_SAVED&&strcmp(owner,dm->owner))next->state=BRANCH_FAILED;
 *v=*next;changed_locked(dm);pthread_mutex_unlock(&dm->lock);
 wipe(owner,sizeof(owner));memory_free(next);
}
int download_query_branches(DownloadManager *dm,uint32_t appid){
 if(!dm||!game_id_steam_appid(appid)){errno=EINVAL;return -1;}
 pthread_mutex_lock(&dm->lock);SteamBranchView *v=&dm->branches;
 int e=branch_busy(v)||!dm->ready?EBUSY:!dm->account_ready?ENOTCONN:0;
 if(!e){
  memset(v,0,sizeof(*v));v->appid=appid;v->state=BRANCH_LOADING;v->installed=installed_locked(dm,appid)!=NULL;
  strcpy(v->current,picker_current(dm,appid));
  memcpy(dm->branch_owner,dm->owner,21);changed_locked(dm);}
 pthread_mutex_unlock(&dm->lock);if(e){errno=e;return -1;}return 0;
}
void download_branch_status(DownloadManager *dm,SteamBranchView *out){
 if(!out)return;
 if(!dm){memset(out,0,sizeof(*out));return;}
 pthread_mutex_lock(&dm->lock);*out=dm->branches;pthread_mutex_unlock(&dm->lock);
}
static int branch_guard(DownloadManager *dm,uint32_t appid){
 SteamBranchView *v=&dm->branches;const Installed *x=installed_locked(dm,appid);
 if(v->appid!=appid||!game_id_steam_appid(appid)||branch_busy(v)||find_open_locked(dm,appid)||
    !!x!=v->installed||(x&&x->update_queued)||dm->persist_disabled)return EBUSY;
 if(!dm->account_ready||strcmp(dm->branch_owner,dm->owner))return ENOTCONN;
 const char *name=branch_locked(dm,appid);
 if(strcmp(v->current,picker_current(dm,appid)))return EBUSY;
 if(!*name&&dm->choice_count==DOWNLOAD_INSTALLED_MAX)return ENOSPC;
 return 0;
}
int download_preview_branch(DownloadManager *dm,uint32_t appid,unsigned index){
 if(!dm){errno=EINVAL;return -1;}
 pthread_mutex_lock(&dm->lock);SteamBranchView *v=&dm->branches;int e=branch_guard(dm,appid);
 if(!e&&(index>=v->list.count||index>=STEAM_BRANCH_MAX||v->state==BRANCH_FAILED||!strcmp(v->current,v->list.rows[index].name)))e=EINVAL;
 if(!e){
  v->index=index;v->known=0;v->download=0;v->token=++dm->branch_serial;
  v->state=v->installed?BRANCH_ESTIMATING:BRANCH_CONFIRM;changed_locked(dm);}
 pthread_mutex_unlock(&dm->lock);if(e){errno=e;return -1;}return 0;
}
int download_set_branch(DownloadManager *dm,uint32_t appid,uint32_t token){
 if(!dm){errno=EINVAL;return -1;}
 pthread_mutex_lock(&dm->lock);SteamBranchView *v=&dm->branches;int e=branch_guard(dm,appid);
 if(!e&&(v->state!=BRANCH_CONFIRM||v->token!=token))e=EINVAL;
 if(!e&&v->installed){
  e=enqueue_locked(dm,appid,DL_OP_UPDATE,0,0,NULL,0);
  if(!e){Entry *entry=&dm->q[dm->count-1];strcpy(entry->branch,branch_name(v));entry->branch_confirmed=1;v->state=BRANCH_IDLE;}
 }else if(!e){v->state=BRANCH_SAVING;changed_locked(dm);}
 pthread_mutex_unlock(&dm->lock);if(e){errno=e;return -1;}return 0;
}
static void *dm_thread(void *arg){
 DownloadManager *dm=arg;
 queue_load(dm);if(dm->retry_choices)branches_load(dm);pending_load(dm);storage_update(dm,1);updates_load(dm);refresh_account(dm);
 pthread_mutex_lock(&dm->lock);dm->ready=1;changed_locked(dm);pthread_mutex_unlock(&dm->lock);
 while(!atomic_load(&dm->stopping)){
  refresh_account(dm);
  forget_games(dm);
  apply_options(dm);branch_work(dm);
  pthread_mutex_lock(&dm->lock);admit_updates_locked(dm);pthread_mutex_unlock(&dm->lock);
  queue_save(dm,0);updates_save(dm,0);
  pthread_mutex_lock(&dm->lock);int refresh=dm->refresh_req;dm->refresh_req=0;
  uint32_t cleanup=0;int cleanup_op=0;for(unsigned i=0;i<dm->count&&!cleanup;++i)if(dm->q[i].cleanup&&dm->q[i].state==DL_STATE_CANCELLED){cleanup=dm->q[i].appid;cleanup_op=dm->q[i].op;}
  pthread_mutex_unlock(&dm->lock);
  if(refresh&1||now_ms()-dm->last_refresh>=DL_IDLE_REFRESH_MS)storage_update(dm,refresh&1);
  if(refresh&4)offline_refresh_worker(dm);
  if(cleanup){cleanup_cancelled(dm,cleanup,cleanup_op);scan_installed(dm);
   pthread_mutex_lock(&dm->lock);for(unsigned i=0;i<dm->count;++i)if(dm->q[i].appid==cleanup&&dm->q[i].state==DL_STATE_CANCELLED)dm->q[i].cleanup=0;dm->dirty=1;changed_locked(dm);pthread_mutex_unlock(&dm->lock);
   continue;}
  /* One check or server test at a time. With a runnable download, a manual check or test gets one turn between two jobs
   * (F3: never starved by a long queue); automatic checks run only while no job is runnable. */
  pthread_mutex_lock(&dm->lock);int save=schedule_checks_locked(dm);
  uint32_t check=0;unsigned test=CDN_PROVIDER_COUNT;char owner[21];memcpy(owner,dm->owner,21);
  unsigned wait=1000;uint32_t next=dm->online_reserved||atomic_load(&dm->stopping)?0:pick_locked(dm,now_ms(),&wait);
  int turn=!next||!dm->check_turn;
  if(turn&&!atomic_load(&dm->stopping))for(unsigned p=0;p<CDN_PROVIDER_COUNT;++p)if(dm->cdn_request&(1u<<p)){
   dm->cdn_request&=~(1u<<p);atomic_store(&dm->cdn_cancel,0);test=p;dm->cdn_active=p+1;break;}
  while(turn&&test==CDN_PROVIDER_COUNT&&dm->check_count&&!atomic_load(&dm->stopping)){
   unsigned k=0;if(next)while(k<dm->check_count&&!dm->check_manual[k])++k;
   if(k==dm->check_count)break;
   uint32_t id=dm->check_list[k];--dm->check_count;
   memmove(dm->check_list+k,dm->check_list+k+1,(dm->check_count-k)*sizeof(uint32_t));memmove(dm->check_manual+k,dm->check_manual+k+1,dm->check_count-k);
   if(account_for_locked(dm,id)&&!find_open_locked(dm,id)){check=id;dm->check_active=id;atomic_store(&dm->check_cancel,0);break;}
  }
  if(next&&(check||test<CDN_PROVIDER_COUNT))dm->check_turn=1;else if(next)dm->check_turn=0;
  pthread_mutex_unlock(&dm->lock);
  if(save)updates_save(dm,1);
  if(test<CDN_PROVIDER_COUNT){perform_cdn_test(dm,test,owner);continue;}
  if(check){perform_check(dm,check,owner);continue;}
#ifdef DOWNLOAD_MANAGER_TEST
  if(next&&atomic_load(&test_pick_delay_ms))usleep(atomic_load(&test_pick_delay_ms)*1000u);
#endif
  if(next){run_job(dm,next);continue;}
  pthread_mutex_lock(&dm->lock);
  wait=save_wait_locked(dm,wait?wait:1);
  if(!atomic_load(&dm->stopping)&&wait&&!dm->refresh_req&&!branch_busy(&dm->branches))timed_wait(&dm->cond,&dm->lock,wait);
  pthread_mutex_unlock(&dm->lock);
 }
 pthread_mutex_lock(&dm->lock);int saving=dm->branches.state==BRANCH_SAVING;pthread_mutex_unlock(&dm->lock);
 if(saving)branch_work(dm);
 queue_save(dm,1);updates_save(dm,1);
 return NULL;
}

/* ------------------------------------------------------------------ start-up */
/* Item 67: a USB drive detected later gets <mount>/ps5steam renamed before its games are scanned. */
static int rebrand_usb(const char *mount){return app_paths_rebrand_mount(mount,NULL);}
int download_prepare_root(int data_granted,AppPathsReport *report){
 int result=app_paths_init(data_granted,report);
 storage_targets_set_rebrand(rebrand_usb);
 /* The private root always exists afterwards (stores create their files in it). */
 if(app_paths_mkdirs(app_paths_private_root(),0700)&&errno!=EEXIST)return -1;
 return result;
}
DownloadManager *download_manager_create(const DownloadConfig *config){
 if(!config||!config->network){errno=EINVAL;return NULL;}
 const char *dir=config->state_dir&&config->state_dir[0]?config->state_dir:app_paths_private_root();
 if(!dir||dir[0]!='/'||strlen(dir)>=APP_PATHS_MAX){errno=EINVAL;return NULL;}
 DownloadManager *dm=memory_calloc(1,sizeof(*dm));if(!dm)return NULL;
 snprintf(dm->state_dir,sizeof(dm->state_dir),"%s",dir);
 install_store_set_private_dir(dm->state_dir);   /* move transactions: recovery trusts only these (install_store.h) */
 atomic_init(&dm->language,steamworks_language_index(config->language)); /* NULL/""/unknown: console language */
 dm->connections=config->connections&&config->connections<DOWNLOAD_CONNECTIONS?config->connections:DOWNLOAD_CONNECTIONS;
 dm->processors=config->processors&&config->processors<DOWNLOAD_PROCESSORS?config->processors:DOWNLOAD_PROCESSORS;
 dm->net=config->network;dm->images=config->images;dm->prepare=config->prepare_game;dm->prepare_ctx=config->prepare_ctx;dm->forget=config->forget_account;dm->purge=config->purge_game;
 dm->game_language=config->game_language;
 if(config->epic)dm->epic=*config->epic;
 if(config->local&&config->local->source){dm->local=*config->local;dm->local_enabled=1;dm->local.local_dir=NULL;
  if(config->local->local_dir&&strlen(config->local->local_dir)<sizeof(dm->local_dir))snprintf(dm->local_dir,sizeof(dm->local_dir),"%s",config->local->local_dir);}
 if(config->gog)dm->gog=*config->gog;
 atomic_init(&dm->cdn_cancel,0);atomic_init(&dm->check_cancel,0);atomic_init(&dm->stopping,0);atomic_init(&dm->job_cancel,0);atomic_init(&dm->cloud.cancel,0);atomic_init(&dm->cloud.epic_running,0);dm->cloud.dm=dm;dm->query.dm=dm;dm->dlcq.dm=dm;
 if(pthread_mutex_init(&dm->lock,NULL)){memory_free(dm);errno=EAGAIN;return NULL;}
 if(pthread_mutex_init(&dm->pending_io,NULL)){pthread_mutex_destroy(&dm->lock);memory_free(dm);errno=EAGAIN;return NULL;}
 if(pthread_cond_init(&dm->cond,NULL)){pthread_mutex_destroy(&dm->pending_io);pthread_mutex_destroy(&dm->lock);memory_free(dm);errno=EAGAIN;return NULL;}
 branches_load(dm);
 pthread_attr_t attr;int rc=pthread_attr_init(&attr);
 if(!rc){rc=pthread_attr_setstacksize(&attr,DL_THREAD_STACK);if(!rc)rc=pthread_create(&dm->thread,&attr,dm_thread,dm);pthread_attr_destroy(&attr);}
 if(rc){pthread_cond_destroy(&dm->cond);pthread_mutex_destroy(&dm->pending_io);pthread_mutex_destroy(&dm->lock);memory_free(dm);errno=rc;return NULL;}
 dm->thread_started=1;
 return dm;
}
static void cloud_release(DmCloud *c){if(c->plan){steam_cloud_plan_free(c->plan);c->plan=NULL;}if(c->epic_listing){epic_cloud_listing_free(c->epic_listing);c->epic_listing=NULL;}c->gog_decision=0;}
void download_manager_destroy(DownloadManager *dm){
 if(!dm)return;
 atomic_store(&dm->stopping,1);atomic_store(&dm->cdn_cancel,1);atomic_store(&dm->job_cancel,1);atomic_store(&dm->check_cancel,1);atomic_store(&dm->cloud.cancel,1);
 pthread_mutex_lock(&dm->lock);pthread_cond_broadcast(&dm->cond);pthread_mutex_unlock(&dm->lock);
 if(dm->thread_started)pthread_join(dm->thread,NULL);
 if(dm->cloud.submitted)network_native_withdraw(dm->net,&dm->cloud.call);
 if(dm->query.busy)network_native_withdraw(dm->net,&dm->query.call);
 if(dm->dlcq.busy)network_native_withdraw(dm->net,&dm->dlcq.call);
 if(dm->cloud.epic_started){pthread_join(dm->cloud.epic_thread,NULL);dm->cloud.epic_started=0;}
 cloud_release(&dm->cloud);memory_free(dm->query.info);memory_free(dm->dlcq.info);
 if(dm->images)network_cover_capacity(dm->images,0);
 pthread_cond_destroy(&dm->cond);pthread_mutex_destroy(&dm->pending_io);pthread_mutex_destroy(&dm->lock);
 memset(dm,0,sizeof(*dm));memory_free(dm);
}

/* ------------------------------------------------------------------ queue API (UI thread) */
static int enqueue_locked(DownloadManager *dm,uint32_t appid,int op,uint32_t target,uint32_t dest,const char *name,unsigned flags){
 int error=0;const Installed *x=installed_locked(dm,appid);Entry *w=NULL;
 if(!dm->ready)error=EAGAIN;
 else if(dm->branches.state==BRANCH_SAVING&&dm->branches.appid==appid)error=EBUSY;
 else if((w=find_open_locked(dm,appid))){
  /* The same request again while it waits for its drive (DL_ERR_STORAGE: absent or failing probe) is a "try now", not
   * "another operation is running" (1.4.3 console: a failed probe left installs waiting with no way to retry them). Only an
   * IDENTICAL request: every argument the entry keeps (target, move destination, purge choice) as enqueue would set it -
   * a move elsewhere or an uninstall that keeps the data must never wake the older entry (EEXIST). */
  uint32_t want_target=op==DL_OP_INSTALL?target:x?x->target_id:0;uint8_t want_purge=(uint8_t)(op==DL_OP_UNINSTALL&&(flags&DL_ENQUEUE_PURGE));
  if(w->op==op&&w->state==DL_STATE_WAITING&&w->error==DL_ERR_STORAGE&&w->target_id==want_target&&w->dest_id==dest&&w->purge==want_purge){
   w->retry_at=0;changed_locked(dm);return 0;}
  error=EEXIST;
 }
 else if(op==DL_OP_INSTALL){
  if(!storage_targets_find(&dm->targets_view,target))error=ENODEV;
  else if(x&&x->state==INSTALL_INSTALLED)error=EEXIST;
  else if(x&&x->target_id!=target)error=EEXIST; /* partial install elsewhere: resume or uninstall it there */
 }else if(!x)error=ENOENT;
 else if(op==DL_OP_MOVE){if(!storage_targets_find(&dm->targets_view,dest))error=ENODEV;else if(x->state!=INSTALL_INSTALLED)error=ENOENT;}
 else if(op==DL_OP_UPDATE&&x->state!=INSTALL_INSTALLED&&x->state!=INSTALL_UPDATING&&x->state!=INSTALL_BROKEN)error=ENOENT;
 if(!error&&dm->count>=DOWNLOAD_QUEUE_MAX){
  /* Make room by dropping the oldest finished entry. */
  unsigned i=0;while(i<dm->count&&(!finished(&dm->q[i])||dm->q[i].cleanup))++i; /* pending cleanup stays */
  if(i==dm->count)error=ENOSPC;else{memmove(&dm->q[i],&dm->q[i+1],(dm->count-i-1)*sizeof(Entry));--dm->count;}
 }
 if(error)return error;
 Entry *e=&dm->q[dm->count++];memset(e,0,sizeof(*e));
 e->appid=appid;e->op=(uint8_t)op;e->state=DL_STATE_QUEUED;e->target_id=op==DL_OP_INSTALL?target:x?x->target_id:0;e->dest_id=dest;e->added_utc=now_utc();copy_name(e->name,name);
 if(game_id_steam_appid(appid)&&op<=DL_OP_VERIFY)strcpy(e->branch,branch_locked(dm,appid));
 e->purge=(uint8_t)(op==DL_OP_UNINSTALL&&(flags&DL_ENQUEUE_PURGE));
 dm->dirty=1;changed_locked(dm);diag_state(e);
 return 0;
}
static int enqueue(DownloadManager *dm,uint32_t appid,int op,uint32_t target,uint32_t dest,const char *name,unsigned flags){
 if(!dm||!appid){errno=EINVAL;return -1;}
 /* Steam (PICS/CM) and Epic (assets API, epic_install.c); other providers have no installer yet. */
 /* Local games (docs/LOCAL_GAMES.md) run in place: no install, verify, update, move or uninstall ever touches their folder. */
 if(GAME_ID_PROVIDER(appid)==PROVIDER_LOCAL){errno=ENOTSUP;return -1;}
 if(!game_id_steam_appid(appid)&&!(is_epic(appid)&&game_id_valid(appid)&&epic_enabled(dm))&&!(is_gog(appid)&&game_id_valid(appid)&&gog_enabled(dm))){errno=ENOTSUP;return -1;}
 pthread_mutex_lock(&dm->lock);
 int error=enqueue_locked(dm,appid,op,target,dest,name,flags);
 pthread_mutex_unlock(&dm->lock);
 if(error){errno=error;return -1;}return 0;
}
int download_enqueue_install(DownloadManager *dm,uint32_t appid,uint32_t target_id,const char *name){return enqueue(dm,appid,DL_OP_INSTALL,target_id,0,name,0);}
int download_enqueue_local(DownloadManager *dm,uint32_t appid,int op,uint32_t target_id,const char *name){return download_enqueue_local_ex(dm,appid,op,target_id,name,0);}
int download_enqueue_local_ex(DownloadManager *dm,uint32_t appid,int op,uint32_t target_id,const char *name,unsigned flags){
 if(!dm||!appid||(flags&~(unsigned)DL_ENQUEUE_PURGE)||((flags&DL_ENQUEUE_PURGE)&&op!=DL_OP_LOCAL_DELETE)){errno=EINVAL;return -1;}
 if(!dm->local_enabled||GAME_ID_PROVIDER(appid)!=PROVIDER_LOCAL||!game_id_valid(appid)||!local_op(op)||op==DL_OP_OFFLINE_INSTALL){errno=ENOTSUP;return -1;}
 pthread_mutex_lock(&dm->lock);int error=0;
 if(!dm->ready)error=EAGAIN;
 else if(find_open_locked(dm,appid))error=EEXIST;
 else if(op!=DL_OP_LOCAL_DELETE&&!storage_targets_find(&dm->targets_view,target_id))error=ENODEV;
 else if(op==DL_OP_LOCAL_DELETE&&target_id)error=EINVAL;
 if(!error&&dm->count>=DOWNLOAD_QUEUE_MAX){
  unsigned i=0;while(i<dm->count&&(!finished(&dm->q[i])||dm->q[i].cleanup))++i;
  if(i==dm->count)error=ENOSPC;else{memmove(&dm->q[i],&dm->q[i+1],(dm->count-i-1)*sizeof(Entry));--dm->count;}
 }
 if(error){pthread_mutex_unlock(&dm->lock);errno=error;return -1;}
 Entry *e=&dm->q[dm->count++];memset(e,0,sizeof(*e));
 e->appid=appid;e->op=(uint8_t)op;e->state=DL_STATE_QUEUED;e->dest_id=op==DL_OP_LOCAL_DELETE?0:target_id;e->added_utc=now_utc();copy_name(e->name,name);
 e->purge=(uint8_t)((flags&DL_ENQUEUE_PURGE)!=0);
 changed_locked(dm);diag_state(e);   /* not persisted: dirty stays */
 pthread_mutex_unlock(&dm->lock);return 0;
}
int download_offline_refresh(DownloadManager *dm){
 if(!dm||!dm->local_enabled){errno=ENOTSUP;return -1;}
 pthread_mutex_lock(&dm->lock);dm->offline_scanning=1;dm->refresh_req|=5;changed_locked(dm);pthread_mutex_unlock(&dm->lock);return 0;
}
unsigned download_offline_rows(DownloadManager *dm,OfflineRow *rows,unsigned cap,int *scanning){
 if(!dm||!rows)return 0;
 pthread_mutex_lock(&dm->lock);unsigned n=dm->offline.count;if(n>cap)n=cap;
 for(unsigned i=0;i<n;++i)rows[i]=dm->offline.sources[i].row;
 if(scanning)*scanning=dm->offline_scanning;pthread_mutex_unlock(&dm->lock);return n;
}
int download_enqueue_offline(DownloadManager *dm,uint32_t source,uint32_t target){
 if(!dm||!dm->local_enabled){errno=ENOTSUP;return -1;}
 pthread_mutex_lock(&dm->lock);int error=0;const OfflineSource *pick=NULL;
 for(unsigned i=0;i<dm->offline.count;++i)if(dm->offline.sources[i].row.id==source)pick=&dm->offline.sources[i];
 if(!dm->ready)error=EAGAIN;
 else if(!pick||pick->row.status!=INNO_OK)error=ENOENT;
 else if(!storage_targets_find(&dm->targets_view,target))error=ENODEV;
 else for(unsigned i=0;i<dm->count;++i){
  const Entry *e=&dm->q[i];
  if(!finished(e)&&e->op==DL_OP_OFFLINE_INSTALL&&e->installer.source==pick->source&&e->installer.origin==pick->origin&&!strcmp(e->installer.relative,pick->relative)){
   error=EEXIST;break;}
 }
 if(!error&&dm->count>=DOWNLOAD_QUEUE_MAX){
  unsigned i=0;while(i<dm->count&&(!finished(&dm->q[i])||dm->q[i].cleanup))++i;
  if(i==dm->count)error=ENOSPC;else{memmove(&dm->q[i],&dm->q[i+1],(dm->count-i-1)*sizeof(Entry));--dm->count;}
 }
 if(error){pthread_mutex_unlock(&dm->lock);errno=error;return -1;}
 Entry *e=&dm->q[dm->count++];memset(e,0,sizeof(*e));e->appid=source;e->op=DL_OP_OFFLINE_INSTALL;e->target_id=target;
 e->state=DL_STATE_QUEUED;e->added_utc=now_utc();e->installer=*pick;copy_name(e->name,pick->row.name);
 if(pick->row.packed){e->write_total=pick->row.bytes;e->installer.target_dev=storage_targets_find(&dm->targets_view,target)->dev;}
 changed_locked(dm);diag_state(e);pthread_mutex_unlock(&dm->lock);return 0;
}
int download_enqueue_update(DownloadManager *dm,uint32_t appid){return enqueue(dm,appid,DL_OP_UPDATE,0,0,NULL,0);}
int download_enqueue_verify(DownloadManager *dm,uint32_t appid){return enqueue(dm,appid,DL_OP_VERIFY,0,0,NULL,0);}
int download_enqueue_uninstall(DownloadManager *dm,uint32_t appid){return enqueue(dm,appid,DL_OP_UNINSTALL,0,0,NULL,0);}
int download_enqueue_uninstall_ex(DownloadManager *dm,uint32_t appid,unsigned flags){
 if(flags&~(unsigned)DL_ENQUEUE_PURGE){errno=EINVAL;return -1;}return enqueue(dm,appid,DL_OP_UNINSTALL,0,0,NULL,flags);}
int download_enqueue_move(DownloadManager *dm,uint32_t appid,uint32_t target_id){return enqueue(dm,appid,DL_OP_MOVE,0,target_id,NULL,0);}
/* Update/verify/uninstall/move with the game's title, set when the entry is made (Pobieranie never shows "Bez nazwy"). */
int download_enqueue_named(DownloadManager *dm,uint32_t appid,int op,uint32_t dest,unsigned flags,const char *name){
 if((op!=DL_OP_UPDATE&&op!=DL_OP_VERIFY&&op!=DL_OP_UNINSTALL&&op!=DL_OP_MOVE)||(flags&~(unsigned)DL_ENQUEUE_PURGE)||(flags&&op!=DL_OP_UNINSTALL)||(dest&&op!=DL_OP_MOVE)){errno=EINVAL;return -1;}
 return enqueue(dm,appid,op,0,dest,name,flags);}
int download_pause(DownloadManager *dm,uint32_t appid){
 if(!dm||!appid){errno=EINVAL;return -1;}
 pthread_mutex_lock(&dm->lock);Entry *e=find_open_locked(dm,appid);
 if(!e){pthread_mutex_unlock(&dm->lock);errno=ENOENT;return -1;}
 if(e->state==DL_STATE_RUNNING){if(dm->job_req!=REQ_CANCEL)dm->job_req=REQ_PAUSE;atomic_store(&dm->job_cancel,1);}
 else if(e->state!=DL_STATE_PAUSED){e->state=DL_STATE_PAUSED;dm->dirty=1;diag_state(e);}
 changed_locked(dm);pthread_mutex_unlock(&dm->lock);return 0;
}
int download_resume(DownloadManager *dm,uint32_t appid){
 if(!dm||!appid){errno=EINVAL;return -1;}
 pthread_mutex_lock(&dm->lock);Entry *e=find_open_locked(dm,appid);
 if(dm->branches.state==BRANCH_SAVING&&dm->branches.appid==appid){pthread_mutex_unlock(&dm->lock);errno=EBUSY;return -1;}
 if(!e)for(unsigned i=dm->count;i-->0;)if(dm->q[i].appid==appid&&dm->q[i].state==DL_STATE_FAILED){e=&dm->q[i];break;}
 if(!e){pthread_mutex_unlock(&dm->lock);errno=ENOENT;return -1;}
 if(e->state==DL_STATE_PAUSED||e->state==DL_STATE_WAITING||e->state==DL_STATE_FAILED){e->state=DL_STATE_QUEUED;e->error=0;e->hint=0;e->retry_at=0;e->attempts=0;dm->dirty=1;diag_state(e);}
 /* Pause pressed and taken back before the job stopped: it stops (journal
  * flushed) and goes straight back to the queue instead of ending paused. */
 else if(e->state==DL_STATE_RUNNING&&dm->job_req==REQ_PAUSE)dm->job_req=REQ_NONE;
 changed_locked(dm);pthread_mutex_unlock(&dm->lock);return 0;
}
int download_cancel(DownloadManager *dm,uint32_t appid){
 if(!dm||!appid){errno=EINVAL;return -1;}
 pthread_mutex_lock(&dm->lock);Entry *e=find_open_locked(dm,appid);
 /* A failed entry is cancelled too: it leaves the list and its partial data goes (as "Anuluj" of a paused one). */
 if(!e)for(unsigned i=dm->count;i-->0;)if(dm->q[i].appid==appid&&dm->q[i].state==DL_STATE_FAILED){e=&dm->q[i];break;}
 if(!e){pthread_mutex_unlock(&dm->lock);errno=ENOENT;return -1;}
 if(e->state==DL_STATE_RUNNING){dm->job_req=REQ_CANCEL;atomic_store(&dm->job_cancel,1);}
 else{e->state=DL_STATE_CANCELLED;e->error=0;e->hint=0;e->cleanup=e->op==DL_OP_INSTALL||e->op==DL_OP_UPDATE||e->op==DL_OP_VERIFY;
  if(e->op==DL_OP_UPDATE)clear_admitted_update_locked(dm,appid);dm->dirty=1;diag_state(e);}
 changed_locked(dm);pthread_mutex_unlock(&dm->lock);return 0;
}
int download_move_up(DownloadManager *dm,uint32_t appid){
 if(!dm||!appid){errno=EINVAL;return -1;}
 pthread_mutex_lock(&dm->lock);Entry *e=find_open_locked(dm,appid);
 if(!e){pthread_mutex_unlock(&dm->lock);errno=ENOENT;return -1;}
 unsigned i=(unsigned)(e-dm->q);
 if(!i){pthread_mutex_unlock(&dm->lock);errno=ERANGE;return -1;}
 Entry t=dm->q[i-1];dm->q[i-1]=dm->q[i];dm->q[i]=t;dm->dirty=1;changed_locked(dm);
 pthread_mutex_unlock(&dm->lock);return 0;
}
int download_clear_finished(DownloadManager *dm){
 if(!dm){errno=EINVAL;return -1;}
 pthread_mutex_lock(&dm->lock);unsigned k=0,n=dm->count;
 for(unsigned i=0;i<n;++i)if(!finished(&dm->q[i])||dm->q[i].cleanup)dm->q[k++]=dm->q[i];
 dm->count=k;if(k!=n){dm->dirty=1;changed_locked(dm);}
 pthread_mutex_unlock(&dm->lock);return (int)(n-k);
}
int download_check_updates(DownloadManager *dm,uint32_t appid){
 if(!dm){errno=EINVAL;return -1;}
 pthread_mutex_lock(&dm->lock);int error=0;
 if(!appid){dm->check_request|=ready_providers_locked(dm);dm->check_failed=0;if(!dm->check_request)error=ENOTCONN;}
 else if(!game_id_steam_appid(appid)&&!(is_epic(appid)&&epic_enabled(dm))&&!(is_gog(appid)&&gog_enabled(dm)))error=ENOTSUP;
 else if(!installed_locked(dm,appid))error=ENOENT;
 else if(!account_for_locked(dm,appid))error=ENOTCONN;
 else check_add_locked(dm,appid,1);
 changed_locked(dm);pthread_mutex_unlock(&dm->lock);
 if(error){errno=error;return -1;}return 0;
}
int download_updates_cancel(DownloadManager *dm){
 if(!dm){errno=EINVAL;return -1;}
 pthread_mutex_lock(&dm->lock);dm->check_count=dm->check_request=0;atomic_store(&dm->check_cancel,1);changed_locked(dm);pthread_mutex_unlock(&dm->lock);
 return 0;
}
static int update_visible_locked(DownloadManager *dm,const Installed *x){
 return GAME_ID_PROVIDER(x->appid)<CDN_PROVIDER_COUNT&&x->state==INSTALL_INSTALLED&&x->update==DL_UPDATE_AVAILABLE&&x->estimate.appid&&!x->update_queued&&
        account_for_locked(dm,x->appid)&&!find_open_locked(dm,x->appid)&&installed_locked(dm,x->appid)==x;
}
void download_updates_status(DownloadManager *dm,GameUpdates *out){
 out->count=out->checking=out->ready=out->failed=out->waiting=0;if(!dm)return;
 pthread_mutex_lock(&dm->lock);out->ready=ready_providers_locked(dm);out->failed=dm->check_failed;
 out->checking=dm->check_active||dm->check_request||dm->check_count;out->waiting=out->checking&&!dm->check_active&&dm->active_appid;
 for(unsigned i=0;i<dm->installed_count&&out->count<GAME_UPDATES_MAX;++i){const Installed *x=&dm->installed[i];
  if(update_visible_locked(dm,x))out->games[out->count++]=x->estimate;}
 pthread_mutex_unlock(&dm->lock);
}
int download_updates_select(DownloadManager *dm,uint32_t appid){
 if(!dm){errno=EINVAL;return -1;}
 pthread_mutex_lock(&dm->lock);int found=0;
 for(unsigned i=0;i<dm->installed_count;++i){Installed *x=&dm->installed[i];
  if(x->appid==appid&&update_visible_locked(dm,x)){x->estimate.selected=!x->estimate.selected;found=1;changed_locked(dm);break;}}
 pthread_mutex_unlock(&dm->lock);
 if(!found){errno=ENOENT;return -1;}return 0;
}
int download_updates_enqueue(DownloadManager *dm,int all){
 if(!dm){errno=EINVAL;return -1;}
 pthread_mutex_lock(&dm->lock);
 for(unsigned i=0;i<dm->installed_count;++i){Installed *x=&dm->installed[i];
  if(update_visible_locked(dm,x)&&(all||x->estimate.selected)){x->update_queued=1;x->estimate.selected=0;dm->check_dirty=1;}}
 admit_updates_locked(dm);changed_locked(dm);pthread_mutex_unlock(&dm->lock);return 0;
}
void download_cdn_status(DownloadManager *dm,unsigned provider,CdnView *out){
 if(!dm||provider>=CDN_PROVIDER_COUNT){memset(out,0,sizeof(*out));return;}
 pthread_mutex_lock(&dm->lock);*out=dm->cdn[provider];out->connected=(ready_providers_locked(dm)&(1u<<provider))!=0;
 out->waiting=out->testing&&dm->cdn_active!=provider+1&&dm->active_appid;pthread_mutex_unlock(&dm->lock);
}
int download_cdn_select(DownloadManager *dm,unsigned provider,unsigned row){
 if(!dm||provider>=CDN_PROVIDER_COUNT){errno=EINVAL;return -1;}
 pthread_mutex_lock(&dm->lock);CdnView *v=&dm->cdn[provider];int valid=row<=v->count;
 if(valid){memset(&v->manual,0,sizeof(v->manual));if(row)memcpy(v->manual.host,v->hosts[row-1].host,sizeof(v->manual.host));
  dm->cdn_dirty|=1;changed_locked(dm);}
 pthread_mutex_unlock(&dm->lock);if(!valid){errno=ENOENT;return -1;}return 0;
}
int download_cdn_test(DownloadManager *dm,unsigned provider){
 if(!dm||provider>=CDN_PROVIDER_COUNT){errno=EINVAL;return -1;}
 pthread_mutex_lock(&dm->lock);CdnView *v=&dm->cdn[provider];unsigned mask=1u<<provider;int valid=ready_providers_locked(dm)&mask;
 if(v->testing){valid=1;if(dm->cdn_request&mask){dm->cdn_request&=~mask;v->testing=0;}else atomic_store(&dm->cdn_cancel,1);}
 else if(valid){v->testing=1;dm->cdn_request|=mask;}
 changed_locked(dm);pthread_mutex_unlock(&dm->lock);if(!valid){errno=ENOTCONN;return -1;}return 0;
}
void download_storage_refresh(DownloadManager *dm){if(!dm)return;pthread_mutex_lock(&dm->lock);dm->refresh_req|=1;changed_locked(dm);pthread_mutex_unlock(&dm->lock);}

/* ------------------------------------------------------------------ size queries (network worker) */
static int query_run(void *ctx,struct SteamNative *s){
 DmQuery *q=ctx;int er=0;
 q->rc=worker_app_info(q->dm,s,q->appid,q->info,q->owned,NULL,&er,0,q->branch);
 if(!q->rc){uint32_t sel[STEAM_APPINFO_DEPOTS];int n=select_depots(dm_game_language(q->dm,q->appid,q->info),q->info,q->owned,NULL,NULL,0,NULL,sel,NULL);if(n>0)sizes_of(q->info,sel,n,&q->install,&q->download);else q->rc=STEAM_IO_NOT_FOUND;}
 return q->rc;
}
static void query_collect_locked(DownloadManager *dm){
 DmQuery *q=&dm->query;
 if(!q->busy||!network_native_poll(dm->net,&q->call))return;
 if(!q->call.result&&!q->rc&&!strcmp(q->branch,branch_locked(dm,q->appid))){SizeResult *s=&dm->sizes[dm->size_next++%DL_SIZE_SLOTS];*s=(SizeResult){q->appid,1,q->install,q->download};}
 memory_free(q->info);q->info=NULL;q->busy=0;++dm->revision;
}
int download_query_size(DownloadManager *dm,uint32_t appid){
 if(!dm||!appid){errno=EINVAL;return -1;}
 if(!game_id_steam_appid(appid)){errno=ENOTSUP;return -1;}   /* Steam PICS only */
 pthread_mutex_lock(&dm->lock);query_collect_locked(dm);
 DmQuery *q=&dm->query;int rc=0;
 if(q->busy)rc=1;
 else if(!dm->account_ready){rc=-1;errno=ENOTCONN;}
 else if(needs_branch(dm,appid)||!dm->ready){rc=-1;errno=EAGAIN;}
 else if(!(q->info=memory_alloc(sizeof(*q->info)))){rc=-1;errno=ENOMEM;}
 else{
  memset(&q->call,0,sizeof(q->call));q->call.interruptible=1;q->call.run=query_run;q->call.context=q;memcpy(q->call.owner,dm->owner,21);
  q->appid=appid;q->rc=0;q->install=q->download=0;
  strcpy(q->branch,branch_locked(dm,appid));
  if(network_native_submit(dm->net,&q->call)){int e=errno;memory_free(q->info);q->info=NULL;rc=e==EBUSY?1:-1;errno=e;}
  else q->busy=1;
 }
 pthread_mutex_unlock(&dm->lock);return rc;
}

/* ------------------------------------------------------------------ L2: DLC and steamapps path (docs/STEAM_INSTALL_L2.md) */
int download_dlc_entries(const SteamAppInstallInfo *info,const uint8_t owned[STEAM_APPINFO_DEPOTS],const char *language,
                         const InstallRecord *rec,const InstallOptions *opts,DownloadDlcEntry *out,unsigned capacity,unsigned *count){
 if(count)*count=0;
 if(!info||!owned||!count||(!out&&capacity)||info->depot_count>STEAM_APPINFO_DEPOTS){errno=EINVAL;return -1;}
 DlcContext c={info,owned,NULL};uint32_t idx[STEAM_APPINFO_DEPOTS];   /* every owned DLC, also the ones turned off */
 int n=steam_depot_select(info,language,dlc_owned,&c,idx,STEAM_APPINFO_DEPOTS);if(n<0){errno=EINVAL;return -1;}
 unsigned k=0;int cut=0;
 for(int i=0;i<n;++i){const SteamDepotInfo *d=&info->depots[idx[i]];if(!d->dlc_appid||!d->manifest_gid)continue;
  DownloadDlcEntry *e=NULL;for(unsigned x=0;x<k&&!e;++x)if(out[x].appid==d->dlc_appid)e=&out[x];
  if(!e){if(k>=capacity){cut=1;continue;}e=&out[k++];memset(e,0,sizeof(*e));e->appid=d->dlc_appid;e->enabled=!install_options_dlc_off(opts,d->dlc_appid);e->installed=1;}
  e->size+=d->size;e->download+=d->download;if(e->depots<UINT16_MAX)++e->depots;
  int have=0;for(uint32_t r=0;rec&&r<rec->depot_count&&r<INSTALL_MAX_DEPOTS;++r)have|=rec->depots[r].depot_id==d->depot_id&&rec->depots[r].manifest_gid!=0;
  if(!have)e->installed=0;
 }
 *count=k;return cut;
}
/* Download thread: the player's pending option changes go into the games' options.bin (a game no longer installed drops
 * them); the install table and the DLC view follow. */
static void apply_options(DownloadManager *dm){
 for(;;){
  OptRequest reqs[DL_OPT_REQ_MAX];unsigned n=0,k=0;uint32_t appid=0,target=0;
  pthread_mutex_lock(&dm->lock);
  if(!dm->opt_req_count){pthread_mutex_unlock(&dm->lock);return;}
  appid=dm->opt_req[0].appid;
  for(unsigned i=0;i<dm->opt_req_count;++i){if(dm->opt_req[i].appid==appid)reqs[n++]=dm->opt_req[i];else dm->opt_req[k++]=dm->opt_req[i];}
  dm->opt_req_count=k;
  const Installed *x=installed_locked(dm,appid);if(x)target=x->target_id;
  pthread_mutex_unlock(&dm->lock);
  const StorageTarget *t=target?storage_targets_find(&dm->targets,target):NULL;char game[STORAGE_PATH_MAX];InstallOptions o;
  int ok=t&&!install_game_dir(t->games,appid,game,sizeof(game))&&!install_options_load(game,&o);
  if(ok){for(unsigned i=0;i<n;++i){if(reqs[i].kind==OPT_DLC)(void)install_options_set_dlc(&o,reqs[i].dlc,reqs[i].value);
    else o.steam_path=reqs[i].value?INSTALL_STEAM_PATH_ON:INSTALL_STEAM_PATH_OFF;}
   ok=!install_options_save(game,&o);}
  diag_emit(DIAG_DOWNLOAD_STATE,4273,ok?0:1);   /* codes only: never a game or DLC id */
  if(!ok)continue;
  pthread_mutex_lock(&dm->lock);
  for(unsigned i=0;i<dm->installed_count;++i)if(dm->installed[i].appid==appid)dm->installed[i].steam_path=(uint8_t)o.steam_path;
  if(dm->dlc_view.appid==appid){dm->dlc_view.steam_path=(uint8_t)o.steam_path;
   for(unsigned i=0;i<dm->dlc_view.count;++i)dm->dlc_view.entries[i].enabled=!install_options_dlc_off(&o,dm->dlc_view.entries[i].appid);++dm->dlc_view.revision;}
  changed_locked(dm);pthread_mutex_unlock(&dm->lock);
 }
}
static int dlcq_run(void *ctx,struct SteamNative *s){
 DmDlc *q=ctx;int er=0;q->count=0;q->steam_path=0;
 q->rc=worker_app_info(q->dm,s,q->appid,q->info,q->owned,NULL,&er,0,q->branch);
 if(!q->rc){
  InstallOptions o;InstallRecord *rec=memory_alloc(sizeof(*rec));
  if(install_options_load(q->game,&o))memset(&o,0,sizeof(o));
  int have=rec&&!install_record_load(q->game,rec);
  if(download_dlc_entries(q->info,q->owned,dm_game_language(q->dm,q->appid,q->info),have?rec:NULL,&o,q->entries,DOWNLOAD_DLC_MAX,&q->count)<0)q->rc=STEAM_IO_PROTOCOL;
  q->steam_path=(uint8_t)o.steam_path;memory_free(rec);
 }
 return q->rc;
}
static void dlcq_collect_locked(DownloadManager *dm){
 DmDlc *q=&dm->dlcq;
 if(!q->busy||!network_native_poll(dm->net,&q->call))return;
 DownloadDlcStatus *v=&dm->dlc_view;
 if(v->appid==q->appid&&!strcmp(q->branch,branch_locked(dm,q->appid))){
  int rc=q->call.result?q->call.result:q->rc;
  if(rc){v->state=DL_DLC_FAILED;v->error=rc;v->count=0;}
  else{v->state=DL_DLC_READY;v->error=0;v->count=q->count;memcpy(v->entries,q->entries,sizeof(v->entries));v->steam_path=q->steam_path;}
  ++v->revision;}
 memory_free(q->info);q->info=NULL;q->busy=0;++dm->revision;
}
int download_query_dlc(DownloadManager *dm,uint32_t appid){
 if(!dm||!appid){errno=EINVAL;return -1;}
 if(!game_id_steam_appid(appid)){errno=ENOTSUP;return -1;}
 pthread_mutex_lock(&dm->lock);dlcq_collect_locked(dm);
 DmDlc *q=&dm->dlcq;int rc=0;const Installed *x=installed_locked(dm,appid);
 const StorageTarget *t=x?storage_targets_find(&dm->targets_view,x->target_id):NULL;
 if(q->busy)rc=1;
 else if(!x||x->state!=INSTALL_INSTALLED||!t||install_game_dir(t->games,appid,q->game,sizeof(q->game))){rc=-1;errno=ENOENT;}
 else if(!dm->account_ready){rc=-1;errno=ENOTCONN;}
 else if(needs_branch(dm,appid)||!dm->ready){rc=-1;errno=EAGAIN;}
 else if(!(q->info=memory_alloc(sizeof(*q->info)))){rc=-1;errno=ENOMEM;}
 else{
  memset(&q->call,0,sizeof(q->call));q->call.interruptible=1;q->call.run=dlcq_run;q->call.context=q;memcpy(q->call.owner,dm->owner,21);q->appid=appid;q->rc=0;q->count=0;
  strcpy(q->branch,branch_locked(dm,appid));
  if(network_native_submit(dm->net,&q->call)){int e=errno;memory_free(q->info);q->info=NULL;rc=e==EBUSY?1:-1;errno=e;}
  else{q->busy=1;DownloadDlcStatus *v=&dm->dlc_view;if(v->appid!=appid){memset(v,0,sizeof(*v));v->appid=appid;}v->state=DL_DLC_LOADING;v->steam_path=x->steam_path;++v->revision;changed_locked(dm);}
 }
 pthread_mutex_unlock(&dm->lock);return rc;
}
void download_dlc_status(DownloadManager *dm,DownloadDlcStatus *out){
 if(!out)return;memset(out,0,sizeof(*out));if(!dm)return;
 pthread_mutex_lock(&dm->lock);dlcq_collect_locked(dm);*out=dm->dlc_view;
 if(out->appid){Entry *e=find_open_locked(dm,out->appid);out->pending=e&&e->op==DL_OP_UPDATE;}
 pthread_mutex_unlock(&dm->lock);
}
/* Queues one option change of an installed Steam game (under lock). 0 or an errno. */
static int option_request_locked(DownloadManager *dm,uint32_t appid,int kind,uint32_t dlc,int value){
 if(!dm->ready)return EAGAIN;
 const Installed *x=installed_locked(dm,appid);if(!x||x->state!=INSTALL_INSTALLED)return ENOENT;
 /* The same change again replaces the earlier one (only the last choice counts). */
 for(unsigned i=0;i<dm->opt_req_count;++i)if(dm->opt_req[i].appid==appid&&dm->opt_req[i].kind==kind&&dm->opt_req[i].dlc==dlc){dm->opt_req[i].value=(uint8_t)value;return 0;}
 if(dm->opt_req_count>=DL_OPT_REQ_MAX)return ENOSPC;
 dm->opt_req[dm->opt_req_count++]=(OptRequest){appid,dlc,(uint8_t)kind,(uint8_t)value};return 0;
}
int download_set_dlc(DownloadManager *dm,uint32_t appid,uint32_t dlc,int enabled){
 if(!dm||!appid||!dlc||dlc==appid){errno=EINVAL;return -1;}
 if(!game_id_steam_appid(appid)||!game_id_steam_appid(dlc)){errno=ENOTSUP;return -1;}
 pthread_mutex_lock(&dm->lock);
 Entry *e=find_open_locked(dm,appid);int queued=e!=NULL,error=0;
 /* An update that has not started yet takes the change along; anything else of the game (running, verify, move) refuses. */
 if(e&&(e->op!=DL_OP_UPDATE||e->state==DL_STATE_RUNNING))error=EBUSY;
 if(!error)error=option_request_locked(dm,appid,OPT_DLC,dlc,enabled!=0);
 if(!error&&dm->dlc_view.appid==appid){for(unsigned i=0;i<dm->dlc_view.count;++i)if(dm->dlc_view.entries[i].appid==dlc)dm->dlc_view.entries[i].enabled=(uint8_t)(enabled!=0);++dm->dlc_view.revision;}
 if(!error)changed_locked(dm);
 pthread_mutex_unlock(&dm->lock);
 if(error){errno=error;return -1;}
 if(!queued&&enqueue(dm,appid,DL_OP_UPDATE,0,0,NULL,0)&&errno!=EEXIST)return -1;   /* the choice stays: the next update applies it */
 return 0;
}
int download_set_steam_path(DownloadManager *dm,uint32_t appid,int on){
 if(!dm||!appid){errno=EINVAL;return -1;}
 if(!game_id_steam_appid(appid)){errno=ENOTSUP;return -1;}
 pthread_mutex_lock(&dm->lock);int error=option_request_locked(dm,appid,OPT_STEAM_PATH,0,on!=0);
 if(!error){Installed *x=(Installed *)installed_locked(dm,appid);if(x)x->steam_path=(uint8_t)(on?INSTALL_STEAM_PATH_ON:INSTALL_STEAM_PATH_OFF);
  if(dm->dlc_view.appid==appid){dm->dlc_view.steam_path=x?x->steam_path:0;++dm->dlc_view.revision;}changed_locked(dm);}
 pthread_mutex_unlock(&dm->lock);
 if(error){errno=error;return -1;}return 0;
}

/* ------------------------------------------------------------------ status (UI thread) */
int download_online_reserve(DownloadManager *dm,int acquire){
 if(!dm)return -1;
 pthread_mutex_lock(&dm->lock);
 int busy=acquire&&(dm->active_appid||dm->online_reserved||!dm->ready||atomic_load(&dm->stopping));
 if(!busy){dm->online_reserved=!!acquire;changed_locked(dm);}
 pthread_mutex_unlock(&dm->lock);return busy?-1:0;
}
void download_status(DownloadManager *dm,DownloadStatus *out){
 if(!out)return;memset(out,0,sizeof(*out));out->active=-1;if(!dm)return;
 pthread_mutex_lock(&dm->lock);query_collect_locked(dm);
 uint64_t now=now_ms();
 out->revision=dm->revision;out->count=dm->count;out->ready=dm->ready;out->persist_error=dm->persist_error;out->account_ready=dm->account_ready;
 out->busy=dm->online_reserved||!dm->ready||dm->active_appid||dm->refresh_req||dm->refreshing_storage||dm->offline_scanning||
           dm->check_active||dm->check_request||dm->check_count||dm->cdn_active||dm->cdn_request||
           dm->query.busy||dm->dlcq.busy||dm->opt_req_count||branch_busy(&dm->branches);
 for(unsigned i=0;i<dm->count;++i){
  const Entry *e=&dm->q[i];DownloadEntryStatus *s=&out->entries[i];
  if(e->cleanup)out->busy=1;
  s->appid=e->appid;s->op=e->op;s->state=e->state;s->phase=e->phase;s->error=e->error;s->hint=e->hint;s->eta_known=e->eta_known;
  s->target_id=e->target_id;s->dest_id=e->dest_id;s->bytes_done=e->bytes_done;s->bytes_total=e->bytes_total;s->write_done=e->write_done;s->write_total=e->write_total;
  s->files_done=e->files_done;s->files_total=e->files_total;s->speed=e->speed;s->eta_seconds=e->eta;
  s->phase_done=e->phase_done;s->phase_total=e->phase_total;s->skipped_depots=e->skipped;
  s->stopping=e->state==DL_STATE_RUNNING&&e->appid==dm->active_appid?(dm->job_req==REQ_CANCEL?2:dm->job_req==REQ_PAUSE?1:0):0;
  s->retry_seconds=e->state==DL_STATE_WAITING&&e->retry_at>now?(uint32_t)((e->retry_at-now+999)/1000):0;
  memcpy(s->name,e->name,DOWNLOAD_NAME_MAX);
  if(e->state==DL_STATE_RUNNING)out->active=(int)i;
 }
 pthread_mutex_unlock(&dm->lock);
}
int download_app_state(DownloadManager *dm,uint32_t appid,DownloadAppState *out){
 if(!dm||!out||!appid){errno=EINVAL;return -1;}
 memset(out,0,sizeof(*out));out->appid=appid;out->queued=-1;
 pthread_mutex_lock(&dm->lock);query_collect_locked(dm);
 const Installed *x=installed_locked(dm,appid);
 if(game_id_steam_appid(appid))for(unsigned i=0;i<dm->choice_count;++i)if(dm->choices[i].appid==appid){
  strcpy(out->branch,dm->choices[i].name);out->branch_missing=dm->choices[i].missing;break;}
 if(x&&x->choose_branch){strcpy(out->branch,x->installed_branch);out->branch_missing=1;}
 if(x){out->install_state=x->state;out->target_id=x->target_id;out->size_on_disk=x->size;out->build_id=x->build_id;out->update=x->update;out->epic_eos=x->eos;out->steam_path=x->steam_path;}
 for(unsigned i=0;i<dm->count;++i)if(dm->q[i].appid==appid&&!finished(&dm->q[i])){out->queued=(int8_t)i;break;}
 for(unsigned k=0;k<DL_SIZE_SLOTS;++k){unsigned i=(dm->size_next+DL_SIZE_SLOTS-1-k)%DL_SIZE_SLOTS;
  if(dm->sizes[i].known&&dm->sizes[i].appid==appid){out->size_known=1;out->install_size=dm->sizes[i].install;out->download_size=dm->sizes[i].download;break;}}
 pthread_mutex_unlock(&dm->lock);return 0;
}
unsigned download_installed(DownloadManager *dm,uint32_t *appids,unsigned capacity){
 unsigned n=0;if(!dm||!appids)return 0;
 pthread_mutex_lock(&dm->lock);
 for(unsigned i=0;i<dm->installed_count&&n<capacity;++i){
  const Installed *x=&dm->installed[i];int seen=0;if(x->state!=INSTALL_INSTALLED)continue;
  for(unsigned k=0;k<n;++k)seen|=appids[k]==x->appid;if(!seen)appids[n++]=x->appid;}
 pthread_mutex_unlock(&dm->lock);return n;
}
int download_install_table(DownloadManager *dm,uint32_t *revision,InstallScanEntry *out,unsigned capacity,unsigned *count){
 if(count)*count=0;if(!dm||!revision||!count||(!out&&capacity)){errno=EINVAL;return -1;}
 pthread_mutex_lock(&dm->lock);int rc;
 if(!dm->scan_ready){rc=1;errno=EAGAIN;}
 else if(*revision==dm->scan_revision)rc=2;
 else{unsigned n=dm->scan_view_count<capacity?dm->scan_view_count:capacity;if(n)memcpy(out,dm->scan_view,n*sizeof(*out));*count=n;*revision=dm->scan_revision;rc=0;}
 pthread_mutex_unlock(&dm->lock);return rc;
}
int download_set_language(DownloadManager *dm,const char *language){
 if(!dm){errno=EINVAL;return -1;}
 unsigned i=steamworks_language_index(language);
 if(language&&language[0]&&!i){errno=EINVAL;return -1;}
 unsigned old=atomic_exchange(&dm->language,i);
 if(old!=i){pthread_mutex_lock(&dm->lock);
  /* Depot selection changed: install sizes and update states are recomputed. */
  memset(dm->sizes,0,sizeof(dm->sizes));for(unsigned k=0;k<dm->installed_count;++k){dm->installed[k].update=DL_UPDATE_UNKNOWN;dm->installed[k].estimate.selected=0;}dm->check_dirty=1;
  changed_locked(dm);pthread_mutex_unlock(&dm->lock);}
 return 0;
}
const char *download_language(DownloadManager *dm){return dm?dm_language(dm):steamworks_language_resolve(NULL);}
const char *download_game_language(DownloadManager *dm,uint32_t appid,const SteamAppInstallInfo *info){
 if(!dm)return steamworks_language_effective(NULL,info?steamworks_languages_of_depots(info):0,NULL);
 return dm_game_language(dm,appid,info);
}
int download_game_language_changed(DownloadManager *dm,uint32_t appid){
 if(!dm||!appid){errno=EINVAL;return -1;}
 pthread_mutex_lock(&dm->lock);
 for(unsigned k=0;k<DL_SIZE_SLOTS;++k)if(dm->sizes[k].appid==appid)memset(&dm->sizes[k],0,sizeof(dm->sizes[k]));
 for(unsigned k=0;k<dm->installed_count;++k)if(dm->installed[k].appid==appid){dm->installed[k].update=DL_UPDATE_UNKNOWN;dm->installed[k].estimate.selected=0;dm->check_dirty=1;}
 changed_locked(dm);pthread_mutex_unlock(&dm->lock);return 0;
}
int download_app_languages(DownloadManager *dm,uint32_t appid,uint32_t *mask,atomic_int *cancel){
 if(mask)*mask=0;if(!dm||!appid||!mask){errno=EINVAL;return -1;}
 if(!game_id_steam_appid(appid)){errno=ENOTSUP;return -1;}   /* Steam PICS only */
 char owner[21];int ready;
 pthread_mutex_lock(&dm->lock);ready=dm->account_ready;memcpy(owner,dm->owner,sizeof(owner));pthread_mutex_unlock(&dm->lock);
 if(!ready||!owner[0])return NETWORK_CALL_OFFLINE;
 CmRequest r;memset(&r,0,sizeof(r));r.op=CM_APP_LANGUAGES;r.appid=appid;r.reuse=1;
 int rc=cm_call(dm,owner,&r,cancel);
 if(rc){if(rc!=NETWORK_CALL_OFFLINE)diag_emit(DIAG_DEPOT_FAILED,4236,0);return rc;}
 *mask=r.languages;return 0;
}
int download_app_dlc(DownloadManager *dm,uint32_t appid,uint32_t *dlc,unsigned capacity,unsigned *count,atomic_int *cancel){
 if(count)*count=0;if(!dm||!appid||!dlc||!capacity||!count){errno=EINVAL;return -1;}
 if(!game_id_steam_appid(appid)){errno=ENOTSUP;return -1;}   /* Steam PICS only */
 char owner[21];int ready;
 pthread_mutex_lock(&dm->lock);ready=dm->account_ready;memcpy(owner,dm->owner,sizeof(owner));pthread_mutex_unlock(&dm->lock);
 if(!ready||!owner[0])return NETWORK_CALL_OFFLINE;
 CmRequest r;memset(&r,0,sizeof(r));r.op=CM_APP_DLC;r.appid=appid;r.reuse=1;r.dlc=dlc;r.dlc_capacity=capacity;
 int rc=cm_call(dm,owner,&r,cancel);
 if(rc){memset(dlc,0,(size_t)capacity*sizeof(*dlc));if(rc!=NETWORK_CALL_OFFLINE)diag_emit(DIAG_DEPOT_FAILED,4224,0);return rc;}
 *count=r.dlc_count;return 0;
}
typedef struct {DownloadManager *dm;uint32_t appid,owner;} PlayAccess;
static int play_access(void *context,SteamNative *s){
 PlayAccess *p=context;
 int live=network_owns_app_live(p->dm->net,p->appid);
 if(live==0||live==-1)return STEAM_ACCESS_LOST;
 return worker_access(p->dm,s,p->appid,1,&p->owner);
}
int download_steam_access(DownloadManager *dm,uint32_t appid,uint64_t player,uint32_t *owner,int *family,atomic_int *cancel){
 *owner=0;*family=family_game(dm,appid);
 if(!*family)return 0;
 NetworkStatus st;network_status(dm->net,&st);
 if(!network_steam_known(&st)||strtoull(st.auth_steam_id,NULL,10)!=player)return STEAM_ACCESS_UNKNOWN;
 if(st.auth_state==7)return 0; /* already offline with the same account and a listed copy */
 PlayAccess p={dm,appid,0};NetworkNativeCall call={.run=play_access,.context=&p,.interruptible=1};
 snprintf(call.owner,sizeof(call.owner),"%llu",(unsigned long long)player);
 int rc=network_native_call(dm->net,&call,cancel);wipe(&call,sizeof(call));
 if(!rc){*owner=p.owner;*family=p.owner!=0;return 0;}
 return rc==STEAM_ACCESS_LOST||rc==STEAM_ACCESS_BLOCKED?rc:STEAM_ACCESS_UNKNOWN;
}
int download_app_info(DownloadManager *dm,uint32_t appid,SteamAppInstallInfo *info,uint8_t dlc_owned[STEAM_APPINFO_DEPOTS],atomic_int *cancel){
 if(!dm||!appid||!info||!dlc_owned){errno=EINVAL;return -1;}
 if(!game_id_steam_appid(appid)){memset(info,0,sizeof(*info));memset(dlc_owned,0,STEAM_APPINFO_DEPOTS);errno=ENOTSUP;return -1;}   /* Steam PICS only */
 char owner[21],branch[STEAM_BRANCH_BYTES];int ready;
 memset(info,0,sizeof(*info));memset(dlc_owned,0,STEAM_APPINFO_DEPOTS);
 pthread_mutex_lock(&dm->lock);ready=dm->account_ready;memcpy(owner,dm->owner,sizeof(owner));
 const Installed *x=installed_locked(dm,appid);
 strcpy(branch,x&&x->choose_branch?x->installed_branch:branch_locked(dm,appid));
 int unknown=x&&x->choose_branch&&!branch[0];
 pthread_mutex_unlock(&dm->lock);
 if(unknown)return STEAM_BRANCH_UNAVAILABLE;
 strcpy(info->branch,branch);   /* also on OFFLINE: bind the launch cache to this choice */
 if(!ready||!owner[0])return NETWORK_CALL_OFFLINE;
 CmRequest r;memset(&r,0,sizeof(r));r.op=CM_APP_INFO;r.appid=appid;r.reuse=1;r.branch=branch;r.info=info;r.dlc_owned=dlc_owned;
 int rc=cm_call(dm,owner,&r,cancel);
 if(rc){memset(info,0,sizeof(*info));memset(dlc_owned,0,STEAM_APPINFO_DEPOTS);strcpy(info->branch,branch);if(rc!=NETWORK_CALL_OFFLINE)diag_emit(DIAG_DEPOT_FAILED,4219,r.eresult>1&&r.eresult<=1000000?r.eresult:0);}
 if(rc==STEAM_IO_PROTOCOL&&r.eresult>1&&!retryable_eresult(r.eresult)&&family_game(dm,appid))return STEAM_ACCESS_DENIED;
 return rc;
}
void download_storage_targets(DownloadManager *dm,StorageTargetList *out){
 if(!out)return;memset(out,0,sizeof(*out));if(!dm)return;
 pthread_mutex_lock(&dm->lock);*out=dm->targets_view;pthread_mutex_unlock(&dm->lock);
}

/* ------------------------------------------------------------------ Steam Cloud (network worker) */
static void cloud_progress(void *ctx,uint64_t done,uint64_t total){
 DmCloud *c=ctx;pthread_mutex_lock(&c->dm->lock);c->done=done;c->total=total;++c->revision;++c->dm->revision;pthread_mutex_unlock(&c->dm->lock);
}
static void cloud_finish(DmCloud *c,int state,int failure){
 pthread_mutex_lock(&c->dm->lock);c->state=state;c->failure=failure;++c->revision;changed_locked(c->dm);pthread_mutex_unlock(&c->dm->lock);
}
static int cloud_run(void *ctx,struct SteamNative *s){
 DmCloud *c=ctx;DownloadManager *dm=c->dm;
 SteamCloudIo io;memset(&io,0,sizeof(io));uint64_t steamid=0;
 if(steam_cloud_rpc_native(&io.rpc,s,&steamid)){cloud_finish(c,DL_CLOUD_FAILED,STEAM_CLOUD_E_NOT_READY);return STEAM_IO_PROTOCOL;}
 io.http.send=download_cloud_http_send;io.http.ctx=&c->cancel;io.cancelled=&c->cancel;io.progress=cloud_progress;io.progress_ctx=c;
 SteamCloudLocation loc={c->appid,steamid,c->game_root,c->prefix_root,c->state_root};
 int failure=0,rc=0;
 char owner[21];pthread_mutex_lock(&dm->lock);memcpy(owner,dm->owner,sizeof(owner));pthread_mutex_unlock(&dm->lock);
 /* An upload after a session stays pending on disk until a sync of the game ends well. */
 if(c->stage==CLOUD_STAGE_CHECK&&c->phase==DL_CLOUD_AFTER_SESSION)(void)pending_change(dm,c->appid,account_hash(owner),1);
 if(c->stage==CLOUD_STAGE_CHECK){
  SteamAppInstallInfo *info=memory_alloc(sizeof(*info));int er=0;
  if(!info){cloud_finish(c,DL_CLOUD_FAILED,STEAM_CLOUD_E_LOCAL_IO);return STEAM_IO_LIMIT;}
  rc=steam_native_app_info(s,c->appid,info,&er);
  if(rc){memory_free(info);cloud_finish(c,DL_CLOUD_FAILED,er>1?STEAM_CLOUD_E_REFUSED:STEAM_CLOUD_E_TRANSPORT);return rc;}
  uint32_t pending=0,mask=0;
  if(c->phase==DL_CLOUD_BEFORE_LAUNCH&&info->has_cloud&&!steam_cloud_launch_intent(&loc,&io,&pending,&mask)){
   pthread_mutex_lock(&dm->lock);c->pending=pending;pthread_mutex_unlock(&dm->lock);}
  SteamCloudPlan *plan=NULL;
  rc=steam_cloud_check(&loc,info,&io,&plan,&failure);memory_free(info);
  if(rc){steam_cloud_plan_free(plan);cloud_finish(c,DL_CLOUD_FAILED,failure?failure:STEAM_CLOUD_E_TRANSPORT);return rc;}
  SteamCloudSummary sum;steam_cloud_plan_summary(plan,&sum);
  pthread_mutex_lock(&dm->lock);c->plan=plan;c->summary=sum;++c->revision;changed_locked(dm);pthread_mutex_unlock(&dm->lock);
  if(sum.status==STEAM_CLOUD_CONFLICT||sum.status==STEAM_CLOUD_NEEDS_ACCOUNT){cloud_finish(c,DL_CLOUD_DECISION,0);return 0;}
  if(sum.status!=STEAM_CLOUD_READY){
   pthread_mutex_lock(&dm->lock);cloud_release(c);pthread_mutex_unlock(&dm->lock);
   (void)pending_change(dm,c->appid,0,0);cloud_finish(c,DL_CLOUD_DONE,0);return 0;}
 }else if(!c->plan||steam_cloud_resolve(c->plan,c->resolution,c->confirm)){cloud_finish(c,DL_CLOUD_FAILED,STEAM_CLOUD_E_ARGUMENT);return STEAM_IO_PROTOCOL;}
 SteamCloudOutcome outcome;memset(&outcome,0,sizeof(outcome));
 rc=steam_cloud_apply(c->plan,&loc,&io,&outcome);
 pthread_mutex_lock(&dm->lock);c->outcome=outcome;cloud_release(c);pthread_mutex_unlock(&dm->lock);
 /* Applied (before a launch too: its plan uploads what the last session left): nothing pending any more. */
 if(!rc)(void)pending_change(dm,c->appid,0,0);
 cloud_finish(c,rc?DL_CLOUD_FAILED:DL_CLOUD_DONE,rc?(outcome.failure?outcome.failure:STEAM_CLOUD_E_TRANSPORT):0);
 return rc;
}

/* ---- Epic Cloud (epic_cloud.c): one thread per sync, the same states, summary and decision as Steam Cloud ----
 * The baseline (digest of the save set + manifest name after the last good sync) lives in
 * <private>/cloud/epic-<n>/epic-baseline.bin; downloads stage in .../work and back up replaced saves in .../backup. */
#define EPIC_BASELINE_FILE "epic-baseline.bin"
static uint64_t account_hash(const char *steam_id);
static int epic_cloud_failure(int e,int upload){
 switch(e){
  case EPIC_CLOUD_E_ARGUMENT:return STEAM_CLOUD_E_ARGUMENT;
  case EPIC_CLOUD_E_AUTH:return STEAM_CLOUD_E_NOT_READY;
  case EPIC_CLOUD_E_REFUSED:case EPIC_CLOUD_E_LINK_REFUSED:return STEAM_CLOUD_E_REFUSED;
  case EPIC_CLOUD_E_RESPONSE:case EPIC_CLOUD_E_LINK:return STEAM_CLOUD_E_PROTOCOL;
  case EPIC_CLOUD_E_NOT_FOUND:case EPIC_CLOUD_E_INCOMPLETE:return upload?STEAM_CLOUD_E_UPLOAD:STEAM_CLOUD_E_DOWNLOAD;
  case EPIC_CLOUD_E_DAMAGED:return STEAM_CLOUD_E_DAMAGED;
  case EPIC_CLOUD_E_TOO_LARGE:return STEAM_CLOUD_E_TOO_LARGE;
  case EPIC_CLOUD_E_LOCAL_IO:case EPIC_CLOUD_E_MEMORY:return STEAM_CLOUD_E_LOCAL_IO;
  case EPIC_CLOUD_E_LOCAL_CHANGED:return STEAM_CLOUD_E_LOCAL_CHANGED;
  case EPIC_CLOUD_E_PATH:return STEAM_CLOUD_E_MAPPING;
  case EPIC_CLOUD_E_CANCELLED:return STEAM_CLOUD_E_CANCELLED;
  case EPIC_CLOUD_E_UNSUPPORTED:return STEAM_CLOUD_E_ENCRYPTED;
  default:return STEAM_CLOUD_E_TRANSPORT;
 }
}
static int baseline_path(const DmCloud *c,char *out){return snprintf(out,APP_PATHS_MAX,"%s/" EPIC_BASELINE_FILE,c->state_root)>=APP_PATHS_MAX?-1:0;}
/* File: "EPCB2\n", valid, account hash[8] (FNV-1a of the Epic account id, never the id), digest[20], manifest
 * name[EPIC_CLOUD_NAME_MAX], CRC-32. Missing, damaged, older format or another account's = no baseline: a baseline only
 * describes the Cloud of the account that made it (another account's saves are never judged against it). */
#define BASELINE_SIZE (6+1+8+20+EPIC_CLOUD_NAME_MAX+4)
static void baseline_load(const DmCloud *c,uint64_t account,EpicCloudBaseline *b){
 memset(b,0,sizeof(*b));char p[APP_PATHS_MAX];if(baseline_path(c,p))return;
 unsigned char d[BASELINE_SIZE];int fd=open(p,O_RDONLY|O_NOFOLLOW);if(fd<0)return;
 ssize_t n=read(fd,d,sizeof(d));close(fd);
 if(n!=(ssize_t)sizeof(d)||memcmp(d,"EPCB2\n",6)||get32(d+sizeof(d)-4)!=crc32_bytes(d,sizeof(d)-4)||d[6]>1||d[35+EPIC_CLOUD_NAME_MAX-1])return;
 uint64_t owner=(uint64_t)get32(d+7)|(uint64_t)get32(d+11)<<32;if(!account||owner!=account)return;
 b->valid=d[6];memcpy(b->digest,d+15,20);memcpy(b->manifest,d+35,EPIC_CLOUD_NAME_MAX);
}
static int baseline_save(const DmCloud *c,uint64_t account,const EpicCloudBaseline *b){
 char p[APP_PATHS_MAX],t[APP_PATHS_MAX+8];if(baseline_path(c,p)||snprintf(t,sizeof(t),"%s.tmp",p)>=(int)sizeof(t))return -1;
 if(app_paths_mkdirs(c->state_root,0700)&&errno!=EEXIST)return -1;
 unsigned char d[BASELINE_SIZE];memset(d,0,sizeof(d));memcpy(d,"EPCB2\n",6);d[6]=b->valid?1:0;put32(d+7,(uint32_t)account);put32(d+11,(uint32_t)(account>>32));
 memcpy(d+15,b->digest,20);memcpy(d+35,b->manifest,EPIC_CLOUD_NAME_MAX);d[35+EPIC_CLOUD_NAME_MAX-1]=0;put32(d+sizeof(d)-4,crc32_bytes(d,sizeof(d)-4));
 int fd=open(t,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0600);if(fd<0)return -1;
 int ok=write(fd,d,sizeof(d))==(ssize_t)sizeof(d)&&!fsync(fd);ok&=!close(fd);if(!ok||rename(t,p)){unlink(t);return -1;}return 0;
}
static void epic_cloud_progress(void *ctx,uint64_t done,uint64_t total){cloud_progress(ctx,done,total);}
static void epic_cloud_fail(DmCloud *c,int failure,int stage,int error){diag_emit(DIAG_CLOUD_FAILED,40+stage,error);cloud_finish(c,DL_CLOUD_FAILED,failure);}
static void epic_cloud_run(DmCloud *c){
 DownloadManager *dm=c->dm;EpicSession *ses=memory_alloc(sizeof(*ses));EpicInstallInfo *info=memory_alloc(sizeof(*info));char *save=memory_alloc(APP_PATHS_MAX);
 EpicCloudListing *listing=NULL;
 if(!ses||!info||!save){epic_cloud_fail(c,STEAM_CLOUD_E_LOCAL_IO,0,ENOMEM);goto done;}
 if(c->stage==CLOUD_STAGE_CHECK&&c->phase==DL_CLOUD_AFTER_SESSION)(void)pending_change(dm,c->appid,0,1);
 if(dm->epic.session(dm->epic.context,ses)){epic_cloud_fail(c,STEAM_CLOUD_E_NOT_READY,0,ENOTCONN);goto done;}
 uint64_t account=account_hash(ses->account_id);
 int lr=epic_install_info_load(c->game_root,info);
 if(lr){epic_cloud_fail(c,STEAM_CLOUD_E_LOCATION,0,lr<0?errno:ENOENT);goto done;}
 if(!info->cloud_folder[0]){   /* the game keeps no saves in Epic Cloud */
  pthread_mutex_lock(&dm->lock);memset(&c->summary,0,sizeof(c->summary));c->summary.status=STEAM_CLOUD_NONE;pthread_mutex_unlock(&dm->lock);
  (void)pending_change(dm,c->appid,0,0);cloud_finish(c,DL_CLOUD_DONE,0);goto done;}
 EpicCloudPathVars vars={c->prefix_root,c->game_root,ses->account_id,NULL};
 if(epic_cloud_resolve_folder(info->cloud_folder,&vars,save,APP_PATHS_MAX)){epic_cloud_fail(c,STEAM_CLOUD_E_MAPPING,0,EPIC_CLOUD_E_PATH);goto done;}
 EpicCloudIo io;memset(&io,0,sizeof(io));epic_cloud_transport_https(&io.transport,&c->cancel);
 io.cancelled=&c->cancel;io.account_id=ses->account_id;io.app_name=info->app_name;io.access_token=ses->access_token;io.progress=epic_cloud_progress;io.progress_ctx=c;
#ifdef DOWNLOAD_MANAGER_TEST
 io.retry_base_ms=retry_base_ms<1000u?retry_base_ms:0;
#endif
 EpicCloudFilter filter={info->cloud_include[0]?info->cloud_include:NULL,info->cloud_exclude[0]?info->cloud_exclude:NULL};
 EpicCloudStatus est;memset(&est,0,sizeof(est));int verdict;
 if(c->stage==CLOUD_STAGE_CHECK){
  int rc=epic_cloud_list(&io,&listing,&est);
  if(rc){epic_cloud_fail(c,epic_cloud_failure(rc,0),est.stage,rc);goto done;}
  EpicCloudLocalState local;rc=epic_cloud_local_state(save,&filter,&local);
  if(rc){epic_cloud_fail(c,epic_cloud_failure(rc,1),EPIC_CLOUD_STAGE_SCAN,rc);goto done;}
  EpicCloudBaseline base;baseline_load(c,account,&base);
  EpicCloudManifest rm;memset(&rm,0,sizeof(rm));size_t count=epic_cloud_manifest_count(listing);int has_remote=count&&!epic_cloud_manifest_at(listing,0,&rm);
  EpicCloudDecision dec;if(epic_cloud_decide(&local,has_remote?&rm:NULL,base.valid?&base:NULL,&dec)){epic_cloud_fail(c,STEAM_CLOUD_E_ARGUMENT,0,0);goto done;}
  SteamCloudSummary sum;memset(&sum,0,sizeof(sum));
  sum.status=dec.verdict==EPIC_CLOUD_SYNC_CONFLICT?STEAM_CLOUD_CONFLICT:dec.verdict==EPIC_CLOUD_SYNC_DOWNLOAD||dec.verdict==EPIC_CLOUD_SYNC_UPLOAD?STEAM_CLOUD_READY:STEAM_CLOUD_UP_TO_DATE;
  sum.downloads=dec.verdict==EPIC_CLOUD_SYNC_DOWNLOAD;sum.uploads=dec.verdict==EPIC_CLOUD_SYNC_UPLOAD;sum.conflicts=dec.verdict==EPIC_CLOUD_SYNC_CONFLICT;
  sum.local_files=local.files;sum.local_bytes=local.bytes;sum.local_latest=local.latest_mtime>0?(uint64_t)local.latest_mtime:0;
  sum.remote_files=has_remote?(uint32_t)count:0;sum.remote_latest=has_remote&&rm.build_time>0?(uint64_t)rm.build_time:0;sum.unchanged=dec.verdict==EPIC_CLOUD_SYNC_UP_TO_DATE;
  pthread_mutex_lock(&dm->lock);c->summary=sum;c->epic_decision=dec;memcpy(c->epic_save,save,APP_PATHS_MAX);++c->revision;changed_locked(dm);pthread_mutex_unlock(&dm->lock);
  if(dec.verdict==EPIC_CLOUD_SYNC_CONFLICT){   /* the player decides: the listing waits with the decision */
   pthread_mutex_lock(&dm->lock);c->epic_listing=listing;listing=NULL;pthread_mutex_unlock(&dm->lock);
   diag_emit(DIAG_CLOUD_STAGE,54,0);cloud_finish(c,DL_CLOUD_DECISION,0);goto done;}
  if(dec.verdict==EPIC_CLOUD_SYNC_NONE||dec.verdict==EPIC_CLOUD_SYNC_UP_TO_DATE){
   /* Both sides equal without a baseline (first sync on this console): remember them. */
   if(dec.verdict==EPIC_CLOUD_SYNC_UP_TO_DATE&&has_remote&&(!base.valid||memcmp(base.digest,local.digest,20))){
    EpicCloudBaseline nb;memset(&nb,0,sizeof(nb));nb.valid=1;memcpy(nb.digest,local.digest,20);snprintf(nb.manifest,sizeof(nb.manifest),"%s",rm.name);(void)baseline_save(c,account,&nb);}
   (void)pending_change(dm,c->appid,0,0);diag_emit(DIAG_CLOUD_STAGE,50+dec.verdict,0);cloud_finish(c,DL_CLOUD_DONE,0);goto done;}
  verdict=dec.verdict;
 }else{
  pthread_mutex_lock(&dm->lock);listing=c->epic_listing;c->epic_listing=NULL;int res=c->resolution;EpicCloudDecision dec=c->epic_decision;memcpy(save,c->epic_save,APP_PATHS_MAX);pthread_mutex_unlock(&dm->lock);
  verdict=res==STEAM_CLOUD_KEEP_LOCAL?EPIC_CLOUD_SYNC_UPLOAD:res==STEAM_CLOUD_KEEP_CLOUD?EPIC_CLOUD_SYNC_DOWNLOAD:dec.verdict;
  if(verdict!=EPIC_CLOUD_SYNC_UPLOAD&&verdict!=EPIC_CLOUD_SYNC_DOWNLOAD){epic_cloud_fail(c,STEAM_CLOUD_E_NEEDS_CHOICE,0,0);goto done;}
  if(verdict==EPIC_CLOUD_SYNC_DOWNLOAD&&!listing){epic_cloud_fail(c,STEAM_CLOUD_E_STATE,0,0);goto done;}
 }
 EpicCloudTransfer x;memset(&x,0,sizeof(x));int rc;
 if(verdict==EPIC_CLOUD_SYNC_DOWNLOAD){
  char work[APP_PATHS_MAX],backup[APP_PATHS_MAX];
  if(snprintf(work,sizeof(work),"%s/work",c->state_root)>=(int)sizeof(work)||snprintf(backup,sizeof(backup),"%s/backup",c->state_root)>=(int)sizeof(backup)||
     (app_paths_mkdirs(c->state_root,0700)&&errno!=EEXIST)){epic_cloud_fail(c,STEAM_CLOUD_E_LOCAL_IO,0,errno);goto done;}
  rc=epic_cloud_download(&io,listing,0,save,work,backup,&x,&est);
 }else{
  rc=epic_cloud_upload(&io,save,&filter,info->cloud_folder,(int64_t)time(NULL),&x,&est);
  if(rc==EPIC_CLOUD_E_EMPTY){(void)pending_change(dm,c->appid,0,0);cloud_finish(c,DL_CLOUD_DONE,0);goto done;}   /* nothing to keep in the Cloud */
 }
 SteamCloudOutcome out;memset(&out,0,sizeof(out));
 if(rc){out.failure=epic_cloud_failure(rc,verdict==EPIC_CLOUD_SYNC_UPLOAD);pthread_mutex_lock(&dm->lock);c->outcome=out;pthread_mutex_unlock(&dm->lock);
  epic_cloud_fail(c,out.failure,est.stage,rc);goto done;}
 if(verdict==EPIC_CLOUD_SYNC_DOWNLOAD){out.downloaded=x.files;out.backed_up=x.backed_up;}else out.uploaded=x.files;
 EpicCloudBaseline nb;memset(&nb,0,sizeof(nb));nb.valid=1;memcpy(nb.digest,x.digest,20);memcpy(nb.manifest,x.manifest,sizeof(nb.manifest));nb.manifest[sizeof(nb.manifest)-1]=0;
 if(baseline_save(c,account,&nb))diag_emit(DIAG_CLOUD_FAILED,49,errno);
 pthread_mutex_lock(&dm->lock);c->outcome=out;pthread_mutex_unlock(&dm->lock);
 (void)pending_change(dm,c->appid,0,0);diag_emit(DIAG_CLOUD_STAGE,50+verdict,(int)x.files);cloud_finish(c,DL_CLOUD_DONE,0);
done:
 if(listing)epic_cloud_listing_free(listing);
 if(ses){epic_session_wipe(ses);memory_free(ses);}if(info){memset(info,0,sizeof(*info));memory_free(info);}if(save){memset(save,0,APP_PATHS_MAX);memory_free(save);}
}
static _Atomic(DownloadPlaytimeHook) playtime_hook;
void download_set_playtime_hook(DownloadPlaytimeHook h){atomic_store(&playtime_hook,h);}
/* Epic playtime after the session (whatever the Cloud result): the queued session goes out with the session's token. */
static void epic_playtime_after(DmCloud *c){
 DownloadPlaytimeHook h=atomic_load(&playtime_hook);DownloadManager *dm=c->dm;if(!h||c->phase!=DL_CLOUD_AFTER_SESSION||atomic_load(&c->cancel))return;
 EpicSession *ses=memory_alloc(sizeof(*ses));if(!ses)return;
 if(!dm->epic.session(dm->epic.context,ses)){int rc=h(epic_facts_dir(dm),ses->access_token,ses->account_id,&c->cancel);if(rc==1)(void)network_catalog_playtime_refresh(dm->net);}
 epic_session_wipe(ses);memory_free(ses);
}
static void *epic_cloud_main(void *arg){DmCloud *c=arg;epic_cloud_run(c);epic_playtime_after(c);atomic_store(&c->epic_running,0);return NULL;}
/* ---- GOG Cloud (gog_cloud.c, docs/GOG_CLOUD.md): account session -> the game's client secret (build meta) -> game token
 * (gog_auth_game_token) -> remote-config locations -> one sync of every location. cloud.failed 60 + stage, cloud.stage
 * 70 + verdict. State: <private>/cloud/gog-<n> (gog-baseline.bin, work/, backup/). */
static int gog_cloud_failure(int e,int upload){
 switch(e){
  case GOG_CLOUD_E_ARGUMENT:return STEAM_CLOUD_E_ARGUMENT;
  case GOG_CLOUD_E_TRANSPORT:case GOG_CLOUD_E_SERVER:return STEAM_CLOUD_E_TRANSPORT;
  case GOG_CLOUD_E_AUTH:case GOG_CLOUD_E_REFUSED:return STEAM_CLOUD_E_REFUSED;
  case GOG_CLOUD_E_RESPONSE:return STEAM_CLOUD_E_PROTOCOL;
  case GOG_CLOUD_E_DAMAGED:return STEAM_CLOUD_E_DAMAGED;
  case GOG_CLOUD_E_TOO_LARGE:return STEAM_CLOUD_E_TOO_LARGE;
  case GOG_CLOUD_E_LOCAL_IO:case GOG_CLOUD_E_MEMORY:return STEAM_CLOUD_E_LOCAL_IO;
  case GOG_CLOUD_E_LOCAL_CHANGED:return STEAM_CLOUD_E_LOCAL_CHANGED;
  case GOG_CLOUD_E_PATH:return STEAM_CLOUD_E_MAPPING;
  case GOG_CLOUD_E_CANCELLED:return STEAM_CLOUD_E_CANCELLED;
  default:return upload?STEAM_CLOUD_E_UPLOAD:STEAM_CLOUD_E_DOWNLOAD;
 }
}
static void gog_cloud_fail(DmCloud *c,int failure,int stage,int error){diag_emit(DIAG_CLOUD_FAILED,60+stage,error>0&&error<1000?error:0);cloud_finish(c,DL_CLOUD_FAILED,failure);}
static void gog_cloud_progress(void *ctx,uint64_t done,uint64_t total){cloud_progress(ctx,done,total);}
static void gog_cloud_run(DmCloud *c){
 DownloadManager *dm=c->dm;GogToken *ses=memory_alloc(sizeof(*ses));GogInstallInfo *info=memory_alloc(sizeof(*info));GogCloudLocations *L=memory_alloc(sizeof(*L));
 char *secret=memory_alloc(GOG_GAME_CLIENT_MAX+1),*access=memory_alloc(GOG_TOKEN_MAX+1),uid[GOG_USER_ID_MAX+1];uid[0]=0;
 if(!ses||!info||!L||!secret||!access){gog_cloud_fail(c,STEAM_CLOUD_E_LOCAL_IO,0,ENOMEM);goto done;}
 memset(ses,0,sizeof(*ses));
 if(!dm->gog.session||dm->gog.session(dm->gog.context,ses)||!ses->refresh_token[0]){gog_cloud_fail(c,STEAM_CLOUD_E_NOT_READY,GOG_CLOUD_STAGE_TOKEN,ENOTCONN);goto done;}
 int lr=gog_install_info_load(c->game_root,info);
 if(lr){gog_cloud_fail(c,STEAM_CLOUD_E_LOCATION,0,lr<0?errno:ENOENT);goto done;}
 if(!info->client_id[0]||!info->product){   /* no game client: the game keeps no saves in GOG Cloud */
  pthread_mutex_lock(&dm->lock);memset(&c->summary,0,sizeof(c->summary));c->summary.status=STEAM_CLOUD_NONE;pthread_mutex_unlock(&dm->lock);
  (void)pending_change(dm,c->appid,0,0);cloud_finish(c,DL_CLOUD_DONE,0);goto done;}
 int status=0,rc=gog_cloud_client_secret(ses->access_token,info->product,info->client_id,&c->cancel,secret,GOG_GAME_CLIENT_MAX+1,&status);
 if(rc){gog_cloud_fail(c,gog_cloud_failure(rc,0),GOG_CLOUD_STAGE_TOKEN,status?status:rc);goto done;}
 GogAuthCall call;memset(&call,0,sizeof(call));call.cancelled=&c->cancel;
 rc=gog_auth_game_token(&call,ses->refresh_token,info->client_id,secret,access,GOG_TOKEN_MAX+1,uid,sizeof(uid));wipe(secret,GOG_GAME_CLIENT_MAX+1);
 if(rc){gog_cloud_fail(c,rc==GOG_AUTH_E_REJECTED?STEAM_CLOUD_E_NOT_READY:rc==GOG_AUTH_E_INPUT?STEAM_CLOUD_E_ARGUMENT:STEAM_CLOUD_E_TRANSPORT,GOG_CLOUD_STAGE_TOKEN,call.http_status?call.http_status:-rc);goto done;}
 if((rc=gog_cloud_locations(info->client_id,&c->cancel,L,&status))){gog_cloud_fail(c,gog_cloud_failure(rc,0),GOG_CLOUD_STAGE_CONFIG,status?status:rc);goto done;}
 if(!L->enabled){pthread_mutex_lock(&dm->lock);memset(&c->summary,0,sizeof(c->summary));c->summary.status=STEAM_CLOUD_NONE;pthread_mutex_unlock(&dm->lock);
  (void)pending_change(dm,c->appid,0,0);diag_emit(DIAG_CLOUD_STAGE,70,0);cloud_finish(c,DL_CLOUD_DONE,0);goto done;}
 int force=GOG_CLOUD_AUTO;
 if(c->stage==CLOUD_STAGE_APPLY){pthread_mutex_lock(&dm->lock);int res=c->resolution;c->gog_decision=0;pthread_mutex_unlock(&dm->lock);
  force=res==STEAM_CLOUD_KEEP_LOCAL?GOG_CLOUD_KEEP_LOCAL:res==STEAM_CLOUD_KEEP_CLOUD?GOG_CLOUD_KEEP_CLOUD:GOG_CLOUD_AUTO;
  if(force==GOG_CLOUD_AUTO){gog_cloud_fail(c,STEAM_CLOUD_E_NEEDS_CHOICE,0,0);goto done;}}
 GogCloudIo io;memset(&io,0,sizeof(io));io.prefix_root=c->prefix_root;io.install_dir=c->game_root;io.state_root=c->state_root;io.user_id=uid;io.access_token=access;
 io.client_id=info->client_id;io.cancel=&c->cancel;io.progress=gog_cloud_progress;io.progress_ctx=c;
 GogCloudReport rep;int stage=0;rc=gog_cloud_sync(&io,L,force,&rep,&stage,&status);
 SteamCloudSummary sum;memset(&sum,0,sizeof(sum));
 sum.status=rep.verdict==GOG_CLOUD_SYNC_CONFLICT?STEAM_CLOUD_CONFLICT:rep.verdict==GOG_CLOUD_SYNC_DOWNLOAD||rep.verdict==GOG_CLOUD_SYNC_UPLOAD?STEAM_CLOUD_READY:STEAM_CLOUD_UP_TO_DATE;
 sum.downloads=rep.verdict==GOG_CLOUD_SYNC_DOWNLOAD;sum.uploads=rep.verdict==GOG_CLOUD_SYNC_UPLOAD;sum.conflicts=rep.verdict==GOG_CLOUD_SYNC_CONFLICT;sum.needs_account=!rep.baseline;
 sum.local_files=rep.local_files;sum.remote_files=rep.remote_files;sum.local_bytes=rep.local_bytes;sum.local_latest=rep.local_latest>0?(uint64_t)rep.local_latest:0;
 sum.remote_latest=rep.remote_latest>0?(uint64_t)rep.remote_latest:0;sum.unchanged=rep.verdict==GOG_CLOUD_SYNC_UP_TO_DATE;
 pthread_mutex_lock(&dm->lock);if(c->stage!=CLOUD_STAGE_APPLY)c->summary=sum;++c->revision;changed_locked(dm);pthread_mutex_unlock(&dm->lock);
 if(rc){SteamCloudOutcome out;memset(&out,0,sizeof(out));out.failure=gog_cloud_failure(rc,stage==GOG_CLOUD_STAGE_UPLOAD||stage==GOG_CLOUD_STAGE_DELETE);
  pthread_mutex_lock(&dm->lock);c->outcome=out;pthread_mutex_unlock(&dm->lock);gog_cloud_fail(c,out.failure,stage,status?status:rc);goto done;}
 if(force==GOG_CLOUD_AUTO&&rep.verdict==GOG_CLOUD_SYNC_CONFLICT){   /* the player decides; the choice runs the sync again */
  pthread_mutex_lock(&dm->lock);c->gog_decision=1;pthread_mutex_unlock(&dm->lock);diag_emit(DIAG_CLOUD_STAGE,74,0);cloud_finish(c,DL_CLOUD_DECISION,0);goto done;}
 {SteamCloudOutcome out;memset(&out,0,sizeof(out));out.downloaded=rep.downloads;out.uploaded=rep.uploads;out.backed_up=rep.backed_up;
  out.removed_remote=rep.verdict==GOG_CLOUD_SYNC_UPLOAD||force==GOG_CLOUD_KEEP_LOCAL?rep.deletes:0;out.removed_local=rep.verdict==GOG_CLOUD_SYNC_DOWNLOAD||force==GOG_CLOUD_KEEP_CLOUD?rep.deletes:0;
  pthread_mutex_lock(&dm->lock);c->outcome=out;pthread_mutex_unlock(&dm->lock);}
 (void)pending_change(dm,c->appid,0,0);diag_emit(DIAG_CLOUD_STAGE,70+rep.verdict,(int)(rep.uploads+rep.downloads));cloud_finish(c,DL_CLOUD_DONE,0);
done:
 if(ses){gog_token_wipe(ses);memory_free(ses);}if(info){memset(info,0,sizeof(*info));memory_free(info);}memory_free(L);
 if(secret){wipe(secret,GOG_GAME_CLIENT_MAX+1);memory_free(secret);}if(access){wipe(access,GOG_TOKEN_MAX+1);memory_free(access);}wipe(uid,sizeof(uid));
}
static _Atomic(DownloadGogPlaytimeHook) gog_playtime_hook;
void download_set_gog_playtime_hook(DownloadGogPlaytimeHook h){atomic_store(&gog_playtime_hook,h);}
static void gog_playtime_after(DmCloud *c){
 DownloadManager *dm=c->dm;DownloadGogPlaytimeHook h=atomic_load(&gog_playtime_hook);if(!h||c->phase!=DL_CLOUD_AFTER_SESSION||!dm->gog.session)return;
 GogToken *ses=memory_alloc(sizeof(*ses));if(!ses)return;memset(ses,0,sizeof(*ses));
 if(!dm->gog.session(dm->gog.context,ses)){int rc=h(gog_facts_dir(dm),ses,&c->cancel);if(rc==1)(void)network_catalog_playtime_refresh(dm->net);}
 gog_token_wipe(ses);memory_free(ses);
}
static void *gog_cloud_main(void *arg){DmCloud *c=arg;gog_cloud_run(c);gog_playtime_after(c);atomic_store(&c->epic_running,0);return NULL;}
/* Caller holds dm->lock (the slot is idle). */
static int epic_cloud_submit_locked(DownloadManager *dm){
 DmCloud *c=&dm->cloud;atomic_store(&c->cancel,0);c->state=DL_CLOUD_RUNNING;c->failure=0;c->done=c->total=0;++c->revision;
 atomic_store(&c->epic_running,1);
 pthread_attr_t attr;int rc=pthread_attr_init(&attr);   /* the provider thread: Epic Cloud, or GOG Cloud for a GOG game */
 if(!rc){(void)pthread_attr_setstacksize(&attr,512u*1024u);rc=pthread_create(&c->epic_thread,&attr,is_gog(c->appid)?gog_cloud_main:epic_cloud_main,c);pthread_attr_destroy(&attr);}
 if(rc){atomic_store(&c->epic_running,0);c->state=DL_CLOUD_FAILED;c->failure=STEAM_CLOUD_E_BUSY;errno=EAGAIN;return -1;}
 c->epic_started=1;changed_locked(dm);return 0;
}
unsigned download_cloud_message_key(const DownloadCloudStatus *c){
 if(!c)return I18N_KEY_COUNT;
 if(GAME_ID_PROVIDER(c->appid)==PROVIDER_GOG){
  if(c->state==DL_CLOUD_DONE)return c->summary.status==STEAM_CLOUD_NONE?I18N_MOD_CLOUD_GOG_NONE:I18N_MOD_CLOUD_STATUS_UP_TO_DATE;
  if(c->state!=DL_CLOUD_FAILED)return c->state==DL_CLOUD_DECISION?I18N_MOD_CLOUD_GOG_CONFLICT:I18N_KEY_COUNT;
  switch(c->failure){
   case STEAM_CLOUD_E_NOT_READY:return I18N_MOD_CLOUD_GOG_NOT_READY;
   case STEAM_CLOUD_E_TRANSPORT:return I18N_MOD_CLOUD_GOG_TRANSPORT;
   case STEAM_CLOUD_E_REFUSED:return I18N_MOD_CLOUD_GOG_REFUSED;
   case STEAM_CLOUD_E_PROTOCOL:return I18N_MOD_CLOUD_GOG_PROTOCOL;
   case STEAM_CLOUD_E_DOWNLOAD:return I18N_MOD_CLOUD_GOG_DOWNLOAD;
   case STEAM_CLOUD_E_UPLOAD:return I18N_MOD_CLOUD_GOG_UPLOAD;
   case STEAM_CLOUD_E_MAPPING:return I18N_MOD_CLOUD_PROVIDER_MAPPING;
   case STEAM_CLOUD_E_LOCATION:return I18N_MOD_CLOUD_PROVIDER_LOCATION;
   default:return steam_cloud_failure_key(c->failure);
  }
 }
 if(GAME_ID_PROVIDER(c->appid)!=PROVIDER_EPIC){
  if(c->state==DL_CLOUD_FAILED)return steam_cloud_failure_key(c->failure);
  if(c->state==DL_CLOUD_DONE)return steam_cloud_status_key(c->summary.status);
  return I18N_KEY_COUNT;
 }
 if(c->state==DL_CLOUD_DONE){
  switch(c->summary.status){case STEAM_CLOUD_NONE:return I18N_MOD_CLOUD_EPIC_NONE;
   case STEAM_CLOUD_CONFLICT:return I18N_MOD_CLOUD_EPIC_CONFLICT;
   default:return I18N_MOD_CLOUD_STATUS_UP_TO_DATE;}
 }
 if(c->state!=DL_CLOUD_FAILED)return c->state==DL_CLOUD_DECISION?I18N_MOD_CLOUD_EPIC_CONFLICT:I18N_KEY_COUNT;
 switch(c->failure){
  case STEAM_CLOUD_E_NOT_READY:return I18N_MOD_CLOUD_EPIC_NOT_READY;
  case STEAM_CLOUD_E_TRANSPORT:return I18N_MOD_CLOUD_EPIC_TRANSPORT;
  case STEAM_CLOUD_E_REFUSED:return I18N_MOD_CLOUD_EPIC_REFUSED;
  case STEAM_CLOUD_E_PROTOCOL:return I18N_MOD_CLOUD_EPIC_PROTOCOL;
  case STEAM_CLOUD_E_DOWNLOAD:return I18N_MOD_CLOUD_EPIC_DOWNLOAD;
  case STEAM_CLOUD_E_UPLOAD:return I18N_MOD_CLOUD_EPIC_UPLOAD;
  case STEAM_CLOUD_E_ENCRYPTED:return I18N_MOD_CLOUD_EPIC_ENCRYPTED;
  case STEAM_CLOUD_E_MAPPING:return I18N_MOD_CLOUD_PROVIDER_MAPPING;
  case STEAM_CLOUD_E_LOCATION:return I18N_MOD_CLOUD_PROVIDER_LOCATION;
  default:return steam_cloud_failure_key(c->failure);
 }
}
const char *download_cloud_message(const DownloadCloudStatus *c){return key_text(download_cloud_message_key(c));}

/* ---- durable post-session uploads ---- */
static uint64_t account_hash(const char *steam_id){
 if(!steam_id||!*steam_id)return 0;uint64_t h=1469598103934665603ull;for(const unsigned char *p=(const unsigned char *)steam_id;*p;++p){h^=*p;h*=1099511628211ull;}return h?h:1;
}
/* File: magic line, then "<appid> <16 hex account>" lines (no names, no SteamID). Blocking. */
static void pending_load(DownloadManager *dm){
 PrivateStore st;char text[64*DOWNLOAD_CLOUD_PENDING_MAX+16];size_t size=0;int rc=-1;
 pthread_mutex_lock(&dm->pending_io);
 if(dm->pending_loaded){pthread_mutex_unlock(&dm->pending_io);return;}
 if(!private_store_open(&st,dm->state_dir,DL_CLOUD_PENDING_LOCK)){rc=private_store_read(&st,DOWNLOAD_CLOUD_PENDING_FILE,text,sizeof(text)-1,&size);private_store_close(&st);}
 /* Unreadable (lock timeout, EPERM, EIO): not loaded - retried later and nothing is written over the file meanwhile. */
 if(rc<0){pthread_mutex_unlock(&dm->pending_io);return;}
 pthread_mutex_lock(&dm->lock);
 if(!rc&&size>=sizeof(DL_CLOUD_PENDING_MAGIC)-1&&!memcmp(text,DL_CLOUD_PENDING_MAGIC,sizeof(DL_CLOUD_PENDING_MAGIC)-1)){
  text[size]=0;char *p=text+sizeof(DL_CLOUD_PENDING_MAGIC)-1;
  while(*p&&dm->pending_count<DOWNLOAD_CLOUD_PENDING_MAX){
   char *end=NULL;unsigned long appid=strtoul(p,&end,10);if(end==p||*end!=' ')break;p=end+1;
   unsigned long long account=strtoull(p,&end,16);if(end==p||*end!='\n')break;p=end+1;
   if(!appid||appid>0xffffffffu)continue;int dup=0;for(unsigned i=0;i<dm->pending_count;++i)dup|=dm->pending[i].appid==appid;
   if(!dup){dm->pending[dm->pending_count].appid=(uint32_t)appid;dm->pending[dm->pending_count].account=account;++dm->pending_count;}
  }
 }
 dm->pending_loaded=1;changed_locked(dm);pthread_mutex_unlock(&dm->lock);pthread_mutex_unlock(&dm->pending_io);
}
/* Writes the current list (snapshot under the lock). Caller holds pending_io. */
static int pending_write_io(DownloadManager *dm){
 char text[64*DOWNLOAD_CLOUD_PENDING_MAX+16];size_t n=0;
 pthread_mutex_lock(&dm->lock);
 n=(size_t)snprintf(text,sizeof(text),"%s",DL_CLOUD_PENDING_MAGIC);
 for(unsigned i=0;i<dm->pending_count;++i)n+=(size_t)snprintf(text+n,sizeof(text)-n,"%u %016llx\n",(unsigned)dm->pending[i].appid,(unsigned long long)dm->pending[i].account);
 int empty=!dm->pending_count;pthread_mutex_unlock(&dm->lock);
 PrivateStore st;if(private_store_open(&st,dm->state_dir,DL_CLOUD_PENDING_LOCK))return -1;
 int rc=empty?private_store_remove(&st,DOWNLOAD_CLOUD_PENDING_FILE):private_store_write(&st,DOWNLOAD_CLOUD_PENDING_FILE,text,n);
 if(empty&&rc&&errno==ENOENT)rc=0;
 private_store_close(&st);return rc;
}
/* add 1: appid pending for account (kept when already listed; a known account replaces 0); add 0: removed. */
static int pending_change(DownloadManager *dm,uint32_t appid,uint64_t account,int add){
 if(!dm->pending_loaded)pending_load(dm);
 pthread_mutex_lock(&dm->pending_io);pthread_mutex_lock(&dm->lock);
 if(!dm->pending_loaded){pthread_mutex_unlock(&dm->lock);diag_emit(DIAG_CLOUD_FAILED,13,EIO);pthread_mutex_unlock(&dm->pending_io);errno=EIO;return -1;}
 int at=-1,changed=0,full=0;for(unsigned i=0;i<dm->pending_count;++i)if(dm->pending[i].appid==appid)at=(int)i;
 if(add&&at<0&&dm->pending_count>=DOWNLOAD_CLOUD_PENDING_MAX){
  /* Full: an entry of another known account (never offered here) makes room; otherwise the add fails visibly. */
  uint64_t me=dm->account_ready?account_hash(dm->owner):0;int victim=-1;
  for(unsigned i=0;i<dm->pending_count&&victim<0;++i)if(dm->pending[i].account&&dm->pending[i].account!=account&&dm->pending[i].account!=me)victim=(int)i;
  if(victim>=0)dm->pending[victim]=dm->pending[--dm->pending_count];else full=1;
 }
 if(full){pthread_mutex_unlock(&dm->lock);diag_emit(DIAG_CLOUD_FAILED,13,ENOSPC);pthread_mutex_unlock(&dm->pending_io);errno=ENOSPC;return -1;}
 if(add&&at<0){dm->pending[dm->pending_count].appid=appid;dm->pending[dm->pending_count++].account=account;changed=1;}
 else if(add&&at>=0&&account&&dm->pending[at].account!=account){dm->pending[at].account=account;changed=1;}
 else if(!add&&at>=0){dm->pending[at]=dm->pending[--dm->pending_count];changed=1;}
 if(changed)changed_locked(dm);
 pthread_mutex_unlock(&dm->lock);
 int rc=changed?pending_write_io(dm):0;
 if(rc)diag_emit(DIAG_CLOUD_FAILED,13,errno?errno:EIO);   /* pending list not saved: errno only */
 pthread_mutex_unlock(&dm->pending_io);return rc;
}
int download_cloud_pending_add(DownloadManager *dm,uint32_t appid,const char *steam_id){
 if(!dm||!appid){errno=EINVAL;return -1;}
 if(is_epic(appid)&&game_id_valid(appid)&&epic_enabled(dm))return pending_change(dm,appid,0,1);   /* Epic: account not tracked (any account) */
 if(is_gog(appid)&&game_id_valid(appid)&&gog_enabled(dm))return pending_change(dm,appid,0,1);     /* GOG: the same */
 if(!game_id_steam_appid(appid)){errno=ENOTSUP;return -1;}
 return pending_change(dm,appid,account_hash(steam_id),1);
}
unsigned download_cloud_pending(DownloadManager *dm,uint32_t *out,unsigned capacity){
 if(!dm||!out)return 0;unsigned n=0;
 pthread_mutex_lock(&dm->lock);uint64_t me=dm->seen_owner[0]?account_hash(dm->seen_owner):0;   /* offline (7) too */
 for(unsigned i=0;i<dm->pending_count&&n<capacity;++i)if(!dm->pending[i].account||(me&&dm->pending[i].account==me))out[n++]=dm->pending[i].appid;
 pthread_mutex_unlock(&dm->lock);return n;
}
/* Call slot free for reuse (caller holds dm->lock). */
static int cloud_idle_locked(DownloadManager *dm){
 DmCloud *c=&dm->cloud;
 /* Epic sync thread: busy while it runs; joined (it is past its last lock) once it finished. */
 if(c->epic_started){if(atomic_load(&c->epic_running))return 0;pthread_join(c->epic_thread,NULL);c->epic_started=0;}
 if(c->submitted&&!network_native_poll(dm->net,&c->call))return 0;
 if(c->submitted&&c->state==DL_CLOUD_RUNNING){ /* the worker refused the call (signed out, stopping) */
  c->state=c->stage==CLOUD_STAGE_APPLY&&c->plan?DL_CLOUD_DECISION:DL_CLOUD_FAILED;c->failure=c->state==DL_CLOUD_FAILED?STEAM_CLOUD_E_NOT_READY:0;++c->revision;++dm->revision;}
 c->submitted=0;return 1;
}
static int cloud_submit_locked(DownloadManager *dm){
 DmCloud *c=&dm->cloud;memset(&c->call,0,sizeof(c->call));c->call.run=cloud_run;c->call.context=c;memcpy(c->call.owner,dm->owner,21);
 atomic_store(&c->cancel,0);c->state=DL_CLOUD_RUNNING;c->failure=0;c->done=c->total=0;++c->revision;
 if(network_native_submit(dm->net,&c->call)){int e=errno;c->state=DL_CLOUD_FAILED;c->failure=STEAM_CLOUD_E_BUSY;errno=e;return -1;}
 c->submitted=1;changed_locked(dm);return 0;
}
int download_cloud_sync(DownloadManager *dm,uint32_t appid,int phase){
 if(!dm||!appid||(phase!=DL_CLOUD_BEFORE_LAUNCH&&phase!=DL_CLOUD_AFTER_SESSION)){errno=EINVAL;return -1;}
 int gog=is_gog(appid)&&game_id_valid(appid),epic=(is_epic(appid)&&game_id_valid(appid))||gog;   /* epic: the provider thread (Epic or GOG Cloud) */
 if(!game_id_steam_appid(appid)&&!(is_epic(appid)&&game_id_valid(appid)&&epic_enabled(dm))&&!(gog&&gog_enabled(dm))){errno=ENOTSUP;return -1;}   /* Steam, Epic and GOG Cloud */
 pthread_mutex_lock(&dm->lock);
 DmCloud *c=&dm->cloud;int rc=0;
 const Installed *x=installed_locked(dm,appid);const StorageTarget *t=x?storage_targets_find(&dm->targets_view,x->target_id):NULL;
 const Entry *e=find_open_locked(dm,appid);
 if(!cloud_idle_locked(dm)||c->state==DL_CLOUD_DECISION)rc=1;
 else if(!x||x->state!=INSTALL_INSTALLED||!t){rc=-1;errno=ENOENT;}
 else if(e&&e->state==DL_STATE_RUNNING){rc=1;}
 else if(!account_for_locked(dm,appid)){rc=-1;errno=ENOTCONN;}
 else{
  char cloud[APP_PATHS_MAX],stem[GAME_ID_STEM_MAX];
  /* State: <cloud>/<appid> for Steam (as before), <cloud>/epic-<n> for Epic. */
  if(install_game_dir(t->games,appid,c->game_root,sizeof(c->game_root))||app_paths_build(APP_PATH_PW_PREFIX,appid,NULL,c->prefix_root,sizeof(c->prefix_root))||
     app_paths_build(APP_PATH_CLOUD,0,NULL,cloud,sizeof(cloud))||(epic&&game_id_stem(appid,stem,sizeof(stem))<0)||
     (epic?snprintf(c->state_root,sizeof(c->state_root),"%s/%s",cloud,stem):snprintf(c->state_root,sizeof(c->state_root),"%s/%u",cloud,(unsigned)appid))>=(int)sizeof(c->state_root)){rc=-1;errno=ENAMETOOLONG;}
  else{cloud_release(c);memset(&c->summary,0,sizeof(c->summary));memset(&c->outcome,0,sizeof(c->outcome));c->appid=appid;c->phase=phase;c->stage=CLOUD_STAGE_CHECK;c->pending=0;
   if(epic?epic_cloud_submit_locked(dm):cloud_submit_locked(dm))rc=errno==EBUSY?1:-1;}
 }
 pthread_mutex_unlock(&dm->lock);return rc;
}
int download_provider_ready(DownloadManager *dm,uint32_t appid){
 if(!dm||!appid)return 0;pthread_mutex_lock(&dm->lock);int r=account_for_locked(dm,appid)&&(!is_gog(appid)||gog_enabled(dm))&&(!is_epic(appid)||epic_enabled(dm));pthread_mutex_unlock(&dm->lock);return r?1:0;
}
int download_cloud_resolve(DownloadManager *dm,int resolution,int confirm_account){
 if(!dm||resolution<STEAM_CLOUD_AUTOMATIC||resolution>STEAM_CLOUD_KEEP_CLOUD){errno=EINVAL;return -1;}
 pthread_mutex_lock(&dm->lock);DmCloud *c=&dm->cloud;int rc=0;
 int gog=is_gog(c->appid),epic=is_epic(c->appid)||gog;
 if(!cloud_idle_locked(dm)||c->state!=DL_CLOUD_DECISION||!(gog?c->gog_decision:epic?c->epic_listing!=NULL:c->plan!=NULL)){rc=-1;errno=ENOENT;}
 else if(!account_for_locked(dm,c->appid)){rc=-1;errno=ENOTCONN;}
 else{c->stage=CLOUD_STAGE_APPLY;c->resolution=resolution;c->confirm=confirm_account?1:0;if(epic?epic_cloud_submit_locked(dm):cloud_submit_locked(dm)){c->state=DL_CLOUD_DECISION;rc=-1;}}
 pthread_mutex_unlock(&dm->lock);return rc;
}
void download_cloud_dismiss(DownloadManager *dm){
 if(!dm)return;
 pthread_mutex_lock(&dm->lock);DmCloud *c=&dm->cloud;
 if(!cloud_idle_locked(dm))atomic_store(&c->cancel,1);   /* running: it finishes as cancelled */
 else{cloud_release(c);c->state=DL_CLOUD_IDLE;c->failure=0;++c->revision;changed_locked(dm);}
 pthread_mutex_unlock(&dm->lock);
}
void download_cloud_status(DownloadManager *dm,DownloadCloudStatus *out){
 if(!out)return;memset(out,0,sizeof(*out));if(!dm)return;
 pthread_mutex_lock(&dm->lock);DmCloud *c=&dm->cloud;(void)cloud_idle_locked(dm);
 out->state=c->state;out->appid=c->appid;out->phase=c->phase;out->summary=c->summary;out->outcome=c->outcome;out->failure=c->failure;
 out->pending_remote=c->pending;out->done=c->done;out->total=c->total;out->revision=c->revision;
 pthread_mutex_unlock(&dm->lock);
}

/* ------------------------------------------------------------------ Cloud HTTP(S) transport
 * One request per TLS connection ("Connection: close"); deadlines restart
 * after every transferred block (stalled transfers time out, slow ones do not). */
static int header_ok(const char *s,int name){
 if(!s||!*s)return !name&&s;
 for(const unsigned char *p=(const unsigned char *)s;*p;++p){if(*p<32&&*p!='\t')return 0;if(*p==127)return 0;if(name&&(*p==':'||*p==' '||*p=='\t'))return 0;}
 return 1;
}
static int host_ok(const char *h){
 size_t n=h?strlen(h):0;if(!n||n>253)return 0;
 for(size_t i=0;i<n;++i){char c=h[i];if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='.'))return 0;}
 return 1;
}
static int find_header(const char *head,const char *key,char *out,size_t cap){
 const char *p=strstr(head,"\r\n");size_t k=strlen(key);int found=0;if(!p)return -1;p+=2;
 while(*p&&strncmp(p,"\r\n",2)){
  const char *end=strstr(p,"\r\n");if(!end)return -1;
  if((size_t)(end-p)>k&&p[k]==':'&&!strncasecmp(p,key,k)){if(found++)return -1;const char *v=p+k+1;while(v<end&&(*v==' '||*v=='\t'))++v;size_t n=(size_t)(end-v);while(n&&(v[n-1]==' '||v[n-1]=='\t'))--n;if(n>=cap)return -1;memcpy(out,v,n);out[n]=0;}
  p=end+2;
 }
 return found;
}
static int sink_bytes(const SteamCloudHttpRequest *r,const unsigned char *data,size_t n,uint64_t *total){
 if(*total+n<*total||*total+n>r->response_limit)return STEAM_IO_LIMIT;*total+=n;
 return r->sink?r->sink(r->sink_ctx,data,n):0;
}
static int read_some(SteamTLS *t,unsigned char *buf,size_t n,size_t *got){
 int rc=steam_tls_read(t,buf,n,now_ms()+DL_CLOUD_IO_MS);if(rc<0)return rc;*got=(size_t)rc;return 0;
}
static int read_exact(SteamTLS *t,unsigned char *buf,size_t n){
 while(n){size_t got=0;int rc=read_some(t,buf,n,&got);if(rc)return rc;if(!got)return STEAM_IO_PROTOCOL;buf+=got;n-=got;}return 0;
}
static int read_line(SteamTLS *t,char *out,size_t cap){
 size_t n=0;while(n+1<cap){int rc=read_exact(t,(unsigned char *)out+n,1);if(rc)return rc;if(n&&out[n]=='\n'&&out[n-1]=='\r'){out[n-1]=0;return 0;}++n;}return STEAM_IO_LIMIT;
}
int download_cloud_http_send(void *ctx,const SteamCloudHttpRequest *r,int *status){
 atomic_int local;atomic_init(&local,0);atomic_int *cancel=ctx?(atomic_int *)ctx:&local;
 if(status)*status=0;
 if(!r||!status||!host_ok(r->host)||!r->path||r->path[0]!='/'||!header_ok(r->path,0)||strchr(r->path,' ')||(r->header_count&&!r->headers)||r->header_count>64||
    (r->method!=STEAM_CLOUD_HTTP_GET&&r->method!=STEAM_CLOUD_HTTP_POST&&r->method!=STEAM_CLOUD_HTTP_PUT)||(r->body_size&&!r->body))return STEAM_IO_PROTOCOL;
 for(unsigned i=0;i<r->header_count;++i)if(!header_ok(r->headers[i].name,1)||!header_ok(r->headers[i].value,0)||
  !strcasecmp(r->headers[i].name,"Host")||!strcasecmp(r->headers[i].name,"Content-Length")||!strcasecmp(r->headers[i].name,"Connection")||!strcasecmp(r->headers[i].name,"Transfer-Encoding"))return STEAM_IO_PROTOCOL;
 const char *method=r->method==STEAM_CLOUD_HTTP_GET?"GET":r->method==STEAM_CLOUD_HTTP_POST?"POST":"PUT";
 size_t cap=DL_CLOUD_HEADER_MAX;char *req=memory_alloc(cap);unsigned char *buf=memory_alloc(65536);SteamTLS *t=NULL;int rc=0;
 if(!req||!buf){rc=STEAM_IO_LIMIT;goto done;}
 /* Request head: exact headers; the path may carry signed tokens (wiped below). */
 int n=snprintf(req,cap,"%s %s HTTP/1.1\r\nHost: %s\r\n",method,r->path,r->host);size_t used=n>0?(size_t)n:cap;
 for(unsigned i=0;i<r->header_count&&used<cap;++i){n=snprintf(req+used,cap-used,"%s: %s\r\n",r->headers[i].name,r->headers[i].value);used=n<0?cap:used+(size_t)n;}
 if(used<cap&&r->method!=STEAM_CLOUD_HTTP_GET){n=snprintf(req+used,cap-used,"Content-Length: %llu\r\n",(unsigned long long)r->body_size);used=n<0?cap:used+(size_t)n;}
 if(used<cap){n=snprintf(req+used,cap-used,"Connection: close\r\n\r\n");used=n<0?cap:used+(size_t)n;}
 if(used>=cap){rc=STEAM_IO_LIMIT;goto done;}
 if(!(t=steam_tls_create(cancel))){rc=STEAM_IO_LIMIT;goto done;}
 if((rc=steam_tls_open(t,r->host,cloud_port,now_ms()+DL_CLOUD_CONNECT_MS)))goto done;
 if((rc=steam_tls_write(t,req,used,now_ms()+DL_CLOUD_IO_MS)))goto done;
 wipe(req,used);
 for(uint64_t off=0;off<r->body_size;){
  size_t k=r->body_size-off>65536u?65536u:(size_t)(r->body_size-off);
  if(r->body(r->body_ctx,off,buf,k)){rc=STEAM_IO_ERROR;goto done;}
  if((rc=steam_tls_write(t,buf,k,now_ms()+DL_CLOUD_IO_MS)))goto done;
  off+=k;
 }
 /* Response head; interim 1xx heads (100 Continue, 103 Early Hints) may come first even
  * unasked (RFC 9110 15.2) and are skipped, at most 8. */
 int code=0;
 for(unsigned interim=0;;++interim){
  used=0;
  for(;;){if(used+1>=cap){rc=STEAM_IO_LIMIT;goto done;}if((rc=read_exact(t,(unsigned char *)req+used,1)))goto done;++used;if(used>=4&&!memcmp(req+used-4,"\r\n\r\n",4))break;}
  req[used]=0;
  if(sscanf(req,"HTTP/1.%*u %d",&code)!=1||code<100||code>599){rc=STEAM_IO_PROTOCOL;goto done;}
  if(code>=200)break;
  if(code==101||interim>=8){rc=STEAM_IO_PROTOCOL;goto done;}
 }
 char value[64],te[32];int has_length=find_header(req,"Content-Length",value,sizeof(value)),chunked=find_header(req,"Transfer-Encoding",te,sizeof(te));
 if(has_length<0||chunked<0||(has_length&&chunked)||(chunked&&strcasecmp(te,"chunked"))){rc=STEAM_IO_PROTOCOL;goto done;}
 uint64_t total=0;
 if(code==204||code==304){*status=code;goto done;}
 /* Upload (no sink): the status decides; the body is never needed and the connection is
  * closed anyway. Reading it made a 2xx without length followed by a close without
  * close_notify a transport failure (console: Trine 4 cloud.failed 7/12). */
 if(!r->sink&&r->method!=STEAM_CLOUD_HTTP_GET){*status=code;goto done;}
 /* Error bodies are never read (the connection is closed anyway): the sink
  * only ever sees a 2xx body and a large error page cannot turn a status into
  * a transport failure. */
 if(code>=300){*status=code;goto done;}
 if(has_length){
  char *end=NULL;unsigned long long len=strtoull(value,&end,10);if(!value[0]||!end||*end||value[0]=='-'){rc=STEAM_IO_PROTOCOL;goto done;}
  if(len>r->response_limit){rc=STEAM_IO_LIMIT;goto done;}
  for(uint64_t left=len;left;){size_t k=left>65536u?65536u:(size_t)left;if((rc=read_exact(t,buf,k))||(rc=sink_bytes(r,buf,k,&total)))goto done;left-=k;}
 }else if(chunked){
  for(;;){
   char line[128];if((rc=read_line(t,line,sizeof(line))))goto done;
   char *end=NULL;unsigned long long len=strtoull(line,&end,16);if(end==line||(*end&&*end!=';')||line[0]=='-'){rc=STEAM_IO_PROTOCOL;goto done;}
   if(!len){unsigned trailers=0;do{if((rc=read_line(t,line,sizeof(line))))goto done;if(++trailers>32){rc=STEAM_IO_LIMIT;goto done;}}while(line[0]);break;}
   if(len>r->response_limit-total){rc=STEAM_IO_LIMIT;goto done;}
   for(uint64_t left=len;left;){size_t k=left>65536u?65536u:(size_t)left;if((rc=read_exact(t,buf,k))||(rc=sink_bytes(r,buf,k,&total)))goto done;left-=k;}
   unsigned char crlf[2];if((rc=read_exact(t,crlf,2)))goto done;if(memcmp(crlf,"\r\n",2)){rc=STEAM_IO_PROTOCOL;goto done;}
  }
 }else{
  for(;;){size_t got=0;if((rc=read_some(t,buf,65536u,&got)))goto done;if(!got)break;if((rc=sink_bytes(r,buf,got,&total)))goto done;}
 }
 *status=code;
done:
 if(req)wipe(req,cap);
 memory_free(req);memory_free(buf);steam_tls_destroy(t);
 return rc;
}
