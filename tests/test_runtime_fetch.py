"""Private runtime from a GitHub release (docs/NIGHT_PLAN_2026-12-13.md 1a): src/release_fetch.c (GET with GitHub's
redirects, resumable SHA-256 checked download, confined unzip), src/runtime_fetch.c (status, pinned download, staged
extract, verify, atomic install) and scripts/runtime_build.py publish (release folder without pw.bin, the app's pin).

Everything is local: a plain-HTTP fake server on 127.0.0.1 stands in for github.com and its asset CDN (the harness is
built with RELEASE_FETCH_TEST, which connects every host there without TLS), synthetic in-title packages and zips built
here. Harness under ASan/UBSan; the managed memory counter must return to 0."""
import hashlib
import json
import os
from pathlib import Path
import socket
import stat
import struct
import subprocess
import sys
import tempfile
import threading
import time
import zlib
import unittest
import zipfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(ROOT / "docker/runtime"))
import network_deps  # noqa: E402
import runtime_build as rb  # noqa: E402
import runtime_manifest as rm  # noqa: E402

SOURCES = ['release_fetch.c', 'runtime_fetch.c', 'runtime_prospero.c', 'app_paths.c', 'memory_budget.c', 'steam_transport.c',
           'steam_wire.c', 'net_platform.c', 'tls_platform.c', 'steam_inflate.c']
ENV = {**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1:print_stacktrace=1'}
E = dict(ARG=-1, NET=-2, HTTP=-3, REDIRECT=-4, SIZE=-5, DIGEST=-6, IO=-7, SPACE=-8, ZIP=-9, PATH=-10, LIMIT=-11, CANCELLED=-12,
         MANIFEST=-20, VERIFY=-21, PIN=-22, ROOT=-23)
OK, MISSING, CORRUPT, OTHER = 0, 1, 2, 3
STAGE = dict(CHECK=1, SPACE=2, DOWNLOAD=3, EXTRACT=4, VERIFY=5, COMMIT=6, CLEANUP=7, DONE=8)
FORK = json.loads(rb.PW_LOCK.read_text())["fork"]
VERSION = FORK["runtime_version"]        # runtime_fetch_run accepts only the current private pin
MANIFEST = "ps5pcgl-runtime.json"        # RUNTIME_MANIFEST_NAME of the new family (docs/REBRAND.md)
OLD = "0.2.0-ps5steam.36"                # the published release before it, old names (rollback, .kept-pw-)
GBE = "release-2026_09_27"
ASSET = f"/sysophelper-droid/ps5pcgl/releases/download/runtime-{VERSION}/ps5pcgl-runtime-{VERSION}.zip"
CDN = "/github-production-release-asset/1/runtime.zip?sig=x"
TEMPLATE_ASSET = f"/sysophelper-droid/ps5pcgl/releases/download/runtime-{VERSION}/ps5pcgl-template-{VERSION}.zip"
TEMPLATE_CDN = "/github-production-release-asset/1/template.zip?sig=y"
TEMPLATE = f"runtime/template/{VERSION}"     # under the runtime root: APP_PATH_TEMPLATE of the version


def sha(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def blob(n: int, seed: str) -> bytes:
    out, i = b"", 0
    while len(out) < n:
        out += hashlib.sha256(f"{seed}{i}".encode()).digest(); i += 1
    return out[:n]


class FakeGitHub:
    """Plain HTTP/1.1 server. routes: path -> dict(kind='redirect', to=URL) | dict(kind='data', body=bytes, ...).
    data options: chunked, ignore_range, cut (close after that many body bytes, while cuts > 0), status."""
    def __init__(self):
        self.routes, self.requests, self.agents, self.lock, self.stop = {}, [], [], threading.Lock(), False
        self.sock = socket.socket(); self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(('127.0.0.1', 0)); self.sock.listen(16); self.sock.settimeout(0.1)
        self.port = self.sock.getsockname()[1]; self.errors = []
        self.thread = threading.Thread(target=self.accept, daemon=True); self.thread.start()

    def accept(self):
        while not self.stop:
            try: conn, _ = self.sock.accept()
            except socket.timeout: continue
            except OSError: return
            threading.Thread(target=self.serve, args=(conn,), daemon=True).start()

    def serve(self, conn):
        try:
            with conn:
                conn.settimeout(5); data = b''
                while b'\r\n\r\n' not in data:
                    part = conn.recv(4096)
                    if not part: return
                    data += part
                head = data.split(b'\r\n\r\n')[0].decode()
                line, *fields = head.split('\r\n')
                path = line.split(' ')[1]
                headers = {k.lower(): v.strip() for k, v in (f.split(':', 1) for f in fields)}
                with self.lock: self.requests.append((path, headers.get('host'), headers.get('range'))); self.agents.append((headers.get('user-agent'), headers.get('accept')))
                route = self.routes.get(path)
                if route is None:
                    conn.sendall(b'HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n'); return
                if route.get('script'):                              # per-request overrides, in order
                    route = {**route, **route['script'].pop(0)}
                if route.get('interim'):
                    conn.sendall(b'HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 103 Early Hints\r\nLink: </x>\r\n\r\n')
                if route.get('slow_head'):
                    conn.sendall(b'HTTP/1.1 200 OK\r\n'); time.sleep(route['slow_head']); conn.sendall(b'Content-Length: 0\r\n\r\n'); return
                if route.get('raw') is not None:
                    conn.sendall(route['raw']); return
                if route['kind'] == 'redirect':
                    conn.sendall(f"HTTP/1.1 {route.get('status', 302)} Found\r\nLocation: {route['to']}\r\nContent-Length: 0\r\n\r\n".encode()); return
                body, start = route['body'], 0
                rng = headers.get('range')
                if route.get('status'):
                    conn.sendall(f"HTTP/1.1 {route['status']} X\r\nContent-Length: 0\r\n\r\n".encode()); return
                if rng and not route.get('ignore_range'):
                    start = int(rng.split('=')[1].rstrip('-'))
                    if start >= len(body):
                        conn.sendall(f"HTTP/1.1 416 Range Not Satisfiable\r\nContent-Range: bytes */{len(body)}\r\nContent-Length: 0\r\n\r\n".encode()); return
                    head = f"HTTP/1.1 206 Partial Content\r\nContent-Range: bytes {start}-{len(body) - 1}/{len(body)}\r\n"
                else:
                    head = "HTTP/1.1 200 OK\r\n"
                piece = body[start:]
                if route.get('short') and rng:                       # a 206 for less than the rest (legal, rare)
                    piece = piece[:route['short']]
                    head = f"HTTP/1.1 206 Partial Content\r\nContent-Range: bytes {start}-{start + len(piece) - 1}/{len(body)}\r\n"
                if route.get('chunked'):
                    out = b''.join(b'%x\r\n' % len(piece[i:i + 7000]) + piece[i:i + 7000] + b'\r\n' for i in range(0, len(piece), 7000)) + b'0\r\n\r\n'
                    conn.sendall((head + "Transfer-Encoding: chunked\r\n\r\n").encode() + out); return
                conn.sendall((head + ("" if route.get('close') else f"Content-Length: {route.get('claim', len(piece))}\r\n") + "\r\n").encode())
                if route.get('cuts', 0) > 0:
                    self.routes[path]['cuts'] = route['cuts'] - 1; conn.sendall(piece[:route['cut']]); return
                if route.get('trickle'):                             # a few bytes now and then
                    for i in range(0, len(piece), 200):
                        conn.sendall(piece[i:i + 200]); time.sleep(route['trickle'])
                    return
                if route.get('close'):                               # no length: the body ends with the connection
                    conn.sendall(piece); return
                conn.sendall(piece)
        except OSError:
            pass
        except Exception as e:   # noqa: BLE001
            self.errors.append(e)

    def close(self):
        self.stop = True; self.thread.join(3); self.sock.close()
        assert not self.errors, self.errors


def synthetic_package(folder: Path, *, pw_bin=b'\x7fELF host', extra=None, bad_pw_entry=False, version=VERSION) -> Path:
    """An in-title package as runtime_build.py package --in-title lays it out, small (names of the version's family)."""
    VERSION, MANIFEST = version, rm.manifest_name(version)  # noqa: N806 - the module's names, per version
    host = f"pw-{VERSION}"
    files = {"pw.bin": (pw_bin, True), "SOURCES.txt": (b"prospero-win commit 0\n", False),
             "win/wine/lib/wine/x86_64-unix/ntdll.prx": (blob(70000, 'ntdll'), True),
             "win/wine/lib/wine/x86_64-windows/kernel32.dll": (blob(300000, 'k32'), False),
             "win/wine/share/wine/fonts/empty.ttf": (b"", False),
             "Program Files (x86)/a b.txt": (b"x" * 5000, False)}
    files.update(extra or {})
    stage = folder / "stage"; members = []
    for rel, (data, ex) in files.items():
        p = stage / host / rel; p.parent.mkdir(parents=True, exist_ok=True); p.write_bytes(data)
        members.append((f"{host}/{rel}", p, 0o755 if ex else 0o644))
    entries = [{"exec": ex, "path": rel, "sha256": sha(data if not (bad_pw_entry and rel == "pw.bin") else b"other"), "size": len(data)}
               for rel, (data, ex) in sorted(files.items())]
    doc = rm.document(VERSION, entries, capabilities=["return", "exit"], extra={
        "kind": "prospero-win", "title_id": "PPSA99587", "layout": "in-title", "host": "pw.bin", "base": "v0.2.0",
        "patches": [{"file": "0001-x.patch", "sha256": "0" * 64}], "template": VERSION, "gbe": GBE})
    manifest = stage / host / MANIFEST; manifest.write_text(rm.dumps(doc))
    members.append((f"{host}/{MANIFEST}", manifest, 0o644))
    gbe_files = {"steam_api64.dll": blob(9000, 'api'), "LICENSE": b"lgpl"}
    gbe_doc = {"format": "ps5steam-runtime/1", "version": GBE, "kind": "gbe", "files": [
        {"exec": False, "path": k, "sha256": sha(v), "size": len(v)} for k, v in sorted(gbe_files.items())]}
    for k, v in gbe_files.items():
        p = stage / "runtime/gbe" / GBE / k; p.parent.mkdir(parents=True, exist_ok=True); p.write_bytes(v)
        members.append((f"runtime/gbe/{GBE}/{k}", p, 0o644))
    gj = stage / "runtime/gbe" / GBE / "gbe.json"; gj.write_text(json.dumps(gbe_doc, indent=2) + "\n")
    members.append((f"runtime/gbe/{GBE}/gbe.json", gj, 0o644))
    package = folder / "package"; package.mkdir(parents=True, exist_ok=True)
    name = f"ps5pcgl-runtime-{VERSION}.zip"   # the repository's asset prefix, also of the published .36
    digest = rm.write_zip(package / name, members)
    (package / "package.json").write_text(json.dumps({
        "format": "ps5steam-runtime-package/1", "version": VERSION, "zip": name, "zip_sha256": digest,
        "zip_root": "/data/ps5pcgamelauncher-runtime", "layout": "in-title", "host_dir": host,
        "gbe": {"tag": GBE, "dir": f"runtime/gbe/{GBE}"}}))
    return package


def synthetic_template(folder: Path, *, extra_member=None, version=VERSION) -> Path:
    """A prefix template zip as runtime_build.py template lays it out (<family>/runtime/template/<version>/, template.json
    listing every file), small."""
    base = f"{rm.zip_root(version)}runtime/template/{version}/"
    files = {"dosdevices/.pw-symlinks": b"c: ../drive_c\nz: /\n", "system.reg": b"WINE REGISTRY Version 2\n" + blob(4000, 'sys'),
             "user.reg": b"WINE REGISTRY Version 2\n", "userdef.reg": b"WINE REGISTRY Version 2\n",
             "drive_c/windows/system32/kernel32.dll": blob(60000, 'tk32'), "drive_c/windows/win.ini": b"[windows]\n",
             "drive_c/Program Files (x86)/Common Files/a b.dll": blob(3000, 'ab'),
             "drive_c/users/prospero/Documents/.ps5steam-keep": b""}
    stage = folder / "tstage"; members = []
    for rel, data in files.items():
        p = stage / base / rel; p.parent.mkdir(parents=True, exist_ok=True); p.write_bytes(data)
        members.append((base + rel, p, 0o644))
    entries = [{"exec": False, "path": rel, "sha256": sha(data), "size": len(data)} for rel, data in sorted(files.items())]
    doc = rm.document(version, entries, dirs=["drive_c/ProgramData", "drive_c/users/Public"],
                      extra={"kind": "wine-prefix-template", "windows_user": "prospero", "bytes": sum(map(len, files.values()))})
    manifest = stage / base / "template.json"; manifest.write_text(rm.dumps(doc))
    members.append((base + "template.json", manifest, 0o644))
    if extra_member:
        p = stage / "extra"; p.write_bytes(b"x"); members.append((extra_member, p, 0o644))
    out = folder / rm.template_zip_name(version); folder.mkdir(parents=True, exist_ok=True)
    rm.write_zip(out, members)
    return out


def publish(package: Path, out: Path, pin=None, template=None) -> dict:
    return rb.publish_release(package, out, LOCK, pin, template or synthetic_template(package.parent / "template"))


def compile_harness(exe: Path, *defines: str) -> Path:
    source, archive = network_deps.build(host=True)
    subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                    '-fno-sanitize-recover=undefined', '-DRELEASE_FETCH_TEST=1', '-DRUNTIME_FETCH_TEST=1', '-DAPP_PATHS_TEST=1',
                    *defines, '-I', str(ROOT / 'src'), '-I', str(source / 'include'), '-DMBEDTLS_CONFIG_FILE="tls_config.h"',
                    str(ROOT / 'tests/runtime_fetch_harness.c'), *[str(ROOT / 'src' / f) for f in SOURCES], str(archive),
                    '-o', str(exe)], check=True)
    return exe


