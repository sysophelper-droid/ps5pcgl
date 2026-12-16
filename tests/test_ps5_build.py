"""Payload source sets of scripts/ps5.py (integration of sections E-G): the
non-interactive payload leaves out every module that needs Mbed TLS, sockets
or a store built on them, and the remaining set compiles (-Werror) and links
with the pinned PS5 payload SDK (skipped without the toolchain); the UI 2.0
preview uses the source list of tests/test_ui_screens.py."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'scripts'))
sys.path.insert(0, str(ROOT / 'tests'))
import ps5  # noqa: E402

BUILD_INFO = ('#define PS5PCGL_BUILD_ID "test"\n#define PS5PCGL_SDK_VERSION "v0.44"\n#define PS5PCGL_LOG_HOST ""\n'
              '#define PS5PCGL_LOG_PORT 9022\n#define PS5PCGL_DIAG_SELFTEST 0\n#define PS5PCGL_SCREEN_ENABLED 1\n'
              '#define PS5PCGL_INTERACTIVE 0\n#define PS5PCGL_SCREEN_SECONDS 20\n#define PS5PCGL_PERF_PROBE 0\n')


class PayloadSourcesTests(unittest.TestCase):
    def test_no_inline_syscall_in_app_or_console(self):
        string = r'"(?:\\.|[^"\\])*"'
        literal = string + r"|'(?:\\.|[^'\\])*'"
        comments_or_literals = re.compile(r'/\*.*?\*/|//[^\n]*|' + literal, re.S)
        # Consume C literals before matching asm, so quoted code examples are ignored.
        asm = re.compile(literal + r'|\b(?:asm|__asm|__asm__)\s*(?:(?:volatile|__volatile|__volatile__|'
                         r'inline|__inline|__inline__|goto)\s*)*\(\s*((?:' + string + r'\s*)+)', re.S)
        inline_syscalls = set()
        for directory in ('src', 'console'):
            for path in (ROOT / directory).rglob('*.c'):
                source = comments_or_literals.sub(lambda m: ' ' if m[0].startswith('/') else m[0],
                                                   path.read_text().replace('\\\n', ''))
                for match in asm.finditer(source):
                    if match[1] is None:
                        continue
                    template = ''.join(value[1:-1] for value in re.findall(string, match[1], re.S))
                    template = re.sub(r'\\[nrtvf]', ' ', template)
                    if re.search(r'\bsyscall\b', template, re.I):
                        inline_syscalls.add(path.relative_to(ROOT).as_posix())
        self.assertEqual(sorted(inline_syscalls), [], 'Call libkernel instead of emitting syscall inline')

    def test_flavour_source_sets(self):
        every = sorted((ROOT / 'src').glob('*.c'))
        self.assertEqual([p.name for p in ps5.payload_sources(headless=True)], ['diagnostics.c', 'main.c'])
        self.assertEqual(ps5.payload_sources(interactive=True), every)
        plain = {p.name for p in ps5.payload_sources()}
        for name in ps5.PAYLOAD_NETWORK_SOURCES:
            self.assertTrue((ROOT / 'src' / name).is_file(), name)   # no stale names
            self.assertNotIn(name, plain)
        self.assertFalse(any(name.startswith('steam_') for name in plain))
        for name in ['download_manager.c', 'steamstub.c', 'game_profile.c', 'lapy_client.c', 'smp_client.c', 'psfwd_tile.c',
                     'game_launch.c', 'epic_auth.c', 'epic_library.c', 'epic_cloud.c', 'epic_manifest.c', 'epic_chunk.c',
                     'epic_account.c', 'provider_epic.c', 'gog_auth.c', 'gog_library.c', 'gog_manifest.c', 'gog_json.c',
                     'gog_account.c', 'provider_gog.c', 'lan_paste.c', 'lan_web.c', 'lan_ftp.c', 'lan_fs.c', 'gog_cdn.c', 'gog_install.c', 'gog_cloud.c']:
            self.assertIn(name, ps5.PAYLOAD_NETWORK_SOURCES)
        # Modules without network code stay in the payload (WP reports).
        for name in ['main.c', 'video_ps5.c', 'app_paths.c', 'pe_image.c', 'storage_targets.c', 'install_store.c', 'draw_list.c',
                     'ui_bridge_net.c', 'epic_launch.c', 'gog_launch.c', 'gog_playtime.c']:
            self.assertIn(name, plain)

    def test_kept_sources_include_no_tls_header_outside_guards(self):
        """Fast static guard: a kept file that includes Mbed TLS must do it only behind an interactive/native #if."""
        for path in ps5.payload_sources():
            guarded = []
            for line in path.read_text(errors='replace').splitlines():
                text = line.strip()
                if text.startswith('#if'):
                    guarded.append('INTERACTIVE' in text or 'NATIVE' in text or 'has_include' in text)
                elif text.startswith('#endif') and guarded:
                    guarded.pop()
                elif re.match(r'#\s*include\s*[<"]mbedtls/', text):
                    self.assertTrue(any(guarded), f'{path.name}: {text}')

    def test_ui2_preview_uses_the_screen_test_sources(self):
        import test_ui_screens
        self.assertEqual(ps5.PREVIEW_UI2_SOURCES, test_ui_screens.SOURCES)
        for name in ps5.PREVIEW_UI2_SOURCES:
            self.assertTrue((ROOT / name).is_file(), name)

    def test_non_interactive_payload_compiles_and_links_with_the_sdk(self):
        try:
            llvm, env = ps5.environment()
        except (RuntimeError, OSError, subprocess.CalledProcessError) as error:
            self.skipTest(f'PS5 toolchain unavailable: {error}')
        clang = ps5.SDK / 'bin/prospero-clang'
        with tempfile.TemporaryDirectory() as d:
            work = Path(d)
            (work / 'build_info.h').write_text(BUILD_INFO)

            def compile_one(path):
                obj = work / (path.stem + '.o')
                result = subprocess.run([str(clang), '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-I', str(work), '-c', str(path),
                                         '-o', str(obj)], env=env, capture_output=True, text=True, cwd=ROOT)
                return path.name, obj, result

            with ThreadPoolExecutor(max_workers=6) as pool:
                results = list(pool.map(compile_one, ps5.payload_sources()))
            failed = {name: r.stderr[-800:] for name, _, r in results if r.returncode}
            self.assertEqual(failed, {})
            link = subprocess.run([str(clang), '-o', str(work / 'payload.elf'), *[str(obj) for _, obj, _ in results],
                                   '-lSceVideoOut', '-lSceSystemService', '-lScePad', '-lSceUserService'],
                                  env=env, capture_output=True, text=True, cwd=ROOT)
            undefined = sorted(set(re.findall(r'undefined symbol: (\S+)', link.stderr)))
            self.assertEqual((link.returncode, undefined), (0, []), link.stderr[-2000:])


if __name__ == '__main__':
    unittest.main()
