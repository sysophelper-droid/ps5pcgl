# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline checks of the DEATHLOOP release patches in disposable source trees."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

from tests.test_runtime46 import PATCHES, ROOT, ctest
from tests.test_runtime46_release import TITLE, excerpt, function
from tests.test_runtime46_round2 import apply_to_file, hunk
from tests.test_runtime46_round4 import file_hunks

VERSION = '0.2.0-ps5pcgl.47'
PREVIOUS = '0.2.0-ps5pcgl.46'
LOCK = json.loads((PATCHES.parent / 'UPSTREAM.json').read_text())
PE = ROOT / '.local/runtime04/pe/build'
WS = 'src/amd/vulkan/winsys/ps5/'
VK = 'libs/vkd3d/'
OFFLINE = dict(os.environ, GIT_ALLOW_PROTOCOL='file', GIT_NO_LAZY_FETCH='1', GIT_TERMINAL_PROMPT='0')


def fork_patches(last):
    return [PATCHES / p['file'] for p in LOCK['fork']['patches'] if int(p['file'][:4]) <= last]


def private_series(kind):
    kit = LOCK['components']['deathloop']
    series = kit.get('previous', {}).get(VERSION, kit)['patches']
    return [PATCHES / p['file'] for p in series if p['file'].startswith('deathloop/' + kind + '-')]


def replay(folder, repo, revision, paths, series):
    if not (repo / '.git').exists():
        raise unittest.SkipTest('needs local source cache ' + repo.name)
    tar = folder / 'src.tar'
    subprocess.run(['git', 'archive', '-o', tar, revision, *paths], cwd=repo, env=OFFLINE, check=True)
    subprocess.run(['tar', '-xf', tar], cwd=folder, check=True)
    subprocess.run(['git', 'apply', '--whitespace=nowarn', *series], cwd=folder, check=True,
                   env=dict(OFFLINE, GIT_CEILING_DIRECTORIES=str(folder.parent)))


def cpp_test(source, patched):
    with tempfile.TemporaryDirectory() as work:
        subprocess.run(['clang++', '-x', 'c++', '-std=c++17', '-Wall', '-Wextra', '-Werror',
                        '-fsanitize=address,undefined', '-o', work + '/dxgi', '-'], input=source, text=True, check=True)
        for driver, exe, enabled in [('deathloop', 'DeAtHlOoP.ExE', '1'), ('remedy', 'Control.exe', '0'),
                                     ('deathloop', 'NotDeathloop.exe', '0'), ('remedy', 'Deathloop.exe', '0'),
                                     ('', 'AlanWake.exe', '0'), ('', 'Deathloop.exe', '0')]:
            subprocess.run([work + '/dxgi', driver, exe, enabled if patched else '0'], timeout=10, check=True)


def profile_test(title, includes):
    rows = title[title.index('            char names[PW_GAME_DEBUG_ENV_MAX'):title.index('            if (debug_count) PS5LOG_LOG')]
    flags = title.split('    int sud_clock = 0;')[1].split('    static PwWineStart start;')[0]
    capacity = title[title.index('    enum { WINE64_FIXED_ENV_COUNT'):title.index('    static PwWineStartEnv extra[')]
    parser = (ROOT / 'third_party/prospero-win-parsers/src/pw_game_profile.c').read_text()
    basename = function(hunk(next(PATCHES.glob('0181-*')).read_text(), 'src/pw_game_profile.c'), 'int pw_game_is_deathloop(')
    ctest(r'''
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#define PW_IN_TITLE 1
''' + includes + parser[parser.index('static char lower('):parser.index('static void trim(')] + basename + r'''
#define PW_CHILDREN_ENV "PW_CHILDREN"
#define PW_CEF_BUDGET_ENV "PW_CEF_BUDGET"
#define PS5LOG_LOG(...) ((void)0)
#define pw_restart_game(x) 1
#define pw_cef_profile(exe,h,b,fn) ((void)(h),(void)(b),0)
#define leave_game(s) assert(0)
static int run(const char *exe_name, PwGameEnv *debug_env, size_t debug_count, const char *cap, const char *load){
    struct {const char *executable;} launch={exe_name};
    struct {unsigned extra_env_count;} config={22};
    int kit=1,restart_host=0,cef_budget;
''' + capacity + flags + r'''
    PwWineStartEnv extra[WINE64_FIXED_ENV_COUNT+WINE64_PROFILE_ENV_CAPACITY];
    _Static_assert(PW_GAME_DEBUG_ENV_MAX==5 && sizeof(extra)/sizeof(*extra)==29 &&
                   WINE64_FIXED_ENV_COUNT+WINE64_PROFILE_ENV_CAPACITY<=PW_WINE_START_MAX_ENV,"capacity");
    assert(debug_count<=5);
''' + rows + r'''
    for(unsigned i=22;i<config.extra_env_count;i++){
        if(!strcmp(extra[i].name,"DXVK_CONFIG")){assert(cap&&!strcmp(extra[i].value,cap));cap=NULL;}
        if(!strcmp(extra[i].name,"PW_DEATHLOOP_LOAD")){assert(load&&!strcmp(extra[i].value,load));load=NULL;}
    }
    assert(!cap&&!load);
    return restart_host;
}
#define DRIVER {"PW_VK_DRIVER","deathloop"}
#define GAME "Z:\\Bin/DeAtHlOoP.ExE"
#define OLD "dxgi.maxDeviceMemory=6144"
#define NEW "dxgi.maxDeviceMemory=4096"
#define ROWS(...) (PwGameEnv[]){__VA_ARGS__}
int main(void){
    run(GAME,ROWS(DRIVER,{"PW_SUD","1"},{"PW_SUD_FAST","31"},{"VKD3D_DEATHLOOP_TIER2","1"},{"LC_ALL","pl_PL.UTF-8"}),5,NEW,"1");
    run(GAME,ROWS({"PW_DEATHLOOP_MEM","0"},DRIVER),2,OLD,"1");
    run(GAME,ROWS(DRIVER,{"PW_DEATHLOOP_MEM","budget"}),2,"dxgi.maxDeviceMemory=5120;dxgi.dlBudget=4096","1");
    run(GAME,ROWS(DRIVER,{"PW_DEATHLOOP_MEM","dedicated"}),2,"dxgi.maxDeviceMemory=5120;dxgi.dlDedicated=4096","1");
    run(GAME,ROWS(DRIVER,{"PW_DEATHLOOP_MEM","budget"},{"DXVK_CONFIG","custom"}),3,"custom","1");
    run(GAME,ROWS(DRIVER,{"PW_DEATHLOOP_LOAD","0"}),2,NEW,"0");
    run(GAME,ROWS(DRIVER,{"PW_DEATHLOOP_MEM","1"},{"DXVK_CONFIG","dxgi.maxFrameRate=30"}),3,"dxgi.maxFrameRate=30","1");
    run(GAME,ROWS({"DXVK_CONFIG","dxgi.maxDeviceMemory=4096"},DRIVER,{"PW_DEATHLOOP_MEM","0"}),3,"dxgi.maxDeviceMemory=4096","1");
    run("X:\\OtherDeathloop.exe",ROWS(DRIVER),1,NULL,NULL);
    run("Deathloop.exe",ROWS({"PW_SUD","1"}),1,NULL,NULL);
    assert(run("Control.exe",ROWS({"PW_VK_DRIVER","remedy"},{"DXVK_CONFIG",OLD}),2,OLD,NULL));
}
''')


