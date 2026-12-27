/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(install): Settings jobs on one worker: runtime download/repair and the app self-update with rollback | Zadania Ustawień w jednym wątku: pobieranie/naprawa runtime'u i samoaktualizacja aplikacji z wycofaniem */
#include "system_update.h"
#include "app_update.h"
#if PS5PCGL_STEAM_ONLINE
#include "steam_online_app.h"
#include "app_paths.h"
#endif
#include "app_version.h"
#include "diagnostics.h"
#include "runtime_fetch.h"
#include "runtime_prospero.h"
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define DIAG_JOB 1100       /* runtime.stage 1100+command (job started) */
#define DIAG_RESULT 1120    /* runtime.stage 1120..1127 (results, see system_update.h) */
#define DIAG_FAILED 1140    /* runtime.failed 1140+command (error = -result) */
#define STACK_BYTES (1024u*1024u)

static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static UiSysUpdate state;                 /* under lock */
static AppUpdateInfo found;               /* the update of up_state AVAILABLE (written and read by the worker only) */
static int found_valid,state_ready;       /* under lock */
static int committing;                    /* under lock: the job passed its commit point (no cancel, no detach from here) */
static int in_recovery;                   /* under lock: runtime_fetch_status may write (recovery): never detached */
static atomic_int cancel_flag,running,restart_flag,quiet;
static pthread_t thread;static int started;   /* UI thread only */
static uint32_t job;                      /* set before the thread starts */
static uint8_t job_before;                /* up_state before the job (set with job) */
static uint64_t last_forced;              /* worker: monotonic ms of the last forced check (0 none) */
static uint64_t test_clock;static unsigned stop_wait=SYSTEM_UPDATE_STOP_MS;

/* Diagnostics of this module: silent once a stop detached the worker (the logger may be closing). The check and the emit hold
 * diag_lock, which the detach takes to set quiet: no emit can start after the detach (none is in flight when it returns). */
