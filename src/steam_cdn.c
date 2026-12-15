/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(steam): Steam CDN client and depot chunk processing (decrypt, decompress, verify) | Klient CDN Steam i przetwarzanie fragmentów depotów (deszyfrowanie, dekompresja, weryfikacja)
 * Steam CDN client (HTTP/1.1 keep-alive over the pinned public-CA TLS transport) and
 * depot chunk processing (AES-256 ECB-IV/CBC, PK zip / VZa LZMA / VSZa zstd, Adler-32
 * seed 0, SHA-1). Protocol notes: docs/research/STEAM_DEPOT_PROTOCOL.md sections 3, 5, 7.
 * No diagnostics are emitted here: callers map STEAM_IO_* to depot/download events. */
#define MINIZ_NO_ARCHIVE_APIS
#define MINIZ_NO_DEFLATE_APIS
#define MINIZ_NO_ZLIB_APIS
#define MINIZ_NO_STDIO
#include "steam_cdn.h"
#include "steam_crypto.h"
#include "steam_lzma.h"
#include "steam_transport.h"
#include "steam_zstd.h"
#include "memory_budget.h"
#include "net_platform.h"
/* tinfl itself is compiled once, in steam_inflate.c, with the same MINIZ_NO_* set. */
#include "../third_party/miniz/miniz_tinfl.h"
#include <mbedtls/platform_util.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define CDN_HEADER_LIMIT 8192u
#define CDN_HEADER_LINES 64u
#define CDN_PATH_LIMIT 2048u
#define CDN_DRAIN_LIMIT (64u*1024u)
#define CDN_RETRY_AFTER_MAX 3600u
#define CDN_CONNECT_MS 10000u
#define CDN_HEADER_MS 10000u
#define CDN_BODY_MS 60000u

struct SteamCdn{
 SteamTLS *tls;atomic_int *cancelled;
 char host[128];unsigned port,connect_ms,header_ms,body_ms,retry_after;
 uint64_t probe_deadline;
 int any_path;                 /* steam_cdn_create_host: any absolute path (Epic CDN) */
 SteamCdnStats stats;
 char header[CDN_HEADER_LIMIT+1];
};
typedef struct {int status,minor,close,keep,chunked,has_length,encoded;uint64_t length;unsigned retry_after;} CdnResponse;
typedef struct {int into;unsigned char *buffer;size_t limit;unsigned char **body;size_t *size;int *status;} CdnTarget;

static uint32_t le32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static uint16_t le16(const unsigned char *p){return (uint16_t)(p[0]|p[1]<<8);}
static size_t bounded_length(const char *s,size_t cap){size_t n=0;while(n<cap&&s[n])++n;return n;}
static int digit(char c){return c>='0'&&c<='9';}
static int token_char(char c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||digit(c)||(c&&strchr("!#$%&'*+-.^_`|~",c));}

