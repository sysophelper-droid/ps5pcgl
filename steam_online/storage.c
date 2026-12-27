/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(steam): Online files in a private directory | Pliki Steam online w wybranym katalogu */
#include "internal.h"

int so_part(const char *s)
{
    if(!s||!*s||strlen(s)>255||strpbrk(s,"/\\:\"<>|?*"))return 0;
    for(const unsigned char *p=(const unsigned char *)s;*p;++p)
        if(*p<32||*p==127||(!p[1]&&(*p=='.'||*p==' ')))return 0;
    return 1;
}
int so_number(const char *p,uint64_t *out)
{
    uint64_t v=0;
    if(!p||!*p)return SO_FORMAT;
    for(;*p;++p){
        unsigned x=(unsigned)(*p-'0');
        if(x>9||v>(UINT64_MAX-x)/10)return SO_FORMAT;
        v=v*10+x;
    }
    *out=v;return 0;
}
int so_root(const char *trusted)
{
    if(!trusted||trusted[0]!='/'){errno=EINVAL;return -1;}
    /* GPU *at shims reconstruct paths from tracked opens. The caller must
     * guarantee exclusive access to these roots, including their ancestors. */
    return openat(AT_FDCWD,trusted,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);
}
int so_dir(int base,const char *path,int create)
{
    char part[256];
    if(!path||!*path||strlen(path)>=SO_PATH){errno=EINVAL;return -1;}
    /* Each openat(base,".") costs two bytes in the title's reconstructed
     * path. Borrow base for the first component and own only its children. */
    int fd=base;
    while(fd>=0){
        size_t n=strcspn(path,"/");
        if(!n||n>=sizeof(part)){errno=EINVAL;break;}
        memcpy(part,path,n);part[n]=0;
        if(!so_part(part)){errno=EINVAL;break;}
        if(create&&mkdirat(fd,part,0700)&&errno!=EEXIST)break;
        int next=openat(fd,part,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);
        if(next<0)break;
        if(fd!=base)close(fd);
        fd=next;
        if(!path[n])return fd;
        path+=n+1;
    }
    int e=errno;if(fd!=base)close(fd);errno=e;return -1;
}
int so_file(int dir,const char *name)
{
    if(!so_part(name)){errno=EINVAL;return -1;}
    int fd=openat(dir,name,O_RDONLY|O_NONBLOCK|O_NOFOLLOW);
    struct stat st;
    if(fd>=0&&(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_nlink>1)){
        close(fd);errno=EINVAL;return -1;
    }
    return fd;
}
int so_write(int fd,const void *data,size_t size)
{
    const char *p=data;
    while(size){
        ssize_t n=write(fd,p,size);
        if(n<0&&errno==EINTR)continue;
        if(n<=0)return SO_IO;
        p+=n;size-=(size_t)n;
    }
    return 0;
}
int so_remove(int dir,const char *name)
{
    if(!so_part(name))return SO_FORMAT;
    return !unlinkat(dir,name,0)||errno==ENOENT?0:SO_IO;
}
static int atomic_file(int dir,const char *name,const void *data,size_t size,int private_file)
{
    char temp[256];struct stat st;
    if(!so_part(name)||snprintf(temp,sizeof(temp),".%s.new",name)>=(int)sizeof(temp))return SO_FORMAT;
    if(!fstatat(dir,name,&st,AT_SYMLINK_NOFOLLOW)){
        if(!S_ISREG(st.st_mode)||st.st_nlink>1)return SO_CONFLICT;
    }else if(errno!=ENOENT)return SO_IO;
    if(so_remove(dir,temp))return SO_IO;
    int fd=openat(dir,temp,O_CREAT|O_EXCL|O_WRONLY|O_NOFOLLOW,0600);
    if(fd<0)return SO_IO;
    int bad=(private_file&&fchmod(fd,0600))||so_write(fd,data,size)||fsync(fd);
    if(close(fd)||bad||renameat(dir,temp,dir,name)){so_remove(dir,temp);return SO_IO;}
    return 0;
}
int so_atomic(int dir,const char *name,const void *data,size_t size)
{
    return atomic_file(dir,name,data,size,1);
}
/* Non-secret Workshop metadata in the game's steam_settings (possibly exFAT). */
int so_game_atomic(int dir,const char *name,const void *data,size_t size)
{
    return atomic_file(dir,name,data,size,0);
}
/* Only for an owned staging directory or an item carrying our marker. */
int so_tree(int dir,const char *name,unsigned depth)
{
    if(!depth||!so_part(name))return SO_LIMIT;
    int fd=so_dir(dir,name,0);
    if(fd<0)return errno==ENOENT?0:SO_IO;
    DIR *d=fdopendir(fd);
    if(!d){close(fd);return SO_IO;}
    int rc=0;
    for(;;){
        errno=0;struct dirent *e=readdir(d);
        if(!e){if(errno)rc=SO_IO;break;}
        const char *n=e->d_name;
        if(!strcmp(n,".")||!strcmp(n,".."))continue;
        struct stat st;
        if(fstatat(fd,n,&st,AT_SYMLINK_NOFOLLOW)){rc=SO_IO;break;}
        rc=S_ISDIR(st.st_mode)?so_tree(fd,n,depth-1):so_remove(fd,n);
        if(rc)break;
    }
    closedir(d);
    return rc||unlinkat(dir,name,AT_REMOVEDIR)?SO_IO:0;
}
int so_hash_cancel(int dir,const char *name,char hex[65],atomic_int *cancel)
{
    int fd=so_file(dir,name);
    if(fd<0)return SO_IO;
    RuntimeSha256 h;unsigned char buf[16384],digest[32];ssize_t n;
    runtime_sha256_init(&h);
    for(;;){
        if(so_stop(cancel)){close(fd);return SO_CANCEL;}
        n=read(fd,buf,sizeof(buf));
        if(n<0&&errno==EINTR)continue;
        if(n<=0)break;
        runtime_sha256_update(&h,buf,(size_t)n);
    }
    close(fd);
    if(n<0)return SO_IO;
    runtime_sha256_final(&h,digest);runtime_sha256_hex(digest,hex);return 0;
}
int so_hash(int dir,const char *name,char hex[65]){return so_hash_cancel(dir,name,hex,NULL);}

