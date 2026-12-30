/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_OFFLINE_INSTALL_H
#define PS5PCGL_OFFLINE_INSTALL_H
#include "inno_setup.h"
#define OFFLINE_INSTALL_MAX 32u
#define OFFLINE_MARKER ".ps5pcgl-offline"
#define OFFLINE_SKIPPED_FILE ".ps5pcgl-offline-skipped"
#define OFFLINE_JOB_TAG UINT32_C(0xf0000000)
#define OFFLINE_JOB_ID(id) (((id)&OFFLINE_JOB_TAG)==OFFLINE_JOB_TAG)
#define OFFLINE_MARKER_MAGIC "PCGL-INNO\n"
typedef struct {
    uint32_t id;
    char name[INNO_TEXT_MAX],version[INNO_TEXT_MAX];
    InnoResult status;
    int sized;        /* bytes/files read from the file table (full header pass); 0 = unknown, never shown as zero */
    uint64_t bytes;   /* game files written by the install */
    unsigned files;
    uint64_t packed;  /* size of a single ZIP including headers, zero for Inno */
    unsigned dirs;
} OfflineRow;
typedef struct {
    OfflineRow row;
    uint32_t source;
    uint64_t dev,ino,size;
    int64_t mtime;
    uint64_t target_dev;
    unsigned origin;
    uint32_t directory_crc;
    char relative[STORAGE_PATH_MAX];
} OfflineSource;
typedef struct {unsigned count;OfflineSource sources[OFFLINE_INSTALL_MAX];} OfflineCatalog;
static inline uint64_t offline_zip_space(const OfflineRow *r,uint32_t block){
    return r->bytes+(uint64_t)(block<4096u?4096u:block)*(r->files+r->dirs+4u);
}
void offline_scan(const StorageTargetList *targets,atomic_int *cancel,OfflineCatalog *catalog);
int offline_has_marker(int dir);
/* After a committed move or copy. Only dest is edited and a skip never rolls the job back. */
InnoResult offline_install_moved(const char *old,const char *dest);
InnoResult offline_install_run(const StorageTargetList *targets,const OfflineSource *source,
                               uint32_t target,atomic_int *cancel,InnoProgress progress,void *ctx,InnoInfo *report);
#endif
