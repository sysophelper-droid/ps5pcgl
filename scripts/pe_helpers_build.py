#!/usr/bin/env python3
"""Reproducible build of our own Windows PE helpers (pe_helpers/, docs/STEAM2.md) into generated C headers.

steam2: pe_helpers/steam2/steam2.c -> steam.dll (x86) -> src/steam2_stub_data.h (bytes, size, SHA-256 of the DLL and of the
source).
cef: pe_helpers/cef/cef_proxy.c + cef_rule.h -> libcef.dll proxy (x86 and x64, kernel32 imports through an import library made
by llvm-dlltool from a fixed list) -> src/cef_proxy_data.h (both images, sizes, SHA-256 of each DLL and of the two sources,
the --single-process limit of cef_rule.h); the app gives it the export table of the game's real libcef.dll at install time
(src/cef_proxy.c, docs/research/PEERS_2026-11-16.md C39 P0).
Toolchain: the pinned LLVM (toolchain.lock.json llvm_formula/llvm_version: Homebrew llvm@18 18.1.8) clang + lld-link
(+ llvm-dlltool for cef), or PE_HELPERS_LLVM=<bin folder>. Deterministic: compiled in an empty temporary folder from a
relative path, no debug info, lld-link /Brepro (time stamp = hash of the image), no import library kept.

  python3 scripts/pe_helpers_build.py           # rebuild and write the headers
  python3 scripts/pe_helpers_build.py --check   # 0 identical, 1 differs, 77 toolchain missing (skipped)
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
SOURCE = ROOT / 'pe_helpers/steam2/steam2.c'
HEADER = ROOT / 'src/steam2_stub_data.h'
CEF_SOURCE = ROOT / 'pe_helpers/cef/cef_proxy.c'
CEF_RULE = ROOT / 'pe_helpers/cef/cef_rule.h'
CEF_HEADER = ROOT / 'src/cef_proxy_data.h'
CEF_MARKER = b'ps5pcgl-cef/'
SKIP = 77
CFLAGS = ['--target=i686-pc-windows-msvc', '-O2', '-ffreestanding', '-fno-stack-protector', '-fno-builtin', '-fno-ident',
          '-Wall', '-Wextra', '-Werror', '-c']
LDFLAGS = ['/dll', '/nodefaultlib', '/entry:DllEntry', '/subsystem:windows', '/machine:x86', '/Brepro', '/opt:ref']
# kernel32 functions of the CEF proxy: name, bytes of stdcall arguments on x86
CEF_IMPORTS = [('GetModuleHandleW', 4), ('LoadLibraryW', 4), ('GetProcAddress', 8), ('GetModuleFileNameW', 12),
               ('GetStdHandle', 4), ('WriteFile', 20),
               ('GetEnvironmentVariableW', 12), ('GetCommandLineW', 0), ('GetSystemInfo', 4)]
CEF_ARCHES = [('x86', 'i686-pc-windows-msvc', 'x86', 'i386', 0x14c), ('x64', 'x86_64-pc-windows-msvc', 'x64', 'i386:x86-64', 0x8664)]


def toolchain():
    """(clang, lld-link, version, llvm-dlltool or None) of the pinned LLVM, or None."""
    lock = json.loads((ROOT / 'toolchain.lock.json').read_text())
    want = lock.get('llvm_version', '18.1.8')
    folders = [os.environ['PE_HELPERS_LLVM']] if os.environ.get('PE_HELPERS_LLVM') else []
    folders.append(f"/opt/homebrew/opt/{lock.get('llvm_formula', 'llvm@18')}/bin")
    for folder in folders:
        clang, lld, dlltool = Path(folder) / 'clang', Path(folder) / 'lld-link', Path(folder) / 'llvm-dlltool'
        if not (clang.is_file() and lld.is_file()):
            continue
        out = subprocess.run([str(clang), '--version'], capture_output=True, text=True)
        if out.returncode == 0 and f'version {want}' in out.stdout.splitlines()[0]:
            return str(clang), str(lld), want, str(dlltool) if dlltool.is_file() else None
    return None


def build_dll(tools):
    clang, lld = tools[0], tools[1]
    with tempfile.TemporaryDirectory() as tmp:
        shutil.copyfile(SOURCE, Path(tmp) / 'steam2.c')
        subprocess.run([clang, *CFLAGS, 'steam2.c', '-o', 'steam2.obj'], cwd=tmp, check=True)
        subprocess.run([lld, *LDFLAGS, '/out:steam.dll', '/implib:steam.lib', 'steam2.obj'], cwd=tmp, check=True)
        return (Path(tmp) / 'steam.dll').read_bytes()


def section_room(dll):
    """Free bytes after the section table, up to SizeOfHeaders and the first section's raw data."""
    pe = struct.unpack_from('<I', dll, 0x3c)[0]
    sections, opt_size = struct.unpack_from('<H', dll, pe + 6)[0], struct.unpack_from('<H', dll, pe + 20)[0]
    opt = pe + 24
    headers = struct.unpack_from('<I', dll, opt + 60)[0]
    end = opt + opt_size + 40 * sections
    raw = [struct.unpack_from('<I', dll, end - 40 * (sections - i) + 20)[0] for i in range(sections)]
    return min([headers] + [r for r in raw if r]) - end


