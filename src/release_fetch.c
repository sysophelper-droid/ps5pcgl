/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(install): GitHub release assets: HTTPS GET with redirects, resumable SHA-256 checked download, confined zip extraction | Zasoby wydań GitHub: HTTPS z przekierowaniami, wznawiane pobieranie z kontrolą SHA-256, bezpieczne rozpakowanie zipa */
#include "release_fetch.h"
#include "release_zip.h"
#include "app_paths.h"
#include "memory_budget.h"
#include "net_platform.h"
#include "runtime_prospero.h"
#include "steam_transport.h"
#include "../third_party/miniz/miniz_tinfl.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define IO_BUFFER (256u*1024u)
#define HEADER_MAX 16384u
#define CONNECT_MS 15000u
#define IDLE_MS 30000u
#define NET_RETRIES 3
#define GET_LIMIT_MAX (8u*1024u*1024u)
#define PATH_MAX_RF 1024
#define NAME_MAX_RF RELEASE_ZIP_NAME_MAX
#define CD_MAX (64u*1024u*1024u)
#define ENTRIES_MAX 65536u
#define SPACE_MARGIN (16ull*1024u*1024u)
#define GAME_SYNC_MIN (4u*1024u*1024u)
#define PROGRESS_STEP (1u<<20)
#define SYNC_STEP (32ull*1024u*1024u)

/* Slow servers: the whole response head within HEAD_MS; at least FLOOR_BYTES of body in every WINDOW_MS. */
static unsigned head_ms=30000u,window_ms=60000u,floor_bytes=64u*1024u;
#ifdef RELEASE_FETCH_TEST
void release_fetch_test_timing(unsigned head,unsigned window,unsigned floor){head_ms=head;window_ms=window;floor_bytes=floor;}
static char test_ip[16];static unsigned test_port;
void release_fetch_test_override(const char *ip,unsigned port){test_ip[0]=0;test_port=0;if(ip&&strlen(ip)<sizeof(test_ip)){strcpy(test_ip,ip);test_port=port;}}
#else
void release_fetch_test_override(const char *ip,unsigned port){(void)ip;(void)port;}
#endif
void release_fetch_free(void *p){memory_free(p);}

/* ---- hosts and URLs ------------------------------------------------------------------ */
static int host_chars(const char *h,size_t n){if(!n||n>253)return 0;for(size_t i=0;i<n;++i)if(!((h[i]>='a'&&h[i]<='z')||(h[i]>='0'&&h[i]<='9')||h[i]=='.'||h[i]=='-'))return 0;return h[0]!='.'&&h[n-1]!='.'&&!strstr(h,"..");}
/* Exactly GitHub's release hosts: the site, its API and the asset CDN the release download redirects to. */
static int host_allowed(const char *h)
{
    static const char *const hosts[]={RELEASE_FETCH_HOST,RELEASE_FETCH_API_HOST,"objects.githubusercontent.com",
                                      "release-assets.githubusercontent.com","codeload.github.com"};
    if(!h||!host_chars(h,strlen(h)))return 0;
    for(unsigned i=0;i<sizeof(hosts)/sizeof(hosts[0]);++i)if(!strcmp(h,hosts[i]))return 1;
    return 0;
}
static int path_ok(const char *p){size_t n=p?strlen(p):0;if(!n||n>=RELEASE_FETCH_URL_MAX||p[0]!='/'||(n>1&&p[1]=='/'))return 0;for(size_t i=0;i<n;++i)if(p[i]<0x21||p[i]>0x7e)return 0;return 1;}
/* Location: https://<allowed host>[/path] or an absolute path on the same host. */
static int location_parse(const char *v,char host[256],char path[RELEASE_FETCH_URL_MAX])
{
    if(!strncmp(v,"https://",8)) {
        const char *h=v+8;size_t n=strcspn(h,"/?#");
        if(!n||n>=256)return RELEASE_FETCH_E_REDIRECT;
        char next[256];memcpy(next,h,n);next[n]=0;
        for(size_t i=0;i<n;++i)if(next[i]>='A'&&next[i]<='Z')next[i]=(char)(next[i]-'A'+'a');
        if(!host_allowed(next))return RELEASE_FETCH_E_REDIRECT;
        const char *rest=h+n;int keep=(int)strcspn(rest,"#");      /* a #fragment is never sent */
        if(keep>(int)RELEASE_FETCH_URL_MAX)return RELEASE_FETCH_E_REDIRECT;
        int w=*rest=='/'?snprintf(path,RELEASE_FETCH_URL_MAX,"%.*s",keep,rest):snprintf(path,RELEASE_FETCH_URL_MAX,"/%.*s",keep,rest);
        if(w<0||w>=(int)RELEASE_FETCH_URL_MAX||!path_ok(path))return RELEASE_FETCH_E_REDIRECT;
        strcpy(host,next);return 0;
    }
    if(v[0]=='/'&&v[1]!='/'){
        size_t keep=strcspn(v,"#");if(keep>=RELEASE_FETCH_URL_MAX)return RELEASE_FETCH_E_REDIRECT;
        memcpy(path,v,keep);path[keep]=0;return path_ok(path)?0:RELEASE_FETCH_E_REDIRECT;
    }
    return RELEASE_FETCH_E_REDIRECT;
}
static int hex_digest(const char *hex,unsigned char out[32])
{
    if(!hex||strlen(hex)!=64)return -1;
    for(unsigned i=0;i<64;++i){char c=hex[i];int v=c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1;if(v<0)return -1;if(i&1)out[i/2]=(unsigned char)(out[i/2]|v);else out[i/2]=(unsigned char)(v<<4);}
    return 0;
}

