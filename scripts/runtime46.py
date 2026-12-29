#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Prepare the title-only .46 release from trial three, then verify rebuilt dependencies."""
import argparse
from pathlib import Path

if __package__:
    from . import runtime_build as build
else:
    import runtime_build as build

rr = build.rr
NEW = '0.2.0-ps5pcgl.46'
# SHA-256 of rr.dumps(doc, False) before and after the single allowed transition.
TRIAL_LOCK = '81e69b6bcfc29d46d71f7bdc2fdafc77c22734b325a37d3c2f13ca8da79beb25'
PREPARED_LOCK = 'fbcac2133d645e6d4964fb181dacfc6cacaf5b068c088b933d2ed9582303e49d'
PATCH = '0180-deathloop-defaults.patch'
PATCH_SHA = 'bf8521855e6872a9a3e79b563884f9b2c0fba4526eb710e54324e921e4713553'


def check_inputs(doc, preparing):
    problems = rr.problems(doc, build.PATCH_DIR, build.rm.CAPABILITIES, pinned=preparing)
    extra = rr.new_patches(doc, build.PATCH_DIR)
    if problems or extra != ([build.PATCH_DIR / PATCH] if preparing else []):
        raise ValueError(f'expected the reviewed fork through 0180: {problems}, extra={extra}')
    for entry in doc['wine_ps5']['upstream_patches']:
        if rr.sha256_file(build.UPSTREAM_PATCH_DIR / entry['file']) != entry['sha256']:
            raise ValueError('changed upstream patch: ' + entry['file'])
    for entry in doc['components']['deathloop']['files_in_repo']:
        if rr.sha256_file(build.ROOT / entry['path']) != entry['sha256']:
            raise ValueError('changed DEATHLOOP input: ' + entry['path'])


def check_output(path: Path, digest, size=None):
    if (path.is_symlink() or not path.is_file() or not path.stat().st_size or
            (size is not None and path.stat().st_size != size) or rr.sha256_file(path) != digest):
        raise ValueError(f'expected the exact third trial binary: {path}')


def check_build(doc, wine_dir, source):
    wine = doc['wine_ps5']
    # Even though the Wine series is unchanged, a fresh build must include 0180.
    patches = wine['upstream_patches'] + doc['fork']['patches']
    expected = [f"  {p['file']} {p['sha256']}" for p in patches]
    provenance = (wine_dir / 'PROVENANCE.txt').read_text().splitlines()
    if [line for line in provenance if line.startswith('  ') and '.patch ' in line] != expected:
        raise ValueError('wrong Wine build provenance (rebuild through 0180)')
    series = wine['wine_series']
    checks = (wine_dir / 'checks.txt').read_text().splitlines()
    if checks[:2] != ['variant: patched', f"series: {series['patches']} patches, sha256 {series['sha256']}"]:
        raise ValueError('expected the reviewed Wine series through 1320')
    for name in wine['ship']:
        check_output(build.built_module(wine_dir, name), wine['modules_sha256'][name], wine['modules_size'][name])
    for name, spec in doc['components']['deathloop']['files'].items():
        check_output(source / name, spec['sha256'])


def update(doc, step, wine_dir, source):
    digest = rr.sha256_bytes(rr.dumps(doc, False).encode())
    if step == 'prepare':
        if digest != TRIAL_LOCK:
            raise ValueError('expected the exact third .46 trial lock')
        check_inputs(doc, preparing=True)
        path = build.PATCH_DIR / PATCH
        if rr.sha256_file(path) != PATCH_SHA:
            raise ValueError('changed 0180 patch')
        fork = doc['fork']
        fork['patches'].append({'file': PATCH, 'sha256': PATCH_SHA,
                                'origin': rr.patch_origins([], [path])[PATCH], 'capabilities': []})
        # pw_child.elf is built separately, without wine64_main.c or PW_BUILD_ID.
        fork['eboot_sha256'] = fork['eboot_build_id'] = rr.PENDING
        doc['build']['template']['zip_sha256'] = rr.PENDING
        del doc['wine_ps5']['checks']['runtime_' + NEW]
    elif step == 'record' and digest == PREPARED_LOCK:
        check_inputs(doc, preparing=False)
        check_build(doc, wine_dir, source)
    else:
        raise ValueError('expected the exact prepared .46 lock before pin')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('step', choices=('prepare', 'record'))
    args = parser.parse_args()
    try:
        lock, _, ascii_only = rr.load(build.PW_LOCK)
        update(lock, args.step, build.OUT / 'wine-ps5/patched', build.ROOT / '.local/runtime04/pe/dlls/deathloop-round4')
        if args.step == 'prepare':
            if rr.sha256_bytes(rr.dumps(lock, False).encode()) != PREPARED_LOCK:
                raise ValueError('unexpected prepared lock')
            rr.write_atomic(build.PW_LOCK, rr.dumps(lock, ascii_only))
        else:
            print('Verified Wine provenance, all shipped Wine modules and both DEATHLOOP files. Lock unchanged.')
    except (OSError, ValueError, rr.ReleaseError) as error:
        parser.error(str(error))
