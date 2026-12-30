/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(launch): Per-game data outside the game folder (prefix, saves) and its removal | Dane gry poza folderem gry (prefiks, zapisy) i ich usuwanie */
/* Per-game data outside the game folder (game_data.h, docs/GAME_DATA_CLEANUP.md). Nothing here logs names or paths. */
#include "game_data.h"
#include "app_paths.h"
#include "diagnostics.h"
#include "game_id.h"
#include "memory_budget.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PATH APP_PATHS_MAX
typedef struct {char path[PATH];uint64_t bytes;uint32_t entries,limit;int remove,truncated;atomic_int *cancel;} Walk;
typedef struct {uint32_t id,parts;} Found;
enum {ROOT_PREFIXES,ROOT_PW_PROFILES,ROOT_PROFILES,ROOT_CLOUD,ROOT_COUNT};

static int stopped(atomic_int *c){return c&&atomic_load(c);}
static int dots(const char *n){return !strcmp(n,".")||!strcmp(n,"..");}
static int mib(uint64_t b){b>>=20;return b>1000000u?1000000:(int)b;}
static int push(char *p,size_t len,const char *name,size_t *out){
    size_t n=strlen(name);if(len+1+n>=PATH){errno=ENAMETOOLONG;return -1;}p[len]='/';memcpy(p+len+1,name,n+1);*out=len+1+n;return 0;}
static int same(const struct stat *a,const struct stat *b){return a->st_dev==b->st_dev&&a->st_ino==b->st_ino;}
/* "<provider>-<digits>" over the whole name, or (Steam Cloud state) a decimal AppID 1..2^28-1 without a leading zero. */
static uint32_t name_id(const char *name,const char *suffix,int digits){
    uint32_t id=0;size_t n=game_id_parse_stem(name,&id),k=suffix?strlen(suffix):0;
    if(n&&!strncmp(name+n,suffix?suffix:"",k)&&!name[n+k])return id;
    if(!digits||name[0]<'1'||name[0]>'9')return 0;
    uint64_t v=0;for(const char *p=name;*p;++p){if(*p<'0'||*p>'9')return 0;v=v*10u+(uint64_t)(*p-'0');if(v>GAME_ID_LOCAL_MAX)return 0;}
    return (uint32_t)v;   /* GAME_ID(PROVIDER_STEAM, appid) == appid */
}
/* The directory lstat described, never a link swapped in after it: the opened descriptor must be the same inode. */
static AppDir *open_dir(const char *path,const struct stat *want){
    AppDir *d=app_dir_open(path);if(!d)return NULL;struct stat st;int fd=app_dir_fd(d);
    if(fd<0||fstat(fd,&st)||!S_ISDIR(st.st_mode)||!same(&st,want)){app_dir_close(d);errno=ELOOP;return NULL;}
    return d;
}
/* Measures (remove 0) or empties (remove 1) the real directory w->path[0..len), described by *self. A link inside is
 * unlinked itself (remove) or skipped (measure), its target never visited. Removal lists the directory again until it is
 * empty (entries removed while a listing runs may hide others), at most GAME_DATA_PASSES times. */
