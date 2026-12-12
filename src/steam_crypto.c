/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(steam): Steam symmetric decrypt (AES-256 ECB IV + CBC) and Adler-32 | Symetryczne deszyfrowanie Steam (AES-256 ECB IV + CBC) i Adler-32 */
#include "steam_crypto.h"
#include <mbedtls/aes.h>
#include <mbedtls/sha1.h>
#include <string.h>
static void wipe(void *p,size_t n){volatile unsigned char *v=p;while(n--)*v++=0;}
int steam_symm_decrypt(const unsigned char key[32],const unsigned char *in,size_t in_size,unsigned char *out,size_t out_capacity,size_t *out_size){
 if(!key||!in||!out_size||in_size<32||(in_size-16)%16||out_capacity<in_size-16||(!out&&in_size>16))return -1;
 mbedtls_aes_context aes;mbedtls_aes_init(&aes);unsigned char iv[16];int rc=-1;size_t n=in_size-16;
 if(mbedtls_aes_setkey_dec(&aes,key,256)||mbedtls_aes_crypt_ecb(&aes,MBEDTLS_AES_DECRYPT,in,iv))goto done;
 if(mbedtls_aes_crypt_cbc(&aes,MBEDTLS_AES_DECRYPT,n,iv,in+16,out))goto done;
 {unsigned pad=out[n-1];if(!pad||pad>16||pad>n){wipe(out,n);goto done;}for(size_t i=n-pad;i<n;++i)if(out[i]!=pad){wipe(out,n);goto done;}*out_size=n-pad;rc=0;}
 done:wipe(iv,sizeof(iv));mbedtls_aes_free(&aes);return rc;
}
int steam_symm_decrypt_inplace(const unsigned char key[32],unsigned char *buf,size_t size,size_t *offset,size_t *out_size){
 if(!key||!buf||!offset||!out_size||size<32||(size-16)%16)return -1;
 mbedtls_aes_context aes;mbedtls_aes_init(&aes);unsigned char iv[16];int rc=-1;size_t n=size-16;unsigned char *p=buf+16;
 if(mbedtls_aes_setkey_dec(&aes,key,256)||mbedtls_aes_crypt_ecb(&aes,MBEDTLS_AES_DECRYPT,buf,iv))goto done;
 if(mbedtls_aes_crypt_cbc(&aes,MBEDTLS_AES_DECRYPT,n,iv,p,p))goto done;   /* input == output is supported by Mbed TLS */
 {unsigned pad=p[n-1];if(!pad||pad>16||pad>n){wipe(p,n);goto done;}for(size_t i=n-pad;i<n;++i)if(p[i]!=pad){wipe(p,n);goto done;}*offset=16;*out_size=n-pad;rc=0;}
 done:wipe(iv,sizeof(iv));mbedtls_aes_free(&aes);return rc;
}
uint32_t steam_adler32(const unsigned char *data,size_t size){
 uint32_t a=0,b=0;while(size){size_t n=size<5552?size:5552;size-=n;while(n--){a+=*data++;b+=a;}a%=65521;b%=65521;}return (b<<16)|a;
}
int steam_sha1(const unsigned char *data,size_t size,unsigned char digest[20]){return mbedtls_sha1(data,size,digest)?-1:0;}
void steam_hex(const unsigned char *data,size_t n,char *out){static const char h[]="0123456789abcdef";for(size_t i=0;i<n;++i){out[2*i]=h[data[i]>>4];out[2*i+1]=h[data[i]&15];}out[2*n]=0;}
