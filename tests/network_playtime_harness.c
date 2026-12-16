/* SPDX-License-Identifier: GPL-3.0-or-later */
/* B1 + B3 (docs/PLAYTIME.md "Czas gry po sesji", docs/BACKLOG.md): the native NetworkClient over the fake SteamNative
 * (native_adapter_fake.c) - the Steam persona name reaches NetworkStatus only while the account is known; the playtime read
 * after a Steam session (network_playtime_after_session) runs once due, changes only the returned entries, saves
 * metadata.bin, bumps catalog_revision, retries once when nothing changed, expires offline. Timings shortened by -D. */
#include "network_client.h"
#include "steam_native.h"
#include "metadata_cache.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <assert.h>
#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
void adapter_fault(int);
void adapter_persona(const char *);
static atomic_int stage14,stage14_value,stage15,stage15_value,failed14,metadata_failed;
void diag_emit(diag_event event,int result,int code){
    if(event==DIAG_STEAM_STAGE)assert(code==0);   /* scripts/diagnostics.py: steam.stage carries no value */
    if(event==DIAG_STEAM_STAGE&&result==14)atomic_fetch_add(&stage14,1);
    if(event==DIAG_STEAM_STAGE&&result==15)atomic_fetch_add(&stage15,1);
    if(event==DIAG_STEAM_RESULT&&result==46)atomic_store(&stage14_value,code);
    if(event==DIAG_STEAM_RESULT&&result==47)atomic_store(&stage15_value,code);
    if(event==DIAG_STEAM_FAILED&&result==14)atomic_fetch_add(&failed14,1);
    if(event==DIAG_METADATA_FAILED&&result==2)atomic_fetch_add(&metadata_failed,1);
}
/* Fake read: the reply list, or an error. */
static atomic_uint reads;static atomic_uint since_seen;static atomic_int reader_rc;
static SteamPlaytime reply[4];static atomic_uint reply_count;
static int fake_reader(struct SteamNative *native,uint32_t since,struct SteamPlaytime *out,size_t capacity,size_t *count){
    assert(native&&out&&count&&capacity==STEAM_PLAYTIME_MAX);atomic_fetch_add(&reads,1);atomic_store(&since_seen,since);*count=0;
    int rc=atomic_load(&reader_rc);if(rc)return rc;
    unsigned n=atomic_load(&reply_count);for(unsigned i=0;i<n;++i)out[i]=reply[i];*count=n;return 0;
}
static const char owner[]="76561198000000001";
static const char binding[]="1cc008d7f2d5db0aa19b3f820101c722a97db503fd90f7defc1c58ed8c187238";   /* steam_backend.h */
static NetworkStatus wait_idle(NetworkClient *c){NetworkStatus s;for(unsigned i=0;i<10000;++i){network_status(c,&s);if(!s.busy)return s;usleep(1000);}assert(0);return s;}
static void login(NetworkClient *c){assert(network_start(c,8)==0);NetworkStatus s=wait_idle(c);assert(s.auth_state==1);
    for(unsigned i=0;i<1000&&s.auth_state!=3;++i){network_login_tick(c);usleep(1000);network_status(c,&s);}assert(s.auth_state==3);
    s=wait_idle(c);assert(s.auth_state==3);}
