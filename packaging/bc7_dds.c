/* SPDX-License-Identifier: GPL-3.0-or-later
 * Home screen backgrounds (docs/PACKAGING.md "Tło na ekranie głównym"): raw RGBA8 -> BC7_UNORM DDS (DX10 header), the format
 * of sce_sys/pic0.dds (background of the selected tile) and pic1.dds (launch transition): 3840x2160, one surface, one mip.
 * Host tool, built by scripts/native_app.py. Every block uses BC7 mode 6 (one subset, RGBA 7.7.7.7 endpoints + unique
 * p-bits, 4-bit indices): principal-axis endpoints, one least-squares refinement, p-bit 1 so opaque alpha stays 255.
 * Usage: bc7_dds <width> <height> <in.rgba> <out.dds>   (width, height multiples of 4, <= 8192) */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const int W4[16]={0,4,9,13,17,21,26,30,34,38,43,47,51,55,60,64};
typedef struct { uint64_t lo,hi; int at; } Bits;
static void put(Bits *b,unsigned value,int count){
    for(int i=0;i<count;++i,++b->at){uint64_t bit=(uint64_t)(value>>i&1u);if(b->at<64)b->lo|=bit<<b->at;else b->hi|=bit<<(b->at-64);}}
static int clampi(int v,int lo,int hi){return v<lo?lo:v>hi?hi:v;}
/* 7-bit endpoint with p-bit 1: reconstructs to (c<<1)|1 */
static int q7(float v){return clampi((int)lrintf((v-1.0f)*0.5f),0,127);}
static int interp(int e0,int e1,int w){return ((64-w)*e0+w*e1+32)>>6;}

/* Indices for endpoints e[2][4] (8-bit), total squared error. */
static long indices(const uint8_t px[16][4],const int e[2][4],int idx[16]){
    long total=0;
    for(int i=0;i<16;++i){long best=-1;int bi=0;
        for(int k=0;k<16;++k){long err=0;for(int c=0;c<4;++c){int d=interp(e[0][c],e[1][c],W4[k])-px[i][c];err+=(long)d*d;}
            if(best<0||err<best){best=err;bi=k;}}
        idx[i]=bi;total+=best;}
    return total;}
static void quantize(const float f[2][4],int q[2][4],int e[2][4]){
    for(int j=0;j<2;++j)for(int c=0;c<4;++c){q[j][c]=q7(f[j][c]<0?0:f[j][c]>255?255:f[j][c]);e[j][c]=q[j][c]<<1|1;}}

static void encode_block(const uint8_t px[16][4],uint8_t out[16]){
    float mean[4]={0},cov[4][4]={{0}};
    for(int i=0;i<16;++i)for(int c=0;c<4;++c)mean[c]+=px[i][c]/16.0f;
    for(int i=0;i<16;++i)for(int a=0;a<4;++a)for(int b=0;b<4;++b)cov[a][b]+=(px[i][a]-mean[a])*(px[i][b]-mean[b]);
    float axis[4]={1,1,1,0.25f};
    for(int it=0;it<8;++it){float n[4]={0},len=0;for(int a=0;a<4;++a){for(int b=0;b<4;++b)n[a]+=cov[a][b]*axis[b];len+=n[a]*n[a];}
        if(len<1e-12f)break;len=sqrtf(len);for(int a=0;a<4;++a)axis[a]=n[a]/len;}
    float lo=0,hi=0;
    for(int i=0;i<16;++i){float t=0;for(int c=0;c<4;++c)t+=(px[i][c]-mean[c])*axis[c];if(t<lo)lo=t;if(t>hi)hi=t;}
    float f[2][4];for(int c=0;c<4;++c){f[0][c]=mean[c]+lo*axis[c];f[1][c]=mean[c]+hi*axis[c];}
    int q[2][4],e[2][4],idx[16];quantize(f,q,e);long err=indices(px,e,idx);
    /* One least-squares pass: endpoints that best fit the chosen weights. */
    float aa=0,ab=0,bb=0,ax[4]={0},bx[4]={0};
    for(int i=0;i<16;++i){float w=W4[idx[i]]/64.0f,a=1-w;aa+=a*a;ab+=a*w;bb+=w*w;for(int c=0;c<4;++c){ax[c]+=a*px[i][c];bx[c]+=w*px[i][c];}}
    float det=aa*bb-ab*ab;
    if(fabsf(det)>1e-6f){float g[2][4];for(int c=0;c<4;++c){g[0][c]=(ax[c]*bb-bx[c]*ab)/det;g[1][c]=(bx[c]*aa-ax[c]*ab)/det;}
        int q2[2][4],e2[2][4],idx2[16];quantize(g,q2,e2);long err2=indices(px,e2,idx2);
        if(err2<err){memcpy(q,q2,sizeof(q));memcpy(e,e2,sizeof(e));memcpy(idx,idx2,sizeof(idx));}}
    if(idx[0]&8){for(int c=0;c<4;++c){int t=q[0][c];q[0][c]=q[1][c];q[1][c]=t;}for(int i=0;i<16;++i)idx[i]=15-idx[i];}   /* anchor MSB 0 */
    Bits b={0,0,0};put(&b,1u<<6,7);
    for(int c=0;c<4;++c){put(&b,(unsigned)q[0][c],7);put(&b,(unsigned)q[1][c],7);}
    put(&b,1,1);put(&b,1,1);
    put(&b,(unsigned)idx[0],3);for(int i=1;i<16;++i)put(&b,(unsigned)idx[i],4);
    for(int i=0;i<8;++i){out[i]=(uint8_t)(b.lo>>(8*i));out[8+i]=(uint8_t)(b.hi>>(8*i));}}

