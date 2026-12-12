/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_MD5_HASH_H
#define PS5PCGL_MD5_HASH_H
/* MD5 (RFC 1321) for GOG content checks (chunk compressedMd5/md5, file md5, Cloud hashes; GOG_DESIGN §3.5, §5.1). The
 * pinned Mbed TLS configuration (tls_config.h) has no MD5 and the network archive is shared by every build, so this is a
 * small header-only implementation (no link dependency): integrity checks only, never security. Written from the RFC. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
typedef struct {uint32_t s[4];uint64_t bytes;unsigned char block[64];} Md5;
static inline uint32_t md5_rol(uint32_t x,unsigned c){return (x<<c)|(x>>(32u-c));}
static inline void md5_block(Md5 *m,const unsigned char *p){
    static const uint32_t K[64]={
        0xd76aa478,0xe8c7b756,0x242070db,0xc1bdceee,0xf57c0faf,0x4787c62a,0xa8304613,0xfd469501,0x698098d8,0x8b44f7af,0xffff5bb1,0x895cd7be,0x6b901122,0xfd987193,0xa679438e,0x49b40821,
        0xf61e2562,0xc040b340,0x265e5a51,0xe9b6c7aa,0xd62f105d,0x02441453,0xd8a1e681,0xe7d3fbc8,0x21e1cde6,0xc33707d6,0xf4d50d87,0x455a14ed,0xa9e3e905,0xfcefa3f8,0x676f02d9,0x8d2a4c8a,
        0xfffa3942,0x8771f681,0x6d9d6122,0xfde5380c,0xa4beea44,0x4bdecfa9,0xf6bb4b60,0xbebfbc70,0x289b7ec6,0xeaa127fa,0xd4ef3085,0x04881d05,0xd9d4d039,0xe6db99e5,0x1fa27cf8,0xc4ac5665,
        0xf4292244,0x432aff97,0xab9423a7,0xfc93a039,0x655b59c3,0x8f0ccc92,0xffeff47d,0x85845dd1,0x6fa87e4f,0xfe2ce6e0,0xa3014314,0x4e0811a1,0xf7537e82,0xbd3af235,0x2ad7d2bb,0xeb86d391};
    static const unsigned char R[16]={7,12,17,22,5,9,14,20,4,11,16,23,6,10,15,21};
    uint32_t w[16],a=m->s[0],b=m->s[1],c=m->s[2],d=m->s[3];
    for(unsigned i=0;i<16;++i)w[i]=(uint32_t)p[4*i]|(uint32_t)p[4*i+1]<<8|(uint32_t)p[4*i+2]<<16|(uint32_t)p[4*i+3]<<24;
    for(unsigned i=0;i<64;++i){
        uint32_t f;unsigned g;
        if(i<16){f=(b&c)|(~b&d);g=i;}else if(i<32){f=(d&b)|(~d&c);g=(5u*i+1u)&15u;}else if(i<48){f=b^c^d;g=(3u*i+5u)&15u;}else{f=c^(b|~d);g=(7u*i)&15u;}
        uint32_t t=d;d=c;c=b;b=b+md5_rol(a+f+K[i]+w[g],R[(i/16u)*4u+(i&3u)]);a=t;
    }
    m->s[0]+=a;m->s[1]+=b;m->s[2]+=c;m->s[3]+=d;
}
static inline void md5_init(Md5 *m){m->s[0]=0x67452301u;m->s[1]=0xefcdab89u;m->s[2]=0x98badcfeu;m->s[3]=0x10325476u;m->bytes=0;}
static inline void md5_update(Md5 *m,const void *data,size_t n){
    const unsigned char *p=data;size_t have=(size_t)(m->bytes&63u);m->bytes+=n;
    if(have){size_t k=64-have;if(k>n)k=n;memcpy(m->block+have,p,k);p+=k;n-=k;have+=k;if(have<64)return;md5_block(m,m->block);}
    while(n>=64){md5_block(m,p);p+=64;n-=64;}
    if(n)memcpy(m->block,p,n);
}
static inline void md5_final(Md5 *m,unsigned char out[16]){
    uint64_t bits=m->bytes*8u;unsigned char pad[72];size_t have=(size_t)(m->bytes&63u),k=have<56?56-have:120-have;
    memset(pad,0,sizeof(pad));pad[0]=0x80;for(unsigned i=0;i<8;++i)pad[k+i]=(unsigned char)(bits>>(8*i));
    md5_update(m,pad,k+8);
    for(unsigned i=0;i<4;++i)for(unsigned j=0;j<4;++j)out[4*i+j]=(unsigned char)(m->s[i]>>(8*j));
    memset(m,0,sizeof(*m));
}
static inline void md5_bytes(const void *data,size_t n,unsigned char out[16]){Md5 m;md5_init(&m);md5_update(&m,data,n);md5_final(&m,out);}
#endif
