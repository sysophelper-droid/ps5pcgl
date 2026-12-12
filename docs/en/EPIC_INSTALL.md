# Epic B — installing Epic games (queue, manifests, chunks, updates, “Verify files”)

[Polska wersja](../EPIC_INSTALL.md)

Design: `docs/research/DESIGN_H.md` §3 "Installation" and §0a (final decisions), API: `docs/research/EPIC_RESEARCH.md` §3.
Implementation: 2026-10-26, night (`docs/NIGHT_PLAN_2026-10-26.md`, step 8 / Epic B). Acceptance: `docs/EPIC_INSTALL_VERIFICATION.md`.
Launching: `docs/EPIC_LAUNCH.md`, cloud saves: `docs/EPIC_CLOUD.md` (English: [EPIC_CLOUD.md](EPIC_CLOUD.md)).

## Goal

An Epic game from the library installs just like a Steam game: the same “Downloads” queue, the same install record,
storage devices, space, pause/resume/cancel, updates, “Verify files”, moving and uninstalling.
DLC with its own manifest installs together with the game, into its folder (decision 0a.4, like Legendary).

## Modules

| File | Role |
| --- | --- |
| `src/epic_install.c/.h` | Engine: `assets/v2` (manifest URIs + signed query, manifest SHA-1, `secrets` keys), manifest download from successive CDN mirrors (SHA-1 = `hash`), package session (plan, parallel chunk download, journal, per-file SHA-1 verification, commit), “Verify files”, package removal |
| `src/epic_store.c` | Saved manifest model `.ps5steam/epic-manifest-<package>.bin` (names, sizes, SHA-1, chunk parts, SHA-1 of the manifest body; **no keys**); also read by `game_launch.c` |
| `src/epic_games.c/.h` | `epic-games.bin` in the private directory (game facts from library sync: appName, namespace, catalogItemId, build, flags, `CloudSaveFolder`, filters, `AdditionalCommandLine`, DLC → game); `.ps5steam/epic-game.bin` in the game folder (exe and command from the manifest, EOS flags, installed DLC); copy of the `EpicSession` session |
| `src/download_manager.c` | Epic jobs in the same queue (`job_install_epic`, `job_verify_epic`, `check_epic`), per-provider account readiness, error texts naming Epic, `DownloadConfig.epic` |
| `src/steam_cdn.c` | `steam_cdn_create_host`: the same keep-alive client for any path (Epic CDN) |
| `src/epic_library.c`, `provider_epic.c`, `epic_account.c` | Catalog texts (`CloudSaveFolder`, `CloudIncludeList`, `CloudExcludeList`, `AdditionalCommandLine`) in the library arena; `epic-games.bin` written on every sync (removed on logout); `epic_account_session` / `epic_account_ready` for other threads |

## Record and files

- Game folder: `<storage>/ps5pcgamelauncher/games/epic-<n>` (`game_id_stem`), `install.rec` record with an unchanged format:
  one "depot" per package — `depot_id` = the package's game identifier (the game, then its DLC), `manifest_gid` = first
  8 bytes of the manifest SHA-1 (LE, never 0), `build_id` = CRC-32 of `buildVersion`.
- `.ps5steam/`: `epic-manifest-<package>.bin`, `epic-journal-<package>.bin` (one byte per chunk + manifest identity, CRC),
  `epic-stage-<package>/m<index % 256>/<file index>` (staging), `commit-<package>` (the same marker as Steam:
  `install_commit_pending/clear`), `epic-direct-<package>` (direct-write marker, see below), `epic-game.bin`.
- The queue (`downloads.bin`), scan, recovery, moving and removal are shared — they do not know the Epic format.

## Install / update flow

1. Game facts from `epic-games.bin` (missing → `DL_ERR_OFFLINE` with retry: library not yet synchronized).
   A publisher game (`third_party`), a DLC, or no Windows build → error “No game files for Windows”.
