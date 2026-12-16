# Deploying to the PS5

[Polska wersja](../DEPLOYMENT.md)

On the console we keep **at most the two most recent versions of PS5 PC Game Launcher payloads** (formerly PS5Steam;
pldmgr entries `ps5steam…` from before item 67 count toward the same limit, new ones have the prefix `ps5pcgl…`).
This is a standing user requirement. The installer, updater, diagnostics and probes
share one limit in `scripts/ps5.py`; they have no separate pools.

Before sending a new file the script removes the oldest finished payload
if there are already two versions on the console. It first checks the local ELF copy
and its SHA-256, then the identity of the remote entry. After the removal it checks the pldmgr
list again; only then does it send the new version. No third entry is created even
temporarily. Running the same file again does not create an additional copy.

Automatic removal covers only own entries recorded in the local
registry, with a confirmed complete log and an exit with code 0.
If the oldest run has no such confirmation, the file's checksum has changed
or the entry is ambiguous, the deployment stops before sending.
Confirmation that a payload finished does not mean acceptance of the application's functions.

Copies for restoring and the registry are on the Mac in
`.toolchain/pldmgr-uploads/`. The user's other payloads, the installed
application tile and account data are not subject to this removal. The updater
replaces the files of one application under its existing tile. After checking
the new package it removes older files from its strict namespace
`.ps5steam-old-<build>-<index>`, keeping one previous copy of the package.
It does not remove similarly named user files. A symlink or a removal error
does not roll back an already verified update (user decision of 2026-10-24):
the application stays at the new version, and the event `install.prune_failed` (WARN)
means an older copy may temporarily remain. Symlinks are never removed
or followed. This is not reported as a successful cleanup.

Verification without a console: `tests/test_payload_retention.py` checks consecutive
deployments, the shared limit, recovery copies, manual removal of entries by the
user and the refusal of uncertain removal and of adding a third version.
`tests/test_update.py` also checks removal of older package copies,
keeping one copy, user files, rollback after a swap error
and the warning (without rollback) after a cleanup error.

## Morning 2026-10-26: deployment with the rebrand (item 67, `docs/REBRAND.md`)

The first start of the new version **moves data**: `/data/ps5steam` → `/data/ps5pcgamelauncher` (Steam/Epic sessions,
cache, profiles, games on `/data`), `/data/ps5steam-runtime` → `/data/ps5pcgamelauncher-runtime`, and references in profiles
and prospero-win prefix registries are rewritten. It is a single `rename` on the same file system — without copying
~100 GB of games. USB: `/mnt/usbN/ps5steam` → `/mnt/usbN/ps5pcgamelauncher` when the drive is detected. Title ID `PPSA99587`
is unchanged (the same tile, the same `/data` grant). Order (each step with consent, interactively):

0. **Session backup (recommended):** with a file manager copy the files from `/data/ps5steam` **without** `games/` (e.g. to USB).
   Games are not copied — the rename does not rewrite them.
1. **gbe files for steamclient mode** (upload scheduled for the morning, step 1 of the night plan) — **before** updating the application,
   into the old folder, which the application will then move as a whole:
   `dist/console-upload-gbe-steamclient/UPLOAD.txt` (target `/data/ps5steam-runtime/runtime/gbe/release-2026_09_27/`).
   `make deploy-runtime` picks the folder itself: the new one if it already exists, otherwise the old one when only that exists
   (`runtime_deploy.runtime_folder`, the same rule as the application); after the migration it sends to the new one.
2. **Application update:** `/usr/bin/python3 scripts/native_app.py update --host $PS5_HOST` (CPU build `e7dff6e5d8b7`
   with item 67 or newer from the final gate — night log;
   updater `1799fc728a95` from the gate recognizes package `2b92a15a6c33` — the last deployed one, `.toolchain/deployed/PPSA99587`,
   rollback copy in `dist/known-good/2b92a15a6c33/`; the new `param.json`
   has the name “PS5 PC Game Launcher” — the name on Home may refresh only after a rescan/restart).
