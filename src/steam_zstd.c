/* SPDX-License-Identifier: GPL-3.0-or-later; zstd files keep their BSD-3-Clause license.
 * Module(codec): Vendored zstd decompressor for Steam VSZa depot chunks | Dołączony dekompresor zstd dla fragmentów depotów Steam VSZa
 * Single translation unit for the vendored zstd decompressor (third_party/zstd, v1.5.7):
 * no assembly, no legacy formats, no tracing hooks, no threads, no error strings.
 * DEBUGLEVEL 0 turns zstd assert() into no-ops, so no libc __assert import is created;
 * lib/common/debug.c is therefore not compiled (it would only export g_debuglevel).
 * ZSTD_malloc/calloc/free are routed to the managed memory budget (zstd_deps.h hook), so
 * even zstd's default-allocator paths never touch the libc heap directly; XXH_NO_STDLIB makes the
 * (unused) XXH*_createState helpers return NULL instead of calling malloc. */
#define ZSTD_DISABLE_ASM 1
#define ZSTD_LEGACY_SUPPORT 0
#define ZSTD_TRACE 0
#define ZSTD_STRIP_ERROR_STRINGS 1
#define ZSTD_NO_UNUSED_FUNCTIONS 1
#define ZSTD_STATIC_LINKING_ONLY
#define DEBUGLEVEL 0
#include "steam_zstd.h"
#include "memory_budget.h"
#include <errno.h>
#define XXH_NO_STDLIB 1
#define ZSTD_DEPS_MALLOC
#define ZSTD_malloc(s) memory_alloc((s)?(s):1)
#define ZSTD_calloc(n,s) memory_calloc((n)?(n):1,(s)?(s):1)
#define ZSTD_free(p) memory_free((p))
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wunused-parameter"
#pragma clang diagnostic ignored "-Wunused-variable"
#pragma clang diagnostic ignored "-Wunused-macros"
#pragma clang diagnostic ignored "-Wsign-compare"
#pragma clang diagnostic ignored "-Wimplicit-fallthrough"
#include "../third_party/zstd/lib/common/entropy_common.c"
#include "../third_party/zstd/lib/common/error_private.c"
#include "../third_party/zstd/lib/common/fse_decompress.c"
#include "../third_party/zstd/lib/common/xxhash.c"
#include "../third_party/zstd/lib/common/zstd_common.c"
#include "../third_party/zstd/lib/decompress/huf_decompress.c"
#include "../third_party/zstd/lib/decompress/zstd_ddict.c"
#include "../third_party/zstd/lib/decompress/zstd_decompress.c"
#include "../third_party/zstd/lib/decompress/zstd_decompress_block.c"
#pragma clang diagnostic pop
static void *zstd_alloc(void *opaque,size_t size){(void)opaque;return memory_alloc(size?size:1);}
static void zstd_free(void *opaque,void *address){(void)opaque;memory_free(address);}
int steam_zstd_decode(const unsigned char *in,size_t in_size,unsigned char *out,size_t out_size){
 if(!in||!in_size||!out||!out_size){errno=EINVAL;return -1;}
 /* Sum of the declared content sizes of every frame (skippable frames count 0); the whole
  * input must be a sequence of complete frames. Unknown sizes are bounded by out_size below. */
 unsigned long long declared=ZSTD_findDecompressedSize(in,in_size);
 if(declared==ZSTD_CONTENTSIZE_ERROR||(declared!=ZSTD_CONTENTSIZE_UNKNOWN&&declared!=(unsigned long long)out_size)){errno=EILSEQ;return -1;}
 ZSTD_customMem mem={zstd_alloc,zstd_free,NULL};ZSTD_DCtx *dctx=ZSTD_createDCtx_advanced(mem);
 if(!dctx){errno=ENOMEM;return -1;}
 size_t produced=ZSTD_decompressDCtx(dctx,out,out_size,in,in_size);ZSTD_freeDCtx(dctx);
 if(ZSTD_isError(produced)){errno=ZSTD_getErrorCode(produced)==ZSTD_error_memory_allocation?ENOMEM:EILSEQ;return -1;}
 if(produced!=out_size){errno=EILSEQ;return -1;}
 return 0;
}
