/* SPDX-License-Identifier: GPL-3.0-or-later
 * Steam CDN client: keep-alive HTTPS (public CA bundle), chunk processing.
 * One SteamCdn = one persistent connection; use one per download thread. */
#ifndef PS5PCGL_STEAM_CDN_H
#define PS5PCGL_STEAM_CDN_H
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include "steam_depot.h"
#include "steam_manifest.h"
typedef struct SteamCdn SteamCdn;
SteamCdn *steam_cdn_create(const SteamCdnServer *server,atomic_int *cancelled);
void steam_cdn_destroy(SteamCdn *cdn);
/* A connection to host (lowercase name, HTTPS port 443) whose requests may use any absolute path (Epic CDN:
 * "/Builds/.../ChunksV4/..."). Same keep-alive client, limits and secrecy rules as steam_cdn_create. */
SteamCdn *steam_cdn_create_host(const char *host,atomic_int *cancelled);
/* GET path (must start with "/depot/", or any "/..." for steam_cdn_create_host); body bounded by limit (managed memory,
 * caller memory_free). Reconnects once on a closed keep-alive connection.
 * 0 with *status set (any HTTP status), or STEAM_IO_*. */
int steam_cdn_get(SteamCdn *cdn,const char *path,size_t limit,unsigned char **body,size_t *size,int *status);
/* Paths: "/depot/<id>/manifest/<gid>/5/<code>" and "/depot/<id>/chunk/<sha1 hex>". */
/* Single sample (own keep-alive connection, Range 0..2 MiB, body discarded). All phases share one deadline. Bytes per second
 * of the body from the first request on: complete responses (a small body is asked again on the same connection, up to
 * STEAM_CDN_PROBE_ROUNDS requests or STEAM_CDN_PROBE_TARGET bytes: one small chunk measures the round trip, not the link),
 * or a cut-off one with at least STEAM_CDN_PROBE_MIN bytes by the deadline (a slow link still gets a rate). 0 = transport
 * error, non-2xx or too little data. A server ignoring Range is read up to the limit. */
#define STEAM_CDN_PROBE_BYTES 2097152u
#define STEAM_CDN_PROBE_LAST "2097151"
#define STEAM_CDN_PROBE_MIN 65536u
#define STEAM_CDN_PROBE_TARGET 262144u
#define STEAM_CDN_PROBE_ROUNDS 8u
uint32_t steam_cdn_probe(SteamCdn *c,const char *path,unsigned ms);
int steam_cdn_manifest_path(uint32_t depot,uint64_t gid,uint64_t code,char *out,size_t capacity);
int steam_cdn_chunk_path(uint32_t depot,const unsigned char sha[20],char *out,size_t capacity);
/* Decrypts (steam_symm_decrypt), decompresses (PK zip / VZa LZMA / VSZa zstd)
 * and verifies size, Steam Adler-32 and SHA-1 against ref. out must hold
 * ref->size_original bytes. scratch must hold size bytes (decrypt buffer).
 * 0 ok; STEAM_IO_PROTOCOL on any mismatch. */
int steam_chunk_process(const unsigned char *data,size_t size,const unsigned char key[32],const SteamChunkRef *ref,unsigned char *scratch,unsigned char *out);
/* ---- WP-C backward-compatible extensions (docs/STEAM_CDN.md) ---- */
/* steam_chunk_process without a scratch buffer: data (size bytes) is decrypted in place and its
 * contents are destroyed; out must not overlap data. Same checks and results. */
int steam_chunk_process_inplace(unsigned char *data,size_t size,const unsigned char key[32],const SteamChunkRef *ref,unsigned char *out);
/* Largest chunk accepted by steam_chunk_process (size_original and size_compressed). */
#define STEAM_CHUNK_MAX_SIZE (16u*1024u*1024u)
/* Like steam_cdn_get, but a 2xx body is written into the caller's buffer (no allocation);
 * a body larger than capacity is STEAM_IO_LIMIT. For non-2xx statuses *size is 0. */
int steam_cdn_get_into(SteamCdn *cdn,const char *path,unsigned char *buffer,size_t capacity,size_t *size,int *status);
#define STEAM_CDN_INSTALL_RETRY_MAX 120u
/* Retry-After of the last response: 1..120 s for create_host, up to 3600 s for Steam; 0 absent or invalid. */
unsigned steam_cdn_retry_after(const SteamCdn *cdn);
/* Before an already scheduled Epic/GOG retry: wait for a 429/503 hint, or exponential backoff with jitter.
 * Returns STEAM_IO_CANCELLED if interrupted. Other statuses do not wait. */
int steam_cdn_install_wait(int status,unsigned retry_after,unsigned attempt,atomic_int *cancel);
/* Mirror rotation (Epic manifest/chunks, GOG depot manifests): a Retry-After hint describes the server that sent it.
 * note records a 429/503 from host (its hint, else the backoff above for attempt; other statuses are ignored).
 * wait runs before a request to host: at once for a host without a running hint (failover), else until its hint ends,
 * or until the smallest running hint once all of the round's mirrors (distinct hosts) are throttled.
 * STEAM_IO_CANCELLED if interrupted. A full table replaces the entry whose hint ends first. */
#define STEAM_CDN_THROTTLE_HOSTS 8u
typedef struct {unsigned count;struct {char host[128];uint64_t until;} e[STEAM_CDN_THROTTLE_HOSTS];} SteamCdnThrottle;
void steam_cdn_throttle_note(SteamCdnThrottle *throttle,const char *host,int status,unsigned retry_after,unsigned attempt);
int steam_cdn_throttle_wait(const SteamCdnThrottle *throttle,const char *host,unsigned mirrors,atomic_int *cancel);
/* 1.4.3: absolute deadline (np_milliseconds clock) every later phase of this connection's requests ends by (connect, header,
 * body), 0 = none (only the per-phase timeouts). steam_cdn_probe sets its own and clears it when done. */
void steam_cdn_set_deadline(SteamCdn *cdn,uint64_t deadline_ms);
typedef struct {uint64_t requests,connections,reconnects,body_bytes;} SteamCdnStats;
void steam_cdn_stats(const SteamCdn *cdn,SteamCdnStats *out);
#endif
