/* SPDX-License-Identifier: GPL-3.0-or-later
 * Exercise the actual applied native/pw_guard_direct.h and src/pw_memory_guard.c. */
#include <assert.h>

#define M (1ull << 20)
#define U PW_GUARD_UNKNOWN
#define POOL (12288 * M)
static PwFreeRange holes[640];
static unsigned count, calls, fail, move, invalid;
static uint64_t ticks = 1, step;
static uint64_t clock_ns(void) { return ticks; }

static int query(int64_t lo, int64_t hi, size_t align, int64_t *at, size_t *bytes)
{
    assert(lo >= 0 && lo < hi && (uint64_t)hi <= POOL && align == PW_POOL_PAGE);
    ticks += step;
    if (++calls == fail) return -1;
    *bytes = 0;
    for (unsigned i = 0; i < count; i++) {
        int64_t a = holes[i].lo > lo ? holes[i].lo : lo;
        int64_t b = holes[i].hi < hi ? holes[i].hi : hi;
        if (b > a && (size_t)(b - a) > *bytes) { *at = a; *bytes = b - a; }
    }
    if (calls == invalid) { *at = hi; *bytes = 1; }
    if (move && !lo && hi == (int64_t)POOL) *at += PW_POOL_PAGE;
    return *bytes ? 0 : (int)0x8002000c;
}

static PwDirectPool walk(void)
{
    int64_t at;
    size_t bytes;
    calls = 0;
    assert(!query(0, POOL, PW_POOL_PAGE, &at, &bytes));
    unsigned moved = move;
    if (moved) at -= PW_POOL_PAGE;
    calls = 0;
    PwDirectPool p = pw_guard_walk(query, POOL, at, bytes, clock_ns);
    assert(calls == p.calls && calls <= PW_POOL_CALLS);
    return p;
}

static void geometry(void)
{
    for (count = 1; count <= 200; count++) {
        uint64_t expected = 0;
        unsigned useful = 0;
        for (unsigned i = 0; i < count; ++i) {
            uint64_t lo = i * 32 * M + (i % 5) * PW_POOL_PAGE, hi = lo + (1 + i % 19) * M;
            holes[i] = (PwFreeRange){lo, hi};
            uint64_t first = (lo + 2*M - 1) & ~(2*M - 1);
            if (hi >= first + 2*M) { expected += (hi - first) & ~(2*M - 1); ++useful; }
        }
        PwDirectPool p = walk();
        assert(!p.status && p.pieces == expected && p.holes == useful && calls <= 2 * count + 1);
    }
    /* Reject even a late error after hundreds of MiB were seen. */
    count = 200;
    fail = 100;
    PwDirectPool p = walk();
    assert(p.pieces && p.status == PW_POOL_ERROR);
    fail = 0;
    invalid = 30;
    assert(walk().status == PW_POOL_MOVED);
    invalid = 0;
    move = 1;
    assert(walk().status == PW_POOL_MOVED);
    move = 0;
    step = PW_POOL_NS / 20;
    assert(walk().status == PW_POOL_BUDGET && calls == 20);
    count = 1;
    step = PW_POOL_NS; /* includes the last root validation */
    assert(walk().status == PW_POOL_BUDGET && calls == 1);
    step = 0;
    count = 600;
    for (unsigned i = 0; i < count; i++) holes[i] = (PwFreeRange){i*8*M, i*8*M + 4*M};
    p = walk();
    assert(p.status == PW_POOL_BUDGET && p.pieces >= 512*M);
    assert(pw_guard_walk(NULL, POOL, 0, M, clock_ns).status == PW_POOL_ERROR);
    assert(pw_guard_walk(query, POOL, -1, M, clock_ns).status == PW_POOL_MOVED);
    assert(pw_guard_walk(query, POOL, 0, M, NULL).status == PW_POOL_ERROR);
}

static PwGuardVerdict sample(PwGuard *g, uint64_t ms, uint32_t usable, uint32_t largest)
{
    PwGuardSample s = {ms, U, usable, U, ms};
    PwGuardReason reason;
    PwGuardVerdict v = pw_guard_sample_ranges(g, &s, largest, &reason);
    assert(v == PW_GUARD_FINE || reason == PW_GUARD_REASON_DIRECT);
    return v;
}

static unsigned pick(unsigned limit)
{
    static uint32_t state = 0x1840046;
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state % limit;
}

