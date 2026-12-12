/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(launch): Redistributables of install scripts installed into the prefix without their installers | Redystrybucje ze skryptów instalacyjnych instalowane w prefiksie bez ich instalatorów
 * Run Process entries of Steam install scripts and the packages of a game's redistributable folders (redist_install.h,
 * docs/MSI_PACKAGE.md). The classification (msiexec /i, a .msi, installers the kit covers, a setup program that carries its
 * package) and the redistributable folder names follow Playden's redist_install.cpp / redist_names.h (leolobato/playden-ps5
 * 98cb2d9, GPL-3.0-only); this is a new implementation in C over steam_vdf, msi_package and burn_bundle. */
#include "redist_install.h"
#include "burn_bundle.h"
#include "memory_budget.h"
#include "msi_package.h"
#include "physx_redist.h"
#include "runtime_prospero.h"
#include "steam_vdf.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define PATH 1024
#define REL 512

static int join(char *out,size_t cap,const char *a,const char *b){
 int n=snprintf(out,cap,"%s/%s",a,b);if(n<0||(size_t)n>=cap){errno=ENAMETOOLONG;return -1;}return 0;}
static int printable(const char *s){for(;*s;++s)if((unsigned char)*s<0x20||(unsigned char)*s>0x7e)return 0;return 1;}
static int ends_ci(const char *s,const char *suffix){size_t n=strlen(s),k=strlen(suffix);return n>k&&!strcasecmp(s+n-k,suffix);}

/* ---- Run Process entries ---- */
typedef struct {RedistEntry *out;unsigned max,count;const char *dir;char current[64];int have,bad;} Collect;
/* %INSTALLDIR% (any case) replaced, %WINDIR% / %SYSTEMROOT% as C:\Windows (msiexec's own path); another %TOKEN% refuses. 0, -1. */
static int expand(const char *in,const char *dir,char *out,size_t cap){
 size_t o=0;
 for(const char *p=in;*p;){
  if(*p=='%'){
   static const char *const tok[][2]={{"%WINDIR%","C:\\Windows"},{"%SYSTEMROOT%","C:\\Windows"}};
   const char *v=NULL;size_t k=0;
   if(!strncasecmp(p,"%INSTALLDIR%",12)){v=dir;k=12;}
   for(size_t i=0;i<2&&!v;++i)if(!strncasecmp(p,tok[i][0],strlen(tok[i][0]))){v=tok[i][1];k=strlen(tok[i][0]);}
   if(!v)return -1;
   size_t n=strlen(v);if(o+n>=cap)return -1;memcpy(out+o,v,n);o+=n;p+=k;continue;}
  if(o+1>=cap)return -1;out[o++]=*p++;
 }
 out[o]=0;return 0;}
static int run_path(const SteamVdfNode *n){return n->depth>=2&&steam_vdf_key(n->path[0],"InstallScript")&&steam_vdf_key(n->path[1],"Run Process");}
static void flush(Collect *c){
 if(c->have&&!c->bad&&c->out[c->count].process[0]&&c->count<c->max)++c->count;
 c->have=0;c->bad=0;}
static int visit(void *ctx,int event,const SteamVdfNode *n){
 Collect *c=ctx;
 if(event==STEAM_VDF_OPEN&&n->depth==2&&run_path(n)){
  flush(c);if(c->count>=c->max)return 0;
  RedistEntry *e=&c->out[c->count];memset(e,0,sizeof(*e));c->have=1;
  if(strlen(n->key)>=sizeof(e->name)||!printable(n->key)||!strcmp(n->key,"?"))c->bad=1;else snprintf(e->name,sizeof(e->name),"%s",n->key);
  return 0;}
 if(event==STEAM_VDF_CLOSE&&n->depth==2&&run_path(n)){flush(c);return 0;}
 if(event!=STEAM_VDF_VALUE||n->depth!=3||!run_path(n)||!c->have||c->count>=c->max)return 0;
 RedistEntry *e=&c->out[c->count];char *dst=NULL;size_t cap=0;
 if(steam_vdf_key(n->key,"process 1")){dst=e->process;cap=sizeof(e->process);}
 else if(steam_vdf_key(n->key,"command 1")){dst=e->command;cap=sizeof(e->command);}
 else if(steam_vdf_key(n->key,"HasRunKey")){dst=e->has_run_key;cap=sizeof(e->has_run_key);}
 if(!dst)return 0;
 if(n->truncated||!printable(n->value)||expand(n->value,c->dir,dst,cap)){c->bad=1;return 0;}
 return 0;}
