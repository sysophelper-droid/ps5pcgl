"""scripts/runtime_deploy.py against a local fake FTP server, a fake web file manager (HTTP) and a fake
ShadowMountPlus API."""
import hashlib
import http.server
import io
import json
import os
from pathlib import Path
import shutil
import socket
import socketserver
import subprocess
import sys
import tempfile
import threading
import unittest
from unittest import mock
import urllib.parse
import zipfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))
import runtime_deploy as rd

VERSION = "0.2.0-ps5steam.1"
FORK_EBOOT = b"fork eboot " * 50


class FakeFtp:
    """Single-root FTP server: USER PASS TYPE SYST PWD CWD MKD PASV REST STOR RETR SIZE LIST MLSD SITE QUIT.
    Knobs simulate PS5 servers: no MLSD, no REST, no SITE CHMOD, dropped or corrupted transfers."""

    def __init__(self, root):
        self.root = Path(root)
        self.commands, self.lock = [], threading.Lock()
        self.mlsd = self.rest = self.chmod = True
        self.drop = {}      # remote path -> bytes kept before the connection dies (once)
        self.corrupt = {}   # remote path -> number of uploads stored with a flipped byte
        self.passwords = []
        fake = self

        class Handler(socketserver.StreamRequestHandler):
            def handle(self):
                fake.session(self)

        socketserver.ThreadingTCPServer.allow_reuse_address = True
        self.server = socketserver.ThreadingTCPServer(("127.0.0.1", 0), Handler)
        self.server.daemon_threads = True
        self.port = self.server.server_address[1]
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def close(self):
        self.server.shutdown()
        self.server.server_close()

    def local(self, path):
        target = (self.root / path.lstrip("/")).resolve()
        if not str(target).startswith(str(self.root.resolve())):
            raise PermissionError(path)
        return target

    def verbs(self):
        with self.lock:
            return [c.split(" ", 1)[0] for c in self.commands]

    def session(self, handler):
        out = handler.wfile
        reply = lambda text: out.write((text + "\r\n").encode())
        reply("220 fake ftpsrv")
        data, offset = None, 0
        try:
            while True:
                line = handler.rfile.readline()
                if not line:
                    return
                line = line.decode().rstrip("\r\n")
                verb, _, arg = line.partition(" ")
                verb = verb.upper()
                with self.lock:
                    self.commands.append(line if verb != "PASS" else "PASS ***")
                if verb == "USER":
                    reply("331 password")
                elif verb == "PASS":
                    self.passwords.append(arg)
                    reply("230 ok")
                elif verb in ("TYPE", "NOOP"):
                    reply("200 ok")
                elif verb == "SYST":
                    reply("215 UNIX Type: L8")
                elif verb == "PWD":
                    reply('257 "/"')
                elif verb == "QUIT":
                    reply("221 bye")
                    return
                elif verb == "CWD":
                    reply("250 ok" if self.local(arg).is_dir() else "550 no")
                elif verb == "MKD":
                    path = self.local(arg)
                    if path.exists() or not path.parent.is_dir():
                        reply("550 exists")
                    else:
                        path.mkdir()
                        reply(f'257 "{arg}"')
                elif verb == "PASV":
                    if data:
                        data.close()
                    data = socket.socket()
                    data.bind(("127.0.0.1", 0))
                    data.listen(1)
                    data.settimeout(5)
                    port = data.getsockname()[1]
                    reply(f"227 Entering Passive Mode (127,0,0,1,{port >> 8},{port & 255})")
                elif verb == "REST":
                    if self.rest:
                        offset = int(arg)
                        reply("350 ok")
                    else:
                        reply("502 REST not implemented")
                elif verb == "SIZE":
                    path = self.local(arg)
                    reply(f"213 {path.stat().st_size}" if path.is_file() else "550 no")
                elif verb == "SITE":
                    words = arg.split(" ", 2)
                    if self.chmod and len(words) == 3 and words[0].upper() == "CHMOD" and self.local(words[2]).is_file():
                        os.chmod(self.local(words[2]), int(words[1], 8))
                        reply("200 ok")
                    else:
                        reply("500 unknown SITE command")
                elif verb in ("STOR", "RETR", "LIST", "MLSD"):
                    if verb == "MLSD" and not self.mlsd:
                        reply("500 unknown command")
                        continue
                    path = self.local(arg)
                    if verb in ("LIST", "MLSD") and not path.is_dir() or verb == "RETR" and not path.is_file():
                        reply("550 no such file")
                        if data:
                            data.close()
                        data = None
                        continue
                    if verb == "STOR" and not path.parent.is_dir():
                        reply("553 no folder")
                        continue
                    reply("150 opening")
                    connection, _ = data.accept()
                    data.close()
                    data = None
                    if not self.transfer(verb, arg, path, connection, offset):
                        handler.connection.close()
                        return
                    offset = 0
                    reply("226 done")
                else:
                    reply("502 not implemented")
        finally:
            if data:
                data.close()

    def transfer(self, verb, arg, path, connection, offset):
        with connection:
            if verb == "STOR":
                mode = "r+b" if offset and path.exists() else "wb"
                with open(path, mode) as handle:
                    handle.seek(offset)
                    handle.truncate()
                    limit = self.drop.pop(arg, None)
                    written = 0
                    while True:
                        chunk = connection.recv(65536)
                        if not chunk:
                            break
                        if limit is not None and written + len(chunk) >= limit:
                            handle.write(chunk[:limit - written])
                            return False  # both connections die mid-transfer
                        handle.write(chunk)
                        written += len(chunk)
                if self.corrupt.get(arg):
                    self.corrupt[arg] -= 1
                    content = bytearray(path.read_bytes())
                    content[0] ^= 0xFF
                    path.write_bytes(bytes(content))
            elif verb == "RETR":
                connection.sendall(path.read_bytes()[offset:])
            else:
                lines = []
                for child in sorted(path.iterdir()):
                    stat = child.stat()
                    if verb == "MLSD":
                        kind = "dir" if child.is_dir() else "file"
                        lines.append(f"type={kind};size={stat.st_size};UNIX.mode={stat.st_mode & 0o777:04o}; {child.name}")
                    else:
                        bits = "".join(c if stat.st_mode & (1 << (8 - i)) else "-" for i, c in enumerate("rwxrwxrwx"))
                        lines.append(f"{'d' if child.is_dir() else '-'}{bits} 1 root wheel {stat.st_size:>8} Oct 25 12:00 {child.name}")
                connection.sendall("".join(line + "\r\n" for line in lines).encode())
        return True


def write_zip(path, members):
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as archive:
        for name, (data, mode) in members.items():
            info = zipfile.ZipInfo(name, (1980, 1, 1, 0, 0, 0))
            info.external_attr = (0o100000 | mode) << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            archive.writestr(info, data)
    return hashlib.sha256(path.read_bytes()).hexdigest()