class Runtime47(unittest.TestCase):
    def work(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        return Path(tmp.name)

    def test_rows_without_cache(self):
        # Preimage from the published diffs, even on a fresh checkout.
        code = apply_to_file(TITLE, excerpt(), next(PATCHES.glob('0180-*')).read_text())
        diff = next(PATCHES.glob('0181-*')).read_text()
        code = apply_to_file(TITLE, code, file_hunks(diff, TITLE, 2, 4, 5, 6))
        profile_test(code, f'#include "{ROOT}/third_party/prospero-win-parsers/src/pw_game_profile.h"\n'
                           'typedef PwGameEnv PwWineStartEnv; enum { PW_WINE_START_MAX_ENV=32 };\n')

    def test_one_manual_row(self):
        from tests import test_game_launch as launch
        game = launch.GameLaunchTests()
        game.setUpClass()
        self.addCleanup(game.tearDownClass)
        game.setUp()
        self.addCleanup(game.tearDown)
        game.deathloop_kit()
        game.local_dir = game.local_game(exe='Deathloop.exe')
        for row in ('PW_DEATHLOOP_CS=0', 'PW_DEATHLOOP_HEAP=0', 'PW_DEATHLOOP_MEM=0', 'PW_DEATHLOOP_MEM=budget',
                    'PW_DEATHLOOP_MEM=dedicated', 'PW_DEATHLOOP_LOAD=0', 'DXVK_CONFIG=dxgi.maxDeviceMemory=5120',
                    'PW_SHOW_PS5STEAM=1', 'PW_TS4_DMEM=0', 'PW_GUARD_PIECES=0'):
            self.assertEqual(game.h('override', appid=launch.LOCAL_ID, sud=1, env_a=row)['rc'], 0)
            self.assertCountEqual(game.remedy_prepare('Deathloop.exe')[1], [row, 'PW_SUD=1', 'PW_VK_DRIVER=deathloop',
                                                                          'VKD3D_DEATHLOOP_TIER2=1', 'PW_SUD_FAST=31'])
        for exe, row, last in [('CONTROLResonant.exe', 'PW_GUARD_PIECES=0', 'PW_CHILDREN=1'),
                               ('AlanWake2.exe', 'PW_GUARD_PIECES=0+children', 'VKD3D_DISABLE_EXTENSIONS=VK_EXT_mesh_shader')]:
            game.fresh()
            game.remedy_kit()
            game.local_dir = game.local_game(exe=exe)
            self.assertEqual(game.h('override', appid=launch.LOCAL_ID, env_a=row)['rc'], 0)
            self.assertCountEqual(game.remedy_prepare(exe)[1], [row, 'PW_VK_DRIVER=remedy', 'VKD3D_INDIRECT_ROOT=1',
                                                               game.MEMORY, last])

    def test_fork_and_guard(self):
        work = self.work()
        replay(work, ROOT / '.local/fork', LOCK['revision'], [],
               fork_patches(181))
        title = (work / TITLE).read_text()
        # 0181's original diagnostic used no range queries. test_runtime47_guard covers 0184.
        ranges = (work / 'tests/test_pw_direct_ranges.c').read_text()
        ctest(ranges.replace('#include "../', f'#include "{work}/') + f'''
#include "{work}/src/pw_memory_guard.c"
#include "{work}/wine/ps5/pw_radv_direct.c"
''')
        self.assertNotIn('pw_direct_walk_detail', next(PATCHES.glob('0181-*')).read_text())
        profile_test(title, f'#include "{work}/src/pw_game_profile.h"\n#include "{work}/src/pw_wine_start.h"\n')
        self.assertIn('deathloop_memory(vf, largest_mib);', title)
        self.assertIn('setenv("PS5PCGL_DL_PROBE", "1", 1)', title)
        self.assertIn('pw_prx_lookup(start.descriptor, "__wine_ps5_try_memory_stats")', title)
        ctest(f'#include "{work}/wine/ps5/pw_direct_ranges.h"\n' + r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define PW_GUARD_UNKNOWN UINT32_MAX
static uint64_t guard_samples=1;
static unsigned wine(uint64_t *out,unsigned n){assert(n==28);out[21]=2048;out[27]=1024;return n;}
static unsigned gpu(uint64_t *out,unsigned n,int place){assert(n==14&&!place);out[0]=3072;out[2]=2048;return n;}
typedef struct {unsigned (*direct)(uint64_t*,unsigned,int);} VulkanFrames;
static char log_line[512];
#define PS5LOG_LOG(...) snprintf(log_line,sizeof(log_line),__VA_ARGS__)
''' + function(title, 'static long long direct_kib(') +
              title[title.index('static int deathloop_samples;'):title.index('/* One sample, at most once a second: frames')] + r'''
int main(void){
    VulkanFrames vf={gpu};
    deathloop_memory(&vf,64);assert(!*log_line);
    deathloop_samples=1;deathloop_wine=wine;
    deathloop_memory(&vf,64);
    assert(strstr(log_line,"largest_mib=64 wine_kib=2")&&!strstr(log_line,"free_kib"));
    assert(strstr(log_line,"heap_kib=1 prx_kib=3 bo_kib=2"));
    *log_line=0;guard_samples++;deathloop_memory(&vf,800);assert(!*log_line);
    deathloop_memory(&vf,512);assert(strstr(log_line,"largest_mib=512"));
    guard_samples=6;vf.direct=NULL;deathloop_wine=NULL;
    deathloop_memory(&vf,PW_GUARD_UNKNOWN);assert(strstr(log_line,"largest_mib=-1 wine_kib=-1"));
    assert(strstr(log_line,"prx_kib=-1 bo_kib=-1"));
}
''')

    def test_scheduling_default_and_marker(self):
        work = self.work()
        replay(work, ROOT / '.local/fork', LOCK['revision'], [],
               fork_patches(181))
        title = (work / TITLE).read_text()
        runtime = title[title.index('            PwGameEnv runtime_env['):title.index('            PS5LOG_LOG("PW_WINE64 runtime thread_')]
        body = r'''
static void check(const char *text, int expected){
    PwGameProfile profile;
    const PwGameProfile *game=&profile;
    struct {size_t extra_env_count;} config={0};
    PwWineStartEnv extra[PW_GAME_RUNTIME_ENV_MAX];
    assert(parse(text,&profile)==PW_OK);
    assert(game->runtime.thread_scheduling==(expected==1));
''' + runtime + r'''
    int value=-1;
    for(size_t i=0;i<config.extra_env_count;i++)
        if(!strcmp(extra[i].name,"WINE_PS5_SCHED")){assert(value==-1);value=atoi(extra[i].value);}
    assert(value==expected);
}
#define DL "[application]\nid = trial\nname = DL\nexecutable = C:\\Bin\\DeAtHlOoP.ExE\n" \
           "working_directory = C:\\Bin\nprefix = default\nruntime = wine-wow64\narchitecture = pe64\ngraphics = dxvk\n"
int main(void){
    original_tests();
    check(APP,-1);check(APP "[runtime]\nthread_scheduling = false\n",-1);
    check(APP "[runtime]\nthread_scheduling = 1\n",1);
    check(APP "[debug]\nenv = PW_GUARD_PIECES=0\n",-1);
    check(APP "[debug]\nenv = PW_GUARD_PIECES=0+children\n",-1);
    check(DL,1);check(DL "[runtime]\nshared_input = true\n",1);
    check(DL "[runtime]\nthread_scheduling = 0\nshared_input = true\n",0);
    check(DL "[runtime]\nthread_scheduling = FALSE\n",0);
    check(DL "[runtime]\nthread_scheduling = true\n",1);
    assert(pw_game_is_deathloop("Z:Deathloop.exe")&&pw_game_is_deathloop("x/y/DEATHLOOP.EXE"));
    assert(!pw_game_is_deathloop("OtherDeathloop.exe")&&!pw_game_is_deathloop("deathloop.exe.bak"));
}
'''
        source = (work / 'tests/test_pw_game_profile.c').read_text().replace('int main(void)', 'int original_tests(void)')
        (work / 'tests/scheduling.c').write_text(source + body)
        subprocess.run(['clang', '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        'src/pw_game_profile.c', 'src/pw_app_profile.c', 'tests/scheduling.c', '-o', 'check'],
                       cwd=work, check=True)
        subprocess.run([work / 'check'], check=True, timeout=10)
        self.assertIn(r'if(s->thread_scheduling) add(&t,"thread_scheduling = true\n");',
                      (ROOT / 'src/runtime_prospero.c').read_text())

    def test_dxgi_actual_queries(self):
        work = self.work()
        dx = LOCK['components']['dxvk']
        replay(work, PE / 'dxvk-src', dx['commit'], ['src'],
               [PATCHES / p['file'] for p in dx['patches'][:7]])
        self.check_queries(work, patched=False)
        subprocess.run(['git', 'apply', PATCHES / dx['patches'][7]['file']], cwd=work, check=True,
                       env=dict(OFFLINE, GIT_CEILING_DIRECTORIES=str(work.parent)))
        self.check_queries(work, patched=True)

    def check_queries(self, work, patched):
        code = (work / 'src/dxgi/dxgi_adapter.cpp').read_text()
        heap = (work / 'src/dxvk/dxvk_adapter.cpp').read_text()
        self.assertEqual(4 if patched else 0, code.count('dlMemoryDesc(m_desc)'))
        def method(sig):
            start = code.index(sig)
            return code[start:code.index('\n  }', start)+4].replace('DxgiAdapter::', '') + '\n'
        cpp_test(r'''
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <string>
#include <strings.h>
#define _stricmp strcasecmp
#define STDMETHODCALLTYPE
using UINT64=uint64_t; using VkDeviceSize=uint64_t; using VkMemoryHeapFlags=unsigned;
using UINT=unsigned; using HRESULT=int; using DXGI_MEMORY_SEGMENT_GROUP=int;
enum {S_OK=0, E_INVALIDARG=-1, DXGI_ERROR_INVALID_CALL=-2,
      DXGI_MEMORY_SEGMENT_GROUP_LOCAL=0,DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL=1,
      VK_MEMORY_HEAP_DEVICE_LOCAL_BIT=1,VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU=1};
#define FAILED(x) ((x)<0)
constexpr uint64_t M=1ull<<20;
uint64_t tick=0;
uint64_t GetTickCount64(){return tick;}
namespace env {std::string driver,game;std::string getEnvVar(const char*){return driver;}
std::string getExeName(){return game;} bool x86=false; bool is32BitHostPlatform(){return x86;}}
namespace str {template<class... T> int format(T...){return 1;}}
namespace Logger {int lines;void info(int){++lines;}}
struct DXGI_QUERY_VIDEO_MEMORY_INFO {UINT64 Budget,CurrentUsage,AvailableForReservation,CurrentReservation;};
struct DXGI_ADAPTER_DESC3 {UINT64 DedicatedVideoMemory,SharedSystemMemory;};
struct VkMemoryHeap {VkDeviceSize size;unsigned flags;};
struct {unsigned memoryHeapCount;VkMemoryHeap memoryHeaps[2];} memoryProp={2,{{4096*M,0},{8192*M,1}}};
struct {int deviceType;} deviceProp={1};
struct DxvkAdapterMemoryInfo {unsigned heapCount;struct {unsigned heapFlags;uint64_t heapSize,memoryAllocated,memoryBudget;} heaps[2];};
struct DxgiOptions {uint64_t maxDeviceMemory,maxSharedMemory,dlBudget=0,dlDedicated=0;};
struct Model {
    Model *m_factory=this,*m_adapter=this;
    DxgiOptions options={6144*M,0};
    DxgiOptions *GetOptions(){return &options;}
    UINT64 m_memReservation[2]={};
    DXGI_ADAPTER_DESC3 m_desc={};
    bool isLinkedToDGPU(){return false;}
    DXGI_ADAPTER_DESC3 desc(){
        auto options=GetOptions();
''' + code[code.index('    // Get amount of video memory'):code.index('    desc.VendorId ')] + r'''
        return {deviceMemory,sharedMemory};
    }
    bool m_hasMemoryBudget=true;
    struct {std::atomic<uint64_t> allocated,used;} m_memoryStats[2]={};
    struct {uint64_t heapBudget[2],heapUsage[2];} memBudget={{300*M,7200*M},{0,6800*M}};
    DxvkAdapterMemoryInfo getMemoryHeapInfo(){
        struct {decltype(memoryProp) memoryProperties;} memProps={memoryProp};
''' + heap[heap.index('    DxvkAdapterMemoryInfo info ='):heap.index('    return info;')+len('    return info;')] + r'''
    }
''' + (method('  static bool dlMemoryTrial(') + method('  static bool dlMemorySample(') + method('  static void dlMemoryDesc(') if patched else '') +
                 method('  HRESULT STDMETHODCALLTYPE DxgiAdapter::GetDesc3(') +
                 method('  HRESULT STDMETHODCALLTYPE DxgiAdapter::QueryVideoMemoryInfo(') +
                 method('  HRESULT STDMETHODCALLTYPE DxgiAdapter::SetVideoMemoryReservation(') + r'''
};
int main(int argc,char **argv){
    assert(argc==4);
    env::driver=argv[1];env::game=argv[2];int on=argv[3][0]-'0';
    Model m; DXGI_QUERY_VIDEO_MEMORY_INFO q;DXGI_ADAPTER_DESC3 d;
    m.m_desc=m.desc();assert(!m.GetDesc3(&d)&&d.DedicatedVideoMemory==6144*M&&d.SharedSystemMemory==4064*M);
    assert(m.QueryVideoMemoryInfo(1,0,&q)==E_INVALIDARG&&m.QueryVideoMemoryInfo(0,2,&q)==E_INVALIDARG);
    assert(!m.QueryVideoMemoryInfo(0,0,&q)&&q.Budget==6144*M&&q.CurrentUsage==6800*M&&q.AvailableForReservation==3072*M);
    assert(!m.SetVideoMemoryReservation(0,0,3072*M)&&m.SetVideoMemoryReservation(0,0,3072*M+1)==DXGI_ERROR_INVALID_CALL);
    assert(!m.QueryVideoMemoryInfo(0,0,&q)&&q.CurrentReservation==3072*M&&Logger::lines==2*on);
    assert(!m.QueryVideoMemoryInfo(0,1,&q)&&q.Budget==300*M&&q.AvailableForReservation==2048*M&&!q.CurrentUsage);
    m.options.maxDeviceMemory=5120*M;m.m_desc=m.desc();
    assert(!m.GetDesc3(&d)&&d.DedicatedVideoMemory==5120*M);
    m.options.maxDeviceMemory=4096*M;
    assert(m.desc().DedicatedVideoMemory==4096*M&&!m.QueryVideoMemoryInfo(0,0,&q));
    assert(q.Budget==4096*M&&q.CurrentUsage==6800*M&&q.AvailableForReservation==2048*M);
    m.options.maxDeviceMemory=5120*M;
    m.options.dlBudget=4096*M;
    assert(m.desc().DedicatedVideoMemory==5120*M&&!m.QueryVideoMemoryInfo(0,0,&q));
    assert(q.Budget==(on?4096:5120)*M&&q.CurrentUsage==6800*M&&q.AvailableForReservation==2560*M);
    assert(!m.QueryVideoMemoryInfo(0,1,&q)&&q.Budget==300*M);
    m.options.dlBudget=0;m.options.dlDedicated=4096*M;
    assert(m.desc().DedicatedVideoMemory==(on?4096:5120)*M&&!m.QueryVideoMemoryInfo(0,0,&q));
    assert(q.Budget==5120*M&&q.CurrentUsage==6800*M&&q.AvailableForReservation==2560*M);
    m.options.dlDedicated=0;
    m.m_memoryStats[1].allocated=400*M;m.m_memoryStats[1].used=80*M;
    assert(!m.QueryVideoMemoryInfo(0,0,&q)&&q.Budget==5120*M&&q.CurrentUsage==6480*M&&q.AvailableForReservation==2560*M);
    tick=5000;m.memBudget.heapBudget[1]=4800*M;
    assert(!m.QueryVideoMemoryInfo(0,0,&q)&&q.Budget==4800*M&&Logger::lines==4*on);
    m.options.maxDeviceMemory=0;m.m_hasMemoryBudget=false;
    assert(m.desc().DedicatedVideoMemory==8160*M);
    assert(!m.QueryVideoMemoryInfo(0,0,&q)&&q.CurrentUsage==80*M&&q.Budget==8192*M&&Logger::lines==5*on);
    // Execute DXVK's 32-bit descriptor clamp separately from the UINT64 budget API.
    env::x86=true;
    m.options.dlBudget=m.options.dlDedicated=1024*M;
    m.m_desc=m.desc();
    assert(!m.GetDesc3(&d)&&d.DedicatedVideoMemory==(on?1024:3072)*M&&d.SharedSystemMemory==3072*M);
    assert(!m.QueryVideoMemoryInfo(0,0,&q)&&q.CurrentUsage==80*M&&q.Budget==(on?1024:8192)*M);
    assert(!m.QueryVideoMemoryInfo(0,1,&q)&&q.Budget==4096*M&&!q.CurrentUsage);
    if(!on)assert(!Logger::lines);
}
''', patched)

    def test_driver_accounting_and_retire(self):
        work = self.work()
        replay(work, ROOT / '.local/resonant/src/mesa', '8f9fca0c4874805db31bb8ef5daa1b04a0ea2c69',
               ['src/amd', 'src/util', 'src/vulkan'],
               private_series('radv'))
        platform = (work / WS / 'radv_ps5_platform.c').read_text()
        bo = (work / WS / 'radv_ps5_bo.c').read_text()
        pdev = (work / 'src/amd/vulkan/radv_physical_device.c').read_text()
        self.assertNotIn('heap_info->allocated_vram = driver;', pdev)
        self.assertIn('heap_info->allocated_vram_vis = driver;', pdev)
        ctest(f'#define __PROSPERO__ 1\n#include "{work}/src/util/pw_dl_live.h"\n'
              f'#include "{work / WS}/radv_ps5_platform.h"\n' + r'''
#include <inttypes.h>
#include <stdio.h>
#include <assert.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#define ARRAY_SIZE(x) (sizeof(x)/sizeof(x[0]))
#define MAX2(x,y) ((x)>(y)?(x):(y))
#define simple_mtx_t pthread_mutex_t
#define simple_mtx_lock pthread_mutex_lock
#define simple_mtx_unlock pthread_mutex_unlock
#define SIMPLE_MTX_INITIALIZER PTHREAD_MUTEX_INITIALIZER
#define p_atomic_add(v,i) (void)__atomic_add_fetch(v,i,__ATOMIC_ACQ_REL)
#define p_atomic_read(v) __atomic_load_n(v,__ATOMIC_ACQUIRE)
#define p_atomic_set(v,i) __atomic_store_n(v,i,__ATOMIC_RELEASE)
#define p_atomic_cmpxchg(v,a,b) __sync_val_compare_and_swap(v,a,b)
#define p_atomic_inc_return(v) __atomic_add_fetch(v,1,__ATOMIC_ACQ_REL)
struct list_head {int x;};
#define list_for_each_entry(T,v,l,k) for(T *v=model;v;v=NULL)
''' + platform[platform.index('struct radv_ps5_piece {'):platform.index('/* Tracks the pieces')] + r'''
static struct radv_ps5_pieces *model;
static simple_mtx_t radv_ps5_pieces_lock=SIMPLE_MTX_INITIALIZER;
''' + function(platform,'static bool\nradv_ps5_piece_idle(') + function(platform,'void\nradv_ps5_sparse_usage(') + r'''
enum radeon_bo_domain {RADEON_DOMAIN_VRAM=1,RADEON_DOMAIN_GTT=2};
enum radeon_bo_flag {RADEON_FLAG_32BIT=1,RADEON_FLAG_VIRTUAL=2,RADEON_FLAG_REPLAYABLE=4,RADEON_FLAG_ZERO_VRAM=8};
typedef int VkResult;
enum {VK_SUCCESS,VK_ERROR_OUT_OF_HOST_MEMORY,VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS,VK_ERROR_OUT_OF_DEVICE_MEMORY};
struct radeon_winsys_bo {uint64_t va,size,obj_id;unsigned initial_domain,is_local,use_global_list;};
struct radv_ps5_bo {struct radeon_winsys_bo base;struct radv_ps5_memory memory;void *ws,*placed;int flags,sparse,imported;};
struct radv_ps5_queue {uint64_t submitted_seq;simple_mtx_t submit_lock;};
struct radv_ps5_winsys {struct radv_ps5_queue *queue;uint64_t allocated_vram,allocated_gtt;};
#define radeon_winsys radv_ps5_winsys
#define radv_ps5_winsys(ws) (ws)
#define radv_ps5_bo(p) ((struct radv_ps5_bo *)(p))
struct util_dynarray {size_t size;uint64_t data[1024];};
#define util_dynarray_element(a,T,i) (((T*)(a)->data)+(i))
#define util_dynarray_foreach(a,T,e) for(T *e=(T*)(a)->data;e<util_dynarray_element(a,T,(a)->size/sizeof(T));++e)
#define util_dynarray_append(a,v) do {memcpy((char*)(a)->data+(a)->size,&v,sizeof(v));(a)->size+=sizeof(v);} while(0)
#define OS_TIMEOUT_INFINITE UINT64_MAX
static uint64_t mock_completed,now;
static int fails,waits,disposals;
#define radv_ps5_queue_poll(q) ((void)(q),mock_completed)
#define radv_ps5_queue_wait_seq(q,n,t) ((void)(q),waits++,mock_completed=(n),true)
uint64_t radv_ps5_now_ns(void){return now;}
static uint64_t largest=1024ull<<20,ready,heap_ready;
static unsigned drains,ages;
uint64_t radv_ps5_memory_available_bytes(void){return largest;}
uint64_t pw_dl_cs_trim(int all){
    if(!all){ages++;return 0;}
    drains++;uint64_t result=ready;ready=0;return result;
}
bool radv_ps5_memory_alloc(uint64_t n,uint64_t align,bool window,struct radv_ps5_memory *out){
    assert(align);if(fails){fails--;return false;}
    *out=(struct radv_ps5_memory){.cpu=malloc(n),.bytes=n,.chunk_count=window?0:3};return true;
}
#define radv_ps5_memory_alloc_replayable(n,a,w,r,o) ((void)(r),radv_ps5_memory_alloc(n,a,w,o))
#define radv_ps5_vrange_reserve(n,w,r,v,o) ((void)(w),(void)(r),(o)->bytes=(n),true)
#define radv_ps5_vrange_release(m) ((void)(m))
#define radv_ps5_vrange_count_memory(m,d) ((void)0)
#define radv_ps5_memory_free(m) (disposals++,free((m)->cpu))
#define radv_ps5_vrange_sweep_due() false
#define radv_ps5_vrange_run_short() false
#define radv_ps5_vrange_sweep_cancel() assert(0)
#define radv_ps5_vrange_sweep() assert(0)
#define radv_ps5_cpu_flush(c,n) ((void)0)
#define radv_ps5_memory_unmap_at(a,n,r) assert(0)
static char line[512],arena_line[512],live_line[512],host_line[512],cs_line[512];
static unsigned logs,samples,complete=1;
static int expect_small=1,expect_trim=1;
#define fprintf(f,...) do { \
    int wrote=snprintf(line,sizeof(line),__VA_ARGS__);assert(wrote>0&&wrote<512);logs++; \
    if(strstr(line,"PW_DL arena "))strcpy(arena_line,line); \
    if(strstr(line,"PW_DL live "))strcpy(live_line,line); \
    if(strstr(line,"PW_DL host "))strcpy(host_line,line); \
    if(strstr(line,"PW_DL cs "))strcpy(cs_line,line); \
} while(0)
#define PW_DL_PLATFORM_HEAP 1
struct ps5_heap_stats {size_t mapped_bytes,peak_bytes;unsigned arenas,segments;unsigned long long libc_fallbacks;};
static void ps5_heap_stats(struct ps5_heap_stats *s){s->mapped_bytes=100663296+pw_dl_get(DL_CS_MAPPED);s->arenas=2;}
static unsigned pw_dl_heap_sample(int small,int trim,size_t *used,size_t *avail,size_t *returned){
    if(trim==2){assert(small==-1);*returned=heap_ready;heap_ready=0;return 2;}
    assert(small==expect_small&&trim==expect_trim);
    samples++;*used=33554432;*avail=complete==2?10:67108864;*returned=0;
    return complete?2:1;
}
''' + bo[bo.index('uint64_t radv_ps5_allocated_bytes;'):bo.index('static void *\nradv_ps5_buffer_map(')] + r'''
int main(void){
    struct radv_ps5_queue q={.submitted_seq=5};
    struct radv_ps5_winsys ws={.queue=&q};
    struct radeon_winsys_bo *a,*b,*c;
    uint64_t idle,bound;
    model=calloc(1,sizeof(*model)+3*sizeof(model->piece[0]));model->count=3;
    model->piece[0].mapped=model->piece[1].mapped=true;
    model->piece[1].bound[0]=5;model->piece[1].bound[1]=1;
    radv_ps5_sparse_usage(&idle,&bound);
    assert(idle==2<<20&&bound==3*16384);
    unsetenv("PW_DEATHLOOP_HEAP");
    unsetenv("PS5PCGL_DL_PROBE");dl_report(0,false);assert(!*line&&!samples);
    pw_dl_add(DL_PIPES,3);pw_dl_add(DL_SHADER_BYTES,700);pw_dl_add(DL_CS,2000);
    setenv("PS5PCGL_DL_PROBE","1",1);now=5000000000ull;
    assert(!radv_ps5_buffer_create(&ws,1024,16,1,0,0,0,&a));
    assert(!radv_ps5_buffer_create(&ws,2048,16,2,1,0,0,&b));
    assert(!radv_ps5_buffer_create(&ws,1ull<<35,16,1,2,0,0,&c));
    assert(dl_vram==1024&&dl_gtt==2048&&dl_window==2048&&dl_multi==1024&&radv_ps5_allocated_bytes==3072);
    assert(strstr(line,"vram=1024 gtt=0")&&strstr(line,"idle_va=2097152 bound_va=49152"));
    assert(strstr(line,"platform_heap=100663296")&&logs==5&&samples==1&&ages==2);
    assert(strstr(arena_line,"small=1 mapped=100663296 used=33554432 free=67108864"));
    assert(strstr(live_line,"pipelines=3")&&strstr(live_line,"shader_bytes=700"));
    assert(strstr(host_line,"cs=2000"));
    assert(strstr(cs_line,"streams=0 capacity=2000 recent=0"));
    expect_small=0;setenv("PW_DEATHLOOP_HEAP","0",1);
    complete=0;now+=5000000000ull;dl_report(0,false);
    assert(strstr(arena_line,"small=0")&&strstr(arena_line,"used=-1 free=-1"));
    complete=2;now+=5000000000ull;dl_report(0,false);
    assert(strstr(arena_line,"used=-1 free=-1")&&samples==3);
    expect_trim=0;
    radv_ps5_buffer_destroy(&ws,c);radv_ps5_buffer_destroy(&ws,a);
    assert(!dl_vram&&!dl_multi&&dl_pending==1024&&!dl_returned&&!disposals);
    fails=1;
    assert(!radv_ps5_buffer_create(&ws,4096,16,1,0,0,0,&a));
    assert(waits==1&&disposals==1&&!dl_pending&&dl_returned==1024);
    radv_ps5_buffer_destroy(&ws,b);radv_ps5_buffer_destroy(&ws,a);
    assert(!radv_ps5_allocated_bytes&&!dl_pending&&!dl_window&&!dl_gtt&&disposals==3);
    fails=1;
    assert(radv_ps5_buffer_create(&ws,4096,16,1,0,0,0,&a)==VK_ERROR_OUT_OF_DEVICE_MEMORY);
    assert(!a&&strstr(line,"refused=4096 map=0")&&waits==1);
    assert(drains==2&&!pw_dl_get(DL_CS_RETRIES));
    ready=1<<20;fails=1;
    assert(!radv_ps5_buffer_create(&ws,4096,16,1,0,0,0,&a));
    assert(drains==3&&waits==1&&pw_dl_get(DL_CS_RETRIES)==1);
    radv_ps5_buffer_destroy(&ws,a);
    heap_ready=4<<20;fails=3;
    assert(radv_ps5_buffer_create(&ws,4096,16,1,0,0,0,&a)==VK_ERROR_OUT_OF_DEVICE_MEMORY);
    assert(!a&&fails==1&&drains==4&&pw_dl_get(DL_CS_RETRIES)==2&&dl_heap_returned==4<<20);
    assert(radv_ps5_buffer_create(&ws,4096,16,1,0,0,42,&a)==VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS);
    assert(drains==4&&!a&&!fails);
    complete=1;largest=512ull<<20;
    pw_dl_add(DL_CS_MAPPED,1<<20);pw_dl_add(DL_CS_BUSY,81920);
    now+=5000000000ull;dl_report(0,false);
    assert(drains==5&&strstr(arena_line,"mapped=101711872 used=33636352 free=68075520"));
    unsetenv("PS5PCGL_DL_PROBE");largest=900ull<<20;
    radv_ps5_allocated_bytes=600ull<<20;now+=5000000000ull;dl_report(0,false);
    radv_ps5_allocated_bytes=0;now+=5000000000ull;dl_report(0,false);
    assert(drains==6);
    free(model);
}
''')

    def core(self):
        work = self.work()
        core = LOCK['components']['vkd3d_proton']
        replay(work, Path(os.getenv('VKD3D_SRC', PE / 'vkd3d-proton-src')), core['commit'],
               [VK, 'include/private'], [PATCHES / p['file'] for p in core['patches']] +
               private_series('vkd3d'))
        return work / VK

    def test_core_device_oom(self):
        work = self.core()
        m = (work / 'memory.c').read_text()
        d = (work / 'device.c').read_text()
        gate = d[d.index('    pw_deathloop ='):d.index('    vkd3d_get_env_var("VKD3D_CONFIG"', d.index('    pw_deathloop ='))]
        self.assertIn('type_mask, &flags_info, true, false, &allocation->device_allocation)', m)
        self.assertIn('type_mask, &import_info, true, false, allocation)', m)
        self.assertIn('if (vkd3d_memory_chunk_is_free(allocation->chunk))', m)
        ctest(r'''
#include <inttypes.h>
#include <pthread.h>
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))
static bool pw_deathloop,pw_trim,pw_stats,pw_load;
static bool vkd3d_get_env_var(const char *k,char *v,size_t n){
    if(!getenv(k))return false;
    assert(strlen(getenv(k))<n);strcpy(v,getenv(k));return true;
}
#define ascii_strcasecmp strcasecmp
#define vkd3d_get_program_name(v) (strcpy(v,name),1)
static bool gate(const char *name){
    char config[128];
''' + gate + r'''
    return pw_trim;
}
enum { VKD3D_MAX_SCRATCH_BUFFER_COUNT=128,VKD3D_SCRATCH_POOL_KIND_COUNT=3,
       D3D12_HEAP_TYPE_READBACK=3,D3D12_HEAP_TYPE_UPLOAD=2,D3D12_HEAP_TYPE_GPU_UPLOAD=5,
       VKD3D_CONFIG_FLAG_LOG_MEMORY_BUDGET=1,vkd3d_config_flags=0,
       VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT=1,VK_MEMORY_PROPERTY_HOST_CACHED_BIT=8,
       VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO=5,VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT=6,
       VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR=7,
       VK_SUCCESS=0,VK_ERROR_OUT_OF_DEVICE_MEMORY=-2,E_OUTOFMEMORY=-1,S_OK=0 };
