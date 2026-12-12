/* SPDX-License-Identifier: GPL-3.0-or-later
 * Synthetic second provider for the provider contract tests (tests/test_provider_contract.py): a scripted
 * device-code login, a library of GOG-tagged game ids, public artwork and a session in the per-provider
 * session store ("gog-session.bin"). No network; the clock is np_milliseconds() of the contract fake. */
#include "provider.h"
#include "session_store.h"
#include "memory_budget.h"
#include "net_platform.h"
#include "steam_transport.h"
#include <stdio.h>
#include <string.h>
#include <time.h>
#define FAKE_ID PROVIDER_GOG
#define FAKE_LIBRARY_MAX (CONTRACT_MAX_LIBRARY_GAMES+8u)
typedef struct {atomic_int *cancelled;char dir[1024];int store,restore_checked;ProviderStatus st;uint64_t deadline;char secret[64];} Fake;
/* Script (tests): the next poll approves/denies; library size; owner of the next sign-in. */
static int script_approve,script_deny;static unsigned script_games=3;static unsigned known_count;static uint32_t known[FAKE_LIBRARY_MAX];
static char known_owner[PROVIDER_OWNER_MAX];static unsigned asset_requests;
void fake_provider_reset(void){script_approve=script_deny=0;script_games=3;known_count=0;known_owner[0]=0;asset_requests=0;}
void fake_provider_approve(void){script_approve=1;}
void fake_provider_deny(void){script_deny=1;}
void fake_provider_games(unsigned n){script_games=n;}
unsigned fake_provider_asset_requests(void){return asset_requests;}
static void wipe(void *data,size_t size){volatile unsigned char *p=data;while(size--)*p++=0;}
static Fake *fake(Provider *p){return (Fake *)p;}
static void signed_out(Fake *f,int state){wipe(f->st.qr,sizeof(f->st.qr));wipe(f->st.user_code,sizeof(f->st.user_code));wipe(f->st.owner,sizeof(f->st.owner));wipe(f->secret,sizeof(f->secret));f->st.state=state;f->deadline=0;f->st.expires_at=0;}
static void persist(Fake *f){if(!f->store||f->st.state!=PROVIDER_AUTH_SIGNED_IN)return;f->st.storage=session_store_save(f->dir,FAKE_ID,f->secret,strlen(f->secret))?PROVIDER_STORE_ERROR:PROVIDER_STORE_SAVED;}
static Provider *create(atomic_int *cancelled,const char *dir){
    Fake *f=memory_calloc(1,sizeof(*f));if(!f)return NULL;f->cancelled=cancelled;f->st.poll_ms=1000;f->st.storage=PROVIDER_STORE_RAM;
    if(dir&&dir[0]=='/'&&strlen(dir)<sizeof(f->dir)){strcpy(f->dir,dir);f->store=1;f->st.storage=PROVIDER_STORE_EMPTY;}return (Provider *)f;}
static void destroy(Provider *p){if(!p)return;wipe(p,sizeof(Fake));memory_free(p);}
static int login_begin(Provider *p){Fake *f=fake(p);signed_out(f,PROVIDER_AUTH_CONNECTING);f->restore_checked=1;
    if(f->store){int e=session_store_begin_logout(f->dir,FAKE_ID);if(session_store_clear_credentials(f->dir,FAKE_ID))e=-1;if(!e)e=session_store_finish_logout(f->dir,FAKE_ID);f->st.storage=e?PROVIDER_STORE_ERROR:PROVIDER_STORE_EMPTY;}
    if(f->cancelled&&atomic_load(f->cancelled)){f->st.state=PROVIDER_AUTH_FAILED;return STEAM_IO_CANCELLED;}
    strcpy(f->st.qr,"https://fake.invalid/activate?userCode=FAKE1234");strcpy(f->st.user_code,"FAKE1234");
    f->deadline=np_milliseconds()+60000;f->st.expires_at=(uint64_t)time(NULL)+60;f->st.poll_ms=1000;f->st.state=PROVIDER_AUTH_WAITING;return 0;}
static int login_poll(Provider *p){Fake *f=fake(p);
    if(f->st.state!=PROVIDER_AUTH_WAITING)return 0;
    if(np_milliseconds()>=f->deadline){signed_out(f,PROVIDER_AUTH_EXPIRED);return 0;}
    if(script_deny){script_deny=0;signed_out(f,PROVIDER_AUTH_DENIED);return 0;}
    if(!script_approve)return 0;script_approve=0;
    wipe(f->st.qr,sizeof(f->st.qr));wipe(f->st.user_code,sizeof(f->st.user_code));f->deadline=0;f->st.expires_at=0;
    strcpy(f->st.owner,"fake-owner-1");snprintf(f->secret,sizeof(f->secret),"refresh:%s",f->st.owner);f->st.state=PROVIDER_AUTH_SIGNED_IN;persist(f);return 0;}
static void login_cancel(Provider *p){signed_out(fake(p),PROVIDER_AUTH_CANCELLED);}
static int restore(Provider *p){Fake *f=fake(p);if(!f->store||f->restore_checked)return 0;f->restore_checked=1;
    char secret[64];size_t n=0;int rc=session_store_load(f->dir,FAKE_ID,secret,sizeof(secret)-1,&n);
    if(rc==1){f->st.storage=PROVIDER_STORE_EMPTY;return 0;}if(rc==2){f->st.storage=PROVIDER_STORE_PENDING;return 1;}
    if(rc||n<9||memcmp(secret,"refresh:",8)||memchr(secret,0,n)){wipe(secret,sizeof(secret));f->st.storage=PROVIDER_STORE_ERROR;return 0;}
    secret[n]=0;memcpy(f->secret,secret,n+1);snprintf(f->st.owner,sizeof(f->st.owner),"%s",secret+8);wipe(secret,sizeof(secret));
    f->st.storage=PROVIDER_STORE_SAVED;f->st.state=PROVIDER_AUTH_SIGNED_IN;return 0;}
