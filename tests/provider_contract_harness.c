/* SPDX-License-Identifier: GPL-3.0-or-later
 * Provider contract harness (tests/test_provider_contract.py): the same entry points for every provider table,
 * so one Python suite runs against Steam (real SteamNative on a scripted CM) and the synthetic fake provider. */
#include "provider.h"
#include "memory_budget.h"
#include <errno.h>
#include <string.h>
const ProviderOps *provider_fake_ops(void);
atomic_int *fake_cancel_flag(void);
static const ProviderOps *ops(int which){return which?provider_fake_ops():provider_steam_ops();}
int contract_id(int w){return ops(w)->id;}
const char *contract_key(int w){return ops(w)->key;}
const char *contract_label(int w){return ops(w)->label;}
int contract_register(int w){return provider_register(ops(w));}
/* Another table claiming the same provider id: -1 with errno (EEXIST once the real one is registered). */
int contract_register_impostor(int w){static ProviderOps copy;copy=*ops(w);errno=0;int rc=provider_register(&copy);return rc?-errno:0;}
/* Table with a key that does not match its id: must be refused (EINVAL). */
int contract_register_wrong_key(int w){static ProviderOps copy;copy=*ops(w);copy.key="wrong";errno=0;int rc=provider_register(&copy);return rc?-errno:0;}
int contract_lookup_matches(int w,uint32_t game_id){return provider_for_game(game_id)==ops(w);}
int contract_ops_registered(int w){return provider_ops((unsigned)ops(w)->id)==ops(w);}
void contract_registry_reset(void){provider_registry_reset_for_test();}
Provider *contract_create(int w,const char *dir){return ops(w)->create(fake_cancel_flag(),dir);}
void contract_destroy(int w,Provider *p){ops(w)->destroy(p);}
int contract_begin(int w,Provider *p){return ops(w)->login_begin(p);}
int contract_poll(int w,Provider *p){return ops(w)->login_poll(p);}
void contract_cancel(int w,Provider *p){ops(w)->login_cancel(p);}
int contract_restore(int w,Provider *p){return ops(w)->restore(p);}
int contract_reconnect(int w,Provider *p){return ops(w)->reconnect(p);}
void contract_interrupt(int w,Provider *p){ops(w)->interrupt(p);}
int contract_logout(int w,Provider *p){return ops(w)->logout(p);}
int contract_finish_logout(int w,Provider *p){return ops(w)->finish_logout(p);}
void contract_status(int w,Provider *p,ProviderStatus *out){ops(w)->status(p,out);}
/* Library: rc; on 0 the ids (up to capacity), the count and whether every id is a valid game id of this
 * provider, unique and the snapshot was released. On error the destination must stay untouched (count 777). */
int contract_library(int w,Provider *p,uint32_t *ids,unsigned capacity,unsigned *count,int *tagged,int *untouched){
    MetadataSnapshot s;memset(&s,0,sizeof(s));s.count=777;int rc=ops(w)->library(p,&s);*count=0;*tagged=0;*untouched=0;
    if(rc){*untouched=s.count==777&&!s.apps;return rc;}
    int ok=s.count<=CONTRACT_MAX_LIBRARY_GAMES&&(s.apps||!s.count);
    for(uint32_t i=0;ok&&i<s.count;++i){uint32_t id=s.apps[i].appid;ok=game_id_valid(id)&&(int)GAME_ID_PROVIDER(id)==ops(w)->id;for(uint32_t j=0;ok&&j<i;++j)ok=s.apps[j].appid!=id;}
    for(uint32_t i=0;i<s.count&&i<capacity;++i)ids[i]=s.apps[i].appid;
    *count=s.count;*tagged=ok;memory_free(s.family_allowed);memory_free(s.apps);return 0;
}
int contract_known(int w,const char *owner,uint32_t id){return ops(w)->artwork_known(owner,id);}
int contract_cover(int w,const char *owner,uint32_t id,size_t *size){
    unsigned char *body=NULL;*size=0;int rc=ops(w)->cover(owner,id,fake_cancel_flag(),&body,size);if(rc){if(body)return -100;return rc;}memory_free(body);return 0;}
int contract_asset(int w,uint32_t id,const char *ref,size_t *size){
    unsigned char *body=NULL;*size=0;int rc=ops(w)->asset(id,ref,1024u*1024u,fake_cancel_flag(),&body,size);if(rc){if(body)return -100;return rc;}memory_free(body);return 0;}
/* Candidate references of an artwork kind, '\n'-joined into out. */
unsigned contract_refs(int w,const char *owner,uint32_t id,int kind,char *out,size_t capacity){
    char refs[PROVIDER_ARTWORK_REFS][PROVIDER_REF_MAX];unsigned n=ops(w)->artwork_refs(owner,id,kind,refs,PROVIDER_ARTWORK_REFS);size_t used=0;out[0]=0;
    for(unsigned i=0;i<n&&i<PROVIDER_ARTWORK_REFS;++i){size_t k=strlen(refs[i]);if(used+k+2>capacity)break;memcpy(out+used,refs[i],k);used+=k;out[used++]='\n';out[used]=0;}
    return n;
}
size_t contract_status_size(void){return sizeof(ProviderStatus);}
/* Identity helpers (game_id.h is header-only). */
int contract_game_id_stem(uint32_t id,char *out,size_t capacity){return game_id_stem(id,out,capacity);}
size_t contract_game_id_parse(const char *name,uint32_t *id){return game_id_parse_stem(name,id);}
int contract_game_id_valid(uint32_t id){return game_id_valid(id);}
