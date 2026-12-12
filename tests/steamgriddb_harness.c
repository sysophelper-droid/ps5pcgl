/* SPDX-License-Identifier: GPL-3.0-or-later
 * ASan/UBSan harness for the SteamGridDB client (src/steamgriddb.c) against a local fake TLS server.
 *   steamgriddb_harness <op> [args]... ; ops (one JSON line each, "mem" = managed memory counter after the op):
 *   connect <port>              steam_test_connect_override("127.0.0.1",port) (pinned hosts keep SNI/verification)
 *   parse <file> <capacity>     sgdb_parse_grids on the file bytes (not NUL-terminated copy)
 *   url <thumb> <url>           sgdb_url_valid
 *   key <key>                   sgdb_key_valid
 *   grids <key> <appid> <cap>   sgdb_grids
 *   fetch <limit> <url>         sgdb_fetch (size + first 8 bytes hex)
 *   cancel | reset              set / clear the cancel flag passed to the next ops
 *   cancelafter <ms>            the flag is set <ms> after the next op starts
 *   keysave <dir> <key> | keyload <dir> | keyremove <dir>
 *   nullcancel                  pass NULL as the cancel flag to the next ops
 * Title search (2026-10-29, src/sgdb_match.c):
 *   psearch <file> <cap>        sgdb_parse_search          search <key> <query> <cap>   sgdb_search (+ retry_after)
 *   gridsgame <key> <game> <cap> sgdb_grids_game           find <key> <title> <strict> <cap> <wait_ms>  sgdb_find
 *   norm <title>                sgdb_normalize             pick <strict> <title> <name>... --   sgdb_match_pick
 *   top <score>... --           sgdb_top_grid              gate <wait_ms> | leave <rc> <retry>  the request gate (ms taken)
 *   gatereset                   sgdb_gate_reset
 *   mcodec <file> <out>         decode + encode again      mput <dir> <id> <state> <applied> <game> <checked> <url|->
 *   mget <dir> <id> | mclear <dir> | mreset                the match store
 *   mfill <dir> <first> <n> <checked0>   puts n MISSING entries (ids first.., checked checked0+i) */
