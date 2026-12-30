/* SPDX-License-Identifier: GPL-3.0-or-later
 * Deterministic CM boundary for steam_depot.c + the exported PICS helpers of
 * steam_catalog.c (tests/test_steam_depot.py). Replies are scripted; every
 * request body must match byte for byte. Also JSON views of the contract
 * structs so the Python side does not mirror their layout. */
#include "steam_depot.h"
#include "steam_native_internal.h"
#include "steam_artwork.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define MAX_CALLS 512
static struct Call {unsigned kind,timeout;unsigned char *request,*reply;size_t request_size,reply_size;int rc,result,wiped,mutation;char method[96];} calls[MAX_CALLS];
static unsigned queued,used,requests;static SteamNative session;static int interrupts,forgets,heartbeats,broken;static uint64_t clock_ms;
/* steam_cm.c's flag: set by mutation 3 (a send/receive failed mid-frame). */
int steam_cm_broken(const SteamCM *cm){(void)cm;return broken;}
static int diag_count,diag_events[64][3];
void diag_emit(diag_event event,int result,int error){if(diag_count<64){diag_events[diag_count][0]=(int)event;diag_events[diag_count][1]=result;diag_events[diag_count][2]=error;}++diag_count;}
int test_diag_count(void){return diag_count;}
int test_diag_id(int failed){return failed?(int)DIAG_DEPOT_FAILED:(int)DIAG_DEPOT_STAGE;}
int test_diag(int i,int field){return i<64&&field<3?diag_events[i][field]:-1;}
void steam_native_interrupt(SteamNative *s){(void)s;++interrupts;}
void steam_secure_zero(void *p,size_t n){volatile unsigned char *v=p;while(n--)*v++=0;}
int test_interrupts(void){return interrupts;}
int test_forgets(void){return forgets;}
int test_heartbeats(void){return heartbeats;}
void test_reset(void){
 requests=0;interrupts=forgets=heartbeats=diag_count=broken=0;clock_ms=1000;
 for(unsigned i=0;i<queued;++i){free(calls[i].request);free(calls[i].reply);}memset(calls,0,sizeof(calls));queued=used=0;
 steam_artwork_clear();memory_free(session.app_cache_text);memory_free(session.licenses);memory_free(session.owned_depots);memory_free(session.owned_pkg_apps);memory_free(session.foreign);steam_family_clear(&session.family);memset(&session,0,sizeof(session));
 session.status.state=3;session.logged_on=session.license_ready=1;session.heartbeat=30;session.last_heartbeat=1000;session.steamid=UINT64_C(76561198000000001);session.cm=(SteamCM *)&session;
}
void test_state(int state,int logged_on,int license_ready){session.status.state=state;session.logged_on=logged_on;session.license_ready=license_ready;}
void test_cell(uint32_t cell){session.cell_id=cell;}
void test_session_steamid(uint64_t id){session.steamid=id;}
void test_advance(uint64_t ms){clock_ms+=ms;}
void test_cancel(atomic_int *flag){session.cancelled=flag;}
void test_foreign(uint32_t owner,uint32_t pkg,uint64_t token){
 session.foreign=memory_realloc(session.foreign,(session.foreign_count+1)*sizeof(*session.foreign));
 session.foreign[session.foreign_count++]=(FamilyLicense){pkg,owner,token};
}
void test_licenses(const uint32_t *ids,const uint64_t *tokens,size_t count){memory_free(session.licenses);session.licenses=memory_calloc(count?count:1,sizeof(SteamLicense));session.license_count=count;for(size_t i=0;i<count;++i)session.licenses[i]=(SteamLicense){ids[i],tokens[i]};++session.license_generation;}
void test_enqueue(unsigned kind,const void *request,size_t request_size,const char *method,const void *reply,size_t reply_size,int result,int rc,int mutation){
 if(queued==MAX_CALLS)abort();struct Call *c=&calls[queued++];c->kind=kind;c->request=malloc(request_size?request_size:1);if(request_size)memcpy(c->request,request,request_size);c->request_size=request_size;
 c->reply=malloc(reply_size?reply_size:1);if(reply_size)memcpy(c->reply,reply,reply_size);c->reply_size=reply_size;if(method)snprintf(c->method,sizeof(c->method),"%s",method);c->result=result;c->rc=rc;c->mutation=mutation;
}
unsigned test_requests(void){return requests;}
unsigned test_timeout(unsigned i){return i<queued?calls[i].timeout:0;}
void test_block(int block){session.playing_blocked=block;}
unsigned test_remaining(void){return queued-used;}
/* 1 if the scripted reply of call i was wiped by steam_cm_forget_reply. */
int test_reply_wiped(unsigned i){if(i>=queued)return -1;for(size_t k=0;k<calls[i].reply_size;++k)if(calls[i].reply[k])return 0;return calls[i].wiped;}
SteamNative *test_session(void){return &session;}
size_t test_owned_count(void){return session.owned_depot_count;}
static struct Call *take(unsigned kind,SteamSlice request,const char *method){
 ++requests;if(used==queued)return NULL;struct Call *c=&calls[used++];
 if(c->kind!=kind||c->request_size!=request.size||(request.size&&memcmp(c->request,request.data,request.size))||strcmp(c->method,method?method:"")){fprintf(stderr,"fake: unexpected request kind %u (expected %u) size %zu/%zu\n",kind,c->kind,request.size,c->request_size);return NULL;}
 /* mutation: 1 licenses changed, 2 logoff notification (state 8), 3 stream broken mid-frame */
 if(c->mutation==1)++session.license_generation;else if(c->mutation==2){session.status.state=8;session.logged_on=-1;}else if(c->mutation==3)broken=1;
 return c;
}
static struct Call *last;
int steam_cm_request(SteamCM *cm,unsigned kind,SteamSlice request,const char *method,unsigned timeout,SteamSlice *reply,int *result){(void)cm;struct Call *c=take(kind,request,method);if(!c)return -90;c->timeout=timeout;last=c;if(c->rc)return c->rc;*reply=(SteamSlice){c->reply,c->reply_size};*result=c->result;return 0;}
int steam_cm_stream(SteamCM *cm,unsigned kind,SteamSlice request,SteamReplyPart cb,void *context,unsigned timeout){(void)cm;for(;;){struct Call *c=take(kind,request,NULL);if(!c)return STEAM_IO_TIMEOUT;c->timeout=timeout;if(c->rc)return c->rc;int rc=cb(context,(SteamSlice){c->reply,c->reply_size});if(rc<0)return rc;if(rc==1)return 0;}}
void steam_cm_forget_reply(SteamCM *cm){(void)cm;++forgets;if(last){memset(last->reply,0,last->reply_size);last->wiped=1;}}
int steam_cm_send(SteamCM *c,unsigned k,SteamSlice b,uint64_t j,const char *m){(void)c;(void)b;(void)j;(void)m;if(k==703)++heartbeats;return 0;}
int steam_cm_pump(SteamCM *c,unsigned timeout){(void)c;(void)timeout;if(used<queued&&calls[used].kind==780){struct Call *x=&calls[used++];if(x->rc)return x->rc;session.license_ready=1;++session.license_generation;return 0;}clock_ms+=timeout;return STEAM_IO_TIMEOUT;}
uint64_t np_milliseconds(void){return clock_ms;}
int steam_http_get(const char *h,const char *p,size_t l,atomic_int *a,unsigned char **b,size_t *n,int *s){(void)h;(void)p;(void)l;(void)a;(void)b;(void)n;(void)s;return STEAM_IO_ERROR;}

