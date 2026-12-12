/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(epic): Epic OAuth: device code QR login, authorization code, token refresh | OAuth Epic: logowanie kodem urządzenia (QR), kod autoryzacyjny, odświeżanie tokenu */
#include "epic_auth.h"
#include "steam_transport.h"
#include "memory_budget.h"
#include "net_platform.h"
#include "session_store.h"
#include "game_id.h"
#include "../third_party/cjson/cJSON.h"
#include <mbedtls/base64.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
/* Public client credentials of the Epic Games Launcher and the Fortnite Switch client (Legendary egs.py,
 * EpicResearch auth_clients.md). Constants only; never logged or shown. */
#define ACCOUNT_HOST "account-public-service-prod03.ol.epicgames.com"
#define OWNERSHIP_HOST "ecommerceintegration-public-service-ecomprod02.ol.epicgames.com"
#define USER_AGENT "UELauncher/11.0.1-14907503+++Portal+Release-Live Windows/10.0.19041.1.256.64bit"
#define TOKEN_PATH "/account/api/oauth/token"
static const char *const client_id[2]={"34a02cf8f4414e29b15921876da36f9a","98f7e42c2e3a4f86a74eb43fbb41ed39"};
static const char *const client_secret[2]={"daafbccc737745039dffe53d94fc76cf","0a2449a2-001a-451e-afec-3e812901c4d7"};
static const char code_url[]="https://www.epicgames.com/id/login?redirectUrl=https%3A%2F%2Fwww.epicgames.com%2Fid%2Fapi%2Fredirect%3FclientId%3D34a02cf8f4414e29b15921876da36f9a%26responseType%3Dcode";
enum {REQUEST_MS=15000,SLICE_MS=20,TRANSIENT_MAX=3,INTERVAL_MAX=60,RETRY_AFTER_MAX=60,HEADER_LIMIT=8192};
#ifdef EPIC_AUTH_TEST
unsigned epic_test_second_ms=1000;int64_t epic_test_now;size_t epic_test_residue;
#define SECOND_MS ((uint64_t)epic_test_second_ms)
static int64_t now_s(void){return epic_test_now?epic_test_now:(int64_t)time(NULL);}
#else
#define SECOND_MS 1000u
static int64_t now_s(void){return (int64_t)time(NULL);}
#endif
static void wipe(void *data,size_t size){volatile unsigned char *p=data;while(size--)*p++=0;}
/* Saturating now+margin (callers may pass any int64; signed overflow is UB). */
static int64_t sat_add(int64_t a,int64_t b){return b>0&&a>INT64_MAX-b?INT64_MAX:b<0&&a<INT64_MIN-b?INT64_MIN:a+b;}
void epic_token_wipe(EpicToken *t){if(t)wipe(t,sizeof(*t));}
void epic_device_wipe(EpicDeviceAuth *d){if(d)wipe(d,sizeof(*d));}
void epic_auth_call_reset(EpicAuthCall *c){if(!c)return;c->stage=c->http_status=c->numeric_error=0;c->retry_after_s=0;wipe(c->continuation_url,sizeof(c->continuation_url));}
static int hex32(const char *s){if(!s)return 0;size_t n=0;for(;s[n];++n)if(n>=EPIC_ACCOUNT_ID_LEN||!((s[n]>='0'&&s[n]<='9')||(s[n]>='a'&&s[n]<='f')))return 0;return n==EPIC_ACCOUNT_ID_LEN;}
/* Opaque credential: printable ASCII without spaces, 1..max bytes. */
static int opaque(const char *s,size_t max){if(!s||!*s)return 0;size_t n=0;for(;s[n];++n)if(n>=max||(unsigned char)s[n]<33||(unsigned char)s[n]>126)return 0;return 1;}
static int alnum_text(const char *s,size_t max){if(!s||!*s)return 0;size_t n=0;for(;s[n];++n){char c=s[n];if(n>=max||!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')))return 0;}return 1;}
/* Display name: valid UTF-8 without control characters. */
static int display_text(const char *s,size_t max){if(!s)return 0;const unsigned char *p=(const unsigned char *)s;size_t n=strlen(s);if(!n||n>max)return 0;
 for(size_t i=0;i<n;){unsigned c=p[i],k=c<0x80?0:(c&0xe0)==0xc0?1:(c&0xf0)==0xe0?2:(c&0xf8)==0xf0?3:9;if(k==9||i+k>=n)return 0;if(c<32||c==127)return 0;
  uint32_t v=k?c&(0x3fu>>k):c;for(unsigned j=1;j<=k;++j){if((p[i+j]&0xc0)!=0x80)return 0;v=(v<<6)|(p[i+j]&0x3f);}
  if((k==1&&v<0x80)||(k==2&&(v<0x800||(v>=0xd800&&v<=0xdfff)))||(k==3&&(v<0x10000||v>0x10ffff))||(v>=0x80&&v<0xa0))return 0;i+=k+1;}return 1;}
/* https URL on epicgames.com or a subdomain; no userinfo, port or fragment; printable ASCII. */
static int epic_url(const char *u){if(!u||strncmp(u,"https://",8))return 0;size_t n=strlen(u);if(n>EPIC_URL_MAX)return 0;for(size_t i=0;i<n;++i)if((unsigned char)u[i]<33||(unsigned char)u[i]>126||u[i]=='#'||u[i]=='\\')return 0;
 const char *h=u+8,*e=h;while(*e&&*e!='/'&&*e!='?')++e;size_t hn=(size_t)(e-h);if(!hn)return 0;for(const char *p=h;p<e;++p)if(!((*p>='a'&&*p<='z')||(*p>='0'&&*p<='9')||*p=='.'||*p=='-'))return 0;
 if(h[0]=='.'||strstr(u,".."))return 0;
 if(hn==13)return !strncmp(h,"epicgames.com",13);return hn>14&&!strncmp(e-14,".epicgames.com",14);}
static int copy(char *out,size_t cap,const char *s){size_t n=strlen(s);if(n>=cap)return -1;memcpy(out,s,n+1);return 0;}

/* ---- time ---- */
static int digits(const char *s,unsigned n,int *v){*v=0;for(unsigned i=0;i<n;++i){if(s[i]<'0'||s[i]>'9')return 0;*v=*v*10+(s[i]-'0');}return 1;}
int64_t epic_parse_time(const char *s){
 if(!s||strlen(s)<20)return -1;int y,mo,d,h,mi,se;
 if(!digits(s,4,&y)||s[4]!='-'||!digits(s+5,2,&mo)||s[7]!='-'||!digits(s+8,2,&d)||s[10]!='T'||!digits(s+11,2,&h)||s[13]!=':'||!digits(s+14,2,&mi)||s[16]!=':'||!digits(s+17,2,&se))return -1;
 const char *p=s+19;if(*p=='.'){++p;if(*p<'0'||*p>'9')return -1;unsigned k=0;while(*p>='0'&&*p<='9'){++p;if(++k>9)return -1;}}if(p[0]!='Z'||p[1])return -1;
 static const unsigned char mdays[12]={31,29,31,30,31,30,31,31,30,31,30,31};
 if(y<1970||mo<1||mo>12||d<1||d>mdays[mo-1]||h>23||mi>59||se>60)return -1;if(mo==2&&d==29&&!((y%4==0&&y%100)||y%400==0))return -1;
 int64_t yy=y-(mo<=2),era=yy/400,yoe=yy-era*400,doy=(153*(mo+(mo>2?-3:9))+2)/5+d-1,doe=yoe*365+yoe/4-yoe/100+doy,days=era*146097+doe-719468;
 return days*86400+h*3600+mi*60+se;
}
int epic_token_access_stale(const EpicToken *t,int64_t now,int64_t margin){return !t||!t->access_token[0]||!t->expires_at||t->expires_at<=sat_add(now,margin);}
int epic_token_refresh_usable(const EpicToken *t,int64_t now,int64_t margin){return t&&t->refresh_token[0]&&(!t->refresh_expires_at||t->refresh_expires_at>sat_add(now,margin));}

/* ---- HTTPS (Connection: close, one request per connection) ---- */
typedef struct {int status;unsigned retry_after;unsigned char *body;size_t size;} Reply;
/* The body buffer is always EPIC_AUTH_RESPONSE_LIMIT+1 bytes; it is wiped whole because error paths may leave a
 * partially received (secret) body while r->size is still 0. */
static void reply_free(Reply *r){if(r->body){wipe(r->body,EPIC_AUTH_RESPONSE_LIMIT+1);
#ifdef EPIC_AUTH_TEST
 for(size_t i=0;i<EPIC_AUTH_RESPONSE_LIMIT+1;++i)if(r->body[i])++epic_test_residue;
#endif
 memory_free(r->body);}memset(r,0,sizeof(*r));}
static int hdr_read(SteamTLS *s,char *out,size_t cap,uint64_t deadline){size_t n=0;while(n+1<cap){int rc=steam_tls_exact(s,out+n,1,deadline);if(rc)return rc;++n;if(n>=4&&!memcmp(out+n-4,"\r\n\r\n",4)){out[n]=0;return 0;}}return STEAM_IO_LIMIT;}
static int line_read(SteamTLS *s,char *out,size_t cap,uint64_t deadline){size_t n=0;while(n+1<cap){int rc=steam_tls_exact(s,out+n,1,deadline);if(rc)return rc;if(n&&out[n]=='\n'&&out[n-1]=='\r'){out[n-1]=0;return 0;}++n;}return STEAM_IO_LIMIT;}
/* 1 found (value copied), 0 absent, -1 duplicate/oversized/malformed. */
static int hdr_value(const char *h,const char *key,char *out,size_t cap){const char *p=strstr(h,"\r\n");int found=0;size_t k=strlen(key);if(!p)return -1;p+=2;
 while(*p&&strncmp(p,"\r\n",2)){const char *end=strstr(p,"\r\n");if(!end)return -1;if((size_t)(end-p)>k&&p[k]==':'&&!strncasecmp(p,key,k)){if(found++)return -1;const char *v=p+k+1;while(v<end&&(*v==' '||*v=='\t'))++v;size_t n=(size_t)(end-v);while(n&&(v[n-1]==' '||v[n-1]=='\t'))--n;if(n>=cap)return -1;memcpy(out,v,n);out[n]=0;}p=end+2;}return found;}
static uint64_t request_deadline(const EpicAuthCall *c){uint64_t d=np_milliseconds()+REQUEST_MS;return c->deadline_ms&&c->deadline_ms<d?c->deadline_ms:d;}
/* method + path on ACCOUNT_HOST; authorization = full header value; form = urlencoded body (POST) or NULL.
 * The request buffer (credentials) is wiped on every path; the reply body is wiped by reply_free. */
static int http_at(EpicAuthCall *c,const char *host,const char *method,const char *path,const char *authorization,const char *form,Reply *r){
 memset(r,0,sizeof(*r));atomic_int local;atomic_init(&local,0);atomic_int *cancel=c->cancelled?c->cancelled:&local;
 if(atomic_load(cancel))return STEAM_IO_CANCELLED;if(c->deadline_ms&&np_milliseconds()>=c->deadline_ms)return STEAM_IO_TIMEOUT;
 size_t cap=strlen(path)+strlen(authorization)+(form?strlen(form):0)+1024;char *request=memory_alloc(cap);if(!request)return STEAM_IO_LIMIT;
 int n=form||!strcmp(method,"POST")?snprintf(request,cap,"%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: " USER_AGENT "\r\nAccept: application/json\r\nAccept-Encoding: identity\r\nConnection: close\r\nAuthorization: %s\r\nContent-Type: application/x-www-form-urlencoded\r\nContent-Length: %zu\r\n\r\n%s",method,path,host,authorization,form?strlen(form):0,form?form:"")
  :snprintf(request,cap,"%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: " USER_AGENT "\r\nAccept: application/json\r\nAccept-Encoding: identity\r\nConnection: close\r\nAuthorization: %s\r\n\r\n",method,path,host,authorization);
 int rc=STEAM_IO_LIMIT;SteamTLS *s=NULL;uint64_t deadline=request_deadline(c);char hdr[HEADER_LIMIT];hdr[0]=0;if(n<0||(size_t)n>=cap)goto done;
 if(!(s=steam_tls_create(cancel)))goto done;if((rc=steam_tls_open(s,host,443,deadline)))goto done;rc=steam_tls_write(s,request,(size_t)n,deadline);wipe(request,cap);if(rc)goto done;
 char value[64],transfer[32],after[32];if((rc=hdr_read(s,hdr,sizeof(hdr),deadline)))goto done;
 if(sscanf(hdr,"HTTP/1.%*u %d",&r->status)!=1||r->status<100||r->status>599){rc=STEAM_IO_PROTOCOL;goto done;}
 int has_length=hdr_value(hdr,"Content-Length",value,sizeof(value)),chunked=hdr_value(hdr,"Transfer-Encoding",transfer,sizeof(transfer)),retry=hdr_value(hdr,"Retry-After",after,sizeof(after));
 if(retry==1){char *end;unsigned long v=strtoul(after,&end,10);if(end!=after&&!*end&&after[0]>='0'&&after[0]<='9')r->retry_after=v>RETRY_AFTER_MAX?RETRY_AFTER_MAX:(unsigned)v;}
 if(has_length<0||chunked<0||(has_length&&chunked)||(chunked&&strcasecmp(transfer,"chunked"))){rc=STEAM_IO_PROTOCOL;goto done;}
 const size_t limit=EPIC_AUTH_RESPONSE_LIMIT;if(!(r->body=memory_alloc(limit+1))){rc=STEAM_IO_LIMIT;goto done;}size_t used=0;
 if(has_length){char *end=NULL;unsigned long long size=strtoull(value,&end,10);if(!*value||*end||value[0]=='-'||value[0]=='+'){rc=STEAM_IO_PROTOCOL;goto done;}if(size>limit){rc=STEAM_IO_LIMIT;goto done;}used=(size_t)size;if((rc=steam_tls_exact(s,r->body,used,deadline)))goto done;}
 else if(chunked){for(;;){char raw[128],*end;if((rc=line_read(s,raw,sizeof(raw),deadline)))goto done;unsigned long long size=strtoull(raw,&end,16);if(end==raw||(*end&&*end!=';')||raw[0]=='-'||raw[0]=='+'){rc=STEAM_IO_PROTOCOL;goto done;}if(size>limit-used){rc=STEAM_IO_LIMIT;goto done;}
  if(!size){unsigned trailers=0;do{if((rc=line_read(s,raw,sizeof(raw),deadline)))goto done;if(++trailers>32){rc=STEAM_IO_LIMIT;goto done;}}while(*raw);break;}
  if((rc=steam_tls_exact(s,r->body+used,(size_t)size,deadline)))goto done;used+=(size_t)size;char crlf[2];if((rc=steam_tls_exact(s,crlf,2,deadline)))goto done;if(memcmp(crlf,"\r\n",2)){rc=STEAM_IO_PROTOCOL;goto done;}}}
 else if(r->status!=204&&r->status!=304){while(used<limit){int got=steam_tls_read(s,r->body+used,limit-used,deadline);if(got<0){rc=got;goto done;}if(!got)break;used+=(size_t)got;}
  if(used==limit){unsigned char extra;int got=steam_tls_read(s,&extra,1,deadline);if(got!=0){rc=got<0?got:STEAM_IO_LIMIT;goto done;}}}
 r->body[used]=0;r->size=used;rc=0;
 done:wipe(request,cap);memory_free(request);wipe(hdr,sizeof(hdr));steam_tls_destroy(s);c->http_status=r->status;if(rc){reply_free(r);c->http_status=0;}return rc;
}

static int http(EpicAuthCall *c,const char *method,const char *path,const char *authorization,const char *form,Reply *r){return http_at(c,ACCOUNT_HOST,method,path,authorization,form,r);}

/* ---- JSON (cJSON copies are wiped before release: they may hold tokens) ---- */
static void json_wipe(cJSON *j){for(;j;j=j->next){if(j->valuestring)wipe(j->valuestring,strlen(j->valuestring));if(j->string)wipe(j->string,strlen(j->string));json_wipe(j->child);}}
static void json_free(cJSON *j){if(!j)return;json_wipe(j);cJSON_Delete(j);}
/* 1 when the body has a \u0000 escape: cJSON would cut the string there, so a credential prefix could be accepted
 * and the bytes after the NUL would escape json_wipe. */
static int nul_escape(const unsigned char *b,size_t n){for(size_t i=0;i+6<=n;++i)if(b[i]=='\\'&&(b[i+1]|0x20)=='u'&&b[i+2]=='0'&&b[i+3]=='0'&&b[i+4]=='0'&&b[i+5]=='0')return 1;return 0;}
static cJSON *json_parse(const Reply *r){if(!r->size||memchr(r->body,0,r->size)||nul_escape(r->body,r->size))return NULL;const char *end=NULL;cJSON *j=cJSON_ParseWithLengthOpts((const char *)r->body,r->size,&end,0);
 if(!j)return NULL;while(end&&end<(const char *)r->body+r->size&&(*end==' '||*end=='\t'||*end=='\r'||*end=='\n'))++end;if(!cJSON_IsObject(j)||end!=(const char *)r->body+r->size){json_free(j);return NULL;}return j;}
static const char *jstr(const cJSON *o,const char *k){const cJSON *v=cJSON_GetObjectItemCaseSensitive(o,k);return cJSON_IsString(v)&&v->valuestring?v->valuestring:NULL;}
static int jnum(const cJSON *o,const char *k,double lo,double hi,int64_t *out){const cJSON *v=cJSON_GetObjectItemCaseSensitive(o,k);if(!cJSON_IsNumber(v)||v->valuedouble!=v->valuedouble||v->valuedouble<lo||v->valuedouble>hi||v->valuedouble!=(double)(int64_t)v->valuedouble)return 0;*out=(int64_t)v->valuedouble;return 1;}
static int suffix(const char *s,const char *tail){size_t n=s?strlen(s):0,k=strlen(tail);return n>=k&&!strcmp(s+n-k,tail);}
/* Maps a non-2xx reply to an EPIC_AUTH_* code (records numeric_error, retry_after_s, continuation_url). */
static int classify(EpicAuthCall *c,const Reply *r){
 cJSON *j=json_parse(r);const char *code=j?jstr(j,"errorCode"):NULL,*err=j?jstr(j,"error"):NULL;int64_t num;int rc;
 if(j&&jnum(j,"numericErrorCode",-2147483647.0,2147483647.0,&num))c->numeric_error=(int)num;
 if(code&&!strcmp(code,"errors.com.epicgames.oauth.corrective_action_required")){const char *u=jstr(j,"continuationUrl");if(u&&epic_url(u))copy(c->continuation_url,sizeof(c->continuation_url),u);rc=EPIC_AUTH_E_CORRECTIVE;}
 else if(r->status==429||suffix(code,".common.throttled")){unsigned after=r->retry_after;const cJSON *vars=j?cJSON_GetObjectItemCaseSensitive(j,"messageVars"):NULL,*first=cJSON_IsArray(vars)?cJSON_GetArrayItem(vars,0):NULL;
  if(!after&&cJSON_IsString(first)&&first->valuestring&&first->valuestring[0]>='0'&&first->valuestring[0]<='9'){char *end;unsigned long v=strtoul(first->valuestring,&end,10);if(end!=first->valuestring&&!*end)after=v>RETRY_AFTER_MAX?RETRY_AFTER_MAX:(unsigned)v;}
  c->retry_after_s=after?after:5;rc=EPIC_AUTH_E_THROTTLED;}
 else if(r->status>=500)rc=EPIC_AUTH_E_SERVER;
 else if(suffix(code,".authorization_pending")||(err&&!strcmp(err,"authorization_pending")))rc=EPIC_AUTH_PENDING;
 else if(suffix(code,".slow_down")||(err&&!strcmp(err,"slow_down")))rc=EPIC_AUTH_SLOW_DOWN;
 else if(suffix(code,".access_denied")||(err&&!strcmp(err,"access_denied")))rc=EPIC_AUTH_E_DENIED;
 else if(err&&!strcmp(err,"expired_token"))rc=EPIC_AUTH_E_EXPIRED;
 else if(code&&c->stage==EPIC_AUTH_STAGE_POLL&&(strstr(code,"expired")||suffix(code,"_not_found")))rc=EPIC_AUTH_E_EXPIRED;
 else if(r->status==400||r->status==401||r->status==403||r->status==404)rc=EPIC_AUTH_E_REJECTED;
 else rc=EPIC_AUTH_E_RESPONSE;
 json_free(j);return rc;
}

/* ---- form encoding ---- */
typedef struct {char *p;size_t n,cap;int bad;} Buf;
static void put(Buf *b,const char *s){size_t k=strlen(s);if(b->bad||k>=b->cap-b->n){b->bad=1;return;}memcpy(b->p+b->n,s,k+1);b->n+=k;}
static void put_escaped(Buf *b,const char *s){static const char hx[]="0123456789ABCDEF";for(;*s&&!b->bad;++s){unsigned char ch=(unsigned char)*s;
 if((ch>='a'&&ch<='z')||(ch>='A'&&ch<='Z')||(ch>='0'&&ch<='9')||ch=='-'||ch=='.'||ch=='_'||ch=='~'){char t[2]={(char)ch,0};put(b,t);}else{char t[4]={'%',hx[ch>>4],hx[ch&15],0};put(b,t);}}}
static char *buf_new(Buf *b,size_t cap){b->n=0;b->bad=0;b->cap=cap;b->p=memory_alloc(cap);if(b->p)b->p[0]=0;else b->bad=1;return b->p;}
static void buf_free(Buf *b){if(b->p){wipe(b->p,b->cap);memory_free(b->p);}memset(b,0,sizeof(*b));}
static int basic(int client,char *out,size_t cap){char pair[128];int n=snprintf(pair,sizeof(pair),"%s:%s",client_id[client],client_secret[client]);size_t len=0;
 memcpy(out,"basic ",6);int rc=n<0||(size_t)n>=sizeof(pair)||mbedtls_base64_encode((unsigned char *)out+6,cap-7,&len,(const unsigned char *)pair,(size_t)n)?-1:0;wipe(pair,sizeof(pair));if(!rc)out[6+len]=0;return rc;}
static char *bearer(Buf *b,const char *token){if(!buf_new(b,strlen(token)+16))return NULL;put(b,"bearer ");put(b,token);return b->bad?NULL:b->p;}

/* ---- token grant ---- */
static int64_t later(int64_t seconds){return now_s()+seconds;}
/* need_user: account_id + refresh token required (user grants). */
static int parse_token(const cJSON *j,int client,int need_user,EpicToken *t){
 memset(t,0,sizeof(*t));t->client=client;const char *s=jstr(j,"access_token"),*type=jstr(j,"token_type"),*cid=jstr(j,"client_id");int64_t v;
 if(!opaque(s,EPIC_TOKEN_MAX)||(type&&strcasecmp(type,"bearer"))||(cid&&strcmp(cid,client_id[client])))return EPIC_AUTH_E_RESPONSE;copy(t->access_token,sizeof(t->access_token),s);
 if((s=jstr(j,"expires_at"))){if((v=epic_parse_time(s))<=0)return EPIC_AUTH_E_RESPONSE;t->expires_at=v;}else if(jnum(j,"expires_in",1,31536000.0,&v))t->expires_at=later(v);
 if((s=jstr(j,"refresh_token"))){if(!opaque(s,EPIC_TOKEN_MAX))return EPIC_AUTH_E_RESPONSE;copy(t->refresh_token,sizeof(t->refresh_token),s);
  const char *at=jstr(j,"refresh_expires_at");if(at){if((v=epic_parse_time(at))<=0)return EPIC_AUTH_E_RESPONSE;t->refresh_expires_at=v;}else if(jnum(j,"refresh_expires",1,31536000.0*10,&v))t->refresh_expires_at=later(v);}
 if((s=jstr(j,"account_id"))){if(!hex32(s))return EPIC_AUTH_E_RESPONSE;copy(t->account_id,sizeof(t->account_id),s);}
 if((s=jstr(j,"displayName"))&&display_text(s,EPIC_DISPLAY_NAME_MAX))copy(t->display_name,sizeof(t->display_name),s);
 if(need_user&&(!t->account_id[0]||(need_user>1&&!t->refresh_token[0])))return EPIC_AUTH_E_RESPONSE;return 0;
}
/* POST oauth/token with Basic <client>; on 2xx parses into *out (heap temp, copied only on success). */
static int grant(EpicAuthCall *c,int client,const char *form,int need_user,EpicToken *out){
 char auth[160];if(basic(client,auth,sizeof(auth)))return EPIC_AUTH_E_INPUT;Reply r;int rc=http(c,"POST",TOKEN_PATH,auth,form,&r);wipe(auth,sizeof(auth));if(rc)return rc;
 if(r.status<200||r.status>299){rc=classify(c,&r);reply_free(&r);return rc;}
 cJSON *j=json_parse(&r);reply_free(&r);if(!j)return EPIC_AUTH_E_RESPONSE;EpicToken *t=memory_alloc(sizeof(*t));if(!t){json_free(j);return STEAM_IO_LIMIT;}
 rc=parse_token(j,client,need_user,t);json_free(j);if(!rc)memcpy(out,t,sizeof(*t));epic_token_wipe(t);memory_free(t);return rc;
}
static int form1(Buf *b,const char *grant_type,const char *key,const char *value,int eg1){
 if(!buf_new(b,(value?strlen(value)*3:0)+128))return STEAM_IO_LIMIT;put(b,"grant_type=");put(b,grant_type);if(key){put(b,"&");put(b,key);put(b,"=");put_escaped(b,value);}if(eg1)put(b,"&token_type=eg1");return b->bad?EPIC_AUTH_E_INPUT:0;}

/* ---- device code ---- */
int epic_auth_device_start(EpicAuthCall *c,EpicDeviceAuth *d){
 if(!c||!d)return EPIC_AUTH_E_INPUT;epic_auth_call_reset(c);epic_device_wipe(d);c->stage=EPIC_AUTH_STAGE_CLIENT;
 char auth[160];if(basic(EPIC_CLIENT_SWITCH,auth,sizeof(auth)))return EPIC_AUTH_E_INPUT;Reply r;int rc=http(c,"POST",TOKEN_PATH,auth,"grant_type=client_credentials",&r);wipe(auth,sizeof(auth));if(rc)return rc;
 if(r.status<200||r.status>299){rc=classify(c,&r);reply_free(&r);return rc;}
 cJSON *j=json_parse(&r);reply_free(&r);const char *token=j?jstr(j,"access_token"):NULL;if(!opaque(token,EPIC_TOKEN_MAX)){json_free(j);return EPIC_AUTH_E_RESPONSE;}
 Buf b;char *header=bearer(&b,token);json_free(j);if(!header){buf_free(&b);return STEAM_IO_LIMIT;}
 c->stage=EPIC_AUTH_STAGE_DEVICE;rc=http(c,"POST","/account/api/oauth/deviceAuthorization?prompt=login",header,"prompt=login",&r);buf_free(&b);if(rc)return rc;
 if(r.status<200||r.status>299){rc=classify(c,&r);reply_free(&r);return rc;}
 j=json_parse(&r);reply_free(&r);if(!j)return EPIC_AUTH_E_RESPONSE;const char *dc=jstr(j,"device_code"),*uc=jstr(j,"user_code"),*vu=jstr(j,"verification_uri"),*vc=jstr(j,"verification_uri_complete");int64_t exp=0,iv=5;
 rc=EPIC_AUTH_E_RESPONSE;if(!opaque(dc,EPIC_DEVICE_CODE_MAX)||!alnum_text(uc,EPIC_USER_CODE_MAX)||!epic_url(vu)||!jnum(j,"expires_in",1,3600,&exp))goto bad;
 if(cJSON_GetObjectItemCaseSensitive(j,"interval")&&!jnum(j,"interval",1,INTERVAL_MAX,&iv))goto bad;
 copy(d->device_code,sizeof(d->device_code),dc);copy(d->user_code,sizeof(d->user_code),uc);copy(d->verification_uri,sizeof(d->verification_uri),vu);if(vc&&epic_url(vc))copy(d->verification_uri_complete,sizeof(d->verification_uri_complete),vc);
 d->expires_in=(unsigned)exp;d->interval=(unsigned)iv;d->started_ms=np_milliseconds();d->deadline_ms=d->started_ms+exp*SECOND_MS;rc=0;
 bad:json_free(j);if(rc)epic_device_wipe(d);return rc;
}
int epic_auth_device_poll(EpicAuthCall *c,EpicDeviceAuth *d,EpicToken *out){
 if(!c||!d||!out||!opaque(d->device_code,EPIC_DEVICE_CODE_MAX))return EPIC_AUTH_E_INPUT;epic_auth_call_reset(c);c->stage=EPIC_AUTH_STAGE_POLL;
 if(np_milliseconds()>=d->deadline_ms)return EPIC_AUTH_E_EXPIRED;
 Buf b;int rc=form1(&b,"device_code","device_code",d->device_code,0);if(!rc)rc=grant(c,EPIC_CLIENT_SWITCH,b.p,1,out);buf_free(&b);
 if(rc==EPIC_AUTH_SLOW_DOWN){d->interval+=5;if(d->interval>INTERVAL_MAX)d->interval=INTERVAL_MAX;}
 else if(rc==EPIC_AUTH_E_THROTTLED){if(c->retry_after_s>d->interval)d->interval=c->retry_after_s;rc=EPIC_AUTH_SLOW_DOWN;}
 return rc;
}
static int transient(int rc){return rc==STEAM_IO_ERROR||rc==STEAM_IO_TIMEOUT||rc==STEAM_IO_DNS||rc==STEAM_IO_PROTOCOL||rc==EPIC_AUTH_E_SERVER||rc==EPIC_AUTH_E_RESPONSE;}
int epic_auth_device_wait(EpicAuthCall *c,EpicDeviceAuth *d,EpicToken *out){
 if(!c||!d||!out)return EPIC_AUTH_E_INPUT;unsigned failures=0;
 for(;;){int rc=epic_auth_device_poll(c,d,out);if(rc<=0&&!(transient(rc)&&++failures<=TRANSIENT_MAX&&!(c->deadline_ms&&np_milliseconds()>=c->deadline_ms)))return rc;if(rc>0)failures=0;
  uint64_t wake=np_milliseconds()+(d->interval?d->interval:1u)*SECOND_MS;if(wake>d->deadline_ms)wake=d->deadline_ms;
  for(;;){if(c->cancelled&&atomic_load(c->cancelled))return STEAM_IO_CANCELLED;uint64_t now=np_milliseconds();if(c->deadline_ms&&now>=c->deadline_ms)return STEAM_IO_TIMEOUT;if(now>=wake)break;
   uint64_t left=wake-now;usleep((useconds_t)(left<SLICE_MS?left:SLICE_MS)*1000u);}}
}
int epic_auth_qr_url(const EpicDeviceAuth *d,char *out,size_t cap){
 if(!d||!out||!cap)return -1;out[0]=0;if(d->verification_uri_complete[0]&&epic_url(d->verification_uri_complete)){if(copy(out,cap,d->verification_uri_complete))return -1;return (int)strlen(out);}
 if(!epic_url(d->verification_uri)||!alnum_text(d->user_code,EPIC_USER_CODE_MAX)||strchr(d->verification_uri,'?'))return -1;
 int n=snprintf(out,cap,"%s?userCode=%s",d->verification_uri,d->user_code);if(n<0||(size_t)n>=cap||(size_t)n>EPIC_URL_MAX){wipe(out,cap);return -1;}return n;
}

/* ---- exchange / launcher ---- */
int epic_auth_exchange_code(EpicAuthCall *c,const EpicToken *t,char code[EPIC_EXCHANGE_CODE_MAX+1]){
 if(!c||!t||!code||!opaque(t->access_token,EPIC_TOKEN_MAX))return EPIC_AUTH_E_INPUT;wipe(code,EPIC_EXCHANGE_CODE_MAX+1);epic_auth_call_reset(c);c->stage=EPIC_AUTH_STAGE_EXCHANGE;
 Buf b;char *header=bearer(&b,t->access_token);if(!header){buf_free(&b);return STEAM_IO_LIMIT;}Reply r;int rc=http(c,"GET","/account/api/oauth/exchange",header,NULL,&r);buf_free(&b);if(rc)return rc;
 if(r.status<200||r.status>299){rc=classify(c,&r);reply_free(&r);return rc;}
 cJSON *j=json_parse(&r);reply_free(&r);const char *s=j?jstr(j,"code"):NULL;rc=alnum_text(s,EPIC_EXCHANGE_CODE_MAX)?0:EPIC_AUTH_E_RESPONSE;if(!rc)copy(code,EPIC_EXCHANGE_CODE_MAX+1,s);json_free(j);return rc;
}
int epic_auth_ownership_token(EpicAuthCall *c,const EpicToken *t,const char *ns,const char *catalog,unsigned char **token,size_t *size){
 if(token)*token=NULL;if(size)*size=0;
 if(!c||!t||!token||!size||!opaque(t->access_token,EPIC_TOKEN_MAX)||!hex32(t->account_id)||!alnum_text(ns,64)||!alnum_text(catalog,64))return EPIC_AUTH_E_INPUT;
 epic_auth_call_reset(c);c->stage=EPIC_AUTH_STAGE_OWNERSHIP;
 char path[160],form[200];snprintf(path,sizeof(path),"/ecommerceintegration/api/public/platforms/EPIC/identities/%s/ownershipToken",t->account_id);
 snprintf(form,sizeof(form),"nsCatalogItemId=%s%%3A%s",ns,catalog);
 Buf b;char *header=bearer(&b,t->access_token);if(!header){buf_free(&b);return STEAM_IO_LIMIT;}Reply r;int rc=http_at(c,OWNERSHIP_HOST,"POST",path,header,form,&r);buf_free(&b);wipe(path,sizeof(path));wipe(form,sizeof(form));if(rc)return rc;
 if(r.status<200||r.status>299){rc=classify(c,&r);reply_free(&r);return rc;}
 if(!r.size){reply_free(&r);return EPIC_AUTH_E_RESPONSE;}
 unsigned char *out=memory_alloc(r.size);if(!out){reply_free(&r);return STEAM_IO_LIMIT;}memcpy(out,r.body,r.size);*token=out;*size=r.size;reply_free(&r);return 0;
}
int epic_auth_exchange_login(EpicAuthCall *c,const char *exchange_code,EpicToken *out){
 if(!c||!out||!alnum_text(exchange_code,EPIC_EXCHANGE_CODE_MAX))return EPIC_AUTH_E_INPUT;epic_auth_call_reset(c);c->stage=EPIC_AUTH_STAGE_LAUNCHER;
 Buf b;int rc=form1(&b,"exchange_code","exchange_code",exchange_code,1);if(!rc)rc=grant(c,EPIC_CLIENT_LAUNCHER,b.p,2,out);buf_free(&b);return rc;
}
int epic_auth_device_to_launcher(EpicAuthCall *c,EpicToken *sw,EpicToken *out){
 if(!c||!sw||!out||sw==out||sw->client!=EPIC_CLIENT_SWITCH||!hex32(sw->account_id))return EPIC_AUTH_E_INPUT;char code[EPIC_EXCHANGE_CODE_MAX+1];
 int rc=epic_auth_exchange_code(c,sw,code);if(!rc){rc=epic_auth_exchange_login(c,code,out);wipe(code,sizeof(code));if(!rc&&strcmp(out->account_id,sw->account_id)){epic_token_wipe(out);rc=EPIC_AUTH_E_RESPONSE;}}
 if(!rc){EpicAuthCall kill=*c;epic_auth_logout(&kill,sw);wipe(kill.continuation_url,sizeof(kill.continuation_url));epic_token_wipe(sw);}
 return rc;
}

/* ---- authorization code ---- */
const char *epic_auth_code_url(void){return code_url;}
int epic_auth_code_normalize(const char *typed,char out[EPIC_AUTH_CODE_LEN+1]){
 if(!out)return -1;wipe(out,EPIC_AUTH_CODE_LEN+1);if(!typed)return -1;size_t a=0,n=strlen(typed);if(n>256)return -1;
 while(a<n&&(typed[a]==' '||typed[a]=='\t'||typed[a]=='"'))++a;while(n>a&&(typed[n-1]==' '||typed[n-1]=='\t'||typed[n-1]=='"'||typed[n-1]=='\r'||typed[n-1]=='\n'))--n;if(n-a!=EPIC_AUTH_CODE_LEN)return -1;
 for(size_t i=0;i<EPIC_AUTH_CODE_LEN;++i){char ch=typed[a+i];if(ch>='A'&&ch<='F')ch=(char)(ch-'A'+'a');if(!((ch>='0'&&ch<='9')||(ch>='a'&&ch<='f'))){wipe(out,EPIC_AUTH_CODE_LEN+1);return -1;}out[i]=ch;}return 0;
}
int epic_auth_code_login(EpicAuthCall *c,const char *typed,EpicToken *out){
 char code[EPIC_AUTH_CODE_LEN+1];if(!c||!out||epic_auth_code_normalize(typed,code))return EPIC_AUTH_E_INPUT;epic_auth_call_reset(c);c->stage=EPIC_AUTH_STAGE_AUTH_CODE;
 Buf b;int rc=form1(&b,"authorization_code","code",code,1);wipe(code,sizeof(code));if(!rc)rc=grant(c,EPIC_CLIENT_LAUNCHER,b.p,2,out);buf_free(&b);return rc;
}

/* ---- session ---- */
int epic_auth_refresh(EpicAuthCall *c,EpicToken *t){
 if(!c||!t||t->client!=EPIC_CLIENT_LAUNCHER||!opaque(t->refresh_token,EPIC_TOKEN_MAX)||(t->account_id[0]&&!hex32(t->account_id)))return EPIC_AUTH_E_INPUT;epic_auth_call_reset(c);c->stage=EPIC_AUTH_STAGE_REFRESH;
 EpicToken *fresh=memory_alloc(sizeof(*fresh));if(!fresh)return STEAM_IO_LIMIT;Buf b;int rc=form1(&b,"refresh_token","refresh_token",t->refresh_token,1);if(!rc)rc=grant(c,EPIC_CLIENT_LAUNCHER,b.p,2,fresh);buf_free(&b);
 if(!rc&&t->account_id[0]&&strcmp(fresh->account_id,t->account_id))rc=EPIC_AUTH_E_RESPONSE;
 if(!rc){if(!fresh->display_name[0])memcpy(fresh->display_name,t->display_name,sizeof(fresh->display_name));memcpy(t,fresh,sizeof(*t));}
 epic_token_wipe(fresh);memory_free(fresh);return rc;
}
int epic_auth_verify(EpicAuthCall *c,EpicToken *t){
 if(!c||!t||(t->client!=EPIC_CLIENT_LAUNCHER&&t->client!=EPIC_CLIENT_SWITCH)||!opaque(t->access_token,EPIC_TOKEN_MAX))return EPIC_AUTH_E_INPUT;epic_auth_call_reset(c);c->stage=EPIC_AUTH_STAGE_VERIFY;
 Buf b;char *header=bearer(&b,t->access_token);if(!header){buf_free(&b);return STEAM_IO_LIMIT;}Reply r;int rc=http(c,"GET","/account/api/oauth/verify",header,NULL,&r);buf_free(&b);if(rc)return rc;
 if(r.status<200||r.status>299){rc=classify(c,&r);reply_free(&r);return rc;}
 cJSON *j=json_parse(&r);reply_free(&r);if(!j)return EPIC_AUTH_E_RESPONSE;const char *acc=jstr(j,"account_id"),*cid=jstr(j,"client_id"),*at=jstr(j,"expires_at"),*name=jstr(j,"display_name");int64_t v=0;rc=EPIC_AUTH_E_RESPONSE;
 if(!hex32(acc)||(t->account_id[0]&&strcmp(acc,t->account_id))||(cid&&strcmp(cid,client_id[t->client]))||(at&&(v=epic_parse_time(at))<=0))goto done;
 if(!t->account_id[0])copy(t->account_id,sizeof(t->account_id),acc);if(v>0)t->expires_at=v;if(name&&display_text(name,EPIC_DISPLAY_NAME_MAX))copy(t->display_name,sizeof(t->display_name),name);rc=0;
 done:json_free(j);return rc;
}
int epic_auth_logout(EpicAuthCall *c,const EpicToken *t){
 if(!c||!t||!opaque(t->access_token,EPIC_TOKEN_MAX))return EPIC_AUTH_E_INPUT;epic_auth_call_reset(c);c->stage=EPIC_AUTH_STAGE_LOGOUT;
 Buf path,b;char *header=bearer(&b,t->access_token);if(!header||!buf_new(&path,strlen(t->access_token)*3+64)){buf_free(&b);buf_free(&path);return STEAM_IO_LIMIT;}
 put(&path,"/account/api/oauth/sessions/kill/");put_escaped(&path,t->access_token);Reply r;int rc=path.bad?EPIC_AUTH_E_INPUT:http(c,"DELETE",path.p,header,NULL,&r);buf_free(&b);buf_free(&path);if(rc)return rc;
 rc=(r.status>=200&&r.status<=299)||r.status==401||r.status==404?0:classify(c,&r);reply_free(&r);return rc;
}

/* ---- encrypted store: per-provider session_store.c ("epic-session.bin/.key", record PS5EPIC1) ---- */
/* The stored refresh token may use what the session store leaves (refresh tokens seen: ~1.1 KB). */
enum {FIXED=16,STORED_REFRESH_MAX=SESSION_STORE_MAX-FIXED-EPIC_ACCOUNT_ID_LEN-EPIC_DISPLAY_NAME_MAX,PLAIN_MAX=FIXED+EPIC_ACCOUNT_ID_LEN+EPIC_DISPLAY_NAME_MAX+STORED_REFRESH_MAX};
_Static_assert(PLAIN_MAX<=SESSION_STORE_MAX,"Epic record fits the session store");
/* Plain layout: u8 version(1) u8 client u16 display_len u16 refresh_len u16 0, i64 refresh_expires_at (LE),
 * account_id[32], display_name, refresh_token. */
int epic_auth_store_load(const char *directory,EpicToken *t){
 if(!t)return -1;epic_token_wipe(t);unsigned char *plain=memory_alloc(PLAIN_MAX+1);size_t n=0;int rc=-1;if(!plain)return -1;
 if((rc=session_store_load(directory,PROVIDER_EPIC,plain,PLAIN_MAX,&n)))goto done;rc=-1;if(n<FIXED)goto done;
 size_t dl=plain[2]|(size_t)plain[3]<<8,rl=plain[4]|(size_t)plain[5]<<8;uint64_t raw=0;for(unsigned i=0;i<8;++i)raw|=(uint64_t)plain[8+i]<<(i*8);int64_t exp=raw>(uint64_t)INT64_MAX?-1:(int64_t)raw;
 if(plain[0]!=1||plain[1]!=EPIC_CLIENT_LAUNCHER||plain[6]||plain[7]||dl>EPIC_DISPLAY_NAME_MAX||!rl||rl>STORED_REFRESH_MAX||n!=FIXED+EPIC_ACCOUNT_ID_LEN+dl+rl||exp<0)goto done;
 memcpy(t->account_id,plain+FIXED,EPIC_ACCOUNT_ID_LEN);memcpy(t->display_name,plain+FIXED+EPIC_ACCOUNT_ID_LEN,dl);memcpy(t->refresh_token,plain+FIXED+EPIC_ACCOUNT_ID_LEN+dl,rl);
 t->refresh_expires_at=exp;t->client=EPIC_CLIENT_LAUNCHER;
 if(!hex32(t->account_id)||strlen(t->display_name)!=dl||strlen(t->refresh_token)!=rl||(dl&&!display_text(t->display_name,EPIC_DISPLAY_NAME_MAX))||!opaque(t->refresh_token,STORED_REFRESH_MAX))goto done;rc=0;
 done:if(rc)epic_token_wipe(t);wipe(plain,PLAIN_MAX+1);memory_free(plain);return rc;
}
int epic_auth_store_save(const char *directory,const EpicToken *t){
 if(!t||t->client!=EPIC_CLIENT_LAUNCHER||!hex32(t->account_id)||!opaque(t->refresh_token,STORED_REFRESH_MAX)||(t->display_name[0]&&!display_text(t->display_name,EPIC_DISPLAY_NAME_MAX))||t->refresh_expires_at<0)return -1;
 size_t dl=strlen(t->display_name),rl=strlen(t->refresh_token),n=FIXED+EPIC_ACCOUNT_ID_LEN+dl+rl;unsigned char *plain=memory_calloc(1,PLAIN_MAX);if(!plain)return -1;
 plain[0]=1;plain[1]=EPIC_CLIENT_LAUNCHER;plain[2]=(unsigned char)dl;plain[3]=(unsigned char)(dl>>8);plain[4]=(unsigned char)rl;plain[5]=(unsigned char)(rl>>8);for(unsigned i=0;i<8;++i)plain[8+i]=(unsigned char)((uint64_t)t->refresh_expires_at>>(i*8));
 memcpy(plain+FIXED,t->account_id,EPIC_ACCOUNT_ID_LEN);memcpy(plain+FIXED+EPIC_ACCOUNT_ID_LEN,t->display_name,dl);memcpy(plain+FIXED+EPIC_ACCOUNT_ID_LEN+dl,t->refresh_token,rl);
 int rc=session_store_save(directory,PROVIDER_EPIC,plain,n);wipe(plain,PLAIN_MAX);memory_free(plain);return rc;
}
int epic_auth_store_begin_logout(const char *directory){return session_store_begin_logout(directory,PROVIDER_EPIC);}
int epic_auth_store_clear_credentials(const char *directory){return session_store_clear_credentials(directory,PROVIDER_EPIC);}
int epic_auth_store_finish_logout(const char *directory){return session_store_finish_logout(directory,PROVIDER_EPIC);}
