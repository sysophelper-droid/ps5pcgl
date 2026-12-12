/* SPDX-License-Identifier: GPL-3.0-or-later; LZMA SDK files keep their public-domain status.
 * Module(codec): Vendored LZMA decoder for Steam VZa depot chunks | Dołączony dekoder LZMA dla fragmentów depotów Steam VZa
 * Single translation unit for the vendored LzmaDec (third_party/lzma, 7-Zip 25.01). */
#include "steam_lzma.h"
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
