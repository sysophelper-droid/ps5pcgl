/* SPDX-License-Identifier: GPL-3.0-or-later
 * Host harness for src/steamworks_layer.c (WP-G): tab-separated commands on
 * stdin, one JSON line per command. Test-only code. */
#include "steamworks_layer.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>

static struct {int event,result,error;} DIAG[1024];static int ndiag;
void diag_emit(diag_event e,int result,int error){if(ndiag<1024){DIAG[ndiag].event=(int)e;DIAG[ndiag].result=result;DIAG[ndiag].error=error;++ndiag;}}
static char FAULT_STEP[64];static int FAULT_EXIT;
int steamworks_test_fault(const char *step){if(FAULT_STEP[0]&&!strcmp(step,FAULT_STEP)){if(FAULT_EXIT){fflush(stdout);_exit(77);}FAULT_STEP[0]=0;return 1;}return 0;}
static void jstr(const char *s){putchar('"');for(;*s;++s){unsigned char c=(unsigned char)*s;if(c=='"'||c=='\\')printf("\\%c",c);else if(c<0x20)printf("\\u%04x",c);else putchar(c);}putchar('"');}
static size_t ids(const char *s,uint32_t *out,size_t cap){size_t n=0;while(s&&*s&&n<cap){char *end;out[n++]=(uint32_t)strtoul(s,&end,10);s=*end==','?end+1:end;if(end==s&&!*end)break;}return n;}
static size_t unhex(const char *s,unsigned char *out,size_t cap){size_t n=0;while(s&&s[0]&&s[1]&&n<cap){unsigned v;sscanf(s,"%2x",&v);out[n++]=(unsigned char)v;s+=2;}return n;}
static void result(const char *cmd,int rc,const SteamworksResult *r){
 printf("{\"cmd\":\"%s\",\"rc\":%d,\"status\":%d,\"error\":%d,\"found\":%u,\"swapped\":%u,\"current\":%u,\"restored\":%u,\"skipped\":%u,\"interfaces\":%u,\"input_sets\":%u,\"added\":%u,\"path\":",cmd,rc,r->status,r->error,r->found,r->swapped,r->current,r->restored,r->skipped,r->interfaces,r->input_sets,r->added);
 jstr(r->path);printf(",\"message\":");jstr(steamworks_message(r->status));printf("}\n");
}
/* "a,b,c" -> steamworks_language_bit mask; mask -> JSON list of names (settings order). */
static uint32_t lang_mask(const char *s){uint32_t m=0;char w[40];while(s&&*s){size_t n=strcspn(s,",");snprintf(w,sizeof(w),"%.*s",(int)(n<39?n:39),s);m|=steamworks_language_bit(w);s+=n;if(*s)++s;}return m;}
static void lang_names(uint32_t m){uint8_t c[STEAMWORKS_LANGUAGE_CHOICES];unsigned n=m?steamworks_language_choices(m,c,STEAMWORKS_LANGUAGE_CHOICES):0;
 putchar('[');for(unsigned i=0;i<n;++i){printf("%s",i?",":"");jstr(steamworks_language_choice(c[i]));}putchar(']');}