/* ---- JSON views ---- */
typedef struct {char *p;size_t n,cap;} Out;
static void put(Out *o,const char *s){size_t k=strlen(s);if(o->n+k+1>o->cap)return;memcpy(o->p+o->n,s,k+1);o->n+=k;}
static void str(Out *o,const char *s){put(o,"\"");for(const unsigned char *c=(const unsigned char *)s;*c;++c){char b[8];if(*c=='"'||*c=='\\'){b[0]='\\';b[1]=(char)*c;b[2]=0;}else if(*c<32)snprintf(b,sizeof(b),"\\u%04x",*c);else{b[0]=(char)*c;b[1]=0;}put(o,b);}put(o,"\"");}
static void num(Out *o,const char *key,unsigned long long v,int comma){char b[96];snprintf(b,sizeof(b),"%s\"%s\":%llu",comma?",":"",key,v);put(o,b);}
size_t test_info_size(void){return sizeof(SteamAppInstallInfo);}
void test_info_json(const SteamAppInstallInfo *in,char *json,size_t cap){
 Out o={json,0,cap};if(cap)json[0]=0;put(&o,"{");num(&o,"appid",in->appid,0);num(&o,"change",in->change_number,1);num(&o,"build",in->public_build_id,1);
 put(&o,",\"name\":");str(&o,in->name);put(&o,",\"installdir\":");str(&o,in->install_dir);
 num(&o,"quota",in->cloud_quota,1);num(&o,"maxfiles",in->cloud_max_files,1);num(&o,"has_cloud",in->has_cloud,1);num(&o,"truncated",in->truncated,1);
 put(&o,",\"depots\":[");
 for(uint32_t i=0;i<in->depot_count;++i){const SteamDepotInfo *d=&in->depots[i];if(i)put(&o,",");put(&o,"{");num(&o,"id",d->depot_id,0);num(&o,"dlc",d->dlc_appid,1);num(&o,"from",d->depot_from_app,1);
  num(&o,"public",d->public_manifest,1);num(&o,"encrypted",d->encrypted,1);
  num(&o,"gid",d->manifest_gid,1);num(&o,"size",d->size,1);num(&o,"download",d->download,1);num(&o,"win",d->os_windows,1);num(&o,"other",d->os_other,1);num(&o,"arch",d->arch,1);
  num(&o,"lowviolence",d->lowviolence,1);num(&o,"optional",d->optional,1);num(&o,"shared",d->shared_install,1);num(&o,"system",d->system_defined,1);num(&o,"realm_other",d->other_realm,1);put(&o,",\"language\":");str(&o,d->language);put(&o,"}");}
 put(&o,"],\"launch\":[");
 for(uint32_t i=0;i<in->launch_count;++i){const SteamLaunchOption *l=&in->launch[i];if(i)put(&o,",");put(&o,"{\"exe\":");str(&o,l->executable);put(&o,",\"args\":");str(&o,l->arguments);put(&o,",\"dir\":");str(&o,l->working_dir);
  put(&o,",\"desc\":");str(&o,l->description);put(&o,",\"beta\":");str(&o,l->beta_key);num(&o,"win",l->os_windows,1);num(&o,"other",l->os_other,1);num(&o,"arch",l->arch,1);num(&o,"default",l->is_default,1);put(&o,"}");}
 put(&o,"],\"cloud\":[");
 for(uint32_t i=0;i<in->cloud_count;++i){const SteamCloudRule *r=&in->cloud[i];if(i)put(&o,",");put(&o,"{\"root\":");str(&o,r->root);put(&o,",\"path\":");str(&o,r->path);put(&o,",\"pattern\":");str(&o,r->pattern);
  num(&o,"recursive",r->recursive,1);num(&o,"win",r->os_windows,1);num(&o,"other",r->os_other,1);put(&o,"}");}
 put(&o,"]}");
}
size_t test_server_size(void){return sizeof(SteamCdnServer);}
void test_servers_json(const SteamCdnServer *s,unsigned n,char *json,size_t cap){
 Out o={json,0,cap};if(cap)json[0]=0;put(&o,"[");
 for(unsigned i=0;i<n;++i){if(i)put(&o,",");put(&o,"{\"host\":");str(&o,s[i].host);put(&o,",\"vhost\":");str(&o,s[i].vhost);put(&o,",\"type\":");str(&o,s[i].type);num(&o,"https",s[i].https,1);num(&o,"load",s[i].weighted_load,1);num(&o,"cell",s[i].cell_id,1);put(&o,"}");}
 put(&o,"]");
}