static pthread_mutex_t diag_lock=PTHREAD_MUTEX_INITIALIZER;
static void sdiag(diag_event event,int result,int error)
{
    pthread_mutex_lock(&diag_lock);if(!atomic_load(&quiet))diag_emit(event,result,error);pthread_mutex_unlock(&diag_lock);
}
static uint64_t now_ms(void)
{
    if(test_clock)return test_clock;
    struct timespec t;if(clock_gettime(CLOCK_MONOTONIC,&t))return 0;
    return (uint64_t)t.tv_sec*1000u+(uint64_t)t.tv_nsec/1000000u;
}
/* ---- state helpers (lock held) ---- */
static void ready_locked(void)
{
    if(state_ready)return;
    const RuntimeFetchPin *p=runtime_fetch_pin();
    state.feature=UI_FEATURE_READY;
#if PS5PCGL_STEAM_ONLINE
    state.valve.enabled=1;
#endif
    if(p)snprintf(state.rt_version,sizeof(state.rt_version),"%s",p->version?p->version:"");
    runtime_fetch_needed(&state.rt_zip,&state.rt_unpacked);
    state_ready=1;
}
/* 1.4.2: the sizes shown are what a download job would fetch now (the template alone when only it is missing). */
static void needed_locked(void)
{
    runtime_fetch_needed(&state.rt_zip,&state.rt_unpacked);
    state.rt_auto_error=(uint8_t)system_update_error_class(0,runtime_fetch_auto_error(),0,0);
}
static int writes_locked(void)
{
    return state.job>=UI_SYS_CMD_VALVE_AUTO||state.job==UI_SYS_CMD_RUNTIME_AUTO||state.job==UI_SYS_CMD_RUNTIME||state.job==UI_SYS_CMD_REPAIR||state.job==UI_SYS_CMD_INSTALL||state.job==UI_SYS_CMD_ROLLBACK;
}
static void restart_locked(unsigned reason)
{
    state.restart_pending|=(uint8_t)reason;++state.restart_seq;   /* every new change asks again */
    sdiag(DIAG_RUNTIME_STAGE,DIAG_RESULT+5,state.restart_pending);
}
/* Cuts text at a UTF-8 boundary into out (capacity >= 1). */
static void copy_text(char *out,size_t capacity,const char *in)
{
    size_t n=strlen(in);
    if(n>=capacity){n=capacity-1;while(n&&((unsigned char)in[n]&0xC0u)==0x80u)--n;}
    memcpy(out,in,n);out[n]=0;
}
int system_update_error_class(int domain,int error,int fetch,int http)
{
    if(!error)return UI_SYSERR_NONE;
    if(http==403||http==429)return UI_SYSERR_LIMIT;
    if(domain==1){
        switch(error){
        case APP_UPDATE_E_NET:case APP_UPDATE_E_HTTP:return UI_SYSERR_NETWORK;
        case APP_UPDATE_E_RATE:return UI_SYSERR_LIMIT;
        case APP_UPDATE_E_SPACE:return UI_SYSERR_SPACE;
        case APP_UPDATE_E_DIGEST:return UI_SYSERR_CHECKSUM;
        case APP_UPDATE_E_CANCELLED:return UI_SYSERR_CANCELLED;
        case APP_UPDATE_E_DOWNLOAD:return fetch?system_update_error_class(0,fetch,0,0):UI_SYSERR_OTHER;
        default:return UI_SYSERR_OTHER;
        }
    }
    switch(error){
    case RELEASE_FETCH_E_NET:case RELEASE_FETCH_E_HTTP:case RELEASE_FETCH_E_REDIRECT:return UI_SYSERR_NETWORK;
    case RELEASE_FETCH_E_SPACE:return UI_SYSERR_SPACE;
    case RELEASE_FETCH_E_DIGEST:case RUNTIME_FETCH_E_MANIFEST:case RUNTIME_FETCH_E_VERIFY:return UI_SYSERR_CHECKSUM;
    case RELEASE_FETCH_E_CANCELLED:return UI_SYSERR_CANCELLED;
    case RUNTIME_FETCH_E_BUSY:return UI_SYSERR_BUSY;
    default:return UI_SYSERR_OTHER;
    }
}
static const uint8_t runtime_map[4]={UI_RTF_OK,UI_RTF_MISSING,UI_RTF_CORRUPT,UI_RTF_OTHER};
void system_update_data_access(const UiDataAccess *access)
{
    pthread_mutex_lock(&lock);
    state.data_access=*access;
    if(access->stage){state.rt_state=UI_RTF_UNAVAILABLE;state.up_state=UI_UPD_UNAVAILABLE;}
    pthread_mutex_unlock(&lock);
}
void system_update_startup(int resume_result,int runtime_state)
{
    pthread_mutex_lock(&lock);
    ready_locked();
    state.rt_state=runtime_state<0?UI_RTF_UNAVAILABLE:runtime_state<4?runtime_map[runtime_state]:UI_RTF_CORRUPT;
    needed_locked();
    if(resume_result==APP_UPDATE_RESUME_CLEANUP)sdiag(DIAG_RUNTIME_STAGE,1134,0);   /* leftovers only: retried, games go on */
    else if(resume_result<0){
        /* A real failure: the restart is offered (it runs the resume again); from the second start in a row with the same
         * failure the player may go on (the row still says so). */
        int failures=app_update_resume_failures();
        state.resume_error=(int16_t)resume_result;
        if(failures>=0&&failures<2)restart_locked(UI_RESTART_RESUME);
        else sdiag(DIAG_RUNTIME_STAGE,1135,failures);   /* repeated, or not countable (<work> unwritable): shown, not blocking */
    }
    /* Every start: the version on the disk (param.json, also older; 0.0.0 is a version) against this program's. Games wait for
     * the restart only when this start's resume finished or undid a swap; any other mismatch (a deploy from a computer, an
     * interrupted copy without our journal) is shown with an optional restart, never blocking. */
    uint32_t running_version=0,folder=0;
    if(!app_update_folder_read(&folder)&&!app_update_parse_version(PS5PCGL_VERSION,&running_version)&&folder!=running_version){
        char v[16];app_update_format_version(folder,v);copy_text(state.up_installed,sizeof(state.up_installed),v);
        if(resume_result==APP_UPDATE_RESUME_COMPLETED||resume_result==APP_UPDATE_RESUME_ROLLED_BACK){
            state.up_state=folder>running_version?UI_UPD_INSTALLED:UI_UPD_ROLLED_BACK;restart_locked(UI_RESTART_APP);
        }else{state.version_mismatch=1;sdiag(DIAG_RUNTIME_STAGE,1136,0);}
    }
    pthread_mutex_unlock(&lock);
}

/* O11 (1.4.5 review): the Wine base layer job only for the pinned template that runtime_fetch has just checked, with that
 * pin's version and template.json digest (runtime_base_background_start refuses another active version or template). */
