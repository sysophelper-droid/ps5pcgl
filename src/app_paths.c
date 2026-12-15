/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(storage): Console paths and the private root, migration to /data and the rebrand move | Ścieżki konsoli i katalog prywatny, migracja do /data i przeniesienie po rebrandingu */
#include "app_paths.h"
#include "game_id.h"
#include "diagnostics.h"
#include "memory_budget.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* Migration of the private store /download0/ps5steam -> /data/ps5pcgamelauncher.
 * Copy into <data>.migrating (resumable: verified files are reused), verify
 * every file byte-for-byte against the source, write the root marker last,
 * rename the staging directory into place, then remove the legacy copy.
 * A crash at any point leaves either the untouched legacy store (still the
 * active root) or a complete, marked /data root. Never follows links. */

enum { BUFFER=64*1024, DEPTH=4, MARKER_SIZE=64 };
static char legacy_root[APP_PATHS_MAX]=APP_PATHS_LEGACY_ROOT,data_root[APP_PATHS_MAX]=APP_PATHS_DATA_ROOT;
static char homebrew_root[APP_PATHS_MAX]=APP_PATHS_HOMEBREW,prospero_root[APP_PATHS_MAX]=APP_PATHS_PROSPERO;
static char legacy_pw[APP_PATHS_MAX]=APP_PATHS_PROSPERO,private_package[APP_PATHS_MAX],runtime_word[sizeof(APP_PATHS_RUNTIME_ROOT)+64];
static int pw_blocked,pw_selected;
static void reset_runtime(void)
{
    memcpy(prospero_root,legacy_pw,sizeof(prospero_root));private_package[0]=runtime_word[0]=0;pw_blocked=pw_selected=0;
}
const char *app_paths_private_runtime(void){return runtime_word[0]?runtime_word:NULL;}
static char app0_root[APP_PATHS_MAX]="/app0";
/* Item 67: the pre-rebrand /data root ("" = none) and the runtime bundle in use ("" = <data root>-runtime). */
static char old_data_root[APP_PATHS_MAX]=APP_PATHS_OLD_DATA_ROOT,shared_root[APP_PATHS_MAX]="";
static char active_root[APP_PATHS_MAX]=APP_PATHS_LEGACY_ROOT;
static int active_kind=APP_ROOT_LEGACY;

#ifdef APP_PATHS_TEST
static unsigned fail_at,checkpoints;static int fail_errno;
static int space_override;static uint64_t space_bytes;
void app_paths_fail_at_for_test(unsigned checkpoint,int error){fail_at=checkpoint;fail_errno=error;checkpoints=0;}
void app_paths_free_bytes_for_test(int enabled,uint64_t bytes){space_override=enabled;space_bytes=bytes;}
static int checkpoint(void){if(fail_at&&++checkpoints==fail_at){errno=fail_errno?fail_errno:EIO;return -1;}return 0;}
#else
#define checkpoint() 0
#endif

static int copy_text(char *out,size_t capacity,const char *text)
{
    size_t n=text?strlen(text):0;
    if(!text||!n||text[0]!='/'||n>=capacity){errno=text&&n>=capacity?ENAMETOOLONG:EINVAL;return -1;}
    memcpy(out,text,n+1);while(n>1&&out[n-1]=='/') out[--n]=0;return 0;
}
void app_paths_set_roots_for_test(const char *legacy,const char *data,const char *homebrew,const char *prospero,const char *app0)
{
    if(legacy) (void)copy_text(legacy_root,sizeof(legacy_root),legacy);
    if(data) (void)copy_text(data_root,sizeof(data_root),data);
    if(homebrew) (void)copy_text(homebrew_root,sizeof(homebrew_root),homebrew);
    if(prospero) (void)copy_text(legacy_pw,sizeof(legacy_pw),prospero);
    reset_runtime();
    if(app0) (void)copy_text(app0_root,sizeof(app0_root),app0);
    if(data){old_data_root[0]=0;shared_root[0]=0;}
    memcpy(active_root,legacy_root,sizeof(active_root));active_kind=APP_ROOT_LEGACY;
}
void app_paths_set_old_root_for_test(const char *old_data){if(!old_data||copy_text(old_data_root,sizeof(old_data_root),old_data))old_data_root[0]=0;}
const char *app_paths_private_root(void){return active_root;}
int app_paths_root_kind(void){return active_kind;}

