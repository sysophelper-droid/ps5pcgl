/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tracked_at.h"
#include <errno.h>
#include <stdarg.h>
#include <unistd.h>

/* GPU platform: only an openat directory records the path for later relative opens.
 * A plain open or dup of the mount, source or staging directory loses it. */
#undef openat
#undef fstatat
static struct stat tracked[1024];
static int check_directory(int dir,const char *name){
    struct stat st;
    if(dir!=AT_FDCWD&&name[0]!='/'&&((unsigned)dir>=1024||fstat(dir,&st)||
       tracked[dir].st_dev!=st.st_dev||tracked[dir].st_ino!=st.st_ino)){errno=ENOSYS;return -1;}
    return 0;
}
int tracked_fstatat(int dir,const char *name,struct stat *st,int flags){
    if(check_directory(dir,name))return -1;
    return fstatat(dir,name,st,flags);
}
int tracked_openat(int dir,const char *name,int flags,...){
    if(check_directory(dir,name))return -1;
    int mode=0;
    if(flags&O_CREAT){va_list ap;va_start(ap,flags);mode=va_arg(ap,int);va_end(ap);}
    struct stat st;int fd=openat(dir,name,flags,mode);
    if((unsigned)fd<1024&&!fstat(fd,&st)&&S_ISDIR(st.st_mode))tracked[fd]=st;
    return fd;
}
