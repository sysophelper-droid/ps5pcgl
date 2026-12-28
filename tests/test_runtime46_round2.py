# SPDX-License-Identifier: GPL-3.0-or-later
"""Focused checks of the code carried by fork 0171–0175. No console or Docker."""
import copy
from pathlib import Path
import re
import subprocess
import tempfile
import unittest
from unittest.mock import patch as mock_patch

from tests.test_runtime46 import PATCHES, added, ctest, patch, pins, wine

UNIX = 'dlls/ntdll/unix/'


def inner(n):
    return wine(n, n - 1142)


def hunk(source, name, number=0):
    """The new side including context, for functions with unchanged lines."""
    section = source.split('+++ b/' + name + '\n', 1)[1].split('\ndiff --git ', 1)[0]
    part = re.split(r'^@@ .*?@@.*\n', section, flags=re.M)[number + 1]
    return ''.join(line[1:] + '\n' for line in part.splitlines() if line.startswith((' ', '+')))


def apply_to_file(name, before, diff):
    with tempfile.TemporaryDirectory() as work:
        path = Path(work) / name
        path.parent.mkdir(parents=True)
        path.write_text(before)
        subprocess.run(['git', 'apply', '--include=' + name, '-'], input=diff, text=True, cwd=work, check=True)
        return path.read_text()


