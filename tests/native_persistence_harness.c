/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "network_client.h"
#include "steam_session_store.h"
#include "cover_cache.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <mbedtls/base64.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
void persistence_fixture(const char *);
void persistence_reject(int);
unsigned persistence_logons(void);
void persistence_hold(int);
void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;}
static NetworkStatus idle(NetworkClient *c){NetworkStatus s;for(unsigned i=0;i<10000;++i){network_status(c,&s);if(!s.busy)return s;usleep(1000);}assert(0);return s;}
static NetworkClient *restore(const char *directory,NetworkStatus *s){NetworkClient *c=network_create_with_store(directory);assert(c);assert(!network_start(c,11));*s=idle(c);return c;}
int main(int argc,char **argv){
 assert(argc==2);const char *directory=argv[1];const char claims[]="{\"sub\":\"76561198000000001\",\"aud\":[\"client\"],\"exp\":4102444800}";
 char token[512]="e30.";size_t size=0;assert(!mbedtls_base64_encode((unsigned char *)token+4,sizeof(token)-10,&size,(const unsigned char *)claims,strlen(claims)));while(size&&token[3+size]=='=')--size;token[4+size]=0;strcat(token,".c2ln");persistence_fixture(token);
 assert(!steam_session_store_save(directory,token));NetworkStatus s;NetworkClient *c=restore(directory,&s);assert(s.auth_state==3&&!s.session_memory_only&&!s.session_store_error&&!s.qr.size&&s.auth_steam_id[0]);assert(persistence_logons()==1);
 assert(!network_start(c,14));s=idle(c);assert(s.licenses_total==1&&!s.metadata_from_disk&&!s.metadata_error);network_destroy(c);
 c=restore(directory,&s);assert(s.auth_state==3&&!s.session_memory_only&&s.licenses_total==1&&s.metadata_from_disk);assert(persistence_logons()==2);network_destroy(c);
 /* O1 (docs/research/PEERS_2026-12-12.md): while the CM has not answered the logon, the saved owner (state 7) and its
  * cached library are already shown; the answer then makes the same session online. */
 persistence_hold(1);c=network_create_with_store(directory);assert(c);assert(!network_start(c,11));
 {int seen=0;for(unsigned i=0;i<10000&&!seen;++i){network_status(c,&s);seen=s.busy&&s.auth_state==7&&s.auth_steam_id[0]&&s.licenses_total==1&&s.metadata_from_disk;if(!seen)usleep(1000);}assert(seen);}
 persistence_hold(0);s=idle(c);assert(s.auth_state==3&&s.licenses_total==1&&s.metadata_from_disk);assert(persistence_logons()==3);network_destroy(c);
 /* An interrupted offline logout must finish at startup before any CM logon
  * or private metadata is exposed. Thumbnails are public images and stay (2026-10-28, docs/GAME_COVERS.md). */
 uint32_t *pixels=memory_calloc(COVER_PIXELS,sizeof(uint32_t));assert(pixels);assert(!cover_cache_save(directory,"76561198000000001",20,pixels));assert(!steam_session_store_begin_logout(directory));unsigned before=persistence_logons();c=restore(directory,&s);assert(s.logout_state==LOGOUT_COMPLETE&&s.auth_state==0&&!s.licenses_total&&!s.auth_steam_id[0]);assert(persistence_logons()==before);assert(!cover_cache_load(directory,NULL,20,pixels));char restored[8193];assert(steam_session_store_load(directory,restored)==1);network_destroy(c);
 /* A server rejection has the same durable cleanup and does not fall back to
  * showing cached library data merely because decryption succeeded. */
 assert(!steam_session_store_save(directory,token));c=restore(directory,&s);assert(s.auth_state==3);assert(!network_start(c,14));s=idle(c);assert(s.licenses_total==1);network_destroy(c);
 assert(!cover_cache_save(directory,"76561198000000001",20,pixels));persistence_reject(1);c=restore(directory,&s);assert(s.auth_state==8&&!s.auth_steam_id[0]&&!s.licenses_total&&!s.qr.size);assert(steam_session_store_load(directory,restored)==1);assert(!cover_cache_load(directory,NULL,20,pixels));network_destroy(c);
 persistence_reject(0);c=restore(directory,&s);assert(s.auth_state==0&&!s.licenses_total&&!s.auth_steam_id[0]);network_destroy(c);memory_free(pixels);MemoryStats stats;memory_stats(&stats);assert(!stats.current);
 puts("{\"saved_restart\":true,\"offline_logout_replay\":true,\"CM_rejection_cleared\":true,\"managed_end\":0}");return 0;
}