/* ---- connection: TLS (app) or plain sockets (host harness only) ------------------------ */
typedef struct {SteamTLS *tls;int fd;atomic_int *cancel;size_t at,end;unsigned char buf[HEADER_MAX];} Conn;
static void conn_close(Conn *c){if(!c)return;if(c->tls)steam_tls_destroy(c->tls);if(c->fd>=0)np_close(c->fd);memory_free(c);}
static int map_io(int rc){return rc==STEAM_IO_CANCELLED?RELEASE_FETCH_E_CANCELLED:RELEASE_FETCH_E_NET;}
static int conn_open(const char *host,atomic_int *cancel,Conn **out)
{
    Conn *c=memory_calloc(1,sizeof(*c));if(!c)return RELEASE_FETCH_E_MEMORY;
    c->fd=-1;c->cancel=cancel;uint64_t deadline=np_milliseconds()+CONNECT_MS;
#ifdef RELEASE_FETCH_TEST
    if(test_ip[0]) {
        c->fd=np_socket(0);
        if(c->fd<0||np_nonblock(c->fd)||(np_connect(c->fd,test_ip,test_port)<0&&!np_retry_error(np_error()))){conn_close(c);return RELEASE_FETCH_E_NET;}
        for(int r;(r=np_connected(c->fd))!=1;){
            if(r<0||np_milliseconds()>=deadline){conn_close(c);return RELEASE_FETCH_E_NET;}
            if(atomic_load(cancel)){conn_close(c);return RELEASE_FETCH_E_CANCELLED;}
            usleep(1000);
        }
        *out=c;return 0;
    }
#endif
    if(!(c->tls=steam_tls_create(cancel))){conn_close(c);return RELEASE_FETCH_E_MEMORY;}
    int rc=steam_tls_open(c->tls,host,443,deadline);
    if(rc){conn_close(c);return map_io(rc);}
    *out=c;return 0;
}
/* >0 bytes, 0 end of stream, <0 RELEASE_FETCH_E_*. Waits at most IDLE_MS without data. */
static int conn_raw(Conn *c,void *p,size_t n)
{
    uint64_t deadline=np_milliseconds()+IDLE_MS;if(n>(1u<<30))n=1u<<30;
    if(c->tls){int rc=steam_tls_read(c->tls,p,n,deadline);return rc<0?map_io(rc):rc;}
    for(;;){
        if(atomic_load(c->cancel))return RELEASE_FETCH_E_CANCELLED;
        int rc=np_recv(c->fd,p,n);if(rc>=0)return rc;
        if(!np_retry_error(np_error())||np_milliseconds()>=deadline)return RELEASE_FETCH_E_NET;
        usleep(1000);
    }
}
static int conn_write(Conn *c,const void *p,size_t n)
{
    if(c->tls){int rc=steam_tls_write(c->tls,p,n,np_milliseconds()+IDLE_MS);return rc?map_io(rc):0;}
    const unsigned char *b=p;uint64_t deadline=np_milliseconds()+IDLE_MS;
    while(n){
        if(atomic_load(c->cancel))return RELEASE_FETCH_E_CANCELLED;
        int rc=np_send(c->fd,b,n);
        if(rc>0){b+=rc;n-=(size_t)rc;continue;}
        if(rc<0&&np_retry_error(np_error())&&np_milliseconds()<deadline){usleep(1000);continue;}
        return RELEASE_FETCH_E_NET;
    }
    return 0;
}
static int conn_read(Conn *c,void *p,size_t n)
{
    if(c->at<c->end){size_t k=c->end-c->at;if(k>n)k=n;memcpy(p,c->buf+c->at,k);c->at+=k;return (int)k;}
    return conn_raw(c,p,n);
}
static int conn_byte(Conn *c,char *out)
{
    if(c->at>=c->end){int rc=conn_raw(c,c->buf,sizeof(c->buf));if(rc<=0)return rc?rc:RELEASE_FETCH_E_NET;c->at=0;c->end=(size_t)rc;}
    *out=(char)c->buf[c->at++];return 0;
}
static int conn_line(Conn *c,char *out,size_t cap)
{
    size_t n=0;
    for(;;){char ch;int rc=conn_byte(c,&ch);if(rc)return rc;if(n+1>=cap)return RELEASE_FETCH_E_HTTP;out[n++]=ch;if(n>=2&&out[n-2]=='\r'&&out[n-1]=='\n'){out[n-2]=0;return 0;}}
}

