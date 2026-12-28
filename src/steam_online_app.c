/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(steam): Worker-owned Steam login, friends and launch | Logowanie, znajomi i start na wątku sesji Steam */
#if PS5PCGL_STEAM_ONLINE
#include "steam_online_app.h"
#include "../steam_online/internal.h"
#include "app_paths.h"
#include "steamworks_layer.h"

typedef struct {
    SoAccount account;
    SoFriends *friends;
    int error,consent,invisible,approved;
    uint32_t app;
    SoSocial selection;
} Session;

static void session(SteamNative *s,unsigned event,SteamSlice reply)
{
    Session *v=s->online;
    /* steam_native_begin already revokes the previous account before QR. */
    if(event==NATIVE_LOGOUT)(void)online_logout();
    if(event==NATIVE_RESTORE||event==NATIVE_QR)(void)online_recover(s->steamid);
    if(event==NATIVE_CLEAR||event==NATIVE_LOGOUT){
        if(v){so_friends_destroy(v->friends);so_account_clear(&v->account);steam_secure_zero(v,sizeof(*v));memory_free(v);}
        s->online=NULL;return;
    }
    if(event==NATIVE_DISCONNECT){
        if(v){so_friends_destroy(v->friends);v->friends=NULL;v->error=0;}
        return;
    }
    if(!v){s->online=v=memory_calloc(1,sizeof(*v));if(!v)return;}
    char root[SO_PATH];
    switch(event){
    case NATIVE_QR:v->approved=!so_account_from_poll(&v->account,reply,s->steamid);break;
    case NATIVE_RESTORE:
        if(!online_parent(root,sizeof(root),0))(void)so_account_load(root,s->steamid,&v->account);
        break;
    case NATIVE_CONNECT:v->friends=so_friends_create(s->steamid);break;
    case NATIVE_CONNECTED:break; /* a QR login alone grants no permission to persist the name */
    }
}
static int remember_login(Session *v,uint64_t owner)
{
    if(v->account.owner!=owner)return SO_AUTH;
    if(v->approved){
        char root[SO_PATH];
        if(online_parent(root,sizeof(root),1)||so_account_store(root,&v->account))return SO_IO;
        v->approved=0;
    }
    return 0;
}
static void friends(SteamNative *s,unsigned kind,SteamSlice body)
{
    Session *v=s->online;
    if(v&&v->friends){
        int rc=so_friends_event(v->friends,s->steamid,kind,body);
        if(rc||kind==767)v->error=rc;
    }
}
static int flush(SteamNative *s)
{
    Session *v=s->online;if(!v)return 0;
    int rc=so_friends_flush(v->friends,s,v->consent,v->invisible);
    if(rc)v->error=rc;
    return rc==SO_NET;
}
void online_attach(SteamNative *s)
{
    static const SteamNativeHooks hooks={session,friends,flush};
    s->hooks=&hooks;
}
int online_plan(OnlineLaunch *x,RuntimeLaunchSpec *spec){return so_plan(spec,&x->launch);}
int online_install(OnlineLaunch *x,SoProgress progress,void *context)
{
    char app0[SO_PATH],hosts[SO_PATH];SoClient client;
    if(online_parent(x->parent,sizeof(x->parent),1)||app_paths_app0(app0,sizeof(app0))||
       snprintf(hosts,sizeof(hosts),"%s/steam-online",app0)>=(int)sizeof(hosts))return SO_IO;
    x->launch.parent=x->parent;x->launch.cancel=x->cancel;
    return so_client_ensure(x->parent,hosts,x->launch.options.mode|(x->tile?SO_LOCAL_ONLY:0),x->cancel,progress,context,&client);
}
static int prepare(void *context,SteamNative *s)
{
    OnlineLaunch *x=context;Session *v=s->online;SoLaunch l=x->launch;
    if(!v||x->owner!=s->steamid)return SO_AUTH;
    if(s->playing_blocked){x->blocked=1;return SO_AUTH;}
    if(v->app==x->spec->appid)l.social=v->selection;
    steam_secure_zero(&v->selection,sizeof(v->selection));
    l.account=&v->account;l.friends=v->friends;
    if(so_stop(x->cancel))return SO_CANCEL;
    /* Recovery may just have completed a previously interrupted revocation.
     * Never reuse the pre-recovery copy of the keep bit in that case. */
    if(l.options.keep){
        SoOptions current;int rc=online_options(x->owner,x->spec->appid,&current,0);
        if(rc)return rc;
        l.options.keep=current.keep;
    }
    int saved=remember_login(v,s->steamid);if(saved)return saved;
    so_stage(&l,SO_STAGE_INDEX);
    int recorded=online_record(x->spec,x->owner);if(recorded)return recorded;
    int rc=so_prepare(s,&l,x->spec);
    if(rc==SO_AUTH&&s->playing_blocked)x->blocked=1;
    steam_secure_zero(&l.social,sizeof(l.social));
    return rc;
}
int online_prepare(OnlineLaunch *x,void *ctx,OnlineCall call)
{
    if(so_stop(x->cancel))return SO_CANCEL;
    if(x->tile)return online_tile_locked(x);
    return call?call(ctx,x->owner,prepare,x,x->cancel):SO_AUTH;
}

