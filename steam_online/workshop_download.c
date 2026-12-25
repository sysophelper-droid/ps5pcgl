/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(steam): Workshop depot and legacy UGC transfer | Pobieranie depotów i starszych plików Workshop */
#include "workshop_internal.h"
#include "release_fetch.h"
#include "steam_cdn.h"
#include "steam_crypto.h"
#include <mbedtls/sha1.h>

static int allowed(const char *s)
{
    return so_part(s)&&strncasecmp(s,".ps5pcgl-",9)&&strncasecmp(s,"..ps5pcgl-",10);
}
static int legacy_url(const char *url,char host[128],const char **path,char digest[41])
{
    const char domain[]="steamusercontent.com";
    if(strncmp(url,"https://",8))return SO_FORMAT;
    const char *h=url+8,*p=strchr(h,'/');if(!p||strncmp(p,"/ugc/",5))return SO_FORMAT;
    size_t n=(size_t)(p-h),m=sizeof(domain)-1;
    if(n>=128||n<m||memcmp(p-m,domain,m)||(n!=m&&(n<=m+1||p[-(int)m-1]!='.')))return SO_FORMAT;
    memcpy(host,h,n);host[n]=0;
    if(strspn(host,"abcdefghijklmnopqrstuvwxyz0123456789-.")!=n||host[0]=='.'||strstr(host,".."))return SO_FORMAT;
    *path=p;p+=5;n=strspn(p,"0123456789");
    if(!n||n>20||p[n]!='/')return SO_FORMAT;
    p+=n+1;
    if(strspn(p,"0123456789ABCDEFabcdef")!=40||(p[40]&&strcmp(p+40,"/")))return SO_FORMAT;
    for(unsigned i=0;i<40;++i)digest[i]=(char)(p[i]>='A'&&p[i]<='F'?p[i]+32:p[i]);
    digest[40]=0;return 0;
}
static int space(const char *prefix,uint64_t bytes)
{
    int rc=release_fetch_space(prefix,bytes);
    return !rc?0:rc==RELEASE_FETCH_E_SPACE?SO_LIMIT:SO_IO;
}
static int legacy(const SoWorkshop *job,const SoItem *item,int content,int stage,SoInstalled *record)
{
    char host[128],expected[41];const char *path,*file=item->filename;
    for(const char *s=file;*s;s++)if(*s=='/'||*s=='\\')file=s+1;
    if(item->bytes>INT32_MAX)return SO_LIMIT;
    if(!allowed(file)||!item->bytes||legacy_url(item->url,host,&path,expected))return SO_FORMAT;
    char part[80];uint64_t have;
    snprintf(part,sizeof(part),".ps5pcgl-%s.part",expected);
    int fd=so_partial(content,part,item->bytes,&have);if(fd<0)return SO_IO;
    int rc=space(job->prefix,item->bytes-have);
    if(!rc)rc=so_range(host,path,item->bytes,fd,job->cancel,job->progress,job->context);
    if(!rc&&(fsync(fd)||lseek(fd,0,SEEK_SET)))rc=SO_IO;
    mbedtls_sha1_context sha;mbedtls_sha1_init(&sha);
    if(mbedtls_sha1_starts(&sha))rc=SO_VERIFY;
    while(!rc){
        unsigned char buf[16384];ssize_t n=read(fd,buf,sizeof(buf));
        if(n<0)rc=SO_IO;
        if(n<=0)break;
        if(so_stop(job->cancel)){rc=SO_CANCEL;break;}
        if(mbedtls_sha1_update(&sha,buf,(size_t)n))rc=SO_VERIFY;
    }
    unsigned char hash[20];char hex[41];
    if(!rc&&mbedtls_sha1_finish(&sha,hash))rc=SO_VERIFY;
    if(!rc){steam_hex(hash,20,hex);if(strcmp(hex,expected))rc=SO_VERIFY;}
    mbedtls_sha1_free(&sha);close(fd);
    if(!rc&&renameat(content,part,stage,file))rc=SO_IO;
    if(rc&&rc!=SO_CANCEL&&rc!=SO_NET&&so_remove(content,part))rc=SO_IO;
    if(!rc){strcpy(record->primary,file);record->local.bytes=item->bytes;}
    return rc;
}
typedef struct {
    SteamCdnServer servers[STEAM_CDN_SERVERS_MAX];
    SteamCdn *link;
    SteamNative *s;
    const SoWorkshop *job;
    unsigned count,index;
    unsigned char key[32];
    uint64_t done;
} Transfer;
static int get(Transfer *t,const char *path,size_t max,unsigned char **body,size_t *size)
{
    for(unsigned i=0;i<3&&i<t->count;++i){
        if(so_stop(t->job->cancel))return SO_CANCEL;
        if(steam_native_keepalive(t->s))return SO_NET;
        if(!t->link)t->link=steam_cdn_create(t->servers+t->index,t->job->cancel);
        int status=0;
        if(t->link&&!steam_cdn_get(t->link,path,max,body,size,&status)&&status==200)return 0;
        memory_free(*body);*body=NULL;
        if(t->link)steam_cdn_destroy(t->link);
        t->link=NULL;t->index=(t->index+1)%t->count;
    }
    return so_stop(t->job->cancel)?SO_CANCEL:SO_NET;
}
/* Sort with '/' before other characters so a file immediately precedes
 * its first conflicting child. Compare case-insensitively as Wine does. */
