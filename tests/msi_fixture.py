"""Small Windows Installer, MS Cabinet and WiX Burn fixtures for tests/test_msi_package.py (docs/MSI_PACKAGE.md), written
from the formats' documentation: OLE compound files (v3/v4, mini stream, DIFAT, fragmented chains), MSI databases (string
pool with 2/3-byte references and long strings, _Columns/_Tables, column-major tables, packed stream names), stored and
MSZIP cabinets, and Burn bundles (".wixburn" section, UX container with the manifest, attached containers). No downloaded
binaries."""
import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import make_test_pe as mk  # noqa: E402

END, FREE, FATSECT, DIFSECT = 0xFFFFFFFE, 0xFFFFFFFF, 0xFFFFFFFD, 0xFFFFFFFC
ALPHA = '0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz._'


def stream_name(name, table=False):
    """MSI's packed stream name as UTF-16 units: "!" (0x4840) for a table, two alphabet characters per unit."""
    units = [0x4840] if table else []
    i = 0
    while i < len(name):
        a = ALPHA.find(name[i])
        if a < 0:
            units.append(ord(name[i])); i += 1; continue
        b = ALPHA.find(name[i + 1]) if i + 1 < len(name) else -1
        if b >= 0:
            units.append(0x3800 + a + (b << 6)); i += 2
        else:
            units.append(0x4800 + a); i += 1
    return units


def cfb(streams, ss=512, fragment=False, cutoff=4096):
    """An OLE compound file with streams [(units or str, bytes)]: those under `cutoff` in the mini stream, the others in
    regular sectors (fragment: each large stream's chain runs backwards, so it is not contiguous)."""
    per = ss // 4
    names = [s if isinstance(s, list) else [ord(c) for c in s] for s, _ in streams]
    bodies = [b for _, b in streams]
    mini, minifat, starts = bytearray(), [], {}
    for i, b in enumerate(bodies):
        if len(b) >= cutoff:
            continue
        n = (len(b) + 63) // 64
        if not n:
            starts[i] = END; continue
        first = len(minifat)
        minifat += [first + k + 1 if k + 1 < n else END for k in range(n)]
        mini += b.ljust(n * 64, b'\0')
        starts[i] = first
    ceil = lambda a, b: (a + b - 1) // b
    dir_sectors = ceil((1 + len(bodies)) * 128, ss)
    mfat_sectors = ceil(len(minifat) * 4, ss)
    mini_sectors = ceil(len(mini), ss)
    big = [i for i, b in enumerate(bodies) if len(b) >= cutoff]
    payload = dir_sectors + mfat_sectors + mini_sectors + sum(ceil(len(bodies[i]), ss) for i in big)
    nfat = 1
    while True:
        ndifat = 0 if nfat <= 109 else ceil(nfat - 109, per - 1)
        if nfat * per >= nfat + ndifat + payload:
            break
        nfat += 1
    fat = [FREE] * (nfat * per)
    image = {}
    cursor = [0]

    def take(n):
        ids = list(range(cursor[0], cursor[0] + n)); cursor[0] += n; return ids

    fat_ids = take(nfat)
    for s in fat_ids:
        fat[s] = FATSECT
    difat_ids = take(ndifat)
    for s in difat_ids:
        fat[s] = DIFSECT

    def chain(ids, data):
        for k, s in enumerate(ids):
            fat[s] = ids[k + 1] if k + 1 < len(ids) else END
            image[s] = data[k * ss:(k + 1) * ss].ljust(ss, b'\0')
        return ids[0] if ids else END

    def entry(units, kind, start, size, child=FREE, right=FREE):
        raw = b''.join(struct.pack('<H', u) for u in units) + b'\0\0'
        assert len(raw) <= 64
        return (raw.ljust(64, b'\0') + struct.pack('<HBBIII', len(raw), kind, 1, FREE, right, child) + b'\0' * 36
                + struct.pack('<IIi', start, size & 0xFFFFFFFF, (size >> 32) if ss == 4096 else 0))

    dir_ids = take(dir_sectors)
    mfat_ids = take(mfat_sectors)
    mini_ids = take(mini_sectors)
    mfat_start = chain(mfat_ids, b''.join(struct.pack('<I', x) for x in minifat)) if minifat else END
    mini_start = chain(mini_ids, bytes(mini)) if mini else END
    for i in big:
        ids = take(ceil(len(bodies[i]), ss))
        if fragment and len(ids) > 1:
            ids = ids[::-1]
        starts[i] = chain(ids, bodies[i])
    dirs = entry([ord(c) for c in 'Root Entry'], 5, mini_start, len(mini), child=1 if bodies else FREE)
    for i, b in enumerate(bodies):
        dirs += entry(names[i], 2, starts[i], len(b), right=i + 2 if i + 1 < len(bodies) else FREE)
    dir_start = chain(dir_ids, dirs.ljust(dir_sectors * ss, b'\0'))
    # FAT sectors, then the DIFAT chain for FAT sectors past the header's 109
    for k, s in enumerate(fat_ids):
        image[s] = b''.join(struct.pack('<I', x) for x in fat[k * per:(k + 1) * per])
    rest = fat_ids[109:]
    for k, s in enumerate(difat_ids):
        part = rest[k * (per - 1):(k + 1) * (per - 1)]
        nxt = difat_ids[k + 1] if k + 1 < len(difat_ids) else END
        image[s] = b''.join(struct.pack('<I', x) for x in part + [FREE] * (per - 1 - len(part))) + struct.pack('<I', nxt)
    head = (b'\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1' + b'\0' * 16 + struct.pack('<HHHHH', 0x3E, 4 if ss == 4096 else 3, 0xFFFE,
            12 if ss == 4096 else 9, 6) + b'\0' * 6 + struct.pack('<IIIIIIIII', dir_sectors if ss == 4096 else 0, nfat, dir_start, 0,
            cutoff, mfat_start, mfat_sectors, difat_ids[0] if difat_ids else END, ndifat))
    head += b''.join(struct.pack('<I', fat_ids[i] if i < nfat else FREE) for i in range(109))
    assert len(head) == 512
    head = head.ljust(ss, b'\0')
    return head + b''.join(image.get(s, b'\0' * ss) for s in range(cursor[0]))