2. DLC with its own Windows build (`main_id` = game) — packages after the game, in ascending order.
3. Copy of the Epic account session (`DownloadEpicOps.session`) → `assets/v2` for each package (header `User-Agent:
   UELauncher…`, `Authorization: bearer …`; the token is cleared immediately). A DLC rejected by the API (403/404) is
   skipped with a note (“Skipped 1 depot without a license”) — this update removes its files. **401** (token rejected:
   expired earlier or revoked) for the game or a DLC → the entry waits as if not logged in (`DL_ERR_OFFLINE`, retry);
   never "no license" and never removal of DLC files (review fix 2026-10-26).
4. Comparison of gids with the record → "up to date" without downloading; otherwise `install_begin` (state STAGING/UPDATING, FRESH flag).
5. Manifest from the mirrors in turn (`queryParams` appended, SHA-1 = `hash`, the same memory limit as Steam).
6. Plan (`epic_manifest_plan`): files with the same SHA-1, size and flags stay; exFAT case conflicts
   → “The game's file names are not supported on this storage”; path ≥ 1024 B → the same; a file in `.ps5steam/…`
   (any case — install metadata) → the same (like Steam's `INSTALL_PLAN_RESERVED`).
7. Download: up to 8 connections (`DownloadConfig.connections`), buffers within `DOWNLOAD_BUFFER_BUDGET` and memory headroom,
   mirror rotation on error; a chunk is checked by GUID, window size, SHA-1 (or rolling hash), AES-GCM when it has a secret.
   Chunk parts are written with `pwrite` to the staging files of all files that use it (a chunk is downloaded once) —
   or, on the first installation of a package, straight into the game files (**direct write**, see below).
   Journal every 2 s; after a crash the same manifest continues, a different one — staging from scratch.
   At most `EPIC_INSTALL_CREATE_SLOTS` (4) threads at a time are in `open(O_CREAT)` (counting semaphore) — the others meanwhile
   download and decode.
8. Verification: SHA-1 and size of every staging file (with direct write — of the file in place). A bad file → its chunks again (at most 3 rounds, then
   “The game files are damaged” with retry; progress counters grow by what the round downloads again). The journal without
   fsync is only a speed-up — verification is the safeguard. Every correct staging file gets `fsync`
   **before** the `commit-<package>` marker (like Steam staging).
9. Commit (`commit-<package>`): first removal of the old version's files (except those that another package or
   a case variant keeps) together with emptied folders — a name that turns from a file into a folder or
   vice versa is free; then rename staging → file (without replacing on non-POSIX drivers: unlink + rename),
   empty files, writing the manifest model, record, removal of the marker. Directly written files are not moved. An interrupted commit is resumed (the folder is
   "untrusted": first “Verify files” of the old manifest, as in Steam); the resumption **recomputes the SHA-1** of every
   staging file (does not trust mere presence) — a bad file goes back to downloading instead of ending up in the game.
10. `epic-game.bin` (exe and command from the game manifest, EOS scan of all packages, DLC list) → state INSTALLED.

Symbolic links from manifests (Mac games) are skipped — exFAT has none, Windows builds do not use them.
Prerequisites (`prereq_*`, e.g. vcredist) are skipped: the runtime has the libraries in the prefix (DESIGN_H §3).

## Direct write (2026-10-28)

Measurement on the console (God of War, ~150,000 small files): `/data` creates about 85 files/s — each `open(O_CREAT)` takes
60–170 ms in the kernel, regardless of folder layout and number of threads (`pwrite` is a small share). Staging added another
~150,000 operations (rename at commit), and 16 threads queued on `open()` stalled the disk of the whole console.

- **When**: a package installed for the first time — no saved manifest (`previous == NULL`), no repair mask
  (`rewrite`) and a game record with the `INSTALL_FLAG_FRESH` flag (cancelling then removes the whole game folder,
  `cleanup_cancelled`). Updates, repairs, packages with a previous version and the EOS overlay (no record) — staging as before
  (atomic replacement).
