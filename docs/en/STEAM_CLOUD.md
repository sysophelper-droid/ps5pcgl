# Steam Cloud synchronization — task 53

[Polska wersja](../STEAM_CLOUD.md)

The module `src/steam_cloud.{c,h}` synchronizes the saves of one game between the console
(game folder + prospero-win Wine prefix) and the Steam Cloud of the logged-in account.
Download before launch and upload after the game ends, conflict detection
with a user decision, a backup of both sides before every replacement, manual mode
(the same calls from the game details page). **Timestamps never decide.**

Sources: research/STEAM_CLOUD_STEAMSTUB_GBE.md §1–2,
research/DESIGN_E_G.md (WP-G). Field numbers: SteamDatabase/Protobufs
`steammessages_cloud.steamclient.proto` (facts). Algorithm design (three-way merge,
first-overwrite protection, copies of both sides, abort on a change-number change,
prefix root table) after playden-ps5 `cloud_sync`/`cloud_mapping` (GPL-3.0); the C code is our own.

## Transport

- **CM:** only `Cloud.<Method>#1` service methods via EMsg 151 (response 147),
  injected through `SteamCloudRpc`. The adapter `steam_cloud_rpc_cm(SteamCM*)` /
  `steam_cloud_rpc_native(SteamNative*)` calls `steam_cm_request(cm,151,…,20 s)`;
  `forget` = `steam_cm_forget_reply` (clears signed tickets). No UFS messages.
  Used: `GetAppFileChangelist` (always the full list, a "delta" response = error),
  `ClientFileDownload`, `BeginAppUploadBatch`, `ClientBeginFileUpload`,
  `ClientCommitFileUpload`, `ClientDeleteFile`, `CompleteAppUploadBatchBlocking`,
  optionally `SignalAppLaunchIntent` (`steam_cloud_launch_intent`).
- **HTTP for downloads/uploads:** injected `SteamCloudHttp.send` (streaming: request
  body via `body(offset,…)`, response via `sink`). Host `[A-Za-z0-9.-]`,
  path starting with `/` without spaces/control characters, headers without CR/LF (≤ 32). Upload
  methods only POST/PUT. `https` as given in the Steam response (integrity comes from the SHA-1
  from CM). **The integrator** plugs in here an HTTP(S) client based on `steam_transport`/`steam_cdn`
  (`download_cloud_http_send`).
- **Framing headers from the ticket:** Steam (S3) tickets contain `Host: <url_host>` (also
  `Content-Length`/`Expect`/`Connection` in upload blocks). The transport writes `Host`,
  `Content-Length` and `Connection: close` itself and rejects a request that supplies them again — therefore
  `steam_cloud` removes a `Host` matching `url_host` (case-insensitive, optional `:port`),
  a `Content-Length` equal to the body length, `Connection` and `Expect` (no 100-continue); a `Host` of another
  server, a different `Content-Length` or `Transfer-Encoding` → `E_PROTOCOL` (ticket rejected).
  Before the fix (build `0e41925d7608`) every download ended with `cloud.failed 6/10`
  (ETS2 227300: 74 files). `ClientFileDownload` sends `realm = 1` (global), like the Steam client.
- URL paths and header values are signed secrets: copied into our own buffers,
  cleared after use, they never reach logs/diagnostics.

## Mapping `ufs` → files

Input: `SteamAppInstallInfo` (`has_cloud`, `cloud_quota`, `cloud_max_files`,
`cloud[]` = `root`, `path`, `pattern`, `recursive`, `os_*`). A rule only for another
platform (`os_other && !os_windows`) is skipped. Placeholders `{64BitSteamID}`
and `{Steam3AccountID}` are expanded with the owner's SteamID.

| Root (case-insensitive) | Local folder |
| --- | --- |
| `gameinstall` | game directory (`game_root`) |
| `WinMyDocuments`, `SteamCloudDocuments` | `prefix/drive_c/users/prospero/Documents` |
| `WinAppDataLocal` / `LocalLow` / `Roaming` | `…/AppData/Local` / `LocalLow` / `Roaming` |
| `WinSavedGames` | `…/Saved Games` |
| `WinProgramData` | `prefix/drive_c/ProgramData` |
| `Root`, `WindowsHome`, `ROOT_MOD` | `prefix/drive_c/users/prospero` |
| `SteamUserData`, `SteamUserBaseStorage`, "bare" names | `prefix/drive_c/Program Files (x86)/Steam/userdata/<Steam3AccountID>/<appid>/remote` (= gbe `local_save_path`, `steamworks_remote_dir`) |
| others (`MacHome`, `Linux*`, …) | unsupported → status `UNSUPPORTED` |