static int format(char *out,size_t capacity,const char *fmt,const char *a,const char *b,uint32_t appid)
{
    if(!out||!capacity){errno=EINVAL;return -1;}
    int n=b?snprintf(out,capacity,fmt,a,b):appid?snprintf(out,capacity,fmt,a,appid):snprintf(out,capacity,fmt,a);
    if(n<0||(size_t)n>=capacity){out[0]=0;errno=ENAMETOOLONG;return -1;}return 0;
}
static int safe_component(const char *s)
{
    if(!s||!s[0]||strlen(s)>64||s[0]=='.') return 0;
    for(const char *p=s;*p;++p) if(!((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z')||(*p>='0'&&*p<='9')||*p=='-'||*p=='_'||*p=='.')) return 0;
    return !strstr(s,"..");
}
int app_paths_runtime_valid(const char *dir)
{
    size_t n=sizeof(APP_PATHS_RUNTIME_ROOT)-1;
    if(!dir||strncmp(dir,APP_PATHS_RUNTIME_ROOT,n))return 0;
    const char *part=dir+n;
    if(!part[0]||!strcmp(part,".")||!strcmp(part,".."))return 0;
    size_t i=0;
    while(part[i]&&i<64&&strchr("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-",part[i]))++i;
    return !part[i];
}
static int mount_path(const char *s)
{
    if(!s||s[0]!='/'||strlen(s)>256||strstr(s,"/.")||strstr(s,"//")) return 0;
    for(const char *p=s;*p;++p) if(!((*p>='a'&&*p<='z')||(*p>='0'&&*p<='9')||*p=='/'||*p=='-'||*p=='_')) return 0;
    return s[1]!=0 && s[strlen(s)-1]!='/';
}
int app_paths_build(AppPath which,uint32_t appid,const char *arg,char *out,size_t capacity)
{
    /* Per-game names are "<provider key>-<local>" (game_id.h): steam-<appid> exactly as before, epic-<n>, ... */
    const int needs_appid=which==APP_PATH_GAME_PROFILE||which==APP_PATH_GAME||which==APP_PATH_PW_PROFILE||which==APP_PATH_PW_PREFIX;
    char stem[GAME_ID_STEM_MAX];
    if(!out||!capacity||(unsigned)which>=APP_PATH_COUNT||(needs_appid&&game_id_stem(appid,stem,sizeof(stem))<0)){errno=EINVAL;if(out&&capacity)out[0]=0;return -1;}
    out[0]=0;
    if(pw_blocked&&(which==APP_PATH_RUNTIME_APP||(which>=APP_PATH_PW_PROFILES&&which<=APP_PATH_PW_LOGS)||
                    (which>=APP_PATH_PW_BASE&&which<=APP_PATH_PW_STATE))){errno=pw_blocked;return -1;}
    switch(which) {
    case APP_PATH_PRIVATE_ROOT: return format(out,capacity,"%s",active_root,NULL,0);
    case APP_PATH_GAME_PROFILES: return format(out,capacity,"%s/profiles",active_root,NULL,0);
    case APP_PATH_GAME_PROFILE: return format(out,capacity,"%s/profiles/%s.bin",active_root,stem,0);
    case APP_PATH_CLOUD: return format(out,capacity,"%s/cloud",active_root,NULL,0);
    case APP_PATH_LOCAL: return format(out,capacity,"%s/local",active_root,NULL,0);
    case APP_PATH_LAUNCH: return format(out,capacity,"%s/launch",active_root,NULL,0);
    case APP_PATH_RUNTIME: return shared_root[0]?format(out,capacity,"%s/runtime",shared_root,NULL,0):format(out,capacity,"%s" APP_PATHS_SHARED_SUFFIX "/runtime",data_root,NULL,0);
    case APP_PATH_TEMPLATE:
        if(!safe_component(arg)){errno=EINVAL;return -1;}
        return shared_root[0]?format(out,capacity,"%s/runtime/template/%s",shared_root,arg,0):format(out,capacity,"%s" APP_PATHS_SHARED_SUFFIX "/runtime/template/%s",data_root,arg,0);
    case APP_PATH_GBE:
        if(!safe_component(arg)){errno=EINVAL;return -1;}
        return shared_root[0]?format(out,capacity,"%s/runtime/gbe/%s",shared_root,arg,0):format(out,capacity,"%s" APP_PATHS_SHARED_SUFFIX "/runtime/gbe/%s",data_root,arg,0);
    case APP_PATH_GAMES:
        if(!mount_path(arg)){errno=EINVAL;return -1;}
        return format(out,capacity,"%s/" APP_PATHS_NAME "/games",arg,NULL,0);
    case APP_PATH_GAME:
        if(!mount_path(arg)){errno=EINVAL;return -1;}
        return format(out,capacity,"%s/" APP_PATHS_NAME "/games/%s",arg,stem,0);
    case APP_PATH_RUNTIME_PRIVATE:
        if(!safe_component(arg)||strlen(arg)>61){errno=EINVAL;return -1;}
        return format(out,capacity,"%s" APP_PATHS_SHARED_SUFFIX "/pw-%s",data_root,arg,0);
    case APP_PATH_RUNTIME_APP:
        if(private_package[0]) return format(out,capacity,"%s",private_package,NULL,0);
        return format(out,capacity,"%s/" APP_PATHS_RUNTIME_TITLE_ID,homebrew_root,NULL,0);
    case APP_PATH_PW_PROFILES: return format(out,capacity,"%s/profiles",prospero_root,NULL,0);
    case APP_PATH_PW_PROFILE: return format(out,capacity,"%s/profiles/%s.profile",prospero_root,stem,0);
    case APP_PATH_PW_LIST: return format(out,capacity,"%s/profiles/profiles.lst",prospero_root,NULL,0);
    case APP_PATH_PW_INPUT: return format(out,capacity,"%s/input",prospero_root,NULL,0);
    case APP_PATH_PW_PREFIXES: return format(out,capacity,"%s/prefixes",prospero_root,NULL,0);
    case APP_PATH_PW_PREFIX:
        if(app_paths_prefix_safe(appid))return -1;
        return format(out,capacity,"%s/prefixes/%s",prospero_root,stem,0);
    case APP_PATH_PW_LOGS: return format(out,capacity,"%s/logs",prospero_root,NULL,0);
    case APP_PATH_PW_BASE: return format(out,capacity,"%s/base",prospero_root,NULL,0);
    case APP_PATH_PW_REDIST: return format(out,capacity,"%s/redist/windows",prospero_root,NULL,0);
    case APP_PATH_PW_STATE: return format(out,capacity,"%s/state",prospero_root,NULL,0);
    case APP_PATH_HOMEBREW: return format(out,capacity,"%s",homebrew_root,NULL,0);
    default: errno=EINVAL;return -1;
    }
}

int app_paths_app0(char *out,size_t capacity)
{
    const char *roots[2]={app0_root,APP_PATHS_SANDBOX_APP0};
    for(unsigned i=0;i<2;++i) {
        struct stat st;
        if(!stat(roots[i],&st)&&S_ISDIR(st.st_mode)) return format(out,capacity,"%s",roots[i],NULL,0);
    }
    if(out&&capacity) out[0]=0;
    errno=ENOENT;return -1;
}

#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
int sceKernelDlsym(int handle,const char *symbol,void **address);
typedef int (*FsQuery)(int,void *);
/* libkernel exports the system call as _fstatfs; fstatfs/statfs live only in
 * libkernel_sys, whose imports stay empty in an app process (PC5, Playden). */
static FsQuery resolve_fstatfs(void)
{
    static FsQuery query;static int attempted;
    if(!attempted) {
        void *symbol=NULL;attempted=1;
        int (*volatile lookup)(int,const char *,void **)=sceKernelDlsym;
        if(lookup && !lookup(0x2001,"_fstatfs",&symbol)) query=(FsQuery)symbol;
    }
    return query;
}
#endif
int app_paths_free_bytes_fd(int fd,uint64_t *bytes)
{
    if(fd<0||!bytes){errno=EINVAL;return -1;}
#ifdef APP_PATHS_TEST
    if(space_override){*bytes=space_bytes;return 0;}
#endif
    /* Room to spare: the kernel's statfs may be larger than the SDK's. */
    union {struct statfs st;uint64_t room[512];} answer;memset(&answer,0,sizeof(answer));
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
    FsQuery query=resolve_fstatfs();
    if(!query){errno=ENOSYS;return -1;}
    if(query(fd,&answer.st)) return -1;
#else
    if(fstatfs(fd,&answer.st)) return -1;
#endif
    uint64_t unit=(uint64_t)answer.st.f_bsize;int64_t available=(int64_t)answer.st.f_bavail;
    if(available<0) available=0;
    if(!unit||unit>(1u<<30)||(uint64_t)available>UINT64_MAX/unit){errno=EOVERFLOW;return -1;}
    *bytes=(uint64_t)available*unit;return 0;
}
#ifdef APP_PATHS_TEST
static const char *fs_name_override;
void app_paths_fs_name_for_test(const char *name){fs_name_override=name;}
#endif
#ifdef APP_PATHS_TEST
/* "name" for every path, or "PATH=name|PATH=name..." (the longest PATH that prefixes the path; none: the real statfs). */
static int fs_name_test(const char *path,char *out,size_t capacity)
{
    if(!fs_name_override) return 1;
    if(!strchr(fs_name_override,'=')){if(!fs_name_override[0]){errno=EIO;return -1;}snprintf(out,capacity,"%s",fs_name_override);return 0;}
    size_t best=0;const char *name=NULL,*q=fs_name_override;size_t name_len=0;
    while(*q){
        const char *eq=strchr(q,'='),*bar=strchr(q,'|');if(!eq) break;if(!bar) bar=q+strlen(q);
        size_t k=(size_t)(eq-q);
        if(k>best&&!strncmp(path,q,k)&&(path[k]==0||path[k]=='/')){best=k;name=eq+1;name_len=(size_t)(bar-eq-1);}
        q=*bar?bar+1:bar;
    }
    if(!name) return 1;
    if(!name_len){errno=EIO;return -1;}
    if(name_len>=capacity) name_len=capacity-1;
    memcpy(out,name,name_len);out[name_len]=0;return 0;
}
#endif
static int fs_name_fd(int fd,char *out,size_t capacity)
{
    union {struct statfs st;uint64_t room[512];} answer;memset(&answer,0,sizeof(answer));
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
    FsQuery query=resolve_fstatfs();
    if(!query){errno=ENOSYS;return -1;}
    if(query(fd,&answer.st)) return -1;
#else
    if(fstatfs(fd,&answer.st)) return -1;
#endif
    size_t n=0;while(n<sizeof(answer.st.f_fstypename)&&answer.st.f_fstypename[n]) ++n;   /* never past the field */
    if(n>=capacity) n=capacity-1;
    memcpy(out,answer.st.f_fstypename,n);out[n]=0;return 0;
}
int app_paths_fs_name(const char *path,char *out,size_t capacity)
{
    char probe[APP_PATHS_MAX];
    if(!out||!capacity){errno=EINVAL;return -1;}
    out[0]=0;
    if(copy_text(probe,sizeof(probe),path)) return -1;
#ifdef APP_PATHS_TEST
    {int t=fs_name_test(path,out,capacity);if(t<=0) return t;}
#endif
    for(;;) {
        int fd=open(probe,O_RDONLY|O_DIRECTORY);
        if(fd>=0) {int rc=fs_name_fd(fd,out,capacity),error=errno;close(fd);errno=error;return rc;}
        if(errno!=ENOENT) return -1;
        char *slash=strrchr(probe,'/');
        if(!slash||slash==probe) return -1;
        *slash=0;
    }
}
int app_paths_fs_class(const char *name)
{
    static const struct {const char *name;int fs;} known[]={{"bfs",APP_FS_BFS},{"nullfs",APP_FS_NULLFS},{"exfat",APP_FS_EXFAT},
        {"exfatfs",APP_FS_EXFAT},{"ufs",APP_FS_UFS},{"msdosfs",APP_FS_MSDOSFS},{"tmpfs",APP_FS_TMPFS},{"pfs",APP_FS_PFS},{"unionfs",APP_FS_UNIONFS}};
    if(!name||!name[0]) return APP_FS_UNKNOWN;
    for(size_t i=0;i<sizeof(known)/sizeof(known[0]);++i) if(!strcmp(name,known[i].name)) return known[i].fs;
    return APP_FS_OTHER;
}
int app_paths_fs_class_of(const char *path)
{
    char name[32];
    return path&&!app_paths_fs_name(path,name,sizeof(name))?app_paths_fs_class(name):APP_FS_UNKNOWN;
}
int app_paths_free_bytes(const char *path,uint64_t *bytes)
{
    char probe[APP_PATHS_MAX];
    if(!bytes){errno=EINVAL;return -1;}
    if(copy_text(probe,sizeof(probe),path)) return -1;
    for(;;) {
        int fd=open(probe,O_RDONLY|O_DIRECTORY);
        if(fd>=0) {int rc=app_paths_free_bytes_fd(fd,bytes),error=errno;close(fd);errno=error;return rc;}
        /* Only a missing destination falls back to its parent. */
        if(errno!=ENOENT) return -1;
        char *slash=strrchr(probe,'/');
        if(!slash||slash==probe) return -1;
        *slash=0;
    }
}

int app_paths_mkdirs(const char *path,unsigned mode)
{
    char p[APP_PATHS_MAX];
    if(copy_text(p,sizeof(p),path)) return -1;
    for(char *s=p+1;;++s) {
        if(*s=='/'||!*s) {
            char saved=*s;*s=0;struct stat st;
            if(stat(p,&st)) {
                /* Created here: the exact mode (0777 for the folders the
                 * runtime title writes into), not mode & ~umask. */
                if(errno!=ENOENT) return -1;
                if(mkdir(p,(mode_t)mode)) {if(errno!=EEXIST) return -1;}
                else if(chmod(p,(mode_t)mode)) return -1;
            } else if(!S_ISDIR(st.st_mode)) {errno=ENOTDIR;return -1;}
            *s=saved;
            if(!saved) break;
        }
    }
    return 0;
}

#if (defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP) || defined(APP_PATHS_TEST)
/* One FreeBSD 11 dirent record (u32 fileno, u16 reclen, u8 type, u8 namlen,
 * name) at *at: 1 name copied, 0 skipped (deleted/empty), -1 malformed (EINVAL). */
static int dirent_record(const unsigned char *buffer,size_t used,size_t *at,char name[256],unsigned *type)
{
    const unsigned char *r=buffer+*at;size_t left=used-*at;
    if(left<8){errno=EINVAL;return -1;}
    unsigned reclen=(unsigned)r[4]|(unsigned)r[5]<<8,namlen=r[7];
    uint32_t fileno=(uint32_t)r[0]|(uint32_t)r[1]<<8|(uint32_t)r[2]<<16|(uint32_t)r[3]<<24;
    if(reclen<8||reclen>left||namlen+8u>reclen){errno=EINVAL;return -1;}
    *at+=reclen;
    if(!fileno||!namlen||memchr(r+8,0,namlen)) return 0;
    memcpy(name,r+8,namlen);name[namlen]=0;
    if(type)*type=r[6];
    return 1;
}
#ifdef APP_PATHS_TEST
int app_paths_dirents_for_test(const unsigned char *buffer,size_t used,char names[][256],unsigned capacity)
{
    unsigned count=0;
    for(size_t at=0;at<used;) {
        int rc=dirent_record(buffer,used,&at,count<capacity?names[count]:names[capacity-1],NULL);
        if(rc<0) return -1;
        if(rc&&count<capacity) ++count;
    }
    return (int)count;
}
#endif
#endif
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
int getdents(int fd,char *buffer,int size);
enum { DIRENT_BUFFER=64*1024 };
struct AppDir {int fd;size_t used,at;unsigned char *buffer;char name[256];};
AppDir *app_dir_open(const char *path)
{
    AppDir *d=path?memory_calloc(1,sizeof(*d)):NULL;
    if(!d){if(path)errno=ENOMEM;else errno=EINVAL;return NULL;}
    d->fd=open(path,O_RDONLY|O_DIRECTORY);
    if(d->fd<0||!(d->buffer=memory_alloc(DIRENT_BUFFER))){int error=errno;if(d->fd>=0)close(d->fd);memory_free(d);errno=error;return NULL;}
    return d;
}
const char *app_dir_next(AppDir *d,unsigned *type)
{
    if(!d){errno=EINVAL;return NULL;}
    for(;;) {
        if(d->at>=d->used) {
            int got=getdents(d->fd,(char *)d->buffer,DIRENT_BUFFER);
            if(got<0) return NULL;
            if(!got){errno=0;return NULL;}
            d->used=(size_t)got;d->at=0;
        }
        int rc=dirent_record(d->buffer,d->used,&d->at,d->name,type);
        if(rc<0) return NULL;
        if(rc) return d->name;
    }
}
int app_dir_fd(AppDir *d){if(!d){errno=EINVAL;return -1;}return d->fd;}
void app_dir_close(AppDir *d)
{
    if(!d) return;
    int error=errno;close(d->fd);memory_free(d->buffer);memory_free(d);errno=error;
}
#else
#include <dirent.h>
struct AppDir {DIR *dir;char name[256];};
AppDir *app_dir_open(const char *path)
{
    AppDir *d=path?memory_calloc(1,sizeof(*d)):NULL;
    if(!d){if(path)errno=ENOMEM;else errno=EINVAL;return NULL;}
    if(!(d->dir=opendir(path))){int error=errno;memory_free(d);errno=error;return NULL;}
    return d;
}
int app_dir_fd(AppDir *d){if(!d){errno=EINVAL;return -1;}return dirfd(d->dir);}
const char *app_dir_next(AppDir *d,unsigned *type)
{
    if(!d){errno=EINVAL;return NULL;}
    errno=0;struct dirent *e=readdir(d->dir);
    if(!e) return NULL;
    size_t n=strlen(e->d_name);if(n>=sizeof(d->name)) n=sizeof(d->name)-1;
    memcpy(d->name,e->d_name,n);d->name[n]=0;
    if(type)*type=e->d_type;
    return d->name;
}
void app_dir_close(AppDir *d)
{
    if(!d) return;
    int error=errno;closedir(d->dir);memory_free(d);errno=error;
}
#endif

static uint32_t crc32(const unsigned char *p,size_t n)
{
    uint32_t c=0xffffffffu;
    for(size_t i=0;i<n;++i){c^=p[i];for(int k=0;k<8;++k)c=(c>>1)^(0xedb88320u&(0u-(c&1u)));}
    return ~c;
}
static void put(unsigned char *p,uint64_t v,unsigned n){for(unsigned i=0;i<n;++i)p[i]=(unsigned char)(v>>(8*i));}
static uint64_t get(const unsigned char *p,unsigned n){uint64_t v=0;for(unsigned i=0;i<n;++i)v|=(uint64_t)p[i]<<(8*i);return v;}
static int join(char *out,const char *a,const char *b)
{
    int n=snprintf(out,APP_PATHS_MAX,"%s/%s",a,b);
    if(n<0||n>=APP_PATHS_MAX){errno=ENAMETOOLONG;return -1;}return 0;
}
/* Names our stores create: [a-z0-9._-], 1..80 bytes, not starting with '.'. */
static int store_name(const char *s)
{
    size_t n=strlen(s);
    if(!n||n>80||s[0]=='.') return 0;
    for(const char *p=s;*p;++p) if(!((*p>='a'&&*p<='z')||(*p>='0'&&*p<='9')||*p=='-'||*p=='_'||*p=='.')) return 0;
    return 1;
}
static int transient_name(const char *s)
{
    size_t n=strlen(s);
    return (n>4&&!strcmp(s+n-4,".tmp"))||(n>5&&!strcmp(s+n-5,".lock"));
}
static int write_all(int fd,const unsigned char *p,size_t n)
{
    while(n){ssize_t w=write(fd,p,n);if(w<0&&errno==EINTR)continue;if(w<=0){if(!w)errno=EIO;return -1;}p+=w;n-=(size_t)w;}
    return 0;
}
static ssize_t read_full(int fd,unsigned char *p,size_t n)
{
    size_t at=0;
    while(at<n){ssize_t r=read(fd,p+at,n-at);if(r<0&&errno==EINTR)continue;if(r<0)return -1;if(!r)break;at+=(size_t)r;}
    return (ssize_t)at;
}
static int fsync_path(const char *path)
{
    int fd=open(path,O_RDONLY|O_DIRECTORY);if(fd<0) return -1;
    int rc=fsync(fd),error=errno;close(fd);errno=error;return rc;
}
static int parent_of(const char *path,char *out)
{
    if(copy_text(out,APP_PATHS_MAX,path)) return -1;
    char *slash=strrchr(out,'/');if(!slash){errno=EINVAL;return -1;}
    if(slash==out) slash[1]=0; else *slash=0;return 0;
}

typedef struct {
    unsigned char *buffer;   /* BUFFER bytes: halves compare source vs copy */
    AppPathsReport *report;
    uint64_t planned_bytes;uint32_t planned_files;
} Migration;

/* Equal size and bytes; 1 equal, 0 different/absent, -1 IO. */
static int same_content(Migration *m,const char *a,const char *b,uint64_t size)
{
    int fa=open(a,O_RDONLY|O_NOFOLLOW),fb=open(b,O_RDONLY|O_NOFOLLOW),rc=-1;
    struct stat sa,sb;
    if(fa<0||fb<0){if(fb<0&&errno==ENOENT)rc=0;goto done;}
    if(fstat(fa,&sa)||fstat(fb,&sb)) goto done;
    if(!S_ISREG(sb.st_mode)||(uint64_t)sb.st_size!=size||(uint64_t)sa.st_size!=size){rc=0;goto done;}
    unsigned char *x=m->buffer,*y=m->buffer+BUFFER/2;
    for(;;) {
        ssize_t na=read_full(fa,x,BUFFER/2),nb=read_full(fb,y,BUFFER/2);
        if(na<0||nb<0) goto done;
        if(na!=nb||memcmp(x,y,(size_t)na)){rc=0;goto done;}
        if(!na){rc=1;break;}
    }
    done:{int error=errno;if(fa>=0)close(fa);if(fb>=0)close(fb);errno=error;}
    return rc;
}
static int copy_file(Migration *m,const char *from,const char *dir,const char *name,const struct stat *source)
{
    char target[APP_PATHS_MAX],part[APP_PATHS_MAX];
    if(join(target,dir,name)||join(part,dir,".mig-part")) return -1;
    uint64_t size=(uint64_t)source->st_size;
    int same=same_content(m,from,target,size);
    if(same<0) return -1;
    if(same){m->report->reused++;m->report->files++;m->report->bytes+=size;return 0;}
    int in=open(from,O_RDONLY|O_NOFOLLOW),out=-1,rc=-1;
    struct stat st;
    if(in<0||fstat(in,&st)) goto done;
    if(!S_ISREG(st.st_mode)||(uint64_t)st.st_size!=size){errno=EIO;goto done;}
    out=open(part,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0600);
    if(out<0||fchmod(out,0600)||checkpoint()) goto done;
    for(uint64_t copied=0;;) {
        ssize_t n=read_full(in,m->buffer,BUFFER);
        if(n<0) goto done;
        if(!n) {if(copied!=size){errno=EIO;goto done;}break;}
        copied+=(uint64_t)n;
        if(copied>size){errno=EIO;goto done;}
        if(write_all(out,m->buffer,(size_t)n)||checkpoint()) goto done;
    }
    if(fsync(out)||close(out)){out=-1;goto done;}
    out=-1;
    if(checkpoint()) goto done;
    /* Verify the staged bytes against the source before publishing the name. */
    same=same_content(m,from,part,size);
    if(same<=0){if(!same)errno=EIO;goto done;}
    if(rename(part,target)||checkpoint()) goto done;
    m->report->files++;m->report->bytes+=size;rc=0;
    done:{int error=errno;if(in>=0)close(in);if(out>=0)close(out);if(rc)(void)unlink(part);errno=error;}
    return rc;
}

/* "<root>/local": the player's game folders (docs/LOCAL_GAMES.md), never ours to copy or delete (a game is larger than the
 * migration limits, its names are not store names). Left in the legacy root as an unknown entry (cleanup retried). */
static int player_dir(const char *name,unsigned depth){return !depth&&!strcmp(name,"local");}
/* plan=1 counts and validates, plan=0 copies. */
static int walk(Migration *m,const char *from,const char *to,unsigned depth,int plan)
{
    if(depth>DEPTH){errno=ELOOP;return -1;}
    AppDir *d=app_dir_open(from);if(!d) return -1;
    int rc=0;const char *e;
    while(!rc&&(e=app_dir_next(d,NULL))) {
        char name[256];memcpy(name,e,strlen(e)+1);
        if(!strcmp(name,".")||!strcmp(name,"..")) continue;
        char source[APP_PATHS_MAX],target[APP_PATHS_MAX];struct stat st;
        if(join(source,from,name)){rc=-1;break;}
        if(lstat(source,&st)){rc=-1;break;}
        if(!store_name(name)||transient_name(name)||!(S_ISREG(st.st_mode)||S_ISDIR(st.st_mode))||player_dir(name,depth)) {if(!plan)m->report->skipped++;continue;}
        if(S_ISDIR(st.st_mode)) {
            if(plan) {rc=walk(m,source,NULL,depth+1,1);continue;}
            if(join(target,to,name)){rc=-1;break;}
            struct stat existing;
            if(lstat(target,&existing)) {if(errno!=ENOENT||mkdir(target,0700)||chmod(target,0700)){rc=-1;break;}}
            else if(!S_ISDIR(existing.st_mode)){errno=ENOTDIR;rc=-1;break;}
            m->report->directories++;
            rc=checkpoint();if(!rc) rc=walk(m,source,target,depth+1,0);
            if(!rc) rc=fsync_path(target);
            continue;
        }
        if(plan) {
            if(++m->planned_files>APP_PATHS_MIGRATION_FILES||(uint64_t)st.st_size>APP_PATHS_MIGRATION_BYTES||
               (m->planned_bytes+=(uint64_t)st.st_size)>APP_PATHS_MIGRATION_BYTES){errno=EFBIG;rc=-1;}
            continue;
        }
        rc=copy_file(m,source,to,name,&st);
    }
    if(!rc&&errno&&!e) rc=-1;
    int error=errno;app_dir_close(d);if(rc)errno=error;
    return rc;
}
static int marker_valid(const char *root)
{
    char p[APP_PATHS_MAX];unsigned char b[MARKER_SIZE+1];
    if(join(p,root,APP_PATHS_MARKER)) return 0;
    int fd=open(p,O_RDONLY|O_NOFOLLOW);if(fd<0) return 0;
    struct stat st;ssize_t n=-1;
    if(!fstat(fd,&st)&&S_ISREG(st.st_mode)&&st.st_size==MARKER_SIZE) n=read_full(fd,b,sizeof(b));
    close(fd);
    return n==MARKER_SIZE&&!memcmp(b,"PS5ROOT1",8)&&get(b+8,4)==1&&get(b+12,4)==MARKER_SIZE&&get(b+60,4)==crc32(b,60);
}
static int write_marker(const char *root,const AppPathsReport *r,int fresh)
{
    unsigned char b[MARKER_SIZE];char p[APP_PATHS_MAX],t[APP_PATHS_MAX];memset(b,0,sizeof(b));
    memcpy(b,"PS5ROOT1",8);put(b+8,1,4);put(b+12,MARKER_SIZE,4);put(b+16,r->files,4);put(b+20,r->directories,4);
    put(b+24,r->bytes,8);time_t now=time(NULL);put(b+32,now>0?(uint64_t)now:0,8);put(b+40,(unsigned)(fresh==1?0:fresh==2?2:1),4);put(b+60,crc32(b,60),4);
    if(join(p,root,APP_PATHS_MARKER)||join(t,root,".mig-part")) return -1;
    int fd=open(t,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0600);if(fd<0) return -1;
    int rc=fchmod(fd,0600)||write_all(fd,b,sizeof(b))||fsync(fd)?-1:0,error=errno;
    if(close(fd)&&!rc){rc=-1;error=errno;}
    if(!rc&&(checkpoint()||rename(t,p))){rc=-1;error=errno;}
    if(rc)(void)unlink(t);errno=error;return rc;
}
/* Remove the legacy store bottom-up; only names our stores create. 0 all gone. */
static int remove_tree(const char *path,unsigned depth)
{
    if(depth>DEPTH){errno=ELOOP;return -1;}
    AppDir *d=app_dir_open(path);if(!d) return errno==ENOENT?0:-1;
    int failed=0;const char *e;
    while((e=app_dir_next(d,NULL))) {
        if(!strcmp(e,".")||!strcmp(e,"..")) continue;
        char child[APP_PATHS_MAX];struct stat st;
        if(!store_name(e)||player_dir(e,depth)||join(child,path,e)||lstat(child,&st)){failed=1;continue;}
        if(S_ISDIR(st.st_mode)) failed|=remove_tree(child,depth+1)!=0;
        else if(S_ISREG(st.st_mode)) failed|=unlink(child)!=0;
        else failed=1;
    }
    if(errno) failed=1;
    app_dir_close(d);
    if(failed||rmdir(path)) return -1;
    return 0;
}
/* "<legacy>.moved": the store lives in /data since a completed migration. */
static int moved_path(const char *legacy,char out[APP_PATHS_MAX])
{
    int n=snprintf(out,APP_PATHS_MAX,"%s.moved",legacy);
    if(n<0||n>=APP_PATHS_MAX){errno=ENAMETOOLONG;return -1;}
    return 0;
}
static int moved_away(const char *legacy){char p[APP_PATHS_MAX];struct stat st;return !moved_path(legacy,p)&&!lstat(p,&st)&&S_ISREG(st.st_mode);}
static int cleanup_legacy(const char *legacy,const char *data,AppPathsReport *r)
{
    char pending[APP_PATHS_MAX];
    if(join(pending,data,APP_PATHS_CLEANUP_PENDING)) return -1;
    struct stat st;
    int exists=!lstat(legacy,&st);
    if(exists&&S_ISDIR(st.st_mode)&&remove_tree(legacy,0)) {
        r->cleanup_pending=1;
        int fd=open(pending,O_WRONLY|O_CREAT|O_NOFOLLOW,0600);
        if(fd>=0){(void)fchmod(fd,0600);(void)fsync(fd);close(fd);}
        return 0;
    }
    if(!lstat(pending,&st)) (void)unlink(pending);
    /* Best effort: a later start without the grant then knows the store moved
     * (APP_PATHS_DATA_MISSING) and the next granted start removes what it left. */
    char moved[APP_PATHS_MAX];
    if(!moved_path(legacy,moved)&&lstat(moved,&st)){int fd=open(moved,O_WRONLY|O_CREAT|O_NOFOLLOW,0600);if(fd>=0){(void)fsync(fd);close(fd);}}
    r->cleanup_pending=0;return 0;
}

int app_paths_migrate(const char *legacy,const char *data,AppPathsReport *report)
{
    AppPathsReport local;AppPathsReport *r=report?report:&local;memset(r,0,sizeof(*r));
    char src[APP_PATHS_MAX],dst[APP_PATHS_MAX],staging[APP_PATHS_MAX],parent[APP_PATHS_MAX];
    errno=0;
    if(copy_text(src,sizeof(src),legacy)||copy_text(dst,sizeof(dst),data)||!strcmp(src,dst)||
       snprintf(staging,sizeof(staging),"%s.migrating",dst)>=(int)sizeof(staging)||parent_of(dst,parent)) {
        if(!errno)errno=EINVAL;r->error=errno;return -1;
    }
    struct stat st;
    /* adopt: <data> already exists without a marker. It was populated before
     * our first granted start (the runtime package unpacks
     * <name>-runtime/runtime/template/... into /data over FTP) or by an older
     * build: copy into it in place. The marker is still written last, so the
     * legacy store stays the active root until the copy is complete. */
    int adopt=0;
    if(!lstat(dst,&st)) {
        if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;r->error=errno;return -1;}
        if(marker_valid(dst)) {
            r->result=APP_PATHS_DATA_READY;
            char pending[APP_PATHS_MAX];
            /* Also a legacy store re-created by a start without the grant after the
             * migration (its tokens and settings must not stay there for good). */
            if((!join(pending,dst,APP_PATHS_CLEANUP_PENDING)&&!lstat(pending,&st))||(moved_away(src)&&!lstat(src,&st)&&S_ISDIR(st.st_mode)))
                (void)cleanup_legacy(src,dst,r);
            return 0;
        }
        adopt=1;
    } else if(errno!=ENOENT){r->error=errno;return -1;}
    int fresh=0;
    if(lstat(src,&st)) {if(errno!=ENOENT){r->error=errno;return -1;}fresh=1;}
    else if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;r->error=errno;return -1;}
    else {
        /* After the grant a title may lose even read access to its sandbox:
         * then nothing can be carried over (fresh root, legacy left intact). */
        AppDir *probe=app_dir_open(src);
        if(probe) app_dir_close(probe);
        else if(errno==EACCES||errno==EPERM){fresh=2;r->legacy_unreadable=1;}
        else {r->error=errno;return -1;}
    }
    Migration m;memset(&m,0,sizeof(m));m.report=r;
    m.buffer=memory_alloc(BUFFER);
    if(!m.buffer){r->error=errno=ENOMEM;return -1;}
    int rc=-1;
    if(!fresh&&walk(&m,src,NULL,0,1)) goto done;
    {
        uint64_t free_bytes=0,need=m.planned_bytes+APP_PATHS_MIGRATION_MARGIN;
        if(app_paths_free_bytes(parent,&free_bytes)) goto done;
        if(!strncmp(dst,"/data/",6)) free_bytes=free_bytes>APP_PATHS_CONSOLE_RESERVE?free_bytes-APP_PATHS_CONSOLE_RESERVE:0;
        if(free_bytes<need){errno=ENOSPC;goto done;}
    }
    {
        /* The stores require their directory to be 0700 (settings_store_open). */
        const char *target=adopt?dst:staging;
        if(!adopt) {
            if(lstat(staging,&st)) {if(errno!=ENOENT||mkdir(staging,0700)) goto done;}
            else if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;goto done;}
        }
        if(chmod(target,0700)||checkpoint()) goto done;
        if(!fresh&&walk(&m,src,target,0,0)) goto done;
        if(write_marker(target,r,fresh)||fsync_path(target)||checkpoint()) goto done;
        if(!adopt&&rename(staging,dst)) goto done;
        if(fsync_path(parent)) goto done;
    }
    r->result=fresh?APP_PATHS_CREATED:APP_PATHS_MIGRATED;
    if(!fresh) (void)cleanup_legacy(src,dst,r);
    else if(fresh==2) r->cleanup_pending=0;
    rc=0;
    done:{
        int error=errno;
        volatile unsigned char *w=m.buffer;for(size_t i=0;i<BUFFER;++i) w[i]=0;
        memory_free(m.buffer);
        if(rc) r->error=error;
        errno=error;
    }
    return rc;
}

