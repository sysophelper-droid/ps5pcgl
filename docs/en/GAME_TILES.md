# Game tiles: removal and detection

[Polska wersja](../GAME_TILES.md)

Item from `docs/BACKLOG.md` “Game tiles: removal and detection” („Kafelki gier: usuwanie i wykrywanie”) (2026-10-27). State: **implemented on the host
2026-10-28** (`src/psfwd_tile.c`, tests `tests/test_psfwd_tile_removal.py`), hooking up to the UI and `game_launch` — separately,
PS5 trials — not performed. Tile format and creation: `docs/GAME_LAUNCH.md` §5.

## 1. Why removed tiles came back

A game tile is a folder `/data/homebrew/PPSA992xx–998xx` (psfwd) registered by ShadowMountPlus (SMP). Every ~15 s SMP
scans `/data/homebrew` (skipping names starting with a dot) and reinstalls **every** folder with `sce_sys/param.json` whose
title is not in `app.db` (`sm_scan.c`: `handle_existing_directory_candidate` → registration;
after a successful installation SMP resets the attempt counter, so nothing blocks it). Deleting a tile in the PS5 menu removes only the
`app.db` row and the system metadata — the folder remains, so the next scan (or a console restart and SMP start) brings the tile back.

The application itself creates a tile automatically only with the option “Game tile after install” („Kafelek gry po instalacji”) — for installations completed
while it is running (also after a game update through the queue). Until now nothing remembered that the user does not want the tile.

Conclusion: a tile can be removed permanently only from the application — by deleting the **folder**, then the registration in SMP — and remembering
the user's decision outside `/data/homebrew`.

## 2. API (`src/psfwd_tile.h`)

| Function | Behaviour |
|---|---|
| `psfwd_tile_status(appid, smp, &st)` | Detection: `st.state` = `PSFWD_TILE_NONE` (no folder), `READY` (folder + SMP: installed, it is on the home screen), `PENDING` (submitted, waiting for a scan/installation), `UNREGISTERED` (folder, SMP does not know it — will add it on a scan), `UNKNOWN` (folder, SMP does not respond or `smp = NULL`), `COLLISION` (ID taken by another application/path), `LEFTOVER` (no folder, but SMP still registers an ID that we removed). Additionally `st.smp` (`SMP_*`), `st.user_removed` (1/0, -1 list unreadable), `st.title_id`. Read-only: SMP receives only `POST /api/v1/games`. Worker thread (up to 5 s for SMP). |
| `psfwd_tile_remove_user(appid, smp, &report)` | “Remove tile” („Usuń kafelek”): first the opt-out is written (with the tile ID), then `psfwd_tile_remove` (folder moved to `.removing-<ID>` and deleted, `manual/remove`, `games/uninstall`). When the folder is already gone but SMP still registers the saved ID — it repeats only the SMP cleanup, **only** if nothing lies under `/data/homebrew/<ID>` (it never unregisters a foreign application that has taken over the ID). Idempotent: 0 removed/cleaned up, 1 nothing to remove, -1 `errno` (e.g. the opt-out cannot be written — then it removes nothing). It does not touch game files or other tiles. |
| `psfwd_tile_optout_get(appid, id)` / `psfwd_tile_optout_set(appid, removed, id)` | Opt-out list `<private root>/tiles-optout.lst` (`/data/ps5pcgamelauncher/tiles-optout.lst`): header `ps5pcgl-tile-optout/1`, lines `<game id> <tile ID or ->`, limit `PSFWD_OPTOUT_LIMIT` = 20 000, atomic write (temporary file + `fsync` + `rename`, mode 0600). The game id is the full one (with the provider in the top bits) — ready for other providers' tiles. Invalid lines are skipped; a foreign header → `get` = -1 (`EBADMSG`), `set` replaces the file. |
| `PsfwdTileSpec.user_request` | 1 = the user chose “Create tile” („Utwórz kafelek”) (after success the opt-out is deleted), 0 (default after `memset`) = automatic: with an opt-out or an unreadable list `psfwd_tile_create/install` return -1 `ECANCELED` and neither create anything nor send anything to SMP. |
| `psfwd_tile_remove(appid, smp, &report)` | Unchanged (removal when a game is uninstalled): neither sets nor deletes the opt-out. |

