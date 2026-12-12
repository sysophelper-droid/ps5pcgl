/* SPDX-License-Identifier: GPL-3.0-or-later
 * ASan/UBSan harness for steam_chunk_process and the vendored LZMA/zstd decoders.
 *   encrypt <key hex> <iv hex> (<plain file> <out file>)...   Steam symmetric encryption (test-only)
 *   run <case file>...       one JSON line per case: rc, sha1 of output, output zeroed on failure
 *   lzma <props hex> <in file> <out size>   steam_lzma_decode directly
 *   zstd <in file> <out size>               steam_zstd_decode directly
 *   bench <case file> <rounds>              throughput of steam_chunk_process
 * "run" also checks steam_chunk_process_inplace on a copy ("inplace":1 = same rc and output).
 * Case file: key[32] sha[20] u32 checksum, u32 size_original, u32 size_compressed, data. */
#include "steam_cdn.h"
#include "steam_crypto.h"
#include "steam_lzma.h"
#include "steam_zstd.h"
#include "memory_budget.h"
#include <mbedtls/aes.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
static unsigned char *load(const char *path,size_t *size){
 FILE *f=fopen(path,"rb");if(!f)return NULL;fseek(f,0,SEEK_END);long n=ftell(f);fseek(f,0,SEEK_SET);
 unsigned char *p=malloc(n>0?(size_t)n:1);if(p&&n>0&&fread(p,1,(size_t)n,f)!=(size_t)n){free(p);p=NULL;}fclose(f);*size=(size_t)(n>0?n:0);return p;
}
static int unhex(const char *s,unsigned char *out,size_t n){if(strlen(s)!=2*n)return -1;for(size_t i=0;i<n;++i){unsigned v;if(sscanf(s+2*i,"%2x",&v)!=1)return -1;out[i]=(unsigned char)v;}return 0;}
static uint32_t rd32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static void sha_hex(const unsigned char *p,size_t n,char out[41]){unsigned char d[20];if(steam_sha1(p,n,d)){strcpy(out,"error");return;}steam_hex(d,20,out);}
static int encrypt(const char *key_hex,const char *iv_hex,const char *in,const char *out){
 unsigned char key[32],iv[16],eiv[16];size_t n;if(unhex(key_hex,key,32)||unhex(iv_hex,iv,16))return 2;
 unsigned char *plain=load(in,&n);if(!plain)return 2;size_t padded=(n/16+1)*16;unsigned char *buf=malloc(padded),*ct=malloc(padded+16);
 memcpy(buf,plain,n);memset(buf+n,(int)(padded-n),padded-n);
 mbedtls_aes_context aes;mbedtls_aes_init(&aes);int rc=mbedtls_aes_setkey_enc(&aes,key,256)||mbedtls_aes_crypt_ecb(&aes,MBEDTLS_AES_ENCRYPT,iv,eiv);
 memcpy(ct,eiv,16);if(!rc)rc=mbedtls_aes_crypt_cbc(&aes,MBEDTLS_AES_ENCRYPT,padded,iv,buf,ct+16);mbedtls_aes_free(&aes);
 FILE *f=fopen(out,"wb");if(!f||fwrite(ct,1,padded+16,f)!=padded+16)rc=1;if(f)fclose(f);free(plain);free(buf);free(ct);return rc?2:0;
}
static int run_case(const char *path,int print){
 size_t n;unsigned char *file=load(path,&n);if(!file||n<64){free(file);printf("{\"error\":\"case\"}\n");return 2;}
 SteamChunkRef ref;memset(&ref,0,sizeof(ref));memcpy(ref.sha,file+32,20);ref.checksum=rd32(file+52);ref.size_original=rd32(file+56);ref.size_compressed=rd32(file+60);
 size_t size=n-64;
 /* Exact-size heap blocks so ASan sees any byte written past a buffer. */
 unsigned char *data=malloc(size?size:1),*scratch=malloc(size?size:1),*out=malloc(ref.size_original?ref.size_original:1);
 memcpy(data,file+64,size);memset(out,0xA5,ref.size_original);
 int rc=steam_chunk_process(data,size,file,&ref,scratch,out);
 int zeroed=1;for(size_t i=0;i<ref.size_original;++i)if(out[i]){zeroed=0;break;}
 char sha[41]="";if(!rc)sha_hex(out,ref.size_original,sha);
 /* steam_chunk_process_inplace (download pipeline) must give the same result and output. */
 int same=1;
 if(print){unsigned char *copy=malloc(size?size:1),*out2=malloc(ref.size_original?ref.size_original:1);memcpy(copy,file+64,size);memset(out2,0x5A,ref.size_original);
  int rc2=steam_chunk_process_inplace(copy,size,file,&ref,out2);
  same=rc2==rc&&(!ref.size_original||ref.size_original>STEAM_CHUNK_MAX_SIZE||!memcmp(out,out2,ref.size_original));free(copy);free(out2);}
 if(print)printf("{\"rc\":%d,\"sha\":\"%s\",\"zeroed\":%d,\"inplace\":%d}\n",rc,sha,zeroed,same);
 free(file);free(data);free(scratch);free(out);return 0;
}
static int codec(int lzma,const char *props_hex,const char *in,const char *size_text){
 unsigned char props[5]={0};size_t n;if(lzma&&unhex(props_hex,props,5))return 2;unsigned char *p=load(in,&n);if(!p)return 2;
 size_t outn=(size_t)strtoull(size_text,NULL,10);unsigned char *out=malloc(outn?outn:1);
 errno=0;int rc=lzma?steam_lzma_decode(props,p,n,out,outn):steam_zstd_decode(p,n,out,outn);int e=rc?errno:0;
 char sha[41]="";if(!rc)sha_hex(out,outn,sha);
 printf("{\"rc\":%d,\"errno\":\"%s\",\"sha\":\"%s\"}\n",rc,e==EINVAL?"EINVAL":e==EILSEQ?"EILSEQ":e==ENOMEM?"ENOMEM":e?"other":"",sha);
 free(p);free(out);return 0;
}
static int bench(const char *path,int rounds){
 struct timespec a,b;clock_gettime(CLOCK_MONOTONIC,&a);for(int i=0;i<rounds;++i)run_case(path,0);clock_gettime(CLOCK_MONOTONIC,&b);
 printf("{\"seconds\":%.6f}\n",(double)(b.tv_sec-a.tv_sec)+(double)(b.tv_nsec-a.tv_nsec)/1e9);return 0;
}
int main(int argc,char **argv){
 if(argc<2)return 2;int rc=0;
 if(!strcmp(argv[1],"encrypt")&&argc>=6&&argc%2==0)for(int i=4;i<argc;i+=2)rc|=encrypt(argv[2],argv[3],argv[i],argv[i+1]);
 else if(!strcmp(argv[1],"run"))for(int i=2;i<argc;++i)rc|=run_case(argv[i],1);
 else if(!strcmp(argv[1],"lzma")&&argc==5)rc=codec(1,argv[2],argv[3],argv[4]);
 else if(!strcmp(argv[1],"zstd")&&argc==4)rc=codec(0,NULL,argv[2],argv[3]);
 else if(!strcmp(argv[1],"bench")&&argc==4)rc=bench(argv[2],atoi(argv[3]));
 else return 2;
 MemoryStats s;memory_stats(&s);printf("{\"memory_current\":%llu,\"memory_peak\":%llu}\n",(unsigned long long)s.current,(unsigned long long)s.peak);
 return rc;
}
