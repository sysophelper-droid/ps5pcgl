/* SPDX-License-Identifier: GPL-3.0-or-later
 * ASan/UBSan harness for the GOG content-system v2 parsers (src/gog_manifest.c). One JSON line per op; the last line is
 * {"memory_current":N}. Ops: inflate <in> <limit> <out> | builds <file> | meta <file> | select <meta> <lang|-> <owned,..|->
 * | depot <file> [full] | find <file> <name> | galaxy <hash> | limit <MiB> | hold <MiB> | release
 * (hold: occupies managed memory, left out of "mem", to leave a small budget headroom) */
#include "gog_manifest.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;}   /* storage_targets.c dependency */
static void *held;static uint64_t held_charge;
static unsigned long long mem(void){MemoryStats s;memory_stats(&s);return (unsigned long long)(s.current-held_charge);}
static void str(const char *s){putchar('"');for(const unsigned char *p=(const unsigned char *)s;*p;++p){if(*p=='"'||*p=='\\')printf("\\%c",*p);else if(*p<0x20)printf("\\u%04x",*p);else putchar(*p);}putchar('"');}
static void hex(const unsigned char *b,size_t n){putchar('"');for(size_t i=0;i<n;++i)printf("%02x",b[i]);putchar('"');}
static unsigned char *slurp(const char *path,size_t *n){FILE *f=fopen(path,"rb");if(!f)exit(2);fseek(f,0,SEEK_END);long size=ftell(f);fseek(f,0,SEEK_SET);unsigned char *p=malloc(size>0?(size_t)size:1);
 if(!p||(size>0&&fread(p,1,(size_t)size,f)!=(size_t)size))exit(2);fclose(f);*n=(size_t)size;return p;}
