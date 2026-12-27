/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(platform): Lapy elevation client (elfldr one-shot helper over local TCP) | Klient podniesienia uprawnień Lapy (jednorazowy pomocnik elfldr przez lokalny TCP)
 * elfldr / Lapy one-shot helper client. Wire format and sequence follow the
 * Lapy elevation protocol (PS5-Lapy-JB-Daemon lapy_elevation_protocol.h) as
 * used by prospero-win native/pw_lapy_elevation.c and pw_data_mount.c
 * (LGPL-2.1-or-later); this is an independent implementation. */
#include "lapy_client.h"
#include "diagnostics.h"
#include "memory_budget.h"
#include "net_platform.h"
#include "runtime_prospero.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
int sceNetShutdown(int,int);
#endif

/* ---- default local TCP on net_platform ------------------------------------------ */
static int net_connect(void *context,unsigned port,unsigned timeout_ms)
{
    (void)context;
    if(!port||port>65535){errno=EINVAL;return -1;}
    if(np_init()){errno=ENETDOWN;return -1;}
    int fd=np_socket(0);
    if(fd<0){errno=EIO;return -1;}
    if(np_nonblock(fd)<0){np_close(fd);errno=EIO;return -1;}
    if(np_connect(fd,"127.0.0.1",port)<0) {
        int e=np_error();
        if(!np_retry_error(e)){np_close(fd);errno=e?e:ECONNREFUSED;return -1;}
        uint64_t end=np_milliseconds()+timeout_ms;
        for(;;) {
            int state=np_connected(fd);
            if(state>0) break;
            if(state<0){np_close(fd);errno=ECONNREFUSED;return -1;}
            if(np_milliseconds()>=end){np_close(fd);errno=ETIMEDOUT;return -1;}
            usleep(2000);
        }
    }
    return fd;
}
static int net_send(void *context,int fd,const void *data,size_t size,unsigned timeout_ms)
{
    (void)context;const unsigned char *p=data;uint64_t end=np_milliseconds()+timeout_ms;
    while(size) {
        int n=np_send(fd,p,size>65536?65536:size);
        if(n>0){if((size_t)n>size){errno=EPROTO;return -1;}p+=n;size-=(size_t)n;end=np_milliseconds()+timeout_ms;continue;}
        int e=n<0?np_error():EPIPE;
        if(n<0&&np_retry_error(e)&&np_milliseconds()<end){usleep(1000);continue;}
        errno=n<0&&np_retry_error(e)?ETIMEDOUT:e?e:EIO;return -1;
    }
    return 0;
}
static long net_recv(void *context,int fd,void *data,size_t size,unsigned timeout_ms)
{
    (void)context;uint64_t end=np_milliseconds()+timeout_ms;
    for(;;) {
        int n=np_recv(fd,data,size>65536?65536:size);
        if(n>=0) return n;
        int e=np_error();
        if(np_retry_error(e)&&np_milliseconds()<end){usleep(1000);continue;}
        errno=np_retry_error(e)?ETIMEDOUT:e?e:EIO;return -1;
    }
}
static int net_shutdown(void *context,int fd)
{
    (void)context;
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
    return sceNetShutdown(fd,1)<0?-1:0;
#else
    return shutdown(fd,SHUT_WR);
#endif
}
static void net_close(void *context,int fd){(void)context;np_close(fd);}
static void net_sleep(void *context,unsigned ms){(void)context;usleep(ms*1000u);}
static const LocalNetOps default_ops={NULL,net_connect,net_send,net_recv,net_shutdown,net_close,net_sleep};
const LocalNetOps *local_net_default(void){return &default_ops;}
int local_net_recv_all(const LocalNetOps *net,int fd,void *data,size_t size,unsigned timeout_ms)
{
    unsigned char *p=data;
    while(size) {
        long n=net->recv(net->context,fd,p,size,timeout_ms);
        if(n<0) return -1;
        if(!n){errno=ECONNRESET;return -1;}
        if((size_t)n>size){errno=EPROTO;return -1;}
        p+=n;size-=(size_t)n;
    }
    return 0;
}
int elfldr_send_payload(const LocalNetOps *net,const unsigned char *elf,size_t size,unsigned timeout_ms)
{
    if(!net||!elf||!size){errno=EINVAL;return -1;}
    int fd=net->connect(net->context,ELFLDR_PORT,timeout_ms);
    if(fd<0) return -1;
    int rc=-1;unsigned char sink[256];
    if(net->send(net->context,fd,elf,size,timeout_ms)||net->shutdown_send(net->context,fd)) goto done;
    /* elfldr closes once it has the payload; its replies are not ours to parse. */
    for(unsigned total=0;total<65536;) {
        long n=net->recv(net->context,fd,sink,sizeof(sink),timeout_ms);
        if(n<=0){if(n<0&&errno!=ETIMEDOUT&&errno!=ECONNRESET)goto done;break;}
        total+=(unsigned)n;
    }
    rc=0;
    done:{int error=errno;net->close(net->context,fd);errno=error;}
    return rc;
}

