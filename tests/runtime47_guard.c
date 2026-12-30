/* SPDX-License-Identifier: GPL-3.0-or-later
 * The Python test extracts the unmodified guard_start and guard_tick from
 * both titles. Only their console, Wine and driver dependencies are fakes. */
#include <assert.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "pw_game_profile.h"
#include "pw_session_state.h"
#include "pw_cef_budget.h"
#include "wine/ps5/pw_direct_ranges.h"
#if VERSION == 184
#include "pw_guard_direct.h"
#endif

#define M (1ll << 20)
#define TOTAL (12288*M)
#define IS(name) (!strcmp(scenario, name))
static const char *scenario;
static int cef_budget, busy, flags = 1, flexible = 321;
static unsigned queries, roots, reports, detail, warnings, relief, placement;
static uint64_t ticks = 1, cost, wine_kib = 6029280, prx_kib = 0;
static char pool[512], dl[512];
static unsigned n;
static PwFreeRange holes[640];

static void geometry(unsigned largest, unsigned usable)
{
    assert(largest && usable >= largest);
    n = 0;
    for (int64_t start = 2*M; usable; start += (largest + 4)*M) {
        unsigned take = usable < largest ? usable : largest;
        assert(n < 640 && start + take*M <= TOTAL);
        holes[n++] = (PwFreeRange){start, start + take*M};
        usable -= take;
    }
}

static int query(int64_t lo, int64_t hi, size_t align, int64_t *at, size_t *bytes)
{
    assert(align == PW_POOL_PAGE || (cef_budget && align == PW_POOL_PIECE));
    ticks += cost;
    queries++;
    if (!lo && hi == TOTAL) roots++;
    if (IS("unknown") || (IS("failed") && queries == 4)) return -1;
    *bytes = 0;
    for (unsigned i = 0; i < n; ++i) {
        int64_t first = holes[i].lo < lo ? lo : holes[i].lo;
        int64_t last = holes[i].hi > hi ? hi : holes[i].hi;
        first = (first + align - 1) & ~(align - 1);
        if (last > first && (size_t)(last - first) > *bytes) {
            *at = first;
            *bytes = last - first;
        }
    }
    if (IS("moved") && roots == 2) *at += PW_POOL_PAGE;
    return *bytes ? 0 : (int)0x8002000c;
}

static unsigned meter(uint64_t *v, unsigned count, int beam)
{
    assert(count >= 7 && (cef_budget || !beam));
    placement = beam;
    v[0] = prx_kib << 10;
    v[2] = 7502576ull << 10;
    if (count < 8 || IS("old")) return 7;
    v[7] = flags;
    return count;
}
static unsigned wine(uint64_t *w, unsigned count)
{
    assert(count == 28 || count == 45);
    if (busy) return 0;
    w[21] = wine_kib << 10;
    w[27] = 49808ull << 10;
    return count;
}

static void record(const char *fmt, ...) __attribute__((format(printf,1,2)));
static void record(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    if (strstr(fmt, "guard pool ")) {
        ++reports;
        assert(vsnprintf(pool, sizeof(pool), fmt, ap) < (int)sizeof(pool));
        assert(!strpbrk(pool, "/\\:") && !strstr(pool, "id=") && !strstr(pool, "name="));
    } else if (strstr(fmt, "PW_DL pool ")) {
        ++detail;
        vsnprintf(dl, sizeof(dl), fmt, ap);
    } else if (strstr(fmt, "guard warn ")) warnings++;
    va_end(ap);
}
#define PS5LOG_LOG record
typedef struct { unsigned (*direct)(uint64_t *, unsigned, int); } VulkanFrames;
typedef struct { uint64_t total, renderers, oldest_ms; unsigned active, missing; } PwCefDirect;
typedef void (*ChildrenCensus)(struct pw_children_census *);
static ChildrenCensus children_census;
static int census_lookup_done;
static struct { unsigned (*memory_stats)(uint64_t *, unsigned); } child = {wine}, *children_start = &child;
static struct { uint64_t bytes; } cef_frames;
static struct { const char *session; } launch;
static size_t sceKernelGetDirectMemorySize(void) { return TOTAL; }
static int sceKernelAvailableFlexibleMemorySize(size_t *size) { *size = flexible*M; return 0; }
static int sceKernelDlsym(unsigned handle, const char *name, void **out)
{
    assert(handle == 0x2001);
    if (strcmp(name, "sceKernelAvailableDirectMemorySize")) return -1;
    *out = (void *)query;
    return 0;
}
static int pw_children_ps5_relieve(uint32_t largest, uint32_t warn)
{
    assert(cef_budget && largest == (unsigned)((holes[0].hi - holes[0].lo) / M) && warn == 512);
    if (++relief != 3) return 0;
    geometry(70, 800);
    return 1;
}
static uint64_t now_ns(void) { return ticks; }
#define audio_queue_say(a,b) ((void)0)
#define pw_children_ps5_guard_resident(x) (x)
#define pw_children_ps5_reserve_bytes() 0
#define pw_children_run_direct(x) 0
#define pw_children_run_cef_active(x) 1
int pw_session_state_write(const char *path, const PwSessionState *state) { (void)path; (void)state; return 0; }
#include "tick.inc"

