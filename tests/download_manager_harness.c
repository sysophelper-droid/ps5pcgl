/* SPDX-License-Identifier: GPL-3.0-or-later
 * ASan/UBSan harness for the download manager: real network_client worker
 * (native backend, login/catalog from native_adapter_fake.c), fake CM depot
 * layer (download_manager_fake.c), real CDN client against a local TLS fake,
 * real install store on temporary storage targets.
 *   download_manager_harness <work dir> <command>...
 * work dir holds state/ (private root, 0700), net/ (network store), data/
 * (internal target) and mnt/usb0 (USB target). Commands (one JSON line each):
 *   testcfg:<retry base ms>:<cdn timeout ms>:<cloud port>
 *   start | login | signin | logout | stop | end | crash | sleep:<ms>
 *   install:<appid>:<target> update:<appid> verify:<appid> uninstall:<appid> move:<appid>:<target>
 *   pause:<appid> resume:<appid> cancel:<appid> up:<appid> clear check:<appid> size:<appid>
 *   wait:<appid>:<state>:<ms>      wait until the newest entry of appid is in state
 *   phase:<appid>:<phase>:<ms>     wait until the running entry's local phase moves (0 < phase_done)
 *   stoptime:<appid>:<state>:<ms>  time until the entry reaches state (pause/cancel latency)
 * Environment: DM_CONNECTIONS / DM_PROCESSORS size the chunk pipeline.
 *   bytes:<appid>:<n>:<ms>         wait until bytes_done >= n while running
 *   app:<appid>  status  targets  calls  refresh
 *   chmod:<octal>:<path below the work dir>  (a drive turns writable again in the same process)
 *   fault:<op>:<countdown>:<errno> install_store fault injection
 *   config:<path>                  switch the fake CM configuration
 *   cloud:<appid>:<phase>  cloudwait:<state>:<ms>  resolve:<res>:<confirm>  dismiss
 *   pendadd:<appid>  pending       durable post-session uploads (download_cloud_pending_add / download_cloud_pending)
 *   http:<spec file>               download_cloud_http_send (see test)
 *   installn:<appid>:<target>:<hex> install with a raw display name (hex bytes)
 *   cpu                            process CPU time (busy-loop checks)
 *   appinfo:<appid>                download_app_info (launch pipeline), DLC ownership per depot
 *   installed                      download_installed
 *   table                          download_install_table (revision kept between calls)
 *   lang:<name|->                  download_set_language ("-" = console language)
 *   dlc:<appid>                    download_app_dlc (owned DLC from extended/listofdlc)
 *   parsedlc:<file>                download_parse_dlc_list of a text file
 *   parselang:<file>               download_parse_languages of a text file (names in settings order)
 *   applang:<appid>                download_app_languages (common/languages of the fake appinfo text)
 *   gamelang:<appid>               download_game_language_changed (after DM_GAME_LANGUAGE changed in the test)
 *   effective:<appid>              download_game_language without depots (the wanted language)
 * DM_GAME_LANGUAGE=<appid>:<index>[,...] = DownloadConfig.game_language (profile "Język gry" overrides).
 *   faults:<n>:<ms>:<MiB>          next n Job allocations fail, picked entries wait ms, internal-drive reserve
 *   extreserve:<MiB>               reserve of the extended storage targets (/mnt/ext*, storage_targets_set_ext_reserve)
 *   slowread:<us>                  install_store reads sleep us first (slow disk)
 *   hashed                         chunks finish re-read (install.stage 18), finish runs, checkpoints (19)
 * Epic games (docs/EPIC_INSTALL.md):
 *   connect:<port>                 every TLS session goes to 127.0.0.1:port (SNI/verification keep the names)
 *   epicon                         the next start gets DownloadConfig.epic (session: EPIC_TEST_TOKEN / EPIC_TEST_ACCOUNT env)
 *   epicready:<0|1>                Epic account signed in or not
 *   epicfacts:<file>               epic-games.bin in the state dir from tab-separated lines:
 *                                  id main flags third_party app namespace catalog build cloud include exclude args
 *   epicinfo:<appid>               the install's epic-game.bin (eos, exe, command, dlc)
 * GOG games (docs/GOG_INSTALL.md):
 *   gogon                          the next start gets DownloadConfig.gog (session: GOG_TEST_TOKEN / GOG_TEST_REFRESH / GOG_TEST_USER env)
 *   gogready:<0|1>                 GOG account signed in or not
 *   gogreg:<product>               registry gog-ids.bin in the state dir: assigns (or finds) the game id of product
 *   goginfo:<appid>                the install's gog-game.bin (exe, workdir, args, flags, dlc)
 * "end" reports save_failures: queue save failures seen (DOWNLOAD_STATE 4213). */
#include "download_manager.h"
#include "install_store.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include "net_platform.h"
#include "steam_transport.h"
#include "steamworks_layer.h"
#include "epic_games.h"
#include "epic_install.h"
#include "gog_launch.h"
#include "gog_library.h"
#include "game_data.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

