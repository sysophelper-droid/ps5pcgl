/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(steam): Steam Families membership and package intersection | Rodzina Steam i część wspólna z licencjami */
#include "steam_family.h"
#include "steam_native_internal.h"
#include "steam_vdf.h"
#include "diagnostics.h"
#include "net_platform.h"
#include "game_id.h"
#include <stdlib.h>
#include <string.h>
/* Protocol: SteamDatabase/Protobufs, steammessages_familygroups.steamclient.proto.
 * The two queries and the per-app (never per-package) comparison follow ideas in Playden's family_groups and
 * entitled_library (GPL-3.0-or-later). Here both sources and a matching owner are required. No WebAPI. */
#define FAMILY_GROUP_BYTES (64u*1024u)
#define FAMILY_APPS_BYTES (8u*1024u*1024u)
#define FAMILY_PACKAGE_DEPOTS 65536u
enum {FAMILY_OK,FAMILY_NONE,FAMILY_NO_LICENSES,FAMILY_GROUP_ERROR,FAMILY_APPS_ERROR,FAMILY_INVALID,
      FAMILY_LIMIT,FAMILY_PICS_ERROR,FAMILY_CHANGED,FAMILY_SKIPPED};
typedef struct {
    uint32_t id;unsigned char allowed,matched,dlc,invalid;
    char name[CONTRACT_MAX_NAME_UTF8_BYTES+1];
} SharedApp;
typedef struct {
    SteamFamily grants;SharedApp *list;size_t count,capacity,depot_capacity;
    unsigned members,roster,mask;size_t package_apps;uint32_t *apps,*depots;
    uint32_t included,added,hidden,unmatched,filtered,dropped,dlc,bad_apps,bad_packages;
    uint64_t deadline;
} FamilyScan;

