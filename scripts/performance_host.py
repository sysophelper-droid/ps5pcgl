#!/usr/bin/env python3
"""Compare accepted task29 CPU paths to the production task30 index on Mac."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
ROOT=Path(__file__).resolve().parent.parent

def main():
    parser=argparse.ArgumentParser();parser.add_argument('--output',type=Path,default=ROOT/'build/performance-host');args=parser.parse_args();out=args.output;out.mkdir(parents=True,exist_ok=True)
    old=ROOT/'dist/known-good/807e6fabfa89/source';manifest=json.loads((old.parent/'native-build-info.json').read_text())
    for file in ['src/library_sort.c','src/library_search.c']:
        if hashlib.sha256((old/file).read_bytes()).hexdigest()!=manifest['source_sha256'][file]:raise RuntimeError('Accepted baseline source changed')
    flags=['/usr/bin/clang','-std=c11','-O2','-Wall','-Wextra','-Werror','-pthread']
    subprocess.run([*flags,'-I',old/'src',ROOT/'tests/performance_baseline.c',old/'src/library_sort.c',old/'src/library_search.c','-o',out/'baseline'],check=True)
    subprocess.run([*flags,'-I',ROOT/'src',ROOT/'tests/performance_host.c',*[ROOT/'src'/name for name in ['performance_probe.c','performance.c','library_index.c','library_sort.c','library_search.c','memory_budget.c','i18n.c','i18n_plural.c']],'-o',out/'optimized'],check=True)
    for binary,file in [('baseline','baseline.json'),('optimized','optimized.jsonl')]:
        result=subprocess.run([out/binary],capture_output=True,text=True,check=True,timeout=60);(out/file).write_text(result.stdout)
    print(json.dumps({'baseline':'807e6fabfa89','baseline_output':str(out/'baseline.json'),'optimized_output':str(out/'optimized.jsonl')}))
if __name__=='__main__':main()
