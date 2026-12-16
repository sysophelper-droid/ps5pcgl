/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(platform): Native libSceNet sockets, nonblocking IO and DNS | Natywne gniazda libSceNet, nieblokujące IO i DNS
 * Native libSceNet signatures follow the public payload SDK / OpenOrbis headers.
 * SO_NBIO is used explicitly: native socket flags cannot rely on fcntl alone.
 */
#include "net_platform.h"
#include <pthread.h>
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/sysctl.h>
#include <time.h>
#include <unistd.h>

#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
int sceNetInit(void);
int sceNetSocket(const char *,int,int,int);
int sceNetSocketClose(int);
int sceNetSetsockopt(int,int,int,const void *,unsigned);
int sceNetGetsockopt(int,int,int,void *,unsigned *);
int sceNetGetpeername(int,struct sockaddr *,unsigned *);
int sceNetGetsockname(int,struct sockaddr *,unsigned *);
int sceNetBind(int,const struct sockaddr *,unsigned);
int sceNetListen(int,int);
int sceNetAccept(int,struct sockaddr *,unsigned *);
int sceNetConnect(int,const struct sockaddr *,unsigned);
int sceNetSend(int,const void *,size_t,int);
int sceNetRecv(int,void *,size_t,int);
int sceNetSendto(int,const void *,size_t,int,const struct sockaddr *,unsigned);
int *sceNetErrnoLoc(void);
int sceNetPoolCreate(const char *,int,int);
int sceNetPoolDestroy(int);
int sceNetResolverCreate(const char *,int,int);
int sceNetResolverDestroy(int);
int sceNetResolverStartNtoa(int,const char *,uint32_t *,int,int,int);
int sceNetResolverAbort(int,int);
#define NATIVE_NET 1
#else
#define NATIVE_NET 0
#endif

/* Once the library works, later calls (every network worker job) are free: the probe socket used to fail while
 * eight Epic catalog connections were open and the Steam session then failed at once (console 2026-10-26). */
static atomic_int np_ready;
int np_init(void)
{
    if(atomic_load(&np_ready)) return 0;
#if NATIVE_NET
    int rc=sceNetInit();
    if(rc) { /* An already initialized library is accepted only if it works. */
        int probe=sceNetSocket("ps5pcgl probe",AF_INET,SOCK_DGRAM,0);
        if(probe<0) return rc;
        sceNetSocketClose(probe);
    }
#endif
    atomic_store(&np_ready,1);return 0;
}

int np_error(void) {
#if NATIVE_NET
    return *sceNetErrnoLoc();
#else
    return errno;
#endif
}

int np_retry_error(int error) { return error==EAGAIN || error==EWOULDBLOCK || error==EINPROGRESS || error==EALREADY || error==EINTR; }

int np_socket(int datagram) {
#if NATIVE_NET
    return sceNetSocket("ps5pcgl",AF_INET,datagram ? SOCK_DGRAM : SOCK_STREAM,0);
#else
    return socket(AF_INET,datagram ? SOCK_DGRAM : SOCK_STREAM,0);
#endif
}

/* Larger receive buffer (before connect: TCP window scaling is agreed in the SYN). Best effort. */
int np_rcvbuf(int fd,int bytes) {
#if NATIVE_NET
    return sceNetSetsockopt(fd,0xffff,0x1002,&bytes,sizeof(bytes));
#else
    return setsockopt(fd,SOL_SOCKET,SO_RCVBUF,&bytes,sizeof(bytes));
#endif
}
int np_nonblock(int fd) {
#if NATIVE_NET
    int one=1;
    return sceNetSetsockopt(fd,0xffff,0x1200,&one,sizeof(one));
#else
    int flags=fcntl(fd,F_GETFL,0);
    if(flags<0) return -1;
    int one=1;
    (void)setsockopt(fd,SOL_SOCKET,SO_NOSIGPIPE,&one,sizeof(one));
    return fcntl(fd,F_SETFL,flags|O_NONBLOCK);
#endif
}
/* Telnet Synch can mark the FTP data-mark byte as urgent. Read it in stream order. */
void np_oob_inline(int fd) {
    int one=1;
#if NATIVE_NET
    (void)sceNetSetsockopt(fd,SOL_SOCKET,SO_OOBINLINE,&one,sizeof(one));
#else
    (void)setsockopt(fd,SOL_SOCKET,SO_OOBINLINE,&one,sizeof(one));
#endif
}

