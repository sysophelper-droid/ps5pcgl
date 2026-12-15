/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(epic): Epic library: owned items, launcher assets and catalog metadata | Biblioteka Epic: posiadane pozycje, zasoby launchera i metadane katalogu */
#include "epic_library.h"
#include "html_text.h"
#include <ctype.h>
#include "steam_transport.h"
#include "memory_budget.h"
#include "private_store.h"
#include "net_platform.h"
#include "../third_party/cjson/cJSON.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <time.h>
#include <pthread.h>
#include <stdatomic.h>
#define TRIED (1u<<31)           /* internal: catalog lookup attempted in this pass */
#define CATALOG_FLAGS (EPIC_GAME_DLC|EPIC_GAME_THIRD_PARTY|EPIC_GAME_CAN_RUN_OFFLINE|EPIC_GAME_OFFLINE_KNOWN|EPIC_GAME_OWNERSHIP_TOKEN|EPIC_GAME_CLOUD_SAVES|EPIC_GAME_METADATA|EPIC_GAME_COVER_WIDE)
#define CATALOG_BATCH 8u
#define REG_SLOTS 65536u
#define REG_FILE_MAX (12u+EPIC_REGISTRY_MAX*EPIC_NAME_MAX+4u)
static void wipe(void *data,size_t size){volatile unsigned char *p=data;while(size--)*p++=0;}
static int name_char(char c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='.'||c=='_'||c=='-';}
int epic_name_valid(const char *s){if(!s||!s[0]||s[0]=='.')return 0;size_t n=0;while(s[n]){if(n>=EPIC_NAME_MAX-1||!name_char(s[n]))return 0;++n;}return 1;}
static int printable(const char *s,size_t cap){if(!s)return 0;size_t n=0;while(s[n]){if(n>=cap-1||(unsigned char)s[n]<0x21||(unsigned char)s[n]>0x7e)return 0;++n;}return n>0;}
int epic_image_url_valid(const char *u){
 static const char *const hosts[]={"cdn1.epicgames.com","cdn2.unrealengine.com","cdn1.unrealengine.com"};
 if(!u||strncmp(u,"https://",8)||!printable(u,EPIC_IMAGE_URL_MAX))return 0;const char *path=NULL;
 for(unsigned i=0;i<3&&!path;++i){size_t k=strlen(hosts[i]);if(!strncmp(u+8,hosts[i],k)&&u[8+k]=='/')path=u+8+k;}
 if(!path||!path[1]||strstr(path,"//")||strstr(path,"/./")||strstr(path,"/../"))return 0;
 for(const char *p=path;*p;++p){if(strchr("\\\"<>#`{}|^",*p))return 0;if(*p=='%'&&(!strncasecmp(p,"%2e",3)||!strncasecmp(p,"%2f",3)||!strncasecmp(p,"%5c",3)||!strncmp(p,"%00",3)))return 0;}
 size_t n=strlen(path);return !(n>=2&&!strcmp(path+n-2,"/."))&&!(n>=3&&!strcmp(path+n-3,"/.."));
}
static const cJSON *item(const cJSON *o,const char *k){return cJSON_IsObject(o)?cJSON_GetObjectItemCaseSensitive(o,k):NULL;}
static const char *text(const cJSON *o,const char *k){const cJSON *x=item(o,k);return cJSON_IsString(x)?x->valuestring:NULL;}
static int copy_name(char d[EPIC_NAME_MAX],const char *s){if(!epic_name_valid(s))return 0;memcpy(d,s,strlen(s)+1);return 1;}
static int space(char c){return c==' '||c=='\t'||c=='\r'||c=='\n';}
/* Whole document or nothing: NUL bytes and trailing non-whitespace refuse it. */
static cJSON *parse(const char *json,size_t size,size_t limit){
 if(!json||!size||size>limit||memchr(json,0,size))return NULL;const char *end=NULL;cJSON *root=cJSON_ParseWithLengthOpts(json,size,&end,0);if(!root)return NULL;
 for(const char *p=end;p&&p<json+size;++p)if(!space(*p)){cJSON_Delete(root);return NULL;}return root;
}
/* UTF-8 title: invalid sequences -> '?', control characters -> ' ', cut on a code point boundary, trimmed. */
static void copy_title(char d[EPIC_TITLE_MAX],const char *s){
 const unsigned char *p=(const unsigned char *)s;size_t o=0;
 while(*p){unsigned c=*p;size_t n=c<0x80?1:c>=0xC2&&c<=0xDF?2:c>=0xE0&&c<=0xEF?3:c>=0xF0&&c<=0xF4?4:0;int ok=n>0;
  for(size_t k=1;ok&&k<n;++k)ok=(p[k]&0xC0)==0x80;
  if(ok&&n==3)ok=!(c==0xE0&&p[1]<0xA0)&&!(c==0xED&&p[1]>=0xA0);if(ok&&n==4)ok=!(c==0xF0&&p[1]<0x90)&&!(c==0xF4&&p[1]>=0x90);
  if(!ok)n=1;if(o+n>=EPIC_TITLE_MAX)break;
  if(!ok)d[o++]='?';else if(n==1&&(c<0x20||c==0x7f))d[o++]=' ';else{memcpy(d+o,p,n);o+=n;}p+=n;}
 while(o&&d[o-1]==' ')--o;d[o]=0;size_t lead=0;while(d[lead]==' ')++lead;if(lead)memmove(d,d+lead,o-lead+1);
}
static int contains(const char *s,const char *w){size_t k=strlen(w);for(;*s;++s)if(!strncasecmp(s,w,k))return 1;return 0;}
/* ---- containers ---- */
int epic_library_init(EpicLibrary *l,unsigned capacity){
 if(!l)return -1;memset(l,0,sizeof(*l));if(!capacity||capacity>EPIC_LIBRARY_ITEMS_MAX)return -1;
 l->games=memory_alloc((size_t)capacity*sizeof(EpicGame));if(!l->games)return -1;memset(l->games,0,(size_t)capacity*sizeof(EpicGame));l->capacity=capacity;return 0;
}
void epic_library_free(EpicLibrary *l){if(!l)return;if(l->games){wipe(l->games,(size_t)l->capacity*sizeof(EpicGame));memory_free(l->games);}
 if(l->extra){wipe(l->extra,l->extra_capacity);memory_free(l->extra);}if(l->desc){wipe(l->desc,l->desc_capacity);memory_free(l->desc);}memset(l,0,sizeof(*l));}