/* ---- HTTP/1.1 response ------------------------------------------------------------------ */
typedef struct {
    int status,chunked,has_length,has_range,mode;    /* mode: 0 Content-Length, 1 chunked, 2 until close */
    uint64_t length,range_start,range_total,left;int chunk_done,chunk_crlf;
    char location[RELEASE_FETCH_URL_MAX];
} Resp;
/* Value of a header (case-insensitive name); 1 found, 0 absent, -1 duplicate or too long. */
static int header_value(const char *h,const char *key,char *out,size_t cap)
{
    const char *p=strstr(h,"\r\n");int found=0;size_t k=strlen(key);if(!p)return -1;p+=2;
    while(*p&&strncmp(p,"\r\n",2)){
        const char *end=strstr(p,"\r\n");if(!end)return -1;
        if((size_t)(end-p)>k&&p[k]==':'&&!strncasecmp(p,key,k)){
            if(found++)return -1;
            const char *v=p+k+1;while(v<end&&(*v==' '||*v=='\t'))++v;
            size_t n=(size_t)(end-v);while(n&&(v[n-1]==' '||v[n-1]=='\t'))--n;
            if(n>=cap)return -1;memcpy(out,v,n);out[n]=0;
        }
        p=end+2;
    }
    return found;
}
static int u64_text(const char *s,const char **end,uint64_t *out)
{
    uint64_t v=0;const char *p=s;
    while(*p>='0'&&*p<='9'){if(v>(UINT64_MAX-9)/10)return -1;v=v*10+(uint64_t)(*p++-'0');}
    if(p==s)return -1;*out=v;if(end)*end=p;else if(*p)return -1;return 0;
}
static int response_read(Conn *c,Resp *r)
{
    char *h=memory_alloc(HEADER_MAX+1);if(!h)return RELEASE_FETCH_E_MEMORY;
    size_t n=0;int rc=0;char value[128],te_value[64];
    uint64_t deadline=np_milliseconds()+head_ms;
    for(unsigned interim=0;;++interim){
        n=0;
        for(;;){
            if(n>=HEADER_MAX){rc=RELEASE_FETCH_E_HTTP;goto done;}
            if(np_milliseconds()>deadline){rc=RELEASE_FETCH_E_NET;goto done;}
            if((rc=conn_byte(c,h+n)))goto done;
            ++n;if(n>=4&&!memcmp(h+n-4,"\r\n\r\n",4))break;
        }
        h[n]=0;
        if(strncmp(h,"HTTP/1.",7)||sscanf(h+7,"%*1[01] %3d",&r->status)!=1||r->status<100||r->status>599){r->status=0;rc=RELEASE_FETCH_E_HTTP;goto done;}
        if(r->status>=200)break;
        /* 1xx interim responses (100 Continue, 103 Early Hints) precede the real one; 101 is never asked for. */
        if(r->status==101||interim>=8){rc=RELEASE_FETCH_E_HTTP;goto done;}
    }
    int has=header_value(h,"Location",r->location,sizeof(r->location));if(has<0){rc=RELEASE_FETCH_E_REDIRECT;goto done;}
    if(!has)r->location[0]=0;
    int len=header_value(h,"Content-Length",value,sizeof(value)),te=header_value(h,"Transfer-Encoding",te_value,sizeof(te_value));
    if(len<0||te<0||(len&&te)||(te&&strcasecmp(te_value,"chunked"))){rc=RELEASE_FETCH_E_HTTP;goto done;}
    if(len&&u64_text(value,NULL,&r->length)){rc=RELEASE_FETCH_E_HTTP;goto done;}
    r->has_length=len;r->chunked=te;r->mode=len?0:te?1:2;r->left=r->length;
    /* Content-Range matters only for 206 (a 416 carries "bytes *\/<size>", which needs no parsing). */
    int range=r->status==206?header_value(h,"Content-Range",value,sizeof(value)):0;if(range<0){rc=RELEASE_FETCH_E_HTTP;goto done;}
    if(range) {
        /* bytes <start>-<end>/<total|*> */
        const char *p=value,*e;uint64_t last;
        if(strncasecmp(p,"bytes ",6)||u64_text(p+6,&e,&r->range_start)||*e!='-'||u64_text(e+1,&e,&last)||*e!='/'||last<r->range_start){rc=RELEASE_FETCH_E_HTTP;goto done;}
        if(!strcmp(e+1,"*"))r->range_total=0;else if(u64_text(e+1,NULL,&r->range_total)||r->range_total<=last){rc=RELEASE_FETCH_E_HTTP;goto done;}
        if(r->has_length&&r->length!=last-r->range_start+1){rc=RELEASE_FETCH_E_HTTP;goto done;}
        r->has_range=1;
    }
done:
    memory_free(h);return rc;
}
/* Body bytes: >0, 0 at the end, <0 RELEASE_FETCH_E_*. */
static int body_read(Conn *c,Resp *r,void *p,size_t n)
{
    if(r->mode==2){int rc=conn_read(c,p,n);return rc;}
    if(r->mode==1) {
        char line[128];
        if(r->chunk_crlf&&!r->left){if(conn_line(c,line,sizeof(line))||line[0])return RELEASE_FETCH_E_HTTP;r->chunk_crlf=0;}
        if(!r->left) {
            if(r->chunk_done)return 0;
            int rc=conn_line(c,line,sizeof(line));if(rc)return rc;
            /* Strictly 1..15 hex digits, then nothing or an extension (no sign, spaces or 0x). */
            unsigned long long size=0;size_t d=0;
            for(;d<15;++d){char ch=line[d];int v=ch>='0'&&ch<='9'?ch-'0':ch>='a'&&ch<='f'?ch-'a'+10:ch>='A'&&ch<='F'?ch-'A'+10:-1;if(v<0)break;size=size*16+(unsigned)v;}
            if(!d||(line[d]&&line[d]!=';'))return RELEASE_FETCH_E_HTTP;
            if(!size){for(unsigned t=0;;++t){if(t>32)return RELEASE_FETCH_E_HTTP;if((rc=conn_line(c,line,sizeof(line))))return rc;if(!line[0])break;}r->chunk_done=1;return 0;}
            r->left=size;r->chunk_crlf=1;
        }
    }
    if(!r->left)return 0;
    if(n>r->left)n=(size_t)r->left;
    int rc=conn_read(c,p,n);if(!rc)return RELEASE_FETCH_E_NET;   /* closed before the announced end */
    if(rc>0)r->left-=(uint64_t)rc;
    return rc;
}
static int redirect_status(int s){return s==301||s==302||s==303||s==307||s==308;}
/* GET with redirects (only to allowed hosts); *out is the connection positioned at the body. */
static int open_url(const char *host0,const char *path0,const char *accept,uint64_t from,atomic_int *cancel,Conn **out,Resp *r,int *status)
{
    char host[256],path[RELEASE_FETCH_URL_MAX];
    if(!host_allowed(host0)||!path_ok(path0))return RELEASE_FETCH_E_ARG;
    snprintf(host,sizeof(host),"%s",host0);snprintf(path,sizeof(path),"%s",path0);
    char *request=memory_alloc(RELEASE_FETCH_URL_MAX+768);if(!request)return RELEASE_FETCH_E_MEMORY;
    int rc=0;
    for(unsigned hop=0;;++hop){
        Conn *c=NULL;memset(r,0,sizeof(*r));
        if(atomic_load(cancel)){rc=RELEASE_FETCH_E_CANCELLED;break;}
        if((rc=conn_open(host,cancel,&c)))break;
        char range[48]="";if(from)snprintf(range,sizeof(range),"Range: bytes=%llu-\r\n",(unsigned long long)from);
        int n=snprintf(request,RELEASE_FETCH_URL_MAX+768,"GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: ps5pcgl\r\nAccept: %s\r\n"
                       "Accept-Encoding: identity\r\n%sConnection: close\r\n\r\n",path,host,accept,range);
        if(n<0||n>=(int)(RELEASE_FETCH_URL_MAX+768)){conn_close(c);rc=RELEASE_FETCH_E_ARG;break;}
        if((rc=conn_write(c,request,(size_t)n))||(rc=response_read(c,r))){if(status&&r->status)*status=r->status;conn_close(c);break;}
        if(status)*status=r->status;
        if(!redirect_status(r->status)){*out=c;break;}
        conn_close(c);
        if(hop>=RELEASE_FETCH_MAX_REDIRECTS||!r->location[0]){rc=RELEASE_FETCH_E_REDIRECT;break;}
        if((rc=location_parse(r->location,host,path)))break;
    }
    memory_free(request);return rc;
}

int release_fetch_get(const char *host,const char *path,size_t limit,atomic_int *cancel,char **body,size_t *length,int *status)
{
    atomic_int none;atomic_init(&none,0);if(!cancel)cancel=&none;
    if(status)*status=0;
    if(!body||!length||!limit||limit>GET_LIMIT_MAX)return RELEASE_FETCH_E_ARG;
    *body=NULL;*length=0;
    Conn *c=NULL;Resp *r=memory_calloc(1,sizeof(*r));if(!r)return RELEASE_FETCH_E_MEMORY;
    const char *accept=host&&!strcmp(host,RELEASE_FETCH_API_HOST)?"application/vnd.github+json":"*/*";
    int rc=open_url(host,path,accept,0,cancel,&c,r,status);
    if(rc){memory_free(r);return rc;}
    char *out=NULL;size_t used=0;
    if(r->status!=200){rc=RELEASE_FETCH_E_HTTP;goto done;}
    if(r->has_length&&r->length>limit){rc=RELEASE_FETCH_E_SIZE;goto done;}
    if(!(out=memory_alloc((r->has_length?(size_t)r->length:limit)+1))){rc=RELEASE_FETCH_E_MEMORY;goto done;}
    for(;;){
        size_t room=(r->has_length?(size_t)r->length:limit)-used;
        if(!room){char extra;int k=body_read(c,r,&extra,1);if(k<0){rc=k;goto done;}if(k){rc=RELEASE_FETCH_E_SIZE;goto done;}break;}
        int k=body_read(c,r,out+used,room);if(k<0){rc=k;goto done;}if(!k)break;used+=(size_t)k;
    }
    out[used]=0;*body=out;*length=used;out=NULL;
done:
    memory_free(out);memory_free(r);conn_close(c);return rc;
}