typedef uint64_t VkDeviceSize;
typedef uint32_t VkMemoryPropertyFlags;
typedef int HRESULT,VkResult;
typedef struct VkBaseInStructure {int sType;const struct VkBaseInStructure *pNext;} VkBaseInStructure;
typedef struct {int sType;void *pNext;uint64_t allocationSize;uint32_t memoryTypeIndex;} VkMemoryAllocateInfo;
typedef struct VkPhysicalDeviceMemoryProperties {
    unsigned memoryTypeCount;
    struct {unsigned propertyFlags,heapIndex;} memoryTypes[2];
    struct {uint64_t size;} memoryHeaps[2];
} VkPhysicalDeviceMemoryProperties;
struct vkd3d_device_memory_allocation {int vk_memory;unsigned vk_memory_type;uint64_t size;};
struct vkd3d_memory_allocation {struct vkd3d_device_memory_allocation device_allocation;int heap_type;};
struct vkd3d_scratch_buffer {struct vkd3d_memory_allocation allocation;};
struct d3d12_device_scratch_pool {struct vkd3d_scratch_buffer scratch_buffers[128];size_t scratch_buffer_count,block_size;};
struct vkd3d_memory_chunk {struct {struct {uint64_t size;} resource;} allocation;
    struct {uint64_t length;} free_ranges[2];size_t free_ranges_count;};