void np_close(int fd) {
    if(fd<0) return;
#if NATIVE_NET
    (void)sceNetSocketClose(fd);
#else
    close(fd);
#endif
}

static struct sockaddr_in address(const char *ip,unsigned port) {
    struct sockaddr_in a;
    memset(&a,0,sizeof(a));a.sin_len=sizeof(a);a.sin_family=AF_INET;a.sin_port=htons((uint16_t)port);
    (void)inet_pton(AF_INET,ip,&a.sin_addr);return a;
}

int np_connect(int fd,const char *ip,unsigned port) {
    struct sockaddr_in a=address(ip,port);
#if NATIVE_NET
    return sceNetConnect(fd,(struct sockaddr *)&a,sizeof(a));
#else
    return connect(fd,(struct sockaddr *)&a,sizeof(a));
#endif
}

int np_connected(int fd) {
    int error=0;unsigned size=sizeof(error);
    struct sockaddr_in peer;unsigned length=sizeof(peer);
#if NATIVE_NET
    if(sceNetGetsockopt(fd,SOL_SOCKET,SO_ERROR,&error,&size)<0) return -1;
    if(error) return -1;
    return sceNetGetpeername(fd,(struct sockaddr *)&peer,&length)==0;
#else
    if(getsockopt(fd,SOL_SOCKET,SO_ERROR,&error,&size)<0) return -1;
    if(error) {errno=error;return -1;}
    return getpeername(fd,(struct sockaddr *)&peer,&length)==0;
#endif
}

/* ---- listening side (LAN page, lan_paste.c; GOG_DESIGN 1.4) ---- */
int np_listen_tcp(const char *ip,unsigned port,int backlog) {
    struct in_addr check;if(!ip||!port||port>65535||inet_pton(AF_INET,ip,&check)!=1||!check.s_addr) {errno=EINVAL;return -1;}   /* never 0.0.0.0 */
    int fd=np_socket(0);if(fd<0) return -1;
    struct sockaddr_in a=address(ip,port);int rc,one=1;
    /* Allow a passive FTP listener to reuse a port whose accepted socket is in TIME_WAIT. */
#if NATIVE_NET
    (void)sceNetSetsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&one,sizeof(one));
    rc=sceNetBind(fd,(struct sockaddr *)&a,sizeof(a));if(!rc) rc=sceNetListen(fd,backlog>0?backlog:1);
#else
    (void)setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&one,sizeof(one));
    rc=bind(fd,(struct sockaddr *)&a,sizeof(a));if(!rc) rc=listen(fd,backlog>0?backlog:1);
