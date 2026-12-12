#include "network_client.h"
#include "network_config.h"
#include "net_platform.h"
#include "pairing_store.h"
#include "renderer.h"
#include "diagnostics.h"
#include "app_shell.h"
#include "memory_budget.h"
#include "performance.h"
#include <mbedtls/sha256.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
void diag_emit(diag_event event,int result,int error) {(void)event;(void)result;(void)error;}
static int request(NetworkClient *c,int mode,NetworkStatus *s)
{
 if(network_start(c,mode)) return -1;
 uint64_t start=np_milliseconds();
 do {usleep(1000);network_status(c,s);}while(s->busy && np_milliseconds()-start<7000);
 return s->busy || s->phase!=NET_READY ? -1:0;
}
static int ready(NetworkClient *c,NetworkStatus *s)
{
 if(request(c,8,s)) return -1;
 for(unsigned i=0;i<50 && s->auth_state==2;++i) {usleep(20000);if(request(c,9,s)) return -1;}
 return s->auth_present && s->auth_state==1 && s->qr.size>=21 ? 0:-1;
}
static int frame(const char *path,const NetworkStatus *s,uint64_t now)
{
 uint32_t *pixels=malloc((size_t)UI_WIDTH*UI_HEIGHT*4);if(!pixels) return -1;
 Navigation nav={.connected=1,.armed=1,.view=NAV_LOGIN};
 int missing=ui_draw_login(pixels,&nav,s,now,"fixture-qr");FILE *file=fopen(path,"wb");if(!file) {free(pixels);return -1;}
 fprintf(file,"P6\n%d %d\n255\n",UI_WIDTH,UI_HEIGHT);
 for(size_t i=0;i<(size_t)UI_WIDTH*UI_HEIGHT;++i) {unsigned char rgb[3]={pixels[i]&255,(pixels[i]>>8)&255,(pixels[i]>>16)&255};fwrite(rgb,1,3,file);}
 fclose(file);free(pixels);return missing ? -1:0;
}
static int scheduled(NetworkClient *c,NetworkStatus *s,int expected)
{
 uint64_t end=np_milliseconds()+7000;
 do {network_login_tick(c);network_status(c,s);
  if(!s->busy && s->auth_state==expected && !s->auth_cancel_pending) return 0;
  usleep(1000);
 }while(np_milliseconds()<end);
 return -1;
}
static int catalog_wait(NetworkClient *c,NetworkStatus *s)
{
 uint64_t end=np_milliseconds()+9000;
 do{network_login_tick(c);network_status(c,s);usleep(1000);}while((s->busy||s->refresh_state==REFRESH_LOADING)&&np_milliseconds()<end);
 return s->busy||s->refresh_state==REFRESH_LOADING?-1:0;
}
static void ui_tick(NetworkClient *c,AppShell *shell,Navigation *nav,unsigned buttons,NetworkStatus *s)
{
 network_status(c,s);nav_library_rows(nav,s->catalog&&s->licenses_state==2?s->licenses_count:0);
 Navigation before=*nav;InputSample in={buttons,128,128,1};nav_update(nav,&in,np_milliseconds());
 AppActions a=app_shell_update(shell,nav,&before,s);
 if(a.hide_login)network_login_hide(c);
 if(a.hide_library)network_licenses_hide(c);
 if(a.cancel_network)network_cancel(c);
 if(a.page_delta)network_licenses_page(c,a.page_delta);
 if(a.filter)network_catalog_filter(c);
 if(a.sort_mode){int row=network_catalog_sort(c,a.sort_mode,a.sort_appid);if(row>=0){network_status(c,s);nav_library_rows(nav,s->licenses_count);nav->exit_choice=s->licenses_count?4+(unsigned)row:14;}}
 if(a.query_set&&network_catalog_query(c,a.query)==0){network_status(c,s);nav_library_rows(nav,s->licenses_count);nav->exit_choice=s->licenses_count?4:13;}
 if(a.logout)(void)network_logout(c);
 if(a.network_mode>=0)(void)network_start(c,a.network_mode);
 network_login_tick(c);network_status(c,s);usleep(1000);
}
static int image_wait(NetworkClient *c,const NetworkStatus *account,uint32_t id,CoverView *v,int state)
{
 uint64_t end=np_milliseconds()+4000;
 do{network_cover_update(c,account,id);network_cover_view(c,v);if(v->appid==id&&v->state==state)return 0;usleep(1000);}while(np_milliseconds()<end);
 return -1;
}
int main(int argc,char **argv)
{
 if((argc!=4 && argc!=5) || np_init()) return 2;
 unsigned char hash[32];char binding[65],identity[sizeof(PS5PCGL_SERVICE_CA)+200];
 snprintf(identity,sizeof(identity),"%s:%u:%s\n%s",PS5PCGL_SERVICE_HOST,(unsigned)PS5PCGL_SERVICE_PORT,PS5PCGL_TLS_NAME,PS5PCGL_SERVICE_CA);
 if(mbedtls_sha256((const unsigned char *)identity,strlen(identity),hash,0)) return 3;
 for(unsigned i=0;i<32;++i) snprintf(binding+2*i,3,"%02x",hash[i]);
 const char token[]="abababababababababababababababababababababababababababababababab";
 if(pairing_save(argv[1],binding,token)) return 4;
 NetworkClient *c=network_create_with_store(argv[1]);if(!c) return 5;NetworkStatus s;
 if(argc==5&&!strncmp(argv[4],"shell",5)){
  int empty=!strcmp(argv[4],"shell-empty"),failed=!strcmp(argv[4],"shell-error");
  network_catalog_default_filter(c,0);
  Navigation nav;nav_init(&nav);nav.selected=2;AppShell shell;app_shell_init(&shell);shell.startup_checked=1;
  ui_tick(c,&shell,&nav,0,&s);ui_tick(c,&shell,&nav,NAV_ACCEPT,&s);
  uint64_t end=np_milliseconds()+7000;
  do{ui_tick(c,&shell,&nav,0,&s);}while((s.busy||!s.auth_present)&&np_milliseconds()<end);
  if(nav.view!=NAV_LOGIN||s.busy||s.auth_state!=0)return 150;
  ui_tick(c,&shell,&nav,NAV_ACCEPT,&s);end=np_milliseconds()+7000;
  do{ui_tick(c,&shell,&nav,0,&s);}while((s.busy||s.auth_state!=1)&&np_milliseconds()<end);
  if(nav.view!=NAV_LOGIN||s.auth_state!=1||!shell.qr_pending||s.qr.size<21||frame(argv[2],&s,(uint64_t)time(NULL))||frame(argv[3],&s,s.auth_expires_at))return 151;
  printf("{\"waiting\":%d,\"qr_size\":%u}\n",s.auth_state,s.qr.size);fflush(stdout);if(getchar()==EOF)return 152;
  end=np_milliseconds()+7000;
  do{ui_tick(c,&shell,&nav,0,&s);}while((nav.view!=NAV_LICENSES||s.licenses_state==0)&&np_milliseconds()<end);
  /* Authentication may publish ready before its worker clears busy. The shell
   * defers the first catalog request until the next tick; wait for that stage
   * while the driver still withholds ownershipCached. */
  if(nav.view!=NAV_LICENSES||s.auth_state!=3||s.qr.size||strcmp(s.auth_steam_id,"76561198000000001"))return 153;
  if(ui_library_state(&s)!=LIBRARY_LOADING||s.licenses_count)return 158;
  puts("{\"phase\":\"ownership_loading\"}");fflush(stdout);if(getchar()==EOF)return 154;
  end=np_milliseconds()+7000;
  do{ui_tick(c,&shell,&nav,0,&s);}while((s.busy||s.licenses_state==1||s.refresh_state==REFRESH_LOADING)&&np_milliseconds()<end);
  ui_tick(c,&shell,&nav,0,&s);
  if(failed){
   if(s.licenses_state!=3||ui_library_state(&s)!=LIBRARY_FAILED||s.licenses_count)return 159;
   for(unsigned i=0;i<20;++i)ui_tick(c,&shell,&nav,0,&s);
   if(s.licenses_state!=3||s.busy)return 160;
   puts("{\"phase\":\"library_failed\"}");fflush(stdout);if(getchar()==EOF)return 161;
   nav.exit_choice=0;ui_tick(c,&shell,&nav,NAV_ACCEPT,&s);end=np_milliseconds()+7000;
   do{ui_tick(c,&shell,&nav,0,&s);}while((s.busy||s.licenses_state==1||s.refresh_state==REFRESH_LOADING)&&np_milliseconds()<end);
   ui_tick(c,&shell,&nav,0,&s);
  }
  if(empty){if(s.licenses_state!=2||s.licenses_total||s.catalog_matches||s.licenses_count||ui_library_state(&s)!=LIBRARY_EMPTY||nav.exit_choice!=0)return 162;}
  else{
   if(s.licenses_state!=2||s.licenses_total!=70||s.licenses_fetched!=70||strcmp(s.catalog_apps[0].name,"Gra 1")||s.catalog_apps[1].appid!=3||s.catalog_apps[1].has_playtime||nav.exit_choice!=4||s.catalog_filter!=0||s.catalog_matches!=35||ui_library_state(&s)!=LIBRARY_READY)return 155;
   nav.exit_choice=1;ui_tick(c,&shell,&nav,NAV_ACCEPT,&s);if(s.licenses_page!=1||s.catalog_apps[0].appid!=17)return 163;
   ui_tick(c,&shell,&nav,0,&s);nav.exit_choice=2;ui_tick(c,&shell,&nav,NAV_ACCEPT,&s);if(s.licenses_page||s.catalog_apps[0].appid!=1)return 164;
   ui_tick(c,&shell,&nav,0,&s);nav.exit_choice=3;ui_tick(c,&shell,&nav,NAV_ACCEPT,&s);if(s.catalog_filter!=1||s.catalog_apps[0].appid!=2||s.catalog_apps[0].playtime_minutes!=125)return 165;
   ui_tick(c,&shell,&nav,0,&s);nav.exit_choice=0;ui_tick(c,&shell,&nav,NAV_ACCEPT,&s);end=np_milliseconds()+7000;
   do{ui_tick(c,&shell,&nav,0,&s);}while((s.busy||s.licenses_state==1||s.refresh_state==REFRESH_LOADING)&&np_milliseconds()<end);
   ui_tick(c,&shell,&nav,0,&s);if(s.licenses_state!=2||s.catalog_filter!=0||s.licenses_page||s.catalog_apps[0].appid!=1)return 166;
  }
  ui_tick(c,&shell,&nav,NAV_BACK,&s);if(nav.view!=NAV_LOGIN)return 156;
  for(unsigned i=0;i<20;++i){ui_tick(c,&shell,&nav,0,&s);if(nav.view!=NAV_LOGIN)return 157;}
  network_destroy(c);
  puts(empty?"{\"loading_not_empty\":true,\"empty_after_complete\":true,\"no_phantom_rows\":true}":failed?"{\"loading_not_empty\":true,\"failure_not_empty\":true,\"explicit_retry_recovers\":true}":"{\"automatic_library\":true,\"matching_account\":true,\"private_catalog\":true,\"back_does_not_reopen\":true}");return 0;
 }
 if(argc==5 && !strcmp(argv[4],"faults")) {
  if(ready(c,&s)) return 31;
  usleep(1100000);network_login_tick(c);network_status(c,&s);
  if(s.auth_state!=6||s.qr.size||scheduled(c,&s,6)) return 32;
  if(ready(c,&s)) return 33;
  puts("{\"phase\":\"waiting_offline\"}");fflush(stdout);if(getchar()==EOF) return 34;
  if(network_start(c,9)) return 36;
  uint64_t end=np_milliseconds()+900;
  do {network_login_tick(c);network_status(c,&s);usleep(1000);}while((s.busy||s.auth_state!=9)&&np_milliseconds()<end);
  if(s.auth_state!=9||s.auth_retries!=3||s.qr.size) return 35;
  network_destroy(c);puts("{\"local_expiry\":true,\"bounded_retries\":true}");return 0;
 }
 if(ready(c,&s) || frame(argv[2],&s,(uint64_t)time(NULL)) || frame(argv[3],&s,s.auth_expires_at)) return 6;
 printf("{\"waiting\":%d,\"qr_size\":%u}\n",s.auth_state,s.qr.size);fflush(stdout);
 if(getchar()==EOF) return 7;
 if(argc==5 && (!strcmp(argv[4],"reconnect")||!strcmp(argv[4],"watch-offline")||!strcmp(argv[4],"watch-rate"))) {
  if(request(c,9,&s)||s.auth_state!=3)return 110;
  puts("{\"phase\":\"watch_ready\"}");fflush(stdout);if(getchar()==EOF)return 111;
  if(!strcmp(argv[4],"watch-rate")){
   if(request(c,11,&s)||s.auth_state!=9||s.auth_error!=2||!s.auth_cooldown_until)return 112;
   if(network_start(c,16)!=1||network_start(c,8)!=1)return 113;
   unsigned revision=s.revision;uint64_t end=np_milliseconds()+300;
   do{network_login_tick(c);usleep(1000);}while(np_milliseconds()<end);
   network_status(c,&s);if(s.busy||s.revision!=revision)return 114;
   network_destroy(c);puts("{\"session_rate_limit\":true,\"cooldown_enforced\":true,\"no_loop\":true}");return 0;
  }
  if(!strcmp(argv[4],"watch-offline")){
   if(request(c,11,&s)==0)return 115;
   uint64_t end=np_milliseconds()+1200;
   do{network_login_tick(c);network_status(c,&s);usleep(1000);}while((s.busy||s.auth_state!=9)&&np_milliseconds()<end);
   if(s.auth_state!=9||s.auth_retries!=3||s.qr.size||s.auth_steam_id[0])return 116;
   unsigned revision=s.revision;end=np_milliseconds()+300;
   do{network_login_tick(c);usleep(1000);}while(np_milliseconds()<end);
   network_status(c,&s);if(s.busy||s.revision!=revision)return 117;
   network_destroy(c);puts("{\"session_watch_offline\":true,\"bounded_retries\":true,\"no_loop\":true}");return 0;
  }
  if(request(c,11,&s)||s.auth_state!=7||strcmp(s.auth_steam_id,"76561198000000001")||s.qr.size||frame(argv[2],&s,0))return 118;
  if(request(c,17,&s)||s.auth_state!=5||s.qr.size)return 124;
  puts("{\"phase\":\"watch_paused\"}");fflush(stdout);if(getchar()==EOF)return 119;
  if(request(c,16,&s)||scheduled(c,&s,3)||strcmp(s.auth_steam_id,"76561198000000001")||s.qr.size)return 120;
  puts("{\"phase\":\"watch_recovered\"}");fflush(stdout);if(getchar()==EOF)return 121;
  if(scheduled(c,&s,8)||s.auth_steam_id[0]||s.qr.size||frame(argv[3],&s,0))return 122;
  if(ready(c,&s))return 123;
  network_destroy(c);puts("{\"automatic_recovery\":true,\"pause_resume\":true,\"no_reconnect_QR\":true,\"relogin_after_invalid\":true}");return 0;
 }
 if(argc==5 && !strcmp(argv[4],"session")) {
  if(request(c,9,&s)||s.auth_state!=2||s.qr.size||s.auth_steam_id[0]) return 40;
  puts("{\"phase\":\"cm_connecting\"}");fflush(stdout);if(getchar()==EOF) return 41;
  if(request(c,9,&s)||s.auth_state!=3||s.qr.size||strcmp(s.auth_steam_id,"76561198000000001")) return 42;
  network_destroy(c);c=network_create_with_store(argv[1]);if(!c) return 43;
  if(request(c,11,&s)||s.auth_state!=3||strcmp(s.auth_steam_id,"76561198000000001")||s.qr.size) return 44;
  puts("{\"phase\":\"session_restored\"}");fflush(stdout);if(getchar()==EOF) return 45;
  if(request(c,11,&s)||s.auth_state!=8||s.auth_steam_id[0]||s.qr.size) return 46;
  network_destroy(c);puts("{\"cm_identity\":true,\"client_restart\":true,\"invalidated\":true}");return 0;
 }
 if(request(c,9,&s)||s.auth_state!=3||s.qr.size||strcmp(s.auth_steam_id,"76561198000000001")) return 8;
 if(argc==5&&!strcmp(argv[4],"large")){
  #define LARGE_CHECK(test,stage) do{if(!(test)){fprintf(stderr,"large stage %d failed\n",stage);return stage;}}while(0)
  uint64_t download_begin=perf_clock_us();LARGE_CHECK(!network_start(c,14),10);puts("{\"phase\":\"ownership_loading\"}");fflush(stdout);LARGE_CHECK(getchar()!=EOF,11);
  uint64_t end=np_milliseconds()+90000;
  do{network_login_tick(c);network_status(c,&s);usleep(1000);}while((s.busy||s.refresh_state==REFRESH_LOADING)&&np_milliseconds()<end);
  if(s.licenses_state!=2||s.metadata_error)fprintf(stderr,"large state=%d total=%u failure=%d metadata=%d refresh=%d\n",s.licenses_state,s.licenses_total,s.licenses_failure,s.metadata_error,s.refresh_state);
  LARGE_CHECK(s.licenses_state==2&&s.licenses_total==20000&&!s.metadata_error&&s.catalog_matches==20000,12);
  uint64_t download_us=perf_clock_us()-download_begin;
  for(unsigned page=0;page<2500;++page){network_status(c,&s);LARGE_CHECK(s.licenses_page==page&&s.licenses_count==8&&s.catalog_apps[0].appid==page*8+1,13);network_licenses_page(c,1);}
  for(int mode=1;mode<5;++mode){int row=network_catalog_sort(c,mode,12345);network_status(c,&s);LARGE_CHECK(row>=0&&s.catalog_apps[row].appid==12345,14);}
  LARGE_CHECK(!network_catalog_query(c,"gra 19999"),15);network_status(c,&s);LARGE_CHECK(s.catalog_matches==1&&s.catalog_apps[0].appid==19999,16);LARGE_CHECK(!network_catalog_query(c,""),17);
  puts("{\"phase\":\"large_ready\"}");fflush(stdout);LARGE_CHECK(getchar()!=EOF,18);
  MemoryStats stats;memory_stats(&stats);void *pressure=memory_alloc(APP_MEMORY_LIMIT-(size_t)stats.current-1024*1024);LARGE_CHECK(pressure!=NULL,19);
  LARGE_CHECK(!network_start(c,14),20);end=np_milliseconds()+9000;do{network_login_tick(c);network_status(c,&s);usleep(1000);}while((s.busy||s.refresh_state==REFRESH_LOADING)&&np_milliseconds()<end);
  LARGE_CHECK(s.licenses_state==2&&s.refresh_state==REFRESH_FAILED&&s.licenses_failure==LIBERR_MEMORY&&s.licenses_total==20000&&s.licenses_count==8,21);memory_free(pressure);
  memory_stats(&stats);pressure=memory_alloc(APP_MEMORY_LIMIT-(size_t)stats.current-128);LARGE_CHECK(pressure!=NULL,28);
  LARGE_CHECK(!network_start(c,14),29);end=np_milliseconds()+9000;do{network_login_tick(c);network_status(c,&s);usleep(1000);}while((s.busy||s.refresh_state==REFRESH_LOADING)&&np_milliseconds()<end);
  LARGE_CHECK(s.licenses_state==2&&s.refresh_state==REFRESH_FAILED&&s.licenses_failure==LIBERR_MEMORY&&s.licenses_total==20000,30);memory_free(pressure);
  puts("{\"phase\":\"large_pressure_done\"}");fflush(stdout);LARGE_CHECK(getchar()!=EOF,22);
  NetworkClient *images=network_create_with_store(argv[1]);CoverView *v=memory_calloc(1,sizeof(*v));uint32_t *pixels=memory_alloc((size_t)UI_WIDTH*UI_HEIGHT*4);LARGE_CHECK(images&&v&&pixels,23);
  Navigation nav;nav_init(&nav);nav.connected=nav.armed=1;nav_open(&nav,NAV_LICENSES);nav.exit_choice=4;AppShell shell;app_shell_init(&shell);shell.startup_checked=1;
  PerfHistogram image_frame={0};
  for(unsigned id=10;id<34;++id){end=np_milliseconds()+4000;unsigned turns=0;
   do{uint64_t begin=perf_clock_us();network_cover_update(images,&s,id);network_cover_view(images,v);ui_tick(c,&shell,&nav,0,&s);ui_tick(c,&shell,&nav,(turns++%2)?NAV_UP:NAV_DOWN,&s);
    LARGE_CHECK(ui_draw_library_cover(pixels,&nav,&s,v,"abcdef123456")==0,24);perf_observe(&image_frame,perf_clock_us()-begin);
   }while((v->appid!=id||v->state!=COVER_READY)&&np_milliseconds()<end);
   LARGE_CHECK(v->appid==id&&v->state==COVER_READY,25);
  }
  unsigned entries,bytes;network_cover_stats(images,&entries,&bytes);LARGE_CHECK(entries==12&&bytes<=12*COVER_PIXELS*4&&nav.moves>20&&perf_p95(&image_frame)<=100000&&perf_max(&image_frame)<=250000,26);
  unsigned moves=nav.moves;network_destroy(images);memory_free(v);memory_free(pixels);network_destroy(c);memory_stats(&stats);LARGE_CHECK(!stats.current&&stats.peak<=APP_MEMORY_LIMIT,27);
  printf("{\"large_catalog\":true,\"memory_failure_preserves\":true,\"responsive_during_images\":true,\"apps\":20000,\"cover_entries\":%u,\"cover_bytes\":%u,\"managed_peak\":%llu,\"managed_end\":%llu,\"moves\":%u,\"download_us\":%llu,\"image_frame_p95_us\":%u,\"image_frame_max_us\":%u}\n",entries,bytes,(unsigned long long)stats.peak,(unsigned long long)stats.current,moves,(unsigned long long)download_us,perf_p95(&image_frame),perf_max(&image_frame));return 0;
  #undef LARGE_CHECK
 }
 if(argc==5&&!strcmp(argv[4],"cache")){
  network_catalog_default_filter(c,0);network_catalog_default_sort(c,SORT_NAME_ASC);
  if(network_start(c,14))return 10;puts("{\"phase\":\"ownership_loading\"}");fflush(stdout);if(getchar()==EOF)return 11;
  if(catalog_wait(c,&s)||s.licenses_state!=2||s.licenses_total!=70||s.metadata_error||!s.metadata_updated_at)return 12;
  uint64_t updated=s.metadata_updated_at;
  puts("{\"phase\":\"cache_saved\"}");fflush(stdout);if(getchar()==EOF)return 13;
  network_destroy(c);c=network_create_with_store(argv[1]);network_catalog_default_filter(c,0);network_catalog_default_sort(c,SORT_NAME_ASC);
  if(!c||request(c,11,&s)||s.auth_state!=3||!s.metadata_from_disk||s.licenses_state!=2||s.licenses_total!=70||s.metadata_updated_at!=updated)return 14;
  network_login_hide(c);Navigation n;nav_init(&n);n.connected=n.armed=1;AppShell shell;app_shell_init(&shell);shell.startup_checked=1;
  ui_tick(c,&shell,&n,0,&s);ui_tick(c,&shell,&n,NAV_ACCEPT,&s);ui_tick(c,&shell,&n,0,&s);n.exit_choice=4;ui_tick(c,&shell,&n,NAV_ACCEPT,&s);
  if(n.view!=NAV_GAME||shell.detail.source!=DETAIL_SOURCE_CACHED_PACKAGES||shell.detail.synchronized_at!=updated)return 15;
  ui_tick(c,&shell,&n,0,&s);ui_tick(c,&shell,&n,NAV_BACK,&s);
  puts("{\"phase\":\"cache_restored\"}");fflush(stdout);if(getchar()==EOF)return 16;
  if(network_start(c,14)||catalog_wait(c,&s)||s.refresh_state!=REFRESH_FAILED||s.licenses_state!=2||s.licenses_failure!=LIBERR_INCOMPLETE||s.licenses_total!=70||s.metadata_updated_at!=updated||strcmp(s.catalog_apps[0].name,"Gra 1"))return 17;
  puts("{\"phase\":\"partial_failed\"}");fflush(stdout);if(getchar()==EOF)return 18;
  if(network_start(c,14))return 19;uint64_t end=np_milliseconds()+5000;
  do{network_login_tick(c);network_status(c,&s);usleep(1000);}while((s.busy||s.sync_fetched!=32)&&np_milliseconds()<end);
  if(s.refresh_state!=REFRESH_LOADING||s.licenses_state!=2||s.licenses_total!=70||s.metadata_updated_at!=updated)return 20;
  ui_tick(c,&shell,&n,0,&s);ui_tick(c,&shell,&n,NAV_BACK,&s);if(n.view!=NAV_MENU)return 21;
  end=np_milliseconds()+3200;do{network_login_tick(c);network_status(c,&s);usleep(1000);}while(np_milliseconds()<end);
  if(s.busy||s.refresh_state!=REFRESH_CANCELLED||s.licenses_state!=2||s.metadata_updated_at!=updated)return 22;
  puts("{\"phase\":\"cancelled\"}");fflush(stdout);if(getchar()==EOF)return 23;
  if(network_start(c,14)||catalog_wait(c,&s)||s.licenses_state!=2||!s.metadata_error||s.licenses_total!=70||s.refresh_state!=REFRESH_IDLE)return 24;
  puts("{\"phase\":\"write_failed\"}");fflush(stdout);if(getchar()==EOF)return 25;
  network_destroy(c);c=network_create_with_store(argv[1]);network_catalog_default_filter(c,0);
  if(!c||request(c,11,&s)||s.auth_state!=3||s.licenses_count||s.licenses_total||s.metadata_from_disk)return 26;
  puts("{\"phase\":\"foreign_cache_rejected\"}");fflush(stdout);if(getchar()==EOF)return 27;
  if(network_start(c,14)||catalog_wait(c,&s)||s.licenses_state!=2||s.metadata_error||s.licenses_total!=70)return 28;
  puts("{\"phase\":\"logout_ready\"}");fflush(stdout);if(getchar()==EOF)return 29;
  if(network_logout(c))return 30;end=np_milliseconds()+5000;do{network_login_tick(c);network_status(c,&s);usleep(1000);}while(s.busy&&np_milliseconds()<end);
  if(s.logout_state!=LOGOUT_ERROR||s.licenses_count||s.licenses_total||s.catalog_apps[0].name[0])return 31;
  puts("{\"phase\":\"logout_offline\"}");fflush(stdout);if(getchar()==EOF)return 32;
  if(network_logout(c))return 33;end=np_milliseconds()+5000;do{network_login_tick(c);network_status(c,&s);usleep(1000);}while(s.busy&&np_milliseconds()<end);
  if(s.logout_state!=LOGOUT_COMPLETE)return 34;
  network_destroy(c);puts("{\"disk_restore\":true,\"last_good_preserved\":true,\"cancel_preserves\":true,\"owner_isolation\":true,\"IO_warning\":true,\"offline_logout_erases\":true}");return 0;
 }
 if(argc==5&&!strcmp(argv[4],"errors")){
  network_catalog_default_filter(c,0);
  if(network_start(c,14))return 245;
  puts("{\"phase\":\"ownership_loading\"}");fflush(stdout);if(getchar()==EOF)return 246;
  uint64_t end=np_milliseconds()+7000;
  do{network_login_tick(c);network_status(c,&s);usleep(1000);}while((s.busy||s.licenses_state==1||s.refresh_state==REFRESH_LOADING)&&np_milliseconds()<end);
  if(s.licenses_state!=2)return 247;
  const int failures[]={LIBERR_RESPONSE,LIBERR_RESPONSE,LIBERR_RESPONSE,LIBERR_RESPONSE,LIBERR_INCOMPLETE,LIBERR_TIMEOUT,LIBERR_INCOMPLETE,LIBERR_VERSION,LIBERR_INTERNAL,LIBERR_STEAM,LIBERR_RATE,LIBERR_SESSION,LIBERR_SESSION,LIBERR_SESSION,LIBERR_PAIRING};
  for(unsigned i=0;i<sizeof(failures)/sizeof(failures[0]);++i){
   printf("{\"phase\":\"fault_ready\",\"case\":%u}\n",i);fflush(stdout);if(getchar()==EOF)return 248;
   if(network_start(c,14))return 249;end=np_milliseconds()+9000;
   do{network_login_tick(c);network_status(c,&s);usleep(1000);}while((s.busy||s.licenses_state==1||s.refresh_state==REFRESH_LOADING)&&np_milliseconds()<end);
   if(s.busy||(i<11&&(s.licenses_count!=8||!s.catalog_apps[0].name[0]))){fprintf(stderr,"error case %u: state %d failure %d busy %d rows %u\n",i,s.licenses_state,s.licenses_failure,s.busy,s.licenses_count);return 250;}
   if(failures[i]==LIBERR_SESSION||failures[i]==LIBERR_PAIRING){
    if(s.auth_state==3||s.auth_steam_id[0]||s.qr.size||s.licenses_total)return 251;
   }else if(s.licenses_state!=2||s.refresh_state!=REFRESH_FAILED||s.licenses_failure!=failures[i]||ui_library_state(&s)!=LIBRARY_READY){fprintf(stderr,"error case %u: failure %d expected %d\n",i,s.licenses_failure,failures[i]);return 252;}
   if(i==9||i==10){if(s.licenses_retries!=3||!s.licenses_retry_seconds||network_start(c,14)!=1)return 253;}
   Navigation n;nav_init(&n);n.connected=n.armed=1;nav_open(&n,NAV_LICENSES);AppShell shell;app_shell_init(&shell);shell.startup_checked=1;
   unsigned rev=s.revision;end=np_milliseconds()+60;
   do{network_login_tick(c);network_status(c,&s);usleep(1000);}while(np_milliseconds()<end);
   if(s.busy||s.revision!=rev)return 254;
   ui_tick(c,&shell,&n,0,&s);
   if(i>=11&&n.view!=(i==14?NAV_CONNECTION:NAV_LOGIN))return 255;
   if(i<11){ui_tick(c,&shell,&n,NAV_BACK,&s);if(n.view!=NAV_MENU)return 256;}
   printf("{\"phase\":\"fault_checked\",\"case\":%u}\n",i);fflush(stdout);if(getchar()==EOF)return 257;
   do{network_status(c,&s);usleep(1000);}while(s.licenses_retry_seconds);
   end=np_milliseconds()+3000;do{network_status(c,&s);usleep(1000);}while(s.busy&&np_milliseconds()<end);
   if(request(c,11,&s)||s.auth_state!=3){fprintf(stderr,"restore case %u: phase %d auth %d busy %d\n",i,s.phase,s.auth_state,s.busy);return 258;}
   if(network_start(c,14))return 259;end=np_milliseconds()+7000;
   do{network_login_tick(c);network_status(c,&s);usleep(1000);}while((s.busy||s.licenses_state==1||s.refresh_state==REFRESH_LOADING)&&np_milliseconds()<end);
   if(s.licenses_state!=2||s.licenses_total!=70||s.licenses_fetched!=70||!s.catalog_apps[0].name[0])return 260;
  }
  /* Back during an actual server cooldown cancels the queued retry. */
  puts("{\"phase\":\"fault_ready\",\"case\":15}");fflush(stdout);if(getchar()==EOF)return 261;
  if(network_start(c,14))return 261;end=np_milliseconds()+3000;
  do{network_login_tick(c);network_status(c,&s);usleep(1000);}while((s.busy||!s.licenses_retry_seconds)&&np_milliseconds()<end);
  if(s.busy||s.refresh_state!=REFRESH_LOADING||s.licenses_retries!=1||s.licenses_state!=2)return 262;
  Navigation n;nav_init(&n);n.connected=n.armed=1;nav_open(&n,NAV_LICENSES);AppShell shell;app_shell_init(&shell);shell.startup_checked=1;
  ui_tick(c,&shell,&n,NAV_BACK,&s);if(n.view!=NAV_MENU)return 263;
  end=np_milliseconds()+1500;do{network_login_tick(c);network_status(c,&s);usleep(1000);}while(np_milliseconds()<end);
  if(s.busy||s.licenses_state==1||s.refresh_state==REFRESH_LOADING)return 264;
  puts("{\"phase\":\"cancel_checked\"}");fflush(stdout);if(getchar()==EOF)return 265;
  network_destroy(c);puts("{\"error_classes\":true,\"bounded_retries\":true,\"cooldown\":true,\"back_cancels\":true,\"no_partial_rows\":true,\"recovery_without_restart\":true}");return 0;
 }
 if(argc==5&&!strcmp(argv[4],"details")){
  network_catalog_default_filter(c,0);network_catalog_default_sort(c,SORT_NAME_ASC);
  if(network_start(c,14))return 230;
  puts("{\"phase\":\"ownership_loading\"}");fflush(stdout);if(getchar()==EOF)return 231;
  uint64_t end=np_milliseconds()+7000;do{network_login_tick(c);network_status(c,&s);usleep(1000);}while((s.busy||s.licenses_state==1||s.refresh_state==REFRESH_LOADING)&&np_milliseconds()<end);
  if(s.licenses_state!=2||s.catalog_matches!=35||network_catalog_query(c,"gra")||network_catalog_sort(c,SORT_TIME_DESC,0)<0)return 232;
  network_licenses_page(c,1);network_status(c,&s);if(s.licenses_page!=1)return 233;
  ContractApp expected=s.catalog_apps[1];Navigation nav;nav_init(&nav);AppShell shell;app_shell_init(&shell);shell.startup_checked=1;
  ui_tick(c,&shell,&nav,0,&s);ui_tick(c,&shell,&nav,NAV_ACCEPT,&s);ui_tick(c,&shell,&nav,0,&s);ui_tick(c,&shell,&nav,NAV_DOWN,&s);
  ui_tick(c,&shell,&nav,0,&s);ui_tick(c,&shell,&nav,NAV_ACCEPT,&s);
  if(nav.view!=NAV_GAME||!shell.detail_valid||memcmp(&shell.detail.app,&expected,sizeof(expected))||shell.detail.source!=DETAIL_SOURCE_OWN_PACKAGES||!shell.detail.has_sync||shell.detail.synchronized_at!=(s.metadata_updated_at?s.metadata_updated_at:s.licenses_sync)||strcmp(shell.detail.owner,s.auth_steam_id))return 234;
  if(app_shell_cover_appid(&shell,&nav,&s)!=expected.appid)return 235;
  NetworkClient *images=network_create_with_store(argv[1]);CoverView *cover=calloc(1,sizeof(*cover));uint32_t *pixels=malloc(UI_WIDTH*UI_HEIGHT*sizeof(*pixels));
  if(!images||!cover||!pixels)return 236;
  if(image_wait(images,&s,app_shell_cover_appid(&shell,&nav,&s),cover,COVER_READY)||ui_draw_game(pixels,&nav,&shell.detail,1,cover,"abcdef123456"))return 237;
  if(pixels[450*UI_WIDTH+200]!=0xff281edc)return 238;
  ui_tick(c,&shell,&nav,0,&s);ui_tick(c,&shell,&nav,NAV_ACCEPT,&s);
  if(nav.view!=NAV_LICENSES||nav.exit_choice!=5||s.licenses_page!=1||s.catalog_apps[1].appid!=expected.appid||s.catalog_filter!=0||s.catalog_sort!=SORT_TIME_DESC||strcmp(s.catalog_query,"gra")||shell.detail_valid)return 239;
  ui_tick(c,&shell,&nav,0,&s);ui_tick(c,&shell,&nav,NAV_BACK,&s);ui_tick(c,&shell,&nav,0,&s);ui_tick(c,&shell,&nav,NAV_ACCEPT,&s);
  if(nav.view!=NAV_LICENSES||nav.exit_choice!=5||s.licenses_page!=1||s.catalog_apps[1].appid!=expected.appid)return 240;
  free(pixels);free(cover);network_destroy(images);network_destroy(c);
  puts("{\"matching_detail_and_source\":true,\"cover_finishes_in_details\":true,\"query_sort_page_row_return\":true}");return 0;
 }
 if(argc==5&&!strcmp(argv[4],"sort")){
  if(network_catalog_sort(c,1,0)!=-1)return 210;
  network_catalog_default_filter(c,0);network_catalog_default_sort(c,SORT_NAME_ASC);
  if(network_start(c,14))return 211;
  puts("{\"phase\":\"ownership_loading\"}");fflush(stdout);if(getchar()==EOF)return 212;
  uint64_t end=np_milliseconds()+7000;do{network_login_tick(c);network_status(c,&s);usleep(1000);}while((s.busy||s.licenses_state==1||s.refresh_state==REFRESH_LOADING)&&np_milliseconds()<end);
  if(s.licenses_state!=2||s.catalog_matches!=35||s.catalog_sort!=SORT_NAME_ASC)return 213;
  Navigation nav;nav_init(&nav);AppShell shell;app_shell_init(&shell);shell.startup_checked=1;
  ui_tick(c,&shell,&nav,0,&s);ui_tick(c,&shell,&nav,NAV_ACCEPT,&s);
  ui_tick(c,&shell,&nav,0,&s);ui_tick(c,&shell,&nav,NAV_DOWN,&s);
  uint32_t selected=s.catalog_apps[nav.exit_choice-4].appid;
  ui_tick(c,&shell,&nav,0,&s);ui_tick(c,&shell,&nav,NAV_RIGHT,&s);if(nav.exit_choice!=14)return 229;
  ui_tick(c,&shell,&nav,0,&s);ui_tick(c,&shell,&nav,NAV_ACCEPT,&s);
  if(s.catalog_sort!=SORT_NAME_DESC||nav.exit_choice<4||nav.exit_choice>=12||s.catalog_apps[nav.exit_choice-4].appid!=selected||!s.licenses_page)return 214;
  ui_tick(c,&shell,&nav,0,&s);ui_tick(c,&shell,&nav,NAV_ACCEPT,&s);if(nav.view!=NAV_GAME||shell.detail.app.appid!=selected)return 215;
  ui_tick(c,&shell,&nav,0,&s);ui_tick(c,&shell,&nav,NAV_BACK,&s);
  if(nav.view!=NAV_LICENSES||s.catalog_apps[nav.exit_choice-4].appid!=selected)return 216;
  int row=network_catalog_sort(c,SORT_TIME_ASC,1);network_status(c,&s);
  if(row!=0||s.licenses_page||s.catalog_apps[0].appid!=1||!s.catalog_apps[0].has_playtime||s.catalog_apps[0].playtime_minutes||s.catalog_apps[1].appid!=5||s.catalog_apps[2].appid!=3||s.catalog_apps[2].has_playtime)return 217;
  row=network_catalog_sort(c,SORT_TIME_DESC,1);network_status(c,&s);
  if(row!=1||s.catalog_apps[0].appid!=5||s.catalog_apps[1].appid!=1||s.catalog_apps[2].appid!=3)return 218;
  network_catalog_filter(c);network_status(c,&s);
  if(s.catalog_sort!=SORT_TIME_DESC||s.catalog_apps[0].appid!=6||s.catalog_apps[1].appid!=2||s.catalog_apps[2].appid!=4||!s.catalog_apps[2].has_playtime)return 219;
  network_licenses_page(c,99);network_status(c,&s);if(s.licenses_page!=1)return 220;
  if(network_catalog_query(c,"gra 1"))return 221;
  row=network_catalog_sort(c,SORT_NAME_ASC,18);network_status(c,&s);
  if(row!=4||s.catalog_matches!=5||s.catalog_apps[0].appid!=10||s.catalog_apps[4].appid!=18||s.licenses_page)return 222;
  if(network_catalog_sort(c,5,18)!=-1||network_catalog_sort(c,0,18)!=-1)return 223;
  row=network_catalog_sort(c,SORT_NAME_DESC,18);network_status(c,&s);if(row||s.catalog_apps[0].appid!=18||strcmp(s.catalog_query,"gra 1"))return 224;
  if(network_start(c,14))return 225;end=np_milliseconds()+5000;
  do{network_login_tick(c);network_status(c,&s);usleep(1000);}while((s.busy||s.licenses_state==1||s.refresh_state==REFRESH_LOADING)&&np_milliseconds()<end);
  if(s.licenses_state!=2||s.catalog_sort!=SORT_NAME_DESC||s.catalog_filter!=0||strcmp(s.catalog_query,"gra 1")||s.catalog_matches!=6||s.catalog_apps[0].appid!=19)return 226;
  if(network_catalog_query(c,"zzzz"))return 227;
  row=network_catalog_sort(c,SORT_TIME_DESC,19);network_status(c,&s);if(row||s.catalog_matches||s.licenses_count||s.licenses_pages!=1||s.licenses_page)return 228;
  network_destroy(c);puts("{\"four_orders\":true,\"selection_identity_and_page\":true,\"zero_missing\":true,\"query_filter_refresh\":true}");return 0;
 }
 if(argc==5&&!strcmp(argv[4],"search")){
  network_catalog_default_filter(c,0);if(network_start(c,14))return 190;
  puts("{\"phase\":\"ownership_loading\"}");fflush(stdout);if(getchar()==EOF)return 191;
  uint64_t end=np_milliseconds()+7000;do{network_login_tick(c);network_status(c,&s);usleep(1000);}while((s.busy||s.licenses_state==1||s.refresh_state==REFRESH_LOADING)&&np_milliseconds()<end);
  if(s.licenses_state!=2||s.catalog_matches!=35)return 192;
  Navigation nav;nav_init(&nav);AppShell shell;app_shell_init(&shell);shell.startup_checked=1;
  ui_tick(c,&shell,&nav,0,&s);ui_tick(c,&shell,&nav,NAV_ACCEPT,&s);ui_tick(c,&shell,&nav,0,&s);ui_tick(c,&shell,&nav,NAV_UP,&s);
  if(nav.exit_choice!=12)return 193;ui_tick(c,&shell,&nav,0,&s);ui_tick(c,&shell,&nav,NAV_ACCEPT,&s);if(nav.view!=NAV_SEARCH)return 194;
  unsigned keys[]={14,3,10,50,40,53};
  for(unsigned i=0;i<6;++i){ui_tick(c,&shell,&nav,0,&s);nav.exit_choice=keys[i];ui_tick(c,&shell,&nav,NAV_ACCEPT,&s);}
  if(nav.view!=NAV_LICENSES||strcmp(s.catalog_query,"gra 1")||s.catalog_matches!=6||s.licenses_count!=6||nav.exit_choice!=4||s.catalog_apps[0].appid!=1)return 195;
  ui_tick(c,&shell,&nav,0,&s);ui_tick(c,&shell,&nav,NAV_ACCEPT,&s);if(nav.view!=NAV_GAME||shell.detail.app.appid!=1)return 196;
  ui_tick(c,&shell,&nav,0,&s);ui_tick(c,&shell,&nav,NAV_BACK,&s);if(nav.view!=NAV_LICENSES||strcmp(s.catalog_query,"gra 1"))return 197;
  nav.exit_choice=12;ui_tick(c,&shell,&nav,0,&s);ui_tick(c,&shell,&nav,NAV_ACCEPT,&s);
  unsigned none[]={52,20,20,20,20,53};for(unsigned i=0;i<6;++i){ui_tick(c,&shell,&nav,0,&s);nav.exit_choice=none[i];ui_tick(c,&shell,&nav,NAV_ACCEPT,&s);}
  if(s.catalog_matches||s.licenses_count||ui_library_state(&s)!=LIBRARY_SEARCH_EMPTY||nav.exit_choice!=13)return 198;
  ui_tick(c,&shell,&nav,0,&s);ui_tick(c,&shell,&nav,NAV_ACCEPT,&s);if(s.catalog_query[0]||s.catalog_matches!=35||nav.exit_choice!=4)return 199;
  if(network_catalog_query(c,"1"))return 200;network_status(c,&s);if(s.catalog_matches!=11||s.licenses_pages!=2)return 201;
  network_licenses_page(c,1);network_status(c,&s);if(s.licenses_page!=1||s.licenses_count!=3)return 202;
  nav.exit_choice=12;ui_tick(c,&shell,&nav,0,&s);ui_tick(c,&shell,&nav,NAV_ACCEPT,&s);nav.exit_choice=SEARCH_CLEAR;ui_tick(c,&shell,&nav,0,&s);ui_tick(c,&shell,&nav,NAV_ACCEPT,&s);ui_tick(c,&shell,&nav,0,&s);ui_tick(c,&shell,&nav,NAV_BACK,&s);
  if(strcmp(s.catalog_query,"1")||s.licenses_page!=1||nav.exit_choice!=12)return 203;
  network_catalog_filter(c);network_status(c,&s);if(strcmp(s.catalog_query,"1")||s.catalog_matches!=5||s.catalog_filter!=1)return 204;
  if(network_start(c,14))return 205;end=np_milliseconds()+7000;do{network_login_tick(c);network_status(c,&s);usleep(1000);}while((s.busy||s.licenses_state==1||s.refresh_state==REFRESH_LOADING)&&np_milliseconds()<end);
  if(strcmp(s.catalog_query,"1")||s.catalog_filter!=0||s.catalog_matches!=11||s.licenses_page)return 206;
  if(network_catalog_query(c,"\xc0\xaf")!=-1)return 207;
  if(network_logout(c))return 208;network_status(c,&s);if(s.catalog_query[0])return 209;
  end=np_milliseconds()+7000;do{network_login_tick(c);network_status(c,&s);usleep(1000);}while(s.logout_state!=LOGOUT_COMPLETE&&np_milliseconds()<end);if(s.logout_state!=LOGOUT_COMPLETE)return 210;
  network_destroy(c);puts("{\"keyboard_apply\":true,\"zero_results_clear\":true,\"query_pagination\":true,\"filter_and_refresh\":true,\"query_cancel_preserves\":true,\"logout_clears_query\":true}");return 0;
 }
 if(argc==5&&!strcmp(argv[4],"covers")){
  puts("{\"phase\":\"ownership_loading\"}");fflush(stdout);if(getchar()==EOF)return 170;
  NetworkClient *images=network_create_with_store(argv[1]);CoverView *v=calloc(1,sizeof(*v));if(!images||!v)return 171;
  if(image_wait(images,&s,1,v,COVER_READY)||((v->pixels[180*135+90]>>16)&255)<180)return 172;
  if(image_wait(images,&s,2,v,COVER_READY)||((v->pixels[180*135+90]>>8)&255)<180)return 173;
  NetworkStatus before,after;network_status(images,&before);
  if(image_wait(images,&s,1,v,COVER_READY))return 174;network_status(images,&after);if(before.revision!=after.revision)return 175;
  for(unsigned id=3;id<=6;++id)if(image_wait(images,&s,id,v,COVER_UNAVAILABLE))return 176;
  unsigned saved=v->revision;for(unsigned i=0;i<20;++i){network_cover_update(images,&s,6);network_cover_view(images,v);}if(saved!=v->revision)return 177;
  network_cover_update(images,&s,7);usleep(200000);network_cover_update(images,&s,7);usleep(20000);
  if(image_wait(images,&s,2,v,COVER_READY))return 178;usleep(500000);network_cover_update(images,&s,2);network_cover_view(images,v);
  if(v->appid!=2||v->state!=COVER_READY||((v->pixels[180*135+90]>>8)&255)<180)return 179;
  for(unsigned id=10;id<25;++id)if(image_wait(images,&s,id,v,COVER_READY))return 180;
  unsigned entries,bytes;network_cover_stats(images,&entries,&bytes);if(entries>12||bytes>12*COVER_PIXELS*4||entries!=12)return 181;
  network_cover_update(images,&s,8);usleep(200000);network_cover_update(images,&s,8);usleep(20000);
  NetworkStatus signedout={0};network_cover_update(images,&signedout,8);usleep(500000);network_cover_view(images,v);network_cover_stats(images,&entries,&bytes);
  if(v->appid||v->state!=COVER_NONE||entries||bytes)return 182;
  if(request(c,11,&s)||s.auth_state!=3)return 183;
  network_destroy(images);free(v);network_destroy(c);
  puts("{\"cover_decode\":true,\"cache_bounded\":true,\"cache_hit\":true,\"stale_reply_safe\":true,\"failure_fallback\":true,\"owner_clear\":true}");return 0;
 }
 if(argc==5 && !strncmp(argv[4],"logout",6)){
  if(network_start(c,14))return 130;
  puts("{\"phase\":\"ownership_loading\"}");fflush(stdout);if(getchar()==EOF)return 131;
  uint64_t end=np_milliseconds()+7000;
  do{network_login_tick(c);network_status(c,&s);usleep(1000);}while((s.busy||s.licenses_state==1||s.refresh_state==REFRESH_LOADING)&&np_milliseconds()<end);
  if(s.licenses_state!=2||s.licenses_total!=70||!s.catalog_apps[0].name[0])return 132;
  puts("{\"phase\":\"logout_ready\"}");fflush(stdout);if(getchar()==EOF)return 133;
  if(network_logout(c))return 134;
  network_status(c,&s);if(s.auth_steam_id[0]||s.qr.size||s.licenses_count||s.licenses_total||s.catalog_apps[0].name[0]||s.playtime_counts[0])return 135;
  if(network_start(c,11)!=-1)return 136;
  end=np_milliseconds()+7000;
  do{network_login_tick(c);network_status(c,&s);usleep(1000);}while((s.busy||s.logout_state==LOGOUT_PENDING)&&np_milliseconds()<end);
  int fault=strcmp(argv[4],"logout")!=0;
  if(fault){
   if(s.logout_state!=LOGOUT_ERROR||pairing_logout_pending(argv[1])!=1)return 137;
   if(network_start(c,4)!=-1||network_start(c,14)!=-1)return 138;
   network_destroy(c);puts("{\"phase\":\"logout_pending_restart\"}");fflush(stdout);if(getchar()==EOF)return 139;
   c=network_create_with_store(argv[1]);if(!c)return 140;
   if(network_start(c,11)!=-1)return 141;
   end=np_milliseconds()+7000;
   do{network_login_tick(c);network_status(c,&s);usleep(1000);}while((s.busy||s.logout_state==LOGOUT_PENDING)&&np_milliseconds()<end);
  }
  if(s.logout_state!=LOGOUT_COMPLETE||s.auth_state||s.auth_steam_id[0]||s.qr.size||s.licenses_count||s.licenses_total||s.catalog_apps[0].name[0]||pairing_logout_pending(argv[1]))return 142;
  char old[65]={0};if(pairing_load(argv[1],binding,old)!=1)return 143;
  network_destroy(c);c=network_create_with_store(argv[1]);if(!c)return 144;
  if(request(c,11,&s)||s.auth_state==3||s.auth_steam_id[0]||s.qr.size||s.licenses_total||s.catalog_apps[0].name[0])return 145;
  network_destroy(c);puts("{\"logout_complete\":true,\"private_cache_cleared\":true,\"key_and_intent_removed\":true,\"restart_signed_out\":true}");return 0;
 }
 if(argc==5 && !strncmp(argv[4],"playtime",8)) {
  if(network_start(c,14))return 90;
  uint64_t end=np_milliseconds()+7000;
  do{network_status(c,&s);usleep(1000);}while(s.busy&&np_milliseconds()<end);
  if(s.licenses_state!=1)return 91;
  puts("{\"phase\":\"ownership_loading\"}");fflush(stdout);if(getchar()==EOF)return 92;
  end=np_milliseconds()+7000;
  do{network_login_tick(c);network_status(c,&s);usleep(1000);}while((s.busy||s.licenses_state==1||s.refresh_state==REFRESH_LOADING)&&np_milliseconds()<end);
  if(!strcmp(argv[4],"playtime-mixed")){
   if(s.licenses_state!=3||s.licenses_count||s.licenses_fetched!=32)return 93;
   network_destroy(c);puts("{\"mixed_counts_rejected\":true}");return 0;
  }
  if(s.licenses_state!=2||!s.catalog||!s.show_playtime||s.licenses_total!=70||s.licenses_fetched!=70)return 94;
  if(!strcmp(argv[4],"playtime-failed")){
   if(s.playtime_ready||s.playtime_counts[0]||s.playtime_counts[1]||s.playtime_counts[2]!=70||strcmp(s.catalog_apps[0].name,"Gra 1"))return 95;
   for(unsigned i=0;i<s.licenses_count;++i){char duration[PLAYTIME_TEXT_BYTES];
    if(s.catalog_apps[i].has_playtime||playtime_display_format(s.catalog_apps[i].has_playtime,s.catalog_apps[i].playtime_minutes,duration)||strcmp(duration,"Brak danych"))return 96;
   }
   network_destroy(c);puts("{\"unavailable_is_null\":true,\"metadata_preserved\":true}");return 0;
  }
  if(!s.playtime_ready||!s.playtime_sync||s.playtime_counts[0]!=5||s.playtime_counts[1]!=2||s.playtime_counts[2]!=65)return 97;
  if(!s.catalog_apps[0].has_playtime||s.catalog_apps[0].playtime_minutes||s.catalog_apps[1].playtime_minutes!=125||s.catalog_apps[2].has_playtime||s.catalog_apps[5].playtime_minutes!=4294967295u)return 98;
  network_catalog_filter(c);network_status(c,&s);if(s.catalog_filter!=0||s.catalog_apps[0].appid!=1||s.catalog_apps[1].appid!=3||s.catalog_apps[1].has_playtime||s.catalog_apps[2].playtime_minutes!=3600)return 99;
  if(network_start(c,14))return 100;
  end=np_milliseconds()+7000;do{network_login_tick(c);network_status(c,&s);usleep(1000);}while((s.busy||s.licenses_state==1||s.refresh_state==REFRESH_LOADING)&&np_milliseconds()<end);
  if(s.licenses_state!=2||!s.playtime_ready||s.playtime_counts[0]!=5||s.catalog_filter!=-1||s.catalog_apps[1].playtime_minutes!=125)return 101;
  uint32_t *pixels=malloc(UI_WIDTH*UI_HEIGHT*sizeof(*pixels));if(!pixels)return 241;
  for(int mode=SORT_TIME_ASC;mode<=SORT_TIME_DESC;++mode){
   if(network_catalog_sort(c,mode,0)<0)return 242;network_status(c,&s);
   Navigation nav;nav_init(&nav);AppShell shell;app_shell_init(&shell);shell.startup_checked=1;
   ui_tick(c,&shell,&nav,0,&s);ui_tick(c,&shell,&nav,NAV_ACCEPT,&s);
   for(unsigned row=0;row<s.licenses_count;++row){
    const ContractApp app=s.catalog_apps[row];
    const char *expected=app.appid==1||app.appid==4?"0 min":app.appid==2?"2 h 05 min":app.appid==5?"60 h 00 min":app.appid==6?"71582788 h 15 min":"Brak danych";
    char list[PLAYTIME_TEXT_BYTES],detail[PLAYTIME_TEXT_BYTES];
    if(playtime_display_format(app.has_playtime,app.playtime_minutes,list)||strcmp(list,expected)||ui_draw_library(pixels,&nav,&s,"abcdef123456"))return 243;
    ui_tick(c,&shell,&nav,0,&s);nav.exit_choice=4+row;ui_tick(c,&shell,&nav,NAV_ACCEPT,&s);
    if(nav.view!=NAV_GAME||shell.detail.app.appid!=app.appid||shell.detail.app.has_playtime!=app.has_playtime||shell.detail.app.playtime_minutes!=app.playtime_minutes)return 244;
    if(playtime_display_format(shell.detail.app.has_playtime,shell.detail.app.playtime_minutes,detail)||strcmp(detail,expected)||strcmp(list,detail)||ui_draw_game(pixels,&nav,&shell.detail,1,NULL,"abcdef123456"))return 245;
    ui_tick(c,&shell,&nav,0,&s);ui_tick(c,&shell,&nav,NAV_BACK,&s);
    if(nav.view!=NAV_LICENSES||nav.exit_choice!=4+row||s.catalog_sort!=mode)return 246;
   }
  }
  free(pixels);
  network_destroy(c);puts("{\"zero_vs_missing\":true,\"minutes_and_filters\":true,\"refetch\":true,\"sorted_list_details_display\":true}");return 0;
 }
 if(argc==5 && !strncmp(argv[4],"catalog",7)) {
  if(network_start(c,13))return 70;
  uint64_t end=np_milliseconds()+7000;
  do{network_status(c,&s);usleep(1000);}while(s.busy&&np_milliseconds()<end);
  if(s.licenses_state!=1)return 71;
  puts("{\"phase\":\"ownership_loading\"}");fflush(stdout);if(getchar()==EOF)return 72;
  end=np_milliseconds()+7000;
  do{network_login_tick(c);network_status(c,&s);usleep(1000);}while((s.busy||s.licenses_state==1||s.refresh_state==REFRESH_LOADING)&&np_milliseconds()<end);
  if(!strcmp(argv[4],"catalog-mixed")){
   if(s.licenses_state!=3||s.licenses_count||s.licenses_fetched!=32)return 73;
   network_destroy(c);puts("{\"mixed_snapshot_rejected\":true}");return 0;
  }
  if(s.licenses_state!=2||!s.catalog){fprintf(stderr,"catalog state=%d error=%d fetched=%u total=%u phase=%d rc=%d\n",s.licenses_state,s.licenses_error,s.licenses_fetched,s.licenses_total,s.phase,s.result);return 74;}
  if(!strcmp(argv[4],"catalog-empty")){
   if(s.licenses_total||s.catalog_matches||s.licenses_count||s.licenses_pages!=1)return 75;
   network_catalog_filter(c);network_status(c,&s);if(s.licenses_count||s.catalog_matches||s.catalog_filter!=0)return 76;
   network_destroy(c);puts("{\"empty_complete\":true}");return 0;
  }
  if(s.licenses_total!=70||s.licenses_fetched!=70||s.licenses_pages!=9||s.licenses_count!=8||s.catalog_counts[0]!=35||s.catalog_counts[1]!=35||s.catalog_missing_names!=1||strcmp(s.catalog_apps[0].name,"Gra 1"))return 77;
  network_licenses_page(c,1);network_status(c,&s);if(s.catalog_apps[0].appid!=9||s.licenses_page!=1)return 78;
  network_catalog_filter(c);network_status(c,&s);if(s.catalog_filter!=0||s.catalog_matches!=35||s.licenses_page||s.licenses_pages!=5)return 79;
  for(unsigned i=0;i<s.licenses_count;++i)if(s.catalog_apps[i].app_type!=0||s.catalog_apps[i].appid%2!=1)return 80;
  for(unsigned i=0;i<4;++i)network_licenses_page(c,1);network_status(c,&s);if(s.licenses_count!=3||s.catalog_apps[0].appid!=65)return 81;
  network_catalog_filter(c);network_status(c,&s);if(s.catalog_matches!=35||s.catalog_apps[0].appid!=2)return 82;
  network_catalog_filter(c);network_status(c,&s);if(s.catalog_matches||s.licenses_count||s.licenses_pages!=1)return 83;
  if(network_start(c,13))return 84;
  end=np_milliseconds()+7000;do{network_login_tick(c);network_status(c,&s);usleep(1000);}while((s.busy||s.licenses_state==1||s.refresh_state==REFRESH_LOADING)&&np_milliseconds()<end);
  if(s.licenses_state!=2||s.licenses_fetched!=70||s.catalog_apps[0].appid!=1||s.catalog_filter!=-1)return 85;
  network_destroy(c);puts("{\"all_70_received\":true,\"names_types_filters\":true,\"refetch\":true}");return 0;
 }
 if(argc==5 && !strncmp(argv[4],"licenses",8)) {
  if(network_start(c,12))return 50;
  uint64_t end=np_milliseconds()+7000;
  do{network_status(c,&s);usleep(1000);}while(s.busy&&np_milliseconds()<end);
  if(s.licenses_state!=1)return 51;
  puts("{\"phase\":\"ownership_loading\"}");fflush(stdout);if(getchar()==EOF)return 52;
  end=np_milliseconds()+7000;
  do{network_login_tick(c);network_status(c,&s);usleep(1000);}while((s.busy||s.licenses_state==1||s.refresh_state==REFRESH_LOADING)&&np_milliseconds()<end);
  if(!strcmp(argv[4],"licenses-mixed")) {
   if(s.licenses_state!=3||s.licenses_count||s.licenses_fetched!=32)return 53;
   network_destroy(c);puts("{\"mixed_snapshot_rejected\":true}");return 0;
  }
  if(s.licenses_state!=2)return 54;
  if(!strcmp(argv[4],"licenses-empty")) {
   if(s.licenses_total||s.licenses_fetched||s.licenses_count||s.licenses_pages!=1)return 55;
   network_destroy(c);puts("{\"empty_complete\":true}");return 0;
  }
  if(s.licenses_total!=70||s.licenses_fetched!=70||s.licenses_pages!=3||s.licenses_ids[0]!=1||s.licenses_ids[31]!=32)return 56;
  network_licenses_page(c,1);network_status(c,&s);if(s.licenses_ids[0]!=33||s.licenses_page!=1)return 57;
  network_licenses_page(c,1);network_status(c,&s);if(s.licenses_ids[0]!=65||s.licenses_count!=6)return 58;
  network_licenses_page(c,-1);network_status(c,&s);if(s.licenses_ids[0]!=33)return 59;
  if(network_start(c,12))return 60;
  end=np_milliseconds()+7000;do{network_login_tick(c);network_status(c,&s);usleep(1000);}while((s.busy||s.licenses_state==1||s.refresh_state==REFRESH_LOADING)&&np_milliseconds()<end);
  if(s.licenses_state!=2||s.licenses_fetched!=70||s.licenses_ids[0]!=1)return 61;
  network_destroy(c);puts("{\"all_70_received\":true,\"pagination\":true,\"refetch\":true}");return 0;
 }
 if(ready(c,&s)||request(c,10,&s)||s.auth_state!=5||s.qr.size) return 9;
 if(argc==5) {
  puts("{\"phase\":\"reset\"}");fflush(stdout);if(getchar()==EOF) return 10;
  if(network_start(c,8)) return 11;
  network_status(c,&s);char old[33];memcpy(old,s.auth_attempt,33);
  if(network_start(c,8)||scheduled(c,&s,1)||!strcmp(s.auth_attempt,old)) return 12;
  memcpy(old,s.auth_attempt,33);
  if(network_start(c,8)||scheduled(c,&s,1)||!strcmp(s.auth_attempt,old)) return 13;
  puts("{\"phase\":\"replaced\"}");fflush(stdout);if(getchar()==EOF) return 14;
  if(request(c,9,&s)||s.auth_state!=1||!s.qr.size) return 15;
  if(network_start(c,9)) return 16;network_login_hide(c);network_login_hide(c);network_status(c,&s);
  if(s.qr.size||scheduled(c,&s,5)||s.qr.size) return 17;
  puts("{\"phase\":\"cancelled_busy\"}");fflush(stdout);if(getchar()==EOF) return 18;
  if(ready(c,&s)) return 19;
  puts("{\"phase\":\"waiting_denial\"}");fflush(stdout);if(getchar()==EOF) return 20;
  if(request(c,9,&s)||s.auth_state!=4||s.qr.size) return 21;
  puts("{\"phase\":\"denied\"}");fflush(stdout);if(getchar()==EOF) return 22;
  if(ready(c,&s)) return 23;
  puts("{\"phase\":\"waiting_expiry\"}");fflush(stdout);if(getchar()==EOF) return 24;
  if(request(c,9,&s)||s.auth_state!=6||s.qr.size) return 25;
  // Fourth request in a minute must become a typed, bounded failure with no QR.
  puts("{\"phase\":\"expired\"}");fflush(stdout);if(getchar()==EOF) return 26;
  if(ready(c,&s)||request(c,10,&s)) return 27;
  if(ready(c,&s)||request(c,10,&s)) return 28;
  if(request(c,8,&s)||s.auth_state!=9||s.auth_error!=2||s.qr.size||!s.auth_cooldown_until) return 29;
  if(network_start(c,8)!=1) return 30;
 }
 network_destroy(c);puts("{\"authenticated\":true,\"cancelled\":true,\"qr_cleared\":true}");return 0;
}
