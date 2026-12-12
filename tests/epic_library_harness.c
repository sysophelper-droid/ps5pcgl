/* SPDX-License-Identifier: GPL-3.0-or-later
 * ASan/UBSan harness for the Epic library client (src/epic_library.c) against a local fake TLS server.
 *   epic_library_harness <op> [args]... ; one JSON line per op, the last line is {"memory_current":N} after
 *   everything was freed. Ops:
 *   connect <port>                    steam_test_connect_override("127.0.0.1",port)
 *   token <t> | account <id> | locale <country|-> <locale|->   request fields ("-" = NULL)
 *   backoff <ms>                      retry backoff unit
 *   cancel | reset | cancelafter <ms>
 *   init <cap> | entinit <cap>        (re)create the library / entitlement containers
 *   page <file> | assets <file> | catalog <file> <ns> | entpage <file>   pure parsers on file bytes
 *   items | fetchassets | fetchcatalog | refresh | entitlements          network calls
 *   dump | entdump                    print the containers
 *   descdump | catdesc <ns> <cat>     descriptions of the records / of one item of the catalog cache (catdir)
 *   catsave | applycache              epic_catalog_cache_save / _apply (now) on catdir
 *   name <s> | url <s>                validators
 *   regload <dir> | regsave <dir> | regassign <name> | reglookup <name> | regname <id> | regfree | assignids
 *   hook <status> <file|->            epic_library_set_http(fake): prints {"op":"hookcall",...} per call, answers
 *                                     status with the file bytes (managed memory) | unhook (default transport) */
#include "epic_library.h"
#include "steam_transport.h"
#include "memory_budget.h"
#include <errno.h>
#include <time.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static atomic_int cancel_flag;static unsigned cancel_ms;static int cancel_armed;
static void *canceller(void *arg){(void)arg;usleep(cancel_ms*1000u);atomic_store(&cancel_flag,1);return NULL;}
static unsigned long long mem(void){MemoryStats s;memory_stats(&s);return (unsigned long long)s.current;}
static void str(const char *s){putchar('"');for(const unsigned char *p=(const unsigned char *)s;*p;++p){if(*p=='"'||*p=='\\')printf("\\%c",*p);else if(*p<0x20)printf("\\u%04x",*p);else putchar(*p);}putchar('"');}
static char *slurp(const char *path,size_t *n){FILE *f=fopen(path,"rb");if(!f)exit(2);fseek(f,0,SEEK_END);long size=ftell(f);fseek(f,0,SEEK_SET);char *p=malloc(size>0?(size_t)size:1);
 if(!p||(size>0&&fread(p,1,(size_t)size,f)!=(size_t)size))exit(2);fclose(f);*n=(size_t)size;return p;}
static const char *arg(const char *s){return strcmp(s,"-")?s:NULL;}
static int hook_status;static char *hook_body;static size_t hook_size;
static int fake_http(const char *host,const char *path,const char *extra,size_t limit,atomic_int *cancel,unsigned char **body,size_t *size,int *status){
 (void)cancel;printf("{\"op\":\"hookcall\",\"host\":");str(host);printf(",\"path\":");str(path);printf(",\"extra\":");str(extra?extra:"");printf(",\"limit\":%zu}\n",limit);
 unsigned char *b=memory_alloc(hook_size+1);if(!b)return STEAM_IO_LIMIT;if(hook_size)memcpy(b,hook_body,hook_size);b[hook_size]=0;*body=b;*size=hook_size;*status=hook_status;return 0;}