static void base_queue(int template_ok)
{
    const RuntimeFetchPin *p=runtime_fetch_pin();
    if(template_ok&&p&&p->version&&p->template_manifest_sha256&&p->template_manifest_sha256[0])
        (void)runtime_base_background_start(NULL,p->version,p->template_manifest_sha256);
}
void system_update_base_start(int runtime_state,int template_state)
{
    base_queue(runtime_state>=0&&template_state==RUNTIME_FETCH_STATE_OK);
}
/* ---- worker parts ---- */
static void runtime_status(int queue)
{
    RuntimeFetchStatus s;memset(&s,0,sizeof(s));   /* in_recovery was set when the job was created */
    int rc=runtime_fetch_status(queue?RUNTIME_FETCH_STARTUP:RUNTIME_FETCH_QUICK,&s);
    /* 1.4.5 review: still in_recovery (never detached) until the base job is queued, so a stop can never miss it */
    if(queue) base_queue(rc>=0&&s.template_state==RUNTIME_FETCH_STATE_OK);
    pthread_mutex_lock(&lock);
    in_recovery=0;state.rt_state=rc<0?UI_RTF_UNAVAILABLE:rc<4?runtime_map[rc]:UI_RTF_CORRUPT;needed_locked();
    pthread_mutex_unlock(&lock);
}
/* The commit point of the runtime (STAGE_COMMIT) and of the app swap (STAGE_SWAP): under the lock that accepts a cancel - a
 * cancel accepted before leaves its flag set (the job reads it right after this and stops), else no cancel is accepted any
 * more and a stop waits for the job. */
static void commit_point(void)
{
    pthread_mutex_lock(&lock);if(!state.cancelling)committing=1;pthread_mutex_unlock(&lock);
}
static void rt_stage(void *ctx,int stage)
{
    (void)ctx;
    if(stage==RUNTIME_FETCH_STAGE_COMMIT)commit_point();
    pthread_mutex_lock(&lock);state.rt_stage=(uint8_t)stage;state.rt_part=0;state.rt_done=state.rt_total=0;pthread_mutex_unlock(&lock);
}
static void rt_part(void *ctx,int part)
{
    (void)ctx;pthread_mutex_lock(&lock);state.rt_part=(uint8_t)part;pthread_mutex_unlock(&lock);
}
static void rt_progress(void *ctx,uint64_t done,uint64_t total)
{
    (void)ctx;pthread_mutex_lock(&lock);state.rt_done=done;state.rt_total=total;pthread_mutex_unlock(&lock);
}
static void runtime_job(unsigned flags)
{
    RuntimeFetchJob j={.flags=flags,.cancel=&cancel_flag,.progress=rt_progress,.stage=rt_stage,.ctx=NULL,.part=rt_part};
    RuntimeFetchReport r;memset(&r,0,sizeof(r));
    runtime_base_background_wait();   /* O11: never reads a template this job may replace (it resumes below, from the new one) */
    int rc=runtime_fetch_run(&j,&r);
    pthread_mutex_lock(&lock);
    /* Installed or repaired: used from the next start only (the runtime is selected once, before any worker exists). A check
     * that found nothing to do changed no file: no restart. A failure after the commit point: its recovery runs at start. */
    /* The template alone (1.4.2) is read by every launch from its folder: no restart for it. */
    if(!rc){state.rt_state=UI_RTF_OK;state.rt_error=0;state.rt_error_class=0;if(r.downloaded&&r.parts!=RUNTIME_FETCH_PART_TEMPLATE)restart_locked(UI_RESTART_RUNTIME);}
    else if(rc==RELEASE_FETCH_E_CANCELLED){state.rt_state=UI_RTF_CANCELLED;state.rt_error=(int16_t)rc;state.rt_error_class=UI_SYSERR_CANCELLED;++state.cancelled_seq;}
    else{
        state.rt_state=UI_RTF_FAILED;state.rt_error=(int16_t)rc;state.rt_error_class=(uint8_t)system_update_error_class(0,rc,0,r.http_status);
        if(committing)restart_locked(UI_RESTART_RUNTIME);
    }
    /* 1.4.3 review: the end apart from rt_state (a start-up / state check that follows rewrites rt_state, never this) */
    state.rt_end_state=state.rt_state;state.rt_end_class=state.rt_error_class;state.rt_end_error=state.rt_error;
    state.rt_end_recover=(uint8_t)(rc&&rc!=RELEASE_FETCH_E_CANCELLED&&committing);++state.rt_end_seq;
    state.rt_stage=(uint8_t)r.stage;state.rt_part=0;state.rt_done=state.rt_total=0;needed_locked();
    pthread_mutex_unlock(&lock);
    /* O11: a checked template (or a repaired runtime of the version in use) is ready for the base layer now; a new runtime
     * version waits for the restart (main.c starts the job right after the runtime selection). */
    base_queue(!rc);
}
static void prev_read(void)
{
    char v[16]="";
    if(app_update_prev_version(v))v[0]=0;
    pthread_mutex_lock(&lock);copy_text(state.up_prev,sizeof(state.up_prev),v);pthread_mutex_unlock(&lock);
}
/* Failure of an app job: codes into the state and diagnostics (stage, http, errno; never names or paths). Past the commit
 * point the app folder may be half swapped: games wait for the restart, whose start-up resume finishes or undoes it. */
