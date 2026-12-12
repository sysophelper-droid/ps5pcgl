/* SPDX-License-Identifier: GPL-3.0-or-later
 * Fake CM only: production native session, encrypted store, network worker and
 * metadata/cover cleanup are linked unchanged in this integration test. */
#include "steam_native.h"
#include "steam_wire.h"
#include "memory_budget.h"
#include <assert.h>
#include <stdatomic.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
struct SteamCM {SteamNotification notify;void *ctx;uint64_t owner;int pending;};
static const char *expected_token;
static atomic_int reject;
static atomic_uint logons;
static atomic_int hold;   /* O1: the CM logon answer waits while set */
void persistence_hold(int value){atomic_store(&hold,value);}
void persistence_fixture(const char *token){expected_token=token;}
void persistence_reject(int value){atomic_store(&reject,value);}
unsigned persistence_logons(void){return atomic_load(&logons);}
SteamCM *steam_cm_create(atomic_int *cancelled,SteamNotification notify,void *ctx){(void)cancelled;SteamCM *cm=memory_calloc(1,sizeof(*cm));if(cm){cm->notify=notify;cm->ctx=ctx;}return cm;}
int steam_cm_connect(SteamCM *cm){return cm?0:STEAM_IO_LIMIT;}
void steam_cm_destroy(SteamCM *cm){memory_free(cm);}
void steam_cm_forget_reply(SteamCM *cm){(void)cm;}
void steam_cm_identity(SteamCM *cm,uint64_t id,int session){(void)session;cm->owner=id;}
uint64_t steam_cm_steamid(const SteamCM *cm){return cm->owner;}
int steam_cm_send(SteamCM *cm,unsigned kind,SteamSlice body,uint64_t job,const char *method){
 (void)job;(void)method;if(kind==5514){char token[8193];uint64_t remember=0;assert(sr_string(body,108,token,sizeof(token))==1&&!strcmp(token,expected_token));assert(sr_u64(body,102,&remember)==1&&remember==1);memset(token,0,sizeof(token));cm->pending=1;atomic_fetch_add(&logons,1);}else assert(kind==706||kind==703);return 0;
}
int steam_cm_pump(SteamCM *cm,unsigned timeout){(void)timeout;assert(cm->pending);while(atomic_load(&hold))usleep(1000);cm->pending=0;unsigned char bytes[16];SteamWriter w;sw_init(&w,bytes,sizeof(bytes));sw_var(&w,1,atomic_load(&reject)?121:1);sw_var(&w,3,30);return cm->notify(cm->ctx,751,(SteamSlice){0},(SteamSlice){bytes,w.size});}
int steam_cm_poll(SteamCM *cm){(void)cm;return 0;}
int steam_cm_request(SteamCM *cm,unsigned kind,SteamSlice body,const char *method,unsigned timeout,SteamSlice *reply,int *result){(void)cm;(void)kind;(void)body;(void)method;(void)timeout;(void)reply;(void)result;assert(!"QR or renewal was not expected in saved-session test");return STEAM_IO_PROTOCOL;}
int steam_native_catalog(SteamNative *s,MetadataSnapshot *out){
 (void)s;MetadataSnapshot data={.count=1,.packages=1,.counts={1},.show_playtime=1,.playtime_ready=1,.playtime_counts={0,0,1}};data.synchronized_at=data.updated_at=data.playtime_sync=(uint64_t)time(NULL);data.apps=memory_calloc(1,sizeof(*data.apps));if(!data.apps)return STEAM_IO_LIMIT;data.apps[0]=(ContractApp){.appid=20,.name="Synthetic game",.source_type="game"};*out=data;return 0;
}
int steam_native_cover(const char *owner,uint32_t appid,atomic_int *cancelled,unsigned char **body,size_t *size){(void)owner;(void)appid;(void)cancelled;(void)body;(void)size;return STEAM_IO_NOT_FOUND;}
int steam_native_asset(uint32_t appid,const char *path,size_t limit,atomic_int *cancelled,unsigned char **body,size_t *size){(void)appid;(void)path;(void)limit;(void)cancelled;(void)body;(void)size;return STEAM_IO_NOT_FOUND;}