struct vkd3d_memory_allocator {pthread_mutex_t mutex;struct vkd3d_memory_chunk *chunks[2];size_t chunks_count;};
struct vkd3d_vk_device_procs {int (*vkAllocateMemory)(int,VkMemoryAllocateInfo*,void*,int*);};
struct vkd3d_memory_info {
    uint32_t rebar_budget_mask;
    pthread_mutex_t budget_lock;
    uint64_t type_current[2],rebar_budget,rebar_current;
    struct {int rt_ds_type_mask,sampled_type_mask,buffer_type_mask;} fallback_domain;
};
struct d3d12_device {
    pthread_mutex_t mutex;
    struct d3d12_device_scratch_pool scratch_pools[3];
    struct vkd3d_memory_allocator memory_allocator;
    VkPhysicalDeviceMemoryProperties memory_properties;
    struct vkd3d_vk_device_procs vk_procs;
    struct vkd3d_memory_info memory_info;
    struct {struct {uint64_t maxMemoryAllocationSize;} vulkan_1_1_properties;
            struct {bool pageableDeviceLocalMemory;} pageable_device_memory_features;} device_info;
    int vk_device;
};
union vkd3d_address_binding_report_resource_info {struct {unsigned memory_type_index;} memory;};
static unsigned vkd3d_bitmask_iter32(unsigned *m){assert(*m);unsigned i=__builtin_ctz(*m);*m&=*m-1;return i;}
#define vkd3d_bitmask_tzcnt32(m) ((m)?__builtin_ctz(m):32)
#define FAILED(hr) ((hr)<0)
#define VK_CALL(call) (vk_procs->call)
#define vkd3d_address_binding_tracker_mark_user_thread() ((void)0)
#define vkd3d_address_binding_tracker_active(x) false
#define vkd3d_address_binding_tracker_assign_info(a,b,c,d) ((void)(d))
#define vkd3d_queue_timeline_trace_register_instantaneous(a,b,c) (success++)
#define vkd3d_report_memory_budget(x) assert(0)
#define WARN(...) ((void)0)
#define ERR(...) (errors++)
#define FIXME(...) assert(0)
#define INFO(...) snprintf(line,sizeof(line),__VA_ARGS__)
#define vkd3d_get_current_time_ns() mock_now
static int count,success,errors,failures,freed,types[16],error_code=-2;
static uint64_t mock_now;
static char line[256];
static int alloc(int device,VkMemoryAllocateInfo *info,void *cb,int *memory){
    assert(device==7&&!cb&&info->allocationSize==16777216);
    types[count++]=info->memoryTypeIndex;
    if(failures){--failures;return error_code;}
    *memory=88;return 0;
}
static void vkd3d_free_memory(struct d3d12_device *d,struct vkd3d_memory_allocator *a,const struct vkd3d_memory_allocation *p){
    assert(a==&d->memory_allocator&&p->device_allocation.size==1048576);
    assert(!pthread_mutex_trylock(&d->mutex));pthread_mutex_unlock(&d->mutex);
    assert(!pthread_mutex_trylock(&a->mutex));pthread_mutex_unlock(&a->mutex);
    ++freed;
}
''' + m[m.index('static bool pw_can_retry('):m.index('static HRESULT vkd3d_import_host_memory(')] +
              m[m.index('static uint64_t pw_backing'):m.index('static void vkd3d_memory_allocation_free(')] +
              function(m, 'static void pw_memory_sample(') + r'''