/* ---- item 67: ps5steam -> ps5pcgamelauncher (docs/REBRAND.md) ----------------------------------
 * 1. lstat old/new: only old -> migrate; only new -> finish 4-6 if rebrand.pending is there;
 *    both -> conflict (nothing touched, rebrand.stage 90); none -> nothing to do.
 * 2. rebrand.pending into old (fsync file + folder); 3. rename(old,new) (EXDEV/EBUSY/...: old kept,
 *    stage 91, retried next start); 4. <old>-runtime -> <new>-runtime the same way;
 * 5. prospero-win profiles and prefix registries: references to the old folders rewritten
 *    (atomic .rebrand-tmp + rename, mode kept); 6. rebrand.done, rebrand.pending removed. */
static size_t sep_len(const char *s,size_t n,size_t at)
{
    if(at>=n) return 0;
    if(s[at]=='/') return 1;
    if(s[at]=='\\') return at+1<n&&s[at+1]=='\\'?2:1;
    return 0;
}
static int ieqn(const char *a,const char *b,size_t k)
{
    for(size_t i=0;i<k;++i){char x=a[i],y=b[i];if(x>='A'&&x<='Z')x=(char)(x|32);if(y>='A'&&y<='Z')y=(char)(y|32);if(x!=y)return 0;}
    return 1;
}
static int path_char(unsigned char c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='.'||c=='_'||c=='-';}
/* "<sep>m1<sep>m2...<sep>ps5steam" at s+at (mount "/m1/m2", any case, '/', '\' or escaped '\\'),
 * ending the path component. Returns the offset of "ps5steam" + 1, 0 no match; *runtime: "-runtime" follows. */
