/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(launch): Visual C++ runtime DLLs extracted from a game's installers | Biblioteki Visual C++ wyodrębniane z instalatorów gry
 * Visual C++ runtime DLLs from the installers a game has (docs/VC_REDIST.md). Containers are opened recursively through
 * files in a private work folder: MS Cabinet (libmspack through cab_view.c) -> its files; OLE compound file (MSI, merge
 * module .msm) -> its regular streams that start like a container or a PE; PE .exe -> the cabinets embedded in it (IExpress,
 * WiX Burn attached container); PE .dll -> a candidate, recognised by its export name and machine. The VC++ 2005 redist is
 * exe -> cab -> vcredist.msi -> Microsoft_VC80_MFC_x86.msm -> MergeModule.CABinet -> mfc80.dll. */
#include "vc_redist.h"
#include "redist_pool.h"
#include "cab_view.h"
#include "memory_budget.h"
#include "pe_image.h"
#include <mspack.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define PATH 1024
#define NAME 64
#define CABINETS 16u
#define STAMP "vcredist.stamp"

typedef struct {
    const char *const *names; unsigned count; int arch; const char *out_dir, *work_dir;
    uint32_t found; unsigned written, containers, items, seq; uint64_t unpacked; int error;
} Ctx;

static int join(char *out, size_t cap, const char *a, const char *b)
{
    int n = snprintf(out, cap, "%s/%s", a, b);
    if (n < 0 || (size_t)n >= cap) { errno = ENAMETOOLONG; return -1; }
    return 0;
}
static uint32_t le32(const unsigned char *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static int full(const Ctx *c) { return c->count && c->found == (c->count >= 32 ? 0xffffffffu : (1u << c->count) - 1u); }
static int read_at(int fd, void *buf, size_t n, off_t at)
{
    size_t done = 0;
    while (done < n) {
        ssize_t r = pread(fd, (char *)buf + done, n - done, at + (off_t)done);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) { if (!r) errno = EIO; return -1; }
        done += (size_t)r;
    }
    return 0;
}
static int write_all(int fd, const void *buf, size_t n)
{
    size_t done = 0;
    while (done < n) {
        ssize_t w = write(fd, (const char *)buf + done, n - done);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return -1;
        done += (size_t)w;
    }
    return 0;
}
/* Case-insensitive name lookup in a folder: 1 there, 0 not, -1 error. */
static int in_dir(const char *dir, const char *want)
{
    DIR *d = opendir(dir);
    if (!d) return -1;
    struct dirent *e; int found = 0;
    while (!found && (e = readdir(d))) found = !strcasecmp(e->d_name, want);
    closedir(d);
    return found;
}
static int temp_path(Ctx *c, char *out, size_t cap)
{
    char name[32]; snprintf(name, sizeof(name), "x%u.tmp", c->seq++);
    return join(out, cap, c->work_dir, name);
}

/* src -> out_dir/name through a temporary name, fsync, rename; an existing file is kept. 1 written, 0 kept, -1 error. */
static int place(const char *src, const char *out_dir, const char *name)
{
    char final[PATH], tmp[PATH], dot[NAME + 16];
    snprintf(dot, sizeof(dot), ".%s.ps5pcgl-tmp", name);
    if (join(final, sizeof(final), out_dir, name) || join(tmp, sizeof(tmp), out_dir, dot)) return -1;
    struct stat st;
    if (!lstat(final, &st)) return 0;
    int in = open(src, O_RDONLY | O_NOFOLLOW), out = in < 0 ? -1 : open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    unsigned char *buf = out < 0 ? NULL : memory_alloc(1u << 20);
    int rc = buf ? 0 : -1;
    while (!rc) {
        ssize_t n = read(in, buf, 1u << 20);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) rc = -1;
        else if (!n) break;
        else if (write_all(out, buf, (size_t)n)) rc = -1;
    }
    if (!rc && fsync(out)) rc = -1;
    int saved = errno;
    memory_free(buf);
    if (out >= 0) close(out);
    if (in >= 0) close(in);
    if (!rc && rename(tmp, final)) { saved = errno; rc = -1; }
    if (rc) { unlink(tmp); errno = saved; return -1; }
    return 1;
}

