/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(steam): Steam licenses, PICS app info and playtime into the library | Licencje Steam, informacje PICS i czas gry do biblioteki */
#include "steam_native_internal.h"
#include "steam_family.h"
#include "steam_vdf.h"
#include "steam_artwork.h"
#include "memory_budget.h"
#include "net_platform.h"
#include "diagnostics.h"
#include "game_id.h"
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <stdlib.h>

#define BATCH 64u
#define TOKEN_BATCH 64u
#define ID_SLOTS 65536u
/* No partially downloaded PICS result becomes a visible library. */
typedef struct {
    SteamNative *session;
    unsigned generation;
    uint32_t *ids, *set;
    size_t count;
    ContractApp *apps;
    SteamArtwork *artwork;SteamPlaytime *times;
    uint32_t requested[TOKEN_BATCH];
    uint64_t tokens[TOKEN_BATCH];
    unsigned char seen[TOKEN_BATCH];
    size_t requested_count,offset;
    int packages,transport_failed;
    /* catalog.breakdown only: origin bits per hash slot / per sorted app, oslist windows per app, package billing classes. */
    unsigned char *origin_slots,*origin,mark;signed char *windows;uint32_t billing[3];
} Catalog;
static int current(Catalog *c){
    if(c->session->cancelled&&atomic_load(c->session->cancelled))return STEAM_IO_CANCELLED;
    if(c->session->logged_on!=1||c->session->license_generation!=c->generation)return STEAM_IO_PROTOCOL;
    return steam_native_keepalive(c->session);
}
static int position(const Catalog *c,uint64_t id){
    if(id>UINT32_MAX)return -1;
    for(size_t i=0;i<c->requested_count;++i)if(c->requested[i]==id)return (int)i;
    return -1;
}
static int claim(Catalog *c,uint64_t id){int p=position(c,id);if(p<0||c->seen[p])return -1;c->seen[p]=1;return p;}
static int insert_id(Catalog *c,uint32_t id){
    if(!id)return STEAM_IO_PROTOCOL;if(!game_id_steam_appid(id))return 0;   /* AppID >= 2^28: no game id (DESIGN_H 1.2), left out */
    size_t at=((uint64_t)id*2654435761u)&(ID_SLOTS-1);
    while(c->set[at]&&c->set[at]!=id)at=(at+1)&(ID_SLOTS-1);
    if(c->origin_slots)c->origin_slots[at]|=c->mark;
    if(c->set[at])return 0;if(c->count==CONTRACT_MAX_LIBRARY_GAMES)return STEAM_IO_LIMIT;
    c->set[at]=id;c->ids[c->count++]=id;return 0;
}
static void sift(uint32_t *ids,size_t n,size_t root){
    for(;;){size_t child=root*2+1;if(child>=n)return;if(child+1<n&&ids[child]<ids[child+1])++child;
        if(ids[root]>=ids[child])return;uint32_t tmp=ids[root];ids[root]=ids[child];ids[child]=tmp;root=child;}
}
static void sort_ids(uint32_t *ids,size_t n){for(size_t i=n/2;i>0;--i)sift(ids,n,i-1);for(size_t i=n;i>1;--i){uint32_t tmp=ids[0];ids[0]=ids[i-1];ids[i-1]=tmp;sift(ids,i-1,0);}}
static int app_index(const Catalog *c,uint32_t id){size_t lo=0,hi=c->count;while(lo<hi){size_t mid=lo+(hi-lo)/2;if(c->ids[mid]<id)lo=mid+1;else hi=mid;}return lo<c->count&&c->ids[lo]==id?(int)lo:-1;}
/* Repeated uint32 accepts both protobuf encodings. Unrequested and repeated IDs
 * fail the whole transaction, including across multipart responses. */
