/* SPDX-License-Identifier: GPL-3.0-or-later
 * Provider contract tests (tests/test_provider_contract.py): deterministic CM boundary for the real Steam provider
 * (steam_native.c + steam_catalog.c behind provider_steam.c), the session fake of tests/steam_session_fake.c plus
 * multipart streams (PICS) and the public artwork CDN. Steps: op 0 request/stream part, 1 send, 2 pushed message. */
#include "steam_native_internal.h"
#include "steam_artwork.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <stdlib.h>
#include <string.h>
struct SteamCM {SteamNotification cb;void *ctx;uint64_t id;int session;};
static struct Step {unsigned op,kind;unsigned char *body,*reply;size_t size,length;char method[100];int result,rc;uint64_t id;} steps[256];
static unsigned queued,used,random_counter,http_requests;static uint64_t clock_ms=1000;static atomic_int cancelled;
static char last_host[128],last_path[256];
void fake_reset(void){for(unsigned i=0;i<queued;++i){free(steps[i].body);free(steps[i].reply);}memset(steps,0,sizeof(steps));queued=used=random_counter=http_requests=0;clock_ms=1000;atomic_store(&cancelled,0);last_host[0]=last_path[0]=0;steam_artwork_clear();}
void fake_clock(uint64_t t){clock_ms=t;}
uint64_t fake_now(void){return clock_ms;}
atomic_int *fake_cancel_flag(void){return &cancelled;}
uint64_t np_milliseconds(void){return clock_ms;}
int np_random(unsigned char *p,size_t n){memset(p,n==4?17:18+(random_counter++%100),n);return 0;}
void fake_enqueue(unsigned op,unsigned kind,const void *body,size_t size,const char *method,const void *reply,size_t length,int result,int rc,uint64_t id){if(queued==256)abort();struct Step *s=&steps[queued++];s->op=op;s->kind=kind;s->body=malloc(size?size:1);if(size)memcpy(s->body,body,size);s->size=size;if(method)strcpy(s->method,method);s->reply=malloc(length?length:1);if(length)memcpy(s->reply,reply,length);s->length=length;s->result=result;s->rc=rc;s->id=id;}
unsigned fake_remaining(void){return queued-used;}
unsigned fake_http_requests(void){return http_requests;}
const char *fake_http_path(void){return last_path;}
static struct Step *take(unsigned op,unsigned kind,SteamSlice body,const char *method){if(used==queued)return NULL;struct Step *s=&steps[used++];if(s->op!=op||s->kind!=kind||s->size!=body.size||(body.size&&memcmp(s->body,body.data,body.size))||strcmp(s->method,method?method:""))return NULL;return s;}
SteamCM *steam_cm_create(atomic_int *a,SteamNotification cb,void *ctx){(void)a;SteamCM *c=memory_calloc(1,sizeof(*c));if(c){c->cb=cb;c->ctx=ctx;}return c;}
int steam_cm_connect(SteamCM *c){(void)c;return atomic_load(&cancelled)?STEAM_IO_CANCELLED:0;}
void steam_cm_destroy(SteamCM *c){memory_free(c);}
void steam_cm_forget_reply(SteamCM *c){(void)c;}
void steam_cm_identity(SteamCM *c,uint64_t id,int session){c->id=id;c->session=session;}
uint64_t steam_cm_steamid(const SteamCM *c){return c->id;}
int steam_cm_session(const SteamCM *c){return c->session;}
int steam_cm_broken(const SteamCM *c){(void)c;return 0;}
int steam_cm_request(SteamCM *c,unsigned kind,SteamSlice body,const char *method,unsigned timeout,SteamSlice *reply,int *result){(void)c;(void)timeout;struct Step *s=take(0,kind,body,method);if(!s)return -90;*reply=(SteamSlice){s->reply,s->length};*result=s->result;return s->rc;}
int steam_cm_stream(SteamCM *cm,unsigned kind,SteamSlice request,SteamReplyPart cb,void *context,unsigned timeout){(void)cm;(void)timeout;
    for(;;){struct Step *s=take(0,kind,request,NULL);if(!s)return STEAM_IO_TIMEOUT;if(s->rc)return s->rc;int rc=cb(context,(SteamSlice){s->reply,s->length});if(rc<0)return rc;if(rc==1)return 0;}}
int steam_cm_send(SteamCM *c,unsigned kind,SteamSlice body,uint64_t job,const char *method){(void)c;(void)job;struct Step *s=take(1,kind,body,method);return s?s->rc:-90;}
int steam_cm_pump(SteamCM *c,unsigned timeout){(void)timeout;if(used==queued)return STEAM_IO_TIMEOUT;struct Step *s=&steps[used++];if(s->op!=2)return -90;if(s->rc)return s->rc;if(s->id)c->id=s->id;return c->cb(c->ctx,s->kind,(SteamSlice){0},(SteamSlice){s->reply,s->length});}
int steam_cm_poll(SteamCM *c){if(used==queued)return 0;struct Step *s=&steps[used];if(s->op!=2)return -90;int rc=steam_cm_pump(c,0);return rc?rc:1;}
/* Public CDN: a small body for every path, 404 for paths containing "missing". */
int steam_http_get(const char *host,const char *path,size_t limit,atomic_int *a,unsigned char **body,size_t *length,int *status){
    (void)a;++http_requests;strncpy(last_host,host,sizeof(last_host)-1);strncpy(last_path,path,sizeof(last_path)-1);
    if(strstr(path,"missing")){*status=404;*body=NULL;*length=0;return 0;}
    static const char image[]="FAKE-IMAGE";if(limit<sizeof(image))return STEAM_IO_LIMIT;
    unsigned char *data=memory_alloc(sizeof(image));if(!data)return STEAM_IO_LIMIT;memcpy(data,image,sizeof(image));*body=data;*length=sizeof(image);*status=200;return 0;
}
void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;}
