/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The title rebuilds paths only for openat/opendir. Deliberately do not
 * register plain open or dup. Also emulate PFS's unknown link count. */
#include "fs_shim.h"
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>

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
int tracked;
static char paths[1024][1024];

static void mutation(void)
{
    if(cut_after&&!--cut_after)_exit(77);
}
static int resolve(int fd,const char *name,char path[1024])
{
    if(!tracked||fd==AT_FDCWD||*name=='/')return fd;
    if(fd<0||fd>=1024||!paths[fd][0]){errno=ENOSYS;return -1;}
    int n=!strcmp(name,".")?snprintf(path,1024,"%s",paths[fd]):snprintf(path,1024,"%s/%s",paths[fd],name);
    if(n>=1024){errno=ENAMETOOLONG;return -1;}
    return AT_FDCWD;
}
static void remember(int fd,const char *path)
{
    if(!tracked||fd<0)return;
    assert(fd<1024&&strlen(path)<1024);
    strcpy(paths[fd],path);
}
#define RESOLVE(d,n,p) char p[1024]={0};d=resolve(d,n,p);if(d==-1)return -1;if(*p)n=p
#define MODE() int mode=0;if(flags&O_CREAT){va_list ap;va_start(ap,flags);mode=va_arg(ap,int);va_end(ap);}
int test_openat(int d,const char *n,int flags,...)
{
    MODE()
    if(fail_exe_open&&!strcmp(n,"foo.exe")){errno=EIO;return -1;}
    int hash_target=cancel_hash&&!strcmp(n,"steamclient64.dll");
    RESOLVE(d,n,path);
    int fd=openat(d,n,flags,mode);
    if(hash_target)hash_fd=fd;
    if(fd>=0&&(flags&O_CREAT))mutation();
    if(flags&O_DIRECTORY)remember(fd,n);
    return fd;
}
int test_open(const char *n,int flags,...)
{
    MODE()
    int fd=open(n,flags,mode);
    if(fd>=0&&(flags&O_CREAT))mutation();
    return fd;
}
DIR *test_opendir(const char *name)
{
    DIR *d=opendir(name);if(d)remember(dirfd(d),name);return d;
}
int test_close(int fd){if(fd==hash_fd)hash_fd=-1;if(tracked&&fd>=0&&fd<1024)paths[fd][0]=0;return close(fd);}
int test_closedir(DIR *d){if(tracked)paths[dirfd(d)][0]=0;return closedir(d);}
int test_fstatat(int d,const char *n,struct stat *st,int flags)
{
    RESOLVE(d,n,path);
    int rc=fstatat(d,n,st,flags);
    if(tracked&&!rc&&st->st_nlink==1)st->st_nlink=0;
    return rc;
}
int test_fstat(int fd,struct stat *st)
{
    int rc=fstat(fd,st);if(tracked&&!rc&&st->st_nlink==1)st->st_nlink=0;return rc;
}
int test_unlinkat(int d,const char *n,int flags)
{
    RESOLVE(d,n,path);
    int rc=unlinkat(d,n,flags);if(!rc)mutation();return rc;
}
int test_mkdirat(int d,const char *n,mode_t mode)
{
    RESOLVE(d,n,path);
    int rc=mkdirat(d,n,mode);if(!rc)mutation();return rc;
}
int test_mkdir(const char *n,mode_t mode)
{
    int rc=mkdir(n,mode);if(!rc)mutation();return rc;
}
int test_renameat(int d,const char *n,int dest,const char *to)
{
    RESOLVE(d,n,path);
    RESOLVE(dest,to,other);
    int rc=renameat(d,n,dest,to);if(!rc)mutation();return rc;
}
ssize_t test_write(int fd,const void *p,size_t n)
{
    ssize_t rc=write(fd,p,n);if(rc>0)mutation();return rc;
}
ssize_t test_pwrite(int fd,const void *p,size_t n,off_t offset)
{
    ssize_t rc=pwrite(fd,p,n,offset);if(rc>0)mutation();return rc;
}
int test_fsync(int fd){int rc=fsync(fd);if(!rc)mutation();return rc;}
