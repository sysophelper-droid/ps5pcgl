/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_EPIC_INSTALL_H
#define PS5PCGL_EPIC_INSTALL_H
/* Epic Games installer engine (docs/EPIC_INSTALL.md, DESIGN_H section 3 "Instalacja"): the launcher assets/v2 call
 * (CDN manifest URIs, manifest SHA-1, keys of encrypted manifests), the manifest download over the CDN entries, and the
 * per-package install session in the shared game folder "<games>/epic-<n>" of install_store: plan against the stored
 * manifest of the installed version (unchanged files kept, removed files deleted), parallel chunk download (one
 * keep-alive CDN connection per worker, rotation over the CDN bases), decode (epic_chunk: AES-GCM, zlib, SHA-1/rolling),
 * scatter of the chunk parts into staging files, a resumable chunk journal, SHA-1 of every staged file before anything
 * replaces the installed files, then the commit (renames, removals, stored manifest). "Sprawdź pliki" re-hashes the
 * installed files against the stored manifest; a repair rewrites the damaged ones.
 * The record (install.rec), the queue, storage targets, removal and moves stay with install_store/download_manager.
 * Files in "<game>/.ps5steam": epic-manifest-<pkg>.bin (stored model, no keys), epic-journal-<pkg>.bin,
 * epic-stage-<pkg>/m<index%256>/<file index>, commit-<pkg> (install_commit_pending/clear), epic-direct-<pkg> (fresh install
 * written straight into the game folder: no staging, no renames at the commit; docs/EPIC_INSTALL.md "Zapis bezpośredni"). <pkg> = the package's game id (the game,
 * or one of its DLC with its own manifest). Everything blocks: download thread only. Nothing is logged here: tokens,
 * signed CDN queries, keys, appNames and file names never leave the structures; results are the codes below.
 * GOG packages (GOG_DESIGN §3.6) run through the same engine: the package's game id names the provider, so its files are
 * gog-manifest-/gog-journal-/gog-stage-/gog-direct-<pkg> (commit-<pkg> stays shared); the chunks come from an
 * EpicChunkSource (secure link URLs, zlib + MD5 decode, renewal on 401/403) and files are checked with MD5 (whole file or
 * part by part, EPIC_FILE_HASH_*) instead of SHA-1. A spec without a source is the Epic path, byte for byte as before. */
#include "epic_chunk.h"
#include "epic_manifest.h"
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#define EPIC_ASSETS_HOST "launcher-public-service-prod06.ol.epicgames.com"
#define EPIC_ASSETS_LIMIT (1024u*1024u)
#define EPIC_ASSETS_TOKEN_MAX 8192u            /* bearer token in the extra header block (as epic_library) */
#define EPIC_INSTALL_SECRETS 16u
#define EPIC_INSTALL_WORKERS 16u               /* CDN connections at most (8: ~27 MB/s, 96% of worker time in the network, console 2026-10-26) */
#define EPIC_INSTALL_ROUNDS 3u                 /* download + verify rounds before EPIC_INSTALL_E_DAMAGED */
#define EPIC_INSTALL_CREATE_SLOTS 4u           /* workers inside open(O_CREAT) at once (console /data: ~85 creates/s whatever the threads, 2026-10-28) */
#define EPIC_INSTALL_FLUSH_MS 2000u            /* journal written at most this often while chunks arrive */
#define EPIC_STORED_MAX (128u*1024u*1024u)     /* stored manifest file */
#define EPIC_INSTALL_RENEWALS 3u               /* chunk source renewals (new GOG secure link) per chunk fetch */
#define EPIC_CHUNK_URL_MAX 4096u               /* chunk URL of an EpicChunkSource */
enum {EPIC_INSTALL_OK=0,
      EPIC_INSTALL_E_ARGUMENT=1,   /* bad names/token/spec: nothing sent */
      EPIC_INSTALL_E_CANCELLED=2,
      EPIC_INSTALL_E_NETWORK=3,    /* transport (DNS, connect, TLS, timeout): retry later */
      EPIC_INSTALL_E_AUTH=4,       /* assets API 401/403: token rejected or the account lacks the game */
      EPIC_INSTALL_E_NOT_FOUND=5,  /* assets API 404: no Windows build for this account */
      EPIC_INSTALL_E_SERVER=6,     /* 429 / 5xx: retry later */
      EPIC_INSTALL_E_RESPONSE=7,   /* assets JSON malformed / no manifest */
      EPIC_INSTALL_E_MANIFEST=8,   /* every manifest URI failed (status, SHA-1, format) */
      EPIC_INSTALL_E_KEY=9,        /* encrypted manifest/chunk without its key */
      EPIC_INSTALL_E_CDN=10,       /* a chunk failed on every CDN base (status, damaged data) */
      EPIC_INSTALL_E_SPACE=11,
      EPIC_INSTALL_E_IO=12,        /* local file system (errno in stats.sys_errno) */
      EPIC_INSTALL_E_PLAN=13,      /* names not representable on the target (exFAT case folding, path length) */
      EPIC_INSTALL_E_MEMORY=14,
      EPIC_INSTALL_E_DAMAGED=15,   /* staged files still wrong after EPIC_INSTALL_ROUNDS */
      EPIC_INSTALL_E_COUNT};
