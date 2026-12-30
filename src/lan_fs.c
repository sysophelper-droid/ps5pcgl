/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(platform): Verified directory access for HTTP and FTP | Sprawdzanie dostępu do katalogów przez HTTP i FTP */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE
#endif
#include "lan_fs.h"
#include "steam_private.h"
#include "diagnostics.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define DIR_FLAGS (O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_NONBLOCK)
static int safe_char(int c){return (c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||(c&&strchr(" _.,'()+&!#@=~[]{}-",c));}
int lan_fs_name_check(const char *name,size_t n){
    if(!name||!n||n>LAN_FS_NAME_MAX||name[0]=='.'||name[0]==' '||name[n-1]=='.'||name[n-1]==' ')return 0;
    if(steam_private_component(name,n))return 0;
    for(size_t i=0;i<n;++i)if(!safe_char((unsigned char)name[i]))return 0;
    size_t p=sizeof(LAN_FS_PART)-1;if(n>=p&&!strncasecmp(name+n-p,LAN_FS_PART,p))return 0;
    return storage_name_component_check(name,n)==STORAGE_NAME_OK;
}
int lan_fs_path_check(const char *path){
    if(!path)return 0;size_t n=strlen(path);if(!n||n>=LAN_FS_REL_MAX)return 0;
    unsigned depth=0;const char *p=path;
    while(1){const char *s=strchr(p,'/');size_t k=s?(size_t)(s-p):strlen(p);if(!lan_fs_name_check(p,k)||++depth>LAN_FS_DEPTH_MAX)return 0;if(!s)return 1;p=s+1;}
}
/* An import folder name: a name that is not one of the folders the scan of local games skips or owns. */
int lan_fs_folder_ok(const char *name){
    size_t n=strlen(name);
    return lan_fs_name_check(name,n)&&strcasecmp(name,"ps5pcgamelauncher")&&strcasecmp(name,"ps5steam")&&strcasecmp(name,LAN_FS_IMPORT_DIR)&&
           strcasecmp(name,"Games")&&strcasecmp(name,"System Volume Information");
}
/* Both protocols expose the same two trees. Games may already contain UTF-8
 * names. Newly created components use the stricter import rules. */
int lan_fs_visible_name(int games,const char *name,size_t n){
    if(!games)return lan_fs_name_check(name,n);
    return n&&n<256&&name[0]!='.'&&!steam_private_component(name,n)&&storage_name_component_check(name,n)==STORAGE_NAME_OK;
}
int lan_fs_tree_path(int games,const char *path){
    const char *slash=strchr(path,'/');
    if(!games)return lan_fs_name_check(path,slash?(size_t)(slash-path):strlen(path))&&(!slash||lan_fs_path_check(slash+1));
    if(strlen(path)>=LAN_FS_REL_MAX)return 0;
    unsigned depth=0;
    for(const char *p=path;;p=slash+1){
        slash=strchr(p,'/');
        if(++depth>LAN_FS_DEPTH_MAX||!lan_fs_visible_name(1,p,slash?(size_t)(slash-p):strlen(p)))return 0;
        if(!slash)return 1;
    }
}
int lan_fs_game_destination(const char *path){
    const char *leaf=strrchr(path,'/');
    if(!leaf||!lan_fs_tree_path(1,path)||!lan_fs_name_check(leaf+1,strlen(leaf+1)))return 0;
    char game[256];size_t n=strcspn(path,"/");memcpy(game,path,n);game[n]=0;
    return strcasecmp(game,"$RECYCLE.BIN")&&strcasecmp(game,"System Volume Information")&&
           strcasecmp(game,"ps5pcgamelauncher")&&strcasecmp(game,"ps5steam");
}
int lan_fs_entry(int dir,uint64_t dev,const char *name,struct stat *st){
    if(lan_fs_statat(dir,name,st))return -1;
    if((uint64_t)st->st_dev!=dev||!(S_ISDIR(st->st_mode)||(S_ISREG(st->st_mode)&&lan_fs_links_ok(st->st_nlink)&&st->st_size>=0))){
        errno=ESTALE;return -1;
    }
    return 0;
}
int lan_fs_library(const atomic_int *stop,const StorageTarget *t,int mount,const char *local_dir){
    if(t->kind!=STORAGE_KIND_INTERNAL){char best[256];return lan_fs_games_root(stop,mount,t->dev,best);}
    int dir=lan_fs_absolute_dir(stop,local_dir,NULL);LanFsNode node;
    if(dir>=0&&(lan_fs_identify(dir,&node)||node.dev!=t->dev)){lan_fs_close(dir);errno=EXDEV;return -1;}
    return dir;
}
/* The title has no usable *at family (including _openat, EINVAL with a
 * directory fd). Keep a path only for the lifetime of an owned directory
 * descriptor. No chdir: the library scan and up to three FTP sessions run
 * concurrently with HTTP. Host builds normally keep their kernel *at calls. */
#if (defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP) || defined(LAN_FS_TEST_PATHS)
#define LAN_CHECKED_PATHS 1
/* Mounts + recursive verification + FTP workers resolving two paths + scan. */
static struct {int fd;char path[STORAGE_PATH_MAX];} directories[64];
static pthread_mutex_t directory_lock=PTHREAD_MUTEX_INITIALIZER;
static int remember_dir(int fd,const char *path){
    pthread_mutex_lock(&directory_lock);
    for(unsigned i=0;i<sizeof(directories)/sizeof(*directories);++i){
        if(directories[i].path[0])continue;
        directories[i].fd=fd;strcpy(directories[i].path,path);
        pthread_mutex_unlock(&directory_lock);return fd;
    }
    pthread_mutex_unlock(&directory_lock);close(fd);errno=EMFILE;return -1;
}
static int directory_path(int fd,char *out){
    pthread_mutex_lock(&directory_lock);
    for(unsigned i=0;i<sizeof(directories)/sizeof(*directories);++i){
        if(!directories[i].path[0]||directories[i].fd!=fd)continue;
        if(out)strcpy(out,directories[i].path);else memset(directories[i].path,0,sizeof(directories[i].path));
        pthread_mutex_unlock(&directory_lock);return 0;
    }
    pthread_mutex_unlock(&directory_lock);errno=EBADF;return -1;
}
/* Refuse a link anywhere in the parent chain, even if it points back to
 * the original directory. A missing parent must never pass an absence test. */
static int checked_path(int fd,const char *name,char path[STORAGE_PATH_MAX]){
    if(!name||!*name||strchr(name,'/')||!strcmp(name,"..")){errno=EINVAL;return -1;}
    if(directory_path(fd,path))return -1;
    struct stat named,opened;
    for(char *p=path+1;;){
        char *end=strchr(p,'/');if(end)*end=0;
        if(lstat(path,&named)){if(errno==ENOENT)errno=ESTALE;return -1;}
        if(!S_ISDIR(named.st_mode)){errno=S_ISLNK(named.st_mode)?ELOOP:ENOTDIR;return -1;}
        if(!end)break;*end='/';p=end+1;
    }
    if(fstat(fd,&opened))return -1;
    if(!lan_fs_same(lan_fs_node(&opened),lan_fs_node(&named))){errno=ESTALE;return -1;}
    if(strcmp(name,".")){
        size_t n=strlen(path),k=strlen(name);
        if(n+1+k>=STORAGE_PATH_MAX){errno=ENAMETOOLONG;return -1;}
        path[n]='/';memcpy(path+n+1,name,k+1);
    }
    return 0;
}
static int checked_match(int parent,const char *name,char *path,int fd,int dir,struct stat *named){
    struct stat opened;
    return !fstat(fd,&opened)&&(dir?S_ISDIR(opened.st_mode):S_ISREG(opened.st_mode))&&
           (parent<0||!checked_path(parent,name,path))&&!lstat(path,named)&&
           (dir?S_ISDIR(named->st_mode):S_ISREG(named->st_mode))&&lan_fs_same(lan_fs_node(named),lan_fs_node(&opened));
}
static int checked_open(int parent,const char *name,int flags,mode_t mode){
    char path[STORAGE_PATH_MAX];struct stat named;
    int dir=(flags&O_DIRECTORY)!=0;
    if(parent<0){
        /* Only the first, absolute component of lan_fs_absolute_dir. */
        if(!dir||name[0]!='/'||strchr(name+1,'/')||strlen(name)>=sizeof(path)){errno=EINVAL;return -1;}
        strcpy(path,name);
    }else if(checked_path(parent,name,path))return -1;
    if(!(flags&O_CREAT)){
        if(lstat(path,&named))return -1;
        if(S_ISLNK(named.st_mode)){errno=ELOOP;return -1;}
        if(dir?!S_ISDIR(named.st_mode):!S_ISREG(named.st_mode)){errno=dir?ENOTDIR:ENXIO;return -1;}
    }else if(!(flags&O_EXCL)){errno=EINVAL;return -1;}
    int fd=open(path,flags,mode);
    if(fd<0&&dir&&(errno==EINVAL||errno==EOPNOTSUPP))fd=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);
    if(fd<0)return -1;
    /* In particular check an exclusive staging file before any body bytes. */
    if(!checked_match(parent,name,path,fd,dir,&named)){
        /* O_CREAT requires O_EXCL above. Recheck the path while the fd pins the new inode. */
        if(!dir&&(flags&O_CREAT)&&checked_match(parent,name,path,fd,0,&named)&&!named.st_size)
            (void)unlink(path);
        close(fd);errno=ESTALE;return -1;
    }
    return dir?remember_dir(fd,path):fd;
}
int lan_fs_openat(int fd,const char *name,int flags,mode_t mode){
    if(fd<0){errno=EBADF;return -1;}return checked_open(fd,name,flags,mode);
}
int lan_fs_mkdirat(int fd,const char *name,mode_t mode){
    char path[STORAGE_PATH_MAX];return checked_path(fd,name,path)?-1:mkdir(path,mode);
}
int lan_fs_statat(int fd,const char *name,struct stat *st){
    char path[STORAGE_PATH_MAX];return checked_path(fd,name,path)?-1:lstat(path,st);
}
int lan_fs_unlinkat(int fd,const char *name,int flags){
    char path[STORAGE_PATH_MAX];
    if(checked_path(fd,name,path))return -1;
    return flags==AT_REMOVEDIR?rmdir(path):unlink(path);
}
static int checked_rename(const atomic_int *stop,int from,const char *name,int to,const char *leaf){
    char src[STORAGE_PATH_MAX],dst[STORAGE_PATH_MAX];struct stat st;
    if(checked_path(from,name,src)||checked_path(to,leaf,dst)||lstat(src,&st))return -1;
    if(!S_ISDIR(st.st_mode)&&!(S_ISREG(st.st_mode)&&lan_fs_links_ok(st.st_nlink))){errno=ESTALE;return -1;}
    /* Title libc has no exclusive rename. HTTP and FTP hold the same writer
     * lock, but an independent local writer could still race this check. */
    if(!lstat(dst,&st)){errno=EEXIST;return -1;}
    if(errno!=ENOENT||lan_fs_stopped(stop))return -1;
    return rename(src,dst);
}
#else
int lan_fs_openat(int fd,const char *name,int flags,mode_t mode){return openat(fd,name,flags,mode);}
int lan_fs_mkdirat(int fd,const char *name,mode_t mode){return mkdirat(fd,name,mode);}
int lan_fs_statat(int fd,const char *name,struct stat *st){return fstatat(fd,name,st,AT_SYMLINK_NOFOLLOW);}
int lan_fs_unlinkat(int fd,const char *name,int flags){return unlinkat(fd,name,flags);}
#endif
int lan_fs_links_ok(uint64_t links){
#ifdef LAN_CHECKED_PATHS
    return links<=1; /* Title PFS can report zero for a named regular file. */
#else
    return links==1;
#endif
}
int lan_fs_stopped(const atomic_int *stop){if(!atomic_load(stop))return 0;errno=ECANCELED;return 1;}
void lan_fs_close(int fd){
    if(fd<0)return;
    int e=errno;
#ifdef LAN_CHECKED_PATHS
    (void)directory_path(fd,NULL);
#endif
    close(fd);errno=e;
}
LanFsNode lan_fs_node(const struct stat *st){return (LanFsNode){(uint64_t)st->st_dev,(uint64_t)st->st_ino};}
int lan_fs_same(LanFsNode a,LanFsNode b){return a.dev==b.dev&&a.ino==b.ino;}
#ifdef LAN_WEB_TEST
static atomic_int test_metadata,test_fail_unlink;
void lan_fs_test_publish(LanFsMetadata metadata,int fail_unlink){
    atomic_store(&test_metadata,metadata);atomic_store(&test_fail_unlink,fail_unlink);
}
#endif
LanFsMetadata lan_fs_metadata(const StorageTarget *t){
#ifdef LAN_WEB_TEST
    LanFsMetadata mode=atomic_load(&test_metadata);if(mode)return mode;
#endif
    /* lan_fs_mount populates fs from the opened volume's statfs. */
    if(t->fs==STORAGE_FS_FAT)return LAN_FS_METADATA_FAT;
    return t->fs==STORAGE_FS_EXFAT?LAN_FS_METADATA_SECONDS:LAN_FS_METADATA_EXACT;
}
LanFsMetadata lan_fs_coarse_metadata(const StorageTarget *t){
    /* Staging and open-file checks keep the stricter whole-second comparison. */
    return lan_fs_metadata(t)?LAN_FS_METADATA_SECONDS:LAN_FS_METADATA_EXACT;
}
LanFsStamp lan_fs_stamp(const struct stat *st){
#if defined(__APPLE__)
    struct timespec mtime=st->st_mtimespec;
#else
    struct timespec mtime=st->st_mtim;
#endif
    return (LanFsStamp){lan_fs_node(st),(uint64_t)st->st_size,mtime};
}
int lan_fs_same_stamp(LanFsStamp a,LanFsStamp b,LanFsMetadata mode){
    if(a.node.dev!=b.node.dev||a.size!=b.size)return 0;
    if(mode==LAN_FS_METADATA_FAT){
        struct timespec early=a.mtime,late=b.mtime;
        if(early.tv_sec>late.tv_sec){early=b.mtime;late=a.mtime;}
        uint64_t seconds=(uint64_t)late.tv_sec-(uint64_t)early.tv_sec;
        return seconds<2||(seconds==2&&late.tv_nsec<=early.tv_nsec);
    }
    return a.mtime.tv_sec==b.mtime.tv_sec&&
           (mode==LAN_FS_METADATA_SECONDS||(a.node.ino==b.node.ino&&a.mtime.tv_nsec==b.mtime.tv_nsec));
}
int lan_fs_same_file(int dir,const char *name,LanFsNode node){
    struct stat st;return !lan_fs_statat(dir,name,&st)&&S_ISREG(st.st_mode)&&lan_fs_same(lan_fs_node(&st),node);
}
int lan_fs_same_staged(const StorageTarget *target,int dir,const char *name,const struct stat *before){
    struct stat st;
    return !lan_fs_statat(dir,name,&st)&&S_ISREG(st.st_mode)&&lan_fs_links_ok(st.st_nlink)&&st.st_size>=0&&
           lan_fs_same_stamp(lan_fs_stamp(before),lan_fs_stamp(&st),lan_fs_coarse_metadata(target));
}
int lan_fs_identify(int fd,LanFsNode *out){
    struct stat st;if(fstat(fd,&st))return -1;
    if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}*out=lan_fs_node(&st);return 0;
}
int lan_fs_dir_at(int parent,const char *name,uint64_t dev){
    int fd=lan_fs_openat(parent,name,DIR_FLAGS,0);if(fd<0)return -1;
    LanFsNode got;if(lan_fs_identify(fd,&got)){lan_fs_close(fd);return -1;}
    if(dev&&got.dev!=dev){lan_fs_close(fd);errno=EXDEV;return -1;}
    return fd;
}
int lan_fs_absolute_dir(const atomic_int *stop,const char *path,int *parent){
    if(*path!='/'||path[1]=='/'){errno=EINVAL;return -1;}
    int fd=-1;
    for(const char *p=path+1;*p;){
        char part[STORAGE_PATH_MAX];const char *slash=strchr(p,'/');size_t n=slash?(size_t)(slash-p):strlen(p);
        if(!n||n+1>=sizeof(part)||(n==1&&p[0]=='.')||(n==2&&p[0]=='.'&&p[1]=='.')){lan_fs_close(fd);errno=EINVAL;return -1;}
        part[0]='/';memcpy(part+1,p,n);part[n+1]=0;
        int child=-1;
        if(!lan_fs_stopped(stop)){
            if(fd>=0)child=lan_fs_dir_at(fd,part+1,0);
#ifdef LAN_CHECKED_PATHS
            else child=checked_open(-1,part,DIR_FLAGS,0);
#else
            else child=open(part,DIR_FLAGS);
#endif
        }
        LanFsNode got;if(child>=0&&fd<0&&lan_fs_identify(child,&got)){lan_fs_close(child);child=-1;}
        if(child>=0&&parent&&(!slash||!slash[1])){*parent=fd;return child;}
        lan_fs_close(fd);fd=child;if(fd<0||!slash)break;p=slash+1;
    }
    if(!path[1]){errno=EINVAL;return -1;}
    return fd;
}
DIR *lan_fs_read_dir(int fd,uint64_t dev){
    int stream=lan_fs_dir_at(fd,".",dev);if(stream<0)return NULL;
#ifdef LAN_CHECKED_PATHS
    (void)directory_path(stream,NULL); /* closedir owns the fd on success */
#endif
    DIR *d=fdopendir(stream);if(!d)lan_fs_close(stream);return d;
}
/* Skips dot entries but preserves EOF vs read failure. The caller owns the directory stream. */
struct dirent *lan_fs_next_entry(const atomic_int *stop,DIR *d,unsigned *budget){
    for(;;){
        if(lan_fs_stopped(stop))return NULL;errno=0;struct dirent *e=readdir(d);if(!e)return NULL;
        if(!strcmp(e->d_name,".")||!strcmp(e->d_name,".."))continue;
        if(!*budget){errno=E2BIG;return NULL;}--*budget;return e;
    }
}
int lan_fs_mount(const atomic_int *stop,StorageTarget *t){
    if(!t->mount[0]){errno=ENOENT;return -1;}
    int parent=-1,fd=lan_fs_absolute_dir(stop,t->mount,&parent);
    if(fd<0){t->error=errno;if(errno!=ENOENT)t->status=STORAGE_STATUS_IO_ERROR;return -1;}
    int rc=storage_target_presence_fd(t,fd,parent);lan_fs_close(parent);
    if(rc){lan_fs_close(fd);return -1;}return fd;
}
int lan_fs_current_mount(const atomic_int *stop,const StorageTarget *t,int mount){
    int fd=lan_fs_absolute_dir(stop,t->mount,NULL);if(fd<0)return -1;
    LanFsNode current,opened;int rc=lan_fs_identify(fd,&current)||lan_fs_identify(mount,&opened)||!lan_fs_same(current,opened);
    lan_fs_close(fd);if(rc)errno=ESTALE;return rc?-1:0;
}
int lan_fs_import_base(const atomic_int *stop,const StorageTarget *t,int mount,const char *internal_parent){
    int base=t->kind==STORAGE_KIND_INTERNAL?lan_fs_absolute_dir(stop,internal_parent,NULL):lan_fs_dir_at(mount,".",t->dev);
    if(base<0)return -1;
    LanFsNode n;if(lan_fs_identify(base,&n)||n.dev!=t->dev){lan_fs_close(base);errno=EXDEV;return -1;}return base;
}
/* The regular library scan can see a drive whose anchored LAN walk fails.
 * Report each stage on a private copy. No server, directory creation or writes. */
