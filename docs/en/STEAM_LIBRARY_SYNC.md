# Steam library sync in the Steam account window (2026-10-30)

Polish version: [../STEAM_LIBRARY_SYNC.md](../STEAM_LIBRARY_SYNC.md).

## Report

PS5 trial 2026-10-30: "Syncing/refreshing Steam is odd and shows no status. Move it to the Steam account window, the same
as GOG and Epic — there you can at least see the status while it works."

Until now Steam synced only from “Refresh library” („Odśwież bibliotekę”) in the library □ menu (together with Epic, GOG and
local games) or by itself at start. Nothing was visible meanwhile: “Steam account” knew only the session
state, and the stages `steam.stage` 10–13 reached diagnostics only.

## Behaviour

**Steam account** (`NAV_LOGIN`, from “Accounts” or Settings) while the account is signed in (state 3):

- Under the 2×2 buttons (“Sign in again”, “Check status”, “Library”, “Sign out of PS5”) there is a full-width row
  **“Sync library”** („Synchronizuj bibliotekę”; focus 4; ↓ from the lower row, ↑ from the upper row with wrapping;
  ←/→ do nothing on it). ✕ starts the Steam sync (`network_mode` 14) and stays on the screen. While a sync runs or an
  automatic retry waits: the "busy" notice; offline (state 7) there is no row.
- Row value: “In progress…” (row disabled), “Retrying in N s”, “Retry” after a failure,
  empty when done.
- The first description line shows the sync state:
  - while running (spinner next to “Steam session active.”):
    1. “Sync 1/6: connecting to Steam…” (waiting for the CM licence list),
    2. “Sync 2/6: licenses x/y” (PICS packages, batches of 64; progress bar),
    3. “Sync 3/6: app data x/y” (PICS apps, batches of 64; progress bar),
    4. “Sync 4/6: play time…”,
    5. “Sync 5/6: list of owned games…” (`Player.GetOwnedGames`),
    6. “Sync 6/6: saving the library…” (index, `metadata.bin`);
  - automatic retry after a network error: “Retrying sync in N s…” with the error (warning colour) above;
  - result: “Synced: 523 games · 2026-10-29 12:00 UTC”; after a start from the disk
    “Cached on the console · 523 games · synced: …”;
  - failure: “Sync failed — showing the cached library.” (without the
    suffix when there is no library) and the reason from `licenses_failure` (`LIBERR_*`): no connection, timeout,
    certificate, invalid/incomplete reply, rate limit, expired session, console storage, memory. “Retry” = the same row.
- The state is visible whatever started the sync: the row, the □ menu, the first load after sign-in, “Sync
  libraries at start”.

Between steps 5 and 6, the personal library is available while Steam checks [Family games](STEAM_FAMILY.md). If the check fails, the account screen says the list may be out of date. Cached shared rows still need online confirmation when connected.

**Accounts** (`NAV_ACCOUNTS`): while syncing, each account row's value shows “Syncing 3/6…” (Steam) or
“Syncing…” (Epic, GOG), after a failure “Sync failed”; otherwise the account name as before.
The account rows in Settings show the same values.

**Library / Start carousel □ menu**: “Refresh library” → **“Sync libraries…”** („Synchronizuj biblioteki…”).

### Decision: the □ menu

The entry stays, but no longer works silently. It starts the same as before (sync of every signed-in account — Steam,
Epic, GOG — and a rescan of local games, one command for all platforms, `docs/en/LOCAL_GAMES.md`), then opens “Accounts”,
where each account shows its state, and its own window the step, the result and the error. With no account at all (local
games only) it stays in the library. Reasons:

- GOG and Epic have “Sync library” in their windows and are synced from the □ menu as well — Steam now has the
  same; removing the entry would remove the only place to rescan local games and the shortcut for several accounts;
- going to “Steam account” only would be inconsistent for an Epic/GOG account without Steam.

## Implementation

