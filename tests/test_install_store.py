"""Install store: records, journal resume, crash/fault injection, verification,
updates with chunk reuse, repair, malicious manifests, removal, moves between
targets, scan/recovery and runs on real exFAT images (hdiutil)."""
import hashlib
import errno
import json
import os
from pathlib import Path
import random
import shutil
import struct
import subprocess
import tempfile
import unittest
import zlib

try:
    from tests.test_storage_targets import Image
except ImportError:  # unittest discover -s tests puts tests/ itself on sys.path
    from test_storage_targets import Image

ROOT = Path(__file__).resolve().parent.parent
ENV = {**os.environ, "ASAN_OPTIONS": "detect_leaks=0:abort_on_error=1", "UBSAN_OPTIONS": "halt_on_error=1"}
NONE, STAGING, DOWNLOADING, VERIFYING, INSTALLED, UPDATING, BROKEN, REMOVING = range(8)
KEEP, WRITE, DIRECTORY, LINK_COPY, LINK_SKIP = range(5)
P_OK, P_NAME, P_COLLISION, P_PATH, P_RESERVED, P_MANIFEST, P_MEMORY, P_DEPOT = range(8)
EXE, DIR, LINK = 32, 64, 512
CRASH = 86


def adler0(data):
    a = b = 0
    for x in data:
        a = (a + x) % 65521
        b = (b + a) % 65521
    return (b << 16) | a


class Depot:
    """Synthetic depot manifest + chunk store in the harness text format."""

    def __init__(self, depot=1001, gid=111, chunk=4096):
        self.depot, self.gid, self.chunk = depot, gid, chunk
        self.files = []  # (flags, size, sha_content, name, link, chunks[(sha,adler,offset,size,data)])
        self.expected = {}

    def add(self, name, data, flags=0, sparse=False, chunk=None, sha_content=True):
        size = chunk or self.chunk
        chunks = []
        for off in range(0, len(data), size):
            piece = data[off:off + size]
            if sparse and not any(piece):
                continue
            chunks.append((hashlib.sha1(piece).digest(), adler0(piece), off, len(piece), piece))
        sha = hashlib.sha1(data).digest() if sha_content else b""
        self.files.append([flags, len(data), sha, name, None, chunks])
        self.expected[name] = data
        return self

    def directory(self, name):
        self.files.append([DIR, 0, b"", name, None, []])
        return self

    def link(self, name, target):
        self.files.append([LINK, 0, b"", name, target, []])
        return self

    def write(self, path, store):
        store = Path(store)
        store.mkdir(parents=True, exist_ok=True)
        lines, chunk_lines = [], []
        for flags, size, sha, name, link, chunks in self.files:
            first = len(chunk_lines)
            for csha, adler, off, csize, data in chunks:
                chunk_lines.append(f"C {csha.hex()} {adler} {off} {csize} {csize + 16}")
                (store / csha.hex()).write_bytes(data)
            nm = name.encode() if isinstance(name, str) else name
            ln = "-" if link is None else (link.encode() if isinstance(link, str) else link).hex()
            lines.append(f"F {flags} {size} {first if chunks else 0} {len(chunks)} {sha.hex() or '-'} {nm.hex()} {ln}")
        Path(path).write_text(f"M {self.depot} {self.gid} {len(lines)} {len(chunk_lines)}\n" + "\n".join(lines + chunk_lines) + "\n")
        return str(path)


def raw_manifest(path, depot, gid, files, chunks):
    """files: (flags,size,first,count,name[,link]); chunks: (data|None, offset, size)."""
    out = [f"M {depot} {gid} {len(files)} {len(chunks)}"]
    for f in files:
        flags, size, first, count, name = f[:5]
        link = f[5] if len(f) > 5 else None
        nm = name.encode() if isinstance(name, str) else name
        out.append(f"F {flags} {size} {first} {count} - {nm.hex() or '='} {'-' if link is None else link.encode().hex()}")
    for data, off, size in chunks:
        data = data or bytes(size)
        out.append(f"C {hashlib.sha1(data).hexdigest()} {adler0(data)} {off} {size} {size}")
    Path(path).write_text("\n".join(out) + "\n")
    return str(path)


def tree(game):
    game = Path(game)
    result = {}
    for p in sorted(game.rglob("*")):
        rel = p.relative_to(game).as_posix()
        if rel.split("/")[0] in (".ps5steam", ".fseventsd") or p.name.startswith("._"):
            continue  # our metadata; macOS exFAT AppleDouble/fsevents files
        if p.is_symlink():
            result[rel] = "link"
        elif p.is_file():
            result[rel] = p.read_bytes()
    return result


def folded(files):
    return {k.lower(): v for k, v in files.items()}


class InstallStoreTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.exe = Path(cls.tmp.name) / "install_store_harness"
        subprocess.run(["/usr/bin/clang", "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-DINSTALL_STORE_TEST",
                        "-Dopen=test_store_open", "-Dfsync=test_store_fsync",
                        "-I", str(ROOT / "src"), str(ROOT / "src/install_store.c"), str(ROOT / "src/i18n.c"), str(ROOT / "src/i18n_plural.c"), str(ROOT / "src/storage_targets.c"),
                        str(ROOT / "src/memory_budget.c"), str(ROOT / "tests/install_store_harness.c"),
                        "-o", str(cls.exe)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.base = Path(self.dir.name).resolve()
        self.games = self.base / "data/ps5pcgamelauncher/games"
        self.store = self.base / "store"
        self.rng = random.Random(1234)

    def tearDown(self):
        self.dir.cleanup()

    def run_h(self, *args, expect_crash=False):
        p = subprocess.run([str(self.exe), *map(str, args)], capture_output=True, text=True, env=ENV, timeout=120)
        if expect_crash:
            self.assertEqual(p.returncode, CRASH, p.stderr[-2000:])
            return None
        self.assertIn(p.returncode, (0, 1), p.stderr[-4000:])
        out = json.loads(p.stdout.strip().splitlines()[-1])
        if "memory" in out:
            self.assertEqual(out["memory"], 0, out)
        return out

    def install(self, *manifests, root=None, appid=440, extra=()):
        return self.run_h("install", root or self.games, appid, self.store, *manifests, *extra)

    def game(self, appid=440, root=None):
        return Path(root or self.games) / f"steam-{appid}"

    def data(self, n):
        return bytes(self.rng.getrandbits(8) for _ in range(n))

    def sample(self, gid=111):
        d = Depot(gid=gid)
        d.add("game.exe", self.data(10000), flags=EXE)
        d.add("data/levels/level1.pak", self.data(9000))
        d.add("data/Zażółć gęślą jaźń.txt", "Polskie znaki działają".encode())
        d.add("data/empty.cfg", b"")
        d.add("data/sparse.bin", bytes(8192) + self.data(100) + bytes(5000), sparse=True)
        d.add("data/no-sha.bin", self.data(3000), sha_content=False)
        d.directory("saves")
        d.directory("data/levels")
        d.link("bin/game-link.exe", "../game.exe")
        d.link("bin/outside", "../../etc/passwd")
        return d

    # ---- fresh install ----
    def test_fresh_install_writes_exact_tree_and_marks_installed(self):
        d = self.sample()
        m = d.write(self.base / "v1.txt", self.store)
        out = self.install(m, extra=["--clock", "1700000000"])
        self.assertEqual((out["rc"], out["stage"]), (0, "done"), out)
        self.assertEqual(out["record"]["state"], INSTALLED)
        self.assertEqual(out["record"]["gids"], [[1001, 111, 111, sum(len(v) for v in d.expected.values()) + 10000]])
        self.assertEqual(out["record"]["created"], 1700000000)
        self.assertEqual(out["plan"]["write"], 6)
        self.assertEqual(out["plan"]["links_copy"], 1)
        self.assertEqual(out["plan"]["links_skipped"], 1)
        self.assertEqual(out["plan"]["dirs"], 2)
        self.assertGreater(out["plan"]["required"], 40000)
        expected = dict(d.expected)
        expected["bin/game-link.exe"] = d.expected["game.exe"]
        self.assertEqual(tree(self.game()), expected)
        self.assertTrue((self.game() / "saves").is_dir())
        meta = sorted(p.name for p in (self.game() / ".ps5steam").iterdir())
        self.assertEqual(meta, ["install.rec", "manifest-1001.bin", "staging"])
        self.assertEqual(list((self.game() / ".ps5steam/staging").iterdir()), [])
        v = self.run_h("verify", self.game(), 1001)
        self.assertEqual((v["rc"], v["bad"], v["missing"]), (0, 0, 0), v)
        self.assertEqual(v["checked"], 6)

    def test_bad_chunk_data_from_cdn_is_rejected(self):
        d = Depot().add("a.bin", self.data(5000))
        m = d.write(self.base / "m.txt", self.store)
        sha = d.files[0][5][0][0].hex()
        (self.store / sha).write_bytes(b"x" * 4096)
        out = self.install(m)
        self.assertEqual((out["rc"], out["stage"], out["errno"]), (-1, "download", 94), out)  # EBADMSG
        self.assertEqual(out["record"]["state"], DOWNLOADING)

    # ---- interruption and resume ----
    def test_interrupted_download_resumes_from_journal(self):
        d = Depot(chunk=1024).add("big.bin", self.data(40 * 1024)).add("small.bin", self.data(100))
        m = d.write(self.base / "m.txt", self.store)
        first = self.install(m, extra=["--limit", "13", "--flush", "4"])
        self.assertEqual(first["stage"], "limit")
        self.assertEqual(first["record"]["state"], DOWNLOADING)
        # close() flushes the remainder, so all 13 chunks are durable.
        self.assertEqual(first["written"], 0)
        second = self.install(m, extra=["--flush", "4"])
        self.assertEqual(second["rc"], 0, second)
        self.assertEqual(second["downloaded"], 41 - 13)
        # Resume checks space only for the rest: the 13 journalled chunks count as written (download_manager).
        self.assertEqual(second["written"], 13 * 1024)
        self.assertEqual(tree(self.game()), d.expected)

    def test_crash_at_every_write_resumes_without_damage(self):
        d = Depot(chunk=512).add("a.bin", self.data(3000)).add("dir/b.bin", self.data(1500))
        m = d.write(self.base / "m.txt", self.store)
        for n in [1, 2, 3, 5, 8, 12, 20, 40]:   # 20: the commit marker write (wave 4); 40: past the last write
            with self.subTest(write=n):
                shutil.rmtree(self.games, ignore_errors=True)
                self.run_h("install", self.games, 440, self.store, m, "--flush", "2", "--fault", f"write:{n}:0", expect_crash=n < 30)
                out = self.install(m, extra=["--flush", "2"])
                self.assertEqual(out["rc"], 0, out)
                self.assertEqual(tree(self.game()), d.expected)
                self.assertEqual(self.run_h("verify", self.game(), 1001)["rc"], 0)

    def test_interleaved_small_files_keep_descriptors_until_complete(self):
        d = Depot(chunk=512)
        for i in range(16):
            d.add(f"small/{i}.bin", self.data(1024))
        m = d.write(self.base / "many.txt", self.store)
        out = self.install(m, extra=["--interleave", "--verified", "--flush", "1024"])
        self.assertEqual((out["rc"], out["downloaded"]), (0, 32), out)
        self.assertEqual(out["staged_io"], {"opens": 16, "syncs": 16})
        self.assertEqual(tree(self.game()), d.expected)

    def test_evicted_partial_files_are_synced_before_checkpoint(self):
        d = Depot(chunk=512)
        for i in range(40):
            d.add(f"small/{i}.bin", self.data(1024))
        m = d.write(self.base / "many.txt", self.store)
        args = ["--interleave", "--verified", "--limit", "40", "--flush", "1024"]
        journal = self.game() / ".ps5steam/journal-1001.bin"
        sidecar = self.game() / ".ps5steam/verified-1001.bin"
        # Fail at the first reopened file, then at journal sync with the sidecar already on disk.
        for sync in (33, 42):
            with self.subTest(sync=sync):
                shutil.rmtree(self.games, ignore_errors=True)
                self.run_h("install", self.games, 440, self.store, m, *args, "--crash-flush", sync, expect_crash=True)
                self.assertFalse(journal.exists())
                self.assertEqual(sidecar.exists(), sync == 42)
        out = self.install(m, extra=args)
        self.assertEqual((out["rc"], out["written"], out["downloaded"]), (0, 0, 40), out)
        self.assertEqual(out["staged_io"], {"opens": 48, "syncs": 40})
        out = self.install(m, extra=["--verified"])
        self.assertEqual((out["rc"], out["written"], out["downloaded"]), (0, 40 * 512, 40), out)
        self.assertEqual(tree(self.game()), d.expected)

    def test_crash_during_commit_and_metadata_resumes(self):
        d = Depot().add("a.bin", self.data(5000)).add("b/c.bin", self.data(7000)).add("e.bin", b"")
        m = d.write(self.base / "m.txt", self.store)
        for op in ["rename", "fsync", "unlink", "mkdir"]:
            for n in range(1, 9):
                with self.subTest(op=op, n=n):
                    shutil.rmtree(self.games, ignore_errors=True)
                    p = subprocess.run([str(self.exe), "install", str(self.games), "440", str(self.store), m, "--fault", f"{op}:{n}:0"],
                                       capture_output=True, text=True, env=ENV, timeout=60)
                    self.assertIn(p.returncode, (0, CRASH), p.stderr[-2000:])
                    out = self.install(m)
                    self.assertEqual(out["rc"], 0, out)
                    self.assertEqual(out["record"]["state"], INSTALLED)
                    self.assertEqual(tree(self.game()), d.expected)

    def test_crash_during_update_commit_resumes(self):
        base = {"keep.bin": self.data(3000), "mod.bin": self.data(5000), "gone.bin": self.data(10), "d/x.bin": self.data(7)}
        v1 = Depot(gid=1)
        for k, v in base.items():
            v1.add(k, v)
        m1 = v1.write(self.base / "v1.txt", self.store)
        v2 = Depot(gid=2).add("keep.bin", base["keep.bin"]).add("mod.bin", base["mod.bin"][:2000] + self.data(4000)) \
            .add("D/x.bin", base["d/x.bin"]).add("new/n.bin", base["mod.bin"])
        m2 = v2.write(self.base / "v2.txt", self.store)
        for op in ["rename", "unlink", "fsync", "mkdir"]:
            for n in range(1, 16):
                with self.subTest(op=op, n=n):
                    shutil.rmtree(self.games, ignore_errors=True)
                    self.assertEqual(self.install(m1)["rc"], 0)
                    p = subprocess.run([str(self.exe), "install", str(self.games), "440", str(self.store), m2, "--fault", f"{op}:{n}:0"],
                                       capture_output=True, text=True, env=ENV, timeout=60)
                    self.assertIn(p.returncode, (0, CRASH), p.stderr[-2000:])
                    out = self.install(m2)
                    self.assertEqual(out["rc"], 0, out)
                    self.assertEqual(out["record"]["state"], INSTALLED)
                    self.assertEqual(out["record"]["gids"][0][1], 2)
                    # Case-insensitive host: an existing directory keeps its spelling ("d" for "D").
                    self.assertEqual(folded(tree(self.game())), folded(v2.expected))
                    self.assertEqual(self.run_h("verify", self.game(), 1001)["rc"], 0)

    def test_interrupted_commit_leaves_a_marker_until_the_record_names_the_new_build(self):
        # Wave 4: a half-committed update looked like a clean old install (record VERIFYING/UPDATING only).
        base = {"keep.bin": self.data(3000), "mod.bin": self.data(5000), "gone.bin": self.data(10)}
        v1 = Depot(gid=1)
        for k, v in base.items():
            v1.add(k, v)
        m1 = v1.write(self.base / "v1.txt", self.store)
        v2 = Depot(gid=2).add("keep.bin", base["keep.bin"]).add("mod.bin", self.data(5000)).add("new.bin", self.data(900))
        m2 = v2.write(self.base / "v2.txt", self.store)
        half = 0
        for n in range(1, 16):
            with self.subTest(n=n):
                shutil.rmtree(self.games, ignore_errors=True)
                self.assertEqual(self.install(m1)["rc"], 0)
                self.assertEqual(self.run_h("commit-pending", self.game())["rc"], 0)
                p = subprocess.run([str(self.exe), "install", str(self.games), "440", str(self.store), m2, "--fault", f"rename:{n}:0"],
                                   capture_output=True, text=True, env=ENV, timeout=60)
                self.assertIn(p.returncode, (0, CRASH), p.stderr[-2000:])
                record = self.run_h("record", self.game())["record"]
                changed = tree(self.game()) != v1.expected
                if record["gids"][0][1] != 2 and changed:
                    half += 1
                    self.assertEqual(self.run_h("commit-pending", self.game())["rc"], 1, n)
                out = self.install(m2)
                self.assertEqual((out["rc"], out["record"]["state"]), (0, INSTALLED), out)
                self.assertEqual(self.run_h("commit-pending", self.game())["rc"], 0)
        self.assertGreater(half, 0, "no crash point inside the commit was reached")

    def test_injected_errors_fail_cleanly_and_retry_succeeds(self):
        d = Depot().add("a.bin", self.data(9000)).add("b.bin", self.data(100))
        m = d.write(self.base / "m.txt", self.store)
        for op, err in [("write", 5), ("fsync", 5), ("rename", 1), ("open", 24), ("mkdir", 13), ("read", 5)]:
            for n in [1, 2, 4, 7]:
                with self.subTest(op=op, n=n):
                    shutil.rmtree(self.games, ignore_errors=True)
                    out = self.install(m, extra=["--fault", f"{op}:{n}:{err}"])
                    if out["rc"] != 0:
                        self.assertNotEqual(out["record"].get("state"), INSTALLED)
                    again = self.install(m)
                    self.assertEqual(again["rc"], 0, again)
                    self.assertEqual(tree(self.game()), d.expected)

    def test_damaged_staging_is_detected_before_install(self):
        d = Depot(chunk=1024).add("a.bin", self.data(8 * 1024)).add("b.bin", self.data(2048))
        m = d.write(self.base / "m.txt", self.store)
        self.install(m, extra=["--limit", "9", "--flush", "1"])
        staging = self.game() / ".ps5steam/staging"
        staged = sorted(staging.iterdir())
        self.assertEqual(len(staged), 2)
        with open(staged[0], "r+b") as f:  # flip a byte of an already journaled chunk
            f.seek(100)
            b = f.read(1)
            f.seek(100)
            f.write(bytes([b[0] ^ 0xFF]))
        out = self.install(m)
        self.assertEqual(out["rc"], 0, out)
        self.assertEqual(out["finish_calls"], 2)  # first finish found the damage
        self.assertEqual(tree(self.game()), d.expected)

    def test_journal_for_other_manifest_or_corrupt_is_discarded(self):
        d1 = Depot(gid=1, chunk=1024).add("a.bin", self.data(6 * 1024))
        m1 = d1.write(self.base / "m1.txt", self.store)
        self.install(m1, extra=["--limit", "3", "--flush", "1"])
        journal = self.game() / ".ps5steam/journal-1001.bin"
        self.assertTrue(journal.exists())
        raw = bytearray(journal.read_bytes())
        self.assertEqual(len(raw), 64 + 1 + 4)
        raw[64] ^= 1
        journal.write_bytes(raw)
        out = self.install(m1)
        self.assertEqual(out["downloaded"], 6)  # corrupt journal -> everything again
        self.assertEqual(tree(self.game()), d1.expected)

    # ---- updates ----
    def test_update_downloads_only_changed_chunks_and_keeps_unchanged_files(self):
        keep, shared, tail = self.data(8192), self.data(4096), self.data(4096)
        v1 = Depot(gid=1).add("keep.bin", keep).add("mod.bin", shared + tail).add("gone.bin", self.data(500)) \
            .add("Case.txt", b"same").add("old/dir.bin", self.data(10))
        v1.directory("olddir")
        m1 = v1.write(self.base / "v1.txt", self.store)
        self.assertEqual(self.install(m1)["rc"], 0)
        inode = os.stat(self.game() / "keep.bin").st_ino
        new_tail = self.data(4096)
        v2 = Depot(gid=2).add("keep.bin", keep).add("mod.bin", shared + new_tail).add("new.bin", tail + b"x") \
            .add("case.txt", b"same").add("moved.bin", shared)
        m2 = v2.write(self.base / "v2.txt", self.store)
        out = self.install(m2)
        self.assertEqual(out["rc"], 0, out)
        plan = out["plan"]
        self.assertEqual(plan["keep"], 1)
        self.assertEqual(plan["write"], 4)
        self.assertEqual(plan["removed"], 4)  # gone.bin, Case.txt (case change), old/dir.bin, olddir
        # Reuse across the whole depot: shared -> mod.bin and moved.bin, tail -> new.bin; case.txt from Case.txt.
        self.assertEqual(plan["reuse"], 4)
        self.assertEqual(out["downloaded"], 2)  # new tail chunk + b"x" chunk
        self.assertEqual(folded(tree(self.game())), folded(v2.expected))  # "Case.txt" keeps its spelling on APFS
        self.assertEqual(os.stat(self.game() / "keep.bin").st_ino, inode)
        self.assertFalse((self.game() / "olddir").exists())
        self.assertEqual(out["record"]["gids"][0][:3], [1001, 2, 2])
        self.assertEqual(self.run_h("verify", self.game(), 1001)["rc"], 0)

    def test_reuse_source_damaged_falls_back_to_download(self):
        a = self.data(4096)
        v1 = Depot(gid=1).add("a.bin", a)
        self.assertEqual(self.install(v1.write(self.base / "v1.txt", self.store))["rc"], 0)
        with open(self.game() / "a.bin", "r+b") as f:
            f.write(b"\0\0\0")
        v2 = Depot(gid=2).add("b.bin", a)
        out = self.install(v2.write(self.base / "v2.txt", self.store))
        self.assertEqual(out["rc"], 0, out)
        self.assertEqual(out["plan"]["reuse"], 1)
        self.assertEqual(out["downloaded"], 1)
        self.assertEqual(tree(self.game()), v2.expected)

    def test_update_interrupted_then_resumed(self):
        v1 = Depot(gid=1, chunk=1024).add("a.bin", self.data(10 * 1024)).add("b.bin", self.data(3000))
        self.install(v1.write(self.base / "v1.txt", self.store))
        v2 = Depot(gid=2, chunk=1024).add("a.bin", self.data(10 * 1024)).add("b.bin", v1.expected["b.bin"])
        m2 = v2.write(self.base / "v2.txt", self.store)
        first = self.install(m2, extra=["--limit", "4"])
        self.assertEqual(first["record"]["state"], UPDATING)
        self.assertEqual(tree(self.game())["a.bin"], v1.expected["a.bin"])  # old copy untouched until commit
        out = self.install(m2)
        self.assertEqual(out["rc"], 0, out)
        self.assertEqual(out["downloaded"], 6)
        self.assertEqual(tree(self.game()), v2.expected)

    def test_dropped_depot_files_are_removed(self):
        a = Depot(depot=1001, gid=1).add("base.bin", self.data(100))
        b = Depot(depot=1002, gid=5).add("dlc/extra.bin", self.data(200))
        ma, mb = a.write(self.base / "a.txt", self.store), b.write(self.base / "b.txt", self.store)
        out = self.install(ma, mb)
        self.assertEqual(out["rc"], 0, out)
        self.assertEqual(out["record"]["depots"], 2)
        out = self.install(ma)
        self.assertEqual(out["rc"], 0, out)
        self.assertEqual(out["removal_plans"], 1)
        self.assertEqual(out["record"]["depots"], 1)
        self.assertEqual(out["record"]["state"], INSTALLED)
        self.assertEqual(tree(self.game()), a.expected)
        self.assertFalse((self.game() / ".ps5steam/manifest-1002.bin").exists())

    def test_file_moved_between_depots_is_not_deleted(self):
        content = self.data(300)
        a1 = Depot(depot=1001, gid=1).add("shared.bin", content).add("a.bin", b"a")
        b1 = Depot(depot=1002, gid=1).add("b.bin", b"b")
        self.install(a1.write(self.base / "a1.txt", self.store), b1.write(self.base / "b1.txt", self.store))
        a2 = Depot(depot=1001, gid=2).add("a.bin", b"a")
        b2 = Depot(depot=1002, gid=2).add("b.bin", b"b").add("shared.bin", content)
        out = self.install(a2.write(self.base / "a2.txt", self.store), b2.write(self.base / "b2.txt", self.store))
        self.assertEqual(out["rc"], 0, out)
        self.assertEqual(out["plans"][0]["removed"], 0)
        self.assertEqual(tree(self.game())["shared.bin"], content)

    # ---- verify and repair ----
    def test_verify_reports_damage_and_repair_downloads_only_bad_chunks(self):
        d = Depot(chunk=1024).add("a.bin", self.data(8 * 1024)).add("b.bin", self.data(3000)).add("c.bin", self.data(500)) \
            .add("d.bin", bytes(2048) + b"z", sparse=True)
        m = d.write(self.base / "m.txt", self.store)
        self.install(m)
        g = self.game()
        with open(g / "a.bin", "r+b") as f:
            f.seek(5000)
            f.write(b"\xff")
        (g / "b.bin").unlink()
        with open(g / "d.bin", "r+b") as f:  # non-zero byte inside a hole
            f.seek(10)
            f.write(b"\x01")
        v = self.run_h("verify", g, 1001)
        self.assertEqual((v["rc"], v["bad"], v["missing"]), (1, 2, 1), v)
        self.assertEqual(v["bad_chunks"], [4, 8, 9, 10, 12])
        out = self.install(m, extra=["--repair"])
        self.assertEqual(out["rc"], 0, out)
        self.assertEqual(out["damage"], {"bad": 2, "missing": 1, "chunks": 5})
        self.assertEqual(out["plan"]["keep"], 1)
        self.assertEqual(out["plan"]["reuse"], 7)  # good chunks of a.bin are copied locally
        self.assertEqual(out["downloaded"], 5)
        self.assertEqual(tree(g), d.expected)
        self.assertEqual(self.run_h("verify", g, 1001)["rc"], 0)

    def test_verify_size_mismatch_and_type_changes(self):
        d = Depot().add("a.bin", self.data(100)).add("b.bin", self.data(100))
        d.directory("dir")
        self.install(d.write(self.base / "m.txt", self.store))
        g = self.game()
        with open(g / "a.bin", "ab") as f:
            f.write(b"extra")
        (g / "b.bin").unlink()
        (g / "b.bin").mkdir()
        os.rmdir(g / "dir")
        v = self.run_h("verify", g, 1001)
        self.assertEqual((v["rc"], v["bad"], v["missing"]), (1, 1, 2), v)

    # ---- malicious manifests ----
    def plan(self, manifest, *extra):
        return self.run_h("plan", manifest, "--game", self.base / "games/steam-1", *extra)

    def test_malicious_names_are_rejected_before_any_write(self):
        cases = {
            "../escape.txt": P_NAME, "/etc/passwd": P_NAME, "a/../../x": P_NAME, "a\\b": P_NAME, "x:y": P_NAME,
            "CON.txt": P_NAME, "trailing.": P_NAME, "ctl\x01": P_NAME, b"bad\xffutf8": P_NAME, "": P_NAME,
            ".ps5steam/install.rec": P_RESERVED, ".PS5STEAM/x": P_RESERVED, "a//b": P_NAME, "x" * 256: P_NAME,
        }
        for name, code in cases.items():
            with self.subTest(name=name):
                m = raw_manifest(self.base / "bad.txt", 1, 1, [(0, 1, 0, 1, name)], [(b"x", 0, 1)])
                out = self.plan(m)
                self.assertEqual((out["rc"], out["plan"]["error"], out["plan"]["error_file"]), (-1, code, 0), out)
        self.assertFalse((self.base / "games").exists())

    def test_case_collisions_and_file_parent_conflicts(self):
        for names in [["Data/A.txt", "data/a.TXT"], ["ŻÓŁW.bin", "żółw.bin"], ["a", "a/b"], ["Dir", "dir/x"]]:
            with self.subTest(names=names):
                files = [(0, 1, i, 1, n) for i, n in enumerate(names)]
                m = raw_manifest(self.base / "c.txt", 1, 1, files, [(b"x", 0, 1), (b"y", 0, 1)])
                out = self.plan(m)
                self.assertEqual((out["rc"], out["errno"], out["plan"]["error"]), (-1, 17, P_COLLISION), out)
        ok = raw_manifest(self.base / "ok.txt", 1, 1, [(DIR, 0, 0, 0, "Dir"), (0, 1, 0, 1, "Dir/x")], [(b"x", 0, 1)])
        self.assertEqual(self.plan(ok)["rc"], 0)

    def test_path_length_limit_includes_install_directory(self):
        name = "/".join(["d" * 200] * 4) + "/f"  # 805 bytes: fine alone, too long below a deep root
        m = raw_manifest(self.base / "l.txt", 1, 1, [(0, 1, 0, 1, name)], [(b"x", 0, 1)])
        self.assertEqual(self.plan(m)["rc"], 0)
        deep = self.run_h("plan", m, "--game", "/" + "r" * 250 + "/steam-1")
        self.assertEqual((deep["rc"], deep["errno"], deep["plan"]["error"]), (-1, 63, P_PATH))

    def test_inconsistent_chunk_layouts_are_rejected(self):
        bad = {
            "overlap_in_file": ([(0, 10, 0, 2, "a")], [(b"12345", 0, 5), (b"67890", 3, 5)]),
            "beyond_size": ([(0, 4, 0, 1, "a")], [(b"12345", 0, 5)]),
            "unsorted": ([(0, 10, 0, 2, "a")], [(b"67890", 5, 5), (b"12345", 0, 5)]),
            "range_out_of_table": ([(0, 5, 0, 2, "a")], [(b"12345", 0, 5)]),
            "shared_chunk_index": ([(0, 5, 0, 1, "a"), (0, 5, 0, 1, "b")], [(b"12345", 0, 5)]),
            "directory_with_chunks": ([(DIR, 5, 0, 1, "d")], [(b"12345", 0, 5)]),
            "zero_size_chunk": ([(0, 5, 0, 1, "a")], [(b"", 0, 0)]),
        }
        for label, (files, chunks) in bad.items():
            with self.subTest(label=label):
                m = raw_manifest(self.base / "x.txt", 1, 1, files, chunks)
                out = self.plan(m)
                self.assertEqual((out["rc"], out["plan"]["error"]), (-1, P_MANIFEST), out)

    def test_previous_of_other_depot_rejected_and_link_policy(self):
        a = raw_manifest(self.base / "a.txt", 1, 1, [(0, 1, 0, 1, "a")], [(b"x", 0, 1)])
        b = raw_manifest(self.base / "b.txt", 2, 1, [(0, 1, 0, 1, "a")], [(b"x", 0, 1)])
        self.assertEqual(self.plan(a, "--previous", b)["plan"]["error"], P_DEPOT)
        links = raw_manifest(self.base / "l.txt", 1, 1, [
            (0, 1, 0, 1, "bin/real.dll"), (LINK, 0, 0, 0, "bin/l1.dll", "real.dll"), (LINK, 0, 0, 0, "l2", "bin\\real.dll"),
            (LINK, 0, 0, 0, "l3", "/abs"), (LINK, 0, 0, 0, "l4", "C:\\x"), (LINK, 0, 0, 0, "l5", "../out"),
            (LINK, 0, 0, 0, "l6", "bin"), (LINK, 0, 0, 0, "l7", "missing")], [(b"x", 0, 1)])
        out = self.plan(links)
        self.assertEqual(out["rc"], 0, out)
        self.assertEqual(out["actions"], [WRITE, LINK_COPY, LINK_COPY, LINK_SKIP, LINK_SKIP, LINK_SKIP, LINK_SKIP, LINK_SKIP])

    def test_cross_depot_same_path_later_depot_wins_and_file_directory_conflict(self):
        # Wave 4: DepotDownloader lets the later depot win (STEAM_DEPOT_PROTOCOL.md 1.2 step 7); a shared
        # path used to fail the whole install as a collision.
        a = raw_manifest(self.base / "a.txt", 1, 1, [(0, 1, 0, 1, "Game.exe"), (DIR, 0, 0, 0, "shared")], [(b"x", 0, 1)])
        b = raw_manifest(self.base / "b.txt", 2, 1, [(0, 1, 0, 1, "game.EXE")], [(b"y", 0, 1)])
        c = raw_manifest(self.base / "c.txt", 3, 1, [(DIR, 0, 0, 0, "Shared"), (0, 1, 0, 1, "shared/c")], [(b"z", 0, 1)])
        d = raw_manifest(self.base / "d.txt", 4, 1, [(0, 1, 0, 1, "shared")], [(b"w", 0, 1)])
        out = self.run_h("plans-check", a, b)
        self.assertEqual((out["rc"], out["errors"], out["actions"], out["shadowed"]), (0, [0, 0], [[5, DIRECTORY], [WRITE]], [1, 0]))
        self.assertEqual(self.run_h("plans-check", a, c)["rc"], 0)
        out = self.run_h("plans-check", a, d)   # a directory in one depot, a file of that name in another
        self.assertEqual((out["rc"], out["errno"], out["errors"]), (-1, 17, [0, P_COLLISION]))

    def test_overlapping_depots_install_the_later_copy_and_verify_clean(self):
        base = Depot(depot=1001, gid=1).add("game.exe", self.data(5000)).add("data/strings.pak", self.data(4000))
        lang = Depot(depot=1002, gid=1).add("data/Strings.pak", self.data(3000))
        same = Depot(depot=1003, gid=1).add("game.exe", base.expected["game.exe"])
        out = self.install(base.write(self.base / "a.txt", self.store), lang.write(self.base / "b.txt", self.store),
                           same.write(self.base / "c.txt", self.store))
        self.assertEqual((out["rc"], out["record"]["state"]), (0, INSTALLED), out)
        self.assertEqual([p["write"] for p in out["plans"]], [0, 1, 1])
        files = folded(tree(self.game()))
        self.assertEqual(files["data/strings.pak"], lang.expected["data/Strings.pak"])
        self.assertEqual(files["game.exe"], base.expected["game.exe"])
        g = self.game()
        self.assertEqual(self.run_h("verify", g, 1001)["rc"], 1)              # alone the base depot looks damaged
        v = self.run_h("verify-layered", g, 1001, 1002, 1003)
        self.assertEqual((v["rc"], v["checked"], v["bad"]), (0, 0, 0), v)
        self.assertEqual(self.run_h("verify-layered", g, 1002, 1003)["rc"], 0)

    def test_fuzzed_manifests_never_crash(self):
        rng = random.Random(99)
        for i in range(150):
            files, chunks = [], []
            for f in range(rng.randint(0, 6)):
                count = rng.randint(0, 3)
                name = "".join(rng.choice("aB/.\\:é ") for _ in range(rng.randint(0, 8)))
                files.append((rng.choice([0, DIR, LINK, EXE]), rng.randint(0, 40), rng.randint(0, 6), count, name, "x"))
            for c in range(rng.randint(0, 6)):
                chunks.append((bytes([rng.randint(0, 255)]) * rng.randint(1, 8), rng.randint(0, 40), rng.randint(1, 8)))
            m = raw_manifest(self.base / "f.txt", 1, 1, files, chunks)
            out = self.plan(m)
            self.assertIn(out["rc"], (0, -1))

    # ---- metadata files ----
    def test_record_versions_corruption_and_backup(self):
        d = Depot().add("a.bin", b"abc")
        m = d.write(self.base / "m.txt", self.store)
        self.install(m)
        rec = self.game() / ".ps5steam/install.rec"
        raw = bytearray(rec.read_bytes())
        self.assertEqual(raw[:8], b"PS5INST1")
        self.assertEqual(len(raw), 72 + 64 * 32 + 4)
        bad = bytearray(raw)
        bad[20] ^= 1
        rec.write_bytes(bad)
        self.assertEqual(self.run_h("record", self.game())["record"], {"rc": -1, "errno": 94})
        (self.game() / ".ps5steam/install.rec.bak").write_bytes(raw)  # interrupted fallback replacement
        self.assertEqual(self.run_h("record", self.game())["record"]["state"], INSTALLED)
        os.unlink(self.game() / ".ps5steam/install.rec.bak")
        newer = bytearray(raw)
        newer[8:12] = struct.pack("<I", 2)
        rec.write_bytes(bytes(newer[:100]))  # future version, different size
        self.assertEqual(self.run_h("record", self.game())["record"], {"rc": -1, "errno": 45})  # ENOTSUP
        out = self.install(m)
        self.assertEqual((out["rc"], out["errno"]), (-1, 45))
        self.assertEqual(rec.read_bytes(), bytes(newer[:100]))  # never overwritten
        rec.write_bytes(raw)
        self.assertEqual(self.run_h("set-state", self.game(), BROKEN)["rc"], 0)
        self.assertEqual(self.run_h("record", self.game())["record"]["state"], BROKEN)
        self.assertEqual(self.run_h("set-state", self.game(), 99)["rc"], -1)

    def test_manifest_model_roundtrip_and_corruption(self):
        d = self.sample()
        m = d.write(self.base / "m.txt", self.store)
        g = self.base / "g"
        (g / ".ps5steam").mkdir(parents=True)
        self.assertEqual(self.run_h("manifest-roundtrip", m, g), {"rc": 0, "errno": 0, "same": 1, "memory": 0})
        path = g / ".ps5steam/manifest-1001.bin"
        good = path.read_bytes()
        for pos in [0, 9, 20, 60, 100, len(good) - 20, len(good) - 1]:
            with self.subTest(pos=pos):
                bad = bytearray(good)
                bad[pos] ^= 0x40
                path.write_bytes(bad)
                self.assertEqual(self.run_h("manifest-load", g, 1001)["errno"], 94)
        for cut in [0, 3, 50, len(good) - 1]:
            path.write_bytes(good[:cut])
            self.assertEqual(self.run_h("manifest-load", g, 1001)["rc"], -1)
        path.write_bytes(good + b"x")
        self.assertEqual(self.run_h("manifest-load", g, 1001)["rc"], -1)
        path.write_bytes(good)
        self.assertEqual(self.run_h("manifest-load", g, 1002)["rc"], 1)
        self.assertEqual(self.run_h("manifest-load", g, 1001)["rc"], 0)

    def test_texts_and_game_dir(self):
        t = self.run_h("texts")
        self.assertEqual(t["states"][INSTALLED], "Zainstalowano")
        self.assertEqual(t["states"][8], "Nieznany stan instalacji")
        self.assertEqual(t["plan"][P_COLLISION], "Pliki różniące się tylko wielkością liter")
        self.assertEqual(self.run_h("game-dir", "/data/ps5pcgamelauncher/games", 440)["path"], "/data/ps5pcgamelauncher/games/steam-440")
        self.assertEqual(self.run_h("game-dir", "relative", 440)["errno"], 22)
        self.assertEqual(self.run_h("game-dir", "/x", 0)["errno"], 22)
        self.assertEqual(self.run_h("game-dir", "/" + "x" * 1000, 1)["errno"], 63)

    # ---- removal ----
    def test_remove_only_game_directory_without_following_links(self):
        a = Depot().add("a.bin", self.data(100)).add("sub/b.bin", self.data(50))
        self.install(a.write(self.base / "a.txt", self.store), appid=440)
        self.install(a.write(self.base / "a.txt", self.store), appid=570)
        outside = self.base / "outside"
        outside.mkdir()
        (outside / "precious.txt").write_text("keep me")
        os.symlink(outside, self.game(440) / "sub/link-to-outside")
        os.symlink(outside / "precious.txt", self.game(440) / "file-link")
        out = self.run_h("remove", self.games, 440)
        self.assertEqual(out["rc"], 0, out)
        self.assertFalse(self.game(440).exists())
        self.assertEqual((outside / "precious.txt").read_text(), "keep me")
        self.assertEqual(tree(self.game(570)), a.expected)
        self.assertEqual(self.run_h("remove", self.games, 440)["rc"], 1)
        # A symlink in place of the game directory: only the link goes away.
        os.symlink(outside, self.game(999))
        self.assertEqual(self.run_h("remove", self.games, 999)["rc"], 0)
        self.assertTrue((outside / "precious.txt").exists())

    def test_interrupted_removal_is_resumed_by_recover(self):
        a = Depot().add("a.bin", self.data(100)).add("d/b.bin", self.data(50)).add("d/e/c.bin", self.data(10))
        self.install(a.write(self.base / "a.txt", self.store))
        self.run_h("remove", self.games, 440, "--fault", "unlink:2:0", expect_crash=True)
        self.assertEqual(self.run_h("record", self.game())["record"]["state"], REMOVING)
        scan = self.run_h("scan", self.base / "data", self.base / "mnt")
        self.assertEqual([(e["appid"], e["state"]) for e in scan["entries"]], [(440, REMOVING)])
        out = self.run_h("recover", self.base / "data", self.base / "mnt")
        self.assertEqual((out["rc"], out["actions"]), (0, 1))
        self.assertFalse(self.game().exists())

    def test_cancelled_remove_and_verify(self):
        a = Depot().add("a.bin", self.data(100)).add("d/b.bin", self.data(50))
        self.install(a.write(self.base / "a.txt", self.store))
        v = self.run_h("verify", self.game(), 1001, "--cancelled")
        self.assertEqual((v["rc"], v["errno"]), (-1, 89))  # ECANCELED, memory released
        out = self.run_h("remove", self.games, 440, "--cancelled")
        self.assertEqual((out["rc"], out["errno"]), (-1, 89))
        self.assertEqual(self.run_h("record", self.game())["record"]["state"], REMOVING)
        self.assertEqual(self.run_h("recover", self.base / "data", self.base / "mnt")["actions"], 1)
        self.assertFalse(self.game().exists())

    def test_remove_works_on_a_completely_full_disk(self):
        mnt = self.base / "mnt/usb0"
        with Image(self, self.base, mnt, "ExFAT", "80m"):
            games = mnt / "ps5pcgamelauncher/games"
            d = Depot().add("a.bin", self.data(5000)).add("b/c.bin", self.data(100))
            self.assertEqual(self.install(d.write(self.base / "m.txt", self.store), root=games)["rc"], 0)
            fd = os.open(mnt / "filler.bin", os.O_WRONLY | os.O_CREAT, 0o644)  # fill every free cluster
            try:
                for size in (1 << 20, 65536, 4096, 512, 1):
                    try:
                        while os.write(fd, bytes(size)) > 0:
                            pass
                    except OSError:
                        pass
            finally:
                os.close(fd)
            for i in range(4096):  # remaining clusters as small files
                try:
                    with open(mnt / f"fill-{i}.bin", "wb", buffering=0) as f:
                        f.write(bytes(4096))
                except OSError:
                    break
            self.assertLess(shutil.disk_usage(mnt).free, 1 << 20)
            with self.assertRaises(OSError):  # no room even for a new record copy
                with open(mnt / "probe.bin", "wb", buffering=0) as f:
                    f.write(bytes(4096))
            out = self.run_h("remove", games, 440)
            self.assertEqual(out["rc"], 0, out)
            self.assertFalse(self.game(root=games).exists())

    # ---- move ----
    def targets(self):
        (self.base / "mnt/usb0").mkdir(parents=True, exist_ok=True)
        return self.base / "data", self.base / "mnt"

    def test_move_internal_to_usb_and_back(self):
        internal, usb = self.targets()
        d = self.sample()
        self.install(d.write(self.base / "m.txt", self.store))
        (self.game() / "user.cfg").write_text("written by the game")  # files outside the manifest move too
        out = self.run_h("move", internal, usb, 1, 16, 440)
        self.assertEqual(out["rc"], 0, out)
        dst = self.game(root=usb / "usb0/ps5pcgamelauncher/games")
        self.assertFalse(self.game().exists())
        expected = tree(dst)
        self.assertEqual(expected["user.cfg"], b"written by the game")
        rec = self.run_h("record", dst)["record"]
        self.assertEqual((rec["state"], rec["target"], rec["flags"], rec["moved_from"]), (INSTALLED, 16, 0, 1))
        self.assertEqual(self.run_h("verify", dst, 1001)["rc"], 0)
        back = self.run_h("move", internal, usb, 16, 1, 440)
        self.assertEqual(back["rc"], 0, back)
        self.assertEqual(tree(self.game()), expected)
        self.assertEqual(self.run_h("move", internal, usb, 1, 1, 440)["errno"], 22)
        self.assertEqual(self.run_h("move", internal, usb, 16, 1, 440)["errno"], 2)

    def test_move_keeps_the_destination_reserve_free(self):
        # Wave 4: a move to /data ignored the console's own 6 GB reserve that installs keep.
        internal, usb = self.targets()
        d = Depot().add("a.bin", self.data(20000))
        self.install(d.write(self.base / "m.txt", self.store))
        out = self.run_h("move", internal, usb, 1, 16, 440, "--keep-free", str(1 << 60))
        self.assertEqual((out["rc"], out["errno"]), (-1, 28), out)
        self.assertEqual(tree(self.game()), d.expected)
        self.assertFalse(self.game(root=usb / "usb0/ps5pcgamelauncher/games").exists())
        self.assertEqual(self.run_h("move", internal, usb, 1, 16, 440, "--keep-free", "0")["rc"], 0)

    def test_move_crash_during_copy_keeps_source(self):
        internal, usb = self.targets()
        d = Depot().add("a.bin", self.data(20000)).add("b.bin", self.data(100))
        self.install(d.write(self.base / "m.txt", self.store))
        self.run_h("move", internal, usb, 1, 16, 440, "--fault", "write:3:0", expect_crash=True)
        dst = self.game(root=usb / "usb0/ps5pcgamelauncher/games")
        self.assertEqual(self.run_h("record", dst)["record"]["state"], STAGING)
        out = self.run_h("recover", internal, usb)
        self.assertEqual(out["actions"], 1)
        self.assertFalse(dst.exists())
        self.assertEqual(tree(self.game()), d.expected)
        self.assertEqual(self.run_h("record", self.game())["record"]["state"], INSTALLED)
        # A new move over the leftover copy also works.
        self.run_h("move", internal, usb, 1, 16, 440, "--fault", "write:2:0", expect_crash=True)
        self.assertEqual(self.run_h("move", internal, usb, 1, 16, 440)["rc"], 0)
        self.assertEqual(tree(dst), d.expected)

    def test_move_crash_after_switch_is_completed_by_recover(self):
        internal, usb = self.targets()
        d = Depot().add("a.bin", self.data(300)).add("x/b.bin", self.data(100))
        self.install(d.write(self.base / "m.txt", self.store))
        self.run_h("move", internal, usb, 1, 16, 440, "--fault", "unlink:1:0", expect_crash=True)
        dst = self.game(root=usb / "usb0/ps5pcgamelauncher/games")
        rec = self.run_h("record", dst)["record"]
        self.assertEqual((rec["state"], rec["flags"]), (INSTALLED, 2))
        scan = self.run_h("scan", internal, usb)
        self.assertEqual(len(scan["entries"]), 2)
        out = self.run_h("recover", internal, usb)
        self.assertEqual(out["rc"], 0)
        self.assertFalse(self.game().exists())
        self.assertEqual(self.run_h("record", dst)["record"]["flags"], 0)
        self.assertEqual(tree(dst), d.expected)

    def test_move_refuses_existing_destination_and_non_installed_source(self):
        internal, usb = self.targets()
        d = Depot().add("a.bin", b"x")
        m = d.write(self.base / "m.txt", self.store)
        self.install(m)
        self.install(m, root=usb / "usb0/ps5pcgamelauncher/games")
        self.assertEqual(self.run_h("move", internal, usb, 1, 16, 440)["errno"], 17)
        self.run_h("set-state", self.game(), UPDATING)
        self.assertEqual(self.run_h("move", internal, usb, 1, 16, 440)["errno"], 16)

    def test_move_carries_every_launch_record_and_leaves_session_state(self):
        """1.4.2 review: the move copied only Steam's metadata (manifest-*, skipped, options), so a moved Epic/GOG game lost
        epic-game.bin / gog-game.bin and its stored manifest and could not start while its source was already gone. Now all
        metadata moves except the install record and install-session state."""
        internal, usb = self.targets()
        d = Depot().add("a.bin", self.data(300))
        self.install(d.write(self.base / "m.txt", self.store))
        meta = self.game() / ".ps5steam"
        keep = {"epic-game.bin": b"E" * 40, "gog-game.bin": b"G" * 40, "epic-manifest-7.bin": b"M" * 64,
                "gog-manifest-9.bin": b"N" * 64, "languages.bin": b"L" * 16, "appinfo.bin": b"A" * 32, "overlay-check": b"1",
                "physx/PhysXCore.dll": b"P" * 10}
        drop = {"journal-1001.bin": b"j", "verified-1001.bin": b"v", "check-1001.bin": b"c", "commit-7": b"",
                "epic-journal-7.bin": b"j", "gog-journal-9.bin": b"j", "epic-direct-7": b"", "epic-stage-7/x": b"s",
                "options.bin.tmp": b"t"}
        for name, body in {**keep, **drop}.items():
            (meta / name).parent.mkdir(parents=True, exist_ok=True)
            (meta / name).write_bytes(body)
        out = self.run_h("move", internal, usb, 1, 16, 440)
        self.assertEqual(out["rc"], 0, out)
        moved = self.game(root=usb / "usb0/ps5pcgamelauncher/games") / ".ps5steam"
        for name, body in keep.items():
            self.assertEqual((moved / name).read_bytes(), body, name)
        for name in drop:
            self.assertFalse((moved / name).exists(), name)
        self.assertFalse((moved / "epic-stage-7").exists())
        self.assertFalse(self.game().exists())

    def test_recovery_needs_the_private_move_record_to_remove_a_source(self):
        """1.4.2 review: a record on a drive (prepared on a PC) saying INSTALLED + MOVED from /data made recovery delete the
        intact /data copy. Now only a private move transaction (written by the move itself) that names both targets and
        matches the copy's inventory completes a switched move."""
        internal, usb = self.targets()
        d = Depot().add("a.bin", self.data(300)).add("x/b.bin", self.data(100))
        m = d.write(self.base / "m.txt", self.store)
        self.install(m)
        usb_games = usb / "usb0/ps5pcgamelauncher/games"
        self.install(m, root=usb_games)
        self.assertEqual(self.run_h("forge-moved", self.game(root=usb_games), 1)["rc"], 0)
        out = self.run_h("recover", internal, usb)
        self.assertEqual((out["rc"], out["actions"]), (0, 0), out)
        self.assertEqual(tree(self.game()), d.expected)                       # the /data copy stays
        self.assertEqual(self.run_h("record", self.game())["record"]["state"], INSTALLED)
        # A genuine move cut short after the switch: completed - but not when the copy lost a file meanwhile.
        shutil.rmtree(usb_games)
        # renames: copy record (STAGING), private move record, copy record (INSTALLED+MOVED), source record (REMOVING)
        self.run_h("move", internal, usb, 1, 16, 440, "--fault", "rename:4:0", expect_crash=True)
        rec = self.run_h("record", self.game(root=usb_games))["record"]
        self.assertEqual((rec["state"], rec["flags"]), (INSTALLED, 2))
        self.assertEqual(self.run_h("record", self.game())["record"]["state"], INSTALLED)
        (self.game(root=usb_games) / "x/b.bin").unlink()
        out = self.run_h("recover", internal, usb)
        self.assertEqual(out["actions"], 0, out)
        self.assertEqual(tree(self.game()), d.expected)
        self.assertTrue(any((self.base / "data.private").glob("move-*.txn")))
        (self.game(root=usb_games) / "x/b.bin").write_bytes(d.expected["x/b.bin"])
        out = self.run_h("recover", internal, usb)
        self.assertEqual(out["rc"], 0, out)
        self.assertFalse(self.game().exists())
        self.assertEqual(tree(self.game(root=usb_games)), d.expected)
        self.assertEqual(list((self.base / "data.private").glob("move-*.txn")), [])   # done: the record goes

    def test_linked_games_folder_on_a_drive_is_never_followed(self):
        """1.4.2 review: <mount>/ps5pcgamelauncher/games as a link (a drive prepared on a PC) - removal, scan and installs
        through it are refused; what the link points at stays untouched."""
        internal, usb = self.targets()
        d = Depot().add("a.bin", self.data(300))
        m = d.write(self.base / "m.txt", self.store)
        elsewhere = self.base / "elsewhere"
        self.install(m, root=elsewhere)
        (usb / "usb0/ps5pcgamelauncher").mkdir(parents=True)
        link = usb / "usb0/ps5pcgamelauncher/games"
        os.symlink(elsewhere, link)
        self.assertEqual(self.run_h("remove", link, 440)["errno"], errno.ELOOP)
        self.assertEqual(self.install(m, root=link, appid=441)["rc"], -1)
        self.assertEqual(tree(self.game(root=elsewhere)), d.expected)
        self.assertFalse(self.game(441, root=elsewhere).exists())
        self.assertEqual([e["target"] for e in self.run_h("scan", internal, usb)["entries"]], [])
        os.unlink(link)
        os.symlink(elsewhere, usb / "usb0/ps5pcgamelauncher/real")   # a link elsewhere in the folder is no obstacle
        link.mkdir()
        self.assertEqual(self.install(m, root=link)["rc"], 0)

    # ---- scan ----
    def test_scan_lists_games_on_all_targets_and_ignores_junk(self):
        internal, usb = self.targets()
        d = Depot().add("a.bin", b"x")
        m = d.write(self.base / "m.txt", self.store)
        self.install(m, appid=10)
        self.install(m, appid=20, root=usb / "usb0/ps5pcgamelauncher/games")
        (self.games / "steam-0123").mkdir()
        (self.games / "steam-abc").mkdir()
        (self.games / "steam-99999999999").mkdir()
        (self.games / "other").mkdir()
        (self.games / "steam-30").mkdir()  # no record
        (self.games / "steam-40" / ".ps5steam").mkdir(parents=True)
        (self.games / "steam-40/.ps5steam/install.rec").write_bytes(b"garbage")
        os.symlink(self.game(10), self.games / "steam-50")
        out = self.run_h("scan", internal, usb)
        got = sorted((e["appid"], e["target"], e["state"], e["record"]) for e in out["entries"])
        self.assertEqual(got, [(10, 1, INSTALLED, 0), (20, 16, INSTALLED, 0), (30, 1, BROKEN, 1), (40, 1, BROKEN, -1)])
        self.assertEqual(self.run_h("scan", internal, usb, 2)["rc"], 1)  # truncated

    def test_not_writable_drive_never_shadows_a_verified_install(self):
        """Codex review of 1.4.3: a USB drive whose write probe failed (NOT_WRITABLE, listed through the read checks) must not
        replace an install of the same game on a verified target. Its duplicate is dropped; its own games stay listed."""
        internal, usb = self.targets()
        d = Depot().add("a.bin", b"x")
        m = d.write(self.base / "m.txt", self.store)
        self.install(m, appid=20)
        usb_games = usb / "usb0/ps5pcgamelauncher/games"
        self.install(m, appid=20, root=usb_games)
        self.install(m, appid=30, root=usb_games)
        both = sorted((e["appid"], e["target"]) for e in self.run_h("scan", internal, usb)["entries"])
        self.assertEqual(both, [(20, 1), (20, 16), (30, 16)])   # both verified: both copies listed (scan order)
        (usb / "usb0/ps5pcgamelauncher").chmod(0o555)
        try:
            got = sorted((e["appid"], e["target"], e["state"]) for e in self.run_h("scan", internal, usb)["entries"])
        finally:
            (usb / "usb0/ps5pcgamelauncher").chmod(0o755)
        self.assertEqual(got, [(20, 1, INSTALLED), (30, 16, INSTALLED)])

    # ---- space ----
    def test_space_check(self):
        out = self.run_h("space", self.base, 1)
        self.assertEqual(out["rc"], 0)
        huge = self.run_h("space", self.base, 1 << 62)
        self.assertEqual((huge["rc"], huge["errno"]), (1, 28))
        wrap = self.run_h("space", self.base, (1 << 64) - 1)  # required + reserve would overflow
        self.assertEqual((wrap["rc"], wrap["errno"]), (1, 28))
        # The 64 MiB reserve itself is checked on a fixed-size exFAT image
        # (test_no_space_on_small_exfat_keeps_other_install): host free space moves.
        self.assertEqual(self.run_h("space", self.base / "missing", 1)["rc"], -1)

    # ---- real exFAT image ----
    def test_install_update_verify_remove_on_exfat(self):
        mnt = self.base / "mnt/usb0"
        with Image(self, self.base, mnt, "ExFAT", "96m"):
            games = mnt / "ps5pcgamelauncher/games"
            v1 = Depot(gid=1).add("Game.exe", self.data(20000)).add("Data/Level.pak", self.data(9000)).add("Case.TXT", b"c")
            v1.directory("Saves")
            out = self.install(v1.write(self.base / "v1.txt", self.store), root=games)
            self.assertEqual(out["rc"], 0, out)
            self.assertEqual(tree(self.game(root=games)), v1.expected)
            v2 = Depot(gid=2).add("Game.exe", self.data(20000)).add("data/level.pak", v1.expected["Data/Level.pak"]) \
                .add("case.txt", b"c")
            out = self.install(v2.write(self.base / "v2.txt", self.store), root=games)
            self.assertEqual(out["rc"], 0, out)
            names = sorted(p.relative_to(self.game(root=games)).as_posix() for p in self.game(root=games).rglob("*")
                           if ".ps5steam" not in p.parts)
            self.assertIn("case.txt", names)
            self.assertNotIn("Case.TXT", names)
            self.assertEqual(self.run_h("verify", self.game(root=games), 1001)["rc"], 0)
            self.assertEqual(self.run_h("remove", games, 440)["rc"], 0)
            self.assertEqual([p for p in games.iterdir() if not p.name.startswith("._")], [])

    def test_disk_filled_during_download_pauses_and_resumes(self):
        mnt = self.base / "mnt/usb0"
        with Image(self, self.base, mnt, "ExFAT", "96m"):
            games = mnt / "ps5pcgamelauncher/games"
            d = Depot(chunk=1 << 20).add("big.bin", os.urandom(12 << 20))
            m = d.write(self.base / "b.txt", self.store)
            filler = mnt / "filler.bin"
            out = self.install(m, root=games, extra=["--flush", "2", "--fill", filler, "--fill-after", "3", "--fill-bytes", str(20 << 20)])
            self.assertEqual((out["rc"], out["stage"], out["errno"]), (-1, "download", 28), out)
            self.assertEqual(out["record"]["state"], DOWNLOADING)
            again = self.install(m, root=games)  # still full: refused before writing anything
            self.assertEqual((again["rc"], again["stage"], again["errno"]), (-1, "open", 28), again)
            filler.unlink()
            done = self.install(m, root=games)
            self.assertEqual(done["rc"], 0, done)
            self.assertLessEqual(done["downloaded"], 12 - 4)  # journaled chunks were kept
            self.assertEqual(tree(self.game(root=games)), d.expected)

    def test_usb_unplugged_during_download_then_resumed(self):
        mnt = self.base / "mnt/usb0"
        d = Depot(chunk=1024).add("a.bin", self.data(20 * 1024))
        m = d.write(self.base / "m.txt", self.store)
        games = mnt / "ps5pcgamelauncher/games"
        image = Image(self, self.base, mnt, "ExFAT", "80m")
        with image:
            out = self.install(m, root=games, extra=["--flush", "1", "--exec-after", "6",
                                                     "--exec", f"hdiutil detach '{mnt}' -force >/dev/null 2>&1"])
            self.assertEqual((out["rc"], out["stage"]), (-1, "download"), out)
            self.assertIn(out["errno"], (2, 5, 6, 9, 70))  # ENOENT/EIO/ENXIO/EBADF/ESTALE: drive gone
            self.assertFalse((mnt / "ps5pcgamelauncher").exists())  # nothing written to the bare mount point
            scan = self.run_h("scan", self.base / "data", self.base / "mnt")
            self.assertEqual(scan["entries"], [])
            subprocess.run(["hdiutil", "attach", str(image.image), "-mountpoint", str(mnt), "-nobrowse"], check=True,
                           capture_output=True, timeout=90)
            again = self.install(m, root=games)
            self.assertEqual(again["rc"], 0, again)
            self.assertLessEqual(again["downloaded"], 20 - 5)  # journaled chunks survived the unplug
            self.assertEqual(tree(self.game(root=games)), d.expected)
            self.assertEqual(self.run_h("verify", self.game(root=games), 1001)["rc"], 0)

    def test_no_space_on_small_exfat_keeps_other_install(self):
        mnt = self.base / "mnt/usb0"
        with Image(self, self.base, mnt, "ExFAT", "80m"):
            games = mnt / "ps5pcgamelauncher/games"
            small = Depot().add("a.bin", self.data(1000))
            self.assertEqual(self.install(small.write(self.base / "s.txt", self.store), root=games, appid=1)["rc"], 0)
            big = Depot(chunk=1 << 20).add("big.bin", os.urandom(20 << 20))
            out = self.install(big.write(self.base / "b.txt", self.store), root=games, appid=2)
            self.assertEqual((out["rc"], out["stage"], out["errno"]), (-1, "open", 28), out)
            self.assertEqual(tree(self.game(1, games)), small.expected)
            self.assertEqual(self.run_h("verify", self.game(1, games), 1001)["rc"], 0)

    # ---- verifier regressions ----
    def test_chunkless_files_and_cluster_rounding_count_toward_space(self):
        # Files without chunks (all zeros) and per-file allocation units used to be
        # ignored by the session space check (only chunk bytes counted), so an
        # install could consume the 64 MiB reserve on exFAT (no sparse files).
        huge = self.run_h("space", self.base, 1)["available"] + (1 << 30)
        zero = Depot(gid=5)
        zero.files.append([0, huge, b"", "zeros.bin", None, []])
        out = self.install(zero.write(self.base / "z.txt", self.store))
        self.assertEqual((out["rc"], out["stage"], out["errno"]), (-1, "open", 28), out)
        self.assertEqual(sorted(p.name for p in self.game().iterdir()), [".ps5steam"])
        mnt = self.base / "mnt/usb0"
        with Image(self, self.base, mnt, "ExFAT", "80m"):
            games = mnt / "ps5pcgamelauncher/games"
            space = self.run_h("space", mnt, 1)
            budget = space["available"] - (64 << 20)
            self.assertGreater(budget, 1 << 20, space)
            zero = Depot(gid=6)
            zero.files.append([0, budget + (1 << 20), b"", "zeros.bin", None, []])
            out = self.install(zero.write(self.base / "z2.txt", self.store), root=games, appid=2)
            self.assertEqual((out["rc"], out["stage"], out["errno"]), (-1, "open", 28), out)
            many = Depot(gid=7)
            count = budget // space["block"] + 64
            for i in range(count):  # 100 B each, but every file takes a whole cluster
                many.add(f"f/{i}.txt", b"p" * 100)
            out = self.install(many.write(self.base / "many.txt", self.store), root=games, appid=3)
            self.assertEqual((out["rc"], out["stage"], out["errno"]), (-1, "open", 28), out)
            fits = Depot(gid=8).add("ok.bin", self.data(5000))
            fits.files.append([0, 3 << 20, b"", "zeros-ok.bin", None, []])
            fits.expected["zeros-ok.bin"] = bytes(3 << 20)
            out = self.install(fits.write(self.base / "fits.txt", self.store), root=games, appid=4)
            self.assertEqual(out["rc"], 0, out)
            self.assertEqual(tree(self.game(4, games)), fits.expected)

    def test_stale_record_backup_with_non_replacing_rename(self):
        # Drivers that refuse rename-over-existing use rec->.bak, tmp->rec. A .bak
        # left by an interrupted replacement used to block every later save.
        d = Depot().add("a.bin", self.data(3000))
        m = d.write(self.base / "m.txt", self.store)
        self.assertEqual(self.install(m, extra=["--no-replace"])["rc"], 0)
        meta = self.game() / ".ps5steam"
        self.assertFalse((meta / "install.rec.bak").exists())
        shutil.copy(meta / "install.rec", meta / "install.rec.bak")
        out = self.run_h("set-state", self.game(), BROKEN, "--no-replace")
        self.assertEqual(out["rc"], 0, out)
        self.assertEqual(self.run_h("record", self.game())["record"]["state"], BROKEN)
        self.assertFalse((meta / "install.rec.bak").exists())

    def test_non_replacing_rename_crash_during_update_resumes(self):
        base = {"keep.bin": self.data(3000), "mod.bin": self.data(5000), "gone.bin": self.data(10)}
        v1 = Depot(gid=1)
        for k, v in base.items():
            v1.add(k, v)
        m1 = v1.write(self.base / "v1.txt", self.store)
        v2 = Depot(gid=2).add("keep.bin", base["keep.bin"]).add("mod.bin", base["mod.bin"][:2000] + self.data(4000)) \
            .add("new/n.bin", base["mod.bin"])
        m2 = v2.write(self.base / "v2.txt", self.store)
        for op in ["rename", "unlink"]:
            for n in range(1, 13):
                with self.subTest(op=op, n=n):
                    shutil.rmtree(self.games, ignore_errors=True)
                    self.assertEqual(self.install(m1, extra=["--no-replace"])["rc"], 0)
                    p = subprocess.run([str(self.exe), "install", str(self.games), "440", str(self.store), m2, "--no-replace",
                                        "--fault", f"{op}:{n}:0"], capture_output=True, text=True, env=ENV, timeout=60)
                    self.assertIn(p.returncode, (0, CRASH), p.stderr[-2000:])
                    out = self.install(m2, extra=["--no-replace"])
                    self.assertEqual(out["rc"], 0, out)
                    self.assertEqual(out["record"]["state"], INSTALLED)
                    self.assertEqual(out["record"]["gids"][0][1], 2)
                    self.assertEqual(tree(self.game()), v2.expected)
                    self.assertEqual(self.run_h("verify", self.game(), 1001)["rc"], 0)

    # ---- fast commit, verification progress, checkpoints (console finding 2026-10-25: ETS2 hashed 34.7 GB again) ----
    VERIFY_PHASE, COMMIT_PHASE, CHECK_PHASE, MOVE_PHASE = "2", "3", "4", "5"

    def stages(self, out, code):
        return [v for c, v in out["stages"] if c == code]

    def test_chunks_verified_on_download_are_not_hashed_again_at_commit(self):
        d = Depot(chunk=4096).add("a.bin", self.data(40 * 1024)).add("dir/b.bin", self.data(9000)).add("e.bin", b"")
        m = d.write(self.base / "m.txt", self.store)
        fast = self.install(m, extra=["--verified"])
        self.assertEqual((fast["rc"], fast["record"]["state"]), (0, INSTALLED), fast)
        self.assertEqual(tree(self.game()), d.expected)
        self.assertEqual(fast["before_finish"], {"verified": 13, "verify_bytes_left": 0})
        self.assertEqual(fast["progress_phases"][self.VERIFY_PHASE][3], 0)       # nothing to read before the commit
        self.assertEqual(self.stages(fast, 18), [0])
        self.assertEqual(fast["progress_phases"][self.COMMIT_PHASE][2:], [len(d.expected["a.bin"]) + 9000] * 2)
        self.assertEqual(sorted(p.name for p in (self.game() / ".ps5steam").iterdir()), ["install.rec", "manifest-1001.bin", "staging"])
        self.assertEqual(self.run_h("verify", self.game(), 1001)["rc"], 0)
        # Chunks written without the caller's SHA-1 check are hashed before the commit, with progress.
        shutil.rmtree(self.games)
        slow = self.install(m)
        self.assertEqual(slow["rc"], 0, slow)
        calls, first, done, total = slow["progress_phases"][self.VERIFY_PHASE]
        self.assertEqual((done, total), (40 * 1024 + 9000, 40 * 1024 + 9000))
        self.assertGreater(calls, 1)
        self.assertEqual(self.stages(slow, 18), [13])

    def test_staged_copy_that_lost_its_tail_is_rehashed_and_fetched_again(self):
        d = Depot(chunk=1024).add("a.bin", self.data(16 * 1024))
        m = d.write(self.base / "m.txt", self.store)
        self.install(m, extra=["--verified", "--limit", "15", "--flush", "1"])
        staged = self.game() / ".ps5steam/staging/1001-0"
        os.truncate(staged, 10 * 1024)       # e.g. a file size that never became durable
        out = self.install(m, extra=["--verified"])
        self.assertEqual(out["rc"], 0, out)
        self.assertEqual((out["finish_calls"], out["downloaded"]), (1, 6))   # chunks past the end are fetched again
        self.assertEqual(self.stages(out, 22), [5])
        self.assertEqual(out["progress_phases"][self.VERIFY_PHASE][3], 0)
        self.assertEqual(tree(self.game()), d.expected)

    def test_crash_at_every_write_with_verified_chunks_never_commits_bad_data(self):
        d = Depot(chunk=512).add("a.bin", self.data(3000)).add("dir/b.bin", self.data(1500))
        m = d.write(self.base / "m.txt", self.store)
        for op, points in [("write", range(1, 46, 2)), ("fsync", range(1, 30, 3)), ("rename", range(1, 24, 2)), ("unlink", range(1, 12))]:
            for n in points:
                with self.subTest(op=op, n=n):
                    shutil.rmtree(self.games, ignore_errors=True)
                    p = subprocess.run([str(self.exe), "install", str(self.games), "440", str(self.store), m, "--flush", "2", "--verified",
                                        "--fault", f"{op}:{n}:0"], capture_output=True, text=True, env=ENV, timeout=60)
                    self.assertIn(p.returncode, (0, CRASH), p.stderr[-2000:])
                    out = self.install(m, extra=["--flush", "2", "--verified"])
                    self.assertEqual((out["rc"], out["record"]["state"]), (0, INSTALLED), out)
                    self.assertEqual(tree(self.game()), d.expected)
                    self.assertEqual(self.run_h("verify", self.game(), 1001)["rc"], 0)

    def legacy_journal(self, path):
        """Rewrites a journal as build 0e41925d7608 wrote it: header bytes 44..63 zero (no sidecar flag)."""
        raw = bytearray(Path(path).read_bytes())
        self.assertEqual(raw[:8], b"PS5JRNL1")
        self.assertEqual(struct.unpack_from("<I", raw, 44)[0], 1)              # this build: sidecar flag
        self.assertEqual(bytes(raw[48:64]), bytes(16))
        raw[44:48] = bytes(4)
        body = bytes(raw[:-4])
        Path(path).write_bytes(body + struct.pack("<I", zlib.crc32(body)))

    def test_journal_of_the_previous_build_resumes_and_trusts_its_chunks(self):
        """Backward compatibility: journals written by build 0e41925d7608 (format v1, no sidecar) resume;
        their done chunks were SHA-1-checked before the write and fsynced before the journal, so the
        commit does not hash them again (the ETS2 case on the console)."""
        d = Depot(chunk=1024).add("a.bin", self.data(20 * 1024)).add("b.bin", self.data(3000))
        m = d.write(self.base / "m.txt", self.store)
        first = self.install(m, extra=["--limit", "15", "--flush", "1"])
        self.assertEqual(first["stage"], "limit")
        meta = self.game() / ".ps5steam"
        self.assertFalse((meta / "verified-1001.bin").exists())    # unverified writes need no sidecar
        journal = meta / "journal-1001.bin"
        self.assertEqual(journal.stat().st_size, 64 + 3 + 4)        # v1 layout unchanged: header, bitmap, CRC
        self.legacy_journal(journal)
        out = self.install(m, extra=["--verified"])
        self.assertEqual(out["rc"], 0, out)
        self.assertEqual(out["downloaded"], 23 - 15)
        self.assertEqual(self.stages(out, 21), [0])                  # legacy journal recognised
        self.assertEqual(out["progress_phases"][self.VERIFY_PHASE][3], 0)
        self.assertEqual(tree(self.game()), d.expected)
        # A legacy journal whose staged data was lost is still caught by the size rule.
        shutil.rmtree(self.games)
        self.install(m, extra=["--limit", "15", "--flush", "1"])
        self.legacy_journal(journal)
        (meta / "staging/1001-0").unlink()
        out = self.install(m)
        self.assertEqual((out["rc"], out["downloaded"]), (0, 23), out)    # lost staged copy: its chunks are fetched again
        self.assertEqual(self.stages(out, 22), [15])
        self.assertEqual(tree(self.game()), d.expected)

    def test_new_journal_stays_readable_by_the_previous_build(self):
        """Forward compatibility: only reserved header bytes change; the bitmap of verified chunks lives
        in a separate sidecar that older builds ignore."""
        d = Depot(chunk=1024).add("a.bin", self.data(12 * 1024))
        m = d.write(self.base / "m.txt", self.store)
        self.install(m, extra=["--verified", "--limit", "7", "--flush", "1"])
        meta = self.game() / ".ps5steam"
        raw = (meta / "journal-1001.bin").read_bytes()
        self.assertEqual(len(raw), 64 + 2 + 4)
        self.assertEqual(struct.unpack_from("<8sIIIIQIII", raw), (b"PS5JRNL1", 1, 64, 1001, 1, 111, 12, 7, 2))
        self.assertEqual(struct.unpack_from("<I", raw, 44)[0], 1)
        self.assertEqual(raw[48:64], bytes(16))
        self.assertEqual(zlib.crc32(raw[:-4]), struct.unpack("<I", raw[-4:])[0])
        side = (meta / "verified-1001.bin").read_bytes()
        self.assertEqual(struct.unpack_from("<8sIIIIQIII", side), (b"PS5JVER1", 1, 64, 1001, 1, 111, 12, 7, 2))
        self.assertEqual(side[64:66], bytes([0x7f, 0]))
        # A sidecar that does not match (other build, damaged) only means "hash again".
        bad = bytearray(side); bad[64] ^= 0x10; (meta / "verified-1001.bin").write_bytes(bytes(bad))
        out = self.install(m, extra=["--verified"])
        self.assertEqual(out["rc"], 0, out)
        self.assertEqual(out["progress_phases"][self.VERIFY_PHASE][3], 7 * 1024)
        self.assertEqual(tree(self.game()), d.expected)

    def test_interrupted_verification_continues_where_it_stopped(self):
        d = Depot(chunk=64 * 1024).add("a.bin", self.data(2 << 20)).add("b.bin", self.data(1 << 20))
        m = d.write(self.base / "m.txt", self.store)
        total = 3 << 20
        out = self.install(m, extra=["--cancel-phase", "2", "--cancel-at", str(1 << 20)])
        self.assertEqual((out["rc"], out["stage"], out["finish_rc"], out["errno"]), (-1, "finish", -1, 89), out)   # ECANCELED
        self.assertLess(out["cancel_latency_ms"], 1000)
        self.assertEqual(out["record"]["state"], DOWNLOADING)          # not "installed", not "damaged"
        self.assertTrue(self.stages(out, 19))                          # checkpoint written
        calls, first, done, seen_total = out["progress_phases"][self.VERIFY_PHASE]
        self.assertEqual(seen_total, total)
        self.assertGreaterEqual(done, 1 << 20); self.assertLess(done, total)
        again = self.install(m)
        self.assertEqual((again["rc"], again["downloaded"]), (0, 0), again)
        left = again["progress_phases"][self.VERIFY_PHASE][3]
        self.assertLessEqual(left, total - (1 << 20))                  # only the rest was read
        self.assertEqual(again["before_finish"]["verify_bytes_left"], left)
        self.assertEqual(tree(self.game()), d.expected)

    def test_cancel_during_commit_keeps_the_marker_and_the_next_finish_completes(self):
        files = {"f%d.bin" % i: self.data(3000 + i) for i in range(6)}
        d = Depot()
        for k, v in files.items():
            d.add(k, v)
        m = d.write(self.base / "m.txt", self.store)
        out = self.install(m, extra=["--verified", "--cancel-phase", "3", "--cancel-at", "1"])
        self.assertEqual((out["rc"], out["finish_rc"], out["errno"]), (-1, -1, 89), out)
        self.assertEqual(out["record"]["state"], DOWNLOADING)
        self.assertEqual(self.run_h("commit-pending", self.game())["rc"], 1)
        renamed = [k for k in files if (self.game() / k).exists()]
        self.assertTrue(0 < len(renamed) < len(files), renamed)
        again = self.install(m, extra=["--verified"])
        self.assertEqual((again["rc"], again["record"]["state"]), (0, INSTALLED), again)
        self.assertEqual(again["progress_phases"][self.VERIFY_PHASE][3], 0)   # committed files: verified bits still count
        self.assertEqual(tree(self.game()), d.expected)
        self.assertEqual(self.run_h("commit-pending", self.game())["rc"], 0)

    def test_explicit_verify_is_full_resumable_and_reports_progress(self):
        d = Depot(chunk=64 * 1024)
        for i in range(8):
            d.add("f%d.bin" % i, self.data(256 * 1024))
        m = d.write(self.base / "m.txt", self.store)
        self.assertEqual(self.install(m, extra=["--verified"])["rc"], 0)
        g = self.game(); total = 8 * 256 * 1024
        full = self.run_h("verify", g, 1001, "--checkpoint")
        self.assertEqual((full["rc"], full["checked"]), (0, 8))
        self.assertEqual(full["progress_phases"][self.CHECK_PHASE][1:], [0, total, total])   # every byte read ("Sprawdź pliki")
        cut = self.run_h("verify", g, 1001, "--checkpoint", "--cancel-at", str(3 * 256 * 1024 + 1000), "--clock", "1700000000")
        self.assertEqual((cut["rc"], cut["errno"]), (-1, 89), cut)
        self.assertLess(cut["cancel_latency_ms"], 1000)
        self.assertTrue((g / ".ps5steam/check-1001.bin").exists())
        with open(g / "f6.bin", "r+b") as f:      # damage after the checkpoint is still found
            f.seek(70000); f.write(b"\x00\x01\x02")
        res = self.run_h("verify", g, 1001, "--checkpoint", "--clock", "1700000600")
        self.assertEqual((res["rc"], res["checked"], res["bad"], res["chunks_bad"]), (1, 8, 1, 1), res)
        resumed = self.stages(res, 20)                     # files done before the pause (progress is reported per 1 MiB)
        self.assertEqual(len(resumed), 1); self.assertIn(resumed[0], (3, 4, 5))
        self.assertEqual(res["progress_phases"][self.CHECK_PHASE][1], resumed[0] * 256 * 1024)
        self.assertFalse((g / ".ps5steam/check-1001.bin").exists())
        # Stale checkpoints (older than 24 h) and checks without --checkpoint start from the first file.
        self.run_h("verify", g, 1001, "--checkpoint", "--cancel-at", str(3 * 256 * 1024 + 1000), "--clock", "1700000000")
        old = self.run_h("verify", g, 1001, "--checkpoint", "--clock", str(1700000000 + 25 * 3600))
        self.assertEqual(old["progress_phases"][self.CHECK_PHASE][1], 0)
        self.assertEqual(self.run_h("verify", g, 1001)["progress_phases"][self.CHECK_PHASE][1], 0)

    def test_move_reports_progress_and_stops_within_a_block(self):
        internal, usb = self.targets()
        d = Depot(chunk=64 * 1024).add("a.bin", self.data(3 << 20)).add("b.bin", self.data(1 << 20))
        self.install(d.write(self.base / "m.txt", self.store), extra=["--verified"])
        cut = self.run_h("move", internal, usb, 1, 16, 440, "--cancel-at", str(1 << 20))
        self.assertEqual((cut["rc"], cut["errno"]), (-1, 89), cut)
        self.assertEqual(tree(self.game()), d.expected)
        self.assertFalse(self.game(root=usb / "usb0/ps5pcgamelauncher/games").exists())
        out = self.run_h("move", internal, usb, 1, 16, 440)
        self.assertEqual(out["rc"], 0, out)
        calls, first, done, total = out["progress_phases"][self.MOVE_PHASE]
        self.assertGreaterEqual(total, 4 << 20); self.assertEqual(done, total); self.assertGreater(calls, 3)


if __name__ == "__main__":
    unittest.main()
