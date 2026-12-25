/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(steam): Verify and stage Valve client files | Sprawdzanie i instalacja klienta Valve */
#include "internal.h"
#include "release_fetch.h"
#define CLIENT_CDN "client-update.akamai.steamstatic.com"
#define LIMIT (512u<<20)
#define PART ".bins.zip"
#define STAGE ".client-stage"
#define BACKUP ".client-prior"
#define MARK ".ps5pcgl-client"
static const char *const host_name[]={"steam.exe","steam-ceg.exe"};
static const char *const host_sha[]={
    "bcc529fab289eb84fe071aadf98953ff46c13faf0a0b11c96091e15d379762e1",
    "3be38cc8e8e025ba320292ce47dfe28b0bd128c138a9f9f0c20c824f72ccb8a4"
};
static const char *const omit[]={"crashhandler.dll","crashhandler64.dll","steamerrorreporter.exe","steamerrorreporter64.exe"};

static int lower_hex(const char *s,size_t n)
{
    return strlen(s)==n&&strspn(s,"0123456789abcdef")==n;
}
static int field(void *ctx,int event,const SteamVdfNode *n)
{
    SoPackage *p=ctx;
    if(!n->depth)return strcmp(n->key,"win64")!=0;
    if(event!=STEAM_VDF_VALUE)return 0;
    const char *v=n->value;
    if(n->depth==1&&!strcmp(n->key,"version")){
        uint64_t id;
        if(n->truncated||*p->version||strlen(v)>=sizeof(p->version)||so_number(v,&id)||!id)return -1;
        strcpy(p->version,v);
    }
    if(n->depth!=2||strcmp(n->path[1],"bins_win64"))return 0;
    if(!strcmp(n->key,"sha2")){
        if(n->truncated||*p->sha||!lower_hex(v,64))return -1;
        strcpy(p->sha,v);
    }else if(!strcmp(n->key,"size")){
        if(n->truncated||p->size||so_number(v,&p->size)||!p->size||p->size>LIMIT)return -1;
    }else if(!strcmp(n->key,"file")){
        const char prefix[]="bins_win64.zip.";
        if(n->truncated||*p->file||strncmp(v,prefix,sizeof(prefix)-1)||!lower_hex(v+sizeof(prefix)-1,40))return -1;
        strcpy(p->file,v);
    }
    return 0;
}
int so_package_parse(SteamSlice in,SoPackage *p)
{
    if(!p||!in.data||!in.size||in.size>(1u<<20))return SO_FORMAT;
    *p=(SoPackage){0};
    /* Valve appends separate signature objects. Only accept the first, complete
     * win64 root over authenticated HTTPS. Keep braces inside strings opaque. */
    unsigned depth=0,quote=0;
    for(size_t i=0;i<in.size;++i){
        unsigned c=in.data[i];
        if(quote&&c=='\\'){++i;continue;}
        if(c=='"')quote^=1;
        else if(!quote&&c=='{')++depth;
        else if(!quote&&c=='}'&&depth&&!--depth){
            if(steam_vdf_walk((SteamSlice){in.data,i+1},256,field,p))return SO_FORMAT;
            return *p->version&&*p->file&&*p->sha&&p->size?0:SO_FORMAT;
        }
    }
    return SO_FORMAT;
}

/* On the private, already SHA-256 verified working copy only. Convert Windows
 * separators in matching local/central names. release_fetch_unzip still checks
 * traversal, CRC, offsets, types, expansion limits and duplicate names. */