static int reconnect(Provider *p){Fake *f=fake(p);if(!f->secret[0]){f->st.state=PROVIDER_AUTH_SIGNED_OUT;return 0;}f->st.state=PROVIDER_AUTH_SIGNED_IN;return 0;}
static void interrupt(Provider *p){Fake *f=fake(p);f->st.state=f->secret[0]?PROVIDER_AUTH_RECONNECTING:PROVIDER_AUTH_CANCELLED;}
static int logout(Provider *p){Fake *f=fake(p);int e=0;if(f->store)e=session_store_begin_logout(f->dir,FAKE_ID);signed_out(f,PROVIDER_AUTH_SIGNED_OUT);f->restore_checked=1;known_count=0;known_owner[0]=0;
    if(f->store){if(session_store_clear_credentials(f->dir,FAKE_ID))e=-1;f->st.storage=PROVIDER_STORE_PENDING;}return e?STEAM_IO_ERROR:0;}
static int finish_logout(Provider *p){Fake *f=fake(p);if(!f->store)return 0;int rc=session_store_finish_logout(f->dir,FAKE_ID);f->st.storage=rc?PROVIDER_STORE_PENDING:PROVIDER_STORE_EMPTY;return rc;}
static void status(const Provider *p,ProviderStatus *out){if(!p){memset(out,0,sizeof(*out));return;}*out=((const Fake *)p)->st;}
static int library(Provider *p,MetadataSnapshot *out){Fake *f=fake(p);
    if(!out||f->st.state!=PROVIDER_AUTH_SIGNED_IN)return STEAM_IO_PROTOCOL;
    if(f->cancelled&&atomic_load(f->cancelled))return STEAM_IO_CANCELLED;
    if(script_games>CONTRACT_MAX_LIBRARY_GAMES)return STEAM_IO_LIMIT;
    ContractApp *apps=memory_calloc(script_games?script_games:1,sizeof(*apps));if(!apps)return STEAM_IO_LIMIT;
    for(unsigned i=0;i<script_games;++i){apps[i].appid=GAME_ID(FAKE_ID,7u+i*4u);apps[i].app_type=0;snprintf(apps[i].name,sizeof(apps[i].name),"Gra %u",i+1);known[i]=apps[i].appid;}
    known_count=script_games;snprintf(known_owner,sizeof(known_owner),"%s",f->st.owner);
    MetadataSnapshot s={0};s.apps=apps;s.count=script_games;s.counts[0]=script_games;s.synchronized_at=s.updated_at=(uint64_t)time(NULL);*out=s;return 0;}
static int artwork_known(const char *owner,uint32_t id){
    if(!owner||!owner[0]||GAME_ID_PROVIDER(id)!=FAKE_ID||strcmp(owner,known_owner))return 0;
    for(unsigned i=0;i<known_count;++i)if(known[i]==id)return 1;return 0;}
static int asset(uint32_t id,const char *ref,size_t limit,atomic_int *cancelled,unsigned char **body,size_t *size){
    if(GAME_ID_PROVIDER(id)!=FAKE_ID||!game_id_valid(id)||!ref||!ref[0]||!body||!size)return STEAM_IO_PROTOCOL;
    if(cancelled&&atomic_load(cancelled))return STEAM_IO_CANCELLED;++asset_requests;if(strstr(ref,"missing"))return STEAM_IO_NOT_FOUND;
    static const char image[]="FAKE-ART";if(limit<sizeof(image))return STEAM_IO_LIMIT;unsigned char *d=memory_alloc(sizeof(image));if(!d)return STEAM_IO_LIMIT;
    memcpy(d,image,sizeof(image));*body=d;*size=sizeof(image);return 0;}
static int cover(const char *owner,uint32_t id,atomic_int *cancelled,unsigned char **body,size_t *size){
    return artwork_known(owner,id)?asset(id,"cover.png",1024u*1024u,cancelled,body,size):STEAM_IO_PROTOCOL;}
static unsigned artwork_refs(const char *owner,uint32_t id,int kind,char refs[][PROVIDER_REF_MAX],unsigned capacity){
    if(!artwork_known(owner,id)||!refs)return 0;unsigned n=0;
    if(kind==3){if(n<capacity)strcpy(refs[n++],"hero.png");}
    else{if(n<capacity)strcpy(refs[n++],"cover_2x.png");if(n<capacity)strcpy(refs[n++],"cover.png");}
    return n;}
static const ProviderOps fake_ops={
    .id=FAKE_ID,.key="gog",.label="Dostawca testowy",
    .create=create,.destroy=destroy,.login_begin=login_begin,.login_poll=login_poll,.login_cancel=login_cancel,.restore=restore,
    .reconnect=reconnect,.interrupt=interrupt,.logout=logout,.finish_logout=finish_logout,.status=status,
    .library=library,.artwork_known=artwork_known,.cover=cover,.artwork_refs=artwork_refs,.asset=asset,
};
const ProviderOps *provider_fake_ops(void){return &fake_ops;}
