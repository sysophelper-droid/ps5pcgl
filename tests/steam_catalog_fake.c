/* SPDX-License-Identifier: GPL-3.0-or-later
 * Deterministic CM boundary, not a replacement catalog implementation. */
#include "steam_native_internal.h"
#include "steam_artwork.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <stdlib.h>
#include <string.h>
#define MAX_CALLS 256
static struct Call {unsigned kind;unsigned char *request,*reply;size_t request_size,reply_size;int rc,result,more,mutation;char method[96];} calls[MAX_CALLS];
static unsigned queued,used;static SteamNative session;
static uint64_t fake_ms;static int interrupts,broken;
static unsigned delays[MAX_CALLS],limits[MAX_CALLS];
static atomic_int cancel;
void test_delay(unsigned ms){delays[queued-1]=ms;}
unsigned test_limit(unsigned back){return limits[queued-back];}
static int wait_reply(unsigned timeout){
 unsigned i=used-1;limits[i]=timeout;
 if(delays[i]>timeout){fake_ms+=timeout;broken=1;return STEAM_IO_TIMEOUT;}
 fake_ms+=delays[i];return 0;
}
/* Recorded diagnostics (catalog.breakdown tests): event, result, error only - exactly what the logger would print. */
int test_steam_result_event(void){return DIAG_STEAM_RESULT;}
static int diag_events[512][3];static unsigned diag_count;
unsigned test_diag_count(void){return diag_count;}
void test_diag(unsigned i,int *out){memcpy(out,diag_events[i],sizeof(diag_events[i]));}
void test_license_stats(uint32_t expired,uint32_t foreign,uint32_t problem,uint32_t flagged){session.license_stats[0]=expired;session.license_stats[1]=foreign;session.license_stats[2]=problem;session.license_stats[3]=flagged;}
void steam_secure_zero(void *p,size_t n){memset(p,0,n);}
void steam_native_interrupt(SteamNative *s){(void)s;++interrupts;}
/* Konto Steam progress (docs/STEAM_LIBRARY_SYNC.md): step, done, total of every call, in order. */
static unsigned progress_events[64][3];static unsigned progress_count;
static void record_progress(void *context,unsigned step,uint32_t done,uint32_t total){(void)context;if(progress_count<64){progress_events[progress_count][0]=step;progress_events[progress_count][1]=done;progress_events[progress_count][2]=total;++progress_count;}}
void test_progress(int on){session.progress=on?record_progress:NULL;session.progress_context=NULL;progress_count=0;}
unsigned test_progress_count(void){return progress_count;}
void test_progress_event(unsigned i,unsigned *out){memcpy(out,progress_events[i],sizeof(progress_events[i]));}
int test_interrupts(void){return interrupts;}
void test_reset(void){fake_ms=1000;interrupts=broken=0;atomic_store(&cancel,0);memset(delays,0,sizeof(delays));memset(limits,0,sizeof(limits));for(unsigned i=0;i<queued;++i){free(calls[i].request);free(calls[i].reply);}memset(calls,0,sizeof(calls));queued=used=0;steam_artwork_clear();memory_free(session.licenses);memory_free(session.foreign);steam_family_clear(&session.family);memory_free(session.owned_games);diag_count=0;memset(&session,0,sizeof(session));session.cancelled=&cancel;session.status.state=3;session.logged_on=session.license_ready=1;session.heartbeat=30;session.steamid=UINT64_C(76561198000000001);strcpy(session.status.steamid,"76561198000000001");}
void test_foreign(uint32_t owner,uint32_t pkg,uint64_t token){
 session.foreign=memory_realloc(session.foreign,(session.foreign_count+1)*sizeof(*session.foreign));
 session.foreign[session.foreign_count++]=(FamilyLicense){pkg,owner,token};++session.license_stats[1];
}
void test_licenses(const uint32_t *ids,const uint64_t *tokens,size_t count){memory_free(session.licenses);session.licenses=memory_calloc(count,sizeof(SteamLicense));session.license_count=count;for(size_t i=0;i<count;++i)session.licenses[i]=(SteamLicense){ids[i],tokens[i]};}
void test_enqueue(unsigned kind,const void *request,size_t request_size,const char *method,const void *reply,size_t reply_size,int result,int rc,int more,int mutation){if(queued==MAX_CALLS)abort();struct Call *c=&calls[queued++];c->kind=kind;c->request=malloc(request_size?request_size:1);if(request_size)memcpy(c->request,request,request_size);c->request_size=request_size;c->reply=malloc(reply_size?reply_size:1);if(reply_size)memcpy(c->reply,reply,reply_size);c->reply_size=reply_size;if(method)strcpy(c->method,method);c->result=result;c->rc=rc;c->more=more;c->mutation=mutation;}
unsigned test_remaining(void){return queued-used;}
SteamNative *test_session(void){return &session;}
void test_session_state(int state){session.status.state=state;}
void test_release(MetadataSnapshot *s){memory_free(s->apps);memory_free(s->family_allowed);memset(s,0,sizeof(*s));}
static struct Call *take(unsigned kind,SteamSlice request,const char *method){if(used==queued)return NULL;fake_ms+=7;struct Call *c=&calls[used++];if(c->kind!=kind||c->request_size!=request.size||(request.size&&memcmp(c->request,request.data,request.size))||strcmp(c->method,method?method:""))return NULL;if(c->mutation==1)++session.license_generation;if(c->mutation==2)atomic_store(&cancel,1);return c;}
int steam_cm_request(SteamCM *cm,unsigned kind,SteamSlice request,const char *method,unsigned timeout,SteamSlice *reply,int *result){(void)cm;(void)timeout;struct Call *c=take(kind,request,method);if(!c)return -90;if(wait_reply(timeout))return STEAM_IO_TIMEOUT;*reply=(SteamSlice){c->reply,c->reply_size};*result=c->result;return c->rc;}
int steam_cm_stream(SteamCM *cm,unsigned kind,SteamSlice request,SteamReplyPart cb,void *context,unsigned timeout){(void)cm;(void)timeout;for(;;){struct Call *c=take(kind,request,NULL);if(!c||wait_reply(timeout))return STEAM_IO_TIMEOUT;if(c->rc)return c->rc;int rc=cb(context,(SteamSlice){c->reply,c->reply_size});if(rc<0)return rc;if(rc==1)return 0;}}
int steam_cm_send(SteamCM *c,unsigned k,SteamSlice b,uint64_t j,const char *m){(void)c;(void)k;(void)b;(void)j;(void)m;return 0;}
int steam_cm_broken(const SteamCM *c){(void)c;return broken;}
void steam_cm_forget_reply(SteamCM *c){(void)c;}
int steam_cm_pump(SteamCM *c,unsigned timeout){(void)c;(void)timeout;return STEAM_IO_TIMEOUT;}
uint64_t np_milliseconds(void){return fake_ms;}
int steam_http_get(const char *h,const char *p,size_t l,atomic_int *a,unsigned char **b,size_t *n,int *s){(void)h;(void)p;(void)l;(void)a;(void)b;(void)n;(void)s;return STEAM_IO_ERROR;}

void diag_emit(diag_event event,int result,int error){if(diag_count<512){diag_events[diag_count][0]=(int)event;diag_events[diag_count][1]=result;diag_events[diag_count][2]=error;++diag_count;}}