/* ---- files ----------------------------------------------------------------------------------- */
static int write_full(int fd,const void *p,size_t n){const unsigned char *b=p;while(n){ssize_t w=write(fd,b,n);if(w<0&&errno==EINTR)continue;if(w<=0)return -1;b+=w;n-=(size_t)w;}return 0;}
static int fsync_dir_of(const char *path)
{
    char dir[PATH_MAX_RF];size_t n=strlen(path);if(n>=sizeof(dir))return -1;memcpy(dir,path,n+1);
    char *s=strrchr(dir,'/');if(!s)return -1;if(s==dir)s[1]=0;else *s=0;
    int fd=open(dir,O_RDONLY);if(fd<0)return -1;
    /* Some file systems refuse fsync on a directory: not an error worth failing a finished download for. */
    if(fsync(fd)&&errno!=EINVAL&&errno!=ENOTSUP&&errno!=EBADF){int e=errno;close(fd);errno=e;return -1;}
    close(fd);return 0;
}
int release_fetch_space(const char *path,uint64_t need)
{
    uint64_t free_bytes=0;
    if(!path||path[0]!='/')return RELEASE_FETCH_E_ARG;
    if(app_paths_free_bytes(path,&free_bytes))return RELEASE_FETCH_E_IO;
    if(!strncmp(path,"/data/",6))free_bytes=free_bytes>APP_PATHS_CONSOLE_RESERVE?free_bytes-APP_PATHS_CONSOLE_RESERVE:0;
    return free_bytes<need||free_bytes-need<SPACE_MARGIN?RELEASE_FETCH_E_SPACE:0;
}
/* SHA-256 of the first size bytes of fd. */
static int hash_prefix(int fd,uint64_t size,unsigned char *buffer,RuntimeSha256 *h)
{
    runtime_sha256_init(h);uint64_t at=0;
    while(at<size){size_t want=size-at>IO_BUFFER?IO_BUFFER:(size_t)(size-at);ssize_t r=pread(fd,buffer,want,(off_t)at);if(r<0&&errno==EINTR)continue;if(r<=0)return -1;runtime_sha256_update(h,buffer,(size_t)r);at+=(uint64_t)r;}
    return 0;
}
static void report(ReleaseFetchProgress progress,void *ctx,uint64_t done,uint64_t total,uint64_t *last,int force)
{if(progress&&(force||done-*last>=PROGRESS_STEP||done<*last)){*last=done;progress(ctx,done,total);}}

int release_fetch_download(const char *host,const char *path,const char *dest_path,uint64_t expected_size,
                           const char sha256_hex[65],atomic_int *cancel,ReleaseFetchProgress progress,void *ctx,int *status)
{
    atomic_int none;atomic_init(&none,0);if(!cancel)cancel=&none;
    if(status)*status=0;
    unsigned char want[32],got[32];char part[PATH_MAX_RF];struct stat st;
    if(!host_allowed(host)||!path_ok(path)||!dest_path||dest_path[0]!='/'||hex_digest(sha256_hex,want)||
       snprintf(part,sizeof(part),"%s.part",dest_path)>=(int)sizeof(part))return RELEASE_FETCH_E_ARG;
    unsigned char *buffer=memory_alloc(IO_BUFFER);if(!buffer)return RELEASE_FETCH_E_MEMORY;
    int fd=-1,rc=0,restarted=0,kept=0;RuntimeSha256 h;uint64_t have=0,last=0,total=expected_size,unsynced=0;
    /* Already complete (a crash after the rename): checked again, never trusted by its name. */
    if(!lstat(dest_path,&st)&&S_ISREG(st.st_mode)&&st.st_nlink==1&&(!expected_size||(uint64_t)st.st_size==expected_size)) {
        int in=open(dest_path,O_RDONLY|O_NOFOLLOW);
        if(in>=0){int ok=!hash_prefix(in,(uint64_t)st.st_size,buffer,&h);close(in);if(ok){runtime_sha256_final(&h,got);if(!memcmp(got,want,32)){report(progress,ctx,(uint64_t)st.st_size,(uint64_t)st.st_size,&last,1);goto out;}}}
    }
    if(!lstat(dest_path,&st)&&unlink(dest_path)&&errno!=ENOENT){rc=RELEASE_FETCH_E_IO;goto out;}
    fd=open(part,O_RDWR|O_CREAT|O_NOFOLLOW,0644);
    if(fd>=0&&!fstat(fd,&st)&&S_ISREG(st.st_mode)&&st.st_nlink!=1){
        /* A hard link to something else: never written through. Dropped, and a new part made. */
        close(fd);fd=-1;
        if(unlink(part)){rc=RELEASE_FETCH_E_IO;goto out;}
        fd=open(part,O_RDWR|O_CREAT|O_EXCL|O_NOFOLLOW,0644);
    }
    if(fd<0||fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_nlink!=1){rc=RELEASE_FETCH_E_IO;goto out;}
    have=(uint64_t)st.st_size;
    if(expected_size&&have>expected_size){if(ftruncate(fd,0)){rc=RELEASE_FETCH_E_IO;goto out;}have=0;}
    for(int attempt=0;;++attempt){
        rc=0;
        if(hash_prefix(fd,have,buffer,&h)){rc=RELEASE_FETCH_E_IO;goto out;}
        if(have)kept=1;                                        /* bytes from an earlier connection or run */
        if(!expected_size||have<expected_size){
            if(expected_size&&(rc=release_fetch_space(dest_path,expected_size-have)))goto out;
            Conn *c=NULL;Resp r;
            rc=open_url(host,path,"application/octet-stream",have,cancel,&c,&r,status);
            if(rc==RELEASE_FETCH_E_NET&&attempt<NET_RETRIES){usleep(200000u*(unsigned)(attempt+1));continue;}
            if(rc)goto out;
            /* 416: the server finds the part longer than the file; it starts over once. */
            if(r.status==416&&have&&!restarted){conn_close(c);if(ftruncate(fd,0)){rc=RELEASE_FETCH_E_IO;goto out;}have=0;kept=0;restarted=1;continue;}
            if(r.status==200){
                if(have){if(ftruncate(fd,0)){conn_close(c);rc=RELEASE_FETCH_E_IO;goto out;}have=0;kept=0;runtime_sha256_init(&h);}
                if(r.has_length&&!total)total=r.length;
                if(r.has_length&&expected_size&&r.length!=expected_size){conn_close(c);rc=RELEASE_FETCH_E_SIZE;goto out;}
            } else if(r.status==206&&have&&r.has_range&&r.range_start==have) {
                if(r.range_total&&expected_size&&r.range_total!=expected_size){conn_close(c);rc=RELEASE_FETCH_E_SIZE;goto out;}
                if(r.range_total&&!total)total=r.range_total;
            } else {conn_close(c);rc=RELEASE_FETCH_E_HTTP;goto out;}
            if(!expected_size&&total&&(rc=release_fetch_space(dest_path,total-have))){conn_close(c);goto out;}
            if(lseek(fd,(off_t)have,SEEK_SET)<0){conn_close(c);rc=RELEASE_FETCH_E_IO;goto out;}
            uint64_t before=have,limit=total?total:UINT64_MAX,window_at=np_milliseconds(),window_from=have;
            report(progress,ctx,have,total,&last,1);
            for(;;){
                if(atomic_load(cancel)){rc=RELEASE_FETCH_E_CANCELLED;break;}
                uint64_t now=np_milliseconds();
                if(now-window_at>=window_ms){                 /* a trickle is a dead link: the part stays for a resume */
                    if(have-window_from<floor_bytes){rc=RELEASE_FETCH_E_NET;break;}
                    window_at=now;window_from=have;
                }
                int k=body_read(c,&r,buffer,IO_BUFFER);
                if(k<0){rc=k;break;}
                if(!k)break;
                if((uint64_t)k>limit-have){rc=RELEASE_FETCH_E_SIZE;break;}
                if(write_full(fd,buffer,(size_t)k)){rc=errno==ENOSPC?RELEASE_FETCH_E_SPACE:RELEASE_FETCH_E_IO;break;}
                runtime_sha256_update(&h,buffer,(size_t)k);have+=(uint64_t)k;unsynced+=(uint64_t)k;
                if(unsynced>=SYNC_STEP){(void)fsync(fd);unsynced=0;}  /* a power cut loses at most this much of the part */
                report(progress,ctx,have,total,&last,0);
            }
            conn_close(c);
            /* A body that ended before the announced size (e.g. a short 206) resumes like a dropped connection. */
            if(!rc&&total&&have<total)rc=RELEASE_FETCH_E_NET;
            if(rc==RELEASE_FETCH_E_NET&&attempt<NET_RETRIES){(void)fsync(fd);if(have==before)usleep(200000u*(unsigned)(attempt+1));continue;}
            if(rc==RELEASE_FETCH_E_SIZE){close(fd);fd=-1;unlink(part);goto out;}
            if(rc){(void)fsync(fd);goto out;}                   /* the part stays for a later resume */
        }
        report(progress,ctx,have,total,&last,1);
        if(expected_size&&have!=expected_size){rc=RELEASE_FETCH_E_SIZE;close(fd);fd=-1;unlink(part);goto out;}
        runtime_sha256_final(&h,got);
        if(!memcmp(got,want,32))break;
        /* Kept bytes may be garbage (a power cut on UFS): once more from zero before giving up. */
        if(kept&&!restarted){if(ftruncate(fd,0)){rc=RELEASE_FETCH_E_IO;goto out;}have=0;kept=0;restarted=1;total=expected_size;continue;}
        rc=RELEASE_FETCH_E_DIGEST;close(fd);fd=-1;unlink(part);goto out;
    }
    if(fsync(fd)){rc=RELEASE_FETCH_E_IO;goto out;}
    /* What is on disk, not what passed through memory: one regular file of exactly that size and digest. */
    if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_nlink!=1||(uint64_t)st.st_size!=have||hash_prefix(fd,have,buffer,&h)){rc=RELEASE_FETCH_E_IO;goto out;}
    runtime_sha256_final(&h,got);
    if(memcmp(got,want,32)){rc=RELEASE_FETCH_E_DIGEST;close(fd);fd=-1;unlink(part);goto out;}
    close(fd);fd=-1;
    if(rename(part,dest_path)){rc=RELEASE_FETCH_E_IO;goto out;}
    (void)fsync_dir_of(dest_path);                              /* the file itself is synced; the directory entry is best effort */
