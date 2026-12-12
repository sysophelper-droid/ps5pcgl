/* SPDX-License-Identifier: GPL-3.0-or-later
 * Epic Games manifest (binary v<=24 and legacy JSON) parsed into a compact model
 * (section H, docs/research/DESIGN_H.md §3, EPIC_RESEARCH.md §3). Implemented by
 * epic_manifest.c; consumed by the Epic installer (chunk download plan, file
 * assembly, update diff) and Epic Cloud. All model memory is owned by the
 * EpicManifest and comes from the managed budget. No diagnostics are emitted:
 * every failure is an EPIC_MANIFEST_E_* return value (integration maps them). */
#ifndef PS5PCGL_EPIC_MANIFEST_H
#define PS5PCGL_EPIC_MANIFEST_H
#include <stddef.h>
#include <stdint.h>
#define EPIC_MANIFEST_MAGIC 0x44BEC00Cu
#define EPIC_MANIFEST_MAX_VERSION 24u          /* newest header/feature level understood */
#define EPIC_MANIFEST_MAX_FILES 200000u
#define EPIC_MANIFEST_MAX_CHUNKS 1000000u
#define EPIC_MANIFEST_MAX_PARTS 8000000u        /* chunk parts over all files */
#define EPIC_MANIFEST_MAX_BYTES (64u*1024u*1024u)   /* downloaded body (binary, compressed) */
#define EPIC_MANIFEST_MAX_JSON (32u*1024u*1024u)    /* legacy JSON body */
#define EPIC_MANIFEST_MAX_DATA (256u*1024u*1024u)   /* decompressed binary data */
#define EPIC_MANIFEST_MAX_STRING 4096u          /* characters in one stored string */
#define EPIC_MANIFEST_MAX_FIELDS 1024u          /* custom fields, prerequisite ids */
#define EPIC_MANIFEST_MAX_TAGS 64u              /* install tags per file */
#define EPIC_MANIFEST_MAX_WINDOW (16u*1024u*1024u)  /* chunk window (Epic uses 1 MiB) */
#define EPIC_MANIFEST_MAX_INSTALL (UINT64_C(1)<<44) /* sum of file sizes, 16 TiB */
#define EPIC_MANIFEST_JSON_WINDOW (1024u*1024u)
/* EPIC_MANIFEST_GOG: a GOG content-system v2 package mapped onto this model by gog_install.c (GOG_DESIGN §3.6): chunk
 * guid = compressedMd5, file_size = compressedSize, window_size = size, sha[0..15] = MD5 of the window (has_sha 2), hash 0;
 * file hashes are MD5 (EPIC_FILE_HASH_MD5) or per part (EPIC_FILE_HASH_PARTS). */
enum {EPIC_MANIFEST_BINARY=1,EPIC_MANIFEST_JSON=2,EPIC_MANIFEST_GOG=3};
#define EPIC_MANIFEST_GOG_MAX_WINDOW (24u*1024u*1024u)  /* = GOG_CHUNK_MAX_WINDOW */
enum {EPIC_STORED_COMPRESSED=1,EPIC_STORED_ENCRYPTED=2};
enum {EPIC_FILE_READ_ONLY=1,EPIC_FILE_COMPRESSED=2,EPIC_FILE_EXECUTABLE=4,
      /* format EPIC_MANIFEST_GOG only (other formats: SHA-1 whatever the bits): sha[0..15] is the MD5 of the file / the file
       * is checked part by part (MD5 of each range = sha[0..15] of its chunk; sha holds a digest of the chunk list) */
      EPIC_FILE_HASH_MD5=8,EPIC_FILE_HASH_PARTS=16};