#define REQUEST(mask,next) vkd3d_allocate_device_memory(&d,16777216,1,mask,next,false,&a)
int main(void){
    struct d3d12_device d={.vk_device=7,.vk_procs={alloc},.memory_properties={.memoryTypeCount=2,.memoryTypes={{1,1},{6,0}}}};
    struct vkd3d_device_memory_allocation a={0};
    pthread_mutex_init(&d.mutex,NULL);pthread_mutex_init(&d.memory_allocator.mutex,NULL);
    pthread_mutex_init(&d.memory_info.budget_lock,NULL);
    d.device_info.vulkan_1_1_properties.maxMemoryAllocationSize=1ull<<30;
    setenv("PW_VK_DRIVER","deathloop",1);setenv("VKD3D_DEATHLOOP_TIER2","1",1);unsetenv("PW_DEATHLOOP_MEM");
    assert(!gate("OtherDeathloop.exe")&&gate("Deathloop.exe"));
    setenv("PW_VK_DRIVER","remedy",1);assert(!gate("Deathloop.exe"));setenv("PW_VK_DRIVER","deathloop",1);
    unsetenv("PW_FPS_LIMIT");unsetenv("WINE_PS5_SCHED");setenv("PW_DEATHLOOP_LOAD","1",1);
    assert(gate("Deathloop.exe")&&!pw_load);
    setenv("WINE_PS5_SCHED","0",1);assert(gate("Deathloop.exe")&&!pw_load);
    setenv("WINE_PS5_SCHED","1",1);assert(gate("Deathloop.exe")&&pw_load);
    setenv("PW_FPS_LIMIT","60",1);assert(gate("Deathloop.exe")&&!pw_load);unsetenv("PW_FPS_LIMIT");
    setenv("PW_DEATHLOOP_LOAD","0",1);assert(gate("Deathloop.exe")&&!pw_load);
    setenv("PW_DEATHLOOP_LOAD","stats",1);setenv("PW_DEATHLOOP_MEM","budget",1);assert(gate("Deathloop.exe")&&pw_load);
    setenv("PW_DEATHLOOP_MEM","dedicated",1);assert(gate("Deathloop.exe")&&pw_load);
    setenv("PW_DEATHLOOP_MEM","0",1);assert(!gate("Deathloop.exe"));
    for(int i=0;i<3;i++){
        struct d3d12_device_scratch_pool *p=&d.scratch_pools[i];
        p->block_size=1048576;p->scratch_buffer_count=1;
        p->scratch_buffers[0].allocation.device_allocation.size=1048576;
        p->scratch_buffers[0].allocation.heap_type=i+1;
        pw_account(&p->scratch_buffers[0].allocation,1);
    }
    struct vkd3d_memory_chunk chunk={.allocation.resource.size=16777216,.free_ranges={{16},{32}},.free_ranges_count=2};
    d.memory_allocator.chunks[0]=&chunk;d.memory_allocator.chunks_count=1;
    pw_memory_sample(&d,&d.memory_allocator);
    assert(strstr(line,"other=1048576 upload=1048576 readback=1048576 chunks=16777216 holes=48 cached=3145728"));
    failures=1;assert(FAILED(REQUEST(1,NULL))&&count==1&&!freed);
    setenv("PW_DEATHLOOP_MEM","1",1);assert(gate("DEATHLOOP.EXE"));
    VkBaseInStructure import={7,NULL},next={5,&import};
    failures=1;assert(FAILED(REQUEST(1,&next))&&count==2&&!freed);
    failures=1;error_code=-4;assert(FAILED(REQUEST(1,NULL))&&count==3&&!freed);error_code=-2;
    failures=1;assert(!REQUEST(3,NULL)&&count==5&&types[3]==0&&types[4]==0&&success==1&&freed==3);
    assert(a.vk_memory==88&&a.size==16777216&&strstr(line,"scratch=3145728 result=0"));
    assert(d.memory_allocator.chunks_count==1&&chunk.free_ranges_count==2);
    failures=3;assert(FAILED(REQUEST(3,NULL))&&count==8&&types[5]==0&&types[6]==0&&types[7]==1);
    assert(strstr(line,"scratch=0 result=-2")&&freed==3&&success==1);
    assert(!REQUEST(1,NULL)&&count==9&&success==2);
    failures=1;d.memory_info.rebar_budget_mask=1;d.memory_info.rebar_budget=1ull<<30;
    assert(FAILED(vkd3d_allocate_device_memory(&d,16777216,1,1,NULL,true,&a))&&count==10);
    assert(!pthread_mutex_trylock(&d.memory_info.budget_lock));pthread_mutex_unlock(&d.memory_info.budget_lock);
    for(int i=0;i<3;i++)pw_account(&d.scratch_pools[i].scratch_buffers[0].allocation,-1);
    pw_memory_sample(&d,&d.memory_allocator);assert(strstr(line,"retry"));
    mock_now=5000000000ull;pw_memory_sample(&d,&d.memory_allocator);assert(strstr(line,"other=0 upload=0 readback=0"));
    pthread_mutex_destroy(&d.mutex);pthread_mutex_destroy(&d.memory_allocator.mutex);pthread_mutex_destroy(&d.memory_info.budget_lock);
}
''')

    def test_apu_budget(self):
        work = self.work()
        source = 'src/amd/vulkan/radv_physical_device.c'
        replay(work, ROOT / '.local/resonant/src/mesa', '8f9fca0c4874805db31bb8ef5daa1b04a0ea2c69',
               [source], sorted(PATCHES.glob('deathloop/radv-0022-*')))
        src = (work / source).read_text()
        start = src.index('struct radeon_winsys_heap_info {')
        query = src[start:src.index('\n#else', start)]
        split = src[src.index('         const uint8_t gtt_heap_idx = 0, vram_vis_heap_idx = 1;'):]
        clamp = src[src.index('   /* The heapBudget value must be less'):]
        ctest(r'''
