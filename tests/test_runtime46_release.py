# SPDX-License-Identifier: GPL-3.0-or-later
"""Apply 0180 and run its launch code with a full profile, with and without local source caches."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

from tests.test_runtime46 import PATCHES, ROOT, ctest, patch, pins
from tests.test_runtime46_round2 import apply_to_file, hunk
from tests.test_runtime46_round3 import private
from tests.test_runtime46_round4 import file_hunks

TITLE = 'native/wine64_main.c'


def excerpt():
    # Build the preimage from earlier patches even on a host without a fork checkout.
    capacity = hunk(patch(125), TITLE, 4) + '        /* the i386 exe runs in this process through WoW64; otherwise Wine\n'
    rows = hunk(patch(130), TITLE, 2)
    rows = hunk(patch(178), TITLE, 1) + rows[rows.index('            cef_budget ='):] + '        }\n'
    rows = apply_to_file(TITLE, rows, patch(137))
    return capacity + hunk(patch(173), TITLE, 1) + rows + hunk(patch(168), TITLE, 1)


def function(code, signature):
    start = code.index(signature)
    return code[start:code.index('\n}', start) + 2] + '\n'


def exercise(title, runtime):
    capacity = title[title.index('    enum { WINE64_FIXED_ENV_COUNT'):title.index('    static PwWineStartEnv extra[')]
    flags = title.split('    int sud_clock = 0;')[1].split('    static PwWineStart start;')[0]
    rows = title[title.index('            char names[PW_GAME_DEBUG_ENV_MAX'):title.index('            if (debug_count) PS5LOG_LOG')]
    apply = title[title.index('        status = pw_wine_start_environment('):title.index('        if (status == PW_OK && getenv("PW_SYSCALL_STATS")')]
    # Use the actual VKD3D gate including its existing executable and Tier 2 predicate.
    device = 'libs/vkd3d/device.c'
    gate = hunk(private('vkd3d-0006'), device, 1)
    gate = apply_to_file(device, gate, file_hunks(private('vkd3d-0007'), device, 1))
    gate = gate[gate.index('    pw_deathloop ='):gate.index('    vkd3d_get_env_var("VKD3D_CONFIG"')]
    ctest(r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>
''' + runtime + r'''
#define PW_CHILDREN_ENV "PW_CHILDREN"
#define PW_CEF_BUDGET_ENV "PW_CEF_BUDGET"
#define pw_cef_profile(exe,h,b,fn) ((void)(h),(void)(b),0)
#define leave_game(why) assert(0)
#define pw_restart_game(launch) 1
#define ascii_strcasecmp strcasecmp
static int lines;
static char log_line[100];
static void PS5LOG_LOG(const char *fmt, ...){
    if (!strcmp(fmt,"PW_WINE64 environment status=%d")) return;
    va_list ap; va_start(ap,fmt);
    vsnprintf(log_line,sizeof(log_line),fmt,ap);
    va_end(ap); ++lines;
}
static bool vkd3d_get_env_var(const char *key,char *out,size_t n){
    const char *value=getenv(key);
    if(!value || !*value)return false;
    assert(strlen(value)<n); strcpy(out,value); return true;
}
#define vkd3d_get_program_name(out) (strcpy(out,program),1)
static int core(const char *program){
    char config[128];
    bool pw_deathloop,pw_stats,pw_load;
''' + gate + r'''
    return pw_load + 2*pw_stats;
}
static int run(const char *name,const PwGameEnv *debug_env,size_t debug_count,const char *expected){
    struct {const char *executable;} launch={name};
    int restart_host=0,cef_budget,status;
#if PW_IN_TITLE
    int kit=1;
#endif
    lines=0;
    unsetenv("DXVK_CONFIG"); unsetenv("PW_DEATHLOOP_LOAD"); unsetenv("PW_SYSCALL_STATS");
    unsetenv("PW_FPS_LIMIT"); unsetenv("VKD3D_DEATHLOOP_TIER2");
    setenv("PW_VK_DRIVER","deathloop",1); /* inherited driver alone must never opt in */
''' + capacity + flags + r'''
    PwWineStartEnv extra[WINE64_FIXED_ENV_COUNT + WINE64_PROFILE_ENV_CAPACITY];
    _Static_assert(PW_GAME_DEBUG_ENV_MAX==5 && sizeof(extra)/sizeof(*extra)==29 &&
                   WINE64_FIXED_ENV_COUNT + WINE64_PROFILE_ENV_CAPACITY<=PW_WINE_START_MAX_ENV,"capacity");
    /* Leave room for only the five rows and the two defaults. */
    const unsigned first=22;
    PwWineStartConfig config={.prefix="p",.ntdll_dir="n",.extra_env=extra,.extra_env_count=first};
    PwWineStart start={0};
    PwWineStartOps ops={.set_env=set_env};
    for(unsigned i=0;i<first;i++)extra[i]=(PwWineStartEnv){"PW_FILL","1"};
    assert(debug_count<=PW_GAME_DEBUG_ENV_MAX);
''' + rows + r'''
    assert(!getenv("DXVK_CONFIG") && !getenv("PW_DEATHLOOP_LOAD"));
    for(size_t i=0;i<debug_count;i++){
        assert(!strcmp(extra[first+i].name,debug_env[i].name));
        assert(!strcmp(extra[first+i].value,debug_env[i].value));
    }
    for(unsigned i=first;i<config.extra_env_count;i++){
        for(unsigned j=first;j<i;j++)assert(strcmp(extra[j].name,extra[i].name));
    }
''' + apply + r'''
    assert(status==PW_OK);
    assert(lines==!!expected);
    if(expected)assert(!strcmp(log_line,expected));
    check_route(extra+first,config.extra_env_count-first);
    return restart_host;
}
#define DRIVER {"PW_VK_DRIVER","deathloop"}
#define TIER {"VKD3D_DEATHLOOP_TIER2","1"}
#define LOAD(s) {"PW_DEATHLOOP_LOAD",s}
#define CUSTOM "dxgi.maxDeviceMemory=4096,dxgi.maxFrameRate=48"
#define LOG "PW_DEATHLOOP defaults dxvk_config="
#define RUN(exe,msg,...) run(exe,(PwGameEnv[]){__VA_ARGS__},sizeof((PwGameEnv[]){__VA_ARGS__})/sizeof(PwGameEnv),msg)
int main(void){
    const char *exe="Z:\\Bin\\DeAtHlOoP.EXE";
    assert(!RUN(exe,LOG "1 load=1",{"PW_SUD","1"},TIER,{"PW_SUD_FAST","31"},{"LC_ALL","pl_PL.UTF-8"},DRIVER));
    assert(!strcmp(getenv("DXVK_CONFIG"),"dxgi.maxDeviceMemory=6144"));
    assert(!strcmp(getenv("PW_DEATHLOOP_LOAD"),"1")&&!getenv("PW_SYSCALL_STATS"));
    assert(core("DEATHLOOP.EXE")==1 && !core("Deathloop.exe.bak"));
    setenv("PW_FPS_LIMIT","30",1);assert(!core("Deathloop.exe"));
    RUN(exe,LOG "1 load=0",LOAD("0"),TIER,DRIVER);
    assert(!strcmp(getenv("DXVK_CONFIG"),"dxgi.maxDeviceMemory=6144"));
    assert(!strcmp(getenv("PW_DEATHLOOP_LOAD"),"0")&&!core("Deathloop.exe"));
    RUN("Deathloop.exe",LOG "0 load=1",DRIVER,{"DXVK_CONFIG",CUSTOM},TIER);
    assert(!strcmp(getenv("DXVK_CONFIG"),CUSTOM)&&core("Deathloop.exe")==1);
    RUN(exe,LOG "0 load=0",{"DXVK_CONFIG","dxgi.maxFrameRate=48"},TIER,DRIVER,LOAD("1"));
    assert(!strcmp(getenv("DXVK_CONFIG"),"dxgi.maxFrameRate=48")&&core("Deathloop.exe")==1);
    RUN(exe,LOG "0 load=0",{"DXVK_CONFIG",CUSTOM},LOAD("stats"),DRIVER,TIER);
    assert(!strcmp(getenv("DXVK_CONFIG"),CUSTOM)&&core("Deathloop.exe")==3);
    RUN("C:/Bin/Deathloop.exe",LOG "1 load=0",DRIVER,TIER,LOAD("stats"),{"PW_SYSCALL_STATS","0"});
    assert(!strcmp(getenv("PW_SYSCALL_STATS"),"0")&&core("Deathloop.exe")==1);
    RUN(exe,LOG "1 load=0",DRIVER,TIER,LOAD("01"));
    assert(!core("Deathloop.exe")&&!strcmp(getenv("PW_DEATHLOOP_LOAD"),"01"));
    RUN(exe,LOG "1 load=1",DRIVER);assert(!core("Deathloop.exe"));
    RUN(exe,NULL,TIER);assert(!getenv("DXVK_CONFIG")&&!getenv("PW_DEATHLOOP_LOAD"));
    RUN(exe,NULL,{"PW_VK_DRIVER","Deathloop"},TIER);assert(!getenv("DXVK_CONFIG")&&!getenv("PW_DEATHLOOP_LOAD"));
    RUN("OtherDeathloop.exe",NULL,DRIVER,LOAD("stats"));assert(!getenv("DXVK_CONFIG")&&!getenv("PW_SYSCALL_STATS"));
    RUN("Deathloop.exe.bak",NULL,DRIVER);assert(!getenv("DXVK_CONFIG")&&!getenv("PW_DEATHLOOP_LOAD"));
    RUN(exe,NULL,{"PW_VK_DRIVER","remedy"},LOAD("stats"),TIER);
    assert(!getenv("DXVK_CONFIG")&&core("Deathloop.exe")==2);
    assert(RUN("AlanWake2.exe",NULL,{"PW_VK_DRIVER","remedy"})==PW_IN_TITLE);
}
''')


class Release(unittest.TestCase):
    def test_title_defaults(self):
        title = apply_to_file(TITLE, excerpt(), patch(180))
        exercise(title, f'#include "{ROOT}/third_party/prospero-win-parsers/src/pw_game_profile.h"\n' + r'''
#define PW_IN_TITLE 0
enum {PW_WINE_START_MAX_ENV=32};
typedef PwGameEnv PwWineStartEnv;
typedef struct {const char *prefix,*ntdll_dir; PwWineStartEnv *extra_env; unsigned extra_env_count;} PwWineStartConfig;
typedef struct {int stage;} PwWineStart;
typedef struct {int (*set_env)(const char*,const char*);} PwWineStartOps;
static int set_env(const char *k,const char *v){return setenv(k,v,1);}
static int pw_wine_start_environment(PwWineStart *start,PwWineStartConfig *c,PwWineStartOps *ops){
    for(unsigned i=0;i<c->extra_env_count;i++)assert(!ops->set_env(c->extra_env[i].name,c->extra_env[i].value));
    return start->stage;
}
static void check_route(const PwWineStartEnv *extra,unsigned count){
    for(unsigned i=0;i<count;i++)assert(!strcmp(getenv(extra[i].name),extra[i].value));
}
''')

    def test_cached_launch_to_windows_and_children(self):
        fork, wine = ROOT / '.local/fork', pins.build.OUT / 'src/wine'
        if not all((repo / '.git').exists() for repo in (fork, wine)):
            self.skipTest('needs local prospero-win and Wine sources')
        doc, _ = pins.build.locks()
        offline = dict(os.environ, GIT_NO_LAZY_FETCH='1', GIT_ALLOW_PROTOCOL='file')
        with tempfile.TemporaryDirectory() as work:
            folder = Path(work)
            archive = folder / 'fork.tar'
            subprocess.run(['git', 'archive', '-o', archive, doc['revision']], cwd=fork, env=offline, check=True)
            subprocess.run(['tar', '-xf', archive], cwd=folder, check=True)
            subprocess.run(['git', 'apply', '--whitespace=nowarn', *(PATCHES / p['file'] for p in doc['fork']['patches'] if p['file'][:4] <= '0180')],
                           cwd=folder, env=offline, check=True)
            title = (folder / TITLE).read_text()
            order = ['pw_game_debug_env(game, debug_env)', 'status = pw_wine_start_environment(',
                     'pw_children_prepare(&children', 'status = pw_wine_start_run(']
            self.assertEqual([title.index(s) for s in order], sorted(title.index(s) for s in order))
            self.assertIn('sceKernelGetModuleInfo, set_env, start_thread', title)
            self.assertIn('pw_helper_start(&children_helper, environ_now,', title)
            self.assertIn('setenv(pair, eq + 1, 1)', (folder / 'native/child/pw_child.c').read_text())
            series = folder / 'wine/patches'
            self.assertIn('pw_children_env_drop( environ[i]', next(series.glob('1160-*.patch')).read_text())
            source = 'dlls/ntdll/unix/env.c'
            env = subprocess.check_output(['git', 'show', doc['build']['wine']['revision'] + ':' + source],
                                          cwd=wine, env=offline, text=True)
            for path in sorted(series.glob('*.patch')):
                diff = path.read_text()
                if '+++ b/' + source + '\n' in diff:
                    env = apply_to_file(source, env, diff)
            self.assertIn('WCHAR *env = get_initial_environment( &env_pos, &env_size );', env)
            self.assertIn('memcpy( env, (char *)info + info_size, env_size * sizeof(WCHAR) );', env)
            start = (folder / 'src/pw_wine_start.c').read_text()
            helper = (folder / 'native/pw_children_helper.c').read_text()
            # Run the patched importer on the actual setenv output. Supply only
            # the ASCII subset of the code-page converter needed by these rows.
            exercise(title, f'''
#define PW_IN_TITLE 1
#include "{folder}/src/pw_game_profile.h"
#include "{folder}/src/pw_wine_start.h"
#include "{folder}/native/pw_children_helper.h"
''' + function(title, 'static int set_env(') + function(start, 'static int fail(') +
                     function(start, 'int pw_wine_start_environment(') + function(helper, 'static int helper_line(') +
                     function(helper, 'int pw_helper_env(') + r'''
typedef int BOOL;
typedef uint16_t WCHAR;
typedef size_t SIZE_T;
#define TRUE 1
#define FALSE 0
#define STARTS_WITH(var,str) (!strncmp(var,str,sizeof(str)-1))
#define ARRAY_SIZE(x) (sizeof(x)/sizeof(*(x)))
#define MESSAGE(x) assert(0)
static char *rows[8];
#define environ rows
static size_t ntdll_umbstowcs(const char *s,size_t n,WCHAR *out,size_t cap){
    assert(n<=cap);
    for(size_t i=0;i<n;i++)out[i]=(unsigned char)s[i];
    return n;
}
''' + ''.join(function(env, sig) for sig in ('static BOOL is_special_env_var(', 'static BOOL is_ignored_env_var(',
                                             'static BOOL host_var_exists(', 'static WCHAR *get_initial_environment(')) + r'''
static void check_route(const PwWineStartEnv *extra,unsigned count){
    char entries[7][160],overrides[256];
    const char *child[16];
    size_t pos,size,offset=0;
    assert(count<=7);
    for(unsigned i=0;i<count;i++){
        const char *v=getenv(extra[i].name);
        assert(v&&!strcmp(v,extra[i].value));
        snprintf(entries[i],sizeof(entries[i]),"%s=%s",extra[i].name,v);
        rows[i]=entries[i];
        assert(!pw_children_env_drop(rows[i],1));
    }
    rows[count]=NULL;
    assert(pw_helper_env(rows,child,16,overrides,sizeof(overrides))==(int)count+3);
    WCHAR *win=get_initial_environment(&pos,&size);
    for(unsigned i=0;i<count;i++){
        assert(!strcmp(child[i],rows[i]));
        for(size_t j=0;j<=strlen(rows[i]);j++)assert(offset<pos && win[offset++]==rows[i][j]);
    }
    assert(offset==pos);
    free(win);
}
''')
