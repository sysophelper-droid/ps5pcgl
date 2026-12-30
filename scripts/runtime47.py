#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Prepare .47 once, then record verified outputs before runtime_build.py pin.

prepare --driver-only accepts reviewed edits to RADV 0026 and heap 0001 only.
record --title-only requires already pinned .47 components and template.
All record modes check the complete Wine, DXVK and private component builds.
"""
import argparse
import copy
import json
from pathlib import Path
import tempfile

if __package__:
    from . import runtime_build as build, runtime04_pe as pe
else:
    import runtime_build as build
    import runtime04_pe as pe

rr = build.rr
OLD, NEW = '0.2.0-ps5pcgl.46', '0.2.0-ps5pcgl.47'
OLD_LOCK = '7cd3ae6e993348a27838dbc840b21b060267c83e684d730c6ff118e48815503d'
SERIES = 'f5a16273c8400b2e3070b8a2d2d6eb219ff50e83d14a38695d70a83fc6c1ca97'
MODULES = ('x86_64-unix/ntdll.prx', 'x86_64-unix/ntdll.prx.elf', 'x86_64-unix/wineserver.prx')
CORE, DRIVER = 'd3d12core.dll', 'libvulkan-deathloop.prx'
GUARD = '0184-title-guard-usable-direct-memory.patch'
DXVK = 'dxvk/0008-deathloop-dxgi-samples.patch'
VKD3D = 'deathloop/vkd3d-0008-trim-idle-scratch.patch'
RADV = 'deathloop/radv-0026-physical-and-sparse-accounting.patch'
HEAP = 'deathloop/heap-0001-mspace.patch'
PATCHES = 'third_party/prospero-win/patches/'
TOOLS = 'docker/runtime/deathloop/'
ORIGINS = {
    VKD3D: 'sysophelper, LGPL-2.1-or-later, after observations by Leonardo Lobato, Playden PS5_Mesa b691dcd3d and ee4ab404 (MIT)',
    RADV: 'sysophelper, MIT, uses the Playden PS5_Mesa e9b8b93 maps adapted in 0023 (Leonardo Lobato)',
    HEAP: 'sysophelper, Doug Lea dlmalloc 2.8.6 (MIT-0), private PS5_PayloadSDK mspace.o',
    DXVK: pe.DXVK_PATCH_ORIGINS[DXVK],
}
SDK = {
    'repository': 'https://github.com/mihawk-99/PS5_PayloadSDK',
    'revision': '611893fc25ef3e138f5bc2c90d829d8b58174cd2',
    'archive': '.toolchain/radv/1ba9874f4786/sources/PS5_PayloadSDK-611893fc25ef3e138f5bc2c90d829d8b58174cd2.tar.gz',
    'sha256': '3b9dc1eade09e07180c7ae87cf2f5b6480f38fbd15e0196ba0bdc485154adaad',
    'license': 'Doug Lea dlmalloc 2.8.6 (MIT-0), Mihawk mspace.c (GPL-3.0-or-later)',
}


def digest(doc):
    return rr.sha256_bytes(rr.dumps(doc, False).encode())


def output(path):
    if path.is_symlink() or not path.is_file() or not path.stat().st_size:
        raise ValueError(f'missing, empty or linked file: {path}')
    return rr.sha256_file(path)


def source(path, dest):
    return {'path': path, 'sha256': output(build.ROOT / path), 'to': 'ps5steam-source/' + dest}


def add_patch(component, name):
    item = source(PATCHES + name, name)
    component['patches'].append({'file': name, 'sha256': item['sha256'], 'origin': ORIGINS[name]})
    component['files_in_repo'].append(item)


def bump(previous):
    # Use the normal CLI on a scratch lock. Only install the entire validated transition.
    if digest(previous) != OLD_LOCK:
        raise ValueError('expected the exact pinned .46 lock')
    with tempfile.TemporaryDirectory() as tmp:
        lock = Path(tmp) / 'UPSTREAM.json'
        lock.write_text(rr.dumps(previous, False))
        if build.main(['bump', '--lock', str(lock), '--version', NEW,
                       '--origin', '0181=PS5 PC Game Launcher (sysophelper), scheduling adapted from Leonardo Lobato, '
                       'Playden leolobato/prospero-win b4f240364 (LGPL-2.1-or-later)',
                       '--origin', '0183=PC5, bornaradusin/PC5 ad763b5612b4dbfc9c1c416f8d928b15b3dfa40b, '
                       '0270 / Wine 1129 (GPL-3.0), adapted as Wine 1322']):
            raise ValueError('runtime_build.py bump failed')
        doc = rr.load(lock)[0]
    wine = doc['wine_ps5']
    series = wine['wine_series']
    series['previous'][OLD] = {k: series[k] for k in ('patches', 'sha256')}
    series.update(patches=322, sha256=SERIES)
    series['added'].append('1321-1322 (fork 0182-0183: PS5 directory listings and Top Spin 4 shared arena)')
    for key in ('modules_sha256', 'modules_size'):
        wine.setdefault('previous_' + key, {})[OLD] = {name: wine[key][name] for name in MODULES}
        for name in MODULES:
            wine[key][name] = rr.PENDING if key == 'modules_sha256' else 0
    dx, kit = (doc['components'][k] for k in ('dxvk', 'deathloop'))
    for spec in (dx, kit):
        spec['previous'] = {OLD: copy.deepcopy(spec)}
    dx.update(build=pe.DXVK_NAME, built_by='scripts/runtime04_pe.py dxvk-build --jobs 3 (0001-0008, x64 and x86)')
    dx['from'] = 'dlls/dxvk-' + pe.DXVK_NAME
    dx['note'] += '. 0008 gates DEATHLOOP sampling and the two optional local limits on driver and executable.'
    dx['dlls'] = dict.fromkeys(dx['dlls'], rr.PENDING)
    add_patch(dx, DXVK)
    kit.update(build='ps5pcgl.5', built_by=TOOLS + 'build47.sh', heap_source=SDK)
    kit['from'] = 'dlls/deathloop-47'
    kit['license'] += ', dlmalloc 2.8.6 (MIT-0)'
    kit['files_in_repo'] = [f for f in kit['files_in_repo'] if f['path'].startswith(PATCHES)]
    for name in (VKD3D, RADV, HEAP):
        add_patch(kit, name)
    for name in ('build47.sh', 'core47.sh', 'NOTICE.txt'):
        kit['files_in_repo'].append(source(TOOLS + name, 'deathloop/' + name))
    for spec in kit['files'].values():
        spec['sha256'] = rr.PENDING
    return doc


def inputs_digest(doc):
    """Fingerprint every settled input, including .46 history. Exclude only build results and driver edits."""
    data = copy.deepcopy(doc)
    fork, template, wine = data['fork'], data['build']['template'], data['wine_ps5']
    for key in ('eboot_sha256', 'eboot_build_id', 'child_loader_sha256'):
        fork.pop(key)
    for key in ('zip_sha256', 'derivation_' + NEW, 'files_' + NEW):
        template.pop(key, None)
    wine['checks'].pop('runtime_' + NEW, None)
    for name in MODULES:
        del wine['modules_sha256'][name], wine['modules_size'][name]
    dx, kit = (data['components'][k] for k in ('dxvk', 'deathloop'))
    dx['dlls'] = list(dx['dlls'])
    for item in kit['files'].values():
        del item['sha256']
    for entry in kit['patches'] + kit['files_in_repo']:
        if entry.get('file') in (RADV, HEAP) or entry.get('path') in (PATCHES + RADV, PATCHES + HEAP):
            del entry['sha256']
    return digest(data)


SETTLED = 'c4680507f9284f3c63d15f38c5f16a77284856b0203e3d2f7ae0ec1ed8bbf931'


def check_inputs(doc):
    if doc['fork']['runtime_version'] != NEW or inputs_digest(doc) != SETTLED:
        raise ValueError('expected the reviewed .47 inputs and .46 history')
    errors = rr.problems(doc, build.PATCH_DIR, build.rm.CAPABILITIES, pinned=False)
    if errors or rr.new_patches(doc, build.PATCH_DIR):
        raise ValueError(f'expected fork through 0184: {errors}')
    for entry in doc['wine_ps5']['upstream_patches']:
        if output(build.UPSTREAM_PATCH_DIR / entry['file']) != entry['sha256']:
            raise ValueError('changed upstream patch: ' + entry['file'])
    for name in ('dxvk', 'deathloop', 'vkd3d_proton'):
        spec = doc['components'][name]
        for item in spec['files_in_repo']:
            if output(build.ROOT / item['path']) != item['sha256']:
                raise ValueError('changed input: ' + item['path'])
        for item in spec['patches']:
            if output(build.PATCH_DIR / item['file']) != item['sha256']:
                raise ValueError('changed patch: ' + item['file'])
    if sorted(p.name for p in (build.PATCH_DIR / 'dxvk').glob('*.patch')) != [
            Path(p['file']).name for p in doc['components']['dxvk']['patches']]:
        raise ValueError('unexpected DXVK series')


def prepare(doc, driver_only=False):
    if doc['fork']['runtime_version'] == OLD and not driver_only:
        doc = bump(doc)
    elif doc['fork']['runtime_version'] != NEW:
        raise ValueError('expected .47')
    if driver_only:
        kit = doc['components']['deathloop']
        # A reviewed driver correction may also arrive before the first full build.
        # Only record --driver-only requires previously verified binaries.
        for name in (RADV, HEAP):
            value = output(build.PATCH_DIR / name)
            for item in kit['patches'] + kit['files_in_repo']:
                if item.get('file') == name or item.get('path') == PATCHES + name:
                    item['sha256'] = value
        kit['files'][DRIVER]['sha256'] = rr.PENDING
    check_inputs(doc)
    return doc


def verify_wine(doc, folder):
    wine = doc['wine_ps5']
    provenance = (folder / 'PROVENANCE.txt').read_text().splitlines()
    patches = wine['upstream_patches'] + doc['fork']['patches']
    expected = [f"  {p['file']} {p['sha256']}" for p in patches]
    actual = [line for line in provenance if line.startswith('  ') and '.patch ' in line]
    # 0184 touches only the native title. Accept the exact 0183 receipt
    # only for reuse of already pinned binaries, including after repacking.
    # Never edit PROVENANCE.txt or accept an earlier Wine/driver revision.
    reuse = (patches[-1]['file'] == GUARD and actual == expected[:-1]
             and all(wine['modules_sha256'][name] for name in wine['ship']))
    if actual != expected and not reuse:
        raise ValueError('wrong Wine provenance, rebuild through 0184')
    if (folder / 'checks.txt').read_text().splitlines()[:2] != [
            'variant: patched', f'series: 322 patches, sha256 {SERIES}']:
        raise ValueError('wrong Wine series, expected 1322')
    sums = {}
    for line in (folder / 'SHA256SUMS').read_text().splitlines():
        sha, name = line.split()
        if name in sums:
            raise ValueError('duplicate Wine module: ' + name)
        sums[name] = sha
    for name in wine['ship']:
        path = build.built_module(folder, name)
        value = output(path)
        size = path.stat().st_size
        if sums.get(str(path.relative_to(folder))) != value:
            raise ValueError('Wine SHA256SUMS mismatch: ' + name)
        if name in MODULES and value == wine['previous_modules_sha256'][OLD][name]:
            raise ValueError('stale .46 module: ' + name)
        if wine['modules_sha256'][name] and (value, size) != (wine['modules_sha256'][name], wine['modules_size'][name]):
            raise ValueError('unexpected Wine change: ' + name)
        wine['modules_sha256'][name], wine['modules_size'][name] = value, size
    elf = (folder / 'prx/ntdll.prx.elf').read_bytes()
    if not all(token in elf for token in (b'PW_SHOW_PS5STEAM', b'PW_TS4_DMEM', b'pw_wineserver_rex')):
        raise ValueError('ntdll lacks 1321 or 1322')


def verify_dxvk(dx, folder):
    meta = json.loads((folder / 'build.json').read_text())
    if (meta['name'] != dx['build'] or meta['dxvk'] != pe.DXVK or meta['patches'] != dx['patches']
            or meta['licenses'] != dx['licenses'] or set(meta['files']) != set(dx['dlls'])):
        raise ValueError('wrong DXVK build or patch series')
    for name, old in dx['dlls'].items():
        path = folder / name
        sha = output(path)
        if meta['files'][name] != {'sha256': sha, 'size': path.stat().st_size} or (old and old != sha):
            raise ValueError('wrong DXVK output: ' + name)
        if name.endswith('/dxgi.dll') and b'PW_DL dxgi' not in path.read_bytes():
            raise ValueError('missing DXVK 0008: ' + name)
        dx['dlls'][name] = sha
    for name, sha in dx['licenses'].items():
        if output(folder / 'licenses' / name) != sha:
            raise ValueError('wrong DXVK licence')


def verify_pair(doc, folder):
    kit = doc['components']['deathloop']
    for kind, name in (('core', CORE), ('driver', DRIVER)):
        scripts = ['build47.sh']
        if kind == 'core':
            scripts.append('core47.sh')
            patches = doc['components']['vkd3d_proton']['patches'] + [
                p for p in kit['patches'] if p['file'].startswith('deathloop/vkd3d-')]
        else:
            patches = [p for p in kit['patches'] if p['file'].startswith(('deathloop/radv-', 'deathloop/heap-'))]
        value = output(folder / name)
        expected = [f'{output(build.ROOT / TOOLS / s)}  {TOOLS}{s}' for s in scripts]
        expected += [f"{p['sha256']}  {PATCHES}{p['file']}" for p in patches] + [f'{value}  {name}']
        if (folder / (kind + '.sha256')).read_text().splitlines() != expected:
            raise ValueError('wrong DEATHLOOP inputs or output: ' + name)
        old = kit['files'][name]['sha256']
        if (old and old != value) or value == kit['previous'][OLD]['files'][name]['sha256']:
            raise ValueError('unexpected or stale DEATHLOOP output: ' + name)
        kit['files'][name]['sha256'] = value


def record(doc, wine_dir, source, driver_only=False, *, title_only=False):
    check_inputs(doc)
    dx, kit = (doc['components'][k] for k in ('dxvk', 'deathloop'))
    if (driver_only or title_only) and not all([kit['files'][CORE]['sha256'], *dx['dlls'].values(),
                                                *doc['wine_ps5']['modules_sha256'].values()]):
        raise ValueError('record a full .47 build first')
    if title_only:
        template = doc['build']['template']['zip_sha256']
        if not (kit['files'][DRIVER]['sha256'] and doc['fork']['child_loader_sha256'] and template):
            raise ValueError('title-only needs the pinned .47 driver, child and template')
        if output(build.OUT / 'template-build' / build.rm.template_zip_name(NEW)) != template:
            raise ValueError('template changed since the full .47 build')
    verify_wine(doc, wine_dir)
    verify_dxvk(dx, source / dx['from'])
    verify_pair(doc, source / kit['from'])
    return doc


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('step', choices=('prepare', 'record'))
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--driver-only', action='store_true')
    mode.add_argument('--title-only', action='store_true')
    args = parser.parse_args()
    if args.title_only and args.step != 'record':
        parser.error('--title-only is a reuse check for record')
    try:
        doc, before, ascii_only = rr.load(build.PW_LOCK)
        if args.step == 'prepare':
            doc = prepare(doc, args.driver_only)
        else:
            record(doc, build.OUT / 'wine-ps5/patched', pe.OUT, args.driver_only, title_only=args.title_only)
        after = rr.dumps(doc, ascii_only)
        if before != after:
            rr.write_atomic(build.PW_LOCK, after)
        print(NEW, args.step, 'updated' if before != after else 'verified')
    except (OSError, KeyError, ValueError, rr.ReleaseError) as error:
        parser.error(str(error))


if __name__ == '__main__':
    main()
