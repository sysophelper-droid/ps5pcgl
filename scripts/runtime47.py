#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Prepare .47 once, then record verified outputs before runtime_build.py pin.

prepare --driver-only accepts reviewed edits to RADV 0026 and heap 0001 only.
record --title-only requires already pinned .47 components and template.
record --base-only verifies the 0183/0184 base before the separate 1323 build.
audit checks both finished runtime ZIPs and the overlaid template before pin.
"""
import argparse
import copy
import json
from pathlib import Path
import re
import tempfile
import zipfile

if __package__:
    from . import runtime_build as build, runtime04_pe as pe
else:
    import runtime_build as build
    import runtime04_pe as pe

rr = build.rr
OLD, NEW = '0.2.0-ps5pcgl.46', '0.2.0-ps5pcgl.47'
OLD_LOCK = '7cd3ae6e993348a27838dbc840b21b060267c83e684d730c6ff118e48815503d'
SERIES = '10b5fcc24e34c80f0379d6d519cd5252b34b54e4fc93d86a71ad1a51cb2264ec'
BASE_SERIES = 'f5a16273c8400b2e3070b8a2d2d6eb219ff50e83d14a38695d70a83fc6c1ca97'
MODULES = ('x86_64-unix/ntdll.prx', 'x86_64-unix/ntdll.prx.elf', 'x86_64-unix/wineserver.prx')
# Already verified on candidate 0184. Even a clean .47 build must reproduce these.
PRX47 = (
    ('5e7005a5d552d7731744f58e3317a9931fb6e3fbfcb9c2d39b042ae68c14bafa', 972066),
    ('07ed39e41261cdf90b5dfc6a0394fe5d959cea502c0935ec6b04c1d85fc362d8', 1087788),
    ('61eb01b0432477fc7cf038fd058bd179c3dbe3326aa22337ce601e55d0749fee', 808763),
)
MASK = '0185-title-mask-steam-ids-in-session-log.patch'
TRUST = '0186-wine-wintrust-code-signing-roots.patch'
WINTRUST = {
    'x86_64-windows/wintrust.dll': {
        'template': 'drive_c/windows/system32/wintrust.dll',
        'previous_sha256': 'dc2469677fc37938626aaaaf14f3999d7641ca188e70fc687ef56b1b7fac83d9',
        'previous_template_sha256': '2ae1c218b2ad903f5ba99ae741c31771fcf9aebf2e65ab37d0e649f60ec26dda'},
    'i386-windows/wintrust.dll': {
        'template': 'drive_c/windows/syswow64/wintrust.dll',
        'previous_sha256': 'cf35a53f7da5064eb66b4d86c699dc50d0438d527bc4889a33e9bf8b88337813',
        'previous_template_sha256': '15d861c09e33016664fc5fc4138f48f9503fedb630f02bfa8fe9b8ae9f549738'},
}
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
                       '0270 / Wine 1129 (GPL-3.0), adapted as Wine 1322',
                       '--origin', '0186=Leonardo Lobato, Playden leolobato/prospero-win '
                       'ced042091a73341542e4312579b320330566b4b2, Wine 1051 (LGPL-2.1-or-later), '
                       'adapted as Wine 1323 by sysophelper. PC5 0257 / Wine 1121 (GPL-3.0) compared only']):
            raise ValueError('runtime_build.py bump failed')
        doc = rr.load(lock)[0]
    wine = doc['wine_ps5']
    series = wine['wine_series']
    series['previous'][OLD] = {k: series[k] for k in ('patches', 'sha256')}
    series.update(patches=323, sha256=SERIES)
    series['added'].append('1321-1322 (fork 0182-0183: PS5 directory listings and Top Spin 4 shared arena)')
    series['added'].append('1323 (fork 0186: PE Authenticode roots, x64 and i386 wintrust.dll)')
    doc['build']['template']['wine_pe_' + NEW] = {
        name: dict(spec, sha256=rr.PENDING, size=0) for name, spec in WINTRUST.items()}
    for key in ('modules_sha256', 'modules_size'):
        wine.setdefault('previous_' + key, {})[OLD] = {name: wine[key][name] for name in MODULES}
    for name, (value, size) in zip(MODULES, PRX47):
        wine['modules_sha256'][name], wine['modules_size'][name] = value, size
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
    for spec in build.paired_pe(data).values():
        del spec['sha256'], spec['size']
    dx, kit = (data['components'][k] for k in ('dxvk', 'deathloop'))
    dx['dlls'] = list(dx['dlls'])
    for item in kit['files'].values():
        del item['sha256']
    for entry in kit['patches'] + kit['files_in_repo']:
        if entry.get('file') in (RADV, HEAP) or entry.get('path') in (PATCHES + RADV, PATCHES + HEAP):
            del entry['sha256']
    return digest(data)


SETTLED = 'be021bce913d93cb9d087048b2510a7dcc4f3110bbf6ee11b0e90ff5c728e01e'


def check_inputs(doc):
    if doc['fork']['runtime_version'] != NEW or inputs_digest(doc) != SETTLED:
        raise ValueError('expected the reviewed .47 inputs and .46 history')
    errors = rr.problems(doc, build.PATCH_DIR, build.rm.CAPABILITIES, pinned=False)
    if errors or rr.new_patches(doc, build.PATCH_DIR):
        raise ValueError(f'expected fork through 0186: {errors}')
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


def receipt(doc, folder, *, base=False, partial=False):
    """Only the old, fully pinned 160-module set may use the 0183/0184 receipt."""
    wine = doc['wine_ps5']
    patches = wine['upstream_patches'] + doc['fork']['patches']
    expected = [f"  {p['file']} {p['sha256']}" for p in patches]
    lines = (folder / 'PROVENANCE.txt').read_text().splitlines()
    actual = [line for line in lines if line.startswith('  ') and '.patch ' in line]
    count, sha = 323, SERIES
    if base and actual != expected:
        if ([p['file'] for p in patches[-3:]] != [GUARD, MASK, TRUST] or
                actual not in (expected[:-3], expected[:-2]) or
                not all(wine['modules_sha256'][name] for name in wine['ship'])):
            raise ValueError('wrong Wine provenance for reuse')
        count, sha = 322, BASE_SERIES
    elif actual != expected:
        raise ValueError('wrong Wine provenance, need 0186 for wintrust')
    src = doc['build']['wine']
    if [line for line in lines if line.startswith('wine: ')] != [
            f"wine: {src['repository']} {src['revision']}, {count} patches (series sha256 {sha})"]:
        raise ValueError('wrong Wine source or series in provenance')
    variant = 'wintrust' if partial else 'patched'
    if (folder / 'checks.txt').read_text().splitlines()[:2] != [
            f'variant: {variant}', f'series: {count} patches, sha256 {sha}']:
        raise ValueError('wrong Wine series in ' + str(folder))
    sums = {}
    for line in (folder / 'SHA256SUMS').read_text().splitlines():
        value, name = line.split()
        if name in sums:
            raise ValueError('duplicate Wine module: ' + name)
        sums[name] = value
    if partial and set(sums) != {'pe/' + name for name in WINTRUST}:
        raise ValueError('expected only both wintrust DLLs in partial receipt')
    return sums


def check_pe(name, path):
    data = path.read_bytes()
    offset = int.from_bytes(data[60:64], 'little')
    machine = b'\x64\x86' if name.startswith('x86_64-') else b'\x4c\x01'
    if (data[:2] != b'MZ' or data[offset:offset+6] != b'PE\0\0' + machine or
            not all(der in data for der in root_certificates())):
        raise ValueError('wrong PE architecture or missing Wine 1323 roots: ' + name)


def root_certificates():
    text = (build.PATCH_DIR / TRUST).read_text()
    arrays = re.findall(r'^\+\+static const BYTE codesign_root\d+\[\] = \{(.*?)^\+\+\};', text, re.M | re.S)
    roots = [bytes(int(v, 16) for v in re.findall(r'0x([0-9a-f]{2})', a)) for a in arrays]
    if len(set(roots)) != 9 or not all(roots):
        raise ValueError('expected nine distinct roots')
    return roots


def verify_wine(doc, folder, *, base_only=False):
    wine = doc['wine_ps5']
    paired = build.paired_pe(doc)
    partial = (folder / 'wintrust').is_dir()
    sums = receipt(doc, folder, base=partial or base_only)
    extra = folder / 'wintrust' if partial else folder
    if not base_only and partial:
        extra_sums = receipt(doc, extra, partial=True)
    else:
        extra_sums = sums
    problems, results = [], {}
    for name in wine['ship'] + ([] if base_only else list(paired)):
        new = name in paired
        root = extra if new else folder
        path = build.built_module(root, name)
        try:
            value, size = output(path), path.stat().st_size
        except (ValueError, OSError) as exc:
            problems.append(str(exc))
            continue
        before = paired[name]['previous_sha256'] if new else wine['modules_sha256'][name]
        if before != value:
            print(f'Wine change {name} {before} -> {value}')
        if (extra_sums if new else sums).get(str(path.relative_to(root))) != value:
            problems.append('Wine SHA256SUMS mismatch: ' + name)
        if new:
            pin = paired[name]
            if value == before or (pin['sha256'] and (value, size) != (pin['sha256'], pin['size'])):
                problems.append('stale or changed wintrust: ' + name)
            results[name] = (value, size)
        elif (value, size) != (before, wine['modules_size'][name]):
            problems.append('unexpected Wine change: ' + name)
    problems.extend(output_problems(doc, folder, sums, extra_sums, base_only))
    if problems:
        raise ValueError('\n'.join(problems))
    elf = (folder / 'prx/ntdll.prx.elf').read_bytes()
    if not all(token in elf for token in (b'PW_SHOW_PS5STEAM', b'PW_TS4_DMEM', b'pw_wineserver_rex')):
        raise ValueError('ntdll lacks 1321 or 1322')
    for name in results:
        check_pe(name, build.built_module(extra, name))
    for name, (value, size) in results.items():
        paired[name].update(sha256=value, size=size)


# The PS5 build also produces modules that do not replace release files.
# Compare those bytes too (0183 SHA256SUMS, including crypt32.prx).
UNSHIPPED = {
    'prx/crypt32.prx': '8a61e13cfe181ec571747866a475a75bcef809b3c75f0f2455e07dade56a32ca',
    'prx/dwrite.prx': '18738d07dd95ccc07c1a77ca140a2db8a0213d27b777975d3aa4c0dd216fc55a',
    'prx/libfreetype.prx': 'dc7a8fea1fbed568d4f416bd027221c0ea613dcca4d20361330c8f0d44ba2165',
    'prx/opengl32.prx': 'fff70d7a231b9b0806c2ae049749154bce8126b5a1209ebb2aa1ec4514c4072b',
    'prx/winevulkan.prx': '6a68c40cb1833d5d65ffc9da896c04fba35eb5b6322696a1410aca55736b6a1d',
    'prx/ws2_32.prx': 'bda16f090bbba816d54c805b250ddf900545265bb5ff48e5dc4ce480d5a10628',
    'pe/i386-windows/win32u.dll': 'bb7ea76ac48a0eebc113c5d979df9a34427cff1f35a76295acd3960535b201fb',
    'pe/i386-windows/winevulkan.dll': '2462a75e38142658612be93912c3ca2e13d60f5ae4adcff39e70df690e39ac2f',
    'pe/i386-windows/xinput1_1.dll': 'e61f8fe4ebdcf356f9e4c2ca1d5e341b17dcbadb3b356b2ec40ad99c0b65333e',
    'pe/i386-windows/xinput1_2.dll': '78e95c442ad550db2fe09e5f87593770b0acb025820bd9049d4d0498f095714d',
    'pe/i386-windows/xinput1_4.dll': '1fdf8e59893ff2f7bd8f80854701ff3af00d17a77b998d9e25ff87dbe5ae1260',
    'pe/i386-windows/xinputuap.dll': '2f9293942883a0b9d753f5cfbc3b6e2f99cf680298d1ab1fb7bdb9357102d038',
    'pe/x86_64-windows/win32u.dll': '3c055d67f3b18f9e351abd64fa7681d40165e4c7c6ffc6758f22a446b1a4263e',
    'pe/x86_64-windows/winevulkan.dll': 'd2cdd6a766a17a42c9e146130b87f6587b78161e72bf601373537260b2f80bb2',
    'pe/x86_64-windows/xinput1_1.dll': '0b851bf5623877af922c70d76ad9b1186c9a1fec83725b6d289bcaba1f9749ba',
    'pe/x86_64-windows/xinput1_2.dll': '683f22a09a0bc3fd45e9cf329d6e43c1d6a61ba313d8d83d7616cde6caa421df',
    'pe/x86_64-windows/xinput1_4.dll': '6fd9e0d7eb62015f2f0486db92fcc9e389dcde877ba54680ae5ea04e8b18c08f',
    'pe/x86_64-windows/xinputuap.dll': '03d2d90d2be7a2fc07a4081b347757be9e31212b572f0a2f5c2e5080f691c50a',
}


def output_problems(doc, folder, sums, extra_sums, base_only):
    expected = {str(build.built_module(folder, name).relative_to(folder))
                for name in doc['wine_ps5']['ship']} | UNSHIPPED.keys()
    partial = (folder / 'wintrust').is_dir()
    roots = [folder, folder / 'wintrust'] if partial and not base_only else [folder]
    failures = []
    for root in roots:
        allowed = set(expected) if root == folder else set()
        if root == roots[-1] and not base_only:
            allowed.update('pe/' + name for name in WINTRUST)
        actual = {str(p.relative_to(root)) for pattern in ('prx/*.prx', 'prx/*.prx.elf', 'pe/*-windows/*.dll')
                  for p in root.glob(pattern)}
        entries = sums if root == folder else extra_sums
        for name in sorted((allowed ^ actual) | (allowed ^ entries.keys())):
            failures.append(f'{root.name}/{name}: missing or unexpected output or receipt')
        if root == folder:
            for name, old in UNSHIPPED.items():
                if name in actual:
                    try:
                        value = output(root / name)
                    except (ValueError, OSError) as exc:
                        failures.append(str(exc))
                        continue
                    if old != value or entries.get(name) != value:
                        failures.append(f'{name} {old} -> {value} (receipt {entries.get(name)})')
    return failures


# Sorted path -> SHA-256 from the pinned 0184 .47 manifests. Include inherited
# Wine files outside the rebuild list, and every ordinary file of the template.
TLS_BUNDLE = 'win/wine/share/wine/ca-certificates.crt'
TLS_SHA256 = 'a41b5d356aea97a529fe27e0f7316d2f9d946d75927476cf9cf1b90637d00505'
RUNTIME_FILES = '2e985fd1d6e94481065c6c2bacfd22111c87fe59cb8f412940c2795218b33f4d'
TEMPLATE_FILES = 'b6c998a497e8c0f010a1584a05e64b66fef3743c900453e48bf7a06fca625296'


def audit_archive(doc, path, prefix, template=False):
    with zipfile.ZipFile(path) as archive:
        files = {}
        for member in archive.infolist():
            if member.is_dir() or not member.filename.startswith(prefix):
                continue
            name = member.filename[len(prefix):]
            if template and name == 'template.json':
                continue
            if name in files:
                raise ValueError('duplicate archive member: ' + name)
            files[name] = rr.sha256_bytes(archive.read(member))
    # The standalone and private archives share a Wine tree. Normalize
    # only the reviewed replacements before comparing the complete map.
    errors = []
    for module, spec in build.paired_pe(doc).items():
        name = spec['template'] if template else module
        before = spec['previous_template_sha256' if template else 'previous_sha256']
        after = files.get(name)
        if not spec['sha256'] or after != spec['sha256'] or after == before:
            errors.append(f'{path.name}: wrong {name}')
        if before != after:
            print(f'{path.name}: changed {name} {before} -> {after}')
        files[name] = before
    if not template:
        # The private driver has its own receipt and a separate rebuild mode.
        driver = doc['components']['deathloop']['files'][DRIVER]
        key = 'x86_64-unix/' + DRIVER
        if key in files and files[key] != driver['sha256']:
            errors.append(f"{path.name}: wrong {key} {files[key]}")
        if key in files and files[key] == driver['sha256']:
            files[key] = 'f457b7659d91d0b0a904252c9161ff7cb622852aedf9933f2476423c8488f0b6'
    baseline = TEMPLATE_FILES if template else RUNTIME_FILES
    if digest(dict(sorted(files.items()))) != baseline:
        errors.append(f'{path.name}: unexpected changes outside wintrust')
        # Optional local index for per-file diagnostics. The digest above
        # remains authoritative even if this index is missing or modified.
        index = build.ROOT / '.local/runtime47-rc/0184-files.json'
        if index.is_file():
            old = json.loads(index.read_text())['template' if template else 'wine']
            if digest(dict(sorted(old.items()))) == baseline:
                for name in sorted(files.keys() | old.keys()):
                    if files.get(name) != old.get(name):
                        errors.append(f"{name} {old.get(name)} -> {files.get(name)}")
    if errors:
        raise ValueError('\n'.join(errors))


def audit(doc):
    check_inputs(doc)
    if not all(spec['sha256'] for spec in build.paired_pe(doc).values()):
        raise ValueError('record both wintrust DLLs first')
    verify_wine(doc, build.OUT / 'wine-ps5/patched')
    for layout in ('title', 'intitle'):
        child = build.OUT / 'title-build' / layout / 'pw_child.elf'
        if output(child) != doc['fork']['previous'][OLD]['child_loader_sha256']:
            raise ValueError(f'{layout}: unexpected child loader change')
    audit_archive(doc, build.OUT / 'template-build' / build.rm.template_zip_name(NEW),
                  build.template_base(NEW), True)
    for version, root in [(NEW, 'homebrew/' + build.TITLE_ID), (NEW + '-in-title', 'pw-' + NEW)]:
        path = build.OUT / 'package' / version
        info = json.loads((path / 'package.json').read_text())
        archive = path / info['zip']
        audit_archive(doc, archive, root + '/' + build.WINE_LIB_DIR + '/')
        # The TLS bundle lives outside lib/wine and must remain the stock one.
        with zipfile.ZipFile(archive) as package:
            if rr.sha256_bytes(package.read(root + '/' + TLS_BUNDLE)) != TLS_SHA256:
                raise ValueError(f'{version}: changed {TLS_BUNDLE}')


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


def record(doc, wine_dir, source, driver_only=False, *, title_only=False, base_only=False):
    check_inputs(doc)
    dx, kit = (doc['components'][k] for k in ('dxvk', 'deathloop'))
    if (driver_only or title_only or base_only) and not all([kit['files'][CORE]['sha256'], *dx['dlls'].values(),
                                                *doc['wine_ps5']['modules_sha256'].values()]):
        raise ValueError('record a full .47 build first')
    if (title_only or driver_only) and not all(x['sha256'] for x in build.paired_pe(doc).values()):
        raise ValueError('record both wintrust DLLs first')
    if base_only and not kit['files'][DRIVER]['sha256']:
        raise ValueError('reuse needs a pinned driver')
    if title_only:
        template = doc['build']['template']['zip_sha256']
        if not (kit['files'][DRIVER]['sha256'] and doc['fork']['child_loader_sha256'] and template):
            raise ValueError('title-only needs the pinned .47 driver, child and template')
        if output(build.OUT / 'template-build' / build.rm.template_zip_name(NEW)) != template:
            raise ValueError('template changed since the full .47 build')
    verify_wine(doc, wine_dir, base_only=base_only)
    verify_dxvk(dx, source / dx['from'])
    verify_pair(doc, source / kit['from'])
    return doc


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('step', choices=('prepare', 'record', 'audit'))
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--driver-only', action='store_true')
    mode.add_argument('--title-only', action='store_true')
    mode.add_argument('--base-only', action='store_true', help='check the prior Wine and component builds before 1323')
    args = parser.parse_args()
    if (args.title_only or args.base_only) and args.step != 'record':
        parser.error('reuse checks require record')
    try:
        doc, before, ascii_only = rr.load(build.PW_LOCK)
        if args.step == 'audit':
            audit(doc)
            return
        if args.step == 'prepare':
            doc = prepare(doc, args.driver_only)
        else:
            record(doc, build.OUT / 'wine-ps5/patched', pe.OUT, args.driver_only, title_only=args.title_only,
                   base_only=args.base_only)
        after = rr.dumps(doc, ascii_only)
        if before != after:
            rr.write_atomic(build.PW_LOCK, after)
        print(NEW, args.step, 'updated' if before != after else 'verified')
    except (OSError, KeyError, ValueError, rr.ReleaseError, zipfile.BadZipFile) as error:
        parser.error(str(error))


if __name__ == '__main__':
    main()