def build_cef(tools):
    """{arch: bytes} of the CEF proxy."""
    clang, lld, _, dlltool = tools
    if not dlltool:
        raise RuntimeError('llvm-dlltool missing beside clang')
    out = {}
    with tempfile.TemporaryDirectory() as tmp:
        shutil.copyfile(CEF_SOURCE, Path(tmp) / 'cef_proxy.c')
        shutil.copyfile(CEF_RULE, Path(tmp) / 'cef_rule.h')
        for arch, target, machine, dllmachine, _ in CEF_ARCHES:
            names = [f'{n}@{b}' if arch == 'x86' else n for n, b in CEF_IMPORTS]
            (Path(tmp) / f'kernel32_{arch}.def').write_text('LIBRARY kernel32.dll\nEXPORTS\n' + ''.join(f'{n}\n' for n in names))
            subprocess.run([dlltool, '-m', dllmachine, *(['-k'] if arch == 'x86' else []), '-d', f'kernel32_{arch}.def',
                            '-l', f'kernel32_{arch}.lib'], cwd=tmp, check=True)
            cflags = [f'--target={target}'] + CFLAGS[1:]
            ldflags = [f if f != '/machine:x86' else f'/machine:{machine}' for f in LDFLAGS]
            subprocess.run([clang, *cflags, 'cef_proxy.c', '-o', f'cef_{arch}.obj'], cwd=tmp, check=True)
            subprocess.run([lld, *ldflags, f'/out:libcef_{arch}.dll', f'/implib:cef_{arch}.lib', f'cef_{arch}.obj',
                            f'kernel32_{arch}.lib'], cwd=tmp, check=True)
            out[arch] = (Path(tmp) / f'libcef_{arch}.dll').read_bytes()
    return out


def array(name, size_macro, dll):
    lines = [f'static const unsigned char {name}[{size_macro}]={{']
    lines += [','.join(str(b) for b in dll[i:i + 32]) + ',' for i in range(0, len(dll), 32)]
    return lines + ['};']


def render(dll, version):
    source = SOURCE.read_bytes()
    lines = ['/* SPDX-License-Identifier: GPL-3.0-or-later',
             ' * Generated by scripts/pe_helpers_build.py from pe_helpers/steam2/steam2.c - do not edit (docs/STEAM2.md).',
             f' * Toolchain: LLVM {version} clang + lld-link (i686-pc-windows-msvc, /Brepro). */',
             '#ifndef PS5PCGL_STEAM2_STUB_DATA_H', '#define PS5PCGL_STEAM2_STUB_DATA_H',
             f'#define STEAM2_STUB_SIZE {len(dll)}u',
             f'#define STEAM2_STUB_SHA256 "{hashlib.sha256(dll).hexdigest()}"',
             f'#define STEAM2_STUB_SOURCE_SHA256 "{hashlib.sha256(source).hexdigest()}"',
             '#define STEAM2_STUB_MARKER "ps5pcgl-steam2/"   /* in every build of the stand-in: the file is ours */',
             'static const unsigned char steam2_stub_dll[STEAM2_STUB_SIZE]={']
    lines += [','.join(str(b) for b in dll[i:i + 32]) + ',' for i in range(0, len(dll), 32)]
    lines += ['};', '#endif', '']
    return '\n'.join(lines)


