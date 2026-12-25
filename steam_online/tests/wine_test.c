/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Mock host mappings. Never execute the test bytes. */
#include <assert.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include "pw_debug_regs.h"
#include "pw_wine_vm.h"

typedef int BOOL;
typedef unsigned char BYTE;
typedef uint64_t ULONG64;
typedef uintptr_t ULONG_PTR;
#define TRUE 1
#define FALSE 0
#define ARRAY_SIZE(x) (sizeof(x)/sizeof(*x))
#define ROUND_ADDR(x,mask) ((void *)((uintptr_t)(x)&~(uintptr_t)(mask)))
#define VPROT_GUARD 16
#define VPROT_WRITEWATCH 32
#define EXCEPTION_EXECUTE_FAULT 8
#define EXCEPTION_WRITE_FAULT 1
#define CONTEXT_I386_DEBUG_REGISTERS 16
struct regs { ULONG64 dr0,dr1,dr2,dr3,dr6,dr7; };
struct context { unsigned Dr0,Dr1,Dr2,Dr3,Dr6,Dr7,ContextFlags; };
struct thread_data { void *hw_xol_slot,*subpage_step[4]; ULONG64 hw_exec_step,hw_exec_step_generation; };
typedef size_t SIZE_T;
typedef uint32_t DWORD;
typedef void WOW_TEB;
struct amd64_thread_data { ULONG64 dr0,dr1,dr2,dr3,dr6,dr7; BYTE hw_bp_mode[4]; };
struct teb_data { struct amd64_thread_data cpu; ULONG64 hw_bp_armed[4],hw_bp_generation[4]; };
#define amd64_thread_data(t) NULL
#define get_wow_teb(t) NULL
#define virtual_host_page_size() host_page_size
static int pw_debug_regs_enabled,guards,locked,enters,restored,aliases;
static pthread_mutex_t virtual_mutex;
static const unsigned host_page_mask=16383,host_page_size=16384;
static sigset_t server_block_set;
static void ps5_suspend_guard_enter(void){++guards;}
static void ps5_suspend_guard_leave(void){assert(guards&&--guards==locked);}
#define mutex_lock(m) do{assert((m)==&virtual_mutex);++locked;++enters;}while(0)
#define mutex_unlock(m) assert(locked-->0)
#define mprotect(p,n,v) (assert(locked),0)
#define find_view(p,n) ((p)!=NULL)
#define get_page_vprot(p) (PROT_READ|PROT_EXEC)
#define get_unix_prot(v) (v)
#define mprotect_range(p,n,s,c) (assert(locked),++restored,0)
#define watch_page_dec(p,r) assert(locked)
#define watch_page_inc(p,r) (assert(locked),1)
static BYTE backing[16384] __attribute__((aligned(16384)));
static BYTE alias[16384];
#define watch_alias_free_slot(p) (assert((p)==(char *)alias),--aliases)
#define watch_page_create_alias(wp) do { ++aliases;memcpy(alias,backing,sizeof(alias));(wp)->alias=(char *)alias; } while(0)
#include "extracted.h"

