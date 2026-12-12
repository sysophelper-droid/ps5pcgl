# Runtime `0.2.0-ps5steam.9` — parking written, port-bound and mapped files (Batman: Arkham Origins)

[Polska wersja](../RUNTIME_09.md)

Status: 2026-11-01, **built and checked on the host, not deployed**. The console runs `0.2.0-ps5steam.8` (app
`57a50949cc22`). The app ↔ runtime contract is **unchanged**. Rollback to `.8` in §4. Previous: [RUNTIME_08.md](RUNTIME_08.md).

## 1. Diagnosis

On `.8` Arkham Origins fails the same way ("?INT?Version.ID…", loading a save closes the game). Log
(`logs/origins8/session-4/5.log`): `files nofile_soft=13952 … park_files=- cached_files=-`, at the error `files emfile=1
open=281 dirs=6 fds=765 fifos=51 sockets=419 other=14`, in the `alive` lines `files` grows 243 → 279. Wine patch 0993
(Leonardo Lobato) is on, but does not cover the files the game holds.

**The category — reproduced on the host.** The template's host Wine (the same `server/fd.c` of this series, checked byte for
byte) with a server built from 0871 + 0993 (`-DPS5_PARK_DIRECTORIES -DPS5_PARK_FILES`) and a 512-descriptor limit;
`scripts/filetest/wine_file_modes.c` keeps 800 files open one way and reads each three times:

| Mode | Server without parking | 0993 (`.8`) | 0993 + 0994 (`.9`) |
| --- | --- | --- | --- |
| `sync` (GENERIC_READ) | ~205–251 / 800 | **800** | **800** |
| `ovl` (FILE_FLAG_OVERLAPPED), `ovlnb` (+ NO_BUFFERING) | ~248 | **800** | **800** |
| `delete` (GENERIC_READ \| DELETE) | ~248 | **800** | **800** |
| `iocp` (overlapped + an I/O completion port) | ~248 | ~248 ✗ | **800** |
| `rw` (GENERIC_READ \| GENERIC_WRITE), `rwwrite`, `ovlwrite` (writes, checked through new handles) | ~248 | ~248 ✗ | **800** |
| `wattr` (GENERIC_READ \| FILE_WRITE_ATTRIBUTES) | ~251 | ~248 ✗ | **800** |
| `map` (a data section stays mapped, the file handle closed) | ~247 | ~244 ✗ | **800** |

0993 does not park: files with **any write access** (`rw_mode != O_RDONLY`, `FILE_WRITE_ATTRIBUTES` included), files **bound
to an I/O completion port** (`fd->completion`) and **a section's copy of the descriptor** (`dup_fd_object` — a section keeps
the file open for as long as it exists). Wine does overlapped reads of files on the client side (`pread`), so they do not
block it. Which of the three UE3 holds in Arkham Origins the census of §2 will show on the console; `.9` covers all three.

0993's author (`leolobato/prospero-win`) has no later parking change after `3926b27` (up to `46a3203`, 2026-11-01), nor does
upstream prospero-win, and there is no report of UE3 with this error — our own fix.

## 2. Changes `.8` → `.9`

| Fork patch | Author | What | SHA-256 |
| --- | --- | --- | --- |
| `0030-ps5steam-park-written-port-bound-and-mapped-files-Wi.patch` | sysophelper | Wine patch **0994** (after 0993 in the series) | `fbad7330f82a6078aad0021c09af02c046bd540779a3c2d9a9af32541d17dc4b` |

Wine patch 0994 (`server/fd.c`, only under `PS5_PARK_FILES`, i.e. on the PS5):
- **written files**: every regular file is tracked, opened again with its mode (`O_RDWR`/`O_WRONLY`; never
  `O_CREAT`/`O_EXCL`/`O_TRUNC`). A write is the client's call on its copy of the descriptor, which shares the open file — it
  lands in the file whatever the server's descriptor; locks, queued asyncs and a delete keep a file live as in 0993;
- an **I/O completion port** (`fd->completion`) no longer blocks parking — the server posts completions through the object,
  not the descriptor;
- **data sections**: a tracked file's descriptor copy for a section (`FILE_MAPPING_ACCESS`, no `FILE_MAPPING_IMAGE`) is parked
  like the file and opened again with the file's mode when a view is mapped or the size is read (`get_unix_fd`); images stay
  with 0870;
