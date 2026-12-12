/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_GOG_CLOUD_H
#define PS5PCGL_GOG_CLOUD_H
/* GOG Cloud saves (docs/GOG_CLOUD.md, GOG_DESIGN §5): the game's client secret from its build meta (never stored), the
 * save locations of remote-config.gog.com (cloudStorage: enabled, locations {name, location}; none = __default), the
 * locations expanded in the game's Wine prefix (<?INSTALL?>, <?SAVED_GAMES?>, <?APPLICATION_DATA_LOCAL?>,
 * <?APPLICATION_DATA_LOCAL_LOW?>, <?APPLICATION_DATA_ROAMING?>, <?DOCUMENTS?>, %LocalAppData%, %AppData%, %USERPROFILE%;
 * existing folders matched ignoring case), the listing (cloudstorage.gog.com/v1/{user}/{clientId}: name, hash = MD5 of the
 * stored gzip; 404 = empty; the deleted-file marker hash skipped), downloads (gzip decoded, CRC-32 and size checked, staged
 * in work/, replaced files copied to backup/, mtime from X-Object-Meta-LocalLastModified), uploads (gzip, Etag = its MD5,
 * X-Object-Meta-LocalLastModified) and deletions, and the baseline GCB1 (account hash, our MD5 of every file's content and
 * the Cloud's hash at the last sync: the Cloud's hash of a gzip cannot be compared with a local file). Decision per game:
 * both sides changed since the baseline = conflict (the player chooses); no baseline with saves on both sides = conflict.
 * Tokens, user id, client id/secret, file names and save contents never reach logs; results are codes and counts.
 * Blocking: the GOG Cloud thread of download_manager only. */
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#define GOG_CLOUD_HOST "cloudstorage.gog.com"
#define GOG_REMOTE_CONFIG_HOST "remote-config.gog.com"
#define GOG_CLOUD_MAX_FILES 10000u
#define GOG_CLOUD_MAX_BYTES (512ull*1024u*1024u)
#define GOG_CLOUD_FILE_MAX (256u*1024u*1024u)
#define GOG_CLOUD_LIST_LIMIT (4u*1024u*1024u)
#define GOG_CLOUD_LOCATIONS_MAX 16u
#define GOG_CLOUD_PATH_MAX 1024u
#define GOG_CLOUD_NAME_MAX 64u                 /* location name (the Cloud's first path element) */
#define GOG_REMOTE_CONFIG_LIMIT (256u*1024u)
#define GOG_CLOUD_DEPTH_MAX 32u
#define GOG_CLOUD_BASELINE_FILE "gog-baseline.bin"
#define GOG_CLOUD_DELETED_HASH "aadd86936a80ee8a369579c3926f1b3c"
#define GOG_CLOUD_AGENT "GOGGalaxyCommunicationService/2.0.13.27 (Windows_32bit) dont_sync_marker/true installation_source/gog"
enum {GOG_CLOUD_OK=0,GOG_CLOUD_E_ARGUMENT=1,GOG_CLOUD_E_TRANSPORT=2,GOG_CLOUD_E_AUTH=3 /* 401/403 */,GOG_CLOUD_E_REFUSED=4 /* other 4xx */,
      GOG_CLOUD_E_SERVER=5 /* 5xx, 429 */,GOG_CLOUD_E_RESPONSE=6,GOG_CLOUD_E_TOO_LARGE=7,GOG_CLOUD_E_LOCAL_IO=8,GOG_CLOUD_E_PATH=9,
      GOG_CLOUD_E_CANCELLED=10,GOG_CLOUD_E_MEMORY=11,GOG_CLOUD_E_DAMAGED=12 /* gzip CRC / size */,GOG_CLOUD_E_DISABLED=13,
      GOG_CLOUD_E_LOCAL_CHANGED=14,GOG_CLOUD_E_COUNT};
/* Stages (cloud.failed 60 + stage). */
enum {GOG_CLOUD_STAGE_TOKEN=1,GOG_CLOUD_STAGE_CONFIG=2,GOG_CLOUD_STAGE_LIST=3,GOG_CLOUD_STAGE_DOWNLOAD=4,GOG_CLOUD_STAGE_WRITE=5,
      GOG_CLOUD_STAGE_SCAN=6,GOG_CLOUD_STAGE_UPLOAD=7,GOG_CLOUD_STAGE_DELETE=8,GOG_CLOUD_STAGE_BASELINE=9};
