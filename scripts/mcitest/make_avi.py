#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A small uncompressed AVI whose headers disagree as A.D. 2044's INTRO0.AVI's do (runtime 0.2.0-ps5steam.7, Wine patch
0923): avih dwTotalFrames = TOTAL, the video stream's strh dwLength and the index = FRAMES (fewer). 8x8 BI_RGB 24-bit
frames, 10 fps, no audio. Usage: make_avi.py OUT.avi [FRAMES TOTAL]"""
import struct
import sys


def chunk(fourcc: bytes, data: bytes) -> bytes:
    return fourcc + struct.pack("<I", len(data)) + data + (b"\0" if len(data) & 1 else b"")


def lst(kind: bytes, fourcc: bytes, data: bytes) -> bytes:
    return kind + struct.pack("<I", len(data) + 4) + fourcc + data


def avi(frames: int, total: int, w: int = 8, h: int = 8) -> bytes:
    size = w * h * 3
    avih = struct.pack("<IIIIIIIIII4I", 100000, size * 10, 0, 0x10, total, 0, 1, size, w, h, 0, 0, 0, 0)
    strh = struct.pack("<4s4sIHHIIIIIIIIhhhh", b"vids", b"DIB ", 0, 0, 0, 0, 1, 10, 0, frames, size, 0xFFFFFFFF, size,
                       0, 0, w, h)
    strf = struct.pack("<IiiHHIIiiII", 40, w, h, 1, 24, 0, size, 0, 0, 0, 0)
    hdrl = lst(b"LIST", b"hdrl", chunk(b"avih", avih) + lst(b"LIST", b"strl", chunk(b"strh", strh) + chunk(b"strf", strf)))
    movi_data, index, offset = b"", b"", 4
    for i in range(frames):
        pixels = bytes([(i * 20) & 255]) * size
        movi_data += chunk(b"00db", pixels)
        index += struct.pack("<4sIII", b"00db", 0x10, offset, size)
        offset += 8 + size
    movi = lst(b"LIST", b"movi", movi_data)
    return lst(b"RIFF", b"AVI ", hdrl + movi + chunk(b"idx1", index))


if __name__ == "__main__":
    frames, total = (int(sys.argv[2]), int(sys.argv[3])) if len(sys.argv) > 3 else (10, 12)
    open(sys.argv[1], "wb").write(avi(frames, total))
