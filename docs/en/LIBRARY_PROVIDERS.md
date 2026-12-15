# Item 66 — unified library and platform logos

[Polska wersja](../LIBRARY_PROVIDERS.md)

Design: `docs/research/DESIGN_H.md` §2 (the §0a decisions are final). Implementation: 2026-10-26, night
(`docs/NIGHT_PLAN_2026-10-26.md`, step 6). Acceptance: `docs/LIBRARY_PROVIDERS_VERIFICATION.md`.

## Goal

One library for all platforms (Steam, Epic Games, GOG, local installations). Every game carries the logo
of its platform, and when the library covers at least two platforms, tabs filtering by platform appear.
For a Steam-only user only one thing changes: the Steam logo is visible on the covers and in the details.

## Merging — `src/library_merge.c`

- Each provider hands over its games as `ContractApp` with an identifier tagged with the provider (top 4 bits,
  `game_id.h`). The unified library is one array ascending by this identifier. Each provider's part is therefore
  one contiguous range: first Steam, then Epic, GOG and local. `library_merge_range` finds it with a
  binary search. `LibraryIndex` works on this array unchanged.
- `library_merge(parts, …)` accepts parts in any order. Each provider may appear at most once, and
  each part must be ascending and contain only that provider's identifiers. An invalid part yields `EINVAL`
  and returns nothing.
- **Duplicates** are removed only within a provider (the same identifier). The same game on Steam and on Epic is
  **two entries** (decision §0a.1). The count of removed repeats goes to `stats->duplicates`.
- **Limits:** Epic has at most 5 000 entries (`LIBRARY_EPIC_MAX`), the other providers 20 000 each, and the total
  may be 20 000 entries (`CONTRACT_MAX_LIBRARY_GAMES`, unchanged). The excess is dropped explicitly: the lowest
  identifiers remain, in the provider order Steam → Epic → GOG → local, and the number of dropped entries is shown by
  `stats->dropped` / `NetworkStatus.library_dropped`. Nothing disappears silently.
- Merge statistics: counts by type, missing names, play time (known/zero/missing), entries and games (`app_type 0`) per
  provider, and the mask of providers present in the library.

## Network client — `network_client.c`

- `owned_apps` is now the unified library. A new part of one provider replaces its range, and the ranges of other
  providers are appended to it. Merging happens under the lock (it is only copying), index building outside it.
  The `catalog_epoch` counter detects a library change in the meantime, and then the merge is repeated before committing.
