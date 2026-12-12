/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(gog): GOG content-system v2 parsers (builds, depots, manifests) | Parsery content-system v2 GOG (buildy, depoty, manifesty)
 * GOG content-system v2 parsers (GOG_DESIGN §3.1-3.3). Field meanings from the public descriptions in
 * gogapidocs galaxy.rst and the behaviour of gogdl (dl/objects/v2.py, dl/managers/v2.py) and Heroic (types/gog.ts);
 * no code was copied. */
#include "gog_manifest.h"
#include "memory_budget.h"
#include "storage_targets.h"
#include "gog_json.h"
#define MINIZ_NO_ARCHIVE_APIS
#define MINIZ_NO_DEFLATE_APIS
#define MINIZ_NO_ZLIB_APIS
#define MINIZ_NO_STDIO
#include "../third_party/miniz/miniz_tinfl.h"   /* tinfl itself is compiled once, in steam_inflate.c */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
static void wipe(void *data,size_t size){volatile unsigned char *p=data;while(size--)*p++=0;}
#define JGET(o,k) (cJSON_IsObject(o)?cJSON_GetObjectItemCaseSensitive(o,k):NULL)
static const char *jtext(const cJSON *o,const char *k){const cJSON *v=JGET(o,k);return cJSON_IsString(v)?v->valuestring:NULL;}
static int hexv(char c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;}
/* 32 hex digits -> 16 bytes; 0 ok. */
static int md5_hex(const char *s,unsigned char out[16]){if(!s||strlen(s)!=32)return -1;for(unsigned i=0;i<16;++i){int a=hexv(s[2*i]),b=hexv(s[2*i+1]);if(a<0||b<0)return -1;out[i]=(unsigned char)(a*16+b);}return 0;}
/* Non-negative JSON integer <= max. */
static int jint(const cJSON *v,uint64_t max,uint64_t *out){if(!cJSON_IsNumber(v))return -1;double d=v->valuedouble;if(d!=d||d<0||d>(double)max||d>9007199254740991.0||d!=(double)(uint64_t)d)return -1;*out=(uint64_t)d;return 0;}
/* Product id: decimal string (no leading zero, <= 20 digits) or JSON integer. */
static int product(const cJSON *v,uint64_t *out){
 *out=0;if(cJSON_IsNumber(v))return jint(v,UINT64_MAX,out)||!*out?-1:0;if(!cJSON_IsString(v))return -1;const char *s=v->valuestring;if(s[0]<'1'||s[0]>'9')return -1;
 uint64_t r=0;for(size_t i=0;s[i];++i){if(i>=20||s[i]<'0'||s[i]>'9')return -1;uint64_t d=(uint64_t)(s[i]-'0');if(r>(UINT64_MAX-d)/10)return -1;r=r*10+d;}*out=r;return 0;
}
static int digits(const char *s,size_t max){if(!s||s[0]<'1'||s[0]>'9')return 0;size_t n=0;for(;s[n];++n)if(n>=max||s[n]<'0'||s[n]>'9')return 0;return 1;}
static int charset(const char *s,size_t max,const char *extra){if(!s||!*s)return 0;size_t n=0;for(;s[n];++n){char c=s[n];if(n>=max||!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||(c&&strchr(extra,c))))return 0;}return 1;}
/* Parse into the budget-backed, wiping gog_json tree; *oom = 1 when the budget refused it (GOG_MANIFEST_E_ALLOC). */
static cJSON *parse_json(const unsigned char *b,size_t n,int *oom){return gog_json_parse((const char *)b,n,oom);}

