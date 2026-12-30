/* SPDX-License-Identifier: GPL-3.0-or-later
 * Fake CM layer for the download manager harness: the depot requests of
 * steam_depot.h and the Steam Cloud API of steam_cloud.h, driven by a text
 * configuration (path in DM_FAKE_CONFIG, re-read on every call):
 *   app <appid> <build> <name> [cloud]
 *   depot <appid> <depot> <gid> <size> <download> <dlc|0> <from|0> <lang|-> <arch> [lowviolence]
 *   key <depot> <64 hex>
 *   server <vhost> <port> [nohttps]   nohttps: https_support missing (kept, sorted last)
 *   codeapp <depot> <appid>  manifest codes of depot only for that app (else EResult 15)
 *   code <first>            manifest codes are first, first+1, ... (per call)
 *   fail <op> <times> <rc> <eresult>   op: appinfo key code servers owns
 *   deny <depot>            depot key refused (EResult 15)
 *   codedeny <depot>        the depot's manifest request code refused (EResult 15; its key is given)
 *   cloud <status>          steam_cloud_check result status (STEAM_CLOUD_*)
 *   delay <op> <ms>
 *   dlclist <appid> <list>  extended/listofdlc of the appinfo text (comma list, verbatim)
 *   ownsapp <appid>         an app listed in the account's packages (steam_native_owns_app)
 * Login/catalog/covers come from native_adapter_fake.c (owned apps 20, 30, DLC 40). */
#include "steam_depot.h"
#include "steam_cloud.h"
#include "i18n.h"
#include "steam_transport.h"
#include "memory_budget.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum {OP_APPINFO,OP_KEY,OP_CODE,OP_SERVERS,OP_OWNS,OP_CLOUD_CHECK,OP_CLOUD_APPLY,OP_CLOUD_INTENT,OP_APPTEXT,OP_ACCESS,OP_COUNT};
static const char *const OPS[OP_COUNT]={"appinfo","key","code","servers","owns","cloud_check","cloud_apply","cloud_intent","apptext","access"};
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static unsigned calls[OP_COUNT],failed_calls[OP_COUNT];
static unsigned long long code_next;int code_seen;
static int op_index(const char *s){for(int i=0;i<OP_COUNT;++i)if(!strcmp(OPS[i],s))return i;return -1;}
unsigned dm_fake_calls(int op){pthread_mutex_lock(&lock);unsigned n=op>=0&&op<OP_COUNT?calls[op]:0;pthread_mutex_unlock(&lock);return n;}
const char *dm_fake_op_name(int op){return op>=0&&op<OP_COUNT?OPS[op]:"";}
int dm_fake_op_count(void){return OP_COUNT;}

/* Reads the config; *fail: rc for this call of op (0 = succeed). */
typedef struct {char line[512];} Line;
static FILE *config(void){const char *p=getenv("DM_FAKE_CONFIG");return p?fopen(p,"r"):NULL;}
static int begin_call(int op,int *eresult){
 FILE *f=config();int rc=0,er=0;unsigned delay=0;char line[512];
 pthread_mutex_lock(&lock);unsigned n=calls[op]++;(void)n;
 while(f&&fgets(line,sizeof(line),f)){
  char w[32],o[32];unsigned times;int r,e;
  if(sscanf(line,"%31s %31s %u %d %d",w,o,&times,&r,&e)==5&&!strcmp(w,"fail")&&op_index(o)==op&&failed_calls[op]<times){++failed_calls[op];rc=r;er=e;}
  if(sscanf(line,"%31s %31s %u",w,o,&times)==3&&!strcmp(w,"delay")&&op_index(o)==op)delay=times;
 }
 pthread_mutex_unlock(&lock);
 if(f)fclose(f);
 if(delay)usleep(delay*1000u);
 if(eresult)*eresult=rc?er:1;
 return rc;
}
static int hexval(int c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;}

