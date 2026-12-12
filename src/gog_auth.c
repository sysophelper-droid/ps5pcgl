/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(gog): GOG OAuth with the Galaxy client: login page, code exchange, refresh | OAuth GOG z klientem Galaxy: strona logowania, wymiana kodu, odświeżanie */
#include "gog_auth.h"
#include "steam_transport.h"
#include "memory_budget.h"
#include "net_platform.h"
#include "session_store.h"
#include "game_id.h"
#include "gog_json.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
/* Public Galaxy client credentials (gogdl auth.py, lgogdownloader config.h, minigalaxy api.py; GOG_DESIGN §1.1).
 * Constants only; never logged or shown. */
static const char client_secret[]="9d85c43b1482497dbbce61f6e4aa173a433796eeae2ca8c5f6129f2dc4de46d9";
static const char redirect_escaped[]="https%3A%2F%2Fembed.gog.com%2Fon_login_success%3Forigin%3Dclient";
enum {REQUEST_MS=15000,RETRY_AFTER_MAX=60,HEADER_LIMIT=8192};
#ifdef GOG_AUTH_TEST
int64_t gog_test_now;
static int64_t now_s(void){return gog_test_now?gog_test_now:(int64_t)time(NULL);}
#else
static int64_t now_s(void){return (int64_t)time(NULL);}
#endif
static void wipe(void *data,size_t size){volatile unsigned char *p=data;while(size--)*p++=0;}
static int64_t sat_add(int64_t a,int64_t b){return b>0&&a>INT64_MAX-b?INT64_MAX:b<0&&a<INT64_MIN-b?INT64_MIN:a+b;}
void gog_token_wipe(GogToken *t){if(t)wipe(t,sizeof(*t));}
void gog_auth_call_reset(GogAuthCall *c){if(!c)return;c->stage=c->http_status=0;c->retry_after_s=0;}
int gog_token_access_stale(const GogToken *t,int64_t now,int64_t margin){return !t||!t->access_token[0]||!t->expires_at||t->expires_at<=sat_add(now,margin);}
int gog_user_id_valid(const char *s){if(!s||s[0]<'1'||s[0]>'9')return 0;size_t n=0;for(;s[n];++n)if(n>=GOG_USER_ID_MAX||s[n]<'0'||s[n]>'9')return 0;return 1;}
/* Opaque credential: printable ASCII without spaces, 1..max bytes. */
static int opaque(const char *s,size_t max){if(!s||!*s)return 0;size_t n=0;for(;s[n];++n)if(n>=max||(unsigned char)s[n]<33||(unsigned char)s[n]>126)return 0;return 1;}
static int alnum(const char *s,size_t max){if(!s||!*s)return 0;size_t n=0;for(;s[n];++n){char c=s[n];if(n>=max||!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')))return 0;}return 1;}
static int code_char(char c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-';}
/* Username: valid UTF-8 without control characters, 1..max bytes. */
static int display_text(const char *s,size_t max){if(!s)return 0;const unsigned char *p=(const unsigned char *)s;size_t n=strlen(s);if(!n||n>max)return 0;
 for(size_t i=0;i<n;){unsigned c=p[i],k=c<0x80?0:(c&0xe0)==0xc0?1:(c&0xf0)==0xe0?2:(c&0xf8)==0xf0?3:9;if(k==9||i+k>=n)return 0;if(c<32||c==127)return 0;
  uint32_t v=k?c&(0x3fu>>k):c;for(unsigned j=1;j<=k;++j){if((p[i+j]&0xc0)!=0x80)return 0;v=(v<<6)|(p[i+j]&0x3f);}
  if((k==1&&v<0x80)||(k==2&&(v<0x800||(v>=0xd800&&v<=0xdfff)))||(k==3&&(v<0x10000||v>0x10ffff))||(v>=0x80&&v<0xa0))return 0;i+=k+1;}return 1;}
static int copy(char *out,size_t cap,const char *s){size_t n=strlen(s);if(n>=cap)return -1;memcpy(out,s,n+1);return 0;}

/* ---- login URL / pasted code ---- */
int gog_auth_login_url(char *out,size_t cap){
 if(!out||!cap)return -1;int n=snprintf(out,cap,"https://" GOG_AUTH_HOST "/auth?client_id=" GOG_CLIENT_ID "&redirect_uri=%s&response_type=code&layout=" GOG_AUTH_LAYOUT,redirect_escaped);
 if(n<0||(size_t)n>=cap||n>GOG_LOGIN_URL_MAX){out[0]=0;return -1;}return n;
}
static int hexv(char c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;}
int gog_auth_code_extract(const char *text,char out[GOG_AUTH_CODE_MAX+1]){
 if(!out)return GOG_AUTH_E_INPUT;wipe(out,GOG_AUTH_CODE_MAX+1);if(!text)return GOG_AUTH_E_INPUT;size_t n=strnlen(text,GOG_AUTH_PASTE_MAX+1);if(n>GOG_AUTH_PASTE_MAX)return GOG_AUTH_E_INPUT;
 size_t a=0;while(a<n&&strchr(" \t\r\n\"'",text[a]))++a;while(n>a&&strchr(" \t\r\n\"'",text[n-1]))--n;
 const char *s=text+a;size_t len=n-a,o=0;int rc=GOG_AUTH_E_INPUT;
 const char *q=NULL;for(size_t i=0;i+5<=len;++i)if(!memcmp(s+i,"code=",5)){q=s+i;break;}
 if(q){static const char *const prefix[2]={"https://embed.gog.com/on_login_success?","https://www.gog.com/on_login_success?"};const char *v=NULL;
  for(unsigned k=0;k<2&&!v;++k){size_t p=strlen(prefix[k]);if(len>=p&&!memcmp(s,prefix[k],p))v=s+p;}
  if(!v)goto done;
  const char *e=s+len,*h=memchr(v,'#',(size_t)(e-v));if(h)e=h;const char *found=NULL;
  for(const char *p=v;p<e;){const char *amp=memchr(p,'&',(size_t)(e-p));const char *end=amp?amp:e;if(end-p>=5&&!memcmp(p,"code=",5)){if(found)goto done;found=p+5;}if(!amp)break;p=amp+1;}
  if(!found)goto done;const char *end=memchr(found,'&',(size_t)(e-found));if(!end)end=e;
  for(const char *p=found;p<end;){char c=*p;if(c=='%'){if(end-p<3||hexv(p[1])<0||hexv(p[2])<0)goto done;c=(char)(hexv(p[1])*16+hexv(p[2]));p+=3;}else ++p;
   if(o>=GOG_AUTH_CODE_MAX||!code_char(c))goto done;out[o++]=c;}}
 else{for(size_t i=0;i<len;++i){if(o>=GOG_AUTH_CODE_MAX||!code_char(s[i]))goto done;out[o++]=s[i];}}
 if(o>=GOG_AUTH_CODE_MIN)rc=0;
 done:if(rc)wipe(out,GOG_AUTH_CODE_MAX+1);return rc;
}

/* ---- HTTPS GET (Connection: close, one request per connection) ---- */
typedef struct {int status;unsigned retry_after;unsigned char *body;size_t size;} Reply;
static void reply_free(Reply *r){if(r->body){wipe(r->body,GOG_AUTH_RESPONSE_LIMIT+1);memory_free(r->body);}memset(r,0,sizeof(*r));}
static int hdr_read(SteamTLS *s,char *out,size_t cap,uint64_t deadline){size_t n=0;while(n+1<cap){int rc=steam_tls_exact(s,out+n,1,deadline);if(rc)return rc;++n;if(n>=4&&!memcmp(out+n-4,"\r\n\r\n",4)){out[n]=0;return 0;}}return STEAM_IO_LIMIT;}
static int line_read(SteamTLS *s,char *out,size_t cap,uint64_t deadline){size_t n=0;while(n+1<cap){int rc=steam_tls_exact(s,out+n,1,deadline);if(rc)return rc;if(n&&out[n]=='\n'&&out[n-1]=='\r'){out[n-1]=0;return 0;}++n;}return STEAM_IO_LIMIT;}
static int hdr_value(const char *h,const char *key,char *out,size_t cap){const char *p=strstr(h,"\r\n");int found=0;size_t k=strlen(key);if(!p)return -1;p+=2;
 while(*p&&strncmp(p,"\r\n",2)){const char *end=strstr(p,"\r\n");if(!end)return -1;if((size_t)(end-p)>k&&p[k]==':'&&!strncasecmp(p,key,k)){if(found++)return -1;const char *v=p+k+1;while(v<end&&(*v==' '||*v=='\t'))++v;size_t n=(size_t)(end-v);while(n&&(v[n-1]==' '||v[n-1]=='\t'))--n;if(n>=cap)return -1;memcpy(out,v,n);out[n]=0;}p=end+2;}return found;}
/* GET host+target (target may carry credentials; authorization = bearer token or NULL). The request buffer is wiped on
 * every path; the reply body by reply_free. */
static int http_get(GogAuthCall *c,const char *host,const char *target,const char *bearer,Reply *r){
 memset(r,0,sizeof(*r));atomic_int local;atomic_init(&local,0);atomic_int *cancel=c->cancelled?c->cancelled:&local;
 if(atomic_load(cancel))return STEAM_IO_CANCELLED;if(c->deadline_ms&&np_milliseconds()>=c->deadline_ms)return STEAM_IO_TIMEOUT;
 size_t cap=strlen(target)+(bearer?strlen(bearer):0)+512;char *request=memory_alloc(cap);if(!request)return STEAM_IO_LIMIT;
 int n=snprintf(request,cap,"GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: " GOG_USER_AGENT "\r\nAccept: application/json\r\nAccept-Encoding: identity\r\nConnection: close\r\n%s%s%s\r\n",
  target,host,bearer?"Authorization: Bearer ":"",bearer?bearer:"",bearer?"\r\n":"");
 int rc=STEAM_IO_LIMIT;SteamTLS *s=NULL;uint64_t deadline=np_milliseconds()+REQUEST_MS;if(c->deadline_ms&&c->deadline_ms<deadline)deadline=c->deadline_ms;char hdr[HEADER_LIMIT];hdr[0]=0;
 if(n<0||(size_t)n>=cap)goto done;
 if(!(s=steam_tls_create(cancel)))goto done;if((rc=steam_tls_open(s,host,443,deadline)))goto done;rc=steam_tls_write(s,request,(size_t)n,deadline);wipe(request,cap);if(rc)goto done;
 char value[64],transfer[32],after[32];if((rc=hdr_read(s,hdr,sizeof(hdr),deadline)))goto done;
 if(sscanf(hdr,"HTTP/1.%*u %d",&r->status)!=1||r->status<100||r->status>599){rc=STEAM_IO_PROTOCOL;goto done;}
 int has_length=hdr_value(hdr,"Content-Length",value,sizeof(value)),chunked=hdr_value(hdr,"Transfer-Encoding",transfer,sizeof(transfer)),retry=hdr_value(hdr,"Retry-After",after,sizeof(after));
 if(retry==1){char *end;unsigned long v=strtoul(after,&end,10);if(end!=after&&!*end&&after[0]>='0'&&after[0]<='9')r->retry_after=v>RETRY_AFTER_MAX?RETRY_AFTER_MAX:(unsigned)v;}
 if(has_length<0||chunked<0||(has_length&&chunked)||(chunked&&strcasecmp(transfer,"chunked"))){rc=STEAM_IO_PROTOCOL;goto done;}
 const size_t limit=GOG_AUTH_RESPONSE_LIMIT;if(!(r->body=memory_alloc(limit+1))){rc=STEAM_IO_LIMIT;goto done;}size_t used=0;
 if(has_length){char *end=NULL;unsigned long long size=strtoull(value,&end,10);if(!*value||*end||value[0]=='-'||value[0]=='+'){rc=STEAM_IO_PROTOCOL;goto done;}if(size>limit){rc=STEAM_IO_LIMIT;goto done;}used=(size_t)size;if((rc=steam_tls_exact(s,r->body,used,deadline)))goto done;}
 else if(chunked){for(;;){char raw[128],*end;if((rc=line_read(s,raw,sizeof(raw),deadline)))goto done;unsigned long long size=strtoull(raw,&end,16);if(end==raw||(*end&&*end!=';')||raw[0]=='-'||raw[0]=='+'){rc=STEAM_IO_PROTOCOL;goto done;}if(size>limit-used){rc=STEAM_IO_LIMIT;goto done;}
  if(!size){unsigned trailers=0;do{if((rc=line_read(s,raw,sizeof(raw),deadline)))goto done;if(++trailers>32){rc=STEAM_IO_LIMIT;goto done;}}while(*raw);break;}
  if((rc=steam_tls_exact(s,r->body+used,(size_t)size,deadline)))goto done;used+=(size_t)size;char crlf[2];if((rc=steam_tls_exact(s,crlf,2,deadline)))goto done;if(memcmp(crlf,"\r\n",2)){rc=STEAM_IO_PROTOCOL;goto done;}}}
 else if(r->status!=204&&r->status!=304){while(used<limit){int got=steam_tls_read(s,r->body+used,limit-used,deadline);if(got<0){rc=got;goto done;}if(!got)break;used+=(size_t)got;}
  if(used==limit){unsigned char extra;int got=steam_tls_read(s,&extra,1,deadline);if(got!=0){rc=got<0?got:STEAM_IO_LIMIT;goto done;}}}
 r->body[used]=0;r->size=used;rc=0;
 done:wipe(request,cap);memory_free(request);wipe(hdr,sizeof(hdr));steam_tls_destroy(s);c->http_status=r->status;if(rc){reply_free(r);c->http_status=0;}return rc;
}

/* ---- JSON (gog_json wipes every cJSON block on release, also the partial tree of a failed parse: they hold tokens) ---- */
static void json_free(cJSON *j){cJSON_Delete(j);}
static int nul_escape(const unsigned char *b,size_t n){for(size_t i=0;i+6<=n;++i)if(b[i]=='\\'&&(b[i+1]|0x20)=='u'&&b[i+2]=='0'&&b[i+3]=='0'&&b[i+4]=='0'&&b[i+5]=='0')return 1;return 0;}
static cJSON *json_parse(const Reply *r){if(!r->size||nul_escape(r->body,r->size))return NULL;cJSON *j=gog_json_parse((const char *)r->body,r->size,NULL);if(j&&!cJSON_IsObject(j)){json_free(j);return NULL;}return j;}
static const char *jstr(const cJSON *o,const char *k){const cJSON *v=cJSON_GetObjectItemCaseSensitive(o,k);return cJSON_IsString(v)&&v->valuestring?v->valuestring:NULL;}
static int jnum(const cJSON *o,const char *k,double lo,double hi,int64_t *out){const cJSON *v=cJSON_GetObjectItemCaseSensitive(o,k);if(!cJSON_IsNumber(v)||v->valuedouble!=v->valuedouble||v->valuedouble<lo||v->valuedouble>hi||v->valuedouble!=(double)(int64_t)v->valuedouble)return 0;*out=(int64_t)v->valuedouble;return 1;}
/* Non-2xx -> GOG_AUTH_* (error bodies are UNVERIFIED: the status decides, OAuth "invalid_grant" also rejects). */
static int classify(GogAuthCall *c,const Reply *r){
 if(r->status==429){c->retry_after_s=r->retry_after?r->retry_after:5;return GOG_AUTH_E_THROTTLED;}
 if(r->status>=500)return GOG_AUTH_E_SERVER;
 if(r->status==400||r->status==401||r->status==403)return GOG_AUTH_E_REJECTED;
 cJSON *j=json_parse(r);const char *err=j?jstr(j,"error"):NULL;int rc=err&&(!strcmp(err,"invalid_grant")||!strcmp(err,"invalid_token"))?GOG_AUTH_E_REJECTED:GOG_AUTH_E_RESPONSE;json_free(j);return rc;
}

/* ---- query building ---- */
typedef struct {char *p;size_t n,cap;int bad;} Buf;
static void put(Buf *b,const char *s){size_t k=strlen(s);if(b->bad||k>=b->cap-b->n){b->bad=1;return;}memcpy(b->p+b->n,s,k+1);b->n+=k;}
static void put_escaped(Buf *b,const char *s){static const char hx[]="0123456789ABCDEF";for(;*s&&!b->bad;++s){unsigned char ch=(unsigned char)*s;
 if((ch>='a'&&ch<='z')||(ch>='A'&&ch<='Z')||(ch>='0'&&ch<='9')||ch=='-'||ch=='.'||ch=='_'||ch=='~'){char t[2]={(char)ch,0};put(b,t);}else{char t[4]={'%',hx[ch>>4],hx[ch&15],0};put(b,t);}}}
static char *buf_new(Buf *b,size_t cap){b->n=0;b->bad=0;b->cap=cap;b->p=memory_alloc(cap);if(b->p)b->p[0]=0;else b->bad=1;return b->p;}
static void buf_free(Buf *b){if(b->p){wipe(b->p,b->cap);memory_free(b->p);}memset(b,0,sizeof(*b));}

/* ---- token grant ---- */
/* need_refresh: the answer must carry a refresh token (account grants). */
static int parse_token(const cJSON *j,int need_refresh,GogToken *t){
 memset(t,0,sizeof(*t));const char *s=jstr(j,"access_token"),*type=jstr(j,"token_type"),*uid=jstr(j,"user_id");int64_t v;
 if(!opaque(s,GOG_TOKEN_MAX)||(type&&strcasecmp(type,"bearer"))||!gog_user_id_valid(uid))return GOG_AUTH_E_RESPONSE;
 copy(t->access_token,sizeof(t->access_token),s);copy(t->user_id,sizeof(t->user_id),uid);
 if(jnum(j,"expires_in",1,31536000.0,&v))t->expires_at=sat_add(now_s(),v);else if(cJSON_GetObjectItemCaseSensitive(j,"expires_in"))return GOG_AUTH_E_RESPONSE;
 if((s=jstr(j,"refresh_token"))){if(!opaque(s,GOG_REFRESH_MAX))return GOG_AUTH_E_RESPONSE;copy(t->refresh_token,sizeof(t->refresh_token),s);}else if(need_refresh)return GOG_AUTH_E_RESPONSE;
 return 0;
}
/* GET auth.gog.com/token?<query>; on 2xx parses into *out (heap temp copied only on success). */
static int grant(GogAuthCall *c,const char *query,int need_refresh,GogToken *out){
 Reply r;int rc=http_get(c,GOG_AUTH_HOST,query,NULL,&r);if(rc)return rc;
 if(r.status<200||r.status>299){rc=classify(c,&r);reply_free(&r);return rc;}
 cJSON *j=json_parse(&r);reply_free(&r);if(!j)return GOG_AUTH_E_RESPONSE;GogToken *t=memory_alloc(sizeof(*t));if(!t){json_free(j);return STEAM_IO_LIMIT;}
 rc=parse_token(j,need_refresh,t);json_free(j);if(!rc)memcpy(out,t,sizeof(*t));gog_token_wipe(t);memory_free(t);return rc;
}
/* "/token?client_id=..&client_secret=..&grant_type=<g>&<key>=<value>[&redirect_uri=..][&without_new_session=1]" */
static int query(Buf *b,const char *id,const char *secret,const char *grant_type,const char *key,const char *value,int redirect,int no_session){
 if(!buf_new(b,strlen(id)+strlen(secret)+strlen(value)*3+256))return STEAM_IO_LIMIT;
 put(b,"/token?client_id=");put_escaped(b,id);put(b,"&client_secret=");put_escaped(b,secret);put(b,"&grant_type=");put(b,grant_type);put(b,"&");put(b,key);put(b,"=");put_escaped(b,value);
 if(redirect){put(b,"&redirect_uri=");put(b,redirect_escaped);}if(no_session)put(b,"&without_new_session=1");return b->bad?GOG_AUTH_E_INPUT:0;
}
int gog_auth_exchange_code(GogAuthCall *c,const char *code,GogToken *out){
 if(!c||!out||!code)return GOG_AUTH_E_INPUT;size_t n=strnlen(code,GOG_AUTH_CODE_MAX+1);if(n<GOG_AUTH_CODE_MIN||n>GOG_AUTH_CODE_MAX)return GOG_AUTH_E_INPUT;for(size_t i=0;i<n;++i)if(!code_char(code[i]))return GOG_AUTH_E_INPUT;
 gog_auth_call_reset(c);c->stage=GOG_AUTH_STAGE_CODE;Buf b;int rc=query(&b,GOG_CLIENT_ID,client_secret,"authorization_code","code",code,1,0);if(!rc)rc=grant(c,b.p,1,out);buf_free(&b);return rc;
}
int gog_auth_refresh(GogAuthCall *c,GogToken *t){
 if(!c||!t||!opaque(t->refresh_token,GOG_REFRESH_MAX)||(t->user_id[0]&&!gog_user_id_valid(t->user_id)))return GOG_AUTH_E_INPUT;gog_auth_call_reset(c);c->stage=GOG_AUTH_STAGE_REFRESH;
 GogToken *fresh=memory_alloc(sizeof(*fresh));if(!fresh)return STEAM_IO_LIMIT;Buf b;int rc=query(&b,GOG_CLIENT_ID,client_secret,"refresh_token","refresh_token",t->refresh_token,0,0);if(!rc)rc=grant(c,b.p,1,fresh);buf_free(&b);
 if(!rc&&t->user_id[0]&&strcmp(fresh->user_id,t->user_id))rc=GOG_AUTH_E_RESPONSE;
 if(!rc){memcpy(fresh->username,t->username,sizeof(fresh->username));memcpy(t,fresh,sizeof(*t));}
 gog_token_wipe(fresh);memory_free(fresh);return rc;
}
int gog_auth_game_token(GogAuthCall *c,const char *refresh,const char *id,const char *secret,char *access,size_t cap,char *uid,size_t ucap){
 if(access&&cap)wipe(access,cap);if(uid&&ucap)wipe(uid,ucap);
 if(!c||!access||!uid||!cap||!ucap||!opaque(refresh,GOG_REFRESH_MAX)||!alnum(id,GOG_GAME_CLIENT_MAX)||!alnum(secret,GOG_GAME_CLIENT_MAX))return GOG_AUTH_E_INPUT;
 gog_auth_call_reset(c);c->stage=GOG_AUTH_STAGE_GAME_TOKEN;GogToken *t=memory_alloc(sizeof(*t));if(!t)return STEAM_IO_LIMIT;
 Buf b;int rc=query(&b,id,secret,"refresh_token","refresh_token",refresh,0,1);if(!rc)rc=grant(c,b.p,0,t);buf_free(&b);
 if(!rc&&(copy(access,cap,t->access_token)||copy(uid,ucap,t->user_id))){wipe(access,cap);wipe(uid,ucap);rc=GOG_AUTH_E_INPUT;}
 gog_token_wipe(t);memory_free(t);return rc;
}
int gog_auth_user(GogAuthCall *c,const char *access,char *name,size_t cap,char sum[GOG_CHECKSUM_MAX+1]){
 if(name&&cap)wipe(name,cap);if(sum)wipe(sum,GOG_CHECKSUM_MAX+1);if(!c||!name||!cap||!sum||!opaque(access,GOG_TOKEN_MAX))return GOG_AUTH_E_INPUT;
 gog_auth_call_reset(c);c->stage=GOG_AUTH_STAGE_USER;Reply r;int rc=http_get(c,GOG_EMBED_HOST,"/userData.json",access,&r);if(rc)return rc;
 if(r.status<200||r.status>299){rc=classify(c,&r);reply_free(&r);return rc;}
 cJSON *j=json_parse(&r);reply_free(&r);if(!j)return GOG_AUTH_E_RESPONSE;
 const cJSON *in=cJSON_GetObjectItemCaseSensitive(j,"isLoggedIn"),*ck=cJSON_GetObjectItemCaseSensitive(j,"checksum");const char *u=jstr(j,"username"),*g=cJSON_IsObject(ck)?jstr(ck,"games"):NULL;
 if(cJSON_IsFalse(in))rc=GOG_AUTH_E_REJECTED;
 else{if(u&&display_text(u,GOG_NAME_MAX))copy(name,cap,u);if(g&&alnum(g,GOG_CHECKSUM_MAX))copy(sum,GOG_CHECKSUM_MAX+1,g);}
 json_free(j);return rc;
}

/* ---- session record GOGS1 (session_store PROVIDER_GOG: gog-session.bin/.key, envelope PS5GOG01) ----
 * "GOGS1\0\0\0" u32 version=1 | u16 len + refresh_token | u16 len + user_id | u16 len + username | i64 saved_at (LE). */
enum {PLAIN_MAX=12+2+GOG_REFRESH_MAX+2+GOG_USER_ID_MAX+2+GOG_NAME_MAX+8};
_Static_assert(PLAIN_MAX<=SESSION_STORE_MAX,"GOG record fits the session store");
static const unsigned char magic[8]={'G','O','G','S','1',0,0,0};
static int field(const unsigned char *p,size_t n,size_t *at,char *out,size_t max){if(*at+2>n)return -1;size_t k=p[*at]|(size_t)p[*at+1]<<8;*at+=2;if(k>max||*at+k>n)return -1;memcpy(out,p+*at,k);out[k]=0;*at+=k;return memchr(out,0,k)?-1:0;}
static void put_field(unsigned char *p,size_t *at,const char *s){size_t k=strlen(s);p[(*at)++]=(unsigned char)k;p[(*at)++]=(unsigned char)(k>>8);memcpy(p+*at,s,k);*at+=k;}
int gog_auth_store_load(const char *directory,GogToken *t){
 if(!t)return -1;gog_token_wipe(t);unsigned char *plain=memory_alloc(PLAIN_MAX+1);size_t n=0,at=12;int rc;if(!plain)return -1;
 if((rc=session_store_load(directory,PROVIDER_GOG,plain,PLAIN_MAX,&n)))goto done;rc=-1;
 if(n<12+6+8||memcmp(plain,magic,8)||plain[8]!=1||plain[9]||plain[10]||plain[11])goto done;
 if(field(plain,n,&at,t->refresh_token,GOG_REFRESH_MAX)||field(plain,n,&at,t->user_id,GOG_USER_ID_MAX)||field(plain,n,&at,t->username,GOG_NAME_MAX)||at+8!=n)goto done;
 if(!opaque(t->refresh_token,GOG_REFRESH_MAX)||!gog_user_id_valid(t->user_id)||(t->username[0]&&!display_text(t->username,GOG_NAME_MAX)))goto done;rc=0;
 done:if(rc)gog_token_wipe(t);wipe(plain,PLAIN_MAX+1);memory_free(plain);return rc;
}
int gog_auth_store_save(const char *directory,const GogToken *t){
 if(!t||!opaque(t->refresh_token,GOG_REFRESH_MAX)||!gog_user_id_valid(t->user_id)||(t->username[0]&&!display_text(t->username,GOG_NAME_MAX)))return -1;
 unsigned char *plain=memory_calloc(1,PLAIN_MAX);if(!plain)return -1;size_t at=12;memcpy(plain,magic,8);plain[8]=1;
 put_field(plain,&at,t->refresh_token);put_field(plain,&at,t->user_id);put_field(plain,&at,t->username);uint64_t saved=(uint64_t)now_s();for(unsigned i=0;i<8;++i)plain[at++]=(unsigned char)(saved>>(i*8));
 int rc=session_store_save(directory,PROVIDER_GOG,plain,at);wipe(plain,PLAIN_MAX);memory_free(plain);return rc;
}
int gog_auth_store_begin_logout(const char *directory){return session_store_begin_logout(directory,PROVIDER_GOG);}
int gog_auth_store_clear_credentials(const char *directory){return session_store_clear_credentials(directory,PROVIDER_GOG);}
int gog_auth_store_finish_logout(const char *directory){return session_store_finish_logout(directory,PROVIDER_GOG);}