/* ---------------------------------------------------------------- connection */
static void drop(SteamCdn *c){if(c->tls){steam_tls_destroy(c->tls);c->tls=NULL;}}
static uint64_t io_deadline(const SteamCdn *c,unsigned ms){
 uint64_t end=np_milliseconds()+ms;return c->probe_deadline&&c->probe_deadline<end?c->probe_deadline:end;
}
static int open_connection(SteamCdn *c){
 c->tls=steam_tls_create(c->cancelled);if(!c->tls)return STEAM_IO_LIMIT;
 int rc=steam_tls_open(c->tls,c->host,c->port,io_deadline(c,c->connect_ms));
 if(rc){drop(c);return rc;}
 ++c->stats.connections;return 0;
}
static int valid_host(const char *h){
 size_t n=strlen(h);if(!n||n>=128||h[0]=='.'||h[0]=='-'||h[n-1]=='.')return 0;
 for(size_t i=0;i<n;++i)if(!((h[i]>='a'&&h[i]<='z')||digit(h[i])||h[i]=='.'||h[i]=='-'))return 0;
 return 1;
}
SteamCdn *steam_cdn_create(const SteamCdnServer *server,atomic_int *cancelled){
 if(!server||!cancelled){errno=EINVAL;return NULL;}
 /* SteamKit builds request URIs from vhost: DNS, SNI and Host all use it. */
 const char *name=server->vhost[0]?server->vhost:server->host;size_t n=bounded_length(name,sizeof(server->vhost));
 if(!n||n>=sizeof(server->vhost)){errno=EINVAL;return NULL;}
 SteamCdn *c=memory_calloc(1,sizeof(*c));if(!c)return NULL;
 for(size_t i=0;i<n;++i){char ch=name[i];c->host[i]=(char)(ch>='A'&&ch<='Z'?ch+32:ch);}
 if(!valid_host(c->host)){memory_free(c);errno=EINVAL;return NULL;}
 /* HTTPS only, also for https_support "optional" (research section 3.3). */
 c->cancelled=cancelled;c->port=443;c->connect_ms=CDN_CONNECT_MS;c->header_ms=CDN_HEADER_MS;c->body_ms=CDN_BODY_MS;
 return c;
}
SteamCdn *steam_cdn_create_host(const char *host,atomic_int *cancelled){
 SteamCdnServer server;memset(&server,0,sizeof(server));size_t n=host?bounded_length(host,sizeof(server.host)):0;
 if(!n||n>=sizeof(server.host)){errno=EINVAL;return NULL;}memcpy(server.host,host,n);server.https=1;
 SteamCdn *c=steam_cdn_create(&server,cancelled);if(c)c->any_path=1;return c;
}
void steam_cdn_destroy(SteamCdn *c){if(!c)return;drop(c);memset(c,0,sizeof(*c));memory_free(c);}
unsigned steam_cdn_retry_after(const SteamCdn *c){return c?c->retry_after:0;}
static int wait_ms(unsigned ms,atomic_int *cancel){
 uint64_t start=np_milliseconds();
 for(;;){
  if(cancel&&atomic_load(cancel))return STEAM_IO_CANCELLED;
  uint64_t elapsed=np_milliseconds()-start;if(elapsed>=ms)return 0;
  unsigned left=ms-(unsigned)elapsed;usleep((left<25u?left:25u)*1000u);
 }
}
static unsigned install_delay_ms(unsigned retry_after,unsigned attempt){
 if(retry_after>STEAM_CDN_INSTALL_RETRY_MAX)retry_after=STEAM_CDN_INSTALL_RETRY_MAX;
 unsigned ms=retry_after*1000u;
 if(!ms){unsigned char jitter=0;(void)np_random(&jitter,1);ms=(1000u<<(attempt>4?4:attempt))+jitter;}
 return ms;
}
int steam_cdn_install_wait(int status,unsigned retry_after,unsigned attempt,atomic_int *cancel){
 if(status!=429&&status!=503)return 0;
 return wait_ms(install_delay_ms(retry_after,attempt),cancel);
}
void steam_cdn_throttle_note(SteamCdnThrottle *t,const char *host,int status,unsigned retry_after,unsigned attempt){
 if(!t||!host||!*host||(status!=429&&status!=503))return;
 uint64_t until=np_milliseconds()+install_delay_ms(retry_after,attempt);unsigned k=t->count;
 for(unsigned i=0;i<t->count&&i<STEAM_CDN_THROTTLE_HOSTS;++i)if(!strcasecmp(t->e[i].host,host)){k=i;break;}
 if(k>=STEAM_CDN_THROTTLE_HOSTS){k=0;for(unsigned i=1;i<STEAM_CDN_THROTTLE_HOSTS;++i)if(t->e[i].until<t->e[k].until)k=i;}   /* full: the soonest free */
 else if(k==t->count)++t->count;
 snprintf(t->e[k].host,sizeof(t->e[k].host),"%s",host);t->e[k].until=until;
}
int steam_cdn_throttle_wait(const SteamCdnThrottle *t,const char *host,unsigned mirrors,atomic_int *cancel){
 if(!t||!host)return 0;
 uint64_t now=np_milliseconds(),own=0,least=UINT64_MAX;unsigned throttled=0;
 for(unsigned i=0;i<t->count&&i<STEAM_CDN_THROTTLE_HOSTS;++i){
  if(t->e[i].until<=now)continue;++throttled;if(t->e[i].until<least)least=t->e[i].until;
  if(!strcasecmp(t->e[i].host,host))own=t->e[i].until;
 }
 if(!own)return 0;   /* another mirror, or its hint has passed: at once */
 uint64_t until=mirrors&&throttled>=mirrors?least:own;   /* every mirror throttled: the smallest hint */
 return wait_ms((unsigned)(until-now),cancel);
}
void steam_cdn_stats(const SteamCdn *c,SteamCdnStats *out){if(!out)return;if(c)*out=c->stats;else memset(out,0,sizeof(*out));}
void steam_cdn_set_deadline(SteamCdn *c,uint64_t deadline_ms){if(c)c->probe_deadline=deadline_ms;}
#ifdef STEAM_CDN_TEST
void steam_cdn_test_configure(SteamCdn *c,unsigned port,unsigned connect_ms,unsigned header_ms,unsigned body_ms){c->port=port;c->connect_ms=connect_ms;c->header_ms=header_ms;c->body_ms=body_ms;}
#endif

