/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(steam): Steam Cloud save sync (three-way merge with backups) | Synchronizacja zapisów Steam Cloud (scalanie trójstronne z kopiami)
 * Steam Cloud save sync. Message field numbers: SteamDatabase/Protobufs
 * steammessages_cloud.steamclient.proto (facts only). Sync design (three-way
 * merge, first-overwrite guard, backups of both sides, change-number abort,
 * root table for a prospero-win prefix) follows playden-ps5 cloud_sync /
 * cloud_mapping (GPL-3.0); this is an independent C implementation.
 * See docs/STEAM_CLOUD.md. */
#define MINIZ_NO_ARCHIVE_APIS
#define MINIZ_NO_DEFLATE_APIS
#define MINIZ_NO_ZLIB_APIS
#define MINIZ_NO_STDIO
#include "steam_cloud.h"
#include "steam_private.h"
#include "i18n.h"
#include "steam_native_internal.h"
#include "steamworks_layer.h"
#include "memory_budget.h"
#include "net_platform.h"
#include "diagnostics.h"
#include "../third_party/miniz/miniz_tinfl.h"
#include <mbedtls/sha1.h>
#include <mbedtls/sha256.h>
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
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
#define RPC_TIMEOUT_MS 20000u
#define NAME STEAM_CLOUD_NAME_MAX
#define PATH STEAM_CLOUD_PATH_MAX
#define MAX_TIME UINT64_C(253402300800)
#define TEMP_SUFFIX ".ps5steam-tmp"
#define USER_DIR "drive_c/users/prospero"
enum {BASE_GAME=0,BASE_PREFIX=1};
enum {ST_CHECK=1,ST_LISTED=2,ST_SCANNED=3,ST_PLANNED=4,ST_APPLY=5,ST_DOWNLOADED=6,ST_UPLOADED=7,ST_APPLIED=8,ST_INTENT=9,ST_REFUSED=10,ST_BLOCK=11,ST_FETCH_RETRY=12,ST_FOLDERS=13}; /* docs/STEAM_CLOUD.md */
#ifdef STEAM_CLOUD_TEST
/* Host fault injection: a step number makes that step fail (or _exit for "power loss"). */
int steam_cloud_test_fault(const char *step);
#define FAULT(step) steam_cloud_test_fault(step)
#else
#define FAULT(step) ((void)(step),0)
#endif
/* One HTTP upload block: attempts and the first pause (doubled per retry). The signed PUT/POST is
 * idempotent (same URL, same bytes from the same file window), so a lost reply is retried too.
 * Transient HTTP answers (408/425/429/5xx) and protocol errors: 3 attempts, 0.5 s and 1 s apart.
 * The network itself failing (DNS, connect/IO error, timeout - console 2026-10-25: three
 * cloud.failed 11/-4 within 2 s after a game session): 5 attempts, 1, 2, 4 and 8 s apart. Every
 * pause is cut short by a cancel. 4xx answers are final. */
#define BLOCK_ATTEMPTS 3u
#define NET_ATTEMPTS 5u
#ifdef STEAM_CLOUD_TEST
#define BLOCK_RETRY_MS 5u
#define NET_RETRY_MS 10u
#else
#define BLOCK_RETRY_MS 500u
#define NET_RETRY_MS 1000u
#endif

/* ================= small helpers ================= */
static void wipe(void *p,size_t n){volatile unsigned char *v=p;while(n--)*v++=0;}
static int fail_errno(int e){errno=e;return -1;}
static char lower(char c){return c>='A'&&c<='Z'?(char)(c-'A'+'a'):c;}
static int ieqn(const char *a,const char *b,size_t n){for(size_t i=0;i<n;++i)if(lower(a[i])!=lower(b[i]))return 0;return 1;}
static int ieq(const char *a,const char *b){size_t n=strlen(a);return n==strlen(b)&&ieqn(a,b,n);}
static int icmp(const char *a,const char *b){for(;;++a,++b){int x=(unsigned char)lower(*a),y=(unsigned char)lower(*b);if(x!=y||!x)return x-y;}}
static int join(char *out,size_t cap,const char *a,const char *b){int n=snprintf(out,cap,"%s%s%s",a,*a&&*b&&a[strlen(a)-1]!='/'?"/":"",b);return n<0||(size_t)n>=cap?fail_errno(ENAMETOOLONG):0;}
static char *dupn(const char *s,size_t n){char *p=memory_alloc(n+1);if(p){memcpy(p,s,n);p[n]=0;}return p;}
static char *sdup(const char *s){return dupn(s,strlen(s));}
static void free_str(char *s){if(s){wipe(s,strlen(s));memory_free(s);}}
static int cancelled(const SteamCloudIo *io){return io->cancelled&&atomic_load(io->cancelled);}
static void hex(const unsigned char *d,size_t n,char *out){static const char h[]="0123456789abcdef";for(size_t i=0;i<n;++i){out[2*i]=h[d[i]>>4];out[2*i+1]=h[d[i]&15];}out[2*n]=0;}
static int unhex(const char *s,unsigned char *out,size_t n){for(size_t i=0;i<2*n;++i){char c=s[i];int v=c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1;if(v<0)return -1;if(i&1)out[i/2]|=(unsigned char)v;else out[i/2]=(unsigned char)(v<<4);}return s[2*n]&&s[2*n]!='\t'?-1:0;}
static uint32_t crc32_update(uint32_t c,const unsigned char *p,size_t n){static uint32_t table[256];static int ready;if(!ready){for(unsigned i=0;i<256;++i){uint32_t v=i;for(unsigned j=0;j<8;++j)v=(v>>1)^((v&1)?0xedb88320u:0);table[i]=v;}ready=1;}c=~c;for(size_t i=0;i<n;++i)c=(c>>8)^table[(c^p[i])&255];return ~c;}

/* ---- names and paths ---- */
/* Relative '/'-path made of plain components (empty allowed): no '.', '..', empty or
 * trailing dot/space parts, no characters Windows/exFAT or placeholders would mangle. */