int main(int argc,char **argv){
 atomic_init(&cancel_flag,0);EpicLibrary lib;memset(&lib,0,sizeof(lib));EpicEntitlements ents;memset(&ents,0,sizeof(ents));EpicRegistry *reg=NULL;
 EpicLibraryRequest req={.token="tok",.country=NULL,.locale=NULL,.account_id=NULL,.cancel=&cancel_flag};
 for(int i=1;i<argc;++i){const char *op=argv[i];int rc;
  pthread_t t;int armed=0;
  if(!strcmp(op,"connect")&&i+1<argc){steam_test_connect_override("127.0.0.1",(unsigned)atoi(argv[++i]));printf("{\"op\":\"connect\"}\n");}
  else if(!strcmp(op,"token")&&i+1<argc){req.token=arg(argv[++i]);printf("{\"op\":\"token\"}\n");}
  else if(!strcmp(op,"account")&&i+1<argc){req.account_id=arg(argv[++i]);printf("{\"op\":\"account\"}\n");}
  else if(!strcmp(op,"locale")&&i+2<argc){req.country=arg(argv[i+1]);req.locale=arg(argv[i+2]);i+=2;printf("{\"op\":\"locale\"}\n");}
  else if(!strcmp(op,"catdir")&&i+1<argc){req.catalog_dir=arg(argv[++i]);printf("{\"op\":\"catdir\"}\n");}
  else if(!strcmp(op,"catlocale")){char loc[16];rc=epic_catalog_cache_locale(req.catalog_dir,loc,sizeof(loc));printf("{\"op\":\"catlocale\",\"rc\":%d,\"locale\":\"%s\"}\n",rc,rc?"":loc);}
  else if(!strcmp(op,"catclear")){rc=epic_catalog_cache_clear(req.catalog_dir);printf("{\"op\":\"catclear\",\"rc\":%d}\n",rc);}
  else if(!strcmp(op,"backoff")&&i+1<argc){epic_library_test_backoff((unsigned)atoi(argv[++i]));printf("{\"op\":\"backoff\"}\n");}
  else if(!strcmp(op,"cancel")){atomic_store(&cancel_flag,1);printf("{\"op\":\"cancel\"}\n");}
  else if(!strcmp(op,"reset")){atomic_store(&cancel_flag,0);printf("{\"op\":\"reset\"}\n");}
  else if(!strcmp(op,"cancelafter")&&i+1<argc){cancel_ms=(unsigned)atoi(argv[++i]);cancel_armed=1;printf("{\"op\":\"cancelafter\"}\n");}
  else if(!strcmp(op,"init")&&i+1<argc){epic_library_free(&lib);rc=epic_library_init(&lib,(unsigned)atoi(argv[++i]));printf("{\"op\":\"init\",\"rc\":%d}\n",rc);}
  else if(!strcmp(op,"entinit")&&i+1<argc){epic_entitlements_free(&ents);rc=epic_entitlements_init(&ents,(unsigned)atoi(argv[++i]));printf("{\"op\":\"entinit\",\"rc\":%d}\n",rc);}
  else if(!strcmp(op,"page")&&i+1<argc){size_t n;char *p=slurp(argv[++i],&n),cursor[EPIC_CURSOR_MAX];memset(cursor,'x',sizeof(cursor));unsigned skipped=99;
   rc=epic_parse_library_page(p,n,&lib,cursor,&skipped);printf("{\"op\":\"page\",\"rc\":%d,\"cursor\":",rc);str(cursor);printf(",\"skipped\":%u,\"count\":%u}\n",skipped,lib.count);free(p);}
  else if(!strcmp(op,"assets")&&i+1<argc){size_t n;char *p=slurp(argv[++i],&n);unsigned m=99;rc=epic_parse_assets(p,n,&lib,&m);printf("{\"op\":\"assets\",\"rc\":%d,\"matched\":%u}\n",rc,m);free(p);}
  else if(!strcmp(op,"catalog")&&i+2<argc){size_t n;char *p=slurp(argv[i+1],&n);unsigned m=99;rc=epic_parse_catalog(p,n,argv[i+2],&lib,&m);i+=2;printf("{\"op\":\"catalog\",\"rc\":%d,\"matched\":%u,\"count\":%u}\n",rc,m,lib.count);free(p);}
  else if(!strcmp(op,"entpage")&&i+1<argc){size_t n;char *p=slurp(argv[++i],&n);unsigned m=99;rc=epic_parse_entitlements(p,n,&ents,&m);printf("{\"op\":\"entpage\",\"rc\":%d,\"page\":%u,\"count\":%u}\n",rc,m,ents.count);free(p);}
  else if(!strcmp(op,"items")||!strcmp(op,"fetchassets")||!strcmp(op,"fetchcatalog")||!strcmp(op,"refresh")||!strcmp(op,"entitlements")){
   if(cancel_armed){cancel_armed=0;armed=!pthread_create(&t,NULL,canceller,NULL);}
   rc=!strcmp(op,"items")?epic_library_items(&req,&lib):!strcmp(op,"fetchassets")?epic_library_assets(&req,&lib):!strcmp(op,"fetchcatalog")?epic_library_catalog(&req,&lib):
      !strcmp(op,"refresh")?epic_library_refresh(&req,&lib):epic_library_entitlements(&req,&ents);
   if(armed)pthread_join(t,NULL);printf("{\"op\":\"%s\",\"rc\":%d,\"count\":%u,\"truncated\":%u,\"entitlements\":%u}\n",op,rc,lib.count,lib.truncated,ents.count);}
  else if(!strcmp(op,"dump")){printf("{\"op\":\"dump\",\"truncated\":%u,\"games\":[",lib.truncated);
   for(unsigned k=0;k<lib.count;++k){const EpicGame *g=lib.games+k;printf("%s{\"id\":%u,\"flags\":%u,\"third_party\":%u,\"app\":",k?",":"",g->id,g->flags,g->third_party);str(g->app_name);
    printf(",\"ns\":");str(g->namespace_id);printf(",\"cat\":");str(g->catalog_item_id);printf(",\"main\":");str(g->main_catalog_item_id);printf(",\"title\":");str(g->title);
    printf(",\"cover\":");str(g->cover_url);printf(",\"hero\":");str(g->hero_url);printf(",\"build\":");str(g->build_version);printf("}");}
   printf("]}\n");}
  else if(!strcmp(op,"catsave")){for(unsigned k=0;k<lib.count;++k)if(!lib.games[k].catalog_at)lib.games[k].catalog_at=(uint64_t)time(NULL);   /* as a refresh */
   rc=epic_catalog_cache_save(&lib,req.catalog_dir,req.locale);printf("{\"op\":\"catsave\",\"rc\":%d}\n",rc);}
  else if(!strcmp(op,"applycache")){unsigned applied=0;rc=epic_catalog_cache_apply(&lib,req.catalog_dir,(uint64_t)time(NULL),&applied,req.locale);printf("{\"op\":\"applycache\",\"rc\":%d,\"applied\":%u}\n",rc,applied);}
  else if(!strcmp(op,"descdump")){printf("{\"op\":\"descdump\",\"arena\":%zu,\"games\":[",lib.desc_used);
   for(unsigned k=0;k<lib.count;++k){const EpicGame *g=lib.games+k;printf("%s[",k?",":"");str(g->app_name);putchar(',');str(epic_game_description(&lib,g,0));putchar(',');str(epic_game_description(&lib,g,1));putchar(']');}
   printf("]}\n");}
  else if(!strcmp(op,"catdesc")&&i+2<argc){char s1[EPIC_DESC_SHORT_MAX];char *s2=malloc(EPIC_DESC_LONG_MAX);rc=epic_catalog_cache_description(req.catalog_dir,argv[i+1],argv[i+2],req.locale,s1,sizeof(s1),s2,EPIC_DESC_LONG_MAX);i+=2;
   printf("{\"op\":\"catdesc\",\"rc\":%d,\"short\":",rc);str(s1);printf(",\"full\":");str(s2);printf("}\n");free(s2);}
  else if(!strcmp(op,"entdump")){printf("{\"op\":\"entdump\",\"truncated\":%u,\"items\":[",ents.truncated);for(unsigned k=0;k<ents.count;++k){printf("%s[",k?",":"");str(ents.items[k].namespace_id);putchar(',');str(ents.items[k].catalog_item_id);putchar(']');}printf("]}\n");}
  else if(!strcmp(op,"name")&&i+1<argc)printf("{\"op\":\"name\",\"valid\":%d}\n",epic_name_valid(argv[++i]));
  else if(!strcmp(op,"url")&&i+1<argc)printf("{\"op\":\"url\",\"valid\":%d}\n",epic_image_url_valid(argv[++i]));
  else if(!strcmp(op,"regload")&&i+1<argc){epic_registry_free(reg);reg=NULL;errno=0;rc=epic_registry_load(argv[++i],&reg);printf("{\"op\":\"regload\",\"rc\":%d,\"errno\":%d,\"count\":%u}\n",rc,rc?errno:0,epic_registry_count(reg));}
  else if(!strcmp(op,"regsave")&&i+1<argc){errno=0;rc=epic_registry_save(reg,argv[++i]);printf("{\"op\":\"regsave\",\"rc\":%d,\"errno\":%d}\n",rc,rc?errno:0);}
  else if(!strcmp(op,"regassign")&&i+1<argc){uint32_t id=7;rc=epic_registry_assign(reg,argv[++i],&id);printf("{\"op\":\"regassign\",\"rc\":%d,\"id\":%u}\n",rc,id);}
  else if(!strcmp(op,"reglookup")&&i+1<argc)printf("{\"op\":\"reglookup\",\"id\":%u}\n",epic_registry_lookup(reg,argv[++i]));
  else if(!strcmp(op,"regname")&&i+1<argc){const char *n=epic_registry_name(reg,(uint32_t)strtoul(argv[++i],NULL,10));printf("{\"op\":\"regname\",\"name\":");if(n)str(n);else printf("null");printf("}\n");}
  else if(!strcmp(op,"regfill")&&i+2<argc){/* regfill <prefix> <n>: assign <prefix><k> for k<n */unsigned n=(unsigned)atoi(argv[i+2]),ok=0,fresh=0;char name[64];
   for(unsigned k=0;k<n;++k){snprintf(name,sizeof(name),"%s%u",argv[i+1],k);int r=epic_registry_assign(reg,name,NULL);if(r>=0){++ok;fresh+=(unsigned)r;}}i+=2;printf("{\"op\":\"regfill\",\"ok\":%u,\"fresh\":%u,\"count\":%u}\n",ok,fresh,epic_registry_count(reg));}
  else if(!strcmp(op,"regfree")){epic_registry_free(reg);reg=NULL;printf("{\"op\":\"regfree\"}\n");}
  else if(!strcmp(op,"hook")&&i+2<argc){free(hook_body);hook_body=NULL;hook_size=0;hook_status=atoi(argv[i+1]);if(strcmp(argv[i+2],"-"))hook_body=slurp(argv[i+2],&hook_size);i+=2;epic_library_set_http(fake_http);printf("{\"op\":\"hook\"}\n");}
  else if(!strcmp(op,"unhook")){epic_library_set_http(NULL);printf("{\"op\":\"unhook\"}\n");}
  else if(!strcmp(op,"assignids")){rc=epic_library_assign_ids(&lib,reg);printf("{\"op\":\"assignids\",\"rc\":%d}\n",rc);}
  else{fprintf(stderr,"bad op %s\n",op);return 2;}
  fflush(stdout);
 }
 free(hook_body);epic_library_free(&lib);epic_entitlements_free(&ents);epic_registry_free(reg);printf("{\"memory_current\":%llu}\n",mem());return 0;
}