def manifest(files, dirs=None):
    entries = [{"path": name, "sha256": hashlib.sha256(data).hexdigest(), "size": len(data), "exec": bool(mode & 0o111)}
               for name, (data, mode) in sorted(files.items())]
    document = {"format": "ps5steam-runtime/1", "version": VERSION, "files": entries}
    if dirs is not None:
        document["dirs"] = dirs
    return json.dumps(document).encode()


class Fixture:
    """A miniature .toolchain/runtime: package/<version> and template-build/."""

    def __init__(self, folder, version=VERSION):
        """version 0.2.0-ps5pcgl.N: the new family's names (ps5pcgl-runtime.json, ps5pcgl/ roots, docs/REBRAND.md)."""
        self.folder = Path(folder)
        runtime = self.runtime = self.folder / "runtime"
        family = rd.runtime_family(version)
        title = {"eboot.bin": (FORK_EBOOT, 0o755), "sce_module/libc.prx": (b"shim" * 100, 0o755),
                 "win/wine/lib/wine/x86_64-unix/ntdll.prx": (os.urandom(300000), 0o755),
                 "win/Program Files/readme.txt": (b"text with spaces in its folder", 0o644),
                 "LICENSE": (b"license", 0o644)}
        gbe = {"steam_api64.dll": (b"gbe dll" * 30, 0o644)}
        members = {f"homebrew/PPSA99995/{name}": value for name, value in title.items()}
        members[f"homebrew/PPSA99995/{family}-runtime.json"] = (manifest(title), 0o644)
        members.update({f"{family}/runtime/gbe/release-1/{name}": value for name, value in gbe.items()})
        members[f"{family}/runtime/gbe/release-1/gbe.json"] = (manifest(gbe), 0o644)
        self.members = dict(members)
        package = runtime / "package" / version
        package.mkdir(parents=True)
        name = f"{family}-runtime-{version}.zip"
        digest = write_zip(package / name, members)
        (package / "package.json").write_text(json.dumps({
            "format": "ps5steam-runtime-package/1", "version": version, "zip": name, "zip_sha256": digest,
            "zip_root": "/data", "eboot": "fork", "eboot_sha256": hashlib.sha256(FORK_EBOOT).hexdigest(),
            "gbe": {"tag": "release-1", "dir": f"{family}/runtime/gbe/release-1"}, "template_version": version}))
        (package / "SHA256SUMS").write_text(f"{digest}  {name}\n")
        prefix = {"drive_c/windows/system32/kernel32.dll": (os.urandom(5000), 0o644), "system.reg": (b"REGEDIT4", 0o644)}
        base = f"{family}/runtime/template/{version}/"
        template = {base + name: value for name, value in prefix.items()}
        template[base + "template.json"] = (manifest(prefix, dirs=["drive_c", "drive_c/users/Public", "drive_c/windows",
                                                                    "drive_c/windows/system32"]), 0o644)
        self.members.update(template)
        build = runtime / "template-build"
        build.mkdir()
        name = f"{family}-template-{version}.zip"
        digest = write_zip(build / name, template)
        (build / "SHA256SUMS").write_text(f"{digest}  {name}\n")
        self.lock = self.folder / "UPSTREAM.json"
        self.lock.write_text(json.dumps({"fork": {"runtime_version": version,
                                                  "eboot_sha256": hashlib.sha256(FORK_EBOOT).hexdigest()},
                                         "build": {"template": {"reference_zip_sha256": digest}}}))
        self.state = self.folder / "state.json"


def round_trip(test, deploy):
    """Codex review 2026-12-14: standalone .33 -> .37 -> .33 into the same PPSA99995. After each verified deploy the other
    family's manifest is retired (overwritten with runtime_deploy.retirement, never deleted or renamed); the deployed
    one is byte for byte the package's; nothing is retired on a dry run or when there is nothing to retire."""
    tmp = Path(test.tmp.name)
    old, new = Fixture(tmp / "f33", "0.2.0-ps5steam.33"), Fixture(tmp / "f37", "0.2.0-ps5pcgl.37")
    title = test.console / "data/homebrew/PPSA99995"
    def run(fixture, **kwargs):
        return deploy(runtime=fixture.runtime, lock=fixture.lock, state_path=tmp / "state.json", **kwargs)
    def manifests():
        return {name: (title / name).read_bytes() for name in rd.RUNTIME_MANIFESTS if (title / name).exists()}
    report = run(old)
    test.assertNotIn("retired", report)
    test.assertEqual(manifests(), {"ps5steam-runtime.json": old.members["homebrew/PPSA99995/ps5steam-runtime.json"][0]})
    report = run(new, dry_run=True)
    test.assertEqual((report.get("retire"), report.get("retired")), (1, None))
    test.assertEqual(set(manifests()), {"ps5steam-runtime.json"})
    report = run(new)
    test.assertEqual(report["retired"], 1)
    test.assertEqual(manifests(), {"ps5pcgl-runtime.json": new.members["homebrew/PPSA99995/ps5pcgl-runtime.json"][0],
                                   "ps5steam-runtime.json": rd.retirement("ps5pcgl-runtime.json")})
    test.assertNotIn("version", json.loads(manifests()["ps5steam-runtime.json"]))
    test.assertNotIn("retired", run(new))                              # nothing left to retire
    report = run(old)                                                  # rollback
    test.assertEqual(report["retired"], 1)
    test.assertEqual(manifests(), {"ps5steam-runtime.json": old.members["homebrew/PPSA99995/ps5steam-runtime.json"][0],
                                   "ps5pcgl-runtime.json": rd.retirement("ps5steam-runtime.json")})
    for name, (data, _) in old.members.items():
        if name.startswith("homebrew/"):
            test.assertEqual((test.console / "data" / name).read_bytes(), data, name)
    # In-title runtimes have a pw-<version>/ of their own: retire_manifests leaves them alone.
    test.assertEqual(rd.retire_manifests(None, [({"name": "runtime", "in_title": True, "version": "0.2.0-ps5pcgl.37"}, [], [])],
                                         {}, {}, {}, print), [])