int steam_native_app_info(SteamNative *s,uint32_t appid,SteamAppInstallInfo *out,int *eresult){
 (void)s;int rc=begin_call(OP_APPINFO,eresult);if(rc)return rc;
 memset(out,0,sizeof(*out));FILE *f=config();if(!f)return STEAM_IO_ERROR;char line[512];int found=0;
 while(fgets(line,sizeof(line),f)){
  char w[32],name[200],extra[32]="";unsigned a,build;
  if(sscanf(line,"%31s %u %u %199s %31s",w,&a,&build,name,extra)>=4&&!strcmp(w,"app")&&a==appid){
   found=1;out->appid=a;out->public_build_id=build;snprintf(out->name,sizeof(out->name),"%s",name);
   for(char *p=out->name;*p;++p)if(*p=='_')*p=' ';
   snprintf(out->install_dir,sizeof(out->install_dir),"game%u",a);out->has_cloud=!strcmp(extra,"cloud");}
  unsigned depot,dlc,from,arch;unsigned long long gid,size,download;char lang[32],flag[32]="";
  if(sscanf(line,"%31s %u %u %llu %llu %llu %u %u %31s %u %31s",w,&a,&depot,&gid,&size,&download,&dlc,&from,lang,&arch,flag)>=10&&!strcmp(w,"depot")&&a==appid&&out->depot_count<STEAM_APPINFO_DEPOTS){
   SteamDepotInfo *d=&out->depots[out->depot_count++];d->depot_id=depot;d->manifest_gid=gid;d->size=size;d->download=download;d->dlc_appid=dlc;d->depot_from_app=from;
   d->needs_owner=from&&from!=appid&&!gid;d->shared_install=!strcmp(flag,"shared");
   d->os_other=!strcmp(flag,"linux");d->os_windows=!d->os_other;d->arch=(uint8_t)arch;if(strcmp(lang,"-"))snprintf(d->language,sizeof(d->language),"%s",lang);d->lowviolence=!strcmp(flag,"lowviolence");}
 }
 fclose(f);
 if(!found){if(eresult)*eresult=1;return STEAM_IO_NOT_FOUND;}
 return 0;
}
static int fake_branch(SteamNative *s,uint32_t appid,SteamAppInstallInfo *out,int *eresult,const char *branch,SteamBranchList *list,int owner){
 int rc=steam_native_app_info(s,appid,out,eresult);if(rc)return rc;
 int beta=branch&&*branch;char line[512];FILE *f=config();if(!f)return STEAM_IO_ERROR;
 if(list){list->count=1;strcpy(list->rows[0].name,"public");}
 SteamDepotInfo fallback[STEAM_APPINFO_DEPOTS];
 if(owner)memcpy(fallback,out->depots,sizeof(fallback));
 if(beta)for(unsigned i=0;i<out->depot_count;++i){
  SteamDepotInfo *d=out->depots+i;d->manifest_gid=d->size=d->download=0;}
 int found=0;
 while(fgets(line,sizeof(line),f)){
  unsigned id,build,depot;unsigned long long gid,size,download;
  if(sscanf(line,"beta %u %u",&id,&build)==2&&id==appid){
   if(list){list->count=2;strcpy(list->rows[1].name,"legacy");}
   if(beta&&!strcmp(branch,"legacy")){strcpy(out->branch,branch);out->build_id=build;found=1;}}
  if(beta&&sscanf(line,"encrypted %u %u",&id,&depot)==2&&id==appid)
   for(unsigned i=0;i<out->depot_count;++i)if(out->depots[i].depot_id==depot)out->depots[i].encrypted=1;
  if(beta&&sscanf(line,"manifest %u %llu %llu %llu",&depot,&gid,&size,&download)==4)
   for(unsigned i=0;i<out->depot_count;++i)if(out->depots[i].depot_id==depot){SteamDepotInfo *d=out->depots+i;
    if(!d->needs_owner){d->manifest_gid=gid;d->size=size;d->download=download;}}
 }
 fclose(f);
 if(owner&&beta)for(unsigned i=0;i<out->depot_count;++i){
  SteamDepotInfo *d=out->depots+i;
  if(!d->manifest_gid&&!d->encrypted){*d=fallback[i];d->public_manifest=1;}}
 return beta&&!found&&!owner?STEAM_BRANCH_UNAVAILABLE:0;
}
int steam_native_app_branch(SteamNative *s,uint32_t appid,SteamAppInstallInfo *out,int *eresult,int reuse,const char *branch,SteamBranchList *list){
 (void)reuse;return fake_branch(s,appid,out,eresult,branch,list,0);
}
int steam_native_depot_owner(SteamNative *s,uint32_t appid,SteamAppInstallInfo *out,const char *branch){
 return fake_branch(s,appid,out,NULL,appid==STEAM_REDIST_APP?NULL:branch,NULL,1);
}
int steam_native_app_info_text(SteamNative *s,uint32_t appid,unsigned char **text,size_t *size){
 (void)s;*text=NULL;*size=0;int er=0;int rc=begin_call(OP_APPTEXT,&er);if(rc)return rc;
 FILE *f=config();if(!f)return STEAM_IO_ERROR;char line[512],list[400]="",langs[1200]="";int found=0,app=0;
 while(fgets(line,sizeof(line),f)){char w[32];unsigned a;int at=0;
  if(sscanf(line,"%31s %u %n",w,&a,&at)>=2&&a==appid){
   if(!strcmp(w,"app"))app=1;
   if(!strcmp(w,"dlclist")&&at){snprintf(list,sizeof(list),"%s",line+at);list[strcspn(list,"\n")]=0;found=1;}
   /* languages <appid> a,b,c: common/languages ("a" "1" ...) */
   if(!strcmp(w,"languages")&&at){char *p=line+at;p[strcspn(p,"\n")]=0;while(*p){size_t k=strcspn(p,",");size_t used=strlen(langs);
     snprintf(langs+used,sizeof(langs)-used,"\t\t\t\"%.*s\"\t\"1\"\n",(int)k,p);p+=k;if(*p)++p;}}}}
 fclose(f);if(!app)return STEAM_IO_NOT_FOUND;
 char *t=memory_alloc(2000);if(!t)return STEAM_IO_LIMIT;
 int n=snprintf(t,2000,"\"appinfo\"\n{\n\t\"appid\"\t\"%u\"\n\t\"common\"\n\t{\n\t\t\"type\"\t\"Game\"\n%s%s%s\t}\n%s%s%s}\n",appid,
  langs[0]?"\t\t\"languages\"\n\t\t{\n":"",langs,langs[0]?"\t\t}\n":"",
  found?"\t\"extended\"\n\t{\n\t\t\"listofdlc\"\t\"":"",found?list:"",found?"\"\n\t}\n":"");
 *text=(unsigned char *)t;*size=(size_t)n;return 0;
}
int steam_native_owns_depot(SteamNative *s,uint32_t depot){
 (void)s;int er=0;int rc=begin_call(OP_OWNS,&er);if(rc)return rc;
 FILE *f=config();if(!f)return STEAM_IO_ERROR;char line[512];int owned=0;
 while(fgets(line,sizeof(line),f)){char w[32];unsigned d;if(sscanf(line,"%31s %u",w,&d)==2&&!strcmp(w,"owns")&&d==depot)owned=1;}
 fclose(f);return owned;
}
int steam_native_access(SteamNative *s,uint32_t appid,int family,int playing,uint32_t *owner){
 (void)s;(void)appid;(void)playing;int rc=begin_call(OP_ACCESS,NULL);if(rc)return rc;*owner=family>0?1:0;return family>0&&getenv("DM_FAKE_LOST")?STEAM_ACCESS_LOST:0;
}
int steam_native_copy_content(SteamNative *s,uint32_t appid,uint32_t dlc,uint32_t depot){
 (void)s;(void)appid;(void)depot;return dlc==41;
}
int steam_native_personal_app(SteamNative *s,uint32_t appid){
 (void)s;FILE *f=config();if(!f)return STEAM_IO_ERROR;char line[512];int owned=0;
 while(fgets(line,sizeof(line),f)){char w[32];unsigned d;if(sscanf(line,"%31s %u",w,&d)==2&&!strcmp(w,"ownsapp")&&d==appid)owned=1;}
 fclose(f);return owned;
}
int steam_native_depot_key(SteamNative *s,uint32_t appid,uint32_t depot,unsigned char key[32],int *eresult){
 (void)s;(void)appid;int rc=begin_call(OP_KEY,eresult);if(rc)return rc;
 FILE *f=config();if(!f)return STEAM_IO_ERROR;char line[512];int found=0;
 while(fgets(line,sizeof(line),f)){
  char w[32],hex[80];unsigned d;
  if(sscanf(line,"%31s %u",w,&d)==2&&!strcmp(w,"deny")&&d==depot){fclose(f);if(eresult)*eresult=15;return STEAM_IO_PROTOCOL;}
  if(sscanf(line,"%31s %u %79s",w,&d,hex)==3&&!strcmp(w,"key")&&d==depot&&strlen(hex)==64){
   for(int i=0;i<32;++i)key[i]=(unsigned char)(hexval(hex[2*i])*16+hexval(hex[2*i+1]));found=1;}
 }
 fclose(f);if(!found){if(eresult)*eresult=15;return STEAM_IO_PROTOCOL;}
 return 0;
}
int steam_native_manifest_code(SteamNative *s,uint32_t appid,uint32_t depot,uint64_t gid,const char *branch,uint64_t *code,int *eresult){
 (void)s;(void)gid;(void)branch;*code=0;int rc=begin_call(OP_CODE,eresult);if(rc)return rc;
 FILE *f=config();if(!f)return STEAM_IO_ERROR;char line[512];unsigned long long first=4242;int refused=0;
 while(fgets(line,sizeof(line),f)){char w[32];unsigned long long c;unsigned d,a;if(sscanf(line,"%31s %llu",w,&c)==2&&!strcmp(w,"code"))first=c;
  if(sscanf(line,"betacode %llu",&c)==1&&c==gid&&(!branch||strcmp(branch,"legacy")))refused=1;
  if(sscanf(line,"publiccode %llu",&c)==1&&c==gid&&branch)refused=1;
  if(sscanf(line,"%31s %u %u",w,&d,&a)==3&&!strcmp(w,"codeapp")&&d==depot&&a!=appid)refused=1;
  if(sscanf(line,"%31s %u",w,&d)==2&&!strcmp(w,"codedeny")&&d==depot)refused=1;}
 fclose(f);
 /* As steam_native_manifest_code: Steam answers OK without a code -> refusal (EResult 15). */
 if(refused){if(eresult)*eresult=15;return STEAM_IO_PROTOCOL;}
 pthread_mutex_lock(&lock);if(!code_seen){code_next=first;code_seen=1;}*code=code_next++;pthread_mutex_unlock(&lock);
 return 0;
}
int steam_native_cdn_servers(SteamNative *s,SteamCdnServer *out,unsigned capacity,unsigned *count){
 (void)s;int er=0;*count=0;int rc=begin_call(OP_SERVERS,&er);if(rc)return rc;
 FILE *f=config();if(!f)return STEAM_IO_ERROR;char line[512];
 while(fgets(line,sizeof(line),f)){
  char w[32],vhost[128],flag[32]="";unsigned port;
  if(sscanf(line,"%31s %127s %u %31s",w,vhost,&port,flag)>=3&&!strcmp(w,"server")&&*count<capacity){
   SteamCdnServer *v=&out[(*count)++];memset(v,0,sizeof(*v));snprintf(v->host,sizeof(v->host),"cache%u.invalid",*count);snprintf(v->vhost,sizeof(v->vhost),"%s",vhost);
   v->https=strcmp(flag,"nohttps")!=0;v->cell_id=port;snprintf(v->type,sizeof(v->type),"CDN");}
 }
 fclose(f);return *count?0:STEAM_IO_NOT_FOUND;
}
int steam_native_ownership_ticket(SteamNative *s,uint32_t appid,unsigned char **ticket,size_t *size,int *eresult){(void)s;(void)appid;*ticket=NULL;*size=0;if(eresult)*eresult=2;return STEAM_IO_PROTOCOL;}
/* The real selector (pure helper of steam_depot.c) is reproduced through the
 * contract: Windows, language with English fallback, 64-bit preference,
 * owned DLC only, no lowviolence/optional/shared depots. */
