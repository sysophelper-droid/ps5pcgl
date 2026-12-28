/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "steam_native_internal.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <stdlib.h>
#include <string.h>
struct SteamCM {SteamNotification cb;void *ctx;uint64_t id;int session;};
static struct Step {unsigned op,kind;unsigned char *body,*reply;size_t size,length;char method[100];int result,rc;uint64_t id;} steps[128];
static unsigned queued,used,random_counter,forgotten;static uint64_t clock_ms=1000;static atomic_int cancelled;
void fake_reset(void){for(unsigned i=0;i<queued;++i){free(steps[i].body);free(steps[i].reply);}memset(steps,0,sizeof(steps));queued=used=random_counter=forgotten=0;clock_ms=1000;atomic_store(&cancelled,0);}
void fake_clock(uint64_t t){clock_ms=t;}
void fake_cancel(int n){atomic_store(&cancelled,n);}
uint64_t np_milliseconds(void){return clock_ms;}
int np_random(unsigned char *p,size_t n){memset(p,n==4?17:18+(random_counter++%100),n);return 0;}
void fake_enqueue(unsigned op,unsigned kind,const void *body,size_t size,const char *method,const void *reply,size_t length,int result,int rc,uint64_t id){if(queued==128)abort();struct Step *s=&steps[queued++];s->op=op;s->kind=kind;s->body=malloc(size?size:1);if(size)memcpy(s->body,body,size);s->size=size;if(method)strcpy(s->method,method);s->reply=malloc(length?length:1);if(length)memcpy(s->reply,reply,length);s->length=length;s->result=result;s->rc=rc;s->id=id;}
unsigned fake_remaining(void){return queued-used;}
SteamNative *fake_create(void){return steam_native_create(&cancelled);}
int fake_secret_present(SteamNative *s){return s->token[0]!=0||s->request_size!=0;}
size_t fake_foreign_count(SteamNative *s){return s->foreign_count;}
int fake_list(SteamNative *s,const unsigned char *data,size_t size){
 return steam_native_notify(s,780,(SteamSlice){0},(SteamSlice){data,size});
}
size_t fake_license_count(SteamNative *s){return s->license_count;}
static struct Step *take(unsigned op,unsigned kind,SteamSlice body,const char *method){if(used==queued)return NULL;struct Step *s=&steps[used++];if(s->op!=op||s->kind!=kind||s->size!=body.size||(body.size&&memcmp(s->body,body.data,body.size))||strcmp(s->method,method?method:""))return NULL;return s;}
SteamCM *steam_cm_create(atomic_int *a,SteamNotification cb,void *ctx){(void)a;SteamCM *c=memory_calloc(1,sizeof(*c));if(c){c->cb=cb;c->ctx=ctx;}return c;}
int steam_cm_connect(SteamCM *c){(void)c;return atomic_load(&cancelled)?STEAM_IO_CANCELLED:0;}
void steam_cm_destroy(SteamCM *c){memory_free(c);}
void steam_cm_forget_reply(SteamCM *c){(void)c;++forgotten;}
unsigned fake_forgotten(void){return forgotten;}
void steam_cm_identity(SteamCM *c,uint64_t id,int session){c->id=id;c->session=session;}
uint64_t steam_cm_steamid(const SteamCM *c){return c->id;}
int steam_cm_session(const SteamCM *c){return c->session;}
int steam_cm_request(SteamCM *c,unsigned kind,SteamSlice body,const char *method,unsigned timeout,SteamSlice *reply,int *result){(void)c;(void)timeout;struct Step *s=take(0,kind,body,method);if(!s)return -90;*reply=(SteamSlice){s->reply,s->length};*result=s->result;return s->rc;}
int steam_cm_send(SteamCM *c,unsigned kind,SteamSlice body,uint64_t job,const char *method){(void)c;(void)job;struct Step *s=take(1,kind,body,method);return s?s->rc:-90;}
int steam_cm_pump(SteamCM *c,unsigned timeout){(void)timeout;if(used==queued)return STEAM_IO_TIMEOUT;struct Step *s=&steps[used++];if(s->op!=2)return -90;if(s->rc)return s->rc;if(s->id)c->id=s->id;return c->cb(c->ctx,s->kind,(SteamSlice){0},(SteamSlice){s->reply,s->length});}
int steam_cm_poll(SteamCM *c){if(used==queued)return 0;struct Step *s=&steps[used];if(s->op!=2)return -90;int rc=steam_cm_pump(c,0);return rc?rc:1;}

void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;}
