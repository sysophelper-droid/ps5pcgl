/* SPDX-License-Identifier: GPL-3.0-or-later; LZMA SDK files keep their public-domain status.
 * Module(codec): Vendored LZMA decoder for Steam VZa depot chunks | Dołączony dekoder LZMA dla fragmentów depotów Steam VZa
 * Single translation unit for the vendored LzmaDec (third_party/lzma, 7-Zip 25.01). */
#include "steam_lzma.h"
#include "inno_stream.h"
#include "memory_budget.h"
#include <errno.h>
#include <string.h>
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-macros"
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wunused-parameter"
#pragma clang diagnostic ignored "-Wsign-compare"
#pragma clang diagnostic ignored "-Wimplicit-fallthrough"
#include "../third_party/lzma/LzmaDec.c"
#pragma clang diagnostic pop
static void *lzma_alloc(ISzAllocPtr p,size_t size){(void)p;return memory_alloc(size?size:1);}
static void lzma_free(ISzAllocPtr p,void *address){(void)p;memory_free(address);}
static const ISzAlloc lzma_allocator={lzma_alloc,lzma_free};
int steam_lzma_decode(const unsigned char props[5],const unsigned char *in,size_t in_size,unsigned char *out,size_t out_size){
 if(!props||!in||!out||!out_size||props[0]>=9*5*5){errno=EINVAL;return -1;}
 unsigned d=props[0],lc=d%9,lp=(d/9)%5;
 if(lc+lp>STEAM_LZMA_MAX_LCLP){errno=EINVAL;return -1;}
 SizeT produced=out_size,consumed=in_size;ELzmaStatus status=LZMA_STATUS_NOT_SPECIFIED;
 SRes rc=LzmaDecode(out,&produced,in,&consumed,props,LZMA_PROPS_SIZE,LZMA_FINISH_ANY,&status,&lzma_allocator);
 if(rc==SZ_OK&&produced==out_size&&consumed<=in_size)return 0;
 errno=rc==SZ_ERROR_MEM?ENOMEM:rc==SZ_ERROR_UNSUPPORTED?EINVAL:EILSEQ;return -1;
}

