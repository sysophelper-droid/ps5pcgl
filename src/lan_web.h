/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_LAN_WEB_H
#define PS5PCGL_LAN_WEB_H
/* "Dostęp przez sieć" (docs/LAN_ACCESS.md): a small web page in the home network for importing games, served only while
 * the player keeps the switch of Ustawienia on and the app runs (lan_web_stop on switch-off and at exit; never persisted).
 * http://<console IPv4>:<port>/ asks for the 6-digit pairing code shown on the console (new at every start); a right code
 * gives a session cookie (128 random bits, HttpOnly, SameSite=Strict, no Max-Age: it dies with the server) and a CSRF token
 * the page sends in X-PCGL-Token with every change. LAN_WEB_TRIES wrong codes lock the code for LAN_WEB_LOCK_MS.
 * Features: list of local games (callback), free space of each drive (internal, USB, extended storage / M.2), upload of
 * files into a NEW import folder <drive>/ps5pcgl-import/<name>/ (internal: <private root>/ps5pcgl-import; streamed to a
 * .pcgl-part file, size checked against usable space = free - storage_target_reserve - LAN_WEB_SLACK, renamed at the end)
 * and "Dodaj jako grę lokalną": the folder is renamed into the local games root of the same drive (<APP_PATH_LOCAL>/<name>
 * or <drive>/Games/<name>, the same Games folder the scan of local games picks) and the local library rescans; refused while the
 * folder still holds a .pcgl-part file. Leftover .pcgl-part files (a power loss during an upload) are removed below the import
 * roots when the server starts. The app stops the server when a game starts (ui_bridge_net.c).
 * Security (all mandatory): bound to the console's private IPv4 (never 0.0.0.0), peers only from its /24, Host header must
 * be exactly <ip>:<port> (DNS rebinding), one connection at a time (backlog LAN_WEB_BACKLOG) so one upload at a time,
 * header/line/body limits, no chunked bodies, names only from a safe ASCII set (lan_web_name_check), no "..", no absolute
 * paths, links never followed (O_NOFOLLOW, lstat of every component), no listing outside the import roots, fixed pages with
 * HTML/JSON escaping, CSP without inline scripts. Plain HTTP (home network only, said on the page and in the help text).
 * Nothing is logged here: the code, the tokens, file names and peers never leave the module; callers read the counters. */
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#define LAN_WEB_PORT 9040u              /* first port; 9041..9049 when busy (9030.. lan_paste, 9022 diagnostics) */
#define LAN_WEB_PORTS 10u
#define LAN_WEB_BACKLOG 8
#define LAN_WEB_HEADER_MAX 8192u        /* request line + headers (more: 431) */
#define LAN_WEB_LINE_MAX 2048u          /* request line (more: 414) */
#define LAN_WEB_HEADER_LINES 48u        /* header lines (more: 431) */
#define LAN_WEB_BODY_MAX 256u           /* bodies other than uploads (login form) */
#define LAN_WEB_FIRST_MS 2000u          /* the first byte of a request must arrive within this time (an idle connection frees the
                                         * single connection slot fast) */