/* ---------------------------------------------------------------- HTTP/1.1 */
static int read_head(SteamCdn *c,uint64_t deadline,int *started){
 size_t n=0;
 for(;;){
  if(n>=CDN_HEADER_LIMIT)return STEAM_IO_LIMIT;
  int rc=steam_tls_read(c->tls,c->header+n,1,deadline);
  if(rc<0)return rc;if(!rc)return STEAM_IO_ERROR;
  *started=1;if(!c->header[n])return STEAM_IO_PROTOCOL;++n;
  if(n>=4&&!memcmp(c->header+n-4,"\r\n\r\n",4)){c->header[n]=0;return 0;}
 }
}
static int name_is(const char *name,size_t n,const char *key){return strlen(key)==n&&!strncasecmp(name,key,n);}
static int parse_head(char *h,CdnResponse *r,unsigned retry_cap){
 memset(r,0,sizeof(*r));
 if(strncmp(h,"HTTP/1.",7)||(h[7]!='0'&&h[7]!='1')||h[8]!=' '||!digit(h[9])||!digit(h[10])||!digit(h[11])||(h[12]!=' '&&h[12]!='\r'))return STEAM_IO_PROTOCOL;
 r->minor=h[7]-'0';r->status=(h[9]-'0')*100+(h[10]-'0')*10+(h[11]-'0');if(r->status<100)return STEAM_IO_PROTOCOL;
 char *line=strstr(h,"\r\n")+2;int closing=0,has_retry=0;unsigned count=0;
 while(strncmp(line,"\r\n",2)){
  char *end=strstr(line,"\r\n");if(!end)return STEAM_IO_PROTOCOL;
  if(++count>CDN_HEADER_LINES)return STEAM_IO_LIMIT;
  *end=0;char *colon=strchr(line,':');if(!colon||colon==line)return STEAM_IO_PROTOCOL;
  for(char *p=line;p<colon;++p)if(!token_char(*p))return STEAM_IO_PROTOCOL; /* also rejects obs-fold */
  char *v=colon+1;while(*v==' '||*v=='\t')++v;
  char *e=end;while(e>v&&(e[-1]==' '||e[-1]=='\t'))--e;*e=0;
  for(char *p=v;*p;++p)if((unsigned char)*p<0x20&&*p!='\t')return STEAM_IO_PROTOCOL;
  size_t k=(size_t)(colon-line);
  if(name_is(line,k,"content-length")){
   uint64_t value=0;if(!*v)return STEAM_IO_PROTOCOL;
   for(char *p=v;*p;++p){if(!digit(*p)||value>(UINT64_MAX-9)/10)return STEAM_IO_PROTOCOL;value=value*10+(uint64_t)(*p-'0');}
   if(r->has_length&&value!=r->length)return STEAM_IO_PROTOCOL;r->has_length=1;r->length=value;
  }else if(name_is(line,k,"transfer-encoding")){if(r->chunked||strcasecmp(v,"chunked"))return STEAM_IO_PROTOCOL;r->chunked=1;}
  else if(name_is(line,k,"content-encoding")){if(strcasecmp(v,"identity"))r->encoded=1;}
  else if(name_is(line,k,"connection")){
   for(char *p=v;*p;){while(*p==' '||*p==','||*p=='\t')++p;char *q=p;while(*q&&*q!=','&&*q!=' '&&*q!='\t')++q;
    if(name_is(p,(size_t)(q-p),"close"))closing=1;else if(name_is(p,(size_t)(q-p),"keep-alive"))r->keep=1;p=q;}
  }else if(name_is(line,k,"retry-after")){
   r->retry_after=has_retry?0:steam_http_retry_after(v,retry_cap);has_retry=1;
  }
  line=end+2;
 }
 if(r->has_length&&r->chunked)return STEAM_IO_PROTOCOL;
 r->close=closing||(r->minor==0&&!r->keep);
 return 0;
}
static int read_line(SteamCdn *c,char *out,size_t cap,uint64_t deadline){
 size_t n=0;
 for(;;){if(n+1>=cap)return STEAM_IO_LIMIT;int rc=steam_tls_exact(c->tls,out+n,1,deadline);if(rc)return rc;
  if(n&&out[n]=='\n'&&out[n-1]=='\r'){out[n-1]=0;return 0;}if(!out[n]||out[n]=='\n')return STEAM_IO_PROTOCOL;++n;}
}
/* One chunked-coding size line; 0 = last chunk (trailers consumed). */
static int chunk_size(SteamCdn *c,uint64_t *size,uint64_t deadline){
 char raw[256];int rc=read_line(c,raw,sizeof(raw),deadline);if(rc)return rc;
 uint64_t value=0;size_t i=0;
 for(;raw[i]&&raw[i]!=';'&&raw[i]!=' '&&raw[i]!='\t';++i){
  char ch=raw[i];unsigned d=digit(ch)?(unsigned)(ch-'0'):(ch>='a'&&ch<='f')?(unsigned)(ch-'a'+10):(ch>='A'&&ch<='F')?(unsigned)(ch-'A'+10):16u;
  if(d>15||i>=15)return STEAM_IO_PROTOCOL;value=value*16+d;
 }
 if(!i)return STEAM_IO_PROTOCOL;*size=value;
 if(!value){for(unsigned trailers=0;;++trailers){if(trailers>32)return STEAM_IO_LIMIT;if((rc=read_line(c,raw,sizeof(raw),deadline)))return rc;if(!*raw)break;}}
 return 0;
}
static int chunk_end(SteamCdn *c,uint64_t deadline){char crlf[2];int rc=steam_tls_exact(c->tls,crlf,2,deadline);if(rc)return rc;return memcmp(crlf,"\r\n",2)?STEAM_IO_PROTOCOL:0;}
/* Discards a small error body; 1 when the connection must be closed instead. */
static int drain(SteamCdn *c,const CdnResponse *r,uint64_t deadline){
 unsigned char sink[2048];
 if(r->has_length){if(r->length>CDN_DRAIN_LIMIT)return 1;
  for(uint64_t left=r->length;left;){size_t n=left>sizeof(sink)?sizeof(sink):(size_t)left;if(steam_tls_exact(c->tls,sink,n,deadline))return 1;left-=n;}return 0;}
 if(r->chunked){uint64_t total=0,size;
  for(;;){if(chunk_size(c,&size,deadline))return 1;if(!size)return 0;if(size>CDN_DRAIN_LIMIT-total)return 1;total+=size;
   for(uint64_t left=size;left;){size_t n=left>sizeof(sink)?sizeof(sink):(size_t)left;if(steam_tls_exact(c->tls,sink,n,deadline))return 1;left-=n;}
   if(chunk_end(c,deadline))return 1;}}
 return 1;
}
static int read_body(SteamCdn *c,const CdnResponse *r,const CdnTarget *t,uint64_t deadline){
 unsigned char *data=NULL;size_t used=0,cap=0;int rc=0;
 if(r->has_length){
  if(r->length>t->limit)return STEAM_IO_LIMIT;
  used=(size_t)r->length;data=t->into?t->buffer:memory_alloc(used?used:1);if(!data)return STEAM_IO_LIMIT;
  if((rc=steam_tls_exact(c->tls,data,used,deadline)))goto fail;
 }else{
  if(t->into){data=t->buffer;cap=t->limit;}
  for(uint64_t size;;){
   if((rc=chunk_size(c,&size,deadline)))goto fail;if(!size)break;
   if(size>t->limit-used){rc=STEAM_IO_LIMIT;goto fail;}
   if(!t->into&&used+(size_t)size>cap){size_t next=cap?cap:65536;while(next<used+(size_t)size)next=next>t->limit/2?t->limit:next*2;if(next>t->limit)next=t->limit;
    unsigned char *grown=memory_realloc(data,next);if(!grown){rc=STEAM_IO_LIMIT;goto fail;}data=grown;cap=next;}
   if((rc=steam_tls_exact(c->tls,data+used,(size_t)size,deadline)))goto fail;used+=(size_t)size;
   if((rc=chunk_end(c,deadline)))goto fail;
  }
  if(!t->into&&!data&&!(data=memory_alloc(1))){rc=STEAM_IO_LIMIT;goto fail;}
 }
 c->stats.body_bytes+=used;*t->size=used;if(!t->into)*t->body=data;return 0;
 fail:if(!t->into)memory_free(data);return rc;
}
static int exchange(SteamCdn *c,const char *path,const CdnTarget *t,int *started,int *keep){
 char request[CDN_PATH_LIMIT+320];
 int n=snprintf(request,sizeof(request),"GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: PS5PCGameLauncher/1\r\nAccept: */*\r\nAccept-Encoding: identity\r\nConnection: keep-alive\r\n\r\n",path,c->host);
 if(n<0||(size_t)n>=sizeof(request)){mbedtls_platform_zeroize(request,sizeof(request));return STEAM_IO_LIMIT;}
 uint64_t deadline=io_deadline(c,c->header_ms);
 /* The path may carry a manifest request code or a CDN auth token (?token): wipe the copy. */
 int rc=steam_tls_write(c->tls,request,(size_t)n,deadline);mbedtls_platform_zeroize(request,sizeof(request));if(rc)return rc;
 if((rc=read_head(c,deadline,started)))return rc;
 CdnResponse r;if((rc=parse_head(c->header,&r,c->any_path?STEAM_CDN_INSTALL_RETRY_MAX:CDN_RETRY_AFTER_MAX)))return rc;
 c->retry_after=r.retry_after;
 if(r.status<200)return STEAM_IO_PROTOCOL; /* no Expect sent; interim/upgrade responses are not valid here */
 *t->status=r.status;*keep=!r.close;
 int empty=r.status==204||r.status==304;uint64_t body_deadline=io_deadline(c,c->body_ms);
 if(r.status<300){
  if(r.encoded)return STEAM_IO_PROTOCOL;
  if(empty){if(!t->into&&!(*t->body=memory_alloc(1)))return STEAM_IO_LIMIT;*t->size=0;return 0;}
  if(!r.has_length&&!r.chunked)return STEAM_IO_PROTOCOL; /* no read-until-close bodies */
  return read_body(c,&r,t,body_deadline);
 }
 if(!empty&&drain(c,&r,body_deadline))*keep=0;
 return 0;
}
static int valid_path(const SteamCdn *c,const char *p){
 size_t n=p?bounded_length(p,CDN_PATH_LIMIT+1):0;
 if(c&&c->any_path){if(n<2||n>CDN_PATH_LIMIT||p[0]!='/')return 0;}
 else if(n<8||n>CDN_PATH_LIMIT||strncmp(p,"/depot/",7))return 0;
 for(size_t i=0;i<n;++i)if((unsigned char)p[i]<=0x20||(unsigned char)p[i]>=0x7f)return 0;
 return 1;
}
static int perform(SteamCdn *c,const char *path,const CdnTarget *t){
 if(!c||!valid_path(c,path)||!t->size||!t->status||!t->limit||(t->into?!t->buffer:!t->body)){errno=EINVAL;return STEAM_IO_PROTOCOL;}
 *t->size=0;*t->status=0;if(!t->into)*t->body=NULL;c->retry_after=0;
 if(atomic_load(c->cancelled))return STEAM_IO_CANCELLED;
 ++c->stats.requests;
 for(int attempt=0;;++attempt){
  int reused=0;
  if(c->tls){if(!steam_tls_pending(c->tls))reused=1;else drop(c);} /* closed or unsolicited bytes */
  if(!c->tls){int rc=open_connection(c);if(rc)return rc;}
  int started=0,keep=0,rc=exchange(c,path,t,&started,&keep);
  if(!rc){if(!keep)drop(c);return 0;}
  drop(c);*t->status=0;
  /* A reused keep-alive connection that the server closed before answering: retry once. */
  if(reused&&!started&&!attempt&&rc==STEAM_IO_ERROR&&!atomic_load(c->cancelled)){++c->stats.reconnects;continue;}
  return rc;
 }
}
int steam_cdn_get(SteamCdn *c,const char *path,size_t limit,unsigned char **body,size_t *size,int *status){
 if(limit>APP_MEMORY_LIMIT)limit=APP_MEMORY_LIMIT;
 CdnTarget t={0,NULL,limit,body,size,status};return perform(c,path,&t);
}
int steam_cdn_get_into(SteamCdn *c,const char *path,unsigned char *buffer,size_t capacity,size_t *size,int *status){
 CdnTarget t={1,buffer,capacity,NULL,size,status};return perform(c,path,&t);
}
/* Probe body: streamed into a sink (never stored), at most STEAM_CDN_PROBE_BYTES; *got counts what arrived. 0 = the whole
 * response (or the byte limit) was read; STEAM_IO_TIMEOUT = the deadline passed while bytes were still coming. */