static void app_failed(int command,int rc,int failed_state)
{
    AppUpdateStatus s;memset(&s,0,sizeof(s));app_update_last_status(&s);
    sdiag(DIAG_RUNTIME_FAILED,DIAG_FAILED+command,-rc);
    if(s.http)sdiag(DIAG_RUNTIME_FAILED,1150,s.http);
    if(s.error)sdiag(DIAG_RUNTIME_FAILED,1151,s.error);
    pthread_mutex_lock(&lock);
    state.up_state=(uint8_t)failed_state;state.up_error=(int16_t)rc;state.up_http=(uint16_t)(s.http>0&&s.http<65536?s.http:0);
    state.up_stage=(uint8_t)s.stage;state.up_error_class=(uint8_t)system_update_error_class(1,rc,s.fetch,s.http);
    state.up_done=state.up_total=0;
    if(committing){state.resume_error=(int16_t)rc;restart_locked(UI_RESTART_RESUME);}
    pthread_mutex_unlock(&lock);
}
static void app_check(int command,int channel,int force)
{
    /* One cooldown for every check: a forced one sooner than SYSTEM_UPDATE_RECHECK_MS after the last forced one is a plain one
     * (app_update answers it from its cache; after a network failure or 403/429 from its own persisted cooldown). */
    uint64_t now=now_ms();
    if(force&&last_forced&&now-last_forced<SYSTEM_UPDATE_RECHECK_MS)force=0;
    if(force||!last_forced)last_forced=now?now:1;
    AppUpdateInfo local;memset(&local,0,sizeof(local));
    int rc=app_update_check(channel,force,&local);
    if(rc==APP_UPDATE_E_ROOT){   /* no /data root (legacy start): no request was made; unavailable, like the runtime */
        pthread_mutex_lock(&lock);found_valid=0;state.up_state=UI_UPD_UNAVAILABLE;state.up_version[0]=state.up_sha256[0]=0;state.up_error=0;
        state.up_error_class=0;pthread_mutex_unlock(&lock);return;
    }
    if(rc<0){pthread_mutex_lock(&lock);found_valid=0;state.up_version[0]=state.up_sha256[0]=0;pthread_mutex_unlock(&lock);app_failed(command,rc,UI_UPD_FAILED);return;}
    sdiag(DIAG_RUNTIME_STAGE,DIAG_RESULT+(rc?1:0),local.prerelease);
    pthread_mutex_lock(&lock);
    state.up_error=0;state.up_error_class=0;state.up_http=0;
    copy_text(state.up_current,sizeof(state.up_current),local.current);
    if(rc==0){
        found=local;found_valid=1;
        state.up_state=UI_UPD_AVAILABLE;
        copy_text(state.up_version,sizeof(state.up_version),local.version);copy_text(state.up_sha256,sizeof(state.up_sha256),local.sha256);
        copy_text(state.notes,sizeof(state.notes),local.notes);
        ++state.up_found_seq;
    }else{found_valid=0;state.up_state=UI_UPD_CURRENT;state.up_version[0]=state.up_sha256[0]=0;state.notes[0]=0;}
    pthread_mutex_unlock(&lock);
}
static void up_progress(void *ctx,int stage,uint64_t done,uint64_t total)
{
    (void)ctx;
    if(stage==APP_UPDATE_STAGE_SWAP)commit_point();
    pthread_mutex_lock(&lock);state.up_stage=(uint8_t)stage;state.up_done=done;state.up_total=total;pthread_mutex_unlock(&lock);
}
static void app_install(void)
{
    /* found is stable: only this worker writes it and no check runs at the same time. */
    char version[16];copy_text(version,sizeof(version),found.version);
    int rc=app_update_install(&found,&cancel_flag,up_progress,NULL);
    if(rc==APP_UPDATE_E_CANCELLED){   /* still offered; the job's end is the only "cancelled" notice */
        sdiag(DIAG_RUNTIME_FAILED,DIAG_FAILED+UI_SYS_CMD_INSTALL,-rc);
        pthread_mutex_lock(&lock);state.up_state=UI_UPD_AVAILABLE;state.up_done=state.up_total=0;++state.cancelled_seq;pthread_mutex_unlock(&lock);return;
    }
    if(rc){app_failed(UI_SYS_CMD_INSTALL,rc,UI_UPD_JOB_FAILED);return;}
    sdiag(DIAG_RUNTIME_STAGE,DIAG_RESULT+2,0);
    prev_read();
    pthread_mutex_lock(&lock);
    found_valid=0;state.up_state=UI_UPD_INSTALLED;state.up_version[0]=state.up_sha256[0]=0;copy_text(state.up_installed,sizeof(state.up_installed),version);
    state.up_done=state.up_total=0;restart_locked(UI_RESTART_APP);
    pthread_mutex_unlock(&lock);
}
static void app_rollback(uint8_t before)
{
    char target[16];
    pthread_mutex_lock(&lock);copy_text(target,sizeof(target),state.up_prev);pthread_mutex_unlock(&lock);
    int rc=app_update_rollback(&cancel_flag,up_progress,NULL);
    if(rc==APP_UPDATE_E_CANCELLED){   /* nothing changed: the state before it, one "cancelled" notice */
        sdiag(DIAG_RUNTIME_FAILED,DIAG_FAILED+UI_SYS_CMD_ROLLBACK,-rc);
        pthread_mutex_lock(&lock);state.up_state=before;state.up_done=state.up_total=0;++state.cancelled_seq;pthread_mutex_unlock(&lock);return;
    }
    if(rc){app_failed(UI_SYS_CMD_ROLLBACK,rc,UI_UPD_JOB_FAILED);prev_read();return;}
    sdiag(DIAG_RUNTIME_STAGE,DIAG_RESULT+3,0);
    prev_read();
    pthread_mutex_lock(&lock);
    found_valid=0;state.up_state=UI_UPD_ROLLED_BACK;state.up_version[0]=state.up_sha256[0]=0;state.notes[0]=0;
    copy_text(state.up_installed,sizeof(state.up_installed),target);
    state.up_done=state.up_total=0;restart_locked(UI_RESTART_APP);
    pthread_mutex_unlock(&lock);
}
#if PS5PCGL_STEAM_ONLINE
static SoOffer valve_offer;
static uint64_t valve_manual;
static void valve_progress(void *ctx,uint64_t done,uint64_t total)
{
    (void)ctx;
    pthread_mutex_lock(&lock);state.valve.done=done;state.valve.size=total;pthread_mutex_unlock(&lock);
}
static void valve_job(int cmd)
{
    char root[1024],base[1024],hosts[1100];
    int rc=online_parent(root,sizeof(root),cmd!=UI_SYS_CMD_VALVE_AUTO&&cmd!=UI_SYS_CMD_VALVE_LOCAL);
    SoOffer o=valve_offer;unsigned notice=0;
    int silent=cmd==UI_SYS_CMD_VALVE_AUTO||cmd==UI_SYS_CMD_VALVE_LOCAL;
    if(rc)o=(SoOffer){0};
    else if(cmd==UI_SYS_CMD_VALVE_INSTALL){
        SoClient client;
        if(app_paths_app0(base,sizeof(base))||snprintf(hosts,sizeof(hosts),"%s/steam-online",base)>=(int)sizeof(hosts))rc=SO_IO;
        else{
            o.exclusive=game_online_exclusive;
            rc=so_client_apply(root,hosts,&o,&cancel_flag,valve_progress,NULL,commit_point,&client);
            o.exclusive=NULL;
        }
        o.incompatible=o.load_failed=o.restored=0;
        o.available=0;valve_manual=0;
        if(!rc){strcpy(o.installed,client.version);notice=UI_NOTICE_VALVE_DONE;}
        else if(rc==SO_FALLBACK)rc=so_client_query(root,SO_QUERY_FALLBACK,&o,&cancel_flag);
        else if(rc==SO_PACKAGE_GONE&&o.repair)rc=so_client_query(root,SO_QUERY_MANUAL,&o,&cancel_flag);
    }else{
        int action=cmd==UI_SYS_CMD_VALVE_AUTO?SO_QUERY_START:cmd==UI_SYS_CMD_VALVE_LOCAL?SO_QUERY_LOCAL:
                   cmd==UI_SYS_CMD_VALVE_CHECK?SO_QUERY_MANUAL:cmd==UI_SYS_CMD_VALVE_TOGGLE?SO_TOGGLE:
                   cmd==UI_SYS_CMD_VALVE_FALLBACK?SO_QUERY_FALLBACK:SO_SKIP;
        uint64_t now=now_ms();
        if(action!=SO_QUERY_MANUAL||!valve_manual||now-valve_manual>=SYSTEM_UPDATE_RECHECK_MS){
            rc=so_client_query(root,action,&o,&cancel_flag);
            valve_manual=action==SO_QUERY_MANUAL&&!rc?now:0;
        }else if(!o.available){
            /* The manifest can be cached. A previous healthy result cannot
             * certify that the files are still intact on a manual check. */
            rc=so_client_query(root,SO_QUERY_FALLBACK,&o,&cancel_flag);
        }
        if(!rc&&action==SO_QUERY_MANUAL&&!o.available)notice=UI_NOTICE_VALVE_CURRENT;
    }
    if(!rc&&o.load_failed)notice=UI_NOTICE_VALVE_LOAD_FAILED;
    if(!rc&&o.restored)notice=UI_NOTICE_VALVE_RESTORED;
    if(!rc&&o.incompatible)notice=UI_NOTICE_VALVE_INCOMPATIBLE;
    if(rc&&!silent)notice=rc==SO_UNSUPPORTED?UI_NOTICE_VALVE_UNSUPPORTED:
        rc==SO_CANCEL?UI_NOTICE_CANCELLED:rc==SO_CONFLICT?UI_NOTICE_BUSY:UI_NOTICE_VALVE_FAILED;
    valve_offer=o;
    pthread_mutex_lock(&lock);
    UiValveUpdate *v=&state.valve;
    v->off=o.off;v->available=!rc&&o.available;v->fallback=o.fallback;v->untested=o.untested;v->repair=o.repair;v->failed_before=o.failed_before;
    copy_text(v->installed,sizeof(v->installed),o.installed);
    copy_text(v->version,sizeof(v->version),o.package.version);
    v->size=o.package.size;v->done=0;
    if(v->available)v->seq=v->seq%0xffffffu+1;
    if(notice){v->notice=notice;v->end_seq++;}
    pthread_mutex_unlock(&lock);
}
#endif
static void *worker(void *arg)
{
    (void)arg;
    int command=(int)(job&0xffu),channel=(int)(job>>8&0xffu);
#if PS5PCGL_STEAM_ONLINE
    if(command>=UI_SYS_CMD_VALVE_AUTO)valve_job(command);
#endif
    if(command<UI_SYS_CMD_VALVE_AUTO)sdiag(DIAG_RUNTIME_STAGE,DIAG_JOB+command,channel);
    switch(command){
    /* O11: the Wine base layer of the active runtime is prepared in the background after the start-up check (a new runtime is
     * selected only by a restart) and after every runtime/template job that ended well; it never holds this job (no "busy"). */
    case UI_SYS_CMD_STARTUP:runtime_status(1);prev_read();app_check(command,channel,0);break;
    case UI_SYS_CMD_CHECK:prev_read();app_check(command,channel,1);break;
    case UI_SYS_CMD_RUNTIME_STATUS:runtime_status(0);break;
    case UI_SYS_CMD_RUNTIME_AUTO:runtime_job(RUNTIME_FETCH_AUTO);break;
    case UI_SYS_CMD_RUNTIME:runtime_job(0);break;
    case UI_SYS_CMD_REPAIR:runtime_job(RUNTIME_FETCH_REPAIR);break;
    case UI_SYS_CMD_INSTALL:app_install();break;
    case UI_SYS_CMD_ROLLBACK:app_rollback(job_before);break;
    default:break;
    }
    pthread_mutex_lock(&lock);state.busy=0;state.cancelling=0;state.job=0;committing=0;in_recovery=0;pthread_mutex_unlock(&lock);
    atomic_store(&running,0);
    return NULL;
}

