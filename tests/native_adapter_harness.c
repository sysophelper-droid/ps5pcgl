/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "network_client.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/file.h>
#include <unistd.h>
#include <string.h>
void adapter_fault(int);
void diag_emit(diag_event event,int result,int code){(void)event;(void)result;(void)code;}
static NetworkStatus wait_idle(NetworkClient *c){NetworkStatus s;for(unsigned i=0;i<10000;++i){network_status(c,&s);if(!s.busy)return s;usleep(1000);}assert(0);return s;}
static NetworkStatus authenticate(NetworkClient *c){assert(network_start(c,8)==0);NetworkStatus s=wait_idle(c);assert(s.native_backend&&s.session_memory_only&&s.qr.size>=21&&s.auth_state==1);for(unsigned i=0;i<1000&&s.auth_state!=3;++i){network_login_tick(c);usleep(1000);network_status(c,&s);}assert(s.auth_state==3&&!s.qr.size);return s;}
static NetworkStatus wait_for_login(NetworkClient *c){NetworkStatus s=wait_idle(c);assert(s.auth_state==3&&!s.qr.size);return s;}
static NetworkStatus login(NetworkClient *c){authenticate(c);return wait_for_login(c);}
/* Hold the real cache lock across sign-in to observe the worker still busy restoring the saved library. */
static void check_sync_after_cache_restore(NetworkClient *c,const char *store){
 int dir=open(store,O_RDONLY|O_DIRECTORY);assert(dir>=0);
 int lock=openat(dir,"metadata.lock",O_RDWR);assert(lock>=0);assert(close(dir)==0);
 assert(flock(lock,LOCK_EX|LOCK_NB)==0);
 NetworkStatus s=authenticate(c);assert(s.busy&&!s.metadata_from_disk&&s.licenses_total==0);
 assert(network_start(c,14)==1);
 assert(close(lock)==0);
 s=wait_for_login(c);assert(s.metadata_from_disk&&s.licenses_total==3&&s.steam_from_disk&&s.steam_synced_at);
 assert(network_start(c,14)==0);s=wait_idle(c);assert(s.refresh_state==REFRESH_IDLE&&s.licenses_total==3&&!s.steam_from_disk);
}
int main(int argc,char **argv){assert(argc==2);NetworkClient *c=network_create_with_store(argv[1]);assert(c);network_catalog_default_filter(c,0);
 assert(network_start(c,11)==0);NetworkStatus s=wait_idle(c);assert(s.native_backend&&s.session_memory_only&&s.pairing==PAIR_GRANTED&&s.auth_state==0);
 login(c);assert(network_start(c,14)==0);s=wait_idle(c);assert(s.catalog&&s.licenses_state==2&&s.licenses_total==3&&s.catalog_counts[0]==2&&s.licenses_count==2&&s.metadata_error==0);uint64_t stamp=s.metadata_updated_at;
 adapter_fault(1);assert(network_start(c,14)==0);s=wait_idle(c);assert(s.refresh_state==REFRESH_FAILED&&s.licenses_state==2&&s.licenses_total==3&&s.metadata_updated_at==stamp);
 adapter_fault(0);assert(network_start(c,11)==0);s=wait_idle(c);assert(s.auth_state==3);assert(network_start(c,14)==0);s=wait_idle(c);assert(s.refresh_state==REFRESH_IDLE&&s.licenses_state==2);
 assert(s.steam_synced_at&&!s.steam_from_disk&&s.sync_step==NET_SYNC_SAVE);   /* Konto Steam: this run's sync, its last step */
 /* Konto Steam: the running sync's step and counts reach the status (the slow catalog reports apps 1/3). */
 adapter_fault(2);assert(network_start(c,14)==0);
 for(unsigned i=0;i<150;++i){network_status(c,&s);if(s.sync_step==NET_SYNC_APPS)break;usleep(1000);}
 assert(s.refresh_state==REFRESH_LOADING&&s.sync_step==NET_SYNC_APPS&&s.sync_fetched==1&&s.sync_total==3);network_licenses_hide(c);s=wait_idle(c);assert(s.licenses_total==3&&s.refresh_state==REFRESH_CANCELLED);adapter_fault(0);
 network_destroy(c);c=network_create_with_store(argv[1]);assert(c);network_catalog_default_filter(c,0);assert(network_start(c,11)==0);s=wait_idle(c);assert(s.auth_state==0&&s.licenses_total==0);
 check_sync_after_cache_restore(c,argv[1]);
 assert(network_logout(c)==0);s=wait_idle(c);assert(s.logout_state==LOGOUT_COMPLETE&&s.auth_state==0&&s.licenses_total==0);
 login(c);assert(network_start(c,14)==0);s=wait_idle(c);assert(s.auth_state==3&&s.logout_state==LOGOUT_NONE&&s.licenses_total==3);
 adapter_fault(3);assert(network_start(c,11)==0);s=wait_idle(c);assert(s.auth_state==8&&!s.auth_steam_id[0]&&!s.qr.size&&s.licenses_total==0&&s.licenses_count==0);assert(network_start(c,14)==-1);
 adapter_fault(0);login(c);s=wait_idle(c);assert(!s.metadata_from_disk&&s.licenses_total==0);assert(network_start(c,14)==0);s=wait_idle(c);assert(s.licenses_total==3);
 /* An empty verified library must not overrun its zero-length buffer when replaced. */
 adapter_fault(7);assert(network_start(c,14)==0);s=wait_idle(c);assert(s.refresh_state==REFRESH_IDLE&&s.licenses_total==0);adapter_fault(0);assert(network_start(c,14)==0);s=wait_idle(c);assert(s.licenses_total==3);
 /* A transient catalog error drops CM; the retry waits for the reconnect instead of failing as incomplete. */
 adapter_fault(8);assert(network_start(c,14)==0);for(unsigned i=0;i<10000;++i){network_login_tick(c);network_status(c,&s);if(!s.busy&&s.refresh_state!=REFRESH_LOADING)break;usleep(1000);}
 assert(s.refresh_state==REFRESH_IDLE&&s.auth_state==3&&s.licenses_total==3&&s.licenses_retries==1);adapter_fault(0);
 assert(network_logout(c)==0);s=wait_idle(c);assert(s.logout_state==LOGOUT_COMPLETE);network_destroy(c);MemoryStats stats;memory_stats(&stats);assert(stats.current==0);puts("{\"native_adapter\":true,\"RAM_restart\":true,\"cache\":true,\"logout\":true}");return 0;}
