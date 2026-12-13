/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(local): Local game file jobs: copy, move and delete with read-back | Zadania plikowe gier lokalnych: kopiowanie, przenoszenie i usuwanie z odczytem kontrolnym */
/* Local-game file jobs (local_manage.h, docs/LOCAL_GAMES.md section 11). Nothing here logs names or paths. */
#include "local_manage.h"
#include "memory_budget.h"
#include "storage_targets.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <mbedtls/sha256.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int stopped(atomic_int *c){return c&&atomic_load(c);}
typedef struct {char a[STORAGE_PATH_MAX],b[STORAGE_PATH_MAX];unsigned char *buf;uint64_t done,total;uint32_t entries;
    LocalManageProgress progress;void *ctx;atomic_int *cancel;LocalTreeStats *stats;} Job;
static int push(char *path,size_t len,const char *name,size_t *out){
    size_t n=strlen(name);if(len+1+n>=STORAGE_PATH_MAX){errno=ENAMETOOLONG;return -1;}path[len]='/';memcpy(path+len+1,name,n+1);*out=len+1+n;return 0;}
static int dots(const char *n){return !strcmp(n,".")||!strcmp(n,"..");}
static int measure_dir(Job *j,size_t len,unsigned depth){
    if(stopped(j->cancel)){errno=ECANCELED;return -1;}
    DIR *d=opendir(j->a);if(!d)return -1;struct dirent *e;int rc=0;
    for(;;){errno=0;if(!(e=readdir(d))){if(errno)rc=-1;break;}if(dots(e->d_name))continue;
        if(++j->entries>LOCAL_MANAGE_ENTRIES_MAX){errno=E2BIG;rc=-1;break;}
        size_t n;if(push(j->a,len,e->d_name,&n)){rc=-1;break;}struct stat st;
        if(lstat(j->a,&st)){rc=-1;j->a[len]=0;break;}
        if(S_ISLNK(st.st_mode)){errno=ELOOP;rc=-1;j->a[len]=0;break;}
        if(S_ISDIR(st.st_mode)){if(depth+1>LOCAL_MANAGE_DEPTH_MAX){errno=E2BIG;rc=-1;j->a[len]=0;break;}++j->stats->dirs;if(measure_dir(j,n,depth+1)){rc=-1;j->a[len]=0;break;}}
        else if(S_ISREG(st.st_mode)){++j->stats->files;uint64_t z=st.st_size>0?(uint64_t)st.st_size:0;   /* saturating: sizes come from the drive */
            j->stats->bytes=j->stats->bytes>UINT64_MAX-z?UINT64_MAX:j->stats->bytes+z;}
        else{errno=ENOTSUP;rc=-1;j->a[len]=0;break;}   /* devices, sockets, fifos: not a game folder */
        j->a[len]=0;}
    int er=errno;closedir(d);errno=er;return rc;
}
int local_manage_measure(const char *dir,LocalTreeStats *out,atomic_int *cancel){
    if(!dir||!out){errno=EINVAL;return -1;}memset(out,0,sizeof(*out));size_t n=strlen(dir);
    if(!n||n>=STORAGE_PATH_MAX){errno=ENAMETOOLONG;return -1;}
    struct stat st;if(lstat(dir,&st))return -1;if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}
    Job *j=memory_calloc(1,sizeof(*j));if(!j){errno=ENOMEM;return -1;}
    memcpy(j->a,dir,n+1);j->cancel=cancel;j->stats=out;int rc=measure_dir(j,n,0),er=errno;memory_free(j);errno=er;return rc;
}
static int write_all(int fd,const unsigned char *p,size_t n){while(n){ssize_t w=write(fd,p,n);if(w<0&&errno==EINTR)continue;if(w<=0){if(!w)errno=EIO;return -1;}p+=w;n-=(size_t)w;}return 0;}
/* j->a (source) -> j->b (destination), regular file. */
static int copy_file(Job *j,uint64_t size,mode_t mode){
    int in=open(j->a,O_RDONLY|O_NOFOLLOW);if(in<0)return -1;
    int out=open(j->b,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,(mode&0777)|0600);if(out<0){int e=errno;close(in);errno=e;return -1;}
    mbedtls_sha256_context h;mbedtls_sha256_init(&h);mbedtls_sha256_starts(&h,0);unsigned char want[32],got[32];uint64_t copied=0;int rc=0;
    for(;;){if(stopped(j->cancel)){errno=ECANCELED;rc=-1;break;}
        ssize_t r=read(in,j->buf,LOCAL_MANAGE_BUFFER);if(r<0&&errno==EINTR)continue;if(r<0){rc=-1;break;}if(!r)break;
        mbedtls_sha256_update(&h,j->buf,(size_t)r);if(write_all(out,j->buf,(size_t)r)){rc=-1;break;}
        copied+=(uint64_t)r;j->done+=(uint64_t)r;if(j->progress)j->progress(j->ctx,j->done,j->total);}
    mbedtls_sha256_finish(&h,want);mbedtls_sha256_free(&h);
    int e=errno;close(in);
    if(!rc&&copied!=size){rc=-1;e=EIO;}   /* the source changed while it was copied */
    if(!rc&&fsync(out)){rc=-1;e=errno;}
    if(close(out)&&!rc){rc=-1;e=errno;}
    if(rc){errno=e;return -1;}
    /* Read-back: the bytes on the destination, not the cache of what was written, as far as the system allows. */
    int back=open(j->b,O_RDONLY|O_NOFOLLOW);if(back<0)return -1;
    struct stat st;if(fstat(back,&st)||(uint64_t)st.st_size!=size){close(back);errno=EIO;return -1;}
    mbedtls_sha256_init(&h);mbedtls_sha256_starts(&h,0);
    for(;;){ssize_t r=read(back,j->buf,LOCAL_MANAGE_BUFFER);if(r<0&&errno==EINTR)continue;if(r<0){rc=-1;break;}if(!r)break;mbedtls_sha256_update(&h,j->buf,(size_t)r);}
    e=errno;mbedtls_sha256_finish(&h,got);mbedtls_sha256_free(&h);close(back);
    if(rc){errno=e;return -1;}if(memcmp(want,got,32)){errno=EIO;return -1;}return 0;
}
static int copy_dir(Job *j,size_t la,size_t lb,unsigned depth){
    if(stopped(j->cancel)){errno=ECANCELED;return -1;}
    DIR *d=opendir(j->a);if(!d)return -1;struct dirent *e;int rc=0;
    for(;;){errno=0;if(!(e=readdir(d))){if(errno)rc=-1;break;}if(dots(e->d_name))continue;
        if(++j->entries>LOCAL_MANAGE_ENTRIES_MAX){errno=E2BIG;rc=-1;break;}
        size_t na,nb;if(push(j->a,la,e->d_name,&na)||push(j->b,lb,e->d_name,&nb)){rc=-1;j->a[la]=0;j->b[lb]=0;break;}
        struct stat st;if(lstat(j->a,&st))rc=-1;
        else if(S_ISLNK(st.st_mode)){errno=ELOOP;rc=-1;}
        else if(S_ISDIR(st.st_mode)){if(depth+1>LOCAL_MANAGE_DEPTH_MAX){errno=E2BIG;rc=-1;}else if(mkdir(j->b,0777))rc=-1;else rc=copy_dir(j,na,nb,depth+1);}
        else if(S_ISREG(st.st_mode))rc=copy_file(j,(uint64_t)st.st_size,st.st_mode);
        else{errno=ENOTSUP;rc=-1;}
        j->a[la]=0;j->b[lb]=0;if(rc)break;}
    int er=errno;closedir(d);errno=er;return rc;
}
int local_manage_copy(const char *src,const char *dst,const LocalTreeStats *total,LocalManageProgress progress,void *ctx,atomic_int *cancel){
    if(!src||!dst){errno=EINVAL;return -1;}size_t ns=strlen(src),nd=strlen(dst);
    if(!ns||!nd||ns>=STORAGE_PATH_MAX||nd>=STORAGE_PATH_MAX){errno=ENAMETOOLONG;return -1;}
    struct stat st;if(lstat(src,&st))return -1;if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}
    if(!lstat(dst,&st)){errno=EEXIST;return -1;}
    Job *j=memory_calloc(1,sizeof(*j));if(!j){errno=ENOMEM;return -1;}
    j->buf=memory_alloc(LOCAL_MANAGE_BUFFER);if(!j->buf){memory_free(j);errno=ENOMEM;return -1;}
    memcpy(j->a,src,ns+1);memcpy(j->b,dst,nd+1);j->total=total?total->bytes:0;j->progress=progress;j->ctx=ctx;j->cancel=cancel;
    int rc=mkdir(dst,0777);if(!rc){(void)chmod(dst,0777);rc=copy_dir(j,ns,nd,0);}else rc=-1;
    int er=errno;memory_free(j->buf);memory_free(j);
    if(rc&&er!=EEXIST)(void)local_manage_remove(dst,NULL);   /* never a half copy left under the final or staging name */
    errno=er;return rc;
}
static int remove_dir(char *path,size_t len,unsigned depth,atomic_int *cancel){
    if(stopped(cancel)){errno=ECANCELED;return -1;}
    DIR *d=opendir(path);if(!d)return -1;struct dirent *e;int rc=0;
    for(;;){errno=0;if(!(e=readdir(d))){if(errno)rc=-1;break;}if(dots(e->d_name))continue;
        size_t n;if(push(path,len,e->d_name,&n)){rc=-1;break;}struct stat st;
        if(lstat(path,&st)){if(errno!=ENOENT)rc=-1;}
        else if(S_ISDIR(st.st_mode)){if(depth+1>LOCAL_MANAGE_DEPTH_MAX+8){errno=E2BIG;rc=-1;}else if(!(rc=remove_dir(path,n,depth+1,cancel))&&rmdir(path))rc=-1;}
        else if(unlink(path)&&errno!=ENOENT)rc=-1;   /* a link is removed itself, its target never */
        path[len]=0;if(rc)break;}
    int er=errno;closedir(d);errno=er;return rc;
}
int local_manage_remove(const char *dir,atomic_int *cancel){
    if(!dir){errno=EINVAL;return -1;}size_t n=strlen(dir);if(!n||n>=STORAGE_PATH_MAX){errno=ENAMETOOLONG;return -1;}
    struct stat st;if(lstat(dir,&st))return errno==ENOENT?0:-1;if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}
    char *path=memory_alloc(STORAGE_PATH_MAX);if(!path){errno=ENOMEM;return -1;}memcpy(path,dir,n+1);
    int rc=remove_dir(path,n,0,cancel);if(!rc&&rmdir(dir))rc=-1;int er=errno;memory_free(path);errno=er;return rc;
}
int local_manage_join(const char *root,const char *folder,char *out,size_t cap){
    if(!root||!folder||!out||!cap||!folder[0]||dots(folder)||strchr(folder,'/')){errno=EINVAL;return -1;}
    int n=snprintf(out,cap,"%s/%s",root,folder);if(n<0||(size_t)n>=cap||(size_t)n>=STORAGE_PATH_MAX){out[0]=0;errno=ENAMETOOLONG;return -1;}return 0;
}
int local_manage_inside(const char *dir,const char *const *roots,unsigned count){
    if(!dir||!roots)return 0;const char *slash=strrchr(dir,'/');if(!slash||!slash[1]||dots(slash+1))return 0;size_t parent=(size_t)(slash-dir);
    int ok=0;for(unsigned i=0;i<count&&!ok;++i)ok=roots[i]&&roots[i][0]&&strlen(roots[i])==parent&&!strncmp(roots[i],dir,parent);
    if(!ok||strstr(dir,"/../")||strstr(dir,"/./"))return 0;
    struct stat st;return !lstat(dir,&st)&&S_ISDIR(st.st_mode);
}
int local_manage_temp(const char *root,const char *prefix,uint32_t id,char *out,size_t cap){
    char name[48];snprintf(name,sizeof(name),"%s%08x",prefix,(unsigned)id);return local_manage_join(root,name,out,cap);}
/* Exactly a name local_manage_temp makes: prefix + 8 lowercase hex digits (1.4.2 review: nothing else is ours). */
static int own_temp(const char *name){
    static const char *const prefix[]={LOCAL_MANAGE_STAGING,LOCAL_MANAGE_TRASH};
    for(unsigned i=0;i<2;++i){size_t p=strlen(prefix[i]);if(strncmp(name,prefix[i],p)||strlen(name)!=p+8)continue;
        unsigned k=0;for(;k<8;++k){char c=name[p+k];if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))break;}if(k==8)return 1;}
    return 0;
}
int local_manage_cleanup(const char *root){
    if(!root){errno=EINVAL;return -1;}DIR *d=opendir(root);if(!d)return -1;struct dirent *e;int removed=0;
    char names[16][48];unsigned n=0;
    while((e=readdir(d))&&n<16){size_t k=strlen(e->d_name);
        if(k<sizeof(names[0])&&own_temp(e->d_name))memcpy(names[n++],e->d_name,k+1);}
    closedir(d);
    for(unsigned i=0;i<n;++i){char path[STORAGE_PATH_MAX];if(!local_manage_join(root,names[i],path,sizeof(path))&&!local_manage_remove(path,NULL))++removed;}
    return removed;
}
