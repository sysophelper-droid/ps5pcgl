/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(epic): Epic cloud saves (datastorage savesync): download and upload | Zapisy w chmurze Epic (datastorage savesync): pobieranie i wysyłanie
 * Epic Games cloud saves (see epic_cloud.h). Formats and endpoints follow Legendary (GPL-3.0)
 * legendary/models/manifest.py, legendary/models/chunk.py, legendary/utils/savegame_helper.py,
 * legendary/utils/rolling_hash.py, legendary/core.py get_save_path/download_saves/upload_save and
 * legendary/api/egs.py get_user_cloud_saves; this is an independent C implementation
 * (docs/research/EPIC_RESEARCH.md section 5). Nothing here logs. */
#define MINIZ_NO_ARCHIVE_APIS
#define MINIZ_NO_DEFLATE_APIS
#define MINIZ_NO_ZLIB_APIS
#define MINIZ_NO_STDIO
#include "epic_cloud.h"
#include "steam_transport.h"
#include "memory_budget.h"
#include "net_platform.h"
#include "app_paths.h"
#include "../third_party/cjson/cJSON.h"
#include "../third_party/miniz/miniz_tinfl.h"
#include <mbedtls/sha1.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define MANIFEST_MAGIC 0x44BEC00Cu
#define CHUNK_MAGIC 0xB1FE3AA2u
#define UPLOAD_VERSION 18u          /* Legendary Manifest() default: header 41 B, ChunksV4 */
#define USER_AGENT "UELauncher/11.0.1-14907503+++Portal+Release-Live Windows/10.0.19041.1.256.64bit"
#define IO_BLOCK (64u*1024u)

/* ---------------------------------------------------------------- small helpers */
static void wipe(void *p,size_t n){volatile unsigned char *v=p;while(n--)*v++=0;}
static void wipe_free(void *p,size_t n){if(p){wipe(p,n);memory_free(p);}}
static uint32_t rd32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static uint64_t rd64(const unsigned char *p){return (uint64_t)rd32(p)|(uint64_t)rd32(p+4)<<32;}
static void wr32(unsigned char *p,uint32_t v){for(int i=0;i<4;++i)p[i]=(unsigned char)(v>>(8*i));}
static void wr64(unsigned char *p,uint64_t v){wr32(p,(uint32_t)v);wr32(p+4,(uint32_t)(v>>32));}
static int sha1(const unsigned char *p,size_t n,unsigned char out[20]){return mbedtls_sha1(p,n,out)?-1:0;}
static char *dup_str(const char *s){size_t n=strlen(s)+1;char *r=memory_alloc(n);if(r)memcpy(r,s,n);return r;}
static int is_cancelled(const EpicCloudIo *io){return io&&io->cancelled&&atomic_load(io->cancelled);}
static void set_stage(EpicCloudStatus *st,int stage){if(st)st->stage=stage;}
static int hex_id(const char *s){if(!s||strlen(s)!=32)return 0;for(;*s;++s)if(!((*s>='0'&&*s<='9')||(*s>='a'&&*s<='f')))return 0;return 1;}
static int alnum(int c){return (c>='0'&&c<='9')||(c>='a'&&c<='z')||(c>='A'&&c<='Z');}
static int app_ok(const char *s){size_t n=s?strlen(s):0;if(!n||n>128||!alnum((unsigned char)s[0]))return 0;for(;*s;++s)if(!alnum((unsigned char)*s)&&*s!='.'&&*s!='_'&&*s!='-')return 0;return 1;}
static int token_ok(const char *s){size_t n=s?strlen(s):0;if(!n||n>8192)return 0;for(;*s;++s)if((unsigned char)*s<33||(unsigned char)*s>126)return 0;return 1;}
static int io_ok(const EpicCloudIo *io){return io&&io->transport.send&&hex_id(io->account_id)&&app_ok(io->app_name)&&token_ok(io->access_token);}
static int host_ok(const char *h){size_t n=h?strlen(h):0;int dots=0,alpha=0;if(!n||n>253||h[0]=='.'||h[0]=='-'||h[n-1]=='.'||h[n-1]=='-')return 0;
 for(size_t i=0;i<n;++i){char c=h[i];if(c=='.'){if(h[i+1]=='.')return 0;++dots;}else if(c>='a'&&c<='z')alpha=1;else if(!((c>='0'&&c<='9')||c=='-'))return 0;}return dots&&alpha;}
const char *epic_cloud_error_name(int e){
 static const char *n[EPIC_CLOUD_E_COUNT]={"ok","argument","transport","certificate","auth","refused","server","throttled","response","link","link_refused","not_found","damaged","incomplete","too_large","local_io","local_changed","path","empty","cancelled","memory","unsupported"};
 return e>=0&&e<EPIC_CLOUD_E_COUNT?n[e]:"unknown";
}

/* ---------------------------------------------------------------- times and names */
static int64_t days_from_civil(int64_t y,int m,int d){y-=m<=2;int64_t era=(y>=0?y:y-399)/400;int64_t yoe=y-era*400;int64_t doy=(153*(m+(m>2?-3:9))+2)/5+d-1;int64_t doe=yoe*365+yoe/4-yoe/100+doy;return era*146097+doe-719468;}
/* Inverse of days_from_civil (gmtime_r is not importable in the native app). */
static void civil_from_days(int64_t z,int *y,int *m,int *d){z+=719468;int64_t era=(z>=0?z:z-146096)/146097,doe=z-era*146097,yoe=(doe-doe/1460+doe/36524-doe/146096)/365,doy=doe-(365*yoe+yoe/4-yoe/100),mp=(5*doy+2)/153;*d=(int)(doy-(153*mp+2)/5+1);*m=(int)(mp<10?mp+3:mp-9);*y=(int)(yoe+era*400+(*m<=2));}
static int month_days(int y,int m){static const int d[12]={31,28,31,30,31,30,31,31,30,31,30,31};return m==2&&((y%4==0&&y%100)||y%400==0)?29:d[m-1];}
static int digits(const char *s,int n,int *out){int v=0;for(int i=0;i<n;++i){if(s[i]<'0'||s[i]>'9')return -1;v=v*10+(s[i]-'0');}*out=v;return 0;}
static int civil(int y,int mo,int d,int h,int mi,int s,int64_t *out){if(y<1970||y>9999||mo<1||mo>12||d<1||d>month_days(y,mo)||h>23||mi>59||s>59)return -1;*out=days_from_civil(y,mo,d)*86400+h*3600+mi*60+s;return 0;}
int epic_cloud_manifest_name(int64_t utc,char out[EPIC_CLOUD_NAME_MAX]){
 if(!out)return -1;out[0]=0;if(utc<0||utc>253402300799LL)return -1;int y,mo,d,s=(int)(utc%86400);civil_from_days(utc/86400,&y,&mo,&d);
 int n=snprintf(out,EPIC_CLOUD_NAME_MAX,"%04d.%02d.%02d-%02d.%02d.%02d.manifest",y,mo,d,s/3600,s/60%60,s%60);return n==28?0:-1;
}
int epic_cloud_parse_manifest_name(const char *s,int64_t *utc){
 int y,mo,d,h,mi,se;if(!s||strlen(s)!=28||strcmp(s+19,".manifest")||s[4]!='.'||s[7]!='.'||s[10]!='-'||s[13]!='.'||s[16]!='.')return -1;
 if(digits(s,4,&y)||digits(s+5,2,&mo)||digits(s+8,2,&d)||digits(s+11,2,&h)||digits(s+14,2,&mi)||digits(s+17,2,&se))return -1;
 int64_t v;if(civil(y,mo,d,h,mi,se,&v))return -1;if(utc)*utc=v;return 0;
}
/* "YYYY-MM-DDTHH:MM:SS[.fff]Z" */
static int64_t iso_time(const char *s){
 int y,mo,d,h,mi,se;int64_t v;if(!s||strlen(s)<20||s[4]!='-'||s[7]!='-'||s[10]!='T'||s[13]!=':'||s[16]!=':')return -1;
 if(digits(s,4,&y)||digits(s+5,2,&mo)||digits(s+8,2,&d)||digits(s+11,2,&h)||digits(s+14,2,&mi)||digits(s+17,2,&se))return -1;
 const char *p=s+19;if(*p=='.'){++p;if(*p<'0'||*p>'9')return -1;while(*p>='0'&&*p<='9')++p;}if(strcmp(p,"Z"))return -1;return civil(y,mo,d,h,mi,se,&v)?-1:v;
}

/* ---------------------------------------------------------------- relative names */
static int safe_rel(const char *s){
 size_t n=s?strlen(s):0;if(!n||n>=EPIC_CLOUD_PATH_MAX||s[0]=='/'||s[n-1]=='/')return 0;
 for(const char *p=s;*p;){size_t k=strcspn(p,"/");if(!k||(k==1&&p[0]=='.')||(k==2&&p[0]=='.'&&p[1]=='.'))return 0;
  for(size_t i=0;i<k;++i){unsigned char c=(unsigned char)p[i];if(c<32||c==127||c=='\\'||c==':')return 0;}p+=k;if(*p)++p;}
 return 1;
}
/* 1 manifest, 2 chunk, 0 unknown */
static int rel_kind(const char *rel){
 if(!strncmp(rel,"manifests/",10))return !epic_cloud_parse_manifest_name(rel+10,NULL);
 if(strncmp(rel,"Chunks",6)||!safe_rel(rel)||strlen(rel)>255)return 0;size_t n=strlen(rel);if(n<7||strcmp(rel+n-6,".chunk"))return 0;
 for(const char *p=rel;*p;++p)if(!alnum((unsigned char)*p)&&*p!='/'&&*p!='_'&&*p!='-'&&*p!='.')return 0;return 2;
}
int epic_cloud_parse_link(const char *url,char *host,size_t hc,char *path,size_t pc){
 if(host&&hc)host[0]=0;if(path&&pc)path[0]=0;
 if(!url||!host||!path||strncmp(url,"https://",8))return -1;const char *h=url+8;size_t n=strcspn(h,"/?#");const char *colon=memchr(h,':',n);size_t hn=colon?(size_t)(colon-h):n;
 if(colon&&(n-hn!=4||memcmp(colon,":443",4)))return -1;if(!hn||hn>=hc||hn>253)return -1;
 for(size_t i=0;i<hn;++i){char c=h[i];host[i]=(char)(c>='A'&&c<='Z'?c+32:c);}host[hn]=0;if(!host_ok(host)){host[0]=0;return -1;}
 const char *p=h+n;size_t pl=strlen(p);if(*p!='/'||pl>=pc||pl>=EPIC_CLOUD_LINK_MAX){host[0]=0;return -1;}
 for(size_t i=0;i<pl;++i)if((unsigned char)p[i]<33||(unsigned char)p[i]>126||p[i]=='#'){host[0]=0;return -1;}
 memcpy(path,p,pl+1);return 0;
}