#endif
    if(rc||np_nonblock(fd)<0) {int e=np_error();np_close(fd);errno=e?e:EIO;return -1;}
    return fd;
}
int np_accept_timeout(int fd,unsigned timeout_ms,uint32_t *peer,atomic_int *cancelled) {
    uint64_t end=np_milliseconds()+timeout_ms;if(peer) *peer=0;
    for(;;) {
        if(cancelled&&atomic_load(cancelled)) {errno=ECANCELED;return -1;}
        struct sockaddr_in a;unsigned n=sizeof(a);memset(&a,0,sizeof(a));
#if NATIVE_NET
        int c=sceNetAccept(fd,(struct sockaddr *)&a,&n);
#else
        socklen_t sl=sizeof(a);int c=accept(fd,(struct sockaddr *)&a,&sl);n=(unsigned)sl;
#endif
        if(c>=0) {
            if(np_nonblock(c)<0||n<sizeof(a)||a.sin_family!=AF_INET) {np_close(c);errno=EPROTO;return -1;}
            if(peer) *peer=ntohl(a.sin_addr.s_addr);
            return c;
        }
        int e=np_error();if(!np_retry_error(e)&&e!=ECONNABORTED) {errno=e?e:EIO;return -1;}
        if(np_milliseconds()>=end) {errno=EAGAIN;return -1;}
        usleep(20000u);
    }
}
int np_local_ipv4(char ip[16]) {
    if(!ip) return -1;ip[0]=0;
    int fd=np_socket(1);if(fd<0) return -1;
    struct sockaddr_in a;unsigned n=sizeof(a);memset(&a,0,sizeof(a));int rc=np_connect(fd,"1.1.1.1",53);   /* UDP: route only, no packet */
#if NATIVE_NET
    if(!rc) rc=sceNetGetsockname(fd,(struct sockaddr *)&a,&n);
#else
    socklen_t sl=sizeof(a);if(!rc) rc=getsockname(fd,(struct sockaddr *)&a,&sl);(void)n;
#endif
    np_close(fd);if(rc||!a.sin_addr.s_addr) return -1;
    const unsigned char *b=(const unsigned char *)&a.sin_addr.s_addr;
    extern int snprintf(char *,size_t,const char *,...);
    int k=snprintf(ip,16,"%u.%u.%u.%u",b[0],b[1],b[2],b[3]);return k>0&&k<16?0:-1;
}

int np_send(int fd,const unsigned char *buf,size_t len) {
#if NATIVE_NET
    return sceNetSend(fd,buf,len,0);
#else
    return (int)send(fd,buf,len,0);
#endif
}
int np_recv(int fd,unsigned char *buf,size_t len) {
#if NATIVE_NET
    return sceNetRecv(fd,buf,len,0);
#else
    return (int)recv(fd,buf,len,0);
#endif
}
int np_send_udp(int fd,const char *ip,unsigned port,const void *buf,size_t len) {
    struct sockaddr_in a=address(ip,port);
#if NATIVE_NET
    return sceNetSendto(fd,buf,len,0,(struct sockaddr *)&a,sizeof(a));
#else
    return (int)sendto(fd,buf,len,0,(struct sockaddr *)&a,sizeof(a));
#endif
}
int np_random(unsigned char *buf,size_t len) {
#if NATIVE_NET
    /* CTL_KERN/KERN_ARND: kernel entropy, also used by the public SDK.
     * Check short reads; no clock/PID or other predictable fallback. */
    int mib[2]={CTL_KERN,KERN_ARND};
    while(len) {
        size_t chunk=len>256 ? 256 : len,got=chunk;
        if(sysctl(mib,2,buf,&got,NULL,0) || !got || got>chunk) return -1;
        buf+=got;len-=got;
    }
#else
    arc4random_buf(buf,len);
#endif
    return 0;
}

/* An aborter claims the published resolver ID (-2) for the duration of the
 * abort call; the worker destroys it only after taking it back to -1, so an
 * abort can never reach a destroyed or recycled resolver ID. */
#if NATIVE_NET
static void release_resolver(atomic_int *resolver,int id) {
    for(;;) {int expected=id;if(atomic_compare_exchange_strong(resolver,&expected,-1)) return;usleep(100);}
}
#endif
void np_abort_resolver(atomic_int *resolver) {
#if NATIVE_NET
    int id=atomic_load(resolver);
    if(id>=0 && atomic_compare_exchange_strong(resolver,&id,-2)) {(void)sceNetResolverAbort(id,0);atomic_store(resolver,id);}
#else
    (void)resolver;
#endif
}
int np_resolve(const char *host,atomic_int *resolver,atomic_int *cancelled) {
#if NATIVE_NET
    int pool=sceNetPoolCreate("ps5pcgl dns",65536,0);
    if(pool<0) return pool;
    int id=sceNetResolverCreate("ps5pcgl dns",pool,0),rc=id;
    if(id>=0) {
        atomic_store(resolver,id);
        if(atomic_load(cancelled)) rc=-1;
        else { uint32_t ip=0;rc=sceNetResolverStartNtoa(id,host,&ip,2000000,1,0);if(!rc && !ip) rc=-1; }
        release_resolver(resolver,id);
        sceNetResolverDestroy(id);
    }
    sceNetPoolDestroy(pool);return rc;
#else
    (void)resolver;(void)cancelled;
    struct addrinfo hints={0},*result=NULL;hints.ai_family=AF_INET;hints.ai_socktype=SOCK_STREAM;
    int rc=getaddrinfo(host,NULL,&hints,&result);
    if(result) freeaddrinfo(result);
    return rc;
#endif
}