| File | Change |
|---|---|
| `src/steam_native.h`, `src/steam_native_internal.h`, `src/steam_native.c` | `STEAM_SYNC_*`, `SteamSyncProgress`, `steam_native_set_progress`; fields `progress`, `progress_context` in `SteamNative`, `steam_native_progress` (inline) |
| `src/steam_catalog.c` | progress calls in `steam_native_catalog` next to `steam.stage` 10–13 (`steam_catalog_classify` unchanged) |
| `src/provider.h`, `src/provider_steam.c` | optional `ProviderOps.library_progress` |
| `src/network_client.h`, `src/network_client.c`, `src/steam_backend.h` | `NET_SYNC_*`, `NetworkStatus.sync_step` (`sync_fetched`/`sync_total` = licences/apps), `steam_synced_at`, `steam_from_disk` (Steam's catalog part only); `sync_progress` under the lock, only for the current sync (sign-in generation), step 6 before saving |
| `src/ui_model.h`, `src/ui_bridge.c` | `UiSteamSync` (`UI_STEAM_SYNC_*`, `UI_STEAM_STEP_*`), `model_steam_sync` |
| `src/app_shell.h`, `src/app_shell.c` | `APP_LOGIN_SYNC`/`APP_LOGIN_BUTTONS`, `app_shell_steam_sync_row/_ready/_label`, ✕ on the row, the `NAV_LOGIN` button count for `nav_list`, “Sync libraries…” → “Accounts”, account row values |
| `src/navigation.c` | `login_move` (5 buttons), focus 4 returns to 2 when the row disappears |
| `src/ui_screens_system.c` | `steam_sync_error`, `steam_sync_line` (all texts, whole sentences), screen layout with the row and the bar |
| `src/ui_screens.c` | empty library after a failure: “Select “Sync libraries…” in the Options menu” |

Privacy: only the step number and counts (licences, apps, games) and dates reach the model — never AppIDs, PackageIDs,
names or the SteamID. No new diagnostic events (stages remain `steam.stage` 10–13).

Legacy service (Mac): `/v1/playtime` pages set step 3 with the number of entries fetched.

## Tests (host)

| Module | Result | Checks |
|---|---|---|
| `tests.test_steam_catalog` (new case) | `test_progress_steps_and_counts_for_the_steam_account_screen` | step order and counts for 65 packages / 65 apps |
| `tests.test_native_adapter` | 3/3 | step and counts in `NetworkStatus` while running (slow catalog), step 6 and `steam_synced_at` after the end, `steam_from_disk` after a restart |
| `tests.test_ui_bridge` (new) | `test_steam_account_sync_step_counts_result_failure_and_retry` | model: step, counts, retry, failure, result, offline, signed out |
| `tests.test_app_shell` (scenario 88) | 5-button navigation, ✕ → mode 14, busy, “Retry”, row and “Accounts” values, offline without the row; scenarios 53/76/78: □ menu → “Accounts” |
| `tests.test_ui_screens` | new goldens `login-sync-running`, `login-sync-retry`, `login-sync-failed`, `login-sync-done`, `accounts-syncing`; changed (PNGs reviewed) `login-signed-in`, `logout`, `context`, `transition-context` |

## PS5 trials

1. Steam account (signed in) → “Sync library”: are steps 1/6…6/6 shown in turn, with x/y counts and a bar for
   licences and app data, and at the end “Synced: N games · date” (N = the Steam tab of the library)?
2. While syncing, ✕ on the row again ("busy" notice), ○ to “Accounts”: does the Steam account row show “Syncing x/6…”,
   and back in “Steam account” does the step keep changing (the sync was not interrupted)?
3. “Sync libraries at start” on, restart the app, straight to Accounts → Steam account: is the running sync visible
   (step and count) although it was not started by hand?
4. Library → □ → “Sync libraries…” with Steam + Epic (+ GOG): does “Accounts” open with each account's state, and do
   all end with the account name (no “Sync failed”)?
5. Network off (cable/Wi-Fi) during a Steam sync: does “Retrying sync in N s…” appear with the reason, then
   “Sync failed — showing the cached library.” and “Retry”; with the network back, does “Retry” end with
   “Synced…”?


## Sync timing (O13, 1.4.6)

Read the `error` field of `steam.result` events in milliseconds during the first sync.
The `result` codes cover waiting for licences (370), PICS packages (371), total app access request time (372),
total PICS app data time (373), playtime (374), classification including owned games (375) and total elapsed time
until the complete catalogue is handed off (376). The total includes preparation. A missing 376 means the total is unavailable.
Values saturate at 8,388,608 ms. Compare with a manual sync on the same account.
