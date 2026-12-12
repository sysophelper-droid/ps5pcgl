/* SPDX-License-Identifier: GPL-3.0-or-later
 * Host harness for src/steam_input.c (PEERS item 33a): tab-separated commands on stdin, one JSON line per command.
 * Test-only code. */
#include "steam_input.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct {int event,result,error;} DIAG[256];static int ndiag;
void diag_emit(diag_event e,int result,int error){if(ndiag<256){DIAG[ndiag].event=(int)e;DIAG[ndiag].result=result;DIAG[ndiag].error=error;++ndiag;}}
static void jstr(const char *s){putchar('"');for(;*s;++s){unsigned char c=(unsigned char)*s;if(c=='"'||c=='\\')printf("\\%c",c);else if(c<0x20)printf("\\u%04x",c);else putchar(c);}putchar('"');}
static char *slurp(const char *path,size_t *size){FILE *f=fopen(path,"rb");if(!f)return NULL;fseek(f,0,SEEK_END);long n=ftell(f);fseek(f,0,SEEK_SET);char *b=malloc((size_t)n+1);if(!b){fclose(f);return NULL;}
 *size=fread(b,1,(size_t)n,f);fclose(f);b[*size]=0;return b;}
static void map_json(const SteamInputMap *m){
 printf("\"count\":%u,\"lost\":%u,\"status\":%d,\"sets\":[",m->count,m->lost,m->status);
 for(unsigned i=0;i<m->count;++i){printf("%s[",i?",":"");jstr(m->set[i].name);putchar(',');jstr(m->set[i].text);putchar(']');}
 printf("],\"lost_names\":[");for(unsigned i=0;i<m->lost&&i<STEAM_INPUT_LOST_MAX;++i){printf("%s",i?",":"");jstr(m->lost_name[i]);}putchar(']');
}
int main(void){
 char line[8192];setvbuf(stdout,NULL,_IOLBF,0);static SteamInputMap map;
 while(fgets(line,sizeof(line),stdin)){line[strcspn(line,"\n")]=0;char *a[8]={0};int n=0;char *p=line;while(p&&n<8){a[n++]=p;p=strchr(p,'\t');if(p)*p++=0;}
  const char *c=a[0];if(!c||!*c)continue;
  if(!strcmp(c,"convert")){size_t size=0;char *t=slurp(a[1],&size);errno=0;int rc=steam_input_convert(t,size,atoi(a[2]),&map);printf("{\"cmd\":\"convert\",\"rc\":%d,\"errno\":%d,",rc,rc?errno:0);map_json(&map);printf("}\n");free(t);}
  else if(!strcmp(c,"path")){size_t size=0;char *t=slurp(a[1],&size);char out[512];size_t cap=a[2]?(size_t)atoi(a[2]):sizeof(out);if(cap>sizeof(out))cap=sizeof(out);
   int rc=steam_input_config_path(t,size,out,cap);printf("{\"cmd\":\"path\",\"rc\":%d,\"path\":",rc);jstr(rc?"":out);printf("}\n");free(t);}
  else if(!strcmp(c,"find")){char rel[1024];int rc=steam_input_find_manifest(a[1],rel,sizeof(rel));printf("{\"cmd\":\"find\",\"rc\":%d,\"errno\":%d,\"rel\":",rc,rc<0?errno:0);jstr(rc?"":rel);printf("}\n");}
  else if(!strcmp(c,"load")){int st=steam_input_load(a[1],atoi(a[2]),&map);printf("{\"cmd\":\"load\",\"rc\":%d,",st);map_json(&map);printf("}\n");}
  else if(!strcmp(c,"policy")){printf("{\"cmd\":\"policy\",\"policy\":%d}\n",steam_input_policy((uint32_t)strtoul(a[1],NULL,10),a[2]&&strcmp(a[2],"-")?a[2]:NULL));}
  else if(!strcmp(c,"name")){printf("{\"cmd\":\"name\",\"ok\":%d}\n",steam_input_name_ok(a[1]?a[1]:""));}
  else if(!strcmp(c,"null")){int r1=steam_input_convert(NULL,0,0,&map),r2=steam_input_convert("x",1,0,NULL),r3=steam_input_load(NULL,1,&map);char o[4];int r4=steam_input_config_path(NULL,0,o,4),r5=steam_input_find_manifest(NULL,o,4);
   printf("{\"cmd\":\"null\",\"r\":[%d,%d,%d,%d,%d]}\n",r1,r2,r3,r4,r5);}
  else if(!strcmp(c,"end"))break;
  else{fprintf(stderr,"unknown %s\n",c);return 3;}
 }
 MemoryStats m;memory_stats(&m);printf("{\"cmd\":\"end\",\"memory\":%llu,\"peak\":%llu,\"diag\":[",(unsigned long long)m.current,(unsigned long long)m.peak);
 for(int i=0;i<ndiag;++i)printf("%s[%d,%d,%d]",i?",":"",DIAG[i].event,DIAG[i].result,DIAG[i].error);printf("]}\n");return 0;
}
