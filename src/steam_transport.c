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
#include <pthread.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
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
static int hostname(const char *host){size_t n=host?strnlen(host,254):0;if(!n||n>253)return 0;for(size_t i=0;i<n;++i)if(!((host[i]>='a'&&host[i]<='z')||(host[i]>='0'&&host[i]<='9')||host[i]=='.'||host[i]=='-'))return 0;return 1;}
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
static int line(SteamTLS *s,char *out,size_t cap,uint64_t deadline){size_t n=0;while(n+1<cap){int rc=steam_tls_exact(s,out+n,1,deadline);if(rc)return rc;
 if(n&&out[n-1]=='\r'){if(out[n]!='\n')return STEAM_IO_PROTOCOL;out[n-1]=0;return 0;}
 if(!out[n]||out[n]=='\n')return STEAM_IO_PROTOCOL;++n;}return STEAM_IO_LIMIT;}
static int headers(SteamTLS *s,char *out,size_t cap,uint64_t deadline,int *started){size_t n=0;while(n+1<cap){int rc=steam_tls_exact(s,out+n,1,deadline);if(rc)return rc;
 if(started)*started=1;if(!out[n])return STEAM_IO_PROTOCOL;++n;if(n>=4&&!memcmp(out+n-4,"\r\n\r\n",4)){out[n]=0;return 0;}}return STEAM_IO_LIMIT;}
static int header_value(const char *headers,const char *key,char *out,size_t cap){const char *p=strstr(headers,"\r\n");int found=0;size_t k=strlen(key);if(!p)return -1;p+=2;while(*p&&strncmp(p,"\r\n",2)){const char *end=strstr(p,"\r\n");if(!end)return -1;if((size_t)(end-p)>k&&p[k]==':'&&!strncasecmp(p,key,k)){if(found++)return -1;const char *v=p+k+1;while(v<end&&(*v==' '||*v=='\t'))++v;size_t n=(size_t)(end-v);while(n&&(v[n-1]==' '||v[n-1]=='\t'))--n;if(n>=cap)return -1;memcpy(out,v,n);out[n]=0;}p=end+2;}return found;}
/* Extra request headers: complete "Name: value\r\n" lines of printable ASCII, no empty line, <= EXTRA_HEADERS_MAX bytes
 * (Epic eg1 bearer tokens: 4355 B seen live). A "User-Agent:" line replaces the default one (Epic endpoints). */
