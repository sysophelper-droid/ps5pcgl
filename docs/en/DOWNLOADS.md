# Download manager (tasks 44, 45, 46)

[Polska wersja](../DOWNLOADS.md)

Module: `src/download_manager.{h,c}` plus extensions to `src/network_client.{h,c}` and
`src/steam_backend.h` (CM calls from other threads, cover cache capacity, game ownership
from the catalog). Wave 2 work package WP-D (DESIGN_E_G.md §4).

The manager keeps a persistent queue of game operations (installation, update, “Verify files”
with repair, uninstallation, move between storage devices), runs them one at a time in a separate
download thread and exposes a state snapshot to the UI. It ties together the wave 1 modules: depot selection and CM requests
(WP-B, `steam_depot.h`), CDN and chunks (WP-C, `steam_cdn.h`), the install store and storage devices
(WP-A, `install_store.h`, `storage_targets.h`), private paths and the `/data` migration (WP-F,
`app_paths.h`), Steam Cloud (WP-G, `steam_cloud.h`).

## 1. Threads and locks

| Thread | What it does | Stack |
| --- | --- | --- |
| UI | only non-blocking API functions (copies under `dm->lock`, no IO) | — |
| "network" (existing `NetworkClient` worker) | the **only** owner of the CM session (`SteamNative`): appinfo, depot key, manifest code, CDN servers, Cloud, size queries | 2 MiB |
| download (new) | queue, queue persistence, all disk work (plan, sessions, verification, removal, moving), manifest from CDN, storage scan | 2 MiB |
| chunk fetchers (1–8 per depot session) | own keep-alive connection to the CDN, download into a download buffer | 512 KiB |
| chunk processors (1–4 per depot session) | `steam_chunk_process_inplace`: in-place decryption, decompression into an output buffer, Adler-32 + SHA-1 | 512 KiB |

The download thread does not touch the CM: every CM request is a `NetworkNativeCall` submitted via
`network_native_call` (blocking wait only in the download thread; the UI uses
`network_native_submit` + `network_native_poll`). The worker executes the calls between tasks
(alternating with UI tasks, FIFO queue ≤ 8), only when the account is logged in
(`auth_state==3`, no logout) and the SteamID matches the expected owner; otherwise the result is
`NETWORK_CALL_OFFLINE` without running. A call that broke the CM session (state 7/8) also returns
`OFFLINE`, and the worker turns on session monitoring (mode 11 renews the connection). Withdrawal
(`network_native_withdraw`) removes the call from the queue or waits for a running one (CM requests have
their own timeouts). On `network_destroy`, queued calls end with `STEAM_IO_CANCELLED`.

Lock order: `dm->lock` → network client lock (`network_native_submit/poll` are sometimes
called under `dm->lock`); code running on the worker takes `dm->lock` only when it holds
nothing else. Chunk pool locks are leaves. Writes to an install session are performed
exclusively by the download thread (the session is not multithreaded).

## 2. Startup and shutdown order (for the integrator: `main.c` / `video_ps5.c`, WP-J)

```c
/* main(), przed utworzeniem jakiegokolwiek wątku i magazynu: */
LapyResult g = {0};                                        // WP-F (lapy_client.h), tylko natywnie
lapy_grant_data(local_net_default(), lapy_native_host(), "<app0>/lapy.elf", LAPY_DATA_WAIT_MS, &g);
AppPathsReport rep; download_prepare_root(g.data_after, &rep);  // app_paths_init + mkdir 0700 korzenia
/* video_ps5.c: */
settings = settings_create(/* app_paths_private_root() */);
network  = network_create_with_store(app_paths_private_root());
images   = network_create_with_store(app_paths_private_root());
DownloadConfig dc = {.network = network, .images = images,          // język: NULL = język systemu konsoli
                     .prepare_game = game_launch_release, .prepare_ctx = NULL,
                     .forget_account = game_launch_forget};          // src/game_launch.c (integracja)
DownloadManager *dm = download_manager_create(&dc);
/* pętla UI: network_login_tick(network) jak dotąd; download_status(dm,&s) gdy potrzebne */
/* zamknięcie: */
download_manager_destroy(dm);   // wstrzymuje zadanie (dziennik zapisany), zapisuje kolejkę
network_destroy(images); network_destroy(network); settings_destroy(settings);
```

(Code comments above are kept in Polish as in the source; in short: call `download_prepare_root` in `main()` before any
thread or store is created; the language `NULL` means the console system language; destroying the manager pauses the job
(journal saved) and saves the queue.)

- `download_prepare_root` = `app_paths_init(grant)` (choice of the private root, migration
  `/download0/ps5steam` → `/data/ps5pcgamelauncher` (first the `/data/ps5steam` rebrand, `docs/REBRAND.md`), adoption of an existing directory) + `app_paths_mkdirs`
  of the active root (0700). Call once, single-threaded, **before** any store
  (`settings`, `metadata`, `cover-cache`, Steam session, `downloads.bin`) is opened.
  Returns `APP_PATHS_*` (result in `rep`), `-1`+`errno` when the active root cannot be created.
- `SETTINGS_DIRECTORY` in `settings_client.c` and `network_client.c:network_create` must be replaced with
  `app_paths_private_root()` (WP-F report, item 3) — then all stores land in the
  active root. `network_create_with_store(app_paths_private_root())` already works today.