3. **First start from the tile = migration** (before any worker thread; no game may be running then — on the PS5
   starting the application closes the runtime anyway). Expected in the logs (`make capture` / the update log capture):
   `rebrand.stage 3` (migration), `10` (runtime moved), `20`/`21` (number of profiles/registries), `runtime.stage 101`,
   field `app` = `ps5pcgamelauncher`, the notification “PS5 PC Game Launcher v<version>” (up to 1.2.19: “… ELF dziala! Build …”).
   `rebrand.stage 91` = rename failed: the application runs on the old folder and will retry at the next start;
   `90` = both folders exist (nothing touched, the new one is used; the startup notification says so).
4. **Check:** Steam library without QR, Epic account without logging in, installed games visible and “Installed”,
   start of one game (profile generated on the new path `Z:\data\ps5pcgamelauncher\games\…`), USB with games (if
   connected: `rebrand.stage 30`), `/data/ps5steam` and `/data/ps5steam-runtime` no longer exist.
5. **Rollback** (if something went wrong): `docs/REBRAND.md` → “Wycofanie” (Rollback) (previous version + renaming the folders
   with a file manager **before** launching it).

## Morning 2026-10-27: tile on Home (re-registration, `docs/REBRAND.md`)

Each step with consent, interactively; system Python (`/usr/bin/python3`). Preconditions: SMP works (other tiles visible),
the application is **closed** (PS → close), migration 67 done (`/data/ps5pcgamelauncher` exists).

1. **New icon in the package:** a regular update from the night gate (`native_app.py update --host $PS5_HOST`) — the package has
   a new `icon0.png` (“PS5” in a monitor, “PC GAME LAUNCHER”). Expected: `install.update_ready 8`. The tile on Home is
   **still the old one** (expected). Only after a successful update does `.toolchain/deployed` contain the new package, from which
   the registration payload is built.
2. **Gentle attempt:** `/usr/bin/python3 scripts/native_app.py reregister --mode meta --host $PS5_HOST`. Expected:
   `install.stage 901 8`, `905 N` (N ≤ 6), the notification “Tile metadata refreshed…”. Full console restart (not
   rest mode), check the tile.
3. **If the name is still old:** application closed, `reregister --mode full --host $PS5_HOST` (up to 3 min). Expected:
   `910 2`, `911 8`, `912 0`, possibly `914` (package files restored — report it), `916`, `905`. The tile briefly
   disappears and comes back. If Home still shows the old name — restart the console.
4. **Check afterwards:** start from the tile, Steam library without QR, Epic account without logging in, games “Installed”, launch
   of a psfwd game tile (target `PPSA99587`), `/data/ps5pcgamelauncher` untouched.
5. **Rollback:** `reregister --mode restore` (old metadata from the backup; after `full` only meaningful for package files).
   Tile missing after `full`: wait ~15 s (SMP scan), launch the ShadowMountPlus payload again, as a last resort restart
   the console. Package corrupted despite restoration: `restore` (from `package-<n>.bak`), and when the folder is missing —
   `native_app.py install`. Backups: `/data/ps5pcgl-reregister/` (to be removed manually after a successful attempt).

Host tests: `tests/test_reregister.py` (the real payload with folders in a temporary directory and a fake SMP API).

## Application package PPSA99587 (8 files)

The installer, updater and repair transfer a fixed set (`native_app.PACKAGE_FILES`, in publication order):
`eboot.bin`, `sce_module/libc.prx`, `sce_sys/icon0.png`, `lapy.elf`, `psfwd/eboot.bin`,
`psfwd/sce_module/libc.prx`, `psfwd/launcher.elf`, `sce_sys/param.json` (metadata always last).

- `lapy.elf` — the Lapy helper built for PPSA99587 (`scripts/runtime_build.py lapy` →
  `.toolchain/runtime/lapy/PPSA99587/lapy.elf`); `src/main.c` sends it to elfldr to obtain the `/data` grant.
  The build checks the SHA-256 from `third_party/prospero-win/UPSTREAM.json` (`build.lapy.helper_sha256`) and the consistency of
  `lapy-manifest.json` (checksum, `helper_build_id`, title). A missing file = a build error with a hint.
