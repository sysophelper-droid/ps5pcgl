/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(launch): Legacy PhysX System Software DLLs from a game's installer | Biblioteki PhysX System Software z instalatora gry
 * Legacy PhysX System Software DLLs from the installer a game ships (docs/PHYSX.md). The MS Cabinet decoding is libmspack
 * (third_party/libmspack, LGPL-2.1-or-later, src/mspack_*.c); this file only finds the cabinets inside the installer
 * and gives libmspack a file view at their offset (cab_view.c). */
#include "physx_redist.h"
#include "cab_view.h"
#include "memory_budget.h"
#include <mspack.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define PATH 1024
#define SCAN_CHUNK (1u<<20)

/* ---- helpers ---- */
static int join(char *out, size_t cap, const char *a, const char *b)
{
    int n = snprintf(out, cap, "%s/%s", a, b);
    if (n < 0 || (size_t)n >= cap) { errno = ENAMETOOLONG; return -1; }
    return 0;
}
static int ends_with(const char *s, const char *tail)
{
    size_t n = strlen(s), m = strlen(tail);
    return n >= m && !strcasecmp(s + n - m, tail);
}
static int contains_ci(const char *s, const char *part)
{
    size_t m = strlen(part);
    for (; *s; ++s) if (!strncasecmp(s, part, m)) return 1;
    return 0;
}
/* A cabinet file name for `want`: equal, or "<want>.<suffix>" (MSI file keys such as physxcudart_20.dll.8411CAB1_...). */
static int name_matches(const char *name, const char *want)
{
    const char *base = strrchr(name, '\\');
    base = base ? base + 1 : name;
    size_t m = strlen(want);
    return !strncasecmp(base, want, m) && (base[m] == 0 || base[m] == '.');
}
/* Case-insensitive file name lookup in a folder: 1 found (out = full path), 0 not there, -1 error. */
static int find_in_dir(const char *dir, const char *want, char *out, size_t cap)
{
    DIR *d = opendir(dir);
    if (!d) return -1;
    struct dirent *e; int found = 0;
    while (!found && (e = readdir(d))) if (!strcasecmp(e->d_name, want)) found = !join(out, cap, dir, e->d_name);
    closedir(d);
    return found;
}

int physx_redist_file_mentions(const char *path, const char *needle, size_t limit)
{
    size_t m = strlen(needle);
    if (!path || !m || m > 64) { errno = EINVAL; return -1; }
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return -1;
    unsigned char *buf = memory_alloc(SCAN_CHUNK + 64);
    if (!buf) { close(fd); errno = ENOMEM; return -1; }
    size_t keep = 0, seen = 0; int hit = 0, rc = 0;
    while (!hit && seen < limit) {
        ssize_t n = read(fd, buf + keep, SCAN_CHUNK);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) { rc = -1; break; }
        if (!n) break;
        size_t have = keep + (size_t)n; seen += (size_t)n;
        for (size_t i = 0; i + m <= have && !hit; ++i) hit = !strncasecmp((const char *)buf + i, needle, m);
        keep = have < m - 1 ? have : m - 1;
        memmove(buf, buf + have - keep, keep);
    }
    int saved = errno; memory_free(buf); close(fd); errno = saved;
    return rc < 0 ? -1 : hit;
}

int physx_redist_extract(const char *installer, const char *const *names, unsigned count, const char *out_dir,
                         unsigned *found, unsigned *cabinets)
{
    if (found) *found = 0;
    if (cabinets) *cabinets = 0;
    if (!installer || !names || !count || count > 8 || !out_dir) { errno = EINVAL; return -1; }
    int fd = open(installer, O_RDONLY | O_NOFOLLOW);
    struct stat st;
    if (fd < 0) return -1;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode)) { close(fd); errno = EINVAL; return -1; }
    off_t offsets[PHYSX_CABINETS_MAX], lengths[PHYSX_CABINETS_MAX];
    unsigned cabs = cab_view_find(fd, st.st_size, offsets, lengths, PHYSX_CABINETS_MAX);
    close(fd);
    if (cabinets) *cabinets = cabs;
    struct mscab_decompressor *cabd = mspack_create_cab_decompressor(&cab_view_system);
    if (!cabd) { errno = ENOMEM; return -1; }
    unsigned mask = 0; int written = 0, error = 0;
    for (unsigned c = 0; c < cabs && mask != (1u << count) - 1u; ++c) {
        char view[CAB_VIEW_NAME_MAX];
        if (cab_view_name(view, sizeof(view), installer, offsets[c], lengths[c])) { error = ENAMETOOLONG; break; }
        struct mscabd_cabinet *cab = cabd->open(cabd, view);
        if (!cab) continue;                                   /* not a real cabinet (a lookalike in data) */
        for (struct mscabd_file *file = cab->files; file; file = file->next) {
            for (unsigned i = 0; i < count; ++i) {
                if (mask & 1u << i || !name_matches(file->filename, names[i])) continue;
                char final[PATH], tmp[PATH], dot[PATH];
                if (join(final, sizeof(final), out_dir, names[i]) || snprintf(dot, sizeof(dot), ".%s.ps5pcgl-tmp", names[i]) >= (int)sizeof(dot) ||
                    join(tmp, sizeof(tmp), out_dir, dot)) { error = ENAMETOOLONG; continue; }
                struct stat have;
                if (!lstat(final, &have)) { mask |= 1u << i; continue; }   /* already there: kept as it is */
                if (cabd->extract(cabd, file, tmp) != MSPACK_ERR_OK) { unlink(tmp); error = EIO; continue; }
                if (rename(tmp, final)) { error = errno; unlink(tmp); continue; }
                mask |= 1u << i; ++written;
            }
        }
        cabd->close(cabd, cab);
    }
    mspack_destroy_cab_decompressor(cabd);
    if (found) *found = mask;
    if (!mask && error) { errno = error; return -1; }
    return written;
}