class FakeFileManager:
    """The console web file manager (port 8888) as main.js and .toolchain/reference/web-file-manager use it:
    /api/list, /api/mkdir, /api/upload/prepare + /api/upload-file + /api/upload/finish, /api/cancel, /api/chmod
    (a task), /api/tasks, GET/HEAD /fs. While a task is active everything but /api/tasks, /api/cancel,
    /api/upload-file and /api/upload/finish answers 409, like has_active_task() on the console.
    Knobs: drop (remote path -> bytes kept before the connection dies, once), busy (next N requests 409),
    chmod_polls (/api/tasks answers before a chmod ends), refuse (paths whose upload is refused), mode."""

    def __init__(self, root):
        self.root = Path(root)
        self.requests, self.uploads, self.tasks, self.lock = [], [], {}, threading.Lock()
        self.drop, self.refuse, self.busy, self.chmod_polls, self.mode, self.next_id = {}, set(), 0, 2, 0o644, 1
        fake = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                fake.handle(self, "GET")

            def do_POST(self):
                fake.handle(self, "POST")

            def do_HEAD(self):
                fake.handle(self, "HEAD")

            def log_message(self, *args):
                pass

        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.server.daemon_threads = True
        self.port = self.server.server_address[1]
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def close(self):
        self.server.shutdown()
        self.server.server_close()

    def local(self, path):
        target = (self.root / path.lstrip("/")).resolve()
        if not str(target).startswith(str(self.root.resolve())):
            raise PermissionError(path)
        return target

    def routes(self, *methods):
        with self.lock:
            return [route for method, route in self.requests if not methods or method in methods]

    def active(self):
        return any(task["state"] in ("queued", "running") for task in self.tasks.values())

    @staticmethod
    def send(handler, status, document=None, body=None, length=None):
        data = json.dumps(document).encode() if document is not None else body or b""
        handler.send_response(status)
        handler.send_header("Content-Type", "application/json" if document is not None else "application/octet-stream")
        handler.send_header("Content-Length", str(len(data) if length is None else length))
        handler.end_headers()
        if handler.command != "HEAD":
            handler.wfile.write(data)

    def handle(self, handler, method):
        url = urllib.parse.urlsplit(handler.path)
        query = {k: v[0] for k, v in urllib.parse.parse_qs(url.query).items()}
        route = url.path
        with self.lock:
            self.requests.append((method, route))
        if route == "/api/upload-file":
            return self.upload_file(handler)
        length = int(handler.headers.get("Content-Length") or 0)
        form = {k: v[0] for k, v in urllib.parse.parse_qs(handler.rfile.read(length).decode()).items()} if length else {}
        error = lambda status, text: self.send(handler, status, {"ok": False, "error": text})
        with self.lock:
            if route == "/api/tasks":
                listed = []
                for task in list(self.tasks.values()):
                    if task["op"] == "chmod" and task["state"] == "running":
                        task["polls"] -= 1
                        if task["polls"] <= 0:
                            os.chmod(self.local(task["path"]), task["mode"])
                            task["state"] = "done"
                    listed.append({"id": task["id"], "op": task["op"], "state": task["state"]})
                    if task["state"] not in ("queued", "running"):
                        task["reported"] += 1
                        if task["reported"] > 1:
                            del self.tasks[task["id"]]
                return self.send(handler, 200, {"ok": True, "tasks": listed, "completion": None})
            if route == "/api/cancel":
                task = self.tasks.get(int(query.get("id", 0)))
                if not task or task["state"] not in ("queued", "running"):
                    return error(404, "active task not found")
                task["state"] = "canceled"
                return self.send(handler, 200, {"ok": True})
            if route == "/api/upload/finish":
                task = self.tasks.get(int(query.get("task_id", 0)))
                if task and task["state"] == "running":
                    task["state"] = "done"
                return self.send(handler, 200, {"ok": True})
            if self.busy:
                self.busy -= 1
                return error(409, "another task is running")
            if self.active():
                return error(409, "another task is running")
        if route == "/api/list":
            path = self.local(query.get("path", "/"))
            if not path.is_dir():
                return error(404, None)
            entries = []
            for child in sorted(path.iterdir()):
                stat = child.lstat()
                entries.append({"name": child.name, "path": query["path"].rstrip("/") + "/" + child.name,
                                "type": "d" if child.is_dir() else "-", "mode": stat.st_mode & 0o7777,
                                "size": stat.st_size, "mtime": int(stat.st_mtime)})
            return self.send(handler, 200, {"ok": True, "path": query["path"], "entries": entries})
        if route == "/fs":
            path = self.local(query.get("path", ""))
            if not path.is_file():
                return error(404, "file not found")
            data = path.read_bytes()
            return self.send(handler, 200, body=data, length=len(data))
        if method != "POST":
            return error(405, "invalid method")
        if route == "/api/mkdir":
            target = self.local(query["path"]) / query["name"]
            if target.exists() or not target.parent.is_dir():
                return error(500, None)
            target.mkdir()
            return self.send(handler, 200, {"ok": True})
        if route == "/api/upload/prepare":
            folder, rels, sizes = form.get("path", ""), form.get("rels", "").split("\n"), form.get("sizes", "").split("\n")
            if (form.get("count") != str(len(rels)) or len(sizes) != len(rels) or form.get("overwrite") != "1"
                    or form.get("src") != rels[0] or form.get("total") != str(sum(int(x) for x in sizes))):
                return error(400, "invalid upload")
            if not self.local(folder).is_dir():
                return error(404, "destination not found")
            if folder + "/" + rels[0] in self.refuse:
                return error(403, "permission denied")
            with self.lock:
                task_id, self.next_id = self.next_id, self.next_id + 1
                self.tasks[task_id] = {"id": task_id, "op": "upload", "state": "running", "reported": 0,
                                       "path": folder + "/" + rels[0], "size": int(sizes[0])}
            return self.send(handler, 200, {"ok": True, "task_id": task_id})
        if route == "/api/chmod":
            paths, mode = form.get("paths", "").split("\n"), form.get("mode", "")
            if len(mode) != 4 or mode[0] != "0" or any(c not in "01234567" for c in mode[1:]):
                return error(400, "invalid permission mode")
            if not all(self.local(p).exists() for p in paths) or form.get("recursive") != "0":
                return error(400, "invalid path")
            with self.lock:
                task_id, self.next_id = self.next_id, self.next_id + 1
                self.tasks[task_id] = {"id": task_id, "op": "chmod", "state": "running", "reported": 0,
                                       "path": paths[0], "mode": int(mode, 8), "polls": self.chmod_polls}
            return self.send(handler, 200, {"ok": True, "task_id": task_id})
        return error(404, "unknown api")

    def upload_file(self, handler):
        headers = handler.headers
        task = self.tasks.get(int(headers.get("X-WFM-Task-ID") or 0))
        folder = urllib.parse.unquote(headers.get("X-WFM-Path", ""))
        rel = urllib.parse.unquote(headers.get("X-WFM-Rel", ""))
        size = int(headers.get("Content-Length") or 0)
        remote = folder + "/" + rel
        if (not task or task["state"] != "running" or task["path"] != remote or headers.get("X-WFM-Size") != str(size)
                or size != task["size"] or headers.get("X-WFM-Overwrite") != "1"):
            handler.rfile.read(size)
            return self.send(handler, 400, {"ok": False, "error": "upload mismatch"})
        with self.lock:
            self.uploads.append(remote)
            limit = self.drop.pop(remote, None)
        path = self.local(remote)
        with open(path, "wb") as handle:
            left = size if limit is None else min(limit, size)
            while left:
                chunk = handler.rfile.read(min(65536, left))
                if not chunk:
                    break
                handle.write(chunk)
                left -= len(chunk)
        os.chmod(path, self.mode)
        if limit is not None:
            handler.close_connection = True
            handler.connection.shutdown(socket.SHUT_RDWR)  # the connection dies mid-upload; the task stays running
            return
        self.send(handler, 200, {"ok": True})


