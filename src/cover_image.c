/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(library): Full-quality artwork decode (stb_image) and resampling for detail screens | Dekodowanie grafik w pełnej jakości (stb_image) i skalowanie na ekran szczegółów */
#include "memory_budget.h"
#include "cover_image.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <pthread.h>
#include <stdatomic.h>
#include <limits.h>
#include "performance.h"
typedef union {max_align_t align;size_t size;} ImageAllocation;
static size_t allocated;
static int allocation_failed;
static _Atomic uint32_t peak_bytes,maximum_us,decode_count,failed_count;
static void image_peak(void){uint32_t old=atomic_load(&peak_bytes);while(old<allocated&&!atomic_compare_exchange_weak(&peak_bytes,&old,(uint32_t)allocated)){} }
static pthread_mutex_t image_lock=PTHREAD_MUTEX_INITIALIZER;
/* stb peak for a 1200x1800 capsule (progressive JPEG: coefficients + planes + RGB output) stays
 * well under this; measured numbers in docs/GAME_COVERS.md. */
#define IMAGE_BUDGET (24u*1024u*1024u)
static void *image_malloc(size_t size) {
 if(size>IMAGE_BUDGET-allocated){allocation_failed=1;return NULL;}
 ImageAllocation *p=memory_alloc(sizeof(*p)+size);if(!p){allocation_failed=1;return NULL;}p->size=size;allocated+=size;image_peak();return p+1;
}
static void image_free(void *ptr) {if(ptr){ImageAllocation *p=(ImageAllocation *)ptr-1;allocated-=p->size;memory_free(p);}}
static void *image_realloc(void *ptr,size_t size) {
 if(!ptr)return image_malloc(size);ImageAllocation *p=(ImageAllocation *)ptr-1;size_t old=p->size;
 if(size>IMAGE_BUDGET-(allocated-old)){allocation_failed=1;return NULL;}
 ImageAllocation *next=memory_realloc(p,sizeof(*p)+size);if(!next){allocation_failed=1;return NULL;}next->size=size;allocated=allocated-old+size;image_peak();return next+1;
}
#define STBI_NO_THREAD_LOCALS
#define STBI_ASSERT(x) ((void)0)
#define STBI_MALLOC image_malloc
#define STBI_REALLOC image_realloc
#define STBI_FREE image_free
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_SIMD
#define STBI_MAX_DIMENSIONS 1920   /* hero artwork 1920x620; capsules stop at 1800 */
#define STB_IMAGE_IMPLEMENTATION
#include "../third_party/stb/stb_image.h"
static uint32_t failure_id(void){const char *message=stbi_failure_reason();uint32_t value=2166136261u;if(!message)return 0;while(*message){value^=(unsigned char)*message++;value*=16777619u;}return value&0x7fffffu;}

static const unsigned KIND_W[COVER_KIND_COUNT]={COVER_WIDTH,COVER_DETAIL_WIDTH,COVER_CAROUSEL_WIDTH,COVER_HERO_WIDTH};
static const unsigned KIND_H[COVER_KIND_COUNT]={COVER_HEIGHT,COVER_DETAIL_HEIGHT,COVER_CAROUSEL_HEIGHT,COVER_HERO_HEIGHT};
int cover_kind_size(int kind,unsigned *width,unsigned *height){
 if(kind<0||kind>=COVER_KIND_COUNT)return -1;if(width)*width=KIND_W[kind];if(height)*height=KIND_H[kind];return 0;
}