int main(void)
{
    struct thread_data t={0};
    struct regs r={1,2,3,4,6,7};
    struct context c;
    sigset_t mask;
    ULONG64 addr=(uintptr_t)backing;
    sigemptyset(&server_block_set);sigaddset(&server_block_set,SIGUSR1);

    memset(&c,0xcc,sizeof(c));wow(&r,&c,CONTEXT_I386_DEBUG_REGISTERS);
    assert(r.dr7==7&&c.Dr0==1&&c.Dr7==7);
    assert(!pw_wine_vm_env_on(NULL)&&!pw_wine_vm_env_on("0")&&!pw_wine_vm_env_on("11"));
    assert(virtual_watch_page_update(NULL,0,backing,1)&&!enters);
    assert(!virtual_bp_patch(addr,0xcc,NULL)&&!backing[0]);
    t.subpage_step[0]=backing;
    assert(subpage_step_slot(&t,(char *)alias)==4);
    pw_debug_regs_enabled=pw_wine_vm_env_on("1");
    assert(subpage_step_slot(&t,(char *)alias)==1);
    assert(virtual_watch_page_update(NULL,0,backing,1)&&enters==1&&restored==1&&!guards&&!locked);
    assert(!sw_exec_bp_prepare_step(&t,addr)&&enters==1);
    virtual_bp_enter(&mask);
    backing[0]=0x42;
    assert(sw_exec_bp_arm_locked(addr)&&backing[0]==0xcc&&restored==2&&sw_exec_bp_any());
    sw_exec_bp_disarm_locked(&sw_exec_bps[0]);
    assert(backing[0]==0x42&&restored==3&&!sw_exec_bp_any());
    sigset_t actual;pthread_sigmask(SIG_BLOCK,NULL,&actual);assert(sigismember(&actual,SIGUSR1));
    virtual_bp_leave(&mask);
    pthread_sigmask(SIG_BLOCK,NULL,&actual);
    assert(sigismember(&actual,SIGUSR1)==sigismember(&mask,SIGUSR1));

    /* Two TEBs use the same address across replacement mappings. A stale
     * step must not insert a trap and a stale disarm must not drop B's ref. */
    struct teb_data a={.cpu={.dr0=addr,.dr7=1}},b=a;
    hw_bp_sync(&a.cpu);hw_bp_promote_exec_page(&a.cpu,addr);
    assert(a.cpu.hw_bp_mode[0]==4&&sw_exec_bp_prepare_step(&t,addr));
    ULONG64 first=a.hw_bp_generation[0];
    virtual_bp_enter(&mask);signal_bp_forget(backing,1);virtual_bp_leave(&mask);
    backing[0]=0x55;
    hw_bp_sync(&b.cpu);hw_bp_promote_exec_page(&b.cpu,addr);
    assert(b.hw_bp_generation[0]!=first&&sw_exec_bps[0].refcount==1);
    unsigned writes=restored;
    assert(sw_exec_bp_step_done(&t)&&restored==writes);
    hw_bp_sync(&a.cpu); /* same Dr values, lost generation: rearm the page */
    assert(a.cpu.hw_bp_mode[0]==2&&!a.hw_bp_generation[0]&&sw_exec_bps[0].refcount==1);
    hw_bp_promote_exec_page(&a.cpu,addr);assert(sw_exec_bps[0].refcount==2);
    hw_bp_sync(&a.cpu);assert(sw_exec_bps[0].refcount==2);
    a.cpu.dr7=0;hw_bp_sync(&a.cpu);assert(sw_exec_bps[0].refcount==1&&backing[0]==0xcc);
    b.cpu.dr7=0;hw_bp_sync(&b.cpu);assert(backing[0]==0x55&&!sw_exec_bp_any()&&!guards&&!locked);
    /* A exits without ever resynchronizing its old Dr value. */
    a.cpu.dr7=b.cpu.dr7=1;
    hw_bp_sync(&a.cpu);hw_bp_promote_exec_page(&a.cpu,addr);
    virtual_bp_enter(&mask);signal_bp_forget(backing,1);virtual_bp_leave(&mask);
    backing[0]=0x55;
    hw_bp_sync(&b.cpu);hw_bp_promote_exec_page(&b.cpu,addr);
    a.cpu.dr7=0;hw_bp_sync(&a.cpu);
    assert(sw_exec_bps[0].refcount==1&&backing[0]==0xcc);
    b.cpu.dr7=0;hw_bp_sync(&b.cpu);assert(backing[0]==0x55&&!sw_exec_bp_any());
    watch_page_count=watch_page_active_count=1;
    watch_pages[0]=(struct watch_page){.page=(char *)backing,.rw_refs=1};
    assert(*(BYTE *)virtual_watch_get_alias(backing,0)==0x55&&aliases==1);
    watch_page_invalidate_range(backing,sizeof(backing),TRUE);
    assert(!aliases&&watch_page_active_count==1&&!watch_pages[0].alias);
    backing[0]=0x11;
    assert(*(BYTE *)virtual_watch_get_alias(backing,0)==0x11&&aliases==1);
    watch_page_invalidate_range(backing,sizeof(backing),FALSE);
    assert(!aliases&&!watch_page_active_count&&!watch_page_count);
    xol_pool_base=(char *)backing;
    for(unsigned i=0;i<256;++i)assert(virtual_alloc_xol_slot()==backing+32*i);
    assert(!virtual_alloc_xol_slot());
    for(unsigned i=0;i<1000;++i){
        t.hw_xol_slot=backing+32;free_xol_slot(&t);
        assert(!t.hw_xol_slot&&virtual_alloc_xol_slot()==backing+32);
    }
    return 0;
}
