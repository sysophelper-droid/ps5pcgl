/* SPDX-License-Identifier: GPL-3.0-or-later
 * Host driver for the applied fork 0183 and Wine 1322. The alias, EFAULT
 * and exhaustion cases follow PC5's test_wine_file_views.c (0270).
 * A small shared host file models physical memory. Each region is
 * reserved without replacement before any MAP_FIXED operation. */
#define _GNU_SOURCE
#include <assert.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#ifdef __APPLE__
#include <mach/mach.h>
#include <mach/mach_vm.h>
#endif
#include <unistd.h>
#include "wine/rbtree.h"
#include "wine/list.h"
#include "pw_children_rules.h"
#include "pw_small_sections.h"
#include "pw_wine_vm.h"

#define HOST 0x4000
#define GIB (1ull << 30)
#define POOL (64u << 20)
static int physical, deny_grant, deny_fixed, deny_protect, deny_detach, deny_reserve;
static unsigned char held[POOL/HOST];
static unsigned grants, releases, fixed, protected, reserved, fail_after;
static size_t high_bytes=16*GIB;
static void *ordinary;
static size_t ordinary_bytes;
void __wine_ps5_dmem_region(void *, size_t);
unsigned int __wine_ps5_try_memory_stats(uint64_t *, unsigned);
int __wine_ps5_lazy_fault(const void *);

/* Darwin keeps the 64 GiB range for itself. Translate once at the
 * emulated kernel boundary. Wine and its complete view tree use the
 * original VAs. No per-view relocation or synthetic success. */
static void *host(void *addr)
{
#ifdef __APPLE__
    if ((uintptr_t)addr-64*GIB < 16*GIB) return (char *)addr+448*GIB;
#endif
    return addr;
}
#define BYTE_AT(p) (*(volatile char *)host(p))

size_t sceKernelGetDirectMemorySize(void) { return POOL; }
int sceKernelAvailableDirectMemorySize(int64_t start,int64_t end,size_t align,int64_t *at,size_t *size)
{
    *at = 0;
    *size = deny_grant ? 0 : POOL;
    return 0;
}
int sceKernelAllocateMainDirectMemory(size_t n,size_t align,int type,int64_t *out)
{
    assert(n && !(n%HOST) && align==HOST);
    if (deny_grant) return -1;
    for (size_t i=0;i+n/HOST<=sizeof(held);i++)
        if (!memchr(held+i,1,n/HOST)) {
            memset(held+i,1,n/HOST);
            *out=i*HOST;
            grants++;
            return 0;
        }
    return -1;
}
int sceKernelReleaseDirectMemory(int64_t off,size_t n)
{
    assert(off>=0 && off+n<=POOL && !memchr(held+off/HOST,0,n/HOST));
    memset(held+off/HOST,0,n/HOST);
    releases++;
    return 0;
}
int sceKernelReserveVirtualRange(void **at,size_t n,int flags,size_t align)
{
    assert(flags==0x90 && !((uintptr_t)*at % align));
    if (deny_reserve) return -1;
#ifdef __APPLE__
    /* Darwin mmap can ignore even an available hint. Mach FIXED,
     * without OVERWRITE, fails on any overlap. */
    mach_vm_address_t where=(uintptr_t)host(*at);
    if (mach_vm_allocate(mach_task_self(),&where,n,VM_FLAGS_FIXED)) return -1;
    assert(where==(uintptr_t)host(*at) && !mprotect(host(*at),n,PROT_NONE));
#else
    /* A hint is safe even if a different allocator beat us here. */
    void *p=mmap(*at,n,PROT_NONE,MAP_ANON|MAP_PRIVATE,-1,0);
    if (p==MAP_FAILED) return -1;
    if (*at && *at!=p) { munmap(p,n); return -1; }
    *at=p;
#endif
    reserved++;
    return 0;
}
int sceKernelMapDirectMemory(void **at,size_t n,int prot,int flags,int64_t off,size_t align)
{
    assert(align==HOST && off>=0 && off+n<=POOL && !memchr(held+off/HOST,0,n/HOST));
    if (flags) {
        assert(flags==0x10 && *at && n<=2u<<20);
        if (deny_fixed || (fail_after && fixed>=fail_after)) return -1;
        fixed++;
    }
    void *p=mmap(host(*at),n,prot&3,MAP_SHARED|(flags?MAP_FIXED:0),physical,off);
    if (p==MAP_FAILED) return -1;
    if (!flags) *at=p;
    else assert(p==host(*at));
    return 0;
}
int sceKernelMprotect(void *base,size_t n,int prot)
{
    if (deny_protect) { deny_protect--; return -1; }
    protected++;
    return mprotect(host(base),n,prot);
}
int sceKernelMunmap(void *base,size_t n)
{
    if (deny_detach) return -1;
    return munmap(host(base),n);
}
static void mmap_add_reserved_area(void *base,size_t n)
{
    ordinary=base;
    ordinary_bytes=n;
    __wine_ps5_dmem_region(host(base),n);
}