uint64_t np_milliseconds(void) {
    struct timespec value={0};
    if(clock_gettime(CLOCK_MONOTONIC,&value)) return 0;
    return (uint64_t)value.tv_sec*1000+(uint64_t)value.tv_nsec/1000000;
}

/* DNS cache: the console resolver intermittently fails (seen on Steam Cloud upload hosts);
 * a fresh answer is reused for NP_DNS_FRESH_MS and a stale one rescues a failed lookup for
 * NP_DNS_STALE_MS. The record TTL is not known here (rotating CDN/S3 addresses live seconds), so
 * fresh reuse is short and an address whose connect failed is dropped (np_dns_forget).
 * Names are public host names only (no secrets). */
#define NP_DNS_SLOTS 32
#define NP_DNS_FRESH_MS 60000u
#define NP_DNS_STALE_MS 3600000u
static struct {char host[128];uint32_t addr;uint64_t at;} dns_cache[NP_DNS_SLOTS];
static pthread_mutex_t dns_lock=PTHREAD_MUTEX_INITIALIZER;
static atomic_uint dns_lookups,dns_hits,dns_stale;
static int dns_get(const char *host,uint64_t max_age,uint32_t *addr){
    int found=0;uint64_t now=np_milliseconds();pthread_mutex_lock(&dns_lock);
    for(unsigned i=0;i<NP_DNS_SLOTS;++i)if(dns_cache[i].at&&!strcmp(dns_cache[i].host,host)&&now-dns_cache[i].at<=max_age){*addr=dns_cache[i].addr;found=1;break;}
    pthread_mutex_unlock(&dns_lock);return found;
}
static void dns_put(const char *host,uint32_t addr){
    if(strlen(host)>=sizeof(dns_cache[0].host))return;
    uint64_t now=np_milliseconds();unsigned slot=0;pthread_mutex_lock(&dns_lock);
    for(unsigned i=0;i<NP_DNS_SLOTS;++i){if(!strcmp(dns_cache[i].host,host)){slot=i;break;}if(dns_cache[i].at<dns_cache[slot].at)slot=i;}
    strcpy(dns_cache[slot].host,host);dns_cache[slot].addr=addr;dns_cache[slot].at=now?now:1;pthread_mutex_unlock(&dns_lock);
}
void np_dns_stats(unsigned *lookups,unsigned *hits,unsigned *stale){if(lookups)*lookups=atomic_load(&dns_lookups);if(hits)*hits=atomic_load(&dns_hits);if(stale)*stale=atomic_load(&dns_stale);}
void np_dns_flush(void){pthread_mutex_lock(&dns_lock);memset(dns_cache,0,sizeof(dns_cache));pthread_mutex_unlock(&dns_lock);}
void np_dns_forget(const char *host){
    if(!host)return;pthread_mutex_lock(&dns_lock);
    for(unsigned i=0;i<NP_DNS_SLOTS;++i)if(dns_cache[i].at&&!strcmp(dns_cache[i].host,host))memset(&dns_cache[i],0,sizeof(dns_cache[i]));
    pthread_mutex_unlock(&dns_lock);
}
/* Milliseconds left before deadline (0 = none: UINT64_MAX); 0 once passed. */
static uint64_t dns_left(uint64_t deadline){if(!deadline)return UINT64_MAX;uint64_t now=np_milliseconds();return now<deadline?deadline-now:0;}
static int resolve_once(const char *host,uint32_t *addr,unsigned timeout_us,atomic_int *resolver,atomic_int *cancelled)
{
#if NATIVE_NET
    int pool=sceNetPoolCreate("ps5pcgl dns",65536,0);if(pool<0)return pool;
    int id=sceNetResolverCreate("ps5pcgl dns",pool,0),rc=id;
    if(id>=0){atomic_store(resolver,id);rc=atomic_load(cancelled)?-1:sceNetResolverStartNtoa(id,host,addr,timeout_us,2,0);release_resolver(resolver,id);sceNetResolverDestroy(id);}
    sceNetPoolDestroy(pool);return rc||!*addr?(rc?rc:-1):0;
#else
    (void)resolver;(void)timeout_us;if(atomic_load(cancelled))return -1;
    struct addrinfo hints={0},*result=NULL;hints.ai_family=AF_INET;hints.ai_socktype=SOCK_STREAM;
    int rc=getaddrinfo(host,NULL,&hints,&result);if(rc||!result)return rc?rc:-1;
    *addr=((struct sockaddr_in *)result->ai_addr)->sin_addr.s_addr;freeaddrinfo(result);return 0;
#endif
}
/* Fallback stub resolver. The console resolver refuses some names outright (Steam Cloud upload
 * hosts: STEAM_IO_DNS within ~1 s on every attempt), so after its first failure one recursive
 * A query (RD) goes over UDP to public resolvers; the answer is accepted only when the ID and the
 * echoed question match, CNAME chains are followed by the recursive server. */