#include "steamgriddb.h"
#include "sgdb_match.h"
#include "net_platform.h"
#include "steam_transport.h"
#include "memory_budget.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
static atomic_int cancel_flag;static unsigned cancel_ms;static int cancel_armed,null_cancel;
static void *canceller(void *arg){(void)arg;usleep(cancel_ms*1000u);atomic_store(&cancel_flag,1);return NULL;}
static unsigned long long mem(void){MemoryStats s;memory_stats(&s);return (unsigned long long)s.current;}
static pthread_t arm(int *armed){*armed=0;pthread_t t;memset(&t,0,sizeof(t));if(cancel_armed){cancel_armed=0;if(!pthread_create(&t,NULL,canceller,NULL))*armed=1;}return t;}
static void grids_json(const SgdbGrid *g,unsigned n){printf("[");for(unsigned i=0;i<n;++i)printf("%s{\"id\":%u,\"score\":%d,\"width\":%u,\"height\":%u,\"png\":%u,\"url\":\"%s\",\"thumb\":\"%s\"}",i?",":"",g[i].id,(int)g[i].score,g[i].width,g[i].height,g[i].png,g[i].url,g[i].thumb);printf("]");}
/* JSON string of UTF-8 bytes (\\u escapes for control bytes, quotes and backslashes). */
static void jstr(const char *t){putchar('"');for(const unsigned char *p=(const unsigned char *)t;*p;++p){if(*p=='"'||*p=='\\')printf("\\%c",*p);else if(*p<0x20)printf("\\u%04x",*p);else putchar(*p);}putchar('"');}
static void games_json(const SgdbGame *g,unsigned n){printf("[");for(unsigned i=0;i<n;++i){printf("%s{\"id\":%u,\"name\":",i?",":"",g[i].id);jstr(g[i].name);printf("}");}printf("]");}
static void match_json(const SgdbMatch *m){char url[SGDB_URL_MAX]="";(void)sgdb_match_url(m,url);printf("{\"id\":%u,\"game\":%u,\"checked\":%u,\"state\":%u,\"applied\":%u,\"url\":\"%s\"}",m->id,m->game,m->checked,m->state,m->applied,url);}
static unsigned char *slurp(const char *path,long *n){FILE *f=fopen(path,"rb");if(!f)return NULL;fseek(f,0,SEEK_END);*n=ftell(f);fseek(f,0,SEEK_SET);unsigned char *p=malloc(*n>0?(size_t)*n:1);if(p&&*n>0&&fread(p,1,(size_t)*n,f)!=(size_t)*n){free(p);p=NULL;}fclose(f);return p;}
int main(int argc,char **argv){
 atomic_init(&cancel_flag,0);
 for(int i=1;i<argc;++i){const char *op=argv[i];
  if(!strcmp(op,"connect")&&i+1<argc){steam_test_connect_override("127.0.0.1",(unsigned)atoi(argv[++i]));printf("{\"op\":\"connect\"}\n");}
  else if(!strcmp(op,"cancel")){atomic_store(&cancel_flag,1);printf("{\"op\":\"cancel\"}\n");}
  else if(!strcmp(op,"reset")){atomic_store(&cancel_flag,0);null_cancel=0;printf("{\"op\":\"reset\"}\n");}
  else if(!strcmp(op,"nullcancel")){null_cancel=1;printf("{\"op\":\"nullcancel\"}\n");}
  else if(!strcmp(op,"cancelafter")&&i+1<argc){cancel_ms=(unsigned)atoi(argv[++i]);cancel_armed=1;printf("{\"op\":\"cancelafter\"}\n");}
  else if(!strcmp(op,"key")&&i+1<argc){printf("{\"op\":\"key\",\"valid\":%d}\n",sgdb_key_valid(argv[++i]));}
  else if(!strcmp(op,"url")&&i+2<argc){int thumb=atoi(argv[i+1]);printf("{\"op\":\"url\",\"valid\":%d}\n",sgdb_url_valid(argv[i+2],thumb));i+=2;}
  else if(!strcmp(op,"parse")&&i+2<argc){
   FILE *f=fopen(argv[i+1],"rb");if(!f)return 2;fseek(f,0,SEEK_END);long n=ftell(f);fseek(f,0,SEEK_SET);char *p=malloc(n>0?(size_t)n:1);
   if(!p||(n>0&&fread(p,1,(size_t)n,f)!=(size_t)n))return 2;fclose(f);unsigned cap=(unsigned)atoi(argv[i+2]),count=99;SgdbGrid *g=cap?calloc(cap,sizeof(*g)):NULL;
   int rc=sgdb_parse_grids(p,(size_t)n,g,cap,&count);printf("{\"op\":\"parse\",\"rc\":%d,\"count\":%u,\"grids\":",rc,count);grids_json(g,rc?0:count);printf(",\"mem\":%llu}\n",mem());free(g);free(p);i+=2;}
  else if(!strcmp(op,"grids")&&i+3<argc){
   unsigned cap=(unsigned)atoi(argv[i+3]),count=99;SgdbGrid *g=cap?calloc(cap,sizeof(*g)):NULL;int armed;pthread_t t=arm(&armed);
   int rc=sgdb_grids(argv[i+1],(uint32_t)strtoul(argv[i+2],NULL,10),g,cap,&count,null_cancel?NULL:&cancel_flag);if(armed)pthread_join(t,NULL);
   printf("{\"op\":\"grids\",\"rc\":%d,\"count\":%u,\"grids\":",rc,count);grids_json(g,rc?0:count);printf(",\"mem\":%llu}\n",mem());free(g);i+=3;}
  else if(!strcmp(op,"fetch")&&i+2<argc){
   unsigned char *body=(unsigned char *)1;size_t size=7;int armed;pthread_t t=arm(&armed);
   int rc=sgdb_fetch(argv[i+2],(size_t)strtoull(argv[i+1],NULL,10),null_cancel?NULL:&cancel_flag,&body,&size);if(armed)pthread_join(t,NULL);
   printf("{\"op\":\"fetch\",\"rc\":%d,\"null\":%d,\"size\":%zu,\"head\":\"",rc,body==NULL,size);for(size_t k=0;body&&k<size&&k<8;++k)printf("%02x",body[k]);
   int terminated=body?body[size]==0:0;memory_free(body);printf("\",\"terminated\":%d,\"mem\":%llu}\n",terminated,mem());i+=2;}
  else if(!strcmp(op,"keysave")&&i+2<argc){errno=0;int rc=sgdb_key_save(argv[i+1],argv[i+2]);printf("{\"op\":\"keysave\",\"rc\":%d,\"errno\":%d}\n",rc,rc?errno:0);i+=2;}
  else if(!strcmp(op,"keyremove")&&i+1<argc){errno=0;int rc=sgdb_key_remove(argv[++i]);printf("{\"op\":\"keyremove\",\"rc\":%d,\"errno\":%d}\n",rc,rc?errno:0);}
  else if(!strcmp(op,"keyload")&&i+1<argc){char key[SGDB_KEY_MAX+1];memset(key,'x',sizeof(key));errno=0;int rc=sgdb_key_load(argv[++i],key);int zero=1;for(size_t k=0;k<sizeof(key);++k)zero&=key[k]==0;
   printf("{\"op\":\"keyload\",\"rc\":%d,\"errno\":%d,\"key\":\"%s\",\"zeroed\":%d}\n",rc,rc?errno:0,rc?"":key,zero);}
  else if(!strcmp(op,"psearch")&&i+2<argc){
   long n=0;unsigned char *p=slurp(argv[i+1],&n);if(!p)return 2;unsigned cap=(unsigned)atoi(argv[i+2]),count=99;SgdbGame *g=cap?calloc(cap,sizeof(*g)):NULL;
   int rc=sgdb_parse_search((const char *)p,(size_t)n,g,cap,&count);printf("{\"op\":\"psearch\",\"rc\":%d,\"count\":%u,\"games\":",rc,count);games_json(g,rc?0:count);printf(",\"mem\":%llu}\n",mem());free(g);free(p);i+=2;}
  else if(!strcmp(op,"search")&&i+3<argc){
   unsigned cap=(unsigned)atoi(argv[i+3]),count=99,retry=99;SgdbGame *g=cap?calloc(cap,sizeof(*g)):NULL;int armed;pthread_t t=arm(&armed);
   int rc=sgdb_search(argv[i+1],argv[i+2],g,cap,&count,&retry,null_cancel?NULL:&cancel_flag);if(armed)pthread_join(t,NULL);
   printf("{\"op\":\"search\",\"rc\":%d,\"count\":%u,\"retry\":%u,\"games\":",rc,count,retry);games_json(g,rc?0:count);printf(",\"mem\":%llu}\n",mem());free(g);i+=3;}
  else if(!strcmp(op,"gridsgame")&&i+3<argc){
   unsigned cap=(unsigned)atoi(argv[i+3]),count=99,retry=99;SgdbGrid *g=cap?calloc(cap,sizeof(*g)):NULL;
   int rc=sgdb_grids_game(argv[i+1],(uint32_t)strtoul(argv[i+2],NULL,10),g,cap,&count,&retry,null_cancel?NULL:&cancel_flag);
   printf("{\"op\":\"gridsgame\",\"rc\":%d,\"count\":%u,\"retry\":%u,\"grids\":",rc,count,retry);grids_json(g,rc?0:count);printf(",\"mem\":%llu}\n",mem());free(g);i+=3;}
  else if(!strcmp(op,"find")&&i+5<argc){
   unsigned cap=(unsigned)atoi(argv[i+4]),count=99;SgdbGrid *g=cap?calloc(cap,sizeof(*g)):NULL;SgdbGame game;int outcome=-1;uint64_t t0=np_milliseconds();
   int rc=sgdb_find(argv[i+1],argv[i+2],atoi(argv[i+3]),(unsigned)atoi(argv[i+5]),&game,g,cap,&count,&outcome,null_cancel?NULL:&cancel_flag);
   printf("{\"op\":\"find\",\"rc\":%d,\"outcome\":%d,\"count\":%u,\"ms\":%llu,\"game\":",rc,outcome,count,(unsigned long long)(np_milliseconds()-t0));games_json(&game,1);
   printf(",\"grids\":");grids_json(g,rc?0:count);printf(",\"mem\":%llu}\n",mem());free(g);i+=5;}
  else if(!strcmp(op,"norm")&&i+1<argc){char out[SGDB_NORM_MAX];size_t n=sgdb_normalize(argv[++i],out,sizeof(out));printf("{\"op\":\"norm\",\"n\":%zu,\"out\":",n);jstr(out);printf("}\n");}
  else if(!strcmp(op,"pick")&&i+2<argc){
   int strict=atoi(argv[i+1]);const char *title=argv[i+2];SgdbGame g[SGDB_GAMES_MAX];unsigned n=0;i+=2;
   while(i+1<argc&&strcmp(argv[i+1],"--")){memset(&g[n],0,sizeof(g[n]));g[n].id=n+1;snprintf(g[n].name,sizeof(g[n].name),"%s",argv[++i]);++n;}++i;
   int outcome=-1,at=sgdb_match_pick(title,g,n,strict,&outcome);printf("{\"op\":\"pick\",\"at\":%d,\"outcome\":%d}\n",at,outcome);}
  else if(!strcmp(op,"top")){SgdbGrid g[32];unsigned n=0;while(i+1<argc&&strcmp(argv[i+1],"--")&&n<32){memset(&g[n],0,sizeof(g[n]));g[n++].score=atoi(argv[++i]);}++i;printf("{\"op\":\"top\",\"at\":%u}\n",sgdb_top_grid(g,n));}
  else if(!strcmp(op,"gate")&&i+1<argc){uint64_t t0=np_milliseconds();int rc=sgdb_gate_enter(null_cancel?NULL:&cancel_flag,(unsigned)atoi(argv[++i]));printf("{\"op\":\"gate\",\"rc\":%d,\"ms\":%llu}\n",rc,(unsigned long long)(np_milliseconds()-t0));}
  else if(!strcmp(op,"leave")&&i+2<argc){sgdb_gate_leave(atoi(argv[i+1]),(unsigned)atoi(argv[i+2]));printf("{\"op\":\"leave\"}\n");i+=2;}
  else if(!strcmp(op,"gatereset")){sgdb_gate_reset();printf("{\"op\":\"gatereset\"}\n");}
  else if(!strcmp(op,"mcodec")&&i+2<argc){
   long n=0;unsigned char *p=slurp(argv[i+1],&n);if(!p)return 2;SgdbMatch *e=calloc(SGDB_MATCH_MAX,sizeof(*e));unsigned count=0;errno=0;
   int rc=sgdb_match_decode(p,(size_t)n,e,SGDB_MATCH_MAX,&count),error=rc?errno:0;size_t size=0;unsigned char *out=malloc(12+SGDB_MATCH_MAX*SGDB_MATCH_RECORD+4);
   int enc=rc?-1:sgdb_match_encode(e,count,out,12+SGDB_MATCH_MAX*SGDB_MATCH_RECORD+4,&size);
   if(!enc){FILE *f=fopen(argv[i+2],"wb");if(f){fwrite(out,1,size,f);fclose(f);}}
   printf("{\"op\":\"mcodec\",\"rc\":%d,\"errno\":%d,\"count\":%u,\"enc\":%d,\"entries\":[",rc,error,count,enc);for(unsigned k=0;!rc&&k<count&&k<4;++k){if(k)printf(",");match_json(&e[k]);}printf("]}\n");
   free(out);free(e);free(p);i+=2;}
  else if(!strcmp(op,"mput")&&i+7<argc){
   SgdbMatch m;memset(&m,0,sizeof(m));m.id=(uint32_t)strtoul(argv[i+2],NULL,10);m.state=(uint8_t)atoi(argv[i+3]);m.applied=(uint8_t)atoi(argv[i+4]);
   m.game=(uint32_t)strtoul(argv[i+5],NULL,10);m.checked=(uint32_t)strtoul(argv[i+6],NULL,10);int url=strcmp(argv[i+7],"-")?sgdb_match_set_url(&m,argv[i+7]):0;
   errno=0;int rc=url?-2:sgdb_match_put(argv[i+1],&m);printf("{\"op\":\"mput\",\"rc\":%d,\"errno\":%d}\n",rc,rc==-1?errno:0);   /* the table stays in RAM until mreset */i+=7;}
  else if(!strcmp(op,"mfill")&&i+4<argc){
   uint32_t first=(uint32_t)strtoul(argv[i+2],NULL,10),checked=(uint32_t)strtoul(argv[i+4],NULL,10);unsigned n=(unsigned)atoi(argv[i+3]);int rc=0;
   for(unsigned k=0;k<n&&!rc;++k){SgdbMatch m;memset(&m,0,sizeof(m));m.id=first+k;m.state=SGDB_MATCH_MISSING;m.checked=checked+k;rc=sgdb_match_put(argv[i+1],&m);}
   printf("{\"op\":\"mfill\",\"rc\":%d}\n",rc);i+=4;}
  else if(!strcmp(op,"mget")&&i+2<argc){SgdbMatch m;memset(&m,0,sizeof(m));errno=0;int rc=sgdb_match_get(argv[i+1],(uint32_t)strtoul(argv[i+2],NULL,10),&m);
   printf("{\"op\":\"mget\",\"rc\":%d,\"errno\":%d,\"fresh\":%d,\"match\":",rc,rc<0?errno:0,rc?0:sgdb_match_fresh(&m,(uint32_t)time(NULL)));match_json(&m);printf("}\n");i+=2;}
  else if(!strcmp(op,"mclear")&&i+1<argc){int rc=sgdb_match_clear(argv[++i]);printf("{\"op\":\"mclear\",\"rc\":%d}\n",rc);}
  else if(!strcmp(op,"mreset")){sgdb_match_reset();printf("{\"op\":\"mreset\"}\n");}
  else{fprintf(stderr,"bad op %s\n",op);return 2;}
  fflush(stdout);
 }
 sgdb_match_reset();printf("{\"memory_current\":%llu}\n",mem());return 0;
}