static int probe_body(SteamCdn *c,const CdnResponse *r,uint64_t deadline,uint64_t *got){
 unsigned char sink[16384];uint64_t left=r->has_length?r->length:0;int rc=0;
 for(;;){
  if(*got>=STEAM_CDN_PROBE_BYTES)return 0;
  if(!left){if(r->has_length)return 0;if((rc=chunk_size(c,&left,deadline)))return rc;if(!left)return 0;}
  size_t n=left>sizeof(sink)?sizeof(sink):(size_t)left;if(n>STEAM_CDN_PROBE_BYTES-*got)n=(size_t)(STEAM_CDN_PROBE_BYTES-*got);
  rc=steam_tls_read(c->tls,sink,n,deadline);if(rc<=0)return rc?rc:STEAM_IO_ERROR;
  *got+=(uint64_t)rc;left-=(uint64_t)rc;c->stats.body_bytes+=(uint64_t)rc;
  if(!r->has_length&&!left&&(rc=chunk_end(c,deadline)))return rc;
 }
}
/* A sample repeats the request on its keep-alive connection while the bodies are small (a small Steam chunk alone measures
 * the round trip, not the link: 1.4.3 console, "0,00 MB/s" for every Steam server): at most STEAM_CDN_PROBE_ROUNDS requests,
 * until STEAM_CDN_PROBE_TARGET bytes, the server closing, or the deadline. The rate counts from the first request on. */