static void meta_json(const GogMeta *m){
 printf(",\"base\":%" PRIu64 ",\"build\":",m->base_product);str(m->build_id);printf(",\"dir\":");str(m->install_directory);printf(",\"client_id\":");str(m->client_id);
 printf(",\"has_secret\":%d,\"script\":%u,\"deps\":[",m->client_secret[0]!=0,m->script_interpreter);for(unsigned i=0;i<m->dependency_count;++i){if(i)putchar(',');str(m->dependencies[i]);}
 printf("],\"selected_size\":%" PRIu64 ",\"selected_compressed\":%" PRIu64 ",\"depots\":[",m->selected_size,m->selected_compressed_size);
 for(unsigned i=0;i<m->depot_count;++i){const GogDepot *d=m->depots+i;printf("%s{\"manifest\":",i?",":"");str(d->manifest);
  printf(",\"size\":%" PRIu64 ",\"csize\":%" PRIu64 ",\"product\":%" PRIu64 ",\"bitness\":%u,\"gog\":%u,\"selected\":%u,\"languages\":[",d->size,d->compressed_size,d->product,d->bitness,d->gog_depot,d->selected);
  for(unsigned k=0;k<d->language_count;++k){if(k)putchar(',');str(d->languages[k]);}printf("]}");}
 printf("]");
}
int main(int argc,char **argv){
 for(int i=1;i<argc;++i){const char *op=argv[i];int rc;size_t n;
  if(!strcmp(op,"inflate")&&i+3<argc){unsigned char *b=slurp(argv[i+1],&n),*out=NULL;size_t got=0;rc=gog_inflate_json(b,n,(size_t)strtoull(argv[i+2],NULL,10),&out,&got);free(b);
   if(!rc){FILE *f=fopen(argv[i+3],"wb");if(!f||fwrite(out,1,got,f)!=got)return 3;fclose(f);printf("{\"op\":\"inflate\",\"rc\":0,\"size\":%zu,\"nul\":%d",got,out[got]==0);memory_free(out);}
   else printf("{\"op\":\"inflate\",\"rc\":%d,\"null\":%d",rc,out==NULL);printf(",\"mem\":%llu}\n",mem());i+=3;}
  else if(!strcmp(op,"builds")&&i+1<argc){unsigned char *b=slurp(argv[++i],&n);GogBuild g;unsigned total=0;rc=gog_parse_builds((const char *)b,n,&g,&total);free(b);
   printf("{\"op\":\"builds\",\"rc\":%d,\"total\":%u,\"generation\":%d,\"legacy\":%" PRIu64 ",\"build\":",rc,total,g.generation,g.legacy_build_id);str(g.build_id);printf(",\"link\":");str(g.link);printf(",\"version\":");str(g.version_name);printf("}\n");}
  else if(!strcmp(op,"meta")&&i+1<argc){unsigned char *b=slurp(argv[++i],&n);GogMeta m;rc=gog_parse_meta(b,n,&m);free(b);printf("{\"op\":\"meta\",\"rc\":%d",rc);if(!rc)meta_json(&m);gog_meta_free(&m);printf(",\"mem\":%llu}\n",mem());}
  else if(!strcmp(op,"select")&&i+3<argc){unsigned char *b=slurp(argv[i+1],&n);GogMeta m;rc=gog_parse_meta(b,n,&m);free(b);uint64_t owned[64];unsigned k=0;
   if(strcmp(argv[i+3],"-")){char *s=argv[i+3];while(*s&&k<64){owned[k++]=strtoull(s,&s,10);if(*s==',')++s;}}
   char chosen[GOG_LANGUAGE_MAX];int sel=rc?rc:gog_meta_select(&m,strcmp(argv[i+2],"-")?argv[i+2]:NULL,owned,k,chosen);
   printf("{\"op\":\"select\",\"rc\":%d,\"chosen\":",sel);str(rc?"":chosen);printf(",\"selected\":[");for(unsigned d=0,first=1;!rc&&d<m.depot_count;++d)if(m.depots[d].selected){printf("%s%u",first?"":",",d);first=0;}
   printf("],\"size\":%" PRIu64 ",\"csize\":%" PRIu64 "}\n",m.selected_size,m.selected_compressed_size);gog_meta_free(&m);i+=3;}
  else if(!strcmp(op,"depot")&&i+1<argc){unsigned char *b=slurp(argv[++i],&n);GogDepotManifest m;rc=gog_parse_depot_manifest(b,n,&m);free(b);int full=i+1<argc&&!strcmp(argv[i+1],"full");if(full)++i;
   printf("{\"op\":\"depot\",\"rc\":%d,\"files\":%u,\"chunks\":%u,\"parts\":%u,\"dirs\":%u,\"support\":%u,\"links\":%u,\"other\":%u,\"install\":%" PRIu64 ",\"download\":%" PRIu64,
    rc,m.file_count,m.chunk_count,m.part_count,m.dir_count,m.skipped_support,m.skipped_links,m.skipped_other,m.install_size,m.download_size);
   if(full){printf(",\"file_list\":[");for(uint32_t f=0;f<m.file_count;++f){const GogFile *g=m.files+f;printf("%s{\"name\":",f?",":"");str(g->name);printf(",\"size\":%" PRIu64 ",\"md5\":",g->size);hex(g->md5,16);
      printf(",\"kind\":%u,\"flags\":%u,\"parts\":[",g->hash_kind,g->flags);for(uint32_t p=0;p<g->part_count;++p){const GogPart *q=m.parts+g->part_first+p;printf("%s[%u,%u,%" PRIu64 "]",p?",":"",q->chunk,q->size,q->file_offset);}printf("]}");}
    printf("],\"chunk_list\":[");for(uint32_t c=0;c<m.chunk_count;++c){const GogChunk *k=m.chunks+c;printf("%s{\"cmd5\":",c?",":"");hex(k->compressed_md5,16);printf(",\"md5\":");hex(k->md5,16);printf(",\"size\":%u,\"csize\":%u}",k->size,k->compressed_size);}
    printf("],\"dir_list\":[");for(uint32_t d=0;d<m.dir_count;++d){if(d)putchar(',');str(m.dirs[d]);}printf("]");}
   gog_depot_manifest_free(&m);printf(",\"mem\":%llu}\n",mem());}
  else if(!strcmp(op,"find")&&i+2<argc){unsigned char *b=slurp(argv[i+1],&n);GogDepotManifest m;rc=gog_parse_depot_manifest(b,n,&m);free(b);const GogFile *g=gog_depot_manifest_find(&m,argv[i+2]);
   printf("{\"op\":\"find\",\"rc\":%d,\"found\":",rc);str(g?g->name:"");printf("}\n");gog_depot_manifest_free(&m);i+=2;}
  else if(!strcmp(op,"limit")&&i+1<argc){size_t l=memory_set_limit((size_t)strtoull(argv[++i],NULL,10)<<20);printf("{\"op\":\"limit\",\"limit\":%zu}\n",l>>20);}
  else if(!strcmp(op,"hold")&&i+1<argc){MemoryStats a,b;memory_stats(&a);memory_free(held);held=memory_alloc((size_t)strtoull(argv[++i],NULL,10)<<20);memory_stats(&b);held_charge=held?b.current-a.current:0;printf("{\"op\":\"hold\",\"ok\":%d}\n",held!=NULL);}
  else if(!strcmp(op,"release")){memory_free(held);held=NULL;held_charge=0;printf("{\"op\":\"release\"}\n");}
  else if(!strcmp(op,"galaxy")&&i+1<argc){char out[80];rc=gog_galaxy_path(argv[++i],out,sizeof(out));printf("{\"op\":\"galaxy\",\"rc\":%d,\"path\":",rc);str(rc<0?"":out);printf("}\n");}
  else{fprintf(stderr,"bad op %s\n",op);return 2;}
  fflush(stdout);
 }
 printf("{\"memory_current\":%llu}\n",mem());return 0;
}