size_t np_dns_build_query(const char *host,uint16_t id,unsigned char *out,size_t cap){
    size_t n=host?strlen(host):0;if(!n||n>253||!out||cap<n+18)return 0;
    memset(out,0,12);out[0]=(unsigned char)(id>>8);out[1]=(unsigned char)id;out[2]=1;out[5]=1;size_t p=12;const char *s=host;
    while(*s){const char *dot=strchr(s,'.');size_t l=dot?(size_t)(dot-s):strlen(s);if(!l||l>63)return 0;out[p++]=(unsigned char)l;memcpy(out+p,s,l);p+=l;s+=l;if(*s&&!*++s)break;}
    out[p++]=0;out[p++]=0;out[p++]=1;out[p++]=0;out[p++]=1;return p;
}
static int dns_skip_name(const unsigned char *m,size_t n,size_t *p){
    for(unsigned labels=0;labels<128;++labels){if(*p>=n)return -1;unsigned l=m[*p];if(!l){++*p;return 0;}if((l&0xc0)==0xc0){if(*p+2>n)return -1;*p+=2;return 0;}if(l&0xc0)return -1;*p+=1+l;}
    return -1;
}
int np_dns_parse_answer(const unsigned char *q,size_t qn,const unsigned char *m,size_t n,uint32_t *addr){
    if(!q||!m||!addr||qn<17||n<qn||m[0]!=q[0]||m[1]!=q[1]||!(m[2]&0x80)||(m[2]&0x02)||(m[3]&0x0f)||m[4]||m[5]!=1)return -1;
    for(size_t i=12;i<qn;++i){unsigned char a=m[i],b=q[i];if(a>='A'&&a<='Z')a+=32;if(b>='A'&&b<='Z')b+=32;if(a!=b)return -1;}
    unsigned an=((unsigned)m[6]<<8)|m[7];size_t p=qn;
    for(unsigned i=0;i<an;++i){
        if(dns_skip_name(m,n,&p)||p+10>n)return -1;
        unsigned type=((unsigned)m[p]<<8)|m[p+1],cls=((unsigned)m[p+2]<<8)|m[p+3],len=((unsigned)m[p+8]<<8)|m[p+9];p+=10;if(p+len>n)return -1;
        if(type==1&&cls==1&&len==4&&(m[p]|m[p+1]|m[p+2]|m[p+3])){memcpy(addr,m+p,4);return 0;}
        p+=len;
    }
    return -1;
}
static atomic_uint dns_fallbacks;
#if NATIVE_NET
static int resolve_udp(const char *host,uint32_t *addr,atomic_int *cancelled,uint64_t deadline){
    static const char *const servers[]={"1.1.1.1","8.8.8.8","9.9.9.9"};unsigned char q[272],r[1500];
    for(unsigned i=0;i<sizeof(servers)/sizeof(servers[0]);++i){
        uint16_t id=0;if(atomic_load(cancelled)||!dns_left(deadline)||np_random((unsigned char *)&id,sizeof(id)))return -1;
        size_t qn=np_dns_build_query(host,id,q,sizeof(q));if(!qn)return -1;
        int fd=np_socket(1);if(fd<0)continue;
        if(np_nonblock(fd)<0||np_send_udp(fd,servers[i],53,q,qn)!=(int)qn){np_close(fd);continue;}
        uint64_t end=np_milliseconds()+1500;if(deadline&&end>deadline)end=deadline;
        for(;np_milliseconds()<end&&!atomic_load(cancelled);){
            int got=np_recv(fd,r,sizeof(r));
            if(got>0){if(!np_dns_parse_answer(q,qn,r,(size_t)got,addr)){np_close(fd);atomic_fetch_add(&dns_fallbacks,1);return 0;}continue;}
            if(got<0&&!np_retry_error(np_error()))break;
            usleep(20000u);
        }
        np_close(fd);
    }
    return -1;
}
#endif
unsigned np_dns_fallbacks(void){return atomic_load(&dns_fallbacks);}
int np_lookup(const char *host,char ip[16],atomic_int *resolver,atomic_int *cancelled){return np_lookup_until(host,ip,resolver,cancelled,0);}
int np_lookup_until(const char *host,char ip[16],atomic_int *resolver,atomic_int *cancelled,uint64_t deadline)
{
    uint32_t addr=0;atomic_fetch_add(&dns_lookups,1);
    if(!host||!host[0])return -1;
    if(dns_get(host,NP_DNS_FRESH_MS,&addr))atomic_fetch_add(&dns_hits,1);
    else {
        static const unsigned timeouts[3]={2000000u,3000000u,4000000u};int rc=-1,late=0;
        for(unsigned attempt=0;attempt<3&&rc;++attempt){
            if(atomic_load(cancelled))return -1;
            uint64_t left=dns_left(deadline);if(left<100){late=1;break;}   /* the caller's deadline bounds every attempt */
            unsigned timeout=left<timeouts[attempt]/1000u?(unsigned)left*1000u:timeouts[attempt];
            addr=0;rc=resolve_once(host,&addr,timeout,resolver,cancelled);
#if NATIVE_NET
            if(rc&&!attempt){addr=0;rc=resolve_udp(host,&addr,cancelled,deadline);if(!rc)break;}
#endif
            if(rc&&attempt<2&&!atomic_load(cancelled)&&dns_left(deadline)>350)usleep(250000u);
        }
        if(!rc)dns_put(host,addr);
        else if(dns_get(host,NP_DNS_STALE_MS,&addr))atomic_fetch_add(&dns_stale,1);
        else {errno=late?ETIMEDOUT:EHOSTUNREACH;return rc;}   /* cut short by the deadline: a timeout; otherwise a DNS failure whatever errno the resolver left */
    }
    const unsigned char *b=(const unsigned char *)&addr;
    /* snprintf is already part of the pinned native runtime ABI. */
    extern int snprintf(char *,size_t,const char *,...);
    int n=snprintf(ip,16,"%u.%u.%u.%u",b[0],b[1],b[2],b[3]);return n>0&&n<16?0:-1;
}
