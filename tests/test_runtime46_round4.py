# SPDX-License-Identifier: GPL-3.0-or-later
"""Host trials for 0176–0179 and DEATHLOOP's private core. Never write the lock."""
import copy
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest
from unittest.mock import patch as mock_patch

from tests.test_runtime46 import ROOT, added, ctest, patch, pins, historical_patches, third_trial
from tests.test_runtime46_round2 import UNIX, apply_to_file, hunk, inner
from tests.test_runtime46_round3 import CMD, SWAP, private


def file_hunks(diff, name, *indices):
    section = diff.split('diff --git a/' + name + ' ', 1)[1].split('diff --git ', 1)[0]
    parts = re.split(r'(?=^@@ -)', section, flags=re.M)
    return 'diff --git a/' + name + ' ' + parts[0] + ''.join(parts[i + 1] for i in indices)


class RoundFour(unittest.TestCase):
    def test_slow_clock(self):
        path = UNIX + 'sync.c'
        body = apply_to_file(path, hunk(inner(1318), path, 2), inner(1319))
        # Include the unchanged tail of the shared maximum. Replace only the
        # CPU instruction, native clock and platform header for the simulation.
        old = hunk(inner(1315), path, 1)
        body += old[old.index('            return value;'):].split('#endif')[0]
        body = body[body.index('ULONGLONG ps5_spin_hz;'):]
        body = re.sub(r'(static inline uint64_t ps5_counter_tsc.*?\{).*?\n}', r'\1return stamp;}', body, flags=re.S)
        header = ROOT / '.local/fork/wine/ps5/time/pw_qpc_clock.h'
        # Use the actual 0900 ABI when available, otherwise a checked model
        # for the 1.6 GHz clock, 100 ms spans and small values below.
        abi = header.read_text() if header.exists() else '''
#define PW_QPC_MIN_TSC_HZ 20000000ULL
#define PW_QPC_MAX_TSC_HZ 10000000000ULL
struct pw_qpc_anchor { uint64_t tsc,counter,multiplier; int validated; };
static int pw_qpc_make_anchor(struct pw_qpc_anchor *a,uint64_t t,uint64_t n,uint64_t hz,int ok){
    *a=(struct pw_qpc_anchor){t,n,(10000000ULL<<32)/hz,ok};return ok;
}
static int pw_qpc_read_anchor(const struct pw_qpc_anchor *a,uint64_t t,uint64_t *n){
    if(!a->validated||t<a->tsc)return 0;
    *n=a->counter+(((t-a->tsc)*a->multiplier)>>32);return 1;
}
'''
        stats = 'include/wine/ps5_native_stats.h'
        ids = added(inner(1317), stats)
        for diff in (inner(1318), inner(1319)):
            ids = apply_to_file(stats, ids, diff)
        ids = ids[ids.index('enum ps5_native_stat'):].split('#ifdef __PROSPERO__')[0]
        ctest('''
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <pthread.h>
typedef uint64_t ULONGLONG;
static _Atomic uint64_t stamp=1600000000, calls;
static int invalid,offset;
static uint64_t cost;
''' + ids + '''
static atomic_int stats[PS5_N_COUNT];
static void ps5_native_hit(int id){stats[id]++;}
static uint64_t monotonic_sample(int *fallback){
    uint64_t start=atomic_fetch_add(&stamp,cost);
    if(fallback)*fallback=invalid;
    ++calls;
    return (start+(offset?0:cost/2))/160;
}
static uint64_t monotonic_counter(void){return monotonic_sample(NULL);}
''' + abi + body + '''
static void *read_many(void *arg){
    (void)arg;
    uint64_t last=0;
    for(int i=0;i<20000;i++){
        stamp+=160;
        uint64_t v=ps5_nt_counter();
        assert(v>=last);last=v;
    }
    return NULL;
}
int main(void){
    struct ps5_clock c={0};
    uint64_t v,n,first,prev;
    pthread_t workers[4];
    setenv("PW_QPC_TSC_HZ","1600000000",1);
    unsetenv("PW_QPC_TSC_VALIDATED");
    assert(!ps5_clock_read(&c,&v)&&c.disabled&&calls==1);
    setenv("PW_QPC_TSC_VALIDATED","1",1);
    assert(!ps5_clock_read(&c,&v)&&calls==2&&stats[PS5_N_NO_HZ]==1);
    const char *bad[]={"","1","-1","1x","10000000001","99999999999999999999"};
    for(unsigned i=0;i<sizeof(bad)/sizeof(*bad);i++){
        setenv("PW_QPC_TSC_HZ",bad[i],1);assert(!ps5_validated_hz());
    }
    setenv("PW_QPC_TSC_HZ","1600000000",1);
    c=(struct ps5_clock){0};
    int us[]={31,8,90,16};
    for(int i=0;i<4;i++){
        first=stamp;n=calls;cost=us[i]*1600;
        assert(!ps5_clock_read(&c,&v)&&calls==n+1&&v==(first+cost/2)/160);
    }
    assert(c.width==12800&&c.anchor.validated&&ps5_spin_hz==1600000000);
    assert(stats[PS5_N_OVER_FIVE]==3&&stats[PS5_N_TOO_WIDE]==1);
    n=calls;
    for(int i=0;i<5000;i++){
        stamp+=1600;assert(ps5_clock_read(&c,&v)&&calls==n);
        assert(v<=stamp/160&&stamp/160-v<=1);
    }
    stamp=c.anchor.tsc+160000000;assert(ps5_clock_read(&c,&v));
    stamp++;cost=8000;assert(!ps5_clock_read(&c,&v)&&calls==n+1&&c.anchor.validated);
    stamp=c.anchor.tsc-1;cost=160000;
    n=calls;
    for(int i=0;i<4;i++)assert(!ps5_clock_read(&c,&v)&&calls==n+i+1);
    assert(!c.anchor.validated&&c.skip==1024&&!ps5_spin_hz);
    n=stats[PS5_N_REFRESH];
    for(int i=0;i<1024;i++)assert(!ps5_clock_read(&c,&v));
    assert(stats[PS5_N_REFRESH]==(int)n&&stats[PS5_N_BACKOFF]==1);
    cost=80000;offset=1;
    for(int i=0;i<4;i++)assert(!ps5_clock_read(&c,&v));
    assert(ps5_clock_read(&c,&v)&&stamp/160-v<=251);
    offset=0;stamp+=160000000;invalid=1;cost=1600;
    assert(!ps5_clock_read(&c,&v)&&!c.anchor.validated&&stats[PS5_N_BAD_CLOCK]==1);
    invalid=0;cost=16000;
    for(int i=0;i<4;i++)ps5_nt_counter();
    n=calls;prev=ps5_nt_counter();assert(n==calls&&stats[PS5_N_TSC]);
    stamp-=1600000;assert(ps5_nt_counter()==prev&&calls==n+1);
    for(int i=0;i<4;i++)assert(!pthread_create(&workers[i],NULL,read_many,NULL));
    for(int i=0;i<4;i++)assert(!pthread_join(workers[i],NULL));
    assert(ps5_nt_counter()>=prev);
}
''')

    def test_untimed_spin(self):
        diff = inner(1319)
        budget = hunk(diff, UNIX+'server.c').split('static uint64_t shared_sync_cycle_budget')[1].split('#endif')[0]
        spin = hunk(diff, 'include/wine/ps5_sync_spin.h')
        spin = spin[spin.index('static inline int pw_sync_word_spin_ticks'):].split('#endif')[0]
        ctest('''
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#define PW_SYNC_WORD_SLOW (1ULL<<63)
#define PW_SYNC_SPIN_POLLS 64
#define TIMEOUT_INFINITE INT64_MAX
typedef struct {int64_t QuadPart;} LARGE_INTEGER;
static uint64_t ps5_spin_hz;
static int ps5_sud_fast, polls, set_at, step;
struct pw_sync_word {uint64_t value;};
static uint64_t pw_sync_word_load(struct pw_sync_word *c){
    if(++polls==set_at)c->value=1;
    return c->value;
}
static int pw_sync_word_value_valid(struct pw_sync_word *c,unsigned n){return c&&n<=1;}
static int pw_sync_word_try_wait(struct pw_sync_word *c){assert(c->value==1);c->value=0;return 1;}
static void pw_sync_spin_pause(void){}
static uint64_t now(void){static uint64_t t;return t+=step;}
static uint64_t shared_sync_cycle_budget''' + budget + spin + '''
int main(void){
    struct pw_sync_word c={0};
    LARGE_INTEGER t={INT64_MAX};
    uint64_t spent=1;
    assert(!shared_sync_cycle_budget(100,NULL));
    ps5_sud_fast=16;assert(!shared_sync_cycle_budget(100,&t));
    ps5_spin_hz=1596299090;assert(shared_sync_cycle_budget(100,NULL)==159629);
    assert(shared_sync_cycle_budget(100,&t)==159629);
    for(t.QuadPart=-1;t.QuadPart<=1;t.QuadPart++)assert(!shared_sync_cycle_budget(100,&t));
    ps5_sud_fast=15;assert(!shared_sync_cycle_budget(100,NULL));
    assert(!pw_sync_word_spin_ticks(&c,100,4,now,&spent)&&polls==256);
    set_at=polls+70;assert(pw_sync_word_spin_ticks(&c,100,4,now,&spent)&&!c.value);
    c.value=PW_SYNC_WORD_SLOW|1;assert(!pw_sync_word_spin_ticks(&c,100,4,now,&spent));
    c.value=0;step=10;assert(!pw_sync_word_spin_wait(&c,100,now,&spent)&&spent==110);
}
''')

    def test_profile_and_private_gate(self):
        from tests import test_game_launch as launch
        game = launch.GameLaunchTests()
        game.setUpClass()
        self.addCleanup(game.tearDownClass)
        game.setUp()
        self.addCleanup(game.tearDown)
        exe = 'Deathloop.exe'
        game.deathloop_kit()
        game.local_dir = game.local_game(exe=exe)
        line = 'PW_DEATHLOOP_LOAD=stats'
        self.assertEqual(game.h('override', appid=launch.LOCAL_ID, sud=1, env_a=line)['rc'], 0)
        self.assertCountEqual(game.remedy_prepare(exe)[1], [line, 'PW_SUD=1', 'PW_VK_DRIVER=deathloop',
                                                            'VKD3D_DEATHLOOP_TIER2=1', 'PW_SUD_FAST=31'])
        title = hunk(patch(178), 'native/wine64_main.c', 1)
        title = title[title.index('            const char *exe'):title.index('                if (!strcmp(debug_env[i].name, PW_CHILDREN_ENV)')]
        gate = added(private('vkd3d-0007'), 'libs/vkd3d/device.c')
        ctest('''
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#define PW_IN_TITLE 0
#define PS5LOG_LOG(x) assert(0)
static bool vkd3d_get_env_var(const char *key,char *out,size_t n){
    const char *v=getenv(key);
    if(!v)return false;
    assert(strlen(v)<n);strcpy(out,v);return true;
}
''' + gate.split('    pw_load =')[0] + '''
static int enabled(const char *name,const char *value){
    struct {const char *executable;} launch={name};
    struct {const char *name,*value;} debug_env[]={{"PW_DEATHLOOP_LOAD",value}};
    size_t debug_count=1;
    char config[64];
    setenv(debug_env->name,value,1);
''' + title + '''
    }
''' + gate[gate.index('    pw_load ='):] + '''
    return pw_load;
}
int main(void){
    const char *ok="Z:\\\\path\\\\Deathloop.exe";
    unsetenv("PW_FPS_LIMIT");unsetenv("PW_SYSCALL_STATS");
    setenv("PW_VK_DRIVER","deathloop",1);
    assert(!enabled("OtherDeathloop.exe","stats")&&!getenv("PW_SYSCALL_STATS"));
    pw_deathloop=true;
    assert(!enabled(ok,"")&&!enabled(ok,"01")&&!enabled(ok,"0")&&!enabled(ok,"STATS"));
    assert(enabled(ok,"1")&&!getenv("PW_SYSCALL_STATS"));
    assert(enabled(ok,"stats")&&!strcmp(getenv("PW_SYSCALL_STATS"),"1"));
    setenv("PW_VK_DRIVER","remedy",1);assert(!enabled(ok,"1"));
    setenv("PW_VK_DRIVER","deathloop",1);setenv("PW_FPS_LIMIT","30",1);
    assert(!enabled(ok,"1"));
}
''')

    def test_fifo_drop_and_immediate_recovery(self):
        diff = private('vkd3d-0007')
        body = hunk(private('vkd3d-0004'), SWAP, 6)
        body = apply_to_file(SWAP, body, file_hunks(private('vkd3d-0006'), SWAP, 2, 3))
        body = apply_to_file(SWAP, body, file_hunks(diff, SWAP, 6, 7))
        body = body[body.index('static void dxgi_vk_swap_chain_platform_sleep_for_ns'):].split(
            'static VkResult dxgi_vk_swap_chain_try_acquire_next_image')[0]
        state = hunk(diff, SWAP, 1)
        state = state[state.index('struct pw_load_state'):].split('#if')[0]
        start = hunk(diff, SWAP, 5)
        start = start[start.index('    request->pw_fast'):].split('    d3d12_command_queue_enqueue_callback')[0]
        quick = hunk(diff, CMD, 1)
        quick = quick[quick.index('                    if (pw_load'):quick.index('                    if (pw_stats)')]
        self.assertIn('if (!chain->request.pw_drop)\n+        dxgi_vk_swap_chain_present_iteration', diff)
        self.assertIn('entry->pw_fast = present_count && chain->request.pw_fast;', diff)
        self.assertIn('!entry.present_timing_enabled && !entry.pw_fast', diff)
        ctest('''
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <pthread.h>
#define ARRAY_SIZE(x) (sizeof(x)/sizeof(x[0]))
#define VK_NULL_HANDLE NULL
#define VK_CALL(x) (vk_procs->x)
#define vkd3d_memory_order_acquire __ATOMIC_ACQUIRE
#define vkd3d_atomic_uint64_load_explicit __atomic_load_n
enum {VK_SUCCESS,VK_NOT_READY,VK_TIMEOUT,VK_SUBOPTIMAL_KHR,VK_PRESENT_MODE_FIFO_KHR,
      D3D12_COMMAND_LIST_TYPE_DIRECT=0,PW_POLL_ONE=1};
typedef unsigned int UINT, VkDevice;
typedef int VkResult;
static bool pw_deathloop=true,pw_load=true,pw_stats=false;
static int result,stale,early,resize,probes,acquired;
static uint64_t now=1000000000, last;
#define pw_add(k,n) ((void)0)
#define pw_time(k,a,b) ((void)(a),(void)(b))
static uint64_t vkd3d_get_current_time_ns(void){return now;}
static uint64_t pw_now(void){return pw_stats?now:0;}
struct platform_sleep_state {int x;};
struct vkd3d_vk_device_procs {
    int (*vkGetSemaphoreCounterValue)(unsigned,int,uint64_t *);
    int (*vkAcquireNextImageKHR)(unsigned,int,uint64_t,int,void *,uint32_t *);
};
struct device { struct vkd3d_vk_device_procs vk_procs; unsigned vk_device; };
struct queue {struct device *device;struct {int Type;} desc;uint64_t pw_flushes,pw_quick;int pw_pre;};
struct dxgi_vk_swap_chain_present_request {
    unsigned swap_interval;bool modifies_hdr_metadata,pw_fast,pw_drop;int pw_acquire;
};
''' + state + '''
struct dxgi_vk_swap_chain {
    struct queue *queue;
    struct dxgi_vk_swap_chain_present_request request;
    int pw_callback_done;
    struct { uint64_t present_count,blit_count; struct pw_load_state load; } user;
    struct {pthread_mutex_t lock;uint64_t target_interval_ns;bool has_user_override;
            struct platform_sleep_state sleep_state;} frame_rate_limit;
    struct {
        uint64_t present_count;
        int vk_swapchain, force_swapchain_recreation, selected_present_mode;
        bool timing, override_present_mode, compatible_unlocked_present_mode;
        uint32_t current_backbuffer_index, acquire_semaphore_index;
        int acquire_semaphore_signalled[3], vk_acquire_semaphore[3], vk_internal_blit_semaphore, vk_complete_semaphore;
        uint64_t acquire_semaphore_consumed_at_blit[3];
    } present;
} obj;
static bool dxgi_vk_swap_chain_request_needs_swapchain_recreation(
 const struct dxgi_vk_swap_chain *c, const struct dxgi_vk_swap_chain_present_request *a,
 const struct dxgi_vk_swap_chain_present_request *b) {
    assert(c==&obj&&a&&b);return resize;
}
static bool vkd3d_native_sync_handle_acquire_timeout(int event,unsigned ms){
    assert(event&&ms==20);return false;
}
static int dxgi_vk_swap_chain_ensure_unsignaled_acquire_semaphore(
 struct dxgi_vk_swap_chain *c,uint32_t i,bool block) {
    assert(!block&&i<3&&!c->present.acquire_semaphore_signalled[i]);return 0;
}
static void dxgi_vk_swap_chain_platform_sleep_for_ns(struct platform_sleep_state *s,uint64_t n){
    assert(s&&n<=8433334);if(!early)now+=n;
}
static int counter(unsigned d,int s,uint64_t *n){
    assert(d==44&&s==88);*n=obj.present.present_count-stale;return 0;
}
static int acquire(unsigned d,int sc,uint64_t ns,int sem,void *f,uint32_t *image){
    assert(d==44&&sc==55&&sem==77&&!f);
    if(ns){assert(ns==20000000);now+=13500000;}
    else{assert(now-last>=8333334);probes++;}
    last=now;*image=2;return result;
}
''' + body + '''
static void publish(uint64_t duration){
    struct {struct queue *queue;} w={obj.queue},*worker=&w;
    struct {struct {int virtual_value;} pending_updates[1];int pw_poll;
            uint64_t pw_request_ns,pw_submit_ns;} f={{{1}},PW_POLL_ONE,now-duration,now-duration},*fence=&f;
    int i=0;
    obj.queue->pw_flushes++;
''' + quick + '''
}
static int frame(int n,int vr,unsigned PresentFlags){
    struct dxgi_vk_swap_chain *chain=&obj;
    struct dxgi_vk_swap_chain_present_request r={.pw_fast=true,.pw_drop=true},*request=&r;
    bool low_latency_enable=false,pPresentParameters=false;
    uint32_t old=chain->present.acquire_semaphore_index;
    now+=3000000;
    for(int i=0;i<n;i++)publish(700000);
    result=vr;chain->user.present_count++;
''' + start + '''
    uint32_t index=chain->present.acquire_semaphore_index;
    if(request->pw_acquire==VK_SUCCESS||request->pw_acquire==VK_SUBOPTIMAL_KHR){
        assert(!request->pw_drop&&index==(old+1)%3&&chain->present.acquire_semaphore_signalled[index]);
        assert(chain->present.current_backbuffer_index==2);
        chain->present.acquire_semaphore_signalled[index]=false;
        chain->present.current_backbuffer_index=UINT32_MAX;acquired++;
    }else{
        assert(index==old&&chain->present.current_backbuffer_index==UINT32_MAX);
        assert(!chain->present.acquire_semaphore_signalled[(old+1)%3]);
    }
    assert(!request->pw_drop||(request->pw_fast&&vr==VK_NOT_READY));
    chain->request=*request;chain->present.present_count++;
    assert(chain->user.blit_count==chain->present.present_count);
    return request->pw_drop?2:request->pw_fast;
}
static void arm(void){
    for(int i=0;i<10;i++)frame(1,VK_SUCCESS,0);
    assert(obj.request.pw_fast);
}
int main(void){
    struct device d={{counter,acquire},44};
    struct queue q={.device=&d};obj.queue=&q;
    pthread_mutex_init(&obj.frame_rate_limit.lock,NULL);
    obj.frame_rate_limit.target_interval_ns=16666666;
    obj.present.vk_swapchain=55;obj.present.selected_present_mode=VK_PRESENT_MODE_FIFO_KHR;
    obj.present.current_backbuffer_index=UINT32_MAX;obj.present.vk_complete_semaphore=88;
    for(int i=0;i<3;i++)obj.present.vk_acquire_semaphore[i]=77;
    pw_load=false;for(int i=0;i<12;i++)assert(!frame(1,VK_SUCCESS,0));
    pw_load=true;assert(!frame(1,VK_SUCCESS,0));
    for(int i=0;i<7;i++)assert(!frame(1,VK_SUCCESS,0));
    assert(!probes&&frame(1,VK_NOT_READY,0)==2&&probes==1);
    int prior=acquired;
    for(int i=0;i<90;i++)assert(frame(1+(i==17),i%2?VK_NOT_READY:VK_SUCCESS,0)==1+i%2);
    assert(acquired==prior+45&&!frame(0,VK_SUCCESS,0));
    arm();publish(1000000);assert(!frame(0,VK_SUCCESS,0));
    arm();assert(!frame(3,VK_SUCCESS,0));
    arm();stale=1;assert(!frame(1,VK_SUCCESS,0));stale=0;
    arm();assert(frame(1,VK_NOT_READY,0)==2&&frame(1,VK_NOT_READY,0)==2&&!frame(1,VK_SUCCESS,0));
    arm();assert(!frame(1,VK_SUBOPTIMAL_KHR,0)&&obj.request.pw_acquire==VK_SUBOPTIMAL_KHR);
    arm();assert(!frame(1,-5,0)&&obj.request.pw_acquire==-5);
    arm();assert(!frame(1,VK_TIMEOUT,0)&&obj.request.pw_acquire==VK_NOT_READY);
    arm();early=1;assert(!frame(1,VK_SUCCESS,0));early=0;
    arm();resize=1;assert(!frame(1,VK_SUCCESS,0));resize=0;
    arm();assert(!frame(1,VK_SUCCESS,8));
    arm();obj.frame_rate_limit.has_user_override=true;assert(!frame(1,VK_SUCCESS,0));
    pthread_mutex_destroy(&obj.frame_rate_limit.lock);
}
''')

    def test_rebuild_check_on_fixture_only(self):
        historical_patches(self)
        doc = third_trial()
        pins.update(doc, 'prepare', None, None)
        wine = doc['wine_ps5']
        with tempfile.TemporaryDirectory() as work:
            folder = Path(work)
            pair = folder / 'deathloop-round4'
            pair.mkdir()
            paths = {}
            for name in wine['ship']:
                path = paths[name] = pins.build.built_module(folder, name)
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(name.encode())
                wine['modules_size'][name] = path.stat().st_size
                wine['modules_sha256'][name] = pins.rr.sha256_file(path)
            for name, spec in doc['components']['deathloop']['files'].items():
                path = paths[name] = pair / name
                path.write_bytes(name.encode())
                spec['sha256'] = pins.rr.sha256_file(path)
            # Replace only the prepared fixture digest. Keep the actual provenance,
            # 320-patch series, complete ship list and all the checks under test.
            digest = pins.rr.sha256_bytes(pins.rr.dumps(doc, False).encode())
            with mock_patch.object(pins, 'PREPARED_LOCK', digest):
                def record():
                    pins.update(doc, 'record', folder, pair)

                before = copy.deepcopy(doc)
                patches = wine['upstream_patches'] + doc['fork']['patches']
                rows = [f"  {p['file']} {p['sha256']}\n" for p in patches]
                provenance = folder / 'PROVENANCE.txt'
                provenance.write_text(''.join(rows[:-1]))
                with self.assertRaisesRegex(ValueError, 'provenance'):
                    record()
                provenance.write_text(''.join(rows))
                checks = folder / 'checks.txt'
                checks.write_text('variant: patched\nseries: 317 patches\n')
                with self.assertRaisesRegex(ValueError, '1320'):
                    record()
                checks.write_text(f"variant: patched\nseries: 320 patches, sha256 {wine['wine_series']['sha256']}\n")
                for name in ('x86_64-unix/ntdll.prx', 'x86_64-unix/ntdll.prx.elf', 'x86_64-unix/wineserver.prx',
                             next(n for n in wine['ship'] if n.startswith('i386-windows/')),
                             next(n for n in wine['ship'] if n.startswith('x86_64-windows/')),
                             'libvulkan-deathloop.prx', 'd3d12core.dll'):
                    with self.subTest(name=name):
                        path = paths[name]
                        path.write_bytes(b'X' * len(name))
                        with self.assertRaisesRegex(ValueError, path.name):
                            record()
                        path.write_bytes(name.encode())
                core = paths['d3d12core.dll']
                core.rename(folder / core.name)
                with self.assertRaisesRegex(ValueError, core.name):
                    record()
                core.symlink_to(folder / core.name)
                with self.assertRaisesRegex(ValueError, core.name):
                    record()
                core.unlink()
                (folder / core.name).rename(core)
                record()
                self.assertEqual(doc, before)

    def test_callback_and_latency_tokens_with_cached_core(self):
        # Exercise the unchanged portions of the real callback and waiter too.
        src = Path(os.getenv('VKD3D_SRC', ROOT / '.local/runtime04/pe/build/vkd3d-proton-src'))
        if not (src / '.git').exists():
            self.skipTest('needs local pinned VKD3D-Proton sources')
        commit = '3b10bd7a7ec6a7347e616cf8bea59333afec2255'
        code = subprocess.check_output(['git', 'show', commit + ':' + SWAP], text=True, cwd=src,
                                       env=dict(os.environ, GIT_NO_LAZY_FETCH='1', GIT_ALLOW_PROTOCOL='file'))
        for number in (4, 6, 7):
            code = apply_to_file(SWAP, code, private(f'vkd3d-{number:04d}'))

        def extract(signature):
            pos = code.index(signature)
            return code[pos:code.index('\n}', pos)+2] + '\n'

        ctest('''
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#define ARRAY_SIZE(x) (sizeof(x)/sizeof(x[0]))
#define TRACE(...) ((void)0)
#define INFO(...) ((void)0)
#define FIXME(...) assert(0)
#define vkd3d_memory_order_release __ATOMIC_RELEASE
#define vkd3d_atomic_uint64_store_explicit __atomic_store_n
#define vkd3d_native_sync_handle_is_valid(h) ((h)>0)
#define vkd3d_native_sync_handle_signal(h) (wakes++)
#define vkd3d_native_sync_handle_release(h,n) (tokens[h]+=n,0)
#define vkd3d_array_reserve(p,s,n,width) assert((n)<=101)
#define vkd3d_set_thread_name(n) ((void)0)
#define vkd3d_get_current_time_ns() 1
#define VK_CALL(call) (vk_procs->call)
#define VK_STRUCTURE_TYPE_PRESENT_WAIT_2_INFO_KHR 1
typedef struct {int sType;uint64_t presentId,timeout;} VkPresentWait2InfoKHR;
struct vkd3d_queue_timeline_trace {int x;};
struct vkd3d_queue_timeline_trace_cookie {uint64_t id;};
#define vkd3d_queue_timeline_trace_register_present_wait(t,i) ((struct vkd3d_queue_timeline_trace_cookie){i})
#define vkd3d_queue_timeline_trace_complete_present_wait(t,c) assert((t)&&((c).id==last_id))
struct vkd3d_vk_device_procs {
    void (*vkWaitForPresent2KHR)(int,int,VkPresentWait2InfoKHR *);
    void (*vkWaitForPresentKHR)(int,int,uint64_t,uint64_t);
};
struct device {
    struct vkd3d_queue_timeline_trace queue_timeline_trace;
    struct vkd3d_vk_device_procs vk_procs;
    struct {bool NV_low_latency2;} vk_info;
    int vk_device;
};
struct queue {struct device *device;};
struct dxgi_vk_swap_chain_present_request {
    bool pw_fast,pw_drop,modifies_hdr_metadata;uint64_t begin_frame_time_ns;
};
''' + extract('struct present_wait_entry\n{') + ''';
struct dxgi_vk_swap_chain {
    struct queue *queue;
    struct dxgi_vk_swap_chain_present_request request,request_ring[3];
    struct {uint64_t present_count,present_id;bool force_swapchain_recreation,timing,present_id_valid,
            present_target_enabled,wait,wait2;int vk_swapchain;} present;
    struct {pthread_mutex_t lock;pthread_cond_t cond;bool skip_waits;
            struct present_wait_entry wait_queue[101];unsigned wait_queue_count,id_correlation_count;
            struct {uint64_t present_count,present_id;} id_correlation[16];} wait_thread;
    int pw_callback_done,frame_latency_event,frame_latency_event_internal,frame_latency;
};
static unsigned tokens[3],wakes,delays,real,drains;
static uint64_t signals,completed,last_id;
#define dxgi_vk_swap_chain_request_needs_swapchain_recreation(c,a,b) false
#define dxgi_vk_swap_chain_set_hdr_metadata(c) assert(0)
#define dxgi_vk_swap_chain_low_latency_state_update(c) assert(0)
#define dxgi_vk_swap_chain_update_present_timing(c) assert(0)
#define dxgi_vk_swap_chain_present_signal_blit_semaphore(c,n) assert(++signals==(n))
#define dxgi_vk_swap_chain_drain_complete_semaphore(c,n) do {assert((n)==completed+1);drains++;} while(0)
#define dxgi_vk_swap_chain_delay_next_frame(c,t) do {assert(t);delays++;} while(0)
#define dxgi_vk_swap_chain_update_frame_statistics(c,n,i) assert(++completed==(n)&&((i)==0)==((n)%3==0))
static void dxgi_vk_swap_chain_present_iteration(struct dxgi_vk_swap_chain *c,uint64_t n,int retry){
    assert(!retry&&n%3!=0);c->present.present_id_valid=true;c->present.present_id=n;
}
static void wait_present(int device,int sc,uint64_t n,uint64_t timeout){
    assert(device&&sc&&timeout==UINT64_MAX&&n>last_id&&n==completed+1);last_id=n;real++;
}
''' + extract('static void dxgi_vk_swap_chain_push_present_id(') + extract(
            'static void dxgi_vk_swap_chain_signal_waitable_handle(') + extract(
            'static void dxgi_vk_swap_chain_present_callback(void *chain_)') + extract(
            'static void *dxgi_vk_swap_chain_wait_worker(') + '''
int main(void){
    struct device d={.vk_procs={NULL,wait_present},.vk_device=1};
    struct queue q={&d};
    struct dxgi_vk_swap_chain c={.queue=&q,.pw_callback_done=1,.frame_latency_event=1,
                                .frame_latency_event_internal=2};
    pthread_mutex_init(&c.wait_thread.lock,NULL);pthread_cond_init(&c.wait_thread.cond,NULL);
    c.present.wait=true;c.present.vk_swapchain=1;
    for(int n=1;n<=100;n++){
        c.request_ring[n%3]=(struct dxgi_vk_swap_chain_present_request){n%3!=1,n%3==0,false,0};
        dxgi_vk_swap_chain_present_callback(&c);
    }
    dxgi_vk_swap_chain_push_present_id(&c,0,0,0,true);
    dxgi_vk_swap_chain_wait_worker(&c);
    assert(real==67&&drains==33&&delays==34&&wakes==100);
    assert(tokens[1]==100&&tokens[2]==100&&completed==100&&signals==100&&c.present.present_count==100);
    assert(c.wait_thread.wait_queue_count==1&&!c.wait_thread.wait_queue[0].present_count);
    pthread_mutex_destroy(&c.wait_thread.lock);pthread_cond_destroy(&c.wait_thread.cond);
}
''')