/* ---- zlib or plain JSON ---- */
int gog_inflate_json(const unsigned char *body,size_t size,size_t limit,unsigned char **out,size_t *out_size){
 if(out)*out=NULL;if(out_size)*out_size=0;if(!body||!size||!out||!out_size||!limit)return GOG_MANIFEST_E_ARGS;
 size_t lead=0;while(lead<size&&(body[lead]==' '||body[lead]=='\t'||body[lead]=='\r'||body[lead]=='\n'))++lead;
 if(lead<size&&body[lead]=='{'){if(size>limit)return GOG_MANIFEST_E_LIMIT;unsigned char *b=memory_alloc(size+1);if(!b)return GOG_MANIFEST_E_ALLOC;memcpy(b,body,size);b[size]=0;*out=b;*out_size=size;return 0;}
 if(body[0]!=0x78)return GOG_MANIFEST_E_INFLATE;
 size_t cap=size*4<65536?65536:size*4;if(cap>limit)cap=limit;unsigned char *b=memory_alloc(cap+1);if(!b)return GOG_MANIFEST_E_ALLOC;
 tinfl_decompressor *st=memory_alloc(sizeof(*st));if(!st){memory_free(b);return GOG_MANIFEST_E_ALLOC;}tinfl_init(st);size_t in_at=0,used=0;int rc=0;
 for(;;){
  size_t in_n=size-in_at,out_n=cap-used;
  tinfl_status s=tinfl_decompress(st,body+in_at,&in_n,b,b+used,&out_n,TINFL_FLAG_PARSE_ZLIB_HEADER|TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
  in_at+=in_n;used+=out_n;
  if(s==TINFL_STATUS_DONE){if(in_at!=size)rc=GOG_MANIFEST_E_INFLATE;break;}
  if(s!=TINFL_STATUS_HAS_MORE_OUTPUT){rc=GOG_MANIFEST_E_INFLATE;break;}
  if(cap>=limit){rc=GOG_MANIFEST_E_LIMIT;break;}
  size_t next=cap*2>limit?limit:cap*2;unsigned char *g=memory_alloc(next+1);if(!g){rc=GOG_MANIFEST_E_ALLOC;break;}memcpy(g,b,used);wipe(b,cap+1);memory_free(b);b=g;cap=next;
 }
 memory_free(st);if(rc){wipe(b,cap+1);memory_free(b);return rc;}b[used]=0;*out=b;*out_size=used;return 0;
}
int gog_galaxy_path(const char *h,char *out,size_t cap){
 unsigned char tmp[16];if(!out||!cap)return -1;out[0]=0;if(md5_hex(h,tmp))return -1;for(unsigned i=0;i<32;++i)if(h[i]>='A'&&h[i]<='F')return -1;
 int n=snprintf(out,cap,"%.2s/%.2s/%s",h,h+2,h);if(n<0||(size_t)n>=cap){out[0]=0;return -1;}return n;
}

/* ---- builds ---- */
/* https link on *.gog.com or *.gcdn.co, printable path without spaces, '#' or '\'. */
static int link_ok(const char *u){
 if(!u||strncmp(u,"https://",8)||strlen(u)>=GOG_LINK_MAX)return 0;const char *h=u+8,*e=h;while(*e&&*e!='/')++e;size_t hn=(size_t)(e-h);if(!hn||*e!='/')return 0;
 for(const char *p=h;p<e;++p)if(!((*p>='a'&&*p<='z')||(*p>='0'&&*p<='9')||*p=='.'||*p=='-'))return 0;
 if(!((hn>8&&!memcmp(e-8,".gog.com",8))||(hn>8&&!memcmp(e-8,".gcdn.co",8))))return 0;
 for(const char *p=e;*p;++p)if((unsigned char)*p<33||(unsigned char)*p>126||*p=='#'||*p=='\\')return 0;return !strstr(e,"/../");
}
int gog_parse_builds(const char *json,size_t size,GogBuild *out,unsigned *total){
 if(total)*total=0;if(!out)return GOG_MANIFEST_E_ARGS;memset(out,0,sizeof(*out));if(!json||!size)return GOG_MANIFEST_E_ARGS;if(size>GOG_BUILDS_MAX)return GOG_MANIFEST_E_LIMIT;
 int oom=0;cJSON *root=parse_json((const unsigned char *)json,size,&oom);const cJSON *items=JGET(root,"items"),*it;int rc=oom?GOG_MANIFEST_E_ALLOC:GOG_MANIFEST_E_JSON;
 if(!cJSON_IsArray(items))goto done;if(total)*total=(unsigned)cJSON_GetArraySize(items);rc=GOG_MANIFEST_E_NO_BUILD;
 cJSON_ArrayForEach(it,items){
  const cJSON *branch=JGET(it,"branch");if(!cJSON_IsObject(it)||(branch&&!cJSON_IsNull(branch)))continue;
  uint64_t gen=0;const char *id=jtext(it,"build_id"),*link=jtext(it,"link"),*name=jtext(it,"version_name");rc=GOG_MANIFEST_E_FORMAT;
  if(jint(JGET(it,"generation"),1000,&gen)||!link_ok(link))break;
  if(id){if(!digits(id,20))break;memcpy(out->build_id,id,strlen(id)+1);}
  if(JGET(it,"legacy_build_id")&&jint(JGET(it,"legacy_build_id"),UINT64_MAX,&out->legacy_build_id))break;
  if(!id&&!out->legacy_build_id)break;
  memcpy(out->link,link,strlen(link)+1);if(name&&strlen(name)<GOG_VERSION_NAME_MAX){size_t k=0;while(name[k]&&(unsigned char)name[k]>=32&&(unsigned char)name[k]<127)++k;if(!name[k])memcpy(out->version_name,name,k+1);}
  out->generation=(int)gen;rc=gen==1||gen==2?0:GOG_MANIFEST_E_GENERATION;break;
 }
 done:cJSON_Delete(root);if(rc&&rc!=GOG_MANIFEST_E_GENERATION)memset(out,0,sizeof(*out));return rc;
}

/* ---- meta v2 ---- */
void gog_meta_free(GogMeta *m){if(!m)return;if(m->depots){wipe(m->depots,(size_t)GOG_DEPOTS_MAX*sizeof(GogDepot));memory_free(m->depots);}wipe(m,sizeof(*m));}
static int depot_parse(const cJSON *d,GogDepot *o){
 const char *man=jtext(d,"manifest");unsigned char tmp[16];const cJSON *langs=JGET(d,"languages"),*bits=JGET(d,"osBitness"),*x;
 if(!cJSON_IsObject(d)||md5_hex(man,tmp)||jint(JGET(d,"size"),UINT64_MAX,&o->size)||(JGET(d,"compressedSize")&&jint(JGET(d,"compressedSize"),UINT64_MAX,&o->compressed_size))||product(JGET(d,"productId"),&o->product)||!cJSON_IsArray(langs))return GOG_MANIFEST_E_FORMAT;
 for(unsigned i=0;i<32;++i)o->manifest[i]=(char)(man[i]>='A'&&man[i]<='F'?man[i]-'A'+'a':man[i]);o->manifest[32]=0;
 cJSON_ArrayForEach(x,langs){if(!cJSON_IsString(x)||!charset(x->valuestring,GOG_LANGUAGE_MAX-1,"-*"))return GOG_MANIFEST_E_FORMAT;if(o->language_count>=GOG_DEPOT_LANGUAGES_MAX)return GOG_MANIFEST_E_LIMIT;
  memcpy(o->languages[o->language_count++],x->valuestring,strlen(x->valuestring)+1);}
 if(bits&&!cJSON_IsNull(bits)){if(!cJSON_IsArray(bits))return GOG_MANIFEST_E_FORMAT;cJSON_ArrayForEach(x,bits){const char *b=cJSON_IsString(x)?x->valuestring:NULL;if(b&&!strcmp(b,"32"))o->bitness|=GOG_BITNESS_32;else if(b&&!strcmp(b,"64"))o->bitness|=GOG_BITNESS_64;else return GOG_MANIFEST_E_FORMAT;}}
 const cJSON *g=JGET(d,"isGogDepot");if(g&&!cJSON_IsBool(g))return GOG_MANIFEST_E_FORMAT;o->gog_depot=cJSON_IsTrue(g);return 0;
}
int gog_parse_meta(const unsigned char *body,size_t size,GogMeta *m){
 if(!m)return GOG_MANIFEST_E_ARGS;memset(m,0,sizeof(*m));if(!body||!size)return GOG_MANIFEST_E_ARGS;if(size>GOG_META_COMPRESSED_MAX)return GOG_MANIFEST_E_LIMIT;
 unsigned char *text=NULL;size_t n=0;int rc=gog_inflate_json(body,size,GOG_META_MAX,&text,&n);if(rc)return rc;
 int oom=0;cJSON *root=parse_json(text,n,&oom);wipe(text,n);memory_free(text);rc=oom?GOG_MANIFEST_E_ALLOC:GOG_MANIFEST_E_JSON;const cJSON *depots=JGET(root,"depots"),*d,*x;uint64_t ver=0;
 if(!cJSON_IsObject(root)||!cJSON_IsArray(depots))goto done;
 if(jint(JGET(root,"version"),1000,&ver)||ver!=2){rc=GOG_MANIFEST_E_VERSION;goto done;}rc=GOG_MANIFEST_E_FORMAT;
 if(product(JGET(root,"baseProductId"),&m->base_product))goto done;
 const char *s=jtext(root,"buildId");if(s){if(!digits(s,20))goto done;memcpy(m->build_id,s,strlen(s)+1);}
 if((s=jtext(root,"installDirectory"))&&strlen(s)<GOG_INSTALL_DIR_MAX&&!storage_name_component_check(s,strlen(s)))memcpy(m->install_directory,s,strlen(s)+1);
 if((s=jtext(root,"clientId"))){if(!charset(s,GOG_META_CLIENT_MAX,""))goto done;memcpy(m->client_id,s,strlen(s)+1);}
 if((s=jtext(root,"clientSecret"))){if(!charset(s,GOG_META_CLIENT_MAX,""))goto done;memcpy(m->client_secret,s,strlen(s)+1);}
 m->script_interpreter=cJSON_IsTrue(JGET(root,"scriptInterpreter"));
 cJSON_ArrayForEach(x,JGET(root,"dependencies")){if(!cJSON_IsString(x)||!charset(x->valuestring,GOG_DEPENDENCY_MAX-1,"_.-"))goto done;if(m->dependency_count>=GOG_DEPENDENCIES_MAX){rc=GOG_MANIFEST_E_LIMIT;goto done;}
  memcpy(m->dependencies[m->dependency_count++],x->valuestring,strlen(x->valuestring)+1);}
 if(cJSON_GetArraySize(depots)>(int)GOG_DEPOTS_MAX){rc=GOG_MANIFEST_E_LIMIT;goto done;}
 if(!(m->depots=memory_calloc(GOG_DEPOTS_MAX,sizeof(GogDepot)))){rc=GOG_MANIFEST_E_ALLOC;goto done;}
 cJSON_ArrayForEach(d,depots){if((rc=depot_parse(d,&m->depots[m->depot_count])))goto done;++m->depot_count;}
 rc=m->depot_count?0:GOG_MANIFEST_E_FORMAT;
 done:cJSON_Delete(root);if(rc)gog_meta_free(m);return rc;
}
/* Depot languages come as "en-US", "en" or an English name ("English"; older builds): one primary subtag each
 * (PS5 trial 2026-10-29: a build with only "en" fell back to its first language, Spanish). */
static const struct {const char *name,*primary;} LANG_NAMES[]={{"english","en"},{"polish","pl"},{"german","de"},{"deutsch","de"},
 {"french","fr"},{"spanish","es"},{"italian","it"},{"russian","ru"},{"portuguese","pt"},{"brazilian","pt"},{"japanese","ja"},
 {"korean","ko"},{"chinese","zh"},{"czech","cs"},{"hungarian","hu"},{"turkish","tr"},{"dutch","nl"},{"swedish","sv"},{"danish","da"},
 {"finnish","fi"},{"norwegian","nb"},{"ukrainian","uk"},{"romanian","ro"},{"greek","el"},{"thai","th"},{"arabic","ar"}};
static void lang_primary(const char *l,char out[8]){
 for(size_t i=0;i<sizeof(LANG_NAMES)/sizeof(LANG_NAMES[0]);++i)if(!strcasecmp(l,LANG_NAMES[i].name)){snprintf(out,8,"%s",LANG_NAMES[i].primary);return;}
 size_t n=0;while(l[n]&&l[n]!='-'&&l[n]!='_'&&n<7){out[n]=(char)(l[n]>='A'&&l[n]<='Z'?l[n]+32:l[n]);++n;}out[n]=0;
 if(!strcmp(out,"no"))snprintf(out,8,"nb");
}
static int lang_region(const char *l){return strchr(l,'-')||strchr(l,'_');}
/* 2 the same spelling, 1 the same language (one side without a region: "en" ~ "en-US" ~ "English"), 0 other. */
static int lang_rank(const char *l,const char *want){
 if(!strcasecmp(l,want))return 2;char a[8],b[8];lang_primary(l,a);lang_primary(want,b);
 return a[0]&&!strcmp(a,b)&&!(lang_region(l)&&lang_region(want))?1:0;
}
static int has_language(const GogDepot *d,const char *l){for(unsigned i=0;i<d->language_count;++i)if(!strcmp(d->languages[i],"*")?!strcmp(l,"*"):lang_rank(d->languages[i],l))return 1;return 0;}
int gog_meta_select(GogMeta *m,const char *language,const uint64_t *owned,unsigned owned_count,char chosen[GOG_LANGUAGE_MAX]){
 if(chosen)chosen[0]=0;if(!m||!m->depots||!chosen||(owned_count&&!owned))return GOG_MANIFEST_E_ARGS;
 /* The profile's / console's language, else English, else the build's first language - in the build's own spelling. */
 const char *want=language&&*language?language:"en-US",*first=NULL,*best=NULL,*english=NULL;int best_rank=0,english_rank=0,has64=0;
 for(unsigned i=0;i<m->depot_count;++i){GogDepot *d=m->depots+i;d->selected=0;if(d->gog_depot||d->product!=m->base_product)continue;
  if(d->bitness&GOG_BITNESS_64)has64=1;for(unsigned k=0;k<d->language_count;++k){const char *l=d->languages[k];if(!strcmp(l,"*"))continue;if(!first)first=l;
   int r=lang_rank(l,want);if(r>best_rank){best_rank=r;best=l;}r=lang_rank(l,"en-US");if(r>english_rank){english_rank=r;english=l;}}}
 const char *use=best?best:english?english:first?first:"";
 snprintf(chosen,GOG_LANGUAGE_MAX,"%s",use);
 /* Galaxy depots: the chosen language when one has it (GRIP: one per language), else English, else the first (The Witcher 2:
  * en-US only) - its goggame-*.info is the launch task, never left out. */
 const char *galaxy=NULL;int g_rank=-1;
 for(unsigned i=0;i<m->depot_count;++i){const GogDepot *d=m->depots+i;if(!d->gog_depot)continue;
  for(unsigned k=0;k<d->language_count;++k){const char *l=d->languages[k];if(!strcmp(l,"*"))continue;
   int r=chosen[0]&&lang_rank(l,chosen)?3:lang_rank(l,"en-US")?2:1;if(r>g_rank){g_rank=r;galaxy=l;}}}
 int count=0;m->selected_size=m->selected_compressed_size=0;
 for(unsigned i=0;i<m->depot_count;++i){GogDepot *d=m->depots+i;int mine=d->product==m->base_product;for(unsigned k=0;k<owned_count&&!mine;++k)mine=owned[k]==d->product;if(!mine)continue;
  /* Galaxy depots too: GRIP has one goggame-*.info / install script pair per language with the same file names, and taking
   * them all left the last one (es-ES) in the game (PS5 trial 2026-10-29). A Galaxy depot without languages always goes. */
  int lang_ok=has_language(d,"*")||(chosen[0]&&has_language(d,chosen)),
      ok=d->gog_depot?(!d->language_count||has_language(d,"*")||(galaxy&&has_language(d,galaxy))):lang_ok&&(!d->bitness||!has64||(d->bitness&GOG_BITNESS_64));
  if(ok){d->selected=1;++count;m->selected_size+=d->size;m->selected_compressed_size+=d->compressed_size;}}
 int base=0;for(unsigned i=0;i<m->depot_count;++i)if(m->depots[i].selected&&!m->depots[i].gog_depot&&m->depots[i].product==m->base_product)base=1;
 if(!base){for(unsigned i=0;i<m->depot_count;++i)m->depots[i].selected=0;m->selected_size=m->selected_compressed_size=0;return GOG_MANIFEST_E_LANGUAGE;}
 return count;
}

/* ---- depot manifest v2 ---- */
typedef struct {GogChunk c;uint32_t source;} Occ;
static int occ_cmp(const void *a,const void *b){const Occ *x=a,*y=b;int r=memcmp(x->c.compressed_md5,y->c.compressed_md5,16);return r?r:(x->source>y->source)-(x->source<y->source);}
static int file_cmp(const void *a,const void *b){return strcmp(((const GogFile *)a)->name,((const GogFile *)b)->name);}
static int str_cmp(const void *a,const void *b){return strcmp(*(const char *const *)a,*(const char *const *)b);}
void gog_depot_manifest_free(GogDepotManifest *m){if(!m)return;memory_free(m->files);memory_free(m->chunks);memory_free(m->parts);memory_free(m->dirs);memory_free(m->strings);memset(m,0,sizeof(*m));}
/* Copies a manifest path ('\' -> '/', leading '/' dropped) into the arena; GOG_MANIFEST_E_PATH when unsafe. */
static int put_path(GogDepotManifest *m,size_t *at,const char *s,const char **out){
 while(*s=='\\'||*s=='/')++s;size_t n=strlen(s);if(!n||n>=GOG_PATH_MAX)return GOG_MANIFEST_E_PATH;char *d=m->strings+*at;
 for(size_t i=0;i<n;++i)d[i]=s[i]=='\\'?'/':s[i];d[n]=0;if(storage_relative_path_check(d))return GOG_MANIFEST_E_PATH;*out=d;*at+=n+1;return 0;
}
/* GOG "support" files under app\ are copied into the game folder by the install script ("supportData" {supportDir}/app ->
 * {app}: the DOSBox .conf files of every GOG DOS game, PS5 trial G6 2026-10-29); the path without the prefix, or NULL. */
static const char *support_app(const char *path){return path&&(path[0]=='a'||path[0]=='A')&&(path[1]=='p'||path[1]=='P')&&(path[2]=='p'||path[2]=='P')&&
                                                     (path[3]=='\\'||path[3]=='/')&&path[4]?path+4:NULL;}
static const char CLOUD_SAVES[]="cloud_saves";   /* supportData without a source: the folder the DOSBox .conf mounts for saves */
static const uint8_t md5_empty[16]={0xd4,0x1d,0x8c,0xd9,0x8f,0x00,0xb2,0x04,0xe9,0x80,0x09,0x98,0xec,0xf8,0x42,0x7e};
int gog_parse_depot_manifest(const unsigned char *body,size_t size,GogDepotManifest *m){
 if(!m)return GOG_MANIFEST_E_ARGS;memset(m,0,sizeof(*m));if(!body||!size)return GOG_MANIFEST_E_ARGS;if(size>GOG_DEPOT_MANIFEST_COMPRESSED_MAX)return GOG_MANIFEST_E_LIMIT;
 unsigned char *text=NULL;size_t n=0;int rc=gog_inflate_json(body,size,GOG_DEPOT_MANIFEST_MAX,&text,&n);if(rc)return rc;
 int oom=0;cJSON *root=parse_json(text,n,&oom);memory_free(text);Occ *occ=NULL;uint32_t *remap=NULL;rc=oom?GOG_MANIFEST_E_ALLOC:GOG_MANIFEST_E_JSON;
 const cJSON *depot=JGET(root,"depot"),*items=JGET(depot,"items"),*it;uint64_t ver=0;
 if(!cJSON_IsObject(root)||!cJSON_IsArray(items))goto done;
 if(jint(JGET(root,"version"),1000,&ver)||ver!=2){rc=GOG_MANIFEST_E_VERSION;goto done;}
 /* pass 1: counts and arena size */
 size_t names=0;uint64_t files=0,dirs=0,parts=0;rc=GOG_MANIFEST_E_FORMAT;
 cJSON_ArrayForEach(it,items){const char *type=jtext(it,"type"),*path=jtext(it,"path");if(!type||!path)goto done;
  if(!strcmp(type,"DepotFile")){int support=0;const cJSON *f;cJSON_ArrayForEach(f,JGET(it,"flags"))if(cJSON_IsString(f)&&!strcmp(f->valuestring,"support"))support=1;
   if(support&&!support_app(path)){++m->skipped_support;continue;}
   const cJSON *ch=JGET(it,"chunks");if(!cJSON_IsArray(ch))goto done;++files;parts+=(uint64_t)cJSON_GetArraySize(ch);names+=strlen(path)+1;if(support)++m->support_app;}
  else if(!strcmp(type,"DepotDirectory")){++dirs;names+=strlen(path)+1;}
  else if(!strcmp(type,"DepotLink"))++m->skipped_links;else ++m->skipped_other;}
 if(m->support_app){++dirs;names+=sizeof(CLOUD_SAVES);}
 rc=GOG_MANIFEST_E_LIMIT;if(files>GOG_MANIFEST_MAX_FILES||dirs>GOG_MANIFEST_MAX_DIRS||parts>GOG_MANIFEST_MAX_PARTS)goto done;
 rc=GOG_MANIFEST_E_ALLOC;
 if(!(m->strings=memory_alloc(names+1))||!(m->files=memory_calloc(files?files:1,sizeof(GogFile)))||!(m->parts=memory_calloc(parts?parts:1,sizeof(GogPart)))||
    !(m->dirs=memory_calloc(dirs?dirs:1,sizeof(char *)))||!(occ=memory_calloc(parts?parts:1,sizeof(Occ))))goto done;
 m->strings_size=names+1;
 /* pass 2: records */
 size_t at=0;
 cJSON_ArrayForEach(it,items){const char *type=jtext(it,"type");
  if(!strcmp(type,"DepotDirectory")){if((rc=put_path(m,&at,jtext(it,"path"),&m->dirs[m->dir_count])))goto done;++m->dir_count;continue;}
  if(strcmp(type,"DepotFile"))continue;
  const cJSON *f,*flags=JGET(it,"flags"),*ch=JGET(it,"chunks"),*c;int support=0,exec=0;
  if(flags&&!cJSON_IsArray(flags)){rc=GOG_MANIFEST_E_FORMAT;goto done;}
  cJSON_ArrayForEach(f,flags){if(!cJSON_IsString(f)){rc=GOG_MANIFEST_E_FORMAT;goto done;}if(!strcmp(f->valuestring,"support"))support=1;else if(!strcmp(f->valuestring,"executable"))exec=1;}
  const char *fpath=jtext(it,"path");if(support&&!(fpath=support_app(fpath)))continue;
  GogFile *g=m->files+m->file_count;if((rc=put_path(m,&at,fpath,&g->name)))goto done;
  g->flags=(exec?GOG_FILE_EXECUTABLE:0)|(support?GOG_FILE_SUPPORT_APP:0);g->part_first=m->part_count;rc=GOG_MANIFEST_E_FORMAT;
  cJSON_ArrayForEach(c,ch){Occ *o=occ+m->part_count;uint64_t s,cs;
   if(md5_hex(jtext(c,"md5"),o->c.md5)||md5_hex(jtext(c,"compressedMd5"),o->c.compressed_md5)||jint(JGET(c,"size"),GOG_CHUNK_MAX_WINDOW,&s)||jint(JGET(c,"compressedSize"),GOG_CHUNK_MAX_COMPRESSED,&cs)){
    rc=JGET(c,"size")&&cJSON_IsNumber(JGET(c,"size"))&&JGET(c,"size")->valuedouble>GOG_CHUNK_MAX_WINDOW?GOG_MANIFEST_E_LIMIT:JGET(c,"compressedSize")&&cJSON_IsNumber(JGET(c,"compressedSize"))&&JGET(c,"compressedSize")->valuedouble>GOG_CHUNK_MAX_COMPRESSED?GOG_MANIFEST_E_LIMIT:GOG_MANIFEST_E_FORMAT;goto done;}
   if(!s||!cs)goto done;o->c.size=(uint32_t)s;o->c.compressed_size=(uint32_t)cs;o->source=m->part_count;
   GogPart *p=m->parts+m->part_count++;p->size=(uint32_t)s;p->file_offset=g->size;g->size+=s;++g->part_count;}
  const char *md5=jtext(it,"md5");
  if(md5){if(md5_hex(md5,g->md5))goto done;g->hash_kind=GOG_HASH_MD5;}
  else if(!g->part_count){memcpy(g->md5,md5_empty,16);g->hash_kind=GOG_HASH_MD5;}
  else if(g->part_count==1){memcpy(g->md5,occ[g->part_first].c.md5,16);g->hash_kind=GOG_HASH_MD5;}
  else g->hash_kind=GOG_HASH_PARTS;
  m->install_size+=g->size;++m->file_count;
 }
 /* chunks: one per compressedMd5 (a chunk shared by several files is fetched once) */
 if(m->part_count){
  qsort(occ,m->part_count,sizeof(Occ),occ_cmp);rc=GOG_MANIFEST_E_ALLOC;if(!(remap=memory_alloc((size_t)m->part_count*sizeof(uint32_t))))goto done;
  uint32_t unique=0;for(uint32_t i=0;i<m->part_count;++i){if(!i||memcmp(occ[i].c.compressed_md5,occ[i-1].c.compressed_md5,16)){occ[unique++].c=occ[i].c;}
   else if(memcmp(occ[i].c.md5,occ[unique-1].c.md5,16)||occ[i].c.size!=occ[unique-1].c.size||occ[i].c.compressed_size!=occ[unique-1].c.compressed_size){rc=GOG_MANIFEST_E_CHUNK;goto done;}
   remap[occ[i].source]=unique-1;}
  if(unique>GOG_MANIFEST_MAX_CHUNKS){rc=GOG_MANIFEST_E_LIMIT;goto done;}
  rc=GOG_MANIFEST_E_ALLOC;if(!(m->chunks=memory_alloc((size_t)unique*sizeof(GogChunk))))goto done;
  for(uint32_t i=0;i<unique;++i){m->chunks[i]=occ[i].c;m->download_size+=occ[i].c.compressed_size;}m->chunk_count=unique;
  for(uint32_t i=0;i<m->part_count;++i)m->parts[i].chunk=remap[i];
 }
 qsort(m->files,m->file_count,sizeof(GogFile),file_cmp);rc=GOG_MANIFEST_E_DUPLICATE;
 /* a game file and a support file with one name: the game file stays (its parts are simply unused by the dropped entry) */
 {uint32_t k=0;for(uint32_t i=0;i<m->file_count;++i){
   if(k&&!strcmp(m->files[k-1].name,m->files[i].name)){
    int a=m->files[k-1].flags&GOG_FILE_SUPPORT_APP,b=m->files[i].flags&GOG_FILE_SUPPORT_APP;if(a==b)goto done;
    if(a){m->install_size-=m->files[k-1].size;m->files[k-1]=m->files[i];}else m->install_size-=m->files[i].size;--m->support_app;continue;}
   m->files[k++]=m->files[i];}
  m->file_count=k;}
 if(m->support_app){int have=0;for(uint32_t i=0;i<m->dir_count;++i)if(!strcmp(m->dirs[i],CLOUD_SAVES))have=1;
  if(!have){memcpy(m->strings+at,CLOUD_SAVES,sizeof(CLOUD_SAVES));m->dirs[m->dir_count++]=m->strings+at;at+=sizeof(CLOUD_SAVES);}}
 qsort(m->dirs,m->dir_count,sizeof(char *),str_cmp);rc=0;
 done:memory_free(occ);memory_free(remap);cJSON_Delete(root);if(rc)gog_depot_manifest_free(m);return rc;
}
const GogFile *gog_depot_manifest_find(const GogDepotManifest *m,const char *name){
 if(!m||!name||!m->file_count)return NULL;size_t lo=0,hi=m->file_count;while(lo<hi){size_t mid=(lo+hi)/2;int r=strcmp(m->files[mid].name,name);if(!r)return m->files+mid;if(r<0)lo=mid+1;else hi=mid;}return NULL;
}
