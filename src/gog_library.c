/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(gog): GOG library: owned products and their artwork | Biblioteka GOG: posiadane produkty i ich grafiki */
#include "gog_library.h"
#include "i18n.h"
#include "gog_auth.h"
#include "steam_transport.h"
#include "memory_budget.h"
#include "private_store.h"
#include "net_platform.h"
#include "game_id.h"
#include "gog_json.h"
#include "html_text.h"
#include <mbedtls/sha256.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#define REG_SLOTS 65536u
#define REG_FILE_MAX (12u+GOG_REGISTRY_MAX*(1u+GOG_REGISTRY_KEY_MAX)+4u)
_Static_assert(GOG_REGISTRY_MAX<REG_SLOTS/2,"registry hash load");
_Static_assert(GOG_LIBRARY_TOKEN_MAX==GOG_TOKEN_MAX,"library token = auth token");
static void wipe(void *data,size_t size){volatile unsigned char *p=data;while(size--)*p++=0;}
static int printable(const char *s,size_t cap){if(!s)return 0;size_t n=0;while(s[n]){if(n>=cap-1||(unsigned char)s[n]<0x21||(unsigned char)s[n]>0x7e)return 0;++n;}return n>0;}
static const cJSON *item(const cJSON *o,const char *k){return cJSON_IsObject(o)?cJSON_GetObjectItemCaseSensitive(o,k):NULL;}
static const char *text(const cJSON *o,const char *k){const cJSON *x=item(o,k);return cJSON_IsString(x)?x->valuestring:NULL;}
static cJSON *parse(const char *json,size_t size,size_t limit){return size>limit?NULL:gog_json_parse(json,size,NULL);}   /* budget-backed tree */
/* Product id: JSON integer or decimal string (no leading zero), 1..GOG_PRODUCT_ID_MAX; 0 = invalid. */
static uint64_t product_id(const cJSON *v){
 if(cJSON_IsNumber(v)){double d=v->valuedouble;if(d!=d||d<1||d>(double)GOG_PRODUCT_ID_MAX||d!=(double)(uint64_t)d)return 0;return (uint64_t)d;}
 if(!cJSON_IsString(v)||!v->valuestring)return 0;const char *s=v->valuestring;if(s[0]<'1'||s[0]>'9')return 0;uint64_t r=0;
 for(size_t i=0;s[i];++i){if(i>=16||s[i]<'0'||s[i]>'9')return 0;r=r*10+(uint64_t)(s[i]-'0');}return r<=GOG_PRODUCT_ID_MAX?r:0;
}
static int truthy(const cJSON *v){return cJSON_IsTrue(v);}
/* UTF-8 title: invalid sequences -> '?', control characters -> ' ', cut on a code point boundary, trimmed. */
static void copy_title(char d[GOG_TITLE_MAX],const char *s){
 const unsigned char *p=(const unsigned char *)s;size_t o=0;
 while(*p){unsigned c=*p;size_t n=c<0x80?1:c>=0xC2&&c<=0xDF?2:c>=0xE0&&c<=0xEF?3:c>=0xF0&&c<=0xF4?4:0;int ok=n>0;
  for(size_t k=1;ok&&k<n;++k)ok=(p[k]&0xC0)==0x80;
  if(ok&&n==3)ok=!(c==0xE0&&p[1]<0xA0)&&!(c==0xED&&p[1]>=0xA0);if(ok&&n==4)ok=!(c==0xF0&&p[1]<0x90)&&!(c==0xF4&&p[1]>=0x90);
  if(!ok)n=1;if(o+n>=GOG_TITLE_MAX)break;
  if(!ok)d[o++]='?';else if(n==1&&(c<0x20||c==0x7f))d[o++]=' ';else{memcpy(d+o,p,n);o+=n;}p+=n;}
 while(o&&d[o-1]==' ')--o;d[o]=0;size_t lead=0;while(d[lead]==' ')++lead;if(lead)memmove(d,d+lead,o-lead+1);
}
int gog_image_url(const char *in,char out[GOG_IMAGE_URL_MAX]){
 /* images-N.gog-statics.com: what api.gog.com/products and the store lists return today (PS5 trial G4, 2026-10-29). */
 static const char *const hosts[]={"images-1.gog-statics.com","images-2.gog-statics.com","images-3.gog-statics.com","images-4.gog-statics.com",
  "images.gog-statics.com","images-1.gog.com","images-2.gog.com","images-3.gog.com","images-4.gog.com","images.gog.com"};
 if(!out)return -1;out[0]=0;if(!in)return -1;const char *h=!strncmp(in,"//",2)?in+2:!strncmp(in,"https://",8)?in+8:NULL;if(!h)return -1;const char *path=NULL;
 for(unsigned i=0;i<sizeof(hosts)/sizeof(hosts[0])&&!path;++i){size_t k=strlen(hosts[i]);if(!strncmp(h,hosts[i],k)&&h[k]=='/')path=h+k;}
 if(!path||!path[1]||strstr(path,"//")||strstr(path,".."))return -1;
 for(const char *p=path;*p;++p){char c=*p;if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='.'||c=='/'||c=='-'))return -1;}
 int n=snprintf(out,GOG_IMAGE_URL_MAX,"https://%s",h);if(n<0||n>=GOG_IMAGE_URL_MAX){out[0]=0;return -1;}return 0;
}
/* ---- containers ---- */
int gog_library_init(GogLibrary *l,unsigned capacity){
 if(!l)return -1;memset(l,0,sizeof(*l));if(!capacity||capacity>GOG_LIBRARY_ITEMS_MAX)return -1;
 l->games=memory_alloc((size_t)capacity*sizeof(GogGame));if(!l->games)return -1;memset(l->games,0,(size_t)capacity*sizeof(GogGame));l->capacity=capacity;return 0;
}
void gog_library_free(GogLibrary *l){if(!l)return;if(l->games){wipe(l->games,(size_t)l->capacity*sizeof(GogGame));memory_free(l->games);}memset(l,0,sizeof(*l));}
GogGame *gog_library_find(GogLibrary *l,uint64_t product){if(!l||!l->games||!product)return NULL;for(unsigned i=0;i<l->count;++i)if(l->games[i].product==product)return l->games+i;return NULL;}
static int library_ok(const GogLibrary *l){return l&&l->games&&l->capacity&&l->capacity<=GOG_LIBRARY_ITEMS_MAX&&l->count<=l->capacity;}
/* Product -> record hash index for one parse (linear time instead of gog_library_find per element). Removed records
 * (product 0) stay in the index and never match. */
