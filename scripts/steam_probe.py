#!/usr/bin/env python3
"""Build/run the native PS5 Steam transport probe, without an account or relay."""
from local_env import setting
import argparse
import hashlib
import json
from pathlib import Path
import sys
import ps5
import network_deps
from diagnostics import Capture
ROOT=ps5.ROOT
SOURCES=['steam_wire.c','steam_transport.c','steam_cm.c','steam_inflate.c','memory_budget.c','net_platform.c','tls_platform.c','contract_json.c','qr_code.c','diagnostics.c']
def build(host):
    work=ROOT/'build/steam-probe';work.mkdir(parents=True,exist_ok=True)
    source,archive=network_deps.build();llvm,env=ps5.environment()
    inputs=[ROOT/'src'/p for p in SOURCES]+list((ROOT/'src').glob('*.h'))+[ROOT/'console/steam_probe.c',ROOT/'scripts/steam_probe.py',ROOT/'scripts/network_deps.py',ROOT/'scripts/diagnostics.py',ROOT/'toolchain.lock.json',ROOT/'steam-protocol.lock.json',ROOT/'network-deps.lock.json']+list((ROOT/'third_party/miniz').glob('*'))+list((ROOT/'assets/certificates').glob('*'))
    hashes={str(p.relative_to(ROOT)):ps5.sha256(p) for p in sorted(set(inputs)) if p.is_file()};build_id=hashlib.sha256(json.dumps({'sources':hashes,'log_host':host},sort_keys=True).encode()).hexdigest()[:12]
    (work/'build_info.h').write_text(f'#define PS5PCGL_BUILD_ID "{build_id}"\n#define PS5PCGL_SDK_VERSION "v0.44"\n#define PS5PCGL_LOG_HOST "{host}"\n')
    output=work/'ps5pcgl-native-probe.elf'
    ps5.run([ps5.SDK/'bin/prospero-clang','-std=c11','-O2','-g','-Wall','-Wextra','-Werror','-DPS5PCGL_NATIVE_APP=1','-I',work,'-I',ROOT/'src','-I',source/'include','-DMBEDTLS_CONFIG_FILE="tls_config.h"','-o',output,ROOT/'console/steam_probe.c',*[ROOT/'src'/p for p in SOURCES],archive,'-lSceNet'],env=env,cwd=ROOT)
    manifest={'build_id':build_id,'sha256':ps5.sha256(output),'source_sha256':hashes,'purpose':'Task32 public TLS, WebSocket/CM, Protobuf and anonymous QR creation; never exports a QR or token'}
    path=work/'build-info.json';path.write_text(json.dumps(manifest,indent=2)+'\n');return output,path,manifest
if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('--run',action='store_true');p.add_argument('--host',default=setting('LOG_HOST','127.0.0.1'));p.add_argument('--ps5',default=setting('PS5_HOST'),required=not setting('PS5_HOST'));a=p.parse_args();output,path,m=build(a.host);print(json.dumps({'build':m['build_id'],'bytes':output.stat().st_size}),flush=True)
    if a.run:
        with Capture(ROOT/'logs/task32-native',a.host,9022,a.ps5,m['build_id']) as capture:
            capture.path.with_suffix('.build.json').write_text(json.dumps(m,indent=2)+'\n');upload=ps5.send_pldmgr(a.ps5,8084,capture.host_event,artifact=output,manifest_path=path,prefix='ps5pcglnativeprobe');result=capture.collect(90)
            if result['outcome']!='success' or not any(e['event']=='steam.stage' and e['result']==3 for e in capture.records.values()):raise RuntimeError('Native transport probe failed; inspect aggregate diagnostics')
            ps5.finish_pldmgr_upload(a.ps5,8084,upload,result,capture.host_event)
