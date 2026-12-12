/* SPDX-License-Identifier: GPL-3.0-or-later
 * ASan/UBSan harness for the GOG library client (src/gog_library.c) against a local fake TLS embed.gog.com / api.gog.com.
 *   gog_library_harness <op> [args]... ; one JSON line per op, the last line is {"memory_current":N}.
 *   connect <port> | token <t> | cancel | backoff <ms> | init <cap>
 *   page <file> | products <file> | classify       pure parsers on file bytes
 *   pages | fetchproducts | refresh                network calls
 *   dump | url <s>
 *   regload <dir> | regsave <dir> | regassign <product> | reglookup <product> | regproduct <id> | regfree | assignids
 *   regassignkey <key> | reglookupkey <key> | regkey <id>
 *   pdesc <file> <product> | desc <product>         public descriptions (lead, full) */
#include "i18n.h"
#include "html_text.h"
#include "gog_library.h"
#include "steam_transport.h"
#include "memory_budget.h"
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static atomic_int cancel_flag;
static unsigned long long mem(void){MemoryStats s;memory_stats(&s);return (unsigned long long)s.current;}
static void str(const char *s){putchar('"');for(const unsigned char *p=(const unsigned char *)s;*p;++p){if(*p=='"'||*p=='\\')printf("\\%c",*p);else if(*p<0x20)printf("\\u%04x",*p);else putchar(*p);}putchar('"');}
static char *slurp(const char *path,size_t *n){FILE *f=fopen(path,"rb");if(!f)exit(2);fseek(f,0,SEEK_END);long size=ftell(f);fseek(f,0,SEEK_SET);char *p=malloc(size>0?(size_t)size:1);
 if(!p||(size>0&&fread(p,1,(size_t)size,f)!=(size_t)size))exit(2);fclose(f);*n=(size_t)size;return p;}
