# SPDX-License-Identifier: GPL-3.0-or-later
"""Reconstruct selected files created by the exported BeamNG fork series."""
from pathlib import Path
import subprocess

PATCHES = Path(__file__).resolve().parents[1] / 'third_party/prospero-win/patches'


def replay_beamng(work, *paths):
    # 0144 edits the Wine patches themselves. Apply it before extracting C
    # from their hunks, and keep later releases out of these regressions.
    review, = PATCHES.glob('0144-*.patch')
    series = sorted(p for p in PATCHES.glob('*.patch') if p <= review)
    subprocess.run(['git', 'apply', '--whitespace=nowarn',
                    *['--include=' + path for path in paths], *series], cwd=work, check=True)