int redist_install_entries(const char *text,size_t size,const char *dir,RedistEntry *out,unsigned max,unsigned *count){
 if(count)*count=0;
 if(!text||!dir||!out||!count){errno=EINVAL;return -1;}
 /* Steam's own scripts end with a second root object ("kvsignatures") that one walk refuses: the script is before it. */
 for(size_t k=0;k+14<=size;++k)if(text[k]=='"'&&!strncasecmp(text+k,"\"kvsignatures\"",14)){size=k;break;}
 Collect c;memset(&c,0,sizeof(c));c.out=out;c.max=max;c.dir=dir;
 if(steam_vdf_walk((SteamSlice){(const unsigned char *)text,size},512,visit,&c)){errno=EINVAL;return -1;}
 flush(&c);*count=c.count;return 0;}

/* ---- classification ---- */
/* A Windows path inside the game folder, relative to it with '/' (no root, empty, "." or ".." part, no drive). 0, -1. */
static int inside(const char *win,const char *dir,char *rel,size_t cap){
 size_t n=strlen(dir);while(n&&dir[n-1]=='\\')--n;
 if(strlen(win)<=n+1||strncasecmp(win,dir,n)||win[n]!='\\')return -1;
 const char *r=win+n+1;size_t o=0;
 for(const char *p=r;*p;){
  const char *e=strchr(p,'\\');size_t k=e?(size_t)(e-p):strlen(p);
  if(!k||(k==1&&p[0]=='.')||(k==2&&p[0]=='.'&&p[1]=='.')||memchr(p,':',k)||memchr(p,'/',k)||o+k+2>cap)return -1;
  if(o)rel[o++]='/';memcpy(rel+o,p,k);o+=k;p+=k+(e?1:0);if(e&&!*p)return -1;
 }
 rel[o]=0;return o?0:-1;}
/* The next argument of a command line (double quotes group, as Windows does for msiexec). */
static const char *argument(const char *s,char *out,size_t cap){
 while(*s==' '||*s=='\t')++s;
 if(!*s)return NULL;
 size_t o=0;int q=0;
 for(;*s&&(q||(*s!=' '&&*s!='\t'));++s){if(*s=='"'){q=!q;continue;}if(o+1<cap)out[o++]=*s;}
 out[o]=0;return s;}
static const char *leaf(const char *p){const char *a=strrchr(p,'\\'),*b=strrchr(p,'/');if(b>a)a=b;return a?a+1:p;}
/* Installers whose files the runtime and the app already provide: Visual C++ (vc_redist.c and Wine's builtins), DirectX
 * (Wine's d3dx builtins), .NET (the runtime's), XNA 4.0 (Wine Mono's), OpenAL (OpenAL Soft). */
static int covered(const char *name){
 static const char *const list[]={"vcredist","vc_redist","vc_red","vc_runtime","dxsetup","dxwebsetup","d3d11install","dotnetfx","ndp","netfx","dotnet",
  "windowsdesktop-runtime","xnafx","oalinst"};
 for(size_t i=0;i<sizeof(list)/sizeof(list[0]);++i)if(!strncasecmp(name,list[i],strlen(list[i])))return 1;
 return 0;}