The list is not a secret (the same ids as `profiles.lst`), but it does not go to the logs; diagnostics contain only codes.

### Hook-up (outside the module; description for `game_launch.c` / `ui_bridge*.c`)

- `game_launch_tile(...)`: pass whether it is a user request (`spec.user_request`); the action “Create tile” = 1, the queue
  “Game tile after install” = 0. On `ECANCELED` from the automatic path — no message (silently skipped).
- New: `game_launch_tile_remove(ops, appid, &report)` → under `game_lock` `psfwd_tile_remove_user` with `smp_client_init`
  (requires the `/data` root, otherwise `EACCES`); `game_launch_tile_status(ops, appid, &status)` → `psfwd_tile_status`
  (the “ui-io” thread, not the drawing thread).
- Game details: the row “Tile on the Home screen: …” („Kafelek na ekranie głównym: …”) and the action “Remove tile” (when the state ≠ `NONE`) next to “Create tile”.

Proposed UI texts:

| State / result | Text |
|---|---|
| `READY` | “Tile: on the Home screen” („Kafelek: na ekranie głównym”) |
| `PENDING` / `UNREGISTERED` | “Tile: waiting for ShadowMountPlus” („Kafelek: czeka na ShadowMountPlus”) |
| `UNKNOWN` | “Tile: installed (ShadowMountPlus not responding)” („Kafelek: zainstalowany (ShadowMountPlus nie odpowiada)”) |
| `COLLISION` | “Tile: ID conflict with another app” („Kafelek: konflikt ID z inną aplikacją”) |
| `LEFTOVER` | “Tile: removed, registration left to clean up — select “Remove tile…” again” („Kafelek: usunięty, rejestracja do wyczyszczenia — wybierz „Usuń kafelek” ponownie”) |
| `NONE` + `user_removed` | “Tile: removed by you (it will not be created automatically)” („Kafelek: usunięty przez Ciebie (nie będzie tworzony automatycznie)”) |
| removal 0 / 1 / -1 | “Tile removed.” („Usunięto kafelek.”) / “The tile was already removed.” („Kafelek był już usunięty.”) / “Could not remove the tile.” („Nie udało się usunąć kafelka.”) |

## 3. Diagnostics

| Event | Code | `error` |
|---|---|---|
| `runtime.stage` | 711 tile removed | SMP stage (`SMP_STAGE_*`; 8 = done) |
| `runtime.stage` | 714 automatic creation skipped | 0 user opt-out, otherwise `errno` of reading the list |
| `runtime.stage` | 715 opt-out list: invalid lines skipped | count (≤ 1000) |
| `runtime.failed` | 714 writing/reading the opt-out list | `errno` |
| `runtime.failed` | 715 opt-out list damaged and replaced | `EBADMSG` |

## 4. Host tests (`tests/test_psfwd_tile_removal.py`)

A fake SMP reproduces the scanner (installs every folder with `param.json` not in `app.db`), `manual/add`, `manual/remove`,
`games/uninstall` (tombstone row) and removal from the PS5 menu.

