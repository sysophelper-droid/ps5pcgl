#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Record the Wine and per-game component pins that runtime_build.py pin does not manage."""
import argparse
import re
from pathlib import Path

if __package__:
    from . import runtime_build as build
else:
    import runtime_build as build

rr = build.rr
OLD, NEW = '0.2.0-ps5pcgl.45', '0.2.0-ps5pcgl.46'
MODULES = ('x86_64-unix/ntdll.prx', 'x86_64-unix/ntdll.prx.elf', 'x86_64-unix/wineserver.prx')
FILES = {'d3d12core.dll': 'deathloop/d3d12core.dll', 'libvulkan-deathloop.prx': build.WINE_UNIX_DIR + '/libvulkan-deathloop.prx'}


def component(source: Path):
    spec = {'version': 'VKD3D-Proton 3.0.1, RADV of wine_ps5.radv', 'build': 'ps5pcgl.1',
            'license': 'LGPL-2.1-or-later (d3d12core.dll), GPL-3.0-or-later (driver, Mesa itself MIT)',
            'built_by': 'docker/runtime/deathloop/build.sh', 'from': 'dlls/deathloop',
            'patches': [], 'files_in_repo': [], 'files': {}}
    for path in [build.PATCH_DIR / 'deathloop' / name for name in
                 ('vkd3d-0003-deathloop-tier2.patch', 'radv-0022-count-visible-once.patch')] + [
                     build.DOCKER_DIR / 'deathloop' / name for name in ('build.sh', 'core.sh')]:
        digest = rr.sha256_file(path)
        spec['files_in_repo'].append({'path': str(path.relative_to(build.ROOT)), 'sha256': digest,
                                      'to': 'ps5steam-source/deathloop/' + path.name})
        if path.suffix == '.patch':
            spec['patches'].append({'file': 'deathloop/' + path.name, 'sha256': digest,
                                    'origin': 'PS5 PC Game Launcher (sysophelper)'})
    for name, target in FILES.items():
        path = source / name
        if not path.is_file() or path.is_symlink() or not path.stat().st_size:
            raise ValueError(f'build the DEATHLOOP pair first: {name}')
        spec['files'][name] = {'sha256': rr.sha256_file(path), 'to': target}
    return spec


def update(doc, step, wine_dir, source):
    fork, wine = doc['fork'], doc['wine_ps5']
    series, history = wine['wine_series'], wine['previous_modules_sha256']
    if (fork['runtime_version'] != NEW or fork['previous_runtime_versions'][-1] != OLD or
            fork['eboot_sha256'] or 'deathloop' in doc['components'] or OLD in series['previous'] or
            [p['file'][:4] for p in fork['patches'][-4:]] != ['0167','0168','0169','0170']):
        raise ValueError('only the unpinned .46 after .45, with fork patches 0167-0170')
    if step == 'prepare':
        if OLD in history or not all(rr.HEX64.fullmatch(wine['modules_sha256'][name]) for name in MODULES):
            raise ValueError('Wine already prepared')
        history[OLD] = {name: wine['modules_sha256'][name] for name in MODULES}
        for name in MODULES:
            wine['modules_sha256'][name] = rr.PENDING
        return
    if step != 'record' or OLD not in history or any(wine['modules_sha256'][name] for name in MODULES):
        raise ValueError('prepare the Wine pins first')
    provenance = (wine_dir / 'PROVENANCE.txt').read_text().splitlines()
    for entry in fork['patches']:
        if f"  {entry['file']} {entry['sha256']}" not in provenance:
            raise ValueError('wrong Wine build provenance: ' + entry['file'])
    match = re.fullmatch(r'series: 312 patches, sha256 ([a-f0-9]{64})', (wine_dir / 'checks.txt').read_text().splitlines()[1])
    if not match:
        raise ValueError('expected Wine through 1312')
    for name in wine['ship']:
        path = build.built_module(wine_dir, name)
        digest = rr.sha256_file(path)
        if name in MODULES:
            if digest == history[OLD][name] or not path.stat().st_size:
                raise ValueError('stale or empty module: ' + name)
            wine['modules_sha256'][name] = digest
            wine['modules_size'][name] = path.stat().st_size
        elif digest != wine['modules_sha256'][name]:
            raise ValueError('unexpected module change: ' + name)
    series['previous'][OLD] = {key: series[key] for key in ('patches','sha256')}
    series.update(patches=312, sha256=match[1])
    series['added'].append('1308-1312 (fork 0167-0169: SUD trials, syscall statistics and Steam helper gate)')
    doc['components']['deathloop'] = component(source)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('step', choices=('prepare','record'))
    args = parser.parse_args()
    lock, _, ascii_only = rr.load(build.PW_LOCK)
    update(lock, args.step, build.OUT / 'wine-ps5/patched', build.ROOT / '.local/runtime04/pe/dlls/deathloop')
    rr.write_atomic(build.PW_LOCK, rr.dumps(lock, ascii_only))