static int find_installers(const char *root, char (*out)[PATH], unsigned max, unsigned *count);
/* The file version of a PE's VS_FIXEDFILEINFO (signature FEEF04BD), and whether it is 32-bit: 0, -1 when unreadable. */
static int dll_version(const char *path, unsigned v[4], int *x86)
{
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return -1;
    struct stat st; unsigned char *b = NULL; int rc = -1;
    if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size > 0x200 && st.st_size <= (off_t)PHYSX_CORE_MAX &&
        (b = memory_alloc((size_t)st.st_size))) {
        size_t done = 0;
        while (done < (size_t)st.st_size) { ssize_t n = read(fd, b + done, (size_t)st.st_size - done); if (n < 0 && errno == EINTR) continue; if (n <= 0) break; done += (size_t)n; }
        if (done == (size_t)st.st_size) {
            uint32_t pe = (uint32_t)b[0x3c] | (uint32_t)b[0x3d] << 8 | (uint32_t)b[0x3e] << 16 | (uint32_t)b[0x3f] << 24;
            if (pe + 6 < done && !memcmp(b + pe, "PE\0\0", 4)) *x86 = (b[pe + 4] | b[pe + 5] << 8) == 0x14c;
            for (size_t i = 0; pe + 6 < done && i + 52 <= done; i += 4) {
                if (b[i] != 0xbd || b[i + 1] != 0x04 || b[i + 2] != 0xef || b[i + 3] != 0xfe) continue;
                uint32_t ms = b[i + 8] | b[i + 9] << 8 | (uint32_t)b[i + 10] << 16 | (uint32_t)b[i + 11] << 24;
                uint32_t ls = b[i + 12] | b[i + 13] << 8 | (uint32_t)b[i + 14] << 16 | (uint32_t)b[i + 15] << 24;
                v[0] = ms >> 16; v[1] = ms & 0xffff; v[2] = ls >> 16; v[3] = ls & 0xffff; rc = 0; break;
            }
        }
    }
    int saved = errno; memory_free(b); close(fd); errno = saved;
    return rc;
}
static int has_engine(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) return 0;
    struct dirent *e; int found = 0;
    while (!found && (e = readdir(d))) {
        char sub[PATH], core[PATH];
        found = e->d_name[0] == 'v' && !join(sub, sizeof(sub), dir, e->d_name) && find_in_dir(sub, "PhysXCore.dll", core, sizeof(core)) == 1;
    }
    closedir(d);
    return found;
}
/* Every 32-bit PhysXCore/NxCooking/PhysXCooking of the installer's cabinets into engines/v<a.b.c>/, the loader into
 * program_dir unless there. Returns the DLLs written, -1 errno. */
