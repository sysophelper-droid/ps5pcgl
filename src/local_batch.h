/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_LOCAL_BATCH_H
#define PS5PCGL_LOCAL_BATCH_H
#include "pe_image.h"
#include <string.h>
#include <strings.h>

typedef struct {
    char executable[PE_PATH_MAX], working_dir[PE_PATH_MAX], arguments[512];
} LocalBatch;
/* 0 resolved, 1 not a batch file, -1 unsupported, -2 unsafe/missing path. */
int local_batch_resolve(const char *game,const char *script,const char *cwd,LocalBatch *out);
static inline int local_batch_name(const char *path){
    const char *suffix=path?strrchr(path,'.'):NULL;
    return suffix&&(!strcasecmp(suffix,".bat")||!strcasecmp(suffix,".cmd"));
}
/* Open a validated relative path without following links at any component. Empty path is the root directory. */
int local_game_open(const char *game,const char *relative,int directory);
#endif