unsigned dm_fake_calls(int op);const char *dm_fake_op_name(int op);int dm_fake_op_count(void);
static atomic_int early_start;
static atomic_int diag_bad,diag_count,alias_skips,save_failures,hashed_chunks,hash_runs,checkpoints;
void diag_emit(diag_event event,int result,int error){
 if(event==DIAG_DOWNLOAD_STATE&&result==4212)while(atomic_load(&early_start))usleep(1000);
 atomic_fetch_add(&diag_count,1);
 /* install.stage 18: chunks finish had to read again (not verified on download); 19: checkpoint saved */
 if(event==DIAG_INSTALL_STAGE&&result==18){atomic_fetch_add(&hashed_chunks,error);atomic_fetch_add(&hash_runs,1);}
 if(event==DIAG_INSTALL_STAGE&&result==19)atomic_fetch_add(&checkpoints,1);
 if(event==DIAG_DOWNLOAD_STATE&&result==4282&&error==1)atomic_fetch_add(&alias_skips,1);
 if(event==DIAG_DOWNLOAD_STATE&&result==4213)atomic_fetch_add(&save_failures,1);
 if((event==DIAG_DEPOT_STAGE||event==DIAG_DEPOT_FAILED||event==DIAG_DOWNLOAD_STATE||event==DIAG_DOWNLOAD_PROGRESS||event==DIAG_INSTALL_STAGE||
     event==DIAG_INSTALL_ERROR||event==DIAG_STORAGE_TARGET||event==DIAG_CLOUD_STAGE||event==DIAG_CLOUD_FAILED||event==DIAG_RUNTIME_STAGE||event==DIAG_RUNTIME_FAILED)&&
    (result<0||result>1000000))atomic_fetch_add(&diag_bad,1);
}
static char work[900],state_dir[1000],net_dir[1000],data_dir[1000],mnt_dir[1000];
static DownloadManager *dm;   /* (defined below) */
static int epic_on;static atomic_int epic_ready_flag;
static int epic_ready(void *ctx){(void)ctx;return atomic_load(&epic_ready_flag);}
static int epic_session(void *ctx,EpicSession *out){
 (void)ctx;memset(out,0,sizeof(*out));if(!atomic_load(&epic_ready_flag))return -1;
 const char *t=getenv("EPIC_TEST_TOKEN"),*a=getenv("EPIC_TEST_ACCOUNT");
 snprintf(out->access_token,sizeof(out->access_token),"%s",t?t:"eg1~TEST");snprintf(out->account_id,sizeof(out->account_id),"%s",a?a:"0123456789abcdef0123456789abcdef");
 snprintf(out->display_name,sizeof(out->display_name),"Gracz");return 0;
}
static const DownloadEpicOps epic_ops={NULL,epic_ready,epic_session,NULL};
/* epicfacts: tab-separated fields, "-" = empty text. */
static void epic_facts(const char *file){
 FILE *f=fopen(file,"r");EpicGameFacts *facts=calloc(64,sizeof(*facts));unsigned n=0;char line[2048];
 while(f&&facts&&n<64&&fgets(line,sizeof(line),f)){
  line[strcspn(line,"\r\n")]=0;if(!line[0])continue;char *field[12];unsigned k=0;char *p=line;
  while(k<12){field[k++]=p;char *t=strchr(p,'\t');if(!t)break;*t=0;p=t+1;}
  if(k<12)continue;EpicGameFacts *x=&facts[n++];
  x->id=(uint32_t)strtoul(field[0],NULL,10);x->main_id=(uint32_t)strtoul(field[1],NULL,10);x->flags=(uint32_t)strtoul(field[2],NULL,10);x->third_party=(uint8_t)atoi(field[3]);
  char *dst[8]={x->app_name,x->namespace_id,x->catalog_item_id,x->build_version,x->cloud_folder,x->cloud_include,x->cloud_exclude,x->launch_args};
  size_t cap[8]={sizeof(x->app_name),sizeof(x->namespace_id),sizeof(x->catalog_item_id),sizeof(x->build_version),sizeof(x->cloud_folder),sizeof(x->cloud_include),sizeof(x->cloud_exclude),sizeof(x->launch_args)};
  for(unsigned i=0;i<8;++i)snprintf(dst[i],cap[i],"%s",strcmp(field[4+i],"-")?field[4+i]:"");
 }
 if(f)fclose(f);
 int rc=facts?epic_games_save(state_dir,facts,n):-1;printf("{\"cmd\":\"epicfacts\",\"rc\":%d,\"count\":%u}\n",rc,n);free(facts);
}
static void epic_info(uint32_t appid){
 DownloadAppState a;download_app_state(dm,appid,&a);StorageTargetList l;download_storage_targets(dm,&l);
 const StorageTarget *t=storage_targets_find(&l,a.target_id);char game[1100];EpicInstallInfo *i=calloc(1,sizeof(*i));int rc=-2;
 if(t&&i&&!install_game_dir(t->games,appid,game,sizeof(game)))rc=epic_install_info_load(game,i);
 printf("{\"cmd\":\"epicinfo\",\"rc\":%d,\"eos\":%u,\"state_eos\":%u,\"exe\":\"%s\",\"command\":\"%s\",\"build\":\"%s\",\"dlc\":[",rc,i?i->eos:0,a.epic_eos,i?i->launch_exe:"",i?i->launch_command:"",i?i->build_version:"");
 for(unsigned k=0;i&&k<i->dlc_count;++k)printf("%s%u",k?",":"",i->dlc[k]);printf("]}\n");free(i);
}
static int gog_on;static atomic_int gog_ready_flag;
static int gog_ready(void *ctx){(void)ctx;return atomic_load(&gog_ready_flag);}
static int gog_session(void *ctx,GogToken *out){
 (void)ctx;memset(out,0,sizeof(*out));if(!atomic_load(&gog_ready_flag))return -1;
 const char *t=getenv("GOG_TEST_TOKEN"),*r=getenv("GOG_TEST_REFRESH"),*u=getenv("GOG_TEST_USER");
 snprintf(out->access_token,sizeof(out->access_token),"%s",t?t:"gogtoken");snprintf(out->refresh_token,sizeof(out->refresh_token),"%s",r?r:"gogrefresh");
 snprintf(out->user_id,sizeof(out->user_id),"%s",u?u:"48628349957132247");snprintf(out->username,sizeof(out->username),"Gracz");out->expires_at=4000000000;return 0;
}
static const DownloadGogOps gog_ops={NULL,gog_ready,gog_session,NULL};
static void gog_reg(const char *product){
 GogRegistry *r=NULL;uint32_t id=0;int rc=gog_registry_load(state_dir,&r);
 if(!rc){rc=gog_registry_assign(r,strtoull(product,NULL,10),&id);if(rc>=0)rc=gog_registry_save(r,state_dir);gog_registry_free(r);}
 printf("{\"cmd\":\"gogreg\",\"rc\":%d,\"id\":%u}\n",rc,id);
}
static void gog_info(uint32_t appid){
 DownloadAppState a;download_app_state(dm,appid,&a);StorageTargetList l;download_storage_targets(dm,&l);
 const StorageTarget *t=storage_targets_find(&l,a.target_id);char game[1100];GogInstallInfo *i=calloc(1,sizeof(*i));int rc=-2;
 if(t&&i&&!install_game_dir(t->games,appid,game,sizeof(game)))rc=gog_install_info_load(game,i);
 printf("{\"cmd\":\"goginfo\",\"rc\":%d,\"flags\":%u,\"exe\":\"%s\",\"workdir\":\"%s\",\"args\":\"",rc,i?i->flags:0,i?i->launch_exe:"",i?i->working_dir:"");
 for(const char *c=i?i->arguments:"";*c;++c){if(*c=='"'||*c=='\\')putchar('\\');putchar(*c);}
 printf("\",\"language\":\"%s\",\"client\":%d,\"build\":\"%s\",\"dlc\":[",i?i->language:"",i&&i->client_id[0]?1:0,i?i->build_id:"");
 for(unsigned k=0;i&&k<i->dlc_count;++k)printf("%s%llu",k?",":"",(unsigned long long)i->dlc[k]);printf("]}\n");free(i);
}
static NetworkClient *net,*images;static DownloadManager *dm;
static unsigned game_language(void *ctx,uint32_t appid){
 (void)ctx;const char *v=getenv("DM_GAME_LANGUAGE");
 while(v&&*v){char *end;unsigned long a=strtoul(v,&end,10);if(*end!=':')break;unsigned long c=strtoul(end+1,&end,10);if(a==appid)return (unsigned)c;v=*end==','?end+1:end;if(!*end)break;}
 return 0;
}
static void lang_names(uint32_t m){printf("[");int k=0;for(unsigned i=1;i<STEAMWORKS_LANGUAGE_CHOICES;++i)if(m&steamworks_language_bit(steamworks_language_choice(i)))printf("%s\"%s\"",k++?",":"",steamworks_language_choice(i));printf("]");}
static int prepare_calls;
static int prepare(void *ctx,uint32_t appid,const char *game,int reason){(void)ctx;(void)appid;(void)reason;++prepare_calls;struct stat st;return game&&!lstat(game,&st)?0:-1;}
static atomic_int forget_calls,forget_bad;
static void forget(void *ctx,uint32_t appid,const char *game){(void)ctx;struct stat st;atomic_fetch_add(&forget_calls,1);if(!appid||!game||lstat(game,&st))atomic_fetch_add(&forget_bad,1);}
/* Local games (docs/LOCAL_GAMES.md section 11): DM_LOCAL "<id>:<dir>:<target>:<kind>" is the only present local game,
 * DM_LOCAL_DIR the private local folder. placed/rescan calls are counted; the last placed folder is printed by localcalls. */