#include <stdint.h>
#include <string.h>
#include <assert.h>
#define RADV_PS5
#define MIN2(a,b) ((a)<(b)?(a):(b))
#define MAX2(a,b) ((a)>(b)?(a):(b))
#define ROUND_DOWN_TO(a,b) ((a)/(b)*(b))
#define M (1ull<<20)
struct properties {struct {uint64_t size;} memoryHeaps[2];unsigned memoryHeapCount;};
struct radv_physical_device {struct properties memory_properties;struct {uint64_t gart_page_size;} info;};
struct budget {uint64_t heapUsage[2],heapBudget[2];};
static uint64_t owned,largest;
#define radv_ps5_winsys_heap_usage(p,a,d) ((void)pdev,*(p)=12288*M,*(a)=largest,*(d)=owned)
''' + query + r'''
static void sample(struct radv_physical_device *pdev,struct budget *memoryBudget){
    struct properties *memory_properties=&pdev->memory_properties;
    struct radeon_winsys_heap_info heap_info;
    radv_query_heap_info(pdev,&heap_info);
''' + split[:split.index('\n      }')] + clamp[:clamp.index('   /* The heapBudget and heapUsage')] + r'''
}
int main(void){
    struct radv_physical_device d={{{{4096*M},{8192*M}},2},{16384}};
    struct budget b={0};
    owned=5600*M;largest=66*M;sample(&d,&b);
    assert(b.heapUsage[1]==owned&&!b.heapUsage[0]&&b.heapBudget[1]==5644*M&&b.heapBudget[0]==22*M);
    largest=2194*M;sample(&d,&b);
    assert(b.heapBudget[1]>6144*M&&b.heapBudget[1]%16384==0&&b.heapBudget[0]+b.heapBudget[1]==owned+largest);
    owned=8200*M;sample(&d,&b);
    assert(b.heapUsage[1]==owned&&b.heapBudget[1]==8192*M);
}
''')

    def test_burst_sizes_types_and_aliases(self):
        core = self.core()
        m = (core / 'memory.c').read_text()
        c = (core / 'command.c').read_text()
        r = (core / 'resource.c').read_text()
        self.assertIn('alloc_info.pw_kind = "heap";', (core / 'heap.c').read_text())
        self.assertIn('alloc_info.pw_kind = "chunk";', m)
        self.assertIn('pw_burst_record(false, allocation->device_allocation.size, allocation->heap_type,', m)
        self.assertIn('pw_burst_record(true, required_size, heap->allocation.heap_type,', r)
        self.assertIn('allocate_info.pw_kind = "staging"', r)
        self.assertEqual(3, r.count('allocate_info.pw_kind = pw_resource_kind(object)'))
        tile = c[c.index('    if (pw_deathloop && pw_bound'):c.index('    d3d12_resource_incref(res);', c.index('    if (pw_deathloop && pw_bound'))]
        ctest(r'''