#define __PROSPERO__ 1
#define _WIN64 1
typedef void *PVOID;
static int force_exec_prot;
typedef uint8_t BYTE;
typedef uint16_t WCHAR, USHORT;
typedef unsigned int UINT, ULONG, DWORD, ACCESS_MASK, data_size_t;
typedef uintptr_t UINT_PTR, ULONG_PTR, SIZE_T, HANDLE;
typedef uint64_t UINT64, mem_size_t, file_pos_t;
typedef int BOOL, NTSTATUS;
typedef struct { int64_t QuadPart; } LARGE_INTEGER;
typedef struct { int ExceptionCode; void *ExceptionAddress; unsigned NumberParameters; uintptr_t ExceptionInformation[15]; } EXCEPTION_RECORD;
#define TRUE 1
#define FALSE 0
#define DECLSPEC_EXPORT
#define ARRAY_SIZE(x) (sizeof(x)/sizeof(*(x)))
#define min(a,b) ((a)<(b)?(a):(b))
#define max(a,b) ((a)>(b)?(a):(b))
#define TRACE(...) ((void)0)
#define FIXME(...) ((void)0)
#define ERR(...) ((void)0)
#define WARN(...) ((void)0)
#define STATUS_SUCCESS 0
#define STATUS_NO_MEMORY 1
#define STATUS_ACCESS_VIOLATION 2
#define STATUS_INVALID_PARAMETER 3
#define STATUS_INVALID_HANDLE 4
#define STATUS_INVALID_PAGE_PROTECTION 5
#define STATUS_NOT_SUPPORTED 6
#define STATUS_MAPPED_ALIGNMENT 7
#define STATUS_CONFLICTING_ADDRESSES 8
#define STATUS_INVALID_VIEW_SIZE 9
#define STATUS_SECTION_TOO_BIG 10
#define STATUS_ACCESS_DENIED 11
#define STATUS_GUARD_PAGE_VIOLATION 12
#define STATUS_IN_PAGE_ERROR 13
#define STATUS_EXECUTABLE_MEMORY_WRITE 14
#define STATUS_INVALID_USER_BUFFER 15
#define STATUS_NOT_MAPPED_VIEW 16
#define STATUS_BUFFER_TOO_SMALL 17
#define NT_SUCCESS(x) (!(x))
#define PAGE_NOACCESS 1
#define PAGE_READONLY 2
#define PAGE_READWRITE 4
#define PAGE_WRITECOPY 8
#define PAGE_EXECUTE 16
#define PAGE_EXECUTE_READ 32
#define PAGE_EXECUTE_READWRITE 64
#define PAGE_EXECUTE_WRITECOPY 128
#define PAGE_GUARD 256
#define SEC_FILE 0x800000
#define SEC_IMAGE 0x1000000
#define SEC_RESERVE 0x4000000
#define SEC_COMMIT 0x8000000
#define SECTION_MAP_READ 4
#define SECTION_MAP_WRITE 2
#define SECTION_MAP_EXECUTE 8
#define MEM_WRITE_WATCH 0x200000
#define MEM_REPLACE_PLACEHOLDER 0x4000
#define MEM_PRESERVE_PLACEHOLDER 2
#define IMAGE_FILE_MACHINE_AMD64 0x8664
#define EXCEPTION_READ_FAULT 0
#define EXCEPTION_WRITE_FAULT 1
#define EXCEPTION_EXECUTE_FAULT 8
#define NtCurrentProcess() 1
#define page_mask 4095
#define granularity_mask 65535
#define page_size 4096
#define page_shift 12
#define host_page_size HOST
#define host_page_mask (HOST-1)
#define HOST_PROT_KNOWN 128
static int ps5_free_area_role=-1;
static void *user_space_limit=(void *)(1ull<<47), *host_addr_space_limit=(void *)(1ull<<40);
static struct wine_rb_tree views_tree;
static pthread_mutex_t virtual_mutex=PTHREAD_MUTEX_INITIALIZER;
static int use_kernel_writewatch, enable_write_exceptions, pw_debug_regs_enabled;
static int ps5_sud_fast=16, watch_page_active_count, watch_page_ever_used, ps5_generation;
static unsigned vm_stats[1];
#define VM_STAT_LIVE_VIEWS 0
#define vm_stat_add(...) ((void)0)
#define VIRTUAL_DEBUG_DUMP_VIEW(...) ((void)0)
#define host_prot_unchanged(...) false
#define host_prot_record(...) ((void)0)
#define host_mprotect(...) (abort(),-1)
#define anon_mmap_alloc(...) (abort(),MAP_FAILED)
#define anon_mmap_fixed(...) (abort(),MAP_FAILED)
#define anon_mmap_tryfixed(...) (abort(),MAP_FAILED)
#define mmap_is_in_reserved_area(...) 0
#define free_ranges_remove_view(...) abort()
#define free_ranges_insert_view(...) abort()
#define unmap_area(...) abort()
#define clear_arm64ec_range(...) abort()
#define kernel_writewatch_reset(...) abort()
#define set_page_vprot_exec_write_protect(...) 0
#define kernel_writewatch_register_range(...) ((void)0)
#define alloc_view() calloc(1,sizeof(struct file_view))
#define free_view(v) free(v)
#define mutex_lock pthread_mutex_lock
#define mutex_unlock pthread_mutex_unlock
#define server_enter_uninterrupted_section(m,s) pthread_mutex_lock(m)
#define server_leave_uninterrupted_section(m,s) pthread_mutex_unlock(m)
#define signal_bp_forget(...) abort()
#define watch_page_invalidate_range(...) abort()
#define watch_page_has_exec_range(...) 0
#define watch_page_is_active(...) 0
#define watch_page_prot_mask(...) 7
#define fault_top_note(...) ((void)0)
#define ps5_native_hit(...) ((void)0)
#define is_inside_thread_stack(...) 0
#define is_inside_signal_stack(...) 0
#define grow_thread_stack(...) (abort(),0)
#define grow_thread_stack_to(...) (abort(),0)
#define is_stack_reserve(...) 0
#define subpage_hot(...) (abort(),0)
#define release_builtin_module(...) abort()
#define free_pages_preserve_placeholder(...) abort()
#define map_file_into_view(...) (abort(),1)
#define map_view(...) (abort(),1)
#define server_get_unix_fd(...) (abort(),1)
#define server_put_unix_fd(...) abort()
#define free_pe_mapping_info free
struct thread_stack_info { int unused; };
struct thread_data { BOOL allow_writes; void *subpage_step[4]; };
struct reserved_area { struct list entry; void *base; size_t size; };
static struct list reserved_areas=LIST_INIT(reserved_areas);
struct pe_mapping_info {
    HANDLE shared_file;
    unsigned version_len;
    struct { unsigned Length,MaximumLength; void *Buffer; } nt_name,exp_name;
    void *version_res;
    uint64_t image;
    char data[];
};
struct process { int unix_pid, machine; };
static struct process title;
static struct { struct process *process; } client={&title}, *current=&client;
struct mapping { uint64_t size; unsigned flags,ps5_rex; };
struct mapping_init_data { int ps5_rex; unsigned flags; };
static struct mapping object,*mapping=&object;
static int error, refuse_server;
static unsigned cookie,server_views;
struct request {
    enum { call_get_mapping_info, call_map_view, call_unmap_view } type;
    uint64_t size, start;
    uintptr_t base;
    unsigned flags,access,handle,mapping,ver_len,name_len,total,shared_file;
    void *data;
    size_t len;
};
#define SERVER_START_REQ(t) do { struct request call={.type=call_##t},*req=&call,*reply=&call;
#define SERVER_END_REQ } while (0)
#define wine_server_set_reply(req,p,n) ((req)->data=(p),(req)->len=(n))
#define wine_server_add_data wine_server_set_reply
#define wine_server_reply_size(req) ((req)->len)
#define wine_server_client_ptr(p) ((uintptr_t)(p))
#define wine_server_obj_handle(h) (h)
#define wine_server_ptr_handle(h) (h)
#define get_req_data_size() req->len
#define get_req_data() req->data
#define get_reply_max_size() req->len
#define set_reply_data(p,n) (memcpy(req->data,p,n),req->len=n)
#define set_error(x) (error=(x))
#define release_object(...) ((void)0)
#define round_size(n,m) (((n)+(m))&~(uint64_t)(m))
static int wine_server_call(struct request *);
static void *lookup(void *,const char *);
#define dlsym lookup
#include "patched.h"