static int safe_path(const char *s){
 if(!*s)return 1;if(*s=='/')return 0;const char *part=s;
 for(const char *p=s;;++p){unsigned char c=(unsigned char)*p;if(c=='/'||!c){size_t n=(size_t)(p-part);if(!n||(n==1&&part[0]=='.')||(n==2&&part[0]=='.'&&part[1]=='.')||part[n-1]==' '||part[n-1]=='.')return 0;if(!c)return 1;part=p+1;continue;}
  if(c<0x20||c==0x7f||strchr("%{}*?<>|:\\\"",c))return 0;}
}
static int normalize(const char *in,char *out,size_t cap){
 size_t n=strlen(in);if(!n||n>=NAME||cap<2)return -1;char t[NAME];for(size_t i=0;i<=n;++i)t[i]=in[i]=='\\'?'/':in[i];
 if(t[0]!='%'){if(!safe_path(t)||n>=cap)return -1;memcpy(out,t,n+1);return 0;}
 char *end=strchr(t+1,'%');if(!end||end==t+1)return -1;for(char *p=t+1;p<end;++p)if(!((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z')||(*p>='0'&&*p<='9')||*p=='_'))return -1;
 *end=0;const char *token=t+1,*rest=end+1;if(*rest=='/')++rest;if(!safe_path(rest))return -1;
 if(ieq(token,"SteamUserData")||ieq(token,"SteamUserBaseStorage")){size_t r=strlen(rest);if(!r||r>=cap)return -1;memcpy(out,rest,r+1);return 0;}
 if(ieq(token,"SteamCloudDocuments"))token="WinMyDocuments";else if(ieq(token,"WindowsHome")||ieq(token,"ROOT_MOD"))token="Root";
 int w=snprintf(out,cap,"%%%s%%%s%s",token,*rest?"/":"",rest);return w<0||(size_t)w>=cap?-1:0;
}
int steam_cloud_normalize(const char *name,char *out,size_t cap){return name&&out?normalize(name,out,cap):-1;}
int steam_cloud_glob(const char *p,const char *t){
 if(!p||!t)return 0;const char *star=NULL,*mark=NULL;
 while(*t){if(*p&&*p!='*'&&(*p=='?'||lower(*p)==lower(*t))){++p;++t;}else if(*p=='*'){star=p++;mark=t;}else if(star){p=star+1;t=++mark;}else return 0;}
 while(*p=='*')++p;return !*p;
}
static void lower_str(char *s){for(;*s;++s)*s=lower(*s);}

/* ================= filesystem ================= */
static int open_regular(const char *path,struct stat *st){
 int fd=open(path,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);if(fd<0)return errno==EMLINK?fail_errno(ELOOP):-1;
 if(fstat(fd,st)){int e=errno;close(fd);errno=e;return -1;}if(!S_ISREG(st->st_mode)){close(fd);return fail_errno(EFTYPE);}return fd;
}
static ssize_t read_full(int fd,unsigned char *b,size_t n){size_t d=0;while(d<n){ssize_t r=read(fd,b+d,n-d);if(r<0&&errno==EINTR)continue;if(r<0)return -1;if(!r)break;d+=(size_t)r;}return (ssize_t)d;}
static int write_full(int fd,const unsigned char *b,size_t n){while(n){ssize_t w=write(fd,b,n);if(w<0&&errno==EINTR)continue;if(w<=0)return w<0?-1:fail_errno(EIO);b+=w;n-=(size_t)w;}return 0;}
static void sync_parent(const char *file){char d[PATH];size_t n=strlen(file);if(n>=sizeof(d))return;memcpy(d,file,n+1);char *s=strrchr(d,'/');if(!s)return;if(s==d)s[1]=0;else *s=0;int fd=open(d,O_RDONLY|O_CLOEXEC);if(fd>=0){(void)fsync(fd);close(fd);}}
static int is_dir(const char *p){struct stat st;return p&&*p&&!lstat(p,&st)&&S_ISDIR(st.st_mode);}
/* Creates root/rel folder by folder; an existing link or file on the way is refused. */
static int make_dirs(const char *root,const char *rel,mode_t mode){
 char path[PATH];if(join(path,sizeof(path),root,""))return -1;size_t at=strlen(path);const char *p=rel;
 while(*p){const char *e=strchr(p,'/');size_t n=e?(size_t)(e-p):strlen(p);if(at+n+2>=sizeof(path))return fail_errno(ENAMETOOLONG);if(at&&path[at-1]!='/')path[at++]='/';memcpy(path+at,p,n);at+=n;path[at]=0;
  struct stat st;if(lstat(path,&st)){if(errno!=ENOENT||(mkdir(path,mode)&&errno!=EEXIST))return -1;if(lstat(path,&st))return -1;}if(!S_ISDIR(st.st_mode))return fail_errno(ENOTDIR);p+=n+(e?1:0);}
 return 0;
}
static int parent_dirs(const char *root,const char *rel,mode_t mode){const char *s=strrchr(rel,'/');if(!s)return 0;char d[PATH];size_t n=(size_t)(s-rel);if(n>=sizeof(d))return fail_errno(ENAMETOOLONG);memcpy(d,rel,n);d[n]=0;return make_dirs(root,d,mode);}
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
/* Windows folders ignore case: a new save goes into an existing folder spelled differently (one ETS2 profile
 * folder, not two that the game sees as one). rel's folder names take the spelling on disk, in place (same length). */
typedef struct {const char *want;size_t n;char *out;const char *parent;} Fold;
static int fold_visit(void *ctx,const char *name){Fold *f=ctx;char p[PATH];if(strlen(name)!=f->n||!ieqn(name,f->want,f->n)||join(p,sizeof(p),f->parent,name)||!is_dir(p))return 0;memcpy(f->out,name,f->n);return 1;}
static void fold_dirs(const char *root,char *rel){
 char dir[PATH],sub[PATH],name[256];if(join(dir,sizeof(dir),root,""))return;
 for(char *c=rel,*e;(e=strchr(c,'/'));c=e+1){size_t n=(size_t)(e-c);if(!n||n>=sizeof(name))return;memcpy(name,c,n);name[n]=0;
  if(join(sub,sizeof(sub),dir,name))return;
  if(!is_dir(sub)){Fold f={name,n,c,dir};if(list_dir(dir,fold_visit,&f)!=1)return;memcpy(name,c,n);if(join(sub,sizeof(sub),dir,name))return;}
  memcpy(dir,sub,strlen(sub)+1);}
}
/* Size, SHA-1 and mtime of a regular file (no links). 0 ok, 1 absent, -1 error (errno). */
static int hash_file(const char *path,uint64_t limit,uint64_t *size,unsigned char sha[20],uint64_t *mtime){
 struct stat st;int fd=open_regular(path,&st);if(fd<0)return errno==ENOENT||errno==ENOTDIR?1:-1;if((uint64_t)st.st_size>limit){close(fd);return fail_errno(EFBIG);}
 unsigned char *b=memory_alloc(BLOCK);if(!b){close(fd);return fail_errno(ENOMEM);}mbedtls_sha1_context c;mbedtls_sha1_init(&c);int rc=mbedtls_sha1_starts(&c)?fail_errno(EIO):0;uint64_t total=0;
 while(!rc){ssize_t r=read_full(fd,b,BLOCK);if(r<0){rc=-1;break;}if(!r)break;total+=(uint64_t)r;if(total>limit){rc=fail_errno(EFBIG);break;}if(mbedtls_sha1_update(&c,b,(size_t)r))rc=fail_errno(EIO);}
 if(!rc&&mbedtls_sha1_finish(&c,sha))rc=fail_errno(EIO);if(!rc&&total!=(uint64_t)st.st_size)rc=fail_errno(EIO);
 mbedtls_sha1_free(&c);{int e=errno;wipe(b,BLOCK);memory_free(b);close(fd);errno=e;}if(rc)return -1;*size=total;if(mtime)*mtime=st.st_mtime>0?(uint64_t)st.st_mtime:0;return 0;
}
static int temp_for(const char *path,char *out,size_t cap){const char *b=strrchr(path,'/');b=b?b+1:path;int n=snprintf(out,cap,"%.*s.%s" TEMP_SUFFIX,(int)(b-path),path,b);return n<0||(size_t)n>=cap?fail_errno(ENAMETOOLONG):0;}
/* Copies src over dst atomically (temp in dst's folder, fsync, rename, fsync folder).
 * Optional checks: exact size and SHA-1 of what was written; mtime set when non-zero.
 * what ("save-write"/"backup-write") names the test fault points. */
static int install_file(const char *src,const char *dst,const unsigned char *sha,uint64_t size,uint64_t mtime,mode_t mode,const char *what){
 struct stat st;if(!lstat(dst,&st)&&!S_ISREG(st.st_mode))return fail_errno(EEXIST);char tmp[PATH];if(temp_for(dst,tmp,sizeof(tmp)))return -1;
 int in=open_regular(src,&st);if(in<0)return -1;(void)unlink(tmp);int out=open(tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,mode);if(out<0){int e=errno;close(in);errno=e;return -1;}
 unsigned char *b=memory_alloc(BLOCK);mbedtls_sha1_context c;mbedtls_sha1_init(&c);int rc=!b||mbedtls_sha1_starts(&c)?fail_errno(ENOMEM):0;uint64_t total=0;
 while(!rc){ssize_t r=read_full(in,b,BLOCK);if(r<0){rc=-1;break;}if(!r)break;total+=(uint64_t)r;if(mbedtls_sha1_update(&c,b,(size_t)r)||write_full(out,b,(size_t)r))rc=-1;}
 unsigned char got[20];if(!rc&&mbedtls_sha1_finish(&c,got))rc=fail_errno(EIO);mbedtls_sha1_free(&c);
 if(!rc&&sha&&(total!=size||memcmp(got,sha,20)))rc=fail_errno(EIO);if(!rc&&FAULT(what))rc=fail_errno(EIO);
 if(!rc&&fsync(out))rc=-1;if(!rc&&mtime){struct timeval tv[2]={{(time_t)mtime,0},{(time_t)mtime,0}};(void)futimes(out,tv);}
 {int e=errno;if(close(out)&&!rc){rc=-1;e=errno;}close(in);if(b){wipe(b,BLOCK);memory_free(b);}errno=e;}
 if(!rc&&FAULT(what[0]=='s'?"save-rename":"backup-rename"))rc=fail_errno(EIO);if(!rc&&rename(tmp,dst))rc=-1;if(rc){int e=errno;(void)unlink(tmp);errno=e;return -1;}sync_parent(dst);return 0;
}
static int write_atomic(const char *path,const void *data,size_t size,mode_t mode){
 struct stat st;if(!lstat(path,&st)&&!S_ISREG(st.st_mode))return fail_errno(EEXIST);char tmp[PATH];if(temp_for(path,tmp,sizeof(tmp)))return -1;(void)unlink(tmp);
 int fd=open(tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,mode);if(fd<0)return -1;int rc=write_full(fd,data,size);if(!rc&&fsync(fd))rc=-1;{int e=errno;if(close(fd)&&!rc){rc=-1;e=errno;}errno=e;}
 if(!rc&&rename(tmp,path))rc=-1;if(rc){int e=errno;(void)unlink(tmp);errno=e;return -1;}sync_parent(path);return 0;
}
/* Removes a tree we created (backups, work). Links are unlinked, never followed. */
typedef struct {char path[PATH];unsigned depth;} Tree;
static int tree_visit(void *ctx,const char *name){
 Tree *t=ctx;size_t keep=strlen(t->path);if(join(t->path,sizeof(t->path),t->path,name)){t->path[keep]=0;return -1;}
 struct stat st;int rc=0;if(!lstat(t->path,&st)){if(S_ISDIR(st.st_mode)){if(t->depth>=64)rc=fail_errno(ELOOP);else{++t->depth;rc=list_dir(t->path,tree_visit,t);--t->depth;if(!rc&&rmdir(t->path))rc=-1;}}else if(unlink(t->path))rc=-1;}
 t->path[keep]=0;return rc;
}
static int remove_tree(const char *path){struct stat st;if(lstat(path,&st))return errno==ENOENT?0:-1;if(!S_ISDIR(st.st_mode))return unlink(path);Tree *t=memory_calloc(1,sizeof(*t));if(!t)return fail_errno(ENOMEM);
 if(join(t->path,sizeof(t->path),path,"")){memory_free(t);return -1;}int rc=list_dir(t->path,tree_visit,t);if(!rc&&rmdir(path))rc=-1;{int e=errno;memory_free(t);errno=e;}return rc;}

/* ---- buffered line reader (bounded lines) ---- */
typedef struct {int fd;unsigned char *buf;size_t at,n;int eof;} Lines;
static int lines_open(Lines *l,const char *path){memset(l,0,sizeof(*l));struct stat st;l->fd=open_regular(path,&st);if(l->fd<0)return errno==ENOENT?1:-1;l->buf=memory_alloc(BLOCK);if(!l->buf){close(l->fd);return fail_errno(ENOMEM);}return 0;}
static void lines_close(Lines *l){if(l->buf){wipe(l->buf,BLOCK);memory_free(l->buf);}if(l->fd>=0)close(l->fd);memset(l,0,sizeof(*l));l->fd=-1;}
/* 1 line in out (without CR/LF), 0 end, -1 error or line longer than cap. */
static int lines_next(Lines *l,char *out,size_t cap){
 size_t o=0;for(;;){if(l->at==l->n){if(l->eof)return o?1:0;ssize_t r=read_full(l->fd,l->buf,BLOCK);if(r<0)return -1;l->at=0;l->n=(size_t)r;if(!r){l->eof=1;if(!o)return 0;out[o]=0;return 1;}}
  unsigned char c=l->buf[l->at++];if(c=='\n'){if(o&&out[o-1]=='\r')--o;out[o]=0;return 1;}if(!c||o+1>=cap)return fail_errno(E2BIG);out[o++]=(char)c;}
}

static int lines_skip(Lines *l){for(;;){if(l->at==l->n){if(l->eof)return 0;ssize_t r=read_full(l->fd,l->buf,BLOCK);if(r<0)return -1;l->at=0;l->n=(size_t)r;if(!r){l->eof=1;return 0;}}if(l->buf[l->at++]=='\n')return 0;}}

/* ================= mapping (ufs rules -> folders) ================= */
typedef struct {int base,recursive;char dir[PATH],pattern[128],upload[NAME],norm[NAME];} Rule;
typedef struct {Rule rule[STEAM_APPINFO_CLOUD+1];unsigned count,unsupported;} Mapping;
typedef struct {char documents[PATH],roaming[PATH],local[PATH],locallow[PATH],saved[PATH];} Shell;
/* Wine user shell folders from <prefix>/user.reg; table fallback when absent. */
static int shell_value(const char *raw,char *out,size_t cap){
 char v[PATH];size_t o=0;const char *p=raw;if(!strncmp(p,"str(2):",7))p+=7;if(*p!='"')return -1;++p;
 for(;*p&&*p!='"';++p){char c=*p;if(c=='\\'){if(p[1]!='\\')return -1;++p;c='/';}if(o+1>=sizeof(v))return -1;v[o++]=c;}if(*p!='"'||p[1])return -1;v[o]=0;
 const char *rest;char head[PATH];
 if(!strncmp(v,"%USERPROFILE%",13)){rest=v+13;snprintf(head,sizeof(head),"%s",USER_DIR);}else if((v[0]=='C'||v[0]=='c')&&v[1]==':'){rest=v+2;snprintf(head,sizeof(head),"drive_c");}else return -1;
 while(*rest=='/')++rest;if(!*rest||!safe_path(rest))return -1;return join(out,cap,head,rest);
}
static void shell_folders(const char *prefix,Shell *s){
 snprintf(s->documents,PATH,USER_DIR "/Documents");snprintf(s->roaming,PATH,USER_DIR "/AppData/Roaming");snprintf(s->local,PATH,USER_DIR "/AppData/Local");
 snprintf(s->locallow,PATH,USER_DIR "/AppData/LocalLow");snprintf(s->saved,PATH,USER_DIR "/Saved Games");
 char path[PATH];if(join(path,sizeof(path),prefix,"user.reg"))return;Lines l;if(lines_open(&l,path))return;char *line=memory_alloc(4096);if(!line){lines_close(&l);return;}int in=0,rc;
 static const char *const SECTION="[Software\\\\Microsoft\\\\Windows\\\\CurrentVersion\\\\Explorer\\\\User Shell Folders]";
 while((rc=lines_next(&l,line,4096))!=0){if(rc<0){if(errno!=E2BIG||lines_skip(&l))break;continue;} /* over-long line: not one we read */
  if(line[0]=='['){in=!strncmp(line,SECTION,strlen(SECTION));continue;}if(!in||line[0]!='"')continue;
  char *eq=strstr(line,"\"=");if(!eq)continue;*eq=0;const char *key=line+1,*value=eq+2;char *target=NULL;
  if(!strcmp(key,"Personal"))target=s->documents;else if(!strcmp(key,"AppData"))target=s->roaming;else if(!strcmp(key,"Local AppData"))target=s->local;
  else if(ieq(key,"{4C5C32FF-BB9D-43b0-B5B4-2D72E54EAAA4}"))target=s->saved;else if(ieq(key,"{A520A1A4-1780-4FF6-BD18-167343C5AF16}"))target=s->locallow;
  char out[PATH];if(target&&!shell_value(value,out,sizeof(out)))memcpy(target,out,strlen(out)+1);}
 memory_free(line);lines_close(&l);
}
static int expand_path(const char *in,uint64_t steamid,char *out,size_t cap){
 size_t o=0;for(const char *p=in;*p;){const char *rep=NULL;char num[24];size_t skip=1;
  if(!strncmp(p,"{64BitSteamID}",14)){snprintf(num,sizeof(num),"%llu",(unsigned long long)steamid);rep=num;skip=14;}
  else if(!strncmp(p,"{Steam3AccountID}",17)){snprintf(num,sizeof(num),"%llu",(unsigned long long)(steamid&0xffffffffu));rep=num;skip=17;}
  if(rep){size_t n=strlen(rep);if(o+n>=cap)return -1;memcpy(out+o,rep,n);o+=n;}else{if(o+1>=cap)return -1;out[o++]=*p=='\\'?'/':*p;}p+=skip;}
 out[o]=0;while(o&&out[o-1]=='/')out[--o]=0;return out[0]=='/'||!safe_path(out)?-1:0;
}
static int valid_pattern(const char *p){if(!*p||!strcmp(p,".")||!strcmp(p,".."))return 0;for(;*p;++p)if((unsigned char)*p<0x20||strchr("/\\:[]{}\"<>|",*p))return 0;return 1;}
static int add_rule(Mapping *m,const Rule *r){for(unsigned i=0;i<m->count;++i){const Rule *o=&m->rule[i];if(o->base==r->base&&o->recursive==r->recursive&&ieq(o->dir,r->dir)&&ieq(o->pattern,r->pattern)&&ieq(o->norm,r->norm))return 0;}if(m->count>=sizeof(m->rule)/sizeof(m->rule[0]))return -1;m->rule[m->count++]=*r;return 0;}
static int build_mapping(const SteamAppInstallInfo *info,uint32_t appid,uint64_t steamid,const char *prefix,Mapping *m){
 memset(m,0,sizeof(*m));Shell sh;shell_folders(prefix,&sh);char remote[PATH];
 if(snprintf(remote,sizeof(remote),STEAMWORKS_USERDATA_PREFIX "/%llu/%llu/remote",(unsigned long long)(steamid&0xffffffffu),(unsigned long long)appid)>=(int)sizeof(remote))return -1;
 Rule *r=memory_calloc(1,sizeof(*r));if(!r)return fail_errno(ENOMEM);
 /* ISteamRemoteStorage ("bare" names) lives where gbe keeps it (steamworks_layer). */
 if(info->cloud_quota||info->cloud_max_files||info->cloud_count){r->base=BASE_PREFIX;r->recursive=1;memcpy(r->dir,remote,strlen(remote)+1);strcpy(r->pattern,"*");if(add_rule(m,r)){memory_free(r);return -1;}}
 /* Canonical root spellings as Steam names Cloud files (aliases fold into them). */
 static const struct {const char *root,*canonical;int which;} ROOTS[]={{"gameinstall","GameInstall",0},{"WinMyDocuments","WinMyDocuments",1},{"SteamCloudDocuments","WinMyDocuments",1},
  {"WinAppDataLocal","WinAppDataLocal",2},{"WinAppDataLocalLow","WinAppDataLocalLow",3},{"WinAppDataRoaming","WinAppDataRoaming",4},{"WinSavedGames","WinSavedGames",5},
  {"WinProgramData","WinProgramData",6},{"Root","Root",7},{"WindowsHome","Root",7},{"ROOT_MOD","Root",7},{"SteamUserData","",8},{"SteamUserBaseStorage","",8}};
 for(uint32_t i=0;i<info->cloud_count&&i<STEAM_APPINFO_CLOUD;++i){const SteamCloudRule *c=&info->cloud[i];if(c->os_other&&!c->os_windows)continue; /* another platform's location */
  memset(r,0,sizeof(*r));int which=-1;const char *canonical="";for(size_t k=0;k<sizeof(ROOTS)/sizeof(ROOTS[0]);++k)if(ieq(c->root,ROOTS[k].root)){which=ROOTS[k].which;canonical=ROOTS[k].canonical;}
  char path[PATH],pattern[sizeof(c->pattern)];size_t pl=strnlen(c->pattern,sizeof(c->pattern));
  if(which<0||strnlen(c->path,sizeof(c->path))==sizeof(c->path)||pl==sizeof(c->pattern)||expand_path(c->path,steamid,path,sizeof(path))){++m->unsupported;continue;}
  memcpy(pattern,c->pattern,pl+1);if(!valid_pattern(pattern)||c->recursive>1){++m->unsupported;continue;}
  const char *base=which==0?"":which==1?sh.documents:which==2?sh.local:which==3?sh.locallow:which==4?sh.roaming:which==5?sh.saved:which==6?"drive_c/ProgramData":which==7?USER_DIR:remote;
  r->base=which==0?BASE_GAME:BASE_PREFIX;r->recursive=c->recursive;memcpy(r->pattern,pattern,pl+1);
  int bad=join(r->dir,sizeof(r->dir),base,path)||!safe_path(r->dir);
  if(!bad){int n=which==8?snprintf(r->upload,sizeof(r->upload),"%s",path):snprintf(r->upload,sizeof(r->upload),"%%%s%%%s",canonical,path);bad=n<0||(size_t)n>=sizeof(r->upload);}
  if(!bad)bad=*r->upload?normalize(r->upload,r->norm,sizeof(r->norm)):(r->norm[0]=0);
  if(bad){++m->unsupported;continue;}if(add_rule(m,r)){memory_free(r);return -1;}
 }
 memory_free(r);return 0;
}
/* Paths in the game folder that belong to this app (".ps5steam" kept after item 67), never to the game's saves:
 * the install metadata (install record, journals, manifests: INSTALL_META)
 * and the Steamworks layer's steam_settings/ (account name and SteamID). */
static int reserved_cloud_path(int base,const char *rel){
 static const char *const roots[]={"drive_c/ps5pcgl",USER_DIR "/AppData/Local/Steam","drive_c/Program Files (x86)/Steam/steamapps"};
 static const char *const tables[]={".pw-symlinks",".pw-symlinks.new",".pw-symlinks.ps5steam-tmp"};
 static const char *const game_files[]={"steam_settings","steam_appid.txt",".ps5pcgl-online-appid",".ps5pcgl-workshop"};
 if(base==BASE_PREFIX)for(unsigned i=0;i<sizeof(roots)/sizeof(roots[0]);++i){
  size_t n=strlen(roots[i]);if(strlen(rel)>=n&&ieqn(rel,roots[i],n)&&(!rel[n]||rel[n]=='/'))return 1;}
 for(const char *part=rel;*part;){const char *end=strchr(part,'/');size_t n=end?(size_t)(end-part):strlen(part);
  /* A Wine table is metadata, including in a wildcard GameInstall rule. */
  for(unsigned i=0;i<sizeof(tables)/sizeof(tables[0]);++i)
   if(n==strlen(tables[i])&&ieqn(part,tables[i],n))return 1;
  if(steam_private_component(part,n))return 1;
  if(base==BASE_GAME){
   if(part==rel&&n==9&&ieqn(part,".ps5steam",9))return 1;
   for(unsigned i=0;i<sizeof(game_files)/sizeof(game_files[0]);++i)
    if(n==strlen(game_files[i])&&ieqn(part,game_files[i],n))return 1;
  }
  if(!end)break;part=end+1;}
 return 0;
}
/* Remote (normalised) name -> local slot. 1 found, 0 no rule, -1 ambiguous. */
static int local_for(const Mapping *m,const char *norm,int *base,char *rel,size_t cap){
 long best=-1;int ambiguous=0;char cand[PATH];
 for(unsigned i=0;i<m->count;++i){const Rule *r=&m->rule[i];size_t pl=strlen(r->norm);const char *suf;
  if(!pl){if(norm[0]=='%')continue;suf=norm;}else{if(strlen(norm)<=pl+1||!ieqn(norm,r->norm,pl)||norm[pl]!='/')continue;suf=norm+pl+1;}
  if(!*suf||(!r->recursive&&strchr(suf,'/')))continue;const char *last=strrchr(suf,'/');if(!steam_cloud_glob(r->pattern,last?last+1:suf))continue;
  if(join(cand,sizeof(cand),r->dir,suf)||strlen(cand)>=cap||!safe_path(cand))continue;
  if(reserved_cloud_path(r->base,cand))continue;
  if((long)pl>best){best=(long)pl;*base=r->base;memcpy(rel,cand,strlen(cand)+1);ambiguous=0;}else if((long)pl==best&&(*base!=r->base||!ieq(rel,cand)))ambiguous=1;}
 return best<0?0:ambiguous?-1:1;
}
/* Local slot -> the one remote name that maps back to it. 1 ok, 0 none/ambiguous. */
static int remote_for(const Mapping *m,int base,const char *rel,char *name,size_t cap){
 int count=0;char cand[NAME],norm[NAME],first[NAME],back[PATH];
 for(unsigned i=0;i<m->count;++i){const Rule *r=&m->rule[i];if(r->base!=base)continue;size_t dl=strlen(r->dir);const char *suf;
  if(dl){if(strlen(rel)<=dl+1||!ieqn(rel,r->dir,dl)||rel[dl]!='/')continue;suf=rel+dl+1;}else suf=rel;
  if(!*suf||(!r->recursive&&strchr(suf,'/')))continue;const char *last=strrchr(suf,'/');if(!steam_cloud_glob(r->pattern,last?last+1:suf))continue;
  size_t ul=strlen(r->upload);const char *sep=!ul||r->upload[ul-1]=='/'||r->upload[ul-1]=='%'?"":"/";int n=snprintf(cand,sizeof(cand),"%s%s%s",r->upload,sep,suf);if(n<0||(size_t)n>=sizeof(cand)||(size_t)n>=cap)continue;
  int b=-1;if(normalize(cand,norm,sizeof(norm))||local_for(m,norm,&b,back,sizeof(back))!=1||b!=base||!ieq(back,rel))continue;
  if(!count){memcpy(name,cand,(size_t)n+1);memcpy(first,norm,strlen(norm)+1);count=1;}else if(!ieq(first,norm))count=2;}
 return count==1;
}

/* ================= plan model ================= */
typedef struct {char *name,*key,*rel;int base,action;uint8_t lp,cp,bp,reupload;uint64_t lsize,csize,bsize,ltime,ctime;unsigned char lsha[20],csha[20],bsha[20];} Item;
struct SteamCloudPlan {
 uint32_t appid;uint64_t steamid;char account[65];uint64_t change;int status;
 uint8_t first_overwrite,needs_account,trusted,uploaded,resolution,confirmed,applied;
 Item *items;size_t count,cap;uint32_t unmapped;Mapping map;char game_root[PATH],prefix_root[PATH],state_root[PATH];
};
static void item_free(Item *it){free_str(it->name);free_str(it->key);free_str(it->rel);memset(it,0,sizeof(*it));}
void steam_cloud_plan_free(SteamCloudPlan *p){if(!p)return;for(size_t i=0;i<p->count;++i)item_free(&p->items[i]);if(p->items)memory_free(p->items);wipe(p,sizeof(*p));memory_free(p);}
static Item *item_add(SteamCloudPlan *p){if(p->count==p->cap){size_t c=p->cap?p->cap*2:64;if(c>STEAM_CLOUD_MAX_LOCAL_FILES+STEAM_CLOUD_MAX_REMOTE_FILES)c=STEAM_CLOUD_MAX_LOCAL_FILES+STEAM_CLOUD_MAX_REMOTE_FILES;if(c<=p->cap)return NULL;Item *n=memory_realloc(p->items,c*sizeof(*n));if(!n)return NULL;p->items=n;p->cap=c;}Item *it=&p->items[p->count++];memset(it,0,sizeof(*it));return it;}
static int cmp_item(const void *a,const void *b){return strcmp(((const Item *)a)->key,((const Item *)b)->key);}
static Item *find_item(SteamCloudPlan *p,size_t n,const char *key){size_t lo=0,hi=n;while(lo<hi){size_t mid=(lo+hi)/2;int c=strcmp(p->items[mid].key,key);if(!c)return &p->items[mid];if(c<0)lo=mid+1;else hi=mid;}return NULL;}
static int same(uint8_t ap,uint64_t as,const unsigned char *ah,uint8_t bp,uint64_t bs,const unsigned char *bh){return ap&&bp&&as==bs&&!memcmp(ah,bh,20);}
static int make_key(const char *name,char *key,size_t cap){if(normalize(name,key,cap))return -1;lower_str(key);return 0;}
static void account_key(uint64_t steamid,char out[65]){char in[40];int n=snprintf(in,sizeof(in),"steam:%llu",(unsigned long long)steamid);unsigned char d[32];if(n<0||mbedtls_sha256((const unsigned char *)in,(size_t)n,d,0))memset(d,0,sizeof(d));hex(d,32,out);wipe(in,sizeof(in));}
/* A linked save is normal. Exclude aliases of actual credential files, even
 * under an innocent-looking save name. state_root is <private>/cloud/<app>. */
static int private_alias(const SteamCloudPlan *p,const struct stat *st){
 if(!S_ISREG(st->st_mode)||st->st_nlink<=1)return 0;
 static const char *const files[]={"drive_c/ps5pcgl/online-session.txt","drive_c/ps5pcgl/online-session.next.txt",
  "drive_c/ps5pcgl/online-launch.txt","drive_c/ps5pcgl/steam-host.ready.say","drive_c/ps5pcgl/steam-host.ready.ask",
  USER_DIR "/AppData/Local/Steam/local.vdf","../../steam-online/online.account",
  "../../steam-online/client/config/loginusers.vdf","../../steam-online/client/config/config.vdf"};
 for(unsigned i=0;i<sizeof(files)/sizeof(files[0]);++i){
  char path[PATH];struct stat other;
  if(!join(path,sizeof(path),files[i][0]=='.'?p->state_root:p->prefix_root,files[i])&&!lstat(path,&other)&&
     st->st_dev==other.st_dev&&st->st_ino==other.st_ino)return 1;
 }
 return 0;
}
static int base_path(const SteamCloudPlan *p,int base,const char *rel,char *out,size_t cap){
 struct stat st;
 if(join(out,cap,base==BASE_GAME?p->game_root:p->prefix_root,rel))return -1;
 return !lstat(out,&st)&&private_alias(p,&st)?fail_errno(EACCES):0;
}

/* ================= protobuf messages ================= */
typedef struct {unsigned char *data;size_t size;} Msg;
/* closing: the call that ends something already started (honest upload commit) is sent even after a cancel. */
static int rpc_call(const SteamCloudIo *io,const char *method,const SteamWriter *w,SteamSlice *reply,int *failure,int *eresult,int closing){
 if(!closing&&cancelled(io)){*failure=STEAM_CLOUD_E_CANCELLED;return STEAM_IO_CANCELLED;}if(w->error){*failure=STEAM_CLOUD_E_TOO_LARGE;return STEAM_IO_LIMIT;}
 int er=2;*reply=(SteamSlice){0};int rc=FAULT(method)?STEAM_IO_ERROR:io->rpc.call(io->rpc.ctx,method,(SteamSlice){w->data,w->size},reply,&er);
 if(rc){*failure=rc==STEAM_IO_CANCELLED?STEAM_CLOUD_E_CANCELLED:STEAM_CLOUD_E_TRANSPORT;return rc;}
 if(er!=1){*failure=STEAM_CLOUD_E_REFUSED;if(eresult)*eresult=er;return STEAM_IO_PROTOCOL;}
 if(!sr_valid(*reply)){*failure=STEAM_CLOUD_E_PROTOCOL;return STEAM_IO_PROTOCOL;}return 0;
}
static int rpc(const SteamCloudIo *io,const char *method,const SteamWriter *w,SteamSlice *reply,int *failure,int *eresult){return rpc_call(io,method,w,reply,failure,eresult,0);}
static void rpc_forget(const SteamCloudIo *io){if(io->rpc.forget)io->rpc.forget(io->rpc.ctx);}
typedef struct {char *name;unsigned char sha[20];uint64_t time,size;int state,reupload;} Remote;
typedef struct {uint64_t change;Remote *files;size_t count;} RemoteList;
static void list_free(RemoteList *l){for(size_t i=0;i<l->count;++i)free_str(l->files[i].name);memory_free(l->files);memset(l,0,sizeof(*l));}
static int varint(const SteamReader *r,uint64_t *v){if(r->wire!=0)return -1;*v=r->number;return 0;}
static int parse_list(SteamSlice reply,RemoteList *out){
 memset(out,0,sizeof(*out));SteamReader r;sr_init(&r,reply);int has_change=0;uint64_t v;size_t files=0,prefixes=0;
 while(sr_next(&r)>0){if(r.field==1){if(varint(&r,&out->change))return -1;has_change=1;}else if(r.field==3){if(varint(&r,&v)||v)return -1;}else if(r.field==2){if(r.wire!=2||++files>STEAM_CLOUD_MAX_REMOTE_FILES)return -1;}else if(r.field==4){if(r.wire!=2||++prefixes>4096||r.bytes.size>=NAME)return -1;}}
 if(r.error||!has_change)return -1;SteamSlice *pre=prefixes?memory_calloc(prefixes,sizeof(*pre)):NULL;if(prefixes&&!pre)return -1;out->files=files?memory_calloc(files,sizeof(Remote)):NULL;if(files&&!out->files){memory_free(pre);return -1;}
 size_t pi=0;sr_init(&r,reply);while(sr_next(&r)>0)if(r.field==4)pre[pi++]=r.bytes;
 int rc=0;sr_init(&r,reply);
 while(!rc&&sr_next(&r)>0){if(r.field!=2)continue;SteamReader f;sr_init(&f,r.bytes);SteamSlice name={0},sha={0};int has_name=0,has_size=0,has_sha=0,has_prefix=0;uint64_t prefix=0,state=0;Remote *e=&out->files[out->count];
  while(sr_next(&f)>0){switch(f.field){case 1:if(f.wire!=2||memchr(f.bytes.data,0,f.bytes.size))rc=-1;name=f.bytes;has_name=1;break;case 2:if(f.wire!=2)rc=-1;sha=f.bytes;has_sha=1;break;case 3:if(varint(&f,&e->time))rc=-1;break;
   case 4:if(varint(&f,&e->size))rc=-1;has_size=1;break;case 5:if(varint(&f,&state))rc=-1;break;case 7:if(varint(&f,&prefix))rc=-1;has_prefix=1;break;case 9:if(varint(&f,&v))rc=-1;e->reupload=v!=0;break;default:break;}}
  if(rc||f.error||!has_name||!name.size||state>2||e->time>=MAX_TIME){rc=-1;break;}e->state=(int)state;
  if(!state&&(!has_size||!has_sha||sha.size!=20)){rc=-1;break;}if(has_sha&&sha.size==20)memcpy(e->sha,sha.data,20);
  SteamSlice p={0};if(has_prefix){if(prefix>=prefixes){rc=-1;break;}p=pre[prefix];}
  size_t total=p.size+(p.size&&p.data[p.size-1]!='/')+name.size;if(total>=NAME||memchr(p.data?p.data:(const unsigned char *)"",0,p.size)){rc=-1;break;}
  e->name=memory_alloc(total+1);if(!e->name){rc=-1;break;}size_t o=0;if(p.size){memcpy(e->name,p.data,p.size);o=p.size;if(p.data[p.size-1]!='/')e->name[o++]='/';}memcpy(e->name+o,name.data,name.size);e->name[total]=0;++out->count;}
 if(r.error)rc=-1;memory_free(pre);if(rc)list_free(out);return rc;
}
static int list_cloud(const SteamCloudIo *io,uint32_t appid,RemoteList *out,int *failure,int *eresult){
 unsigned char buf[32];SteamWriter w;sw_init(&w,buf,sizeof(buf));sw_var(&w,1,appid);sw_var(&w,2,0);SteamSlice reply;int rc=rpc(io,"Cloud.GetAppFileChangelist#1",&w,&reply,failure,eresult);if(rc)return rc;
 if(parse_list(reply,out)){*failure=STEAM_CLOUD_E_PROTOCOL;return STEAM_IO_PROTOCOL;}return 0;
}

/* ================= state files ================= */
typedef struct {char *key;uint64_t size;unsigned char sha[20];} Base;
typedef struct {char account[65];uint64_t change;int uploaded,loaded;Base *e;size_t count,cap;} Baseline;
static void baseline_free(Baseline *b){for(size_t i=0;i<b->count;++i)free_str(b->e[i].key);memory_free(b->e);memset(b,0,sizeof(*b));}
static int cmp_base(const void *a,const void *b){return strcmp(((const Base *)a)->key,((const Base *)b)->key);}
static const Base *baseline_find(const Baseline *b,const char *key){size_t lo=0,hi=b->count;while(lo<hi){size_t mid=(lo+hi)/2;int c=strcmp(b->e[mid].key,key);if(!c)return &b->e[mid];if(c<0)lo=mid+1;else hi=mid;}return NULL;}
/* Missing or damaged baseline = no baseline (uploads then need the account confirmed). */
static void baseline_load(const char *state,Baseline *b){
 memset(b,0,sizeof(*b));char path[PATH];if(join(path,sizeof(path),state,"baseline.txt"))return;Lines l;if(lines_open(&l,path))return;char *line=memory_alloc(NAME+128);int ok=line!=NULL,header=0,rc;
 while(ok&&(rc=lines_next(&l,line,NAME+128))!=0){if(rc<0){ok=0;break;}
  if(!header){ok=!strcmp(line,"version=1");header=1;continue;}
  if(!strncmp(line,"account=",8)){ok=strlen(line+8)==64;if(ok)memcpy(b->account,line+8,65);continue;}
  if(!strncmp(line,"change=",7)){char *end;errno=0;b->change=strtoull(line+7,&end,10);ok=!errno&&*end==0&&end!=line+7;continue;}
  if(!strncmp(line,"uploaded=",9)){ok=(line[9]=='0'||line[9]=='1')&&!line[10];b->uploaded=line[9]=='1';continue;}
  char *t1=strchr(line,'\t'),*t2=t1?strchr(t1+1,'\t'):NULL;if(!t2||t1-line!=40||b->count>=STEAM_CLOUD_MAX_REMOTE_FILES){ok=0;break;}
  Base e={0};char *end;errno=0;e.size=strtoull(t1+1,&end,10);char key[NAME];if(errno||end!=t2||unhex(line,e.sha,20)||make_key(t2+1,key,sizeof(key))){ok=0;break;}
  if(b->count==b->cap){size_t c=b->cap?b->cap*2:64;Base *n=memory_realloc(b->e,c*sizeof(*n));if(!n){ok=0;break;}b->e=n;b->cap=c;}e.key=sdup(key);if(!e.key){ok=0;break;}b->e[b->count++]=e;}
 memory_free(line);lines_close(&l);if(ok&&header&&b->account[0]){qsort(b->e,b->count,sizeof(*b->e),cmp_base);for(size_t i=1;i<b->count;++i)if(!strcmp(b->e[i-1].key,b->e[i].key))ok=0;}
 if(!ok||!header||!b->account[0]){baseline_free(b);return;}b->loaded=1;
}
typedef struct {char *p;size_t n,cap;int error;} Text;
static void put(Text *t,const char *s,size_t n){if(t->error)return;if(n>(64u<<20)-t->n){t->error=1;return;}if(t->n+n+1>t->cap){size_t c=t->cap?t->cap:4096;while(c<t->n+n+1)c*=2;char *q=memory_realloc(t->p,c);if(!q){t->error=1;return;}t->p=q;t->cap=c;}memcpy(t->p+t->n,s,n);t->n+=n;t->p[t->n]=0;}
static void puts_(Text *t,const char *s){put(t,s,strlen(s));}
static void text_free(Text *t){if(t->p){wipe(t->p,t->cap);memory_free(t->p);}memset(t,0,sizeof(*t));}
/* Entries: (name, size, sha) of slots both sides agree on. */
typedef struct {const char *name;uint64_t size;const unsigned char *sha;} Agreed;
static int baseline_save(const char *state,const char *account,uint64_t change,int uploaded,const Agreed *a,size_t n){
 Text t={0};char line[160];snprintf(line,sizeof(line),"version=1\naccount=%s\nchange=%llu\nuploaded=%d\n",account,(unsigned long long)change,uploaded?1:0);puts_(&t,line);
 for(size_t i=0;i<n;++i){char h[41];hex(a[i].sha,20,h);snprintf(line,sizeof(line),"%s\t%llu\t",h,(unsigned long long)a[i].size);puts_(&t,line);puts_(&t,a[i].name);puts_(&t,"\n");}
 char path[PATH];int rc=t.error?fail_errno(ENOMEM):join(path,sizeof(path),state,"baseline.txt");if(!rc&&FAULT("baseline"))rc=fail_errno(EIO);if(!rc)rc=write_atomic(path,t.p,t.n,0600);{int e=errno;text_free(&t);errno=e;}return rc;
}
static int client_id(const char *state,uint64_t *id){
 char path[PATH];if(join(path,sizeof(path),state,"client-id.txt"))return -1;Lines l;char line[32];if(!lines_open(&l,path)){int rc=lines_next(&l,line,sizeof(line));lines_close(&l);
  if(rc==1){char *end;errno=0;unsigned long long v=strtoull(line,&end,10);if(!errno&&!*end&&end!=line&&v){*id=v;return 0;}}}
 uint64_t v=0;for(int i=0;i<4&&!v;++i)if(np_random((unsigned char *)&v,sizeof(v)))return fail_errno(EIO);if(!v)return fail_errno(EIO);
 int n=snprintf(line,sizeof(line),"%llu\n",(unsigned long long)v);if(write_atomic(path,line,(size_t)n,0600))return -1;*id=v;return 0;
}
/* Creates the private state folder and any missing parent (0700). System links above it
 * (macOS /var) are fine; a file on the way is refused. */
static int ensure_state(const char *state){
 char path[PATH];size_t n=strlen(state);if(!n||n>=sizeof(path))return fail_errno(ENAMETOOLONG);memcpy(path,state,n+1);while(n>1&&path[n-1]=='/')path[--n]=0;
 for(size_t i=1;i<=n;++i){if(i<n&&path[i]!='/')continue;char keep=path[i];path[i]=0;struct stat st;
  if(stat(path,&st)){if(errno!=ENOENT||(mkdir(path,0700)&&errno!=EEXIST)||stat(path,&st)){path[i]=keep;return -1;}}
  if(!S_ISDIR(st.st_mode)){path[i]=keep;return fail_errno(ENOTDIR);}path[i]=keep;}
 return 0;
}
static int lock_state(const char *state){char path[PATH];if(join(path,sizeof(path),state,"cloud.lock"))return -1;int fd=open(path,O_RDWR|O_CREAT|O_NOFOLLOW|O_CLOEXEC,0600);if(fd<0)return -1;if(flock(fd,LOCK_EX|LOCK_NB)){close(fd);return fail_errno(EBUSY);}return fd;}
static void unlock_state(int fd){if(fd>=0){(void)flock(fd,LOCK_UN);close(fd);}}

/* ================= check ================= */
static int failed(int stage,int failure,int *out,int rc){if(out)*out=failure;diag_emit(DIAG_CLOUD_FAILED,stage,failure);return rc;}
static int valid_location(const SteamCloudLocation *l){
 return l&&l->appid&&l->steamid&&l->prefix_root&&*l->prefix_root&&l->state_root&&*l->state_root&&strlen(l->prefix_root)<PATH-256&&strlen(l->state_root)<PATH-256&&(!l->game_root||strlen(l->game_root)<PATH-256);
}
typedef struct {SteamCloudPlan *plan;const Rule *rule;char rel[PATH];unsigned depth;size_t dir_len;int error;} Scan;
static int scan_visit(void *ctx,const char *name){
 Scan *s=ctx;SteamCloudPlan *p=s->plan;size_t keep=strlen(s->rel);char rel[PATH],full[PATH];if(join(rel,sizeof(rel),s->rel,name))return 0;
 if(reserved_cloud_path(s->rule->base,rel)||base_path(p,s->rule->base,rel,full,sizeof(full)))return 0;struct stat st;if(lstat(full,&st))return 0;
 if(name[0]=='.'&&strlen(name)>sizeof(TEMP_SUFFIX)&&!strcmp(name+strlen(name)-(sizeof(TEMP_SUFFIX)-1),TEMP_SUFFIX)){if(S_ISREG(st.st_mode))(void)unlink(full);return 0;} /* our interrupted write */
 if(S_ISDIR(st.st_mode)){if(!s->rule->recursive||s->depth>=16)return 0;memcpy(s->rel,rel,strlen(rel)+1);++s->depth;char d[PATH];int rc=base_path(p,s->rule->base,s->rel,d,sizeof(d))?0:list_dir(d,scan_visit,s);--s->depth;s->rel[keep]=0;
  if(rc&&(errno==EACCES||errno==ENOENT||errno==ENOTDIR))rc=0;return rc;}
 if(!S_ISREG(st.st_mode)||!steam_cloud_glob(s->rule->pattern,name)||!safe_path(rel))return 0;
 char remote[NAME],key[NAME];if(!remote_for(&p->map,s->rule->base,rel,remote,sizeof(remote))||make_key(remote,key,sizeof(key)))return 0;
 Item *it=find_item(p,s->dir_len,key);if(it){if(it->action==STEAM_CLOUD_UNAVAILABLE||it->lp)return 0;if(it->base!=s->rule->base||!ieq(it->rel,rel)){s->error=STEAM_CLOUD_E_MAPPING;return fail_errno(EINVAL);}
  if(strcmp(it->rel,rel)){char *own=sdup(rel);if(!own){s->error=STEAM_CLOUD_E_LOCAL_IO;return fail_errno(ENOMEM);}free_str(it->rel);it->rel=own;} /* the file on disk keeps its case */
  it->lp=1;return 0;}
 if(p->count>=STEAM_CLOUD_MAX_LOCAL_FILES+STEAM_CLOUD_MAX_REMOTE_FILES){s->error=STEAM_CLOUD_E_TOO_LARGE;return fail_errno(E2BIG);}
 it=item_add(p);if(!it){s->error=STEAM_CLOUD_E_LOCAL_IO;return fail_errno(ENOMEM);}it->name=sdup(remote);it->key=sdup(key);it->rel=sdup(rel);it->base=s->rule->base;it->lp=1;
 if(!it->name||!it->key||!it->rel){s->error=STEAM_CLOUD_E_LOCAL_IO;return fail_errno(ENOMEM);}return 0;
}
static int scan_local(SteamCloudPlan *p,size_t cloud_items,int *failure){
 Scan *s=memory_calloc(1,sizeof(*s));if(!s){*failure=STEAM_CLOUD_E_LOCAL_IO;return -1;}s->plan=p;s->dir_len=cloud_items;int rc=0;
 for(unsigned i=0;i<p->map.count&&!rc;++i){const Rule *r=&p->map.rule[i];if((r->base==BASE_GAME&&!*p->game_root)||reserved_cloud_path(r->base,r->dir))continue;char d[PATH];if(base_path(p,r->base,r->dir,d,sizeof(d)))continue;
  s->rule=r;memcpy(s->rel,r->dir,strlen(r->dir)+1);s->depth=0;rc=list_dir(d,scan_visit,s);if(rc&&!s->error&&(errno==ENOENT||errno==ENOTDIR||errno==EACCES))rc=0;}
 if(rc)*failure=s->error?s->error:STEAM_CLOUD_E_LOCAL_IO;memory_free(s);return rc;
}
static int cmp_slot(const void *x,const void *y){const Item *a=*(const Item *const *)x,*b=*(const Item *const *)y;if(a->base!=b->base)return a->base-b->base;return icmp(a->rel,b->rel);}
/* Merges local-only duplicates found through overlapping rules, sorts, checks slot uniqueness. */
static int finish_items(SteamCloudPlan *p,int *failure){
 qsort(p->items,p->count,sizeof(*p->items),cmp_item);size_t k=0;
 for(size_t i=0;i<p->count;++i){if(k&&!strcmp(p->items[k-1].key,p->items[i].key)){if(p->items[i].cp&&p->items[k-1].cp){*failure=STEAM_CLOUD_E_PROTOCOL;return -1;}item_free(&p->items[i]);continue;}if(k!=i){p->items[k]=p->items[i];memset(&p->items[i],0,sizeof(p->items[i]));}++k;}
 p->count=k;Item **v=p->count?memory_alloc(p->count*sizeof(*v)):NULL;if(p->count&&!v){*failure=STEAM_CLOUD_E_LOCAL_IO;return -1;}size_t n=0;for(size_t i=0;i<p->count;++i)if(p->items[i].rel)v[n++]=&p->items[i];
 qsort(v,n,sizeof(*v),cmp_slot);int rc=0;
 /* Two different remote names for one local file would overwrite each other: refuse. */
 for(size_t i=1;i<n;++i)if(v[i-1]->base==v[i]->base&&!icmp(v[i-1]->rel,v[i]->rel)){rc=-1;break;}
 memory_free(v);if(rc)*failure=STEAM_CLOUD_E_MAPPING;return rc;
}
static void decide(SteamCloudPlan *p,const Baseline *b){
 for(size_t i=0;i<p->count;++i){Item *it=&p->items[i];if(it->action==STEAM_CLOUD_UNAVAILABLE)continue;const Base *e=b->loaded?baseline_find(b,it->key):NULL;if(e){it->bp=1;it->bsize=e->size;memcpy(it->bsha,e->sha,20);}
  int lc=same(it->lp,it->lsize,it->lsha,it->cp,it->csize,it->csha),bl=same(it->bp,it->bsize,it->bsha,it->lp,it->lsize,it->lsha),bc=same(it->bp,it->bsize,it->bsha,it->cp,it->csize,it->csha);
  if(!it->lp&&!it->cp)it->action=STEAM_CLOUD_UNCHANGED;else if(lc)it->action=it->reupload?STEAM_CLOUD_UPLOAD:STEAM_CLOUD_UNCHANGED;
  else if(it->cp&&!it->lp)it->action=bc?STEAM_CLOUD_CONFLICTED:STEAM_CLOUD_DOWNLOAD;   /* deleted here on purpose? ask */
  else if(it->lp&&!it->cp)it->action=bl?STEAM_CLOUD_CONFLICTED:STEAM_CLOUD_UPLOAD;     /* deleted in Cloud on purpose? ask */
  else if(bl)it->action=STEAM_CLOUD_DOWNLOAD;else if(bc)it->action=STEAM_CLOUD_UPLOAD;else it->action=STEAM_CLOUD_CONFLICTED;}
 /* First-overwrite guard: right after a download a game that did not find saves writes fresh
  * ones; they must not replace the account's Cloud progress without asking. */
 if(!p->uploaded){int replaces=0;for(size_t i=0;i<p->count;++i){Item *it=&p->items[i];if(it->action==STEAM_CLOUD_UPLOAD&&it->cp&&!same(it->lp,it->lsize,it->lsha,it->cp,it->csize,it->csha))replaces=1;}
  if(replaces){p->first_overwrite=1;for(size_t i=0;i<p->count;++i)if(p->items[i].action==STEAM_CLOUD_UPLOAD)p->items[i].action=STEAM_CLOUD_CONFLICTED;}}
}
void steam_cloud_plan_summary(const SteamCloudPlan *p,SteamCloudSummary *s){
 if(!s)return;memset(s,0,sizeof(*s));if(!p)return;s->status=p->status;s->change_number=p->change;s->first_overwrite=p->first_overwrite;s->needs_account=p->needs_account;s->resolution=p->resolution;s->confirmed=p->confirmed;s->unmapped=p->unmapped;
 for(size_t i=0;i<p->count;++i){const Item *it=&p->items[i];switch(it->action){case STEAM_CLOUD_DOWNLOAD:++s->downloads;break;case STEAM_CLOUD_UPLOAD:++s->uploads;break;case STEAM_CLOUD_CONFLICTED:++s->conflicts;break;case STEAM_CLOUD_UNAVAILABLE:++s->unavailable;break;default:if(it->lp||it->cp)++s->unchanged;break;}
  if(it->action==STEAM_CLOUD_UNAVAILABLE)continue;if(it->lp){++s->local_files;s->local_bytes+=it->lsize;if(it->ltime>s->local_latest)s->local_latest=it->ltime;}if(it->cp){++s->remote_files;s->remote_bytes+=it->csize;if(it->ctime>s->remote_latest)s->remote_latest=it->ctime;}}
}
size_t steam_cloud_plan_count(const SteamCloudPlan *p){return p?p->count:0;}
int steam_cloud_plan_item(const SteamCloudPlan *p,size_t i,SteamCloudItem *o){if(!p||!o||i>=p->count)return -1;const Item *it=&p->items[i];*o=(SteamCloudItem){it->name,it->action,it->lp,it->cp,it->lsize,it->csize,it->ltime,it->ctime};return 0;}
static int set_status(SteamCloudPlan *p){
 SteamCloudSummary s;steam_cloud_plan_summary(p,&s);p->status=s.conflicts?STEAM_CLOUD_CONFLICT:s.uploads&&p->needs_account?STEAM_CLOUD_NEEDS_ACCOUNT:s.downloads||s.uploads?STEAM_CLOUD_READY:STEAM_CLOUD_UP_TO_DATE;return p->status;
}
static int save_agreed(SteamCloudPlan *p,int uploaded){
 Agreed *a=p->count?memory_alloc(p->count*sizeof(*a)):NULL;if(p->count&&!a)return fail_errno(ENOMEM);size_t n=0;
 for(size_t i=0;i<p->count;++i){const Item *it=&p->items[i];if(it->action!=STEAM_CLOUD_UNAVAILABLE&&same(it->lp,it->lsize,it->lsha,it->cp,it->csize,it->csha))a[n++]=(Agreed){it->name,it->csize,it->csha};}
 int rc=baseline_save(p->state_root,p->account,p->change,uploaded,a,n);{int e=errno;memory_free(a);errno=e;}return rc;
}
int steam_cloud_check(const SteamCloudLocation *loc,const SteamAppInstallInfo *info,const SteamCloudIo *io,SteamCloudPlan **out,int *failure){
 if(out)*out=NULL;if(failure)*failure=0;if(!out||!valid_location(loc)||!info||!io||!io->rpc.call||(info->appid&&info->appid!=loc->appid))return failed(ST_CHECK,STEAM_CLOUD_E_ARGUMENT,failure,STEAM_IO_PROTOCOL);
 diag_emit(DIAG_CLOUD_STAGE,ST_CHECK,0);
 if(!is_dir(loc->prefix_root))return failed(ST_CHECK,STEAM_CLOUD_E_LOCATION,failure,STEAM_IO_ERROR);
 if(ensure_state(loc->state_root))return failed(ST_CHECK,STEAM_CLOUD_E_STATE,failure,STEAM_IO_ERROR);
 SteamCloudPlan *p=memory_calloc(1,sizeof(*p));if(!p)return failed(ST_CHECK,STEAM_CLOUD_E_LOCAL_IO,failure,STEAM_IO_LIMIT);
 p->appid=loc->appid;p->steamid=loc->steamid;account_key(loc->steamid,p->account);snprintf(p->prefix_root,PATH,"%s",loc->prefix_root);snprintf(p->state_root,PATH,"%s",loc->state_root);
 snprintf(p->game_root,PATH,"%s",loc->game_root&&is_dir(loc->game_root)?loc->game_root:"");
 int lock=-1,f=0,rc=0,er=0;RemoteList list={0};Baseline base={0};
 if(!info->has_cloud){p->status=STEAM_CLOUD_NONE;goto done;}
 if(build_mapping(info,loc->appid,loc->steamid,loc->prefix_root,&p->map)){f=STEAM_CLOUD_E_LOCAL_IO;rc=STEAM_IO_LIMIT;goto done;}
 if(p->map.unsupported){p->status=STEAM_CLOUD_UNSUPPORTED;goto done;}
 if(!p->map.count){p->status=STEAM_CLOUD_NONE;goto done;}   /* ufs without quota or Windows locations: Cloud is off */
 lock=lock_state(loc->state_root);if(lock<0){f=errno==EBUSY?STEAM_CLOUD_E_BUSY:STEAM_CLOUD_E_STATE;rc=STEAM_IO_ERROR;goto done;}
 rc=list_cloud(io,loc->appid,&list,&f,&er);if(rc)goto done;diag_emit(DIAG_CLOUD_STAGE,ST_LISTED,(int)list.count);p->change=list.change;
 for(size_t i=0;i<list.count;++i){const Remote *e=&list.files[i];char key[NAME],norm[NAME],rel[PATH];int b=0;
  if(make_key(e->name,key,sizeof(key))||normalize(e->name,norm,sizeof(norm))){if(!e->state)++p->unmapped;continue;}  /* unsafe name: reported, never touched */
  /* The local slot keeps the Cloud name's spelling (hex profile ids, folder case); the key only matches. */
  int m=local_for(&p->map,norm,&b,rel,sizeof(rel));if(m<0){f=STEAM_CLOUD_E_MAPPING;rc=STEAM_IO_PROTOCOL;goto done;}if(!m){if(!e->state)++p->unmapped;continue;}
  Item *it=item_add(p);if(!it||!(it->name=sdup(e->name))||!(it->key=sdup(key))||!(it->rel=sdup(rel))){f=STEAM_CLOUD_E_LOCAL_IO;rc=STEAM_IO_LIMIT;goto done;}it->base=b;
  if(e->state==1||(b==BASE_GAME&&!*p->game_root))it->action=STEAM_CLOUD_UNAVAILABLE;   /* Forgotten, or the game folder is not here */
  else if(!e->state){if(e->size>STEAM_CLOUD_MAX_FILE){f=STEAM_CLOUD_E_TOO_LARGE;rc=STEAM_IO_LIMIT;goto done;}it->cp=1;it->csize=e->size;it->ctime=e->time;memcpy(it->csha,e->sha,20);it->reupload=(uint8_t)e->reupload;}}
 qsort(p->items,p->count,sizeof(*p->items),cmp_item);for(size_t i=1;i<p->count;++i)if(!strcmp(p->items[i-1].key,p->items[i].key)){f=STEAM_CLOUD_E_PROTOCOL;rc=STEAM_IO_PROTOCOL;goto done;}
 if(scan_local(p,p->count,&f)){rc=f==STEAM_CLOUD_E_TOO_LARGE?STEAM_IO_LIMIT:STEAM_IO_ERROR;goto done;}
 if(finish_items(p,&f)){rc=STEAM_IO_PROTOCOL;goto done;}
 {uint64_t bytes=0;uint32_t files=0;for(size_t i=0;i<p->count;++i){Item *it=&p->items[i];if(it->action==STEAM_CLOUD_UNAVAILABLE||!it->rel)continue;if(cancelled(io)){f=STEAM_CLOUD_E_CANCELLED;rc=STEAM_IO_CANCELLED;goto done;}
   if(!it->lp)fold_dirs(it->base==BASE_GAME?p->game_root:p->prefix_root,it->rel);   /* a new file joins an existing folder of another case */
   char full[PATH];if(base_path(p,it->base,it->rel,full,sizeof(full))){it->lp=0;continue;}int h=hash_file(full,STEAM_CLOUD_MAX_FILE,&it->lsize,it->lsha,&it->ltime);
   if(h<0&&(errno==ELOOP||errno==EFTYPE||errno==EISDIR)){it->lp=0;it->action=STEAM_CLOUD_UNAVAILABLE;continue;} /* link/folder where a save should be: never touched */
   if(h<0){f=errno==EFBIG?STEAM_CLOUD_E_TOO_LARGE:STEAM_CLOUD_E_LOCAL_IO;rc=errno==EFBIG?STEAM_IO_LIMIT:STEAM_IO_ERROR;goto done;}it->lp=h==0;
   if(it->lp&&(++files>STEAM_CLOUD_MAX_LOCAL_FILES||(bytes+=it->lsize)>STEAM_CLOUD_MAX_LOCAL_BYTES)){f=STEAM_CLOUD_E_TOO_LARGE;rc=STEAM_IO_LIMIT;goto done;}}
  diag_emit(DIAG_CLOUD_STAGE,ST_SCANNED,(int)files);}
 baseline_load(loc->state_root,&base);p->trusted=base.loaded&&!strcmp(base.account,p->account);if(!p->trusted)baseline_free(&base);
 p->needs_account=!p->trusted;p->uploaded=p->trusted&&base.uploaded;decide(p,&base);set_status(p);
 /* Already in step is a baseline too; an empty agreement only refreshes this account's own. */
 if(p->status==STEAM_CLOUD_UP_TO_DATE){size_t agreed=0;for(size_t i=0;i<p->count;++i)agreed+=p->items[i].action==STEAM_CLOUD_UNCHANGED&&p->items[i].lp&&p->items[i].cp;
  if((p->trusted||agreed)&&save_agreed(p,p->uploaded)){f=STEAM_CLOUD_E_STATE;rc=STEAM_IO_ERROR;goto done;}}
 diag_emit(DIAG_CLOUD_STAGE,ST_PLANNED,p->status);
 done:
 rpc_forget(io);list_free(&list);baseline_free(&base);unlock_state(lock);
 if(rc){steam_cloud_plan_free(p);if(f==STEAM_CLOUD_E_REFUSED)diag_emit(DIAG_CLOUD_FAILED,ST_REFUSED,er);return failed(ST_CHECK,f?f:STEAM_CLOUD_E_PROTOCOL,failure,rc);}
 *out=p;return 0;
}
int steam_cloud_resolve(SteamCloudPlan *p,int resolution,int confirm){
 if(!p||resolution<STEAM_CLOUD_AUTOMATIC||resolution>STEAM_CLOUD_KEEP_CLOUD)return fail_errno(EINVAL);p->resolution=(uint8_t)resolution;p->confirmed=confirm!=0;return 0;
}

/* ================= transfers ================= */
static int valid_host(const char *h){size_t n=strlen(h);if(!n||n>253||h[0]=='.'||h[0]=='-')return 0;for(const char *p=h;*p;++p)if(!((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z')||(*p>='0'&&*p<='9')||*p=='.'||*p=='-'))return 0;return 1;}
static int valid_url_path(const char *p){if(p[0]!='/')return 0;for(;*p;++p)if((unsigned char)*p<=0x20||*p==0x7f)return 0;return 1;}
static int valid_header(const char *n,const char *v){if(!*n)return 0;for(;*n;++n)if((unsigned char)*n<=0x20||*n==':'||(unsigned char)*n>=0x7f)return 0;for(;*v;++v)if(*v=='\r'||*v=='\n'||!*v)return 0;return 1;}
#define HEADERS_MAX 32u
typedef struct {SteamCloudHeader h[HEADERS_MAX];unsigned count;char *store;size_t used,cap;} Headers;
static void headers_free(Headers *h){if(h->store){wipe(h->store,h->cap);memory_free(h->store);}memset(h,0,sizeof(*h));}
static const char *headers_copy(Headers *h,SteamSlice s){if(memchr(s.data,0,s.size)||s.size+1>h->cap-h->used)return NULL;char *p=h->store+h->used;memcpy(p,s.data,s.size);p[s.size]=0;h->used+=s.size+1;return p;}
/* Steam's tickets name the framing headers the storage expects (S3 tickets carry "Host" = url_host).
 * The transport writes Host, Content-Length and Connection itself and never waits for 100-continue:
 * a matching Host/Content-Length is dropped here, Connection/Expect too; a conflicting value or a
 * transfer coding we cannot honour refuses the ticket. 0 ok, -1 refused. */
static int digits(const char *s,size_t max){size_t n=0;for(;s[n];++n)if(s[n]<'0'||s[n]>'9'||n>=max)return 0;return n>0;}
static int headers_fit(Headers *h,const char *host,uint64_t body){
 unsigned k=0;size_t hl=strlen(host);
 for(unsigned i=0;i<h->count;++i){const char *n=h->h[i].name,*v=h->h[i].value;
  if(ieq(n,"Host")){if(!ieqn(v,host,hl)||(v[hl]&&(v[hl]!=':'||!digits(v+hl+1,5))))return -1;continue;}
  if(ieq(n,"Content-Length")){if(!digits(v,20)||strtoull(v,NULL,10)!=body)return -1;continue;}
  if(ieq(n,"Transfer-Encoding"))return -1;if(ieq(n,"Connection")||ieq(n,"Expect"))continue;h->h[k++]=h->h[i];}
 h->count=k;return 0;
}
static int headers_add(Headers *h,SteamSlice entry){
 if(!h->store){h->cap=32768;h->store=memory_alloc(h->cap);if(!h->store)return -1;}if(h->count>=HEADERS_MAX)return -1;SteamSlice n={0},v={0};if(sr_slice(entry,1,&n)!=1||sr_slice(entry,2,&v)<0)return -1;
 const char *name=headers_copy(h,n),*value=headers_copy(h,v);if(!name||!value||!valid_header(name,value))return -1;h->h[h->count++]=(SteamCloudHeader){name,value};return 0;
}
typedef struct {int fd;uint64_t written,limit;const SteamCloudIo *io;} Sink;
static int sink_file(void *ctx,const unsigned char *d,size_t n){Sink *s=ctx;if(cancelled(s->io))return STEAM_IO_CANCELLED;if(n>s->limit-s->written)return STEAM_IO_LIMIT;if(FAULT("http-sink")||write_full(s->fd,d,n))return STEAM_IO_ERROR;s->written+=n;return 0;}
/* Streams the first ZIP entry (stored or deflate) of a Steam Cloud download into out, checking
 * size, CRC-32 and SHA-1. Encrypted/zip64/multi-disk archives are refused. */
static int unzip_first(const char *zip,const char *out,uint64_t raw,const unsigned char sha[20],int *failure){
 struct stat st;int in=open_regular(zip,&st);if(in<0){*failure=STEAM_CLOUD_E_LOCAL_IO;return -1;}uint64_t size=(uint64_t)st.st_size;int rc=-1,fd=-1;*failure=STEAM_CLOUD_E_DAMAGED;
 unsigned char *b=memory_alloc(BLOCK+TINFL_LZ_DICT_SIZE+66000);tinfl_decompressor *d=memory_alloc(sizeof(*d));mbedtls_sha1_context c;mbedtls_sha1_init(&c);if(!b||!d){*failure=STEAM_CLOUD_E_LOCAL_IO;goto done;}
 unsigned char *dict=b+BLOCK,*tail=dict+TINFL_LZ_DICT_SIZE;size_t tn=size<65557?(size_t)size:65557;if(size<22||lseek(in,(off_t)(size-tn),SEEK_SET)<0||read_full(in,tail,tn)!=(ssize_t)tn)goto done;
 size_t at=tn-22;for(;;){if(steam_le32(tail+at)==0x06054b50u)break;if(!at)goto done;--at;}
 const unsigned char *eocd=tail+at;unsigned disk=eocd[4]|eocd[5]<<8,cdisk=eocd[6]|eocd[7]<<8,entries=eocd[10]|eocd[11]<<8;uint32_t cdsize=steam_le32(eocd+12),cdoff=steam_le32(eocd+16);
 if(disk||cdisk||!entries||cdoff==0xffffffffu||(uint64_t)cdoff+46>size||(uint64_t)cdoff+cdsize>size)goto done;
 unsigned char h[46];if(lseek(in,cdoff,SEEK_SET)<0||read_full(in,h,46)!=46||steam_le32(h)!=0x02014b50u)goto done;
 unsigned flags=h[8]|h[9]<<8,method=h[10]|h[11]<<8;uint32_t crc=steam_le32(h+16),comp=steam_le32(h+20),plain=steam_le32(h+24),local=steam_le32(h+42);
 if(flags&1){*failure=STEAM_CLOUD_E_ENCRYPTED;goto done;}if((method!=0&&method!=8)||comp==0xffffffffu||plain==0xffffffffu||plain!=raw||(method==0&&comp!=plain))goto done;
 unsigned char lh[30];if((uint64_t)local+30>size||lseek(in,local,SEEK_SET)<0||read_full(in,lh,30)!=30||steam_le32(lh)!=0x04034b50u)goto done;
 uint64_t data=(uint64_t)local+30+(lh[26]|lh[27]<<8)+(lh[28]|lh[29]<<8);if(data+comp>size||lseek(in,(off_t)data,SEEK_SET)<0)goto done;
 (void)unlink(out);fd=open(out,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);if(fd<0||mbedtls_sha1_starts(&c)){*failure=STEAM_CLOUD_E_LOCAL_IO;goto done;}
 uint64_t left=comp,produced=0;uint32_t check=0;
 if(method==0){while(left){size_t n=left<BLOCK?(size_t)left:BLOCK;if(read_full(in,b,n)!=(ssize_t)n)goto done;check=crc32_update(check,b,n);if(mbedtls_sha1_update(&c,b,n)||write_full(fd,b,n)){*failure=STEAM_CLOUD_E_LOCAL_IO;goto done;}produced+=n;left-=n;}}
 else{tinfl_init(d);size_t avail=0,pos=0,dpos=0;for(;;){if(!avail&&left){size_t n=left<BLOCK?(size_t)left:BLOCK;if(read_full(in,b,n)!=(ssize_t)n)goto done;avail=n;pos=0;left-=n;}
   size_t inb=avail,outb=TINFL_LZ_DICT_SIZE-dpos;tinfl_status s=tinfl_decompress(d,b+pos,&inb,dict,dict+dpos,&outb,left?TINFL_FLAG_HAS_MORE_INPUT:0);pos+=inb;avail-=inb;
   if(outb){if(produced+outb>raw)goto done;check=crc32_update(check,dict+dpos,outb);if(mbedtls_sha1_update(&c,dict+dpos,outb)||write_full(fd,dict+dpos,outb)){*failure=STEAM_CLOUD_E_LOCAL_IO;goto done;}produced+=outb;dpos=(dpos+outb)&(TINFL_LZ_DICT_SIZE-1);}
   if(s==TINFL_STATUS_DONE)break;if(s<0||(s==TINFL_STATUS_NEEDS_MORE_INPUT&&!left&&!avail))goto done;}}
 unsigned char got[20];if(mbedtls_sha1_finish(&c,got)||produced!=raw||check!=crc||memcmp(got,sha,20))goto done;if(fsync(fd)){*failure=STEAM_CLOUD_E_LOCAL_IO;goto done;}rc=0;*failure=0;
 done:{int e=errno;mbedtls_sha1_free(&c);if(fd>=0)close(fd);if(rc)(void)unlink(out);close(in);if(b){wipe(b,BLOCK+TINFL_LZ_DICT_SIZE+66000);memory_free(b);}memory_free(d);errno=e;}return rc;
}
/* Worth another attempt: transport failures (not cancel/memory/certificate) and the transient
 * statuses 408, 425, 429 and 5xx; any other answer is final. */
static int block_retryable(int rc,int status){
 if(rc)return rc==STEAM_IO_ERROR||rc==STEAM_IO_TIMEOUT||rc==STEAM_IO_DNS||rc==STEAM_IO_PROTOCOL;
 return status==408||status==425||status==429||(status>=500&&status<=599);
}
/* The request never got an HTTP answer because the network failed (name lookup, connect, IO, timeout). */
static int network_failure(int rc){return rc==STEAM_IO_DNS||rc==STEAM_IO_ERROR||rc==STEAM_IO_TIMEOUT;}
static unsigned retry_attempts(int rc){return network_failure(rc)?NET_ATTEMPTS:BLOCK_ATTEMPTS;}
/* Pause before attempt+1 (doubling from the class's first pause); 1 when the player cancelled meanwhile. */
static int block_pause(const SteamCloudIo *io,unsigned attempt,int rc){
 unsigned first=network_failure(rc)?NET_RETRY_MS:BLOCK_RETRY_MS;
 for(unsigned waited=0,total=first<<(attempt-1);waited<total;waited+=5){if(cancelled(io))return 1;usleep(5000);}
 return cancelled(io);
}
/* ClientFileDownload + HTTP GET into work/, verified against the planned Cloud facts.
 * On 0 *verified names the work file holding exactly the raw content. */
static int fetch(const SteamCloudIo *io,const SteamCloudPlan *p,const Item *it,const char *work,char verified[PATH],int *failure,int *eresult){
 unsigned char *buf=memory_alloc(NAME+64);if(!buf){*failure=STEAM_CLOUD_E_LOCAL_IO;return STEAM_IO_LIMIT;}SteamWriter w;sw_init(&w,buf,NAME+64);sw_var(&w,1,p->appid);sw_string(&w,2,it->name);sw_var(&w,3,1); /* realm 1 = global, as the Steam client asks */
 SteamSlice reply;int rc=rpc(io,"Cloud.ClientFileDownload#1",&w,&reply,failure,eresult);memory_free(buf);if(rc)return rc;
 Headers hs={0};char host[256],path[4096];host[0]=path[0]=0;uint64_t file_size=0,raw=0,v;int https=0,encrypted=0,deleted=0,has_sha=0;unsigned char sha[20]={0};SteamReader r;sr_init(&r,reply);int bad=0;
 while(!bad&&sr_next(&r)>0){switch(r.field){case 2:bad=varint(&r,&file_size);break;case 3:bad=varint(&r,&raw);break;case 4:if(r.wire!=2||r.bytes.size!=20)bad=1;else{memcpy(sha,r.bytes.data,20);has_sha=1;}break;
  case 6:bad=varint(&r,&v);deleted=v!=0;break;case 7:if(r.wire!=2||r.bytes.size>=sizeof(host)||memchr(r.bytes.data,0,r.bytes.size))bad=1;else{memcpy(host,r.bytes.data,r.bytes.size);host[r.bytes.size]=0;}break;
  case 8:if(r.wire!=2||r.bytes.size>=sizeof(path)||memchr(r.bytes.data,0,r.bytes.size))bad=1;else{memcpy(path,r.bytes.data,r.bytes.size);path[r.bytes.size]=0;}break;
  case 9:bad=varint(&r,&v);https=v!=0;break;case 10:bad=r.wire!=2||headers_add(&hs,r.bytes);break;case 11:bad=varint(&r,&v);encrypted=v!=0;break;default:break;}}
 rpc_forget(io);
 if(bad||r.error){*failure=STEAM_CLOUD_E_PROTOCOL;rc=STEAM_IO_PROTOCOL;goto done;}
 if(encrypted){*failure=STEAM_CLOUD_E_ENCRYPTED;rc=STEAM_IO_PROTOCOL;goto done;}
 if(deleted||!has_sha||raw!=it->csize||memcmp(sha,it->csha,20)){*failure=STEAM_CLOUD_E_CHANGED;rc=STEAM_IO_PROTOCOL;goto done;}
 if(file_size>STEAM_CLOUD_MAX_FILE+(1u<<20)){*failure=STEAM_CLOUD_E_TOO_LARGE;rc=STEAM_IO_LIMIT;goto done;}
 if(!raw&&!file_size){ /* empty save: nothing to fetch (Steam may hand out no URL); the SHA-1 must still be that of "" */
  char part[PATH];int fd=-1;uint64_t n=1;unsigned char got[20];if(join(part,sizeof(part),work,"download.part")||(unlink(part)&&errno!=ENOENT)||(fd=open(part,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600))<0){*failure=STEAM_CLOUD_E_LOCAL_IO;rc=STEAM_IO_ERROR;goto done;}
  close(fd);if(hash_file(part,0,&n,got,NULL)||n||memcmp(got,sha,20)){*failure=STEAM_CLOUD_E_DAMAGED;rc=STEAM_IO_PROTOCOL;goto done;}memcpy(verified,part,strlen(part)+1);rc=0;goto done;}
 if((raw&&!file_size)||!valid_host(host)||!valid_url_path(path)||headers_fit(&hs,host,0)){*failure=STEAM_CLOUD_E_PROTOCOL;rc=STEAM_IO_PROTOCOL;goto done;}
 {char part[PATH];if(join(part,sizeof(part),work,"download.part")){*failure=STEAM_CLOUD_E_LOCAL_IO;rc=STEAM_IO_ERROR;goto done;}(void)unlink(part);
  Sink s;int status=0,synced=0;
  /* A GET that failed before any byte arrived because the network failed is sent again (same
   * policy as the upload blocks: 5 attempts, 1-8 s apart, cancellable) into a fresh part file. */
  for(unsigned attempt=1;;++attempt){
   s=(Sink){open(part,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600),0,file_size,io};if(s.fd<0){*failure=STEAM_CLOUD_E_LOCAL_IO;rc=STEAM_IO_ERROR;goto done;}
   SteamCloudHttpRequest q={STEAM_CLOUD_HTTP_GET,https,host,path,hs.h,hs.count,0,NULL,NULL,file_size,sink_file,&s};status=0;
   rc=cancelled(io)?STEAM_IO_CANCELLED:FAULT("download-get")?STEAM_IO_DNS:io->http.send(io->http.ctx,&q,&status);
   if(rc&&network_failure(rc)&&!s.written&&attempt<NET_ATTEMPTS){
    close(s.fd);(void)unlink(part);diag_emit(DIAG_CLOUD_FAILED,ST_FETCH_RETRY,rc);   /* STEAM_IO_* only */
    if(block_pause(io,attempt,rc)){rc=STEAM_IO_CANCELLED;s.fd=-1;break;}
    continue;}
   break;}
  if(s.fd>=0){synced=!rc&&!fsync(s.fd);close(s.fd);}
  if(rc||status!=200||s.written!=file_size||!synced){*failure=rc==STEAM_IO_CANCELLED?STEAM_CLOUD_E_CANCELLED:STEAM_CLOUD_E_DOWNLOAD;rc=rc?rc:STEAM_IO_ERROR;goto done;}
  if(file_size!=raw){char plain[PATH];if(join(plain,sizeof(plain),work,"download.raw")||unzip_first(part,plain,raw,sha,failure)){if(!*failure)*failure=STEAM_CLOUD_E_LOCAL_IO;rc=STEAM_IO_PROTOCOL;goto done;}(void)unlink(part);memcpy(verified,plain,strlen(plain)+1);}
  else{uint64_t n=0;unsigned char got[20];if(hash_file(part,STEAM_CLOUD_MAX_FILE,&n,got,NULL)||n!=raw||memcmp(got,sha,20)){*failure=STEAM_CLOUD_E_DAMAGED;rc=STEAM_IO_PROTOCOL;goto done;}memcpy(verified,part,strlen(part)+1);}}
 rc=0;
 done:headers_free(&hs);wipe(host,sizeof(host));wipe(path,sizeof(path));return rc;
}
/* ================= apply helpers ================= */
typedef struct {SteamCloudPlan *p;const SteamCloudIo *io;SteamCloudOutcome *o;char backup[PATH],work[PATH];int have_backup;uint64_t done,total;} Apply;
static void progress(Apply *a,uint64_t n){a->done+=n;if(a->io->progress)a->io->progress(a->io->progress_ctx,a->done,a->total);}
typedef struct {char names[64][48];unsigned n;} Backups;
static int prune_visit(void *ctx,const char *name){
 Backups *s=ctx;size_t l=strlen(name);if(!l||l>=48||name[0]<'0'||name[0]>'9')return 0;for(size_t i=0;i<l;++i)if(!((name[i]>='0'&&name[i]<='9')||name[i]=='-'))return 0;
 if(s->n<64)memcpy(s->names[s->n++],name,l+1);return 0;
}
/* Order of a backup folder "<unix-ts>" or "<unix-ts>-<k>": by time, then k (bare = 0). */
static void backup_order(const char *name,unsigned long long *ts,unsigned long *k){*ts=strtoull(name,NULL,10);const char *d=strchr(name,'-');*k=d?strtoul(d+1,NULL,10)+1:0;}
static int cmp_backup(const void *x,const void *y){unsigned long long p,q;unsigned long r,t;backup_order(x,&p,&r);backup_order(y,&q,&t);if(p!=q)return p<q?-1:1;return r<t?-1:r>t;}
/* backup/<ts>[-k]: always newer than every folder already there, even within one second
 * (a reused bare name after pruning would sort as the oldest and be pruned first). */
static int backup_dir(Apply *a){
 if(a->have_backup)return 0;char root[PATH];if(join(root,sizeof(root),a->p->state_root,"backup")||make_dirs(a->p->state_root,"backup",0700))return -1;
 unsigned long long ts=(unsigned long long)time(NULL),last_ts=0;unsigned long next=0;Backups *s=memory_calloc(1,sizeof(*s));if(!s)return fail_errno(ENOMEM);
 if(list_dir(root,prune_visit,s)){int e=errno;memory_free(s);errno=e;return -1;}
 for(unsigned i=0;i<s->n;++i){unsigned long long t;unsigned long k;backup_order(s->names[i],&t,&k);if(t>last_ts){last_ts=t;next=k+1;}else if(t==last_ts&&k+1>next)next=k+1;}memory_free(s);
 if(last_ts>ts)ts=last_ts;else if(last_ts<ts)next=0; /* clock went back: stay after the newest */
 for(unsigned tries=0;tries<100;++tries,++next){char name[48];if(next)snprintf(name,sizeof(name),"%llu-%lu",ts,next-1);else snprintf(name,sizeof(name),"%llu",ts);
  if(join(a->backup,sizeof(a->backup),root,name))return -1;if(!mkdir(a->backup,0700)){a->have_backup=1;return 0;}if(errno!=EEXIST)return -1;}
 return fail_errno(EEXIST);
}
/* backup/<ts>/<side>/<game|prefix>/<rel> */
static int backup_target(Apply *a,const char *side,const Item *it,char *out,size_t cap){
 if(reserved_cloud_path(it->base,it->rel)||backup_dir(a))return -1;char rel[PATH];int n=snprintf(rel,sizeof(rel),"%s/%s/%s",side,it->base==BASE_GAME?"game":"prefix",it->rel);if(n<0||(size_t)n>=sizeof(rel))return fail_errno(ENAMETOOLONG);
 return parent_dirs(a->backup,rel,0700)||join(out,cap,a->backup,rel)?-1:0;
}
static int backup_local(Apply *a,const Item *it){
 char src[PATH],dst[PATH];if(base_path(a->p,it->base,it->rel,src,sizeof(src)))return -1;struct stat st;if(lstat(src,&st))return errno==ENOENT?0:-1;if(!S_ISREG(st.st_mode))return fail_errno(EEXIST);
 if(FAULT("backup")||backup_target(a,"local",it,dst,sizeof(dst))||install_file(src,dst,NULL,0,st.st_mtime>0?(uint64_t)st.st_mtime:0,0600,"backup-write"))return -1;++a->o->backed_up;return 0;
}
/* Keeps the newest STEAM_CLOUD_BACKUPS backup folders. */
static void prune_backups(const char *state){
 char root[PATH];if(join(root,sizeof(root),state,"backup"))return;Backups *s=memory_calloc(1,sizeof(*s));if(!s)return;
 if(!list_dir(root,prune_visit,s)&&s->n>STEAM_CLOUD_BACKUPS){qsort(s->names,s->n,48,cmp_backup);for(unsigned i=0;i+STEAM_CLOUD_BACKUPS<s->n;++i){char path[PATH];if(!join(path,sizeof(path),root,s->names[i]))(void)remove_tree(path);}}
 memory_free(s);
}
/* Closes a failed batch (EResult 2 = Fail). Sent even after a cancel: an open batch would
 * otherwise linger on Steam's side until it times out. */
static void fail_batch(const SteamCloudIo *io,uint32_t appid,uint64_t batch){
 unsigned char buf[48];SteamWriter w;sw_init(&w,buf,sizeof(buf));sw_var(&w,1,appid);sw_var(&w,2,batch);sw_var(&w,3,2);SteamSlice reply;int er=0;
 (void)io->rpc.call(io->rpc.ctx,"Cloud.CompleteAppUploadBatchBlocking#1",(SteamSlice){w.data,w.size},&reply,&er);
}
/* Upload body: the Cloud's explicit bytes, or a window [base, base+length) of the save file. */
typedef struct {int fd;const SteamCloudIo *io;uint64_t base,length;SteamSlice explicit;int has_explicit,local_failed;} Body;
/* A failed read of the save (shrunk, IO error) marks the body: a local fault, never retried as a network one. */
static int body_read(void *ctx,uint64_t offset,unsigned char *out,size_t n){
 Body *b=ctx;if(cancelled(b->io))return STEAM_IO_CANCELLED;uint64_t size=b->has_explicit?b->explicit.size:b->length;if(offset>size||n>size-offset)return STEAM_IO_ERROR;
 if(b->has_explicit){memcpy(out,b->explicit.data+offset,n);return 0;}
 if(FAULT("body-read")||lseek(b->fd,(off_t)(b->base+offset),SEEK_SET)<0||read_full(b->fd,out,n)!=(ssize_t)n){b->local_failed=1;return STEAM_IO_ERROR;}
 return 0;
}
/* ClientBeginFileUpload, every HTTP block (bounded retry), then an honest ClientCommitFileUpload. */
static int upload_file(Apply *a,const Item *it,uint64_t batch,int *failure,int *eresult){
 const SteamCloudIo *io=a->io;const SteamCloudPlan *p=a->p;unsigned char *buf=memory_alloc(NAME+128);if(!buf){*failure=STEAM_CLOUD_E_LOCAL_IO;return STEAM_IO_LIMIT;}SteamWriter w;sw_init(&w,buf,NAME+128);
 sw_var(&w,1,p->appid);sw_var(&w,2,it->lsize);sw_var(&w,3,it->lsize);sw_bytes(&w,4,it->lsha,20);sw_var(&w,5,it->ltime);sw_string(&w,6,it->name);sw_var(&w,10,0);sw_var(&w,13,batch);
 SteamSlice reply;int rc=rpc(io,"Cloud.ClientBeginFileUpload#1",&w,&reply,failure,eresult);if(rc){memory_free(buf);return rc;}
 char full[PATH];struct stat st;int fd=-1,transferred=1;unsigned blocks=0;uint64_t v;SteamReader r;sr_init(&r,reply);
 if(base_path(p,it->base,it->rel,full,sizeof(full))||(fd=open_regular(full,&st))<0||(uint64_t)st.st_size!=it->lsize){*failure=STEAM_CLOUD_E_LOCAL_CHANGED;transferred=0;}
 while(transferred&&sr_next(&r)>0){
  if(r.field==1){if(varint(&r,&v)){*failure=STEAM_CLOUD_E_PROTOCOL;transferred=0;}else if(v){*failure=STEAM_CLOUD_E_ENCRYPTED;transferred=0;}continue;}
  if(r.field!=2)continue;if(r.wire!=2||++blocks>STEAM_CLOUD_MAX_BLOCKS){*failure=STEAM_CLOUD_E_PROTOCOL;transferred=0;break;}
  Headers hs={0};char host[256]={0},path[4096]={0};uint64_t method=0,offset=0,length=0,https=0;Body body={fd,io,0,0,{0},0,0};int bad=0;SteamReader b;sr_init(&b,r.bytes);
  while(!bad&&sr_next(&b)>0){switch(b.field){
   case 1:if(b.wire!=2||b.bytes.size>=sizeof(host)||memchr(b.bytes.data,0,b.bytes.size))bad=1;else memcpy(host,b.bytes.data,b.bytes.size);break;
   case 2:if(b.wire!=2||b.bytes.size>=sizeof(path)||memchr(b.bytes.data,0,b.bytes.size))bad=1;else memcpy(path,b.bytes.data,b.bytes.size);break;
   case 3:bad=varint(&b,&https);break;case 4:bad=varint(&b,&method);break;case 5:bad=b.wire!=2||headers_add(&hs,b.bytes);break;
   case 6:bad=varint(&b,&offset);break;case 7:bad=varint(&b,&length);break;
   case 8:if(b.wire!=2||b.bytes.size>(4u<<20))bad=1;else{body.explicit=b.bytes;body.has_explicit=1;}break;default:break;}}
  if(bad||b.error||(method!=STEAM_CLOUD_HTTP_POST&&method!=STEAM_CLOUD_HTTP_PUT)||!valid_host(host)||!valid_url_path(path)||(!body.has_explicit&&(offset>it->lsize||length>it->lsize-offset))||
     headers_fit(&hs,host,body.has_explicit?body.explicit.size:length)){*failure=STEAM_CLOUD_E_PROTOCOL;transferred=0;}
  else{body.base=offset;body.length=length;int status=0;
   SteamCloudHttpRequest q={(int)method,https!=0,host,path,hs.h,hs.count,body.has_explicit?body.explicit.size:length,body_read,&body,1u<<20,NULL,NULL};
   for(unsigned attempt=1;;++attempt){status=0;
    rc=cancelled(io)?STEAM_IO_CANCELLED:FAULT("upload-block")?STEAM_IO_ERROR:io->http.send(io->http.ctx,&q,&status);
    if(!rc&&status>=200&&status<=299)break;
    if(rc!=STEAM_IO_CANCELLED)diag_emit(DIAG_CLOUD_FAILED,ST_BLOCK,rc?rc:status);   /* HTTP status or STEAM_IO_* only */
    if(body.local_failed){if(!rc)rc=STEAM_IO_ERROR;break;}
    if(attempt>=retry_attempts(rc)||!block_retryable(rc,status))break;
    if(block_pause(io,attempt,rc)){rc=STEAM_IO_CANCELLED;break;}}
   if(rc||status<200||status>299){*failure=rc==STEAM_IO_CANCELLED?STEAM_CLOUD_E_CANCELLED:body.local_failed?STEAM_CLOUD_E_LOCAL_CHANGED:STEAM_CLOUD_E_UPLOAD;transferred=0;}}
  headers_free(&hs);wipe(host,sizeof(host));wipe(path,sizeof(path));}
 if(transferred&&r.error){*failure=STEAM_CLOUD_E_PROTOCOL;transferred=0;}
 if(fd>=0)close(fd);rpc_forget(io);
 sw_init(&w,buf,NAME+128);sw_var(&w,1,transferred?1:0);sw_var(&w,2,p->appid);sw_bytes(&w,3,it->lsha,20);sw_string(&w,4,it->name);int cf=0;
 /* Sent even when the player cancelled mid-file: Steam must hear transfer_succeeded=false. */
 rc=FAULT("commit")?STEAM_IO_ERROR:rpc_call(io,"Cloud.ClientCommitFileUpload#1",&w,&reply,&cf,eresult,1);memory_free(buf);
 uint64_t committed=0;if(!rc&&sr_u64(reply,1,&committed)<0)rc=STEAM_IO_PROTOCOL;
 if(!transferred)return *failure==STEAM_CLOUD_E_CANCELLED?STEAM_IO_CANCELLED:STEAM_IO_ERROR;
 if(rc||!committed){*failure=cf==STEAM_CLOUD_E_CANCELLED?cf:STEAM_CLOUD_E_COMMIT;return rc?rc:STEAM_IO_PROTOCOL;}return 0;
}
static int delete_remote(const SteamCloudIo *io,const SteamCloudPlan *p,const Item *it,uint64_t batch,int *failure,int *eresult){
 unsigned char *buf=memory_alloc(NAME+64);if(!buf){*failure=STEAM_CLOUD_E_LOCAL_IO;return STEAM_IO_LIMIT;}SteamWriter w;sw_init(&w,buf,NAME+64);
 sw_var(&w,1,p->appid);sw_string(&w,2,it->name);sw_var(&w,3,1);sw_var(&w,4,batch);SteamSlice reply;int rc=rpc(io,"Cloud.ClientDeleteFile#1",&w,&reply,failure,eresult);memory_free(buf);return rc;
}
static int begin_batch(Apply *a,const int *act,uint64_t client,uint64_t *batch,uint64_t *change,int *failure,int *eresult){
 size_t need=128;for(size_t i=0;i<a->p->count;++i)if(act[i]==STEAM_CLOUD_UPLOAD||act[i]==STEAM_CLOUD_DELETE_REMOTE)need+=strlen(a->p->items[i].name)+8;
 if(need>STEAM_MESSAGE_LIMIT-4096){*failure=STEAM_CLOUD_E_TOO_LARGE;return STEAM_IO_LIMIT;}unsigned char *buf=memory_alloc(need);if(!buf){*failure=STEAM_CLOUD_E_LOCAL_IO;return STEAM_IO_LIMIT;}
 SteamWriter w;sw_init(&w,buf,need);sw_var(&w,1,a->p->appid);sw_string(&w,2,STEAM_CLOUD_MACHINE);
 for(size_t i=0;i<a->p->count;++i)if(act[i]==STEAM_CLOUD_UPLOAD)sw_string(&w,3,a->p->items[i].name);
 for(size_t i=0;i<a->p->count;++i)if(act[i]==STEAM_CLOUD_DELETE_REMOTE)sw_string(&w,4,a->p->items[i].name);
 sw_var(&w,5,client);sw_var(&w,6,0);SteamSlice reply;int rc=rpc(a->io,"Cloud.BeginAppUploadBatch#1",&w,&reply,failure,eresult);memory_free(buf);if(rc)return rc;
 *change=0;int has=sr_u64(reply,1,batch);if(has!=1||sr_u64(reply,4,change)<0){*failure=STEAM_CLOUD_E_PROTOCOL;return STEAM_IO_PROTOCOL;}return 0;
}
/* The local slot is still what the check saw (present with the same bytes, or still absent). */
static int local_unchanged(const SteamCloudPlan *p,const Item *it){
 char full[PATH];uint64_t n=0;unsigned char sha[20];if(base_path(p,it->base,it->rel,full,sizeof(full)))return 0;int h=hash_file(full,STEAM_CLOUD_MAX_FILE,&n,sha,NULL);
 return it->lp?h==0&&n==it->lsize&&!memcmp(sha,it->lsha,20):h==1;
}
static int apply_fail(Apply *a,int stage,int failure,int rc){a->o->failure=failure;diag_emit(DIAG_CLOUD_FAILED,stage,failure);return rc?rc:STEAM_IO_ERROR;}
int steam_cloud_apply(SteamCloudPlan *p,const SteamCloudLocation *loc,const SteamCloudIo *io,SteamCloudOutcome *o){
 SteamCloudOutcome scratch;if(!o)o=&scratch;memset(o,0,sizeof(*o));Apply a={.p=p,.io=io,.o=o};
 if(!p||!valid_location(loc)||!io||!io->rpc.call||!io->http.send||loc->appid!=p->appid||strcmp(loc->prefix_root,p->prefix_root)||strcmp(loc->state_root,p->state_root)||
    strcmp(loc->game_root&&is_dir(loc->game_root)?loc->game_root:"",p->game_root))return apply_fail(&a,ST_APPLY,STEAM_CLOUD_E_ARGUMENT,STEAM_IO_PROTOCOL);
 if(loc->steamid!=p->steamid)return apply_fail(&a,ST_APPLY,STEAM_CLOUD_E_ACCOUNT,STEAM_IO_PROTOCOL);
 if(p->status==STEAM_CLOUD_NONE||p->status==STEAM_CLOUD_UNSUPPORTED||p->applied)return apply_fail(&a,ST_APPLY,STEAM_CLOUD_E_NOT_READY,STEAM_IO_PROTOCOL); /* a plan is used once */
 int *act=p->count?memory_alloc(p->count*sizeof(int)):NULL;if(p->count&&!act)return apply_fail(&a,ST_APPLY,STEAM_CLOUD_E_LOCAL_IO,STEAM_IO_LIMIT);
 int remote=0;for(size_t i=0;i<p->count;++i){const Item *it=&p->items[i];int x=it->action;
  if(x==STEAM_CLOUD_CONFLICTED){if(p->resolution==STEAM_CLOUD_AUTOMATIC){memory_free(act);return apply_fail(&a,ST_APPLY,STEAM_CLOUD_E_NEEDS_CHOICE,STEAM_IO_PROTOCOL);}
   x=p->resolution==STEAM_CLOUD_KEEP_LOCAL?(it->lp?STEAM_CLOUD_UPLOAD:STEAM_CLOUD_DELETE_REMOTE):(it->cp?STEAM_CLOUD_DOWNLOAD:STEAM_CLOUD_DELETE_LOCAL);}
  act[i]=x;remote|=x==STEAM_CLOUD_UPLOAD||x==STEAM_CLOUD_DELETE_REMOTE;if(x==STEAM_CLOUD_DOWNLOAD)a.total+=it->csize;if(x==STEAM_CLOUD_UPLOAD)a.total+=it->lsize;}
 if(remote&&p->needs_account&&!p->confirmed){memory_free(act);return apply_fail(&a,ST_APPLY,STEAM_CLOUD_E_NEEDS_ACCOUNT,STEAM_IO_PROTOCOL);}
 int lock=lock_state(p->state_root),stage=ST_APPLY,f=0,rc=0,er=0;RemoteList list={0};Agreed *agreed=NULL;
 if(lock<0){f=errno==EBUSY?STEAM_CLOUD_E_BUSY:STEAM_CLOUD_E_STATE;rc=STEAM_IO_ERROR;goto done;}
 if(join(a.work,sizeof(a.work),p->state_root,"work")||remove_tree(a.work)||mkdir(a.work,0700)){f=STEAM_CLOUD_E_STATE;rc=STEAM_IO_ERROR;goto done;}
 diag_emit(DIAG_CLOUD_STAGE,ST_APPLY,0);
 rc=list_cloud(io,p->appid,&list,&f,&er);if(rc)goto done;if(list.change!=p->change){f=STEAM_CLOUD_E_CHANGED;rc=STEAM_IO_PROTOCOL;goto done;}list_free(&list);
 if(io->progress)io->progress(io->progress_ctx,0,a.total);
 stage=ST_DOWNLOADED;
 /* A save written locally after the check is never replaced or removed: check again first. */
 for(size_t i=0;i<p->count;++i)if((act[i]==STEAM_CLOUD_DOWNLOAD||act[i]==STEAM_CLOUD_DELETE_LOCAL)&&!local_unchanged(p,&p->items[i])){f=STEAM_CLOUD_E_LOCAL_CHANGED;rc=STEAM_IO_PROTOCOL;goto done;}
 for(size_t i=0;i<p->count;++i){const Item *it=&p->items[i];char got[PATH],target[PATH];if(act[i]!=STEAM_CLOUD_DOWNLOAD)continue;
  rc=fetch(io,p,it,a.work,got,&f,&er);if(rc)goto done;
  if(backup_local(&a,it)){f=STEAM_CLOUD_E_BACKUP;rc=STEAM_IO_ERROR;goto done;}
  const char *root=it->base==BASE_GAME?p->game_root:p->prefix_root;
  if(parent_dirs(root,it->rel,0755)||base_path(p,it->base,it->rel,target,sizeof(target))||install_file(got,target,it->csha,it->csize,it->ctime,0644,"save-write")){f=STEAM_CLOUD_E_LOCAL_IO;rc=STEAM_IO_ERROR;goto done;}
  (void)unlink(got);++o->downloaded;progress(&a,it->csize);if(FAULT("after-download")){f=STEAM_CLOUD_E_LOCAL_IO;rc=STEAM_IO_ERROR;goto done;}}
 for(size_t i=0;i<p->count;++i){const Item *it=&p->items[i];char target[PATH];if(act[i]!=STEAM_CLOUD_DELETE_LOCAL)continue;
  if(backup_local(&a,it)){f=STEAM_CLOUD_E_BACKUP;rc=STEAM_IO_ERROR;goto done;}if(base_path(p,it->base,it->rel,target,sizeof(target))||(unlink(target)&&errno!=ENOENT)){f=STEAM_CLOUD_E_LOCAL_IO;rc=STEAM_IO_ERROR;goto done;}
  sync_parent(target);++o->removed_local;}
 if(o->downloaded||o->removed_local)diag_emit(DIAG_CLOUD_STAGE,ST_DOWNLOADED,(int)(o->downloaded+o->removed_local));
 if(remote){stage=ST_UPLOADED;
  /* The files must still be what the check saw. */
  for(size_t i=0;i<p->count;++i)if(act[i]==STEAM_CLOUD_UPLOAD&&!local_unchanged(p,&p->items[i])){f=STEAM_CLOUD_E_LOCAL_CHANGED;rc=STEAM_IO_PROTOCOL;goto done;}
  /* Keep the Cloud copies this batch replaces or removes. */
  for(size_t i=0;i<p->count;++i){const Item *it=&p->items[i];if((act[i]!=STEAM_CLOUD_UPLOAD&&act[i]!=STEAM_CLOUD_DELETE_REMOTE)||!it->cp)continue;char got[PATH],dst[PATH];
   rc=fetch(io,p,it,a.work,got,&f,&er);if(rc)goto done;
   if(backup_target(&a,"cloud",it,dst,sizeof(dst))||install_file(got,dst,it->csha,it->csize,it->ctime,0600,"backup-write")){f=STEAM_CLOUD_E_BACKUP;rc=STEAM_IO_ERROR;goto done;}(void)unlink(got);++o->backed_up;}
  uint64_t client=0,batch=0,change=0;if(client_id(p->state_root,&client)){f=STEAM_CLOUD_E_STATE;rc=STEAM_IO_ERROR;goto done;}
  rc=begin_batch(&a,act,client,&batch,&change,&f,&er);if(rc)goto done;
  if(change&&change!=p->change+1){fail_batch(io,p->appid,batch);f=STEAM_CLOUD_E_CHANGED;rc=STEAM_IO_PROTOCOL;goto done;}
  for(size_t i=0;i<p->count;++i){const Item *it=&p->items[i];if(act[i]!=STEAM_CLOUD_UPLOAD)continue;rc=upload_file(&a,it,batch,&f,&er);if(rc){fail_batch(io,p->appid,batch);goto done;}++o->uploaded;progress(&a,it->lsize);}
  for(size_t i=0;i<p->count;++i){const Item *it=&p->items[i];if(act[i]!=STEAM_CLOUD_DELETE_REMOTE)continue;rc=delete_remote(io,p,it,batch,&f,&er);if(rc){fail_batch(io,p->appid,batch);goto done;}++o->removed_remote;}
  {int cf=0;rc=FAULT("complete")?STEAM_IO_ERROR:0;if(!rc){unsigned char buf[48];SteamWriter w;sw_init(&w,buf,sizeof(buf));sw_var(&w,1,p->appid);sw_var(&w,2,batch);sw_var(&w,3,1);SteamSlice reply;rc=rpc(io,"Cloud.CompleteAppUploadBatchBlocking#1",&w,&reply,&cf,&er);}
   if(rc){f=cf==STEAM_CLOUD_E_CANCELLED?cf:STEAM_CLOUD_E_COMMIT;goto done;}}
  diag_emit(DIAG_CLOUD_STAGE,ST_UPLOADED,(int)(o->uploaded+o->removed_remote));}
 /* The verified common state becomes the next baseline. */
 stage=ST_APPLIED;rc=list_cloud(io,p->appid,&list,&f,&er);if(rc)goto done;o->change_number=list.change;
 agreed=list.count?memory_alloc(list.count*sizeof(*agreed)):NULL;if(list.count&&!agreed){f=STEAM_CLOUD_E_LOCAL_IO;rc=STEAM_IO_LIMIT;goto done;}size_t n=0;
 for(size_t i=0;i<list.count;++i){const Remote *e=&list.files[i];char key[NAME],full[PATH];if(e->state||make_key(e->name,key,sizeof(key)))continue;Item *it=find_item(p,p->count,key);
  if(!it||it->action==STEAM_CLOUD_UNAVAILABLE||!it->rel||base_path(p,it->base,it->rel,full,sizeof(full)))continue;uint64_t size=0;unsigned char sha[20];
  if(!hash_file(full,STEAM_CLOUD_MAX_FILE,&size,sha,NULL)&&size==e->size&&!memcmp(sha,e->sha,20))agreed[n++]=(Agreed){e->name,e->size,e->sha};}
 if(baseline_save(p->state_root,p->account,list.change,p->uploaded||o->uploaded,agreed,n)){f=STEAM_CLOUD_E_STATE;rc=STEAM_IO_ERROR;goto done;}
 diag_emit(DIAG_CLOUD_STAGE,ST_APPLIED,(int)n);rc=0;f=0;p->applied=1;
 done:
 rpc_forget(io);memory_free(agreed);list_free(&list);memory_free(act);if(a.work[0])(void)remove_tree(a.work);if(a.have_backup)prune_backups(p->state_root);unlock_state(lock);
 if(rc){o->eresult=f==STEAM_CLOUD_E_REFUSED?er:0;if(o->eresult)diag_emit(DIAG_CLOUD_FAILED,ST_REFUSED,er);return apply_fail(&a,stage,f?f:STEAM_CLOUD_E_PROTOCOL,rc);}return 0;
}

/* ================= launch intent, adapters, messages ================= */
/* L2 (Playden #714): folders of the save rules before a launch. */
static int prepare_dir(const char *root,char *rel,unsigned *created){
 char path[PATH];size_t at;if(join(path,sizeof(path),root,""))return -1;at=strlen(path);
 {char t[PATH];size_t rl=strlen(rel);if(rl+2>sizeof(t))return fail_errno(ENAMETOOLONG);memcpy(t,rel,rl);t[rl]='/';t[rl+1]=0;
  fold_dirs(root,t);memcpy(rel,t,rl);}   /* an existing folder spelled differently is reused (same length, in place) */
 for(const char *p=rel;*p;){const char *e=strchr(p,'/');size_t n=e?(size_t)(e-p):strlen(p);
  if(at+n+2>=sizeof(path))return fail_errno(ENAMETOOLONG);if(at&&path[at-1]!='/')path[at++]='/';memcpy(path+at,p,n);at+=n;path[at]=0;
  struct stat st;
  if(lstat(path,&st)){if(errno!=ENOENT)return -1;if(mkdir(path,0777)){if(errno!=EEXIST)return -1;}else{(void)chmod(path,0777);++*created;}if(lstat(path,&st))return -1;}
  if(!S_ISDIR(st.st_mode))return fail_errno(ENOTDIR);
  p+=n+(e?1:0);}
 return 0;
}
int steam_cloud_prepare_folders(const SteamCloudLocation *loc,const SteamAppInstallInfo *info,unsigned *created){
 unsigned made=0;if(created)*created=0;
 if(!loc||!info||!loc->prefix_root||!is_dir(loc->prefix_root)||!loc->steamid)return fail_errno(EINVAL);
 if(!info->cloud_count&&!info->cloud_quota&&!info->cloud_max_files)return 0;   /* no "ufs": nothing Steam would create */
 Mapping *m=memory_calloc(1,sizeof(*m));if(!m)return fail_errno(ENOMEM);
 if(build_mapping(info,loc->appid,loc->steamid,loc->prefix_root,m)){int e=errno;memory_free(m);errno=e?e:EINVAL;return -1;}
 int game=loc->game_root&&*loc->game_root&&is_dir(loc->game_root);
 for(unsigned i=0;i<m->count;++i){Rule *r=&m->rule[i];
  if(!r->dir[0]||(r->base==BASE_GAME&&!game)||reserved_cloud_path(r->base,r->dir))continue;
  if(prepare_dir(r->base==BASE_GAME?loc->game_root:loc->prefix_root,r->dir,&made))diag_emit(DIAG_CLOUD_FAILED,ST_FOLDERS,errno>0&&errno<1000?errno:0);
 }
 if(made)diag_emit(DIAG_CLOUD_STAGE,ST_FOLDERS,(int)made);
 wipe(m,sizeof(*m));memory_free(m);if(created)*created=made;return 0;
}
int steam_cloud_launch_intent(const SteamCloudLocation *loc,const SteamCloudIo *io,uint32_t *pending,uint32_t *mask){
 if(pending)*pending=0;if(mask)*mask=0;int f=0;if(!valid_location(loc)||!io||!io->rpc.call)return failed(ST_INTENT,STEAM_CLOUD_E_ARGUMENT,NULL,STEAM_IO_PROTOCOL);
 uint64_t client=0;if(ensure_state(loc->state_root)||client_id(loc->state_root,&client))return failed(ST_INTENT,STEAM_CLOUD_E_STATE,NULL,STEAM_IO_ERROR);
 unsigned char buf[96];SteamWriter w;sw_init(&w,buf,sizeof(buf));sw_var(&w,1,loc->appid);sw_var(&w,2,client);sw_string(&w,3,STEAM_CLOUD_MACHINE);sw_var(&w,4,0);
 SteamSlice reply;int rc=rpc(io,"Cloud.SignalAppLaunchIntent#1",&w,&reply,&f,NULL);if(rc)return failed(ST_INTENT,f,NULL,rc);
 uint32_t count=0,bits=0;SteamReader r;sr_init(&r,reply);while(sr_next(&r)>0){if(r.field!=1)continue;uint64_t op=0;if(r.wire!=2||sr_u64(r.bytes,1,&op)<0){rc=STEAM_IO_PROTOCOL;break;}if(++count>1024){rc=STEAM_IO_PROTOCOL;break;}if(op<32)bits|=1u<<op;}
 if(r.error)rc=STEAM_IO_PROTOCOL;rpc_forget(io);if(rc)return failed(ST_INTENT,STEAM_CLOUD_E_PROTOCOL,NULL,rc);
 if(pending)*pending=count;if(mask)*mask=bits;diag_emit(DIAG_CLOUD_STAGE,ST_INTENT,(int)count);return 0;
}
static int cm_call(void *ctx,const char *method,SteamSlice request,SteamSlice *reply,int *eresult){return ctx?steam_cm_request(ctx,151,request,method,RPC_TIMEOUT_MS,reply,eresult):STEAM_IO_PROTOCOL;}
static void cm_forget(void *ctx){if(ctx)steam_cm_forget_reply(ctx);}
void steam_cloud_rpc_cm(SteamCloudRpc *rpc_out,SteamCM *cm){if(rpc_out)*rpc_out=(SteamCloudRpc){cm_call,cm_forget,cm};}
int steam_cloud_rpc_native(SteamCloudRpc *rpc_out,SteamNative *s,uint64_t *steamid){
 if(!rpc_out||!s||s->status.state!=3||s->logged_on!=1||!s->cm||!s->steamid)return STEAM_IO_PROTOCOL;steam_cloud_rpc_cm(rpc_out,s->cm);if(steamid)*steamid=s->steamid;return 0;
}
unsigned steam_cloud_status_key(int status){
 switch(status){case STEAM_CLOUD_NONE:return I18N_MOD_CLOUD_STATUS_NONE;case STEAM_CLOUD_UNSUPPORTED:return I18N_MOD_CLOUD_STATUS_UNSUPPORTED;
  case STEAM_CLOUD_UP_TO_DATE:return I18N_MOD_CLOUD_STATUS_UP_TO_DATE;case STEAM_CLOUD_READY:return I18N_MOD_CLOUD_STATUS_READY;
  case STEAM_CLOUD_CONFLICT:return I18N_MOD_CLOUD_STATUS_CONFLICT;case STEAM_CLOUD_NEEDS_ACCOUNT:return I18N_MOD_CLOUD_STATUS_NEEDS_ACCOUNT;
  default:return I18N_MOD_CLOUD_STATUS_UNKNOWN;}
}
unsigned steam_cloud_failure_key(int failure){
 static const unsigned short M[STEAM_CLOUD_E_COUNT]={I18N_MOD_CLOUD_FAILURE_OK,I18N_MOD_CLOUD_FAILURE_ARGUMENT,I18N_MOD_CLOUD_FAILURE_TRANSPORT,I18N_MOD_CLOUD_FAILURE_REFUSED,
  I18N_MOD_CLOUD_FAILURE_PROTOCOL,I18N_MOD_CLOUD_FAILURE_LOCATION,I18N_MOD_CLOUD_FAILURE_TOO_LARGE,I18N_MOD_CLOUD_FAILURE_LOCAL_IO,
  I18N_MOD_CLOUD_FAILURE_CHANGED,I18N_MOD_CLOUD_FAILURE_LOCAL_CHANGED,I18N_MOD_CLOUD_FAILURE_DOWNLOAD,
  I18N_MOD_CLOUD_FAILURE_DAMAGED,I18N_MOD_CLOUD_FAILURE_UPLOAD,I18N_MOD_CLOUD_FAILURE_COMMIT,I18N_MOD_CLOUD_FAILURE_ENCRYPTED,
  I18N_MOD_CLOUD_FAILURE_NEEDS_CHOICE,I18N_MOD_CLOUD_FAILURE_NEEDS_ACCOUNT,I18N_MOD_CLOUD_FAILURE_ACCOUNT,I18N_MOD_CLOUD_FAILURE_BACKUP,
  I18N_MOD_CLOUD_FAILURE_STATE,I18N_MOD_CLOUD_FAILURE_CANCELLED,I18N_MOD_CLOUD_FAILURE_BUSY,I18N_MOD_CLOUD_FAILURE_MAPPING,I18N_MOD_CLOUD_FAILURE_NOT_READY};
 return failure>=0&&failure<STEAM_CLOUD_E_COUNT?M[failure]:I18N_MOD_CLOUD_FAILURE_UNKNOWN;
}
const char *steam_cloud_status_message(int status){return i18n_text(steam_cloud_status_key(status));}
const char *steam_cloud_failure_message(int failure){return i18n_text(steam_cloud_failure_key(failure));}