class SmpFake:
    def __init__(self, games):
        self.games, self.requests = games, []
        fake = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def do_POST(self):
                body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
                fake.requests.append((self.path, body))
                answer = {"status": 0, "games": fake.games} if self.path == "/api/v1/games" else {"status": 0}
                data = json.dumps(answer).encode()
                self.send_response(200)
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)

            def log_message(self, *args):
                pass

        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.port = self.server.server_address[1]
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def close(self):
        self.server.shutdown()
        self.server.server_close()


class RuntimeDeployTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.fixture = Fixture(Path(self.tmp.name) / "host")
        self.console = Path(self.tmp.name) / "console"
        (self.console / "data/homebrew").mkdir(parents=True)
        self.ftp = FakeFtp(self.console)
        self.addCleanup(self.ftp.close)
        self.log = []

    def deploy(self, **kwargs):
        options = dict(port=self.ftp.port, runtime=self.fixture.runtime, lock=self.fixture.lock,
                       state_path=self.fixture.state, smp=False, timeout=5, log=self.log.append)
        options.update(kwargs)
        return rd.deploy("127.0.0.1", **options)

    def assert_console_matches(self):
        for name, (data, mode) in self.fixture.members.items():
            path = self.console / "data" / rd.console_name(name)
            self.assertEqual(path.read_bytes(), data, name)
            if mode & 0o111:
                self.assertEqual(path.stat().st_mode & 0o777, 0o755, name)

    def stored(self):
        return [c[5:] for c in self.ftp.commands if c.startswith("STOR ")]

    def test_full_deploy_uploads_verifies_and_marks_executables(self):
        report = self.deploy()
        self.assert_console_matches()
        self.assertEqual(report["upload"], len(self.fixture.members))
        self.assertEqual(report["exec_ok"], 3)
        self.assertTrue((self.console / "data/ps5pcgamelauncher-runtime/runtime/template" / VERSION / "drive_c/users/Public").is_dir())
        verbs = self.ftp.verbs()
        self.assertEqual(verbs.count("RETR"), len(self.fixture.members))  # sha verification by re-download
        self.assertFalse({"DELE", "RNFR", "RNTO", "RMD", "APPE"} & set(verbs))
        stored = self.stored()
        runtime = [p for p in stored if "/template/" not in p]
        self.assertEqual(sorted(runtime[-2:]), ["/data/homebrew/PPSA99995/ps5steam-runtime.json",
                                                "/data/ps5pcgamelauncher-runtime/runtime/gbe/release-1/gbe.json"])
        self.assertTrue(stored[-1].endswith("/template.json"))
        self.assertLess(max(stored.index(p) for p in runtime), stored.index(stored[-1]))
        state = json.loads(self.fixture.state.read_text())["targets"][f"127.0.0.1:{self.ftp.port}"]
        self.assertEqual(len(state), len(self.fixture.members))
        self.assertEqual(self.ftp.passwords, ["anonymous@"])  # ftplib's anonymous default
        self.assertEqual(report["transport"], "ftp")  # auto: FTP answers, no HTTP fallback

    def test_standalone_round_trip_retires_the_other_manifest(self):
        round_trip(self, self.deploy)
        self.assertFalse({"DELE", "RNFR", "RNTO", "RMD"} & set(self.ftp.verbs()))

    def test_runtime_folder_follows_the_app(self):
        """Item 67: before the app's first start after the update only /data/ps5steam-runtime exists:
        the files go there (the app renames it with the rest); afterwards the new folder is used."""
        (self.console / "data/ps5steam-runtime/runtime").mkdir(parents=True)
        report = self.deploy()
        self.assertEqual(report["runtime_dir"], "/data/ps5steam-runtime")
        for name, (data, _) in self.fixture.members.items():
            self.assertEqual((self.console / "data" / rd.console_name(name, "ps5steam-runtime")).read_bytes(), data, name)
        self.assertFalse((self.console / "data/ps5pcgamelauncher-runtime").exists())
        self.assertTrue(any("ps5steam-runtime" in line for line in self.log))
        (self.console / "data/ps5steam-runtime").rename(self.console / "data/ps5pcgamelauncher-runtime")
        report = self.deploy()
        self.assertEqual((report["runtime_dir"], report.get("upload", 0)), ("/data/ps5pcgamelauncher-runtime", 0))
        self.assert_console_matches()
        self.assertEqual([rd.runtime_folder(x) for x in ({}, {"ps5steam-runtime": 1},
                          {"ps5steam-runtime": 1, "ps5pcgamelauncher-runtime": 1})],
                         ["ps5pcgamelauncher-runtime", "ps5steam-runtime", "ps5pcgamelauncher-runtime"])
        self.assertEqual(rd.console_name("ps5pcgamelauncher/runtime/gbe/x"), "ps5pcgamelauncher-runtime/runtime/gbe/x")
        self.assertEqual(rd.console_name("homebrew/PPSA99995/eboot.bin"), "homebrew/PPSA99995/eboot.bin")

    def test_second_run_sends_nothing_and_recheck_only_reads(self):
        self.deploy()
        before = len(self.ftp.commands)
        report = self.deploy()
        verbs = self.ftp.verbs()[before:]
        self.assertNotIn("STOR", verbs)
        self.assertNotIn("RETR", verbs)
        self.assertNotIn("MKD", verbs)
        self.assertEqual(report["kept"], len(self.fixture.members))
        before = len(self.ftp.commands)
        report = self.deploy(recheck=True)
        verbs = self.ftp.verbs()[before:]
        self.assertNotIn("STOR", verbs)
        self.assertEqual(verbs.count("RETR"), len(self.fixture.members))

    def test_dropped_connection_resumes_with_rest(self):
        target = "/data/homebrew/PPSA99995/win/wine/lib/wine/x86_64-unix/ntdll.prx"
        self.ftp.drop[target] = 120000
        report = self.deploy()
        self.assert_console_matches()
        self.assertEqual(report["reconnects"], 1)
        self.assertEqual(report["resume"], 1)
        self.assertIn("REST 120000", self.ftp.commands)
        # Completed transfers only: the resumed file sends just the missing tail.
        self.assertEqual(report["bytes"], sum(len(d) for d, _ in self.fixture.members.values()) - 120000)

    def test_server_without_rest_gets_a_full_upload(self):
        target = "/data/homebrew/PPSA99995/win/wine/lib/wine/x86_64-unix/ntdll.prx"
        self.ftp.rest = False
        self.ftp.drop[target] = 70000
        report = self.deploy()
        self.assert_console_matches()
        self.assertEqual(report["rest_refused"], 1)

    def test_interrupted_run_is_resumed_by_the_next_one(self):
        target = "/data/homebrew/PPSA99995/win/wine/lib/wine/x86_64-unix/ntdll.prx"
        self.ftp.drop[target] = 100000
        with self.assertRaisesRegex(rd.DeployError, "wznowic"):
            self.deploy(retries=1)
        self.assertFalse((self.console / "data/homebrew/PPSA99995/ps5steam-runtime.json").exists())
        report = self.deploy()
        self.assert_console_matches()
        self.assertEqual(report["resume"], 1)
        self.assertLess(report["bytes"], sum(len(d) for d, _ in self.fixture.members.values()))

    def test_corrupted_upload_is_detected_and_sent_again(self):
        target = "/data/ps5pcgamelauncher-runtime/runtime/gbe/release-1/steam_api64.dll"
        self.ftp.corrupt[target] = 1
        report = self.deploy()
        self.assert_console_matches()
        self.assertEqual(report["reuploaded"], 1)
        self.ftp.corrupt[target] = 5
        (self.console / target.lstrip("/")).write_bytes(b"x")
        with self.assertRaisesRegex(rd.DeployError, "Weryfikacja"):
            self.deploy()

    def test_same_size_but_different_remote_file_is_replaced(self):
        self.deploy()
        path = self.console / "data/homebrew/PPSA99995/LICENSE"
        path.write_bytes(b"LICENSE")  # same size, other bytes
        self.fixture.state.unlink()
        report = self.deploy(verify="size")
        self.assertEqual(path.read_bytes(), b"LICENSE")  # size mode cannot see it (documented)
        self.assertNotIn("upload", report)
        report = self.deploy()
        self.assertEqual(path.read_bytes(), b"license")
        self.assertEqual(report["upload"], 1)

    def test_dry_run_never_writes(self):
        report = rd.deploy(None, dry_run=True, runtime=self.fixture.runtime, lock=self.fixture.lock,
                           state_path=self.fixture.state, log=self.log.append)
        self.assertEqual(report["files"], len(self.fixture.members))
        self.assertFalse(self.ftp.commands)
        report = self.deploy(dry_run=True)
        self.assertEqual(report["upload"], len(self.fixture.members))
        self.assertFalse({"STOR", "MKD", "SITE", "RETR"} & set(self.ftp.verbs()))
        self.assertFalse(self.fixture.state.exists())
        self.assertEqual(list((self.console / "data").rglob("*")), [self.console / "data/homebrew"])

    def test_list_fallback_and_missing_site_chmod(self):
        self.ftp.mlsd = False
        self.ftp.chmod = False
        report = self.deploy()
        for name, (data, _) in self.fixture.members.items():
            self.assertEqual((self.console / "data" / rd.console_name(name)).read_bytes(), data)
        self.assertEqual(report["exec_failed"], 3)
        self.assertIn("LIST", self.ftp.verbs())
        self.assertTrue(any("REPAIR_EXEC" in line for line in self.log))
        before = len(self.ftp.commands)
        self.ftp.chmod = True
        report = self.deploy()
        self.assertNotIn("STOR", self.ftp.verbs()[before:])
        self.assert_console_matches()

    def test_only_one_part_and_password_from_environment(self):
        with mock.patch.dict(os.environ, {"FTP_SECRET": "s3cret"}), mock.patch("sys.stdout", new_callable=io.StringIO):
            code = rd.main(["--host", "127.0.0.1", "--port", str(self.ftp.port), "--only", "template", "--no-smp",
                            "--password-env", "FTP_SECRET", "--runtime-dir", str(self.fixture.runtime),
                            "--lock", str(self.fixture.lock), "--state", str(self.fixture.state)])
        self.assertEqual(code, 0)
        self.assertEqual(self.ftp.passwords, ["s3cret"])
        self.assertNotIn("s3cret", "".join(self.ftp.commands))
        self.assertFalse((self.console / "data/homebrew/PPSA99995").exists())
        self.assertTrue((self.console / "data/ps5pcgamelauncher-runtime/runtime/template" / VERSION / "template.json").is_file())

    def test_default_port_is_ftpsrv_and_configurable(self):
        self.assertEqual(rd.FTP_PORT, 2121)
        with mock.patch.object(rd, "deploy") as deploy, mock.patch.dict(os.environ):
            os.environ.pop("PS5_FTP_PORT", None)
            rd.main(["--dry-run"])
            self.assertEqual(deploy.call_args.args[1], 2121)
            with mock.patch.dict(os.environ, {"PS5_FTP_PORT": "1337"}):
                rd.main(["--dry-run"])
            self.assertEqual(deploy.call_args.args[1], 1337)
        with mock.patch("sys.stdout", new_callable=io.StringIO), mock.patch("sys.stderr", new_callable=io.StringIO) as err:
            self.assertEqual(rd.main(["--host", "127.0.0.1", "--port", "1", "--transport", "ftp", "--no-smp", "--runtime-dir",
                                      str(self.fixture.runtime), "--lock", str(self.fixture.lock),
                                      "--state", str(self.fixture.state), "--timeout", "2"]), 1)
        self.assertIn("porcie 1", err.getvalue())

    def test_runs_with_the_system_python(self):
        python = "/usr/bin/python3"
        self.assertTrue(Path(python).exists(), "macOS host: /usr/bin/python3 is the documented interpreter")
        run = subprocess.run([python, "-I", str(ROOT / "scripts/runtime_deploy.py"), "--host", "127.0.0.1",
                              "--port", str(self.ftp.port), "--no-smp", "--runtime-dir", str(self.fixture.runtime),
                              "--lock", str(self.fixture.lock), "--state", str(self.fixture.state)],
                             capture_output=True, text=True, timeout=120)
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertNotIn("Uwaga", run.stderr)
        self.assert_console_matches()