# Column types (Wine msipriv.h): string 0x0800 | valid 0x0100 | length, nullable 0x1000, key 0x2000, localizable 0x0200.
def S(n=72, key=False, null=False, loc=False):
    return 0x0900 | n | (0x2000 if key else 0) | (0x1000 if null else 0) | (0x0200 if loc else 0)


I2, I2N, I4, I4N = 0x0102, 0x1102, 0x0104, 0x1104

SCHEMA = {
    'Property': [('Property', S(72, key=True)), ('Value', S(0, loc=True))],
    'Directory': [('Directory', S(72, key=True)), ('Directory_Parent', S(72, null=True)), ('DefaultDir', S(255, loc=True))],
    'Feature': [('Feature', S(38, key=True)), ('Feature_Parent', S(38, null=True)), ('Title', S(64, null=True, loc=True)),
                ('Description', S(255, null=True, loc=True)), ('Display', I2N), ('Level', I2), ('Directory_', S(72, null=True)),
                ('Attributes', I2)],
    'Condition': [('Feature_', S(38, key=True)), ('Level', I2 | 0x2000), ('Condition', S(255, null=True))],
    'FeatureComponents': [('Feature_', S(38, key=True)), ('Component_', S(72, key=True))],
    'Component': [('Component', S(72, key=True)), ('ComponentId', S(38, null=True)), ('Directory_', S(72)), ('Attributes', I2),
                  ('Condition', S(255, null=True)), ('KeyPath', S(72, null=True))],
    'File': [('File', S(72, key=True)), ('Component_', S(72)), ('FileName', S(255, loc=True)), ('FileSize', I4), ('Version', S(72, null=True)),
             ('Language', S(20, null=True)), ('Attributes', I2N), ('Sequence', I4)],
    'Media': [('DiskId', I2 | 0x2000), ('LastSequence', I4), ('DiskPrompt', S(64, null=True, loc=True)), ('Cabinet', S(255, null=True)),
              ('VolumeLabel', S(32, null=True)), ('Source', S(72, null=True))],
    'Registry': [('Registry', S(72, key=True)), ('Root', I2), ('Key', S(255, loc=True)), ('Name', S(255, null=True, loc=True)),
                 ('Value', S(0, null=True, loc=True)), ('Component_', S(72))],
    'Environment': [('Environment', S(72, key=True)), ('Name', S(255, loc=True)), ('Value', S(255, null=True, loc=True)), ('Component_', S(72))],
    'CustomAction': [('Action', S(72, key=True)), ('Type', I2), ('Source', S(72, null=True)), ('Target', S(255, null=True))],
    'SelfReg': [('File_', S(72, key=True)), ('Cost', I2N)],
    'MsiAssembly': [('Component_', S(72, key=True)), ('Feature_', S(38)), ('File_Manifest', S(72, null=True)),
                    ('File_Application', S(72, null=True)), ('Attributes', I2N)],
}