/* ---- Lapy ------------------------------------------------------------------------- */
static void put32(unsigned char *p,uint32_t v){p[0]=(unsigned char)v;p[1]=(unsigned char)(v>>8);p[2]=(unsigned char)(v>>16);p[3]=(unsigned char)(v>>24);}
static uint32_t get32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
void lapy_encode(const LapyMessage *m,unsigned char out[24])
{
    put32(out,m->magic);out[4]=(unsigned char)m->version;out[5]=(unsigned char)(m->version>>8);
    out[6]=(unsigned char)m->size;out[7]=(unsigned char)(m->size>>8);
    put32(out+8,m->kind);put32(out+12,m->capability);put32(out+16,m->pid);put32(out+20,m->status);
}
void lapy_decode(const unsigned char in[24],LapyMessage *m)
{
    m->magic=get32(in);m->version=(uint16_t)(in[4]|in[5]<<8);m->size=(uint16_t)(in[6]|in[7]<<8);
    m->kind=get32(in+8);m->capability=get32(in+12);m->pid=get32(in+16);m->status=get32(in+20);
}
int lapy_status_errno(uint32_t status)
{
    switch(status) {
    case LAPY_OK: return 0;
    case LAPY_TARGET_MISMATCH: return ESRCH;
    case LAPY_UNAVAILABLE: return ENOENT;
    case LAPY_PREPARE_FAILED: return EPERM;
    case LAPY_TRANSPORT_ERROR: return ETIMEDOUT;
    default: return EACCES;
    }
}
static int matches(const LapyMessage *m,const LapyMessage *request,uint32_t kind)
{
    return m->magic==LAPY_MAGIC&&m->version==LAPY_VERSION&&m->size==24&&m->kind==kind&&
           m->capability==request->capability&&m->pid==request->pid;
}
static int roundtrip(const LocalNetOps *net,int fd,const LapyMessage *send,LapyMessage *reply)
{
    unsigned char b[24];lapy_encode(send,b);
    if(net->send(net->context,fd,b,sizeof(b),LAPY_TIMEOUT_MS)||local_net_recv_all(net,fd,b,sizeof(b),LAPY_TIMEOUT_MS)) return -1;
    lapy_decode(b,reply);return 0;
}
int lapy_exchange(const LocalNetOps *net,int fd,int32_t pid,int (*prepare)(void *),void *context,uint32_t *status)
{
    uint32_t local;uint32_t *st=status?status:&local;*st=0xffffffffu;
    if(!net||fd<0||pid<=1){errno=EINVAL;return -1;}
    LapyMessage request={LAPY_MAGIC,LAPY_VERSION,24,LAPY_REQUEST,LAPY_CAP_FILESYSTEM,(uint32_t)pid,LAPY_OK},reply;
    if(roundtrip(net,fd,&request,&reply)) return -1;
    if(matches(&reply,&request,LAPY_RESPONSE)) {
        *st=reply.status;
        /* Success is only valid after PREPARE/PREPARED: without that handshake
         * the credentials were never prepared for this process. */
        errno=reply.status==LAPY_OK?EPROTO:lapy_status_errno(reply.status);return -1;
    }
    if(!matches(&reply,&request,LAPY_PREPARE)){errno=EPROTO;return -1;}
    *st=reply.status;
    if(reply.status!=LAPY_OK){errno=lapy_status_errno(reply.status);return -1;}
    LapyMessage prepared=request;prepared.kind=LAPY_PREPARED;
    if(!prepare||prepare(context)) prepared.status=LAPY_PREPARE_FAILED;
    if(roundtrip(net,fd,&prepared,&reply)) return -1;
    if(!matches(&reply,&request,LAPY_RESPONSE)){errno=EPROTO;return -1;}
    *st=reply.status;
    if(reply.status!=LAPY_OK){errno=lapy_status_errno(reply.status);return -1;}
    if(prepared.status!=LAPY_OK){errno=EPERM;return -1;}
    return 0;
}
int lapy_request(const LocalNetOps *net,const unsigned char *elf,size_t size,int32_t pid,int (*prepare)(void *),void *context,uint32_t *status)
{
    if(status)*status=0xffffffffu;
    if(!net||!elf||!size||size>LAPY_HELPER_LIMIT||pid<=1){errno=EINVAL;return -1;}
    int fd=net->connect(net->context,ELFLDR_PORT,LAPY_TIMEOUT_MS);
    if(fd<0) return -1;
    int rc=net->send(net->context,fd,elf,size,LAPY_TIMEOUT_MS)?-1:lapy_exchange(net,fd,pid,prepare,context,status);
    int error=errno;net->close(net->context,fd);errno=error;
    return rc;
}

