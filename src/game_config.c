/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(launch): Bounded game configuration editor and private backups | Edytor plików konfiguracyjnych gry i prywatne kopie */
#include "game_config.h"
#include "game_id.h"
#include "lan_fs.h"
#include "memory_budget.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define DEPTH 8u
#define COPIES "config-backups"
static const atomic_int no_cancel=0; /* lan_fs helpers take a cancellation flag */
static const char *const folders[]={"Documents","Saved Games","AppData"};

static int contains(const char *s,const char *word){
    size_t n=strlen(word);
    for(;*s;++s)if(!strncasecmp(s,word,n))return 1;
    return 0;
}
static int allowed(const char *s){
    static const char *const excluded[]={"steam","steamapps","steam_appid.txt","steam_interfaces.txt","GSE Saves","GSE Settings","steamclient",
        "account_name.txt","user_steam_id.txt","steam_id.txt","steamid.txt","steam.cfg","steam.ini","steam_api.cfg",
        "depots.txt","owned_app_ids.txt","supported_languages.txt","configs.user.ini","configs.app.ini","configs.main.ini",
        "configs.overlay.ini","ColdClientLoader.ini","OnlineFix.ini","cream_api.ini","ALI213.ini","valve.ini","CPY.ini",
        "CODEX.ini","3DMGAME.ini","steam_api.ini","steam_api64.ini","local_save.txt","dxvk.conf","wine","Microsoft",
        "Temp","_CommonRedist","__Installer","Redist","GalaxyEmu","emu","emulator","emu.ini","emu.cfg","emulator.ini","emulator.cfg"};
    if(!lan_fs_visible_name(1,s,strlen(s))||contains(s,"ps5steam")||contains(s,"ps5pcgl")||contains(s,"ps5pcgamelauncher")||
       contains(s,"goldberg")||contains(s,"steam_emu")||contains(s,"steamemu")||contains(s,"steam emu")||
       contains(s,"gbe_fork")||contains(s,"steam_settings"))return 0;
    for(unsigned i=0;i<sizeof(excluded)/sizeof(*excluded);++i)if(!strcasecmp(s,excluded[i]))return 0;
    return 1;
}
static int rank(const char *name){
    const char *ext=strrchr(name,'.');
    if(!ext)return -1;
    int txt=!strcasecmp(ext,".txt");
    if(!txt&&strcasecmp(ext,".ini")&&strcasecmp(ext,".cfg")&&strcasecmp(ext,".conf"))return -1;
    if(contains(name,"settings")||contains(name,"config")||contains(name,"prefs")||contains(name,"options")||
       contains(name,"graphics")||contains(name,"video"))return 0;
    return txt?2:1;
}
static int before(const GameConfigFile *a,const GameConfigFile *b){
    if(a->rank!=b->rank)return a->rank<b->rank;
    if(a->prefix!=b->prefix)return a->prefix>b->prefix;
    int c=strcasecmp(a->path,b->path);return c?c<0:strcmp(a->path,b->path)<0;
}
/* Keep the best results even if a directory full of readmes comes first. */
static void insert(GameConfig *g,const GameConfigFile *f){
    unsigned i=g->count;
    if(i==GAME_CONFIG_FILES){g->partial=1;if(!before(f,&g->files[i-1]))return;--i;}
    else ++g->count;
    while(i&&before(f,&g->files[i-1])){g->files[i]=g->files[i-1];--i;}
    g->files[i]=*f;
}
static int user_folder(const char *s){
    for(unsigned i=0;i<sizeof(folders)/sizeof(*folders);++i)if(!strcasecmp(s,folders[i]))return 1;
    return 0;
}
static void walk(GameConfig *g,int dir,uint64_t dev,unsigned prefix,const char *base,unsigned depth,unsigned *budget){
    DIR *d=lan_fs_read_dir(dir,dev);
    if(!d){g->partial=1;return;}
    struct dirent *e;
    while((e=lan_fs_next_entry(&no_cancel,d,budget))){
        const char *name=e->d_name;
        if(!allowed(name)||(prefix&&depth==1&&!user_folder(name)))continue;
        int score=rank(name);
        if(e->d_type==DT_REG&&score<0)continue;
        struct stat st;if(lan_fs_entry(dir,dev,name,&st))continue;
        GameConfigFile f={.prefix=prefix};
        int n=snprintf(f.path,sizeof(f.path),"%s%s%s",base,*base?"/":"",name);
        if(n<0||(size_t)n>=sizeof(f.path)){g->partial=1;continue;}
        if(S_ISDIR(st.st_mode)){
            if(depth==DEPTH+2*prefix){g->partial=1;continue;}
            int sub=lan_fs_dir_at(dir,name,dev);
            if(sub>=0){walk(g,sub,dev,prefix,f.path,depth+1,budget);lan_fs_close(sub);}
            else g->partial=1;
        }else if(score>=0&&depth>=2*prefix){
            f.size=(uint64_t)st.st_size;f.rank=(unsigned)score+(f.size>GAME_CONFIG_BYTES?3u:0u);insert(g,&f);
        }
    }
    if(errno)g->partial=1;
    closedir(d);
}
static int root_dir(const char *path,unsigned prefix,LanFsNode *node){
    int fd=lan_fs_absolute_dir(&no_cancel,path,NULL);
    if(fd<0)return -1;
    if(lan_fs_identify(fd,node)){lan_fs_close(fd);return -1;}
    if(prefix){
        int drive=lan_fs_dir_at(fd,"drive_c",node->dev);lan_fs_close(fd);
        if(drive<0)return -1;
        fd=lan_fs_dir_at(drive,"users",node->dev);lan_fs_close(drive);
    }
    return fd;
}
static int scan(GameConfig *g,const char *install,const char *prefix){
    for(unsigned p=0;p<2;++p){
        unsigned budget=p?4096:8192;
        LanFsNode node;int dir=root_dir(p?prefix:install,p,&node);
        if(dir<0){if(!p)return CONFIG_MISSING;if(errno!=ENOENT)g->partial=1;continue;}
        walk(g,dir,node.dev,p,"",0,&budget);lan_fs_close(dir);
    }
    return CONFIG_OK;
}
/* Re-walk and revalidate every component for every open and write, including the user-folder boundary. */
static int parent_dir(const GameConfigFile *f,const char *root,const char **leaf){
    LanFsNode node;int fd=root_dir(root,f->prefix,&node);
    if(fd<0)return -1;
    const char *path=f->path;
    for(unsigned depth=0;depth<=DEPTH+2*f->prefix;++depth){
        const char *slash=strchr(path,'/');
        if(!slash){
            if(depth>=2*f->prefix&&allowed(path)&&rank(path)>=0){*leaf=path;return fd;}
            break;
        }
        char part[GAME_CONFIG_PATH];size_t n=(size_t)(slash-path);
        memcpy(part,path,n);part[n]=0;
        if(!allowed(part)||(f->prefix&&depth==1&&!user_folder(part)))break;
        int child=lan_fs_dir_at(fd,part,node.dev);lan_fs_close(fd);
        if(child<0)return -1;
        fd=child;path=slash+1;
    }
    lan_fs_close(fd);return -1;
}

