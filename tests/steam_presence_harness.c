/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host harness for src/steam_presence.c (tests/test_steam_presence.py): scripted fake Steam session, fake clock.
 * Usage: steam_presence_harness <scenario> <dir> [args]. Prints one JSON object. */
#include "steam_presence.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---- fake session ---------------------------------------------------------------------------------------- */
typedef struct {
    uint64_t now;                    /* ms */
    int restore_rc,restores,restored_at_game;   /* restored_at_game: game() calls before restore */
    int state;                       /* current SteamNative state */
    uint64_t online_at,offline_at,online_again_at,refused_at;   /* ms; 0 = never */
    uint32_t playing;
    unsigned sends,zero_sends,log_offs,polls,alive_calls,game_calls;
    char trace[512];
    uint64_t game_running_at,game_end_at,stop_at;   /* ms; 0 = never */
    int game_fail_send;
} Fake;
static Fake f;
static void note(const char *s){size_t n=strlen(f.trace);snprintf(f.trace+n,sizeof(f.trace)-n,"%s%s",n?",":"",s);}
static void update_state(void){
    if(f.state==0)return;
    if(f.refused_at&&f.now>=f.refused_at){f.state=8;f.playing=0;return;}
    int online=f.online_at&&f.now>=f.online_at&&!(f.offline_at&&f.now>=f.offline_at&&!(f.online_again_at&&f.now>=f.online_again_at));
    if(online&&f.state!=3){f.state=3;note("online");}
    else if(!online&&f.state==3){f.state=7;f.playing=0;note("offline");}   /* a new CM session reports nothing yet */
}
static int o_restore(void *c){(void)c;++f.restores;f.restored_at_game=(int)f.game_calls;note("restore");if(f.restore_rc)return f.restore_rc;f.state=7;update_state();return 0;}
static int o_state(void *c){(void)c;update_state();return f.state;}
static int o_poll(void *c){(void)c;++f.polls;update_state();return 0;}
static uint32_t o_playing(void *c){(void)c;return f.state==3?f.playing:0;}
static int o_games_played(void *c,uint32_t appid){(void)c;if(f.state!=3)return -6;if(appid&&f.game_fail_send){--f.game_fail_send;return -1;}
    if(appid){++f.sends;note("play");}else{++f.zero_sends;note("stop");}f.playing=appid;return 0;}
static void o_log_off(void *c){(void)c;++f.log_offs;note(f.state==3?"logoff":"logoff-offline");f.state=0;f.playing=0;}
static int o_game(void *c){(void)c;++f.game_calls;
    if(f.game_end_at&&f.now>=f.game_end_at)return PRESENCE_GAME_ENDED;
    return f.game_running_at&&f.now>=f.game_running_at?PRESENCE_GAME_RUNNING:PRESENCE_GAME_WAITING;}
static int o_stop(void *c){(void)c;return f.stop_at&&f.now>=f.stop_at;}
static void o_alive(void *c){(void)c;++f.alive_calls;}
static uint64_t o_now(void *c){(void)c;return f.now;}
static void o_sleep(void *c,unsigned ms){(void)c;f.now+=ms;}
static const SteamPresenceOps ops={NULL,o_restore,o_state,o_poll,o_playing,o_games_played,o_log_off,o_game,o_stop,o_alive,o_now,o_sleep};

static int run(uint32_t appid){
    SteamPresenceResult r;f.state=f.state?f.state:5;int end=steam_presence_run(&ops,appid,&r);
    printf("{\"end\":%d,\"result_end\":%d,\"logons\":%u,\"sends\":%u,\"stops_sent\":%u,\"online_s\":%llu,\"fake_sends\":%u,\"zero_sends\":%u,"
           "\"log_offs\":%u,\"restores\":%d,\"restored_at_game\":%d,\"alive\":%u,\"elapsed_s\":%llu,\"trace\":\"%s\"}\n",
           end,r.end,r.logons,r.sends,r.stops_sent,(unsigned long long)(r.online_ms/1000),f.sends,f.zero_sends,f.log_offs,f.restores,
           f.restored_at_game,f.alive_calls,(unsigned long long)(f.now/1000),f.trace);
    return 0;
}
static uint64_t sec(const char *v){return v?(uint64_t)strtoull(v,NULL,10)*1000u:0;}

