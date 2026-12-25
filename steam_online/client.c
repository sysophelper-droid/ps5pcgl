/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(steam): Verify and stage Valve client files | Sprawdzanie i instalacja klienta Valve */
#include "internal.h"
#include "release_fetch.h"
#include "app_version.h"
#include <time.h>
#define CLIENT_CDN "client-update.akamai.steamstatic.com"
#define LIMIT (512u<<20)
#define WORK_ZIP ".client-work.zip"
#define TRASH ".client-trash"
#define DISPLACED ".client-displaced"
#define FILES ".ps5pcgl-files"
/* Only for migrating the previous release locally, before receipts existed. */
#define FILES_SHA "c364a934cee54a1b69183a0aabf418f0c3b33811dc72d8412fb3bb20d5aedc92"
static const SoPackage fallback={SHC_BUILD,SHC_ARCHIVE,SHC_ARCHIVE_SHA,SHC_ARCHIVE_SIZE};
#define STAGE ".client-stage"
#define BACKUP ".client-prior"
#define MARK ".ps5pcgl-client"
static const char *const host_name[]={"steam.exe","steam-ceg.exe"};
static const char *const host_sha[]={
    "8742edce66c5eb958be3aef1f1f29cfa0680afe876f9376de88703eb0bdb5775",
    "3ae2a1f3f7f978dc328b1904499b848cd5df2c810460d04fdbf96e5225bd64e0"
};
static const char *const omit[]={"crashhandler.dll","crashhandler64.dll","steamerrorreporter.exe","steamerrorreporter64.exe"};

static int lower_hex(const char *s,size_t n)
{
    return strlen(s)==n&&strspn(s,"0123456789abcdef")==n;
}
static int version(const char *v)
{
    uint64_t id;
    return v[0]!='0'&&strlen(v)<=10&&!so_number(v,&id)&&id&&id<=UINT32_MAX;
}
typedef struct {SoPackage *p;int bins;} Manifest;
static int field(void *ctx,int event,const SteamVdfNode *n)
{
    Manifest *m=ctx;SoPackage *p=m->p;
    if(n->depth==1&&!strcmp(n->key,"bins_win64")&&event!=STEAM_VDF_CLOSE){
        if(event!=STEAM_VDF_OPEN||m->bins)return -1;
        m->bins=1;
    }
    if(event==STEAM_VDF_OPEN&&((n->depth==1&&!strcmp(n->key,"version"))||
       (n->depth==2&&!strcmp(n->path[1],"bins_win64")&&
        (!strcmp(n->key,"file")||!strcmp(n->key,"size")||!strcmp(n->key,"sha2")))))return -1;
    if(!n->depth)return strcmp(n->key,"win64")!=0;
    if(event!=STEAM_VDF_VALUE)return 0;
    const char *v=n->value;
    if(n->depth==1&&!strcmp(n->key,"version")){
        if(n->truncated||*p->version||!version(v))return -1;
        strcpy(p->version,v);
    }
    if(n->depth!=2||strcmp(n->path[1],"bins_win64"))return 0;
    if(!strcmp(n->key,"sha2")){
        if(n->truncated||*p->sha||!lower_hex(v,64))return -1;
        strcpy(p->sha,v);
    }else if(!strcmp(n->key,"size")){
        if(n->truncated||p->size||*v=='0'||so_number(v,&p->size)||!p->size||p->size>LIMIT)return -1;
    }else if(!strcmp(n->key,"file")){
        const char prefix[]="bins_win64.zip.";
        if(n->truncated||*p->file||strncmp(v,prefix,sizeof(prefix)-1)||!lower_hex(v+sizeof(prefix)-1,40))return -1;
        strcpy(p->file,v);
    }
    return 0;
}
int so_package_parse(SteamSlice in,SoPackage *p)
{
    if(!p||!in.data||!in.size||in.size>(1u<<20)||memchr(in.data,0,in.size))return SO_FORMAT;
    *p=(SoPackage){0};Manifest m={p,0};
    /* Valve appends separate signature objects. Only accept the first, complete
     * win64 root over authenticated HTTPS. Keep braces inside strings opaque. */
    unsigned depth=0,quote=0;
    for(size_t i=0;i<in.size;++i){
        unsigned c=in.data[i];
        if(quote&&c=='\\'){++i;continue;}
        if(c=='"')quote^=1;
        else if(!quote&&c=='{')++depth;
        else if(!quote&&c=='}'&&depth&&!--depth){
            if(steam_vdf_walk((SteamSlice){in.data,i+1},256,field,&m))return SO_FORMAT;
            return *p->version&&*p->file&&*p->sha&&p->size?0:SO_FORMAT;
        }
    }
    return SO_FORMAT;
}

