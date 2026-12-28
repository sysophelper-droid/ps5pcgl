/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(steam): Steam presence payload logic and its app-side start and stop | Logika payloadu obecności Steam i jego start i zatrzymanie po stronie aplikacji */
/* Steam presence payload logic and its app-side start/stop (docs/PLAYTIME.md section 2). No network code here: the
 * payload (console/presence_payload.c) binds SteamPresenceOps to steam_native, the app binds the send to elfldr. */
#include "steam_presence.h"
#if PS5PCGL_NATIVE_APP || defined(STEAM_PRESENCE_BIND_TEST)
#include "steam_native.h"
#endif
#include "game_id.h"
#include "app_paths.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum {PATH_MAX_LEN=1024};
static const unsigned char MAGIC[8]={'P','S','P','R','E','S','1',0};
static void put32(unsigned char *p,uint32_t v){for(int i=0;i<4;++i)p[i]=(unsigned char)(v>>(8*i));}
static void put64(unsigned char *p,uint64_t v){for(int i=0;i<8;++i)p[i]=(unsigned char)(v>>(8*i));}
static uint32_t get32(const unsigned char *p){uint32_t v=0;for(int i=3;i>=0;--i)v=v<<8|p[i];return v;}
static uint64_t get64(const unsigned char *p){uint64_t v=0;for(int i=7;i>=0;--i)v=v<<8|p[i];return v;}
static int path_of(char *out,const char *root,const char *name){
    if(!root||root[0]!='/'){errno=EINVAL;return -1;}
    int n=snprintf(out,PATH_MAX_LEN,"%s/%s",root,name);if(n<0||n>=PATH_MAX_LEN){errno=ENAMETOOLONG;return -1;}return 0;
}
/* Write a whole small file (0600) through a temporary name and rename: readers never see a partial record. */
static int write_file(const char *root,const char *name,const void *data,size_t size){
    char path[PATH_MAX_LEN],tmp[PATH_MAX_LEN+8];if(path_of(path,root,name))return -1;snprintf(tmp,sizeof(tmp),"%s.tmp",path);
    if(unlink(tmp)&&errno!=ENOENT)return -1;
    int fd=open(tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);if(fd<0)return -1;
    ssize_t got=size?write(fd,data,size):0;int error=got==(ssize_t)size?0:(got<0?errno:EIO);
    if(close(fd)&&!error)error=errno;if(!error&&rename(tmp,path))error=errno;
    if(error){(void)unlink(tmp);errno=error;return -1;}return 0;
}
static void remove_file(const char *root,const char *name){char path[PATH_MAX_LEN];if(!path_of(path,root,name))(void)unlink(path);}
static int exists(const char *root,const char *name,struct stat *st){
    char path[PATH_MAX_LEN];struct stat local;if(path_of(path,root,name))return 0;return !lstat(path,st?st:&local)&&S_ISREG((st?st:&local)->st_mode);
}

/* ---- request ------------------------------------------------------------------------------------------------- */
void steam_presence_request_encode(const SteamPresenceRequest *r,unsigned char out[STEAM_PRESENCE_REQUEST_SIZE]){
    memset(out,0,STEAM_PRESENCE_REQUEST_SIZE);memcpy(out,MAGIC,8);put32(out+8,r->appid);put64(out+16,r->created);put64(out+24,r->started_at);
}
int steam_presence_request_decode(const unsigned char *in,size_t size,uint64_t now,SteamPresenceRequest *r){
    if(!in||!r||size!=STEAM_PRESENCE_REQUEST_SIZE||memcmp(in,MAGIC,8)||get32(in+12))return -1;
    SteamPresenceRequest v={get32(in+8),get64(in+16),get64(in+24)};
    if(!game_id_steam_appid(v.appid)||!v.created||v.created+STEAM_PRESENCE_REQUEST_AGE_S<now||v.created>now+60||!v.started_at||
       v.started_at+STEAM_PRESENCE_REQUEST_AGE_S<v.created||v.started_at>v.created+60)return -1;
    *r=v;return 0;
}
int steam_presence_request_take(const char *root,uint64_t now,SteamPresenceRequest *r){
    char path[PATH_MAX_LEN];if(!r||path_of(path,root,"presence.req"))return -1;
    int fd=open(path,O_RDONLY|O_NOFOLLOW);if(fd<0)return errno==ENOENT?1:-1;
    /* An open descriptor survives unlink, including if the reader dies mid-read. */
    if(unlink(path)){close(fd);return -1;}
    unsigned char data[STEAM_PRESENCE_REQUEST_SIZE+9];ssize_t got=read(fd,data,sizeof(data));close(fd);
#if PS5PCGL_NATIVE_APP || defined(STEAM_PRESENCE_BIND_TEST)
    /* Family-only v2 envelope. The payload consumes the binding before logon.
     * Old readers reject the length instead of reporting the game as personal. */
    if(got==STEAM_PRESENCE_REQUEST_SIZE+8&&data[6]=='2'){
        data[6]='1';uint32_t player=get32(data+32),owner=get32(data+36);
        if(!player||!owner||player==owner||steam_presence_request_decode(data,32,now,r))return -1;
        steam_native_presence_bind(r->appid,player,owner);memset(data,0,sizeof(data));return 0;
    }
#endif
    return got>0&&!steam_presence_request_decode(data,(size_t)got,now,r)?0:-1;
}

