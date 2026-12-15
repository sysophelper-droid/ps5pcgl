#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A persistent git tree of the prospero-win fork (docs/FORK_TREE.md, EN docs/en/FORK_TREE.md).

The fork lives in the repository as third_party/prospero-win/patches/NNNN-*.patch, a `git am` series on the pinned
prospero-win revision (UPSTREAM.json "repository"/"revision"). This tool keeps a git tree of that series (default
.local/fork; host git only, no Docker) so a fork change is an ordinary commit and the patch files are its export.

Commands:
  checkout [--force] [--wine]   fetch the pinned revision (shallow, that commit only) and `git am` the series on branch
                                "series" with the title build's identity and dates (docker/runtime/build-title.sh:
                                committer sysophelper, --committer-date-is-author-date); tags fork-base and fork-NNNN.
                                Re-running resets the branch to the series; unexported commits or uncommitted changes
                                are refused without --force. --wine: upstream-patches/ first (build-wine-ps5.sh), then
                                the series - fork-base is then the upstream-patched commit (use another --dir).
  export [--from REV] [--rewrite]
                                git format-patch the series commits after the last tagged one (or after REV) into
                                patches/. A commit at an existing position whose changes and message equal the file's is
                                left alone (--rewrite regenerates it); a changed one is rewritten under the same file
                                name, keeping its envelope (From hash while unchanged, "[PATCH N/M]", signature); a new
                                commit takes the next number. Tags fork-NNNN. The UPSTREAM.json lock is not touched.
  check [--wine]                the series corresponds 1:1 to the patch files (same changed lines; tags in place) and
                                every patch applies in order at fork-base giving the same commits; --wine: also after
                                upstream-patches/ on the pinned revision (tag fork-pin); exit 1 otherwise
  status                        what changed in the tree vs patches/, and patches/ vs the UPSTREAM.json lock

Title context by default: the fork series alone on the revision, as build-title.sh applies it (the build id of the
title is the tip: UPSTREAM.json fork.eboot_build_id). The Wine build applies upstream-patches/ first; most patch files
were written in that tree, so their index lines and hunk positions are the Wine tree's (docs/FORK_TREE.md section 4)."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from dataclasses import dataclass
from pathlib import Path

if __package__:
    from .patch_mail import patch_subject
else:
    from patch_mail import patch_subject

ROOT = Path(__file__).resolve().parent.parent
LOCK = ROOT / "third_party/prospero-win/UPSTREAM.json"
PATCH_DIR = ROOT / "third_party/prospero-win/patches"
UPSTREAM_PATCH_DIR = ROOT / "third_party/prospero-win/upstream-patches"
DEFAULT_DIR = ROOT / ".local/fork"
BRANCH, BASE_TAG, PIN_TAG, TAG = "series", "fork-base", "fork-pin", "fork-{:04d}"
IDENTITY = {"GIT_COMMITTER_NAME": "sysophelper", "GIT_COMMITTER_EMAIL": "sysophelper@gmail.com"}
ZERO = "0" * 40
NAME = re.compile(r"^(\d{4})-.*\.patch$")
SIGNATURE = re.compile(r"\n-- \n([^\n]*)\n\n?\Z")


class ForkError(Exception):
    pass


def git_env() -> dict:
    """The user's git config stays out (format.*, diff.*, am.*, commit.gpgsign): output depends on the tree alone."""
    env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
    env.update(IDENTITY, GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_NOSYSTEM="1", LC_ALL="C", GIT_TERMINAL_PROMPT="0")
    return env


def run(repo: Path, *args: str, data: bytes | None = None) -> subprocess.CompletedProcess:
    return subprocess.run(["git", "-C", str(repo), *args], input=data, capture_output=True, env=git_env())


def git(repo: Path, *args: str, data: bytes | None = None) -> str:
    r = run(repo, *args, data=data)
    if r.returncode: raise ForkError(f"git {' '.join(args[:3])}: {r.stderr.decode(errors='replace').strip()}")
    return r.stdout.decode(errors="replace")