const char *epic_game_description(const EpicLibrary *l,const EpicGame *g,int full){
 if(!l||!g||!g->desc||!l->desc||g->desc>l->desc_used)return "";const char *s=l->desc+g->desc-1;return full?s+strlen(s)+1:s;
}
const char *epic_game_extra(const EpicLibrary *l,const EpicGame *g,int which){
 if(!l||!g||!g->extra||!l->extra||which<0||which>=EPIC_EXTRA_COUNT||g->extra>l->extra_used)return "";
 const char *s=l->extra+g->extra-1;for(int i=0;i<which;++i)s+=strlen(s)+1;return s;
}
int epic_entitlements_init(EpicEntitlements *e,unsigned capacity){
 if(!e)return -1;memset(e,0,sizeof(*e));if(!capacity||capacity>EPIC_ENTITLEMENTS_MAX)return -1;
 e->items=memory_alloc((size_t)capacity*sizeof(EpicEntitlement));if(!e->items)return -1;memset(e->items,0,(size_t)capacity*sizeof(EpicEntitlement));e->capacity=capacity;return 0;
}
void epic_entitlements_free(EpicEntitlements *e){if(!e)return;if(e->items){wipe(e->items,(size_t)e->capacity*sizeof(EpicEntitlement));memory_free(e->items);}memset(e,0,sizeof(*e));}
EpicGame *epic_library_find(EpicLibrary *l,const char *app){if(!l||!l->games||!app)return NULL;for(unsigned i=0;i<l->count;++i)if(!strcmp(l->games[i].app_name,app))return l->games+i;return NULL;}
static int library_ok(const EpicLibrary *l){return l&&l->games&&l->capacity&&l->capacity<=EPIC_LIBRARY_ITEMS_MAX&&l->count<=l->capacity;}
/* ---- pure parsers ---- */
int epic_parse_library_page(const char *json,size_t size,EpicLibrary *l,char cursor[EPIC_CURSOR_MAX],unsigned *skipped){
 if(cursor)cursor[0]=0;if(skipped)*skipped=0;if(!library_ok(l)||!cursor)return EPIC_E_ARGUMENT;
 cJSON *root=parse(json,size,EPIC_JSON_MAX);const cJSON *records=item(root,"records"),*meta=item(root,"responseMetadata"),*next=meta?item(meta,"nextCursor"):NULL,*r;int rc=EPIC_E_RESPONSE;unsigned skip=0;
 if(!cJSON_IsArray(records)||(meta&&!cJSON_IsObject(meta)))goto done;
 if(next&&!cJSON_IsNull(next)){if(!cJSON_IsString(next)||(next->valuestring[0]&&!printable(next->valuestring,EPIC_CURSOR_MAX)))goto done;memcpy(cursor,next->valuestring,strlen(next->valuestring)+1);}
 rc=0;
 cJSON_ArrayForEach(r,records){
  const char *app=text(r,"appName"),*ns=text(r,"namespace"),*cat=text(r,"catalogItemId"),*sandbox=text(r,"sandboxType");
  if(!epic_name_valid(app)||!epic_name_valid(ns)||!epic_name_valid(cat)||!strcmp(ns,"ue")||!strcmp(app,"1")||(sandbox&&!strcmp(sandbox,"PRIVATE"))||epic_library_find(l,app)){++skip;continue;}
  if(l->count>=l->capacity){l->truncated=1;rc=EPIC_LIBRARY_TRUNCATED;break;}
  EpicGame *g=l->games+l->count++;memset(g,0,sizeof(*g));copy_name(g->app_name,app);copy_name(g->namespace_id,ns);copy_name(g->catalog_item_id,cat);
 }
 done:if(rc<0)cursor[0]=0;if(skipped)*skipped=skip;cJSON_Delete(root);return rc;
}
int epic_parse_assets(const char *json,size_t size,EpicLibrary *l,unsigned *matched){
 if(matched)*matched=0;if(!library_ok(l))return EPIC_E_ARGUMENT;cJSON *root=parse(json,size,EPIC_ASSETS_JSON_MAX);
 if(!cJSON_IsArray(root)){cJSON_Delete(root);return EPIC_E_RESPONSE;}const cJSON *a;unsigned n=0;
 cJSON_ArrayForEach(a,root){
  const char *app=text(a,"appName"),*ns=text(a,"namespace"),*build=text(a,"buildVersion"),*label=text(a,"labelName");
  if(!epic_name_valid(app)||!ns||!printable(build,EPIC_BUILD_MAX)||(item(a,"labelName")&&(!label||(strcmp(label,"Live")&&strcmp(label,"Live-Windows")))))continue;   /* live API: "Live-Windows" (2026-10-26) */
  EpicGame *g=epic_library_find(l,app);if(!g||strcmp(g->namespace_id,ns))continue;
  g->flags|=EPIC_GAME_WINDOWS_ASSET;memcpy(g->build_version,build,strlen(build)+1);++n;
 }
 if(matched)*matched=n;cJSON_Delete(root);return 0;
}
static const char *attribute(const cJSON *ca,const char *k){const char *v=text(item(ca,k),"value");return v&&*v?v:NULL;}
static int rank(const char *type,const char *const *order,unsigned n){for(unsigned i=0;i<n;++i)if(!strcmp(type,order[i]))return (int)i;return -1;}
/* Returns 1 when the item is a mod (to be removed). */
/* Printable ASCII without '"', shorter than EPIC_EXTRA_MAX (paths and command-line words); anything else is dropped. */
static const char *extra_text(const char *v){if(!v)return "";size_t n=0;for(;v[n];++n)if(n+1>=EPIC_EXTRA_MAX||(unsigned char)v[n]<0x20||(unsigned char)v[n]>0x7e||v[n]=='"')return "";return v;}
/* Stores g's catalog texts in the arena (only when one is present). An arena that cannot grow drops them (a game
 * without cloud folder / extra arguments), never the game. */
