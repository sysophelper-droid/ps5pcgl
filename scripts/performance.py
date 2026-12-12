#!/usr/bin/env python3
"""Reproducible, automatic PS5 synthetic benchmark, isolated from account data."""
from local_env import setting
import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys
import zlib
import ps5
from diagnostics import Capture
ROOT=ps5.ROOT
WORK=ROOT/'build/performance'
SOURCES=['diagnostics.c','memory_budget.c','performance.c','performance_probe.c','library_index.c','library_search.c','library_sort.c','cover_image.c','renderer.c','navigation.c','game_details.c','playtime_display.c','video_layout.c','i18n.c','i18n_plural.c']
def build(host):
    WORK.mkdir(parents=True,exist_ok=True)
    def chunk(kind,data):return struct.pack('>I',len(data))+kind+data+struct.pack('>I',zlib.crc32(kind+data))
    width,height=1200,1800
    raw=b''.join(b'\0'+bytes([(y*7)%256,80,160])*width for y in range(height))
    png=b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',width,height,8,2,0,0,0))+chunk(b'IDAT',zlib.compress(raw))+chunk(b'IEND',b'')
    jpeg=(ROOT/'tests/fixtures/covers/green.jpg').read_bytes()
    (WORK/'performance_images.h').write_text('\n'.join('static const unsigned char image_'+name+'[]={'+','.join(map(str,data))+'};' for name,data in [('png',png),('jpeg',jpeg)]))
    inputs=[ROOT/'src'/n for n in SOURCES]+list((ROOT/'src').glob('*.h'))+[ROOT/'console/performance_payload.c',ROOT/'scripts/performance.py',ROOT/'third_party/stb/stb_image.h',ROOT/'tests/fixtures/covers/green.jpg',ROOT/'toolchain.lock.json',ROOT/'scripts/ps5.py']
    inputs=[p for p in inputs if p.exists()]
    hashes={str(p.relative_to(ROOT)):ps5.sha256(p) for p in sorted(set(inputs))}
    digest=hashlib.sha256(json.dumps({'sources':hashes,'host':host,'images':hashlib.sha256(png+jpeg).hexdigest()},sort_keys=True).encode()).hexdigest()[:12]
    (WORK/'build_info.h').write_text(f'#define PS5PCGL_BUILD_ID "{digest}"\n#define PS5PCGL_SDK_VERSION "{ps5.LOCK["sdk_version"]}"\n#define PS5PCGL_LOG_HOST "{host}"\n#define PS5PCGL_LOG_PORT 9022\n')
    llvm,env=ps5.environment();output=WORK/'ps5pcgl-performance.elf'
    ps5.run([ps5.SDK/'bin/prospero-clang','-std=c11','-O2','-g','-Wall','-Wextra','-Werror','-I',WORK,'-I',ROOT/'src','-o',output,ROOT/'console/performance_payload.c',*[ROOT/'src'/n for n in SOURCES]],env=env,cwd=ROOT)
    manifest={'build_id':digest,'sha256':ps5.sha256(output),'source_sha256':hashes,'purpose':'synthetic offscreen performance; no account or filesystem access','images':{'png_width':width,'png_height':height,'png_bytes':len(png),'jpeg_bytes':len(jpeg)}}
    path=WORK/'build-info.json';path.write_text(json.dumps(manifest,indent=2)+'\n');print(json.dumps({'build':digest,'bytes':output.stat().st_size}),flush=True);return output,path,manifest

def main():
    p=argparse.ArgumentParser();p.add_argument('--host',default=setting('LOG_HOST','127.0.0.1'));p.add_argument('--ps5',default=setting('PS5_HOST'),required=not setting('PS5_HOST'));p.add_argument('--run',action='store_true');a=p.parse_args()
    artifact,path,manifest=build(a.host)
    if a.run:
        with Capture(ROOT/'logs/task30-native','0.0.0.0',9022,a.ps5,manifest['build_id']) as capture:
            # A static marker preserves the common ELF verifier; this payload
            # has a separate source/artifact manifest and never opens VideoOut.
            upload=ps5.send_pldmgr(a.ps5,8084,capture.host_event,artifact=artifact,manifest_path=path,prefix='ps5pcglperf')
            result=capture.collect(120)
            values=list(capture.records.values())
            good=result['complete'] and result['exit_code']==0 and not result['missing_sequences'] and not result['real_errors'] and not result['rejected_packets']
            good &= sum(v['event']=='perf.probe_done' for v in values)==9 and not any(v['event']=='perf.probe_failed' for v in values)
            for v in values:
                if v['event']=='perf.probe_query':good &= v['result']<=100000
                if v['event']=='perf.probe_page':good &= v['result']<=1000
                if v['event']=='perf.probe_sort':good &= v['result']<=33000
                if v['event']=='perf.released':good &= v['result']==0
            if not good:raise RuntimeError('Performance acceptance failed; inspect aggregate capture')
            ps5.finish_pldmgr_upload(a.ps5,8084,upload,result,capture.host_event)
if __name__=='__main__':main()