- The manager must be destroyed **before** the network clients (it uses them in `destroy`).
- 1.4.5 (O5, `docs/research/PEERS_2026-12-12.md` §1): after the Lapy helper `lapy_grant_data` no longer waits a
  fixed second — every 50 ms it checks that `/data` is visible, granted and opens as a directory, and ends after 3 good checks in
  a row (150 ms typically), at most 1 s as before (after which it goes on, as 1.4.4 did). Time waited for `/data`:
  `runtime.stage 201` (`error` = ms), settle time: `runtime.stage 203` (`error` = ms).
- 1.4.6 (O5): the system shows its splash while granting access to `/data`.
  The helper requires a single-threaded process. Starting Vulkan earlier can create driver threads.
  Opening VideoOut directly would claim the display before reading the renderer choice from `ui-prefs.bin`.
  After root selection and app update recovery, the launcher reads the language from `ui-lang.txt`, selects the renderer
  and displays “Loading…” before checking the runtime, migrating Wine and refreshing tiles.
  The menu loop takes over the same display and buffers. A direct return to Home from a tile game skips this frame.
  On PS5 check both languages, CPU and Vulkan settings and return from a game. On successful presentation,
  `runtime.stage 204` (0 CPU, 1 Vulkan) should precede `video.ready`. If the early frame is skipped,
  the splash stays until menu presentation. An application frame before the grant remains open.

## 3. API (summary; full contract in `download_manager.h`)

- **Queue** (UI, non-blocking): `download_enqueue_install(dm, appid, target_id, name)`,
  `_update`, `_verify`, `_uninstall`, `_move(appid, target_id)`, `download_pause`,
  `download_resume` (also retries the last FAILED entry), `download_cancel`,
  `download_move_up`, `download_clear_finished`, `download_check_updates(appid|0)`,
  `download_query_size(appid)`, `download_storage_refresh` (hot-plug).
  Errors: `EINVAL`, `EAGAIN` (startup scan in progress), `EEXIST` (unfinished entry, or the game is already
  installed / partially on another storage device), `ENOENT`, `ENODEV`, `ENOSPC` (32 unfinished
  entries; the oldest finished entry is removed automatically to make room).
- **Status** (UI, copy under lock, no IO): `download_status` → `DownloadStatus`
  (≤ 32 entries, 6,424 B): `appid`, `op`, `state`, `phase`, `target_id`/`dest_id`,
  `bytes_done/total` (network bytes — compressed; in the “Verifying files” phase, bytes
  checked), `phase_done/total` (local phases: copying, “Validating”, “Finalizing”,
  “Verifying files”, moving — bytes of that phase; then `speed`/`eta_seconds` also refer to the
  phase), `stopping` (1 pausing, 2 cancelling — the job is still stopping),
  `skipped_depots` (depots skipped without a license), `write_done/total` (bytes written to game files), `files_done/total`
  (files committed, updated per depot), `speed` (B/s, EMA 0.3/0.7 from samples ≥ 1 s),
  `eta_seconds` with `eta_known` (0 = unknown, never "0 s"), `retry_seconds` (WAITING),
  `error` (`DownloadError`) + `hint` (`DownloadHint`), `name` (UTF-8 ≤ 95 B).
  `revision` changes on every change; `account_ready`, `persist_error`, `ready`.
  `download_app_state(appid)` → `DownloadAppState`: installation state (`InstallState`), storage device,
  size on disk, build, update (`DL_UPDATE_UNKNOWN/NONE/AVAILABLE`), index in the queue,
  install/download size from the query. `download_storage_targets` → copy of the storage device list.
- **Texts** (in Polish, never NULL): `download_state_text`, `download_phase_text`,
  `download_op_text`, `download_error_text`, `download_hint_text`.
- **Steam Cloud**: `download_cloud_sync(appid, DL_CLOUD_BEFORE_LAUNCH|DL_CLOUD_AFTER_SESSION)`,
  `download_cloud_status` (`DownloadCloudStatus`: state IDLE/RUNNING/DECISION/DONE/FAILED,
  plan summary for the conflict dialog, result, byte progress, operations from other devices),
  `download_cloud_resolve(resolution, confirm_account)`, `download_cloud_dismiss`.
  HTTP(S) transport for `steam_cloud`: `download_cloud_http_send` (§7).
- **Startup**: `download_prepare_root`, `download_manager_create`, `download_manager_destroy`.
- `DownloadConfig.prepare_game(ctx, appid, game_dir, reason)` — hook called in the download thread
  before “Verify files”, update, move and uninstall (wired to:
  `game_launch_release` — `steamworks_restore`, removal of `*.ps5steam.exe`, on uninstall the
  tile, `steam-<appid>.profile` and its `profiles.lst` line; the PS5Steam game profile and the prefix with saves
  remain). A result ≠ 0 aborts the operation (`DL_ERR_IO`); `game_launch_release` always returns 0.
- `DownloadConfig.forget_account(ctx, appid, game_dir)` — (integration) hook in the download thread, once per
  installed game folder after logout (`logout_state` COMPLETE) or after a different account logs in
  (wired to: `game_launch_forget` — `steamworks_forget` and the copy without SteamStub); `download.state 4220`.
- **Game launch** (integration): `download_installed(dm, appids, n)` (`INSTALLED` games, no IO) and
  the blocking `download_app_info(dm, appid, info, dlc_owned, cancel)` — appinfo via the network thread with
  per-depot DLC ownership (as during installation), only from worker threads; `depot.failed 4219` on error.