/* Decode strictly. Raw offsets remain authoritative, even for mixed line endings. */
static int next(const uint8_t *s,unsigned size,unsigned *at,unsigned enc,uint32_t *out){
    unsigned i=*at;
    if(i>=size)return 0;
    uint32_t c=s[i++];
    if(enc==CONFIG_UTF16){
        if(i==size)return 0;
        c|=(uint32_t)s[i++]<<8;
        if(c>=0xd800&&c<=0xdbff){
            if(size-i<2)return 0;
            uint32_t low=s[i]|(uint32_t)s[i+1]<<8;i+=2;
            if(low<0xdc00||low>0xdfff)return 0;
            c=0x10000+((c-0xd800)<<10)+(low-0xdc00);
        }
    }else if(enc==CONFIG_UTF8&&c>=128){
        if(c<0xc2||c>0xf4)return 0;
        unsigned n=c<0xe0?1:c<0xf0?2:3;
        if(n>size-i)return 0;
        c&=0x7fu>>(n+1);
        for(unsigned j=0;j<n;++j){if((s[i]&0xc0)!=0x80)return 0;c=(c<<6)|(s[i++]&63);}
        if((n==2&&c<0x800)||(n==3&&c<0x10000)||c>0x10ffff)return 0;
    }
    if((c>=0xd800&&c<=0xdfff)||c==0xffff||c==0xfffe)return 0;
    *at=i;*out=c;return 1;
}
static unsigned utf8(char *dst,uint32_t c){
    if(c<128){*dst=(char)c;return 1;}
    unsigned n=c<0x800?2:c<0x10000?3:4;
    for(unsigned i=n-1;i;--i){dst[i]=(char)(0x80|(c&63));c>>=6;}
    dst[0]=(char)((n==2?0xc0:n==3?0xe0:0xf0)|c);return n;
}
static int control(uint32_t c){return (c<32&&c!='\t')||c==127;}
static int decode(GameConfigDoc *d){
    const uint8_t *s=d->raw;unsigned size=d->size,at=0,pos=0,ascii=0;
    d->bom=0;d->encoding=CONFIG_UTF8;d->count=0;
    if(size>=2&&s[0]==0xfe&&s[1]==0xff)return CONFIG_UNSUPPORTED;
    if(size>=2&&s[0]==0xff&&s[1]==0xfe){d->bom=2;d->encoding=CONFIG_UTF16;}
    else if(size>=3&&!memcmp(s,"\xef\xbb\xbf",3))d->bom=3;
    else{
        /* Only infer unmarked LE from a consistent ASCII high-byte pattern. */
        unsigned pairs=0;
        for(unsigned i=0;i+1<size;i+=2)if(!s[i+1]&&s[i]&&s[i]<128)++pairs;
        if(!(size&1)&&pairs>=4&&pairs*4>=size)d->encoding=CONFIG_UTF16;
        else while(at<size){uint32_t c;if(!next(s,size,&at,CONFIG_UTF8,&c)){d->encoding=CONFIG_BYTES;break;}}
    }
    at=d->bom;
    while(at<size){
        if(d->count==GAME_CONFIG_LINES)return CONFIG_LIMIT;
        GameConfigLine *line=&d->lines[d->count++];
        line->start=at;line->display=pos;line->end=size;
        while(at<size){
            unsigned prev=at;uint32_t c;
            if(!next(s,size,&at,d->encoding,&c))return CONFIG_UNSUPPORTED;
            if(c=='\r'||c=='\n'){
                line->end=prev;
                if(c=='\r'&&at<size){unsigned peek=at;if(next(s,size,&peek,d->encoding,&c)&&c=='\n')at=peek;}
                break;
            }
            if(control(c))return CONFIG_UNSUPPORTED;
            if(c<128)++ascii;
            pos+=utf8(d->text+pos,c);
        }
        d->text[pos++]=0;line->after=at;
    }
    return d->encoding==CONFIG_BYTES&&!ascii?CONFIG_UNSUPPORTED:CONFIG_OK;
}
static void put16(uint8_t *p,uint32_t c){p[0]=(uint8_t)c;p[1]=(uint8_t)(c>>8);}
static int encode(const GameConfigDoc *d,const char *text,unsigned row,uint8_t *out,unsigned *len){
    unsigned n=(unsigned)strlen(text),at=0,k=0;
    if(n>=GAME_CONFIG_TEXT)return CONFIG_LIMIT;
    unsigned old=row<d->count?d->lines[row].start:0,end=row<d->count?d->lines[row].end:0;
    while(at<n){
        uint32_t c;unsigned start=at;
        if(!next((const uint8_t *)text,n,&at,CONFIG_UTF8,&c)||control(c))return CONFIG_UNSUPPORTED;
        if(d->encoding==CONFIG_UTF16){
            if(c>=0x10000){c-=0x10000;put16(out+k,0xd800+(c>>10));k+=2;c=0xdc00+(c&1023);}
            put16(out+k,c);k+=2;
        }else if(d->encoding==CONFIG_BYTES){
            /* The code page is unknown. Only allow the existing high bytes, in order. */
            if(c>=128){while(old<end&&d->raw[old]<128)++old;if(old==end||c!=d->raw[old++])return CONFIG_LEGACY;}
            out[k++]=(uint8_t)c;
        }else{memcpy(out+k,text+start,at-start);k+=at-start;}
    }
    if(d->encoding==CONFIG_BYTES)while(old<end)if(d->raw[old++]>=128)return CONFIG_LEGACY;
    *len=k;return CONFIG_OK;
}
static int terminated(const GameConfigDoc *d){
    return d->count&&d->lines[d->count-1].end!=d->size;
}
static int change(const GameConfigDoc *d,const GameConfigJob *j,GameConfigDoc *out){
    unsigned row=j->row,cmd=j->command;
    if((row>=d->count&&!(cmd==CONFIG_ADD&&!d->count&&!row))||cmd<CONFIG_EDIT||cmd>CONFIG_DELETE)return CONFIG_IO;
    if(cmd==CONFIG_EDIT&&strlen(game_config_line(d,row))>=GAME_CONFIG_TEXT)return CONFIG_LIMIT;
    const GameConfigLine *l=&d->lines[row];
    unsigned from=d->count?l->start:d->bom,to=d->count?l->end:d->bom,n=0;
    uint8_t data[2*GAME_CONFIG_TEXT+4];
    if(cmd==CONFIG_DELETE){
        to=l->after;
        if(l->end==to&&row)from=d->lines[row-1].end;
    }else{
        int rc=encode(d,j->text,cmd==CONFIG_ADD?d->count:row,data,&n);if(rc)return rc;
        if(cmd==CONFIG_ADD&&d->count){
            /* Insert after this line. Append to an unterminated file without adding a final newline. */
            static const uint8_t crlf[]={'\r','\n'},wide[]={'\r',0,'\n',0};
            const uint8_t *sep=d->encoding==CONFIG_UTF16?wide:crlf;
            unsigned bytes=d->encoding==CONFIG_UTF16?4:2;
            const GameConfigLine *ref=l->after!=l->end?l:&d->lines[0];
            if(ref->after!=ref->end){sep=d->raw+ref->end;bytes=ref->after-ref->end;}
            from=to=l->after;
            if(l->end==l->after){memmove(data+bytes,data,n);memcpy(data,sep,bytes);}
            else memcpy(data+n,sep,bytes);
            n+=bytes;
        }
    }
    out->size=d->size-(to-from)+n;if(out->size>GAME_CONFIG_BYTES)return CONFIG_LIMIT;
    memcpy(out->raw,d->raw,from);memcpy(out->raw+from,data,n);memcpy(out->raw+from+n,d->raw+to,d->size-to);
    int rc=decode(out);if(rc)return rc;
    /* A trailing empty line cannot be represented without ending the preceding line. */
    if(out->count&&terminated(d)!=terminated(out))return CONFIG_ENDING;
    return CONFIG_OK;
}

