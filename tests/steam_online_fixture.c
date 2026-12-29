/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Synthetic Steam session. No account, client archive or sockets. */
#include "steam_online_app.h"
#include "steam_native_internal.h"
#include "app_paths.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>
#include <pthread.h>
#undef fstatat
#undef renameat
#undef fsync
int fixture_blocked,fixture_links=1,fixture_load=1,fixture_race,fixture_sync,fixture_expect_warning;
static pthread_t revoker;
static atomic_int started,finished;
static void *revoke_thread(void *arg)
{
    (void)arg;atomic_store(&started,1);
    assert(!online_logout());atomic_store(&finished,1);return NULL;
}
int fixture_renameat(int d,const char *from,int dest,const char *to)
{
    if(fixture_race&&!strcmp(to,"online-session.txt")){
        assert(!pthread_create(&revoker,NULL,revoke_thread,NULL));
        while(!atomic_load(&started))usleep(1000);
        usleep(30000);
        assert(!atomic_load(&finished)); /* the tile still holds the journal */
    }
    return test_renameat(d,from,dest,to);
}
int fixture_finish_race(void)
{
    if(!fixture_race)return 0;
    assert(atomic_load(&started)&&!pthread_join(revoker,NULL)&&atomic_load(&finished));return 1;
}
int fixture_fstatat(int d,const char *name,struct stat *st,int flags)
{
    int rc=test_fstatat(d,name,st,flags);
    if(!rc&&fixture_links!=1&&!strncmp(name,"pending-",8))st->st_nlink=fixture_links;
    return rc;
}
int fixture_fsync(int fd)
{
    if(fixture_sync){
        char prefix[1024],dir[1200];struct stat here,want;
        assert(!app_paths_build(APP_PATH_PW_PREFIX,220,NULL,prefix,sizeof(prefix)));
        snprintf(dir,sizeof(dir),"%s/%s",prefix,fixture_sync==1?"drive_c/ps5pcgl":"drive_c/users/prospero/AppData/Local/Steam");
        if(!fstat(fd,&here)&&!stat(dir,&want)&&here.st_dev==want.st_dev&&here.st_ino==want.st_ino){errno=EIO;return -1;}
    }
    return test_fsync(fd);
}