- **Wave 4:**
  - `download_install_table(dm, &revision, out, n, &count)` (UI, copy under lock, no IO) — install
    table for the UI: every `steam-<appid>` record from the last scan of READY/READ_ONLY storage devices (including
    damaged ones, `record != 0`) plus installations finished since then. Returns 0 (copied, new
    `revision`), 2 (unchanged — copies nothing), 1 (startup scan still running, `EAGAIN`). The UI no longer
    scans storage devices itself (the “Installed” tab, carousel, profiles).
  - `download_set_language(dm, name)` / `download_language(dm)` — game language for depot selection: a Steam name
    from `steamworks_language_choice`, or NULL/"" = console system language (`steamworks_system_language`:
    `sceSystemServiceParamGetInt(SCE_SYSTEM_SERVICE_PARAM_ID_LANG)` in the native app, e.g. Polish →
    `polish`; payload and host → `english`). `DownloadConfig.language` has the same semantics (previously the default was
    `english`). Changing it clears remembered sizes and update states; an installed game then has an
    "update" with the depots of the new language (as in the Steam client). The language index is atomic — no locks.
  - `download_app_dlc(dm, appid, out, n, &count, cancel)` (blocking, worker threads) — the game's DLC list from
    `extended/listofdlc` (and `common/listofdlc`) of its appinfo (`steam_native_app_info_text`), narrowed to DLC
    the account owns according to the license catalog (`network_owns_app`), including DLC **without depots**; for the
    Steamworks layer. `depot.failed 4224` on a CM error. `download_parse_dlc_list` — pure parser (tests).
  - A pending Steam Cloud decision for a game is discarded at the start of that game's move or uninstall
    (`DL_CLOUD_FAILED`, `STEAM_CLOUD_E_LOCAL_CHANGED` “The save on the console changed since the check. Check
    again.”, `download.state 4223`): the plan referred to the old folder; a new check sees the new one.

### Entry states

`QUEUED` → `RUNNING` → `DONE` | `FAILED` | `CANCELLED`; `PAUSED` (by the player or for lack of space),
`WAITING` (automatic retry: network, account, storage, memory; `retry_seconds`). An entry that is
`RUNNING`/`WAITING` is persisted as `QUEUED`, so after a restart it returns to the queue. Jobs
that need the account (install, update, repair) wait in `WAITING` with `DL_ERR_OFFLINE`
and the hint “Sign in…” until the account is ready (then they start immediately). The
first ready entry in queue order is started (`download_move_up` changes the order; a running job
is not interrupted).

### Steam version changes

[Game version](STEAM_DEPOTS.md) saves up to 512 non-default choices by AppID in the
private sidecar `steam-branches.bin` (CRC-32, atomic write). It also works before the game
has a profile. Uninstall clears the choice. This leaves the game profile format unchanged.
A job takes a copy of the branch when queued. Pause, retry and restart retain it.
Queues containing a beta use version 2. Version 1 entries still mean `public`.

The manager reads choices before starting its worker and retries a failed read. It sets aside
a corrupt file as `steam-branches.bin.bad`. Each installed beta keeps its branch and the source
of each shared manifest in `.ps5steam/branch.bin`. This lets the game launch from its
matching cache even during startup. If the private choice is missing or disagrees with that
copy, Game version shows `?`. Choose the beta again or explicitly switch to `public` to repair
the preference. Automatic updates wait for that choice. Other games keep working.

For an installed game the download worker first runs the update planner without applying changes.
It may wait for a running transfer. The confirmation shows the estimated download when available.
Back up saves first. An older build may fail to read newer saves. Confirming queues an ordinary
update that reuses matching chunks. The new choice takes effect on success. Verification and
repair use the installed manifest IDs, including when a lost manifest must be fetched again.
Steam Families and DLC keep their usual access checks. Betas bypass the public `skipped.bin` list.
The offline launch cache must match the selected version. Steam Online receives the branch and
the emulator gets `branch_name` in `configs.app.ini`.

## 4. Job flow

**Install / update** (phase in parentheses):
1. (APPINFO) appinfo via CM; per-depot DLC ownership: first the license catalog
   (`network_owns_app`), then `steam_native_owns_depot`; depot gids from `depotfromapp`
   from the appinfo of the owning application (up to 4 owners). Empty entry name → name from appinfo.