static int family_member(FamilyScan *f,uint64_t id,int insert){
    if(!(uint32_t)id||(id>>32)!=(f->grants.player>>32))return -1;
    for(unsigned i=0;i<f->members;++i)if(f->grants.owners[i]==(uint32_t)id)return (int)i;
    if(!insert||f->members>=STEAM_FAMILY_MEMBERS)return -1;
    f->grants.owners[f->members]=(uint32_t)id;return (int)f->members++;
}
static int family_group(FamilyScan *f,SteamSlice body,uint64_t *group){
    SteamReader r;sr_init(&r,body);unsigned fields=0;int absent=0;
    while(sr_next(&r)>0){
        if(r.field==1||r.field==2){
            if(r.wire||(fields&(1u<<r.field)))return FAMILY_INVALID;
            fields|=1u<<r.field;
            if(r.field==1)*group=r.number;else if(r.number>1)return FAMILY_INVALID;else absent=(int)r.number;
        }else if(r.field==8){
            if(r.wire!=2||f->roster)return FAMILY_INVALID;
            SteamReader m;sr_init(&m,r.bytes);f->roster=1;
            while(sr_next(&m)>0)if(m.field==2){
                if(m.wire!=2)return FAMILY_INVALID;
                SteamReader p;sr_init(&p,m.bytes);uint64_t id=0;
                while(sr_next(&p)>0)if(p.field==1){if(id||p.wire!=1||!p.number)return FAMILY_INVALID;id=p.number;}
                unsigned before=f->members;
                if(p.error||family_member(f,id,1)<0||before==f->members)return FAMILY_INVALID;
            }
            if(m.error)return FAMILY_INVALID;
        }
    }
    if(r.error||(*group&&absent))return FAMILY_INVALID;
    if(!*group)return !f->members&&(absent||fields==2)?FAMILY_NONE:FAMILY_INVALID;
    if(family_member(f,f->grants.player,!f->roster)<0)return FAMILY_INVALID;
    return FAMILY_OK;
}
static int shared_app(FamilyScan *f,SteamSlice body,SharedApp *app){
    SteamReader r;sr_init(&r,body);uint64_t type=1,exclude=0;unsigned fields=0,owners=0;
    unsigned before=f->members;
    while(sr_next(&r)>0){
        if(r.field==2){ /* repeated fixed64, also accept packed */
            if(r.wire!=1&&(r.wire!=2||r.bytes.size%8)){app->invalid=1;continue;}
            for(size_t at=0;at<(r.wire==1?8:r.bytes.size);at+=8){
                uint64_t id=r.wire==1?r.number:steam_le32(r.bytes.data+at)|((uint64_t)steam_le32(r.bytes.data+at+4)<<32);
                int i=family_member(f,id,!f->roster);
                if(i<0||(owners&(1u<<i)))app->invalid=1;
                else owners|=1u<<i;
            }
        }else if(r.field==1||r.field==6||r.field==10||r.field==14){
            if((fields&(1u<<r.field))||r.wire!=(r.field==6?2u:0u)){app->invalid=1;continue;}
            fields|=1u<<r.field;
            if(r.field==1&&r.number<=UINT32_MAX)app->id=(uint32_t)r.number;
            if(r.field==10)exclude=r.number;
            if(r.field==14)type=r.number;
            if(r.field==6){
                size_t n=r.bytes.size;if(n>1024||memchr(r.bytes.data,0,n)){app->invalid=1;continue;}
                if(n>=sizeof(app->name))n=sizeof(app->name)-1;
                memcpy(app->name,r.bytes.data,n);app->name[n]=0;
                if(steam_vdf_clean_name(app->name,n<r.bytes.size))app->invalid=1;
            }
        }
    }
    if(r.error)return FAMILY_INVALID;
    if(!app->id||!owners)app->invalid=1;
    if(app->invalid||exclude||!game_id_steam_appid(app->id)||(type!=1&&type!=32)){
        f->members=before;return 0;
    }
    app->dlc=type==32;app->allowed=(unsigned char)owners;
    return 0;
}
static int shared_order(const void *x,const void *y){
    const SharedApp *a=x,*b=y;return a->id<b->id?-1:a->id>b->id;
}
static int family_apps(FamilyScan *f,SteamSlice body){
    SteamReader r;sr_init(&r,body);
    while(sr_next(&r)>0){
        /* Only the per-app owners are evidence. Field 2 of the envelope is undocumented. */
        if(r.field!=1)continue;
        if(r.wire!=2)return FAMILY_INVALID;
        if(f->count==STEAM_FAMILY_APPS)return FAMILY_LIMIT;
        if(f->count==f->capacity){
            size_t n=f->capacity?2*f->capacity:128;if(n>STEAM_FAMILY_APPS)n=STEAM_FAMILY_APPS;
            SharedApp *more=memory_realloc(f->list,n*sizeof(*more));if(!more)return FAMILY_LIMIT;
            f->list=more;f->capacity=n;
        }
        SharedApp *a=f->list+f->count;memset(a,0,sizeof(*a));
        int rc=shared_app(f,r.bytes,a);if(rc)return rc;++f->count;
    }
    if(r.error)return FAMILY_INVALID;
    if(f->count)qsort(f->list,f->count,sizeof(*f->list),shared_order);
    int me=family_member(f,f->grants.player,0);if(me<0)return FAMILY_INVALID;
    for(size_t i=0;i<f->count;++i){
        SharedApp *a=f->list+i;
        /* Discard every occurrence, even if an exclusion follows a good row. */
        if(a->invalid||(i&&a[-1].id==a->id)||(i+1<f->count&&a[1].id==a->id)){
            ++f->bad_apps;a->allowed=0;continue;
        }
        if(!a->allowed){++f->filtered;continue;}
        if(!a->dlc)++f->included;
        if(a->allowed&(1u<<me)){a->allowed=0;if(!a->dlc)++f->hidden;}
    }
    return 0;
}
/* One budget for both services and all package batches, including on demand. */
static unsigned remaining(SteamNative *s,FamilyScan *f,unsigned max){
    if(steam_native_ready(s)||np_milliseconds()>=f->deadline||steam_native_keepalive(s))return 0;
    uint64_t now=np_milliseconds();if(now>=f->deadline)return 0;
    return f->deadline-now<max?(unsigned)(f->deadline-now):max;
}
static int family_query(SteamNative *s,FamilyScan *f){
    unsigned char data[48];SteamWriter w;SteamSlice reply;int result=0;uint64_t group=0;
    sw_init(&w,data,sizeof(data));sw_var(&w,1,s->steamid);sw_var(&w,2,1);
    unsigned ms=remaining(s,f,10000);if(!ms)return FAMILY_GROUP_ERROR;
    int rc=steam_cm_request(s->cm,151,(SteamSlice){data,w.size},"FamilyGroups.GetFamilyGroupForUser#1",ms,&reply,&result);
    if(rc||result!=1)return FAMILY_GROUP_ERROR;
    rc=reply.size>FAMILY_GROUP_BYTES?FAMILY_LIMIT:family_group(f,reply,&group);
    if(rc||s->license_generation!=f->grants.generation)return rc?rc:FAMILY_CHANGED;
    sw_init(&w,data,sizeof(data));sw_fixed(&w,1,group);sw_var(&w,2,0);sw_var(&w,3,1);
    sw_var(&w,7,1);sw_fixed(&w,8,s->steamid); /* include non-games for DLC, filter locally */
    ms=remaining(s,f,20000);if(!ms)return FAMILY_APPS_ERROR;
    rc=steam_cm_request(s->cm,151,(SteamSlice){data,w.size},"FamilyGroups.GetSharedLibraryApps#1",ms,&reply,&result);
    if(rc||result!=1)return FAMILY_APPS_ERROR;
    return reply.size>FAMILY_APPS_BYTES?FAMILY_LIMIT:family_apps(f,reply);
}
static int grant_order(const void *x,const void *y){
    const FamilyGrant *a=x,*b=y;return a->id<b->id?-1:a->id>b->id;
}
static int family_package(void *ctx,uint32_t id,int state,uint64_t change,SteamSlice body){
    FamilyScan *f=ctx;(void)change;size_t n=0,k=0;int64_t billing=-1;
    if(state!=STEAM_PICS_FOUND||steam_kv_package_billing(body,id,f->apps,STEAM_FAMILY_APPS,&n,f->depots,FAMILY_PACKAGE_DEPOTS,&k,&billing)){
        ++f->bad_packages;return 0;
    }
    if(!id||steam_billing_free(billing))return 0;
    if(n>STEAM_FAMILY_PACKAGE_APPS-f->package_apps)return STEAM_IO_LIMIT;
    f->package_apps+=n;
    for(size_t i=0;i<n;++i){
        SharedApp key={.id=f->apps[i]};
        SharedApp *a=bsearch(&key,f->list,f->count,sizeof(*a),shared_order);
        if(a)a->matched|=a->allowed&f->mask;
    }
    SteamFamily *g=&f->grants;
    if(k>STEAM_FAMILY_DEPOTS-g->depot_count)return STEAM_IO_LIMIT;
    if(g->depot_count+k>f->depot_capacity){
        size_t cap=2*(g->depot_count+k);if(cap>STEAM_FAMILY_DEPOTS)cap=STEAM_FAMILY_DEPOTS;
        FamilyGrant *more=memory_realloc(g->depots,cap*sizeof(*more));if(!more)return STEAM_IO_LIMIT;
        g->depots=more;f->depot_capacity=cap;
    }
    for(size_t i=0;i<k;++i)g->depots[g->depot_count++]=(FamilyGrant){f->depots[i],f->mask,0,0};
    return 0;
}
static int family_packages(SteamNative *s,FamilyScan *f,const uint32_t *personal,size_t count){
    SteamFamily *g=&f->grants;
    if(!s->foreign_count)return FAMILY_NO_LICENSES;
    if(!f->included)return 0;
    f->apps=memory_alloc(STEAM_FAMILY_APPS*sizeof(uint32_t));f->depots=memory_alloc(FAMILY_PACKAGE_DEPOTS*sizeof(uint32_t));
    if(!f->apps||!f->depots)return FAMILY_LIMIT;
    /* Never keep a pointer into the notification across a pump. One owner's
     * packages per batch: the same package may have another access token. */
    for(size_t at=0;at<s->foreign_count;){
        unsigned ms=remaining(s,f,15000);if(!ms)return FAMILY_LIMIT;
        uint32_t ids[STEAM_PICS_BATCH],owner=s->foreign[at].owner;uint64_t tokens[STEAM_PICS_BATCH];size_t n=0;
        while(at<s->foreign_count&&s->foreign[at].owner==owner&&n<STEAM_PICS_BATCH){
            ids[n]=s->foreign[at].id;tokens[n++]=s->foreign[at++].token;
        }
        int member=family_member(f,(s->steamid&~UINT64_C(0xffffffff))|owner,0),rc=0;
        if(member>=0){f->mask=1u<<member;rc=steam_pics_family(s,ids,tokens,n,family_package,f,ms);}
        steam_secure_zero(tokens,sizeof(tokens));
        if(g->generation!=s->license_generation)return FAMILY_CHANGED;
        if(rc)return rc==STEAM_IO_LIMIT?FAMILY_LIMIT:FAMILY_PICS_ERROR;
    }
    if(g->depot_count)qsort(g->depots,g->depot_count,sizeof(*g->depots),grant_order);
    size_t kept=0;
    for(size_t i=0;i<g->depot_count;++i){
        if(kept&&g->depots[kept-1].id==g->depots[i].id)g->depots[kept-1].owners|=g->depots[i].owners;
        else g->depots[kept++]=g->depots[i];
    }
    g->depot_count=kept;g->apps=memory_alloc(f->count*sizeof(*g->apps));if(!g->apps)return FAMILY_LIMIT;
    for(size_t i=0;i<f->count;++i){
        SharedApp *a=f->list+i;
        if(!a->dlc&&a->allowed&&steam_sorted_has(personal,count,a->id)){
            ++f->hidden;a->matched=0;continue;
        }
        if(a->dlc&&a->allowed){++f->dlc;g->apps[g->count++]=(FamilyGrant){a->id,a->allowed,1,a->matched};}
        else if(a->matched)g->apps[g->count++]=(FamilyGrant){a->id,a->matched,0,a->matched};
        else if(a->allowed)++f->unmatched;
    }
    return 0;
}
/* Own records are already classified and complete. Merge backwards so a full
 * catalog, even one whose largest IDs are personal, can only lose family games. */
