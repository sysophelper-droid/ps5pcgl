/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Model a Wine decommit and a competing native allocation when the first
 * direct-memory block is returned. Only the Wine thread owns the run table.
 * No real virtual addresses, console calls or inherited file descriptors. */
#include "wine/ps5/pw_wine_dmem.h"
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

enum { PAGE = 16384, BLOCKS = 5303, PAGES = 3645408 / 16 };
enum Owner { FREE, RESERVED, MAPPED, OTHER };
static enum Owner owner;
static PwWineDmem dm;
static PwWineDmemRun runs[BLOCKS + 2];
static unsigned allocations, releases, claim, ready, claimed, failed_reserve, retry, maps;
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;

static void *menu(void *unused)
{
    (void)unused;
    pthread_mutex_lock(&mutex);
    while (!ready) pthread_cond_wait(&cv, &mutex);
    PwWineDmemStats snapshot = { .runs = 17 };
    assert(!pw_wine_dmem_try_stats(&dm, &snapshot) && snapshot.runs == 17);
    if (owner == FREE) {
        owner = OTHER;
        claimed++;
    }
    claim = 1;
    pthread_cond_signal(&cv);
    pthread_mutex_unlock(&mutex);
    return NULL;
}
static int reserve(void *ctx, uintptr_t a, size_t n)
{
    (void)ctx; (void)a; (void)n;
    if (owner != FREE || failed_reserve) return -1;
    owner = RESERVED;
    return 0;
}
static int allocate(void *ctx, size_t n, int64_t *off)
{
    (void)ctx; (void)n;
    *off = (int64_t)allocations++ * 64 * PAGE;
    return 0;
}
static int map(void *ctx, uintptr_t a, size_t n, int64_t off)
{
    (void)ctx; (void)a; (void)n; (void)off;
    maps++;
    if (owner != RESERVED) return -1;
    owner = MAPPED;
    return 0;
}
static int protect(void *ctx, uintptr_t a, size_t n, unsigned flags)
{
    (void)ctx; (void)a; (void)n; (void)flags;
    return 0;
}
static int unmap(void *ctx, uintptr_t a, size_t n)
{
    (void)ctx; (void)a; (void)n;
    assert(owner != OTHER);
    owner = FREE;
    return 0;
}
static int release(void *ctx, int64_t off, size_t n)
{
    (void)ctx; (void)off; (void)n;
    if (!releases++) {
        pthread_mutex_lock(&mutex);
        ready = 1;
        pthread_cond_signal(&cv);
        while (!claim) pthread_cond_wait(&cv, &mutex);
        pthread_mutex_unlock(&mutex);
    }
    return 0;
}
int main(void)
{
    const uintptr_t base = 16 * PAGE;
    const size_t size = (size_t)PAGES * PAGE;
    PwWineDmemOps ops = { NULL, PAGE, reserve, allocate, map, protect, unmap, release, NULL };
    pthread_t worker;
    alarm(15);
    assert(!pw_wine_dmem_init(&dm, &ops, runs, BLOCKS + 2, 0));
    assert(!pw_wine_dmem_add_region(&dm, base, size, 0));
    uintptr_t at = base;
    for (unsigned i = 0; i < BLOCKS; i++) {
        size_t bytes = (PAGES / BLOCKS + (i < PAGES % BLOCKS)) * (size_t)PAGE;
        assert(!pw_wine_dmem_protect(&dm, at, bytes, 3));
        at += bytes;
        owner = RESERVED; /* next block */
    }
    owner = MAPPED;
    assert(at == base + size && dm.run_count == BLOCKS);
    assert(!pthread_create(&worker, NULL, menu, NULL));
    int rc = pw_wine_dmem_replace(&dm, base, size, 0);
    assert(!pthread_join(worker, NULL));
    printf("decommit rc=%d competing_claims=%u releases=%u runs=%u failures=%llu\n",
           rc, claimed, releases, dm.run_count, (unsigned long long)dm.stats.failures);
    fflush(stdout);
    assert(!rc && !claimed && owner == RESERVED && !dm.run_count && !dm.stats.backed_bytes);
    assert(releases == BLOCKS && !dm.stats.failures);
    assert(!pw_wine_dmem_protect(&dm, base, PAGE, 3));
    failed_reserve = 1;
    retry = maps;
    assert(pw_wine_dmem_replace(&dm, base, PAGE, 3) == -1);
    assert(maps == retry && allocations == retry && !dm.run_count);
    assert(pw_wine_dmem_replace(&dm, base, PAGE, 0) == -1);
    failed_reserve = 0;
    assert(!pw_wine_dmem_replace(&dm, base, PAGE, 3));
    assert(!pw_wine_dmem_discard(&dm, base, PAGE));
    assert(!dm.run_count && !dm.stats.backed_bytes && releases == allocations);
    puts("BeamNG remap: ok");
    return 0;
}
