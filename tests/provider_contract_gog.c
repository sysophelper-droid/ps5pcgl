/* SPDX-License-Identifier: GPL-3.0-or-later
 * GOG table of the provider contract (tests/test_provider_contract.py GogProviderContractTests): the real provider_gog.c
 * entry points without the network (registration, signed-out instance, LAN page QR and cancel, saved session restore and
 * the logout fence, refusals). The signed-in path runs end to end in tests/test_gog_account.py. */
#include "provider.h"
#include "provider_gog.h"
#include "gog_auth.h"
#include "lan_paste.h"
#include "memory_budget.h"
#include <errno.h>
#include <string.h>
static atomic_int cancel_flag;
static const ProviderOps *o(void){return provider_gog_ops();}
int gog_contract_id(void){return o()->id;}
const char *gog_contract_key(void){return o()->key;}
const char *gog_contract_label(void){return o()->label;}
int gog_contract_register(void){errno=0;return provider_register(o())?-errno:0;}
int gog_contract_register_impostor(void){static ProviderOps copy;copy=*o();errno=0;return provider_register(&copy)?-errno:0;}
int gog_contract_lookup_matches(uint32_t id){return provider_for_game(id)==o();}
void gog_contract_registry_reset(void){provider_registry_reset_for_test();}
void gog_contract_lan(void){lan_paste_test_config("127.0.0.1",NULL,0,500,0);}
Provider *gog_contract_create(const char *dir){return o()->create(&cancel_flag,dir);}
void gog_contract_destroy(Provider *p){o()->destroy(p);}
int gog_contract_begin(Provider *p){return o()->login_begin(p);}
int gog_contract_poll(Provider *p){return o()->login_poll(p);}
void gog_contract_cancel(Provider *p){o()->login_cancel(p);}
int gog_contract_restore(Provider *p){return o()->restore(p);}
int gog_contract_logout(Provider *p){return o()->logout(p);}
int gog_contract_finish_logout(Provider *p){return o()->finish_logout(p);}
void gog_contract_status(Provider *p,ProviderStatus *out){o()->status(p,out);}
int gog_contract_library_untouched(Provider *p){MetadataSnapshot s;memset(&s,0,sizeof(s));s.count=777;int rc=o()->library(p,&s);return rc<0&&s.count==777&&!s.apps;}
int gog_contract_known(const char *owner,uint32_t id){return o()->artwork_known(owner,id);}
int gog_contract_cover(const char *owner,uint32_t id){unsigned char *b=NULL;size_t n=0;int rc=o()->cover(owner,id,&cancel_flag,&b,&n);if(b){memory_free(b);return -100;}return rc;}
int gog_contract_asset(uint32_t id,const char *ref){unsigned char *b=NULL;size_t n=0;int rc=o()->asset(id,ref,1u<<20,&cancel_flag,&b,&n);if(b){memory_free(b);return -100;}return rc;}
unsigned gog_contract_refs(const char *owner,uint32_t id,int kind){char refs[PROVIDER_ARTWORK_REFS][PROVIDER_REF_MAX];return o()->artwork_refs(owner,id,kind,refs,PROVIDER_ARTWORK_REFS);}
/* A saved session (GOGS1) as a fresh login would leave it. */
int gog_contract_save_session(const char *dir,const char *user){GogToken t;memset(&t,0,sizeof(t));strcpy(t.refresh_token,"ref.contract");snprintf(t.user_id,sizeof(t.user_id),"%s",user);
    strcpy(t.username,"Gracz");int rc=gog_auth_store_save(dir,&t);gog_token_wipe(&t);return rc;}
unsigned long long gog_contract_memory(void){MemoryStats s;memory_stats(&s);return (unsigned long long)s.current;}
