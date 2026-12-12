/* SPDX-License-Identifier: GPL-3.0-or-later
 * Epic Games cloud saves (datastorage "savesync", docs/research/EPIC_RESEARCH.md section 5,
 * docs/research/DESIGN_H.md section 3): list the save manifests of one game, download a save set
 * (manifest + 1 MiB chunks through signed readLinks), package local saves into a save manifest +
 * chunks (Legendary SaveGameHelper layout: manifest v18, chunk header v3, 1 MiB windows, zlib)
 * and upload them through signed writeLinks (PUT, chunks first, manifest last), expand
 * CloudSaveFolder variables into a Wine prefix, and compute conflict inputs (local digest/mtime
 * vs remote manifest) for the caller. No UI, no diagnostics: stage and error codes are returned.
 * Secrets (access token, accountId, appName, signed links, save contents) are never logged;
 * request buffers and links are wiped. Synchronous: run on a worker thread. */
#ifndef PS5PCGL_EPIC_CLOUD_H
#define PS5PCGL_EPIC_CLOUD_H
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#define EPIC_CLOUD_HOST "datastorage-public-service-liveegs.live.use1a.on.epicgames.com"
#define EPIC_CLOUD_CHUNK (1024u*1024u)                    /* chunk window (padded with zeros) */
#define EPIC_CLOUD_CHUNK_FILE_MAX (EPIC_CLOUD_CHUNK+EPIC_CLOUD_CHUNK/4u+4096u) /* one chunk file on the wire */
#define EPIC_CLOUD_MAX_FILES 10000u                       /* local files in one save set / remote FML */
#define EPIC_CLOUD_MAX_BYTES (512ull*1024u*1024u)         /* bytes of one save set */
#define EPIC_CLOUD_MAX_CHUNKS 1024u                       /* chunks of one manifest */
#define EPIC_CLOUD_MAX_PARTS 65536u                       /* chunk parts of one manifest */
#define EPIC_CLOUD_MAX_ENTRIES 20000u                     /* listing entries kept */
#define EPIC_CLOUD_LIST_LIMIT (4u*1024u*1024u)            /* listing / link JSON */
#define EPIC_CLOUD_MANIFEST_LIMIT (16u*1024u*1024u)       /* manifest file and its decompressed body */
#define EPIC_CLOUD_PATH_MAX 1024u                         /* bytes incl. NUL (relative names and resolved paths) */
#define EPIC_CLOUD_LINK_MAX 4096u                         /* signed URL */
#define EPIC_CLOUD_NAME_MAX 40u                           /* "YYYY.MM.DD-HH.MM.SS.manifest" + NUL */
#define EPIC_CLOUD_SAME_AGE 60                            /* seconds: Legendary SAME_AGE window */
#define EPIC_CLOUD_DEPTH_MAX 32u                          /* directory depth of a save folder */