typedef int (*IDVisitor)(Catalog *,uint64_t);
static int visit_ids(Catalog *c,const SteamReader *field,IDVisitor visitor){
    if(field->wire==0)return visitor(c,field->number);
    if(field->wire!=2)return STEAM_IO_PROTOCOL;
    size_t at=0;while(at<field->bytes.size){uint64_t id=0;unsigned shift=0;int done=0;
        while(at<field->bytes.size&&shift<35){unsigned char b=field->bytes.data[at++];id|=(uint64_t)(b&127)<<shift;if(!(b&128)){done=1;break;}shift+=7;}
        if(!done||id>UINT32_MAX)return STEAM_IO_PROTOCOL;int rc=visitor(c,id);if(rc)return rc;
    }return 0;
}
static int unknown(Catalog *c,uint64_t id){
    if(c->packages||claim(c,id)<0){diag_emit(DIAG_STEAM_FAILED,16,c->packages?1:2);return STEAM_IO_PROTOCOL;}
    return 0; /* Explicit unknown app keeps a missing name/type, never a fake title. */
}
static int product_part(void *ctx,SteamSlice body){
    Catalog *c=ctx;SteamReader r;sr_init(&r,body);int rc=current(c);if(rc)return rc;
    while(sr_next(&r)>0){
        if(r.field==(c->packages?4u:2u)){rc=visit_ids(c,&r,unknown);if(rc)return rc;}
        else if(r.field==(c->packages?3u:1u)){
            uint64_t id=0,missing=0;SteamSlice buffer={0};
            if(r.wire!=2||sr_u64(r.bytes,1,&id)!=1||sr_u64(r.bytes,3,&missing)<0||sr_slice(r.bytes,5,&buffer)<0)return STEAM_IO_PROTOCOL;
            int p=claim(c,id);if(p<0){diag_emit(DIAG_STEAM_FAILED,16,2);return STEAM_IO_PROTOCOL;}
            if(c->packages){
                if(missing||!buffer.size){diag_emit(DIAG_STEAM_FAILED,16,missing?3:4);return STEAM_IO_PROTOCOL;}
                uint32_t *package_ids=memory_alloc(CONTRACT_MAX_LIBRARY_GAMES*sizeof(uint32_t));if(!package_ids)return STEAM_IO_LIMIT;size_t count=0;
                int64_t billing=-1;rc=steam_kv_package_billing(buffer,(uint32_t)id,package_ids,CONTRACT_MAX_LIBRARY_GAMES,&count,NULL,0,NULL,&billing)?STEAM_IO_PROTOCOL:0;
                int free_billing=steam_billing_free(billing);++c->billing[billing<0?2:free_billing?0:1];c->mark=!id?STEAM_ORIGIN_SUB0:STEAM_ORIGIN_OTHER|(free_billing?STEAM_ORIGIN_FREE:STEAM_ORIGIN_PAID);
                if(rc){diag_emit(DIAG_STEAM_FAILED,16,5);diag_emit(DIAG_STEAM_RESULT,(int)buffer.data[0],(int)buffer.size);}
                for(size_t i=0;!rc&&i<count;++i)rc=insert_id(c,package_ids[i]);memory_free(package_ids);if(rc)return rc;
            }else if(buffer.size){
                if(steam_vdf_app_os(buffer,&c->apps[c->offset+(size_t)p],c->artwork[c->offset+(size_t)p].path,c->windows?&c->windows[c->offset+(size_t)p]:NULL)){diag_emit(DIAG_STEAM_FAILED,16,6);return STEAM_IO_PROTOCOL;}
            }else if(!missing)return STEAM_IO_PROTOCOL;
        }
    }
    uint64_t pending=0;if(r.error||sr_u64(body,6,&pending)<0||pending>1)return STEAM_IO_PROTOCOL;
    if(pending)return 0;
    /* response_pending is not a completeness marker for a CM request. Steam
     * can omit it on an individual product response. Account for every ID. */
    for(size_t i=0;i<c->requested_count;++i)if(!c->seen[i])return 0;
    return 1;
}
static int denied_token(Catalog *c,uint64_t id){return claim(c,id)<0?STEAM_IO_PROTOCOL:0;}
static int access_tokens(Catalog *c){
    unsigned char data[TOKEN_BATCH*8];SteamWriter w;sw_init(&w,data,sizeof(data));memset(c->seen,0,sizeof(c->seen));memset(c->tokens,0,sizeof(c->tokens));
    for(size_t i=0;i<c->requested_count;++i)sw_var(&w,2,c->requested[i]);SteamSlice reply;int result;
    int rc=current(c);if(!rc)rc=steam_cm_request(c->session->cm,8905,(SteamSlice){data,w.size},NULL,20000,&reply,&result);if(rc)return rc;
    SteamReader r;sr_init(&r,reply);
    while(sr_next(&r)>0){
        if(r.field==3){uint64_t id=0,token=0;if(r.wire!=2||sr_u64(r.bytes,1,&id)!=1||sr_u64(r.bytes,2,&token)!=1)return STEAM_IO_PROTOCOL;int p=claim(c,id);if(p<0)return STEAM_IO_PROTOCOL;c->tokens[p]=token;}
        else if(r.field==4){rc=visit_ids(c,&r,denied_token);if(rc)return rc;}
    }
    if(r.error)return STEAM_IO_PROTOCOL;
    for(size_t i=0;i<c->requested_count;++i)if(!c->seen[i])return STEAM_IO_PROTOCOL;
    return 0;
}
static int product_request(Catalog *c,const uint64_t *tokens){
    unsigned char data[BATCH*32],entry[32];SteamWriter w,e;sw_init(&w,data,sizeof(data));memset(c->seen,0,sizeof(c->seen));
    for(size_t i=0;i<c->requested_count;++i){sw_init(&e,entry,sizeof(entry));sw_var(&e,1,c->requested[i]);if(tokens&&tokens[i])sw_var(&e,2,tokens[i]);sw_bytes(&w,c->packages?1:2,entry,e.size);}
    int rc=current(c);if(!rc)rc=w.error?STEAM_IO_LIMIT:steam_cm_stream(c->session->cm,8903,(SteamSlice){data,w.size},product_part,c,30000);return rc;
}
/* Time is optional. A failed time request never discards otherwise complete
 * entitlements; malformed/duplicate minutes are not silently treated as zero. */
