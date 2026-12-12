/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "network_client.h"
#include "steam_artwork.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <stdatomic.h>
#include <errno.h>
#include "cover_choice.h"
#include "net_platform.h"
#include "provider.h"
#include "steam_transport.h"
#include <stdlib.h>
#include <sys/stat.h>
#include "cover_cache.h"
#include "sgdb_match.h"
#include <time.h>
void adapter_sgdb(int present,int mode,const char *image);
unsigned adapter_sgdb_fetches(void);
unsigned adapter_sgdb_lists(void);
const char *adapter_sgdb_last_url(void);
unsigned adapter_sgdb_searches(void);
const char *adapter_sgdb_last_query(void);
void adapter_fault(int);
void adapter_cover_fixture(const char *);
void adapter_cover_delay(unsigned);
unsigned adapter_cover_inflight_max(void);
int network_test_commit_catalog(NetworkClient *,ContractApp *,uint32_t);
unsigned adapter_cover_calls(void);
void adapter_large_mode(int);
void adapter_hero_fixture(const char *);
unsigned adapter_asset_calls(void);
unsigned adapter_asset_started(void);
const char *adapter_asset_path(unsigned);
static atomic_int image_failure;
void diag_emit(diag_event event,int result,int code){(void)code;if(event==DIAG_STEAM_RESULT&&result>=21&&result<=24)atomic_store(&image_failure,result);assert(event!=DIAG_STEAM_FAILED);}
static NetworkStatus account={.auth_state=3,.auth_steam_id="76561198000000001"};
static void select_cover(NetworkClient *images,uint32_t id,int expected){
 CoverView view={0};
 for(unsigned i=0;i<5000;++i){network_cover_update(images,&account,id);network_cover_view(images,&view);if(view.appid==id&&view.state==expected)return;usleep(1000);}
 assert(!"cover worker did not finish");
}
/* Full-quality cover of (id, kind): waits for the expected state; READY hands the pixels over once. */
static void select_large(NetworkClient *images,uint32_t id,int kind,int expected){
 unsigned want_w=0,want_h=0;assert(!cover_kind_size(kind,&want_w,&want_h));
 for(unsigned i=0;i<5000;++i){
  network_large_update(images,&account,id,kind);uint32_t *pixels=NULL;unsigned w=0,h=0;int state=network_large_take(images,id,kind,&pixels,&w,&h);
  if(state==COVER_READY){assert(expected==COVER_READY&&pixels&&w==want_w&&h==want_h&&pixels[(size_t)w*h/2]!=0x172638);memory_free(pixels);
   assert(network_large_take(images,id,kind,&pixels,&w,&h)==COVER_NONE&&!pixels);return;}   /* handed over exactly once */
  assert(!pixels);if(state==expected&&expected!=COVER_READY)return;usleep(1000);
 }
 assert(!"large cover worker did not finish");
}
/* The picker of id: drives the worker (network_cover_update schedules its jobs) until the listing and every preview ended. */
static NetworkPickStatus pick_all(NetworkClient *images,uint32_t id){
 NetworkPickStatus st;network_cover_pick(images,&account,id);
 for(unsigned i=0;i<10000;++i){
  network_cover_update(images,&account,0);network_cover_pick_status(images,&st);
  int loading=st.state==NET_PICK_LISTING;for(unsigned k=0;k<st.count;++k)loading|=st.items[k].state==COVER_LOADING;
  if(st.appid==id&&!loading&&st.state!=NET_PICK_NONE)return st;usleep(1000);
 }
 assert(!"picker did not finish");return st;
}
static int apply_wait(NetworkClient *images,uint32_t id,uint32_t index,uint32_t *epoch){
 assert(!network_cover_apply(images,&account,id,index));
 for(unsigned i=0;i<10000;++i){network_cover_update(images,&account,0);uint32_t a=0,changed=0;int st=network_cover_apply_state(images,&a,epoch,&changed);
  if(a==id&&(st==NET_APPLY_DONE||st==NET_APPLY_FAILED)){if(st==NET_APPLY_DONE)assert(changed==id);return st;}usleep(1000);}
 assert(!"apply did not finish");return -1;
}
/* Item 15: a second provider (Epic stand-in) whose account is not the NetworkClient's: its artwork owner alone opens
 * its covers - no Steam account. */
static const char *fake_image;
static Provider *fp_create(atomic_int *c,const char *d){(void)c;(void)d;return NULL;}
static void fp_destroy(Provider *p){(void)p;}
static int fp_int(Provider *p){(void)p;return 0;}
static void fp_void(Provider *p){(void)p;}
static void fp_status(const Provider *p,ProviderStatus *s){(void)p;memset(s,0,sizeof(*s));}
static int fp_library(Provider *p,MetadataSnapshot *o){(void)p;(void)o;return STEAM_IO_PROTOCOL;}
static int fp_known(const char *owner,uint32_t id){return owner&&!strcmp(owner,"0123456789abcdef0123456789abcdef")&&GAME_ID_PROVIDER(id)==PROVIDER_EPIC&&GAME_ID_LOCAL(id)<10;}
static atomic_uint fp_calls;
static int fp_cover(const char *owner,uint32_t id,atomic_int *c,unsigned char **body,size_t *size){
 (void)owner;(void)id;(void)c;atomic_fetch_add(&fp_calls,1);FILE *f=fopen(fake_image,"rb");if(!f)return STEAM_IO_ERROR;unsigned char *b=memory_alloc(COVER_MAX_BYTES);
 size_t n=b?fread(b,1,COVER_MAX_BYTES,f):0;fclose(f);if(!n){memory_free(b);return STEAM_IO_ERROR;}*body=b;*size=n;return 0;}