static void process_file(Ctx *c, const char *path, unsigned depth);

static void process_cab(Ctx *c, const char *path, off_t offset, off_t length, unsigned depth)
{
    /* One decompressor per cabinet: libmspack keeps the folder being decoded in its decompressor, and a cabinet opened
     * inside another (nested containers) must not continue from that state. */
    char view[CAB_VIEW_NAME_MAX];
    if (cab_view_name(view, sizeof(view), path, offset, length)) return;
    struct mscab_decompressor *cabd = mspack_create_cab_decompressor(&cab_view_system);
    if (!cabd) { c->error = ENOMEM; return; }
    struct mscabd_cabinet *cab = cabd->open(cabd, view);
    if (!cab) { mspack_destroy_cab_decompressor(cabd); return; }   /* a lookalike in data */
    ++c->containers;
    for (struct mscabd_file *f = cab->files; f && !full(c) && c->items < VC_REDIST_ITEMS_MAX; f = f->next) {
        /* Small files (the VC++ 2015-2022 bundle carries ~17,000 XML manifests in nested cabinets) are neither a DLL worth
         * having nor a container: never unpacked, never counted. */
        if (f->length < VC_REDIST_ITEM_MIN) continue;
        ++c->items;
        if ((uint64_t)f->length > VC_REDIST_ITEM_MAX || c->unpacked + f->length > VC_REDIST_UNPACKED_MAX) continue;
        char tmp[PATH];
        if (temp_path(c, tmp, sizeof(tmp))) { c->error = errno; break; }
        if (cabd->extract(cabd, f, tmp) != MSPACK_ERR_OK) { unlink(tmp); continue; }
        c->unpacked += f->length;
        process_file(c, tmp, depth + 1);
        unlink(tmp);
    }
    cabd->close(cabd, cab); mspack_destroy_cab_decompressor(cabd);
}

/* OLE compound file: the regular-sector streams (>= the mini stream cutoff) whose first bytes are a container or a PE are
 * copied out and opened. Mini streams (< 4 KiB) never hold a cabinet or a DLL worth having. */