/* Error codes (return values; 0 = ok). Stable: integration maps them to diagnostics. */
enum {
 EPIC_CLOUD_OK=0,
 EPIC_CLOUD_E_ARGUMENT=1,      /* NULL / malformed account id, app name, token, path */
 EPIC_CLOUD_E_TRANSPORT=2,     /* DNS, connect, TLS I/O, timeout (after retries) */
 EPIC_CLOUD_E_CERTIFICATE=3,   /* TLS peer not trusted / wrong name */
 EPIC_CLOUD_E_AUTH=4,          /* datastorage 401/403: token expired or lacks permission */
 EPIC_CLOUD_E_REFUSED=5,       /* datastorage other 4xx */
 EPIC_CLOUD_E_SERVER=6,        /* 5xx after retries */
 EPIC_CLOUD_E_THROTTLED=7,     /* 429 after retries */
 EPIC_CLOUD_E_RESPONSE=8,      /* malformed listing / link JSON */
 EPIC_CLOUD_E_LINK=9,          /* signed link missing or rejected by the URL check */
 EPIC_CLOUD_E_LINK_REFUSED=10, /* signed link answered 401/403 (bad or expired signature) */
 EPIC_CLOUD_E_NOT_FOUND=11,    /* manifest index out of range, 404 on a link */
 EPIC_CLOUD_E_DAMAGED=12,      /* manifest/chunk format, SHA-1, GUID, size or file hash mismatch */
 EPIC_CLOUD_E_INCOMPLETE=13,   /* a chunk of the manifest is not in the Cloud */
 EPIC_CLOUD_E_TOO_LARGE=14,    /* a limit above was exceeded */
 EPIC_CLOUD_E_LOCAL_IO=15,     /* local read/write/mkdir/rename failed */
 EPIC_CLOUD_E_LOCAL_CHANGED=16,/* a save file changed while it was packaged */
 EPIC_CLOUD_E_PATH=17,         /* unsafe remote name / CloudSaveFolder not resolvable */
 EPIC_CLOUD_E_EMPTY=18,        /* upload: no save files (after filters) */
 EPIC_CLOUD_E_CANCELLED=19,
 EPIC_CLOUD_E_MEMORY=20,       /* memory_budget refused a buffer */
 EPIC_CLOUD_E_UNSUPPORTED=21,  /* encrypted manifest/chunk, unknown format version */
 EPIC_CLOUD_E_COUNT
};
/* Stage of the failure (EpicCloudStatus.stage). */
enum {EPIC_CLOUD_STAGE_NONE=0,EPIC_CLOUD_STAGE_LIST=1,EPIC_CLOUD_STAGE_LINKS=2,EPIC_CLOUD_STAGE_MANIFEST=3,
      EPIC_CLOUD_STAGE_CHUNK=4,EPIC_CLOUD_STAGE_WRITE=5,EPIC_CLOUD_STAGE_SCAN=6,EPIC_CLOUD_STAGE_PACK=7,
      EPIC_CLOUD_STAGE_UPLOAD=8,EPIC_CLOUD_STAGE_COMMIT=9};
typedef struct {int stage,http_status;unsigned attempts,retry_after;} EpicCloudStatus; /* last request */

/* ---- transport (injectable; default = HTTPS over steam_tls with the public CA bundle) ---- */
enum {EPIC_CLOUD_GET=1,EPIC_CLOUD_POST=2,EPIC_CLOUD_PUT=3};
typedef struct {
 int method;                     /* EPIC_CLOUD_GET/POST/PUT */
 const char *host,*path;         /* validated host name; path starts with '/' (query included) */
 const char *authorization;      /* "bearer <token>" or NULL (signed links); secret */
 const char *content_type;       /* POST/PUT body type, NULL for GET */
 const unsigned char *body;size_t body_size;
 size_t response_limit;          /* longer response bodies fail with STEAM_IO_LIMIT */
} EpicCloudRequest;
/* send: 0 with *status (any HTTP status), *body (managed memory, NUL-terminated, may be NULL when
 * empty; caller memory_free) and *retry_after (seconds, 0 = absent); or a negative STEAM_IO_* code. */
typedef struct {
 int (*send)(void *ctx,const EpicCloudRequest *request,unsigned char **body,size_t *size,int *status,unsigned *retry_after);
 void *ctx;
} EpicCloudTransport;
/* HTTPS/1.1 client on port 443 (one connection per request, Connection: close). cancelled must
 * outlive the transport. The request buffer is wiped after sending. */
void epic_cloud_transport_https(EpicCloudTransport *transport,atomic_int *cancelled);

typedef struct {
 EpicCloudTransport transport;
 atomic_int *cancelled;          /* may be NULL */
 const char *account_id;         /* 32 lowercase hex digits; secret */
 const char *app_name;           /* Epic appName [A-Za-z0-9._-]{1,128}; secret */
 const char *access_token;       /* launcher access token (eg1); secret */
 const char *host;               /* NULL = EPIC_CLOUD_HOST */
 unsigned attempts;              /* per request, 0 = 5 (5xx, 429, transport errors) */
 unsigned retry_base_ms;         /* 0 = 1000; doubled per retry (1/2/4/8 s) */
 unsigned retry_cap_ms;          /* 0 = 60000; cap for waits including Retry-After */
 void (*progress)(void *ctx,uint64_t done,uint64_t total);void *progress_ctx; /* chunk bytes, may be NULL */
} EpicCloudIo;