/* Only regular, singly named files on the directory's own volume. A read-for-write
 * also checks access with O_RDWR (no truncation), independent of the mode bits. */
static int load(int dir,const char *name,int writing,void *buf,unsigned cap,LanFsStamp *stamp,mode_t *mode){
    struct stat st;LanFsNode parent;
    if(lan_fs_identify(dir,&parent)||lan_fs_entry(dir,parent.dev,name,&st)||!S_ISREG(st.st_mode))return CONFIG_IO;
    if((uint64_t)st.st_size>cap)return CONFIG_LIMIT;
    if(writing&&!(st.st_mode&0222))return CONFIG_READONLY;
    *stamp=lan_fs_stamp(&st);*mode=st.st_mode&0777;
    int fd=lan_fs_openat(dir,name,(writing?O_RDWR:O_RDONLY)|O_NOFOLLOW|O_NONBLOCK,0);
    if(fd<0)return errno==EPERM||errno==EACCES||errno==EROFS?CONFIG_READONLY:CONFIG_IO;
    int result=CONFIG_CHANGED;
    if(fstat(fd,&st)||!S_ISREG(st.st_mode)||!lan_fs_links_ok(st.st_nlink)||
       !lan_fs_same_stamp(*stamp,lan_fs_stamp(&st),LAN_FS_METADATA_EXACT))goto done;
    for(unsigned at=0;at<stamp->size;){
        ssize_t n=read(fd,(uint8_t *)buf+at,(size_t)stamp->size-at);
        if(n<0&&errno==EINTR)continue;
        if(n<=0)goto done;
        at+=(unsigned)n;
    }
    if(!lan_fs_entry(dir,parent.dev,name,&st)&&S_ISREG(st.st_mode)&&
       lan_fs_same_stamp(*stamp,lan_fs_stamp(&st),LAN_FS_METADATA_EXACT))result=CONFIG_OK;
done:
    close(fd);return result;
}
typedef struct {char name[48];LanFsStamp stamp;} Stage;
static void discard(int dir,const Stage *t){
    if(lan_fs_same_file(dir,t->name,t->stamp.node))(void)lan_fs_unlinkat(dir,t->name,0);
}
static int stage(int dir,const void *data,unsigned size,mode_t mode,Stage *t){
    static atomic_uint sequence;
    int fd=-1;
    for(unsigned i=0;i<32;++i){
        snprintf(t->name,sizeof(t->name),".ps5steam-edit-%08x.tmp",atomic_fetch_add(&sequence,1));
        fd=lan_fs_openat(dir,t->name,O_RDWR|O_CREAT|O_EXCL|O_NOFOLLOW,mode);
        if(fd>=0||errno!=EEXIST)break;
    }
    if(fd<0)return errno==EACCES||errno==EPERM||errno==EROFS?CONFIG_READONLY:CONFIG_IO;
    struct stat st;
    if(fstat(fd,&st)||!S_ISREG(st.st_mode)||!lan_fs_links_ok(st.st_nlink)){close(fd);return CONFIG_IO;}
    t->stamp=lan_fs_stamp(&st);
    if((st.st_mode&0777)!=mode&&fchmod(fd,mode))goto fail;
    for(unsigned at=0;at<size;){
        ssize_t n=write(fd,(const uint8_t *)data+at,size-at);
        if(n<0&&errno==EINTR)continue;
        if(n<=0)goto fail;
        at+=(unsigned)n;
    }
    if(fsync(fd)||lseek(fd,0,SEEK_SET)<0)goto fail;
    for(unsigned at=0;at<size;){
        uint8_t check[1024];size_t len=size-at;if(len>sizeof(check))len=sizeof(check);
        ssize_t n=read(fd,check,len);
        if(n<0&&errno==EINTR)continue;
        if(n<=0||memcmp(check,(const uint8_t *)data+at,(size_t)n))goto fail;
        at+=(unsigned)n;
    }
    if(fstat(fd,&st)||st.st_size!=(off_t)size||!lan_fs_links_ok(st.st_nlink))goto fail;
    t->stamp=lan_fs_stamp(&st);
    if(!close(fd))return CONFIG_OK;
    discard(dir,t);return CONFIG_IO;
fail:
    close(fd);discard(dir,t);return CONFIG_IO;
}