static void process_cfb(Ctx *c, int fd, off_t size, unsigned depth)
{
    unsigned char h[512];
    if (size < 1024 || read_at(fd, h, sizeof(h), 0)) return;
    unsigned shift = (unsigned)h[30] | (unsigned)h[31] << 8;
    if (shift != 9 && shift != 12) return;
    uint32_t ss = 1u << shift, per = ss / 4u, nfat = le32(h + 44), dir_first = le32(h + 48), cutoff = le32(h + 56);
    uint32_t difat_next = le32(h + 68), ndifat = le32(h + 72);
    uint64_t sectors = (uint64_t)size / ss + 1u;
    if (!nfat || (uint64_t)nfat * per > sectors + per || !cutoff) return;
    uint32_t *fat = memory_alloc((size_t)nfat * ss), *ids = memory_alloc((size_t)nfat * sizeof(uint32_t));
    unsigned char *sec = memory_alloc(ss);
    uint32_t got = 0;
    if (!fat || !ids || !sec) goto out;
    for (uint32_t i = 0; i < 109 && got < nfat; ++i) { uint32_t id = le32(h + 76 + i * 4); if (id >= 0xfffffffau) break; ids[got++] = id; }
    for (uint32_t k = 0; k < ndifat && got < nfat && difat_next < 0xfffffffau && difat_next < sectors; ++k) {
        if (read_at(fd, sec, ss, (off_t)(difat_next + 1u) * ss)) goto out;
        for (uint32_t i = 0; i + 1 < per && got < nfat; ++i) { uint32_t id = le32(sec + i * 4); if (id >= 0xfffffffau) break; ids[got++] = id; }
        difat_next = le32(sec + (per - 1) * 4);
    }
    if (got < nfat) goto out;
    for (uint32_t i = 0; i < nfat; ++i) {
        if (ids[i] >= sectors || read_at(fd, sec, ss, (off_t)(ids[i] + 1u) * ss)) goto out;
        for (uint32_t k = 0; k < per; ++k) fat[(size_t)i * per + k] = le32(sec + k * 4);
    }
    uint64_t entries = (uint64_t)nfat * per;
    ++c->containers;
    /* Directory chain: 128-byte entries; type 2 = stream, start sector @116, size @120. */
    uint32_t d = dir_first;
    for (uint64_t steps = 0; d < sectors && d < entries && steps < entries && !full(c) && c->items < VC_REDIST_ITEMS_MAX; ++steps, d = fat[d]) {
        unsigned char dir[4096];
        if (read_at(fd, dir, ss, (off_t)(d + 1u) * ss)) goto out;
        for (uint32_t e = 0; e < ss / 128u && !full(c); ++e) {
            const unsigned char *x = dir + e * 128u;
            if (x[66] != 2) continue;
            ++c->items;
            uint64_t len = le32(x + 120); if (ss == 4096) len |= (uint64_t)le32(x + 124) << 32;
            uint32_t start = le32(x + 116);
            if (len < cutoff || len < 64 || len > VC_REDIST_ITEM_MAX || c->unpacked + len > VC_REDIST_UNPACKED_MAX || start >= sectors) continue;
            unsigned char head[8];
            if (read_at(fd, head, sizeof(head), (off_t)(start + 1u) * ss)) continue;
            if (memcmp(head, "MSCF", 4) && memcmp(head, "\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1", 8) && memcmp(head, "MZ", 2)) continue;
            char tmp[PATH];
            if (temp_path(c, tmp, sizeof(tmp))) { c->error = errno; goto out; }
            int out = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600), ok = out >= 0;
            uint64_t left = len; uint32_t s = start;
            for (uint64_t n = 0; ok && left && n < entries; ++n) {
                if (s >= sectors || s >= entries || read_at(fd, sec, ss, (off_t)(s + 1u) * ss)) { ok = 0; break; }
                size_t part = left < ss ? (size_t)left : ss;
                if (write_all(out, sec, part)) ok = 0;
                left -= part; s = fat[s];
            }
            if (out >= 0) close(out);
            if (ok && !left) { c->unpacked += len; process_file(c, tmp, depth + 1); }
            unlink(tmp);
        }
    }
out:
    memory_free(fat); memory_free(ids); memory_free(sec);
}

static void process_pe(Ctx *c, const char *path, int fd, off_t size, unsigned depth)
{
    PeReader r; PeImage *img = memory_alloc(sizeof(*img));
    if (!img) return;
    if ((uint64_t)size > VC_REDIST_PE_MAX || pe_reader_file(&r, path)) { memory_free(img); return; }
    int parsed = !pe_parse(&r, img);
    if (parsed && img->is_dll) {
        char name[NAME];
        if (img->arch == c->arch && !pe_export_name(&r, img, name, sizeof(name)))
            for (unsigned i = 0; i < c->count; ++i) {
                if (c->found & 1u << i || strcasecmp(name, c->names[i])) continue;
                int w = place(path, c->out_dir, c->names[i]);
                if (w < 0) { c->error = errno; break; }
                c->found |= 1u << i; c->written += (unsigned)w; break;
            }
    } else if (parsed) {
        off_t offsets[CABINETS], lengths[CABINETS];
        unsigned n = cab_view_find(fd, size, offsets, lengths, CABINETS);
        for (unsigned i = 0; i < n && !full(c); ++i) process_cab(c, path, offsets[i], lengths[i], depth + 1);
    }
    pe_reader_close(&r); memory_free(img);
}

static void process_file(Ctx *c, const char *path, unsigned depth)
{
    if (depth > VC_REDIST_NEST || full(c)) return;
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    struct stat st; unsigned char head[8];
    if (fd < 0) return;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 64 || read_at(fd, head, sizeof(head), 0)) { close(fd); return; }
    if (!memcmp(head, "MSCF", 4)) process_cab(c, path, 0, st.st_size, depth);
    else if (!memcmp(head, "\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1", 8)) process_cfb(c, fd, st.st_size, depth);
    else if (!memcmp(head, "MZ", 2)) process_pe(c, path, fd, st.st_size, depth);
    close(fd);
}

