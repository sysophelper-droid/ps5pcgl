/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Compile with the CS and pool functions from the applied Mesa patch. */
#include <assert.h>
#include <pthread.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>

uint64_t pw_dl_live[DL_FIELDS];
struct ac_cmdbuf {uint32_t cdw, max_dw, reserved_dw, *buf; bool context_roll;};
struct radv_ps5_winsys {bool pool_cs;};
enum amd_ip_type {GFX, COMPUTE};
typedef enum {VK_SUCCESS, VK_ERROR_OUT_OF_HOST_MEMORY} VkResult;
#define radeon_winsys radv_ps5_winsys
#define radv_ps5_winsys(rws) (rws)
#define MIN2(a,b) ((a)<(b)?(a):(b))
#define MAX2(a,b) ((a)>(b)?(a):(b))
#define ARRAY_SIZE(x) (sizeof(x)/sizeof((x)[0]))
#define simple_mtx_t pthread_mutex_t
#define SIMPLE_MTX_INITIALIZER PTHREAD_MUTEX_INITIALIZER
#define simple_mtx_lock pthread_mutex_lock
#define simple_mtx_unlock pthread_mutex_unlock

/* chunk */
struct util_dynarray {struct radv_ps5_cs_chunk v[16]; unsigned n;};
#define util_dynarray_init(a,ctx) ((a)->n=0)
#define util_dynarray_grow(a,T,nr) (no_slot ? NULL : &(a)->v[(a)->n++])
#define util_dynarray_foreach(a,T,p) for(T *p=(a)->v;p<(a)->v+(a)->n;p++)
#define util_dynarray_clear(a) ((a)->n=0)
#define util_dynarray_pop(a,T) ((a)->v[--(a)->n])
#define util_dynarray_fini(a) assert(!(a)->n)
typedef unsigned VkCommandPoolTrimFlags;
struct vk_command_pool {unsigned trims;};
#define destroy_free_command_buffers(pool) ((pool)->trims++, (void)flags)
static int no_slot, no_map, no_unmap;
static size_t refuse_at = SIZE_MAX;
static size_t mapped;

void *ps5p_heap_map(size_t size)
{
    assert(size && !(size % 65536));
    if (no_map)
        return (void *)-1;
    void *p = malloc(size);
    assert(p);
    __atomic_fetch_add(&mapped, size, __ATOMIC_RELAXED);
    return p;
}

int ps5p_heap_unmap(void *p, size_t size)
{
    if (no_unmap)
        return -1;
    __atomic_fetch_sub(&mapped, size, __ATOMIC_RELAXED);
    free(p);
    return 0;
}

#define malloc(n) ((n) >= refuse_at ? NULL : malloc(n))
/* implementation */
#undef malloc

#define COUNTER(x) pw_dl_get(DL_##x)
#define FIRST RADV_PS5_CS_INITIAL_DW
#define MAX_DW RADV_PS5_CS_MAX_CHUNK_DW
static struct radv_ps5_winsys ws = {.pool_cs = true};

static void finish(void)
{
    pw_dl_cs_trim(1);
    assert(!mapped && !COUNTER(CS_MAPPED) && !COUNTER(CS_BUSY));
    assert(!COUNTER(CS) && !COUNTER(STREAMS) && !COUNTER(RECENT) && !COUNTER(RECORDED));
    memset(pw_dl_live, 0, sizeof(pw_dl_live));
}

static void control(void)
{
    struct radv_ps5_winsys old = {0};
    refuse_at = 0;
    assert(!radv_ps5_cs_create(NULL, GFX, false) && !COUNTER(CS));
    refuse_at = SIZE_MAX;
    struct ac_cmdbuf *cs = radv_ps5_cs_create_pooled(&old, GFX, false);
    assert(cs && COUNTER(CS) == 81920 && COUNTER(STREAMS) == 1);
    radv_ps5_cs_grow(cs, 1);
    radv_ps5_cs_grow(cs, 1);
    assert(COUNTER(CS) == 7 * 81920);
    refuse_at = 0;
    radv_ps5_cs_grow(cs, 1);
    assert(COUNTER(CS) == 7 * 81920 && radv_ps5_cs(cs)->status == VK_ERROR_OUT_OF_HOST_MEMORY);
    radv_ps5_cs_reset(cs);
    radv_ps5_cs_reset(cs);
    assert(COUNTER(CS) == 4 * 81920);
    radv_ps5_cs_destroy(cs);
    refuse_at = SIZE_MAX;
    cs = radv_ps5_cs_create(&ws, COMPUTE, false); /* no Begin on internal streams */
    radv_ps5_cs_reset(cs);
    assert(cs->buf && !mapped);
    radv_ps5_cs_destroy(cs);
    finish();
}

