/* SPDX-License-Identifier: GPL-3.0-or-later
 * ASan/UBSan harness for epic_chunk.c. One JSON line per command (plus memory_current).
 *   header <file>
 *   decode <file> <flags> <guid|-> <sha1|-> <rolling|-> <window|-> <key|-> [capacity]
 *   roll <file>                                   rolling hash of the whole file
 *   gcm <key> <nonce> <in> <out>                  AES-GCM encrypt (test-only): out = ciphertext || tag
 *   build <guid> <in> <window> <version> <secret|-> <key|-> <out>
 *   assemble <spec.json> <out>                    see tests/test_epic_chunk.py
 *   path <manifest version> <group> <hash hex> <guid> <secret|->
 *   group <guid>
 *   cdn <json file> <attempts> <chunk path>
 *   overlap <file>                                decode with out overlapping the input (must be E_ARG, input intact)
 * GUIDs are 32 hex digits ("%08X" per u32, epic_guid_hex). */
#include "epic_chunk.h"
#include "memory_budget.h"
#include "../third_party/cjson/cJSON.h"
#include <mbedtls/gcm.h>
#include <mbedtls/sha1.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static unsigned char *load(const char *path,size_t *size){
 FILE *f=fopen(path,"rb");if(!f)return NULL;fseek(f,0,SEEK_END);long n=ftell(f);fseek(f,0,SEEK_SET);
 unsigned char *p=malloc(n>0?(size_t)n:1);if(p&&n>0&&fread(p,1,(size_t)n,f)!=(size_t)n){free(p);p=NULL;}fclose(f);*size=(size_t)(n>0?n:0);return p;
}
static int save(const char *path,const unsigned char *p,size_t n){FILE *f=fopen(path,"wb");if(!f)return -1;int rc=n&&fwrite(p,1,n,f)!=n?-1:0;fclose(f);return rc;}
static int unhex(const char *s,unsigned char *out,size_t n){if(strlen(s)!=2*n)return -1;for(size_t i=0;i<n;++i){unsigned v;if(sscanf(s+2*i,"%2x",&v)!=1)return -1;out[i]=(unsigned char)v;}return 0;}
static int guid_arg(const char *s,uint32_t g[4]){if(strlen(s)!=32)return -1;for(int i=0;i<4;++i){char w[9];memcpy(w,s+8*i,8);w[8]=0;char *e;g[i]=(uint32_t)strtoul(w,&e,16);if(*e)return -1;}return 0;}
static void hex(const unsigned char *p,size_t n,char *out){static const char X[]="0123456789abcdef";for(size_t i=0;i<n;++i){out[2*i]=X[p[i]>>4];out[2*i+1]=X[p[i]&15];}out[2*n]=0;}
static void sha_hex(const unsigned char *p,size_t n,char out[41]){unsigned char d[20];mbedtls_sha1(p,n,d);hex(d,20,out);}
static unsigned long long mem(void){MemoryStats s;memory_stats(&s);return (unsigned long long)s.current;}
static void print_header(const EpicChunkHeader *h){
 char g[33],sg[33],sh[41],tg[33];epic_guid_hex(h->guid,g);epic_guid_hex(h->secret_guid,sg);hex(h->sha1,20,sh);hex(h->tag,16,tg);
 printf("\"version\":%u,\"header_size\":%u,\"compressed_size\":%u,\"uncompressed_size\":%u,\"guid\":\"%s\",\"rolling\":\"%016llx\",\"stored_as\":%u,\"hash_type\":%u,\"sha1\":\"%s\",\"secret_guid\":\"%s\",\"tag\":\"%s\"",
  h->version,h->header_size,h->compressed_size,h->uncompressed_size,g,(unsigned long long)h->rolling,h->stored_as,h->hash_type,sh,sg,tg);
}
static int cmd_header(const char *path){
 size_t n;unsigned char *d=load(path,&n);if(!d)return 2;EpicChunkHeader h;int rc=epic_chunk_parse_header(d,n,&h);
 printf("{\"rc\":%d,",rc);print_header(&h);printf(",\"memory_current\":%llu}\n",mem());free(d);return 0;
}
static int cmd_decode(int argc,char **argv){
 if(argc<9)return 2;size_t n;unsigned char *d=load(argv[2],&n);if(!d)return 2;
 EpicChunkExpect x;memset(&x,0,sizeof(x));x.flags=(unsigned)strtoul(argv[3],NULL,0);unsigned char key[32];
 if(strcmp(argv[4],"-")&&guid_arg(argv[4],x.guid))return 2;
 if(strcmp(argv[5],"-")&&unhex(argv[5],x.sha1,20))return 2;
 if(strcmp(argv[6],"-"))x.rolling=strtoull(argv[6],NULL,16);
 if(strcmp(argv[7],"-"))x.window_size=(uint32_t)strtoul(argv[7],NULL,0);
 if(strcmp(argv[8],"-")){x.key_size=strlen(argv[8])/2;if(x.key_size>32||unhex(argv[8],key,x.key_size))return 2;x.key=key;}
 size_t cap=argc>9?strtoul(argv[9],NULL,0):EPIC_CHUNK_MAX_WINDOW;
 /* Exact-size managed buffers: ASan sees any write past them; the input is a copy so overlap is impossible. */
 unsigned char *in=malloc(n?n:1);memcpy(in,d,n);unsigned char *out=malloc(cap?cap:1);memset(out,0xA5,cap);
 size_t got=0;EpicChunkHeader h;int rc=epic_chunk_decode(in,n,&x,out,cap,&got,&h);
 char sh[41];sha_hex(out,got,sh);int wiped=1;if(rc){size_t lim=h.uncompressed_size<cap?h.uncompressed_size:cap;for(size_t i=0;i<lim&&i<cap;++i)if(out[i]&&out[i]!=0xA5){wiped=0;break;}}
 printf("{\"rc\":%d,\"size\":%zu,\"out_sha1\":\"%s\",\"wiped\":%d,",rc,got,sh,wiped);print_header(&h);printf(",\"memory_current\":%llu}\n",mem());
 free(in);free(out);free(d);return 0;
}
static int cmd_overlap(const char *path){
 size_t n;unsigned char *d=load(path,&n);if(!d)return 2;unsigned char *copy=malloc(n?n:1);memcpy(copy,d,n);size_t got=0;
 int a=epic_chunk_decode(d,n,NULL,d,n,&got,NULL),b=n>8?epic_chunk_decode(d+8,n-8,NULL,d,n,&got,NULL):-1,c=n>8?epic_chunk_decode(d,n-8,NULL,d+8,n-8,&got,NULL):-1;
 printf("{\"rc\":[%d,%d,%d],\"intact\":%d,\"memory_current\":%llu}\n",a,b,c,!memcmp(copy,d,n),mem());free(copy);free(d);return 0;
}
static int cmd_roll(const char *path){size_t n;unsigned char *d=load(path,&n);if(!d)return 2;
 uint64_t a=epic_rolling_hash(d,n),b=epic_rolling_hash_update(epic_rolling_hash_update(0,d,n/3),d+n/3,n-n/3);
 printf("{\"rolling\":\"%016llx\",\"split\":\"%016llx\"}\n",(unsigned long long)a,(unsigned long long)b);free(d);return 0;}