void lan_fs_diagnose(const atomic_int *stop,const StorageTargetList *targets,const char *internal_parent)
{
    if(atomic_load(stop))return;
    int saved=errno;
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
    diag_emit(DIAG_LOCAL_SCAN,46,128); /* checked paths */
#endif
    for(unsigned i=0;i<targets->count&&i<STORAGE_TARGET_MAX&&!atomic_load(stop);++i){
        StorageTarget t=targets->targets[i];
        if(t.status==STORAGE_STATUS_ABSENT)continue;
        int code=100+(int)i*10;
        diag_emit(DIAG_LOCAL_SCAN,code,t.status);
        int mount=lan_fs_mount(stop,&t);
        diag_emit(DIAG_LOCAL_SCAN,code+1,mount<0?errno:0);
        if(mount<0)continue;
        struct stat st;
        int rc=lan_fs_statat(mount,".",&st);
        diag_emit(DIAG_LOCAL_SCAN,code+2,rc?errno:0);
        int base=lan_fs_import_base(stop,&t,mount,internal_parent);
        diag_emit(DIAG_LOCAL_SCAN,code+3,base<0?errno:0);
        if(base>=0){
            uint64_t usable;
            rc=lan_fs_space(stop,&t,base,1,LAN_FS_SLACK,&usable);
            diag_emit(DIAG_LOCAL_SCAN,code+4,rc?errno:0);
            lan_fs_close(base);
        }
        DIR *d=lan_fs_stopped(stop)?NULL:lan_fs_read_dir(mount,t.dev);
        int error=d?0:errno;
        if(d){
            unsigned budget=4;
            while(budget)if(!lan_fs_next_entry(stop,d,&budget)){error=errno;break;}
            closedir(d);
        }
        diag_emit(DIAG_LOCAL_SCAN,code+5,error);
        lan_fs_close(mount);
    }
    errno=saved;
}