static void record(struct ac_cmdbuf *cs, unsigned dw)
{
    assert(radv_ps5_cs_begin(cs) && cs->buf && cs->max_dw >= dw);
    cs->cdw = cs->reserved_dw = dw;
    assert(radv_ps5_cs_finalize(cs) == VK_SUCCESS);
    radv_ps5_cs_reset(cs);
    assert(!cs->buf && !cs->cdw && !cs->reserved_dw && !cs->max_dw);
}

static void reuse(void)
{
    struct ac_cmdbuf *cs = radv_ps5_cs_create_pooled(&ws, GFX, false);
    struct radv_ps5_cs *s = radv_ps5_cs(cs);
    assert(!cs->buf && radv_ps5_cs_begin(cs));
    for (unsigned i = 0; i < 4; i++) {
        cs->cdw = cs->reserved_dw = cs->max_dw;
        radv_ps5_cs_grow(cs, 1);
    }
    assert(cs->max_dw == MAX_DW && radv_ps5_cs_split_due(cs) == false);
    cs->cdw = cs->reserved_dw = MAX_DW;
    assert(radv_ps5_cs_split_due(cs));
    assert(!radv_ps5_cs_finalize(cs));
    assert(COUNTER(RECENT) == (15 * FIRST + MAX_DW) * 4);
    assert(COUNTER(RECORDED) == COUNTER(RECENT));
    radv_ps5_cs_reset(cs);
    assert(!COUNTER(CS) && !COUNTER(CS_BUSY) && !COUNTER(RECORDED) && s->next_dw == MAX_DW);
    for (unsigned i = 0; i < 7; i++)
        record(cs, 123);
    record(cs, MAX_DW); /* a big recording breaks the streak */
    for (unsigned i = 0; i < 7; i++) {
        record(cs, 123);
        radv_ps5_cs_reset(cs);
    }
    assert(!COUNTER(SHRINKS) && COUNTER(RECENT) == 492);
    record(cs, 123);
    assert(COUNTER(SHRINKS) == 1 && s->next_dw == FIRST);
    assert(COUNTER(RESETS) == 17);
    uint64_t maps = COUNTER(CS_MAPS);
    for (unsigned i = 0; i < 1000; i++)
        record(cs, FIRST);
    assert(COUNTER(CS_MAPS) == maps && !COUNTER(CS_MISSES));
    assert(!pw_dl_cs_trim(0)); /* age, then at most two per sample */
    assert(pw_dl_cs_trim(0) == 2 * DL_CS_SLAB_DW * 4);
    no_unmap = 1;
    assert(!pw_dl_cs_trim(1) && COUNTER(CS_REFUSED) == 3 && mapped == COUNTER(CS_MAPPED));
    no_unmap = 0;
    struct vk_command_pool pool = {0};
    vk_command_pool_trim(&pool, 0);
    assert(pool.trims == 1 && !mapped && COUNTER(CS_RETURNED) == (6u << 20));
    radv_ps5_cs_destroy(cs);
    finish();
}