2. (DEPOTS) `steam_depot_select` (Windows, game language — player's choice or console language — falling back to English,
   64-bit before 32-bit, only owned DLC, no lowviolence/optional/shared) and only depots
   with a gid for the chosen version. No public depots → `DL_ERR_NO_DEPOTS`. No beta base → `DL_ERR_BRANCH`. A matching `INSTALLED` record → done without changes.
   **Depots without a license (Trine 2 on the console: a key refusal for one depot, EResult 15, aborted
   the whole installation):** a "base" depot = no DLC, not optional, no language, from the same application.
   (a) When the `depotids` lists of owned packages cover the game (they name some base depot),
   non-base depots outside these lists are skipped before the key is even requested
   (`steam_native_owns_depot`); packages without depot lists remove nothing. (b) Keys of the depots
   to download are fetched before `install_begin`, and since 1.0.17 together with the manifest request code (Steam can give the key and
   refuse the code: Marvel's Midnight Suns, `depot.failed 4227` EResult — counted as a key refusal); a refusal (EResult > 1, not "try later") for a
   non-base depot skips it (`depot.failed 4225` EResult, `download.state 4225` count),
   a refusal for a base depot is skipped in the same way (`depot.failed 4226`) when another base
   depot of the game received a key or is installed (the account owns the game, and its package does not cover
   that depot — DiRT Rally 310563); without such evidence it ends with `DL_ERR_NOT_OWNED`. Skipped depots go to
   `.ps5steam/skipped.bin` together with the application build — update checks and further installations of that
   build do not retry them (no eternal "update available"), a new build asks once more;
   “Verify files” checks only depots from the record. The entry shows the note “Skipped N depot(s) without a
   license” (`skipped_depots`, not an error).
   **Cause for Trine 2 (real account, 2026-10-25):** the rejected depot 35724 has `"optional" "1"` at the
   depot level (no `dlcappid`/`oslist`), while the parser only knew `config/optionaldlc` — the depot was a "Windows base" one, so
   the refusal ended the installation. Now depot-level `optional` = optional (never selected, never base);
   Trine 2 installs 35721 + the owned DLC 35725 ([STEAM_DEPOTS.md](STEAM_DEPOTS.md) §9.1). The appinfo of the
   `depotfromapp` application is not fetched for `sharedinstall` depots (redistributables are not installed anyway).
3. The `prepare_game` hook (when the game was installed), storage check (`storage_target_probe`),
   `install_begin` (target gids; depots that no longer exist are removed).
4. (MANIFEST) for depots to change: depot key, manifest request code (CM, containing
   application = `depotfromapp` or appid), manifest from the CDN, `steam_manifest_parse`, check of
   `depot_id`/`gid`; previous manifest from disk (`install_manifest_load`).
5. (PLAN) `install_plan_build` (new installation or version diff, chunk reuse
   from the whole depot), `install_plans_check` (collisions between depots), space check
   `install_space_check(Σ (required_bytes − written) [+ 60 GiB console reserve for /data, native only])`;
   “written” (`install_plan_written`, since 1.0.7) is the bytes of chunks an interrupted session already recorded in a
   journal matching the plan — resuming needs space only for the rest (before, it counted the whole and refused to finish).
6. For each depot: `install_session_open` (journal — resumption), (REUSE)
   `install_session_reuse`, (DOWNLOAD) parallel download of missing chunks, (VALIDATE
   “Validating”, then COMMIT “Finalizing”) `install_session_finish` (SHA-1 only of chunks
   not verified during download — rule in [INSTALL_STORE.md](INSTALL_STORE.md), with progress and a
   checkpoint; result 1 → re-download of bad chunks, max. 3 rounds).
7. Complete record → `INSTALLED`, build from appinfo saved in the record; update flag
   "none".

**Verify files** (VERIFY): the `prepare_game` hook, `install_verify` of every installed depot
(progress: bytes of verified depots). No damage → `DONE` (a `BROKEN` record returns to
`INSTALLED` if complete). Damage → `BROKEN` record, then repair: requires the account
(otherwise `WAITING`/`OFFLINE`), `install_begin` with the same gids, key, repair plan
`install_plan_build(m, m, &raport)` — only bad chunks are downloaded, good ones are copied locally.
A lost saved manifest → the manifest is downloaded from the CDN and the depot is written from scratch.

**Uninstall** (REMOVE): hook, `install_remove` (only `steam-<appid>`, interruption-safe).
**Move** (MOVE): hook, check of both storage devices, `install_move` (copy + verification +
switch-over), then recovery and scan.

### Chunk download (pipeline, 2026-10-25)

On the console, downloading ran at ~20 MB/s (a PC on the same network: 60–80 MB/s): 4 threads did, one after another,
the request, software AES (TLS + chunk), decompression and SHA-1, and the write (with `fsync`) in the download
thread blocked the allocation of further chunks. Now:

- **Pipeline**: up to 16 fetcher threads (`DOWNLOAD_CONNECTIONS`, `DownloadConfig.connections`; until 2026-10-25: 8), each
  with one keep-alive connection, download into a free download buffer; up to 8 processor threads (previously 4)
  (`DOWNLOAD_PROCESSORS`, `DownloadConfig.processors` ≤ connections) take the oldest downloaded chunk,
  decrypt it in place (no working buffer), decompress into a free output buffer and verify
  Adler-32 + SHA-1; the download thread queues up to 256 chunk indices (previously 64), collects the results and
  writes them with `install_session_write_verified` (no re-hashing before commit).
  A slow LZMA chunk occupies one processor thread — the fetchers keep working as long as there are
  free buffers. Disk writes and file synchronization overlap with networking and processing.
- **Steam write locality (O12)**. The queue dispatches each file's chunk run in manifest order.
  The writer sorts ready chunks within each batch by file and offset. The store keeps up to
  32 staging descriptors and one dirty bit per file. The last missing chunk triggers one `fsync` of the file and closes its
  descriptor. Evicting a partial file closes the descriptor and keeps its dirty bit in memory.
  At a checkpoint (32 MiB / 1024 chunks / 2 s, session close or before commit), the store syncs
  dirty files, reopening evicted files as needed, then atomically writes `verified-<depot>.bin`
  followed by `journal-<depot>.bin`. A synchronization failure prevents the metadata write.
  On resume, a bit in `verified-<depot>.bin` counts only with a corresponding done bit in the journal.
- **Limits**: one download buffer per fetcher thread + 1 spare, one output buffer per processor
  thread + 1 spare, ≤ 29 results in the queue; size based on the largest chunk to be
  downloaded in this session (mapped buffers counted with 16 KiB rounding). Budget = min(`DOWNLOAD_BUFFER_BUDGET`,
  memory headroom = managed budget − usage − `DL_MEMORY_RESERVE`); both grow with the memory budget chosen at startup
  (16 → 64 MiB and 8 → 40 MiB for a budget of 64 → 512 MiB, [GAME_COVERS.md](GAME_COVERS.md) "Memory and speed"); when short,
  the spare buffers go first, then processor and fetcher threads (at least 1+1). For 1 MiB chunks the full
  16/8 pipeline is ~26 MiB (with a 176 MiB budget the limit is 32 MiB). Otherwise `WAITING`/`DL_ERR_MEMORY`.
- **Hardware**: AES-NI in Mbed TLS on PS5 (`tls_config.h`: `MBEDTLS_AESNI_C` +
  `MBEDTLS_AES_USE_HARDWARE_ONLY`, because the `x86_64-sie-ps5` target = Zen 2 has `__AES__`/`__PCLMUL__`;
  no CPUID and no software AES) — the TLS AES-GCM cipher (PCLMUL for GHASH) and the chunks' AES-256-CBC;
  on the Apple arm64 host the ARMv8 extensions (`MBEDTLS_AESCE_C`). SHA-1 is still in software (Mbed TLS
  has no SHA-NI for SHA-1).
- **Host measurement** (Mac M-series, `-O2` without sanitizers, fake TLS CDN in Python on
  127.0.0.1, 48 chunks of 1 MiB VZa/VSZa/PK; copy of the sources before the change vs after, 2026-10-25):

  | Configuration | no delay | 30 ms per request |
  | --- | --- | --- |
  | before (4 serial threads, software AES) | 79 MB/s | 47 MB/s |
  | old 4 threads + hardware AES | 102 MB/s | 52 MB/s |
  | after (8/4 pipeline + hardware AES) | 234 MB/s | 123 MB/s |

  The `DownloadThroughputBenchmark` test (tests/test_download_manager.py) prints the current values
  (32 × 1 MiB, 1/1 and 8/4 threads) and checks only a loose minimum. A single 1 MiB chunk
  (`test_steam_chunk`): VSZa 135 → ~255 MiB/s (hardware AES), VZa ~41 → ~43 MiB/s (LZMA).
- While downloading, the in-RAM cover cache shrinks from 64 to 16 slots
  (`network_cover_capacity`, frees ~9.3 MB); after the job it returns to 64. The most recent covers
  remain, LRU keeps working, the disk cache is unchanged.
- Each fetcher thread sticks to "its" server (assignment `pick_server(i + rotation)`
  refreshed on every loop); a failed request shifts the rotation. When all servers are
  disabled, the fetcher threads wait, and the list is refreshed only when none is downloading.
- A chunk that failed is retried in the next session pass; 4 passes without
  a single written chunk → `WAITING` (network, or CDN when the data was corrupted).

## 5. Errors, retries, servers

| Situation | Behavior |
| --- | --- |
| account not logged in / CM dropped mid-job | `WAITING`, `DL_ERR_OFFLINE`; starts immediately after login. Also applies to “Verify files” that found damage without an account: the entry waits for login instead of re-checking the whole game on every attempt |
| EResult 10, 16, 20, 48, 84 (CM) or transport error | `WAITING`, `DL_ERR_NETWORK` |
| key / appinfo refusal (EResult ≠ 1, others), manifest code 0 | `FAILED`, `DL_ERR_NOT_OWNED`, “Check that the game is on your Steam account.” |
| CDN: 3 consecutive server errors | server disabled for min(12 × base, 60 s); next server |
| Steam CDN: 429/503 with `Retry-After` | server disabled for the given time (≤ 3600 s, WP-C), no retry on it |
| Epic/GOG CDN: 429/503 (O17) | the next mirror at once; `Retry-After` (1–120 s) is waited for only before a retry on the same server |
| all servers disabled | one-time list refresh (CM), then wait ≤ 30 s or `WAITING` |
| manifest: 401/403/404/410 | one request code refresh, then further servers; 3× 404/410 → `FAILED` `DL_ERR_MANIFEST` |
| manifest request code older than 5 min | fetched again before the request |
| manifest corrupted 3× | `FAILED`, `DL_ERR_MANIFEST` |
| `ENOSPC` (plan, session, write) | `PAUSED`, `DL_ERR_SPACE`, “Free up space or choose different storage.” (manual resume) |
| storage device gone / IO error (after a retry of `storage_target_probe`) | `WAITING`, `DL_ERR_STORAGE`; a change in the storage list → immediate retry |
| names incompatible with exFAT/Windows, collisions | `FAILED`, `DL_ERR_PLAN` |
| out of memory | `WAITING`, `DL_ERR_MEMORY` |

Retry interval: `base × 2^(n−1)` (base 5 s, max. 5 min, or longer when the server sent
`Retry-After`). CDN, memory and corruption errors end the entry as `FAILED` after 8 retries;
network, account and storage errors are retried without limit (external conditions). A retried job
starts from appinfo, but the journal ensures that downloaded chunks are not downloaded a second time.

Epic and GOG read `Retry-After` as a number of seconds or a UTC HTTP date. Zero and dates
in the past mean 1 s. A missing or invalid header triggers a 1, 2, 4, 8, or 16 s delay plus
0–255 ms of jitter before the next attempt in the same series. Cancel and pause interrupt
the wait. After the final attempt, a CDN hint extends the queue delay if its current delay
is shorter. The existing attempt limits still apply.

The hint describes the server that sent it, not the next mirror. A 429/503 therefore switches
to another mirror at once (Epic manifest, Epic/GOG chunk bases, GOG dependency and depot
manifest hosts). The wait applies only to the next attempt on the server that refused (a single
base, or the rotation returning to that base). Once every mirror in the round has refused, the
attempt waits until the shortest hint ends. The next GOG depot starts at the host that last answered.

A failed fresh installation (e.g. license refusal) before any data was downloaded removes the empty game folder
only if that folder was created in this run. An installation resumed from the journal after a
restart that ends as `FAILED` keeps the downloaded data: “Retry” reuses it,
“Cancel” or “Uninstall” removes it (verifier fix).

The CDN token (`GetCDNAuthToken`) for 403 responses is not implemented — `steam_depot.h` does not
expose it; 403 is treated as a server error (rotation), and for a manifest — as a code refusal.

### HTTPS connection reuse (O4)

Epic catalog and library workers and Epic/GOG cover workers can send successive GET requests
on the same TLS connection. Each worker keeps up to four connections, one per host and port.
It closes them after 15 s idle or at worker exit. When all slots are in use, it closes
the least recently used connection. Each new connection verifies the certificate chain and hostname.

The transport reads the entire body according to `Content-Length` or to the end of chunked
encoding, including trailers. Limits cover 8 KiB of response headers, 64 header fields, 32 trailer
fields, and the caller's body size limit. Ambiguous framing, unsolicited bytes, and short reads
close the connection. Bytes after a correctly framed response (e.g. a stray CRLF) only close the
socket together with them; the request returns the body it read. After `Connection: close` or a body delimited by socket closure, the next
request opens a new connection. If a reused socket closes before the first byte of a response,
the transport can replay the GET once on a fresh connection.

The internal `DOWNLOADS_VERIFICATION.md` describes the acceptance trials.

## 6. Pause, cancel, restart

Local phases (2026-10-25): “Copying existing data”, “Validating” (before commit),
“Finalizing”, “Verifying files”, “Moving” have byte progress (`phase_done/total`),
their own speed (EMA) and time remaining — the Downloads screen shows the phase, "X of Y", a bar, the speed
and “… left” instead of “unknown”. Pause/cancel works in them within ≤ ~1 s (flag checked
per chunk / ≤ 1 MiB read / file); until it stops, the entry shows “Pausing…” /
“Cancelling…” (`stopping`). Validation resumes from the checkpoint, not from zero.

- **Pausing** a running job: job cancel flag → the fetcher threads abort
  their requests, the session closes with the journal saved; entry `PAUSED`. Resuming downloads only
  the missing chunks. “Resume” pressed before the job has stopped undoes the pause:
  the job stops (journal saved) and immediately returns to the queue instead of ending as
  `PAUSED`. An entry paused by the player at the moment it is being picked to run does not start.
- **Cancelling**: fresh installation → `install_remove` (the whole `steam-<appid>`, including staging);
  update → removal of working copies and journals of unfinished depots
  (`.ps5steam/staging/<depot>-*`, `.ps5steam/journal-<depot>.bin` — layout from
  [INSTALL_STORE.md](INSTALL_STORE.md)) and the record back to the installed manifests
  (`INSTALLED`; depots already committed by this update stay new — the update
  check will show "available"); a cancelled repair → the game remains marked as damaged.
  Wave 4 review: a first installation that never finished (`INSTALL_FLAG_FRESH`)
  is removed even after some depots were committed; after an interrupted commit (state `VERIFYING`
  or a `commit-<depot>` marker) the data is not discarded — the game is marked as damaged.
  A `FAILED` entry can also be cancelled (“Cancel”) or retried (“Retry”, `download_resume`).
  A job picked at the moment the application is closing, or when a Cloud sync of that game has started, does not
  start; lack of memory for a job = `WAITING` with a memory error and backoff (no loop).
  An entry cancelled outside a job (pending/paused) gets a persistent cleanup flag —
  the download thread carries it out (also after a restart).
- **Restart / crash**: the entry comes back as `QUEUED`, `install_recover` + `install_scan` at startup
  and after every change in the storage list (before resuming the session), the journal resumes the session.
- `download_manager_destroy`: pauses the job (journal saved, the entry stays `QUEUED`),
  saves the queue, withdraws network calls, joins threads, restores the 64 cover slots.

## 7. Steam Cloud

- `download_cloud_sync` (UI) computes paths without IO: the game directory from the install table,
  the prefix `APP_PATH_PW_PREFIX` (`/data/prospero-win/prefixes/steam-<appid>`), the state
  `APP_PATH_CLOUD/<appid>` (`<private root>/cloud/<appid>`), and submits a call to the worker
  (2 MiB stack ≥ the 512 KiB required by `steam_cloud`).
- Worker: appinfo (`ufs` rules), `steam_cloud_rpc_native`, for `BEFORE_LAUNCH` and games with Cloud
  `steam_cloud_launch_intent` (number of operations from other devices → `pending_remote`),
  `steam_cloud_check`; `CONFLICT`/`NEEDS_ACCOUNT` → state `DECISION` (plan kept until the decision,
  summary for the conflict dialog), `READY` → `steam_cloud_apply` immediately, others → `DONE`.
  `download_cloud_resolve` → `steam_cloud_resolve` + `apply` on the worker. One sync at a time;
  refused when a queue job for that game is running. The other way round: while a game's
  sync is running, its queue entry waits (e.g. an uninstall does not remove a folder that
  Cloud is currently writing to). A pending conflict decision does not block the queue.
- **HTTP(S) transport** `download_cloud_http_send` (for `SteamCloudHttp.send`): always TLS
  via `steam_transport` (Steam roots; a request with `https=0` goes over HTTPS to the same
  host — decision §10), port 443, one request per connection (`Connection: close`), headers exactly
  as given (CR/LF rejected; `Host`/`Content-Length`/`Connection`/`Transfer-Encoding`
  are added by the transport), `Content-Length` for PUT/POST, body streamed in 64 KiB blocks,
  response: `Content-Length`, `chunked` or until close (only with a valid `close_notify`),
  `response_limit` limit; the body of a ≠ 2xx response is not read (the connection is closed
  anyway), the status goes to the caller, nothing ever goes to `sink` — a large error page does not turn
  the status into a transport error. Deadline 10 s for connecting, 30 s without progress per block. The request copy
  (signed path, headers) is cleared; nothing is logged.

## 8. Queue persistence

The file `downloads.bin` in the state directory (by default `app_paths_private_root()`), through
`private_store` (lock `downloads.lock`, write `.tmp` + `fsync` + read-back check + `rename`):

| Offset | Field |
| --- | --- |
| 0 | `"PS5DLQ1\0"` |
| 8 / 12 / 16 / 20 | version (1 or 2) / header size (32) / entry size (128 or 193) / entry count (≤ 32) |
| 24 / 28 | CRC-32 of entries / CRC-32 of bytes 0..27 |
| entry +0 | appid (u32), op (u8), state (u8), error (u8), hint (u8) |
| entry +8 / +12 / +16 / +24 | storage device (u32) / move destination (u32) / added UTC (u64) / cleanup flag (u8), confirmed version change (u8), 6 B of zeros |
| entry +32 | name (96 B UTF-8, NUL) |
| entry +128 | version 2 only, Steam branch (65 B, NUL, empty for public) |

No account data, keys, codes or paths. A corrupted file → empty queue, `persist_error =
EBADMSG`, overwritten on the next save. A newer version → `ENOTSUP`, the file is never
overwritten (the queue works in memory only). Saves are performed exclusively by the download thread
(after every change); a save error sets `persist_error` and retries after 5 s (`DL_SAVE_RETRY_MS`;
no busy loop and no flood of 4213 events); shutdown always tries to save one last time.
When the queue is full on add, the oldest finished entry is removed, but never one
that is waiting for cleanup after cancellation.

Display name: valid UTF-8 only (overlong forms, surrogates, code points above
U+10FFFF, C0/C1 control characters replaced with `?`), truncated on a character boundary.

## 9. Memory

| Item | Size |
| --- | --- |
| `DownloadManager` (queue, table of 512 installations, 2 storage lists) | 39,344 B |
| `Job` (+ `SteamAppInstallInfo` 30,952 B, depots 536 B each) | 6,728 B |
| chunk buffers | ≤ `DOWNLOAD_BUFFER_BUDGET` (16–64 MiB depending on the budget; typically 17 download buffers + 9 output buffers ≈ 26 MiB for 1 MiB chunks) |
| manifest + plan | per [STEAM_DEPOTS.md](STEAM_DEPOTS.md) §5 / [INSTALL_STORE.md](INSTALL_STORE.md) (≈ 56 B/file + 40 B/chunk; plan ≈ 9 B/file + 4 B/chunk) |
| manifest being downloaded | ≤ min(64 MiB `STEAM_MANIFEST_MAX_BYTES`, memory headroom) |
| Cloud HTTP | 16 KiB headers + 64 KiB buffer per request |

Everything goes through `memory_budget`; after `download_manager_destroy` the counter returns to the state from before
creation (tests: 0). Depot keys and manifest codes are cleared after use.

## 10. Decisions made independently

1. The new worker "modes" are implemented as generic native calls (`NetworkNativeCall`
   with a function run on the worker) instead of mode numbers: the single-slot UI job queue
   stays untouched, and the typed CM operations (appinfo, depot ownership, key, manifest code,
   CDN servers, ticket, Cloud) are functions in `download_manager.c`.
2. Lack of space (`ENOSPC`) ends as `PAUSED` with a hint, not `FAILED` — the player frees
   space and resumes.
3. Cancelling an update leaves the depots already committed by that update at the new version
   (no rollback of files); the record returns to `INSTALLED`, the check will show an available update.
4. Cleanup of a cancelled update removes working files according to the documented
   `install_store` layout (there is no API function to abandon a session).
5. Cloud HTTP always over TLS (even when Steam gives `https=0`); Steam hosts support HTTPS —
   to be confirmed on the console (trial list).
6. The 60 GiB reserve for `/data` (Playden measurement from `app_paths.h`) is added to the space check only
   in the native build.
7. Progress is published every ≥ 250 ms; the `download.progress` event every 5 % or on a phase change.
8. `download_query_size` asynchronously on the worker (the UI does not wait for an ongoing download);
   update checks between jobs in the download thread (requires reading records from disk),
   automatically for all installed games after every login.

## 11. Diagnostics (existing events only)

Never: appid, names, paths, hosts, keys, codes, tokens.

| Event | `result` | `error` |
| --- | --- | --- |
| `download.state` | `op×100 + state` (101…506) | `DownloadError` |
| `download.state` | 4211 recovery after startup/hot-plug | number of operations |
| `download.state` | 4212 queue loaded | number of entries or −errno |
| `download.state` | 4213 queue save failed | errno |
| `download.state` | 4216 “Verify files” finished | damaged chunks + missing files |
| `download.state` | 4217 cleanup after cancellation | 1 installation removed, 2 version restored, 3 repair → damaged, 4 interrupted commit → damaged |
| `download.state` | 4218 update check (until 1.4.1; replaced by 4274 from 1.4.2) | `DL_UPDATE_*` |
| `download.state` | 4274 game update check (from 1.4.2, [GAME_UPDATES.md](GAME_UPDATES.md)) | `DL_UPDATE_*` |
| `download.state` | 4275 update available, size estimate unavailable | 0 |
| `download.state` | 4276 update or download server state not saved (retried later) | 0 |
| `download.state` | 4220 `forget_account` hook after logout / account change | number of game folders |
| `download.state` | 4223 Cloud decision discarded (game being moved/uninstalled) | 0 |
| `download.state` | 4225 depots skipped without a license (package filter + key refusals) | count |
| `depot.failed` | 4225 key refusal for a non-base depot (skipped, not a job error) | EResult |
| `depot.failed` | 4227 manifest request code refused before the plan (then as a key refusal: 4225/4226) | EResult |
| `depot.failed` | 4226 key refusal for a base depot with confirmed game ownership (another depot of the game has a key or is installed; skipped, e.g. DiRT Rally 310563) | EResult |
| `download.progress` | per mille of downloaded bytes | KiB/s (EMA) |
| `depot.stage` | 30 depot plan | chunks to download |
| `depot.stage` | 31 CDN server list | number of servers |
| `depot.stage` | 32 depot committed | files written |
| `depot.stage` | 70 first 429 or 503 response for an Epic/GOG chunk (once per status per package) | HTTP status |
| `depot.stage` | 4277 download server test completed (from 1.4.2) | number of samples |
| `depot.failed` | 4201 CDN transport of a chunk | `STEAM_IO_*` |
| `depot.failed` | 4203 HTTP status ≠ 2xx | status |
| `depot.failed` | 4204 corrupted chunk (decryption/decompression/checksum) | `STEAM_IO_*` |
| `depot.failed` | 4205 manifest (transport/parsing) | `STEAM_IO_*` |
| `depot.failed` | 4206 plan rejected / 3 verification rounds | `INSTALL_PLAN_*` / 0 |
| `depot.failed` | 4207 install store error / out of space | errno |
| `depot.failed` | 4208 server disabled | seconds |
| `depot.failed` | 4209 CM request | EResult > 1 or `STEAM_IO_*` / 1 (offline) |
| `depot.failed` | 4214 `prepare_game` hook refused | operation |
| `depot.failed` | 4215 no depots to install | count (≤ 0) |
| `depot.failed` | 4278 a measured download server failed, its rating invalidated (from 1.4.2) | 0 |
| `depot.failed` | 4219 appinfo for game launch (`download_app_info`) failed | EResult > 1 or 0 |
| `depot.failed` | 4224 game DLC list (`download_app_dlc`) failed | 0 |

Events 4201/4203/4204 are limited to 64 per job (limit of 16,384 events per run).
Wave 1 modules emit their own codes (`depot.stage` 1–8 and 20, `install.*`, `storage.target`,
`cloud.*`). Codes 4202 and 4210 from [STEAM_CDN.md](STEAM_CDN.md) are not used.

## 12. Known gaps

- No CDN token for 403, password-protected branches, `encryptedmanifests` or `FreeToDownload` (the containing
  application is always `depotfromapp`).
- The same chunk occurring multiple times in a depot is downloaded for each occurrence
  (an `install_store` limitation).
- ~~The local copy and validation phases do not report progress~~ — since 2026-10-25 they do (§6).
- Results already processed in the pipeline at the moment of pausing are discarded (≤ 13 chunks downloaded
  again after resuming).
- One job at a time (no parallel downloads of different games).
- No automatic download of updates (only the "available" flag; the UI enqueues).
- Host tests replace `steam_depot.c` and `steam_cloud.c` with fakes (they are tested separately
  by WP-B/WP-G); the depot selector in the fake mirrors the `steam_depot_select` contract.
- (verifier) `download_query_size`: a failed query (offline, no license, no depots)
  is not visible — `size_known` simply stays 0. Wave 4: the UI shows “Size unknown” after
  `UI_SIZE_TIMEOUT_MS` (20 s) without a response (`UiGameDetail.size_unknown`).
- ~~A Cloud conflict decision remembers the paths from the time of the check~~ — wave 4: the decision is discarded
  at the start of that game's move/uninstall (§3, `download.state 4223`).
- Changing the game language downloads nothing by itself: the game gets the "update available" state after the next
  check and the new depots only after “Update”.
 That update removes the old language's depots.
- (verifier) The network worker clears the cancel flag before a native call; `network_cancel`
  pressed exactly when a UI job is waiting in the queue behind a native call may be
  lost (a running job is cancelled correctly). A very narrow window, left as is.
- (verifier) All CM calls go through a single worker: a long Cloud sync
  pauses update checks and the CM stages of downloading during that time (chunk download
  from the CDN continues).

## 13. Integration (changes in other modules' files)

Described in the WP-D final report and in DOWNLOADS_VERIFICATION.md §4.

## 14. Night 2026-11-15: L2 (DLC, one spelling, steamapps path)

Description: [STEAM_INSTALL_L2.md](STEAM_INSTALL_L2.md). For the queue: `download_set_dlc` queues an update job (DLC turned off
leave the depot selection, the plan removes their files; paths of other depots stay, `install_plan_keep`; an overlay of an earlier
depot's file → "Verify files" after the job), `download_query_dlc`/`download_dlc_status` give the DLC list with sizes,
`download_set_steam_path` switches the steamapps path; the choices live in `.ps5steam/options.bin`, written by the download thread
(`apply_options`). A new manifest gets one folder spelling (`install_manifest_spell`); the cover cache shrinks before a large
manifest. New codes: `download.state 4270/4271/4273`, `depot.failed 4270/4272`.