static int key_eq(const char *a,const char *b){for(;*a&&*b;++a,++b){char x=*a>='A'&&*a<='Z'?*a+32:*a,y=*b>='A'&&*b<='Z'?*b+32:*b;if(x!=y)return 0;}return !*a&&!*b;}
int steam_depot_select(const SteamAppInstallInfo *info,const char *language,int (*owned_dlc)(void *ctx,uint32_t appid),void *ctx,uint32_t *out,unsigned capacity){
 if(!info||(!out&&capacity)||info->depot_count>STEAM_APPINFO_DEPOTS)return -1;
 unsigned char base[STEAM_APPINFO_DEPOTS]={0};const char *wanted=language&&language[0]?language:"english";int wanted_found=0,has64=0;
 for(uint32_t i=0;i<info->depot_count;++i){const SteamDepotInfo *d=&info->depots[i];
  if(!(d->os_windows||!d->os_other)||d->lowviolence||d->optional||d->other_realm||
     (d->shared_install&&!(d->depot_from_app==STEAM_REDIST_APP&&d->depot_id>=STEAM_REDIST_VC_FIRST&&d->depot_id<=STEAM_REDIST_VC_LAST))||
     (!d->manifest_gid&&!d->encrypted&&!d->needs_owner))continue;
  if(d->dlc_appid&&!(owned_dlc&&owned_dlc(ctx,d->dlc_appid)>0))continue;
  base[i]=1;if(d->language[0]&&key_eq(d->language,wanted))wanted_found=1;}
 if(!wanted_found)wanted="english";
 for(uint32_t i=0;i<info->depot_count;++i){const SteamDepotInfo *d=&info->depots[i];if(base[i]&&d->language[0]&&!key_eq(d->language,wanted))base[i]=0;if(base[i]&&d->arch==STEAM_ARCH_64)has64=1;}
 unsigned count=0;
 for(uint32_t i=0;i<info->depot_count;++i){if(!base[i]||(has64&&info->depots[i].arch==STEAM_ARCH_32))continue;if(count>=capacity)return -1;out[count++]=i;}
 return (int)count;
}