/* ---- app side ------------------------------------------------------------------------------------------ */
static unsigned sends_app,sleeps;static int send_fail,crash;static size_t sent_size;static const char *root_dir;static unsigned vanish_after;
static uint64_t a_now(void *c){(void)c;return 1800000000u;}
static void a_sleep(void *c,unsigned ms){(void)c;(void)ms;++sleeps;
    if(vanish_after&&sleeps==vanish_after){char p[1024];snprintf(p,sizeof(p),"%s/presence.run",root_dir);unlink(p);}}   /* the payload logged off */
static int a_send(void *c,const unsigned char *elf,size_t size){(void)c;(void)elf;++sends_app;sent_size=size;if(crash)_exit(42);if(send_fail){errno=ECONNREFUSED;return -1;}return 0;}
static const SteamPresenceLaunchOps app={NULL,a_now,a_sleep,a_send};
static int has(const char *dir,const char *name){char p[1024];struct stat st;snprintf(p,sizeof(p),"%s/%s",dir,name);return !stat(p,&st);}

int main(int argc,char **argv){
    if(argc<3)return 2;
    const char *s=argv[1],*dir=argv[2];root_dir=dir;memset(&f,0,sizeof(f));
    if(!strcmp(s,"run")){
        /* run <dir> appid=N running=S end=S online=S offline=S again=S refused=S stop=S restore=RC failsend=N */
        uint32_t appid=220;
        for(int i=3;i<argc;++i){char *eq=strchr(argv[i],'=');if(!eq)continue;*eq=0;const char *k=argv[i],*v=eq+1;
            if(!strcmp(k,"appid"))appid=(uint32_t)strtoul(v,NULL,0);else if(!strcmp(k,"running"))f.game_running_at=sec(v)?sec(v):1;
            else if(!strcmp(k,"end"))f.game_end_at=sec(v);else if(!strcmp(k,"online"))f.online_at=sec(v)?sec(v):1;
            else if(!strcmp(k,"offline"))f.offline_at=sec(v);else if(!strcmp(k,"again"))f.online_again_at=sec(v);
            else if(!strcmp(k,"refused"))f.refused_at=sec(v);else if(!strcmp(k,"stop"))f.stop_at=sec(v)?sec(v):1;
            else if(!strcmp(k,"restore"))f.restore_rc=atoi(v);else if(!strcmp(k,"failsend"))f.game_fail_send=atoi(v);}
        f.now=1;return run(appid);
    }
    if(!strcmp(s,"request")){
        /* request <dir> appid created started now: encode -> file -> take */
        SteamPresenceRequest r={(uint32_t)strtoul(argv[3],NULL,0),strtoull(argv[4],NULL,10),strtoull(argv[5],NULL,10)},out;memset(&out,0,sizeof(out));
        unsigned char data[STEAM_PRESENCE_REQUEST_SIZE];steam_presence_request_encode(&r,data);
        char p[1024];snprintf(p,sizeof(p),"%s/presence.req",dir);FILE *file=fopen(p,"wb");fwrite(data,1,sizeof(data),file);fclose(file);
        int rc=steam_presence_request_take(dir,strtoull(argv[6],NULL,10),&out);
        int again=steam_presence_request_take(dir,strtoull(argv[6],NULL,10),&out);
        printf("{\"rc\":%d,\"again\":%d,\"appid\":%u,\"left\":%d}\n",rc,again,rc?0:out.appid,has(dir,"presence.req"));return 0;
    }
    if(!strcmp(s,"take")){   /* take <dir> now: whatever presence.req holds */
        SteamPresenceRequest out;int rc=steam_presence_request_take(dir,strtoull(argv[3],NULL,10),&out);
        printf("{\"rc\":%d,\"left\":%d}\n",rc,has(dir,"presence.req"));return 0;
    }
    if(!strcmp(s,"default-watch")){
        SteamPresenceWatch w;if(steam_presence_watch_init(&w,STEAM_PRESENCE_LOGS_DIR,220,1800000000))return 3;
        int legacy=!strcmp(w.dir,STEAM_PRESENCE_LOGS_DIR);
        printf("{\"legacy\":%d,\"game\":%d}\n",legacy,legacy?-1:steam_presence_watch(&w));return 0;
    }
    if(!strcmp(s,"watch")){   /* watch <dir> appid started: one call, repeated calls with "times" */
        SteamPresenceWatch w;if(steam_presence_watch_init(&w,dir,(uint32_t)strtoul(argv[3],NULL,0),strtoull(argv[4],NULL,10))){printf("{\"init\":-1}\n");return 0;}
        int g=steam_presence_watch(&w);printf("{\"game\":%d,\"found\":%d,\"index\":%u}\n",g,w.found,w.index);return 0;
    }
    if(!strcmp(s,"watchseq")){   /* watchseq <dir> appid started: WAIT (stdin line) -> state, until "q" */
        SteamPresenceWatch w;if(steam_presence_watch_init(&w,dir,(uint32_t)strtoul(argv[3],NULL,0),strtoull(argv[4],NULL,10)))return 3;
        char line[16];printf("[");int first=1;
        while(fgets(line,sizeof(line),stdin)&&line[0]!='q'){printf("%s%d",first?"":",",steam_presence_watch(&w));first=0;fflush(stdout);}
        printf("]\n");return 0;
    }
    if(!strcmp(s,"start")){   /* start <dir> appid size sendfail running(0/1 fresh, 2 stale) vanish */
        send_fail=atoi(argv[5]);int running=atoi(argv[6]);vanish_after=(unsigned)atoi(argv[7]);
        if(running)steam_presence_alive(dir,running==1?1800000000u-10u:1800000000u-1000u);
        static unsigned char elf[64]={0x7f,'E','L','F'};int step=0;size_t size=(size_t)strtoul(argv[4],NULL,10);
        int rc=steam_presence_start(&app,dir,(uint32_t)strtoul(argv[3],NULL,0),size?elf:NULL,size,&step);int error=rc?errno:0;
        SteamPresenceRequest out;int req=has(dir,"presence.req"),take=req?steam_presence_request_take(dir,1800000000u,&out):1;
        printf("{\"rc\":%d,\"errno\":%d,\"step\":%d,\"sends\":%u,\"sent\":%zu,\"request\":%d,\"take\":%d,\"appid\":%u,\"sleeps\":%u,\"stop_left\":%d,\"run_left\":%d}\n",
               rc,error,step,sends_app,sent_size,req,take,take?0:out.appid,sleeps,has(dir,"presence.stop"),has(dir,"presence.run"));return 0;
    }
    if(!strcmp(s,"stop")){   /* stop <dir> running(0 none,1 fresh,2 stale) vanish_after */
        int running=atoi(argv[3]);vanish_after=(unsigned)atoi(argv[4]);
        if(running)steam_presence_alive(dir,running==1?1800000000u-10u:1800000000u-1000u);
        int seen_stop=0;int rc=steam_presence_stop(&app,dir);(void)seen_stop;
        printf("{\"rc\":%d,\"sleeps\":%u,\"stop_left\":%d,\"run_left\":%d,\"requested_now\":%d}\n",rc,sleeps,has(dir,"presence.stop"),has(dir,"presence.run"),steam_presence_stop_requested(dir));return 0;
    }
    crash=!strcmp(s,"crash");
    if(crash||!strcmp(s,"unread")){
        int step=0;
        int rc=steam_presence_start_copy(&app,dir,220,(const unsigned char *)"elf",3,&step,123,456);
        printf("{\"rc\":%d,\"sends\":%u,\"sleeps\":%u}\n",rc,sends_app,sleeps);return 0;
    }
    if(!strcmp(s,"cancel")){
        SteamPresenceRequest r={220,1800000000u,1800000000u};unsigned char data[STEAM_PRESENCE_REQUEST_SIZE];steam_presence_request_encode(&r,data);
        char p[1024];snprintf(p,sizeof(p),"%s/presence.req",dir);FILE *file=fopen(p,"wb");fwrite(data,1,sizeof(data),file);fclose(file);
        steam_presence_cancel(&app,dir);printf("{\"request\":%d,\"stop_left\":%d}\n",has(dir,"presence.req"),has(dir,"presence.stop"));return 0;
    }
    if(!strcmp(s,"files")){   /* the payload side: alive -> running, stop flag seen, finished */
        steam_presence_alive(dir,1800000000u);int running=steam_presence_running(dir,1800000000u+60u),stale=steam_presence_running(dir,1800000000u+91u);
        char p[1024];snprintf(p,sizeof(p),"%s/presence.stop",dir);FILE *file=fopen(p,"wb");fclose(file);int stop=steam_presence_stop_requested(dir);
        steam_presence_finished(dir);printf("{\"running\":%d,\"stale\":%d,\"stop\":%d,\"run_left\":%d,\"mode\":%o}\n",running,stale,stop,has(dir,"presence.run"),0);return 0;
    }
    return 2;
}
