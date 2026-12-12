/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_GOG_MANIFEST_H
#define PS5PCGL_GOG_MANIFEST_H
/* GOG content-system v2 parsers (docs/research/GOG_DESIGN.md §3.1-3.3, §7): builds list (newest public build,
 * generation), build meta v2 (zlib or plain JSON: depots per language / bitness / product, Galaxy depots, dependencies,
 * game client id), depot selection, and the depot manifest v2 (files, chunks with compressedMd5 / md5 and sizes,
 * directories) as a compact model shaped for the shared install engine (stage 2 maps it onto EpicManifest:
 * chunk guid = compressedMd5, file_size = compressed_size, window_size = size, sha[0..15] = md5, one part per chunk).
 * Pure functions on bytes: no network, no logging. Model memory comes from the managed budget (memory_budget); the
 * cJSON tree uses cJSON's heap like epic_manifest's JSON path. The game clientSecret is a secret: it stays in GogMeta
 * (wiped by gog_meta_free) and never reaches logs or files. */
#include <stddef.h>
#include <stdint.h>
#define GOG_BUILDS_MAX (256u*1024u)                       /* builds list body */
#define GOG_META_MAX (1024u*1024u)                        /* build meta after inflate */
#define GOG_META_COMPRESSED_MAX (1024u*1024u)
#define GOG_DEPOTS_MAX 256u                               /* depots in one meta */
#define GOG_DEPOT_LANGUAGES_MAX 16u                       /* languages of one depot */
#define GOG_LANGUAGE_MAX 16                               /* "en-US", "*": [A-Za-z0-9-*], 1..15 */
#define GOG_DEPENDENCIES_MAX 32u
#define GOG_DEPENDENCY_MAX 64                             /* dependency id [A-Za-z0-9_.-], 1..63 */
#define GOG_DEPOT_MANIFEST_COMPRESSED_MAX (32u*1024u*1024u)
#define GOG_DEPOT_MANIFEST_MAX (64u*1024u*1024u)          /* after inflate */
#define GOG_MANIFEST_MAX_FILES 200000u                    /* = EPIC_MANIFEST_MAX_FILES */
#define GOG_MANIFEST_MAX_CHUNKS 1000000u
#define GOG_MANIFEST_MAX_PARTS 8000000u
#define GOG_MANIFEST_MAX_DIRS 200000u
#define GOG_CHUNK_MAX_WINDOW (24u*1024u*1024u)            /* largest seen 16 705 216 B */
#define GOG_CHUNK_MAX_COMPRESSED (24u*1024u*1024u)
#define GOG_PATH_MAX 1024                                 /* bytes of one file path */
#define GOG_BUILD_ID_MAX 24                               /* decimal build_id, 1..20 digits */
#define GOG_LINK_MAX 512                                  /* https meta link (*.gog.com, *.gcdn.co) */
#define GOG_VERSION_NAME_MAX 64
#define GOG_INSTALL_DIR_MAX 128
#define GOG_META_CLIENT_MAX 128
enum {GOG_MANIFEST_OK=0,
 GOG_MANIFEST_E_ARGS=-80,       /* NULL / empty input, body over its limit before inflate */
 GOG_MANIFEST_E_INFLATE=-81,    /* zlib stream corrupt, truncated or with trailing bytes; neither zlib nor JSON */
 GOG_MANIFEST_E_JSON=-82,       /* JSON syntax, NUL, trailing garbage, missing required member */
 GOG_MANIFEST_E_FORMAT=-83,     /* member of the wrong type / malformed hash, id, size or link */
 GOG_MANIFEST_E_LIMIT=-84,      /* a count / size limit above (also inflated size) */
 GOG_MANIFEST_E_PATH=-85,       /* unsafe or overlong path ("..", absolute, ':', control chars, reserved names) */
 GOG_MANIFEST_E_DUPLICATE=-86,  /* repeated file name */
 GOG_MANIFEST_E_CHUNK=-87,      /* same compressedMd5 with different md5 / sizes */
 GOG_MANIFEST_E_ALLOC=-88,      /* managed budget exhausted */
 GOG_MANIFEST_E_GENERATION=-89, /* chosen build of an unknown generation (depot.failed 4251) */
 GOG_MANIFEST_E_NO_BUILD=-90,   /* no public build ("Ta gra nie ma wersji do pobrania przez GOG Galaxy") */
 GOG_MANIFEST_E_VERSION=-91,    /* meta / manifest "version" other than 2 */
 GOG_MANIFEST_E_LANGUAGE=-92};  /* no depot matches (language / bitness / ownership) */
/* zlib (first byte 0x78) or plain JSON (first byte '{') -> *out (managed memory, NUL-terminated, *size bytes before
 * the NUL; free with memory_free). Inflated data above limit is GOG_MANIFEST_E_LIMIT. */
int gog_inflate_json(const unsigned char *body,size_t size,size_t limit,unsigned char **out,size_t *out_size);
/* "ab/cd/abcd..." (galaxy_path of a 32-hex manifest hash) -> length, or -1. */
int gog_galaxy_path(const char *hash,char *out,size_t capacity);

