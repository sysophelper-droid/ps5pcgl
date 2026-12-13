/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(storage): Atomic, read-back verified files in the private root (no links) | Atomowe pliki z odczytem kontrolnym w katalogu prywatnym (bez dowiązań) */
#include "private_store.h"
#include "settings_store.h"
#include "app_paths.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
static int filename(const char *name){
 if(!name||!name[0]||strlen(name)>80||strstr(name,".."))return 0;
 for(const char *p=name;*p;++p)if(!((*p>='a'&&*p<='z')||(*p>='0'&&*p<='9')||*p=='-'||*p=='.'))return 0;
 return 1;
}
static int path(PrivateStore *s,const char *name,char out[1200]){
 if(!s||s->directory_fd<0||!filename(name)){errno=EINVAL;return -1;}
 int n=snprintf(out,1200,"%s/%s",s->directory,name);if(n<0||n>=1200){errno=ENAMETOOLONG;return -1;}return 0;
}
static int open_file(PrivateStore *s,const char *name,int flags){
 char p[1200];if(path(s,name,p))return -1;int fd=open(p,flags|O_NOFOLLOW,0600);if(fd<0)return -1;struct stat st;
 if(fstat(fd,&st)||!S_ISREG(st.st_mode)||(st.st_mode&0777)!=0600||st.st_uid!=s->owner||!settings_file_links_valid(s->directory,st.st_nlink)){
  close(fd);errno=EPERM;return -1;
 }return fd;
}
void private_store_close(PrivateStore *s){if(!s)return;int error=errno;if(s->lock_fd>=0)close(s->lock_fd);if(s->directory_fd>=0)close(s->directory_fd);s->lock_fd=s->directory_fd=-1;errno=error;}
int private_store_open(PrivateStore *s,const char *directory,const char *lock_name){
 if(!s)return -1;memset(s,0,sizeof(*s));s->directory_fd=s->lock_fd=-1;
 if(!directory||directory[0]!='/'||strlen(directory)>1000||!filename(lock_name)){errno=EINVAL;return -1;}
 strcpy(s->directory,directory);s->directory_fd=open(directory,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);if(s->directory_fd<0)return -1;
 struct stat st;if(fstat(s->directory_fd,&st)){private_store_close(s);return -1;}int allowed=st.st_uid==geteuid();
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
 allowed|=st.st_uid==0&&app_paths_is_private_root(directory);
#endif
 if(!allowed||!S_ISDIR(st.st_mode)||(st.st_mode&0777)!=0700){errno=EPERM;private_store_close(s);return -1;}
 s->owner=st.st_uid;s->lock_fd=open_file(s,lock_name,O_RDWR|O_CREAT);
 if(s->lock_fd<0||settings_lock_wait(s->lock_fd)){private_store_close(s);return -1;}return 0;
}
static int transfer(int fd,void *buffer,size_t size,int writing){
 unsigned char *p=buffer;for(size_t at=0;at<size;){ssize_t n=writing?write(fd,p+at,size-at):read(fd,p+at,size-at);if(n<0&&errno==EINTR)continue;if(n<=0){if(!n)errno=EIO;return -1;}at+=(size_t)n;}return 0;
}
int private_store_read(PrivateStore *s,const char *name,void *buffer,size_t capacity,size_t *size){
 if(!buffer||!size){errno=EINVAL;return -1;}int fd=open_file(s,name,O_RDONLY);if(fd<0)return errno==ENOENT?1:-1;
 struct stat st;int rc=-1;if(!fstat(fd,&st)&&st.st_size>=0&&(uint64_t)st.st_size<=capacity){if(!transfer(fd,buffer,(size_t)st.st_size,0)){*size=(size_t)st.st_size;rc=0;}}else errno=EINVAL;
 int error=errno;close(fd);errno=error;return rc;
}
int private_store_identity(PrivateStore *s,const char *name,PrivateStoreIdentity *out){
 if(!out){errno=EINVAL;return -1;}memset(out,0,sizeof(*out));int fd=open_file(s,name,O_RDONLY);if(fd<0)return errno==ENOENT?1:-1;
 struct stat st;int rc=fstat(fd,&st)||st.st_size<0?-1:0,error=errno;close(fd);
 if(rc){errno=error?error:EIO;return -1;}
#if defined(__APPLE__)
 out->mtime_s=(int64_t)st.st_mtimespec.tv_sec;out->mtime_ns=(uint32_t)st.st_mtimespec.tv_nsec;
#else
 out->mtime_s=(int64_t)st.st_mtim.tv_sec;out->mtime_ns=(uint32_t)st.st_mtim.tv_nsec;
#endif
 out->inode=(uint64_t)st.st_ino;out->size=(uint64_t)st.st_size;return 0;
}
int private_store_remove(PrivateStore *s,const char *name){
 int fd=open_file(s,name,O_RDONLY);if(fd<0)return errno==ENOENT?0:-1;close(fd);char p[1200];if(path(s,name,p))return -1;if(unlink(p))return -1;return fsync(s->directory_fd);
}
int private_store_write(PrivateStore *s,const char *name,const void *data,size_t size){
 if(!data||!filename(name)||strlen(name)>72){errno=EINVAL;return -1;}
 char temporary[81],target[1200],staged[1200];snprintf(temporary,sizeof(temporary),"%s.tmp",name);
 if(path(s,name,target)||path(s,temporary,staged))return -1;
 int existing=open_file(s,name,O_RDONLY);if(existing>=0)close(existing);else if(errno!=ENOENT)return -1;
 if(private_store_remove(s,temporary))return -1;
 int fd=open_file(s,temporary,O_RDWR|O_CREAT|O_EXCL);if(fd<0)return -1;int rc=-1;unsigned char bytes[4096];
 if(transfer(fd,(void *)data,size,1)||fsync(fd)||lseek(fd,0,SEEK_SET)<0)goto done;
 for(size_t at=0;at<size;){size_t n=size-at;if(n>sizeof(bytes))n=sizeof(bytes);if(transfer(fd,bytes,n,0)||memcmp(bytes,(const unsigned char *)data+at,n)){errno=EIO;goto done;}at+=n;}
 if(close(fd)){fd=-1;goto done;}fd=-1;if(rename(staged,target)||fsync(s->directory_fd))goto done;rc=0;
 done:{int error=errno;volatile unsigned char *wipe=bytes;for(size_t i=0;i<sizeof(bytes);++i)wipe[i]=0;if(fd>=0)close(fd);if(rc)(void)private_store_remove(s,temporary);errno=error;}return rc;
}
