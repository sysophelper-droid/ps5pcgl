/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(providers): Steam behind ProviderOps (thin adapter over SteamNative) | Steam za interfejsem ProviderOps (cienki adapter na SteamNative) */
/* Steam behind ProviderOps (item 65, DESIGN_H 1.4 step 4): a thin adapter over SteamNative (steam_native.c,
 * steam_catalog.c). The instance is the SteamNative itself; behaviour, CM traffic and files are unchanged. */
#include "provider.h"
#if PS5PCGL_STEAM_ONLINE
#include "steam_online_app.h"
#endif
#include "steam_native.h"
#include "steam_artwork.h"
#include "steam_cm.h"
#include "cover_image.h"
#include <string.h>
_Static_assert(STEAM_STORE_RAM==PROVIDER_STORE_RAM&&STEAM_STORE_EMPTY==PROVIDER_STORE_EMPTY&&STEAM_STORE_SAVED==PROVIDER_STORE_SAVED&&
               STEAM_STORE_PENDING==PROVIDER_STORE_PENDING&&STEAM_STORE_ERROR==PROVIDER_STORE_ERROR,"Steam store states are provider states");
_Static_assert(sizeof(((SteamNativeStatus *)0)->challenge)<=PROVIDER_QR_MAX&&sizeof(((SteamNativeStatus *)0)->steamid)<=PROVIDER_OWNER_MAX&&
               sizeof(((SteamNativeStatus *)0)->persona)==sizeof(((ProviderStatus *)0)->display_name),"Steam status fits");
static SteamNative *native(Provider *p){return (SteamNative *)p;}
static void wipe(void *data,size_t size){volatile unsigned char *v=data;while(size--)*v++=0;}
static Provider *create(atomic_int *cancelled,const char *store_dir){
    SteamNative *s=steam_native_create(cancelled);if(s&&store_dir)(void)steam_native_set_store(s,store_dir);
#if PS5PCGL_STEAM_ONLINE
    if(s)online_attach(s);
#endif
    return (Provider *)s;}
static void destroy(Provider *p){steam_native_destroy(native(p));}
static int login_begin(Provider *p){return steam_native_begin(native(p));}
static int login_poll(Provider *p){return steam_native_poll(native(p));}
static void login_cancel(Provider *p){steam_native_cancel(native(p));}
static int restore(Provider *p){return steam_native_restore(native(p));}
static int restore_saved(Provider *p){return steam_native_restore_saved(native(p));}
static int reconnect(Provider *p){return steam_native_reconnect(native(p));}
static void interrupt(Provider *p){steam_native_interrupt(native(p));}
static int logout(Provider *p){return steam_native_logout(native(p));}
static int finish_logout(Provider *p){return steam_native_finish_logout(native(p));}
static void status(const Provider *p,ProviderStatus *out){
    SteamNativeStatus n;steam_native_status((const SteamNative *)p,&n);memset(out,0,sizeof(*out));
    out->state=n.state;out->result=n.result;out->poll_ms=n.poll_ms;out->expires_at=n.expires_at;out->storage=p?steam_native_storage_state((const SteamNative *)p):PROVIDER_STORE_RAM;
    memcpy(out->qr,n.challenge,sizeof(n.challenge));memcpy(out->owner,n.steamid,sizeof(n.steamid));
    out->qr[sizeof(n.challenge)-1]=0;out->owner[sizeof(n.steamid)-1]=0;
    /* B1: the persona name while the account is known (3, 7: kept from this run's session); shown, never logged. */
    if(n.state==3||n.state==7){memcpy(out->display_name,n.persona,sizeof(n.persona));out->display_name[sizeof(out->display_name)-1]=0;}
    wipe(&n,sizeof(n));
}
static int library(Provider *p,MetadataSnapshot *out){return steam_native_catalog(native(p),out);}
static void library_progress(Provider *p,SteamSyncProgress progress,void *context){steam_native_set_progress(native(p),progress,context);}
static int probe(atomic_int *cancelled){SteamCM *cm=steam_cm_create(cancelled,NULL,NULL);int rc=cm?steam_cm_connect(cm):STEAM_IO_LIMIT;steam_cm_destroy(cm);return rc;}
static int artwork_known(const char *owner,uint32_t id){char path[129];return game_id_steam_appid(id)&&steam_artwork_lookup(owner,id,path);}
static int cover(const char *owner,uint32_t id,atomic_int *cancelled,unsigned char **body,size_t *size){
    return game_id_steam_appid(id)?steam_native_cover(owner,id,cancelled,body,size):STEAM_IO_PROTOCOL;}
static int asset(uint32_t id,const char *ref,size_t limit,atomic_int *cancelled,unsigned char **body,size_t *size){
    return game_id_steam_appid(id)?steam_native_asset(id,ref,limit,cancelled,body,size):STEAM_IO_PROTOCOL;}
/* Full-quality artwork candidates (public Steam CDN, no credentials): the 2x capsule, the 1x capsule, then the
 * PICS custom capsule (its _2x sibling first); heroes: library_hero.jpg. */
static unsigned artwork_refs(const char *owner,uint32_t id,int kind,char refs[][PROVIDER_REF_MAX],unsigned capacity){
    static const char capsule[]="library_600x900.jpg";char pics[129],list[PROVIDER_ARTWORK_REFS][PROVIDER_REF_MAX];unsigned n=0;
    if(!game_id_steam_appid(id)||!refs)return 0;
    if(kind==COVER_KIND_HERO)strcpy(list[n++],"library_hero.jpg");
    else{
        strcpy(list[n++],"library_600x900_2x.jpg");strcpy(list[n++],capsule);
        if(steam_artwork_lookup(owner,id,pics)&&strcmp(pics,capsule)){
            size_t k=strlen(pics),m=sizeof(capsule)-1;
            if(k>m&&pics[k-m-1]=='/'&&!strcmp(pics+k-m,capsule)&&k+3<sizeof(pics)){memcpy(list[n],pics,k-4);strcpy(list[n]+k-4,"_2x.jpg");++n;}
            strcpy(list[n++],pics);
        }
    }
    if(n>capacity)n=capacity;memcpy(refs,list,n*sizeof(list[0]));return n;
}
static uint32_t steam_appid(uint32_t id){return game_id_steam_appid(id)?id:0;}   /* descriptions: its public store page */
static const ProviderOps steam_ops={
    .id=PROVIDER_STEAM,.key="steam",.label="Steam",
    .create=create,.destroy=destroy,.login_begin=login_begin,.login_poll=login_poll,.login_cancel=login_cancel,.restore=restore,.restore_saved=restore_saved,
    .reconnect=reconnect,.interrupt=interrupt,.logout=logout,.finish_logout=finish_logout,.status=status,
    .library=library,.library_progress=library_progress,.probe=probe,.artwork_known=artwork_known,.cover=cover,.artwork_refs=artwork_refs,.asset=asset,
    .steam_appid=steam_appid,
};
const ProviderOps *provider_steam_ops(void){return &steam_ops;}
struct SteamNative *provider_steam_native(Provider *p){return native(p);}
