/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(platform): Passive FTP for LAN imports and local Games listings | Pasywny FTP do importu i przeglądania katalogów Games */
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE
#endif
#include "lan_ftp.h"
#include "lan_fs.h"
#include "memory_budget.h"
#include "net_platform.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define FTP_LINE_MAX 1024u
#define FTP_COMMAND_MAX 131072u
#define FTP_REL_MAX (LAN_FS_NAME_MAX+LAN_FS_REL_MAX+1u)
#define FTP_PATH_MAX (FTP_REL_MAX+40u)
#define FTP_BUFFER (256u*1024u)
#define FTP_AUTH_MS 30000u
#define FTP_IDLE_MS 120000u
#define FTP_DATA_IDLE_MS 30000u
#define FTP_RATE_MS 60000u
#define FTP_MIN_RATE (64u*1024u)
#define FTP_SPACE_RECHECK (64u*1024u*1024u)
#define FTP_PASSIVE_MS 15000u
#define FTP_REPLY_MS 2000u
#define FTP_POLL_US 5000u
#define FTP_TEMP_LEN (sizeof(LAN_FS_RECOVER_PREFIX)+32u+sizeof(LAN_FS_PART)-1u)
#define FTP_FILE_FLAGS (O_NOFOLLOW|O_NONBLOCK)
enum {FTP_VIRTUAL,FTP_IMPORT,FTP_GAMES};
enum {FTP_LIST,FTP_MLSD,FTP_NLST};
enum {FTP_XFER_FAILED=-1,FTP_XFER_ABORTED=-2,FTP_XFER_NO_DATA=-3,FTP_XFER_SPACE=-4,FTP_XFER_LIMIT=-5,
      FTP_XFER_BUSY=-6,FTP_XFER_PATH=-7};

typedef struct {unsigned slot,tree;char rel[FTP_REL_MAX];} FtpPath;
typedef struct {StorageTarget target;int mount,root,dir;char leaf[LAN_FS_REL_MAX];} FtpFile;
typedef struct {
    LanFtp *ftp;pthread_t thread;atomic_int done;int running,writing;uint32_t peer;int control;
    LanFsNode parent;char leaf[LAN_FS_NAME_MAX+1];atomic_uint space_credit;unsigned char *buf;
} FtpWorker;
typedef struct {
    LanFtp *ftp;FtpWorker *worker;int control,passive,data,dead,abort,user,logged;
    uint32_t peer;unsigned commands,telnet;
    uint64_t born,last,pasv_until,data_until,rate_until,rate_bytes;
    size_t input_at,input_end,line_len,wire_len;char input[FTP_LINE_MAX],line[FTP_LINE_MAX+1];
    FtpPath cwd,rename_path;LanFsNode rename_node;int rename_ready;
} FtpSession;
struct LanFtp {
    pthread_t thread;atomic_int stop,error,finished;const atomic_int *ready;atomic_int *writers;
    int listener;unsigned port,data_first,rate_ms,idle_ms,data_ms;atomic_uint next_data;uint32_t anchor,ip_number;
    uint64_t slack;char ip[16],internal_parent[STORAGE_PATH_MAX],local_dir[STORAGE_PATH_MAX];
    LanWeb *web;FtpWorker workers[LAN_FTP_SESSIONS];
    StorageTargetList targets;unsigned char *buf;time_t started;
};