int redist_install_classify(const RedistEntry *e,const char *dir,char *rel,size_t cap){
 if(!e||!dir||!rel||!cap)return REDIST_ACTION_NOT_RUN;
 rel[0]=0;
 const char *prog=leaf(e->process);
 if(!strcasecmp(prog,"msiexec")||!strcasecmp(prog,"msiexec.exe")){
  char a[512],b[512];const char *s=e->command;
  while((s=argument(s,a,sizeof(a)))){
   if(strcasecmp(a,"/i")&&strcasecmp(a,"-i")&&strcasecmp(a,"/package")&&strcasecmp(a,"-package"))continue;
   if(!argument(s,b,sizeof(b)))break;
   if(ends_ci(b,".msi")&&!inside(b,dir,rel,cap))return covered(leaf(b))?REDIST_ACTION_COVERED:REDIST_ACTION_MSI;
   break;
  }
  rel[0]=0;return REDIST_ACTION_NOT_RUN;
 }
 if(ends_ci(prog,".msi")){if(inside(e->process,dir,rel,cap)){rel[0]=0;return REDIST_ACTION_NOT_RUN;}return covered(prog)?REDIST_ACTION_COVERED:REDIST_ACTION_MSI;}
 if(covered(prog)){if(inside(e->process,dir,rel,cap))rel[0]=0;return REDIST_ACTION_COVERED;}
 if(ends_ci(prog,".exe")&&!inside(e->process,dir,rel,cap))return REDIST_ACTION_EXE;
 rel[0]=0;return REDIST_ACTION_NOT_RUN;}

/* ---- finding scripts and packages ---- */
static int redist_folder(const char *n){
 static const char *const names[]={"_commonredist","commonredist","redist","redists","_redist","__redist","redistributables","redistributable",
  "support","__installer","_installer","installer","installers","prerequisites","prereqs","physx","directx","vcredist","dotnet"};
 for(size_t i=0;i<sizeof(names)/sizeof(names[0]);++i)if(!strcasecmp(n,names[i]))return 1;
 return 0;}
static int script_name(const char *n){return !strncasecmp(n,"installscript",13)&&ends_ci(n,".vdf");}
#define QUEUE 256u   /* folders queued by one search */
typedef struct {char rel[REL];int script;} Found;
static int cmp_found(const void *a,const void *b){const Found *x=a,*y=b;if(x->script!=y->script)return x->script?-1:1;return strcmp(x->rel,y->rel);}
/* Scripts (top level and redistributable folders) and .msi files of the redistributable folders, sorted, bounded. */
static unsigned find(const char *root,Found *out,unsigned max,int packages){
 typedef struct {char rel[REL];unsigned char depth;} Q;
 Q *q=memory_alloc(QUEUE*sizeof(Q));unsigned head=0,tail=0,seen=0,n=0,scripts=0,msis=0;
 if(!q)return 0;
 q[tail].rel[0]=0;q[tail++].depth=0;
 while(head<tail&&seen<REDIST_INSTALL_SEARCH_ENTRIES){
  Q cur=q[head++];char dir[PATH];
  if(cur.rel[0]?join(dir,sizeof(dir),root,cur.rel):snprintf(dir,sizeof(dir),"%s",root)>=(int)sizeof(dir))continue;
  DIR *d=opendir(dir);if(!d)continue;
  struct dirent *e;
  while((e=readdir(d))&&seen<REDIST_INSTALL_SEARCH_ENTRIES){
   ++seen;if(e->d_name[0]=='.')continue;
   char rel[REL],path[PATH];struct stat st;
   if((cur.rel[0]?snprintf(rel,sizeof(rel),"%s/%s",cur.rel,e->d_name):snprintf(rel,sizeof(rel),"%s",e->d_name))>=(int)sizeof(rel)||join(path,sizeof(path),root,rel)||lstat(path,&st))continue;
   if(S_ISDIR(st.st_mode)){if(cur.depth<REDIST_INSTALL_DEPTH&&tail<QUEUE&&(cur.depth||redist_folder(e->d_name))){snprintf(q[tail].rel,REL,"%s",rel);q[tail++].depth=(unsigned char)(cur.depth+1);}continue;}
   if(!S_ISREG(st.st_mode)||n>=max)continue;
   if(script_name(e->d_name)&&scripts<REDIST_INSTALL_SCRIPTS){snprintf(out[n].rel,REL,"%s",rel);out[n++].script=1;++scripts;}
   else if(packages&&cur.depth&&ends_ci(e->d_name,".msi")&&msis<REDIST_INSTALL_PACKAGES&&!covered(e->d_name)){
    snprintf(out[n].rel,REL,"%s",rel);out[n++].script=0;++msis;}
  }
  closedir(d);
 }
 memory_free(q);qsort(out,n,sizeof(Found),cmp_found);return n;}