static int system_extract(const char *installer, const char *program_dir, const char *engines, unsigned *loader, unsigned *cabinets)
{
    int fd = open(installer, O_RDONLY | O_NOFOLLOW);
    struct stat st;
    if (fd < 0) return -1;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode)) { close(fd); errno = EINVAL; return -1; }
    off_t *offsets = memory_alloc(2u * PHYSX_ENGINE_CABINETS_MAX * sizeof(off_t));
    if (!offsets) { close(fd); errno = ENOMEM; return -1; }
    off_t *lengths = offsets + PHYSX_ENGINE_CABINETS_MAX;
    unsigned cabs = cab_view_find(fd, st.st_size, offsets, lengths, PHYSX_ENGINE_CABINETS_MAX);
    close(fd);
    *cabinets += cabs;
    struct mscab_decompressor *cabd = mspack_create_cab_decompressor(&cab_view_system);
    if (!cabd) { memory_free(offsets); errno = ENOMEM; return -1; }
    static const char *const engine[] = {"PhysXCore.dll", "NxCooking.dll", "PhysXCooking.dll"};
    int written = 0, error = 0;
    char staging[PATH];
    if (join(staging, sizeof(staging), engines, ".ps5pcgl-staging.dll")) error = ENAMETOOLONG;
    for (unsigned c = 0; c < cabs && !error; ++c) {
        char view[CAB_VIEW_NAME_MAX];
        if (cab_view_name(view, sizeof(view), installer, offsets[c], lengths[c])) { error = ENAMETOOLONG; break; }
        struct mscabd_cabinet *cab = cabd->open(cabd, view);
        if (!cab) continue;
        for (struct mscabd_file *file = cab->files; file; file = file->next) {
            if (!*loader && name_matches(file->filename, "PhysXLoader.dll")) {
                char final[PATH], tmp[PATH];
                if (join(final, sizeof(final), program_dir, "PhysXLoader.dll") || join(tmp, sizeof(tmp), program_dir, ".PhysXLoader.dll.ps5pcgl-tmp")) continue;
                if (cabd->extract(cabd, file, tmp) == MSPACK_ERR_OK && !rename(tmp, final)) { *loader = 1; ++written; } else unlink(tmp);
                continue;
            }
            unsigned k = 0;
            while (k < 3 && !name_matches(file->filename, engine[k])) ++k;
            if (k == 3) continue;
            if (cabd->extract(cabd, file, staging) != MSPACK_ERR_OK) { unlink(staging); continue; }
            unsigned v[4] = {0}; int x86 = 0; char dir[PATH], final[PATH], name[32];
            if (dll_version(staging, v, &x86) || !x86 || v[0] != 2 || v[1] > 99 || v[2] > 99 ||
                snprintf(name, sizeof(name), "v%u.%u.%u", v[0], v[1], v[2]) >= (int)sizeof(name) ||
                join(dir, sizeof(dir), engines, name) || join(final, sizeof(final), dir, engine[k])) { unlink(staging); continue; }
            if (mkdir(dir, 0755) && errno != EEXIST) { error = errno; unlink(staging); break; }
            struct stat have;
            if (!lstat(final, &have)) { unlink(staging); continue; }      /* the same version from another cabinet */
            if (rename(staging, final)) { error = errno; unlink(staging); break; }
            ++written;
        }
        cabd->close(cabd, cab);
    }
    mspack_destroy_cab_decompressor(cabd);
    memory_free(offsets);
    if (error && !written) { errno = error; return -1; }
    return written;
}
int physx_redist_system(const char *game_root, const char *program_dir, const char *program, const char *engines_dir, PhysxReport *report)
{
    PhysxReport r; memset(&r, 0, sizeof(r));
    char have[PATH];
    if (!game_root || !program_dir || !program || !engines_dir) { errno = EINVAL; r.result = PHYSX_FAILED; r.error = EINVAL; goto done; }
    int loader = find_in_dir(program_dir, "PhysXLoader.dll", have, sizeof(have)) == 1;
    if (!loader) {
        int m = physx_redist_file_mentions(program, "PhysXLoader.dll", PHYSX_CORE_MAX);
        if (m <= 0) { r.result = m < 0 ? PHYSX_FAILED : PHYSX_NOT_NEEDED; r.error = m < 0 ? errno : 0; goto done; }
    }
    if (has_engine(engines_dir)) { r.result = PHYSX_PRESENT; goto done; }
    char installers[8][PATH]; unsigned n = 0;
    if (find_installers(game_root, installers, 8, &n)) { r.result = PHYSX_FAILED; r.error = errno; goto done; }
    r.installers = n; r.result = n ? PHYSX_NOT_IN_INSTALLER : PHYSX_NO_INSTALLER;
    if (!n) goto done;
    if (mkdir(engines_dir, 0755) && errno != EEXIST) { r.result = PHYSX_FAILED; r.error = errno; goto done; }
    unsigned got_loader = (unsigned)loader;
    for (unsigned i = 0; i < n; ++i) {
        int w = system_extract(installers[i], program_dir, engines_dir, &got_loader, &r.cabinets);
        if (w < 0) { r.error = errno; r.result = PHYSX_FAILED; continue; }
        r.files += (unsigned)w;
        if (has_engine(engines_dir) && got_loader) { r.result = PHYSX_EXTRACTED; r.error = 0; break; }
    }
done:
    if (report) *report = r;
    return r.result;
}
int physx_redist_registry_fragment(const char *dir, char *out, size_t cap, size_t *size)
{
    if (!dir || !out || !size || cap < 256) { errno = EINVAL; return -1; }
    char esc[PATH * 2]; size_t k = 0;
    for (const char *c = dir; *c; ++c) {
        if ((unsigned char)*c < 0x20 || *c == '"' || k + 3 >= sizeof(esc)) { errno = EINVAL; return -1; }
        if (*c == '\\') esc[k++] = '\\';
        esc[k++] = *c;
    }
    esc[k] = 0;
    int n = snprintf(out, cap, "\n[Software\\\\Ageia Technologies] 1700000000\n\"PhysXCore Path\"=\"%s\"\n"
                               "\n[Software\\\\Wow6432Node\\\\Ageia Technologies] 1700000000\n\"PhysXCore Path\"=\"%s\"\n", esc, esc);
    if (n < 0 || (size_t)n >= cap) { errno = E2BIG; return -1; }
    *size = (size_t)n; return 0;
}