#define EPIC_DEPLOYMENT_MAX 128u                /* = EPIC_LAUNCH_APP_NAME_MAX */
#define EPIC_SIDECAR_MAX (64u*1024u)            /* sidecar.config string read for deploymentId */
/* ---- launcher assets/v2 ---- */
typedef struct {
    EpicCdnList cdn;                           /* manifest URIs (+ signed queries: secret), SHA-1 of the manifest */
    EpicManifestSecret secrets[EPIC_INSTALL_SECRETS];unsigned secret_count;
    char build_version[128];                   /* elements[0].buildVersion ("" absent) */
    /* R2 (docs/EPIC_LAUNCH.md section 7): elements[0].sidecar.config (a JSON object as a string) "deploymentId", as Legendary
     * core.py get_launch_parameters passes it (-epicdeploymentid); "" absent or not [A-Za-z0-9._-]{1,128}. Not a secret, but
     * like appName never logged. */
    char deployment_id[EPIC_DEPLOYMENT_MAX+1];
} EpicAssets;
/* Pure (tests): the assets/v2 JSON. Secrets: elements[0].secrets as an object {"<32 hex id>":"<64 hex key>"} or an array
 * of {"id"|"guid"|"secretGuid":..., "key"|"value"|"secret":...} (format not confirmed [Z]); malformed entries skipped. */
int epic_install_parse_assets(const char *json,size_t size,EpicAssets *out);
/* GET .../assets/v2/platform/Windows/namespace/{ns}/catalogItem/{id}/app/{appName}/label/Live with the launcher token.
 * EPIC_INSTALL_* code; *http_status (may be NULL) = last HTTP status (0 none). */
int epic_install_assets(const char *token,const char *ns,const char *catalog,const char *app,atomic_int *cancel,EpicAssets *out,int *http_status);
void epic_assets_wipe(EpicAssets *assets);
/* R2: the deployment id of an installed game for its start (blocking GET of assets/v2 with the launcher token, the same
 * request as the install's). 0 found (out = id), 1 the answer names none, else an EPIC_INSTALL_* code (no answer). */
int epic_install_deployment_id(const char *token,const char *ns,const char *catalog,const char *app,atomic_int *cancel,
                               char out[EPIC_DEPLOYMENT_MAX+1]);
/* Manifest over the CDN entries in order (first good one): SHA-1 = assets hash, parsed with the assets keys. limit: largest
 * body accepted (<= EPIC_MANIFEST_MAX_BYTES). retry_after (optional) is seconds for a final 429/503. EPIC_INSTALL_* code. */
int epic_install_fetch_manifest(const EpicAssets *assets,size_t limit,atomic_int *cancel,EpicManifest *out,unsigned *retry_after);
/* Record gid of a manifest: the first 8 bytes of its body SHA-1 (little endian), never 0. */
uint64_t epic_install_gid(const EpicManifest *manifest);
/* CRC-32 of the build version (record build_id, 0 = unknown). */
uint32_t epic_install_build_id(const char *build_version);