static int latest(SoPackage *p,atomic_int *flag)
{
    unsigned char *data=NULL;size_t n=0;int status=0;
    int err=steam_http_get_persistent(CLIENT_CDN,"/steam_client_win64","text/plain",
        "User-Agent: Launcher/1\r\n",1u<<20,flag,&data,&n,&status);
    int rc=so_stop(flag)?SO_CANCEL:err||status!=200?SO_NET:so_package_parse((SteamSlice){data,n},p);
    memory_free(data);return rc;
}
static int exact(int dir,const char *name,void *buf,size_t size)
{
    int f=so_file(dir,name);if(f<0)return SO_VERIFY;
    char extra;
    int ok=read(f,buf,size)==(ssize_t)size&&!read(f,&extra,1);
    close(f);return ok?0:SO_VERIFY;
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
    const char *temp=".helper.tmp";
    if(so_remove(to,temp))return SO_IO;
    int fd=so_file(from,host_name[i]);
    if(fd<0)return SO_IO;
    int out=openat(to,temp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0700);
    if(out<0){close(fd);return SO_IO;}
    unsigned char data[8192];ssize_t n;int rc=0;
    while((n=read(fd,data,sizeof(data)))>0)if((rc=so_write(out,data,(size_t)n)))break;
    if(n<0||fsync(out))rc=SO_IO;
    close(fd);close(out);
    char digest[65];
    if(rc||so_hash(to,temp,digest)||strcmp(digest,host_sha[i]))return SO_VERIFY;
    return renameat(to,temp,to,host_name[i])||fsync(to)?SO_IO:0;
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
#define LIST_BYTES (256u<<10)
static int inventory_data(char *list,int dir,int zip,uint64_t size,SoClient *client,unsigned mode,atomic_int *cancel,char seal[65])
{
    char digest[65];size_t used=0;int rc;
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
            if(strlen(name)!=n||strpbrk(name,"\r\n")||name[0]=='.'||!strcasecmp(name,"steam.exe")||!strcasecmp(name,"steam-ceg.exe"))return SO_VERIFY;
            unsigned j=0;while(j<4&&strcmp(omit[j],name))++j;
            if(j<4)continue;
            if((rc=file_digest(dir,name,digest,client,cancel)))return rc;
            int len=snprintf(list+used,LIST_BYTES-used,"%s %s\n",digest,name);
            if(len<0||(size_t)len>=LIST_BYTES-used)return SO_LIMIT;
            used+=(size_t)len;
        }
    }else{
        int fd=so_file(dir,FILES);if(fd<0)return SO_VERIFY;
        ssize_t n=read(fd,list,LIST_BYTES);close(fd);
        if(n<=0||n>=(ssize_t)LIST_BYTES)return SO_VERIFY;
        used=(size_t)n;
    }
    RuntimeSha256 hash;unsigned char raw[32];
    runtime_sha256_init(&hash);runtime_sha256_update(&hash,list,used);
    runtime_sha256_final(&hash,raw);runtime_sha256_hex(raw,digest);
    if(zip>=0)strcpy(seal,digest);
    else if(memcmp(digest,seal,65))return SO_VERIFY;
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
    return zip<0?0:so_atomic(dir,FILES,list,used);
}
static int inventory(int dir,int zip,uint64_t size,SoClient *client,unsigned mode,atomic_int *cancel,char seal[65])
{
    char *list=memory_alloc(LIST_BYTES);if(!list)return SO_LIMIT;
    int rc=inventory_data(list,dir,zip,size,client,mode,cancel,seal);
    memory_free(list);return rc;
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
    if(renameat(root,BACKUP,root,TRASH)||fsync(root))return SO_IO;
    return so_tree(root,TRASH,16);
}
/* The client can write its own directory. Keep the seal and supported modes
 * separately in the app-private parent. A receipt is immutable for a version,
 * including while another version is being staged. */