/* ---- session-log watch ------------------------------------------------------------------------------------- */
static const char *field(const char *line,size_t n,const char *key,size_t *length){
    size_t k=strlen(key);
    for(size_t i=0;i+k<=n;++i) if((i==0||line[i-1]==' ')&&!memcmp(line+i,key,k)){size_t e=i+k;while(e<n&&line[e]!=' '&&line[e]!='\r')++e;*length=e-i-k;return line+i+k;}
    return NULL;
}
static int contains(const char *text,size_t n,const char *word){size_t k=strlen(word);for(size_t i=0;i+k<=n;++i)if(!memcmp(text+i,word,k))return 1;return 0;}
/* Identity line of one session log: 1 and *time when it is PW_REPORT/1 of appid; 0 otherwise. */
static int head_of(const SteamPresenceWatch *w,unsigned index,uint64_t *time,int *fd_out){
    char path[sizeof(w->dir)+32],head[STEAM_PRESENCE_LOG_HEAD],stem[GAME_ID_STEM_MAX];
    if(snprintf(path,sizeof(path),"%s/session-%u.log",w->dir,index)>=(int)sizeof(path)||game_id_stem(w->appid,stem,sizeof(stem))<0)return 0;
    int fd=open(path,O_RDONLY|O_NOFOLLOW);if(fd<0)return 0;
    ssize_t got=read(fd,head,sizeof(head));size_t n=0;
    if(got>0)while(n<(size_t)got&&head[n]!='\n')++n;
    const char *v;size_t k;uint64_t when=0;int ok=got>12&&n<(size_t)got&&!memcmp(head,"PW_REPORT/1 ",12)&&(v=field(head,n,"profile=",&k))&&k==strlen(stem)&&!memcmp(v,stem,k)&&
        (v=field(head,n,"time=",&k))&&k&&k<=19;
    if(ok)for(size_t i=0;i<k;++i){if(v[i]<'0'||v[i]>'9'){ok=0;break;}when=when*10+(uint64_t)(v[i]-'0');}
    if(ok&&fd_out){*fd_out=fd;}else close(fd);
    if(ok)*time=when;return ok;
}
/* The presence payload is a separate process. Preparation has already made the
 * prefix, and app_paths_prefix_safe disallows a legacy launch with a private one. */
#ifndef STEAM_PRESENCE_PRIVATE_ROOT
#define STEAM_PRESENCE_PRIVATE_ROOT APP_PATHS_DATA_ROOT "/prospero"
#endif
int steam_presence_watch_init(SteamPresenceWatch *w,const char *logs_dir,uint32_t appid,uint64_t started_at){
    if(!w||!logs_dir||!game_id_steam_appid(appid)){errno=EINVAL;return -1;}
    if(!strcmp(logs_dir,STEAM_PRESENCE_LOGS_DIR)){
        char prefix[PATH_MAX_LEN];struct stat st;
        if(snprintf(prefix,sizeof(prefix),STEAM_PRESENCE_PRIVATE_ROOT "/prefixes/steam-%u",appid)<(int)sizeof(prefix)&&
           !lstat(prefix,&st)&&S_ISDIR(st.st_mode))logs_dir=STEAM_PRESENCE_PRIVATE_ROOT "/logs";
    }
    if(strlen(logs_dir)>=sizeof(w->dir)){errno=ENAMETOOLONG;return -1;}
    memset(w,0,sizeof(*w));strcpy(w->dir,logs_dir);w->appid=appid;w->started_at=started_at;return 0;
}
int steam_presence_watch(SteamPresenceWatch *w){
    if(!w)return PRESENCE_GAME_ENDED;
    if(!w->found){
        /* The session of this launch: same game, written at most 5 s before the launch and within START_WAIT_S of it. */
        uint64_t best=0;int which=-1;
        for(unsigned i=0;i<8;++i){uint64_t t;if(head_of(w,i,&t,NULL)&&t+5>=w->started_at&&t<=w->started_at+STEAM_PRESENCE_START_WAIT_S&&(which<0||t>best)){best=t;which=(int)i;}}
        if(which<0)return PRESENCE_GAME_WAITING;
        w->found=1;w->index=(unsigned)which;w->report_time=best;
    }
    uint64_t t=0;int fd=-1;
    if(!head_of(w,w->index,&t,&fd)||t!=w->report_time){if(fd>=0)close(fd);return PRESENCE_GAME_ENDED;}   /* slot reused or removed */
    struct stat st;char tail[STEAM_PRESENCE_LOG_TAIL];int ended=0;
    if(!fstat(fd,&st)&&st.st_size>0){
        off_t from=st.st_size>(off_t)sizeof(tail)?st.st_size-(off_t)sizeof(tail):0;
        if(lseek(fd,from,SEEK_SET)==from){ssize_t got=read(fd,tail,sizeof(tail));
            if(got>0)ended=contains(tail,(size_t)got,"PW_WINE64 session_end reason=")||contains(tail,(size_t)got,"PW_WINE64 exit ")||contains(tail,(size_t)got,"PW_WINE64 done status=");}
    }
    close(fd);return ended?PRESENCE_GAME_ENDED:PRESENCE_GAME_RUNNING;
}

