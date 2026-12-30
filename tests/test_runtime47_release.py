# SPDX-License-Identifier: GPL-3.0-or-later
"""Release inputs, digest recording, and (when built) both .47 packages and the app handoff."""
import copy
import json
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
from unittest.mock import patch
import zipfile

from scripts import runtime47 as rc
from tests.test_runtime46 import release46

b, rr = rc.build, rc.rr
ROOT, V, OLD = b.ROOT, rc.NEW, rc.OLD
PACKAGE = b.OUT / 'package' / V
RELEASE = b.RELEASE_DIR / ('runtime-' + V)
LOCK = b.locks()[0]


def component(name):
    spec = LOCK['components'][name]
    return spec.get('previous', {}).get(V, spec)


def prx_imports(data):
    """Read the actual undefined dynamic symbols, including weak ones, from a plaintext PS5 SELF."""
    if data[:4] != b'\x54\x14\xf5\xee':
        raise ValueError('expected PS5 SELF')
    count, = struct.unpack_from('<H', data, 24)
    elf = 32 + 32 * count
    if data[elf:elf + 6] != b'\x7fELF\x02\x01':
        raise ValueError('expected little-endian ELF64')
    phoff, = struct.unpack_from('<Q', data, elf + 32)
    stride, n = struct.unpack_from('<HH', data, elf + 54)
    headers = [struct.unpack_from('<II6Q', data, elf + phoff + i * stride) for i in range(n)]
    loads = []
    for flags, offset, size, mem in struct.iter_unpack('<4Q', data[32:elf]):
        if flags & 0x800:
            segment = headers[(flags >> 20) & 0xfff]
            if flags & 0xa or size != mem or offset + size > len(data):
                raise ValueError('invalid, encrypted or compressed segment')
            loads.append((segment[3], size, offset))

    def read(address, length):
        for start, size, offset in loads:
            if start <= address and address + length <= start + size:
                pos = offset + address - start
                return data[pos:pos + length]
        raise ValueError('dynamic data outside file-backed segment')

    dynamic, = [h for h in headers if h[0] == 2]
    entries = list(struct.iter_unpack('<QQ', read(dynamic[3], dynamic[5])))
    tags = dict(entries)
    strings = read(tags[5], tags[10])  # DT_STRTAB, DT_STRSZ
    symbols = read(tags[6], tags[0x6100003f])  # DT_SYMTAB, DT_SCE_SYMTABSZ
    if tags[11] != 24:
        raise ValueError('unexpected DT_SYMENT')

    def string(pos):
        return strings[pos:strings.index(0, pos)].decode('ascii')

    names = {string(name) for name, info, other, section, value, size in struct.iter_unpack('<IBBHQQ', symbols)
             if name and section == 0}
    providers = {(tag, value >> 32, string(value & 0xffffffff))
                 for tag, value in entries if tag in (1, 0x61000045, 0x61000049)}
    if not names or not providers:
        raise ValueError('empty import table')
    return names, providers


