# Game data outside the game folder: “Delete all” and “Clear data of uninstalled games…”

[Polska wersja](../GAME_DATA_CLEANUP.md)

(Polish UI: „Usuń grę i dane” = “Delete all”; „Wyczyść dane odinstalowanych gier…” = “Clear data of uninstalled games…”.)

Status: 2026-10-29, **implemented and tested on the host**, awaiting a PS5 trial (P1–P5 below). Owner's request: after
deleting a game, too many profiles and prefixes remain — an option to delete everything when deleting a game (local, Steam, Epic,
GOG) and a cleanup in Settings that frees space left behind by games already uninstalled.

## 1. What the player sees

- **“Uninstall…”** („Odinstaluj…”) (Steam, Epic, GOG) and **“Delete game…”** („Usuń grę…”) (local game) now ask with three buttons:
  **“No”** / **“Delete game”** (as before: saves and settings remain) / **“Delete all”** („Usuń grę i dane”). The text below the question:
  - platforms: ““Delete game”: the game files are removed from storage; saves and game settings stay on the console. “Delete
    all”: saves, game settings and the game's Wine prefix are also removed from the PS5 — cloud copies (Steam Cloud / Epic Cloud /
    GOG Cloud) are kept.”
  - local game: ““Delete game”: the game folder is removed from storage; saves and game settings stay on the console. “Delete
    all”: saves, game settings and the game's Wine prefix are also removed from the PS5.”
  The left/right (and up/down) arrows move between the three buttons without wrapping.
- **Settings → “Clear data of uninstalled games…”** („Wyczyść dane odinstalowanych gier…”; since 1.4.3 the last row of the “Library and downloads” group; earlier before “Storage diagnostics”; only when the download
  manager is running). Cross starts the check and opens the question “Clear data of uninstalled games?”:
  - in progress: “Checking game data on the console…”, the “Clear” button inactive (cross on it: “Another operation is running — try again shortly”);
  - result: “3 games · 5.5 GB” (or “at least 5.5 GB” when the measurement hit the limit; “(the rest in the next cleanup)” when there
    were more than 256 games);
  - nothing: “No data from uninstalled games found.”; error: “The installed games list is still loading — try again shortly.” /
    “Too many installed games to safely tell which are uninstalled.” / “Could not check game data.”;
  - always a warning: “Saves, settings and Wine prefixes of games no longer on the console will be deleted. Games on disconnected
    USB drives also count as uninstalled — connect them before clearing.”
  - “Clear” closes the question; the row shows “Removing… 1/3”, then “Freed 5.5 GB” (or “Freed … · not everything was removed”),
    and the notification “Freed 5.5 GB” / “Not everything was removed · freed …”.
  Row description: “Removes saves, settings and Wine prefixes of games no longer on the console (uninstalled earlier with their
  data kept) from the PS5. …”, in blue a warning about USB drives and “Cloud save copies on the platforms stay.”

## 2. What is deleted (for one game, stem `steam-<appid>`, `epic-<n>`, `gog-<n>`, `local-<n>`)

| Part | Path | Notes |
| --- | --- | --- |
| Wine prefix (saves, settings, registry) | `/data/prospero-win/prefixes/<stem>` | whole directory, recursively |
| prospero-win profile | `/data/prospero-win/profiles/<stem>.profile` + its `profiles.lst` line | the line is removed by `list_drop` |
| Our game profile | `<private root>/profiles/<stem>.bin` (+ `.bin.tmp`, beside it `<stem>.x.bin`, `<stem>.y.bin`, `<stem>.exe.bin`, `<stem>.d.bin`, `<stem>.h.bin` and their `.tmp`) | controls, “Game profile”, last session |
| Cloud state | `<private root>/cloud/<appid>` (Steam), `cloud/<stem>` (Epic, GOG) | baseline, save backups; **must** disappear together with the saves — otherwise the next sync would treat the missing files as a deletion and delete them in the cloud |
| Pending save upload | the game's entry in `cloud-pending.bin` | only with the platform's “Delete all” |

**Never**: the runtime folder (`/data/homebrew/PPSA99995`), prefix templates (`<data>-runtime`), `prospero-win/logs`,
`prospero-win/input` (presets), other `profiles.lst` lines, covers (including manually chosen ones), account sessions, `downloads.bin`,
registries (`local-ids.bin`, `epic-ids.bin`, `gog-ids.bin`), `local-meta.bin`, playtime queues, game folders and anything
with a name that is not a stem.

