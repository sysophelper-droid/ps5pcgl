# SPDX-License-Identifier: GPL-3.0-or-later
"""Host checks of the code carried by the .46 patches. No external checkout required."""
import ast
import copy
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch as mock_patch

from scripts import runtime46 as pins
from tests.test_runtime45 import added

ROOT = Path(__file__).resolve().parents[1]
PATCHES = ROOT / 'third_party/prospero-win/patches'
OLD = '0.2.0-ps5pcgl.45'
FILES = {'d3d12core.dll': 'deathloop/d3d12core.dll',
         'libvulkan-deathloop.prx': pins.build.WINE_UNIX_DIR + '/libvulkan-deathloop.prx'}


def release46():
    """Recover the .46 fixture from its rollback pins, including the original component inputs."""
    doc, _ = pins.build.locks()
    f, w, t = doc['fork'], doc['wine_ps5'], doc['build']['template']
    if f['runtime_version'] == pins.NEW:
        return doc
    f['runtime_version'] = pins.NEW
    f['patches'] = [p for p in f['patches'] if p['file'][:4] <= '0180']
    f.update(f['previous'].pop(pins.NEW))
    f['previous_runtime_versions'] = f['previous_runtime_versions'][:f['previous_runtime_versions'].index(pins.NEW)]
    t['zip_sha256'] = t['previous_zip_sha256'].pop(pins.NEW)
    series = w['wine_series']
    series.update(series['previous'].pop(pins.NEW))
    series['added'] = series['added'][:next(i for i, line in enumerate(series['added']) if line.startswith('1321-'))]
    for key in ('modules_sha256', 'modules_size'):
        history = w['previous_' + key]
        w[key].update(history.pop(pins.NEW))
        if not history:
            del w['previous_' + key]
    for key in ('dxvk', 'deathloop'):
        doc['components'][key] = doc['components'][key]['previous'][pins.NEW]
    for group in (f['previous'], t['previous_zip_sha256'], w['checks'], t):
        for key in list(group):
            if '0.2.0-ps5pcgl.' in key and int(key.rsplit('.', 1)[1]) > 46:
                del group[key]
    return doc


def historical_patches(test):
    # The release tool must still refuse any files beyond 0180 in its input directory.
    tmp = tempfile.TemporaryDirectory()
    test.addCleanup(tmp.cleanup)
    folder = Path(tmp.name)
    for path in PATCHES.iterdir():
        if path.is_dir() or path.name[:4] <= '0180':
            (folder / path.name).symlink_to(path)
    patch_dir = mock_patch.object(pins.build, 'PATCH_DIR', folder)
    patch_dir.start()
    test.addCleanup(patch_dir.stop)


def third_trial():
    """Recreate only the replaced fields so the same fixture works before prepare and after pin."""
    doc = release46()
    fork = doc['fork']
    if fork['patches'][-1]['file'] == pins.PATCH:
        fork['patches'].pop()
        fork['eboot_sha256'] = '3eee68c34a7d8f8e13f12177a18de7ea2a6fcccb2f20d86da67c01dd09b1e45b'
        fork['eboot_build_id'] = 'd497a830205a113c088383acfc76b94c3cbc44ed'
        doc['build']['template']['zip_sha256'] = '3460d9548ad0c4c5a6c4e0ea6a4594c3d8937c4f1d97bd9722624e93538fa22f'
        doc['wine_ps5']['checks']['runtime_' + pins.NEW] = {
            'date': '2026-12-29',
            'changed_vs_' + OLD: '0167-0179, Wine 1308-1320, DEATHLOOP vkd3d 0003-0007 and RADV 0022-0025',
            'wine_series': '320 patches, 82f712382573b6e1ce33fdbc14b5ef303b4d34e90d9ed74378166b8fe0197562',
        }
    return doc


def patch(number):
    path, = PATCHES.glob(f'{number:04d}-*.patch')
    return path.read_text()


