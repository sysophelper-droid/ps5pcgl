import struct
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))
from native_imports import verify_appcontent_import


def executable(module, library):
    data = bytearray(512)
    data[:4] = b"\x7fELF"
    struct.pack_into("<Q", data, 32, 64)
    struct.pack_into("<HH", data, 54, 56, 2)
    struct.pack_into("<IIQQQQQQ", data, 64, 1, 4, 0, 0x400000, 0, 512, 512, 0x4000)
    struct.pack_into("<IIQQQQQQ", data, 120, 2, 4, 192, 0x4000c0, 0, 64, 64, 8)
    strings = b"\0" + module.encode() + b"\0" + library.encode() + b"\0"
    data[320:320 + len(strings)] = strings
    entries = [(5, 0x400140), (0x61000045, (1 << 48) | (1 << 32) | 1),
               (0x61000049, (1 << 32) | (len(module) + 2)), (0, 0)]
    for i, entry in enumerate(entries):
        struct.pack_into("<QQ", data, 192 + i * 16, *entry)
    return bytes(data)


class NativeImportTests(unittest.TestCase):
    def test_distinct_appcontent_module_and_library(self):
        verify_appcontent_import(executable("libSceAppContentUtil", "libSceAppContent"))

    def test_old_mapping_is_rejected(self):
        with self.assertRaises(RuntimeError):
            verify_appcontent_import(executable("libSceAppContent", "libSceAppContent"))

    def test_renaming_library_as_well_is_rejected(self):
        with self.assertRaises(RuntimeError):
            verify_appcontent_import(executable("libSceAppContentUtil", "libSceAppContentUtil"))
