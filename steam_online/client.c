/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(steam): Verify and stage Valve client files | Sprawdzanie i instalacja klienta Valve */
#include "internal.h"
#include "release_fetch.h"
#include "host/core/client_build.h"
#define CLIENT_CDN "client-update.akamai.steamstatic.com"
#define LIMIT (512u<<20)
#define PART "." SHC_ARCHIVE ".part"
#define WORK_ZIP ".client-work.zip"
#define TRASH ".client-trash"
#define FILES ".ps5pcgl-files"
/* SHA-256 of the installed Valve file list in archive order, excluding omit[]. */
#define FILES_SHA "c364a934cee54a1b69183a0aabf418f0c3b33811dc72d8412fb3bb20d5aedc92"
static const SoPackage pinned={SHC_BUILD,SHC_ARCHIVE,SHC_ARCHIVE_SHA,SHC_ARCHIVE_SIZE};
#define STAGE ".client-stage"
#define BACKUP ".client-prior"
#define MARK ".ps5pcgl-client"
static const char *const host_name[]={"steam.exe","steam-ceg.exe"};
static const char *const host_sha[]={
    "dfcf405dfbddc2e8de5202713129f9ea2d54d3fc5a4a209cb6a45258c1759990",
    "347075b2aff13ae857b493ae32349dc7f5a7071e8de5c46fe40bf2935e7008d0"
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
static int executable(const char *path)
{
    size_t n=strlen(path);
    return n>=4&&(!strcasecmp(path+n-4,".exe")||!strcasecmp(path+n-4,".dll"));
}
/* The inventory hash authenticates the list, but a search-path DLL need
 * not be listed. Compare exact spellings, including on case-sensitive disks. */
static int check_directory(int root,const char *sub,const char *list,size_t used,atomic_int *cancel)
{
    int fd=sub?so_dir(root,sub,0):openat(root,".",O_RDONLY|O_DIRECTORY|O_NOFOLLOW);
    if(fd<0)return SO_VERIFY;
    DIR *d=fdopendir(fd);if(!d){close(fd);return SO_IO;}
    int rc=0;unsigned visited=0;
    for(;;){
        if(so_stop(cancel)){rc=SO_CANCEL;break;}
        errno=0;struct dirent *e=readdir(d);
        if(!e){if(errno)rc=SO_IO;break;}
        if(++visited>4096){rc=SO_LIMIT;break;}
        const char *name=e->d_name;if(!executable(name))continue;
        struct stat st;
        if(fstatat(fd,name,&st,AT_SYMLINK_NOFOLLOW)||!S_ISREG(st.st_mode)||st.st_nlink>1){rc=SO_VERIFY;break;}
        if(!sub&&(!strcmp(name,host_name[0])||!strcmp(name,host_name[1])))continue;
        char path[300];int n=snprintf(path,sizeof(path),"%s%s",sub?"bin/":"",name);
        if(n<0||(size_t)n>=sizeof(path)){rc=SO_VERIFY;break;}
        const char *line=list;int known=0;
        while(line<list+used){
            const char *end=memchr(line,'\n',(size_t)(list+used-line));
            if(!end)break;
            if(end-line==65+n&&!memcmp(line+65,path,(size_t)n)){known=1;break;}
            line=end+1;
        }
        if(!known){rc=SO_VERIFY;break;}
    }
    closedir(d);return rc;
}
static int file_digest(int root,char *path,char digest[65],SoClient *client,atomic_int *cancel)
{
    char *slash=strrchr(path,'/');
    int dir=root;
    if(slash){
        *slash=0;dir=so_dir(root,path,0);*slash='/';
        if(dir<0)return SO_VERIFY;
    }
    int rc=so_hash_cancel(dir,slash?slash+1:path,digest,cancel);
    if(dir!=root)close(dir);
    if(rc)return rc==SO_CANCEL?rc:SO_VERIFY;
    if(!strcmp(path,"steamclient64.dll"))strcpy(client->dll64,digest);
    if(!strcmp(path,"steamclient.dll"))strcpy(client->dll32,digest);
    if(!strcmp(path,"bin/SteamService.dll"))strcpy(client->service,digest);
    return 0;
}
/* Read only the normalized central directory already checked by separators()
 * and the extractor. Cache one line per installed file in the private tree.
 * Bind the entire list to the build so truncation or a rewritten list fails. */
static int inventory(int dir,int zip,uint64_t size,SoClient *client,unsigned mode,atomic_int *cancel)
{
    char list[8192],digest[65];size_t used=0;int rc;
    if(zip>=0){
        unsigned char end[22],entry[46];
        if(pread(zip,end,22,size-22)!=22)return SO_IO;
        uint64_t at=steam_le32(end+16);
        for(unsigned i=0;i<u16(end+10);++i){
            if(pread(zip,entry,46,at)!=46)return SO_IO;
            unsigned n=u16(entry+28);char name[513];
            if(!n||n>=sizeof(name)||pread(zip,name,n,at+46)!=n)return SO_VERIFY;
            at+=46+n+u16(entry+30)+u16(entry+32);name[n]=0;
            if(name[n-1]=='/')continue;
            unsigned j=0;while(j<4&&strcmp(omit[j],name))++j;
            if(j<4)continue;
            if((rc=file_digest(dir,name,digest,client,cancel)))return rc;
            int len=snprintf(list+used,sizeof(list)-used,"%s %s\n",digest,name);
            if(len<0||(size_t)len>=sizeof(list)-used)return SO_LIMIT;
            used+=(size_t)len;
        }
    }else{
        int fd=so_file(dir,FILES);if(fd<0)return SO_VERIFY;
        ssize_t n=read(fd,list,sizeof(list));close(fd);
        if(n<=0||n>=(ssize_t)sizeof(list))return SO_VERIFY;
        used=(size_t)n;
    }
    RuntimeSha256 hash;unsigned char raw[32];
    runtime_sha256_init(&hash);runtime_sha256_update(&hash,list,used);
    runtime_sha256_final(&hash,raw);runtime_sha256_hex(raw,digest);
    if(strcmp(digest,FILES_SHA))return SO_VERIFY;
    if((rc=check_directory(dir,NULL,list,used,cancel))||(rc=check_directory(dir,"bin",list,used,cancel)))return rc;
    if(zip<0)for(char *p=list;p<list+used;){
        char *end=memchr(p,'\n',(size_t)(list+used-p));
        if(!end||end-p<66||p[64]!=' ')return SO_VERIFY;
        *end=0;
        /* Extraction authenticates every byte. Subsequent preflight checks
         * all binaries. The CM worker rechecks only this host's LoadLibrary set. */
        const char *name=p+65;
        int check=mode==SO_OFF?executable(name):mode==SO_ONLINE?!strcmp(name,"steamclient64.dll"):
                  !strcmp(name,"steamclient.dll")||!strcmp(name,"bin/SteamService.dll");
        if(check){
            if((rc=file_digest(dir,p+65,digest,client,cancel)))return rc;
            if(memcmp(p,digest,64))return SO_VERIFY;
        }
        p=end+1;
    }
    if(mode!=SO_CEG&&!ShcClientAccepted(client->dll64,NULL,0))return SO_VERIFY;
    if(mode!=SO_ONLINE&&!ShcClientAccepted(client->dll32,client->service,1))return SO_VERIFY;
    return zip<0?0:so_atomic(dir,FILES,list,used);
}
int so_client_check(const char *parent,SoClient *out){return so_client_verify(parent,out,SO_OFF,NULL);}
int so_client_verify(const char *parent,SoClient *out,unsigned mode,atomic_int *cancel)
{
    if(!out||mode>SO_CEG)return SO_FORMAT;
    *out=(SoClient){0};
    int root=so_root(parent);if(root<0)return SO_IO;
    int dir=so_dir(root,"client",0);close(root);if(dir<0)return SO_IO;
    int m=so_file(dir,MARK);SoClient expected={0};char digest[65];int rc=SO_VERIFY;
    if(m<0)goto done;
    if(read(m,&expected,sizeof(expected))!=sizeof(expected)||read(m,digest,1)!=0||
       !expected.version[0]||!memchr(expected.version,0,sizeof(expected.version)))goto done;
    for(unsigned i=0;i<2;++i){
        if(mode&&i!=(unsigned)(mode==SO_CEG))continue;
        int hash=so_hash_cancel(dir,host_name[i],digest,cancel);
        if(hash==SO_CANCEL){rc=hash;goto done;}
        if(hash||strcmp(digest,host_sha[i]))goto done;
    }
    for(unsigned i=0;i<4;++i){
        struct stat st;if(!fstatat(dir,omit[i],&st,AT_SYMLINK_NOFOLLOW)||errno!=ENOENT)goto done;
    }
    if(strcmp(expected.version,pinned.version))goto done;
    rc=inventory(dir,-1,0,out,mode,cancel);
    if(rc)goto done;
    strcpy(out->version,expected.version);
    if((mode!=SO_CEG&&memcmp(expected.dll64,out->dll64,sizeof(out->dll64)))||
       (mode!=SO_ONLINE&&(memcmp(expected.dll32,out->dll32,sizeof(out->dll32))||
                          memcmp(expected.service,out->service,sizeof(out->service)))))rc=SO_VERIFY;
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
static int drop_backup(int root)
{
    if(renameat(root,BACKUP,root,TRASH))return SO_IO;
    return so_tree(root,TRASH,16);
}
int so_client_install(const char *parent,const char *hosts,atomic_int *flag,SoProgress progress,void *ctx,SoClient *out)
{
    if(!out||!flag||!parent||!hosts||strlen(parent)>420)return SO_FORMAT;
    *out=(SoClient){0};
    int root=so_root(parent);if(root<0)return SO_IO;
    int rc=SO_IO,fd=-1,stage=-1,src=-1,partial=0;
    const SoPackage p=pinned;
    uint64_t have=0;
    char zip[SO_PATH],dest[SO_PATH],path[160],digest[65];
    int current=owned(root,"client"),old=owned(root,BACKUP);
    if(current<0||old<0){rc=SO_CONFLICT;goto done;}
    if(so_tree(root,TRASH,16)||so_tree(root,STAGE,16)||so_remove(root,WORK_ZIP))goto done;
    if(current&&old&&drop_backup(root))goto done;
    if(!current&&old){
        if(renameat(root,BACKUP,root,"client"))goto done;
        current=1;
    }
    if(so_stop(flag)){rc=SO_CANCEL;goto done;}
    static const char prefix[]=".bins_win64.zip.";
    char keep[1][41];memcpy(keep[0],&PART[sizeof(prefix)-1],40);keep[0][40]=0;
    if((rc=so_prune_parts(root,prefix,keep,1,flag)))goto done;
    if(current){
        rc=so_client_verify(parent,out,SO_OFF,flag);
        if(!rc||rc==SO_CANCEL)goto done;
    }
    rc=SO_IO;
    *out=(SoClient){0};
    fd=so_partial(root,PART,p.size,&have);
    if(fd<0||release_fetch_space(parent,p.size-have+(512u<<20)))goto done;
    partial=1;
    snprintf(path,sizeof(path),"/%s",p.file);
    rc=so_range(CLIENT_CDN,path,p.size,fd,flag,progress,ctx);
    if(rc==STEAM_IO_NOT_FOUND)rc=SO_PACKAGE_GONE;
    if(rc)goto done;
    if(fsync(fd)){rc=SO_IO;goto done;}
    if((rc=so_hash_cancel(root,PART,digest,flag)))goto done;
    if(strcmp(digest,p.sha)){rc=SO_VERIFY;goto done;}
    /* Never leave a normalized or half-normalized ZIP under the resumable name. */
    if(renameat(root,PART,root,WORK_ZIP)){rc=SO_IO;goto done;}
    partial=0;
    if((rc=separators(fd,p.size)))goto done;
    snprintf(zip,sizeof(zip),"%s/" WORK_ZIP,parent);snprintf(dest,sizeof(dest),"%s/" STAGE,parent);
    rc=SO_IO;
    if(mkdirat(root,STAGE,0700))goto done;
    if(release_fetch_unzip(zip,dest,512u<<20,2048,flag,NULL,NULL,NULL)){rc=SO_VERIFY;goto done;}
    stage=so_dir(root,STAGE,0);src=so_root(hosts);
    if(stage<0||src<0)goto done;
    for(unsigned i=0;i<4;++i)if(so_remove(stage,omit[i]))goto done;
    for(unsigned i=0;i<2;++i)if((rc=copy_host(src,stage,i)))goto done;
    if((rc=inventory(stage,fd,p.size,out,SO_OFF,flag)))goto done;
    strcpy(out->version,p.version);
    rc=SO_IO;
    if(so_atomic(stage,MARK,out,sizeof(*out))||so_stop(flag))goto done;
    if(current&&renameat(root,"client",root,BACKUP))goto done;
    if(renameat(root,STAGE,root,"client")){
        if(current)renameat(root,BACKUP,root,"client");
        goto done;
    }
    rc=current?drop_backup(root):0;
done:
    if(src>=0)close(src);
    if(stage>=0)close(stage);
    if(fd>=0)close(fd);
    if(partial&&rc!=SO_NET&&rc!=SO_CANCEL&&so_remove(root,PART))rc=SO_IO;
    if(rc!=SO_CONFLICT&&(so_remove(root,WORK_ZIP)||so_tree(root,STAGE,16)))rc=SO_IO;
    close(root);
    if(rc){*out=(SoClient){0};if(so_stop(flag))rc=SO_CANCEL;}
    return rc;
}
