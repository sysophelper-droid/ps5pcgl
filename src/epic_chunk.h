/* SPDX-License-Identifier: GPL-3.0-or-later
 * Epic Games chunk files ("*.chunk" on the CDN): header v1-4, AES-256-GCM (v4), zlib, SHA-1 and
 * the Epic rolling hash, assembling file parts from decoded chunk windows, and CDN URL helpers for
 * the launcher assets/v2 manifest response. Format per Legendary legendary/models/chunk.py,
 * legendary/utils/rolling_hash.py, legendary/models/manifest.py (ChunkInfo.path) and
 * legendary/core.py get_cdn_urls (docs/research/EPIC_RESEARCH.md section 3).
 * No network, no diagnostics: stage/error codes are the return values below. */
#ifndef PS5PCGL_EPIC_CHUNK_H
#define PS5PCGL_EPIC_CHUNK_H
#include <stddef.h>
#include <stdint.h>
#define EPIC_CHUNK_MAGIC 0xB1FE3AA2u
#define EPIC_CHUNK_WINDOW (1024u*1024u)          /* window size of v1/v2 headers and of every chunk seen */
#define EPIC_CHUNK_MAX_WINDOW (8u*1024u*1024u)   /* hard limit of a decoded window */
#define EPIC_CHUNK_MAX_HEADER 98u                /* v4 */
/* Largest compressed payload accepted for a window of n bytes (zlib compressBound). */
#define EPIC_CHUNK_COMPRESS_BOUND(n) ((size_t)(n)+((size_t)(n)>>12)+((size_t)(n)>>14)+((size_t)(n)>>25)+13u)
/* Largest whole chunk file (header + payload) for the hard window limit. */
#define EPIC_CHUNK_MAX_FILE (EPIC_CHUNK_MAX_HEADER+EPIC_CHUNK_COMPRESS_BOUND(EPIC_CHUNK_MAX_WINDOW))
enum {EPIC_CHUNK_STORED_COMPRESSED=1,EPIC_CHUNK_STORED_ENCRYPTED=2};
enum {EPIC_CHUNK_HASH_ROLLING=1,EPIC_CHUNK_HASH_SHA1=2};
/* Result codes (stable; integration maps them to diagnostics). */
enum {
 EPIC_CHUNK_OK=0,
 EPIC_CHUNK_E_ARG=-1,        /* NULL / impossible argument */
 EPIC_CHUNK_E_TRUNCATED=-2,  /* fewer bytes than header or header + compressed size */
 EPIC_CHUNK_E_MAGIC=-3,
 EPIC_CHUNK_E_VERSION=-4,    /* header version 0 or > 4 */
 EPIC_CHUNK_E_HEADER=-5,     /* header_size does not match the version, unknown stored_as/hash_type bits */
 EPIC_CHUNK_E_SIZE=-6,       /* window/compressed size over a limit, trailing bytes, raw size mismatch */
 EPIC_CHUNK_E_GUID=-7,       /* chunk GUID differs from the expected one */
 EPIC_CHUNK_E_KEY=-8,        /* encrypted chunk without key / without v4 tag */
 EPIC_CHUNK_E_DECRYPT=-9,    /* AES-GCM tag mismatch */
 EPIC_CHUNK_E_INFLATE=-10,   /* zlib stream invalid, Adler-32 mismatch or wrong decoded size */
 EPIC_CHUNK_E_SHA1=-11,
 EPIC_CHUNK_E_ROLLING=-12,
 EPIC_CHUNK_E_NOHASH=-13,    /* nothing to verify against (policy requires a hash) */
 EPIC_CHUNK_E_MEMORY=-14,    /* memory_budget refused a buffer */
 EPIC_CHUNK_E_RANGE=-15,     /* chunk part outside its window / output */
 EPIC_CHUNK_E_IO=-16,        /* fetch or write callback failed */
 EPIC_CHUNK_E_FILE_SHA1=-17, /* assembled file SHA-1 mismatch */
 EPIC_CHUNK_E_FILE_SIZE=-18, /* parts do not add up to the expected file size */
 EPIC_CHUNK_E_JSON=-19,      /* assets/v2 response malformed */
 EPIC_CHUNK_E_URL=-20        /* URI/query rejected (scheme, characters, length) */
};
typedef struct {
 uint32_t version,header_size,compressed_size,uncompressed_size;
 uint32_t guid[4];              /* as four little-endian u32, like Legendary */
 uint64_t rolling;              /* Epic rolling hash ("hash" field) */
 uint8_t stored_as,hash_type;   /* v1: hash_type is EPIC_CHUNK_HASH_ROLLING */
 uint8_t sha1[20];              /* v2+; zero for v1 */
 uint32_t secret_guid[4];       /* v4; zero otherwise */
 uint8_t tag[16];               /* v4 AES-GCM tag; zero otherwise */
} EpicChunkHeader;
/* Parses and checks the header only (magic, version, exact header size, size limits, flags). data may be
 * the whole file; size bytes available. Does not require the payload to be present. */
