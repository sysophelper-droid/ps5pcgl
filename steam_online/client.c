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
    "59f91691154a893d8fef8b9c7e52724f5ffaa4ea9a372d8ed6142ba293db3ce7",
    "78405d1c84291d3515cbea537776c8ce8466baf3d70bd085b024b187f8204389"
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
    int f=so_file(d,MARK);
    /* A lost marker must not strand an otherwise identifiable install. */
    if(f<0&&(!strcmp(name,"client")||!strcmp(name,DISPLACED))){
        int list=so_file(d,FILES);
        if(list>=0){close(list);f=so_file(d,".slots64");if(f<0)f=so_file(d,".slots32");}
    }
    close(d);
    if(f<0)return -1;
    close(f);return 1;
}
static int drop_backup(int root)
{
    if(renameat(root,BACKUP,root,TRASH)||fsync(root))return SO_IO;
    return so_tree(root,TRASH,16);
}
/* Keep the inventory and the hash of each complete slot record outside
 * the Wine-writable client. The prefix through modes is the old receipt. */
typedef struct {
    SoClient files;
    char seal[65];
    unsigned char modes;
    char table[2][65],scope[65];
    SoPackage package;
} Receipt;
static void build_scope(char out[65])
{
    unsigned char raw[32];RuntimeSha256 h;runtime_sha256_init(&h);
    runtime_sha256_update(&h,PS5PCGL_VERSION,sizeof(PS5PCGL_VERSION));
    for(unsigned i=0;i<2;i++)runtime_sha256_update(&h,host_sha[i],64);
    runtime_sha256_final(&h,raw);runtime_sha256_hex(raw,out);
}
static void slot_hash(const ShcSlots *t,char hex[65])
{
    unsigned char raw[32];runtime_sha256(t,sizeof(*t),raw);runtime_sha256_hex(raw,hex);
}
static const char *const tables[]={".slots64",".slots32"};
static int marker(int d,SoClient *c)
{
    return exact(d,MARK,c,sizeof(*c))||!memchr(c->version,0,sizeof(c->version))||
        !version(c->version)||c->dll64[64]||c->dll32[64]||c->service[64]?SO_VERIFY:0;
}
static int legacy(int root,int d,SoClient *c)
{
    struct stat st;
    return !marker(d,c)&&!strcmp(c->version,SHC_BUILD)&&
        fstatat(root,".receipt-" SHC_BUILD,&st,AT_SYMLINK_NOFOLLOW)&&errno==ENOENT;
}
static int receipt(int root,int d,Receipt *r)
{
    SoClient c;char name[64];
    if(marker(d,&c))return SO_VERIFY;
    snprintf(name,sizeof(name),".receipt-%s",c.version);
    *r=(Receipt){0};
    if(exact(root,name,r,sizeof(*r))){
        *r=(Receipt){0};
        if(exact(root,name,r,offsetof(Receipt,table)))return SO_VERIFY;
    }
    if(memcmp(&r->files,&c,sizeof(c))||!r->modes||r->modes>3||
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
static int seal_files(int d,Receipt *r,unsigned need,atomic_int *flag)
{
    r->modes=0;build_scope(r->scope);
    for(int i=0;i<2;i++){
        ShcSlots t;int rc=so_resolve(d,i,&t,flag);
        if(rc==SO_UNSUPPORTED)continue;
        if(rc)return rc;
        if(!ShcTableValid(&t,i?r->files.dll32:r->files.dll64,r->files.service,i))return SO_VERIFY;
        if(so_atomic(d,tables[i],&t,sizeof(t)))return SO_IO;
        slot_hash(&t,r->table[i]);r->modes|=1u<<i;
    }
    if(!r->modes||(r->modes&need)!=need)return SO_UNSUPPORTED;
    return so_atomic(d,MARK,&r->files,sizeof(r->files))||fsync(d)?SO_IO:0;
}
static int save_receipt(int root,const Receipt *r)
{
    char name[64];snprintf(name,sizeof(name),".receipt-%s",r->files.version);
    return so_atomic(root,name,r,sizeof(*r))||fsync(root)?SO_IO:0;
}
/* Only a detached staging generation may replace a receipt left by a
 * cancelled installation. In-place resolver upgrades use save_receipt
 * only after authenticating the unchanged inventory and DLLs. */
static int publish(int root,const Receipt *r)
{
    const char *dirs[]={"client",BACKUP};
    for(unsigned i=0;i<2;i++){
        int d=so_dir(root,dirs[i],0);
        if(d<0){if(errno!=ENOENT)return SO_IO;continue;}
        SoClient c;Receipt existing;
        int rc=marker(d,&c);
        if(!rc&&!strcmp(c.version,r->files.version)){
            rc=receipt(root,d,&existing)||memcmp(&existing,r,sizeof(existing))?SO_CONFLICT:0;
            close(d);return rc;
        }
        close(d);if(rc)return rc;
    }
    return save_receipt(root,r);
}
#define RESULT ".client-result"
#define FEEDBACK ".client-feedback"
#define TRIAL ".client-trial"
typedef struct {char scope[65];unsigned char modes;} Verdict;
static int scoped_modes(int root,const char *prefix,const char *v,unsigned add)
{
    if(!*v)return 0;
    char name[64],scope[65];snprintf(name,sizeof(name),"%s%s",prefix,v);
    build_scope(scope);Verdict rec={0};
    if(exact(root,name,&rec,sizeof(rec))||memcmp(rec.scope,scope,sizeof(scope))||rec.modes>3){
        memcpy(rec.scope,scope,sizeof(scope));rec.modes=0;
    }
    if(add&&(add&rec.modes)!=add){
        rec.modes|=add;
        if(so_atomic(root,name,&rec,sizeof(rec))||fsync(root))return SO_IO;
    }
    return rec.modes;
}
static int denied(int root,const char *v,unsigned add){return scoped_modes(root,".incompatible-",v,add);}
/* A failed start only suppresses prompting. Manual attempts remain possible. */
static int failed_start(int root,const char *v,unsigned add){return scoped_modes(root,".failed-start-",v,add);}
/* A pending action is a write-ahead record. Persist it before consuming
 * RESULT, so replay after a cut can never count a single launch twice. */
typedef struct {
    char scope[65];
    unsigned char confirmed,successes,early[2],failed,action,mode,retry[2];
} Trial;
enum { CONSUME=1, RETIRE, ROLLBACK, REJECT };
static void trial_load(int d,Trial *t)
{
    char scope[65];build_scope(scope);
    *t=(Trial){0};
    if((exact(d,TRIAL,t,sizeof(*t))&&exact(d,TRIAL,t,offsetof(Trial,retry)))||
       memcmp(t->scope,scope,sizeof(scope))||
       t->action>REJECT||t->failed>3||t->mode>SO_CEG){
        *t=(Trial){0};memcpy(t->scope,scope,sizeof(scope));
    }
}
static int trial_save(int d,Trial *t)
{
    return so_atomic(d,TRIAL,t,sizeof(*t))||fsync(d)?SO_IO:0;
}
static int unavailable(int root)
{
    int d=so_dir(root,"client",0);if(d<0)return 0;
    Trial t;trial_load(d,&t);close(d);return t.failed;
}
static int discard_result(int d)
{
    struct stat st;
    if(!fstatat(d,RESULT,&st,AT_SYMLINK_NOFOLLOW)&&S_ISDIR(st.st_mode))
        return so_tree(d,RESULT,16)||fsync(d)?SO_IO:0;
    return so_remove(d,RESULT)||fsync(d)?SO_IO:0;
}
static int finish_trial(int root,int d,int prior)
{
    struct stat st;char record[65];Receipt r;Trial t;
    trial_load(d,&t);
    if(!t.action){
        if(fstatat(d,RESULT,&st,AT_SYMLINK_NOFOLLOW))return errno==ENOENT?0:SO_IO;
        if(exact(d,RESULT,record,sizeof(record))||receipt(root,d,&r)||
           memcmp(r.scope,t.scope,sizeof(t.scope)))return discard_result(d);
        static const char codes[]={SHC_BEGIN,SHC_PASSED,SHC_RETRY,SHC_MISMATCH,SHC_LOAD_FAILED,SHC_READY};
        int kind=0,i=0;
        for(unsigned j=0;j<sizeof(codes);j++)if(record[0]==codes[j]||record[0]==codes[j]+1){
            kind=codes[j];i=record[0]-kind;break;
        }
        unsigned mode=1u<<i;
        const char *hash=i?r.files.dll32:r.files.dll64;
        if(!kind||!(r.modes&mode)||memcmp(record+1,hash,64))return discard_result(d);
        t.action=CONSUME;t.mode=(unsigned char)mode;
        if(kind!=SHC_RETRY)t.retry[i]=0;
        if(kind==SHC_RETRY){
            if(t.retry[i]<3)++t.retry[i];
            if(t.retry[i]>=3)t.action=ROLLBACK;
        }else if(kind==SHC_BEGIN){
            if(t.early[i]<2)++t.early[i];
            if(t.early[i]>=2)t.action=ROLLBACK;
        }else{
            t.early[i]=0;
            if(kind==SHC_READY){
                t.failed&=~mode;t.confirmed|=mode;
                if(t.successes<3)++t.successes;
                if(prior){
                    Receipt old;int prev=so_dir(root,BACKUP,0);if(prev<0)return SO_IO;
                    unsigned required=receipt(root,prev,&old)?3:old.modes;
                    close(prev);
                    if((t.confirmed&required)==required||t.successes==3)t.action=RETIRE;
                }
            }else if(kind==SHC_LOAD_FAILED)t.action=ROLLBACK;
            else if(kind==SHC_MISMATCH){
                int reviewed=i?(ShcSameHash(hash,SHC_CLIENT32)||ShcSameHash(hash,SHC_NEXT32)):ShcAbi(hash,NULL,0);
                t.action=reviewed?(prior?ROLLBACK:CONSUME):REJECT;
            }
        }
        if(t.action==ROLLBACK||t.action==REJECT)t.failed|=mode;
        if(trial_save(d,&t))return SO_IO;
    }
    if(discard_result(d))return SO_IO;
    if(t.action==RETIRE&&prior){
        if(so_tree(root,TRASH,16)||drop_backup(root))return SO_IO;
    }else if(t.action==ROLLBACK||t.action==REJECT){
        SoClient c;
        if(marker(d,&c))return SO_VERIFY;
        if(t.action==REJECT&&denied(root,c.version,t.mode)<0)return SO_IO;
        if(t.action==ROLLBACK&&failed_start(root,c.version,t.mode)<0)return SO_IO;
        const char *message=prior?"R":t.action==REJECT?"F":"L";
        if(so_atomic(root,FEEDBACK,message,1)||fsync(root))return SO_IO;
        if(prior){
            if(so_tree(root,TRASH,16)||renameat(root,"client",root,TRASH)||fsync(root)||
               renameat(root,BACKUP,root,"client")||fsync(root))return SO_IO;
            return so_tree(root,TRASH,16);
        }
    }
    t.action=0;return trial_save(d,&t);
}
static int verify_files(int root,int d,SoClient *out,unsigned mode,atomic_int *flag,const Receipt *stage,int allow_refresh)
{
    Receipt r;int rc;
    if(stage)r=*stage;
    else if((rc=receipt(root,d,&r))){
        SoClient c;
        if(!allow_refresh||!legacy(root,d,&c))return rc;
        r=(Receipt){.files=c,.seal=FILES_SHA,.modes=3};
    }
    char scope[65];build_scope(scope);
    int old_receipt=allow_refresh&&memcmp(scope,r.scope,sizeof(scope));
    int bad=denied(root,r.files.version,0);if(bad<0)return bad;
    if(mode&&(!(r.modes&mode)||(bad&mode)))return SO_UNSUPPORTED;
    for(int i=0;i<2;i++){
        if(mode&&mode!=(1u<<i))continue;
        char hash[65];rc=so_hash_cancel(d,host_name[i],hash,flag);
        if(rc==SO_CANCEL)return rc;
        /* A package repair cannot fix an outdated bundled helper. The
         * launch path refreshes it locally and still verifies every byte. */
        if(rc||(!allow_refresh&&strcmp(hash,host_sha[i])))return SO_VERIFY;
        if(old_receipt)continue;
        ShcSlots t;
        if(r.modes&(1u<<i)){
            if(exact(d,tables[i],&t,sizeof(t))||
               !ShcTableValid(&t,i?r.files.dll32:r.files.dll64,r.files.service,i))return SO_VERIFY;
            slot_hash(&t,hash);
            if(memcmp(hash,r.table[i],sizeof(hash)))return SO_VERIFY;
        }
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
static int verify_dir(int root,int d,SoClient *out,unsigned mode,atomic_int *flag)
{
    return verify_files(root,d,out,mode,flag,NULL,0);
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
    char scope[65];build_scope(scope);
    if(strncmp(p->app,scope,sizeof(p->app)-1)){p->rejected[0]=0;p->unsupported=0;p->checked=0;}
    return 0;
}
static int policy_save(int root,Policy *p)
{
    char scope[65];build_scope(scope);
    memcpy(p->app,scope,sizeof(p->app)-1);p->app[sizeof(p->app)-1]=0;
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
    }else if(owned(root,"client")==1){
        /* No version can be trusted. Only an explicit repair may replace it. */
        o->repair=1;rc=0;
    }
    close(d);return rc;
}
static int damage(int root,SoOffer *o,atomic_int *flag)
{
    if(!*o->installed)return o->repair;
    int d=so_dir(root,"client",0);if(d<0)return SO_IO;
    SoClient c;Receipt r;
    int rc=verify_files(root,d,&c,SO_OFF,flag,NULL,1);
    if(rc==SO_VERIFY||rc==SO_IO){
        o->repair=1;rc=1;
        if(!receipt(root,d,&r)&&r.package.size&&
           !memcmp(r.package.version,o->installed,sizeof(o->installed))&&
           !r.package.file[127]&&!r.package.sha[64]&&lower_hex(r.package.sha,64)&&
           !strncmp(r.package.file,"bins_win64.zip.",15)&&lower_hex(r.package.file+15,40))
            o->package=r.package;
    }
    close(d);return rc;
}
/* A missing archive is identified by its version and exact CDN filename.
 * A replacement in the same version is still eligible. */
static int gone(int root,const SoPackage *p,int record)
{
    char name[64],file[128];
    snprintf(name,sizeof(name),".gone-%s",p->version);
    if(record)return so_atomic(root,name,p->file,sizeof(p->file))||fsync(root)?SO_IO:0;
    return !exact(root,name,file,sizeof(file))&&!strncmp(file,p->file,sizeof(file));
}
int so_client_query(const char *parent,int action,SoOffer *out,atomic_int *flag)
{
    if(!out||action<0||action>SO_SKIP)return SO_FORMAT;
    int root=so_root(parent);if(root<0)return SO_IO;
    Policy p={0};SoOffer o={0};int rc=policy_load(root,&p);
    if(rc)goto done;
    if(action==SO_TOGGLE||action==SO_SKIP){
        if(action==SO_SKIP){
            if(!out->available||out->fallback||out->repair||!version(out->package.version)){rc=SO_CONFLICT;goto done;}
            strcpy(p.skip,out->package.version);
        }else p.off=!p.off;
        if((rc=policy_save(root,&p)))goto done;
    }
    o.off=p.off;
    if((rc=installed(root,&o)))goto done;
    int bad=denied(root,o.installed,0),blocked=denied(root,fallback.version,0);
    if(bad<0||blocked<0){rc=SO_IO;goto done;}
    unsigned missing=*o.installed?3u&~o.modes:0;
    unsigned fault=(unsigned)bad|missing|(unsigned)unavailable(root);
    int can_fallback=fault&&strcmp(o.installed,fallback.version)&&!(fault&blocked);
    if((action==SO_QUERY_MANUAL||action==SO_QUERY_FALLBACK)&&!bad){
        int check=damage(root,&o,flag);
        if(check<0){rc=check;goto done;}
        if(check&&o.package.size&&!gone(root,&o.package,0)){
            o.required=o.modes?o.modes:SO_ONLINE;o.available=1;goto done;
        }
    }
    if(action==SO_QUERY_LOCAL){
        struct stat st;char event;
        if(!fstatat(root,FEEDBACK,&st,AT_SYMLINK_NOFOLLOW)){
            if(exact(root,FEEDBACK,&event,1)){rc=SO_IO;goto done;}
            o.restored=event=='R';o.incompatible=event=='F';o.load_failed=event=='L';
            if((o.incompatible||o.load_failed)&&can_fallback){
                o.package=fallback;o.fallback=o.available=1;o.required=fault;
            }
            if(so_remove(root,FEEDBACK)||fsync(root))rc=SO_IO;
        }
        goto done;
    }
    if(can_fallback&&action==SO_QUERY_FALLBACK&&!o.repair){
        o.package=fallback;o.fallback=o.available=1;o.required=fault;
        goto done;
    }
    if(action==SO_QUERY_FALLBACK&&!o.repair){
        if(!*o.installed&&p.unsupported&&!(p.unsupported&blocked)&&strcmp(p.rejected,fallback.version)){
            o.package=fallback;o.fallback=o.available=1;o.required=p.unsupported;
        }
        goto done;
    }
    if(action!=SO_QUERY_START&&action!=SO_QUERY_MANUAL&&action!=SO_QUERY_FALLBACK)goto done;
    int64_t now=time(NULL);
    if(action==SO_QUERY_START&&(p.off||!*o.installed||(p.checked>0&&now>=p.checked&&now-p.checked<60)))goto done;
    p.checked=now;if((rc=policy_save(root,&p)))goto done;
    if((rc=latest(&o.package,flag)))goto done;
    uint64_t before=0,next=0;
    so_number(o.installed,&before);so_number(o.package.version,&next);
    if(o.repair&&(next<before||gone(root,&o.package,0))){rc=SO_PACKAGE_GONE;goto done;}
    if(next<=before&&!o.repair){
        if(action==SO_QUERY_MANUAL&&can_fallback){
            o.package=fallback;o.fallback=o.available=1;o.required=fault;
        }else if(action==SO_QUERY_MANUAL&&(bad||missing))rc=SO_UNSUPPORTED;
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
    }else if(o.repair||action==SO_QUERY_MANUAL||strcmp(p.skip,o.package.version))o.available=1;
done:
    if(o.available&&failed_start(root,o.package.version,0)>0){
        if(action==SO_QUERY_START)o.available=0;
        else o.failed_before=1;
    }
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
    /* The system worker takes the game lock only for recovery/snapshot
     * and publication. Neither progress nor commit takes its mutex inside
     * these sections. A launch calls this function with its lock held. */
    int (*exclusive)(int)=offer->exclusive;
    if(exclusive&&exclusive(1)){close(root);return SO_CONFLICT;}
    struct stat identity={0};
    int current=recover(root);
    if(current>=0&&(installed(root,&before)||(current&&fstatat(root,"client",&identity,AT_SYMLINK_NOFOLLOW))))current=SO_IO;
    if(exclusive)exclusive(0);
    if(current<0){close(root);return current;}
    if(strcmp(before.installed,offer->installed)){close(root);return SO_CONFLICT;}
    uint64_t previous=0,next=0;
    so_number(before.installed,&previous);so_number(p.version,&next);
    int bad=denied(root,before.installed,0),refused=denied(root,p.version,0);
    if(bad<0||refused<0){close(root);return SO_IO;}
    unsigned missing=current?3u&~before.modes:0;
    unsigned failed=(unsigned)bad|(unsigned)unavailable(root);
    int rescue=offer->fallback&&((failed|missing)&offer->required)&&!strcmp(p.version,fallback.version)&&
        !strcmp(p.sha,fallback.sha)&&!strcmp(p.file,fallback.file)&&p.size==fallback.size;
    int repair=0;
    if(current&&(offer->repair||next==previous||before.repair)){
        repair=damage(root,&before,flag);
        if(repair<0){close(root);return repair;}
    }
    if((next<previous&&!rescue)||(next==previous&&!repair)||(!previous&&current&&!offer->repair)||
       (offer->repair&&!repair)||(refused&(offer->required|before.modes))){
        close(root);return SO_CONFLICT;
    }
    if(so_tree(root,TRASH,16)||so_tree(root,STAGE,16)||so_remove(root,WORK_ZIP)||
       so_tree(root,DISPLACED,16))goto done;
    /* A second update before a successful launch must keep the original
     * working client. Never turn a runtime-rejected install into a backup. */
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
    if(rc==STEAM_IO_NOT_FOUND)
        rc=offer->repair&&gone(root,&p,1)?SO_IO:SO_PACKAGE_GONE;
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
    r.package=p;
    rc=seal_files(stage,&r,offer->required|before.modes,flag);
    if(rc==SO_UNSUPPORTED)rc=rejected(root,&p,3u&~r.modes,!current);
    if(rc)goto done;
    unsigned left=4096;
    if((rc=verify_files(root,stage,out,SO_OFF,flag,&r,0))||(rc=sync_dirs(stage,16,&left,flag)))goto done;
    rc=SO_IO;
    if(fsync(root))goto done;
    if(commit)commit();
    if(so_stop(flag)){rc=SO_CANCEL;goto done;}
    /* The normalized archive is no longer resumable. Give short game
     * bookkeeping operations up to two seconds to release the swap lock. */
    for(unsigned tries=0;exclusive&&exclusive(1);tries++){
        if(tries==20){rc=SO_CONFLICT;goto done;}
        if(so_stop(flag)){rc=SO_CANCEL;goto done;}
        struct timespec delay={0,100000000};nanosleep(&delay,NULL);
    }
    SoOffer latest_install={0};struct stat now;
    int old=owned(root,BACKUP),discard=current&&(failed||repair||old>0);
    const char *aside=discard?DISPLACED:BACKUP;
    rc=SO_CONFLICT;
    if(old<0||owned(root,"client")!=current||installed(root,&latest_install)||
       strcmp(before.installed,latest_install.installed)||before.modes!=latest_install.modes||
       (current&&(fstatat(root,"client",&now,AT_SYMLINK_NOFOLLOW)||
         now.st_dev!=identity.st_dev||now.st_ino!=identity.st_ino)))goto unlock;
    if(so_stop(flag)){rc=SO_CANCEL;goto unlock;}
    rc=SO_IO;
    if(current&&renameat(root,"client",root,aside))goto unlock;
    if((current&&fsync(root))||publish(root,&r)||renameat(root,STAGE,root,"client")){
        if(current&&!renameat(root,aside,root,"client"))(void)fsync(root);
        goto unlock;
    }
    rc=fsync(root)?SO_IO:0;
unlock:
    if(exclusive)exclusive(0);
    if(!rc&&discard)rc=so_tree(root,DISPLACED,16);
done:
    if(src>=0)close(src);
    if(stage>=0)close(stage);
    if(fd>=0)close(fd);
    if(partial&&rc!=SO_NET&&rc!=SO_CANCEL&&so_remove(root,part))rc=SO_IO;
    if(so_remove(root,WORK_ZIP)||so_tree(root,STAGE,16))rc=SO_IO;
    close(root);
    if(rc){*out=(SoClient){0};if(so_stop(flag))rc=SO_CANCEL;}
    return rc;
}

/* Before the first table-aware release, the trusted inventory of this one
 * installation was compiled in. Upgrade only our two helpers, locally and
 * restartably, after authenticating the Valve files with that original root. */
static int migrate(int root,int d,const char *hosts,atomic_int *flag)
{
    SoClient c;Receipt r={0};
    if(!legacy(root,d,&c))return SO_VERIFY;
    strcpy(r.seal,FILES_SHA);
    int rc=inventory(d,-1,0,&r.files,SO_OFF,flag,r.seal);if(rc)return rc;
    strcpy(r.files.version,c.version);
    if(memcmp(&r.files,&c,sizeof(c)))return SO_VERIFY;
    int src=so_root(hosts);if(src<0)return SO_IO;
    for(unsigned i=0;i<2;i++){
        if((rc=copy_host(src,d,i)))break;
    }
    close(src);if(rc)return rc;
    r.package=fallback;
    rc=seal_files(d,&r,3,flag);return rc?rc:save_receipt(root,&r);
}
/* Only these app-owned files can be refreshed from the verified package.
 * The old file must be regular and private. Never load it on a mismatch. */
static int refresh_hosts(int d,const char *hosts,atomic_int *flag)
{
    for(unsigned i=0;i<2;++i){
        /* The first table format had byte indices and only two known ABIs.
         * Reconstruct those records locally before installing a newer host. */
        struct stat st;
        if(!fstatat(d,tables[i],&st,AT_SYMLINK_NOFOLLOW)&&st.st_size==130+kSlotCount){
            ShcSlots t;int err=so_resolve(d,i,&t,flag);
            if(err)return err;
            if(so_atomic(d,tables[i],&t,sizeof(t))||fsync(d))return SO_VERIFY;
        }
        char hash[65];int rc=so_hash_cancel(d,host_name[i],hash,flag);
        if(rc)return rc;
        if(!strcmp(hash,host_sha[i]))continue;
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
            if(!rc)rc=receipt(root,d,&r);
            char scope[65];build_scope(scope);
            if(!rc&&memcmp(r.scope,scope,sizeof(scope))){
                /* Re-resolve the measured files when the app or the hosts
                 * change. Never bless a changed DLL or lose a working mode. */
                SoClient measured={0};
                rc=inventory(d,-1,0,&measured,SO_OFF,flag,r.seal);
                if(!rc)rc=seal_files(d,&r,r.modes,flag);
                if(!rc)rc=save_receipt(root,&r);
            }
            if(!rc)rc=verify_dir(root,d,out,SO_OFF,flag);
            if(!rc&&(denied(root,out->version,0)&mode))rc=SO_UNSUPPORTED;
            if(!rc&&!(r.modes&mode))rc=strcmp(out->version,fallback.version)&&
                !(denied(root,fallback.version,0)&mode)?SO_FALLBACK:SO_UNSUPPORTED;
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