/* ---- UI thread ---- */
/* Starts command on the worker (lock not held, nothing running). 0 or -1 errno. */
static int start(uint32_t value,int command)
{
    if(started){pthread_join(thread,NULL);started=0;}
    pthread_mutex_lock(&lock);
    ready_locked();
    UiSysUpdate before=state;
    if(command==UI_SYS_CMD_ROLLBACK&&!state.up_prev[0]){pthread_mutex_unlock(&lock);errno=ENOENT;return -1;}
    if(command==UI_SYS_CMD_RUNTIME_AUTO&&(state.rt_end_seq||state.restart_pending||state.rt_auto_error||
       (state.rt_state!=UI_RTF_MISSING&&state.rt_state!=UI_RTF_CORRUPT))){pthread_mutex_unlock(&lock);errno=EPERM;return -1;}
    if(command==UI_SYS_CMD_VALVE_INSTALL||command==UI_SYS_CMD_VALVE_SKIP){
        if(!state.valve.available||state.valve.seq!=(value>>8)||state.restart_pending||
           (command==UI_SYS_CMD_VALVE_SKIP&&(state.valve.fallback||state.valve.repair))){
            pthread_mutex_unlock(&lock);errno=ESTALE;return -1;
        }
        state.valve.available=0;state.valve.done=0;
    }
    job_before=state.up_state;
    switch(command){
    case UI_SYS_CMD_STARTUP:state.rt_state=UI_RTF_CHECKING;state.up_state=UI_UPD_CHECKING;break;
    case UI_SYS_CMD_CHECK:state.up_state=UI_UPD_CHECKING;break;
    case UI_SYS_CMD_RUNTIME_STATUS:state.rt_state=UI_RTF_CHECKING;break;
    case UI_SYS_CMD_RUNTIME_AUTO:case UI_SYS_CMD_RUNTIME:case UI_SYS_CMD_REPAIR:state.rt_state=UI_RTF_RUNNING;state.rt_stage=RUNTIME_FETCH_STAGE_CHECK;state.rt_part=0;state.rt_done=state.rt_total=0;
        state.rt_error=0;state.rt_error_class=0;break;
    case UI_SYS_CMD_INSTALL:state.up_state=UI_UPD_INSTALLING;state.up_stage=APP_UPDATE_STAGE_DOWNLOAD;state.up_done=state.up_total=0;break;
    case UI_SYS_CMD_ROLLBACK:state.up_state=UI_UPD_ROLLING_BACK;state.up_stage=APP_UPDATE_STAGE_ROLLBACK;state.up_done=state.up_total=0;break;
    default:break;
    }
    state.busy=1;state.cancelling=0;state.job=(uint8_t)command;committing=0;
    in_recovery=command==UI_SYS_CMD_STARTUP||command==UI_SYS_CMD_RUNTIME_STATUS;   /* before the worker exists: never detached */
    pthread_mutex_unlock(&lock);
    job=value;atomic_store(&cancel_flag,0);atomic_store(&running,1);
    pthread_attr_t attr;
    int rc=pthread_attr_init(&attr);
    if(!rc){rc=pthread_attr_setstacksize(&attr,STACK_BYTES);if(!rc)rc=pthread_create(&thread,&attr,worker,NULL);pthread_attr_destroy(&attr);}
    if(rc){
        atomic_store(&running,0);
        pthread_mutex_lock(&lock);state=before;pthread_mutex_unlock(&lock);
        errno=EAGAIN;return -1;
    }
    started=1;
    return 0;
}
int system_update_command(uint32_t value)
{
    int command=(int)(value&0xffu),channel=(int)(value>>8&0xffu);
    if(command<UI_SYS_CMD_STARTUP||command>=UI_SYS_CMD_COUNT||command==UI_SYS_CMD_INSTALL||
       (command<UI_SYS_CMD_VALVE_AUTO?(channel>APP_UPDATE_CHANNEL_TEST||(value>>16)):
        (command<UI_SYS_CMD_VALVE_INSTALL&&(value>>8)))){errno=EINVAL;return -1;}
#if !PS5PCGL_STEAM_ONLINE
    if(command>=UI_SYS_CMD_VALVE_AUTO){errno=ENOSYS;return -1;}
#endif
    if(atomic_load(&restart_flag)){errno=EBUSY;return -1;}   /* the teardown comes next: nothing new starts */
    if(command==UI_SYS_CMD_CANCEL){
        /* Checked and asked under the lock of the commit point: the job cannot pass its commit between the check and the flag. */
        pthread_mutex_lock(&lock);
        int ok=state.busy&&!state.cancelling&&writes_locked()&&!committing,error=!state.busy?ENOENT:EPERM;
        if(ok){state.cancelling=1;atomic_store(&cancel_flag,1);}
        pthread_mutex_unlock(&lock);
        if(!ok){errno=error;return -1;}
        return 0;
    }
    if(atomic_load(&running)){errno=EBUSY;return -1;}
    if(command==UI_SYS_CMD_RESTART){
        /* Only marked: the frame loop ends, the normal teardown stops every worker, then main.c calls app_update_restart. */
        sdiag(DIAG_RUNTIME_STAGE,DIAG_JOB+command,0);
        atomic_store(&restart_flag,1);
        pthread_mutex_lock(&lock);state.restart_requested=1;pthread_mutex_unlock(&lock);
        return 0;
    }
    return start(value,command);
}
int system_update_install(const char *version,const char *sha256)
{
    if(!version||!sha256||!version[0]||strlen(sha256)!=64){errno=EINVAL;return -1;}
    if(atomic_load(&restart_flag)||atomic_load(&running)){errno=EBUSY;return -1;}
    pthread_mutex_lock(&lock);
    int have=found_valid&&state.up_state==UI_UPD_AVAILABLE,same=have&&!strcmp(version,state.up_version)&&!strcmp(sha256,state.up_sha256);
    pthread_mutex_unlock(&lock);
    if(!have){errno=ENOENT;return -1;}
    if(!same){errno=ESTALE;return -1;}   /* not what the question showed: asked again */
    return start(UI_SYS_CMD_INSTALL,UI_SYS_CMD_INSTALL);
}
void system_update_status(UiSysUpdate *out)
{
    if(!out)return;
    pthread_mutex_lock(&lock);ready_locked();*out=state;
    out->can_cancel=(uint8_t)(state.busy&&!state.cancelling&&writes_locked()&&!committing);
    pthread_mutex_unlock(&lock);
}
int system_update_restart_requested(void){return atomic_load(&restart_flag)!=0;}
int system_update_exit(void)
{
    /* 1.4.3 review: Exit accepted - the job learns it now, before the bridge and the other workers are torn down (that takes a
     * while: a job left running could pass its commit meanwhile). Under the lock of the commit point, like a cancel. */
    pthread_mutex_lock(&lock);
    int busy=state.busy&&writes_locked(),rc=!busy?0:committing?-1:1;
    if(rc>0&&!state.cancelling){state.cancelling=1;atomic_store(&cancel_flag,1);}
    pthread_mutex_unlock(&lock);
    if(rc)sdiag(DIAG_RUNTIME_STAGE,DIAG_RESULT+7,rc);
    runtime_base_background_cancel();   /* O11: the base layer resumes at the next start */
    return rc;
}
void system_update_stop(void)
{
    if(!started){runtime_base_background_stop();return;}
    /* A job before its commit is cancelled (under the lock of the commit point, so it cannot commit afterwards). */
    pthread_mutex_lock(&lock);if(!committing){state.cancelling=1;atomic_store(&cancel_flag,1);}pthread_mutex_unlock(&lock);
    /* Waited for: every job that writes (it stops at once before its commit, finishes after it) and the runtime recovery; only a
     * check (no cancel flag: a slow API answer) is left after stop_wait - detached, silent from then on. */
    for(unsigned waited=0;atomic_load(&running);waited+=10){
        if(waited>=stop_wait){
            pthread_mutex_lock(&lock);
            int detach=!writes_locked()&&!in_recovery&&!committing;
            pthread_mutex_unlock(&lock);
            if(detach){
                app_update_detached();   /* the check persists nothing any more (check.next) */
                pthread_mutex_lock(&diag_lock);diag_emit(DIAG_RUNTIME_STAGE,DIAG_RESULT+6,0);atomic_store(&quiet,1);pthread_mutex_unlock(&diag_lock);
                pthread_detach(thread);started=0;runtime_base_background_stop();return;   /* the check is past its base start */
            }
        }
        struct timespec t={0,10*1000*1000};nanosleep(&t,NULL);
    }
    pthread_join(thread,NULL);started=0;
    runtime_base_background_stop();   /* O11: after the worker (it may start the job): cancelled after its current file, joined */
}
#ifdef SYSTEM_UPDATE_TEST
void system_update_reset_for_test(void)
{
    if(started){atomic_store(&cancel_flag,1);pthread_join(thread,NULL);started=0;}
    pthread_mutex_lock(&lock);memset(&state,0,sizeof(state));memset(&found,0,sizeof(found));found_valid=state_ready=committing=in_recovery=0;pthread_mutex_unlock(&lock);
#if PS5PCGL_STEAM_ONLINE
    valve_manual=0;valve_offer=(SoOffer){0};
#endif
    atomic_store(&cancel_flag,0);atomic_store(&running,0);atomic_store(&restart_flag,0);atomic_store(&quiet,0);last_forced=0;
}
void system_update_set_clock_for_test(uint64_t ms){test_clock=ms;}
void system_update_set_stop_wait_for_test(unsigned ms){stop_wait=ms;}
#endif