static size_t old_reference(const char *s,size_t n,size_t at,const char *mount,int *runtime)
{
    if(at&&(path_char((unsigned char)s[at-1])||s[at-1]=='/'||s[at-1]=='\\')) return 0;
    size_t p=at;const char *m=mount;
    while(*m=='/') {
        size_t k=sep_len(s,n,p);if(!k) return 0;
        p+=k;++m;
        const char *e=strchr(m,'/');size_t len=e?(size_t)(e-m):strlen(m);
        if(!len||p+len>n||!ieqn(s+p,m,len)) return 0;
        p+=len;m+=len;
    }
    size_t k=sep_len(s,n,p),old=sizeof(APP_PATHS_OLD_NAME)-1;
    if(!k||p+k+old>n||!ieqn(s+p+k,APP_PATHS_OLD_NAME,old)) return 0;
    size_t name=p+k,q=name+old;*runtime=0;
    if(q+8<=n&&ieqn(s+q,"-runtime",8)){*runtime=1;q+=8;}
    if(q<n&&path_char((unsigned char)s[q])) return 0;
    return name+1;
}
/* Rewritten copy of s (out NULL: count only). Returns the new length. */
static size_t rewrite_text(const char *s,size_t n,const char *mount,int with_runtime,char *out,uint32_t *count)
{
    size_t o=0,old=sizeof(APP_PATHS_OLD_NAME)-1,neu=sizeof(APP_PATHS_NAME)-1;*count=0;
    for(size_t i=0;i<n;) {
        int runtime=0;size_t hit=(s[i]=='/'||s[i]=='\\')?old_reference(s,n,i,mount,&runtime):0;
        if(hit&&(!runtime||with_runtime)) {
            size_t name=hit-1;
            if(out) {memcpy(out+o,s+i,name-i);memcpy(out+o+(name-i),APP_PATHS_NAME,neu);}
            o+=name-i+neu;i=name+old;++*count;continue;
        }
        if(out) out[o]=s[i];
        ++o;++i;
    }
    return o;
}
static int write_named(const char *dir,const char *name,const char *text)
{
    char p[APP_PATHS_MAX],t[APP_PATHS_MAX];
    if(join(p,dir,name)||join(t,dir,".mig-part")) return -1;
    int fd=open(t,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0600);if(fd<0) return -1;
    int rc=fchmod(fd,0600)||write_all(fd,(const unsigned char *)text,strlen(text))||fsync(fd)?-1:0,error=errno;
    if(close(fd)&&!rc){rc=-1;error=errno;}
    if(!rc&&rename(t,p)){rc=-1;error=errno;}
    if(rc)(void)unlink(t);else rc=fsync_path(dir);
    if(rc&&!error)error=errno;
    errno=error;return rc;
}
/* 1 rewritten, 0 nothing to change / absent / skipped, -1 errno (write side). Too large,
 * unreadable or not a regular file: skipped (counted). */