static unsigned fp_refs(const char *o,uint32_t id,int k,char r[][PROVIDER_REF_MAX],unsigned cap){(void)o;(void)id;(void)k;(void)r;(void)cap;return 0;}
static int fp_asset(uint32_t id,const char *r,size_t l,atomic_int *c,unsigned char **b,size_t *n){(void)id;(void)r;(void)l;(void)c;(void)b;(void)n;return STEAM_IO_NOT_FOUND;}
static char fp_owner[33]="0123456789abcdef0123456789abcdef";
static void fp_artwork_owner(char *out,size_t cap){snprintf(out,cap,"%s",fp_owner);}
static const ProviderOps fake_epic={.id=PROVIDER_EPIC,.key="epic",.label="Epic Games",.create=fp_create,.destroy=fp_destroy,.login_begin=fp_int,.login_poll=fp_int,
 .login_cancel=fp_void,.restore=fp_int,.reconnect=fp_int,.interrupt=fp_void,.logout=fp_int,.finish_logout=fp_int,.status=fp_status,.library=fp_library,
 .artwork_known=fp_known,.cover=fp_cover,.artwork_refs=fp_refs,.asset=fp_asset,.artwork_owner=fp_artwork_owner};
/* Titles of the Epic stand-in's games for the SteamGridDB search (sgdb_fake.c answers by title). */
static int fake_title(void *context,uint32_t id,char *out,size_t cap){
 (void)context;static const char *const t[10]={0,0,0,"Gra Jedna","Gra Dwie","Nic","Inna","Pusta","Gra Jedna","Gra Jedna"};
 unsigned k=GAME_ID_LOCAL(id);if(GAME_ID_PROVIDER(id)!=PROVIDER_EPIC||k>=10||!t[k])return 1;snprintf(out,cap,"%s",t[k]);return 0;}
