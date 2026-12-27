/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_LAPY_CLIENT_H
#define PS5PCGL_LAPY_CLIENT_H
#include <stddef.h>
#include <stdint.h>

/* Console-local TCP (127.0.0.1) used by the elfldr/Lapy, ShadowMountPlus and
 * psfwd launcher clients. Injected so the protocols are host-tested; the
 * default implementation sits on net_platform (sceNet* natively). */
typedef struct {
    void *context;
    int (*connect)(void *context,unsigned port,unsigned timeout_ms);                  /* fd, or -1 errno */
    int (*send)(void *context,int fd,const void *data,size_t size,unsigned timeout_ms); /* 0 all sent, -1 */
    long (*recv)(void *context,int fd,void *data,size_t size,unsigned timeout_ms);     /* >0, 0 EOF, -1 errno */
    int (*shutdown_send)(void *context,int fd);
    void (*close)(void *context,int fd);
    void (*sleep_ms)(void *context,unsigned ms);
} LocalNetOps;
const LocalNetOps *local_net_default(void);
/* Receive exactly size bytes. 0, or -1 (ECONNRESET on early EOF). */
int local_net_recv_all(const LocalNetOps *net,int fd,void *data,size_t size,unsigned timeout_ms);

#define ELFLDR_PORT 9021u
#define LAPY_HELPER_LIMIT (4u*1024u*1024u)
#define LAPY_TIMEOUT_MS 5000u
#define LAPY_DATA_WAIT_MS 5000u
#define LAPY_DATA_POLL_MS 100u
#define LAPY_DATA_SETTLE_MS 1000u   /* the most the settle takes (1.4.4 and older: always this long) */
#define LAPY_DATA_STABLE_MS 50u     /* 1.4.5 (O5): the settle polls this often ... */
#define LAPY_DATA_STABLE_POLLS 3u   /* ... until the grant was seen usable this many times in a row */
/* Send a payload to elfldr, close our sending side and read until elfldr
 * closes (psfwd launcher start, SPEC §8). 0 or -1 errno. */
int elfldr_send_payload(const LocalNetOps *net,const unsigned char *elf,size_t size,unsigned timeout_ms);

/* Lapy one-shot helper elevation protocol (24-byte little-endian ELV1). */
#define LAPY_MAGIC 0x31564c45u
#define LAPY_VERSION 1u
enum {LAPY_REQUEST=1,LAPY_PREPARE=2,LAPY_PREPARED=3,LAPY_RESPONSE=4};
enum {LAPY_CAP_FILESYSTEM=1};
enum {LAPY_OK=0,LAPY_INVALID_REQUEST=1,LAPY_UNSUPPORTED_VERSION=2,LAPY_UNSUPPORTED_CAPABILITY=3,LAPY_TARGET_MISMATCH=4,
      LAPY_UNAVAILABLE=5,LAPY_PREPARE_FAILED=6,LAPY_APPLY_FAILED=7,LAPY_ROLLBACK_FAILED=8,LAPY_TRANSPORT_ERROR=9,LAPY_PROTOCOL_ERROR=10};
typedef struct {uint32_t magic;uint16_t version,size;uint32_t kind,capability,pid,status;} LapyMessage;
void lapy_encode(const LapyMessage *m,unsigned char out[24]);
void lapy_decode(const unsigned char in[24],LapyMessage *m);
int lapy_status_errno(uint32_t status);
/* After sending the helper on fd: REQUEST -> PREPARE -> prepare() (the
 * caller's seteuid(geteuid()), single-threaded) -> PREPARED -> RESPONSE.
 * 0 granted; -1 errno, *status = Lapy status when one was received. */
int lapy_exchange(const LocalNetOps *net,int fd,int32_t pid,int (*prepare)(void *),void *context,uint32_t *status);
/* Connect to elfldr, stream the helper ELF, run the exchange. */
int lapy_request(const LocalNetOps *net,const unsigned char *elf,size_t size,int32_t pid,int (*prepare)(void *),void *context,uint32_t *status);

typedef struct {
    void *context;
    int (*data_visible)(void *context);   /* stat("/data") is a directory */
    int (*elevated)(void *context);       /* lstat works (EPERM = only shown, not granted); NULL = visible means granted */
    int (*prepare)(void *context);        /* seteuid(geteuid()) */
    int32_t (*pid)(void *context);
    int (*usable)(void *context);         /* 1.4.5: /data opens as a directory (the settle's signal); NULL = visible and elevated */
} LapyHostOps;
const LapyHostOps *lapy_native_host(void);   /* NULL outside the console app */
typedef struct {
    int data_before,elevated_before,helper_completed,helper_errno,data_after,elevated_after;
    unsigned waited_ms,settled_ms;        /* settled_ms: LAPY_DATA_STABLE_POLLS x LAPY_DATA_STABLE_MS when it settled at once, at most LAPY_DATA_SETTLE_MS */
    uint32_t status;                      /* last Lapy status (LAPY_*) or 0xffffffff none */
    unsigned failure_stage;               /* runtime.failed code, 0 on success */
} LapyResult;
/* Whole /data grant like prospero-win pw_data_mount: reuse an existing
 * elevation, else send the helper (helper_path, e.g. <app0>/lapy.elf),
 * wait for /data and settle (1.4.5, O5: a bounded poll - the grant usable
 * LAPY_DATA_STABLE_POLLS times in a row - instead of a fixed second; never
 * longer than LAPY_DATA_SETTLE_MS, the old fixed wait). Must run before any other thread starts.
 * 0 /data usable (data_after), -1 not granted. */
int lapy_grant_data(const LocalNetOps *net,const LapyHostOps *host,const char *helper_path,unsigned max_wait_ms,LapyResult *out);
#endif