| Test | Checks |
|---|---|
| `test_optout_list_format_and_limits` | file format, mode 0600, replacing an entry, clearing, rejecting bad IDs, skipping invalid lines, damaged file (`EBADMSG`, then replaced), no temporary files |
| `test_automatic_creation_respects_the_user_removal` | automatic → `ECANCELED`, zero folders and zero SMP traffic; a damaged list also blocks; “Create tile” creates and deletes only its own opt-out; afterwards the automatic path may replace the tile |
| `test_status_reports_folder_and_registration` | `NONE`/`UNKNOWN` (without SMP and when SMP is silent)/`UNREGISTERED`/`PENDING`/`READY`/`COLLISION`; detection sends nothing except `games` |
| `test_user_removal_stops_the_rescan_from_bringing_it_back` | reproduction of the bug (removal in the menu → scan restores it), then “Remove tile”: folder, `manual/remove`, `games/uninstall`, other tiles, a foreign folder and game files untouched, the scan no longer restores it, a repeated removal = 1 without SMP changes, automatic path blocked |
| `test_leftover_registration_is_cleaned_by_a_second_removal` | SMP unavailable during removal → `LEFTOVER` → a second “Remove tile” cleans up the registration; an ID taken over by another application is not unregistered |
| `test_user_removal_refused_when_the_choice_cannot_be_saved` | the opt-out cannot be written → nothing removed; then idempotence |
| `test_game_uninstall_removal_keeps_the_opt_out_untouched` | `psfwd_tile_remove` (game uninstall) does not change the list |

Result 2026-10-28: `tests.test_psfwd_tile_removal` 7/7, `tests.test_psfwd_tile` 10/10, `tests.test_smp_client` 4/4,
`test_game_launch` (tile tests) 2/2.

## 5. PS5 trial (after hooking up the UI)

Preparation: application with “Remove tile” hooked up, SMP running, a Steam game installed. Log collection with `make capture`.
Before and after each step you can check over FTP (2121): `ls /data/homebrew` and `cat /data/ps5pcgamelauncher/tiles-optout.lst`.

1. “Create tile” for game A → after ≤ 15 s the tile is on the home screen; details: “Tile: on the Home screen”.
2. Reproducing the cause (optional): delete tile A in the PS5 menu → after ~15–30 s it comes back (the folder remained). Game details during
   this time: “waiting for ShadowMountPlus” („czeka na ShadowMountPlus”) or “on the Home screen” („na ekranie głównym”).
3. “Remove tile” for A → the message “Tile removed.”; no tile on the home screen after a refresh (exit to Home);
   in `/data/homebrew` no folder A (nor `.removing-…`), other tiles and `PPSA99587`/`PPSA99995` are present; the opt-out list has the line
   `<appid A> PPSA992xx`; diagnostics `runtime.stage 711` with `error 8`.
4. Wait ≥ 1 min (several SMP scans) → tile A does not come back. Details: “removed by you” („usunięty przez Ciebie”).
5. **Restart the console**, run the jailbreak and SMP, wait ≥ 1 min → tile A still does not come back; game A starts
   from the application's library.
6. With the option “Game tile after install” on: install/update game A → the tile is **not** created (`runtime.stage 714`).
7. “Create tile” again for A → the tile returns, line A disappears from the opt-out list; the tile starts the game.
8. “Remove tile” twice in a row → the second time “The tile was already removed.”, nothing else changes.
9. (If it can be forced) SMP stopped at the moment of removal → the folder disappears, details: “registration left to clean up” („rejestracja do wyczyszczenia”);
   after starting SMP, another “Remove tile” → state “removed by you”, no dead tile in the PS5 menu.

## 6. Building the forwarder template

`/usr/bin/python3 scripts/native_app.py forwarder` checks the SHA-256 digests of the sources and numbered
patches in `third_party/ps5-forwarder-format/UPSTREAM.json`. It builds `launcher.elf` and embeds it in
the native `eboot.bin`. Outputs go to `build/forwarder/template/` and hashes to `build/forwarder/manifest.json`.
The app build packages these files under `psfwd/` and compiles the verifier with the hashes of that template.

The launcher and tile use `127.0.0.1:10197`. Code `0x80940010` means the launch is queued, so the launcher
finishes handling the request and the tile closes. Launch return codes go to `/data/ps5pcgamelauncher/forwarder-launcher.log`.