static int rewrite_file(const char *path,const char *mount,int with_runtime,AppRebrandReport *r)
{
    int fd=open(path,O_RDONLY|O_NOFOLLOW);
    /* A link (ELOOP/EMLINK) or a file we may not read is left as it is (counted), never followed. */
    if(fd<0){if(errno!=ENOENT)r->skipped++;return 0;}
    struct stat st;char *in=NULL,*out=NULL;int rc=-1;char tmp[APP_PATHS_MAX];size_t n=0,m=0;uint32_t count=0;
    if(fstat(fd,&st)) goto done;
    if(!S_ISREG(st.st_mode)||st.st_size>(off_t)APP_PATHS_REBRAND_FILE_LIMIT){r->skipped++;rc=0;goto done;}
    n=(size_t)st.st_size;
    if(!(in=memory_alloc(n+1))){errno=ENOMEM;goto done;}
    if(read_full(fd,(unsigned char *)in,n)!=(ssize_t)n){if(!errno)errno=EIO;goto done;}
    m=rewrite_text(in,n,mount,with_runtime,NULL,&count);
    if(!count){rc=0;goto done;}
    if(!(out=memory_alloc(m+1))){errno=ENOMEM;goto done;}
    (void)rewrite_text(in,n,mount,with_runtime,out,&count);
    if(snprintf(tmp,sizeof(tmp),"%s.rebrand-tmp",path)>=(int)sizeof(tmp)){errno=ENAMETOOLONG;goto done;}
    {
        /* Same mode (0666 prefix files the runtime title rewrites); written beside the original. */
        int w=open(tmp,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,(mode_t)(st.st_mode&0777));
        if(w<0) goto done;
        int bad=fchmod(w,(mode_t)(st.st_mode&0777))||write_all(w,(const unsigned char *)out,m)||fsync(w),error=errno;
        if(close(w)&&!bad){bad=1;error=errno;}
        if(bad||checkpoint()||rename(tmp,path)){error=bad?error:errno;(void)unlink(tmp);errno=error;goto done;}
        char parent[APP_PATHS_MAX];if(!parent_of(path,parent)) (void)fsync_path(parent);
    }
    rc=1;
    /* Profiles may still hold one-time launch words of an interrupted Epic start: buffers wiped before release. */
    done:{int error=errno;close(fd);
        if(in){volatile char *w=in;for(size_t i=0;i<=n;++i) w[i]=0;}
        if(out){volatile char *w=out;for(size_t i=0;i<=m;++i) w[i]=0;}
        memory_free(in);memory_free(out);errno=error;}
    return rc;
}
/* "<provider key>-<digits>" (game_id_stem), optionally with suffix. */
static int managed_stem(const char *s,const char *suffix)
{
    size_t n=game_id_parse_stem(s,NULL);
    return n&&!strcmp(s+n,suffix?suffix:"");
}
static int rewrite_prospero(const char *mount,int with_runtime,AppRebrandReport *r)
{
    static const char *const regs[]={"user.reg","system.reg","userdef.reg"};
    char dir[APP_PATHS_MAX],path[APP_PATHS_MAX],sub[APP_PATHS_MAX];int failed=0,error=0;
    for(int pass=0;pass<2;++pass) {
        if(join(dir,prospero_root,pass?"prefixes":"profiles")) return -1;
        AppDir *d=app_dir_open(dir);
        if(!d){if(errno==ENOENT)continue;return -1;}
        const char *e;
        while((e=app_dir_next(d,NULL))) {
            if(!managed_stem(e,pass?NULL:".profile")||join(path,dir,e)) continue;
            if(!pass) {
                int rc=rewrite_file(path,mount,with_runtime,r);
                if(rc<0){failed=1;error=errno;}else r->profiles+=(uint32_t)rc;
                continue;
            }
            struct stat st;if(lstat(path,&st)||!S_ISDIR(st.st_mode)) continue;
            for(unsigned i=0;i<3;++i) {
                if(join(sub,path,regs[i])) continue;
                int rc=rewrite_file(sub,mount,with_runtime,r);
                if(rc<0){failed=1;error=errno;}else r->registries+=(uint32_t)rc;
            }
        }
        if(errno){failed=1;error=errno;}
        app_dir_close(d);
    }
    if(failed){errno=error?error:EIO;return -1;}
    return 0;
}
static int rename_folder(const char *from,const char *to,const char *parent)
{
    if(checkpoint()||rename(from,to)) return -1;
    return fsync_path(parent);
}
int app_paths_rebrand(const char *old_root,const char *new_root,AppRebrandReport *report)
{
    AppRebrandReport local;AppRebrandReport *r=report?report:&local;memset(r,0,sizeof(*r));
    char old[APP_PATHS_MAX],neu[APP_PATHS_MAX],parent[APP_PATHS_MAX],mount[APP_PATHS_MAX],pending[APP_PATHS_MAX],ort[APP_PATHS_MAX],nrt[APP_PATHS_MAX];
    errno=0;
    if(copy_text(old,sizeof(old),old_root)||copy_text(neu,sizeof(neu),new_root)||!strcmp(old,neu)||parent_of(neu,parent)||parent_of(old,mount)||
       snprintf(ort,sizeof(ort),"%s" APP_PATHS_SHARED_SUFFIX,old)>=(int)sizeof(ort)||snprintf(nrt,sizeof(nrt),"%s" APP_PATHS_SHARED_SUFFIX,neu)>=(int)sizeof(nrt)) {
        if(!errno)errno=EINVAL;r->state=APP_REBRAND_FAILED;r->error=errno;return -1;
    }
    struct stat so,sn;
    int has_old=!lstat(old,&so),e_old=errno,has_new=!lstat(neu,&sn),e_new=errno;
    if((!has_old&&e_old!=ENOENT)||(!has_new&&e_new!=ENOENT)){r->error=errno=!has_old&&e_old!=ENOENT?e_old:e_new;r->state=APP_REBRAND_FAILED;return -1;}
    if(has_old&&!S_ISDIR(so.st_mode)) has_old=0;   /* a file of that name is not our folder: never touched */
    if(has_new&&!S_ISDIR(sn.st_mode)){r->state=APP_REBRAND_FAILED;r->error=errno=ENOTDIR;diag_emit(DIAG_REBRAND_STAGE,92,ENOTDIR);return -1;}
    if(has_old&&has_new){r->state=APP_REBRAND_CONFLICT;diag_emit(DIAG_REBRAND_STAGE,90,0);return 1;}
    int moved=0;
    if(has_old) {
        /* 2-3: the marker travels with the folder; a crash before the rename repeats both. */
        if(write_named(old,APP_PATHS_REBRAND_PENDING,"ps5pcgamelauncher rebrand 1\n")||checkpoint()) {
            r->state=APP_REBRAND_FALLBACK;r->error=errno;diag_emit(DIAG_REBRAND_STAGE,91,errno);return -1;
        }
        if(rename_folder(old,neu,parent)) {
            int error=errno;struct stat st;
            /* Renamed but the parent fsync failed: carry on, the marker repeats steps 4-6. */
            if(lstat(neu,&st)||!lstat(old,&st)){r->state=APP_REBRAND_FALLBACK;r->error=error;diag_emit(DIAG_REBRAND_STAGE,91,error);errno=error;return -1;}
        }
        moved=1;
    } else if(!has_new) {r->state=APP_REBRAND_NONE;return 0;}
    if(join(pending,neu,APP_PATHS_REBRAND_PENDING)) {r->state=APP_REBRAND_FAILED;r->error=errno;return -1;}
    struct stat st;int resume=moved||!lstat(pending,&st);
    /* 4: the runtime bundle (also retried on later starts while only the old one exists). */
    int has_ort=!lstat(ort,&so)&&S_ISDIR(so.st_mode),has_nrt=!lstat(nrt,&sn)&&S_ISDIR(sn.st_mode),runtime_moved=0;
    if(has_ort&&has_nrt){r->runtime=APP_REBRAND_RUNTIME_CONFLICT;diag_emit(DIAG_REBRAND_STAGE,11,0);}
    else if(has_ort) {
        int failed=rename_folder(ort,nrt,parent),error=errno;
        if(failed&&(lstat(nrt,&st)||!lstat(ort,&st))){r->runtime=APP_REBRAND_RUNTIME_FAILED;r->error=error;diag_emit(DIAG_REBRAND_STAGE,12,error);}
        else {r->runtime=APP_REBRAND_RUNTIME_MOVED;runtime_moved=1;diag_emit(DIAG_REBRAND_STAGE,10,0);}
    }
    if(!resume&&!runtime_moved){r->state=APP_REBRAND_NONE;return 0;}
    /* 5: references; "-runtime" ones only when that folder moved (else they are still right). */
    int with_runtime=r->runtime==APP_REBRAND_RUNTIME_MOVED||(!has_ort&&has_nrt);
    if(checkpoint()||rewrite_prospero(mount,with_runtime,r)) {
        r->state=APP_REBRAND_FAILED;r->error=errno;diag_emit(DIAG_REBRAND_STAGE,92,errno);return -1;
    }
    diag_emit(DIAG_REBRAND_STAGE,20,(int)(r->profiles>99999u?99999u:r->profiles));
    diag_emit(DIAG_REBRAND_STAGE,21,(int)(r->registries>99999u?99999u:r->registries));
    if(r->skipped) diag_emit(DIAG_REBRAND_STAGE,93,(int)(r->skipped>99999u?99999u:r->skipped));
    /* 6 */
    if(resume) {
        if(write_named(neu,APP_PATHS_REBRAND_DONE,"ps5pcgamelauncher rebrand 1 done\n")||checkpoint()||(unlink(pending)&&errno!=ENOENT)||fsync_path(neu)) {
            r->state=APP_REBRAND_FAILED;r->error=errno;diag_emit(DIAG_REBRAND_STAGE,92,errno);return -1;
        }
        r->state=moved?APP_REBRAND_MIGRATED:APP_REBRAND_RESUMED;
        diag_emit(DIAG_REBRAND_STAGE,moved?3:4,0);
    } else r->state=APP_REBRAND_NONE;
    return 0;
}
int app_paths_rebrand_mount(const char *mount,AppRebrandReport *report)
{
    char old[APP_PATHS_MAX],neu[APP_PATHS_MAX];
    if(!mount||mount[0]!='/'||snprintf(old,sizeof(old),"%s/" APP_PATHS_OLD_NAME,mount)>=(int)sizeof(old)||
       snprintf(neu,sizeof(neu),"%s/" APP_PATHS_NAME,mount)>=(int)sizeof(neu)){errno=EINVAL;if(report){memset(report,0,sizeof(*report));report->state=APP_REBRAND_FAILED;report->error=EINVAL;}return -1;}
    int rc=app_paths_rebrand(old,neu,report);
    if(report&&report->state==APP_REBRAND_MIGRATED) diag_emit(DIAG_REBRAND_STAGE,30,0);
    return rc;
}
int app_paths_games_dir(const char *mount,char *out,size_t capacity)
{
    struct stat sn,so;char neu[APP_PATHS_MAX],old[APP_PATHS_MAX];
    if(!mount||mount[0]!='/'||!out||!capacity){errno=EINVAL;if(out&&capacity)out[0]=0;return -1;}
    if(snprintf(neu,sizeof(neu),"%s/" APP_PATHS_NAME,mount)>=(int)sizeof(neu)||snprintf(old,sizeof(old),"%s/" APP_PATHS_OLD_NAME,mount)>=(int)sizeof(old)){out[0]=0;errno=ENAMETOOLONG;return -1;}
    /* Never through a link: only a real old folder, and only while the new name is no real folder. */
    int use_old=!(!lstat(neu,&sn)&&S_ISDIR(sn.st_mode))&&!lstat(old,&so)&&S_ISDIR(so.st_mode);
    int n=snprintf(out,capacity,"%s/games",use_old?old:neu);
    if(n<0||(size_t)n>=capacity){out[0]=0;errno=ENAMETOOLONG;return -1;}
    return 0;
}