static int walk(Walk *w,size_t len,const struct stat *self,unsigned depth){
    unsigned passes=w->remove?GAME_DATA_PASSES:1u;
    for(unsigned pass=0;pass<passes;++pass){
        if(stopped(w->cancel)){errno=ECANCELED;return -1;}
        AppDir *d=open_dir(w->path,self);if(!d)return -1;
        unsigned seen=0;int rc=0;
        for(;;){
            errno=0;const char *e=app_dir_next(d,NULL);if(!e){if(errno)rc=-1;break;}
            if(dots(e))continue;++seen;
            if(++w->entries>w->limit){if(w->remove){errno=E2BIG;rc=-1;}else w->truncated=1;break;}
            size_t n;if(push(w->path,len,e,&n)){rc=-1;break;}
            struct stat st;
            if(lstat(w->path,&st)){if(errno!=ENOENT)rc=-1;}
            else if(S_ISDIR(st.st_mode)){
                if(depth+1>GAME_DATA_DEPTH_MAX){if(w->remove){errno=E2BIG;rc=-1;}else w->truncated=1;}
                else if(!(rc=walk(w,n,&st,depth+1))&&w->remove&&rmdir(w->path)&&errno!=ENOENT)rc=-1;
            }else if(!w->remove){if(S_ISREG(st.st_mode))w->bytes+=(uint64_t)st.st_size;}
            else if(unlink(w->path)){if(errno!=ENOENT)rc=-1;}   /* a link is removed itself, its target never */
            else if(S_ISREG(st.st_mode))w->bytes+=(uint64_t)st.st_size;
            w->path[len]=0;
            if(rc||w->truncated)break;
        }
        int er=errno;app_dir_close(d);errno=er;
        if(rc)return -1;
        if(!w->remove||!seen)return 0;
    }
    errno=ENOTEMPTY;return -1;
}
static int root_path(int root,char *out){
    static const AppPath which[ROOT_COUNT]={APP_PATH_PW_PREFIXES,APP_PATH_PW_PROFILES,APP_PATH_GAME_PROFILES,APP_PATH_CLOUD};
    return app_paths_build(which[root],0,NULL,out,PATH);
}
static int refuse(int error){diag_emit(DIAG_GAME_DATA,GAME_DATA_D_REFUSED,error);errno=error;return -1;}
int game_data_remove_dir(const char *path,uint64_t *bytes){
    if(!path){errno=EINVAL;return -1;}
    const char *slash=strrchr(path,'/');if(!slash||slash==path)return refuse(EPERM);
    size_t parent=(size_t)(slash-path),len=strlen(path);const char *name=slash+1;
    if(len>=PATH)return refuse(ENAMETOOLONG);
    char root[PATH];int found=-1;
    for(int r=ROOT_PREFIXES;r<=ROOT_CLOUD&&found<0;r+=ROOT_CLOUD-ROOT_PREFIXES)
        if(!root_path(r,root)&&strlen(root)==parent&&!strncmp(path,root,parent))found=r;
    if(found<0||!name_id(name,NULL,found==ROOT_CLOUD))return refuse(EPERM);
    struct stat rs,st;
    if(lstat(root,&rs))return errno==ENOENT?0:-1;
    if(!S_ISDIR(rs.st_mode))return refuse(ENOTDIR);   /* the root itself a link: nothing below it is ours to remove */
    if(lstat(path,&st))return errno==ENOENT?0:-1;
    if(S_ISLNK(st.st_mode))return unlink(path)&&errno!=ENOENT?-1:0;
    if(!S_ISDIR(st.st_mode))return refuse(ENOTDIR);
    Walk *w=memory_calloc(1,sizeof(*w));if(!w){errno=ENOMEM;return -1;}
    memcpy(w->path,path,len+1);w->remove=1;w->limit=GAME_DATA_REMOVE_MAX;
    int rc=walk(w,len,&st,0);if(!rc&&rmdir(path)&&errno!=ENOENT)rc=-1;
    int er=errno;if(bytes)*bytes+=w->bytes;memory_free(w);errno=er;return rc;
}
/* The files of one game in a root of files ("<root>/<base>"): the root must be a real directory (a link: refused, nothing below its
 * target touched), each name is looked up and unlinked relative to the opened root (a link itself, never a directory). For the
 * profile record "<stem>.bin" also its staging copy and its settings and executable choice files (game_profile.c)
 * with their staging copies. 1 something removed, 0 nothing there, -1 errno. */
static const char *const BESIDE[]={".bin.tmp",".x.bin",".x.bin.tmp",".y.bin",".y.bin.tmp",".exe.bin",".exe.bin.tmp",
                                  ".d.bin",".d.bin.tmp",".h.bin",".h.bin.tmp",".l.bin",".l.bin.tmp"};   /* 1.4.6: .h.bin live controller changes */
