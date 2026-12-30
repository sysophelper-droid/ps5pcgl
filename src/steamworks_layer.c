/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(launch): Steamworks layer: gbe_fork setup from the account's licenses | Warstwa Steamworks: konfiguracja gbe_fork z licencji konta
 * Steamworks layer: gbe_fork regular-mode setup. Approach (swap + .orig +
 * steam_settings from real licences) follows playden-ps5 runtime/steamworks
 * (GPL-3.0); this is an independent C implementation. Interface patterns are
 * the list from gbe_fork tools/generate_interfaces (LGPL-3.0, facts only).
 * Recognising the emulator: gbe builds contain the default save folder name
 * "GSE Saves"; Valve's steam_api never does. A file with that marker is never
 * kept as the game's original. */
#include "steamworks_layer.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include "i18n.h"
#include <errno.h>
#include <stddef.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__PROSPERO__)
#include <sys/dirent.h>
int getdents(int,char *,int);
#else
#include <dirent.h>
#endif
#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif
#ifndef O_DIRECTORY
#define O_DIRECTORY 0
#endif
#ifndef EFTYPE
#define EFTYPE EINVAL
#endif
#define BLOCK 65536u
#define SETTINGS_DIR "steam_settings"
#define STATE_FILE "ps5steam-layer.txt"
#define TICKET_FILE "app_ownership_ticket.bin"
#define OWNED_APPS_FILE "owned_app_ids.txt"   /* other owned apps (STEAMWORKS_OWNED_APPS_MAX), steamworks_layer.h */
#define MARKER "GSE Saves"
#define VISIT_MAX 200000u
#ifdef STEAMWORKS_TEST
int steamworks_test_fault(const char *step); /* host tests: fail or _exit at a step */
#define FAULT(step) steamworks_test_fault(step)
#else
#define FAULT(step) ((void)(step),0)
#endif
enum {STAGE_APPLY=5100,STAGE_APPLIED=5101,STAGE_RESTORED=5102,STAGE_FORGOTTEN=5103,STAGE_CLIENT=5104,STAGE_CLIENT_READY=5105,
      STAGE_LOCAL=5106 /* local copy: value verdict*10+source of the first candidate */,STAGE_ADDED=5107 /* steam_api added beside the start file: arch */};
static int client_remove(const char *root);

static const char *const LANGUAGES[]={"arabic","bulgarian","schinese","tchinese","czech","danish","dutch","english","finnish","french","german","greek","hungarian","indonesian","italian","japanese","koreana","norwegian","polish","portuguese","brazilian","romanian","russian","spanish","latam","swedish","thai","turkish","ukrainian","vietnamese"};
/* Order and families exactly as gbe_fork generate_interfaces; [1]=1 means "\d+" required. */
static const struct {const char *prefix;int digits;} PATTERNS[]={
 {"STEAMAPPS_INTERFACE_VERSION",1},{"SteamApps",1},{"STEAMAPPLIST_INTERFACE_VERSION",1},{"STEAMAPPTICKET_INTERFACE_VERSION",1},{"SteamClient",1},
 {"STEAMCONTROLLER_INTERFACE_VERSION",0},{"SteamController",1},{"SteamFriends",1},{"SteamGameServerStats",1},{"SteamGameCoordinator",1},{"SteamGameServer",1},
 {"STEAMHTMLSURFACE_INTERFACE_VERSION_",1},{"STEAMHTTP_INTERFACE_VERSION",1},{"SteamInput",1},{"STEAMINVENTORY_INTERFACE_V",1},{"SteamMatchMakingServers",1},
 {"SteamMatchMaking",1},{"SteamMatchGameSearch",1},{"SteamParties",1},{"STEAMMUSIC_INTERFACE_VERSION",1},{"STEAMMUSICREMOTE_INTERFACE_VERSION",1},
 {"SteamNetworkingMessages",1},{"SteamNetworkingSockets",1},{"SteamNetworkingUtils",1},{"SteamNetworking",1},{"STEAMPARENTALSETTINGS_INTERFACE_VERSION",1},
 {"STEAMREMOTEPLAY_INTERFACE_VERSION",1},{"STEAMREMOTESTORAGE_INTERFACE_VERSION",1},{"STEAMSCREENSHOTS_INTERFACE_VERSION",1},{"STEAMTIMELINE_INTERFACE_V",1},
 {"STEAMUGC_INTERFACE_VERSION",1},{"SteamUser",1},{"STEAMUSERSTATS_INTERFACE_VERSION",1},{"SteamUtils",1},{"STEAMVIDEO_INTERFACE_V",1},
 {"STEAMUNIFIEDMESSAGES_INTERFACE_VERSION",1},{"SteamMasterServerUpdater",1}};
#define PATTERN_COUNT (sizeof(PATTERNS)/sizeof(PATTERNS[0]))
#define SCAN_TAIL 96u /* > longest prefix (39) + digit cap (16) + 1 */

static void wipe(void *p,size_t n){volatile unsigned char *v=p;while(n--)*v++=0;}
static int fail_errno(int e){errno=e;return -1;}
static char lower(char c){return c>='A'&&c<='Z'?(char)(c-'A'+'a'):c;}
static int ieq(const char *a,const char *b){while(*a&&*b)if(lower(*a++)!=lower(*b++))return 0;return !*a&&!*b;}
static int join(char *out,size_t cap,const char *a,const char *b){int n=snprintf(out,cap,"%s%s%s",a,*a&&a[strlen(a)-1]!='/'&&*b?"/":"",b);return n<0||(size_t)n>=cap?fail_errno(ENAMETOOLONG):0;}
static const char *base_name(const char *p){const char *s=strrchr(p,'/');return s?s+1:p;}

/* Directory listing without libc opendir on PS5 (getdents is a libkernel export). */
typedef int (*Visit)(void *ctx,const char *name);
static int list_dir(const char *path,Visit visit,void *ctx){
#if defined(__PROSPERO__)
 /* A link to a folder fails with ELOOP/EMLINK here; lstat on the host says ENOTDIR: report the same. */
 int fd=open(path,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);if(fd<0)return errno==ELOOP||errno==EMLINK?fail_errno(ENOTDIR):-1;char *buf=memory_alloc(BLOCK);if(!buf){close(fd);return fail_errno(ENOMEM);}int rc=0;
 for(;;){int n=getdents(fd,buf,(int)BLOCK);if(n<0){rc=-1;break;}if(!n)break;for(int at=0;at<n;){struct dirent *d=(struct dirent *)(void *)(buf+at);if(d->d_reclen<8||d->d_reclen>n-at){rc=fail_errno(EIO);break;}
  if(d->d_fileno&&d->d_namlen&&offsetof(struct dirent,d_name)+d->d_namlen<=d->d_reclen){char name[256];memcpy(name,d->d_name,d->d_namlen);name[d->d_namlen]=0;if(strcmp(name,".")&&strcmp(name,"..")&&(rc=visit(ctx,name)))break;}at+=d->d_reclen;}if(rc)break;}
 {int e=errno;memory_free(buf);close(fd);errno=e;}return rc;
#else
 struct stat st;if(lstat(path,&st))return -1;if(!S_ISDIR(st.st_mode))return fail_errno(ENOTDIR);DIR *d=opendir(path);if(!d)return -1;int rc=0;struct dirent *e;errno=0;
 while((e=readdir(d))){if(strcmp(e->d_name,".")&&strcmp(e->d_name,"..")&&(rc=visit(ctx,e->d_name)))break;errno=0;}if(!rc&&errno)rc=-1;{int er=errno;closedir(d);errno=er;}return rc;
#endif
}

/* ---- file primitives ---- */
typedef struct {uint64_t size,hash;int arch,marker,valid;} Print;
static int pe_arch(const unsigned char *b,size_t n){
 if(n<64||b[0]!='M'||b[1]!='Z')return 0;uint32_t pe=(uint32_t)b[60]|(uint32_t)b[61]<<8|(uint32_t)b[62]<<16|(uint32_t)b[63]<<24;if(pe>n||n-pe<26||memcmp(b+pe,"PE\0\0",4))return 0;
 unsigned machine=b[pe+4]|b[pe+5]<<8,magic=b[pe+24]|b[pe+25]<<8;return machine==0x14c&&magic==0x10b?32:machine==0x8664&&magic==0x20b?64:0;
}
int steamworks_pe_arch(const unsigned char *head,size_t size){return head?pe_arch(head,size):0;}
/* O_NOFOLLOW on a link fails with ELOOP (macOS) or EMLINK (FreeBSD/PS5): both become ELOOP. */
static int open_regular(const char *path,struct stat *st){
 int fd=open(path,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);if(fd<0)return errno==ELOOP||errno==EMLINK?fail_errno(ELOOP):-1;
 if(fstat(fd,st)){int e=errno;close(fd);errno=e;return -1;}if(!S_ISREG(st->st_mode)){close(fd);return fail_errno(EFTYPE);}return fd;
}
static ssize_t read_full(int fd,unsigned char *b,size_t n){size_t done=0;while(done<n){ssize_t r=read(fd,b+done,n-done);if(r<0&&errno==EINTR)continue;if(r<0)return -1;if(!r)break;done+=(size_t)r;}return (ssize_t)done;}
static int write_full(int fd,const unsigned char *b,size_t n){while(n){ssize_t w=write(fd,b,n);if(w<0&&errno==EINTR)continue;if(w<=0)return w<0?-1:fail_errno(EIO);b+=w;n-=(size_t)w;}return 0;}
static void fnv(uint64_t *h,const unsigned char *b,size_t n){uint64_t v=*h;for(size_t i=0;i<n;++i){v^=b[i];v*=UINT64_C(1099511628211);}*h=v;}
/* Streams a regular file (no links): size, FNV-1a 64, PE arch, gbe marker. */
static int print_file(const char *path,Print *p){
 memset(p,0,sizeof(*p));struct stat st;int fd=open_regular(path,&st);if(fd<0)return -1;if((uint64_t)st.st_size>STEAMWORKS_DLL_MAX){close(fd);return fail_errno(EFBIG);}
 unsigned char *b=memory_alloc(BLOCK+16);if(!b){close(fd);return fail_errno(ENOMEM);}const size_t ml=sizeof(MARKER)-1;size_t carry=0;uint64_t total=0;p->hash=UINT64_C(14695981039346656037);int rc=0;
 for(;;){ssize_t r=read_full(fd,b+carry,BLOCK);if(r<0){rc=-1;break;}size_t n=carry+(size_t)r;
  if(!total){p->arch=pe_arch(b,n<4096?n:4096);}fnv(&p->hash,b+carry,(size_t)r);total+=(uint64_t)r;
  if(!p->marker&&n>=ml)for(size_t i=0;i+ml<=n;++i)if(b[i]=='G'&&!memcmp(b+i,MARKER,ml)){p->marker=1;break;}
  if(!r)break;carry=n<ml-1?n:ml-1;memmove(b,b+n-carry,carry);if(total>STEAMWORKS_DLL_MAX){rc=fail_errno(EFBIG);break;}}
 if(!rc&&total!=(uint64_t)st.st_size)rc=fail_errno(EIO);{int e=errno;memory_free(b);close(fd);errno=e;}p->size=total;p->valid=!rc;return rc;
}
static int same_print(const Print *a,const Print *b){return a->valid&&b->valid&&a->size==b->size&&a->hash==b->hash;}
static int files_equal(const char *a,const char *b){
 struct stat sa,sb;int fa=open_regular(a,&sa);if(fa<0)return -1;int fb=open_regular(b,&sb);if(fb<0){int e=errno;close(fa);errno=e;return -1;}int rc=sa.st_size==sb.st_size;
 unsigned char *x=rc?memory_alloc(2*(size_t)BLOCK):NULL;if(rc&&!x){rc=fail_errno(ENOMEM);}
 while(rc==1){ssize_t m=read_full(fa,x,BLOCK),n=read_full(fb,x+BLOCK,BLOCK);if(m<0||n<0){rc=-1;break;}if(m!=n||memcmp(x,x+BLOCK,(size_t)m)){rc=0;break;}if(!m)break;}
 {int e=errno;memory_free(x);close(fa);close(fb);errno=e;}return rc;
}
static void sync_dir(const char *file){char d[STEAMWORKS_PATH_MAX];size_t n=strlen(file);if(n>=sizeof(d))return;memcpy(d,file,n+1);char *s=strrchr(d,'/');if(!s)return;*s=s==d?'/':0;if(s==d)s[1]=0;int fd=open(d,O_RDONLY|O_CLOEXEC);if(fd>=0){(void)fsync(fd);close(fd);}}
static int temp_name(const char *path,char *out,size_t cap){const char *b=base_name(path);int n=snprintf(out,cap,"%.*s.%s.ps5steam-tmp",(int)(b-path),path,b);return n<0||(size_t)n>=cap?fail_errno(ENAMETOOLONG):0;}
/* Atomic replacement: temp in the same folder, fsync, rename, fsync folder. A link or
 * folder at path is refused (rename would replace a link itself, never its target). */