out:
    if(fd>=0)close(fd);
    memory_free(buffer);return rc;
}

/* ---- zip ------------------------------------------------------------------------------------------ */
static uint16_t le16(const unsigned char *p){return (uint16_t)(p[0]|p[1]<<8);}
static uint32_t le32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static uint64_t le64(const unsigned char *p){return (uint64_t)le32(p)|(uint64_t)le32(p+4)<<32;}
static int read_at(int fd,void *p,size_t n,uint64_t at)
{unsigned char *b=p;while(n){ssize_t r=pread(fd,b,n,(off_t)at);if(r<0&&errno==EINTR)continue;if(r<=0)return -1;b+=r;n-=(size_t)r;at+=(uint64_t)r;}return 0;}
/* Relative name of printable ASCII, '/'-separated, no empty / "." / ".." part, none of \ : * ? " < > |. */
static int zip_name_ok(const char *s,size_t n,int dir)
{
    if(!n||n>NAME_MAX_RF||s[0]=='/')return 0;
    if(dir){--n;if(!n)return 0;}
    for(size_t i=0;i<n;++i)if(s[i]<0x20||s[i]>0x7e||strchr("\\:*?\"<>|",s[i]))return 0;
    for(size_t i=0;i<n;){
        size_t k=0;while(i+k<n&&s[i+k]!='/')++k;
        if(!k||(k==1&&s[i]=='.')||(k==2&&s[i]=='.'&&s[i+1]=='.'))return 0;
        i+=k;if(i<n&&++i==n)return 0;                         /* a trailing '/' left over is an empty part */
    }
    return 1;
}
static int entry_order(const void *a,const void *b){const ZipEntry *x=a,*y=b;return x->offset<y->offset?-1:x->offset>y->offset;}
static int name_order(const void *a,const void *b)
{
    const ZipEntry *x=a,*y=b;size_t n=x->name_len<y->name_len?x->name_len:y->name_len;
    int c=memcmp(x->name,y->name,n);return c?c:(int)x->name_len-(int)y->name_len;
}
/* mkdir of every parent of dest/name (0777 like a deploy through the web file manager); links refused. */
static int make_parents(char *full,size_t base,char *last,size_t last_cap)
{
    char *slash=strrchr(full+base,'/');if(!slash)return 0;
    *slash=0;
    if(!strcmp(full,last)){*slash='/';return 0;}
    for(char *s=full+base;;++s){
        if(*s=='/'||!*s){
            char saved=*s;*s=0;struct stat st;
            if(mkdir(full,0777)){if(errno!=EEXIST||lstat(full,&st)||!S_ISDIR(st.st_mode)){*s=saved;*slash='/';return RELEASE_FETCH_E_PATH;}}
            else if(chmod(full,0777)){*s=saved;*slash='/';return RELEASE_FETCH_E_IO;}
            *s=saved;if(!saved)break;
        }
    }
    if(strlen(full)<last_cap)strcpy(last,full);
    *slash='/';return 0;
}
static void crc_table(uint32_t t[256]){for(uint32_t i=0;i<256;++i){uint32_t c=i;for(int j=0;j<8;++j)c=(c>>1)^((c&1)?0xedb88320u:0);t[i]=c;}}
static uint32_t crc_update(const uint32_t t[256],uint32_t c,const unsigned char *p,size_t n){c=~c;while(n--)c=(c>>8)^t[(c^*p++)&255];return ~c;}