/* ---- stored manifest (".ps5steam/epic-manifest-<pkg>.bin", epic_store.c): files, parts, chunks, body SHA-1, launch exe/command ---- */
int epic_install_manifest_save(const char *game_dir,uint32_t package,const EpicManifest *manifest);
/* 0 loaded (epic_manifest_free), 1 absent, -1 errno (EBADMSG damaged). */
int epic_install_manifest_load(const char *game_dir,uint32_t package,EpicManifest *out);
int epic_install_manifest_remove(const char *game_dir,uint32_t package);
/* Frees a loaded stored manifest (same as epic_manifest_free; epic_store.c needs no manifest parser). */
void epic_stored_free(EpicManifest *manifest);

/* ---- package session ---- */
enum {EPIC_PROGRESS_DOWNLOAD=1,EPIC_PROGRESS_VALIDATE=2,EPIC_PROGRESS_COMMIT=3,EPIC_PROGRESS_CHECK=4};
typedef struct {
    uint64_t download_total,download_done;     /* compressed chunk bytes of this run (journal-done chunks excluded) */
    uint64_t write_total,write_done;           /* bytes of the files written */
    uint64_t phase_done,phase_total;           /* EPIC_PROGRESS_VALIDATE/COMMIT/CHECK bytes */
    uint32_t files_total,files_done,chunks_total,chunks_done,chunks_resumed,removed,rounds;
    int phase,http_status,sys_errno,chunk_error; /* last chunk failure: HTTP status / EPIC_CHUNK_E_* */
    unsigned retry_after;                      /* seconds to pass to the queue after the final 429/503 */
    uint32_t renewals;                         /* chunk source renewals of this run (GOG secure link) */
} EpicPackageStats;
typedef void (*EpicInstallProgressFn)(void *ctx,const EpicPackageStats *stats);
/* Chunk source of a non-Epic package (GOG: gog_cdn.c). Called from the worker threads at once: the implementation locks
 * what it shares. chunk_url: URL (https, secret: never logged) of chunk c on base (mirror) n (any n: taken modulo the
 * base count); length, or -1 (no URL: the chunk fails as EPIC_INSTALL_E_CDN). decode: the downloaded bytes of chunk c into
 * window (capacity >= its window_size); 0 with *out == window_size, EPIC_CHUNK_E_* (data: next base), or
 * EPIC_CHUNK_E_MEMORY. renew (may be NULL): the CDN answered 401/403 - fetch new URLs (another worker may have done it a
 * moment ago: then 0 at once); 0 retry, -1 give up (the base counts as failed). */