uint32_t steam_cdn_probe(SteamCdn *c,const char *path,unsigned ms){
 if(!c||!ms||!valid_path(c,path)||atomic_load(c->cancelled))return 0;
 uint64_t start=np_milliseconds(),sent=0,got=0,whole=0,whole_end=0;c->probe_deadline=start+ms;drop(c);++c->stats.requests;
 char request[CDN_PATH_LIMIT+320];int n=0,rc=open_connection(c);
 if(!rc){n=snprintf(request,sizeof(request),"GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: PS5PCGameLauncher/1\r\nAccept: */*\r\nAccept-Encoding: identity\r\n"
                    "Range: bytes=0-" STEAM_CDN_PROBE_LAST "\r\nConnection: keep-alive\r\n\r\n",path,c->host);
  if(n<0||(size_t)n>=sizeof(request))rc=STEAM_IO_LIMIT;}
 for(unsigned round=0;!rc;++round){
  int started=0;CdnResponse r;
  if(round)++c->stats.requests;
  if(!sent)sent=np_milliseconds();
  rc=steam_tls_write(c->tls,request,(size_t)n,c->probe_deadline);
  if(!rc&&!(rc=read_head(c,c->probe_deadline,&started))&&!(rc=parse_head(c->header,&r,0))){
   if((r.status!=200&&r.status!=206)||r.encoded||(!r.has_length&&!r.chunked))rc=STEAM_IO_PROTOCOL;
   else rc=probe_body(c,&r,c->probe_deadline,&got);
  }
  if(rc)break;
  whole=got;whole_end=np_milliseconds();   /* complete responses so far */
  if(got>=STEAM_CDN_PROBE_TARGET||r.close||round+1>=STEAM_CDN_PROBE_ROUNDS||atomic_load(c->cancelled))break;
 }
 mbedtls_platform_zeroize(request,sizeof(request));   /* the path may carry a CDN token */
 uint64_t end=np_milliseconds();c->probe_deadline=0;drop(c);
 /* Complete responses count; a cut-off one only with enough bytes for a rate (slow links still get a number), else the
  * complete ones before it: a repeat that stalls without STEAM_CDN_PROBE_MIN bytes of its own does not spread the earlier
  * bytes over the whole timeout (review fix: the connection behaviour alone reversed the ranking). */
 if(rc==STEAM_IO_TIMEOUT&&got-whole>=STEAM_CDN_PROBE_MIN&&sent){uint64_t e=end-sent,rate=got*1000ull/(e?e:1);return rate>UINT32_MAX?UINT32_MAX:(uint32_t)rate;}
 if(!whole||!sent||atomic_load(c->cancelled))return 0;
 uint64_t elapsed=whole_end-sent,rate=whole*1000ull/(elapsed?elapsed:1);return rate>UINT32_MAX?UINT32_MAX:(uint32_t)rate;
}
int steam_cdn_manifest_path(uint32_t depot,uint64_t gid,uint64_t code,char *out,size_t capacity){
 if(!out||!capacity||!depot||!gid){errno=EINVAL;return -1;}
 int n=code?snprintf(out,capacity,"/depot/%lu/manifest/%llu/5/%llu",(unsigned long)depot,(unsigned long long)gid,(unsigned long long)code)
           :snprintf(out,capacity,"/depot/%lu/manifest/%llu/5",(unsigned long)depot,(unsigned long long)gid);
 if(n<0||(size_t)n>=capacity){out[0]=0;errno=ENAMETOOLONG;return -1;}
 return 0;
}
int steam_cdn_chunk_path(uint32_t depot,const unsigned char sha[20],char *out,size_t capacity){
 if(!out||!capacity||!depot||!sha){errno=EINVAL;return -1;}
 char hex[41];steam_hex(sha,20,hex);
 int n=snprintf(out,capacity,"/depot/%lu/chunk/%s",(unsigned long)depot,hex);
 if(n<0||(size_t)n>=capacity){out[0]=0;errno=ENAMETOOLONG;return -1;}
 return 0;
}