#ifdef LAN_WEB_TEST
static unsigned test_rate_ms,test_idle_ms,test_data_ms;
void lan_ftp_test_timeouts(unsigned r,unsigned i,unsigned d){test_rate_ms=r;test_idle_ms=i;test_data_ms=d;}
#endif
static void wipe(void *ptr,size_t n){volatile unsigned char *p=ptr;while(n--)*p++=0;}
static int stopped(LanFtp *f){return lan_fs_stopped(&f->stop);}
static int alive(FtpSession *s){return !s->dead&&!stopped(s->ftp);}
static int lock_mutation(FtpSession *s){
    uint64_t end=np_milliseconds()+FTP_REPLY_MS;
    while(alive(s)){
        if(!lan_fs_try_write())return 0;
        if(np_milliseconds()>=end)break;usleep(FTP_POLL_US);
    }
    return -1;
}
static int control_send(FtpSession *s,const char *p,size_t n){
    uint64_t end=np_milliseconds()+FTP_REPLY_MS;
    while(n&&alive(s)&&np_milliseconds()<end){
        int k=np_send(s->control,(const unsigned char *)p,n);
        if(k>0){p+=k;n-=(size_t)k;continue;}
        if(!k||!np_retry_error(np_error()))break;
        usleep(FTP_POLL_US);
    }
    if(!n)return 0;s->dead=1;return -1;
}
static int reply(FtpSession *s,const char *format,...){
    char out[FTP_PATH_MAX+128];va_list ap;va_start(ap,format);
    int n=vsnprintf(out,sizeof(out),format,ap);va_end(ap);
    if(n<0||(size_t)n>=sizeof(out)){s->dead=1;return -1;}return control_send(s,out,(size_t)n);
}
static void close_data(FtpSession *s){np_close(s->data);np_close(s->passive);s->data=s->passive=-1;s->pasv_until=0;}
/* 1 line, 0 would block, -1 disconnected, -2 malformed or command budget exhausted. */
static int command_read(FtpSession *s){
    for(;;){
        while(s->input_at<s->input_end){
            unsigned char c=(unsigned char)s->input[s->input_at];s->input[s->input_at++]=0;
            if(++s->wire_len>FTP_LINE_MAX+32u)return -2;
            if(s->telnet==2){s->telnet=0;continue;}   /* one option byte */
            if(s->telnet==1){
                s->telnet=0;
                if(c==244){wipe(s->line,s->line_len);s->line_len=0;continue;}   /* IP */
                if(c==242)continue;   /* DM */
                if(c>=251&&c<=254){s->telnet=2;continue;}
                return -2;
            }
            if(c==255){s->telnet=1;continue;}
            if(c=='\n'){
                if(s->line_len<2||s->line[s->line_len-1]!='\r'||++s->commands>FTP_COMMAND_MAX)return -2;
                s->line[s->line_len-1]=0;s->line_len=s->wire_len=0;return 1;
            }
            if((c<32u&&c!='\r')||c==127u||s->line_len>=FTP_LINE_MAX-1u||
               (s->line_len&&s->line[s->line_len-1]=='\r'))return -2;
            s->line[s->line_len++]=(char)c;
        }
        s->input_at=s->input_end=0;
        int n=np_recv(s->control,(unsigned char *)s->input,sizeof(s->input));
        if(n>0){s->input_end=(size_t)n;continue;}
        if(!n||!np_retry_error(np_error()))return -1;
        return 0;
    }
}
static const char *command_arg(char *line){
    char *space=strchr(line,' ');if(!space)return line+strlen(line);*space++=0;return space;
}
static void command_error(FtpSession *s,int rc){
    if(rc==-2)(void)reply(s,"500 Invalid command or limit exceeded.\r\n");s->dead=1;
}
static int monitor_transfer(FtpSession *s){
    if(!alive(s)||s->abort)return -1;
    uint64_t now=np_milliseconds();
    if(s->data_until&&now>=s->data_until){errno=ETIMEDOUT;return -1;}
    if(s->rate_until&&now>=s->rate_until){
        if(s->rate_bytes<(uint64_t)FTP_MIN_RATE*s->ftp->rate_ms/1000u){errno=ETIMEDOUT;return -1;}
        s->rate_until=now+s->ftp->rate_ms;s->rate_bytes=0;
    }
    int rc=command_read(s);
    if(rc<0){command_error(s,rc);return -1;}
    if(rc){
        const char *arg=command_arg(s->line);
        if(!*arg&&!strcasecmp(s->line,"ABOR"))s->abort=1;
        else if(!*arg&&!strcasecmp(s->line,"QUIT")){(void)reply(s,"221 Goodbye.\r\n");s->dead=1;}
        else (void)reply(s,"450 Transfer in progress.\r\n");
        wipe(s->line,sizeof(s->line));
    }
    return alive(s)&&!s->abort?0:-1;
}
static void data_progress(FtpSession *s,unsigned bytes){s->data_until=np_milliseconds()+s->ftp->data_ms;s->rate_bytes+=bytes;}
static void passive(FtpSession *s,int extended,const char *arg){
    if(*arg&&(!extended||strcmp(arg,"1"))){(void)reply(s,"522 Use IPv4 passive mode.\r\n");return;}
    close_data(s);LanFtp *f=s->ftp;
    unsigned port=0;
    for(unsigned i=0;i<LAN_FTP_DATA_PORTS&&!stopped(f);++i){
        port=f->data_first+atomic_fetch_add(&f->next_data,1u)%LAN_FTP_DATA_PORTS;
        s->passive=np_listen_tcp(f->ip,port,1);if(s->passive>=0)break;
    }
    if(s->passive<0){(void)reply(s,"425 Passive port unavailable.\r\n");return;}
    s->pasv_until=np_milliseconds()+FTP_PASSIVE_MS;
    if(extended)(void)reply(s,"229 Entering Extended Passive Mode (|||%u|)\r\n",port);
    else {uint32_t a=f->ip_number;
        (void)reply(s,"227 Entering Passive Mode (%u,%u,%u,%u,%u,%u)\r\n",a>>24,(a>>16)&255u,(a>>8)&255u,a&255u,port/256u,port%256u);}
}
static int open_data(FtpSession *s,int file){
    uint64_t now=np_milliseconds();
    if(s->passive<0||now>=s->pasv_until)return FTP_XFER_NO_DATA;
    s->abort=0;s->rate_until=s->rate_bytes=0;s->data_until=now+s->ftp->data_ms;
    if(reply(s,"150 Opening data connection.\r\n"))return FTP_XFER_FAILED;
    while(np_milliseconds()<s->pasv_until&&!monitor_transfer(s)){
        uint32_t peer=0;int fd=np_accept_timeout(s->passive,0,&peer,&s->ftp->stop);
        if(fd>=0){
            if(peer!=s->peer){np_close(fd);continue;}
            s->data=fd;np_close(s->passive);s->passive=-1;data_progress(s,0);
            if(file)s->rate_until=np_milliseconds()+s->ftp->rate_ms;
            return 0;
        }
        if(errno!=EAGAIN&&errno!=EPROTO)break;
        usleep(FTP_POLL_US);
    }
    return s->abort?FTP_XFER_ABORTED:FTP_XFER_FAILED;
}
static void transfer_reply(FtpSession *s,int rc){
    close_data(s);s->last=np_milliseconds();s->data_until=s->rate_until=0;
    if(s->abort||rc==FTP_XFER_ABORTED){s->abort=0;(void)reply(s,"426 Transfer aborted.\r\n226 Abort complete.\r\n");}
    else if(!rc)(void)reply(s,"226 Transfer complete.\r\n");
    else if(rc==FTP_XFER_NO_DATA)(void)reply(s,"425 Use PASV or EPSV first.\r\n");
    else if(rc==FTP_XFER_SPACE)(void)reply(s,"452 Insufficient storage space.\r\n");
    else if(rc==FTP_XFER_LIMIT)(void)reply(s,"452 Import entry limit reached.\r\n");
    else if(rc==FTP_XFER_BUSY)(void)reply(s,"450 Import is busy.\r\n");
    else if(rc==FTP_XFER_PATH)(void)reply(s,"550 Path unavailable or not permitted.\r\n");
    else (void)reply(s,"426 Transfer failed.\r\n");
}
static int data_send(FtpSession *s,const void *data,size_t n){
    const unsigned char *p=data;
    while(n&&!monitor_transfer(s)){
        int k=np_send(s->data,p,n);
        if(k>0){data_progress(s,(unsigned)k);p+=k;n-=(size_t)k;continue;}
        if(!k||!np_retry_error(np_error()))return -1;
        usleep(FTP_POLL_US);
    }
    return n?-1:0;
}