/* ---- stamps ---- */
static uint64_t fnv(uint64_t h,const void *p,size_t n){const unsigned char *b=p;while(n--){h^=*b++;h*=1099511628211ull;}return h;}
typedef struct {const RedistInstallOptions *o;RedistInstallReport *r;char dir[PATH],work[PATH];MsiTargetList list,bundle;int in_bundle;
 const RedistEntry *entry;unsigned installed_now;int transient;char seen[REDIST_INSTALL_ENTRIES+REDIST_INSTALL_PACKAGES+BURN_PACKAGES_MAX][24];unsigned nseen;
 char named[REDIST_INSTALL_ENTRIES][REL];unsigned nnamed;} Run;
static void stamp_path(Run *x,const char *key,const char *ext,char *out,size_t cap){snprintf(out,cap,"%s/%s.%s",x->dir,key,ext);}
static int exists(const char *p){struct stat st;return !lstat(p,&st)&&S_ISREG(st.st_mode);}
/* "<key>.done" lists installed files; all still there: 1. */
static int done_ok(Run *x,const char *key){
 char p[PATH],*t=NULL;size_t n=0;stamp_path(x,key,"done",p,sizeof(p));
 if(runtime_read_file(p,4u<<20,&t,&n))return 0;
 int ok=1;
 for(size_t at=0;at<n&&ok;){size_t e=at;while(e<n&&t[e]!='\n')++e;
  if(e>at){t[e]=0;ok=msi_target_exists(x->o->prefix_dir,t+at);}
  at=e+1;}
 memory_free(t);return ok;}
/* The stamp folder, made when a package is first looked at (a game without packages leaves the prefix as it was). */
static int stamp_dir(Run *x){if(mkdir(x->dir,0755)&&errno!=EEXIST){x->r->error=errno;return -1;}return 0;}
static void stamp_write(Run *x,const char *key,const char *ext,const char *text,size_t n){
 char p[PATH];stamp_path(x,key,ext,p,sizeof(p));(void)runtime_write_atomic(p,text,n,0644);}
static void key_of(const char *rel,const struct stat *st,uint64_t offset,const char *extra,char out[24]){
 uint64_t h=1469598103934665603ull;long long s=(long long)st->st_size,m=(long long)st->st_mtime;
 h=fnv(h,rel,strlen(rel)+1);h=fnv(h,&s,8);h=fnv(h,&m,8);h=fnv(h,&offset,8);if(extra)h=fnv(h,extra,strlen(extra)+1);
 snprintf(out,24,"%016llx",(unsigned long long)h);}
/* system.reg already has a value of that name under the key (hk as the hive spells it): 1 yes, 0 no or unreadable. */
static int hive_has(const char *prefix,const char *hk,const char *name){
 char p[PATH],*t=NULL;size_t n=0,kl=strlen(hk),nl=strlen(name);int has=0;
 if(join(p,sizeof(p),prefix,"system.reg")||runtime_read_file(p,RUNTIME_REG_HIVE_LIMIT,&t,&n))return 0;
 for(size_t at=0;at<n;){size_t e=at;while(e<n&&t[e]!='\n')++e;
  if(e-at>=kl+2&&t[at]=='['&&!strncasecmp(t+at+1,hk,kl)&&t[at+1+kl]==']'){
   for(size_t a=e+1;a<n&&t[a]!='['&&!has;){size_t b=a;while(b<n&&t[b]!='\n')++b;
    has=b-a>=nl+3&&t[a]=='"'&&!strncasecmp(t+a+1,name,nl)&&t[a+1+nl]=='"'&&t[a+2+nl]=='=';a=b+1;}
   break;}
  at=e+1;}
 memory_free(t);return has;}
