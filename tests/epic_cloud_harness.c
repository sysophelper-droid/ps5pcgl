/* SPDX-License-Identifier: GPL-3.0-or-later
 * ASan/UBSan harness for src/epic_cloud.c (tests/test_epic_cloud.py). Ops are argv words with a fixed
 * number of arguments; each prints one JSON line. "-" means NULL. The last line is the managed memory
 * counter after everything was released.
 *   connect <port>                      every TLS connection goes to 127.0.0.1:<port> (names kept)
 *   cfg <account> <app> <token>         EpicCloudIo identity
 *   retry <attempts> <base_ms> <cap_ms>
 *   cancel | reset                      set / clear the cancel flag
 *   list                                epic_cloud_list (keeps the listing)
 *   parse <file>                        epic_cloud_parse_listing of a file (keeps the listing)
 *   download <index> <save> <work> <backup>
 *   upload <save> <now> <folder> <include> <exclude>
 *   state <dir> <include> <exclude>
 *   resolve <value> <prefix> <install> <account> <user>
 *   link <url> | name <utc> | pname <name> | zlib <in> <out> | filter <include> <exclude> <name>
 *   decide <files> <digest hex|-> <latest> <remote name|-> <base digest|-> <base manifest|-> */
#include "epic_cloud.h"
#include "steam_transport.h"
#include "memory_budget.h"
#include "net_platform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* app_paths.c (directory listing for the scans) reports runtime stages; not part of these tests. */
#include "diagnostics.h"
void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;}