/* ---------------------------------------------------------------- listing */
typedef struct {char *rel,*link;int64_t build,modified;int kind;size_t order;} Entry;
struct EpicCloudListing {Entry *e;size_t n;size_t *man;size_t nman,nchunk;unsigned skipped;char *arena;size_t arena_size;};
static int entry_cmp(const void *a,const void *b){const Entry *x=a,*y=b;int c=strcmp(x->rel,y->rel);return c?c:x->order<y->order?-1:x->order>y->order;}
void epic_cloud_listing_free(EpicCloudListing *l){if(!l)return;wipe_free(l->arena,l->arena_size);memory_free(l->e);memory_free(l->man);wipe(l,sizeof(*l));memory_free(l);}
/* Key -> relative name: "<rel>" or "[...]/<acct>/<app>/<rel>" with acct/app at the start or after '/'. */
static const char *key_rel(const char *key,const char *acct,const char *app){
 size_t a=strlen(acct),b=strlen(app);for(const char *p=key;p;){if(!strncmp(p,acct,a)&&p[a]=='/'&&!strncmp(p+a+1,app,b)&&p[a+1+b]=='/')return p+a+b+2;p=strchr(p,'/');if(p)++p;}
 return rel_kind(key)?key:NULL;
}
/* Accepted listing entry: object with a string `field` holding a valid signed link, key mapping to a known name. */
static cJSON *entry_link(cJSON *it,const char *acct,const char *app,const char *field,char *host,char *path,const char **rel,int *kind){
 *rel=NULL;*kind=0;if(!cJSON_IsObject(it)||!it->string)return NULL;cJSON *link=cJSON_GetObjectItemCaseSensitive(it,field);
 const char *r=key_rel(it->string,acct,app);int k=r?rel_kind(r):0;
 if(!k||!cJSON_IsString(link)||!link->valuestring||epic_cloud_parse_link(link->valuestring,host,256,path,EPIC_CLOUD_LINK_MAX))return NULL;
 *rel=r;*kind=k;return link;
}
static int parse_files(const char *json,size_t size,const char *acct,const char *app,const char *field,EpicCloudListing **out){
 *out=NULL;if(!json||!size||size>EPIC_CLOUD_LIST_LIMIT)return EPIC_CLOUD_E_RESPONSE;
 const char *end=NULL;cJSON *root=cJSON_ParseWithLengthOpts(json,size,&end,0);if(!root)return EPIC_CLOUD_E_RESPONSE;
 while(end&&end<json+size&&(*end==' '||*end=='\n'||*end=='\r'||*end=='\t'))++end;
 cJSON *files=cJSON_GetObjectItemCaseSensitive(root,"files");int rc=EPIC_CLOUD_E_RESPONSE;EpicCloudListing *l=NULL;
 if(end!=json+size||!cJSON_IsObject(root)||!cJSON_IsObject(files))goto done;
 l=memory_calloc(1,sizeof(*l));if(!l){rc=EPIC_CLOUD_E_MEMORY;goto done;}
 size_t count=0,bytes=0;cJSON *it;char host[256],*path=memory_alloc(EPIC_CLOUD_LINK_MAX);if(!path){rc=EPIC_CLOUD_E_MEMORY;goto done;}
 /* both passes use the same acceptance test (entry_link), so the second never stores more than the first sized */
 cJSON_ArrayForEach(it,files){if(count>=EPIC_CLOUD_MAX_ENTRIES)break;const char *rel;int kind;cJSON *link=entry_link(it,acct,app,field,host,path,&rel,&kind);
  if(!link)continue;++count;bytes+=strlen(rel)+strlen(link->valuestring)+2;}
 l->e=memory_calloc(count?count:1,sizeof(Entry));l->arena_size=bytes?bytes:1;l->arena=memory_alloc(l->arena_size);l->man=memory_calloc(count?count:1,sizeof(size_t));
 if(!l->e||!l->arena||!l->man){wipe_free(path,EPIC_CLOUD_LINK_MAX);rc=EPIC_CLOUD_E_MEMORY;goto done;}
 size_t used=0;
 cJSON_ArrayForEach(it,files){
  const char *rel=NULL;int kind=0;cJSON *link=entry_link(it,acct,app,field,host,path,&rel,&kind),*mod=cJSON_GetObjectItemCaseSensitive(it,"lastModified");
  size_t rn=link?strlen(rel)+1:0,ln=link?strlen(link->valuestring)+1:0;
  if(!link||l->n>=count||rn+ln>l->arena_size-used){++l->skipped;continue;}
  Entry *e=&l->e[l->n++];e->rel=l->arena+used;memcpy(e->rel,rel,rn);used+=rn;e->link=l->arena+used;memcpy(e->link,link->valuestring,ln);used+=ln;
  e->kind=kind;e->order=l->n;e->modified=cJSON_IsString(mod)?iso_time(mod->valuestring):-1;e->build=-1;if(kind==1)epic_cloud_parse_manifest_name(rel+10,&e->build);
 }
 wipe(host,sizeof(host));wipe_free(path,EPIC_CLOUD_LINK_MAX);
 qsort(l->e,l->n,sizeof(Entry),entry_cmp);size_t w=0;
 for(size_t i=0;i<l->n;++i){if(w&&!strcmp(l->e[w-1].rel,l->e[i].rel)){++l->skipped;continue;}l->e[w++]=l->e[i];}l->n=w;
 for(size_t i=0;i<l->n;++i){if(l->e[i].kind==1)l->man[l->nman++]=i;else ++l->nchunk;}
 /* newest first: names sort chronologically, so reverse name order */
 for(size_t i=0;i<l->nman/2;++i){size_t t=l->man[i];l->man[i]=l->man[l->nman-1-i];l->man[l->nman-1-i]=t;}
 rc=0;
done:
 if(rc){epic_cloud_listing_free(l);l=NULL;}
 /* cJSON copies may hold signed links: wipe the decoded strings before release */
 /* (keys carry the account id / appName, values the signed links) */
 if(root){cJSON *f=cJSON_GetObjectItemCaseSensitive(root,"files");if(cJSON_IsObject(f))cJSON_ArrayForEach(it,f){cJSON *x;if(it->string)wipe(it->string,strlen(it->string));
   if(cJSON_IsString(it)&&it->valuestring)wipe(it->valuestring,strlen(it->valuestring));
   cJSON_ArrayForEach(x,it){if(x->string)wipe(x->string,strlen(x->string));if(cJSON_IsString(x)&&x->valuestring)wipe(x->valuestring,strlen(x->valuestring));}}}
 cJSON_Delete(root);*out=l;return rc;
}
int epic_cloud_parse_listing(const char *json,size_t size,const char *acct,const char *app,EpicCloudListing **out){
 if(!out)return EPIC_CLOUD_E_ARGUMENT;*out=NULL;if(!hex_id(acct)||!app_ok(app))return EPIC_CLOUD_E_ARGUMENT;return parse_files(json,size,acct,app,"readLink",out);
}
size_t epic_cloud_manifest_count(const EpicCloudListing *l){return l?l->nman:0;}
size_t epic_cloud_chunk_count(const EpicCloudListing *l){return l?l->nchunk:0;}
unsigned epic_cloud_skipped(const EpicCloudListing *l){return l?l->skipped:0;}
int epic_cloud_manifest_at(const EpicCloudListing *l,size_t i,EpicCloudManifest *out){
 if(!l||!out||i>=l->nman)return -1;const Entry *e=&l->e[l->man[i]];out->name=e->rel+10;out->build_time=e->build;out->last_modified=e->modified;return 0;
}
const char *epic_cloud_link(const EpicCloudListing *l,const char *rel){
 if(!l||!rel)return NULL;size_t lo=0,hi=l->n;while(lo<hi){size_t mid=(lo+hi)/2;int c=strcmp(l->e[mid].rel,rel);if(!c)return l->e[mid].link;if(c<0)lo=mid+1;else hi=mid;}return NULL;
}

/* ---------------------------------------------------------------- HTTPS transport */
static int tls_headers(SteamTLS *s,char *out,size_t cap,uint64_t dl){size_t n=0;while(n+1<cap){int rc=steam_tls_exact(s,out+n,1,dl);if(rc)return rc;++n;if(n>=4&&!memcmp(out+n-4,"\r\n\r\n",4)){out[n]=0;return 0;}}return STEAM_IO_LIMIT;}
static int tls_line(SteamTLS *s,char *out,size_t cap,uint64_t dl){size_t n=0;while(n+1<cap){int rc=steam_tls_exact(s,out+n,1,dl);if(rc)return rc;if(n&&out[n]=='\n'&&out[n-1]=='\r'){out[n-1]=0;return 0;}++n;}return STEAM_IO_LIMIT;}
/* -1 malformed/duplicate, 0 absent, 1 found */
static int header_value(const char *h,const char *key,char *out,size_t cap){
 const char *p=strstr(h,"\r\n");int found=0;size_t k=strlen(key);if(!p)return -1;p+=2;
 while(*p&&strncmp(p,"\r\n",2)){const char *e=strstr(p,"\r\n");if(!e)return -1;if(*p==' '||*p=='\t'||!memchr(p,':',(size_t)(e-p)))return -1;
  if((size_t)(e-p)>k&&p[k]==':'&&!strncasecmp(p,key,k)){if(found++)return -1;const char *v=p+k+1;while(v<e&&(*v==' '||*v=='\t'))++v;size_t n=(size_t)(e-v);while(n&&(v[n-1]==' '||v[n-1]=='\t'))--n;if(n>=cap)return -1;memcpy(out,v,n);out[n]=0;}
  p=e+2;}
 return found;
}
static int https_send(void *ctx,const EpicCloudRequest *r,unsigned char **out,size_t *length,int *status,unsigned *retry_after){
 atomic_int *cancelled=ctx;*out=NULL;*length=0;*status=0;*retry_after=0;
 if(!cancelled||!r||!host_ok(r->host)||!r->path||r->path[0]!='/'||strpbrk(r->path,"\r\n \t")||!r->response_limit||r->response_limit>EPIC_CLOUD_MANIFEST_LIMIT)return STEAM_IO_PROTOCOL;
 if(r->method<EPIC_CLOUD_GET||r->method>EPIC_CLOUD_PUT||(r->authorization&&strpbrk(r->authorization,"\r\n"))||(r->method!=EPIC_CLOUD_GET&&(!r->content_type||strpbrk(r->content_type,"\r\n")))||(r->body_size&&!r->body))return STEAM_IO_PROTOCOL;
 const char *verb=r->method==EPIC_CLOUD_GET?"GET":r->method==EPIC_CLOUD_POST?"POST":"PUT";
 size_t cap=strlen(r->path)+strlen(r->host)+(r->authorization?strlen(r->authorization):0)+(r->content_type?strlen(r->content_type):0)+512;
 char *req=memory_alloc(cap);if(!req)return STEAM_IO_LIMIT;
 int n=snprintf(req,cap,"%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: " USER_AGENT "\r\nAccept: */*\r\nAccept-Encoding: identity\r\nConnection: close\r\n",verb,r->path,r->host);
 if(r->authorization&&n>0)n+=snprintf(req+n,cap-(size_t)n,"Authorization: %s\r\n",r->authorization);
 if(r->method!=EPIC_CLOUD_GET&&n>0)n+=snprintf(req+n,cap-(size_t)n,"Content-Type: %s\r\nContent-Length: %zu\r\n",r->content_type,r->body_size);
 if(n>0)n+=snprintf(req+n,cap-(size_t)n,"\r\n");
 if(n<=0||(size_t)n>=cap){wipe_free(req,cap);return STEAM_IO_LIMIT;}
 SteamTLS *s=steam_tls_create(cancelled);if(!s){wipe_free(req,cap);return STEAM_IO_LIMIT;}
 unsigned char *body=NULL;uint64_t dl=np_milliseconds()+60000;int rc=steam_tls_open(s,r->host,443,dl);
 if(!rc)rc=steam_tls_write(s,req,(size_t)n,dl);wipe_free(req,cap);req=NULL;
 if(!rc&&r->body_size)rc=steam_tls_write(s,r->body,r->body_size,dl);if(rc)goto done;
 char hdr[16384],value[64];if((rc=tls_headers(s,hdr,sizeof(hdr),dl)))goto done;
 int code=0;if(strncmp(hdr,"HTTP/1.",7)||(hdr[7]!='0'&&hdr[7]!='1')||hdr[8]!=' '||digits(hdr+9,3,&code)||(hdr[12]!=' '&&hdr[12]!='\r')||code<100){rc=STEAM_IO_PROTOCOL;goto done;}
 int ra=header_value(hdr,"Retry-After",value,sizeof(value));if(ra<0){rc=STEAM_IO_PROTOCOL;goto done;}
 if(ra==1){char *e=NULL;unsigned long v=strtoul(value,&e,10);if(value[0]>='0'&&value[0]<='9'&&e&&!*e)*retry_after=v>3600?3600u:(unsigned)v;}
 char cl[64],te[64];int has_len=header_value(hdr,"Content-Length",cl,sizeof(cl)),chunked=header_value(hdr,"Transfer-Encoding",te,sizeof(te)),ce=header_value(hdr,"Content-Encoding",value,sizeof(value));
 if(has_len<0||chunked<0||ce<0||(ce==1&&strcasecmp(value,"identity"))||(has_len&&chunked)||(chunked&&strcasecmp(te,"chunked"))){rc=STEAM_IO_PROTOCOL;goto done;}
 size_t limit=r->response_limit,used=0;body=memory_alloc(limit+1);if(!body){rc=STEAM_IO_LIMIT;goto done;}
 if(code==204||code==304){}
 else if(has_len){char *e=NULL;if(cl[0]<'0'||cl[0]>'9'){rc=STEAM_IO_PROTOCOL;goto done;}unsigned long long v=strtoull(cl,&e,10);if(!e||*e){rc=STEAM_IO_PROTOCOL;goto done;}if(v>limit){rc=STEAM_IO_LIMIT;goto done;}used=(size_t)v;if((rc=steam_tls_exact(s,body,used,dl)))goto done;}
 else if(chunked){for(;;){char raw[128],*e;if((rc=tls_line(s,raw,sizeof(raw),dl)))goto done;int x0=(unsigned char)raw[0];if(!((x0>='0'&&x0<='9')||(x0>='a'&&x0<='f')||(x0>='A'&&x0<='F'))||(raw[1]=='x'||raw[1]=='X')){rc=STEAM_IO_PROTOCOL;goto done;}
   errno=0;unsigned long long v=strtoull(raw,&e,16);if(e==raw||errno||(*e&&*e!=';')){rc=STEAM_IO_PROTOCOL;goto done;}if(v>limit-used){rc=STEAM_IO_LIMIT;goto done;}
   if(!v){unsigned t=0;do{if((rc=tls_line(s,raw,sizeof(raw),dl)))goto done;if(++t>32){rc=STEAM_IO_LIMIT;goto done;}}while(*raw);break;}
   if((rc=steam_tls_exact(s,body+used,(size_t)v,dl)))goto done;used+=(size_t)v;char crlf[2];if((rc=steam_tls_exact(s,crlf,2,dl)))goto done;if(memcmp(crlf,"\r\n",2)){rc=STEAM_IO_PROTOCOL;goto done;}}}
 else{for(;;){if(used==limit){unsigned char x;int got=steam_tls_read(s,&x,1,dl);if(got){rc=got<0?got:STEAM_IO_LIMIT;goto done;}break;}int got=steam_tls_read(s,body+used,limit-used,dl);if(got<0){rc=got;goto done;}if(!got)break;used+=(size_t)got;}}
 body[used]=0;*status=code;*length=used;*out=body;body=NULL;rc=0;
done:
 wipe_free(body,r->response_limit+1);steam_tls_destroy(s);return rc;
}
void epic_cloud_transport_https(EpicCloudTransport *t,atomic_int *cancelled){if(!t)return;t->send=https_send;t->ctx=cancelled;}