static int cmd_gcm(char **argv){
 unsigned char key[32],nonce[12];size_t ks=strlen(argv[2])/2;if(ks>32||unhex(argv[2],key,ks)||unhex(argv[3],nonce,12))return 2;
 size_t n;unsigned char *d=load(argv[4],&n);if(!d)return 2;unsigned char *o=malloc(n+16);
 mbedtls_gcm_context g;mbedtls_gcm_init(&g);int rc=mbedtls_gcm_setkey(&g,MBEDTLS_CIPHER_ID_AES,key,(unsigned)ks*8);
 if(!rc)rc=mbedtls_gcm_crypt_and_tag(&g,MBEDTLS_GCM_ENCRYPT,n,nonce,12,NULL,0,d,o,16,o+n);mbedtls_gcm_free(&g);
 if(!rc)rc=save(argv[5],o,n+16);printf("{\"rc\":%d}\n",rc);free(d);free(o);return 0;
}
static int cmd_build(char **argv){
 uint32_t g[4],sg[4];unsigned char key[32];size_t ks=0;if(guid_arg(argv[2],g))return 2;
 int has_sg=strcmp(argv[6],"-")!=0;if(has_sg&&guid_arg(argv[6],sg))return 2;
 if(strcmp(argv[7],"-")){ks=strlen(argv[7])/2;if(ks>32||unhex(argv[7],key,ks))return 2;}
 size_t n;unsigned char *d=load(argv[3],&n);if(!d)return 2;uint32_t w=(uint32_t)strtoul(argv[4],NULL,0);
 size_t cap=EPIC_CHUNK_MAX_HEADER+(size_t)w;unsigned char *o=malloc(cap);size_t got=0;
 int rc=epic_chunk_build(g,d,n,w,(unsigned)strtoul(argv[5],NULL,0),has_sg?sg:NULL,ks?key:NULL,ks,o,cap,&got);
 if(!rc)save(argv[8],o,got);printf("{\"rc\":%d,\"size\":%zu,\"memory_current\":%llu}\n",rc,got,mem());free(d);free(o);return 0;
}
/* assemble spec: {"file_size":N|-1,"sha1":hex|null,"max_window":N,"fail_write_at":N|-1,"fail_fetch":guid|null,
 *  "chunks":[{"guid":hex,"file":path,"flags":N,"sha1":hex|null,"rolling":hex|null,"key":hex|null,"lie_guid":hex|null}],
 *  "parts":[[guid,offset,size],...]} */
