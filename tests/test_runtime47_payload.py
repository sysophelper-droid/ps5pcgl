# SPDX-License-Identifier: GPL-3.0-or-later
"""Child log boundaries and archive audit, offline."""
import contextlib
import copy
import io
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch
import zipfile

from scripts import runtime47 as rc
from tests.test_runtime47 import LOCK, OFFLINE, ROOT, fork_patches, replay

b = rc.build


class ChildLog(unittest.TestCase):
    def test_child_splits_and_tail(self):
        with tempfile.TemporaryDirectory() as work:
            folder = Path(work).resolve()
            replay(folder, ROOT / '.local/fork', LOCK['revision'], [], fork_patches(185))
            subprocess.run(['clang', '-std=gnu11', '-O2', '-g', '-Wall', '-Wextra', '-Werror', '-pthread',
                            '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-I.', '-Isrc', '-Inative',
                            ROOT / 'tests/runtime47_child_log.c', 'native/pw_children_io.c', '-o', 'child'],
                           cwd=folder, env=OFFLINE, check=True)
            subprocess.run([folder / 'child'], cwd=folder, check=True, timeout=10)


@unittest.skipUnless(LOCK['fork']['runtime_version'] == rc.NEW, 'historical audit')
class Payload(unittest.TestCase):
    def test_maps(self):
        index = ROOT / '.local/runtime47-rc/0184-files.json'
        if not index.is_file():
            self.skipTest('no local 0184 index')
        base = json.loads(index.read_text())
        for key, expected, count in [('wine', rc.RUNTIME_FILES, 1633), ('template', rc.TEMPLATE_FILES, 1934)]:
            self.assertEqual(len(base[key]), count)
            self.assertEqual(rc.digest(dict(sorted(base[key].items()))), expected)
        for name, spec in rc.WINTRUST.items():
            self.assertEqual(base['wine'][name], spec['previous_sha256'])
            self.assertEqual(base['template'][spec['template']], spec['previous_template_sha256'])
        for name, sha in LOCK['wine_ps5']['modules_sha256'].items():
            self.assertEqual(sha, base['wine'][name])

    def test_inherited_and_replaced(self):
        doc = copy.deepcopy(LOCK)
        folder = Path(self.enterContext(tempfile.TemporaryDirectory()))
        path = folder / 'fixture.zip'
        prefix = 'test/'
        for template in (True, False):
            old, updated = {}, {}
            for name, spec in b.paired_pe(doc).items():
                key = spec['template'] if template else name
                old[key] = spec['previous_template_sha256' if template else 'previous_sha256']
                updated[key] = name.encode()
                spec['sha256'] = rc.rr.sha256_bytes(updated[key])
            inherited = ['crypt32.dll', 'winhttp.dll', 'schannel.dll']
            for name in inherited:
                old[name] = rc.rr.sha256_bytes(name.encode())
                updated[name] = name.encode()

            def audit(payload):
                with zipfile.ZipFile(path, 'w') as archive:
                    for rel, data in payload.items():
                        archive.writestr(prefix + rel, data)
                with contextlib.redirect_stdout(io.StringIO()):
                    rc.audit_archive(doc, path, prefix, template)

            with patch.object(rc, 'TEMPLATE_FILES' if template else 'RUNTIME_FILES',
                              rc.digest(dict(sorted(old.items())))):
                audit(updated)
                for bad in [*updated, 'unexpected.dll']:
                    with self.subTest(template=template, bad=bad), self.assertRaises(ValueError):
                        audit({**updated, bad: b'changed'})
                for missing in updated:
                    with self.assertRaises(ValueError):
                        audit({k: v for k, v in updated.items() if k != missing})

    def test_unshipped_and_unknown(self):
        # Even a recomputed checksum receipt cannot authorize a different
        # crypt32 build or a third DLL on the partial build path.
        folder = Path(self.enterContext(tempfile.TemporaryDirectory()))
        doc = {'wine_ps5': {'ship': []}}
        extra = folder / 'wintrust'
        sums, partial = {}, {}
        originals = {}
        for rel in ('prx/crypt32.prx', 'pe/i386-windows/win32u.dll'):
            path = folder / rel
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(rel.encode())
            sums[rel] = originals[rel] = rc.output(path)
        for name in rc.WINTRUST:
            path = b.built_module(extra, name)
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(name.encode())
            partial['pe/' + name] = rc.output(path)
        with patch.object(rc, 'UNSHIPPED', originals):
            self.assertEqual(rc.output_problems(doc, folder, sums, partial, False), [])
            for rel in originals:
                (folder / rel).write_bytes(b'drift')
                sums[rel] = rc.output(folder / rel)
            unexpected = extra / 'pe/i386-windows/winhttp.dll'
            unexpected.write_bytes(b'drift')
            failure = '\n'.join(rc.output_problems(doc, folder, sums, partial, False))
            for name in [*originals, 'winhttp.dll']:
                self.assertIn(name, failure)

    def test_prefix_pinning(self):
        doc = copy.deepcopy(LOCK)
        folder = Path(self.enterContext(tempfile.TemporaryDirectory()))
        path = folder / 'prefix.zip'
        prefix = b.template_base(rc.NEW)
        paired = b.paired_pe(doc)
        payload = {item['template']: name.encode() for name, item in paired.items()}
        for name, item in paired.items():
            item.update(sha256='', size=0)

        def bind():
            manifest = {'kind': 'wine-prefix-template', 'version': rc.NEW,
                        'files': [{'path': rel, 'size': len(data), 'sha256': rc.rr.sha256_bytes(data)}
                                  for rel, data in payload.items()]}
            with zipfile.ZipFile(path, 'w') as archive:
                archive.writestr(prefix + 'template.json', json.dumps(manifest))
                for rel, data in payload.items():
                    archive.writestr(prefix + rel, data)
            return rc.rr.template_pins(path, rc.NEW, doc=doc)

        with self.assertRaises(rc.rr.ReleaseError):
            bind()
        for name, item in paired.items():
            item.update(sha256=rc.rr.sha256_bytes(name.encode()), size=len(name))
        self.assertEqual(bind(), (rc.output(path), 2))
        for rel in list(payload):
            data = payload[rel]
            payload[rel] += b'changed'
            with self.assertRaises(rc.rr.ReleaseError):
                bind()
            payload[rel] = data
