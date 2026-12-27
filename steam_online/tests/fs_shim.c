/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The title rebuilds paths only for openat/opendir. Deliberately do not
 * register plain open or dup. Also emulate PFS's unknown link count. */
#include "fs_shim.h"
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include <sys/time.h>
#include <pthread.h>
#include <strings.h>

unsigned cut_after;
atomic_int *cancel_hash;
static int hash_fd=-1;
int fail_exe_open;
ssize_t test_read(int fd,void *buf,size_t n)
{
    ssize_t got=read(fd,buf,n);
    if(cancel_hash&&fd==hash_fd&&got>0)atomic_store(cancel_hash,1);
    return got;
}
int shim_tracked,shim_symlink_errno=EPERM;
enum { FDS=4096, LIMIT=1024, TRACKED=64 };
/* Pinned platform/src/directory.c records directories by fd, device and
 * inode. An ordinary open or dup cannot supply this record. */
typedef struct {int fd;dev_t device;ino_t inode;char path[LIMIT];} Directory;
static Directory dirs[TRACKED];
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static unsigned char external[FDS];
static void mutation(void)
{
    if(cut_after&&!--cut_after)_exit(77);
}
static int usb(const char *p){const char *q=shim_tracked?strstr(p,"/mnt/usb0"):NULL;return q&&(!q[9]||q[9]=='/');}
static int refused(int e){errno=e;return -1;}

/* Case-insensitive ASCII component lookup even on a case-sensitive host.
 * Only consult real directories in the synthetic USB tree. */