static atomic_int cancel_flag;
static EpicCloudIo io;
static EpicCloudListing *listing;
static uint64_t progress_calls,progress_done,progress_total;
static void progress(void *ctx,uint64_t done,uint64_t total){(void)ctx;++progress_calls;progress_done=done;progress_total=total;}
static const char *arg(const char *s){return strcmp(s,"-")?s:NULL;}
static void hex(const unsigned char *p,size_t n,char *out){for(size_t i=0;i<n;++i)snprintf(out+2*i,3,"%02x",p[i]);out[2*n]=0;}
static int unhex(const char *s,unsigned char out[20]){if(!s||strlen(s)!=40)return -1;for(int i=0;i<20;++i){unsigned v;if(sscanf(s+2*i,"%2x",&v)!=1)return -1;out[i]=(unsigned char)v;}return 0;}
static void json_str(const char *s){putchar('"');for(;s&&*s;++s){unsigned char c=(unsigned char)*s;if(c=='"'||c=='\\')printf("\\%c",c);else if(c<32)printf("\\u%04x",c);else putchar(c);}putchar('"');}
static void status_json(const EpicCloudStatus *st){printf("\"stage\":%d,\"http\":%d,\"attempts\":%u,\"retry_after\":%u",st->stage,st->http_status,st->attempts,st->retry_after);}
static void print_listing(int rc){
 printf("{\"rc\":%d,\"manifests\":[",rc);
 for(size_t i=0;i<epic_cloud_manifest_count(listing);++i){EpicCloudManifest m;epic_cloud_manifest_at(listing,i,&m);printf("%s{\"name\":",i?",":"");json_str(m.name);printf(",\"build\":%lld,\"modified\":%lld}",(long long)m.build_time,(long long)m.last_modified);}
 printf("],\"chunks\":%zu,\"skipped\":%u",epic_cloud_chunk_count(listing),epic_cloud_skipped(listing));
}
static void transfer_json(const EpicCloudTransfer *t){char d[41];hex(t->digest,20,d);printf("\"files\":%u,\"chunks\":%u,\"fetches\":%u,\"backed_up\":%u,\"bytes\":%llu,\"digest\":\"%s\",\"manifest\":",t->files,t->chunks,t->fetches,t->backed_up,(unsigned long long)t->bytes,d);json_str(t->manifest);printf(",\"build\":%lld",(long long)t->build_time);}
static unsigned char *load(const char *path,size_t *n){FILE *f=fopen(path,"rb");if(!f)return NULL;fseek(f,0,SEEK_END);long s=ftell(f);fseek(f,0,SEEK_SET);unsigned char *p=malloc((size_t)s+1);if(p&&fread(p,1,(size_t)s,f)!=(size_t)s){free(p);p=NULL;}fclose(f);*n=(size_t)s;return p;}
static void check_memory(void){MemoryStats m;memory_stats(&m);printf(",\"mem\":%llu}\n",(unsigned long long)m.current);}
int main(int argc,char **argv){
 atomic_init(&cancel_flag,0);if(np_init()){printf("{\"error\":\"np_init\"}\n");return 2;}
 memset(&io,0,sizeof(io));epic_cloud_transport_https(&io.transport,&cancel_flag);io.cancelled=&cancel_flag;io.retry_base_ms=1;io.retry_cap_ms=50;io.progress=progress;
 for(int i=1;i<argc;){
  const char *op=argv[i++];
#define NEED(k) if(i+(k)>argc){printf("{\"error\":\"args %s\"}\n",op);return 2;}
  if(!strcmp(op,"connect")){NEED(1)steam_test_connect_override("127.0.0.1",(unsigned)atoi(argv[i++]));continue;}
  if(!strcmp(op,"cfg")){NEED(3)io.account_id=arg(argv[i]);io.app_name=arg(argv[i+1]);io.access_token=arg(argv[i+2]);i+=3;continue;}
  if(!strcmp(op,"retry")){NEED(3)io.attempts=(unsigned)atoi(argv[i]);io.retry_base_ms=(unsigned)atoi(argv[i+1]);io.retry_cap_ms=(unsigned)atoi(argv[i+2]);i+=3;continue;}
  if(!strcmp(op,"cancel")){atomic_store(&cancel_flag,1);continue;}
  if(!strcmp(op,"reset")){atomic_store(&cancel_flag,0);continue;}
  if(!strcmp(op,"list")){epic_cloud_listing_free(listing);listing=NULL;EpicCloudStatus st;int rc=epic_cloud_list(&io,&listing,&st);print_listing(rc);putchar(',');status_json(&st);check_memory();continue;}
  if(!strcmp(op,"parse")){NEED(1)size_t n=0;unsigned char *p=load(argv[i++],&n);epic_cloud_listing_free(listing);listing=NULL;int rc=epic_cloud_parse_listing((const char *)p,n,io.account_id,io.app_name,&listing);free(p);print_listing(rc);
   const char *probe[]={"manifests/2024.01.02-03.04.05.manifest","ChunksV4/07/0000000000000001_00000000000000000000000000000001.chunk"};printf(",\"links\":[");for(int k=0;k<2;++k){printf(k?",":"");json_str(epic_cloud_link(listing,probe[k]));}printf("]");check_memory();continue;}
  if(!strcmp(op,"download")){NEED(4)EpicCloudStatus st;EpicCloudTransfer t;progress_calls=0;int rc=epic_cloud_download(&io,listing,(size_t)strtoull(argv[i],NULL,10),arg(argv[i+1]),arg(argv[i+2]),arg(argv[i+3]),&t,&st);i+=4;
   printf("{\"rc\":%d,",rc);status_json(&st);putchar(',');transfer_json(&t);printf(",\"progress\":%llu",(unsigned long long)progress_calls);check_memory();continue;}
  if(!strcmp(op,"upload")){NEED(5)EpicCloudStatus st;EpicCloudTransfer t;EpicCloudFilter f={arg(argv[i+3]),arg(argv[i+4])};progress_calls=0;
   int rc=epic_cloud_upload(&io,arg(argv[i]),&f,arg(argv[i+2]),(int64_t)strtoll(argv[i+1],NULL,10),&t,&st);i+=5;
   printf("{\"rc\":%d,",rc);status_json(&st);putchar(',');transfer_json(&t);printf(",\"progress\":%llu,\"progress_done\":%llu,\"progress_total\":%llu",(unsigned long long)progress_calls,(unsigned long long)progress_done,(unsigned long long)progress_total);check_memory();continue;}
  if(!strcmp(op,"state")){NEED(3)EpicCloudFilter f={arg(argv[i+1]),arg(argv[i+2])};EpicCloudLocalState s;int rc=epic_cloud_local_state(arg(argv[i]),&f,&s);i+=3;char d[41];hex(s.digest,20,d);
   printf("{\"rc\":%d,\"files\":%u,\"bytes\":%llu,\"latest\":%lld,\"digest\":\"%s\"",rc,s.files,(unsigned long long)s.bytes,(long long)s.latest_mtime,d);check_memory();continue;}
  if(!strcmp(op,"resolve")){NEED(5)EpicCloudPathVars v={arg(argv[i+1]),arg(argv[i+2]),arg(argv[i+3]),arg(argv[i+4])};char out[EPIC_CLOUD_PATH_MAX];int rc=epic_cloud_resolve_folder(arg(argv[i]),&v,out,sizeof(out));i+=5;
   printf("{\"rc\":%d,\"path\":",rc);json_str(out);check_memory();continue;}
  if(!strcmp(op,"link")){NEED(1)char host[256],path[EPIC_CLOUD_LINK_MAX];int rc=epic_cloud_parse_link(arg(argv[i++]),host,sizeof(host),path,sizeof(path));printf("{\"rc\":%d,\"host\":",rc);json_str(host);printf(",\"path\":");json_str(path);check_memory();continue;}
  if(!strcmp(op,"name")){NEED(1)char n[EPIC_CLOUD_NAME_MAX];int rc=epic_cloud_manifest_name((int64_t)strtoll(argv[i++],NULL,10),n);printf("{\"rc\":%d,\"name\":",rc);json_str(n);check_memory();continue;}
  if(!strcmp(op,"pname")){NEED(1)int64_t t=-7;int rc=epic_cloud_parse_manifest_name(arg(argv[i++]),&t);printf("{\"rc\":%d,\"utc\":%lld",rc,(long long)t);check_memory();continue;}
  if(!strcmp(op,"zlib")){NEED(2)size_t n=0;unsigned char *p=load(argv[i],&n);size_t cap=n+n/7+64;unsigned char *o=malloc(cap);size_t z=epic_cloud_zlib(p,n,o,cap);size_t tight=n?epic_cloud_zlib(p,n,o,z?z-1:0):0;
   FILE *f=fopen(argv[i+1],"wb");if(f){fwrite(o,1,z,f);fclose(f);}free(p);free(o);i+=2;printf("{\"size\":%zu,\"short\":%zu",z,tight);check_memory();continue;}
  if(!strcmp(op,"filter")){NEED(3)EpicCloudFilter f={arg(argv[i]),arg(argv[i+1])};int r=epic_cloud_filter_match(&f,argv[i+2]);i+=3;printf("{\"match\":%d",r);check_memory();continue;}
  if(!strcmp(op,"decide")){NEED(6)EpicCloudLocalState l;memset(&l,0,sizeof(l));l.files=(uint32_t)atoi(argv[i]);if(arg(argv[i+1]))unhex(argv[i+1],l.digest);l.latest_mtime=strtoll(argv[i+2],NULL,10);
   EpicCloudManifest m={arg(argv[i+3]),0,-1};int has_remote=m.name!=NULL;if(has_remote&&epic_cloud_parse_manifest_name(m.name,&m.build_time)){printf("{\"error\":\"remote\"}\n");return 2;}
   EpicCloudBaseline b;memset(&b,0,sizeof(b));if(arg(argv[i+4])){b.valid=1;unhex(argv[i+4],b.digest);snprintf(b.manifest,sizeof(b.manifest),"%s",argv[i+5]);}
   EpicCloudDecision d;int rc=epic_cloud_decide(&l,has_remote?&m:NULL,&b,&d);i+=6;
   printf("{\"rc\":%d,\"verdict\":%d,\"age\":%d,\"local_changed\":%d,\"remote_changed\":%d",rc,d.verdict,d.age,d.local_changed,d.remote_changed);check_memory();continue;}
  if(!strcmp(op,"errors")){printf("{\"names\":[");for(int k=0;k<=EPIC_CLOUD_E_COUNT;++k){printf(k?",":"");json_str(epic_cloud_error_name(k));}printf("]");check_memory();continue;}
  printf("{\"error\":\"op %s\"}\n",op);return 2;
 }
 epic_cloud_listing_free(listing);MemoryStats m;memory_stats(&m);printf("{\"memory_current\":%llu}\n",(unsigned long long)m.current);return 0;
}
