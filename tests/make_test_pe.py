#!/usr/bin/env python3
"""Synthetic PE32/PE32+ generator for the pe_image, steamstub and game_profile tests.

Everything here is written from the public PE/COFF layout and from the SteamStub
format facts in docs/research/STEAM_CLOUD_STEAMSTUB_GBE.md section 3 (no Steamless
code). The 3.x wrapping follows the model described in docs/STEAMSTUB.md: the 3.x
header sits immediately before the stub start and is a dword XOR chain; the code
section is AES-256-CBC encrypted, its first ciphertext block ("stolen" bytes) lives
in the header and the IV is stored ECB-encrypted.

wrap_v21/wrap_v20 follow the test fixture of Playden (leolobato/playden-ps5, GPL-3.0,
commit 41a52fcab0c5436c3777b189ad5d381a639b1b1c, tests/steam_stub_fixture.h,
Build21/BuildOld), rewritten in Python for our PE builder (docs/STEAMSTUB.md 2.2).
wrap_v2 is a 2.x start that names no usable header (detection only).

Usage as a tool: python3 tests/make_test_pe.py --arch 64 --stub 3.1 out.exe
"""
import argparse
import json
import os
import random
import struct
import subprocess

FILE_ALIGN = 0x200
SECTION_ALIGN = 0x1000
SCN_CODE, SCN_IDATA, SCN_EXEC, SCN_READ, SCN_WRITE = 0x20, 0x40, 0x20000000, 0x40000000, 0x80000000
TEXT_CHARS = SCN_CODE | SCN_EXEC | SCN_READ
RDATA_CHARS = SCN_IDATA | SCN_READ
DATA_CHARS = SCN_IDATA | SCN_READ | SCN_WRITE
BIND_CHARS = SCN_CODE | SCN_EXEC | SCN_READ | SCN_WRITE
V2_PROLOGUE = bytes([0x53, 0x51, 0x52, 0x56, 0x57, 0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x00, 0x10, 0x00, 0x00])


def align(value, to):
    return (value + to - 1) // to * to


def pe_checksum(data, checksum_offset):
    """Reference PE checksum (16-bit folded sum + length), independent of the C code."""
    buf = bytearray(data)
    buf[checksum_offset:checksum_offset + 4] = b"\0\0\0\0"
    if len(buf) % 2:
        buf.append(0)
    total = 0
    for (word,) in struct.iter_unpack("<H", bytes(buf)):
        total += word
        total = (total & 0xFFFF) + (total >> 16)
    total = (total & 0xFFFF) + (total >> 16)
    return (total + len(data)) & 0xFFFFFFFF


def openssl(args, data):
    return subprocess.run(["/usr/bin/openssl", *args], input=data, capture_output=True, check=True).stdout


def aes_cbc_encrypt(key, iv, data):
    return openssl(["enc", "-aes-256-cbc", "-nopad", "-K", key.hex(), "-iv", iv.hex()], data)


def aes_ecb_encrypt(key, block):
    return openssl(["enc", "-aes-256-ecb", "-nopad", "-K", key.hex()], block)