/* Steam's HasRunKey marker: a DWORD named after the entry under that key (HKLM\Software, the 32-bit view Steam writes) -
 * unless the key already has that value: a package may write it itself (PhysX's "PhysX Version" under AGEIA Technologies,
 * which the PhysX loader reads), and Steam only checks that it is there. */
static void has_run(Run *x){
 const RedistEntry *e=x->entry;
 if(!e||!e->has_run_key[0]||!e->name[0]||strncasecmp(e->has_run_key,"HKEY_LOCAL_MACHINE\\Software\\",28)||strpbrk(e->name,"\"\\=")||
    strpbrk(e->has_run_key,"[]\""))return;
 const char *rest=e->has_run_key+28;char key[RUNTIME_REG_KEY_LIMIT],hk[RUNTIME_REG_KEY_LIMIT];size_t o=0;
 if(!strncasecmp(rest,"Wow6432Node\\",12))rest+=12;
 if(snprintf(key,sizeof(key),"Software\\Wow6432Node\\%s",rest)>=(int)sizeof(key))return;
 for(const char *s=key;*s;++s){if(o+3>=sizeof(hk))return;if(*s=='\\')hk[o++]='\\';hk[o++]=*s;}hk[o]=0;
 if(hive_has(x->o->prefix_dir,hk,e->name))return;
 RuntimeRegValue v={hk,e->name,"dword:00000001"};(void)runtime_prefix_reg_set(x->o->prefix_dir,"system.reg",&v,1);}
static void add(RedistInstallReport *r,const MsiInstallReport *m){r->files+=m->files;r->kept+=m->kept;r->builtin+=m->builtin;r->registry+=m->registry;
 r->skipped+=m->skipped_files+m->per_user_files+m->assembly_files+m->unsupported_files+m->skipped_registry;}
static void list_append(MsiTargetList *l,const char *t,size_t n){
 if(!n)return;
 if(l->size+n+1>l->capacity){size_t cap=l->capacity?l->capacity*2:4096;while(cap<l->size+n+1)cap*=2;if(cap>(4u<<20))return;
  char *b=memory_realloc(l->text,cap);if(!b)return;l->text=b;l->capacity=cap;}
 memcpy(l->text+l->size,t,n);l->size+=n;l->text[l->size]=0;}
/* One package (path = host path, rel = below the game folder) at offset; beside = its folder; keyed = the file whose size
 * and time make the fingerprint (a Burn package's bundle; NULL: path). */
static void install(Run *x,const char *path,const char *rel,off_t offset,const char *beside,const char *extra,const char *keyed){
 struct stat st;char key[24];
 if(lstat(keyed?keyed:path,&st)||!S_ISREG(st.st_mode)){++x->r->failed;x->r->error=ENOENT;return;}
 key_of(rel,&st,(uint64_t)offset,extra,key);
 for(unsigned i=0;i<x->nseen;++i)if(!strcmp(x->seen[i],key))return;   /* two scripts run one package: once */
 if(x->nseen<sizeof(x->seen)/sizeof(x->seen[0]))memcpy(x->seen[x->nseen++],key,24);
 ++x->r->packages;
 char p[PATH];stamp_path(x,key,"fail",p,sizeof(p));
 if(exists(p)){++x->r->failed;x->r->error=EINVAL;return;}
 stamp_path(x,key,"done",p,sizeof(p));
 if(exists(p)&&done_ok(x,key)){++x->r->already;has_run(x);if(x->in_bundle){char *t=NULL;size_t n=0;if(!runtime_read_file(p,4u<<20,&t,&n))list_append(&x->bundle,t,n);memory_free(t);}return;}
 if(stamp_dir(x)){++x->r->failed;return;}
 MsiInstallOptions mo={x->o->prefix_dir,x->work,x->o->builtin32,x->o->builtin64,beside,0};MsiInstallReport mr;
 x->list.size=0;if(x->list.text)x->list.text[0]=0;
 int rc=msi_package_install(path,offset,0,&mo,&mr,&x->list);add(x->r,&mr);
 if(rc){++x->r->failed;x->r->error=mr.error;
  if(mr.error==EINVAL||mr.error==ENOENT||mr.error==EIO){char m[16];int n=snprintf(m,sizeof(m),"%d\n",mr.error);stamp_write(x,key,"fail",m,(size_t)n);}
  else x->transient=1;   /* ENOSPC, ENOMEM, ...: tried again at the next launch */
  return;}
 stamp_write(x,key,"done",x->list.text?x->list.text:"",x->list.size);
 if(x->in_bundle)list_append(&x->bundle,x->list.text,x->list.size);
 ++x->r->installed;++x->installed_now;has_run(x);}