#include <inttypes.h>
#include <stdio.h>
#include <stdbool.h>
#include <assert.h>
#include <string.h>
#define M (1ull<<20)
#define ARRAY_SIZE(x) (sizeof(x)/sizeof((x)[0]))
static uint64_t now,pw_backing[3];
static char lines[16][256];
static unsigned n;
static uint64_t vkd3d_get_current_time_ns(void){return now;}
#define INFO(...) do {assert(!pw_busy&&n<16);snprintf(lines[n++],256,__VA_ARGS__);} while(0)
enum {VKD3D_RESOURCE_ACCELERATION_STRUCTURE=1,D3D12_RESOURCE_FLAG_RAYTRACING_ACCELERATION_STRUCTURE=2,
      D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL=4,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET=8};
struct d3d12_resource {unsigned flags;struct {unsigned Flags;} desc;bool texture;} resource;
#define d3d12_resource_is_texture(r) ((r)->texture)
''' + function(r, 'static const char *pw_resource_kind(') +
              m[m.index('struct pw_large\n'):m.index('static void vkd3d_memory_allocation_free(')] + r'''
static void bind(bool pw_bound) {
    bool pw_deathloop=true;
    struct d3d12_resource *res=&resource;
    static struct {unsigned pw_tiles;struct {uint64_t SizeInBytes;} desc;struct {int heap_type;} allocation;}
        heap={0,{512*M},{1}},*memory_heap=&heap;
''' + tile + r'''
}
int main(void){
    assert(!strcmp(pw_resource_kind(&resource),"buffer"));
    resource.texture=true;assert(!strcmp(pw_resource_kind(&resource),"image"));
    resource.desc.Flags=4;assert(!strcmp(pw_resource_kind(&resource),"depth"));
    resource.desc.Flags=8;assert(!strcmp(pw_resource_kind(&resource),"rt"));
    resource.desc.Flags=2;assert(!strcmp(pw_resource_kind(&resource),"as"));
    resource.desc.Flags=0;resource.flags=1;assert(!strcmp(pw_resource_kind(&resource),"as"));
    resource.flags=0;
    pw_burst_record(false,M-1,2,"buffer");pw_burst_flush();assert(!n);
    bind(false);assert(!pw_bursts[1].bytes);
    bind(true);bind(true);assert(pw_bursts[1].bytes==512*M&&!pw_bursts[0].bytes);
    for(int i=1;i<=8;i++)pw_burst_record(false,i*M,1,"image");
    for(int i=0;i<32;i++)pw_burst_record(false,16*M,1,"chunk");
    pw_burst_record(false,512*M,1,"heap");
    pw_burst_record(false,512*M,2,"buffer");
    pw_burst_record(false,512*M,1,"as");
    pw_busy=1;pw_burst_record(false,1024*M,3,"buffer");now=5000000000;pw_burst_flush();assert(!n);
    pw_busy=0;pw_burst_flush();assert(n==8&&strstr(lines[0],"missed=1"));
    assert(strstr(lines[0],"backing=2185232384 use=536870912"));
    int matches=0;
    for(unsigned i=1;i<n;i++){
        matches+=!!strstr(lines[i],"use=1 bytes=536870912 heap=1 kind=tile_image count=1");
        matches+=!!strstr(lines[i],"use=0 bytes=16777216 heap=1 kind=chunk count=32");
        matches+=!!strstr(lines[i],"use=0 bytes=536870912 heap=2 kind=buffer count=1");
        matches+=!!strstr(lines[i],"use=0 bytes=536870912 heap=1 kind=heap count=1");
        matches+=!!strstr(lines[i],"use=0 bytes=536870912 heap=1 kind=as count=1");
    }
    assert(matches==5&&!pw_bursts[0].bytes&&!pw_bursts[1].bytes);
    now+=5000000000;pw_burst_flush();assert(n==8);
}
''')

    def test_unsynced_present_with_slow_publications(self):
        work = self.core()
        code = (work / 'swapchain.c').read_text()
        start = code[code.index('    request->pw_fast = request->pw_drop'):code.index('    d3d12_command_queue_enqueue_callback(chain->queue, dxgi_vk_swap_chain_present_callback')]
        acquire = code[code.index('static bool pw_load_frame('):code.index('static VkResult dxgi_vk_swap_chain_try_acquire_next_image(')]
        callback = function(code, 'static void dxgi_vk_swap_chain_present_callback(void *chain_)')
        self.assertIn('if (!chain->request.pw_drop)\n        dxgi_vk_swap_chain_present_iteration(', callback)
        self.assertLess(callback.index('dxgi_vk_swap_chain_present_signal_blit_semaphore('),
                        callback.index('dxgi_vk_swap_chain_signal_waitable_handle('))
        self.assertIn('pw_burst_flush();', code)
        self.assertNotIn('sleep_for_ns', acquire)
        ctest(r'''
