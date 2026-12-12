"""Steam depot manifest parser (task 41): SteamKit vectors, synthetic manifests, corruption.

Synthetic manifests are built here from the public format description
(docs/research/STEAM_DEPOT_PROTOCOL.md §4); the outer ZIP comes from Python's
zipfile, an implementation independent of the C parser.
"""
import base64
import ctypes as C
import hashlib
import io
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
import zipfile
import zlib

ROOT = Path(__file__).resolve().parent.parent
FIX = ROOT / 'tests/fixtures/steam_manifest'
TLS = ['-I', str(ROOT / '.toolchain/mbedtls-3.6.7/include'), '-DMBEDTLS_CONFIG_FILE="tls_config.h"']
TLS_LIB = str(ROOT / '.toolchain/tls/host/libmbedtls.a')
SOURCES = ['src/steam_crypto.c', 'src/steam_wire.c', 'src/steam_inflate.c', 'src/memory_budget.c']
KEY440 = bytes.fromhex('44CE5C5297A415A1A6F69C856037A5A2FDD82CD474FA659EDFB4D59B2ABC55FC')
PAYLOAD, METADATA, SIGNATURE, END, V4 = 0x71F617D0, 0x1F4812BE, 0x1B81B817, 0x32C415AB, 0x16349781
R = dict(ARGS=1, ZIP=2, INFLATE=3, SECTIONS=4, PAYLOAD=5, METADATA=6, LIMIT=7, DECRYPT=8, PATH=9, CHUNKS=10, DUPLICATE=11, CRC=12, ALLOC=13)
PROTOCOL, LIMIT = -6, -7


def var(n):
    out = bytearray()
    while n > 127:
        out.append((n & 127) | 128); n >>= 7
    out.append(n); return bytes(out)


def v(f, n): return var(f * 8) + var(n)
def f32(f, n): return var(f * 8 + 5) + struct.pack('<I', n)
def b(f, data):
    if isinstance(data, str): data = data.encode()
    return var(f * 8 + 2) + var(len(data)) + data


def adler0(data):
    a = bb = 0
    for x in data: a = (a + x) % 65521; bb = (bb + a) % 65521
    return (bb << 16) | a


def chunk(data, offset, comp=None, sha=None, crc=None):
    return b(1, sha if sha is not None else hashlib.sha1(data).digest()) + f32(2, crc if crc is not None else adler0(data)) + v(3, offset) + v(4, len(data)) + v(5, comp or len(data) + 32)


def mapping(name, size, chunks=(), flags=0, link=None, content=None):
    raw = name if isinstance(name, bytes) else name.encode()
    out = b(1, raw) + v(2, size) + v(3, flags) + b(4, hashlib.sha1(raw.lower()).digest()) + b(5, content or hashlib.sha1(raw).digest())
    out += b''.join(b(6, c) for c in chunks)
    if link is not None: out += b(7, link)
    return out


def metadata(payload, depot=7001, gid=123456789012345, encrypted=False, crc=None, original=0, compressed=0, extra=b''):
    value = zlib.crc32(struct.pack('<I', len(payload)) + payload) if crc is None else crc
    return v(1, depot) + v(2, gid) + v(3, 1700000000) + v(4, int(encrypted)) + v(5, original) + v(6, compressed) + v(7, 1) + v(8, value if encrypted else 0) + v(9, 0 if encrypted else value) + extra


def sections(payload, meta, signature=b(1, b'\x55' * 131), order=('P', 'M', 'S'), tail=b''):
    parts = {'P': (PAYLOAD, payload), 'M': (METADATA, meta), 'S': (SIGNATURE, signature)}
    out = b''.join(struct.pack('<II', parts[k][0], len(parts[k][1])) + parts[k][1] for k in order)
    return out + struct.pack('<I', END) + tail


def zipped(data, stored=False, name='z'):
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, 'w', zipfile.ZIP_STORED if stored else zipfile.ZIP_DEFLATED) as z: z.writestr(name, data)
    return buf.getvalue()


