# Runtime `0.2.0-ps5steam.8` — a title's file limit (Batman: Arkham Origins)

[Polska wersja](../RUNTIME_08.md)

Status: 2026-11-01, **built and checked on the host, not deployed**. The console runs `0.2.0-ps5steam.7` (A.D. 2044 and the
screenshot block work) and app `e1643e1b2f7f`. The app ↔ runtime contract is **unchanged** (the app reads only `shown=` of
the `alive` line; the new fields are at its end). Rollback to `.7` in §4. Previous: [RUNTIME_07.md](RUNTIME_07.md).

## 1. Diagnosis

Batman: Arkham Origins (Steam 209000, UE3, 32-bit), after ~2 min of loading: `err:winediag:NtCreateFile Too many open
files, ulimit -n probably needs to be increased` (t=7456, `logs/origins/run1-session-3.log`), right after it
`handle_syscall_fault 0xc0000005` and UE3's "Fatal error! ?INT?Version.ID.Unreal?…" (its localization was not read). The
Wine server runs inside the title's process, so every file a game holds a handle to is open in the title's process for the
handle's whole life; UE3 keeps hundreds of packages open.

**The limits on PS5 FW 13.60** (others' measurements from a title on the console — not measured by us):
- a title can hold about **256 files from `open()`**: `open()` of the same file returns `EMFILE` after **249** opens, on any
  file system and through the raw system call (Leonardo Lobato, Wine patch 0993's description); upstream prospero-win #354
  gives ~**268** (246 held + 22 already open; `dup()` does not count, a file counts while any copy is open);
- **`RLIMIT_NOFILE` = 13952** (hard), read back after a raise as 12555; raising it (as root too) **changes nothing** —
  `dup()`, pipes and sockets reach 12554 descriptors. A server descriptor's copy passed to the client shares the open file,
  so it costs nothing.

Conclusion: point (a) — raising the soft limit — is not enough (the limit is not `RLIMIT_NOFILE`; Wine raises it in
`__wine_main` anyway), which leaves (b) — fewer files kept open by the server.

## 2. What others do (research)

| Project | What | Source |
| --- | --- | --- |
| prospero-win upstream | **0871**: the server parks (closes) directory descriptors past 64 open at once and reopens them by name (same device and inode) the first time they are needed — .NET/SMAPI; **#354**: every `/dev/null` open shares one descriptor (in v0.2.0); **#356/0870**: image-view descriptors released (on for us: `image-view fd release: on`); reports #687 (RLCraft, 180 mods) and #741 (Project Zomboid) — the same error | [#697](https://github.com/mpereiraesaa/prospero-win/pull/697) (larryliu985, `60ca2f7402da`), [#354](https://github.com/mpereiraesaa/prospero-win/pull/354), [#356](https://github.com/mpereiraesaa/prospero-win/pull/356), [#687](https://github.com/mpereiraesaa/prospero-win/issues/687), [#741](https://github.com/mpereiraesaa/prospero-win/issues/741) |
| leolobato/prospero-win (Playden) | **0993**: the server parks read-only files past a budget (the client caches the first 48, about 48 more live in the server, LRU; reopened by name `O_RDONLY`, same inode, position restored; on `EMFILE` it parks all it can and retries) + the title raises `RLIMIT_NOFILE` and logs `PW_WINE64 files nofile_soft=…` | commit [`3926b275`](https://github.com/leolobato/prospero-win/commit/3926b275004661f6c8c0dadcb35278eef37d1fc3) (Leonardo Lobato, 2026-10-30) |
| PC5 (bornaradusin) | the same 0993 as its 0073 (byte for byte, attributed), earlier 0071 (raising `RLIMIT_NOFILE` + a log — "does not raise how many files"), 0018 (an alert wait without a descriptor) | [PC5 patches/prospero-win](https://github.com/bornaradusin/PC5/tree/main/patches/prospero-win) |
| MihawkOS | no public code on this | — |

## 3. Changes in `.8`

| Fork patch | Author (kept) | What | SHA-256 |
| --- | --- | --- | --- |
| `0027-upstream-60ca2f7-server-park-directory-descriptors-pas.patch` | larryliu985 | upstream `60ca2f7402daa8e38e03831d43f2ab02f4fd793e` (#697), `cherry-pick -x`: Wine patch **0871** (directories) — 0993 builds on it; its test lines in `Makefile`/`PUBLICATION_ALLOWLIST.txt` moved to context the title tree (no `upstream-patches`) shares | `07a4c43b1758b972641d9f3d6ef49a812a55d45176f700cc32499ef6fab8fb94` |
| `0028-leolobato-3926b27-park-read-only-file-descriptors-past.patch` | Leonardo Lobato | `leolobato/prospero-win` `3926b275004661f6c8c0dadcb35278eef37d1fc3`, `cherry-pick -x`: Wine patch **0993** (read-only files, budget, `WINE_PS5_PARK_FILES`, `WINE_PS5_CACHED_FILES`) + `native/pw_file_limits.c` (the title raises `RLIMIT_NOFILE` to the hard limit before Wine starts) + tests; conflicts only in file lists/docs | `3e4ffe7024401dfbe2f076901ac37e53e2051392f40fea025c4127e3bee35f16` |
| `0029-ps5steam-the-title-s-descriptors-in-the-alive-line-a.patch` | sysophelper | diagnostics: `files=<n> fds=<n>` at the end of the `alive` line, a census on "Too many open files", the peaks at the game's end (`pw_file_census`) | `1a509979923d95178b9ff3c7f5e4a676dd60e23a5e6b288be1006705afcbd8f2` |

The Wine patches inside 0027/0028 are byte for byte their authors' (0871 `d9d21ccf…4209`, 0993 `41d1319b…d0c9`).
Wine series: **103** patches (`.7`'s 101 + 0871 + 0993), SHA-256 `bdcd4f6115ff7305e6609df93daa5a0d8205ee48bb68b7fc33c6bdea19c8c447`.

**`x86_64-unix/wineserver.prx` is shipped for the first time** (0871 and 0993 are in the server). Up to `.7` the package had
the release's server; ours also carries what this tree's server build has beyond the release's (as `ntdll.prx` has since
`.2`). PRX report: no unresolved symbols, raw system calls or title-only symbols; `needed` as before (`libSceLibcInternal`,
`libkernel`).

Session log lines (numbers only):
- `PW_WINE64 files nofile_soft=… nofile_hard=… after_soft=… after_hard=… get_errno=… set_errno=… park_files=… cached_files=…`
  — at the game's start (0028; this is the task's "fd limit" line, in upstream's names);
- `PW_WINE64 alive … files=<files from open()> fds=<all>` — every second (`files` is an upper bound: the client's copy of
  a server descriptor counts again here, not in the console's limit);
- `PW_WINE64 files emfile=<n> open=… dirs=… fds=… fifos=… sockets=… other=… highest=…` — on "Too many open files" (≤ 5);
- `PW_WINE64 files peak=<files> fds_peak=<all> emfile=<lines>` — at the game's end.

## 4. Artifacts, checksums, deployment and rollback

| Artifact | SHA-256 | Notes |
| --- | --- | --- |
| `eboot.bin` | `bcd2ef76ba9fb850200c96ff2424f5a7a5df54e186a125943f6df07cd270c9a0` | 170 121 B, build id `80d2dfb2213ec0708adfbf301fdb3c446f5ec038`; new imports: `getrlimit`, `setrlimit` (0028), `strstr` (0029) |
| `x86_64-unix/wineserver.prx` (**new in the package**) | `e2773c9cf403a41c7a727168785738659aa53277ac76064a1e51d88c6089fdd7` | 782 379 B (release 777 819 B) |
| other Wine modules (36) | as in `.7` | byte for byte |
| package `ps5steam-runtime-0.2.0-ps5steam.8.zip` | `57c4bd96b10539d350808d619063d22a37e1b2aaebed0ff7dae3b62daa52f8b5` | 243 320 354 B (628 821 420 B unpacked); manifest `1fa5e48522edf79736d3e8417b9b9e7dbbd52690910156c8ebe72f18850ffab5` |
| template `ps5steam-template-0.2.0-ps5steam.8.zip` | `bc22acb1bbac089be32ba2bf042257b916d8a2c6b7670fec82f77da6aa7f3a40` | 1 918 files (content as `.7`) |
| lock `UPSTREAM-0.2.0-ps5steam.8.json` (in the package folder) | `2cae4dd40dd87d5a343b3c65da0d8fe8a955f04327b3353768b381bac2068e15` | |

Reproducibility: two title builds, two `wine-ps5` (the same 37 modules), two `template-overlay`, two `package` — identical
checksums. The `.7` artifacts (package `92cea7e5…0e54e`) and older untouched; the `.7` build inputs:
`.toolchain/runtime/archive/0.2.0-ps5steam.7-build/`.

1. With the user's consent, app closed, `/usr/bin/python3`: `make deploy-runtime DEPLOY_ARGS=--dry-run`, then
   `PS5_HOST=$PS5_HOST make deploy-runtime` (from the main tree). Sent: `eboot.bin`, `wineserver.prx`, the manifest, patch
   sources; the `.8` template — a new folder. The app does not change.
2. **Rollback to `.7`**: `/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock
   .toolchain/runtime/package/0.2.0-ps5steam.7/UPSTREAM-0.2.0-ps5steam.7.json` (first `--dry-run`) — `.7`'s `eboot.bin`, the
   release's `wineserver.prx`, the `.7` template. A `PROGRESS.md` entry.
3. Tuning without a rebuild (game profile): `[debug] env = WINE_PS5_PARK_FILES=0` turns file parking off (`=N` — N files
   live), `WINE_PS5_CACHED_FILES=N`, `WINE_PS5_PARK_DIRECTORIES=0`/`N` — the authors' names.

## 5. Host checks

- Title: the fork's tests in `build-title.sh` pass; on the Mac `test_pw_file_limits` (the limit raise — the author's test +
  our census: files, a directory, a pipe, sockets, `/dev/null`, a hole in the numbering, the gap), `test_pw_hid_ps5` — OK.
- Wine PS5: `wine ps5 patch series passed: 103 patch(es)`, dmem/DualSense/sink/display/pad tests OK; `host-effect`:
  `server/fd.c` differs without `__PROSPERO__` only in `PS5_PARK_*` blocks (nothing compiles on a host without the define).
- Not run: the authors' `tests/test_wine_directory_handles.py` and `tests/test_wine_file_handles.py` (they need a host
  Wine with a server built with `-DPS5_PARK_*`; the authors: the patched server holds ≤ 120 of 1500 files under a 512 limit).
- Project tests: `tests.test_runtime08` (lock, authors and provenance, the Wine patches byte for byte by SHA-256, only
  `wineserver.prx` changed vs `.7`, the title's lines, docs, artifacts), `tests.test_runtime07`, `tests.test_runtime06`,
  `tests.test_runtime_build`, `tests.test_runtime_deploy`, `tests.test_runtime_prospero` — results in the report.
- `runtime_deploy.py --dry-run`: the `.8` sources (2 363 + 1 919) and, with `--lock …/UPSTREAM-0.2.0-ps5steam.7.json`, `.7`.

## 6. PS5 trials (one question = one check)

Batman: Arkham Origins
- B1. Does the game reach the main menu after loading, without the "Fatal error! ?INT?Version.ID.Unreal?" window?
- B2. Does the session log have `PW_WINE64 files nofile_soft=… after_soft=…` (which values?) and **no** `Too many open files`?
- B3. What is the highest `files=` in the `alive` lines and `files peak=…` after leaving (the margin to ~250)?
- B4. In the game (first mission, a few minutes): no stutter while loading (files being reopened)?

Regression
- R1. A.D. 2044: do the intro video and the game work as on `.7`?
- R2. GRIP: a whole race without a crash, as on `.7`?
- R3. Does the `alive` line have `files=` and `fds=`, and does the app still recognise the session's outcome (return without an error)?
- R4. Do the USB keyboard/mouse and the screenshot block work as on `.7`?

## 7. Confidence and risks

- **Arkham Origins: medium–high** that the file error is gone: it is exactly 0993's case (UE3 `.upk`, the same limit
  measured on FW 13.60 by the author), with the `EMFILE` retry as a safety net. Unknown whether another problem waits
  behind it (the game has never got further).
- **Performance**: a parked file costs a fresh `open()` + `fstat` + `lseek` at its next use; with many packages read
  actively (> ~48 + 48) loading may stutter (B4) — tune `WINE_PS5_PARK_FILES`/`CACHED_FILES`.
- **Semantics**: a file deleted/replaced under its name while parked → `STATUS_FILE_DELETED` at its next use; a rename of a
  directory above is not followed (limits the authors describe; they apply only to read-only files past the budget).
- **A new `wineserver.prx`** (instead of the release's): our server for the first time — general regressions (R1–R4) to
  check; rolling back to `.7` restores the release's server.
- `files=` is an upper bound (client copies counted twice); `fds` includes pipes/sockets the limit does not concern.
