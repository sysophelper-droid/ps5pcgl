"""Read a clean 25-L byte-mode QR from a P6 raster, including BCH and RS checks.

The caller supplies the known geometry of the test screen. This verifies the
pixels and codewords without using the encoder or requiring Vision hardware.
"""
from itertools import product


def decode_v25_l(ppm, left, top, scale):
    magic, dims, maxval, pixels = ppm.split(b"\n", 3)
    assert (magic, maxval) == (b"P6", b"255")
    width, height = map(int, dims.split())
    size = 117
    full = size + 8
    assert left >= 0 and top >= 0 and left + full * scale <= width and top + full * scale <= height

    def module(x, y):
        pos = ((top + (y + 4) * scale + scale // 2) * width + left + (x + 4) * scale + scale // 2) * 3
        cell = pixels[pos:pos + 3]
        assert cell in (b"\x00" * 3, b"\xff" * 3)
        return cell[0] == 0

    reserved = set()

    def mark(left, top, w, h):
        reserved.update(product(range(left, left + w), range(top, top + h)))

    mark(0, 0, 9, 9)
    mark(size - 8, 0, 8, 9)
    mark(0, size - 8, 9, 8)
    mark(6, 0, 1, size)
    mark(0, 6, size, 1)
    mark(size - 11, 0, 3, 6)
    mark(0, size - 11, 6, 3)
    for x, y in product((6, 32, 58, 84, 110), repeat=2):
        if (x, y) not in ((6, 6), (6, 110), (110, 6)):
            mark(x - 2, y - 2, 5, 5)
    for x, y in product(range(-4, size + 4), repeat=2):
        if x < 0 or y < 0 or x >= size or y >= size:
            assert not module(x, y), "four-module white quiet zone"

    def read_lsb(positions):
        return sum(module(x, y) << bit for bit, (x, y) in enumerate(positions))

    def bch_word(data, polynomial, degree):
        value = data << degree
        rest = value
        while rest.bit_length() > degree:
            rest ^= polynomial << (rest.bit_length() - degree - 1)
        return value | rest

    positions = [(8, y) for y in range(6)] + [(8, 7), (8, 8), (7, 8)] + [(x, 8) for x in range(5, -1, -1)]
    fmt = read_lsb(positions) ^ 0x5412
    assert fmt == bch_word(fmt >> 10, 0x537, 10)
    assert fmt >> 13 == 1, "error correction L"
    assert read_lsb((size - 11 + i % 3, i // 3) for i in range(18)) == bch_word(25, 0x1F25, 12)
    masks = (
        lambda x, y: (x + y) % 2, lambda x, y: y % 2, lambda x, y: x % 3,
        lambda x, y: (x + y) % 3, lambda x, y: (x // 3 + y // 2) % 2,
        lambda x, y: x * y % 2 + x * y % 3, lambda x, y: (x * y % 2 + x * y % 3) % 2,
        lambda x, y: ((x + y) % 2 + x * y % 3) % 2,
    )
    mask = masks[(fmt >> 10) & 7]
    columns = [x for x in range(size - 1, -1, -1) if x != 6]
    bits = []
    for row_pair, i in enumerate(range(0, len(columns), 2)):
        rows = range(size - 1, -1, -1) if row_pair % 2 == 0 else range(size)
        bits.extend(module(x, y) ^ (mask(x, y) == 0) for y in rows for x in columns[i:i + 2] if (x, y) not in reserved)
    assert len(bits) == 1588 * 8 + 4
    bit_text = "".join(str(int(bit)) for bit in bits)
    codewords = iter(int(bit_text[i:i + 8], 2) for i in range(0, 1588 * 8, 8))

    # Version 25-L has eight blocks of 106 data codewords and four of 107, each with 26 parity codewords.
    data_lengths = [106] * 8 + [107] * 4
    blocks = [bytearray() for _ in data_lengths]
    for i in range(max(data_lengths)):
        for length, block in zip(data_lengths, blocks):
            if i < length:
                block.append(next(codewords))
    data = b"".join(blocks)
    for _ in range(26):
        for block in blocks:
            block.append(next(codewords))

    # A clean symbol has zero syndromes over GF(256), whose primitive polynomial is 0x11D.
    powers, logs = [], [0] * 256
    value = 1
    for i in range(255):
        powers.append(value)
        logs[value] = i
        value <<= 1
        if value > 255:
            value ^= 0x11D
    for block in blocks:
        for i in range(26):
            acc = 0
            for b in block:
                acc = (powers[(logs[acc] + i) % 255] if acc else 0) ^ b
            assert acc == 0, "Reed-Solomon parity"

    payload = "".join(f"{byte:08b}" for byte in data)
    assert payload[:4] == "0100", "QR byte mode"
    count = int(payload[4:20], 2)
    return bytes(int(payload[i:i + 8], 2) for i in range(20, 20 + count * 8, 8))