static int local_on;static atomic_int placed_calls,placed_moved,rescan_calls;static char placed_dir[1200];
static int local_source(void *ctx,uint32_t id,char *dir,size_t cap,uint32_t *target,int *kind){
 (void)ctx;const char *v=getenv("DM_LOCAL");if(!v)return 1;char copy[1200];snprintf(copy,sizeof(copy),"%s",v);char *a=strchr(copy,':');if(!a)return 1;*a++=0;
 char *b=strrchr(a,':');if(!b)return 1;*b++=0;char *t=strrchr(a,':');if(!t)return 1;*t++=0;
 if((uint32_t)strtoul(copy,NULL,10)!=id)return 1;struct stat st;if(stat(a,&st))return 3;
 snprintf(dir,cap,"%s",a);*target=(uint32_t)strtoul(t,NULL,10);*kind=atoi(b);return 0;}
static int local_placed(void *ctx,uint32_t id,int moved,const char *dest){(void)ctx;(void)id;atomic_fetch_add(&placed_calls,1);if(moved)atomic_fetch_add(&placed_moved,1);snprintf(placed_dir,sizeof(placed_dir),"%s",dest);return 0;}
static void local_rescan_cb(void *ctx){(void)ctx;atomic_fetch_add(&rescan_calls,1);}
static DownloadLocalOps local_ops={NULL,local_source,local_placed,local_rescan_cb,NULL};
/* "Usuń grę i dane" (docs/GAME_DATA_CLEANUP.md): the real game_data_purge on the harness roots (private = state, prospero);
 * the entry must still be RUNNING while the hook runs (no other job of the game can start meanwhile). */
static atomic_int purge_calls,purge_not_running;static atomic_uint purge_last;
static int purge_hook(void *ctx,uint32_t appid){
 (void)ctx;atomic_fetch_add(&purge_calls,1);atomic_store(&purge_last,appid);
 DownloadStatus *s=calloc(1,sizeof(*s));if(s){download_status(dm,s);int running=0;for(unsigned i=0;i<s->count;++i)if(s->entries[i].appid==appid&&s->entries[i].state==DL_STATE_RUNNING)running=1;
  if(!running)atomic_fetch_add(&purge_not_running,1);free(s);}
 return game_data_purge(appid,NULL);
}
static NetworkStatus wait_idle(void){NetworkStatus s;for(unsigned i=0;i<20000;++i){network_status(net,&s);if(!s.busy)return s;usleep(1000);}fprintf(stderr,"network busy\n");exit(3);}
static void appinfo(uint32_t appid);
static void start(uint32_t early){
 net=network_create_with_store(net_dir);images=network_create_with_store(net_dir);if(!net||!images){fprintf(stderr,"network\n");exit(3);}
 DownloadConfig c;memset(&c,0,sizeof(c));c.network=net;c.images=images;c.state_dir=state_dir;c.language="polish";c.prepare_game=prepare;c.forget_account=forget;c.game_language=game_language;c.purge_game=purge_hook;
 if(epic_on)c.epic=&epic_ops;
 if(local_on){local_ops.local_dir=getenv("DM_LOCAL_DIR");c.local=&local_ops;}
 if(gog_on)c.gog=&gog_ops;
 const char *conn=getenv("DM_CONNECTIONS"),*proc=getenv("DM_PROCESSORS");   /* pipeline size (tests, benchmark) */
 if(conn)c.connections=(unsigned)strtoul(conn,NULL,10);if(proc)c.processors=(unsigned)strtoul(proc,NULL,10);
 int retry=early&&getenv("DM_TEST_STORE_RETRY");
 if(retry&&chmod(state_dir,0755))exit(4); /* private_store_open rejects this until restored */
 atomic_store(&early_start,early!=0);
 dm=download_manager_create(&c);if(!dm){fprintf(stderr,"create %d\n",errno);exit(3);}
 DownloadStatus s;
 if(early){
  download_status(dm,&s);if(s.ready)exit(4);
  appinfo(early);
  if(retry&&chmod(state_dir,0700))exit(4);
  atomic_store(&early_start,0);
 }
 for(unsigned i=0;i<20000;++i){download_status(dm,&s);if(s.ready)break;usleep(1000);}
 printf("{\"cmd\":\"start\",\"ready\":%d,\"count\":%u,\"persist_error\":%d}\n",s.ready,s.count,s.persist_error);
}
static void login(void){
 if(network_start(net,8)){fprintf(stderr,"login start\n");exit(3);}NetworkStatus s=wait_idle();
 for(unsigned i=0;i<5000&&s.auth_state!=3;++i){network_login_tick(net);usleep(1000);network_status(net,&s);}
 int rc=1;for(unsigned i=0;i<5000&&rc==1;++i){network_login_tick(net);rc=network_start(net,14);if(rc==1)usleep(1000);}
 if(rc){fprintf(stderr,"catalog %d\n",rc);exit(3);}
 for(unsigned i=0;i<20000;++i){network_status(net,&s);if(!s.busy&&s.licenses_state==2)break;network_login_tick(net);usleep(1000);}
 DownloadStatus d;for(unsigned i=0;i<5000;++i){download_status(dm,&d);if(d.account_ready)break;usleep(1000);}
 printf("{\"cmd\":\"login\",\"auth\":%d,\"catalog\":%u,\"account_ready\":%d}\n",s.auth_state,s.licenses_total,d.account_ready);
}
/* Sign-in after a restart: the library comes from the metadata cache (no catalog sync at start-up). */
static void signin(void){
 if(network_start(net,8)){fprintf(stderr,"resume start\n");exit(3);}NetworkStatus s=wait_idle();
 for(unsigned i=0;i<10000&&!(s.auth_state==3&&!s.busy&&s.licenses_state==2&&s.metadata_from_disk);++i){network_login_tick(net);usleep(1000);network_status(net,&s);}
 DownloadStatus d;for(unsigned i=0;i<5000;++i){download_status(dm,&d);if(d.account_ready)break;usleep(1000);}
 printf("{\"cmd\":\"signin\",\"auth\":%d,\"from_disk\":%d,\"account_ready\":%d}\n",s.auth_state,s.metadata_from_disk,d.account_ready);
}
static void stop(void){
 download_manager_destroy(dm);dm=NULL;network_destroy(images);network_destroy(net);images=net=NULL;
 MemoryStats m;memory_stats(&m);printf("{\"cmd\":\"stop\",\"memory_current\":%llu}\n",(unsigned long long)m.current);
}
static const DownloadEntryStatus *newest(const DownloadStatus *s,uint32_t appid){const DownloadEntryStatus *e=NULL;for(unsigned i=0;i<s->count;++i)if(s->entries[i].appid==appid)e=&s->entries[i];return e;}
static void print_entry(const char *cmd,const DownloadEntryStatus *e,int rc){
 if(!e){printf("{\"cmd\":\"%s\",\"rc\":%d,\"entry\":null}\n",cmd,rc);return;}
 printf("{\"cmd\":\"%s\",\"rc\":%d,\"appid\":%u,\"op\":%u,\"state\":%u,\"phase\":%u,\"error\":%u,\"hint\":%u,\"target\":%u,\"dest\":%u,\"bytes_done\":%llu,\"bytes_total\":%llu,"
  "\"write_done\":%llu,\"write_total\":%llu,\"files_done\":%u,\"files_total\":%u,\"speed\":%u,\"eta_known\":%u,\"eta\":%u,\"retry\":%u,\"name\":\"%s\","
  "\"phase_done\":%llu,\"phase_total\":%llu,\"stopping\":%u,\"skipped\":%u}\n",
  cmd,rc,e->appid,e->op,e->state,e->phase,e->error,e->hint,e->target_id,e->dest_id,(unsigned long long)e->bytes_done,(unsigned long long)e->bytes_total,
  (unsigned long long)e->write_done,(unsigned long long)e->write_total,e->files_done,e->files_total,e->speed,e->eta_known,e->eta_seconds,e->retry_seconds,e->name,
  (unsigned long long)e->phase_done,(unsigned long long)e->phase_total,e->stopping,e->skipped_depots);
}
/* waitinfo: phases = bit mask of phases seen while running; per local phase the largest phase_total,
 * whether it moved (0 < phase_done < phase_total seen) and whether an ETA was shown in it. */