static unsigned u16(const unsigned char *p){return p[0]+256u*p[1];}
static int separators(int fd,uint64_t size)
{
    unsigned char e[22],c[46],l[30],a[512],b[512];
    if(size<22||pread(fd,e,22,size-22)!=22||steam_le32(e)!=0x06054b50||u16(e+20)||u16(e+10)>2048)return SO_FORMAT;
    uint64_t at=steam_le32(e+16),cd=at;
    if(cd+steam_le32(e+12)!=size-22)return SO_FORMAT;
    for(unsigned i=0;i<u16(e+10);++i){
        if(pread(fd,c,46,at)!=46||steam_le32(c)!=0x02014b50)return SO_FORMAT;
        unsigned n=u16(c+28);uint64_t off=steam_le32(c+42);
        if(!n||n>sizeof(a)||off+30+n>cd||at+46+n>size-22||pread(fd,l,30,off)!=30||
           steam_le32(l)!=0x04034b50||u16(l+26)!=n||pread(fd,a,n,at+46)!=n||
           pread(fd,b,n,off+30)!=n||memcmp(a,b,n))return SO_FORMAT;
        if(memchr(a,'\\',n)){
            for(unsigned k=0;k<n;++k)if(a[k]=='\\')a[k]='/';
            if(pwrite(fd,a,n,at+46)!=n||pwrite(fd,a,n,off+30)!=n)return SO_IO;
        }
        at+=46+n+u16(c+30)+u16(c+32);
    }
    return at==size-22?0:SO_FORMAT;
}
static int copy_host(int from,int to,unsigned i)
{
    int fd=so_file(from,host_name[i]);
    if(fd<0)return SO_IO;
    int out=openat(to,host_name[i],O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0700);
    if(out<0){close(fd);return SO_IO;}
    unsigned char data[8192];ssize_t n;int rc=0;
    while((n=read(fd,data,sizeof(data)))>0)if((rc=so_write(out,data,(size_t)n)))break;
    if(n<0||fsync(out))rc=SO_IO;
    close(fd);close(out);
    char digest[65];
    return rc||so_hash(to,host_name[i],digest)||strcmp(digest,host_sha[i])?SO_VERIFY:0;
}
static int fingerprint(int dir,SoClient *c)
{
    int bin=so_dir(dir,"bin",0);
    if(bin<0)return SO_VERIFY;
    int rc=so_hash(dir,"steamclient64.dll",c->dll64)||so_hash(dir,"steamclient.dll",c->dll32)||
           so_hash(bin,"SteamService.dll",c->service);
    close(bin);
    return rc?SO_VERIFY:0;
}
int so_client_check(const char *parent,SoClient *out)
{
    if(!out)return SO_FORMAT;
    *out=(SoClient){0};
    int root=so_root(parent);if(root<0)return SO_IO;
    int dir=so_dir(root,"client",0);close(root);if(dir<0)return SO_IO;
    int m=so_file(dir,MARK);SoClient expected={0};char digest[65];int rc=SO_VERIFY;
    if(m<0)goto done;
    if(read(m,&expected,sizeof(expected))!=sizeof(expected)||read(m,digest,1)!=0||
       !expected.version[0]||!memchr(expected.version,0,sizeof(expected.version)))goto done;
    for(unsigned i=0;i<2;++i)
        if(so_hash(dir,host_name[i],digest)||strcmp(digest,host_sha[i]))goto done;
    for(unsigned i=0;i<4;++i){
        struct stat st;if(!fstatat(dir,omit[i],&st,AT_SYMLINK_NOFOLLOW)||errno!=ENOENT)goto done;
    }
    strcpy(out->version,expected.version);
    if(!fingerprint(dir,out)&&!memcmp(&expected,out,sizeof(expected)))rc=0;
done:
    if(m>=0)close(m);
    close(dir);
    if(rc)*out=(SoClient){0};
    return rc;
}
static int owned(int dir,const char *name)
{
    int d=so_dir(dir,name,0);if(d<0)return errno==ENOENT?0:-1;
    int f=so_file(d,MARK);close(d);
    if(f<0)return -1;
    close(f);return 1;
}
int so_client_install(const char *parent,const char *hosts,atomic_int *flag,SoProgress progress,void *ctx,SoClient *out)
{
    if(!out||!flag||!parent||!hosts||strlen(parent)>420)return SO_FORMAT;
    *out=(SoClient){0};
    int root=so_root(parent);if(root<0)return SO_IO;
    int rc=SO_IO,fd=-1,stage=-1,src=-1,status=0;
    unsigned char *text=NULL;size_t len=0;SoPackage p;
    char zip[SO_PATH],dest[SO_PATH],path[160],digest[65];
    int current=owned(root,"client"),old=owned(root,BACKUP);
    if(current<0||old<0){rc=SO_CONFLICT;goto done;}
    if(!current&&old){
        if(renameat(root,BACKUP,root,"client"))goto done;
        current=1;
    }
    if(so_stop(flag)){rc=SO_CANCEL;goto done;}
    if(steam_http_get(CLIENT_CDN,"/steam_client_win64",1u<<20,flag,&text,&len,&status)||status!=200){rc=SO_NET;goto done;}
    if(so_package_parse((SteamSlice){text,len},&p)){rc=SO_FORMAT;goto done;}
    if(current&&!so_client_check(parent,out)&&!strcmp(out->version,p.version)){rc=0;goto done;}
    *out=(SoClient){0};
    if(release_fetch_space(parent,p.size+(512u<<20))||so_tree(root,STAGE,16)||so_remove(root,PART))goto done;
    fd=openat(root,PART,O_CREAT|O_EXCL|O_RDWR|O_NOFOLLOW,0600);
    if(fd<0)goto done;
    snprintf(path,sizeof(path),"/%s",p.file);
    if((rc=so_range(CLIENT_CDN,path,p.size,fd,flag,progress,ctx)))goto done;
    if(fsync(fd)||so_hash(root,PART,digest)||strcmp(digest,p.sha)){rc=SO_VERIFY;goto done;}
    if((rc=separators(fd,p.size)))goto done;
    close(fd);fd=-1;
    snprintf(zip,sizeof(zip),"%s/" PART,parent);snprintf(dest,sizeof(dest),"%s/" STAGE,parent);
    rc=SO_IO;
    if(mkdirat(root,STAGE,0700))goto done;
    if(release_fetch_unzip(zip,dest,512u<<20,2048,flag,NULL,NULL,NULL)){rc=SO_VERIFY;goto done;}
    stage=so_dir(root,STAGE,0);src=so_root(hosts);
    if(stage<0||src<0)goto done;
    for(unsigned i=0;i<4;++i)if(so_remove(stage,omit[i]))goto done;
    for(unsigned i=0;i<2;++i)if((rc=copy_host(src,stage,i)))goto done;
    if((rc=fingerprint(stage,out)))goto done;
    strcpy(out->version,p.version);
    rc=SO_IO;
    if(so_atomic(stage,MARK,out,sizeof(*out))||so_stop(flag))goto done;
    if(current&&(so_tree(root,BACKUP,16)||renameat(root,"client",root,BACKUP)))goto done;
    if(renameat(root,STAGE,root,"client")){
        if(current)renameat(root,BACKUP,root,"client");
        goto done;
    }
    rc=0;
    if(current)so_tree(root,BACKUP,16);
done:
    memory_free(text);
    if(src>=0)close(src);
    if(stage>=0)close(stage);
    if(fd>=0)close(fd);
    if(rc!=SO_CONFLICT){so_remove(root,PART);so_tree(root,STAGE,16);}
    close(root);
    if(rc){*out=(SoClient){0};if(so_stop(flag))rc=SO_CANCEL;}
    return rc;
}
