/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(library): SteamGridDB API v2 client for custom portrait covers | Klient API v2 SteamGridDB dla własnych okładek pionowych */
#include "steamgriddb.h"
#include "steam_transport.h"
#include "memory_budget.h"
#include "private_store.h"
#include "game_id.h"
#include "../third_party/cjson/cJSON.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#define API_HOST "www.steamgriddb.com"
#define CDN_ORIGIN "https://cdn2.steamgriddb.com"
#define CDN_HOST "cdn2.steamgriddb.com"
#define LISTING_QUERY "?dimensions=600x900,342x482,660x930&types=static&mimes=image/png,image/jpeg&nsfw=false&humor=false"
#define RECORD_SIZE (8u+SGDB_KEY_MAX+4u)
static void wipe(void *data,size_t size){volatile unsigned char *p=data;while(size--)*p++=0;}
static int alnum(char c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9');}
static int hex(char c){return (c>='0'&&c<='9')||(c>='a'&&c<='f');}
int sgdb_key_valid(const char *key){if(!key)return 0;size_t n=0;while(n<=SGDB_KEY_MAX&&key[n]){if(!alnum(key[n]))return 0;++n;}return n>=SGDB_KEY_MIN&&n<=SGDB_KEY_MAX;}
int sgdb_url_valid(const char *url,int thumb){
 if(!url)return 0;size_t n=0;while(n<SGDB_URL_MAX&&url[n])++n;if(n>=SGDB_URL_MAX)return 0;
 const char *prefix=thumb?CDN_ORIGIN "/thumb/":CDN_ORIGIN "/grid/";size_t k=strlen(prefix);if(strncmp(url,prefix,k))return 0;
 const char *p=url+k;for(unsigned i=0;i<32;++i)if(!hex(p[i]))return 0;p+=32;
 return !strcmp(p,".png")||!strcmp(p,".jpg")||(!thumb&&!strcmp(p,".jpeg"));
}
static const cJSON *item(const cJSON *o,const char *k){return cJSON_GetObjectItemCaseSensitive(o,k);}
static int integer(const cJSON *o,const char *k,double lo,double hi,uint32_t *v){const cJSON *x=item(o,k);if(!cJSON_IsNumber(x))return 0;double d=x->valuedouble;if(!(d>=lo&&d<=hi))return 0;uint32_t u=(uint32_t)d;if((double)u!=d)return 0;*v=u;return 1;}
static const char *text(const cJSON *o,const char *k){const cJSON *x=item(o,k);return cJSON_IsString(x)?x->valuestring:NULL;}
static int grid(const cJSON *e,SgdbGrid *g){
 uint32_t id,w,h;const char *mime,*url,*thumb;const cJSON *animated=item(e,"animated");
 if(!cJSON_IsObject(e)||!integer(e,"id",1,4294967295.0,&id)||!integer(e,"width",100,4000,&w)||!integer(e,"height",100,4000,&h)||h<w)return 0;
 if(!cJSON_IsFalse(item(e,"nsfw"))||!cJSON_IsFalse(item(e,"humor"))||!cJSON_IsFalse(item(e,"epilepsy"))||(animated&&!cJSON_IsFalse(animated)))return 0;
 if(!(mime=text(e,"mime"))||!(url=text(e,"url"))||!(thumb=text(e,"thumb"))||!sgdb_url_valid(url,0)||!sgdb_url_valid(thumb,1))return 0;
 int png=!strcmp(mime,"image/png");if(!png&&strcmp(mime,"image/jpeg"))return 0;if(png!=!strcmp(strrchr(url,'.'),".png"))return 0;
 const cJSON *sc=item(e,"score");double score=cJSON_IsNumber(sc)?sc->valuedouble:0.0;score=score!=score?0.0:score<-1e6?-1e6:score>1e6?1e6:score;
 memset(g,0,sizeof(*g));g->id=id;g->score=(int32_t)score;g->width=(uint16_t)w;g->height=(uint16_t)h;g->png=(uint8_t)png;memcpy(g->url,url,strlen(url)+1);memcpy(g->thumb,thumb,strlen(thumb)+1);return 1;
}
int sgdb_parse_grids(const char *json,size_t size,SgdbGrid *out,unsigned capacity,unsigned *count){
 if(count)*count=0;if(!json||!count||(capacity&&!out)||!size||size>SGDB_JSON_MAX)return SGDB_E_RESPONSE;
 const char *end=NULL;cJSON *root=cJSON_ParseWithLengthOpts(json,size,&end,0);if(!root)return SGDB_E_RESPONSE;int rc=SGDB_E_RESPONSE;
 for(const char *p=end;p&&p<json+size;++p)if(*p!=' '&&*p!='\t'&&*p!='\r'&&*p!='\n'){end=NULL;break;}
 const cJSON *data=item(root,"data");
 if(end&&cJSON_IsObject(root)&&cJSON_IsTrue(item(root,"success"))&&cJSON_IsArray(data)){
  unsigned n=0,cap=capacity<SGDB_GRIDS_MAX?capacity:SGDB_GRIDS_MAX;const cJSON *e;
  cJSON_ArrayForEach(e,data){if(n>=cap)break;SgdbGrid g;if(!grid(e,&g))continue;int duplicate=0;for(unsigned i=0;i<n;++i)duplicate|=out[i].id==g.id;if(!duplicate)out[n++]=g;}
  *count=n;rc=0;
 }
 cJSON_Delete(root);return rc;
}
/* One API GET with the key (Bearer header wiped after use). rate: NULL = the Steam listing's mapping (429 -> SGDB_E_RESPONSE). */
static int api_get(const char *key,const char *path,size_t limit,atomic_int *cancel,unsigned char **body,size_t *size,int *status,unsigned *rate){
 atomic_int local;atomic_init(&local,0);char auth[32+SGDB_KEY_MAX];int a=snprintf(auth,sizeof(auth),"Authorization: Bearer %s\r\n",key);
 int rc=a<0||(size_t)a>=sizeof(auth)?STEAM_IO_LIMIT:steam_http_get_retry(API_HOST,path,"application/json",auth,limit,cancel?cancel:&local,body,size,status,rate);
 wipe(auth,sizeof(auth));return rc;
}
static int listing(const char *key,const char *path,SgdbGrid *out,unsigned capacity,unsigned *count,unsigned *rate,atomic_int *cancel){
 unsigned char *body=NULL;size_t size=0;int status=0,rc=api_get(key,path,SGDB_JSON_MAX,cancel,&body,&size,&status,rate);
 if(!rc)rc=status==200?sgdb_parse_grids((const char *)body,size,out,capacity,count):status==401||status==403?SGDB_E_KEY:status==404?0:status==429&&rate?SGDB_E_RATE:SGDB_E_RESPONSE;
 memory_free(body);return rc;
}
int sgdb_grids(const char *key,uint32_t appid,SgdbGrid *out,unsigned capacity,unsigned *count,atomic_int *cancel){
 if(count)*count=0;if(!count||(capacity&&!out)||!game_id_steam_appid(appid))return STEAM_IO_PROTOCOL;   /* by Steam AppID only (game_id.h) */if(!sgdb_key_valid(key))return SGDB_E_KEY;
 char path[160];int n=snprintf(path,sizeof(path),"/api/v2/grids/steam/%u" LISTING_QUERY,(unsigned)appid);
 return n<0||(size_t)n>=sizeof(path)?STEAM_IO_LIMIT:listing(key,path,out,capacity,count,NULL,cancel);
}
int sgdb_grids_game(const char *key,uint32_t game,SgdbGrid *out,unsigned capacity,unsigned *count,unsigned *retry_after,atomic_int *cancel){
 unsigned rate=0;if(retry_after)*retry_after=0;if(count)*count=0;if(!count||(capacity&&!out)||!game)return STEAM_IO_PROTOCOL;if(!sgdb_key_valid(key))return SGDB_E_KEY;
 char path[160];int n=snprintf(path,sizeof(path),"/api/v2/grids/game/%u" LISTING_QUERY,(unsigned)game);
 int rc=n<0||(size_t)n>=sizeof(path)?STEAM_IO_LIMIT:listing(key,path,out,capacity,count,&rate,cancel);if(retry_after)*retry_after=rate;return rc;
}
/* Name of a search result: control bytes become spaces, cut on a UTF-8 boundary below SGDB_NAME_MAX. */
static void name_copy(char *out,const char *in){
 size_t n=0;while(in[n]&&n<SGDB_NAME_MAX-1)++n;if(in[n])while(n&&((unsigned char)in[n]&0xC0)==0x80)--n;
 for(size_t i=0;i<n;++i)out[i]=(unsigned char)in[i]<0x20||in[i]==0x7f?' ':in[i];out[n]=0;
}
int sgdb_parse_search(const char *json,size_t size,SgdbGame *out,unsigned capacity,unsigned *count){
 if(count)*count=0;if(!json||!count||(capacity&&!out)||!size||size>SGDB_SEARCH_MAX)return SGDB_E_RESPONSE;
 const char *end=NULL;cJSON *root=cJSON_ParseWithLengthOpts(json,size,&end,0);if(!root)return SGDB_E_RESPONSE;int rc=SGDB_E_RESPONSE;
 for(const char *p=end;p&&p<json+size;++p)if(*p!=' '&&*p!='\t'&&*p!='\r'&&*p!='\n'){end=NULL;break;}
 const cJSON *data=item(root,"data");
 if(end&&cJSON_IsObject(root)&&cJSON_IsTrue(item(root,"success"))&&cJSON_IsArray(data)){
  unsigned n=0,cap=capacity<SGDB_GAMES_MAX?capacity:SGDB_GAMES_MAX;const cJSON *e;
  cJSON_ArrayForEach(e,data){if(n>=cap)break;uint32_t id;const char *name;if(!cJSON_IsObject(e)||!integer(e,"id",1,4294967295.0,&id)||!(name=text(e,"name"))||!name[0])continue;
   int duplicate=0;for(unsigned i=0;i<n;++i)duplicate|=out[i].id==id;if(duplicate)continue;memset(&out[n],0,sizeof(out[n]));out[n].id=id;name_copy(out[n].name,name);++n;}
  *count=n;rc=0;
 }
 cJSON_Delete(root);return rc;
}
static int unreserved(unsigned char c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='.'||c=='_'||c=='~';}
int sgdb_search(const char *key,const char *query,SgdbGame *out,unsigned capacity,unsigned *count,unsigned *retry_after,atomic_int *cancel){
 unsigned rate=0;if(retry_after)*retry_after=0;if(count)*count=0;if(!count||(capacity&&!out)||!query)return STEAM_IO_PROTOCOL;
 while(*query==' ')++query;size_t n=strlen(query);while(n&&query[n-1]==' ')--n;
 if(!n||n>SGDB_QUERY_MAX)return STEAM_IO_PROTOCOL;for(size_t i=0;i<n;++i)if((unsigned char)query[i]<0x20||query[i]==0x7f)return STEAM_IO_PROTOCOL;
 if(!sgdb_key_valid(key))return SGDB_E_KEY;
 static const char digits[]="0123456789ABCDEF";char path[48+3*SGDB_QUERY_MAX];size_t at=(size_t)snprintf(path,sizeof(path),"/api/v2/search/autocomplete/");
 for(size_t i=0;i<n;++i){unsigned char c=(unsigned char)query[i];if(unreserved(c))path[at++]=(char)c;else{path[at++]='%';path[at++]=digits[c>>4];path[at++]=digits[c&15];}}path[at]=0;
 unsigned char *body=NULL;size_t size=0;int status=0,rc=api_get(key,path,SGDB_SEARCH_MAX,cancel,&body,&size,&status,&rate);
 if(!rc)rc=status==200?sgdb_parse_search((const char *)body,size,out,capacity,count):status==401||status==403?SGDB_E_KEY:status==404?0:status==429?SGDB_E_RATE:SGDB_E_RESPONSE;
 memory_free(body);wipe(path,sizeof(path));if(retry_after)*retry_after=rate;return rc;
}
static uint32_t be32(const unsigned char *p){return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3];}
/* JPEG or PNG signature; a PNG must reach IDAT through well-formed chunks without an acTL (APNG) chunk. */
static int still_image(const unsigned char *p,size_t n){
 static const unsigned char png[8]={0x89,'P','N','G',13,10,26,10};
 if(n>=3&&p[0]==0xFF&&p[1]==0xD8&&p[2]==0xFF)return 1;if(n<8||memcmp(p,png,8))return 0;
 for(size_t at=8;;){if(n-at<8)return 0;size_t len=be32(p+at);const unsigned char *type=p+at+4;if(!memcmp(type,"acTL",4))return 0;if(!memcmp(type,"IDAT",4))return 1;if(len>n-at-8||n-at-8-len<4)return 0;at+=8+len+4;}
}
int sgdb_fetch(const char *url,size_t limit,atomic_int *cancel,unsigned char **body,size_t *size){
 if(body)*body=NULL;if(size)*size=0;if(!body||!size||!limit||limit>SGDB_IMAGE_MAX||!(sgdb_url_valid(url,0)||sgdb_url_valid(url,1)))return STEAM_IO_PROTOCOL;
 atomic_int local;atomic_init(&local,0);unsigned char *data=NULL;size_t used=0;int status=0;
 int rc=steam_http_get_headers(CDN_HOST,url+strlen(CDN_ORIGIN),"image/jpeg, image/png",NULL,limit,cancel?cancel:&local,&data,&used,&status);
 if(!rc){if(status==404||status==410)rc=STEAM_IO_NOT_FOUND;else if(status!=200)rc=status==429||status>=500?STEAM_IO_ERROR:STEAM_IO_PROTOCOL;else if(!still_image(data,used))rc=STEAM_IO_PROTOCOL;else{*body=data;*size=used;data=NULL;}}
 memory_free(data);return rc;
}
static uint32_t record_crc(const unsigned char *p,size_t n){uint32_t c=0xFFFFFFFFu;while(n--){c^=*p++;for(unsigned k=0;k<8;++k)c=c&1?(c>>1)^0xEDB88320u:c>>1;}return ~c;}
int sgdb_key_load(const char *directory,char key[SGDB_KEY_MAX+1]){
 if(!key){errno=EINVAL;return -1;}wipe(key,SGDB_KEY_MAX+1);PrivateStore s;if(private_store_open(&s,directory,SGDB_KEY_LOCK))return -1;
 unsigned char r[RECORD_SIZE];size_t n=0;int rc=private_store_read(&s,SGDB_KEY_FILE,r,sizeof(r),&n);
 if(!rc){unsigned len=r[5],ok=n==RECORD_SIZE&&!memcmp(r,"SGDK",4)&&r[4]==1&&len>=SGDB_KEY_MIN&&len<=SGDB_KEY_MAX&&!r[6]&&!r[7];
  for(unsigned i=len;ok&&i<SGDB_KEY_MAX;++i)ok=!r[8+i];
  if(ok){uint32_t crc=record_crc(r,8u+SGDB_KEY_MAX),want=(uint32_t)r[RECORD_SIZE-4]|(uint32_t)r[RECORD_SIZE-3]<<8|(uint32_t)r[RECORD_SIZE-2]<<16|(uint32_t)r[RECORD_SIZE-1]<<24;ok=crc==want;}
  if(ok){memcpy(key,r+8,len);key[len]=0;ok=sgdb_key_valid(key);}
  if(!ok){wipe(key,SGDB_KEY_MAX+1);errno=EINVAL;rc=-1;}}
 int error=errno;wipe(r,sizeof(r));private_store_close(&s);errno=error;return rc;
}
int sgdb_key_save(const char *directory,const char *key){
 if(!sgdb_key_valid(key)){errno=EINVAL;return -1;}size_t len=strlen(key);unsigned char r[RECORD_SIZE];memset(r,0,sizeof(r));
 memcpy(r,"SGDK",4);r[4]=1;r[5]=(unsigned char)len;memcpy(r+8,key,len);uint32_t crc=record_crc(r,8u+SGDB_KEY_MAX);for(unsigned i=0;i<4;++i)r[RECORD_SIZE-4+i]=(unsigned char)(crc>>(8*i));
 PrivateStore s;int rc=private_store_open(&s,directory,SGDB_KEY_LOCK);if(!rc){rc=private_store_write(&s,SGDB_KEY_FILE,r,sizeof(r));private_store_close(&s);}
 int error=errno;wipe(r,sizeof(r));errno=error;return rc;
}
int sgdb_key_remove(const char *directory){PrivateStore s;if(private_store_open(&s,directory,SGDB_KEY_LOCK))return -1;int rc=private_store_remove(&s,SGDB_KEY_FILE);private_store_close(&s);return rc;}