- `psfwd/` — the tile template (`eboot.bin`, `sce_module/libc.prx`) and `launcher.elf` from
  `third_party/ps5-forwarder-format/template`; the checksums from its `UPSTREAM.json` must equal the constants
  `PSFWD_*_SHA256` in `src/psfwd_tile.h` (the application checks the same when creating a tile).
- Identical contents are embedded once (`libc.prx` occurs twice) — `write_install_data`/`write_update_data`.

The installer creates `sce_sys`, `sce_module`, `psfwd`, `psfwd/sce_module`; after an error it removes only what it created itself.

The updater recognizes the previous package by the **size and SHA-256** of each file (only checksums are embedded,
not the old bytes), and compares the new files byte by byte after writing and after publication. Files new in the package
(when moving from the 4-file package: `lapy.elf`, `psfwd/…`) must either not exist on the console or be identical
to the new ones (e.g. an earlier manual copy over FTP) — different content rejects the whole update without changes. Missing
folders (`psfwd`, `psfwd/sce_module`) are created before publication; a symlink in the path is rejected. After a swap
error the rollback removes added files and created folders, and restores the copies `.ps5steam-old-<build>-<index>`
(indexes 0–7; since version 1.0.0 the package has 10 files — `sce_sys/pic0.dds` and `pic1.dds`, the Home background, were added
— so indexes 0–9). Success: `install.update_ready 8`, since 1.0.0 `install.update_ready 10`.

### Unchanged files (O18, since 1.4.5)

A file of the previous package whose bytes are the new one's (the same size and SHA-256 of the copy on this computer, and the
installed package's manifest — `files_sha256` of `.toolchain/deployed/PPSA99587/manifest.json` — names the same digest) is not
embedded: its row in `update_data.h` has `data = NULL` (`write_update_data`, listed in `kept_files` of `update-build-info.json`).
The updater checks such a file on the console like any other (size + SHA-256 before anything changes and again at the end) and
keeps it only if it is a regular file with one link and the same mode a rewrite would give it. Both paths use `0755` for
`.bin`, `.elf`, `.prx` and `.sprx` files and `0644` for the rest. Keeping a file skips staging, `rename` and the
`.ps5steam-old-…` backup. Another mode, a second link or other content rejects the whole update.
`native_app.py update --full` writes every file. Installed files from the previous package still have to match the trusted
baseline. If the final check detects a change, the updater rolls the published files back. Skipping requires the
`deployed` manifest with well-formed digests and an update run without `--full` (`installed_digests`). Success:
`install.update_ready 10` with `error` = the number of files kept (e.g. 9 when only `eboot.bin` changed).

Measured (2026-12-15, `2ca39e81fe12` → `7996b31a076d`, both 1.4.4): embedded 42 743 457 B → 32 740 563 B (−10.0 MB); written on the
console 52.3 MB → 32.7 MB; 9 of 10 files kept (everything but `eboot.bin`). The release path (`native_app.py release`, a zip with
the full package) and the in-app self-update (`app_update.c`) are unchanged.

## The `.pkg` package (since version 1.0.0)