static void spelling(char *path)
{
    int saved=errno;
    char *start=strstr(path,"/mnt/usb0/");
    if(start)for(char *p=start+10;*p;){
        char *end=strchr(p,'/');if(end)*end=0;
        struct stat st;
        if(lstat(path,&st)&&errno==ENOENT){
            p[-1]=0;DIR *dir=opendir(path);p[-1]='/';
            if(dir){
                struct dirent *entry;
                while((entry=readdir(dir)))if(!strcasecmp(p,entry->d_name)){
                    strcpy(p,entry->d_name);break;
                }
                closedir(dir);
            }
        }
        if(!end)break;
        *end='/';p=end+1;
    }
    errno=saved;
}
static int resolve(int fd,const char *name,char path[LIMIT])
{
    if(!shim_tracked)return fd;
    if(!name)return refused(EFAULT);
    if(fd==AT_FDCWD||*name=='/'){
        if(strlen(name)>=LIMIT)return refused(ENAMETOOLONG);
        strcpy(path,name);
    }else{
        struct stat st;if(fstat(fd,&st))return -1;
        int n=-1;
        pthread_mutex_lock(&lock);
        for(unsigned i=0;i<TRACKED;++i){
            Directory *d=dirs+i;
            if(d->path[0]&&d->fd==fd&&d->device==st.st_dev&&d->inode==st.st_ino){
                n=snprintf(path,LIMIT,"%s%s%s",d->path,d->path[strlen(d->path)-1]=='/'?"":"/",name);
                break;
            }
        }
        pthread_mutex_unlock(&lock);
        if(n<0)return refused(ENOSYS);
        if(n>=LIMIT)return refused(ENAMETOOLONG);
    }
    if(usb(path))spelling(path);
    return AT_FDCWD;
}
static void remember(int fd,const char *path,int tracked)
{
    if(!shim_tracked||fd<0)return;
    assert(fd<FDS&&strlen(path)<LIMIT);
    external[fd]=usb(path);
    struct stat st;
    if(!tracked||fstat(fd,&st)||!S_ISDIR(st.st_mode))return;
    pthread_mutex_lock(&lock);
    Directory *slot=NULL;
    for(unsigned i=0;i<TRACKED;++i){
        if(!dirs[i].path[0]){if(!slot)slot=dirs+i;}
        else if(dirs[i].fd==fd){slot=dirs+i;break;}
    }
    if(!slot)slot=dirs+fd%TRACKED;
    slot->fd=fd;slot->device=st.st_dev;slot->inode=st.st_ino;strcpy(slot->path,path);
    pthread_mutex_unlock(&lock);
}
static void forget(int fd)
{
    if(fd==hash_fd)hash_fd=-1;
    if(!shim_tracked||fd<0||fd>=FDS)return;
    external[fd]=0;
    pthread_mutex_lock(&lock);
    for(unsigned i=0;i<TRACKED;++i)if(dirs[i].fd==fd)dirs[i].path[0]=0;
    pthread_mutex_unlock(&lock);
}
#define RESOLVE(d,n,p) char p[LIMIT]={0};d=resolve(d,n,p);if(d==-1)return -1;if(*p)n=p
#define MODE() int mode=0;if(flags&O_CREAT){va_list ap;va_start(ap,flags);mode=va_arg(ap,int);va_end(ap);}
static int opened(int d,const char *n,int flags,int mode,int tracked)
{
    RESOLVE(d,n,path);
    int fd=openat(d,n,flags,usb(n)?0666:mode);
    if(shim_tracked&&fd<0&&(flags&O_NOFOLLOW)&&errno==ELOOP)errno=EMLINK;
    remember(fd,n,tracked);
    if(fd>=0&&(flags&O_CREAT))mutation();
    return fd;
}
int test_openat(int d,const char *n,int flags,...)
{
    MODE()
    if(fail_exe_open&&!strcmp(n,"foo.exe"))return refused(EIO);
    int fd=opened(d,n,flags,mode,1);
    if(cancel_hash&&!strcmp(n,"steamclient64.dll"))hash_fd=fd;
    return fd;
}
int test_open(const char *n,int flags,...)
{
    MODE()
    return opened(AT_FDCWD,n,flags,mode,0);
}
int test_dup(int fd)
{
    int copy=dup(fd);
    if(shim_tracked&&copy>=0){forget(copy);external[copy]=external[fd];}
    return copy;
}
DIR *test_opendir(const char *name)
{
    char path[LIMIT];
    if(shim_tracked){if(resolve(AT_FDCWD,name,path)==-1)return NULL;name=path;}
    DIR *d=opendir(name);if(d)remember(dirfd(d),name,1);return d;
}
DIR *test_fdopendir(int fd)
{
    struct stat st;
    if(fstat(fd,&st))return NULL;
    if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return NULL;}
    return fdopendir(fd); /* consumes the same fd, never registers a new path */
}
int test_close(int fd){forget(fd);return close(fd);}
int test_closedir(DIR *d){forget(dirfd(d));return closedir(d);}
static void metadata(struct stat *st,int removable)
{
    if(!shim_tracked)return;
    if(st->st_nlink==1||S_ISDIR(st->st_mode))st->st_nlink=0;
    if(removable)st->st_mode|=0777;
}
int test_fstatat(int d,const char *n,struct stat *st,int flags)
{
    RESOLVE(d,n,path);
    int rc=fstatat(d,n,st,flags&AT_SYMLINK_NOFOLLOW);
    if(!rc)metadata(st,usb(n));
    return rc;
}
int test_stat(const char *p,struct stat *st){return test_fstatat(AT_FDCWD,p,st,0);}
int test_lstat(const char *p,struct stat *st){return test_fstatat(AT_FDCWD,p,st,AT_SYMLINK_NOFOLLOW);}
int test_fstat(int fd,struct stat *st)
{
    int rc=fstat(fd,st);if(!rc)metadata(st,shim_tracked&&external[fd]);return rc;
}
int test_unlinkat(int d,const char *n,int flags)
{
    RESOLVE(d,n,path);
    int rc=unlinkat(d,n,flags);if(!rc)mutation();return rc;
}
int test_unlink(const char *p){return test_unlinkat(AT_FDCWD,p,0);}
int test_mkdirat(int d,const char *n,mode_t mode)
{
    RESOLVE(d,n,path);
    int rc=mkdirat(d,n,usb(n)?0777:mode);if(!rc)mutation();return rc;
}
int test_mkdir(const char *n,mode_t mode){return test_mkdirat(AT_FDCWD,n,mode);}
int test_renameat(int d,const char *n,int dest,const char *to)
{
    RESOLVE(d,n,path);
    RESOLVE(dest,to,other);
    int rc=renameat(d,n,dest,to);if(!rc)mutation();return rc;
}
int test_rename(const char *a,const char *b){return test_renameat(AT_FDCWD,a,AT_FDCWD,b);}
ssize_t test_write(int fd,const void *p,size_t n)
{
    ssize_t rc=write(fd,p,n);if(rc>0)mutation();return rc;
}
ssize_t test_pwrite(int fd,const void *p,size_t n,off_t offset)
{
    ssize_t rc=pwrite(fd,p,n,offset);if(rc>0)mutation();return rc;
}
/* fchmod and fsync are kernel imports. Model the observed private volume,
 * and exercise the stricter no-mode/no-directory-sync case on removable media. */