static NetworkStatus idle(NetworkClient *c){NetworkStatus s;for(unsigned i=0;i<5000;++i){network_status(c,&s);if(!s.busy)return s;usleep(1000);}assert(0);return s;}
int main(int argc,char **argv){
 assert(argc==4);adapter_cover_fixture(argv[2]);adapter_hero_fixture(argv[3]);SteamArtwork *map=memory_calloc(67,sizeof(*map));assert(map);
 for(unsigned i=0;i<67;++i){map[i].appid=i+1;strcpy(map[i].path,"library_600x900.jpg");}
 strcpy(map[4].path,"0123456789abcdef0123456789abcdef01234567/library_600x900.jpg");   /* PICS custom capsule of app 5 */assert(!steam_artwork_replace(account.auth_steam_id,map,67));
 NetworkClient *images=network_create_with_store(argv[1]);assert(images);
 for(unsigned i=1;i<=64;++i)select_cover(images,i,COVER_READY);
 unsigned entries,bytes;network_cover_stats(images,&entries,&bytes);assert(entries==64&&bytes==64*COVER_PIXELS*sizeof(uint32_t));assert(adapter_cover_calls()==64);
 select_cover(images,1,COVER_READY);assert(adapter_cover_calls()==64);network_destroy(images);
 /* A fresh worker has no RAM thumbnails. CDN is offline; all 64 still load
  * from the authenticated private disk cache without another HTTP request. */
 adapter_fault(4);images=network_create_with_store(argv[1]);assert(images);
 for(unsigned i=1;i<=64;++i)select_cover(images,i,COVER_READY);assert(adapter_cover_calls()==64);
 select_cover(images,65,COVER_UNAVAILABLE);unsigned calls=adapter_cover_calls();assert(calls==65&&atomic_load(&image_failure)==23);
 select_cover(images,65,COVER_UNAVAILABLE);assert(adapter_cover_calls()==calls);
 /* No retry loop while hovering. Leaving and returning retries immediately,
  * for transport failure, HTTP404 and malformed images alike. */
 adapter_fault(0);usleep(3100000);select_cover(images,65,COVER_UNAVAILABLE);assert(adapter_cover_calls()==65);
 select_cover(images,1,COVER_READY);select_cover(images,65,COVER_READY);assert(adapter_cover_calls()==66);
 adapter_fault(6);select_cover(images,66,COVER_UNAVAILABLE);assert(adapter_cover_calls()==67);select_cover(images,1,COVER_READY);adapter_fault(0);select_cover(images,66,COVER_READY);assert(adapter_cover_calls()==68);
 adapter_fault(5);select_cover(images,67,COVER_UNAVAILABLE);assert(adapter_cover_calls()==69&&atomic_load(&image_failure)==24);select_cover(images,1,COVER_READY);adapter_fault(0);select_cover(images,67,COVER_READY);assert(adapter_cover_calls()==70);
 select_cover(images,68,COVER_UNAVAILABLE);assert(adapter_cover_calls()==70&&atomic_load(&image_failure)==21);
 /* Full-quality covers: the 2x capsule is missing, the 1x one is used; the carousel size comes from the
  * disk-cached 420x630 master without another request; heroes have their own asset and cache. */
 adapter_large_mode(1);select_large(images,2,COVER_KIND_DETAIL,COVER_READY);
 assert(adapter_asset_calls()==2&&!strcmp(adapter_asset_path(0),"library_600x900_2x.jpg")&&!strcmp(adapter_asset_path(1),"library_600x900.jpg"));
 for(unsigned i=0;i<50;++i){uint32_t *p=NULL;network_large_update(images,&account,2,COVER_KIND_DETAIL);assert(network_large_take(images,2,COVER_KIND_DETAIL,&p,NULL,NULL)==COVER_NONE&&!p);usleep(1000);}
 assert(adapter_asset_calls()==2);
 select_large(images,2,COVER_KIND_CAROUSEL,COVER_READY);assert(adapter_asset_calls()==2);
 select_large(images,3,COVER_KIND_HERO,COVER_READY);assert(adapter_asset_calls()==3&&!strcmp(adapter_asset_path(2),"library_hero.jpg"));
 /* A fresh worker (no RAM state) still has both on disk. */
 network_destroy(images);images=network_create_with_store(argv[1]);assert(images);
 select_large(images,2,COVER_KIND_DETAIL,COVER_READY);select_large(images,3,COVER_KIND_HERO,COVER_READY);assert(adapter_asset_calls()==3);
 /* Items 1/6: an offline start (7 with the saved owner, CDN unreachable) shows every cached cover from the disk. */
 network_destroy(images);images=network_create_with_store(argv[1]);assert(images);
 account.auth_state=7;adapter_fault(4);adapter_large_mode(3);
 for(unsigned i=1;i<=4;++i)select_cover(images,i,COVER_READY);assert(adapter_cover_calls()==70);
 select_large(images,2,COVER_KIND_DETAIL,COVER_READY);select_large(images,3,COVER_KIND_HERO,COVER_READY);assert(adapter_asset_calls()==3);
 account.auth_state=3;adapter_fault(0);adapter_large_mode(0);
 /* Nothing anywhere: 2x, 1x, the PICS 2x sibling, the PICS capsule; then a 30 s pause for that cover. */
 adapter_large_mode(2);select_large(images,5,COVER_KIND_DETAIL,COVER_UNAVAILABLE);assert(adapter_asset_calls()==7);
 assert(!strcmp(adapter_asset_path(5),"0123456789abcdef0123456789abcdef01234567/library_600x900_2x.jpg")&&!strcmp(adapter_asset_path(6),"0123456789abcdef0123456789abcdef01234567/library_600x900.jpg"));
 select_large(images,2,COVER_KIND_CAROUSEL,COVER_READY);select_large(images,5,COVER_KIND_DETAIL,COVER_UNAVAILABLE);assert(adapter_asset_calls()==7);
 adapter_large_mode(3);select_large(images,6,COVER_KIND_DETAIL,COVER_UNAVAILABLE);assert(adapter_asset_calls()==8);   /* a transport error stops at once */
 select_large(images,99,COVER_KIND_DETAIL,COVER_UNAVAILABLE);assert(adapter_asset_calls()==8);                       /* not in this account's library */
 /* An owner change cancels the request in flight; nothing is published to the next account. */
 adapter_large_mode(4);unsigned started=adapter_asset_started();network_large_update(images,&account,7,COVER_KIND_DETAIL);
 for(unsigned i=0;i<5000&&adapter_asset_started()==started;++i){network_large_update(images,&account,7,COVER_KIND_DETAIL);usleep(1000);}
 assert(adapter_asset_started()==started+1);
 NetworkStatus other=account;strcpy(other.auth_steam_id,"76561198000000002");network_large_update(images,&other,7,COVER_KIND_DETAIL);
 for(unsigned i=0;i<5000;++i){NetworkStatus s;network_status(images,&s);if(!s.busy)break;usleep(1000);}
 {uint32_t *p=NULL;assert(network_large_take(images,7,COVER_KIND_DETAIL,&p,NULL,NULL)!=COVER_READY&&!p);}
 adapter_large_mode(0);select_large(images,7,COVER_KIND_DETAIL,COVER_READY);
 /* Review: leaving a large cover while it downloads cancels the job, so new thumbnails do not wait behind it. */
 adapter_large_mode(4);started=adapter_asset_started();network_large_update(images,&account,8,COVER_KIND_DETAIL);
 for(unsigned i=0;i<5000&&adapter_asset_started()==started;++i){network_large_update(images,&account,8,COVER_KIND_DETAIL);usleep(1000);}
 assert(adapter_asset_started()==started+1);
 {uint64_t t0=np_milliseconds();network_large_update(images,&account,0,COVER_KIND_DETAIL);
  for(unsigned i=0;i<5000;++i){NetworkStatus s;network_status(images,&s);if(!s.busy)break;usleep(1000);}
  NetworkStatus s;network_status(images,&s);assert(!s.busy&&np_milliseconds()-t0<1500);}
 adapter_large_mode(0);select_large(images,8,COVER_KIND_DETAIL,COVER_READY);
 /* Custom covers: Steam's assets of the app + SteamGridDB grids, a preview each, a choice applied, restored. */
 adapter_large_mode(0);adapter_sgdb(1,0,argv[2]);
 NetworkPickStatus st=pick_all(images,2);
 assert(st.state==NET_PICK_READY&&st.sgdb==NET_SGDB_OK&&st.count==7&&!st.custom&&adapter_sgdb_lists()==1);
 int kinds[7]={NET_PICK_STEAM_2X,NET_PICK_STEAM_1X,NET_PICK_STEAM_HEADER,NET_PICK_STEAM_CAPSULE,NET_PICK_STEAM_HERO,NET_PICK_SGDB,NET_PICK_SGDB};
 for(unsigned i=0;i<7;++i)assert(st.items[i].kind==kinds[i]&&st.items[i].state==COVER_READY&&!st.items[i].chosen);
 assert(adapter_sgdb_fetches()==2&&strstr(adapter_sgdb_last_url(),"/thumb/"));   /* previews from the thumbnails, without the key */
 {uint32_t *px=memory_alloc(COVER_PIXELS*sizeof(uint32_t));assert(px&&!network_cover_pick_pixels(images,6,px)&&network_cover_pick_pixels(images,7,px)==-1);memory_free(px);}
 assert(network_cover_apply(images,&account,2,7)==-1&&errno==EINVAL);              /* no such candidate */
 uint32_t epoch=0;assert(apply_wait(images,2,6,&epoch)==NET_APPLY_DONE&&epoch==1);
 assert(adapter_sgdb_fetches()==3&&strstr(adapter_sgdb_last_url(),"/grid/"));       /* the full grid, once */
 {CoverChoice ch;assert(!cover_choice_get(argv[1],2,&ch)&&ch.source==COVER_SOURCE_SGDB&&!strcmp(ch.ref,adapter_sgdb_last_url()));}
 network_cover_pick_status(images,&st);assert(st.custom&&st.items[6].chosen&&!st.items[5].chosen);
 /* The details master comes from the disk (written by the apply), the RAM thumbnail was replaced. */
 unsigned assets=adapter_asset_calls();select_large(images,2,COVER_KIND_DETAIL,COVER_READY);select_cover(images,2,COVER_READY);
 assert(adapter_asset_calls()==assets&&adapter_sgdb_fetches()==3);
 /* A Steam asset (landscape header, letterboxed) for another game. */
 st=pick_all(images,9);assert(st.count==7&&st.items[2].kind==NET_PICK_STEAM_HEADER);
 assert(apply_wait(images,9,2,&epoch)==NET_APPLY_DONE&&epoch==2);
 {CoverChoice ch;assert(!cover_choice_get(argv[1],9,&ch)&&ch.source==COVER_SOURCE_STEAM&&!strcmp(ch.ref,"header.jpg"));}
 /* A choice without disk caches (other console, evicted entry): the thumbnail job fetches the chosen image. */
 {SteamArtwork *more=memory_calloc(69,sizeof(*more));assert(more);for(unsigned i=0;i<67;++i){more[i].appid=i+1;strcpy(more[i].path,"library_600x900.jpg");}
  more[67].appid=200;strcpy(more[67].path,"library_600x900.jpg");more[68].appid=201;strcpy(more[68].path,"library_600x900.jpg");
  assert(!steam_artwork_replace(account.auth_steam_id,more,69));}
 {CoverChoice ch;memset(&ch,0,sizeof(ch));ch.appid=200;ch.source=COVER_SOURCE_SGDB;
  snprintf(ch.ref,sizeof(ch.ref),"https://cdn2.steamgriddb.com/grid/%032x.png",0xbeefu);assert(!cover_choice_put(argv[1],&ch));
  unsigned before=adapter_sgdb_fetches();select_cover(images,200,COVER_READY);assert(adapter_sgdb_fetches()==before+1&&!strcmp(adapter_sgdb_last_url(),ch.ref));}
 /* Review: a saved choice whose image is gone (404/410) falls back to Steam's default instead of no cover; the choice stays. */
 {CoverChoice ch;memset(&ch,0,sizeof(ch));ch.appid=201;ch.source=COVER_SOURCE_SGDB;
  snprintf(ch.ref,sizeof(ch.ref),"https://cdn2.steamgriddb.com/grid/%032x.png",0xdeadu);assert(!cover_choice_put(argv[1],&ch));
  adapter_sgdb(1,3,argv[2]);unsigned before=adapter_sgdb_fetches(),covers=adapter_cover_calls(),assets=adapter_asset_calls();
  select_cover(images,201,COVER_READY);assert(adapter_sgdb_fetches()==before+1&&adapter_cover_calls()==covers+1);
  select_large(images,201,COVER_KIND_DETAIL,COVER_READY);assert(adapter_sgdb_fetches()==before+2&&adapter_asset_calls()>assets);
  CoverChoice kept;assert(!cover_choice_get(argv[1],201,&kept)&&!strcmp(kept.ref,ch.ref));adapter_sgdb(1,0,argv[2]);}
 /* "Przywróć okładkę Steam": Steam's default again, the choice is gone. */
 assert(apply_wait(images,2,NETWORK_COVER_RESTORE,&epoch)==NET_APPLY_DONE&&epoch==3);
 {CoverChoice ch;assert(cover_choice_get(argv[1],2,&ch)==1);}
 network_cover_pick_status(images,&st);assert(st.appid==9&&st.custom&&st.items[2].chosen);   /* the open picker is another game's */
 st=pick_all(images,2);assert(!st.custom&&!st.items[6].chosen&&!st.items[5].chosen);
 /* SteamGridDB refuses the key / no key: Steam's assets only, the state tells why. */
 adapter_sgdb(1,1,argv[2]);st=pick_all(images,3);assert(st.sgdb==NET_SGDB_KEY_REFUSED&&st.count==5);
 adapter_sgdb(0,0,argv[2]);st=pick_all(images,4);assert(st.sgdb==NET_SGDB_NO_KEY&&st.count==5);
 st=pick_all(images,99);assert(st.state==NET_PICK_FAILED&&!st.count);                /* not in this account's library */
 network_cover_pick(images,&account,0);network_cover_pick_status(images,&st);assert(!st.appid&&st.state==NET_PICK_NONE&&!st.count);
 /* Item 15: Epic covers without a Steam account (signed out, state 0); a change of the Epic account drops the RAM covers. */
 fake_image=argv[2];assert(!provider_register(&fake_epic));
 {NetworkStatus steam=account;memset(&account,0,sizeof(account));
  select_cover(images,GAME_ID(PROVIDER_EPIC,3),COVER_READY);select_cover(images,GAME_ID(PROVIDER_EPIC,4),COVER_READY);assert(atomic_load(&fp_calls)==2);
  /* A Steam game without a Steam account: its cover comes from the disk (public, an installed game keeps it), nothing
   * is downloaded; one that was never stored stays unavailable. */
  {unsigned calls=adapter_cover_calls();select_cover(images,1,COVER_READY);select_cover(images,250,COVER_UNAVAILABLE);assert(adapter_cover_calls()==calls);}
  select_cover(images,GAME_ID(PROVIDER_EPIC,3),COVER_READY);assert(atomic_load(&fp_calls)==2);   /* disk/RAM, no fetch */
  /* Epic signed out: the RAM covers go (owner change), the disk keeps them - shown again without a request. */
  strcpy(fp_owner,"");network_cover_update(images,&account,0);network_cover_stats(images,&entries,&bytes);assert(!entries);
  select_cover(images,GAME_ID(PROVIDER_EPIC,4),COVER_READY);select_cover(images,GAME_ID(PROVIDER_EPIC,7),COVER_UNAVAILABLE);assert(atomic_load(&fp_calls)==2);
  strcpy(fp_owner,"0123456789abcdef0123456789abcdef");account=steam;}
 /* 2026-10-29: SteamGridDB for games outside Steam - the picker by title, "Szukaj inną nazwą…", automatic covers. */
 {network_cover_titles(images,fake_title,NULL);adapter_sgdb(1,0,argv[2]);sgdb_gate_reset();
  uint32_t e3=GAME_ID(PROVIDER_EPIC,3),e4=GAME_ID(PROVIDER_EPIC,4),e5=GAME_ID(PROVIDER_EPIC,5),e6=GAME_ID(PROVIDER_EPIC,6),e7=GAME_ID(PROVIDER_EPIC,7),
           e8=GAME_ID(PROVIDER_EPIC,8),e9=GAME_ID(PROVIDER_EPIC,9),ep=0;
  unsigned searches=adapter_sgdb_searches();
  /* The picker of an Epic game: the provider's images (none here) + the grids of the exact title match. */
  NetworkPickStatus st=pick_all(images,e3);
  assert(st.state==NET_PICK_READY&&st.sgdb==NET_SGDB_OK&&st.sgdb_search&&!strcmp(st.sgdb_title,"Gra Jedna\xe2\x84\xa2")&&st.count==2);
  assert(st.items[0].kind==NET_PICK_SGDB&&st.items[0].state==COVER_READY&&st.items[1].state==COVER_READY);
  assert(adapter_sgdb_searches()==searches+1&&!strcmp(adapter_sgdb_last_query(),"Gra Jedna"));
  /* Nothing found: NO_MATCH; "Szukaj inną nazwą…" lists the typed name's grids (RAM only, this game only). */
  st=pick_all(images,e5);assert(st.sgdb==NET_SGDB_NO_MATCH&&!st.count&&!st.sgdb_title[0]&&st.sgdb_search);
  assert(network_cover_pick_query(images,e6,"Inna")==-1&&errno==ENOENT);
  assert(network_cover_pick_query(images,2,"Inna")==-1&&errno==EINVAL);
  assert(network_cover_pick_query(images,e5,"   ")==-1&&errno==EINVAL);
  assert(!network_cover_pick_query(images,e5,"  Gra Jedna "));
  st=pick_all(images,e5);assert(st.sgdb==NET_SGDB_OK&&st.count==2&&!strcmp(adapter_sgdb_last_query(),"Gra Jedna"));
  /* No exact name: the first result (the picker says which game it is). */
  st=pick_all(images,e6);assert(st.sgdb==NET_SGDB_OK&&st.count==2&&!strcmp(st.sgdb_title,"Co\xc5\x9b innego"));
  st=pick_all(images,e5);assert(st.sgdb==NET_SGDB_OK&&st.count==2);   /* reopened: still the typed name */
  st=pick_all(images,e7);assert(st.sgdb==NET_SGDB_EMPTY&&!st.count&&!strcmp(st.sgdb_title,"Pusta"));
  /* Key refused, no key, 429. */
  adapter_sgdb(1,1,argv[2]);st=pick_all(images,e4);assert(st.sgdb==NET_SGDB_KEY_REFUSED&&!st.count);
  adapter_sgdb(0,0,argv[2]);st=pick_all(images,e3);assert(st.sgdb==NET_SGDB_NO_KEY&&!st.count&&!st.sgdb_search);
  adapter_sgdb(1,4,argv[2]);st=pick_all(images,e4);assert(st.sgdb==NET_SGDB_RATE&&!st.count);sgdb_gate_reset();adapter_sgdb(1,0,argv[2]);
  /* A title-search grid chosen for e3: the player's cover. */
  st=pick_all(images,e3);assert(st.count==2&&apply_wait(images,e3,1,&ep)==NET_APPLY_DONE);
  {CoverChoice ch;assert(!cover_choice_get(argv[1],e3,&ch)&&ch.source==COVER_SOURCE_SGDB);}
  network_cover_pick(images,&account,0);
  /* Automatic covers ("Okładki SteamGridDB dla GOG i Epic"). */
  unsigned fetches=adapter_sgdb_fetches(),covers=atomic_load(&fp_calls);searches=adapter_sgdb_searches();
  network_cover_sgdb_auto(images,1);
  /* Ambiguous title: the provider's cover (here from the disk), the decision cached. */
  select_cover(images,e4,COVER_READY);assert(adapter_sgdb_searches()==searches+1&&adapter_sgdb_fetches()==fetches&&atomic_load(&fp_calls)==covers);
  {SgdbMatch m;assert(!sgdb_match_get(argv[1],e4,&m)&&m.state==SGDB_MATCH_MISSING&&sgdb_match_fresh(&m,(uint32_t)time(NULL)));}
  /* The player's cover wins: no search. */
  select_cover(images,e3,COVER_READY);assert(adapter_sgdb_searches()==searches+1);
  {SgdbMatch m;assert(sgdb_match_get(argv[1],e3,&m)==1);}
  /* Unambiguous: the top-rated grid (the second, score 5) is the cover; one download fills the thumbnail and the master. */
  select_cover(images,e8,COVER_READY);assert(adapter_sgdb_searches()==searches+2&&adapter_sgdb_fetches()==fetches+1&&atomic_load(&fp_calls)==covers);
  {char want[SGDB_URL_MAX];snprintf(want,sizeof(want),"https://cdn2.steamgriddb.com/grid/%032x.png",501u*16u+1u);assert(!strcmp(adapter_sgdb_last_url(),want));
   SgdbMatch m;assert(!sgdb_match_get(argv[1],e8,&m)&&m.state==SGDB_MATCH_FOUND&&m.game==501&&m.applied==(SGDB_APPLIED_THUMB|SGDB_APPLIED_MASTER));}
  select_large(images,e8,COVER_KIND_DETAIL,COVER_READY);assert(adapter_sgdb_fetches()==fetches+1);
  /* A fresh worker: covers from the disk, decisions from sgdb-matches.bin - no request. */
  network_destroy(images);images=network_create_with_store(argv[1]);assert(images);network_cover_titles(images,fake_title,NULL);network_cover_sgdb_auto(images,1);
  select_cover(images,e8,COVER_READY);select_cover(images,e4,COVER_READY);select_cover(images,e3,COVER_READY);
  assert(adapter_sgdb_searches()==searches+2&&adapter_sgdb_fetches()==fetches+1&&atomic_load(&fp_calls)==covers);
  /* The cover fetchers (prefetch, "Pobierz wszystkie okładki") take the same way. */
  {uint32_t want=e9;network_cover_prefetch(images,&account,&want,1);for(unsigned i=0;i<5000&&adapter_sgdb_fetches()<fetches+2;++i)usleep(1000);
   select_cover(images,e9,COVER_READY);network_cover_prefetch(images,&account,NULL,0);assert(adapter_sgdb_fetches()==fetches+2&&adapter_sgdb_searches()==searches+3);}
  /* A grid deleted from SteamGridDB (404): the provider's cover, searched again in an hour. */
  {assert(!network_cover_invalidate(images,e9));adapter_sgdb(1,3,argv[2]);covers=atomic_load(&fp_calls);select_cover(images,e9,COVER_READY);
   assert(atomic_load(&fp_calls)==covers+1);SgdbMatch m;uint32_t now=(uint32_t)time(NULL);
   assert(!sgdb_match_get(argv[1],e9,&m)&&m.state==SGDB_MATCH_MISSING&&sgdb_match_fresh(&m,now)&&!sgdb_match_fresh(&m,now+3601u));adapter_sgdb(1,0,argv[2]);}
  /* Off: the provider's cover comes back (the grid leaves the disk caches); the decision stays. */
  network_cover_sgdb_auto(images,0);covers=atomic_load(&fp_calls);fetches=adapter_sgdb_fetches();
  select_cover(images,e8,COVER_READY);assert(atomic_load(&fp_calls)==covers+1);
  {SgdbMatch m;assert(!sgdb_match_get(argv[1],e8,&m)&&m.state==SGDB_MATCH_FOUND&&m.applied==SGDB_APPLIED_MASTER);}
  select_large(images,e8,COVER_KIND_DETAIL,COVER_UNAVAILABLE);   /* the stand-in has no large artwork: the grid master is gone too */
  {SgdbMatch m;assert(!sgdb_match_get(argv[1],e8,&m)&&!m.applied);}
  /* On again: the kept decision, the image downloaded once more; "Przywróć okładkę" keeps the grid as the default. */
  network_cover_sgdb_auto(images,1);
  select_cover(images,e8,COVER_READY);select_large(images,e8,COVER_KIND_DETAIL,COVER_READY);
  assert(adapter_sgdb_fetches()==fetches+1&&adapter_sgdb_searches()==searches+3);
  assert(apply_wait(images,e8,NETWORK_COVER_RESTORE,&ep)==NET_APPLY_DONE&&adapter_sgdb_fetches()==fetches+2);
  {SgdbMatch m;assert(!sgdb_match_get(argv[1],e8,&m)&&m.applied==(SGDB_APPLIED_THUMB|SGDB_APPLIED_MASTER));}
  network_cover_sgdb_auto(images,0);sgdb_gate_reset();}
 select_cover(images,1,COVER_READY);
 NetworkClient *auth=network_create_with_store(argv[1]);assert(auth);assert(!network_logout(auth));NetworkStatus state=idle(auth);assert(state.logout_state==LOGOUT_COMPLETE);
  /* Steam's sign-out drops the RAM covers; the disk keeps thumbnails and masters (backlog "Okładki zostają w cache po
   * wylogowaniu"): both come back without a single request. */
 {NetworkStatus steam=account;account=state;network_cover_update(images,&account,0);network_cover_stats(images,&entries,&bytes);assert(!entries&&!bytes);
  unsigned calls=adapter_cover_calls(),assets=adapter_asset_calls();select_cover(images,1,COVER_READY);select_large(images,2,COVER_KIND_DETAIL,COVER_READY);
  assert(adapter_cover_calls()==calls&&adapter_asset_calls()==assets);account=steam;}
 network_destroy(auth);
 /* Parallel thumbnails: 32 uncached covers of the prefetch list run on the fetchers several at a time (50 ms each). */
 {SteamArtwork *more=memory_calloc(400,sizeof(*more));assert(more);for(unsigned i=0;i<400;++i){more[i].appid=i+1;strcpy(more[i].path,"library_600x900.jpg");}
  assert(!steam_artwork_replace(account.auth_steam_id,more,400));}
 network_cover_update(images,&account,0);
 {uint32_t want[32];for(unsigned i=0;i<32;++i)want[i]=300+i;unsigned calls=adapter_cover_calls();adapter_cover_delay(50);uint64_t t0=np_milliseconds();
  network_cover_prefetch(images,&account,want,32);
  for(unsigned i=0;i<5000&&adapter_cover_calls()<calls+32;++i)usleep(1000);
  uint64_t took=np_milliseconds()-t0;assert(adapter_cover_calls()==calls+32);
  assert(adapter_cover_inflight_max()>=2&&adapter_cover_inflight_max()<=NETWORK_COVER_FETCHERS+1);assert(took<32*50*2/3);
  for(unsigned i=0;i<200;++i){network_cover_stats(images,&entries,&bytes);if(entries>=32)break;usleep(1000);}
  for(unsigned i=0;i<32;++i)select_cover(images,want[i],COVER_READY);assert(adapter_cover_calls()==calls+32);   /* from RAM, no second request */
  /* A fetcher's failure is that visit's attempt: no immediate second request when the row is shown. */
  adapter_fault(6);uint32_t missing=340;network_cover_prefetch(images,&account,&missing,1);
  for(unsigned i=0;i<5000&&adapter_cover_calls()<calls+33;++i)usleep(1000);
  for(unsigned i=0;i<200;++i){CoverView v={0};network_cover_update(images,&account,0);network_cover_view(images,&v);usleep(1000);}
  select_cover(images,missing,COVER_UNAVAILABLE);assert(adapter_cover_calls()==calls+33);adapter_fault(0);
  network_cover_prefetch(images,&account,NULL,0);adapter_cover_delay(0);}
 /* "Pobierz wszystkie okładki": every game of the library into the disk cache, the stored ones without a request. */
 NetworkClient *library=network_create_with_store(argv[1]);assert(library);
 {ContractApp *apps=memory_calloc(400,sizeof(*apps));assert(apps);for(unsigned i=0;i<400;++i){apps[i].appid=i+1;apps[i].app_type=i%10==9;snprintf(apps[i].name,sizeof(apps[i].name),"Gra %u",i+1);}
  assert(!network_test_commit_catalog(library,apps,400));
  uint32_t *stored=memory_alloc(COVER_DISK_SLOTS*sizeof(uint32_t));unsigned have=0,games_stored=0;assert(stored&&!cover_cache_list(argv[1],PROVIDER_STEAM,COVER_KIND_THUMB,stored,COVER_DISK_SLOTS,&have));
  for(unsigned i=0;i<have;++i)games_stored+=stored[i]<=400&&stored[i]%10!=0;
  unsigned calls=adapter_cover_calls(),sgdb=adapter_sgdb_fetches();NetworkCoverBulk bulk;network_cover_fetch_status(images,&bulk);assert(bulk.state==NET_BULK_IDLE);
  assert(!network_cover_fetch_all(images,library,&account));assert(network_cover_fetch_all(images,library,&account)==-1&&errno==EBUSY);
  for(unsigned i=0;i<20000;++i){network_cover_fetch_status(images,&bulk);if(bulk.state!=NET_BULK_RUNNING)break;usleep(1000);}
  assert(bulk.state==NET_BULK_DONE&&bulk.total==360&&bulk.done==360&&!bulk.failed&&!bulk.skipped);
  /* Game 201 has a chosen SteamGridDB image whose earlier fallback was not stored: it comes from SteamGridDB, not Steam. */
  assert(adapter_cover_calls()==calls+360-games_stored-1&&adapter_sgdb_fetches()==sgdb+1);
  assert(!cover_cache_list(argv[1],PROVIDER_STEAM,COVER_KIND_THUMB,stored,COVER_DISK_SLOTS,&have));unsigned games=0;for(unsigned i=0;i<have;++i)games+=stored[i]<=400&&stored[i]%10!=0;assert(games==360);
  /* A second run finds everything on the disk. */
  calls=adapter_cover_calls();assert(!network_cover_fetch_all(images,library,&account));
  for(unsigned i=0;i<20000;++i){network_cover_fetch_status(images,&bulk);if(bulk.state!=NET_BULK_RUNNING)break;usleep(1000);}
  assert(bulk.state==NET_BULK_DONE&&bulk.done==360&&adapter_cover_calls()==calls);
  /* "Wyczyść cache": covers of every provider and the metadata files go; cover choices stay. */
  int error=-1;assert(network_cache_clear_state(images,&error)==NET_CLEAR_NONE&&!error);
  assert(!network_cache_clear(images));for(unsigned i=0;i<20000&&network_cache_clear_state(images,&error)==NET_CLEAR_RUNNING;++i)usleep(1000);
  assert(network_cache_clear_state(images,&error)==NET_CLEAR_DONE&&!error);
  assert(!cover_cache_list(argv[1],PROVIDER_STEAM,COVER_KIND_THUMB,stored,COVER_DISK_SLOTS,&have)&&!have);
  assert(!cover_cache_list(argv[1],PROVIDER_EPIC,COVER_KIND_THUMB,stored,COVER_DISK_SLOTS,&have)&&!have);
  network_cover_stats(images,&entries,&bytes);assert(!entries);
  {CoverChoice ch;assert(!cover_choice_get(argv[1],9,&ch));}
  /* Interrupted: a slow run is cancelled, nothing more is requested afterwards. */
  adapter_cover_delay(20);calls=adapter_cover_calls();assert(!network_cover_fetch_all(images,library,&account));
  for(unsigned i=0;i<20000;++i){network_cover_fetch_status(images,&bulk);if(bulk.done>=8)break;usleep(1000);}
  network_cover_fetch_cancel(images);network_cover_fetch_status(images,&bulk);assert(bulk.state==NET_BULK_CANCELLED&&bulk.done<360);
  usleep(100000);unsigned after=adapter_cover_calls();usleep(200000);assert(adapter_cover_calls()==after&&after<calls+360);adapter_cover_delay(0);
  memory_free(stored);}
 network_destroy(library);network_destroy(images);steam_artwork_clear();MemoryStats stats;memory_stats(&stats);assert(!stats.current);
 puts("{\"RAM_slots\":64,\"disk_restart_offline\":true,\"transient_retry\":true,\"large_covers\":true,\"custom_covers\":true,\"logout_cleared\":true}");return 0;
}
