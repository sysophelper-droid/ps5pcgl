# SPDX-License-Identifier: GPL-3.0-or-later
"""PL/EN documentation parity (docs/DOCS_PARITY.md, EN docs/en/DOCS_PARITY.md).

For every docs/X.md with docs/en/X.md and the root pairs X.md / X.en.md (PLAN, PROGRESS, THIRD_PARTY;
README is English on GitHub: README.pl.md / README.md) compares
what must not differ between the languages: heading levels in order, tables and their row counts, fenced code blocks
(identical content), SHA-256 hashes and 12-hex build ids, version strings (0.2.0-ps5pcgl.N and the old 0.2.0-ps5steam.N, 1.N.N), file paths in
backticks, link targets (modulo the en/ prefix) and the link to the counterpart. Missing counterparts are reported too.

  python3 scripts/docs_parity.py            # report every mismatch not in the allowlist (exit 1 if any)
  python3 scripts/docs_parity.py --all      # also list the allowlisted ones
  python3 scripts/docs_parity.py --stale    # allowlist entries that no longer match anything (exit 1 if any)
  python3 scripts/docs_parity.py FILE ...   # only the pairs of these files (PL or EN path)

Allowlist: scripts/docs_parity_allow.json, a list of {"file", "check", "detail", "reason"}; "detail" is the exact detail
string of a reported mismatch, so a changed mismatch is reported again. No dependencies beyond the standard library."""
import argparse
import json
import os
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
ALLOW = ROOT / 'scripts/docs_parity_allow.json'
ROOT_PAIRS = ['PLAN', 'PROGRESS', 'THIRD_PARTY']
README_PL, README_EN = 'README.pl.md', 'README.md'   # GitHub shows README.md: English first
# Files GitHub shows by name (README, CHANGELOG, CONTRIBUTING, SECURITY): English X.md, Polish X.pl.md.
GITHUB_NAMES = ['README', 'CHANGELOG', 'CONTRIBUTING', 'SECURITY']
GITHUB_EN = {f'{n}.pl.md': f'{n}.md' for n in GITHUB_NAMES}   # Polish -> English
GITHUB_PL = {en: pl for pl, en in GITHUB_EN.items()}
FENCE = re.compile(r'^\s*(```+|~~~+)')
HEADING = re.compile(r'^(#{1,6})\s+\S')
SHA256 = re.compile(r'(?<![0-9a-fA-F])[0-9a-f]{64}(?![0-9a-fA-F])')
BUILD_ID = re.compile(r'(?<![0-9a-zA-Z_])[0-9a-f]{12}(?![0-9a-zA-Z_])')
RUNTIME_VER = re.compile(r'0\.2\.0-ps5(?:steam|pcgl)\.\d+')   # both runtime families (docs/REBRAND.md)
APP_VER = re.compile(r'(?<![\w.])1\.\d{1,2}\.\d{1,3}(?![\w]|\.\d)')
CODE_SPAN = re.compile(r'(`+)((?:[^`\n]|\n(?![ \t]*\n))+?)\1')  # a span may wrap a line, never a paragraph
LINK = re.compile(r'\]\(\s*<?([^)\s>]+)>?(?:\s+"[^"]*")?\s*\)')
PLACEHOLDER = re.compile(r'<[^<>]*>')  # <wersja> / <version>: placeholder names are translated
COMMENT = re.compile(r'/\*.*?\*/|^\s*(?:#|//)\s.*$|\s+(?:#|//)\s.*$|\s+\((?![^()]*[=/])[^()]*\)\s*$')
PATH_EXT = re.compile(r'\.(md|c|h|py|json|sh|txt|lang|patch|ts|js|mk|vdf|ini|conf|toml|yaml|yml|dll|exe|so|pkg|elf|bin|dds|png|cfg|lock|log|xml|html)$')