class Msi:
    """An installer database: tables {name: rows}, string pool built on the way."""

    def __init__(self, long_refs=False):
        self.strings, self.ids, self.tables, self.long_refs = [None], {}, {}, long_refs

    def sid(self, text):
        if text is None:
            return 0
        if text not in self.ids:
            self.ids[text] = len(self.strings); self.strings.append(text)
        return self.ids[text]

    def table(self, name, rows, columns=None):
        self.tables[name] = (columns or SCHEMA[name], rows)
        return self

    def build(self, extra=(), ss=512, fragment=False, drop=(), garbage_rows=None):
        refs = 3 if self.long_refs else 2
        for name, (cols, rows) in self.tables.items():
            self.sid(name)
            for c, _ in cols:
                self.sid(c)
            for row in rows:
                for (c, t), v in zip(cols, row):
                    if t & 0x0800:
                        self.sid(v)
        if self.long_refs:
            while len(self.strings) < 0x10005:
                self.sid(f'pad{len(self.strings)}')

        def ref(i):
            return struct.pack('<I', i)[:refs]

        pool = struct.pack('<I', 1252 | (0x80000000 if self.long_refs else 0))
        data = b''
        for s in self.strings[1:]:
            b = s.encode('cp1252')
            if len(b) > 0xFFFF:
                pool += struct.pack('<HH', 0, 1) + struct.pack('<HH', len(b) & 0xFFFF, len(b) >> 16)
            else:
                pool += struct.pack('<HH', len(b), 1)
            data += b
        cols_rows = []
        for name, (cols, _) in self.tables.items():
            for n, (c, t) in enumerate(cols, 1):
                cols_rows.append((self.sid(name), n, self.sid(c), t))
        columns = (b''.join(ref(r[0]) for r in cols_rows) + b''.join(struct.pack('<H', (r[1] + 0x8000) & 0xFFFF) for r in cols_rows)
                   + b''.join(ref(r[2]) for r in cols_rows) + b''.join(struct.pack('<H', (r[3] ^ 0x8000) & 0xFFFF) for r in cols_rows))
        tables = b''.join(ref(self.sid(n)) for n in self.tables)
        streams = [(stream_name('_StringPool', True), pool), (stream_name('_StringData', True), data),
                   (stream_name('_Columns', True), columns), (stream_name('_Tables', True), tables)]
        for name, (cols, rows) in self.tables.items():
            if not rows or name in drop:
                continue
            body = b''
            for k, (c, t) in enumerate(cols):
                for row in rows:
                    v = row[k]
                    if t & 0x0800:
                        body += ref(self.sid(v))
                    elif (t & 0xFF) <= 2:
                        body += struct.pack('<H', 0 if v is None else (v + 0x8000) & 0xFFFF)
                    else:
                        body += struct.pack('<I', 0 if v is None else (v + 0x80000000) & 0xFFFFFFFF)
            if garbage_rows and name in garbage_rows:
                body = garbage_rows[name](body)
            streams.append((stream_name(name, True), body))
        for name, body in extra:
            streams.append((stream_name(name) if isinstance(name, str) else name, body))
        return cfb(streams, ss=ss, fragment=fragment)