static void extra_store(EpicLibrary *l,EpicGame *g,const char *const v[EPIC_EXTRA_COUNT]);
static void extra_set(EpicLibrary *l,EpicGame *g,const cJSON *ca){
 const char *v[EPIC_EXTRA_COUNT]={extra_text(attribute(ca,"CloudSaveFolder")),extra_text(attribute(ca,"CloudIncludeList")),
  extra_text(attribute(ca,"CloudExcludeList")),extra_text(attribute(ca,"AdditionalCommandLine"))};
 extra_store(l,g,v);
}
static void extra_store(EpicLibrary *l,EpicGame *g,const char *const v[EPIC_EXTRA_COUNT]){
 g->extra=0;size_t need=0;int any=0;for(int i=0;i<EPIC_EXTRA_COUNT;++i){need+=strlen(v[i])+1;any|=v[i][0]!=0;}
 if(!any||l->extra_used+need>EPIC_EXTRA_ARENA_MAX)return;
 if(l->extra_used+need>l->extra_capacity){size_t cap=l->extra_capacity?l->extra_capacity*2:16384;while(cap<l->extra_used+need)cap*=2;if(cap>EPIC_EXTRA_ARENA_MAX)cap=EPIC_EXTRA_ARENA_MAX;
  char *next=memory_alloc(cap);if(!next)return;if(l->extra){memcpy(next,l->extra,l->extra_used);wipe(l->extra,l->extra_capacity);memory_free(l->extra);}l->extra=next;l->extra_capacity=cap;}
 g->extra=(uint32_t)l->extra_used+1;for(int i=0;i<EPIC_EXTRA_COUNT;++i){size_t n=strlen(v[i])+1;memcpy(l->extra+l->extra_used,v[i],n);l->extra_used+=n;}
}
/* Both texts (already plain) into the arena; past EPIC_DESC_ARENA_MAX only the short one, then none. */
static void desc_store(EpicLibrary *l,EpicGame *g,const char *s,const char *full){
 g->desc=0;size_t a=strlen(s),b=strlen(full);if(!a&&!b)return;
 if(l->desc_used+a+b+2>EPIC_DESC_ARENA_MAX){b=0;full="";if(!a||l->desc_used+a+2>EPIC_DESC_ARENA_MAX)return;}
 size_t need=a+b+2;
 if(l->desc_used+need>l->desc_capacity){size_t cap=l->desc_capacity?l->desc_capacity*2:65536;while(cap<l->desc_used+need)cap*=2;if(cap>EPIC_DESC_ARENA_MAX)cap=EPIC_DESC_ARENA_MAX;
  char *next=memory_alloc(cap);if(!next)return;if(l->desc){memcpy(next,l->desc,l->desc_used);wipe(l->desc,l->desc_capacity);memory_free(l->desc);}l->desc=next;l->desc_capacity=cap;}
 g->desc=(uint32_t)l->desc_used+1;memcpy(l->desc+l->desc_used,s,a+1);memcpy(l->desc+l->desc_used+a+1,full,b+1);l->desc_used+=need;
}
static int same_text(const char *a,const char *b){for(;*a&&*b;++a,++b)if(tolower((unsigned char)*a)!=tolower((unsigned char)*b))return 0;return !*a&&!*b;}
static void desc_set(EpicLibrary *l,EpicGame *g,const char *title,const char *s,const char *full){
 g->desc=0;if(!s&&!full)return;char *a=memory_alloc(EPIC_DESC_SHORT_MAX),*b=memory_alloc(EPIC_DESC_LONG_MAX);
 if(a&&b){a[0]=b[0]=0;if(s)(void)html_text_convert(s,strlen(s),a,EPIC_DESC_SHORT_MAX,0,NULL);if(full)(void)html_text_convert(full,strlen(full),b,EPIC_DESC_LONG_MAX,HTML_TEXT_MULTILINE,NULL);
  if(title&&same_text(a,title))a[0]=0;                    /* many items repeat the title as their description */
  if(same_text(a,b))b[0]=0;desc_store(l,g,a,b);}
 if(a){wipe(a,EPIC_DESC_SHORT_MAX);memory_free(a);}if(b){wipe(b,EPIC_DESC_LONG_MAX);memory_free(b);}
}
static int apply(EpicLibrary *l,EpicGame *g,const cJSON *o){
 static const char *const cover[]={"DieselGameBoxTall","OfferImageTall","DieselStoreFrontTall","DieselGameBox","OfferImageWide"};
 static const char *const hero[]={"DieselGameBox","OfferImageWide","DieselStoreFrontWide"};
 g->flags&=~(uint32_t)CATALOG_FLAGS;g->third_party=EPIC_THIRD_PARTY_NONE;g->title[0]=g->cover_url[0]=g->hero_url[0]=g->main_catalog_item_id[0]=0;
 const cJSON *c;cJSON_ArrayForEach(c,item(o,"categories")){const char *path=text(c,"path");if(path&&!strcmp(path,"mods"))return 1;}
 g->flags|=EPIC_GAME_METADATA;const char *title=text(o,"title");if(title)copy_title(g->title,title);
 desc_set(l,g,g->title,text(o,"description"),text(o,"longDescription"));
 int best_cover=99,best_hero=99;const cJSON *k;
 cJSON_ArrayForEach(k,item(o,"keyImages")){const char *type=text(k,"type"),*url=text(k,"url");if(!type||!epic_image_url_valid(url))continue;
  int rc=rank(type,cover,5),rh=rank(type,hero,3);
  if(rc>=0&&rc<best_cover){best_cover=rc;memcpy(g->cover_url,url,strlen(url)+1);}
  if(rh>=0&&rh<best_hero){best_hero=rh;memcpy(g->hero_url,url,strlen(url)+1);}}
 if(best_cover>=3&&best_cover<99)g->flags|=EPIC_GAME_COVER_WIDE;
 const cJSON *ca=item(o,"customAttributes");const char *v;extra_set(l,g,ca);
 if((v=attribute(ca,"CanRunOffline"))){if(!strcasecmp(v,"true"))g->flags|=EPIC_GAME_CAN_RUN_OFFLINE|EPIC_GAME_OFFLINE_KNOWN;else if(!strcasecmp(v,"false"))g->flags|=EPIC_GAME_OFFLINE_KNOWN;}
 if((v=attribute(ca,"RequiresOwnershipToken"))&&!strcasecmp(v,"true"))g->flags|=EPIC_GAME_OWNERSHIP_TOKEN;
 if(attribute(ca,"CloudSaveFolder"))g->flags|=EPIC_GAME_CLOUD_SAVES;
 const char *tp=attribute(ca,"ThirdPartyManagedApp");if(!tp)tp=attribute(ca,"ThirdPartyManagedProvider");if(tp&&(!strcasecmp(tp,"none")||!strcasecmp(tp,"false")))tp=NULL;
 const char *link=attribute(ca,"partnerLinkType");
 if(tp)g->third_party=contains(tp,"ubisoft")||contains(tp,"uplay")?EPIC_THIRD_PARTY_UBISOFT:contains(tp,"origin")||contains(tp,"ea app")||!strcasecmp(tp,"ea")?EPIC_THIRD_PARTY_EA:EPIC_THIRD_PARTY_OTHER;
 else if(link&&!strcasecmp(link,"ubisoft"))g->third_party=EPIC_THIRD_PARTY_UBISOFT;
 if(g->third_party)g->flags|=EPIC_GAME_THIRD_PARTY;
 const cJSON *main=item(o,"mainGameItem");if(main&&!cJSON_IsNull(main)){g->flags|=EPIC_GAME_DLC;copy_name(g->main_catalog_item_id,text(main,"id"));}
 return 0;
}
int epic_parse_catalog(const char *json,size_t size,const char *ns,EpicLibrary *l,unsigned *matched){
 if(matched)*matched=0;if(!library_ok(l)||!epic_name_valid(ns))return EPIC_E_ARGUMENT;cJSON *root=parse(json,size,EPIC_JSON_MAX);
 if(!cJSON_IsObject(root)){cJSON_Delete(root);return EPIC_E_RESPONSE;}const cJSON *o;unsigned n=0;
 cJSON_ArrayForEach(o,root){if(!cJSON_IsObject(o)||!epic_name_valid(o->string))continue;
  for(unsigned i=0;i<l->count;){EpicGame *g=l->games+i;
   if(strcmp(g->namespace_id,ns)||strcmp(g->catalog_item_id,o->string)){++i;continue;}
   uint32_t keep=g->flags&TRIED;++n;
   if(apply(l,g,o)){memmove(g,g+1,(size_t)(l->count-i-1)*sizeof(*g));--l->count;wipe(l->games+l->count,sizeof(EpicGame));continue;}
   g->flags|=keep;++i;}}
 if(matched)*matched=n;cJSON_Delete(root);return 0;
}
int epic_parse_entitlements(const char *json,size_t size,EpicEntitlements *e,unsigned *page_count){
 if(page_count)*page_count=0;if(!e||!e->items||!e->capacity||e->count>e->capacity)return EPIC_E_ARGUMENT;cJSON *root=parse(json,size,EPIC_JSON_MAX);
 if(!cJSON_IsArray(root)){cJSON_Delete(root);return EPIC_E_RESPONSE;}const cJSON *x;unsigned n=0;int rc=0;
 cJSON_ArrayForEach(x,root){++n;if(rc)continue;
  const cJSON *active=item(x,"active");const char *status=text(x,"status"),*ns=text(x,"namespace"),*cat=text(x,"catalogItemId");
  if(!cJSON_IsObject(x)||cJSON_IsFalse(active)||(item(x,"status")&&(!status||strcmp(status,"ACTIVE")))||!epic_name_valid(ns)||!epic_name_valid(cat))continue;
  if(e->count>=e->capacity){e->truncated=1;rc=EPIC_LIBRARY_TRUNCATED;continue;}
  EpicEntitlement *t=e->items+e->count++;copy_name(t->namespace_id,ns);copy_name(t->catalog_item_id,cat);}
 if(page_count)*page_count=n;cJSON_Delete(root);return rc;
}
/* ---- transport ---- */
static atomic_uint progress_step,progress_done,progress_total;
static void progress(unsigned step,unsigned done,unsigned total){atomic_store(&progress_total,total);atomic_store(&progress_done,done);atomic_store(&progress_step,step);}
void epic_library_progress(unsigned *step,unsigned *done,unsigned *total){if(step)*step=atomic_load(&progress_step);if(done)*done=atomic_load(&progress_done);if(total)*total=atomic_load(&progress_total);}
static int default_http(const char *host,const char *path,const char *extra,size_t limit,atomic_int *cancel,unsigned char **body,size_t *size,int *status){return steam_http_get_persistent(host,path,"application/json",extra,limit,cancel,body,size,status);}
static EpicLibraryHttp http_hook;static unsigned backoff_unit=1000;
void epic_library_set_http(EpicLibraryHttp h){http_hook=h;}
#ifdef EPIC_LIBRARY_TEST
void epic_library_test_backoff(unsigned unit_ms){backoff_unit=unit_ms;}
#endif
static int cancelled(atomic_int *c){return c&&atomic_load(c);}
static int pause_ms(uint64_t ms,atomic_int *c){uint64_t end=np_milliseconds()+ms;while(np_milliseconds()<end){if(cancelled(c))return STEAM_IO_CANCELLED;usleep(5000);}return cancelled(c)?STEAM_IO_CANCELLED:0;}
static int lower2(const char *s){return s[0]>='a'&&s[0]<='z'&&s[1]>='a'&&s[1]<='z';}
static int locale_valid(const char *s){return s&&lower2(s)&&(!s[2]||(s[2]=='-'&&s[3]>='A'&&s[3]<='Z'&&s[4]>='A'&&s[4]<='Z'&&!s[5]));}
static int country_valid(const char *s){return s&&s[0]>='A'&&s[0]<='Z'&&s[1]>='A'&&s[1]<='Z'&&!s[2];}
static int account_valid(const char *s){if(!s)return 0;for(unsigned i=0;i<32;++i)if(!((s[i]>='0'&&s[i]<='9')||(s[i]>='a'&&s[i]<='f')))return 0;return !s[32];}
static int request_ok(const EpicLibraryRequest *r){return r&&printable(r->token,EPIC_LIBRARY_TOKEN_MAX+1)&&(!r->country||country_valid(r->country))&&(!r->locale||locale_valid(r->locale));}
/* GET with bearer auth and retries. 0 with *status (non-429, non-5xx) and *body (memory_free), or an error. */
static int get(const EpicLibraryRequest *r,const char *host,const char *path,size_t limit,unsigned char **body,size_t *size,int *status){
 *body=NULL;*size=0;*status=0;char auth[EPIC_LIBRARY_TOKEN_MAX+32];int n=snprintf(auth,sizeof(auth),"Authorization: bearer %s\r\n",r->token);
 if(n<0||(size_t)n>=sizeof(auth)){wipe(auth,sizeof(auth));return EPIC_E_ARGUMENT;}
 atomic_int local;atomic_init(&local,0);atomic_int *c=r->cancel?r->cancel:&local;EpicLibraryHttp h=http_hook?http_hook:default_http;int rc=0;
 for(unsigned attempt=0;attempt<EPIC_RETRIES;++attempt){
  if(cancelled(c)){rc=STEAM_IO_CANCELLED;break;}
  unsigned char *b=NULL;size_t got=0;int st=0;rc=h(host,path,auth,limit,c,&b,&got,&st);
  if(!rc&&st!=429&&st<500){*body=b;*size=got;*status=st;break;}
  if(!rc){if(b){wipe(b,got);memory_free(b);}rc=st==429?EPIC_E_THROTTLED:EPIC_E_SERVER;}
  else if(rc!=STEAM_IO_ERROR&&rc!=STEAM_IO_TIMEOUT&&rc!=STEAM_IO_DNS)break;
  if(attempt+1<EPIC_RETRIES){int p=pause_ms((uint64_t)backoff_unit<<attempt,c);if(p){rc=p;break;}}
 }
 wipe(auth,sizeof(auth));return rc;
}
static int status_error(int status){return status==401||status==403?EPIC_E_AUTH:EPIC_E_RESPONSE;}
static void release(unsigned char *b,size_t n){if(b){wipe(b,n);memory_free(b);}}
static void url_encode(char *out,const char *s){static const char hex[]="0123456789ABCDEF";size_t o=0;for(;*s;++s){unsigned char c=(unsigned char)*s;if(name_char((char)c)||c=='~')out[o++]=(char)c;else{out[o++]='%';out[o++]=hex[c>>4];out[o++]=hex[c&15];}}out[o]=0;}
int epic_library_items(const EpicLibraryRequest *r,EpicLibrary *l){
 if(!request_ok(r)||!library_ok(l))return EPIC_E_ARGUMENT;char cursor[EPIC_CURSOR_MAX]="",next[EPIC_CURSOR_MAX],encoded[EPIC_CURSOR_MAX*3],path[1024];int rc=0;
 steam_http_worker_begin();
 for(unsigned page=0;;++page){
  if(page>=EPIC_LIBRARY_PAGES_MAX){rc=EPIC_E_PAGING;break;}
  url_encode(encoded,cursor);snprintf(path,sizeof(path),"/library/api/public/items?includeMetadata=true%s%s",*cursor?"&cursor=":"",encoded);
  unsigned char *b;size_t n;int status;if((rc=get(r,EPIC_LIBRARY_HOST,path,EPIC_JSON_MAX,&b,&n,&status)))break;
  rc=status==200?epic_parse_library_page((const char *)b,n,l,next,NULL):status_error(status);release(b,n);progress(EPIC_PROGRESS_ITEMS,l->count,0);
  if(rc)break;if(!*next)break;if(l->count>=l->capacity){l->truncated=1;rc=EPIC_LIBRARY_TRUNCATED;break;}if(!strcmp(next,cursor)){rc=EPIC_E_PAGING;break;}memcpy(cursor,next,sizeof(cursor));
 }
 steam_http_worker_end();
 wipe(cursor,sizeof(cursor));wipe(next,sizeof(next));wipe(encoded,sizeof(encoded));wipe(path,sizeof(path));return rc;
}
int epic_library_assets(const EpicLibraryRequest *r,EpicLibrary *l){
 if(!request_ok(r)||!library_ok(l))return EPIC_E_ARGUMENT;unsigned char *b;size_t n;int status;
 int rc=get(r,EPIC_LAUNCHER_HOST,"/launcher/api/public/assets/Windows?label=Live",EPIC_ASSETS_JSON_MAX,&b,&n,&status);if(rc)return rc;
 rc=status==200?epic_parse_assets((const char *)b,n,l,NULL):status_error(status);release(b,n);return rc;
}
static int append(char *d,size_t cap,size_t *at,const char *s){size_t k=strlen(s);if(k>=cap-*at)return 0;memcpy(d+*at,s,k+1);*at+=k;return 1;}
/* One bulk request: 0 (parsed, or 404 / 400 for a single id = no metadata), 1 batch refused (400/422), <0 error. */
static int catalog_request(const EpicLibraryRequest *r,const char *ns,char (*ids)[EPIC_NAME_MAX],unsigned count,EpicLibrary *l,pthread_mutex_t *lock){
 char path[EPIC_CATALOG_PATH_MAX+64];size_t at=0;int ok=append(path,sizeof(path),&at,"/catalog/api/shared/namespace/")&&append(path,sizeof(path),&at,ns)&&append(path,sizeof(path),&at,"/bulk/items?id=");
 for(unsigned i=0;ok&&i<count;++i)ok=(!i||append(path,sizeof(path),&at,","))&&append(path,sizeof(path),&at,ids[i]);
 ok=ok&&append(path,sizeof(path),&at,"&includeDLCDetails=true&includeMainGameDetails=true&country=")&&append(path,sizeof(path),&at,r->country?r->country:"US")&&append(path,sizeof(path),&at,"&locale=")&&append(path,sizeof(path),&at,r->locale?r->locale:"en-US");
 if(!ok||!count||at>EPIC_CATALOG_PATH_MAX){wipe(path,sizeof(path));return EPIC_E_ARGUMENT;}
 unsigned char *b;size_t size;int status;int rc=get(r,EPIC_CATALOG_HOST,path,EPIC_JSON_MAX,&b,&size,&status);wipe(path,sizeof(path));if(rc)return rc;
 if(status==200){if(lock)pthread_mutex_lock(lock);rc=epic_parse_catalog((const char *)b,size,ns,l,NULL);if(lock)pthread_mutex_unlock(lock);}else if(status==404)rc=0;else if(status==400||status==422)rc=count>1?1:0;else rc=status_error(status);
 release(b,size);return rc;
}
static size_t catalog_base(const EpicLibraryRequest *r,const char *ns){int n=snprintf(NULL,0,"/catalog/api/shared/namespace/%s/bulk/items?id=&includeDLCDetails=true&includeMainGameDetails=true&country=%s&locale=%s",ns,r->country?r->country:"US",r->locale?r->locale:"en-US");return n>0?(size_t)n:EPIC_CATALOG_PATH_MAX;}
static int pending(EpicLibrary *l,const char *ns,const char *id){for(unsigned i=0;i<l->count;++i){EpicGame *g=l->games+i;if(!(g->flags&EPIC_GAME_METADATA)&&!strcmp(g->namespace_id,ns)&&!strcmp(g->catalog_item_id,id))return 1;}return 0;}
/* Parallel catalog lookups reuse the worker's TLS session across the namespace batches and single-item fallbacks. */
#if defined(EPIC_LIBRARY_TEST)||defined(STEAM_TRANSPORT_TEST)
static unsigned catalog_workers=1;        /* fake servers answer in order */
#else
static unsigned catalog_workers=8;
#endif
void epic_library_test_workers(unsigned n){catalog_workers=n?(n>16?16:n):1;}
typedef struct {char ns[EPIC_NAME_MAX];char ids[CATALOG_BATCH][EPIC_NAME_MAX];unsigned count;} Batch;
typedef struct {const EpicLibraryRequest *r;EpicLibrary *l;Batch *b;unsigned n,next;int rc;pthread_mutex_t lock;} Pool;
static void *catalog_worker(void *arg){
 Pool *p=arg;
 if(p->n)steam_http_worker_begin();
 for(;;){
  pthread_mutex_lock(&p->lock);unsigned i=p->next++;int stop=p->rc<0||i>=p->n;pthread_mutex_unlock(&p->lock);if(stop)break;
  Batch *b=&p->b[i];int rc=catalog_request(p->r,b->ns,b->ids,b->count,p->l,&p->lock);atomic_fetch_add(&progress_done,1);
  if(rc>=0&&b->count>1)for(unsigned k=0;k<b->count;++k){pthread_mutex_lock(&p->lock);int left=pending(p->l,b->ns,b->ids[k]);pthread_mutex_unlock(&p->lock);
   if(left&&(rc=catalog_request(p->r,b->ns,b->ids+k,1,p->l,&p->lock))<0)break;}
  if(rc<0){pthread_mutex_lock(&p->lock);if(p->rc>=0)p->rc=rc;pthread_mutex_unlock(&p->lock);}
 }
 if(p->n)steam_http_worker_end();return NULL;
}
int epic_library_catalog(const EpicLibraryRequest *r,EpicLibrary *l){
 if(!request_ok(r)||!library_ok(l))return EPIC_E_ARGUMENT;
 Batch *batches=l->count?memory_alloc((size_t)l->count*sizeof(Batch)):NULL;if(l->count&&!batches)return STEAM_IO_LIMIT;unsigned n=0;
 for(unsigned i=0;i<l->count;++i)l->games[i].flags&=~TRIED;
 for(;;){
  EpicGame *first=NULL;for(unsigned i=0;i<l->count&&!first;++i)if(!(l->games[i].flags&(EPIC_GAME_METADATA|TRIED)))first=l->games+i;if(!first)break;
  Batch *bt=&batches[n++];memcpy(bt->ns,first->namespace_id,sizeof(bt->ns));bt->count=0;size_t length=catalog_base(r,bt->ns);
  for(unsigned i=0;i<l->count&&bt->count<CATALOG_BATCH;++i){EpicGame *g=l->games+i;if(g->flags&(EPIC_GAME_METADATA|TRIED)||strcmp(g->namespace_id,bt->ns))continue;
   size_t add=strlen(g->catalog_item_id)+(bt->count?1:0);if(bt->count&&length+add>EPIC_CATALOG_PATH_MAX)break;
   memcpy(bt->ids[bt->count++],g->catalog_item_id,sizeof(bt->ids[0]));length+=add;
   for(unsigned j=i;j<l->count;++j)if(!strcmp(l->games[j].namespace_id,bt->ns)&&!strcmp(l->games[j].catalog_item_id,g->catalog_item_id))l->games[j].flags|=TRIED;}
 }
 for(unsigned i=0;i<l->count;++i)l->games[i].flags&=~TRIED;
 progress(EPIC_PROGRESS_CATALOG,0,n);Pool p={r,l,batches,n,0,0,PTHREAD_MUTEX_INITIALIZER};pthread_t tid[16];unsigned started=0,want=catalog_workers<n?catalog_workers:n;
 for(unsigned w=1;w<want;++w)if(!pthread_create(&tid[started],NULL,catalog_worker,&p))++started;   /* fewer threads only slows it down */
 catalog_worker(&p);for(unsigned w=0;w<started;++w)pthread_join(tid[w],NULL);
 if(batches){wipe(batches,(size_t)l->count*sizeof(Batch));memory_free(batches);}
 return p.rc<0?p.rc:0;
}
static _Atomic(EpicLibraryPlaytime) playtime_hook;
void epic_library_set_playtime(EpicLibraryPlaytime h){atomic_store(&playtime_hook,h);}
int epic_library_refresh(const EpicLibraryRequest *r,EpicLibrary *l){
 if(!request_ok(r)||!library_ok(l))return EPIC_E_ARGUMENT;wipe(l->games,(size_t)l->capacity*sizeof(EpicGame));l->count=0;l->truncated=0;
 progress(EPIC_PROGRESS_ITEMS,0,0);int items=epic_library_items(r,l);int rc=items;
 uint64_t now=(uint64_t)time(NULL);
 if(items>=0){progress(EPIC_PROGRESS_ASSETS,0,0);rc=epic_library_assets(r,l);
  /* Incremental catalog: items known from the last sync reuse their stored answer (500+ games: minutes -> seconds). */
  if(rc>=0&&r->catalog_dir){unsigned reused=0;(void)epic_catalog_cache_apply(l,r->catalog_dir,now,&reused,r->locale);}
  if(rc>=0)rc=epic_library_catalog(r,l);
  if(rc>=0){for(unsigned i=0;i<l->count;++i)if((l->games[i].flags&EPIC_GAME_METADATA)&&!l->games[i].catalog_at)l->games[i].catalog_at=now;
   if(r->catalog_dir)(void)epic_catalog_cache_save(l,r->catalog_dir,r->locale);}}
 if(items>=0){EpicLibraryPlaytime h=atomic_load(&playtime_hook);if(h)h(EPIC_LIBRARY_PLAYTIME_FETCH,r,l);}   /* playtime: never fails the refresh */
 progress(EPIC_PROGRESS_NONE,0,0);return rc<0?rc:items;
}
int epic_library_entitlements(const EpicLibraryRequest *r,EpicEntitlements *e){
 if(!request_ok(r)||!account_valid(r->account_id)||!e||!e->items||!e->capacity)return EPIC_E_ARGUMENT;char path[160];int rc=0;
 for(unsigned page=0;;++page){
  if(page>=EPIC_LIBRARY_PAGES_MAX){rc=EPIC_E_PAGING;break;}
  snprintf(path,sizeof(path),"/entitlement/api/account/%s/entitlements?start=%u&count=%u",r->account_id,page*EPIC_ENTITLEMENT_PAGE,EPIC_ENTITLEMENT_PAGE);
  unsigned char *b;size_t n;int status;unsigned got=0;if((rc=get(r,EPIC_ENTITLEMENT_HOST,path,EPIC_JSON_MAX,&b,&n,&status)))break;
  rc=status==200?epic_parse_entitlements((const char *)b,n,e,&got):status_error(status);release(b,n);
  if(rc||got<EPIC_ENTITLEMENT_PAGE)break;
 }
 wipe(path,sizeof(path));return rc;
}
/* ---- registry ---- */
struct EpicRegistry {unsigned count,dirty;uint16_t slots[REG_SLOTS];char names[EPIC_REGISTRY_MAX][EPIC_NAME_MAX];};
static uint32_t fnv(const char *s){uint32_t h=2166136261u;while(*s){h^=(unsigned char)*s++;h*=16777619u;}return h;}
static unsigned slot(const EpicRegistry *g,const char *name){unsigned s=fnv(name)&(REG_SLOTS-1);while(g->slots[s]&&strcmp(g->names[g->slots[s]-1],name))s=(s+1)&(REG_SLOTS-1);return s;}
static uint32_t crc32(const unsigned char *p,size_t n){uint32_t c=0xFFFFFFFFu;while(n--){c^=*p++;for(unsigned k=0;k<8;++k)c=c&1?(c>>1)^0xEDB88320u:c>>1;}return ~c;}
static uint32_t le32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static void put32(unsigned char *p,uint32_t v){for(unsigned i=0;i<4;++i)p[i]=(unsigned char)(v>>(8*i));}
static int add(EpicRegistry *g,const char *name){unsigned s=slot(g,name);if(g->slots[s])return -1;if(g->count>=EPIC_REGISTRY_MAX)return -1;memcpy(g->names[g->count],name,strlen(name)+1);g->slots[s]=(uint16_t)++g->count;return 0;}
static int decode(EpicRegistry *g,const unsigned char *b,size_t n){
 if(n<16||memcmp(b,"EPID",4)||b[4]!=1||b[5]||b[6]||b[7]||crc32(b,n-4)!=le32(b+n-4))return -1;uint32_t count=le32(b+8);if(count>EPIC_REGISTRY_MAX)return -1;
 size_t at=12;char name[EPIC_NAME_MAX];
 for(uint32_t i=0;i<count;++i){if(at>=n-4)return -1;size_t len=b[at++];if(!len||len>=EPIC_NAME_MAX||len>n-4-at)return -1;memcpy(name,b+at,len);name[len]=0;at+=len;if(strlen(name)!=len||!epic_name_valid(name)||add(g,name))return -1;}
 return at==n-4?0:-1;
}
int epic_registry_load(const char *directory,EpicRegistry **out){
 if(!out){errno=EINVAL;return -1;}*out=NULL;EpicRegistry *g=memory_alloc(sizeof(*g));if(!g){errno=ENOMEM;return -1;}memset(g,0,sizeof(*g));
 unsigned char *b=memory_alloc(REG_FILE_MAX+1);PrivateStore s;size_t n=0;int rc=-1;
 if(!b)errno=ENOMEM;else if(!private_store_open(&s,directory,EPIC_REGISTRY_LOCK)){rc=private_store_read(&s,EPIC_REGISTRY_FILE,b,REG_FILE_MAX+1,&n);private_store_close(&s);
  if(rc==1)rc=0;else if(!rc&&decode(g,b,n)){rc=-1;errno=EINVAL;}}
 int error=errno;if(b){wipe(b,n);memory_free(b);}if(rc){wipe(g,sizeof(*g));memory_free(g);errno=error;return -1;}g->dirty=0;*out=g;return 0;
}
int epic_registry_save(EpicRegistry *g,const char *directory){
 if(!g){errno=EINVAL;return -1;}if(!g->dirty)return 0;unsigned char *b=memory_alloc(REG_FILE_MAX);if(!b){errno=ENOMEM;return -1;}
 memcpy(b,"EPID",4);b[4]=1;b[5]=b[6]=b[7]=0;put32(b+8,g->count);size_t at=12;
 for(unsigned i=0;i<g->count;++i){size_t len=strlen(g->names[i]);b[at++]=(unsigned char)len;memcpy(b+at,g->names[i],len);at+=len;}
 put32(b+at,crc32(b,at));at+=4;PrivateStore s;int rc=private_store_open(&s,directory,EPIC_REGISTRY_LOCK);if(!rc){rc=private_store_write(&s,EPIC_REGISTRY_FILE,b,at);private_store_close(&s);}
 int error=errno;wipe(b,at);memory_free(b);if(!rc)g->dirty=0;errno=error;return rc;
}
void epic_registry_free(EpicRegistry *g){if(!g)return;wipe(g,sizeof(*g));memory_free(g);}
unsigned epic_registry_count(const EpicRegistry *g){return g?g->count:0;}
uint32_t epic_registry_lookup(const EpicRegistry *g,const char *name){if(!g||!epic_name_valid(name))return 0;unsigned s=slot(g,name);return g->slots[s]?EPIC_GAME_ID(g->slots[s]):0;}
const char *epic_registry_name(const EpicRegistry *g,uint32_t id){uint32_t local=id&0x0fffffffu;if(!g||id>>28!=EPIC_PROVIDER||!local||local>g->count)return NULL;return g->names[local-1];}
int epic_registry_assign(EpicRegistry *g,const char *name,uint32_t *id){
 if(id)*id=0;if(!g||!epic_name_valid(name))return -1;uint32_t found=epic_registry_lookup(g,name);if(found){if(id)*id=found;return 0;}
 if(add(g,name))return -1;g->dirty=1;if(id)*id=EPIC_GAME_ID(g->count);return 1;
}
int epic_library_assign_ids(EpicLibrary *l,EpicRegistry *g){
 if(!library_ok(l)||!g)return -1;int fresh=0,failed=0;
 for(unsigned i=0;i<l->count;++i){int rc=epic_registry_assign(g,l->games[i].app_name,&l->games[i].id);if(rc<0)failed=1;else fresh+=rc;}
 EpicLibraryPlaytime h=atomic_load(&playtime_hook);if(h)h(EPIC_LIBRARY_PLAYTIME_IDS,NULL,l);return failed?-1:fresh;
}