/* ---- builds: GET content-system.gog.com/products/{id}/os/windows/builds?generation=2 ---- */
typedef struct {char build_id[GOG_BUILD_ID_MAX],link[GOG_LINK_MAX],version_name[GOG_VERSION_NAME_MAX];int generation;uint64_t legacy_build_id;} GogBuild;
/* First item with branch null (list is newest first). 0 with *out (generation 1 or 2), E_NO_BUILD, E_GENERATION
 * (out still filled), E_JSON / E_FORMAT. *total = items in the list (may be NULL). */
int gog_parse_builds(const char *json,size_t size,GogBuild *out,unsigned *total);

/* ---- build meta v2 ---- */
enum {GOG_BITNESS_32=1,GOG_BITNESS_64=2};           /* GogDepot.bitness; 0 = osBitness absent (any) */
typedef struct {
 char manifest[33];                                 /* 32 lowercase hex */
 uint64_t size,compressed_size,product;
 char languages[GOG_DEPOT_LANGUAGES_MAX][GOG_LANGUAGE_MAX];unsigned language_count;
 uint8_t bitness,gog_depot,selected;                /* selected: set by gog_meta_select */
} GogDepot;
typedef struct {
 uint64_t base_product;
 char build_id[GOG_BUILD_ID_MAX],install_directory[GOG_INSTALL_DIR_MAX];   /* install_directory "" when absent / unsafe */
 char client_id[GOG_META_CLIENT_MAX+1],client_secret[GOG_META_CLIENT_MAX+1]; /* secrets of the game (Cloud): never logged */
 uint8_t script_interpreter;
 char dependencies[GOG_DEPENDENCIES_MAX][GOG_DEPENDENCY_MAX];unsigned dependency_count;
 GogDepot *depots;unsigned depot_count;             /* managed memory; offlineDepot is not listed */
 uint64_t selected_size,selected_compressed_size;   /* sums over selected depots */
} GogMeta;
/* body: raw meta (zlib or JSON, <= GOG_META_COMPRESSED_MAX). On failure *out is wiped (nothing to free). */
int gog_parse_meta(const unsigned char *body,size_t size,GogMeta *out);
void gog_meta_free(GogMeta *);                      /* wipes (client secret) and frees */
/* Marks the depots to install. language: wanted BCP-47 code (NULL/"" = en-US); fallback en-US, then the first language
 * of the build. Depots of other products only when listed in owned (DLC). 64-bit depots are preferred when the base
 * game has any; depots without osBitness always pass. Galaxy depots (isGogDepot) of owned products are always taken.
 * Returns the number of selected depots, or GOG_MANIFEST_E_LANGUAGE / E_ARGS. chosen receives the language used. */
int gog_meta_select(GogMeta *,const char *language,const uint64_t *owned,unsigned owned_count,char chosen[GOG_LANGUAGE_MAX]);

/* ---- depot manifest v2: GET <cdn>/content-system/v2/meta/<galaxy_path(manifest)> ---- */
enum {GOG_HASH_MD5=1 /* GogFile.md5 is the MD5 of the whole file */,GOG_HASH_PARTS=2 /* multi-chunk file without md5: verify chunk by chunk */};
enum {GOG_FILE_EXECUTABLE=4,                        /* = EPIC_FILE_EXECUTABLE */
      GOG_FILE_SUPPORT_APP=0x40};                     /* "support" file under app\: installed in the game folder (internal) */
typedef struct {unsigned char compressed_md5[16],md5[16];uint32_t compressed_size,size;} GogChunk;   /* unique by compressed_md5, sorted */
typedef struct {uint32_t chunk,size;uint64_t file_offset;} GogPart;                                /* whole chunk (offset 0) */
typedef struct {const char *name;uint64_t size;unsigned char md5[16];uint8_t hash_kind,flags;uint32_t part_first,part_count;} GogFile;
typedef struct {
 GogFile *files;uint32_t file_count;                /* sorted by name (bytewise), '/'-separated relative paths */
 GogChunk *chunks;uint32_t chunk_count;
 GogPart *parts;uint32_t part_count;
 const char **dirs;uint32_t dir_count;              /* DepotDirectory entries (empty folders to create) */
 uint32_t skipped_support,skipped_links,skipped_other;   /* "support" files not under app\, DepotLink, unknown types */
 uint32_t support_app;                                     /* "support" files under app\ installed in the game folder */
 uint64_t install_size,download_size;               /* sum of file sizes / of unique chunk compressed sizes */
 char *strings;size_t strings_size;
} GogDepotManifest;
/* body: raw manifest (zlib or JSON, <= GOG_DEPOT_MANIFEST_COMPRESSED_MAX). On failure *out is zeroed. */
int gog_parse_depot_manifest(const unsigned char *body,size_t size,GogDepotManifest *out);
void gog_depot_manifest_free(GogDepotManifest *);
const GogFile *gog_depot_manifest_find(const GogDepotManifest *,const char *name);   /* exact, O(log n) */
#endif