def stored_cab(files, compress=0):
    """An MS Cabinet with one folder holding `files` {name: bytes}: typeCompress 0 (stored) or 1 (MSZIP, one deflate stream per
    32 KiB block, ending in a final block, with the previous block as its dictionary)."""
    data = b''.join(files.values())
    blocks = [data[i:i + 32768] for i in range(0, len(data), 32768)] or [b'']
    files_at = 36 + 8
    cffiles = b''; offset = 0
    for name, body in files.items():
        cffiles += struct.pack('<IIHHHH', len(body), offset, 0, 0x5a21, 0, 0x20) + name.encode() + b'\0'; offset += len(body)
    data_at = files_at + len(cffiles)
    out = []
    prev = None
    for b in blocks:
        if compress:
            c = zlib.compressobj(9, zlib.DEFLATED, -15, zdict=prev) if prev else zlib.compressobj(9, zlib.DEFLATED, -15)
            packed = b'CK' + c.compress(b) + c.flush()   # each block a whole deflate stream (BFINAL)
            prev = b
        else:
            packed = b
        out.append(struct.pack('<IHH', 0, len(packed), len(b)) + packed)
    cfdata = b''.join(out)
    total = data_at + len(cfdata)
    head = struct.pack('<4sIIIIIBBHHHHH', b'MSCF', 0, total, 0, files_at, 0, 3, 1, 1, len(files), 0, 0x1234, 0)
    return head + struct.pack('<IHH', data_at, len(blocks), compress) + cffiles + cfdata


BURN_MAGIC = 0x00F14300


def burn_bundle(manifest, attached, signed=False, section=True, arch=32, ux_extra=None):
    """A WiX Burn bundle: a PE with a ".wixburn" section, the UX container (file "0" = manifest) right after the image, then
    the attached containers [{name: bytes}] (after a fake original signature when signed). section=False: no section
    (found by scanning the cabinets)."""
    ux = stored_cab({'0': manifest, **(ux_extra or {'u0': b'<ux/>' * 40})})
    conts = [stored_cab(c) for c in attached]
    pe = mk.make_game(arch=arch)
    sec = pe.add('.wixburn', 0x200, mk.DATA_CHARS) if section else None
    length = len(pe.build())
    sig = b'\x30\x82' + b'\x5a' * 254 if signed else b''
    sig_at = length + len(ux) if signed else 0
    if sec is not None:
        body = struct.pack('<II16sIIIIII', BURN_MAGIC, 2, b'\x11' * 16, length, 0, sig_at, len(sig), 1, 1 + len(conts))
        body += b''.join(struct.pack('<I', len(x)) for x in [ux] + conts)
        sec.data[:len(body)] = body
    image = pe.build()
    assert len(image) == length
    return image + ux + sig + b''.join(conts)


def manifest(packages, payloads, containers=('WixAttachedContainer',)):
    """BurnManifest XML: packages [(kind, id, condition, [payload ids])], payloads [(id, file, size, packaging, source, container)]."""
    x = ['<?xml version="1.0" encoding="utf-8"?>\n<BurnManifest xmlns="http://schemas.microsoft.com/wix/2008/Burn">',
         '<!-- fixture -->']
    for i, c in enumerate(containers, 1):
        x.append(f'<Container Id="{c}" FileSize="1" Hash="00" FilePath="setup.exe" AttachedIndex="{i}" Attached="yes" Primary="yes" />')
    x.append('<UX><Payload Id="ux" FilePath="ux.dll" FileSize="200" Packaging="embedded" SourcePath="u0" /></UX>')
    for pid, file, size, packaging, source, container in payloads:
        x.append(f'<Payload Id="{pid}" FilePath="{file}" FileSize="{size}" Hash="00" Packaging="{packaging}" SourcePath="{source}"'
                 + (f' Container="{container}"' if container else '') + ' />')
    x.append('<Chain>')
    for kind, pid, cond, refs in packages:
        attr = f' InstallCondition="{cond}"' if cond is not None else ''
        x.append(f'<{kind} Id="{pid}" Cache="yes" Vital="yes"{attr}>' + ''.join(f'<PayloadRef Id="{r}" />' for r in refs) + f'</{kind}>')
    x.append('</Chain></BurnManifest>')
    return '\n'.join(x).encode()
