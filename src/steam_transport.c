/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(platform): TLS and WebSocket transport over pinned public CAs | Transport TLS i WebSocket z przypiętymi publicznymi CA */
#include "steam_transport.h"
#include "steam_roots.h"
#include "memory_budget.h"
#include "net_platform.h"
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/base64.h>
#include <mbedtls/sha1.h>
#include <errno.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
struct SteamTLS {unsigned char ahead;int has_ahead;int fd;atomic_int *cancelled,resolver;mbedtls_ssl_context ssl;mbedtls_ssl_config config;mbedtls_x509_crt roots;mbedtls_entropy_context entropy;mbedtls_ctr_drbg_context drbg;};
static int send_cb(void *ctx,const unsigned char *p,size_t n){SteamTLS *s=ctx;int rc=np_send(s->fd,p,n);return rc<0&&np_retry_error(np_error())?MBEDTLS_ERR_SSL_WANT_WRITE:rc<0?MBEDTLS_ERR_SSL_INTERNAL_ERROR:rc;}
static int recv_cb(void *ctx,unsigned char *p,size_t n){SteamTLS *s=ctx;int rc=np_recv(s->fd,p,n);return rc<0&&np_retry_error(np_error())?MBEDTLS_ERR_SSL_WANT_READ:rc<0?MBEDTLS_ERR_SSL_INTERNAL_ERROR:rc;}
static int check(SteamTLS *s,uint64_t deadline){if(atomic_load(s->cancelled))return STEAM_IO_CANCELLED;if(np_milliseconds()>=deadline)return STEAM_IO_TIMEOUT;return 0;}
static int waiting(int rc){return rc==MBEDTLS_ERR_SSL_WANT_READ||rc==MBEDTLS_ERR_SSL_WANT_WRITE;}
SteamTLS *steam_tls_create(atomic_int *cancelled){if(!cancelled)return NULL;SteamTLS *s=memory_calloc(1,sizeof(*s));if(!s)return NULL;s->fd=-1;s->cancelled=cancelled;atomic_init(&s->resolver,-1);mbedtls_ssl_init(&s->ssl);mbedtls_ssl_config_init(&s->config);mbedtls_x509_crt_init(&s->roots);mbedtls_entropy_init(&s->entropy);mbedtls_ctr_drbg_init(&s->drbg);return s;}
#ifdef STEAM_TRANSPORT_TEST
/* Test-only: connect every TLS session to ip:port while SNI and certificate checks keep the requested host. */
static char test_connect_ip[16];static unsigned test_connect_port;
void steam_test_connect_override(const char *ip,unsigned port){test_connect_ip[0]=0;test_connect_port=0;if(ip&&strlen(ip)<sizeof(test_connect_ip)){strcpy(test_connect_ip,ip);test_connect_port=port;}}
#endif
static void wipe(void *data,size_t size){volatile unsigned char *p=data;while(size--)*p++=0;}
static int hostname(const char *host){size_t n=host?strlen(host):0;if(!n||n>253)return 0;for(size_t i=0;i<n;++i)if(!((host[i]>='a'&&host[i]<='z')||(host[i]>='0'&&host[i]<='9')||host[i]=='.'||host[i]=='-'))return 0;return 1;}
int steam_tls_open(SteamTLS *s,const char *host,unsigned port,uint64_t deadline){
 if(!s||!hostname(host)||!port||port>65535)return STEAM_IO_PROTOCOL;
 const char *lookup=host;
#ifdef STEAM_TRANSPORT_TEST
 if(test_connect_ip[0]){lookup=test_connect_ip;port=test_connect_port;}
#endif
 int rc=check(s,deadline);if(rc)return rc;char ip[16];
 errno=0;if(np_lookup_until(lookup,ip,&s->resolver,s->cancelled,deadline)){int e=errno;rc=check(s,deadline);return rc?rc:e==ETIMEDOUT?STEAM_IO_TIMEOUT:STEAM_IO_DNS;}
 s->fd=np_socket(0);if(s->fd<0||np_nonblock(s->fd))return STEAM_IO_ERROR;(void)np_rcvbuf(s->fd,1<<20);   /* CDN throughput: ~1.2 MB/s per connection measured (2026-10-26) */
 /* A dead address is not reused from the DNS cache by the retries. */
 rc=np_connect(s->fd,ip,port);if(rc<0&&!np_retry_error(np_error())){np_dns_forget(lookup);return STEAM_IO_ERROR;}
 for(int ready;(ready=np_connected(s->fd))!=1;){if(ready<0){np_dns_forget(lookup);return STEAM_IO_ERROR;}if((rc=check(s,deadline))){if(rc==STEAM_IO_TIMEOUT)np_dns_forget(lookup);return rc;}usleep(4000);}
 const unsigned char personal[]="PS5PCGL native TLS";
 if(mbedtls_ctr_drbg_seed(&s->drbg,mbedtls_entropy_func,&s->entropy,personal,sizeof(personal)-1))return STEAM_IO_ERROR;
 const unsigned char *roots=(const unsigned char *)steam_roots_pem;size_t roots_size=sizeof(steam_roots_pem);
#ifdef STEAM_TRANSPORT_TEST
 extern const unsigned char *steam_test_roots(size_t *);
 roots=steam_test_roots(&roots_size);
#endif
 int ca_rc=mbedtls_x509_crt_parse(&s->roots,roots,roots_size);
#ifdef PS5PCGL_TRANSPORT_DEBUG
 fprintf(stderr,"ca_parse=%d\n",ca_rc);
#endif
 if(ca_rc<0)return STEAM_IO_CERTIFICATE;
 if(mbedtls_ssl_config_defaults(&s->config,MBEDTLS_SSL_IS_CLIENT,MBEDTLS_SSL_TRANSPORT_STREAM,MBEDTLS_SSL_PRESET_DEFAULT))return STEAM_IO_ERROR;
 mbedtls_ssl_conf_authmode(&s->config,MBEDTLS_SSL_VERIFY_REQUIRED);mbedtls_ssl_conf_ca_chain(&s->config,&s->roots,NULL);mbedtls_ssl_conf_rng(&s->config,mbedtls_ctr_drbg_random,&s->drbg);
 if(mbedtls_ssl_setup(&s->ssl,&s->config)||mbedtls_ssl_set_hostname(&s->ssl,host))return STEAM_IO_ERROR;
 mbedtls_ssl_set_bio(&s->ssl,s,send_cb,recv_cb,NULL);
 while((rc=mbedtls_ssl_handshake(&s->ssl))!=0){if(!waiting(rc)){
#ifdef PS5PCGL_TRANSPORT_DEBUG
 fprintf(stderr,"handshake=%d flags=%u\n",rc,mbedtls_ssl_get_verify_result(&s->ssl));
#endif
 return mbedtls_ssl_get_verify_result(&s->ssl)?STEAM_IO_CERTIFICATE:STEAM_IO_ERROR;}if((rc=check(s,deadline)))return rc;usleep(4000);}
 return mbedtls_ssl_get_verify_result(&s->ssl)?STEAM_IO_CERTIFICATE:0;
}
int steam_tls_write(SteamTLS *s,const void *data,size_t n,uint64_t deadline){const unsigned char *p=data;while(n){int rc=check(s,deadline);if(rc)return rc;rc=mbedtls_ssl_write(&s->ssl,p,n>4096?4096:n);if(waiting(rc)){usleep(2000);continue;}if(rc<=0)return STEAM_IO_ERROR;p+=rc;n-=(size_t)rc;}return 0;}
int steam_tls_pending(SteamTLS *s){if(s->has_ahead)return 1;int rc=mbedtls_ssl_read(&s->ssl,&s->ahead,1);if(rc==1){s->has_ahead=1;return 1;}return waiting(rc)?0:STEAM_IO_ERROR;}
int steam_tls_read(SteamTLS *s,void *p,size_t n,uint64_t deadline){if(n&&s->has_ahead){*(unsigned char *)p=s->ahead;s->has_ahead=0;return 1;}for(;;){int rc=check(s,deadline);if(rc)return rc;rc=mbedtls_ssl_read(&s->ssl,p,n);if(waiting(rc)){usleep(2000);continue;}return rc==MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY?0:rc<0?STEAM_IO_ERROR:rc;}}
int steam_tls_exact(SteamTLS *s,void *data,size_t n,uint64_t deadline){unsigned char *p=data;while(n){int rc=steam_tls_read(s,p,n,deadline);if(rc<=0)return rc?rc:STEAM_IO_ERROR;p+=rc;n-=(size_t)rc;}return 0;}
void steam_tls_destroy(SteamTLS *s){if(!s)return;np_close(s->fd);mbedtls_ssl_free(&s->ssl);mbedtls_ssl_config_free(&s->config);mbedtls_x509_crt_free(&s->roots);mbedtls_ctr_drbg_free(&s->drbg);mbedtls_entropy_free(&s->entropy);memset(s,0,sizeof(*s));memory_free(s);}
static int line(SteamTLS *s,char *out,size_t cap,uint64_t deadline){size_t n=0;while(n+1<cap){int rc=steam_tls_exact(s,out+n,1,deadline);if(rc)return rc;if(n&&out[n]=='\n'&&out[n-1]=='\r'){out[n-1]=0;return 0;}++n;}return STEAM_IO_LIMIT;}
static int headers(SteamTLS *s,char *out,size_t cap,uint64_t deadline){size_t n=0;while(n+1<cap){int rc=steam_tls_exact(s,out+n,1,deadline);if(rc)return rc;++n;if(n>=4&&!memcmp(out+n-4,"\r\n\r\n",4)){out[n]=0;return 0;}}return STEAM_IO_LIMIT;}
static int header_value(const char *headers,const char *key,char *out,size_t cap){const char *p=strstr(headers,"\r\n");int found=0;size_t k=strlen(key);if(!p)return -1;p+=2;while(*p&&strncmp(p,"\r\n",2)){const char *end=strstr(p,"\r\n");if(!end)return -1;if((size_t)(end-p)>k&&p[k]==':'&&!strncasecmp(p,key,k)){if(found++)return -1;const char *v=p+k+1;while(v<end&&(*v==' '||*v=='\t'))++v;size_t n=(size_t)(end-v);while(n&&(v[n-1]==' '||v[n-1]=='\t'))--n;if(n>=cap)return -1;memcpy(out,v,n);out[n]=0;}p=end+2;}return found;}
/* Extra request headers: complete "Name: value\r\n" lines of printable ASCII, no empty line, <= EXTRA_HEADERS_MAX bytes
 * (Epic eg1 bearer tokens: 4355 B seen live). A "User-Agent:" line replaces the default one (Epic endpoints). */
