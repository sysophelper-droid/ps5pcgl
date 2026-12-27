/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_RUNTIME_LAUNCH_H
#define PS5PCGL_RUNTIME_LAUNCH_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Handing a game to prospero-win and learning how it ended
 * (docs/GAME_LAUNCH.md). The platform calls sit behind an injected backend
 * so the sequencing, fallbacks and journal are host-tested. */

#define RUNTIME_LAUNCH_ARGS 8          /* Playden-verified LaunchApp limits */
#define RUNTIME_LAUNCH_ARG_SIZE 512
#define RUNTIME_LAUNCH_QUEUED 0x80940010u          /* caller is closed, then target starts */
#define RUNTIME_LAUNCH_ALREADY_INITIALIZED 0x80940018u
#define RUNTIME_LAUNCH_CLOSE_WAIT_MS 20000u        /* still alive after this: "runtime did not start" */
#define RUNTIME_LAUNCH_JOURNAL_KEEP 16u
#define RUNTIME_LAUNCH_JOURNAL_LIMIT 4096u

/* LaunchParameters of sceLncUtilLaunchApp / sceSystemServiceLaunchApp
 * (Playden title_runtime.h: size 32, crash_report @16, check_flag @24). */
typedef struct {
    uint32_t size,user_id,app_options;
    uint64_t crash_report;
    uint32_t check_flag;
} RuntimeLaunchParameters;

enum {RUNTIME_ORIGIN_LIBRARY=0,RUNTIME_ORIGIN_TILE=1};
enum {RUNTIME_METHOD_NONE=0,RUNTIME_METHOD_LNC=1,RUNTIME_METHOD_SYSTEM=2,RUNTIME_METHOD_PSFWD=3,RUNTIME_METHOD_LOADEXEC=4};

typedef struct {
    void *context;
    /* sceLncUtilInitialize (0 or ALREADY_INITIALIZED = ready); NULL = absent. */
    uint32_t (*lnc_initialize)(void *context);
    uint32_t (*lnc_launch)(void *context,const char *title,const char **argv,RuntimeLaunchParameters *parameters);
    uint32_t (*system_launch)(void *context,const char *title,const char **argv,RuntimeLaunchParameters *parameters);
    /* sceUserServiceGetForegroundUser: 0 and *user, or an SCE error code. */
    uint32_t (*foreground_user)(void *context,int32_t *user);
    /* psfwd launcher 127.0.0.1:10199: 0 reply received (stage + codes), -1 no launcher/reply. */
    int (*psfwd_launch)(void *context,const char *title,int argc,const char *const *argv,uint32_t *stage,uint32_t codes[2]);
    uint64_t (*now)(void *context);                       /* UTC seconds */
    int (*random)(void *context,unsigned char *data,size_t size);
    uint32_t (*load_exec)(void *context,const char *path,const char **argv); /* success never returns */
} RuntimeLaunchBackend;
/* Console backend (dynamic SystemService resolution as in Playden); NULL in
 * host/payload builds. */
const RuntimeLaunchBackend *runtime_launch_native_backend(void);

typedef struct {
    uint32_t appid;
    int origin;                       /* RUNTIME_ORIGIN_* */
    char profile_sha256[65];          /* runtime_profile_install digest ("" unknown) */
    const char *runtime_title;        /* NULL = PPSA99995 */
    const char *return_title;         /* NULL = PPSA99587 */
    const char *runtime_dir;          /* NULL = legacy title, otherwise LoadExec in our title */
    void (*on_launch)(void *context,const char *session); /* before LoadExec or after LaunchApp accepts */
    void *launch_context;
} RuntimeLaunchRequest;
typedef struct {
    int accepted,queued,method;       /* attempted LoadExec or accepting method (RUNTIME_METHOD_*) */
    uint32_t codes[4];                /* raw result per method (0 = not tried) */
    uint32_t user_code;               /* foreground user lookup result */
    char session[37];                 /* uuid v4 */
} RuntimeLaunchResult;

/* 1 if ^[A-Z]{4}[0-9]{5}$. */
int runtime_launch_title_valid(const char *title);
/* argv for the runtime: profile=steam-<appid>, session=<uuid>, and
 * return=<title> (library) or exit=1 (tile). Unknown words are ignored by an
 * unpatched runtime. Returns the word count, or -1. argv is NULL-terminated. */
int runtime_launch_build_argv(uint32_t appid,int origin,const char *session,const char *return_title,
                              char storage[RUNTIME_LAUNCH_ARGS][RUNTIME_LAUNCH_ARG_SIZE],const char *argv[RUNTIME_LAUNCH_ARGS+1]);
/* Once after data grant/root setup, before stores and workers: 1 private, 0 legacy,
 * -1 migration blocked (diagnostic emitted). */
int runtime_launch_init(void);
/* Journal + LoadExec (success replaces the process), or legacy fallbacks LncUtil -> SystemService -> psfwd.
 * 0 accepted (expect to be closed), -1 refused (errno; result has codes). */
int runtime_launch_start(const RuntimeLaunchBackend *backend,const RuntimeLaunchRequest *request,RuntimeLaunchResult *result);

/* ---- our own argv ---------------------------------------------------------------- */
typedef struct {uint32_t appid;int exit_after_game;} RuntimeAppArgs;
/* "--launch steam:<appid> [--exit-after-game]" (psfwd tile). 1 launch asked,
 * 0 none, -1 malformed --launch. Other words are ignored. */