enum {BESIDE_COUNT=sizeof(BESIDE)/sizeof(BESIDE[0])};
static int remove_files(int root,const char *file,int beside,uint64_t *bytes){
    char dir[PATH],name[PATH];if(root_path(root,dir))return -1;size_t dl=strlen(dir),bl;
    if(strncmp(file,dir,dl)||file[dl]!='/'||!file[dl+1]||strchr(file+dl+1,'/'))return refuse(EPERM);
    const char *base=file+dl+1;bl=strlen(base);if(beside&&(bl<=4||strcmp(base+bl-4,".bin")))return refuse(EPERM);
    struct stat rs;if(lstat(dir,&rs))return errno==ENOENT?0:-1;
    if(!S_ISDIR(rs.st_mode))return refuse(ENOTDIR);   /* "profiles" a link: the files it leads to are not ours to remove */
    /* The GPU title's fstatat/unlinkat wrappers need a directory tracked by
     * openat. AppDir's native getdents stream uses plain open. */
    int fd=openat(AT_FDCWD,dir,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);if(fd<0)return -1;
    struct stat opened;
    if(fstat(fd,&opened)||!S_ISDIR(opened.st_mode)||!same(&opened,&rs)){close(fd);return refuse(ELOOP);}
    int rc=0;
    for(unsigned i=0;i<=(beside?BESIDE_COUNT:0u)&&rc>=0;++i){
        if(i&&snprintf(name,PATH,"%.*s%s",(int)(bl-4),base,BESIDE[i-1])>=PATH){rc=-1;errno=ENAMETOOLONG;break;}
        const char *n=i?name:base;struct stat st;
        if(fstatat(fd,n,&st,AT_SYMLINK_NOFOLLOW)){if(errno!=ENOENT)rc=-1;continue;}
        if(S_ISDIR(st.st_mode)){diag_emit(DIAG_GAME_DATA,GAME_DATA_D_REFUSED,EISDIR);errno=EISDIR;rc=-1;break;}
        if(unlinkat(fd,n,0)){if(errno!=ENOENT)rc=-1;continue;}
        if(S_ISREG(st.st_mode))*bytes+=(uint64_t)st.st_size;
        rc=1;
    }
    int er=errno;close(fd);errno=er;return rc;
}
static int cloud_path(uint32_t appid,char *out){
    char root[PATH],stem[GAME_ID_STEM_MAX];if(root_path(ROOT_CLOUD,root)||game_id_stem(appid,stem,sizeof(stem))<0)return -1;
    int n=GAME_ID_IS_STEAM(appid)?snprintf(out,PATH,"%s/%u",root,(unsigned)appid):snprintf(out,PATH,"%s/%s",root,stem);
    if(n<0||n>=PATH){errno=ENAMETOOLONG;return -1;}return 0;
}
static int exists(const char *path){struct stat st;return !lstat(path,&st);}
int game_data_purge(uint32_t appid,GameDataResult *r){
    GameDataResult x;memset(&x,0,sizeof(x));
    if(!game_id_valid(appid)){errno=EINVAL;if(r)*r=x;return -1;}
    char *p=memory_alloc(PATH);if(!p){errno=ENOMEM;if(r)*r=x;return -1;}
    for(unsigned part=GAME_DATA_PREFIX;part<=GAME_DATA_CLOUD;part<<=1){
        int rc=0,had=0;
        if(part==GAME_DATA_PREFIX||part==GAME_DATA_CLOUD){
            rc=part==GAME_DATA_PREFIX?app_paths_build(APP_PATH_PW_PREFIX,appid,NULL,p,PATH):cloud_path(appid,p);
            if(!rc){had=exists(p);rc=game_data_remove_dir(p,&x.bytes);}
        }else{
            rc=app_paths_build(part==GAME_DATA_PROFILE?APP_PATH_GAME_PROFILE:APP_PATH_PW_PROFILE,appid,NULL,p,PATH);
            if(!rc){rc=remove_files(part==GAME_DATA_PROFILE?ROOT_PROFILES:ROOT_PW_PROFILES,p,part==GAME_DATA_PROFILE,&x.bytes);had=rc>0;if(rc>0)rc=0;}
        }
        if(rc){++x.failed;if(!x.error)x.error=errno?errno:EIO;}
        else if(had)x.parts|=part;
    }
    memory_free(p);
    if(x.failed)diag_emit(DIAG_GAME_DATA,GAME_DATA_D_PURGE_FAILED,x.error);else diag_emit(DIAG_GAME_DATA,GAME_DATA_D_PURGED,mib(x.bytes));
    if(r)*r=x;
    if(x.failed){errno=x.error;return -1;}
    return 0;
}