typedef struct {
    int zip,out,game;uint64_t done,total,last;atomic_int *cancel;ReleaseFetchProgress progress;void *ctx;
    unsigned char *in,*dict;tinfl_decompressor *inflate;uint32_t crc[256];
} Unzip;
static int unzip_emit(Unzip *u,const unsigned char *p,size_t n,uint64_t *written,uint64_t usize,uint32_t *crc)
{
    if(n>usize-*written||n>u->total-u->done)return RELEASE_FETCH_E_ZIP;
    if(write_full(u->out,p,n))return errno==ENOSPC?RELEASE_FETCH_E_SPACE:RELEASE_FETCH_E_IO;
    *crc=crc_update(u->crc,*crc,p,n);*written+=n;u->done+=n;report(u->progress,u->ctx,u->done,u->total,&u->last,0);
    return atomic_load(u->cancel)?RELEASE_FETCH_E_CANCELLED:0;
}
static int unzip_data(Unzip *u,const ZipEntry *e,uint64_t data)
{
    uint64_t read=0,written=0;uint32_t crc=0;int rc;
    if(e->method==0) {
        if(e->csize!=e->usize)return RELEASE_FETCH_E_ZIP;
        while(read<e->csize){
            size_t n=e->csize-read>IO_BUFFER?IO_BUFFER:(size_t)(e->csize-read);
            if(read_at(u->zip,u->in,n,data+read))return RELEASE_FETCH_E_ZIP;
            read+=n;if((rc=unzip_emit(u,u->in,n,&written,e->usize,&crc)))return rc;
        }
    } else {
        if(u->game)memset(u->dict,0,TINFL_LZ_DICT_SIZE);
        tinfl_init(u->inflate);size_t have=0,at=0,dict_at=0;
        for(;;){
            if(u->game&&atomic_load(u->cancel))return RELEASE_FETCH_E_CANCELLED;
            if(at==have&&read<e->csize){
                have=e->csize-read>IO_BUFFER?IO_BUFFER:(size_t)(e->csize-read);at=0;
                if(read_at(u->zip,u->in,have,data+read))return RELEASE_FETCH_E_ZIP;
                read+=have;
            }
            size_t in_n=have-at,out_n=TINFL_LZ_DICT_SIZE-dict_at;
            tinfl_status st=tinfl_decompress(u->inflate,u->in+at,&in_n,u->dict,u->dict+dict_at,&out_n,read<e->csize?TINFL_FLAG_HAS_MORE_INPUT:0);
            at+=in_n;
            if(out_n&&(rc=unzip_emit(u,u->dict+dict_at,out_n,&written,e->usize,&crc)))return rc;
            dict_at=(dict_at+out_n)&(TINFL_LZ_DICT_SIZE-1);
            if(st==TINFL_STATUS_DONE){if(read!=e->csize||at!=have)return RELEASE_FETCH_E_ZIP;break;}   /* exactly the declared bytes */
            if(st<0||(u->game&&!in_n&&!out_n)||(st==TINFL_STATUS_NEEDS_MORE_INPUT&&read>=e->csize&&at==have))return RELEASE_FETCH_E_ZIP;
        }
    }
    if(written!=e->usize)return RELEASE_FETCH_E_ZIP;
    return crc==e->crc?0:u->game?RELEASE_FETCH_E_DIGEST:RELEASE_FETCH_E_ZIP;
}

/* Without a data descriptor (flag bit 3) the local header repeats CRC and sizes (zip64: in its extra field): they must
 * be the central directory's. */
static int local_sizes(Unzip *u,const ZipEntry *z,const unsigned char *local)
{
    uint64_t cs=le32(local+18),us=le32(local+22);unsigned name_n=le16(local+26),extra_n=le16(local+28);
    if(le32(local+14)!=z->crc)return RELEASE_FETCH_E_ZIP;
    if(cs==0xffffffffu||us==0xffffffffu){
        unsigned char extra[256];if(extra_n>sizeof(extra)||read_at(u->zip,extra,extra_n,z->offset+30+name_n))return RELEASE_FETCH_E_ZIP;
        const unsigned char *x=extra,*xe=extra+extra_n;int found=0;
        while(xe-x>=4){
            unsigned id=le16(x),n=le16(x+2);const unsigned char *d=x+4;if((size_t)(xe-d)<n)return RELEASE_FETCH_E_ZIP;
            if(id==1){const unsigned char *q=d,*qe=d+n;
                if(us==0xffffffffu){if(qe-q<8)return RELEASE_FETCH_E_ZIP;us=le64(q);q+=8;}
                if(cs==0xffffffffu){if(qe-q<8)return RELEASE_FETCH_E_ZIP;cs=le64(q);}
                found=1;break;}
            x=d+n;
        }
        if(!found)return RELEASE_FETCH_E_ZIP;
    }
    return cs==z->csize&&us==z->usize?0:RELEASE_FETCH_E_ZIP;
}

/* Streaming ZIP writers may put CRC and sizes after the data, with or without the signature.
 * For local games check the descriptor within this entry, also for forced ZIP64 on a small file. */
static int descriptor(int fd,const ZipEntry *z,uint64_t at)
{
    unsigned char b[24];size_t n=z->limit-at<sizeof(b)?(size_t)(z->limit-at):sizeof(b);
    if(n<12||read_at(fd,b,n,at))return RELEASE_FETCH_E_ZIP;
    for(size_t skip=0;skip<=4;skip+=4){
        const unsigned char *p=b+skip;
        if(skip&&le32(b)!=0x08074b50u)break;
        if(n-skip<12||le32(p)!=z->crc)continue;
        if(le32(p+4)==z->csize&&le32(p+8)==z->usize)return 0;
        if(n-skip>=20&&le64(p+4)==z->csize&&le64(p+12)==z->usize)return 0;
    }
    return RELEASE_FETCH_E_ZIP;
}

void release_zip_free(ReleaseZip *z)
{
    memory_free(z->cd);memory_free(z->list);memset(z,0,sizeof(*z));
}