static const char *const volumes[STORAGE_TARGET_MAX+1]={"","internal","usb0","usb1","usb2","usb3","usb4","usb5","usb6","usb7","extended","m2"};
static const char *tree_name(unsigned tree){return tree==FTP_GAMES?"Games":tree==FTP_IMPORT?LAN_FS_IMPORT_DIR:"";}
static int path_text(const FtpPath *p,char out[FTP_PATH_MAX]){
    int n=snprintf(out,FTP_PATH_MAX,"/%s%s%s%s%s",volumes[p->slot],p->tree?"/":"",tree_name(p->tree),p->rel[0]?"/":"",p->rel);
    return n<0||(unsigned)n>=FTP_PATH_MAX?-1:0;
}
static int visible_games_name(const char *p,size_t n){
    return n<256u&&p[0]!='.'&&storage_name_component_check(p,n)==STORAGE_NAME_OK;
}
/* Client paths are parsed in the virtual namespace, then used only as checked components. */
static int parse_path(FtpSession *s,const char *arg,int directory,FtpPath *out){
    char path[FTP_PATH_MAX];*out=(FtpPath){0};
    if(*arg=='/'){size_t n=strlen(arg);if(n>=sizeof(path))return -1;memcpy(path,arg,n+1);}
    else {
        char cwd[FTP_PATH_MAX];if(path_text(&s->cwd,cwd))return -1;
        int n=snprintf(path,sizeof(path),"%s%s%s",cwd,*arg&&s->cwd.slot?"/":"",arg);
        if(n<0||(size_t)n>=sizeof(path))return -1;
    }
    size_t n=strlen(path);
    if(n>1&&path[n-1]=='/'&&directory){if(path[n-2]=='/')return -1;path[--n]=0;}
    if(n==1)return 0;
    char *part=path+1,*next=strchr(part,'/');if(next)*next++=0;
    for(unsigned i=1;i<=STORAGE_TARGET_MAX;++i)if(!strcmp(part,volumes[i])){out->slot=i;break;}
    if(!out->slot)return -1;if(!next)return 0;
    part=next;next=strchr(part,'/');if(next)*next++=0;
    if(!strcmp(part,LAN_FS_IMPORT_DIR))out->tree=FTP_IMPORT;
    else if(!strcasecmp(part,"Games"))out->tree=FTP_GAMES;
    else return -1;
    if(!next)return 0;
    size_t len=strlen(next);if(!len||len>=sizeof(out->rel))return -1;
    if(out->tree==FTP_IMPORT){
        const char *slash=strchr(next,'/');size_t n=slash?(size_t)(slash-next):len;
        if(!lan_fs_name_check(next,n)||(slash&&!lan_fs_path_check(slash+1)))return -1;
    }else {
        if(len>=LAN_FS_REL_MAX)return -1;
        unsigned depth=0;
        for(const char *p=next;;){
            const char *slash=strchr(p,'/');size_t n=slash?(size_t)(slash-p):strlen(p);
            if(++depth>LAN_FS_DEPTH_MAX||!visible_games_name(p,n))return -1;
            if(!slash)break;p=slash+1;
        }
    }
    memcpy(out->rel,next,len+1);return 0;
}
static void file_close(FtpFile *p){lan_fs_close(p->dir);lan_fs_close(p->root);lan_fs_close(p->mount);}
static int open_mount(LanFtp *f,unsigned slot,FtpFile *p,int write_access){
    *p=(FtpFile){.target=f->targets.targets[slot-1],.mount=-1,.root=-1,.dir=-1};
    if(p->target.kind==STORAGE_KIND_INTERNAL&&(!f->internal_parent[0]||!f->local_dir[0])){errno=ENOENT;return -1;}
    p->mount=lan_fs_mount(&f->stop,&p->target);if(p->mount<0)return -1;
    if(write_access&&p->target.status!=STORAGE_STATUS_READY){errno=EROFS;return -1;}return 0;
}
static int open_root(LanFtp *f,FtpFile *p,unsigned tree,int create){
    StorageTarget *t=&p->target;
    if(tree==FTP_GAMES){
        if(t->kind==STORAGE_KIND_INTERNAL){
            p->root=lan_fs_absolute_dir(&f->stop,f->local_dir,NULL);LanFsNode node;
            if(p->root>=0&&(lan_fs_identify(p->root,&node)||node.dev!=t->dev)){errno=EXDEV;return -1;}
        }else {char best[256];p->root=lan_fs_games_root(&f->stop,p->mount,t->dev,best);}
        return p->root<0?-1:0;
    }
    int base=lan_fs_import_base(&f->stop,t,p->mount,f->internal_parent);if(base<0)return -1;
    p->root=lan_fs_dir_at(base,LAN_FS_IMPORT_DIR,t->dev);
    if(p->root<0&&errno==ENOENT&&create&&
       (!lan_web_ftp_mkdir(f->web,t,base,LAN_FS_IMPORT_DIR,NULL)||errno==EEXIST)){
        p->root=lan_fs_dir_at(base,LAN_FS_IMPORT_DIR,t->dev);
    }
    lan_fs_close(base);return p->root<0?-1:0;
}
/* Opens the target directory or the parent of a leaf. Missing import root is a virtual empty directory. */
static int resolve(LanFtp *f,const FtpPath *path,FtpFile *p,int leaf,int write_access,int create){
    if(open_mount(f,path->slot,p,write_access))return -1;
    if(!path->tree)return 0;
    if(open_root(f,p,path->tree,create)){
        if(errno==ENOENT&&!write_access&&path->tree==FTP_IMPORT&&!path->rel[0])return 0;return -1;
    }
    p->dir=lan_fs_dir_at(p->root,".",p->target.dev);if(p->dir<0)return -1;
    for(const char *part=path->rel;*part;){
        const char *slash=strchr(part,'/');size_t n=slash?(size_t)(slash-part):strlen(part);
        memcpy(p->leaf,part,n);p->leaf[n]=0;
        if(!slash&&leaf)return 0;
        if(stopped(f))return -1;
        int fd=lan_fs_dir_at(p->dir,p->leaf,p->target.dev);if(fd<0)return -1;
        lan_fs_close(p->dir);p->dir=fd;if(!slash)break;part=slash+1;
    }
    return 0;
}
static int file_meta(const FtpFile *p,const char *name,struct stat *st){
    if(lan_fs_statat(p->dir,name,st))return -1;
    if((uint64_t)st->st_dev!=p->target.dev||!(S_ISDIR(st->st_mode)||(S_ISREG(st->st_mode)&&st->st_nlink==1&&st->st_size>=0))){
        errno=ESTALE;return -1;
    }
    return 0;
}
static int same_dir(int a,int b){
    LanFsNode first,second;return !lan_fs_identify(a,&first)&&!lan_fs_identify(b,&second)&&lan_fs_same(first,second);
}
/* Re-resolve the named root and parent after an upload and before mutating a name. */
static int still_named(LanFtp *f,const FtpPath *path,const FtpFile *old){
    FtpFile live={.mount=-1,.root=-1,.dir=-1};
    int rc=lan_fs_current_mount(&f->stop,&old->target,old->mount)||resolve(f,path,&live,1,1,0);
    if(!rc)rc=!same_dir(old->mount,live.mount)||!same_dir(old->root,live.root)||!same_dir(old->dir,live.dir);
    /* resolve owns descriptors even on failure. */
    file_close(&live);
    if(rc)errno=ESTALE;return rc?-1:0;
}
static void path_error(FtpSession *s){close_data(s);(void)reply(s,"550 Path unavailable or not permitted.\r\n");}
static void change_dir(FtpSession *s,const char *arg,int up){
    FtpPath path;
    if(!strcmp(arg,".."))up=1;
    if(up){
        path=s->cwd;char *slash=strrchr(path.rel,'/');
        if(slash)*slash=0;
        else if(path.rel[0])path.rel[0]=0;
        else if(path.tree)path.tree=0;
        else path.slot=0;
    }else if(!strcmp(arg,"."))path=s->cwd;
    else if(!*arg||parse_path(s,arg,1,&path)){path_error(s);return;}
    if(path.slot&&!up){
        FtpFile p;int rc=resolve(s->ftp,&path,&p,0,0,0);file_close(&p);if(rc){path_error(s);return;}
    }
    s->cwd=path;(void)reply(s,"250 Directory changed.\r\n");
}

