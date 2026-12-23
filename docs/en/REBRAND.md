# Item 67 — rebrand to PS5 PC Game Launcher with data migration

[Polska wersja](../REBRAND.md)

Status: **implemented and tested on the host 2026-10-26 (night)**; acceptance on PS5 in the morning (first start of the new
version = migration). Design: `docs/research/DESIGN_H.md` §4 and decisions §0a. Code: `src/app_paths.c`
(`app_paths_rebrand`, `app_paths_rebrand_mount`, `app_paths_games_dir`, `app_paths_init`), `src/storage_targets.c`
(USB on detection), `src/download_manager.c` (`download_prepare_root` registers the USB hook), `src/main.c`
(conflict notification). Tests: `tests/test_rebrand.py`, `tests/test_app_paths.py`, `tests/test_storage_targets.py`,
`tests/test_runtime_deploy.py`, `tests/test_payload_retention.py`, `tests/test_runtime_launch.py`.

## Names

| What | Before | After |
| --- | --- | --- |
| Display name (tile `param.json`, UI header, notifications, device name in Steam Guard, CM login `machine_name`, Steam Cloud machine name, `creator` of psfwd tiles, default gbe player name) | PS5Steam | **PS5 PC Game Launcher** |
| Technical identifier (data directories, the diagnostics `app` field) | `ps5steam` | **`ps5pcgamelauncher`** |
| C macros / test environment variables | `PS5STEAM_*` | **`PS5PCGL_*`** (e.g. `PS5PCGL_BACKEND_NATIVE`, `PS5PCGL_UPDATE_GOLDEN`) |
| pldmgr payload prefixes, ELF names in `dist/` | `ps5steam{diag,install,update,…}`, `ps5steam-*.elf` | `ps5pcgl{…}`, `ps5pcgl-*.elf`; old `ps5steam…` entries still count towards the two-version limit and are cleaned up |
| Game launch journal | `ps5steam-launch/1` | writes `ps5pcgl-launch/1`, reads both |
| Runtime (from `.37`, decision of 2026-12-14, [RUNTIME_37.md](RUNTIME_37.md) §11): version, release tag and assets, manifest, root of the build's template zip | `0.2.0-ps5steam.N`, `runtime-0.2.0-ps5steam.N`, `ps5steam-runtime.json`, `ps5steam-template-<v>.zip` rooted at `ps5steam/` | `0.2.0-ps5pcgl.N` (first `0.2.0-ps5pcgl.37`), `runtime-0.2.0-ps5pcgl.N`, `ps5pcgl-runtime.json`, `ps5pcgl-template-<v>.zip` rooted at `ps5pcgl/`; the console folders (`pw-<v>`, `runtime/template/<v>`, `.kept-pw-<v>`, `.old-template-<v>`) follow the version; the app and the scripts read both families |
| User-Agent (Steam CDN, transport, SteamGridDB) | `PS5Steam/1` | `PS5PCGameLauncher/1` |
| Title ID / contentId | `PPSA99587`, `UP9000-PPSA99587_00-PS5STEAM00000001` | Title ID **unchanged** (a new Title ID = a new application, a new `/data` grant); contentId since 1.2.13 `XX0000-PPSA99587_00-PS5PCGL000000001` (no Sony prefix, [RELEASE.md](RELEASE.md)) |

## What deliberately stays (night decisions, for review in the morning)

1. **`.ps5steam/` in game directories and the `*.ps5steam.exe` copies** — §0a.7 (compatibility with installed games).
   The same for the other names inside game folders and prefixes: `.ps5steam-steamclient/`, `ps5steam-layer.txt`,
   `ps5steam-client.txt`, the suffixes `.ps5steam-tmp` / `.ps5steam-part` (Steam Cloud and `runtime_write_atomic`
   recognize them during cleanup; a change would leave unrecognized leftovers), the marker `drive_c/.ps5steam-template`.
