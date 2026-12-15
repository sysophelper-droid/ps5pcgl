/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(install): Retry and keep-alive host harness | Testy ponowień i keep-alive na hoście */
/* TLS uses inherited socket pairs in place of DNS and TCP, so the real HTTP parser runs without a listener. */
#include "steam_cdn.h"
#include "steam_transport.h"
#include "net_platform.h"
#include "memory_budget.h"
#include "gog_cdn.h"
#include "md5_hash.h"
#include "epic_library.h"
#include "diagnostics.h"
#include "gog_install.h"
#include <mbedtls/sha1.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static int peers[16];
static unsigned peer_count,peer_next;
static uint64_t clock_offset;
static atomic_int cancel;
static atomic_uint throttle_events;
static unsigned cancel_ms;
static SteamCdn *cdn;

void diag_emit(diag_event event,int result,int error){
 if(event==DIAG_DEPOT_STAGE&&result==70&&(error==429||error==503))atomic_fetch_add(&throttle_events,1);
}
int np_socket(int datagram){
 if(datagram||peer_next==peer_count){errno=ECONNREFUSED;return -1;}
 int fd=peers[peer_next++],one=1;(void)setsockopt(fd,SOL_SOCKET,SO_NOSIGPIPE,&one,sizeof(one));return fd;
}
int np_lookup_until(const char *host,char ip[16],atomic_int *resolver,atomic_int *cancelled,uint64_t deadline){
 (void)host;(void)resolver;(void)cancelled;(void)deadline;strcpy(ip,"127.0.0.1");return 0;
}
int np_connect(int fd,const char *ip,unsigned port){(void)fd;(void)ip;(void)port;return 0;}
int np_connected(int fd){(void)fd;return 1;}
void np_dns_forget(const char *host){(void)host;}
int np_nonblock(int fd){int flags=fcntl(fd,F_GETFL);return flags<0?-1:fcntl(fd,F_SETFL,flags|O_NONBLOCK);}
int np_rcvbuf(int fd,int bytes){(void)fd;(void)bytes;return 0;}
void np_close(int fd){if(fd>=0)close(fd);}
int np_send(int fd,const unsigned char *p,size_t n){return (int)send(fd,p,n,0);}
int np_recv(int fd,unsigned char *p,size_t n){return (int)recv(fd,p,n,0);}
int np_error(void){return errno;}
int np_retry_error(int error){return error==EAGAIN||error==EWOULDBLOCK||error==EINTR;}
int np_random(unsigned char *buf,size_t len){arc4random_buf(buf,len);return 0;}
uint64_t np_milliseconds(void){
 struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (uint64_t)t.tv_sec*1000u+(uint64_t)t.tv_nsec/1000000u+clock_offset;
}

