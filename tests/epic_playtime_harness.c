/* SPDX-License-Identifier: GPL-3.0-or-later
 * ASan/UBSan harness for src/epic_playtime.c with a scripted fake transport (no network).
 *   epic_playtime_harness <op> [args]... ; one JSON line per op, the last line is {"memory_current":N}.
 *   dir <path> | reset | transport | notransport | respond <status> <file|-> | rcnext <code>
 *   parseall <file> <account|-> | parseone <file> <account|-> <artifact> | iso <unix> | body <machine> <app> <start> <end>
 *   begin <id> <app> <account|-> <session> <now> | end <session> <id> <start> <end> <now> | info <now>
 *   flush <token> <account> <now> | after <token> <account>
 *   publish <account> <id:sec,...|-> | lookup <id> | apply <id,...> | forget <account|-> | load | revision
 *   lib <name:id,...> | hookfetch <token> <account> | hookids (ids from the lib spec, as epic_library_assign_ids would) */
#include "epic_playtime.h"
#include "memory_budget.h"
#include "steam_transport.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static unsigned long long mem(void){MemoryStats s;memory_stats(&s);return (unsigned long long)s.current;}
static void str(const char *s){putchar('"');for(const unsigned char *p=(const unsigned char *)s;*p;++p){if(*p=='"'||*p=='\\')printf("\\%c",*p);else if(*p<0x20)printf("\\u%04x",*p);else putchar(*p);}putchar('"');}
static char *slurp(const char *path,size_t *n){if(!strcmp(path,"-")){*n=0;char *p=malloc(1);*p=0;return p;}FILE *f=fopen(path,"rb");if(!f)exit(2);fseek(f,0,SEEK_END);long size=ftell(f);fseek(f,0,SEEK_SET);char *p=malloc(size>0?(size_t)size+1:1);
 if(!p||(size>0&&fread(p,1,(size_t)size,f)!=(size_t)size))exit(2);fclose(f);*n=(size_t)size;p[*n]=0;return p;}
