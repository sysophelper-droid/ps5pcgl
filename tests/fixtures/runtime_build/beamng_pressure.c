/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Exercise the exported PS5 reserve against a per-slot ownership model. */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wine/ps5/children/pw_children_dmem.h"
#include "src/pw_memory_guard.h"

static int started = 1, refuse_release;
static unsigned owned[4], released, allocated;
static uint32_t largest = 4354;
static uint32_t available(void) { return largest; }
static struct { int cef_budget; uint32_t (*direct_free_mib)(void); } ps5 = {1,available};
static void log_msg(const char *fmt, ...) { (void)fmt; }
#define PS5LOG_LOG log_msg
static size_t sceKernelGetDirectMemorySize(void) { return (size_t)12288 << 20; }
static int sceKernelAllocateDirectMemory(int lo, int64_t hi, size_t bytes, size_t align, int type, int64_t *at)
{
    assert(!lo && hi == (int64_t)sceKernelGetDirectMemorySize());
    assert(bytes == 384u << 20 && align == 2u << 20 && type == 3);
    for (unsigned i = 0; i < 4; i++) if (!owned[i]) {
        owned[i] = 1;
        *at = (int64_t)i * bytes;
        allocated++;
        return 0;
    }
    return -1;
}
static int sceKernelReleaseDirectMemory(int64_t at, size_t bytes)
{
    assert(bytes == 384u << 20 && at >= 0 && at % bytes == 0);
    unsigned i = (unsigned)(at / bytes);
    assert(i < 4 && owned[i]);
    if (refuse_release) return -1;
    owned[i] = 0;
    released++;
    return 0;
}
struct pw_children_spawn { int unused; };
typedef struct { unsigned running; } PwChildrenRunStats;
static void pw_children_run_stats(PwChildrenRunStats *s) { s->running = 2; }
static int pw_children_run_spawn(const struct pw_children_spawn *s)
{
    (void)s;
    errno = EAGAIN;
    return -1;
}
#include "reserve.h"

static void init_reserve(void)
{
    memset(&dmem, 0, sizeof(dmem));
    memset(owned, 0, sizeof(owned));
    largest = 4354;
    released = allocated = refuse_release = 0;
    dmem_start(4);
    assert(dmem.held == 4 && allocated == 4);
    assert(!dmem_give_locked() && !dmem_give_locked());
    assert(dmem.held == 2 && released == 2);
}

static unsigned vm(uint64_t *v, unsigned n)
{
    static unsigned calls = 9989;
    assert(n >= 13);
    v[0] = ++calls;
    v[1] = 6;
    v[12] = 1665;
    return 13;
}
static unsigned runs(uint64_t *m, unsigned n)
{
    assert(n == 3);
    m[2] = 3473;
    return 8;
}
static unsigned busy(uint64_t *m, unsigned n) { (void)m; (void)n; return 0; }

int main(void)
{
    unsetenv(PW_CHILDREN_DMEM_ENV);
    unsetenv(PW_CHILD_DMEM_LIMIT_ENV);
    init_reserve();
    assert(!dmem_paused(2048) && dmem_paused(2047) && dmem_paused(UINT32_MAX));
    assert(!pw_children_ps5_relieve(992, 512));
    assert(!pw_children_ps5_relieve(UINT32_MAX, 512));
    pthread_mutex_lock(&dmem_lock);
    assert(!pw_children_ps5_relieve(483, 512));
    pthread_mutex_unlock(&dmem_lock);
    refuse_release = 1;
    assert(!pw_children_ps5_relieve(483, 512) && dmem.held == 2 && released == 2);
    refuse_release = 0;
    assert(pw_children_ps5_relieve(483, 512) == 384 && dmem.held == 1);
    assert(dmem_paused(4354));
    assert(pw_children_ps5_spawn(NULL) == -1 && errno == EAGAIN);
    assert(allocated == 4 && dmem.held == 1);
    assert(pw_children_ps5_relieve(100, 512) == 384 && !dmem.held && released == 4);
    assert(!pw_children_ps5_relieve(100, 512) && released == 4);
    dmem_balance_locked(2, "alive");
    assert(!dmem.held && allocated == 4);
    /* Two released blocks need not extend the largest free range. */
    PwGuard g;
    PwGuardMarks marks;
    pw_guard_marks_default(PW_GUARD_MODEL_PS5, &marks);
    pw_guard_init(&g, &marks);
    PwGuardSample s = {.direct_free_mib = 100, .flexible_free_mib = 260};
    for (unsigned tick = 0; tick <= 10; tick++) {
        s.now_ms = (tick+1)*1000;
        s.frames++;
        assert((pw_guard_sample(&g, &s, NULL) == PW_GUARD_CLOSE) == (tick == 10));
    }
    assert(g.closed_reason == PW_GUARD_REASON_DIRECT);
    for (int i = 0; i < 3; i++) {
        assert(!pw_children_ps5_relieve(4354, 512));
        assert(dmem_paused(4354) == (i < 2));
    }
    largest = 1200;
    dmem_balance_locked(2, "alive");
    assert(!dmem.held);
    largest = 4354;
    dmem_balance_locked(2, "alive");
    assert(dmem.held == 2 && allocated == 6);
    ps5.cef_budget = 0;
    init_reserve();
    assert(!pw_children_ps5_relieve(100, 512) && !dmem_paused(100) && dmem.held == 2);
    ps5.cef_budget = 1;
    setenv(PW_CHILDREN_DMEM_ENV, "1536", 1);
    init_reserve();
    assert(!pw_children_ps5_relieve(100, 512) && !dmem_paused(100) && dmem.held == 2);
    assert(pw_children_live_mappings(vm, busy) == UINT64_MAX);
    for (int i = 0; i < 100000; i++) assert(pw_children_live_mappings(vm, runs) == 3473);
    puts("BeamNG reserve and live mapping estimates: ok");
}