static int playtime(Catalog *c){
    unsigned char request[8];SteamWriter w;sw_init(&w,request,sizeof(request));sw_var(&w,1,0);SteamSlice reply;int result;
    int rc=current(c);if(!rc){rc=steam_cm_request(c->session->cm,151,(SteamSlice){request,w.size},"Player.ClientGetLastPlayedTimes#1",20000,&reply,&result);c->transport_failed=rc&&rc!=STEAM_IO_CANCELLED;}if(rc||result!=1)return rc?rc:STEAM_IO_ERROR;
    if(c->session->foreign_count)c->times=memory_calloc(ID_SLOTS,sizeof(*c->times));
    uint32_t *ids=memory_calloc(ID_SLOTS,sizeof(uint32_t));if(!ids)return STEAM_IO_LIMIT;SteamReader r;sr_init(&r,reply);size_t count=0;
    while(sr_next(&r)>0)if(r.field==1){uint64_t id=0,minutes=0;if(++count>CONTRACT_MAX_LIBRARY_GAMES||r.wire!=2||sr_u64(r.bytes,1,&id)!=1||!id||id>INT32_MAX){rc=STEAM_IO_PROTOCOL;break;}
        int has=sr_u64(r.bytes,4,&minutes);if(has<0||minutes>INT32_MAX){rc=STEAM_IO_PROTOCOL;break;}
        size_t at=(id*2654435761u)&(ID_SLOTS-1);while(ids[at]&&ids[at]!=id)at=(at+1)&(ID_SLOTS-1);if(ids[at]){rc=STEAM_IO_PROTOCOL;break;}ids[at]=(uint32_t)id;
        if(c->times)c->times[at]=(SteamPlaytime){(uint32_t)id,has?(uint32_t)minutes:UINT32_MAX};
        int index=app_index(c,(uint32_t)id);if(index>=0&&has){c->apps[index].has_playtime=1;c->apps[index].playtime_minutes=(uint32_t)minutes;}
    }
    if(r.error)rc=STEAM_IO_PROTOCOL;memory_free(ids);return rc;
}
/* Variant B (docs/research/STEAM_GAME_COUNT.md section 7): Player.GetOwnedGames#1 like the profile "Games" page -
 * steamid, include_appinfo false, include_played_free_games true, include_free_sub false, skip_unvetted_apps true.
 * Optional like playtime: any failure leaves *list NULL and the catalog falls back. Entries <= STEAM_OWNED_MAX, reply
 * <= STEAM_OWNED_REPLY_LIMIT; zero, oversized or repeated AppIDs reject the whole list. 0 ok, else the query code. */
static int owned_games(Catalog *c,uint32_t **list,size_t *count,uint32_t *reported){
    *list=NULL;*count=0;*reported=0;if(c->transport_failed)return 4;
    unsigned char request[32];SteamWriter w;sw_init(&w,request,sizeof(request));sw_var(&w,1,c->session->steamid);sw_var(&w,2,0);sw_var(&w,3,1);sw_var(&w,5,0);sw_var(&w,6,1);SteamSlice reply;int result=0;
    int rc=w.error?STEAM_IO_LIMIT:current(c);if(!rc){rc=steam_cm_request(c->session->cm,151,(SteamSlice){request,w.size},"Player.GetOwnedGames#1",20000,&reply,&result);if(rc&&rc!=STEAM_IO_CANCELLED)c->transport_failed=1;}
    if(rc)return 2;if(result!=1)return 1;if(reply.size>STEAM_OWNED_REPLY_LIMIT)return 3;
    uint32_t *ids=memory_alloc(STEAM_OWNED_MAX*sizeof(uint32_t));if(!ids)return 3;size_t n=0;uint64_t total=0;SteamReader r;sr_init(&r,reply);int bad=sr_u64(reply,1,&total)<0||total>STEAM_OWNED_MAX;
    while(!bad&&sr_next(&r)>0)if(r.field==2){uint64_t id=0;if(n==STEAM_OWNED_MAX||r.wire!=2||sr_u64(r.bytes,1,&id)!=1||!id||id>INT32_MAX){bad=1;break;}ids[n++]=(uint32_t)id;}
    if(r.error)bad=1;if(!bad){sort_ids(ids,n);for(size_t i=1;i<n;++i)if(ids[i]==ids[i-1]){bad=1;break;}}
    if(bad){memory_free(ids);return 3;}*list=ids;*count=n;*reported=(uint32_t)total;return 0;
}
int steam_sorted_has(const uint32_t *list,size_t n,uint32_t id){size_t lo=0,hi=n;while(lo<hi){size_t mid=lo+(hi-lo)/2;if(list[mid]<id)lo=mid+1;else hi=mid;}return lo<n&&list[lo]==id;}
/* B3 (docs/PLAYTIME.md "Czas gry po sesji"): the light read after a session - only the games played since `since`
 * (min_last_played), usually one entry instead of the whole account. Entries without playtime_forever are skipped (no
 * data is not zero); past capacity they are skipped too. Duplicates are detected among the kept entries. */
