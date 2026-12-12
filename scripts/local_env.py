# SPDX-License-Identifier: GPL-3.0-or-later
"""Local machine settings for scripts: the environment first, then .local/console.env (KEY=VALUE lines, never published).

  PS5_HOST   the console's address        LOG_HOST   this computer's address (log host, legacy service)"""
import os
from pathlib import Path

FILE = Path(__file__).resolve().parent.parent / '.local/console.env'


def setting(name, fallback=None):
    if os.environ.get(name): return os.environ[name]
    if FILE.is_file():
        for line in FILE.read_text(encoding='utf-8').splitlines():
            key, sep, value = line.strip().partition('=')
            if sep and key.strip() == name and not key.startswith('#'): return value.strip()
    return fallback