def ref(repo: Path, name: str) -> str:
    """The commit name points to, or ""."""
    r = run(repo, "rev-parse", "-q", "--verify", f"{name}^{{commit}}")
    return r.stdout.decode().strip() if r.returncode == 0 else ""


def pin(lock: Path) -> tuple[str, str]:
    d = json.loads(lock.read_text())
    return d["repository"], d["revision"]


def patch_files(pdir: Path) -> list[Path]:
    files = sorted(p for p in pdir.glob("*.patch") if p.is_file())   # build-title.sh: /patches/*.patch, glob order
    for p in files:
        if not NAME.match(p.name): raise ForkError(f"{p.name}: not NNNN-*.patch")
    return files


def number(p: Path) -> int: return int(p.name[:4])


# --- what a patch says ----------------------------------------------------------------------------------------------

@dataclass
class Envelope:
    """What format-patch varies between the files: From hash, subject prefix, signature (None = no "-- " trailer)."""
    commit: str = ""
    prefix: str = "PATCH"
    signature: str | None = ""   # "" = git's own version string


def envelope(text: str) -> Envelope:
    m = re.match(r"From ([0-9a-f]{40}) ", text)
    s = re.match(r"\[([^\]]*)\]", patch_subject(text.splitlines()))
    t = SIGNATURE.search(text)
    return Envelope(m.group(1) if m else ZERO, s.group(1) if s else "PATCH", t.group(1) if t else None)


def changes(text: str) -> str:
    """A digest of what a diff changes: per file its header lines (paths, modes) and its -/+ lines in order. Context
    lines, hunk positions and index lines are left out: a patch written with -U2 (0062) or in the Wine tree (index
    lines of other blobs) changes the same as the commit `git am` made of it."""
    i = text.find("diff --git ")
    body = SIGNATURE.sub("\n", text[i:]) if i >= 0 else ""
    h, hunk = hashlib.sha256(), False
    for line in body.split("\n"):
        if line.startswith("diff --git "): hunk = False; h.update(b"\0F" + line.encode())
        elif line.startswith("@@"): hunk = True
        elif not hunk:
            if not line.startswith("index "): h.update(b"\0H" + line.encode())
        elif line[:1] in "+-\\": h.update(b"\0L" + line.encode())
    return h.hexdigest()


def commit_changes(d: Path, commit: str) -> str:
    return changes(git(d, "show", "--format=", "--patch", commit))


def mailinfo(d: Path, data: bytes) -> tuple:
    """Author, email, date, subject and message as `git am` takes them from a patch file."""
    with tempfile.TemporaryDirectory() as tmp:
        r = subprocess.run(["git", "mailinfo", f"{tmp}/msg", f"{tmp}/patch"], input=data, capture_output=True,
                           env=git_env(), cwd=d)
        head = dict(l.split(": ", 1) for l in r.stdout.decode(errors="replace").splitlines() if ": " in l)
        msg = Path(f"{tmp}/msg").read_text(errors="replace").strip()
    return head.get("Author"), head.get("Email"), head.get("Date"), head.get("Subject"), msg


def commit_info(d: Path, commit: str) -> tuple:
    an, ae, ad, msg = git(d, "show", "-s", "--date=rfc2822", "--format=%an%x00%ae%x00%ad%x00%B", commit).split("\0")
    subject, _, body = msg.strip().partition("\n\n")
    return an, ae, ad, " ".join(subject.split()), body.strip()


def same_patch(d: Path, commit: str, data: bytes) -> bool:
    """The commit changes what the file changes, with the file's author, date and message."""
    return changes(data.decode(errors="replace")) == commit_changes(d, commit) and mailinfo(d, data) == commit_info(d, commit)


# --- the tree -------------------------------------------------------------------------------------------------------

def tree_ok(d: Path) -> Path:
    if not (d / ".git").exists() or not ref(d, BASE_TAG): raise ForkError(f"{d}: no fork tree (run: scripts/fork.py checkout)")
    return d


def series_commits(d: Path) -> list[str]:
    """fork-base..series, oldest first; the series must be linear on fork-base."""
    commits, prev = [], ref(d, BASE_TAG)
    for line in git(d, "rev-list", "--reverse", "--parents", f"{BASE_TAG}..{BRANCH}").splitlines():
        ids = line.split()
        if ids[1:] != [prev]: raise ForkError(f"{ids[0][:12]}: {BRANCH} is not a linear series on {BASE_TAG}")
        commits.append(ids[0]); prev = ids[0]
    return commits