static uint32_t id_languages;   /* idlangs: SteamworksIdentity.languages of the next apply */
static uint8_t id_qd_gamepad;   /* qdpad: SteamworksIdentity.qd_gamepad of the next apply */
static uint32_t id_apps[32];static size_t id_app_count;   /* ownedapps: SteamworksIdentity.owned_apps of the next apply */
static SteamInputMap id_input;static int id_input_on;   /* inputset/inputempty/inputnone: SteamworksIdentity.input of the next apply */
static void local_json(const SteamworksLocal *l){
 printf("\"verdict\":%d,\"dlls\":%u,\"valve\":%u,\"layered\":%u,\"foreign\":%u,\"unsigned\":%u,\"add\":%u,\"loader\":%u,\"markers\":%u,\"appids\":[",
  l->verdict,l->dlls,l->valve,l->layered,l->foreign,l->unsigned_dlls,l->add,l->loader,l->markers);
 for(unsigned i=0;i<l->appid_count;++i)printf("%s[%u,%u]",i?",":"",l->appid[i],l->appid_source[i]);printf("],\"loader_exe\":");jstr(l->loader_exe);
}
/* sdk: owns() answers 1 for the listed ids, -2 (saved catalog only) for 218, 0 otherwise. */
static uint32_t sdk_owned[16];static size_t sdk_count;
static int sdk_owns(void *ctx,uint32_t appid){(void)ctx;for(size_t i=0;i<sdk_count;++i)if(sdk_owned[i]==appid)return 1;return appid==218?-2:0;}
int main(void){
 static SteamCloudRule rules[STEAM_APPINFO_CLOUD];size_t nrules=0;char line[65536];setvbuf(stdout,NULL,_IOLBF,0);
 while(fgets(line,sizeof(line),stdin)){line[strcspn(line,"\n")]=0;char *a[20]={0};int n=0;char *p=line;while(p&&n<20){a[n++]=p;p=strchr(p,'\t');if(p)*p++=0;}
  const char *c=a[0];if(!c||!*c)continue;
  if(!strcmp(c,"rule")){SteamCloudRule *r=&rules[nrules++];memset(r,0,sizeof(*r));snprintf(r->root,sizeof(r->root),"%s",a[1]);snprintf(r->path,sizeof(r->path),"%s",a[2]);r->os_windows=(uint8_t)atoi(a[3]);r->os_other=(uint8_t)atoi(a[4]);printf("{\"cmd\":\"rule\"}\n");}
  else if(!strcmp(c,"apply")){
   /* apply root emu appid steamid owned lic_appid lic_steamid dlcs depots language name country ticket_hex enc_hex */
   static uint32_t dlc[5000],dep[300];static unsigned char ticket[5000],enc[5000];
   SteamworksIdentity id={0};id.appid=(uint32_t)strtoul(a[3],NULL,10);id.steamid=strtoull(a[4],NULL,10);id.owned_dlc=dlc;id.owned_dlc_count=ids(a[8],dlc,5000);id.depots=dep;id.depot_count=ids(a[9],dep,300);
   id.language=a[10]&&*a[10]?a[10]:NULL;static char rawname[256];if(a[11]&&!strncmp(a[11],"hex:",4)){size_t k=unhex(a[11]+4,(unsigned char *)rawname,255);rawname[k]=0;id.account_name=rawname;}else id.account_name=a[11];id.country=a[12]&&*a[12]?a[12]:NULL;id.ownership_ticket=ticket;id.ownership_ticket_size=unhex(a[13],ticket,5000);id.encrypted_ticket=enc;id.encrypted_ticket_size=unhex(a[14],enc,5000);
   id.cloud=rules;id.cloud_count=nrules;id.languages=id_languages;id.qd_gamepad=id_qd_gamepad;id.owned_apps=id_app_count?id_apps:NULL;id.owned_app_count=id_app_count;id.input=id_input_on?&id_input:NULL;
   SteamworksLicense lic={(uint32_t)strtoul(a[6],NULL,10),strtoull(a[7],NULL,10),(uint8_t)atoi(a[5])};SteamworksResult r;memset(&r,0x5a,sizeof(r));
   /* client: two more fields, arch and the install-relative folder of steam_appid.txt */
   int client=a[15]&&*a[15];
   int rc=client?steamworks_apply_client(a[1],a[2],atoi(a[15]),a[16]?a[16]:"",&id,!strcmp(a[5],"null")?NULL:&lic,&r):steamworks_apply(a[1],a[2],&id,!strcmp(a[5],"null")?NULL:&lic,&r);
   result(client?"client":"apply",rc,&r);}
  else if(!strcmp(c,"ready")){printf("{\"cmd\":\"ready\",\"ready\":%d,\"present\":%d}\n",steamworks_client_ready(a[1],atoi(a[2])),steamworks_client_present(a[3]));}
  else if(!strcmp(c,"restore")){SteamworksResult r;int rc=steamworks_restore(a[1],NULL,&r);result("restore",rc,&r);}
  else if(!strcmp(c,"forget")){SteamworksResult r;int rc=steamworks_forget(a[1],&r);result("forget",rc,&r);}
  else if(!strcmp(c,"find")){static char paths[STEAMWORKS_FOUND_MAX][STEAMWORKS_PATH_MAX];unsigned cnt=0;int rc=steamworks_find(a[1],paths,STEAMWORKS_FOUND_MAX,&cnt);printf("{\"cmd\":\"find\",\"rc\":%d,\"paths\":[",rc);for(unsigned i=0;i<cnt;++i){printf("%s",i?",":"");jstr(paths[i]);}printf("]}\n");}
  else if(!strcmp(c,"interfaces")){static char out[16384];unsigned cnt=0;int rc=steamworks_interfaces_file(a[1],out,sizeof(out),&cnt);printf("{\"cmd\":\"interfaces\",\"rc\":%d,\"count\":%u,\"text\":",rc,cnt);jstr(rc?"":out);
   size_t sz=0;FILE *f=fopen(a[1],"rb");unsigned char *buf=NULL;if(f){fseek(f,0,SEEK_END);sz=(size_t)ftell(f);fseek(f,0,SEEK_SET);buf=malloc(sz+1);if(fread(buf,1,sz,f)!=sz)sz=0;fclose(f);}
   static char mem[16384];unsigned c2=0;int rc2=steamworks_interfaces(buf,sz,mem,sizeof(mem),&c2);free(buf);printf(",\"memory_rc\":%d,\"same\":%d}\n",rc2,!rc&&!rc2&&!strcmp(out,mem)&&cnt==c2);}
  else if(!strcmp(c,"small")){char out[8];unsigned cnt=0;int rc=steamworks_interfaces((const unsigned char *)"SteamUser021\0SteamUtils010",26,out,sizeof(out),&cnt);printf("{\"cmd\":\"small\",\"rc\":%d}\n",rc);}
  else if(!strcmp(c,"pe")){unsigned char b[4096];size_t k=0;FILE *f=fopen(a[1],"rb");if(f){k=fread(b,1,sizeof(b),f);fclose(f);}printf("{\"cmd\":\"pe\",\"arch\":%d}\n",steamworks_pe_arch(b,k));}
  else if(!strcmp(c,"remote")){char out[2048];int rc=steamworks_remote_dir(a[1],strtoull(a[2],NULL,10),(uint32_t)strtoul(a[3],NULL,10),out,sizeof(out));printf("{\"cmd\":\"remote\",\"rc\":%d,\"path\":",rc);jstr(rc?"":out);printf("}\n");
   char tiny[16];int rc2=steamworks_remote_dir(a[1],1,1,tiny,sizeof(tiny));printf("{\"cmd\":\"remote_small\",\"rc\":%d}\n",rc2);}
  else if(!strcmp(c,"inputset")){
   /* inputset <name> <lines joined by '|'>: one more set of the next apply's Steam Input map */
   SteamInputSet *t=&id_input.set[id_input.count++];snprintf(t->name,sizeof(t->name),"%s",a[1]);snprintf(t->text,sizeof(t->text),"%s",a[2]?a[2]:"");for(char *q=t->text;*q;++q)if(*q=='|')*q='\n';
   id_input_on=1;printf("{\"cmd\":\"inputset\",\"count\":%u}\n",id_input.count);}
  else if(!strcmp(c,"inputempty")){memset(&id_input,0,sizeof(id_input));id_input_on=1;printf("{\"cmd\":\"inputempty\"}\n");}
  else if(!strcmp(c,"inputnone")){memset(&id_input,0,sizeof(id_input));id_input_on=0;printf("{\"cmd\":\"inputnone\"}\n");}
  else if(!strcmp(c,"signed")){errno=0;int v=steamworks_valve_signed(a[1]);printf("{\"cmd\":\"signed\",\"rc\":%d,\"errno\":%d}\n",v,v<0?errno:0);}
  else if(!strcmp(c,"local")){
   /* local <root> <exe> <import_arch> <match_appid> */
   SteamworksLocal l;errno=0;int rc=steamworks_local_inspect(a[1],a[2],atoi(a[3]),(uint32_t)strtoul(a[4],NULL,10),&l);printf("{\"cmd\":\"local\",\"rc\":%d,\"errno\":%d,",rc,rc?errno:0);local_json(&l);printf("}\n");}
  else if(!strcmp(c,"applylocal")){
   /* applylocal <root> <exe> <import_arch> <match_appid> <emu> <steamid> <owned> [verdict override]: inspect, then apply with its first candidate */
   SteamworksLocal l;int irc=steamworks_local_inspect(a[1],a[2],atoi(a[3]),(uint32_t)strtoul(a[4],NULL,10),&l);if(a[8]&&*a[8])l.verdict=atoi(a[8]);
   SteamworksIdentity id={0};id.appid=l.appid_count?l.appid[0]:1;id.steamid=strtoull(a[6],NULL,10);id.language="english";id.input=id_input_on?&id_input:NULL;
   SteamworksLicense lic={id.appid,id.steamid,(uint8_t)atoi(a[7])};SteamworksResult r;memset(&r,0x5a,sizeof(r));
   int rc=steamworks_apply_local(a[1],a[2],&l,a[5],&id,&lic,&r);printf("{\"cmd\":\"applylocal\",\"inspect\":%d,\"appid\":%u,\"verdict\":%d,\"rc\":%d,\"status\":%d,\"error\":%d,\"found\":%u,\"swapped\":%u,\"current\":%u,\"added\":%u,\"path\":",irc,id.appid,l.verdict,rc,r.status,r.error,r.found,r.swapped,r.current,r.added);jstr(r.path);printf("}\n");}
  else if(!strcmp(c,"qdpad")){id_qd_gamepad=(uint8_t)atoi(a[1]);printf("{\"cmd\":\"qdpad\"}\n");}
  else if(!strcmp(c,"ownedapps")){id_app_count=ids(a[1],id_apps,32);printf("{\"cmd\":\"ownedapps\",\"count\":%zu}\n",id_app_count);}
  else if(!strcmp(c,"sdk")){
   /* sdk <owned ids> <appid> <capacity>: steamworks_source_sdk_owned */
   sdk_count=ids(a[1],sdk_owned,16);uint32_t out[8]={0};unsigned cap=a[3]?(unsigned)atoi(a[3]):8;if(cap>8)cap=8;
   unsigned k=steamworks_source_sdk_owned(sdk_owns,NULL,(uint32_t)strtoul(a[2],NULL,10),out,cap);unsigned none=steamworks_source_sdk_owned(NULL,NULL,1,out+k,cap-k);
   printf("{\"cmd\":\"sdk\",\"null_owns\":%u,\"apps\":[",none);for(unsigned i=0;i<k;++i)printf("%s%u",i?",":"",out[i]);printf("]}\n");}
  else if(!strcmp(c,"idlangs")){id_languages=lang_mask(a[1]);printf("{\"cmd\":\"idlangs\",\"mask\":%u}\n",id_languages);}
  else if(!strcmp(c,"effective")){
   /* effective <wanted|-> <supported list>: resolution, reason, note and the picker list */
   uint32_t m=lang_mask(a[2]);int reason=-1;const char *w=a[1]&&strcmp(a[1],"-")?a[1]:NULL;const char *l=steamworks_language_effective(w,m,&reason);
   char note[96];int nl=steamworks_language_note(w,l,reason,note,sizeof(note));char tiny[8];int nt=steamworks_language_note(w,l,reason,tiny,sizeof(tiny));
   uint8_t ch[STEAMWORKS_LANGUAGE_CHOICES];unsigned nc=steamworks_language_choices(m,ch,STEAMWORKS_LANGUAGE_CHOICES);
   printf("{\"cmd\":\"effective\",\"mask\":%u,\"language\":",m);jstr(l);printf(",\"reason\":%d,\"note\":",reason);jstr(note);
   printf(",\"note_len\":%d,\"tiny_rc\":%d,\"choices\":%u,\"first\":",nl,nt,nc);jstr(nc?steamworks_language_choice(ch[0]):"");printf("}\n");}
  else if(!strcmp(c,"depotlangs")){
   /* depotlangs <lang[:lv|:mac],...>: one depot per entry ("" = no language attribute) */
   static SteamAppInstallInfo info;memset(&info,0,sizeof(info));const char *p=a[1]?a[1]:"";
   while(*p&&info.depot_count<STEAM_APPINFO_DEPOTS){size_t n=strcspn(p,",");char w[40];snprintf(w,sizeof(w),"%.*s",(int)(n<39?n:39),p);
    SteamDepotInfo *d=&info.depots[info.depot_count++];d->depot_id=100+info.depot_count;d->os_windows=1;char *opt=strchr(w,':');
    if(opt){*opt++=0;if(!strcmp(opt,"lv"))d->lowviolence=1;else if(!strcmp(opt,"cn"))d->other_realm=1;else if(!strcmp(opt,"mac")){d->os_windows=0;d->os_other=1;}}
    snprintf(d->language,sizeof(d->language),"%s",w);p+=n;if(*p)++p;}
   uint32_t m=steamworks_languages_of_depots(&info);printf("{\"cmd\":\"depotlangs\",\"mask\":%u,\"names\":",m);lang_names(m);printf("}\n");}
  else if(!strcmp(c,"lang")){printf("{\"cmd\":\"lang\",\"valid\":%d}\n",steamworks_language_valid(a[1]));}
  else if(!strcmp(c,"syslang")){steamworks_test_system_language(atoi(a[1]),atoi(a[2]));const char *o=a[3]&&strcmp(a[3],"-")?a[3]:NULL;
   printf("{\"cmd\":\"syslang\",\"system\":");jstr(steamworks_system_language());printf(",\"resolved\":");jstr(steamworks_language_resolve(o));printf("}\n");}
  else if(!strcmp(c,"choices")){printf("{\"cmd\":\"choices\",\"list\":[");for(unsigned i=0;i<=STEAMWORKS_LANGUAGE_CHOICES;++i){printf("%s[",i?",":"");jstr(steamworks_language_choice(i));printf(",%u,",steamworks_language_index(steamworks_language_choice(i)));jstr(steamworks_language_label(steamworks_language_choice(i)));printf(",%d]",steamworks_language_valid(steamworks_language_choice(i)));}
   printf("],\"map\":[");for(int v=-1;v<=32;++v){printf("%s",v>-1?",":"");jstr(steamworks_language_for_system(v));}printf("]}\n");}
  else if(!strcmp(c,"messages")){int ok=1;for(int i=0;i<STEAMWORKS_E_COUNT;++i){const char *m=steamworks_message(i);if(!m||!*m||strstr(m,"Nieznany"))ok=0;}printf("{\"cmd\":\"messages\",\"ok\":%d,\"license\":",ok);jstr(steamworks_message(STEAMWORKS_E_LICENSE));printf(",\"unknown\":");jstr(steamworks_message(99));printf("}\n");}
  else if(!strcmp(c,"fault")){snprintf(FAULT_STEP,sizeof(FAULT_STEP),"%s",a[1]);FAULT_EXIT=a[2]&&!strcmp(a[2],"exit");printf("{\"cmd\":\"fault\"}\n");}
  else if(!strcmp(c,"end"))break;
  else{fprintf(stderr,"unknown %s\n",c);return 3;}
 }
 MemoryStats m;memory_stats(&m);printf("{\"cmd\":\"end\",\"memory\":%llu,\"peak\":%llu,\"diag\":[",(unsigned long long)m.current,(unsigned long long)m.peak);
 for(int i=0;i<ndiag;++i)printf("%s[%d,%d,%d]",i?",":"",DIAG[i].event,DIAG[i].result,DIAG[i].error);printf("]}\n");return 0;
}