/* Use the same byte-order first case variant of Games as the local library. */
int lan_fs_games_root(const atomic_int *stop,int mount,uint64_t dev,char best[256]){
    DIR *d=lan_fs_read_dir(mount,dev);if(!d)return -1;
    struct dirent *e;unsigned budget=LAN_FS_WALK_MAX;best[0]=0;
    while((e=lan_fs_next_entry(stop,d,&budget))){
        if(!storage_name_compare_fold(e->d_name,"Games")&&(!best[0]||strcmp(e->d_name,best)<0))snprintf(best,256,"%s",e->d_name);
    }
    int error=errno;closedir(d);if(error){errno=error;return -1;}
    if(!best[0]){errno=ENOENT;return -1;}
    int fd=lan_fs_dir_at(mount,best,dev);
    if(fd<0&&errno==ENOENT)errno=ESTALE;
    return fd;
}
int lan_fs_absent(int fd,const char *name){
    struct stat st;if(!lan_fs_statat(fd,name,&st)){errno=EEXIST;return -1;}return errno==ENOENT?0:-1;
}
int lan_fs_space(const atomic_int *stop,const StorageTarget *t,int dir,unsigned entries,uint64_t slack,uint64_t *usable){
    uint64_t free_bytes;uint32_t block;
    if(lan_fs_stopped(stop)||storage_space_fd(dir,&free_bytes,NULL,&block))return -1;
    uint64_t reserve=storage_target_reserve(t),metadata=(uint64_t)entries*(block<4096u?4096u:block);
    if(free_bytes<=reserve||free_bytes-reserve<=slack||free_bytes-reserve-slack<=metadata){errno=ENOSPC;return -1;}
    *usable=free_bytes-reserve-slack-metadata;return 0;
}
int lan_fs_require_space(const atomic_int *stop,const StorageTarget *t,int dir,uint64_t bytes,unsigned entries,uint64_t slack){
    uint64_t usable;if(lan_fs_space(stop,t,dir,entries,slack,&usable))return -1;
    if(bytes>usable){errno=ENOSPC;return -1;}return 0;
}
int lan_fs_replace(int dir,const char *temp,LanFsStamp staged,const char *name,LanFsStamp previous){
    struct stat a,b;
    if(strchr(temp,'/')||strchr(name,'/')||lan_fs_statat(dir,temp,&a)||lan_fs_statat(dir,name,&b)||
       !S_ISREG(a.st_mode)||!S_ISREG(b.st_mode)||!lan_fs_links_ok(a.st_nlink)||!lan_fs_links_ok(b.st_nlink)||
       !(b.st_mode&0222)||((a.st_mode^b.st_mode)&0777)||!lan_fs_same_stamp(staged,lan_fs_stamp(&a),LAN_FS_METADATA_EXACT)||
       !lan_fs_same_stamp(previous,lan_fs_stamp(&b),LAN_FS_METADATA_EXACT)){errno=ESTALE;return -1;}
#ifdef LAN_CHECKED_PATHS
    char src[STORAGE_PATH_MAX],dst[STORAGE_PATH_MAX];
    if(checked_path(dir,temp,src)||checked_path(dir,name,dst))return -1;
    return rename(src,dst);
#else
    return renameat(dir,temp,dir,name);
#endif
}
int lan_fs_rename(const atomic_int *stop,int from,const char *name,int to,const char *leaf){
    if(lan_fs_stopped(stop))return -1;
#ifdef LAN_CHECKED_PATHS
    return checked_rename(stop,from,name,to,leaf);
#else
#if defined(__APPLE__)
    if(!renameatx_np(from,name,to,leaf,RENAME_EXCL))return 0;
    if(errno!=ENOTSUP&&errno!=EOPNOTSUPP)return -1;
#elif defined(__linux__)
    return renameat2(from,name,to,leaf,RENAME_NOREPLACE);
#endif
    /* FreeBSD and macOS exFAT lack exclusive rename. LAN writes are serialized. */
    if(lan_fs_absent(to,leaf)||lan_fs_stopped(stop))return -1;
    return renameat(from,name,to,leaf);
#endif
}
int lan_fs_publish_file(const atomic_int *stop,const StorageTarget *target,int from,const char *name,int to,const char *leaf,
                        const struct stat *before,struct stat *after,int *owns_temp){
    int linked=0;
    if(lan_fs_stopped(stop))return -1;
#if !defined(LAN_CHECKED_PATHS) && !defined(__APPLE__) && !defined(__linux__)
    if(!linkat(from,name,to,leaf,0))linked=1;
    else if(errno!=EOPNOTSUPP&&errno!=ENOSYS&&errno!=EPERM&&errno!=EINVAL)return -1;
#endif
#ifdef LAN_WEB_TEST
    if(!linked&&atomic_load(&test_fail_unlink)){
        if(linkat(from,name,to,leaf,0))return -1;
        linked=1;
    }
#endif
    if(!linked&&lan_fs_rename(stop,from,name,to,leaf))return -1;
    *owns_temp=0;
    if(linked){
        if(!lan_fs_same_file(from,name,lan_fs_node(before))){errno=ESTALE;return -1;}
#ifdef LAN_WEB_TEST
        if(atomic_load(&test_fail_unlink)){errno=EIO;return -1;}
#endif
        if(lan_fs_unlinkat(from,name,0))return -1;
    }
    if(lan_fs_statat(to,leaf,after))return -1;
    if(!S_ISREG(after->st_mode)||!lan_fs_links_ok(after->st_nlink)||after->st_size<0||
       !lan_fs_same_stamp(lan_fs_stamp(before),lan_fs_stamp(after),lan_fs_coarse_metadata(target))){errno=ESTALE;return -1;}
    return 0;
}

static pthread_mutex_t writer=PTHREAD_MUTEX_INITIALIZER;
int lan_fs_try_write(void){return pthread_mutex_trylock(&writer);}
void lan_fs_begin_write(void){pthread_mutex_lock(&writer);}
void lan_fs_end_write(void){pthread_mutex_unlock(&writer);}
