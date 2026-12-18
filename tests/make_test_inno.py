"""Build synthetic Inno Setup files using the on-disk records, without a Windows stub."""
import hashlib
import lzma
import struct
import zlib

LOADER_MAGIC = bytes.fromhex("72446c507453cde6d77b0b2a")
CHUNK_MAGIC = b"zlb\x1a"
SLICE_MAGIC = b"idska32\x1a"


def words(*values):
    return struct.pack("<" + "I" * len(values), *values)


def string(text, wide):
    raw = text.encode("utf-16le" if wide else "cp1252")
    return words(len(raw)) + raw


def lzma1(raw):
    return bytes([93]) + words(65536) + lzma.compress(
        raw, format=lzma.FORMAT_RAW, filters=[{"id": lzma.FILTER_LZMA1, "dict_size": 65536}])


def lzma2(raw):
    return bytes([8]) + lzma.compress(
        raw, format=lzma.FORMAT_RAW, filters=[{"id": lzma.FILTER_LZMA2, "dict_size": 65536}])


def framed(raw, compressed=False, bad_crc=False, wide_size=False):
    packed = lzma1(raw) if compressed else raw
    payload = b"".join(words(zlib.crc32(packed[at:at + 4096]) ^ (1 if bad_crc else 0)) +
                       packed[at:at + 4096] for at in range(0, len(packed), 4096))
    head = struct.pack("<Q" if wide_size else "<I", len(payload)) + bytes([compressed])
    return words(zlib.crc32(head)) + head + payload


def loader(data_offset, header_offset, pe_resource, revision2=False):
    if revision2:
        offsets = LOADER_MAGIC + struct.pack("<IQQIIQQI", 2, 0, 0, 0, 0, header_offset, data_offset, 0)
    else:
        offsets = LOADER_MAGIC + words(1, 0, 0, 0, 0, header_offset, data_offset)
    offsets += words(zlib.crc32(offsets))
    out = bytearray(header_offset)
    out[:2] = b"MZ"
    if not pe_resource:
        out[0x30:0x3c] = b"Inno" + words(0x50, 0xffffffff ^ 0x50)
        out[0x50:0x50 + len(offsets)] = offsets
        return out
    # PE32 resource directory: RT_RCDATA / 11111 / locale 0 / leaf.
    out[0x3c:0x40] = words(0x80)
    struct.pack_into("<4sHHIIIHH", out, 0x80, b"PE\0\0", 0x14c, 1, 0, 0, 0, 224, 0)
    opt = 0x98
    struct.pack_into("<H", out, opt, 0x10b)
    struct.pack_into("<7I", out, opt + 92, 16, 0, 0, 0, 0, 0x1000, 0x100)
    struct.pack_into("<8sIIII", out, opt + 224, b".rsrc", 0x100, 0x1000, 0x100, 0x200)
    for at, ident, child in ((0, 10, 0x80000018), (24, 11111, 0x80000030), (48, 0, 72)):
        struct.pack_into("<HHII", out, 0x200 + at + 12, 0, 1, ident, child)
    struct.pack_into("<4I", out, 0x248, 0x1060, len(offsets), 0, 0)
    out[0x260:0x260 + len(offsets)] = offsets
    return out