class HttpTransportTests(unittest.TestCase):
    """--transport http (and auto when FTP refuses): the same plan through the web file manager."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.fixture = Fixture(Path(self.tmp.name) / "host")
        self.console = Path(self.tmp.name) / "console"
        (self.console / "data/homebrew").mkdir(parents=True)
        self.wfm = FakeFileManager(self.console)
        self.addCleanup(self.wfm.close)
        self.log = []

    def deploy(self, **kwargs):
        options = dict(runtime=self.fixture.runtime, lock=self.fixture.lock, state_path=self.fixture.state, smp=False,
                       timeout=5, log=self.log.append, transport="http", http_port=self.wfm.port, busy_wait=10)
        options.update(kwargs)
        return rd.deploy("127.0.0.1", **options)

    def assert_console_matches(self):
        for name, (data, mode) in self.fixture.members.items():
            path = self.console / "data" / rd.console_name(name)
            self.assertEqual(path.read_bytes(), data, name)
            if mode & 0o111:
                self.assertEqual(path.stat().st_mode & 0o777, 0o755, name)

    def total(self):
        return sum(len(data) for data, _ in self.fixture.members.values())

    def test_full_plan_over_http(self):
        self.wfm.busy = 3   # the console is still busy with another task at the start
        report = self.deploy()
        self.assert_console_matches()
        self.assertEqual(report["transport"], "http")
        self.assertEqual(report["upload"], len(self.fixture.members))
        self.assertEqual(report["exec_ok"], 3)
        self.assertEqual(report["bytes"], self.total())
        self.assertTrue((self.console / "data/ps5pcgamelauncher-runtime/runtime/template" / VERSION / "drive_c/users/Public").is_dir())
        routes = self.wfm.routes()
        self.assertEqual(routes.count("/api/chmod"), 3)
        self.assertEqual(routes.count("/api/upload/prepare"), len(self.fixture.members))
        self.assertEqual(self.wfm.routes("GET").count("/fs"), len(self.fixture.members))  # SHA-256 of each upload
        self.assertFalse({"/api/rename", "/api/delete", "/api/move", "/api/copy", "/api/cancel"} & set(routes))
        uploads = self.wfm.uploads
        runtime = [p for p in uploads if "/template/" not in p]
        self.assertEqual(sorted(runtime[-2:]), ["/data/homebrew/PPSA99995/ps5steam-runtime.json",
                                                "/data/ps5pcgamelauncher-runtime/runtime/gbe/release-1/gbe.json"])
        self.assertTrue(uploads[-1].endswith("/template.json"))
        self.assertLess(max(uploads.index(p) for p in runtime), uploads.index(uploads[-1]))
        state = json.loads(self.fixture.state.read_text())["targets"][f"127.0.0.1:{rd.FTP_PORT}"]
        self.assertEqual(len(state), len(self.fixture.members))  # same key as FTP: one console
        self.assertTrue(self.wfm.routes("HEAD"))  # size from HEAD /fs after the one cross-check
        before = len(self.wfm.requests)
        report = self.deploy()
        later = [route for _, route in self.wfm.requests[before:]]
        self.assertEqual(report["kept"], len(self.fixture.members))
        self.assertFalse({"/api/upload/prepare", "/api/mkdir", "/api/chmod", "/fs"} & set(later))

    def test_standalone_round_trip_retires_the_other_manifest(self):
        round_trip(self, self.deploy)
        self.assertFalse({"/api/rename", "/api/delete", "/api/move"} & set(self.wfm.routes()))

    def test_auto_uses_the_file_manager_when_ftp_refuses(self):
        report = self.deploy(port=1, transport="auto")
        self.assertEqual(report["transport"], "http")
        self.assert_console_matches()
        self.assertTrue(any("odrzuca" in line and str(self.wfm.port) in line for line in self.log))
        self.wfm.close()
        with self.assertRaisesRegex(rd.DeployError, "porcie 1 i menedzer plikow HTTP na porcie"):
            self.deploy(port=1, transport="auto")

    def test_interrupted_upload_is_sent_again_whole(self):
        target = "/data/homebrew/PPSA99995/win/wine/lib/wine/x86_64-unix/ntdll.prx"
        self.wfm.drop[target] = 120000
        report = self.deploy()
        self.assert_console_matches()
        self.assertEqual(report["reconnects"], 1)
        self.assertEqual(report["resume"], 1)   # partial file found, replaced by a whole upload (no offset in the API)
        self.assertEqual(report["bytes"], self.total())
        self.assertEqual(self.wfm.uploads.count(target), 2)
        self.assertIn("/api/cancel", self.wfm.routes())   # the dead upload task is cancelled, as main.js does
        self.assertTrue(any("przerwane" in line for line in self.log))

    def test_interrupted_run_is_finished_by_the_next_one(self):
        target = "/data/homebrew/PPSA99995/win/wine/lib/wine/x86_64-unix/ntdll.prx"
        self.wfm.drop[target] = 100000
        with self.assertRaisesRegex(rd.DeployError, "wznowic"):
            self.deploy(retries=1)
        self.assertFalse((self.console / "data/homebrew/PPSA99995/ps5steam-runtime.json").exists())
        self.assertEqual((self.console / target.lstrip("/")).stat().st_size, 100000)
        report = self.deploy()
        self.assert_console_matches()
        self.assertEqual(report["resume"], 1)
        self.assertLess(report["upload"], len(self.fixture.members))   # verified files of the first run are kept

    def test_dry_run_only_reads(self):
        report = self.deploy(dry_run=True)
        self.assertEqual(report["upload"], len(self.fixture.members))
        self.assertEqual(set(self.wfm.routes()), {"/api/tasks", "/api/list"})
        self.assertFalse(self.wfm.routes("POST"))
        self.assertFalse(self.fixture.state.exists())
        self.assertEqual(list((self.console / "data").rglob("*")), [self.console / "data/homebrew"])

    def test_refused_write_stops_at_once(self):
        self.wfm.refuse.add("/data/homebrew/PPSA99995/LICENSE")
        with self.assertRaisesRegex(rd.DeployError, "odrzucil zapis /data/homebrew/PPSA99995/LICENSE: 403 permission"):
            self.deploy()
        self.assertFalse(any("przerwane" in line for line in self.log))   # a refusal is not retried
        self.assertEqual(self.wfm.routes().count("/api/upload/prepare"), 1)

    def test_command_line_and_make_pass_the_transport(self):
        with mock.patch("sys.stdout", new_callable=io.StringIO), mock.patch("sys.stderr", new_callable=io.StringIO):
            code = rd.main(["--host", "127.0.0.1", "--transport", "http", "--http-port", str(self.wfm.port),
                            "--no-smp", "--only", "template", "--runtime-dir", str(self.fixture.runtime),
                            "--lock", str(self.fixture.lock), "--state", str(self.fixture.state)])
        self.assertEqual(code, 0)
        self.assertTrue((self.console / "data/ps5pcgamelauncher-runtime/runtime/template" / VERSION / "template.json").is_file())
        with mock.patch.object(rd, "deploy") as deploy, mock.patch.dict(os.environ):
            for name in ("PS5_TRANSPORT", "PS5_HTTP_PORT"):
                os.environ.pop(name, None)
            rd.main(["--dry-run"])
            self.assertEqual((deploy.call_args.kwargs["transport"], deploy.call_args.kwargs["http_port"]), ("auto", 8888))
            with mock.patch.dict(os.environ, {"PS5_TRANSPORT": "http", "PS5_HTTP_PORT": "8080"}):
                rd.main(["--dry-run"])
            self.assertEqual((deploy.call_args.kwargs["transport"], deploy.call_args.kwargs["http_port"]), ("http", 8080))
        run = subprocess.run(["make", "-n", "-C", str(ROOT), "deploy-runtime", "TRANSPORT=http", "DEPLOY_ARGS=--dry-run"],
                             capture_output=True, text=True, timeout=60)
        self.assertIn("scripts/runtime_deploy.py --transport http --dry-run", run.stdout)


class SourceTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.fixture = Fixture(self.tmp.name)
        self.package = self.fixture.runtime / "package" / VERSION

    def check(self, message):
        with self.assertRaisesRegex(rd.DeployError, message):
            for source in rd.sources(runtime=self.fixture.runtime, lock=self.fixture.lock):
                rd.plan(source)

    def rezip(self, members):
        name = f"ps5steam-runtime-{VERSION}.zip"
        digest = write_zip(self.package / name, members)
        package = json.loads((self.package / "package.json").read_text())
        package["zip_sha256"] = digest
        (self.package / "package.json").write_text(json.dumps(package))
        (self.package / "SHA256SUMS").write_text(f"{digest}  {name}\n")

    def runtime_members(self):
        return {k: v for k, v in self.fixture.members.items() if not k.startswith("ps5steam/runtime/template/")}

    def test_real_layout_is_accepted(self):
        found = rd.sources(runtime=self.fixture.runtime, lock=self.fixture.lock)
        self.assertEqual([s["name"] for s in found], ["runtime", "template"])
        items, dirs = rd.plan(found[0])
        self.assertTrue(all(i["remote"].startswith(("/data/homebrew/PPSA99995/", "/data/ps5pcgamelauncher-runtime/runtime/gbe/release-1/"))
                            for i in items))
        self.assertEqual(sorted(i["member"].rsplit("/", 1)[1] for i in items if i["exec"]),
                         ["eboot.bin", "libc.prx", "ntdll.prx"])
        self.assertIn("/data/homebrew/PPSA99995/win/Program Files", dirs)
        self.assertNotIn("/data", dirs)

    def test_zip_digest_must_match_package_and_sums(self):
        with open(self.package / f"ps5steam-runtime-{VERSION}.zip", "ab") as handle:
            handle.write(b"x")
        self.check("suma")

    def test_upstream_eboot_package_is_refused(self):
        package = json.loads((self.package / "package.json").read_text())
        package["eboot_sha256"] = "0" * 64
        (self.package / "package.json").write_text(json.dumps(package))
        self.check("forka")

    def test_members_outside_the_runtime_folders_are_refused(self):
        for name in ["homebrew/PPSA99587/eboot.bin", "ps5steam/settings.bin", "homebrew/PPSA99995/../PPSA99587/x",
                     "homebrew/PPSA99995//x"]:
            with self.subTest(name):
                self.rezip({**self.runtime_members(), name: (b"x", 0o644)})
                self.check("poza dozwolonymi")

    def test_symlink_member_is_refused(self):
        members = self.runtime_members()
        name = f"ps5steam-runtime-{VERSION}.zip"
        write_zip(self.package / name, members)
        with zipfile.ZipFile(self.package / name, "a") as archive:
            info = zipfile.ZipInfo("homebrew/PPSA99995/link")
            info.external_attr = (0o120777) << 16
            archive.writestr(info, "/etc/passwd")
        self.rezip_from_disk(name)
        self.check("zwyklym plikiem")

    def rezip_from_disk(self, name):
        digest = hashlib.sha256((self.package / name).read_bytes()).hexdigest()
        package = json.loads((self.package / "package.json").read_text())
        package["zip_sha256"] = digest
        (self.package / "package.json").write_text(json.dumps(package))
        (self.package / "SHA256SUMS").write_text(f"{digest}  {name}\n")

    def test_manifest_disagreement_is_refused(self):
        members = self.runtime_members()
        data, mode = members["homebrew/PPSA99995/LICENSE"]
        members["homebrew/PPSA99995/LICENSE"] = (b"LICENSE", mode)
        self.rezip(members)
        found = rd.sources(runtime=self.fixture.runtime, lock=self.fixture.lock)
        items, _ = rd.plan(found[0])
        item = next(i for i in items if i["member"].endswith("/LICENSE"))
        with zipfile.ZipFile(found[0]["zip"]) as archive, self.assertRaisesRegex(rd.DeployError, "manifestem"):
            rd.local_digest(archive, item)
        del members["homebrew/PPSA99995/LICENSE"]
        self.rezip(members)
        self.check("brakujace")

    def test_missing_artifacts_point_to_the_build(self):
        shutil.rmtree(self.fixture.runtime / "template-build")
        self.check("runtime_build.py")


class FamilyTests(unittest.TestCase):
    """docs/REBRAND.md: from 0.2.0-ps5pcgl.37 the manifest is ps5pcgl-runtime.json and the zips' root ps5pcgl/; the old
    family (0.2.0-ps5steam.N, rollback to .36, PPSA99995's .33) is still deployed with its own names."""

    def test_names_follow_the_version(self):
        self.assertEqual([rd.runtime_family(v) for v in ("0.2.0-ps5steam.36", "0.2.0-ps5pcgl.37", "0.2.0", "0.2.0-ps5pcgl.0",
                                                          "0.2.0-ps5pcgl.x")],
                         ["ps5steam", "ps5pcgl", "ps5steam", "ps5steam", "ps5steam"])
        self.assertEqual(rd.runtime_manifest("0.2.0-ps5pcgl.37"), "ps5pcgl-runtime.json")
        self.assertEqual(rd.runtime_manifest("0.2.0-ps5steam.36"), "ps5steam-runtime.json")
        self.assertEqual(rd.template_zip("0.2.0-ps5pcgl.37"), "ps5pcgl-template-0.2.0-ps5pcgl.37.zip")
        self.assertEqual(rd.template_base("0.2.0-ps5steam.36"), "ps5steam/runtime/template/0.2.0-ps5steam.36/")
        for root in ("ps5steam", "ps5pcgamelauncher", "ps5pcgl"):
            self.assertEqual(rd.console_name(f"{root}/runtime/template/v/template.json"),
                             "ps5pcgamelauncher-runtime/runtime/template/v/template.json")
        self.assertEqual(rd.console_name("ps5pcglx/runtime/x"), "ps5pcglx/runtime/x")      # no root of ours: unchanged
        self.assertEqual(rd.RUNTIME_MANIFESTS, ("ps5pcgl-runtime.json", "ps5steam-runtime.json"))
        # The same names as the build (docker/runtime/runtime_manifest.py).
        sys.path.insert(0, str(ROOT / "docker/runtime"))
        import runtime_manifest as rm
        for v in ("0.2.0-ps5steam.36", "0.2.0-ps5pcgl.37", "0.2.0"):
            self.assertEqual((rd.runtime_family(v), rd.runtime_manifest(v), rd.template_zip(v)),
                             (rm.runtime_family(v), rm.manifest_name(v), rm.template_zip_name(v)))
        self.assertEqual(set(rd.ZIP_ROOTS), set(rm.ZIP_ROOTS))
        self.assertEqual(rd.RUNTIME_MANIFESTS, rm.MANIFEST_NAMES)

    def test_both_families_are_planned(self):
        for version in ("0.2.0-ps5steam.36", "0.2.0-ps5pcgl.37"):
            with self.subTest(version), tempfile.TemporaryDirectory() as tmp:
                fixture = Fixture(tmp, version)
                found = rd.sources(runtime=fixture.runtime, lock=fixture.lock)
                self.assertEqual([s["name"] for s in found], ["runtime", "template"])
                family = rd.runtime_family(version)
                self.assertIn(f"homebrew/PPSA99995/{family}-runtime.json", found[0]["manifests"])
                self.assertEqual(found[1]["roots"], [f"{family}/runtime/template/{version}/"])
                remotes = [i["remote"] for source in found for i in rd.plan(source)[0]]
                self.assertIn(f"/data/homebrew/PPSA99995/{family}-runtime.json", remotes)
                self.assertIn(f"/data/ps5pcgamelauncher-runtime/runtime/template/{version}/template.json", remotes)
                self.assertTrue(all(r.startswith(("/data/homebrew/PPSA99995/", "/data/ps5pcgamelauncher-runtime/runtime/"))
                                    for r in remotes), remotes)


class SmpTests(unittest.TestCase):
    def register(self, games, dry_run=False):
        fake = SmpFake(games)
        self.addCleanup(fake.close)
        log = []
        result = rd.smp_register("127.0.0.1", fake.port, timeout=3, dry_run=dry_run, log=log.append)
        return result, [path for path, _ in fake.requests], fake.requests, log

    def game(self, **fields):
        base = {"title_id": "PPSA99995", "path": "/data/homebrew/PPSA99995", "managed": True, "installed": True,
                "source_available": True, "source_type": "folder", "mounted": True,
                "runtime_path": "/data/homebrew/PPSA99995"}
        base.update(fields)
        return base

    def test_absent_title_is_added_once_then_scanned(self):
        result, routes, requests, _ = self.register([{"title_id": "PPSA01234", "path": "/x"}])
        self.assertEqual(result, {"state": "pending", "action": "added"})
        self.assertEqual(routes, ["/api/v1/games", "/api/v1/manual/add", "/api/v1/scan"])
        self.assertEqual(requests[1][1], {"path": "/data/homebrew/PPSA99995"})

    def test_registered_pending_or_foreign_entries_are_left_alone(self):
        for games, state in [([self.game()], "ready"), ([self.game(installed=False)], "pending"),
                             ([self.game(path="/mnt/usb0/PPSA99995")], "collision"),
                             ([self.game(), self.game(path="/data/homebrew/x")], "collision")]:
            with self.subTest(state):
                result, routes, _, _ = self.register(games)
                self.assertEqual(result["state"], state)
                self.assertEqual(routes, ["/api/v1/games"])

    def test_tombstone_counts_as_absent_and_dry_run_only_queries(self):
        tomb = self.game(managed=False, installed=False, mounted=False, source_available=False)
        result, routes, _, _ = self.register([tomb], dry_run=True)
        self.assertEqual(result, {"state": "absent", "action": "would-add"})
        self.assertEqual(routes, ["/api/v1/games"])

    def test_malformed_inventory_never_implies_absence(self):
        result, routes, _, log = self.register([{"path": "/data/homebrew/PPSA99995"}])
        self.assertEqual(result["state"], "unavailable")
        self.assertIn("Nic nie zmieniam", log[0])
        self.assertEqual(routes, ["/api/v1/games"])

    def test_unreachable_api_prints_the_manual_route(self):
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            port = probe.getsockname()[1]
        log = []
        self.assertEqual(rd.smp_register("127.0.0.1", port, timeout=1, log=log.append), {"state": "unreachable"})
        self.assertIn("DEPLOYMENT.md", log[0])
        self.assertIn("127.0.0.1", log[0])

    def test_deploy_registers_the_runtime_after_upload(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        fixture = Fixture(Path(tmp.name) / "host")
        console = Path(tmp.name) / "console"
        (console / "data").mkdir(parents=True)
        ftp = FakeFtp(console)
        self.addCleanup(ftp.close)
        fake = SmpFake([])
        self.addCleanup(fake.close)
        report = rd.deploy("127.0.0.1", ftp.port, ("runtime",), runtime=fixture.runtime, lock=fixture.lock,
                           state_path=fixture.state, smp_port=fake.port, timeout=5, log=lambda line: None)
        self.assertEqual(report["smp"]["action"], "added")
        report = rd.deploy("127.0.0.1", ftp.port, ("template",), runtime=fixture.runtime, lock=fixture.lock,
                           state_path=fixture.state, smp_port=fake.port, timeout=5, log=lambda line: None)
        self.assertNotIn("smp", report)


class ListingTests(unittest.TestCase):
    def test_unix_list_lines_with_spaces_and_modes(self):
        found = rd.parse_list(["drwxr-xr-x 1 root wheel 0 Oct 25 12:00 Program Files (x86)",
                               "-rwxr-xr-x    1 0        0          4096 Jan  1  1980 eboot.bin",
                               "-rw-r--r-- 1 root wheel 12 Oct 25 12:00 a b.txt", "total 3",
                               "drwxr-xr-x 1 root wheel 0 Oct 25 12:00 ."])
        self.assertEqual(found["Program Files (x86)"]["type"], "dir")
        self.assertEqual(found["eboot.bin"], {"type": "file", "size": 4096, "mode": 0o755})
        self.assertEqual(found["a b.txt"]["mode"], 0o644)
        self.assertEqual(len(found), 3)


if __name__ == "__main__":
    unittest.main()