/* Results: 0 ok, negative = reason (stable values, usable as diagnostic error codes). */
enum {
    EPIC_MANIFEST_OK=0,
    EPIC_MANIFEST_E_ARGS=-1,       /* NULL/empty input, body over the size limit */
    EPIC_MANIFEST_E_MAGIC=-2,      /* neither binary magic nor JSON object */
    EPIC_MANIFEST_E_HEADER=-3,     /* header sizes/flags inconsistent */
    EPIC_MANIFEST_E_VERSION=-4,    /* version > EPIC_MANIFEST_MAX_VERSION or unsupported layout (file data) */
    EPIC_MANIFEST_E_INFLATE=-5,    /* zlib stream corrupt or wrong size */
    EPIC_MANIFEST_E_HASH=-6,       /* SHA-1 of data differs from the header */
    EPIC_MANIFEST_E_FORMAT=-7,     /* truncated/overlong section, bad string, bad JSON value */
    EPIC_MANIFEST_E_LIMIT=-8,      /* a count/size limit above */
    EPIC_MANIFEST_E_KEY=-9,        /* encrypted and no secret for EpicManifest.secret_guid */
    EPIC_MANIFEST_E_DECRYPT=-10,   /* AES-GCM authentication failed */
    EPIC_MANIFEST_E_PATH=-11,      /* unsafe file name or symlink target */
    EPIC_MANIFEST_E_DUPLICATE=-12, /* repeated chunk GUID or file name */
    EPIC_MANIFEST_E_CHUNK=-13,     /* part references a missing chunk or lies outside its window */
    EPIC_MANIFEST_E_JSON=-14,      /* legacy JSON syntax or missing required member */
    EPIC_MANIFEST_E_ALLOC=-15      /* managed budget (or cJSON heap) exhausted */
};
typedef struct {uint32_t v[4];} EpicManifestGuid;   /* four little-endian uint32 as stored */
typedef struct {
    EpicManifestGuid guid;
    uint64_t hash;               /* rolling hash, part of the CDN path */
    uint64_t file_size;          /* compressed size on the CDN (download bytes) */
    unsigned char sha[20];       /* SHA-1 of the decompressed window (valid if has_sha; has_sha 2: MD5 in sha[0..15]) */
    uint32_t window_size;        /* decompressed size */
    uint32_t source;             /* index in manifest (CDL) order */
    uint8_t group,has_sha;
} EpicManifestChunk;
typedef struct {                 /* feature level >= 22 only (EpicManifest.chunk_secrets) */
    EpicManifestGuid secret_guid;        /* zero = chunk not encrypted ("plain") */
    unsigned char tag[16];
    uint32_t window_size_compressed;
} EpicManifestChunkSecret;
typedef struct {
    uint32_t chunk;              /* index into EpicManifest.chunks */
    uint32_t offset,size;        /* range inside the chunk window */
    uint64_t file_offset;        /* where the range lands in the file */
} EpicManifestPart;
typedef struct {
    const char *name;            /* validated relative '/'-separated UTF-8 path */
    const char *link_target;     /* NULL or relative target that stays inside the install root */
    const char *install_tags;    /* "" or tags joined with ',' */
    uint64_t size;               /* sum of part sizes */
    unsigned char sha[20];       /* SHA-1 of the whole file */
    uint8_t flags;               /* EPIC_FILE_* */
    uint32_t part_first,part_count;
} EpicManifestFile;
typedef struct {const char *key,*value;} EpicManifestField;
typedef struct {
    int format;                  /* EPIC_MANIFEST_BINARY / _JSON */
    uint32_t version;            /* header version (JSON: ManifestFileVersion) */
    uint32_t feature_level;      /* meta feature level; selects CDL layout and chunk dir */
    uint8_t stored_as;           /* EPIC_STORED_* as received */
    uint8_t data_version,is_file_data;
    uint32_t app_id;
    unsigned char body_sha[20];  /* SHA-1 of the whole body (compare with assets/v2 "hash") */
    unsigned char data_sha[20];  /* header SHA-1 of the decompressed data (binary) */
    EpicManifestGuid secret_guid;        /* header secret GUID (v>=22), zero if none */
    const char *app_name,*build_version,*launch_exe,*launch_command;
    const char *prereq_ids;      /* joined with ',' */
    const char *prereq_name,*prereq_path,*prereq_args,*build_id,*uninstall_path,*uninstall_args;
    EpicManifestFile *files; uint32_t file_count;   /* sorted by name (bytewise) */
    EpicManifestChunk *chunks; uint32_t chunk_count;        /* sorted by GUID */
    EpicManifestChunkSecret *chunk_secrets;                 /* NULL below feature level 22; parallel to chunks */
    EpicManifestPart *parts; uint32_t part_count;
    EpicManifestField *fields; uint32_t field_count; /* custom fields in stored order */
    uint64_t install_size;       /* sum of file sizes */
    uint64_t download_size;      /* sum of file_size over referenced chunks */
    uint32_t referenced_chunks;
    char *strings; size_t strings_size;
} EpicManifest;
/* Key from the assets/v2 "secrets" map: id = 32 hex digits ('%08X' x4 of the GUID words),
 * key = 64 hex digits (AES-256). Wipe with epic_manifest_secret_wipe after use. */
