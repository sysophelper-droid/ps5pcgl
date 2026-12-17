/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(platform): Anchored filesystem access for LAN imports | Dostęp do plików importu przez deskryptory katalogów */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE
#endif
#include "lan_fs.h"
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
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
#include <sys/syscall.h>
int sceKernelDlsym(int handle,const char *symbol,void **address);
int _openat(int fd,const char *path,int flags,...);
static pthread_once_t fs_kernel_once=PTHREAD_ONCE_INIT;
static struct {
    int (*syscall)(int,...);
    off_t (*quad_syscall)(quad_t,...);
    int (*mkdirat)(int,const char *,mode_t);
    int (*fstatat)(int,const char *,struct stat *,int);
    int (*unlinkat)(int,const char *,int);
    int (*renameat)(int,const char *,int,const char *);
    int (*linkat)(int,const char *,int,const char *,int);
} fs_kernel;
static void *fs_kernel_symbol(const char *name){
    void *symbol=NULL;int (*volatile lookup)(int,const char *,void **)=sceKernelDlsym;
    return lookup&&!lookup(0x2001,name,&symbol)?symbol:NULL;
}
static void fs_kernel_init(void){
    int saved=errno;
    fs_kernel.syscall=(int (*)(int,...))fs_kernel_symbol("syscall");
    fs_kernel.quad_syscall=(off_t (*)(quad_t,...))fs_kernel_symbol("__syscall");
    fs_kernel.mkdirat=(int (*)(int,const char *,mode_t))fs_kernel_symbol("mkdirat");
    fs_kernel.fstatat=(int (*)(int,const char *,struct stat *,int))fs_kernel_symbol("fstatat");
    fs_kernel.unlinkat=(int (*)(int,const char *,int))fs_kernel_symbol("unlinkat");
    fs_kernel.renameat=(int (*)(int,const char *,int,const char *))fs_kernel_symbol("renameat");
    fs_kernel.linkat=(int (*)(int,const char *,int,const char *,int))fs_kernel_symbol("linkat");
    errno=saved;
}
/* Resolve only against the title's libkernel. The SDK's libkernel_sys stubs
 * are unavailable to titles and the GPU libc's *at shims rebuild paths. */
static int fs_at(long number,long a,const char *b,long c,long d,long e){
    pthread_once(&fs_kernel_once,fs_kernel_init);
    if(fs_kernel.syscall)return fs_kernel.syscall((int)number,a,b,c,d,e);
    if(fs_kernel.quad_syscall)return (int)fs_kernel.quad_syscall(number,a,b,c,d,e);
    switch(number){
    case SYS_openat:return _openat((int)a,b,(int)c,(mode_t)d);
    case SYS_mkdirat:if(fs_kernel.mkdirat)return fs_kernel.mkdirat((int)a,b,(mode_t)c);break;
    case SYS_fstatat:if(fs_kernel.fstatat)return fs_kernel.fstatat((int)a,b,(struct stat *)c,(int)d);break;
    case SYS_unlinkat:if(fs_kernel.unlinkat)return fs_kernel.unlinkat((int)a,b,(int)c);break;
    case SYS_renameat:if(fs_kernel.renameat)return fs_kernel.renameat((int)a,b,(int)c,(const char *)d);break;
    case SYS_linkat:if(fs_kernel.linkat)return fs_kernel.linkat((int)a,b,(int)c,(const char *)d,(int)e);break;
    }
    errno=ENOSYS;return -1;
}
#define fs_openat(fd,n,f,m) fs_at(SYS_openat,fd,n,f,m,0)
#define fs_mkdirat(fd,n,m) fs_at(SYS_mkdirat,fd,n,m,0,0)
#define fs_statat(fd,n,s) fs_at(SYS_fstatat,fd,n,(long)(s),AT_SYMLINK_NOFOLLOW,0)
#define fs_unlinkat(fd,n,f) fs_at(SYS_unlinkat,fd,n,f,0,0)
#define fs_renameat(fd,n,to,leaf) fs_at(SYS_renameat,fd,n,to,(long)(leaf),0)
#define fs_linkat(fd,n,to,leaf) fs_at(SYS_linkat,fd,n,to,(long)(leaf),0)
#else
#define fs_openat openat
#define fs_mkdirat mkdirat
#define fs_statat(fd,n,s) fstatat(fd,n,s,AT_SYMLINK_NOFOLLOW)
#define fs_unlinkat unlinkat
#define fs_renameat renameat
#define fs_linkat(fd,n,to,leaf) linkat(fd,n,to,leaf,0)
#endif