- a **census** (point 1 of the task) on the server's stderr, in the session log as `WINESERVER wine-ps5: files <emfile|open>
  open=… pinned=… live=… parked=… blocked=… image=… section=… deleting=… uncached=… other=… dirs=<open>/<parked> ext
  <ext>=<n> …` (numbers and extensions only, up to 6 + `others`): on `EMFILE` (the first 5 times) and every 64 tracked opens
  (≤ 40 lines). `pinned` = the client's cache (the first 48), `live` = parkable (`blocked` among them — a lock/async/delete),
  `image`/`section` = untracked section copies, `deleting`, `uncached`, `other` = the rest not parked. The title's session
  summary as in `.8`: `PW_WINE64 files peak=… fds_peak=… emfile=…`.

Wine series: **104** patches (`.8`'s 103 + 0994), SHA-256 `f8a89b3ac91a8881bceb9eab76906579ff28848b12f2c1896a69a186987cb0cd`.
Tuning without a rebuild as in `.8`: `[debug] env = WINE_PS5_PARK_FILES=N`, `WINE_PS5_CACHED_FILES=N`.

## 3. Artifacts and checksums (2026-11-01)

| Artifact | SHA-256 | Notes |
| --- | --- | --- |
| `eboot.bin` | `7c2350ae2b256f221f7e6d97fd7846331dec3d7fbf1b04b27cb79c91bb37e07e` | 170 121 B, build id `ba3403eb84eba885b72e4a16a1e93e01b69724b6`; the title's code unchanged (another patch-series hash) |
| `x86_64-unix/wineserver.prx` | `469c87b93b06cd2047df673c643d0f7e0819387fedb2c738a52b5beb70cdc980` | 784 955 B (`.8`: `e2773c9c…fdd7`); clean PRX report |
| other Wine modules (36) | as in `.8` | byte for byte |
| package `ps5steam-runtime-0.2.0-ps5steam.9.zip` | `a3c7e6709a28cb1cfd5957c32027c93602ed26d74038160aa0f028c7701ea96b` | 243 328 801 B (628 843 317 B unpacked); manifest `11d15a643908744bcdcf63fb9dfcd61d2f9977c754060d93b98788526f320c86` |
| template `ps5steam-template-0.2.0-ps5steam.9.zip` | `8fece8b19f1839a48f2b747f9e0f57bb92b39f7ada9cc02e6ebd8249fcead2b8` | 1 918 files (content as `.8`) |
| lock `UPSTREAM-0.2.0-ps5steam.9.json` (in the package folder) | `a60d52f255cd558152e62c35a9ddd45c3de94947fbb2f39965ba7f604e0286f6` | |

Reproducibility: two title builds, two `wine-ps5` (37 modules), two `template-overlay`, two `package` — identical checksums.
The `.8` artifacts (package `57c4bd96…f8b5`) and older untouched; the `.8` build inputs: `.toolchain/runtime/archive/0.2.0-ps5steam.8-build/`.

## 4. Deployment and rollback

1. With the user's consent, app closed, `/usr/bin/python3`: `make deploy-runtime DEPLOY_ARGS=--dry-run`, then
   `PS5_HOST=$PS5_HOST make deploy-runtime` (from the main tree). Sent: `eboot.bin`, `wineserver.prx`, the manifest, patch
   sources; the `.9` template — a new folder. The app does not change.
2. **Rollback to `.8`**: `/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock
   .toolchain/runtime/package/0.2.0-ps5steam.8/UPSTREAM-0.2.0-ps5steam.8.json` (first `--dry-run`). A `PROGRESS.md` entry.

## 5. Host checks

- **`scripts/filetest`** (the table in §1): `build.sh` (MinGW, the `ps5steam-ds5probe:1` image), `build-server.sh` (a host
  server with the series' patches and the PS5 flags), `run.sh` (the host Wine, 512 descriptors, 800 files, every mode, the
  server's census). 0993: `iocp`, `rw`, `rwwrite`, `ovlwrite`, `wattr`, `map` fail at ~250; 0994: all 10 modes 800/800,
  the writes read back through new handles, the census shows the parked files. In `tests.test_runtime09` with `FILETEST_WINE=1`.
- The 0993/0871 authors' tests with the same server (0993 and 0993 + 0994): `wine_file_handles` (1500 files, a rename, a
  delete, 300 readers) and `wine_directory_handles` (3001 directories) — pass.
- Title (Docker) — the fork's tests OK; Wine PS5 — `wine ps5 patch series passed: 104 patch(es)`, dmem/DualSense/sink/display/pad tests OK.
- Project tests: `tests.test_runtime09`, `tests.test_runtime08`, `tests.test_runtime_build`, `tests.test_runtime_deploy`,
  `tests.test_runtime_prospero` — results in the report. `runtime_deploy.py --dry-run`: `.9` (2 364 + 1 919) and, with the `.8` lock, `.8`.

## 6. PS5 trials (one question = one check)

Batman: Arkham Origins
- B1. Does a new game reach the menu/gameplay without "Fatal error! ?INT?Version.ID…"?
- B2. Does loading a save work (the game does not close)?
- B3. Is the session log free of `Too many open files`, with `WINESERVER wine-ps5: files open …` lines (copy the last one:
  `pinned`, `live`, `parked`, `section`, `image`, `other`, `ext`)?
- B4. The highest `files=` in the `alive` lines and `files peak=…` after leaving?
- B5. In the game (a few minutes): no stutter while loading?

Regression
- R1. A.D. 2044 (intro video, game) and GRIP (a whole race) as on `.8`?
- R2. Do game saves (e.g. GRIP, A.D. 2044) save and load after a restart (written files are parked now)?
- R3. The USB keyboard/mouse and the screenshot block as on `.8`?

## 7. Confidence and risks

- **Arkham Origins: medium.** Of the three categories 0993 does not park, each gives on the host exactly the console's
  picture (failing at ~250 files), and 0994 removes all three. I do not know yet which one the game uses (the census will
  show it) nor whether another problem waits behind it. If the census shows many `image`/`other`/`deleting` — another
  category to study.
- **Written files**: a new semantic risk — a parked file is opened again by name; if the file is replaced under that name
  meanwhile (a "safe" save: a new file + rename) — `STATUS_FILE_DELETED` at that handle's next use (the inode check, as in
  0993). Writes in progress: the client writes through its own copy of the descriptor — no write is lost. The file
  position is restored as in 0993 (a 100 ms window for freshly lent ones). Trial R2.
- **Data sections**: a section's descriptor is opened again when a view is mapped; views already mapped do not depend on
  it. Images (DLLs) unchanged (0870).
- **Performance**: more files may be parked → more reopening `open()` calls during heavy loading (B5).
- The census is sparse (every 64 tracked opens, ≤ 40 lines) and absent when a game opens few files.