static void u32(uint8_t *p,uint32_t v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);p[2]=(uint8_t)(v>>16);p[3]=(uint8_t)(v>>24);}
int main(int argc,char **argv){
    if(argc!=5){fprintf(stderr,"usage: bc7_dds <width> <height> <in.rgba> <out.dds>\n");return 2;}
    long w=strtol(argv[1],NULL,10),h=strtol(argv[2],NULL,10);
    if(w<4||h<4||w>8192||h>8192||w%4||h%4){fprintf(stderr,"bc7_dds: bad size\n");return 2;}
    size_t n=(size_t)w*(size_t)h*4u;uint8_t *rgba=malloc(n);FILE *in=fopen(argv[3],"rb");
    if(!rgba||!in||fread(rgba,1,n,in)!=n||fgetc(in)!=EOF){fprintf(stderr,"bc7_dds: input must be exactly %zu bytes\n",n);return 1;}
    fclose(in);
    size_t blocks=(size_t)(w/4)*(size_t)(h/4);uint8_t *data=malloc(blocks*16u);if(!data)return 1;
    for(long by=0;by<h/4;++by)for(long bx=0;bx<w/4;++bx){uint8_t px[16][4];
        for(int y=0;y<4;++y)for(int x=0;x<4;++x)memcpy(px[y*4+x],rgba+(((size_t)(by*4+y)*(size_t)w)+(size_t)(bx*4+x))*4u,4);
        encode_block(px,data+((size_t)by*(size_t)(w/4)+(size_t)bx)*16u);}
    /* DDS_HEADER + DDS_HEADER_DXT10, as in the PS5 pic0.dds/pic1.dds files: CAPS|HEIGHT|WIDTH|PIXELFORMAT|MIPMAPCOUNT|LINEARSIZE,
     * depth 1, one mip, FOURCC "DX10", DDSCAPS_TEXTURE; DXGI_FORMAT_BC7_UNORM (98), TEXTURE2D, array 1, alpha mode straight. */
    uint8_t head[148]={0};memcpy(head,"DDS ",4);u32(head+4,124);u32(head+8,0xA1007u);u32(head+12,(uint32_t)h);u32(head+16,(uint32_t)w);
    u32(head+20,(uint32_t)(blocks*16u));u32(head+24,1);u32(head+28,1);u32(head+76,32);u32(head+80,4);memcpy(head+84,"DX10",4);
    u32(head+108,0x1000u);u32(head+128,98);u32(head+132,3);u32(head+140,1);u32(head+144,1);
    FILE *out=fopen(argv[4],"wb");
    if(!out||fwrite(head,1,sizeof(head),out)!=sizeof(head)||fwrite(data,1,blocks*16u,out)!=blocks*16u||fclose(out)){fprintf(stderr,"bc7_dds: write failed\n");return 1;}
    free(data);free(rgba);return 0;}