static int replace_with(const char *path,const unsigned char *data,size_t size,int fdsrc,uint64_t *hash){
 struct stat st;if(!lstat(path,&st)&&!S_ISREG(st.st_mode))return fail_errno(EEXIST);char tmp[STEAMWORKS_PATH_MAX];if(temp_name(path,tmp,sizeof(tmp)))return -1;
 (void)unlink(tmp);int fd=open(tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0644);if(fd<0)return -1;int rc=0;uint64_t h=UINT64_C(14695981039346656037);
 if(fdsrc<0){rc=write_full(fd,data,size);fnv(&h,data,size);}
 else{unsigned char *b=memory_alloc(BLOCK);if(!b)rc=fail_errno(ENOMEM);while(b&&!rc){ssize_t r=read_full(fdsrc,b,BLOCK);if(r<0){rc=-1;break;}if(!r)break;fnv(&h,b,(size_t)r);rc=write_full(fd,b,(size_t)r);}memory_free(b);}
 if(!rc&&fsync(fd))rc=-1;{int e=errno;if(close(fd)&&!rc){rc=-1;e=errno;}errno=e;}
 if(!rc&&rename(tmp,path))rc=-1;if(rc){int e=errno;(void)unlink(tmp);errno=e;return -1;}sync_dir(path);if(hash)*hash=h;return 0;
}
static int write_file(const char *path,const void *data,size_t size){return replace_with(path,data,size,-1,NULL);}
/* Copies src over dst atomically and checks the bytes written match src's print. */
static int copy_file(const char *src,const char *dst,const Print *expected){
 struct stat st;int fd=open_regular(src,&st);if(fd<0)return -1;uint64_t h=0;int rc=replace_with(dst,NULL,0,fd,&h);{int e=errno;close(fd);errno=e;}if(rc)return -1;
 if(expected&&h!=expected->hash)return fail_errno(EIO);Print check;if(print_file(dst,&check))return -1;return expected&&!same_print(&check,expected)?fail_errno(EIO):0;
}
static int remove_file(const char *path){struct stat st;if(lstat(path,&st))return errno==ENOENT?0:-1;if(!S_ISREG(st.st_mode))return fail_errno(EEXIST);return unlink(path)&&errno!=ENOENT?-1:0;}

/* ---- dynamic text buffer (bounded) ---- */
typedef struct {char *p;size_t n,cap;int error;} Text;
static void put(Text *t,const char *s,size_t n){if(t->error)return;if(n>(1u<<20)-t->n){t->error=1;return;}if(t->n+n+1>t->cap){size_t c=t->cap?t->cap:1024;while(c<t->n+n+1)c*=2;char *q=memory_realloc(t->p,c);if(!q){t->error=1;return;}t->p=q;t->cap=c;}memcpy(t->p+t->n,s,n);t->n+=n;t->p[t->n]=0;}
static void puts_(Text *t,const char *s){put(t,s,strlen(s));}
static void putf(Text *t,const char *fmt,unsigned long long v){char b[32];int n=snprintf(b,sizeof(b),fmt,v);if(n>0&&(size_t)n<sizeof(b))put(t,b,(size_t)n);else t->error=1;}
static void text_free(Text *t){if(t->p){wipe(t->p,t->cap);memory_free(t->p);}memset(t,0,sizeof(*t));}

/* ---- interface scan ---- */
typedef struct {char name[STEAMWORKS_INTERFACES_MAX][STEAMWORKS_INTERFACE_LEN];unsigned char pattern[STEAMWORKS_INTERFACES_MAX];unsigned count;} Found;
static void add_found(Found *f,unsigned k,const unsigned char *s,size_t n){if(n>=STEAMWORKS_INTERFACE_LEN)return;for(unsigned i=0;i<f->count;++i)if(strlen(f->name[i])==n&&!memcmp(f->name[i],s,n))return;if(f->count==STEAMWORKS_INTERFACES_MAX)return;memcpy(f->name[f->count],s,n);f->name[f->count][n]=0;f->pattern[f->count++]=(unsigned char)k;}
static void scan(Found *f,const unsigned char *b,size_t n,size_t limit){
 for(size_t i=0;i<limit;++i){if(b[i]!='S')continue;for(unsigned k=0;k<PATTERN_COUNT;++k){size_t pl=strlen(PATTERNS[k].prefix);if(pl>n-i||memcmp(b+i,PATTERNS[k].prefix,pl))continue;
  size_t j=i+pl;if(PATTERNS[k].digits){while(j<n&&j-i-pl<=16&&b[j]>='0'&&b[j]<='9')++j;if(j==i+pl||j-i-pl>16)continue;}add_found(f,k,b+i,j-i);}}
}
static int emit_found(Found *f,char *out,size_t cap,unsigned *count){
 int client017=0;unsigned clients=0;for(unsigned i=0;i<f->count;++i)if(!strncmp(f->name[i],"SteamClient",11)&&f->name[i][11]>='0'&&f->name[i][11]<='9'){++clients;if(!strcmp(f->name[i],"SteamClient017"))client017=1;}
 size_t at=0;unsigned written=0;if(cap)out[0]=0;
 for(unsigned k=0;k<PATTERN_COUNT;++k)for(unsigned i=0;i<f->count;++i){if(f->pattern[i]!=k)continue;
  /* Newer SDKs keep the legacy SteamClient() export at v017 beside newer versions. */
  if(client017&&clients>1&&!strncmp(f->name[i],"SteamClient",11)&&f->name[i][11]>='0'&&f->name[i][11]<='9'&&strcmp(f->name[i],"SteamClient017"))continue;
  size_t n=strlen(f->name[i]);if(!out||n+2>cap-at)return fail_errno(ENOBUFS);memcpy(out+at,f->name[i],n);at+=n;out[at++]='\n';out[at]=0;++written;}
 if(count)*count=written;return 0;
}
int steamworks_interfaces(const unsigned char *data,size_t size,char *out,size_t cap,unsigned *count){
 if((!data&&size)||!out||!cap)return fail_errno(EINVAL);Found *f=memory_calloc(1,sizeof(*f));if(!f)return fail_errno(ENOMEM);if(size)scan(f,data,size,size);int rc=emit_found(f,out,cap,count);{int e=errno;memory_free(f);errno=e;}return rc;
}
int steamworks_interfaces_file(const char *path,char *out,size_t cap,unsigned *count){
 if(!path||!out||!cap)return fail_errno(EINVAL);struct stat st;int fd=open_regular(path,&st);if(fd<0)return -1;if((uint64_t)st.st_size>STEAMWORKS_DLL_MAX){close(fd);return fail_errno(EFBIG);}
 Found *f=memory_calloc(1,sizeof(*f));unsigned char *b=memory_alloc(BLOCK+SCAN_TAIL);int rc=0;if(!f||!b)rc=fail_errno(ENOMEM);size_t carry=0;uint64_t total=0;
 while(!rc){ssize_t r=read_full(fd,b+carry,BLOCK);if(r<0){rc=-1;break;}size_t n=carry+(size_t)r;total+=(uint64_t)r;if(total>STEAMWORKS_DLL_MAX){rc=fail_errno(EFBIG);break;}
  if(!r){scan(f,b,n,n);break;}size_t limit=n>SCAN_TAIL?n-SCAN_TAIL:0;scan(f,b,n,limit);carry=n-limit;memmove(b,b+limit,carry);}
 if(!rc)rc=emit_found(f,out,cap,count);{int e=errno;memory_free(b);memory_free(f);close(fd);errno=e;}return rc;
}

/* ---- discovery ---- */
typedef struct {const char *root;char rel[STEAMWORKS_PATH_MAX];char (*out)[STEAMWORKS_PATH_MAX];unsigned cap,count,depth,visited;int overflow;} Walk;
static int walk_dir(Walk *w);
static int walk_visit(void *ctx,const char *name){
 Walk *w=ctx;if(++w->visited>VISIT_MAX)return fail_errno(E2BIG);if(name[0]=='.')return 0;size_t keep=strlen(w->rel);
 char rel[STEAMWORKS_PATH_MAX],full[STEAMWORKS_PATH_MAX];if(join(rel,sizeof(rel),w->rel,name)||join(full,sizeof(full),w->root,rel))return -1;
 struct stat st;if(lstat(full,&st))return errno==ENOENT?0:-1;int rc=0;memcpy(w->rel,rel,strlen(rel)+1);
 if(S_ISDIR(st.st_mode)){if(w->depth<STEAMWORKS_DEPTH_MAX){++w->depth;rc=walk_dir(w);--w->depth;}}
 else if(S_ISREG(st.st_mode)&&(ieq(name,"steam_api.dll")||ieq(name,"steam_api64.dll"))){if(w->count==w->cap)rc=fail_errno(E2BIG);else memcpy(w->out[w->count++],rel,strlen(rel)+1);}
 w->rel[keep]=0;return rc;
}
static int walk_dir(Walk *w){char full[STEAMWORKS_PATH_MAX];if(join(full,sizeof(full),w->root,w->rel))return -1;int rc=list_dir(full,walk_visit,w);if(rc&&w->depth&&(errno==EACCES||errno==ENOENT))return 0;return rc;}
static int cmp_path(const void *a,const void *b){return strcmp(a,b);}
int steamworks_find(const char *root,char paths[][STEAMWORKS_PATH_MAX],unsigned cap,unsigned *count){
 if(!root||!*root||!paths||!count)return fail_errno(EINVAL);*count=0;struct stat st;if(lstat(root,&st))return -1;if(!S_ISDIR(st.st_mode))return fail_errno(ENOTDIR);
 Walk *w=memory_calloc(1,sizeof(*w));if(!w)return fail_errno(ENOMEM);w->root=root;w->out=paths;w->cap=cap;int rc=walk_dir(w);if(!rc){qsort(paths,w->count,STEAMWORKS_PATH_MAX,cmp_path);*count=w->count;}{int e=errno;memory_free(w);errno=e;}return rc;
}

/* ---- per-folder layer state (written before a swap, so a crash never loses the original) ---- */
typedef struct {char name[32];Print orig,emu;int present;} StateEntry;
typedef struct {StateEntry e[4];} State;
static int hexval(const char *s,uint64_t *v){char *end;errno=0;unsigned long long x=strtoull(s,&end,16);if(errno||end==s||(*end&&*end!='\t'&&*end!='\n'))return -1;*v=x;return 0;}
static int decval(const char *s,uint64_t *v){char *end;errno=0;if(*s<'0'||*s>'9')return -1;unsigned long long x=strtoull(s,&end,10);if(errno||end==s||(*end&&*end!='\t'&&*end!='\n'))return -1;*v=x;return 0;}
static void state_read(const char *settings,State *s){
 memset(s,0,sizeof(*s));char path[STEAMWORKS_PATH_MAX];if(join(path,sizeof(path),settings,STATE_FILE))return;struct stat st;int fd=open_regular(path,&st);if(fd<0)return;
 char buf[2048];ssize_t n=st.st_size<(off_t)sizeof(buf)?read_full(fd,(unsigned char *)buf,sizeof(buf)-1):-1;close(fd);if(n<=0)return;buf[n]=0;if(strncmp(buf,"version=1\n",10))return;
 unsigned k=0;for(char *line=buf+10;*line&&k<4;){char *nl=strchr(line,'\n');if(!nl)break;*nl=0;char *f[6];unsigned c=0;f[c++]=line;for(char *p=line;*p&&c<6;++p)if(*p=='\t'){*p=0;f[c++]=p+1;}
  StateEntry *e=&s->e[k];if(c==6&&!strcmp(f[0],"dll")&&strlen(f[1])<sizeof(e->name)&&!decval(f[2],&e->orig.size)&&!hexval(f[3],&e->orig.hash)&&!decval(f[4],&e->emu.size)&&!hexval(f[5],&e->emu.hash)){memcpy(e->name,f[1],strlen(f[1])+1);e->orig.valid=e->emu.valid=e->present=1;++k;}
  line=nl+1;}
}
static StateEntry *state_slot(State *s,const char *name){
 for(unsigned i=0;i<4;++i)if(s->e[i].present&&ieq(s->e[i].name,name))return &s->e[i];
 if(strlen(name)>=sizeof(s->e[0].name))return NULL;for(unsigned i=0;i<4;++i)if(!s->e[i].present){memcpy(s->e[i].name,name,strlen(name)+1);s->e[i].present=1;return &s->e[i];}return NULL;
}
static StateEntry *state_find(State *s,const char *name){for(unsigned i=0;i<4;++i)if(s->e[i].present&&ieq(s->e[i].name,name))return &s->e[i];return NULL;}
static int state_write(const char *settings,const State *s){
 char path[STEAMWORKS_PATH_MAX];if(join(path,sizeof(path),settings,STATE_FILE))return -1;Text t={0};puts_(&t,"version=1\n");unsigned live=0;
 for(unsigned i=0;i<4;++i){const StateEntry *e=&s->e[i];if(!e->present)continue;++live;char line[160];int n=snprintf(line,sizeof(line),"dll\t%s\t%llu\t%016llx\t%llu\t%016llx\n",e->name,(unsigned long long)e->orig.size,(unsigned long long)e->orig.hash,(unsigned long long)e->emu.size,(unsigned long long)e->emu.hash);if(n<0||(size_t)n>=sizeof(line))t.error=1;else put(&t,line,(size_t)n);}
 int rc=t.error?fail_errno(ENOMEM):live?write_file(path,t.p,t.n):remove_file(path);{int e=errno;text_free(&t);errno=e;}return rc;
}
static int ensure_dir(const char *path){struct stat st;if(!lstat(path,&st))return S_ISDIR(st.st_mode)?0:fail_errno(ENOTDIR);if(mkdir(path,0755)&&errno!=EEXIST)return -1;return lstat(path,&st)||!S_ISDIR(st.st_mode)?fail_errno(ENOTDIR):0;}

