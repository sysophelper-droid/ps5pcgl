/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_RELEASE_FETCH_H
#define PS5PCGL_RELEASE_FETCH_H
/* Shared download of GitHub release assets for the runtime fetch and the app self-update
 * (docs/NIGHT_PLAN_2026-12-13.md groups A and B). One HTTPS GET that follows GitHub's redirects
 * (github.com -> release-assets/objects.githubusercontent.com), streams into a file, resumes with Range,
 * and checks SHA-256 against an expected value. Zip extraction is confined to one destination folder.
 * Every function returns 0 or a negative RELEASE_FETCH_E_* code; no secrets, no names in diagnostics. */
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#define RELEASE_FETCH_OWNER "sysophelper-droid"
#define RELEASE_FETCH_REPO "ps5pcgl"
#define RELEASE_FETCH_HOST "github.com"
#define RELEASE_FETCH_API_HOST "api.github.com"
#define RELEASE_FETCH_MAX_REDIRECTS 5
/* GitHub's signed asset URLs (release-assets.githubusercontent.com, with a JWT) exceed 1 KiB. */
#define RELEASE_FETCH_URL_MAX 4096

enum {
    RELEASE_FETCH_OK=0,
    RELEASE_FETCH_E_ARG=-1,        /* bad argument or URL outside the allowed hosts */
    RELEASE_FETCH_E_NET=-2,        /* connect / TLS / read failure (retryable) */
    RELEASE_FETCH_E_HTTP=-3,       /* unexpected HTTP status (see *status) */
    RELEASE_FETCH_E_REDIRECT=-4,   /* too many redirects or redirect to a host not allowed */
    RELEASE_FETCH_E_SIZE=-5,       /* body larger than the limit or different from the expected size */
    RELEASE_FETCH_E_DIGEST=-6,     /* SHA-256 mismatch: the partial file is removed */
    RELEASE_FETCH_E_IO=-7,         /* open / write / fsync / rename / mkdir */
    RELEASE_FETCH_E_SPACE=-8,      /* not enough free space (APP_PATHS_CONSOLE_RESERVE kept) */
    RELEASE_FETCH_E_ZIP=-9,        /* malformed zip, unsupported method, bad CRC */
    RELEASE_FETCH_E_PATH=-10,      /* entry escapes the destination (absolute, "..", link) */
    RELEASE_FETCH_E_LIMIT=-11,     /* too many entries / too large total */
    RELEASE_FETCH_E_CANCELLED=-12,
    RELEASE_FETCH_E_MEMORY=-13,
    RELEASE_FETCH_E_JSON=-14
};

/* Progress: bytes done / total (total 0 = unknown). Called from the worker thread. */
typedef void (*ReleaseFetchProgress)(void *ctx,uint64_t done,uint64_t total);

/* Small GET into memory (API JSON), at most limit bytes; *body is freed with release_fetch_free. */
int release_fetch_get(const char *host,const char *path,size_t limit,atomic_int *cancel,char **body,size_t *length,int *status);
void release_fetch_free(void *p);

/* Download https://<host><path> (redirects followed only to GitHub hosts) into dest_path.
 * dest_path + ".part" is used while downloading and resumed with Range when present.
 * expected_size 0 = unknown; sha256_hex (64 lowercase hex) is required. On success dest_path exists, fsynced. */
int release_fetch_download(const char *host,const char *path,const char *dest_path,uint64_t expected_size,
                           const char sha256_hex[65],atomic_int *cancel,ReleaseFetchProgress progress,void *ctx,int *status);

/* Extract a zip (stored / deflate) into dest_dir (created). Rejects absolute names, "..", backslashes,
 * symlinks and entries over the limits; verifies CRC-32. *files receives the number of files written. */
int release_fetch_unzip(const char *zip_path,const char *dest_dir,uint64_t max_total,unsigned max_entries,
                        atomic_int *cancel,ReleaseFetchProgress progress,void *ctx,unsigned *files);

/* 0 when the file system of path has need bytes free beyond the console reserve (APP_PATHS_CONSOLE_RESERVE under
 * /data/) and a small margin; RELEASE_FETCH_E_SPACE or RELEASE_FETCH_E_IO otherwise. */
int release_fetch_space(const char *path,uint64_t need);

/* Test hooks (host harness): connect every host to ip:port in plain HTTP/TLS-less mode. Only builds with
 * -DRELEASE_FETCH_TEST honour it (a no-op otherwise: the app never speaks plain HTTP); NULL clears. */
void release_fetch_test_override(const char *ip,unsigned port);
#ifdef RELEASE_FETCH_TEST
/* Test hook: response-head deadline and the transfer floor (defaults 30 s; 64 KiB per 60 s). */
void release_fetch_test_timing(unsigned head_ms,unsigned window_ms,unsigned floor_bytes);
#endif

#endif
