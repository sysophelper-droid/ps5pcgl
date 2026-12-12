/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(providers): Provider registry: one ProviderOps table per platform | Rejestr dostawców: jedna tabela ProviderOps na platformę */
#include "provider.h"
#include <errno.h>
#include <string.h>
static _Atomic(const ProviderOps *) registry[PROVIDER_COUNT];
static int complete(const ProviderOps *o){
    return o->create&&o->destroy&&o->login_begin&&o->login_poll&&o->login_cancel&&o->restore&&o->reconnect&&o->interrupt&&o->logout&&
           o->finish_logout&&o->status&&o->library&&o->artwork_known&&o->cover&&o->artwork_refs&&o->asset&&o->label&&o->label[0];
}
int provider_register(const ProviderOps *ops){
    if(!ops||ops->id<0||ops->id>=PROVIDER_COUNT||!ops->key||strcmp(ops->key,game_id_provider_key((unsigned)ops->id))||!complete(ops)){errno=EINVAL;return -1;}
    const ProviderOps *expected=NULL;
    if(atomic_compare_exchange_strong(&registry[ops->id],&expected,ops)||expected==ops)return 0;
    errno=EEXIST;return -1;
}
const ProviderOps *provider_ops(unsigned provider){return provider<PROVIDER_COUNT?atomic_load(&registry[provider]):NULL;}
const ProviderOps *provider_for_game(uint32_t id){return game_id_valid(id)?provider_ops(GAME_ID_PROVIDER(id)):NULL;}
#ifdef PROVIDER_TEST
void provider_registry_reset_for_test(void){for(unsigned i=0;i<PROVIDER_COUNT;++i)atomic_store(&registry[i],NULL);}
#endif
