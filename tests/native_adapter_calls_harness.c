/* SPDX-License-Identifier: GPL-3.0-or-later
 * Network worker native calls (network_native_submit/call/poll/withdraw),
 * catalog ownership and the RAM cover capacity used by the download manager.
 * Runs the production network_client.c (native backend) with
 * native_adapter_fake.c. Prints one JSON object; asserts abort on failure. */
#include "network_client.h"
#include "steam_artwork.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
void adapter_fault(int);
void adapter_cover_fixture(const char *);
void diag_emit(diag_event event,int result,int code){(void)event;(void)result;(void)code;}
static pthread_t worker_thread;static atomic_int runs,worker_seen;
typedef struct {unsigned sleep_ms;int result;atomic_int ran;void *native;} Work;
static int run(void *ctx,struct SteamNative *native){
 Work *w=ctx;pthread_t self=pthread_self();
 if(!atomic_exchange(&worker_seen,1))worker_thread=self;else assert(pthread_equal(worker_thread,self));
 w->native=native;atomic_fetch_add(&w->ran,1);atomic_fetch_add(&runs,1);if(w->sleep_ms)usleep(w->sleep_ms*1000u);return w->result;
}
static NetworkStatus idle(NetworkClient *c){NetworkStatus s;for(unsigned i=0;i<10000;++i){network_status(c,&s);if(!s.busy)return s;usleep(1000);}assert(0);return s;}
static NetworkStatus login(NetworkClient *c){assert(network_start(c,8)==0);NetworkStatus s=idle(c);for(unsigned i=0;i<2000&&s.auth_state!=3;++i){network_login_tick(c);usleep(1000);network_status(c,&s);}
 /* The worker can still be loading cached metadata after auth_state becomes 3. */
 assert(s.auth_state==3);s=idle(c);assert(s.auth_state==3);return s;}