def tags(d: Path) -> dict[str, str]:
    """fork-NNNN tag -> commit."""
    out = git(d, "for-each-ref", "--format=%(refname:short) %(objectname)", "refs/tags/fork-[0-9]*")
    return dict(line.split() for line in out.splitlines())


def subject(d: Path, commit: str) -> str: return git(d, "show", "-s", "--format=%s", commit).strip()


def am(d: Path, patch: Path) -> None:
    """build-title.sh: GIT_COMMITTER_NAME/EMAIL sysophelper, git am -q --committer-date-is-author-date."""
    r = run(d, "am", "-q", "--committer-date-is-author-date", str(patch))
    if r.returncode:
        run(d, "am", "--abort")
        raise ForkError(f"patch does not apply: {patch.name}\n{(r.stdout + r.stderr).decode(errors='replace').strip()}")


def checkout(d: Path, pdir: Path, lock: Path, force: bool = False, upstream: Path | None = None, say=print) -> str:
    repo, rev = pin(lock)
    d.mkdir(parents=True, exist_ok=True)
    if not (d / ".git").exists(): git(d, "init", "-q")
    git(d, "config", "user.name", IDENTITY["GIT_COMMITTER_NAME"]); git(d, "config", "user.email", IDENTITY["GIT_COMMITTER_EMAIL"])
    if (d / ".git/rebase-apply").exists(): run(d, "am", "--abort")
    if not force and ref(d, f"refs/heads/{BRANCH}") and ref(d, BASE_TAG):
        tagged = set(tags(d).values())
        loose = [c for c in git(d, "rev-list", f"{BASE_TAG}..{BRANCH}").split() if c not in tagged]
        if loose: raise ForkError(f"{len(loose)} unexported commit(s) on {BRANCH}: export them, or checkout --force to drop them")
        if git(d, "status", "--porcelain", "--untracked-files=no").strip():
            raise ForkError("uncommitted changes in the fork tree: commit them, or checkout --force to drop them")
    if not ref(d, rev):
        say(f"fetching {rev[:12]} from {repo}")
        git(d, "fetch", "-q", "--no-tags", "--depth", "1", repo, rev)
    git(d, "checkout", "-q", "--force", "-B", BRANCH, rev)
    git(d, "clean", "-q", "-fdx")
    for t in git(d, "tag", "-l", "fork-*").split(): git(d, "tag", "-d", t)
    git(d, "tag", PIN_TAG, rev)
    if upstream is not None:   # build-wine-ps5.sh: /upstream-patches/*.patch, then /patches/*.patch
        ups = sorted(upstream.glob("*.patch"))
        for p in ups: am(d, p)
        say(f"upstream-patches: {len(ups)} applied (Wine build context)")
    git(d, "tag", BASE_TAG, "HEAD")
    files = patch_files(pdir)
    for p in files:
        am(d, p); git(d, "tag", TAG.format(number(p)), "HEAD")
    head = ref(d, "HEAD")
    say(f"{d}: {BRANCH} = {rev[:12]}{' + upstream-patches' if upstream else ''} + {len(files)} patches, HEAD {head}")
    return head


# --- export ---------------------------------------------------------------------------------------------------------

def format_patch(d: Path, commit: str, num: int, env: Envelope, out: Path) -> Path:
    args = ["format-patch", "-1", commit, "-o", str(out), f"--start-number={num}", "--no-numbered",
            f"--subject-prefix={env.prefix}", "--abbrev=7"]
    if env.commit == ZERO: args.append("--zero-commit")
    if env.signature is None: args.append("--no-signature")
    elif env.signature: args.append(f"--signature={env.signature}")
    path = Path(git(d, *args).strip())
    if env.commit not in ("", ZERO) and env.commit != commit:
        # The recorded From hash names the commit in the tree the patch was first made in (mostly the Wine tree, with
        # upstream-patches/ under it): kept while the patch is unchanged.
        b = path.read_bytes(); path.write_bytes(b.replace(commit.encode(), env.commit.encode(), 1))
    return path