#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
static int native_visible(void *c){(void)c;struct stat st;return !stat("/data",&st)&&S_ISDIR(st.st_mode);}
/* An unelevated title gets EPERM from lstat on every path while stat works
 * (prospero-win #376): only that error means "shown but not granted". */
static int native_elevated(void *c){(void)c;struct stat st;return !lstat("/data",&st)||errno!=EPERM;}
static int native_prepare(void *c){(void)c;return seteuid(geteuid());}
static int32_t native_pid(void *c){(void)c;return (int32_t)getpid();}
static int native_usable(void *c){(void)c;int fd=open("/data",O_RDONLY|O_DIRECTORY);if(fd<0)return 0;close(fd);return 1;}
static const LapyHostOps native_host={NULL,native_visible,native_elevated,native_prepare,native_pid,native_usable};
const LapyHostOps *lapy_native_host(void){return &native_host;}
#else
const LapyHostOps *lapy_native_host(void){return NULL;}
#endif

int lapy_grant_data(const LocalNetOps *net,const LapyHostOps *host,const char *helper_path,unsigned max_wait_ms,LapyResult *out)
{
    LapyResult local;LapyResult *r=out?out:&local;memset(r,0,sizeof(*r));r->status=0xffffffffu;
    if(!net||!host||!host->data_visible||!host->pid||!helper_path){errno=EINVAL;return -1;}
    if(host->data_visible(host->context)) {
        r->data_before=1;
        if(!host->elevated||host->elevated(host->context)) {
            r->elevated_before=r->elevated_after=r->data_after=1;
            diag_emit(DIAG_RUNTIME_STAGE,200,0);return 0;
        }
    }
    char *elf=NULL;size_t size=0;int rc=runtime_read_file(helper_path,LAPY_HELPER_LIMIT,&elf,&size);
    if(rc||!size) {
        r->helper_errno=rc==1||(!rc&&!size)?ENOENT:errno;memory_free(elf);
        r->failure_stage=200;
        diag_emit(DIAG_RUNTIME_FAILED,r->failure_stage,r->helper_errno);errno=r->helper_errno;return -1;
    }
    errno=0;
    rc=lapy_request(net,(const unsigned char *)elf,size,host->pid(host->context),host->prepare,host->context,&r->status);
    if(rc) r->helper_errno=errno?errno:EIO;
    memory_free(elf);
    if(rc) {
        r->failure_stage=201;
        diag_emit(DIAG_RUNTIME_FAILED,r->failure_stage,r->status!=0xffffffffu?(int)r->status:r->helper_errno);errno=r->helper_errno;return -1;
    }
    r->helper_completed=1;
    for(;;) {
        int visible=host->data_visible(host->context),elevated=!host->elevated||host->elevated(host->context);
        if(visible&&elevated) {
            r->data_after=r->elevated_after=1;
            /* The helper may still be changing the process: let it settle. 1.4.5 (O5, docs/research/PEERS_2026-12-12.md): until the
             * grant was usable LAPY_DATA_STABLE_POLLS polls in a row, at most LAPY_DATA_SETTLE_MS (the fixed wait of 1.4.4 and older;
             * reaching it without a stable run still goes on, as that version did). */
            for(unsigned stable=0;r->settled_ms<LAPY_DATA_SETTLE_MS;) {
                net->sleep_ms(net->context,LAPY_DATA_STABLE_MS);r->settled_ms+=LAPY_DATA_STABLE_MS;
                int ok=host->data_visible(host->context)&&(!host->elevated||host->elevated(host->context))&&(!host->usable||host->usable(host->context));
                if(!ok)stable=0;else if(++stable>=LAPY_DATA_STABLE_POLLS)break;
            }
            diag_emit(DIAG_RUNTIME_STAGE,201,(int)r->waited_ms);diag_emit(DIAG_RUNTIME_STAGE,203,(int)r->settled_ms);return 0;
        }
        if(r->waited_ms>=max_wait_ms) break;
        net->sleep_ms(net->context,LAPY_DATA_POLL_MS);r->waited_ms+=LAPY_DATA_POLL_MS;
    }
    r->failure_stage=202;
    diag_emit(DIAG_RUNTIME_FAILED,r->failure_stage,(int)r->waited_ms);
    errno=ETIMEDOUT;return -1;
}