2. **`/download0/ps5steam`** (the old private directory from before the `/data` grant) — the source of the old migration.
3. **Runtime package up to and including `.36`**: the published versions `0.2.0-ps5steam.N` (`.36`, the `.33` fallback in
   `PPSA99995`) with their `ps5steam-runtime.json`, zip root `ps5steam/runtime/...` and asset names — published artifacts are
   never changed. **From `0.2.0-ps5pcgl.37`** the public names say `ps5pcgl` (table above); `runtime_check` reads both
   manifests (`ps5pcgl-runtime.json`, `ps5steam-runtime.json`) and counts only the one under its version's family name (private:
   only the pinned one; with two the one whose files are there, the newer first), the app's pin carries the manifest name
   (`RUNTIME_PIN_MANIFEST`), `runtime_deploy.py` retires the other family's manifest in PPSA99995 after a standalone upload, and `runtime_fetch` prunes only older ps5pcgl releases,
   preserving `pw-0.2.0-ps5steam.36` and `.kept-pw-…` ([RUNTIME_FETCH.md](RUNTIME_FETCH.md) §13); `runtime_build.py`/`runtime_release.py` treat both families as one
   numbering (`.37` ps5pcgl after `.36` ps5steam, a new version is always ps5pcgl), `runtime_deploy.py` maps the roots `ps5steam/`,
   `ps5pcgamelauncher/` and `ps5pcgl/` (`console_name`). Also staying: the Docker image and volume names (`ps5steam-runtime-*`,
   `ps5steam-radv-*`), the build-tree folders, the prospero-win patches (the `ps5steam:` subject prefix of older ones), the LGPL
   source folder `ps5steam-source/` in the package (the components' `files_in_repo` paths in the lock), the format identifiers
   (`ps5steam-runtime/1` in manifests, `ps5steam-runtime-package/1`), component versions (`3.1.1-ps5steam.1` DXVK etc.).
4. **Input presets `ps5steam-xinput/-wasd/-mouse/-arrows`** — stored in the user's game profiles (`profiles/*.bin`)
   and in the files in `/data/prospero-win/input`; a change would require a profile migration. The comments in the generated files
   already say “PS5 PC Game Launcher”.
5. **The psfwd tile marker `ps5steam-tile.json` / format `ps5steam-tile/1`** — by it the application recognizes its own
   tiles in `/data/homebrew/PPSA99xxx`; a change would orphan tiles made earlier.
6. **The updater's namespace** `.ps5steam-old-<build>-<n>`, `.ps5steam-new-…`, `.ps5steam-update-lock`
   (in the application directory) — an interrupted update of an older version is still recognized.
7. **Epic adapter identity** `ps5steam-epic-library/1` (SHA-256 in `metadata-epic.bin`) — a change would invalidate the cache.
8. **Legacy M1 service** (`service/`, protocol `PS5STEAM/1 … READY`, `urn:ps5steam:contract:v1`, names in Keychain,
   certificate CNs in `scripts/service.py`) — preserved regression-test backend, we do not develop it.
9. The constants `APP_PATHS_OLD_NAME`, `APP_PATHS_OLD_DATA_ROOT` and recognition of old names stay in the code permanently
   (the console may be updated from any older version).

## Migration (`app_paths_init` with the `/data` grant, before worker threads)

Steps (`app_paths_rebrand(old, new)`):

1. `lstat` of both directories: only the old one → migration; only the new one → completion of steps 4–6 if it contains
   `rebrand.pending` (and a retry of the runtime alone if it failed earlier); **both → nothing is touched**
   (`rebrand.stage 90`), the new one is used, the startup notification reports the conflict; neither → fresh install in the new one.
   An old directory that is a link or a file is not ours: it is never moved or followed.
   New name taken by a file or a link (not our directory): nothing is touched (`rebrand.stage 92`, `ENOTDIR`),
   and the session uses the **old** directory (with the account and games), instead of falling back to the empty `/download0/ps5steam`
   (review 2026-10-26; the same for choosing the games directory on `/data` and USB).
2. `rebrand.pending` written in the old directory (`fsync` of the file and the directory) — it travels together with the directory.
3. `rename(/data/ps5steam, /data/ps5pcgamelauncher)` — one atomic operation, without copying (Steam/Epic session,
   cache, profiles, launch journal and **games from `/data/…/games`** move together). An error (`EXDEV`, `EBUSY`, `EACCES`…)
   → the old directory serves this session (`rebrand.stage 91`, `AppRebrandReport.state = FALLBACK`), retry
   at the next start.
4. `/data/ps5steam-runtime` → `/data/ps5pcgamelauncher-runtime` the same way (stage 10 moved, 11 both exist,
   12 error). The application reads the runtime from the new directory, and when only the old one exists — from the old one.
5. References in prospero-win files (atomic write `<file>.rebrand-tmp` + `rename`, file mode preserved, `0666`
   of prefixes stays):
   - managed profiles `/data/prospero-win/profiles/<provider>-<n>.profile` (`executable =`, `working_directory =`;
     they are generated before each start anyway), foreign profiles and `profiles.lst` (names only) — unchanged;
   - `user.reg`, `system.reg`, `userdef.reg` in `/data/prospero-win/prefixes/<provider>-<n>/` — among others
     `HKCU\Software\Valve\Steam\ActiveProcess` (`SteamClientDll*` of steamclient mode, rewritten before
     the start anyway) and installation paths saved by the games themselves.
   Matching: `<sep><mount segments><sep>ps5steam` terminated by the end of a path component, where `<sep>` is `\`,
   `\\` (`.reg` format) or `/`; any letter case (Wine); before the first separator there must not be a path
   character (`/x/data/ps5steam` is not our directory). `ps5steamx`, `ps5steam.bak`, `C:\games\ps5steam` stay.
   `…\ps5steam-runtime` is rewritten only when the runtime was moved. Files > 8 MiB, links and unreadable
   files are skipped (counted, `rebrand.stage 93`). Limitation: hex-encoded values
   (`hex(2):`/`hex(7):` UTF-16 in `.reg`) are not rewritten.
   `/data/prospero-win/logs/next.txt` contains only the number of the next session (no paths) — nothing to change.
6. `rebrand.done` (a fixed text) written, `rebrand.pending` removed, `fsync` (stage 3 migration, 4 resume;
   20/21 number of rewritten profiles/registries).

The “no running game” condition: on PS5 one foreground application runs — starting our application closes
the runtime title, so no game is running at the moment of migration. Launch journals (`launch/*.json`) move with the directory;
`profile_sha256` in the journal is informational only, so rewriting the profile does not break session recovery.
Downloading: the download manager thread starts only after `download_prepare_root`.

An interruption at any point (test `test_every_interruption_point_resumes_without_losing_data`, point by point)
leaves the data in **exactly one** of the directories; the next start finishes the work. Without the `/data` grant nothing is
touched (`/download0/ps5steam` as before).

### USB

`storage_targets_refresh`: a medium just detected and ready (also each one at application start; not on a transition
from `FULL`/`NOT_WRITABLE`) goes through
`app_paths_rebrand_mount(/mnt/usbN)` under the write probe lock: `/mnt/usbN/ps5steam` → `/mnt/usbN/ps5pcgamelauncher`
(rename within the exFAT volume) and rewriting of the `Z:\mnt\usbN\ps5steam` references in profiles/registries (stage 30).
The target's games directory (`StorageTarget.games`) is the new directory, and when only the old one exists (rename failed or
not done yet) — the old one; the games stay visible. Write probes use the names `.ps5pcgl-probe-<pid>(.tmp)` (since 1.4.2), old leftovers
`.ps5steam-probe(.tmp)` and `.ps5pcgl-probe(.tmp)` are removed, a foreign directory with the old name stays. On extended
storage (`/mnt/ext*`) the old `ps5steam` folder is not used (`docs/EXTENDED_STORAGE.md`).

## Post-deployment review (2026-10-26, night)

- **Epic ownership token** (`drive_c/.../Temp/<name>.ovt`, a one-time secret) has the new name `ps5pcgl-<n>.ovt`;
  `epic_scrub` now also removes the file with the old name `ps5steam-<n>.ovt` (a session interrupted on an older version
  would have left it on the disk forever). Test: `test_game_launch.test_epic_ownership_token_file_argument_and_cleanup`.
- Buffers of rewritten profiles/registries are zeroed before being freed (the profile of an interrupted Epic start may contain
  one-time words).
- New name taken by a file/link → the old directory in this session (above, step 1). Test:
  `test_rebrand.test_new_name_taken_by_a_file_keeps_the_old_folder_in_use`.
- Renaming on USB only on **detection** of the medium (first list refresh or a slot previously `ABSENT`).
  Previously also on a transition `FULL`/`NOT_WRITABLE` → `READY`, which could hit an ongoing download to the old
  directory of that medium (after a failed first attempt). Now such a medium uses the old directory until it is
  reconnected or until the next start. Test: `test_storage_targets.test_usb_folder_rebranded_once_when_detected`.

## Rollback (return to the version from before item 67)

The old application version does not know the new paths; we do not use symbolic links (the code deliberately rejects them).

1. Install the previous version (with the updater from `dist/known-good/…` or `scripts/native_app.py repair`).
2. **Before you launch it**, rename with a file manager/FTP: `/data/ps5pcgamelauncher` → `/data/ps5steam`,
   `/data/ps5pcgamelauncher-runtime` → `/data/ps5steam-runtime`, on each USB `ps5pcgamelauncher` → `ps5steam`.
   (`rebrand.done` may stay — the old version does not read it.)
3. The old version generates prospero-win profiles before each game start anyway; paths saved by games
   in the prefix registries point to the new directory — after the rollback they may need a manual fix (rare).

If the old version is launched without renaming, it will create a new, empty `/data/ps5steam` (QR login from scratch).
After updating again a **conflict** arises (both directories): the new one is used (with games and the session), the old one stays
untouched, the startup notification reports it — remove it manually after checking.

## Home tile — re-registration (night 2026-10-27, night plan item 11)

Status: **implemented and tested on the host**; trial on PS5 in the morning (procedure: `docs/DEPLOYMENT.md`
“Morning 2026-10-27: Home tile” („Rano 2026-10-27: kafelek na Home”)). Code: `console/reregister_screen.c`, `scripts/native_app.py` (`reregister`,
`write_reregister_data`, `render_icon`). Tests: `tests/test_reregister.py` (21).

### Why the tile has the old name and icon

Two independent causes:

1. **The package icon did not change.** `native_app.build` drew `icon0.png` with the text “PS5 / STEAM” also after
   the rebrand. Now `render_icon` draws a monitor with “PS5” and the text “PC GAME LAUNCHER” (`ICON_SCRIPT`). The new icon reaches
   the console only with the next update (`update`; `icon0.png` is a package file, the updater replaces it).
2. **Metadata in the system cache.** The `PPSA99587` tile is registered by ShadowMountPlus (SMP), which scans
   `/data/homebrew`. According to the SMP sources (`sm_install.c` `mount_and_install`, `sm_scan.c`
   `handle_existing_directory_candidate`), on registration it copies `sce_sys` to `/user/app/<ID>/sce_sys`, `icon0.png`
   to `/user/app/<ID>/icon0.png`, `param.json` and images to `/user/appmeta/<ID>/`, `param.json` to
   `/system_data/priv/appmeta/<ID>/` and calls `sceAppInstUtilAppInstallTitleDir` (the title row in `app.db`).
   When the title is already in `app.db`, and `/user/appmeta/<ID>` exists and `mount.lnk` points to the same folder, SMP only
   **remounts** it — it copies and registers nothing. An update of `param.json` in `/data/homebrew/PPSA99587`
   therefore reaches neither the copy in `/user/appmeta` nor the name in `app.db`. The Title ID is unchanged, so nothing forces
   a new registration.

### Mechanism (`native_app.py reregister --mode meta|full|restore`)

A separate pldmgr payload (not the application: a title cannot unregister itself). The mode is compiled in
(`-DREREGISTER_MODE`), the payload embeds `param.json` and `icon0.png` (since version 1.0.0 also `pic0.dds` = `pic1.dds`, the
Home background — [PACKAGING.md](PACKAGING.md)) **of the package installed on the console**
(`.toolchain/deployed/PPSA99587` — the last successful update) and the size and SHA-256 of its files (since 1.0.0: 10). The generator refuses
if `param.json` does not have the name “PS5 PC Game Launcher” in all `localizedParameters`. When `dist/` differs from the
package on the console, the script prints this and uses the version from the console (run `update` first).

Common rules: the lock `/data/ps5pcgl-reregister/.lock` (left after a crash → stage 950, `EEXIST`; remove manually),
copies in `/data/ps5pcgl-reregister/` (flat names `meta-<n>.bak`, `meta-<n>.none`, `package-<n>.bak` — nothing SMP
would consider a title; outside `/data/homebrew`), write through `<file>.ps5pcgl-tmp` + `fsync` + byte check + `rename`,
links are never followed or replaced, no recursive deletion. `/data/ps5pcgamelauncher` (sessions, cache,
games) is not opened — `full` mode only checks that it exists.

| Mode | What it does | Risk |
| --- | --- | --- |
| `meta` (default) | Checks that the package on the console = the embedded one (otherwise 951, nothing changed). Replaces the copies of `param.json`/`icon0.png` in 6 places (above) — since 1.0.0 also `pic0.dds`/`pic1.dds` in `/user/appmeta/<ID>` and `/user/app/<ID>/sce_sys` (10 in total) — with the package bytes; a folder that does not exist is skipped (903), a missing file in an existing folder is created (904, `.none` marker). First it checks everything (link/non-file → 952 without changes), then backups (the first original stays, a repeat does not overwrite it), then the replacement; an error midway → rollback of everything (954). File mode preserved. Without SMP and without `app.db`. Idempotent (repeat: `905 0`). | The smallest. The icon should change after a console restart; **the name probably not** (it sits in `app.db`). |
| `full` | Requires `/data/ps5pcgamelauncher` (957) and package = embedded (951). SMP `POST /api/v1/games` must know `PPSA99587` in `/data/homebrew/PPSA99587` (otherwise 955/956 — nothing changed). Copy of the 8 package files (911, verified with SHA-256), `POST /api/v1/games/uninstall {"title_id":"PPSA99587"}` (refusal → 958 with the SMP status; no response → 913 and further observation), package check and restoring from the copy the files that uninstall damaged (914), `POST /api/v1/scan`, polling every 2 s up to 120 s until SMP again reports the title as installed (916; after half the time, if the title is missing, a one-off `manual/add` + `scan`, 915). At the end `meta` mode (usually `905 0`, because SMP has already copied the new files). | The tile disappears for a few to a dozen or so seconds. On uninstall the system may remove the title's system data (download data `/download0` — after the migration only the old copy from before `/data`). It is unknown whether SMP's uninstall unmounts the folder before removing `/user/app/<ID>` — hence the copy and automatic package restore. |
| `restore` | Restores the `meta-<n>.bak` copies (only when the file differs) and removes the files created by `meta` (only if they still have our bytes); used copies are removed, copies from a folder that no longer exists stay. Package files different from the embedded ones are restored from `package-<n>.bak` if the copy has the correct sum (otherwise only a warning `install.error 960`). | Without SMP. |

The payload ends with a notification (“Tile metadata refreshed…” („Metadane kafelka odswiezone…”), “Tile registered again…” („Kafelek zarejestrowany ponownie…”), “Restored…” („Przywrocono…”);
on error “Tile: registration failed (stage N, error E). Application data untouched.” („Kafelek: rejestracja nieudana (etap N, blad E). Dane aplikacji nietkniete.”)). pldmgr file name:
`ps5pcglreregister<build>.elf` when `scripts/ps5.py` knows this prefix, otherwise the shared pool `ps5pcglrepair<build>.elf`
(the two-version limit applies). Logs are collected by `native_app.py` (180 s).

We do not do: direct editing of `app.db` (SQLite opened by ShellUI — risk of corrupting the database of the whole library).

### Diagnostics (`install.stage` / `install.failed`, `result` = code, `error` = value/errno)

| Code | Meaning |
| --- | --- |
| 900 | start (`error` = mode 1/2/3) |
| 901 | package matches the embedded one (`error` = number of files) |
| 903 / 904 / 905 | `meta`: skipped folders / missing files to create / done (`error` = changed files) |
| 910 | SMP state before (`error`: 1 pending, 2 registered) |
| 911 | package copy ready |
| 912 / 913 | uninstall accepted / no response (`error` = errno) |
| 914 | restored package files (`error` = number) |
| 915 | `manual/add` sent |
| 916 | title registered again (`error` = seconds) |
| 920 / 921 | `restore`: restored metadata / package files |
| 950–961 (`install.failed`) | 950 lock, 951 package mismatch, 952 a copy in the cache is not a regular file, 953 backup write, 954 replacement (rolled back), 955 SMP unavailable, 956 SMP does not know the title (`ENOENT`) / another folder (`EEXIST`), 957 no `/data/ps5pcgamelauncher`, 958 SMP refused uninstall (`error` = status), 959 no re-registration in time (`ETIMEDOUT`; `EALREADY` = SMP never showed a change), 960 the package cannot be restored, 961 restore error |

## `rebrand.stage` diagnostics (INFO; result = stage code, error = errno or count)

| Code | Meaning |
| --- | --- |
| 3 / 4 | `/data` migration done / completed after interruption |
| 10 / 11 / 12 | runtime moved / both runtime directories / runtime rename error (errno) |
| 20 / 21 | number of rewritten profiles / registry files |
| 30 | directory on USB moved |
| 90 | both data directories exist (conflict, nothing touched) |
| 91 | rename failed — the old directory in this session (errno) |
| 92 | error of a step after the rename (errno); `rebrand.pending` will repeat it at the next start |
| 93 | skipped files (too large, links, unreadable) |

The validator `scripts/diagnostics.py` accepts the `app` field `ps5pcgamelauncher` as well as `ps5steam` (old logs).