static void tick(unsigned second)
{
    VulkanFrames vf = {IS("missing") ? NULL : meter};
    queries = roots = 0;
    uint64_t now = (second + 1) * 1000000000ull;
    guard_tick(now, second * 59, &vf);
    assert(guard_samples == second + 1);
    guard_tick(now + 999999999, second * 59, &vf);
    assert(guard_samples == second + 1);
    assert(warnings == guard.warnings);
    printf("%u %u %u %d %d %d %u %u %u %u\n", second, guard_last.direct_free_mib,
           guard.warnings, guard.stopping, guard_close_pending, guard.closed_reason,
           guard.direct_free_min, guard.warned, relief, placement);
}

#if VERSION == 184
static int timeout(uint64_t now, uint64_t close_requested)
{
    enum { PW_WINE64_CLOSE_WAIT_S = 5 };
#include "timeout.inc"
}

static void urgent_close(void)
{
    assert(guard_close_pending && guard.closed && guard.urgent && guard.closed_reason == PW_GUARD_REASON_DIRECT);
    assert(!timeout(1249999999, 1000000000) && timeout(1250000000, 1000000000));
    assert(strstr(pool, "urgent=1 verdict=2"));
}

/* Synthetic load shaped like the DEATHLOOP transitions. Drop for four
 * seconds, hold the bottom for five, then release 1 GiB of uploads. */
static void load(unsigned bottom, unsigned rate)
{
    for (unsigned i = 0; i <= 9; ++i) {
        unsigned usable = bottom + (i < 4 ? (4 - i) * rate : i < 9 ? 0 : 1024);
        geometry(usable >= 400 ? 400 : 64, usable);
        tick(i);
        assert(guard_last.direct_free_mib == usable);
        if (i == 4 && bottom == 100 && rate == 300) {
            urgent_close(); /* Rapid, still above the critical band. */
            return;
        }
        assert(!guard_close_pending && !guard.closed && !guard.urgent);
        assert(guard.stopping == (usable <= 128));
    }
    assert(guard.direct_free_min == bottom);
}

static int changed(void)
{
    if (IS("fast-300")) load(300, 300);
    else if (IS("fast-200")) load(200, 300);
    else if (IS("fast-140")) load(140, 300);
    else if (IS("fast-100")) load(100, 300);
    else if (IS("slow-100")) load(100, 40);
    else if (IS("helpers")) {
        assert(!getenv(PW_CHILDREN_ENV) && !getenv("PW_GUARD_PIECES"));
        assert(!set_env("PW_GUARD_PIECES", "0+children"));
        assert(!guard_pieces && !strcmp(getenv(PW_CHILDREN_ENV), "1") && !getenv("PW_GUARD_PIECES"));
        assert(!set_env(PW_CHILDREN_ENV, "0") && !set_env("PW_GUARD_PIECES", "0+children"));
        assert(!strcmp(getenv(PW_CHILDREN_ENV), "0"));
        geometry(64, 768);
        for (unsigned i = 0; i <= 10; ++i) tick(i);
        assert(guard.closed && !guard.urgent);
    } else if (IS("deathloop") || IS("remedy")) {
        deathloop_samples = IS("deathloop");
        flexible = 316;
        for (unsigned i = 0; i <= 60; ++i) {
            /* Largest and shares from the trace. Aligned totals are hypotheses. */
            wine_kib = i < 30 ? 3765552 : 3819952;
            prx_kib = i < 30 ? 8082816 : 8124864;
            if (i < 30) geometry(378, 650); else geometry(356, 620);
            tick(i);
            assert(!guard.warnings && !guard.stopping);
            if (!i) assert(strstr(pool, "usable_mib=650 largest_mib=378 ranges=2 wine_kib=3765552 prx_kib=8082816"));
        }
        assert(reports == 3 && detail == 3 * (unsigned)deathloop_samples);
        assert(strstr(pool, "usable_mib=620 largest_mib=356 ranges=2 wine_kib=3819952 prx_kib=8124864"));
        if (detail) assert(strstr(dl, "heap_kib=49808") && strstr(dl, "split_fail=0"));
    } else if (IS("tavern")) {
        geometry(528, 1024);
        for (unsigned i = 0; i < 180; ++i) tick(i);
        geometry(512, 980);
        tick(180);
        assert(!warnings);
        geometry(64, 768);
        for (unsigned i = 181; i < 200; ++i) tick(i);
        assert(warnings == 1 && !guard.stopping && !guard.closed && guard.direct_free_min == 768);
        assert(strstr(pool, "usable_mib=768 largest_mib=64 ranges=12") && strstr(pool, "verdict=1"));
    } else if (IS("critical")) {
        geometry(64, 64);
        for (unsigned i = 0; i <= 3; ++i) {
            tick(i);
            assert(guard_close_pending == (i == 3));
        }
        urgent_close();
    } else if (IS("low") || IS("contiguous")) {
        if (IS("low")) geometry(64, 128); else geometry(32, 960);
        for (unsigned i = 0; i <= 10; ++i) {
            tick(i);
            assert(guard.stopping && guard_close_pending == (i == 10));
        }
        assert(!guard.urgent && !timeout(5999999999, 1000000000) && timeout(6000000000, 1000000000));
        assert(reports == 2 && strstr(pool, "urgent=0 verdict=2"));
    } else if (IS("logging")) {
        geometry(2048, 3072);
        for (unsigned i = 0; i < 60; ++i) {
            busy = i >= 30;
            tick(i);
            assert((i % 30 == 0) == (queries > 1));
        }
        assert(reports == 2 && strstr(pool, "usable_mib=3072 largest_mib=2048 ranges=2 wine_kib=-1"));
        flexible = 1;
        for (unsigned i = 60; i <= 70; ++i) tick(i);
        assert(reports == 4 && guard.closed_reason == PW_GUARD_REASON_FLEXIBLE && !guard.urgent);
    } else if (IS("profiles")) {
        geometry(32, 32);
        for (unsigned i = 0; i <= 15; ++i) tick(i);
        assert(!guard.stopping && !guard.closed && !guard.urgent && !warnings);
        assert(!guard.marks.direct_stop && !guard.marks.direct_warn);
    } else return 0;
    return 1;
}
#endif