int steam_native_playtime_since(SteamNative *s,uint32_t since,SteamPlaytime *out,size_t capacity,size_t *count){
    if(!s||!out||!count||!capacity)return STEAM_IO_PROTOCOL;*count=0;int rc=steam_native_ready(s);if(rc)return rc;
    unsigned char request[16];SteamWriter w;sw_init(&w,request,sizeof(request));sw_var(&w,1,since);SteamSlice reply;int result=0;
    rc=w.error?STEAM_IO_LIMIT:steam_cm_request(s->cm,151,(SteamSlice){request,w.size},"Player.ClientGetLastPlayedTimes#1",20000,&reply,&result);
    if(rc){if(rc!=STEAM_IO_CANCELLED)steam_native_interrupt(s);return rc;}if(result!=1)return STEAM_IO_ERROR;
    SteamReader r;sr_init(&r,reply);size_t seen=0,n=0;
    while(sr_next(&r)>0)if(r.field==1){uint64_t id=0,minutes=0;if(++seen>CONTRACT_MAX_LIBRARY_GAMES||r.wire!=2||sr_u64(r.bytes,1,&id)!=1||!id||id>INT32_MAX){rc=STEAM_IO_PROTOCOL;break;}
        int has=sr_u64(r.bytes,4,&minutes);if(has<0||minutes>INT32_MAX){rc=STEAM_IO_PROTOCOL;break;}
        size_t i;for(i=0;i<n&&out[i].appid!=id;++i){}if(i<n){rc=STEAM_IO_PROTOCOL;break;}
        if(has==1&&n<capacity)out[n++]=(SteamPlaytime){(uint32_t)id,(uint32_t)minutes};
    }
    if(r.error)rc=STEAM_IO_PROTOCOL;if(rc){memset(out,0,capacity*sizeof(*out));return rc;}*count=n;return 0;
}
/* O13: aggregate completed phases only. steam.result accepts at most 8388608. */
static void catalog_time(int phase,uint64_t ms)
{
    diag_emit(DIAG_STEAM_RESULT,phase,(int)(ms>8388608u?8388608u:ms));
}
int steam_native_catalog(SteamNative *s,MetadataSnapshot *out){
    if(!s||!out||s->status.state!=3||s->logged_on!=1)return STEAM_IO_PROTOCOL;
    uint64_t start=np_milliseconds(),deadline=start+30000;int rc=0;steam_native_progress(s,STEAM_SYNC_CONNECT,0,0);
    while(!s->license_ready){uint64_t now=np_milliseconds();if(now>=deadline)return STEAM_IO_TIMEOUT;rc=steam_cm_pump(s->cm,(unsigned)(deadline-now));if(rc)return rc;}
    uint64_t phase=np_milliseconds(),token_ms=0,app_ms=0;
    catalog_time(370,phase-start);
    diag_emit(DIAG_STEAM_STAGE,10,0);
    Catalog c={.session=s,.generation=s->license_generation,.packages=1};MetadataSnapshot result={0};
    size_t licenses=s->license_count;SteamLicense *owned=memory_alloc(licenses*sizeof(*owned));
    c.ids=memory_alloc(CONTRACT_MAX_LIBRARY_GAMES*sizeof(uint32_t));c.set=memory_calloc(ID_SLOTS,sizeof(uint32_t));
    c.origin_slots=memory_calloc(ID_SLOTS,1);
    if(!owned||!c.ids||!c.set||!c.origin_slots){rc=STEAM_IO_LIMIT;goto done;}if(licenses)memcpy(owned,s->licenses,licenses*sizeof(*owned));
    for(size_t at=0;at<licenses;at+=BATCH){uint64_t tokens[BATCH];steam_native_progress(s,STEAM_SYNC_LICENSES,at,licenses);c.requested_count=licenses-at<BATCH?licenses-at:BATCH;
        for(size_t i=0;i<c.requested_count;++i){c.requested[i]=owned[at+i].id;tokens[i]=owned[at+i].token;}
        rc=product_request(&c,tokens);if(rc)goto done;
    }
    catalog_time(371,np_milliseconds()-phase);
    diag_emit(DIAG_STEAM_STAGE,11,0);sort_ids(c.ids,c.count);
    c.origin=memory_calloc(c.count?c.count:1,1);c.windows=memory_alloc(c.count?c.count:1);if(!c.origin||!c.windows){rc=STEAM_IO_LIMIT;goto done;}memset(c.windows,-1,c.count?c.count:1);
    for(size_t i=0;i<c.count;++i){size_t at=((uint64_t)c.ids[i]*2654435761u)&(ID_SLOTS-1);while(c.set[at]!=c.ids[i])at=(at+1)&(ID_SLOTS-1);c.origin[i]=c.origin_slots[at];}
    memory_free(c.origin_slots);c.origin_slots=NULL;memory_free(c.set);c.set=NULL;
    result.apps=memory_calloc(c.count,sizeof(ContractApp));c.apps=result.apps;c.artwork=memory_calloc(c.count,sizeof(SteamArtwork));
    if(!c.apps||!c.artwork){rc=STEAM_IO_LIMIT;goto done;}
    for(size_t i=0;i<c.count;++i){c.apps[i].appid=c.ids[i];c.apps[i].app_type=5;c.artwork[i].appid=c.ids[i];strcpy(c.artwork[i].path,"library_600x900.jpg");}
    c.packages=0;
    for(size_t at=0;at<c.count;at+=TOKEN_BATCH){steam_native_progress(s,STEAM_SYNC_APPS,at,c.count);
        c.requested_count=c.count-at<TOKEN_BATCH?c.count-at:TOKEN_BATCH;for(size_t i=0;i<c.requested_count;++i)c.requested[i]=c.ids[at+i];
        phase=np_milliseconds();
        rc=access_tokens(&c);if(rc)goto done;
        token_ms+=np_milliseconds()-phase;
        uint64_t tokens[TOKEN_BATCH];memcpy(tokens,c.tokens,sizeof(tokens));size_t batch_count=c.requested_count;
        phase=np_milliseconds();
        for(size_t i=0;i<batch_count;i+=BATCH){c.offset=at+i;c.requested_count=batch_count-i<BATCH?batch_count-i:BATCH;for(size_t j=0;j<c.requested_count;++j)c.requested[j]=c.ids[at+i+j];rc=product_request(&c,tokens+i);if(rc)goto done;}
        app_ms+=np_milliseconds()-phase;
    }
    catalog_time(372,token_ms);
    catalog_time(373,app_ms);
    phase=np_milliseconds();
    diag_emit(DIAG_STEAM_STAGE,12,0);steam_native_progress(s,STEAM_SYNC_PLAYTIME,0,0);result.playtime_ready=playtime(&c)==0;
    catalog_time(374,np_milliseconds()-phase);
    phase=np_milliseconds();
    diag_emit(DIAG_STEAM_STAGE,13,0);steam_native_progress(s,STEAM_SYNC_OWNED,0,0);
    {SteamCatalogBreakdown breakdown;steam_catalog_breakdown(c.apps,c.origin,c.windows,c.count,c.billing,s->license_stats,&breakdown);steam_catalog_breakdown_emit(&breakdown);}
    {uint32_t *list=NULL;size_t list_count=0;uint32_t reported=0;int query=owned_games(&c,&list,&list_count,&reported),source=STEAM_CLASSIFY_LIST;
        if(query==0){memory_free(s->owned_games);s->owned_games=list;s->owned_game_count=list_count;s->owned_games_owner=s->steamid;}
        else{memory_free(list);source=s->owned_games&&s->owned_games_owner==s->steamid?STEAM_CLASSIFY_MEMORY:STEAM_CLASSIFY_FALLBACK;}
        SteamCatalogClassification classified;steam_catalog_classify(c.apps,c.origin,c.count,source==STEAM_CLASSIFY_FALLBACK?NULL:s->owned_games,source==STEAM_CLASSIFY_FALLBACK?0:s->owned_game_count,source,&classified);
        classified.query=query;classified.list_reported=query?0:reported;steam_catalog_classification_emit(&classified);}
    catalog_time(375,np_milliseconds()-phase);
    if(!result.playtime_ready){
        memory_free(c.times);c.times=NULL;
        for(size_t i=0;i<c.count;++i){c.apps[i].has_playtime=0;c.apps[i].playtime_minutes=0;}
    }
    rc=current(&c);if(rc)goto done;
    result.count=(uint32_t)c.count;result.packages=(uint32_t)licenses;result.show_playtime=1;
    result.updated_at=result.synchronized_at=(uint64_t)time(NULL);result.playtime_sync=result.playtime_ready?result.synchronized_at:0;
    if(s->preview&&!c.transport_failed)s->preview(s->preview_context,&result);
    result.family_unavailable=steam_family_sync(s,&result,c.transport_failed?NULL:&c.artwork,c.ids)!=0;
    if(result.family_unavailable&&steam_cm_broken(s->cm))c.transport_failed=1;
    c.apps=result.apps;c.count=result.count;
    if(s->cancelled&&atomic_load(s->cancelled)){rc=STEAM_IO_CANCELLED;goto done;}
    if(c.generation!=s->license_generation||s->logged_on!=1){rc=STEAM_IO_PROTOCOL;goto done;}
    for(size_t i=0;i<c.count;++i){
        ContractApp *a=&c.apps[i];
        if(c.times&&a->entitlement==CONTRACT_FAMILY){
            size_t at=((uint64_t)a->appid*2654435761u)&(ID_SLOTS-1);
            while(c.times[at].appid&&c.times[at].appid!=a->appid)at=(at+1)&(ID_SLOTS-1);
            if(c.times[at].appid&&c.times[at].minutes!=UINT32_MAX){a->has_playtime=1;a->playtime_minutes=c.times[at].minutes;}
        }
        ++result.counts[a->app_type];if(!a->name[0])++result.missing_names;if(a->has_playtime){++result.playtime_counts[0];if(!a->playtime_minutes)++result.playtime_counts[1];}else ++result.playtime_counts[2];}
    rc=steam_artwork_replace(s->status.steamid,c.artwork,c.count)?STEAM_IO_PROTOCOL:0;if(rc)goto done;c.artwork=NULL;
    *out=result;result.apps=NULL;result.family_allowed=NULL;
    catalog_time(376,np_milliseconds()-start);
    /* Optional playtime may fail mid-frame: never reuse that CM stream. */
    if(c.transport_failed)steam_native_interrupt(s);
 done:memory_free(result.family_allowed);memory_free(c.times);memory_free(owned);memory_free(c.ids);memory_free(c.set);memory_free(c.origin_slots);memory_free(c.origin);memory_free(c.windows);memory_free(c.artwork);memory_free(result.apps);return rc;
}
/* catalog.breakdown (docs/research/STEAM_GAME_COUNT.md section 6). EBillingType NoCost 0, GuestPass 4, FreeOnDemand 12,
 * FreeCommercialLicense 15 count as free (steam-user apps.js); a missing billingtype is not free. */
