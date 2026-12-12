/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(providers): Local games provider behind ProviderOps (no account) | Dostawca gier lokalnych za interfejsem ProviderOps (bez konta) */
/* Provider "local" (docs/LOCAL_GAMES.md sections 1 and 11): games found on USB drives / in <private>/local. No account:
 * the account calls are stubs (always "signed in"), the library is the worker's snapshot (local_library.c). Artwork: the
 * folder's cover.jpg/.jpeg/.png first; with a Steam AppID (steam_appid.txt or a match) the public Steam CDN assets of that
 * AppID (no login); neither -> STEAM_IO_NOT_FOUND, a final "no cover" (placeholder), never a pending state. Descriptions
 * come from the public Steam store page of the AppID (steam_appid hook; game_meta.c). Nothing is logged. */
#include "local_library.h"
#include "memory_budget.h"
#include "provider.h"
#include "steam_native.h"
#include "steam_transport.h"
#include "cover_image.h"
#include <errno.h>
#include <string.h>

#define LOCAL_COVER_REF "cover.jpg"   /* artwork_refs/asset: the folder's own cover.* (a valid cover_choice ref; no Steam asset has this name) */
struct Provider {int unused;};
static Provider *create(atomic_int *cancelled,const char *store_dir){(void)cancelled;(void)store_dir;return memory_calloc(1,sizeof(Provider));}
static void destroy(Provider *p){memory_free(p);}
static int ok(Provider *p){(void)p;return 0;}
static void cancel(Provider *p){(void)p;}
static void status(const Provider *p,ProviderStatus *s){(void)p;memset(s,0,sizeof(*s));s->state=PROVIDER_AUTH_SIGNED_IN;s->storage=PROVIDER_STORE_RAM;
    memcpy(s->owner,"local",6);}
static int library(Provider *p,MetadataSnapshot *out){
    (void)p;LocalLibrary *l=local_library_active();if(!l)return STEAM_IO_NOT_FOUND;
    uint32_t cap=LOCAL_GAMES_MAX;uint32_t *ids=memory_alloc(cap*sizeof(*ids));if(!ids)return STEAM_IO_LIMIT;
    unsigned n=local_library_ids(l,ids,cap);ContractApp *apps=memory_calloc(n?n:1,sizeof(*apps));if(!apps){memory_free(ids);return STEAM_IO_LIMIT;}
    LocalGame *g=memory_alloc(sizeof(*g));if(!g){memory_free(ids);memory_free(apps);return STEAM_IO_LIMIT;}
    unsigned k=0;for(unsigned i=0;i<n;++i)if(!local_library_info(l,ids[i],g)){apps[k].appid=g->id;memcpy(apps[k].name,g->name,sizeof(apps[k].name));
        memcpy(apps[k].source_type,"game",5);++k;}
    memory_free(g);memory_free(ids);memset(out,0,sizeof(*out));out->apps=apps;out->count=k;out->counts[0]=k;return 0;
}
static int artwork_known(const char *owner,uint32_t id){
    (void)owner;LocalMetaInfo g;return GAME_ID_PROVIDER(id)==PROVIDER_LOCAL&&!local_library_meta_info(local_library_active(),id,&g);}
static uint32_t steam_appid(uint32_t id){return GAME_ID_PROVIDER(id)==PROVIDER_LOCAL?local_library_steam_appid(local_library_active(),id):0;}
static int folder_cover(uint32_t id,size_t limit,unsigned char **body,size_t *size){
    int rc=local_library_cover(local_library_active(),id,body,size);
    if(!rc&&*size>limit){memory_free(*body);*body=NULL;*size=0;return STEAM_IO_LIMIT;}
    return rc==0?0:rc<0&&errno==ENOMEM?STEAM_IO_LIMIT:STEAM_IO_NOT_FOUND;}
/* Thumbnail: cover.* of the folder, else the Steam capsule of the AppID (its header when the capsule is missing). A game
 * with neither answers STEAM_IO_NOT_FOUND: the images worker stores COVER_UNAVAILABLE (placeholder with the platform logo). */
static int cover(const char *owner,uint32_t id,atomic_int *cancelled,unsigned char **body,size_t *size){
    (void)owner;*body=NULL;*size=0;int rc=folder_cover(id,LOCAL_COVER_MAX,body,size);if(rc!=STEAM_IO_NOT_FOUND)return rc;
    uint32_t appid=steam_appid(id);if(!appid)return STEAM_IO_NOT_FOUND;
    rc=steam_native_asset(appid,"library_600x900.jpg",1024u*1024u,cancelled,body,size);
    if(rc==STEAM_IO_NOT_FOUND)rc=steam_native_asset(appid,"header.jpg",1024u*1024u,cancelled,body,size);
    return rc;
}
static unsigned artwork_refs(const char *owner,uint32_t id,int kind,char refs[][PROVIDER_REF_MAX],unsigned capacity){
    (void)owner;if(!refs||!capacity||GAME_ID_PROVIDER(id)!=PROVIDER_LOCAL)return 0;
    char list[PROVIDER_ARTWORK_REFS][PROVIDER_REF_MAX];unsigned n=0;uint32_t appid=steam_appid(id);
    if(kind==COVER_KIND_HERO){if(appid)strcpy(list[n++],"library_hero.jpg");}
    else{unsigned char *b=NULL;size_t z=0;
        if(!local_library_cover(local_library_active(),id,&b,&z))strcpy(list[n++],LOCAL_COVER_REF);memory_free(b);
        if(appid){strcpy(list[n++],"library_600x900_2x.jpg");strcpy(list[n++],"library_600x900.jpg");strcpy(list[n++],"header.jpg");}}
    if(n>capacity)n=capacity;memcpy(refs,list,n*sizeof(list[0]));return n;
}
static int asset(uint32_t id,const char *ref,size_t limit,atomic_int *cancelled,unsigned char **body,size_t *size){
    *body=NULL;*size=0;if(!ref||GAME_ID_PROVIDER(id)!=PROVIDER_LOCAL)return STEAM_IO_PROTOCOL;
    if(!strcmp(ref,LOCAL_COVER_REF))return folder_cover(id,limit,body,size);
    uint32_t appid=steam_appid(id);if(!appid)return STEAM_IO_NOT_FOUND;
    return steam_native_asset(appid,ref,limit,cancelled,body,size);
}
static void artwork_owner(char *out,size_t capacity){if(!out||!capacity)return;out[0]=0;if(local_library_active()&&capacity>5)memcpy(out,"local",6);}
static const ProviderOps local_ops={
    .id=PROVIDER_LOCAL,.key="local",.label="Local",   /* not drawn: UI names come from the catalogue */
    .create=create,.destroy=destroy,.login_begin=ok,.login_poll=ok,.login_cancel=cancel,.restore=ok,.reconnect=ok,.interrupt=cancel,
    .logout=ok,.finish_logout=ok,.status=status,.library=library,.artwork_known=artwork_known,.cover=cover,.artwork_refs=artwork_refs,
    .asset=asset,.artwork_owner=artwork_owner,.steam_appid=steam_appid,
};
const ProviderOps *provider_local_ops(void){return &local_ops;}
