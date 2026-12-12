/* SPDX-License-Identifier: GPL-3.0-or-later
 * Steam depot manifest (zip-wrapped sections) parsed into a compact model.
 * Implemented by steam_manifest.c; consumed by the download manager and the
 * install store. All memory is owned by the SteamManifest (managed budget). */
#ifndef PS5PCGL_STEAM_MANIFEST_H
#define PS5PCGL_STEAM_MANIFEST_H
#include <stddef.h>
#include <stdint.h>
enum {STEAM_FILE_EXECUTABLE=32,STEAM_FILE_DIRECTORY=64,STEAM_FILE_SYMLINK=512};
/* Night 2026-11-15 L2 (docs/STEAM_INSTALL_L2.md section 5): raised for very large games (Playden: manifests > 16 MB). The model
 * needs ~56 B per file + 40 B per chunk + names in managed memory: the budget (64-512 MiB, memory_limit) is the real bound -
 * the download manager shrinks the cover cache before such a manifest and fails with DL_ERR_MEMORY when it still cannot fit. */
#define STEAM_MANIFEST_MAX_FILES 1000000u
#define STEAM_MANIFEST_MAX_CHUNKS 8000000u
#define STEAM_MANIFEST_MAX_BYTES (128u*1024u*1024u) /* compressed download limit (was 64 MiB) */
typedef struct {
    unsigned char sha[20];       /* SHA-1 of decompressed chunk = chunk id */
    uint32_t checksum;           /* Steam Adler-32 (seed 0) of decompressed data */
    uint64_t offset;             /* offset inside the file */
    uint32_t size_original,size_compressed;
} SteamChunkRef;
typedef struct {
    const char *name;            /* UTF-8, '/'-separated, validated relative path (no '..', no abs) */
    const char *link_target;     /* symlink target or NULL */
    uint64_t size;
    uint32_t flags;              /* STEAM_FILE_* */
    unsigned char sha_content[20];
    uint32_t chunk_first,chunk_count; /* index range into SteamManifest.chunks, sorted by offset */
} SteamManifestFile;
typedef struct {
    uint32_t depot_id;
    uint64_t gid;
    uint64_t creation_time;
    uint64_t total_original,total_compressed;
    uint8_t filenames_encrypted;
    SteamManifestFile *files; uint32_t file_count;
    SteamChunkRef *chunks; uint32_t chunk_count;
    char *strings; size_t strings_size; /* storage for names/link targets */
} SteamManifest;
/* Parses the CDN manifest body (zip with one entry). key may be NULL only if
 * filenames are not encrypted. 0 ok; STEAM_IO_PROTOCOL malformed/limits;
 * STEAM_IO_LIMIT allocation. On failure *out is zeroed. */
int steam_manifest_parse(const unsigned char *body,size_t size,const unsigned char key[32],SteamManifest *out);
void steam_manifest_free(SteamManifest *manifest);
/* Exact lookup by name (case-sensitive), NULL if absent. Linear time. */
const SteamManifestFile *steam_manifest_find(const SteamManifest *manifest,const char *name);
#endif