/* ---------- scan ---------- */
static void found_add(Found *f,unsigned *n,uint32_t id,uint32_t part,GameDataScan *out){
    for(unsigned i=0;i<*n;++i)if(f[i].id==id){f[i].parts|=part;return;}
    if(*n>=GAME_DATA_FOUND_MAX){out->more=1;return;}
    f[*n].id=id;f[*n].parts=part;++*n;
}
static int list_root(int root,Found *f,unsigned *n,GameDataScan *out,atomic_int *cancel){
    char path[PATH];if(root_path(root,path))return -1;
    struct stat rs;if(lstat(path,&rs))return errno==ENOENT?0:-1;
    if(!S_ISDIR(rs.st_mode))return 0;   /* a root that is a link is never listed (nothing below it is touched) */
    AppDir *d=open_dir(path,&rs);if(!d)return errno==ENOENT?0:-1;
    static const char *const suffix[ROOT_COUNT]={NULL,".profile",".bin",NULL};
    static const uint32_t part[ROOT_COUNT]={GAME_DATA_PREFIX,GAME_DATA_PW_PROFILE,GAME_DATA_PROFILE,GAME_DATA_CLOUD};
    int rc=0;
    for(unsigned seen=0;;){
        if(stopped(cancel)){errno=ECANCELED;rc=-1;break;}
        errno=0;const char *e=app_dir_next(d,NULL);if(!e){if(errno)rc=-1;break;}
        if(dots(e))continue;
        if(++seen>GAME_DATA_DIR_ENTRIES){out->more=1;break;}
        uint32_t id=name_id(e,suffix[root],root==ROOT_CLOUD);
        for(unsigned i=0;!id&&root==ROOT_PROFILES&&i<BESIDE_COUNT;++i)id=name_id(e,BESIDE[i],0);   /* also a game with only files beside a record */
        if(root==ROOT_CLOUD&&GAME_ID_IS_STEAM(id)&&(e[0]<'0'||e[0]>'9'))id=0;   /* Steam keeps its state under the bare AppID */
        if(id&&game_id_valid(id))found_add(f,n,id,part[root],out);else ++out->skipped;
    }
    int er=errno;app_dir_close(d);errno=er;return rc;
}
static void measure(GameDataItem *it,Walk *w){
    char path[PATH];struct stat st;
    for(unsigned part=GAME_DATA_PREFIX;part<=GAME_DATA_CLOUD&&!w->truncated;part<<=1){
        if(!(it->parts&part))continue;
        int rc=part==GAME_DATA_PREFIX?app_paths_build(APP_PATH_PW_PREFIX,it->appid,NULL,path,PATH):part==GAME_DATA_CLOUD?cloud_path(it->appid,path):
               app_paths_build(part==GAME_DATA_PROFILE?APP_PATH_GAME_PROFILE:APP_PATH_PW_PROFILE,it->appid,NULL,path,PATH);
        if(rc)continue;
        size_t pl=strlen(path);
        if(part==GAME_DATA_PROFILE&&pl>4&&pl+16<PATH)   /* the files beside the record count too (a game may have only those) */
            for(unsigned i=0;i<BESIDE_COUNT;++i){memcpy(w->path,path,pl-4);strcpy(w->path+pl-4,BESIDE[i]);if(!lstat(w->path,&st)&&S_ISREG(st.st_mode))it->bytes+=(uint64_t)st.st_size;}
        if(lstat(path,&st))continue;
        if(S_ISREG(st.st_mode)){it->bytes+=(uint64_t)st.st_size;continue;}
        if(!S_ISDIR(st.st_mode)||(part!=GAME_DATA_PREFIX&&part!=GAME_DATA_CLOUD))continue;
        size_t len=strlen(path);memcpy(w->path,path,len+1);w->bytes=0;
        (void)walk(w,len,&st,0);it->bytes+=w->bytes;   /* an unreadable corner counts as what was measured */
    }
}
int game_data_scan(const uint32_t *keep,unsigned keep_count,int keep_local,int measure_sizes,GameDataScan *out,atomic_int *cancel){
    if(!out||(keep_count&&!keep)){errno=EINVAL;return -1;}
    memset(out,0,sizeof(*out));
    Found *f=memory_calloc(GAME_DATA_FOUND_MAX,sizeof(*f));if(!f){errno=ENOMEM;return -1;}
    unsigned n=0;int rc=0;
    for(int r=0;r<ROOT_COUNT&&!rc;++r)rc=list_root(r,f,&n,out,cancel);
    if(rc){int er=errno;memory_free(f);diag_emit(DIAG_GAME_DATA,GAME_DATA_D_SCAN_FAILED,er);errno=er;return -1;}
    for(unsigned i=1;i<n;++i){Found t=f[i];unsigned j=i;while(j&&f[j-1].id>t.id){f[j]=f[j-1];--j;}f[j]=t;}
    for(unsigned i=0;i<n;++i){
        int kept=keep_local&&GAME_ID_PROVIDER(f[i].id)==PROVIDER_LOCAL;
        for(unsigned k=0;k<keep_count&&!kept;++k)kept=keep[k]==f[i].id;
        if(kept){++out->kept;continue;}
        if(out->count>=GAME_DATA_MAX){out->more=1;continue;}
        GameDataItem *it=&out->items[out->count++];it->appid=f[i].id;it->parts=f[i].parts;
    }
    memory_free(f);
    if(measure_sizes){
        Walk *w=memory_calloc(1,sizeof(*w));if(!w){errno=ENOMEM;return -1;}
        w->limit=GAME_DATA_WALK_MAX;w->cancel=cancel;
        for(uint32_t i=0;i<out->count&&!w->truncated;++i){if(stopped(cancel)){memory_free(w);errno=ECANCELED;return -1;}measure(&out->items[i],w);}
        out->at_least=(uint8_t)(w->truncated!=0);memory_free(w);
        for(uint32_t i=0;i<out->count;++i)out->bytes+=out->items[i].bytes;
    }
    diag_emit(DIAG_GAME_DATA,GAME_DATA_D_SCAN,(int)out->count);
    if(measure_sizes)diag_emit(DIAG_GAME_DATA,GAME_DATA_D_SCAN_MIB,mib(out->bytes));
    if(out->at_least||out->more)diag_emit(DIAG_GAME_DATA,GAME_DATA_D_SCAN_LIMIT,(out->at_least?1:0)|(out->more?2:0));
    if(out->skipped)diag_emit(DIAG_GAME_DATA,GAME_DATA_D_SKIPPED,(int)(out->skipped>99999u?99999u:out->skipped));
    return 0;
}
