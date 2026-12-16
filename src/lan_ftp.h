/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_LAN_FTP_H
#define PS5PCGL_LAN_FTP_H
#include "lan_fs.h"

#define LAN_FTP_PORTS 10u
#define LAN_FTP_DATA_PORTS 10u
enum {LAN_FTP_PAIR_DENIED,LAN_FTP_PAIR_OK,LAN_FTP_PAIR_LOCKED};
enum {LAN_FTP_SESSIONS=3};
typedef struct LanFtp LanFtp;
typedef struct LanWeb LanWeb;
typedef struct {
    const char *ip,*internal_parent,*local_dir;
    uint32_t anchor;               /* same host-order /24 anchor as HTTP */
    unsigned first_port;          /* first of ten control ports, followed by ten passive ports */
    uint64_t slack;
    const atomic_int *ready;      /* HTTP worker has finished startup cleanup */
    atomic_int *writers;          /* in-flight FTP writes, under the LAN writer lock */
    LanWeb *web;
} LanFtpConfig;
typedef struct {unsigned port;int uploading,error,finished;} LanFtpStats;
LanFtp *lan_ftp_start(const LanFtpConfig *);
void lan_ftp_stats(LanFtp *,LanFtpStats *);
void lan_ftp_request_stop(LanFtp *);
void lan_ftp_stop(LanFtp *);
/* Shared web import state. The LAN writer lock guards all filesystem/manifest callbacks. */
int lan_web_ftp_pair(LanWeb *,const char *,int);
int lan_web_ftp_mkdir(LanWeb *,const StorageTarget *,int,const char *,const char *rel);
int lan_web_ftp_temp(LanWeb *,int,const char *);
int lan_web_ftp_reserve(LanWeb *,const StorageTarget *,int,const char *,void **);
void lan_web_ftp_stored(LanWeb *,void *,const char *,const struct stat *);
int lan_web_ftp_edit(LanWeb *,const StorageTarget *,const char *from,const char *to,int done,
                     const struct stat *before,const struct stat *after);
#ifdef LAN_WEB_TEST
void lan_ftp_test_timeouts(unsigned rate_ms,unsigned idle_ms,unsigned data_ms);
#endif
#endif