typedef struct {SoClient files;char seal[65];unsigned char modes;} Receipt;
static const char *const tables[]={".slots64",".slots32"};
static int marker(int d,SoClient *c)
{
    return exact(d,MARK,c,sizeof(*c))||!memchr(c->version,0,sizeof(c->version))||
        !version(c->version)||c->dll64[64]||c->dll32[64]||c->service[64]?SO_VERIFY:0;
}
static int receipt(int root,int d,Receipt *r)
{
    SoClient c;char name[64];
    if(marker(d,&c))return SO_VERIFY;
    snprintf(name,sizeof(name),".receipt-%s",c.version);
    if(exact(root,name,r,sizeof(*r))||memcmp(&r->files,&c,sizeof(c))||!r->modes||r->modes>3||
       r->seal[64]||!lower_hex(r->seal,64))return SO_VERIFY;
    return 0;
}
/* The extractor syncs files. Persist directory entries bottom-up before
 * moving the old client. Bound both the depth and the traversal. */
static int sync_dirs(int d,unsigned depth,unsigned *left,atomic_int *flag)
{
    if(!depth)return SO_LIMIT;
    int fd=openat(d,".",O_RDONLY|O_DIRECTORY|O_NOFOLLOW);if(fd<0)return SO_IO;
    DIR *dir=fdopendir(fd);if(!dir){close(fd);return SO_IO;}
    int rc=0;
    for(;;){
        if(so_stop(flag)){rc=SO_CANCEL;break;}
        errno=0;struct dirent *e=readdir(dir);
        if(!e){if(errno)rc=SO_IO;break;}
        if(!strcmp(e->d_name,".")||!strcmp(e->d_name,".."))continue;
        if(!*left){rc=SO_LIMIT;break;}
        --*left;
        struct stat st;
        if(fstatat(d,e->d_name,&st,AT_SYMLINK_NOFOLLOW)){rc=SO_IO;break;}
        if(S_ISREG(st.st_mode))continue;
        if(!S_ISDIR(st.st_mode)){rc=SO_VERIFY;break;}
        int child=so_dir(d,e->d_name,0);if(child<0){rc=SO_IO;break;}
        rc=sync_dirs(child,depth-1,left,flag);close(child);if(rc)break;
    }
    closedir(dir);
    return rc?rc:fsync(d)?SO_IO:0;
}
static int seal_files(int root,int d,Receipt *r,unsigned need,atomic_int *flag)
{
    for(int i=0;i<2;i++){
        ShcSlots t;int rc=so_resolve(d,i,&t,flag);
        if(rc==SO_UNSUPPORTED)continue;
        if(rc)return rc;
        if(!ShcTableValid(&t,i?r->files.dll32:r->files.dll64,r->files.service,i))return SO_VERIFY;
        if(so_atomic(d,tables[i],&t,sizeof(t)))return SO_IO;
        r->modes|=1u<<i;
    }
    if(!r->modes||(r->modes&need)!=need)return SO_UNSUPPORTED;
    char name[64];snprintf(name,sizeof(name),".receipt-%s",r->files.version);
    struct stat st;Receipt existing;
    if(!fstatat(root,name,&st,AT_SYMLINK_NOFOLLOW)){
        if(exact(root,name,&existing,sizeof(existing))||memcmp(r,&existing,sizeof(existing)))return SO_VERIFY;
    }else if(errno!=ENOENT||so_atomic(root,name,r,sizeof(*r)))return SO_IO;
    return fsync(root)||so_atomic(d,MARK,&r->files,sizeof(r->files))||fsync(d)?SO_IO:0;
}
/* Runtime rejection is durable per version and mode. It is separate from
 * a static parse failure, which a later launcher may learn to resolve. */
