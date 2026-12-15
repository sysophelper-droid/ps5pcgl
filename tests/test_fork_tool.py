# SPDX-License-Identifier: GPL-3.0-or-later
"""scripts/fork.py (docs/FORK_TREE.md): the fork's git tree in .local/fork. A small fake upstream in a temporary
directory (no network) carries checkout, export, check and status through a round trip: the series becomes commits
with the title build's identity and dates, unchanged patches stay byte for byte (also when regenerated: the envelope -
From hash, "[PATCH N/M]", signature - is kept), a new commit takes the next number, a changed one keeps its file name.
The real tree (.local/fork, from `scripts/fork.py checkout`) is checked against the lock when it exists."""
from __future__ import annotations

import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))
import fork  # noqa: E402

AUTHOR = {"GIT_AUTHOR_NAME": "sysophelper", "GIT_AUTHOR_EMAIL": "sysophelper@gmail.com"}


def sh(repo: Path, *args: str, date: str | None = None, cdate: str | None = None) -> str:
    env = fork.git_env() | AUTHOR
    if date: env |= {"GIT_AUTHOR_DATE": date, "GIT_COMMITTER_DATE": cdate or date}
    r = subprocess.run(["git", "-C", str(repo), *args], capture_output=True, env=env)
    if r.returncode: raise AssertionError(f"git {args}: {r.stderr.decode()}")
    return r.stdout.decode()


def commit(repo: Path, files: dict, message: str, date: str, cdate: str | None = None) -> str:
    for name, text in files.items():
        (repo / name).parent.mkdir(parents=True, exist_ok=True); (repo / name).write_text(text)
    sh(repo, "add", "-A"); sh(repo, "commit", "-q", "-m", message, date=date, cdate=cdate)
    return sh(repo, "rev-parse", "HEAD").strip()


LINES = "".join(f"line {i}\n" for i in range(1, 41))