/* Verdicts (= EPIC_CLOUD_SYNC_* values; cloud.stage 70 + verdict). */
enum {GOG_CLOUD_SYNC_NONE=0,GOG_CLOUD_SYNC_UP_TO_DATE=1,GOG_CLOUD_SYNC_DOWNLOAD=2,GOG_CLOUD_SYNC_UPLOAD=3,GOG_CLOUD_SYNC_CONFLICT=4};
typedef struct {char name[GOG_CLOUD_NAME_MAX],location[GOG_CLOUD_PATH_MAX];} GogCloudLocation;
typedef struct {int enabled;unsigned count;GogCloudLocation loc[GOG_CLOUD_LOCATIONS_MAX];} GogCloudLocations;
/* Pure (tests): remote-config JSON (content.Windows.cloudStorage). enabled 0 = the game keeps no saves in GOG Cloud. No
 * locations: "__default" = %LocalAppData%/GOG.com/Galaxy/Applications/<clientId>/Storage/Shared/Files. 0 or GOG_CLOUD_E_*. */
int gog_cloud_parse_config(const char *json,size_t size,const char *client_id,GogCloudLocations *out);
/* GET remote-config.gog.com/components/galaxy_client/clients/{clientId}?component_version=2.0.45 (public). */
int gog_cloud_locations(const char *client_id,atomic_int *cancel,GogCloudLocations *out,int *status);
/* Location template -> folder in the prefix / game folder (no trailing '/'); 0 or GOG_CLOUD_E_PATH. */
int gog_cloud_resolve(const char *location,const char *prefix_root,const char *install_dir,char *out,size_t capacity);
/* clientSecret of the installed build's game client (builds + meta with the account token; never stored). 0 or GOG_CLOUD_E_*. */
int gog_cloud_client_secret(const char *account_token,uint64_t product,const char *client_id,atomic_int *cancel,char *secret,size_t capacity,int *status);
typedef struct {
    const char *prefix_root,*install_dir,*state_root;  /* state_root: baseline, work/, backup/ (created 0700) */
    const char *user_id,*access_token,*client_id;      /* game client token (gog_auth_game_token) and its user id: secrets */
    atomic_int *cancel;
    void (*progress)(void *ctx,uint64_t done,uint64_t total);void *progress_ctx;
} GogCloudIo;
typedef struct {
    int verdict,baseline;               /* GOG_CLOUD_SYNC_*; baseline 1 = a baseline of this account was used */
    uint32_t local_files,remote_files,downloads,uploads,deletes,backed_up;
    uint64_t local_bytes,remote_bytes;int64_t local_latest,remote_latest;
} GogCloudReport;
enum {GOG_CLOUD_AUTO=0,GOG_CLOUD_KEEP_LOCAL=1,GOG_CLOUD_KEEP_CLOUD=2};
/* One sync of every location: list, scan, baseline, decide; transfers unless the verdict is a conflict and force is
 * GOG_CLOUD_AUTO (report->verdict CONFLICT, nothing changed). After transfers the Cloud is listed again and the baseline
 * saved. *stage / *status: failing stage and HTTP status. 0 or GOG_CLOUD_E_*. */
int gog_cloud_sync(const GogCloudIo *io,const GogCloudLocations *locations,int force,GogCloudReport *report,int *stage,int *status);
/* Pure (tests): gzip (deflate fixed Huffman, mtime 0) of n bytes into managed memory; gunzip with CRC-32/ISIZE checks. */
int gog_cloud_gzip(const unsigned char *in,size_t n,unsigned char **out,size_t *out_size);
int gog_cloud_gunzip(const unsigned char *in,size_t n,size_t limit,unsigned char **out,size_t *out_size);
const char *gog_cloud_error_name(int error);
/* HTTPS/1.1 request on port 443 (one connection, Connection: close; gzip answers decoded): the transport of gog_playtime
 * (gog_playtime_set_transport). headers: complete "Name: value\r\n" lines (secret: wiped with the request). 0 with *status
 * and *out (managed memory, NUL-terminated) or a negative STEAM_IO_* code. */
int gog_cloud_http(atomic_int *cancel,const char *method,const char *host,const char *path,const char *headers,
                   const unsigned char *body,size_t size,size_t limit,int *status,unsigned char **out,size_t *out_size);
#endif