def pairs():
    """(pl, en) repository-relative paths; a missing side is None."""
    out = []
    for pl, en in list(GITHUB_EN.items()) + [(f'{n}.md', f'{n}.en.md') for n in ROOT_PAIRS]:
        if (ROOT / pl).exists() or (ROOT / en).exists():
            out.append((pl if (ROOT / pl).exists() else None, en if (ROOT / en).exists() else None))
    docs, en_dir = ROOT / 'docs', ROOT / 'docs/en'
    pl_set = {p.relative_to(docs).as_posix() for p in docs.rglob('*.md') if en_dir not in p.parents}
    en_set = {p.relative_to(en_dir).as_posix() for p in en_dir.rglob('*.md')}
    for rel in sorted(pl_set | en_set):
        out.append((f'docs/{rel}' if rel in pl_set else None, f'docs/en/{rel}' if rel in en_set else None))
    return out


def counterpart(path: str) -> str:
    """The other language's path of a canonical (Polish) or English repository-relative path."""
    if path in GITHUB_EN or path in GITHUB_PL:
        return GITHUB_EN.get(path) or GITHUB_PL[path]
    if path.startswith('docs/en/'):
        return 'docs/' + path[len('docs/en/'):]
    if path.startswith('docs/'):
        return 'docs/en/' + path[len('docs/'):]
    if path.endswith('.en.md'):
        return path[:-len('.en.md')] + '.md'
    return path[:-len('.md')] + '.en.md' if path.endswith('.md') else path


def canonical(path: str) -> str:
    """English path -> Polish path (identity for everything else)."""
    if path in GITHUB_PL:
        return GITHUB_PL[path]
    if path.startswith('docs/en/'):
        return 'docs/' + path[len('docs/en/'):]
    if path.endswith('.en.md') and (ROOT / (path[:-len('.en.md')] + '.md')).exists():
        return path[:-len('.en.md')] + '.md'
    return path


def parse(path: str) -> dict:
    text = (ROOT / path).read_text(encoding='utf-8')
    headings, tables, fences, prose = [], [], [], []
    in_fence, fence_mark, block, table = False, '', [], 0
    for line in text.split('\n'):
        m = FENCE.match(line)
        if in_fence:
            if m and m.group(1)[0] == fence_mark[0] and len(m.group(1)) >= len(fence_mark) and not line.strip()[len(m.group(1)):].strip():
                fences.append('\n'.join(block)); in_fence, block = False, []
            else:
                block.append(line)
            continue
        if m:
            if table: tables.append(table); table = 0
            in_fence, fence_mark, block = True, m.group(1), []
            continue
        if line.lstrip().startswith('|'):
            table += 1
        elif table:
            tables.append(table); table = 0
        h = HEADING.match(line)
        if h: headings.append(len(h.group(1)))
        prose.append(line)
    if table: tables.append(table)
    if in_fence: fences.append('\n'.join(block))
    body = '\n'.join(prose)
    spans = [s.strip() for _, s in CODE_SPAN.findall(body)]
    paths = {canonical(PLACEHOLDER.sub('<>', s)) for s in spans
             if not re.search(r'\s', s) and ('/' in s or PATH_EXT.search(s)) and not s.startswith(('-', '"', "'"))}
    links, base = set(), os.path.dirname(path)
    for target in LINK.findall(CODE_SPAN.sub('', body)):
        if target.startswith('#') or target.startswith('mailto:'):
            continue
        if re.match(r'^[a-z][a-z0-9+.-]*://', target):
            links.add(target.split('#')[0]); continue
        rel = os.path.normpath(os.path.join(base, target.split('#')[0])).replace(os.sep, '/')
        links.add(rel)
    return {'headings': headings, 'tables': tables, 'fences': fences,
            'sha256': set(SHA256.findall(body)), 'build_ids': set(BUILD_ID.findall(body)) - set(),
            'versions': set(RUNTIME_VER.findall(body)) | set(APP_VER.findall(body)), 'paths': paths, 'links': links}


def _code(block: str) -> list:
    """A code block without its comments (# …, // …, /* … */, a trailing (…) note), with <placeholder> names and runs of
    blanks folded: translated comments and placeholder names are allowed, the code itself must be identical."""
    return [' '.join(PLACEHOLDER.sub('<>', COMMENT.sub('', line)).split()) for line in block.split('\n')]


def _levels(seq):
    return ','.join(f'h{n}:{seq.count(n)}' for n in sorted(set(seq)))


def _set_diff(name, a, b):
    out = []
    for item in sorted(a - b): out.append((name, f'only PL: {item}'))
    for item in sorted(b - a): out.append((name, f'only EN: {item}'))
    return out