#define RESULT ".client-result"
#define FEEDBACK ".client-feedback"
static int denied(int root,const char *v,unsigned add)
{
    if(!*v)return 0;
    char name[64];snprintf(name,sizeof(name),".incompatible-%s",v);
    unsigned char mask=0;struct stat st;
    if(!fstatat(root,name,&st,AT_SYMLINK_NOFOLLOW)){
        if(exact(root,name,&mask,1)||!mask||mask>3)return SO_VERIFY;
    }else if(errno!=ENOENT)return SO_IO;
    if(add&&!(add&mask)){
        mask|=add;
        if(so_atomic(root,name,&mask,1)||fsync(root))return SO_IO;
    }
    return mask;
}
static int finish_trial(int root,int d,int prior)
{
    struct stat st;char record[65];Receipt r;
    if(fstatat(d,RESULT,&st,AT_SYMLINK_NOFOLLOW))return errno==ENOENT?0:SO_IO;
    if(exact(d,RESULT,record,sizeof(record))||receipt(root,d,&r))return SO_VERIFY;
    int ready=record[0]=='A'||record[0]=='B';
    if(!ready&&record[0]!='a'&&record[0]!='b')return SO_VERIFY;
    unsigned mode=record[0]=='A'||record[0]=='a'?SO_ONLINE:SO_CEG;
    if(!(r.modes&mode)||memcmp(record+1,mode==SO_ONLINE?r.files.dll64:r.files.dll32,64))return SO_VERIFY;
    if(ready){
        if(prior&&(so_tree(root,TRASH,16)||drop_backup(root)))return SO_IO;
    }else{
        /* Persist the verdict and the player's notice before either rename.
         * If power fails in the gap, recover() promotes the prior directory. */
        if(denied(root,r.files.version,mode)<0||
           so_atomic(root,FEEDBACK,prior?"R":"F",1)||fsync(root))return SO_IO;
        if(prior){
            if(so_tree(root,TRASH,16)||renameat(root,"client",root,TRASH)||fsync(root)||
               renameat(root,BACKUP,root,"client")||fsync(root))return SO_IO;
            return so_tree(root,TRASH,16);
        }
    }
    return so_remove(d,RESULT)||fsync(d)?SO_IO:0;
}
static int verify_dir(int root,int d,SoClient *out,unsigned mode,atomic_int *flag)
{
    Receipt r;int rc=receipt(root,d,&r);if(rc)return rc;
    int bad=denied(root,r.files.version,0);if(bad<0)return bad;
    if(mode&&(!(r.modes&mode)||(bad&mode)))return SO_UNSUPPORTED;
    for(int i=0;i<2;i++){
        if(mode&&mode!=(1u<<i))continue;
        char hash[65];rc=so_hash_cancel(d,host_name[i],hash,flag);
        if(rc==SO_CANCEL)return rc;
        if(rc||strcmp(hash,host_sha[i]))return SO_VERIFY;
        ShcSlots t;
        if((r.modes&(1u<<i))&&(exact(d,tables[i],&t,sizeof(t))||
           !ShcTableValid(&t,i?r.files.dll32:r.files.dll64,r.files.service,i)))return SO_VERIFY;
    }
    for(unsigned i=0;i<4;i++){
        struct stat st;if(!fstatat(d,omit[i],&st,AT_SYMLINK_NOFOLLOW)||errno!=ENOENT)return SO_VERIFY;
    }
    SoClient actual={0};
    rc=inventory(d,-1,0,&actual,mode,flag,r.seal);if(rc)return rc;
    if((mode!=SO_CEG&&strcmp(r.files.dll64,actual.dll64))||
       (mode!=SO_ONLINE&&(strcmp(r.files.dll32,actual.dll32)||strcmp(r.files.service,actual.service))))return SO_VERIFY;
    strcpy(actual.version,r.files.version);*out=actual;return 0;
}
/* STAGE is fully verified and synced before either rename. A crash in the
 * gap restores the old directory even on a tile launch without a network. */
static int recover(int root)
{
    int current=owned(root,"client"),old=owned(root,BACKUP);
    if(current<0||old<0)return SO_CONFLICT;
    /* If replacing an unconfirmed candidate (including an explicitly
     * accepted rescue), recover the interrupted candidate before the prior. */
    if(!current&&owned(root,DISPLACED)>0){
        if(renameat(root,DISPLACED,root,"client")||fsync(root))return SO_IO;
        current=1;
    }
    if(!current&&old){
        if(renameat(root,BACKUP,root,"client")||fsync(root))return SO_IO;
        current=1;old=0;
    }
    if(current){
        int d=so_dir(root,"client",0);if(d<0)return SO_IO;
        int rc=finish_trial(root,d,old);close(d);
        if(rc)return rc;
    }
    return current;
}
int so_client_recover(const char *parent)
{
    int root=so_root(parent);if(root<0)return SO_IO;
    int rc=recover(root);close(root);return rc<0?rc:0;
}
int so_client_verify(const char *parent,SoClient *out,unsigned mode,atomic_int *flag)
{
    if(!out||mode>SO_CEG)return SO_FORMAT;
    *out=(SoClient){0};
    int root=so_root(parent);if(root<0)return SO_IO;
    int rc=recover(root);
    if(rc>0){
        int d=so_dir(root,"client",0);
        rc=d<0?SO_IO:verify_dir(root,d,out,mode,flag);
        if(d>=0)close(d);
    }else if(!rc)rc=SO_IO;
    close(root);return rc;
}
int so_client_check(const char *parent,SoClient *out){return so_client_verify(parent,out,SO_OFF,NULL);}