int main(int argc, char **argv)
{
    assert(argc == 2);
    scenario = argv[1];
    (void)cef_watch;
    (void)cef_leaving;
    cef_budget = IS("beam") || IS("beam-off");
    unsetenv("PW_GUARD_PIECES");
    unsetenv(PW_CHILDREN_ENV);
    if (!IS("tavern")) assert(!set_env("PW_GUARD_PIECES", IS("off") || strstr(scenario, "-off") ? "0" : "1"));
    PwGameProfile profile = {0};
    guard_start(IS("profiles") ? &profile : NULL);
#if VERSION == 184
    guard_wine = wine;
    if (changed()) return 0;
#endif
    if (IS("tavern-off")) {
        /* t=38533.689 warning to 38545.796 close. The exact transition
         * before the 38537.728 periodic sample is interpolated. */
        for (unsigned i = 0; i <= 192; ++i) {
            if (i < 180) geometry(528, 1024);
            else if (i < 182) geometry(512, 980);
            else geometry(64, 768);
            tick(i);
            assert(queries == 1 && warnings == (i >= 180) && guard_close_pending == (i == 192));
        }
        return 0;
    }
    if (IS("deathloop-off")) {
        flexible = 316;
        for (unsigned i = 0; i <= 34; ++i) {
            if (!i) geometry(378, 650);
            else if (i == 1) geometry(324, 650);
            else if (i <= 32) geometry(708, 1024);
            else geometry(356, 620);
            tick(i);
            assert(queries == 1 && warnings == (i >= 33 ? 2u : 1u) && !guard_close_pending);
        }
        return 0;
    }
    if (cef_budget) {
        for (unsigned i = 0; i < 65; i++) {
            flags = i != 15;
            cost = i == 16 ? 80000 : 0;
            if (i < 4) geometry(24, 2048);
            else if (i < 14) geometry(64, 128);
            else if (i < 20) geometry(24, 1024);
            else if (i < 25) geometry(800, 1400);
            else if (i < 52) geometry(3000, 6000);
            else geometry(16, 64);
            tick(i);
            if (!i) assert(guard_last.direct_free_mib == 2048 && !warnings);
            if (i == 16) assert(guard_last.direct_free_mib > 24 && guard_last.direct_free_mib < 1024);
            assert(guard_close_pending == (i >= 62));
        }
        return 0;
    }

    flags = !IS("no-bit");
    cost = IS("slow") ? 80000 : 0;
    if (IS("truncated")) geometry(4, 2400);
    else geometry(64, 1280);
    for (unsigned i = 0; i <= 10; ++i) {
        tick(i);
        assert(guard_close_pending == (!IS("unknown") && i == 10));
        if (IS("off") || IS("unknown") || IS("no-bit") || IS("old") || IS("missing")) assert(queries == 1);
        assert(queries <= PW_POOL_CALLS + 1);
    }
#if VERSION == 184
    assert(!guard.urgent && strstr(pool, "ranges=-1"));
    assert(strstr(pool, IS("unknown") ? "usable_mib=-1 largest_mib=-1" :
                        IS("truncated") ? "usable_mib=4 largest_mib=4" : "usable_mib=64 largest_mib=64"));
    if (IS("slow") || IS("truncated")) assert(strstr(pool, "status=1"));
    if (IS("failed")) assert(strstr(pool, "status=2"));
    if (IS("moved")) assert(strstr(pool, "status=3"));
    if (IS("old") || IS("no-bit") || IS("missing")) assert(strstr(pool, "status=5"));
    if (IS("off")) assert(strstr(pool, "status=6"));
#endif
    return 0;
}