def export(d: Path, pdir: Path, since: str | None = None, rewrite: bool = False, say=print) -> list[Path]:
    tree_ok(d); files, commits = patch_files(pdir), series_commits(d)
    if since:
        start = ref(d, since)
        if not start or (start not in commits and start != ref(d, BASE_TAG)): raise ForkError(f"{since} is not on {BRANCH}")
        first = commits.index(start) + 1 if start in commits else 0
    else:
        tagged, first = set(tags(d).values()), 0
        for i, c in enumerate(commits):
            if c in tagged: first = i + 1
    nxt, written = max((number(p) for p in files), default=0) + 1, []
    with tempfile.TemporaryDirectory() as tmp:
        for i in range(first, len(commits)):
            c, old = commits[i], files[i] if i < len(files) else None
            if old is not None:
                num, data = number(old), old.read_bytes(); env = envelope(data.decode(errors="replace"))
                unchanged = same_patch(d, c, data)
                if unchanged and not rewrite: git(d, "tag", "-f", TAG.format(num), c); continue
                if not unchanged: env.commit = ""    # a changed patch names its own commit
                target = old                         # the file name stays (the build applies them in name order)
            else:
                num, env, target = nxt, Envelope(), None; nxt += 1
            new = format_patch(d, c, num, env, Path(tmp))
            target = target or pdir / new.name
            shutil.move(str(new), target)
            git(d, "tag", "-f", TAG.format(num), c)
            written.append(target)
            say(f"{'new      ' if old is None else 'rewritten'} {target.name}")
    if not written: say("nothing to export")
    else: say("next: scripts/fork.py check --wine (the Wine build applies upstream-patches/ first), checkout (the build's "
              "commit ids), review, then update third_party/prospero-win/UPSTREAM.json (fork.patches: file, sha256, origin)")
    return written


# --- check / status -------------------------------------------------------------------------------------------------

def apply_all(d: Path, start: str, series: list[Path], each=None) -> list[str]:
    """`git am` series in a scratch worktree at start; each(i, worktree) after every patch; the problems."""
    problems = []
    with tempfile.TemporaryDirectory() as tmp:
        wt = Path(tmp) / "wt"
        git(d, "worktree", "add", "-q", "--detach", str(wt), start)
        try:
            for i, p in enumerate(series):
                try: am(wt, p)
                except ForkError as e: problems.append(str(e).splitlines()[0]); break
                if each: problems += each(i, wt)
        finally:
            run(d, "worktree", "remove", "--force", str(wt)); run(d, "worktree", "prune")
    return problems


def check(d: Path, pdir: Path, upstream: Path | None = None, say=print) -> list[str]:
    tree_ok(d); files, commits, tg, problems = patch_files(pdir), series_commits(d), tags(d), []
    if len(commits) != len(files): problems.append(f"{len(commits)} commits on {BRANCH} for {len(files)} patch files")
    for i, p in enumerate(files):
        if i >= len(commits): break
        c, t = commits[i], TAG.format(number(p))
        if tg.get(t) != c: problems.append(f"{p.name}: tag {t} is not commit {i + 1} of {BRANCH}")
        if changes(p.read_text(errors="replace")) != commit_changes(d, c):
            problems.append(f"{p.name}: changes differ from {c[:12]} ({subject(d, c)})")
    for c in commits[len(files):]: problems.append(f"{c[:12]}: not exported ({subject(d, c)})")
    # Every patch applies, in order, at fork-base, and gives the same commits (fixed identity and dates).
    # A commit made by hand (commit --amend, cherry-pick, rebase) has its own committer date: same tree, same message,
    # another id than the build's `git am` gives - a note, realigned by checkout.
    realign = []
    def same(i: int, wt: Path) -> list[str]:
        got = ref(wt, "HEAD")
        if i >= len(commits) or got == commits[i]: return []
        if git(wt, "rev-parse", "HEAD^{tree}") == git(d, "rev-parse", f"{commits[i]}^{{tree}}") and \
                mailinfo(d, files[i].read_bytes()) == commit_info(d, commits[i]):
            realign.append(files[i].name); return []
        return [f"{files[i].name}: applies as {got[:12]}, {BRANCH} has {commits[i][:12]} (another tree or message)"]
    problems += apply_all(d, BASE_TAG, files, same)
    if realign:
        say(f"check: note: {len(realign)} commit(s) from {realign[0]} differ from the build's only in committer data "
            f"(run checkout to get the build's commit ids)")
    if upstream is not None:   # the Wine build's order: upstream-patches/ on the pinned revision, then the series
        if not ref(d, PIN_TAG): raise ForkError(f"no {PIN_TAG} tag (run checkout again)")
        ups = sorted(upstream.glob("*.patch"))
        problems += [f"Wine context: {line}" for line in apply_all(d, PIN_TAG, ups + files)]
    for line in problems: say(f"check: {line}")
    if not problems: say(f"check: {len(files)} patches = {BRANCH} {commits[-1][:12] if commits else '(empty)'}, every patch applies"
                         f"{' (also after upstream-patches/)' if upstream is not None else ''}")
    return problems