typedef struct {Run *x;const char *rel,*bundle;} BurnCtx;
static int burn_package(void *ctx,const char *msi,const char *dir,const char *id){
 BurnCtx *b=ctx;char rel[REL+80];snprintf(rel,sizeof(rel),"%s#%s",b->rel,id);
 install(b->x,msi,rel,0,dir,"burn",b->bundle);return 0;}
/* A Burn bundle's MSI packages (scanned: no ".wixburn" section, the cabinets are searched for the manifest). 1 handled (counted),
 * 0 not a bundle (scanned only). */
static int bundle(Run *x,const char *path,const char *rel,const struct stat *st,const char *key,int scanned){
 char bkey[24],p[PATH];key_of(rel,st,0,"bundle",bkey);stamp_path(x,bkey,"done",p,sizeof(p));
 /* the whole bundle once: its stamp lists every package's files, so it is not unpacked again while they are there */
 if(exists(p)&&done_ok(x,bkey)){++x->r->already;has_run(x);return 1;}
 stamp_path(x,bkey,"fail",p,sizeof(p));if(exists(p)){++x->r->failed;x->r->error=EINVAL;return 1;}
 BurnCtx b={x,rel,path};BurnReport br;
 unsigned packages=x->r->packages;
 x->in_bundle=1;x->transient=0;x->bundle.size=0;if(x->bundle.text)x->bundle.text[0]=0;
 int n=burn_bundle_packages(path,x->work,burn_package,&b,&br);
 x->in_bundle=0;
 if(n<0&&scanned&&br.error==EINVAL)return 0;
 if(n<0){++x->r->failed;x->r->error=br.error;if(br.error==EINVAL){stamp_write(x,bkey,"fail","burn\n",5);}return 1;}
 if(br.error){++x->r->failed;x->r->error=br.error;}   /* a package of the bundle that could not be unpacked */
 if(x->r->packages==packages){if(!br.error){++x->r->not_run;stamp_write(x,key,"none","burn\n",5);}return 1;}
 /* the bundle's stamp once nothing is left to retry (a package this reader cannot install has its own ".fail") */
 if(!x->transient&&(!br.error||br.error==EINVAL||br.error==ENOENT))stamp_write(x,bkey,"done",x->bundle.text?x->bundle.text:"",x->bundle.size);
 return 1;}