typedef struct {EpicManifestGuid guid; unsigned char key[32];} EpicManifestSecret;
typedef struct {int format; uint32_t version,header_size; uint8_t stored_as; EpicManifestGuid secret_guid;} EpicManifestHeader;
/* 0 ok, EPIC_MANIFEST_E_ARGS for malformed hex. */
int epic_manifest_secret_parse(const char *id_hex,const char *key_hex,EpicManifestSecret *out);
void epic_manifest_secret_wipe(EpicManifestSecret *secret);
/* Header only (no decompression): tells whether a secret is needed before parse. */
int epic_manifest_probe(const unsigned char *body,size_t size,EpicManifestHeader *out);
/* Parses a binary or JSON manifest body. secrets may be NULL (count 0) unless the
 * manifest is encrypted. On failure *out is zeroed (nothing to free). */
int epic_manifest_parse(const unsigned char *body,size_t size,const EpicManifestSecret *secrets,size_t secret_count,EpicManifest *out);
void epic_manifest_free(EpicManifest *manifest);
/* Exact (case-sensitive) lookup, O(log n). NULL if absent. */
const EpicManifestFile *epic_manifest_find(const EpicManifest *manifest,const char *name);
/* Chunk index by GUID, -1 if absent. */
long epic_manifest_chunk_find(const EpicManifest *manifest,const EpicManifestGuid *guid);
/* CDN path relative to the base URL (no leading '/'):
 * feature level < 22: Chunks{,V2,V3,V4}/GG/HHHHHHHHHHHHHHHH_GGGGGGGG...(32 hex).chunk
 * feature level >= 22: ChunksV5/<secret b64url|plain>/GG/<hash b64url>_<guid b64url>.chunk
 * Returns the length, -1 on bad index or small buffer (128 bytes always suffice). */
int epic_manifest_chunk_path(const EpicManifest *manifest,uint32_t chunk,char *out,size_t capacity);
/* GUID as 32 uppercase hex digits (secrets map key). out: 33 bytes. */
void epic_manifest_guid_hex(const EpicManifestGuid *guid,char out[33]);

/* Install/update plan: what to write, which chunks to fetch, what to delete.
 * old may be NULL (fresh install: every file is written). A file is kept when
 * the old manifest has the same name, SHA-1, size, flags and link target. */
enum {EPIC_PLAN_KEEP=0,EPIC_PLAN_WRITE=1};
typedef struct {
    uint8_t *file_action;        /* per new file: EPIC_PLAN_* */
    uint8_t *chunk_needed;       /* per new chunk: 1 if a written file uses it */
    uint32_t *removed;           /* old file indices absent from the new manifest */
    uint32_t removed_count,write_count,needed_chunks;
    uint32_t fold_conflicts;     /* new names equal under exFAT case folding (must be 0 to install) */
    uint64_t write_bytes,download_bytes,install_bytes;
} EpicManifestPlan;
int epic_manifest_plan(const EpicManifest *manifest,const EpicManifest *old,EpicManifestPlan *plan);
void epic_manifest_plan_free(EpicManifestPlan *plan);
#endif