#define EXTRA_HEADERS_MAX 9216u   /* an Epic eg1 bearer token (up to 8 KiB; 4355 B seen live) plus User-Agent */
static int header_lines(const char *h){if(!h)return 1;size_t n=strlen(h);if(!n||n>EXTRA_HEADERS_MAX||n<2||strcmp(h+n-2,"\r\n"))return !n;for(size_t i=0;i<n;++i){unsigned char c=(unsigned char)h[i];if(c=='\r'){if(h[i+1]!='\n'||!i||h[i-1]=='\n')return 0;}else if(c=='\n'){if(!i||h[i-1]!='\r')return 0;}else if(c<32||c>126)return 0;}return 1;}
static int own_agent(const char *h){if(!h)return 0;for(const char *p=h;*p;){if(!strncasecmp(p,"User-Agent:",11))return 1;const char *e=strstr(p,"\r\n");if(!e)return 0;p=e+2;}return 0;}
static int printable(const char *v){if(!v||!*v||strlen(v)>128)return 0;for(const char *p=v;*p;++p)if((unsigned char)*p<32||(unsigned char)*p>126)return 0;return 1;}
static int http_get_ex(const char *host,unsigned port,const char *path,const char *accept,const char *extra,size_t limit,atomic_int *cancelled,unsigned char **out,size_t *length,int *status,unsigned *retry_after){
 if(retry_after)*retry_after=0;
 if(!path||path[0]!='/'||strchr(path,'\r')||strchr(path,'\n')||!limit||limit>STEAM_MESSAGE_LIMIT)return STEAM_IO_PROTOCOL;
 if(!host||(accept&&!printable(accept))||!header_lines(extra))return STEAM_IO_PROTOCOL;
 SteamTLS *s=steam_tls_create(cancelled);if(!s)return STEAM_IO_LIMIT;unsigned char *body=NULL;uint64_t deadline=np_milliseconds()+15000;int rc=steam_tls_open(s,host,port,deadline);if(rc)goto done;
 if(!accept)accept=!strcmp(host,"shared.fastly.steamstatic.com")?"image/jpeg, image/png":"application/json";
 /* The request may carry credentials (extra headers): wiped on every path right after sending. */
 char request[EXTRA_HEADERS_MAX+2048];int n=snprintf(request,sizeof(request),"GET %s HTTP/1.1\r\nHost: %s\r\n%sAccept: %s\r\nAccept-Encoding: identity\r\nConnection: close\r\n%s\r\n",path,host,own_agent(extra)?"":"User-Agent: PS5PCGameLauncher/1\r\n",accept,extra?extra:"");if(n<0||(size_t)n>=sizeof(request)){wipe(request,sizeof(request));rc=STEAM_IO_LIMIT;goto done;}
 rc=steam_tls_write(s,request,(size_t)n,deadline);wipe(request,sizeof(request));if(rc)goto done;
 char hdr[8192],value[256],transfer[64];if((rc=headers(s,hdr,sizeof(hdr),deadline)))goto done;
 if(sscanf(hdr,"HTTP/1.%*u %d",status)!=1){rc=STEAM_IO_PROTOCOL;goto done;}
 /* Retry-After as delta-seconds only (an HTTP date counts as unknown, 0), capped at one hour. */
 if(retry_after&&header_value(hdr,"Retry-After",value,sizeof(value))==1){unsigned long v=0;size_t k=0;while(value[k]>='0'&&value[k]<='9'&&k<9)v=v*10+(unsigned long)(value[k++]-'0');if(k&&!value[k])*retry_after=v>3600?3600u:(unsigned)v;}
 int has_length=header_value(hdr,"Content-Length",value,sizeof(value)),chunked=header_value(hdr,"Transfer-Encoding",transfer,sizeof(transfer));
 if(has_length<0||chunked<0||(has_length&&chunked)||(chunked&&strcasecmp(transfer,"chunked"))){rc=STEAM_IO_PROTOCOL;goto done;}
 /* A validated Content-Length sizes the body exactly (O20, research/PEERS_2026-12-12.md); chunked and close-delimited bodies
  * keep the caller's limit. */
 unsigned long long known=0;if(has_length){char *end=NULL;known=strtoull(value,&end,10);if(!*value||!end||*end||value[0]=='-'||known>limit){rc=STEAM_IO_LIMIT;goto done;}}
 body=memory_alloc((has_length?(size_t)known:limit)+1);if(!body){rc=STEAM_IO_LIMIT;goto done;}size_t used=0;
 if(has_length){used=(size_t)known;if((rc=steam_tls_exact(s,body,used,deadline)))goto done;}
 else if(chunked){for(;;){char raw[128],*end;if((rc=line(s,raw,sizeof(raw),deadline)))goto done;unsigned long long size=strtoull(raw,&end,16);if(end==raw||(*end&&*end!=';')||raw[0]=='-'||size>limit-used){rc=STEAM_IO_LIMIT;goto done;}if(!size){unsigned trailers=0;do{if((rc=line(s,raw,sizeof(raw),deadline)))goto done;if(++trailers>32){rc=STEAM_IO_LIMIT;goto done;}}while(*raw);break;}if((rc=steam_tls_exact(s,body+used,(size_t)size,deadline)))goto done;used+=(size_t)size;char crlf[2];if((rc=steam_tls_exact(s,crlf,2,deadline)))goto done;if(memcmp(crlf,"\r\n",2)){rc=STEAM_IO_PROTOCOL;goto done;}}}
 else{while(used<limit){int got=steam_tls_read(s,body+used,limit-used,deadline);if(got<0){rc=got;goto done;}if(!got)break;used+=(size_t)got;}if(used==limit){unsigned char extra;int got=steam_tls_read(s,&extra,1,deadline);if(got!=0){rc=got<0?got:STEAM_IO_LIMIT;goto done;}}}
 body[used]=0;*out=body;*length=used;body=NULL;rc=0;
 done:memory_free(body);steam_tls_destroy(s);return rc;
}
int steam_http_get(const char *host,const char *path,size_t limit,atomic_int *cancelled,unsigned char **out,size_t *length,int *status){return http_get_ex(host,443,path,NULL,NULL,limit,cancelled,out,length,status,NULL);}
int steam_http_get_headers(const char *host,const char *path,const char *accept,const char *extra_headers,size_t limit,atomic_int *cancelled,unsigned char **out,size_t *length,int *status){if(!accept)return STEAM_IO_PROTOCOL;return http_get_ex(host,443,path,accept,extra_headers,limit,cancelled,out,length,status,NULL);}
int steam_http_get_retry(const char *host,const char *path,const char *accept,const char *extra_headers,size_t limit,atomic_int *cancelled,unsigned char **out,size_t *length,int *status,unsigned *retry_after){if(!accept)return STEAM_IO_PROTOCOL;return http_get_ex(host,443,path,accept,extra_headers,limit,cancelled,out,length,status,retry_after);}
#ifdef STEAM_TRANSPORT_TEST
int steam_test_http_get(const char *host,unsigned port,const char *path,size_t limit,atomic_int *cancelled,unsigned char **out,size_t *length,int *status){return http_get_ex(host,port,path,NULL,NULL,limit,cancelled,out,length,status,NULL);}
int steam_test_http_get_headers(const char *host,unsigned port,const char *path,const char *accept,const char *extra_headers,size_t limit,atomic_int *cancelled,unsigned char **out,size_t *length,int *status){if(!accept)return STEAM_IO_PROTOCOL;return http_get_ex(host,port,path,accept,extra_headers,limit,cancelled,out,length,status,NULL);}
#endif

