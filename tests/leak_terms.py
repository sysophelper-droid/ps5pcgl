# SPDX-License-Identifier: GPL-3.0-or-later
"""Personal terms that must not reach published files (.local/leak_terms.txt, never published; scripts/leak_scan.py).
Empty without the file: a fresh clone has no personal terms to check."""
from pathlib import Path

_FILE = Path(__file__).resolve().parent.parent / '.local/leak_terms.txt'


def leak_terms():
    if not _FILE.is_file(): return []
    return [t.strip().lower() for t in _FILE.read_text(encoding='utf-8').splitlines() if t.strip() and not t.startswith('#')]