/* ---- Steam Cloud fake: a plan is just its status; apply leaves a marker
 * file "<state_root>/applied-<resolution>" holding the location strings. */
struct SteamCloudPlan {int status,resolution,confirmed;};
static int cloud_rpc_call(void *ctx,const char *method,SteamSlice request,SteamSlice *reply,int *eresult){(void)ctx;(void)method;(void)request;(void)reply;*eresult=1;return 0;}
int steam_cloud_rpc_native(SteamCloudRpc *rpc,SteamNative *session,uint64_t *steamid){
 if(!rpc||!session)return STEAM_IO_PROTOCOL;memset(rpc,0,sizeof(*rpc));rpc->call=cloud_rpc_call;if(steamid)*steamid=76561198000000001ull;return 0;
}
int steam_cloud_check(const SteamCloudLocation *loc,const SteamAppInstallInfo *info,const SteamCloudIo *io,SteamCloudPlan **plan,int *failure){
 *plan=NULL;if(failure)*failure=0;int er=0;int rc=begin_call(OP_CLOUD_CHECK,&er);
 if(rc){if(failure)*failure=STEAM_CLOUD_E_TRANSPORT;return rc;}
 if(!loc||!info||!io||!io->http.send||!loc->prefix_root||!loc->state_root||loc->appid!=info->appid){if(failure)*failure=STEAM_CLOUD_E_ARGUMENT;return STEAM_IO_PROTOCOL;}
 FILE *f=config();int status=info->has_cloud?STEAM_CLOUD_UP_TO_DATE:STEAM_CLOUD_NONE;char line[512];
 while(f&&fgets(line,sizeof(line),f)){char w[32];int st;if(sscanf(line,"%31s %d",w,&st)==2&&!strcmp(w,"cloud"))status=st;}
 if(f)fclose(f);
 SteamCloudPlan *p=memory_calloc(1,sizeof(*p));if(!p){if(failure)*failure=STEAM_CLOUD_E_LOCAL_IO;return STEAM_IO_LIMIT;}
 p->status=status;*plan=p;return 0;
}
void steam_cloud_plan_summary(const SteamCloudPlan *p,SteamCloudSummary *out){memset(out,0,sizeof(*out));if(!p)return;out->status=p->status;out->conflicts=p->status==STEAM_CLOUD_CONFLICT;out->resolution=(uint8_t)p->resolution;out->confirmed=(uint8_t)p->confirmed;out->local_files=2;out->remote_files=3;}
size_t steam_cloud_plan_count(const SteamCloudPlan *p){(void)p;return 0;}
int steam_cloud_plan_item(const SteamCloudPlan *p,size_t i,SteamCloudItem *out){(void)p;(void)i;(void)out;return -1;}
int steam_cloud_resolve(SteamCloudPlan *p,int resolution,int confirm){if(!p||resolution<0||resolution>2)return -1;p->resolution=resolution;p->confirmed=confirm;p->status=STEAM_CLOUD_READY;return 0;}
int steam_cloud_apply(SteamCloudPlan *p,const SteamCloudLocation *loc,const SteamCloudIo *io,SteamCloudOutcome *outcome){
 memset(outcome,0,sizeof(*outcome));int er=0;int rc=begin_call(OP_CLOUD_APPLY,&er);
 if(rc){outcome->failure=STEAM_CLOUD_E_TRANSPORT;return rc;}
 if(!p||p->status!=STEAM_CLOUD_READY||!io){outcome->failure=STEAM_CLOUD_E_NEEDS_CHOICE;return STEAM_IO_PROTOCOL;}
 if(io->progress)io->progress(io->progress_ctx,5,10);
 char path[1200];snprintf(path,sizeof(path),"%s",loc->state_root);char *slash=strrchr(path,'/');if(slash){*slash=0;mkdir(path,0700);}mkdir(loc->state_root,0700);snprintf(path,sizeof(path),"%s/applied-%d",loc->state_root,p->resolution);
 FILE *f=fopen(path,"w");if(!f){outcome->failure=STEAM_CLOUD_E_STATE;return STEAM_IO_ERROR;}
 fprintf(f,"%u\n%llu\n%s\n%s\n%s\n",loc->appid,(unsigned long long)loc->steamid,loc->game_root?loc->game_root:"",loc->prefix_root,loc->state_root);fclose(f);
 if(io->progress)io->progress(io->progress_ctx,10,10);
 outcome->downloaded=1;outcome->uploaded=p->resolution==STEAM_CLOUD_KEEP_LOCAL;outcome->change_number=7;return 0;
}
void steam_cloud_plan_free(SteamCloudPlan *p){memory_free(p);}
int steam_cloud_launch_intent(const SteamCloudLocation *loc,const SteamCloudIo *io,uint32_t *pending,uint32_t *mask){
 (void)loc;(void)io;int er=0;int rc=begin_call(OP_CLOUD_INTENT,&er);if(rc)return rc;*pending=2;*mask=1;return 0;
}
const char *steam_cloud_status_message(int s){(void)s;return "";}
unsigned steam_cloud_status_key(int s){(void)s;return I18N_KEY_COUNT;}
unsigned steam_cloud_failure_key(int f){(void)f;return I18N_KEY_COUNT;}
const char *steam_cloud_failure_message(int f){(void)f;return "";}
/* O2: the fake CM has no shared copy - every request is a fresh answer (the sharing is tested in test_steam_depot). */
int steam_native_app_info_ex(SteamNative *s,uint32_t appid,SteamAppInstallInfo *out,int *eresult,int reuse){(void)reuse;return steam_native_app_info(s,appid,out,eresult);}
int steam_native_app_info_text_ex(SteamNative *s,uint32_t appid,unsigned char **text,size_t *size,int reuse){(void)reuse;return steam_native_app_info_text(s,appid,text,size);}
