/* SPDX-License-Identifier: GPL-3.0-or-later
 * ASan/UBSan harness for the GOG launch facts and the pure install helpers (src/gog_launch.c, src/gog_install.c): one JSON
 * line per op, last {"memory_current":N}. Ops:
 *   info <game dir> <exe> <workdir> <args>     save + load gog-game.bin (round trip)
 *   load <game dir>                             gog_install_info_load
 *   line <task args> <profile args>             gog_launch_line
 *   reg <exe> <workdir> <args> <language> <script flags> <game windows dir>   gog_registry_fragment (text printed)
 *   lang <steam name>                           gog_language_code
 *   task <file>                                 gog_parse_info of a goggame-*.info file
 *   model <depot manifest file>...              gog_install_model of parsed depot manifests (slots 0,1,..)
 *   build <game dir> <depot manifest file>      gog_install_info_build from the game folder (goggame-1207658930.info) */
#include "gog_install.h"
#include "gog_launch.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;}
static void str(const char *s){putchar('"');for(const unsigned char *p=(const unsigned char *)s;*p;++p){if(*p=='"'||*p=='\\')printf("\\%c",*p);else if(*p=='\n')printf("\\n");else if(*p<0x20)printf("\\u%04x",*p);else putchar(*p);}putchar('"');}
static unsigned char *slurp(const char *path,size_t *n){FILE *f=fopen(path,"rb");if(!f)exit(2);fseek(f,0,SEEK_END);long size=ftell(f);fseek(f,0,SEEK_SET);unsigned char *p=malloc(size>0?(size_t)size:1);
 if(!p||(size>0&&fread(p,1,(size_t)size,f)!=(size_t)size))exit(2);fclose(f);*n=(size_t)size;return p;}
static void info_json(int rc,const GogInstallInfo *i){printf("{\"op\":\"info\",\"rc\":%d,\"id\":%u,\"flags\":%u,\"exe\":",rc,i->id,i->flags);str(i->launch_exe);printf(",\"workdir\":");str(i->working_dir);printf(",\"args\":");str(i->arguments);
 printf(",\"build\":");str(i->build_id);printf(",\"language\":");str(i->language);printf(",\"dlc\":%u}\n",i->dlc_count);}
static void fill(GogInstallInfo *i,const char *exe,const char *wd,const char *args){memset(i,0,sizeof(*i));i->id=(2u<<28)|5;i->flags=GOG_INFO_SCRIPT|GOG_INFO_TASK;i->product=1207658930;
 snprintf(i->build_id,sizeof(i->build_id),"56452082907692588");snprintf(i->version_name,sizeof(i->version_name),"3.5.0.26g");snprintf(i->client_id,sizeof(i->client_id),"51153410217180642");
 snprintf(i->language,sizeof(i->language),"pl-PL");snprintf(i->install_dir,sizeof(i->install_dir),"The Witcher 2");snprintf(i->launch_exe,sizeof(i->launch_exe),"%s",exe);
 snprintf(i->working_dir,sizeof(i->working_dir),"%s",wd);snprintf(i->arguments,sizeof(i->arguments),"%s",args);i->dlc[0]=1207658931;i->dlc_count=1;}
