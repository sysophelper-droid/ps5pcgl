/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_STEAM_TRANSPORT_H
#define PS5PCGL_STEAM_TRANSPORT_H
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include "steam_wire.h"
enum {STEAM_IO_ERROR=-1,STEAM_IO_CANCELLED=-2,STEAM_IO_CERTIFICATE=-3,STEAM_IO_DNS=-4,STEAM_IO_TIMEOUT=-5,STEAM_IO_PROTOCOL=-6,STEAM_IO_LIMIT=-7,STEAM_IO_NOT_FOUND=-8};
#define STEAM_MESSAGE_LIMIT (8u*1024u*1024u)
typedef struct SteamTLS SteamTLS;
SteamTLS *steam_tls_create(atomic_int *cancelled);
int steam_tls_open(SteamTLS *,const char *host,unsigned port,uint64_t deadline);
int steam_tls_write(SteamTLS *,const void *bytes,size_t size,uint64_t deadline);
int steam_tls_read(SteamTLS *,void *bytes,size_t size,uint64_t deadline);
int steam_tls_exact(SteamTLS *,void *bytes,size_t size,uint64_t deadline);
void steam_tls_destroy(SteamTLS *);
/* Nonblocking TLS application-byte peek; preserves a consumed first byte. */
int steam_tls_pending(SteamTLS *);
int steam_http_get(const char *host,const char *path,size_t limit,atomic_int *cancelled,unsigned char **body,size_t *length,int *status);
/* steam_http_get with an explicit Accept value and optional extra request headers: complete
 * "Name: value\r\n" lines (printable ASCII, <= 1024 bytes, NULL = none). The request buffer is wiped
 * after sending (credentials). Returns any HTTP status in *status; *body (memory_free) on 0. */
int steam_http_get_headers(const char *host,const char *path,const char *accept,const char *extra_headers,size_t limit,atomic_int *cancelled,unsigned char **body,size_t *length,int *status);
/* steam_http_get_headers that also returns Retry-After (delta-seconds, <= 3600; 0 absent or an HTTP date) in *retry_after. */
int steam_http_get_retry(const char *host,const char *path,const char *accept,const char *extra_headers,size_t limit,atomic_int *cancelled,unsigned char **body,size_t *length,int *status,unsigned *retry_after);
#ifdef STEAM_TRANSPORT_TEST
int steam_test_http_get(const char *host,unsigned port,const char *path,size_t limit,atomic_int *cancelled,unsigned char **body,size_t *length,int *status);
int steam_test_http_get_headers(const char *host,unsigned port,const char *path,const char *accept,const char *extra_headers,size_t limit,atomic_int *cancelled,unsigned char **body,size_t *length,int *status);
/* Connect all TLS sessions to ip:port (NULL clears); SNI and hostname verification keep the requested host. */
void steam_test_connect_override(const char *ip,unsigned port);
#endif
int steam_ws_upgrade(SteamTLS *,const char *host,unsigned port,uint64_t deadline);
int steam_ws_send(SteamTLS *,unsigned opcode,const void *bytes,size_t size,uint64_t deadline);
/* Returns a single reassembled binary message; control frames handled internally. */
int steam_ws_receive(SteamTLS *,unsigned char **out,size_t *size,uint64_t deadline);
#endif