/* ---------------------------------------------------------------- chunks */
static int codec_error(void){return errno==ENOMEM?STEAM_IO_LIMIT:STEAM_IO_PROTOCOL;}
/* "PK\3\4": a ZIP archive with exactly one stored or deflated entry (no zip64, no encryption). */
static int unzip_single(const unsigned char *p,size_t n,unsigned char *out,size_t expected){
 if(n<22+46+30)return STEAM_IO_PROTOCOL;
 size_t eocd=n-22,stop=n-22>65535?n-22-65535:0;
 for(;;){if(le32(p+eocd)==0x06054b50u&&eocd+22+le16(p+eocd+20)==n)break;if(eocd==stop)return STEAM_IO_PROTOCOL;--eocd;}
 const unsigned char *e=p+eocd;uint32_t cd_size=le32(e+12),cd_off=le32(e+16);
 if(le16(e+4)||le16(e+6)||le16(e+8)!=1||le16(e+10)!=1||cd_size<46||cd_off>eocd||cd_size>eocd-cd_off)return STEAM_IO_PROTOCOL;
 const unsigned char *d=p+cd_off;
 unsigned flags=le16(d+8),method=le16(d+10);uint32_t comp=le32(d+20),plain=le32(d+24),local=le32(d+42);
 if(le32(d)!=0x02014b50u||46u+le16(d+28)+le16(d+30)+le16(d+32)!=cd_size||(flags&0x41)||(method!=0&&method!=8)
    ||comp==0xffffffffu||plain==0xffffffffu||local==0xffffffffu||plain!=expected)return STEAM_IO_PROTOCOL;
 if(local>cd_off||cd_off-local<30)return STEAM_IO_PROTOCOL;
 const unsigned char *l=p+local;
 if(le32(l)!=0x04034b50u||le16(l+8)!=method)return STEAM_IO_PROTOCOL;
 size_t start=(size_t)local+30u+le16(l+26)+le16(l+28);
 if(start>cd_off||comp>cd_off-start)return STEAM_IO_PROTOCOL;
 const unsigned char *data=p+start;
 if(!method){if(comp!=plain)return STEAM_IO_PROTOCOL;memcpy(out,data,plain);return 0;}
 tinfl_decompressor *t=memory_alloc(sizeof(*t));if(!t)return STEAM_IO_LIMIT;
 tinfl_init(t);size_t in_n=comp,out_n=expected;
 tinfl_status st=tinfl_decompress(t,data,&in_n,out,out,&out_n,TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
 memory_free(t);
 return st==TINFL_STATUS_DONE&&out_n==expected&&in_n==comp?0:STEAM_IO_PROTOCOL;
}
/* "VZa": 7-byte header, 5 LZMA property bytes, raw LZMA1, CRC-32 + i32 size + "zv" footer. */
static int vzip(const unsigned char *p,size_t n,unsigned char *out,size_t expected){
 if(n<22||p[2]!='a'||p[n-2]!='z'||p[n-1]!='v')return STEAM_IO_PROTOCOL;
 uint32_t size=le32(p+n-6);if(size>0x7fffffffu||size!=expected)return STEAM_IO_PROTOCOL;
 return steam_lzma_decode(p+7,p+12,n-22,out,expected)?codec_error():0;
}
/* "VSZa": magic, CRC-32, zstd frame, CRC-32 + u32 size + u32 (unknown, ignored) + "zsv" footer. */
static int vzstd(const unsigned char *p,size_t n,unsigned char *out,size_t expected){
 if(n<23||memcmp(p+n-3,"zsv",3))return STEAM_IO_PROTOCOL;
 if(le32(p+n-11)!=expected)return STEAM_IO_PROTOCOL;
 return steam_zstd_decode(p+8,n-23,out,expected)?codec_error():0;
}
/* Format detection, decompression to exactly size_original, Adler-32 and SHA-1 of the plain container. */
static int chunk_decode(const unsigned char *plain,size_t n,const SteamChunkRef *ref,unsigned char *out){
 size_t expected=ref->size_original;int rc=STEAM_IO_PROTOCOL;
 if(n<16)return rc;
 if(!memcmp(plain,"VSZa",4))rc=vzstd(plain,n,out,expected);
 else if(!memcmp(plain,"VZa",3))rc=vzip(plain,n,out,expected);
 else if(!memcmp(plain,"PK\3\4",4))rc=unzip_single(plain,n,out,expected);
 if(rc)return rc;
 unsigned char digest[20];
 if(steam_adler32(out,expected)!=ref->checksum||steam_sha1(out,expected,digest)||memcmp(digest,ref->sha,20))rc=STEAM_IO_PROTOCOL;
 return rc;
}
int steam_chunk_process(const unsigned char *data,size_t size,const unsigned char key[32],const SteamChunkRef *ref,unsigned char *scratch,unsigned char *out){
 if(!data||!key||!ref||!scratch||!out){errno=EINVAL;return STEAM_IO_PROTOCOL;}
 size_t expected=ref->size_original,plain=0;
 if(!expected||expected>STEAM_CHUNK_MAX_SIZE)return STEAM_IO_PROTOCOL; /* out size unknown: leave it untouched */
 int rc=STEAM_IO_PROTOCOL;
 if(size!=ref->size_compressed||size>STEAM_CHUNK_MAX_SIZE||size<32||size%16)goto done;
 if(steam_symm_decrypt(key,data,size,scratch,size,&plain))goto done;
 rc=chunk_decode(scratch,plain,ref,out);
 done:if(rc)memset(out,0,expected);
 return rc;
}
int steam_chunk_process_inplace(unsigned char *data,size_t size,const unsigned char key[32],const SteamChunkRef *ref,unsigned char *out){
 if(!data||!key||!ref||!out){errno=EINVAL;return STEAM_IO_PROTOCOL;}
 size_t expected=ref->size_original,offset=0,plain=0;
 if(!expected||expected>STEAM_CHUNK_MAX_SIZE)return STEAM_IO_PROTOCOL;
 int rc=STEAM_IO_PROTOCOL;
 if(size!=ref->size_compressed||size>STEAM_CHUNK_MAX_SIZE||size<32||size%16)goto done;
 if(steam_symm_decrypt_inplace(key,data,size,&offset,&plain))goto done;
 rc=chunk_decode(data+offset,plain,ref,out);
 done:if(rc)memset(out,0,expected);
 return rc;
}