/* ---------------------------------------------------------------- requests with retries */
static int pause_ms(const EpicCloudIo *io,unsigned ms){uint64_t end=np_milliseconds()+ms;while(np_milliseconds()<end){if(is_cancelled(io))return -1;usleep(ms<20?1000:5000);}return is_cancelled(io)?-1:0;}
/* link: 1 = signed URL (no auth; 401/403 = bad signature). On 0 *body is managed (wipe_free with *size+1). */
static int request(const EpicCloudIo *io,const EpicCloudRequest *rq,int link,unsigned char **body,size_t *size,EpicCloudStatus *st){
 unsigned attempts=io->attempts?io->attempts:5,base=io->retry_base_ms?io->retry_base_ms:1000,cap=io->retry_cap_ms?io->retry_cap_ms:60000;
 *body=NULL;*size=0;
 for(unsigned a=1;;++a){
  if(is_cancelled(io))return EPIC_CLOUD_E_CANCELLED;
  unsigned char *b=NULL;size_t n=0;int status=0,err,retry=0;unsigned ra=0;
  int rc=io->transport.send(io->transport.ctx,rq,&b,&n,&status,&ra);
  if(st){st->attempts=a;st->http_status=rc?0:status;st->retry_after=ra;}
  if(rc){b=NULL;if(rc==STEAM_IO_CANCELLED)return EPIC_CLOUD_E_CANCELLED;if(rc==STEAM_IO_CERTIFICATE)return EPIC_CLOUD_E_CERTIFICATE;if(rc==STEAM_IO_LIMIT)return EPIC_CLOUD_E_TOO_LARGE;err=EPIC_CLOUD_E_TRANSPORT;retry=rc!=STEAM_IO_PROTOCOL;}
  else if(status>=200&&status<300){*body=b;*size=n;return 0;}
  else if(status==429){err=EPIC_CLOUD_E_THROTTLED;retry=1;}
  else if(status>=500){err=EPIC_CLOUD_E_SERVER;retry=1;}
  else if(status==401||status==403)err=link?EPIC_CLOUD_E_LINK_REFUSED:EPIC_CLOUD_E_AUTH;
  else if(status==404)err=link?EPIC_CLOUD_E_NOT_FOUND:EPIC_CLOUD_E_REFUSED;
  else err=EPIC_CLOUD_E_REFUSED;
  if(b)wipe_free(b,n+1);
  if(!retry||a>=attempts)return err;
  unsigned shift=a-1>16?16:a-1;uint64_t wait=(uint64_t)base<<shift;if(status==429&&ra)wait=(uint64_t)ra*1000u;if(wait>cap)wait=cap;
  if(pause_ms(io,(unsigned)wait))return EPIC_CLOUD_E_CANCELLED;
 }
}
static int auth_value(const EpicCloudIo *io,char **out,size_t *cap){*cap=strlen(io->access_token)+8;*out=memory_alloc(*cap);if(!*out)return EPIC_CLOUD_E_MEMORY;snprintf(*out,*cap,"bearer %s",io->access_token);return 0;}
static int savesync_path(const EpicCloudIo *io,char *out,size_t cap){int n=snprintf(out,cap,"/api/v1/access/egstore/savesync/%s/%s/",io->account_id,io->app_name);return n>0&&(size_t)n<cap?0:-1;}
static int api_call(const EpicCloudIo *io,int method,const unsigned char *body,size_t body_size,const char *field,EpicCloudListing **out,EpicCloudStatus *st){
 char path[256],*auth=NULL;size_t acap=0;*out=NULL;if(savesync_path(io,path,sizeof(path)))return EPIC_CLOUD_E_ARGUMENT;int rc=auth_value(io,&auth,&acap);if(rc)return rc;
 EpicCloudRequest rq={method,io->host?io->host:EPIC_CLOUD_HOST,path,auth,method==EPIC_CLOUD_GET?NULL:"application/json",body,body_size,EPIC_CLOUD_LIST_LIMIT};
 unsigned char *resp=NULL;size_t n=0;rc=request(io,&rq,0,&resp,&n,st);wipe_free(auth,acap);if(rc)return rc;
 rc=parse_files((const char *)resp,n,io->account_id,io->app_name,field,out);wipe_free(resp,n+1);return rc;
}
int epic_cloud_list(const EpicCloudIo *io,EpicCloudListing **out,EpicCloudStatus *st){
 if(st)memset(st,0,sizeof(*st));if(!out)return EPIC_CLOUD_E_ARGUMENT;*out=NULL;if(!io_ok(io)||(io->host&&!host_ok(io->host)))return EPIC_CLOUD_E_ARGUMENT;
 set_stage(st,EPIC_CLOUD_STAGE_LIST);int rc=api_call(io,EPIC_CLOUD_GET,NULL,0,"readLink",out,st);if(!rc)set_stage(st,EPIC_CLOUD_STAGE_NONE);return rc;
}
/* POST {"files":[names]} -> links (field "readLink"/"writeLink"). */
static int post_links(const EpicCloudIo *io,const char *const *names,size_t count,const char *field,EpicCloudListing **out,EpicCloudStatus *st){
 size_t cap=16;for(size_t i=0;i<count;++i)cap+=strlen(names[i])+3;char *body=memory_alloc(cap);if(!body)return EPIC_CLOUD_E_MEMORY;
 size_t n=(size_t)snprintf(body,cap,"{\"files\":[");for(size_t i=0;i<count;++i)n+=(size_t)snprintf(body+n,cap-n,"%s\"%s\"",i?",":"",names[i]);n+=(size_t)snprintf(body+n,cap-n,"]}");
 int rc=api_call(io,EPIC_CLOUD_POST,(const unsigned char *)body,n,field,out,st);memory_free(body);return rc;
}
static int link_get(const EpicCloudIo *io,const char *url,size_t limit,unsigned char **body,size_t *size,EpicCloudStatus *st){
 char host[256],*path=memory_alloc(EPIC_CLOUD_LINK_MAX);if(!path)return EPIC_CLOUD_E_MEMORY;int rc=EPIC_CLOUD_E_LINK;
 if(!epic_cloud_parse_link(url,host,sizeof(host),path,EPIC_CLOUD_LINK_MAX)){EpicCloudRequest rq={EPIC_CLOUD_GET,host,path,NULL,NULL,NULL,0,limit};rc=request(io,&rq,1,body,size,st);}
 wipe_free(path,EPIC_CLOUD_LINK_MAX);return rc;
}
static int link_put(const EpicCloudIo *io,const char *url,const unsigned char *data,size_t n,EpicCloudStatus *st){
 char host[256],*path=memory_alloc(EPIC_CLOUD_LINK_MAX);if(!path)return EPIC_CLOUD_E_MEMORY;int rc=EPIC_CLOUD_E_LINK;
 if(!epic_cloud_parse_link(url,host,sizeof(host),path,EPIC_CLOUD_LINK_MAX)){EpicCloudRequest rq={EPIC_CLOUD_PUT,host,path,NULL,"application/octet-stream",data,n,64u*1024u};unsigned char *b=NULL;size_t bn=0;rc=request(io,&rq,1,&b,&bn,st);if(!rc)wipe_free(b,bn+1);}
 wipe_free(path,EPIC_CLOUD_LINK_MAX);return rc;
}