class ForkToolTest(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="fork-tool-"))
        self.addCleanup(shutil.rmtree, self.tmp, True)
        up = self.tmp / "upstream"; up.mkdir(); sh(up, "init", "-q")
        self.rev = commit(up, {"a.txt": LINES, "Makefile": "all:\n\techo a\n"}, "upstream v0.2.0", "1700000000 +0000")
        commit(up, {"later.txt": "after the pin\n"}, "upstream after the pin", "1700000100 +0000")  # the pin is not the tip
        # The series, written in a tree of its own (as the real one was, in the Wine tree): applied by git am in the test.
        work = self.tmp / "work"; sh(self.tmp, "clone", "-q", str(up), str(work)); sh(work, "checkout", "-q", self.rev)
        commit(work, {"a.txt": LINES.replace("line 5\n", "line 5 changed\n")}, "ps5steam: first change\n\nWhy it changes.",
               "1790000000 +0200", "1795000000 +0000")
        commit(work, {"b.c": "int b;\n"}, "PC5: a new file with a fairly long subject that git folds over two lines", "1790000100 +0200", "1795000000 +0000")
        commit(work, {"a.txt": LINES.replace("line 5\n", "line 5 changed\n").replace("line 30\n", "line 30 too\n")},
               "ps5steam: third", "1790000200 +0200", "1795000000 +0000")
        self.pdir = self.tmp / "patches"; self.pdir.mkdir()
        out = self.tmp / "fp"
        styles = [["--zero-commit", "--no-signature", "--subject-prefix=PATCH 1/3"], ["--subject-prefix=PATCH 7/8"],
                  ["--signature=2.43.0"]]
        names = ["0001", "0002", "0004"]                     # a gap, as the real series has (0009)
        for i, (style, num) in enumerate(zip(styles, names)):
            c = sh(work, "rev-parse", f"HEAD~{2 - i}").strip()
            p = Path(sh(work, "format-patch", "-1", c, "-N", "--abbrev=7", f"--start-number={int(num)}", "-o", str(out), *style).strip())
            shutil.move(p, self.pdir / p.name)
        # 0002's file name was given by hand (as 0010 or 0027 of the real series): the name stays on export.
        p2 = next(self.pdir.glob("0002-*")); p2.rename(self.pdir / "0002-PC5-hand-named.patch")
        self.lock = self.tmp / "UPSTREAM.json"
        self.lock.write_text(json.dumps({"repository": f"file://{up}", "revision": self.rev, "fork": {"patches": [
            {"file": p.name, "sha256": __import__("hashlib").sha256(p.read_bytes()).hexdigest()} for p in sorted(self.pdir.glob("*.patch"))]}}))
        self.tree = self.tmp / "fork"
        self.say = []

    def files(self) -> dict:
        return {p.name: p.read_bytes() for p in sorted(self.pdir.glob("*.patch"))}

    def checkout(self, **kw) -> str:
        return fork.checkout(self.tree, self.pdir, self.lock, say=self.say.append, **kw)

    def tg(self, *args: str) -> str:
        return sh(self.tree, *args)

    def test_checkout_is_the_series_with_fixed_identity_and_idempotent(self):
        head = self.checkout()
        self.assertEqual(self.tg("rev-parse", "fork-pin").strip(), self.rev)
        self.assertEqual(self.tg("rev-parse", "fork-base").strip(), self.rev)
        self.assertEqual(self.tg("rev-parse", "fork-0004").strip(), head)
        self.assertEqual(self.tg("rev-parse", "--abbrev-ref", "HEAD").strip(), "series")
        log = self.tg("log", "--format=%cn <%ce> %ct %at|%s", "fork-base..series").splitlines()
        self.assertEqual(len(log), 3)
        for line in log:
            who, _, rest = line.partition(" 17")
            self.assertEqual(who, "sysophelper <sysophelper@gmail.com>")
            ct, at = ("17" + rest).split("|")[0].split()
            self.assertEqual(ct, at)                      # --committer-date-is-author-date
        self.assertEqual(self.checkout(), head)           # same patches, same commits
        self.assertEqual(fork.check(self.tree, self.pdir, say=self.say.append), [])
        self.assertEqual(fork.status(self.tree, self.pdir, self.lock, say=self.say.append), [])

    def test_export_round_trip_is_byte_for_byte(self):
        before = self.files(); self.checkout()
        self.assertEqual(fork.export(self.tree, self.pdir, say=self.say.append), [])
        self.assertEqual(fork.export(self.tree, self.pdir, "fork-base", say=self.say.append), [])
        self.assertEqual(self.files(), before)
        # Regenerated from the commits: the envelope (zero From, "[PATCH 7/8]", signature 2.43.0 or none, the From hash
        # of the tree the patch was written in) and the hand-given name are kept.
        written = fork.export(self.tree, self.pdir, "fork-base", rewrite=True, say=self.say.append)
        self.assertEqual(len(written), 3)
        self.assertEqual(self.files(), before)

    def test_export_preserves_mime_encoded_subject_prefix(self):
        patch = self.pdir / "0002-PC5-hand-named.patch"
        data = patch.read_bytes()
        start = data.index(b"\nSubject: ")
        end = data.index(b"\n\n", start)
        patch.write_bytes(data[:start] + b"\nSubject: =?UTF-8?q?[PATCH_7/8]_=C4=84?=\n\t=?UTF-8?B?xJg=?=" + data[end:])
        self.checkout()

        self.assertEqual(fork.mailinfo(self.tree, patch.read_bytes())[3], "ĄĘ")
        fork.export(self.tree, self.pdir, "fork-0001", rewrite=True, say=self.say.append)
        self.assertEqual(fork.envelope(patch.read_text(encoding="utf-8")).prefix, "PATCH 7/8")

    def test_new_and_changed_commits_export(self):
        self.checkout()
        commit(self.tree, {"c.txt": "new\n"}, "ps5steam: a new patch", "1790000300 +0100")
        self.assertIn("new", fork.status(self.tree, self.pdir, self.lock, say=self.say.append)[0])
        self.assertTrue(any("not exported" in p for p in fork.check(self.tree, self.pdir, say=self.say.append)))
        written = fork.export(self.tree, self.pdir, say=self.say.append)
        self.assertEqual([p.name for p in written], ["0005-ps5steam-a-new-patch.patch"])
        text = written[0].read_text()
        self.assertTrue(text.startswith(f"From {self.tg('rev-parse', 'HEAD').strip()} "))
        self.assertIn("Subject: [PATCH] ps5steam: a new patch\n", text)
        self.assertEqual(self.tg("rev-parse", "fork-0005"), self.tg("rev-parse", "HEAD"))
        self.assertEqual(fork.check(self.tree, self.pdir, say=self.say.append), [])
        self.assertEqual(fork.export(self.tree, self.pdir, say=self.say.append), [])
        # Change 0002 (the hand-named one) in history: same file name, its own From hash, the rest re-tagged.
        self.checkout()
        sh(self.tree, "checkout", "-q", "fork-0002"); (self.tree / "b.c").write_text("int b = 2;\n")
        sh(self.tree, "commit", "-q", "-a", "--amend", "--no-edit")
        sh(self.tree, "cherry-pick", "fork-0004", "fork-0005"); sh(self.tree, "branch", "-q", "-f", "series", "HEAD")
        sh(self.tree, "checkout", "-q", "series")
        status = fork.status(self.tree, self.pdir, self.lock, say=self.say.append)
        self.assertTrue(status[0].startswith("changed   0002-PC5-hand-named.patch"), status)
        old = self.files()
        written = fork.export(self.tree, self.pdir, "fork-0001", say=self.say.append)
        self.assertEqual([p.name for p in written], ["0002-PC5-hand-named.patch"])   # 0004, 0005: same changes, left alone
        new = self.files()
        self.assertEqual(sorted(new), sorted(old))
        self.assertIn("+int b = 2;", new["0002-PC5-hand-named.patch"].decode())
        self.assertIn("Subject: [PATCH 7/8] PC5:", new["0002-PC5-hand-named.patch"].decode())
        self.assertTrue(new["0002-PC5-hand-named.patch"].startswith(f"From {self.tg('rev-parse', 'fork-0002').strip()} ".encode()))
        self.assertEqual(fork.check(self.tree, self.pdir, say=self.say.append), [])
        self.assertTrue(any("only in committer data" in l for l in self.say), self.say)   # amended and cherry-picked
        self.checkout()                                    # realigned: the build's commit ids, check without a note
        self.say.clear(); self.assertEqual(fork.check(self.tree, self.pdir, say=self.say.append), [])
        self.assertFalse(any("note" in l for l in self.say))
        self.assertTrue(any(l.startswith("unlocked  0002") for l in fork.status(self.tree, self.pdir, self.lock, say=self.say.append)))

    def test_checkout_keeps_work_unless_forced(self):
        self.checkout()
        commit(self.tree, {"c.txt": "work\n"}, "ps5steam: work in progress", "1790000300 +0100")
        with self.assertRaisesRegex(fork.ForkError, "unexported"): self.checkout()
        sh(self.tree, "reset", "-q", "--hard", "HEAD~1"); (self.tree / "a.txt").write_text("dirty\n")
        with self.assertRaisesRegex(fork.ForkError, "uncommitted"): self.checkout()
        self.checkout(force=True)
        self.assertEqual(fork.check(self.tree, self.pdir, say=self.say.append), [])

    def test_a_patch_that_does_not_apply(self):
        bad = self.pdir / "0003-bad.patch"
        bad.write_text(next(self.pdir.glob("0004-*")).read_text().replace(" line 29\n", " line 2X\n"))
        with self.assertRaisesRegex(fork.ForkError, "does not apply: 0003-bad.patch"): self.checkout()
        self.assertFalse((self.tree / ".git/rebase-apply").exists())

    def test_changes_ignore_context_and_index_lines(self):
        self.checkout()
        c = self.tg("rev-parse", "fork-0004").strip()
        u1 = self.tg("format-patch", "-1", c, "--stdout", "-U1", "--full-index")
        self.assertNotEqual(u1, self.tg("format-patch", "-1", c, "--stdout"))
        self.assertEqual(fork.changes(u1), fork.commit_changes(self.tree, c))
        self.assertNotEqual(fork.changes(u1.replace("+line 30 too", "+line 30 two")), fork.commit_changes(self.tree, c))

    def test_check_in_the_wine_context(self):
        ups = self.tmp / "upstream-patches"; ups.mkdir()
        (ups / "0001-upstream.patch").write_text(
            "From 0000000000000000000000000000000000000000 Mon Sep 17 00:00:00 2001\nFrom: up <up@example.org>\n"
            "Date: Mon, 1 Jan 2024 00:00:00 +0000\nSubject: [PATCH] upstream: makefile\n\n---\n"
            "diff --git a/Makefile b/Makefile\n--- a/Makefile\n+++ b/Makefile\n@@ -1,2 +1,3 @@\n all:\n \techo a\n+\techo up\n")
        self.checkout()
        self.assertEqual(fork.check(self.tree, self.pdir, ups, say=self.say.append), [])
        (ups / "0002-conflict.patch").write_text(  # the line fork 0001 changes, changed first upstream
            "From 0000000000000000000000000000000000000000 Mon Sep 17 00:00:00 2001\nFrom: up <up@example.org>\n"
            "Date: Mon, 1 Jan 2024 00:00:00 +0000\nSubject: [PATCH] upstream: line five\n\n---\n"
            "diff --git a/a.txt b/a.txt\n--- a/a.txt\n+++ b/a.txt\n@@ -4,3 +4,3 @@\n line 4\n-line 5\n+line five\n line 6\n")
        problems = fork.check(self.tree, self.pdir, ups, say=self.say.append)
        self.assertTrue(any(p.startswith("Wine context: patch does not apply") for p in problems), problems)
        wine = self.tmp / "fork-wine"
        fork.checkout(wine, self.pdir, self.lock, upstream=self.tmp / "none", say=self.say.append)
        self.assertEqual(sh(wine, "rev-parse", "fork-base").strip(), self.rev)   # no upstream patches: the same base

    def test_cli(self):
        out, err = io.StringIO(), io.StringIO()
        args = ["--dir", str(self.tree), "--patches", str(self.pdir), "--lock", str(self.lock)]
        with redirect_stdout(out), redirect_stderr(err):
            self.assertEqual(fork.main(args + ["status"]), 1)          # no tree yet
            self.assertEqual(fork.main(args + ["checkout"]), 0)
            self.assertEqual(fork.main(args + ["check"]), 0)
            self.assertEqual(fork.main(args + ["export"]), 0)
            self.assertEqual(fork.main(args + ["status"]), 0)
        self.assertIn("no fork tree", err.getvalue())
        self.assertIn("nothing to export", out.getvalue())
        self.assertIn("clean: 3 patches", out.getvalue())


@unittest.skipUnless((fork.DEFAULT_DIR / ".git").exists(), "no .local/fork (scripts/fork.py checkout)")
class RealForkTreeTest(unittest.TestCase):
    """The real tree: every patch of the series is a commit, the series applies, and a clean tree is the title's build
    id in the lock (fork.eboot_build_id)."""

    def test_real_tree(self):
        lines = []
        lock = json.loads(fork.LOCK.read_text())
        d = fork.DEFAULT_DIR
        self.assertEqual(fork.ref(d, fork.PIN_TAG), lock["revision"])
        problems = fork.check(d, fork.PATCH_DIR, say=lines.append)
        if fork.status(d, fork.PATCH_DIR, fork.LOCK, say=lines.append):
            self.skipTest("the fork tree or patches/ have changes in progress (scripts/fork.py status)")
        self.assertEqual(problems, [])
        if fork.ref(d, fork.BASE_TAG) == lock["revision"]:   # the title context (not checkout --wine)
            self.assertEqual(fork.ref(d, fork.BRANCH), lock["fork"]["eboot_build_id"])


if __name__ == "__main__":
    unittest.main()