/* ---- listing ---- */
typedef struct EpicCloudListing EpicCloudListing;
typedef struct {
 const char *name;               /* "YYYY.MM.DD-HH.MM.SS.manifest"; valid while the listing lives */
 int64_t build_time;             /* UTC unix seconds parsed from the name */
 int64_t last_modified;          /* "lastModified" (UTC unix seconds), -1 when absent/unparsable */
} EpicCloudManifest;
/* GET .../savesync/{accountId}/{appName}/ (all files of the game, with readLinks). */
int epic_cloud_list(const EpicCloudIo *io,EpicCloudListing **out,EpicCloudStatus *status);
/* Parser of the listing / link JSON ({"files":{key:{readLink|writeLink,lastModified,...}}}). Keys are
 * "<rel>" or "[prefix/]<accountId>/<appName>/<rel>"; entries for other accounts/apps, unsafe or
 * unknown names and invalid links are skipped (counted). */
int epic_cloud_parse_listing(const char *json,size_t size,const char *account_id,const char *app_name,EpicCloudListing **out);
size_t epic_cloud_manifest_count(const EpicCloudListing *listing);
int epic_cloud_manifest_at(const EpicCloudListing *listing,size_t index,EpicCloudManifest *out); /* newest first; 0 / -1 */
size_t epic_cloud_chunk_count(const EpicCloudListing *listing);   /* chunk files with a link */
unsigned epic_cloud_skipped(const EpicCloudListing *listing);     /* entries dropped by the parser */
/* Signed link of a relative name ("manifests/..", "ChunksV4/.."); NULL when absent. Secret. */
const char *epic_cloud_link(const EpicCloudListing *listing,const char *rel);
void epic_cloud_listing_free(EpicCloudListing *listing);         /* wipes links */

/* ---- transfers ---- */
typedef struct {
 uint32_t files,chunks,fetches,backed_up;
 uint64_t bytes;                 /* save bytes written / packaged */
 unsigned char digest[20];       /* set digest (epic_cloud_local_state formula) */
 char manifest[EPIC_CLOUD_NAME_MAX];
 int64_t build_time;
} EpicCloudTransfer;
/* Downloads manifest `index` of the listing: verifies the manifest and every chunk (GUID, SHA-1 or
 * rolling hash, sizes) and every file SHA-1, stages files in work_dir (created 0700), then copies
 * existing local files that would be replaced into backup_dir/<rel> (NULL = no backup), moves the
 * staged files into save_dir (created) and sets their mtime to the manifest time. Nothing in save_dir
 * changes before every file verified and every destination was checked (a directory in the way of a file
 * fails before any change). Manifest names must be unique ignoring ASCII case and no name may be a folder of
 * another. Windows ignores case: each name takes the spelling of an existing folder/file in save_dir that differs only
 * in case (exact spelling first), and a new folder spelled two ways in one manifest is created once; the backup,
 * the move and the transfer digest use those on-disk names (so the next local state matches). Chunks missing from the
 * listing are requested by POST. Needs ~256 KiB of thread stack. */
int epic_cloud_download(const EpicCloudIo *io,const EpicCloudListing *listing,size_t index,const char *save_dir,const char *work_dir,const char *backup_dir,EpicCloudTransfer *out,EpicCloudStatus *status);
/* CloudIncludeList / CloudExcludeList values (comma separated; NULL = none). A pattern matches when it
 * ends with '/' and prefixes the name, is a suffix of the name, or matches it as a glob ('*', '?');
 * ASCII case-insensitive (Windows semantics of the game data). */
typedef struct {const char *include,*exclude;} EpicCloudFilter;
/* Packages save_dir (filters applied) into manifest "<now as YYYY.MM.DD-HH.MM.SS>.manifest" (custom field
 * CloudSaveFolder = cloud_folder, "" when NULL) + chunks, POSTs the names for writeLinks and PUTs chunks, then the
 * manifest. Files are read twice (hashing, then upload); a change in between is E_LOCAL_CHANGED. A set Windows cannot
 * hold (two names equal ignoring case, or a file named like another file's folder ignoring case) is E_PATH, nothing sent. */
