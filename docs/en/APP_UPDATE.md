# App self-update

[Polska wersja](../APP_UPDATE.md)

Status: **implemented and verified on the host 2026-12-13** (`src/app_update.c`, shared download `src/release_fetch.c`;
tests `tests/test_app_update.py` 24/24, ASan/UBSan, commit `93b17d6`). On the console — not verified yet
(APP_UPDATE_VERIFICATION.md). Plan: NIGHT_PLAN_2026-12-13.md
stage 1b. The design, states and limits are also described in the header `src/app_update.h`.

## 1. Purpose and UI

The app (`PPSA99587`, folder `/data/homebrew/PPSA99587`, seen as `/app0`) checks GitHub releases itself, downloads a newer
version, swaps its folder keeping a rollback copy and restarts. The runtime download is described in
[RUNTIME_FETCH.md](RUNTIME_FETCH.md).

In the UI (generic description; the integration is still changing): a check at start and on demand in Settings (row
"App update": version, notes, install, restore the previous version), a test-channel switch, and after an install or a
restore — a restart of the app (`sceSystemServiceLoadExec("/app0/eboot.bin", "updated=1")`).

## 2. Release selection

| Rule | Detail |
| --- | --- |
| Source | `GET https://api.github.com/repos/<owner>/<repo>/releases?per_page=10` (never `latest`), unauthenticated, answer up to 2 MiB |
| Drafts | skipped (`draft`) |
| Prerelease | only on the test channel (`APP_UPDATE_CHANNEL_TEST`) |
| Tag | exactly `vX.Y.Z` (no leading zeros; MAJOR ≤ 99, MINOR/PATCH ≤ 999 — [VERSIONING.md](VERSIONING.md)); must be above the installed version |
| Asset | regular release: only `PPSA99587-X.Y.Z.zip`; prerelease: `PPSA99587-X.Y.Z-test.zip` (first), and when it is absent `PPSA99587-X.Y.Z.zip` (releases before 1.4.0); a broken `-test` asset is not replaced by the other one; state `uploaded`, size up to 512 MiB |
| Digest | the API's `digest` field = `sha256:<hex>`; missing or malformed → release refused (`APP_UPDATE_E_DIGEST`) |
| JSON strictness | `draft`/`prerelease` must be booleans; a repeated key among `tag_name`/`draft`/`prerelease`/`assets`/`name`/`digest`/`size`/`state` rejects the release |
| Notes | plain UTF-8 text up to 2 KiB: tags, control characters and bidi controls removed |
| Download address | built in code (`/<owner>/<repo>/releases/download/<tag>/<asset>` on `github.com`, asset = one of the version's two fixed names), not taken from JSON; install refuses a `-test` name without `prerelease` |

The `-test` name exists for the ProsperoStore catalogue: its bot proposes the newest release including prereleases, looking for
the asset `PPSA99587-<new version>.zip` — a test build under another name never reaches the catalogue ([VERSIONING.md](VERSIONING.md) §4).

Installed version = max(build version, `contentVersion` of the app folder's `sce_sys/param.json`) — after an install, before
the restart, the check no longer offers the same version.

## 3. Work folder

`<private /data root>/update` = `/data/ps5pcgamelauncher/update` (same file system as `/data/homebrew`, owned by this
title, out of reach of ShadowMount and homebrew-loader scans — the backup sits three levels deeper under a name that is not
a title ID).

| File | Role |
| --- | --- |
| `journal` | swap journal: operation (1 install, 2 restore) and state 1–4; written atomically |
| `download/<asset>` (+ `.part`) | the zip being downloaded; resumed; reused only when it is a regular file of the asset size with a matching digest; stale zips removed |
| `staging/PPSA99587/` | the unpacked new version |
| `staging.lst` | SHA-256, size and name of every staged file (after validation, before state 1) |
| `prev/` | full copy of the previous version (for rollback) |
| `prev.lst` | SHA-256 list of the backup (taken while preparing the backup) |
| `prev.added` | files the swap added (a restore deletes them) |
| `prev.tmp/`, `prev.lst.tmp`, `prev.added.tmp`, `remove.lst` | temporaries during a swap |
| `check.next` | next allowed API request after 403/429 (at most 24 h ahead; absurd values ignored) |

## 4. Install, swap, restore, resume

1. **Download** into `download/` (never into the app folder), size and SHA-256 from the API checked (shared `release_fetch`
   guarantees: host list, TLS, digest recomputed from disk — [RUNTIME_FETCH.md](RUNTIME_FETCH.md) §5).
2. **Unpack** into `staging/PPSA99587` (limits: 1 GiB unpacked, 1024 files, depth 8, path 256 B) and **validate**: regular
   files and folders only, `sce_sys/param.json` with `titleId` `PPSA99587`, `contentVersion` = the tag's version and above
   the installed one, `eboot.bin` present.
3. **Space:** zip + total size from the central directory (or the 1 GiB cap) + the app-folder backup, beyond the `/data`
   reserve (60 GiB).
4. **Journaled swap:**

| State | Name | What happens | When interrupted |
| --- | --- | --- | --- |
| 1 | BACKUP | full copy of the app folder into `prev.tmp`, lists `prev.added.tmp` and `remove.lst` | discarded, app folder untouched |
| 2 | SWAP | `prev.tmp` → `prev` (the old backup dropped only now), every staged file `rename`d into place, files in `remove.lst` deleted | finished at the next start (files already validated); if that fails → state 4 |
| 3 | CLEANUP | staging, zip and lists removed; journal last | cleanup finished |
| 4 | RESTORE | app folder restored from `prev` (idempotent) | repeated at the next start; never rolled forward again |

**1.4.6 (O18).** During install and rollback the updater checks size, SHA-256 and permissions
(0755 for `.bin`, `.elf`, `.prx`, `.sprx`, 0644 for the rest). If they match and the file has one link,
it keeps the installed file in place. It moves the verified staged copy into `prev.tmp`, saving one write
of the file contents. The backup is independent. A full unpack and space for the full backup are still required.
Before activation and on recovery in state 2, each `staging.lst` entry missing from staging must match the installed
file (including after a previous `rename`). A mismatch triggers restoration from backup.
In state 4 the updater first checks the backup inventory against `prev.lst`. A missing file, unexpected name
or size mismatch stops recovery before the first replacement. The journal stays pending until the backup is repaired.

Each `rename` is atomic within `/data`: every path is always the old or the new file; the running `eboot.bin` keeps its old
inode. Before every journal write the folders touched by a `rename` or copy are `fsync`ed; staging is `fsync`ed before
state 2. Staged files are compared with `staging.lst` before activation and again on recovery (a mismatch → restore, never
finish). An unreadable journal (only outside damage) = state 2 when `prev` and staging exist without `prev.tmp`, otherwise
discarded.

5. **Restore** (`app_update_rollback`): the same swap with the source = a copy of `prev` (only when every file matches
   `prev.lst`) and the removal list = `prev.added`; afterwards `prev` holds the version left, so a restore can be undone.
6. **Resume at start** (`app_update_resume_on_start`, after `app_paths_init`, before workers): 0 nothing, 1 finished,
   2 discarded, 3 rolled back from the backup; an error → the journal stays, retried at the next start. Leftovers without a
   journal are cleaned.
7. **Restart** (`app_update_restart`) into the new version.

No links in any path component under the work folder and the app folder (`lstat` on every level, files
`O_NOFOLLOW|O_NONBLOCK`, temporaries `O_EXCL`); `remove.lst`/`prev.added` entries are applied only when they belong to this
transaction's file sets. Work folder and app folder on different file systems → `APP_UPDATE_E_XDEV`, nothing changed
(checked with a probe `rename`).

## 5. Rate limiting

- Unauthenticated GitHub API: 60 requests/h per IP address — at most one request per start, result kept in memory.
- "Check now" in Settings reuses a result younger than 60 s (`APP_UPDATE_RECHECK_SECONDS`).
- A 403/429 answer → `APP_UPDATE_E_RATE` and requests blocked for 900 s (`APP_UPDATE_RATE_BLOCK_SECONDS`), stored in
  `check.next` (survives a restart). `Retry-After`/`X-RateLimit-Reset` are not read — a fixed block.
- No network is not cached: an automatic check retries after 60 s, a forced one at once.

## 6. Result codes

| Code | Name | Meaning |
| --- | --- | --- |
| 0 | `APP_UPDATE_OK` | update available / done |
| 1 | `APP_UPDATE_NONE` | app up to date / nothing to do |
| −1 | `APP_UPDATE_E_ARG` | bad argument |
| −2 | `APP_UPDATE_E_NET` | connect, TLS, read |
| −3 | `APP_UPDATE_E_HTTP` | unexpected status (e.g. 404 while the repository is private) |
| −4 | `APP_UPDATE_E_RATE` | 403/429: rate limit, blocked for a while |
| −5 | `APP_UPDATE_E_JSON` | the answer is not a release list |
| −6 | `APP_UPDATE_E_SIZE` | answer or asset over its limit |
| −7 | `APP_UPDATE_E_DIGEST` | newer release without a valid digest, or the downloaded file mismatches |
| −8 | `APP_UPDATE_E_ASSET` | newer release without an acceptable asset (regular release: `PPSA99587-X.Y.Z.zip`; prerelease: `PPSA99587-X.Y.Z-test.zip`, as a fallback `PPSA99587-X.Y.Z.zip`) or with a bad size |
| −9 | `APP_UPDATE_E_DOWNLOAD` | other download failure |
| −10 | `APP_UPDATE_E_ZIP` | unpack failed (damage, path escape, limits) |
| −11 | `APP_UPDATE_E_PACKAGE` | bad package: no `PPSA99587/`, `eboot.bin`, `param.json`, a link, too deep / too many |
| −12 | `APP_UPDATE_E_TITLE` | `titleId` in `param.json` is not `PPSA99587` |
| −13 | `APP_UPDATE_E_VERSION` | `contentVersion` not above the installed one or not the tag's |
| −14 | `APP_UPDATE_E_SPACE` | not enough space on `/data` |
| −15 | `APP_UPDATE_E_IO` | file operation (errno in the status) |
| −16 | `APP_UPDATE_E_XDEV` | work folder and app folder on different file systems |
| −17 | `APP_UPDATE_E_ROOT` | no private `/data` root: updates unavailable |
| −18 | `APP_UPDATE_E_BUSY` | another update operation runs |
| −19 | `APP_UPDATE_E_CANCELLED` | cancelled (possible until the swap starts) |
| −20 | `APP_UPDATE_E_NO_PREV` | no valid backup to restore |
| −21 | `APP_UPDATE_E_JOURNAL` | unfinished swap or unreadable journal |
| −22 | `APP_UPDATE_E_MEMORY` | out of memory |
| −23 | `APP_UPDATE_E_LIMIT` | app folder over the file, depth or name limits |

Stages (`APP_UPDATE_STAGE_*`): 1 check, 2 download, 3 unpack, 4 verify, 5 backup, 6 swap, 7 cleanup, 8 done, 9 resume,
10 restore. Diagnostics (codes 1100+ `runtime.stage`/`runtime.failed`, with HTTP status and errno):
[DIAGNOSTICS.md](DIAGNOSTICS.md), "Runtime download and app update".

## 7. Known limits (by decision)

- **No signature:** no release manifest signed with a key outside GitHub; the only trust anchor is the `digest` from the
  GitHub API over TLS. A compromised account or repository can publish a version the app will install.
- **No security floor for rollback:** any version in the backup can be restored, including one with a fixed bug.
- **Retired files stay:** files of the old version that the new package lacks stay in the folder (harmless).
- **Letter case:** names compared exactly — we assume the PS5 `/data` (UFS) is case-sensitive.
- Other homebrew with the same privileges can change these files directly — no check here can prevent that.
- Private repository → the API answers 404 (`APP_UPDATE_E_HTTP`): updates work only once it is public.

## 8. Publishing an app release

1. `VERSION` → the new version ([VERSIONING.md](VERSIONING.md)); `contentVersion` in `param.json` follows from it.
2. `python3 scripts/native_app.py release` → `dist/release/PPSA99587-<version>.zip` (folder `PPSA99587/` at the top, with
   `pw.bin` from `dist/release/runtime-<runtime version>/` — run `runtime_build.py publish` first) and `.sha256`; with
   `--prerelease` → `PPSA99587-<version>-test.zip`. It stops when `contentVersion` in `packaging/sce_sys/param.json` does not
   match `VERSION` or the built icon differs from `packaging/sce_sys/icon0.png`.
3. GitHub release: tag `vX.Y.Z`, asset `PPSA99587-X.Y.Z.zip` (prerelease: `PPSA99587-X.Y.Z-test.zip`; GitHub computes the `digest` itself), notes in English (the
   app shows the first 2 KiB of plain text). The runtime pinned in this build must already be published
   ([RUNTIME_FETCH.md](RUNTIME_FETCH.md) §10).
4. **Test version:** the same with the next version (e.g. `1.4.1`) with `--prerelease`, marked as a **prerelease** — only
   consoles with the test channel on see it. A stable release is always a new MINOR version (`X.(Y+1).0`) with the name
   without `-test` (the stable channel does not take a `-test` asset, [VERSIONING.md](VERSIONING.md) §4).