/* Translate the temporary private root for the native PFS link-count check. */
int console_links_valid(const char *,uint64_t);
int settings_file_links_valid(const char *dir,uint64_t links)
{
    const char *root=app_paths_private_root();size_t len=strlen(root);
    char mapped[1024];
    if(!strncmp(dir,root,len)&&snprintf(mapped,sizeof(mapped),APP_PATHS_DATA_ROOT "%s",dir+len)<(int)sizeof(mapped))
        dir=mapped;
    return console_links_valid(dir,links);
}
static int sent;
int steam_cm_send(SteamCM *cm,unsigned kind,SteamSlice body,uint64_t id,const char *method)
{(void)cm;(void)kind;(void)body;(void)id;(void)method;++sent;return 0;}
uint64_t steam_cm_steamid(const SteamCM *cm){(void)cm;return 0;}
int steam_native_ready(SteamNative *s){return s->status.state!=3;}
int steam_native_owns_app(SteamNative *s,uint32_t app){(void)s;return app==220||app==493340||app==226840;}
int steam_session_store_load(const char *dir,char *token){(void)dir;(void)token;return fixture_load;}
int so_client_recover(const char *root){(void)root;return 0;}
int so_client_check(const char *root,SoClient *c)
{
    char path[1200];snprintf(path,sizeof(path),"%s/client",root);
    if(access(path,F_OK))return SO_IO;
    memset(c,0,sizeof(*c));memset(c->dll32,'a',64);memset(c->dll64,'b',64);memset(c->service,'c',64);
    return 0;
}
int so_client_verify(const char *root,SoClient *c,unsigned mode,atomic_int *cancel)
{
    (void)mode;return cancel&&atomic_load(cancel)?SO_CANCEL:so_client_check(root,c);
}
int so_client_ensure(const char *root,const char *host,unsigned mode,atomic_int *stop,SoProgress cb,void *arg,SoClient *out)
{
    return mode&SO_LOCAL_ONLY?so_client_verify(root,out,SO_OFF,stop):so_client_install(root,host,stop,cb,arg,out);
}
int so_client_install(const char *root,const char *host,atomic_int *stop,SoProgress cb,void *arg,SoClient *out)
{
    assert(host&&strstr(host,"/app0/steam-online"));if(atomic_load(stop))return SO_CANCEL;
    char path[1200];snprintf(path,sizeof(path),"%s/client",root);mkdir(path,0700);
    if(cb)cb(arg,1,1);
    return so_client_check(root,out);
}
int fixture_online_call(void *ctx,uint64_t owner,int (*fn)(void *,SteamNative *),void *arg,atomic_int *cancel)
{
    (void)ctx;SteamNative s={.cancelled=cancel,.steamid=owner,.logged_on=1,.status={.state=3}};
    online_attach(&s);
    unsigned char data[512];SteamWriter w;sw_init(&w,data,sizeof(data));
    strcpy(s.token,"synthetic.eyJzdWIiOiI3NjU2MTE5ODAwMDAwMDAwMSIsImF1ZCI6WyJjbGllbnQiXSwiZXhwIjo0MTAyNDQ0ODAwfQ.signature");
    sw_string(&w,3,s.token);sw_string(&w,6,"fixture-login");
    s.hooks->session(&s,NATIVE_QR,(SteamSlice){data,w.size});
    s.hooks->session(&s,NATIVE_CONNECT,(SteamSlice){0});
    assert(!steam_native_notify(&s,767,(SteamSlice){0},(SteamSlice){(unsigned char *)"\x12\x02",2}));
    assert(!steam_native_notify(&s,766,(SteamSlice){0},(SteamSlice){0}));
    s.hooks->session(&s,NATIVE_CONNECTED,(SteamSlice){0});
    assert(!s.hooks->flush(&s)&&!sent);
    s.playing_blocked=fixture_blocked;
    int rc=fn(arg,&s);
    s.hooks->session(&s,NATIVE_CLEAR,(SteamSlice){0});
    steam_secure_zero(&s,sizeof(s));return rc;
}