int steam_billing_free(int64_t billing){return billing==0||billing==4||billing==12||billing==15;}
void steam_catalog_breakdown(const ContractApp *apps,const unsigned char *origin,const signed char *windows,size_t count,const uint32_t packages[3],const uint32_t licenses[4],SteamCatalogBreakdown *out){
    memset(out,0,sizeof(*out));if(packages)memcpy(out->packages,packages,sizeof(out->packages));if(licenses)memcpy(out->licenses,licenses,sizeof(out->licenses));
    for(size_t i=0;i<count;++i){int type=apps[i].app_type<6?apps[i].app_type:5;unsigned o=origin?origin[i]:0;int sub0_only=(o&STEAM_ORIGIN_SUB0)&&!(o&STEAM_ORIGIN_OTHER);++out->types[type];
        if(sub0_only){if(type==0)++out->sub0_only[0];else if(type==3)++out->sub0_only[1];++out->sub0_only[2];}
        if((type==0||type==3)&&!sub0_only)++out->variant_a;
        if(type!=0)continue;if(o&STEAM_ORIGIN_FREE)++out->free_games;if(o&&!(o&STEAM_ORIGIN_PAID))++out->free_only_games;
        int w=windows?windows[i]:-1;++out->os[w==1?0:w==0?1:2];}
}
void steam_catalog_breakdown_emit(const SteamCatalogBreakdown *b){
    /* Field codes: 1-6 types game/dlc/tool/demo/other/unknown; 10-12 games/demos/apps only from package 0; 20 games with a
     * free package (not 0), 21 games with no paid package; 22-24 packages free/paid/no billingtype; 30-33 licenses
     * (Expired skipped, other owner seen, kept with a problem flag, kept with any flag); 40-42 games with windows /
     * without windows / no oslist; 50 games + demos not only from package 0 (variant A). */
    static const unsigned char codes[]={1,2,3,4,5,6,10,11,12,20,21,22,23,24,30,31,32,33,40,41,42,50};
    const uint32_t values[]={b->types[0],b->types[1],b->types[2],b->types[3],b->types[4],b->types[5],b->sub0_only[0],b->sub0_only[1],b->sub0_only[2],
        b->free_games,b->free_only_games,b->packages[0],b->packages[1],b->packages[2],b->licenses[0],b->licenses[1],b->licenses[2],b->licenses[3],
        b->os[0],b->os[1],b->os[2],b->variant_a};
    for(size_t i=0;i<sizeof(codes);++i)diag_emit(DIAG_CATALOG_BREAKDOWN,codes[i],(int)(codes[i]==31?values[i]:values[i]>20000u?20000u:values[i]));
}
void steam_catalog_classify(ContractApp *apps,const unsigned char *origin,size_t count,const uint32_t *list,size_t list_count,int source,SteamCatalogClassification *out){
    memset(out,0,sizeof(*out));out->source=source;out->list_size=(uint32_t)list_count;int listed=source!=STEAM_CLASSIFY_FALLBACK&&list;size_t matched_all=0;
    for(size_t i=0;i<count;++i){ContractApp *a=&apps[i];int on=listed&&steam_sorted_has(list,list_count,a->appid);matched_all+=on;
        /* Like Playden: a game or demo counts when Steam's owned-games list has it, or when a licence other than the free
         * base package 0 grants it (GetOwnedGames leaves out some licensed games — 46 listed of 49 on the account page). */
        if(a->app_type==0||a->app_type==3){int licensed=!(origin&&(origin[i]&STEAM_ORIGIN_SUB0)&&!(origin[i]&STEAM_ORIGIN_OTHER));
            if(on||(!listed&&licensed)){a->app_type=0;++out->matched;}else if(licensed){a->app_type=0;++out->licensed;}else{if(a->app_type==0)a->app_type=4;++out->moved;}}
        out->games+=a->app_type==0;}
    if(listed)out->list_only=(uint32_t)(list_count-matched_all);
}
void steam_catalog_classification_emit(const SteamCatalogClassification *c){
    /* 60 source (0 Steam list, 1 list from memory, 2 variant A), 61 query result, 62 list entries, 63 game_count reported
     * by Steam, 64 game/demo kept as games, 65 game/demo moved to "DLC i inne", 66 list entries outside our catalog,
     * 67 games (app_type 0) after classification, 68 game/demo kept from a licence outside package 0 though not on the list. */
    const uint32_t values[]={(uint32_t)c->source,(uint32_t)c->query,c->list_size,c->list_reported,c->matched,c->moved,c->list_only,c->games,c->licensed};
    for(unsigned i=0;i<9;++i)diag_emit(DIAG_CATALOG_BREAKDOWN,60+(int)i,(int)(values[i]>20000u?20000u:values[i]));
}
int steam_native_asset(uint32_t appid,const char *path,size_t limit,atomic_int *cancelled,unsigned char **body,size_t *size){
    char url[256];if(!game_id_steam_appid(appid)||!body||!size||!limit||limit>2u*1024u*1024u||!steam_artwork_path_valid(path))return STEAM_IO_PROTOCOL;
    int n=snprintf(url,sizeof(url),"/store_item_assets/steam/apps/%u/%s",appid,path);if(n<0||(size_t)n>=sizeof(url))return STEAM_IO_LIMIT;
    int status=0;unsigned char *data=NULL;size_t length=0;
    int rc=steam_http_get("shared.fastly.steamstatic.com",url,limit,cancelled,&data,&length,&status);
    if(rc||status!=200||!length){memory_free(data);return rc?rc:status==404||status==410?STEAM_IO_NOT_FOUND:STEAM_IO_ERROR;}
    *body=data;*size=length;return 0;
}
int steam_native_cover(const char *owner,uint32_t appid,atomic_int *cancelled,unsigned char **body,size_t *size){
    char path[129];if(!steam_artwork_lookup(owner,appid,path))return STEAM_IO_PROTOCOL;
    return steam_native_asset(appid,path,1024u*1024u,cancelled,body,size);
}

