/* SPDX-License-Identifier: GPL-3.0-or-later; miniz retains its MIT license. */
/* Module(codec): miniz gunzip/inflate wrapper | Nakładka gunzip/inflate na miniz */
#define MINIZ_NO_ARCHIVE_APIS
#define MINIZ_NO_DEFLATE_APIS
#define MINIZ_NO_ZLIB_APIS
#define MINIZ_NO_STDIO
#include "steam_inflate.h"
#include "inno_stream.h"
#include "memory_budget.h"
#include <errno.h>
#include "steam_wire.h"
#include "steam_transport.h"
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
/* Match the QR wrapper: native libc has no FreeBSD __assert import. */
static void inflate_assert_stop(const char *fn,const char *file,int line,const char *expression) __attribute__((noreturn));
static void inflate_assert_stop(const char *fn,const char *file,int line,const char *expression){(void)fn;(void)file;(void)line;(void)expression;__builtin_trap();}
#define __assert inflate_assert_stop
#endif
#include "../third_party/miniz/miniz_tinfl.c"
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
#undef __assert
#endif
uint32_t steam_inflate_crc32(const unsigned char *p,size_t n){uint32_t table[256];for(unsigned i=0;i<256;++i){uint32_t c=i;for(unsigned j=0;j<8;++j)c=(c>>1)^((c&1)?0xedb88320u:0);table[i]=c;}uint32_t c=~0u;for(size_t i=0;i<n;++i)c=(c>>8)^table[(c^p[i])&255];return ~c;}
int steam_gunzip(const unsigned char *in,size_t size,unsigned char *out,size_t expected){
 if(!in||!out||size<18||!expected||expected>STEAM_MESSAGE_LIMIT||in[0]!=31||in[1]!=139||in[2]!=8||(in[3]&224))return -1;
 size_t at=10;unsigned flags=in[3];if(flags&4){if(at+2>size-8)return -1;size_t n=in[at]+(size_t)in[at+1]*256;at+=2;if(n>size-8-at)return -1;at+=n;}
 for(unsigned mask=8;mask<=16;mask<<=1)if(flags&mask){while(at<size-8&&in[at])++at;if(at>=size-8)return -1;++at;}
 if(flags&2){if(at+2>size-8||(steam_inflate_crc32(in,at)&65535)!=(uint32_t)(in[at]+in[at+1]*256))return -1;at+=2;}
 if(at>=size-8||steam_le32(in+size-4)!=expected)return -1;
 tinfl_decompressor state;tinfl_init(&state);size_t available=size-8-at,produced=expected;
 tinfl_status rc=tinfl_decompress(&state,in+at,&available,out,out,&produced,TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
 return rc==TINFL_STATUS_DONE&&available==size-8-at&&produced==expected&&steam_inflate_crc32(out,expected)==steam_le32(in+size-8)?0:-1;
}

int steam_zlib_stream(InnoRead read,void *input,uint64_t packed,InnoWrite write,void *output,uint64_t limit){
 enum {WINDOW=32768, INPUT=16384};
 unsigned char *scratch=memory_alloc(WINDOW+INPUT);if(!scratch){errno=ENOMEM;return -1;}
 unsigned char *in=scratch+WINDOW;size_t pos=0,have=0,at=0;uint64_t total=0;int rc=-1;
 tinfl_decompressor state;tinfl_init(&state);
 for(;;){
    if(at==have){have=packed>INPUT?INPUT:(size_t)packed;at=0;if(have&&read(input,in,have))break;packed-=have;}
    size_t take=have-at,emit=WINDOW-pos;
    unsigned flags=TINFL_FLAG_PARSE_ZLIB_HEADER|(packed?TINFL_FLAG_HAS_MORE_INPUT:0);
    tinfl_status status=tinfl_decompress(&state,in+at,&take,scratch,scratch+pos,&emit,flags);
    if(status<0||emit>limit-total||(!take&&!emit&&status!=TINFL_STATUS_DONE)){errno=status==TINFL_STATUS_ADLER32_MISMATCH?EBADMSG:EILSEQ;break;}
    if(emit&&write(output,scratch+pos,emit))break;total+=emit;at+=take;pos=(pos+emit)&(WINDOW-1);
    if(status==TINFL_STATUS_DONE){if(!packed&&at==have&&total==limit)rc=0;else errno=EILSEQ;break;}
 }
 memory_free(scratch);return rc;
}