/* ---- run loop -------------------------------------------------------------------------------------------- */
int steam_presence_run(const SteamPresenceOps *o,uint32_t appid,SteamPresenceResult *result){
    SteamPresenceResult local;SteamPresenceResult *r=result?result:&local;memset(r,0,sizeof(*r));
    if(!o||!game_id_steam_appid(appid))return r->end=PRESENCE_END_BAD_REQUEST;
    uint64_t begin=o->now_ms(o->context),last_log=0,last_alive=begin,online_since=0;
    o->alive(o->context);
    /* 1. The game: log on only once prospero-win runs it (our app is closed by then: one CM session of the account). */
    for(;;){
        uint64_t now=o->now_ms(o->context);
        if(o->stop_requested(o->context))return r->end=PRESENCE_END_STOP;
        if(!last_log||now-last_log>=STEAM_PRESENCE_LOG_POLL_MS){
            last_log=now;int g=o->game(o->context);
            if(g==PRESENCE_GAME_RUNNING)break;
            if(g==PRESENCE_GAME_ENDED)return r->end=PRESENCE_END_GAME;
        }
        if(now-begin>=(uint64_t)STEAM_PRESENCE_START_WAIT_S*1000u)return r->end=PRESENCE_END_NO_GAME;
        o->sleep_ms(o->context,STEAM_PRESENCE_TICK_MS);
    }
    /* 2. The session of the account (offline: one bounded try, nothing is queued). */
    if(o->restore(o->context))return r->end=PRESENCE_END_NO_SESSION;
    uint64_t logon_begin=o->now_ms(o->context);int end=0,was_online=0;
    last_log=logon_begin;
    while(!end){
        uint64_t now=o->now_ms(o->context);
        if(now-begin>=(uint64_t)STEAM_PRESENCE_LIMIT_S*1000u){end=PRESENCE_END_LIMIT;break;}
        if(o->stop_requested(o->context)){end=PRESENCE_END_STOP;break;}
        if(now-last_log>=STEAM_PRESENCE_LOG_POLL_MS){last_log=now;if(o->game(o->context)==PRESENCE_GAME_ENDED){end=PRESENCE_END_GAME;break;}}
        if(now-last_alive>=(uint64_t)STEAM_PRESENCE_ALIVE_S*1000u){last_alive=now;o->alive(o->context);}
        int state=o->state(o->context);
        if(state==8||state==0){end=PRESENCE_END_REFUSED;break;}           /* token refused / no session */
        if(state==3){
            if(!was_online){was_online=1;++r->logons;online_since=now;}
            /* A new CM session (reconnect) that does not report the game yet: report it (once per session). */
            if(o->playing(o->context)!=appid){if(!o->games_played(o->context,appid))++r->sends;}
        } else {
            if(was_online){was_online=0;r->online_ms+=now-online_since;}
            if(!r->logons&&now-logon_begin>=(uint64_t)STEAM_PRESENCE_OFFLINE_S*1000u){end=PRESENCE_END_OFFLINE;break;}
        }
        (void)o->poll(o->context);
        o->sleep_ms(o->context,STEAM_PRESENCE_TICK_MS);
    }
    uint64_t now=o->now_ms(o->context);
    if(was_online)r->online_ms+=now-online_since;
    /* 3. Stopped playing, then the session ends (the saved session stays for the app). */
    if(o->state(o->context)==3&&o->playing(o->context)){if(!o->games_played(o->context,0))++r->stops_sent;}
    o->log_off(o->context);
    return r->end=end;
}