static int family_merge(MetadataSnapshot *c,SteamArtwork **artwork,FamilyScan *f){
    size_t n=0;
    for(size_t i=0;i<f->count;++i){
        SharedApp *a=f->list+i;if(a->dlc||!a->matched)continue;
        if(c->count+n>=CONTRACT_MAX_LIBRARY_GAMES){++f->dropped;continue;}
        f->list[n++]=*a;
    }
    if(!n)return 0;
    size_t total=c->count+n;
    SteamArtwork *art=memory_realloc(*artwork,total*sizeof(*art));if(!art)return FAMILY_LIMIT;
    *artwork=art;ContractApp *apps=memory_realloc(c->apps,total*sizeof(*apps));if(!apps)return FAMILY_LIMIT;
    c->apps=apps;f->added=(uint32_t)n;
    for(size_t i=c->count,k=total;n;){
        --k;
        if(i&&apps[i-1].appid>f->list[n-1].id){--i;apps[k]=apps[i];art[k]=art[i];continue;}
        SharedApp *a=f->list+ --n;
        apps[k]=(ContractApp){.appid=a->id,.entitlement=CONTRACT_FAMILY,.source_type="game"};
        strcpy(apps[k].name,a->name);
        art[k]=(SteamArtwork){.appid=a->id,.path="library_600x900.jpg"};
    }
    c->count=total;return 0;
}
int steam_family_sync(SteamNative *s,MetadataSnapshot *out,SteamArtwork **artwork,const uint32_t *personal){
    FamilyScan f={.deadline=np_milliseconds()+60000,.grants={.player=s->steamid,.generation=s->license_generation}};
    int status=out&&!artwork?FAMILY_SKIPPED:family_query(s,&f);
    if(status!=FAMILY_SKIPPED)steam_cm_forget_reply(s->cm);
    if(!status&&s->license_generation==f.grants.generation){
        status=s->foreign_limit?FAMILY_LIMIT:family_packages(s,&f,personal,out?out->count:s->owned_pkg_app_count);
        /* A later PICS failure cannot undo an explicit exclusion in a valid
         * answer. This short-lived list only narrows cache retention. */
        if(out&&status>FAMILY_NO_LICENSES){
            out->family_allowed=memory_alloc((f.count?f.count:1)*sizeof(uint32_t));
            if(out->family_allowed)for(size_t i=0;i<f.count;++i)
                if(!f.list[i].dlc&&f.list[i].allowed)out->family_allowed[out->family_allowed_count++]=f.list[i].id;
        }
    }
    if(steam_native_ready(s)||s->license_generation!=f.grants.generation||s->steamid!=f.grants.player)status=FAMILY_CHANGED;
    if(!status&&out)status=family_merge(out,artwork,&f);
    steam_family_clear(&s->family);
    if(status<=FAMILY_NO_LICENSES){f.grants.ready=1;s->family=f.grants;f.grants=(SteamFamily){0};}
    const uint32_t values[]={(uint32_t)status,(uint32_t)f.count,f.included,f.added,f.hidden,(uint32_t)s->foreign_count,
                            f.filtered,f.unmatched,f.dropped,f.dlc};
    for(unsigned i=0;i<sizeof(values)/sizeof(*values);++i)diag_emit(DIAG_CATALOG_BREAKDOWN,70+(int)i,(int)values[i]);
    diag_emit(DIAG_CATALOG_BREAKDOWN,81,(int)f.bad_apps);
    diag_emit(DIAG_CATALOG_BREAKDOWN,82,(int)f.bad_packages);
    memory_free(f.list);memory_free(f.apps);memory_free(f.depots);steam_family_clear(&f.grants);
    if(!out&&status>FAMILY_NO_LICENSES&&s->status.state==3&&steam_cm_broken(s->cm))steam_native_interrupt(s);
    return status>FAMILY_NO_LICENSES?STEAM_IO_ERROR:0;
}
int steam_family_refresh(SteamNative *s){
    if(s->family.ready&&s->family.generation==s->license_generation&&s->family.player==s->steamid)return 0;
    if(!s->foreign_count&&!s->foreign_limit)return 0;
    return steam_family_sync(s,NULL,NULL,s->owned_pkg_apps);
}