#include <inttypes.h>
#include <assert.h>
#include <stdio.h>
#include <stdbool.h>
#include <pthread.h>
#include <string.h>
#define ARRAY_SIZE(x) (sizeof(x)/sizeof((x)[0]))
#define VK_NULL_HANDLE NULL
#define VK_CALL(x) (vk_procs->x)
#define vkd3d_memory_order_acquire __ATOMIC_ACQUIRE
#define vkd3d_atomic_uint64_load_explicit __atomic_load_n
enum {VK_SUCCESS,VK_NOT_READY,VK_TIMEOUT,VK_SUBOPTIMAL_KHR,VK_PRESENT_MODE_FIFO_KHR,
      D3D12_COMMAND_LIST_TYPE_DIRECT=0};
typedef unsigned int UINT, VkDevice;
typedef int VkResult;
static bool pw_deathloop=true,pw_load=true,pw_stats=false;
static uint64_t stamp=1000000000;
static int result,resize,probes;
static char line[512];
#define INFO(...) snprintf(line,sizeof(line),__VA_ARGS__)
#define pw_add(k,n) ((void)0)
#define pw_time(k,a,b) ((void)(a),(void)(b))
static uint64_t vkd3d_get_current_time_ns(void){return stamp;}
static uint64_t pw_now(void){return pw_stats?stamp:0;}
struct vkd3d_vk_device_procs {
    int (*vkGetSemaphoreCounterValue)(unsigned,int,uint64_t *);
    int (*vkAcquireNextImageKHR)(unsigned,int,uint64_t,int,void *,uint32_t *);
};
struct device {struct vkd3d_vk_device_procs vk_procs;unsigned vk_device;};
struct queue {struct device *device;struct {int Type;} desc;uint64_t pw_flushes,pw_quick;int pw_pre;};
struct dxgi_vk_swap_chain_present_request {
    unsigned swap_interval;bool modifies_hdr_metadata,pw_fast,pw_drop;int pw_acquire;
};
''' + function(code, 'struct pw_load_state\n{') + ';\n' + function(code, 'static void pw_load_report(') + r'''
struct dxgi_vk_swap_chain {
    struct queue *queue;
    struct dxgi_vk_swap_chain_present_request request;
    int pw_callback_done;
    struct {uint64_t present_count,blit_count;struct pw_load_state load;} user;
    struct {pthread_mutex_t lock;uint64_t target_interval_ns;bool has_user_override;} frame_rate_limit;
    struct {
        uint64_t present_count;
        int vk_swapchain, force_swapchain_recreation, selected_present_mode;
        bool timing, override_present_mode, compatible_unlocked_present_mode;
        uint32_t current_backbuffer_index, acquire_semaphore_index;
        int acquire_semaphore_signalled[3], vk_acquire_semaphore[3], vk_internal_blit_semaphore;
        uint64_t acquire_semaphore_consumed_at_blit[3];
    } present;
} obj;
#define dxgi_vk_swap_chain_request_needs_swapchain_recreation(c,a,b) resize
#define vkd3d_native_sync_handle_acquire_timeout(e,ms) false
#define dxgi_vk_swap_chain_ensure_unsignaled_acquire_semaphore(c,i,b) VK_SUCCESS
static int counter(unsigned d,int s,uint64_t *n){
    assert(d==44&&s==88);*n=0;return VK_SUCCESS;
}
static int acquire(unsigned d,int sc,uint64_t ns,int sem,void *f,uint32_t *image){
    assert(d==44&&sc==55&&sem==77&&!f);
    if(ns){assert(ns==20000000);stamp+=13500000;}
    else probes++;
    *image=2;return result;
}
''' + acquire + r'''
static int frame(int n,int vr,unsigned SyncInterval,unsigned PresentFlags){
    struct dxgi_vk_swap_chain *chain=&obj;
    struct dxgi_vk_swap_chain_present_request r={.swap_interval=SyncInterval,.pw_fast=true,.pw_drop=true},*request=&r;
    bool low_latency_enable=false,pPresentParameters=false;
    uint32_t old=chain->present.acquire_semaphore_index;
    stamp+=1500000;chain->queue->pw_flushes+=n;
    result=vr;chain->user.present_count++;
''' + start + r'''
    uint32_t index=chain->present.acquire_semaphore_index;
    if(request->pw_acquire==VK_SUCCESS||request->pw_acquire==VK_SUBOPTIMAL_KHR){
        assert(!request->pw_drop&&index==(old+1)%3&&chain->present.acquire_semaphore_signalled[index]);
        assert(chain->present.current_backbuffer_index==2);
        chain->present.acquire_semaphore_signalled[index]=false;
        chain->present.current_backbuffer_index=UINT32_MAX;
    }else{
        assert(index==old&&chain->present.current_backbuffer_index==UINT32_MAX);
        assert(!chain->present.acquire_semaphore_signalled[(old+1)%3]);
    }
    assert(!request->pw_drop||(request->pw_fast&&vr==VK_NOT_READY));
    chain->request=*request;chain->present.present_count++;
    assert(chain->user.blit_count==chain->present.present_count);
    pw_load_report(&chain->user.load);
    return request->pw_drop?2:request->pw_fast;
}
static void arm(void){
    for(int i=0;i<6;i++)frame(1,VK_SUCCESS,0,0);
    assert(obj.request.pw_fast);
}
int main(void){
    struct device d={{counter,acquire},44};
    struct queue q={.device=&d};obj.queue=&q;
    pthread_mutex_init(&obj.frame_rate_limit.lock,NULL);
    obj.present.vk_swapchain=55;obj.present.selected_present_mode=VK_PRESENT_MODE_FIFO_KHR;
    obj.present.current_backbuffer_index=UINT32_MAX;obj.present.vk_internal_blit_semaphore=88;
    for(int i=0;i<3;i++)obj.present.vk_acquire_semaphore[i]=77;
    pw_load=false;for(int i=0;i<8;i++)assert(!frame(1,VK_SUCCESS,0,0));
    pw_load=true;for(int i=0;i<12;i++)assert(!frame(1,VK_SUCCESS,1,0));
    for(int i=0;i<12;i++)assert(!frame(0,VK_SUCCESS,0,0));
    assert(!probes);arm();
    uint64_t start=stamp;
    for(int i=1;i<=100;i++)assert(frame(1+(i==30),i%10?VK_NOT_READY:VK_SUCCESS,0,0x200)==(i%10?2:1));
    assert(stamp-start==150000000&&!q.pw_quick&&obj.user.load.sample.drop==90);
    stamp+=5000000000ull;assert(!frame(1,VK_SUCCESS,0,0));
    assert(strstr(line,"quick=0 warm=0")&&strstr(line,"drop=90"));
    arm();assert(!frame(1,VK_SUCCESS,1,0));
    arm();assert(!frame(0,VK_SUCCESS,0,0));
    arm();assert(!frame(3,VK_SUCCESS,0,0));
    arm();assert(!frame(1,VK_SUCCESS,0,8));
    arm();assert(!frame(1,VK_SUCCESS,0,2));
    arm();resize=1;assert(!frame(1,VK_SUCCESS,0,0));resize=0;
    arm();obj.present.timing=true;assert(!frame(1,VK_SUCCESS,0,0));obj.present.timing=false;
    arm();obj.frame_rate_limit.has_user_override=true;assert(!frame(1,VK_SUCCESS,0,0));obj.frame_rate_limit.has_user_override=false;
    arm();obj.frame_rate_limit.target_interval_ns=16666666;assert(!frame(1,VK_SUCCESS,0,0));obj.frame_rate_limit.target_interval_ns=0;
    arm();assert(!frame(1,VK_SUBOPTIMAL_KHR,0,0)&&obj.request.pw_acquire==VK_SUBOPTIMAL_KHR);
    arm();assert(!frame(1,-5,0,0)&&obj.request.pw_acquire==-5);
    arm();assert(!frame(1,VK_TIMEOUT,0,0)&&obj.request.pw_acquire==VK_NOT_READY);
    arm();for(int i=0;i<33;i++)assert(frame(1,VK_NOT_READY,0,0)==2);
    assert(!frame(1,VK_SUCCESS,0,0));
    arm();obj.present.acquire_semaphore_consumed_at_blit[(obj.present.acquire_semaphore_index+1)%3]=1;
    assert(!frame(1,VK_SUCCESS,0,0)&&!obj.request.pw_drop);
    pthread_mutex_destroy(&obj.frame_rate_limit.lock);
}
''')