static void clean_work(const char *work_dir)
{
    DIR *d = opendir(work_dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        size_t n = strlen(e->d_name); char p[PATH];
        if (e->d_name[0] == 'x' && n > 4 && !strcmp(e->d_name + n - 4, ".tmp") && !join(p, sizeof(p), work_dir, e->d_name)) unlink(p);
    }
    closedir(d);
}

int vc_redist_extract(const char *installer, const char *const *names, unsigned count, int arch, const char *out_dir,
                      const char *work_dir, uint32_t *found, unsigned *containers)
{
    if (found) *found = 0;
    if (containers) *containers = 0;
    if (!installer || !names || !count || count > VC_REDIST_NAMES || (arch != 32 && arch != 64) || !out_dir || !work_dir) { errno = EINVAL; return -1; }
    {   /* the work folder and its parent (<game>/.ps5steam of a game installed by another provider may be missing) */
        char parent[PATH]; snprintf(parent, sizeof(parent), "%s", work_dir);
        char *slash = strrchr(parent, '/'); if (slash && slash != parent) { *slash = 0; (void)mkdir(parent, 0755); }
        if (mkdir(work_dir, 0700) && errno != EEXIST) return -1;
    }
    Ctx c; memset(&c, 0, sizeof(c));
    c.names = names; c.count = count; c.arch = arch; c.out_dir = out_dir; c.work_dir = work_dir;
    clean_work(work_dir);
    process_file(&c, installer, 0);
    clean_work(work_dir);
    if (found) *found = c.found;
    if (containers) *containers = c.containers;
    if (!c.found && c.error) { errno = c.error; return -1; }
    return (int)c.written;
}

/* ---- what is missing ---- */
typedef struct { char (*names)[NAME]; unsigned count; } NameSet;
static int add_import(void *ctx, const char *dll, int delay)
{
    (void)delay;
    NameSet *s = ctx; size_t n = strlen(dll);
    if (!n || n >= NAME || !strncasecmp(dll, "api-ms-", 7) || !strncasecmp(dll, "ext-ms-", 7)) return 0;
    for (unsigned i = 0; i < s->count; ++i) if (!strcasecmp(s->names[i], dll)) return 0;
    if (s->count >= VC_REDIST_NAMES * 4u) return 1;
    for (size_t i = 0; i <= n; ++i) s->names[s->count][i] = (char)(dll[i] >= 'A' && dll[i] <= 'Z' ? dll[i] + 32 : dll[i]);
    ++s->count; return 0;
}
/* Imports of path when it is a PE of `arch` (arch 0: any; *arch_out = its arch). */
static int imports_of(const char *path, int arch, NameSet *set, int *arch_out)
{
    PeReader r; PeImage *img = memory_alloc(sizeof(*img)); int rc = -1;
    if (!img) return -1;
    if (!pe_reader_file(&r, path)) {
        if (r.size <= VC_REDIST_PE_MAX && !pe_parse(&r, img) && (!arch || img->arch == arch)) {
            if (arch_out) *arch_out = img->arch;
            rc = pe_import_names(&r, img, add_import, set);
        }
        pe_reader_close(&r);
    }
    memory_free(img);
    return rc;
}
/* Keeps the names Wine cannot provide: not beside the program, not a builtin. Without a readable builtin folder only
 * MFC (never a Wine builtin) counts. */
