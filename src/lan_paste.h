/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_LAN_PASTE_H
#define PS5PCGL_LAN_PASTE_H
/* One-time page in the home network (docs/research/GOG_DESIGN.md 1.4, docs/GOG.md): while a sign-in screen shows its QR,
 * the console serves http://<console IPv4>:<port>/g/<token> where the phone pastes the address it reached after the
 * provider's login (GOG: embed.gog.com/on_login_success?...&code=...). Shared by GOG and later platforms.
 * Security (all mandatory): secret path token (128 bits, base32, constant-time compare, wiped on stop), bound to the
 * console's private IPv4 (never 0.0.0.0), peers only from its /24, TTL LAN_PASTE_TTL_S, header/body limits, one connection
 * at a time, at most LAN_PASTE_CONNECTIONS_MAX per page and LAN_PASTE_POSTS_MAX refused posts, fixed pages that never
 * echo the input (built-in Polish or English texts lan.*, HTML-escaped, docs/I18N.md), CSP / no-referrer / no-store /
 * DENY headers. Nothing is logged here: the token, the pasted text and
 * the phone's address never leave the module; callers report lan_paste_stats() counters only. */
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#define LAN_PASTE_PORT 9030u            /* first port; 9031..9039 when busy (9022 diagnostics, 2121 runtime FTP) */
#define LAN_PASTE_PORTS 10u
#define LAN_PASTE_TTL_S 600u
#define LAN_PASTE_HEADER_MAX 4096u      /* request line + headers (more: 431) */
#define LAN_PASTE_BODY_MAX 2048u        /* form body (more: 413) */
#define LAN_PASTE_POSTS_MAX 5u          /* refused posts (bad shape or code refused) before the page locks */
#define LAN_PASTE_CONNECTIONS_MAX 30u   /* connections per page */
#define LAN_PASTE_READ_MS 5000u         /* one request must arrive within this time */
#define LAN_PASTE_TOKEN_CHARS 26u       /* base32 of 128 random bits */
#define LAN_PASTE_URL_MAX 64u           /* "http://255.255.255.255:65535/g/" + token + NUL */
#define LAN_PASTE_LOGIN_URL_MAX 256u    /* https:// login page linked from the page */
enum {LAN_PASTE_RUNNING=1,LAN_PASTE_CHECKING,  /* a pasted text is being checked (check callback in flight) */
      LAN_PASTE_ACCEPTED,LAN_PASTE_EXPIRED,LAN_PASTE_LOCKED /* too many refused posts or connections */,
      LAN_PASTE_FAILED /* socket error */,LAN_PASTE_STOPPED};
/* Verdict of the check callback. */
enum {LAN_PASTE_CHECK_ACCEPTED=0,  /* signed in: "Gotowe", the page closes */
      LAN_PASTE_CHECK_REJECTED=1,  /* the provider refused the code: counted */
      LAN_PASTE_CHECK_INPUT=2,     /* not a login address / code of the provider: counted */
      LAN_PASTE_CHECK_LATER=3};    /* no answer in time (network): "Sprawdź ekran konsoli", not counted */
/* Runs on the page's thread (blocking, at most ~20 s; cancel is raised by lan_paste_stop). text: decoded field "v"
 * (secret, <= LAN_PASTE_BODY_MAX bytes, wiped after the call). */
typedef int (*LanPasteCheck)(void *ctx,const char *text,atomic_int *cancel);
typedef struct {
    unsigned port;                 /* bound port, 0 none */
    unsigned connections;          /* accepted connections (all) */
    unsigned refused;              /* peers outside the console's /24 or not private */
    unsigned bad_token;            /* /g/... with a wrong token */
    unsigned bad_posts;            /* refused posts (bad shape, other host, code refused) */
    unsigned rejected;             /* of them: the provider refused the code */
    unsigned oversized;            /* header/body over the limits, chunked, Expect, slow clients */
    int error;                     /* errno of a socket failure (FAILED), 0 none */
} LanPasteStats;
typedef struct LanPaste LanPaste;
/* Starts the page with its own thread. login_url: https:// page the phone opens first (<= LAN_PASTE_LOGIN_URL_MAX-1,
 * printable ASCII). The page language is the UI's built-in language at this call (i18n_builtin_language: Polish, else
 * English). url receives the page address for the QR (secret: shown, never logged). NULL with errno: EINVAL,
 * EADDRNOTAVAIL (no private IPv4 address), EADDRINUSE (ports 9030..9039 busy), ENOMEM. */
LanPaste *lan_paste_start(const char *login_url,LanPasteCheck check,void *ctx,char *url,size_t capacity);
int lan_paste_state(LanPaste *);                      /* LAN_PASTE_*; STOPPED for NULL */
void lan_paste_stats(LanPaste *,LanPasteStats *out);
/* Closes the socket (port free), joins the thread (a check in flight is cancelled) and wipes the token. NULL ok. */
void lan_paste_stop(LanPaste *);
/* 1 when ip (host order) is a private IPv4 address: RFC 1918 or link-local. */
int lan_paste_private(uint32_t ip);
#ifdef LAN_PASTE_TEST
/* bind_ip: address to listen on instead of np_local_ipv4 (loopback allowed); anchor_ip: the /24 peers must come from
 * (NULL = bind_ip); ttl_ms / read_ms: 0 = defaults; port: first port (0 = LAN_PASTE_PORT). */
void lan_paste_test_config(const char *bind_ip,const char *anchor_ip,unsigned ttl_ms,unsigned read_ms,unsigned port);
/* HTML escaping of the page texts: bytes written to out, 0 when it does not fit. */
size_t lan_paste_test_escape(const char *text,char *out,size_t capacity);
#endif
#endif
