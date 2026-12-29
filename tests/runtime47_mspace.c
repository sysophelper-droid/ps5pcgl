/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Real SDK allocator. Model contiguous VA and whole-mapping returns.
 * Only this test enables dlmalloc's independent locked chunk walk. */
#include <pthread.h>
#include "mspace.c"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#define M ((size_t)1048576)
static char *base;
static size_t mapped, peak, unmaps, attempts;
static size_t lengths[2048];
static int refuse;
void *ps5p_heap_map(size_t size) {
    assert(!(size % 65536));
    size_t i = 0, len = 0;
    for (; i < 2048; i++) {
        if (lengths[i])
            len = 0;
        else if ((len += 65536) == size)
            break;
    }
    if (i == 2048)
        return (void *)-1;
    size_t start = i + 1 - size / 65536;
    for (size_t j = start; j <= i; j++)
        lengths[j] = j == start ? size : 1;
    mapped += size;
    if (mapped > peak)
        peak = mapped;
    return base + start * 65536;
}
int ps5p_heap_unmap(void *p, size_t size) {
    attempts++;
    if (refuse || !size)
        return -1;
    size_t i = ((char *)p - base) / 65536;
    assert(i < 2048 && base + i * 65536 == p);
    for (size_t j = i; j < i + size / 65536; j += lengths[j] / 65536) {
        if (lengths[j] < 65536 || j + lengths[j] / 65536 > i + size / 65536)
            return -1;
    }
    memset(lengths + i, 0, size / 65536 * sizeof(*lengths));
    ++unmaps;
    mapped -= size;
    return 0;
}
static size_t used, avail, ret;
static void check(mstate s, int enable, int trim) {
    assert(pw_dl_heap_sample(enable, trim, &used, &avail, &ret) == 1);
    struct mallinfo info = mspace_mallinfo(s);
    if (used != info.uordblks)
        fprintf(stderr, "u %zu %zu f %zu %zu\n", used, info.uordblks, avail, info.fordblks);
    assert(used == info.uordblks && avail == info.fordblks && used + avail == mapped);
}
static size_t burst(int on) {
    peak = unmaps = attempts = 0;
    mstate s = create_mspace(0, 1);
    check(s, on, 0);
    assert(mapped == 16 * M);
    void *hold = mspace_malloc(s, 15 * M);
    void *tmp[48];
    for (int i = 0; i < 48; i++) {
        tmp[i] = mspace_malloc(s, 900000);
        assert(tmp[i]);
        check(s, on, 0);
    }
    char *tail = mspace_malloc(s, 16384);
    memset(tail, 13, 16384);
    check(s, on, 0);
    for (int i = 0; i < 48; i++) {
        mspace_free(s, tmp[i]);
        check(s, on, 0);
    }
    assert(peak == 64 * M && mapped == (on ? 60 : 64) * M && used >= 15 * M && used < 16 * M);
    size_t calls = attempts;
    refuse = 1;
    for (int j = 0; j < 8; j++) {
        check(s, on, 1);
        assert(!ret);
    }
    assert(attempts == calls + (on ? 8 : 0));
    refuse = 0;
    for (int j = 0; j < 10; j++) {
        size_t was = mapped;
        check(s, on, 1);
        assert(was - mapped == ret && ret <= 4 * M);
    }
    assert(mapped == (on ? 20 : 64) * M && unmaps == (on ? 11 : 0));
    size_t after = mapped;
    for (int i = 0; i < 16384; i++)
        assert(tail[i] == 13);
    mspace_free(s, tail);
    mspace_free(s, hold);
    check(s, on, 0);
    destroy_mspace(s);
    assert(!mapped && !pw_dl_heap_sample(0, 0, &used, &avail, &ret));
    return after;
}
static void pressure(void) {
    mstate s[2];
    void *hold[2], *tail[2];
    for (unsigned i = 0; i < 2; i++) {
        s[i] = create_mspace(0, 1);
        assert(pw_dl_heap_sample(1, 0, &used, &avail, &ret) == i + 1);
        hold[i] = mspace_malloc(s[i], 15 * M);
        void *a = mspace_malloc(s[i], 3 * M);
        void *b = mspace_malloc(s[i], 3 * M);
        tail[i] = mspace_malloc(s[i], 3 * M);
        assert(hold[i] && a && b && tail[i]);
        mspace_free(s[i], a);
        mspace_free(s[i], b);
    }
    assert(mapped == 56 * M);
    (void)ACQUIRE_LOCK(&s[0]->mutex);
    assert(pw_dl_heap_sample(-1, 2, &used, &avail, &ret) == 1 && ret == 4 * M);
    RELEASE_LOCK(&s[0]->mutex);
    assert(pw_dl_heap_sample(-1, 2, &used, &avail, &ret) == 2 && ret == 8 * M);
    assert(used + avail == mapped && mapped == 44 * M);
    assert(pw_dl_heap_sample(0, 0, &used, &avail, &ret) == 2);
    assert(pw_dl_heap_sample(-1, 2, &used, &avail, &ret) == 2 && !ret);
    for (unsigned i = 0; i < 2; i++) {
        mspace_free(s[i], tail[i]);
        mspace_free(s[i], hold[i]);
        destroy_mspace(s[i]);
    }
    assert(!mapped);
}
static void stress(int on) {
    mstate s = create_mspace(0, 1);
    check(s, on, 0);
    uint32_t seed = 12345678;
    unsigned char *ptrs[384] = {0};
    for (int i = 0; i < 16000; i++) {
        seed = 1664525 * seed + 1013904223;
        unsigned k = (seed >> 12) % 384;
        size_t n = (seed % 7 == 0) ? (seed % 380000) + 1 : ((seed >> 19) % 480) + 1;
        if (!ptrs[k]) {
            if (seed & 1)
                ptrs[k] = mspace_calloc(s, 1, n);
            else
                ptrs[k] = mspace_memalign(s, 256, n);
            assert(ptrs[k] && ((uintptr_t)ptrs[k] & (seed & 1 ? 31 : 255)) == 0);
            *ptrs[k] = (unsigned char)k;
        } else if (seed & 2) {
            ptrs[k] = mspace_realloc(s, ptrs[k], n);
            assert(ptrs[k] && *ptrs[k] == (unsigned char)k);
        } else {
            mspace_free(s, ptrs[k]);
            ptrs[k] = NULL;
        }
        if (!(i % 11))
            check(s, on, 1);
    }
    for (int i = 0; i < 384; i++)
        if (ptrs[i])
            mspace_free(s, ptrs[i]);
    check(s, on, 0);
    void *direct = mspace_malloc(s, 33 * M);
    assert(direct);
    check(s, on, 0);
    mspace_free(s, direct);
    check(s, on, 0);
    destroy_mspace(s);
    assert(!mapped);
}
static void *worker(void *arg) {
    void **slot = arg;
    for (int i = 0; i < 1000; i++) {
        void *block = mspace_malloc(slot[0], 2500);
        assert(block);
        mspace_free(slot[0], block);
    }
    mspace_free(slot[0], slot[1]); /* different originating arena */
    return NULL;
}
static void shared(void) {
    mstate s[8];
    pthread_t threads[8];
    void *slots[8][2];
    for (int i = 0; i < 8; i++) {
        s[i] = create_mspace(0, 1);
        assert(s[i]);
        slots[i][0] = s[i];
        slots[(i + 1) % 8][1] = mspace_malloc(s[i], 4096);
    }
    assert(mapped == 128 * M);
    assert(pw_dl_heap_sample(1, 1, &used, &avail, &ret) == 8 && used + avail == mapped);
    size_t before = used;
    (void)ACQUIRE_LOCK(&s[0]->mutex);
    assert(pw_dl_heap_sample(1, 1, &used, &avail, &ret) == 7);
    RELEASE_LOCK(&s[0]->mutex);
    (void)ACQUIRE_LOCK(&dl_lock);
    assert(pw_dl_heap_sample(1, 1, &used, &avail, &ret) == 0);
    RELEASE_LOCK(&dl_lock);
    for (int i = 0; i < 8; i++)
        assert(!pthread_create(&threads[i], NULL, worker, slots[i]));
    for (int i = 0; i < 300; i++)
        pw_dl_heap_sample(1, 1, &used, &avail, &ret);
    for (int i = 0; i < 8; i++)
        assert(!pthread_join(threads[i], NULL));
    assert(pw_dl_heap_sample(1, 1, &used, &avail, &ret) == 8 && used + avail == mapped && used < before);
    for (int i = 0; i < 8; i++)
        destroy_mspace(s[i]);
    assert(!mapped);
}
int main(void) {
    assert(!posix_memalign((void **)&base, 65536, 128 * M));
    size_t control = burst(0);
    assert(burst(1) < control);
    pressure();
    stress(0);
    stress(1);
    shared();
    free(base);
}
