/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "steam_native.h"
#include "steam_artwork.h"
#include "memory_budget.h"
#include "cover_image.h"
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
struct SteamNative {atomic_int *cancelled;SteamNativeStatus status;};
static atomic_int fault;
static atomic_uint image_calls;
static const char *image_fixture;
/* Faults 8/9: a CM interruption reconnects only after a real delay, as in production. */
static uint64_t reconnect_at;
static uint64_t fake_ms(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (uint64_t)t.tv_sec*1000+(uint64_t)t.tv_nsec/1000000;}
void adapter_cover_fixture(const char *path){image_fixture=path;atomic_store(&image_calls,0);}
unsigned adapter_cover_calls(void){return atomic_load(&image_calls);}
int adapter_wait_cancel(void *ctx,SteamNative *s){
 atomic_store((atomic_int *)ctx,1);
 for(unsigned i=0;i<1000;++i){if(atomic_load(s->cancelled))return STEAM_IO_CANCELLED;usleep(1000);}
 return STEAM_IO_TIMEOUT;
}
void adapter_fault(int n){atomic_store(&fault,n);}
SteamNative *steam_native_create(atomic_int *cancelled){SteamNative *s=memory_calloc(1,sizeof(*s));if(s)s->cancelled=cancelled;return s;}
/* Konto Steam progress (docs/STEAM_LIBRARY_SYNC.md): kept for the slow catalog (fault 2), which reports apps 1/3. */
static SteamSyncProgress fake_progress;static void *fake_progress_context;
static SteamCatalogPreview preview;
static void *preview_context;
void steam_native_set_preview(SteamNative *s,SteamCatalogPreview cb,void *context){(void)s;preview=cb;preview_context=context;}
void steam_native_set_progress(SteamNative *s,SteamSyncProgress progress,void *context){(void)s;fake_progress=progress;fake_progress_context=context;}
void steam_native_cancel(SteamNative *s){s->status=(SteamNativeStatus){.state=5};}
void steam_native_destroy(SteamNative *s){if(s){steam_artwork_clear();memory_free(s);}}
int steam_native_begin(SteamNative *s){s->status=(SteamNativeStatus){.state=1,.poll_ms=1,.expires_at=(uint64_t)time(NULL)+120};strcpy(s->status.challenge,"https://s.team/q/1/1234567890123456789");return 0;}
int steam_native_poll(SteamNative *s){if(atomic_load(&fault)==3){steam_artwork_clear();s->status=(SteamNativeStatus){.state=8};return STEAM_IO_PROTOCOL;}if(s->status.state==7&&fake_ms()<reconnect_at)return 0;if(s->status.state==1||s->status.state==7){s->status.state=3;s->status.challenge[0]=0;strcpy(s->status.steamid,"76561198000000001");}return 0;}
int steam_native_reconnect(SteamNative *s){return steam_native_poll(s);}
int steam_native_set_store(SteamNative *s,const char *directory){(void)s;(void)directory;return 0;}
int steam_native_restore(SteamNative *s){(void)s;return 0;}
int steam_native_restore_saved(SteamNative *s){(void)s;return 0;}
int steam_native_finish_logout(SteamNative *s){(void)s;return 0;}
int steam_native_storage_state(const SteamNative *s){(void)s;return STEAM_STORE_RAM;}
int steam_native_logout(SteamNative *s){steam_artwork_clear();s->status=(SteamNativeStatus){0};return 0;}
/* B1: the persona name Steam sends after the logon (ClientAccountInfo), "" by default. */
static char persona[129];
void adapter_persona(const char *name){snprintf(persona,sizeof(persona),"%s",name?name:"");}
void steam_native_status(const SteamNative *s,SteamNativeStatus *out){*out=s?s->status:(SteamNativeStatus){0};if(s&&(out->state==3||out->state==7))snprintf(out->persona,sizeof(out->persona),"%s",persona);}
void steam_native_interrupt(SteamNative *s){s->status.state=7;reconnect_at=fake_ms()+(atomic_load(&fault)>=8?3000:0);}
int steam_native_catalog(SteamNative *s,MetadataSnapshot *out){
 int mode=atomic_load(&fault);if(mode==1)return STEAM_IO_PROTOCOL;if(mode==8){atomic_store(&fault,9);return STEAM_IO_TIMEOUT;}
 if(mode==7){MetadataSnapshot empty={.packages=1,.show_playtime=1,.playtime_ready=1};empty.synchronized_at=empty.updated_at=empty.playtime_sync=(uint64_t)time(NULL);empty.apps=memory_calloc(0,sizeof(ContractApp));if(!empty.apps)return STEAM_IO_LIMIT;*out=empty;return 0;}
 if(mode==2){if(fake_progress)fake_progress(fake_progress_context,STEAM_SYNC_APPS,1,3);for(unsigned i=0;i<200;++i){if(atomic_load(s->cancelled))return STEAM_IO_CANCELLED;usleep(1000);}}
 MetadataSnapshot value={.count=3,.packages=2,.show_playtime=1,.playtime_ready=1,.counts={2,1,0,0,0,0},.playtime_counts={2,1,1}};
 value.apps=memory_calloc(3,sizeof(ContractApp));if(!value.apps)return STEAM_IO_LIMIT;
 value.apps[0]=(ContractApp){.appid=20,.has_playtime=1,.playtime_minutes=109,.name="A game",.source_type="game"};
 if(getenv("DM_FAKE_FAMILY"))value.apps[0].entitlement=CONTRACT_FAMILY;
 value.apps[1]=(ContractApp){.appid=30,.has_playtime=1,.playtime_minutes=0,.name="B game",.source_type="game"};
 value.apps[2]=(ContractApp){.appid=40,.app_type=1,.name="DLC",.source_type="dlc"};
 value.synchronized_at=value.updated_at=value.playtime_sync=(uint64_t)time(NULL);
 if(mode==10)value.apps[1].entitlement=CONTRACT_FAMILY;
 if(mode==11||mode==12){
  value.apps[1].appid=35;
  if(preview)preview(preview_context,&value);
  if(mode==11){usleep(150000);value.family_unavailable=1;steam_native_interrupt(s);}
 }
 *out=value;return 0;
}
/* Parallel fetchers: a delay per thumbnail request and the most requests seen in flight at once. */
static atomic_uint cover_delay_ms,cover_inflight,cover_inflight_max;
void adapter_cover_delay(unsigned ms){atomic_store(&cover_delay_ms,ms);atomic_store(&cover_inflight_max,0);}
unsigned adapter_cover_inflight_max(void){return atomic_load(&cover_inflight_max);}
static int cover_fetch(const char *owner,uint32_t id,atomic_int *cancelled,unsigned char **data,size_t *n);
int steam_native_cover(const char *owner,uint32_t id,atomic_int *cancelled,unsigned char **data,size_t *n){
 unsigned now=atomic_fetch_add(&cover_inflight,1)+1,max=atomic_load(&cover_inflight_max);while(now>max&&!atomic_compare_exchange_weak(&cover_inflight_max,&max,now)){}
 for(unsigned waited=0;waited<atomic_load(&cover_delay_ms)&&!atomic_load(cancelled);++waited)usleep(1000);
 int rc=atomic_load(cancelled)?STEAM_IO_CANCELLED:cover_fetch(owner,id,cancelled,data,n);atomic_fetch_sub(&cover_inflight,1);return rc;
}
static int cover_fetch(const char *owner,uint32_t id,atomic_int *cancelled,unsigned char **data,size_t *n){
 (void)owner;(void)id;(void)cancelled;atomic_fetch_add(&image_calls,1);if(atomic_load(&fault)==6)return STEAM_IO_NOT_FOUND;if(!image_fixture||atomic_load(&fault)==4)return STEAM_IO_ERROR;
 if(atomic_load(&fault)==5){*data=memory_calloc(1,16);if(!*data)return STEAM_IO_LIMIT;*n=16;return 0;}
 FILE *f=fopen(image_fixture,"rb");if(!f)return STEAM_IO_ERROR;unsigned char *bytes=memory_alloc(COVER_MAX_BYTES);if(!bytes){fclose(f);return STEAM_IO_LIMIT;}
 size_t size=fread(bytes,1,COVER_MAX_BYTES,f);int error=ferror(f);fclose(f);if(error||!size){memory_free(bytes);return STEAM_IO_ERROR;}*data=bytes;*n=size;return 0;
}
/* Full-quality artwork (steam_native_asset): mode 0 serves the fixtures (hero for library_hero.jpg),
 * 1 answers 404 for every _2x asset, 2 answers 404 always, 3 fails, 4 blocks until cancelled. */
