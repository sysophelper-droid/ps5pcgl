/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Run Wine's actual PS5 fault, decommit and protection-cache paths over four
 * guest pages per host page. The fake host records access independently of
 * what the fault handler returns. No signals or real remaps are required. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/mman.h>
#undef __APPLE__
#define __PROSPERO__ 1
typedef unsigned char BYTE;
typedef uintptr_t ULONG_PTR;
typedef int NTSTATUS;
enum {
    page_size = 4096,
    host_page_size = 16384,
    host_page_mask = 16383,
    page_mask = 4095,
    STATUS_SUCCESS = 0,
    STATUS_ACCESS_DENIED,
    STATUS_ACCESS_VIOLATION,
    STATUS_GUARD_PAGE_VIOLATION,
    STATUS_IN_PAGE_ERROR,
    STATUS_EXECUTABLE_MEMORY_WRITE,
    EXCEPTION_WRITE_FAULT,
    EXCEPTION_EXECUTE_FAULT,
    VPROT_GUARD = 16,
    VPROT_COMMITTED = 32,
    VPROT_WRITEWATCH = 64,
    HOST_PROT_KNOWN = 128
};
#define ROUND_ADDR(a, m) ((char *)((uintptr_t)(a) & ~(uintptr_t)(m)))
#define ROUND_SIZE(a, b, m) (((uintptr_t)(b) + (m)) & ~(uintptr_t)(m))
struct file_view {
    size_t size;
};
struct thread_stack_info {
    int unused;
};
struct thread_data {
    int allow_writes;
    char *subpage_step;
};
typedef struct {
    uintptr_t ExceptionInformation[3];
    int NumberParameters, ExceptionCode;
} EXCEPTION_RECORD;
static _Alignas(16384) char region[3 * host_page_size];
static int write_watch, whole, neighbor, fail_map, fail_protect, committed, cache, host, attempts, edges;
static BYTE guest;
static int enable_write_exceptions;
static unsigned failed[3];
#define vm_stat_add(stat, value) note(#stat)
static void note(const char *s)
{
    if (!__builtin_strcmp(s, "VM_STAT_FIXED_FAILED"))
        failed[0]++;
    if (!__builtin_strcmp(s, "VM_STAT_DECOMMIT_FAILED"))
        failed[1]++;
    if (!__builtin_strcmp(s, "VM_STAT_RETRY_FAILED"))
        failed[2]++;
}
#define host_prot_record(a, n, val) (cache = (val))
#define host_prot_unchanged(a, n, val) (cache == ((val) | HOST_PROT_KNOWN))
static void *host_mmap(void *a, size_t n, int prot, int flags, int fd, off_t off)
{
    (void)n;
    (void)flags;
    (void)fd;
    (void)off;
    host = prot;
    return fail_map ? MAP_FAILED : a;
}
static int host_mprotect(void *a, size_t n, int prot)
{
    (void)a;
    (void)n;
    attempts++;
    if (fail_protect)
        return -1;
    host = prot;
    return 0;
}
#include "mapping.h"
#define mutex_lock(m) ((void)0)
#define mutex_unlock(m) ((void)0)
#define fault_top_note(...) ((void)0)
#define get_page_vprot(a) (guest)
#define get_host_page_vprot(a) (guest)
#define is_inside_signal_stack(d, s) ((void)(s), 0)
#define is_inside_thread_stack(d, p, t) ((void)(t), 0)
#define grow_thread_stack(...) STATUS_ACCESS_VIOLATION
#define grow_thread_stack_to(...) STATUS_ACCESS_VIOLATION
#define is_stack_reserve(...) 0
#define is_vprot_exec_write(v) 0
#define is_write_watch_range(...) write_watch
#define subpage_whole(p) whole
#define subpage_hot(p, w, r) ((void)(r), 0)
#define get_unix_prot(v)                                                                                     \
    (((v) & VPROT_COMMITTED) ? ((v) & (PROT_READ | (((v) & VPROT_WRITEWATCH) ? 0 : PROT_WRITE))) : 0)