static void *lookup(void *module,const char *name)
{
    assert(!strcmp(name,"pw_wineserver_rex"));
    return pw_wineserver_rex;
}
static int wine_server_call(struct request *req)
{
    error=0;
    switch(req->type) {
    case call_get_mapping_info:
        return server_info(req,req);
    case call_map_view:
        if (refuse_server) return STATUS_NO_MEMORY;
        if (server_accept(req)) return error;
        assert(req->start+req->size<=mapping->size);
        server_views++;
        return 0;
    case call_unmap_view:
        assert(server_views);
        server_views--;
        return 0;
    }
    abort();
}

static unsigned create(uint64_t bytes, unsigned flags)
{
    struct mapping_init_data d={rex_candidate(&title,0,bytes,flags),flags};
    object=(struct mapping){bytes,flags,0};
    error=0;
    assert(d.ps5_rex);
    if (!init_mapping(&object,&d)) return error;
    cookie=object.ps5_rex;
    assert(cookie);
    return 0;
}
static void close_handle(void) { server_close(cookie); }
static unsigned map_at(void *p,size_t n,uint64_t offset,unsigned flags,unsigned prot,size_t commit)
{
    LARGE_INTEGER off={offset};
    void *base=p;
    size_t size=n;
    unsigned status=virtual_map_section(1,&base,0,0,commit,&off,&size,flags,prot,0);
    if (!status) assert(base==p && size==n);
    return status;
}
static int unview(void *p) { return unmap_view_of_section(NtCurrentProcess(),p,0); }
static struct thread_data thread;
static int touch(void *p,int op)
{
    EXCEPTION_RECORD rec={.ExceptionInformation={op,(uintptr_t)p}};
    int status=virtual_handle_fault(&thread,&rec,NULL);
    assert(status==rec.ExceptionCode);
    return status;
}
static void meter(unsigned chunks)
{
    uint64_t s[28];
    assert(__wine_ps5_try_memory_stats(s,28)==28);
    assert(s[21]==chunks*REX_CHUNK && s[22]>=s[21] && !s[27] && !s[0]);
    assert(grants-releases==chunks);
}
static void scope(void)
{
    assert(!rex_target("other-topspin4.exe") && !rex_target("topspin4.exe.old"));
    assert(!rex_target("BeamNG.drive.x64.exe") && !rex_target("steam.exe"));
    assert(rex_target("Z:\\spin\\TopSpin4.EXE"));
    setenv("PW_TS4_DMEM","0",1);
    assert(!rex_target("topspin4.exe"));
    unsetenv("PW_TS4_DMEM");
    setenv("PW_HELPER_READY","ps5pcgl/steam-host.ready",1);
    assert(!rex_target("topspin4.exe"));
    unsetenv("PW_HELPER_READY");
    setenv("PW_CHILDREN","1",1); ps5_free_area_role=-1;
    assert(!rex_target("topspin4.exe"));
    setenv("WINE_PS5_SERVER_FD","4",1); ps5_free_area_role=-1;
    assert(!rex_target("topspin4.exe"));
    assert(!ps5_rex_bind(NULL) && !server_open);
    pw_wineserver_rex(rex_open,rex_put);
    assert(!rex_candidate(&title,0,8*GIB,SEC_RESERVE));
    setenv("PS5PCGL_BEAMNG_SECTIONS","1",1);
    assert(ps5_transient_section(1,0,0,SEC_COMMIT));
    assert(!ps5_transient_section(1,0,1,SEC_COMMIT));
    assert(!ps5_transient_section(1,0,0,SEC_RESERVE));
    assert(pw_small_sections_size_ok(16<<20,HOST,0));
    assert(!pw_small_sections_size_ok(8*GIB,HOST,0));
}

