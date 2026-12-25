/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(steam): CEG detection in PE imports | Wykrywanie CEG w plikach PE i ich bibliotekach */
#include "internal.h"
#include "pe_image.h"

typedef struct {
    SoCeg *out;
    atomic_int *cancel;
    unsigned files,programs;
    uint64_t remaining;
    unsigned char data[65536+32];
    int dir,error;
    const char *path;
} Scan;
static int check(Scan *scan,int d,const char *prefix,const char *name,int program);
static int library(void *ctx,const char *dll,int delay)
{
    Scan *s=ctx;(void)delay;
    if(!so_part(dll)){s->out->incomplete=1;return 0;}
    int fd=openat(s->dir,".",O_RDONLY|O_DIRECTORY|O_NOFOLLOW);
    DIR *dir=fd<0?NULL:fdopendir(fd);
    if(!dir){if(fd>=0)close(fd);s->error=SO_IO;return 1;}
    for(;;){
        if(so_stop(s->cancel)){s->error=SO_CANCEL;break;}
        errno=0;struct dirent *e=readdir(dir);
        if(!e){if(errno)s->error=SO_IO;break;}
        if(strcasecmp(dll,e->d_name))continue;
        struct stat st;
        if(fstatat(s->dir,e->d_name,&st,AT_SYMLINK_NOFOLLOW))s->error=SO_IO;
        else if(!S_ISREG(st.st_mode)||st.st_nlink>1)s->out->incomplete=1;
        else s->error=check(s,s->dir,s->path,e->d_name,0);
        break;
    }
    closedir(dir);return s->error!=0;
}
static int check(Scan *s,int d,const char *prefix,const char *name,int program)
{
    static const char mark[]="steam_drm_ipc";
    char path[260];
    if(snprintf(path,sizeof(path),"%s%s",prefix,name)>=(int)sizeof(path)){s->out->incomplete=1;return 0;}
    for(unsigned i=0;i<s->out->count;++i)if(!strcasecmp(s->out->paths[i],path))return 0;
    int f=so_file(d,name);if(f<0)return SO_IO;
    struct stat st;if(fstat(f,&st)){close(f);return SO_IO;}
    PeReader r={.fd=f,.size=(uint64_t)st.st_size};PeImage pe;
    int parsed=!pe_parse(&r,&pe);
    if(!parsed){
        int error=errno;
        if(error!=EINVAL){close(f);return SO_IO;}
        /* pe_offset is published only after the PE signature. A DOS tool is
         * not a candidate. Keep scanning a malformed PE for a certain hit. */
        if(!pe.pe_offset){close(f);return 0;}
        s->out->incomplete=1;
    }
    uint64_t at=0;size_t tail=0;
    while(at<r.size){
        if(so_stop(s->cancel)){close(f);return SO_CANCEL;}
        size_t n=r.size-at<65536?(size_t)(r.size-at):65536;
        if(n>s->remaining){s->out->incomplete=1;break;}
        if(pe_reader_read(&r,at,s->data+tail,n)){close(f);return SO_IO;}
        s->remaining-=n;at+=n;n+=tail;
        for(size_t i=0;i+sizeof(mark)-1<=n;++i){
            if((s->data[i]|32)!='s')continue;
            for(size_t stride=1;stride<=2;++stride){
                size_t j=0;
                for(;mark[j]&&i+j*stride<n;++j){
                    unsigned c=s->data[i+j*stride];
                    if((stride==2&&j&&s->data[i+j*stride-1])||(c>='A'&&c<='Z'?c+32:c)!=(unsigned)mark[j])break;
                }
                if(!mark[j]){
                    if(s->out->count==SO_CEG_MAX){s->out->incomplete=1;close(f);return 0;}
                    strcpy(s->out->paths[s->out->count++],path);goto imports;
                }
            }
        }
        tail=n<32?n:32;memmove(s->data,s->data+n-tail,tail);
    }
imports:
    if(program&&parsed){
        if(!pe.imports_valid||pe.imports_truncated)s->out->incomplete=1;
        s->dir=d;s->path=prefix;
        if(pe_import_names(&r,&pe,library,s)){
            if(errno==EINVAL)s->out->incomplete=1;
            else s->error=SO_IO;
        }
    }
    close(f);return s->error;
}
static int walk(Scan *s,int fd,const char *path,unsigned depth)
{
    DIR *d=fdopendir(fd);
    if(!d){close(fd);return SO_IO;}
    int rc=0;
    for(;;){
        if(so_stop(s->cancel)){rc=SO_CANCEL;break;}
        errno=0;struct dirent *e=readdir(d);
        if(!e){if(errno)rc=SO_IO;break;}
        const char *n=e->d_name;
        if(!strcmp(n,".")||!strcmp(n,".."))continue;
        if(++s->files>100000||!s->remaining){s->out->incomplete=1;break;}
        int exe=strlen(n)>4&&!strcasecmp(n+strlen(n)-4,".exe");
        if(!so_part(n)){if(exe)s->out->incomplete=1;continue;}
        struct stat st;if(fstatat(fd,n,&st,AT_SYMLINK_NOFOLLOW)){rc=SO_IO;break;}
        if(S_ISDIR(st.st_mode)){
            if(!strncasecmp(n,".ps5steam",9)||!strcasecmp(n,"_CommonRedist")||!strcasecmp(n,"redist"))continue;
            char sub[260];
            if(!depth||snprintf(sub,sizeof(sub),"%s%s/",path,n)>=(int)sizeof(sub)){s->out->incomplete=1;continue;}
            int child=so_dir(fd,n,0);
            rc=child<0?SO_IO:walk(s,child,sub,depth-1);
        }else if(exe){
            if(!S_ISREG(st.st_mode)||st.st_nlink>1||++s->programs>128){s->out->incomplete=1;continue;}
            rc=check(s,fd,path,n,1);
        }
        if(rc)break;
    }
    closedir(d);return rc;
}
int so_ceg_scan(const char *game,SoCeg *out,atomic_int *cancel)
{
    if(!out)return SO_FORMAT;
    *out=(SoCeg){0};Scan *s=memory_calloc(1,sizeof(*s));if(!s)return SO_LIMIT;
    s->out=out;s->cancel=cancel;s->remaining=2ull<<30;
    int fd=so_root(game),rc=fd<0?SO_IO:walk(s,fd,"",10);
    if(rc)*out=(SoCeg){0};
    memory_free(s);return rc;
}