int main(int argc,char **argv){
 atomic_init(&cancel_flag,0);GogLibrary lib,cache;memset(&lib,0,sizeof(lib));memset(&cache,0,sizeof(cache));GogRegistry *reg=NULL;char token[4096]="tok";
 GogLibraryRequest req={.token=token,.cancel=&cancel_flag};
 for(int i=1;i<argc;++i){const char *op=argv[i];int rc;
  if(!strcmp(op,"connect")&&i+1<argc){steam_test_connect_override("127.0.0.1",(unsigned)atoi(argv[++i]));printf("{\"op\":\"connect\"}\n");}
  else if(!strcmp(op,"token")&&i+1<argc){snprintf(token,sizeof(token),"%s",argv[++i]);printf("{\"op\":\"token\"}\n");}
  else if(!strcmp(op,"cancel")){atomic_store(&cancel_flag,1);printf("{\"op\":\"cancel\"}\n");}
  else if(!strcmp(op,"backoff")&&i+1<argc){gog_library_test_backoff((unsigned)atoi(argv[++i]));printf("{\"op\":\"backoff\"}\n");}
  else if(!strcmp(op,"init")&&i+1<argc){gog_library_free(&lib);rc=gog_library_init(&lib,(unsigned)atoi(argv[++i]));printf("{\"op\":\"init\",\"rc\":%d}\n",rc);}
  else if(!strcmp(op,"page")&&i+1<argc){size_t n;char *b=slurp(argv[++i],&n);unsigned total=0,skipped=0;rc=gog_parse_filtered_page(b,n,&lib,&total,&skipped);free(b);printf("{\"op\":\"page\",\"rc\":%d,\"total\":%u,\"skipped\":%u,\"count\":%u}\n",rc,total,skipped,lib.count);}
  else if(!strcmp(op,"products")&&i+1<argc){size_t n;char *b=slurp(argv[++i],&n);unsigned m=0;rc=gog_parse_products(b,n,&lib,&m);free(b);printf("{\"op\":\"products\",\"rc\":%d,\"matched\":%u,\"count\":%u}\n",rc,m,lib.count);}
  else if((!strcmp(op,"pdesc")&&i+2<argc)||((!strcmp(op,"desc")||!strcmp(op,"desc_en"))&&i+1<argc)){char lead[1024];char *full=malloc(HTML_TEXT_FULL_MAX);
   if(!strcmp(op,"pdesc")){size_t n;char *b=slurp(argv[++i],&n);rc=gog_parse_description(b,n,strtoull(argv[++i],NULL,10),lead,sizeof(lead),full,HTML_TEXT_FULL_MAX);free(b);}
   else rc=gog_product_description(strtoull(argv[++i],NULL,10),strcmp(op,"desc")?I18N_LANG_EN:I18N_LANG_PL,&cancel_flag,lead,sizeof(lead),full,HTML_TEXT_FULL_MAX);
   printf("{\"op\":\"%s\",\"rc\":%d,\"lead\":",op,rc);str(lead);printf(",\"full\":");str(full);printf(",\"mem\":%llu}\n",mem());free(full);}
  else if(!strcmp(op,"classify")){gog_library_classify(&lib);printf("{\"op\":\"classify\"}\n");}
  else if(!strcmp(op,"pages")||!strcmp(op,"fetchproducts")||!strcmp(op,"refresh")){
   rc=!strcmp(op,"pages")?gog_library_pages(&req,&lib):!strcmp(op,"refresh")?gog_library_refresh(&req,&lib):gog_library_products(&req,&lib);
   printf("{\"op\":\"%s\",\"rc\":%d,\"count\":%u,\"truncated\":%u,\"mem\":%llu}\n",op,rc,lib.count,lib.truncated,mem());}
  else if(!strcmp(op,"stats")){unsigned linked=0;for(unsigned k=0;k<lib.count;++k)linked+=lib.games[k].main_product!=0;printf("{\"op\":\"stats\",\"count\":%u,\"dlc_linked\":%u}\n",lib.count,linked);}
  else if(!strcmp(op,"dump")){printf("{\"op\":\"dump\",\"games\":[");for(unsigned k=0;k<lib.count;++k){const GogGame *g=lib.games+k;
    printf("%s{\"id\":%u,\"flags\":%u,\"product\":%" PRIu64 ",\"main\":%" PRIu64 ",\"title\":",k?",":"",g->id,g->flags,g->product,g->main_product);str(g->title);
    printf(",\"image\":");str(g->image);printf(",\"logo\":");str(g->logo);printf(",\"background\":");str(g->background);printf("}");}printf("]}\n");}
  else if(!strcmp(op,"url")&&i+1<argc){char out[GOG_IMAGE_URL_MAX];rc=gog_image_url(argv[++i],out);printf("{\"op\":\"url\",\"rc\":%d,\"url\":",rc);str(out);printf("}\n");}
  else if(!strcmp(op,"regload")&&i+1<argc){gog_registry_free(reg);reg=NULL;rc=gog_registry_load(argv[++i],&reg);printf("{\"op\":\"regload\",\"rc\":%d,\"errno\":%d,\"count\":%u}\n",rc,rc?errno:0,gog_registry_count(reg));}
  else if(!strcmp(op,"regsave")&&i+1<argc){rc=gog_registry_save(reg,argv[++i]);printf("{\"op\":\"regsave\",\"rc\":%d}\n",rc);}
  else if(!strcmp(op,"regassign")&&i+1<argc){uint32_t id=0;rc=gog_registry_assign(reg,strtoull(argv[++i],NULL,10),&id);printf("{\"op\":\"regassign\",\"rc\":%d,\"id\":%u}\n",rc,id);}
  else if(!strcmp(op,"regfill")&&i+2<argc){uint64_t base=strtoull(argv[i+1],NULL,10);unsigned n=(unsigned)atoi(argv[i+2]),fresh=0;int last=0;i+=2;for(unsigned k=0;k<n;++k){uint32_t id;last=gog_registry_assign(reg,base+k,&id);if(last==1)++fresh;}printf("{\"op\":\"regfill\",\"fresh\":%u,\"last\":%d,\"count\":%u}\n",fresh,last,gog_registry_count(reg));}
  else if(!strcmp(op,"reglookup")&&i+1<argc){printf("{\"op\":\"reglookup\",\"id\":%u}\n",gog_registry_lookup(reg,strtoull(argv[++i],NULL,10)));}
  else if(!strcmp(op,"regproduct")&&i+1<argc){printf("{\"op\":\"regproduct\",\"product\":%" PRIu64 "}\n",gog_registry_product(reg,(uint32_t)strtoul(argv[++i],NULL,10)));}
  else if(!strcmp(op,"regassignkey")&&i+1<argc){uint32_t id=0;rc=gog_registry_assign_key(reg,argv[++i],&id);printf("{\"op\":\"regassignkey\",\"rc\":%d,\"id\":%u}\n",rc,id);}
  else if(!strcmp(op,"reglookupkey")&&i+1<argc){printf("{\"op\":\"reglookupkey\",\"id\":%u}\n",gog_registry_lookup_key(reg,argv[++i]));}
  else if(!strcmp(op,"regkey")&&i+1<argc){const char *k=gog_registry_key(reg,(uint32_t)strtoul(argv[++i],NULL,10));printf("{\"op\":\"regkey\",\"key\":\"%s\"}\n",k?k:"");}
  else if(!strcmp(op,"regfree")){gog_registry_free(reg);reg=NULL;printf("{\"op\":\"regfree\"}\n");}
  else if(!strcmp(op,"owned")&&i+1<argc){size_t n;char *b=slurp(argv[++i],&n);uint64_t ids[8];unsigned c=0;rc=gog_parse_owned(b,n,ids,8,&c);free(b);
   printf("{\"op\":\"owned\",\"rc\":%d,\"ids\":[",rc);for(unsigned k=0;k<c;++k)printf("%s%" PRIu64,k?",":"",ids[k]);printf("]}\n");}
  else if(!strcmp(op,"fetchowned")){rc=gog_library_owned(&req,&lib);printf("{\"op\":\"fetchowned\",\"rc\":%d,\"count\":%u}\n",rc,lib.count);}
  else if(!strcmp(op,"sync")||!strcmp(op,"synccache")){int c=!strcmp(op,"synccache");rc=gog_library_sync(&req,&lib,c?&cache:NULL,c?0:-1);printf("{\"op\":\"%s\",\"rc\":%d,\"count\":%u}\n",op,rc,lib.count);}
  else if(!strcmp(op,"catsave")&&i+3<argc){rc=gog_catalog_save(argv[i+1],argv[i+2],argv[i+3],1700000000,&lib);i+=3;printf("{\"op\":\"catsave\",\"rc\":%d}\n",rc);}
  else if(!strcmp(op,"catload")&&i+2<argc){gog_library_free(&cache);char sum[65];int64_t at=0;rc=gog_catalog_load(argv[i+1],argv[i+2],&cache,sum,&at);i+=2;
   printf("{\"op\":\"catload\",\"rc\":%d,\"count\":%u,\"saved\":%lld,\"sum\":",rc,cache.count,(long long)at);str(sum);printf(",\"titles\":[");
   for(unsigned k=0;k<cache.count;++k){printf("%s",k?",":"");str(cache.games[k].title);}printf("]}\n");}
  else if(!strcmp(op,"catclear")&&i+1<argc){rc=gog_catalog_clear(argv[++i]);printf("{\"op\":\"catclear\",\"rc\":%d}\n",rc);}
  else if(!strcmp(op,"assignids")){rc=gog_library_assign_ids(&lib,reg);printf("{\"op\":\"assignids\",\"rc\":%d}\n",rc);}
  else{fprintf(stderr,"bad op %s\n",op);return 2;}
  fflush(stdout);
 }
 gog_library_free(&lib);gog_library_free(&cache);gog_registry_free(reg);printf("{\"memory_current\":%llu}\n",mem());return 0;
}