typedef struct {uint32_t *slot;unsigned mask;} Index;
static unsigned mix64(uint64_t v){v^=v>>33;v*=UINT64_C(0xff51afd7ed558ccd);v^=v>>33;return (unsigned)v;}
static void index_put(Index *x,const GogLibrary *l,unsigned i){unsigned h=mix64(l->games[i].product)&x->mask;while(x->slot[h])h=(h+1)&x->mask;x->slot[h]=i+1;}
static int index_new(Index *x,const GogLibrary *l){unsigned c=16;while(c<2u*l->capacity)c<<=1;x->mask=c-1;if(!(x->slot=memory_calloc(c,sizeof(uint32_t))))return -1;for(unsigned i=0;i<l->count;++i)index_put(x,l,i);return 0;}
static GogGame *index_find(const Index *x,GogLibrary *l,uint64_t p){if(!p)return NULL;for(unsigned h=mix64(p)&x->mask;x->slot[h];h=(h+1)&x->mask){GogGame *g=l->games+x->slot[h]-1;if(g->product==p)return g;}return NULL;}
/* ---- pure parsers ---- */
int gog_parse_filtered_page(const char *json,size_t size,GogLibrary *l,unsigned *total,unsigned *skipped){
 if(total)*total=0;if(skipped)*skipped=0;if(!library_ok(l)||!total)return GOG_E_ARGUMENT;
 cJSON *root=parse(json,size,GOG_JSON_MAX);const cJSON *products=item(root,"products"),*tp=item(root,"totalPages"),*p;int rc=GOG_E_RESPONSE;unsigned skip=0;Index x={0};
 if(root&&index_new(&x,l)){rc=STEAM_IO_LIMIT;goto done;}
 if(!cJSON_IsArray(products)||!cJSON_IsNumber(tp)||tp->valuedouble!=tp->valuedouble||tp->valuedouble<0||tp->valuedouble>1e6||tp->valuedouble!=(double)(unsigned)tp->valuedouble)goto done;
 *total=(unsigned)tp->valuedouble;rc=0;
 cJSON_ArrayForEach(p,products){
  uint64_t id=product_id(item(p,"id"));const cJSON *works=item(p,"worksOn");
  if(!cJSON_IsObject(p)||!id||truthy(item(p,"isMovie"))||cJSON_IsFalse(item(p,"isGame"))||index_find(&x,l,id)){++skip;continue;}
  if(l->count>=l->capacity){l->truncated=1;rc=GOG_LIBRARY_TRUNCATED;break;}
  GogGame *g=l->games+l->count++;memset(g,0,sizeof(*g));g->product=id;g->flags=GOG_GAME_LISTED;index_put(&x,l,l->count-1);
  const char *t=text(p,"title");if(t)copy_title(g->title,t);const char *img=text(p,"image");if(img)gog_image_url(img,g->image);
  if(cJSON_IsObject(works)&&truthy(item(works,"Windows")))g->flags|=GOG_GAME_WINDOWS;
 }
 done:if(skipped)*skipped=skip;memory_free(x.slot);cJSON_Delete(root);return rc;
}
static void link_dlcs(const Index *x,GogLibrary *l,uint64_t main,const cJSON *list){const cJSON *d;cJSON_ArrayForEach(d,list){GogGame *g=index_find(x,l,product_id(cJSON_IsObject(d)?item(d,"id"):d));if(g&&g->product!=main)g->main_product=main;}}
static int dlc_list_ok(const cJSON *v){return !v||cJSON_GetArraySize(v)<=(int)GOG_DLCS_MAX;}
int gog_parse_products(const char *json,size_t size,GogLibrary *l,unsigned *matched){
 if(matched)*matched=0;if(!library_ok(l))return GOG_E_ARGUMENT;cJSON *root=parse(json,size,GOG_JSON_MAX);
 if(!cJSON_IsArray(root)||cJSON_GetArraySize(root)>(int)GOG_PRODUCTS_ANSWER_MAX){cJSON_Delete(root);return GOG_E_RESPONSE;}const cJSON *o;unsigned n=0,removed=0;
 cJSON_ArrayForEach(o,root)if(!dlc_list_ok(item(o,"expanded_dlcs"))||!dlc_list_ok(item(item(o,"dlcs"),"products"))){cJSON_Delete(root);return GOG_E_RESPONSE;}   /* checked before any change */
 Index x;if(index_new(&x,l)){cJSON_Delete(root);return STEAM_IO_LIMIT;}
 cJSON_ArrayForEach(o,root){
  uint64_t id=cJSON_IsObject(o)?product_id(item(o,"id")):0;GogGame *g=index_find(&x,l,id);if(!g)continue;++n;
  const char *type=text(o,"game_type");
  if(type&&!strcmp(type,"pack")){g->product=0;++removed;continue;}   /* dropped after the DLC links (indices stay valid) */
  g->flags|=GOG_GAME_METADATA;if(type&&!strcmp(type,"dlc"))g->flags|=GOG_GAME_DLC;
  if(!g->title[0]&&text(o,"title"))copy_title(g->title,text(o,"title"));
  if(truthy(item(item(o,"content_system_compatibility"),"windows")))g->flags|=GOG_GAME_WINDOWS;
  const cJSON *in;cJSON_ArrayForEach(in,item(item(o,"downloads"),"installers")){const char *os=text(in,"os");if(os&&!strcmp(os,"windows"))g->flags|=GOG_GAME_WINDOWS;}
  const cJSON *img=item(o,"images");
  if(!gog_image_url(text(img,"logo2x"),g->logo)||!gog_image_url(text(img,"logo"),g->logo))g->flags|=GOG_GAME_COVER_WIDE;
  gog_image_url(text(img,"background"),g->background);
 }
 /* DLC links after all records got their type (a game may precede its DLC in the answer). */
 cJSON_ArrayForEach(o,root){uint64_t id=cJSON_IsObject(o)?product_id(item(o,"id")):0;if(!index_find(&x,l,id))continue;
  link_dlcs(&x,l,id,item(o,"expanded_dlcs"));link_dlcs(&x,l,id,item(item(o,"dlcs"),"products"));}
 if(removed){unsigned w=0;for(unsigned i=0;i<l->count;++i)if(l->games[i].product){if(w!=i)l->games[w]=l->games[i];++w;}wipe(l->games+w,(size_t)(l->count-w)*sizeof(GogGame));l->count=w;}
 memory_free(x.slot);if(matched)*matched=n;cJSON_Delete(root);return 0;
}
void gog_library_classify(GogLibrary *l){
 if(!library_ok(l))return;for(unsigned i=0;i<l->count;++i){GogGame *g=l->games+i;g->flags&=~(uint32_t)GOG_GAME_UNSUPPORTED;
  if(!(g->flags&GOG_GAME_WINDOWS)&&(g->flags&(GOG_GAME_LISTED|GOG_GAME_METADATA)))g->flags|=GOG_GAME_UNSUPPORTED;}
}
/* ---- transport ---- */
static int default_http(const char *host,const char *path,const char *extra,size_t limit,atomic_int *cancel,unsigned char **body,size_t *size,int *status){return steam_http_get_headers(host,path,"application/json",extra,limit,cancel,body,size,status);}
static GogLibraryHttp http_hook;static unsigned backoff_unit=1000;
void gog_library_set_http(GogLibraryHttp h){http_hook=h;}
#ifdef GOG_LIBRARY_TEST
void gog_library_test_backoff(unsigned unit_ms){backoff_unit=unit_ms;}
#endif
static int cancelled(atomic_int *c){return c&&atomic_load(c);}
static int pause_ms(uint64_t ms,atomic_int *c){uint64_t end=np_milliseconds()+ms;while(np_milliseconds()<end){if(cancelled(c))return STEAM_IO_CANCELLED;usleep(5000);}return cancelled(c)?STEAM_IO_CANCELLED:0;}
static int request_ok(const GogLibraryRequest *r){return r&&printable(r->token,GOG_LIBRARY_TOKEN_MAX+1);}
static int get(const GogLibraryRequest *r,const char *host,const char *path,unsigned char **body,size_t *size,int *status){
 *body=NULL;*size=0;*status=0;char auth[GOG_LIBRARY_TOKEN_MAX+128];int n=snprintf(auth,sizeof(auth),"Authorization: Bearer %s\r\nUser-Agent: " GOG_USER_AGENT "\r\n",r->token);
 if(n<0||(size_t)n>=sizeof(auth)){wipe(auth,sizeof(auth));return GOG_E_ARGUMENT;}
 atomic_int local;atomic_init(&local,0);atomic_int *c=r->cancel?r->cancel:&local;GogLibraryHttp h=http_hook?http_hook:default_http;int rc=0;
 for(unsigned attempt=0;attempt<GOG_RETRIES;++attempt){
  if(cancelled(c)){rc=STEAM_IO_CANCELLED;break;}
  unsigned char *b=NULL;size_t got=0;int st=0;rc=h(host,path,auth,GOG_JSON_MAX,c,&b,&got,&st);
  if(!rc&&st!=429&&st<500){*body=b;*size=got;*status=st;break;}
  if(!rc){if(b){wipe(b,got);memory_free(b);}rc=st==429?GOG_E_THROTTLED:GOG_E_SERVER;}
  else if(rc!=STEAM_IO_ERROR&&rc!=STEAM_IO_TIMEOUT&&rc!=STEAM_IO_DNS)break;
  if(attempt+1<GOG_RETRIES){int p=pause_ms((uint64_t)backoff_unit<<attempt,c);if(p){rc=p;break;}}
 }
 wipe(auth,sizeof(auth));return rc;
}
static int status_error(int status){return status==401||status==403?GOG_E_AUTH:GOG_E_RESPONSE;}
static void release(unsigned char *b,size_t n){if(b){wipe(b,n);memory_free(b);}}
int gog_parse_description(const char *json,size_t size,uint64_t product,char *lead,size_t lcap,char *full,size_t fcap){
 if(lead&&lcap)lead[0]=0;if(full&&fcap)full[0]=0;if(!json||!lead||lcap<2||!full||fcap<2||!product||product>GOG_PRODUCT_ID_MAX)return STEAM_IO_PROTOCOL;
 if(!size||size>GOG_DESCRIPTION_JSON_MAX)return size?STEAM_IO_LIMIT:STEAM_IO_PROTOCOL;
 int alloc=0;cJSON *root=gog_json_parse(json,size,&alloc);if(!root)return alloc?STEAM_IO_LIMIT:STEAM_IO_PROTOCOL;
 int rc=STEAM_IO_PROTOCOL;
 if(cJSON_IsObject(root)&&product_id(item(root,"id"))==product){const cJSON *d=item(root,"description");const char *l=text(d,"lead"),*f=text(d,"full");
  if(l)(void)html_text_convert(l,strlen(l),lead,lcap,0,NULL);if(f)(void)html_text_convert(f,strlen(f),full,fcap,HTML_TEXT_MULTILINE,NULL);
  rc=lead[0]||full[0]?0:STEAM_IO_NOT_FOUND;}
 cJSON_Delete(root);return rc;
}
int gog_product_description(uint64_t product,int lang,atomic_int *cancel,char *lead,size_t lcap,char *full,size_t fcap){
 if(lead&&lcap)lead[0]=0;if(full&&fcap)full[0]=0;if(!lead||lcap<2||!full||fcap<2||!product||product>GOG_PRODUCT_ID_MAX)return STEAM_IO_PROTOCOL;
 static const char *const locales[]={"pl-PL","en-US"};int rc=STEAM_IO_NOT_FOUND;atomic_int local;atomic_init(&local,0);
 GogLibraryHttp h=http_hook?http_hook:default_http;
 for(unsigned i=lang==I18N_LANG_PL?0u:1u;i<2&&rc==STEAM_IO_NOT_FOUND;++i){   /* the app language first, English as the fallback */
  char path[96];snprintf(path,sizeof(path),"/products/%llu?expand=description&locale=%s",(unsigned long long)product,locales[i]);
  unsigned char *b=NULL;size_t n=0;int st=0;rc=h(GOG_API_HOST,path,"User-Agent: " GOG_USER_AGENT "\r\n",GOG_DESCRIPTION_JSON_MAX,cancel?cancel:&local,&b,&n,&st);
  if(!rc)rc=st==200?gog_parse_description((const char *)b,n,product,lead,lcap,full,fcap):st==404||st==410?STEAM_IO_NOT_FOUND:st==429||st>=500?STEAM_IO_ERROR:STEAM_IO_PROTOCOL;
  release(b,n);}
 if(rc){lead[0]=0;full[0]=0;}return rc;
}
int gog_library_pages(const GogLibraryRequest *r,GogLibrary *l){
 if(!request_ok(r)||!library_ok(l))return GOG_E_ARGUMENT;char path[96];int rc=0;unsigned total=1;
 for(unsigned page=1;page<=total;++page){
  if(page>GOG_LIBRARY_PAGES_MAX){l->truncated=1;rc=GOG_LIBRARY_TRUNCATED;break;}
  snprintf(path,sizeof(path),"/account/getFilteredProducts?mediaType=1&page=%u",page);
  unsigned char *b;size_t n;int status;unsigned pages=0,before=l->count,skipped=0;if((rc=get(r,GOG_LIBRARY_HOST,path,&b,&n,&status)))break;
  rc=status==200?gog_parse_filtered_page((const char *)b,n,l,&pages,&skipped):status_error(status);release(b,n);
  if(rc)break;if(page==1)total=pages;else if(pages<total)total=pages;   /* a shrinking totalPages ends earlier, a growing one is ignored */
  if(l->count==before&&!skipped)break;                                    /* empty page: done */
 }
 return rc;
}
int gog_library_products(const GogLibraryRequest *r,GogLibrary *l){
 if(!request_ok(r)||!library_ok(l))return GOG_E_ARGUMENT;
 uint64_t *ids=memory_alloc((size_t)(l->count?l->count:1)*sizeof(uint64_t));if(!ids)return STEAM_IO_LIMIT;unsigned n=0;
 for(unsigned i=0;i<l->count;++i)if(!(l->games[i].flags&GOG_GAME_METADATA))ids[n++]=l->games[i].product;   /* snapshot: packs are removed while parsing */
 char path[64+GOG_PRODUCTS_BATCH*17];int rc=0;
 for(unsigned at=0;at<n&&!rc;at+=GOG_PRODUCTS_BATCH){
  size_t o=(size_t)snprintf(path,sizeof(path),"/products?ids=");
  for(unsigned k=at;k<n&&k<at+GOG_PRODUCTS_BATCH;++k)o+=(size_t)snprintf(path+o,sizeof(path)-o,"%s%llu",k>at?",":"",(unsigned long long)ids[k]);
  snprintf(path+o,sizeof(path)-o,"&expand=downloads,expanded_dlcs");
  unsigned char *b;size_t size;int status;if((rc=get(r,GOG_API_HOST,path,&b,&size,&status)))break;
  rc=status==200?gog_parse_products((const char *)b,size,l,NULL):status==404?0:status_error(status);release(b,size);
 }
 wipe(path,sizeof(path));wipe(ids,(size_t)(l->count?l->count:1)*sizeof(uint64_t));memory_free(ids);return rc;
}
int gog_library_refresh(const GogLibraryRequest *r,GogLibrary *l){
 if(!request_ok(r)||!library_ok(l))return GOG_E_ARGUMENT;wipe(l->games,(size_t)l->capacity*sizeof(GogGame));l->count=0;l->truncated=0;
 int pages=gog_library_pages(r,l),rc=pages;if(pages>=0)rc=gog_library_products(r,l);gog_library_classify(l);return rc<0?rc:pages;
}
/* ---- registry (text keys: decimal product id or "gog-dep:<dependency id>") ---- */
struct GogRegistry {unsigned count,dirty;uint16_t slots[REG_SLOTS];uint8_t len[GOG_REGISTRY_MAX];char keys[GOG_REGISTRY_MAX][GOG_REGISTRY_KEY_MAX+1];};
static unsigned hash_key(const char *k,size_t n){uint64_t h=UINT64_C(1469598103934665603);for(size_t i=0;i<n;++i){h^=(unsigned char)k[i];h*=UINT64_C(1099511628211);}return mix64(h)&(REG_SLOTS-1);}
static unsigned slot(const GogRegistry *g,const char *k,size_t n){unsigned s=hash_key(k,n);while(g->slots[s]){unsigned i=g->slots[s]-1u;if(g->len[i]==n&&!memcmp(g->keys[i],k,n))break;s=(s+1)&(REG_SLOTS-1);}return s;}
static uint64_t decimal(const char *s,size_t n){if(!n||n>16||s[0]<'1'||s[0]>'9')return 0;uint64_t r=0;for(size_t i=0;i<n;++i){if(s[i]<'0'||s[i]>'9')return 0;r=r*10+(uint64_t)(s[i]-'0');}return r<=GOG_PRODUCT_ID_MAX?r:0;}
/* Key length or 0: canonical product id 1..GOG_PRODUCT_ID_MAX, or GOG_REGISTRY_DEP_PREFIX + [A-Za-z0-9_.-]+, <= 63 B. */
static size_t key_ok(const char *k,size_t n){
 if(!k||!n||n>GOG_REGISTRY_KEY_MAX)return 0;if(decimal(k,n))return n;size_t p=sizeof(GOG_REGISTRY_DEP_PREFIX)-1;if(n<=p||memcmp(k,GOG_REGISTRY_DEP_PREFIX,p))return 0;
 for(size_t i=p;i<n;++i){char c=k[i];if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='.'||c=='-'))return 0;}return n;
}
static int product_key(uint64_t p,char out[24]){if(!p||p>GOG_PRODUCT_ID_MAX)return 0;return snprintf(out,24,"%llu",(unsigned long long)p);}
static uint32_t crc32(const unsigned char *p,size_t n){uint32_t c=0xFFFFFFFFu;while(n--){c^=*p++;for(unsigned k=0;k<8;++k)c=c&1?(c>>1)^0xEDB88320u:c>>1;}return ~c;}
static uint32_t le32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static void put32(unsigned char *p,uint32_t v){for(unsigned i=0;i<4;++i)p[i]=(unsigned char)(v>>(8*i));}
static int add(GogRegistry *g,const char *k,size_t n){if(!key_ok(k,n)||g->count>=GOG_REGISTRY_MAX)return -1;unsigned s=slot(g,k,n);if(g->slots[s])return -1;
 memcpy(g->keys[g->count],k,n);g->keys[g->count][n]=0;g->len[g->count]=(uint8_t)n;g->slots[s]=(uint16_t)++g->count;return 0;}