static NetworkNativeCall make(Work *w,const char *owner){NetworkNativeCall c;memset(&c,0,sizeof(c));c.run=run;c.context=w;snprintf(c.owner,sizeof(c.owner),"%s",owner);return c;}
static const NetworkStatus account={.auth_state=3,.auth_steam_id="76561198000000001"};
static void select_cover(NetworkClient *images,uint32_t id){CoverView v={0};for(unsigned i=0;i<5000;++i){network_cover_update(images,&account,id);network_cover_view(images,&v);if(v.appid==id&&v.state==COVER_READY)return;usleep(1000);}assert(!"cover");}
int main(int argc,char **argv){
 assert(argc==3);NetworkClient *c=network_create_with_store(argv[1]);assert(c);
 /* Before sign-in: refused as offline without running. */
 Work w0={0};NetworkNativeCall k=make(&w0,"");assert(network_native_call(c,&k,NULL)==NETWORK_CALL_OFFLINE);assert(!atomic_load(&w0.ran)&&k.state==NETWORK_CALL_DONE);
 assert(network_owns_app(c,20)==-1);
 login(c);
 /* Signed in, before the catalog: ownership unknown. */
 assert(network_owns_app(c,20)==-1);
 assert(network_start(c,14)==0);idle(c);
 assert(network_owns_app(c,20)==1&&network_owns_app(c,40)==1&&network_owns_app(c,99)==0&&network_owns_app(c,0)==-1);
 Work w1={.result=7};k=make(&w1,"76561198000000001");assert(network_native_call(c,&k,NULL)==7&&atomic_load(&w1.ran)==1&&w1.native);
 assert(!pthread_equal(worker_thread,pthread_self()));
 /* Another account's call is refused. */
 Work w2={0};k=make(&w2,"76561198000000002");assert(network_native_call(c,&k,NULL)==NETWORK_CALL_OFFLINE&&!atomic_load(&w2.ran));
 /* Invalid calls. */
 NetworkNativeCall bad;memset(&bad,0,sizeof(bad));assert(network_native_submit(c,&bad)==-1);memset(bad.owner,'1',sizeof(bad.owner));bad.run=run;assert(network_native_submit(c,&bad)==-1);
 /* A queued call is withdrawn (never runs); a running one is awaited. */
 Work slow={.sleep_ms=300},q1={0};NetworkNativeCall ks=make(&slow,""),kq=make(&q1,"");
 assert(network_native_submit(c,&ks)==0);for(unsigned i=0;i<2000&&!atomic_load(&slow.ran);++i)usleep(500);assert(atomic_load(&slow.ran));
 assert(network_native_submit(c,&kq)==0);assert(network_native_submit(c,&kq)==-1);assert(!network_native_poll(c,&kq));
 network_native_withdraw(c,&kq);assert(kq.state==NETWORK_CALL_DONE&&kq.result==-2&&!atomic_load(&q1.ran));
 network_native_withdraw(c,&ks);assert(ks.state==NETWORK_CALL_DONE&&ks.result==0);
 /* Cancel flag while queued: the blocking call returns cancelled. */
 Work slow2={.sleep_ms=200},q2={0};NetworkNativeCall k2=make(&slow2,""),k3=make(&q2,"");atomic_int cancel;atomic_init(&cancel,1);
 assert(network_native_submit(c,&k2)==0);assert(network_native_call(c,&k3,&cancel)==-2&&!atomic_load(&q2.ran));network_native_withdraw(c,&k2);
 /* Queue bound. */
 Work blocker={.sleep_ms=200};NetworkNativeCall kb=make(&blocker,"");assert(network_native_submit(c,&kb)==0);
 for(unsigned i=0;i<2000&&!atomic_load(&blocker.ran);++i)usleep(500);
 Work many[NETWORK_CALL_QUEUE+1];NetworkNativeCall km[NETWORK_CALL_QUEUE+1];unsigned queued=0;
 for(unsigned i=0;i<=NETWORK_CALL_QUEUE;++i){memset(&many[i],0,sizeof(many[i]));km[i]=make(&many[i],"");if(!network_native_submit(c,&km[i]))++queued;}
 assert(queued==NETWORK_CALL_QUEUE);
 for(unsigned i=0;i<NETWORK_CALL_QUEUE;++i)network_native_withdraw(c,&km[i]);network_native_withdraw(c,&kb);
 /* Jobs and calls interleave: a catalog refresh still completes while calls are queued. */
 Work w3={.sleep_ms=20};NetworkNativeCall k4=make(&w3,"");assert(network_native_submit(c,&k4)==0);assert(network_start(c,14)==0);NetworkStatus s=idle(c);assert(s.licenses_state==2);network_native_withdraw(c,&k4);
 /* Stopping: queued calls complete as cancelled. */
 Work slow3={.sleep_ms=200},q3={0};NetworkNativeCall k5=make(&slow3,""),k6=make(&q3,"");assert(network_native_submit(c,&k5)==0);
 for(unsigned i=0;i<2000&&!atomic_load(&slow3.ran);++i)usleep(500);assert(network_native_submit(c,&k6)==0);
 network_destroy(c);assert(k6.state==NETWORK_CALL_DONE&&k6.result==-2&&!atomic_load(&q3.ran)&&k5.state==NETWORK_CALL_DONE);
 /* Wave 4: a restart shows the saved library at once, but licence gates wait for a sync with Steam. */
 c=network_create_with_store(argv[1]);assert(c);NetworkStatus cached=login(c);
 assert(cached.licenses_state==2&&cached.metadata_from_disk);
 assert(network_owns_app(c,20)==1&&network_owns_app_live(c,20)==-2&&network_owns_app_live(c,99)==-1);   /* saved list: listed -2, unlisted unknown */
 assert(network_start(c,14)==0);idle(c);
 assert(network_owns_app_live(c,20)==1&&network_owns_app_live(c,99)==0&&network_owns_app_live(c,0)==-1);
 network_destroy(c);
 /* Cover RAM capacity. */
 adapter_cover_fixture(argv[2]);SteamArtwork *map=memory_calloc(30,sizeof(*map));assert(map);
 for(unsigned i=0;i<30;++i){map[i].appid=i+1;strcpy(map[i].path,"library_600x900.jpg");}assert(!steam_artwork_replace(account.auth_steam_id,map,30));
 NetworkClient *images=network_create_with_store(argv[1]);assert(images);
 for(unsigned i=1;i<=20;++i)select_cover(images,i);
 unsigned entries,bytes;network_cover_stats(images,&entries,&bytes);assert(entries==20);
 network_cover_capacity(images,4);network_cover_stats(images,&entries,&bytes);assert(entries==4&&bytes==4u*COVER_PIXELS*sizeof(uint32_t));
 CoverView v={0};network_cover_update(images,&account,20);network_cover_view(images,&v);assert(v.appid==20&&v.state==COVER_READY); /* most recent kept */
 for(unsigned i=21;i<=26;++i)select_cover(images,i);network_cover_stats(images,&entries,&bytes);assert(entries==4);
 network_cover_capacity(images,0);for(unsigned i=1;i<=10;++i)select_cover(images,i);network_cover_stats(images,&entries,&bytes);assert(entries==14);
 network_destroy(images);steam_artwork_clear();
 MemoryStats m;memory_stats(&m);assert(m.current==0);
 printf("{\"native_calls\":true,\"worker_thread\":true,\"offline_and_owner\":true,\"withdraw\":true,\"queue_bound\":true,\"stop\":true,\"cover_capacity\":true,\"live_licences\":true,\"runs\":%d}\n",atomic_load(&runs));
 return 0;
}