/* Private copy format: checksum, version, game, root, fixed zero-padded relative path, original bytes.
 * The filename hash only selects a bucket. Never accept or replace a different path, or a corrupt copy. */
typedef struct {
    uint64_t checksum;
    uint32_t version,appid,prefix;
    char path[GAME_CONFIG_PATH];
    uint8_t data[GAME_CONFIG_BYTES];
} Copy;
#define HEADER ((unsigned)offsetof(Copy,data))
static uint64_t hash_bytes(const void *p,size_t n){
    uint64_t hash=UINT64_C(14695981039346656037);const uint8_t *s=p;
    while(n--)hash=(hash^*s++)*UINT64_C(1099511628211);
    return hash;
}
static uint64_t checksum(const Copy *c,unsigned size){
    return hash_bytes(&c->version,size-sizeof(c->checksum));
}
static int copies_dir(const char *private_root,int create){
    int root=lan_fs_absolute_dir(&no_cancel,private_root,NULL);if(root<0)return -1;
    LanFsNode node;int dir=-1;
    if(!lan_fs_identify(root,&node)&&(!create||!lan_fs_mkdirat(root,COPIES,0700)||errno==EEXIST))
        dir=lan_fs_dir_at(root,COPIES,node.dev);
    lan_fs_close(root);return dir;
}
static void copy_name(const GameConfig *g,int original,char name[64]){
    const GameConfigFile *f=&g->files[g->index];
    snprintf(name,64,"%08x-%u-%016llx.%s",g->appid,f->prefix,(unsigned long long)hash_bytes(f->path,strlen(f->path)),
             original?"original":"previous");
}
static int backup(int dir,const GameConfig *g,int original,int restore,GameConfigDoc *out,Copy *copy){
    const GameConfigFile *f=&g->files[g->index];
    char name[64];copy_name(g,original,name);
    LanFsStamp stamp;mode_t mode;int absent=lan_fs_absent(dir,name)==0;
    if(!absent){
        if(load(dir,name,0,copy,HEADER+GAME_CONFIG_BYTES,&stamp,&mode)||stamp.size<HEADER||
           copy->version!=1||copy->appid!=g->appid||copy->prefix!=f->prefix||memcmp(copy->path,f->path,sizeof(copy->path))||
           copy->checksum!=checksum(copy,(unsigned)stamp.size))return CONFIG_BACKUP;
        if(restore){
            out->size=(unsigned)stamp.size-HEADER;memcpy(out->raw,copy->data,out->size);
            return decode(out)?CONFIG_BACKUP:CONFIG_OK;
        }
        if(original)return CONFIG_OK; /* first copy never rotated */
    }else if(restore)return CONFIG_BACKUP;
    copy->version=1;copy->appid=g->appid;copy->prefix=f->prefix;
    memcpy(copy->path,f->path,sizeof(copy->path));memcpy(copy->data,g->doc.raw,g->doc.size);
    unsigned size=HEADER+g->doc.size;copy->checksum=checksum(copy,size);
    Stage t;if(stage(dir,copy,size,0600,&t))return CONFIG_BACKUP;
    if(absent?lan_fs_rename(&no_cancel,dir,t.name,dir,name):lan_fs_replace(dir,t.name,t.stamp,name,stamp)){
        discard(dir,&t);return CONFIG_BACKUP;
    }
    return fsync(dir)?CONFIG_BACKUP:CONFIG_OK;
}
static int current(int dir,const char *leaf,const GameConfig *g,void *buf,mode_t *mode){
    LanFsStamp stamp;int rc=load(dir,leaf,1,buf,GAME_CONFIG_BYTES,&stamp,mode);
    if(rc==CONFIG_READONLY)return rc;
    return rc||!lan_fs_same_stamp(g->stamp,stamp,LAN_FS_METADATA_EXACT)||
           memcmp(buf,g->doc.raw,g->doc.size)?CONFIG_CHANGED:CONFIG_OK;
}
static int save(GameConfig *g,const GameConfigJob *j,int dir,const char *leaf,const char *root,const char *private_root,
                GameConfigDoc *out,Copy *copy){
    mode_t mode;int rc=current(dir,leaf,g,copy->data,&mode);if(rc)return rc;
    int restore=j->command==CONFIG_ORIGINAL||j->command==CONFIG_RESTORE;
    if(!restore){rc=change(&g->doc,j,out);if(rc)return rc;}
    int copies=copies_dir(private_root,1);if(copies<0)return CONFIG_BACKUP;
    if(restore){
        rc=backup(copies,g,j->command==CONFIG_ORIGINAL,1,out,copy);
        if(rc){lan_fs_close(copies);return rc;}
    }
    if(out->size==g->doc.size&&!memcmp(out->raw,g->doc.raw,out->size)){
        lan_fs_close(copies);return restore?CONFIG_RESTORED:CONFIG_OK;
    }
    Stage t;rc=stage(dir,out->raw,out->size,mode,&t);
    if(rc){lan_fs_close(copies);return rc;}
    rc=current(dir,leaf,g,copy->data,&mode);
    if(!rc)rc=backup(copies,g,1,0,out,copy);
    if(!rc)rc=backup(copies,g,0,0,out,copy);
    lan_fs_close(copies);
    if(rc){discard(dir,&t);return rc;}
    g->original=g->previous=1;
    /* Refuse a renamed or detached parent even on hosts where the old fd would still work. */
    LanFsNode held,named;
    int live=parent_dir(&g->files[g->index],root,&leaf);
    if(live<0||lan_fs_identify(dir,&held)||lan_fs_identify(live,&named)||!lan_fs_same(held,named))rc=CONFIG_CHANGED;
    lan_fs_close(live);
    /* Repeat the byte comparison after both copies and the staged file have reached disk. */
    if(!rc)rc=current(dir,leaf,g,copy->data,&mode);
    if(!rc&&lan_fs_replace(dir,t.name,t.stamp,leaf,g->stamp))
        rc=errno==ESTALE?CONFIG_CHANGED:errno==EROFS||errno==EACCES||errno==EPERM?CONFIG_READONLY:CONFIG_IO;
    if(rc){discard(dir,&t);return rc;}
    (void)fsync(dir);
    g->doc=*out;g->stamp=t.stamp;g->files[g->index].size=out->size;
    /* A rename can change the file number on FAT. Only adopt the new stamp for the exact bytes just written. */
    LanFsStamp installed;
    if(!load(dir,leaf,0,copy->data,GAME_CONFIG_BYTES,&installed,&mode)&&installed.size==out->size&&
       !memcmp(copy->data,out->raw,out->size))g->stamp=installed;
    return restore?CONFIG_RESTORED:CONFIG_SAVED;
}
static int open_doc(GameConfig *g,int dir,const char *leaf,const char *private_root){
    mode_t mode;int rc=load(dir,leaf,0,g->doc.raw,GAME_CONFIG_BYTES,&g->stamp,&mode);if(rc)return rc;
    g->doc.size=(unsigned)g->stamp.size;
    rc=decode(&g->doc);if(rc)return rc;
    g->opened=1;g->readonly=!(mode&0222);g->previous=g->original=0;
    if(!g->readonly){
        int fd=lan_fs_openat(dir,leaf,O_RDWR|O_NOFOLLOW|O_NONBLOCK,0);
        if(fd<0)g->readonly=1;
        else close(fd);
    }
    int copies=copies_dir(private_root,0);
    if(copies>=0){
        char name[64];struct stat st;
        copy_name(g,0,name);g->previous=!lan_fs_statat(copies,name,&st)&&S_ISREG(st.st_mode);
        copy_name(g,1,name);g->original=!lan_fs_statat(copies,name,&st)&&S_ISREG(st.st_mode);
        lan_fs_close(copies);
    }
    return g->readonly?CONFIG_READONLY:CONFIG_OK;
}
int game_config_run(GameConfig *g,const GameConfigJob *j,const char *install,const char *prefix,const char *private_root){
    if(!g||!j||!game_id_valid(j->appid)||!install||!prefix||!private_root||!memchr(j->text,0,sizeof(j->text)))return CONFIG_IO;
    if(j->command==CONFIG_SCAN){
        memset(g,0,sizeof(*g));g->appid=j->appid;return scan(g,install,prefix);
    }
    if(g->appid!=j->appid)return CONFIG_CHANGED;
    if(j->command==CONFIG_OPEN){g->opened=0;g->index=j->row;}
    else if(!g->opened||g->readonly||j->command<CONFIG_EDIT||j->command>CONFIG_ORIGINAL)return g->readonly?CONFIG_READONLY:CONFIG_IO;
    if(g->index>=g->count)return CONFIG_MISSING;
    const GameConfigFile *f=&g->files[g->index];const char *leaf;
    const char *root=f->prefix?prefix:install;
    int dir=parent_dir(f,root,&leaf);if(dir<0)return CONFIG_CHANGED;
    int rc;
    if(j->command==CONFIG_OPEN)rc=open_doc(g,dir,leaf,private_root);
    else{
        GameConfigDoc *out=memory_calloc(1,sizeof(*out));Copy *copy=memory_alloc(sizeof(*copy));
        rc=out&&copy?save(g,j,dir,leaf,root,private_root,out,copy):CONFIG_IO;
        if(rc==CONFIG_READONLY)g->readonly=1;
        memory_free(out);memory_free(copy);
    }
    lan_fs_close(dir);return rc;
}