static unsigned keep_missing(NameSet *set, unsigned from, const char *program_dir, const char *builtin_dir, const char *pool, int arch)
{
    int builtins = builtin_dir && in_dir(builtin_dir, "ntdll.dll") == 1;
    unsigned k = from;
    for (unsigned i = from; i < set->count; ++i) {
        const char *n = set->names[i];
        if (in_dir(program_dir, n) == 1) continue;
        if (pool && redist_pool_has(pool, arch, n)) continue;   /* M1: the shared pool serves it (base layer of the profile) */
        if (builtins ? in_dir(builtin_dir, n) == 1 : strncmp(n, "mfc", 3) != 0) continue;
        if (k != i) memcpy(set->names[k], n, NAME);
        ++k;
    }
    set->count = k;
    return k - from;
}
static int installer_name(const char *n)
{
    size_t len = strlen(n);
    if (len < 5) return 0;
    const char *ext = n + len - 4;
    return (!strcasecmp(ext, ".exe") && (!strncasecmp(n, "vcredist", 8) || !strncasecmp(n, "vc_redist", 9))) ||
           (!strcasecmp(ext, ".msi") && !strncasecmp(n, "vc_red", 6));
}
typedef struct { char path[PATH]; long long size, mtime; } Installer;
static int find_installers(const char *root, Installer *out, unsigned max, unsigned *count)
{
    char (*queue)[PATH] = memory_alloc(64u * PATH);
    unsigned char depth[64]; unsigned head = 0, tail = 0, seen = 0; *count = 0;
    if (!queue) { errno = ENOMEM; return -1; }
    snprintf(queue[tail], PATH, "%s", root); depth[tail++] = 0;
    while (head < tail && *count < max && seen < VC_REDIST_SEARCH_ENTRIES) {
        char dir[PATH]; unsigned level = depth[head]; snprintf(dir, sizeof(dir), "%s", queue[head++]);
        DIR *d = opendir(dir);
        if (!d) continue;
        struct dirent *e;
        while ((e = readdir(d)) && seen < VC_REDIST_SEARCH_ENTRIES) {
            ++seen;
            if (e->d_name[0] == '.') continue;                /* ., .., .ps5steam and hidden folders */
            char path[PATH]; struct stat st;
            if (join(path, sizeof(path), dir, e->d_name) || lstat(path, &st)) continue;
            if (S_ISDIR(st.st_mode)) {
                if (level + 1 <= VC_REDIST_SEARCH_DEPTH && tail < 64) { snprintf(queue[tail], PATH, "%s", path); depth[tail++] = (unsigned char)(level + 1); }
            } else if (S_ISREG(st.st_mode) && installer_name(e->d_name) && st.st_size >= 65536 &&
                       (unsigned long long)st.st_size <= VC_REDIST_INSTALLER_MAX && *count < max) {
                Installer *x = &out[(*count)++];
                snprintf(x->path, PATH, "%s", path); x->size = (long long)st.st_size; x->mtime = (long long)st.st_mtime;
            }
        }
        closedir(d);
    }
    memory_free(queue);
    return 0;
}
static int cmp_installer(const void *a, const void *b) { return strcmp(((const Installer *)a)->path, ((const Installer *)b)->path); }
static uint64_t fnv(uint64_t h, const void *p, size_t n) { const unsigned char *b = p; while (n--) { h ^= *b++; h *= 1099511628211ull; } return h; }

