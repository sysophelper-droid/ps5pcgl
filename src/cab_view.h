/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_CAB_VIEW_H
#define PS5PCGL_CAB_VIEW_H
/* MS Cabinets inside installers (docs/PHYSX.md, docs/VC_REDIST.md): libmspack (third_party/libmspack, LGPL-2.1-or-later,
 * src/mspack_*.c) reads plain files and offset views named "<path>|<offset>|<length>"; writes go to plain files (fsync on
 * close). Allocations through memory_budget; libmspack messages are never logged. */
#include <stddef.h>
#include <sys/types.h>

struct mspack_system;
extern struct mspack_system cab_view_system;
#define CAB_VIEW_NAME_MAX 1100u   /* path (< 1024) + "|offset|length" */
/* Offsets/lengths of plausible MS Cabinets in fd ("MSCF", reserved 0, cbCabinet within the file, version 1.3). Returns count. */
unsigned cab_view_find(int fd, off_t size, off_t *offsets, off_t *lengths, unsigned max);
/* "<path>|<offset>|<length>" into out. 0 ok, -1 ENAMETOOLONG. */
int cab_view_name(char *out, size_t capacity, const char *path, off_t offset, off_t length);
#endif