def build(lib, files, key=None, **meta):
    """files: list of (name, size, chunks, flags, link). Returns the CDN body (zip)."""
    maps = []
    for f in files:
        name, size, chunks, flags, link = (list(f) + [(), 0, None][len(f) - 2:])[:5]
        if key is not None:
            name = enc(lib, key, name); link = enc(lib, key, link) if link else link
        maps.append(mapping(name, size, chunks, flags, link))
    payload = b''.join(b(1, m) for m in maps)
    return zipped(sections(payload, metadata(payload, encrypted=key is not None, **meta)))


def enc(lib, key, text, newline=True):
    raw = text.encode() if isinstance(text, str) else text
    out = C.create_string_buffer(len(raw) + 64); n = C.c_size_t()
    assert lib.harness_encrypt(key, os.urandom(16), raw, len(raw), out, len(out), C.byref(n)) == 0
    return base64.b64encode(out.raw[:n.value]) + (b'\n' if newline else b'')


def compile_lib(out, extra=()):
    tmp = Path(out).parent
    obj = tmp / (Path(out).stem + '_manifest.o')
    subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fPIC', '-I', str(ROOT / 'src'), *TLS, *extra, '-c', str(ROOT / 'src/steam_manifest.c'), '-o', str(obj)], check=True)
    subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-dynamiclib', '-I', str(ROOT / 'src'), *TLS, str(ROOT / 'tests/steam_manifest_harness.c'), str(obj), *[str(ROOT / p) for p in SOURCES], TLS_LIB, '-o', str(out)], check=True)
    lib = C.CDLL(str(out))
    lib.harness_parse.argtypes = [C.c_char_p, C.c_size_t, C.c_char_p, C.c_char_p, C.c_size_t]
    lib.harness_encrypt.argtypes = [C.c_char_p, C.c_char_p, C.c_char_p, C.c_size_t, C.c_char_p, C.c_size_t, C.POINTER(C.c_size_t)]
    lib.harness_memory_current.restype = C.c_uint64; lib.harness_memory_peak.restype = C.c_uint64
    lib.harness_fail_allocation.argtypes = [C.c_long]; lib.harness_allocations.restype = C.c_long
    return lib


class SteamManifestTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); d = Path(cls.tmp.name)
        cls.lib = compile_lib(d / 'manifest.dylib')
        cls.small = compile_lib(d / 'manifest_small.dylib', ['-DSTEAM_MANIFEST_FILE_LIMIT=4', '-DSTEAM_MANIFEST_CHUNK_LIMIT=6'])
        cls.failing = compile_lib(d / 'manifest_fail.dylib', ['-Dmemory_alloc=harness_alloc', '-Dmemory_calloc=harness_calloc', '-Dmemory_realloc=harness_realloc'])
        cls.raw = (FIX / 'depot_440_1118032470228587934.manifest').read_bytes()
        cls.clear = (FIX / 'depot_440_1118032470228587934_decrypted.manifest').read_bytes()
        cls.v4 = (FIX / 'depot_440_1118032470228587934_v4.manifest').read_bytes()

    @classmethod
    def tearDownClass(cls): cls.tmp.cleanup()

    def tearDown(self):
        for lib in (self.lib, self.small, self.failing): self.assertEqual(lib.harness_memory_current(), 0)

    def parse(self, body, key=None, lib=None):
        lib = lib or self.lib; out = C.create_string_buffer(8 << 20)
        rc = lib.harness_parse(body, len(body), key, out, len(out))
        self.assertGreater(rc, -1000, 'model not released or summary overflow')
        result = json.loads(out.value); self.assertEqual(result['rc'], rc); return result

    def rejects(self, body, reason, key=None, lib=None):
        r = self.parse(body, key, lib); self.assertEqual(r['rc'], LIMIT if reason == R['ALLOC'] else PROTOCOL)
        if reason is not None: self.assertEqual(r['reason'], reason)
        return r

    def check_440(self, r):
        self.assertEqual((r['rc'], r['depot'], r['gid'], r['created'], r['original'], r['compressed']), (0, 440, '1118032470228587934', 1366231164, 825745, 43168))
        names = [f['name'] for f in r['files']]
        self.assertEqual(names, ['bin/dxsupport.cfg', 'bin/dxsupport.csv', 'bin/dxsupport_episodic.cfg', 'bin/dxsupport_sp.cfg', 'bin/vidcfg.bin', 'hl2/media/startupvids.txt', 'tf/media/startupvids.txt'])
        self.assertEqual((r['files'][0]['flags'], r['files'][0]['size']), (0, 398709))
        self.assertEqual(r['files'][2]['sha'], 'bac8e2657470b2eb70d6ddcd6c07004be8738697')
        self.assertTrue(all(len(f['chunks']) == 1 and f['link'] is None and f['found'] for f in r['files']))
        self.assertEqual(r['files'][6]['chunks'][0], ['94020bde145a521edec9a9424e7a90fd042481e9', 963249608, 0, 17, 144])

    def test_steamkit_encrypted_manifest_in_deflate_and_stored_zip(self):
        for stored in (False, True):
            with self.subTest(stored=stored):
                r = self.parse(zipped(self.raw, stored), KEY440); self.check_440(r); self.assertEqual(r['encrypted'], 1)

    def test_steamkit_clear_manifest_needs_no_key(self):
        r = self.parse(zipped(self.clear)); self.check_440(r); self.assertEqual(r['encrypted'], 0)

    def test_steamkit_payload_crc_matches_research_value(self):
        # crc_encrypted 1606273976 = CRC-32(u32le(len) || payload): proven by an altered metadata CRC failing.
        at = self.raw.index(struct.pack('<I', METADATA)); n = struct.unpack_from('<I', self.raw, at + 4)[0]
        meta = self.raw[at + 8:at + 8 + n]; self.assertIn(v(8, 1606273976), meta)
        bad = self.raw.replace(v(8, 1606273976), v(8, 1606273977)); self.assertEqual(len(bad), len(self.raw))
        self.rejects(zipped(bad), R['CRC'], KEY440)

    def test_legacy_v4_manifest_and_missing_or_wrong_key_are_rejected(self):
        self.rejects(zipped(self.v4), R['SECTIONS'], KEY440)
        self.rejects(zipped(self.raw), R['DECRYPT'])
        for _ in range(4):
            r = self.rejects(zipped(self.raw), None, os.urandom(32)); self.assertIn(r['reason'], (R['DECRYPT'], R['PATH']))

    def test_synthetic_encrypted_names_unicode_symlink_holes_and_unsorted_chunks(self):
        key = os.urandom(32); a, bb = os.urandom(1000), os.urandom(70)
        files = [('Bin\\Gra Zażółć.exe', 3000, [chunk(bb, 2000), chunk(a, 0)], 32), ('bin\\gra zażółć.EXE', 0), ('Data', 0, (), 64),
                 ('Data\\link.dll', 0, (), 512, 'Bin\\Gra Zażółć.exe'), ('a\\b.txt\0', 5, [chunk(b'hello', 0)])]
        r = self.parse(build(self.lib, files, key), key)
        self.assertEqual(r['rc'], 0, r)
        self.assertEqual([f['name'] for f in r['files']], ['a/b.txt', 'Bin/Gra Zażółć.exe', 'bin/gra zażółć.EXE', 'Data', 'Data/link.dll'])
        exe = r['files'][1]; self.assertEqual([c[2] for c in exe['chunks']], [0, 2000]); self.assertEqual(exe['flags'], 32)
        self.assertEqual(r['files'][4]['link'], 'Bin/Gra Zażółć.exe'); self.assertEqual(r['files'][3]['flags'], 64)
        self.assertEqual(r['files'][0]['chunks'][0][1:], [adler0(b'hello'), 0, 5, 37])
        self.assertEqual(r['original'], 3005)  # metadata 0 -> computed sum
        self.assertTrue(all(f['found'] for f in r['files']))

    def test_clear_and_encrypted_names_without_trailing_newline(self):
        key = os.urandom(32); name = enc(self.lib, key, 'x\\y.bin', newline=False)
        payload = b(1, mapping(name, 1, [chunk(b'z', 0)])); body = zipped(sections(payload, metadata(payload, encrypted=True)))
        self.assertEqual([f['name'] for f in self.parse(body, key)['files']], ['x/y.bin'])

    def test_unsafe_paths_are_rejected(self):
        for name in ['..\\evil.dll', 'a\\..\\b', 'C:\\x', 'a:stream', '\\abs', '/abs', 'a\\\\b', 'a\\.\\b', 'dir\\', 'a\x01b', 'a\0b', b'\xff\xfe', b'\xc0\xaf', b'\xed\xa0\x80', 'x' * 256, ('d' * 250 + '\\') * 5 + 'f', '.', '']:
            with self.subTest(name=name):
                payload = b(1, mapping(name, 0)); r = self.parse(zipped(sections(payload, metadata(payload))))
                self.assertEqual(r['rc'], PROTOCOL); self.assertIn(r['reason'], (R['PATH'], R['PAYLOAD']))
        key = os.urandom(32)
        r = self.parse(build(self.lib, [('..\\x', 0)], key), key); self.assertEqual((r['rc'], r['reason']), (PROTOCOL, R['PATH']))

    def test_duplicates_overlaps_bounds_and_directory_chunks_are_rejected(self):
        a = os.urandom(100)
        self.rejects(build(self.lib, [('a', 0), ('a', 0)]), R['DUPLICATE'])
        self.rejects(build(self.lib, [('a', 200, [chunk(a, 0), chunk(a, 50)])]), R['CHUNKS'])
        self.rejects(build(self.lib, [('a', 200, [chunk(a, 0), chunk(a, 0)])]), R['CHUNKS'])
        self.rejects(build(self.lib, [('a', 150, [chunk(a, 100)])]), R['CHUNKS'])
        self.rejects(build(self.lib, [('a', 50, [chunk(a, 2**63)])]), R['CHUNKS'])
        self.rejects(build(self.lib, [('d', 0, [chunk(a, 0)], 64)]), R['CHUNKS'])
        self.assertEqual(self.parse(build(self.lib, [('a', 100, [chunk(a, 0)]), ('A', 0)]))['rc'], 0)  # case-only clash is the install plan's job

    def test_malformed_protobuf_fields_are_rejected(self):
        good = chunk(b'abc', 0)
        cases = {
            'short sha': b(1, b'\1' * 19) + f32(2, 1) + v(4, 3) + v(5, 40),
            'zero size': b(1, b'\1' * 20) + f32(2, 1) + v(4, 0) + v(5, 40),
            'no compressed size': b(1, b'\1' * 20) + f32(2, 1) + v(4, 3),
            'crc as varint': b(1, b'\1' * 20) + v(2, 1) + v(4, 3) + v(5, 40),
            'duplicate offset': good + v(3, 0),
            'huge chunk': b(1, b'\1' * 20) + f32(2, 1) + v(4, 64 << 20) + v(5, 40),
            'truncated': good[:-1],
        }
        for label, data in cases.items():
            with self.subTest(label):
                payload = b(1, b(1, 'f') + v(2, 3) + b(6, data)); self.rejects(zipped(sections(payload, metadata(payload))), R['PAYLOAD'])
        for label, data in {'two names': b(1, 'a') + b(1, 'b'), 'name varint': v(1, 5), 'sha_content 19': b(1, 'a') + b(5, b'1' * 19), 'no name': v(2, 0), 'flags 2^33': b(1, 'a') + v(3, 2**33)}.items():
            with self.subTest(label):
                payload = b(1, data); self.rejects(zipped(sections(payload, metadata(payload))), R['PAYLOAD'])
        payload = b(1, mapping('a', 0)) + v(9, 7) + b(10, b'unknown') + struct.pack('<B', 9 * 8 + 1) + b'\0' * 8
        self.assertEqual(self.parse(zipped(sections(payload, metadata(payload))))['rc'], 0)  # unknown payload fields skipped
        payload = b(1, mapping('a', 0)) + bytes([9 * 8 + 3])
        self.rejects(zipped(sections(payload, metadata(payload))), R['PAYLOAD'])

    def test_section_framing_errors(self):
        payload = b(1, mapping('a', 0)); meta = metadata(payload); sig = b(1, b'\1' * 131)
        self.assertEqual(self.parse(zipped(sections(payload, meta, order=('S', 'M', 'P'))))['rc'], 0)
        for label, data, reason in [
            ('missing metadata', sections(payload, meta, order=('P', 'S')), R['SECTIONS']),
            ('duplicate payload', sections(payload, meta, order=('P', 'M', 'P', 'S')), R['SECTIONS']),
            ('unknown magic', struct.pack('<II', 0x12345678, 0) + sections(payload, meta), R['SECTIONS']),
            ('v4 magic', struct.pack('<II', V4, 0) + sections(payload, meta), R['SECTIONS']),
            ('trailing after END', sections(payload, meta, tail=b'\0'), R['SECTIONS']),
            ('no END', sections(payload, meta)[:-4], R['SECTIONS']),
            ('length past end', sections(payload, meta)[:-4] + struct.pack('<II', SIGNATURE, 99), R['SECTIONS']),
            ('metadata depot 0', sections(payload, metadata(payload, depot=0)), R['METADATA']),
            ('metadata gid 0', sections(payload, metadata(payload, gid=0)), R['METADATA']),
            ('metadata duplicate', sections(payload, meta + v(1, 9)), R['METADATA']),
            ('clear crc mismatch', sections(payload, metadata(payload, crc=1)), R['CRC']),
            ('payload length lie', struct.pack('<II', PAYLOAD, len(payload) + 2) + payload + b'\x08\x01' + struct.pack('<II', METADATA, len(meta)) + meta + struct.pack('<II', SIGNATURE, len(sig)) + sig + struct.pack('<I', END), R['CRC']),
        ]:
            with self.subTest(label): self.rejects(zipped(data), reason)

    def test_zip_container_corruption(self):
        payload = b(1, mapping('a', 0)); data = sections(payload, metadata(payload)); good = zipped(data)
        buf = io.BytesIO()
        with zipfile.ZipFile(buf, 'w') as z: z.writestr('a', data); z.writestr('b', data)
        self.rejects(buf.getvalue(), R['ZIP'])
        self.rejects(zipped(data)[:-1], R['ZIP'])
        self.rejects(b'', R['ARGS'])
        stored = bytearray(zipped(data, stored=True)); i = stored.index(data); stored[i + 3] ^= 0x40
        self.rejects(bytes(stored), None)  # section garbage or ZIP CRC: never accepted
        method = bytearray(good); cd = method.rindex(b'PK\1\2'); method[cd + 10] = 12; self.rejects(bytes(method), R['ZIP'])
        flags = bytearray(good); flags[cd + 8] |= 1; self.rejects(bytes(flags), R['ZIP'])
        crc = bytearray(good); crc[cd + 16] ^= 1; self.rejects(bytes(crc), R['ZIP'])
        size = bytearray(good); size[cd + 24] ^= 1; self.rejects(bytes(size), None)
        z64 = bytearray(good); z64[cd + 20:cd + 24] = b'\xff' * 4; self.rejects(bytes(z64), R['ZIP'])
        comment = bytearray(good); comment[-2] = 5; self.rejects(bytes(comment), R['ZIP'])
        for cut in range(1, len(good), 7):
            with self.subTest(cut=cut): self.assertNotEqual(self.parse(good[:cut])['rc'], 0)
        deflate = bytearray(good); start = good.index(b'PK\3\4') + 30 + 1
        for k in range(start, cd, 3):
            mutated = bytearray(deflate); mutated[k] ^= 0xff
            self.assertIn(self.parse(bytes(mutated))['rc'], (0, PROTOCOL))

    def test_limits_from_header_are_enforced(self):
        a = b'x'
        self.assertEqual(self.parse(build(self.small, [(f'f{i}', 1, [chunk(a, 0)]) for i in range(4)]), lib=self.small)['rc'], 0)
        self.rejects(build(self.small, [(f'f{i}', 0) for i in range(5)]), R['LIMIT'], lib=self.small)
        self.rejects(build(self.small, [('f', 7, [chunk(a, i) for i in range(7)])]), R['LIMIT'], lib=self.small)
        big = b'P' * 4097; payload = b(1, mapping(big, 0)); self.rejects(zipped(sections(payload, metadata(payload))), R['PAYLOAD'])

    def test_allocation_failure_at_every_step_reports_limit_and_leaks_nothing(self):
        key = os.urandom(32); body = build(self.failing, [(f'dir\\file{i}.bin', 10, [chunk(os.urandom(10), 0)]) for i in range(300)], key)
        self.failing.harness_fail_allocation(10 ** 9); self.assertEqual(self.parse(body, key, self.failing)['rc'], 0)
        total = self.failing.harness_allocations(); self.assertGreater(total, 5)
        for n in range(total):
            with self.subTest(n=n):
                self.failing.harness_fail_allocation(n); r = self.parse(body, key, self.failing)
                self.assertIn(r['rc'], (0, LIMIT))  # shrinking reallocs may fail harmlessly
                if r['rc']: self.assertEqual(r['reason'], R['ALLOC'])
                self.assertEqual(self.failing.harness_memory_current(), 0)
        self.failing.harness_fail_allocation(-1)

    def test_large_manifest_streams_through_small_window(self):
        key = os.urandom(32); files = []
        for i in range(4000):
            files.append((f'Content\\Paks\\pakchunk{i:05d}-WindowsNoEditor.pak', 3 << 20, [chunk(b'%d' % (i * 3 + k), k << 20) for k in range(3)]))
        body = build(self.lib, files, key); self.lib.harness_memory_current()
        r = self.parse(body, key)
        self.assertEqual((r['rc'], len(r['files']), r['chunk_count']), (0, 4000, 12000))
        self.assertEqual(r['files'][0]['name'], 'Content/Paks/pakchunk00000-WindowsNoEditor.pak')
        clear = zipfile.ZipFile(io.BytesIO(build(self.lib, files[:600]))).read('z'); self.assertGreater(len(clear), 3 * 32768)
        self.assertEqual(self.parse(zipped(clear, stored=True))['rc'], 0)

    def test_asan_fuzz_corpus_never_crashes_or_leaks(self):
        d = Path(self.tmp.name); exe = d / 'fuzz'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined', '-DMANIFEST_FUZZ_MAIN', '-I', str(ROOT / 'src'), *TLS, str(ROOT / 'tests/steam_manifest_harness.c'), str(ROOT / 'src/steam_manifest.c'), *[str(ROOT / p) for p in SOURCES], TLS_LIB, '-o', str(exe)], check=True)
        key = os.urandom(32); seeds = []
        a = os.urandom(300)
        for i, body in enumerate([zipped(self.raw), zipped(self.raw, True), zipped(self.clear, True),
                                  build(self.lib, [('a\\b', 600, [chunk(a, 0), chunk(a, 300)], 32), ('l', 0, (), 512, 'a\\b')], key),
                                  zipped(zipfile.ZipFile(io.BytesIO(build(self.lib, [('x', 300, [chunk(a, 0)])], key)), 'r').read('z'), stored=True)]):
            p = d / f'seed{i}.zip'; p.write_bytes(body); seeds.append(str(p))
        r = subprocess.run([str(exe), key.hex(), *seeds], capture_output=True, text=True, timeout=600, env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0'})
        self.assertEqual(r.returncode, 0, r.stderr[-3000:]); result = json.loads(r.stdout)
        self.assertEqual(result['managed_end'], 0); self.assertEqual(result['runs'], 6000 * len(seeds))
        self.assertNotIn('runtime error', r.stderr)


if __name__ == '__main__':
    unittest.main()