/* Breadth-first search below the game root for "*physx*.exe|msi" (the redistributable's installer). */
static int find_installers(const char *root, char (*out)[PATH], unsigned max, unsigned *count)
{
    char (*queue)[PATH] = memory_alloc(64u * PATH);
    unsigned char depth[64]; unsigned head = 0, tail = 0, seen = 0; *count = 0;
    if (!queue) { errno = ENOMEM; return -1; }
    snprintf(queue[tail], PATH, "%s", root); depth[tail++] = 0;
    while (head < tail && *count < max && seen < PHYSX_SEARCH_ENTRIES) {
        char dir[PATH]; unsigned level = depth[head]; snprintf(dir, sizeof(dir), "%s", queue[head++]);
        DIR *d = opendir(dir);
        if (!d) continue;
        struct dirent *e;
        while ((e = readdir(d)) && seen < PHYSX_SEARCH_ENTRIES) {
            ++seen;
            if (e->d_name[0] == '.') continue;                /* ., .., .ps5steam and hidden folders */
            char path[PATH]; struct stat st;
            if (join(path, sizeof(path), dir, e->d_name) || lstat(path, &st)) continue;
            if (S_ISDIR(st.st_mode)) {
                if (level + 1 <= PHYSX_SEARCH_DEPTH && tail < 64) { snprintf(queue[tail], PATH, "%s", path); depth[tail++] = (unsigned char)(level + 1); }
            } else if (S_ISREG(st.st_mode) && contains_ci(e->d_name, "physx") && (ends_with(e->d_name, ".exe") || ends_with(e->d_name, ".msi")) &&
                       st.st_size >= 65536 && (unsigned long long)st.st_size <= PHYSX_INSTALLER_MAX && *count < max) {
                snprintf(out[(*count)++], PATH, "%s", path);
            }
        }
        closedir(d);
    }
    memory_free(queue);
    return 0;
}

int physx_redist_prepare(const char *game_root, const char *program_dir, PhysxReport *report)
{
    PhysxReport r; memset(&r, 0, sizeof(r));
    char core[PATH], have[PATH];
    if (!game_root || !program_dir) { errno = EINVAL; r.result = PHYSX_FAILED; r.error = EINVAL; goto done; }
    if (find_in_dir(program_dir, "PhysXCore.dll", core, sizeof(core)) != 1) { r.result = PHYSX_NOT_NEEDED; goto done; }
    if (find_in_dir(program_dir, "physxcudart_20.dll", have, sizeof(have)) == 1) { r.result = PHYSX_PRESENT; goto done; }
    int mentions = physx_redist_file_mentions(core, "physxcudart_20.dll", PHYSX_CORE_MAX);
    if (mentions <= 0) { r.result = mentions < 0 ? PHYSX_FAILED : PHYSX_NOT_NEEDED; r.error = mentions < 0 ? errno : 0; goto done; }
    char installers[8][PATH]; unsigned n = 0;
    if (find_installers(game_root, installers, 8, &n)) { r.result = PHYSX_FAILED; r.error = errno; goto done; }
    r.installers = n; r.result = n ? PHYSX_NOT_IN_INSTALLER : PHYSX_NO_INSTALLER;
    static const char *const names[] = {"physxcudart_20.dll", "PhysXDevice.dll"};
    for (unsigned i = 0; i < n; ++i) {
        unsigned found = 0, cabs = 0;
        int w = physx_redist_extract(installers[i], names, 2, program_dir, &found, &cabs);
        r.cabinets += cabs;
        if (w < 0) { r.error = errno; r.result = PHYSX_FAILED; continue; }
        if (found & 1u) { r.files = (unsigned)w; r.result = PHYSX_EXTRACTED; r.error = 0; break; }
    }
done:
    if (report) *report = r;
    return r.result;
}