/* ---- resampling: rows of 8-bit RGB (alpha composited on the UI background) ---- */
typedef struct {const unsigned char *bytes;const uint32_t *xrgb;unsigned w,h,channels;} Source;
typedef void *(*Alloc)(size_t);typedef void (*Release)(void *);
static void source_row(const Source *s,unsigned y,unsigned char *rgb){
 if(s->xrgb){const uint32_t *p=s->xrgb+(size_t)y*s->w;for(unsigned x=0;x<s->w;++x){rgb[3*x]=(unsigned char)(p[x]>>16);rgb[3*x+1]=(unsigned char)(p[x]>>8);rgb[3*x+2]=(unsigned char)p[x];}return;}
 const unsigned char *p=s->bytes+(size_t)y*s->w*s->channels;
 if(s->channels==3){memcpy(rgb,p,(size_t)s->w*3);return;}
 static const unsigned bg[3]={0x17,0x26,0x38};
 for(unsigned x=0;x<s->w;++x,p+=4){unsigned a=p[3];for(unsigned k=0;k<3;++k)rgb[3*x+k]=(unsigned char)((p[k]*a+bg[k]*(255-a)+127)/255);}
}
/* Exact box filter: output pixel x covers source units [x*sw,(x+1)*sw) where a source pixel is dw units wide. */
static void box_row(const unsigned char *rgb,unsigned sw,uint32_t *out,unsigned dw){
 for(unsigned x=0;x<dw;++x){
  uint64_t x0=(uint64_t)x*sw,x1=x0+sw;uint32_t r=0,g=0,b=0;
  for(uint64_t i=x0/dw;i<sw&&i*dw<x1;++i){uint64_t a=i*dw,e=a+dw;uint32_t w=(uint32_t)((e<x1?e:x1)-(a>x0?a:x0));const unsigned char *p=rgb+3*i;r+=p[0]*w;g+=p[1]*w;b+=p[2]*w;}
  out[3*x]=r;out[3*x+1]=g;out[3*x+2]=b;
 }
}
/* Bilinear sample position (pixel centres aligned) in 1/256 source pixels. */
static void lerp_pos(unsigned i,unsigned s,unsigned d,unsigned *i0,unsigned *i1,unsigned *w){
 int64_t f=((int64_t)(2*i+1)*s*256)/(2*(int64_t)d)-128;if(f<0)f=0;
 unsigned a=(unsigned)(f>>8);if(a>=s){a=s-1;f=(int64_t)a<<8;}
 *i0=a;*i1=a+1<s?a+1:a;*w=(unsigned)(f&255);
}
static int resample(const Source *s,uint32_t *dst,unsigned stride,unsigned dw,unsigned dh,Alloc alloc,Release release){
 unsigned sw=s->w,sh=s->h;int rc=-1;
 if(dw<=sw&&dh<=sh){
  unsigned char *row=alloc((size_t)sw*3);uint32_t *line=alloc((size_t)dw*3*sizeof(uint32_t));uint64_t *acc=alloc((size_t)dw*3*sizeof(uint64_t));
  if(row&&line&&acc){
   uint64_t total=(uint64_t)sw*sh;
   for(unsigned y=0;y<dh;++y){
    uint64_t y0=(uint64_t)y*sh,y1=y0+sh;memset(acc,0,(size_t)dw*3*sizeof(uint64_t));
    for(uint64_t j=y0/dh;j<sh&&j*dh<y1;++j){
     uint64_t a=j*dh,e=a+dh,w=(e<y1?e:y1)-(a>y0?a:y0);
     source_row(s,(unsigned)j,row);box_row(row,sw,line,dw);
     for(unsigned k=0;k<dw*3;++k)acc[k]+=(uint64_t)line[k]*w;
    }
    uint32_t *out=dst+(size_t)y*stride;
    for(unsigned x=0;x<dw;++x){uint32_t r=(uint32_t)((acc[3*x]+total/2)/total),g=(uint32_t)((acc[3*x+1]+total/2)/total),b=(uint32_t)((acc[3*x+2]+total/2)/total);out[x]=r<<16|g<<8|b;}
   }
   rc=0;
  }
  release(row);release(line);release(acc);return rc;
 }
 unsigned char *r0=alloc((size_t)sw*3),*r1=alloc((size_t)sw*3);
 if(r0&&r1){
  unsigned loaded0=UINT_MAX,loaded1=UINT_MAX;
  for(unsigned y=0;y<dh;++y){
   unsigned y0,y1,wy;lerp_pos(y,sh,dh,&y0,&y1,&wy);
   if(loaded0!=y0){if(loaded1==y0){unsigned char *t=r0;r0=r1;r1=t;loaded1=loaded0;}else source_row(s,y0,r0);loaded0=y0;}
   if(loaded1!=y1){source_row(s,y1,r1);loaded1=y1;}
   uint32_t *out=dst+(size_t)y*stride;
   for(unsigned x=0;x<dw;++x){
    unsigned x0,x1,wx;lerp_pos(x,sw,dw,&x0,&x1,&wx);uint32_t v=0;
    for(unsigned k=0;k<3;++k){
     unsigned top=r0[3*x0+k]*(256-wx)+r0[3*x1+k]*wx,bottom=r1[3*x0+k]*(256-wx)+r1[3*x1+k]*wx;
     v=v<<8|((top*(256-wy)+bottom*wy+32768)>>16);
    }
    out[x]=v;
   }
  }
  rc=0;
 }
 release(r0);release(r1);return rc;
}
static void *managed_alloc(size_t n){return memory_alloc(n);}
int cover_image_resample(const uint32_t *src,unsigned sw,unsigned sh,uint32_t *dst,unsigned dw,unsigned dh){
 if(!src||!dst||!sw||!sh||!dw||!dh||sw>4096||sh>4096||dw>4096||dh>4096){errno=EINVAL;return -1;}
 Source s={NULL,src,sw,sh,4};
 if(resample(&s,dst,dw,dw,dh,managed_alloc,memory_free)){errno=ENOMEM;return -1;}
 return 0;
}

