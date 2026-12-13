/* SPDX-License-Identifier: GPL-3.0-or-later
 * ASan/UBSan harness for the Steam CDN client against a local fake TLS server.
 *   steam_cdn_harness <vhost> <port> <connect_ms> <header_ms> <body_ms> <op>...
 * ops (one JSON line each):
 *   get:<limit>:<path>          steam_cdn_get
 *   into:<capacity>:<path>      steam_cdn_get_into
 *   chunk:<case file>:<path>    steam_cdn_get_into + steam_chunk_process (case format of steam_chunk_harness.c)
 *   cancel:<ms>                 the next op is cancelled <ms> after it starts (0 = before it starts)
 *   reset                       clear the cancel flag
 *   recreate                    destroy and create the client (stats restart)
 *   paths                       path builders
 *   create:<host>:<vhost>       steam_cdn_create validation only
 * Finally: client stats, then the managed memory counter after destroy. */
#include "steam_cdn.h"
#include "steam_crypto.h"
#include "memory_budget.h"
#include "net_platform.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
void steam_cdn_test_configure(SteamCdn *c,unsigned port,unsigned connect_ms,unsigned header_ms,unsigned body_ms);
static atomic_int cancel_flag;
static unsigned cancel_ms;static int cancel_armed;
static void *canceller(void *arg){(void)arg;usleep(cancel_ms*1000u);atomic_store(&cancel_flag,1);return NULL;}
static void sha_hex(const unsigned char *p,size_t n,char out[41]){unsigned char d[20];if(steam_sha1(p,n,d)){strcpy(out,"error");return;}steam_hex(d,20,out);}
static uint32_t rd32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static unsigned char *load(const char *path,size_t *size){
 FILE *f=fopen(path,"rb");if(!f)return NULL;fseek(f,0,SEEK_END);long n=ftell(f);fseek(f,0,SEEK_SET);
 unsigned char *p=malloc(n>0?(size_t)n:1);if(p&&n>0&&fread(p,1,(size_t)n,f)!=(size_t)n){free(p);p=NULL;}fclose(f);*size=(size_t)(n>0?n:0);return p;
}
static SteamCdn *make(const char *vhost,unsigned port,unsigned connect_ms,unsigned header_ms,unsigned body_ms){
 SteamCdnServer s;memset(&s,0,sizeof(s));snprintf(s.host,sizeof(s.host),"cache.invalid");snprintf(s.vhost,sizeof(s.vhost),"%s",vhost);s.https=1;
 SteamCdn *c=steam_cdn_create(&s,&cancel_flag);if(c)steam_cdn_test_configure(c,port,connect_ms,header_ms,body_ms);return c;
}
static void op_get(SteamCdn *c,int into,size_t limit,const char *path){
 unsigned char *body=NULL,*buffer=into?malloc(limit?limit:1):NULL;size_t size=7;int status=-1;
 uint64_t start=np_milliseconds();
 int rc=into?steam_cdn_get_into(c,path,buffer,limit,&size,&status):steam_cdn_get(c,path,limit,&body,&size,&status);
 uint64_t elapsed=np_milliseconds()-start;
 char sha[41]="";const unsigned char *data=into?buffer:body;if(!rc&&data)sha_hex(data,size,sha);
 printf("{\"op\":\"%s\",\"rc\":%d,\"status\":%d,\"size\":%zu,\"sha\":\"%s\",\"null_body\":%d,\"retry_after\":%u,\"ms\":%llu}\n",
        into?"into":"get",rc,status,size,sha,into?0:body==NULL,steam_cdn_retry_after(c),(unsigned long long)elapsed);
 memory_free(body);free(buffer);
}
static void op_chunk(SteamCdn *c,const char *case_path,const char *path){
 size_t n;unsigned char *file=load(case_path,&n);if(!file||n<64){free(file);printf("{\"error\":\"case\"}\n");return;}
 SteamChunkRef ref;memset(&ref,0,sizeof(ref));memcpy(ref.sha,file+32,20);ref.checksum=rd32(file+52);ref.size_original=rd32(file+56);ref.size_compressed=rd32(file+60);
 unsigned char *buffer=malloc(ref.size_compressed),*scratch=malloc(ref.size_compressed),*out=malloc(ref.size_original);
 size_t size=0;int status=0,rc=steam_cdn_get_into(c,path,buffer,ref.size_compressed,&size,&status),chunk=1;char sha[41]="";
 if(!rc&&status==200){chunk=steam_chunk_process(buffer,size,file,&ref,scratch,out);if(!chunk)sha_hex(out,ref.size_original,sha);}
 printf("{\"op\":\"chunk\",\"rc\":%d,\"status\":%d,\"chunk\":%d,\"sha\":\"%s\"}\n",rc,status,chunk,sha);
 free(file);free(buffer);free(scratch);free(out);
}
static void op_paths(void){
 char a[160],b[160],c[160],d[16];unsigned char sha[20];for(int i=0;i<20;++i)sha[i]=(unsigned char)(i*13+1);
 int ra=steam_cdn_manifest_path(440,1118032470228587934ull,18446744073709551615ull,a,sizeof(a));
 int rb=steam_cdn_manifest_path(440,1118032470228587934ull,0,b,sizeof(b));
 int rc=steam_cdn_chunk_path(4294967295u,sha,c,sizeof(c));
 errno=0;int rd=steam_cdn_chunk_path(1,sha,d,sizeof(d));int ed=errno;
 int re=steam_cdn_manifest_path(0,1,1,a+150,10),rf=steam_cdn_manifest_path(1,0,1,a+150,10),rg=steam_cdn_chunk_path(1,NULL,a+150,10);
 printf("{\"op\":\"paths\",\"manifest\":\"%s\",\"manifest_rc\":%d,\"plain\":\"%s\",\"plain_rc\":%d,\"chunk\":\"%s\",\"chunk_rc\":%d,\"short_rc\":%d,\"short_errno\":%d,\"short\":\"%s\",\"invalid\":[%d,%d,%d]}\n",
        a,ra,b,rb,c,rc,rd,ed==ENAMETOOLONG,d,re,rf,rg);
}
static void op_create(const char *spec){
 char host[200]="",vhost[200]="";const char *colon=strchr(spec,':');
 if(colon){snprintf(host,sizeof(host),"%.*s",(int)(colon-spec),spec);snprintf(vhost,sizeof(vhost),"%s",colon+1);}
 SteamCdnServer s;memset(&s,0,sizeof(s));memcpy(s.host,host,strlen(host)>127?127:strlen(host));memcpy(s.vhost,vhost,strlen(vhost)>127?127:strlen(vhost));
 if(strlen(vhost)>127)memset(s.vhost,'a',128); /* unterminated field */
 SteamCdn *c=steam_cdn_create(&s,&cancel_flag);printf("{\"op\":\"create\",\"created\":%d}\n",c!=NULL);steam_cdn_destroy(c);
}
int main(int argc,char **argv){
 if(argc<6)return 2;
 unsigned port=(unsigned)atoi(argv[2]),connect_ms=(unsigned)atoi(argv[3]),header_ms=(unsigned)atoi(argv[4]),body_ms=(unsigned)atoi(argv[5]);
 atomic_init(&cancel_flag,0);
 if(np_init()){printf("{\"error\":\"np_init\"}\n");return 2;}
 SteamCdn *c=make(argv[1],port,connect_ms,header_ms,body_ms);if(!c){printf("{\"error\":\"create\"}\n");return 2;}
 for(int i=6;i<argc;++i){
  char *op=argv[i];pthread_t thread;int threaded=0;
  if(!strncmp(op,"cancel:",7)){cancel_ms=(unsigned)atoi(op+7);cancel_armed=1;if(!cancel_ms){atomic_store(&cancel_flag,1);cancel_armed=0;}continue;}
  if(!strcmp(op,"reset")){atomic_store(&cancel_flag,0);continue;}
  if(!strcmp(op,"recreate")){steam_cdn_destroy(c);c=make(argv[1],port,connect_ms,header_ms,body_ms);if(!c)return 2;continue;}
  if(!strcmp(op,"paths")){op_paths();continue;}
  if(!strncmp(op,"create:",7)){op_create(op+7);continue;}
  if(cancel_armed){cancel_armed=0;threaded=!pthread_create(&thread,NULL,canceller,NULL);}
  char *a=strchr(op,':'),*b=a?strchr(a+1,':'):NULL;if(!a||!b){printf("{\"error\":\"op\"}\n");return 2;}*a=0;*b=0;
  if(!strcmp(op,"get"))op_get(c,0,(size_t)strtoull(a+1,NULL,10),b+1);
  else if(!strcmp(op,"probe")){
   uint64_t start=np_milliseconds();uint32_t rate=steam_cdn_probe(c,b+1,(unsigned)strtoul(a+1,NULL,10));
   printf("{\"op\":\"probe\",\"rate\":%u,\"ms\":%llu}\n",rate,(unsigned long long)(np_milliseconds()-start));
  }
  else if(!strcmp(op,"into"))op_get(c,1,(size_t)strtoull(a+1,NULL,10),b+1);
  else if(!strcmp(op,"chunk"))op_chunk(c,a+1,b+1);
  else{printf("{\"error\":\"op\"}\n");return 2;}
  if(threaded)pthread_join(thread,NULL);
 }
 SteamCdnStats s;steam_cdn_stats(c,&s);
 printf("{\"connections\":%llu,\"requests\":%llu,\"reconnects\":%llu,\"body_bytes\":%llu}\n",(unsigned long long)s.connections,(unsigned long long)s.requests,(unsigned long long)s.reconnects,(unsigned long long)s.body_bytes);
 steam_cdn_destroy(c);MemoryStats m;memory_stats(&m);printf("{\"memory_current\":%llu}\n",(unsigned long long)m.current);
 return 0;
}