For distribution to other people: `python3 scripts/native_app.py pkg` builds the app without a log host and packs it into
`dist/pkg/PS5-PC-Game-Launcher-<version>.pkg` (a debug fPKG, installed with the jailbreak's package manager). Details,
requirements and limits (the same Title ID as the folder install): [PACKAGING.md](PACKAGING.md). Version number:
[VERSIONING.md](VERSIONING.md).

## pldmgr upload size

The largest ELF confirmed on the console through pldmgr 0.6.3: **8 107 664 B** (updater `007cd38f1389`,
2026-10-24, `.toolchain/pldmgr-uploads/`). `ps5.send_pldmgr` records the event `pldmgr.upload.size`
(`bytes`, `within_confirmed`) and warns above this value, but does not refuse; an interrupted upload ends with
an error without launching. The limit of two payload versions applies unchanged.

| Payload (CPU, `eboot.bin` 5 350 399 B) | Before | Now (8 files) |
| --- | --- | --- |
| updater | 10 761 872 B (old + new package, unconfirmed) | **7 190 328 B** (checksums of the old package, within the confirmed limit) |
| installer | 6 780 160 B | 7 189 888 B |
| repair | — | 7 189 760 B |

Measured 2026-10-25: `prospero-clang -Werror` with the package from `dist/PPSA99587` + companions, against
`.toolchain/deployed/PPSA99587` (`0ce624ec5da3`). The GPU variant (`eboot.bin` ~29.7 MB) gives ~31.5 MB — outside
the confirmed range; on an upload error: FTP the files of `dist/PPSA99587/` to `/data/homebrew/PPSA99587/`.

## Runtime on the console (`make deploy-runtime`)

`scripts/runtime_deploy.py` uploads over the console's FTP (ftpsrv, port **2121**; zftpd: `PS5_FTP_PORT`/`--port`),
and when FTP refuses the connection — through the file manager on 8888 (below, “Without FTP: file manager 8888”):

| Source (host) | Target (PS5) |
| --- | --- |
| `.toolchain/runtime/package/<version>/ps5steam-runtime-<version>.zip` | `/data/homebrew/PPSA99995/` (prospero-win, the eboot of our fork) and `/data/ps5pcgamelauncher-runtime/runtime/gbe/<tag>/` |
| `.toolchain/runtime/template-build/<family>-template-<version>.zip` (`ps5pcgl` from `.37`, `ps5steam` before) | `/data/ps5pcgamelauncher-runtime/runtime/template/<version>/` (prefix template) |

The root of the zips is `ps5steam/runtime/...` (artifacts from before item 67 and up to `.36`) or `ps5pcgl/runtime/...` (from
`0.2.0-ps5pcgl.37`, [REBRAND.md](REBRAND.md)); `console_name` maps each to the console's runtime
folder: `/data/ps5pcgamelauncher-runtime`, and as long as only `/data/ps5steam-runtime` exists (the application has not yet
moved the data) — to the old one (`report["runtime_dir"]`, a message in the log).

```sh
make deploy-runtime DEPLOY_ARGS=--dry-run                 # source check only, no console
PS5_HOST=$PS5_HOST make deploy-runtime DEPLOY_ARGS=--dry-run   # + console listing, no writes
PS5_HOST=$PS5_HOST make deploy-runtime                    # upload (~806 MB, 3653 files)
```

Run with **`/usr/bin/python3`** (the default `PYTHON_SYSTEM` in the Makefile): Homebrew Python lacks the macOS
“Local Network” permission (`Errno 65`); the script warns with a different interpreter. Works on Python 3.9.

- Sources: SHA-256 of the zips from `package.json`/`SHA256SUMS`, the fork's eboot from `UPSTREAM.json` (`fork.eboot_sha256`),
  every zip entry consistent with the manifest (`ps5steam-runtime.json`, `gbe.json`, `template.json`), only regular
  files in allowed folders. The template is not reproducible: a checksum other than `reference_zip_sha256` is informational only.
- Resuming: a smaller remote file is completed from the offset (`REST`; without support — full upload),
  a dropped connection = reconnect and resume (`--retries`, default 3), an interrupted run is finished by
  the next invocation. A file of the right size is checked (SHA-256 from a download) or skipped if its
  checksum has already been confirmed for this console (`.toolchain/runtime/deploy-state.json`; `--recheck` checks again).
- Verification after each upload: size (`SIZE`/listing) and SHA-256 of the file downloaded again (`--verify sha`,
  default; `--verify size` is faster but will not detect different content of the same size). A mismatch = one
  more full upload, then an error.
- Execute bits: `SITE CHMOD 755` for `exec` files from the manifest/zip (24: `eboot.bin`, `sce_module/libc.prx`,
  `*.prx`, …). A server without `SITE CHMOD`: a warning; the application fixes them itself (`runtime_check` with `REPAIR_EXEC`).
- Manifests are uploaded last; nothing on the console is removed or renamed (old files of other versions
  remain). One write outside the zip: after a verified upload of a standalone runtime (PPSA99995) the other family's
  manifest from an earlier upload (`ps5steam-runtime.json` after `.37`, `ps5pcgl-runtime.json` after going back to `.33`) is
  overwritten with a short `{"retired": …}` note the app does not take for a manifest (`retire_manifests`). The FTP password only through `--password-env NAME` (anonymous by default), never in the log.
- ShadowMountPlus: after uploading the runtime the script queries `POST /api/v1/games` on `PS5_HOST:10101`; no entry →
  `manual/add {"path":"/data/homebrew/PPSA99995"}` + `scan` (a single request, no retries, an entry with a different
  path is not touched). The SMP API is documented as `127.0.0.1:10101` — whether it also listens on the LAN address
  **has not been checked** (console off on 2026-10-25). When it does not respond, the script prints this and exits successfully;
  then manually: SMP scans `/data/homebrew` itself (every ~15 s on 13.60) — after a while the PPSA99995 tile should be
  on Home; if not, launch the ShadowMountPlus payload again (it scans at startup). The application registers
  only game tiles in SMP (PPSA99200–99899), not the runtime.

Host tests: `tests/test_runtime_deploy.py` (a local fake FTP server: MLSD/LIST, REST, dropped and corrupted
transfers, no `SITE CHMOD`; a fake HTTP file manager; a fake SMP API; running `/usr/bin/python3`),
`tests/test_update.py`, `tests/test_installer.py`, `tests/test_payload_retention.py` (upload size).

### Without FTP: file manager 8888

When FTP on the console is disabled (on 2026-10-28 runtime `.4` was uploaded with an ad hoc script through the file manager),
`runtime_deploy.py` sends **the same plan** through the console's web file manager (HTTP, port **8888**): the same
sources and checksums, manifests last, SHA-256 of each file from a re-download, the same `deploy-state.json`
(key `host:port FTP` — checksums confirmed over FTP also apply over HTTP and vice versa), SMP registration.

```sh
PS5_HOST=$PS5_HOST make deploy-runtime                                      # auto: FTP, refused -> HTTP 8888
PS5_HOST=$PS5_HOST make deploy-runtime TRANSPORT=http DEPLOY_ARGS=--dry-run  # HTTP only, listing without writes
PS5_HOST=$PS5_HOST make deploy-runtime TRANSPORT=http                       # upload through the file manager
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --transport http --http-port 8888
```

`--transport auto` (default; `PS5_TRANSPORT`) tries FTP and switches to HTTP **only** on a refused
connection (`ConnectionRefusedError`; a timeout is an error, not a transport switch); `ftp`/`http` forces one.
Port: `--http-port` / `PS5_HTTP_PORT` (default 8888). The report has `transport: ftp|http`.

Requests as made by the manager's page (`main.js`; server sources: `.toolchain/reference/web-file-manager/`):

| Operation | Request |
| --- | --- |
| listing | `GET /api/list?path=` → `{"ok", "entries":[{"name","type":"d"/"-"/"l"…,"mode":st_mode&07777 (decimal),"size"}]}`; 404 = no such folder |
| folder | `POST /api/mkdir?path=<parent>&name=<name>` (the server sets 0777) |
| upload | `POST /api/upload/prepare` (form `path, src, total, count=1, rels, sizes, overwrite=1`) → `task_id`; `POST /api/upload-file` (raw body, headers `X-WFM-Task-ID`, `X-WFM-Path`/`X-WFM-Rel` URI-encoded, `X-WFM-Size`, `X-WFM-Overwrite: 1`); `POST /api/upload/finish?task_id=` |
| size | `HEAD /fs?path=` (`Content-Length`; compared once with the listing, on a mismatch always the listing) |
| SHA-256 | `GET /fs?path=` |
| execute mode | `POST /api/chmod` (form `paths`, `mode=0755` — **four digits**, `recursive=0`) → task; `GET /api/tasks` until state `done`/`failed` |

- While any task is running on the console, the server responds `409 another task is running` (listing, `/fs`,
  `mkdir`, `prepare`, `chmod`): the script retries such a request for up to `max(60 s, 4 × --timeout)`. Do not start
  copying/unpacking in the browser during that time.
- No resuming from an offset (the API has no offset): a partial file after a drop is uploaded **again in full**
  (still `resume` in the report). A dropped upload: `/api/cancel?id=` + `/api/upload/finish` (like `main.js`), reconnect
  and retry (`--retries`); an interrupted run is finished by the next invocation.
- 4xx on `prepare` (e.g. 403 no permission) ends the deployment immediately (`odrzucil zapis …`), without retrying.
- Execute bits: files uploaded through the manager got a mode with `x` bits on the console (in `.4` all
  26 `exec` files passed the `mode & 0755` check from the listing); after each `exec` file upload the script calls
  `/api/chmod 0755` anyway. The ad hoc script of 2026-10-28 sent `mode=755` (three digits → `400 invalid permission mode`),
  which produced three “connection interrupted … (HTTPError)” („połączenie przerwane …”) messages in `logs/runtime04/deploy-wfm.txt` — the retry found the file
  with the correct checksum and mode in the listing. The permanent transport sends `0755`.
- Nothing is removed or renamed (`/api/delete`, `/api/rename` unused).
- Not confirmed on the console (it was off during implementation): `Content-Length` in the `HEAD /fs` response (the listing
  is a safeguard) and task state names other than `failed` (a task disappearing from `/api/tasks` → mode check
  in the listing).

## Runtime update 0.2.0-ps5steam.1 → 0.2.0-ps5steam.2 manually (FTP)

`0.2.0-ps5steam.2` changes only `ntdll.prx` (memory fix #688, docs/RUNTIME_BUILD.md
“PS5 Wine modules” („Moduły Wine PS5”)). Instead of a full upload (`make deploy-runtime`, ~806 MB) a folder with the
difference is enough: `python3 scripts/runtime_build.py upload-dir --since 0.2.0-ps5steam.1 --out
dist/console-upload-runtime2` — steps in `dist/console-upload-runtime2/UPLOAD.txt`:

1. rename `/data/ps5steam-runtime/runtime/template/0.2.0-ps5steam.1` →
   `/data/ps5steam-runtime/runtime/template/0.2.0-ps5steam.2` (the same template files; the application
   looks for the template in the runtime version folder);
2. upload the folder's `data/` to `/data` (overwrite): `homebrew/PPSA99995/win/wine/lib/wine/x86_64-unix/ntdll.prx`,
   `homebrew/PPSA99995/ps5steam-source/SOURCE.txt`, `homebrew/PPSA99995/ps5steam-source/upstream/0001-upstream-083d450-….patch`,
   and finally the manifests `homebrew/PPSA99995/ps5steam-runtime.json` and
   `ps5steam-runtime/runtime/template/0.2.0-ps5steam.2/template.json`.

Without renaming: `dist/console-upload-runtime2-full-template` (`--template full`, the whole template, 341 MB).
When a game starts, the application checks the files against both manifests; game prefixes stamped `.1`
are refreshed from the `.2` template.

## Runtime update 0.2.0-ps5steam.2 → 0.2.0-ps5steam.3 manually (FTP / file manager)

`0.2.0-ps5steam.3` adds native DualSense (`mode = dualsense`, docs/RUNTIME_BUILD.md “DualSense”):
a new `eboot.bin`, `ntdll.prx`, `xinput1_3.prx` and the PE modules `ntdll.dll`, `xinput1_3.dll` (i386,
x86_64), `wow64win.dll` (x86_64); the template is the same files under the new version. Folder:
`python3 scripts/runtime_build.py upload-dir --since 0.2.0-ps5steam.2 --out dist/console-upload-runtime3`
— steps in `dist/console-upload-runtime3/UPLOAD.txt`:

1. rename `/data/ps5steam-runtime/runtime/template/0.2.0-ps5steam.2` →
   `/data/ps5steam-runtime/runtime/template/0.2.0-ps5steam.3`;
2. upload the folder's `data/` to `/data` (overwrite, 13 files): `homebrew/PPSA99995/eboot.bin`,
   `ps5steam-source/0004-…`, `0005-…`, `SOURCE.txt`, `win/wine/lib/wine/{x86_64-unix/ntdll.prx,
   x86_64-unix/xinput1_3.prx, x86_64-windows/ntdll.dll, x86_64-windows/xinput1_3.dll,
   x86_64-windows/wow64win.dll, i386-windows/ntdll.dll, i386-windows/xinput1_3.dll}`, and finally
   `homebrew/PPSA99995/ps5steam-runtime.json` and `ps5steam-runtime/runtime/template/0.2.0-ps5steam.3/template.json`.

Permissions 755 for `eboot.bin`, `ntdll.prx`, `xinput1_3.prx` (the application fixes them itself). When the console
still has `.1`: first the `.1 → .2` steps or `upload-dir --since 0.2.0-ps5steam.1`.

## Runtime update 0.2.0-ps5steam.3 → 0.2.0-ps5steam.4 (`make deploy-runtime`) and rollback

`0.2.0-ps5steam.4` (description and trials: [RUNTIME_04.md](RUNTIME_04.md)) changes `eboot.bin`, adds Wine modules
(`winedmo.prx`, `winegstreamer.prx`, `winegstreamer.dll`, a new `dnsapi.dll`), Wine Mono, licenses, `prefix-media.reg`
and `prefix-dotnet.reg`, and the template has **new content** (VKD3D-Proton, `winegstreamer.dll`, `Microsoft.NET`, merged
registries) — renaming the template folder (`upload-dir`) is not enough. Full upload:

```sh
make deploy-runtime DEPLOY_ARGS=--dry-run                       # .4 sources: 2345 + 1919 files, no console
PS5_HOST=$PS5_HOST make deploy-runtime DEPLOY_ARGS=--dry-run    # + console listing
PS5_HOST=$PS5_HOST make deploy-runtime                          # upload (runtime ~670 MB, template ~369 MB)
```

Files already confirmed for this console (`deploy-state.json`) and unchanged are skipped. The `.4` template goes to
the new folder `…/runtime/template/0.2.0-ps5steam.4/`; the `.3` folder remains (for rollback). Before the first game
start the application checks the package and the template (`runtime.stage 101`); at the first start of a game with a `.3` prefix it refreshes
`drive_c/windows` (`runtime.stage 403`) and merges the registries once (`runtime.stage 855`: media 0 merged / 1 already present / 2 error, dotnet 4 / 5 / 6).
An application supporting the `media`/`dotnet` capabilities (merging `prefix-*.reg`) must be deployed together with runtime `.4`;
an older application ignores these files (videos then work only in the prefixes of new games).

**Rollback to `.3`** (the `.3` package, `.3` template and `.3` lock remain on the host):

```sh
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST \
    --lock .toolchain/runtime/package/0.2.0-ps5steam.3/UPSTREAM-0.2.0-ps5steam.3.json
```

This overwrites `eboot.bin`, the modules and the `ps5steam-runtime.json` manifest of version `.3` (the `.3` template is already on the console,
confirmed files are skipped). Files added in `.4` (e.g. `winegstreamer.prx`, Wine Mono unchanged) remain, but
the `.3` manifest does not list them or declare `media`/`dotnet`; already merged prefixes keep the registry entries
(harmless: `.3` has no decoder, the game gets the same error as before `.4`). A game launched after the rollback refreshes
`drive_c/windows` from the `.3` template (version change), which restores the built-in `d3d12.dll` in `system32`/`syswow64`.

## Runtime package layout on the console (correction 2026-10-25)

Since item 67 (2026-10-26) the names are `/data/ps5pcgamelauncher-runtime` and `/data/ps5pcgamelauncher`; the description below
from 2026-10-25 refers to the old names. The application renames `/data/ps5steam-runtime` at the first start; if
the system refuses (a folder created over FTP belongs to another user — `EPERM`/`EACCES`), the application keeps reading
the old folder (`rebrand.stage 12`), and `runtime_deploy.py` uploads to whichever exists.

The shared package (Windows prefix template, gbe_fork) lives in **`/data/ps5steam-runtime/runtime/`**
(`template/<version>/`, `gbe/<tag>/`), not in `/data/ps5steam`. `/data/ps5steam` is the application's private
folder and must be created by the application itself after the `/data` grant: a folder
created earlier over FTP or with a file manager belongs to another user and the application cannot
take it over (EACCES), and `/download0` after the grant is read-only (EROFS).
`scripts/runtime_deploy.py` maps the `ps5steam/...` entries of the archives to `ps5steam-runtime/...`.
When uploading manually (file manager) the package files must be readable by the application — on a jailbroken
console `chmod -R 777 /data/ps5steam-runtime` works (this was set during the first attempt).