/* ---- catalog cache (EPIC_CATALOG_FILE, private store): "PS5ECAT2", u32 count, u32 crc of the records, then per record
 * u32 flags (catalog part), u8 third_party, u64 catalog_at, and 12 strings (u16 length + bytes): namespace, catalog item,
 * main item, title, cover, hero, the EPIC_EXTRA_COUNT texts and the two descriptions (format 2, 2026-10-30). Titles, URLs
 * and descriptions are public catalog data. A "PS5ECAT1" file (no descriptions) is refused like a damaged one: the next
 * sync fetches the catalog again (as gog-catalog.bin version 2). ---- */
#define CAT_MAGIC "PS5ECAT3"   /* + the locale (u16 length + bytes) first in the checked region, 2026-11-02 */
#define CAT_MAGIC_V2 "PS5ECAT2"
#define CAT_LOCALE_MAX 16u
static int cat_put(unsigned char *b,size_t cap,size_t *at,const char *s){size_t n=strlen(s);if(n>0xffff||*at+2+n>cap)return -1;b[(*at)++]=(unsigned char)n;b[(*at)++]=(unsigned char)(n>>8);memcpy(b+*at,s,n);*at+=n;return 0;}
static int cat_get(const unsigned char *b,size_t size,size_t *at,char *out,size_t cap){if(*at+2>size)return -1;size_t n=(size_t)b[*at]|(size_t)b[*at+1]<<8;*at+=2;if(*at+n>size||n>=cap)return -1;memcpy(out,b+*at,n);out[n]=0;*at+=n;return 0;}
/* Validates a cache image and finds its records: *at = the first record, locale = the answers' locale. 0 ok, 1 an older format
 * (PS5ECAT1), -1 damaged (EBADMSG). */