int test_fsync(int fd)
{
    struct stat st;
    if(shim_tracked&&fd>=0&&fd<FDS&&external[fd]&&!fstat(fd,&st)&&S_ISDIR(st.st_mode))return refused(EINVAL);
    int rc=fsync(fd);if(!rc)mutation();return rc;
}
int test_fchmod(int fd,mode_t mode)
{
    return shim_tracked&&fd>=0&&fd<FDS&&external[fd]?refused(EPERM):fchmod(fd,mode);
}
int test_chmod(const char *p,mode_t mode){return usb(p)?refused(EPERM):chmod(p,mode);}
int test_fchmodat(int d,const char *n,mode_t mode,int flags)
{
    if(!shim_tracked)return fchmodat(d,n,mode,flags);
    RESOLVE(d,n,path);
    return test_chmod(n,mode); /* title ignores flags */
}
int test_symlink(const char *a,const char *b){return shim_tracked?refused(shim_symlink_errno):symlink(a,b);}
int test_link(const char *a,const char *b){return shim_tracked?refused(EOPNOTSUPP):link(a,b);}
ssize_t test_readlink(const char *name,char *buf,size_t len)
{
    if(!shim_tracked)return readlink(name,buf,len);
    struct stat st;return test_lstat(name,&st)?-1:refused(EINVAL);
}
int test_access(const char *name,int mode)
{
    if(!shim_tracked)return access(name,mode);
    if(!name)return refused(EFAULT);
    if(mode&~7)return refused(EINVAL);
    struct stat st;if(test_stat(name,&st))return -1;
    if((mode&X_OK)&&!(st.st_mode&0111))return refused(EACCES);
    int flags=O_NONBLOCK;
    if(S_ISDIR(st.st_mode)){
        if((mode&W_OK)&&!(st.st_mode&0222))return refused(EACCES);
        if(!(mode&R_OK))return 0;
        flags=O_DIRECTORY;
    }else if(!(mode&(R_OK|W_OK)))return 0;
    else if(mode&W_OK)flags|=(mode&R_OK)?O_RDWR:O_WRONLY;
    int fd=test_open(name,flags);if(fd<0)return -1;
    test_close(fd);return 0;
}
static int space(struct statvfs *v)
{
    memset(v,0,sizeof(*v));v->f_bavail=v->f_bfree=0x80000;v->f_blocks=0x200000;
    v->f_bsize=v->f_frsize=0x8000;v->f_namemax=255;return 0;
}
int test_statvfs(const char *name,struct statvfs *v)
{
    if(!shim_tracked)return statvfs(name,v);
    if(!name||!v)return refused(EFAULT);
    struct stat st;return test_stat(name,&st)?-1:space(v);
}
int test_fstatvfs(int fd,struct statvfs *v)
{
    if(!shim_tracked)return fstatvfs(fd,v);
    if(!v)return refused(EFAULT);
    struct stat st;return fstat(fd,&st)?-1:space(v);
}
static int time_pair(const struct timespec *ts,struct timeval tv[2])
{
    if(!ts||(ts[0].tv_nsec==UTIME_NOW&&ts[1].tv_nsec==UTIME_NOW))return 0;
    for(int i=0;i<2;++i){
        long n=ts[i].tv_nsec;
        if(n==UTIME_NOW||n==UTIME_OMIT)return refused(ENOSYS);
        if(n<0||n>=1000000000)return refused(EINVAL);
        tv[i].tv_sec=ts[i].tv_sec;tv[i].tv_usec=(int)(n/1000);
    }
    return 1;
}
int test_futimens(int fd,const struct timespec *ts)
{
    if(!shim_tracked)return futimens(fd,ts);
    struct timeval tv[2];int pass=time_pair(ts,tv);
    return pass<0?-1:futimes(fd,pass?tv:NULL);
}
int test_utimensat(int d,const char *n,const struct timespec *ts,int flags)
{
    if(!shim_tracked)return utimensat(d,n,ts,flags);
    RESOLVE(d,n,path);
    struct timeval tv[2];int pass=time_pair(ts,tv);
    return pass<0?-1:utimes(n,pass?tv:NULL);
}
int test_posix_fallocate(int fd,off_t off,off_t size)
{
    if(off<0||size<=0)return EINVAL;
    struct stat st;if(fstat(fd,&st))return errno;
    if(!S_ISREG(st.st_mode))return ENODEV;
    static const char zero[16384];
    for(off_t at=st.st_size;at<off+size;){
        off_t left=off+size-at;
        ssize_t n=test_pwrite(fd,zero,left>16384?16384:(size_t)left,at);
        if(n<0&&errno==EINTR)continue;
        if(n<=0)return n?errno:EIO;
        at+=n;
    }
    return 0;
}