/* A setup program: a Burn bundle's MSI packages, or the package it carries as is, else nothing (stamp ".none"). */
static void setup_program(Run *x,const char *path,const char *rel){
 struct stat st;char key[24],p[PATH];
 if(lstat(path,&st)||!S_ISREG(st.st_mode)||(uint64_t)st.st_size>REDIST_INSTALL_EXE_MAX){++x->r->not_run;return;}
 if(stamp_dir(x)){++x->r->failed;return;}
 key_of(rel,&st,0,"exe",key);stamp_path(x,key,"none",p,sizeof(p));
 if(exists(p)){++x->r->not_run;return;}
 if(burn_bundle_detect(path)==1){(void)bundle(x,path,rel,&st,key,0);return;}
 if(bundle(x,path,rel,&st,key,1))return;   /* a bundle whose ".wixburn" section this reader cannot use: its cabinets */
 /* the first compound file after offset 0 that reads as a package with files */
 int fd=open(path,O_RDONLY|O_NOFOLLOW);if(fd<0){++x->r->failed;x->r->error=errno;return;}
 unsigned char *buf=memory_alloc((1u<<20)+8);off_t found=-1;unsigned candidates=0;
 for(off_t at=0;buf&&found<0&&candidates<REDIST_INSTALL_EMBEDDED&&at<st.st_size;at+=1u<<20){
  ssize_t n=pread(fd,buf,(1u<<20)+7,at);if(n<8)break;
  for(ssize_t i=0;i+8<=n&&i<(ssize_t)(1u<<20)&&found<0&&candidates<REDIST_INSTALL_EMBEDDED;++i){
   if(buf[i]!=0xd0||memcmp(buf+i,"\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1",8)||!(at+i))continue;
   ++candidates;
   if(msi_cfb_header_at(fd,at+i)&&msi_package_has_files(fd,at+i,(uint64_t)(st.st_size-(at+i))))found=at+i;
  }
 }
 memory_free(buf);close(fd);
 if(found<0){++x->r->not_run;stamp_write(x,key,"none","none\n",5);return;}
 char beside[PATH];snprintf(beside,sizeof(beside),"%s",path);char *sl=strrchr(beside,'/');if(sl)*sl=0;
 install(x,path,rel,found,beside,NULL,NULL);}
static int read_small(const char *path,char **text,size_t *size){
 int fd=open(path,O_RDONLY|O_NOFOLLOW);struct stat st;if(fd<0)return -1;
 if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_size<=0||st.st_size>(off_t)REDIST_INSTALL_SCRIPT_MAX){close(fd);errno=EFBIG;return -1;}
 char *b=memory_alloc((size_t)st.st_size+1);if(!b){close(fd);errno=ENOMEM;return -1;}
 size_t done=0;while(done<(size_t)st.st_size){ssize_t n=read(fd,b+done,(size_t)st.st_size-done);if(n<0&&errno==EINTR)continue;if(n<=0)break;done+=(size_t)n;}
 close(fd);if(done!=(size_t)st.st_size){memory_free(b);errno=EIO;return -1;}
 b[done]=0;*text=b;*size=done;return 0;}
/* PhysX System Software is installed only for a program that loads PhysXLoader.dll without one beside it: a game that ships
 * its own PhysX (Borderlands' PhysXCore.dll, physx_redist.c) or uses PhysX 3+ keeps running as before. 1 needed, 0 not. */
static int physx_name(const char *s){for(;*s;++s)if(!strncasecmp(s,"physx",5))return 1;return 0;}
static int physx_needed(const RedistInstallOptions *o){
 if(!o->program)return 0;
 char dir[PATH];snprintf(dir,sizeof(dir),"%s",o->program);char *sl=strrchr(dir,'/');if(!sl)return 0;*sl=0;
 DIR *d=opendir(dir);struct dirent *e;int beside=0;
 while(d&&(e=readdir(d)))if(!strcasecmp(e->d_name,"PhysXLoader.dll"))beside=1;
 if(d)closedir(d);
 return !beside&&physx_redist_file_mentions(o->program,"PhysXLoader.dll",PHYSX_CORE_MAX)==1;}