#define get_host_page_unix_prot(...) (neighbor ? PROT_READ : get_unix_prot(guest))
#define mprotect_exec counted_mprotect
#define kernel_writewatch_register_range(...) ((void)0)
#define anon_mmap_fixed(a, n, p, f) counted_mmap(a, n, p, MAP_FIXED | (f), -1, 0)
static int mprotect_range(char *p, size_t n, int set, int clear)
{
    if (n < host_page_size) {
        edges++;
        return 0;
    }
    return counted_mprotect(p, n, neighbor ? PROT_READ : get_unix_prot((guest & ~clear) | set));
}
static int clear_committed_pages(char *a, char *b)
{
    (void)a;
    (void)b;
    return 0;
}
static void set_page_vprot_bits(char *a, size_t n, int set, int clear)
{
    (void)set;
    if (clear == VPROT_COMMITTED) {
#ifdef BASELINE
        assert(a == region + page_size && n == sizeof(region) - 2 * page_size);
#else
        if (fail_map) assert(a == region + host_page_size && n == host_page_size);
        else assert(a == region && n == sizeof(region));
#endif
        committed = 0;
    }
    guest &= ~clear;
}
#include "fault.h"
static int retry(struct thread_data *t)
{
    EXCEPTION_RECORD r = {.ExceptionInformation = {EXCEPTION_WRITE_FAULT, (uintptr_t)region}};
    int result = virtual_handle_fault(t, &r, NULL);
    assert(result == r.ExceptionCode);
    return result;
}
int main(void)
{
    struct thread_data t = {0};
    struct file_view view = {sizeof(region)};
    int rw = PROT_READ | PROT_WRITE;
    guest = VPROT_COMMITTED | rw | VPROT_WRITEWATCH;
    /* Write Watch covers the entire view. An adjacent read-only page
     * still denies writes to the host page after the first fault. */
    write_watch = neighbor = 1;
    host = PROT_READ;
    unsigned repeats = 0;
    while (repeats < 10000 && !(host & PROT_WRITE) && retry(&t) == STATUS_SUCCESS)
        repeats++;
    printf("retries=%u writable=%d\n", repeats, !!(host & PROT_WRITE));
#ifdef BASELINE
    assert(repeats == 10000 && !(host & PROT_WRITE));
#else
    assert(repeats == 1 && t.subpage_step == region && host == rw);
#endif
    t.subpage_step = NULL;
    neighbor = write_watch = 0;
    committed = fail_map = 1;
    cache = HOST_PROT_KNOWN | rw;
    guest = VPROT_COMMITTED | rw;
    int rc = decommit_pages(&view, region + page_size, sizeof(region) - 2 * page_size);
    printf("decommit=%d committed=%d\n", rc, committed);
#ifdef BASELINE
    assert(!rc && !committed);
#else
    assert(rc == STATUS_ACCESS_DENIED && !committed && !(guest & VPROT_COMMITTED) && !cache && edges == 2);
    assert(failed[0] == 1 && failed[1] == 1);
    /* A fresh commit must reach the host after the hole. */
    fail_map = 0;
    assert(anon_mmap_fixed(region + host_page_size, host_page_size, rw, 0) == region + host_page_size);
    committed = 1;
    guest |= VPROT_COMMITTED;
    /* The old cache claimed read/write access. Host refusal must win
     * even after the watch bit was cleared by an earlier attempt. */
    fail_protect = whole = 1;
    cache = HOST_PROT_KNOWN | rw;
    attempts = 0;
    assert(retry(&t) == STATUS_ACCESS_VIOLATION && attempts == 1 && !cache);
    whole = 0;
    write_watch = 1;
    guest |= VPROT_WRITEWATCH;
    assert(retry(&t) == STATUS_ACCESS_VIOLATION);
    assert(guest & VPROT_WRITEWATCH);
    assert(retry(&t) == STATUS_ACCESS_VIOLATION && failed[2] == 3);
    assert(guest & VPROT_WRITEWATCH);
    fail_protect = 0;
    assert(!retry(&t) && host == rw && !(guest & VPROT_WRITEWATCH));
    assert(!counted_mprotect(region, host_page_size, rw) && attempts == 4);
    guest = VPROT_COMMITTED | PROT_READ;
    assert(retry(&t) == STATUS_ACCESS_VIOLATION);
    fail_map = 0;
    assert(!decommit_pages(&view, region, 0) && !committed);
#endif
    puts("BeamNG fault: ok");
}
