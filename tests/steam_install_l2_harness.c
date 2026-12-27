/* SPDX-License-Identifier: GPL-3.0-or-later
 * Host harness for night 2026-11-15 L2 (docs/STEAM_INSTALL_L2.md): per-install options (DLC turned off, steamapps path),
 * one folder spelling per install, removal-plan safety, the steamapps link + Windows paths of the .profile, Steam Cloud
 * save folders before a launch and very large manifests. Built with ASan/UBSan by tests/test_steam_install_l2.py; every
 * command prints one JSON line. Test-only code. */
#include "install_store.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include "runtime_prospero.h"
#include "../steam_online/tests/fs_shim.h"
#include "steam_cloud.h"
#include "steam_manifest.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int diag_spell,diag_folders;
void diag_emit(diag_event e,int result,int error){
 if(result<0||result>1000000){fprintf(stderr,"diag result out of range %d\n",result);abort();}
 if(e==DIAG_INSTALL_STAGE&&result==23)diag_spell=error;
 if(e==DIAG_CLOUD_STAGE&&result==13)diag_folders=error;
}
#include "steam_cm.h"
/* No CM here: the Cloud folders never call it. */
int steam_cm_request(SteamCM *cm,unsigned kind,SteamSlice body,const char *method,unsigned timeout,SteamSlice *reply,int *result){(void)cm;(void)kind;(void)body;(void)method;(void)timeout;(void)reply;(void)result;abort();}
void steam_cm_forget_reply(SteamCM *cm){(void)cm;}
int np_random(unsigned char *b,size_t n){for(size_t i=0;i<n;++i)b[i]=(unsigned char)(i*37u+11u);return 0;}
static unsigned long long managed(void){MemoryStats m;memory_stats(&m);return (unsigned long long)m.current;}
static void json_str(const char *s){putchar('"');for(;*s;++s){unsigned char c=(unsigned char)*s;if(c=='"'||c=='\\')printf("\\%c",c);else if(c<0x20)printf("\\u%04x",c);else putchar(c);}putchar('"');}

/* Manifest from a text file: one path per line, "D <path>" = directory entry, "L <path> <target>" = link, else a file
 * (no chunks). Names live in one strings block (as the parser builds them). */
static int load_names(const char *path,uint32_t depot,SteamManifest *m){
 memset(m,0,sizeof(*m));m->depot_id=depot;m->gid=depot*10u+1u;
 FILE *f=fopen(path,"r");if(!f)return -1;
 static char line[4096];size_t cap=0,used=0;uint32_t n=0,fc=0;char *strings=NULL;uint32_t *off=NULL,*loff=NULL;uint32_t *flags=NULL;
 while(fgets(line,sizeof(line),f))++n;
 long bytes=ftell(f);rewind(f);
 strings=memory_alloc(cap=(size_t)(bytes>0?bytes:0)+n+16u);off=memory_alloc((n+1)*sizeof(uint32_t));loff=memory_alloc((n+1)*sizeof(uint32_t));flags=memory_alloc((n+1)*sizeof(uint32_t));
 if(!strings||!off||!loff||!flags){fclose(f);return -1;}
 while(fgets(line,sizeof(line),f)){
  size_t k=strlen(line);while(k&&(line[k-1]=='\n'||line[k-1]=='\r'))line[--k]=0;if(!k)continue;
  char *name=line,*link=NULL;uint32_t fl=0;
  if(!strncmp(line,"D ",2)){fl=STEAM_FILE_DIRECTORY;name=line+2;}
  else if(!strncmp(line,"L ",2)){fl=STEAM_FILE_SYMLINK;name=line+2;link=strchr(name,' ');if(link)*link++=0;}
  size_t a=strlen(name)+1,b=link?strlen(link)+1:0;
  if(used+a+b>cap){fclose(f);return -1;}
  off[fc]=(uint32_t)used;memcpy(strings+used,name,a);used+=a;
  loff[fc]=UINT32_MAX;if(link){loff[fc]=(uint32_t)used;memcpy(strings+used,link,b);used+=b;}
  flags[fc++]=fl;
 }
 fclose(f);
 m->files=memory_calloc(fc?fc:1,sizeof(*m->files));if(!m->files)return -1;
 m->strings=strings;m->strings_size=used;m->file_count=fc;
 for(uint32_t i=0;i<fc;++i){m->files[i].name=strings+off[i];m->files[i].link_target=loff[i]==UINT32_MAX?NULL:strings+loff[i];m->files[i].flags=flags[i];}
 memory_free(off);memory_free(loff);memory_free(flags);return 0;
}
static void print_names(const SteamManifest *m){printf("[");for(uint32_t i=0;i<m->file_count;++i){if(i)putchar(',');json_str(m->files[i].name);}printf("]");}