#define LAN_WEB_READ_MS 10000u          /* headers (and small bodies) must arrive within this time */
#define LAN_WEB_IDLE_MS 30000u          /* an upload without a byte for this long is dropped (the .pcgl-part goes) */
#define LAN_WEB_CODE_DIGITS 6u
#define LAN_WEB_TRIES 5u                /* wrong codes before the lock */
#define LAN_WEB_LOCK_MS 60000u
#define LAN_WEB_SESSIONS 4u             /* paired browsers at once (the oldest goes) */
#define LAN_WEB_TOKEN_HEX 32u           /* 128 random bits */
#define LAN_WEB_NAME_MAX 120u           /* bytes of a folder / file name */
#define LAN_WEB_REL_MAX 512u            /* bytes of a file path inside the import folder */
#define LAN_WEB_DEPTH_MAX 16u           /* folder levels of that path */
#define LAN_WEB_IMPORT_LIST_MAX 64u     /* import folders listed per drive */
#define LAN_WEB_GAMES_MAX 512u          /* local games listed */
#define LAN_WEB_CREATED_MAX 32u         /* import folders created per server run (uploads go only there) */
#define LAN_WEB_BUFFER (256u*1024u)     /* upload buffer (memory_alloc) */
#define LAN_WEB_WALK_MAX 200000u        /* entries visited by one walk of an import tree (.pcgl-part cleanup / check) */
#define LAN_WEB_SLACK (64ull*1024u*1024u) /* kept free on top of the reserve (folder entries, the file system's own data) */
#define LAN_WEB_URL_MAX 40u             /* "http://255.255.255.255:65535/" + NUL */
#define LAN_WEB_IMPORT_DIR "ps5pcgl-import"
#define LAN_WEB_PART ".pcgl-part"
enum {LAN_WEB_RUNNING=1,LAN_WEB_FAILED /* socket error */,LAN_WEB_STOPPED};
/* A local game for the page (name shown as text only). root: 0 internal, 1 a drive. */
typedef struct {char name[256];uint8_t root;} LanWebGame;   /* name: UTF-8, cut at a character boundary */
typedef struct {
    /* <private root>: the internal import root is <internal_parent>/ps5pcgl-import (NULL/"": no internal drive) */
    const char *internal_parent;
    /* APP_PATH_LOCAL: where "Dodaj jako grę lokalną" puts an internal folder (NULL/"": internal folders cannot be added) */
    const char *local_dir;
    /* the page language when the browser asks for neither Polish nor English: I18N_LANG_PL / I18N_LANG_EN */
    int language;
    /* local games for the list (any thread; non-blocking), count; NULL: empty list */
    unsigned (*games)(void *ctx,LanWebGame *out,unsigned capacity);
    /* after a folder was added: ask the local library to rescan (non-blocking), 0 or -1 */
    int (*rescan)(void *ctx);
    void *ctx;
} LanWebConfig;
typedef struct {
    unsigned port;                 /* bound port, 0 none */
    unsigned connections,refused;  /* accepted; peers outside the /24 or not private (closed without an answer) */
    unsigned bad_requests;         /* malformed / over the limits / wrong Host */
    unsigned bad_codes,lockouts;   /* wrong pairing codes (all), locks */
    unsigned pairings;             /* right codes */
    unsigned unauthorized;         /* API calls without a valid session or CSRF token */
    unsigned folders,files,adds;   /* import folders created, files stored, folders added as local games */
    unsigned failed_uploads;       /* uploads refused or broken (names, space, short body, IO) */
    unsigned parts_removed;        /* leftover .pcgl-part files removed at the start */
    uint64_t bytes;                /* bytes of stored files */
    int uploading;                 /* 1 while a file is being received */
    int locked;                    /* 1 while the code is locked */
    int error;                     /* errno of a socket failure (FAILED), 0 none */
} LanWebStats;
typedef struct LanWeb LanWeb;
/* Starts the server with its own thread. url receives "http://<ip>:<port>/" (>= LAN_WEB_URL_MAX), code the pairing code
 * (>= LAN_WEB_CODE_DIGITS+1; shown on the console, never logged). config strings are copied. NULL with errno: EINVAL,
 * EADDRNOTAVAIL (no private IPv4 address), EADDRINUSE (ports busy), ENOMEM. */
LanWeb *lan_web_start(const LanWebConfig *config,char *url,size_t url_capacity,char *code,size_t code_capacity);
int lan_web_state(LanWeb *);                       /* LAN_WEB_*; STOPPED for NULL */
void lan_web_stats(LanWeb *,LanWebStats *out);
/* Closes the socket (port free, an upload in flight is dropped with its .pcgl-part), joins the thread, wipes the code and
 * the sessions. NULL ok. */
void lan_web_stop(LanWeb *);
/* A folder or file name accepted from the network: 1..LAN_WEB_NAME_MAX bytes of [A-Za-z0-9 _.,'()+&!#@=~[]{}-], not
 * starting with '.' or ' ', not ending with '.' or ' ', no reserved Windows name (storage_name_component_check), not ending
 * with LAN_WEB_PART. 1 accepted, 0 refused. */
int lan_web_name_check(const char *name,size_t length);
/* A relative file path: components separated by single '/', each lan_web_name_check, at most LAN_WEB_DEPTH_MAX-1
 * folders, < LAN_WEB_REL_MAX bytes. 1 accepted, 0 refused. */
int lan_web_path_check(const char *path);
#ifdef LAN_WEB_TEST
/* bind_ip: address to listen on (loopback allowed); anchor_ip: the /24 of peers (NULL = bind_ip); read/idle/lock in ms
 * (0 = defaults); port: first port (0 = LAN_WEB_PORT); slack: bytes kept free on top of the reserve (~0 = default). */
void lan_web_test_config(const char *bind_ip,const char *anchor_ip,unsigned read_ms,unsigned idle_ms,unsigned lock_ms,unsigned port,uint64_t slack);
/* Escaping helpers: bytes written, 0 when it does not fit. */
size_t lan_web_test_json(const char *text,char *out,size_t capacity);
#endif
#endif