Wine shell folders are read from `prefix/user.reg`
(`User Shell Folders`: `Personal`, `AppData`, `Local AppData`, the Saved Games
and LocalLow GUIDs; values `%USERPROFILE%\…` or `C:\…`), with the table above as a fallback.
Names in the cloud: `%Root%path/file` (canonical spelling of roots, aliases as above)
or a bare name. Comparisons are case-insensitive (ASCII); `%Root%/dir` = `%Root%dir`.
Spelling: a file downloaded to a new location gets the spelling of the cloud name (e.g. hexadecimal
ETS2 profile identifiers in upper case — the console file system is case-sensitive);
an existing local file differing only in case is the same slot and keeps its spelling.
Games that use only the API (`ISteamRemoteStorage`; `ufs` has only `quota`/`maxnumfiles`, e.g. Trine 35700,
ETS2 227300) have only bare names → the gbe `remote` folder (`local_save_path` of the Steamworks layer) 1:1,
with subfolders created in the prefix; `\` in a name = folder separator, the name on upload as in the cloud.
Rejected (never touched, counted as `unmapped`): `..`, `.`, absolute
paths, `:`, `\` after normalization, `%`/`{}` after expansion, control characters,
components ending in a space/dot, unknown roots, files outside the rules.
A cloud file matching two slots or two names for one local file → mapping
error (no changes). A link/folder in place of a save → `UNAVAILABLE`.

## Algorithm

**Check** (`steam_cloud_check`): list from Cloud (duplicates, missing SHA-1/size,
bad prefix index → protocol error) → local scan (≤ 10 000 files, ≤ 512 MiB,
file ≤ 64 MiB, depth ≤ 16, no links) → SHA-1 (mbedTLS) → agreed state
(baseline) → per-file decision (L local, C cloud, B baseline; "equal" = size and SHA-1):

| Situation | Action |
| --- | --- |
| L = C | no change (`reupload_requested` → upload) |
| only C | B = C → **conflict** (deleted here on purpose?), otherwise download |
| only L | B = L → **conflict** (deleted in the cloud?), otherwise upload |
| B = L | download |
| B = C | upload |
| otherwise | **conflict** |
| Cloud "Forgotten", game not installed (for `gameinstall`), link | `UNAVAILABLE` (untouched) |
| PS5Steam paths in the game folder (`.ps5steam/…`, `…/steam_settings/…`) | never scanned or written (Cloud entries with such names are "unmapped") |

**First-overwrite protection:** if this console has never uploaded saves of this game
(`uploaded=0`), and an upload would replace a **different** file in the cloud, all uploads
become conflicts (`first_overwrite`). **Account:** without a baseline for this account,
uploads require confirmation (`NEEDS_ACCOUNT`; `steam_cloud_resolve(...,confirm=1)`).
A check that finds a consistent state refreshes the baseline (when the account is trusted or something matches).

Plan statuses: `NONE` (game without Cloud — no Steam call at all; also a `ufs` section without
a quota, file limit and Windows locations), `UNSUPPORTED`,
`UP_TO_DATE`, `READY`, `CONFLICT`, `NEEDS_ACCOUNT`. The summary (`steam_cloud_plan_summary`)
gives counts, bytes and the newest UTC time of both sides for the conflict dialog; the item list
(`steam_cloud_plan_item`) — names for display only, not for logs.

**Resolution** (`steam_cloud_resolve`): `KEEP_LOCAL` → upload / delete
in the cloud, `KEEP_CLOUD` → download / delete locally — for the whole set.

**Apply** (`steam_cloud_apply`, a single-use plan):

1. List again; a different change number → `E_CHANGED` (nothing changed).
2. Local files to be replaced/deleted must be as they were at the check → otherwise
   `E_LOCAL_CHANGED` (a newer save is never overwritten).
3. Downloads: ticket (`encrypted` → `E_ENCRYPTED`; `is_explicit_delete`/different SHA-1/size →
   `E_CHANGED`), HTTP GET into `work/` (empty file: no HTTP, the SHA-1 of empty content is checked), ZIP (when `file_size ≠ raw_file_size`: first entry,
   stored/deflate streamed through tinfl, CRC-32, no encryption/zip64), SHA-1 and size →
   **copy of the local file** to `backup/<ts>/local/…` → atomic write (temporary file
   `.<name>.ps5steam-tmp` in the target folder, fsync, rename, fsync of the folder) →
   mtime = time from the cloud.
4. Local deletions: copy, then `unlink`.
5. Cloud uploads/deletions: SHA-1 of the files again, **copy of the cloud version** to
   `backup/<ts>/cloud/…`, `BeginAppUploadBatch` (`machine_name=PS5Steam`, `client_id`
   from `client-id.txt`; `app_change_number` ≠ 0 and ≠ plan+1 → close the batch with an error,
   `E_CHANGED`), per file: `ClientBeginFileUpload` (`can_encrypt=0`, no compression;
   `encrypt_file=1` → `E_ENCRYPTED`), HTTP blocks (file windows read from disk or
   `explicit_body_data`; **each block: 3 attempts (pauses 0.5 s and 1 s) on statuses 408, 425, 429, 5xx and protocol errors,
   5 attempts (pauses 1, 2, 4, 8 s) on a network failure — DNS, connection/IO, timeout** (since 2026-10-25, section "DNS
   failure after a session"); cancellation ends any pause; cancellation, memory and certificate errors are not retried; other 4xx are final; a PUT/POST
   to a signed address with the same bytes is idempotent, so a block whose response was lost is retried too), `ClientCommitFileUpload` (honest `transfer_succeeded`;
   `file_committed` must be 1), then `ClientDeleteFile`, finally
   `CompleteAppUploadBatchBlocking(1)`. Every error (including cancellation) closes the batch
   with `eresult=2`; a commit with `transfer_succeeded=false` is sent also after a cancellation in the middle of a file.
6. List again → new baseline = files identical byte for byte on both sides;
   `uploaded=1` after the first upload. A failed apply **does not change** the baseline.

Backups: the newest **5** folders `backup/<unix-ts>[-k]` (always newer than
the existing ones, even within the same second).

## State files (`state_root`, e.g. `<private_root>/cloud/<appid>/`, 0700, outside the installation)

| File | Contents |
| --- | --- |
| `baseline.txt` | `version=1`, `account=<SHA-256("steam:<SteamID64>") hex>`, `change=`, `uploaded=0/1`, lines `sha1hex<TAB>size<TAB>name` |
| `client-id.txt` | random non-zero u64 (`np_random`) |
| `cloud.lock` | `flock` — a second sync of this game → `E_BUSY` |
| `backup/<ts>/{local,cloud}/{game,prefix}/…` | backups (user data, not for logs) |
| `work/` | temporary download files, removed after every apply |

A corrupt/foreign baseline = no baseline (uploads require account confirmation).

## Error codes (`steam_cloud_failure_message` — in Polish)

1 argument, 2 CM transport, 3 Steam refusal (EResult in `outcome.eresult`), 4 protocol,
5 missing prefix/folder, 6 too large, 7 local IO, 8 the cloud changed, 9 the local file
changed, 10 HTTP download, 11 corrupt file, 12 HTTP upload, 13 no confirmation of
commit/batch, 14 encrypted, 15 decision required, 16 account confirmation required,
17 another account, 18 backup, 19 state, 20 cancelled, 21 busy, 22 mapping,
23 plan out of date/used up. Functions return 0 or `STEAM_IO_*`.

## Diagnostics (`cloud.stage` / `cloud.failed`, numbers only)

| `result` | `cloud.stage` (`error`) | `cloud.failed` (`error`) |
| --- | --- | --- |
| 1 | check start (0) | check failed (error code) |
| 2 | list fetched (number of files in the cloud) | — |
| 3 | local scan (number of files) | — |
| 4 | plan ready (status) | — |
| 5 | apply start (0) | apply rejected before IO (code) |
| 6 | local changes (downloads+deletions) | error at the download stage (code) |
| 7 | cloud changes (uploads+deletions) | error at the upload stage (code) |
| 8 | baseline saved (number of entries) | final list/baseline error (code) |
| 9 | launch intent (number of operations) | intent error (code) |
| 10 | — | Steam refused (EResult) |
| 11 | — | failed upload block attempt: HTTP status or `STEAM_IO_*` code (negative); up to 3 events per block (5 on a network failure) |
| 12 | — | download of a cloud file retried after a network failure before the first byte (`STEAM_IO_*`); up to 4 events per file |
| 13 | — | the list of pending saves (`cloud-pending.bin`) failed to save (`errno`) |

## Upload interrupted once (console, 2026-10-25, build `330982517608`)

Trine 4 after a session: `cloud.stage 1, 2 (0 in the cloud), 3 (3 local), 4 (plan 5), 5`, then `cloud.failed 7/12`
(`E_UPLOAD`: an HTTP upload block did not return 2xx); the next launch: 2 files already in the cloud, `stage 7` (1 upload),
`stage 8` (baseline 3). The first two files went through, the third failed once, and a single failed attempt abandoned the whole batch.
Fixes:

- `steam_cloud.c`: bounded block retry (above) and the `cloud.failed 11` diagnostic (status/code of every failed attempt —
  the next error will show the cause without secrets).
- `download_cloud_http_send` (`download_manager.c`): interim 1xx headers (`100 Continue`, `103 Early Hints`, up to 8) are
  skipped instead of failing the request with a protocol error; `101` → error; an upload response (without `sink`) ends at the
  status — the body is not read, so a 2xx without a length terminated by a connection reset (without `close_notify`) is no longer
  a transport error.

Tests: `tests/test_steam_cloud.py::test_transient_upload_block_failures_are_retried` (500, lost response and transport
error → success; 403 without retry), `test_upload_http_fault_commits_failure_honestly` (3× 500 → `E_UPLOAD`,
honest commit, 3 events `11/500`), `tests/test_download_manager.py::test_cloud_upload_reply_variants_are_not_transport_failures`.

## DNS failure after a session and pending save (console, 2026-10-25)

Car Mechanic Simulator 2021 after a session: `cloud.failed 11/-4` (`STEAM_IO_DNS`) three times within ≈ 2 s, then `cloud.failed 7/12`
(`E_UPLOAD`) — three short attempts did not outlast a transient resolver failure right after the application came back, and a failed upload
after a session was lost (the next launch of the game downloaded older saves from the cloud — protected only by the conflict). Changes:

- `net_platform.c` (np_lookup): DNS query cache and retries (change by the lead).
- `steam_cloud.c`: a retry policy depending on the kind of error — a network failure (DNS, connection/IO, timeout) gets **5 attempts
  with pauses of 1, 2, 4, 8 s** (≈ 15 s), HTTP responses 408/425/429/5xx and protocol errors as before 3 attempts (0.5 s, 1 s),
  4xx without retry; cancellation ends the pauses. A download of a cloud file (GET) broken by the network before the first byte
  is also retried with the same policy into a fresh `download.part` file (`cloud.failed 12`).
- **Pending save** (`download_manager.c`, `<private directory>/cloud-pending.bin`, PrivateStore 0600): lines
  `<appid> <16 hex FNV-1a 64 of the SteamID>` — no names and no SteamID. A game is added to the list when the bridge receives the session result (worker,
  before it tries to upload; account not yet known = 0, "any") and when an `AFTER_SESSION` sync starts; it is removed from it
  only after a sync of this game that was applied or had nothing to do (also `BEFORE_LAUNCH` — the plan before
  the next launch uploads what the previous session left). A failed one stays. `download_cloud_pending` (UI thread) returns
  the pending games for the logged-in account.
- Bridge (`ui_bridge.c`, `pending_poll`): after the application starts and logs in, each pending game gets one
  `AFTER_SESSION` sync per application run, one at a time, every ≥ 5 s, only when nothing else is using Steam Cloud and no
  launch or session result upload is in progress; a game with sync disabled in its profile is skipped. Game details show
  “Steam Cloud: **Upload pending**” and the line “A cloud save is waiting to be uploaded.”; the session result screen after an error:
  “The cloud upload is pending — it will be retried at the next app start.”.

Tests: `tests/test_steam_cloud.py::test_network_failures_are_retried_longer_and_cancel_stops_them`,
`::test_download_http_faults_leave_local_file_intact` (broken connection → retried download),
`tests/test_download_manager.py::test_failed_upload_after_a_session_stays_pending_across_restarts_until_a_sync_applies`,
`tests/test_ui_bridge.py::test_cloud_switch_off_skips_both_syncs_and_pending_uploads_are_retried_at_start`.

## Sync disabled in the game profile (2026-10-25)

Game profile → **Cloud sync: On** („Synchronizacja z chmurą: Włączona”) (default) / **Off** (`GameProfile.cloud_off`, record v4 —
see [GAME_PROFILES.md](GAME_PROFILES.md)). Off: the launch skips the download before start (step “Steam Cloud:
downloading saves — off in game profile”), and returning from the game does not upload saves (result screen: “Steam Cloud: uploading
saves — off in game profile”, “The saves stayed only on the console (“Game profile > Cloud sync”).”); the game is not added to the list of pending saves.
The bridge reads the switch from the saved profile on its own thread (after checking the game and when receiving the session result), so
the state after the editor saves decides. Manual sync from game details (“Steam Cloud”) still
 works — it is an explicit player decision.

## Requirements and integration

- Call on a thread that owns the CM session (the network worker), with ≥ 512 KiB of stack
  (scan recursion up to 16 levels, 1 KiB path buffers).
- Game launch order: prefix ready (WP-F) → `steamworks_apply` → `check` →
  (conflict/account: UI, WP-J) → `apply` → start; after exit: `check` → `apply`.
- Memory: plan ≈ 60 KiB + ~200 B per file; 64 KiB buffers; downloads/uploads streamed
  (never a whole file in RAM).
- The module is named `steam_*` (mbedTLS) — excluded from the non-interactive payload.


## Offline cloud at game launch (2026-10-26)

A pre-game sync that cannot start (`ENOTCONN`: no account/connection) or ends with a
transport / "not ready" error (`STEAM_CLOUD_E_TRANSPORT`, `STEAM_CLOUD_E_NOT_READY` → `UiCloud.offline`) does not stop the launch:
the step is skipped, a note appears on the launch screen; the post-session upload goes onto the pending list and is retried later.


## Folders differing in case (2026-10-26, build `52980392cf73`)

ETS2 on the console: an earlier sync left `profiles/626b…/config.cfg`, a later one downloaded the rest of the profile under
the cloud spelling `profiles/626B…/` — the console file system is case-sensitive, so two folders were created, and the game
(through Wine) saw a profile without `profile.sii` ("Failed to load profile"). Since this version a new file from the cloud goes into
the **existing** folder with the same name regardless of case (`fold_dirs`, as in Windows). The test
`test_new_save_joins_an_existing_folder_spelled_in_another_case` runs on a "Case-sensitive APFS" image (the Mac disk
is case-insensitive, so earlier tests did not detect this). The user's existing split was fixed
manually (the `config.cfg` file moved with SHA-1 verification matching the cloud, the old folder removed).

## Night 2026-11-15: save folders before the start (L2)

`steam_cloud_prepare_folders` creates the folders of the (Windows) `ufs` rules and gbe's `remote` in the prefix (0777, existing
spelling, a file on the way = rule skipped) before every start of a Steam game, also with sync off; `cloud.stage 13` (count) /
`cloud.failed 13` (errno). Description: [STEAM_INSTALL_L2.md](STEAM_INSTALL_L2.md) §4.

## Manual sync results during game launch (1.4.6)

Steam, Epic and GOG share a single Cloud status slot. The UI bridge reads the manual sync result before a retry
or pre-launch sync. The first notice waits for a presented frame or the `UI_NOTICE_MS` timeout
([GPU_RENDERER.md](GPU_RENDERER.md)). After 10 s waiting for a free slot, the player can skip pre-launch sync.
From 1.4.6 this choice only dismisses a sync started by the current launch.
A manual sync keeps its result even when it finishes between the last poll and the player's decision.
