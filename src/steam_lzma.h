/* SPDX-License-Identifier: GPL-3.0-or-later
 * Raw LZMA1 decoder for Steam "VZa" depot chunks (LZMA SDK 25.01 LzmaDec, public domain). */
#ifndef PS5PCGL_STEAM_LZMA_H
#define PS5PCGL_STEAM_LZMA_H
#include <stddef.h>
/* Largest lc+lp accepted (probability table <= ~400 KiB of managed memory). */
#define STEAM_LZMA_MAX_LCLP 8u
/* Decodes a raw LZMA1 stream (5 property bytes given separately, no 8-byte size header,
 * end marker optional) into exactly out_size bytes. The output buffer is the dictionary,
 * so the dictionary size in props is not allocated. Only the probability table is taken
 * from the managed memory budget and released before returning.
 * 0 ok; -1 with errno EINVAL (bad args/properties), EILSEQ (corrupt or truncated stream)
 * or ENOMEM (budget). On failure out is left partially written. */
int steam_lzma_decode(const unsigned char props[5],const unsigned char *in,size_t in_size,unsigned char *out,size_t out_size);
#endif
