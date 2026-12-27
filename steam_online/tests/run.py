#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build standalone PS5PCGL Steam Online, run entirely offline. --valve uses
an existing Valve manifest and ZIP as input, without executing any Valve file."""
import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import subprocess
import shutil
import re
from concurrent.futures import ThreadPoolExecutor
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[2]
SO = ROOT / 'steam_online'
BUILD = ROOT / 'build/steam-online'
sys.path.insert(0, str(ROOT))
from tests import test_steam_manifest as vectors

def run(*cmd, **kw):
    subprocess.run(list(map(str, cmd)), check=True, **kw)

def parallel(commands):
    with ThreadPoolExecutor(max_workers=5) as pool:
        list(pool.map(lambda cmd: run(*cmd), commands))

def helper(fork, tools):
    # Apply the title-side companion on a disposable tree only.
    with tempfile.TemporaryDirectory(dir=BUILD) as tmp:
        tmp=Path(tmp)
        for file in ('native/pw_children_helper.c','native/pw_children_helper.h','native/pw_children_ps5.c',
                     'native/pw_children_ps5.h','native/wine64_main.c','tests/test_pw_children_helper.c',
                     'tools/build_native.sh','wine/ps5/children/pw_children_allow.h'):
            (tmp/file).parent.mkdir(parents=True,exist_ok=True)
            shutil.copy(fork/file,tmp/file)
        run('git','init','-q',cwd=tmp)
        if 'pw_helper_required_failed' not in (tmp/'native/pw_children_helper.c').read_text():
            run('git','apply',SO/'runtime/title-helper-exit.patch',cwd=tmp)
        else:
            assert 'pw_online_ready(&online, status) == 1' in (tmp/'native/wine64_main.c').read_text()
        jobs=[['cc','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',tmp/'native/pw_children_helper.c',
               tmp/'tests/test_pw_children_helper.c','-o',tmp/'helper']]
        sdk=tools/'v0.44/ps5-payload-sdk/bin/prospero-clang'
        if sdk.is_file():
            for src in (tmp/'native').glob('*.c'):
                jobs.append([sdk,'-std=c11','-O2','-Wall','-Wextra','-Werror','-DPW_IN_TITLE=1',
                             '-I'+str(fork/'native'),'-I'+str(fork/'include'),'-I'+str(fork/'src'),
                             '-c',src,'-o',tmp/(src.stem+'.o')])
        parallel(jobs)
        run(tmp/'helper')

def fixture_client():
    # Build an isolated client.o with synthetic ABI identities. No test switch in the product.
    tree=BUILD/'synthetic'
    (tree/'host/core').mkdir(exist_ok=True,parents=True)
    entries = {'bin\\shaders/':b'', 'bin/SteamService.dll':b'service', 'steamclient.dll':b'x86',
               'steamclient64.dll':b'x64', 'bin/shaders/example':b'X'*300000, 'crashhandler64.dll':b'omit'}
    with zipfile.ZipFile(tree/'client.zip','w') as z:
        for name,value in entries.items():
            z.writestr(zipfile.ZipInfo(name),value,compress_type=zipfile.ZIP_DEFLATED if name.endswith('.dll') else zipfile.ZIP_STORED)
    with zipfile.ZipFile(tree/'large.zip','w') as z:
        for name,value in entries.items():z.writestr(name,value)
        for i in range(240):z.writestr(f'bin/additional-{i}.dll',b'fixture')
    data=(tree/'client.zip').read_bytes()
    sha=lambda b:hashlib.sha256(b).hexdigest()
    files=''.join(sha(value)+' '+name+'\n' for name,value in entries.items() if value and value!=b'omit')
    hdr=(SO/'host/core/client_build.h').read_text()
    for key,value in dict(ARCHIVE_SIZE=len(data),ARCHIVE_SHA=sha(data)).items():
        hdr=re.sub(r'^#define SHC_'+key+r' .*$', '#define SHC_'+key+' '+json.dumps(value),hdr,flags=re.M)
    (tree/'host/core/client_build.h').write_text(hdr)
    client=re.sub(r'^#define FILES_SHA .*$', '#define FILES_SHA "'+sha(files.encode())+'"',
                  (SO/'client.c').read_text(),flags=re.M)
    (tree/'manifest.vdf').write_text('"win64" { "version" "1792618285" "bins_win64" { "file" "bins_win64.zip.1f91da2609327de9658146b01307e89a13cc1ef8" "size" "'+str(len(data))+'" "sha2" "'+sha(data)+'" } }')
    # Only the power-cut fixture lacks real PE files. Use the same table checker.
    client='#include "host/core/client_build.h"\n'+client.replace('so_resolve(d,i,&t,flag)','fake_resolve(i,&t)')
    client=client.replace('static int seal_files(', """