int runtime_launch_parse_app_args(int argc,char *const *argv,RuntimeAppArgs *out);
/* home: a game a Home tile started came back only to close the app (host in PPSA99587, fork 0106). */
typedef struct {int from_runtime;char session[37];int has_exit;int exit_code;int home;} RuntimeReturnArgs;
/* "from=prospero-win session=<uuid> exit=<n|unknown>" (patched runtime). 1 when from=prospero-win. */
int runtime_launch_parse_return(int argc,char *const *argv,RuntimeReturnArgs *out);

/* ---- journal ------------------------------------------------------------------------ */
enum {RUNTIME_STATE_LAUNCHING,RUNTIME_STATE_LAUNCHED,RUNTIME_STATE_FAILED,RUNTIME_STATE_ENDED};
enum {RUNTIME_OUTCOME_UNKNOWN,RUNTIME_OUTCOME_CLEAN,RUNTIME_OUTCOME_CRASH,RUNTIME_OUTCOME_NO_FRAME,
      RUNTIME_OUTCOME_CLOSE_TIMEOUT,RUNTIME_OUTCOME_START_FAILED,RUNTIME_OUTCOME_NO_LOG,RUNTIME_OUTCOME_COUNT};
typedef struct {
    char session[37];
    uint32_t appid;
    int origin,state,method,outcome;
    uint32_t codes[4];
    uint64_t started_at,ended_at;
    char profile_sha256[65];
} RuntimeJournal;
int runtime_journal_write(const RuntimeJournal *journal);
/* 0 read, 1 absent, -1 invalid/IO. */
int runtime_journal_read(const char *session,RuntimeJournal *journal);
/* Newest entry still LAUNCHING/LAUNCHED (a session that never got its
 * post-processing). 0 found, 1 none, -1 IO. */
int runtime_journal_pending(RuntimeJournal *journal);
/* Keep the RUNTIME_LAUNCH_JOURNAL_KEEP newest entries. */
int runtime_journal_prune(void);
const char *runtime_outcome_name(int outcome);

/* ---- prospero-win session logs ---------------------------------------------------------- */
typedef struct {
    int outcome;                      /* RUNTIME_OUTCOME_* */
    int found;                        /* a session-N.log matched the game and time */
    unsigned index;                   /* N */
    uint64_t frames_shown,report_time;
    unsigned faults;
    int content;                      /* the game showed a frame ("loading done") */
    uint8_t online_start_stage;       /* validated or inferred title startup stage, separate from host codes */
    uint8_t online_failure;           /* 1 + validated Steam host stage 0..13, zero absent */
    uint8_t launcher_exit;            /* Wine ended the launcher after writing its hand-off */
    char reason[24];                  /* session_end reason */
    /* Runtime .5 (docs/RUNTIME_05.md section 0), counts only; a damaged line counts as absent. */
    uint8_t ds_summary;               /* "PW_WINE64 dualsense summary ..." read */
    uint32_t ds_mask;                 /* 1 read report, 2 wrote output report, 4 motors, 8 light bar, 16 trigger effects, 32 touch, 64 motion */
    uint64_t ds_unknown;              /* unknown= of that line */
    uint8_t switch_seen;              /* "PW_WINE64 input switch count=<u>" read */
    uint64_t switch_count;
    /* Runtime .6 (docs/RUNTIME_06.md section 0): effects= of the summary; ds_effects_v6 1 = 16 digits, bit = effect code
     * (0x05 and 0x25 apart), 0 = runtime .5's 1-8 digits, bit = code & 31. */
    uint64_t ds_effects;
    uint8_t ds_effects_v6;
} RuntimeSessionReport;
/* Classify one session log text (first line PW_REPORT/1). Exposed for tests. */
int runtime_session_classify(const char *text,size_t size,uint32_t appid,uint64_t not_before,RuntimeSessionReport *out);
/* 1.4.5 (docs/DENUVO.md): 1 for exactly Wine 1290's refusal record - "REC seq=<n> t=<t> WINESERVER wine-ps5: sud: a thread
 * could not be registered (errno <1-4 digits>), the game is closed (exit code 93)", the whole line (CR stripped). A game's
 * own output (STDOUT records, text elsewhere in a line) never matches. */
static inline int runtime_sud_refusal_line(const char *line,size_t n)
{
    static const char rec[]="REC seq=",tag[]=" WINESERVER wine-ps5: sud: a thread could not be registered (errno ",
                      tail[]="), the game is closed (exit code 93)";
    size_t i,k;
    if(!line||n<sizeof(rec)-1||memcmp(line,rec,sizeof(rec)-1)) return 0;
    i=sizeof(rec)-1;k=i;while(i<n&&line[i]>='0'&&line[i]<='9')++i;
    if(i==k||n-i<3||memcmp(line+i," t=",3)) return 0;
    i+=3;k=i;while(i<n&&line[i]!=' ')++i;
    if(i==k||n-i<sizeof(tag)-1||memcmp(line+i,tag,sizeof(tag)-1)) return 0;
    i+=sizeof(tag)-1;k=i;while(i<n&&i-k<4&&line[i]>='0'&&line[i]<='9')++i;
    return i>k&&n-i==sizeof(tail)-1&&!memcmp(line+i,tail,sizeof(tail)-1);
}
/* Search logs_dir (default APP_PATH_PW_LOGS) newest first via next.txt
 * for the session of appid started at/after started_at. 0 (out->found tells), -1 IO. */
int runtime_session_find(const char *logs_dir,uint32_t appid,uint64_t started_at,RuntimeSessionReport *out);
/* After our app starts again: pending journal entry -> session log ->
 * outcome, journal marked ENDED. 0 resolved (journal filled), 1 nothing pending. */
int runtime_launch_recover(const RuntimeLaunchBackend *backend,const RuntimeReturnArgs *returned,RuntimeJournal *journal,RuntimeSessionReport *report);
#endif