#include "memory_budget.h"
#include "../steam_online/workshop_internal.h"
void steam_cm_destroy(SteamCM *cm){(void)cm;}
int so_subscriptions(SteamNative *s,uint32_t app,SoSubscriptions **out)
{
    SoSubscriptions *l=memory_calloc(1,sizeof(*l));assert(l);
    l->app=l->depot=app;l->owner=s->steamid;l->count=l->pages=1;l->complete=0;
    l->items[0].id=12;l->items[0].manifest=13;strcpy(l->items[0].title,"Fixture item");
    *out=l;return 0;
}
void so_subscriptions_free(SoSubscriptions *l){memory_free(l);}
int so_ws_download(const SoWorkshop *job,SteamNative *s,uint32_t depot,const SoItem *item,int content,int stage,SoInstalled *record)
{
    (void)s;(void)depot;(void)item;(void)content;(void)stage;record->local.bytes=1;
    job->progress(job->context,1,1);return 0;
}
static void progress(void *context,uint64_t done,uint64_t total){assert(done==total);*(int *)context=1;}
static int direct(void *context,uint64_t owner,int (*fn)(void *,SteamNative *),void *arg,atomic_int *cancel)
{
    SteamNative *s=context;assert(owner==s->steamid&&!atomic_load(cancel));return fn(arg,s);
}
static void menu(OnlineTask *t,SteamNative *s,unsigned cmd)
{
    memset(t->out,0,sizeof(*t->out));t->cmd=cmd;
    game_online_menu(t,s,direct);
    assert(t->out->count&&t->out->count<=ONLINE_ROWS);
    if(t->out->status)assert(!strcmp(t->out->status,"online.options_unreadable")||!strcmp(t->out->status,"online.selected")||!strcmp(t->out->status,"online.incomplete"));
}
static int panel(void *game,SteamNative *s)
{
    OnlinePanel p={0};UiOnline u={0};char prefix[1024];int advanced=0;
    assert(!app_paths_build(APP_PATH_PW_PREFIX,220,NULL,prefix,sizeof(prefix)));
    OnlineTask t={&p,&u,{prefix,220,s->steamid,s->cancelled,progress,&advanced},game,ONLINE_OPEN,0};
    char binding[1200];snprintf(binding,sizeof(binding),"%s/steam-online/online.account",app_paths_private_root());
    assert(access(binding,F_OK)); /* QR approval did not persist the name */
    menu(&t,s,ONLINE_OPEN);assert(!p.menu.options.mode);
    assert(!!u.status==fixture_expect_warning);
    if(u.status){
        assert(!strcmp(u.status,"online.options_unreadable"));
        menu(&t,s,ONLINE_OPEN);assert(!u.status);
    }
    menu(&t,s,ONLINE_OPTION);assert(u.question&&!p.menu.options.mode&&u.rows[0].command==ONLINE_OPEN);
    menu(&t,s,ONLINE_OPEN);assert(!p.menu.options.mode);
    assert(access(binding,F_OK));
    menu(&t,s,ONLINE_OPTION);menu(&t,s,ONLINE_YES);assert(p.menu.options.mode==SO_ONLINE);
    assert(!access(binding,F_OK));
    menu(&t,s,ONLINE_OPTION+SO_MENU_KEEP);assert(u.question&&!p.menu.options.keep);
    menu(&t,s,ONLINE_YES);assert(p.menu.options.keep);
    menu(&t,s,ONLINE_OPTION+SO_MENU_KEEP);assert(!p.menu.options.keep);
    menu(&t,s,ONLINE_OPTION+SO_MENU_VISIBLE);assert(p.menu.options.invisible&&!sent);
    unsigned char buf[512],sub[256];SteamWriter w,m;
    sw_init(&m,sub,sizeof(sub));sw_fixed(&m,1,s->steamid+1);sw_var(&m,2,3);
    sw_init(&w,buf,sizeof(buf));sw_bytes(&w,2,m.data,m.size);
    assert(!steam_native_notify(s,767,(SteamSlice){0},(SteamSlice){buf,w.size}));
    sw_init(&m,sub,sizeof(sub));sw_fixed(&m,1,s->steamid+1);sw_var(&m,2,1);sw_var(&m,3,220);
    sw_string(&m,15,"Fixture friend");sw_string(&m,55,"Fixture game");sw_fixed(&m,73,1234);
    sw_init(&w,buf,sizeof(buf));sw_bytes(&w,2,m.data,m.size);
    assert(!steam_native_notify(s,766,(SteamSlice){0},(SteamSlice){buf,w.size}));
    assert(!sent);menu(&t,s,ONLINE_FRIENDS);assert(sent==2&&!strcmp(u.rows[0].title,"Fixture friend"));
    menu(&t,s,ONLINE_ENTRY);assert(u.rows[1].command==ONLINE_JOIN);
    menu(&t,s,ONLINE_JOIN);assert(u.status);
    menu(&t,s,ONLINE_ENTRY);menu(&t,s,ONLINE_INVITE);assert(u.status);
    menu(&t,s,ONLINE_OPEN);menu(&t,s,ONLINE_WORKSHOP);assert(u.status&&!strcmp(u.rows[1].title,"Fixture item"));
    menu(&t,s,ONLINE_SYNC);assert(u.question&&!advanced);
    menu(&t,s,ONLINE_YES);assert(advanced&&u.report&&u.downloaded==1);
    menu(&t,s,ONLINE_ENTRY);menu(&t,s,ONLINE_TOGGLE);assert(!strcmp(u.rows[1].value,"online.off"));
    menu(&t,s,ONLINE_ENTRY);menu(&t,s,ONLINE_TOGGLE);
    menu(&t,s,ONLINE_SYNC);menu(&t,s,ONLINE_YES);
    menu(&t,s,ONLINE_ENTRY);menu(&t,s,ONLINE_REMOVE);assert(!strcmp(u.rows[1].value,"online.subscribed"));
    menu(&t,s,ONLINE_OPEN);menu(&t,s,ONLINE_OPTION);assert(!p.menu.options.mode);
    return 0;
}
int fixture_panel(const char *game,uint64_t owner)
{
    atomic_int cancel=0;return fixture_online_call(NULL,owner,panel,(void *)game,&cancel);
}
