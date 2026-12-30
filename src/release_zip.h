/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_RELEASE_ZIP_H
#define PS5PCGL_RELEASE_ZIP_H
#include "release_fetch.h"

/* Shared by release_fetch_unzip and the local installer. The descriptor stays with
 * the caller. Names point into the budgeted directory, never into file data. */
#define RELEASE_ZIP_NAME_MAX 512u
typedef struct {
    uint64_t offset,limit,csize,usize;
    uint32_t crc;
    uint16_t name_len,method,flags;
    uint16_t mode;
    uint8_t dir;
    char *name;
} ZipEntry;
typedef struct {
    ZipEntry *list;
    unsigned char *cd;
    uint64_t total;
    unsigned count;
    uint32_t directory_crc;
    int fd,game;
} ReleaseZip;
enum {ZIP_ENCRYPTED=-100,ZIP_SPLIT=-101,ZIP_METHOD=-102};
/* Central directory only. A rejected directory can still have names for recognition.
 * Always free it. Only a successful plan may be passed to extraction. */
int release_zip_read(ReleaseZip *zip,int fd,uint64_t max_total,unsigned max_entries,int game,atomic_int *cancel);
void release_zip_free(ReleaseZip *zip);
/* Open a new file under staging, or create a directory and leave *out at -1. */
typedef int (*ZipOutput)(void *ctx,const ZipEntry *entry,int *out);
int release_zip_extract(const ReleaseZip *zip,ZipOutput output,void *destination,
                        atomic_int *cancel,ReleaseFetchProgress progress,void *ctx,unsigned *files);
#endif