class RoundTwo(unittest.TestCase):
    def test_mask_and_dispatch(self):
        name = 'include/wine/ps5_sud_fast.h'
        mask = apply_to_file(name, added(wine(1308), name), inner(1313))
        direct = added(wine(1308), 'server/request.c').split('#include "wine/ps5_sud_fast.h"\n')[1]
        direct = apply_to_file('server/request.c', direct, inner(1313)).split('#endif')[0]
        clock = added(patch(173), 'native/wine64_main.c').split('    int sud_clock = 0;')[0]
        ctest('''#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct {const char *name,*value;} PwGameEnv;
enum request { REQ_get_process_info,REQ_get_thread_info,REQ_get_process_vm_counters,
 REQ_get_process_debug_info,REQ_get_thread_times,REQ_open_process,REQ_other };
struct __server_request_info {
    int data_count;
    struct { struct { struct { int request_size, reply_size; } request_header; } req; } u;
};
''' + mask + direct + clock + '''
int main(void){
    const char *bad[]={"","-1","32"," 8","31 ","9x","0x10","+1","7.0","999999999999999999999"};
    char buf[16];
    PwGameEnv env[]={{"PW_SUD","1"},{"PW_SUD_FAST",buf}};
    struct __server_request_info info={0};
    unsetenv("PW_SUD_FAST");unsetenv("PW_SUD");assert(!ps5_fast_options());
    setenv("PW_SUD_FAST","31",1);assert(!ps5_fast_options());
    setenv("PW_SUD","1",1);
    for(int n=0;n<=31;n++){
        snprintf(buf,sizeof(buf),"%d",n);setenv("PW_SUD_FAST",buf,1);
        assert(ps5_fast_options()==(unsigned)n);
        assert(sud_clock_requested(env,2)==!!(n&16));
    }
    for(unsigned n=0;n<sizeof(bad)/sizeof(*bad);n++){
        env[1].value=bad[n];setenv("PW_SUD_FAST",bad[n],1);
        assert(!ps5_fast_options()&&!sud_clock_requested(env,2));
    }
    setenv("PW_SUD_FAST","08",1);
    assert(ps5_direct_info(REQ_open_process,&info));
    assert(!ps5_direct_info(REQ_other,&info)&&!ps5_direct_info(REQ_get_thread_info,&info));
    info.data_count=1;assert(!ps5_direct_info(REQ_open_process,&info));
    info.data_count=0;info.u.req.request_header.reply_size=1;
    assert(!ps5_direct_info(REQ_open_process,&info));
    info.u.req.request_header.reply_size=0;info.u.req.request_header.request_size=4;
    assert(!ps5_direct_info(REQ_open_process,&info));
}
''')

    def test_live_ids_and_open_results(self):
        diff = inner(1314)
        ids = hunk(diff, 'server/process.c').split('/* allocate a new process')[0]
        # Deterministically insert a publication between the two sequence reads.
        ids = ids.replace('    return seq ==', '    if (inject) ps5_ptid_publish(pid,1);\n    return seq ==')
        self.assertIn('ps5_ptid_publish( ptid_from_index( index ), 1 );\n+#endif\n     entry->ptr = ptr;', diff)
        self.assertIn('entry->ptr  = NULL;\n+#ifdef __PROSPERO__\n+    ps5_ptid_publish( id, 0 );', diff)
        self.assertIn('ps5_ptid_publish( thread->id, 1 )',diff)
        call = hunk(diff, UNIX + 'process.c').split('    SERVER_END_REQ;')[0]
        ctest('''#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#define __PROSPERO__ 1
#define DECLSPEC_EXPORT
typedef uint64_t client_ptr_t;
static int inprocess_direct_ok=1,debug_level,inject;
''' + ids + '''
static int ps5_process_absent(unsigned pid){return pw_wineserver_ptid_absent(36,8192,pid);}
static void *reader(void *arg){
    (void)arg;
    for(int n=0;n<50000;n++)assert(!ps5_process_absent(40+(n&3)));
    return NULL;
}
#define HandleToULong(x) (x)
#define wine_server_ptr_handle(x) (x)
enum { STATUS_INVALID_CID=4 };
struct request { unsigned pid,access,attributes; };
static int calls,ps5_sud_fast=8,last_error=123;
static unsigned wine_server_call(struct request *req){
    calls++;
    assert(req->attributes==2);
    if(req->pid/4!=10)return STATUS_INVALID_CID;
    return req->access==1?0:5;
}
static unsigned open_id(unsigned pid,unsigned access,unsigned *handle){
    struct {unsigned UniqueProcess;} input={pid},*id=&input;
    typedef struct {unsigned Attributes;} OBJECT_ATTRIBUTES;
    OBJECT_ATTRIBUTES a={2},*attr=&a;
    struct {unsigned handle;} r={77},*reply=&r;
    struct request q={0},*req=&q;
    unsigned status;
    *handle=0;
''' + call + '''
    return status;
}
int main(void){
    unsigned h=9;
    pthread_t threads[4];
    assert(!ps5_process_absent(40));
    ps5_ptid_publish(36,8192);
    assert(ps5_process_absent(40)&&ps5_process_absent(UINT32_MAX));
    assert(open_id(40,1,&h)==STATUS_INVALID_CID&&!h&&!calls);
    inject=1;assert(!ps5_process_absent(40));inject=0;
    for(unsigned i=40;i<44;i++)assert(!open_id(i,1,&h)&&h==77);
    assert(open_id(40,2,&h)==5&&!h&&calls==5);
    assert(open_id(36,1,&h)==STATUS_INVALID_CID&&!h&&calls==6);
    assert(last_error==123);
    for(int i=0;i<4;i++)assert(!pthread_create(&threads[i],NULL,reader,NULL));
    for(int i=0;i<10000;i++){ps5_ptid_publish(44,1);ps5_ptid_publish(44,0);}
    for(int i=0;i<4;i++)assert(!pthread_join(threads[i],NULL));
    ps5_ptid_publish(40,0);assert(ps5_process_absent(43));
    ps5_ptid_publish(40,1);assert(!ps5_process_absent(42));
    assert(!pw_wineserver_ptid_absent(36,8193,44));
    inprocess_direct_ok=0;assert(!ps5_process_absent(44));inprocess_direct_ok=1;
    debug_level=1;assert(!ps5_process_absent(44));debug_level=0;
    ps5_ptid_publish(4*PS5_PTID_SLOTS,1);assert(!ps5_process_absent(UINT32_MAX));
    ps5_ptid_publish(36,1);assert(!ps5_process_absent(44));
    ps5_ptid_publish(36,0);assert(!ps5_process_absent(44));
}
''')

    def test_counter_contention_expiry_and_backward_samples(self):
        # Supply deterministic host clocks in place of x86 RDTSC and 0900.
        sync = hunk(inner(1315), UNIX + 'sync.c', 1)
        fn = sync[sync.index('static uint64_t ps5_nt_counter'):].split('#endif')[0]
        self.assertIn('if (frequency) frequency->QuadPart = TICKSPERSEC;', sync)
        self.assertIn('abs_timeout -= ps5_deadline_counter()', inner(1315))
        self.assertIn('if (ps5_sud_fast & 16) ret = STATUS_NOT_SUPPORTED;', inner(1315))
        ctest('''#include <assert.h>
#include <stdint.h>
#include <pthread.h>
#include <stdatomic.h>
typedef int NTSTATUS;
enum {STATUS_RETRY=42};
static atomic_ulong stamp=100, native, refresh;
static int failure;
struct pw_qpc_anchor {int validated; uint64_t tsc;};
static uint64_t monotonic_counter(void){native++;return 80;}
static uint64_t ps5_counter_tsc(void){return stamp++;}
static int ps5_measure_anchor(struct pw_qpc_anchor *a,uint64_t *sample){
    if(failure==STATUS_RETRY)*sample=monotonic_counter();
    refresh++;*a=(struct pw_qpc_anchor){1,stamp};return failure;
}
static int pw_qpc_read_anchor(struct pw_qpc_anchor *a,uint64_t t,uint64_t *v){
    if(t<a->tsc||t-a->tsc>1000)return 0;
    *v=t;return 1;
}
''' + fn + '''
static void *read_many(void *arg){
    uint64_t prev=(uintptr_t)arg;
    for(int i=0;i<50000;i++){
        uint64_t n=ps5_nt_counter();assert(n>=prev);prev=n;
    }
    return (void *)(uintptr_t)prev;
}
int main(void){
    pthread_t th[6];
    assert(ps5_nt_counter()==100&&ps5_nt_counter()==101&&!native&&refresh==1);
    stamp=50;failure=STATUS_RETRY;
    assert(ps5_nt_counter()==101&&native==1&&refresh==2);
    stamp=1200;failure=0;assert(ps5_nt_counter()==1201&&refresh==3);
    for(int i=0;i<6;i++)assert(!pthread_create(&th[i],NULL,read_many,(void *)1200));
    for(int i=0;i<6;i++){
        void *last;assert(!pthread_join(th[i],&last));assert(ps5_nt_counter()>=(uintptr_t)last);
    }
    uint64_t prev=ps5_nt_counter();failure=1;stamp=1;
    assert(ps5_nt_counter()>=prev);
    unsigned long count=refresh;
    assert(ps5_nt_counter()>=prev&&refresh==count);
}
''')

    def test_watch_repair(self):
        body = added(inner(1316), UNIX + 'virtual.c')
        ctest('''#include <assert.h>
typedef unsigned char BYTE;
enum {VPROT_READ=1,VPROT_WRITE=2,VPROT_COMMITTED=32,VPROT_WRITEWATCH=64,PROT_WRITE=2,STATUS_SUCCESS=0};
static int watch_page_active_count,host=3,guest=99,fail,calls,clears,ps5_sud_fast=16;
static char memory[16384];
static int host_page_size=sizeof(memory);
static int get_page_vprot(char *a){assert(a==memory);return guest;}
static int get_host_page_unix_prot(char *a,char *b,char *end,int set,int clear){
    assert(a==b&&b==memory&&end==b+host_page_size&&!set&&clear==64);return host;
}
static int mprotect_exec(char *p,int n,int prot){
    assert(p==memory&&n==host_page_size&&prot==3);calls++;return fail;
}
static void set_page_vprot_bits(char *p,int n,int set,int clear){
    assert(!fail&&calls&&p==memory&&n==host_page_size&&!set&&clear==64);clears++;
}
static int repair(BYTE vprot){
    char *page=memory,*addr=page;
    int ret=-1;
''' + body + '''
    return -1;
failed_repair:return -2;
report_fault:return ret;
}
int main(void){
    assert(!repair(99)&&calls==1&&clears==1);
    fail=1;assert(repair(99)==-2&&clears==1);fail=0;
    watch_page_active_count=1;assert(repair(99)==-1);watch_page_active_count=0;
    host=1;assert(repair(99)==-1);host=3;
    guest=97;assert(repair(99)==-1);guest=99;
    assert(repair(115)==-1&&repair(103)==-1);
    ps5_sud_fast=0;assert(repair(99)==-1&&calls==2&&clears==1);
}
''')

    def test_native_poll_and_sud_origin(self):
        diff = inner(1317)
        path = UNIX + 'ps5_call_stats.h'
        poll = apply_to_file(path, added(wine(1311,168),path), diff)
        header = added(diff, 'include/wine/ps5_native_stats.h')
        wrappers = added(patch(175), 'wine/ps5/pw_native_stats.c').replace('#include "wine/ps5_native_stats.h"', '')
        dispatch = hunk(diff, UNIX + 'server.c', 1)
        dispatch = dispatch[dispatch.index('void ps5_stats_nt'):].split('#endif')[0]
        self.assertLess(diff.index('movzbl 0x341(%r13),%r12d'),diff.index('movb $0,0x341(%r13)'))
        self.assertIn('movl %r12d,%esi',diff)
        for key in ('SEND','REPLY','SERVER_READ','SERVER_WRITE','WAKE_READ','WAKE_WRITE','ABSENT','REFRESH','WATCH'):
            self.assertIn('ps5_native_hit( PS5_N_'+key+' );',diff)
        ctest('''#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <pthread.h>
#include <time.h>
#define __PROSPERO__ 1
#define DECLSPEC_EXPORT
#define REQ_NB_REQUESTS 310
''' + header + wrappers + '''
unsigned long long *ps5_native_counts,ps5_sample[PS5_N_COUNT],totals[PS5_N_COUNT];
struct data {unsigned tid;};
static struct data *get_thread_data(void){static struct data d={36};return &d;}
int __real_mprotect(void *base,size_t len,int prot){assert(!base&&len==64&&prot==3);return -1;}
int __real_sceKernelMprotect(const void *p,size_t n,int prot){assert(!p&&n==8&&!prot);return 1;}
int __real_clock_gettime(clockid_t id,struct timespec *ts){assert(!id&&!ts);return 2;}
int __real_sched_yield(void){return 3;}
''' + poll + dispatch + '''
static void emit(unsigned k,unsigned id,ps5_count_t n,unsigned tid,ps5_count_t high){
    (void)tid;(void)high;if(k==4){assert(id<PS5_N_COUNT);totals[id]+=n;}
}
static void *producer(void *arg){
    (void)arg;
    for(int i=0;i<20000;i++){
        assert(__wrap_mprotect(NULL,64,3)==-1&&__wrap_sceKernelMprotect(NULL,8,0)==1);
        assert(__wrap_clock_gettime(0,NULL)==2&&__wrap_sched_yield()==3);
    }
    return NULL;
}
int main(void){
    pthread_t workers[4];
    assert(__wrap_sched_yield()==3&&!ps5_sample[PS5_N_YIELD]);
    ps5_native_counts=ps5_sample;
    ps5_stats_nt(49,0);ps5_stats_nt(49,1);ps5_stats_nt(38,1);ps5_stats_nt(38,0);
    ps5_count_request(36,27,1);
    for(int i=0;i<4;i++)assert(!pthread_create(&workers[i],NULL,producer,NULL));
    for(int i=0;i<8;i++)__wine_ps5_stats_poll(emit);
    for(int i=0;i<4;i++)assert(!pthread_join(workers[i],NULL));
    __wine_ps5_stats_poll(emit);__wine_ps5_stats_poll(emit);
    for(int i=0;i<4;i++)assert(totals[i]==80000);
    assert(totals[PS5_N_SUD_OPEN]==1&&totals[PS5_N_SUD_QPC]==1);
}
''')

    def test_remedy_matches_except_logging_and_accounting_is_separate(self):
        original = next((PATCHES/'remedy').glob('radv-0022-*'))
        self.assertEqual(pins.rr.sha256_file(original),'74c7023fb4e46594acc3cec50ff6a2021420f8d0a7d8876dabf832ed527f8c2b')
        reclaim = (PATCHES/'deathloop'/pins.RECLAIM).read_text()
        accounting = next((PATCHES/'deathloop').glob('radv-0022-*')).read_text()
        def body(text):
            return re.sub('^index .*\n','',text[text.index('diff --git '):],flags=re.M)
        self.assertEqual(body(reclaim),body(original.read_text()).replace('radv/ps5: Remedy','radv/ps5: sparse'))
        self.assertIn('Leonardo Lobato',reclaim)
        self.assertFalse(set(re.findall(r'^\+\+\+ b/(.*)',accounting,re.M)) &
                         set(re.findall(r'^\+\+\+ b/(.*)',reclaim,re.M)))
        self.assertIn('radv_ps5_queue_wait_seq',reclaim)
        self.assertIn('radv_ps5_piece_idle',reclaim)
        self.assertIn(pins.RECLAIM,(pins.build.DOCKER_DIR/'deathloop/build.sh').read_text())

    def test_round_two_pins_only_on_fixture(self):
        d,g=pins.build.locks()
        if d['fork']['patches'][-1]['file'][:4] != '0170':
            self.assertIn('0175',[p['file'][:4] for p in d['fork']['patches']])
            return
        before=copy.deepcopy(d)
        pins.update(d,'prepare',None,None)
        with mock_patch.object(pins.build,'locks',return_value=(d,g)):
            self.assertEqual(pins.build.verify_tree(need_downloads=False),[])
        with self.assertRaises(ValueError):
            pins.update(d,'prepare',None,None)
        w=d['wine_ps5']
        with tempfile.TemporaryDirectory() as work:
            folder=Path(work)
            (folder/'prx').mkdir()
            (folder/'PROVENANCE.txt').write_text(''.join(f"  {p['file']} {p['sha256']}\n" for p in d['fork']['patches']))
            checks=folder/'checks.txt'
            checks.write_text('variant: patched\nseries: 312 patches, sha256 '+w['wine_series']['sha256']+'\n')
            w['ship']=list(pins.MODULES)
            for name in w['ship']:
                pins.build.built_module(folder,name).write_bytes(b'changed')
            for name in pins.FILES:
                (folder/name).write_bytes(b'fixture')
            w['trial46']['d3d12core.dll']=pins.rr.sha256_file(folder/'d3d12core.dll')
            w['trial46']['libvulkan-deathloop.prx']=pins.rr.sha256_file(folder/'libvulkan-deathloop.prx')
            with self.assertRaisesRegex(ValueError,'1317'):
                pins.update(d,'record',folder,folder)
            checks.write_text(f'variant: patched\nseries: {pins.SERIES} patches, sha256 {pins.SERIES_SHA}\n')
            with self.assertRaisesRegex(ValueError,'core'):
                pins.update(d,'record',folder,folder)
            (folder/'d3d12core.dll').write_bytes(b'PW_HIST signal=')
            with self.assertRaisesRegex(ValueError,'driver'):
                pins.update(d,'record',folder,folder)
            (folder/'libvulkan-deathloop.prx').write_bytes(b'old sparse driver')
            with self.assertRaisesRegex(ValueError,'driver'):
                pins.update(d,'record',folder,folder)
            (folder/'libvulkan-deathloop.prx').write_bytes(b'PW_MARK seen=')
            pins.update(d,'record',folder,folder)
            with self.assertRaises(ValueError):
                pins.update(d,'record',folder,folder)
        self.assertEqual(before['components']['remedy'],d['components']['remedy'])
        self.assertEqual(before['wine_ps5']['previous_modules_sha256'],w['previous_modules_sha256'])
        self.assertEqual(before['wine_ps5']['wine_series']['previous'],w['wine_series']['previous'])
        self.assertEqual(d['fork']['runtime_version'],pins.NEW)
        self.assertEqual(w['wine_series']['patches'],317)
        self.assertEqual(len(d['components']['deathloop']['files_in_repo']),10)
        patches = {x['file']: x['origin'] for x in d['components']['deathloop']['patches']}
        self.assertIn('Leonardo Lobato',patches['deathloop/'+pins.RECLAIM])

    def test_default_and_manual_recipe(self):
        from tests import test_game_launch as launch
        game = launch.GameLaunchTests()
        game.setUpClass()
        self.addCleanup(game.tearDownClass)
        game.setUp()
        self.addCleanup(game.tearDown)
        exe='Deathloop.exe'
        game.deathloop_kit()
        game.local_dir=game.local_game(exe=exe)
        expected={'PW_SUD=1','PW_VK_DRIVER=deathloop','VKD3D_DEATHLOOP_TIER2=1','PW_SUD_FAST=31'}
        for line in ('','PW_SYSCALL_STATS=1','PW_SUD_FAST=0'):
            self.assertEqual(game.h('override',appid=launch.LOCAL_ID,sud=1,env_a=line)['rc'],0)
            rows=game.remedy_prepare(exe)[1]
            want=expected.copy()
            if line.startswith('PW_SUD_FAST='):
                want.remove('PW_SUD_FAST=31')
            if line:
                want.add(line)
            # An optional locale gets the last row only when the player leaves it free.
            if len(want)<5:
                self.assertEqual(sum(row.startswith('LC_ALL=') for row in rows),1)
            self.assertLessEqual(len(rows),5)
            self.assertCountEqual([row for row in rows if not row.startswith('LC_ALL=')],want)
        game.fresh()
        game.runtime(caps=('return','exit','vkd3d','vkd3d_env','game_locale'),version=pins.OLD)
        game.local_dir=game.local_game(exe=exe)
        self.assertFalse(any(row.startswith('PW_SUD_FAST=') for row in game.remedy_prepare(exe)[1]))