def status(d: Path, pdir: Path, lock: Path, say=print) -> list[str]:
    tree_ok(d); files, commits, lines = patch_files(pdir), series_commits(d), []
    for i in range(max(len(files), len(commits))):
        p, c = files[i] if i < len(files) else None, commits[i] if i < len(commits) else None
        if p is None: lines.append(f"new       {c[:12]} {subject(d, c)}")
        elif c is None: lines.append(f"missing   {p.name} (no commit: run checkout)")
        elif same_patch(d, c, p.read_bytes()): continue
        elif changes(p.read_text(errors="replace")) == commit_changes(d, c): lines.append(f"message   {p.name} <- {c[:12]}")
        else: lines.append(f"changed   {p.name} <- {c[:12]} {subject(d, c)}")
    lines += [f"worktree  {l}" for l in git(d, "status", "--porcelain", "--untracked-files=no").splitlines()]
    locked = {e["file"]: e["sha256"] for e in json.loads(lock.read_text()).get("fork", {}).get("patches", [])}
    for p in files:
        if locked.get(p.name) != hashlib.sha256(p.read_bytes()).hexdigest():
            lines.append(f"unlocked  {p.name} ({'not in' if p.name not in locked else 'differs from'} UPSTREAM.json)")
    lines += [f"unlocked  {n} (in UPSTREAM.json, no file)" for n in sorted(set(locked) - {p.name for p in files})]
    for line in lines: say(line)
    if not lines: say(f"clean: {len(files)} patches = {BRANCH}, lock matches")
    return lines


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--dir", type=Path, default=DEFAULT_DIR, help="the fork tree (default .local/fork)")
    ap.add_argument("--patches", type=Path, default=PATCH_DIR, help="the series (default third_party/prospero-win/patches)")
    ap.add_argument("--lock", type=Path, default=LOCK, help=argparse.SUPPRESS)
    ap.add_argument("--upstream-patches", type=Path, default=UPSTREAM_PATCH_DIR, help=argparse.SUPPRESS)
    sub = ap.add_subparsers(dest="cmd", required=True)
    c = sub.add_parser("checkout"); c.add_argument("--force", action="store_true"); c.add_argument("--wine", action="store_true")
    e = sub.add_parser("export"); e.add_argument("--from", dest="since", metavar="REV"); e.add_argument("--rewrite", action="store_true")
    k = sub.add_parser("check"); k.add_argument("--wine", action="store_true"); sub.add_parser("status")
    a = ap.parse_args(argv); d = a.dir.resolve()
    try:
        if a.cmd == "checkout": checkout(d, a.patches, a.lock, a.force, a.upstream_patches if a.wine else None)
        elif a.cmd == "export": export(d, a.patches, a.since, a.rewrite)
        elif a.cmd == "check": return 1 if check(d, a.patches, a.upstream_patches if a.wine else None) else 0
        else: status(d, a.patches, a.lock)
    except ForkError as err:
        print(f"fork: {err}", file=sys.stderr); return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