static atomic_int large_mode;
static atomic_uint asset_calls,asset_started;
static const char *hero_fixture;
static char asset_paths[16][129];
void adapter_large_mode(int mode){atomic_store(&large_mode,mode);}
void adapter_hero_fixture(const char *path){hero_fixture=path;}
unsigned adapter_asset_calls(void){return atomic_load(&asset_calls);}
unsigned adapter_asset_started(void){return atomic_load(&asset_started);}
const char *adapter_asset_path(unsigned i){return i<16?asset_paths[i]:"";}
static int read_fixture(const char *path,unsigned char **data,size_t *n){
 FILE *f=path?fopen(path,"rb"):NULL;if(!f)return STEAM_IO_ERROR;unsigned char *bytes=memory_alloc(COVER_LARGE_MAX_BYTES);if(!bytes){fclose(f);return STEAM_IO_LIMIT;}
 size_t size=fread(bytes,1,COVER_LARGE_MAX_BYTES,f);int error=ferror(f);fclose(f);if(error||!size){memory_free(bytes);return STEAM_IO_ERROR;}*data=bytes;*n=size;return 0;
}
int steam_native_asset(uint32_t appid,const char *path,size_t limit,atomic_int *cancelled,unsigned char **data,size_t *n){
 (void)appid;unsigned call=atomic_fetch_add(&asset_calls,1);if(call<16)snprintf(asset_paths[call],sizeof(asset_paths[call]),"%s",path);
 if(limit!=COVER_LARGE_MAX_BYTES)return STEAM_IO_PROTOCOL;int mode=atomic_load(&large_mode);
 if(mode==4){atomic_fetch_add(&asset_started,1);for(unsigned i=0;i<3000&&!atomic_load(cancelled);++i)usleep(1000);return STEAM_IO_CANCELLED;}
 if(mode==3)return STEAM_IO_ERROR;if(mode==2||(mode==1&&strstr(path,"_2x")))return STEAM_IO_NOT_FOUND;
 return read_fixture(strcmp(path,"library_hero.jpg")?image_fixture:hero_fixture,data,n);
}
/* Anonymous diagnostics use a separate CM; transport behavior is tested in
 * test_steam_transport rather than repeated at this adapter boundary. */
SteamCM *steam_cm_create(atomic_int *cancelled,SteamNotification cb,void *ctx){(void)cancelled;(void)cb;(void)ctx;return (SteamCM *)memory_alloc(1);}
int steam_cm_connect(SteamCM *cm){return cm?0:STEAM_IO_LIMIT;}
void steam_cm_destroy(SteamCM *cm){memory_free(cm);}
