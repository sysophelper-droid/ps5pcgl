/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_INNO_STREAM_H
#define PS5PCGL_INNO_STREAM_H
#include <stddef.h>
#include <stdint.h>
typedef int (*InnoRead)(void *ctx,unsigned char *out,size_t size);
typedef int (*InnoWrite)(void *ctx,const unsigned char *data,size_t size);
/* read supplies exactly the requested bytes. write returns 0 or -1 with errno. */
int steam_lzma_stream(int lzma2,InnoRead read,void *input,uint64_t packed,InnoWrite write,void *output,uint64_t limit,int exact);
int steam_zlib_stream(InnoRead read,void *input,uint64_t packed,InnoWrite write,void *output,uint64_t limit);
uint32_t steam_inflate_crc32(const unsigned char *data,size_t size);
#endif