int main(int argc,char **argv){
 for(int i=1;i<argc;){const char *op=argv[i++];
  if(!strcmp(op,"info")){GogInstallInfo a,b;fill(&a,argv[i+1],argv[i+2],argv[i+3]);int rc=gog_install_info_save(argv[i],&a);if(!rc)rc=gog_install_info_load(argv[i],&b);else memset(&b,0,sizeof(b));i+=4;info_json(rc,&b);}
  else if(!strcmp(op,"load")){GogInstallInfo b;int rc=gog_install_info_load(argv[i++],&b);info_json(rc,&b);}
  else if(!strcmp(op,"line")){char out[GOG_LAUNCH_LINE_MAX+1];int rc=gog_launch_line(argv[i],argv[i+1],out);i+=2;printf("{\"op\":\"line\",\"rc\":%d,\"line\":",rc);str(out);printf(",\"words\":%u}\n",gog_launch_count_words(out));}
  else if(!strcmp(op,"reg")){GogInstallInfo a;fill(&a,argv[i],argv[i+1],argv[i+2]);snprintf(a.language,sizeof(a.language),"%s",argv[i+3]);a.flags=(uint32_t)atoi(argv[i+4]);
   char *t=memory_alloc(GOG_REG_FRAGMENT_MAX);int n=gog_registry_fragment(&a,argv[i+5],1700000000,t,GOG_REG_FRAGMENT_MAX);i+=6;char stamp[17];gog_registry_stamp(a.id,stamp);
   printf("{\"op\":\"reg\",\"rc\":%d,\"stamp\":\"%s\",\"text\":",n,stamp);str(n>0?t:"");printf("}\n");memory_free(t);}
  else if(!strcmp(op,"lang")){printf("{\"op\":\"lang\",\"code\":\"%s\"}\n",gog_language_code(strcmp(argv[i],"-")?argv[i]:NULL));++i;}
  else if(!strcmp(op,"task")){size_t n;unsigned char *b=slurp(argv[i++],&n);GogTask t;int rc=gog_parse_info((const char *)b,n,&t);free(b);
   printf("{\"op\":\"task\",\"rc\":%d,\"found\":%d,\"rule\":%d,\"dropped\":%d,\"path\":",rc,t.found,t.rule,t.args_dropped);str(t.path);printf(",\"workdir\":");str(t.working_dir);printf(",\"args\":");str(t.arguments);printf("}\n");}
  else if(!strcmp(op,"model")||!strcmp(op,"build")){
   const char *game=!strcmp(op,"build")?argv[i++]:NULL;unsigned count=0;GogDepotManifest d[8];const GogDepotManifest *ptr[8];uint8_t slot[8];int prc=0;
   while(i<argc&&count<8&&strcmp(argv[i],"--")){size_t n;unsigned char *b=slurp(argv[i++],&n);prc|=gog_parse_depot_manifest(b,n,&d[count]);free(b);ptr[count]=&d[count];slot[count]=(uint8_t)count;++count;}
   if(i<argc)++i;   /* "--" */
   unsigned char dig[16];memset(dig,0x5a,16);EpicManifest m;int rc=prc?prc:gog_install_model(ptr,slot,count,dig,&m);
   if(!game){printf("{\"op\":\"model\",\"rc\":%d",rc);
    if(!rc){printf(",\"format\":%d,\"files\":[",m.format);for(uint32_t f=0;f<m.file_count;++f){const EpicManifestFile *x=&m.files[f];printf("%s{\"name\":",f?",":"");str(x->name);
      printf(",\"size\":%" PRIu64 ",\"flags\":%u,\"parts\":%u,\"md5\":\"",x->size,x->flags,x->part_count);for(int k=0;k<16;++k)printf("%02x",x->sha[k]);printf("\"}");}
     printf("],\"chunks\":%u,\"groups\":[",m.chunk_count);for(uint32_t c=0;c<m.chunk_count;++c)printf("%s%u",c?",":"",m.chunks[c].group);
     printf("],\"download\":%" PRIu64 ",\"install\":%" PRIu64 "",m.download_size,m.install_size);}
    printf("}\n");}
   else{GogPlan *p=calloc(1,sizeof(*p));p->product=1207658930;p->products[0]=1207658930;p->product_count=1;snprintf(p->language,sizeof(p->language),"pl-PL");snprintf(p->build.build_id,sizeof(p->build.build_id),"77");
    GogInstallInfo info;int br=rc?rc:gog_install_info_build(game,p,(2u<<28)|5,&m,NULL,&info);if(br)memset(&info,0,sizeof(info));info_json(br,&info);free(p);}
   if(!rc)epic_manifest_free(&m);for(unsigned k=0;k<count;++k)gog_depot_manifest_free(&d[k]);}
  else return 2;
 }
 MemoryStats s;memory_stats(&s);printf("{\"memory_current\":%llu}\n",(unsigned long long)s.current);return 0;
}