#define INNO_LZMA_INPUT 16384u
#define INNO_LZMA_DICTIONARY_MAX (64u*1024u*1024u)
typedef struct {
 CLzmaDec dec;
 InnoRead read;void *input;
 InnoWrite write;void *output;
 uint64_t remaining,produced,limit;
 unsigned char buf[INNO_LZMA_INPUT];
} LzmaStream;
static int lz_take(LzmaStream *s,unsigned char *out,size_t n){
 if(n>s->remaining){errno=EILSEQ;return -1;}
 if(s->read(s->input,out,n))return -1;s->remaining-=n;return 0;
}
static int lz_emit(LzmaStream *s,size_t from){
 size_t n=s->dec.dicPos-from;
 if(n>s->limit-s->produced){errno=EILSEQ;return -1;}
 if(n&&s->write(s->output,s->dec.dic+from,n))return -1;
 s->produced+=n;if(s->dec.dicPos==s->dec.dicBufSize)s->dec.dicPos=0;return 0;
}
static int lz_props(LzmaStream *s,unsigned char props[5]){
 if(props[0]>=225||(props[0]%9+(props[0]/9)%5)>STEAM_LZMA_MAX_LCLP){errno=EILSEQ;return -1;}
 SRes rc=LzmaDec_AllocateProbs(&s->dec,props,5,&lzma_allocator);
 if(rc!=SZ_OK){errno=rc==SZ_ERROR_MEM?ENOMEM:EILSEQ;return -1;}return 0;
}
static int lz_decode_segment(LzmaStream *s,uint64_t packed,uint64_t output,int lzma2,int exact){
 size_t at=0,have=0;uint64_t start=s->produced;
 for(;;){
    if(at==have&&packed){have=packed>sizeof(s->buf)?sizeof(s->buf):(size_t)packed;at=0;
        if(lz_take(s,s->buf,have))return -1;packed-=have;}
    size_t pos=s->dec.dicPos,room=s->dec.dicBufSize-pos;
    if(room>INNO_LZMA_INPUT)room=INNO_LZMA_INPUT;
    uint64_t left=output-(s->produced-start);
    if(room>left)room=(size_t)left;
    SizeT take=have-at;ELzmaStatus status;
    SRes rc=LzmaDec_DecodeToDic(&s->dec,pos+room,s->buf+at,&take,room==left?LZMA_FINISH_END:LZMA_FINISH_ANY,&status);
    if(rc!=SZ_OK){errno=EILSEQ;return -1;}
    size_t emit=s->dec.dicPos-pos;at+=take;
    if(lz_emit(s,pos))return -1;
    if(status==LZMA_STATUS_FINISHED_WITH_MARK||
       (!packed&&at==have&&status==LZMA_STATUS_MAYBE_FINISHED_WITHOUT_MARK&&s->produced-start==output)){
        if(!packed&&at==have&&(!exact||s->produced-start==output)&&
           (!lzma2||status==LZMA_STATUS_MAYBE_FINISHED_WITHOUT_MARK))return 0;
        errno=EILSEQ;return -1;
    }
    if(!take&&!emit){errno=EILSEQ;return -1;}
 }
}
static int lz2_decode(LzmaStream *s,unsigned char props[5]){
 int dict_reset=1,props_needed=1;
 for(;;){
    unsigned char head[5];if(lz_take(s,head,1))return -1;unsigned control=head[0];
    if(!control){if(!s->remaining)return 0;break;}
    if(control<0x80){
        if(control>2||(dict_reset&&control!=1))break;
        if(lz_take(s,head,2))return -1;
        size_t n=((size_t)head[0]<<8|head[1])+1;
        if(control==1){LzmaDec_InitDicAndState(&s->dec,1,1);dict_reset=0;props_needed=1;}
        /* Control 2 copies literals without resetting the previous LZMA state.
         * The next compressed segment can continue with mode 0. */
        while(n){
            size_t pos=s->dec.dicPos,k=s->dec.dicBufSize-pos;if(k>n)k=n;if(k>INNO_LZMA_INPUT)k=INNO_LZMA_INPUT;
            if(lz_take(s,s->dec.dic+pos,k))return -1;
            if(!s->dec.checkDicSize&&s->dec.prop.dicSize-s->dec.processedPos<=k)s->dec.checkDicSize=s->dec.prop.dicSize;
            s->dec.processedPos+=(UInt32)k;s->dec.dicPos+=k;n-=k;if(lz_emit(s,pos))return -1;
        }
    }else{
        unsigned mode=(control>>5)&3u;
        if((dict_reset&&mode!=3)||(props_needed&&mode<2))break;
        if(lz_take(s,head,4))return -1;
        size_t unpacked=(((size_t)control&31u)<<16|((size_t)head[0]<<8)|head[1])+1;
        size_t packed=((size_t)head[2]<<8|head[3])+1;
        if(mode>=2){if(lz_take(s,props,1)||lz_props(s,props))return -1;props_needed=0;}
        LzmaDec_InitDicAndState(&s->dec,mode==3,mode!=0);dict_reset=0;
        if(unpacked>s->limit-s->produced)break;
        if(lz_decode_segment(s,packed,unpacked,1,1))return -1;
    }
 }
 errno=EILSEQ;return -1;
}
int steam_lzma_stream(int lzma2,InnoRead read,void *input,uint64_t packed,InnoWrite write,void *output,uint64_t limit,int exact){
 LzmaStream *s=memory_calloc(1,sizeof(*s));if(!s){errno=ENOMEM;return -1;}
 s->read=read;s->input=input;s->write=write;s->output=output;s->remaining=packed;s->limit=limit;
 unsigned char props[5]={93,0,0,0,0};int rc=-1;uint64_t dictionary;
 if(lzma2){
    unsigned char byte;if(lz_take(s,&byte,1))goto done;
    if(byte>40){errno=EILSEQ;goto done;}
    dictionary=byte==40?UINT32_MAX:(uint64_t)(2u|(byte&1u))<<(byte/2+11);
    for(unsigned i=0;i<4;++i)props[i+1]=(unsigned char)(dictionary>>(8*i));
 }else{
    if(lz_take(s,props,sizeof(props)))goto done;
    dictionary=(uint32_t)props[1]|(uint32_t)props[2]<<8|(uint32_t)props[3]<<16|(uint32_t)props[4]<<24;
 }
 if(dictionary<4096)dictionary=4096;if(dictionary>limit&&limit>=4096)dictionary=limit;
 if(limit<4096)dictionary=4096;
 if(dictionary>INNO_LZMA_DICTIONARY_MAX){errno=EFBIG;goto done;}
 if(lz_props(s,props))goto done;
 s->dec.dicBufSize=(size_t)dictionary;s->dec.dic=memory_alloc((size_t)dictionary);
 if(!s->dec.dic){errno=ENOMEM;goto done;}
 LzmaDec_Init(&s->dec);
 rc=lzma2?lz2_decode(s,props):lz_decode_segment(s,s->remaining,limit,0,exact);
 if(!rc&&exact&&s->produced!=limit){errno=EILSEQ;rc=-1;}
done:
 LzmaDec_Free(&s->dec,&lzma_allocator);memory_free(s);return rc;
}