typedef struct {cJSON *chunks;unsigned char *raw;size_t raw_size;FILE *out;long fail_write_at;unsigned writes;const char *fail_fetch;unsigned char key[32];} Ctx;
static int fetch(void *c,const uint32_t guid[4],EpicChunkExpect *x,const unsigned char **data,size_t *size){
 Ctx *k=c;char g[33];epic_guid_hex(guid,g);if(k->fail_fetch&&!strcmp(k->fail_fetch,g))return -1;cJSON *it;
 cJSON_ArrayForEach(it,k->chunks){
  const char *id=cJSON_GetObjectItem(it,"guid")->valuestring;if(strcmp(id,g))continue;
  free(k->raw);k->raw=load(cJSON_GetObjectItem(it,"file")->valuestring,&k->raw_size);if(!k->raw)return -1;
  cJSON *f=cJSON_GetObjectItem(it,"flags"),*s=cJSON_GetObjectItem(it,"sha1"),*r=cJSON_GetObjectItem(it,"rolling"),*key=cJSON_GetObjectItem(it,"key"),*lie=cJSON_GetObjectItem(it,"lie_guid");
  if(cJSON_IsNumber(f))x->flags=(unsigned)f->valuedouble; /* may try to drop EXPECT_GUID */
  if(cJSON_IsString(s))unhex(s->valuestring,x->sha1,20);
  if(cJSON_IsString(r))x->rolling=strtoull(r->valuestring,NULL,16);
  if(cJSON_IsString(key)){x->key_size=strlen(key->valuestring)/2;unhex(key->valuestring,k->key,x->key_size);x->key=k->key;}
  if(cJSON_IsString(lie))guid_arg(lie->valuestring,x->guid);
  *data=k->raw;*size=k->raw_size;return 0;
 }
 return -1;
}
static int write_cb(void *c,uint64_t off,const unsigned char *p,size_t n){
 Ctx *k=c;if(k->fail_write_at>=0&&(long)k->writes==k->fail_write_at)return -1;++k->writes;
 if(fseek(k->out,(long)off,SEEK_SET))return -1;return fwrite(p,1,n,k->out)==n?0:-1;
}
static int cmd_assemble(char **argv){
 size_t n;unsigned char *d=load(argv[2],&n);if(!d)return 2;cJSON *spec=cJSON_ParseWithLength((const char *)d,n);free(d);if(!spec)return 2;
 Ctx k;memset(&k,0,sizeof(k));k.chunks=cJSON_GetObjectItem(spec,"chunks");k.out=fopen(argv[3],"wb");if(!k.out)return 2;
 cJSON *fw=cJSON_GetObjectItem(spec,"fail_write_at"),*ff=cJSON_GetObjectItem(spec,"fail_fetch"),*fs=cJSON_GetObjectItem(spec,"file_size"),*sh=cJSON_GetObjectItem(spec,"sha1"),*mw=cJSON_GetObjectItem(spec,"max_window");
 k.fail_write_at=cJSON_IsNumber(fw)?(long)fw->valuedouble:-1;k.fail_fetch=cJSON_IsString(ff)?ff->valuestring:NULL;
 uint64_t file_size=cJSON_IsNumber(fs)&&fs->valuedouble>=0?(uint64_t)fs->valuedouble:UINT64_MAX;
 uint8_t fsha[20];int has_sha=cJSON_IsString(sh)&&!unhex(sh->valuestring,fsha,20);
 cJSON *ps=cJSON_GetObjectItem(spec,"parts"),*p;size_t count=(size_t)cJSON_GetArraySize(ps);
 EpicChunkPart *parts=calloc(count?count:1,sizeof(*parts));size_t i=0;
 cJSON_ArrayForEach(p,ps){guid_arg(cJSON_GetArrayItem(p,0)->valuestring,parts[i].guid);parts[i].offset=(uint32_t)cJSON_GetArrayItem(p,1)->valuedouble;parts[i].size=(uint32_t)cJSON_GetArrayItem(p,2)->valuedouble;++i;}
 EpicAssembleStats st;int rc=epic_chunk_assemble(parts,count,file_size,has_sha?fsha:NULL,cJSON_IsNumber(mw)?(size_t)mw->valuedouble:0,fetch,write_cb,&k,&st);
 fclose(k.out);printf("{\"rc\":%d,\"written\":%llu,\"fetched\":%u,\"decoded\":%u,\"reused\":%u,\"failed_part\":%d,\"memory_current\":%llu}\n",
  rc,(unsigned long long)st.written,st.fetched,st.decoded,st.reused,st.failed_part,mem());
 free(parts);free(k.raw);cJSON_Delete(spec);return 0;
}
static int cmd_path(char **argv){
 uint32_t g[4],sg[4];if(guid_arg(argv[5],g))return 2;int has=strcmp(argv[6],"-")!=0;if(has&&guid_arg(argv[6],sg))return 2;
 char out[256];int n=epic_chunk_path((unsigned)atoi(argv[2]),(unsigned)atoi(argv[3]),strtoull(argv[4],NULL,16),g,has?sg:NULL,out,sizeof(out));
 char small[16];int m=epic_chunk_path((unsigned)atoi(argv[2]),(unsigned)atoi(argv[3]),strtoull(argv[4],NULL,16),g,has?sg:NULL,small,sizeof(small));
 printf("{\"n\":%d,\"path\":\"%s\",\"small\":%d}\n",n,n>=0?out:"",m);return 0;
}
static int cmd_group(const char *s){uint32_t g[4];if(guid_arg(s,g))return 2;char h[33];epic_guid_hex(g,h);printf("{\"group\":%u,\"hex\":\"%s\"}\n",epic_chunk_group(g),h);return 0;}
static void jstr(const char *s){putchar('"');for(;*s;++s){if(*s=='"'||*s=='\\')putchar('\\');putchar(*s);}putchar('"');}
static int cmd_cdn(char **argv){
 size_t n;unsigned char *d=load(argv[2],&n);if(!d)return 2;EpicCdnList l;int rc=epic_cdn_parse((const char *)d,n,&l);free(d);
 char sh[41];hex(l.manifest_sha1,20,sh);
 printf("{\"rc\":%d,\"count\":%u,\"base_count\":%u,\"rejected\":%u,\"has_sha1\":%d,\"sha1\":\"%s\",\"preloaded\":%d,\"entries\":[",rc,l.count,l.base_count,l.rejected,l.has_sha1,sh,l.preloaded);
 for(unsigned i=0;i<l.count;++i){char u[2048];if(i)putchar(',');printf("{\"base\":");jstr(l.entry[i].base);printf(",\"query\":");jstr(l.entry[i].query);
  printf(",\"manifest_url\":");int m=epic_cdn_manifest_url(&l.entry[i],u,sizeof(u));jstr(m>=0?u:"");
  printf(",\"chunk\":");m=epic_cdn_chunk_url(&l.entry[i],argv[4],1,u,sizeof(u));jstr(m>=0?u:"");
  printf(",\"chunk_plain\":");m=epic_cdn_chunk_url(&l.entry[i],argv[4],0,u,sizeof(u));jstr(m>=0?u:"");
  char tiny[24];printf(",\"tiny\":%d}",epic_cdn_chunk_url(&l.entry[i],argv[4],1,tiny,sizeof(tiny)));}
 printf("],\"picks\":[");unsigned a=(unsigned)atoi(argv[3]);
 for(unsigned i=0;i<a;++i){const EpicCdnEntry *e=epic_cdn_pick(&l,i);if(i)putchar(',');if(e)jstr(e->base);else printf("null");}
 epic_cdn_clear(&l);unsigned char z=0;for(size_t i=0;i<sizeof(l);++i)z|=((unsigned char *)&l)[i];
 printf("],\"cleared\":%d}\n",!z);return 0;
}
int main(int argc,char **argv){
 if(argc<3)return 2;const char *c=argv[1];
 if(!strcmp(c,"header"))return cmd_header(argv[2]);
 if(!strcmp(c,"decode"))return cmd_decode(argc,argv);
 if(!strcmp(c,"overlap"))return cmd_overlap(argv[2]);
 if(!strcmp(c,"roll"))return cmd_roll(argv[2]);
 if(!strcmp(c,"gcm")&&argc==6)return cmd_gcm(argv);
 if(!strcmp(c,"build")&&argc==9)return cmd_build(argv);
 if(!strcmp(c,"assemble")&&argc==4)return cmd_assemble(argv);
 if(!strcmp(c,"path")&&argc==7)return cmd_path(argv);
 if(!strcmp(c,"group"))return cmd_group(argv[2]);
 if(!strcmp(c,"cdn")&&argc==5)return cmd_cdn(argv);
 return 2;
}