static void wait_state(uint32_t appid,unsigned state,unsigned ms){
 DownloadStatus s;const DownloadEntryStatus *e=NULL;uint64_t until=np_milliseconds()+ms;int seen_running=0;unsigned max_speed=0,eta_seen=0,phases=0,stopping=0;
 unsigned long long ptotal[DL_PHASE_COUNT]={0};unsigned pmoved[DL_PHASE_COUNT]={0},peta[DL_PHASE_COUNT]={0};
 for(;;){download_status(dm,&s);e=newest(&s,appid);
  if(e&&e->state==DL_STATE_RUNNING){seen_running=1;if(e->speed>max_speed)max_speed=e->speed;if(e->eta_known)eta_seen=1;phases|=1u<<e->phase;if(e->stopping)stopping|=1u<<e->stopping;
   if(e->phase<DL_PHASE_COUNT){if(e->phase_total>ptotal[e->phase])ptotal[e->phase]=e->phase_total;if(e->phase_done&&e->phase_done<e->phase_total)pmoved[e->phase]=1;
    if(e->eta_known&&e->phase_total)peta[e->phase]=1;if(e->phase_done>e->phase_total){fprintf(stderr,"phase_done > phase_total\n");exit(4);}}}
  if(e&&e->state==state)break;if(np_milliseconds()>until)break;usleep(1000);}
 print_entry("wait",e,e&&e->state==state?0:-1);
 printf("{\"cmd\":\"waitinfo\",\"seen_running\":%d,\"max_speed\":%u,\"eta_seen\":%u,\"phases\":%u,\"stopping\":%u,\"phase_total\":[",seen_running,max_speed,eta_seen,phases,stopping);
 for(unsigned i=0;i<DL_PHASE_COUNT;++i)printf("%s%llu",i?",":"",ptotal[i]);printf("],\"phase_moved\":[");
 for(unsigned i=0;i<DL_PHASE_COUNT;++i)printf("%s%u",i?",":"",pmoved[i]);printf("],\"phase_eta\":[");
 for(unsigned i=0;i<DL_PHASE_COUNT;++i)printf("%s%u",i?",":"",peta[i]);printf("]}\n");
}
/* phase:<appid>:<phase>:<ms>  wait until the running entry is in phase with 0 < phase_done (local phase moving) */
static void wait_phase(uint32_t appid,unsigned phase,unsigned ms){
 DownloadStatus s;const DownloadEntryStatus *e=NULL;uint64_t until=np_milliseconds()+ms;int ok=0;
 for(;;){download_status(dm,&s);e=newest(&s,appid);if(e&&e->state==DL_STATE_RUNNING&&e->phase==phase&&e->phase_done>0){ok=1;break;}if(np_milliseconds()>until)break;usleep(500);}
 print_entry("phase",e,ok?0:-1);
}
/* stoptime:<appid>:<state>:<ms>  ms until the newest entry of appid reached state (after pause/cancel) */
static void stop_time(uint32_t appid,unsigned state,unsigned ms){
 DownloadStatus s;const DownloadEntryStatus *e=NULL;uint64_t start=np_milliseconds(),until=start+ms;unsigned stopping=0;
 for(;;){download_status(dm,&s);e=newest(&s,appid);if(e&&e->stopping)stopping|=1u<<e->stopping;if(e&&e->state==state)break;if(np_milliseconds()>until)break;usleep(500);}
 printf("{\"cmd\":\"stoptime\",\"rc\":%d,\"ms\":%llu,\"stopping\":%u}\n",e&&e->state==state?0:-1,(unsigned long long)(np_milliseconds()-start),stopping);
}
static void wait_bytes(uint32_t appid,unsigned long long n,unsigned ms){
 DownloadStatus s;const DownloadEntryStatus *e=NULL;uint64_t until=np_milliseconds()+ms;
 for(;;){download_status(dm,&s);e=newest(&s,appid);if(e&&e->state==DL_STATE_RUNNING&&e->phase==DL_PHASE_DOWNLOAD&&e->bytes_done>=n)break;if(np_milliseconds()>until)break;usleep(1000);}
 print_entry("bytes",e,e&&e->bytes_done>=n?0:-1);
}
static void app_state(uint32_t appid){
 DownloadAppState a;int rc=download_app_state(dm,appid,&a);
 printf("{\"cmd\":\"app\",\"rc\":%d,\"appid\":%u,\"install_state\":%u,\"target\":%u,\"size\":%llu,\"build\":%u,\"update\":%u,\"queued\":%d,\"size_known\":%u,\"install_size\":%llu,\"download_size\":%llu,\"steam_path\":%u,\"missing\":%d}\n",
  rc,a.appid,a.install_state,a.target_id,(unsigned long long)a.size_on_disk,a.build_id,a.update,a.queued,a.size_known,(unsigned long long)a.install_size,(unsigned long long)a.download_size,a.steam_path,a.branch_missing);
}
static void seed_install(uint32_t id,uint32_t depot,uint64_t gid){
 char root[STORAGE_PATH_MAX],game[STORAGE_PATH_MAX];InstallRecord r;
 InstallDepot d={.depot_id=depot,.target_gid=gid};
 int n=snprintf(root,sizeof(root),"%s/ps5pcgamelauncher/games",data_dir);
 if(n<0||(size_t)n>=sizeof(root)||app_paths_mkdirs(root,0700)||
    install_begin(root,id,1,&d,1,&r)||install_game_dir(root,id,game,sizeof(game)))exit(4);
 r.state=INSTALL_INSTALLED;r.flags=0;r.build_id=1;r.depots[0].manifest_gid=gid;
 if(install_record_save(game,&r))exit(4);
}
static void updates_view(void){
 GameUpdates u;download_updates_status(dm,&u);
 printf("{\"cmd\":\"updates\",\"checking\":%u,\"waiting\":%u,\"failed\":%u,\"ready\":%u,\"games\":[",u.checking,u.waiting,u.failed,u.ready);
 for(unsigned i=0;i<u.count;++i){const GameUpdate *g=&u.games[i];
  printf("%s{\"appid\":%u,\"selected\":%u,\"download_known\":%u,\"disk_known\":%u,\"download\":%llu,\"delta\":%lld}",
   i?",":"",g->appid,g->selected,g->download_known,g->disk_known,(unsigned long long)g->download,(long long)g->disk_delta);}
 puts("]}");
}
static void cdn_view(unsigned provider){
 CdnView v;download_cdn_status(dm,provider,&v);
 printf("{\"cmd\":\"cdnview\",\"testing\":%u,\"waiting\":%u,\"manual\":\"%s\",\"winner\":\"%s\",\"hosts\":{",v.testing,v.waiting,v.manual.host,v.winner);
 for(unsigned i=0;i<v.count;++i)printf("%s\"%s\":%u",i?",":"",v.hosts[i].host,v.hosts[i].bytes_per_second);
 puts("}}");
}
static void status(void){
 DownloadStatus s;download_status(dm,&s);
 printf("{\"cmd\":\"status\",\"count\":%u,\"active\":%d,\"ready\":%d,\"persist_error\":%d,\"account_ready\":%d,\"entries\":[",s.count,s.active,s.ready,s.persist_error,s.account_ready);
 for(unsigned i=0;i<s.count;++i)printf("%s{\"appid\":%u,\"op\":%u,\"state\":%u,\"error\":%u,\"name\":\"%s\"}",i?",":"",s.entries[i].appid,s.entries[i].op,s.entries[i].state,s.entries[i].error,s.entries[i].name);
 printf("]}\n");
}
static void targets(void){
 StorageTargetList l;download_storage_targets(dm,&l);printf("{\"cmd\":\"targets\",\"ready\":%u,\"list\":[",l.ready);
 for(unsigned i=0;i<l.count;++i)printf("%s{\"id\":%u,\"status\":%u}",i?",":"",l.targets[i].id,l.targets[i].status);printf("]}\n");
}
static void print_calls(void){
 printf("{\"cmd\":\"calls\"");for(int i=0;i<dm_fake_op_count();++i)printf(",\"%s\":%u",dm_fake_op_name(i),dm_fake_calls(i));
 printf(",\"prepare\":%d,\"forget\":%d,\"forget_bad\":%d}\n",prepare_calls,atomic_load(&forget_calls),atomic_load(&forget_bad));
}
static void cloud_wait(int state,unsigned ms){
 DownloadCloudStatus c;uint64_t until=np_milliseconds()+ms;
 for(;;){download_cloud_status(dm,&c);if(c.state==state||np_milliseconds()>until)break;usleep(2000);}
 printf("{\"cmd\":\"cloudwait\",\"state\":%d,\"appid\":%u,\"phase\":%d,\"status\":%d,\"failure\":%d,\"pending\":%u,\"done\":%llu,\"total\":%llu,\"downloaded\":%u,\"uploaded\":%u,\"local_files\":%u,\"remote_files\":%u}\n",
  c.state,c.appid,c.phase,c.summary.status,c.failure,c.pending_remote,(unsigned long long)c.done,(unsigned long long)c.total,c.outcome.downloaded,c.outcome.uploaded,c.summary.local_files,c.summary.remote_files);
}
/* http spec file: lines "method N", "host H", "path P", "header NAME VALUE", "body <file>", "limit N", "sink <file>" */
typedef struct {FILE *in,*out;} HttpCtx;
static int body_read(void *ctx,uint64_t off,unsigned char *out,size_t n){HttpCtx *h=ctx;if(fseeko(h->in,(off_t)off,SEEK_SET))return -1;return fread(out,1,n,h->in)==n?0:-1;}
static int sink_write(void *ctx,const unsigned char *d,size_t n){HttpCtx *h=ctx;return fwrite(d,1,n,h->out)==n?0:STEAM_IO_ERROR;}
static void http(const char *spec){
 FILE *f=fopen(spec,"r");if(!f){printf("{\"cmd\":\"http\",\"error\":\"spec\"}\n");return;}
 SteamCloudHttpRequest r;memset(&r,0,sizeof(r));static char host[256],path[2048],names[8][64],values[8][512];SteamCloudHeader hs[8];HttpCtx ctx={0};char line[3000];unsigned nh=0;
 r.method=STEAM_CLOUD_HTTP_GET;r.response_limit=1<<20;
 while(fgets(line,sizeof(line),f)){
  line[strcspn(line,"\n")]=0;char *v=strchr(line,' ');if(!v)continue;*v++=0;
  if(!strcmp(line,"method"))r.method=atoi(v);else if(!strcmp(line,"host"))snprintf(host,sizeof(host),"%s",v);else if(!strcmp(line,"path"))snprintf(path,sizeof(path),"%s",v);
  else if(!strcmp(line,"limit"))r.response_limit=strtoull(v,NULL,10);
  else if(!strcmp(line,"header")&&nh<8){char *val=strchr(v,' ');if(val)*val++=0;snprintf(names[nh],64,"%s",v);
   snprintf(values[nh],512,"%s",val?val:"");for(char *p=values[nh];*p;++p)if(*p=='~')*p='\r';hs[nh].name=names[nh];hs[nh].value=values[nh];++nh;}
  else if(!strcmp(line,"body")){ctx.in=fopen(v,"rb");if(ctx.in){fseeko(ctx.in,0,SEEK_END);r.body_size=(uint64_t)ftello(ctx.in);r.body=body_read;r.body_ctx=&ctx;}}
  else if(!strcmp(line,"sink")){ctx.out=fopen(v,"wb");r.sink=sink_write;r.sink_ctx=&ctx;}
 }
 fclose(f);r.host=host;r.path=path;r.headers=hs;r.header_count=nh;
 atomic_int cancel;atomic_init(&cancel,0);int status=-1;int rc=download_cloud_http_send(&cancel,&r,&status);
 if(ctx.in)fclose(ctx.in);if(ctx.out)fclose(ctx.out);
 MemoryStats m;memory_stats(&m);
 printf("{\"cmd\":\"http\",\"rc\":%d,\"status\":%d,\"memory_current\":%llu}\n",rc,status,(unsigned long long)m.current);
}
/* download_app_info (launch pipeline): launch/depot/DLC ownership summary. */
static void appinfo(uint32_t appid){
 SteamAppInstallInfo *info=memory_alloc(sizeof(*info));uint8_t owned[STEAM_APPINFO_DEPOTS];atomic_int cancel;atomic_init(&cancel,0);
 int rc=info?download_app_info(dm,appid,info,owned,&cancel):-2;
 printf("{\"cmd\":\"appinfo\",\"rc\":%d,\"appid\":%u,\"depots\":%u,\"branch\":\"%s\",\"dlc\":[",rc,info?info->appid:0,info?info->depot_count:0,info?info->branch:"");
 unsigned k=0;for(uint32_t i=0;info&&i<info->depot_count&&i<STEAM_APPINFO_DEPOTS;++i)if(info->depots[i].dlc_appid)printf("%s[%u,%u]",k++?",":"",info->depots[i].dlc_appid,owned[i]);
 printf("]}\n");memory_free(info);
}
/* Night 2026-11-15 L2 (docs/STEAM_INSTALL_L2.md): the DLC list of an installed game, waited for (timeout ms). */
static void dlc_wait(uint32_t appid,unsigned timeout){
 DownloadDlcStatus st;unsigned waited=0;
 for(;;){download_dlc_status(dm,&st);if(st.appid==appid&&(st.state==DL_DLC_READY||st.state==DL_DLC_FAILED))break;if(waited>=timeout)break;usleep(10000);waited+=10;}
 printf("{\"cmd\":\"dlcwait\",\"appid\":%u,\"state\":%d,\"error\":%d,\"pending\":%u,\"steam_path\":%u,\"entries\":[",st.appid,st.state,st.error,st.pending,st.steam_path);
 for(unsigned i=0;i<st.count;++i)printf("%s[%u,%u,%u,%u,%llu,%llu]",i?",":"",st.entries[i].appid,st.entries[i].enabled,st.entries[i].installed,st.entries[i].depots,
  (unsigned long long)st.entries[i].size,(unsigned long long)st.entries[i].download);
 printf("]}\n");
}
int main(int argc,char **argv){
 if(argc<3){fprintf(stderr,"usage\n");return 2;}
 snprintf(work,sizeof(work),"%s",argv[1]);
 snprintf(state_dir,sizeof(state_dir),"%s/state",work);snprintf(net_dir,sizeof(net_dir),"%s/net",work);
 snprintf(data_dir,sizeof(data_dir),"%s/data",work);snprintf(mnt_dir,sizeof(mnt_dir),"%s/mnt",work);
 char prospero[1000],homebrew[1000];snprintf(prospero,sizeof(prospero),"%s/prospero",work);snprintf(homebrew,sizeof(homebrew),"%s/homebrew",work);
 storage_targets_set_roots_for_test(data_dir,mnt_dir,0);
 app_paths_set_roots_for_test(state_dir,NULL,homebrew,prospero,NULL);
 setvbuf(stdout,NULL,_IOLBF,0);
 for(int i=2;i<argc;++i){
  char cmd[600];snprintf(cmd,sizeof(cmd),"%s",argv[i]);char *a=strchr(cmd,':'),*b=NULL,*c=NULL;
  if(a){*a++=0;b=strchr(a,':');if(b){*b++=0;c=strchr(b,':');if(c)*c++=0;}}
  uint32_t appid=a?(uint32_t)strtoul(a,NULL,10):0;int rc=0;
  if(!strcmp(cmd,"start"))start(appid);
  else if(!strcmp(cmd,"testcfg"))download_manager_test_config(appid,(unsigned)strtoul(b,NULL,10),(unsigned)strtoul(c,NULL,10));
  else if(!strcmp(cmd,"faults")){download_manager_test_faults(appid,(unsigned)strtoul(b,NULL,10),(uint64_t)strtoull(c,NULL,10)<<20);printf("{\"cmd\":\"faults\"}\n");}
  else if(!strcmp(cmd,"extreserve")){storage_targets_set_ext_reserve((uint64_t)strtoull(a,NULL,10)<<20);printf("{\"cmd\":\"extreserve\"}\n");}
  else if(!strcmp(cmd,"login"))login();
  else if(!strcmp(cmd,"signin"))signin();
  else if(!strcmp(cmd,"connect")){steam_test_connect_override("127.0.0.1",appid);printf("{\"cmd\":\"connect\"}\n");}
  else if(!strcmp(cmd,"epicon")){epic_on=1;printf("{\"cmd\":\"epicon\"}\n");}
  else if(!strcmp(cmd,"localon")){local_on=1;printf("{\"cmd\":\"localon\"}\n");}
  else if(!strcmp(cmd,"offline")){
   OfflineRow rows[OFFLINE_INSTALL_MAX];unsigned n=0;int pending=0;rc=download_offline_refresh(dm);
   for(unsigned wait=0;!rc&&wait<500;++wait){n=download_offline_rows(dm,rows,OFFLINE_INSTALL_MAX,&pending);if(!pending)break;usleep(10000);}
   uint32_t id=n?rows[0].id:0;if(id)rc=download_enqueue_offline(dm,id,appid);
   printf("{\"cmd\":\"offline\",\"count\":%u,\"id\":%u,\"rc\":%d}\n",n,id,rc);
  }
  else if(!strcmp(cmd,"local")){rc=download_enqueue_local(dm,appid,atoi(b),c?(uint32_t)strtoul(c,NULL,10):0,"Gra lokalna");printf("{\"cmd\":\"local\",\"rc\":%d,\"errno\":%d}\n",rc,rc?errno:0);}
  else if(!strcmp(cmd,"localp")){rc=download_enqueue_local_ex(dm,appid,atoi(b),c?(uint32_t)strtoul(c,NULL,10):0,"Gra lokalna",DL_ENQUEUE_PURGE);printf("{\"cmd\":\"localp\",\"rc\":%d,\"errno\":%d}\n",rc,rc?errno:0);}
  else if(!strcmp(cmd,"uninstallp")){rc=download_enqueue_uninstall_ex(dm,appid,b?(unsigned)strtoul(b,NULL,10):DL_ENQUEUE_PURGE);printf("{\"cmd\":\"uninstallp\",\"rc\":%d,\"errno\":%d}\n",rc,rc?errno:0);}
  else if(!strcmp(cmd,"purgecalls")){printf("{\"cmd\":\"purgecalls\",\"calls\":%d,\"last\":%u,\"not_running\":%d}\n",atomic_load(&purge_calls),atomic_load(&purge_last),atomic_load(&purge_not_running));}
  else if(!strcmp(cmd,"localcalls")){printf("{\"cmd\":\"localcalls\",\"alias_skips\":%d,\"placed\":%d,\"moved\":%d,\"rescan\":%d,\"dir\":\"%s\"}\n",atomic_load(&alias_skips),atomic_load(&placed_calls),atomic_load(&placed_moved),atomic_load(&rescan_calls),placed_dir);}
  else if(!strcmp(cmd,"epicready")){atomic_store(&epic_ready_flag,(int)appid);printf("{\"cmd\":\"epicready\"}\n");}
  else if(!strcmp(cmd,"epicfacts"))epic_facts(a);
  else if(!strcmp(cmd,"epicinfo"))epic_info(appid);
  else if(!strcmp(cmd,"gogon")){gog_on=1;printf("{\"cmd\":\"gogon\"}\n");}
  else if(!strcmp(cmd,"memlimit")){size_t l=memory_set_limit((size_t)appid<<20);printf("{\"cmd\":\"memlimit\",\"limit\":%zu}\n",l>>20);}
  else if(!strcmp(cmd,"gogready")){atomic_store(&gog_ready_flag,(int)appid);printf("{\"cmd\":\"gogready\"}\n");}
  else if(!strcmp(cmd,"gogreg"))gog_reg(a);
  else if(!strcmp(cmd,"goginfo"))gog_info(appid);
  else if(!strcmp(cmd,"logout")){network_logout(net);wait_idle();printf("{\"cmd\":\"logout\"}\n");}
  else if(!strcmp(cmd,"stop"))stop();
  else if(!strcmp(cmd,"crash")){fflush(stdout);_exit(0);}
  else if(!strcmp(cmd,"sleep"))usleep((useconds_t)appid*1000u);
  else if(!strcmp(cmd,"install")){rc=download_enqueue_install(dm,appid,(uint32_t)strtoul(b,NULL,10),"Gra_testowa ąę");printf("{\"cmd\":\"install\",\"rc\":%d,\"errno\":%d}\n",rc,rc?errno:0);}
  else if(!strcmp(cmd,"installn")){char name[200]={0};size_t n=0;for(const char *h=c?c:"";h[0]&&h[1]&&n+1<sizeof(name);h+=2){unsigned v;sscanf(h,"%2x",&v);name[n++]=(char)v;}
   rc=download_enqueue_install(dm,appid,(uint32_t)strtoul(b,NULL,10),name);printf("{\"cmd\":\"installn\",\"rc\":%d,\"errno\":%d}\n",rc,rc?errno:0);}
  else if(!strcmp(cmd,"cpu")){struct rusage u;getrusage(RUSAGE_SELF,&u);
   printf("{\"cmd\":\"cpu\",\"ms\":%lld}\n",(long long)u.ru_utime.tv_sec*1000+u.ru_utime.tv_usec/1000+(long long)u.ru_stime.tv_sec*1000+u.ru_stime.tv_usec/1000);}
  else if(!strcmp(cmd,"update")){rc=download_enqueue_update(dm,appid);printf("{\"cmd\":\"update\",\"rc\":%d,\"errno\":%d}\n",rc,rc?errno:0);}
  else if(!strcmp(cmd,"verify")){rc=download_enqueue_verify(dm,appid);printf("{\"cmd\":\"verify\",\"rc\":%d,\"errno\":%d}\n",rc,rc?errno:0);}
  else if(!strcmp(cmd,"uninstalln")){rc=download_enqueue_named(dm,appid,DL_OP_UNINSTALL,0,0,"Named game");printf("{\"cmd\":\"uninstalln\",\"rc\":%d,\"errno\":%d}\n",rc,rc?errno:0);}   /* with a title */
  else if(!strcmp(cmd,"uninstall")){rc=download_enqueue_uninstall(dm,appid);printf("{\"cmd\":\"uninstall\",\"rc\":%d,\"errno\":%d}\n",rc,rc?errno:0);}
  else if(!strcmp(cmd,"move")){rc=download_enqueue_move(dm,appid,(uint32_t)strtoul(b,NULL,10));printf("{\"cmd\":\"move\",\"rc\":%d,\"errno\":%d}\n",rc,rc?errno:0);}
  else if(!strcmp(cmd,"pause")){rc=download_pause(dm,appid);printf("{\"cmd\":\"pause\",\"rc\":%d,\"errno\":%d}\n",rc,rc?errno:0);}
  else if(!strcmp(cmd,"resume")){rc=download_resume(dm,appid);printf("{\"cmd\":\"resume\",\"rc\":%d,\"errno\":%d}\n",rc,rc?errno:0);}
  else if(!strcmp(cmd,"cancel")){rc=download_cancel(dm,appid);printf("{\"cmd\":\"cancel\",\"rc\":%d,\"errno\":%d}\n",rc,rc?errno:0);}
  else if(!strcmp(cmd,"up")){rc=download_move_up(dm,appid);printf("{\"cmd\":\"up\",\"rc\":%d,\"errno\":%d}\n",rc,rc?errno:0);}
  else if(!strcmp(cmd,"clear")){rc=download_clear_finished(dm);printf("{\"cmd\":\"clear\",\"rc\":%d}\n",rc);}
  else if(!strcmp(cmd,"check")){rc=download_check_updates(dm,appid);printf("{\"cmd\":\"check\",\"rc\":%d,\"errno\":%d}\n",rc,rc?errno:0);}
  else if(!strcmp(cmd,"seedinstall"))seed_install(appid,(uint32_t)strtoul(b,NULL,10),strtoull(c,NULL,10));
  else if(!strcmp(cmd,"updates"))updates_view();
  else if(!strcmp(cmd,"waitcheck")){GameUpdates u;for(unsigned i=0;i<20000;++i){download_updates_status(dm,&u);if(!u.checking)break;usleep(1000);}updates_view();}
  else if(!strcmp(cmd,"stopcheck")){rc=download_updates_cancel(dm);printf("{\"cmd\":\"stopcheck\",\"rc\":%d}\n",rc);}
  else if(!strcmp(cmd,"selectupdate")){rc=download_updates_select(dm,appid);printf("{\"cmd\":\"selectupdate\",\"rc\":%d}\n",rc);}
  else if(!strcmp(cmd,"queueupdates")){rc=download_updates_enqueue(dm,appid!=0);printf("{\"cmd\":\"queueupdates\",\"rc\":%d}\n",rc);}
  else if(!strcmp(cmd,"cdntest")){rc=download_cdn_test(dm,appid);printf("{\"cmd\":\"cdntest\",\"rc\":%d}\n",rc);}
  else if(!strcmp(cmd,"cdnwait")){CdnView v;for(unsigned i=0;i<20000;++i){download_cdn_status(dm,appid,&v);if(!v.testing)break;usleep(1000);}cdn_view(appid);}
  else if(!strcmp(cmd,"cdnview"))cdn_view(appid);
  else if(!strcmp(cmd,"chmod")){char p[1200];snprintf(p,sizeof(p),"%s/%s",work,b?b:"");rc=chmod(p,(mode_t)strtoul(a,NULL,8));printf("{\"cmd\":\"chmod\",\"rc\":%d}\n",rc);}   /* a drive turns writable again */
  else if(!strcmp(cmd,"statemode")){rc=chmod(state_dir,(mode_t)strtoul(a,NULL,8));printf("{\"cmd\":\"statemode\",\"rc\":%d}\n",rc);}   /* F6: failing state writes */
  else if(!strcmp(cmd,"cdnpick")){rc=download_cdn_select(dm,appid,(unsigned)strtoul(b,NULL,10));printf("{\"cmd\":\"cdnpick\",\"rc\":%d}\n",rc);}
  else if(!strcmp(cmd,"size")){rc=download_query_size(dm,appid);printf("{\"cmd\":\"size\",\"rc\":%d}\n",rc);}
  else if(!strcmp(cmd,"wait"))wait_state(appid,(unsigned)strtoul(b,NULL,10),(unsigned)strtoul(c,NULL,10));
  else if(!strcmp(cmd,"bytes"))wait_bytes(appid,strtoull(b,NULL,10),(unsigned)strtoul(c,NULL,10));
  else if(!strcmp(cmd,"phase"))wait_phase(appid,(unsigned)strtoul(b,NULL,10),(unsigned)strtoul(c,NULL,10));
  else if(!strcmp(cmd,"stoptime"))stop_time(appid,(unsigned)strtoul(b,NULL,10),(unsigned)strtoul(c,NULL,10));
  else if(!strcmp(cmd,"app"))app_state(appid);
  else if(!strcmp(cmd,"status"))status();
  else if(!strcmp(cmd,"targets"))targets();
  else if(!strcmp(cmd,"calls"))print_calls();
  else if(!strcmp(cmd,"refresh")){download_storage_refresh(dm);printf("{\"cmd\":\"refresh\"}\n");}
  else if(!strcmp(cmd,"fault")){install_store_test_fault((int)appid,(unsigned)strtoul(b,NULL,10),atoi(c));printf("{\"cmd\":\"fault\"}\n");}
  else if(!strcmp(cmd,"config")){setenv("DM_FAKE_CONFIG",a,1);printf("{\"cmd\":\"config\"}\n");}
  else if(!strcmp(cmd,"cloud")){rc=download_cloud_sync(dm,appid,atoi(b));printf("{\"cmd\":\"cloud\",\"rc\":%d,\"errno\":%d}\n",rc,rc<0?errno:0);}
  else if(!strcmp(cmd,"cloudwait"))cloud_wait((int)appid,(unsigned)strtoul(b,NULL,10));
  else if(!strcmp(cmd,"resolve")){rc=download_cloud_resolve(dm,(int)appid,atoi(b));printf("{\"cmd\":\"resolve\",\"rc\":%d,\"errno\":%d}\n",rc,rc?errno:0);}
  else if(!strcmp(cmd,"dismiss")){download_cloud_dismiss(dm);printf("{\"cmd\":\"dismiss\"}\n");}
  else if(!strcmp(cmd,"pendadd")){rc=download_cloud_pending_add(dm,appid,"");printf("{\"cmd\":\"pendadd\",\"rc\":%d}\n",rc);}
  else if(!strcmp(cmd,"pending")){uint32_t ids[DOWNLOAD_CLOUD_PENDING_MAX];unsigned n=download_cloud_pending(dm,ids,DOWNLOAD_CLOUD_PENDING_MAX);
   printf("{\"cmd\":\"pending\",\"appids\":[");for(unsigned k=0;k<n;++k)printf("%s%u",k?",":"",ids[k]);printf("]}\n");}
  else if(!strcmp(cmd,"http"))http(a);
  else if(!strcmp(cmd,"access")){
   uint32_t owner=0;int family=0;atomic_int cancel=0;
   rc=download_steam_access(dm,appid,UINT64_C(76561198000000001),&owner,&family,&cancel);
   printf("{\"cmd\":\"access\",\"live\":%d,\"rc\":%d,\"family\":%d,\"copy\":%d}\n",network_owns_app_live(net,appid),rc,family,owner!=0);
  }
  else if(!strcmp(cmd,"appinfo"))appinfo(appid);
  else if(!strcmp(cmd,"installed")){uint32_t ids[8];unsigned n=download_installed(dm,ids,8);printf("{\"cmd\":\"installed\",\"appids\":[");
   for(unsigned k=0;k<n;++k)printf("%s%u",k?",":"",ids[k]);printf("]}\n");}
  else if(!strcmp(cmd,"table")){static uint32_t rev;static InstallScanEntry t[16];unsigned n=0;rc=download_install_table(dm,&rev,t,16,&n);
   printf("{\"cmd\":\"table\",\"rc\":%d,\"revision\":%u,\"entries\":[",rc,rev);
   for(unsigned k=0;k<n;++k)printf("%s[%u,%u,%u,%d]",k?",":"",t[k].appid,t[k].target_id,t[k].state,t[k].record);printf("]}\n");}
  else if(!strcmp(cmd,"lang")){rc=download_set_language(dm,strcmp(a,"-")?a:NULL);printf("{\"cmd\":\"lang\",\"rc\":%d,\"language\":\"%s\"}\n",rc,download_language(dm));}
  else if(!strcmp(cmd,"dlc")){uint32_t ids[4];unsigned n=0;atomic_int cancel;atomic_init(&cancel,0);rc=download_app_dlc(dm,appid,ids,4,&n,&cancel);
   printf("{\"cmd\":\"dlc\",\"rc\":%d,\"dlc\":[",rc);for(unsigned k=0;k<n;++k)printf("%s%u",k?",":"",ids[k]);printf("]}\n");}
  else if(!strcmp(cmd,"parsedlc")){FILE *f=fopen(a,"rb");static unsigned char text[200000];size_t n=f?fread(text,1,sizeof(text),f):0;if(f)fclose(f);
   uint32_t ids[8];unsigned count=0;rc=download_parse_dlc_list(text,n,ids,8,&count);printf("{\"cmd\":\"parsedlc\",\"rc\":%d,\"dlc\":[",rc);
   for(unsigned k=0;k<count;++k)printf("%s%u",k?",":"",ids[k]);printf("]}\n");}
  else if(!strcmp(cmd,"parselang")){FILE *f=fopen(a,"rb");static unsigned char text[200000];size_t n=f?fread(text,1,sizeof(text),f):0;if(f)fclose(f);
   uint32_t m=7;rc=download_parse_languages(text,n,&m);printf("{\"cmd\":\"parselang\",\"rc\":%d,\"languages\":",rc);lang_names(m);printf("}\n");}
  else if(!strcmp(cmd,"applang")){uint32_t m=7;atomic_int cancel;atomic_init(&cancel,0);rc=download_app_languages(dm,appid,&m,&cancel);
   printf("{\"cmd\":\"applang\",\"rc\":%d,\"languages\":",rc);lang_names(m);printf("}\n");}
  else if(!strcmp(cmd,"gamelang")){rc=download_game_language_changed(dm,appid);printf("{\"cmd\":\"gamelang\",\"rc\":%d}\n",rc);}
  else if(!strcmp(cmd,"effective")){printf("{\"cmd\":\"effective\",\"language\":\"%s\"}\n",download_game_language(dm,appid,NULL));}
  else if(!strcmp(cmd,"branches")||!strcmp(cmd,"preview")||!strcmp(cmd,"choose")){
   SteamBranchView v;download_branch_status(dm,&v);
   if(!strcmp(cmd,"branches"))rc=download_query_branches(dm,appid);
   else if(!strcmp(cmd,"preview"))rc=download_preview_branch(dm,appid,(unsigned)atoi(b));
   else rc=download_set_branch(dm,appid,v.token+(b?atoi(b):0));
   for(unsigned k=0;k<2000;++k){download_branch_status(dm,&v);
    if(v.state!=BRANCH_LOADING&&v.state!=BRANCH_ESTIMATING&&v.state!=BRANCH_SAVING)break;usleep(10000);}
   printf("{\"cmd\":\"%s\",\"rc\":%d,\"current\":\"%s\",\"count\":%u,\"missing\":%d,\"state\":%u,\"known\":%d,\"bytes\":%llu}\n",
    cmd,rc,v.current,v.list.count,v.missing,v.state,v.known,(unsigned long long)v.download);
  }
  else if(!strcmp(cmd,"dlcquery")){rc=download_query_dlc(dm,appid);printf("{\"cmd\":\"dlcquery\",\"rc\":%d,\"errno\":%d}\n",rc,rc<0?errno:0);}
  else if(!strcmp(cmd,"dlcwait"))dlc_wait(appid,b?(unsigned)strtoul(b,NULL,10):10000u);
  else if(!strcmp(cmd,"dlcset")){rc=download_set_dlc(dm,appid,b?(uint32_t)strtoul(b,NULL,10):0,c?atoi(c):0);printf("{\"cmd\":\"dlcset\",\"rc\":%d,\"errno\":%d}\n",rc,rc?errno:0);}
  else if(!strcmp(cmd,"steampath")){rc=download_set_steam_path(dm,appid,b?atoi(b):0);printf("{\"cmd\":\"steampath\",\"rc\":%d,\"errno\":%d}\n",rc,rc?errno:0);}
  else if(!strcmp(cmd,"slowread")){install_store_test_read_delay(appid);printf("{\"cmd\":\"slowread\"}\n");}
  else if(!strcmp(cmd,"hashed")){printf("{\"cmd\":\"hashed\",\"chunks\":%d,\"runs\":%d,\"checkpoints\":%d}\n",atomic_load(&hashed_chunks),atomic_load(&hash_runs),atomic_load(&checkpoints));}
  else if(!strcmp(cmd,"end")){if(dm)stop();MemoryStats m;memory_stats(&m);printf("{\"cmd\":\"end\",\"memory_current\":%llu,\"diag_bad\":%d,\"save_failures\":%d,\"hashed\":%d,\"peak\":%llu}\n",(unsigned long long)m.current,atomic_load(&diag_bad),atomic_load(&save_failures),atomic_load(&hashed_chunks),(unsigned long long)m.peak);}
  else{fprintf(stderr,"unknown command %s\n",cmd);return 2;}
 }
 return 0;
}
