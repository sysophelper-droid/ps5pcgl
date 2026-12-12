/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_GOG_CDN_H
#define PS5PCGL_GOG_CDN_H
/* GOG chunk CDN (docs/research/GOG_DESIGN.md §3.4-3.5, docs/GOG_INSTALL.md): the secure link of a product
 * (content-system.gog.com/products/{id}/secure_link, account token) and the public open_link of the dependency store,
 * both {"urls":[{url_format,parameters{path,...},priority} | {url}]}; the chunk URL of a compressedMd5 on one mirror
 * (parameters.path += "/" + galaxy_path, "{key}" substituted), the chunk decode (MD5 of the compressed bytes, zlib inflate,
 * exact size, MD5 of the window) and the EpicChunkSource of the shared install engine: one URL list per product slot
 * (EpicManifestChunk.group), renewal of every slot's link on 401/403. Signed URLs and their tokens are secrets: never
 * logged, wiped when freed. Blocking network calls: download thread only. */
#include "epic_install.h"
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#define GOG_CONTENT_HOST "content-system.gog.com"
#define GOG_CDN_MAX 8u                        /* mirrors kept per link */
#define GOG_CDN_PARAMS 16u                    /* parameters of one mirror */
#define GOG_CDN_FORMAT_MAX 1024u              /* url_format / url */
#define GOG_CDN_PARAM_BYTES 3072u             /* "key\0value\0..." of one mirror */
#define GOG_CDN_URL_MAX 4096u                 /* rendered chunk URL (= EPIC_CHUNK_URL_MAX) */
#define GOG_SECURE_LINK_LIMIT (64u*1024u)
#define GOG_SOURCE_SLOTS 64u                  /* products of one package (game + DLC), + the dependency store */
#define GOG_SOURCE_RENEWALS 3u                /* new secure links per install run (GOG_DESIGN §3.4) */
enum {GOG_CDN_OK=0,GOG_CDN_E_JSON=-1,GOG_CDN_E_URL=-2,GOG_CDN_E_EMPTY=-3};
typedef struct {
    char format[GOG_CDN_FORMAT_MAX];          /* url_format with {key} fields, or the plain url (plain = 1) */
    char params[GOG_CDN_PARAM_BYTES];size_t params_used;unsigned param_count;
    int priority;uint8_t plain;
} GogCdnEndpoint;
typedef struct {GogCdnEndpoint e[GOG_CDN_MAX];unsigned count,rejected;} GogCdnList;
/* Pure (tests): the secure_link / open_link JSON. Mirrors in priority order (highest first, stable); https only, host
 * [A-Za-z0-9.-], no spaces/quotes/'#'/'\' in the format or values; bad entries skipped (rejected). 0, GOG_CDN_E_*. */
int gog_cdn_parse(const char *json,size_t size,GogCdnList *out);
void gog_cdn_wipe(GogCdnList *list);
/* Chunk URL of compressed_md5 on mirror (base % count). Length, or -1 (empty list, small buffer). */
int gog_cdn_chunk_url(const GogCdnList *list,unsigned base,const unsigned char compressed_md5[16],char *out,size_t capacity);
/* Decodes one downloaded chunk: MD5(data) = compressed_md5, zlib -> window, *out == size, MD5(window) = md5.
 * 0, or EPIC_CHUNK_E_GUID (compressed MD5), _INFLATE, _SIZE, _SHA1 (window MD5), _ARG. The window is wiped on failure. */
int gog_chunk_decode(const unsigned char compressed_md5[16],const unsigned char md5[16],uint32_t size,const unsigned char *data,size_t n,
                     unsigned char *window,size_t capacity,size_t *out);
/* GET .../products/{product}/secure_link?_version=2&generation=2&path=/ with the account token. EPIC_INSTALL_* code
 * (E_AUTH 401/403: *status tells which), *status = HTTP status (0 none). */
int gog_cdn_secure_link(const char *token,uint64_t product,atomic_int *cancel,GogCdnList *out,int *status);
/* GET .../open_link?generation=2&_version=2&path=/dependencies/store/ (public). EPIC_INSTALL_* code. */
int gog_cdn_open_link(atomic_int *cancel,GogCdnList *out,int *status);
/* ---- EpicChunkSource for the engine ---- */
/* Fresh account access token for renewals (download manager: DownloadGogOps.session); 0 or -1. Secret. */
typedef int (*GogTokenFn)(void *ctx,char *token,size_t capacity);
typedef struct GogSource GogSource;
GogSource *gog_source_create(GogTokenFn token,void *token_ctx);       /* managed memory; NULL = ENOMEM */
/* Slot (EpicManifestChunk.group) -> product (0 = the dependency store, renewed through open_link) and its current list
 * (copied). 0, -1 (slot >= GOG_SOURCE_SLOTS). */
int gog_source_set(GogSource *s,unsigned slot,uint64_t product,const GogCdnList *list);
/* 1 when slot has a list. */
int gog_source_has(const GogSource *s,unsigned slot);
void gog_source_bind(GogSource *s,EpicChunkSource *out);             /* chunk_url, base_count, decode, renew; ctx = s */
unsigned gog_source_renewals(const GogSource *s);
void gog_source_free(GogSource *s);                                  /* wipes the links */
#ifdef GOG_CDN_TEST
void gog_source_test_window(unsigned ms);   /* renew: links younger than ms are taken as fresh (default 3000) */
#endif
#endif