static void *cancel_wait(void *ctx){(void)ctx;usleep(cancel_ms*1000u);atomic_store(&cancel,1);return NULL;}
static void get(const char *host){
 unsigned char *body=NULL;size_t n=0;int status=0;
 int rc=steam_http_get_persistent(host,"/test","application/json",NULL,256,&cancel,&body,&n,&status);
 printf("{\"rc\":%d,\"status\":%d,\"body\":\"",rc,status);
 for(size_t i=0;i<n;++i)printf("%02x",body[i]);
 printf("\",\"connections\":%u}\n",peer_next);memory_free(body);
}
static int cdn_get(int wait){
 if(!cdn){cdn=steam_cdn_create_host("one.example",&cancel);if(!cdn)return -1;}
 unsigned char *body=NULL;size_t n=0;int status=0,wait_rc=0;
 int rc=steam_cdn_get(cdn,"/test",256,&body,&n,&status);unsigned retry=steam_cdn_retry_after(cdn);memory_free(body);
 pthread_t thread;int armed=wait&&cancel_ms;if(armed&&pthread_create(&thread,NULL,cancel_wait,NULL))return -1;
 uint64_t start=np_milliseconds();if(!rc&&wait)wait_rc=steam_cdn_install_wait(status,retry,0,&cancel);
 printf("{\"rc\":%d,\"status\":%d,\"retry\":%u,\"wait_rc\":%d,\"ms\":%llu}\n",
        rc,status,retry,wait_rc,(unsigned long long)(np_milliseconds()-start));
 if(armed){pthread_join(thread,NULL);cancel_ms=0;atomic_store(&cancel,0);}
 return 0;
}
static void cancel_install(void *ctx,const EpicPackageStats *stats){
 (void)ctx;if(stats->http_status==429)atomic_store(&cancel,1);
}
static int install(const char *game,int gog,int abort,unsigned bases){
 static const unsigned char payload[]="install fixture\n";
 unsigned char fixture[4096];char path[1024];
 int len=snprintf(path,sizeof(path),"%s/fixture",game);if(len<0||(size_t)len>=sizeof(path))return -1;
 FILE *f=fopen(path,"rb");if(!f)return -1;size_t n=fread(fixture,1,sizeof(fixture),f);fclose(f);if(!n||n==sizeof(fixture))return -1;
 EpicManifest m={0};EpicAssets *assets=NULL;GogSource *gog_src=NULL;EpicChunkSource source={0};int error=0;
 EpicManifestChunk chunk={.file_size=n,.window_size=sizeof(payload)-1,.has_sha=2};
 EpicManifestFile file={.name="game.bin",.size=sizeof(payload)-1,.flags=EPIC_FILE_HASH_MD5,.part_count=1};
 EpicManifestPart part={.size=sizeof(payload)-1};
 if(gog){
  m=(EpicManifest){.format=EPIC_MANIFEST_GOG,.chunks=&chunk,.chunk_count=1,.files=&file,.file_count=1,.parts=&part,.part_count=1};
  md5_bytes(fixture,n,(unsigned char *)chunk.guid.v);md5_bytes(payload,sizeof(payload)-1,chunk.sha);memcpy(file.sha,chunk.sha,16);
  static const char link[]="{\"urls\":[{\"url\":\"https://one.example/base\"}]}";
  GogCdnList *list=memory_alloc(sizeof(*list));gog_src=gog_source_create(NULL,NULL);
  if(!list||!gog_src||gog_cdn_parse(link,sizeof(link)-1,list)||gog_source_set(gog_src,0,1,list))error=1;
  else gog_source_bind(gog_src,&source);memory_free(list);
 }else{
  assets=memory_calloc(1,sizeof(*assets));
  if(!assets||epic_manifest_parse(fixture,n,NULL,0,&m))error=1;
  else{assets->cdn.count=assets->cdn.base_count=bases;strcpy(assets->cdn.entry[0].base,"https://one.example/base");
   if(bases>1){strcpy(assets->cdn.entry[1].base,"https://two.example/base");assets->cdn.base_index[1]=1;}}
 }
 if(!error){
  EpicPackageSpec spec={.game_dir=game,.package=(gog?0x20000001:0x10000001),.target=&m,.assets=assets,
                        .source=gog?&source:NULL,.workers=1,.cancel=&cancel,.progress=abort?cancel_install:NULL};
  EpicPackageStats stats;uint64_t start=np_milliseconds();int rc=epic_install_package(&spec,&stats);
  printf("{\"rc\":%d,\"status\":%d,\"retry\":%u,\"chunks\":%u,\"throttle_events\":%u,\"ms\":%llu}\n",
         rc,stats.http_status,stats.retry_after,stats.chunks_done,atomic_exchange(&throttle_events,0),
         (unsigned long long)(np_milliseconds()-start));
 }
 if(!gog)epic_manifest_free(&m);gog_source_free(gog_src);memory_free(assets);return error?-1:0;
}
/* Epic manifest over two mirrors (one.example, two.example), then GOG dependency manifests over GOG_META_HOSTS. */
static int manifest(const char *game){
 unsigned char fixture[4096];char path[1024];
 int len=snprintf(path,sizeof(path),"%s/fixture",game);if(len<0||(size_t)len>=sizeof(path))return -1;
 FILE *f=fopen(path,"rb");if(!f)return -1;size_t n=fread(fixture,1,sizeof(fixture),f);fclose(f);if(!n||n==sizeof(fixture))return -1;
 EpicAssets *assets=memory_calloc(1,sizeof(*assets));if(!assets)return -1;
 assets->cdn.count=assets->cdn.base_count=2;assets->cdn.base_index[1]=1;assets->cdn.has_sha1=1;mbedtls_sha1(fixture,n,assets->cdn.manifest_sha1);
 strcpy(assets->cdn.entry[0].manifest,"https://one.example/base/m.manifest");strcpy(assets->cdn.entry[1].manifest,"https://two.example/base/m.manifest");
 EpicManifest m;unsigned retry=0;uint64_t start=np_milliseconds();int rc=epic_install_fetch_manifest(assets,0,&cancel,&m,&retry);
 printf("{\"rc\":%d,\"retry\":%u,\"ms\":%llu}\n",rc,retry,(unsigned long long)(np_milliseconds()-start));
 if(!rc)epic_manifest_free(&m);memory_free(assets);return 0;
}
static int gog_deps(void){
 GogPlan *p=memory_calloc(1,sizeof(*p));if(!p)return -1;
 p->dep_count=1;strcpy(p->deps[0].manifest,"0123456789abcdef0123456789abcdef");
 EpicManifest m;int status=0,parse=0;unsigned retry=0;uint64_t start=np_milliseconds();
 int rc=gog_install_fetch_package(p,1,&cancel,&m,NULL,NULL,&status,&parse,&retry);
 printf("{\"rc\":%d,\"status\":%d,\"retry\":%u,\"ms\":%llu}\n",rc,status,retry,(unsigned long long)(np_milliseconds()-start));
 if(!rc)epic_manifest_free(&m);memory_free(p);return 0;
}
static int catalog(void){
 EpicLibrary lib;if(epic_library_init(&lib,2))return -1;lib.count=2;
 strcpy(lib.games[0].namespace_id,"one");strcpy(lib.games[1].namespace_id,"two");
 strcpy(lib.games[0].catalog_item_id,"game1");strcpy(lib.games[1].catalog_item_id,"game2");
 EpicLibraryRequest req={.token="fixture-token",.cancel=&cancel};
 int rc=epic_library_catalog(&req,&lib);
 printf("{\"rc\":%d,\"metadata\":%d,\"connections\":%u}\n",rc,
        !!(lib.games[0].flags&EPIC_GAME_METADATA)+!!(lib.games[1].flags&EPIC_GAME_METADATA),peer_next);
 epic_library_free(&lib);return 0;
}
int main(int argc,char **argv){
 int i=1,pool=0;
 for(;i<argc&&!strncmp(argv[i],"fd=",3);++i){if(peer_count==sizeof(peers)/sizeof(*peers))return 2;peers[peer_count++]=atoi(argv[i]+3);}
 for(;i<argc;++i){
  const char *op=argv[i];
  if(!strncmp(op,"get=",4)){if(!pool){steam_http_worker_begin();pool=1;}get(op+4);}
  else if(!strcmp(op,"cdn")||!strcmp(op,"wait")){if(cdn_get(!strcmp(op,"wait")))return 2;}
  else if(!strncmp(op,"cancel=",7))cancel_ms=(unsigned)atoi(op+7);
  else if(!strncmp(op,"clock=",6))clock_offset=(unsigned)atoi(op+6);
  else if(!strcmp(op,"idle"))printf("{\"idle_ms\":%u}\n",steam_http_worker_idle_ms());
  else if(!strncmp(op,"epic=",5)){if(install(op+5,0,0,1))return 2;}
  else if(!strncmp(op,"epic2=",6)){if(install(op+6,0,0,2))return 2;}
  else if(!strncmp(op,"manifest=",9)){if(manifest(op+9))return 2;}
  else if(!strcmp(op,"gogdeps")){if(gog_deps())return 2;}
  else if(!strncmp(op,"gog=",4)){if(install(op+4,1,0,1))return 2;}
  else if(!strncmp(op,"pause=",6)){if(install(op+6,1,1,1))return 2;}
  else if(!strcmp(op,"catalog")){if(catalog())return 2;}
  else return 2;
 }
 steam_cdn_destroy(cdn);if(pool)steam_http_worker_end();
 for(;peer_next<peer_count;++peer_next)close(peers[peer_next]);
 MemoryStats stats;memory_stats(&stats);printf("{\"memory_current\":%llu}\n",(unsigned long long)stats.current);
 return 0;
}