def compare(pl: str, en: str) -> list:
    """[(check, detail)] for one pair."""
    a, b, out = parse(pl), parse(en), []
    if a['headings'] != b['headings']:
        out.append(('headings', f'PL {len(a["headings"])} [{_levels(a["headings"])}] vs EN {len(b["headings"])} [{_levels(b["headings"])}]'))
    if a['tables'] != b['tables']:
        out.append(('tables', f'PL {a["tables"]} vs EN {b["tables"]}'))
    if len(a['fences']) != len(b['fences']):
        out.append(('fences', f'PL {len(a["fences"])} vs EN {len(b["fences"])} code blocks'))
    else:
        for i, (x, y) in enumerate(zip(a['fences'], b['fences'])):
            if x != y and _code(x) != _code(y): out.append(('fences', f'code block {i + 1} differs'))
    out += _set_diff('sha256', a['sha256'], b['sha256'])
    out += _set_diff('build_ids', a['build_ids'] - a['sha256'], b['build_ids'] - b['sha256'])
    out += _set_diff('versions', a['versions'], b['versions'])
    out += _set_diff('paths', a['paths'], b['paths'])
    la = {canonical(x) for x in a['links']} - {pl}
    lb = {canonical(x) for x in b['links']} - {pl}
    out += _set_diff('links', la, lb)
    if en not in a['links']: out.append(('counterpart', f'PL does not link to {en}'))
    if pl not in b['links']: out.append(('counterpart', f'EN does not link to {pl}'))
    return out


def mismatches(only=None) -> list:
    """[(file, check, detail)] with file = the Polish path (or the existing one when a side is missing)."""
    out = []
    for pl, en in pairs():
        if only is not None and pl not in only and en not in only:
            continue
        if pl is None: out.append((en, 'missing', 'no Polish counterpart')); continue
        if en is None: out.append((pl, 'missing', 'no English counterpart')); continue
        out += [(pl, check, detail) for check, detail in compare(pl, en)]
    return out


def load_allow() -> list:
    if not ALLOW.exists(): return []
    entries = json.loads(ALLOW.read_text(encoding='utf-8'))
    for e in entries:
        if not all(isinstance(e.get(k), str) and e[k] for k in ('file', 'check', 'detail', 'reason')):
            raise ValueError(f'allowlist entry needs file, check, detail and a reason: {e}')
    return entries


def split(found: list, allow: list):
    keys = {(e['file'], e['check'], e['detail']) for e in allow}
    new = [m for m in found if m not in keys]
    allowed = [m for m in found if m in keys]
    stale = [e for e in allow if (e['file'], e['check'], e['detail']) not in set(found)]
    return new, allowed, stale


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('files', nargs='*')
    ap.add_argument('--all', action='store_true', help='also list allowlisted mismatches')
    ap.add_argument('--stale', action='store_true', help='list allowlist entries that match nothing')
    ap.add_argument('--json', action='store_true')
    args = ap.parse_args(argv)
    only = None
    if args.files:
        only = set()
        for f in args.files:
            rel = Path(f).resolve().relative_to(ROOT).as_posix(); only |= {rel, counterpart(rel)}
    found = mismatches(only)
    new, allowed, stale = split(found, load_allow())
    stale = [e for e in stale if (ROOT / e['file']).exists()]   # local-only documents (journals) are absent in a public clone
    if only is not None: stale = [e for e in stale if e['file'] in only]
    if args.json:
        print(json.dumps({'new': new, 'allowed': allowed, 'stale': stale}, ensure_ascii=False, indent=1)); return 1 if new else 0
    for f, c, d in new: print(f'{f}: {c}: {d}')
    if args.all:
        for f, c, d in allowed: print(f'{f}: {c}: {d} (allowed)')
    if args.stale:
        for e in stale: print(f'{e["file"]}: {e["check"]}: {e["detail"]} (stale allowlist entry)')
    n_pairs = sum(1 for p in pairs() if only is None or p[0] in only or p[1] in only)
    print(f'docs parity: {n_pairs} pairs, {len(new)} new mismatch(es), {len(allowed)} allowlisted, {len(stale)} stale', file=sys.stderr)
    return 1 if new or (args.stale and stale) else 0


if __name__ == '__main__':
    sys.exit(main())