/* ---- payload files ------------------------------------------------------------------------------------- */
int steam_presence_alive(const char *root,uint64_t now){unsigned char data[8];put64(data,now);return write_file(root,"presence.run",data,sizeof(data));}
int steam_presence_stop_requested(const char *root){return exists(root,"presence.stop",NULL);}
void steam_presence_finished(const char *root){remove_file(root,"presence.run");}
int steam_presence_running(const char *root,uint64_t now){
    char path[PATH_MAX_LEN];if(path_of(path,root,"presence.run"))return 0;
    int fd=open(path,O_RDONLY|O_NOFOLLOW);if(fd<0)return 0;unsigned char data[9];ssize_t got=read(fd,data,sizeof(data));close(fd);
    if(got!=8)return 0;uint64_t at=get64(data);
    return at<=now+60&&at+3u*STEAM_PRESENCE_ALIVE_S>=now;
}

/* ---- app side ---------------------------------------------------------------------------------------- */
int steam_presence_stop(const SteamPresenceLaunchOps *o,const char *root){
    if(!o||!root)return 0;
    /* Startup runs this even without a runtime journal, including after a crash. */
    remove_file(root,"presence.req");remove_file(root,"presence.req.tmp");
    if(!steam_presence_running(root,o->now(o->context))){remove_file(root,"presence.stop");remove_file(root,"presence.run");return 0;}
    if(write_file(root,"presence.stop",NULL,0))return 1;
    for(unsigned waited=0;waited<STEAM_PRESENCE_STOP_WAIT_MS&&exists(root,"presence.run",NULL);waited+=100)o->sleep_ms(o->context,100);
    remove_file(root,"presence.stop");remove_file(root,"presence.run");return 1;
}
int steam_presence_start(const SteamPresenceLaunchOps *o,const char *root,uint32_t appid,const unsigned char *elf,size_t size,int *step){
    return steam_presence_start_copy(o,root,appid,elf,size,step,0,0);
}
int steam_presence_take_blocked(const char *root){
    int blocked=exists(root,"presence.blocked",NULL);remove_file(root,"presence.blocked");return blocked;
}
int steam_presence_start_copy(const SteamPresenceLaunchOps *o,const char *root,uint32_t appid,const unsigned char *elf,size_t size,int *step,uint32_t player,uint32_t owner){
    int local;int *s=step?step:&local;*s=PRESENCE_STEP_REQUEST;
    if(!o||!root||!game_id_steam_appid(appid)){errno=EINVAL;return -1;}
    (void)steam_presence_stop(o,root);(void)steam_presence_take_blocked(root);
    if(!elf||!size||size>STEAM_PRESENCE_ELF_LIMIT){*s=PRESENCE_STEP_ELF;errno=ENOENT;return -1;}
    uint64_t now=o->now(o->context);SteamPresenceRequest r={appid,now,now};unsigned char data[STEAM_PRESENCE_REQUEST_SIZE+8];
    steam_presence_request_encode(&r,data);
    if(owner){
        if(!player||player==owner){errno=EINVAL;return -1;}
        data[6]='2';put32(data+32,player);put32(data+36,owner);
    }
    int rc=write_file(root,"presence.req",data,owner?sizeof(data):STEAM_PRESENCE_REQUEST_SIZE);
    memset(data,0,sizeof(data));if(rc)return -1;
    *s=PRESENCE_STEP_SEND;
    if(o->send(o->context,elf,size)){int error=errno?errno:EIO;remove_file(root,"presence.req");errno=error;return -1;}
    /* elfldr accepting bytes does not mean a payload started. For v2 only,
     * wait for unlink before leaving the app. A late payload gets no binding. */
    if(owner){
        for(unsigned i=0;i<100&&exists(root,"presence.req",NULL);++i)o->sleep_ms(o->context,20);
        if(exists(root,"presence.req",NULL)){remove_file(root,"presence.req");errno=ETIMEDOUT;return -1;}
    }
    return 0;
}
void steam_presence_cancel(const SteamPresenceLaunchOps *o,const char *root){
    if(!root)return;remove_file(root,"presence.req");(void)steam_presence_stop(o,root);
}

#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP && defined(__has_include)
#if __has_include("presence_elf.h")
#include "presence_elf.h"
#define PRESENCE_EMBEDDED 1
#endif
#endif
void steam_presence_embedded(const unsigned char **elf,size_t *size){
#ifdef PRESENCE_EMBEDDED
    *elf=presence_elf;*size=sizeof(presence_elf);
#else
    *elf=NULL;*size=0;
#endif
}
