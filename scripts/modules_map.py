#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Module map of the C sources (docs/MODULES.md, English docs/en/MODULES.md).

Every src/*.c and console/*.c carries one structured line right under its SPDX line:
  /* Module(<group>): <English one-liner> | <Polish one-liner> */      (SPDX comment closed on line 1)
   * Module(<group>): <English one-liner> | <Polish one-liner>         (inside an open SPDX/licence block)
<group> is a key of GROUPS. The map lists per module: purpose, its own header, the project headers it includes
and the tests/test_*.py that name the file. pe_helpers sources are hash-pinned (scripts/pe_helpers_build.py), so their
line lives in EXTRA below instead of the file.

  python3 scripts/modules_map.py           write docs/MODULES.md and docs/en/MODULES.md
  python3 scripts/modules_map.py --check   fail when a module lacks the line or a committed map differs (make test)
"""
import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT_PL, OUT_EN = ROOT / 'docs/MODULES.md', ROOT / 'docs/en/MODULES.md'
SOURCES = ['src/*.c', 'console/*.c', 'pe_helpers/*/*.c', 'steam_online/*.c', 'steam_online/host/core/*.c', 'steam_online/host/win/*.c']
LINE = re.compile(r'^(?:/\*| \*) Module\(([a-z0-9_]+)\): (.+?) \| (.+?)(?: \*/)?$')
HEADER_LINES = 4          # the Module line must sit within the first lines of the file
TESTS_SHOWN = 4           # tests listed per module (own test_<name>* first), the rest as "+N more"
META_TESTS = {'test_compile_db', 'test_modules_map'}   # name .c files in assertions only, they test no module
# key: (Polish title, English title), in the order of CLAUDE.md "Struktura"
GROUPS = {
    'platform': ('Platforma i rdzeń', 'Platform and core'),
    'storage': ('Katalog prywatny, sesje i ustawienia', 'Private root, sessions and settings'),
    'providers': ('Dostawcy (ProviderOps)', 'Providers (ProviderOps)'),
    'steam': ('Steam', 'Steam'),
    'epic': ('Epic Games', 'Epic Games'),
    'gog': ('GOG', 'GOG'),
    'local': ('Gry lokalne', 'Local games'),
    'library': ('Biblioteka, metadane i okładki', 'Library, metadata and covers'),
    'install': ('Instalowanie i pobieranie', 'Install and download'),
    'launch': ('Uruchamianie gier i runtime', 'Game launch and runtime'),
    'ui': ('Interfejs (UI 2.0, renderery)', 'Interface (UI 2.0, renderers)'),
    'i18n': ('Wiele języków (i18n)', 'Languages (i18n)'),
    'codec': ('Dołączone dekodery (third_party)', 'Vendored decoders (third_party)'),
    'payload': ('Osobne payloady (console/)', 'Separate payloads (console/)'),
    'pe': ('Własne DLL Windows (pe_helpers/)', 'Own Windows DLLs (pe_helpers/)'),
}
# Sources whose bytes are pinned elsewhere: rel path -> (group, English, Polish)
EXTRA = {
    'steam_online/host/core/shc.c': ('steam', 'Steam host protocol and validation', 'Protokół i kontrola danych pomocnika Steam'),
    'steam_online/host/win/host.c': ('pe', 'Steam Online host (x64)', 'Pomocnik Steam Online (x64)'),
    'steam_online/host/win/ceg_host.c': ('pe', 'Steam CEG host (x86)', 'Pomocnik Steam CEG (x86)'),
    'pe_helpers/steam2/steam2.c': ('pe', 'Steam2 steam.dll stand-in for pre-2008 Steam games (x86)',
                                   'Zastępnik Steam2 steam.dll dla gier Steam sprzed 2008 (x86)'),
}
C_NAME = re.compile(r'(?<![\w.])([A-Za-z0-9_]+\.c)\b')
INCLUDE = re.compile(r'^\s*#\s*include\s+"([A-Za-z0-9_]+\.h)"', re.M)


class MapError(Exception):
    pass


def modules():
    """Sorted list of dicts: rel, name, group, en, pl, header, deps, tests."""
    tests = [t for t in sorted(ROOT.glob('tests/test_*.py')) if t.stem not in META_TESTS]
    named = {t.stem: set(C_NAME.findall(t.read_text(errors='replace'))) for t in tests}   # .c names each test mentions
    out, errors = [], []
    for pattern in SOURCES:
        for path in sorted(ROOT.glob(pattern)):
            rel = path.relative_to(ROOT).as_posix()
            text = path.read_text(errors='replace')
            if rel in EXTRA:
                group, en, pl = EXTRA[rel]
            else:
                found = [m for m in (LINE.match(l) for l in text.splitlines()[:HEADER_LINES]) if m]
                if len(found) != 1:
                    errors.append(f'{rel}: needs exactly one "Module(<group>): <English> | <Polish>" line under the SPDX line'
                                  f' (scripts/modules_map.py)')
                    continue
                group, en, pl = found[0].groups()
            if group not in GROUPS:
                errors.append(f'{rel}: unknown group "{group}" (one of {", ".join(GROUPS)})')
                continue
            for s in (en, pl):
                if '|' in s or '*/' in s or not s.strip():
                    errors.append(f'{rel}: one-liner must be non-empty, without "|" or "*/"')
            own = path.with_suffix('.h')
            header = own.name if own.exists() else ''
            deps = sorted({h for h in INCLUDE.findall(text) if h != header})
            covered = sorted(t for t, names in named.items() if path.name in names)
            # the module's own tests (test_<name>*) first, then the others that build or name it
            covered = sorted(covered, key=lambda t: (not t.startswith('test_' + path.stem), t))
            out.append(dict(rel=rel, name=path.stem, group=group, en=en.strip(), pl=pl.strip(), header=header,
                            deps=deps, tests=covered))
    if errors:
        raise MapError('\n'.join(errors))
    return out


def render(mods, lang):
    pl = lang == 'pl'
    up = '../' if pl else '../../'
    cols = ('| Moduł | Opis | Nagłówek | Zależności (nagłówki projektu) | Testy |' if pl else
            '| Module | Purpose | Header | Depends on (project headers) | Tests |')
    lines = ['<!-- generated by scripts/modules_map.py - do not edit / wygenerowane - nie edytować -->', '']
    if pl:
        lines += ['# Mapa modułów', '', '[English version](en/MODULES.md)', '',
                  '> **Plik generowany — nie edytować ręcznie.** Źródło: wiersz `Module(<grupa>): <angielski> | <polski>` pod '
                  'linią SPDX każdego pliku `src/*.c` i `console/*.c`. Odświeżenie: `python3 scripts/modules_map.py`; '
                  'zapadka w `make test`: `tests/test_modules_map.py` (`--check`).', '',
                  'Kolumna „Testy” to pliki `tests/test_*.py`, które wymieniają nazwę pliku `.c` (najpierw własne '
                  '`test_<moduł>*`, najwyżej 4, reszta jako „+N innych”); „Zależności” to '
                  'nagłówki projektu (bez `.h`) dołączane przez `#include "…"` (bez własnego nagłówka i bez `third_party/`).', '']
    else:
        lines += ['# Module map', '', '[Wersja polska](../MODULES.md)', '',
                  '> **Generated file — do not edit by hand.** Source: the `Module(<group>): <English> | <Polish>` line '
                  'under the SPDX line of every `src/*.c` and `console/*.c`. Refresh: `python3 scripts/modules_map.py`; '
                  'ratchet in `make test`: `tests/test_modules_map.py` (`--check`).', '',
                  'The "Tests" column lists the `tests/test_*.py` files that name the `.c` file (own `test_<module>*` '
                  'first, at most 4, the rest as "+N more"); "Depends on" lists the '
                  'project headers (without `.h`) pulled in with `#include "…"` (without the own header and without `third_party/`).', '']
    total = len(mods)
    lines += [f'Moduły: {total}.' if pl else f'Modules: {total}.', '']
    for key, titles in GROUPS.items():
        group = [m for m in mods if m['group'] == key]
        if not group:
            continue
        lines += [f'## {titles[0] if pl else titles[1]}', '', cols, '|---|---|---|---|---|']
        for m in sorted(group, key=lambda m: m['rel']):
            cell = lambda xs: ', '.join(f'`{x}`' for x in xs) if xs else '—'
            deps = ', '.join(d[:-2] for d in m['deps']) or '—'          # without ".h": shorter rows
            tests = cell(m['tests'][:TESTS_SHOWN])
            if len(m['tests']) > TESTS_SHOWN:
                more = len(m['tests']) - TESTS_SHOWN
                tests += f' (+{more} {"innych" if pl else "more"})'
            lines.append(f'| [`{m["rel"]}`]({up}{m["rel"]}) | {m["pl"] if pl else m["en"]} | '
                         f'{cell([m["header"]] if m["header"] else [])} | {deps} | {tests} |')
        lines.append('')
    return '\n'.join(lines)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--check', action='store_true', help='compare with the committed maps instead of writing them')
    args = ap.parse_args(argv)
    try:
        mods = modules()
    except MapError as e:
        print(e, file=sys.stderr)
        return 1
    want = {OUT_PL: render(mods, 'pl'), OUT_EN: render(mods, 'en')}
    if args.check:
        stale = [p.relative_to(ROOT).as_posix() for p, text in want.items() if not p.exists() or p.read_text() != text]
        if stale:
            print(f'modules_map: {", ".join(stale)} out of date - run: python3 scripts/modules_map.py', file=sys.stderr)
            return 1
        print(f'modules_map: {len(mods)} modules, maps up to date')
        return 0
    for path, text in want.items():
        path.parent.mkdir(parents=True, exist_ok=True)
        if not path.exists() or path.read_text() != text:
            path.write_text(text)
    print(f'modules_map: {len(mods)} modules -> docs/MODULES.md, docs/en/MODULES.md')
    return 0


if __name__ == '__main__':
    sys.exit(main())