int lan_fs_openat(int fd,const char *name,int flags,mode_t mode){return fs_openat(fd,name,flags,mode);}
int lan_fs_mkdirat(int fd,const char *name,mode_t mode){return fs_mkdirat(fd,name,mode);}
int lan_fs_statat(int fd,const char *name,struct stat *st){return fs_statat(fd,name,st);}
int lan_fs_unlinkat(int fd,const char *name,int flags){return fs_unlinkat(fd,name,flags);}
int lan_fs_stopped(const atomic_int *stop){if(!atomic_load(stop))return 0;errno=ECANCELED;return 1;}
void lan_fs_close(int fd){if(fd>=0){int e=errno;close(fd);errno=e;}}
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
    return !lan_fs_statat(dir,name,&st)&&S_ISREG(st.st_mode)&&st.st_nlink==1&&st.st_size>=0&&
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
        int child=lan_fs_stopped(stop)?-1:fd<0?open(part,DIR_FLAGS):lan_fs_dir_at(fd,part+1,0);
        LanFsNode got;if(child>=0&&fd<0&&lan_fs_identify(child,&got)){lan_fs_close(child);child=-1;}
        if(child>=0&&parent&&(!slash||!slash[1])){*parent=fd;return child;}
        lan_fs_close(fd);fd=child;if(fd<0||!slash)break;p=slash+1;
    }
    if(!path[1]){errno=EINVAL;return -1;}
    return fd;
}
DIR *lan_fs_read_dir(int fd,uint64_t dev){
    int stream=lan_fs_dir_at(fd,".",dev);if(stream<0)return NULL;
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
    pthread_once(&fs_kernel_once,fs_kernel_init);
    int available=(fs_kernel.syscall?1:0)|(fs_kernel.quad_syscall?2:0)|(fs_kernel.mkdirat?4:0)|
                  (fs_kernel.fstatat?8:0)|(fs_kernel.unlinkat?16:0)|(fs_kernel.renameat?32:0)|(fs_kernel.linkat?64:0);
    diag_emit(DIAG_LOCAL_SCAN,46,available);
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
int lan_fs_rename(const atomic_int *stop,int from,const char *name,int to,const char *leaf){
    if(lan_fs_stopped(stop))return -1;
#if defined(__APPLE__)
    return renameatx_np(from,name,to,leaf,RENAME_EXCL);
#elif defined(__linux__)
    return renameat2(from,name,to,leaf,RENAME_NOREPLACE);
#else
    /* FreeBSD and exFAT have no exclusive rename. LAN writers hold the same lock. */
    if(lan_fs_absent(to,leaf)||lan_fs_stopped(stop))return -1;
    return fs_renameat(from,name,to,leaf);
#endif
}
int lan_fs_publish_file(const atomic_int *stop,const StorageTarget *target,int from,const char *name,int to,const char *leaf,
                        const struct stat *before,struct stat *after,int *owns_temp){
    int linked=0;
    if(lan_fs_stopped(stop))return -1;
#if !defined(__APPLE__) && !defined(__linux__)
    if(!fs_linkat(from,name,to,leaf))linked=1;
    else if(errno!=EOPNOTSUPP&&errno!=ENOSYS&&errno!=EPERM&&errno!=EINVAL)return -1;
#endif
#ifdef LAN_WEB_TEST
    if(!linked&&atomic_load(&test_fail_unlink)){
        if(fs_linkat(from,name,to,leaf))return -1;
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
    if(!S_ISREG(after->st_mode)||after->st_nlink!=1||after->st_size<0||
       !lan_fs_same_stamp(lan_fs_stamp(before),lan_fs_stamp(after),lan_fs_coarse_metadata(target))){errno=ESTALE;return -1;}
    return 0;
}

static pthread_mutex_t writer=PTHREAD_MUTEX_INITIALIZER;
int lan_fs_try_write(void){return pthread_mutex_trylock(&writer);}
void lan_fs_begin_write(void){pthread_mutex_lock(&writer);}
void lan_fs_end_write(void){pthread_mutex_unlock(&writer);}