static int timestamp(time_t seconds,char out[15]){
    struct tm tm;
    if(!gmtime_r(&seconds,&tm)||!strftime(out,15,"%Y%m%d%H%M%S",&tm)||strlen(out)!=14u)return -1;
    return 0;
}
static int list_line(FtpSession *s,int kind,const char *name,const struct stat *st,int writable){
    char row[FTP_PATH_MAX+128],stamp[15];int n;int dir=!st||S_ISDIR(st->st_mode);
    time_t when=st?st->st_mtime:s->ftp->started;
    unsigned long long bytes=dir?0:(unsigned long long)st->st_size;
    if(kind==FTP_NLST)n=snprintf(row,sizeof(row),"%s\r\n",name);
    else if(kind==FTP_MLSD){
        char facts[64]="";size_t len=0;
        if(!dir){int k=snprintf(facts,sizeof(facts),"size=%llu;",bytes);if(k<0||(size_t)k>=sizeof(facts))return -1;len=(size_t)k;}
        if(!timestamp(when,stamp))snprintf(facts+len,sizeof(facts)-len,"modify=%s;",stamp);
        n=snprintf(row,sizeof(row),"type=%s;%s %s\r\n",dir?"dir":"file",facts,name);
    }else {
        static const char *const months[]={"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
        struct tm tm;char date[24]="";
        if(!gmtime_r(&when,&tm)||tm.tm_mon<0||tm.tm_mon>11)return -1;
        snprintf(date,sizeof(date),"%s %2d %5d",months[tm.tm_mon],tm.tm_mday,1900+tm.tm_year);
        n=snprintf(row,sizeof(row),"%c%s 1 ps5 ps5 %llu %s %s\r\n",dir?'d':'-',
                   dir?(writable?"rwxr-xr-x":"r-xr-xr-x"):(writable?"rw-r--r--":"r--r--r--"),bytes,date,name);
    }
    return n<0||(size_t)n>=sizeof(row)?-1:data_send(s,row,(size_t)n);
}
static int list_virtual(FtpSession *s,const FtpPath *path,int kind){
    LanFtp *f=s->ftp;int rc=0;
    if(!path->slot){
        for(unsigned slot=1;slot<=STORAGE_TARGET_MAX&&!rc&&!monitor_transfer(s);++slot){
            FtpFile p;int present=!open_mount(f,slot,&p,0);file_close(&p);
            if(present)rc=list_line(s,kind,volumes[slot],NULL,0);
        }
    }else {
        FtpFile p;
        if(open_mount(f,path->slot,&p,0))rc=-1;
        else {
            if(!open_root(f,&p,FTP_IMPORT,0)||errno==ENOENT)rc=list_line(s,kind,LAN_FS_IMPORT_DIR,NULL,p.target.status==STORAGE_STATUS_READY);
            lan_fs_close(p.root);p.root=-1;
            if(!rc&&!open_root(f,&p,FTP_GAMES,0))rc=list_line(s,kind,"Games",NULL,0);
        }
        file_close(&p);
    }
    return rc||monitor_transfer(s)?-1:0;
}
static int list_directory(FtpSession *s,const FtpPath *path,const FtpFile *p,int kind){
    if(p->dir<0)return 0;    /* import before the first write */
    DIR *d=lan_fs_read_dir(p->dir,p->target.dev);if(!d)return -1;
    unsigned budget=LAN_FS_WALK_MAX;int rc=0;
    for(;;){
        if(monitor_transfer(s)){rc=-1;break;}
        struct dirent *entry=lan_fs_next_entry(&s->ftp->stop,d,&budget);
        if(!entry){rc=errno?-1:0;break;}
        const char *name=entry->d_name;size_t n=strlen(name);struct stat st;
        int valid=path->tree==FTP_IMPORT?lan_fs_name_check(name,n):visible_games_name(name,n);
        if(valid&&!file_meta(p,name,&st)&&list_line(s,kind,name,&st,path->tree==FTP_IMPORT&&p->target.status==STORAGE_STATUS_READY)){rc=-1;break;}
    }
    closedir(d);return rc;
}
static const char *list_arg(const char *arg){
    static const char *const options[]={"-a","-l","-al","-la"};
    for(unsigned i=0;i<sizeof(options)/sizeof(*options);++i){
        size_t n=strlen(options[i]);if(!strncmp(arg,options[i],n)&&(arg[n]==' '||!arg[n]))return arg+n+(arg[n]==' ');
    }
    return arg;
}
static void list(FtpSession *s,const char *arg,int kind){
    FtpPath path;
    if(parse_path(s,kind==FTP_LIST?list_arg(arg):arg,1,&path)){path_error(s);return;}
    FtpFile p={.mount=-1,.root=-1,.dir=-1};struct stat st;int leaf=0;
    if(path.slot&&resolve(s->ftp,&path,&p,0,0,0)){
        file_close(&p);
        if(kind==FTP_MLSD||!path.rel[0]){path_error(s);return;}
        if(resolve(s->ftp,&path,&p,1,0,0)||file_meta(&p,p.leaf,&st)||!S_ISREG(st.st_mode)){
            file_close(&p);path_error(s);return;
        }
        leaf=1;
    }
    int rc=open_data(s,0);
    if(!rc){
        if(leaf)rc=list_line(s,kind,p.leaf,&st,path.tree==FTP_IMPORT&&p.target.status==STORAGE_STATUS_READY);
        else if(!path.tree)rc=list_virtual(s,&path,kind);
        else rc=list_directory(s,&path,&p,kind);
    }
    file_close(&p);transfer_reply(s,rc);
}
static int import_leaf(FtpSession *s,const char *arg,FtpPath *p){
    return *arg&&!parse_path(s,arg,0,p)&&p->tree==FTP_IMPORT&&p->rel[0];
}
static void metadata(FtpSession *s,const char *arg,int size){
    FtpPath path;if(!import_leaf(s,arg,&path)){path_error(s);return;}
    FtpFile p;struct stat st;
    int ok=!resolve(s->ftp,&path,&p,1,0,0)&&!file_meta(&p,p.leaf,&st)&&S_ISREG(st.st_mode);
    file_close(&p);
    if(!ok){path_error(s);return;}
    if(size)(void)reply(s,"213 %llu\r\n",(unsigned long long)st.st_size);
    else {char stamp[15];if(timestamp(st.st_mtime,stamp))path_error(s);else (void)reply(s,"213 %s\r\n",stamp);}
}
static int temp_open(LanFtp *f,const FtpFile *p,char name[FTP_TEMP_LEN]){
    unsigned char bytes[16];
    if(np_random(bytes,sizeof(bytes))){errno=EIO;return -1;}
    char hex[33];static const char digits[]="0123456789abcdef";
    for(unsigned i=0;i<sizeof(bytes);++i){hex[2*i]=digits[bytes[i]>>4];hex[2*i+1]=digits[bytes[i]&15u];}
    hex[32]=0;snprintf(name,FTP_TEMP_LEN,"%s%s%s",LAN_FS_RECOVER_PREFIX,hex,LAN_FS_PART);
    return lan_web_ftp_temp(f->web,p->root,name);
}
static int storage_error(void){
    if(errno==ENOSPC||errno==EDQUOT)return FTP_XFER_SPACE;
    return errno==E2BIG?FTP_XFER_LIMIT:FTP_XFER_FAILED;
}
/* Reserve up to the next probe on this volume, accounting for the other writers' unused credit. */
static int space_credit(FtpSession *s,const FtpFile *p,int fd,unsigned need){
    LanFtp *f=s->ftp;uint64_t available;
    uint64_t reserved=0;
    for(unsigned i=0;i<LAN_FTP_SESSIONS;++i){FtpWorker *w=&f->workers[i];
        if(w!=s->worker&&w->writing&&w->parent.dev==p->target.dev)reserved+=atomic_load(&w->space_credit);}
    if(lan_fs_space(&f->stop,&p->target,fd,1,f->slack,&available))return -1;
    if(available<=reserved||available-reserved<need){errno=ENOSPC;return -1;}
    available-=reserved;
    atomic_store(&s->worker->space_credit,need?(available<FTP_SPACE_RECHECK?(unsigned)available:FTP_SPACE_RECHECK):0);
    return 0;
}
static int store_data(FtpSession *s,const FtpFile *p,int fd){
    FtpWorker *w=s->worker;
    while(!monitor_transfer(s)){
        int n=np_recv(s->data,w->buf,FTP_BUFFER);
        if(!n){s->data_until=s->rate_until=0;return monitor_transfer(s);}
        if(n<0){if(!np_retry_error(np_error()))return FTP_XFER_FAILED;usleep(FTP_POLL_US);continue;}
        data_progress(s,(unsigned)n);
        if(atomic_load(&w->space_credit)<(unsigned)n){
            while(lan_fs_try_write()){
                if(monitor_transfer(s))return FTP_XFER_FAILED;
                usleep(FTP_POLL_US);
            }
            int rc=space_credit(s,p,fd,(unsigned)n),error=errno;lan_fs_end_write();
            if(rc){errno=error;return storage_error();}
        }
        for(int at=0;at<n;){
            if(monitor_transfer(s))return FTP_XFER_FAILED;
            ssize_t k=write(fd,w->buf+at,(size_t)(n-at));
            if(k<0&&errno==EINTR)continue;
            if(k<=0){if(!k)errno=EIO;return storage_error();}
            at+=(int)k;
        }
        atomic_fetch_sub(&w->space_credit,(unsigned)n);
    }
    return FTP_XFER_FAILED;
}
static int retrieve_data(FtpSession *s,int fd,uint64_t left){
    while(left&&!monitor_transfer(s)){
        size_t cap=left>FTP_BUFFER?FTP_BUFFER:(size_t)left;
        ssize_t n=read(fd,s->worker->buf,cap);
        if(n<0&&errno==EINTR)continue;
        if(n<=0||data_send(s,s->worker->buf,(size_t)n))return -1;
        left-=(uint64_t)n;
    }
    return left?-1:monitor_transfer(s);
}
static int stream_upload(FtpSession *s,const FtpFile *p,int fd,struct stat *st){
    int rc=open_data(s,1);
    if(!rc)rc=store_data(s,p,fd);
    if(!rc&&(fsync(fd)||fstat(fd,st)))rc=storage_error();
    if(close(fd)&&!rc)rc=storage_error();
    return rc;
}
static int receive_file(FtpSession *s,const FtpPath *path){
    LanFtp *f=s->ftp;FtpWorker *w=s->worker;
    if(lock_mutation(s))return FTP_XFER_BUSY;
    FtpFile p;int rc=FTP_XFER_PATH,fd=-1,owns_temp=0,prepared=0;
    char temp[FTP_TEMP_LEN];struct stat st,published;LanFsNode parent,node={0};void *entry=NULL;
    if(resolve(f,path,&p,1,1,!strchr(path->rel,'/'))){
        if(errno==ENOSPC||errno==EDQUOT||errno==E2BIG)rc=storage_error();
        goto done;
    }
    if(still_named(f,path,&p)||lan_fs_absent(p.dir,p.leaf)||lan_fs_identify(p.dir,&parent))goto done;
    for(unsigned i=0;i<LAN_FTP_SESSIONS;++i){
        FtpWorker *other=&f->workers[i];
        if(other->writing&&lan_fs_same(other->parent,parent)&&!strcasecmp(other->leaf,p.leaf)){rc=FTP_XFER_BUSY;goto done;}
    }
    if(space_credit(s,&p,p.dir,0)){rc=storage_error();goto done;}
    if(lan_web_ftp_reserve(f->web,&p.target,p.root,path->rel,&entry)){
        if(errno!=EPERM&&errno!=ESTALE)rc=storage_error();goto done;
    }
    prepared=1;
    fd=temp_open(f,&p,temp);if(fd<0){rc=storage_error();goto done;}
    rc=FTP_XFER_FAILED;
    if(fstat(fd,&st))goto done;
    node=lan_fs_node(&st);owns_temp=1;
    if(!S_ISREG(st.st_mode)||node.dev!=p.target.dev||st.st_nlink!=1)goto done;

    w->writing=1;w->parent=parent;strcpy(w->leaf,p.leaf);atomic_fetch_add(f->writers,1);
    lan_fs_end_write();
    rc=stream_upload(s,&p,fd,&st);fd=-1;
    lan_fs_begin_write();
    if(!rc&&(monitor_transfer(s)||still_named(f,path,&p)||!lan_fs_same_staged(&p.target,p.root,temp,&st)))rc=FTP_XFER_FAILED;
    if(!rc&&(space_credit(s,&p,p.dir,0)||
       lan_fs_publish_file(&f->stop,&p.target,p.root,temp,p.dir,p.leaf,&st,&published,&owns_temp)))rc=storage_error();
    if(!rc){(void)fsync(p.dir);(void)fsync(p.root);}
done:
    lan_fs_close(fd);
    if(owns_temp&&lan_fs_same_file(p.root,temp,node))(void)lan_fs_unlinkat(p.root,temp,0);
    if(prepared)lan_web_ftp_stored(f->web,entry,path->rel,rc?NULL:&published);
    if(w->writing){w->writing=0;atomic_store(&w->space_credit,0);atomic_fetch_sub(f->writers,1);}
    file_close(&p);lan_fs_end_write();return rc;
}
static void transfer_file(FtpSession *s,const char *arg,int receiving){
    FtpPath path;
    if(!import_leaf(s,arg,&path)){path_error(s);return;}
    if(s->passive<0||np_milliseconds()>=s->pasv_until){transfer_reply(s,FTP_XFER_NO_DATA);return;}
    if(receiving){transfer_reply(s,receive_file(s,&path));return;}
    FtpFile p;struct stat entry,opened;int rc=FTP_XFER_PATH,fd=-1;
    if(!resolve(s->ftp,&path,&p,1,0,0)&&!file_meta(&p,p.leaf,&entry)&&S_ISREG(entry.st_mode)){
        fd=lan_fs_openat(p.dir,p.leaf,O_RDONLY|FTP_FILE_FLAGS,0);
        if(fd>=0&&!fstat(fd,&opened)&&S_ISREG(opened.st_mode)&&opened.st_nlink==1&&opened.st_size>=0&&
           lan_fs_same_stamp(lan_fs_stamp(&entry),lan_fs_stamp(&opened),lan_fs_coarse_metadata(&p.target))){
            rc=open_data(s,1);if(!rc)rc=retrieve_data(s,fd,(uint64_t)opened.st_size);
        }
    }
    lan_fs_close(fd);file_close(&p);transfer_reply(s,rc);
}

enum {FTP_MKD,FTP_RMD,FTP_DELE,FTP_RNFR,FTP_RNTO};
static void mutate(FtpSession *s,const char *arg,int cmd,int had_source){
    FtpPath path;LanFtp *f=s->ftp;
    if(!import_leaf(s,arg,&path)){path_error(s);return;}
    if(cmd==FTP_RNTO&&!had_source){(void)reply(s,"503 Send RNFR first.\r\n");return;}
    if(cmd==FTP_RNTO&&path.slot!=s->rename_path.slot){path_error(s);return;}
    if(lock_mutation(s)){(void)reply(s,"450 Import is busy.\r\n");return;}
    if(cmd!=FTP_MKD&&cmd!=FTP_RNFR&&atomic_load(f->writers)){
        lan_fs_end_write();(void)reply(s,"450 Import is busy.\r\n");return;
    }
    FtpFile p,source={.mount=-1,.root=-1,.dir=-1};struct stat st,from;
    int top=!strchr(path.rel,'/'),rc=-1;
    if(!resolve(f,&path,&p,1,1,cmd==FTP_MKD&&top)&&!still_named(f,&path,&p)&&!stopped(f)){
        if(cmd==FTP_MKD){
            if(top&&!lan_fs_folder_ok(p.leaf))errno=EINVAL;
            else rc=lan_web_ftp_mkdir(f->web,&p.target,p.dir,p.leaf,path.rel);
        }else if(cmd==FTP_RNTO){
            if(!resolve(f,&s->rename_path,&source,1,1,0)&&same_dir(source.root,p.root)&&!still_named(f,&s->rename_path,&source)&&
               !file_meta(&source,source.leaf,&from)&&lan_fs_same(s->rename_node,lan_fs_node(&from))){
                if(top&&S_ISDIR(from.st_mode)&&!lan_fs_folder_ok(p.leaf))errno=EINVAL;
                else if(!lan_web_ftp_edit(f->web,&p.target,s->rename_path.rel,path.rel,0,NULL,NULL)){
                    rc=lan_fs_rename(&f->stop,source.dir,source.leaf,p.dir,p.leaf);
                    if(!rc){
                        int moved_dir=S_ISDIR(from.st_mode)&&!file_meta(&p,p.leaf,&st)&&S_ISDIR(st.st_mode);
                        (void)lan_web_ftp_edit(f->web,&p.target,s->rename_path.rel,path.rel,1,&from,moved_dir?&st:NULL);
                    }
                }
            }
        }else if(!file_meta(&p,p.leaf,&st)){
            if(cmd==FTP_RNFR){s->rename_path=path;s->rename_node=lan_fs_node(&st);s->rename_ready=1;rc=0;}
            else if((cmd==FTP_RMD&&S_ISDIR(st.st_mode))||(cmd==FTP_DELE&&S_ISREG(st.st_mode))){
                if(!stopped(f)&&!lan_web_ftp_edit(f->web,&p.target,path.rel,NULL,0,NULL,NULL)){
                    rc=lan_fs_unlinkat(p.dir,p.leaf,cmd==FTP_RMD?AT_REMOVEDIR:0);
                    if(!rc)(void)lan_web_ftp_edit(f->web,&p.target,path.rel,NULL,1,NULL,NULL);
                }
            }
            else errno=EINVAL;
        }
    }
    int e=errno;
    if(!rc&&cmd!=FTP_RNFR){(void)fsync(p.dir);if(source.dir>=0)(void)fsync(source.dir);}
    file_close(&source);file_close(&p);lan_fs_end_write();
    if(rc){
        if(e==ENOSPC||e==EDQUOT)(void)reply(s,"452 Insufficient storage space.\r\n");
        else if(e==E2BIG)(void)reply(s,"452 Import entry limit reached.\r\n");
        else path_error(s);
    }
    else if(cmd==FTP_RNFR)(void)reply(s,"350 Send RNTO.\r\n");
    else if(cmd==FTP_MKD){char text[FTP_PATH_MAX];if(!path_text(&path,text))(void)reply(s,"257 \"%s\" created.\r\n",text);}
    else (void)reply(s,"250 Operation complete.\r\n");
}
static void mlst(FtpSession *s,const char *arg){
    FtpPath path;char text[FTP_PATH_MAX],facts[64]="",stamp[15];struct stat st;int has_stat=0;
    if(parse_path(s,arg,1,&path)||path_text(&path,text)){path_error(s);return;}
    if(path.slot){
        FtpFile p;int rc=resolve(s->ftp,&path,&p,path.rel[0]!=0,0,0);
        if(!rc&&path.rel[0]){rc=file_meta(&p,p.leaf,&st);has_stat=!rc;}
        file_close(&p);if(rc){path_error(s);return;}
    }
    int dir=!has_stat||S_ISDIR(st.st_mode);size_t n=0;
    if(!dir){int k=snprintf(facts,sizeof(facts),"size=%llu;",(unsigned long long)st.st_size);if(k<0||(size_t)k>=sizeof(facts)){path_error(s);return;}n=(size_t)k;}
    if(!timestamp(has_stat?st.st_mtime:s->ftp->started,stamp))snprintf(facts+n,sizeof(facts)-n,"modify=%s;",stamp);
    (void)reply(s,"250-Listing\r\n type=%s;%s %s\r\n250 End.\r\n",dir?"dir":"file",facts,text);
}
static void dispatch(FtpSession *s){
    const char *arg=command_arg(s->line),*cmd=s->line;int source=s->rename_ready;s->rename_ready=0;
#define IS(name) (!strcasecmp(cmd,name))
    if(IS("QUIT")){(void)reply(s,"221 Goodbye.\r\n");s->dead=1;}
    else if(IS("USER")){
        if(s->logged){(void)reply(s,"503 Already signed in.\r\n");return;}
        s->user=!strcmp(arg,"ps5");(void)reply(s,"331 Pairing code required.\r\n");
    }else if(IS("PASS")){
        if(s->logged){(void)reply(s,"503 Already signed in.\r\n");return;}
        int result=lan_web_ftp_pair(s->ftp->web,arg,s->user);s->user=0;
        if(result==LAN_FTP_PAIR_OK){s->logged=1;(void)reply(s,"230 Signed in.\r\n");}
        else if(result==LAN_FTP_PAIR_LOCKED){(void)reply(s,"530 Pairing temporarily locked.\r\n");s->dead=1;}
        else (void)reply(s,"530 Sign-in failed.\r\n");
    }else if(IS("FEAT"))(void)reply(s,"211-Features\r\n EPSV\r\n MDTM\r\n MLST type*;size*;modify*;\r\n SIZE\r\n UTF8\r\n211 End.\r\n");
    else if(IS("SYST"))(void)reply(s,"215 UNIX Type: L8\r\n");
    else if(IS("OPTS")&&!strcasecmp(arg,"UTF8 ON"))(void)reply(s,"200 UTF-8 enabled.\r\n");
    else if(IS("AUTH")||IS("PBSZ")||IS("PROT"))(void)reply(s,"502 TLS unavailable.\r\n");
    else if(IS("PORT")||IS("EPRT"))(void)reply(s,"502 Active mode unavailable. Use PASV or EPSV.\r\n");
    else if(!s->logged)(void)reply(s,"530 Sign in first.\r\n");
    else if(IS("TYPE")){
        if(!strcasecmp(arg,"I")||!strcasecmp(arg,"L 8")||!strcasecmp(arg,"A")||!strcasecmp(arg,"A N"))
            (void)reply(s,"200 Type accepted. File bytes are unchanged.\r\n");
        else (void)reply(s,"504 Unsupported type.\r\n");
    }else if(IS("PWD")){char path[FTP_PATH_MAX];if(!path_text(&s->cwd,path))(void)reply(s,"257 \"%s\"\r\n",path);}
    else if(IS("CWD"))change_dir(s,arg,0);
    else if(IS("CDUP")){if(*arg)(void)reply(s,"501 CDUP takes no argument.\r\n");else change_dir(s,arg,1);}
    else if(IS("NOOP"))(void)reply(s,"200 OK.\r\n");
    else if(IS("PASV")||IS("EPSV"))passive(s,IS("EPSV"),arg);
    else if(IS("ABOR")){close_data(s);(void)reply(s,"225 No transfer in progress.\r\n");}
    else if(IS("LIST")||IS("MLSD")||IS("NLST"))list(s,arg,IS("MLSD")?FTP_MLSD:IS("NLST")?FTP_NLST:FTP_LIST);
    else if(IS("MLST"))mlst(s,arg);
    else if(IS("SIZE")||IS("MDTM"))metadata(s,arg,IS("SIZE"));
    else if(IS("RETR")||IS("STOR"))transfer_file(s,arg,IS("STOR"));
    else if(IS("MKD"))mutate(s,arg,FTP_MKD,source);
    else if(IS("RMD"))mutate(s,arg,FTP_RMD,source);
    else if(IS("DELE"))mutate(s,arg,FTP_DELE,source);
    else if(IS("RNFR"))mutate(s,arg,FTP_RNFR,source);
    else if(IS("RNTO"))mutate(s,arg,FTP_RNTO,source);
    else (void)reply(s,"502 Command unavailable.\r\n");
#undef IS
}
static void *session(void *arg){
    FtpWorker *w=arg;LanFtp *f=w->ftp;
    uint64_t now=np_milliseconds();
    FtpSession s={.ftp=f,.worker=w,.control=w->control,.passive=-1,.data=-1,.peer=w->peer,.born=now,.last=now};
    np_oob_inline(s.control);
    (void)reply(&s,"220 PS5 PC Game Launcher FTP.\r\n");
    while(alive(&s)){
        now=np_milliseconds();
        if((!s.logged&&now-s.born>=FTP_AUTH_MS)||now-s.last>=f->idle_ms){(void)reply(&s,"421 Session expired.\r\n");break;}
        if(s.passive>=0&&now>=s.pasv_until)close_data(&s);
        int rc=command_read(&s);
        if(rc<0){command_error(&s,rc);break;}
        if(!rc){usleep(FTP_POLL_US);continue;}
        dispatch(&s);s.last=np_milliseconds();wipe(s.line,sizeof(s.line));
    }
    close_data(&s);np_close(s.control);wipe(&s,sizeof(s));atomic_store(&w->done,1);return NULL;
}
static int ftp_thread(pthread_t *thread,void *(*fn)(void *),void *arg){
    pthread_attr_t at;int rc=pthread_attr_init(&at);
    if(!rc){rc=pthread_attr_setstacksize(&at,128u*1024u);if(!rc)rc=pthread_create(thread,&at,fn,arg);pthread_attr_destroy(&at);}
    return rc;
}
static void *run(void *arg){
    LanFtp *f=arg;
    storage_targets_locations(&f->targets);
    while(!atomic_load(f->ready)&&!stopped(f))usleep(FTP_POLL_US);
    while(!stopped(f)){
        uint32_t peer=0;int fd=np_accept_timeout(f->listener,20,&peer,&f->stop);
        if(fd<0){
            if(errno==EAGAIN||errno==EPROTO)continue;
            if(errno!=ECANCELED)atomic_store(&f->error,errno?errno:EIO);
            break;
        }
        if(peer>>8!=f->anchor>>8||stopped(f)){np_close(fd);continue;}
        FtpWorker *slot=NULL;
        for(unsigned i=0;i<LAN_FTP_SESSIONS;++i){FtpWorker *w=&f->workers[i];
            if(w->running&&atomic_load(&w->done)){pthread_join(w->thread,NULL);w->running=0;}
            if(!slot&&!w->running)slot=w;
        }
        if(slot){
            slot->control=fd;slot->peer=peer;atomic_store(&slot->done,0);
            if(!ftp_thread(&slot->thread,session,slot)){slot->running=1;continue;}
        }
        const char busy[]="421 FTP sessions busy.\r\n";
        (void)np_send(fd,(const unsigned char *)busy,sizeof(busy)-1);np_close(fd);
    }
    np_close(f->listener);atomic_store(&f->stop,1);
    for(unsigned i=0;i<LAN_FTP_SESSIONS;++i)if(f->workers[i].running)pthread_join(f->workers[i].thread,NULL);
    atomic_store(&f->finished,1);return NULL;
}
LanFtp *lan_ftp_start(const LanFtpConfig *c){
    struct in_addr ip;
    if(!c||!c->web||!c->ready||!c->writers||!c->ip||inet_pton(AF_INET,c->ip,&ip)!=1||!ip.s_addr||!c->first_port||
       c->first_port>65536u-LAN_FTP_PORTS-LAN_FTP_DATA_PORTS){errno=EINVAL;return NULL;}
    LanFtp *f=memory_calloc(1,sizeof(*f));if(!f){errno=ENOMEM;return NULL;}
    f->buf=memory_alloc(LAN_FTP_SESSIONS*FTP_BUFFER);if(!f->buf){memory_free(f);errno=ENOMEM;return NULL;}
    atomic_init(&f->stop,0);atomic_init(&f->error,0);atomic_init(&f->finished,0);atomic_init(&f->next_data,0);
    f->listener=-1;f->anchor=c->anchor;f->slack=c->slack;f->ready=c->ready;f->writers=c->writers;f->web=c->web;
    for(unsigned i=0;i<LAN_FTP_SESSIONS;++i){FtpWorker *w=&f->workers[i];
        w->ftp=f;w->buf=f->buf+i*FTP_BUFFER;atomic_init(&w->done,0);atomic_init(&w->space_credit,0);
    }
    f->ip_number=ntohl(ip.s_addr);snprintf(f->ip,sizeof(f->ip),"%s",c->ip);
    snprintf(f->internal_parent,sizeof(f->internal_parent),"%s",c->internal_parent?c->internal_parent:"");
    snprintf(f->local_dir,sizeof(f->local_dir),"%s",c->local_dir?c->local_dir:"");
    f->data_first=c->first_port+LAN_FTP_PORTS;f->started=time(NULL);
    f->rate_ms=FTP_RATE_MS;f->idle_ms=FTP_IDLE_MS;f->data_ms=FTP_DATA_IDLE_MS;
#ifdef LAN_WEB_TEST
    if(test_rate_ms)f->rate_ms=test_rate_ms;if(test_idle_ms)f->idle_ms=test_idle_ms;if(test_data_ms)f->data_ms=test_data_ms;
#endif
    int error=EADDRINUSE;
    for(unsigned i=0;i<LAN_FTP_PORTS;++i){
        unsigned port=c->first_port+i;f->listener=np_listen_tcp(f->ip,port,LAN_FTP_SESSIONS);
        if(f->listener>=0){f->port=port;break;}
        if(errno!=EADDRINUSE){error=errno?errno:EIO;break;}
    }
    if(f->listener>=0){
        int rc=ftp_thread(&f->thread,run,f);
        if(!rc)return f;error=rc;np_close(f->listener);
    }
    memory_free(f->buf);memory_free(f);errno=error;return NULL;
}
void lan_ftp_stats(LanFtp *f,LanFtpStats *out){
    *out=(LanFtpStats){0};
    if(f){out->port=f->port;out->error=atomic_load(&f->error);out->uploading=atomic_load(f->writers);out->finished=atomic_load(&f->finished);}
}
void lan_ftp_request_stop(LanFtp *f){if(f)atomic_store(&f->stop,1);}
void lan_ftp_stop(LanFtp *f){
    if(!f)return;lan_ftp_request_stop(f);pthread_join(f->thread,NULL);memory_free(f->buf);memory_free(f);
}