static int decode(GogRegistry *g,const unsigned char *b,size_t n){
 if(n<16||memcmp(b,"GGID",4)||b[4]!=1||b[5]||b[6]||b[7]||crc32(b,n-4)!=le32(b+n-4))return -1;uint32_t count=le32(b+8);if(count>GOG_REGISTRY_MAX)return -1;size_t at=12;
 for(uint32_t i=0;i<count;++i){if(at>=n-4)return -1;size_t k=b[at++];if(k>n-4-at||add(g,(const char *)b+at,k))return -1;at+=k;}return at==n-4?0:-1;
}
int gog_registry_load(const char *directory,GogRegistry **out){
 if(!out){errno=EINVAL;return -1;}*out=NULL;GogRegistry *g=memory_alloc(sizeof(*g));if(!g){errno=ENOMEM;return -1;}memset(g,0,sizeof(*g));
 unsigned char *b=memory_alloc(REG_FILE_MAX+1);PrivateStore s;size_t n=0;int rc=-1;
 if(!b)errno=ENOMEM;else if(!private_store_open(&s,directory,GOG_REGISTRY_LOCK)){rc=private_store_read(&s,GOG_REGISTRY_FILE,b,REG_FILE_MAX+1,&n);private_store_close(&s);
  if(rc==1)rc=0;else if(!rc&&decode(g,b,n)){rc=-1;errno=EINVAL;}}
 int error=errno;if(b){wipe(b,REG_FILE_MAX+1);memory_free(b);}if(rc){wipe(g,sizeof(*g));memory_free(g);errno=error;return -1;}g->dirty=0;*out=g;return 0;
}
int gog_registry_save(GogRegistry *g,const char *directory){
 if(!g){errno=EINVAL;return -1;}if(!g->dirty)return 0;unsigned char *b=memory_alloc(REG_FILE_MAX);if(!b){errno=ENOMEM;return -1;}
 memcpy(b,"GGID",4);b[4]=1;b[5]=b[6]=b[7]=0;put32(b+8,g->count);size_t at=12;
 for(unsigned i=0;i<g->count;++i){b[at++]=g->len[i];memcpy(b+at,g->keys[i],g->len[i]);at+=g->len[i];}
 put32(b+at,crc32(b,at));at+=4;PrivateStore s;int rc=private_store_open(&s,directory,GOG_REGISTRY_LOCK);if(!rc){rc=private_store_write(&s,GOG_REGISTRY_FILE,b,at);private_store_close(&s);}
 int error=errno;wipe(b,at);memory_free(b);if(!rc)g->dirty=0;errno=error;return rc;
}
void gog_registry_free(GogRegistry *g){if(!g)return;wipe(g,sizeof(*g));memory_free(g);}
unsigned gog_registry_count(const GogRegistry *g){return g?g->count:0;}
uint32_t gog_registry_lookup_key(const GogRegistry *g,const char *k){size_t n=k?strnlen(k,GOG_REGISTRY_KEY_MAX+1):0;if(!g||!key_ok(k,n))return 0;unsigned s=slot(g,k,n);return g->slots[s]?GAME_ID(PROVIDER_GOG,g->slots[s]):0;}
const char *gog_registry_key(const GogRegistry *g,uint32_t id){uint32_t local=GAME_ID_LOCAL(id);if(!g||GAME_ID_PROVIDER(id)!=PROVIDER_GOG||!local||local>g->count)return NULL;return g->keys[local-1];}
int gog_registry_assign_key(GogRegistry *g,const char *k,uint32_t *id){
 if(id)*id=0;size_t n=k?strnlen(k,GOG_REGISTRY_KEY_MAX+1):0;if(!g||!key_ok(k,n))return -1;uint32_t found=gog_registry_lookup_key(g,k);if(found){if(id)*id=found;return 0;}
 if(add(g,k,n))return -1;g->dirty=1;if(id)*id=GAME_ID(PROVIDER_GOG,g->count);return 1;
}
uint32_t gog_registry_lookup(const GogRegistry *g,uint64_t p){char k[24];return product_key(p,k)?gog_registry_lookup_key(g,k):0;}
uint64_t gog_registry_product(const GogRegistry *g,uint32_t id){const char *k=gog_registry_key(g,id);return k?decimal(k,strlen(k)):0;}
int gog_registry_assign(GogRegistry *g,uint64_t p,uint32_t *id){char k[24];if(id)*id=0;return product_key(p,k)?gog_registry_assign_key(g,k,id):-1;}
int gog_library_assign_ids(GogLibrary *l,GogRegistry *g){
 if(!library_ok(l)||!g)return -1;int fresh=0,failed=0;
 for(unsigned i=0;i<l->count;++i){int rc=gog_registry_assign(g,l->games[i].product,&l->games[i].id);if(rc<0)failed=1;else fresh+=rc;}
 return failed?-1:fresh;
}
/* ---- stage 2: owned DLC (user/data/games), sync, catalog cache ---- */
static atomic_uint progress_step,progress_done,progress_total;
void gog_library_progress(unsigned *step,unsigned *done,unsigned *total){if(step)*step=atomic_load(&progress_step);if(done)*done=atomic_load(&progress_done);if(total)*total=atomic_load(&progress_total);}
static void progress(unsigned step,unsigned done,unsigned total){atomic_store(&progress_step,step);atomic_store(&progress_done,done);atomic_store(&progress_total,total);}
int gog_parse_owned(const char *json,size_t size,uint64_t *ids,unsigned capacity,unsigned *count){
 if(count)*count=0;if(!ids||!count||!capacity||capacity>GOG_OWNED_MAX)return GOG_E_ARGUMENT;
 cJSON *root=parse(json,size,GOG_JSON_MAX);const cJSON *owned=item(root,"owned"),*v;int rc=GOG_E_RESPONSE;unsigned n=0;
 if(!cJSON_IsArray(owned))goto done;
 if(cJSON_GetArraySize(owned)>(int)capacity)goto done;
 rc=0;cJSON_ArrayForEach(v,owned){uint64_t id=product_id(v);if(!id)continue;int dup=0;
  for(unsigned k=n;k>0&&!dup&&n-k<64;--k)dup=ids[k-1]==id;   /* the answer is sorted in practice: near duplicates only */
  if(!dup)ids[n++]=id;}
 done:*count=n;cJSON_Delete(root);return rc;
}
int gog_library_owned(const GogLibraryRequest *r,GogLibrary *l){
 if(!request_ok(r)||!library_ok(l))return GOG_E_ARGUMENT;
 unsigned char *b;size_t n;int status,rc=get(r,GOG_LIBRARY_HOST,"/user/data/games",&b,&n,&status);if(rc)return rc;
 if(status!=200){release(b,n);return status_error(status);}
 uint64_t *ids=memory_alloc((size_t)GOG_OWNED_MAX*sizeof(uint64_t));unsigned count=0;
 if(!ids){release(b,n);return STEAM_IO_LIMIT;}
 rc=gog_parse_owned((const char *)b,n,ids,GOG_OWNED_MAX,&count);release(b,n);
 Index x={0};if(!rc&&index_new(&x,l))rc=STEAM_IO_LIMIT;
 for(unsigned i=0;!rc&&i<count;++i){
  if(index_find(&x,l,ids[i]))continue;
  if(l->count>=l->capacity){l->truncated=1;rc=GOG_LIBRARY_TRUNCATED;break;}
  GogGame *g=l->games+l->count++;memset(g,0,sizeof(*g));g->product=ids[i];g->flags=GOG_GAME_OWNED;index_put(&x,l,l->count-1);
 }
 memory_free(x.slot);wipe(ids,(size_t)GOG_OWNED_MAX*sizeof(uint64_t));memory_free(ids);return rc;
}
/* Metadata of a cache record onto a fresh one (titles of the listing win; the listing's Windows flag is kept). */
static void apply_cached(GogGame *g,const GogGame *c){
 g->flags|=c->flags&(GOG_GAME_DLC|GOG_GAME_WINDOWS|GOG_GAME_COVER_WIDE|GOG_GAME_METADATA);g->main_product=c->main_product;
 if(!g->title[0])memcpy(g->title,c->title,sizeof(g->title));memcpy(g->logo,c->logo,sizeof(g->logo));memcpy(g->background,c->background,sizeof(g->background));
 if(!g->image[0])memcpy(g->image,c->image,sizeof(g->image));
}
static void drop_owned(GogLibrary *l){
 unsigned w=0;for(unsigned i=0;i<l->count;++i){GogGame *g=l->games+i;if((g->flags&GOG_GAME_OWNED)&&!(g->flags&GOG_GAME_DLC))continue;if(w!=i)l->games[w]=*g;++w;}
 wipe(l->games+w,(size_t)(l->count-w)*sizeof(GogGame));l->count=w;
}
int gog_library_sync(const GogLibraryRequest *r,GogLibrary *l,const GogLibrary *cache,int64_t cache_age_s){
 if(!request_ok(r)||!library_ok(l))return GOG_E_ARGUMENT;wipe(l->games,(size_t)l->capacity*sizeof(GogGame));l->count=0;l->truncated=0;
 progress(1,0,0);int pages=gog_library_pages(r,l),rc=pages;
 if(pages>=0){progress(2,0,0);int owned=gog_library_owned(r,l);if(owned<0)rc=owned;else if(owned>0)pages=owned;}
 if(rc>=0&&cache&&library_ok(cache)&&cache_age_s>=0&&cache_age_s<=(int64_t)GOG_CATALOG_MAX_AGE_S){
  Index x;if(!index_new(&x,(GogLibrary *)cache)){
   for(unsigned i=0;i<l->count;++i){const GogGame *c=index_find(&x,(GogLibrary *)cache,l->games[i].product);if(c&&(c->flags&GOG_GAME_METADATA))apply_cached(l->games+i,c);}
   memory_free(x.slot);}
 }
 if(rc>=0){unsigned todo=0;for(unsigned i=0;i<l->count;++i)todo+=!(l->games[i].flags&GOG_GAME_METADATA);
  progress(3,0,(todo+GOG_PRODUCTS_BATCH-1)/GOG_PRODUCTS_BATCH);rc=gog_library_products(r,l);}
 if(rc>=0)drop_owned(l);
 gog_library_classify(l);progress(0,0,0);return rc<0?rc:pages;
}
/* gog-catalog.bin */
#define CAT_HEADER (4u+4u+4u+8u+32u+1u+GOG_CHECKSUM_MAX)
#define CAT_RECORD_MAX (4u+8u+8u+1u+(GOG_TITLE_MAX-1u)+3u*(2u+GOG_IMAGE_URL_MAX-1u))
#define CAT_FILE_MAX (CAT_HEADER+(size_t)GOG_LIBRARY_ITEMS_MAX*CAT_RECORD_MAX+4u)
static void put64(unsigned char *p,uint64_t v){for(unsigned i=0;i<8;++i)p[i]=(unsigned char)(v>>(8*i));}
static uint64_t le64(const unsigned char *p){uint64_t v=0;for(unsigned i=0;i<8;++i)v|=(uint64_t)p[i]<<(8*i);return v;}
/* = gog_user_id_valid (no link dependency on gog_auth.c): 1..20 digits, no leading zero. */
static int owner_ok(const char *s){if(!s||s[0]<'1'||s[0]>'9')return 0;size_t n=0;for(;s[n];++n)if(n>=GOG_USER_ID_MAX||s[n]<'0'||s[n]>'9')return 0;return 1;}
static int owner_hash(const char *owner,unsigned char hash[32]){
 if(!owner_ok(owner))return -1;char text[48];int n=snprintf(text,sizeof(text),"gog-catalog:%s",owner);
 int rc=n<0||(size_t)n>=sizeof(text)?-1:mbedtls_sha256((const unsigned char *)text,(size_t)n,hash,0);wipe(text,sizeof(text));return rc;
}
static int checksum_ok(const char *s,size_t n){if(n>GOG_CHECKSUM_MAX)return 0;for(size_t i=0;i<n;++i){char c=s[i];if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')))return 0;}return 1;}
static size_t put_text(unsigned char *b,const char *s,size_t cap,unsigned wide){size_t n=strnlen(s,cap-1);if(wide){b[0]=(unsigned char)n;b[1]=(unsigned char)(n>>8);memcpy(b+2,s,n);return n+2;}b[0]=(unsigned char)n;memcpy(b+1,s,n);return n+1;}
int gog_catalog_save(const char *dir,const char *owner,const char *checksum,int64_t saved_at,const GogLibrary *l){
 unsigned char hash[32];size_t cn=checksum?strlen(checksum):0;
 if(!dir||!library_ok(l)||!checksum_ok(checksum?checksum:"",cn)||owner_hash(owner,hash)){errno=EINVAL;return -1;}
 size_t size=CAT_HEADER+4u;for(unsigned i=0;i<l->count;++i){const GogGame *g=l->games+i;size+=4u+8u+8u+1u+strnlen(g->title,GOG_TITLE_MAX-1)+6u+
  strnlen(g->image,GOG_IMAGE_URL_MAX-1)+strnlen(g->logo,GOG_IMAGE_URL_MAX-1)+strnlen(g->background,GOG_IMAGE_URL_MAX-1);}
 unsigned char *b=memory_calloc(1,size);if(!b){errno=ENOMEM;return -1;}
 memcpy(b,"GGCT",4);put32(b+4,GOG_CATALOG_VERSION);put32(b+8,l->count);put64(b+12,(uint64_t)saved_at);memcpy(b+20,hash,32);b[52]=(unsigned char)cn;if(cn)memcpy(b+53,checksum,cn);
 size_t at=CAT_HEADER;
 for(unsigned i=0;i<l->count;++i){const GogGame *g=l->games+i;put32(b+at,g->flags);put64(b+at+4,g->product);put64(b+at+12,g->main_product);at+=20;
  at+=put_text(b+at,g->title,GOG_TITLE_MAX,0);at+=put_text(b+at,g->image,GOG_IMAGE_URL_MAX,1);at+=put_text(b+at,g->logo,GOG_IMAGE_URL_MAX,1);at+=put_text(b+at,g->background,GOG_IMAGE_URL_MAX,1);}
 put32(b+at,crc32(b,at));at+=4;
 PrivateStore s;int rc=private_store_open(&s,dir,GOG_CATALOG_LOCK);if(!rc){rc=private_store_write(&s,GOG_CATALOG_FILE,b,at);private_store_close(&s);}
 int error=errno;wipe(b,size);memory_free(b);wipe(hash,sizeof(hash));errno=error;return rc?-1:0;
}
static int get_text(const unsigned char *b,size_t end,size_t *at,char *out,size_t cap,unsigned wide){
 size_t h=wide?2:1;if(end-*at<h)return -1;size_t n=wide?(size_t)b[*at]|(size_t)b[*at+1]<<8:b[*at];*at+=h;
 if(n>=cap||end-*at<n||memchr(b+*at,0,n))return -1;memcpy(out,b+*at,n);out[n]=0;*at+=n;return 0;
}
int gog_catalog_load(const char *dir,const char *owner,GogLibrary *out,char checksum[65],int64_t *saved_at){
 if(out)memset(out,0,sizeof(*out));if(checksum)checksum[0]=0;if(saved_at)*saved_at=0;
 unsigned char hash[32];if(!dir||!out||!checksum||!saved_at||owner_hash(owner,hash)){errno=EINVAL;return -1;}
 unsigned char *b=memory_alloc(CAT_FILE_MAX);if(!b){errno=ENOMEM;return -1;}size_t n=0;
 PrivateStore s;int rc=private_store_open(&s,dir,GOG_CATALOG_LOCK);if(!rc){rc=private_store_read(&s,GOG_CATALOG_FILE,b,CAT_FILE_MAX,&n);private_store_close(&s);}
 if(rc<0){int e=errno;wipe(b,CAT_FILE_MAX);memory_free(b);errno=e?e:EIO;return -1;}
 int result=1;uint32_t count=0;
 if(rc==1||n<CAT_HEADER+4u||memcmp(b,"GGCT",4)||le32(b+4)!=GOG_CATALOG_VERSION||(count=le32(b+8))>GOG_LIBRARY_ITEMS_MAX||memcmp(b+20,hash,32)||b[52]>GOG_CHECKSUM_MAX||
    !checksum_ok((const char *)b+53,b[52])||le32(b+n-4)!=crc32(b,n-4))goto done;
 if(gog_library_init(out,count?count:1)){result=-1;errno=ENOMEM;goto done;}
 size_t at=CAT_HEADER,end=n-4;
 for(uint32_t i=0;i<count;++i){GogGame *g=out->games+out->count;
  if(end-at<20){result=2;break;}g->flags=le32(b+at);g->product=le64(b+at+4);g->main_product=le64(b+at+12);at+=20;
  if(!g->product||g->product>GOG_PRODUCT_ID_MAX||g->main_product>GOG_PRODUCT_ID_MAX||get_text(b,end,&at,g->title,GOG_TITLE_MAX,0)||get_text(b,end,&at,g->image,GOG_IMAGE_URL_MAX,1)||
     get_text(b,end,&at,g->logo,GOG_IMAGE_URL_MAX,1)||get_text(b,end,&at,g->background,GOG_IMAGE_URL_MAX,1)){result=2;break;}
  char check[GOG_IMAGE_URL_MAX];   /* URLs pinned again on load */
  if((g->image[0]&&gog_image_url(g->image,check))||(g->logo[0]&&gog_image_url(g->logo,check))||(g->background[0]&&gog_image_url(g->background,check))){result=2;break;}
  g->id=0;++out->count;
 }
 if(result==2||at!=end){gog_library_free(out);result=1;goto done;}
 memcpy(checksum,b+53,b[52]);checksum[b[52]]=0;*saved_at=(int64_t)le64(b+12);result=0;
 done:wipe(b,CAT_FILE_MAX);memory_free(b);wipe(hash,sizeof(hash));return result;
}
int gog_catalog_clear(const char *dir){
 if(!dir){errno=EINVAL;return -1;}PrivateStore s;if(private_store_open(&s,dir,GOG_CATALOG_LOCK))return -1;
 int rc=private_store_remove(&s,GOG_CATALOG_FILE),e=errno;private_store_close(&s);errno=e;return rc?-1:0;
}
