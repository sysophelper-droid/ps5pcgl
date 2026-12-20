/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PS5 #8. Reproduce the scale, not the unknown address layout, of the last
 * sample before the player left Freeroam. No device or mapping is needed. */
#include "wine/ps5/pw_wine_dmem.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>

enum { PAGE = 16384, RUNS = 5303, PAGES = 3645408 / 16, STRIDE = 48 * PAGE };
static PwWineDmem dm;
static PwWineDmemRun runs[RUNS + 2];
static unsigned live[RUNS], order[RUNS], next, removals, reservations, frees;
static int unloading, reject;
static uintptr_t address(unsigned i) { return ((uintptr_t)i + 1) * STRIDE; }
static size_t bytes(unsigned i) { return (PAGES / RUNS + (i < PAGES % RUNS)) * (size_t)PAGE; }
static int reserve(void *ctx, uintptr_t at, size_t n)
{
    (void)ctx;
    assert(!unloading && at == address(next) && n == bytes(next));
    reservations++;
    return 0;
}
static int allocate(void *ctx, size_t n, int64_t *offset)
{
    (void)ctx;
    assert(next < RUNS && n == bytes(next));
    *offset = (int64_t)next * STRIDE;
    return 0;
}
static int map(void *ctx, uintptr_t at, size_t n, int64_t offset)
{
    (void)ctx;
    assert(at == address(next) && n == bytes(next) && offset == (int64_t)next * STRIDE);
    assert(!live[next]);
    live[next++] = 1;
    return 0;
}
static int protect(void *ctx, uintptr_t at, size_t n, unsigned flags)
{
    (void)ctx; (void)at; (void)n; (void)flags;
    return 0;
}
static int unmap(void *ctx, uintptr_t at, size_t n)
{
    (void)ctx;
    if (!unloading) return 0;
    unsigned i = (unsigned)(at / STRIDE) - 1;
    assert(i < RUNS && live[i] == 1 && n == bytes(i));
    /* Model a native stats tick while the allocator still owns its lock. */
    PwWineDmemStats sample = { .runs = 123 };
    assert(!pw_wine_dmem_try_stats(&dm, &sample) && sample.runs == 123);
    removals++;
    if (reject) return -1;
    live[i] = 2;
    return 0;
}
static int release(void *ctx, int64_t offset, size_t n)
{
    (void)ctx;
    unsigned i = (unsigned)(offset / STRIDE);
    assert(i < RUNS && live[i] == 2 && n == bytes(i));
    live[i] = 0;
    frees++;
    return 0;
}
/* A native gap separates two tracked runs within one Wine view. */
static int unmap_span(void *ctx, uintptr_t at, size_t n)
{
    (void)ctx;
    assert(at == address(0) && n == STRIDE + bytes(1));
    assert(live[0] == 1 && live[1] == 1);
    removals++;
    if (reject) return -1;
    live[0] = live[1] = 2;
    return 0;
}
static void mixed_view(PwWineDmemOps ops)
{
    next = removals = reservations = frees = unloading = 0;
    assert(!pw_wine_dmem_init(&dm, &ops, runs, RUNS + 2, 0));
    for (unsigned i = 0; i < 2; ++i) {
        assert(!pw_wine_dmem_add_region(&dm, address(i), bytes(i), 1));
        assert(!pw_wine_dmem_replace(&dm, address(i), bytes(i), 3));
    }
    dm.ops.unmap = unmap_span;
    size_t span = STRIDE + bytes(1);
    assert(pw_wine_dmem_replace(&dm, address(0), span, 3) < 0);
    reject = 1;
    assert(pw_wine_dmem_discard(&dm, address(0), span) < 0);
    assert(removals == 1 && !frees && dm.run_count == 2 && dm.regions == 2);
    reject = 0;
    assert(!pw_wine_dmem_discard(&dm, address(0), span));
    assert(removals == 2 && frees == 2 && !dm.run_count);
    assert(pw_wine_dmem_remove_regions(&dm, address(0), span) == 2);
}
int main(void)
{
    PwWineDmemOps ops = { NULL, PAGE, reserve, allocate, map, protect, unmap, release, NULL };
    PwWineDmemStats sample;
    unsigned seed = 42;
    alarm(20);
    for (unsigned round = 0; round < 3; round++) {
        next = removals = reservations = frees = unloading = 0;
        assert(!pw_wine_dmem_init(&dm, &ops, runs, RUNS + 2, 0));
        assert(!pw_wine_dmem_add_region(&dm, address(0), RUNS * (size_t)STRIDE, 1));
        for (unsigned i = 0; i < RUNS; i++) {
            assert(!pw_wine_dmem_replace(&dm, address(i), bytes(i), 3));
            order[i] = round == 1 ? RUNS - 1 - i : i;
            if (round == 2) {
                seed = seed * 1664525u + 1013904223u;
                unsigned j = seed % (i + 1);
                order[i] = order[j];
                order[j] = i;
            }
        }
        uint64_t remaining = PAGES * (uint64_t)PAGE;
        assert(pw_wine_dmem_try_stats(&dm, &sample));
        assert(sample.runs == RUNS && sample.backed_bytes == remaining);
        unloading = 1;
        unsigned errors = 0;
        for (unsigned k = 0; k < RUNS; k++) {
            unsigned i = order[k];
            if (!(k % 257)) {
                reject = 1;
                assert(pw_wine_dmem_discard(&dm, address(i), bytes(i)) == -1);
                errors++;
                assert(live[i] == 1 && frees == k && removals == k + errors);
                assert(pw_wine_dmem_try_stats(&dm, &sample) && sample.backed_bytes == remaining);
                reject = 0;
            }
            assert(!pw_wine_dmem_discard(&dm, address(i), bytes(i)));
            remaining -= bytes(i);
            assert(pw_wine_dmem_try_stats(&dm, &sample));
            assert(sample.runs == RUNS - k - 1 && sample.backed_bytes == remaining);
        }
        assert(!remaining && frees == RUNS && removals == RUNS + errors && reservations == RUNS);
        assert(sample.failures == errors && !sample.low_backed_bytes);
        assert(pw_wine_dmem_remove_regions(&dm, address(0), RUNS * (size_t)STRIDE) == 1);
    }
    mixed_view(ops);
    puts("BeamNG unload: ok");
    return 0;
}