int vc_redist_prepare(const char *game_root, const char *program, const char *builtin_dir, const char *work_dir, VcRedistReport *report)
{
    return vc_redist_prepare_pool(game_root, program, builtin_dir, work_dir, NULL, report);
}
int vc_redist_prepare_pool(const char *game_root, const char *program, const char *builtin_dir, const char *work_dir, const char *pool,
                           VcRedistReport *report)
{
    VcRedistReport r; memset(&r, 0, sizeof(r));
    char program_dir[PATH], stamp[PATH];
    NameSet set = {0}; Installer *inst = NULL; int arch = 0;
    if (!game_root || !program || !work_dir || strlen(program) >= PATH || join(stamp, sizeof(stamp), work_dir, STAMP)) {
        r.result = VC_REDIST_FAILED; r.error = EINVAL; goto done;
    }
    snprintf(program_dir, sizeof(program_dir), "%s", program);
    { char *slash = strrchr(program_dir, '/'); if (!slash) { r.result = VC_REDIST_FAILED; r.error = EINVAL; goto done; } *slash = 0; }
    if (!(set.names = memory_alloc((size_t)VC_REDIST_NAMES * 4u * NAME))) { r.result = VC_REDIST_FAILED; r.error = ENOMEM; goto done; }
    if (imports_of(program, 0, &set, &arch) || (arch != 32 && arch != 64)) { r.result = VC_REDIST_NOT_NEEDED; goto done; }
    {   /* DLLs beside the program (same architecture) */
        DIR *d = opendir(program_dir); struct dirent *e; unsigned n = 0;
        while (d && (e = readdir(d)) && n < VC_REDIST_PROGRAM_DLLS) {
            size_t len = strlen(e->d_name); char p[PATH];
            if (len < 5 || strcasecmp(e->d_name + len - 4, ".dll") || join(p, sizeof(p), program_dir, e->d_name)) continue;
            ++n; (void)imports_of(p, arch, &set, NULL);
        }
        if (d) closedir(d);
    }
    if (!keep_missing(&set, 0, program_dir, builtin_dir, pool, arch)) { r.result = VC_REDIST_NOT_NEEDED; goto done; }
    if (set.count > VC_REDIST_NAMES) set.count = VC_REDIST_NAMES;
    r.missing = set.count;
    unsigned n = 0;
    if (!(inst = memory_alloc(16u * sizeof(*inst))) || find_installers(game_root, inst, 16, &n)) { r.result = VC_REDIST_FAILED; r.error = errno; goto done; }
    r.installers = n;
    if (!n) { r.result = VC_REDIST_NO_INSTALLER; goto done; }
    qsort(inst, n, sizeof(*inst), cmp_installer);
    uint64_t h = 1469598103934665603ull;
    for (unsigned i = 0; i < set.count; ++i) h = fnv(h, set.names[i], strlen(set.names[i]) + 1);
    for (unsigned i = 0; i < n; ++i) { h = fnv(h, inst[i].path, strlen(inst[i].path) + 1); h = fnv(h, &inst[i].size, 8); h = fnv(h, &inst[i].mtime, 8); }
    char want[24], have[24] = {0}; snprintf(want, sizeof(want), "%016llx", (unsigned long long)h);
    { int fd = open(stamp, O_RDONLY | O_NOFOLLOW); if (fd >= 0) { (void)!read(fd, have, 16); close(fd); } }
    if (!strcmp(want, have)) { r.result = VC_REDIST_UNCHANGED; goto done; }
    r.result = VC_REDIST_NOT_IN_INSTALLER;
    unsigned from = 0;
    for (int round = 0; round < 3 && from < set.count; ++round) {
        const char *names[VC_REDIST_NAMES]; unsigned count = 0, written_before = r.files;
        for (unsigned i = from; i < set.count && count < VC_REDIST_NAMES; ++i) names[count++] = set.names[i];
        uint32_t mask = 0;
        for (unsigned i = 0; i < n && mask != (count >= 32 ? 0xffffffffu : (1u << count) - 1u); ++i) {
            uint32_t got = 0; unsigned cont = 0;
            int w = vc_redist_extract(inst[i].path, names, count, arch, program_dir, work_dir, &got, &cont);
            r.containers += cont;
            if (w < 0) { r.error = errno; continue; }
            mask |= got; r.files += (unsigned)w;
        }
        if (r.files == written_before) break;
        /* The new DLLs' own imports (MFC -> its CRT is a builtin; a later runtime may need another of the redist). */
        unsigned next = set.count;
        for (unsigned i = 0; i < count; ++i) if (mask & 1u << i) {
            char p[PATH]; if (join(p, sizeof(p), program_dir, names[i])) continue;
            (void)imports_of(p, arch, &set, NULL);
            if (pool && redist_pool_add(pool, p, names[i], builtin_dir) == REDIST_POOL_ADDED) ++r.pooled;   /* M1: for every game */
        }
        from = next;
        if (!keep_missing(&set, from, program_dir, builtin_dir, pool, arch)) break;
    }
    if (r.files) { r.result = VC_REDIST_EXTRACTED; r.error = 0; unlink(stamp); }
    else if (!r.error) {   /* nothing there: the same search is not repeated at every launch */
        int fd = open(stamp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
        if (fd >= 0) { (void)!write(fd, want, 16); close(fd); }
    }
done:
    memory_free(set.names); memory_free(inst);
    if (report) *report = r;
    return r.result;
}
