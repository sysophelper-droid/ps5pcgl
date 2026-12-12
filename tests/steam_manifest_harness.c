/* SPDX-License-Identifier: GPL-3.0-or-later
 * Host harness for steam_manifest.c: JSON summaries for tests/test_steam_manifest.py,
 * a Steam-format encryptor for synthetic fixtures, allocation-failure hooks and
 * (with -DMANIFEST_FUZZ_MAIN) a deterministic malformed-input corpus under ASan/UBSan. */
#include "steam_manifest.h"
#include "steam_transport.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <mbedtls/aes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int last_event=-1,last_result,last_error;
void diag_emit(diag_event event,int result,int error){last_event=(int)event;last_result=result;last_error=error;}
int harness_last_reason(void){return last_event==DIAG_DEPOT_FAILED&&last_result==20?last_error:0;}
uint64_t harness_memory_current(void){MemoryStats s;memory_stats(&s);return s.current;}
uint64_t harness_memory_peak(void){MemoryStats s;memory_stats(&s);return s.peak;}

/* Allocation failure injection: steam_manifest.c may be compiled with
 * -Dmemory_alloc=harness_alloc (etc.); the Nth allocation then fails. */
static long fail_at=-1,alloc_count;
void harness_fail_allocation(long n){fail_at=n;alloc_count=0;}
long harness_allocations(void){return alloc_count;}
static int injected(void){return fail_at>=0&&alloc_count++==fail_at;}
void *harness_alloc(size_t n){if(injected())return NULL;return memory_alloc(n);}
void *harness_calloc(size_t c,size_t n){if(injected())return NULL;return memory_calloc(c,n);}
void *harness_realloc(void *p,size_t n){if(n&&injected())return NULL;return memory_realloc(p,n);}

/* Steam symmetric encryption (inverse of steam_symm_decrypt) for fixtures. */
int harness_encrypt(const unsigned char key[32],const unsigned char iv[16],const unsigned char *plain,size_t n,unsigned char *out,size_t cap,size_t *size){
 size_t padded=(n/16+1)*16;if(cap<16+padded)return -1;unsigned char *buf=malloc(padded),ivc[16];if(!buf)return -1;
 memcpy(buf,plain,n);memset(buf+n,(int)(padded-n),padded-n);memcpy(ivc,iv,16);
 mbedtls_aes_context aes;mbedtls_aes_init(&aes);int rc=mbedtls_aes_setkey_enc(&aes,key,256)||mbedtls_aes_crypt_ecb(&aes,MBEDTLS_AES_ENCRYPT,iv,out)||mbedtls_aes_crypt_cbc(&aes,MBEDTLS_AES_ENCRYPT,padded,ivc,buf,out+16);
 mbedtls_aes_free(&aes);free(buf);if(rc)return -1;*size=16+padded;return 0;
}