class Inputs(unittest.TestCase):
    def test_driver_imports(self):
        # The RC script runs Inputs both before the build and after the
        # new driver is linked. Check the actual PRX even when stripped.
        kit = component('deathloop')
        candidate = rc.pe.OUT / kit['from'] / rc.DRIVER
        stock = b.OUT / 'wine-ps5/patched/prx/libvulkan.prx'
        if not candidate.is_file() or not stock.is_file():
            self.skipTest('needs local stock and DEATHLOOP PRXs')
        stock_hash = LOCK['wine_ps5']['modules_sha256']['x86_64-unix/libvulkan.prx']
        if LOCK['fork']['runtime_version'] == V:
            self.assertEqual(rr.sha256_file(stock), stock_hash)
        symbols, providers = prx_imports(stock.read_bytes())
        data = candidate.read_bytes()
        if kit['files'][rc.DRIVER]['sha256']:
            self.assertEqual(rr.sha256_bytes(data), kit['files'][rc.DRIVER]['sha256'])
        imports, dependencies = prx_imports(data)
        self.assertFalse(imports - symbols, sorted(imports - symbols))
        self.assertFalse(dependencies - providers, sorted(dependencies - providers))
        # Verify that a single changed NID in a real table is detected.
        old = min(imports).encode()
        changed = data.replace(old + b'\0', b'X' * len(old) + b'\0')
        self.assertTrue(prx_imports(changed)[0] - symbols)

    def test_lock_and_history(self):
        fork, w = LOCK['fork'], LOCK['wine_ps5']
        self.assertIn(V, [fork['runtime_version'], *fork['previous']])
        self.assertEqual(fork['previous'][OLD], {
            'eboot_sha256': '930c6f13fef93d933f3b47985a2a324b8a032c8bc1e250227ef1761e6da56375',
            'eboot_build_id': 'e3b4b1ee47b3ba12dd902d113f5c2eb9b7ed75b4',
            'child_loader_sha256': 'ef32bd3a066437d4ca7b2fe0ae89403bcb6237e0a06c5ccb1901b70c27a42ebd',
        })
        self.assertEqual(LOCK['build']['template']['previous_zip_sha256'][OLD],
                         '3460d9548ad0c4c5a6c4e0ea6a4594c3d8937c4f1d97bd9722624e93538fa22f')
        series = w['wine_series']['previous'].get(V, w['wine_series'])
        self.assertEqual((series['patches'], series['sha256']), (323, rc.SERIES))
        self.assertEqual(w['wine_series']['previous'][OLD]['patches'], 320)
        self.assertEqual(set(w['previous_modules_sha256'][OLD]), set(rc.MODULES))
        self.assertEqual(b.verify_tree(need_downloads=False), [])
        new = [p for p in fork['patches'] if '0181' <= p['file'][:4] <= '0186']
        self.assertEqual([p['file'][:4] for p in new], ['0181', '0182', '0183', '0184', '0185', '0186'])
        self.assertEqual([p['capabilities'] for p in new], [[]] * 6)
        self.assertEqual([x['file'] for x in new[-3:]], [rc.GUARD, rc.MASK, rc.TRUST])
        paths = {line.split()[-1] for line in (b.PATCH_DIR / rc.GUARD).read_text().splitlines()
                 if line.startswith('diff --git ')}
        self.assertEqual(paths, {'b/native/wine64_main.c', 'b/native/pw_guard_direct.h',
                                 'b/src/pw_memory_guard.c', 'b/src/pw_memory_guard.h'})
        self.assertIn('Playden', new[0]['origin'])
        self.assertIn('ad763b5612b4dbfc9c1c416f8d928b15b3dfa40b', new[2]['origin'])
        for item, author in zip(new, (rr.OWN_AUTHOR, rr.OWN_AUTHOR, 'PC5 <pc5@invalid>', rr.OWN_AUTHOR,
                                      rr.OWN_AUTHOR, 'prospero-win <prospero-win@invalid>')):
            self.assertEqual(rr.patch_header(b.PATCH_DIR / item['file'])[0], author)
        if fork['runtime_version'] == V:
            rc.check_inputs(LOCK)
            self.assertEqual(rc.digest(release46()), rc.OLD_LOCK)
            self.assertEqual(len(w['ship']), 160)
            self.assertTrue(all(w['modules_sha256'].values()))
            for name, pair in zip(rc.MODULES, rc.PRX47):
                self.assertEqual((w['modules_sha256'][name], w['modules_size'][name]), pair)
                self.assertNotEqual(pair[0], w['previous_modules_sha256'][OLD][name])
            self.assertEqual(b.paired_pe(LOCK).keys(), rc.WINTRUST.keys())
            for name, spec in b.paired_pe(LOCK).items():
                if not spec['sha256']:
                    self.assertFalse(spec['size'])
                    self.assertFalse(fork['eboot_sha256'])
                    self.assertFalse(LOCK['build']['template']['zip_sha256'])
                else:
                    self.assertRegex(spec['sha256'], rr.HEX64)
                    self.assertNotEqual(spec['sha256'], spec['previous_sha256'])
                    self.assertGreater(spec['size'], 0)

    def test_component_sources(self):
        kit, dx = component('deathloop'), component('dxvk')
        self.assertEqual(kit['previous'][OLD]['files'][rc.CORE]['sha256'],
                         '5a9da13f9a4f4beb3a8f55f049364d884d3c90b7ba0a2fc2f329f9a6b99b1846')
        self.assertEqual(kit['previous'][OLD]['files'][rc.DRIVER]['sha256'],
                         'c717e1cd599a12fd58e77bf7195c960f89c6bba46531320fce581cf276850248')
        self.assertEqual(dx['build'], '2.6.2-prospero3-ps5pcgl.3')
        self.assertEqual(len(dx['dlls']), 10)
        self.assertEqual(dx['patches'][7]['file'], rc.DXVK)
        self.assertEqual(set(kit['files']), {rc.DRIVER, rc.CORE})
        self.assertEqual(kit['heap_source'], rc.SDK)
        native = json.loads((ROOT / 'third_party/radv/UPSTREAM.json').read_text())
        self.assertEqual(rc.SDK['revision'], native['sources']['sdk_fork']['revision'])
        self.assertNotEqual(rc.SDK['revision'], LOCK['wine_ps5']['radv']['payload_sdk']['revision'])
        for spec in (kit, dx):
            for item in spec['patches']:
                name = item['file']
                if name in rc.ORIGINS:
                    self.assertEqual(rr.patch_header(b.PATCH_DIR / name)[0], rr.OWN_AUTHOR)
                self.assertIn({'path': rc.PATCHES + name, 'sha256': item['sha256'], 'to': 'ps5steam-source/' + name},
                              spec['files_in_repo'])
        for script in ('core47.sh', 'build47.sh'):
            subprocess.run(['bash', '-n', ROOT / rc.TOOLS / script], check=True)
        core = (ROOT / rc.TOOLS / 'core47.sh').read_text()
        self.assertIn(rc.VKD3D, core)
        self.assertIn(LOCK['components']['vkd3d_proton']['commit'], core)
        sources = b.sources_text(LOCK, {'version': V}, '')
        for word in ('Playden', 'PC5', 'GPL-3.0', 'MIT-0', 'dlmalloc', rc.SDK['sha256'], rc.SDK['revision'],
                     rc.VKD3D, rc.RADV, rc.HEAP, rc.DXVK, rc.GUARD, rc.MASK, rc.TRUST, 'ced042091a', 'Zlib'):
            self.assertIn(word, sources)

    def test_app_handoff(self):
        if LOCK['fork']['runtime_version'] == V:
            version = (ROOT / 'VERSION').read_text().strip()
            self.assertEqual(version, '1.6.0')
            self.assertEqual(json.loads((ROOT / 'packaging/sce_sys/param.json').read_text())['contentVersion'], '01.006.000')
            pin = b.PIN_HEADER.read_text()
            if f'#define RUNTIME_PIN_VERSION "{OLD}"' in pin:
                self.assertEqual(rr.sha256_file(b.PIN_HEADER),
                                 'c08137c4bf5b02fb5c2351323b0bc0ef5286c02f81318b1502d9e051da31cf89')
                selected = OLD
            else:
                if not LOCK['fork']['eboot_sha256']:
                    # The prior unpublished .47 app remains intact until both new hosts are built.
                    self.assertEqual(rr.sha256_file(b.PIN_HEADER),
                                     '32ef49a20756524afc99f58c6b90af9fee3e9729c809a994f6fd45b4b8f6a88b')
                self.assertIn(f'#define RUNTIME_PIN_VERSION "{V}"', pin)
                selected = V
            self.assertIn(f'#define PS5PCGL_PRIVATE_RUNTIME_VERSION "{selected}"',
                          (ROOT / 'src/runtime_prospero.h').read_text())

    def test_documentation(self):
        for lang in ('docs', 'docs/en'):
            text = (ROOT / lang / 'RUNTIME_47.md').read_text()
            for word in (V, '1.6.0', '0181', '0182', '0183', '0184', '0185', '0186', '1321', '1322', '1323', '323', rc.SERIES, '0026',
                         'PW_GUARD_PIECES=0', 'usable_mib', 'largest_mib', 'build.sh wintrust', 'record --base-only',
                         'PW_TS4_DMEM=0', 'PW_SHOW_PS5STEAM=1', 'PW_DEATHLOOP_HEAP=0', 'RUNTIME_46.md',
                         'PW_DEATHLOOP_CS=0', 'PW_DL cs', 'vkTrimCommandPool', 'USE_SPIN_LOCKS=1', 'MMAP_CLEARS=1',
                         'runtime47.py prepare', 'runtime47.py record', 'SHA-256', 'pw.bin', 'MIT-0'):
                self.assertIn(word, text)
            self.assertNotIn('runtime47_trial', text)


