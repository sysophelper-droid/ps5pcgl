/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host regression for the BeamNG scratch allocation and Wine 1298. */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#include "native/pw_cef_frames.h"

enum { FRAME = 1920 * 1200 * 4, TILE = 16 << 20, TOTAL = FRAME * 2 + TILE, PAGE = 16384 };
static int refuse, releases;
static int allocate(size_t size, size_t align, int type, int64_t *offset)
{
    assert(size == TOTAL && align == PAGE && type == 12);
    *offset = PAGE;
    return refuse == 1;
}
static int map(void **base, size_t size, int prot, int flags, int64_t offset, size_t align)
{
    assert(!*base && size == TOTAL && prot == 3 && !flags && offset == PAGE && align == PAGE);
    if (refuse) return -1;
    assert(!posix_memalign(base, align, size));
    memset(*base, 0xab, size);
    return 0;
}
static int release(int64_t offset, size_t size)
{
    assert(offset == PAGE && size == TOTAL);
    ++releases;
    return refuse == 3;
}
static void buffers(void)
{
    PwCefFrameMemory f = {0};
    assert(pw_cef_frame_memory(&f, SIZE_MAX, TILE, allocate, map, release) == -1);
    assert(pw_cef_frame_memory(&f, FRAME, TILE-1, allocate, map, release) == -1);
    for (refuse = 1; refuse <= 3; ++refuse) {
        assert(pw_cef_frame_memory(&f, FRAME, TILE, allocate, map, release) == -1-refuse);
        assert(!f.gdi && !f.tiled && !f.bytes && releases == refuse-1);
    }
    refuse = 0;
    assert(!pw_cef_frame_memory(&f, FRAME, TILE, allocate, map, release));
    assert(f.bytes == 34384u * 1024 && (uint8_t *)f.tiled == f.gdi + 2 * FRAME);
    assert(!f.gdi[0] && !f.gdi[FRAME] && !f.tiled[0] && !f.tiled[TILE/4-1]);
    f.gdi[FRAME-1] = 1;
    f.gdi[2*FRAME-1] = 2;
    f.tiled[TILE/4-1] = 3;
    assert(!f.gdi[FRAME] && !f.tiled[0]);
    assert(pw_cef_frame_memory(&f, FRAME, TILE, allocate, map, release) == -1);
    free(f.gdi);
}

typedef uint64_t mem_size_t;
enum { SEC_COMMIT = 1, SEC_IMAGE = 2, SEC_FILE = 4, SEC_RESERVE = 8 };
struct fd { int number, refs; };
struct mapping { struct fd *fd; int ps5_unpinned; };
struct memory_view { struct fd *fd; mem_size_t size; int ps5_unpinned; };
static int is_fd_removable(struct fd *fd) { (void)fd; return 0; }
static struct fd *grab_object(struct fd *fd) { ++fd->refs; return fd; }
static void drop(struct fd *fd) { if (!--fd->refs) assert(!close(fd->number)); }
#define __PROSPERO__ 1
static int pw_small_sections_env_on(const char *v){ return v && !strcmp(v,"1"); }
#include "section.h"

static void sections(void)
{
    unsetenv("PS5PCGL_BEAMNG_SECTIONS");
    assert(!ps5_transient_section(1, 0, 0, SEC_COMMIT));
    assert(!setenv("PS5PCGL_BEAMNG_SECTIONS", "1", 1));
    assert(!ps5_transient_section(0, 0, 0, SEC_COMMIT));
    assert(!ps5_transient_section(1, 1, 0, SEC_COMMIT));
    assert(!ps5_transient_section(1, 0, 1, SEC_COMMIT));
    assert(!ps5_transient_section(1, 0, 0, SEC_FILE | SEC_COMMIT));
    assert(!ps5_transient_section(1, 0, 0, SEC_IMAGE | SEC_COMMIT));
    assert(!ps5_transient_section(1, 0, 0, SEC_RESERVE));
    struct fd file = {-1, 1};
    struct mapping mapping = {&file, 0};
    struct memory_view view = {NULL, PAGE, 0};
    attach(&mapping, &view);
    assert(view.fd == &file && file.refs == 2 && !ps5_views);
    drop(view.fd);
    mapping.ps5_unpinned = ps5_transient_section(1, 0, 0, SEC_COMMIT);
    assert(mapping.ps5_unpinned);
    for (int i = 0; i < 128; i++) {
        char name[32];
        snprintf(name, sizeof(name), "/pcgl-%d-%d", (int)getpid(), i);
        file.number = shm_open(name, O_CREAT|O_EXCL|O_RDWR, 0600);
        if (file.number < 0 && errno == EPERM) {
            /* Sandboxed macOS may deny named SHM. Exercise the same
             * MAP_SHARED lifetime with an unlinked temporary file. */
            char path[] = "/tmp/pcgl-section-XXXXXX";
            file.number = mkstemp(path);
            assert(file.number >= 0 && !unlink(path));
        } else assert(file.number >= 0 && !shm_unlink(name));
        assert(!ftruncate(file.number, PAGE));
        file.refs = 1;
        int other = dup(file.number);
        assert(other >= 0);
        unsigned char *a = mmap(NULL, PAGE, PROT_READ|PROT_WRITE, MAP_SHARED, file.number, 0);
        unsigned char *b = mmap(NULL, PAGE, PROT_READ|PROT_WRITE, MAP_SHARED, other, 0);
        assert(a != MAP_FAILED && b != MAP_FAILED && !close(other));
        attach(&mapping, &view);
        assert(!view.fd && file.refs == 1 && ps5_views == 1 && ps5_view_bytes == PAGE);
        drop(&file);
        assert(fcntl(file.number, F_GETFD) == -1);
        a[0] = 17;
        assert(b[0] == 17);
        if (!i) {
            pid_t child = fork();
            assert(child >= 0);
            if (!child) { b[PAGE-1] = 93; _exit(0); }
            int status;
            assert(waitpid(child, &status, 0) == child && status == 0 && a[PAGE-1] == 93);
        }
        assert(!munmap(a, PAGE) && !munmap(b, PAGE));
        ps5_note_view(view.size, 0);
        assert(!ps5_views && !ps5_view_bytes);
    }
    assert(!ps5_view_underflows);
    ps5_note_view(PAGE, 0);
    assert(ps5_view_underflows == 1 && !ps5_views && !ps5_view_bytes);
    ps5_note_view(PAGE, 1);
    ps5_note_view(2 * PAGE, 0);
    assert(ps5_view_underflows == 2 && !ps5_views && !ps5_view_bytes);
}
int main(void)
{
    buffers();
    sections();
    puts("BeamNG memory: ok");
    return 0;
}
