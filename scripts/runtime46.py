#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Record the Wine and per-game component pins that runtime_build.py pin does not manage."""
import argparse
from pathlib import Path

if __package__:
    from . import runtime_build as build
else:
    import runtime_build as build

rr = build.rr
OLD, NEW = '0.2.0-ps5pcgl.45', '0.2.0-ps5pcgl.46'
MODULES = ('x86_64-unix/ntdll.prx', 'x86_64-unix/ntdll.prx.elf', 'x86_64-unix/wineserver.prx')
FILES = {'d3d12core.dll': 'deathloop/d3d12core.dll', 'libvulkan-deathloop.prx': build.WINE_UNIX_DIR + '/libvulkan-deathloop.prx'}


# Rounds two and three are built together from this exact first trial lock.
TRIAL_LOCK = '5171a46e05520f9f5b91b0fb20ab54e1f6bf486693cde1d2bd7d1ef765f8d0b7'
SERIES = 317
SERIES_SHA = '2d3d5c72683fe51234415feaf56242d65cb7ade4403cdbc7da2a53726a581c4e'
RECLAIM = 'radv-0023-reclaim-idle-sparse-pieces.patch'
PRIVATE_PATCHES = (
    'vkd3d-0003-deathloop-tier2.patch', 'vkd3d-0004-caller-acquire.patch',
    'vkd3d-0005-poll-fresh-fences.patch', 'vkd3d-0006-fence-stats.patch',
    'radv-0022-count-visible-once.patch', RECLAIM,
    'radv-0024-completion-snapshot.patch', 'radv-0025-queue-stats.patch',
)


def component(source: Path):
    spec = {'version': 'VKD3D-Proton 3.0.1, RADV of wine_ps5.radv', 'build': 'ps5pcgl.3',
            'license': 'LGPL-2.1-or-later (d3d12core.dll), GPL-3.0-or-later (driver, Mesa itself MIT)',
            'built_by': 'docker/runtime/deathloop/build.sh', 'from': 'dlls/deathloop',
            'patches': [], 'files_in_repo': [], 'files': {}}
    for path in [build.PATCH_DIR / 'deathloop' / name for name in PRIVATE_PATCHES] + [
                     build.DOCKER_DIR / 'deathloop' / name for name in ('build.sh', 'core.sh')]:
        digest = rr.sha256_file(path)
        spec['files_in_repo'].append({'path': str(path.relative_to(build.ROOT)), 'sha256': digest,
                                      'to': 'ps5steam-source/deathloop/' + path.name})
        if path.suffix == '.patch':
            origin = 'PS5 PC Game Launcher (sysophelper)'
            if path.name == RECLAIM:
                origin = ('leolobato/PS5_Mesa e9b8b93203c171494853d0f98063f09f04ac5e50 (Leonardo Lobato, Playden), '
                          'Remedy base43 adaptation with counters and neutral diagnostics (MIT)')
            spec['patches'].append({'file': 'deathloop/' + path.name, 'sha256': digest, 'origin': origin})
    for name, target in FILES.items():
        path = source / name
        if not path.is_file() or path.is_symlink() or not path.stat().st_size:
            raise ValueError(f'build the DEATHLOOP pair first: {name}')
        spec['files'][name] = {'sha256': rr.sha256_file(path), 'to': target}
    return spec


