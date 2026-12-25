# SPDX-License-Identifier: GPL-3.0-or-later
"""Leak scan before a commit or push: nothing private reaches the public repository (docs/RELEASE.md).

Scans the files git would publish (tracked + untracked, minus .gitignore) for:
  private-ip   IPv4 literals in 10/8, 172.16/12 and 192.168/16 (documentation examples in ALLOW_IPS pass)
  home-path    /Users/<name>/ or /home/<name>/ (placeholder names in ALLOW_USERS pass)
  mac          MAC addresses written with ':' or '-'
  term         every line of .local/leak_terms.txt (case-insensitive substring; the list itself is never published)
  ignored      a published file that a private-path rule of .gitignore should cover (journals, research, CLAUDE.md)
  large        a published file over 8 MiB

  python3 scripts/leak_scan.py             # files git would add (git add -A --dry-run)
  python3 scripts/leak_scan.py --staged    # staged files only (pre-commit hook)
  python3 scripts/leak_scan.py --pushed    # files of the commits being pushed (pre-push hook)
  python3 scripts/leak_scan.py FILE ...    # only these files

Exit 1 when anything is found. Hooks: git config core.hooksPath .githooks. No dependencies beyond the standard library."""
import argparse
import ipaddress
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TERMS = ROOT / '.local/leak_terms.txt'
ALLOW_IPS = {'192.168.1.50',                              # the README's example console address
             '10.0.0.1', '10.0.0.7',                      # generic test addresses
             '10.0.0.0', '172.16.0.0', '192.168.0.0'}     # the private ranges themselves
ALLOW_USERS = {'manuel',   # upstream prospero-win's build path, public there
               'x', 'user', 'me', 'runner', 'USER', 'name', 'you', 'username', 'builder'}
PRIVATE_PATHS = ('CLAUDE.md', '.claude/', 'PROGRESS.', 'PLAN.', 'docs/research/', 'docs/en/research/', '.local/', 'logs/')
PRIVATE_NAMES = re.compile(r'^docs/(en/)?(NIGHT_PLAN_|MORNING_|BACKLOG|PLAN_|IMPLEMENTATION_LOG|RELEASE_PLAN)|_VERIFICATION\.md$')
IPV4 = re.compile(r'(?<![\d.])(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})(?![\d])(?!\.\d)')
HOME = re.compile(r'/(?:Users|home)/([A-Za-z0-9._-]+)/')
ALLOW_MACS = {'02-50-43-35-00-01',   # locally administered test address ("PC5") in fork patches
              '02:00:00:a1:b2:c3'}  # the documentation address of fork 0084's test vectors (docs/RUNTIME_33.md)
MAC = re.compile(r'(?<![0-9A-Fa-f:-])(?:[0-9A-Fa-f]{2}([:-]))(?:[0-9A-Fa-f]{2}\1){4}[0-9A-Fa-f]{2}(?![0-9A-Fa-f:-])')
LARGE = 8 << 20


def git(*args):
    return subprocess.run(['git', *args], cwd=ROOT, capture_output=True, text=True, check=True).stdout


def candidates(mode):
    if mode == 'staged':
        return [p for p in git('diff', '--cached', '--name-only', '--diff-filter=ACMR', '-z').split('\0') if p]
    if mode == 'pushed':
        # pre-push gives "<local ref> <local sha> <remote ref> <remote sha>" lines on stdin
        files = set()
        for line in sys.stdin.read().splitlines():
            parts = line.split()
            if len(parts) != 4 or set(parts[1]) == {'0'}: continue
            # a new remote branch: the whole tree; otherwise what changed since the remote's commit
            args = ['ls-tree', '-r', '--name-only', '-z', parts[1]] if set(parts[3]) == {'0'} \
                else ['diff', '--name-only', '--diff-filter=ACMR', '-z', parts[3] + '..' + parts[1]]
            files.update(p for p in git(*args).split('\0') if p)
        return sorted(files)
    # Read-only, including worktrees whose shared Git index cannot be locked.
    paths = git('ls-files', '--modified', '--others', '--exclude-standard', '-z')
    return sorted((set(paths.split('\0')) - {''}) | set(candidates('staged')))


def private_ip(text):
    try: ip = ipaddress.IPv4Address(text)
    except ValueError: return False
    if text in ALLOW_IPS or ip.is_loopback: return False
    return ip in ipaddress.IPv4Network('10.0.0.0/8') or ip in ipaddress.IPv4Network('172.16.0.0/12') or \
        ip in ipaddress.IPv4Network('192.168.0.0/16')


def scan(path, terms):
    found = []
    rel = path.replace('\\', '/')
    if rel.startswith(PRIVATE_PATHS) or PRIVATE_NAMES.search(rel): found.append((rel, 0, 'ignored', rel))
    if Path(rel).name in {"online.account", ".online.account.new", "online-session.txt", "online-session.next.txt", "online-launch.txt", "loginusers.vdf",
                           "steam-host.ready", "steam-host.ready.ask", "steam-host.ready.answer", "steam-host.ready.say"}:
        found.append((rel, 0, 'ignored', 'private Steam handoff'))
    full = ROOT / rel
    if not full.is_file(): return found
    if full.stat().st_size > LARGE: found.append((rel, 0, 'large', str(full.stat().st_size)))
    data = full.read_bytes()
    text = data.decode('utf-8', 'replace')
    lowered = text.lower()
    binary = b'\0' in data[:8192]
    for term in terms:
        start = lowered.find(term)
        if start >= 0: found.append((rel, lowered.count('\n', 0, start) + 1, 'term', term))
    if binary: return found
    for n, line in enumerate(text.splitlines(), 1):
        for m in IPV4.finditer(line):
            if private_ip(m.group(0)): found.append((rel, n, 'private-ip', m.group(0)))
        for m in HOME.finditer(line):
            if m.group(1) not in ALLOW_USERS: found.append((rel, n, 'home-path', m.group(0)))
        for m in MAC.finditer(line):
            if m.group(0) not in ALLOW_MACS: found.append((rel, n, 'mac', m.group(0)))
    return found


def main(argv):
    ap = argparse.ArgumentParser(description='Leak scan of the files git would publish.')
    g = ap.add_mutually_exclusive_group()
    g.add_argument('--staged', action='store_true')
    g.add_argument('--pushed', action='store_true')
    ap.add_argument('files', nargs='*')
    a = ap.parse_args(argv)
    terms = []
    if TERMS.is_file():
        terms = [t.strip().lower() for t in TERMS.read_text(encoding='utf-8').splitlines() if t.strip() and not t.startswith('#')]
    else:
        print('leak_scan: no .local/leak_terms.txt - personal terms are not checked', file=sys.stderr)
    files = a.files or candidates('staged' if a.staged else 'pushed' if a.pushed else 'all')
    found = [f for p in files for f in scan(p, terms)]
    for rel, line, rule, what in found: print(f'{rel}:{line}: {rule}: {what}')
    print(f'leak_scan: {len(files)} files, {len(found)} findings', file=sys.stderr)
    return 1 if found else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