## 3. Safety rules (as implemented)

1. Paths only from `app_paths_build` for a valid `GAME_ID`; the only code that deletes directories, `game_data_remove_dir`,
   accepts only `<prefixes>/<stem>` or `<cloud>/<stem | AppID>` (parent exactly equal to the root, name parsed
   strictly: `<steam|epic|gog|local>-<digits without a leading zero>` or a decimal AppID 1..2^28−1). Anything else → `EPERM`
   (diagnostics `game.data 4`).
2. The root (`prefixes`, `cloud`) must be a real directory (`lstat`); a root that is a symlink → nothing under it is touched
   (`ENOTDIR`). A file named after a stem in `prefixes` → `ENOTDIR`, it stays. 1.4.5: the same for the roots of files (`profiles` of
   the private root, `profiles` of prospero-win): a root that is a symlink → `ENOTDIR`, and the game's files (the record, its `.tmp`
   copy, `<stem>.x.bin`, `<stem>.y.bin`, `<stem>.exe.bin`, `<stem>.d.bin`, `<stem>.h.bin` and their `.tmp`) are checked and removed relative to the opened root descriptor
   (`fstatat`/`unlinkat`). The scan also finds a game that left only files beside a record (counted in the size).
3. Each directory is opened after `lstat`, and the descriptor is compared (`st_dev`/`st_ino`) — a swap for a symlink in the meantime →
   `ELOOP`. Symlinks inside are deleted themselves, their target **never**; a prefix that is a symlink: only the symlink itself is deleted.
4. Limits: deletion ≤ 2,000,000 entries per game, depth ≤ 32, ≤ 8 directory listing passes; scan ≤ 8192 names per root,
   ≤ 1024 distinct games, ≤ 256 candidates at a time; size measurement ≤ 500,000 entries per scan (beyond that "at least").
5. “Delete all”: the `DL_ENQUEUE_PURGE` marker only in memory (`downloads.bin` with no format change; after an application restart
   it disappears — the rest will be found by the cleanup in Settings). Data disappears **only** after a job that finished successfully: not after
   an error, cancellation or closing the application midway; the call happens on the download thread while the entry is still
   "in progress" (no other job for that game can be in the queue then), and not when the game still has an install record (e.g. on
   another storage device — `game.data 3`). Deletion holds the game launch lock (`game_launch_purge`), so it does not run concurrently
   with launch preparation; during gameplay the console closes the launcher anyway.
6. Cleanup in Settings (separate thread, 512 KiB stack): games are kept that have any install table record (including
   damaged and partial ones), any queue entry other than DONE/CANCELLED, and **any number from `local-ids.bin`** (whether the game is present
   or not — the USB stick may be disconnected; read via `local_registry_numbers` without renaming the file and without writing). Install table
   not ready → refusal (`EAGAIN`), full (512 entries) → refusal (`E2BIG`: a missing game proves nothing), local registry
   unreadable → all `local-*` stay (`game.data 15`). Before deletion the list is **checked again**: only
   games confirmed in the question and still candidates are deleted (one installed/queued in the meantime stays, `game.data 23`).
   A local game deleted with “Delete game” (data kept) still has a number in the registry, so the cleanup will not touch it — the data of such a
   game is deleted only by “Delete all”.

## 4. Diagnostics (`game.data`, INFO; new event, codes 1–23)

No names, AppIDs or paths — codes, numbers, MiB or errno.

| Code | Meaning | Value |
| --- | --- | --- |
| 1 | game data deleted | MiB freed |
| 2 | part of the game data remained | errno of the first failure |
| 3 | “Delete all” skipped: the game still has an install record | 1 |
| 4 | path refused (outside the root, not a stem, not a directory, root is a symlink) | errno |
| 10 | scan: number of candidates (−1 = scan started) | count |
| 11 | scan: size | MiB |
| 12 | scan: limit (1 measurement, 2 number of games, 3 both) | flags |
| 13 | scan failed | errno (`EAGAIN`, `E2BIG`, `ECANCELED`, …) |
| 14 | names skipped (not a stem) | count |
| 15 | local games registry unreadable (all `local-*` stay) | errno |
| 20 | cleanup started | number of games |
| 21 | cleanup finished | MiB freed |
| 22 | games with incomplete deletion | count |
| 23 | games confirmed but kept (installed/queued in the meantime) | count |

## 5. Modules