typedef struct {
    void *ctx;
    int (*chunk_url)(void *ctx,const EpicManifest *m,uint32_t c,unsigned base,char *url,size_t capacity);
    unsigned (*base_count)(void *ctx);
    int (*decode)(void *ctx,const EpicManifest *m,uint32_t c,const unsigned char *data,size_t size,unsigned char *window,size_t capacity,size_t *out);
    int (*renew)(void *ctx,atomic_int *cancel);
    unsigned (*chunk_base_count)(void *ctx,const EpicManifest *m,uint32_t c);
    size_t max_window;                         /* largest window accepted (0 = EPIC_CHUNK_MAX_WINDOW) */
} EpicChunkSource;
typedef struct {
    const char *game_dir;                      /* "<games>/epic-<n>" (exists, with .ps5steam) */
    uint32_t package;                          /* game id of the package (names of its .ps5steam files) */
    const EpicManifest *target;                /* manifest to install */
    const EpicManifest *previous;              /* stored manifest of the installed version, NULL = fresh */
    const uint8_t *rewrite;                    /* per target file: 1 = write even when unchanged (repair), may be NULL */
    const EpicManifest *const *others;unsigned other_count; /* target manifests of the other packages: their files are never removed */
    const EpicAssets *assets;                  /* CDN bases and chunk keys (Epic; NULL with a source) */
    const EpicChunkSource *source;             /* NULL = Epic CDN (assets); else chunks of another provider (GOG) */
    void (*cdn_prepare)(void *ctx,const EpicManifest *m,uint32_t c,const EpicAssets *a,const EpicChunkSource *s,
                        char manual[128],char automatic[128]);   /* initiating thread, before downloads */
    void (*cdn_failed)(void *ctx,const char *host);               /* worker thread */
    unsigned workers;                          /* 1..EPIC_INSTALL_WORKERS (0 = 4) */
    size_t buffer_budget;                      /* bytes for chunk buffers (each worker: compressed + window) */
    uint64_t reserve;                          /* free space kept beyond INSTALL_SPACE_RESERVE (console reserve) */
    atomic_int *cancel;
    EpicInstallProgressFn progress;void *ctx;  /* caller's thread, at most every ~200 ms and at phase changes */
} EpicPackageSpec;
/* Provider mirror locations for the install and short benchmarks. Paths can contain secrets. */
unsigned epic_install_cdn_count(const EpicManifest *m,uint32_t c,const EpicAssets *a,const EpicChunkSource *s);
int epic_install_cdn_location(const EpicManifest *m,uint32_t c,const EpicAssets *a,const EpicChunkSource *s,
                              unsigned base,char host[128],char *path,size_t cap);
/* Plan, download, verify and commit one package. On EPIC_INSTALL_OK the files match target, the stored manifest is
 * target and the commit marker "commit-<pkg>" still exists (the caller saves the record, then epic_install_commit_done).
 * Any failure keeps the journal and staged data for the next run (the same target continues where it stopped). */
int epic_install_package(const EpicPackageSpec *spec,EpicPackageStats *stats);
/* After the record names the new manifest: removes "commit-<pkg>". 0 or -1. */
int epic_install_commit_done(const char *game_dir,uint32_t package);
/* Cancelled install/update: journal, staging and the direct-write marker of the package removed (files a fresh install
 * wrote in place stay: a cancelled first install removes the whole game folder, download_manager cleanup_cancelled). 0 or -1. */
int epic_install_discard(const char *game_dir,uint32_t package);
/* A package no longer installed (DLC dropped): its files that no other package lists are deleted, then its stored
 * manifest. 0 or -1 errno. */
int epic_install_remove_package(const char *game_dir,uint32_t package,const EpicManifest *previous,const EpicManifest *const *others,unsigned other_count);

/* ---- "Sprawdź pliki" ---- */
typedef struct {
    uint32_t files_checked,files_missing,files_bad,file_count;
    uint64_t bytes_checked;
    uint8_t *bad;                              /* per file of the manifest: 1 = missing/wrong (managed memory) */
} EpicVerifyReport;
/* SHA-1 (GOG: MD5 / per part) and size of every installed file of manifest (files a later package writes too are skipped). 0 intact,
 * 1 damage found, -1 error (errno; ECANCELED). progress gets EPIC_PROGRESS_CHECK bytes (stats->phase_done/total). */
int epic_install_verify(const char *game_dir,const EpicManifest *manifest,const EpicManifest *const *later,unsigned later_count,
                        atomic_int *cancel,EpicInstallProgressFn progress,void *ctx,EpicVerifyReport *out);
void epic_verify_free(EpicVerifyReport *report);
/* Error texts: catalogue keys (any thread; I18N_KEY_COUNT for OK) and their text in the active language (UI thread only,
 * never NULL). _for: the wording of the package's provider (game_id.h PROVIDER_*: GOG texts). */
unsigned epic_install_error_key(int code);
unsigned epic_install_error_key_for(int code,unsigned provider);
const char *epic_install_error_text(int code);
const char *epic_install_error_text_for(int code,unsigned provider);
#ifdef EPIC_INSTALL_TEST
/* Test: every chunk fetch sleeps ms first (pause/cancel latency, resume). */
void epic_install_test_delay(unsigned ms);
#endif
#endif