def make_installer(path, files, *, version=(5, 5, 7), wide=True, codec=3, split=False, bad_crc=False,
                   bad_hash=False, huge=False, encrypted=False, chunk_encrypted=False, compressed_header=True,
                   pe_resource=True, language=True, ratio_limit=False, language_names=("en",), separate=False):
    """files is a list of (Inno destination, original bytes[, options]) entries in a single solid chunk. options:
    languages / check / after / before (Inno strings), external (LocationEntry -1, no data), reuse (existing location).
    separate=True gives each stored entry its own uncompressed block for GOG Galaxy."""
    if separate:
        assert not codec and not split
    files = [(f[0], f[1], f[2] if len(f) > 2 else {}) for f in files]
    stored = [f for f in files if not f[2].get("external") and "reuse" not in f[2]]
    major, minor, patch = version
    modern = version >= (6, 5, 0)
    large_slice = version >= (6, 5, 2)
    latest = version >= (6, 7, 0)
    digest = hashlib.sha256 if version >= (6, 4, 0) else hashlib.sha1 if version >= (5, 3, 9) else hashlib.md5
    header = string("Synthetic Game É", wide) + bytes(8 * 4) + string("2.7", wide)
    # Middle string fields include directory defaults, uninstall info, compiler and compatibility strings.
    remaining = 18 + (version >= (5, 3, 8)) + (version >= (5, 3, 10)) + (version >= (5, 5, 0))
    remaining += (version >= (5, 5, 6)) + 2 * (version >= (5, 6, 1)) + 2 * (version >= (6, 3, 0))
    remaining += (5, 2, 1) <= version < (5, 3, 10)
    remaining += (version >= (6, 4, 2)) + modern + 5 * latest
    header += bytes(remaining * 4 + (0 if wide else 32))
    header += words(len(language_names) if language else 0, 0, 0, 1, 1, 1, 1) + (words(1) if modern else b"")
    header += words(len(files), len(stored), 0, 0, 0, 0, 0, 0, 0)
    if version < (6, 4, 0):
        wizard = 8 + (4 if version < (5, 5, 7) else 1) + (9 if major == 6 else 0)
        password = digest().digest_size + 8
    else:
        wizard = 37 if latest else 27 if version >= (6, 6, 1) else 26 if minor == 6 else 18 if large_slice else 10
        password = 0 if modern else 48
    header += bytes(20 + wizard + password + 8)
    header += words(1) + bytes(5 + (major == 6)) + bytes([codec])
    header += bytes((2 if version < (6, 3, 0) else 0) + (8 if (5, 2, 1) <= version < (5, 3, 10) else 0))
    header += bytes((2 if version >= (5, 3, 3) else 0) + (8 if version >= (5, 5, 0) else 4 if version >= (5, 3, 6) else 0))
    if latest:
        flag_width, encryption_bit = 8, 0
    elif version >= (6, 4, 0):
        flag_width, encryption_bit = 6, 31
    elif version >= (6, 3, 0):
        flag_width, encryption_bit = 7, 36
    elif major == 6:
        flag_width, encryption_bit = 6, 36
    elif version >= (5, 5, 0):
        flag_width, encryption_bit = 6, 37
    else:
        flag_width, encryption_bit = 6, 41 if version < (5, 3, 3) else 39
    header += ((1 << encryption_bit) if encrypted and not modern else 0).to_bytes(flag_width, "little")
    for name in (language_names if language else ()):
        header += string(name, wide) + string("English", True)
        if version >= (6, 6, 0):
            header += bytes(6 * 4) + struct.pack("<H", 0x409) + bytes(17)
        else:
            header += bytes(8 * 4) + words(0x409) + (words(1252) if not wide or version < (5, 3, 0) else b"")
            header += bytes(16 + (version >= (5, 2, 3)))
    for strings_count, fixed_size in ((4, 30), (5, 42), (6, 26), (7, 27)):
        header += string("option", wide) + bytes((strings_count - 1) * 4 + fixed_size)
    if modern:
        header += string("unused", wide) + bytes(8)

    payload = b"".join(body for _, body, _ in stored)
    packed = {0: lambda x: x, 1: zlib.compress, 2: lambda x: x, 3: lzma1, 4: lzma2}[codec](payload)
    chunk = CHUNK_MAGIC + packed
    if separate:
        chunk = b"".join(CHUNK_MAGIC + body for _, body, _ in stored)
    record = bytearray()
    position = 0
    location = 0
    for name, body, options in files:
        extra = [b"\0\0\0\0"] * (14 if modern else 8 if version >= (5, 2, 5) else 7)
        lang = 4 if version >= (5, 2, 5) else 3
        if options.get("languages"):
            extra[lang] = string(options["languages"], wide)
        for idx, field in enumerate(("check", "after", "before"), lang + 1):
            if options.get(field):
                extra[idx] = string(options[field], wide)
        header += words(0) + string(name, wide) + b"".join(extra)
        external = options.get("external")
        header += bytes(33 if modern else 0) + bytes(20) + words(0xffffffff if external else options.get("reuse", location))
        header += bytes(23 if latest else 19)
        if external or "reuse" in options:
            continue
        i = location
        location += 1
        entry_size = (1 << 60) if huge else len(body)
        stored_size = 1 if ratio_limit else len(packed)
        start = (16 if large_slice else 12) if split else 0
        if separate:
            start, stored_size = position + 4 * i, len(body)
        record += struct.pack("<IIQQQQ" if large_slice else "<IIIQQQ", 0, int(split),
                              start, 0 if separate else position, entry_size, stored_size)
        checksum = bytearray(digest(body).digest())
        if bad_hash and not i:
            checksum[0] ^= 1
        record += checksum + bytes(16)
        if modern:
            record += bytes([16 * bool(codec) + 8 * chunk_encrypted])
        else:
            record += bytes([128 * bool(codec) + 64 * chunk_encrypted, 0])
            if version >= (6, 3, 0):
                record += b"\0"
        position += len(body)
    # Empty wizard image and plugin strings are outside the file table.
    header += bytes(12)
    magic = f"Inno Setup Setup Data ({major}.{minor}.{patch})" + (" (u)" if wide and major == 5 else "")
    preamble = (bytes([int(encrypted)]) + bytes(48)) if modern else b""
    if preamble:
        preamble = words(zlib.crc32(preamble)) + preamble
    setup = (magic.encode().ljust(64, b"\0") + preamble + framed(header, compressed_header, bad_crc, latest) +
             framed(record, compressed_header and not split, wide_size=latest))
    header_offset = 0x300
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(loader(0 if split else header_offset + len(setup), header_offset, pe_resource, modern) +
                     setup + (b"" if split else chunk))
    if split:
        # Split inside the compressed payload and keep distinct slice headers.
        point = max(5, len(chunk) // 2)
        for i, part in enumerate((chunk[:point], chunk[point:]), 1):
            tag = b"idskb32\x1a" if modern else SLICE_MAGIC
            size = struct.pack("<Q" if large_slice else "<I", (16 if large_slice else 12) + len(part))
            path.with_name(f"{path.stem}-{i}.bin").write_bytes(tag + size + part)
    return path