/* ---------------------------------------------------------------- hashes and zlib */
static uint64_t epic_cloud_rolling(const unsigned char *p,size_t n){
 uint64_t t[256];for(unsigned i=0;i<256;++i){uint64_t v=i;for(int k=0;k<8;++k)v=(v&1)?(v>>1)^0xC96C5795D7870F42ull:v>>1;t[i]=v;}
 uint64_t h=0;for(size_t i=0;i<n;++i)h=((h<<1)|(h>>63))^t[p[i]];return h;
}
static uint32_t crc32_ieee(const unsigned char *p,size_t n){uint32_t c=0xffffffffu;for(size_t i=0;i<n;++i){c^=p[i];for(int k=0;k<8;++k)c=(c>>1)^(0xEDB88320u&(0u-(c&1)));}return ~c;}
static unsigned group_of(const uint32_t g[4]){unsigned char b[16];for(int i=0;i<4;++i)wr32(b+4*i,g[i]);return crc32_ieee(b,16)%100u;}
typedef struct {unsigned char *o;size_t n,cap;uint32_t bits;unsigned nb;int full;} Bits;
static void put_bits(Bits *b,uint32_t v,unsigned n){b->bits|=v<<b->nb;b->nb+=n;while(b->nb>=8){if(b->n>=b->cap){b->full=1;b->nb=0;b->bits=0;return;}b->o[b->n++]=(unsigned char)b->bits;b->bits>>=8;b->nb-=8;}}
static unsigned rev_bits(unsigned c,unsigned n){unsigned r=0;while(n--){r=(r<<1)|(c&1);c>>=1;}return r;}
static void put_sym(Bits *b,unsigned s){if(s<144)put_bits(b,rev_bits(0x30+s,8),8);else if(s<256)put_bits(b,rev_bits(0x190+s-144,9),9);else if(s<280)put_bits(b,rev_bits(s-256,7),7);else put_bits(b,rev_bits(0xC0+s-280,8),8);}
static void put_match(Bits *b,unsigned len){
 static const uint16_t base[29]={3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
 static const uint8_t extra[29]={0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
 unsigned i=28;while(base[i]>len)--i;if(len==258)i=28;else if(i==28)i=27;put_sym(b,257+i);if(extra[i])put_bits(b,len-base[i],extra[i]);put_bits(b,0,5);
}
size_t epic_cloud_zlib(const unsigned char *in,size_t n,unsigned char *out,size_t cap){
 if((!in&&n)||!out||cap<6)return 0;Bits b={out,0,cap,0,0,0};put_bits(&b,0x78,8);put_bits(&b,0x01,8);put_bits(&b,1,1);put_bits(&b,1,2);
 for(size_t i=0;i<n&&!b.full;){unsigned char c=in[i++];put_sym(&b,c);size_t r=0;while(i+r<n&&in[i+r]==c&&r<1u<<30)++r;
  while(r>=3&&!b.full){unsigned l=r>258?258:(unsigned)r;if(r>258&&r-258<3)l=(unsigned)(r-3);put_match(&b,l);i+=l;r-=l;}}
 put_sym(&b,256);if(b.nb)put_bits(&b,0,8-b.nb);if(b.full||b.n+4>cap)return 0;
 uint32_t s1=1,s2=0;for(size_t i=0;i<n;){size_t k=n-i>5552?5552:n-i;while(k--){s1+=in[i++];s2+=s1;}s1%=65521u;s2%=65521u;}uint32_t ad=(s2<<16)|s1;
 out[b.n++]=(unsigned char)(ad>>24);out[b.n++]=(unsigned char)(ad>>16);out[b.n++]=(unsigned char)(ad>>8);out[b.n++]=(unsigned char)ad;return b.n;
}
static int inflate_exact(const unsigned char *in,size_t n,unsigned char *out,size_t cap,size_t *got){
 tinfl_decompressor *d=memory_alloc(sizeof(*d));if(!d)return EPIC_CLOUD_E_MEMORY;tinfl_init(d);size_t inb=n,outb=cap;
 tinfl_status s=tinfl_decompress(d,in,&inb,out,out,&outb,TINFL_FLAG_PARSE_ZLIB_HEADER|TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);memory_free(d);
 if(s!=TINFL_STATUS_DONE||inb!=n)return EPIC_CLOUD_E_DAMAGED;*got=outb;return 0;
}

/* ---------------------------------------------------------------- manifest model */
typedef struct {uint32_t guid[4],secret[4];uint64_t hash;uint8_t sha[20],group;uint32_t window;uint64_t file_size;} MChunk;
typedef struct {char *name;uint8_t sha[20];uint64_t size;uint32_t first,count;} MFile;
typedef struct {uint32_t chunk,offset,size;} MPart;
typedef struct {unsigned version;MChunk *c;uint32_t nc;MFile *f;uint32_t nf;MPart *p;uint32_t np,pcap;} Manifest;
static void manifest_free(Manifest *m){if(m->f)for(uint32_t i=0;i<m->nf;++i)memory_free(m->f[i].name);memory_free(m->c);memory_free(m->f);memory_free(m->p);memset(m,0,sizeof(*m));}
static int add_part(Manifest *m,uint32_t chunk,uint32_t off,uint32_t size){
 if(m->np>=EPIC_CLOUD_MAX_PARTS)return EPIC_CLOUD_E_TOO_LARGE;
 if(m->np==m->pcap){uint32_t nc=m->pcap?m->pcap*2:64;MPart *p=memory_realloc(m->p,(size_t)nc*sizeof(MPart));if(!p)return EPIC_CLOUD_E_MEMORY;m->p=p;m->pcap=nc;}
 m->p[m->np++]=(MPart){chunk,off,size};return 0;
}
typedef struct {const unsigned char *p;size_t n,at;int bad;} Cur;
static const unsigned char *take(Cur *c,size_t k){if(c->bad||k>c->n-c->at){c->bad=1;return NULL;}const unsigned char *r=c->p+c->at;c->at+=k;return r;}
static uint8_t g8(Cur *c){const unsigned char *p=take(c,1);return p?p[0]:0;}
static uint32_t g32(Cur *c){const unsigned char *p=take(c,4);return p?rd32(p):0;}
static uint64_t g64(Cur *c){const unsigned char *p=take(c,8);return p?rd64(p):0;}
static void seek_section(Cur *c,size_t start,uint32_t size){if(c->bad)return;if((size_t)size>c->n-start||start+size<c->at)c->bad=1;else c->at=start+size;}
/* FString: 0 ok (*out managed UTF-8 when out), -1 damaged, -2 memory */
static int fstr(Cur *c,char **out){
 if(out)*out=NULL;uint32_t raw=g32(c);if(c->bad)return -1;int32_t len=(int32_t)raw;
 if(!len){if(out){if(!(*out=memory_alloc(1)))return -2;**out=0;}return 0;}
 if(len>0){const unsigned char *p=take(c,(size_t)len);if(!p||p[len-1])return -1;for(int32_t i=0;i<len-1;++i)if(!p[i]||p[i]>127)return -1;if(out){if(!(*out=memory_alloc((size_t)len)))return -2;memcpy(*out,p,(size_t)len);}return 0;}
 if(len==INT32_MIN)return -1;size_t units=(size_t)(-(int64_t)len);const unsigned char *p=take(c,units*2);if(!p||p[units*2-2]||p[units*2-1])return -1;
 char *s=out?memory_alloc(units*3+1):NULL;if(out&&!s)return -2;size_t w=0;
 for(size_t i=0;i+1<units;++i){uint32_t u=(uint32_t)p[2*i]|(uint32_t)p[2*i+1]<<8;
  if(!u)goto bad;if(u>=0xD800&&u<0xDC00){if(i+2>=units)goto bad;uint32_t v=(uint32_t)p[2*i+2]|(uint32_t)p[2*i+3]<<8;if(v<0xDC00||v>0xDFFF)goto bad;u=0x10000+((u-0xD800)<<10)+(v-0xDC00);++i;}else if(u>=0xDC00&&u<0xE000)goto bad;
  if(!s)continue;if(u<0x80)s[w++]=(char)u;else if(u<0x800){s[w++]=(char)(0xC0|u>>6);s[w++]=(char)(0x80|(u&63));}else if(u<0x10000){s[w++]=(char)(0xE0|u>>12);s[w++]=(char)(0x80|((u>>6)&63));s[w++]=(char)(0x80|(u&63));}
  else{s[w++]=(char)(0xF0|u>>18);s[w++]=(char)(0x80|((u>>12)&63));s[w++]=(char)(0x80|((u>>6)&63));s[w++]=(char)(0x80|(u&63));}}
 if(s){s[w]=0;*out=s;}return 0;
bad:memory_free(s);return -1;
}
typedef struct {uint32_t guid[4],index;} GuidIdx;
static int guid_cmp(const void *a,const void *b){return memcmp(((const GuidIdx *)a)->guid,((const GuidIdx *)b)->guid,16);}
static int name_ptr_cmp(const void *a,const void *b){return strcasecmp(*(char *const *)a,*(char *const *)b);}
static int manifest_parse(const unsigned char *d,size_t n,Manifest *m){
 memset(m,0,sizeof(*m));if(!d||n<41||rd32(d)!=MANIFEST_MAGIC)return EPIC_CLOUD_E_DAMAGED;
 uint32_t hs=rd32(d+4),usz=rd32(d+8),csz=rd32(d+12),ver=rd32(d+37);uint8_t stored=d[36];
 if(stored&2)return EPIC_CLOUD_E_UNSUPPORTED;if(stored&~3u)return EPIC_CLOUD_E_DAMAGED;if(hs<(ver>=22?73u:41u)||hs>n)return EPIC_CLOUD_E_DAMAGED;if(usz>EPIC_CLOUD_MANIFEST_LIMIT)return EPIC_CLOUD_E_TOO_LARGE;
 unsigned char *body=NULL,dig[20];const unsigned char *b=d+hs;int rc=EPIC_CLOUD_E_DAMAGED;GuidIdx *gi=NULL;char **names=NULL;
 if(stored&1){size_t got=0;if(csz!=n-hs)return EPIC_CLOUD_E_DAMAGED;body=memory_alloc(usz?usz:1);if(!body)return EPIC_CLOUD_E_MEMORY;if((rc=inflate_exact(d+hs,csz,body,usz,&got))||got!=usz){rc=rc==EPIC_CLOUD_E_MEMORY?rc:EPIC_CLOUD_E_DAMAGED;goto done;}b=body;rc=EPIC_CLOUD_E_DAMAGED;}
 else if(usz!=n-hs)return EPIC_CLOUD_E_DAMAGED;
 if(sha1(b,usz,dig)||memcmp(dig,d+16,20))goto done;
 Cur c={b,usz,0,0};
 /* ManifestMeta */
 size_t start=c.at;uint32_t size=g32(&c);g8(&c);uint32_t feature=g32(&c);g8(&c);g32(&c);
 for(int i=0;i<4;++i)if(fstr(&c,NULL))goto done;uint32_t pre=g32(&c);if(pre>1024)goto done;for(uint32_t i=0;i<pre;++i)if(fstr(&c,NULL))goto done;for(int i=0;i<3;++i)if(fstr(&c,NULL))goto done;
 seek_section(&c,start,size);if(c.bad)goto done;m->version=feature;
 /* ChunkDataList */
 start=c.at;size=g32(&c);g8(&c);uint32_t nc=g32(&c);if(c.bad)goto done;if(nc>EPIC_CLOUD_MAX_CHUNKS){rc=EPIC_CLOUD_E_TOO_LARGE;goto done;}
 m->c=memory_calloc(nc?nc:1,sizeof(MChunk));gi=memory_calloc(nc?nc:1,sizeof(GuidIdx));if(!m->c||!gi){rc=EPIC_CLOUD_E_MEMORY;goto done;}m->nc=nc;
 for(uint32_t i=0;i<nc;++i)for(int k=0;k<4;++k)m->c[i].guid[k]=g32(&c);
 for(uint32_t i=0;i<nc;++i)m->c[i].hash=g64(&c);
 for(uint32_t i=0;i<nc;++i){const unsigned char *p=take(&c,20);if(p)memcpy(m->c[i].sha,p,20);}
 for(uint32_t i=0;i<nc;++i)m->c[i].group=g8(&c);
 for(uint32_t i=0;i<nc;++i)m->c[i].window=g32(&c);
 for(uint32_t i=0;i<nc;++i)m->c[i].file_size=g64(&c);
 if(feature>=22){for(uint32_t i=0;i<nc;++i)for(int k=0;k<4;++k)m->c[i].secret[k]=g32(&c);for(uint32_t i=0;i<nc;++i)g32(&c);for(uint32_t i=0;i<nc;++i)take(&c,16);}
 seek_section(&c,start,size);if(c.bad)goto done;
 for(uint32_t i=0;i<nc;++i){if(!m->c[i].window||m->c[i].window>EPIC_CLOUD_CHUNK){rc=EPIC_CLOUD_E_UNSUPPORTED;goto done;}memcpy(gi[i].guid,m->c[i].guid,16);gi[i].index=i;}
 qsort(gi,nc,sizeof(GuidIdx),guid_cmp);for(uint32_t i=1;i<nc;++i)if(!guid_cmp(&gi[i-1],&gi[i]))goto done;
 /* FileManifestList */
 start=c.at;size=g32(&c);g8(&c);uint32_t nf=g32(&c);if(c.bad)goto done;if(nf>EPIC_CLOUD_MAX_FILES){rc=EPIC_CLOUD_E_TOO_LARGE;goto done;}
 m->f=memory_calloc(nf?nf:1,sizeof(MFile));if(!m->f){rc=EPIC_CLOUD_E_MEMORY;goto done;}m->nf=nf;
 for(uint32_t i=0;i<nf;++i){int r=fstr(&c,&m->f[i].name);if(r){rc=r==-2?EPIC_CLOUD_E_MEMORY:EPIC_CLOUD_E_DAMAGED;goto done;}if(!safe_rel(m->f[i].name)){rc=EPIC_CLOUD_E_PATH;goto done;}}
 for(uint32_t i=0;i<nf;++i){char *link=NULL;int r=fstr(&c,&link);int has=link&&*link;memory_free(link);if(r){rc=r==-2?EPIC_CLOUD_E_MEMORY:EPIC_CLOUD_E_DAMAGED;goto done;}if(has){rc=EPIC_CLOUD_E_UNSUPPORTED;goto done;}}
 for(uint32_t i=0;i<nf;++i){const unsigned char *p=take(&c,20);if(p)memcpy(m->f[i].sha,p,20);}
 for(uint32_t i=0;i<nf;++i)g8(&c);
 for(uint32_t i=0;i<nf;++i){uint32_t t=g32(&c);if(t>1024)goto done;for(uint32_t k=0;k<t;++k)if(fstr(&c,NULL))goto done;}
 uint64_t total=0;
 for(uint32_t i=0;i<nf;++i){uint32_t k=g32(&c);if(c.bad)goto done;m->f[i].first=m->np;m->f[i].count=k;
  for(uint32_t j=0;j<k;++j){size_t ps=c.at;uint32_t psz=g32(&c);GuidIdx key;for(int q=0;q<4;++q)key.guid[q]=g32(&c);uint32_t off=g32(&c),sz=g32(&c);if(c.bad||psz<28)goto done;seek_section(&c,ps,psz);if(c.bad)goto done;
   GuidIdx *hit=bsearch(&key,gi,nc,sizeof(GuidIdx),guid_cmp);if(!hit||(uint64_t)off+sz>m->c[hit->index].window)goto done;
   if((rc=add_part(m,hit->index,off,sz)))goto done;rc=EPIC_CLOUD_E_DAMAGED;m->f[i].size+=sz;total+=sz;if(total>EPIC_CLOUD_MAX_BYTES){rc=EPIC_CLOUD_E_TOO_LARGE;goto done;}}}
 seek_section(&c,start,size);if(c.bad)goto done;
 names=memory_alloc((nf?nf:1)*sizeof(char *));if(!names){rc=EPIC_CLOUD_E_MEMORY;goto done;}for(uint32_t i=0;i<nf;++i)names[i]=m->f[i].name;
 /* names are unique ignoring ASCII case (the game sees them through Wine) and no name is a directory of another
  * ("a" + "a/b"): either would make the commit fail half way or overwrite one file with another */
 qsort(names,nf,sizeof(char *),name_ptr_cmp);for(uint32_t i=1;i<nf;++i)if(!strcasecmp(names[i-1],names[i]))goto done;
 for(uint32_t i=0;i<nf;++i){char pre[EPIC_CLOUD_PATH_MAX];size_t len=strlen(names[i]);if(len>=sizeof(pre))goto done;memcpy(pre,names[i],len+1);
  for(char *s=strchr(pre,'/');s;s=strchr(s+1,'/')){*s=0;const char *key=pre;int hit=bsearch(&key,names,nf,sizeof(char *),name_ptr_cmp)!=NULL;*s='/';if(hit)goto done;}}
 rc=0;
done:
 memory_free(names);memory_free(gi);wipe_free(body,usz?usz:1);if(rc)manifest_free(m);return rc;
}
static const char *chunk_dir(unsigned v){return v>=22?"ChunksV5":v>=15?"ChunksV4":v>=6?"ChunksV3":v>=3?"ChunksV2":"Chunks";}
static size_t b64url(const unsigned char *p,size_t n,char *out){static const char a[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";size_t w=0;
 for(size_t i=0;i<n;i+=3){uint32_t v=(uint32_t)p[i]<<16|(i+1<n?(uint32_t)p[i+1]<<8:0)|(i+2<n?p[i+2]:0);out[w++]=a[v>>18];out[w++]=a[(v>>12)&63];if(i+1<n)out[w++]=a[(v>>6)&63];if(i+2<n)out[w++]=a[v&63];}out[w]=0;return w;}
static int chunk_rel(unsigned v,const MChunk *c,char *out,size_t cap){
 int n;if(v<22)n=snprintf(out,cap,"%s/%02u/%016llX_%08X%08X%08X%08X.chunk",chunk_dir(v),(unsigned)c->group,(unsigned long long)c->hash,c->guid[0],c->guid[1],c->guid[2],c->guid[3]);
 else{unsigned char b[16];char sec[32],h[16],g[32];int plain=!(c->secret[0]|c->secret[1]|c->secret[2]|c->secret[3]);for(int i=0;i<4;++i)wr32(b+4*i,c->secret[i]);b64url(b,16,sec);wr64(b,c->hash);b64url(b,8,h);for(int i=0;i<4;++i)wr32(b+4*i,c->guid[i]);b64url(b,16,g);
  n=snprintf(out,cap,"%s/%s/%02u/%s_%s.chunk",chunk_dir(v),plain?"plain":sec,(unsigned)c->group,h,g);}
 return n>0&&(size_t)n<cap?0:-1;
}
/* Chunk file -> window (c->window bytes). */
static int chunk_decode(const unsigned char *d,size_t n,const MChunk *c,unsigned char *win){
 if(n<41||rd32(d)!=CHUNK_MAGIC)return EPIC_CLOUD_E_DAMAGED;uint32_t hv=rd32(d+4),hs=rd32(d+8),cs=rd32(d+12);static const uint32_t sizes[5]={0,41,62,66,98};
 if(!hv||hv>4||hs!=sizes[hv]||n<hs)return EPIC_CLOUD_E_DAMAGED;uint32_t g[4];for(int i=0;i<4;++i)g[i]=rd32(d+16+4*i);uint64_t hash=rd64(d+32);uint8_t stored=d[40];
 const unsigned char *sha=hv>=2?d+41:NULL;uint8_t ht=hv>=2?d[61]:1;uint32_t us=hv>=3?rd32(d+62):EPIC_CLOUD_CHUNK;
 if(stored&2)return EPIC_CLOUD_E_UNSUPPORTED;if(stored&~3u||!(ht&3)||ht&~3u)return EPIC_CLOUD_E_DAMAGED;
 if(cs!=n-hs||us!=c->window||memcmp(g,c->guid,16))return EPIC_CLOUD_E_DAMAGED;
 if(stored&1){size_t got=0;int rc=inflate_exact(d+hs,cs,win,us,&got);if(rc)return rc;if(got!=us)return EPIC_CLOUD_E_DAMAGED;}
 else{if(cs!=us)return EPIC_CLOUD_E_DAMAGED;memcpy(win,d+hs,us);}
 /* the window must match its own header AND be bound to the manifest entry: by the manifest SHA-1 when the
  * manifest has one, otherwise by the manifest rolling hash (a self-consistent foreign chunk is refused) */
 int bound=0;
 if(sha&&(ht&2)){unsigned char dig[20];static const unsigned char zero[20];if(sha1(win,us,dig)||memcmp(dig,sha,20))goto bad;if(memcmp(c->sha,zero,20)){if(memcmp(dig,c->sha,20))goto bad;bound=1;}}
 if(!bound||(ht&1)){uint64_t r=epic_cloud_rolling(win,us);if(r!=c->hash||((ht&1)&&r!=hash))goto bad;}
 return 0;
bad:wipe(win,us);return EPIC_CLOUD_E_DAMAGED;
}

/* ---------------------------------------------------------------- local files */
static int join(char *out,size_t cap,const char *a,const char *b){int n=snprintf(out,cap,"%s/%s",a,b);return n>0&&(size_t)n<cap?0:-1;}
static int mkdir_p(const char *path,mode_t mode){
 char tmp[EPIC_CLOUD_PATH_MAX*2];size_t n=strlen(path);if(!n||n>=sizeof(tmp))return -1;memcpy(tmp,path,n+1);
 for(char *p=tmp+1;;++p){if(*p=='/'||!*p){char c=*p;*p=0;struct stat s;if(stat(tmp,&s)){if(mkdir(tmp,mode)&&errno!=EEXIST)return -1;}else if(!S_ISDIR(s.st_mode))return -1;*p=c;if(!c)break;}}
 return 0;
}
static int parent_dirs(const char *file){char tmp[EPIC_CLOUD_PATH_MAX*2];size_t n=strlen(file);if(n>=sizeof(tmp))return -1;memcpy(tmp,file,n+1);char *s=strrchr(tmp,'/');if(!s||s==tmp)return 0;*s=0;return mkdir_p(tmp,0755);}
static int write_all(int fd,const unsigned char *p,size_t n){while(n){ssize_t w=write(fd,p,n);if(w<0&&errno==EINTR)continue;if(w<=0)return -1;p+=w;n-=(size_t)w;}return 0;}
static ssize_t read_full(int fd,unsigned char *p,size_t n){size_t got=0;while(got<n){ssize_t r=read(fd,p+got,n-got);if(r<0&&errno==EINTR)continue;if(r<0)return -1;if(!r)break;got+=(size_t)r;}return (ssize_t)got;}
static int copy_file(const char *src,const char *dst){
 int in=open(src,O_RDONLY),out=-1,rc=-1;unsigned char *buf=memory_alloc(IO_BLOCK);if(in<0||!buf)goto done;if(parent_dirs(dst))goto done;out=open(dst,O_WRONLY|O_CREAT|O_TRUNC,0644);if(out<0)goto done;
 for(;;){ssize_t r=read_full(in,buf,IO_BLOCK);if(r<0)goto done;if(!r)break;if(write_all(out,buf,(size_t)r))goto done;}rc=0;
done:if(in>=0)close(in);if(out>=0&&close(out))rc=-1;if(buf)wipe_free(buf,IO_BLOCK);return rc;
}

/* filters */
static int lower(int c){return c>='A'&&c<='Z'?c+32:c;}
static int glob_ci(const char *p,size_t pn,const char *s){
 size_t i=0,j=0,star=(size_t)-1,mark=0;size_t sn=strlen(s);
 while(j<sn){if(i<pn&&p[i]!='*'&&(p[i]=='?'||lower((unsigned char)p[i])==lower((unsigned char)s[j]))){++i;++j;}
  else if(i<pn&&p[i]=='*'){star=i++;mark=j;}else if(star!=(size_t)-1){i=star+1;j=++mark;}else return 0;}
 while(i<pn&&p[i]=='*')++i;return i==pn;
}
static int ci_eq(const char *a,const char *b,size_t n){for(size_t i=0;i<n;++i)if(lower((unsigned char)a[i])!=lower((unsigned char)b[i]))return 0;return 1;}
/* -1 no patterns, 0 no match, 1 match */
static int list_match(const char *list,const char *name){
 if(!list)return -1;int any=0;size_t nl=strlen(name);
 for(const char *p=list;*p;){size_t k=strcspn(p,",");const char *a=p,*b=p+k;while(a<b&&*a==' ')++a;while(b>a&&b[-1]==' ')--b;size_t pn=(size_t)(b-a);
  if(pn){any=1;if((a[pn-1]=='/'&&nl>=pn&&ci_eq(name,a,pn))||(nl>=pn&&ci_eq(name+nl-pn,a,pn))||glob_ci(a,pn,name))return 1;}p+=k;if(*p)++p;}
 return any?0:-1;
}
int epic_cloud_filter_match(const EpicCloudFilter *f,const char *name){if(!name)return 0;if(!f)return 1;if(list_match(f->include,name)==0)return 0;if(list_match(f->exclude,name)==1)return 0;return 1;}

/* scan */
typedef struct {char *rel;uint64_t size;int64_t mtime;uint8_t sha[20];} LFile;
typedef struct {LFile *f;size_t n,cap;uint64_t bytes;int64_t latest;} Scan;
static void scan_free(Scan *s){for(size_t i=0;i<s->n;++i)memory_free(s->f[i].rel);memory_free(s->f);memset(s,0,sizeof(*s));}
static int scan_dir(Scan *s,const char *root,const char *rel,unsigned depth,const EpicCloudFilter *filter){
 if(depth>EPIC_CLOUD_DEPTH_MAX)return EPIC_CLOUD_E_TOO_LARGE;char *dir=memory_alloc(EPIC_CLOUD_PATH_MAX*2);if(!dir)return EPIC_CLOUD_E_MEMORY;
 int rc=0;AppDir *d=NULL;if(*rel?join(dir,EPIC_CLOUD_PATH_MAX*2,root,rel):(size_t)snprintf(dir,EPIC_CLOUD_PATH_MAX*2,"%s",root)>=EPIC_CLOUD_PATH_MAX*2){rc=EPIC_CLOUD_E_TOO_LARGE;goto done;}
 d=app_dir_open(dir);if(!d){rc=(!depth&&errno==ENOENT)?0:EPIC_CLOUD_E_LOCAL_IO;goto done;}
 for(const char *name;;){
  if(!(name=app_dir_next(d,NULL))){if(errno)rc=EPIC_CLOUD_E_LOCAL_IO;break;}
  if(!strcmp(name,".")||!strcmp(name,".."))continue;char sub[EPIC_CLOUD_PATH_MAX],full[EPIC_CLOUD_PATH_MAX*2];
  int n=*rel?snprintf(sub,sizeof(sub),"%s/%s",rel,name):snprintf(sub,sizeof(sub),"%s",name);if(n<=0||(size_t)n>=sizeof(sub)||join(full,sizeof(full),root,sub)){rc=EPIC_CLOUD_E_TOO_LARGE;goto done;}
  struct stat st;if(lstat(full,&st)){rc=EPIC_CLOUD_E_LOCAL_IO;goto done;}
  if(S_ISDIR(st.st_mode)){if((rc=scan_dir(s,root,sub,depth+1,filter)))goto done;continue;}
  if(!S_ISREG(st.st_mode)||!safe_rel(sub)||!epic_cloud_filter_match(filter,sub))continue;
  if(s->n>=EPIC_CLOUD_MAX_FILES||(uint64_t)st.st_size>EPIC_CLOUD_MAX_BYTES-s->bytes){rc=EPIC_CLOUD_E_TOO_LARGE;goto done;}
  if(s->n==s->cap){size_t nc=s->cap?s->cap*2:64;LFile *f=memory_realloc(s->f,nc*sizeof(LFile));if(!f){rc=EPIC_CLOUD_E_MEMORY;goto done;}s->f=f;s->cap=nc;}
  LFile *f=&s->f[s->n];memset(f,0,sizeof(*f));if(!(f->rel=dup_str(sub))){rc=EPIC_CLOUD_E_MEMORY;goto done;}++s->n;
  f->size=(uint64_t)st.st_size;f->mtime=(int64_t)st.st_mtime;s->bytes+=f->size;if(f->mtime>s->latest)s->latest=f->mtime;
 }
done:if(d)app_dir_close(d);memory_free(dir);return rc;
}
static int casefold_cmp(const void *a,const void *b){const LFile *x=a,*y=b;int c=strcasecmp(x->rel,y->rel);return c?c:strcmp(x->rel,y->rel);}
static int scan(const char *root,const EpicCloudFilter *filter,Scan *s){memset(s,0,sizeof(*s));if(!root||!*root)return EPIC_CLOUD_E_ARGUMENT;int rc=scan_dir(s,root,"",0,filter);if(rc){scan_free(s);return rc;}qsort(s->f,s->n,sizeof(LFile),casefold_cmp);return 0;}
/* 1 when the set cannot exist on Windows (the case-sensitive disk holds two names equal ignoring case, or a file whose
 * name is a folder of another ignoring case): download (manifest_parse) refuses such a manifest, so it is never sent. */
static int rel_casecmp(const void *a,const void *b){return strcasecmp(((const LFile *)a)->rel,((const LFile *)b)->rel);}
static int scan_clash(const Scan *s){
 for(size_t i=1;i<s->n;++i)if(!strcasecmp(s->f[i-1].rel,s->f[i].rel))return 1;
 for(size_t i=0;i<s->n;++i){char pre[EPIC_CLOUD_PATH_MAX];size_t len=strlen(s->f[i].rel);if(len>=sizeof(pre))return 1;memcpy(pre,s->f[i].rel,len+1);
  for(char *c=strchr(pre,'/');c;c=strchr(c+1,'/')){*c=0;LFile key={pre,0,0,{0}};int hit=bsearch(&key,s->f,s->n,sizeof(LFile),rel_casecmp)!=NULL;*c='/';if(hit)return 1;}}
 return 0;
}
static int hash_file(const char *root,LFile *f,unsigned char *buf){
 char full[EPIC_CLOUD_PATH_MAX*2];if(join(full,sizeof(full),root,f->rel))return EPIC_CLOUD_E_TOO_LARGE;int fd=open(full,O_RDONLY);if(fd<0)return EPIC_CLOUD_E_LOCAL_IO;
 mbedtls_sha1_context c;mbedtls_sha1_init(&c);mbedtls_sha1_starts(&c);uint64_t total=0;int rc=0;
 for(;;){ssize_t r=read_full(fd,buf,IO_BLOCK);if(r<0){rc=EPIC_CLOUD_E_LOCAL_IO;break;}if(!r)break;mbedtls_sha1_update(&c,buf,(size_t)r);total+=(uint64_t)r;}
 close(fd);mbedtls_sha1_finish(&c,f->sha);mbedtls_sha1_free(&c);if(!rc&&total!=f->size)rc=EPIC_CLOUD_E_LOCAL_CHANGED;return rc;
}
typedef struct {const char *name;uint64_t size;const uint8_t *sha;} DItem;
static int ditem_cmp(const void *a,const void *b){return strcmp(((const DItem *)a)->name,((const DItem *)b)->name);}
static void set_digest(DItem *it,size_t n,unsigned char out[20]){
 qsort(it,n,sizeof(DItem),ditem_cmp);mbedtls_sha1_context c;mbedtls_sha1_init(&c);mbedtls_sha1_starts(&c);
 for(size_t i=0;i<n;++i){unsigned char sz[8];wr64(sz,it[i].size);mbedtls_sha1_update(&c,(const unsigned char *)it[i].name,strlen(it[i].name)+1);mbedtls_sha1_update(&c,sz,8);mbedtls_sha1_update(&c,it[i].sha,20);}
 mbedtls_sha1_finish(&c,out);mbedtls_sha1_free(&c);
}
static int scan_digest(const Scan *s,unsigned char out[20]){DItem *it=memory_alloc((s->n?s->n:1)*sizeof(DItem));if(!it)return EPIC_CLOUD_E_MEMORY;for(size_t i=0;i<s->n;++i)it[i]=(DItem){s->f[i].rel,s->f[i].size,s->f[i].sha};set_digest(it,s->n,out);memory_free(it);return 0;}
int epic_cloud_local_state(const char *dir,const EpicCloudFilter *filter,EpicCloudLocalState *out){
 if(!out)return EPIC_CLOUD_E_ARGUMENT;memset(out,0,sizeof(*out));Scan s;int rc=scan(dir,filter,&s);if(rc)return rc;unsigned char *buf=memory_alloc(IO_BLOCK);if(!buf){scan_free(&s);return EPIC_CLOUD_E_MEMORY;}
 for(size_t i=0;i<s.n&&!rc;++i)rc=hash_file(dir,&s.f[i],buf);if(!rc)rc=scan_digest(&s,out->digest);
 if(!rc){out->files=(uint32_t)s.n;out->bytes=s.bytes;out->latest_mtime=s.latest;}else memset(out,0,sizeof(*out));
 wipe_free(buf,IO_BLOCK);scan_free(&s);return rc;
}

/* ---------------------------------------------------------------- download */
typedef struct {const EpicCloudIo *io;EpicCloudStatus *st;const Manifest *m;const char **links;unsigned char *win;uint32_t cur;uint32_t fetches,limit;uint64_t done,total;} Fetch;
static int fetch_chunk(Fetch *f,uint32_t idx){
 if(f->cur==idx)return 0;if(++f->fetches>f->limit)return EPIC_CLOUD_E_TOO_LARGE;f->cur=UINT32_MAX;
 unsigned char *b=NULL;size_t n=0;int rc=link_get(f->io,f->links[idx],EPIC_CLOUD_CHUNK_FILE_MAX,&b,&n,f->st);if(rc)return rc;
 rc=chunk_decode(b,n,&f->m->c[idx],f->win);wipe_free(b,n+1);if(rc)return rc;f->cur=idx;f->done+=n;if(f->io->progress)f->io->progress(f->io->progress_ctx,f->done,f->total);return 0;
}
/* 0 when dst can receive a file: dst is absent or not a directory, and every existing component after the save
 * folder (offset root) is a directory. */
static int dest_ok(const char *dst,size_t root){
 char tmp[EPIC_CLOUD_PATH_MAX*2];size_t n=strlen(dst);if(n>=sizeof(tmp)||root>=n)return -1;memcpy(tmp,dst,n+1);struct stat sb;
 for(char *s=strchr(tmp+root+1,'/');s;s=strchr(s+1,'/')){*s=0;int r=stat(tmp,&sb);*s='/';if(r){if(errno==ENOENT)return 0;return -1;}if(!S_ISDIR(sb.st_mode))return -1;}
 if(!lstat(tmp,&sb)&&S_ISDIR(sb.st_mode))return -1;return 0;
}
/* Windows ignores case: a Cloud name takes the spelling of what is already in save (a folder, or the file itself;
 * the exact spelling when it exists, else the first in byte order), and a folder that is not on disk yet the spelling
 * an earlier file of this download gave it (one folder, not two that the game sees as one; same rule as fold_dirs
 * in steam_cloud.c). out gets the name in place (same length: ASCII case only). 0 ok, -1 too long. */
static int fold_name(const char *save,const char *name,char *const *done,uint32_t ndone,char *out){
 size_t len=strlen(name);if(len>=EPIC_CLOUD_PATH_MAX)return -1;memcpy(out,name,len+1);int live=1;char dir[EPIC_CLOUD_PATH_MAX*2],best[256];struct stat sb;
 for(size_t at=0;at<len;){size_t k=strcspn(out+at,"/");char *comp=out+at;int found=0;
  if(live){int n=at?snprintf(dir,sizeof(dir),"%s/%.*s",save,(int)(at-1),out):snprintf(dir,sizeof(dir),"%s",save);if(n<=0||(size_t)n+k+2>=sizeof(dir))return -1;
   dir[n]='/';memcpy(dir+n+1,comp,k);dir[n+1+k]=0;if(!lstat(dir,&sb))found=2;
   else{dir[n]=0;AppDir *d=k<sizeof(best)?app_dir_open(dir):NULL;
    if(d){for(const char *e;(e=app_dir_next(d,NULL));)if(strlen(e)==k&&!strncasecmp(e,comp,k)&&(!found||memcmp(e,best,k)<0)){memcpy(best,e,k);found=1;}app_dir_close(d);}
    if(found)memcpy(comp,best,k);}
   if(!found)live=0;}
  if(!found&&at+k<len)for(uint32_t j=0;j<ndone;++j)if(strlen(done[j])>at+k&&done[j][at+k]=='/'&&!strncasecmp(done[j],out,at+k)){memcpy(out,done[j],at+k);break;}
  at+=k;if(at<len)++at;}
 return 0;
}
static void stage_name(char *out,size_t cap,const char *work,uint32_t i){snprintf(out,cap,"%s/epic-cloud-%u.part",work,i);}
int epic_cloud_download(const EpicCloudIo *io,const EpicCloudListing *l,size_t index,const char *save_dir,const char *work_dir,const char *backup_dir,EpicCloudTransfer *out,EpicCloudStatus *st){
 if(st)memset(st,0,sizeof(*st));if(out)memset(out,0,sizeof(*out));
 if(!io_ok(io)||(io->host&&!host_ok(io->host))||!l||!save_dir||!*save_dir||!work_dir||!*work_dir||(backup_dir&&!*backup_dir))return EPIC_CLOUD_E_ARGUMENT;
 if(index>=l->nman)return EPIC_CLOUD_E_NOT_FOUND;const Entry *me=&l->e[l->man[index]];
 Manifest m;memset(&m,0,sizeof(m));EpicCloudListing *extra=NULL;const char **links=NULL,**want=NULL;char **rels=NULL,**names=NULL;unsigned char *b=NULL,*win=NULL;size_t bn=0,missing=0;uint32_t staged=0,backed=0;DItem *items=NULL;int rc;
 Fetch f;memset(&f,0,sizeof(f));
 set_stage(st,EPIC_CLOUD_STAGE_MANIFEST);
 if((rc=link_get(io,me->link,EPIC_CLOUD_MANIFEST_LIMIT,&b,&bn,st)))goto done;
 rc=manifest_parse(b,bn,&m);wipe_free(b,bn+1);b=NULL;if(rc)goto done;
 /* chunk links: listing first, the rest by POST */
 set_stage(st,EPIC_CLOUD_STAGE_LINKS);
 links=memory_calloc(m.nc?m.nc:1,sizeof(char *));want=memory_calloc(m.nc?m.nc:1,sizeof(char *));rels=memory_calloc(m.nc?m.nc:1,sizeof(char *));if(!links||!want||!rels){rc=EPIC_CLOUD_E_MEMORY;goto done;}
 for(uint32_t i=0;i<m.nc;++i){char rel[256];if(chunk_rel(m.version,&m.c[i],rel,sizeof(rel))||rel_kind(rel)!=2){rc=EPIC_CLOUD_E_DAMAGED;goto done;}if(!(rels[i]=dup_str(rel))){rc=EPIC_CLOUD_E_MEMORY;goto done;}links[i]=epic_cloud_link(l,rel);if(!links[i])want[missing++]=rels[i];}
 if(missing){if((rc=post_links(io,want,missing,"readLink",&extra,st))){if(rc==EPIC_CLOUD_E_RESPONSE)rc=EPIC_CLOUD_E_INCOMPLETE;goto done;}
  for(uint32_t i=0;i<m.nc;++i)if(!links[i]&&!(links[i]=epic_cloud_link(extra,rels[i]))){rc=EPIC_CLOUD_E_INCOMPLETE;goto done;}}
 /* stage every file */
 set_stage(st,EPIC_CLOUD_STAGE_CHUNK);
 if(mkdir_p(work_dir,0700)){rc=EPIC_CLOUD_E_LOCAL_IO;goto done;}
 win=memory_alloc(EPIC_CLOUD_CHUNK);if(!win){rc=EPIC_CLOUD_E_MEMORY;goto done;}
 f=(Fetch){io,st,&m,links,win,UINT32_MAX,0,m.nc*4u+16u,0,0};for(uint32_t i=0;i<m.nc;++i)f.total+=m.c[i].file_size;
 for(uint32_t i=0;i<m.nf;++i){
  char path[EPIC_CLOUD_PATH_MAX*2];stage_name(path,sizeof(path),work_dir,i);unlink(path);int fd=open(path,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);if(fd<0){rc=EPIC_CLOUD_E_LOCAL_IO;goto done;}staged=i+1;
  mbedtls_sha1_context c;mbedtls_sha1_init(&c);mbedtls_sha1_starts(&c);
  for(uint32_t k=0;k<m.f[i].count&&!rc;++k){const MPart *p=&m.p[m.f[i].first+k];if(is_cancelled(io)){rc=EPIC_CLOUD_E_CANCELLED;break;}if((rc=fetch_chunk(&f,p->chunk)))break;
   mbedtls_sha1_update(&c,win+p->offset,p->size);if(write_all(fd,win+p->offset,p->size))rc=EPIC_CLOUD_E_LOCAL_IO;}
  unsigned char dig[20];mbedtls_sha1_finish(&c,dig);mbedtls_sha1_free(&c);if(close(fd)&&!rc)rc=EPIC_CLOUD_E_LOCAL_IO;if(rc)goto done;
  if(memcmp(dig,m.f[i].sha,20)){rc=EPIC_CLOUD_E_DAMAGED;goto done;}
 }
 /* commit */
 set_stage(st,EPIC_CLOUD_STAGE_COMMIT);
 if(mkdir_p(save_dir,0755)){rc=EPIC_CLOUD_E_LOCAL_IO;goto done;}
 /* 0: names as on disk (fold_name), 1: every destination is usable (no directory in the way of a file, no file in
  * the way of a directory), 2: backups of every file that will be replaced, 3: moves. Failures in 0-2 leave the saves untouched. */
 names=memory_calloc(m.nf?m.nf:1,sizeof(char *));if(!names){rc=EPIC_CLOUD_E_MEMORY;goto done;}
 for(uint32_t i=0;i<m.nf;++i){char fold[EPIC_CLOUD_PATH_MAX];if(fold_name(save_dir,m.f[i].name,names,i,fold)){rc=EPIC_CLOUD_E_TOO_LARGE;goto done;}if(!(names[i]=dup_str(fold))){rc=EPIC_CLOUD_E_MEMORY;goto done;}}
 for(uint32_t i=0;i<m.nf;++i){char dst[EPIC_CLOUD_PATH_MAX*2];if(join(dst,sizeof(dst),save_dir,names[i])){rc=EPIC_CLOUD_E_TOO_LARGE;goto done;}if(dest_ok(dst,strlen(save_dir))){rc=EPIC_CLOUD_E_LOCAL_IO;goto done;}}
 for(uint32_t i=0;i<m.nf&&backup_dir;++i){
  char dst[EPIC_CLOUD_PATH_MAX*2],bk[EPIC_CLOUD_PATH_MAX*2];struct stat sb;if(join(dst,sizeof(dst),save_dir,names[i])||join(bk,sizeof(bk),backup_dir,names[i])){rc=EPIC_CLOUD_E_TOO_LARGE;goto done;}
  if(!lstat(dst,&sb)&&S_ISREG(sb.st_mode)){if(copy_file(dst,bk)){rc=EPIC_CLOUD_E_LOCAL_IO;goto done;}++backed;}}
 for(uint32_t i=0;i<m.nf;++i){
  char src[EPIC_CLOUD_PATH_MAX*2],dst[EPIC_CLOUD_PATH_MAX*2];stage_name(src,sizeof(src),work_dir,i);if(join(dst,sizeof(dst),save_dir,names[i])){rc=EPIC_CLOUD_E_TOO_LARGE;goto done;}
  if(parent_dirs(dst)){rc=EPIC_CLOUD_E_LOCAL_IO;goto done;}
  if(rename(src,dst)){if(errno!=EXDEV||copy_file(src,dst)){rc=EPIC_CLOUD_E_LOCAL_IO;goto done;}unlink(src);}
  struct timeval tv[2]={{(time_t)me->build,0},{(time_t)me->build,0}};utimes(dst,tv);
 }
 staged=0;
 items=memory_alloc((m.nf?m.nf:1)*sizeof(DItem));if(!items){rc=EPIC_CLOUD_E_MEMORY;goto done;}
 /* the digest names the files as on disk: the next local scan gives the same set */
 uint64_t bytes=0;for(uint32_t i=0;i<m.nf;++i){items[i]=(DItem){names[i],m.f[i].size,m.f[i].sha};bytes+=m.f[i].size;}
 if(out){set_digest(items,m.nf,out->digest);out->files=m.nf;out->chunks=m.nc;out->fetches=f.fetches;out->bytes=bytes;out->backed_up=backed;snprintf(out->manifest,sizeof(out->manifest),"%s",me->rel+10);out->build_time=me->build;}
 set_stage(st,EPIC_CLOUD_STAGE_NONE);rc=0;
done:
 for(uint32_t i=0;i<staged;++i){char path[EPIC_CLOUD_PATH_MAX*2];stage_name(path,sizeof(path),work_dir,i);unlink(path);}
 if(rels){for(uint32_t i=0;i<m.nc;++i)memory_free(rels[i]);memory_free(rels);}
 if(names){for(uint32_t i=0;i<m.nf;++i)memory_free(names[i]);memory_free(names);}
 memory_free(items);memory_free(links);memory_free(want);if(win)wipe_free(win,EPIC_CLOUD_CHUNK);epic_cloud_listing_free(extra);manifest_free(&m);
 return rc;
}

/* ---------------------------------------------------------------- upload */
typedef struct {unsigned char *p;size_t n,cap;int bad;} Buf;
static void bput(Buf *b,const void *d,size_t n){if(b->bad)return;if(n>b->cap-b->n){size_t nc=b->cap?b->cap:4096;while(nc-b->n<n){if(nc>EPIC_CLOUD_MANIFEST_LIMIT){b->bad=1;return;}nc*=2;}unsigned char *p=memory_realloc(b->p,nc);if(!p){b->bad=2;return;}b->p=p;b->cap=nc;}memcpy(b->p+b->n,d,n);b->n+=n;}
static void b8(Buf *b,uint8_t v){bput(b,&v,1);}
static void b32(Buf *b,uint32_t v){unsigned char x[4];wr32(x,v);bput(b,x,4);}
static void b64(Buf *b,uint64_t v){unsigned char x[8];wr64(x,v);bput(b,x,8);}
static void bpatch(Buf *b,size_t at,uint32_t v){if(!b->bad)wr32(b->p+at,v);}
/* 0 ok, -1 not representable (invalid UTF-8 / outside the BMP) */
static int bfstr(Buf *b,const char *s){
 size_t n=strlen(s),ascii=1;if(!n){b32(b,0);return 0;}for(size_t i=0;i<n;++i)if((unsigned char)s[i]>127)ascii=0;
 if(ascii){if(n>=INT32_MAX)return -1;b32(b,(uint32_t)(n+1));bput(b,s,n+1);return 0;}
 size_t units=0;for(size_t i=0;i<n;){unsigned char c=(unsigned char)s[i];uint32_t u;size_t k;if(c<0x80){u=c;k=1;}else if((c&0xE0)==0xC0){u=c&31;k=2;}else if((c&0xF0)==0xE0){u=c&15;k=3;}else return -1;
  if(i+k>n)return -1;for(size_t j=1;j<k;++j){if(((unsigned char)s[i+j]&0xC0)!=0x80)return -1;u=(u<<6)|((unsigned char)s[i+j]&63);}if((k==2&&u<0x80)||(k==3&&u<0x800)||(u>=0xD800&&u<0xE000))return -1;i+=k;++units;}
 b32(b,(uint32_t)-(int32_t)(units+1));
 for(size_t i=0;i<n;){unsigned char c=(unsigned char)s[i];uint32_t u;size_t k=c<0x80?1:(c&0xE0)==0xC0?2:3;u=k==1?c:k==2?(c&31u):(c&15u);for(size_t j=1;j<k;++j)u=(u<<6)|((unsigned char)s[i+j]&63);i+=k;unsigned char x[2]={(unsigned char)u,(unsigned char)(u>>8)};bput(b,x,2);}
 unsigned char z[2]={0,0};bput(b,z,2);return 0;
}
typedef struct {uint32_t chunk,offset,size;} UPart;
typedef struct {
 const EpicCloudIo *io;EpicCloudStatus *st;const char *root;Scan *s;
 MChunk *c;uint32_t nc;UPart *p;uint32_t np,pcap;uint32_t *file_first,*file_count;
 unsigned char *raw,*out;size_t out_cap;const char **links;uint32_t nlinks;int pass;uint64_t done,total;
} Pack;
static size_t chunk_file(Pack *k,const MChunk *c,const unsigned char *raw){
 size_t z=epic_cloud_zlib(raw,EPIC_CLOUD_CHUNK,k->out+66,k->out_cap-66);int comp=z&&z<EPIC_CLOUD_CHUNK;if(!comp){memcpy(k->out+66,raw,EPIC_CLOUD_CHUNK);z=EPIC_CLOUD_CHUNK;}
 unsigned char *h=k->out;wr32(h,CHUNK_MAGIC);wr32(h+4,3);wr32(h+8,66);wr32(h+12,(uint32_t)z);for(int i=0;i<4;++i)wr32(h+16+4*i,c->guid[i]);wr64(h+32,c->hash);h[40]=(unsigned char)(comp?1:0);
 memcpy(h+41,c->sha,20);h[61]=3;wr32(h+62,EPIC_CLOUD_CHUNK);return 66+z;
}
static int finish_chunk(Pack *k,size_t used){
 memset(k->raw+used,0,EPIC_CLOUD_CHUNK-used);
 if(k->pass==1){if(k->nc>=EPIC_CLOUD_MAX_CHUNKS)return EPIC_CLOUD_E_TOO_LARGE;MChunk *c=&k->c[k->nc];memset(c,0,sizeof(*c));
  unsigned char g[16];if(np_random(g,16))return EPIC_CLOUD_E_LOCAL_IO;for(int i=0;i<4;++i)c->guid[i]=rd32(g+4*i);
  if(sha1(k->raw,EPIC_CLOUD_CHUNK,c->sha))return EPIC_CLOUD_E_LOCAL_IO;c->hash=epic_cloud_rolling(k->raw,EPIC_CLOUD_CHUNK);c->group=(uint8_t)group_of(c->guid);c->window=EPIC_CLOUD_CHUNK;
  c->file_size=chunk_file(k,c,k->raw);k->total+=c->file_size;++k->nc;return 0;}
 uint32_t idx=k->nc++;if(idx>=k->nlinks)return EPIC_CLOUD_E_LOCAL_CHANGED;MChunk *c=&k->c[idx];unsigned char dig[20];if(sha1(k->raw,EPIC_CLOUD_CHUNK,dig))return EPIC_CLOUD_E_LOCAL_IO;if(memcmp(dig,c->sha,20))return EPIC_CLOUD_E_LOCAL_CHANGED;
 size_t n=chunk_file(k,c,k->raw);if(n!=c->file_size)return EPIC_CLOUD_E_LOCAL_CHANGED;if(is_cancelled(k->io))return EPIC_CLOUD_E_CANCELLED;
 int rc=link_put(k->io,k->links[idx],k->out,n,k->st);if(rc)return rc;k->done+=n;if(k->io->progress)k->io->progress(k->io->progress_ctx,k->done,k->total);return 0;
}
static int pack_part(Pack *k,uint32_t chunk,uint32_t off,uint32_t size){
 if(k->np>=EPIC_CLOUD_MAX_PARTS)return EPIC_CLOUD_E_TOO_LARGE;if(k->np==k->pcap){uint32_t nc=k->pcap?k->pcap*2:64;UPart *p=memory_realloc(k->p,(size_t)nc*sizeof(UPart));if(!p)return EPIC_CLOUD_E_MEMORY;k->p=p;k->pcap=nc;}
 k->p[k->np++]=(UPart){chunk,off,size};return 0;
}
/* Pass 1: hashes, parts, chunk metadata. Pass 2: same packing, verified, uploaded. */
static int pack(Pack *k,int pass){
 k->pass=pass;k->nc=0;size_t used=0;int rc=0;
 for(size_t i=0;i<k->s->n;++i){LFile *f=&k->s->f[i];char full[EPIC_CLOUD_PATH_MAX*2];if(join(full,sizeof(full),k->root,f->rel))return EPIC_CLOUD_E_TOO_LARGE;
  int fd=open(full,O_RDONLY);if(fd<0)return EPIC_CLOUD_E_LOCAL_CHANGED;struct stat st;if(fstat(fd,&st)||(uint64_t)st.st_size!=f->size){close(fd);return EPIC_CLOUD_E_LOCAL_CHANGED;}
  mbedtls_sha1_context c;mbedtls_sha1_init(&c);mbedtls_sha1_starts(&c);if(pass==1){k->file_first[i]=k->np;k->file_count[i]=0;}
  for(uint64_t left=f->size;left&&!rc;){size_t want=EPIC_CLOUD_CHUNK-used;if(want>left)want=(size_t)left;ssize_t r=read_full(fd,k->raw+used,want);if(r!=(ssize_t)want){rc=EPIC_CLOUD_E_LOCAL_CHANGED;break;}
   if(pass==1){if((rc=pack_part(k,k->nc,(uint32_t)used,(uint32_t)want)))break;++k->file_count[i];mbedtls_sha1_update(&c,k->raw+used,want);}
   used+=want;left-=want;if(used==EPIC_CLOUD_CHUNK){rc=finish_chunk(k,used);used=0;}}
  unsigned char x;if(!rc&&read_full(fd,&x,1)!=0)rc=EPIC_CLOUD_E_LOCAL_CHANGED;close(fd);
  unsigned char dig[20];mbedtls_sha1_finish(&c,dig);mbedtls_sha1_free(&c);if(pass==1)memcpy(f->sha,dig,20);if(rc)return rc;
 }
 if(used)rc=finish_chunk(k,used);return rc;
}
static int build_manifest(const Pack *k,const EpicCloudIo *io,const char *build,const char *cloud_folder,Buf *out){
 Buf b={0};int rc=0;char app[200];snprintf(app,sizeof(app),"%s%s",io->app_name,io->account_id);
 size_t at=b.n;b32(&b,0);b8(&b,0);b32(&b,UPLOAD_VERSION);b8(&b,0);b32(&b,0);bfstr(&b,app);bfstr(&b,build);bfstr(&b,"");bfstr(&b,"");b32(&b,0);bfstr(&b,"");bfstr(&b,"");bfstr(&b,"");bpatch(&b,at,(uint32_t)(b.n-at));
 at=b.n;b32(&b,0);b8(&b,0);b32(&b,k->nc);
 for(uint32_t i=0;i<k->nc;++i)for(int q=0;q<4;++q)b32(&b,k->c[i].guid[q]);
 for(uint32_t i=0;i<k->nc;++i)b64(&b,k->c[i].hash);
 for(uint32_t i=0;i<k->nc;++i)bput(&b,k->c[i].sha,20);
 for(uint32_t i=0;i<k->nc;++i)b8(&b,k->c[i].group);
 for(uint32_t i=0;i<k->nc;++i)b32(&b,k->c[i].window);
 for(uint32_t i=0;i<k->nc;++i)b64(&b,k->c[i].file_size);
 bpatch(&b,at,(uint32_t)(b.n-at));
 at=b.n;b32(&b,0);b8(&b,0);b32(&b,(uint32_t)k->s->n);
 for(size_t i=0;i<k->s->n;++i)if(bfstr(&b,k->s->f[i].rel)){rc=EPIC_CLOUD_E_PATH;goto done;}
 for(size_t i=0;i<k->s->n;++i)b32(&b,0);
 for(size_t i=0;i<k->s->n;++i)bput(&b,k->s->f[i].sha,20);
 for(size_t i=0;i<k->s->n;++i)b8(&b,0);
 for(size_t i=0;i<k->s->n;++i)b32(&b,0);
 for(size_t i=0;i<k->s->n;++i){b32(&b,k->file_count[i]);for(uint32_t j=0;j<k->file_count[i];++j){const UPart *p=&k->p[k->file_first[i]+j];b32(&b,28);for(int q=0;q<4;++q)b32(&b,k->c[p->chunk].guid[q]);b32(&b,p->offset);b32(&b,p->size);}}
 bpatch(&b,at,(uint32_t)(b.n-at));
 at=b.n;b32(&b,0);b8(&b,0);b32(&b,1);bfstr(&b,"CloudSaveFolder");if(bfstr(&b,cloud_folder?cloud_folder:"")){rc=EPIC_CLOUD_E_ARGUMENT;goto done;}bpatch(&b,at,(uint32_t)(b.n-at)); /* Legendary always writes it */
 if(b.bad){rc=b.bad==2?EPIC_CLOUD_E_MEMORY:EPIC_CLOUD_E_TOO_LARGE;goto done;}
 unsigned char dig[20];if(sha1(b.p,b.n,dig)){rc=EPIC_CLOUD_E_LOCAL_IO;goto done;}
 size_t cap=b.n+b.n/7+64;Buf o={0};o.p=memory_alloc(cap+41);if(!o.p){rc=EPIC_CLOUD_E_MEMORY;goto done;}o.cap=cap+41;
 size_t z=epic_cloud_zlib(b.p,b.n,o.p+41,cap);int comp=z&&z<b.n;if(!comp){memcpy(o.p+41,b.p,b.n);z=b.n;}
 wr32(o.p,MANIFEST_MAGIC);wr32(o.p+4,41);wr32(o.p+8,(uint32_t)b.n);wr32(o.p+12,(uint32_t)z);memcpy(o.p+16,dig,20);o.p[36]=(unsigned char)(comp?1:0);wr32(o.p+37,UPLOAD_VERSION);o.n=41+z;*out=o;
done:memory_free(b.p);return rc;
}
int epic_cloud_upload(const EpicCloudIo *io,const char *save_dir,const EpicCloudFilter *filter,const char *cloud_folder,int64_t now,EpicCloudTransfer *out,EpicCloudStatus *st){
 if(st)memset(st,0,sizeof(*st));if(out)memset(out,0,sizeof(*out));
 char build[EPIC_CLOUD_NAME_MAX];if(!io_ok(io)||(io->host&&!host_ok(io->host))||!save_dir||!*save_dir||epic_cloud_manifest_name(now,build)||(cloud_folder&&strlen(cloud_folder)>=EPIC_CLOUD_PATH_MAX))return EPIC_CLOUD_E_ARGUMENT;
 Scan s;Pack k;memset(&k,0,sizeof(k));Buf man={0};EpicCloudListing *links=NULL;const char **names=NULL;char **owned=NULL;uint32_t nowned=0;int rc;
 set_stage(st,EPIC_CLOUD_STAGE_SCAN);if((rc=scan(save_dir,filter,&s)))return rc;
 if(!s.n){rc=EPIC_CLOUD_E_EMPTY;goto done;}
 if(scan_clash(&s)){rc=EPIC_CLOUD_E_PATH;goto done;}
 set_stage(st,EPIC_CLOUD_STAGE_PACK);
 k.io=io;k.st=st;k.root=save_dir;k.s=&s;k.c=memory_calloc(EPIC_CLOUD_MAX_CHUNKS,sizeof(MChunk));k.file_first=memory_calloc(s.n,sizeof(uint32_t));k.file_count=memory_calloc(s.n,sizeof(uint32_t));
 k.raw=memory_alloc(EPIC_CLOUD_CHUNK);k.out_cap=EPIC_CLOUD_CHUNK_FILE_MAX;k.out=memory_alloc(k.out_cap);
 if(!k.c||!k.file_first||!k.file_count||!k.raw||!k.out){rc=EPIC_CLOUD_E_MEMORY;goto done;}
 if((rc=pack(&k,1)))goto done;
 char build_full[EPIC_CLOUD_NAME_MAX+16];snprintf(build_full,sizeof(build_full),"manifests/%s",build);build[19]=0;
 if((rc=build_manifest(&k,io,build,cloud_folder,&man)))goto done;
 /* names: chunks then the manifest */
 set_stage(st,EPIC_CLOUD_STAGE_LINKS);
 names=memory_calloc(k.nc+1u,sizeof(char *));owned=memory_calloc(k.nc+1u,sizeof(char *));if(!names||!owned){rc=EPIC_CLOUD_E_MEMORY;goto done;}nowned=k.nc;
 for(uint32_t i=0;i<k.nc;++i){char rel[256];if(chunk_rel(UPLOAD_VERSION,&k.c[i],rel,sizeof(rel))||!(owned[i]=dup_str(rel))){rc=EPIC_CLOUD_E_MEMORY;goto done;}names[i]=owned[i];}
 names[k.nc]=build_full;
 if((rc=post_links(io,names,k.nc+1u,"writeLink",&links,st)))goto done;
 k.links=memory_calloc(k.nc?k.nc:1,sizeof(char *));if(!k.links){rc=EPIC_CLOUD_E_MEMORY;goto done;}k.nlinks=k.nc;
 for(uint32_t i=0;i<k.nc;++i)if(!(k.links[i]=epic_cloud_link(links,names[i]))){rc=EPIC_CLOUD_E_LINK;goto done;}
 const char *mlink=epic_cloud_link(links,build_full);if(!mlink){rc=EPIC_CLOUD_E_LINK;goto done;}
 set_stage(st,EPIC_CLOUD_STAGE_UPLOAD);
 uint32_t chunks=k.nc;k.np=0;if((rc=pack(&k,2)))goto done;if(k.nc!=chunks){rc=EPIC_CLOUD_E_LOCAL_CHANGED;goto done;}
 if((rc=link_put(io,mlink,man.p,man.n,st)))goto done;
 if(out){if((rc=scan_digest(&s,out->digest)))goto done;out->files=(uint32_t)s.n;out->chunks=k.nc;out->bytes=s.bytes;snprintf(out->manifest,sizeof(out->manifest),"%s",build_full+10);epic_cloud_parse_manifest_name(out->manifest,&out->build_time);}
 set_stage(st,EPIC_CLOUD_STAGE_NONE);rc=0;
done:
 if(owned){for(uint32_t i=0;i<nowned;++i)memory_free(owned[i]);memory_free(owned);}
 memory_free(names);memory_free(k.links);epic_cloud_listing_free(links);memory_free(man.p);
 memory_free(k.c);memory_free(k.file_first);memory_free(k.file_count);memory_free(k.p);if(k.raw)wipe_free(k.raw,EPIC_CLOUD_CHUNK);if(k.out)wipe_free(k.out,k.out_cap);scan_free(&s);return rc;
}

/* ---------------------------------------------------------------- decision */
int epic_cloud_decide(const EpicCloudLocalState *local,const EpicCloudManifest *remote,const EpicCloudBaseline *base,EpicCloudDecision *out){
 if(!out)return EPIC_CLOUD_E_ARGUMENT;memset(out,0,sizeof(*out));if(!local||(remote&&!remote->name))return EPIC_CLOUD_E_ARGUMENT;
 int hl=local->files>0,hr=remote!=NULL;out->local_time=hl?local->latest_mtime:0;out->remote_time=hr?remote->build_time:0;
 if(!hl&&!hr){out->verdict=EPIC_CLOUD_SYNC_NONE;return 0;}
 if(!hr)out->age=EPIC_CLOUD_AGE_LOCAL_NEWER;else if(!hl)out->age=EPIC_CLOUD_AGE_REMOTE_NEWER;
 else{int64_t d=out->local_time-out->remote_time;out->age=(d<EPIC_CLOUD_SAME_AGE&&d>-EPIC_CLOUD_SAME_AGE)?EPIC_CLOUD_AGE_SAME:d>0?EPIC_CLOUD_AGE_LOCAL_NEWER:EPIC_CLOUD_AGE_REMOTE_NEWER;}
 if(base&&base->valid){out->local_changed=!hl||memcmp(local->digest,base->digest,20)!=0;out->remote_changed=!hr||strncmp(remote->name,base->manifest,EPIC_CLOUD_NAME_MAX)!=0;
  if(!hr)out->verdict=EPIC_CLOUD_SYNC_UPLOAD;else if(!hl)out->verdict=EPIC_CLOUD_SYNC_DOWNLOAD;
  else out->verdict=out->local_changed&&out->remote_changed?EPIC_CLOUD_SYNC_CONFLICT:out->local_changed?EPIC_CLOUD_SYNC_UPLOAD:out->remote_changed?EPIC_CLOUD_SYNC_DOWNLOAD:EPIC_CLOUD_SYNC_UP_TO_DATE;
  return 0;}
 out->local_changed=hl;out->remote_changed=hr;
 out->verdict=out->age==EPIC_CLOUD_AGE_SAME?EPIC_CLOUD_SYNC_UP_TO_DATE:out->age==EPIC_CLOUD_AGE_LOCAL_NEWER?EPIC_CLOUD_SYNC_UPLOAD:EPIC_CLOUD_SYNC_DOWNLOAD;return 0;
}

/* ---------------------------------------------------------------- CloudSaveFolder */
static int append(char *out,size_t cap,size_t *n,const char *s,size_t k){if(*n+k>=cap)return -1;memcpy(out+*n,s,k);*n+=k;out[*n]=0;return 0;}
/* Appends component comp to out (a directory path); while *live, an existing entry with the same name in
 * another letter case is used (exact name preferred; also right on case-insensitive host file systems). */
static int add_component(char *out,size_t cap,size_t *n,const char *comp,int *live){
 if(append(out,cap,n,"/",1))return -1;size_t base=*n,k=strlen(comp);if(append(out,cap,n,comp,k))return -1;if(!*live)return 0;
 out[base-1]=0;AppDir *d=app_dir_open(out);out[base-1]='/';if(!d){*live=0;return 0;}
 int found=0;for(const char *e;(e=app_dir_next(d,NULL));){if(!strcmp(e,comp)){found=2;break;}if(!found&&!strcasecmp(e,comp)){memcpy(out+base,e,k);found=1;}}
 app_dir_close(d);if(found==2)memcpy(out+base,comp,k);if(!found)*live=0;return 0;
}
static int root_path(const char *s,char *out,size_t cap,size_t *n){size_t k=strlen(s);while(k>1&&s[k-1]=='/')--k;if(k<2||s[0]!='/'||k>=cap)return -1;for(size_t i=0;i<k;++i)if((unsigned char)s[i]<32)return -1;memcpy(out,s,k);out[k]=0;*n=k;return 0;}
static int resolve(const char *value,const EpicCloudPathVars *v,char *out,size_t cap){
 if(out&&cap)out[0]=0;if(!value||!v||!v->prefix_root||!out||cap<2)return EPIC_CLOUD_E_ARGUMENT;
 const char *user=v->user?v->user:"prospero";if(!*user||strchr(user,'/')||!strcmp(user,".")||!strcmp(user,".."))return EPIC_CLOUD_E_ARGUMENT;
 size_t vn=strlen(value);if(vn>=EPIC_CLOUD_PATH_MAX)return EPIC_CLOUD_E_PATH;char tmp[EPIC_CLOUD_PATH_MAX];size_t a=0,b=vn;while(a<b&&value[a]==' ')++a;while(b>a&&value[b-1]==' ')--b;
 for(size_t i=a;i<b;++i){unsigned char c=(unsigned char)value[i];if(c<32||c==127)return EPIC_CLOUD_E_PATH;tmp[i-a]=c=='\\'?'/':(char)c;}tmp[b-a]=0;
 if(tmp[0]!='{')return EPIC_CLOUD_E_PATH;char *close=strchr(tmp,'}');if(!close||close-tmp>32)return EPIC_CLOUD_E_PATH;
 char var[40];size_t vl=(size_t)(close-tmp-1);memcpy(var,tmp+1,vl);var[vl]=0;const char *rest=close+1;if(*rest&&*rest!='/')return EPIC_CLOUD_E_PATH;
 size_t n=0,floor=0;int live=1;const char *fixed[4]={0};
 if(!strcasecmp(var,"InstallDir")){if(!v->install_dir||root_path(v->install_dir,out,cap,&n))return EPIC_CLOUD_E_PATH;floor=n;}
 else{if(root_path(v->prefix_root,out,cap,&n))return EPIC_CLOUD_E_ARGUMENT;fixed[0]="drive_c";fixed[1]="users";fixed[2]=user;
  if(!strcasecmp(var,"AppData"))fixed[3]="AppData/Local";else if(!strcasecmp(var,"UserDir"))fixed[3]="Documents";else if(!strcasecmp(var,"UserSavedGames"))fixed[3]="Saved Games";else if(strcasecmp(var,"UserProfile"))return EPIC_CLOUD_E_PATH;
  for(int i=0;i<4;++i){if(i==3)floor=n;if(!fixed[i])continue;char part[64];const char *p=fixed[i];while(*p){size_t k=strcspn(p,"/");if(k>=sizeof(part))return EPIC_CLOUD_E_PATH;memcpy(part,p,k);part[k]=0;if(add_component(out,cap,&n,part,&live))return EPIC_CLOUD_E_TOO_LARGE;p+=k;if(*p)++p;}}}
 for(const char *p=rest;*p;){while(*p=='/')++p;if(!*p)break;size_t k=strcspn(p,"/");char comp[EPIC_CLOUD_PATH_MAX];size_t w=0;
  for(size_t i=0;i<k;){if(p[i]=='{'){const char *e=memchr(p+i,'}',k-i);if(!e)return EPIC_CLOUD_E_PATH;size_t l=(size_t)(e-(p+i))-1;
    if(l==6&&!strncasecmp(p+i+1,"EpicId",6)){if(!hex_id(v->account_id))return EPIC_CLOUD_E_ARGUMENT;if(w+32>=sizeof(comp))return EPIC_CLOUD_E_PATH;memcpy(comp+w,v->account_id,32);w+=32;i+=l+2;continue;}
    return EPIC_CLOUD_E_PATH;}
   if(p[i]=='}'||p[i]==':'||w+1>=sizeof(comp))return EPIC_CLOUD_E_PATH;comp[w++]=p[i++];}
  comp[w]=0;p+=k;if(!strcmp(comp,"."))continue;
  /* ".." (Unity: "{AppData}/../LocalLow/<studio>/<game>", console 2026-10-26) steps up, never above the user's
   * profile (or the install folder). */
  if(!strcmp(comp,"..")){size_t j=n;while(j>floor&&out[j-1]!='/')--j;if(j<=floor)return EPIC_CLOUD_E_PATH;n=j-1;out[n]=0;continue;}
  if(add_component(out,cap,&n,comp,&live)){out[0]=0;return EPIC_CLOUD_E_TOO_LARGE;}}
 if(!n){out[0]=0;return EPIC_CLOUD_E_PATH;}
 return 0;
}
int epic_cloud_resolve_folder(const char *value,const EpicCloudPathVars *v,char *out,size_t cap){int rc=resolve(value,v,out,cap);if(rc&&out&&cap)out[0]=0;return rc;}
