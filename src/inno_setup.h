/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_INNO_SETUP_H
#define PS5PCGL_INNO_SETUP_H
#include <stdatomic.h>
#include <stdint.h>
#include "storage_targets.h"

#define INNO_TEXT_MAX 192u
#define INNO_SKIPPED_MAX 64u
#define INNO_TABLE_MAX 100000u
#define INNO_PATH_DEPTH_MAX 16u
typedef enum {
    INNO_OK, INNO_FORMAT, INNO_VERSION, INNO_CHECKSUM, INNO_PATH, INNO_LIMIT,
    INNO_ENCRYPTED, INNO_BZIP2, INNO_IO, INNO_MEMORY, INNO_CANCELLED, INNO_SPACE, INNO_EXISTS,
    /* Other results of the shared offline installer. */
    OFFLINE_ZIP_INVALID, OFFLINE_ZIP_SPLIT, OFFLINE_ZIP_METHOD, OFFLINE_ZIP_PATH,
    OFFLINE_ZIP_LIMIT, OFFLINE_ZIP_CRC, OFFLINE_ZIP_NOT_GAME
} InnoResult;
typedef struct {
    char name[INNO_TEXT_MAX], version[INNO_TEXT_MAX];
    uint64_t bytes;
    unsigned files, skipped, skipped_listed, external; /* skipped: also duplicates and external entries */
    char skipped_paths[INNO_SKIPPED_MAX][STORAGE_PATH_MAX];
} InnoInfo;
typedef struct InnoSetup InnoSetup;
typedef void (*InnoProgress)(void *ctx,uint64_t done,uint64_t total);
/* Directory and installer are read-only. Plan owns its source descriptors. */
InnoResult inno_open_at(int directory,const char *name,int inspect_only,atomic_int *cancel,InnoSetup **out);
int inno_source_matches(const InnoSetup *setup,uint64_t device,uint64_t inode,uint64_t bytes);
const InnoInfo *inno_info(const InnoSetup *setup);
InnoResult inno_extract(InnoSetup *setup,int destination,atomic_int *cancel,InnoProgress progress,void *ctx);
void inno_close(InnoSetup *setup);
#endif