/* No Steam identity here. A skip is version-specific. An unsuccessful ABI
 * review expires with either version, independently for each host. */
#define POLICY ".client-policy"
typedef struct {
    char app[32],skip[24],rejected[24];
    unsigned char off,unsupported;
    int64_t checked;
} Policy;
static int policy_load(int root,Policy *p)
{
    struct stat st;
    if(fstatat(root,POLICY,&st,AT_SYMLINK_NOFOLLOW))return errno==ENOENT?0:SO_IO;
    if(exact(root,POLICY,p,sizeof(*p))||p->app[31]||p->skip[23]||p->rejected[23]||p->off>1||p->unsupported>3)return SO_VERIFY;
    if(strcmp(p->app,PS5PCGL_VERSION)){p->rejected[0]=0;p->unsupported=0;p->checked=0;}
    return 0;
}
static int policy_save(int root,Policy *p)
{
    snprintf(p->app,sizeof(p->app),"%s",PS5PCGL_VERSION);
    return so_atomic(root,POLICY,p,sizeof(*p))||fsync(root)?SO_IO:0;
}
static int rejected(int root,const SoPackage *pkg,unsigned modes,int first)
{
    Policy p={0};int rc=policy_load(root,&p);if(rc)return rc;
    if(strcmp(p.rejected,pkg->version)){strcpy(p.rejected,pkg->version);p.unsupported=0;}
    p.unsupported|=modes;
    if(policy_save(root,&p))return SO_IO;
    return first&&strcmp(pkg->version,fallback.version)?SO_FALLBACK:SO_UNSUPPORTED;
}
static int installed(int root,SoOffer *o)
{
    int d=so_dir(root,"client",0);
    if(d<0&&errno==ENOENT)d=so_dir(root,BACKUP,0);
    if(d<0)return errno==ENOENT?0:SO_IO;
    SoClient c;Receipt r;
    int rc=marker(d,&c);
    if(!rc){
        strcpy(o->installed,c.version);
        o->modes=receipt(root,d,&r)?3:r.modes;
    }
    close(d);return rc;
}
int so_client_query(const char *parent,int action,SoOffer *out,atomic_int *flag)
{
    if(!out||action<0||action>SO_SKIP)return SO_FORMAT;
    int root=so_root(parent);if(root<0)return SO_IO;
    Policy p={0};SoOffer o={0};int rc=policy_load(root,&p);
    if(rc)goto done;
    if(action==SO_TOGGLE||action==SO_SKIP){
        if(action==SO_SKIP){
            if(!out->available||out->fallback||!version(out->package.version)){rc=SO_CONFLICT;goto done;}
            strcpy(p.skip,out->package.version);
        }else p.off=!p.off;
        if((rc=policy_save(root,&p)))goto done;
    }
    o.off=p.off;
    if((rc=installed(root,&o)))goto done;
    int bad=denied(root,o.installed,0),blocked=denied(root,fallback.version,0);
    if(bad<0||blocked<0){rc=SO_IO;goto done;}
    int can_fallback=bad&&strcmp(o.installed,fallback.version)&&!(bad&blocked);
    if(action==SO_QUERY_LOCAL){
        struct stat st;char event;
        if(!fstatat(root,FEEDBACK,&st,AT_SYMLINK_NOFOLLOW)){
            if(exact(root,FEEDBACK,&event,1)){rc=SO_IO;goto done;}
            o.restored=event=='R';o.incompatible=event=='F';
            if(o.incompatible&&can_fallback){
                o.package=fallback;o.fallback=o.available=1;o.required=(unsigned)bad;
            }
            if(so_remove(root,FEEDBACK)||fsync(root))rc=SO_IO;
        }
        goto done;
    }
    if(can_fallback&&action==SO_QUERY_FALLBACK){
        o.package=fallback;o.fallback=o.available=1;o.required=(unsigned)bad;
        goto done;
    }
    if(action==SO_QUERY_FALLBACK){
        if(!*o.installed&&p.unsupported&&!(p.unsupported&blocked)&&strcmp(p.rejected,fallback.version)){
            o.package=fallback;o.fallback=o.available=1;o.required=p.unsupported;
        }
        goto done;
    }
    if(action!=SO_QUERY_START&&action!=SO_QUERY_MANUAL)goto done;
    int64_t now=time(NULL);
    if(action==SO_QUERY_START&&(p.off||!*o.installed||(p.checked>0&&now>=p.checked&&now-p.checked<60)))goto done;
    p.checked=now;if((rc=policy_save(root,&p)))goto done;
    if((rc=latest(&o.package,flag)))goto done;
    uint64_t before=0,next=0;
    so_number(o.installed,&before);so_number(o.package.version,&next);
    if(next<=before){
        if(action==SO_QUERY_MANUAL&&can_fallback){
            o.package=fallback;o.fallback=o.available=1;o.required=(unsigned)bad;
        }else if(action==SO_QUERY_MANUAL&&bad)rc=SO_UNSUPPORTED;
        goto done;
    }
    o.required=o.modes?o.modes:SO_ONLINE;
    int refused=denied(root,o.package.version,0);
    if(refused<0){rc=refused;goto done;}
    if(refused&o.required){if(action==SO_QUERY_MANUAL)rc=SO_UNSUPPORTED;goto done;}
    if(!strcmp(p.rejected,o.package.version)&&(p.unsupported&o.required)){
        if(action==SO_QUERY_MANUAL){
            if(!before&&!(blocked&o.required)&&strcmp(p.rejected,fallback.version)){o.package=fallback;o.available=o.fallback=1;}
            else rc=SO_UNSUPPORTED;
        }
    }else if(action==SO_QUERY_MANUAL||strcmp(p.skip,o.package.version))o.available=1;
done:
    /* The manifest is all we have before consent. Identify reviewed
     * packages by the archive digest, never by a version label alone. */
    o.untested=o.available&&(strcmp(o.package.version,fallback.version)||strcmp(o.package.sha,fallback.sha))&&
        (strcmp(o.package.version,"1797911173")||strcmp(o.package.sha,"ae4f05b1baf411d7f560621f664fcdf23946a7b5e984e316bf93b449bbde6f7c"));
    close(root);*out=o;return rc;
}
int so_client_apply(const char *parent,const char *hosts,const SoOffer *offer,atomic_int *flag,SoProgress progress,void *ctx,
                    void (*commit)(void),SoClient *out)
{
    if(!out||!flag||!parent||!hosts||strlen(parent)>420)return SO_FORMAT;
    *out=(SoClient){0};
    int root=so_root(parent);if(root<0)return SO_IO;
    int rc=SO_IO,fd=-1,stage=-1,src=-1,partial=0;
    if(!offer||!offer->available){close(root);return SO_CONFLICT;}
    const SoPackage p=offer->package;
    if(p.file[127]||p.sha[64]||p.version[23]||offer->installed[23]||!version(p.version)||!p.size||p.size>LIMIT||
       !lower_hex(p.sha,64)||strncmp(p.file,"bins_win64.zip.",15)||!lower_hex(p.file+15,40)){
        close(root);return SO_FORMAT;
    }
    char part[160];snprintf(part,sizeof(part),".%s.part",p.file);
    Receipt r={0};SoOffer before={0};
    uint64_t have=0;
    char zip[SO_PATH],dest[SO_PATH],path[160],digest[65];
    int current=recover(root);
    if(current<0){close(root);return current;}
    if(installed(root,&before)||strcmp(before.installed,offer->installed)){close(root);return SO_CONFLICT;}
    uint64_t previous=0,next=0;
    so_number(before.installed,&previous);so_number(p.version,&next);
    int bad=denied(root,before.installed,0),refused=denied(root,p.version,0);
    if(bad<0||refused<0){close(root);return SO_IO;}
    int rescue=offer->fallback&&bad&&(bad&offer->required)&&!strcmp(p.version,fallback.version)&&
        !strcmp(p.sha,fallback.sha)&&!strcmp(p.file,fallback.file)&&p.size==fallback.size;
    if((next<=previous&&!rescue)||next==previous||(refused&(offer->required|before.modes))){
        close(root);return SO_CONFLICT;
    }
    if(so_tree(root,TRASH,16)||so_tree(root,STAGE,16)||so_remove(root,WORK_ZIP)||
       so_tree(root,DISPLACED,16))goto done;
    /* A second update before a successful launch must keep the original
     * working client. Never turn a runtime-rejected install into a backup. */
    int discard=current&&(bad||owned(root,BACKUP)>0);
    const char *aside=discard?DISPLACED:BACKUP;
    if(so_stop(flag)){rc=SO_CANCEL;goto done;}
    static const char prefix[]=".bins_win64.zip.";
    char keep[1][41];memcpy(keep[0],p.file+15,40);keep[0][40]=0;
    if((rc=so_prune_parts(root,prefix,keep,1,flag)))goto done;
    rc=SO_IO;
    *out=(SoClient){0};
    fd=so_partial(root,part,p.size,&have);
    /* Free space already excludes both the installed client and any
     * retained prior. Credit neither for deletion. Reserve the entire new
     * tree plus metadata and hosts alongside the remaining archive. */
    if(fd<0||release_fetch_space(parent,p.size-have+LIMIT+(2u<<20)))goto done;
    if(progress&&have)progress(ctx,have,p.size);
    partial=1;
    snprintf(path,sizeof(path),"/%s",p.file);
    rc=so_range(CLIENT_CDN,path,p.size,fd,flag,progress,ctx);
    if(rc==STEAM_IO_NOT_FOUND)rc=SO_PACKAGE_GONE;
    if(rc)goto done;
    if(fsync(fd)){rc=SO_IO;goto done;}
    if((rc=so_hash_cancel(root,part,digest,flag)))goto done;
    if(strcmp(digest,p.sha)){rc=SO_VERIFY;goto done;}
    /* Never leave a normalized or half-normalized ZIP under the resumable name. */
    if(renameat(root,part,root,WORK_ZIP)){rc=SO_IO;goto done;}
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
    if((rc=inventory(stage,fd,p.size,&r.files,SO_OFF,flag,r.seal)))goto done;
    strcpy(r.files.version,p.version);
    rc=seal_files(root,stage,&r,offer->required|before.modes,flag);
    if(rc==SO_UNSUPPORTED)rc=rejected(root,&p,3u&~r.modes,!current);
    if(rc)goto done;
    unsigned left=4096;
    if((rc=verify_dir(root,stage,out,SO_OFF,flag))||(rc=sync_dirs(stage,16,&left,flag)))goto done;
    rc=SO_IO;
    if(fsync(root))goto done;
    if(commit)commit();
    if(so_stop(flag)){rc=SO_CANCEL;goto done;}
    if(current&&renameat(root,"client",root,aside))goto done;
    if((current&&fsync(root))||renameat(root,STAGE,root,"client")){
        if(current&&!renameat(root,aside,root,"client"))(void)fsync(root);
        goto done;
    }
    if(fsync(root))goto done;
    rc=discard?so_tree(root,DISPLACED,16):0;
done:
    if(src>=0)close(src);
    if(stage>=0)close(stage);
    if(fd>=0)close(fd);
    if(partial&&rc!=SO_NET&&rc!=SO_CANCEL&&so_remove(root,part))rc=SO_IO;
    if(rc!=SO_CONFLICT&&(so_remove(root,WORK_ZIP)||so_tree(root,STAGE,16)))rc=SO_IO;
    close(root);
    if(rc){*out=(SoClient){0};if(so_stop(flag))rc=SO_CANCEL;}
    return rc;
}

