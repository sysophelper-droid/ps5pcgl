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


class TitleProviders(unittest.TestCase):
    def test_runtime_checks_the_container_output_for_every_title(self):
        import runtime_build as rb
        from types import SimpleNamespace
        from unittest.mock import patch
        import tempfile
        with tempfile.TemporaryDirectory() as work, patch.object(rb, 'OUT', Path(work)), \
             patch.object(rb, 'verify_tree', return_value=[]), patch.object(rb, 'run_title_container') as build:
            for mode in ('title','intitle','control'):
                out=Path(work)/'title-build'/mode
                out.mkdir(parents=True)
                bad='openat unlinkat renameat'.split()
                (out/'PW_DYNAMIC_IMPORTS.txt').write_text('\nopen\n'+'\n'.join(bad))
                (out/'PW_EXPORTS.txt').write_text('libkernel.so open\nlibkernel_sys.so openat\n'
                    'libkernel_web.so unlinkat\nlibScePosixForWebKit.so renameat\nlibkernel_stub_weak.so openat\n')
                with self.assertRaisesRegex(rb.BuildError, 'openat renameat unlinkat'):
                    rb.title_cmd(SimpleNamespace(in_title=mode=='intitle',control=mode=='control'))
                self.assertEqual(build.call_args.args[0],mode)
                (out/'PW_DYNAMIC_IMPORTS.txt').write_text('open@FBSD_1.0\nexit\nsceAgcInit\n')
                with (out/'PW_EXPORTS.txt').open('a') as f:
                    f.write('libSceLibcInternal.so exit\nlibSceAgc.so sceAgcInit\n')
                self.assertEqual(rb.check_title_imports(out), ['exit','open','sceAgcInit'])
                (out/'PW_DYNAMIC_IMPORTS.txt').write_text('')
                with self.assertRaisesRegex(rb.BuildError,'empty dynamic'):
                    rb.check_title_imports(out)
                (out/'PW_EXPORTS.txt').unlink()
                with self.assertRaisesRegex(rb.BuildError,'PW_EXPORTS'):
                    rb.check_title_imports(out)

    def test_child_uses_payload_needed_libraries_only(self):
        import runtime_build as rb
        import tempfile
        with tempfile.TemporaryDirectory() as work:
            folder=Path(work)
            (folder/'PW_CHILD_DYNAMIC_IMPORTS.txt').write_text('one\ntwo\n')
            exports=folder/'PW_CHILD_EXPORTS.txt'
            exports.write_text('libkernel_web.so one\nlibkernel_sys.so two\n')
            self.assertEqual(rb.check_title_imports(folder,child=True),['one','two'])
            exports.write_text('libkernel_web.so one\n')
            with self.assertRaisesRegex(rb.BuildError,'pw_child.elf.*two'):
                rb.check_title_imports(folder,child=True)
