# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the private .46 FIFO, polling and observation code without a GPU."""
import re
import unittest

from tests.test_runtime46 import PATCHES, added, ctest, pins
from tests.test_runtime46_round2 import hunk

KIT = PATCHES / 'deathloop'
CMD = 'libs/vkd3d/command.c'
SWAP = 'libs/vkd3d/swapchain.c'
WS = 'src/amd/vulkan/winsys/ps5/radv_ps5_winsys.c'


def private(name):
    file, = KIT.glob(name + '-*.patch')
    return file.read_text()


class RoundThree(unittest.TestCase):
    def test_fifo_acquire_and_fallback(self):
        diff = private('vkd3d-0004')
        body = added(diff, SWAP).split('/* Only the DXGI caller')[1]
        body = body[body.index('static VkResult pw_acquire_before_enqueue'):].split('/* Consume')[0]
        self.assertIn('if (retry_counter || vr == VK_NOT_READY)', diff)
        self.assertIn('vkd3d_native_sync_handle_destroy(chain->pw_callback_done)', diff)
        self.assertIn('vkd3d_native_sync_handle_signal(chain->pw_callback_done)', diff)
        ctest('''
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <pthread.h>
#include <stdatomic.h>
#include <sched.h>
#define ARRAY_SIZE(x) (sizeof(x)/sizeof(x[0]))
#define VK_NULL_HANDLE NULL
#define VK_CALL(x) (vk_procs->x)
#define vkd3d_memory_order_acquire __ATOMIC_ACQUIRE
#define vkd3d_atomic_uint64_load_explicit __atomic_load_n
enum {VK_SUCCESS, VK_NOT_READY, VK_TIMEOUT, VK_SUBOPTIMAL_KHR, VK_PRESENT_MODE_FIFO_KHR};
typedef unsigned int UINT, VkDevice;
typedef int VkResult;
static bool pw_deathloop=true;
static int waits,acquires,vr,resize,finished,queried,fail,stale;
static atomic_int inside,other_submit;
struct vkd3d_vk_device_procs {
    int (*vkGetSemaphoreCounterValue)(unsigned,int,uint64_t *);
    int (*vkAcquireNextImageKHR)(unsigned,int,uint64_t,int,void *,uint32_t *);
};
struct device { struct vkd3d_vk_device_procs vk_procs; unsigned vk_device; };
struct queue { struct device *device; };
struct dxgi_vk_swap_chain_present_request {int index;};
struct dxgi_vk_swap_chain {
    struct queue *queue;
    struct dxgi_vk_swap_chain_present_request request;
    int pw_callback_done;
    struct {uint64_t present_count;} user;
    struct {
        uint64_t present_count;
        int vk_swapchain, force_swapchain_recreation, selected_present_mode;
        uint32_t current_backbuffer_index, acquire_semaphore_index;
        int acquire_semaphore_signalled[3], vk_acquire_semaphore[3], vk_internal_blit_semaphore;
        uint64_t acquire_semaphore_consumed_at_blit[3];
    } present;
} chain;
static bool dxgi_vk_swap_chain_request_needs_swapchain_recreation(
 const struct dxgi_vk_swap_chain *c, const struct dxgi_vk_swap_chain_present_request *a,
 const struct dxgi_vk_swap_chain_present_request *b) {
    assert(c==&chain&&a&&b);return resize;
}
static bool vkd3d_native_sync_handle_acquire_timeout(int event,unsigned ms){
    assert(event&&ms>0&&ms<=20);waits++;if(!stale)chain.present.present_count=1;return true;
}
static int dxgi_vk_swap_chain_ensure_unsignaled_acquire_semaphore(
 struct dxgi_vk_swap_chain *c,uint32_t i,bool block) {
    assert(!block&&i==0&&c->present.acquire_semaphore_signalled[i]==0);return fail;
}
static int counter(unsigned d,int s,uint64_t *n){
    assert(d==44&&s==88);*n=finished;queried++;return 0;
}
static int acquire(unsigned d,int sc,uint64_t ns,int sem,void *f,uint32_t *image){
    assert(d==44&&sc==55&&sem==77&&!f&&ns&&ns<=20000000);
    acquires++;
    if(vr==VK_SUCCESS){inside=1;while(!other_submit)sched_yield();}
    *image=2;return vr;
}
static void *submit(void *unused){
    (void)unused;while(!inside)sched_yield();other_submit=1;return NULL;
}
''' + body + '''
static int run(unsigned flags){return pw_acquire_before_enqueue(&chain,&chain.request,flags);}
int main(void){
    pthread_t t;
    struct device d={{counter,acquire},44};
    struct queue q={&d};
    chain.queue=&q;chain.user.present_count=1;chain.pw_callback_done=1;
    chain.present.vk_swapchain=55;chain.present.selected_present_mode=VK_PRESENT_MODE_FIFO_KHR;
    chain.present.current_backbuffer_index=UINT32_MAX;chain.present.acquire_semaphore_index=2;
    chain.present.vk_acquire_semaphore[0]=77;chain.present.vk_internal_blit_semaphore=88;
    chain.present.acquire_semaphore_consumed_at_blit[0]=5;
    assert(run(0)==VK_NOT_READY);chain.user.present_count++;
    pw_deathloop=false;assert(run(0)==VK_NOT_READY);pw_deathloop=true;
    assert(run(8)==VK_NOT_READY&&!waits);
    stale=1;assert(run(0)==VK_NOT_READY&&waits==2);stale=0;
    resize=1;assert(run(0)==VK_NOT_READY&&waits==3);resize=0;
    chain.present.acquire_semaphore_signalled[2]=1;assert(run(0)==VK_NOT_READY);
    chain.present.acquire_semaphore_signalled[2]=0;
    chain.present.acquire_semaphore_signalled[0]=1;assert(run(0)==VK_NOT_READY&&!queried);
    chain.present.acquire_semaphore_signalled[0]=0;
    assert(run(0)==VK_NOT_READY&&queried==1&&!acquires);
    finished=5;fail=-4;assert(run(0)==-4&&!acquires);fail=0;
    vr=VK_TIMEOUT;assert(run(0)==VK_NOT_READY);
    vr=-7;assert(run(0)==-7&&acquires==2&&chain.present.current_backbuffer_index==UINT32_MAX);
    assert(chain.present.acquire_semaphore_index==2&&!chain.present.acquire_semaphore_signalled[0]);
    vr=VK_SUBOPTIMAL_KHR;assert(run(0)==vr&&chain.present.acquire_semaphore_signalled[0]);
    assert(chain.present.acquire_semaphore_index==0&&chain.present.current_backbuffer_index==2);
    assert(run(0)==VK_NOT_READY&&acquires==3);
    chain.present.acquire_semaphore_index=2;chain.present.current_backbuffer_index=UINT32_MAX;
    chain.present.acquire_semaphore_signalled[0]=0;
    vr=VK_SUCCESS;assert(!pthread_create(&t,NULL,submit,NULL));assert(run(0)==VK_SUCCESS);
    assert(!pthread_join(t,NULL)&&other_submit&&acquires==4);
}
''')

    def test_poll_does_not_publish_or_rearm(self):
        diff = private('vkd3d-0005')
        lines = added(diff, CMD)
        enum = re.search('enum .*?;', lines).group()
        spin = lines[lines.index('    /* Give a just-queued'):lines.index('    if (pw_deathloop && !initial_value')]
        init, arm = lines[lines.index('    if (pw_deathloop && !initial_value'):].split('    if (pw_deathloop && !is_shared')
        arm = '    if (pw_deathloop && !is_shared' + arm
        self.assertEqual(lines.count('__atomic_store_n(&fence->pw_poll, PW_POLL_OFF'),3)
        self.assertNotIn('return ', spin)
        self.assertNotIn('vkGetSemaphore', spin)
        ctest('''
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
''' + enum + '''
struct d3d12_fence {uint32_t pw_poll;uint64_t virtual_value;} obj;
static int pauses,complete_at,shared,pw_deathloop=1;
#define impl_from_ID3D12Fence(x) (x)
#define is_shared_ID3D12Fence(x) shared
static void init(unsigned flags,unsigned initial_value){
    struct d3d12_fence *fence=&obj;
    obj=(struct d3d12_fence){.virtual_value=initial_value};
''' + init + '''
}
static void arm(struct d3d12_fence *fence_iface,unsigned value){
''' + arm + '''
}
static void vkd3d_pause(void){
    if (++pauses==complete_at){obj.virtual_value=1;obj.pw_poll=PW_POLL_OFF;}
}
static uint64_t get(struct d3d12_fence *fence){
    pauses=0;
''' + spin + '''
    return fence->virtual_value;
}
int main(void){
    init(0,0);assert(!get(&obj)&&!pauses);arm(&obj,1);
    assert(!get(&obj)&&pauses==2048);
    complete_at=5;assert(get(&obj)==1&&pauses==5);
    obj.virtual_value=0;arm(&obj,1);assert(!get(&obj)&&!pauses);
    init(0,0);arm(&obj,1);arm(&obj,2);assert(!get(&obj)&&!pauses);
    init(1,0);arm(&obj,1);assert(!get(&obj)&&!pauses);
    init(0,8);arm(&obj,1);assert(get(&obj)==8&&!pauses);
    init(0,0);shared=1;arm(&obj,1);assert(!get(&obj)&&!pauses);
}
''')

    def test_marker_bounds_and_counter_snapshot(self):
        guard = private('radv-0024')
        branch = added(guard, WS)
        sync = added(guard,'src/vulkan/runtime/vk_sync_timeline.c')
        self.assertLess(sync.index('*value = state->highest_past'),sync.index('mtx_unlock'))
        ctest('''
#include <assert.h>
#include <stdint.h>
#define p_atomic_read(p) (*(p))
#define RADV_PS5_MAX_IN_FLIGHT 4096
struct sample {uint64_t submitted_seq,completed_seq;};
static uint64_t poll(uint64_t latest,uint32_t marker,uint64_t prev) {
    struct sample q={latest,prev}, *queue=&q;
''' + branch + '''
    return completed>prev?completed:prev;
}
int main(void){
    assert(poll(1,2,0)==0);
    assert(poll(1,0xffffffff,0)==0);
    assert(poll(5000,2,100)==100);
    assert(poll(55,51,54)==54);
    /* A reader paused over a wrap cannot disambiguate these low bits. */
    assert(poll(0x100000008ULL,8,7)==7);
    for(uint64_t n=0xfffff000ULL;n<0x100001100ULL;n++){
        assert(poll(n,(uint32_t)n,n-4096)==n);
        assert(poll(n,(uint32_t)(n-4095),n-4096)==n-4095);
        assert(poll(n,(uint32_t)(n-4096),n-4096)==n-4096);
        assert(poll(n,(uint32_t)(n+1),n-2)==n-2);
    }
}
''')

    def test_fence_intervals_and_probe_is_observational(self):
        diff = private('vkd3d-0006')
        header = hunk(diff, 'libs/vkd3d/vkd3d_private.h').split('extern bool pw_deathloop')[1].split('/* ID3D12Fence')[0]
        body = added(diff, CMD).split('    uint64_t start = pw_now();')[0]
        self.assertIn('vkd3d_get_env_var("PW_SYSCALL_STATS", config, sizeof(config)) && !strcmp(config, "1")',diff)
        self.assertNotIn('fence->virtual_value =',added(diff,CMD))
        self.assertNotIn('d3d12_fence_signal(',added(diff,CMD))
        ctest('''
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <inttypes.h>
#include <string.h>
#include <pthread.h>
static char output[2048];
static int calls;
static uint64_t t=5000000000;
static uint64_t vkd3d_get_current_time_ns(void){calls++;return t;}
#define INFO(...) snprintf(output+strlen(output),sizeof(output)-strlen(output),__VA_ARGS__)
struct d3d12_fence {uint64_t pw_request_ns,pw_submit_ns,pw_post_ns,pw_ready_ns;};
bool pw_deathloop''' + header + body + '''
static void *signal_many(void *unused){
    (void)unused;for(int n=0;n<10000;n++) pw_add(PW_SIGNAL,1);return NULL;
}
int main(void){
    pthread_t a,b;
    pw_add(PW_SIGNAL,1);pw_report();assert(!calls&&!pw_counts[PW_SIGNAL]);
    pw_stats=true;pw_report();assert(!*output);
    assert(!pthread_create(&a,NULL,signal_many,NULL));assert(!pthread_create(&b,NULL,signal_many,NULL));
    assert(!pthread_join(a,NULL)&&!pthread_join(b,NULL));
    uint64_t samples[]={999999,1000000,3999999,4000000,11999999,12000000,20000000,20000001};
    for(int i=0;i<8;i++){
        struct d3d12_fence f={t-samples[i],t-100,t-50,t-10};
        pw_completed(&f);
    }
    assert(pw_counts[PW_LAG]==80&&pw_counts[PW_WORKER]==400);
    t+=1000000000;pw_report();
    assert(strstr(output,"signal=20000")&&strstr(output,"done=8 "));
    assert(strstr(output,"PW_HIST signal=1,2,2,2,1 submit=8,0,0,0,0"));
    for(int i=0;i<PW_COUNT;i++) assert(!pw_counts[i]);
}
''')

    def test_gpu_stats_and_build_inputs(self):
        diff = private('radv-0025')
        header = added(diff, 'src/vulkan/runtime/pw_deathloop_stats.h').replace('#include "util/os_time.h"','')
        self.assertIn('stats && !strcmp(stats, "1")',diff)
        self.assertIn('PW_FLIP flips=',diff)
        self.assertIn('PW_MARK seen=',diff)
        report = added(diff,'src/vulkan/wsi/wsi_common_videoout.c').split('/* Existing title poll.')[1]
        report = report[report.index('   const uint64_t now = pw_gpu_now();'):].split('\n   }\n',1)[0] + '\n   }\n'
        ctest('''
#include <assert.h>
#include <stdint.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdbool.h>
static uint64_t ticks=1000;
static uint64_t os_time_get_nano(void){return ++ticks;}
''' + header + '''
uint64_t pw_gpu_counters[PW_GPU_COUNTERS];
unsigned pw_gpu_enabled;
static unsigned lines;
#define fprintf(stream,...) do {char msg[512];snprintf(msg,sizeof(msg),__VA_ARGS__);lines++;}while(0)
static void report(void){
''' + report + '''
}
int main(void){
    report();assert(!lines);
    pw_gpu_add(PW_LOCK,100);pw_gpu_time(PW_SLEEP_TIME,pw_gpu_now());
    assert(ticks==1000&&!pw_gpu_counters[PW_LOCK]);
    pw_gpu_enabled=1;uint64_t start=pw_gpu_now();ticks+=5000;
    pw_gpu_time(PW_BLANK,start);assert(pw_gpu_counters[PW_BLANK]==5001);
    ticks=3000000000;report();assert(lines==3&&!pw_gpu_counters[PW_BLANK]);
    for(int i=0;i<60;i++){ticks+=16000000;pw_gpu_add(PW_FLIP,1);report();}
    assert(lines==3&&pw_gpu_counters[PW_FLIP]==60);
    ticks+=40000000;report();assert(lines==6&&!pw_gpu_counters[PW_FLIP]);
}
''')
        kit = pins.build.locks()[0]['components']['deathloop']
        locked = kit.get('previous', {}).get(pins.NEW, kit)['patches']
        self.assertEqual(len(locked), 9)
        files = [*KIT.glob('vkd3d-000[3-7]-*.patch'), *KIT.glob('radv-002[2-5]-*.patch')]
        self.assertCountEqual(['deathloop/' + p.name for p in files], [p['file'] for p in locked])
        for entry in locked:
            file = entry['file'].split('/')[1]
            self.assertEqual(pins.rr.sha256_file(KIT / file), entry['sha256'])
            script = 'core.sh' if file.startswith('vkd3d') else 'build.sh'
            if file.startswith('vkd3d-0007'):
                script = 'round4.sh'
            self.assertIn('/patches/deathloop/'+file,(pins.build.DOCKER_DIR/'deathloop'/script).read_text())