/* Only the downloader owns these exact lowercase SHA-1 filenames. Keep
 * foreign names, directories, links and files with a second hard link. */
int so_prune_parts(int dir,const char *prefix,const char (*keep)[41],unsigned count,atomic_int *cancel)
{
    size_t n=strlen(prefix);unsigned visited=0;int rc=0;
    int fd=openat(dir,".",O_RDONLY|O_DIRECTORY|O_NOFOLLOW);if(fd<0)return SO_IO;
    DIR *d=fdopendir(fd);if(!d){close(fd);return SO_IO;}
    for(;;){
        if(so_stop(cancel)){rc=SO_CANCEL;break;}
        errno=0;struct dirent *e=readdir(d);
        if(!e){if(errno)rc=SO_IO;break;}
        if(++visited>16384){rc=SO_LIMIT;break;}
        const char *name=e->d_name;
        if(strncmp(name,prefix,n)||strspn(name+n,"0123456789abcdef")!=40||strcmp(name+n+40,".part"))continue;
        unsigned i=0;while(i<count&&memcmp(name+n,keep[i],40))++i;
        if(i<count)continue;
        struct stat st;
        if(fstatat(dir,name,&st,AT_SYMLINK_NOFOLLOW)){if(errno==ENOENT)continue;rc=SO_IO;break;}
        if(S_ISREG(st.st_mode)&&st.st_nlink<=1&&so_remove(dir,name)){rc=SO_IO;break;}
    }
    closedir(d);return rc;
}
/* Only open private, content-addressed partials. Recheck the whole digest
 * before publication, including bytes left by a previous process. */
int so_partial(int dir,const char *name,uint64_t bytes,uint64_t *have)
{
    int fd=openat(dir,name,O_RDWR|O_CREAT|O_NOFOLLOW|O_NONBLOCK,0600);
    if(fd<0)return -1;
    struct stat st;
    if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_nlink>1||st.st_size<0||
       ((uint64_t)st.st_size>bytes&&ftruncate(fd,0))){
        close(fd);return -1;
    }
    *have=(uint64_t)st.st_size>bytes?0:(uint64_t)st.st_size;
    return fd;
}
int so_range(const char *host,const char *path,uint64_t bytes,int fd,atomic_int *flag,SoProgress progress,void *ctx)
{
    off_t start=lseek(fd,0,SEEK_END);
    if(start<0||(uint64_t)start>bytes)return SO_IO;
    for(uint64_t at=(uint64_t)start;at<bytes;){
        if(so_stop(flag))return SO_CANCEL;
        size_t n=bytes-at>(256u<<10)?256u<<10:(size_t)(bytes-at);
        char header[100];snprintf(header,sizeof(header),"Range: bytes=%" PRIu64 "-%" PRIu64 "\r\n",at,at+n-1);
        int rc=SO_NET;
        for(unsigned tries=0;tries<3&&!so_stop(flag);++tries){
            unsigned char *data=NULL;size_t got=0;int status=0;
            int err=steam_http_get_persistent(host,path,"application/octet-stream",header,n,flag,&data,&got,&status);
            if(!err&&got==n&&(status==206||(status==200&&at==0&&n==bytes)))rc=so_write(fd,data,n);
            memory_free(data);
            if(!err&&(status==404||status==410))return STEAM_IO_NOT_FOUND;
            if(rc!=SO_NET||(!err&&status>=400&&status<500))break;
        }
        if(so_stop(flag))return SO_CANCEL;
        if(rc)return rc;
        at+=n;if(progress)progress(ctx,at,bytes);
    }
    return 0;
}