def wine(number, outer=167):
    text = patch(outer)
    path = text.split('+++ b/wine/patches/' + str(number),1)[1].splitlines()[0]
    return added(text,'wine/patches/'+str(number)+path)


def ctest(source):
    with tempfile.TemporaryDirectory() as work:
        subprocess.run(['clang','-x','c','-std=gnu11','-Wall','-Wextra','-Werror','-O2','-pthread',
                        '-fsanitize=address,undefined','-o',work+'/test','-'],input=source,text=True,check=True)
        subprocess.run([work+'/test'],check=True,timeout=20)


class Runtime46(unittest.TestCase):
    def test_selective_info(self):
        src=wine(1308)
        mask=added(src,'include/wine/ps5_sud_fast.h')
        fn=added(src,'server/request.c').split('#include "wine/ps5_sud_fast.h"\n')[1].split('#endif')[0]
        ctest('''#include <assert.h>
#include <stdlib.h>
#include <string.h>
enum request { REQ_get_process_info, REQ_get_process_debug_info, REQ_get_thread_info,
               REQ_get_thread_times, REQ_get_process_vm_counters, REQ_open_process };
struct __server_request_info {
    int data_count;
    struct { struct { struct { int request_size, reply_size; } request_header; } req; } u;
};
''' + mask + fn + '''
int main(void) {
    struct __server_request_info info={0};
    unsetenv("PW_SUD");
    setenv("PW_SUD_FAST","7",1);
    assert(!ps5_fast_options());
    setenv("PW_SUD","1",1);
    for(int i=0;i<10;i++){
        char value[]={(char)('0'+i),0};
        setenv("PW_SUD_FAST",value,1);
        assert(ps5_fast_options()==(i<8?(unsigned)i:0));
    }
    setenv("PW_SUD_FAST","11",1);assert(!ps5_fast_options());
    setenv("PW_SUD_FAST","1",1);
    for(int r=0;r<REQ_open_process;r++)assert(ps5_direct_info(r,&info));
    assert(!ps5_direct_info(REQ_open_process,&info));
    info.u.req.request_header.reply_size=1;assert(!ps5_direct_info(REQ_get_thread_info,&info));
    info.u.req.request_header.reply_size=0;info.data_count=1;assert(!ps5_direct_info(REQ_get_process_info,&info));
    info.data_count=0;info.u.req.request_header.request_size=2;assert(!ps5_direct_info(REQ_get_process_info,&info));
}
''')

    def test_yield_result_and_times(self):
        src=wine(1309)
        self.assertIn('if (!when) return NtYieldExecution();',src)
        self.assertIn('if (ret == STATUS_TIMEOUT)',src)
        fn=added(src,'dlls/ntdll/unix/sync.c').split('void ps5_yield_ignored')[1].split('\n}\n#endif')[0]
        times=added(wine(1310),'dlls/ntdll/unix/process.c').split('#ifdef __PROSPERO__')[-1].split('else\n#endif')[0]
        ctest('''#include <assert.h>
#include <sys/resource.h>
#include <sys/times.h>
#define HAVE_SCHED_YIELD 1
typedef unsigned long long ULONGLONG;
static int ps5_sud_fast,yields,full;
static int NtYieldExecution(void){++full;return 42;}
static void sched_yield(void){++yields;}
static int usage_of(int who,struct rusage *u){
    assert(who==RUSAGE_SELF);
    u->ru_utime=(struct timeval){2,345678};u->ru_stime=(struct timeval){0,9999};return 0;
}
#define getrusage usage_of
void ps5_yield_ignored''' + fn + '''}
int main(void){
    struct {struct {ULONGLONG QuadPart;} KernelTime,UserTime;} pti={0};
    struct tms tms;
    long ticks=100;
    ps5_yield_ignored();assert(full==1&&!yields);
    ps5_sud_fast=2;ps5_yield_ignored();assert(full==1&&yields==1);
    ps5_sud_fast=4;
''' + times + '''
    assert(pti.UserTime.QuadPart==23400000&&pti.KernelTime.QuadPart==0);
}
''')

    def test_counters_across_threads_and_polls(self):
        src=wine(1311,168)
        header=added(src,'dlls/ntdll/unix/ps5_call_stats.h')
        self.assertIn('stats && !strcmp( stats, "1" )',src)
        self.assertIn('ps5_count_call( get_thread_data()->tid, id & 0x3fff )',src)
        self.assertLess(src.index('ps5_count_request('),src.index('switch (call_server_direct('))
        self.assertIn('ps5_count_request( data->tid, req->u.req.request_header.req, 1 )',src)
        self.assertIn('now - stats_last >= 1000000000ull',patch(168))
        ctest('''#include <assert.h>
#include <string.h>
#include <stdint.h>
#include <pthread.h>
#include <signal.h>
#define DECLSPEC_EXPORT
#define REQ_NB_REQUESTS 310
''' + header + '''
static ps5_count_t totals[4], entries[4], top, lost;
static unsigned best;
static void emit(unsigned k,unsigned id,ps5_count_t n,unsigned tid,ps5_count_t high){
    assert(k<4);
    if(k==3){lost+=n;assert(!high);return;}
    if(id==65535){totals[k]+=n;return;}
    if(k==0&&id==70){top=high;best=tid;}
    assert((!k&&(id==70||id==0x1008))||(k&&id==9));
    entries[k]+=n;
}
static void *producer(void *arg){
    sigset_t set;sigfillset(&set);pthread_sigmask(SIG_BLOCK,&set,NULL);
    for(unsigned i=0;i<20000;i++){
        ps5_count_call((uintptr_t)arg,70);
        ps5_count_request((uintptr_t)arg,9,0);
        if(i%2)ps5_count_request((uintptr_t)arg,9,1);
    }
    return NULL;
}
int main(void){
    pthread_t workers[4];
    ps5_count_call(36,70);ps5_count_call(96,70);ps5_count_call(96,70);ps5_count_call(36,0x1008);
    ps5_count_request(36,999,1);
    __wine_ps5_stats_poll(emit);assert(top==2&&best==96&&entries[0]==4&&!entries[2]);
    for(int i=0;i<4;i++)assert(!pthread_create(&workers[i],NULL,producer,(void *)(uintptr_t)(36+4*i)));
    for(int i=0;i<10;i++)__wine_ps5_stats_poll(emit);
    for(int i=0;i<4;i++)assert(!pthread_join(workers[i],NULL));
    __wine_ps5_stats_poll(emit);__wine_ps5_stats_poll(emit);
    assert(!lost&&entries[0]==80004&&entries[1]==80000&&entries[2]==40000);
    assert(!memcmp(entries,totals,sizeof(entries)));
    for(unsigned i=1;i<=PS5_STATS_SLOTS;i++)ps5_count_call(i,70);
    assert(ps5_lost>0);
}
''')

    def test_dispatcher_assembles_and_preserves_args(self):
        lines=added(wine(1311,168),'dlls/ntdll/unix/signal_x86_64.c').splitlines()
        asm=''.join(ast.literal_eval(line.strip()) for line in lines if line.strip().startswith('"'))
        pushed=[l.strip().split()[1] for l in asm.splitlines() if 'pushq' in l]
        popped=[l.strip().split()[1] for l in asm.splitlines() if 'popq' in l]
        self.assertEqual(pushed,popped[::-1])
        self.assertEqual(set(pushed),{'%rcx','%r8','%r9','%r10'})
        with tempfile.TemporaryDirectory() as work:
            subprocess.run(['clang','-target','x86_64-unknown-freebsd','-x','assembler','-c','-o',work+'/stats.o','-'],
                           input='.text\n'+asm+'ret\n',text=True,check=True)

    def test_older_title_cannot_spawn_early(self):
        guard=added(wine(1312,169),'dlls/ntdll/unix/loader.c')
        ctest('''#include <assert.h>
#include <stdlib.h>
#include <string.h>
void (*ps5_sud_hook)(int);
static void registered(int on){(void)on;}
#define exit(code) return code
static int blocked(void){
'''+guard+'''
    return 0;
}
int main(void){
    setenv("PW_HELPER_READY","90:ps5pcgl/steam-host.ready",1);
    unsetenv("PW_SUD");assert(!blocked());
    setenv("PW_SUD","1",1);assert(blocked());
    setenv("PW_HELPER_READY","ps5pcgl/steam-host.ready",1);assert(blocked());
    ps5_sud_hook=registered;assert(!blocked());
    ps5_sud_hook=NULL;setenv("PW_HELPER_READY","other.ready",1);assert(!blocked());
}
''')

    def test_sud_gates_steam_before_windows(self):
        text=patch(169)
        title=added(text,'native/wine64_main.c')
        wine_hook=wine(1312,169)
        self.assertIn('hook( ps5_sud_state && thread_data->sud_registered )',wine_hook)
        self.assertIn('ps5_sud_thread( thread_data )',wine_hook)
        self.assertIn('install(online_sud_registered)',title)
        self.assertIn('!install || !sud || strcmp(sud, "1")',title)
        # Include the unchanged call and closing brace from the same hunk.
        fn='static void online_sud_registered'+text.split('+static void online_sud_registered',1)[1].split('\n@@',1)[0]
        fn='\n'.join(line[1:] if line.startswith(('+',' ')) else line for line in fn.splitlines())
        early=next(l for l in title.splitlines() if 'if (!online_required || !online_sud)' in l)
        ctest('''#include <assert.h>
static int online_required,online_sud,online_aborted,starts,failed;
static void children_helper_start(void){++starts;}
#define PS5LOG_LOG(fmt,n) ((void)(n))
#define exit(n) do{failed=n;return;}while(0)
static void connected(void){''' + early + '}\n' + fn + '''
int main(void){
    online_required=1;online_sud=1;connected();assert(!starts);
    online_sud_registered(0);assert(!starts&&online_aborted&&failed);
    online_aborted=failed=0;online_sud_registered(1);assert(starts==1&&!online_aborted&&!failed);
    online_sud=0;connected();assert(starts==2);
    online_required=0;online_sud=1;connected();assert(starts==3);
}
''')

    def test_codes_only_and_mirror(self):
        old=patch(165)
        with tempfile.TemporaryDirectory() as work:
            folder=Path(work)/'native';folder.mkdir()
            for name in ('pw_online.c','pw_online.h'):
                (folder/name).write_text(added(old,'native/'+name))
            subprocess.run(['git','apply','--include=native/pw_online.*',next(PATCHES.glob('0170-*.patch'))],cwd=work,check=True)
            for path in folder.iterdir():
                self.assertEqual(path.read_bytes(),(ROOT/'steam_online/runtime'/path.name).read_bytes())
            code=(folder/'pw_online.c').read_text().split('static int trace;')[1]
        self.assertIn('PS5LOG_LOG("PW_ONLINE child=%d", code)',patch(170))
        self.assertIn('-           !strcmp(format, "PW_ONLINE child %s")',patch(170))
        ctest('#include <string.h>\n#include <assert.h>\nstatic int trace;'+code+'''
int main(void){
    assert(!pw_online_trace_line("PW_CHILDREN started pid=1"));
    pw_online_trace(1);
    assert(!pw_online_trace_line("PW_CHILD 2: wine: arbitrary text"));
    assert(!pw_online_trace_line("PW_CHILD wrong: wine: Unhandled page fault"));
    assert(!pw_online_trace_line("PW_CHILD 2: pw_child bogus"));
    assert(!pw_online_trace_line("PW_CHILDREN arbitrary text"));
    assert(pw_online_trace_line("PW_CHILDREN started pid=1")==1);
    assert(pw_online_trace_line("PW_CHILDREN ended pid=2")==2);
    assert(pw_online_trace_line("PW_CHILD 2: pw_child 0123abcd: at 7")==3);
    assert(pw_online_trace_line("PW_CHILD 2: pw_child 0123abcd: exit status 1")==4);
    assert(pw_online_trace_line("PW_CHILD 2: wine: Unhandled page fault more")==5);
    assert(pw_online_trace_line("PW_CHILD 2: 0024:err:module:arbitrary text")==6);
    assert(pw_online_trace_line("PW_CHILD 2: 0024:err:process:more")==7);
    assert(pw_online_trace_line("PW_CHILD 2: 0024:err:seh:more")==8);
    assert(pw_online_trace_line("PW_CHILD 2: 0024:err:virtual:more")==9);
}
''')

    def test_tier_and_accounting(self):
        text = (PATCHES/'deathloop/vkd3d-0003-deathloop-tier2.patch').read_text()
        branch = added(text,'libs/vkd3d/device.c')
        radv = (PATCHES/'deathloop/radv-0022-count-visible-once.patch').read_text()
        accounting = '\n'.join(l[1:] for l in radv.split('@@\n')[1].splitlines()[1:] if l.startswith((' ','+')))
        ctest('''#include <assert.h>
#include <stdint.h>
#include <strings.h>
#include <string.h>
#define VKD3D_PATH_MAX 64
#define INFO(x) ((void)0)
#define D3D12_TILED_RESOURCES_TIER_2 2
#define ascii_strcasecmp strcasecmp
static const char *exe,*option;
static int vkd3d_get_env_var(const char *k,char *out,size_t cap){
    assert(!strcmp(k,"VKD3D_DEATHLOOP_TIER2"));
    if(!option||strlen(option)>=cap)return 0;
    strcpy(out,option);return 1;
}
static int vkd3d_get_program_name(char *out){strcpy(out,exe);return 1;}
static int tier(int feedback,int strict,int lod,int aligned,int filter) {
    struct {int shaderResourceResidency,shaderResourceMinLod;} f={feedback,lod}, *features=&f;
    struct {int residencyNonResidentStrict,residencyAlignedMipSize;} s={strict,aligned}, *sparse_properties=&s;
    struct {struct {struct {int filterMinmaxSingleComponentFormats;} vulkan_1_2_properties;} device_info;} d={{{filter}}}, *device=&d;
''' + branch + '''
    return 1;
}
#define MIN2(a,b) ((a)<(b)?(a):(b))
static void radv_ps5_winsys_heap_usage(uint64_t *pool,uint64_t *free_bytes,uint64_t *driver){
    *pool=12288;*free_bytes=3860;*driver=4214;
}
int main(void){
    struct {uint64_t allocated_vram,allocated_vram_vis,vram_usage,vram_vis_usage;} info={0},*heap_info=&info;
''' + accounting + '''
    assert(info.allocated_vram+info.allocated_vram_vis==4214);
    assert(info.vram_vis_usage==8428);
    exe="DEATHLOOP.EXE";assert(tier(0,0,1,0,1)==1);
    option="10";assert(tier(0,0,1,0,1)==1);
    option="1";assert(tier(0,0,1,0,1)==2);
    assert(tier(1,0,1,0,1)==1&&tier(0,1,1,0,1)==1);
    assert(tier(0,0,0,0,1)==1&&tier(0,0,1,1,1)==1&&tier(0,0,1,0,0)==1);
    exe="Deathloop.exe.bak";assert(tier(0,0,1,0,1)==1);
}
''')

    def test_graphics_pair_outside_the_template(self):
        build=pins.build
        doc=release46()
        with tempfile.TemporaryDirectory() as work:
            folder=Path(work)
            for name in FILES:
                (folder/name).write_bytes(b'trial')
            spec=doc['components']['deathloop']
            doc['wine_ps5']['ffmpeg']['licenses']={}
            dirs=build.component_dirs()
            dirs['deathloop']=folder
            with mock_patch.object(build,'components_ready',return_value=dirs),mock_patch.object(build,'tree_files',return_value=[]):
                extras,notes=build.package_extras(doc)
            self.assertTrue(any('deathloop/build.sh' in line for line in notes))
            for name,target in FILES.items():
                self.assertEqual(extras[target],folder/name)
                self.assertIn('"'+target+'"',(ROOT/'src/remedy_games.h').read_text())
            self.assertNotIn('drive_c/windows/system32/d3d12core.dll',extras)
            for entry in spec['files_in_repo']:
                self.assertEqual(extras[entry['to']],ROOT/entry['path'])

    def test_build_handoff_on_fixture_only(self):
        for name in ('build.sh', 'core.sh', 'round4.sh'):
            subprocess.run(['bash', '-n', pins.build.DOCKER_DIR / 'deathloop' / name], check=True)
        historical_patches(self)
        current, gbe = release46(), pins.build.locks()[1]
        before = third_trial()
        self.assertEqual(pins.rr.sha256_bytes(pins.rr.dumps(before, False).encode()), pins.TRIAL_LOCK)
        self.assertEqual(before['fork']['previous_runtime_versions'][-1], OLD)
        self.assertEqual(before['wine_ps5']['wine_series']['previous'][OLD]['patches'], 307)
        self.assertEqual({k:v['to'] for k,v in before['components']['deathloop']['files'].items()}, FILES)
        staged = copy.deepcopy(before)
        pins.update(staged, 'prepare', None, None)
        with mock_patch.object(pins.build, 'locks', return_value=(staged, gbe)):
            self.assertEqual(pins.build.verify_tree(need_downloads=False), [])
        self.assertEqual(pins.rr.sha256_bytes(pins.rr.dumps(staged, False).encode()), pins.PREPARED_LOCK)
        expected = copy.deepcopy(before)
        fork = expected['fork']
        fork['patches'].append({'file': pins.PATCH, 'sha256': pins.rr.sha256_file(PATCHES / pins.PATCH),
                                'origin': pins.rr.patch_origins([], [PATCHES / pins.PATCH])[pins.PATCH],
                                'capabilities': []})
        fork['eboot_sha256'] = fork['eboot_build_id'] = pins.rr.PENDING
        expected['build']['template']['zip_sha256'] = pins.rr.PENDING
        del expected['wine_ps5']['checks']['runtime_' + pins.NEW]
        self.assertEqual(staged, expected)
        with self.assertRaises(ValueError):
            pins.update(staged, 'prepare', None, None)
        with self.assertRaises(ValueError):
            pins.update(before, 'record', None, None)
        with mock_patch.object(pins, 'PATCH_SHA', '0' * 64), self.assertRaisesRegex(ValueError, '0180'):
            pins.update(before, 'prepare', None, None)
        changed = copy.deepcopy(before)
        changed['fork']['eboot_build_id'] = 'a' * 40
        with self.assertRaisesRegex(ValueError, 'third'):
            pins.update(changed, 'prepare', None, None)
        changed = copy.deepcopy(staged)
        changed['wine_ps5']['modules_sha256'][changed['wine_ps5']['ship'][0]] = 'a' * 64
        with self.assertRaisesRegex(ValueError, 'prepared'):
            pins.update(changed, 'record', None, None)

        # The real lock must itself be trial three, prepared, or consistently pinned.
        if current['fork']['patches'][-1]['file'] == pins.PATCH:
            if current['fork']['eboot_sha256']:
                self.assertEqual(pins.rr.problems(current, PATCHES, pins.build.rm.CAPABILITIES, pinned=True), [])
                self.assertNotEqual(current['fork']['eboot_sha256'], before['fork']['eboot_sha256'])
                self.assertNotEqual(current['fork']['eboot_build_id'], before['fork']['eboot_build_id'])
                check = current['wine_ps5']['checks']['runtime_' + pins.NEW]
                self.assertEqual(check['wine_series'], before['wine_ps5']['checks']['runtime_' + pins.NEW]['wine_series'])
                self.assertTrue(check['changed_vs_' + OLD].strip())
                self.assertEqual(current['fork']['patches'], staged['fork']['patches'])
            else:
                self.assertEqual(current, staged)
        else:
            self.assertEqual(current, before)
        self.assertEqual(current, release46())