/* Selection is bound to the displayed account and row ID. Recheck a changing list
 * by identity, not by its index. The UI never receives an account or lobby ID. */
static UiOnlineRow *row(UiOnline *u,const char *label,const char *value,unsigned command)
{
    UiOnlineRow *r=&u->rows[u->count++];r->label=label;r->value=value;r->command=command;return r;
}
static void page(OnlineTask *t,unsigned count)
{
    OnlinePanel *p=t->panel;UiOnline *u=t->out;
    u->pages=(count+ONLINE_PAGE-1)/ONLINE_PAGE;
    if(p->page>=u->pages)p->page=u->pages?u->pages-1:0;
    u->page=p->page+1;
    if(p->page)row(u,"online.previous",NULL,ONLINE_PREV);
    if(!count)row(u,"online.empty",NULL,0);
}
static void footer(OnlineTask *t,unsigned refresh)
{
    UiOnline *u=t->out;
    if(u->page<u->pages)row(u,"online.next",NULL,ONLINE_NEXT);
    row(u,"online.refresh",NULL,refresh);row(u,"online.back",NULL,ONLINE_OPEN);
}
static int browse_friends(OnlineTask *t,Session *v,SteamNative *s)
{
    OnlinePanel *p=t->panel;UiOnline *u=t->out;
    u->heading="online.friends";
    if(v->error)return v->error;
    size_t n=0;const SoFriend *list=so_friends_list(v->friends,&n);
    if(!list){u->status="online.wait_friends";footer(t,ONLINE_FRIENDS);return 0;}
    if(t->cmd==ONLINE_JOIN||t->cmd==ONLINE_INVITE){
        size_t k=0;while(k<n&&list[k].id!=p->selected)++k;
        if(k==n)return SO_CONFLICT;
        p->menu.social=v->selection;
        int rc=so_menu_friend(&p->menu,s->steamid,list+k,t->cmd==ONLINE_JOIN);
        if(rc)return rc;
        v->selection=p->menu.social;p->menu.social=(SoSocial){0};p->selected=0;
        u->status="online.selected";
    }
    page(t,(unsigned)n);
    for(unsigned i=0;i<ONLINE_PAGE&&p->page*ONLINE_PAGE+i<n;++i){
        const SoFriend *f=list+p->page*ONLINE_PAGE+i;
        int invited=0;for(unsigned k=0;k<v->selection.count;++k)invited|=v->selection.invites[k]==f->id;
        p->ids[i]=f->id;
        if(p->selected==f->id){
            u->count=0;
            UiOnlineRow *name=row(u,"online.friend",NULL,0);strcpy(name->title,f->name);strcpy(name->game,f->game);
            row(u,"online.join",v->selection.join_friend==f->id?"online.on":NULL,
                f->app==p->menu.app&&f->lobby&&f->state?ONLINE_JOIN:0);
            row(u,"online.invite",invited?"online.on":NULL,ONLINE_INVITE);
            row(u,"online.back",NULL,ONLINE_FRIENDS);return 0;
        }
        UiOnlineRow *r=row(u,"online.friend",invited?"online.invite":v->selection.join_friend==f->id?"online.join":
            !f->state?"online.away_off":f->state==1?"online.visible":f->state==2?"online.busy":"online.away",ONLINE_ENTRY+i);
        strcpy(r->title,f->name);strcpy(r->game,f->game);
    }
    footer(t,ONLINE_FRIENDS);return 0;
}
static int panel_worker(void *ctx,SteamNative *s)
{
    OnlineTask *t=ctx;Session *v=s->online;SoMenu *m=&t->panel->menu;
    if(!v||s->steamid!=m->owner)return SO_AUTH;
    if(v->app!=m->app||!m->options.mode)steam_secure_zero(&v->selection,sizeof(v->selection));
    v->app=m->app;
    if(!m->options.mode){
        if(v->consent){v->consent=0;steam_native_interrupt(s);}
        return 0;
    }
    int saved=remember_login(v,s->steamid);if(saved)return saved;
    /* Only the friends view opts into CM presence. */
    if(t->panel->view==ONLINE_FRIENDS){
        if(m->options.mode!=SO_ONLINE)return SO_CONFLICT;
        v->consent=1;
    }
    v->invisible=m->options.invisible;
    if(flush(s)){steam_native_interrupt(s);return SO_NET;}
    return t->panel->view==ONLINE_FRIENDS?browse_friends(t,v,s):0;
}
static int workshop(void *ctx,SteamNative *s)
{
    OnlineTask *t=ctx;OnlinePanel *p=t->panel;UiOnline *u=t->out;SoWorkshop *job=&t->job;
    u->heading="online.workshop";
    SoSubscriptions *subs=NULL;
    int rc=so_subscriptions(s,job->app,&subs);
    if(rc||!subs){so_subscriptions_free(subs);return rc?rc:SO_NET;}
    if(!subs->complete)u->status="online.incomplete";
    if(t->cmd==ONLINE_SYNC||t->cmd==ONLINE_TOGGLE||t->cmd==ONLINE_REMOVE){
        if(t->cmd==ONLINE_SYNC){
            SoReport report;
            rc=so_workshop_sync(job,s,subs,&report);
            u->report=1;u->downloaded=report.downloaded;u->updated=report.updated;u->kept=report.kept;
            u->removed=report.removed;u->manual=report.manual;u->skipped=report.skipped;u->failed=report.failed;
            if(!rc&&report.failed)rc=report.first_error;
        }else if(!p->selected)rc=SO_CONFLICT;
        else rc=t->cmd==ONLINE_TOGGLE?so_workshop_enable(job,p->selected,!p->enabled):so_workshop_remove(job,p->selected);
        if(!rc&&(t->cmd==ONLINE_REMOVE||(t->cmd==ONLINE_TOGGLE&&p->enabled)))
            rc=so_workshop_prune(job,subs,p->selected);
        p->selected=0;
        int exported=so_workshop_export(job,NULL);
        if(!rc)rc=exported;
    }
    SoLocal *local=memory_calloc(SO_ITEMS,sizeof(*local));
    unsigned count=0;
    int listed=local?so_workshop_list(job,local,SO_ITEMS,&count):SO_LIMIT;
    if(listed){if(!rc)rc=listed;goto done;}
    /* Union in subscription order followed by orphans. Never infer removal from a partial list. */
    unsigned extra=0;
    for(unsigned i=0;i<count;++i){
        unsigned j=0;while(j<subs->count&&subs->items[j].id!=local[i].id)++j;
        if(j==subs->count)++extra;
    }
    row(u,"online.sync",NULL,ONLINE_SYNC);page(t,subs->count+extra);
    unsigned index=0;
    for(unsigned i=0;i<subs->count+count;++i){
        int installed=i>=subs->count;
        uint64_t id=installed?local[i-subs->count].id:subs->items[i].id;
        const char *title=installed?local[i-subs->count].title:subs->items[i].title;
        if(installed){
            unsigned j=0;while(j<subs->count&&subs->items[j].id!=id)++j;
            if(j<subs->count)continue;
        }else for(unsigned j=0;j<count;++j)if(local[j].id==id){installed=1;break;}
        if(index++/ONLINE_PAGE!=p->page)continue;
        unsigned slot=(index-1)%ONLINE_PAGE;
        int enabled=0;
        if(so_workshop_enabled(job,id,&enabled)){rc=SO_IO;break;}
        p->ids[slot]=id;
        if(p->selected==id){
            u->count=0;p->enabled=enabled;
            strcpy(row(u,"online.item",NULL,0)->title,title);
            row(u,enabled?"online.disable":"online.enable",NULL,ONLINE_TOGGLE);
            row(u,"online.remove",NULL,installed?ONLINE_REMOVE:0);
            row(u,"online.back",NULL,ONLINE_WORKSHOP);goto done;
        }
        UiOnlineRow *r=row(u,"online.item",!enabled?"online.off":installed?"online.local":"online.subscribed",ONLINE_ENTRY+slot);
        strcpy(r->title,title);
    }
    footer(t,ONLINE_WORKSHOP);
done:
    memory_free(local);so_subscriptions_free(subs);return rc;
}
static void options(OnlineTask *t)
{
    UiOnline *u=t->out;SoMenu *m=&t->panel->menu;
    u->heading="online.title";
    for(unsigned i=0;i<SO_MENU_COUNT;++i){
        SoRow r=so_menu_row(m,i);
        if(r.enabled)row(u,r.label,r.value,ONLINE_OPTION+i);
    }
    if(m->options.mode==SO_ONLINE)row(u,"online.friends",NULL,ONLINE_FRIENDS);
    row(u,"online.workshop",NULL,ONLINE_WORKSHOP);
}
static int command(OnlineTask *t,void *context,OnlineCall call)
{
    OnlinePanel *p=t->panel;UiOnline *u=t->out;SoMenu *m=&p->menu;unsigned cmd=t->cmd;
    if(cmd==ONLINE_OPEN||m->app!=t->job.app||m->owner!=t->job.owner){
        int warned=m->app==t->job.app&&m->owner==t->job.owner&&p->options_warned;
        steam_secure_zero(p,sizeof(*p));p->options_warned=warned;m->app=t->job.app;m->owner=t->job.owner;
        if(cmd!=ONLINE_OPEN)return SO_AUTH;
    }
    SoOptions prior;
    int rc=online_options(m->owner,m->app,&prior,0);
    if(rc){
        prior=(SoOptions){0};
        if(!p->options_warned){u->status="online.options_unreadable";p->options_warned=1;}
    }else p->options_warned=0;
    if(cmd==ONLINE_YES&&(!p->confirm||memcmp(&m->options,&prior,sizeof(prior))))return SO_CONFLICT;
    m->options=prior;
    int confirmed=cmd==ONLINE_YES;
    if(confirmed)cmd=p->confirm;
    p->confirm=0;
    if(cmd==ONLINE_SYNC&&!confirmed){
        p->confirm=cmd;u->question="online.trust";
        row(u,"online.no",NULL,ONLINE_WORKSHOP);row(u,"online.yes",NULL,ONLINE_YES);return 0;
    }
    t->cmd=cmd;
    if(cmd>=ONLINE_OPTION&&cmd<ONLINE_OPTION+SO_MENU_COUNT){
        unsigned which=cmd-ONLINE_OPTION;
        if(confirmed&&which==SO_MENU_MODE&&!prior.mode){
            if((rc=game_online_originals(m->app,t->game)))return rc;
            SoCeg scan;
            if((rc=so_ceg_scan(t->game,&scan,t->job.cancel)))return rc;
            m->ceg=scan.count!=0;
            if(m->ceg&&!t->debug_registers)return SO_RUNTIME;
            if(m->ceg)u->status="online.ceg_env";
            else if(scan.incomplete)u->status="online.scan_hint";
        }
        const char *q=NULL;
        rc=so_menu_change(m,which,confirmed,&q);
        if(rc==1){
            p->confirm=cmd;u->question=q;
            row(u,"online.no",NULL,ONLINE_OPEN);row(u,"online.yes",NULL,ONLINE_YES);return 0;
        }
        if(rc)return rc;
        if((prior.keep&&!m->options.keep)||!m->options.mode){
            /* Revocation must survive failed cleanup and work while reconnecting. */
            rc=online_options(m->owner,m->app,&m->options,1);
            int clean=online_forget(m->app,m->options.mode?NULL:t->game);
            (void)call(context,m->owner,panel_worker,t,t->job.cancel);
            if(rc)goto undo;
            if(clean){options(t);return clean;}
        }else{
            rc=call(context,m->owner,panel_worker,t,t->job.cancel);
            if(rc)goto undo;
            if((rc=online_options(m->owner,m->app,&m->options,1)))goto undo;
        }
        options(t);return 0;
undo:   m->options=prior;return rc;
    }
    if(cmd==ONLINE_WORKSHOP||cmd==ONLINE_FRIENDS){
        if(p->view!=cmd)p->page=0;
        p->view=cmd;p->selected=0;
    }else if(cmd==ONLINE_NEXT){++p->page;p->selected=0;}
    else if(cmd==ONLINE_PREV&&p->page){--p->page;p->selected=0;}
    else if(cmd>=ONLINE_ENTRY&&cmd<ONLINE_ENTRY+ONLINE_PAGE)p->selected=p->ids[cmd-ONLINE_ENTRY];
    memset(p->ids,0,sizeof(p->ids));
    if(p->view==ONLINE_WORKSHOP){
        int fd=so_root(t->job.prefix);
        if(fd<0){u->status="online.prefix";options(t);return 0;}
        close(fd);
        return call(context,m->owner,workshop,t,t->job.cancel);
    }
    if(p->view==ONLINE_FRIENDS)return call(context,m->owner,panel_worker,t,t->job.cancel);
    options(t);return 0;
}
void online_menu(OnlineTask *t,void *context,OnlineCall call)
{
    UiOnline *u=t->out;u->app=t->job.app;u->heading="online.title";
    int rc=command(t,context,call);
    if(rc)u->status=so_message(rc);
    if(!u->count)row(u,"online.back",NULL,ONLINE_OPEN);
}
/* Only a Workshop explicitly created by this feature gets an offline export. */
int online_export(uint64_t owner,uint32_t app,const char *prefix,const char *game,int client)
{
    int fd=so_root(prefix);if(fd<0)return 0;
    int dir=so_dir(fd,SO_APPS "/workshop",0);close(fd);if(dir<0)return 0;
    char marker[48];snprintf(marker,sizeof(marker),".ps5pcgl-%u.items",app);
    int have=so_file(dir,marker);close(dir);if(have<0)return 0;close(have);
    SoWorkshop job={.prefix=prefix,.app=app,.owner=owner};
    char (*files)[STEAMWORKS_PATH_MAX]=memory_calloc(STEAMWORKS_FOUND_MAX,sizeof(*files));
    if(!files)return SO_LIMIT;
    unsigned n=0;int rc=0;
    if(client){strcpy(files[0],STEAMWORKS_CLIENT_DIR "/steamclient.dll");n=1;}
    else if(steamworks_find(game,files,STEAMWORKS_FOUND_MAX,&n))rc=SO_IO;
    for(unsigned i=0;i<n&&!rc;++i){
        char *base=strrchr(files[i],'/');if(base)*base=0;else files[i][0]=0;
        char path[SO_PATH];
        if(snprintf(path,sizeof(path),"%s/%s%ssteam_settings",game,files[i],base?"/":"")>=(int)sizeof(path))rc=SO_LIMIT;
        else rc=so_workshop_export(&job,path);
    }
    memory_free(files);return rc;
}
#endif