/* Compare first closes, including changes in the priority of simultaneous
 * stops. The .46 guard sees L, while 0184 gets the complete pair U >= L. */
static void compare_46(void)
{
    const unsigned bands[] = {16, 32, 34, 64, 66, 100, 128, 130, 140, 200, 300, 512, 768, 1024};
    unsigned earlier = 0, later = 0, ordinary = 0;
    for (unsigned trial = 0; trial < 20000; ++trial) {
        PwGuard old, current;
        PwGuardMarks m;
        pw_guard_marks_default(pick(2) ? PW_GUARD_MODEL_PRO : PW_GUARD_MODEL_PS5, &m);
        assert(m.direct_stop == 128 && m.stop_after_ms == 10000);
        if (!pick(4)) m.no_frame_ms = 12000;
        pw_guard_init(&old, &m);
        pw_guard_init(&current, &m);
        PwGuardSample s = {0, 700, 1024, 64, 0};
        uint32_t largest = 1024;
        for (unsigned i = 0; i < 60 && !current.closed; ++i) {
            s.now_ms += !pick(40) ? 6000 : 1000 + pick(101);
            if (!i || !pick(3)) {
                s.direct_free_mib = pick(2) ? bands[pick(sizeof(bands) / sizeof(*bands))] : 2 + 2 * pick(512);
                largest = 2 + 2 * pick(s.direct_free_mib / 2);
            }
            if (!pick(12)) s.resident_mib = pick(3) ? 700 : 950;
            if (!pick(9)) s.flexible_free_mib = pick(2) ? 64 : 4;
            if (pick(4) && (trial % 8)) ++s.frames;
            PwGuardSample original = s;
            original.direct_free_mib = largest;
            pw_guard_sample46(&old, &original, NULL); /* old.closed stays set after its first close */
            PwGuardVerdict v = pw_guard_sample_ranges(&current, &s, largest, NULL);
            assert((v == PW_GUARD_CLOSE) == current.closed);
            if (v == PW_GUARD_CLOSE && !old.closed) {
                assert(s.direct_free_mib <= 128 && current.urgent);
                ++earlier;
            }
            if (current.urgent)
                assert(current.closed_reason == PW_GUARD_REASON_DIRECT && s.direct_free_mib <= 128);
            later += old.closed && !current.closed;
            ordinary += current.closed && !current.urgent;
        }
    }
    assert(earlier && later && ordinary);
}

static void flexible_priority(const PwGuardMarks *m)
{
    /* With U ample and flexible low throughout, crossing L = 128 in
     * either direction changes .46's selected pool five seconds in. */
    for (int down = 0; down < 2; ++down) {
        PwGuard g;
        pw_guard_init(&g, m);
        for (unsigned i = 0; i <= 15; ++i) {
            PwGuardSample s = {i*1000, 700, 768, 4, i};
            pw_guard_sample_ranges(&g, &s, (i >= 5) == down ? 128 : 130, NULL);
            assert(g.closed == (i == 15) && !g.urgent);
        }
        assert(g.closed_reason == PW_GUARD_REASON_FLEXIBLE);
    }
}

static void critical_hold(const PwGuardMarks *m)
{
    for (unsigned reset = 0; reset < 4; ++reset) {
        PwGuard g;
        pw_guard_init(&g, m);
        assert(sample(&g, 0, 64, 64) == PW_GUARD_WARN);
        assert(!sample(&g, 1000, 64, 64));
        assert(!sample(&g, 2000, 64, 64));
        if (reset == 0) assert(!sample(&g, 3000, 65, 65)); /* recovery */
        if (reset == 1) assert(!sample(&g, 3000, 64, U));  /* fallback */
        if (reset == 2) assert(!sample(&g, 3000, U, U));   /* no reading */
        /* Otherwise miss a tick, without a full suspension. */
        assert(!sample(&g, 4001, 64, 64));
        assert(!sample(&g, 5001, 32, 32));
        assert(!sample(&g, 7000, 16, 16) && !g.urgent);
        assert(sample(&g, 7001, 16, 16) == PW_GUARD_CLOSE && g.urgent);
    }
}