static int decode_locked(const unsigned char *bytes,size_t size,int kind,int any,uint32_t *out,CoverDecodeInfo *info) {
 int w=0,h=0,n=0;unsigned W=0,H=0;
 *info=(CoverDecodeInfo){.reason=COVER_IMAGE_FORMAT};allocation_failed=0;
 size_t limit=any?(size_t)COVER_CHOICE_MAX_BYTES:kind==COVER_KIND_THUMB?(size_t)COVER_MAX_BYTES:(size_t)COVER_LARGE_MAX_BYTES;
 if(cover_kind_size(kind,&W,&H)||!bytes||!out||size<8||size>limit)return -1;
 if(!((bytes[0]==0xff&&bytes[1]==0xd8)||!memcmp(bytes,"\x89PNG\r\n\x1a\n",8)))return -1;
 info->format=bytes[0]==0xff?1:2;
 if(!stbi_info_from_memory(bytes,(int)size,&w,&h,&n)){info->reason=allocation_failed?COVER_IMAGE_MEMORY:COVER_IMAGE_HEADER;info->detail=failure_id();return -1;}
 info->width=w;info->height=h;
 /* A cover the player chose (any Steam asset, a SteamGridDB grid) may be landscape: fitted and letterboxed. */
 int bad=any?(w<1||h<1||w>1920||h>1920||w>4*h||h>4*w):
         kind==COVER_KIND_HERO?(w<2||h<1||w>1920||h>1080||w<2*h):(w<1||h<1||w>1200||h>1800||w>h||w*3<h);
 if(bad){info->reason=COVER_IMAGE_DIMENSIONS;return -1;}
 /* RGB for opaque images (a quarter less decoder memory than RGBA); RGBA only when the file has alpha. */
 int channels=n==2||n==4?4:3;
 unsigned char *raw=stbi_load_from_memory(bytes,(int)size,&w,&h,&n,channels);if(!raw){info->reason=allocation_failed?COVER_IMAGE_MEMORY:COVER_IMAGE_DECODE;info->detail=failure_id();return -1;}
 /* Fit the full artwork, never stretch or crop the game's title. Opaque TV background. */
 for(size_t i=0;i<(size_t)W*H;++i)out[i]=0x172638;
 unsigned dw=W,dh=(unsigned)(((uint64_t)h*W+(unsigned)w/2)/(unsigned)w);
 if(dh>H){dh=H;dw=(unsigned)(((uint64_t)w*H+(unsigned)h/2)/(unsigned)h);if(dw>W)dw=W;}
 if(dw<1)dw=1;if(dh<1)dh=1;
 Source s={raw,NULL,(unsigned)w,(unsigned)h,(unsigned)channels};
 int rc=resample(&s,out+(size_t)((H-dh)/2)*W+(W-dw)/2,W,dw,dh,image_malloc,image_free);
 stbi_image_free(raw);
 if(rc){for(size_t i=0;i<(size_t)W*H;++i)out[i]=0x172638;info->reason=COVER_IMAGE_MEMORY;return -1;}
 info->reason=COVER_IMAGE_OK;return 0;
}

static int decode_measured(const unsigned char *bytes,size_t size,int kind,int any,uint32_t *out,CoverDecodeInfo *info) {
 CoverDecodeInfo detail;uint64_t begin=perf_clock_us();pthread_mutex_lock(&image_lock);int rc=decode_locked(bytes,size,kind,any,out,&detail);pthread_mutex_unlock(&image_lock);if(info)*info=detail;
 uint64_t elapsed=perf_clock_us()-begin;uint32_t us=elapsed>INT_MAX?INT_MAX:(uint32_t)elapsed,old=atomic_load(&maximum_us);
 while(old<us&&!atomic_compare_exchange_weak(&maximum_us,&old,us)){}
 atomic_fetch_add(rc?&failed_count:&decode_count,1);return rc;
}
int cover_image_decode_kind(const unsigned char *bytes,size_t size,int kind,uint32_t *out,CoverDecodeInfo *info){return decode_measured(bytes,size,kind,0,out,info);}
int cover_image_decode_any(const unsigned char *bytes,size_t size,int kind,uint32_t *out,CoverDecodeInfo *info){return decode_measured(bytes,size,kind,1,out,info);}
int cover_image_decode_info(const unsigned char *bytes,size_t size,uint32_t *out,CoverDecodeInfo *info){return cover_image_decode_kind(bytes,size,COVER_KIND_THUMB,out,info);}
int cover_image_decode(const unsigned char *bytes,size_t size,uint32_t *out){return cover_image_decode_kind(bytes,size,COVER_KIND_THUMB,out,NULL);}

void cover_image_stats(uint32_t *peak,uint32_t *us,uint32_t *decoded,uint32_t *failed){*peak=atomic_load(&peak_bytes);*us=atomic_load(&maximum_us);*decoded=atomic_load(&decode_count);*failed=atomic_load(&failed_count);}
