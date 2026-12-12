# The prospero-win fork's git tree (`scripts/fork.py`)

[Polska wersja](../FORK_TREE.md)

Status 2026-11-16. The prospero-win fork lives in the repository as the series `third_party/prospero-win/patches/NNNN-*.patch`
(`git am` on the pinned v0.2.0 revision `644e32e400c555e340d507383398c5d21b39b0b0`, the `repository`/`revision` fields of
`third_party/prospero-win/UPSTREAM.json`). `scripts/fork.py` keeps a persistent git tree of that series in `.local/fork`
(ignored): a fork change is an ordinary commit and the patch files are its export. Host git only — no Docker.

## 1. Commands

```sh
python3 scripts/fork.py checkout            # fetch the revision (shallow, that commit only) + git am the series on "series"
python3 scripts/fork.py status              # what changed in the tree vs patches/, and patches/ vs the lock
python3 scripts/fork.py check [--wine]      # commit <-> file 1:1, every patch applies; --wine: also after upstream-patches/
python3 scripts/fork.py export [--from REV] [--rewrite]   # commits after the last tagged one -> patches/
```

- **checkout** — `git init` (if needed), `git fetch --depth 1 <repository> <revision>`, branch `series` at the revision,
  then each patch in order with `git am -q --committer-date-is-author-date` and the build's identity
  (`GIT_COMMITTER_NAME=sysophelper`, `GIT_COMMITTER_EMAIL=sysophelper@gmail.com`) — exactly as
  `docker/runtime/build-title.sh`. Tags: `fork-pin` (the revision), `fork-base` (the series' base), `fork-NNNN` (each
  patch's commit, the number from the file name). Re-running rebuilds the branch from the files (same patches -> same
  commit ids); it refuses when `series` has unexported commits or there are uncommitted changes (`--force` drops them).
- **export** — `git format-patch` of the commits after the last tagged `fork-NNNN` (or after `--from REV`). A commit at an
  existing position that changes the same as the file, with the same message/author/date, is left alone (`--rewrite`
  regenerates it). A changed commit overwrites the file **under the same name** (the build applies patches in name
  order), with the file's envelope: `From 000…` (`--zero-commit`), the subject prefix (`[PATCH 7/8]` via
  `--subject-prefix`), the signature (`-- 2.43.0`, `-- 2.55.0` or none: `--signature=`/`--no-signature`). A new commit
  takes the next number (maximum + 1; the 0009 gap stays) and `git format-patch`'s name. Export does not change the
  `UPSTREAM.json` lock (`fork.patches`: file, sha256, `origin` — at a runtime release).
- **check** — as many commits as files, tags in place, each commit changes the same as its file (comparing `-`/`+` lines
  and file headers, without context, hunk positions and `index` lines), and the series applies in order in a scratch
  worktree at `fork-base` giving the same commits. A commit changed by hand (`commit --amend`, `cherry-pick`, `rebase`)
  has another committer date — only a note ("run checkout"); after `checkout` the ids are the build's.
  `--wine` also applies `upstream-patches/` and the series on `fork-pin` (the `build-wine-ps5.sh` order). Exit code 1 on problems.
- **status** — positions `new` (unexported commit), `changed` (other changes than the file), `message` (same changes,
  other message/author/date), `missing`, uncommitted files (`worktree`) and `unlocked` (file ≠ sha256 in `UPSTREAM.json`).

The user's git config is switched off (`GIT_CONFIG_GLOBAL=/dev/null`, `GIT_CONFIG_NOSYSTEM=1`): `format.*`, `diff.*`, `am.*`
or commit signing do not change the output. The tree has a local `user.name/email` = sysophelper.

## 2. Typical work

```sh
python3 scripts/fork.py checkout
cd .local/fork && $EDITOR native/pw_wine_display.c && git commit -am "ps5steam: …"   # a new patch
python3 scripts/fork.py export                 # -> patches/0074-ps5steam-….patch, tag fork-0074
python3 scripts/fork.py check --wine           # also in the Wine build's order
python3 scripts/fork.py checkout               # the build's commit ids (tip = the next fork.eboot_build_id)
python3 scripts/fork.py status                 # "unlocked 0074…" — add to UPSTREAM.json at the release
```

Fixing an existing patch: `git rebase -i fork-base` in `.local/fork` (edit), then `export --from fork-NNNN^`
(e.g. `--from fork-0044` for 0045) — the changed file is overwritten under its name, unchanged ones stay.

## 3. Title context vs Wine context

- The **title** build (`build-title.sh`) applies only the fork series to the revision; the `fork.py` tree mirrors that
  context. Result on the real series (2026-11-16): `checkout` of 72 patches, tip `e6e31c38c0fb53e19b91f4b1fc3b01f2d7340074` =
  `fork.eboot_build_id` in `UPSTREAM.json` (runtime `0.2.0-ps5steam.22`); `check` and `check --wine` without problems.
- The **Wine modules** build (`build-wine-ps5.sh`) first applies `third_party/prospero-win/upstream-patches/` (4 upstream
  patches: #688 and others; they change `Makefile`, `tests/test_build_wine_ps5.py`, `wine/ps5/pw_wine_heap.c`, among
  others), then the series. `checkout --wine --dir .local/fork-wine` builds such a tree (`fork-base` = the top of
  upstream-patches; tip `3065f135a977…` — the `From` hash of 0073: the series was written in that tree). A patch whose
  context depends on upstream-patches (e.g. 0062 — hunks in `Makefile` and `tests/test_build_wine_ps5.py`, written with
  2 lines of context in the Wine tree) must apply in both contexts: always `check --wine` after a change.

## 4. Byte-for-byte reproduction

`export` without `--rewrite` does not touch unchanged patches, so exporting the unchanged series gives identical files
(test `test_export_round_trip_is_byte_for_byte` and a run on the real series: `export --from fork-base` -> 0 changes).
Forced regeneration (`--rewrite`) keeping the envelope (options: `--no-numbered --subject-prefix=… --abbrev=7`,
`--zero-commit`, `--signature=…`/`--no-signature`, the recorded `From` hash) reproduces byte for byte:

| Context | Identical | Differences |
|---|---|---|
| title (`checkout`) | 36/72 | `index` lines and hunk positions of the Wine tree |
| Wine (`checkout --wine`) | 50/72 | 0001, 0003–0006, 0008, 0012–0014, 0016–0020, 0054–0060, 0062 |
| neither | — | **0004, 0006, 0008, 0014, 0016, 0062** |

Not reproducible in either context: 0004, 0008, 0014, 0016 — written on an intermediate tree of another order (their
`index` lines and hunk numbers match no prefix of the series); 0006 and 0062 — reduced context (`-U2` hunks / hand edits).
`index` lines name the blobs of the tree the patch was written in, so they do not matter to `git am` (without `-3`) —
which is why `check` compares changed lines rather than text, and `export` rewrites only changed patches.

## 5. Tests

`tests/test_fork_tool.py`: a fake upstream in a temporary directory (no network) — checkout (identity, dates, tags,
idempotence), the export round trip byte for byte (also `--rewrite` with zero/`[PATCH 7/8]`/no-signature/foreign-hash
envelopes and a hand-given name), a new and a changed commit, protection of work, a patch that does not apply, the
context-free comparison, `check --wine`, the CLI. `RealForkTreeTest` — only when `.local/fork` exists: `check` without
problems, `fork-pin` = the revision, and a clean tree in the title context = `fork.eboot_build_id`.

```sh
.toolchain/contract-python/bin/python -m unittest tests.test_fork_tool -v
```
