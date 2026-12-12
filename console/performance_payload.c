/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(payload): Automatic synthetic offscreen benchmark payload | Payload automatycznego syntetycznego testu wydajności bez ekranu
 * Automatic synthetic/offscreen benchmark. No account, files, controller,
 * VideoOut or Steam connection. The production transport is tested separately.
 */
#include "build_info.h"
#include "performance_images.h"
#include "performance.h"
#include "memory_budget.h"
#include "library_index.h"
#include "cover_image.h"
#include "renderer.h"
#include "video_layout.h"
#include "diagnostics.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
static volatile const char marker[]="PS5 PC Game Launcher: ELF dziala! Build";
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static atomic_int stop,failed;
static CoverView *cache,*view;static unsigned revision;
static void *images(void *unused){
 (void)unused;for(unsigned i=0;i<96&&!atomic_load(&stop);++i){
  CoverView *slot=&cache[i%COVER_CACHE_SLOTS];
  if(cover_image_decode(i%2?image_jpeg:image_png,i%2?sizeof(image_jpeg):sizeof(image_png),slot->pixels)){atomic_store(&failed,1);break;}
  pthread_mutex_lock(&lock);slot->appid=1;slot->state=COVER_READY;slot->revision=++revision;memcpy(view,slot,sizeof(*view));pthread_mutex_unlock(&lock);
  usleep(125000);
 }return NULL;
}
int main(void){
 if(marker[0]!='P')return 1;
 diag_init(PS5PCGL_BUILD_ID,PS5PCGL_SDK_VERSION,PS5PCGL_LOG_HOST,PS5PCGL_LOG_PORT);
 /* Capture requires a bootstrap marker, but no on-screen notification is used. */
 diag_emit(DIAG_NOTIFICATION_OK,0,0);
 const unsigned n=20000;int result=1,thread_started=0;pthread_t thread;PerformanceProbe *probe=NULL;
 ContractApp *apps=memory_calloc(n,sizeof(*apps));LibraryIndex *index=NULL;
 uint32_t *linear=memory_alloc((size_t)UI_WIDTH*UI_HEIGHT*4),*tiled=memory_alloc(video_buffer_size(UI_WIDTH,UI_HEIGHT));
 CoverView *display=memory_calloc(1,sizeof(*display));cache=memory_calloc(COVER_CACHE_SLOTS,sizeof(*cache));view=memory_calloc(1,sizeof(*view));
 if(!apps||!linear||!tiled||!display||!cache||!view)goto cleanup;
 for(unsigned i=0;i<n;++i){apps[i].appid=i+1;apps[i].app_type=0;apps[i].has_playtime=i%3!=0;apps[i].playtime_minutes=i*61;snprintf(apps[i].name,sizeof(apps[i].name),"Gra syntetyczna %05u",i+1);strcpy(apps[i].source_type,"game");}
 index=library_index_build(apps,n);if(!index)goto cleanup;library_index_select(index,"",-1,SORT_APPID);
 NetworkStatus status={0};status.auth_present=1;status.auth_state=3;status.catalog=1;status.licenses_state=2;status.licenses_total=n;status.licenses_fetched=n;status.catalog_matches=n;status.catalog_counts[0]=n;status.licenses_pages=n/8;status.catalog_sort=SORT_APPID;status.catalog_filter=0;status.show_playtime=1;status.playtime_ready=1;
 Navigation nav;nav_init(&nav);nav_open(&nav,NAV_LICENSES);nav_library_rows(&nav,8);nav.armed=nav.connected=1;
 probe=performance_probe_start();if(!probe)goto cleanup;
 if(pthread_create(&thread,NULL,images,NULL))goto cleanup;thread_started=1;
 PerfHistogram page={0},frame={0},poll={0};uint64_t previous=0,deadline=perf_clock_us()+90000000;unsigned frames=0;
 while((frames<600||!performance_probe_done(probe))&&perf_clock_us()<deadline){
  uint64_t begin=perf_clock_us();if(previous)perf_observe(&poll,begin-previous);previous=begin;
  status.licenses_page=frames%status.licenses_pages;uint64_t before=perf_clock_us();status.licenses_count=library_index_page(index,status.licenses_page,status.catalog_apps);perf_observe(&page,perf_clock_us()-before);
  InputSample released={0,128,128,1},pressed={frames%2?NAV_UP:NAV_DOWN,128,128,1};nav_update(&nav,&released,begin/1000);nav_update(&nav,&pressed,begin/1000+1);
  pthread_mutex_lock(&lock);if(view->revision!=display->revision)memcpy(display,view,sizeof(*view));pthread_mutex_unlock(&lock);
  display->appid=status.catalog_apps[nav.exit_choice<8?nav.exit_choice:0].appid;
  if(ui_draw_library_cover(linear,&nav,&status,display,PS5PCGL_BUILD_ID))goto cleanup;
  video_swizzle(tiled,linear,UI_WIDTH,UI_HEIGHT);perf_observe(&frame,perf_clock_us()-begin);++frames;usleep(10000);
 }
 atomic_store(&stop,1);pthread_join(thread,NULL);thread_started=0;
 uint32_t decoder_peak,decoder_us,decoded,errors;cover_image_stats(&decoder_peak,&decoder_us,&decoded,&errors);MemoryStats m;memory_stats(&m);
 diag_emit(DIAG_PERF_POLL,(int)perf_p95(&poll),(int)perf_max(&poll));diag_emit(DIAG_PERF_FRAME,(int)perf_p95(&frame),(int)perf_max(&frame));
 diag_emit(DIAG_PERF_SAMPLES,(int)frames,(int)nav.moves);diag_emit(DIAG_PERF_MEMORY,(int)m.current,(int)m.peak);
 diag_emit(DIAG_PERF_COVERS,COVER_CACHE_SLOTS*COVER_PIXELS*4,COVER_CACHE_SLOTS);diag_emit(DIAG_PERF_DECODER,(int)decoder_peak,(int)decoder_us);diag_emit(DIAG_PERF_DECODE_COUNT,(int)decoded,(int)errors);
 result=!(frames>=600&&performance_probe_done(probe)&&!atomic_load(&failed)&&!errors&&decoded>=12&&nav.moves>100&&perf_p95(&poll)<=50000&&perf_max(&poll)<=250000&&perf_p95(&frame)<=33000&&perf_max(&frame)<=250000);
 cleanup:
 atomic_store(&stop,1);if(thread_started)pthread_join(thread,NULL);performance_probe_finish(probe);library_index_destroy(index);memory_free(apps);memory_free(linear);memory_free(tiled);memory_free(display);memory_free(cache);memory_free(view);
 MemoryStats final;memory_stats(&final);diag_emit(DIAG_PERF_RELEASED,(int)final.current,(int)final.peak);if(final.current||final.rejections)result=1;diag_finish(result);return result;
}
