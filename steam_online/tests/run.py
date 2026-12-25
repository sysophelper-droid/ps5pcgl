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

def build(tools, fork):
    tls = tools / 'tls/host/libmbedtls.a'
    inc = tools / 'mbedtls-3.6.7/include'
    flags = ['-std=gnu11', '-O1', '-g', '-I'+str(SO), '-I'+str(ROOT/'src'), '-I'+str(inc),
             '-DMBEDTLS_CONFIG_FILE="tls_config.h"', '-fsanitize=address,undefined',
             '-ffunction-sections', '-fdata-sections', '-fno-omit-frame-pointer']
    ours = sorted(SO.glob('*.c')) + sorted((SO/'runtime').glob('*.c'))
    run('cc', *flags, '-Wall', '-Wextra', '-Werror', '-fsyntax-only', *ours)
    sdk = tools / 'v0.44/ps5-payload-sdk/bin/prospero-clang'
    if not sdk.is_file():
        print('PS5 SDK unavailable. Running host checks only.', file=sys.stderr)
    else:
        env = dict(os.environ, PATH='/opt/homebrew/opt/llvm@18/bin:'+os.environ['PATH'])
        for src in ours + [SO/'host/core/shc.c']:
            run(sdk, *flags[:6], '-Wall', '-Wextra', '-Werror', '-c', src, '-o', BUILD/(src.stem+'.ps5.o'), env=env)
    run('cc', *flags, '-c', SO/'host/core/shc.c', '-o', BUILD/'core.o')
    run('c++', '-std=c++17', '-fsanitize=address,undefined', SO/'tests/steam_host_core_test.cpp',
        BUILD/'core.o', '-o', BUILD/'core')
    run(BUILD/'core')
    # Substitute only the remote I/O. Use actual ZIP, PE, token, manifest and chunk parsers.
    transfer = SO/'workshop_download.c'
    ours.remove(transfer)
    run('cc', *flags, '-c', transfer, '-Dsteam_cdn_create=fake_create', '-Dsteam_cdn_get=fake_get',
        '-Dsteam_cdn_destroy=fake_destroy', '-o', BUILD/'transfer.o')
    deps = 'steam_vdf steam_wire steam_manifest steam_inflate steam_crypto steam_cdn steam_zstd steam_lzma ' \
           'memory_budget runtime_prospero app_paths pe_image steam_native release_fetch steamworks_layer'
    if fork:
        native = fork.resolve() / 'native'
        flags += ['-DSO_TEST_FORK', '-I'+str(native), str(native/'pw_children_helper.c')]
    run('cc', *flags, '-Wno-deprecated-declarations', *ours, SO/'tests/online_test.c', BUILD/'core.o', BUILD/'transfer.o',
        *[ROOT/'src'/(n+'.c') for n in deps.split()], ROOT/'third_party/cjson/cJSON.c', tls,
        '-Wl,-dead_strip' if sys.platform == 'darwin' else '-Wl,--gc-sections', '-o', BUILD/'online_test')

def fixtures(d):
    # Existing public SteamKit test vector and an independently assembled depot manifest.
    key = 'bac8e2657470b2eb70d6ddcd6c07004be8738697'
    chunk = (ROOT / 'tests/fixtures/steam_chunk' / ('depot_440_chunk_'+key+'.bin')).read_bytes()
    (d/'chunk').write_bytes(chunk)
    digest = bytes.fromhex(key)
    ref = vectors.chunk(b'x'*544, 0, len(chunk), sha=digest, crc=2130218374)
    payload = vectors.b(1, vectors.mapping('Data/level.txt',544,[ref],content=digest))
    (d/'depot').write_bytes(vectors.zipped(vectors.sections(payload, vectors.metadata(payload,depot=7001,gid=333))))
    (d/'legacy').write_bytes(b'hello')
    claims = json.dumps(dict(sub='76561198000000001',aud=['client'],exp=4102444800)).encode()
    (d/'token').write_bytes(b'test.'+base64.urlsafe_b64encode(claims).rstrip(b'=')+b'.test')
    (d/'game').mkdir()
    (d/'game/foo.exe').write_bytes((BUILD/'steam.exe').read_bytes()+b'STEAM_DRM_IPC')
    (d/'settings/mods/88').mkdir(parents=True)
    (d/'prefix/drive_c').mkdir(parents=True)
    (d/'online').mkdir()
    with zipfile.ZipFile(d/'client.zip','w',zipfile.ZIP_DEFLATED) as z:
        for name in ['bin\\shaders/','bin/SteamService.dll','steamclient.dll','steamclient64.dll','crashhandler64.dll']:
            z.writestr(name,b'' if name.endswith('/') else name.encode())
    data=(d/'client.zip').read_bytes()
    (d/'manifest').write_text('"win64" { "version" "42" "bins_win64" { "file" "bins_win64.zip.'+'a'*40+
                              '" "size" "'+str(len(data))+'" "sha2" "'+hashlib.sha256(data).hexdigest()+'" } } "signatures" {}')

if __name__ == '__main__':
    args = argparse.ArgumentParser()
    args.add_argument('--toolchain', type=Path, default=ROOT/'.toolchain')
    args.add_argument('--valve', nargs=2, type=Path, metavar=('VDF','ZIP'))
    args.add_argument('--fork', type=Path, help='optional assembled PS5PCGL fork with the native helper parser')
    a = args.parse_args()
    os.environ['UBSAN_OPTIONS']='halt_on_error=1:print_stacktrace=1'
    os.environ['ASAN_OPTIONS']='detect_leaks=0'
    run(SO/'build_hosts.sh')
    build(a.toolchain.resolve(), a.fork)
    def keys(language):
        lines = (SO/'lang'/(language+'.lang')).read_text().splitlines()
        result = {line.split(' = ',1)[0] for line in lines if line.split(' = ',1)[1]}
        assert len(lines)==len(result)
        return result
    assert keys('en')==keys('pl')
    for pair in [None]+([a.valve] if a.valve else []):
        with tempfile.TemporaryDirectory(prefix='so-',dir='/tmp') as tmp:
            d=Path(tmp).resolve()
            fixtures(d)
            manifest, package = [p.resolve() for p in pair] if pair else [d/'manifest',d/'client.zip']
            run(BUILD/'online_test',d,BUILD,manifest,package,cwd=d)
    print('Steam Online tests passed')