/* Before the first table-aware release, the trusted inventory of this one
 * installation was compiled in. Upgrade only our two helpers, locally and
 * restartably, after authenticating the Valve files with that original root. */
static int migrate(int root,int d,const char *hosts,atomic_int *flag)
{
    SoClient c;Receipt r={0};struct stat st;
    if(marker(d,&c)||strcmp(c.version,SHC_BUILD)||!fstatat(root,".receipt-" SHC_BUILD,&st,AT_SYMLINK_NOFOLLOW)||errno!=ENOENT)
        return SO_VERIFY;
    strcpy(r.seal,FILES_SHA);
    int rc=inventory(d,-1,0,&r.files,SO_OFF,flag,r.seal);if(rc)return rc;
    strcpy(r.files.version,c.version);
    if(memcmp(&r.files,&c,sizeof(c)))return SO_VERIFY;
    int src=so_root(hosts);if(src<0)return SO_IO;
    for(unsigned i=0;i<2;i++){
        if((rc=copy_host(src,d,i)))break;
    }
    close(src);return rc?rc:seal_files(root,d,&r,3,flag);
}
/* A launcher upgrade may change its own helpers without changing the
 * Valve client. Replace only the previous packaged binaries, atomically. */
static int refresh_hosts(int d,const char *hosts,atomic_int *flag)
{
    static const char *const previous[]={
        "fa6f7cb7953e6f635f9e5be51345a457d93a2b38e8a3ca982333021c80adf813",
        "dbd11dfd3cf941de475a369736c16d32dade3903fd071126ddb03a5e7506eddb"
    };
    for(unsigned i=0;i<2;++i){
        /* The first table format had byte indices and only two known ABIs.
         * Reconstruct those records locally before installing a newer host. */
        struct stat st;
        if(!fstatat(d,tables[i],&st,AT_SYMLINK_NOFOLLOW)&&st.st_size==130+kSlotCount){
            ShcSlots t;int err=so_resolve(d,i,&t,flag);
            if(err)return err;
            if(!ShcAbi(t.client,t.service,i)||so_atomic(d,tables[i],&t,sizeof(t))||fsync(d))return SO_VERIFY;
        }
        char hash[65];int rc=so_hash_cancel(d,host_name[i],hash,flag);
        if(rc)return rc;
        if(strcmp(hash,previous[i]))continue;
        int src=so_root(hosts);if(src<0)return SO_IO;
        rc=copy_host(src,d,i);close(src);if(rc)return rc;
    }
    return 0;
}
int so_client_ensure(const char *parent,const char *hosts,unsigned mode,atomic_int *flag,SoProgress progress,void *ctx,SoClient *out)
{
    int local=mode&SO_LOCAL_ONLY;mode&=~SO_LOCAL_ONLY;
    if(!out||!flag||!hosts||!parent||mode<SO_ONLINE||mode>SO_CEG)return SO_FORMAT;
    *out=(SoClient){0};
    if(so_stop(flag))return SO_CANCEL;
    int root=so_root(parent);if(root<0)return SO_IO;
    int current=recover(root),rc=SO_IO;
    if(current<0){close(root);return current;}
    if(current){
        int d=so_dir(root,"client",0);
        if(d>=0){
            Receipt r;
            rc=receipt(root,d,&r);
            if(rc)rc=migrate(root,d,hosts,flag);
            if(!rc)rc=refresh_hosts(d,hosts,flag);
            if(!rc)rc=verify_dir(root,d,out,SO_OFF,flag);
            if(!rc&&(denied(root,out->version,0)&mode))rc=SO_UNSUPPORTED;
            if(!rc&&(receipt(root,d,&r)||!(r.modes&mode)))rc=SO_UNSUPPORTED;
            close(d);
        }
        if(!rc&&(so_tree(root,TRASH,16)||so_tree(root,DISPLACED,16)||so_tree(root,STAGE,16)||so_remove(root,WORK_ZIP)))rc=SO_IO;
        close(root);return rc;
    }
    if(local){close(root);return SO_IO;}
    Policy policy={0};rc=policy_load(root,&policy);if(rc){close(root);return rc;}
    SoOffer o={.required=mode,.available=1};
    rc=latest(&o.package,flag);
    int bad=rc?0:denied(root,o.package.version,0);close(root);
    if(rc)return rc;
    if(bad<0)return bad;
    if(bad&mode)return SO_UNSUPPORTED;
    if(!strcmp(o.package.version,policy.rejected)&&(policy.unsupported&mode))return SO_UNSUPPORTED;
    return so_client_apply(parent,hosts,&o,flag,progress,ctx,NULL,out);
}
int so_client_install(const char *parent,const char *hosts,atomic_int *flag,SoProgress progress,void *ctx,SoClient *out)
{
    return so_client_ensure(parent,hosts,SO_ONLINE,flag,progress,ctx,out);
}