/* ---- private Wine data (R2) ------------------------------------------------------
 * Single writer, before workers. Freeze the complete plan before the first rename.
 * On restart each inode must be in exactly one place. Prefixes are opaque directories:
 * never walk, merge, copy or remove saves. No profiles.lst, logs or shared caches. */
#define PW_PENDING "migration.pending"
#define PW_DONE "migration.done"
#define PW_MARK "ps5pcgl-pw/1\n"
enum {PW_PREFIX,PW_PROFILE,PW_INPUT,PW_DIRS,PW_SCAN_LIMIT=65536};
static const char *const pw_dirs[PW_DIRS]={"prefixes","profiles","input"};
typedef struct {uint64_t dev,ino;uint32_t kind;char name[81];} PwMove;
typedef struct {uint32_t count,crc;PwMove moves[APP_PATHS_MIGRATION_FILES];} PwPlan;

static int pw_dir(const char *path,int create)
{
    struct stat st;
    if(lstat(path,&st)){
        if(errno!=ENOENT)return -1;
        if(!create)return 1;
        if(mkdir(path,0700)||lstat(path,&st))return -1;
    }
    if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}
    return 0;
}
static int pw_name(unsigned kind,const char *name)
{
    if(kind==PW_INPUT){
        size_t n=strlen(name);
        return n>15&&store_name(name)&&!strncmp(name,"ps5steam-",9)&&!strcmp(name+n-6,".input");
    }
    return managed_stem(name,kind==PW_PROFILE?".profile":NULL);
}
static int pw_add(PwPlan *p,const char *dir,unsigned kind,const char *name)
{
    char path[APP_PATHS_MAX];struct stat st;
    if(join(path,dir,name))return -1;
    if(lstat(path,&st))return kind==PW_PREFIX&&errno==ENOENT?0:-1;
    if(kind==PW_PREFIX?!S_ISDIR(st.st_mode):(!S_ISREG(st.st_mode)||st.st_nlink>1)){errno=EINVAL;return -1;}
    if(p->count>=APP_PATHS_MIGRATION_FILES){errno=E2BIG;return -1;}
    PwMove *m=&p->moves[p->count++];m->kind=kind;m->dev=st.st_dev;m->ino=st.st_ino;
    memcpy(m->name,name,strlen(name)+1);return 0;
}
static int pw_scan(PwPlan *p)
{
    char dir[APP_PATHS_MAX],prefixes[APP_PATHS_MAX],reset[APP_PATHS_MAX];
    if(join(prefixes,legacy_pw,"prefixes"))return -1;
    for(unsigned k=PW_PROFILE;k<=PW_INPUT;++k){
        if(join(dir,legacy_pw,pw_dirs[k]))return -1;
        AppDir *d=app_dir_open(dir);if(!d){if(errno==ENOENT)continue;return -1;}
        unsigned seen=0;int rc=0;const char *name;
        while((name=app_dir_next(d,NULL))){
            if(++seen>PW_SCAN_LIMIT){errno=E2BIG;rc=-1;break;}
            if(!pw_name(k,name))continue;
            if(k==PW_PROFILE){
                char stem[GAME_ID_STEM_MAX];size_t n=game_id_parse_stem(name,NULL);
                memcpy(stem,name,n);stem[n]=0;
                struct stat st;
                if(format(reset,sizeof(reset),"%s/%s.reset-old",prefixes,stem,0)){rc=-1;break;}
                if(!lstat(reset,&st)){errno=EBUSY;rc=-1;break;}
                if(errno!=ENOENT||pw_add(p,prefixes,PW_PREFIX,stem)){rc=-1;break;}
            }
            if(pw_add(p,dir,k,name)){rc=-1;break;}
        }
        if(errno)rc=-1;
        app_dir_close(d);if(rc)return -1;
    }
    return 0;
}
static int pw_move(const PwMove *m,const char *root,int resume,int commit)
{
    char src[APP_PATHS_MAX],dst[APP_PATHS_MAX],from[APP_PATHS_MAX],to[APP_PATHS_MAX];struct stat a,b,parent;
    if(m->kind>=PW_DIRS||!memchr(m->name,0,sizeof(m->name))||!pw_name(m->kind,m->name)){errno=EINVAL;return -1;}
    const char *dir=pw_dirs[m->kind];
    if(join(src,legacy_pw,dir)||join(dst,root,dir)||join(from,src,m->name)||join(to,dst,m->name)||lstat(dst,&parent))return -1;
    int missing=lstat(from,&a);
    if(missing&&errno!=ENOENT)return -1;
    int exists=!lstat(to,&b);
    if(!exists&&errno!=ENOENT)return -1;
    if(exists&&(!missing||!resume)){errno=EEXIST;return -1;}
    if(missing&&!exists){errno=ENOENT;return -1;}
    const struct stat *st=exists?&b:&a;
    if((uint64_t)st->st_dev!=m->dev||(uint64_t)st->st_ino!=m->ino||
       (m->kind==PW_PREFIX?!S_ISDIR(st->st_mode):(!S_ISREG(st->st_mode)||st->st_nlink>1))){errno=EINVAL;return -1;}
    if(st->st_dev!=parent.st_dev){errno=EXDEV;return -1;}
    if(!commit)return 0;
    if(!exists&&(checkpoint()||rename(from,to)))return -1;
    if(fsync_path(dst)||fsync_path(src))return -1;
    return 0;
}
static int pw_plan(PwPlan *p,const char *root,const char *pending)
{
    struct stat st;
    int resume=!lstat(pending,&st);
    if(!resume&&errno!=ENOENT)return -1;
    if(resume){
        if(!S_ISREG(st.st_mode)||st.st_size<8||(uint64_t)st.st_size>sizeof(*p)){errno=EINVAL;return -1;}
        int fd=open(pending,O_RDONLY|O_NOFOLLOW);if(fd<0)return -1;
        ssize_t n=read_full(fd,(unsigned char *)p,sizeof(*p));close(fd);
        if(n<8||p->count>APP_PATHS_MIGRATION_FILES||(size_t)n!=8+p->count*sizeof(PwMove)||
           p->crc!=crc32((unsigned char *)p->moves,p->count*sizeof(PwMove))){errno=EINVAL;return -1;}
    }else if(pw_scan(p))return -1;
    for(unsigned i=0;i<p->count;++i)if(pw_move(&p->moves[i],root,resume,0))return -1;
    if(!resume){
        size_t bytes=p->count*sizeof(PwMove);
        p->crc=crc32((unsigned char *)p->moves,bytes);
        char tmp[APP_PATHS_MAX];if(join(tmp,root,".migration.tmp"))return -1;
        if(unlink(tmp)&&errno!=ENOENT)return -1;
        int fd=open(tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);if(fd<0)return -1;
        int rc=write_all(fd,(unsigned char *)p,8+bytes)||fsync(fd),error=errno;
        if(close(fd)&&!rc)return -1;
        if(rc){errno=error;return -1;}
        if(rename(tmp,pending)||fsync_path(root))return -1;
    }
    for(unsigned i=0;i<p->count;++i)if(pw_move(&p->moves[i],root,resume,1))return -1;
    if(checkpoint()||write_named(root,PW_DONE,PW_MARK))return -1;
    diag_emit(DIAG_RUNTIME_STAGE,110,(int)p->count);return 0;
}
static int pw_migrate(const char *root)
{
    char path[APP_PATHS_MAX],pending[APP_PATHS_MAX];struct stat st;
    if(pw_dir(root,1)||join(path,root,PW_DONE)||join(pending,root,PW_PENDING))return -1;
    if(!lstat(path,&st)){
        if(!S_ISREG(st.st_mode)){errno=EINVAL;return -1;}
        int fd=open(path,O_RDONLY|O_NOFOLLOW);if(fd<0)return -1;
        unsigned char mark[sizeof(PW_MARK)];ssize_t n=read_full(fd,mark,sizeof(mark));close(fd);
        if(n!=sizeof(mark)-1||memcmp(mark,PW_MARK,sizeof(mark)-1)){errno=EINVAL;return -1;}
        /* A crash after the commit marker can leave the pending record. */
        if(!unlink(pending)){if(fsync_path(root))return -1;}
        else if(errno!=ENOENT)return -1;
        for(unsigned k=0;k<PW_DIRS;++k)
            if(join(path,root,pw_dirs[k])||pw_dir(path,0)<0)return -1;
        return 0;
    }
    if(errno!=ENOENT||fsync_path(data_root)||pw_dir(legacy_pw,0)<0)return -1;
    for(unsigned k=0;k<PW_DIRS;++k)
        if(join(path,legacy_pw,pw_dirs[k])||pw_dir(path,0)<0||join(path,root,pw_dirs[k])||pw_dir(path,1))return -1;
    PwPlan *p=memory_calloc(1,sizeof(*p));if(!p){errno=ENOMEM;return -1;}
    int rc=pw_plan(p,root,pending),error=errno;memory_free(p);
    if(rc){errno=error;return -1;}
    if(unlink(pending)||fsync_path(root))return -1;
    return 0;
}
int app_paths_select_runtime(const char *version)
{
    reset_runtime();
    if(active_kind!=APP_ROOT_DATA)return 0;
    pw_selected=1;
    char root[APP_PATHS_MAX],package[APP_PATHS_MAX];
    if(join(root,data_root,"prospero"))goto fail;
    if(!version){
        /* Do not regenerate legacy profiles or presets halfway through a move. */
        struct stat st;
        if(join(package,root,PW_PENDING))goto fail;
        if(!lstat(package,&st)){errno=EBUSY;goto fail;}
        if(errno!=ENOENT)goto fail;
        return 0;
    }
    if(strcmp(active_root,data_root)){errno=EBUSY;goto fail;}
    if(app_paths_build(APP_PATH_RUNTIME_PRIVATE,0,version,package,sizeof(package))||pw_migrate(root))goto fail;
    strcpy(prospero_root,root);strcpy(private_package,package);
    snprintf(runtime_word,sizeof(runtime_word),APP_PATHS_RUNTIME_ROOT "pw-%s",version);
    diag_emit(DIAG_RUNTIME_STAGE,111,0);return 1;
fail:
    pw_blocked=errno?errno:EIO;diag_emit(DIAG_RUNTIME_FAILED,110,pw_blocked);errno=pw_blocked;return -1;
}
/* Never start with a fresh prefix over an orphan, an interrupted reset or a rollback. */
int app_paths_prefix_safe(uint32_t appid)
{
    if(pw_blocked){errno=pw_blocked;return -1;}
    if(!pw_selected)return 0;
    char stem[GAME_ID_STEM_MAX],other[APP_PATHS_MAX],path[APP_PATHS_MAX];struct stat st;
    if(game_id_stem(appid,stem,sizeof(stem))<0){errno=EINVAL;return -1;}
    if(private_package[0])strcpy(other,legacy_pw);
    else if(join(other,data_root,"prospero"))return -1;
    for(int reset=0;reset<2;++reset){
        if(format(path,sizeof(path),reset?"%s/prefixes/%s.reset-old":"%s/prefixes/%s",other,stem,0))return -1;
        if(!lstat(path,&st)){diag_emit(DIAG_RUNTIME_FAILED,112,EEXIST);errno=EEXIST;return -1;}
        if(errno!=ENOENT)return -1;
    }
    return 0;
}