- **How**: each file of the package is written immediately under its target name (`mkdirs_for` when the folder is missing; `.ps5steam/…` names
  are rejected by the plan). Names that another package of this game also lists (case-insensitive comparison, as with removal)
  **stay in staging** — committing a later package (DLC after the game) replaces them as before. The staging folder
  is created only when something has to go into it.
- **Verification**: SHA-1 of the files in place; a bad file is deleted and its chunks downloaded again (the same 3 rounds).
  On “The game files are damaged” the verified files stay in the folder (the game is not INSTALLED).
- **Commit**: no rename and no `mkdirs_for` for directly written files; still empty files, writing the
  manifest, cleanup of the journal/staging/markers. A resumed commit (`commit-<package>`) computes the SHA-1 of the files in
  place (as for files already moved).
- **Resumption**: `epic-direct-<package>` (fsync) is created before the first chunk of a new run; a journal with this
  marker resumes the in-place write, a journal without it (older application version, update) — staging
  (with migration of old layouts, `stage_migrate`). `epic_install_discard` also removes the marker.
- **Diagnostics**: `depot.stage 65` (time in `open`) does not include waiting on the semaphore; the new **`69`** = waiting for a free
  file-creation slot, per mille of write time. `68` counts opens of staging files and in-place files.
- **Risks**: (1) a new build published between pausing and resuming the first installation — the journal does not match,
  files of the old build that the new one lacks stay in the folder (until uninstall); (2) a paused/interrupted first
  installation leaves partial files in the game folder (the game is not INSTALLED, so it does not launch); (3) the semaphore value 4 is
  to be confirmed on the console (`depot.stage 65/69`).

## Updates and “Verify files”

- `download_check_updates` (all games after an Epic login, or one) — `assets/v2` and gid comparison
  (`DL_UPDATE_AVAILABLE` in the details).
- “Verify files”: SHA-1 of every file of the saved manifest (files overwritten by a later package are skipped);
  damaged → state BROKEN and repair: only the chunks of damaged files are downloaded (if the CDN already has a newer build,
  the repair is also an update). Without an Epic account the repair waits (`DL_ERR_OFFLINE`).

## Night decisions (for review)

0. Review 2026-10-26 (morning): fsync of staging before the marker and SHA-1 recomputed when resuming a commit,
   refusal of `.ps5steam/…` names, 401 = wait for the account, removal before rename (file ↔ folder), staging cleanup without
   the 32,000-file limit. Known limitation: file ↔ folder works when the old file is in the saved manifest
   (after the manifest is lost, an "untrusted" installation will report a write error).

1. The Epic engine is **separate** from Steam's `install_session_*` (files instead of Steam chunks), but the record, queue,
   storage devices, recovery, moving and removal are shared. Reason: the Epic model (1 MiB windows shared by many files,
   SHA-1 only of the window and the whole file) does not fit per-chunk verification in `install_store`.
2. Game facts in the `epic-games.bin` file read on demand (not in memory): ~0.6 MB for 5,000 games instead of a fixed array.
3. No size query before an Epic installation (the manifest can be large) — the details show “Size unknown”, space
   is checked after the manifest is downloaded.
4. The format of `secrets` in `assets/v2` is unconfirmed [Z]: we accept a `{guid: key}` object and an array of objects.
5. 429/5xx responses from `assets/v2` and the CDN → retry with the queue's exponential backoff (like Steam CDN).
6. Diagnostics: `depot.failed 4230` (engine code), `4231` (no facts), `4232` (DLC skipped, HTTP status),
   `4233` (assets: status/code), `4234` (last chunk error: HTTP or `EPIC_CHUNK_E_*`); no names, appName or tokens.

The EOS overlay (2026-10-26) is installed by the same engine as package 1 in `<private directory>/epic-overlay` — description: [EPIC_LAUNCH.md](EPIC_LAUNCH.md) section “EOS overlay” („Nakładka EOS”).

