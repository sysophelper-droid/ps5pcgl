/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(launch): libmspack file views and the MS Cabinet scan inside game installers | Widoki plików libmspack i wyszukiwanie kabinetów MS w instalatorach gier
 * libmspack file system over plain files and offset views, and the cabinet scan (cab_view.h). Taken out of
 * physx_redist.c for vc_redist.c. */
#include "cab_view.h"
#include "memory_budget.h"
#include <mspack.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define PATH 1024
#define SCAN_CHUNK (1u<<20)

/* ---- mspack_system over plain files and offset views ---- */
typedef struct { int fd, writing; off_t base, length, pos; } CabFile;   /* behind libmspack's opaque struct mspack_file */
#define FILE_OF(handle) ((CabFile *)(void *)(handle))
static struct mspack_file *sys_open(struct mspack_system *self, const char *name, int mode)
{
    (void)self;
    CabFile *f = calloc(1, sizeof(*f));
    if (!f) return NULL;
    if (mode == MSPACK_SYS_OPEN_READ) {
        char path[PATH]; const char *bar = strchr(name, '|'); unsigned long long base = 0, length = 0;
        if (!bar || (size_t)(bar - name) >= sizeof(path) || sscanf(bar + 1, "%llu|%llu", &base, &length) != 2) { free(f); return NULL; }
        memcpy(path, name, (size_t)(bar - name)); path[bar - name] = 0;
        f->fd = open(path, O_RDONLY | O_NOFOLLOW); f->base = (off_t)base; f->length = (off_t)length;
    } else if (mode == MSPACK_SYS_OPEN_WRITE) {
        f->fd = open(name, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644); f->writing = 1;
    } else f->fd = -1;
    if (f->fd < 0) { free(f); return NULL; }
    return (struct mspack_file *)(void *)f;
}
static void sys_close(struct mspack_file *handle)
{
    CabFile *f = FILE_OF(handle);
    if (!f) return;
    if (f->writing) (void)fsync(f->fd);
    close(f->fd); free(f);
}
static int sys_read(struct mspack_file *handle, void *buffer, int bytes)
{
    CabFile *f = FILE_OF(handle);
    if (!f || f->writing || bytes < 0) return -1;
    off_t left = f->length - f->pos; size_t want = (size_t)bytes < (size_t)left ? (size_t)bytes : (size_t)(left > 0 ? left : 0);
    size_t done = 0;
    while (done < want) {
        ssize_t n = pread(f->fd, (char *)buffer + done, want - done, f->base + f->pos + (off_t)done);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return -1;
        if (!n) break;
        done += (size_t)n;
    }
    f->pos += (off_t)done; return (int)done;
}
static int sys_write(struct mspack_file *handle, void *buffer, int bytes)
{
    CabFile *f = FILE_OF(handle);
    if (!f || !f->writing || bytes < 0) return -1;
    size_t done = 0;
    while (done < (size_t)bytes) {
        ssize_t n = write(f->fd, (char *)buffer + done, (size_t)bytes - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        done += (size_t)n;
    }
    return bytes;
}
static int sys_seek(struct mspack_file *handle, off_t offset, int mode)
{
    CabFile *f = FILE_OF(handle);
    if (!f || f->writing) return -1;
    off_t to = mode == MSPACK_SYS_SEEK_START ? offset : mode == MSPACK_SYS_SEEK_CUR ? f->pos + offset
             : mode == MSPACK_SYS_SEEK_END ? f->length + offset : -1;
    if (to < 0 || to > f->length) return -1;
    f->pos = to; return 0;
}
static off_t sys_tell(struct mspack_file *handle) { return handle ? FILE_OF(handle)->pos : -1; }
static void sys_message(struct mspack_file *f, const char *format, ...) { (void)f; (void)format; }   /* never logged */
static void *sys_alloc(struct mspack_system *self, size_t bytes) { (void)self; return memory_alloc(bytes ? bytes : 1); }
static void sys_free(void *ptr) { memory_free(ptr); }
static void sys_copy(void *src, void *dest, size_t bytes) { memmove(dest, src, bytes); }
struct mspack_system cab_view_system = { sys_open, sys_close, sys_read, sys_write, sys_seek, sys_tell, sys_message,
                                             sys_alloc, sys_free, sys_copy, NULL };

/* Offsets of plausible MS Cabinets ("MSCF", reserved 0, cbCabinet within the file, version 1.3). */
unsigned cab_view_find(int fd, off_t size, off_t *offsets, off_t *lengths, unsigned max)
{
    unsigned char *buf = memory_alloc(SCAN_CHUNK + 32);
    if (!buf) return 0;
    unsigned count = 0;
    for (off_t at = 0; at < size && count < max; at += SCAN_CHUNK) {
        ssize_t n = pread(fd, buf, SCAN_CHUNK + 32, at);
        if (n <= 0) break;
        for (ssize_t i = 0; i + 36 <= n && i < (ssize_t)SCAN_CHUNK && count < max; ++i) {
            if (memcmp(buf + i, "MSCF\0\0\0\0", 8)) continue;
            uint32_t total = (uint32_t)buf[i+8] | (uint32_t)buf[i+9] << 8 | (uint32_t)buf[i+10] << 16 | (uint32_t)buf[i+11] << 24;
            if (total < 36 || at + i + (off_t)total > size || buf[i+24] != 3 || buf[i+25] != 1) continue;
            offsets[count] = at + i; lengths[count] = total; ++count;
        }
    }
    memory_free(buf);
    return count;
}

int cab_view_name(char *out, size_t capacity, const char *path, off_t offset, off_t length)
{
    int n = snprintf(out, capacity, "%s|%llu|%llu", path, (unsigned long long)offset, (unsigned long long)length);
    if (n < 0 || (size_t)n >= capacity) { errno = ENAMETOOLONG; return -1; }
    return 0;
}
