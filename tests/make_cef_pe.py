"""Synthetic libcef.dll for host tests (PEERS C39 P0, src/cef_proxy.c): a PE32/PE32+ DLL with an export directory (named
functions, NONAME ordinals, optional forwarders) and a VS_VERSIONINFO resource. No toolchain needed (tests/make_test_pe.py)."""
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import make_test_pe as M  # noqa: E402

CEF_NAMES = ('cef_version_info', 'cef_initialize', 'cef_execute_process', 'cef_shutdown', 'cef_string_userfree_utf16_free',
             'cef_string_utf16_set', 'cef_command_line_create', 'cef_browser_host_create_browser', 'cef_run_message_loop',
             'cef_api_hash')
DATA = 0x40000040
TEXT = 0x60000020


def version_info(version):
    ms, ls = version[0] << 16 | version[1], version[2] << 16 | version[3]
    key = 'VS_VERSION_INFO\0'.encode('utf-16-le')
    head = struct.pack('<HHH', 0, 52, 0) + key
    head += b'\0' * (-len(head) % 4)
    fixed = struct.pack('<13I', 0xFEEF04BD, 0x10000, ms, ls, ms, ls, 0x3F, 0, 0x40004, 2, 0, 0, 0)
    blob = head + fixed
    return struct.pack('<H', len(blob)) + blob[2:]


def libcef(arch=32, names=CEF_NAMES, extra=0, noname=(700,), version=(120, 1, 10, 0), forwarders=(), base=1, dll=True):
    """bytes of a fake libcef.dll: names (+ extra cef_dummy_NNN) exported to small functions in .text, each NONAME ordinal
    to one too; forwarders = (name, "other.func") pairs; version None = no resource."""
    pe = M.PE(arch=arch, dll=dll)
    names = list(names) + [f'cef_dummy_{i:03d}' for i in range(extra)] + [n for n, _ in forwarders]
    text = pe.add('.text', 0x1000, TEXT)
    text.data[:] = b'\xc3' * 0x1000
    funcs = max([len(names)] + [o - base + 1 for o in noname])
    edata = pe.add('.edata', 0x2000 + 64 * len(names) + 4 * funcs, DATA)
    rsrc = pe.add('.rsrc', 0x200, DATA) if version else None
    eat = [0] * funcs
    order = sorted(range(len(names)), key=lambda i: names[i].encode())
    d = bytearray()
    d += b'\0' * 40
    eat_at = len(d); d += b'\0' * (4 * funcs)
    names_at = len(d); d += b'\0' * (4 * len(names))
    ords_at = len(d); d += b'\0' * (2 * len(names))
    module_at = len(d); d += b'libcef.dll\0'
    name_rvas = {}
    for i, n in enumerate(names):
        name_rvas[i] = edata.rva + len(d); d += n.encode() + b'\0'
    fwd_rvas = {}
    for n, target in forwarders:
        fwd_rvas[n] = edata.rva + len(d); d += target.encode() + b'\0'
    for i, n in enumerate(names):
        eat[i] = fwd_rvas.get(n, text.rva + 16 * (i % 256))
    for o in noname:
        eat[o - base] = text.rva + 8
    struct.pack_into('<IIHHIIIIIII', d, 0, 0, 0, 0, 0, edata.rva + module_at, base, funcs, len(names), edata.rva + eat_at,
                     edata.rva + names_at, edata.rva + ords_at)
    for i, v in enumerate(eat):
        struct.pack_into('<I', d, eat_at + 4 * i, v)
    for k, i in enumerate(order):
        struct.pack_into('<I', d, names_at + 4 * k, name_rvas[i])
        struct.pack_into('<H', d, ords_at + 2 * k, i)
    assert len(d) <= len(edata.data)
    edata.data[:len(d)] = d
    pe.dirs[0] = (edata.rva, len(d))
    if version:
        info = version_info(version)
        r = bytearray()
        r += struct.pack('<IIHHHH', 0, 0, 0, 0, 0, 1) + struct.pack('<II', 16, 0x80000000 | 24)    # root: RT_VERSION
        r += struct.pack('<IIHHHH', 0, 0, 0, 0, 0, 1) + struct.pack('<II', 1, 0x80000000 | 48)     # id 1
        r += struct.pack('<IIHHHH', 0, 0, 0, 0, 0, 1) + struct.pack('<II', 0x409, 72)              # language
        r += struct.pack('<IIII', rsrc.rva + 88, len(info), 0, 0)                                  # data entry
        r += info
        rsrc.data[:len(r)] = r
        pe.dirs[2] = (rsrc.rva, len(r))
    return pe.build()
