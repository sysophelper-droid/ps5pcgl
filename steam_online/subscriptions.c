/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(steam): Workshop subscriptions on the active CM | Subskrypcje Workshop w bieżącej sesji CM */
#include "workshop_internal.h"
#include "steam_depot.h"

static int depot(void *ctx,int event,const SteamVdfNode *n)
{
    if(event==STEAM_VDF_VALUE&&n->depth==2&&steam_vdf_key(n->path[1],"depots")&&steam_vdf_key(n->key,"workshopdepot")){
        uint64_t d;if(n->truncated||so_number(n->value,&d)||d>UINT32_MAX)return -1;
        if(d)*(uint32_t *)ctx=(uint32_t)d;
    }
    return 0;
}
static int detail(SoSubscriptions *list,SteamSlice msg)
{
    SoItem v={0};uint64_t result=1,app=0,type=0,banned=0,updated=0;
    SteamSlice title={0};int legacy;
    if(sr_u64(msg,1,&result)<0||sr_u64(msg,2,&v.id)!=1||!v.id)return SO_FORMAT;
    if(result==9)return 0;
    if(result!=1||sr_u64(msg,5,&app)<0||sr_u64(msg,34,&type)<0)return SO_FORMAT;
    if(type||(app&&app!=list->app))return 0;
    if(sr_u64(msg,3,&v.author)<0||sr_u64(msg,8,&v.bytes)<0||sr_u64(msg,14,&v.manifest)<0||
       sr_u64(msg,20,&updated)<0||updated>UINT32_MAX||sr_u64(msg,28,&banned)<0||
       sr_slice(msg,16,&title)<0||sr_string(msg,7,v.filename,sizeof(v.filename))<0||
       (legacy=sr_string(msg,10,v.url,sizeof(v.url)))<0)return SO_FORMAT;
    if(title.size){
        if(memchr(title.data,0,title.size))return SO_FORMAT;
        memcpy(v.title,title.data,title.size>256?256:title.size);
        if(steam_vdf_clean_name(v.title,title.size>256))return SO_FORMAT;
    }
    v.banned=!!banned;v.updated=(uint32_t)updated;v.legacy=legacy&&v.url[0];
    for(unsigned i=0;i<list->count;++i)if(list->items[i].id==v.id)return SO_FORMAT;
    if(list->count==SO_ITEMS)return SO_LIMIT;
    list->items[list->count++]=v;return 0;
}
/* complete is latched false across all subsequent pages on any anomaly. */
int so_page(SoSubscriptions *list,SteamSlice msg)
{
    uint64_t total=0;unsigned got=0;
    if(!list||msg.size>STEAM_MESSAGE_LIMIT)return SO_FORMAT;
    int present=sr_u64(msg,1,&total);
    if(present<0||total>UINT32_MAX)return SO_FORMAT;
    if(list->pages&&total!=list->total)list->complete=0;
    if(total>list->total)list->total=(unsigned)total;
    SteamReader r;sr_init(&r,msg);
    while(sr_next(&r)>0)if(r.field==3){
        if(!present||++got>100||r.wire!=2)return SO_FORMAT;
        if(detail(list,r.bytes))list->complete=0;
    }
    if(r.error)return SO_FORMAT;
    list->received+=got;++list->pages;
    if(list->received>list->total||(!got&&list->received<list->total))list->complete=0;
    return 0;
}
void so_subscriptions_free(SoSubscriptions *list)
{
    if(list){steam_secure_zero(list,sizeof(*list));memory_free(list);}
}
int so_subscriptions(SteamNative *s,uint32_t app,SoSubscriptions **out)
{
    if(!out)return SO_FORMAT;
    *out=NULL;
    if(!s||!game_id_steam_appid(app)||steam_native_ready(s)||!so_person(s->steamid)||steam_native_owns_app(s,app)!=1)return SO_AUTH;
    SoSubscriptions *l=memory_calloc(1,sizeof(*l));if(!l)return SO_LIMIT;
    l->app=l->depot=app;l->owner=s->steamid;l->complete=1;
    unsigned char *vdf=NULL;size_t bytes=0;
    int rc=steam_native_app_info_text_ex(s,app,&vdf,&bytes,1);
    if(!rc&&steam_vdf_walk((SteamSlice){vdf,bytes},128,depot,&l->depot))rc=SO_FORMAT;
    memory_free(vdf);
    for(unsigned page=1;!rc&&page<=10;++page){
        unsigned char buf[128];SteamWriter w;int result=0;SteamSlice reply={0};
        sw_init(&w,buf,sizeof(buf));
        sw_fixed(&w,1,l->owner);sw_var(&w,2,app);sw_var(&w,4,page);sw_var(&w,5,100);
        sw_string(&w,6,"mysubscriptions");sw_var(&w,19,0);sw_var(&w,21,0);sw_var(&w,24,0);
        if(so_stop(s->cancelled)){rc=SO_CANCEL;break;}
        if(w.error||steam_native_keepalive(s)||steam_cm_request(s->cm,151,(SteamSlice){buf,w.size},
            "PublishedFile.GetUserFiles#1",20000,&reply,&result)){
            if(s->cm&&steam_cm_broken(s->cm))steam_native_interrupt(s);
            rc=SO_NET;break;
        }
        unsigned previous=l->received;
        rc=result==1?so_page(l,reply):SO_AUTH;
        steam_cm_forget_reply(s->cm);
        if(l->received==previous||l->received>=l->total)break;
    }
    if(rc||s->steamid!=l->owner){so_subscriptions_free(l);return rc?rc:SO_AUTH;}
    if(l->received!=l->total)l->complete=0;
    *out=l;return 0;
}
