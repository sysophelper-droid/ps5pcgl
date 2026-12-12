/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(launch): Hard GC heap limit inserted into runtimeconfig of .NET 7+ games | Twardy limit sterty GC wstawiany do runtimeconfig gier .NET 7+
 * A hard GC heap limit for .NET 7+ games that ship their own CoreCLR (dotnet_heap.h). The insertion follows Playden's
 * dotnet_heap.cpp (leolobato/playden-ps5, GPL-3.0): after the '{' of configProperties, or a new configProperties
 * object after the '{' of runtimeOptions. */
#include "dotnet_heap.h"
#include "memory_budget.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define PATH 1024
#define KEY "System.GC.HeapHardLimit"

static unsigned count(const char *t,size_t n,const char *needle){
 size_t k=strlen(needle);unsigned c=0;for(size_t i=0;i+k<=n;++i)if(!memcmp(t+i,needle,k)){++c;i+=k-1;}return c;}
static long find(const char *t,size_t n,const char *needle,size_t from){
 size_t k=strlen(needle);for(size_t i=from;i+k<=n;++i)if(!memcmp(t+i,needle,k))return (long)i;return -1;}
/* Offset just after the '{' that opens the object of `"key":` found at or after from; -1 when the layout differs. */
static long object_after(const char *t,size_t n,const char *quoted,size_t from){
 long at=find(t,n,quoted,from);if(at<0)return -1;size_t i=(size_t)at+strlen(quoted);
 while(i<n&&t[i]!='{'){char c=t[i];if(c!=' '&&c!='\t'&&c!='\r'&&c!='\n'&&c!=':')return -1;++i;}
 return i<n?(long)i+1:-1;}
int dotnet_heap_with_limit(const char *t,size_t n,char **out,size_t *out_size){
 *out=NULL;*out_size=0;
 if(find(t,n,"\"" KEY "\"",0)>=0)return 0;
 if(count(t,n,"\"runtimeOptions\"")!=1||count(t,n,"\"configProperties\"")>1)return -1;
 long options=find(t,n,"\"runtimeOptions\"",0),props=find(t,n,"\"configProperties\"",0);
 char member[160];long at;
 if(props>=0){
  if(props<options)return -1;
  at=object_after(t,n,"\"configProperties\"",(size_t)options);
  if(at<0)return -1;
  size_t next=(size_t)at;while(next<n&&strchr(" \t\r\n",t[next])&&t[next])++next;
  snprintf(member,sizeof(member),"\n      \"" KEY "\": %llu%s",(unsigned long long)DOTNET_HEAP_HARD_LIMIT,next<n&&t[next]=='}'?"":",");
 }else{
  at=object_after(t,n,"\"runtimeOptions\"",0);
  if(at<0)return -1;
  size_t next=(size_t)at;while(next<n&&strchr(" \t\r\n",t[next])&&t[next])++next;
  snprintf(member,sizeof(member),"\n    \"configProperties\": {\n      \"" KEY "\": %llu\n    }%s",
           (unsigned long long)DOTNET_HEAP_HARD_LIMIT,next<n&&t[next]=='}'?"":",");
 }
 size_t m=strlen(member);char *o=memory_alloc(n+m+1);if(!o){errno=ENOMEM;return -1;}
 memcpy(o,t,(size_t)at);memcpy(o+at,member,m);memcpy(o+at+m,t+at,n-(size_t)at);o[n+m]=0;
 *out=o;*out_size=n+m;return 1;
}
static int ends_ci(const char *s,const char *tail){size_t a=strlen(s),b=strlen(tail);return a>b&&!strcasecmp(s+a-b,tail);}
static int read_small(const char *path,char **text,size_t *size){
 int fd=open(path,O_RDONLY|O_NOFOLLOW);if(fd<0)return -1;
 struct stat st;if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_size<=0||st.st_size>(off_t)DOTNET_HEAP_CONFIG_MAX){close(fd);errno=EFBIG;return -1;}
 char *b=memory_alloc((size_t)st.st_size+1);if(!b){close(fd);errno=ENOMEM;return -1;}
 size_t done=0;while(done<(size_t)st.st_size){ssize_t r=read(fd,b+done,(size_t)st.st_size-done);if(r<0&&errno==EINTR)continue;if(r<=0)break;done+=(size_t)r;}
 close(fd);if(done!=(size_t)st.st_size){memory_free(b);errno=EIO;return -1;}
 b[done]=0;*text=b;*size=done;return 0;}
static int write_atomic(const char *path,const char *data,size_t n){
 char tmp[PATH];const char *slash=strrchr(path,'/');
 if(!slash||snprintf(tmp,sizeof(tmp),"%.*s/.ps5pcgl-%s.tmp",(int)(slash-path),path,slash+1)>=(int)sizeof(tmp)){errno=ENAMETOOLONG;return -1;}
 unlink(tmp);int fd=open(tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0644);if(fd<0)return -1;
 size_t done=0;int ok=1;while(ok&&done<n){ssize_t w=write(fd,data+done,n-done);if(w<0&&errno==EINTR)continue;if(w<=0)ok=0;else done+=(size_t)w;}
 ok=!fsync(fd)&&ok;ok=!close(fd)&&ok;int e=errno;
 if(!ok||rename(tmp,path)){e=errno;unlink(tmp);errno=e;return -1;}
 return 0;}
static void folder(const char *dir,DotnetHeapReport *r){
 DIR *d=opendir(dir);if(!d)return;
 struct dirent *e;int coreclr=0;char configs[8][256];unsigned nc=0;
 while((e=readdir(d))){
  if(e->d_name[0]=='.')continue;
  char p[PATH];struct stat st;if(snprintf(p,sizeof(p),"%s/%s",dir,e->d_name)>=(int)sizeof(p)||lstat(p,&st)||!S_ISREG(st.st_mode))continue;
  if(!strcasecmp(e->d_name,"coreclr.dll"))coreclr=1;
  else if(ends_ci(e->d_name,".runtimeconfig.json")&&nc<8&&strlen(e->d_name)<sizeof(configs[0]))snprintf(configs[nc++],sizeof(configs[0]),"%s",e->d_name);
 }
 closedir(d);
 if(!coreclr)return;
 for(unsigned i=0;i<nc;++i){
  char p[PATH],*text=NULL,*out=NULL;size_t n=0,m=0;
  if(snprintf(p,sizeof(p),"%s/%s",dir,configs[i])>=(int)sizeof(p))continue;
  ++r->found;
  if(read_small(p,&text,&n)){++r->refused;continue;}
  int w=dotnet_heap_with_limit(text,n,&out,&m);
  if(w<0)++r->refused;
  else if(w>0){if(write_atomic(p,out,m))r->error=errno;else ++r->changed;}
  memory_free(text);memory_free(out);
 }
}
int dotnet_heap_limit(const char *root,DotnetHeapReport *report){
 DotnetHeapReport r={0};
 if(!root){errno=EINVAL;if(report)*report=r;return -1;}
 folder(root,&r);
 DIR *d=opendir(root);unsigned n=0;
 if(d){struct dirent *e;
  while((e=readdir(d))&&n<DOTNET_HEAP_FOLDERS){
   if(e->d_name[0]=='.')continue;
   char p[PATH];struct stat st;if(snprintf(p,sizeof(p),"%s/%s",root,e->d_name)>=(int)sizeof(p)||lstat(p,&st)||!S_ISDIR(st.st_mode))continue;
   ++n;folder(p,&r);
  }
  closedir(d);}
 if(report)*report=r;
 if(r.error){errno=r.error;return -1;}
 return 0;
}