static int cat_open(const unsigned char *b,size_t size,size_t *at,char locale[CAT_LOCALE_MAX]){
 if(size>=16&&size<=EPIC_CATALOG_FILE_MAX&&!memcmp(b,"PS5ECAT1",8))return 1;
 int v3=size>=16&&!memcmp(b,CAT_MAGIC,8),v2=size>=16&&!memcmp(b,CAT_MAGIC_V2,8);
 if(size<16||size>EPIC_CATALOG_FILE_MAX||(!v3&&!v2)||le32(b+12)!=crc32(b+16,size-16)){errno=EBADMSG;return -1;}
 *at=16;if(v2){snprintf(locale,CAT_LOCALE_MAX,"pl-PL");return 0;}   /* format 2: always fetched with pl-PL */
 if(cat_get(b,size,at,locale,CAT_LOCALE_MAX)||!locale_valid(locale)){errno=EBADMSG;return -1;}
 return 0;
}
static const char *cat_locale(const char *locale){return locale&&locale[0]?locale:"en-US";}
int epic_catalog_cache_save(const EpicLibrary *l,const char *dir,const char *locale){
 if(!library_ok(l)||!dir){errno=EINVAL;return -1;}
 if(!locale_valid(cat_locale(locale))){errno=EINVAL;return -1;}
 size_t total=16+2+strlen(cat_locale(locale));   /* the exact size (the file is up to 12 MiB, most libraries need far less) */
 for(unsigned i=0;i<l->count;++i){const EpicGame *g=l->games+i;if(!(g->flags&EPIC_GAME_METADATA))continue;total+=13+12*2+strlen(g->namespace_id)+strlen(g->catalog_item_id)+
  strlen(g->main_catalog_item_id)+strlen(g->title)+strlen(g->cover_url)+strlen(g->hero_url)+strlen(epic_game_description(l,g,0))+strlen(epic_game_description(l,g,1));
  for(int k=0;k<EPIC_EXTRA_COUNT;++k)total+=strlen(epic_game_extra(l,g,k));}
 if(total>EPIC_CATALOG_FILE_MAX){errno=EFBIG;return -1;}
 unsigned char *b=memory_alloc(total);if(!b){errno=ENOMEM;return -1;}size_t at=16;uint32_t n=0;int bad=cat_put(b,total,&at,cat_locale(locale));
 for(unsigned i=0;i<l->count&&!bad;++i){const EpicGame *g=l->games+i;if(!(g->flags&EPIC_GAME_METADATA))continue;
  if(at+13>total){bad=1;break;}put32(b+at,g->flags&(uint32_t)CATALOG_FLAGS);b[at+4]=g->third_party;for(unsigned k=0;k<8;++k)b[at+5+k]=(unsigned char)(g->catalog_at>>(8*k));at+=13;
  const char *v[9]={g->namespace_id,g->catalog_item_id,g->main_catalog_item_id,g->title,g->cover_url,g->hero_url,
   epic_game_extra(l,g,0),epic_game_extra(l,g,1),epic_game_extra(l,g,2)};
  for(int k=0;k<9&&!bad;++k)bad=cat_put(b,total,&at,v[k]);
  if(!bad)bad=cat_put(b,total,&at,epic_game_extra(l,g,3));
  if(!bad)bad=cat_put(b,total,&at,epic_game_description(l,g,0));
  if(!bad)bad=cat_put(b,total,&at,epic_game_description(l,g,1));
  ++n;}
 int rc=-1;
 if(!bad){memcpy(b,CAT_MAGIC,8);put32(b+8,n);put32(b+12,crc32(b+16,at-16));PrivateStore st;
  if(!private_store_open(&st,dir,EPIC_CATALOG_LOCK)){rc=private_store_write(&st,EPIC_CATALOG_FILE,b,at);private_store_close(&st);}}
 else errno=EFBIG;
 wipe(b,at);memory_free(b);return rc;
}
int epic_catalog_cache_locale(const char *dir,char *out,size_t capacity){
 if(out&&capacity)out[0]=0;if(!dir||!out||capacity<8){errno=EINVAL;return -1;}
 unsigned char *b=memory_alloc(EPIC_CATALOG_FILE_MAX+1);if(!b){errno=ENOMEM;return -1;}size_t size=0;PrivateStore st;int rc=-1;
 if(!private_store_open(&st,dir,EPIC_CATALOG_LOCK)){rc=private_store_read(&st,EPIC_CATALOG_FILE,b,EPIC_CATALOG_FILE_MAX+1,&size);private_store_close(&st);}
 if(rc){int e=errno;memory_free(b);errno=e;return rc<0?-1:1;}
 size_t at=0;char cached[CAT_LOCALE_MAX];int open_rc=cat_open(b,size,&at,cached);wipe(b,size);memory_free(b);
 if(open_rc)return open_rc;
 snprintf(out,capacity,"%s",cached);return 0;
}
int epic_catalog_cache_clear(const char *dir){
 if(!dir){errno=EINVAL;return -1;}PrivateStore st;if(private_store_open(&st,dir,EPIC_CATALOG_LOCK))return -1;
 int rc=private_store_remove(&st,EPIC_CATALOG_FILE);int e=errno;private_store_close(&st);errno=e;return rc&&errno!=ENOENT?-1:0;
}
int epic_catalog_cache_apply(EpicLibrary *l,const char *dir,uint64_t now,unsigned *applied,const char *locale){
 if(applied)*applied=0;if(!library_ok(l)||!dir){errno=EINVAL;return -1;}
 unsigned char *b=memory_alloc(EPIC_CATALOG_FILE_MAX+1);if(!b){errno=ENOMEM;return -1;}size_t size=0;PrivateStore st;int rc=-1;
 if(!private_store_open(&st,dir,EPIC_CATALOG_LOCK)){rc=private_store_read(&st,EPIC_CATALOG_FILE,b,EPIC_CATALOG_FILE_MAX+1,&size);private_store_close(&st);}
 if(rc){memory_free(b);return rc<0?-1:0;}   /* 1: no cache yet */
 size_t at=0;char cached[CAT_LOCALE_MAX];int open_rc=cat_open(b,size,&at,cached);
 if(open_rc){wipe(b,size);memory_free(b);if(open_rc>0)return 0;errno=EBADMSG;return -1;}
 if(strcmp(cached,cat_locale(locale))){wipe(b,size);memory_free(b);return 0;}   /* another language: the catalog is fetched again */
 uint32_t n=le32(b+8);unsigned used=0;char (*t)[EPIC_EXTRA_MAX]=memory_alloc(10*EPIC_EXTRA_MAX);char *ds=memory_alloc(EPIC_DESC_SHORT_MAX),*dl=memory_alloc(EPIC_DESC_LONG_MAX);
 if(!t||!ds||!dl){memory_free(t);memory_free(ds);memory_free(dl);wipe(b,size);memory_free(b);errno=ENOMEM;return -1;}
 for(uint32_t r=0;r<n;++r){
  if(at+13>size)break;uint32_t flags=le32(b+at);uint8_t tp=b[at+4];uint64_t when=0;for(unsigned k=0;k<8;++k)when|=(uint64_t)b[at+5+k]<<(8*k);at+=13;
  static const size_t caps[10]={EPIC_NAME_MAX,EPIC_NAME_MAX,EPIC_NAME_MAX,EPIC_TITLE_MAX,EPIC_IMAGE_URL_MAX,EPIC_IMAGE_URL_MAX,EPIC_EXTRA_MAX,EPIC_EXTRA_MAX,EPIC_EXTRA_MAX,EPIC_EXTRA_MAX};
  int bad=0;for(int k=0;k<10&&!bad;++k)bad=cat_get(b,size,&at,t[k],caps[k]);
  if(!bad)bad=cat_get(b,size,&at,ds,EPIC_DESC_SHORT_MAX)||cat_get(b,size,&at,dl,EPIC_DESC_LONG_MAX)||!html_text_valid(ds,strlen(ds))||!html_text_valid(dl,strlen(dl));if(bad)break;
  if(!when||when>now||now-when>EPIC_CATALOG_MAX_AGE_S||(flags&~(uint32_t)CATALOG_FLAGS))continue;   /* stale or foreign bits: fetched again */
  for(unsigned i=0;i<l->count;++i){EpicGame *g=l->games+i;
   if((g->flags&EPIC_GAME_METADATA)||strcmp(g->namespace_id,t[0])||strcmp(g->catalog_item_id,t[1]))continue;
   g->flags=(g->flags&~(uint32_t)CATALOG_FLAGS)|flags|EPIC_GAME_METADATA;g->third_party=tp;g->catalog_at=when;
   copy_name(g->main_catalog_item_id,t[2]);copy_title(g->title,t[3]);
   if(epic_image_url_valid(t[4]))memcpy(g->cover_url,t[4],strlen(t[4])+1);else g->cover_url[0]=0;
   if(epic_image_url_valid(t[5]))memcpy(g->hero_url,t[5],strlen(t[5])+1);else g->hero_url[0]=0;
   const char *v[EPIC_EXTRA_COUNT]={extra_text(t[6]),extra_text(t[7]),extra_text(t[8]),extra_text(t[9])};extra_store(l,g,v);desc_store(l,g,ds,dl);++used;}
 }
 wipe(t,10*EPIC_EXTRA_MAX);memory_free(t);wipe(ds,EPIC_DESC_SHORT_MAX);memory_free(ds);wipe(dl,EPIC_DESC_LONG_MAX);memory_free(dl);wipe(b,size);memory_free(b);if(applied)*applied=used;return 0;
}
int epic_catalog_cache_description(const char *dir,const char *ns,const char *cat,const char *locale,char *out,size_t cap,char *full,size_t fcap){
 if(out&&cap)out[0]=0;if(full&&fcap)full[0]=0;if(!dir||!epic_name_valid(ns)||!epic_name_valid(cat)||!out||cap<EPIC_DESC_SHORT_MAX||!full||fcap<EPIC_DESC_LONG_MAX){errno=EINVAL;return -1;}
 unsigned char *b=memory_alloc(EPIC_CATALOG_FILE_MAX+1);if(!b){errno=ENOMEM;return -1;}size_t size=0;PrivateStore st;int rc=-1;
 if(!private_store_open(&st,dir,EPIC_CATALOG_LOCK)){rc=private_store_read(&st,EPIC_CATALOG_FILE,b,EPIC_CATALOG_FILE_MAX+1,&size);private_store_close(&st);}
 if(rc){int e=errno;memory_free(b);errno=e;return rc<0?-1:1;}
 size_t at=0;char cached[CAT_LOCALE_MAX];int open_rc=cat_open(b,size,&at,cached);
 if(open_rc){wipe(b,size);memory_free(b);if(open_rc>0)return 1;errno=EBADMSG;return -1;}
 if(strcmp(cached,cat_locale(locale))){wipe(b,size);memory_free(b);return 3;}
 uint32_t n=le32(b+8);int found=0,bad=0;char key[2][EPIC_NAME_MAX];char *skip=memory_alloc(EPIC_DESC_LONG_MAX);
 if(!skip){wipe(b,size);memory_free(b);errno=ENOMEM;return -1;}
 static const size_t caps[12]={EPIC_NAME_MAX,EPIC_NAME_MAX,EPIC_NAME_MAX,EPIC_TITLE_MAX,EPIC_IMAGE_URL_MAX,EPIC_IMAGE_URL_MAX,EPIC_EXTRA_MAX,EPIC_EXTRA_MAX,EPIC_EXTRA_MAX,EPIC_EXTRA_MAX,EPIC_DESC_SHORT_MAX,EPIC_DESC_LONG_MAX};
 for(uint32_t r=0;r<n&&!found&&!bad;++r){
  if(at+13>size){bad=1;break;}at+=13;
  for(int k=0;k<12&&!bad;++k){char *dst=k<2?key[k]:found&&k==10?out:found&&k==11?full:skip;bad=cat_get(b,size,&at,dst,caps[k]);
   if(!bad&&k==1&&!strcmp(key[0],ns)&&!strcmp(key[1],cat))found=1;}}
 wipe(skip,EPIC_DESC_LONG_MAX);memory_free(skip);wipe(b,size);memory_free(b);
 if(bad||(found&&(!html_text_valid(out,strlen(out))||!html_text_valid(full,strlen(full))))){out[0]=0;full[0]=0;errno=EBADMSG;return -1;}
 return found?0:2;
}