/* Ticks for ms milliseconds (the UI loop). */
static void run(NetworkClient *c,unsigned ms){for(unsigned i=0;i<ms/2;++i){network_login_tick(c);usleep(2000);}}
static void ticks_until(NetworkClient *c,unsigned want_reads,unsigned limit_ms){
    for(unsigned i=0;i<limit_ms/2&&atomic_load(&reads)<want_reads;++i){network_login_tick(c);usleep(2000);}
    run(c,60);   /* the commit after the read */
}
static ContractApp app(NetworkClient *c,uint32_t id){ContractApp a;assert(network_catalog_lookup(c,id,&a)==0);return a;}
static uint32_t disk_minutes(const char *dir,uint32_t id,int *has){
    MetadataSnapshot snap;memset(&snap,0,sizeof(snap));assert(metadata_cache_load(dir,owner,binding,&snap)==0);uint32_t m=0;*has=-1;
    for(uint32_t i=0;i<snap.count;++i)if(snap.apps[i].appid==id){m=snap.apps[i].playtime_minutes;*has=snap.apps[i].has_playtime;}
    metadata_cache_release(&snap);return m;
}
int main(int argc,char **argv){
    assert(argc==2);const char *dir=argv[1];
    NetworkClient *c=network_create_with_store(dir);assert(c);network_catalog_default_filter(c,0);
    assert(network_start(c,11)==0);NetworkStatus s=wait_idle(c);assert(s.auth_state==0&&!s.auth_display_name[0]);
    /* B1: the persona name while signed in. */
    adapter_persona("Gracz Łódź");login(c);run(c,1200);s=wait_idle(c);assert(s.auth_state==3&&!strcmp(s.auth_display_name,"Gracz Łódź"));
    assert(network_start(c,14)==0);s=wait_idle(c);assert(s.catalog&&s.licenses_total==3&&!strcmp(s.auth_display_name,"Gracz Łódź"));
    uint32_t r0=s.catalog_revision;assert(r0>0);
    assert(app(c,20).playtime_minutes==109&&app(c,30).has_playtime==1&&app(c,40).has_playtime==0);
    /* Only Steam game ids. */
    errno=0;assert(network_playtime_after_session(c,0,1)==-1&&errno==EINVAL);
    errno=0;assert(network_playtime_after_session(c,(1u<<28)|5u,1)==-1&&errno==EINVAL);
    run(c,300);assert(atomic_load(&reads)==0);
    /* 1. A changed entry: read once ~FIRST after the request, only 20 changes, saved, revision grows, request done. */
    network_set_playtime_reader(fake_reader);
    reply[0]=(SteamPlaytime){20,125};reply[1]=(SteamPlaytime){99,5};atomic_store(&reply_count,2);   /* 99: not in the library */
    assert(network_playtime_after_session(c,20,1761700000u)==0);
    run(c,20);assert(atomic_load(&reads)==0);                           /* not due yet */
    ticks_until(c,1,2000);assert(atomic_load(&reads)==1&&atomic_load(&since_seen)==1761700000u-300u);
    network_status(c,&s);assert(s.catalog_revision==r0+1&&s.licenses_total==3&&s.catalog&&!s.metadata_from_disk&&s.refresh_state==REFRESH_IDLE);
    ContractApp a=app(c,20);assert(a.has_playtime==1&&a.playtime_minutes==125&&!strcmp(a.name,"A game"));
    a=app(c,30);assert(a.has_playtime==1&&a.playtime_minutes==0);a=app(c,40);assert(a.has_playtime==0);
    assert(network_catalog_lookup(c,99,&a)==1);
    int has;assert(disk_minutes(dir,20,&has)==125&&has==1);assert(disk_minutes(dir,30,&has)==0&&has==1);
    assert(atomic_load(&stage14)==1&&atomic_load(&stage14_value)==1&&!atomic_load(&metadata_failed));
    run(c,600);assert(atomic_load(&reads)==1);                          /* done: no retry */
    /* 2. Nothing changed: a second read ~RETRY later, then the end (stage 15 = 2 reads); the catalog stays. */
    uint32_t r1=s.catalog_revision;
    assert(network_playtime_after_session(c,20,1761703600u)==0);
    ticks_until(c,3,3000);assert(atomic_load(&reads)==3&&atomic_load(&since_seen)==1761703600u-300u);
    run(c,600);assert(atomic_load(&reads)==3);
    network_status(c,&s);assert(s.catalog_revision==r1&&atomic_load(&stage15)==1&&atomic_load(&stage15_value)==2);
    /* 3. The second read sees the new minutes (Steam stored the session late). */
    atomic_store(&reply_count,0);
    assert(network_playtime_after_session(c,30,1761707200u)==0);
    ticks_until(c,4,2000);assert(atomic_load(&reads)==4);
    reply[0]=(SteamPlaytime){30,7};atomic_store(&reply_count,1);
    ticks_until(c,5,3000);assert(atomic_load(&reads)==5);
    network_status(c,&s);assert(s.catalog_revision==r1+1&&app(c,30).playtime_minutes==7&&app(c,20).playtime_minutes==125);
    assert(disk_minutes(dir,30,&has)==7);run(c,600);assert(atomic_load(&reads)==5);
    /* 4. Read errors count as reads: twice, then the end; nothing committed. */
    atomic_store(&reader_rc,-5);uint32_t r2=s.catalog_revision;
    assert(network_playtime_after_session(c,20,1761710800u)==0);
    ticks_until(c,7,3000);run(c,600);assert(atomic_load(&reads)==7&&atomic_load(&failed14)==2);
    network_status(c,&s);assert(s.catalog_revision==r2);atomic_store(&reader_rc,0);
    /* 5. A newer session replaces a pending request. */
    reply[0]=(SteamPlaytime){20,130};reply[1]=(SteamPlaytime){30,8};atomic_store(&reply_count,2);
    assert(network_playtime_after_session(c,30,1761714400u)==0&&network_playtime_after_session(c,20,1761718000u)==0);
    ticks_until(c,8,2000);run(c,600);assert(atomic_load(&reads)==8&&atomic_load(&since_seen)==1761718000u-300u);
    assert(app(c,20).playtime_minutes==130&&app(c,30).playtime_minutes==8);
    /* 6. A sign-out drops a pending request (the next account never gets it); signed out: nothing is read, the request
     * expires; a later sign-in reads nothing. B1: the name is gone. */
    assert(network_playtime_after_session(c,20,1761720000u)==0);
    assert(network_logout(c)==0);s=wait_idle(c);login(c);assert(network_start(c,14)==0);s=wait_idle(c);assert(s.catalog);
    run(c,600);assert(atomic_load(&reads)==8);
    assert(network_logout(c)==0);s=wait_idle(c);assert(s.logout_state==LOGOUT_COMPLETE&&!s.auth_display_name[0]);
    assert(s.catalog_revision>r2);
    assert(network_playtime_after_session(c,20,1761721600u)==0);run(c,1800);assert(atomic_load(&reads)==8);
    adapter_persona("");login(c);run(c,1200);s=wait_idle(c);assert(s.auth_state==3);assert(network_start(c,14)==0);s=wait_idle(c);assert(s.catalog&&!s.auth_display_name[0]);
    run(c,600);assert(atomic_load(&reads)==8);
    /* 7. Queued before the catalog exists (the app starts after the game): read once the account and catalog are ready. */
    assert(network_logout(c)==0);s=wait_idle(c);
    reply[0]=(SteamPlaytime){20,140};atomic_store(&reply_count,1);
    assert(network_playtime_after_session(c,20,1761725200u)==0);
    login(c);assert(network_start(c,14)==0);s=wait_idle(c);
    ticks_until(c,9,2000);assert(atomic_load(&reads)==9&&app(c,20).playtime_minutes==140);
    assert(network_logout(c)==0);s=wait_idle(c);network_destroy(c);
    MemoryStats stats;memory_stats(&stats);assert(stats.current==0);
    puts("{\"persona\":true,\"playtime_after_session\":true}");return 0;
}