int epic_chunk_parse_header(const unsigned char *data,size_t size,EpicChunkHeader *h);
/* What the manifest (ChunkDataList) says about the chunk. Unset flags are not checked. */
enum {EPIC_EXPECT_GUID=1,EPIC_EXPECT_SHA1=2,EPIC_EXPECT_ROLLING=4,EPIC_EXPECT_WINDOW=8,
      EPIC_VERIFY_REQUIRE_HASH=16,  /* fail with E_NOHASH unless at least one hash was compared */
      EPIC_VERIFY_SKIP_ROLLING=32}; /* do not compute the rolling hash when SHA-1 is available */
typedef struct {
 unsigned flags;
 uint32_t guid[4];uint8_t sha1[20];uint64_t rolling;uint32_t window_size;
 const unsigned char *key;size_t key_size;  /* AES key for stored_as & 2 (16/24/32 bytes), else NULL */
} EpicChunkExpect;
/* Decodes a whole chunk file: header, AES-GCM (nonce = header sha1[0..12), tag from header, no AAD),
 * zlib inflate, then hashes: SHA-1 when hash_type & 2 or EXPECT_SHA1, rolling when hash_type & 1 or
 * EXPECT_ROLLING (unless SKIP_ROLLING and SHA-1 was checked). Header hashes and the expected ones must
 * all match. out (capacity bytes) receives uncompressed_size bytes; out overlapping data is rejected (E_ARG).
 * Encrypted+compressed chunks need one managed scratch buffer of compressed_size bytes.
 * On any failure out is wiped (no partial plaintext) and *out_size is 0. header may be NULL. */
int epic_chunk_decode(const unsigned char *data,size_t size,const EpicChunkExpect *expect,unsigned char *out,size_t capacity,size_t *out_size,EpicChunkHeader *header);
/* Epic rolling hash (CRC-64-ECMA reflected table, h = rotl1(h) ^ T[b]) exactly as Legendary
 * rolling_hash.get_hash; _update continues from a previous value (start with 0). */
uint64_t epic_rolling_hash(const unsigned char *data,size_t size);
uint64_t epic_rolling_hash_update(uint64_t h,const unsigned char *data,size_t size);
/* Builds a chunk file (Cloud uploads, tests): pads data to window bytes with zeros (Legendary
 * Chunk.data setter), hash_type 3, payload stored uncompressed (no deflate in the tree; stored_as
 * bit 0 clear), header v3 (66 B) or v4 (98 B; AES-GCM encrypted when key != NULL, secret_guid
 * recorded). out capacity >= EPIC_CHUNK_MAX_HEADER + window; *out_size = file size. */
int epic_chunk_build(const uint32_t guid[4],const unsigned char *data,size_t size,uint32_t window,unsigned version,const uint32_t secret_guid[4],const unsigned char *key,size_t key_size,unsigned char *out,size_t capacity,size_t *out_size);
/* ---- file assembly ---- */
typedef struct {uint32_t guid[4];uint32_t offset,size;} EpicChunkPart; /* FileManifest chunk part */
/* Checks part against a decoded window of window_size bytes. */
int epic_chunk_part_check(const EpicChunkPart *part,size_t window_size);
/* fetch: raw chunk file bytes for guid and the manifest expectations (expect->flags etc.; EXPECT_GUID and
 * VERIFY_REQUIRE_HASH are forced back on after fetch returns);
 * *data stays valid until the next fetch call. Returns 0 or nonzero (E_IO).
 * write: n bytes at file offset; returns 0 or nonzero (E_IO). */