int epic_cloud_upload(const EpicCloudIo *io,const char *save_dir,const EpicCloudFilter *filter,const char *cloud_folder,int64_t now,EpicCloudTransfer *out,EpicCloudStatus *status);

/* ---- conflict inputs ---- */
typedef struct {
 uint32_t files;uint64_t bytes;
 int64_t latest_mtime;           /* newest file mtime (UTC unix), 0 when no files */
 unsigned char digest[20];       /* SHA-1 over files sorted by name: name NUL size(u64 LE) sha1(20) */
} EpicCloudLocalState;
/* Scans save_dir (missing folder = no files). Regular files only; symlinks skipped. */
int epic_cloud_local_state(const char *save_dir,const EpicCloudFilter *filter,EpicCloudLocalState *out);
/* What the caller remembers after a successful sync (both sides equal digest + remote manifest name). */
typedef struct {int valid;unsigned char digest[20];char manifest[EPIC_CLOUD_NAME_MAX];} EpicCloudBaseline;
enum {EPIC_CLOUD_SYNC_NONE=0,     /* no saves anywhere */
      EPIC_CLOUD_SYNC_UP_TO_DATE=1,EPIC_CLOUD_SYNC_DOWNLOAD=2,EPIC_CLOUD_SYNC_UPLOAD=3,
      EPIC_CLOUD_SYNC_CONFLICT=4};/* both changed since the baseline: the player decides */
enum {EPIC_CLOUD_AGE_NONE=0,EPIC_CLOUD_AGE_SAME=1,EPIC_CLOUD_AGE_LOCAL_NEWER=2,EPIC_CLOUD_AGE_REMOTE_NEWER=3};
typedef struct {int verdict,age;int local_changed,remote_changed;int64_t local_time,remote_time;} EpicCloudDecision;
/* remote = newest manifest (NULL when the Cloud has none). With a baseline: changed sides decide
 * (both = CONFLICT). Without one: Legendary check_savegame_state (|diff| < 60 s = up to date). */
int epic_cloud_decide(const EpicCloudLocalState *local,const EpicCloudManifest *remote,const EpicCloudBaseline *baseline,EpicCloudDecision *out);

/* ---- CloudSaveFolder ---- */
typedef struct {
 const char *prefix_root;        /* folder holding drive_c */
 const char *install_dir;        /* game folder; NULL = {InstallDir} not resolvable */
 const char *account_id;         /* {EpicId}; secret */
 const char *user;               /* prefix user, NULL = "prospero" */
} EpicCloudPathVars;
/* Expands {InstallDir} {EpicId} {AppData} (= AppData/Local) {UserDir} (= Documents) {UserProfile}
 * {UserSavedGames} (= Saved Games), case-insensitive, '\' -> '/'. The value must start with a root
 * variable; '..', '.', unknown variables, drive letters and control characters are refused (E_PATH).
 * Existing path components are matched case-insensitively (Windows names on a case-sensitive disk).
 * out never has a trailing '/'. */
int epic_cloud_resolve_folder(const char *cloud_save_folder,const EpicCloudPathVars *vars,char *out,size_t capacity);

/* ---- helpers (host tests) ---- */
/* "YYYY.MM.DD-HH.MM.SS" + ".manifest" for a UTC time; 0 / -1. */
int epic_cloud_manifest_name(int64_t utc,char out[EPIC_CLOUD_NAME_MAX]);
int epic_cloud_parse_manifest_name(const char *name,int64_t *utc);
/* https://host[:443]/path[?query] -> host, path (with query). 0 / -1. */
int epic_cloud_parse_link(const char *url,char *host,size_t host_capacity,char *path,size_t path_capacity);
/* zlib stream (fixed-Huffman deflate with run-length matches); returns size or 0 when out is too small. */
size_t epic_cloud_zlib(const unsigned char *in,size_t size,unsigned char *out,size_t capacity);
int epic_cloud_filter_match(const EpicCloudFilter *filter,const char *name); /* 1 = packaged */
const char *epic_cloud_error_name(int error);
#endif