int steam_ws_upgrade(SteamTLS *s,const char *host,unsigned port,uint64_t deadline){
 unsigned char nonce[16],digest[20];char key[32],expected[40],seed[100],request[1024],hdr[8192],value[128];size_t n=0;
 if(np_random(nonce,sizeof(nonce))||mbedtls_base64_encode((unsigned char *)key,sizeof(key),&n,nonce,sizeof(nonce)))return STEAM_IO_ERROR;key[n]=0;
 int len=snprintf(seed,sizeof(seed),"%s258EAFA5-E914-47DA-95CA-C5AB0DC85B11",key);if(len<0||mbedtls_sha1((const unsigned char *)seed,(size_t)len,digest)||mbedtls_base64_encode((unsigned char *)expected,sizeof(expected),&n,digest,sizeof(digest)))return STEAM_IO_ERROR;expected[n]=0;
 len=snprintf(request,sizeof(request),"GET /cmsocket/ HTTP/1.1\r\nHost: %s:%u\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n",host,port,key);
 if(len<0||(size_t)len>=sizeof(request))return STEAM_IO_LIMIT;int rc=steam_tls_write(s,request,(size_t)len,deadline);if(rc)return rc;if((rc=headers(s,hdr,sizeof(hdr),deadline)))return rc;
 int status;if(sscanf(hdr,"HTTP/1.%*u %d",&status)!=1||status!=101||header_value(hdr,"Sec-WebSocket-Accept",value,sizeof(value))!=1||strcmp(value,expected))return STEAM_IO_PROTOCOL;
 if(header_value(hdr,"Upgrade",value,sizeof(value))!=1||strcasecmp(value,"websocket")||header_value(hdr,"Connection",value,sizeof(value))!=1||strcasecmp(value,"Upgrade"))return STEAM_IO_PROTOCOL;return 0;
}
int steam_ws_send(SteamTLS *s,unsigned opcode,const void *data,size_t size,uint64_t deadline){
 if(size>STEAM_MESSAGE_LIMIT||(opcode>=8&&size>125))return STEAM_IO_LIMIT;unsigned char h[14],mask[4];if(np_random(mask,4))return STEAM_IO_ERROR;size_t n=2;h[0]=(unsigned char)(128|opcode);
 if(size<126)h[1]=(unsigned char)(128|size);else if(size<=65535){h[1]=128|126;h[n++]=(unsigned char)(size>>8);h[n++]=(unsigned char)size;}else{h[1]=128|127;for(unsigned i=0;i<8;++i)h[n++]=(unsigned char)((uint64_t)size>>(56-8*i));}
 memcpy(h+n,mask,4);n+=4;int rc=steam_tls_write(s,h,n,deadline);if(rc)return rc;const unsigned char *p=data;unsigned char chunk[4096];for(size_t at=0;at<size;){n=size-at;if(n>sizeof(chunk))n=sizeof(chunk);for(size_t i=0;i<n;++i)chunk[i]=p[at+i]^mask[(at+i)%4];rc=steam_tls_write(s,chunk,n,deadline);if(rc)return rc;at+=n;}return 0;
}
int steam_ws_receive(SteamTLS *s,unsigned char **out,size_t *size,uint64_t deadline){
 unsigned char *message=NULL;size_t used=0;int started=0,rc;
 for(;;){unsigned char h[2],ext[8];if((rc=steam_tls_exact(s,h,2,deadline)))goto bad;unsigned opcode=h[0]&15,fin=h[0]&128;if((h[0]&112)||(h[1]&128)){rc=STEAM_IO_PROTOCOL;goto bad;}uint64_t n=h[1]&127;
  if(n==126){if((rc=steam_tls_exact(s,ext,2,deadline)))goto bad;n=(uint64_t)ext[0]*256+ext[1];if(n<126){rc=STEAM_IO_PROTOCOL;goto bad;}}
  else if(n==127){if((rc=steam_tls_exact(s,ext,8,deadline)))goto bad;n=0;for(unsigned i=0;i<8;++i)n=(n<<8)|ext[i];if(n<=65535||(ext[0]&128)){rc=STEAM_IO_PROTOCOL;goto bad;}}
  if(opcode>=8){if(!fin||n>125){rc=STEAM_IO_PROTOCOL;goto bad;}unsigned char control[125];if((rc=steam_tls_exact(s,control,(size_t)n,deadline)))goto bad;if(opcode==8){rc=STEAM_IO_ERROR;goto bad;}if(opcode==9){if((rc=steam_ws_send(s,10,control,(size_t)n,deadline)))goto bad;}else if(opcode!=10){rc=STEAM_IO_PROTOCOL;goto bad;}continue;}
  if((opcode!=2&&opcode!=0)||(started?(opcode!=0):(opcode!=2))||n>STEAM_MESSAGE_LIMIT-used){rc=STEAM_IO_PROTOCOL;goto bad;}
  started=1;unsigned char *next=memory_realloc(message,used+(size_t)n+1);if(!next){rc=STEAM_IO_LIMIT;goto bad;}message=next;
  if((rc=steam_tls_exact(s,message+used,(size_t)n,deadline)))goto bad;used+=(size_t)n;if(fin){message[used]=0;*out=message;*size=used;return 0;}
 }
 bad:if(message)memset(message,0,used);memory_free(message);return rc;
}