static int path_order(const void *a,const void *b)
{
    const char *x=(*(const SteamManifestFile *const *)a)->name;
    const char *y=(*(const SteamManifestFile *const *)b)->name;
    while(*x&&*y&&!strncasecmp(x,y,1)){++x;++y;}
    if(!*x||!*y)return !!*x-!!*y;
    return *x=='/'?-1:*y=='/'?1:strncasecmp(x,y,1);
}
static int preflight(const SteamManifest *m,const SoWorkshop *job)
{
    if(m->total_original>SO_WS_LIMIT)return SO_LIMIT;
    const SteamManifestFile **sorted=memory_calloc(m->file_count,sizeof(*sorted));
    if(!sorted)return SO_LIMIT;
    uint64_t sum=0;int rc=0;
    for(unsigned i=0;!rc&&i<m->file_count;++i){
        if(so_stop(job->cancel)){rc=SO_CANCEL;break;}
        const SteamManifestFile *f=sorted[i]=m->files+i;
        if(f->size>SO_WS_LIMIT-sum){rc=SO_LIMIT;break;}
        sum+=f->size;
        if(f->link_target||(f->flags&STEAM_FILE_SYMLINK)){rc=SO_FORMAT;break;}
        if(strlen(f->name)>=SO_PATH){rc=SO_LIMIT;break;}
        const char *p=f->name;
        for(unsigned depth=0;;++depth){
            size_t n=strcspn(p,"/");char part[256];
            if(depth>28||n>=sizeof(part)){rc=SO_LIMIT;break;}
            memcpy(part,p,n);part[n]=0;
            if(!allowed(part)){rc=SO_FORMAT;break;}
            if(!p[n])break;
            p+=n+1;
        }
        uint64_t offset=0;
        if((f->flags&STEAM_FILE_DIRECTORY)&&(f->size||f->chunk_count))rc=SO_FORMAT;
        for(unsigned j=0;!rc&&j<f->chunk_count;++j){
            const SteamChunkRef *c=m->chunks+f->chunk_first+j;
            if(c->offset!=offset||!c->size_original||!c->size_compressed||
               c->size_original>STEAM_CHUNK_MAX_SIZE||c->size_compressed>STEAM_CHUNK_MAX_SIZE)rc=SO_FORMAT;
            offset+=c->size_original;
        }
        if(!rc&&offset!=f->size)rc=SO_FORMAT;
    }
    if(!rc&&sum!=m->total_original)rc=SO_VERIFY;
    if(!rc)qsort(sorted,m->file_count,sizeof(*sorted),path_order);
    for(unsigned i=1;!rc&&i<m->file_count;++i){
        const SteamManifestFile *f=sorted[i-1];const char *next=sorted[i]->name;
        size_t n=strlen(f->name);
        if(!strncasecmp(f->name,next,n)&&(!next[n]||(next[n]=='/'&&!(f->flags&STEAM_FILE_DIRECTORY))))rc=SO_FORMAT;
    }
    memory_free(sorted);
    return rc?rc:space(job->prefix,sum);
}
static int destination(int stage,const char *path,int folder)
{
    if(!*path||strlen(path)>=SO_PATH)return -1;
    char name[SO_PATH];strcpy(name,path);
    if(folder){int d=so_dir(stage,name,1);if(d<0)return -1;close(d);return 0;}
    char *file=strrchr(name,'/');int d=stage;
    if(file){*file++=0;d=so_dir(stage,name,1);if(d<0)return -1;}else file=name;
    int fd=allowed(file)?openat(d,file,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600):-1;
    if(d!=stage)close(d);
    return fd;
}
static int write_file(Transfer *t,int stage,const SteamManifest *m,const SteamManifestFile *f)
{
    int dir=!!(f->flags&STEAM_FILE_DIRECTORY);
    int fd=destination(stage,f->name,dir);if(fd<0)return SO_IO;
    if(dir)return 0;
    int rc=0;uint64_t total=0;
    mbedtls_sha1_context sha;mbedtls_sha1_init(&sha);
    if(mbedtls_sha1_starts(&sha))rc=SO_VERIFY;
    for(uint32_t j=0;!rc&&j<f->chunk_count;++j){
        const SteamChunkRef *c=m->chunks+f->chunk_first+j;
        unsigned char *body=NULL,*plain=NULL;size_t n=0;char path[160];
        if(!c->size_original||c->size_original>STEAM_CHUNK_MAX_SIZE||c->size_compressed>STEAM_CHUNK_MAX_SIZE||
           c->offset!=total||steam_cdn_chunk_path(m->depot_id,c->sha,path,sizeof(path))){rc=SO_FORMAT;break;}
        rc=get(t,path,c->size_compressed,&body,&n);
        if(!rc&&!(plain=memory_alloc(c->size_original)))rc=SO_LIMIT;
        if(!rc&&(steam_chunk_process_inplace(body,n,t->key,c,plain)||
                 mbedtls_sha1_update(&sha,plain,c->size_original)))rc=SO_VERIFY;
        if(!rc)rc=so_write(fd,plain,c->size_original);
        memory_free(body);memory_free(plain);
        if(!rc){
            total+=c->size_original;t->done+=c->size_original;
            if(t->job->progress)t->job->progress(t->job->context,t->done,m->total_original);
        }
    }
    unsigned char digest[20];
    if(!rc&&(total!=f->size||mbedtls_sha1_finish(&sha,digest)||
       (total&&memcmp(digest,f->sha_content,sizeof(digest)))))rc=SO_VERIFY;
    if(!rc&&fsync(fd))rc=SO_IO;
    if(close(fd)&&!rc)rc=SO_IO;
    mbedtls_sha1_free(&sha);return rc;
}
static int depot_transfer(Transfer *t,uint32_t depot,const SoItem *item,int stage,SoInstalled *record)
{
    uint64_t code=0;uint32_t app=t->job->app;
    if(steam_native_depot_key(t->s,app,depot,t->key,NULL)||
       steam_native_manifest_code(t->s,app,depot,item->manifest,NULL,&code,NULL))return SO_AUTH;
    if(steam_native_cdn_servers(t->s,t->servers,STEAM_CDN_SERVERS_MAX,&t->count)||!t->count)return SO_NET;
    char path[160];SteamManifest m={0};unsigned char *body=NULL;size_t bytes=0;
    if(steam_cdn_manifest_path(depot,item->manifest,code,path,sizeof(path)))return SO_FORMAT;
    int rc=get(t,path,STEAM_MANIFEST_MAX_BYTES,&body,&bytes);
    if(!rc){
        int err=steam_manifest_parse(body,bytes,t->key,&m);
        if(err)rc=err==STEAM_IO_LIMIT?SO_LIMIT:SO_FORMAT;
    }
    memory_free(body);
    if(rc)return rc;
    if(m.depot_id!=depot||m.gid!=item->manifest||!m.file_count)rc=SO_VERIFY;
    if(!rc)rc=preflight(&m,t->job);
    for(unsigned i=0;!rc&&i<m.file_count;++i)
        rc=so_stop(t->job->cancel)?SO_CANCEL:write_file(t,stage,&m,m.files+i);
    if(!rc&&m.total_original!=t->done)rc=SO_VERIFY;
    if(!rc){
        record->local.bytes=t->done;
        if(allowed(item->filename)&&steam_manifest_find(&m,item->filename))strcpy(record->primary,item->filename);
    }
    steam_manifest_free(&m);return rc;
}
int so_ws_download(const SoWorkshop *job,SteamNative *s,uint32_t depot,const SoItem *item,int content,int stage,SoInstalled *record)
{
    if(item->bytes>SO_WS_LIMIT)return SO_LIMIT;
    if(!item->id||!item->manifest||item->banned)return SO_FORMAT;
    if(item->legacy)return legacy(job,item,content,stage,record);
    Transfer t={.s=s,.job=job};
    int rc=depot_transfer(&t,depot,item,stage,record);
    if(t.link)steam_cdn_destroy(t.link);
    steam_secure_zero(&t,sizeof(t));return rc;
}