/* ---- settings ---- */
int steamworks_language_valid(const char *l){if(!l)return 0;for(size_t i=0;i<sizeof(LANGUAGES)/sizeof(LANGUAGES[0]);++i)if(!strcmp(l,LANGUAGES[i]))return 1;return 0;}
/* SCE_SYSTEM_PARAM_LANG_* (index) -> Steam API language (Steam has no
 * en-GB/fr-CA/pt-PT split: they map to english/french/portuguese). */
static const char *const SYSTEM_LANGUAGES[]={"japanese","english","french","spanish","german","italian","dutch","portuguese",
 "russian","koreana","tchinese","schinese","finnish","swedish","danish","norwegian","polish","brazilian","english","turkish",
 "latam","arabic","french","czech","hungarian","greek","romanian","thai","vietnamese","indonesian","ukrainian"};
/* Settings order (index 1..): appended only, the index is stored in ui-prefs.bin. */
static const struct {const char *name;unsigned short label;} CHOICES[STEAMWORKS_LANGUAGE_CHOICES]={{"",I18N_KEY_COUNT},
 {"polish",I18N_MOD_GAME_LANGUAGE_POLISH},{"english",I18N_MOD_GAME_LANGUAGE_ENGLISH},{"german",I18N_MOD_GAME_LANGUAGE_GERMAN},{"french",I18N_MOD_GAME_LANGUAGE_FRENCH},{"spanish",I18N_MOD_GAME_LANGUAGE_SPANISH},
 {"latam",I18N_MOD_GAME_LANGUAGE_LATAM},{"italian",I18N_MOD_GAME_LANGUAGE_ITALIAN},{"portuguese",I18N_MOD_GAME_LANGUAGE_PORTUGUESE},{"brazilian",I18N_MOD_GAME_LANGUAGE_BRAZILIAN},{"russian",I18N_MOD_GAME_LANGUAGE_RUSSIAN},
 {"ukrainian",I18N_MOD_GAME_LANGUAGE_UKRAINIAN},{"czech",I18N_MOD_GAME_LANGUAGE_CZECH},{"hungarian",I18N_MOD_GAME_LANGUAGE_HUNGARIAN},{"romanian",I18N_MOD_GAME_LANGUAGE_ROMANIAN},{"bulgarian",I18N_MOD_GAME_LANGUAGE_BULGARIAN},
 {"greek",I18N_MOD_GAME_LANGUAGE_GREEK},{"turkish",I18N_MOD_GAME_LANGUAGE_TURKISH},{"dutch",I18N_MOD_GAME_LANGUAGE_DUTCH},{"danish",I18N_MOD_GAME_LANGUAGE_DANISH},{"finnish",I18N_MOD_GAME_LANGUAGE_FINNISH},
 {"norwegian",I18N_MOD_GAME_LANGUAGE_NORWEGIAN},{"swedish",I18N_MOD_GAME_LANGUAGE_SWEDISH},{"japanese",I18N_MOD_GAME_LANGUAGE_JAPANESE},{"koreana",I18N_MOD_GAME_LANGUAGE_KOREANA},{"schinese",I18N_MOD_GAME_LANGUAGE_SCHINESE},
 {"tchinese",I18N_MOD_GAME_LANGUAGE_TCHINESE},{"thai",I18N_MOD_GAME_LANGUAGE_THAI},{"vietnamese",I18N_MOD_GAME_LANGUAGE_VIETNAMESE},{"indonesian",I18N_MOD_GAME_LANGUAGE_INDONESIAN},{"arabic",I18N_MOD_GAME_LANGUAGE_ARABIC}};
_Static_assert(sizeof(LANGUAGES)/sizeof(LANGUAGES[0])+1==STEAMWORKS_LANGUAGE_CHOICES,"every gbe language is a settings choice");
const char *steamworks_language_for_system(int v){return v>=0&&(size_t)v<sizeof(SYSTEM_LANGUAGES)/sizeof(SYSTEM_LANGUAGES[0])?SYSTEM_LANGUAGES[v]:"english";}
#ifdef STEAMWORKS_TEST
static int test_lang_rc=-1,test_lang_value;
void steamworks_test_system_language(int rc,int value){test_lang_rc=rc;test_lang_value=value;}
static int system_param_lang(int *v){if(test_lang_rc)return -1;*v=test_lang_value;return 0;}
#elif defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
int sceSystemServiceParamGetInt(int param_id,int *value);
static int system_param_lang(int *v){return sceSystemServiceParamGetInt(1 /* SCE_SYSTEM_SERVICE_PARAM_ID_LANG */,v)?-1:0;}
#else
static int system_param_lang(int *v){(void)v;return -1;}
#endif
const char *steamworks_system_language(void){
#ifdef STEAMWORKS_TEST
 int v=0;return system_param_lang(&v)?"english":steamworks_language_for_system(v);  /* no cache: tests switch values */
#else
 static _Atomic int cached=-2;   /* -2 not asked yet, -1 unavailable */
 int v=cached;
 if(v==-2){int x=0;v=system_param_lang(&x)||x<0?-1:x;cached=v;}
 return v<0?"english":steamworks_language_for_system(v);
#endif
}
const char *steamworks_language_resolve(const char *o){return o&&o[0]&&steamworks_language_valid(o)?o:steamworks_system_language();}
const char *steamworks_language_choice(unsigned i){return i<STEAMWORKS_LANGUAGE_CHOICES?CHOICES[i].name:"";}
unsigned steamworks_language_index(const char *l){if(!l||!l[0])return 0;for(unsigned i=1;i<STEAMWORKS_LANGUAGE_CHOICES;++i)if(!strcmp(l,CHOICES[i].name))return i;return 0;}
unsigned steamworks_language_key(const char *l){unsigned i=steamworks_language_index(l);return i?CHOICES[i].label:I18N_KEY_COUNT;}
const char *steamworks_language_label(const char *l){unsigned k=steamworks_language_key(l);return k<I18N_KEY_COUNT?i18n_text(k):"";}
_Static_assert(sizeof(LANGUAGES)/sizeof(LANGUAGES[0])==STEAMWORKS_LANGUAGE_COUNT&&STEAMWORKS_LANGUAGE_COUNT<=32,"one mask bit per language");
uint32_t steamworks_language_bit(const char *l){if(!l||!l[0])return 0;for(unsigned i=0;i<STEAMWORKS_LANGUAGE_COUNT;++i)if(ieq(l,LANGUAGES[i]))return 1u<<i;return 0;}
const uint32_t steamworks_source_sdk_apps[STEAMWORKS_SOURCE_SDK_APPS]={215,218,243730,243750};
unsigned steamworks_source_sdk_owned(int (*owns)(void *,uint32_t),void *ctx,uint32_t appid,uint32_t *out,unsigned capacity){
 unsigned n=0;if(!owns||!out)return 0;
 for(unsigned i=0;i<STEAMWORKS_SOURCE_SDK_APPS&&n<capacity;++i){uint32_t a=steamworks_source_sdk_apps[i];if(a!=appid&&owns(ctx,a)==1)out[n++]=a;}
 return n;
}
uint32_t steamworks_languages_of_depots(const SteamAppInstallInfo *info){
 if(!info)return 0;uint32_t m=0;
 for(uint32_t i=0;i<info->depot_count&&i<STEAM_APPINFO_DEPOTS;++i){const SteamDepotInfo *d=&info->depots[i];
  if(!d->language[0]||d->lowviolence||d->other_realm||!(d->os_windows||!d->os_other))continue;m|=steamworks_language_bit(d->language);}
 return m?m|steamworks_language_bit("english"):0;
}
const char *steamworks_language_effective(const char *wanted,uint32_t supported,int *reason){
 const char *w=steamworks_language_resolve(wanted);int why=STEAMWORKS_LANGUAGE_CHOSEN;const char *out=w;
 if(!supported)why=STEAMWORKS_LANGUAGE_UNKNOWN;
 else if(!(supported&steamworks_language_bit(w))){
  if(supported&steamworks_language_bit("english")){why=STEAMWORKS_LANGUAGE_ENGLISH;out="english";}
  else{why=STEAMWORKS_LANGUAGE_UNKNOWN;   /* no valid bit at all: as chosen */
   for(unsigned i=1;i<STEAMWORKS_LANGUAGE_CHOICES;++i)if(supported&steamworks_language_bit(CHOICES[i].name)){why=STEAMWORKS_LANGUAGE_FIRST;out=CHOICES[i].name;break;}}
 }
 if(reason)*reason=why;return out;
}
int steamworks_language_note(const char *wanted,const char *effective,int reason,char *out,size_t capacity){
 if(!out||!capacity){errno=EINVAL;return -1;}out[0]=0;
 if(reason!=STEAMWORKS_LANGUAGE_ENGLISH&&reason!=STEAMWORKS_LANGUAGE_FIRST)return 0;
 unsigned a=steamworks_language_key(steamworks_language_resolve(wanted)),b=steamworks_language_key(effective);
 if(a>=I18N_KEY_COUNT||b>=I18N_KEY_COUNT)return 0;
 /* Built-in Polish (worker threads; deprecated: the UI shows language_reason with the names from the catalogue). */
 I18nArg args[2]={I18N_ARG_STR("wanted",i18n_builtin_text(I18N_LANG_PL,a)),I18N_ARG_STR("effective",i18n_builtin_text(I18N_LANG_PL,b))};
 char line[256];int n=i18n_builtin_format(I18N_LANG_PL,line,sizeof(line),I18N_MOD_GAME_LANGUAGE_NOTE,args,2);
 if(n<0||(size_t)n>=capacity){out[0]=0;errno=ENAMETOOLONG;return -1;}
 memcpy(out,line,(size_t)n+1);
 return n;
}
unsigned steamworks_language_choices(uint32_t supported,uint8_t *out,unsigned capacity){
 unsigned n=0;if(!out)return 0;
 for(unsigned i=1;i<STEAMWORKS_LANGUAGE_CHOICES&&n<capacity;++i)if(!supported||(supported&steamworks_language_bit(CHOICES[i].name)))out[n++]=(uint8_t)i;
 return n;
}
static size_t utf8_len(const unsigned char *s){if(s[0]<0x80)return 1;size_t n=(s[0]&0xe0)==0xc0?2:(s[0]&0xf0)==0xe0?3:(s[0]&0xf8)==0xf0?4:0;if(!n||(n==2&&s[0]<0xc2)||(n==4&&s[0]>0xf4))return 0;for(size_t i=1;i<n;++i)if((s[i]&0xc0)!=0x80)return 0;
 if(n==3&&((s[0]==0xe0&&s[1]<0xa0)||(s[0]==0xed&&s[1]>=0xa0)))return 0;if(n==4&&((s[0]==0xf0&&s[1]<0x90)||(s[0]==0xf4&&s[1]>=0x90)))return 0;return n;}
