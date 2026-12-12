/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(epic): Epic chunk files: header, decrypt, inflate, SHA-1, rolling hash, CDN URLs | Fragmenty Epic: nagłówek, deszyfrowanie, dekompresja, SHA-1, skrót kroczący, adresy CDN
 * Epic chunk files, rolling hash, part assembly and CDN URL helpers (epic_chunk.h).
 * Sources: Legendary (derrod/legendary) models/chunk.py Chunk.read/write, utils/rolling_hash.py,
 * models/manifest.py get_chunk_dir/ChunkInfo.path/group_num, core.py get_cdn_urls. */
#include "epic_chunk.h"
#include "memory_budget.h"
#include "../third_party/miniz/miniz_tinfl.h"
#include "../third_party/cjson/cJSON.h"
#include <mbedtls/gcm.h>
#include <mbedtls/sha1.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
static void wipe(void *p,size_t n){volatile unsigned char *v=p;while(n--)*v++=0;}
static uint32_t rd32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static uint64_t rd64(const unsigned char *p){return (uint64_t)rd32(p)|(uint64_t)rd32(p+4)<<32;}
static void wr32(unsigned char *p,uint32_t v){p[0]=(unsigned char)v;p[1]=(unsigned char)(v>>8);p[2]=(unsigned char)(v>>16);p[3]=(unsigned char)(v>>24);}
static void wr64(unsigned char *p,uint64_t v){wr32(p,(uint32_t)v);wr32(p+4,(uint32_t)(v>>32));}
static int key_ok(const unsigned char *k,size_t n){return k&&(n==16||n==24||n==32);}
static int sha1_of(const unsigned char *p,size_t n,unsigned char d[20]){return mbedtls_sha1(p,n,d)?-1:0;}
/* Header sizes per version (chunk.py read: v1 41, v2 +sha1[20]+hash_type, v3 +uncompressed_size, v4 +secret_guid+tag). */
static const uint32_t HEADER_SIZE[5]={0,41,62,66,98};
int epic_chunk_parse_header(const unsigned char *d,size_t size,EpicChunkHeader *h){
 if(!d||!h)return EPIC_CHUNK_E_ARG;memset(h,0,sizeof(*h));
 if(size<4)return EPIC_CHUNK_E_TRUNCATED;if(rd32(d)!=EPIC_CHUNK_MAGIC)return EPIC_CHUNK_E_MAGIC;
 if(size<12)return EPIC_CHUNK_E_TRUNCATED;h->version=rd32(d+4);h->header_size=rd32(d+8);
 if(h->version<1||h->version>4)return EPIC_CHUNK_E_VERSION;
 if(h->header_size!=HEADER_SIZE[h->version])return EPIC_CHUNK_E_HEADER;
 if(size<h->header_size)return EPIC_CHUNK_E_TRUNCATED;
 h->compressed_size=rd32(d+12);for(int i=0;i<4;++i)h->guid[i]=rd32(d+16+4*i);h->rolling=rd64(d+32);h->stored_as=d[40];
 h->hash_type=EPIC_CHUNK_HASH_ROLLING;h->uncompressed_size=EPIC_CHUNK_WINDOW;
 if(h->version>=2){memcpy(h->sha1,d+41,20);h->hash_type=d[61];}
 if(h->version>=3)h->uncompressed_size=rd32(d+62);
 if(h->version>=4){for(int i=0;i<4;++i)h->secret_guid[i]=rd32(d+66+4*i);memcpy(h->tag,d+82,16);}
 if(h->stored_as&~3u||h->hash_type&~3u)return EPIC_CHUNK_E_HEADER;
 if(!h->uncompressed_size||h->uncompressed_size>EPIC_CHUNK_MAX_WINDOW)return EPIC_CHUNK_E_SIZE;
 if(h->stored_as&EPIC_CHUNK_STORED_COMPRESSED){if(!h->compressed_size||h->compressed_size>EPIC_CHUNK_COMPRESS_BOUND(h->uncompressed_size))return EPIC_CHUNK_E_SIZE;}
 else if(h->compressed_size!=h->uncompressed_size)return EPIC_CHUNK_E_SIZE;
 return EPIC_CHUNK_OK;
}
/* rolling_hash.py: table of the reflected CRC-64-ECMA polynomial, h = ((h<<1|h>>63) ^ T[b]) mod 2^64. */
#define EPIC_HASH_POLY 0xC96C5795D7870F42ull
static void roll_table(uint64_t t[256]){
 for(unsigned i=0;i<256;++i){uint64_t v=i;for(int j=0;j<8;++j)v=(v&1)?(v>>1)^EPIC_HASH_POLY:v>>1;t[i]=v;}
}
uint64_t epic_rolling_hash_update(uint64_t h,const unsigned char *p,size_t n){
 if(!p||!n)return h;uint64_t t[256];roll_table(t); /* 2 KiB per call: no shared state between download threads */
 for(size_t i=0;i<n;++i)h=((h<<1)|(h>>63))^t[p[i]];return h;
}
uint64_t epic_rolling_hash(const unsigned char *p,size_t n){return epic_rolling_hash_update(0,p,n);}
static int inflate_zlib(const unsigned char *in,size_t n,unsigned char *out,size_t expected){
 tinfl_decompressor *t=memory_alloc(sizeof(*t));if(!t)return EPIC_CHUNK_E_MEMORY;
 tinfl_init(t);size_t in_n=n,out_n=expected;
 tinfl_status st=tinfl_decompress(t,in,&in_n,out,out,&out_n,TINFL_FLAG_PARSE_ZLIB_HEADER|TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
 wipe(t,sizeof(*t));memory_free(t);
 return st==TINFL_STATUS_DONE&&in_n==n&&out_n==expected?EPIC_CHUNK_OK:EPIC_CHUNK_E_INFLATE;
}
static int gcm_decrypt(const unsigned char *key,size_t key_size,const unsigned char nonce[12],const unsigned char tag[16],const unsigned char *in,size_t n,unsigned char *out){
 mbedtls_gcm_context g;mbedtls_gcm_init(&g);int rc=mbedtls_gcm_setkey(&g,MBEDTLS_CIPHER_ID_AES,key,(unsigned)key_size*8);
 if(!rc)rc=mbedtls_gcm_auth_decrypt(&g,n,nonce,12,NULL,0,tag,16,in,out);mbedtls_gcm_free(&g);return rc?EPIC_CHUNK_E_DECRYPT:EPIC_CHUNK_OK;
}
int epic_chunk_decode(const unsigned char *data,size_t size,const EpicChunkExpect *x,unsigned char *out,size_t capacity,size_t *out_size,EpicChunkHeader *header){
 EpicChunkHeader local,*h=header?header:&local;if(out_size)*out_size=0;
 if(!data||!out||!out_size)return EPIC_CHUNK_E_ARG;
 {uintptr_t a=(uintptr_t)data,b=(uintptr_t)out;if(size&&capacity&&a<b+capacity&&b<a+size)return EPIC_CHUNK_E_ARG;} /* out overlapping data: memcpy/inflate UB, wipe would destroy input */
 unsigned flags=x?x->flags:0;int rc=epic_chunk_parse_header(data,size,h);if(rc)return rc;
 if(size-h->header_size<h->compressed_size)return EPIC_CHUNK_E_TRUNCATED;
 if(size-h->header_size>h->compressed_size)return EPIC_CHUNK_E_SIZE;
 if((flags&EPIC_EXPECT_GUID)&&memcmp(h->guid,x->guid,16))return EPIC_CHUNK_E_GUID;
 if((flags&EPIC_EXPECT_WINDOW)&&h->uncompressed_size!=x->window_size)return EPIC_CHUNK_E_SIZE;
 if(capacity<h->uncompressed_size)return EPIC_CHUNK_E_SIZE;
 const unsigned char *p=data+h->header_size;size_t n=h->compressed_size,u=h->uncompressed_size;unsigned char *scratch=NULL;
 if(h->stored_as&EPIC_CHUNK_STORED_ENCRYPTED){
  if(h->version<4||!x||!key_ok(x->key,x->key_size))return EPIC_CHUNK_E_KEY;
  if(h->stored_as&EPIC_CHUNK_STORED_COMPRESSED){scratch=memory_alloc(n);if(!scratch)return EPIC_CHUNK_E_MEMORY;}
  rc=gcm_decrypt(x->key,x->key_size,h->sha1,h->tag,p,n,scratch?scratch:out);if(rc)goto fail;
  if(scratch)p=scratch;
 }
 if(h->stored_as&EPIC_CHUNK_STORED_COMPRESSED){rc=inflate_zlib(p,n,out,u);if(rc)goto fail;}
 else if(!(h->stored_as&EPIC_CHUNK_STORED_ENCRYPTED))memcpy(out,p,u);
 if(scratch){wipe(scratch,n);memory_free(scratch);scratch=NULL;}
 int checked=0,sha_done=0;
 if((h->hash_type&EPIC_CHUNK_HASH_SHA1)||(flags&EPIC_EXPECT_SHA1)){
  unsigned char d[20];if(sha1_of(out,u,d)){rc=EPIC_CHUNK_E_SHA1;goto fail;}
  if(((h->hash_type&EPIC_CHUNK_HASH_SHA1)&&memcmp(d,h->sha1,20))||((flags&EPIC_EXPECT_SHA1)&&memcmp(d,x->sha1,20))){rc=EPIC_CHUNK_E_SHA1;goto fail;}
  checked=sha_done=1;
 }
 if(((h->hash_type&EPIC_CHUNK_HASH_ROLLING)||(flags&EPIC_EXPECT_ROLLING))&&!((flags&EPIC_VERIFY_SKIP_ROLLING)&&sha_done)){
  uint64_t r=epic_rolling_hash(out,u);
  if(((h->hash_type&EPIC_CHUNK_HASH_ROLLING)&&r!=h->rolling)||((flags&EPIC_EXPECT_ROLLING)&&r!=x->rolling)){rc=EPIC_CHUNK_E_ROLLING;goto fail;}
  checked=1;
 }
 if((flags&EPIC_VERIFY_REQUIRE_HASH)&&!checked){rc=EPIC_CHUNK_E_NOHASH;goto fail;}
 *out_size=u;return EPIC_CHUNK_OK;
 fail:
 if(scratch){wipe(scratch,n);memory_free(scratch);}
 wipe(out,u);return rc;
}
int epic_chunk_build(const uint32_t guid[4],const unsigned char *data,size_t size,uint32_t window,unsigned version,const uint32_t secret_guid[4],const unsigned char *key,size_t key_size,unsigned char *out,size_t capacity,size_t *out_size){
 if(out_size)*out_size=0;
 if(!guid||(!data&&size)||!out||!out_size||(version!=3&&version!=4)||!window||window>EPIC_CHUNK_MAX_WINDOW||size>window)return EPIC_CHUNK_E_ARG;
 if(key&&(version!=4||!key_ok(key,key_size)))return EPIC_CHUNK_E_KEY;
 uint32_t hs=HEADER_SIZE[version];if(capacity<(size_t)hs+window)return EPIC_CHUNK_E_SIZE;
 unsigned char *body=out+hs;if(size)memmove(body,data,size);memset(body+size,0,window-size);
 unsigned char sha[20];if(sha1_of(body,window,sha)){wipe(body,window);return EPIC_CHUNK_E_SHA1;}
 uint64_t roll=epic_rolling_hash(body,window);unsigned char tag[16]={0};
 if(key){
  mbedtls_gcm_context g;mbedtls_gcm_init(&g);int rc=mbedtls_gcm_setkey(&g,MBEDTLS_CIPHER_ID_AES,key,(unsigned)key_size*8);
  if(!rc)rc=mbedtls_gcm_crypt_and_tag(&g,MBEDTLS_GCM_ENCRYPT,window,sha,12,NULL,0,body,body,16,tag);mbedtls_gcm_free(&g);
  if(rc){wipe(body,window);return EPIC_CHUNK_E_DECRYPT;}
 }
 memset(out,0,hs);wr32(out,EPIC_CHUNK_MAGIC);wr32(out+4,version);wr32(out+8,hs);wr32(out+12,window);
 for(int i=0;i<4;++i)wr32(out+16+4*i,guid[i]);wr64(out+32,roll);out[40]=key?EPIC_CHUNK_STORED_ENCRYPTED:0;
 memcpy(out+41,sha,20);out[61]=EPIC_CHUNK_HASH_ROLLING|EPIC_CHUNK_HASH_SHA1;wr32(out+62,window);
 if(version==4){if(secret_guid)for(int i=0;i<4;++i)wr32(out+66+4*i,secret_guid[i]);memcpy(out+82,tag,16);}
 *out_size=(size_t)hs+window;return EPIC_CHUNK_OK;
}
int epic_chunk_part_check(const EpicChunkPart *part,size_t window_size){
 if(!part||!part->size||part->offset>window_size||part->size>window_size-part->offset)return EPIC_CHUNK_E_RANGE;return EPIC_CHUNK_OK;
}
int epic_chunk_assemble(const EpicChunkPart *parts,size_t count,uint64_t file_size,const uint8_t file_sha1[20],size_t max_window,EpicChunkFetch fetch,EpicChunkWrite write,void *ctx,EpicAssembleStats *stats){
 EpicAssembleStats local,*s=stats?stats:&local;memset(s,0,sizeof(*s));s->failed_part=-1;
 if((count&&!parts)||!fetch||!write)return EPIC_CHUNK_E_ARG;
 if(!max_window)max_window=EPIC_CHUNK_WINDOW;if(max_window>EPIC_CHUNK_MAX_WINDOW)return EPIC_CHUNK_E_ARG;
 unsigned char *win=count?memory_alloc(max_window):NULL;if(count&&!win)return EPIC_CHUNK_E_MEMORY;
 mbedtls_sha1_context sha;mbedtls_sha1_init(&sha);int rc=mbedtls_sha1_starts(&sha)?EPIC_CHUNK_E_FILE_SHA1:EPIC_CHUNK_OK;
 uint32_t cached[4];int have=0;size_t win_size=0;size_t i=0;
 for(;!rc&&i<count;++i){
  const EpicChunkPart *pt=&parts[i];
  if(!pt->size){rc=EPIC_CHUNK_E_RANGE;break;}
  if(!have||memcmp(cached,pt->guid,16)){
   EpicChunkExpect x;memset(&x,0,sizeof(x));x.flags=EPIC_EXPECT_GUID|EPIC_VERIFY_REQUIRE_HASH;memcpy(x.guid,pt->guid,16);
   const unsigned char *raw=NULL;size_t n=0;have=0;
   if(fetch(ctx,pt->guid,&x,&raw,&n)||!raw){rc=EPIC_CHUNK_E_IO;break;}
   x.flags|=EPIC_EXPECT_GUID|EPIC_VERIFY_REQUIRE_HASH;memcpy(x.guid,pt->guid,16);++s->fetched; /* fetch cannot drop the GUID or hash check */
   rc=epic_chunk_decode(raw,n,&x,win,max_window,&win_size,NULL);if(rc)break;
   memcpy(cached,pt->guid,16);have=1;++s->decoded;
  }else ++s->reused;
  if((rc=epic_chunk_part_check(pt,win_size)))break;
  if(file_size!=UINT64_MAX&&(s->written>file_size||pt->size>file_size-s->written)){rc=EPIC_CHUNK_E_FILE_SIZE;break;}
  const unsigned char *src=win+pt->offset;
  if(mbedtls_sha1_update(&sha,src,pt->size)){rc=EPIC_CHUNK_E_FILE_SHA1;break;}
  if(write(ctx,s->written,src,pt->size)){rc=EPIC_CHUNK_E_IO;break;}
  s->written+=pt->size;
 }
 if(rc){size_t f=i<count?i:count;s->failed_part=f>(size_t)INT_MAX?INT_MAX:(int)f;}
 if(!rc&&file_size!=UINT64_MAX&&s->written!=file_size)rc=EPIC_CHUNK_E_FILE_SIZE;
 unsigned char d[20];
 if(!rc&&file_sha1){if(mbedtls_sha1_finish(&sha,d)||memcmp(d,file_sha1,20))rc=EPIC_CHUNK_E_FILE_SHA1;}
 mbedtls_sha1_free(&sha);if(win){wipe(win,max_window);memory_free(win);}return rc;
}
void epic_guid_hex(const uint32_t g[4],char out[33]){snprintf(out,33,"%08X%08X%08X%08X",(unsigned)g[0],(unsigned)g[1],(unsigned)g[2],(unsigned)g[3]);}
unsigned epic_chunk_group(const uint32_t g[4]){
 unsigned char b[16];for(int i=0;i<4;++i)wr32(b+4*i,g[i]);uint32_t c=~0u;
 for(int i=0;i<16;++i){c^=b[i];for(int j=0;j<8;++j)c=(c>>1)^((c&1)?0xedb88320u:0);}return (unsigned)(~c%100u);
}
const char *epic_chunk_dir(unsigned v){return v>=22?"ChunksV5":v>=15?"ChunksV4":v>=6?"ChunksV3":v>=3?"ChunksV2":"Chunks";}
static size_t b64url(const unsigned char *p,size_t n,char *out){
 static const char A[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";size_t o=0;
 for(size_t i=0;i<n;i+=3){uint32_t v=(uint32_t)p[i]<<16|(i+1<n?(uint32_t)p[i+1]<<8:0)|(i+2<n?p[i+2]:0);size_t k=n-i>=3?4:n-i+1;for(size_t j=0;j<k;++j)out[o++]=A[(v>>(18-6*j))&63];}
 out[o]=0;return o;
}
int epic_chunk_path(unsigned mv,unsigned group,uint64_t hash,const uint32_t g[4],const uint32_t sg[4],char *out,size_t cap){
 if(!g||!out||!cap||group>99)return -1;int n;
 if(mv>=22){
  unsigned char b[16];char gs[24],hs[16],ss[24];for(int i=0;i<4;++i)wr32(b+4*i,g[i]);b64url(b,16,gs);
  unsigned char hb[8];wr64(hb,hash);b64url(hb,8,hs);
  int plain=!sg||!(sg[0]|sg[1]|sg[2]|sg[3]);if(!plain){for(int i=0;i<4;++i)wr32(b+4*i,sg[i]);b64url(b,16,ss);}else strcpy(ss,"plain");
  n=snprintf(out,cap,"%s/%s/%02u/%s_%s.chunk",epic_chunk_dir(mv),ss,group,hs,gs);
 }else{char gh[33];epic_guid_hex(g,gh);n=snprintf(out,cap,"%s/%02u/%016llX_%s.chunk",epic_chunk_dir(mv),group,(unsigned long long)hash,gh);}
 if(n<0||(size_t)n>=cap){out[0]=0;return -1;}return n;
}
/* ---- CDN ---- */
static int host_char(char c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='.';}
static int url_char(char c){return c>0x20&&c<0x7f&&!strchr("\"<>\\^`{|}?#",c);}
static int query_char(char c){return c>0x20&&c<0x7f&&!strchr("\"<>\\`{|}#&",c);}
/* https://host[:port]/path with a non-empty last segment; returns offset of the last '/' or 0. */
static size_t check_uri(const char *u){
 size_t n=strlen(u);if(n>=EPIC_CDN_URL_MAX||strncmp(u,"https://",8))return 0;
 size_t i=8,host=0;while(i<n&&host_char(u[i])){++i;++host;}
 if(!host||u[8]=='.'||u[8]=='-'||u[i-1]=='.'||strstr(u,".."))return 0;
 if(u[i]==':'){size_t d=0;unsigned long port=0;++i;while(i<n&&u[i]>='0'&&u[i]<='9'){port=port*10u+(unsigned long)(u[i]-'0');++i;if(++d>5)return 0;}if(!d||!port||port>65535u)return 0;}
 if(u[i]!='/')return 0;size_t last=i;
 for(;i<n;++i){if(!url_char(u[i]))return 0;if(u[i]=='/')last=i;}
 return last<n-1&&last>0?last:0;
}
static void wipe_strings(cJSON *node){for(;node;node=node->next){if(node->valuestring)wipe(node->valuestring,strlen(node->valuestring));if(node->child)wipe_strings(node->child);}}
static int hexval(char c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;}
static int add_query(char *q,size_t *len,const cJSON *p){
 const cJSON *name=cJSON_GetObjectItemCaseSensitive(p,"name"),*value=cJSON_GetObjectItemCaseSensitive(p,"value");
 if(!cJSON_IsString(name)||!cJSON_IsString(value)||!name->valuestring[0])return -1;
 for(const char *c=name->valuestring;*c;++c)if(!query_char(*c)||*c=='=')return -1;
 for(const char *c=value->valuestring;*c;++c)if(!query_char(*c))return -1;
 size_t a=strlen(name->valuestring),b=strlen(value->valuestring),need=(*len?1:0)+a+1+b;
 if(*len+need>=EPIC_CDN_QUERY_MAX)return -1;
 if(*len)q[(*len)++]='&';memcpy(q+*len,name->valuestring,a);*len+=a;q[(*len)++]='=';memcpy(q+*len,value->valuestring,b);*len+=b;q[*len]=0;return 0;
}
int epic_cdn_parse(const char *json,size_t size,EpicCdnList *out){
 if(!json||!out)return EPIC_CHUNK_E_ARG;memset(out,0,sizeof(*out));
 if(!size||size>4u*1024u*1024u)return EPIC_CHUNK_E_JSON;
 cJSON *root=cJSON_ParseWithLength(json,size);if(!root)return EPIC_CHUNK_E_JSON;int rc=EPIC_CHUNK_E_JSON;
 const cJSON *els=cJSON_GetObjectItemCaseSensitive(root,"elements"),*el=cJSON_IsArray(els)?cJSON_GetArrayItem(els,0):NULL;
 if(!cJSON_IsObject(el))goto done;
 const cJSON *hash=cJSON_GetObjectItemCaseSensitive(el,"hash");
 if(hash){if(!cJSON_IsString(hash)||strlen(hash->valuestring)!=40)goto done;
  for(int i=0;i<20;++i){int a=hexval(hash->valuestring[2*i]),b=hexval(hash->valuestring[2*i+1]);if(a<0||b<0)goto done;out->manifest_sha1[i]=(uint8_t)(a*16+b);}out->has_sha1=1;}
 out->preloaded=cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(el,"isPreloaded"));
 const cJSON *ms=cJSON_GetObjectItemCaseSensitive(el,"manifests"),*m;if(!cJSON_IsArray(ms))goto done;
 cJSON_ArrayForEach(m,ms){
  const cJSON *uri=cJSON_GetObjectItemCaseSensitive(m,"uri"),*qp=cJSON_GetObjectItemCaseSensitive(m,"queryParams");
  if(out->count>=EPIC_CDN_MAX){++out->rejected;continue;}
  size_t last=cJSON_IsString(uri)?check_uri(uri->valuestring):0;if(!last){++out->rejected;continue;}
  EpicCdnEntry *e=&out->entry[out->count];size_t qlen=0;int bad=0;
  if(qp&&!cJSON_IsNull(qp)){if(!cJSON_IsArray(qp))bad=1;else{const cJSON *p;cJSON_ArrayForEach(p,qp)if(add_query(e->query,&qlen,p)){bad=1;break;}}}
  if(bad){wipe(e,sizeof(*e));++out->rejected;continue;}
  memcpy(e->manifest,uri->valuestring,strlen(uri->valuestring)+1);memcpy(e->base,uri->valuestring,last);e->base[last]=0;
  unsigned j=0;for(;j<out->base_count;++j)if(!strcmp(out->entry[out->base_index[j]].base,e->base))break;
  if(j==out->base_count)out->base_index[out->base_count++]=out->count;
  ++out->count;
 }
 rc=out->count?EPIC_CHUNK_OK:out->rejected?EPIC_CHUNK_E_URL:EPIC_CHUNK_E_JSON;
 done:
 wipe_strings(root);cJSON_Delete(root);if(rc)epic_cdn_clear(out);return rc;
}
void epic_cdn_clear(EpicCdnList *l){if(l)wipe(l,sizeof(*l));}
const EpicCdnEntry *epic_cdn_pick(const EpicCdnList *l,unsigned attempt){
 if(!l||!l->base_count||l->base_count>EPIC_CDN_MAX)return NULL;unsigned k=l->base_index[attempt%l->base_count];return k<l->count?&l->entry[k]:NULL;
}
int epic_cdn_manifest_url(const EpicCdnEntry *e,char *out,size_t cap){
 if(!e||!out||!cap||!e->manifest[0])return -1;
 int n=e->query[0]?snprintf(out,cap,"%s?%s",e->manifest,e->query):snprintf(out,cap,"%s",e->manifest);
 if(n<0||(size_t)n>=cap){wipe(out,cap);return -1;}return n;
}
int epic_cdn_chunk_url(const EpicCdnEntry *e,const char *path,int with_query,char *out,size_t cap){
 if(!e||!path||!out||!cap||!e->base[0]||!path[0]||path[0]=='/'||strstr(path,"..")||strstr(path,"//")||path[strlen(path)-1]=='/')return -1;
 for(const char *c=path;*c;++c)if(!((*c>='a'&&*c<='z')||(*c>='A'&&*c<='Z')||(*c>='0'&&*c<='9')||strchr("._-/",*c)))return -1;
 int n=with_query&&e->query[0]?snprintf(out,cap,"%s/%s?%s",e->base,path,e->query):snprintf(out,cap,"%s/%s",e->base,path);
 if(n<0||(size_t)n>=cap){wipe(out,cap);return -1;}return n;
}