#define EXTRA_HEADERS_MAX 9216u   /* an Epic eg1 bearer token (up to 8 KiB; 4355 B seen live) plus User-Agent */
static int printable(const char *v){if(!v||!*v||strnlen(v,129)>128)return 0;for(const char *p=v;*p;++p)if((unsigned char)*p<32||(unsigned char)*p>126)return 0;return 1;}
static int digit(char c){return c>='0'&&c<='9';}
static int date_digits(const char *p,unsigned n){int v=0;for(unsigned i=0;i<n;++i){if(!digit(p[i]))return -1;v=v*10+p[i]-'0';}return v;}
static int date_word(const char *p,const char *words){for(int i=0;*words;words+=3,++i)if(!memcmp(p,words,3))return i;return -1;}
static int http_date(const char *v,time_t now,int64_t *stamp){
 static const char *const weekdays[]={"Sunday","Monday","Tuesday","Wednesday","Thursday","Friday","Saturday"};
 const char *time_part;int weekday,day,mon,year;size_t n=strlen(v);
 const char *months="JanFebMarAprMayJunJulAugSepOctNovDec";
 if(n==29&&!memcmp(v+3,", ",2)&&v[7]==' '&&v[11]==' '&&v[16]==' '&&!strcmp(v+25," GMT")){
  weekday=date_word(v,"SunMonTueWedThuFriSat");day=date_digits(v+5,2);mon=date_word(v+8,months);year=date_digits(v+12,4);time_part=v+17;
 }else if(n==24&&v[3]==' '&&v[7]==' '&&v[10]==' '&&v[19]==' '){
  weekday=date_word(v,"SunMonTueWedThuFriSat");day=date_digits(v+(v[8]==' '?9:8),v[8]==' '?1:2);
  mon=date_word(v+4,months);year=date_digits(v+20,4);time_part=v+11;
 }else{
  const char *comma=strchr(v,',');if(!comma)return 0;size_t len=(size_t)(comma-v);
  weekday=-1;for(int i=0;i<7;++i)if(len==strlen(weekdays[i])&&!memcmp(v,weekdays[i],len))weekday=i;
  const char *p=comma+1;if(n-len!=24||p[0]!=' '||p[3]!='-'||p[7]!='-'||p[10]!=' '||strcmp(p+19," GMT"))return 0;
  day=date_digits(p+1,2);mon=date_word(p+4,months);year=date_digits(p+8,2);time_part=p+11;
  struct tm current;if(year<0||!gmtime_r(&now,&current))return 0;int this_year=current.tm_year+1900;
  year+=(this_year/100)*100;if(year<this_year-49)year+=100;
  if(year>this_year+50)year-=100;
  if(year==this_year+50){
   int month_day=(mon+1)*32+day,current_day=(current.tm_mon+1)*32+current.tm_mday;
   int clock=(date_digits(time_part,2)*60+date_digits(time_part+3,2))*60+date_digits(time_part+6,2);
   if(month_day>current_day||(month_day==current_day&&clock>(current.tm_hour*60+current.tm_min)*60+current.tm_sec))year-=100;
  }
 }
 if(time_part[2]!=':'||time_part[5]!=':')return 0;
 int hour=date_digits(time_part,2),min=date_digits(time_part+3,2),sec=date_digits(time_part+6,2);
 if(weekday<0||day<1||mon<0||year<1||year>9999||hour<0||hour>23||min<0||min>59||sec<0||sec>60)return 0;
 static const int before_month[]={0,31,59,90,120,151,181,212,243,273,304,334,365};
 int leap=year%4==0&&(year%100!=0||year%400==0),y=year-1;
 if(day>before_month[mon+1]-before_month[mon]+(leap&&mon==1))return 0;
 /* Gregorian days since 0001-01-01 (a Monday), then seconds since the Unix epoch. */
 int days=y*365+y/4-y/100+y/400+before_month[mon]+(leap&&mon>1)+day-1;
 if((days+1)%7!=weekday)return 0;
 *stamp=(int64_t)(days-719162)*86400+(hour*60+min)*60+sec;return 1;
}
unsigned steam_http_retry_after(const char *value,unsigned cap){
 if(!value||!*value||!cap)return 0;
 if(digit(*value)){
  unsigned n=0;for(const char *p=value;*p;++p){if(!digit(*p))return 0;unsigned d=(unsigned)(*p-'0');
   n=n>cap/10||(n==cap/10&&d>cap%10)?cap:n*10+d;}
  return n?n:1;
 }
 time_t now=time(NULL);int64_t stamp;if(now==(time_t)-1||!http_date(value,now,&stamp))return 0;
 double seconds=(double)stamp-(double)now;return seconds<1?1:seconds>=cap?cap:(unsigned)seconds;
}
#define HTTP_IDLE_MS 15000u
#define HTTP_HOST_SLOTS 4u
typedef struct {SteamTLS *tls;char host[254];unsigned port;uint64_t expires;} HttpConnection;
typedef struct {HttpConnection connections[HTTP_HOST_SLOTS];unsigned depth;} HttpPool;
static pthread_once_t http_once=PTHREAD_ONCE_INIT;
static pthread_key_t http_key;
static int http_key_ready;
static void http_drop(HttpConnection *c){steam_tls_destroy(c->tls);c->tls=NULL;}
static void http_pool_free(void *ptr){
 HttpPool *p=ptr;if(!p)return;
 for(unsigned i=0;i<HTTP_HOST_SLOTS;++i)http_drop(&p->connections[i]);
 memory_free(p);
}
static void http_key_init(void){http_key_ready=!pthread_key_create(&http_key,http_pool_free);}
static HttpPool *http_pool(void){pthread_once(&http_once,http_key_init);return http_key_ready?pthread_getspecific(http_key):NULL;}
void steam_http_worker_begin(void){
 HttpPool *p=http_pool();if(p){++p->depth;return;}if(!http_key_ready)return;
 p=memory_calloc(1,sizeof(*p));if(p){p->depth=1;if(pthread_setspecific(http_key,p))memory_free(p);}
}
void steam_http_worker_end(void){
 HttpPool *p=http_pool();if(p&&p->depth&&!--p->depth&&!pthread_setspecific(http_key,NULL))http_pool_free(p);
}
static uint64_t http_expire(HttpPool *p,uint64_t now){
 uint64_t next=0;
 for(unsigned i=0;i<HTTP_HOST_SLOTS;++i){HttpConnection *c=&p->connections[i];if(!c->tls)continue;
  if(c->expires<=now)http_drop(c);else if(!next||c->expires<next)next=c->expires;}
 return next;
}
unsigned steam_http_worker_idle_ms(void){
 HttpPool *p=http_pool();if(!p)return 0;
 uint64_t now=np_milliseconds(),next=http_expire(p,now);return next?(unsigned)(next-now):0;
}
static HttpConnection *http_connection(HttpPool *p,const char *host,unsigned port){
 http_expire(p,np_milliseconds());HttpConnection *slot=NULL;
 for(unsigned i=0;i<HTTP_HOST_SLOTS;++i){HttpConnection *c=&p->connections[i];
  if(c->tls&&c->port==port&&!strcmp(c->host,host))return c;
  if(!slot||!c->tls||(slot->tls&&c->expires<slot->expires))slot=c;}
 http_drop(slot);strcpy(slot->host,host);slot->port=port;return slot;
}
static int http_token(char c){
 return digit(c)||(c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c&&strchr("!#$%&'*+-.^_`|~",c));
}
/* Validate caller-supplied request fields and reserve authority and framing for the transport. */
static int extra_agent(const char *p){
 if(!p)return 0;if(strnlen(p,EXTRA_HEADERS_MAX+1)>EXTRA_HEADERS_MAX)return -1;
 static const char *const reserved[]={"Host","Connection","Content-Length","Transfer-Encoding","Upgrade","Expect"};
 int agent=0;
 while(*p){
  const char *name=p;while(http_token(*p))++p;size_t n=(size_t)(p-name);
  if(!n||*p++!=':')return -1;
  for(unsigned i=0;i<sizeof(reserved)/sizeof(*reserved);++i)if(n==strlen(reserved[i])&&!strncasecmp(name,reserved[i],n))return -1;
  if(n==10&&!strncasecmp(name,"User-Agent",n))agent=1;
  while((unsigned char)*p>=32&&(unsigned char)*p<=126)++p;
  if(p[0]!='\r'||p[1]!='\n')return -1;p+=2;
 }
 return agent;
}
static int http_field(char *line,char **value){
 char *p=line;while(http_token(*p))++p;if(p==line||*p!=':')return 0;*p++=0;
 while(*p==' '||*p=='\t')++p;
 char *end=p;
 for(;*end;++end)if(((unsigned char)*end<32&&*end!='\t')||*end==127)return 0;
 while(end>p&&(end[-1]==' '||end[-1]=='\t'))--end;*end=0;
 *value=p;return 1;
}
static int framing_field(const char *name){
 return !strcasecmp(name,"Content-Length")||!strcasecmp(name,"Transfer-Encoding")||!strcasecmp(name,"Connection");
}
typedef struct {int status,has_length,chunked,keep;size_t length;unsigned retry;} HttpResponse;
static int http_parse(char *header,size_t limit,HttpResponse *r){
 char *end=strstr(header,"\r\n");if(!end||end-header<12)return STEAM_IO_PROTOCOL;*end=0;
 if(strncmp(header,"HTTP/1.",7)||(header[7]!='0'&&header[7]!='1')||header[8]!=' '||
    !digit(header[9])||!digit(header[10])||!digit(header[11])||(header[12]&&header[12]!=' '))return STEAM_IO_PROTOCOL;
 for(char *p=header+12;*p;++p)if(((unsigned char)*p<32&&*p!='\t')||*p==127)return STEAM_IO_PROTOCOL;
 r->status=date_digits(header+9,3);if(r->status<200||r->status>599)return STEAM_IO_PROTOCOL;
 int closing=0,keep10=0,has_retry=0;unsigned count=0;
 for(char *p=end+2;strncmp(p,"\r\n",2);p=end+2){
  end=strstr(p,"\r\n");if(!end)return STEAM_IO_PROTOCOL;if(++count>64)return STEAM_IO_LIMIT;
  *end=0;char *v;if(!http_field(p,&v))return STEAM_IO_PROTOCOL;
  if(!strcasecmp(p,"Content-Length")){
   if(r->has_length||!*v)return STEAM_IO_PROTOCOL;r->has_length=1;
   for(;*v;++v){if(!digit(*v))return STEAM_IO_PROTOCOL;size_t d=(size_t)(*v-'0');
    if(r->length>SIZE_MAX/10||(r->length==SIZE_MAX/10&&d>SIZE_MAX%10))return STEAM_IO_LIMIT;r->length=r->length*10+d;}
  }else if(!strcasecmp(p,"Transfer-Encoding")){
   if(r->chunked||header[7]=='0'||strcasecmp(v,"chunked"))return STEAM_IO_PROTOCOL;r->chunked=1;
  }else if(!strcasecmp(p,"Connection")){
   while(*v){
    while(*v==' '||*v=='\t'||*v==',')++v;
    char *start=v;while(http_token(*v))++v;size_t n=(size_t)(v-start);
    if(n==5&&!strncasecmp(start,"close",5))closing=1;
    if(n==10&&!strncasecmp(start,"keep-alive",10))keep10=1;
    while(*v==' '||*v=='\t')++v;if(*v&&*v!=',')return STEAM_IO_PROTOCOL;
   }
  }else if(!strcasecmp(p,"Retry-After")){r->retry=has_retry?0:steam_http_retry_after(v,3600u);has_retry=1;}
 }
 if(r->has_length&&r->chunked)return STEAM_IO_PROTOCOL;
 if(r->status==204&&(r->length||r->chunked))return STEAM_IO_PROTOCOL;
 if(r->status!=304&&r->length>limit)return STEAM_IO_LIMIT;
 r->keep=!closing&&(header[7]=='1'||keep10)&&(r->has_length||r->chunked||r->status==204);
 if(r->status==304||(r->status==204&&r->has_length))r->keep=0;
 return 0;
}
static int http_chunk_size(SteamTLS *s,size_t *size,size_t limit,uint64_t deadline){
 char raw[256];int rc=line(s,raw,sizeof(raw),deadline);if(rc)return rc;
 const char *p=raw;size_t n=0;
 for(;*p;++p){unsigned d=digit(*p)?(unsigned)(*p-'0'):*p>='a'&&*p<='f'?(unsigned)(*p-'a'+10):*p>='A'&&*p<='F'?(unsigned)(*p-'A'+10):16u;
  if(d==16)break;if(n>limit/16||(n==limit/16&&d>limit%16))return STEAM_IO_LIMIT;n=n*16+d;}
 if(p==raw)return STEAM_IO_PROTOCOL;
 while(*p==' '||*p=='\t')++p;
 if(*p&&*p!=';')return STEAM_IO_PROTOCOL;
 for(;*p;++p)if(((unsigned char)*p<32&&*p!='\t')||*p==127)return STEAM_IO_PROTOCOL;
 *size=n;if(n)return 0;
 for(unsigned i=0;;++i){if((rc=line(s,raw,sizeof(raw),deadline)))return rc;if(!*raw)return 0;if(i==32)return STEAM_IO_LIMIT;
  char *value;if(!http_field(raw,&value)||framing_field(raw))return STEAM_IO_PROTOCOL;}
}
static int http_body(SteamTLS *s,const HttpResponse *r,unsigned char *body,size_t limit,size_t *used,uint64_t deadline){
 if(r->status==204||r->status==304)return 0;
 if(r->has_length){*used=r->length;return steam_tls_exact(s,body,r->length,deadline);}
 if(r->chunked){
  for(;;){
   size_t n;int rc=http_chunk_size(s,&n,limit-*used,deadline);if(rc||!n)return rc;
   if((rc=steam_tls_exact(s,body+*used,n,deadline)))return rc;*used+=n;
   char crlf[2];if((rc=steam_tls_exact(s,crlf,2,deadline)))return rc;if(memcmp(crlf,"\r\n",2))return STEAM_IO_PROTOCOL;
  }
 }
 while(*used<limit){int got=steam_tls_read(s,body+*used,limit-*used,deadline);if(got<=0)return got;*used+=(size_t)got;}
 unsigned char extra;int got=steam_tls_read(s,&extra,1,deadline);return got>0?STEAM_IO_LIMIT:got;
}
static int http_request(SteamTLS *s,const char *request,size_t request_size,size_t limit,uint64_t deadline,
                        unsigned char **out,size_t *length,int *status,unsigned *retry_after,int *started,int *keep){
 int rc=steam_tls_write(s,request,request_size,deadline);if(rc)return rc;
 char hdr[8192];if((rc=headers(s,hdr,sizeof(hdr),deadline,started)))return rc;
 HttpResponse r={0};if((rc=http_parse(hdr,limit,&r)))return rc;
 *status=r.status;if(retry_after)*retry_after=r.retry;
 size_t used=0,cap=r.status==204||r.status==304?0:r.has_length?r.length:limit;
 unsigned char *body=memory_alloc(cap+1);if(!body)return STEAM_IO_LIMIT;
 rc=http_body(s,&r,body,limit,&used,deadline);
 /* Bytes after a correctly framed response (padding, a stray CRLF, an unsolicited response) only end the reuse:
  * the socket and the bytes are dropped together, the framed body is returned. */
 if(!rc&&*keep&&r.keep){if(steam_tls_pending(s))*keep=0;}else *keep=0;
 if(rc){memory_free(body);return rc;}
 body[used]=0;*out=body;*length=used;return 0;
}
static int http_get_ex(HttpPool *pool,const char *host,unsigned port,const char *path,const char *accept,const char *extra,size_t limit,
                       atomic_int *cancelled,unsigned char **out,size_t *length,int *status,unsigned *retry_after){
 if(retry_after)*retry_after=0;
 if(!out||!length||!status||!cancelled)return STEAM_IO_PROTOCOL;*out=NULL;*length=0;*status=0;
 size_t pn=path?strnlen(path,8193):0;
 int agent=extra_agent(extra);
 if(!pn||pn>8192||path[0]!='/'||!limit||limit>STEAM_MESSAGE_LIMIT||!hostname(host)||!port||port>65535||
    (accept&&!printable(accept))||agent<0)return STEAM_IO_PROTOCOL;
 for(size_t i=0;i<pn;++i)if((unsigned char)path[i]<=32||(unsigned char)path[i]>=127)return STEAM_IO_PROTOCOL;
 if(!accept)accept=!strcmp(host,"shared.fastly.steamstatic.com")?"image/jpeg, image/png":"application/json";
 if(atomic_load(cancelled))return STEAM_IO_CANCELLED;
 HttpConnection *connection=pool?http_connection(pool,host,port):NULL;
 /* The request may carry credentials. Keep it only for this GET and its possible reconnect. */
 char request[EXTRA_HEADERS_MAX+2048];int n=snprintf(request,sizeof(request),
  "GET %s HTTP/1.1\r\nHost: %s\r\n%sAccept: %s\r\nAccept-Encoding: identity\r\nConnection: %s\r\n%s\r\n",
  path,host,agent?"":"User-Agent: PS5PCGameLauncher/1\r\n",accept,connection?"keep-alive":"close",extra?extra:"");
 int rc=STEAM_IO_LIMIT;if(n<0||(size_t)n>=sizeof(request))goto done;
 uint64_t deadline=np_milliseconds()+15000;
 for(;;){
  if(connection&&connection->tls&&steam_tls_pending(connection->tls))http_drop(connection);
  SteamTLS *s=connection?connection->tls:NULL;int reused=s!=NULL;
  if(!s){
   s=steam_tls_create(cancelled);if(!s){rc=STEAM_IO_LIMIT;break;}
   rc=steam_tls_open(s,host,port,deadline);if(rc){steam_tls_destroy(s);break;}
  }
  s->cancelled=cancelled;int started=0,keep=connection!=NULL;
  rc=http_request(s,request,(size_t)n,limit,deadline,out,length,status,retry_after,&started,&keep);
  if(connection&&!rc&&keep){s->cancelled=NULL;connection->tls=s;connection->expires=np_milliseconds()+HTTP_IDLE_MS;break;}
  if(connection)connection->tls=NULL;steam_tls_destroy(s);
  /* Replay a GET once when an idle connection closes before any reply bytes arrive. */
  if(!reused||started||rc!=STEAM_IO_ERROR)break;
 }
 done:wipe(request,sizeof(request));return rc;
}
int steam_http_get(const char *host,const char *path,size_t limit,atomic_int *cancelled,unsigned char **out,size_t *length,int *status){return http_get_ex(NULL,host,443,path,NULL,NULL,limit,cancelled,out,length,status,NULL);}
int steam_http_get_headers(const char *host,const char *path,const char *accept,const char *extra_headers,size_t limit,atomic_int *cancelled,unsigned char **out,size_t *length,int *status){if(!accept)return STEAM_IO_PROTOCOL;return http_get_ex(NULL,host,443,path,accept,extra_headers,limit,cancelled,out,length,status,NULL);}
int steam_http_get_persistent(const char *host,const char *path,const char *accept,const char *extra_headers,size_t limit,atomic_int *cancelled,unsigned char **out,size_t *length,int *status){if(!accept)return STEAM_IO_PROTOCOL;return http_get_ex(http_pool(),host,443,path,accept,extra_headers,limit,cancelled,out,length,status,NULL);}
int steam_http_get_retry(const char *host,const char *path,const char *accept,const char *extra_headers,size_t limit,atomic_int *cancelled,unsigned char **out,size_t *length,int *status,unsigned *retry_after){if(!accept)return STEAM_IO_PROTOCOL;return http_get_ex(NULL,host,443,path,accept,extra_headers,limit,cancelled,out,length,status,retry_after);}
#ifdef STEAM_TRANSPORT_TEST
int steam_test_http_get(const char *host,unsigned port,const char *path,size_t limit,atomic_int *cancelled,unsigned char **out,size_t *length,int *status){return http_get_ex(NULL,host,port,path,NULL,NULL,limit,cancelled,out,length,status,NULL);}
int steam_test_http_get_headers(const char *host,unsigned port,const char *path,const char *accept,const char *extra_headers,size_t limit,atomic_int *cancelled,unsigned char **out,size_t *length,int *status){if(!accept)return STEAM_IO_PROTOCOL;return http_get_ex(NULL,host,port,path,accept,extra_headers,limit,cancelled,out,length,status,NULL);}
#endif