- **Steam without other providers** (today's state) takes a copy-free path: the Steam array becomes the library
  as before. The memory budget and behaviour are the same as before the change.
- `network_catalog_attach(c, provider, apps, count)` attaches, replaces or removes (`NULL, 0`) another
  provider's part in the committed library of the signed-in account. This is the hook point for Epic A (step 7). The Steam part
  comes from the account thread, so `attach` does not accept it.
- **Full parts of other providers are kept** (`parts[]`, review 2026-10-26). Every merge starts
  from the full Epic/GOG/local part, not from its range in the library. Thanks to this, entries dropped above the
  20 000 limit come back when Steam frees space, and `library_dropped` is always exact. Previously such an entry
  vanished until the next `attach`. Cost: a copy of the Epic part, at most 5 000 records (about 1.6 MiB). The Steam part
  is taken from the library, because Steam is first in the order and the total limit does not truncate it.
- `attach` does not change the Steam refresh state (`refresh_state`, `licenses_failure`, `licenses_error`).
  A refresh in progress and an error message stay as they were.
- Steam without other providers (the copy-free path) rejects AppID ≥ 2^28 (`EINVAL`), just like merging.
  Such an identifier is not a game identifier and must not end up in another platform's tab.
  `steam_catalog.c` skips such AppIDs anyway.
- `network_catalog_set_providers(c, mask)` selects the platforms in the catalogue view (platform tabs). A new
  library restores `LIBRARY_PROVIDERS_ALL`.
- `network_catalog_set_view(c, filter, mask)` (O14, 1.4.4) sets the type filter and the platform mask in one call.
  When a tab change moves both (e.g. Steam → “DLC & more”), the selection is computed once, not twice. The result
  equals `set_filter` followed by `set_providers`: same order, the page goes back to 0 only on a change.
  The 20 000-entry measurement is in `tests/test_network_catalog.py`.
- `NetworkStatus` gained the fields `library_providers`, `catalog_providers`, `provider_games[]` and `library_dropped`.
- `LibraryIndex`: the function `library_index_select_providers(…, mask, …)` takes a provider mask. The
  “all” mask filters nothing, including identifiers outside the known providers, so the old behaviour remains.

## Platform tabs — `ui_model.h`, `app_shell.c`, `ui_bridge.c`, `ui_screens.c`

- The new tabs are `UI_TAB_STEAM`, `UI_TAB_EPIC`, `UI_TAB_GOG` and `UI_TAB_LOCAL`, with values after `UI_TAB_OTHER`.
  The existing values did not change. On-screen order (`ui_tab_order`): **“All” | “Installed” |
  “Favorites” | Steam | Epic | GOG | “Local” | “DLC & more”**. Since 2026-10-30 “DLC & more” is hidden by default (Settings → “Show
  “DLC & more” tab”, `ui-prefs.bin` v5 bit 2 of byte 19); hiding the open tab moves to “All”.
- **Night decision (deviation from §2):** platform tabs are visible only when the library covers **at least two**
  platforms (`ui_tab_visible`). With one platform such a tab would duplicate “All”. Therefore
  a Steam-only user sees the same tabs as before. L1/R1 (`ui_tab_step`) skip hidden tabs. If the
  platform of the current tab disappears from the library, the bridge returns to “All”. An intent for an invisible tab
  ends with `EINVAL`.
- A platform tab shows that platform's **games** (`app_type 0`, like “All”). DLC and other entries of all
  platforms are in “DLC & more”. The tab counter is `provider_games[p]`.
- The bridge sets the platforms with the operation `UiBridgeOps.catalog_providers` (optional) together with the type filter. Without this
  operation the platform tabs do not appear (`m->providers = 0`). The optional `catalog_select` (O14) does both steps
  at once and then replaces both operations; the console bridge (`ui_bridge_net.c`) uses it.
- A platform tab has the platform logo before its label (30 px, inverted style; on the selected tab the primary
  style). An empty platform tab shows the message “No games for this platform”.

## Platform logos — `ui_icons.c`

- The logos are our own, simplified vector shapes drawn with a command list, in a single theme colour. They are not bitmaps
  of trademarks:
  - Steam: a large circle with a piston connected to a small circle,
  - Epic: a shield with the letter “E”,
  - GOG: a rhombus with the letter “G”,
  - local installation: a disc with a hub and an arm.
- API: `ui_provider_logo(dl, provider, x, y, size, style)` (disc + mark, styles like the button icons) and
  `ui_provider_badge(dl, provider, x, y, size)` (cover badge: a light mark on a semi-transparent dark disc with
  a subtle outline, readable on light and dark covers). Plus `ui_provider_id` and `ui_provider_label`
  (“Steam”, “Epic Games”, “GOG”, “Local install”).
- **Deviation from §2:** the logo does not belong to `UiIcon`, because `UiIcon` holds the DualSense button glyphs of the hint bar and
  help. Thanks to this the button-icon goldens did not change. The logo has a separate golden scene `provider-logos`.
- **Placement (deviation from §2):** the 36 px badge (the height of the installation-state badge, mark about 29 px) sits
  in the **bottom left** corner of the cover in the grid and the carousel. The top left corner is taken by the state badge (“Installed”), and
  the two do not fit side by side on a 228 px card. When a progress bar is visible, the badge rises above it.
  In the game details a 28 px logo and the platform name sit above the title. The logo is visible on **every** game, also
  with Steam alone (user's decision: “platform logo on every game”).

## Per-provider cache

- **Metadata** (`metadata_cache.c`): Steam stays with `metadata.bin` (format byte-for-byte unchanged). Other
  providers write `metadata-<key>.bin` (`metadata-epic.bin`, …). The header's owner field holds the provider key,
  and the account (Epic: 32 lowercase hex digits, GOG: 1–20 digits, local: `local`) takes 32 header bytes from offset
  160, which are zeros in Steam files. Every identifier in the file must belong to the provider. A Steam file
  copied under the Epic name is treated as another account's data (result 2) and is never loaded. API:
  `metadata_cache_{load,save,clear}_provider`, and the existing functions handle Steam.
- **Covers** (`cover_cache.c`): **deviation from §2** (“a provider and owner_hash field per entry in the index”). Each
  provider gets **its own set of files** with the prefix `<key>-` (`epic-cover-index.bin`,
  `epic-cover-007.bin`, `epic-cover-large-…`, `epic-cover-hero-…`). The set has its own limit, LRU and owner. The Steam
  files stay unchanged, so no index version, migration or invalidation is needed. The provider is indicated by the bits
  of the game identifier, and the API did not change. Owner key: Steam SHA-256(SteamID) as before, the others
  SHA-256(`<key>:` + account), according to §3 (“SHA-256(`epic:` + accountId)”). `cover_cache_clear_provider` clears
  only one provider's files, and `cover_cache_clear` only the Steam files. **Since 2026-10-28** covers are public data:
  sign-out does not clear them, reading does not require an account, and new indices have the key SHA-256(`<key>:public`).
  Details: [GAME_COVERS.md](GAME_COVERS.md), “Covers on disk”.
- Favourites and cover choices are keyed by the tagged identifier (nothing changed for Steam).
- Disk cost: one provider's cover set takes at most about 230 MiB (1024 thumbnails of 194 496 B, 24 large
  covers, 8 backgrounds). Until 2026-10-27 there were 256 thumbnails (item 3 of the 2026-10-27 night: covers of an Epic library with 518 games
  stopped at about the letter K) — a 256-thumbnail index from earlier versions is read (slot files unchanged) and on
  the next save widened to 1024 (`COVER_DISK_SLOTS_V1`).

## Metadata cache — validation (review 2026-10-26)

- The `metadata-epic.bin` file accepts at most `LIBRARY_EPIC_MAX` (5 000) entries, both when writing and
  when reading.
- `metadata.bin` (Steam) accepts only AppID < 2^28 (`game_id_steam_appid`). An older file with a larger AppID
  would be rejected as invalid and rebuilt on synchronisation. In practice such AppIDs do not exist.

## Privacy and diagnostics

No new logs were added. The merge module logs nothing, and dropped entries are visible only as a counter
in the status. Epic and GOG accounts go into the headers of private files (0600), never into diagnostics.

## Open (for steps 7–8)

State after Epic A (2026-10-26, `docs/EPIC_ACCOUNT.md`): the cover owner buffers accept an Epic account (per-provider
owner from `ProviderOps.artwork_owner`, 65 B); the Epic part is re-attached by the Epic account thread when after
a Steam sign-out/resynchronisation it disappears from the catalogue (`NetworkStatus.library_parts`). The “Steam Cloud” label in
the details of an Epic game stays until Epic B.


- The owner buffers in `network_client` (`auth_steam_id`, `metadata_owner`, `cover_owner`: 21 B) will fit an Epic
  account only after being widened in Epic A (risk already described in DESIGN_H §1.5).
- A Steam sign-out and a new synchronisation “from scratch” (`clear_owned_locked`) also remove other providers' parts
  from the library in RAM, together with the stored parts `parts[]`. Epic A must then re-attach them (`network_catalog_attach`) or split
  the clearing per provider. Today this has no effect, because Steam is the only provider.
- The “Steam Cloud” label in the details of an Epic game will change together with Epic Cloud (step 8).


## Libraries from cache and offline play (2026-10-26, user's decision)

- **No automatic synchronisation.** After startup the application shows the saved Steam and Epic libraries (on-disk cache)
  and does not synchronise them by itself. Synchronisation only manually (“Refresh library” / “Sync library”), on
  the first sign-in (QR/code) or when there is no cache. Session/token renewal runs in the background and does not block the UI.
  The setting **“Sync libraries at start”** (Settings, off by default; item 7 of the 2026-10-27 night,
  `ui-prefs.bin` v3, byte 19) — see below.
- **Steam offline.** A session with a saved token that cannot be renewed (no network) stays in state 7
  (“reconnecting”): the SteamID from the token is known, the library from cache is available, retries 5/10/20 s, then every
  60 s indefinitely, until Steam rejects the token (state 8). A licence from the saved list (`network_owns_app_live` = -2)
  enables starting the game (`GameLaunchReport.licence_cached`); launch data from the last successful online start
  (`<game>/.ps5steam/appinfo.bin`, `appinfo_cached`). Risk: a refund/end of a free weekend is visible only after a manual
  synchronisation.
- **Epic offline.** Without an Epic session the game starts without the sign-in arguments (`-AUTH_PASSWORD` etc., like Legendary `--offline`),
  also when Epic does not issue an exchange code (`epic_offline`; launch screen: “No connection to Epic: the game started offline
  (some games require sign-in).”). Games with an ownership token (`-epicovt`) start offline without it — they may refuse.
- **Cloud before offline play.** A transport error / not being signed in (`UiCloud.offline`) does not stop the start: the step
  “skipped (no connection)”, the note “No connection — the cloud saves were not synced.”; uploading after
  the session goes to the existing pending list (`cloud-pending.bin`).
- **Faster Epic synchronisation.** 8 catalogue connections; incremental catalogue: `epic-catalog.bin` (private directory,
  records with the response date) — known entries (≤ 30 days) without requests, only new/old/unanswered ones are fetched
  (mods are not saved and are queried again). The file is deleted on Epic sign-out.

## Without a Steam account — no provider is required (item 15, night 2026-10-27)

User requirement: the application works fully with a single account (e.g. Epic only) — multiple accounts exist so that no
platform is mandatory.

- **Catalogue without Steam** (`network_client.c`). Another provider's part (`network_catalog_attach`) no longer waits for the Steam
  catalogue: without a committed catalogue it becomes the catalogue itself (with the other saved parts). The flag
  `steam_committed` (in the status `NetworkStatus.steam_catalog`) says whether the Steam part is in the catalogue. The catalogue is ready
  (`catalog_ready_locked`) when the Steam account is known (3, or 7 with an owner) **or** the catalogue has no Steam part.
- **Signing out of one does not remove the other.** Steam sign-out (`wipe_account_locked`), a rejected session (8,
  `library_auth_locked`), a new QR / cancel (`cancel_locked`) remove only the Steam part (`steam_clear_locked`); the parts
  of other providers remain and are committed immediately as the catalogue (`parts_commit_locked`). A Steam state that is not
  “known” (e.g. 9 after an error) takes the Steam part down (`steam_drop_locked` in `native_publish_locked`); when the account returns,
  the Steam library comes back from disk (`load_metadata`, also after mode 16 “Reconnect”). Steam cache files on
  Steam sign-out: only `metadata.bin` and `cover-*` (the `epic-cover-*` covers stay; test `test_native_adapter`).
  Epic sign-out without Steam: no catalogue (state “not signed in”, not “empty library”).
- **Covers without Steam.** Steam cover owner = Steam account known (3 or 7: covers from disk offline); covers
  of another provider require only that provider's own owner (`ProviderOps.artwork_owner`), not a Steam account
  (`job_owner_locked`, `cover_allowed_locked`). Changing the Epic account clears the covers in RAM (key `cover_others`).
- **UI.** `network_steam_known`, `network_library_usable`, `network_library_owner` (`network_client.h`) — shared rules
  for the bridge and the controller: favourites and cover slots are keyed by the Steam account or `NETWORK_LIBRARY_OTHERS` (“providers”) for
  a library without Steam. Signed-in Epic without a part in the library (first synchronisation) = library “Loading the library…”.
  Network operations depend on the game's provider (`provider_online` in `ui_bridge.c`): Steam — state 3, Epic — signed in
  (uploading saves after the session, pending uploads, cover choice). Starting from a tile (`net_launch_auto`): a Steam game when
  the account is known (3 with the queue account, or 7), another provider's game when the library contains it.
- **“Accounts” screen** („Konta”) (`NAV_ACCOUNTS`, Start tile and menu item): “Steam account” / “Epic Games account” with their state. A library
  without any account leads to “Accounts”, not to the Steam QR code (legacy screen unchanged). “Refresh library”
  synchronises every signed-in account (Steam over the network, Epic — `UI_EPIC_CMD_SYNC`); offline: the message “no connection”.
  Since 2026-10-30: “Sync libraries…” (the same + opening “Accounts”, where each account row
  shows its sync), and “Steam account” has a “Sync library” row with its status — [STEAM_LIBRARY_SYNC.md](STEAM_LIBRARY_SYNC.md).
- Tests: `test_network_catalog` (Epic only, both, 7, 9, Steam sign-out, QR cancel, Epic sign-out),
  `test_native_adapter` (offline covers from disk in state 7, provider covers without a Steam account, Epic covers after Steam
  sign-out), `test_epic_account` (Epic without Steam: library, covers, offline start, sign-out), `test_ui_bridge`
  (scenario `providers`, auto-start from a tile), `test_app_shell` (scenarios 76–78), `test_ui_screens` (`accounts`,
  `accounts-epic`, `start-epic-only`).

## Tab counters, covers above the limit, synchronisation at startup (night 2026-10-27, items 2, 3, 7)

- **Tab counters** (`ui_screens.c`, `draw_library`): each tab has the number of entries from `UiModel.tab_counts`
  (“All 567”, “Steam 49”, “Epic 518” — games, `app_type 0`, like the type filter of these tabs; “DLC & more” — the rest;
  “Installed”, “Favorites” — their lists). The numbers refer to the whole library, not to the search; an unknown number
  (`UI_UNKNOWN`) = the label alone. When the row does not fit, the spacing shrinks, and then the sort label disappears (it is
  in the options menu). Search moved to the header next to “Library”: “Search: <text> · N results”.
- **Epic covers after a restart** (`provider_epic.c`): after synchronisation the `keyImages` addresses go to `epic-art.bin`
  (private file, bound to the account through SHA-256(“epic-art:” + accountId), CRC-32, addresses re-checked on
  read, ≤ 5 000 entries). A session restored at startup (without synchronisation) gets the addresses from the file
  (`provider_epic_artwork_seed(dir, …)`), so a cover that is not in the disk cache is downloaded just as after
  synchronisation. Previously the table had no addresses after startup: only covers from the cache (256) were visible, the rest stayed
  empty until a manual synchronisation — this was the real cause of the “covers up to the letter K”. A damaged file or a file of another
  account adds no addresses. Epic sign-out deletes the file (`provider_epic_artwork_forget`).
- Visible covers are downloaded first (unchanged: the wish list `ui_view_covers` — focus, visible rows, then
  the page below and above).
- **“Sync libraries at start”** (`app_shell.c`): the setting is read once, when the preferences load
  (a change takes effect from the next launch). On: Steam synchronises once when its session works (state 3, never
  offline 7) and the Steam library is from disk (loading from the network when there is no cache counts as a synchronisation); Epic once,
  when it is signed in and idle and has not synchronised yet in this launch (`UI_EPIC_SYNC_NONE`). An account that
  connects later (e.g. after the network returns) synchronises then. Off (default): unchanged relative to the decision of
  2026-10-26.
- Tests: `test_cover_cache` (1024 thumbnails and LRU, Epic library of 600 entries, migration of the 256 index), `test_epic_account`
  (`test_restored_session_fetches_uncached_covers_without_a_sync`: a cover outside the cache after a restart without synchronisation,
  damaged file; `epic-art.bin` deleted on sign-out), `test_app_shell` (scenario 79), `test_ui_bridge`
  (`ui-prefs` v3: write, read, migration v1/v2, version 4 read-only), `test_ui_screens` (`library-query`, goldens).

## Titles of installed games and a signed-out provider (2026-10-28)

Backlog: “Defect: installed games of a signed-out provider without names” (trial B6, `26b2e3cc0259`). Cause: sign-out
clears the provider's metadata file, and the names of installed games came exclusively from the catalogue.

- **`titles.bin`** (`metadata_titles_load/save`, private directory, 0600, CRC). It stores the records `appid`, `app_type`
  and name of installed games of **every** provider, ascending, at most `METADATA_TITLES_MAX` = 1024. Without play time
  and without binding to an account — installed games are on the console's disks anyway. Sign-out and “Clear cache…” do not
  delete it. Selection: only installed games, not the whole library, so that after sign-out no list of the account's owned games
  remains.
- **`network_titles_keep(library, appids, count)`** takes the identifiers of installed games from the last installation
  scan. The name comes from the usable catalogue, and when the provider is signed out — from `titles.bin`. A game without a known name
  is skipped (no invented names). Games outside the list (uninstalled) drop out. The file is written only on change.
  Call site: from the worker thread (IO), after every installation scan and after every catalogue revision change. The first call
  loads the file.
- **`network_title_lookup(library, appid, out)`** — the record to display (RAM only): 0 from the catalogue, 2 from a kept
  title (provider signed out; the game is **not** thereby “owned” — licence gates still use
  `network_owns_app*`), 1 unknown.
- **Launch:** `network_launch_sign_in(status, known_mask, appid)` returns −1 when the account of the game's platform is known (Steam:
  `network_steam_known`; Epic: the bit from `epic_account_known`). Otherwise it returns the `PROVIDER_*` of the platform to which
  the user must sign in — the UI shows “Sign in to Steam/Epic Games” and launches nothing. Symmetrical for both
  providers.
- **Covers** of such games come from disk without an account ([GAME_COVERS.md](GAME_COVERS.md), “Covers on disk”).
- Tests: `tests/test_network_catalog.py` (Steam signed out, Epic still in; both signed out; restart with `titles.bin`;
  uninstall; unknown name; launch gate), `tests/test_epic_account.py`
  (`test_installed_title_cover_and_sign_in_gate_survive_logout_and_epic_cache_clear`), `tests/test_metadata_cache.py`
  (format, validation, damage, deletion).