int release_zip_read(ReleaseZip *zip,int fd,uint64_t max_total,unsigned max_entries,int game,atomic_int *cancel)
{
    memset(zip,0,sizeof(*zip));zip->fd=fd;zip->game=game;
    unsigned char *tail=NULL,*cd=NULL;ZipEntry *list=NULL;int rc=0,issue=0;struct stat st;
    if(fd<0||fstat(fd,&st)||!S_ISREG(st.st_mode))return RELEASE_FETCH_E_IO;
    uint64_t size=(uint64_t)st.st_size;
    if(size<22){rc=RELEASE_FETCH_E_ZIP;goto done;}
    /* End of central directory: the last signature whose comment reaches the end of the file exactly. */
    size_t tail_n=size<22+65535?(size_t)size:22+65535;
    if(!(tail=memory_alloc(tail_n))){rc=RELEASE_FETCH_E_MEMORY;goto done;}
    if(read_at(fd,tail,tail_n,size-tail_n)){rc=RELEASE_FETCH_E_IO;goto done;}
    size_t eocd=tail_n;
    for(size_t i=tail_n-22+1;i-->0;)if(le32(tail+i)==0x06054b50u&&i+22+le16(tail+i+20)==tail_n){eocd=i;break;}
    if(eocd==tail_n){rc=RELEASE_FETCH_E_ZIP;goto done;}
    const unsigned char *e=tail+eocd;uint64_t eocd_at=size-tail_n+eocd;
    uint64_t entries=le16(e+10),cd_size=le32(e+12),cd_at=le32(e+16);
    if(le16(e+4)||le16(e+6)||le16(e+8)!=le16(e+10)){
        if(!game){rc=RELEASE_FETCH_E_ZIP;goto done;}issue=ZIP_SPLIT;
    }
    uint64_t cd_end=eocd_at;
    unsigned char loc[20],rec[56];
    int locator=game&&eocd_at>=20&&!read_at(fd,loc,20,eocd_at-20)&&le32(loc)==0x07064b50u;
    if((!game&&entries==0xffff)||cd_size==0xffffffffu||cd_at==0xffffffffu||locator) {
        /* zip64: locator right before the record, then the zip64 end record it points at. */
        if(locator&&(le32(loc+4)||le32(loc+16)!=1)){rc=ZIP_SPLIT;goto done;}
        if(eocd_at<20||read_at(fd,loc,20,eocd_at-20)||le32(loc)!=0x07064b50u||le32(loc+4)||le32(loc+16)>1){rc=RELEASE_FETCH_E_ZIP;goto done;}
        uint64_t rec_at=le64(loc+8);
        if(rec_at>eocd_at-20||eocd_at-20-rec_at<56||read_at(fd,rec,56,rec_at)||le32(rec)!=0x06064b50u){rc=RELEASE_FETCH_E_ZIP;goto done;}
        if(le32(rec+16)||le32(rec+20)||le64(rec+24)!=le64(rec+32)){rc=game?ZIP_SPLIT:RELEASE_FETCH_E_ZIP;goto done;}
        if(game&&(le64(rec+4)!=eocd_at-20-rec_at-12||
           (entries!=0xffff&&entries!=le64(rec+32))||(cd_at!=0xffffffffu&&cd_at!=le64(rec+48))||
           (cd_size!=0xffffffffu&&cd_size!=le64(rec+40)))){rc=RELEASE_FETCH_E_ZIP;goto done;}
        entries=le64(rec+32);cd_size=le64(rec+40);cd_at=le64(rec+48);cd_end=rec_at;
    }
    if(entries>max_entries||(game&&cd_size>16u*1024u*1024u)){rc=RELEASE_FETCH_E_LIMIT;goto done;}
    if(!entries||cd_size>CD_MAX||cd_at>cd_end||cd_end-cd_at!=cd_size){rc=RELEASE_FETCH_E_ZIP;goto done;}
    if(!(cd=memory_alloc((size_t)cd_size+1))||!(list=memory_calloc((size_t)entries,sizeof(*list)))){rc=RELEASE_FETCH_E_MEMORY;goto done;}
    if(read_at(fd,cd,(size_t)cd_size,cd_at)){rc=RELEASE_FETCH_E_IO;goto done;}
    if(game){uint32_t table[256];crc_table(table);zip->directory_crc=crc_update(table,0,cd,(size_t)cd_size);}
    /* Pass 1: every name, type, size and the totals before anything is written. */
    size_t at=0;
    for(uint64_t i=0;i<entries;++i){
        if(game&&cancel&&atomic_load(cancel)){rc=RELEASE_FETCH_E_CANCELLED;goto done;}
        if(cd_size-at<46||le32(cd+at)!=0x02014b50u){rc=RELEASE_FETCH_E_ZIP;goto done;}
        const unsigned char *c=cd+at;ZipEntry *z=&list[i];
        unsigned made=le16(c+4)>>8,flags=le16(c+8),name_n=le16(c+28),extra_n=le16(c+30),note_n=le16(c+32);
        if((size_t)46+name_n+extra_n+note_n>cd_size-at){rc=RELEASE_FETCH_E_ZIP;goto done;}
        z->method=le16(c+10);z->crc=le32(c+16);z->csize=le32(c+20);z->usize=le32(c+24);z->offset=le32(c+42);
        z->name=(char *)cd+at+46;z->name_len=(uint16_t)name_n;z->flags=(uint16_t)flags;
        if(game){
            if(flags&0x2041||z->method==99)issue=ZIP_ENCRYPTED;
            else if(le16(c+34))issue=ZIP_SPLIT;
            else if((flags&~0x080eu)||(z->method!=0&&z->method!=8))issue=ZIP_METHOD;
        }else if(flags&0x41||(z->method!=0&&z->method!=8)||le16(c+34)){rc=RELEASE_FETCH_E_ZIP;goto done;}   /* encrypted, other methods, split */
        if(z->usize==0xffffffffu||z->csize==0xffffffffu||z->offset==0xffffffffu) {
            const unsigned char *x=c+46+name_n,*xe=x+extra_n;int found=0;
            while(xe-x>=4){
                unsigned id=le16(x),n=le16(x+2);const unsigned char *d=x+4;
                if((size_t)(xe-d)<n){rc=RELEASE_FETCH_E_ZIP;goto done;}
                if(id==1){
                    const unsigned char *p=d,*pe=d+n;
                    if(z->usize==0xffffffffu){if(pe-p<8){rc=RELEASE_FETCH_E_ZIP;goto done;}z->usize=le64(p);p+=8;}
                    if(z->csize==0xffffffffu){if(pe-p<8){rc=RELEASE_FETCH_E_ZIP;goto done;}z->csize=le64(p);p+=8;}
                    if(z->offset==0xffffffffu){if(pe-p<8){rc=RELEASE_FETCH_E_ZIP;goto done;}z->offset=le64(p);}
                    found=1;break;
                }
                x=d+n;
            }
            if(!found){rc=RELEASE_FETCH_E_ZIP;goto done;}
        }
        const char *name=z->name;
        unsigned mode=(game||made==3)?le32(c+38)>>16:0,type=mode&0170000;
        z->dir=name_n&&name[name_n-1]=='/';
        if(game){
            if(!name_n||name_n>NAME_MAX_RF||memchr(name,0,name_n)||(le32(c+38)&0x400u)||
               (type&&type!=(z->dir?040000u:0100000u)))issue=RELEASE_FETCH_E_PATH;
        }else if(memchr(name,0,name_n)||!zip_name_ok(name,name_n,(int)z->dir)){rc=RELEASE_FETCH_E_PATH;goto done;}
        else if(type&&type!=0100000&&type!=040000){rc=RELEASE_FETCH_E_PATH;goto done;}       /* links, devices, pipes */
        else if((type==040000)!=(int)z->dir&&type){rc=RELEASE_FETCH_E_PATH;goto done;}
        if(z->dir&&z->usize){rc=RELEASE_FETCH_E_ZIP;goto done;}
        z->mode=mode&0111?0755:0644;
        if(z->usize>max_total-zip->total){
            if(!game){rc=RELEASE_FETCH_E_LIMIT;goto done;}
            issue=RELEASE_FETCH_E_LIMIT;
        }else zip->total+=z->usize;
        if(z->offset>=cd_at){rc=RELEASE_FETCH_E_ZIP;goto done;}
        at+=46+(size_t)name_n+extra_n+note_n;
    }
    if(at!=cd_size){rc=RELEASE_FETCH_E_ZIP;goto done;}
    /* The next header (or extra/comment) is no longer needed. */
    for(uint64_t i=0;i<entries;++i)list[i].name[list[i].name_len]=0;
    zip->cd=cd;zip->list=list;zip->count=(unsigned)entries;
    if(issue){rc=issue;goto done;}
    /* No name twice (a folder entry and a file of one name included: "a/" and "a" differ only by the slash). */
    if(!game)qsort(list,(size_t)entries,sizeof(*list),name_order);
    for(uint64_t i=1;!game&&i<entries;++i){
        const ZipEntry *a=&list[i-1],*b=&list[i];size_t an=a->name_len-a->dir,bn=b->name_len-b->dir;
        if(an==bn&&!memcmp(a->name,b->name,an)){rc=RELEASE_FETCH_E_PATH;goto done;}
    }
    /* Entries may not overlap (no data shared between names, no bombs built from one stream). */
    qsort(list,(size_t)entries,sizeof(*list),entry_order);
    for(uint64_t i=0;i<entries;++i){
        list[i].limit=i+1<entries?list[i+1].offset:cd_at;
        uint64_t room=list[i].limit-list[i].offset,head=30u+(uint64_t)list[i].name_len;
        if(room<head||room-head<list[i].csize){rc=RELEASE_FETCH_E_ZIP;goto done;}
        if(game&&list[i].method==0&&list[i].usize!=list[i].csize){rc=RELEASE_FETCH_E_ZIP;goto done;}
    }
done:
    memory_free(tail);
    if(!zip->list){memory_free(cd);memory_free(list);}
    return issue==ZIP_SPLIT?issue:rc;
}

