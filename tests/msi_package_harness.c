/* SPDX-License-Identifier: GPL-3.0-or-later
 * Harness for src/msi_package.c, src/burn_bundle.c and src/redist_install.c (docs/MSI_PACKAGE.md): one command per run,
 * one JSON object out (memory = managed bytes left afterwards).
 *   cfb <file> <offset>                                   streams of a compound file
 *   table <msi> <table>                                   rows of a table (strings and integers)
 *   install <msi> <offset> <prefix> <work> <beside|-> <builtin32|-> <builtin64|-> [dry]
 *   cond <condition> [name=value]...                      1 true, 0 false, -1 unparseable
 *   burn <bundle> <work>                                  MSI packages handed out (their folders' files)
 *   entries <script> <install_dir_win>                    Run Process entries and their classification
 *   redist <game_root> <install_dir_win> <prefix> <builtin32|-> <builtin64|-> <flags> [program|-] */
#include "burn_bundle.h"
#include "diagnostics.h"
#include "memory_budget.h"
#include "msi_package.h"
#include "redist_install.h"
#include "runtime_prospero.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;}
static unsigned long long left(void){MemoryStats m;memory_stats(&m);return (unsigned long long)m.current;}
static void json_str(const char *s,size_t n){
 putchar('"');for(size_t i=0;i<n;++i){unsigned char c=(unsigned char)s[i];if(c=='"'||c=='\\')printf("\\%c",c);else if(c<0x20||c>0x7e)printf("\\u%04x",c);else putchar(c);}putchar('"');}
static const char *opt(const char *s){return strcmp(s,"-")?s:NULL;}
static char **props;static int nprops;
static const char *prop(void *ctx,const char *name,size_t n,size_t *len){
 (void)ctx;for(int i=0;i<nprops;++i){const char *eq=strchr(props[i],'=');if(eq&&(size_t)(eq-props[i])==n&&!memcmp(props[i],name,n)){*len=strlen(eq+1);return eq+1;}}
 return NULL;}
static int burn_fn(void *ctx,const char *msi,const char *dir,const char *id){
 int *first=ctx;printf("%s{\"id\":",*first?"":",");*first=0;json_str(id,strlen(id));
 const char *leaf=strrchr(msi,'/');printf(",\"msi\":");json_str(leaf+1,strlen(leaf+1));printf(",\"files\":{");
 DIR *d=opendir(dir);struct dirent *e;int f=1;
 while(d&&(e=readdir(d))){if(e->d_name[0]=='.')continue;char p[2048];struct stat st;snprintf(p,sizeof(p),"%s/%s",dir,e->d_name);if(stat(p,&st))continue;
  printf("%s",f?"":",");f=0;json_str(e->d_name,strlen(e->d_name));printf(":%lld",(long long)st.st_size);}
 if(d)closedir(d);printf("}}");return 0;}