/* Single-purpose PICS helpers for install-time requests (steam_depot.c).
 * Independent of the Catalog transaction above; same wire rules: every
 * requested ID must be answered exactly once, unrequested IDs fail. */
int steam_native_keepalive(SteamNative *s){
    if(np_milliseconds()-s->last_heartbeat>=(uint64_t)s->heartbeat*1000){
        int rc=steam_cm_send(s->cm,703,(SteamSlice){0},0,NULL);
        if(rc)return rc;s->last_heartbeat=np_milliseconds();
    }
    return 0;
}
int steam_native_ready(SteamNative *s){
    if(!s)return STEAM_IO_PROTOCOL;
    if(s->cancelled&&atomic_load(s->cancelled))return STEAM_IO_CANCELLED;
    return s->status.state==3&&s->logged_on==1?0:STEAM_IO_PROTOCOL;
}
int steam_native_wait_licenses(SteamNative *s,unsigned timeout){
    int rc=steam_native_ready(s);if(rc)return rc;uint64_t deadline=np_milliseconds()+timeout;
    while(!s->license_ready){uint64_t now=np_milliseconds();if(now>=deadline)return STEAM_IO_TIMEOUT;rc=steam_cm_pump(s->cm,(unsigned)(deadline-now));if(rc)return rc;if((rc=steam_native_ready(s)))return rc;}
    return 0;
}
typedef struct {const uint32_t *ids;size_t count;unsigned char seen[STEAM_PICS_BATCH];unsigned char *denied;int packages,family;SteamPicsVisitor visit;void *context;} PicsBatch;
static int pics_slot(PicsBatch *b,uint64_t id){
    if(id>UINT32_MAX)return -1; /* package 0 is a valid license id */
    for(size_t i=0;i<b->count;++i)if(b->ids[i]==id){if(b->seen[i])return -1;b->seen[i]=1;return (int)i;}
    return -1;
}
/* Repeated uint32: packed (wire 2) or one varint per field. */
static int pics_ids(PicsBatch *b,const SteamReader *field,int (*each)(PicsBatch *,uint64_t)){
    if(field->wire==0)return each(b,field->number);
    if(field->wire!=2)return STEAM_IO_PROTOCOL;
    size_t at=0;while(at<field->bytes.size){uint64_t id=0;unsigned shift=0;int done=0;
        while(at<field->bytes.size&&shift<35){unsigned char c=field->bytes.data[at++];id|=(uint64_t)(c&127)<<shift;if(!(c&128)){done=1;break;}shift+=7;}
        if(!done||id>UINT32_MAX)return STEAM_IO_PROTOCOL;int rc=each(b,id);if(rc)return rc;
    }return 0;
}
static int pics_valid_request(const uint32_t *ids,size_t count){
    if(!ids||!count||count>STEAM_PICS_BATCH)return 0;
    for(size_t i=0;i<count;++i)for(size_t j=0;j<i;++j)if(ids[i]==ids[j])return 0;
    return 1;
}
static int pics_denied(PicsBatch *b,uint64_t id){int p=pics_slot(b,id);if(p<0)return STEAM_IO_PROTOCOL;b->denied[p]=1;return 0;}
int steam_pics_access_tokens(SteamNative *s,const uint32_t *apps,size_t count,uint64_t *tokens,unsigned char *denied){
    if(!pics_valid_request(apps,count)||!tokens||!denied)return STEAM_IO_PROTOCOL;
    unsigned char data[STEAM_PICS_BATCH*8];SteamWriter w;sw_init(&w,data,sizeof(data));for(size_t i=0;i<count;++i)sw_var(&w,2,apps[i]);if(w.error)return STEAM_IO_LIMIT;
    memset(tokens,0,count*sizeof(*tokens));memset(denied,0,count);
    int rc=steam_native_ready(s);if(!rc)rc=steam_native_keepalive(s);if(rc)return rc;
    SteamSlice reply;int result=2;rc=steam_cm_request(s->cm,8905,(SteamSlice){data,w.size},NULL,20000,&reply,&result);if(rc)return rc;
    PicsBatch b={.ids=apps,.count=count,.denied=denied};SteamReader r;sr_init(&r,reply);
    while(!rc&&sr_next(&r)>0){
        if(r.field==3){uint64_t id=0,token=0;if(r.wire!=2||sr_u64(r.bytes,1,&id)!=1||sr_u64(r.bytes,2,&token)<0){rc=STEAM_IO_PROTOCOL;break;}int p=pics_slot(&b,id);if(p<0){rc=STEAM_IO_PROTOCOL;break;}tokens[p]=token;}
        else if(r.field==4)rc=pics_ids(&b,&r,pics_denied);
    }
    if(!rc&&r.error)rc=STEAM_IO_PROTOCOL;
    for(size_t i=0;!rc&&i<count;++i)if(!b.seen[i])rc=STEAM_IO_PROTOCOL;
    if(rc){memset(tokens,0,count*sizeof(*tokens));memset(denied,0,count);}
    return rc;
}
static int pics_unknown(PicsBatch *b,uint64_t id){int p=pics_slot(b,id);if(p<0)return STEAM_IO_PROTOCOL;int rc=b->visit(b->context,(uint32_t)id,STEAM_PICS_UNKNOWN,0,(SteamSlice){0});return rc<0?rc:0;}
static int pics_part(void *ctx,SteamSlice body){
    PicsBatch *b=ctx;SteamReader r;sr_init(&r,body);int rc=0;
    while(!rc&&sr_next(&r)>0){
        if(r.field==(b->packages?4u:2u))rc=pics_ids(b,&r,pics_unknown);
        else if(r.field==(b->packages?3u:1u)){
            uint64_t id=0,change=0,missing=0;SteamSlice buffer={0};
            if(r.wire!=2||sr_u64(r.bytes,1,&id)!=1||pics_slot(b,id)<0)return STEAM_IO_PROTOCOL;
            if(sr_u64(r.bytes,2,&change)<0||sr_u64(r.bytes,3,&missing)<0||missing>1||sr_slice(r.bytes,5,&buffer)<0||
               buffer.size>STEAM_PICS_BUFFER_LIMIT||(!missing&&!buffer.size)){
                if(!b->family)return STEAM_IO_PROTOCOL;
                missing=1;buffer=(SteamSlice){0};
            }
            rc=b->visit(b->context,(uint32_t)id,missing?STEAM_PICS_MISSING_TOKEN:STEAM_PICS_FOUND,change,buffer);if(rc>0)rc=0;
        }
    }
    if(rc)return rc;
    uint64_t pending=0;if(r.error||sr_u64(body,6,&pending)<0||pending>1)return STEAM_IO_PROTOCOL;
    if(pending)return 0;
    for(size_t i=0;i<b->count;++i)if(!b->seen[i])return 0;
    return 1;
}
static int pics_product_ms(SteamNative *s,int packages,int family,const uint32_t *ids,const uint64_t *tokens,size_t count,SteamPicsVisitor visit,void *ctx,unsigned ms){
    if(!pics_valid_request(ids,count)||!visit)return STEAM_IO_PROTOCOL;
    unsigned char data[STEAM_PICS_BATCH*32],entry[32];SteamWriter w,e;sw_init(&w,data,sizeof(data));
    for(size_t i=0;i<count;++i){sw_init(&e,entry,sizeof(entry));sw_var(&e,1,ids[i]);if(tokens&&tokens[i])sw_var(&e,2,tokens[i]);sw_bytes(&w,packages?1:2,entry,e.size);}
    /* The request carries access tokens: wipe the stack copies on every path. */
    int rc=w.error?STEAM_IO_LIMIT:steam_native_ready(s);if(!rc)rc=steam_native_keepalive(s);
    if(!rc){PicsBatch b={.ids=ids,.count=count,.packages=packages!=0,.family=family,.visit=visit,.context=ctx};rc=steam_cm_stream(s->cm,8903,(SteamSlice){data,w.size},pics_part,&b,ms);}
    steam_secure_zero(data,sizeof(data));steam_secure_zero(entry,sizeof(entry));return rc;
}
int steam_pics_product(SteamNative *s,int packages,const uint32_t *ids,const uint64_t *tokens,size_t count,SteamPicsVisitor visit,void *ctx){
    return pics_product_ms(s,packages,0,ids,tokens,count,visit,ctx,30000);
}
int steam_pics_family(SteamNative *s,const uint32_t *ids,const uint64_t *tokens,size_t count,SteamPicsVisitor visit,void *ctx,unsigned ms){
    return pics_product_ms(s,1,1,ids,tokens,count,visit,ctx,ms);
}