/* Valid UTF-8 without controls or INI syntax, trimmed, <= 63 bytes; fallback "PS5 PC Game Launcher". */
static void clean_name(const char *in,char out[64]){
 size_t o=0;const unsigned char *s=(const unsigned char *)(in?in:"");while(*s&&o<63){size_t n=utf8_len(s);if(!n){++s;continue;}if(n==1&&(*s<0x20||*s==0x7f||strchr("=[];#\"\\",*s))){++s;continue;}if(o+n>63)break;memcpy(out+o,s,n);o+=n;s+=n;}
 out[o]=0;size_t a=0;while(out[a]==' ')++a;memmove(out,out+a,o-a+1);o-=a;while(o&&out[o-1]==' ')out[--o]=0;if(!o)strcpy(out,"PS5 PC Game Launcher");
}
static void base64(Text *t,const unsigned char *d,size_t n){static const char A[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";char q[4];for(size_t i=0;i<n;i+=3){uint32_t v=(uint32_t)d[i]<<16|(i+1<n?(uint32_t)d[i+1]<<8:0)|(i+2<n?d[i+2]:0);q[0]=A[v>>18];q[1]=A[(v>>12)&63];q[2]=i+1<n?A[(v>>6)&63]:'=';q[3]=i+2<n?A[v&63]:'=';put(t,q,4);wipe(&v,sizeof(v));}wipe(q,sizeof(q));}
static int cmp_u32(const void *a,const void *b){uint32_t x=*(const uint32_t *)a,y=*(const uint32_t *)b;return x<y?-1:x>y;}
static int sorted_ids(const uint32_t *in,size_t n,size_t max,uint32_t **out,size_t *count){
 *out=NULL;*count=0;if(!n)return 0;if(n>max||!in)return fail_errno(E2BIG);uint32_t *v=memory_alloc(n*sizeof(*v));if(!v)return fail_errno(ENOMEM);memcpy(v,in,n*sizeof(*v));qsort(v,n,sizeof(*v),cmp_u32);
 size_t k=0;for(size_t i=0;i<n;++i)if(v[i]&&(!k||v[k-1]!=v[i]))v[k++]=v[i];*out=v;*count=k;return 0;
}
/* gbe "{::Root::}/path" line for a Windows Cloud rule, or 0 when gbe cannot create it. */
static int cloud_dir(const SteamCloudRule *r,Text *t,unsigned index){
 static const char *const ROOTS[][2]={{"WinMyDocuments","WinMyDocuments"},{"SteamCloudDocuments","WinMyDocuments"},{"WinAppDataLocal","WinAppDataLocal"},{"WinAppDataLocalLow","WinAppDataLocalLow"},{"WinAppDataRoaming","WinAppDataRoaming"},{"WinSavedGames","WinSavedGames"}};
 if(r->os_other&&!r->os_windows)return 0;const char *token=NULL;for(size_t i=0;i<sizeof(ROOTS)/sizeof(ROOTS[0]);++i)if(ieq(r->root,ROOTS[i][0]))token=ROOTS[i][1];if(!token)return 0;
 char path[2*STEAM_APPINFO_PATH];size_t o=0;const char *p=r->path;if(strnlen(p,STEAM_APPINFO_PATH)==STEAM_APPINFO_PATH)return 0;
 while(*p){const char *rep=NULL;size_t skip=1;if(!strncmp(p,"{64BitSteamID}",14)){rep="{::64BitSteamID::}";skip=14;}else if(!strncmp(p,"{Steam3AccountID}",17)){rep="{::Steam3AccountID::}";skip=17;}
  else if((unsigned char)*p<0x20||strchr("{}%:*?<>|\"",*p))return 0;
  if(rep){size_t n=strlen(rep);if(o+n>=sizeof(path))return 0;memcpy(path+o,rep,n);o+=n;}else{if(o+1>=sizeof(path))return 0;path[o++]=*p=='\\'?'/':*p;}p+=skip;}
 path[o]=0;while(o&&path[o-1]=='/')path[--o]=0;const char *q=path;while(*q=='/')++q;
 for(const char *c=q;*c;){const char *e=strchr(c,'/');size_t n=e?(size_t)(e-c):strlen(c);if(!n||(n==1&&c[0]=='.')||(n==2&&c[0]=='.'&&c[1]=='.'))return 0;c+=n+(e?1:0);}
 putf(t,"dir%llu=",index);puts_(t,"{::");puts_(t,token);puts_(t,"::}");if(*q){puts_(t,"/");puts_(t,q);}puts_(t,"\n");return 1;
}
#define CONTROLLER_DIR "controller"
#define QD_SET "GamepadSetting"
#define QD_GAMEPAD_FILE CONTROLLER_DIR "/" QD_SET ".txt"
#define INPUT_LIST "ps5steam-input.txt"   /* Steam Input sets the layer wrote (controller/<name>.txt), steamworks_layer.h */
static const char *const WRITTEN[]={"steam_appid.txt","depots.txt",OWNED_APPS_FILE,"supported_languages.txt","configs.user.ini","configs.app.ini","configs.main.ini","steam_interfaces.txt",TICKET_FILE,QD_GAMEPAD_FILE};
/* gbe_fork's Steam Input map (steam_settings/controller/<action set>.txt: action=BUTTON, analog action=LJOY=joystick_move)
 * for Quantic Dream's "GamepadSetting" set, the action names Beyond: Two Souls asks for (0x140c01fcc..). */
static const char QD_GAMEPAD_MAP[]=
 "button_start=START\nbutton_a=A\nbutton_b=B\nbutton_x=X\nbutton_y=Y\n"
 "dpad_up=DUP\ndpad_down=DDOWN\ndpad_left=DLEFT\ndpad_right=DRIGHT\n"
 "left_bumper=LBUMPER\nright_bumper=RBUMPER\nleft_trigger=DLTRIGGER\nright_trigger=DRTRIGGER\n"
 "left_stick_click=LSTICK\nright_stick_click=RSTICK\n"
 "left_stick=LJOY=joystick_move\nright_stick=RJOY=joystick_move\n";
static int drop_controller_dir(const char *settings){char path[STEAMWORKS_PATH_MAX];if(join(path,sizeof(path),settings,CONTROLLER_DIR))return -1;
 if(rmdir(path)&&errno!=ENOENT&&errno!=ENOTEMPTY&&errno!=EEXIST&&errno!=ENOTDIR)return -1;return 0;}
static int drop_temp_file(const char *path){char tmp[STEAMWORKS_PATH_MAX];return temp_name(path,tmp,sizeof(tmp))?-1:remove_file(tmp);}
/* ---- Steam Input map (PEERS item 33a): controller/<set>.txt files, their names in INPUT_LIST ---- */
typedef struct {char name[STEAM_INPUT_SETS_MAX][STEAM_INPUT_NAME_MAX];unsigned n;} InputList;
static void input_list_read(const char *settings,InputList *l){
 memset(l,0,sizeof(*l));char path[STEAMWORKS_PATH_MAX];if(join(path,sizeof(path),settings,INPUT_LIST))return;struct stat st;int fd=open_regular(path,&st);if(fd<0)return;
 char buf[STEAM_INPUT_SETS_MAX*STEAM_INPUT_NAME_MAX+16];ssize_t n=st.st_size<(off_t)sizeof(buf)?read_full(fd,(unsigned char *)buf,sizeof(buf)-1):-1;close(fd);if(n<=0)return;buf[n]=0;
 if(strncmp(buf,"version=1\n",10))return;
 for(char *line=buf+10;*line&&l->n<STEAM_INPUT_SETS_MAX;){char *nl=strchr(line,'\n');if(!nl)break;*nl=0;if(steam_input_name_ok(line))memcpy(l->name[l->n++],line,strlen(line)+1);line=nl+1;}
}
static int input_path(const char *settings,const char *name,char *out,size_t cap){
 if(!steam_input_name_ok(name))return fail_errno(EINVAL);char rel[STEAM_INPUT_NAME_MAX+16];snprintf(rel,sizeof(rel),CONTROLLER_DIR "/%s.txt",name);return join(out,cap,settings,rel);
}
/* Every set file the list names, then the list. */
static int drop_input(const char *settings){
 InputList l;input_list_read(settings,&l);char path[STEAMWORKS_PATH_MAX];
 for(unsigned i=0;i<l.n;++i)if(input_path(settings,l.name[i],path,sizeof(path))||remove_file(path)||drop_temp_file(path))return -1;
 return join(path,sizeof(path),settings,INPUT_LIST)||remove_file(path)||drop_temp_file(path)?-1:0;
}
/* Before the Quantic Dream map: sets an earlier launch wrote and this map lacks go (exact names). After it: the map's sets,
 * except over a file the layer did not write (not listed, not GamepadSetting), and the new list. */
static int input_stale(const char *settings,const SteamInputMap *in,const InputList *old){
 char path[STEAMWORKS_PATH_MAX];unsigned sets=in?in->count:0;
 for(unsigned i=0;i<old->n;++i){int keep=0;for(unsigned k=0;k<sets&&!keep;++k)keep=!strcmp(old->name[i],in->set[k].name);
  if(!keep&&(input_path(settings,old->name[i],path,sizeof(path))||remove_file(path)))return -1;}
 return 0;
}
static int input_write(const char *settings,const SteamInputMap *in,const InputList *old,unsigned *written){
 char path[STEAMWORKS_PATH_MAX];unsigned sets=in?in->count:0,n=0;Text list={0};puts_(&list,"version=1\n");*written=0;
 if(sets>STEAM_INPUT_SETS_MAX){text_free(&list);return fail_errno(E2BIG);}
 if(sets){if(join(path,sizeof(path),settings,CONTROLLER_DIR)||ensure_dir(path)){int e=errno;text_free(&list);errno=e;return -1;}}
 for(unsigned k=0;k<sets;++k){const SteamInputSet *s=&in->set[k];int dup=0;for(unsigned j=0;j<k;++j)dup|=ieq(in->set[j].name,s->name);
  size_t len=strnlen(s->text,sizeof(s->text));if(dup||!len||len==sizeof(s->text)||input_path(settings,s->name,path,sizeof(path)))continue;
  int ours=ieq(s->name,QD_SET);for(unsigned i=0;i<old->n&&!ours;++i)ours=ieq(old->name[i],s->name);
  struct stat st;if(!ours&&!lstat(path,&st))continue;   /* the player's own file */
  if(write_file(path,s->text,len)){int e=errno;text_free(&list);errno=e;return -1;}puts_(&list,s->name);puts_(&list,"\n");++n;}
 int rc=list.error?fail_errno(ENOMEM):join(path,sizeof(path),settings,INPUT_LIST)?-1:n?write_file(path,list.p,list.n):remove_file(path);
 {int e=errno;text_free(&list);errno=e;}if(!rc)*written=n;return rc;
}
/* Ale & Tale Tavern hosts even a solo game. In gbe release-2026_09_27 the local matchmaking callbacks work
 * independently of the transport. Keep other games' offline fallback unless the player opts in. */
static int local_lobby(const SteamworksIdentity *id){
 const char *v=id->lobby_override;
 if(v&&(!strcmp(v,"1")||ieq(v,"on")))return 1;
 if(v&&(!strcmp(v,"0")||ieq(v,"off")))return 0;
 return id->appid==2683150u;
}
static int write_settings(const char *settings,const SteamworksIdentity *id,const char *original,unsigned *interfaces,unsigned *inputs){
 char path[STEAMWORKS_PATH_MAX];Text t={0};uint32_t *ids=NULL;size_t n=0;int rc=-1;char *list=NULL;
#define FILE_OUT(name) do{if(t.error){errno=ENOMEM;goto done;}if(join(path,sizeof(path),settings,name)||write_file(path,t.p,t.n))goto done;text_free(&t);}while(0)
 putf(&t,"%llu\n",id->appid);FILE_OUT("steam_appid.txt");
 /* Other owned apps (Source SDK Base): owned_app_ids.txt for a gbe that reads it, and depots.txt, whose entries the stock
  * gbe's BIsSubscribedApp also reports as owned (the game's own depots first, the apps after them, each once). */
 {uint32_t apps[STEAMWORKS_OWNED_APPS_MAX];size_t na=0;
  for(size_t i=0;i<id->owned_app_count;++i){uint32_t a=id->owned_apps[i];int seen=!a||a==id->appid||na>=STEAMWORKS_OWNED_APPS_MAX;for(size_t k=0;k<na&&!seen;++k)seen=apps[k]==a;if(!seen)apps[na++]=a;}
  if(sorted_ids(apps,na,STEAMWORKS_OWNED_APPS_MAX,&ids,&n))goto done;
  if(n)memcpy(apps,ids,n*sizeof(*ids));na=n;
  if(n){for(size_t i=0;i<n;++i)putf(&t,"%llu\n",ids[i]);FILE_OUT(OWNED_APPS_FILE);}else if(join(path,sizeof(path),settings,OWNED_APPS_FILE)||remove_file(path))goto done;
  memory_free(ids);ids=NULL;
  if(sorted_ids(id->depots,id->depot_count,STEAMWORKS_DEPOTS_MAX,&ids,&n))goto done;
  for(size_t i=0;i<n;++i)putf(&t,"%llu\n",ids[i]);
  for(size_t k=0;k<na;++k){int seen=0;for(size_t i=0;i<n&&!seen;++i)seen=ids[i]==apps[k];if(!seen)putf(&t,"%llu\n",apps[k]);}
  if(n||na){FILE_OUT("depots.txt");}else if(join(path,sizeof(path),settings,"depots.txt")||remove_file(path))goto done;}
 memory_free(ids);ids=NULL;
{const char *lang=steamworks_language_valid(id->language)?id->language:"english";
  /* The game's own languages when known (the configured one always listed), else every gbe language. */
  uint32_t m=id->languages&((1u<<STEAMWORKS_LANGUAGE_COUNT)-1u);if(m)m|=steamworks_language_bit(lang);
  for(size_t i=0;i<sizeof(LANGUAGES)/sizeof(LANGUAGES[0]);++i)if(!m||(m&(1u<<i))){puts_(&t,LANGUAGES[i]);puts_(&t,"\n");}}
 FILE_OUT("supported_languages.txt");
 {char name[64];clean_name(id->account_name,name);const char *lang=steamworks_language_valid(id->language)?id->language:"english";
  puts_(&t,"[user::general]\naccount_name=");puts_(&t,name);puts_(&t,"\naccount_steamid=");putf(&t,"%llu",id->steamid);puts_(&t,"\nlanguage=");puts_(&t,lang);puts_(&t,"\n");
  if(id->country&&strlen(id->country)==2&&id->country[0]>='A'&&id->country[0]<='Z'&&id->country[1]>='A'&&id->country[1]<='Z'){puts_(&t,"ip_country=");puts_(&t,id->country);puts_(&t,"\n");}
  if(id->encrypted_ticket&&id->encrypted_ticket_size){puts_(&t,"ticket=");base64(&t,id->encrypted_ticket,id->encrypted_ticket_size);puts_(&t,"\n");}
  puts_(&t,"\n[user::saves]\nlocal_save_path=" STEAMWORKS_USERDATA_WINDOWS "\\");putf(&t,"%llu",id->steamid&0xffffffffu);puts_(&t,"\n");FILE_OUT("configs.user.ini");}
 if(sorted_ids(id->owned_dlc,id->owned_dlc_count,STEAMWORKS_DLC_MAX,&ids,&n))goto done;
 puts_(&t,"[app::general]\nbranch_name=");puts_(&t,id->branch&&*id->branch?id->branch:"public");
 puts_(&t,"\n\n[app::dlcs]\nunlock_all=0\n");for(size_t i=0;i<n;++i){if(ids[i]==id->appid)continue;putf(&t,"%llu=",ids[i]);putf(&t,"DLC %llu\n",ids[i]);}
 {Text dirs={0};unsigned k=0;for(size_t i=0;i<id->cloud_count&&id->cloud;++i)k+=(unsigned)cloud_dir(&id->cloud[i],&dirs,k+1);
  puts_(&t,"\n[app::cloud_save::general]\ncreate_default_dir=0\ncreate_specific_dirs=");puts_(&t,k?"1\n":"0\n");if(k){puts_(&t,"\n[app::cloud_save::win]\n");if(dirs.error)t.error=1;else put(&t,dirs.p,dirs.n);}text_free(&dirs);}
 FILE_OUT("configs.app.ini");
 puts_(&t,"[main::connectivity]\ndisable_lan_only=0\ndisable_networking=1\noffline=1\n");
 puts_(&t,local_lobby(id)?"disable_lobby_creation=0\n":"disable_lobby_creation=1\n");
 puts_(&t,"disable_source_query=1\nshare_leaderboards_over_network=0\n");FILE_OUT("configs.main.ini");
 if(original){
  list=memory_alloc(STEAMWORKS_INTERFACES_MAX*(STEAMWORKS_INTERFACE_LEN+1)+1);if(!list){errno=ENOMEM;goto done;}unsigned count=0;
  if(steamworks_interfaces_file(original,list,STEAMWORKS_INTERFACES_MAX*(STEAMWORKS_INTERFACE_LEN+1)+1,&count))goto done;*interfaces=count;
  /* No interface found: keep a hand-supplied file, if any (old/odd SDKs). */
  if(count){if(join(path,sizeof(path),settings,"steam_interfaces.txt")||write_file(path,list,strlen(list)))goto done;}
 }else if(join(path,sizeof(path),settings,"steam_interfaces.txt")||remove_file(path))goto done;   /* steamclient: the emulator needs none */
 if(join(path,sizeof(path),settings,TICKET_FILE))goto done;
 if(id->ownership_ticket&&id->ownership_ticket_size){if(write_file(path,id->ownership_ticket,id->ownership_ticket_size))goto done;}else if(remove_file(path))goto done;
 {InputList *old=memory_calloc(1,sizeof(*old));if(!old){errno=ENOMEM;goto done;}input_list_read(settings,old);int qd_taken=0;
  for(unsigned k=0;id->input&&k<id->input->count&&k<STEAM_INPUT_SETS_MAX;++k)qd_taken|=ieq(id->input->set[k].name,QD_SET);
  int bad=input_stale(settings,id->input,old);
  if(!bad&&!qd_taken){if(id->qd_gamepad){if(join(path,sizeof(path),settings,CONTROLLER_DIR)||ensure_dir(path))bad=1;else{puts_(&t,QD_GAMEPAD_MAP);if(t.error){errno=ENOMEM;bad=1;}else if(join(path,sizeof(path),settings,QD_GAMEPAD_FILE)||write_file(path,t.p,t.n))bad=1;text_free(&t);}}
   else if(join(path,sizeof(path),settings,QD_GAMEPAD_FILE)||remove_file(path))bad=1;}
  unsigned n=0;if(!bad&&input_write(settings,id->input,old,&n))bad=1;
  {int e=errno;memory_free(old);errno=e;}if(bad||drop_controller_dir(settings))goto done;if(inputs)*inputs=n;}
 rc=0;
 done:{int e=errno;text_free(&t);memory_free(ids);memory_free(list);errno=e;}return rc;
#undef FILE_OUT
}

/* ---- apply / restore ---- */
static int finish(SteamworksResult *r,int status,int error,const char *rel){
 r->status=status;r->error=status?error:0;if(status&&rel){size_t n=strlen(rel);if(n<sizeof(r->path))memcpy(r->path,rel,n+1);}
 if(status)diag_emit(DIAG_RUNTIME_FAILED,STAGE_APPLY+status,error);return status;
}
static int valid_identity(const SteamworksIdentity *id){
 return id&&id->appid&&id->steamid&&(!id->owned_dlc_count||id->owned_dlc)&&(!id->depot_count||id->depots)&&id->owned_dlc_count<=STEAMWORKS_DLC_MAX&&id->depot_count<=STEAMWORKS_DEPOTS_MAX&&(!id->cloud_count||id->cloud)&&id->cloud_count<=STEAM_APPINFO_CLOUD&&(!id->owned_app_count||id->owned_apps)&&id->owned_app_count<=STEAMWORKS_OWNED_APPS_MAX
  &&(!id->branch||!*id->branch||steam_branch_valid(id->branch))
  &&(!id->input||id->input->count<=STEAM_INPUT_SETS_MAX)&&(!id->ownership_ticket_size||id->ownership_ticket)&&(!id->encrypted_ticket_size||id->encrypted_ticket)&&id->ownership_ticket_size<=STEAMWORKS_TICKET_MAX&&id->encrypted_ticket_size<=STEAMWORKS_TICKET_MAX;
}
typedef struct {char dll[STEAMWORKS_PATH_MAX],orig[STEAMWORKS_PATH_MAX],settings[STEAMWORKS_PATH_MAX],emu[STEAMWORKS_PATH_MAX],added[STEAMWORKS_PATH_MAX];const char *name;int arch;} Paths;
static int make_paths(Paths *p,const char *root,const char *rel,const char *emulator_dir){
 if(join(p->dll,sizeof(p->dll),root,rel))return -1;int n=snprintf(p->orig,sizeof(p->orig),"%s.orig",p->dll);if(n<0||(size_t)n>=sizeof(p->orig))return fail_errno(ENAMETOOLONG);
 n=snprintf(p->added,sizeof(p->added),"%s" STEAMWORKS_ADDED_SUFFIX,p->dll);if(n<0||(size_t)n>=sizeof(p->added))return fail_errno(ENAMETOOLONG);
 p->name=base_name(p->dll);size_t dir=(size_t)(p->name-p->dll);if(dir+sizeof(SETTINGS_DIR)>sizeof(p->settings))return fail_errno(ENAMETOOLONG);memcpy(p->settings,p->dll,dir);memcpy(p->settings+dir,SETTINGS_DIR,sizeof(SETTINGS_DIR));
 p->arch=ieq(p->name,"steam_api64.dll")?64:32;return emulator_dir?join(p->emu,sizeof(p->emu),emulator_dir,p->arch==64?"steam_api64.dll":"steam_api.dll"):0;
}
#define ADDED_NOTE "PS5 PC Game Launcher: gbe_fork's steam_api put here, the copy had none (removed with it).\n"
/* The layer's note beside a steam_api it added (steamworks_apply_local): a regular file starting with ADDED_NOTE. */
static int added_ok(const char *added){struct stat st;int fd=open_regular(added,&st);if(fd<0)return 0;char b[sizeof(ADDED_NOTE)];ssize_t n=read_full(fd,(unsigned char *)b,sizeof(b)-1);close(fd);return n==(ssize_t)sizeof(ADDED_NOTE)-1&&!memcmp(b,ADDED_NOTE,sizeof(ADDED_NOTE)-1);}
static int absent(const char *path){struct stat st;return lstat(path,&st)&&errno==ENOENT;}
/* .orig is the game's own DLL: right arch, not the emulator, and (when recorded) unchanged. */
static int original_ok(const Paths *p,const StateEntry *e,Print *out){
 Print o;if(print_file(p->orig,&o))return 0;if(o.arch!=p->arch||o.marker)return 0;if(e&&!same_print(&o,&e->orig))return 0;if(out)*out=o;return 1;
}
static int apply_one(const char *root,const char *rel,const char *emulator_dir,const SteamworksIdentity *id,SteamworksResult *r){
 Paths *p=memory_calloc(1,sizeof(*p));State *s=memory_calloc(1,sizeof(*s));int status=STEAMWORKS_E_LIMIT,err=ENOMEM;if(!p||!s)goto done;
 if(make_paths(p,root,rel,emulator_dir)){err=errno;goto done;}
 Print emu,cur;if(print_file(p->emu,&emu)||emu.arch!=p->arch||!emu.marker){status=STEAMWORKS_E_EMULATOR;err=errno?errno:EINVAL;goto done;}
 if(print_file(p->dll,&cur)){err=errno;status=err==ELOOP||err==EFTYPE?STEAMWORKS_E_UNSAFE:err==EFBIG?STEAMWORKS_E_LIMIT:STEAMWORKS_E_READ;goto done;}
 if(!cur.marker&&cur.arch!=p->arch){++r->skipped;status=STEAMWORKS_OK;err=0;goto done;} /* not the library its name promises: left alone */
 if(ensure_dir(p->settings)){status=STEAMWORKS_E_SETTINGS;err=errno;goto done;}
 state_read(p->settings,s);StateEntry *e=state_find(s,p->name);
 if(cur.marker){
  /* Already an emulator (ours, maybe an older runtime build): the game's DLL is the .orig. */
  /* A steam_api the layer added where the copy had none (local copies): no original, no state entry. */
  Print o;int added=0;if(!original_ok(p,e,&o)){if(!absent(p->orig)||!added_ok(p->added)){status=STEAMWORKS_E_ORIGINAL;err=ENOENT;goto done;}added=1;}
  int swap=!same_print(&cur,&emu);
  if(!added&&(swap||!e||!same_print(&e->emu,&emu))){if(!(e=state_slot(s,p->name))){status=STEAMWORKS_E_SETTINGS;err=E2BIG;goto done;}e->orig=o;e->emu=emu;if(state_write(p->settings,s)){status=STEAMWORKS_E_SETTINGS;err=errno;goto done;}}
  if(swap){if(copy_file(p->emu,p->dll,&emu)){status=STEAMWORKS_E_WRITE;err=errno;goto done;}++r->swapped;}else ++r->current;
 }else{
  /* First swap, or a newer original from a game update: keep it before replacing it. */
  Print o;int kept=print_file(p->orig,&o)==0&&same_print(&o,&cur)&&!o.marker;
  if(!kept){struct stat st;if(!lstat(p->orig,&st)&&!S_ISREG(st.st_mode)){status=STEAMWORKS_E_UNSAFE;err=EEXIST;goto done;}if(FAULT("backup")||copy_file(p->dll,p->orig,&cur)){status=STEAMWORKS_E_BACKUP;err=errno;goto done;}}
  if(files_equal(p->dll,p->orig)!=1){status=STEAMWORKS_E_BACKUP;err=errno?errno:EIO;goto done;}
  if(!(e=state_slot(s,p->name))){status=STEAMWORKS_E_SETTINGS;err=E2BIG;goto done;}
  e->orig=cur;e->emu=emu;if(state_write(p->settings,s)){status=STEAMWORKS_E_SETTINGS;err=errno;goto done;}
  if(FAULT("swap")||copy_file(p->emu,p->dll,&emu)){status=STEAMWORKS_E_WRITE;err=errno?errno:EIO;goto done;}++r->swapped;
 }
 {unsigned count=0,sets=0;if(FAULT("settings")||write_settings(p->settings,id,cur.marker&&absent(p->orig)?NULL:p->orig,&count,&sets)){status=STEAMWORKS_E_SETTINGS;err=errno;goto done;}r->interfaces=count;r->input_sets=sets;}
 status=STEAMWORKS_OK;err=0;
 done:memory_free(p);memory_free(s);if(status)return finish(r,status,err,rel);return 0;
}
static int discover(const char *root,char (**paths)[STEAMWORKS_PATH_MAX],unsigned *count,SteamworksResult *r){
 *paths=memory_calloc(STEAMWORKS_FOUND_MAX,STEAMWORKS_PATH_MAX);if(!*paths)return finish(r,STEAMWORKS_E_LIMIT,ENOMEM,NULL);
 if(steamworks_find(root,*paths,STEAMWORKS_FOUND_MAX,count)){int e=errno;memory_free(*paths);*paths=NULL;return finish(r,e==E2BIG||e==ENAMETOOLONG?STEAMWORKS_E_LIMIT:e==ENOTDIR?STEAMWORKS_E_ARGUMENT:STEAMWORKS_E_READ,e,NULL);}
 r->found=*count;return 0;
}
int steamworks_apply(const char *root,const char *emulator_dir,const SteamworksIdentity *id,const SteamworksLicense *license,SteamworksResult *r){
 if(!r)return STEAMWORKS_E_ARGUMENT;memset(r,0,sizeof(*r));
 if(!license||license->confirmed!=1||!id||license->appid!=id->appid||license->steamid!=id->steamid||!license->appid||!license->steamid)return finish(r,STEAMWORKS_E_LICENSE,EPERM,NULL);
 if(!valid_identity(id)||!root||!*root||!emulator_dir||!*emulator_dir)return finish(r,STEAMWORKS_E_ARGUMENT,EINVAL,NULL);
 diag_emit(DIAG_RUNTIME_STAGE,STAGE_APPLY,0);
 /* Back from the steamclient mode: its folder and steam_appid.txt go before the library is swapped. */
 if(client_remove(root))return finish(r,STEAMWORKS_E_SETTINGS,errno,STEAMWORKS_CLIENT_DIR);
 char (*paths)[STEAMWORKS_PATH_MAX];unsigned count=0;int rc=discover(root,&paths,&count,r);if(rc)return rc;
 for(unsigned i=0;i<count&&!rc;++i)rc=apply_one(root,paths[i],emulator_dir,id,r);memory_free(paths);
 if(!rc)diag_emit(DIAG_RUNTIME_STAGE,STAGE_APPLIED,(int)r->found);return rc;
}
/* Leftover temp file of an interrupted atomic write of path (regular files only). */
static int drop_temp(const char *path){char tmp[STEAMWORKS_PATH_MAX];return temp_name(path,tmp,sizeof(tmp))?-1:remove_file(tmp);}
static int unlayer_settings(const char *settings,const char *name){
 State s;state_read(settings,&s);StateEntry *e=state_find(&s,name);if(e){memset(e,0,sizeof(*e));if(state_write(settings,&s))return -1;}
 for(unsigned i=0;i<4;++i)if(s.e[i].present)return 0; /* another DLL in this folder still uses the settings */
 char path[STEAMWORKS_PATH_MAX];for(size_t i=0;i<sizeof(WRITTEN)/sizeof(WRITTEN[0]);++i){if(join(path,sizeof(path),settings,WRITTEN[i])||remove_file(path)||drop_temp(path))return -1;}
 if(drop_input(settings)||drop_controller_dir(settings))return -1;
 if(join(path,sizeof(path),settings,STATE_FILE)||drop_temp(path))return -1;
 if(rmdir(settings)&&errno!=ENOTEMPTY&&errno!=EEXIST&&errno!=ENOENT)return -1;return 0;
}
/* client: also remove the steamclient folder (a restore proper; the steamclient mode keeps it). */
static int restore_impl(const char *root,SteamworksResult *r,int client){
 if(!r)return STEAMWORKS_E_ARGUMENT;memset(r,0,sizeof(*r));if(!root||!*root)return finish(r,STEAMWORKS_E_ARGUMENT,EINVAL,NULL);
 char (*paths)[STEAMWORKS_PATH_MAX];unsigned count=0;int rc=discover(root,&paths,&count,r);if(rc)return rc;Paths *p=memory_calloc(1,sizeof(*p));State *s=memory_calloc(1,sizeof(*s));
 if(!p||!s){memory_free(paths);memory_free(p);memory_free(s);return finish(r,STEAMWORKS_E_LIMIT,ENOMEM,NULL);}
 for(unsigned i=0;i<count&&!rc;++i){
  if(make_paths(p,root,paths[i],NULL)){rc=finish(r,STEAMWORKS_E_LIMIT,errno,paths[i]);break;}
  if(drop_temp(p->dll)||drop_temp(p->orig)){rc=finish(r,STEAMWORKS_E_WRITE,errno,paths[i]);break;}
  Print cur;if(print_file(p->dll,&cur)){rc=finish(r,STEAMWORKS_E_READ,errno,paths[i]);break;}
  state_read(p->settings,s);StateEntry *e=state_find(s,p->name);Print o;
  if(!cur.marker&&added_ok(p->added)&&remove_file(p->added)){rc=finish(r,STEAMWORKS_E_SETTINGS,errno,paths[i]);break;}   /* a real one came back: the note goes */
  if(!cur.marker){
   /* Already the game's own DLL (put back by "Sprawdź pliki" or a game update while the layer was on):
    * drop what the layer left. .orig goes only when it is provably our copy (same bytes as the DLL or
    * as the recorded original); an unknown .orig stays. */
   if(e){if(print_file(p->orig,&o)==0&&!o.marker&&(same_print(&o,&cur)||same_print(&o,&e->orig))&&remove_file(p->orig)){rc=finish(r,STEAMWORKS_E_SETTINGS,errno,paths[i]);break;}
    if(unlayer_settings(p->settings,p->name)){rc=finish(r,STEAMWORKS_E_SETTINGS,errno,paths[i]);break;}}
   continue;}
  if(!original_ok(p,e,&o)){
   /* Added by the layer (local copy without steam_api): the DLL and its note go, nothing comes back. */
   if(absent(p->orig)&&added_ok(p->added)){if(FAULT("restore")||remove_file(p->dll)||remove_file(p->added)){rc=finish(r,STEAMWORKS_E_WRITE,errno?errno:EIO,paths[i]);break;}
    ++r->restored;if(unlayer_settings(p->settings,p->name)){rc=finish(r,STEAMWORKS_E_SETTINGS,errno,paths[i]);break;}continue;}
   rc=finish(r,STEAMWORKS_E_ORIGINAL,ENOENT,paths[i]);break;}
  if(FAULT("restore")||copy_file(p->orig,p->dll,&o)||files_equal(p->orig,p->dll)!=1){rc=finish(r,STEAMWORKS_E_WRITE,errno?errno:EIO,paths[i]);break;}
  ++r->restored;if(remove_file(p->orig)||unlayer_settings(p->settings,p->name)){rc=finish(r,STEAMWORKS_E_SETTINGS,errno,paths[i]);break;}
 }
 memory_free(paths);memory_free(p);memory_free(s);
 if(!rc&&client&&client_remove(root))rc=finish(r,STEAMWORKS_E_SETTINGS,errno,STEAMWORKS_CLIENT_DIR);
 if(!rc)diag_emit(DIAG_RUNTIME_STAGE,STAGE_RESTORED,(int)r->restored);return rc;
}
int steamworks_restore(const char *root,const char *emulator_dir,SteamworksResult *r){(void)emulator_dir;return restore_impl(root,r,1);}
int steamworks_forget(const char *root,SteamworksResult *r){
 if(!r)return STEAMWORKS_E_ARGUMENT;memset(r,0,sizeof(*r));if(!root||!*root)return finish(r,STEAMWORKS_E_ARGUMENT,EINVAL,NULL);
 char (*paths)[STEAMWORKS_PATH_MAX];unsigned count=0;int rc=discover(root,&paths,&count,r);if(rc)return rc;Paths *p=memory_calloc(1,sizeof(*p));if(!p){memory_free(paths);return finish(r,STEAMWORKS_E_LIMIT,ENOMEM,NULL);}
 for(unsigned i=0;i<count&&!rc;++i){char path[STEAMWORKS_PATH_MAX];if(make_paths(p,root,paths[i],NULL)){rc=finish(r,STEAMWORKS_E_LIMIT,errno,paths[i]);break;}
  if(join(path,sizeof(path),p->settings,"configs.user.ini")||remove_file(path)||join(path,sizeof(path),p->settings,TICKET_FILE)||remove_file(path)||join(path,sizeof(path),p->settings,OWNED_APPS_FILE)||remove_file(path))rc=finish(r,STEAMWORKS_E_SETTINGS,errno,paths[i]);}
 memory_free(paths);memory_free(p);
 if(!rc){char path[STEAMWORKS_PATH_MAX];if(join(path,sizeof(path),root,STEAMWORKS_CLIENT_DIR "/" SETTINGS_DIR "/configs.user.ini")||remove_file(path)||
           join(path,sizeof(path),root,STEAMWORKS_CLIENT_DIR "/" SETTINGS_DIR "/" OWNED_APPS_FILE)||remove_file(path))rc=finish(r,STEAMWORKS_E_SETTINGS,errno,STEAMWORKS_CLIENT_DIR);}
 if(!rc)diag_emit(DIAG_RUNTIME_STAGE,STAGE_FORGOTTEN,(int)count);return rc;
}
/* ---- steamclient mode ----
 * <root>/STEAMWORKS_CLIENT_DIR holds gbe's steamclient(64).dll + GameOverlayRenderer(64).dll of the game's
 * arch, steam_settings/ beside them (gbe reads its config next to steamclient) and CLIENT_STATE, which
 * names the steam_appid.txt the layer created (Valve's steam_api reads it from the working folder). */
#define CLIENT_STATE "ps5steam-client.txt"
static const char *const CLIENT_FILES[]={"steamclient.dll","steamclient64.dll","GameOverlayRenderer.dll","GameOverlayRenderer64.dll"};
static const char *client_dll(int arch){return arch==64?"steamclient64.dll":"steamclient.dll";}
static const char *client_overlay(int arch){return arch==64?"GameOverlayRenderer64.dll":"GameOverlayRenderer.dll";}
int steamworks_client_ready(const char *emulator_dir,int arch){
 if(!emulator_dir||!*emulator_dir||(arch!=32&&arch!=64))return 0;char path[STEAMWORKS_PATH_MAX];Print p;
 if(join(path,sizeof(path),emulator_dir,client_dll(arch))||print_file(path,&p)||p.arch!=arch||!p.marker)return 0;
 if(join(path,sizeof(path),emulator_dir,client_overlay(arch))||print_file(path,&p)||p.arch!=arch)return 0;
 return 1;
}
/* Folder relative to root without "..", leading '/' or hidden components ("" = root). */
static int rel_dir_ok(const char *d){if(!d)return 0;if(d[0]=='/')return 0;for(const char *c=d;*c;){const char *e=strchr(c,'/');size_t n=e?(size_t)(e-c):strlen(c);if(!n||c[0]=='.')return 0;c+=n+(e?1:0);}return strlen(d)<STEAMWORKS_PATH_MAX/2;}
static int client_state_read(const char *client,char *appid_txt,size_t cap){
 appid_txt[0]=0;char path[STEAMWORKS_PATH_MAX];if(join(path,sizeof(path),client,CLIENT_STATE))return -1;struct stat st;int fd=open_regular(path,&st);if(fd<0)return errno==ENOENT?0:-1;
 char buf[STEAMWORKS_PATH_MAX+64];ssize_t n=st.st_size<(off_t)sizeof(buf)?read_full(fd,(unsigned char *)buf,sizeof(buf)-1):-1;close(fd);if(n<=0)return 0;buf[n]=0;
 if(strncmp(buf,"version=1\n",10))return 0;char *a=strstr(buf+10,"appid_txt=");if(!a)return 0;a+=10;char *nl=strchr(a,'\n');if(nl)*nl=0;
 if(strlen(a)<cap&&strlen(a)>=15&&!strcmp(a+strlen(a)-15,"steam_appid.txt")&&rel_dir_ok(a))memcpy(appid_txt,a,strlen(a)+1);return 0;
}
/* steam_appid.txt the layer created: removed only while it still holds "<digits>\n" (never the game's own). */
static int drop_appid_txt(const char *root,const char *rel){
 if(!rel[0])return 0;char path[STEAMWORKS_PATH_MAX];if(join(path,sizeof(path),root,rel))return -1;struct stat st;int fd=open_regular(path,&st);if(fd<0)return errno==ENOENT?0:-1;
 char b[24];ssize_t n=st.st_size<(off_t)sizeof(b)?read_full(fd,(unsigned char *)b,sizeof(b)-1):-1;close(fd);if(n<2)return 0;b[n]=0;
 for(ssize_t i=0;i<n-1;++i)if(b[i]<'0'||b[i]>'9')return 0;return b[n-1]=='\n'?remove_file(path):0;
}
/* Removes everything the steamclient mode wrote (switch back to the library, restore, uninstall). */
static int client_remove(const char *root){
 char client[STEAMWORKS_PATH_MAX],path[STEAMWORKS_PATH_MAX],settings[STEAMWORKS_PATH_MAX],txt[STEAMWORKS_PATH_MAX];struct stat st;
 if(join(client,sizeof(client),root,STEAMWORKS_CLIENT_DIR))return -1;if(lstat(client,&st))return errno==ENOENT?0:-1;if(!S_ISDIR(st.st_mode))return fail_errno(ENOTDIR);
 if(client_state_read(client,txt,sizeof(txt))||drop_appid_txt(root,txt))return -1;
 for(size_t i=0;i<sizeof(CLIENT_FILES)/sizeof(CLIENT_FILES[0]);++i)if(join(path,sizeof(path),client,CLIENT_FILES[i])||remove_file(path)||drop_temp(path))return -1;
 if(join(settings,sizeof(settings),client,SETTINGS_DIR))return -1;
 for(size_t i=0;i<sizeof(WRITTEN)/sizeof(WRITTEN[0]);++i)if(join(path,sizeof(path),settings,WRITTEN[i])||remove_file(path)||drop_temp(path))return -1;
 if(drop_input(settings)||drop_controller_dir(settings))return -1;
 if(rmdir(settings)&&errno!=ENOENT&&errno!=ENOTEMPTY&&errno!=EEXIST)return -1;
 if(join(path,sizeof(path),client,CLIENT_STATE)||remove_file(path)||drop_temp(path))return -1;
 if(rmdir(client)&&errno!=ENOENT&&errno!=ENOTEMPTY&&errno!=EEXIST)return -1;return 0;
}
/* Bundle file -> client folder when it differs (size + FNV-1a of both). */
static int client_copy(const char *emulator_dir,const char *client,const char *name,int arch,int marker,unsigned *copied){
 char src[STEAMWORKS_PATH_MAX],dst[STEAMWORKS_PATH_MAX];Print s,d;if(join(src,sizeof(src),emulator_dir,name)||join(dst,sizeof(dst),client,name))return -1;
 if(print_file(src,&s))return -1;if(s.arch!=arch||(marker&&!s.marker))return fail_errno(EINVAL);
 if(!print_file(dst,&d)&&same_print(&s,&d))return 0;if(errno==ELOOP||errno==EFTYPE)return fail_errno(EEXIST);
 if(copy_file(src,dst,&s))return -1;++*copied;return 0;
}
int steamworks_apply_client(const char *root,const char *emulator_dir,int arch,const char *appid_dir,const SteamworksIdentity *id,const SteamworksLicense *license,SteamworksResult *r){
 if(!r)return STEAMWORKS_E_ARGUMENT;memset(r,0,sizeof(*r));
 if(!license||license->confirmed!=1||!id||license->appid!=id->appid||license->steamid!=id->steamid||!license->appid||!license->steamid)return finish(r,STEAMWORKS_E_LICENSE,EPERM,NULL);
 if(!valid_identity(id)||!root||!*root||!emulator_dir||!*emulator_dir||(arch!=32&&arch!=64)||!rel_dir_ok(appid_dir?appid_dir:""))return finish(r,STEAMWORKS_E_ARGUMENT,EINVAL,NULL);
 if(!steamworks_client_ready(emulator_dir,arch))return finish(r,STEAMWORKS_E_EMULATOR,ENOENT,NULL);
 diag_emit(DIAG_RUNTIME_STAGE,STAGE_CLIENT,arch);
 /* 1. The game's own (signed) steam_api back in place of a library swapped by an earlier launch. */
 SteamworksResult back;int rc=restore_impl(root,&back,0);if(rc){*r=back;return rc;}
 r->found=back.found;r->restored=back.restored;
 char client[STEAMWORKS_PATH_MAX],settings[STEAMWORKS_PATH_MAX],txt[STEAMWORKS_PATH_MAX],state[STEAMWORKS_PATH_MAX+64];
 if(join(client,sizeof(client),root,STEAMWORKS_CLIENT_DIR)||join(settings,sizeof(settings),client,SETTINGS_DIR))return finish(r,STEAMWORKS_E_LIMIT,errno,NULL);
 if(ensure_dir(client)||ensure_dir(settings))return finish(r,STEAMWORKS_E_SETTINGS,errno,STEAMWORKS_CLIENT_DIR);
 /* 2. steamclient + overlay of the game's arch (the other arch's copies from an older choice go). */
 unsigned copied=0;
 if(FAULT("client")||client_copy(emulator_dir,client,client_dll(arch),arch,1,&copied)||client_copy(emulator_dir,client,client_overlay(arch),arch,0,&copied))
  return finish(r,errno==EEXIST?STEAMWORKS_E_UNSAFE:STEAMWORKS_E_WRITE,errno,STEAMWORKS_CLIENT_DIR);
 {char path[STEAMWORKS_PATH_MAX];int other=arch==64?32:64;if(join(path,sizeof(path),client,client_dll(other))||remove_file(path)||join(path,sizeof(path),client,client_overlay(other))||remove_file(path))return finish(r,STEAMWORKS_E_WRITE,errno,STEAMWORKS_CLIENT_DIR);}
 r->swapped=copied;
 /* 3. gbe configuration beside steamclient (no steam_interfaces.txt: steamclient serves every version). */
 {unsigned count=0,sets=0;if(FAULT("settings")||write_settings(settings,id,NULL,&count,&sets))return finish(r,STEAMWORKS_E_SETTINGS,errno,STEAMWORKS_CLIENT_DIR);r->input_sets=sets;}
 /* 4. steam_appid.txt in the working folder when the game has none (recorded, removed on restore). */
 if(client_state_read(client,txt,sizeof(txt)))return finish(r,STEAMWORKS_E_SETTINGS,errno,STEAMWORKS_CLIENT_DIR);
 char want[STEAMWORKS_PATH_MAX];const char *dir=appid_dir?appid_dir:"";if(join(want,sizeof(want),dir,"steam_appid.txt"))return finish(r,STEAMWORKS_E_LIMIT,errno,NULL);
 if(txt[0]&&strcmp(txt,want)&&drop_appid_txt(root,txt))return finish(r,STEAMWORKS_E_SETTINGS,errno,txt);
 {char path[STEAMWORKS_PATH_MAX],sp[STEAMWORKS_PATH_MAX];struct stat st;if(join(path,sizeof(path),root,want))return finish(r,STEAMWORKS_E_LIMIT,errno,NULL);
  int ours=!strcmp(txt,want),create=0;
  if(lstat(path,&st)){if(errno!=ENOENT)return finish(r,STEAMWORKS_E_SETTINGS,errno,want);create=ours=1;}
  /* The state names the file before it exists: a crash in between never leaves it adopted as the game's own. */
  int n=ours?snprintf(state,sizeof(state),"version=1\nappid_txt=%s\n",want):snprintf(state,sizeof(state),"version=1\n");
  if(n<0||(size_t)n>=sizeof(state)||join(sp,sizeof(sp),client,CLIENT_STATE)||write_file(sp,state,(size_t)n))return finish(r,STEAMWORKS_E_SETTINGS,errno?errno:ENAMETOOLONG,STEAMWORKS_CLIENT_DIR);
  if(create){char line[16];n=snprintf(line,sizeof(line),"%u\n",(unsigned)id->appid);
   if(FAULT("appid-txt")||write_file(path,line,(size_t)n))return finish(r,STEAMWORKS_E_SETTINGS,errno,want);}}
 diag_emit(DIAG_RUNTIME_STAGE,STAGE_CLIENT_READY,(int)copied);return 0;
}
int steamworks_client_present(const char *root){char client[STEAMWORKS_PATH_MAX];struct stat st;return root&&!join(client,sizeof(client),root,STEAMWORKS_CLIENT_DIR)&&!lstat(client,&st)&&S_ISDIR(st.st_mode);}
int steamworks_remote_dir(const char *prefix,uint64_t steamid,uint32_t appid,char *out,size_t cap){
 if(!prefix||!*prefix||!steamid||!appid||!out||!cap)return fail_errno(EINVAL);
 int n=snprintf(out,cap,"%s%s" STEAMWORKS_USERDATA_PREFIX "/%llu/%llu/remote",prefix,prefix[strlen(prefix)-1]=='/'?"":"/",(unsigned long long)(steamid&0xffffffffu),(unsigned long long)appid);
 return n<0||(size_t)n>=cap?fail_errno(ENAMETOOLONG):0;
}
/* ---- local copies of Steam games (PEERS item 33b) ---- */
static int copy_str_(char *out,size_t cap,const char *s){size_t n=strlen(s);if(n>=cap)return -1;memcpy(out,s,n+1);return 0;}
static uint32_t le32(const unsigned char *b){return (uint32_t)b[0]|(uint32_t)b[1]<<8|(uint32_t)b[2]<<16|(uint32_t)b[3]<<24;}
int steamworks_valve_signed(const char *path){
 if(!path)return fail_errno(EINVAL);struct stat st;int fd=open_regular(path,&st);if(fd<0)return -1;unsigned char h[4096];ssize_t n=read_full(fd,h,sizeof(h));int rc=0;
 if(n<0){int e=errno;close(fd);errno=e;return -1;}
 if(pe_arch(h,(size_t)n)){uint32_t pe=le32(h+60);size_t opt=(size_t)pe+24;int wide=h[opt]==0x0b&&h[opt+1]==0x02;unsigned optsize=h[pe+20]|h[pe+21]<<8;
  size_t count_at=opt+(wide?108:92),dirs=opt+(wide?112:96);
  /* the certificate table (data directory 4): a file offset and a size; Valve's library names "Valve" in its signer */
  if(dirs+40<=(size_t)n&&dirs+40<=opt+optsize&&le32(h+count_at)>=5){uint32_t off=le32(h+dirs+32),size=le32(h+dirs+36);
   if(off&&size>=8&&size<=65536u&&(uint64_t)off+size<=(uint64_t)st.st_size){unsigned char *b=memory_alloc(size);
    if(!b)rc=fail_errno(ENOMEM);
    else{ssize_t got=pread(fd,b,size,(off_t)off);if(got==(ssize_t)size)for(uint32_t i=0;i+5<=size&&!rc;++i)rc=b[i]=='V'&&!memcmp(b+i,"Valve",5);else if(got<0)rc=-1;memory_free(b);}}}}
 {int e=errno;close(fd);errno=e;}return rc;
}
/* Files other Steam emulators and fixes keep beside a game (any case). ColdClientLoader's are handled on their own. */
static const char *const FOREIGN_MARKERS[]={"steam_emu.ini","OnlineFix.ini","OnlineFix.dll","OnlineFix64.dll","SmartSteamEmu.ini","SmartSteamEmu",
 "steam_api_o.dll","steam_api64_o.dll","cream_api.ini","ALI213.ini","valve.ini","CPY.ini","CODEX.ini","3DMGAME.ini"};
#define LOADER_INI "ColdClientLoader.ini"
typedef struct {int markers,loader,api;} DirLook;
static int look_visit(void *ctx,const char *name){
 DirLook *l=ctx;for(size_t i=0;i<sizeof(FOREIGN_MARKERS)/sizeof(FOREIGN_MARKERS[0]);++i)if(ieq(name,FOREIGN_MARKERS[i]))l->markers=1;
 if(ieq(name,LOADER_INI))l->loader=1;if(ieq(name,"steam_api.dll")||ieq(name,"steam_api64.dll"))l->api=1;return 0;
}
static int look_dir(const char *root,const char *rel,DirLook *l){char full[STEAMWORKS_PATH_MAX];memset(l,0,sizeof(*l));if(join(full,sizeof(full),root,rel))return -1;int rc=list_dir(full,look_visit,l);return rc&&errno==ENOENT?0:rc;}
static void dir_of(const char *rel,char *out,size_t cap){size_t n=strlen(rel);const char *s=strrchr(rel,'/');n=s?(size_t)(s-rel):0;if(n>=cap)n=0;memcpy(out,rel,n);out[n]=0;}
/* First line "<digits>" of a small regular file (steam_appid.txt): the AppID, else 0. */
static uint32_t appid_file(const char *root,const char *dir,const char *name){
 char rel[STEAMWORKS_PATH_MAX],full[STEAMWORKS_PATH_MAX];if(join(rel,sizeof(rel),dir,name)||join(full,sizeof(full),root,rel))return 0;struct stat st;int fd=open_regular(full,&st);if(fd<0)return 0;
 char b[32];ssize_t n=st.st_size<(off_t)sizeof(b)?read_full(fd,(unsigned char *)b,sizeof(b)-1):-1;close(fd);if(n<=0)return 0;b[n]=0;
 const char *p=b;while(*p==' '||*p=='\t')++p;uint64_t v=0;unsigned digits=0;while(*p>='0'&&*p<='9'&&digits<11){v=v*10+(uint64_t)(*p++-'0');++digits;}
 while(*p==' '||*p=='\t'||*p=='\r')++p;return digits&&digits<=10&&(!*p||*p=='\n')&&v&&v<=UINT32_MAX?(uint32_t)v:0;
}
static void add_candidate(SteamworksLocal *o,uint32_t appid,uint8_t source){
 if(!appid)return;for(unsigned i=0;i<o->appid_count;++i)if(o->appid[i]==appid)return;if(o->appid_count==STEAMWORKS_LOCAL_APPIDS)return;
 o->appid[o->appid_count]=appid;o->appid_source[o->appid_count++]=source;
}
/* the entry of dir (absolute) named like want in any case, exact first; 0 found, -1 errno */
typedef struct {const char *want;char exact[256],any[256];} Pick;
static int pick_visit(void *ctx,const char *name){Pick *p=ctx;if(!strcmp(name,p->want)){snprintf(p->exact,sizeof(p->exact),"%s",name);return 1;}if(!p->any[0]&&ieq(name,p->want))snprintf(p->any,sizeof(p->any),"%s",name);return 0;}
/* Exe= of a ColdClientLoader.ini (relative to the loader's folder, '\' or '/'): the install-relative start file with each
 * part matched in any case, inside root, a regular *.exe; "" otherwise. */
static void loader_exe(const char *root,const char *loader_dir,const char *exe,char *out,size_t cap){
 out[0]=0;char parts[2*STEAMWORKS_PATH_MAX];if(!exe[0]||exe[0]=='/'||exe[0]=='\\'||strchr(exe,':'))return;
 if(snprintf(parts,sizeof(parts),"%s%s%s",loader_dir,loader_dir[0]?"/":"",exe)>=(int)sizeof(parts))return;for(char *c=parts;*c;++c)if(*c=='\\')*c='/';
 /* lexical: ".", ".." (never above root) */
 char norm[STEAMWORKS_PATH_MAX];size_t o=0;norm[0]=0;
 for(char *c=parts;*c;){char *e=strchr(c,'/');size_t n=e?(size_t)(e-c):strlen(c);
  if(n==2&&c[0]=='.'&&c[1]=='.'){if(!o)return;while(o&&norm[o-1]!='/')--o;if(o)--o;norm[o]=0;}
  else if(n&&!(n==1&&c[0]=='.')){if(o+n+2>sizeof(norm))return;if(o)norm[o++]='/';memcpy(norm+o,c,n);o+=n;norm[o]=0;}
  c+=n+(e?1:0);}
 if(!o||o<4||!ieq(norm+o-4,".exe"))return;
 char dir[STEAMWORKS_PATH_MAX],rel[STEAMWORKS_PATH_MAX];if(copy_str_(dir,sizeof(dir),root))return;rel[0]=0;
 for(char *c=norm;*c;){char *e=strchr(c,'/');size_t n=e?(size_t)(e-c):strlen(c);if(n>=256||c[0]=='.')return;
  Pick p;memset(&p,0,sizeof(p));char want[256];memcpy(want,c,n);want[n]=0;p.want=want;if(list_dir(dir,pick_visit,&p)<0)return;const char *name=p.exact[0]?p.exact:p.any;if(!name[0])return;
  struct stat st;char next[STEAMWORKS_PATH_MAX];if(join(next,sizeof(next),dir,name)||lstat(next,&st)||(e?!S_ISDIR(st.st_mode):!S_ISREG(st.st_mode)))return;
  memcpy(dir,next,strlen(next)+1);char r2[STEAMWORKS_PATH_MAX];if(join(r2,sizeof(r2),rel,name))return;memcpy(rel,r2,strlen(r2)+1);c+=n+(e?1:0);}
 if(strlen(rel)<cap)memcpy(out,rel,strlen(rel)+1);
}
/* [SteamClient] Exe= and AppId= of <loader_dir>/ColdClientLoader.ini (any case of the file name). */
static void loader_read(const char *root,const char *loader_dir,SteamworksLocal *o,uint32_t *appid){
 *appid=0;char full[STEAMWORKS_PATH_MAX];Pick p;memset(&p,0,sizeof(p));p.want=LOADER_INI;if(join(full,sizeof(full),root,loader_dir)||list_dir(full,pick_visit,&p)<0)return;
 const char *name=p.exact[0]?p.exact:p.any;char path[STEAMWORKS_PATH_MAX];if(!name[0]||join(path,sizeof(path),full,name))return;
 struct stat st;int fd=open_regular(path,&st);if(fd<0)return;if(st.st_size>65536){close(fd);return;}char *b=memory_alloc((size_t)st.st_size+1);if(!b){close(fd);return;}
 ssize_t n=read_full(fd,(unsigned char *)b,(size_t)st.st_size);close(fd);if(n<0){memory_free(b);return;}b[n]=0;int section=0;char exe[STEAMWORKS_PATH_MAX];exe[0]=0;
 for(char *line=b;line&&*line;){char *nl=strchr(line,'\n');if(nl)*nl=0;char *e=line+strlen(line);while(e>line&&(e[-1]=='\r'||e[-1]==' '||e[-1]=='\t'))*--e=0;while(*line==' '||*line=='\t')++line;
  if(*line=='['){section=!strncmp(line,"[SteamClient]",13)||ieq(line,"[steamclient]");}
  else if(section&&*line!='#'&&*line!=';'){char *eq=strchr(line,'=');if(eq){*eq=0;char *k=line,*v=eq+1;char *ke=eq;while(ke>k&&(ke[-1]==' '||ke[-1]=='\t'))*--ke=0;while(*v==' '||*v=='\t')++v;
    size_t vn=strlen(v);if(vn>=2&&v[0]=='"'&&v[vn-1]=='"'){v[vn-1]=0;++v;}
    if(ieq(k,"Exe")&&strlen(v)<sizeof(exe))memcpy(exe,v,strlen(v)+1);
    else if(ieq(k,"AppId")){uint64_t x=0;unsigned d=0;const char *q=v;while(*q>='0'&&*q<='9'&&d<11){x=x*10+(uint64_t)(*q++-'0');++d;}if(!*q&&d&&d<=10&&x&&x<=UINT32_MAX)*appid=(uint32_t)x;}}}
  line=nl?nl+1:NULL;}
 memory_free(b);o->loader=1;loader_exe(root,loader_dir,exe,o->loader_exe,sizeof(o->loader_exe));
}
int steamworks_local_inspect(const char *root,const char *exe,int import_arch,uint32_t match_appid,SteamworksLocal *o){
 if(!o)return fail_errno(EINVAL);memset(o,0,sizeof(*o));if(!root||!*root||!exe||exe[0]=='/'||strstr(exe,"..")||(import_arch&&import_arch!=32&&import_arch!=64))return fail_errno(EINVAL);
 struct stat st;if(lstat(root,&st))return -1;if(!S_ISDIR(st.st_mode))return fail_errno(ENOTDIR);
 char (*paths)[STEAMWORKS_PATH_MAX]=memory_calloc(STEAMWORKS_FOUND_MAX,STEAMWORKS_PATH_MAX);Paths *p=memory_calloc(1,sizeof(*p));char *dirs=memory_calloc(3,STEAMWORKS_PATH_MAX);
 int rc=0;unsigned count=0;if(!paths||!p||!dirs){rc=fail_errno(ENOMEM);goto done;}
 if(steamworks_find(root,paths,STEAMWORKS_FOUND_MAX,&count)){rc=-1;goto done;}o->dlls=count;
 char *exe_dir=dirs,*dll_dir=dirs+STEAMWORKS_PATH_MAX;dir_of(exe,exe_dir,STEAMWORKS_PATH_MAX);
 DirLook look;uint32_t loader_appid=0;
 /* ColdClientLoader: in the start file's folder (the scan may have picked the loader) or the root. */
 if(look_dir(root,exe_dir,&look)){rc=-1;goto done;}
 if(look.loader)loader_read(root,exe_dir,o,&loader_appid);else{if(look.markers)o->markers=1;}
 int exe_api=look.api;
 if(exe_dir[0]){if(look_dir(root,"",&look)){rc=-1;goto done;}if(look.loader&&!o->loader)loader_read(root,"",o,&loader_appid);else if(look.markers&&!look.loader)o->markers=1;}
 for(unsigned i=0;i<count;++i){
  if(make_paths(p,root,paths[i],NULL)){rc=-1;goto done;}Print cur;if(print_file(p->dll,&cur)){rc=-1;goto done;}
  dir_of(paths[i],dll_dir,STEAMWORKS_PATH_MAX);if(!look_dir(root,dll_dir,&look)&&look.markers&&!look.loader)o->markers=1;
  if(cur.marker){Print orig;if(original_ok(p,NULL,&orig)||(absent(p->orig)&&added_ok(p->added)))++o->layered;else ++o->foreign;continue;}
  if(cur.arch!=p->arch)continue;   /* not the library its name promises: the layer leaves it alone too */
  int v=steamworks_valve_signed(p->dll);if(v<0){rc=-1;goto done;}if(v)++o->valve;else ++o->unsigned_dlls;
 }
 if(import_arch&&!exe_api)o->add=(uint8_t)import_arch;
 /* AppID candidates: the copy's own steam_appid.txt (start folder, root, beside Valve's library), the loader's, the cover match. */
 add_candidate(o,appid_file(root,exe_dir,"steam_appid.txt"),STEAMWORKS_APPID_FILE);add_candidate(o,appid_file(root,"","steam_appid.txt"),STEAMWORKS_APPID_FILE);
 for(unsigned i=0;i<count;++i){dir_of(paths[i],dll_dir,STEAMWORKS_PATH_MAX);add_candidate(o,appid_file(root,dll_dir,"steam_appid.txt"),STEAMWORKS_APPID_FILE);}
 add_candidate(o,loader_appid,STEAMWORKS_APPID_LOADER);add_candidate(o,match_appid,STEAMWORKS_APPID_MATCH);
 o->verdict=o->markers||o->foreign?STEAMWORKS_LOCAL_FOREIGN:o->unsigned_dlls?STEAMWORKS_LOCAL_UNSIGNED:!o->valve&&!o->layered&&!o->add?STEAMWORKS_LOCAL_NONE:
            !o->appid_count?STEAMWORKS_LOCAL_NO_APPID:STEAMWORKS_LOCAL_READY;
 diag_emit(DIAG_RUNTIME_STAGE,STAGE_LOCAL,o->verdict*10+(o->appid_count?o->appid_source[0]:0));
 done:{int e=errno;memory_free(paths);memory_free(p);memory_free(dirs);errno=e;}return rc;
}
int steamworks_apply_local(const char *root,const char *exe,const SteamworksLocal *local,const char *emulator_dir,const SteamworksIdentity *id,const SteamworksLicense *license,SteamworksResult *r){
 if(!r)return STEAMWORKS_E_ARGUMENT;memset(r,0,sizeof(*r));
 if(!license||license->confirmed!=1||!id||license->appid!=id->appid||license->steamid!=id->steamid||!license->appid||!license->steamid)return finish(r,STEAMWORKS_E_LICENSE,EPERM,NULL);
 if(!local||local->verdict!=STEAMWORKS_LOCAL_READY||!root||!*root||!exe||!*exe||exe[0]=='/'||strstr(exe,"..")||!emulator_dir||!*emulator_dir||!valid_identity(id))return finish(r,STEAMWORKS_E_ARGUMENT,EINVAL,NULL);
 unsigned added=0;
 if(local->add){
  /* The start file imports steam_api(64).dll and its folder has none: gbe's goes there, its note first. */
  char dir[STEAMWORKS_PATH_MAX],rel[STEAMWORKS_PATH_MAX];dir_of(exe,dir,sizeof(dir));DirLook look;
  if(look_dir(root,dir,&look))return finish(r,STEAMWORKS_E_READ,errno,NULL);
  if(!look.api){const char *name=local->add==64?"steam_api64.dll":"steam_api.dll";Paths *p=memory_calloc(1,sizeof(*p));if(!p)return finish(r,STEAMWORKS_E_LIMIT,ENOMEM,NULL);
   int status=0,err=0;Print emu;
   if(join(rel,sizeof(rel),dir,name)||make_paths(p,root,rel,emulator_dir)){status=STEAMWORKS_E_LIMIT;err=errno;}
   else if(print_file(p->emu,&emu)||emu.arch!=p->arch||!emu.marker){status=STEAMWORKS_E_EMULATOR;err=errno?errno:EINVAL;}
   else if(!absent(p->orig)){status=STEAMWORKS_E_UNSAFE;err=EEXIST;}
   else if(FAULT("add")||write_file(p->added,ADDED_NOTE,sizeof(ADDED_NOTE)-1)){status=STEAMWORKS_E_WRITE;err=errno;}
   else if(copy_file(p->emu,p->dll,&emu)){err=errno;(void)remove_file(p->dll);(void)remove_file(p->added);status=STEAMWORKS_E_WRITE;}
   else{added=1;diag_emit(DIAG_RUNTIME_STAGE,STAGE_ADDED,p->arch);}
   memory_free(p);if(status)return finish(r,status,err,rel);}
 }
 int rc=steamworks_apply(root,emulator_dir,id,license,r);r->added=added;return rc;
}
unsigned steamworks_message_key(int status){
 static const unsigned short M[STEAMWORKS_E_COUNT]={I18N_MOD_STEAMWORKS_OK,I18N_MOD_STEAMWORKS_ARGUMENT,I18N_MOD_STEAMWORKS_LICENSE,
  I18N_MOD_STEAMWORKS_EMULATOR,I18N_MOD_STEAMWORKS_READ,I18N_MOD_STEAMWORKS_BACKUP,
  I18N_MOD_STEAMWORKS_ORIGINAL,I18N_MOD_STEAMWORKS_WRITE,I18N_MOD_STEAMWORKS_SETTINGS,
  I18N_MOD_STEAMWORKS_LIMIT,I18N_MOD_STEAMWORKS_UNSAFE};
 return status>=0&&status<STEAMWORKS_E_COUNT?M[status]:I18N_MOD_STEAMWORKS_UNKNOWN;
}
const char *steamworks_message(int status){return i18n_text(steamworks_message_key(status));}