LOCK = {"repository": "https://github.com/mpereiraesaa/prospero-win", "license": "LGPL-2.1-or-later", "tag": "v0.2.0",
        "revision": "644e32e", "release": {"url": "https://example.invalid/r.zip", "sha256": "1" * 64},
        "wine_ps5": {"upstream_root": "/home/user/private", "wine_series": {"patches": 3, "sha256": "2" * 64},
                     "freetype": {"version": "2.13.3", "url": "https://example.invalid/ft.tar.xz", "sha256": "3" * 64}},
        "components": {"dxvk": {"version": "2.6", "repository": "https://example.invalid/dxvk.git", "commit": "abc", "license": "Zlib",
                                "built_by": "/Users/user/build"}}}


class RuntimeFetchTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); work = Path(cls.tmp.name)
        cls.exe = compile_harness(work / 'runtime_fetch_asan')
        # One published synthetic release shared by the fetch tests.
        cls.release = publish(synthetic_package(work / 'pkg'), work / 'release', work / 'pin.h')
        cls.release_dir = work / 'release' / f"runtime-{VERSION}"
        cls.zip_bytes = (cls.release_dir / cls.release['zip']).read_bytes()
        cls.template_bytes = (cls.release_dir / cls.release['template_zip']).read_bytes()

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.work = Path(tempfile.mkdtemp(dir=self.tmp.name)); self.servers = []

    def tearDown(self):
        for s in self.servers: s.close()

    def server(self):
        s = FakeGitHub(); self.servers.append(s); return s

    def run_h(self, *args, env=None):
        r = subprocess.run([str(self.exe), *map(str, args)], capture_output=True, text=True, env={**ENV, **(env or {})}, timeout=120)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr[-6000:])
        lines = [json.loads(x) for x in r.stdout.splitlines()]
        self.assertEqual(lines[-1], {'memory_current': 0})
        return lines[0]

    # ---- release_fetch_get / download ----------------------------------------------------------
    def asset_server(self, body, template=None, **opts):
        s = self.server()
        s.routes[ASSET] = dict(kind='redirect', to=f"https://release-assets.githubusercontent.com{CDN}")
        s.routes[CDN] = dict(kind='data', body=body, **opts)
        if template is not None:
            s.routes[TEMPLATE_ASSET] = dict(kind='redirect', to=f"https://release-assets.githubusercontent.com{TEMPLATE_CDN}")
            s.routes[TEMPLATE_CDN] = dict(kind='data', body=template)
        return s

    def download(self, s, body_sha, size, dest=None, host='github.com', path=ASSET, env=None):
        dest = dest or self.work / 'asset.zip'
        return self.run_h('download', '127.0.0.1', s.port, host, path, dest, size, body_sha, env=env), dest

    def test_download_follows_github_redirects_and_verifies(self):
        body = blob(700000, 'a'); s = self.asset_server(body)
        r, dest = self.download(s, sha(body), len(body))
        self.assertEqual((r['rc'], r['status']), (0, 200)); self.assertEqual(dest.read_bytes(), body)
        self.assertFalse(Path(str(dest) + '.part').exists())
        self.assertEqual([(p, h) for p, h, _ in s.requests], [(ASSET, 'github.com'), (CDN, 'release-assets.githubusercontent.com')])
        self.assertEqual((r['last_done'], r['last_total']), (len(body), len(body))); self.assertGreater(r['progress_calls'], 1)
        # Already complete: checked again, no request.
        n = len(s.requests); r, _ = self.download(s, sha(body), len(body))
        self.assertEqual(r['rc'], 0); self.assertEqual(len(s.requests), n)

    def test_redirects_only_to_github_hosts(self):
        body = blob(1000, 'r')
        for target in ("https://evil.example.com/x", "http://objects.githubusercontent.com/x", "https://githubusercontent.com.evil.io/x",
                       "https://github.com:8443/x", "//objects.githubusercontent.com/x", "ftp://github.com/x",
                       "https://evil.githubusercontent.com/x", "https://gist.github.com/x"):
            s = self.server(); s.routes[ASSET] = dict(kind='redirect', to=target); s.routes['/x'] = dict(kind='data', body=body)
            r, dest = self.download(s, sha(body), len(body))
            self.assertEqual(r['rc'], E['REDIRECT'], target); self.assertFalse(dest.exists())
            self.assertEqual(len(s.requests), 1, target)
        # A redirect loop stops after RELEASE_FETCH_MAX_REDIRECTS hops.
        s = self.server(); s.routes[ASSET] = dict(kind='redirect', to=f"https://objects.githubusercontent.com{ASSET}", status=301)
        r, _ = self.download(s, sha(body), len(body))
        self.assertEqual(r['rc'], E['REDIRECT']); self.assertEqual(len(s.requests), 6)
        # A relative Location stays on the host; the first host must be GitHub's.
        s = self.server(); s.routes[ASSET] = dict(kind='redirect', to='/y?a=1'); s.routes['/y?a=1'] = dict(kind='data', body=body)
        r, _ = self.download(s, sha(body), len(body), dest=self.work / 'rel.bin')
        self.assertEqual(r['rc'], 0); self.assertEqual(s.requests[1][1], 'github.com')
        r, _ = self.download(s, sha(body), len(body), host='example.com')
        self.assertEqual(r['rc'], E['ARG'])

    def test_resume_with_range_and_restart_when_range_is_ignored(self):
        body = blob(500000, 'resume'); s = self.asset_server(body)
        dest = self.work / 'r.zip'; Path(str(dest) + '.part').write_bytes(body[:123457])
        r, _ = self.download(s, sha(body), len(body), dest=dest)
        self.assertEqual(r['rc'], 0); self.assertEqual(dest.read_bytes(), body)
        self.assertEqual(s.requests[-1][2], 'bytes=123457-')
        # Server ignores Range (200): the part starts over.
        s = self.asset_server(body, ignore_range=True)
        dest = self.work / 'r2.zip'; Path(str(dest) + '.part').write_bytes(b'garbage' * 100)
        r, _ = self.download(s, sha(body), len(body), dest=dest)
        self.assertEqual(r['rc'], 0); self.assertEqual(dest.read_bytes(), body)
        # A part already whole is only checked; one larger than expected starts over.
        s = self.asset_server(body)
        dest = self.work / 'r3.zip'; Path(str(dest) + '.part').write_bytes(body)
        r, _ = self.download(s, sha(body), len(body), dest=dest)
        self.assertEqual(r['rc'], 0); self.assertEqual(s.requests, [])
        dest = self.work / 'r4.zip'; Path(str(dest) + '.part').write_bytes(body + b'tail')
        r, _ = self.download(s, sha(body), len(body), dest=dest)
        self.assertEqual(r['rc'], 0); self.assertEqual(dest.read_bytes(), body)

    def test_truncated_transfer_is_resumed_and_a_dead_server_keeps_the_part(self):
        body = blob(600000, 'cut'); s = self.asset_server(body, cut=200000, cuts=2)
        r, dest = self.download(s, sha(body), len(body))
        self.assertEqual(r['rc'], 0); self.assertEqual(dest.read_bytes(), body)
        self.assertEqual([x[2] for x in s.requests if x[0] == CDN], [None, 'bytes=200000-', 'bytes=400000-'])
        s = self.asset_server(body, cut=1000, cuts=100)
        r, dest = self.download(s, sha(body), len(body), dest=self.work / 'dead.zip')
        self.assertEqual(r['rc'], E['NET']); self.assertFalse(dest.exists())
        self.assertEqual(Path(str(dest) + '.part').stat().st_size, 4000)

    def test_wrong_digest_size_status_and_chunked(self):
        body = blob(300000, 'd'); s = self.asset_server(body)
        r, dest = self.download(s, sha(b'other'), len(body))
        self.assertEqual(r['rc'], E['DIGEST']); self.assertFalse(dest.exists()); self.assertFalse(Path(str(dest) + '.part').exists())
        r, dest = self.download(s, sha(body), len(body) + 1, dest=self.work / 's.zip')
        self.assertEqual(r['rc'], E['SIZE']); self.assertFalse(dest.exists())
        s = self.asset_server(body, claim=len(body) + 10)          # announced longer than sent: closed early -> resumed, then 416
        r, dest = self.download(s, sha(body), 0, dest=self.work / 'claim.zip')
        self.assertNotEqual(r['rc'], 0); self.assertFalse(dest.exists())
        s = self.asset_server(body, status=403)
        r, dest = self.download(s, sha(body), len(body), dest=self.work / 'f.zip')
        self.assertEqual((r['rc'], r['status']), (E['HTTP'], 403))
        s = self.asset_server(body, chunked=True)
        r, dest = self.download(s, sha(body), 0, dest=self.work / 'c.zip')
        self.assertEqual(r['rc'], 0); self.assertEqual(dest.read_bytes(), body)
        r, _ = self.download(s, 'A' * 64, len(body), dest=self.work / 'u.zip')
        self.assertEqual(r['rc'], E['ARG'])

    def test_cancel_and_space(self):
        body = blob(3 * 1024 * 1024, 'cancel'); s = self.asset_server(body)
        r, dest = self.download(s, sha(body), len(body), env={'RF_CANCEL_AFTER': str(1024 * 1024)})
        self.assertEqual(r['rc'], E['CANCELLED']); self.assertFalse(dest.exists())
        kept = Path(str(dest) + '.part').stat().st_size; self.assertGreater(kept, 0); self.assertLess(kept, len(body))
        r, _ = self.download(s, sha(body), len(body))
        self.assertEqual(r['rc'], 0); self.assertEqual(s.requests[-1][2], f'bytes={kept}-')
        r, _ = self.download(s, sha(body), len(body), dest=self.work / 'sp.zip', env={'RF_FREE_BYTES': '1000'})
        self.assertEqual(r['rc'], E['SPACE'])
        self.assertEqual(self.run_h('space', str(self.work), 1, env={'RF_FREE_BYTES': str(64 << 20)})['rc'], 0)

    def test_416_restarts_from_zero_once(self):
        body = blob(200000, 'r416'); s = self.asset_server(body)
        dest = self.work / 'o.zip'; part = Path(str(dest) + '.part'); part.write_bytes(blob(len(body) + 5, 'longer'))
        r, _ = self.download(s, sha(body), 0, dest=dest)                 # size unknown: the server's 416 says the part is too long
        self.assertEqual((r['rc'], r['status']), (0, 200)); self.assertEqual(dest.read_bytes(), body); self.assertFalse(part.exists())
        self.assertEqual([x[2] for x in s.requests if x[0] == CDN], [f'bytes={len(body) + 5}-', None])
        # Always 416 (the restart happens once): the status reaches the caller.
        s = self.server(); s.routes[ASSET] = dict(kind='data', body=b'', status=416)
        dest = self.work / 'o2.zip'; Path(str(dest) + '.part').write_bytes(b'abc')
        r, _ = self.download(s, sha(body), 0, dest=dest)
        self.assertEqual((r['rc'], r['status']), (E['HTTP'], 416))

    def test_garbage_part_is_downloaded_again_once(self):
        body = blob(300000, 'garbage'); s = self.asset_server(body)
        dest = self.work / 'g.zip'; part = Path(str(dest) + '.part'); part.write_bytes(blob(len(body), 'wrong'))
        r, _ = self.download(s, sha(body), len(body), dest=dest)          # whole size, wrong bytes (power cut on UFS)
        self.assertEqual(r['rc'], 0); self.assertEqual(dest.read_bytes(), body); self.assertFalse(part.exists())
        self.assertEqual([x[2] for x in s.requests if x[0] == CDN], [None])
        dest = self.work / 'g2.zip'; Path(str(dest) + '.part').write_bytes(blob(1000, 'wrong'))
        r, _ = self.download(s, sha(body), len(body), dest=dest)          # wrong prefix, resumed: retried from zero
        self.assertEqual(r['rc'], 0); self.assertEqual(dest.read_bytes(), body)
        r, _ = self.download(s, sha(b'x'), len(body), dest=self.work / 'g3.zip')   # a fresh download that fails: no retry
        self.assertEqual(r['rc'], E['DIGEST'])

    def test_resume_after_a_drop_into_chunked_close_and_short_bodies(self):
        body = blob(400000, 'mix')
        for name, second in (('chunked', {'chunked': True}), ('close', {'close': True}), ('short', {'short': 50000})):
            s = self.asset_server(body, script=[{'cut': 100000, 'cuts': 1}, second])
            r, dest = self.download(s, sha(body), 0, dest=self.work / f'{name}.zip')
            self.assertEqual(r['rc'], 0, name); self.assertEqual(dest.read_bytes(), body, name)
            self.assertEqual([x[2] for x in s.requests if x[0] == CDN][1], 'bytes=100000-', name)
        s = self.asset_server(body, short=1000, script=[{'cut': 100000, 'cuts': 1}])
        r, dest = self.download(s, sha(body), len(body), dest=self.work / 'shorts.zip')
        self.assertEqual(r['rc'], E['NET']); self.assertTrue(Path(str(dest) + '.part').exists())   # kept for a resume

    def test_interim_responses_fragments_and_strict_chunk_sizes(self):
        body = blob(5000, 'i'); s = self.server()
        s.routes[ASSET] = dict(kind='redirect', to='https://objects.githubusercontent.com/z#frag', interim=True)
        s.routes['/z'] = dict(kind='data', body=body, interim=True)
        r, dest = self.download(s, sha(body), len(body))
        self.assertEqual(r['rc'], 0); self.assertEqual(s.requests[1][0], '/z')
        for bad in (b'0x5', b' 5', b'+5', b'5 ', b'-5', b''):
            s = self.server()
            s.routes['/c'] = dict(kind='data', body=b'', raw=b'HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n' + bad + b'\r\nhello\r\n0\r\n\r\n')
            r = self.run_h('get', '127.0.0.1', s.port, 'api.github.com', '/c', 4096)
            self.assertEqual(r['rc'], E['HTTP'], bad)
        s = self.server(); s.routes['/c'] = dict(kind='data', body=b'', raw=b'HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5;x=y\r\nhello\r\n0\r\n\r\n')
        self.assertEqual(self.run_h('get', '127.0.0.1', s.port, 'api.github.com', '/c', 4096)['length'], 5)

    def test_slow_head_and_trickle_end_with_net_and_keep_the_part(self):
        body = blob(200000, 'slow'); timing = {'RF_TIMING': '500,600,65536'}
        s = self.asset_server(body, slow_head=1.5)
        r, dest = self.download(s, sha(body), len(body), env=timing)
        self.assertEqual(r['rc'], E['NET'])
        s = self.asset_server(body, trickle=0.1)
        r, dest = self.download(s, sha(body), len(body), dest=self.work / 'tr.zip', env=timing)
        self.assertEqual(r['rc'], E['NET']); part = Path(str(dest) + '.part')
        self.assertTrue(part.exists()); self.assertGreater(part.stat().st_size, 0)

    def test_hard_linked_part_is_never_written_through(self):
        body = blob(100000, 'link'); s = self.asset_server(body)
        other = self.work / 'precious'; other.write_bytes(b'keep me' * 10)
        dest = self.work / 'h.zip'; os.link(other, str(dest) + '.part')
        r, _ = self.download(s, sha(body), len(body), dest=dest)
        self.assertEqual(r['rc'], 0); self.assertEqual(dest.read_bytes(), body); self.assertEqual(other.read_bytes(), b'keep me' * 10)

    def test_small_get(self):
        s = self.server(); doc = json.dumps({"tag_name": "v1"}).encode()
        s.routes['/repos/sysophelper-droid/ps5pcgl/releases/latest'] = dict(kind='data', body=doc)
        r = self.run_h('get', '127.0.0.1', s.port, 'api.github.com', '/repos/sysophelper-droid/ps5pcgl/releases/latest', 4096)
        self.assertEqual((r['rc'], r['status'], r['length'], r['sha256']), (0, 200, len(doc), sha(doc)))
        r = self.run_h('get', '127.0.0.1', s.port, 'api.github.com', '/repos/sysophelper-droid/ps5pcgl/releases/latest', 10)
        self.assertEqual(r['rc'], E['SIZE'])
        r = self.run_h('get', '127.0.0.1', s.port, 'api.github.com', '/missing', 4096)
        self.assertEqual((r['rc'], r['status']), (E['HTTP'], 404))
        s.routes['/rate'] = dict(kind='data', body=b'', status=403)          # rate limit: the status reaches the caller
        r = self.run_h('get', '127.0.0.1', s.port, 'api.github.com', '/rate', 4096)
        self.assertEqual((r['rc'], r['status']), (E['HTTP'], 403))
        self.assertEqual(s.requests[0][1], 'api.github.com')
        self.assertEqual(set(s.agents), {('ps5pcgl', 'application/vnd.github+json')})
        r = self.run_h('get', '127.0.0.1', s.port, 'example.org', '/x', 4096)
        self.assertEqual(r['rc'], E['ARG'])

    # ---- release_fetch_unzip ------------------------------------------------------------------------
    def make_zip(self, entries, name='t.zip', zip64=False):
        """entries: (name, data, mode or None, compress)"""
        path = self.work / name
        with zipfile.ZipFile(path, 'w') as z:
            for n, data, mode, comp in entries:
                info = zipfile.ZipInfo(n, (1980, 1, 1, 0, 0, 0)); info.create_system = 3
                info.external_attr = (mode if mode is not None else stat.S_IFREG | 0o644) << 16
                info.compress_type = zipfile.ZIP_DEFLATED if comp else zipfile.ZIP_STORED
                with z.open(info, 'w', force_zip64=zip64) as w: w.write(data)
        return path

    def unzip(self, path, dest=None, total=1 << 30, entries=1000, env=None):
        dest = dest or self.work / 'out'
        return self.run_h('unzip', path, dest, total, entries, env=env), dest

    def test_unzip_stored_deflate_zip64_dirs_and_modes(self):
        big = blob(400000, 'z')
        for zip64 in (False, True):
            p = self.make_zip([('a/b/c.bin', big, None, True), ('a/run.prx', b'exe', stat.S_IFREG | 0o755, False),
                               ('empty', b'', None, True), ('d/', b'', stat.S_IFDIR | 0o755, False), ('a/z.txt', b'z' * 100000, None, False)],
                              name=f'ok{zip64}.zip', zip64=zip64)
            r, out = self.unzip(p, self.work / f'out{zip64}')
            self.assertEqual((r['rc'], r['files']), (0, 4)); self.assertEqual(r['last_done'], len(big) + 3 + 100000)
            self.assertEqual((out / 'a/b/c.bin').read_bytes(), big); self.assertEqual((out / 'empty').read_bytes(), b'')
            self.assertTrue((out / 'd').is_dir())
            self.assertEqual(stat.S_IMODE((out / 'a/run.prx').stat().st_mode), 0o755)
            self.assertEqual(stat.S_IMODE((out / 'a/z.txt').stat().st_mode), 0o644)

    def test_unzip_refuses_escapes_links_and_limits(self):
        cases = [('../evil', E['PATH']), ('/abs', E['PATH']), ('a\\b', E['PATH']), ('a/../../x', E['PATH']), ('a//b', E['PATH']),
                 ('./a', E['PATH']), ('c:x', E['PATH']), ('a/\x01', E['PATH'])]
        for i, (name, want) in enumerate(cases):
            p = self.make_zip([('ok.txt', b'1', None, False), (name, b'evil', None, False)], name=f'bad{i}.zip')
            r, out = self.unzip(p, self.work / f'bad{i}')
            self.assertEqual(r['rc'], want, name); self.assertFalse(out.exists(), name)   # checked before anything is written
            self.assertFalse((self.work / 'evil').exists())
        p = self.make_zip([('link', b'/etc/passwd', stat.S_IFLNK | 0o777, False)], name='link.zip')
        self.assertEqual(self.unzip(p, self.work / 'l')[0]['rc'], E['PATH'])
        p = self.make_zip([('fifo', b'', stat.S_IFIFO | 0o644, False)], name='fifo.zip')
        self.assertEqual(self.unzip(p, self.work / 'f')[0]['rc'], E['PATH'])
        p = self.make_zip([(f'f{i}', b'x', None, False) for i in range(20)], name='many.zip')
        self.assertEqual(self.unzip(p, self.work / 'm', entries=19)[0]['rc'], E['LIMIT'])
        self.assertEqual(self.unzip(p, self.work / 'm2', entries=20)[0]['rc'], 0)
        self.assertEqual(self.unzip(p, self.work / 'm3', total=19)[0]['rc'], E['LIMIT'])
        # A planted link inside the destination is not followed (O_EXCL), nor a duplicate name overwritten.
        dest = self.work / 'planted'; dest.mkdir(); os.symlink(self.work / 'target', dest / 'x')
        p = self.make_zip([('x', b'data', None, False)], name='planted.zip')
        self.assertEqual(self.unzip(p, dest)[0]['rc'], E['PATH']); self.assertFalse((self.work / 'target').exists())
        dest = self.work / 'pdir'; dest.mkdir(); os.symlink(self.work, dest / 'sub')
        p = self.make_zip([('sub/y', b'data', None, False)], name='pdir.zip')
        self.assertEqual(self.unzip(p, dest)[0]['rc'], E['PATH']); self.assertFalse((self.work / 'y').exists())
        with self.assertWarns(UserWarning):
            p = self.make_zip([('dup', b'1', None, False), ('dup', b'2', None, False)], name='dup.zip')
        self.assertEqual(self.unzip(p, self.work / 'dup')[0]['rc'], E['PATH'])

    def test_unzip_refuses_damage(self):
        data = blob(50000, 'crc')
        p = self.make_zip([('a', data, None, False)], name='crc.zip'); raw = bytearray(p.read_bytes())
        raw[30 + 1 + 100] ^= 0xff; p.write_bytes(raw)
        self.assertEqual(self.unzip(p, self.work / 'crc')[0]['rc'], E['ZIP'])
        p = self.make_zip([('a', data, None, True)], name='def.zip'); raw = bytearray(p.read_bytes())
        raw[30 + 1 + 50] ^= 0x55; p.write_bytes(raw)
        self.assertEqual(self.unzip(p, self.work / 'def')[0]['rc'], E['ZIP'])
        p = self.make_zip([('a', data, None, True)], name='trunc.zip'); p.write_bytes(p.read_bytes()[:-30])
        self.assertEqual(self.unzip(p, self.work / 'trunc')[0]['rc'], E['ZIP'])
        (self.work / 'junk.zip').write_bytes(b'PK' + blob(5000, 'junk'))
        self.assertEqual(self.unzip(self.work / 'junk.zip', self.work / 'junk')[0]['rc'], E['ZIP'])
        # Two central entries pointing at one local record (overlap): refused.
        p = self.make_zip([('a', b'x' * 10, None, False), ('b', b'y' * 10, None, False)], name='ov.zip'); raw = bytearray(p.read_bytes())
        cd = raw.find(b'PK\x01\x02', raw.find(b'PK\x01\x02') + 4)
        struct.pack_into('<I', raw, cd + 42, 0); p.write_bytes(raw)
        self.assertEqual(self.unzip(p, self.work / 'ov')[0]['rc'], E['ZIP'])
        # Encrypted flag.
        p = self.make_zip([('a', b'x', None, False)], name='enc.zip'); raw = bytearray(p.read_bytes())
        cd = raw.find(b'PK\x01\x02'); struct.pack_into('<H', raw, cd + 8, 1); p.write_bytes(raw)
        self.assertEqual(self.unzip(p, self.work / 'enc')[0]['rc'], E['ZIP'])

    def raw_zip(self, name, entries):
        """Hand-built zip: entries (name, data, method, extra_bytes_after_data, local_overrides dict)."""
        out, central = b'', b''
        for n, data, method, tail, over in entries:
            comp = zlib.compress(data, 6)[2:-4] if method == 8 else data
            comp += tail
            crc = zlib.crc32(data); off = len(out)
            f = dict(flags=0, method=method, crc=crc, csize=len(comp), usize=len(data)); lf = {**f, **over}
            out += struct.pack('<IHHHHHIIIHH', 0x04034b50, 20, lf['flags'], lf['method'], 0, 0x21, lf['crc'], lf['csize'], lf['usize'], len(n), 0) + n.encode() + comp
            central += struct.pack('<IHHHHHHIIIHHHHHII', 0x02014b50, 0x314, 20, f['flags'], method, 0, 0x21, crc, len(comp), len(data), len(n), 0, 0, 0, 0,
                                   (stat.S_IFREG | 0o644) << 16, off) + n.encode()
        eocd = struct.pack('<IHHHHIIH', 0x06054b50, 0, 0, len(entries), len(entries), len(central), len(out), 0)
        path = self.work / name; path.write_bytes(out + central + eocd); return path

    def test_unzip_reconciles_local_headers_and_exact_deflate(self):
        data = blob(20000, 'local')
        p = self.raw_zip('good.zip', [('a', data, 8, b'', {}), ('b', data, 0, b'', {})])
        self.assertEqual(self.unzip(p, self.work / 'good')[0]['rc'], 0)
        for i, over in enumerate(({'crc': 1}, {'csize': 5}, {'usize': 7}, {'flags': 2}, {'method': 0})):
            p = self.raw_zip(f'l{i}.zip', [('a', data, 8, b'', over)])
            self.assertEqual(self.unzip(p, self.work / f'l{i}')[0]['rc'], E['ZIP'], over)
        p = self.raw_zip('tail.zip', [('a', data, 8, b'xyz', {})])          # deflate ends before the declared size
        self.assertEqual(self.unzip(p, self.work / 'tail')[0]['rc'], E['ZIP'])
        p = self.raw_zip('dupe.zip', [('x/a', b'1', 0, b'', {}), ('x/b', b'2', 0, b'', {}), ('x/a', b'3', 0, b'', {})])
        r, out = self.unzip(p, self.work / 'dupe')
        self.assertEqual(r['rc'], E['PATH']); self.assertFalse(out.exists())  # refused before anything is written

    def test_unzip_cancel(self):
        p = self.make_zip([(f'f{i}', blob(300000, str(i)), None, True) for i in range(8)], name='c.zip')
        r, _ = self.unzip(p, env={'RF_CANCEL_AFTER': str(1 << 20)})
        self.assertEqual(r['rc'], E['CANCELLED'])

    # ---- runtime_fetch ----------------------------------------------------------------------------------
    def pin_file(self, **override):
        info = {**self.release, **override}
        p = self.work / f'pin{len(list(self.work.glob("pin*")))}.txt'
        p.write_text(''.join(f'{k}={info[k]}\n' for k in ('version', 'zip', 'zip_sha256', 'manifest', 'manifest_sha256', 'gbe', 'gbe_sha256',
                                                          'zip_size', 'unpacked', 'entries', 'files', 'template_zip',
                                                          'template_zip_sha256', 'template_manifest_sha256', 'template_zip_size',
                                                          'template_unpacked', 'template_entries', 'template_files') if k in info))
        return p

    def release_server(self, template=None, **opts):
        return self.asset_server(self.zip_bytes, template=self.template_bytes if template is None else template, **opts)

    def fetch(self, s, pin=None, flags=0, env=None):
        return self.run_h('fetch', '127.0.0.1', s.port, self.data, pin or self.pin_file(), flags, env=env)

    def status(self, mode=0, pin=None):
        return self.run_h('status', self.data, pin or self.pin_file(), mode)

    @property
    def data(self):
        return self.work / 'ps5pcgamelauncher'

    @property
    def runtime(self):
        return self.work / 'ps5pcgamelauncher-runtime'

    def test_legacy_root_without_data_is_unavailable_not_missing(self):
        # 2026-12-13 review: without the /data grant the app has no runtime root: status -1 (Ustawienia: "unavailable"), and the
        # job refuses before any request.
        r = self.run_h('status', self.data, self.pin_file(), 0, env={'RUNTIME_FETCH_LEGACY_ROOT': '1'})
        self.assertEqual(r['rc'], -1)
        r = self.run_h('fetch', '127.0.0.1', 1, self.data, self.pin_file(), 0, env={'RUNTIME_FETCH_LEGACY_ROOT': '1'})
        self.assertEqual(r['rc'], -23)

    def cached_install(self, flags=4, pin=None, env=None):
        # The real resume path after both ZIP renames, no socket needed.
        self.runtime.mkdir(parents=True, exist_ok=True)
        (self.runtime / f'.download-{VERSION}.zip').write_bytes(self.zip_bytes)
        (self.runtime / f'.download-template-{VERSION}.zip').write_bytes(self.template_bytes)
        return self.run_h('fetch', '127.0.0.1', 1, self.data, pin or self.pin_file(), flags, env=env)

    def test_auto_preflight_accounts_for_parts_and_refuses_other_builds(self):
        def check(free):
            return self.run_h('status', self.data, self.pin_file(), 0, env={'RF_FREE_BYTES': str(free)})['auto_error']
        need = self.release['unpacked'] + self.release['template_unpacked'] + len(self.zip_bytes) + len(self.template_bytes) + (16 << 20)
        self.assertEqual(check(need - 1), E['SPACE'])
        self.assertEqual(check(need), 0)
        self.runtime.mkdir()
        (self.runtime / f'.download-{VERSION}.zip.part').write_bytes(self.zip_bytes[:128])
        self.assertEqual(check(need - 128), 0)
        self.assertEqual(self.cached_install()['rc'], 0)
        for file in [self.runtime / TEMPLATE / 'template.json', self.runtime / f'pw-{VERSION}' / MANIFEST]:
            before = file.read_bytes()
            file.write_bytes(before + b' ')
            self.assertNotEqual(check(need), 0)
            r = self.cached_install()
            self.assertEqual((r['rc'], r['downloaded']), (E['MANIFEST'], 0))
            self.assertEqual(file.read_bytes(), before + b' ')
            file.write_bytes(before)

    def startup(self):
        return self.status(2)  # RUNTIME_FETCH_STARTUP, delayed worker

    def live_pair(self, version):
        pair = [self.runtime / f'pw-{version}', self.runtime / 'runtime/template' / version]
        for path in pair:
            path.mkdir(parents=True)
            (path / 'file').write_bytes(b'12345')
        return pair

    def test_prune_only_older_release_dirs_after_verified_install(self):
        outside = self.work / 'outside'; outside.mkdir(); (outside / 'safe').write_bytes(b'safe')
        templates = self.runtime / 'runtime/template'
        previous = '0.2.0-ps5pcgl.40'
        remove = self.live_pair('0.2.0-ps5pcgl.37') + self.live_pair('0.2.0-ps5pcgl.38')
        for path in remove: (path / 'link').symlink_to(outside)
        for i in range(512): (remove[0] / f'file-{i}').write_bytes(b'x')
        keep = ['.kept-pw-' + OLD, '.kept-template-' + OLD, 'runtime/gbe/other']
        for v in [OLD, '0.2.0-ps5steam.32', '0.2.0-ps5steam.33', '0.2.0-ps5pcgl.36', previous,
                  '0.2.0-ps5pcgl.99', previous + '.bak', '0.2.0-ps5pcgl.037', '0.2.0-ps5pcgl.0',
                  '0.2.0-ps5pcgl.-1', '0.2.0-ps5pcgl.99999999999', '0.2.0-custom.4', 'other']:
            keep.extend(['pw-' + v, 'runtime/template/' + v])
        for rel in keep:
            path = self.runtime / rel; path.mkdir(parents=True); (path / 'keep').write_bytes(b'x')
        links = [self.runtime / 'pw-0.2.0-ps5pcgl.39', templates / '0.2.0-ps5pcgl.39']
        for link in links: link.symlink_to(outside)
        stale = self.runtime / f'.staging-{VERSION}-dead0'; stale.mkdir(); (stale / 'link').symlink_to(outside)
        r = self.cached_install()
        self.assertEqual(r['rc'], 0, r)
        for path in remove + [stale]: self.assertFalse(path.exists())
        self.assertIn([0, 1030, 4], r['diag'])
        self.assertIn([0, 1032, 532], r['diag'])
        for rel in keep: self.assertEqual((self.runtime / rel / 'keep').read_bytes(), b'x')
        for link in links: self.assertTrue(link.is_symlink())
        self.assertEqual((outside / 'safe').read_bytes(), b'safe')
        self.assertEqual(self.status(1)['state'], OK)

    def test_rollback_gap_and_standalone_title_protect_both_trees(self):
        fallback = '0.2.0-ps5pcgl.37'
        title = self.data / 'PPSA99995'; title.mkdir(parents=True)
        (title / MANIFEST).write_text(json.dumps({'version': fallback}))
        (title / 'ps5steam-runtime.json').write_text(json.dumps({'version': OLD}))
        keep = self.live_pair(fallback) + self.live_pair('0.2.0-ps5pcgl.39')
        remove = self.live_pair('0.2.0-ps5pcgl.38')  # no .40 package, so .39 must survive
        orphan = self.runtime / 'runtime/template/0.2.0-ps5pcgl.40'
        orphan.mkdir(); (orphan / 'file').write_bytes(b'12345'); keep.append(orphan)
        self.assertEqual(self.cached_install()['rc'], 0)
        self.assertEqual(self.startup()['state'], OK)
        for path in keep: self.assertEqual((path / 'file').read_bytes(), b'12345')
        for path in remove: self.assertFalse(path.exists())
        (title / MANIFEST).write_text('{')
        deferred = self.live_pair('0.2.0-ps5pcgl.38')
        self.assertIn([1, 1033, 1], self.startup()['diag'])
        for path in deferred: self.assertTrue(path.exists())

    def test_only_worker_resumes_live_and_trash_after_commit_and_downgrade(self):
        def near(n):   # the release n numbers from the pinned one
            family, number = VERSION.rsplit('.', 1); return f'{family}.{int(number) + n}'
        self.assertEqual(self.cached_install()['rc'], 0)
        keep = self.live_pair(near(-1)) + self.live_pair(near(1))
        remove = self.live_pair(near(-3))
        for v in [near(-2), near(1), VERSION, OLD, near(-1),
                  near(2), near(3), near(-3) + '-extra']:
            for path in [self.runtime / f'.trash-pw-{v}', self.runtime / f'runtime/template/.trash-template-{v}']:
                path.mkdir(); (path / 'rest').write_bytes(b'123')
                (remove if v in [near(-2), near(1)] else keep).append(path)
        (self.runtime / ('.kept-pw-' + near(2))).mkdir()
        title = self.data / 'PPSA99995'; title.mkdir(parents=True)
        (title / MANIFEST).write_text(json.dumps({'version': near(3)}))
        for mode in [0, 1]:  # main's pre-frame status, manual full status
            self.assertEqual(self.status(mode)['state'], OK)
            for path in remove: self.assertTrue(path.exists())
        tmpl = self.runtime / TEMPLATE / 'template.json'
        data = tmpl.read_bytes(); tmpl.unlink()
        self.assertEqual(self.startup()['state'], CORRUPT)
        for path in remove: self.assertTrue(path.exists())
        tmpl.write_bytes(data)
        r = self.startup()
        self.assertIn([0, 1030, 6], r['diag'])
        self.assertIn([0, 1032, 22], r['diag'])
        for path in remove: self.assertFalse(path.exists())
        for path in keep: self.assertTrue(path.exists())
        self.assertFalse(any(code == 1030 for _, code, _ in self.startup()['diag']))

    def test_each_swap_marker_protects_live_and_trash(self):
        self.live_pair('0.2.0-ps5pcgl.40')
        guarded = []
        for n, prefix in enumerate(['.commit-', '.old-template-', '.old-pw-'], 37):
            v = f'0.2.0-ps5pcgl.{n}'
            pw, template = self.live_pair(v)
            trash = self.runtime / f'.trash-pw-{v}'; pw.rename(trash)
            marker = self.runtime / (prefix + v); marker.mkdir()
            guarded.extend([marker, trash, template])
        self.assertEqual(self.cached_install()['rc'], 0)
        self.assertEqual(self.startup()['state'], OK)
        for path in guarded: self.assertTrue(path.is_dir())

    def test_template_only_install_finishes_cleanup_and_preserves_shared_gbe(self):
        self.assertEqual(self.cached_install()['rc'], 0)
        gbe = self.runtime / 'runtime/gbe' / GBE / 'gbe.json'
        identity = gbe.stat().st_ino
        self.live_pair('0.2.0-ps5pcgl.40')
        old = self.runtime / 'pw-0.2.0-ps5pcgl.38'; old.mkdir()
        (self.runtime / TEMPLATE / 'template.json').unlink()
        status = self.status()
        self.assertEqual((status['auto_error'], status['need_download']), (0, len(self.template_bytes)))
        self.assertTrue(old.exists())
        r = self.cached_install()
        self.assertEqual((r['rc'], r['parts'], r['part_log']), (0, 2, [2, 2]))
        self.assertFalse(old.exists())
        self.assertEqual(gbe.stat().st_ino, identity)
        self.assertEqual(self.status(1)['state'], OK)

    def test_cleanup_depth_limit_and_resume_after_interruption(self):
        self.live_pair('0.2.0-ps5pcgl.40')
        old = self.runtime / 'pw-0.2.0-ps5pcgl.38'
        deep = old.joinpath(*(['d'] * 34)); deep.mkdir(parents=True)
        (deep / 'leaf').touch()
        r = self.cached_install()
        self.assertEqual(r['rc'], 0)
        self.assertIn([1, 1033, 1], r['diag'])
        trash = self.runtime / '.trash-pw-0.2.0-ps5pcgl.38'
        self.assertFalse(old.exists())
        leaf = trash / deep.relative_to(old) / 'leaf'
        self.assertTrue(leaf.exists())
        leaf.unlink(); leaf.parent.rmdir(); leaf.parent.parent.rmdir()
        self.assertEqual(self.startup()['state'], OK)
        self.assertFalse(trash.exists())

    def test_failure_cancel_and_space_leave_old_release_untouched(self):
        self.live_pair('0.2.0-ps5pcgl.40')
        old = self.runtime / 'pw-0.2.0-ps5pcgl.38'; old.mkdir(parents=True)
        self.assertEqual(self.cached_install(env={'RF_FREE_BYTES': '0'})['rc'], E['SPACE'])
        self.assertEqual(self.cached_install(pin=self.pin_file(template_manifest_sha256='1' * 64))['rc'], E['MANIFEST'])
        self.assertEqual(self.cached_install(env={'RF_CANCEL_AFTER': '1000000006'})['rc'], E['CANCELLED'])
        self.assertTrue(old.is_dir())

    def test_linked_shared_parents_still_report_status_but_are_not_pruned(self):
        self.assertEqual(self.cached_install()['rc'], 0)
        self.live_pair('0.2.0-ps5pcgl.40')
        keep = self.live_pair('0.2.0-ps5pcgl.37')
        for parent in ['runtime', 'runtime/template', 'runtime/gbe']:
            link = self.runtime / parent
            outside = self.work / 'outside'
            link.rename(outside); link.symlink_to(outside)
            self.assertEqual(self.status()['rc'], OK)
            self.assertEqual(self.startup()['rc'], OK)
            self.assertEqual(self.cached_install()['rc'], E['ROOT'])
            link.unlink(); outside.rename(link)
            for path in keep: self.assertTrue(path.exists())

    def test_fresh_install_then_nothing_to_do(self):
        self.assertEqual(self.status()['state'], MISSING)
        older = self.runtime / 'pw-0.2.0-ps5steam.35'; older.mkdir(parents=True); (older / 'keep').write_text('rollback')
        s = self.release_server()
        r = self.fetch(s)
        self.assertEqual((r['rc'], r['stage'], r['downloaded']), (0, STAGE['DONE'], 1), r)
        self.assertEqual(r['stages'], [1, 2, 3, 4, 5, 6, 7, 8]); self.assertEqual(r['before']['state'], MISSING)
        self.assertEqual(r['url'], ASSET); self.assertEqual(r['extracted'], self.release['entries'] + self.release['template_entries'])
        pw = self.runtime / f'pw-{VERSION}'
        self.assertFalse((pw / 'pw.bin').exists())
        self.assertEqual(stat.S_IMODE((pw / 'win/wine/lib/wine/x86_64-unix/ntdll.prx').stat().st_mode), 0o755)
        self.assertTrue((self.runtime / 'runtime/gbe' / GBE / 'gbe.json').is_file())
        self.assertEqual(sorted(x.name for x in self.runtime.iterdir()), sorted(['pw-0.2.0-ps5steam.35', f'pw-{VERSION}', 'runtime']))
        self.assertEqual((older / 'keep').read_text(), 'rollback')
        self.assertIn([0, 1008, 0], r['diag'])
        for mode in (0, 1):
            st = self.status(mode); self.assertEqual((st['state'], st['bad_files'], st['gbe_ok']), (OK, 0, 1), st)
            self.assertEqual(st['files'], self.release['files'] + 2)        # + the gbe files
        n = len(s.requests); r = self.fetch(s)
        self.assertEqual((r['rc'], r['downloaded'], r['stages']), (0, 0, [1, 8])); self.assertEqual(len(s.requests), n)

    def test_old_family_in_a_swap_is_left_alone(self):
        """docs/REBRAND.md: 0.2.0-ps5pcgl.37 beside the published 0.2.0-ps5steam.36 (its pw-, .kept-pw-, .old-pw-, template,
        .old-/.kept-template- folders and manifest ps5steam-runtime.json): a fetch, a repair and a status touch none of them,
        and none of them counts as the pinned runtime."""
        old = {f'pw-{OLD}': 'ps5steam-runtime.json', f'.kept-pw-{OLD}': 'ps5steam-runtime.json',
               f'.old-pw-{OLD}': 'ps5steam-runtime.json', f'runtime/template/{OLD}': 'template.json',
               f'.old-template-{OLD}': 'template.json', f'.kept-template-{OLD}': 'template.json', '.kept-pw-0.2.0-ps5steam.37': 'x'}
        for folder, name in old.items():
            (self.runtime / folder).mkdir(parents=True, exist_ok=True); (self.runtime / folder / name).write_text(f'{{"version":"{OLD}"}}')
        before = {p: p.read_bytes() for p in self.runtime.rglob('*') if p.is_file()}
        self.assertEqual(self.status()['state'], MISSING)                  # the old family is not the pinned runtime
        self.assertEqual(self.cached_install(flags=0)['rc'], 0)
        r = self.run_h('fetch', '127.0.0.1', 1, self.data, self.pin_file(), 1)
        self.assertEqual((r['rc'], r['downloaded']), (0, 0), r)
        self.assertEqual(self.status(1)['state'], OK)
        for path, data in before.items():
            self.assertEqual(path.read_bytes(), data, path)
        self.assertEqual(sorted(x.name for x in self.runtime.iterdir()),
                         sorted([f'.kept-pw-{OLD}', '.kept-pw-0.2.0-ps5steam.37', f'.kept-template-{OLD}', f'.old-pw-{OLD}',
                                 f'.old-template-{OLD}', f'pw-{OLD}', f'pw-{VERSION}', 'runtime']))
        self.assertEqual(sorted(x.name for x in (self.runtime / 'runtime/template').iterdir()), sorted([OLD, VERSION]))
        self.assertTrue((self.runtime / f'pw-{VERSION}' / MANIFEST).is_file())
        self.assertFalse((self.runtime / f'pw-{VERSION}' / 'ps5steam-runtime.json').exists())

    def test_repair_corrupt_other_and_exec_bits(self):
        s = self.release_server(); self.assertEqual(self.fetch(s)['rc'], 0)
        pw = self.runtime / f'pw-{VERSION}'; dll = pw / 'win/wine/lib/wine/x86_64-windows/kernel32.dll'
        raw = bytearray(dll.read_bytes()); raw[1000] ^= 1; dll.write_bytes(raw)
        self.assertEqual(self.status(0)['state'], OK)                     # quick: sizes only
        st = self.status(1); self.assertEqual((st['state'], st['bad_files'], st['problem']), (CORRUPT, 1, 5))   # RUNTIME_STATUS_HASH
        self.assertEqual(self.fetch(s)['downloaded'], 0)                  # quick check passes
        r = self.fetch(s, flags=1)                                         # RUNTIME_FETCH_REPAIR
        self.assertEqual((r['rc'], r['downloaded'], r['before']['state']), (0, 1, CORRUPT))
        self.assertEqual(self.status(1)['state'], OK)
        self.assertEqual(sorted(x.name for x in self.runtime.iterdir()), [f'pw-{VERSION}', 'runtime'])
        # Exec bit lost (a deploy over the web file manager): repaired by the check.
        prx = pw / 'win/wine/lib/wine/x86_64-unix/ntdll.prx'; os.chmod(prx, 0o644)
        st = self.status(0); self.assertEqual((st['state'], st['exec_fixed']), (OK, 1))
        self.assertEqual(stat.S_IMODE(prx.stat().st_mode), 0o755)
        # Another build of the same version (a Mac deploy with pw.bin in its manifest): replaced.
        man = pw / MANIFEST; man.write_text(man.read_text().replace('"exit"', '"exit" '))
        self.assertEqual(self.status(0)['state'], OTHER)
        r = self.fetch(s); self.assertEqual((r['rc'], r['before']['state']), (0, OTHER))
        kept = self.runtime / f'.kept-pw-{VERSION}'
        self.assertIn('"exit" ', (kept / MANIFEST).read_text())   # the other build stays beside it
        self.assertEqual(self.status(1)['state'], OK)
        # A job cut between the two renames: pw-<version> only as .old-pw-<version> -> renamed back by the next check.
        pw.rename(self.runtime / f'.old-pw-{VERSION}')
        self.assertEqual(self.status(0)['state'], OK); self.assertTrue(pw.is_dir())
        (self.runtime / 'runtime/gbe' / GBE).rename(self.runtime / f'.old-gbe-{GBE}'); pw.rename(self.runtime / f'.old-pw-{VERSION}')
        n = len(s.requests); r = self.fetch(s)
        self.assertEqual((r['rc'], r['downloaded']), (0, 0)); self.assertEqual(len(s.requests), n)
        # A missing file / missing gbe.
        (pw / 'SOURCES.txt').unlink(); st = self.status(0); self.assertEqual((st['state'], st['problem']), (CORRUPT, 3))
        self.assertEqual(self.fetch(s)['rc'], 0)
        (self.runtime / 'runtime/gbe' / GBE / 'LICENSE').unlink(); st = self.status(0); self.assertEqual((st['state'], st['gbe_ok']), (CORRUPT, 0))
        self.assertEqual(self.fetch(s)['rc'], 0); self.assertEqual(self.status(1)['state'], OK)

    def test_repair_replaces_a_same_size_corrupt_gbe_file_and_extra_files(self):
        s = self.release_server(); self.assertEqual(self.fetch(s)['rc'], 0)
        dll = self.runtime / 'runtime/gbe' / GBE / 'steam_api64.dll'; good = dll.read_bytes()
        raw = bytearray(good); raw[100] ^= 1; dll.write_bytes(raw)
        self.assertEqual(self.status(0)['state'], OK); self.assertEqual(self.status(1)['state'], CORRUPT)
        r = self.fetch(s, flags=1)
        self.assertEqual((r['rc'], r['downloaded']), (0, 1)); self.assertEqual(dll.read_bytes(), good)
        # A file outside the manifest: QUICK does not look, FULL refuses, repair replaces the folder.
        extra = self.runtime / f'pw-{VERSION}' / 'win' / 'stray.dll'; extra.write_bytes(b'x')
        self.assertEqual(self.status(0)['state'], OK)
        st = self.status(1); self.assertEqual((st['state'], st['problem']), (CORRUPT, 2))   # RUNTIME_STATUS_MANIFEST
        self.assertEqual(self.fetch(s, flags=1)['rc'], 0); self.assertFalse(extra.exists())
        os.symlink('/etc', self.runtime / 'runtime/gbe' / GBE / 'link')
        self.assertEqual(self.status(1)['state'], CORRUPT)
        self.assertEqual(self.fetch(s, flags=1)['rc'], 0); self.assertEqual(self.status(1)['state'], OK)

    def test_interrupted_commit_rolls_back_as_a_pair(self):
        self.assertEqual(self.cached_install()['rc'], 0)
        pw = self.runtime / f'pw-{VERSION}'; gbe = self.runtime / 'runtime/gbe' / GBE
        # Cut after both renames of a commit that also replaced gbe: the old pair comes back, the new one goes.
        pw.rename(self.runtime / f'.old-pw-{VERSION}'); gbe.rename(self.runtime / f'.old-gbe-{GBE}')
        pw.mkdir(); (pw / 'new').write_text('half'); gbe.mkdir(); (gbe / 'new').write_text('half')
        (self.runtime / f'.commit-{VERSION}').write_text('1 1 1\n')
        st = self.status(1); self.assertEqual(st['state'], OK, st)
        self.assertFalse((pw / 'new').exists()); self.assertFalse((gbe / 'new').exists())
        self.assertEqual(sorted(x.name for x in self.runtime.iterdir()), [f'pw-{VERSION}', 'runtime'])
        # A first install cut after its renames (nothing was there before): the half pair is removed.
        (self.runtime / f'.commit-{VERSION}').write_text('0 0 1\n')
        self.assertEqual(self.status(0)['state'], MISSING); self.assertFalse(gbe.exists())

    def test_stale_lock_and_staging_of_a_crashed_job_are_cleared(self):
        self.runtime.mkdir(parents=True)
        (self.runtime / '.install-lock').write_text('0123456789abcdef')
        stale = self.runtime / f'.staging-{VERSION}-dead0'; stale.mkdir(); outside = self.work / 'outside'; outside.mkdir()
        (outside / 'keep').write_text('safe'); os.symlink(outside, stale / 'link')
        r = self.fetch(self.release_server())
        self.assertEqual(r['rc'], 0); self.assertEqual((outside / 'keep').read_text(), 'safe')
        self.assertEqual(sorted(x.name for x in self.runtime.iterdir()), [f'pw-{VERSION}', 'runtime'])

    def test_bad_digest_and_bad_manifest_pin_leave_nothing(self):
        s = self.release_server()
        r = self.fetch(s, pin=self.pin_file(zip_sha256='0' * 64))
        self.assertEqual((r['rc'], r['stage']), (E['DIGEST'], STAGE['DOWNLOAD']))
        self.assertIn([1, 1003, 6], r['diag'])
        r = self.fetch(s, pin=self.pin_file(manifest_sha256='1' * 64))
        self.assertEqual((r['rc'], r['stage']), (E['MANIFEST'], STAGE['VERIFY']))
        r = self.fetch(s, pin=self.pin_file(files=self.release['files'] + 1))
        self.assertEqual((r['rc'], r['stage']), (E['VERIFY'], STAGE['VERIFY']))
        r = self.fetch(s, pin=self.pin_file(entries=self.release['entries'] - 1))
        self.assertEqual((r['rc'], r['stage']), (E['LIMIT'], STAGE['EXTRACT']))
        r = self.fetch(s, pin=self.pin_file(version='0.2.0-ps5steam.99'))
        self.assertEqual((r['rc'], r['stage']), (E['PIN'], STAGE['CHECK']))
        self.assertEqual([x.name for x in self.runtime.iterdir()], [])      # no staging, no zip, no pw-<version>

    def test_cancel_resumes_and_no_space(self):
        big = self.zip_bytes
        s = self.release_server()
        r = self.fetch(s, env={'RF_FREE_BYTES': '1000'})
        self.assertEqual((r['rc'], r['stage']), (E['SPACE'], STAGE['SPACE']))
        r = self.fetch(s, env={'RF_CANCEL_AFTER': '1000000004'})            # cancelled as the extract starts
        self.assertEqual((r['rc'], r['stage']), (E['CANCELLED'], STAGE['EXTRACT']))
        self.assertEqual(sorted(x.name for x in self.runtime.iterdir()), [f'.download-{VERSION}.zip', f'.download-template-{VERSION}.zip'])
        n = len(s.requests); r = self.fetch(s)                              # the kept zip is checked, not downloaded again
        self.assertEqual(r['rc'], 0); self.assertEqual(len(s.requests), n)
        # Cancel mid-download: the part stays and the next run asks for the rest only.
        s = self.release_server(cut=len(big) // 2, cuts=1)
        (self.runtime / f'pw-{VERSION}' / 'SOURCES.txt').unlink()
        part = self.runtime / f'.download-{VERSION}.zip.part'
        part.write_bytes(big[:len(big) // 3])
        r = self.fetch(s); self.assertEqual(r['rc'], 0)
        self.assertEqual([x[2] for x in s.requests if x[0] == CDN][0], f'bytes={len(big) // 3}-')
        self.assertFalse(part.exists())

    # ---- 1.4.2 (GitHub issue #1): the prefix template is part of the runtime --------------------------------------------
    def prefix(self, pin=None):
        return self.run_h('prefix', self.data, pin or self.pin_file(), self.work / 'prefixes' / 'steam-10')

    def template_requests(self, s):
        return [x for x in s.requests if x[0] in (TEMPLATE_ASSET, TEMPLATE_CDN)], [x for x in s.requests if x[0] in (ASSET, CDN)]

    def test_from_scratch_runtime_and_template_then_the_launch_finds_the_template(self):
        # An empty data folder, nothing deployed from a computer: what a ProsperoStore user has.
        info = self.release
        st = self.status()
        self.assertEqual((st['state'], st['runtime_state'], st['template_state']), (MISSING, MISSING, MISSING), st)
        self.assertEqual((st['need_download'], st['need_unpacked']),
                         (info['zip_size'] + info['template_zip_size'], info['unpacked'] + info['template_unpacked']))
        self.assertEqual(self.prefix()['found'], 0)                       # what the issue showed: no template, no game
        s = self.release_server()
        r = self.fetch(s)
        self.assertEqual((r['rc'], r['parts'], r['stages']), (0, 3, [1, 2, 3, 4, 5, 6, 7, 8]), r)
        self.assertEqual(r['part_log'], [1, 2, 1, 2])   # 1.4.3: runtime then template, while downloading and while extracting
        self.assertEqual(r['template_url'], TEMPLATE_ASSET)
        self.assertEqual(r['progress_last'][1], info['unpacked'] + info['template_unpacked'])   # one span for both parts
        tmpl = self.runtime / TEMPLATE
        self.assertEqual((tmpl / 'template.json').read_bytes(),
                         zipfile.ZipFile(self.release_dir / info['template_zip']).read(f'{TEMPLATE}/template.json'))
        self.assertTrue((tmpl / 'drive_c/Program Files (x86)/Common Files/a b.dll').is_file())
        self.assertEqual(stat.S_IMODE(tmpl.stat().st_mode), 0o777)       # the runtime folders' mode (0777 decision)
        self.assertEqual(stat.S_IMODE((tmpl / 'drive_c').stat().st_mode), 0o777)
        self.assertEqual(sorted(x.name for x in self.runtime.iterdir()), [f'pw-{VERSION}', 'runtime'])
        self.assertEqual(sorted(x.name for x in (self.runtime / 'runtime').iterdir()), ['gbe', 'template'])
        for mode in (0, 1):
            st = self.status(mode)
            self.assertEqual((st['state'], st['template_state'], st['template_files'], st['template_bad']),
                             (OK, OK, info['template_files'], 0), st)
        self.assertIn([0, 1020, 0], st['diag'])
        p = self.prefix()
        self.assertEqual((p['found'], p['rc']), (1, 0), p)
        self.assertEqual(p['template'], str(tmpl))
        self.assertTrue((self.work / 'prefixes/steam-10/drive_c/windows/system32/kernel32.dll').is_file())
        n = len(s.requests); r = self.fetch(s)
        self.assertEqual((r['rc'], r['downloaded'], r['parts']), (0, 0, 0)); self.assertEqual(len(s.requests), n)

    def test_a_good_runtime_without_its_template_fetches_only_the_template(self):
        # The issue's console: runtime downloaded (357 MB), no template. Only the template asset is fetched; pw stays.
        info = self.release
        s = self.release_server(); self.assertEqual(self.fetch(s)['rc'], 0)
        pw = self.runtime / f'pw-{VERSION}'; marker = os.stat(pw / MANIFEST)
        tmpl = self.runtime / TEMPLATE
        import shutil; shutil.rmtree(tmpl)
        st = self.status()
        self.assertEqual((st['state'], st['runtime_state'], st['template_state'], st['problem']), (CORRUPT, OK, MISSING, 1), st)
        self.assertEqual((st['need_download'], st['need_unpacked']), (info['template_zip_size'], info['template_unpacked']))
        self.assertEqual(self.prefix()['found'], 0)
        s = self.release_server(); r = self.fetch(s)
        self.assertEqual((r['rc'], r['parts'], r['before']['runtime_state'], r['before']['template_state']), (0, 2, OK, MISSING), r)
        self.assertEqual(r['extracted'], info['template_entries'])
        self.assertEqual(r['part_log'], [2, 2])         # 1.4.3: the top bar says "Windows template" from the start
        tr, rr_ = self.template_requests(s)
        self.assertEqual(rr_, []); self.assertEqual([x[0] for x in tr], [TEMPLATE_ASSET, TEMPLATE_CDN])
        self.assertEqual(r['progress_last'][1], info['template_unpacked'])
        self.assertEqual(os.stat(pw / MANIFEST).st_ino, marker.st_ino)   # pw-<version> not replaced
        self.assertEqual(self.status(1)['state'], OK)
        self.assertEqual(self.status()['need_download'], info['zip_size'] + info['template_zip_size'])   # all good: a repair's most
        self.assertEqual(self.prefix()['rc'], 0)
        # Only the template folder of the version gone, its parent too: the same.
        shutil.rmtree(self.runtime / 'runtime/template')
        self.assertEqual(self.fetch(self.release_server())['parts'], 2); self.assertEqual(self.status(1)['state'], OK)

    def test_template_deployed_from_a_computer_other_build_and_damage(self):
        info = self.release
        s = self.release_server(); self.assertEqual(self.fetch(s)['rc'], 0)
        tmpl = self.runtime / TEMPLATE
        # A template uploaded from a Mac with the same template.json (runtime_deploy.py): accepted as it is.
        n = len(s.requests); self.assertEqual(self.fetch(s)['downloaded'], 0); self.assertEqual(len(s.requests), n)
        # A missing file, a file of another size (QUICK), a same-size change (FULL only; a repair fetches the template only).
        (tmpl / 'user.reg').unlink()
        st = self.status(); self.assertEqual((st['state'], st['template_state'], st['template_bad'], st['problem']), (CORRUPT, CORRUPT, 1, 3))
        self.assertEqual(self.fetch(self.release_server())['parts'], 2)
        dll = tmpl / 'drive_c/windows/system32/kernel32.dll'; raw = bytearray(dll.read_bytes()); raw[10] ^= 1; dll.write_bytes(raw)
        self.assertEqual(self.status(0)['state'], OK)
        st = self.status(1); self.assertEqual((st['state'], st['runtime_state'], st['template_state'], st['problem']), (CORRUPT, OK, CORRUPT, 5))
        s = self.release_server(); r = self.fetch(s, flags=1)
        self.assertEqual((r['rc'], r['parts']), (0, 2)); self.assertEqual(self.template_requests(s)[1], [])
        self.assertEqual(self.status(1)['state'], OK)
        # Files the runtime may add beside the listed ones (not in template.json) are no damage of an installed template.
        (tmpl / 'drive_c' / 'stray.txt').write_text('x'); self.assertEqual(self.status(1)['state'], OK)
        # Another build (its template.json differs): replaced, the old one kept beside it.
        (tmpl / 'template.json').write_text((tmpl / 'template.json').read_text() + ' ')
        st = self.status(); self.assertEqual((st['state'], st['template_state']), (CORRUPT, OTHER))
        r = self.fetch(self.release_server()); self.assertEqual((r['rc'], r['parts']), (0, 2))
        kept = self.runtime / f'.kept-template-{VERSION}'
        self.assertTrue((kept / 'drive_c/stray.txt').is_file()); self.assertEqual(self.status(1)['state'], OK)
        self.assertFalse((tmpl / 'drive_c/stray.txt').exists())
        # A swap cut after the first rename: only .old-template-<version> left -> renamed back by the next check.
        tmpl.rename(self.runtime / f'.old-template-{VERSION}')
        self.assertEqual(self.status()['state'], OK); self.assertTrue(tmpl.is_dir())
        # Cut after both renames: the new one stays, the old copy goes.
        import shutil; shutil.copytree(tmpl, self.runtime / f'.old-template-{VERSION}')
        self.assertEqual(self.status()['state'], OK); self.assertFalse((self.runtime / f'.old-template-{VERSION}').exists())
        self.assertEqual(info['template_files'] + 1, info['template_entries'])

    def test_template_digest_manifest_and_inventory_pins(self):
        s = self.release_server()
        r = self.fetch(s, pin=self.pin_file(template_zip_sha256='0' * 64))
        self.assertEqual((r['rc'], r['stage']), (E['DIGEST'], STAGE['DOWNLOAD']))
        self.assertFalse((self.runtime / f'pw-{VERSION}').exists())       # nothing committed: both parts or none
        self.assertFalse((self.runtime / TEMPLATE).exists())
        r = self.fetch(s, pin=self.pin_file(template_manifest_sha256='1' * 64))
        self.assertEqual((r['rc'], r['stage']), (E['MANIFEST'], STAGE['VERIFY']))
        r = self.fetch(s, pin=self.pin_file(template_files=self.release['template_files'] + 1))
        self.assertEqual((r['rc'], r['stage']), (E['VERIFY'], STAGE['VERIFY']))
        r = self.fetch(s, pin=self.pin_file(template_entries=self.release['template_entries'] - 1))
        self.assertEqual((r['rc'], r['stage']), (E['LIMIT'], STAGE['EXTRACT']))
        r = self.fetch(s, pin=self.pin_file(template_zip_size=0))
        self.assertEqual((r['rc'], r['stage']), (E['PIN'], STAGE['CHECK']))
        self.assertEqual([x.name for x in self.runtime.iterdir()], [])
        # The asset missing from the release (the issue's 1.4.0 release): HTTP error, nothing installed.
        r = self.fetch(self.asset_server(self.zip_bytes))
        self.assertEqual((r['rc'], r['stage'], r['http_status']), (E['HTTP'], STAGE['DOWNLOAD'], 404))
        self.assertFalse((self.runtime / f'pw-{VERSION}').exists())
        # A truncated template download resumes with Range.
        s = self.release_server(); self.assertEqual(self.fetch(s)['rc'], 0)
        import shutil; shutil.rmtree(self.runtime / TEMPLATE)
        part = self.runtime / f'.download-template-{VERSION}.zip.part'; part.write_bytes(self.template_bytes[:5000])
        s = self.release_server(); r = self.fetch(s); self.assertEqual((r['rc'], r['parts']), (0, 2))
        self.assertEqual([x[2] for x in s.requests if x[0] == TEMPLATE_CDN], ['bytes=5000-']); self.assertFalse(part.exists())

    def evil_template(self, name, members):
        """A template zip that matches its own (attacker-made) pin: the unzip rules and the inventory still refuse it."""
        path = self.work / name
        with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED) as z:
            for member, data in members:
                z.writestr(member, data)
        body = path.read_bytes()
        with zipfile.ZipFile(self.release_dir / self.release['template_zip']) as z:
            manifest = z.read(f'{TEMPLATE}/template.json')
        return body, self.pin_file(template_zip_sha256=sha(body), template_zip_size=len(body), template_entries=len(members),
                                   template_unpacked=sum(len(d) for _, d in members), template_manifest_sha256=sha(manifest))

    def test_template_zip_slip_links_and_extra_files_are_refused(self):
        with zipfile.ZipFile(self.release_dir / self.release['template_zip']) as z:
            good = [(n, z.read(n)) for n in z.namelist()]
        outside = self.work / 'escape.txt'
        for name, member in (('slip.zip', f'{TEMPLATE}/../../../../escape.txt'), ('abs.zip', '/tmp/escape.txt'),
                             ('back.zip', f'{TEMPLATE}\\..\\x')):
            body, pin = self.evil_template(name, good + [(member, b'evil')])
            r = self.fetch(self.release_server(template=body), pin=pin)
            self.assertEqual((r['rc'], r['stage']), (E['PATH'], STAGE['EXTRACT']), (name, r))
            self.assertFalse(outside.exists()); self.assertFalse((self.runtime / TEMPLATE).exists())
        # A link entry (Unix mode S_IFLNK).
        path = self.work / 'link.zip'
        with zipfile.ZipFile(path, 'w') as z:
            for n, d in good: z.writestr(n, d)
            info = zipfile.ZipInfo(f'{TEMPLATE}/drive_c/link'); info.create_system = 3; info.external_attr = (0o120777 << 16)
            z.writestr(info, '/etc')
        body = path.read_bytes()
        pin = self.pin_file(template_zip_sha256=sha(body), template_zip_size=len(body), template_entries=len(good) + 1,
                            template_unpacked=sum(len(d) for _, d in good) + 4)
        r = self.fetch(self.release_server(template=body), pin=pin)
        self.assertEqual((r['rc'], r['stage']), (E['PATH'], STAGE['EXTRACT']), r)
        # A file template.json does not list: the staged inventory refuses it.
        body, pin = self.evil_template('extra.zip', good + [(f'{TEMPLATE}/drive_c/planted.dll', b'MZ')])
        r = self.fetch(self.release_server(template=body), pin=pin)
        self.assertEqual((r['rc'], r['stage']), (E['VERIFY'], STAGE['VERIFY']), r)
        # A zip of another version's folder (the right template.json elsewhere): no template of this version.
        body, pin = self.evil_template('other.zip', [(n.replace(VERSION, '0.2.0-ps5steam.35'), d) for n, d in good])
        r = self.fetch(self.release_server(template=body), pin=pin)
        self.assertEqual((r['rc'], r['stage']), (E['VERIFY'], STAGE['VERIFY']), r)
        self.assertFalse((self.runtime / TEMPLATE).exists())
        self.assertEqual([x.name for x in self.runtime.iterdir() if x.name.startswith('.staging')], [])

    # ---- runtime_build.py publish -------------------------------------------------------------------------
    def test_publish_release_folder_and_pin(self):
        out = self.release_dir; info = self.release
        with zipfile.ZipFile(out / info['zip']) as z:
            names = z.namelist()
            self.assertNotIn(f'pw-{VERSION}/pw.bin', names); self.assertEqual(names, sorted(names))
            self.assertTrue(all(i.date_time == (1980, 1, 1, 0, 0, 0) for i in z.infolist()))
            doc = json.loads(z.read(f'pw-{VERSION}/{MANIFEST}'))
            self.assertFalse([n for n in names if 'ps5steam-runtime.json' in n])
            self.assertEqual(stat.S_IMODE(z.getinfo(f'pw-{VERSION}/win/wine/lib/wine/x86_64-unix/ntdll.prx').external_attr >> 16), 0o755)
        self.assertNotIn('pw.bin', [f['path'] for f in doc['files']]); self.assertEqual(doc['host'], 'pw.bin')
        self.assertEqual(len(names), info['entries']); self.assertEqual(len(doc['files']), info['files'])
        self.assertEqual((out / 'pw.bin').read_bytes(), b'\x7fELF host'); self.assertEqual(info['pw_bin_sha256'], sha(b'\x7fELF host'))
        self.assertEqual(sha((out / info['zip']).read_bytes()), info['zip_sha256'])
        self.assertEqual(sha((out / MANIFEST).read_bytes()), info['manifest_sha256']); self.assertEqual(info['manifest'], MANIFEST)
        sums = dict(reversed(line.split('  ')) for line in (out / 'SHA256SUMS').read_text().splitlines())
        self.assertEqual(sums[info['zip']], info['zip_sha256']); self.assertEqual(sums[MANIFEST], info['manifest_sha256'])
        self.assertEqual(json.loads((out / 'release.json').read_text()), info)
        self.assertEqual(info['url'], 'https://github.com' + ASSET)
        sources = (out / 'SOURCES.txt').read_text()
        self.assertIn('0001-x.patch', sources); self.assertIn('LGPL-2.1-or-later', sources); self.assertIn('freetype', sources)
        self.assertNotIn('/home/user', sources); self.assertNotIn('/Users/user', sources)
        pin = (Path(self.tmp.name) / 'pin.h').read_text()
        self.assertIn(f'#define RUNTIME_PIN_ZIP_SHA256 "{info["zip_sha256"]}"', pin)
        self.assertIn(f'#define RUNTIME_PIN_ZIP_SIZE {info["zip_size"]}ull', pin)
        self.assertIn('Generated by scripts/runtime_build.py publish', pin)
        # The template asset (1.4.2): runtime/template/<version>/ with template.json kept byte for byte, its digests pinned.
        with zipfile.ZipFile(out / info['template_zip']) as z:
            names = z.namelist()
            self.assertEqual(names, sorted(names)); self.assertTrue(all(n.startswith(TEMPLATE + '/') for n in names))
            self.assertEqual(len(names), info['template_entries']); self.assertEqual(info['template_files'], info['template_entries'] - 1)
            self.assertEqual(sha(z.read(f'{TEMPLATE}/template.json')), info['template_manifest_sha256'])
            self.assertTrue(all(i.date_time == (1980, 1, 1, 0, 0, 0) for i in z.infolist()))
        src = zipfile.ZipFile(synthetic_template(self.work / 'tsrc'))
        self.assertEqual(src.read(f'ps5pcgl/{TEMPLATE}/template.json'), zipfile.ZipFile(out / info['template_zip']).read(f'{TEMPLATE}/template.json'))
        self.assertEqual(info['template_zip'], f'ps5pcgl-template-{VERSION}.zip')
        self.assertEqual(info['template_url'], 'https://github.com' + TEMPLATE_ASSET)
        self.assertEqual(sums[info['template_zip']], info['template_zip_sha256'])
        self.assertEqual(sha((out / info['template_zip']).read_bytes()), info['template_zip_sha256'])
        for key, fmt in (('TEMPLATE_ZIP', '"{}"'), ('TEMPLATE_ZIP_SIZE', '{}ull'), ('TEMPLATE_ZIP_SHA256', '"{}"'),
                         ('TEMPLATE_MANIFEST_SHA256', '"{}"'), ('TEMPLATE_ENTRIES', '{}u'), ('TEMPLATE_FILES', '{}u'),
                         ('TEMPLATE_UNPACKED', '{}ull')):
            self.assertIn(f'#define RUNTIME_PIN_{key} ' + fmt.format(info[key.lower().replace('template_zip', 'template_zip')]), pin)
        # Reproducible: a second run gives the same bytes.
        again = publish(synthetic_package(self.work / 'pkg2'), self.work / 'rel2')
        self.assertEqual(again['zip_sha256'], info['zip_sha256']); self.assertEqual(again['manifest_sha256'], info['manifest_sha256'])
        self.assertEqual(again['template_zip_sha256'], info['template_zip_sha256'])

    def test_publish_refuses_inconsistent_packages(self):
        with self.assertRaisesRegex(rb.BuildError, 'pw.bin differs'):
            publish(synthetic_package(self.work / 'p1', bad_pw_entry=True), self.work / 'r1')
        with self.assertRaisesRegex(rb.BuildError, 'zip member'):
            publish(synthetic_package(self.work / 'p2', extra={'a:b': (b'x', False)}), self.work / 'r2')
        pkg = synthetic_package(self.work / 'p4'); doc = json.loads((pkg / 'package.json').read_text())
        for key, value in (('zip', 'a"b.zip'), ('zip', '../x.zip')):
            (pkg / 'package.json').write_text(json.dumps({**doc, key: value}))
            with self.assertRaisesRegex(rb.BuildError, 'not a safe name'):
                publish(pkg, self.work / 'r4')
        self.assertFalse((self.work / 'r4').exists())                     # refused before anything is written
        with self.assertRaisesRegex(rb.BuildError, 'pw.bin differs'):     # a failed build leaves no half folder
            publish(synthetic_package(self.work / 'p5', bad_pw_entry=True), self.work / 'r5')
        self.assertEqual(list((self.work / 'r5').iterdir()), [])
        pkg = synthetic_package(self.work / 'p3'); (pkg / f'ps5pcgl-runtime-{VERSION}.zip').write_bytes(b'PK')
        with self.assertRaisesRegex(rb.BuildError, 'is not the package'):
            publish(pkg, self.work / 'r3')

    def test_publish_refuses_bad_templates(self):
        pkg = synthetic_package(self.work / 'pt')
        with self.assertRaisesRegex(rb.BuildError, 'holds no template of'):
            publish(pkg, self.work / 'rt1', template=synthetic_template(self.work / 't1', version='0.2.0-ps5steam.35'))
        with self.assertRaisesRegex(rb.BuildError, 'members outside'):
            publish(pkg, self.work / 'rt2', template=synthetic_template(self.work / 't2', extra_member='elsewhere/x'))
        with self.assertRaisesRegex(rb.BuildError, 'members and template.json differ'):
            publish(pkg, self.work / 'rt3', template=synthetic_template(self.work / 't3', extra_member=f'ps5pcgl/{TEMPLATE}/x'))
        self.assertEqual(list((self.work / 'rt3').iterdir()), [])          # no half release folder
        # The default source: template-build next to the package, checked against its SHA256SUMS and the lock's pin.
        doc = json.loads((pkg / 'package.json').read_text()); doc['template_version'] = VERSION
        (pkg / 'package.json').write_text(json.dumps(doc))
        folder = self.work / 'tb'; source = synthetic_template(folder)
        with self.assertRaisesRegex(rb.BuildError, 'SHA256SUMS'):
            rb.template_source(doc, {}, folder)
        (folder / 'SHA256SUMS').write_text(f"{sha(source.read_bytes())}  {source.name}\n")
        self.assertEqual(rb.template_source(doc, {}, folder), source)
        lock = {"fork": {"runtime_version": VERSION}, "build": {"template": {"zip_sha256": "0" * 64}}}
        with self.assertRaisesRegex(rb.BuildError, 'not the template pinned'):
            rb.template_source(doc, lock, folder)

    def test_app_pin_matches_the_runtime_the_app_launches(self):
        pin = (ROOT / 'src/runtime_pin_data.h').read_text()
        header = (ROOT / 'src/runtime_prospero.h').read_text()
        version = pin.split('#define RUNTIME_PIN_VERSION "')[1].split('"')[0]
        self.assertEqual(version, VERSION)
        for release in ("0.2.0-ps5pcgl.41", "0.2.0-ps5pcgl.42", "0.2.0-ps5pcgl.43"):
            if VERSION != release:
                self.assertIn(release, FORK["previous"])
        self.assertIn(f'#define PS5PCGL_PRIVATE_RUNTIME_VERSION "{version}"', header)
        self.assertNotIn('RUNTIME_PIN_ZIP_SIZE 0ull', pin)
        # 1.4.2: the app pins the template asset of the same release (games cannot start without it).
        self.assertIn(f'#define RUNTIME_PIN_TEMPLATE_ZIP "ps5pcgl-template-{version}.zip"', pin)
        self.assertNotIn('RUNTIME_PIN_TEMPLATE_ZIP_SIZE 0ull', pin)


class OldFamilyPinTests(unittest.TestCase):
    """Codex review 2026-12-14: an app rebuilt with the published 0.2.0-ps5steam.36 pin (rollback). Its archive has only
    ps5steam-runtime.json: the pin header names it (RUNTIME_PIN_MANIFEST, runtime_build.py pin_header), and the installed
    status, a fresh fetch's staged verification and a repair all use that name; a pin whose manifest name is not its
    version's family is refused before any request."""
    setUp, tearDown, server, run_h, data, runtime = (RuntimeFetchTests.setUp, RuntimeFetchTests.tearDown, RuntimeFetchTests.server,
                                                     RuntimeFetchTests.run_h, RuntimeFetchTests.data, RuntimeFetchTests.runtime)
    pin_file, status = RuntimeFetchTests.pin_file, RuntimeFetchTests.status

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(); work = Path(cls.tmp.name)
        cls.exe = compile_harness(work / 'runtime_fetch_old', f'-DPS5PCGL_PRIVATE_RUNTIME_VERSION="{OLD}"')
        pkg = synthetic_package(work / 'pkg', version=OLD)
        cls.release = rb.publish_release(pkg, work / 'release', LOCK, work / 'pin.h', synthetic_template(work / 'tpl', version=OLD))
        cls.release_dir = work / 'release' / f"runtime-{OLD}"
        cls.pin_header = (work / 'pin.h').read_text()

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def release_server(self):
        s = self.server(); base = f"/sysophelper-droid/ps5pcgl/releases/download/runtime-{OLD}/"
        for key, cdn in (('zip', CDN), ('template_zip', TEMPLATE_CDN)):
            s.routes[base + self.release[key]] = dict(kind='redirect', to=f"https://release-assets.githubusercontent.com{cdn}")
            s.routes[cdn] = dict(kind='data', body=(self.release_dir / self.release[key]).read_bytes())
        return s

    def fetch(self, s, pin=None, flags=0):
        return self.run_h('fetch', '127.0.0.1', s.port, self.data, pin or self.pin_file(), flags)

    def test_old_family_pin_fetches_checks_and_repairs(self):
        self.assertEqual(self.release['manifest'], 'ps5steam-runtime.json')
        self.assertIn('#define RUNTIME_PIN_MANIFEST "ps5steam-runtime.json"', self.pin_header)
        # As the published runtime-0.2.0-ps5steam.36: assets ps5pcgl-*-<version>.zip, the manifest inside of the old name.
        self.assertEqual(self.release['zip'], f'ps5pcgl-runtime-{OLD}.zip')
        self.assertEqual(self.release['template_zip'], f'ps5pcgl-template-{OLD}.zip')
        self.assertEqual(self.status()['state'], MISSING)
        s = self.release_server()
        r = self.fetch(s); self.assertEqual((r['rc'], r['stage'], r['downloaded']), (0, STAGE['DONE'], 1), r)
        pw = self.runtime / f'pw-{OLD}'
        self.assertTrue((pw / 'ps5steam-runtime.json').is_file()); self.assertFalse((pw / MANIFEST).exists())
        for mode in (0, 1):
            st = self.status(mode); self.assertEqual((st['state'], st['bad_files'], st['gbe_ok']), (OK, 0, 1), st)
        # Without the manifest key in the pin (an older pin file): the name follows the version.
        self.assertEqual(self.status(1, pin=self.pin_file(manifest=''))['state'], OK)
        # Repair: one file damaged (same size) -> full status CORRUPT -> RUNTIME_FETCH_REPAIR downloads again.
        dll = pw / 'win/wine/lib/wine/x86_64-windows/kernel32.dll'; raw = bytearray(dll.read_bytes()); raw[10] ^= 1; dll.write_bytes(raw)
        st = self.status(1); self.assertEqual((st['state'], st['problem']), (CORRUPT, 5))
        r = self.fetch(s, flags=1); self.assertEqual((r['rc'], r['downloaded'], r['before']['state']), (0, 1, CORRUPT), r)
        self.assertEqual(self.status(1)['state'], OK)
        self.assertEqual(sorted(x.name for x in self.runtime.iterdir()), [f'pw-{OLD}', 'runtime'])
        # A pin naming the other family's manifest for this version: refused before any request.
        n = len(s.requests)
        r = self.fetch(s, pin=self.pin_file(manifest=MANIFEST)); self.assertEqual(r['rc'], E['PIN'], r)
        self.assertEqual(len(s.requests), n)

    def test_pin_header_without_manifest_define(self):
        """Codex verification 2026-12-14: a pin header from before RUNTIME_PIN_MANIFEST (the shipped .36 one, a rollback
        build) still compiles; its built-in pin has an empty manifest name and the app takes the version's family name."""
        work = Path(self.tmp.name) / 'no_manifest'; work.mkdir(exist_ok=True)
        old = '\n'.join(x for x in self.pin_header.splitlines() if not x.startswith('#define RUNTIME_PIN_MANIFEST ')) + '\n'
        self.assertNotIn('RUNTIME_PIN_MANIFEST "', old); self.assertIn('RUNTIME_PIN_MANIFEST_SHA256', old)
        (work / 'runtime_pin_data.h').write_text(old)
        # -include: read before runtime_fetch.c's own #include "runtime_pin_data.h", whose guard then skips the tree's pin.
        self.exe = compile_harness(work / 'runtime_fetch_old_pin', f'-DPS5PCGL_PRIVATE_RUNTIME_VERSION="{OLD}"',
                                   '-include', str(work / 'runtime_pin_data.h'))
        b = self.run_h('builtin')
        self.assertEqual((b['version'], b['manifest'], b['zip']), (OLD, '', self.release['zip']))
        # The built-in pin ("-"): fetch from scratch, then quick and full status, with ps5steam-runtime.json from the family.
        self.assertEqual(self.status(pin='-')['state'], MISSING)
        r = self.fetch(self.release_server(), pin='-'); self.assertEqual((r['rc'], r['stage'], r['downloaded']), (0, STAGE['DONE'], 1), r)
        self.assertTrue((self.runtime / f'pw-{OLD}' / 'ps5steam-runtime.json').is_file())
        for mode in (0, 1):
            st = self.status(mode, pin='-'); self.assertEqual((st['state'], st['bad_files']), (OK, 0), st)
        # The real header of the published .36 (git history, before the define existed) compiles as well.
        try:
            real = subprocess.run(['git', '-C', str(ROOT), 'show', '33fc637:src/runtime_pin_data.h'], capture_output=True,
                                  text=True, check=True).stdout
        except (OSError, subprocess.CalledProcessError):
            self.skipTest('no git history with the .36 pin header here')
        self.assertIn(f'#define RUNTIME_PIN_VERSION "{OLD}"', real); self.assertNotIn('RUNTIME_PIN_MANIFEST "', real)
        (work / 'real36.h').write_text(real)
        self.exe = compile_harness(work / 'runtime_fetch_real36', f'-DPS5PCGL_PRIVATE_RUNTIME_VERSION="{OLD}"',
                                   '-include', str(work / 'real36.h'))
        b = self.run_h('builtin')
        self.assertEqual((b['version'], b['manifest'], b['zip']), (OLD, '', f'ps5pcgl-runtime-{OLD}.zip'))
        self.assertTrue(b['url'].endswith(f'/runtime-{OLD}/ps5pcgl-runtime-{OLD}.zip'), b)


if __name__ == '__main__':
    unittest.main()
