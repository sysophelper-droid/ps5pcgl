#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Deploy the PS5 PC Game Launcher runtime to the console over FTP or the web file manager (docs/DEPLOYMENT.md).

Uploads our prospero-win package (.toolchain/runtime/package/<version>:
homebrew/PPSA99995 and <family>/runtime/gbe/<tag>) and the Wine prefix template
(.toolchain/runtime/template-build: <family>/runtime/template/<version>) into the
console's /data, exactly the zip layouts the app checks against their manifests.
The family is ps5pcgl from 0.2.0-ps5pcgl.37 and ps5steam before (docs/REBRAND.md); both
are read. The zips keep their "<family>/" root; on the console it becomes the runtime folder
the app uses: /data/ps5pcgamelauncher-runtime, or /data/ps5steam-runtime while only
that one exists (app not started since item 67, or its rename failed: the app
renames it at its next start, docs/REBRAND.md).

- Sources: zip SHA-256 against package.json/SHA256SUMS, the fork eboot against
  third_party/prospero-win/UPSTREAM.json, every member against its manifest.
- Resume: a smaller remote file continues with REST (full upload if the server
  refuses); a file of the right size is checked (sha: re-download and hash, or a
  digest already verified for this console in .toolchain/runtime/deploy-state.json).
- Verification after every upload: remote size (SIZE/listing) and, by default,
  the SHA-256 of a re-download. Exec files get SITE CHMOD 755.
- Manifests (ps5pcgl-runtime.json / ps5steam-runtime.json, template.json, gbe.json) are uploaded last.
- Nothing on the console is deleted or renamed; only paths inside the zips are written, plus one exception: after a
  standalone runtime (PPSA99995) is uploaded and its manifest verified, the other family's manifest left there by an
  earlier deploy (ps5steam-runtime.json after .37, ps5pcgl-runtime.json after a rollback to .33) is overwritten with a
  short retirement note the app does not accept as a manifest (retire_manifests; the app also picks the matching one).
- ShadowMountPlus: PPSA99995 is registered through its HTTP API when it answers on
  the console's LAN address; otherwise the manual steps are printed.
- --dry-run: no writes (with --host: read-only listing of what would be sent).
- --transport auto (default): FTP; when the FTP port refuses the connection, the console's web file
  manager (HTTP, port 8888, HttpRemote) with the same plan, checks and order. --transport ftp|http forces one.

