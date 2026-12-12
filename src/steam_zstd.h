/* SPDX-License-Identifier: GPL-3.0-or-later
 * zstd decompressor for Steam "VSZa" depot chunks (facebook/zstd v1.5.7, BSD-3-Clause). */
#ifndef PS5PCGL_STEAM_ZSTD_H
#define PS5PCGL_STEAM_ZSTD_H
#include <stddef.h>
/* Decodes one or more complete zstd frames (skippable frames allowed) occupying all of
 * in[0..in_size) into exactly out_size bytes. Input whose frames declare content sizes that
 * do not sum to out_size is rejected before decoding. The decoder context (~100-160 KiB) is taken
 * from the managed memory budget and released before returning.
 * 0 ok; -1 with errno EINVAL (bad args), EILSEQ (corrupt/truncated/size mismatch) or ENOMEM. */
int steam_zstd_decode(const unsigned char *in,size_t in_size,unsigned char *out,size_t out_size);
#endif