extern int unsupported;
static int fake_resolve(int ceg,ShcSlots *t)
{
    if(unsupported&(1<<ceg))return SO_UNSUPPORTED;
    *t=(ShcSlots){.index={2,8,13,14,69,0,2,18,19,1,3,4,44,49,50,56,71,5,194,181}};
    strcpy(t->client,ceg?SHC_CLIENT32:SHC_CLIENT64);
    if(ceg)strcpy(t->service,SHC_SERVICE);
    return 0;
}
static int seal_files(""")
    # Exercise unreviewed digests for generated records. The actual Valve
    # packages below cover reviewed identities and the production resolver.
    client=client.replace('static void build_scope(', 'extern char test_build[32];\n#undef PS5PCGL_VERSION\n#define PS5PCGL_VERSION test_build\nstatic void build_scope(')
    client=client.replace('ceg?SHC_CLIENT32:SHC_CLIENT64','ceg?'+json.dumps(sha(b'x86'))+':'+json.dumps(sha(b'x64')))
    client=client.replace('strcpy(t->service,SHC_SERVICE)','strcpy(t->service,'+json.dumps(sha(b'service'))+')')
    (tree/'client.c').write_text(client)
    return tree/'client.c'

def channel():
    with tempfile.TemporaryDirectory() as work:
        work=Path(work).resolve()
        (work/'drive_c/ps5pcgl').mkdir(parents=True)
        run('cc','-std=gnu11','-pthread','-fsanitize=thread','-O1','-g','-I'+str(SO),
            '-include',SO/'tests/title_libc.h',SO/'tests/channel_test.c',*sorted((SO/'runtime').glob('*.c')),'-o',work/'channel')
        run(work/'channel',work,cwd=work)

def hosts(reuse=False):
    if not reuse:run(SO/'build_hosts.sh')
    first=[(BUILD/name).read_bytes() for name in ('steam.exe','steam-ceg.exe')]
    if not reuse:run(SO/'build_hosts.sh')
    for image,name in zip(first,('steam.exe','steam-ceg.exe')):
        assert image==(BUILD/name).read_bytes()
        assert hashlib.sha256(image).hexdigest() in (SO/'client.c').read_text()
        for forbidden in ('AutoLoginUser','ntoskrnl.exe','WINE_NTOSKRNL_HOSTED'):
            assert forbidden.encode('utf-16le') not in image
    for filename in ('host.c','ceg_host.c'):
        code=(SO/'host/win'/filename).read_text()
        assert code.index('ShcClientAccepted(')<code.index(' = LoadLibraryW(')<code.index('kUserSetLoginToken')
        assert code.index('!ReadSlots()')<code.index(' = LoadLibraryW(')
        assert code.index('ResolveFile(client_path')<code.index(' = LoadLibraryW(')<code.index('EngineOK(')<code.index('kEngineCreateGlobalUser')
        assert code.index('kEngineGetSharedConnection')<code.index('InterfacesOK(')<code.index('kUserSetLoginToken')
        ready=code.split('static void Ready(',1)[1].split('static void Fail(',1)[0]
        assert ready.index('FlushFileBuffers(file)')<ready.index('MoveFileExW')<ready.index('ClientResult(SHC_READY)')
        assert code.index('ClientResult(SHC_BEGIN)')<code.index(' = LoadLibraryW(')<code.index('InterfacesOK(')<code.index('ClientResult(SHC_PASSED)')<code.index('kUserSetLoginToken')
        assert 'ShcSessionAccepted(' in code
        assert code.count('!CheckBeforeLogin(client_path)')==2 if filename=='host.c' else '!SlotsValid() || !ReadSlots()' in code
        assert all(re.fullmatch(r'"(0[1-9]|1[0-3])"',arg) for arg in re.findall(r'\bFail\((.*?)\);',code))
    assert b'STEAMAPPS_INTERFACE_VERSION009' in first[0]
    assert b'SteamClient023' in first[0]

def build(tools, fork):
    tls = tools / 'tls/host/libmbedtls.a'
    inc = tools / 'mbedtls-3.6.7/include'
    flags = ['-std=gnu11', '-O1', '-g', '-I'+str(SO), '-I'+str(ROOT/'src'), '-I'+str(inc),
             '-DMBEDTLS_CONFIG_FILE="tls_config.h"', '-fsanitize=address,undefined',
             '-ffunction-sections', '-fdata-sections', '-fno-omit-frame-pointer']
    ours = sorted(SO.glob('*.c')) + sorted((SO/'runtime').glob('*.c'))
    sdk = tools / 'v0.44/ps5-payload-sdk/bin/prospero-clang'
    jobs=[['cc',*flags,'-Wall','-Wextra','-Werror','-fsyntax-only',*ours]]
    if not sdk.is_file():
        print('PS5 SDK unavailable. Running host checks only.', file=sys.stderr)
    else:
        for src in ours + [SO/'host/core/shc.c']:
            jobs.append([sdk,*flags[:6],'-Wall','-Wextra','-Werror','-c',src,'-o',BUILD/(src.stem+'.ps5.o')])
    deps = 'steam_vdf steam_wire steam_manifest steam_inflate steam_crypto steam_cdn steam_zstd steam_lzma ' \
           'memory_budget runtime_prospero app_paths pe_image steam_native release_fetch steamworks_layer'
    inputs=[ROOT/'src'/(n+'.c') for n in deps.split()]+[ROOT/'third_party/cjson/cJSON.c',SO/'host/core/shc.c',
            SO/'tests/online_test.c',SO/'tests/fs_shim.c']
    if fork:
        native = fork.resolve() / 'native'
        flags += ['-DSO_TEST_FORK', '-I'+str(native)]
        inputs.append(native/'pw_children_helper.c')
        cwd, launch = fork.resolve()/'wine/ps5', fork.resolve()/'src'
        if (cwd/'pw_wine_cwd.c').is_file():
            flags += ['-DSO_TEST_CWD', '-I'+str(cwd), '-I'+str(launch)]
            inputs += [cwd/'pw_wine_cwd.c', launch/'pw_wine_launch.c']
    synthetic=fixture_client()
    objects=[]
    for src in ours+inputs+[synthetic]:
        extra=[]
        if src.name=='pw_wine_cwd.c' and sys.platform=='darwin':
            extra+=['-Dst_mtim=st_mtimespec','-Dst_ctim=st_ctimespec']
        if src in ours or src==synthetic or src.name in ('release_fetch.c','runtime_prospero.c','steamworks_layer.c','app_paths.c'):
            extra+=['-DSO_INTERPOSE','-include',SO/'tests/fs_shim.h']
        if src.name=='client.c':extra+=['-Drelease_fetch_space=fake_space']
        if src.name=='workshop_download.c':
            extra+=['-Dsteam_cdn_create=fake_create','-Dsteam_cdn_get=fake_get',
                    '-Dsteam_cdn_destroy=fake_destroy','-Drelease_fetch_space=fake_space']
        obj=BUILD/('synthetic.o' if src==synthetic else 'test_shc.o' if src.name=='shc.c' else src.stem+'.o')
        if src.name!='client.c':objects.append(obj)
        jobs.append(['cc',*flags,'-Wno-deprecated-declarations',*extra,'-c',src,'-o',obj])
    jobs.append(['cc',*flags,'-Wall','-Wextra','-Werror','-I'+str(SO/'host/core'),SO/'tests/client_pe_test.c',SO/'host/core/shc.c','-o',BUILD/'client_pe_test'])
    parallel(jobs)
    link=['cc','-fsanitize=address,undefined','-pthread',*objects,tls,
          '-Wl,-dead_strip' if sys.platform=='darwin' else '-Wl,--gc-sections']
    parallel([['c++','-std=c++17','-fsanitize=address,undefined',SO/'tests/steam_host_core_test.cpp',
               BUILD/'test_shc.o','-o',BUILD/'core'],
              [*link,BUILD/'client.o','-o',BUILD/'online_test'],
              [*link,BUILD/'synthetic.o','-o',BUILD/'synthetic_test']])

def fixtures(d):
    # Existing public SteamKit test vector and an independently assembled depot manifest.
    key = 'bac8e2657470b2eb70d6ddcd6c07004be8738697'
    chunk = (ROOT / 'tests/fixtures/steam_chunk' / ('depot_440_chunk_'+key+'.bin')).read_bytes()
    (d/'chunk').write_bytes(chunk)
    digest = bytes.fromhex(key)
    ref = vectors.chunk(b'x'*544, 0, len(chunk), sha=digest, crc=2130218374)
    payload = vectors.b(1, vectors.mapping('Data/level.txt',544,[ref],content=digest))
    (d/'depot').write_bytes(vectors.zipped(vectors.sections(payload, vectors.metadata(payload,depot=7001,gid=333))))
    bad_paths=('Data/bad?.txt','Data/.ps5pcgl-unsafe/level.txt','Data/level.txt','Data','DATA/LEVEL.txt')
    for index,name in enumerate(bad_paths):
        malformed=payload+vectors.b(1,vectors.mapping(name,0))
        meta=vectors.metadata(malformed,depot=7001,gid=333)
        (d/('bad'+str(index))).write_bytes(vectors.zipped(vectors.sections(malformed,meta)))
    (d/'legacy').write_bytes(b'hello')
    claims = json.dumps(dict(sub='76561198000000001',aud=['client'],exp=4102444800)).encode()
    (d/'token').write_bytes(b'test.'+base64.urlsafe_b64encode(claims).rstrip(b'=')+b'.test')
    (d/'game').mkdir()
    (d/'game/foo.exe').write_bytes((BUILD/'steam.exe').read_bytes()+b'STEAM_DRM_IPC')
    (d/'settings/mods/88').mkdir(parents=True)
    (d/'prefix/drive_c').mkdir(parents=True)
    (d/'online').mkdir()

def suite(tracked, pair, upgrade):
    with tempfile.TemporaryDirectory(prefix='') as tmp:
        d=Path(tmp).resolve()
        fixtures(d)
        package=BUILD/'synthetic/client.zip'
        if pair:
            manifest,package=[p.resolve() for p in pair]
            assert hashlib.sha256(package.read_bytes()).hexdigest() in manifest.read_text()
        run(BUILD/('online_test' if pair else 'synthetic_test'),d,BUILD,
            'tracked' if tracked else 'native',package,'valve' if pair else 'synthetic',
            manifest if pair else BUILD/'synthetic/manifest.vdf', *([p.resolve() for p in upgrade] if upgrade else []),cwd=d)

if __name__ == '__main__':
    args = argparse.ArgumentParser()
    args.add_argument('--toolchain', type=Path, default=ROOT/'.toolchain')
    args.add_argument('--reuse-hosts', action='store_true', help='check existing pinned PE images without rebuilding them')
    args.add_argument('--valve', nargs=2, type=Path, metavar=('VDF','ZIP'))
    args.add_argument('--second', nargs=2, type=Path, metavar=('VDF','ZIP'))
    args.add_argument('--wine', type=Path, help='pristine Wine tree patched through 1306')
    args.add_argument('--fork', type=Path, help='optional assembled PS5PCGL fork with the native helper parser')
    a = args.parse_args()
    BUILD.mkdir(parents=True,exist_ok=True)
    os.environ['PATH']='/opt/homebrew/opt/llvm@18/bin:'+os.environ['PATH']
    os.environ['UBSAN_OPTIONS']='halt_on_error=1:print_stacktrace=1'
    os.environ['ASAN_OPTIONS']='detect_leaks=0'
    with ThreadPoolExecutor(max_workers=5) as pool:
        tasks=[pool.submit(build,a.toolchain.resolve(),a.fork),pool.submit(hosts,a.reuse_hosts),pool.submit(channel)]
        if a.wine:tasks.append(pool.submit(run,sys.executable,SO/'tests/wine_test.py',a.wine))
        if a.fork:tasks.append(pool.submit(helper,a.fork.resolve(),a.toolchain.resolve()))
        for t in tasks:t.result()
    def keys(language):
        lines = (SO/'lang'/(language+'.lang')).read_text().splitlines()
        result = {line.split(' = ',1)[0] for line in lines if line.split(' = ',1)[1]}
        assert len(lines)==len(result)
        return result
    assert keys('en')==keys('pl')
    with ThreadPoolExecutor(max_workers=5) as pool:
        tasks=[pool.submit(run,BUILD/'core'),pool.submit(run,BUILD/'client_pe_test')]
        for tracked in (False,True):
            tasks.append(pool.submit(suite,tracked,None,False))
            if a.valve:tasks.append(pool.submit(suite,tracked,a.valve,a.second))
            if a.second:tasks.append(pool.submit(suite,tracked,a.second,False))
        for t in tasks:t.result()
    print('Steam Online tests passed')