static const char *arg(const char *s){return strcmp(s,"-")?s:NULL;}
static struct {int status,rc;char *body;size_t size;} script[32];static unsigned scripted,served;
static int fake_send(void *ctx,const EpicCloudRequest *q,unsigned char **body,size_t *size,int *status,unsigned *retry){
 (void)ctx;*retry=0;printf("{\"op\":\"request\",\"method\":%d,\"host\":",q->method);str(q->host);printf(",\"path\":");str(q->path);
 printf(",\"auth\":");str(q->authorization?q->authorization:"");printf(",\"type\":");str(q->content_type?q->content_type:"");
 printf(",\"body\":");char tmp[1024];size_t n=q->body_size<sizeof(tmp)-1?q->body_size:sizeof(tmp)-1;if(n)memcpy(tmp,q->body,n);tmp[n]=0;str(tmp);printf(",\"limit\":%zu}\n",q->response_limit);
 if(served>=scripted)return STEAM_IO_ERROR;
 unsigned k=served++;if(script[k].rc)return script[k].rc;
 unsigned char *b=memory_alloc(script[k].size+1);if(!b)return STEAM_IO_LIMIT;if(script[k].size)memcpy(b,script[k].body,script[k].size);b[script[k].size]=0;
 *body=b;*size=script[k].size;*status=script[k].status;return 0;
}
static void fake_make(EpicCloudTransport *t,atomic_int *c){(void)c;t->send=fake_send;t->ctx=NULL;}
static int visit(void *ctx,const char *a,uint32_t s){(void)ctx;printf("{\"op\":\"record\",\"artifact\":");str(a);printf(",\"seconds\":%u}\n",s);return 0;}
static EpicLibrary lib;static uint32_t lib_ids[64];
int main(int argc,char **argv){
 char dir[1024]="";atomic_int cancel;atomic_init(&cancel,0);
 for(int i=1;i<argc;++i){const char *op=argv[i];
  if(!strcmp(op,"dir")){snprintf(dir,sizeof(dir),"%s",argv[++i]);printf("{\"op\":\"dir\"}\n");}
  else if(!strcmp(op,"reset")){epic_playtime_test_reset();printf("{\"op\":\"reset\"}\n");}
  else if(!strcmp(op,"transport")){epic_playtime_set_transport(fake_make);printf("{\"op\":\"transport\"}\n");}
  else if(!strcmp(op,"notransport")){epic_playtime_set_transport(NULL);printf("{\"op\":\"notransport\"}\n");}
  else if(!strcmp(op,"respond")){int st=atoi(argv[++i]);size_t n;char *b=slurp(argv[++i],&n);script[scripted].status=st;script[scripted].body=b;script[scripted].size=n;++scripted;printf("{\"op\":\"respond\"}\n");}
  else if(!strcmp(op,"rcnext")){script[scripted].rc=atoi(argv[++i]);++scripted;printf("{\"op\":\"rcnext\"}\n");}
  else if(!strcmp(op,"parseall")){size_t n;char *b=slurp(argv[i+1],&n);int rc=epic_playtime_parse_all(b,n,arg(argv[i+2]),visit,NULL);i+=2;free(b);printf("{\"op\":\"parseall\",\"rc\":%d}\n",rc);}
  else if(!strcmp(op,"parseone")){size_t n;char *b=slurp(argv[i+1],&n);uint32_t s=0;int rc=epic_playtime_parse_one(b,n,arg(argv[i+2]),argv[i+3],&s);i+=3;free(b);printf("{\"op\":\"parseone\",\"rc\":%d,\"seconds\":%u}\n",rc,s);}
  else if(!strcmp(op,"iso")){char o[32]="";int rc=epic_playtime_iso8601(strtoull(argv[++i],NULL,10),o);printf("{\"op\":\"iso\",\"rc\":%d,\"text\":",rc);str(rc?"":o);printf("}\n");}
  else if(!strcmp(op,"body")){char o[512]="";int rc=epic_playtime_body(argv[i+1],argv[i+2],strtoull(argv[i+3],NULL,10),strtoull(argv[i+4],NULL,10),o,sizeof(o));i+=4;printf("{\"op\":\"body\",\"rc\":%d,\"text\":",rc);str(rc<0?"":o);printf("}\n");}
  else if(!strcmp(op,"begin")){int rc=epic_playtime_begin(dir,(uint32_t)strtoul(argv[i+1],NULL,0),argv[i+2],arg(argv[i+3]),argv[i+4],strtoull(argv[i+5],NULL,10));i+=5;printf("{\"op\":\"begin\",\"rc\":%d}\n",rc);}
  else if(!strcmp(op,"end")){int rc=epic_playtime_end(dir,argv[i+1],(uint32_t)strtoul(argv[i+2],NULL,0),strtoull(argv[i+3],NULL,10),strtoull(argv[i+4],NULL,10),strtoull(argv[i+5],NULL,10));i+=5;printf("{\"op\":\"end\",\"rc\":%d}\n",rc);}
  else if(!strcmp(op,"info")){EpicPlaytimeQueueInfo q;int rc=epic_playtime_queue_info(dir,strtoull(argv[++i],NULL,10),&q);printf("{\"op\":\"info\",\"rc\":%d,\"open\":%u,\"closed\":%u}\n",rc,q.open,q.closed);}
  else if(!strcmp(op,"flush")){EpicPlaytimeRequest r={dir,argv[i+1],argv[i+2],&cancel,strtoull(argv[i+3],NULL,10)};i+=3;EpicPlaytimeFlush f;int rc=epic_playtime_flush(&r,&f);
   printf("{\"op\":\"flush\",\"rc\":%d,\"sent\":%u,\"rejected\":%u,\"kept\":%u,\"updated\":%u,\"status\":%d}\n",rc,f.sent,f.rejected,f.kept,f.updated,f.status);}
  else if(!strcmp(op,"after")){int rc=epic_playtime_after_session(dir,argv[i+1],argv[i+2],&cancel);i+=2;printf("{\"op\":\"after\",\"rc\":%d}\n",rc);}
  else if(!strcmp(op,"publish")){const char *acc=argv[++i];const char *spec=argv[++i];uint32_t ids[64],secs[64];unsigned n=0;
   if(strcmp(spec,"-"))for(const char *p=spec;*p&&n<64;){ids[n]=(uint32_t)strtoul(p,(char **)&p,0);if(*p==':')++p;secs[n++]=(uint32_t)strtoul(p,(char **)&p,10);if(*p==',')++p;}
   if(dir[0])epic_playtime_set_dir(dir);int rc=epic_playtime_publish(acc,ids,secs,n,1000);printf("{\"op\":\"publish\",\"rc\":%d}\n",rc);}
  else if(!strcmp(op,"lookup")){uint32_t s=0;int k=epic_playtime_lookup((uint32_t)strtoul(argv[++i],NULL,0),&s);printf("{\"op\":\"lookup\",\"known\":%d,\"seconds\":%u}\n",k,s);}
  else if(!strcmp(op,"apply")){ContractApp apps[16];memset(apps,0,sizeof(apps));unsigned n=0;for(const char *p=argv[++i];*p&&n<16;){apps[n].appid=(uint32_t)strtoul(p,(char **)&p,0);apps[n].has_playtime=1;apps[n].playtime_minutes=999;++n;if(*p==',')++p;}
   if(dir[0])epic_playtime_set_dir(dir);unsigned k=epic_playtime_apply(apps,n);printf("{\"op\":\"apply\",\"known\":%u,\"apps\":[",k);
   for(unsigned j=0;j<n;++j)printf("%s[%u,%d,%u]",j?",":"",apps[j].appid,apps[j].has_playtime,apps[j].playtime_minutes);printf("]}\n");}
  else if(!strcmp(op,"forget")){if(dir[0])epic_playtime_set_dir(dir);epic_playtime_forget(arg(argv[++i]));printf("{\"op\":\"forget\"}\n");}
  else if(!strcmp(op,"load")){int rc=epic_playtime_table_load(dir);printf("{\"op\":\"load\",\"rc\":%d,\"errno\":%d}\n",rc,rc<0?errno:0);}
  else if(!strcmp(op,"revision")){printf("{\"op\":\"revision\",\"value\":%u}\n",epic_playtime_revision());}
  else if(!strcmp(op,"lib")){free(lib.games);memset(&lib,0,sizeof(lib));lib.games=calloc(64,sizeof(EpicGame));lib.capacity=64;
   for(const char *p=argv[++i];*p&&lib.count<64;){const char *c=strchr(p,':');size_t k=(size_t)(c-p);memcpy(lib.games[lib.count].app_name,p,k);lib.games[lib.count].app_name[k]=0;p=c+1;
    lib_ids[lib.count++]=(uint32_t)strtoul(p,(char **)&p,0);if(*p==',')++p;}printf("{\"op\":\"lib\",\"count\":%u}\n",lib.count);}
  else if(!strcmp(op,"hookfetch")){EpicLibraryRequest r={.token=argv[i+1],.account_id=argv[i+2],.cancel=&cancel,.catalog_dir=dir[0]?dir:NULL};i+=2;
   epic_playtime_library_hook(EPIC_LIBRARY_PLAYTIME_FETCH,&r,&lib);printf("{\"op\":\"hookfetch\"}\n");}
  else if(!strcmp(op,"hookids")){for(unsigned j=0;j<lib.count;++j)lib.games[j].id=lib_ids[j];epic_playtime_library_hook(EPIC_LIBRARY_PLAYTIME_IDS,NULL,&lib);printf("{\"op\":\"hookids\"}\n");}
  else{fprintf(stderr,"unknown op %s\n",op);return 2;}
  fflush(stdout);
 }
 free(lib.games);for(unsigned k=0;k<scripted;++k)free(script[k].body);
 epic_playtime_test_reset();printf("{\"memory_current\":%llu}\n",mem());return 0;
}