int release_zip_extract(const ReleaseZip *zip,ZipOutput output,void *destination,
                        atomic_int *cancel,ReleaseFetchProgress progress,void *ctx,unsigned *files)
{
    atomic_int none;atomic_init(&none,0);if(!cancel)cancel=&none;
    Unzip u={0};u.zip=zip->fd;u.game=zip->game;u.out=-1;u.total=zip->total;u.cancel=cancel;u.progress=progress;u.ctx=ctx;crc_table(u.crc);
    int rc=0;unsigned count_files=0;
    if(!(u.in=memory_alloc(IO_BUFFER))||!(u.dict=memory_alloc(TINFL_LZ_DICT_SIZE))||!(u.inflate=memory_alloc(sizeof(*u.inflate)))){rc=RELEASE_FETCH_E_MEMORY;goto done;}
    report(progress,ctx,0,u.total,&u.last,1);
    for(unsigned i=0;i<zip->count;++i){
        const ZipEntry *z=&zip->list[i];unsigned char local[30];char lname[NAME_MAX_RF+1];
        if(atomic_load(cancel)){rc=RELEASE_FETCH_E_CANCELLED;goto done;}
        if(read_at(u.zip,local,30,z->offset)||le32(local)!=0x04034b50u||le16(local+6)!=z->flags||le16(local+8)!=z->method||le16(local+26)!=z->name_len){rc=RELEASE_FETCH_E_ZIP;goto done;}
        uint64_t data=z->offset+30+le16(local+26)+le16(local+28);
        if(data>z->limit||z->limit-data<z->csize||read_at(u.zip,lname,z->name_len,z->offset+30)||memcmp(lname,z->name,z->name_len)){rc=RELEASE_FETCH_E_ZIP;goto done;}
        if(!(z->flags&8)&&(rc=local_sizes(&u,z,local)))goto done;
        if(u.game&&(z->flags&8)&&(rc=descriptor(u.zip,z,data+z->csize)))goto done;
        if((rc=output(destination,z,&u.out)))goto done;
        if(z->dir&&!u.game)continue;
        if((rc=unzip_data(&u,z,data)))goto done;
        if(z->dir)continue;
        /* A game can have tens of thousands of small files: syncing each would take longer than unpacking them (Inno: none). */
        if((!u.game||z->usize>=GAME_SYNC_MIN)&&fsync(u.out)){rc=errno==ENOSPC&&u.game?RELEASE_FETCH_E_SPACE:RELEASE_FETCH_E_IO;goto done;}
        int failed=close(u.out);u.out=-1;
        if(failed&&u.game){rc=RELEASE_FETCH_E_IO;goto done;}
        ++count_files;
    }
    report(progress,ctx,u.done,u.total,&u.last,1);
done:
    if(u.out>=0)close(u.out);
    memory_free(u.in);memory_free(u.dict);memory_free(u.inflate);
    if(files)*files=count_files;
    return rc;
}

typedef struct {const char *dir;char last[PATH_MAX_RF];} ReleaseOutput;
static int release_output(void *ctx,const ZipEntry *z,int *out)
{
    ReleaseOutput *dest=ctx;char full[PATH_MAX_RF];int rc;
    snprintf(full,sizeof(full),"%s/%s",dest->dir,z->name);
    if(z->dir)full[strlen(full)-1]=0;
    if((rc=make_parents(full,strlen(dest->dir)+1,dest->last,sizeof(dest->last))))return rc;
    if(z->dir){
        struct stat ds;
        if(mkdir(full,0777)){if(errno!=EEXIST||lstat(full,&ds)||!S_ISDIR(ds.st_mode))return RELEASE_FETCH_E_PATH;}
        else if(chmod(full,0777))return RELEASE_FETCH_E_IO;
        return 0;
    }
    *out=open(full,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,z->mode);
    if(*out<0)return errno==EEXIST||errno==ELOOP?RELEASE_FETCH_E_PATH:errno==ENOSPC?RELEASE_FETCH_E_SPACE:RELEASE_FETCH_E_IO;
    return fchmod(*out,z->mode)?RELEASE_FETCH_E_IO:0;
}

int release_fetch_unzip(const char *zip_path,const char *dest_dir,uint64_t max_total,unsigned max_entries,
                        atomic_int *cancel,ReleaseFetchProgress progress,void *ctx,unsigned *files)
{
    if(files)*files=0;
    if(!zip_path||!dest_dir||dest_dir[0]!='/'||strlen(dest_dir)+2+NAME_MAX_RF>=PATH_MAX_RF||!max_total||!max_entries)return RELEASE_FETCH_E_ARG;
    if(max_entries>ENTRIES_MAX)max_entries=ENTRIES_MAX;
    int fd=open(zip_path,O_RDONLY|O_NOFOLLOW);
    ReleaseZip zip;ReleaseOutput dest={dest_dir,""};
    int rc=release_zip_read(&zip,fd,max_total,max_entries,0,cancel);
    if(!rc&&app_paths_mkdirs(dest_dir,0777))rc=RELEASE_FETCH_E_IO;
    if(!rc)rc=release_zip_extract(&zip,release_output,&dest,cancel,progress,ctx,files);
    release_zip_free(&zip);if(fd>=0)close(fd);
    return rc;
}