int main(int argc,char **argv){
 if(argc==4&&!strcmp(argv[1],"cfb")){
  int fd=open(argv[2],O_RDONLY);struct stat st;MsiCfb *c=NULL;off_t off=atoll(argv[3]);
  if(fd<0||fstat(fd,&st))return 2;
  int rc=msi_cfb_open(&c,fd,off,(uint64_t)(st.st_size-off)),e=errno;
  printf("{\"rc\":%d,\"errno\":%d,\"streams\":{",rc,rc?e:0);
  for(unsigned i=0;c&&i<msi_cfb_count(c);++i){const char *n=msi_cfb_name(c,i);printf("%s",i?",":"");json_str(n,strlen(n));
   unsigned char *d=NULL;size_t sz=0;int r=msi_cfb_read(c,i,1u<<30,&d,&sz);
   unsigned long long sum=0;for(size_t k=0;k<sz;++k)sum=sum*31+d[k];off_t at;int ext=msi_cfb_extent(c,i,&at);
   printf(":{\"size\":%llu,\"read\":%d,\"sum\":%llu,\"contiguous\":%d}",(unsigned long long)msi_cfb_size(c,i),r,sum,!ext);memory_free(d);}
  msi_cfb_close(c);close(fd);printf("},\"memory\":%llu}\n",left());return 0;}
 if(argc==4&&!strcmp(argv[1],"table")){
  int fd=open(argv[2],O_RDONLY);struct stat st;MsiDb *db=NULL;MsiTable t;memset(&t,0,sizeof(t));
  if(fd<0||fstat(fd,&st))return 2;
  int rc=msi_db_open(&db,fd,0,(uint64_t)st.st_size);if(!rc)rc=msi_table_read(db,argv[3],&t);
  printf("{\"rc\":%d,\"errno\":%d,\"columns\":[",rc,rc?errno:0);
  for(unsigned c=0;c<t.count;++c){printf("%s",c?",":"");json_str(t.column[c],strlen(t.column[c]));}
  printf("],\"rows\":[");
  for(unsigned r=0;r<t.rows;++r){printf("%s[",r?",":"");
   for(unsigned c=0;c<t.count;++c){size_t n;long long v;const char *s=msi_cell_text(&t,r,(int)c,&n);printf("%s",c?",":"");
    if(s)json_str(s,n);else if(msi_cell_int(&t,r,(int)c,&v))printf("%lld",v);else printf("null");}
   printf("]");}
  msi_table_free(&t);msi_db_close(db);close(fd);printf("],\"memory\":%llu}\n",left());return 0;}
 if((argc==9||argc==10)&&!strcmp(argv[1],"install")){
  MsiInstallOptions o={argv[4],argv[5],opt(argv[7]),opt(argv[8]),opt(argv[6]),argc==10?MSI_INSTALL_DRY_RUN:0};
  MsiInstallReport r;MsiTargetList l={0};
  int rc=msi_package_install(argv[2],(off_t)atoll(argv[3]),0,&o,&r,&l);
  printf("{\"rc\":%d,\"error\":%d,\"files\":%u,\"kept\":%u,\"builtin\":%u,\"size_mismatch\":%u,\"registry\":%u,\"keys\":%u,\"cabinets\":%u,"
         "\"skipped_files\":%u,\"per_user_files\":%u,\"assembly_files\":%u,\"unsupported_files\":%u,\"skipped_registry\":%u,"
         "\"custom_actions\":%u,\"self_reg\":%u,\"path_entries\":%u,\"planned_files\":%u,\"planned_bytes\":%llu,\"written_bytes\":%llu,\"targets\":",
         rc,r.error,r.files,r.kept,r.builtin,r.size_mismatch,r.registry,r.keys,r.cabinets,r.skipped_files,r.per_user_files,r.assembly_files,
         r.unsupported_files,r.skipped_registry,r.custom_actions,r.self_reg,r.path_entries,r.planned_files,(unsigned long long)r.planned_bytes,
         (unsigned long long)r.written_bytes);
  json_str(l.text?l.text:"",l.size);memory_free(l.text);
#ifdef RUNTIME_REG_DEFAULT_VALUE
  printf(",\"default_values\":1");
#else
  printf(",\"default_values\":0");
#endif
  printf(",\"memory\":%llu}\n",left());return 0;}
 if(argc>=3&&!strcmp(argv[1],"cond")){
  props=argv+3;nprops=argc-3;int v=msi_condition(argv[2],strlen(argv[2]),prop,NULL);
  printf("{\"value\":%d,\"memory\":%llu}\n",v,left());return 0;}
 if(argc==4&&!strcmp(argv[1],"burn")){
  int first=1;BurnReport r;printf("{\"packages\":[");
  int n=burn_bundle_packages(argv[2],argv[3],burn_fn,&first,&r);int e=errno;
  printf("],\"rc\":%d,\"errno\":%d,\"containers\":%u,\"all\":%u,\"msi\":%u,\"other\":%u,\"skipped\":%u,\"delivered\":%u,\"error\":%d,\"detect\":%d,\"memory\":%llu}\n",
         n,n<0?e:0,r.containers,r.packages,r.msi_packages,r.other_packages,r.skipped,r.delivered,r.error,burn_bundle_detect(argv[2]),left());return 0;}
 if(argc==4&&!strcmp(argv[1],"entries")){
  int fd=open(argv[2],O_RDONLY);struct stat st;if(fd<0||fstat(fd,&st))return 2;
  char *text=malloc((size_t)st.st_size+1);if(read(fd,text,(size_t)st.st_size)!=st.st_size)return 2;close(fd);
  RedistEntry *e=calloc(64,sizeof(RedistEntry));unsigned n=0;
  int rc=redist_install_entries(text,(size_t)st.st_size,argv[3],e,64,&n);
  printf("{\"rc\":%d,\"entries\":[",rc);
  for(unsigned i=0;i<n;++i){char rel[512];int a=redist_install_classify(&e[i],argv[3],rel,sizeof(rel));
   printf("%s{\"name\":",i?",":"");json_str(e[i].name,strlen(e[i].name));printf(",\"process\":");json_str(e[i].process,strlen(e[i].process));
   printf(",\"command\":");json_str(e[i].command,strlen(e[i].command));printf(",\"has_run_key\":");json_str(e[i].has_run_key,strlen(e[i].has_run_key));
   printf(",\"action\":%d,\"relative\":",a);json_str(rel,strlen(rel));printf("}");}
  free(text);free(e);printf("],\"memory\":%llu}\n",left());return 0;}
 if((argc==8||argc==9)&&!strcmp(argv[1],"redist")){
  RedistInstallOptions o={argv[2],argv[3],argv[4],opt(argv[5]),opt(argv[6]),(unsigned)atoi(argv[7]),argc==9?opt(argv[8]):NULL};RedistInstallReport r;
  int n=redist_install_apply(&o,&r);
  printf("{\"rc\":%d,\"scripts\":%u,\"entries\":%u,\"packages\":%u,\"installed\":%u,\"already\":%u,\"covered\":%u,\"not_run\":%u,\"failed\":%u,"
         "\"files\":%u,\"kept\":%u,\"builtin\":%u,\"registry\":%u,\"skipped\":%u,\"error\":%d,\"memory\":%llu}\n",
         n,r.scripts,r.entries,r.packages,r.installed,r.already,r.covered,r.not_run,r.failed,r.files,r.kept,r.builtin,r.registry,r.skipped,r.error,left());
  return 0;}
 return 2;}