static void rapid_limits(const PwGuardMarks *m)
{
    const struct { unsigned first, middle, last; int urgent; } cases[] = {
        {448, 348, 128, 1}, /* uneven declines, exactly 160 MiB/s at the stop */
        {450, 350, 130, 0}, /* same rate just above the stop */
        {446, 286, 128, 0}, /* only 159 MiB/s */
        {512, 450, 128, 0}, /* first drop too small */
        {512, 190, 128, 0}, /* second drop too small */
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        PwGuard g;
        pw_guard_init(&g, m);
        assert(sample(&g, 0, cases[i].first, 128) == PW_GUARD_WARN);
        assert(!sample(&g, 1000, cases[i].middle, 128));
        PwGuardVerdict v = sample(&g, 2000, cases[i].last, 128);
        assert(v == (cases[i].urgent ? PW_GUARD_CLOSE : PW_GUARD_FINE) && g.urgent == cases[i].urgent);
    }
}

int main(void)
{
    geometry();
    compare_46();
    PwGuard g;
    PwGuardMarks m;
    pw_guard_marks_default(PW_GUARD_MODEL_PRO, &m);
    flexible_priority(&m);
    critical_hold(&m);
    rapid_limits(&m);
    assert(!pw_guard_needs_walk(&m, U) && !pw_guard_needs_walk(&m, 1025));
    assert(pw_guard_needs_walk(&m, 1024));
    pw_guard_init(&g, &m);
    assert(sample(&g, 0, 650, 378) == PW_GUARD_FINE);
    assert(sample(&g, 1000, 620, 356) == PW_GUARD_FINE);
    assert(sample(&g, 2000, 2048, 256) == PW_GUARD_WARN);
    for (unsigned i = 3; i <= 40; ++i) assert(!sample(&g, i*1000, 2048, 64));
    for (unsigned i = 41; i <= 80; ++i) assert(!sample(&g, i*1000, 2048, 320));
    assert(!sample(&g, 81000, 2048, 256)); /* contiguous hysteresis */
    for (unsigned i = 82; i <= 112; ++i) assert(!sample(&g, i*1000, 2048, 321));
    assert(sample(&g, 113000, 512, 321) == PW_GUARD_WARN);
    for (unsigned i = 114; i <= 124; ++i) assert(!sample(&g, i*1000, 1024, 33) && !g.stopping);
    for (unsigned i = 125; i <= 134; ++i) assert(!sample(&g, i*1000, 1024, 32) && g.stopping);
    assert(sample(&g, 135000, 1024, 32) == PW_GUARD_CLOSE && !g.urgent);
    pw_guard_init(&g, &m);
    assert(!sample(&g, 0, 1024, 256+2));
    assert(!sample(&g, 1000, 820, 400));
    assert(!sample(&g, 2000, 614, 400));
    assert(sample(&g, 3000, 410, 300) == PW_GUARD_WARN);
    /* At 204 MiB a 1 GiB / 5 s fall could exhaust the pool before
     * the next tick. If that tick does arrive, rapid depletion closes. */
    assert(!sample(&g, 4000, 204, 100) && !g.urgent);
    assert(sample(&g, 5000, 16, 16) == PW_GUARD_CLOSE && g.urgent);
    for (int gap = 0; gap < 2; ++gap) {
        pw_guard_init(&g, &m);
        assert(!sample(&g, 0, 1024, 800));
        assert(!sample(&g, 1000, 810, 700));
        if (!gap) assert(!sample(&g, 2000, 600, U));
        assert(sample(&g, gap ? 7000 : 3000, 100, 100) == PW_GUARD_WARN && !g.urgent);
        assert(!sample(&g, 8000, 100, 100) && !g.closed);
    }
    m.direct_stop = 48;
    pw_guard_init(&g, &m);
    assert(!sample(&g, 0, 800, 700));
    assert(sample(&g, 1000, 400, 400) == PW_GUARD_WARN);
    for (unsigned i = 2; i <= 6; ++i) assert(!sample(&g, i*1000, 64, 64) && !g.stopping);
    for (unsigned i = 7; i <= 9; ++i) assert(!sample(&g, i*1000, 48, 48));
    assert(sample(&g, 10000, 48, 48) == PW_GUARD_CLOSE && g.urgent);
    m.direct_stop = 0;
    pw_guard_init(&g, &m);
    assert(sample(&g, 0, 0, 0) == PW_GUARD_WARN);
    for (unsigned i = 1; i <= 12; ++i) assert(!sample(&g, i*1000, 0, 0) && !g.urgent && !g.stopping);
    m.direct_warn = 1500;
    assert(pw_guard_needs_walk(&m, 1564) && !pw_guard_needs_walk(&m, 1565));
    return 0;
}