static void failure(void)
{
    struct ac_cmdbuf *cs = radv_ps5_cs_create_pooled(&ws, GFX, false);
    struct radv_ps5_cs *s = radv_ps5_cs(cs);
    no_map = 1;
    refuse_at = 0;
    assert(!radv_ps5_cs_begin(cs) && !cs->buf && !COUNTER(CS));
    radv_ps5_cs_reset(cs);
    no_map = 0;
    assert(radv_ps5_cs_begin(cs));
    uint32_t *original = cs->buf;
    no_map = 1;
    radv_ps5_cs_grow(cs, 1);
    assert(s->status == VK_ERROR_OUT_OF_HOST_MEMORY && !s->chunks.n && cs->buf == original);
    assert(COUNTER(CS_BUSY) == FIRST * 4);
    radv_ps5_cs_reset(cs);
    assert(!pw_dl_cs_trim(0));
    assert(radv_ps5_cs_begin(cs) && cs->buf == original);
    no_slot = 1;
    radv_ps5_cs_grow(cs, 1);
    assert(s->status == VK_ERROR_OUT_OF_HOST_MEMORY && cs->buf == original);
    no_slot = 0;
    radv_ps5_cs_reset(cs);
    pw_dl_cs_trim(1);
    s->next_dw = MAX_DW;
    refuse_at = FIRST * 4 + 1;
    assert(radv_ps5_cs_begin(cs) && cs->max_dw == FIRST && !s->slab);
    no_map = 0;
    refuse_at = SIZE_MAX;
    radv_ps5_cs_grow(cs, MAX_DW + 7);
    assert(!s->slab && cs->max_dw >= MAX_DW + 7);
    radv_ps5_cs_destroy(cs);
    finish();
}

static void secondary(void)
{
    struct ac_cmdbuf *a = radv_ps5_cs_create_pooled(&ws, GFX, false);
    struct ac_cmdbuf *b = radv_ps5_cs_create_pooled(&ws, GFX, true);
    assert(radv_ps5_cs_begin(a) && radv_ps5_cs_begin(b));
    assert(a->buf != b->buf && radv_ps5_cs(a)->slab == radv_ps5_cs(b)->slab);
    b->buf[0] = 123;
    b->cdw = b->reserved_dw = 1;
    radv_ps5_cs_split(b);
    b->buf[0] = 456;
    b->cdw = b->reserved_dw = 1;
    radv_ps5_cs_execute_secondary(a, b, false);
    radv_ps5_cs_reset(b);
    assert(!pw_dl_cs_trim(1)); /* both slabs still live in a */
    assert(radv_ps5_cs(a)->chunks.v[0].words[0] == 123 && a->buf[0] == 456);
    assert(radv_ps5_cs(a)->buf_starts_submission && radv_ps5_cs_words(radv_ps5_cs(a)) == 2);
    assert(!radv_ps5_cs_finalize(a) && COUNTER(RECORDED) == 8);
    radv_ps5_cs_destroy(a);
    radv_ps5_cs_destroy(b);
    finish();
}

static void peak(void)
{
    struct ac_cmdbuf *cmds[385];
    for (unsigned i = 0; i < ARRAY_SIZE(cmds); i++) {
        cmds[i] = radv_ps5_cs_create_pooled(&ws, GFX, false);
        assert(radv_ps5_cs_begin(cmds[i]));
        cmds[i]->buf[0] = i;
    }
    assert(mapped == 30u << 20 && COUNTER(CS_MISSES) == 1);
    assert(!pw_dl_cs_trim(1));
    for (unsigned i = 0; i < ARRAY_SIZE(cmds); i++) {
        assert(cmds[i]->buf[0] == i);
        radv_ps5_cs_reset(cmds[i]);
    }
    assert(!COUNTER(CS) && COUNTER(STREAMS) == ARRAY_SIZE(cmds));
    assert(pw_dl_cs_trim(1) == 30u << 20 && !mapped);
    for (unsigned i = 0; i < ARRAY_SIZE(cmds); i++)
        radv_ps5_cs_destroy(cmds[i]);
    finish();
}

static void *worker(void *arg)
{
    struct ac_cmdbuf *cs = radv_ps5_cs_create_pooled(&ws, COMPUTE, false);
    for (unsigned i = 0; i < 1000; i++) {
        assert(radv_ps5_cs_begin(cs));
        cs->buf[0] = (uintptr_t)arg;
        if (!(i % 31))
            pw_dl_cs_trim(1);
        assert(cs->buf[0] == (uintptr_t)arg);
        radv_ps5_cs_reset(cs);
    }
    radv_ps5_cs_destroy(cs);
    return NULL;
}

int main(void)
{
    control();
    reuse();
    failure();
    secondary();
    peak();
    pthread_t threads[6];
    for (unsigned i = 0; i < ARRAY_SIZE(threads); i++)
        assert(!pthread_create(&threads[i], NULL, worker, (void *)(uintptr_t)i));
    for (unsigned i = 0; i < ARRAY_SIZE(threads); i++)
        assert(!pthread_join(threads[i], NULL));
    assert(COUNTER(RESETS) == 6000);
    finish();
}
