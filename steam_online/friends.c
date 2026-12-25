/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(steam): Friends, presence and lobby requests | Znajomi, widoczność i zaproszenia */
#include "internal.h"
struct SoFriends {
    uint64_t owner;
    size_t count;
    unsigned sent,listed;
    SoFriend people[SO_MAX_FRIENDS];
};
SoFriends *so_friends_create(uint64_t owner)
{
    if(!so_person(owner))return NULL;
    SoFriends *f=memory_calloc(1,sizeof(*f));if(f)f->owner=owner;
    return f;
}
void so_friends_destroy(SoFriends *f)
{
    if(f){steam_secure_zero(f,sizeof(*f));memory_free(f);}
}
const SoFriend *so_friends_list(const SoFriends *f,size_t *count)
{
    if(count)*count=f&&f->listed?f->count:0;
    return f&&f->listed?f->people:NULL;
}
static size_t index_of(const SoFriends *f,uint64_t id)
{
    size_t a=0,b=f->count;
    while(a<b){size_t i=(a+b)/2;if(f->people[i].id<id)a=i+1;else b=i;}
    return a;
}
static int relation(SoFriends *f,uint64_t id,uint64_t rel)
{
    if(!so_person(id)||id==f->owner)return 0;
    size_t i=index_of(f,id);
    SoFriend *p=f->people+i;
    if(i<f->count&&p->id==id){
        if(rel!=3){
            memmove(p,p+1,(--f->count-i)*sizeof(*p));
            memset(f->people+f->count,0,sizeof(*p));
        }
    }else if(rel==3){
        if(f->count==SO_MAX_FRIENDS)return SO_LIMIT;
        memmove(p+1,p,(f->count-i)*sizeof(*p));++f->count;
        *p=(SoFriend){.id=id,.pending=1};
    }
    return 0;
}
static int persona(SoFriends *f,uint64_t id,unsigned flags,SteamSlice msg)
{
    size_t index=index_of(f,id);if(index==f->count||f->people[index].id!=id)return 0;
    SoFriend *p=f->people+index;
    uint64_t state=0,app=0,game=0,lobby=0;
    char name[257]={0},title[257]={0};SteamSlice avatar={0};
    int a=sr_u64(msg,2,&state),b=sr_u64(msg,3,&app),c=sr_u64(msg,56,&game),d=sr_u64(msg,73,&lobby);
    int e=sr_string(msg,15,name,sizeof(name)),g=sr_string(msg,55,title,sizeof(title)),h=sr_slice(msg,31,&avatar);
    if(a<0||b<0||c<0||d<0||e<0||g<0||h<0||state>UINT32_MAX||app>UINT32_MAX||
       steam_vdf_clean_name(name,0)||steam_vdf_clean_name(title,0))return SO_FORMAT;
    if((flags&1)||a)p->state=(uint32_t)state;
    if(e)strcpy(p->name,name);
    if((flags&16)||h){
        if(avatar.size==20)memcpy(p->avatar,avatar.data,20);else memset(p->avatar,0,20);
    }
    if((flags&(16|256))||b||c||d||g){
        if(!app&&!(game&0xff000000))app=game&0xffffff;
        p->app=(uint32_t)app;p->lobby=app?lobby:0;strcpy(p->game,title);
    }
    return 0;
}
int so_friends_event(SoFriends *f,uint64_t owner,unsigned kind,SteamSlice msg)
{
    if(!f||owner!=f->owner)return SO_AUTH;
    if(kind!=766&&kind!=767)return 0;
    uint64_t flags=0;
    if(msg.size>STEAM_MESSAGE_LIMIT||sr_u64(msg,1,&flags)<0||flags>UINT32_MAX||(kind==767&&flags>1))return SO_FORMAT;
    /* Relations are atomic. Independent persona records can be malformed. */
    SoFriends *next=memory_alloc(sizeof(*next));
    if(!next)return SO_LIMIT;
    size_t bytes=offsetof(SoFriends,people)+(kind==767&&!flags?0:f->count)*sizeof(SoFriend);
    memcpy(next,f,bytes);
    if(kind==767&&!flags){next->count=0;next->listed=1;}
    SteamReader r;sr_init(&r,msg);int rc=0;unsigned items=0;
    while(sr_next(&r)>0){
        if(r.field!=2)continue;
        uint64_t id=0,rel=0;
        if(++items>2*SO_MAX_FRIENDS){rc=SO_LIMIT;break;}
        if(r.wire!=2||sr_u64(r.bytes,1,&id)!=1||!id){
            if(kind==766)continue;
            rc=SO_FORMAT;break;
        }
        if(kind==767){
            if(sr_u64(r.bytes,2,&rel)<0){rc=SO_FORMAT;break;}
            rc=relation(next,id,rel);
        }else (void)persona(next,id,(unsigned)flags,r.bytes);
        if(rc)break;
    }
    if(r.error)rc=SO_FORMAT;
    if(!rc){
        if(f->count>next->count)steam_secure_zero(f->people+next->count,(f->count-next->count)*sizeof(SoFriend));
        memcpy(f,next,offsetof(SoFriends,people)+next->count*sizeof(SoFriend));
    }
    size_t dirty=offsetof(SoFriends,people)+next->count*sizeof(SoFriend);
    steam_secure_zero(next,dirty>bytes?dirty:bytes);memory_free(next);return rc;
}
int so_friends_flush(SoFriends *f,SteamNative *s,int opted_in,int invisible)
{
    if(!opted_in)return 0;
    if(!f||!s||s->steamid!=f->owner||steam_native_ready(s))return SO_AUTH;
    unsigned persona_state=invisible?7:1;
    unsigned char data[1024];SteamWriter w;
    if(f->sent!=persona_state){
        sw_init(&w,data,sizeof(data));sw_var(&w,1,persona_state);
        if(steam_cm_send(s->cm,716,(SteamSlice){data,w.size},0,NULL))return SO_NET;
        f->sent=persona_state;
    }
    for(size_t i=0;i<f->count;){
        size_t start=i;unsigned sent=0;
        sw_init(&w,data,sizeof(data));sw_var(&w,1,1|2|16|256|4096);
        for(;i<f->count&&sent<100;++i)if(f->people[i].pending){sw_fixed(&w,2,f->people[i].id);++sent;}
        if(!sent)break;
        if(w.error||steam_cm_send(s->cm,815,(SteamSlice){data,w.size},0,NULL))return SO_NET;
        for(size_t k=start;k<i;++k)f->people[k].pending=0;
    }
    return 0;
}
static const SoFriend *known(const SoFriends *f,uint64_t id)
{
    size_t i=index_of(f,id);
    return i<f->count&&f->people[i].id==id?f->people+i:NULL;
}
int so_social(const SoFriends *f,uint64_t owner,uint32_t app,const SoSocial *request,char *out,size_t cap)
{
    if(!out||!cap||!request)return SO_FORMAT;
    out[0]=0;
    if(!request->count&&!request->join_friend)return 0;
    if(!f||!f->listed||owner!=f->owner||request->count>SO_INVITES)return SO_AUTH;
    if(request->join_friend){
        const SoFriend *p=known(f,request->join_friend);
        if(!p||p->app!=app||!p->lobby||!p->state)return SO_CONFLICT;
        if(snprintf(out,cap,"connect_lobby=%" PRIu64 "\n",p->lobby)>=(int)cap)return SO_LIMIT;
    }
    for(unsigned i=0;i<request->count;++i){
        uint64_t id=request->invites[i];
        if(!known(f,id))return SO_AUTH;
        unsigned j=0;while(j<i&&request->invites[j]!=id)++j;
        if(j!=i)continue;
        size_t n=strlen(out);
        if(snprintf(out+n,cap-n,"invite=%" PRIu64 "\n",id)>=(int)(cap-n))return SO_LIMIT;
    }
    return 0;
}