typedef int (*EpicChunkFetch)(void *ctx,const uint32_t guid[4],EpicChunkExpect *expect,const unsigned char **data,size_t *size);
typedef int (*EpicChunkWrite)(void *ctx,uint64_t offset,const unsigned char *data,size_t n);
typedef struct {
 uint64_t written;unsigned fetched,decoded,reused;  /* decoded windows vs parts served from the cached one */
 int failed_part;                                   /* index of the failing part, -1 when none */
} EpicAssembleStats;
/* Writes parts in order through write. Memory: one managed window buffer of max_window bytes
 * (<= EPIC_CHUNK_MAX_WINDOW) plus decode scratch; the last decoded window is reused for consecutive
 * parts of the same chunk. file_sha1 (may be NULL) is checked over the whole output; file_size is
 * checked unless UINT64_MAX. The window buffer is wiped before release. stats may be NULL. */
int epic_chunk_assemble(const EpicChunkPart *parts,size_t count,uint64_t file_size,const uint8_t file_sha1[20],size_t max_window,EpicChunkFetch fetch,EpicChunkWrite write,void *ctx,EpicAssembleStats *stats);
/* ---- names and paths ---- */
/* 32 uppercase hex digits, "%08X" per u32 (Legendary secrets key and v<22 chunk names). */
void epic_guid_hex(const uint32_t guid[4],char out[33]);
/* Legendary ChunkInfo.group_num: crc32(guid as 4 LE u32) % 100. */
unsigned epic_chunk_group(const uint32_t guid[4]);
/* "ChunksV{n}" for manifest version (Legendary get_chunk_dir). */
const char *epic_chunk_dir(unsigned manifest_version);
/* Relative chunk path: v<22 "{dir}/{group:02d}/{HASH:016X}_{GUID}.chunk"; v>=22
 * "{dir}/{secret b64|plain}/{group:02d}/{hash b64}_{guid b64}.chunk" (urlsafe base64 without '=').
 * secret_guid may be NULL (= plain). Returns length or -1 when capacity is too small. */
int epic_chunk_path(unsigned manifest_version,unsigned group,uint64_t hash,const uint32_t guid[4],const uint32_t secret_guid[4],char *out,size_t capacity);
/* ---- CDN base URLs (assets/v2 response) ---- */
#define EPIC_CDN_MAX 8
#define EPIC_CDN_URL_MAX 512
#define EPIC_CDN_QUERY_MAX 1024
typedef struct {
 char base[EPIC_CDN_URL_MAX];      /* uri without the last path segment, no trailing '/' */
 char manifest[EPIC_CDN_URL_MAX];  /* full manifest uri (without query) */
 char query[EPIC_CDN_QUERY_MAX];   /* "name=value&..." from queryParams (auth tokens: secret), may be empty */
} EpicCdnEntry;
typedef struct {
 unsigned count;                   /* manifest URIs in response order (first EPIC_CDN_MAX accepted) */
 EpicCdnEntry entry[EPIC_CDN_MAX];
 unsigned base_count;              /* distinct bases, first occurrence order; base_index -> entry */
 unsigned base_index[EPIC_CDN_MAX];
 uint8_t manifest_sha1[20];int has_sha1;
 int preloaded;
 unsigned rejected;                /* manifests[] skipped (bad scheme/host/characters/length) */
} EpicCdnList;
/* Parses the launcher assets/v2 JSON (elements[0].hash, .manifests[].uri/.queryParams, .isPreloaded).
 * Only https URIs with a plain host name are accepted. Returns 0 (count >= 1) or E_JSON / E_URL. */
int epic_cdn_parse(const char *json,size_t size,EpicCdnList *out);
/* Wipes the list (query strings may hold CDN auth tokens). */
void epic_cdn_clear(EpicCdnList *list);
/* Entry for attempt n: rotates over distinct bases (attempt % base_count). NULL when empty. */
const EpicCdnEntry *epic_cdn_pick(const EpicCdnList *list,unsigned attempt);
/* "<manifest>?<query>" or "<manifest>"; "<base>/<path>[?<query>]" (query appended when
 * with_query and non-empty). Returns length or -1 (capacity / bad path). */
int epic_cdn_manifest_url(const EpicCdnEntry *e,char *out,size_t capacity);
int epic_cdn_chunk_url(const EpicCdnEntry *e,const char *path,int with_query,char *out,size_t capacity);
#endif
