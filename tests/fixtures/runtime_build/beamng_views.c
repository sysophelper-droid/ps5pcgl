/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Replay the Wine address tree callbacks. An occupied-slot table stands
 * in for the rb tree. Duplicate inserts have Wine's negative return. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define __PROSPERO__ 1
typedef uint64_t ULONG64;
struct file_view { unsigned base, size, entry; };
static unsigned views_tree[8];
static int wine_rb_put(unsigned (*tree)[8], unsigned base, unsigned *slot)
{
    assert(base < 8);
    if ((*tree)[base]) return -1;
    *slot = base;
    (*tree)[base] = 1;
    return 0;
}
static void wine_rb_remove(unsigned (*tree)[8], const unsigned *slot)
{
    assert(*slot < 8 && (*tree)[*slot]);
    (*tree)[*slot] = 0;
}
#define mmap_is_in_reserved_area(a,b) 0
#define free_ranges_insert_view(v) ((void)0)
#define free_ranges_remove_view(v) ((void)0)
#include "views.h"

static unsigned snapshot(uint64_t *v, unsigned n)
{
    assert(n <= VM_STAT_COUNT);
    for (unsigned i = 0; i < n; ++i) v[i] = __atomic_load_n(&vm_stats[i], __ATOMIC_RELAXED);
    return VM_STAT_COUNT;
}
static unsigned legacy(uint64_t *v, unsigned n)
{
    assert(n >= 2);
    v[0] = 106322;
    v[1] = 6;
    return 12;
}
static void check(unsigned expected)
{
    unsigned count = 0;
    for (unsigned i = 0; i < 8; ++i) count += views_tree[i];
    assert(count == expected && vm_stats[VM_STAT_LIVE_VIEWS] == count);
}
int main(void)
{
    assert(VM_STAT_LIVE_VIEWS == 12 && VM_STAT_COUNT == 13);
    assert(pw_children_mapping_estimate(NULL) == UINT64_MAX);
    assert(pw_children_mapping_estimate(legacy) == 106316);
    struct file_view left = {1, 4, 0}, right = {4, 1, 0}, duplicate = {1, 4, 0};
    register_view(&left);
    register_view(&duplicate);
    check(1);
    /* At the first Rally refusal the old heuristic produced 106316 for
     * the title alone. Keep the same call counts with a single live view. */
    vm_stat_add(VM_STAT_MMAP, 106322);
    vm_stat_add(VM_STAT_MUNMAP, 6);
    assert(pw_children_mapping_estimate(snapshot) == 106316);
    check(1);
    for (unsigned i = 0; i < 100000; ++i) {
        unregister_view(&left);
        left.size = 2;
        register_view(&left);
        register_view(&right);
        check(2);
        vm_stat_add(VM_STAT_MMAP, 2);
        vm_stat_add(VM_STAT_FIXED_FAILED, 1);
        unregister_view(&right);
        unregister_view(&left);
        left.size = 4;
        register_view(&left);
        check(1);
    }
    unregister_view(&left);
    check(0);
    assert(pw_children_mapping_estimate(snapshot) == 306316);
    puts("BeamNG views: ok");
}