def xor_chain_encode(plain):
    """Inverse of out[i] = raw[i] ^ raw[i-1] (out[0] = raw[0])."""
    words = struct.unpack("<%dI" % (len(plain) // 4), plain)
    raw, previous = [], 0
    for word in words:
        value = word ^ previous
        raw.append(value)
        previous = value
    return struct.pack("<%dI" % len(raw), *raw)


def synthetic_code(size, seed):
    """Low-entropy x86-like instruction stream (entropy well below AES output)."""
    rng = random.Random(seed)
    pieces = [b"\x55", b"\x48\x89\xe5", b"\x48\x83\xec\x20", b"\x8b\x45\xfc", b"\x89\x45\xf8", b"\xe8\x10\x00\x00\x00",
              b"\x48\x8b\x05\x00\x10\x00\x00", b"\x31\xc0", b"\xc3", b"\x90", b"\x0f\x1f\x44\x00\x00", b"\x74\x05",
              b"\x48\x85\xc0", b"\x83\xf8\x01", b"\x5d", b"\xcc"]
    out = bytearray()
    while len(out) < size:
        out += rng.choice(pieces)
    return bytes(out[:size])


class Section:
    def __init__(self, name, size, chars, vsize=None):
        self.name, self.size, self.chars = name, size, chars
        self.vsize = vsize if vsize is not None else size
        self.rva = 0
        self.data = bytearray(size)

    @property
    def raw_size(self):
        return align(self.size, FILE_ALIGN) if self.size else 0


class PE:
    def __init__(self, arch=64, image_base=None, subsystem=2, dll=False, machine=None, lfanew=0x80):
        self.arch = arch
        self.machine = machine if machine is not None else (0x8664 if arch == 64 else 0x14C)
        self.magic = 0x20B if arch == 64 else 0x10B
        self.image_base = image_base if image_base is not None else (0x140000000 if arch == 64 else 0x400000)
        self.subsystem, self.dll, self.lfanew = subsystem, dll, lfanew
        self.sections = []
        self.entry = 0
        self.dirs = {}
        self.ptr = 8 if arch == 64 else 4

    def add(self, name, size, chars, vsize=None):
        section = Section(name, size, chars, vsize)
        if self.sections:
            last = self.sections[-1]
            section.rva = align(last.rva + max(last.vsize, last.size, 1), SECTION_ALIGN)
        else:
            section.rva = SECTION_ALIGN
        self.sections.append(section)
        return section

    def section(self, name):
        return next(s for s in self.sections if s.name == name)

    def va(self, rva):
        return self.image_base + rva

    @property
    def optional_size(self):
        return 240 if self.magic == 0x20B else 224

    def build(self):
        count = len(self.sections)
        header_size = align(self.lfanew + 24 + self.optional_size + 40 * count, FILE_ALIGN)
        raw = header_size
        for s in self.sections:
            s.raw_offset = raw if s.size else 0
            raw += s.raw_size
        last = self.sections[-1]
        size_of_image = align(last.rva + max(last.vsize, last.size, 1), SECTION_ALIGN)
        out = bytearray(raw)
        out[0:2] = b"MZ"
        struct.pack_into("<I", out, 0x3C, self.lfanew)
        out[0x40:0x40 + 39] = b"This program cannot be run in DOS mode.\r"[:39]
        at = self.lfanew
        out[at:at + 4] = b"PE\0\0"
        characteristics = 0x0002 | (0x2000 if self.dll else 0) | (0x0100 if self.arch == 32 else 0x0020)
        struct.pack_into("<HHIIIHH", out, at + 4, self.machine, count, 0x5F000000, 0, 0, self.optional_size, characteristics)
        opt = at + 24
        code = sum(s.raw_size for s in self.sections if s.chars & SCN_CODE)
        struct.pack_into("<HBBIIIII", out, opt, self.magic, 14, 0, code, 0, 0, self.entry,
                         self.sections[0].rva)
        if self.magic == 0x10B:
            struct.pack_into("<II", out, opt + 24, 0, self.image_base)
        else:
            struct.pack_into("<Q", out, opt + 24, self.image_base)
        struct.pack_into("<IIHHHHHHIIIIHH", out, opt + 32, SECTION_ALIGN, FILE_ALIGN, 6, 0, 0, 0, 6, 0, 0,
                         size_of_image, header_size, 0, self.subsystem, 0x8160)
        if self.magic == 0x10B:
            struct.pack_into("<IIIIII", out, opt + 72, 0x100000, 0x1000, 0x100000, 0x1000, 0, 16)
            dirs = opt + 96
        else:
            struct.pack_into("<QQQQII", out, opt + 72, 0x100000, 0x1000, 0x100000, 0x1000, 0, 16)
            dirs = opt + 112
        for index, (rva, size) in self.dirs.items():
            struct.pack_into("<II", out, dirs + 8 * index, rva, size)
        table = opt + self.optional_size
        for i, s in enumerate(self.sections):
            name = s.name.encode()[:8].ljust(8, b"\0")
            struct.pack_into("<8sIIIIIIHHI", out, table + 40 * i, name, s.vsize, s.rva, s.raw_size, s.raw_offset,
                             0, 0, 0, 0, s.chars)
            if s.size:
                out[s.raw_offset:s.raw_offset + len(s.data)] = s.data
        self.checksum_offset = opt + 64
        struct.pack_into("<I", out, self.checksum_offset, pe_checksum(bytes(out), self.checksum_offset))
        self.optional_offset = opt
        return bytes(out)


def build_imports(pe, section, offset, dlls, delay=()):
    """Regular (+ optional delay-load) import tables inside section starting at offset.
    "dll.dll:Function" imports Function by name (default "Func")."""
    data, base = section.data, section.rva
    ptr = pe.ptr
    regular_size = 20 * (len(dlls) + 1)
    delay_at = offset + regular_size
    delay_size = 32 * (len(delay) + 1) if delay else 0
    cursor = delay_at + delay_size
    pieces = []
    for name in list(dlls) + list(delay):
        name, _, function = name.partition(":")
        function = (function or "Func").encode() + b"\0"
        hint = cursor
        struct.pack_into("<H", data, hint, 0)
        data[hint + 2:hint + 2 + len(function)] = function
        cursor = align(hint + 2 + len(function), 8)
        thunks = cursor
        struct.pack_into("<Q" if ptr == 8 else "<I", data, thunks, base + hint)
        cursor += 2 * ptr
        iat = cursor
        struct.pack_into("<Q" if ptr == 8 else "<I", data, iat, base + hint)
        cursor += 2 * ptr
        name_at = cursor
        encoded = name.encode() + b"\0"
        data[name_at:name_at + len(encoded)] = encoded
        cursor = align(name_at + len(encoded), 4)
        pieces.append((thunks, iat, name_at))
    for i, (thunks, iat, name_at) in enumerate(pieces[:len(dlls)]):
        struct.pack_into("<IIIII", data, offset + 20 * i, base + thunks, 0, 0, base + name_at, base + iat)
    for i, (thunks, iat, name_at) in enumerate(pieces[len(dlls):]):
        struct.pack_into("<IIIIIIII", data, delay_at + 32 * i, 1, base + name_at, 0, base + iat, base + thunks, 0, 0, 0)
    if dlls:
        pe.dirs[1] = (base + offset, regular_size)
    if delay:
        pe.dirs[13] = (base + delay_at, delay_size)
    return cursor


def make_game(arch=64, imports=("kernel32.dll", "d3d11.dll", "steam_api64.dll"), delay=(), code_size=0x3000,
              tls=False, clr=False, subsystem=2, dll=False, seed=1, machine=None, data_size=0x400):
    """A plausible unprotected game executable: .text, .rdata (imports/TLS/CLR), .data."""
    pe = PE(arch=arch, subsystem=subsystem, dll=dll, machine=machine)
    text = pe.add(".text", code_size, TEXT_CHARS)
    text.data[:] = synthetic_code(code_size, seed)
    rdata = pe.add(".rdata", 0x1000, RDATA_CHARS)
    pe.add(".data", data_size, DATA_CHARS)
    cursor = build_imports(pe, rdata, 0, imports, delay)
    if tls:
        cursor = align(cursor, 16)
        callbacks = cursor + (40 if arch == 64 else 24)
        if arch == 64:
            struct.pack_into("<QQQQII", rdata.data, cursor, 0, 0, pe.va(rdata.rva + 0xF00), pe.va(rdata.rva + callbacks), 0, 0)
            struct.pack_into("<QQ", rdata.data, callbacks, pe.va(text.rva + 0x40), 0)
        else:
            struct.pack_into("<IIIIII", rdata.data, cursor, 0, 0, pe.va(rdata.rva + 0xF00), pe.va(rdata.rva + callbacks), 0, 0)
            struct.pack_into("<II", rdata.data, callbacks, pe.va(text.rva + 0x40), 0)
        pe.dirs[9] = (rdata.rva + cursor, 40 if arch == 64 else 24)
        pe.tls_callbacks_offset = callbacks
        cursor = callbacks + 2 * pe.ptr
    if clr:
        cursor = align(cursor, 8)
        struct.pack_into("<I", rdata.data, cursor, 72)
        pe.dirs[14] = (rdata.rva + cursor, 72)
        cursor += 72
    pe.entry = text.rva + 0x10
    return pe


def version_block(key, value=b"", text=False, children=(), value_length=None):
    """One VS_VERSIONINFO block (wLength, wValueLength, wType, szKey, padding, Value, padding, Children), 4-aligned."""
    body = bytearray(6) + (key + "\0").encode("utf-16-le")
    body += bytes(-len(body) % 4) + value
    for child in children:
        body += bytes(-len(body) % 4) + child
    if value_length is None:
        value_length = len(value) // 2 if text else len(value)
    struct.pack_into("<HHH", body, 0, len(body), value_length, 1 if text else 0)
    return bytes(body)


def version_info(strings, table="040904b0", fixed=True):
    """VS_VERSION_INFO with one StringFileInfo table of strings ({"ProductName": "..."}) and a VarFileInfo."""
    items = [version_block(k, (v + "\0").encode("utf-16-le"), text=True) for k, v in strings.items()]
    sfi = version_block("StringFileInfo", text=True, children=[version_block(table, text=True, children=items)])
    var = version_block("VarFileInfo", text=True, children=[version_block("Translation", struct.pack("<HH", 0x409, 1200))])
    value = struct.pack("<13I", 0xFEEF04BD, 0x10000, 1, 0, 1, 0, 0x3F, 0, 4, 1, 0, 0, 0) if fixed else b""
    return version_block("VS_VERSION_INFO", value, children=[var, sfi])


def add_version_resource(pe, strings=None, blob=None, type_id=16):
    """A .rsrc section: directory type (RT_VERSION 16) -> name 1 -> language 0x409 -> data entry -> VS_VERSION_INFO."""
    blob = version_info(strings or {}) if blob is None else blob
    size = align(0x60 + len(blob), 0x200)
    section = pe.add(".rsrc", size, RDATA_CHARS)
    data = section.data
    struct.pack_into("<IIHHHHII", data, 0x00, 0, 0, 0, 0, 0, 1, type_id, 0x80000018)
    struct.pack_into("<IIHHHHII", data, 0x18, 0, 0, 0, 0, 0, 1, 1, 0x80000030)
    struct.pack_into("<IIHHHHII", data, 0x30, 0, 0, 0, 0, 0, 1, 0x409, 0x48)
    struct.pack_into("<IIII", data, 0x48, section.rva + 0x60, len(blob), 0, 0)
    data[0x60:0x60 + len(blob)] = blob
    pe.dirs[2] = (section.rva, 0x60 + len(blob))
    return section


def wrap_v3(pe, variant="3.1", header_size=None, appid=480, flags=0, via_tls=False, oep_as_va=False, key=None, iv=None,
            seed=7, corrupt_key=False, whole_section=False):
    """3.x wrapper model; returns metadata. Encrypts .text unless flags & 4.
    whole_section=False: the header code size counts the bytes after the stolen block (size + 16 = section,
    confirmed on PS5 with a real 3.1 game). True: Playden's convention (fixture Build, 41a52fca) - the plain
    section plus one extra block is encrypted, the header size equals SizeOfRawData and the section holds
    cipher[16:16 + size] (Beyond: Two Souls)."""
    rng = random.Random(seed)
    header_size = header_size or (0xF0 if variant == "3.1" else 0xD0)
    key = key or bytes(rng.randrange(256) for _ in range(32))
    iv = iv or bytes(rng.randrange(256) for _ in range(16))
    text = pe.section(".text")
    oep = pe.entry
    header = bytearray(header_size)
    encrypted = not (flags & 4)
    code_size = 0
    stolen = bytes(16)
    if encrypted:
        plain = bytes(text.data) + bytes(text.raw_size - len(text.data))
        if whole_section:
            cipher = aes_cbc_encrypt(key, iv, plain + bytes([0x5A]) * 16)   # the wrapper encrypts one block more
            stolen = cipher[:16]
            text.size = text.raw_size
            text.data = bytearray(cipher[16:16 + len(plain)])
            code_size = len(plain)
        else:
            cipher = aes_cbc_encrypt(key, iv, plain)
            stolen = cipher[:16]
            text.size = text.raw_size
            text.data = bytearray(cipher[16:] + bytes(16))
            code_size = len(plain) - 16
    stored_iv = aes_ecb_encrypt(key, iv)
    use_key = bytes(32) if corrupt_key else key
    oep_value = pe.va(oep) if oep_as_va else oep
    struct.pack_into("<I", header, 0, rng.randrange(1, 1 << 32))
    if variant == "3.1":
        struct.pack_into("<IQQ", header, 4, 0xC0DEC0DF, pe.image_base, 0)
        struct.pack_into("<Q", header, 0x20, oep_value)
        struct.pack_into("<II", header, 0x38, appid, flags)
        struct.pack_into("<QQ", header, 0x48, text.rva, code_size)
        header[0x58:0x78] = use_key
        header[0x78:0x88] = stored_iv
        header[0x88:0x98] = stolen
    else:
        struct.pack_into("<I", header, 4, 0xC0DEC0DE)
        struct.pack_into("<I", header, 28, oep_value & 0xFFFFFFFF)
        struct.pack_into("<II", header, 48, appid, flags)
        struct.pack_into("<II", header, 64, text.rva, code_size)
        header[72:104] = use_key
        header[104:120] = stored_iv
        header[120:136] = stolen
    bind = pe.add(".bind", 0x10 + header_size + 0x200, BIND_CHARS)
    bind.data[0x10:0x10 + header_size] = xor_chain_encode(bytes(header))
    stub = 0x10 + header_size
    bind.data[stub:stub + 8] = b"\x48\x83\xec\x28\xe8\x00\x00\x00"
    stub_rva = bind.rva + stub
    if via_tls:
        rdata = pe.section(".rdata")
        struct.pack_into("<Q" if pe.ptr == 8 else "<I", rdata.data, pe.tls_callbacks_offset, pe.va(stub_rva))
    else:
        pe.entry = stub_rva
    return {"variant": variant, "appid": appid, "flags": flags, "oep": oep, "stub_rva": stub_rva,
            "header_size": header_size, "encrypted": encrypted, "code_size": code_size}


def wrap_v2(pe, variant="2.0", appid=480, dwords=214):
    """2.x start that names no usable header (2.0: header without an OEP; 2.1: no header site): detected,
    unwrapping refused (REASON_LAYOUT)."""
    bind = pe.add(".bind", 0x1000, BIND_CHARS)
    header = bytearray(dwords * 4)
    struct.pack_into("<I", header, 0, 0x1234567)
    struct.pack_into("<I", header, 56, appid)
    bind.data[0:len(header)] = xor_chain_encode(bytes(header))
    at = align(len(header), 16)
    struct.pack_into("<I", bind.data, at, 0xC0DEC0DE)
    entry = at + 4
    code = bytearray(V2_PROLOGUE)
    if variant == "2.0":
        code += b"\xBE" + struct.pack("<I", pe.va(bind.rva) & 0xFFFFFFFF) + b"\xB9" + struct.pack("<I", dwords)
    else:
        code += b"\xC7\x05" + struct.pack("<II", pe.va(bind.rva + 0x800) & 0xFFFFFFFF, 0x11223344)
    bind.data[entry:entry + len(code)] = code
    oep = pe.entry
    pe.entry = bind.rva + entry
    return {"variant": variant, "appid": appid, "oep": oep, "stub_rva": pe.entry}


def xor_chain_key(plain, key):
    """2.x encoding: stored[i] = plain[i] ^ stored[i-1], stored[-1] = key. Returns (bytes, next key)."""
    out = bytearray(plain)
    for at in range(0, len(out) // 4 * 4, 4):
        key = struct.unpack_from("<I", out, at)[0] ^ key
        struct.pack_into("<I", out, at, key)
    return bytes(out), key


def xtea_chain_encrypt(data, keys):
    """SteamDRMP.dll encryption: XTEA (32 rounds) of plain ^ previous cipher block (0x55555555 first)."""
    out, c1, c2, mask = bytearray(data), 0x55555555, 0x55555555, 0xFFFFFFFF
    for at in range(0, len(out) // 8 * 8, 8):
        v0, v1 = struct.unpack_from("<II", out, at)
        v0, v1, total = v0 ^ c1, v1 ^ c2, 0
        for _ in range(32):
            v0 = (v0 + ((((v1 << 4) ^ (v1 >> 5)) + v1) ^ (total + keys[total & 3]))) & mask
            total = (total + 0x9E3779B9) & mask
            v1 = (v1 + ((((v0 << 4) ^ (v0 >> 5)) + v0) ^ (total + keys[(total >> 11) & 3]))) & mask
        struct.pack_into("<II", out, at, v0, v1)
        c1, c2 = v0, v1
    return bytes(out)


V2_START = 0xC00     # start function inside .bind (0xC0DEC0DE marker just before it)


def _v2_bind(pe, extra=0):
    bind = pe.add(".bind", 0x1000 + extra, BIND_CHARS)
    struct.pack_into("<I", bind.data, V2_START - 4, 0xC0DEC0DE)
    return bind


def wrap_v21(pe, appid=208670, flags=0x20, d0_header=False, tail="plain", key=None, iv=None, seed=21, corrupt_key=False,
             entry=None, code_va=None, code_size=None, drmp_size=0x500, pattern=True, declared_drmp_size=None):
    """2.1 (x86): start function -> XOR-chained header -> XOR-chained payload -> XTEA-encrypted SteamDRMP.dll whose
    field loads give the payload offsets of flags, OEP, code VA/size, AES key and IV (+ first cipher block).
    tail: "plain" (lea/add right after the loads), "pushes" (registers pushed in between), "a3" (third form)."""
    rng = random.Random(seed)
    key = key or bytes(rng.randrange(256) for _ in range(32))
    iv = iv or bytes(rng.randrange(256) for _ in range(16))
    text = pe.section(".text")
    oep = pe.entry
    encrypted = not (flags & 4)
    size = text.raw_size if code_size is None else code_size
    first = bytes(16)
    if encrypted:
        plain = bytes(text.data) + bytes(text.raw_size - len(text.data))
        cipher = aes_cbc_encrypt(key, iv, plain + bytes([0x6B]) * 16)   # one block more than the section
        first = cipher[:16]
        text.size = text.raw_size
        text.data = bytearray(cipher[16:16 + text.raw_size])
    header_at, payload_at, drmp_at = 0, 0x380, 0x500
    if drmp_at + drmp_size > V2_START - 4:
        drmp_at = 0x1000          # large DLL after the start function
    bind = _v2_bind(pe, extra=drmp_size if drmp_at == 0x1000 else 0)
    header_size = 0xD0 * 4 if d0_header else 0x30 * 4
    shift = 4 if d0_header else 0
    payload_size = 0x100
    header = bytearray(header_size)
    struct.pack_into("<I", header, 36 - shift, pe.va(bind.rva + payload_at))
    struct.pack_into("<II", header, 40 - shift, payload_size, appid)
    struct.pack_into("<III", header, 60 - shift, 0x50, 0x54, 0x60)
    payload = bytearray(payload_size)
    struct.pack_into("<IIII", payload, 0, flags, pe.va(oep) if entry is None else entry,
                     pe.va(text.rva) if code_va is None else code_va, size)
    payload[0x10:0x30] = bytes(32) if corrupt_key else key
    payload[0x30:0x40] = aes_ecb_encrypt(key, iv)
    payload[0x40:0x50] = first
    struct.pack_into("<II", payload, 0x50, pe.va(bind.rva + drmp_at), drmp_size if declared_drmp_size is None else declared_drmp_size)
    for at in range(0x60, payload_size, 4):
        struct.pack_into("<I", payload, at, (0x01020304 * (at // 4)) & 0xFFFFFFFF)
    drmp = bytearray(drmp_size)
    drmp[0:2] = b"MZ"
    block = 0x40
    if pattern:
        # mov edx,[eax+disp32] (8B 90) / mov [abs32],edx (89 15) or mov [abs32],eax (A3).
        if tail == "a3":
            layout = [(0x8B, 0x90, 0x00), (0x89, 0x15, None), (0x8B, 0x90, 0xF0), (0xA3, None, None), (0x8B, 0x90, 0x04),
                      (0xA3, None, None), (0x8B, 0x90, 0x08), (0xA3, None, None), (0x8B, 0x90, 0x0C), (0xA3, None, None)]
            at = block
            for op, modrm, disp in layout:
                drmp[at] = op
                if modrm is None:
                    at += 5
                    continue
                drmp[at + 1] = modrm
                if disp is not None:
                    struct.pack_into("<I", drmp, at + 2, disp)
                at += 6
            drmp[block + 56:block + 58] = b"\x8B\xD1"                                   # mov edx,ecx
            drmp[block + 59:block + 61] = b"\x8D\x90"
            struct.pack_into("<I", drmp, block + 61, 0x10)                              # lea edx,[eax+key]
            drmp[block + 65:block + 67] = b"\x89\x15"                                   # mov [abs],edx
            drmp[block + 71] = 0x05
            struct.pack_into("<I", drmp, block + 72, 0x30)                              # add eax,iv
        else:
            for i, disp in enumerate((0x00, 0xF0, 0x04, 0x08, 0x0C)):
                drmp[block + 12 * i:block + 12 * i + 2] = b"\x8B\x90"
                struct.pack_into("<I", drmp, block + 12 * i + 2, disp)
                drmp[block + 12 * i + 6:block + 12 * i + 8] = b"\x89\x15"
            if tail == "plain":
                drmp[block + 60:block + 62] = b"\x8D\x90"
                struct.pack_into("<I", drmp, block + 62, 0x10)
                drmp[block + 66] = 0x05
                struct.pack_into("<I", drmp, block + 67, 0x30)
            else:   # push ebx; mov [abs],edx; lea edx,[eax+key]; push esi; mov esi,[abs]; add eax,iv
                drmp[block + 54] = 0x53
                drmp[block + 55:block + 57] = b"\x89\x15"
                drmp[block + 61:block + 63] = b"\x8D\x90"
                struct.pack_into("<I", drmp, block + 63, 0x10)
                drmp[block + 67] = 0x56
                drmp[block + 68:block + 70] = b"\x8B\x35"
                struct.pack_into("<I", drmp, block + 70, 0x1005C018)
                drmp[block + 74] = 0x05
                struct.pack_into("<I", drmp, block + 75, 0x30)
    keys = struct.unpack_from("<4I", payload, 0x60)
    drmp = xtea_chain_encrypt(bytes(drmp), keys)
    site_key = 0x2468ACE1
    stored_header, chain = xor_chain_key(bytes(header), site_key)
    stored_payload, _ = xor_chain_key(bytes(payload), chain)
    bind.data[header_at:header_at + header_size] = stored_header
    bind.data[payload_at:payload_at + payload_size] = stored_payload
    bind.data[drmp_at:drmp_at + drmp_size] = drmp
    start = bytearray(V2_PROLOGUE)
    start += b"\xC7\x45\x80" + struct.pack("<I", pe.va(bind.rva + header_at))       # mov [ebp-0x80],header
    start += b"\x8B\x75\x80"                                                       # mov esi,[ebp-0x80]
    start += b"\xB9" + struct.pack("<I", header_size // 4)                           # mov ecx,dwords
    start += b"\x8D\xBD\x78\xFC\xFF\xFF\xF3\xA5"                                    # lea edi,[ebp-0x388]; rep movsd
    start += b"\xC7\x85\x3C\xFC\xFF\xFF" + struct.pack("<I", site_key)                # mov [ebp-0x3c4],key
    start += b"\x8B\x85\x3C\xFC\xFF\xFF"
    bind.data[V2_START:V2_START + len(start)] = start
    pe.entry = bind.rva + V2_START
    return {"variant": "2.1", "appid": appid, "flags": flags, "oep": oep, "stub_rva": pe.entry, "encrypted": encrypted,
            "header_size": header_size, "header_rva": bind.rva + header_at, "code_size": size}


def wrap_v20(pe, appid=2000, flags=0x04, header_size=884, code_key=0x0BADF00D, entry=None, code_size=None, bind_entry=False):
    """2.0 (x86): mov esi,<header VA>; mov ecx,<dwords>; XOR-chained header with the OEP and (flag 0x4) the key of a
    dword XOR chain over the code section (from BaseOfCode)."""
    text = pe.section(".text")
    oep = pe.entry
    size = text.raw_size if code_size is None else code_size
    if flags & 4:
        plain = bytes(text.data) + bytes(text.raw_size - len(text.data))
        stored, _ = xor_chain_key(plain[:size // 4 * 4], code_key)
        text.size = text.raw_size
        text.data = bytearray(stored + plain[len(stored):])
    bind = _v2_bind(pe)
    shift = 0 if header_size == 856 else 4
    header = bytearray(header_size)
    struct.pack_into("<I", header, 0, 0x5EED1234)
    struct.pack_into("<I", header, 20 + shift, flags)
    target = pe.va(bind.rva + V2_START) if bind_entry else pe.va(oep) if entry is None else entry
    struct.pack_into("<IIIII", header, 40 + shift, target, pe.va(text.rva), size, code_key, appid)
    bind.data[0:header_size] = xor_chain_encode(bytes(header))
    start = bytearray(V2_PROLOGUE) + b"\xBE" + struct.pack("<I", pe.va(bind.rva)) + b"\xB9" + struct.pack("<I", header_size // 4)
    start += b"\xF3\xA5"
    bind.data[V2_START:V2_START + len(start)] = start
    pe.entry = bind.rva + V2_START
    return {"variant": "2.0", "appid": appid, "flags": flags, "oep": oep, "stub_rva": pe.entry, "encrypted": bool(flags & 4),
            "header_size": header_size, "code_size": size}


def wrap_v1(pe, dwords=0x6B, oep_override=None):
    bind = pe.add(".bind", 0x1000, BIND_CHARS)
    for i in range(dwords * 4):
        bind.data[i] = (0x41 ^ (i * i)) & 0xFF
    at = align(dwords * 4, 16)
    oep = pe.entry
    target = oep_override if oep_override is not None else pe.va(oep)
    code = (b"\x60\x81\xEC\x00\x10\x00\x00\xBE" + struct.pack("<I", pe.va(bind.rva)) + b"\xB9" + struct.pack("<I", dwords)
            + b"\x90" * 32 + b"\x61\xB8" + struct.pack("<I", target) + b"\xFF\xE0")
    bind.data[at:at + len(code)] = code
    pe.entry = bind.rva + at
    return {"variant": "1.0", "oep": oep, "stub_rva": pe.entry}


def wrap_unknown(pe):
    bind = pe.add(".bind", 0x400, BIND_CHARS)
    bind.data[0x100:0x110] = bytes(range(16))
    oep = pe.entry
    pe.entry = bind.rva + 0x100
    return {"variant": "?", "oep": oep}


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("output")
    parser.add_argument("--arch", type=int, choices=[32, 64], default=64)
    parser.add_argument("--stub", choices=["none", "1.0", "2.0", "2.1", "3.0", "3.1"], default="none")
    parser.add_argument("--appid", type=int, default=480)
    parser.add_argument("--flags", type=lambda v: int(v, 0), default=0)
    args = parser.parse_args()
    pe = make_game(arch=args.arch, tls=True)
    meta = {"variant": "none"}
    if args.stub in ("3.0", "3.1"):
        meta = wrap_v3(pe, args.stub, appid=args.appid, flags=args.flags)
    elif args.stub == "2.1":
        meta = wrap_v21(pe, appid=args.appid, flags=args.flags or 0x20)
    elif args.stub == "2.0":
        meta = wrap_v20(pe, appid=args.appid, flags=args.flags or 0x04)
    elif args.stub == "1.0":
        meta = wrap_v1(pe)
    data = pe.build()
    with open(args.output, "wb") as handle:
        handle.write(data)
    print(json.dumps(meta))


if __name__ == "__main__":
    main()