Run with /usr/bin/python3: Homebrew Python lacks the macOS Local Network permission.
"""
from __future__ import annotations

import argparse
import ftplib
import hashlib
import http.client
import io
import json
import os
import platform
import posixpath
import socket
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RUNTIME = ROOT / ".toolchain/runtime"
PW_LOCK = ROOT / "third_party/prospero-win/UPSTREAM.json"
STATE = RUNTIME / "deploy-state.json"
FTP_PORT = 2121          # ftpsrv; zftpd usually 1337 (--port / PS5_FTP_PORT)
HTTP_PORT = 8888         # web file manager (.toolchain/reference/web-file-manager; --http-port / PS5_HTTP_PORT)
TRANSPORTS = ("auto", "ftp", "http")
SMP_PORT = 10101         # src/smp_client.h
TITLE = "PPSA99995"      # src/app_paths.h APP_PATHS_RUNTIME_TITLE_ID
APP_TITLE = "PPSA99587"  # in-title host /app0/pw.bin (docs/research/RUNTIME_PRIVATE.md)
HOMEBREW = "/data/homebrew"
DATA = "/data"
CHUNK = 1 << 16
HTTP_CHUNK = 1 << 20
HTTP_JSON_MAX = 16 << 20
TASK_FINAL = ("done", "failed", "canceled", "cancelled")
RUNTIME_MANIFESTS = ("ps5pcgl-runtime.json", "ps5steam-runtime.json")   # docker/runtime/runtime_manifest.py MANIFEST_NAMES
MANIFESTS = (*RUNTIME_MANIFESTS, "template.json", "gbe.json")
RUNTIME_DIR = "ps5pcgamelauncher-runtime"   # src/app_paths.h APP_PATHS_DATA_ROOT + APP_PATHS_SHARED_SUFFIX
OLD_RUNTIME_DIR = "ps5steam-runtime"        # before item 67
# runtime/template zip roots: built before / after item 67, and ps5pcgl/ from 0.2.0-ps5pcgl.37 (runtime_manifest.ZIP_ROOTS)
ZIP_ROOTS = ("ps5steam/", "ps5pcgamelauncher/", "ps5pcgl/")


def runtime_family(version):
    """ps5pcgl for <upstream>-ps5pcgl.<n> (from 0.2.0-ps5pcgl.37), ps5steam for every other version
    (runtime_manifest.runtime_family)."""
    head, _, number = str(version).rpartition(".")
    return "ps5pcgl" if head.endswith("-ps5pcgl") and number.isdigit() and number[0] != "0" else "ps5steam"


def runtime_manifest(version):
    return f"{runtime_family(version)}-runtime.json"


def template_zip(version):
    return f"{runtime_family(version)}-template-{version}.zip"


def template_base(version):
    return f"{runtime_family(version)}/runtime/template/{version}/"   # runtime_build.py template_base
SYSTEM_PYTHON = ("/Applications/Xcode.app/", "/Library/Developer/CommandLineTools/", "/System/Library/", "/usr/bin/")


class DeployError(Exception):
    pass


def sha256_file(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def read_sums(path):
    sums = {}
    for line in path.read_text().splitlines():
        parts = line.split()
        if len(parts) == 2:
            sums[parts[1].lstrip("*")] = parts[0]
    return sums


def mb(size):
    return f"{size / 1e6:.1f} MB"


# ---- sources ------------------------------------------------------------------------

def sources(parts=("runtime", "template"), runtime=RUNTIME, lock=PW_LOCK, in_title=False):
    """Verified local zips, runtime first. in_title: the package of the host inside PPSA99587 (runtime_build.py
    package --in-title): pw-<version>/ and runtime/gbe/ under /data/ps5pcgamelauncher-runtime, plus its pw.bin
    copied to /data/homebrew/PPSA99587/pw.bin; nothing of PPSA99995, no ShadowMountPlus registration."""
    pw = json.loads(Path(lock).read_text())
    version = pw["fork"]["runtime_version"]
    template_version = version
    found = []
    try:
        if "runtime" in parts and in_title:
            folder = Path(runtime) / "package" / f"{version}-in-title"
            package = json.loads((folder / "package.json").read_text())
            host = f"pw-{version}/"
            if (package.get("format"), package.get("version"), package.get("zip_root"), package.get("layout"),
                    package.get("host_dir")) != ("ps5steam-runtime-package/1", version, f"{DATA}/{RUNTIME_DIR}",
                                                 "in-title", host.rstrip("/")) or package.get("eboot") != "fork":
                raise DeployError(f"{folder / 'package.json'}: to nie jest pakiet --in-title wersji {version}.")
            archive = folder / package["zip"]
            digest = sha256_file(archive)
            if digest != package["zip_sha256"] or read_sums(folder / "SHA256SUMS").get(package["zip"]) != digest:
                raise DeployError(f"{archive.name}: suma nie zgadza sie z package.json/SHA256SUMS.")
            gbe = package["gbe"]["dir"].strip("/") + "/"
            if not gbe.startswith("runtime/gbe/") or gbe.count("/") != 3:
                raise DeployError("Nieoczekiwany katalog gbe w package.json.")
            template_version = package["template_version"]
            found.append({"name": "runtime", "zip": archive, "sha256": digest, "version": version, "in_title": True,
                          "roots": [host, gbe], "manifests": {host + runtime_manifest(version): host, gbe + "gbe.json": gbe},
                          "copies": {host + "pw.bin": f"{HOMEBREW}/{APP_TITLE}/pw.bin"}})
        elif "runtime" in parts:
            folder = Path(runtime) / "package" / version
            package = json.loads((folder / "package.json").read_text())
            if (package.get("format"), package.get("version"), package.get("zip_root")) != (
                    "ps5steam-runtime-package/1", version, DATA):
                raise DeployError(f"{folder / 'package.json'}: nieoczekiwany format, wersja lub korzen.")
            if package.get("eboot") != "fork" or package.get("eboot_sha256") != pw["fork"]["eboot_sha256"]:
                raise DeployError("Pakiet runtime nie ma przypietego eboot.bin naszego forka (UPSTREAM.json).")
            archive = folder / package["zip"]
            digest = sha256_file(archive)
            if digest != package["zip_sha256"] or read_sums(folder / "SHA256SUMS").get(package["zip"]) != digest:
                raise DeployError(f"{archive.name}: suma nie zgadza sie z package.json/SHA256SUMS.")
            gbe = package["gbe"]["dir"].strip("/") + "/"
            if not any(gbe.startswith(root + "runtime/gbe/") for root in ZIP_ROOTS) or gbe.count("/") != 4:
                raise DeployError("Nieoczekiwany katalog gbe w package.json.")
            template_version = package["template_version"]
            found.append({"name": "runtime", "zip": archive, "sha256": digest, "version": version,
                          "roots": [f"homebrew/{TITLE}/", gbe], "manifests": {
                              f"homebrew/{TITLE}/{runtime_manifest(version)}": f"homebrew/{TITLE}/", gbe + "gbe.json": gbe}})
        if "template" in parts:
            folder = Path(runtime) / "template-build"
            name = template_zip(template_version)
            archive = folder / name
            digest = sha256_file(archive)
            if read_sums(folder / "SHA256SUMS").get(name) != digest:
                raise DeployError(f"{name}: suma nie zgadza sie z SHA256SUMS.")
            base = template_base(template_version)
            found.append({"name": "template", "zip": archive, "sha256": digest, "version": template_version,
                          "roots": [base], "manifests": {base + "template.json": base},
                          # the reference build, or its files re-versioned (runtime_build.py template-retag)
                          "reference": digest in (pw["build"]["template"]["reference_zip_sha256"],
                                                  pw["build"]["template"].get("zip_sha256"))})
    except (FileNotFoundError, KeyError) as error:
        raise DeployError(f"Brak lub niepelny artefakt runtime ({error}); zbuduj: python3 scripts/runtime_build.py "
                          "package / template.") from error
    return found


def console_name(name, runtime_dir=RUNTIME_DIR):
    """Zip member -> path under /data. The shared bundle (template, gbe) lives in
    /data/ps5pcgamelauncher-runtime: /data/ps5pcgamelauncher is the app's private root and must
    be created by the app itself (a folder made by FTP/file manager belongs to another uid)."""
    for root in ZIP_ROOTS:
        if name.startswith(root):
            return f"{runtime_dir}/{name[len(root):]}"
    return name


def runtime_folder(names):
    """The runtime folder the app reads (src/app_paths.c app_paths_init): the new one when it
    exists, else the old one when only that exists, else the new one."""
    if RUNTIME_DIR in names:
        return RUNTIME_DIR
    return OLD_RUNTIME_DIR if OLD_RUNTIME_DIR in names else RUNTIME_DIR


def safe_member(name):
    parts = name.split("/")
    return (bool(name) and not name.startswith("/") and "\\" not in name and len(name) <= 900
            and all(part not in ("", ".", "..") for part in parts) and all(31 < ord(c) != 127 for c in name))


def plan(source, runtime_dir=RUNTIME_DIR):
    """(files, directories) for one zip; files carry size, exec bit and digest."""
    items, dirs = [], set()
    with zipfile.ZipFile(source["zip"]) as archive:
        infos = [info for info in archive.infolist() if not info.is_dir()]
        names = {info.filename for info in infos}
        entries = {}
        for member, base in source["manifests"].items():
            if member not in names:
                raise DeployError(f"{source['zip'].name}: brak manifestu {member}.")
            document = json.loads(archive.read(member))
            for entry in document.get("files", []):
                entries[base + entry["path"]] = entry
            for folder in document.get("dirs", []):
                dirs.add(f"{DATA}/{runtime_dir}/{base}{folder}".rstrip("/") if source.get("in_title") else
                         f"{DATA}/{console_name(base + folder, runtime_dir)}".rstrip("/"))
    for info in infos:
        name = info.filename
        if not safe_member(name) or not any(name.startswith(root) for root in source["roots"]):
            raise DeployError(f"{source['zip'].name}: element poza dozwolonymi katalogami: {name!r}")
        mode = info.external_attr >> 16
        if mode & 0o170000 not in (0, 0o100000):
            raise DeployError(f"{source['zip'].name}: {name!r} nie jest zwyklym plikiem.")
        entry = entries.get(name)
        if entry is not None and entry["size"] != info.file_size:
            raise DeployError(f"{source['zip'].name}: {name!r} ma inny rozmiar niz w manifescie.")
        remote = f"{DATA}/{runtime_dir}/{name}" if source.get("in_title") else f"{DATA}/{console_name(name, runtime_dir)}"
        items.append({"member": name, "remote": remote, "size": info.file_size,
                      "exec": bool(mode & 0o111) or bool(entry and entry.get("exec")),
                      "sha256": entry["sha256"] if entry else None})
    missing = sorted(set(entries) - names)
    if missing:
        raise DeployError(f"{source['zip'].name}: manifest wymienia brakujace pliki, np. {missing[0]!r}.")
    for item in items:
        folder = posixpath.dirname(item["remote"])
        while folder != DATA:
            dirs.add(folder)
            folder = posixpath.dirname(folder)
    # In-title: the host also goes into the app's own folder (the launcher LoadExecs the literal /app0/pw.bin).
    for member, remote in source.get("copies", {}).items():
        twin = next(item for item in items if item["member"] == member)
        items.append({**twin, "remote": remote, "exec": True})
    # Manifests last: until they arrive the console sees an incomplete runtime, never a stale-complete one.
    items.sort(key=lambda item: (item["member"] in source["manifests"], item["member"], item["remote"]))
    return items, sorted(dirs, key=lambda folder: (folder.count("/"), folder))


# ---- FTP ----------------------------------------------------------------------------

class Remote:
    """ftplib with cached directory listings (MLSD, LIST fallback, SIZE fallback)."""
    name, resumable, chmod_name = "ftp", True, "SITE CHMOD"

    def __init__(self, host, port, user="anonymous", password="", timeout=30, factory=ftplib.FTP):
        self.host, self.port, self.user, self.password, self.timeout, self.factory = host, port, user, password, timeout, factory
        self.ftp, self.mlsd, self.listings, self.dirs = None, True, {}, set()

    def connect(self):
        self.close()
        ftp = self.factory()
        ftp.connect(self.host, self.port, timeout=self.timeout)
        ftp.login(self.user, self.password)
        ftp.voidcmd("TYPE I")
        self.ftp, self.listings = ftp, {}

    def close(self):
        if self.ftp is not None:
            try:
                self.ftp.quit()
            except (OSError, EOFError, ftplib.Error):
                self.ftp.close()
            self.ftp = None

    def listing(self, folder):
        """{name: {"type", "size", "mode"}}; {} for a missing folder."""
        if folder in self.listings:
            return self.listings[folder]
        found = None
        if self.mlsd:
            try:
                found = {}
                for name, facts in self.ftp.mlsd(folder):  # no OPTS MLST: default facts
                    kind = facts.get("type", "")
                    if kind in ("cdir", "pdir") or name in (".", ".."):
                        continue
                    mode = facts.get("unix.mode")
                    found[posixpath.basename(name)] = {
                        "type": "dir" if kind == "dir" else "file",
                        "size": int(facts["size"]) if facts.get("size", "").isdigit() else None,
                        "mode": int(mode, 8) if mode and all(c in "01234567" for c in mode) else None}
            except ftplib.error_perm as error:
                if str(error)[:3] in ("500", "501", "502", "504"):
                    self.mlsd, found = False, None
                else:
                    found = {}
        if found is None:
            lines = []
            try:
                self.ftp.retrlines("LIST " + folder, lines.append)
            except ftplib.error_perm:
                lines = None
            found = {} if lines is None else parse_list(lines)
        self.listings[folder] = found
        return found

    def invalidate(self, folder):
        self.listings.pop(folder, None)

    def remember(self, path, kind, size=None):
        """Keeps a cached listing current instead of listing a big folder again per file."""
        folder, name = posixpath.split(path)
        if folder in self.listings:
            self.listings[folder][name] = {"type": kind, "size": size, "mode": None}

    def size(self, path):
        try:
            return self.ftp.size(path)
        except ftplib.error_perm:
            self.invalidate(posixpath.dirname(path))
            entry = self.listing(posixpath.dirname(path)).get(posixpath.basename(path))
            return entry["size"] if entry and entry["type"] == "file" else None

    def ensure_dir(self, folder):
        if folder in self.dirs or folder in (DATA, "/"):
            return
        parent, name = posixpath.split(folder)
        self.ensure_dir(parent)
        entry = self.listing(parent).get(name)
        if entry is None:
            self.ftp.mkd(folder)
            self.remember(folder, "dir")
        elif entry["type"] != "dir":
            raise DeployError(f"Na konsoli {folder} istnieje i nie jest katalogiem.")
        self.dirs.add(folder)

    def upload(self, archive, member, path, offset):
        with archive.open(member) as handle:
            if offset:
                handle.seek(offset)
            self.ftp.storbinary("STOR " + path, handle, CHUNK, rest=offset or None)

    def digest(self, path):
        digest = hashlib.sha256()
        self.ftp.retrbinary("RETR " + path, digest.update, CHUNK)
        return digest.hexdigest()

    def chmod(self, path, mode=0o755):
        try:
            self.ftp.sendcmd(f"SITE CHMOD {mode:o} {path}")
            return True
        except ftplib.error_perm:
            return False


class HttpRemote:
    """The console's web file manager (HTTP, port 8888) behind the Remote interface, with the requests its own
    page (main.js) sends (sources: .toolchain/reference/web-file-manager; formats in docs/DEPLOYMENT.md):
    - GET /api/list?path=  {"ok", "entries": [{"name", "type": "d"|"-"|"l"..., "mode": st_mode & 07777, "size"}]};
      404 for a missing folder.
    - POST /api/mkdir?path=<parent>&name=<name>  (the server makes it 0777).
    - POST /api/upload/prepare (form path, src, total, count, rels, sizes, overwrite) -> {"task_id"};
      POST /api/upload-file (raw body; X-WFM-Task-ID, X-WFM-Path and X-WFM-Rel URI-encoded, X-WFM-Size,
      X-WFM-Overwrite); POST /api/upload/finish?task_id=; on failure /api/cancel?id= and finish, as main.js.
    - GET /fs?path=  the file (SHA-256 check); HEAD: Content-Length = size (cross-checked once with the listing).
    - POST /api/chmod (form paths, mode "0755", recursive "0") -> {"task_id"}, then GET /api/tasks until it ends.
    While any task runs the server answers 409 ("another task is running"): such requests are repeated for
    busy_wait seconds. The upload API has no offset: a partial file is sent again from byte 0 (resumable False).
    Nothing is renamed or deleted (no /api/rename, /api/delete)."""
    name, resumable, chmod_name = "http", False, "/api/chmod"

    def __init__(self, host, port=HTTP_PORT, timeout=30, opener=urllib.request.urlopen, busy_wait=None, sleep=time.sleep):
        self.host, self.port, self.timeout, self.opener, self.sleep = host, port, timeout, opener, sleep
        self.busy_wait = max(60.0, timeout * 4) if busy_wait is None else busy_wait
        self.base = f"http://{host}:{port}"
        self.listings, self.dirs, self.head = {}, set(), None   # head: None unknown, True/False after the cross-check

    def call(self, route, query=None, form=None, method="POST", body=None, headers=None, parse=True, timeout=None,
             busy=True):
        url = self.base + route + ("?" + urllib.parse.urlencode(query) if query else "")
        data = urllib.parse.urlencode(form).encode() if form is not None else body
        heads = dict(headers or {})
        if form is not None:
            heads["Content-Type"] = "application/x-www-form-urlencoded"
        if method == "POST" and data is None:
            data = b""
        deadline, delay = time.monotonic() + self.busy_wait, 0.05
        while True:
            request = urllib.request.Request(url, data=data, headers=heads, method=method)
            try:
                response = self.opener(request, timeout=timeout or self.timeout)
            except urllib.error.HTTPError as error:
                # 409: a task (ours just finishing, or one started on the console) blocks the server; streams are not repeatable.
                if busy and error.code == 409 and isinstance(data, (bytes, type(None))) and time.monotonic() < deadline:
                    error.close()
                    self.sleep(delay)
                    delay = min(delay * 2, 1.0)
                    continue
                raise
            if not parse:
                return response
            with response:
                raw = response.read(HTTP_JSON_MAX)
            try:
                return json.loads(raw)
            except ValueError as error:
                raise DeployError(f"Menedzer plikow: odpowiedz {route} nie jest JSON (czy port {self.port} to "
                                  "menedzer plikow?).") from error

    def connect(self):
        self.listings = {}
        document = self.call("/api/tasks", method="GET")
        if not isinstance(document, dict) or not isinstance(document.get("tasks"), list):
            raise DeployError(f"{self.host}:{self.port} nie odpowiada jak menedzer plikow (/api/tasks).")

    def close(self):
        pass

    def listing(self, folder):
        if folder in self.listings:
            return self.listings[folder]
        try:
            document = self.call("/api/list", {"path": folder}, method="GET")
        except urllib.error.HTTPError as error:
            if error.code != 404:
                raise
            error.close()
            document = {"ok": True, "entries": []}
        if not isinstance(document, dict) or not isinstance(document.get("entries"), list):
            raise DeployError(f"Menedzer plikow: nieoczekiwany listing {folder}.")
        found = {}
        for entry in document["entries"]:
            name = entry.get("name") if isinstance(entry, dict) else None
            if not isinstance(name, str) or name in ("", ".", ".."):
                continue
            size, mode, kind = entry.get("size"), entry.get("mode"), entry.get("type")
            found[name] = {"type": "dir" if kind == "d" else "file" if kind == "-" else "other",
                           "size": size if type(size) is int and size >= 0 else None,
                           "mode": mode if type(mode) is int and 0 <= mode <= 0o7777 else None}
        self.listings[folder] = found
        return found

    invalidate, remember = Remote.invalidate, Remote.remember

    def head_size(self, path):
        """Content-Length of HEAD /fs; None: no such file; False: no usable answer."""
        try:
            with self.call("/fs", {"path": path}, method="HEAD", parse=False) as response:
                length = response.headers.get("Content-Length") or ""
        except urllib.error.HTTPError as error:
            error.close()
            return None if error.code == 404 else False
        return int(length) if length.isdigit() else False

    def size(self, path):
        if self.head:
            value = self.head_size(path)
            if value is not False:
                return value
        folder = posixpath.dirname(path)
        self.invalidate(folder)
        entry = self.listing(folder).get(posixpath.basename(path))
        listed = entry["size"] if entry and entry["type"] == "file" else None
        if self.head is None and listed:
            self.head = self.head_size(path) == listed   # one cross-check, then HEAD instead of listing big folders
        return listed

    def ensure_dir(self, folder):
        if folder in self.dirs or folder in (DATA, "/"):
            return
        parent, name = posixpath.split(folder)
        self.ensure_dir(parent)
        entry = self.listing(parent).get(name)
        if entry is None:
            try:
                self.call("/api/mkdir", {"path": parent, "name": name})
                entry = {"type": "dir"}
            except urllib.error.HTTPError as error:
                text = http_error_text(error)
                self.invalidate(parent)
                entry = self.listing(parent).get(name)
                if entry is None:
                    raise DeployError(f"Menedzer plikow nie utworzyl {folder} ({error.code} {text}).") from error
            self.remember(folder, entry["type"])
        if entry["type"] != "dir":
            raise DeployError(f"Na konsoli {folder} istnieje i nie jest katalogiem.")
        self.dirs.add(folder)

    def upload(self, archive, member, path, offset):
        """Always the whole file (offset ignored: resumable False), overwriting what is there."""
        folder, name = posixpath.split(path)
        size = archive.getinfo(member).file_size
        try:
            task = self.call("/api/upload/prepare", form={"path": folder, "src": name, "total": size, "count": 1,
                                                          "rels": name, "sizes": size, "overwrite": "1"})
        except urllib.error.HTTPError as error:
            if 400 <= error.code < 500 and error.code not in (408, 409, 429):
                raise DeployError(f"Menedzer plikow odrzucil zapis {path}: {error.code} {http_error_text(error)}") from error
            raise
        task_id = task.get("task_id") if isinstance(task, dict) else None
        if type(task_id) is not int:
            raise DeployError(f"Menedzer plikow: brak task_id dla {path}.")
        try:
            with archive.open(member) as handle:
                blocks = iter(lambda: handle.read(HTTP_CHUNK), b"")
                headers = {"Content-Type": "application/octet-stream", "Content-Length": str(size),
                           "X-WFM-Task-ID": str(task_id), "X-WFM-Path": urllib.parse.quote(folder, safe=""),
                           "X-WFM-Rel": urllib.parse.quote(name, safe=""), "X-WFM-Size": str(size),
                           "X-WFM-Overwrite": "1"}
                with self.call("/api/upload-file", body=blocks, headers=headers, parse=False,
                               timeout=max(self.timeout, 120)) as response:
                    response.read(1 << 16)
            self.call("/api/upload/finish", {"task_id": task_id}, timeout=max(self.timeout, 120))
        except BaseException:
            self.abandon(task_id)
            raise

    def abandon(self, task_id):
        """Best effort, as main.js after a failed upload: cancel, then finish (the task may already be terminal)."""
        for route, query in (("/api/cancel", {"id": task_id}), ("/api/upload/finish", {"task_id": task_id})):
            try:
                self.call(route, query, busy=False, timeout=min(self.timeout, 10))
            except (OSError, http.client.HTTPException, DeployError):
                pass

    def digest(self, path):
        digest = hashlib.sha256()
        with self.call("/fs", {"path": path}, method="GET", parse=False, timeout=max(self.timeout, 60)) as response:
            for block in iter(lambda: response.read(HTTP_CHUNK), b""):
                digest.update(block)
        return digest.hexdigest()

    def wait_task(self, task_id):
        """Final state of a task; None when the server already dropped it from /api/tasks."""
        deadline, delay = time.monotonic() + self.busy_wait, 0.05
        while True:
            document = self.call("/api/tasks", method="GET")
            tasks = document.get("tasks") if isinstance(document, dict) else None
            if not isinstance(tasks, list):
                raise DeployError("Menedzer plikow: nieoczekiwana odpowiedz /api/tasks.")
            task = next((t for t in tasks if isinstance(t, dict) and t.get("id") == task_id), None)
            if task is None or task.get("state") in TASK_FINAL:
                return None if task is None else task["state"]
            if time.monotonic() >= deadline:
                raise DeployError(f"Menedzer plikow: zadanie {task_id} nie skonczylo sie w {self.busy_wait:.0f} s.")
            self.sleep(delay)
            delay = min(delay * 2, 0.5)

    def chmod(self, path, mode=0o755):
        try:
            task = self.call("/api/chmod", form={"paths": path, "mode": f"{mode:04o}", "recursive": "0"})
        except urllib.error.HTTPError as error:
            if 400 <= error.code < 500 and error.code not in (408, 409, 429):
                error.close()
                return False
            raise
        task_id = task.get("task_id") if isinstance(task, dict) else None
        if type(task_id) is not int:
            return False
        state = self.wait_task(task_id)
        if state is None:   # finished and already reported: read the mode back
            folder = posixpath.dirname(path)
            self.invalidate(folder)
            entry = self.listing(folder).get(posixpath.basename(path))
            return bool(entry and entry["mode"] is not None and entry["mode"] & mode == mode)
        return state == "done"


def http_error_text(error):
    try:
        document = json.loads(error.read(1 << 16))
        text = document.get("error") or document.get("error_code") if isinstance(document, dict) else None
    except (OSError, ValueError, http.client.HTTPException):
        text = None
    finally:
        error.close()
    return str(text or error.reason or "")[:80]


def open_remote(transport, host, port, http_port, user, password, timeout, factory, opener, log, busy_wait=None):
    """auto: FTP; when its port refuses the connection, the web file manager."""
    if transport not in TRANSPORTS:
        raise DeployError("--transport: auto, ftp albo http.")
    if transport in ("auto", "ftp"):
        remote = Remote(host, port, user, password, timeout, factory)
        try:
            remote.connect()
            return remote
        except ConnectionRefusedError:
            if transport == "ftp":
                raise
            log(f"FTP {host}:{port} odrzuca polaczenie; wysylam przez menedzer plikow HTTP {host}:{http_port}.")
    remote = HttpRemote(host, http_port, timeout, opener, busy_wait)
    try:
        remote.connect()
    except urllib.error.URLError as error:
        if not isinstance(getattr(error, "reason", None), ConnectionRefusedError):
            raise
        both = f"FTP na porcie {port} i " if transport == "auto" else ""
        raise DeployError(f"{both}menedzer plikow HTTP na porcie {http_port} odrzucaja polaczenie: uruchom na "
                          "konsoli serwer FTP albo menedzer plikow.") from error
    return remote


def parse_list(lines):
    """Unix-style LIST lines (ftpsrv, zftpd): perms links owner group size month day time name."""
    found = {}
    for line in lines:
        parts = line.split(None, 8)
        if len(parts) < 9 or not parts[4].isdigit() or len(parts[0]) < 10:
            continue
        name = posixpath.basename(parts[8])
        if name in (".", ".."):
            continue
        bits = parts[0][1:10]
        mode = sum(1 << (8 - i) for i, c in enumerate(bits) if c not in "-STl")
        found[name] = {"type": "dir" if parts[0][0] == "d" else "file", "size": int(parts[4]), "mode": mode}
    return found


# ---- deployment ---------------------------------------------------------------------

def load_state(path):
    try:
        data = json.loads(Path(path).read_text())
        if data.get("version") == 1 and isinstance(data.get("targets"), dict):
            return data
    except (OSError, ValueError):
        pass
    return {"version": 1, "targets": {}}


def save_state(path, data):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_suffix(".tmp")
    temporary.write_text(json.dumps(data, indent=1, sort_keys=True) + "\n")
    temporary.replace(path)


def local_digest(archive, item):
    if "local" not in item:
        digest = hashlib.sha256()
        with archive.open(item["member"]) as handle:
            for block in iter(lambda: handle.read(1 << 20), b""):
                digest.update(block)
        item["local"] = digest.hexdigest()
        if item["sha256"] and item["sha256"] != item["local"]:
            raise DeployError(f"{item['member']}: zawartosc zipa nie zgadza sie z manifestem.")
    return item["local"]


def remote_state(remote, item):
    folder, name = posixpath.split(item["remote"])
    entry = remote.listing(folder).get(name)
    if entry is not None and entry["type"] == "dir":
        raise DeployError(f"Na konsoli {item['remote']} jest katalogiem.")
    if entry is not None and entry["type"] != "file":
        raise DeployError(f"Na konsoli {item['remote']} nie jest zwyklym plikiem (np. dowiazanie).")
    size = None if entry is None else entry["size"] if entry["size"] is not None else remote.size(item["remote"])
    return size, entry


def deploy_item(remote, archive, item, options, verified, report, log):
    """Upload (or keep) one file; returns the action taken."""
    local = local_digest(archive, item)
    path = item["remote"]
    size, entry = remote_state(remote, item)
    action, offset = "upload", 0
    if size == item["size"]:
        if not options["recheck"] and verified.get(path) == local:
            action = "kept"
        elif options["verify"] == "size":
            action = "kept"
        elif options["dry_run"]:
            action = "check"
        elif remote.digest(path) == local:
            action, verified[path] = "kept", local
    elif size and size < item["size"]:
        # HTTP has no upload offset: the partial file is replaced by a whole one (still counted as a resume).
        action, offset = "resume", size if remote.resumable else 0
    if options["dry_run"] or action == "kept":
        report[action] = report.get(action, 0) + 1
        if action == "kept" and item["exec"] and not options["dry_run"]:
            set_exec(remote, item, entry, report, log)
        return action
    for attempt in (1, 2):
        try:
            remote.upload(archive, item["member"], path, offset)
        except (ftplib.error_perm, ftplib.error_reply) as error:
            if not offset:
                raise DeployError(f"Serwer FTP odrzucil zapis {path}: {str(error)[:60]}") from error
            log(f"  REST nieobslugiwany ({str(error)[:40]}); pelna wysylka {item['member']}")
            report["rest_refused"] = report.get("rest_refused", 0) + 1
            offset = 0
            remote.upload(archive, item["member"], path, 0)
        report["bytes"] = report.get("bytes", 0) + item["size"] - offset
        if remote.size(path) == item["size"] and (options["verify"] == "size" or remote.digest(path) == local):
            remote.remember(path, "file", item["size"])
            break
        if attempt == 2:
            raise DeployError(f"Weryfikacja {path} po wysylce nie powiodla sie (rozmiar/SHA-256).")
        log(f"  weryfikacja {item['member']} nieudana; ponowna pelna wysylka")
        report["reuploaded"] = report.get("reuploaded", 0) + 1
        offset = 0
    if options["verify"] == "sha":
        verified[path] = local
    report[action] = report.get(action, 0) + 1
    if item["exec"]:
        set_exec(remote, item, None, report, log)
    return action


def set_exec(remote, item, entry, report, log):
    if entry is not None and entry.get("mode") is not None and entry["mode"] & 0o755 == 0o755:
        report["exec_ok"] = report.get("exec_ok", 0) + 1
        return
    if remote.chmod(item["remote"]):
        report["exec_ok"] = report.get("exec_ok", 0) + 1
    else:
        report["exec_failed"] = report.get("exec_failed", 0) + 1
        if report["exec_failed"] == 1:
            log(f"  {remote.chmod_name} nieobslugiwany: bity wykonywania naprawi aplikacja (runtime_check REPAIR_EXEC).")


def retirement(manifest):
    """The few bytes that replace a superseded runtime manifest: valid JSON, no "version"/"files" (runtime_check skips it)."""
    return (json.dumps({"retired": manifest, "by": "scripts/runtime_deploy.py"}) + "\n").encode()


def retire_manifests(remote, plans, options, verified, report, log):
    """Standalone runtime only (PPSA99995 is shared by every standalone version): once every file and the new manifest are
    on the console and the manifest's SHA-256 matches, the other family's manifest there - a leftover of an earlier
    deploy, which would make the app check the new files against the old list - is overwritten with retirement() and
    verified. In-title runtimes live in pw-<version>/ of their own: nothing to retire. Returns the paths retired."""
    retired = []
    for source, items, _ in plans:
        if source["name"] != "runtime" or source.get("in_title"):
            continue
        own = runtime_manifest(source["version"])
        item = next(i for i in items if i["member"] == f"homebrew/{TITLE}/{own}")
        folder = posixpath.dirname(item["remote"])
        for other in RUNTIME_MANIFESTS:
            if other == own:
                continue
            path = f"{folder}/{other}"
            remote.invalidate(folder)
            entry = remote.listing(folder).get(other)
            if entry is None or entry["type"] != "file":
                continue
            data = retirement(own)
            if entry["size"] == len(data):
                continue   # already retired
            if options["dry_run"]:
                log(f"  {other}: zostalby wycofany (nieaktualny manifest innej rodziny w {folder})")
                report["retire"] = report.get("retire", 0) + 1
                continue
            with zipfile.ZipFile(source["zip"]) as archive:
                local = local_digest(archive, item)
            if remote.size(item["remote"]) != item["size"] or remote.digest(item["remote"]) != local:
                raise DeployError(f"{item['remote']}: manifest nie zgadza sie po wysylce; {other} nie zostal wycofany.")
            buffer = io.BytesIO()
            with zipfile.ZipFile(buffer, "w") as note:
                note.writestr(other, data)
            with zipfile.ZipFile(buffer) as note:
                remote.upload(note, other, path, 0)
            if remote.size(path) != len(data) or remote.digest(path) != hashlib.sha256(data).hexdigest():
                raise DeployError(f"Weryfikacja wycofania {path} nie powiodla sie.")
            remote.remember(path, "file", len(data))
            verified.pop(path, None)
            log(f"  {other}: wycofany (nieaktualny manifest innej rodziny; aplikacja go pomija)")
            report["retired"] = report.get("retired", 0) + 1
            retired.append(path)
    return retired


def deploy(host=None, port=FTP_PORT, parts=("runtime", "template"), *, dry_run=False, verify="sha", recheck=False,
           user="anonymous", password="", timeout=30, retries=3, smp=True, smp_port=SMP_PORT, runtime=RUNTIME,
           lock=PW_LOCK, state_path=STATE, factory=ftplib.FTP, opener=urllib.request.urlopen, log=print,
           transport="auto", http_port=HTTP_PORT, busy_wait=None, in_title=False):
    if verify not in ("sha", "size"):
        raise DeployError("--verify: sha albo size.")
    if transport not in TRANSPORTS:
        raise DeployError("--transport: auto, ftp albo http.")
    found = sources(parts, runtime, lock, in_title)
    if in_title:
        smp = False   # nothing to register: the host is part of PPSA99587
    plans = []
    for source in found:
        items, dirs = plan(source)
        plans.append((source, items, dirs))
        targets = ", ".join(DATA + "/" + root.rstrip("/") for root in source["roots"])
        log(f"{source['name']} {source['version']}: {len(items)} plikow, {mb(sum(i['size'] for i in items))}, "
            f"{sum(i['exec'] for i in items)} wykonywalnych -> {targets}")
        if source["name"] == "template" and not source["reference"]:
            log("  szablon rozni sie od referencyjnego z UPSTREAM.json (build niepowtarzalny); sumy z SHA256SUMS sprawdzone")
    report = {"dry_run": dry_run, "files": sum(len(items) for _, items, _ in plans)}
    if not host:
        if not dry_run:
            raise DeployError("Podaj --host (lub PS5_HOST).")
        log("Proba bez konsoli: zrodla sprawdzone, nic nie wyslano.")
        return report
    options = {"dry_run": dry_run, "verify": verify, "recheck": recheck}
    state = load_state(state_path)
    # Keyed by the console (host + FTP port) for both transports: digests confirmed over FTP stay valid over HTTP.
    verified = state["targets"].setdefault(f"{host}:{port}", {})
    remote = open_remote(transport, host, port, http_port, user, password, timeout, factory, opener, log, busy_wait)
    report["transport"] = remote.name
    folder = RUNTIME_DIR if in_title else runtime_folder(remote.listing(DATA))   # the app reads the private kit there only
    report["runtime_dir"] = f"{DATA}/{folder}"
    if folder != RUNTIME_DIR:
        log(f"Na konsoli jest tylko {DATA}/{folder} (aplikacja jeszcze nie przeniosla danych): wysylam tam; "
            "aplikacja zmieni nazwe przy pierwszym starcie.")
        plans = [(source, *plan(source, folder)) for source, _, _ in plans]
    done = 0
    try:
        for source, items, dirs in plans:
            if not dry_run:
                for folder in dirs:
                    remote.ensure_dir(folder)
            with zipfile.ZipFile(source["zip"]) as archive:
                for item in items:
                    for attempt in range(1, retries + 1):
                        try:
                            deploy_item(remote, archive, item, options, verified, report, log)
                            break
                        except (OSError, EOFError, http.client.HTTPException, ftplib.error_temp,
                                ftplib.error_reply) as error:
                            if attempt == retries:
                                raise DeployError(f"{item['member']}: przerwane {retries} razy "
                                                  f"({type(error).__name__}); uruchom ponownie, aby wznowic.") from error
                            log(f"  polaczenie przerwane przy {item['member']} ({type(error).__name__}); wznawiam")
                            report["reconnects"] = report.get("reconnects", 0) + 1
                            remote.connect()
                            remote.dirs.clear()
                            for folder in dirs:
                                if not dry_run:
                                    remote.ensure_dir(folder)
                    done += 1
                    if done % 100 == 0:
                        log(f"  {done}/{report['files']} plikow, wyslano {mb(report.get('bytes', 0))}")
                        if not dry_run:
                            save_state(state_path, state)
        retire_manifests(remote, plans, options, verified, report, log)
    finally:
        if not dry_run:
            save_state(state_path, state)
        remote.close()
    summary = ", ".join(f"{key} {report[key]}" for key in ("upload", "resume", "kept", "check", "reuploaded", "retire", "retired",
                                                           "rest_refused", "exec_ok", "exec_failed", "reconnects")
                        if report.get(key))
    log(f"{'Proba' if dry_run else 'Gotowe'}: {summary or 'brak zmian'}; wyslano {mb(report.get('bytes', 0))}.")
    if smp and "runtime" in parts:
        report["smp"] = smp_register(host, smp_port, timeout=min(timeout, 5), dry_run=dry_run, opener=opener, log=log)
    return report


# ---- ShadowMountPlus ------------------------------------------------------------------

def smp_state(document, title=TITLE, homebrew=HOMEBREW):
    """Registration state of <homebrew>/<title> in a /api/v1/games answer, same
    rules as src/smp_client.c smp_parse_games: ready, pending, absent, collision."""
    if not isinstance(document, dict) or document.get("status") != 0 or not isinstance(document.get("games"), list):
        raise DeployError("ShadowMountPlus: nieoczekiwana odpowiedz /api/v1/games.")
    expected, result, matches = f"{homebrew}/{title}", "absent", 0
    for game in document["games"]:
        if not isinstance(game, dict) or not isinstance(game.get("title_id"), str):
            raise DeployError("ShadowMountPlus: niepelna lista gier.")
        if game["title_id"] != title:
            continue
        path = game.get("path") if isinstance(game.get("path"), str) else ""
        if (game.get("managed") is False and path == expected and game.get("runtime_path") == path and
                game.get("source_type") == "folder" and game.get("installed") is False and
                game.get("mounted") is False and game.get("source_available") is False):
            continue  # tombstone left after a removal
        matches += 1
        if matches > 1:
            return "collision"
        if not path or not isinstance(game.get("managed"), bool):
            raise DeployError("ShadowMountPlus: wpis bez sciezki lub flagi managed.")
        if path != expected or not game["managed"]:
            result = "collision"
            continue
        installed, available, kind = game.get("installed"), game.get("source_available"), game.get("source_type")
        if not isinstance(installed, bool) or not isinstance(available, bool) or not isinstance(kind, str) or not kind:
            raise DeployError("ShadowMountPlus: niepelny wpis gry.")
        result = "ready" if installed and available and kind == "folder" else "pending"
    return result


def smp_register(host, port=SMP_PORT, timeout=5, dry_run=False, opener=urllib.request.urlopen, log=print):
    def post(route, body):
        request = urllib.request.Request(f"http://{host}:{port}{route}", data=json.dumps(body).encode(),
                                         headers={"Content-Type": "application/json", "Accept": "application/json"},
                                         method="POST")
        with opener(request, timeout=timeout) as response:
            return json.loads(response.read(1 << 20))
    try:
        state = smp_state(post("/api/v1/games", {}))
    except DeployError as error:
        log(f"{error} Nic nie zmieniam; rejestracja recznie: docs/DEPLOYMENT.md.")
        return {"state": "unavailable"}
    except (OSError, ValueError) as error:
        log(f"ShadowMountPlus nie odpowiada na {host}:{port} ({type(error).__name__}); API slucha zapewne tylko na "
            "127.0.0.1. Rejestracja PPSA99995 recznie: docs/DEPLOYMENT.md (SMP skanuje /data/homebrew co ~15 s).")
        return {"state": "unreachable"}
    if state in ("ready", "pending"):
        log(f"ShadowMountPlus: {TITLE} {'zarejestrowany' if state == 'ready' else 'czeka na skan'}.")
        return {"state": state}
    if state == "collision":
        log(f"ShadowMountPlus: {TITLE} jest zarejestrowany z innej sciezki; nic nie zmieniam.")
        return {"state": state}
    if dry_run:
        log(f"ShadowMountPlus: {TITLE} niezarejestrowany; zostalby dodany.")
        return {"state": state, "action": "would-add"}
    try:
        answer = post("/api/v1/manual/add", {"path": f"{HOMEBREW}/{TITLE}"})
    except (OSError, ValueError) as error:
        # The add may have happened: never submit it twice, only query later.
        log(f"ShadowMountPlus: brak odpowiedzi na dodanie ({type(error).__name__}); sprawdz Home przed ponowieniem.")
        return {"state": "uncertain"}
    if not isinstance(answer, dict) or answer.get("status") != 0:
        log(f"ShadowMountPlus odmowil dodania {TITLE} (status {answer.get('status') if isinstance(answer, dict) else '?'}).")
        return {"state": "refused"}
    try:
        post("/api/v1/scan", {})
    except (OSError, ValueError):
        pass  # best effort: SMP rescans by itself
    log(f"ShadowMountPlus: dodano {HOMEBREW}/{TITLE}; kafelek pojawi sie po skanie.")
    return {"state": "pending", "action": "added"}


# ---- command line ---------------------------------------------------------------------

def system_python():
    prefix = os.path.realpath(sys.base_prefix) + "/"
    return platform.system() != "Darwin" or prefix.startswith(SYSTEM_PYTHON)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--host", default=os.environ.get("PS5_HOST"), help="adres PS5 (PS5_HOST)")
    parser.add_argument("--port", type=int, default=int(os.environ.get("PS5_FTP_PORT", FTP_PORT)),
                        help="port FTP (PS5_FTP_PORT; ftpsrv 2121)")
    parser.add_argument("--transport", choices=TRANSPORTS, default=os.environ.get("PS5_TRANSPORT", "auto"),
                        help="auto: FTP, a gdy port FTP odrzuca polaczenie - menedzer plikow HTTP (PS5_TRANSPORT)")
    parser.add_argument("--http-port", type=int, default=int(os.environ.get("PS5_HTTP_PORT", HTTP_PORT)),
                        help="port menedzera plikow (PS5_HTTP_PORT; domyslnie 8888)")
    parser.add_argument("--user", default=os.environ.get("PS5_FTP_USER", "anonymous"))
    parser.add_argument("--password-env", metavar="NAME", help="zmienna srodowiskowa z haslem FTP (nigdy nie wypisywane)")
    parser.add_argument("--only", choices=("runtime", "template"), help="tylko jedna czesc")
    parser.add_argument("--dry-run", action="store_true", help="bez zapisu; z --host tylko odczyt listingu")
    parser.add_argument("--verify", choices=("sha", "size"), default="sha",
                        help="sha: ponowne pobranie i SHA-256 (domyslnie); size: tylko rozmiar")
    parser.add_argument("--recheck", action="store_true", help="ignoruj zapisane potwierdzenia sum dla tej konsoli")
    parser.add_argument("--timeout", type=float, default=30)
    parser.add_argument("--retries", type=int, default=3)
    parser.add_argument("--no-smp", action="store_true", help="bez rejestracji w ShadowMountPlus")
    parser.add_argument("--in-title", action="store_true",
                        help="pakiet hosta w tytule PPSA99587 (pw-<wersja>/ i /data/homebrew/PPSA99587/pw.bin; bez PPSA99995)")
    parser.add_argument("--smp-port", type=int, default=SMP_PORT)
    parser.add_argument("--runtime-dir", type=Path, default=RUNTIME, help=argparse.SUPPRESS)
    parser.add_argument("--lock", type=Path, default=PW_LOCK, help=argparse.SUPPRESS)
    parser.add_argument("--state", type=Path, default=STATE, help=argparse.SUPPRESS)
    args = parser.parse_args(argv)
    if not all(1 <= value <= 65535 for value in (args.port, args.smp_port, args.http_port)):
        parser.error("Port musi byc z zakresu 1-65535.")
    if not 0 < args.timeout <= 300 or not 1 <= args.retries <= 10:
        parser.error("Timeout (0, 300] s, proby 1-10.")
    if args.host and not system_python():
        print("Uwaga: uruchom /usr/bin/python3 (Homebrew Python nie ma uprawnienia macOS 'Siec lokalna').",
              file=sys.stderr)
    password = os.environ.get(args.password_env, "") if args.password_env else ""
    parts = (args.only,) if args.only else ("runtime", "template")
    try:
        deploy(args.host, args.port, parts, dry_run=args.dry_run, verify=args.verify, recheck=args.recheck,
               user=args.user, password=password, timeout=args.timeout, retries=args.retries, smp=not args.no_smp,
               smp_port=args.smp_port, runtime=args.runtime_dir, lock=args.lock, state_path=args.state,
               transport=args.transport, http_port=args.http_port, in_title=args.in_title)
    except (DeployError, OSError, EOFError, ftplib.Error, http.client.HTTPException, zipfile.BadZipFile,
            ValueError) as error:
        hint = ""
        if getattr(error, "errno", None) == 65 or isinstance(error.__cause__, OSError) and error.__cause__.errno == 65:
            hint = " (Errno 65: uruchom /usr/bin/python3 - uprawnienie 'Siec lokalna')"
        if isinstance(error, (ConnectionRefusedError, socket.timeout)):
            hint = f" (czy serwer FTP dziala na porcie {args.port}?)"
        if isinstance(error, urllib.error.URLError) and not isinstance(error, urllib.error.HTTPError):
            hint = f" (czy menedzer plikow dziala na porcie {args.http_port}?)"
        print(f"Blad: {error}{hint}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