- `src/game_data.c/.h` (**new**): `game_data_purge`, `game_data_scan`, `game_data_remove_dir` (limits and rules in §3).
- `src/download_manager.c/.h`: `DL_ENQUEUE_PURGE`, `download_enqueue_uninstall_ex`, `download_enqueue_local_ex`,
  `DownloadConfig.purge_game` (in the application `game_launch_purge`), `Entry.purge` (memory only).
- `src/game_launch.c/.h`: `game_launch_purge` / `game_launch_data_purge` (game launch lock, `profiles.lst` line).
- `src/local_games.c/.h`: `local_registry_numbers` (side-effect-free read).
- `src/ui_bridge*.c/.h`, `src/ui_model.h`: `UI_REMOVE_PURGE`, `UI_INTENT_DATA_SCAN/CLEAN`, `UiDataClean`, operations
  `data_scan/data_clean/data_status`, notifications `UI_NOTICE_DATA_CLEANED/FAILED/EMPTY`.
- `src/app_shell.c/.h`, `src/navigation.c`, `src/ui_screens*.c`: three buttons, the Settings row, the question, the “Freed …” toast.

## 6. Host tests (2026-10-29)

- `tests/test_game_data.py` (new, ASan/UBSan): deletion of only that stem (neighbors `steam-2200`, `steam-22.bin`,
  `cloud/2200`, `epic-220` stay), symlinks are not followed, Epic/GOG/local stems, refusals of paths outside the roots / non-stem
  names / a file / a root that is a symlink, candidates (installed games and the local registry kept, junk skipped, total
  size, "at least" with a limit of 10 entries), scan without roots.
- `tests/test_download_manager.py`: “Delete all” after success (exactly one call, entry still RUNNING, data of
  another game stays), nothing without the marker, nothing for a cancelled uninstall and a failed local deletion, local “Delete all”,
  `EINVAL` for bad flags.
- `tests/test_ui_bridge.py`: the `data_clean` scenario (intent value, states, a single notification, refusals) and the console glue
  (`DL_ENQUEUE_PURGE`, thread: kept games, re-check before deletion, refusal when the table is not ready).
- `tests/test_app_shell.py` (scenario 86), `tests/test_ui_screens.py` (views `confirm-uninstall-data`, `settings-data`,
  `confirm-data-clean`, `confirm-data-scanning`; changed `confirm`, `local-delete-confirm`), `tests/test_local_games.py`
  (`local_registry_numbers`).

## 7. PS5 trials (to be carried out)

- **P1** Steam: an installed game after at least one launch (`prefixes/steam-<appid>` exists), “Uninstall…” →
  “Delete all”. After “Done” in Downloads: no `prefixes/steam-<appid>`, `profiles/steam-<appid>.profile`, line
  in `profiles.lst`, `<private>/profiles/steam-<appid>.bin`, `cloud/<appid>`; other games untouched; log `game.data 1`.
- **P2** Local game (USB): “Delete game…” → “Delete all” — the folder disappears from the USB stick, `prefixes/local-<n>` and the profiles
  disappear. A second game: “Delete game” — the data stays (as before).
- **P3** Cancellation: “Delete all” and immediately △ “Cancel” in Downloads (before the job starts) — the game and its data stay.
- **P4** Settings → “Clear data of uninstalled games…” with all storage devices connected: number of games and size
  consistent with the prefixes without a game (compare with a listing of `/data/prospero-win/prefixes` via FTP), “Clear” → progress and “Freed
  X GB”; a re-check → “No data from uninstalled games found.”; installed games and local ones from the registry launch with their saves.
- **P5** Cleanup with a disconnected USB stick holding a Steam game: that game appears in the count (warning in the question) — choose
  “No”, connect the storage device, check again: the game disappears from the candidates. A local game from a disconnected USB stick is
  never a candidate (registry).

## 8. PS5 trials — build `c627fe6c87f9` (2026-10-29)

| Trial | Result | Notes |
| --- | --- | --- |
| P1 (platform: “Delete all”) | ✅ passed | GOG The Ultimate Doom: the question with three buttons is readable (user), data deleted after uninstalling — `game.data 1` = 371 MiB (Wine prefix and the remaining game files); reinstallation and launch work. |
| P4 (cleanup in Settings) | ✅ passed | Scan: 10 games, 3203 MiB (`game.data 10/11`), 2 names skipped as non-stem (`14` = 2); user: the count matches. “Clear”: `game.data 20` = 10, `21` = 3203 MiB, no `22`/`23` (no partial deletions); UI “Freed 3.1 GB”. |