@unittest.skipUnless(LOCK['fork']['runtime_version'] == V, 'historical .47 transition')
class Transition(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.base = Path(tmp.name)
        self.folder = self.base / 'wine'
        self.doc = rc.prepare(release46())
        self.wine = self.doc['wine_ps5']
        self.dx, self.kit = (self.doc['components'][key] for key in ('dxvk', 'deathloop'))

    def test_prepared_lock(self):
        self.assertEqual(rc.prepare(copy.deepcopy(self.doc)), self.doc)
        for key in ('eboot_sha256', 'eboot_build_id', 'child_loader_sha256'):
            self.assertEqual(self.doc['fork'][key], '')
        self.assertFalse(any(self.dx['dlls'].values()))
        self.assertFalse(any(v['sha256'] for v in self.kit['files'].values()))
        self.assertEqual(rc.prepare(copy.deepcopy(self.doc), True), self.doc)
        with self.assertRaisesRegex(ValueError, 'full'):
            rc.record(self.doc, self.folder, self.base, True)
        self.doc['fork']['previous'][OLD]['eboot_build_id'] = 'f' * 40
        with self.assertRaisesRegex(ValueError, 'history'):
            rc.prepare(self.doc)

    def fixture(self):
        def write(path, data):
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
            return rr.sha256_file(path)
        # Stand-ins for unchanged binaries only. Keep the actual series, provenance order and all digest checks.
        rows = []
        for name in self.wine['ship']:
            path = b.built_module(self.folder, name)
            data = name.encode() + b'PW_SHOW_PS5STEAM PW_TS4_DMEM pw_wineserver_rex'
            sha = write(path, data)
            self.wine['modules_sha256'][name] = sha
            self.wine['modules_size'][name] = len(data)
            rows.append(f'{sha}  {path.relative_to(self.folder)}')
        extra = {}
        for rel in rc.UNSHIPPED:
            extra[rel] = write(self.folder / rel, rel.encode())
            rows.append(f'{extra[rel]}  {rel}')
        self.enterContext(patch.object(rc, 'UNSHIPPED', extra))
        for name in rc.WINTRUST:
            path = b.built_module(self.folder, name)
            machine = b'\x4c\x01' if name.startswith('i386') else b'\x64\x86'
            data = b'MZ' + bytes(58) + b'@\0\0\0PE\0\0' + machine + b''.join(rc.root_certificates())
            rows.append(f'{write(path, data)}  {path.relative_to(self.folder)}')
        (self.folder / 'SHA256SUMS').write_text('\n'.join(rows))
        self.receipt(self.folder)
        dx = self.base / self.dx['from']
        entries = {}
        for name in self.dx['dlls']:
            data = name.encode() + b' PW_DL dxgi'
            entries[name] = {'sha256': write(dx / name, data), 'size': len(data)}
        self.dx['licenses']['dxvk-LICENSE'] = write(dx / 'licenses/dxvk-LICENSE', b'Zlib')
        (dx / 'build.json').write_text(json.dumps(dict(dxvk=rc.pe.DXVK, files=entries, name=self.dx['build'],
                                                       patches=self.dx['patches'], licenses=self.dx['licenses'])))
        pair = self.base / self.kit['from']
        for target, name, inputs in (
                ('core', rc.CORE, ['docker/runtime/deathloop/build47.sh', 'docker/runtime/deathloop/core47.sh',
                                   rc.PATCHES + 'vkd3d-proton/000[12]-*', rc.PATCHES + 'deathloop/vkd3d-000[3-8]-*']),
                ('driver', rc.DRIVER, ['docker/runtime/deathloop/build47.sh', rc.PATCHES + 'deathloop/radv-002[2-6]-*',
                                       rc.PATCHES + rc.HEAP])):
            lines = [f'{rr.sha256_file(path)}  {path.relative_to(ROOT)}' for pat in inputs for path in sorted(ROOT.glob(pat))]
            lines.append(write(pair / name, name.encode()) + '  ' + name)
            (pair / (target + '.sha256')).write_text('\n'.join(lines) + '\n')
        self.enterContext(patch.object(rc, 'SETTLED', rc.inputs_digest(self.doc)))
        return dx, pair

    def test_record_and_refusals(self):
        dx, pair = self.fixture()
        for path in (self.folder / 'PROVENANCE.txt', self.folder / 'checks.txt', self.folder / 'prx/ntdll.prx.elf',
                     self.folder / 'prx/wineserver.prx', self.folder / 'pe/i386-windows/ntdll.dll',
                     dx / 'x64/dxgi.dll', dx / 'x86/d3d11.dll', pair / rc.CORE, pair / rc.DRIVER,
                     pair / 'driver.sha256'):
            with self.subTest(path=path):
                data = path.read_bytes()
                path.write_bytes(b'wrong')
                with self.assertRaises(ValueError):
                    rc.record(copy.deepcopy(self.doc), self.folder, self.base)
                path.write_bytes(data)
        recorded = rc.record(self.doc, self.folder, self.base)
        self.assertEqual(recorded, rc.record(copy.deepcopy(recorded), self.folder, self.base))
        self.assertTrue(all(self.wine['modules_sha256'].values()))
        self.assertTrue(all(self.dx['dlls'].values()))

    def test_driver_only_preserves_other_outputs(self):
        _, pair = self.fixture()
        rc.record(self.doc, self.folder, self.base)
        original = copy.deepcopy(self.doc)
        old = rr.sha256_file(b.PATCH_DIR / rc.RADV)
        read = rc.output
        with patch.object(rc, 'output', lambda p: 'd' * 64 if p == b.PATCH_DIR / rc.RADV else read(p)):
            rc.prepare(self.doc, True)
            self.assertEqual(self.kit['files'][rc.DRIVER]['sha256'], '')
            with self.assertRaisesRegex(ValueError, 'DEATHLOOP'):
                rc.record(self.doc, self.folder, self.base, True)
            receipt = pair / 'driver.sha256'
            before = rr.sha256_file(pair / rc.DRIVER)
            (pair / rc.DRIVER).write_bytes(b'revised driver')
            receipt.write_text(receipt.read_text().replace(old, 'd' * 64).replace(before, rr.sha256_file(pair / rc.DRIVER)))
            rc.record(self.doc, self.folder, self.base, True)
        self.assertEqual(self.wine, original['wine_ps5'])
        self.assertEqual(self.dx, original['components']['dxvk'])
        self.assertEqual(self.kit['files'][rc.CORE], original['components']['deathloop']['files'][rc.CORE])
        self.assertNotEqual(self.kit['files'][rc.DRIVER], original['components']['deathloop']['files'][rc.DRIVER])
        self.assertEqual(self.doc['fork'], original['fork'])
        self.assertEqual(self.doc['build'], original['build'])

    def receipt(self, folder, count=323, omit=0, variant='patched'):
        src = self.doc['build']['wine']
        sha = rc.SERIES if count == 323 else rc.BASE_SERIES
        patches = self.wine['upstream_patches'] + self.doc['fork']['patches']
        rows = [f"  {p['file']} {p['sha256']}\n" for p in patches[:len(patches)-omit]]
        (folder / 'checks.txt').write_text(f'variant: {variant}\nseries: {count} patches, sha256 {sha}\n')
        rows.append(f"wine: {src['repository']} {src['revision']}, {count} patches (series sha256 {sha})\n")
        (folder / 'PROVENANCE.txt').write_text(''.join(rows))

    def test_split_build_reuses_only_base_modules(self):
        self.fixture()
        rc.record(self.doc, self.folder, self.base)
        template = self.base / 'template-build' / b.rm.template_zip_name(V)
        template.parent.mkdir()
        template.write_bytes(b'new template')
        self.doc['build']['template']['zip_sha256'] = rr.sha256_file(template)
        self.doc['fork']['child_loader_sha256'] = 'a' * 64
        previous = copy.deepcopy(self.doc)
        self.receipt(self.folder, 322, 3)
        with self.assertRaisesRegex(ValueError, 'provenance'):
            rc.record(self.doc, self.folder, self.base)
        extra = self.folder / 'wintrust'
        extra.mkdir()
        sums = self.folder / 'SHA256SUMS'
        lines = sums.read_text().splitlines(keepends=True)
        sums.write_text(''.join(lines[:-2]))
        (extra / 'SHA256SUMS').write_text(''.join(lines[-2:]))
        for name in rc.WINTRUST:
            dst = b.built_module(extra, name)
            dst.parent.mkdir(parents=True, exist_ok=True)
            b.built_module(self.folder, name).rename(dst)
        self.receipt(extra, variant='wintrust')
        with patch.object(b, 'OUT', self.base):
            def reuse():
                return rc.record(self.doc, self.folder, self.base, title_only=True)

            for omit in (2, 3):
                self.receipt(self.folder, 322, omit)
                old = (self.folder / 'PROVENANCE.txt').read_bytes()
                self.assertEqual(reuse(), previous)
                self.assertEqual((self.folder / 'PROVENANCE.txt').read_bytes(), old)
            for count, omit in [(322, 4), (322, 1), (323, 3), (322, 0)]:
                self.receipt(self.folder, count, omit)
                with self.assertRaisesRegex(ValueError, 'provenance|series'):
                    reuse()
            self.receipt(self.folder, 322, 3)
            self.receipt(extra, 322, 3, 'wintrust')
            with self.assertRaisesRegex(ValueError, 'provenance'):
                reuse()
            self.receipt(extra, variant='wintrust')
            template.write_bytes(b'changed template')
            with self.assertRaisesRegex(ValueError, 'template'):
                reuse()
            template.write_bytes(b'new template')
            for name in ('prx/ntdll.prx', 'pe/i386-windows/dnsapi.dll', 'wintrust/pe/i386-windows/wintrust.dll'):
                (self.folder / name).write_bytes(b'wrong')
            with self.assertRaises(ValueError) as error:
                reuse()
            for name in ('ntdll.prx', 'dnsapi.dll', 'wintrust.dll'):
                self.assertIn(name, str(error.exception))


@unittest.skipUnless((PACKAGE / 'package.json').is_file(), 'no .47 package yet')
class Package(unittest.TestCase):
    def test_both_layouts(self):
        doc = json.loads((PACKAGE / f'UPSTREAM-{V}.json').read_text())
        if LOCK['fork']['runtime_version'] == V:
            if (not LOCK['fork']['eboot_sha256'] and doc['fork']['eboot_build_id'] == '5d36594a25df0b4eb5c3d228a613a0e3966cd6ff'
                    and doc['fork']['patches'] == LOCK['fork']['patches'][:-2]):
                self.skipTest('only the pre-0185 .47 packages are present')
            self.assertEqual(doc, LOCK)
        kit = doc['components']['deathloop']
        for private in (False, True):
            folder = PACKAGE.with_name(V + '-in-title') if private else PACKAGE
            info = json.loads((folder / 'package.json').read_text())
            self.assertEqual(info['version'], V)
            self.assertEqual(b.rm.sha256_file(folder / info['zip']), info['zip_sha256'])
            self.assertEqual(rr.sha256_file(folder / info['runtime_manifest']), info['runtime_manifest_sha256'])
            manifest = json.loads((folder / info['runtime_manifest']).read_text())
            self.assertEqual(b.rm.check_document(manifest), [])
            files = {f['path']: f['sha256'] for f in manifest['files']}
            self.assertEqual(files['ps5steam-source/' + rc.GUARD], rr.sha256_file(b.PATCH_DIR / rc.GUARD))
            with zipfile.ZipFile(folder / info['zip']) as archive:
                host_name = 'pw.bin' if private else 'eboot.bin'
                root = f'pw-{V}' if private else f'homebrew/{b.TITLE_ID}'
                data = archive.read(f'{root}/{host_name}')
                self.assertIn(b'PW_GUARD_PIECES', data)
                self.assertIn(b'guard pool usable_mib=', data)
            if not private:
                self.assertEqual(files['eboot.bin'], doc['fork']['eboot_sha256'])
            elif LOCK['fork']['runtime_version'] == V:
                host, build_id = rr.title_pins(b.OUT / 'title-build/intitle', doc)
                self.assertEqual((files['pw.bin'], build_id), (host, doc['fork']['eboot_build_id']))
            self.assertEqual(files['pw_child.elf'], doc['fork']['child_loader_sha256'])
            for name, sha in doc['wine_ps5']['modules_sha256'].items():
                self.assertEqual(files[b.WINE_LIB_DIR + '/' + name], sha)
            for name, spec in b.paired_pe(doc).items():
                self.assertEqual(files[b.WINE_LIB_DIR + '/' + name], spec['sha256'])
            for entry in kit['files'].values():
                self.assertEqual(files[entry['to']], entry['sha256'])
            for spec in (kit, doc['components']['dxvk']):
                for item in spec['files_in_repo']:
                    self.assertEqual(files[item['to']], item['sha256'])

    def test_template(self):
        doc = json.loads((PACKAGE / f'UPSTREAM-{V}.json').read_text())
        if not b.paired_pe(doc) and not LOCK['fork']['eboot_sha256']:
            self.skipTest('only the pre-1323 template is present')
        path = b.OUT / 'template-build' / b.rm.template_zip_name(V)
        self.assertEqual(b.rm.sha256_file(path), doc['build']['template']['zip_sha256'])
        dx = doc['components']['dxvk']
        with zipfile.ZipFile(path) as archive:
            for item in b.paired_pe(doc).values():
                self.assertEqual(rr.sha256_bytes(archive.read(b.template_base(V) + item['template'])), item['sha256'])
            for name, sha in dx['dlls'].items():
                arch, dll = name.split('/')
                self.assertEqual(rr.sha256_bytes(archive.read(b.template_base(V) + dx['template'][arch] + '/' + dll)), sha)


@unittest.skipUnless((RELEASE / 'release.json').is_file(), 'no local .47 release yet')
class Published(unittest.TestCase):
    def test_app_pins(self):
        info = json.loads((RELEASE / 'release.json').read_text())
        self.assertEqual(info['version'], V)
        self.assertEqual(rr.sha256_file(RELEASE / 'pw.bin'), info['pw_bin_sha256'])
        for name in ('zip', 'manifest', 'template_zip'):
            self.assertEqual(b.rm.sha256_file(RELEASE / info[name]), info[name + '_sha256'])
        if LOCK['fork']['runtime_version'] == V:
            if info['template_source_sha256'] == '22afcc3ba355d5408dd9f8021f209c761fe162cc80ab92cfa4fca32498154cf3':
                self.skipTest('the previous local .47 app handoff predates Wine 1323')
            self.assertEqual(info['template_source_sha256'], LOCK['build']['template']['zip_sha256'])
            private = json.loads((PACKAGE.with_name(V + '-in-title') / 'package.json').read_text())
            self.assertEqual(info['source_package_sha256'], private['zip_sha256'])
            self.assertEqual(b.PIN_HEADER.read_text(), b.pin_header(info))
            self.assertIn(f'#define PS5PCGL_PRIVATE_RUNTIME_VERSION "{V}"', (ROOT / 'src/runtime_prospero.h').read_text())
