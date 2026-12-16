/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_NET_PLATFORM_H
#define PS5PCGL_NET_PLATFORM_H
#include <stddef.h>
#include <stdint.h>
#include <stdatomic.h>
int np_init(void);
int np_socket(int datagram);
int np_nonblock(int fd);
void np_oob_inline(int fd);
int np_rcvbuf(int fd,int bytes);
void np_close(int fd);
int np_error(void);
int np_retry_error(int error);
int np_connect(int fd,const char *ip,unsigned port);
int np_connected(int fd);
/* Listening TCP socket bound to ip:port (an address of this console, never 0.0.0.0), non-blocking. fd or -1 errno. */
int np_listen_tcp(const char *ip,unsigned port,int backlog);
/* One connection of a listening socket within timeout_ms (non-blocking fd, peer IPv4 in host order), or -1: errno
 * EAGAIN (timeout), ECANCELED (*cancelled raised), other socket errors. */
int np_accept_timeout(int fd,unsigned timeout_ms,uint32_t *peer,atomic_int *cancelled);
/* IPv4 address of the interface of the default route (UDP connect + getsockname, no packet sent). 0 or -1. */
int np_local_ipv4(char ip[16]);
int np_send(int fd,const unsigned char *buf,size_t len);
int np_recv(int fd,unsigned char *buf,size_t len);
int np_send_udp(int fd,const char *ip,unsigned port,const void *buf,size_t len);
int np_random(unsigned char *buf,size_t len);
int np_resolve(const char *host,atomic_int *resolver,atomic_int *cancelled);
void np_abort_resolver(atomic_int *resolver);
uint64_t np_milliseconds(void);
/* Resolve a bounded hostname into an IPv4 presentation address. */
int np_lookup(const char *host,char ip[16],atomic_int *resolver,atomic_int *cancelled);
/* Same, bounded by deadline (np_milliseconds; 0 = none): resolver attempts, the UDP fallback and the pauses
 * between them stop once it passes (a cached or stale answer may still be returned). A failure after the
 * deadline cut the attempts short (less than 100 ms left) sets errno ETIMEDOUT. */
int np_lookup_until(const char *host,char ip[16],atomic_int *resolver,atomic_int *cancelled,uint64_t deadline);
/* DNS cache counters (lookups, cache hits, stale answers used after a failed lookup); flush for tests. */
void np_dns_stats(unsigned *lookups,unsigned *hits,unsigned *stale);
void np_dns_flush(void);
/* Drops the cached address of host (a connect to it failed): the next lookup asks the resolver again. */
void np_dns_forget(const char *host);
/* Answers obtained from the UDP fallback resolver (console only). */
unsigned np_dns_fallbacks(void);
/* DNS wire helpers of the fallback: query length (0 on bad name) and 0 when the reply answers the query with an A record. */
size_t np_dns_build_query(const char *host,uint16_t id,unsigned char *out,size_t cap);
int np_dns_parse_answer(const unsigned char *query,size_t query_size,const unsigned char *reply,size_t reply_size,uint32_t *addr);
#endif