/* options <game_dir>: round trip, unique/limit rules, damaged file, removal when empty */
static int cmd_options(const char *game){
 InstallOptions o;int r_absent=install_options_load(game,&o);int absent_zero=o.steam_path==0&&o.dlc_off_count==0;
 o.steam_path=INSTALL_STEAM_PATH_ON;
 int s1=install_options_set_dlc(&o,401,0),s2=install_options_set_dlc(&o,401,0),s3=install_options_set_dlc(&o,402,0),s4=install_options_set_dlc(&o,401,1);
 int saved=install_options_save(game,&o);InstallOptions back;int loaded=install_options_load(game,&back);
 int same=back.steam_path==INSTALL_STEAM_PATH_ON&&back.dlc_off_count==1&&back.dlc_off[0]==402&&install_options_dlc_off(&back,402)&&!install_options_dlc_off(&back,401);
 InstallOptions full;memset(&full,0,sizeof(full));int filled=1;for(uint32_t i=0;i<INSTALL_DLC_OFF_MAX;++i)filled&=!install_options_set_dlc(&full,1000+i,0);
 errno=0;int over=install_options_set_dlc(&full,5000,0),over_errno=errno;
 int bad=install_options_set_dlc(&o,0,0);InstallOptions wrong=o;wrong.steam_path=7;errno=0;int wrong_save=install_options_save(game,&wrong),wrong_errno=errno;
 /* damaged file: zeroed options, never an error */
 char p[2048];snprintf(p,sizeof(p),"%s/.ps5steam/options.bin",game);FILE *f=fopen(p,"r+b");int damaged_zero=0,damaged_rc=-9;
 if(f){fseek(f,12,SEEK_SET);fputc(0x55,f);fclose(f);InstallOptions d;damaged_rc=install_options_load(game,&d);damaged_zero=d.steam_path==0&&d.dlc_off_count==0;}
 InstallOptions empty;memset(&empty,0,sizeof(empty));int removed=install_options_save(game,&empty);struct stat st;int gone=stat(p,&st)!=0;
 printf("{\"cmd\":\"options\",\"absent\":%d,\"absent_zero\":%d,\"set\":[%d,%d,%d,%d],\"saved\":%d,\"loaded\":%d,\"same\":%d,\"filled\":%d,\"over\":%d,\"over_enospc\":%d,"
        "\"bad\":%d,\"wrong_save\":%d,\"wrong_einval\":%d,\"damaged_rc\":%d,\"damaged_zero\":%d,\"removed\":%d,\"gone\":%d,\"memory\":%llu}\n",
        r_absent,absent_zero,s1,s2,s3,s4,saved,loaded,same,filled,over,over_errno==ENOSPC,bad,wrong_save,wrong_errno==EINVAL,damaged_rc,damaged_zero,removed,gone,managed());
 return 0;
}
/* spell <target> <game_dir|-> [refs...] */
static int cmd_spell(int argc,char **argv){
 SteamManifest t,refs[8];const SteamManifest *rp[8];unsigned n=0;
 if(load_names(argv[0],1,&t))return 1;
 for(int i=2;i<argc&&n<8;++i){if(load_names(argv[i],(uint32_t)(10+i),&refs[n]))return 1;rp[n]=&refs[n];++n;}
 uint32_t changed=0;diag_spell=0;int rc=install_manifest_spell(&t,rp,n,strcmp(argv[1],"-")?argv[1]:NULL,&changed);
 printf("{\"cmd\":\"spell\",\"rc\":%d,\"changed\":%u,\"diag\":%d,\"names\":",rc,changed,diag_spell);print_names(&t);
 for(unsigned i=0;i<n;++i)install_manifest_release(&refs[i]);install_manifest_release(&t);
 printf(",\"memory\":%llu}\n",managed());return 0;
}
/* keep <game_dir> <previous> <other>: removal plan of previous (the depot leaves), install_plan_keep against other */
static int cmd_keep(char **argv){
 SteamManifest prev,other,empty;memset(&empty,0,sizeof(empty));
 if(load_names(argv[1],5,&prev)||load_names(argv[2],6,&other))return 1;
 empty.depot_id=5;InstallPlan plan;int rc=install_plan_build(&empty,&prev,NULL,argv[0],0,&plan);uint32_t before=rc?0:plan.removed_count;
 int dropped=rc?-9:install_plan_keep(&plan,&other);
 printf("{\"cmd\":\"keep\",\"plan\":%d,\"before\":%u,\"dropped\":%d,\"removed\":[",rc,before,dropped);
 for(uint32_t i=0;!rc&&i<plan.removed_count;++i){if(i)putchar(',');json_str(prev.files[plan.removed[i]].name);}
 printf("]");
 errno=0;int bad=install_plan_keep(NULL,&other),bad_errno=errno;
 if(!rc)install_plan_free(&plan);install_manifest_release(&prev);install_manifest_release(&other);
 printf(",\"bad\":%d,\"bad_einval\":%d,\"memory\":%llu}\n",bad,bad_errno==EINVAL,managed());return 0;
}
/* link <prefix> <installdir> <game_dir> */
static int cmd_link(char **argv){
 char win[260];errno=0;int rc=runtime_prefix_steam_link(argv[0],argv[1],argv[2],win,sizeof(win));int e=errno;
 char link[2048],target[2048]="";snprintf(link,sizeof(link),"%s/" RUNTIME_STEAM_COMMON "/%s",argv[0],argv[1]);
 ssize_t k=readlink(link,target,sizeof(target)-1);if(k>=0)target[k]=0;
 struct stat st;int mode=-1;if(!stat(argv[0],&st))mode=0;
 char common[2048];snprintf(common,sizeof(common),"%s/" RUNTIME_STEAM_COMMON,argv[0]);if(!stat(common,&st))mode=(int)(st.st_mode&0777);
 printf("{\"cmd\":\"link\",\"rc\":%d,\"errno\":%d,\"windows\":",rc,rc<0?e:0);json_str(win);printf(",\"target\":");json_str(target);printf(",\"common_mode\":%d}\n",mode);
 return 0;
}
/* winpath <windows_dir> <relative|-> */
static int cmd_winpath(char **argv){
 char out[260];int rc=runtime_windows_path_at(argv[0],strcmp(argv[1],"-")?argv[1]:NULL,out,sizeof(out));
 printf("{\"cmd\":\"winpath\",\"rc\":%d,\"path\":",rc);json_str(rc?"":out);printf("}\n");return 0;
}
/* render <install_dir> <executable> <working_dir|-> <windows_dir|->: the .profile lines exe= / cwd= */
static int cmd_render(char **argv){
 RuntimeLaunchSpec s;runtime_spec_init(&s);s.appid=220;snprintf(s.name,sizeof(s.name),"Gra");
 snprintf(s.install_dir,sizeof(s.install_dir),"%s",argv[0]);snprintf(s.executable,sizeof(s.executable),"%s",argv[1]);
 if(strcmp(argv[2],"-"))snprintf(s.working_dir,sizeof(s.working_dir),"%s",argv[2]);
 if(strcmp(argv[3],"-"))snprintf(s.windows_dir,sizeof(s.windows_dir),"%s",argv[3]);
 static char text[8193];int rc=runtime_profile_render(&s,0,text,sizeof(text),NULL);
 printf("{\"cmd\":\"render\",\"rc\":%d,\"text\":",rc);json_str(rc?"":text);printf("}\n");return 0;
}
/* cloud <prefix> <game|-> <steamid> <root:path:pattern>...: steam_cloud_prepare_folders */
static int cmd_cloud(int argc,char **argv){
 SteamAppInstallInfo *info=memory_calloc(1,sizeof(*info));if(!info)return 1;info->appid=220;
 for(int i=3;i<argc&&info->cloud_count<STEAM_APPINFO_CLOUD;++i){SteamCloudRule *r=&info->cloud[info->cloud_count++];
  char buf[1024];snprintf(buf,sizeof(buf),"%s",argv[i]);char *a=strtok(buf,"|"),*b=strtok(NULL,"|"),*c=strtok(NULL,"|"),*d=strtok(NULL,"|");
  snprintf(r->root,sizeof(r->root),"%s",a?a:"");snprintf(r->path,sizeof(r->path),"%s",b&&strcmp(b,"-")?b:"");snprintf(r->pattern,sizeof(r->pattern),"%s",c?c:"*");
  r->os_windows=!d||!strcmp(d,"win");r->os_other=d&&!strcmp(d,"mac");}
 SteamCloudLocation loc={220,strtoull(argv[2],NULL,10),strcmp(argv[1],"-")?argv[1]:NULL,argv[0],NULL};
 unsigned made=0;diag_folders=0;errno=0;int rc=steam_cloud_prepare_folders(&loc,info,&made);int e=errno;
 memory_free(info);
 printf("{\"cmd\":\"cloud\",\"rc\":%d,\"errno\":%d,\"created\":%u,\"diag\":%d,\"memory\":%llu}\n",rc,rc?e:0,made,diag_folders,managed());return 0;
}
/* manifest <zip>: parse (clear names), counts only */
static int cmd_manifest(char **argv){
 FILE *f=fopen(argv[0],"rb");if(!f)return 1;fseek(f,0,SEEK_END);long size=ftell(f);rewind(f);
 unsigned char *body=malloc((size_t)size);if(!body||fread(body,1,(size_t)size,f)!=(size_t)size){fclose(f);free(body);return 1;}fclose(f);
 SteamManifest m;int rc=steam_manifest_parse(body,(size_t)size,NULL,&m);free(body);
 unsigned long long peak;MemoryStats st;memory_stats(&st);peak=(unsigned long long)st.peak;
 printf("{\"cmd\":\"manifest\",\"rc\":%d,\"bytes\":%ld,\"files\":%u,\"chunks\":%u,\"peak\":%llu",rc,size,rc?0:m.file_count,rc?0:m.chunk_count,peak);
 if(!rc)steam_manifest_free(&m);
 printf(",\"memory\":%llu}\n",managed());return 0;
}
int main(int argc,char **argv){
 if(argc<2)return 2;
 if(!strcmp(argv[1],"options")&&argc==3)return cmd_options(argv[2]);
 if(!strcmp(argv[1],"spell")&&argc>=4)return cmd_spell(argc-2,argv+2);
 if(!strcmp(argv[1],"keep")&&argc==5)return cmd_keep(argv+2);
 if(!strcmp(argv[1],"link")&&argc>=5){
  if(argc>5){shim_tracked=1;shim_symlink_errno=atoi(argv[5]);}
  if(argc>6)runtime_fail_at_for_test((unsigned)atoi(argv[6]),EIO);
  return cmd_link(argv+2);
 }
 if(!strcmp(argv[1],"unlink")&&argc==3){
  printf("{\"rc\":%d}\n",runtime_prefix_steam_unlink(argv[2]));return 0;
 }
 if(!strcmp(argv[1],"winpath")&&argc==4)return cmd_winpath(argv+2);
 if(!strcmp(argv[1],"render")&&argc==6)return cmd_render(argv+2);
 if(!strcmp(argv[1],"cloud")&&argc>=5)return cmd_cloud(argc-2,argv+2);
 if(!strcmp(argv[1],"manifest")&&argc==3)return cmd_manifest(argv+2);
 return 2;
}