typedef struct {char *p;size_t n,cap;int overflow;} Out;
static void put(Out *o,const char *s,size_t n){if(o->n+n+1>o->cap){o->overflow=1;return;}memcpy(o->p+o->n,s,n);o->n+=n;o->p[o->n]=0;}
static void puts_(Out *o,const char *s){put(o,s,strlen(s));}
static void putf(Out *o,const char *fmt,unsigned long long v){char b[32];int n=snprintf(b,sizeof(b),fmt,v);put(o,b,(size_t)n);}
static void put_hex(Out *o,const unsigned char *d,size_t n){static const char h[]="0123456789abcdef";char b[2];puts_(o,"\"");for(size_t i=0;i<n;++i){b[0]=h[d[i]>>4];b[1]=h[d[i]&15];put(o,b,2);}puts_(o,"\"");}
static void put_str(Out *o,const char *s){
 puts_(o,"\"");for(const unsigned char *c=(const unsigned char *)s;*c;++c){if(*c=='"'||*c=='\\'){char b[2]={'\\',(char)*c};put(o,b,2);}else if(*c<32){char b[8];int n=snprintf(b,sizeof(b),"\\u%04x",*c);put(o,b,(size_t)n);}else put(o,(const char *)c,1);}puts_(o,"\"");
}
/* Parses and writes a JSON summary. Returns the parser result; the model is freed. */
int harness_parse(const unsigned char *body,size_t size,const unsigned char *key,char *json,size_t cap){
 SteamManifest m;last_event=-1;int rc=steam_manifest_parse(body,size,key,&m);Out o={json,0,cap,0};if(cap)json[0]=0;
 putf(&o,"{\"rc\":%lld",(unsigned long long)(long long)rc);
 if(!rc){
  putf(&o,",\"depot\":%llu",m.depot_id);putf(&o,",\"gid\":\"%llu\"",m.gid);putf(&o,",\"created\":%llu",m.creation_time);
  putf(&o,",\"encrypted\":%llu",m.filenames_encrypted);putf(&o,",\"original\":%llu",m.total_original);putf(&o,",\"compressed\":%llu",m.total_compressed);
  putf(&o,",\"chunk_count\":%llu",m.chunk_count);puts_(&o,",\"files\":[");
  for(uint32_t i=0;i<m.file_count;++i){const SteamManifestFile *f=&m.files[i];if(i)puts_(&o,",");
   puts_(&o,"{\"name\":");put_str(&o,f->name);puts_(&o,",\"link\":");if(f->link_target)put_str(&o,f->link_target);else puts_(&o,"null");
   putf(&o,",\"size\":%llu",f->size);putf(&o,",\"flags\":%llu",f->flags);puts_(&o,",\"sha\":");put_hex(&o,f->sha_content,20);
   puts_(&o,",\"found\":");puts_(&o,steam_manifest_find(&m,f->name)==f?"true":"false");puts_(&o,",\"chunks\":[");
   for(uint32_t k=0;k<f->chunk_count;++k){const SteamChunkRef *c=&m.chunks[f->chunk_first+k];if(k)puts_(&o,",");puts_(&o,"[");put_hex(&o,c->sha,20);putf(&o,",%llu",c->checksum);putf(&o,",%llu",c->offset);putf(&o,",%llu",c->size_original);putf(&o,",%llu]",c->size_compressed);}
   puts_(&o,"]}");
  }
  puts_(&o,"]");
 }
 putf(&o,",\"reason\":%llu}",(unsigned long long)harness_last_reason());
 steam_manifest_free(&m);
 /* The model must be fully released and the struct zeroed. */
 static const SteamManifest zero;if(memcmp(&m,&zero,sizeof(m)))return -1000;
 return o.overflow?-1001:rc;
}

#ifdef MANIFEST_FUZZ_MAIN
static uint32_t rng=0x5eed1234u;
static uint32_t next(void){rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;return rng;}
static unsigned char *load(const char *path,size_t *n){FILE *f=fopen(path,"rb");if(!f)return NULL;unsigned char *b=malloc(1<<20);*n=fread(b,1,1<<20,f);fclose(f);return b;}
/* argv: key-hex, then zipped seed files. Mutates bytes, truncates, extends. */
int main(int argc,char **argv){
 if(argc<3)return 2;unsigned char key[32];for(int i=0;i<32;++i){unsigned v;if(sscanf(argv[1]+2*i,"%2x",&v)!=1)return 2;key[i]=(unsigned char)v;}
 unsigned long runs=0,accepted=0;
 for(int a=2;a<argc;++a){size_t n=0;unsigned char *seed=load(argv[a],&n);if(!seed)return 2;unsigned char *buf=malloc(n+64);
  for(unsigned i=0;i<6000;++i){size_t m=n;memcpy(buf,seed,n);unsigned mode=next()%4;
   if(mode==0)for(unsigned j=0;j<1+next()%6;++j)buf[next()%m]^=(unsigned char)(1u<<(next()%8));
   else if(mode==1)m=next()%n;
   else if(mode==2){for(unsigned j=0;j<1+next()%3;++j)buf[next()%m]=(unsigned char)next();}
   else{m=n+next()%64;for(size_t j=n;j<m;++j)buf[j]=(unsigned char)next();}
   SteamManifest man;int rc=steam_manifest_parse(buf,m,(i&1)?key:NULL,&man);if(!rc)++accepted;steam_manifest_free(&man);++runs;
   if(harness_memory_current()){fprintf(stderr,"leak after run %lu\n",runs);return 1;}
  }
  free(buf);free(seed);
 }
 printf("{\"runs\":%lu,\"accepted\":%lu,\"managed_end\":%llu}\n",runs,accepted,(unsigned long long)harness_memory_current());
 return 0;
}
#endif
