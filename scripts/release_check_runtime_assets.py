#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Release gate: the runtime assets the app pins are downloadable from GitHub, byte for byte (docs/RELEASE.md).

The app fetches the runtime zip and the prefix template zip from
  https://github.com/<RELEASE_FETCH_OWNER>/<RELEASE_FETCH_REPO>/releases/download/runtime-<RUNTIME_PIN_VERSION>/<asset>
and checks them against src/runtime_pin_data.h. A local `runtime_build.py publish` and the host tests (a fake GitHub serving
the local zips) cannot tell whether the release was uploaded at all, so before an app release is published this downloads
both assets over HTTPS (public release, no token, nothing sent but the GET) and compares size and SHA-256 with the pins.

  python3 scripts/release_check_runtime_assets.py              # exit 0 only when both assets match
  python3 scripts/release_check_runtime_assets.py --pin FILE   # another pin header (tests)

Standard library only; each download is streamed (never held in memory) and cut off at the pinned size + 1 byte.
"""

from __future__ import annotations

import argparse
import hashlib
import re
import sys
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PIN = ROOT / 'src/runtime_pin_data.h'
FETCH = ROOT / 'src/release_fetch.h'
CHUNK = 1 << 20
TIMEOUT_S = 60


def defines(path: Path) -> dict[str, str]:
    """#define NAME "text" | 123u | 123ull of a header, as text."""
    out = {}
    for m in re.finditer(r'^#define\s+(\w+)\s+(?:"([^"]*)"|(\d+)(?:ull|u)?)\s*$', path.read_text(), re.M):
        out[m[1]] = m[2] if m[2] is not None else m[3]
    return out


def assets(pin: Path, fetch: Path) -> list[tuple[str, str, int, str]]:
    """(name, url, size, sha256) of the runtime zip and the template zip the app pins."""
    p, f = defines(pin), defines(fetch)
    base = (f'https://github.com/{f["RELEASE_FETCH_OWNER"]}/{f["RELEASE_FETCH_REPO"]}/releases/download/'
            f'runtime-{p["RUNTIME_PIN_VERSION"]}/')
    out = []
    for key in ('RUNTIME_PIN_ZIP', 'RUNTIME_PIN_TEMPLATE_ZIP'):
        name, size, digest = p[key], int(p[key + '_SIZE']), p[key + '_SHA256']
        if not re.fullmatch(r'[A-Za-z0-9._-]+', name) or not re.fullmatch(r'[0-9a-f]{64}', digest) or size <= 0:
            raise SystemExit(f'{pin}: {key} is not a pinned asset')
        out.append((name, base + name, size, digest))
    return out


def check(url: str, size: int, digest: str) -> tuple[bool, str]:
    """Download url (redirects to GitHub's asset host followed) and compare; the body is never stored."""
    if not url.startswith('https://'):
        return False, 'not HTTPS'
    h, got = hashlib.sha256(), 0
    request = urllib.request.Request(url, headers={'User-Agent': 'release-check', 'Accept': 'application/octet-stream'})
    try:
        with urllib.request.urlopen(request, timeout=TIMEOUT_S) as r:
            if not r.geturl().startswith('https://'):
                return False, 'redirected off HTTPS'
            while True:
                chunk = r.read(min(CHUNK, size + 1 - got))
                if not chunk:
                    break
                got += len(chunk)
                h.update(chunk)
                if got > size:
                    return False, f'larger than the pinned {size} B'
    except OSError as e:   # urllib.error.URLError/HTTPError are OSErrors
        return False, f'download failed: {e}'
    if got != size:
        return False, f'{got} B, pinned {size} B'
    if h.hexdigest() != digest:
        return False, f'sha256 {h.hexdigest()}, pinned {digest}'
    return True, f'{size} B, sha256 {digest}'


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--pin', type=Path, default=PIN)
    ap.add_argument('--fetch', type=Path, default=FETCH)
    args = ap.parse_args(argv)
    ok = True
    for name, url, size, digest in assets(args.pin, args.fetch):
        good, why = check(url, size, digest)
        print(f'{"OK  " if good else "FAIL"} {name}: {why}')
        ok &= good
    print('runtime assets: ' + ('downloadable and equal to the pins' if ok else 'NOT ready - do not publish the app'))
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
