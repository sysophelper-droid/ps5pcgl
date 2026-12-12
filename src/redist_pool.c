/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(launch): Shared pool of Visual C++/MFC and PhysX redistributable DLLs | Wspólna pula bibliotek redystrybucyjnych Visual C++/MFC i PhysX */
#include "redist_pool.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define PATH 1024
static int name_ok(const char *n){
 size_t k=n?strlen(n):0;
 if(k<5||k>=REDIST_POOL_NAME||strcasecmp(n+k-4,".dll")||n[0]=='.')return 0;
 for(size_t i=0;i<k;++i){char c=n[i];if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-'||c=='.'))return 0;}
 return 1;
}
static int in_dir(const char *dir,const char *want){
 DIR *d=dir?opendir(dir):NULL;struct dirent *e;int found=0;
 while(d&&!found&&(e=readdir(d)))found=!strcasecmp(e->d_name,want);
 if(d)closedir(d);return found;
}
static int read_at(int fd,void *b,size_t n,off_t at){
 size_t got=0;while(got<n){ssize_t r=pread(fd,(char*)b+got,n-got,at+(off_t)got);if(r<0){if(errno==EINTR)continue;return -1;}if(!r)break;got+=(size_t)r;}
 return got==n?0:1;
}
int redist_pool_machine(const char *path){
 int fd=open(path,O_RDONLY|O_NOFOLLOW);if(fd<0)return -1;
 unsigned char h[64],pe[6];int rc=0;
 if(!read_at(fd,h,64,0)&&h[0]=='M'&&h[1]=='Z'){
  uint32_t at=(uint32_t)h[60]|(uint32_t)h[61]<<8|(uint32_t)h[62]<<16|(uint32_t)h[63]<<24;
  if(at<(1u<<20)&&!read_at(fd,pe,6,(off_t)at)&&!memcmp(pe,"PE\0\0",4)){unsigned m=pe[4]|pe[5]<<8u;rc=m==0x14cu?32:m==0x8664u?64:0;}
 }
 close(fd);return rc;
}
static int mkdir_0777(const char *p){
 struct stat st;if(!lstat(p,&st))return S_ISDIR(st.st_mode)?0:(errno=ENOTDIR,-1);
 if(errno!=ENOENT)return -1;
 char parent[PATH];snprintf(parent,sizeof(parent),"%s",p);char *s=strrchr(parent,'/');
 if(s&&s!=parent){*s=0;if(mkdir_0777(parent))return -1;}
 if(mkdir(p,0777)&&errno!=EEXIST)return -1;
 return chmod(p,0777);
}
int redist_pool_has(const char *pool_root,int arch,const char *name){
 char dir[PATH];
 if(!pool_root||!name_ok(name)||(arch!=32&&arch!=64)||snprintf(dir,sizeof(dir),"%s/%s",pool_root,arch==64?"system32":"syswow64")>=(int)sizeof(dir))return 0;
 return in_dir(dir,name);
}
int redist_pool_add(const char *pool_root,const char *src,const char *name,const char *builtin_dir){
 char lower[REDIST_POOL_NAME],dir[PATH],to[PATH],part[PATH]={0};
 if(!pool_root||pool_root[0]!='/'||!src||!name_ok(name)){errno=EINVAL;return -1;}
 size_t k=strlen(name);for(size_t i=0;i<=k;++i)lower[i]=(char)(name[i]>='A'&&name[i]<='Z'?name[i]|0x20:name[i]);
 int in=open(src,O_RDONLY|O_NOFOLLOW),out=-1,rc=-1;struct stat st;
 if(in<0)return -1;
 if(fstat(in,&st)){goto done;}
 if(!S_ISREG(st.st_mode)){errno=EINVAL;goto done;}
 if(st.st_size>(off_t)REDIST_POOL_FILE_MAX){errno=EFBIG;goto done;}
 int arch=redist_pool_machine(src);
 if(arch<0)goto done;
 if(!arch){errno=EINVAL;goto done;}
 if(builtin_dir&&in_dir(builtin_dir,lower)){rc=REDIST_POOL_BUILTIN;goto done;}
 if(snprintf(dir,sizeof(dir),"%s/%s",pool_root,arch==64?"system32":"syswow64")>=(int)sizeof(dir)||
    snprintf(to,sizeof(to),"%s/%s",dir,lower)>=(int)sizeof(to)||snprintf(part,sizeof(part),"%s.ps5pcgl-part",to)>=(int)sizeof(part)){errno=ENAMETOOLONG;goto done;}
 if(mkdir_0777(dir))goto done;
 if(in_dir(dir,lower)){rc=REDIST_POOL_PRESENT;goto done;}
 out=open(part,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0666);
 if(out<0||fchmod(out,0666))goto done;
 char buf[65536];
 for(;;){
  ssize_t r=read(in,buf,sizeof(buf));
  if(r<0){if(errno==EINTR)continue;goto done;}
  if(!r)break;
  for(ssize_t w=0;w<r;){ssize_t x=write(out,buf+w,(size_t)(r-w));if(x<0){if(errno==EINTR)continue;goto done;}w+=x;}
 }
 if(fsync(out)){goto done;}
 if(close(out)){out=-1;goto done;}
 out=-1;
 if(link(part,to)){if(errno==EEXIST){rc=REDIST_POOL_PRESENT;goto done;}if(rename(part,to))goto done;}   /* never over an existing one */
 rc=REDIST_POOL_ADDED;
done:{int e=errno;close(in);if(out>=0)close(out);if(part[0])(void)unlink(part);errno=e;}
 return rc;
}