int redist_install_apply(const RedistInstallOptions *o,RedistInstallReport *report){
 RedistInstallReport r;memset(&r,0,sizeof(r));if(report)*report=r;
 if(!o||!o->game_root||!o->install_dir_win||!o->prefix_dir){errno=EINVAL;return -1;}
 {char off[PATH];if(!join(off,sizeof(off),o->game_root,REDIST_INSTALL_OFF)&&exists(off))return 0;}   /* the per-game way back */
 Run *x=memory_calloc(1,sizeof(Run));Found *f=memory_alloc((REDIST_INSTALL_SCRIPTS+REDIST_INSTALL_PACKAGES)*sizeof(Found));
 RedistEntry *ents=memory_alloc(REDIST_INSTALL_ENTRIES*sizeof(RedistEntry));
 if(!x||!f||!ents){memory_free(x);memory_free(f);memory_free(ents);errno=ENOMEM;return -1;}
 x->o=o;x->r=&r;
 unsigned nf=find(o->game_root,f,REDIST_INSTALL_SCRIPTS+REDIST_INSTALL_PACKAGES,(o->flags&REDIST_INSTALL_SCAN_FOLDERS)!=0);
 if(!nf)goto done;
 if(join(x->dir,sizeof(x->dir),o->prefix_dir,REDIST_INSTALL_DIR)||join(x->work,sizeof(x->work),x->dir,"work")){r.error=errno;goto done;}
 unsigned total=0;int physx=-1;
 for(unsigned i=0;i<nf&&f[i].script;++i){
  char path[PATH],*text=NULL;size_t size=0;unsigned count=0;
  if(join(path,sizeof(path),o->game_root,f[i].rel)||read_small(path,&text,&size))continue;
  ++r.scripts;
  if(!redist_install_entries(text,size,o->install_dir_win,ents+total,REDIST_INSTALL_ENTRIES-total,&count))total+=count;
  memory_free(text);
 }
 r.entries=total;
 for(unsigned i=0;i<total;++i){
  char rel[REL],path[PATH];int a=redist_install_classify(&ents[i],o->install_dir_win,rel,sizeof(rel));
  x->entry=&ents[i];
  if((a==REDIST_ACTION_MSI||a==REDIST_ACTION_EXE)&&(physx_name(ents[i].name)||physx_name(rel))&&!(physx<0?(physx=physx_needed(o)):physx))a=REDIST_ACTION_COVERED;
  if(a==REDIST_ACTION_COVERED){++r.covered;if(rel[0]&&x->nnamed<REDIST_INSTALL_ENTRIES)snprintf(x->named[x->nnamed++],REL,"%s",rel);continue;}
  if(a==REDIST_ACTION_NOT_RUN||join(path,sizeof(path),o->game_root,rel)){++r.not_run;continue;}
  if(x->nnamed<REDIST_INSTALL_ENTRIES)snprintf(x->named[x->nnamed++],REL,"%s",rel);
  if(a==REDIST_ACTION_MSI){char beside[PATH];snprintf(beside,sizeof(beside),"%s",path);*strrchr(beside,'/')=0;install(x,path,rel,0,beside,NULL,NULL);}
  else setup_program(x,path,rel);
 }
 /* packages of the redistributable folders, only for a game without scripts (Epic, GOG, local): a game whose scripts
  * say what to run gets just that, as from Steam (an unnamed package may be one its scripts dropped on purpose) */
 x->entry=NULL;
 for(unsigned i=0;i<nf&&!r.scripts;++i){
  if(f[i].script)continue;
  int named_already=0;for(unsigned k=0;k<x->nnamed;++k)if(!strcasecmp(x->named[k],f[i].rel))named_already=1;
  if(named_already)continue;
  if(physx_name(f[i].rel)&&!(physx<0?(physx=physx_needed(o)):physx))continue;
  char path[PATH],beside[PATH];if(join(path,sizeof(path),o->game_root,f[i].rel))continue;
  snprintf(beside,sizeof(beside),"%s",path);*strrchr(beside,'/')=0;
  install(x,path,f[i].rel,0,beside,NULL,NULL);
 }
 {DIR *d=opendir(x->work);if(d){struct dirent *e;char p[PATH];while((e=readdir(d)))if(e->d_name[0]!='.'&&!join(p,sizeof(p),x->work,e->d_name))unlink(p);closedir(d);rmdir(x->work);}}
 done:{int n=(int)x->installed_now;memory_free(x->list.text);memory_free(x->bundle.text);memory_free(x);memory_free(f);memory_free(ents);if(report)*report=r;return n;}
}