int steam_ws_upgrade(SteamTLS *s,const char *host,unsigned port,uint64_t deadline){
 unsigned char nonce[16],digest[20];char key[32],expected[40],seed[100],request[1024],hdr[8192],value[128];size_t n=0;
 if(np_random(nonce,sizeof(nonce))||mbedtls_base64_encode((unsigned char *)key,sizeof(key),&n,nonce,sizeof(nonce)))return STEAM_IO_ERROR;key[n]=0;
 int len=snprintf(seed,sizeof(seed),"%s258EAFA5-E914-47DA-95CA-C5AB0DC85B11",key);if(len<0||mbedtls_sha1((const unsigned char *)seed,(size_t)len,digest)||mbedtls_base64_encode((unsigned char *)expected,sizeof(expected),&n,digest,sizeof(digest)))return STEAM_IO_ERROR;expected[n]=0;
 len=snprintf(request,sizeof(request),"GET /cmsocket/ HTTP/1.1\r\nHost: %s:%u\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n",host,port,key);
 if(len<0||(size_t)len>=sizeof(request))return STEAM_IO_LIMIT;int rc=steam_tls_write(s,request,(size_t)len,deadline);if(rc)return rc;if((rc=headers(s,hdr,sizeof(hdr),deadline,NULL)))return rc;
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