static char *arena;
static void setup(int collision)
{
    char path[]="physical-XXXXXX";
    physical=mkstemp(path);
    assert(physical>=0 && !unlink(path) && !ftruncate(physical,POOL));
    setenv("WINE_PS5_HEAP_FLEXIBLE","1",1);
    if (high_bytes==16*GIB) setenv("PW_PS5_HIGH_RESERVE_GB","16",1);
    ps5_gpu_low=(void *)PW_WINE_VM_GPU_BASE;
    ps5_gpu_high=ps5_gpu_low+PW_WINE_VM_GPU_BYTES;
    arena=PS5_HIGH_BASE;
    rex_enabled=rex_target("/local/TopSpin4.Exe");
    assert(rex_enabled && !ps5_rex_bind(NULL) && server_open);
    assert(!rex_candidate(&title,0,4*GIB,SEC_RESERVE));
    assert(rex_candidate(&title,0,4*GIB+1,SEC_COMMIT));
    assert(!rex_candidate(&title,1,8*GIB,SEC_COMMIT));
    assert(!rex_candidate(&title,0,8*GIB,SEC_IMAGE));
    assert(!rex_candidate(&(struct process){getpid(),0x14c},0,8*GIB,SEC_COMMIT));
    assert(!rex_candidate(&(struct process){getpid()+1,IMAGE_FILE_MACHINE_AMD64},0,8*GIB,SEC_COMMIT));
    if (collision) {
        void *block=arena+4*GIB;
        assert(!sceKernelReserveVirtualRange(&block,HOST,0x90,HOST));
        assert(!mprotect(host(block),HOST,3));
        BYTE_AT(block)=11;
        init_high();
        assert(!rex_reserved && create(8*GIB,SEC_RESERVE)==STATUS_NO_MEMORY && BYTE_AT(block)==11);
        assert(!munmap(host(block),HOST));
        return;
    }
    init_high();
    assert(rex_reserved && ordinary==arena+REX_SIZE && ordinary_bytes==high_bytes-REX_SIZE);
    assert(create(64*GIB+1,SEC_COMMIT)==STATUS_SECTION_TOO_BIG);
    static struct range_entry ranges[2];
    free_ranges=ranges;
    free_ranges_end=ranges+1;
    ranges->end=(void *)~(uintptr_t)0;
    assert(find_reserved_free_area(ordinary,(char *)ordinary+ordinary_bytes,HOST,0,65535)==ordinary);
    pages_vprot_size=64;
    pages_vprot=calloc(pages_vprot_size,sizeof(*pages_vprot));
    wine_rb_init(&views_tree,compare_view);
    assert(map_fixed_area(arena,HOST,0)==STATUS_CONFLICTING_ADDRESSES);
    meter(0);
}
static void clean(void)
{
    meter(0);
    assert(!server_views && !vm_stats[0] && !rex && !views_tree.root);
    for(size_t i=0;i<pages_vprot_size;i++) free(pages_vprot[i]);
    free(pages_vprot);
    assert(!munmap(host(arena),high_bytes));
    close(physical);
}
static void nine(int reserve)
{
    /* mapping.txt, build 4. Replay even 0 and 1 as views of the original section. */
    static const struct { uint64_t va,n,off; } seq[]={
        {0x1000000000,0x40000000,0},
        {0x1040000000,0x3f000000,0x40000000},
        {0x107f000000,0x01000000,0x100000000},
        {0x1080000000,0x10000000,0x80000000},
        {0x1090000000,0x10000000,0x80000000},
        {0x10a0000000,0x20000000,0x100000000},
        {0x10c0000000,0x20000000,0x100000000},
        {0x10e0000000,0x20000000,0x100000000},
        {0x1100000000,0x20000000,0x100000000}
    };
    void *p[9];
    assert(!create(8*GIB,reserve?SEC_RESERVE:SEC_COMMIT));
    assert(!server_open(8*GIB));
    for (size_t i=0;i<4;i++)
        assert(map_at((void *)(GIB*(4<<i)),GIB,0,0,PAGE_READWRITE,0)==STATUS_CONFLICTING_ADDRESSES);
    for (int i=0;i<9;i++) {
        p[i]=(void *)seq[i].va;
        assert(!i || seq[i-1].va+seq[i-1].n==seq[i].va);
        /* The kernel already holds even the last page. No ordinary
         * allocation can take it while only the first view exists. */
        void *probe=(char *)p[i]+seq[i].n-HOST;
        assert(sceKernelReserveVirtualRange(&probe,HOST,0x90,HOST));
        assert(map_fixed_area(p[i],seq[i].n,0)==STATUS_CONFLICTING_ADDRESSES);
        assert(!map_at(p[i],seq[i].n,seq[i].off,0,PAGE_READWRITE,0));
        assert(map_at(p[i],HOST,0,0,PAGE_READWRITE,0)==STATUS_CONFLICTING_ADDRESSES);
        meter(0);
    }
    assert(seq[8].va+seq[8].n==(uintptr_t)arena+REX_SIZE);
    assert(server_views==9 && vm_stats[0]==9);
    assert(touch(arena+REX_SIZE-1,0)==(reserve?STATUS_ACCESS_VIOLATION:STATUS_SUCCESS));
    if (reserve) {
        assert(touch(p[8],1)==STATUS_ACCESS_VIOLATION);
        meter(0);
        assert(!set_protection(find_view(p[8],HOST),p[8],HOST,PAGE_READWRITE));
        assert(!set_protection(find_view(p[3],HOST),p[3],HOST,PAGE_READWRITE));
        assert(touch((char *)p[5]+HOST,0)==STATUS_ACCESS_VIOLATION);
    }
    close_handle();
    assert(!touch(p[8],1));
    BYTE_AT(p[8])=42;
    for(int i=2;i<8;i++) if(i!=3 && i!=4) {
        assert(!touch(p[i],0) && BYTE_AT(p[i])==42);
        BYTE_AT(p[i])=43;
        assert(BYTE_AT(p[8])==43);
        BYTE_AT(p[8])=42;
    }
    assert(!touch(p[3],1));
    BYTE_AT(p[3])=77;
    assert(!touch(p[4],0) && BYTE_AT(p[4])==77);
    meter(reserve?2:3);
    assert(!unview(p[8]) && BYTE_AT(p[2])==42);
    assert(!unview(p[3]) && BYTE_AT(p[4])==77);
    for(int i=0;i<8;i++) if(i!=3) assert(!unview(p[i]));
    meter(0);
}
static void errors(void)
{
    char *a=arena, *b=a+4*GIB;
    volatile char *bytes=host(a);
    BOOL watch=0,split=0;
    assert(!create(8*GIB,SEC_RESERVE));
    assert(map_at(a,HOST,8*GIB,0,PAGE_READWRITE,0)==STATUS_INVALID_PARAMETER);
    assert(map_at(a,HOST*2,8*GIB-HOST,0,PAGE_READWRITE,0)==STATUS_INVALID_VIEW_SIZE);
    assert(map_at(a,HOST,0,0,PAGE_WRITECOPY,0)==STATUS_NOT_SUPPORTED);
    refuse_server=1;
    assert(map_at(a,HOST,0,0,PAGE_READWRITE,0)==STATUS_NO_MEMORY && !vm_stats[0]);
    refuse_server=0;
    deny_grant=1;
    assert(map_at(a,HOST,0,0,PAGE_READWRITE,HOST)==STATUS_NO_MEMORY && !vm_stats[0]);
    deny_grant=0;
    assert(!map_at(a,REX_CHUNK*2,0,0,PAGE_READWRITE,HOST));
    assert(!bytes[0]); bytes[0]=59;
    assert(!map_at(b,REX_CHUNK,0,0,PAGE_READONLY,0));
    assert(touch(b,1)==STATUS_ACCESS_VIOLATION && !touch(b,0) && BYTE_AT(b)==59);
    assert(set_protection(find_view(b,HOST),b,HOST,PAGE_READWRITE)==STATUS_INVALID_PAGE_PROTECTION);
    assert(!set_protection(find_view(a,HOST),a,HOST,PAGE_NOACCESS));
    assert(touch(a,0)==STATUS_ACCESS_VIOLATION && BYTE_AT(b)==59);
    assert(!set_protection(find_view(a,HOST),a,HOST,PAGE_READWRITE|PAGE_GUARD));
    assert(touch(a,1)==STATUS_GUARD_PAGE_VIOLATION && !touch(a,1));
    assert(!set_protection(find_view(a,HOST),a+HOST,4096,PAGE_READWRITE));
    assert(touch(a+HOST+4096,0)==STATUS_ACCESS_VIOLATION);
    assert(!touch(a+HOST,1) && thread.subpage_step[0]==a+HOST);
    bytes[HOST]=1;
    assert(virtual_subpage_step_done(&thread));
    uint64_t stats[28];
    assert(__wine_ps5_try_memory_stats(stats,28)==28 && stats[23]==1);
    assert(!unview(a) && !unview(b));
    meter(1);
    unsigned old=cookie;
    close_handle();
    meter(0);
    assert(!create(8*GIB,SEC_COMMIT));
    assert(!rex_pin(old));
    assert(!map_at(a,REX_CHUNK*2,0,MEM_WRITE_WATCH,PAGE_READWRITE,0));
    assert(!map_at(a+REX_CHUNK*2,REX_CHUNK,65536,0,PAGE_READWRITE,0));
    deny_grant=1;
    assert(touch(a,0)==STATUS_NO_MEMORY);
    deny_grant=0;
    deny_detach=1;
    assert(touch(a,0)==STATUS_NO_MEMORY);
    assert(touch(a,0)==STATUS_NO_MEMORY);
    meter(1); /* repeated refusal cannot leak a second scratch alias */
    deny_detach=0;
    deny_fixed=1;
    assert(touch(a,0)==STATUS_NO_MEMORY);
    deny_fixed=0;
    meter(0);
    assert(!touch(a,0) && bytes[0]==0 && (get_page_vprot(a)&VPROT_WRITEWATCH));
    deny_protect=1;
    assert(touch(a,1)==STATUS_ACCESS_VIOLATION && (get_page_vprot(a)&VPROT_WRITEWATCH));
    assert(!touch(a,1) && !(get_page_vprot(a)&VPROT_WRITEWATCH));
    reset_write_watches(a,REX_CHUNK*2);
    meter(1);
    assert(get_page_vprot(a)&VPROT_WRITEWATCH);
    assert(!touch(a,1) && !(get_page_vprot(a)&VPROT_WRITEWATCH));
    assert(!check_write_access(a+2*REX_CHUNK-HOST,2*HOST,&watch,&split) && watch);
    bytes[2*REX_CHUNK-HOST]=38; /* writable on both sides of the boundary */
    bytes[2*REX_CHUNK]=71;
    update_write_watches(a+2*REX_CHUNK-HOST,2*HOST,2*HOST);
    assert(bytes[65536]==71);
    meter(2);
    deny_detach=1;
    assert(unview(a)==STATUS_NO_MEMORY && server_views==2);
    deny_detach=0;
    assert(!unview(a));
    deny_reserve=1;
    assert(!unview(a+2*REX_CHUNK) && rex_broken);
    assert(map_at(a,HOST,0,0,PAGE_READWRITE,0)==STATUS_NO_MEMORY);
    close_handle();
}
static void rollback(void)
{
    assert(!create(64*GIB,SEC_RESERVE));
    char *a=arena;
    size_t off=64*GIB-3*REX_CHUNK;
    assert(!map_at(a,3*REX_CHUNK,off,0,PAGE_READWRITE,0));
    struct file_view *view=find_view(a,3*REX_CHUNK);
    /* Fail the second chunk after the first was granted, mapped and writable. */
    fail_after=fixed+1;
    assert(set_protection(view,a,3*REX_CHUNK,PAGE_READWRITE)==STATUS_NO_MEMORY);
    meter(0);
    assert(touch(a,1)==STATUS_ACCESS_VIOLATION);
    assert(touch(a+2*REX_CHUNK,0)==STATUS_ACCESS_VIOLATION);
    fail_after=0;
    assert(!set_protection(view,a,REX_CHUNK,PAGE_READWRITE));
    BYTE_AT(a)=93;
    meter(1);
    deny_grant=1;
    assert(set_protection(view,a,3*REX_CHUNK,PAGE_READWRITE)==STATUS_NO_MEMORY);
    assert(BYTE_AT(a)==93 && touch(a+REX_CHUNK,0)==STATUS_ACCESS_VIOLATION);
    meter(1);
    deny_grant=0;
    assert(!unview(a));
    assert(!map_at(a,REX_CHUNK,off,0,PAGE_READWRITE,0));
    assert(!touch(a,0) && BYTE_AT(a)==93);
    assert(!unview(a));
    close_handle();
}
int main(int argc,char **argv)
{
    assert(argc==2);
    title=(struct process){getpid(),IMAGE_FILE_MACHINE_AMD64};
    if (!strcmp(argv[1],"scope")) { scope(); return 0; }
    if (!strcmp(argv[1],"collision")) { setup(1); return 0; }
    if (!strcmp(argv[1],"commit")) high_bytes=512*GIB;
    setup(0);
    if (!strcmp(argv[1],"exit")) {
        assert(!create(8*GIB,SEC_COMMIT));
        assert(!map_at(arena,GIB,0,0,PAGE_READWRITE,0));
        assert(!touch(arena,1));
        meter(1);
        ps5_rex_exit();
        close_handle();
        meter(0);
        return 0;
    }
    if (!strcmp(argv[1],"errors")) errors();
    else if (!strcmp(argv[1],"rollback")) rollback();
    else nine(!strcmp(argv[1],"reserve"));
    clean();
    return 0;
}