def update(doc, step, wine_dir, source):
    fork, wine = doc['fork'], doc['wine_ps5']
    series, history = wine['wine_series'], wine['previous_modules_sha256']
    if step == 'prepare':
        if rr.sha256_bytes(rr.dumps(doc, False).encode()) != TRIAL_LOCK:
            raise ValueError('expected the exact first .46 trial lock')
        problems = rr.problems(doc, build.PATCH_DIR, build.rm.CAPABILITIES, pinned=True)
        extra = rr.new_patches(doc, build.PATCH_DIR)
        if problems or [int(p.name[:4]) for p in extra] != list(range(171, 176)):
            raise ValueError(f'expected unchanged trial plus 0171-0175: {problems}')
        origins = rr.patch_origins([], extra)
        for path in extra:
            fork['patches'].append({'file': path.name, 'sha256': rr.sha256_file(path),
                                    'origin': origins[path.name], 'capabilities': []})
        for key in ('eboot_sha256', 'eboot_build_id', 'child_loader_sha256'):
            fork[key] = rr.PENDING
        doc['build']['template']['zip_sha256'] = rr.PENDING
        del wine['checks']['runtime_' + NEW]
        # Temporary comparison values only. Keep the .45 release history as-is.
        wine['trial46'] = {name: wine['modules_sha256'][name] for name in MODULES}
        for name in MODULES:
            wine['modules_sha256'][name] = rr.PENDING
        old = doc['components'].pop('deathloop')
        wine['trial46'].update({name: old['files'][name]['sha256'] for name in FILES})
        return
    if (step != 'record' or fork['runtime_version'] != NEW or fork['eboot_sha256'] or
            fork['previous_runtime_versions'][-1] != OLD or OLD not in history or OLD not in series['previous'] or
            series['patches'] != 312 or 'deathloop' in doc['components'] or 'trial46' not in wine or
            any(wine['modules_sha256'][name] for name in MODULES) or
            [int(p['file'][:4]) for p in fork['patches'][-5:]] != list(range(171, 176))):
        raise ValueError('prepare the combined .46 trial first')
    prior = wine['trial46']
    provenance = (wine_dir / 'PROVENANCE.txt').read_text().splitlines()
    for entry in fork['patches']:
        if (rr.sha256_file(build.PATCH_DIR / entry['file']) != entry['sha256'] or
                f"  {entry['file']} {entry['sha256']}" not in provenance):
            raise ValueError('wrong Wine build provenance: ' + entry['file'])
    checks = (wine_dir / 'checks.txt').read_text().splitlines()
    if checks[1:2] != [f'series: {SERIES} patches, sha256 {SERIES_SHA}']:
        raise ValueError('expected the reviewed Wine series through 1317')
    kit = component(source)
    for name, kind, marker in (('d3d12core.dll', 'core', b'PW_HIST signal='),
                               ('libvulkan-deathloop.prx', 'driver', b'PW_MARK seen=')):
        other = doc['components']['remedy']['files'][name.replace('-deathloop', '-remedy')]
        if (kit['files'][name]['sha256'] in (prior[name], other['sha256']) or
                marker not in (source / name).read_bytes()):
            raise ValueError('stale or wrong DEATHLOOP ' + kind)
    changes = {}
    for name in wine['ship']:
        path = build.built_module(wine_dir, name)
        digest = rr.sha256_file(path)
        if name in MODULES:
            if digest in (prior[name], history[OLD][name]) or not path.stat().st_size:
                raise ValueError('stale or empty module: ' + name)
            changes[name] = (digest, path.stat().st_size)
        elif digest != wine['modules_sha256'][name]:
            raise ValueError('unexpected module change: ' + name)
    if set(changes) != set(MODULES):
        raise ValueError('incomplete Wine module list')
    for name, (digest, size) in changes.items():
        wine['modules_sha256'][name] = digest
        wine['modules_size'][name] = size
    del wine['trial46']
    series.update(patches=SERIES, sha256=SERIES_SHA)
    series['added'].append('1313-1317 (fork 0171-0175: open_process, NT QPC, write watch and native statistics)')
    doc['components']['deathloop'] = kit


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('step', choices=('prepare','record'))
    args = parser.parse_args()
    lock, _, ascii_only = rr.load(build.PW_LOCK)
    update(lock, args.step, build.OUT / 'wine-ps5/patched', build.ROOT / '.local/runtime04/pe/dlls/deathloop')
    rr.write_atomic(build.PW_LOCK, rr.dumps(lock, ascii_only))