int app_paths_init(int data_granted,AppPathsReport *report)
{
    reset_runtime();
    AppPathsReport local;AppPathsReport *r=report?report:&local;memset(r,0,sizeof(*r));
    if(!data_granted) {
        memcpy(active_root,legacy_root,sizeof(active_root));active_kind=APP_ROOT_LEGACY;
        r->result=moved_away(legacy_root)?APP_PATHS_DATA_MISSING:APP_PATHS_LEGACY_ONLY;
        diag_emit(DIAG_RUNTIME_STAGE,100+r->result,0);return r->result;
    }
    /* Item 67 first, so the legacy migration below targets the renamed root. */
    AppRebrandReport rebrand;memset(&rebrand,0,sizeof(rebrand));
    char target[APP_PATHS_MAX];memcpy(target,data_root,sizeof(target));
    if(old_data_root[0]) {
        (void)app_paths_rebrand(old_data_root,data_root,&rebrand);
        struct stat so,sn;
        /* The old root serves this session when the rename did not happen (fallback, or a failure before it). */
        /* Also when the new name is taken by a file or a link (never ours: rebrand.stage 92 ENOTDIR). */
        int new_dir=!lstat(data_root,&sn)&&S_ISDIR(sn.st_mode);
        if(!new_dir&&!lstat(old_data_root,&so)&&S_ISDIR(so.st_mode)) memcpy(target,old_data_root,sizeof(target));
        char nrt[APP_PATHS_MAX],ort[APP_PATHS_MAX];
        if(snprintf(nrt,sizeof(nrt),"%s" APP_PATHS_SHARED_SUFFIX,data_root)<(int)sizeof(nrt)&&
           snprintf(ort,sizeof(ort),"%s" APP_PATHS_SHARED_SUFFIX,old_data_root)<(int)sizeof(ort))
            memcpy(shared_root,lstat(nrt,&sn)&&errno==ENOENT&&!lstat(ort,&so)&&S_ISDIR(so.st_mode)?ort:nrt,sizeof(shared_root));
    }
    int migrated=app_paths_migrate(legacy_root,target,r);
    r->rebrand=rebrand;
    if(migrated) {
        int error=r->error;
        memcpy(active_root,legacy_root,sizeof(active_root));active_kind=APP_ROOT_LEGACY;
        r->result=APP_PATHS_DEGRADED;r->error=error;
        diag_emit(DIAG_RUNTIME_FAILED,100,error);diag_emit(DIAG_RUNTIME_STAGE,100+r->result,0);
        return r->result;
    }
    memcpy(active_root,target,sizeof(active_root));active_kind=APP_ROOT_DATA;
    diag_emit(DIAG_RUNTIME_STAGE,100+r->result,r->cleanup_pending);
    return r->result;
}