def render_cef(dlls, version):
    below = re.search(r'#define CEF_RULE_SINGLE_PROCESS_BELOW (\d+)u', CEF_RULE.read_text()).group(1)
    lines = ['/* SPDX-License-Identifier: GPL-3.0-or-later',
             ' * Generated by scripts/pe_helpers_build.py from pe_helpers/cef/cef_proxy.c + cef_rule.h - do not edit',
             ' * (docs/research/PEERS_2026-11-16.md C39 P0; src/cef_proxy.c adds the export table of the real libcef.dll).',
             f' * Toolchain: LLVM {version} clang + lld-link + llvm-dlltool (i686/x86_64-pc-windows-msvc, /Brepro). */',
             '#ifndef PS5PCGL_CEF_PROXY_DATA_H', '#define PS5PCGL_CEF_PROXY_DATA_H',
             f'#define CEF_PROXY_SOURCE_SHA256 "{hashlib.sha256(CEF_SOURCE.read_bytes()).hexdigest()}"',
             f'#define CEF_PROXY_RULE_SHA256 "{hashlib.sha256(CEF_RULE.read_bytes()).hexdigest()}"',
             '#define CEF_PROXY_MARKER "ps5pcgl-cef/"   /* in every build of the proxy: the file is ours */',
             f'#define CEF_PROXY_SINGLE_PROCESS_BELOW {below}u   /* cef_rule.h CEF_RULE_SINGLE_PROCESS_BELOW */']
    for arch, *_ in CEF_ARCHES:
        dll, up = dlls[arch], arch.upper()
        lines += [f'#define CEF_PROXY_{up}_SIZE {len(dll)}u', f'#define CEF_PROXY_{up}_SHA256 "{hashlib.sha256(dll).hexdigest()}"']
    for arch, *_ in CEF_ARCHES:
        lines += array(f'cef_proxy_{arch}_dll', f'CEF_PROXY_{arch.upper()}_SIZE', dlls[arch])
    lines += ['#endif', '']
    return '\n'.join(lines)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--check', action='store_true', help='compare with the checked-in headers instead of writing them')
    args = ap.parse_args()
    tools = toolchain()
    if not tools or not tools[3]:
        print('pe_helpers_build: pinned LLVM clang/lld-link/llvm-dlltool not found - skipped', file=sys.stderr)
        return SKIP
    dll = build_dll(tools)
    if b'ps5pcgl-steam2/' not in dll:
        print('pe_helpers_build: marker missing from steam.dll', file=sys.stderr)
        return 1
    cef = build_cef(tools)
    for arch, *_, machine in CEF_ARCHES:
        pe = struct.unpack_from('<I', cef[arch], 0x3c)[0]
        if CEF_MARKER not in cef[arch] or struct.unpack_from('<H', cef[arch], pe + 4)[0] != machine:
            print(f'pe_helpers_build: libcef.dll {arch}: marker or machine wrong', file=sys.stderr)
            return 1
        if section_room(cef[arch]) < 40:   # src/cef_proxy.c adds one section header (the export table)
            print(f'pe_helpers_build: libcef.dll {arch}: no room for one more section header', file=sys.stderr)
            return 1
    outputs = [(HEADER, render(dll, tools[2]), f'steam.dll {len(dll)} B sha256 {hashlib.sha256(dll).hexdigest()}'),
               (CEF_HEADER, render_cef(cef, tools[2]),
                ' '.join(f'libcef.dll {a} {len(cef[a])} B sha256 {hashlib.sha256(cef[a]).hexdigest()}' for a in cef))]
    if args.check:
        rc = 0
        for header, text, what in outputs:
            same = header.is_file() and header.read_text() == text
            print(f"pe_helpers_build: {'identical' if same else 'DIFFERS'} {header.relative_to(ROOT)}: {what}")
            rc |= 0 if same else 1
        return rc
    for header, text, what in outputs:
        header.write_text(text)
        print(f'pe_helpers_build: {header.relative_to(ROOT)} {what}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
