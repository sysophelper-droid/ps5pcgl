# UI 2.0 (WP-J1: items 61-integration, 62, 63, 64; WP-J2: remaining screens)

[Polska wersja](../UI_2.md)

Status 2026-10-25: **built and tested on the Mac; nothing has been run on the PS5 yet.**
The WP-J1 package delivers the UI 2.0 skeleton on the draw list (WP-H) with a backend choice (CPU / Vulkan from WP-I),
a new DualSense button map, the Start, Library (grid) and Game details screens, the install dialog,
the □ menu, the Options menu, confirmation and the download queue, a hint bar with pad icons, and the data
bridge (`ui_bridge`) to NetworkClient, the download manager (WP-D), game profiles, storage targets and installs.
WP-J2 moved all remaining screens to the draw list (Steam account with QR, Sign-out, Connection,
Network/storage diagnostics, Settings with new options, Help with the button legend, Exit, search
keyboard) and added: a controls profile editor with an on-screen key picker, the Steam Cloud decision dialog
and a game launch screen with the session result (§3a, §4a, §5a). In UI 2.0 mode `renderer.c` no longer draws
any screen — it remains only for the legacy (fallback) mode.
Verification and console trials: UI_2_VERIFICATION.md.

## 1. Architecture

```
pad_poll ──► nav_update ──► app_shell_update_ui ──► AppActions (network, intents, jump, focus)
   │             ▲                 ▲                        │
input.raw     nav_grid/            │                        ▼
              nav_list/        UiModel ◄── ui_bridge_sync ◄── NetworkClient, DownloadManager,
              nav_carousel         │                          storage, install_scan, profile, favorites
                                   ▼
                     ui_screen_draw (DrawList) ──► ui_render: CPU raster (dl_damage) + VideoOut
                                                             or Vulkan (draw_vk) in the --gpu build
```

| File | Role |
| --- | --- |
| `src/navigation.{c,h}` | State machine: two control models (`ui2` = 0 legacy, 1 UI 2.0), history, focus, repeat, L2/R2 with repeat |
| `src/input_ps5.{c,h}` | DualSense via `scePad`: full bit map, analog L2/R2 hysteresis, `input.raw` |
| `src/app_shell.{c,h}` | Controller (pure, no IO): account/QR/search rules (shared) + UI 2.0: game menu, install dialog, confirmations, intents |
| `src/ui_model.h` | Data drawn by the screens (POD): library window, carousel, downloads, storage targets, game details, notices |
| `src/ui_bridge.{c,h}` | Fills `UiModel` (UI thread, non-blocking) + the “ui-io” thread (favorites, storage targets, install scan, profiles); covers in texture slots |
| `src/ui_bridge_net.c` | Console operations: NetworkClient, DownloadManager, `storage_targets`, `install_scan`, `game_profile`, `private_store`, launch pipeline and tiles (`game_launch.c`) |
| `src/ui_widgets.{c,h}` | Draw-list elements: text (including untrusted), panels, buttons, progress, spinner, cover, toast, hint bar, timed animations |
| `src/ui_screens.{c,h}` | UI 2.0 screens (WP-J1), grid geometry, bridge request window, cover list, start/launch texts |
| `src/ui_screens_system.c`, `src/ui_screens_internal.h` | WP-J2 screens: Steam account, Sign-out, Exit, Connection, Network/storage diagnostics, Settings, Help, keyboard, Controls profile, Key picker, Steam Cloud, Launch |
| `src/ui_render.{c,h}` | Font atlas + 2 lists, CPU raster with damage rectangle, Vulkan selection and handling, `ui.renderer` |
| `src/video_ps5.c` | Loop: input → navigation → controller → services → drawing; VideoOut only when Vulkan is not presenting |

**Legacy mode as fallback.** `nav_init` and `app_shell_update` keep exactly the old behavior (2×3 tiles,
8-row list, ✕/○ only). `video_ps5.c` enables UI 2.0 (`nav_set_ui2`) only once the atlas, draw lists
and bridge exist; if memory is short, the app runs on the old screens (`ui.renderer` 4). Thanks to this,
the existing tests (`test_app_shell` 0–46, `test_qr`, `test_renderer`) check the legacy path unchanged.

## 2. Button map (item 62)

| Button | `scePad` bit | `NAV_*` | Status on 13.60 | UI 2.0 action |
| --- | --- | --- | --- | --- |
| D-pad ↑ ↓ ← → | 0x10 0x40 0x80 0x20 | UP/DOWN/LEFT/RIGHT | confirmed (item 20) | focus movement (also left stick) |
| ✕ | 0x4000 | ACCEPT | confirmed | select / confirm |
| ○ | 0x2000 | BACK | confirmed | back; on Start: Exit |
| △ | 0x1000 | TRIANGLE | **to be confirmed** | Library: search; install dialog: refresh storage targets; Downloads: cancel |
| □ | 0x8000 | SQUARE | **to be confirmed** | context menu (sort, show, favorites, install, manage); Downloads: pause/resume |
| L1 / R1 | 0x400 / 0x800 | L1 / R1 | **to be confirmed** | previous / next tab (All, Installed, Favorites, platforms, DLC and other — the last one only with “Show DLC and other tab” in Settings, since 2026-10-30), with wrap-around and skipping hidden tabs |
| L2 / R2 | 0x100 / 0x200 + analog ≥160 | L2 / R2 | **to be confirmed** | previous / next letter (sort by name) or ±2 rows; holding repeats (450 ms, then every 130 ms) |
| L3 | 0x2 | L3 | **to be confirmed** | (free) |
| R3 | 0x4 | R3 | **to be confirmed** | favorites: toggle (grid, carousel, details) |
| Options | 0x8 | OPTIONS | **to be confirmed** | main menu (Library, Downloads, Steam account, Connection, Settings, Help, Exit); a second press closes it |
| Create | 0x1 | CREATE | **to be confirmed** | (free) |
| Touchpad | 0x100000 | TOUCHPAD | **to be confirmed** | (free) |

The “to be confirmed” bits come from OpenOrbis `Pad.h`. L2/R2 also count from the analog values
(hysteresis: press ≥ 160, release ≤ 96), in case this firmware uses different digital bits.
Both sides at once (L2+R2) do nothing. After the pad is (re)connected, buttons held during
connecting are ignored until released (as before). Options does not work on the search keyboard,
in confirmations, the □ menu and the install dialog.

**`input.raw`** (no user data — bit masks only; `result` = code, `error` = value):

| `result` | Meaning | `error` |
| --- | --- | --- |
| 1 | the raw bit mask changed (first 256 changes per run) | mask (bits 0–30) |
| 2 | the union of all bits seen grew | union |
| 3 | bits outside the map were seen | union of such bits |
| 4 | analog input was seen | bit 1 L2, 2 R2, 4 right stick |
| 5 | event limit of code 1 reached | number of changes |

## 3. Screens (item 63) and the hint bar (item 61)

All texts are in Polish. The hint bar (y = 978) shows **only pad icons** from `ui_icons`
and a short action text (no words like “circle”, “X”); the build identifier on the left. Game names are untrusted:
always `dl_text_fit`/`ui_text_wrap` (unsupported characters → “?”, truncation “…”), never in diagnostics.

1. **Start** (`NAV_MENU`): top bar (PS5STEAM, download state with a progress ring, account state,
   “Connect a controller” („Podłącz kontroler”) when no pad), 300×450 carousel (full-quality 300×450 covers, thumbnails until then) (“Recently played” by `last_played` from profiles,
   otherwise “Installed”, “Favorites”, “From your library”), name and state of the focused game, tiles
   Library (number of games), Downloads (number of jobs), Steam account (state), Settings. Carousel focus:
   `NAV_CAROUSEL_FOCUS + i` (16..31), tiles 0..3; ↑ from the tiles returns to the last carousel card.
   Empty states: “Sign in to Steam”, “Loading library…” (spinner), error, no games.
   The saved start tile (0–4 in the old numbering) maps: Library→Library, Account→Account,
   Settings→Settings, Help/Connection→Library.
2. **Library** (`NAV_LICENSES`): L1/R1 tabs with icons, counter and sorting, search chip,
   6-column grid of 228×342 covers (name below the cover, state badge: Installed / % / Paused /
   Queued / Update / Damaged / Removing, progress bar, favorites star), focus with
   1.06 magnification and glow, scroll bar, letter/position overlay after L2/R2 (700 ms).
   **Virtualization**: only rows intersecting the area are drawn (2–3), the bridge receives a window of the visible
   rows + the next one (≤ 24 items, limit 64), covers: focus → visible → next row.
   **Smooth scrolling**: target = focused row at the top (clamped to the end of the list), 180 ms
   time-based ease-out animation; a jump > 3 rows is immediate (no fetching of intermediate windows).
   20,000 items cost the same as 60 (test `virtual`).
3. **Game details** (`NAV_GAME`): 420×630 cover (full-quality `library_600x900_2x` decoded to 420×630, thumbnail until
   then; `library_hero` hero background at the top of the screen — §5, [GAME_COVERS.md](GAME_COVERS.md)), name (up to 2 lines), playtime, type, files (state +
   storage target), install size (from the download manager: `download_query_size`) or on disk, compatibility,
   DRM and control mode (game profile), Steam Cloud, recently played, library data date; the action list
   depends on state: Play / Update / Manage… (installed), Pause / Resume / Cancel
   download, Verify files / Uninstall… (damaged), Install… (DLC: disabled, “with the base
   game”), Favorites, Game profile, Steam Cloud, Create tile. “Controls” in the data shows the mode with the suffix
   “(automatic)” when the player has not chosen it (default pad chosen per game). Actions without a service are
   visible with the suffix “unavailable” and show a notice instead of pretending to work.
4. **Install / move dialog** (`NAV_INSTALL`): required space (+64 MB margin) or
   “Checking size…”, list of storage targets (no empty USB slots) with free/total space, usage
   bar, state (Ready / Not enough space / Read-only / FAT32 — use exFAT / No write
   permission …) and a default marker. ✕ installs/moves, △ refreshes storage targets, ○ cancels. The bridge
   re-checks space and target readiness before sending the intent.
5. **□ menu** (`NAV_CONTEXT`, panel on the right): for a game from the grid/carousel: Details, Install/Play/
   Pause…, Favorites, Sorting (Name A–Z → Z–A → Time descending → ascending; the menu stays open),
   Show (tab), Search…, Clear search, Sync libraries… (since 2026-10-30, formerly “Refresh library”:
   syncs the accounts and opens “Accounts” with the state of each, [STEAM_LIBRARY_SYNC.md](STEAM_LIBRARY_SYNC.md)). From Details (“Manage”):
   Verify files, Update, Move… (requires a second storage target), Uninstall….
6. **Main menu** (`NAV_MAIN_MENU`, Options, panel on the left) with values (account state, number of jobs).
7. **Confirmation** (`NAV_CONFIRM`): uninstall / cancel download; focus always on “No”.
8. **Downloads** (`NAV_DOWNLOADS`): queue from the manager (unfinished, then failed): name,
   operation · phase/state, error with advice (fixed texts `download_*_text`), downloaded of total, speed,
   remaining time, retry in N s, progress bar. □ pause/resume, △ cancel (confirmation),
   ✕ game details.

Overlays (menu, dialog, confirmation) draw the dimmed parent view beneath them (including tabs and the
grid with preserved focus); over a legacy screen — just the background. Notices (`UiModel.notice`, 3 s) are a
toast above the hint bar.

## 4. Controller (`app_shell`, item 64)

`app_shell_update_ui(shell, nav, before, network, model)` — model required when `nav->ui2`. Returns
`AppActions`: the old fields (network mode, query, sorting, sign-out…) plus `intents[4]`
(`UiIntent`: TAB, FAVORITE, INSTALL, PLAY, VERIFY, UPDATE, MOVE, UNINSTALL, TILE, CLOUD, PAUSE, RESUME,
CANCEL, REFRESH_TARGETS, PROFILE), `jump` (±1), `notice` (refusal without a service), `focus_first` (new
query). The loop executes intents through `ui_bridge_intent`, jumps through `ui_bridge_jump`.

Rules:
- buttons other than ✕/○/Options act only on the view on which they were pressed;
- the `NAV_GAME`/`NAV_CONTEXT` row list is built every frame from the model (`app_shell_list_count`
  feeds `nav_list` before `nav_update`); the install dialog, menus and confirmation start at item 1;
- grid focus follows the game (`grid_appid`); after a tab/sort change the game is searched for again
  through `ui_bridge_find` for 30 frames; for catalog tabs the position comes from `network_catalog_sort`
  (page × 8 + row); a new query sets focus on the first item;
- session loss closes details, the game menu, the dialog and confirmations and leads to Steam account;
- Start in UI 2.0 requests the library once per sign-in (the carousel and tiles need it), never while
  the client is busy or signing out; leaving Library does **not** cancel the refresh (in legacy mode it still does).

Navigation: `nav_grid(count ≤ 20 000, columns 1–16)` — no wrap-around, ↓ from a shorter last row
leads to the last item; lists wrap; `nav_focus_view` sets the focus of the view under an overlay;
`list_owner` makes sure the row count of one list does not clip the focus of another. The
`navigation.focus` diagnostic clamps focus to 4095 (validator: view < 64 since 1.4.3, focus ≤ 4095), keyboard → 0.

## 5. Data bridge (`ui_bridge`)

`ui_bridge_sync(bridge, network, request, now)` once per frame (UI thread, no IO) and `UiViewRequest`
(library window, game on screen, whether the install dialog is open). Services via `UiBridgeOps`
(testable with stubs). The “ui-io” thread (512 KiB stack since WP-J2 — runtime check and game profiles):
writing/reading favorites and UI settings, controls profile, pre-launch checks, session result, storage target refresh
(at start and every 5 s while the install dialog is open), game profiles (installed + game on screen), one-off startup
cleanup (wave 4). The install list comes from the download manager's table (`install_table`, UI thread, no IO);
the own `install_scan` scan remains only as a substitute for a bridge without that operation. The model revision changes only when data changes (the loop then redraws the screen).

- **Library window**: fetched only when the range, tab or catalog state changes (FNV key
  from the `NetworkStatus` state). The All/DLC and other tabs — the `NetworkClient` catalog (game /
  “not games” filter); Installed/Favorites — a local list (≤ 512) sorted and filtered with the same
  query and sorting.
- **Letter jump** (L2/R2): when sorting by name, the start of the next/previous letter group
  (`ui_bridge_letter`: Latin and Polish letters by base letter, the rest “#”); otherwise ±2 rows.
- **Covers**: the existing single-selection API (`network_cover_update/view`) driven in turn through the
  wish list; every decoded cover is copied into one of 32 texture slots (LRU, visible ones pinned,
  a new texture identifier on every fill — `dl_damage` and the Vulkan cache see the
  change), unavailable ones retried after 30 s, wait limit 6 s, an account change clears the slots. The bridge
  shrinks the image client's RAM cache to 16 slots (`network_cover_capacity`), since it keeps copies itself.
- **Full-quality covers** (`ui_bridge_large_covers`, operations `large_request/large_take` = `network_large_update/take`):
  wish list `ui_view_large_covers` (details 420×630 + hero 960×310, then carousel 300×450), thumbnails take
  priority in the single job slot of the “images” thread; pixels pass to the bridge's ownership into an LRU of 8 slots ≤ 7 MiB
  (≤ 3 MiB while downloading), a shared texture identifier space (`ui_bridge_texture` returns the real size),
  unavailable/no response for 15 s → retry after 30 s, until then the screen draws the thumbnail (`cover_best`).
  Details and memory accounting: [GAME_COVERS.md](GAME_COVERS.md) “Full-quality covers”.
- **Favorites**: a per-account set (≤ 256 AppIDs with names), file `favorites-<FNV-1a 64 SteamID>.bin` in
  the private directory via `PrivateStore` (atomically). Format: `PS5FAVS1`, u32 version 1 @8, u32 count
  @12, u32 data length @16, u32 CRC-32 of data @20, then entries ascending by AppID: u32 AppID, u16
  name length, UTF-8 name (≤ 256 B, no NUL). Damaged file → empty set (the next write
  replaces it); newer version or read error → read-only, never overwritten. The
  `favorite` field in `game_profile` is not used by the UI (decision: favorites are per account).
- **Downloads** (WP-D): `download_status` → `UiModel.downloads` (≤ 8: unfinished, then failed),
  the game's install state overridden only by active entries; intents → `download_enqueue_*`,
  `download_pause/resume/cancel`, `download_storage_refresh`; details → `download_app_state`
  (+ one-off `download_query_size`, update available → state “Update”).
- **Notices**: refusals and intent results (`ENOSYS` → “This feature is not available yet”,
  `EEXIST/EBUSY` → “Another operation is in progress…”, `ENODEV` → “The selected storage target is unavailable”).

`INTEGRATION:` stubs in `ui_bridge_net.c` (working substitutes or `ENOSYS`):

| Missing API | Substitute today |
| --- | --- |
| — | wave 4: the manager's install table (`download_install_table`) replaced the own scan; `net_install_scan` removed |

Game launch and tiles are integrated (wave 3, step 2): `net_launch_preflight`/`net_launch_start` call
the `src/game_launch.c` pipeline ([GAME_LAUNCH.md](GAME_LAUNCH.md) §2), and the tile — `game_launch_tile` on the “ui-io” thread (§5a).

Since the integration (wave 3) the catalog goes exclusively through the `NetworkClient` API: `network_catalog_window`
(one lock, O(rows) via `library_index_window` — a jump across 20,000 items is one call),
`network_catalog_set_filter` with the `NETWORK_FILTER_NOT_GAMES` filter (-2 = every `app_type` ≠ game, “DLC and other”),
`network_catalog_find` (position in the current selection) and `network_catalog_lookup` (record by AppID, binary
search, any filter). The substitute via a cursor of 8-row pages was removed (the `test_ui_bridge` test links
a client stub without `network_licenses_page`). Host measurement (ASan): 64-row window ≈ 9 µs, lookup ≈ 0.4 µs
(`tests/test_network_catalog.py`).

Connected since WP-J2: Steam Cloud (`download_cloud_status/sync/resolve/dismiss` of the WP-D manager), controls
profile (`game_profile_load/save/validate/apply_preset`), default storage target (UI settings file), the game's Cloud
state in details, session result (`runtime_launch_recover`), pre-launch checks (`runtime_check`, install
record, profile and DRM).

## 3a. WP-J2 screens (`ui_screens_system.c`)

All texts in Polish, hint bar with pad icons only; the texts and focus meaning of the account,
connection, diagnostics and keyboard screens are the same as in `renderer.c` (shared controller rules), only the
look changes. Screenshots: `tests/ui_screens_harness views <katalog>` (54 views, §UI_2_VERIFICATION 1).

1. **Steam account** (`NAV_LOGIN`): the QR code drawn as horizontal runs of rectangles (integer module
   size, white quiet zone of 4 modules — sharp on CPU and GPU), attempt state (the same sentences as before),
   steps 1–3, code validity with a bar, after sign-in the session state; 2×2 buttons: Start sign-in /
   Sign in again / Connect console, Check state / Retry connection, Cancel attempt / Pause connecting /
   Library, Sign out (Finish sign-out). With the pad disconnected the code is hidden (“Code hidden”).
2. **Sign-out** (`NAV_LOGOUT`) and **Exit** (`NAV_EXIT`): dialogs over the previous screen, focus
   always on “Stay”; Exit says that downloads will be paused and resumed at the next start.
3. **Connection**, **Network diagnostics** (native 2×2: Check Steam state, Check HTTPS, Retry,
   Cancel; Mac service 2×4 with pairing), **Storage diagnostics** (data directory from `app_paths`, state of the
   settings store, 2×2: Start, Save, Abort save (test), Load): state panel + buttons.
4. **Settings** (`NAV_SETTINGS`, a list in UI 2.0): Start screen (Library / Steam account /
   Settings — saved immediately), Default storage target (Automatic or a ready target), Renderer
   (Automatic / Processor (CPU), takes effect after a restart; the panel shows the backend in use),
   Game tile after install (No/Yes), Storage diagnostics. ✕ and → next value, ← previous.
5. **Help** (`NAV_DETAIL`): legend of 10 button groups with icons in PlayStation colors (since 2026-10-29 the last row “In game”: Options + Create — section “Account status in the top bar, game exit shortcut”).
6. **Keyboard** (`NAV_SEARCH`): field with a cursor (end of a long query with “…”), 50 keys 5×10 and
   an action row (Space, Delete character, Clear, Search, Cancel), character counter, limit notice.
7. **Game profile** (`NAV_GAME_PROFILE`, from Game details — replaced “Controls profile”): one place to
   tune a game without code changes. 7 rows: **Executable** (“Automatic (detected: Game.exe)” or the
   chosen path; ✕ opens the list, □ automatic), **Parameters** (“From Steam: …” / custom; ✕ keyboard, □ “Restore
   from Steam”), **Working directory** (“Automatic (bin)” / folder; ✕ folder list, □ automatic), **Graphics**
   (Automatic (detected: …) / DXVK (Direct3D 8–11) / OpenGL (Zink) / GDI / Direct3D 12; ✕ / → next, ← previous,
   □ automatic; Direct3D 12 without VKD3D — warning), **DirectDraw** (From the game / Wine built-in), **Controls** (✕
   controls editor, value = mode, e.g. “Automatic: DualSense”), **Runtime options** (✕ options screen, value =
   summary “1600×900, fit, FPS, variables”). The panel on the right describes the row (for the file: “Now: … (32-bit)”, for
   parameters: “From Steam: …”) and the save state. ○ “Save and go back” — all changes of the screen group are saved on leaving
   “Game profile” (`PROFILE_CLOSE`).
7a. **Executable / Working directory** (`NAV_PICK`): “Automatic” + up to 31 `.exe` files of the install (path,
   x64/x86, size, role: game / launcher / external launcher / anti-cheat / tool, “detected”, “selected”) or up to
   31 folders (“Game folder”, folders of `.exe` files, then the rest; “from Steam”, “selected”); the list comes from install
   manifests and PE headers (`game_launch_list_files` on the “ui-io” thread); “Showing N of M” when there are more. A game
   not installed → notice “no files to choose from”. Focus starts on the current choice. ✕ selects and goes back.
7b. **Runtime options** (`NAV_RUNTIME`, 14 rows with scrolling): Desktop resolution (Automatic (1920×1080),
   1280×720, 1600×900, 1920×1080, 2560×1440, 3840×2160), Scaling (Fit / Integer multiple / Stretch),
   View (Game window / Whole Wine desktop), FPS counter, 32-bit game processor (Automatic / Native / Translator;
   for a 64-bit game “Not applicable”, row disabled), Thread scheduling, Shared input, Fast clock (TSC), Wine
   diagnostic log (Off / Basic / Detailed; channels and log path in the panel, a note for a runtime without
   `wine_debug` and a reminder to turn it off while the log is on; summary in the hub “…, Wine log”), Environment
   variable 1–5 (“— (add)”; ✕ keyboard, □ removes). ✕ / → next value, ← previous.
7c. **Text editing** (`NAV_TEXT`): the search keyboard (same 5×10 layout + action row, same navigation; action
   “Save”) on three character pages (△: abc → ABC → `#+=` with Polish letters), byte counter (511 for parameters, 143
   for a variable), runtime rule error below the keyboard (e.g. “Name must start with PW_, DXVK_…”, “Close the quote
   "…”) — “Save” does not close the keyboard on error. □ (parameters) inserts the parameters from Steam. Key focus does not reach
   diagnostics (`navigation.focus` = 0, as in search). Options does not work on any “Game profile” screen.
7d. **Controls** (`NAV_PROFILE`, from “Game profile”): 30 rows — Control mode (**Automatic** → Xbox pad → DualSense
   → Keyboard and mouse → Mixed; without a player choice “Automatic: DualSense / Xbox pad / keyboard”), Preset (Xbox
   pad, WASD + mouse, Arrows; “Custom” after a binding change), Mouse cursor (stick), Cursor speed (100–20,000
   px/s, step 100, above 2000 — 500), Dead zone (0–90 %, step 5), 17 buttons and 8 stick directions with icons and
   the bound key. ✕ changes / opens the key picker, ← → value, □ clears the binding, ○ returns to “Game profile”.
   The panel on the right describes the row (stick directions: require a runtime with the PC5 0003 patch; DualSense on a runtime without that
   capability — a note). Graphics and DirectDraw were moved to “Game profile”.
8. **Key picker** (`NAV_KEYS`, dialog): 66 keys 11×6 (A–Z, 0–9, F1–F12, Space, Enter, Esc, Tab,
   Shift, Ctrl, Alt, Backspace, arrows, PgUp, PgDn, 3 mouse buttons, None); focus starts on the current
   key, the current one has a border. ✕ binds, ○ cancels.
9. **Steam Cloud** (`NAV_CLOUD`, dialog): conflict — two cards “On this console (PS5)” / “In Steam
   Cloud” (last change UTC, size, number of files, “Newer” badge), number of files changed on
   both sides, information about the backup (last 5), a warning about overwriting saves from outside this
   console or about another device; choice: Keep PS5 saves / Download saves from the cloud / Don't
   sync now. Account confirmation (first sync): Confirm account and sync /
   Don't sync now.
10. **Launch** (`NAV_LAUNCH`): cover, name, steps with a state marker (waiting, in progress — spinner,
    done ✓, skipped, error ✗): Checking game and environment, Steam Cloud: downloading saves (progress
    bar), Starting Prospero Win; waiting for close with a 20 s countdown; error with the text from
    GAME_LAUNCH.md §8 and the options Launch without sync (after a Cloud error) / Try again /
    Close. **Session result** after returning from the game: “The game was closed.” / “The game ended with an error.” /
    “… before displaying an image.” / “… did not close and was terminated.” / no report, session
    time, step “Steam Cloud: uploading saves”. The game cover is requested by `ui_view_covers` for the launch screen (also under
    the Steam Cloud dialog over it) — after returning from the game the app starts from scratch and nothing else requested it, so the
    save upload screen showed only a placeholder (console 2026-10-25). The game details cover under a
    dialog is requested the same way. Golden images: `launch-return`, `launch-return-cloud` (the harness then provides only covers
    requested in that frame).
11. **Downloads** (WP-J1) now also shows the operation's storage target (“· USB 1”, move target).

## 4a. WP-J2 controller (`app_shell`)

- Settings rows, Cloud dialog rows and launch screen rows are menu items (`APP_ITEM_SET_*`,
  `APP_ITEM_CLOUD_*`, `APP_ITEM_LAUNCH_*`) built every frame from the model; profile rows are fixed
  (`APP_PROFILE_ROWS` = 32, `app_shell_profile_row`; 7 value rows, then bindings). ← → on lists arrive as `NAV_LEFT/RIGHT`
  in `Navigation.pressed` (with 450/130 ms repeat).
- Settings: start screen → `AppActions.settings_tile` (±1; the loop saves via `settings_request`),
  storage target/renderer/tiles → intents `DEFAULT_TARGET`, `PREF_RENDERER`, `PREF_TILES`.
- Profile: “Game profile” in Details (enabled when `profile_feature`; not for DLC) → intent
  `PROFILE` (load the profile and file list) and view `NAV_GAME_PROFILE`; each change is one `PROFILE_SET`
  (`UI_PROFILE_VALUE(pole, wartość)`, fields MODE, INPUT_AUTO, PRESET, MOUSE, SPEED, DEADZONE, GRAPHICS (0 = automatic,
  1–4 = `GAME_GRAPHICS_*`), DDRAW (`GAME_DDRAW_*`), EXECUTABLE/WORKDIR (0 = automatic, i+1 = position in the file/folder list),
  ARGS_RESET, DESKTOP (0–5), SCALING, VIEW, FPS, CPU, THREADS, SHARED_INPUT, FAST_CLOCK, ENV_CLEAR (slot), BIND+slot);
  text from the keyboard (parameters, environment variable) comes back in `AppActions.text_field/text_appid/text` and the loop passes it to
  `ui_bridge_profile_text` (app_shell checks the runtime rules before closing the keyboard, the bridge once more). Leaving
  the “Game profile” screen group (`NAV_GAME_PROFILE`, `NAV_PROFILE`, `NAV_KEYS`, `NAV_PICK`, `NAV_RUNTIME`, `NAV_TEXT`), including
  session loss → `PROFILE_CLOSE` (save changes).
- **Dialogs that open by themselves**: the Cloud decision (`UiCloud.state` DECISION, once per `revision`) and the launch
  screen (`UiLaunch.session`, once per run/result) — never over the keyboard, editor, key
  picker, another dialog or a menu (they show after those close); the Cloud decision only after sign-in, the session
  result also before the session is restored. The Cloud dialog may open over the launch screen.
- ○ in the Cloud dialog = “Don't sync now” (`CLOUD_DISMISS`); ○ on the launch screen: during
  checks/Cloud — `LAUNCH_CANCEL`, after an error/result — `LAUNCH_CLOSE`, during runtime start — only
  back (the start continues).
- “Play” closes the □ menu and sends `PLAY`; “Steam Cloud” in Details (game installed) → `CLOUD`.
- The install dialog starts on the default storage target (setting or the most space).

## 5a. WP-J2 bridge (`ui_bridge`)

- **UI settings** — file `ui-prefs.bin` in the private directory via the same operations as favorites:
  24 B: `PS5UIPR1`, u32 version @8, u32 default storage target @12, u8 renderer @16, u8 tiles @17, u8 game language @18
  (version 2; always 0 in version 1), u8 0 @19, u32 CRC-32 of bytes 0..19 @20 (LE). Write: version 1 as long as the language is
  automatic (older builds still read the file), version 2 with a chosen language; version > 2 → read-only. Missing/damaged → defaults (the next write replaces it); newer version
  or read error → read-only (never overwritten, notice). Loaded once per device;
  `video_ps5.c` reads it synchronously before `ui_render_create` (`ui_bridge_net_prefs_load`), so that
  “Processor (CPU)” does not bring up Vulkan at all. The default storage target replaces `preferred_target`.
- **Game profile** — `GameProfile` loaded and saved on the “ui-io” thread (`profile_load/save`,
  the thread's own buffer; exchange via a save snapshot and a load result under a lock, result with AppID — decision 17),
  edited on the UI thread (a copy in the bridge), preset via `profile_preset`
  (`game_profile_apply_preset`). Every controls change sets `GAME_OVERRIDE_INPUT` (later detection will not
  override the player's choice), a binding change sets the “Custom” preset. Graphics: value 1–4 sets
  `graphics` and `GAME_OVERRIDE_GRAPHICS`, “Automatic” clears the bit and returns to the graphics detected at the last
  launch (the row shows it as “detected: …”); DirectDraw changes `ddraw` (no bit). The save
  (`game_launch_profile_edit`) merges the editor's fields with the profile on disk: controls only with the `INPUT` bit
  (otherwise the detection default stays), graphics and `ddraw` always. Range validation in the bridge,
  `game_profile_validate` before saving. Saved after leaving the editor (and when closing the bridge — the thread performs
  pending saves before finishing); opening another game during a save waits for it to end. An unreadable profile
  or one of a newer version → state “error”, never overwritten.
  “Game profile” (2026-10-25): the `UiProfileEdit` model also has file/parameters/directory (with detected values and
  “automatic” flags), architecture, runtime options, environment variables and `input_auto`/`auto_mode` (what “Automatic” will give:
  DualSense only for games with native support on a runtime with that capability). Changes via `game_profile_set_*` setters
  (file/folder from the `UiProfileFiles` list by index — never an arbitrary path from the UI), `game_profile_set_env` (rules
  of `prospero_env.h`; the FPS counter will not turn on with `DXVK_HUD`/`GALLIUM_HUD` — notice), INPUT_AUTO =
  `game_profile_reset_overrides(INPUT)`. File list: job `JOB_FILES` (operation `profile_files` =
  `game_launch_list_files`), state `UI_FILES_LOADING/READY/MISSING/FAILED`, cleared on `PROFILE_CLOSE`. The save
  (`game_launch_profile_edit`) merges the player's fields with the profile on disk: the EXECUTABLE/ARGUMENTS/WORKING_DIR bits and their values,
  runtime options, and “automatic” refreshes from detection on disk; controls without the `INPUT` bit return to the game's default.
- **Steam Cloud** — manager state (`download_cloud_status`) every frame → `UiCloud` (decision: conflict or
  account, summary of the sides, message from `steam_cloud_*_message`, no file names and no server texts);
  “Steam Cloud” in Details = `download_cloud_sync(AFTER_SESSION)` (without the game start signal) with
  a notice on completion; decision → `download_cloud_resolve`, skip → `download_cloud_dismiss`.
  Game details show the Cloud state only for the game of the last sync (the manager has one at a time).
- **Launch** — state machine IDLE → PREFLIGHT (`launch_preflight` on the thread) → CLOUD
  (`cloud_sync(BEFORE_LAUNCH)`, waits for DONE / a decision; IDLE after a skip = step skipped; busy for longer
  than 10 s or an error = step error with the option to start without sync) → STARTING (`launch_start` on the thread) →
  WAITING (20 s for the system to close the app, then “The game environment did not start”) → FAILED.
  Each run has a new `session`; late results (cancellation) are discarded. Cancellation is possible in
  PREFLIGHT and CLOUD (rolls back the sync), in STARTING/WAITING — “Another operation is in progress”.
  **Session result**: when the bridge is created the thread calls `launch_recover` (`runtime_launch_recover` with
  the return arguments from `ui_bridge_net_set_return` or from the newest pending journal entry) → state
  RESULT; then, after sign-in, `cloud_sync(AFTER_SESSION)` (retried every 2 s, giving up after 120 s).
  `net_launch_preflight` = `game_launch_prepare` (stages 1–8: runtime, game files, license, executable,
  SteamStub, Steamworks, prefix, profile — [GAME_LAUNCH.md](GAME_LAUNCH.md) §2), `net_launch_start` =
  `game_launch_start` (`profiles.lst` + `runtime_launch_start`; origin TILE when the app was started by
  this game's tile with `--exit-after-game`). After returning, `launch_recover` also calls `game_launch_finish`
  (recently played, compatibility from the session result).
- **Progress and error detail (integration)** — optional operations: `launch_progress` (UI, every frame in
  PREFLIGHT/STARTING: stage `UI_LAUNCH_STAGE_*` + bytes of the prefix copy → `UiLaunch.stage/stage_done/stage_total`;
  the screen shows “Preparing: <stage> — N%” with a bar) and the detail of the last error (`UiLaunch.reason`, a fixed
  text in Polish, e.g. “niewspierane: SteamStub 2.1 (x86): …” (“unsupported: …”), a second line under the error text), `launch_cancel`
  (○ in PREFLIGHT aborts the prefix copy and the wait for CM; the result is discarded anyway). New codes
  `UI_LAUNCH_E_BUSY/OFFLINE/EXECUTABLE/UNSUPPORTED/STEAMWORKS/SPACE/CANCELLED`.
- **Start from a tile** — `main.c` passes `--launch steam:<appid> [--exit-after-game]`
  (`runtime_launch_parse_app_args`) to `ui_bridge_net_set_launch`; the `launch_auto` operation returns the AppID once,
  when the account is signed in and the catalog and install table are ready (or after 60 s), and the bridge starts a normal run
  (after the previous session's result and its Cloud upload). An invalid `--launch` → `runtime.failed 850`, normal start.
- **Wave 4** (optional operations):
  - `install_table` (UI, every frame, copying only on a new revision) — the manager's install table
    (`download_install_table`), including damaged records (“Damaged”); until the first table the
    “Installed” count is unknown, not 0.
  - **Game language** — `UI_INTENT_PREF_LANGUAGE` (value 0 = automatic, 1…30 = `steamworks_language_choice`),
    saved in `ui-prefs.bin`, operation `language` (manager: `download_set_language`; launch pipeline:
    `GameLaunchOps.language` → `configs.user.ini`) after the settings are loaded and on every change;
    `ui_bridge_net_create` sets the manager's language already at creation (before the first job). Model:
    `prefs.language`, `language_label` (“Automatic (Polish)” / “German”). The “Game language” row in Settings
    requires an `app_shell.{c,h}` patch (wave 4 report); the row description in `ui_screens_system.c` is ready
    (`APP_SHELL_LANGUAGE_ROW`).
  - **Size unknown** — an install size query without a response for `UI_SIZE_TIMEOUT_MS` (20 s) →
    `UiGameDetail.size_unknown`: Details “Size unknown”, install dialog “Size unknown (Steam did not
    respond) — checked before download”. Another game has its own countdown.
  - `launch_cleanup` (“ui-io” thread, once) — after the install table is ready: `runtime_check` (runtime state and
    `runtime_caps` for the screens from the start) and `game_launch_profiles_cleanup` (stale `profiles.lst` lines);
    “not yet” → retry after `UI_CLEANUP_RETRY_MS` (1 s).
  - Profile editor: with known runtime capabilities the row description adds that the runtime will skip the setting
    (dead zone without `deadzone`, stick keys without `stick_keys`).
- **Tiles** — `UI_INTENT_TILE` (Details → “Create tile”, when the game is installed and `/data` is granted)
  → job `JOB_TILE` on the “ui-io” thread → `tile_create` (= `game_launch_tile`: `psfwd_tile_install` +
  ShadowMountPlus) with a copy of the cover from the slot, if it is ready; result as a notice: created / will appear
  after an SMP refresh / requires `/data` / error. One job at a time (“Another operation is in progress”). The “Game tile
  after install” option: `tile_wanted` returns the AppID of an install finished while the app is running (DONE entries
  from the loaded queue are only remembered); with the option on, the bridge queues the tile (≤ 8).

## 6. Draw backend (`ui_render`, item 61-integration)

- **CPU (default build)**: `ui_render_begin` → the screen records the list → `ui_render_cpu` computes
  `dl_damage(previous, current)`: 0 = nothing (the frame is not sent), 1 = raster of the rectangle only,
  2 = full frame; then the existing `video_swizzle` + flip. The linear buffer is persistent, so the
  current damage rectangle is enough; a legacy screen frame invalidates the history (`ui_render_invalidate`).
- **Vulkan (`native_app.py build --gpu`, `PS5PCGL_GPU=1`)**: `draw_vk_init` (offscreen self-test)
  **before** VideoOut is opened; error → CPU (`ui.renderer` 0 with the stage). `draw_vk_attach_display` is the point
  of no return; from then on VideoOut is not opened by the app, the splash disappears after the first
  presentation. A UI 2.0 frame → `draw_vk_frame`+`present`; a legacy screen → `draw_vk_frame_pixels`.
  A GPU frame error after taking over the display → “CPU raster, Vulkan presentation” mode (`ui.renderer` 2);
  `EAGAIN` skips the frame (retry); 8 consecutive failed presentations = display loss → end of
  the loop. The `--gpu-probe` variant leaves the GPU to the probe (`gpu_probe.c`), and this screen runs on the CPU.
- Memory (budget): atlas 2,064,384 B + 2 lists 1,639,568 B + `UiRender` ≈ 3.75 MB (measured
  `managed_peak` 3,748,304 B); bridge ≈ 0.5 MB + cover slots ≤ 32 × 194,400 B = 6.2 MB; image RAM cache
  shrunk from 64 to 16 slots (−9.3 MB), so the cover total drops from 12.4 to 9.3 MB.

**`ui.renderer`** (`result` = code, `error` = value; no user data):

| `result` | Meaning | `error` |
| --- | --- | --- |
| 0 | fallback to CPU after a Vulkan error before the point of no return | stage `DRAW_VK_STAGE_*` |
| 1 | Vulkan active (display attached) | 0 |
| 2 | CPU raster + Vulkan presentation after a GPU frame error | stage |
| 3 | CPU backend | 0 default build, 1 Vulkan requested but not compiled in, 2 GPU build with the “Processor (CPU)” renderer in Settings (WP-J2) |
| 4 | UI 2.0 unavailable — legacy screens only | errno |
| 10 | list overflowed in the frame (on change) | `DlStats.dropped` |
| 12 | rejected instances (recording + raster; on change) | count; negative = `-errno` of the raster error |
| 13 | missing textures in the frame (on change) | count |
| 14 | average CPU raster time (every ≥ 5 s) | µs |
| 15 | missing glyphs in the frame (on change) | count |
| 16 | frames drawn in the last ≥ 5 s | count |
| 17 | Vulkan frame/presentation errors (on change) | count |
| 18 | presentation pacing in the last ≥ 5 s (item 60, step 1): intervals between shown UI 2.0 frames drawn back to back (animation, retry; no idle gaps); sent only when such intervals exist | decimal `PPPQQQMMM`: P = p50, Q = p95 in 0.1 ms, M = longest in ms (each ≤ 999); e.g. `167168033` = 16.7 / 16.8 / 33 ms |
| 19 | work per frame in the last ≥ 5 s | decimal `RRIIIPPPT`: R = p95 of list recording (`ui_screen_draw`) in 0.1 ms (≤ 99), I = most instances in a frame / 10 (≤ 999), P = most runs (`DlRun`, GPU draw batches) in a frame (≤ 999), T = missing textures in the window (CPU raster + draw_vk `texture_misses`, ≤ 9) |
| 20 | managed memory budget chosen at start (`memory_budget_probe`, once) | MiB (64–512) |
| 21 | title's free flexible memory at start (once) | MiB, −1 = query failed |
| 22 | title's configured flexible memory (once) | MiB, −1 = query failed |

Codes 0–2 match `gpu_probe.c`. The WP-H table from `UI_RENDERER.md` §7 (code 1 = backend with value
0/1/2) was a proposal for the integrator; the table above applies (WP-J1 decision, consistency with the GPU probe).

## 7. Loop (`video_ps5.c`)

Frame: `network_status` → (`ui_view_request` → `ui_bridge_sync` → `nav_grid/carousel/list`) →
`pad_poll` → `nav_update` → settings (unchanged) → `app_shell_update_ui` → network actions, intents,
jump, focus restore → `network_login_tick` → covers (`ui_view_covers` → `ui_bridge_covers`) →
input/focus diagnostics → drawing when something changed (navigation, model, covers, animation) and
≥ 32 ms have passed (`ui_render_frame_due`; CPU raster, “CPU raster + Vulkan presentation” and legacy screens). UI 2.0 views
on the Vulkan backend (item 60, step 2) draw input and motion animation (`UI_ANIMATING_MOTION`) every ≥ 17 ms — longer
than vblank, so that the swapchain FIFO queue does not grow (the fence waits for the GPU, not for the flip) — and the “ambient”
animation alone (cursor, spinner, indeterminate bar: `UI_ANIMATING_AMBIENT`) every 32 ms; a skipped presentation (`EAGAIN`) is
retried after 4, 8, 16, 32, 64 ms, after 8 in a row — `VULKAN_CPU` (`UiRenderLoop`, `ui_render_frame_done`). Shutdown order: bridge, download manager, network clients, pad, VideoOut, backend.
The download manager is created in interactive mode when UI 2.0 is running (`PS5PCGL_UI_DOWNLOADS`,
default 1). The choice of the private directory (`download_prepare_root`/`app_paths_init`) belongs to `main.c`
(integrator).

## 8. Decisions recorded during the work

1. `InputSample` keeps the old 4-field layout (positional initializers in other harnesses); the raw
   mask, right stick and triggers are in `PadContext`.
2. The legacy controller stays as fallback mode and for the existing tests; UI 2.0 is enabled by `nav_set_ui2`.
3. Favorites per account in a separate file (fast tab without scanning profiles).
4. Recently played = `last_played` from the `game_profile` of installed games (read on the “ui-io” thread).
5. The `ui.renderer` table matches `gpu_probe.c` (§6).
6. Image RAM cache 16 slots, bridge 32 slots (since 2026-10-25 the bridge slots and large covers grow with the memory budget:
   32–640 slots, 7–64 MiB — [GAME_COVERS.md](GAME_COVERS.md) “Memory and speed”).
7. UI 2.0 previews are generated by the harness (`tests/ui_screens_harness.c views <katalog>`), not `preview_main.c`
   (the preview source list in `scripts/ps5.py` is not owned by WP-J1).
8. (WP-J2) UI 2.0 settings (default storage target, renderer, tiles) are in the bridge's separate file `ui-prefs.bin`,
   not in `settings.bin` (the settings store format does not belong to WP-J; the start screen stays there).
   Changes in Settings are saved immediately (as in the PS5 menu) — without the “Save/Load” buttons, which
   remained in Storage diagnostics.
9. (WP-J2) The start screen in UI 2.0 chooses from Library / Steam account / Settings (store
   numbering 0/2/4); the old values 1 (Help) and 3 (Connection) open Library, as before.
10. (WP-J2) The “Processor (CPU)” renderer takes effect from the next start: Vulkan must be created before VideoOut,
    switching at runtime would mean losing the display.
11. (WP-J2) The controls profile is saved on leaving the editor (○), without a separate “Save”; a failed save
    keeps the changes in the editor and shows a notice.
12. (WP-J2) The Cloud dialog and the launch screen open by themselves (once per decision / run), because a decision may
    come from the manager thread at any moment; they do not interrupt editing or other dialogs.
13. (WP-J2) The session result and the post-game save upload are done by the bridge (“ui-io” thread), not `main.c` — a single place
    calling `runtime_launch_recover` (otherwise two calls would “eat” the journal entry).
14. (WP-J2) A manual Cloud sync from Details uses the AFTER_SESSION phase (without the game start signal to
    Steam), before the game — BEFORE_LAUNCH.
15. (WP-J2) The install dialog starts on the default storage target (previously: the first on the list).
16. (wave 2 verification) With all 8 frames full, the UI 2.0 navigation history drops the oldest frame instead of
    ignoring the opening of a view. Previously, after a long walk through Options (e.g. Library → Details →
    Connection → Network diagnostics → Settings → Storage diagnostics → Account → Help) Options stopped
    working, and the Cloud decision dialog and the launch screen did not open at all (they were marked as shown),
    so the launch run waited for an invisible decision. ○ from the bottom of the history leads to Start. Legacy
    mode unchanged (opening with a full history is ignored). `app_shell` marks the Cloud dialog / launch
    screen as shown only once the view has actually opened.
17. (wave 2 verification) Profile editor: the “ui-io” thread has its own `GameProfile` buffer, and the exchange with the UI thread
    goes through two lock-protected buffers (a snapshot for saving, a load result with the AppID of the loaded game).
    Previously a shared buffer was read/zeroed by the UI thread while the thread was loading (a data
    race detected by TSan): after “open A → leave → open B” a late result for A gave state “error” for B,
    and a save requested during the second load could write the loaded (old) values or a zeroed profile.
    A load result for another game (or an earlier load of the same one, when a newer one is queued) is
    ignored — what counts is the load the editor is waiting for.
18. (wave 2 verification) When the UI 2.0 bridge is not created (legacy mode on VideoOut), `video_ps5.c` frees
    the atlas and draw lists (~3.7 MB) and the download manager (the legacy screens neither show nor control
    the queue, so downloads do not run in the background without control). With Vulkan (display already taken) the backend
    stays to present the legacy screens.

## 9. Known gaps

- “Game profile” untested on the console (trials: choosing another `.exe` and directory, parameters with a quote, runtime options
  and the `DXVK_LOG_LEVEL` variable, “Automatic: DualSense” for an SDL game, 2x covers and the hero background in details).
- The file list shows 31 items; `.exe` files outside the list (usually tools deep in the tree) cannot be chosen.
- A file's arch on the list comes from the PE header; a file without a readable header has “?” and its architecture is determined only by
  launch preparation.

- Nothing has been run on the PS5: button bits other than ✕/○/D-pad, raster time, Vulkan in the loop.
- Launch and tiles work only on the host (tests); untested on the console (list of trials in
  GAME_LAUNCH_VERIFICATION.md). The payload (without `PS5PCGL_NATIVE_APP`) has no
  launch backend → “Play” unavailable.
- Covers load one at a time (180 ms debounce of the image client): a full grid screen ≈ 24 × ≥ 180 ms.
- “Recently played” sorting in the grid does not exist (`library_index` does not know `last_played`).
- Stick keys in the profile require a runtime with the PC5 0003 patch — the editor does not hide them; since wave 4 the row description
  says when the installed runtime does not support them (the same for the dead zone).
- The “Game language” row waits for the `app_shell.{c,h}` patch (+ harnesses and the “settings” golden image); until then the language
  is the console language or the value from an existing `ui-prefs.bin` v2.
- The key picker list has 66 items; other VK codes (e.g. Win) saved in a profile show as “VK 0x5B”
  and can only be replaced.
- The Cloud dialog shows a summary of the sides, not a file list (file names are not passed to the UI).

## 10. “Game profile” and full-quality covers (2026-10-25)

Golden images changed on purpose (visual review): `details`, `details-installed` (item “Game profile”, “(automatic)”
next to controls), `profile`, `profile-loading`, `keys`, `profile-runtime`, `profile-dualsense` (controls editor under
“Game profile”, without graphics rows), `profile-graphics`, `profile-d3d12` (Graphics/DirectDraw rows now in the
“Game profile” hub). New: `game-profile`, `game-profile-pick`, `game-profile-dirs`, `game-profile-runtime`,
`game-profile-text-args`, `game-profile-text-env`, `profile-auto`, `details-hd`, `start-carousel-hd`. Library grid
and Start without large covers — no pixel changes.

## 11. Custom cover, SteamGridDB key, Steam Cloud switch (2026-10-25)

- **Cover…** (Game details, `APP_ITEM_COVER`, when the bridge has the `cover_*` operations) opens `NAV_COVER` (a new view at the end of
  the numbering, title “Cover”): a strip of 6 cards 228×342 (`UI_COVER_PICK_VISIBLE`), ✕ “Choose” (card ready and not chosen) /
  “Restore” (last card, when the game has a custom cover), ←/→ and ↑/↓ move by one card, ○ goes back (`UI_INTENT_COVER_CLOSE`).
  Card: 180×270 preview (bridge texture), source (“Steam” / “SteamGridDB”), kind or dimensions, “no artwork”, a
  “Chosen” badge. State lines: save in progress / error, SteamGridDB state (no key, key rejected, unavailable, no covers).
  Model: `UiCoverPick` (`cover_pick`), intents `UI_INTENT_COVER_OPEN/SET/CLOSE` (`UI_COVER_RESTORE`), bridge:
  `custom_covers_poll` (ops `cover_pick`, `cover_pick_status`, `cover_pick_pixels`, `cover_apply`, `cover_apply_state`);
  a changed cover drops the thumbnail slots and large covers of that game. Details: [GAME_COVERS.md](GAME_COVERS.md) “Custom cover”.
- **Settings → SteamGridDB key** (value “Saved” / “None — enter a key” / “Saving…”, never the key itself): ✕ opens
  the keyboard (`NAV_TEXT`, field `UI_PTEXT_SGDB_KEY`, empty draft, 16–64 letters/digits checked before leaving — `APP_TEXT_KEY_ERROR`),
  □ “Remove key” (`UI_INTENT_SGDB_REMOVE`). Save/removal and file state on the bridge thread (`JOB_SGDB_*`, ops `sgdb_key_*`); buffers
  with the key (draft, `AppActions.text`, the bridge copy) are cleared. Leaving the key keyboard does not close the game profile.
- **Game profile → Steam Cloud sync** (`APP_GP_CLOUD`, last row of the hub, ←/→/✕, `UI_PFIELD_CLOUD`): description in the help
  panel, a note for “Off”. Launch screen: “Steam Cloud: downloading saves — disabled in the game profile”; result screen:
  “Steam Cloud: uploading saves — disabled in the game profile”. Game details: “Steam Cloud: Disabled in profile” /
  “Save pending” + a warning row ([STEAM_CLOUD.md](STEAM_CLOUD.md)).
- List rows (`value_rows`): a short value gives up space to a long label; the help panel header switches to a smaller
  font instead of truncating.
- Golden images: `cover-pick`, `cover-pick-nokey`, `cover-pick-loading`, `settings-sgdb`, `text-sgdb-key`, `game-profile-cloud`,
  `launch-cloud-off`, `launch-result-pending`, `details-cloud-pending` (reviewed 2026-10-25; also changed `details`,
  `details-installed`, `details-hd` — “Cover…” row, `settings` — key row, `game-profile`, `profile-graphics`,
  `profile-d3d12` — new hub row / wider labels).


## Offline game start (2026-10-26)

Launch screen: cloud step “skipped (no connection)” (`UiLaunch.cloud_offline`) and notes (`UiLaunch.note`):
Epic without sign-in, Steam license/game data from the saved library. The Steam library is also available in account
state 7 (reconnecting with a saved session) — `model_account` “usable”.

## Accounts and library without Steam (item 15, 2026-10-27)

- New view `NAV_ACCOUNTS` “Accounts” (list: Steam account → `NAV_LOGIN`, opened by `navigation.c`; Epic Games account →
  `NAV_EPIC`). The Start tile “Accounts” (subtitle: connected platforms, e.g. “Steam, Epic Games”) and the Options menu item
  lead here; the “Start screen” setting calls the tile “Accounts”.
- The “Accounts” tile and the menu row show the combined account state (the better of Steam and Epic: Online > Reconnecting > Signing out >
  Connecting > Error > Signed out). Since B2 (2026-10-29) the top bar has a separate badge for each platform — section
  “Account status in the top bar”.
- Library without any account: notice “Sign in to Steam or Epic Games”, transition to “Accounts”; loss of the Steam
  session closes the game screens only when no library of another provider remains.
- “Refresh library” syncs every signed-in account; offline (Steam 7 / Epic “reconnecting”) — notice
  “no connection”. Since 2026-10-30 the entry is called “Sync libraries…” and after starting opens “Accounts”; Steam account has
  its own “Sync library” row with stage, counters, result and error like Epic and GOG
  ([STEAM_LIBRARY_SYNC.md](STEAM_LIBRARY_SYNC.md)).
- Steam sign-out dialog: “Installed games, settings and other platforms' accounts stay on the console.”
- Reference images reviewed 2026-10-27 (PNG): new `accounts`, `accounts-epic`, `start-epic-only`; changed `start`,
  `start-carousel`, `start-carousel-hd`, `carousel-providers`, `start-signed-out`, `main-menu`, `help`, `exit`, `logout`,
  `settings`, `settings-sgdb`, `settings-epic` (name “Accounts”, combined account state).
- State 7 (offline, saved Steam session) — review of the `auth_state==3` conditions (item 6): browsing, search,
  sorting, details, covers from disk, favorites and game launch work; network operations (sync, Steam Cloud
  after a session and pending uploads, cover choice, downloads) wait for state 3.

## Tab counters, Steam account in Settings, sync at start (night 2026-10-27, items 2, 4, 7)

- **Library tabs** have counters (`UiModel.tab_counts`, gray text after the label; on the selected tab in the
  panel color): “All 567 · Installed 4 · Favorites 3 · Steam 49 · Epic 518 · DLC and other 120”. The row computes its width
  before drawing: first the gaps shrink (40 → 24 px, spacing 12 → 6 px), then the sort label disappears (it remains
  in the options). Search: a pill in the header next to “Library” (“Search: wied · 7 results”), because the tab row is
  full; the “N items” count disappeared from the tab row (the counters replace it).
- **Needs attention** appears at the end of the tabs (L1/R1) when at least one game needs a check. When the last
  such game leaves the tab, the view returns to “All”. Each cover shows one reason. Search and sorting work here too.
  If space runs out, only the selected tab keeps its counter.
  - The bridge uses the install table (up to 256 entries), queue and profile summaries. It includes interrupted installs,
    updates or verification, damaged or missing install records and damage reported by verification.
    For multiple copies it checks the one the app would launch. An open queue job, including a paused job or one waiting
    to retry, hides the game. An absent drive or an unconfirmed mount does not indicate damage.
  - The profile worker checks the saved start file and prefix structure without searching directories. It also reports
    corrupt profiles. A missing profile, previous session or prefix alone is normal. A save folder created by cloud sync
    before first launch does not need a Windows registry yet. The filter makes no repairs and removes no files.
- **Settings** (10 rows): Start screen, Default storage target, Renderer, Game tile after install, Game language, SteamGridDB
  key, **Steam account** (state as for Epic: “Connected”, “Reconnecting…”, “Not connected”…; the cross opens
  the Steam account screen: QR code, “Sign out from PS5”), Epic Games account, **Sync libraries at start** (Yes/No,
  `UI_INTENT_PREF_SYNC`, `ui-prefs.bin` v3), Storage diagnostics. The list shows 8 rows and scrolls with the focus (focus
  stays one row above the last visible one), scroll bar on the right. Descriptions of the new rows in the panel on the right.
- `ui-prefs.bin` v3: byte 19 = sync at start (0/1). The write uses the lowest version that holds the values
  (v1 without language, v2 with language, v3 with sync enabled), so older app versions read the file as long as the
  setting is off. v1/v2 files load with the setting off; v4 and newer — read-only.
- Reference images reviewed 2026-10-27 (PNG): new `settings-steam`, `settings-sync`, `library-query`; changed `library`,
  `library-scrolled`, `library-letter`, `library-empty-favorites`, `context`, `grid-providers` (counters), `settings`,
  `settings-sgdb`, `settings-epic` (Steam account, scrolling list). `flow2` goes through the whole settings list (view
  `settings-scrolled`).

## 5c. Covers on disk, cache, games of a signed-out platform, tiles, game language (2026-10-28, host only)

Hooking up the backend from `docs/GAME_COVERS.md` (“Covers on disk…”), `docs/LIBRARY_PROVIDERS.md` (“Titles of installed
games…”), `docs/GAME_TILES.md` and `docs/GAME_PROFILES.md` (“Game language”). All new `UiBridgeOps` operations are optional
(missing = feature “unavailable”); console ones in `ui_bridge_net.c`.

- **Parallel cover downloads.** `ui_bridge_covers` passes `cover_prefetch` (`network_cover_prefetch`) the list of
  covers the bridge does not have (no slot or unavailable with an expired `until`) — in priority order, at most
  `UI_PREFETCH_MAX` = 64 and as many as the slot limit allows; only when the list changed (FNV hash), an empty list when the screen
  shows no covers. Covers are public: the bridge requests them (thumbnails and large ones) even without any account; the slots are still
  cleared when the library changes.
- **Settings → “Download all covers”** (`APP_ITEM_SET_COVERS`, `UI_INTENT_COVERS_ALL` 1/0): starts at the next
  sync with an account (`cover_fetch_all` → `network_cover_fetch_all`), the cross aborts it while running
  (`cover_fetch_cancel`). Row value: “33% (120/360)”, “Done · failed: N”, “Aborted (n/N)”; description with the number
  downloaded/failed/skipped beyond the disk limit. Notices: “Downloading covers in the background…”, “Library covers
  downloaded”, “Cover download aborted”, “No games to download covers for” (`ENOENT`), busy (`EBUSY`).
- **Settings → “Clear cache…”** (`APP_ITEM_SET_CACHE`): question `APP_CONFIRM_CLEAR_CACHE` (“Clear the cache?”, sessions,
  chosen covers and installed games remain) → `UI_INTENT_CACHE_CLEAR` → `cache_clear` (`network_cache_clear` +
  `EPIC_CMD_CLEAR_CACHE`, when there is an Epic account). State `UiModel.cache_clear` (`cache_clear_state`: image and Epic combined);
  when done the bridge frees all cover slots (the screen fetches them again), notice “Cache cleared” / “Could not
  clear the whole cache”. The question does not close on session loss (it is not a game screen).
- **Games of a signed-out platform.** After every install change and every new library (catalog revision, Epic
  sync) the “ui-io” thread calls `titles_keep` (`network_titles_keep`) with the identifiers of installed games. `game_lookup`
  reaches for `title_lookup` (`network_title_lookup`) when the library does not know the game (without playtime — no data ≠ zero);
  `UiGameDetail.kept_title`. The Start carousel “Recently played/Installed” is built from the install table even without a
  library (nobody signed in); details of an installed game open without an account.
- **Launch gate.** `UiModel.accounts_known` (bit `PROVIDER_*`: Steam known, Epic `ui_epic_known` — signed in,
  reconnecting or restoring the session; without an Epic account in the build it does not ask). “Play” on a game whose platform is not
  known (`app_shell_sign_in_needed` = `network_launch_sign_in`): question `APP_CONFIRM_SIGN_IN` “Sign in to Steam /
  Epic Games”, the “Sign in” button opens Steam account (`NAV_LOGIN`) or Epic Games account (`NAV_EPIC`); nothing
  launches. Without any library the same question comes from the cross on a game from the Start carousel. The bridge also rejects a bare
  `UI_INTENT_PLAY` and a start from a tile (`launch_auto`) with the notice “Sign in to … to launch this game”. Details
  then show “Sign in to Steam to play.”.
- **Game tile in details.** State from `tile_status` (“ui-io” thread, `psfwd_tile_status` from SMP; installed games only,
  once per game and after every tile operation): `UiGameDetail.tile` (`UI_TILE_*`), row “Tile: on the home screen /
  waiting for ShadowMountPlus / installed (ShadowMountPlus not responding) / ID conflict / to be cleaned up / removed by
  you / none”. One menu row: “Remove tile…” (with question `APP_CONFIRM_TILE_REMOVE`, `UI_INTENT_TILE_REMOVE` →
  `tile_remove` = `psfwd_tile_remove_user`, requires `/data`), when the tile exists (`ui_tile_present`), otherwise “Create
  tile”; row value = short state. `tile_create(…, user)`: 1 for “Create tile” (the glue first clears the
  opt-out `psfwd_tile_optout_set(appid, 0)`), 0 for “Game tile after install” (opt-out → `ECANCELED`, no
  notice). Notices: “Tile removed.”, “The tile was already removed.”, “Could not remove the tile.”.
- **“Game language” in “Game profile”** (`APP_GP_LANGUAGE`, last row, 10 rows): game languages from `game_languages`
  (`game_launch_languages`, “ui-io” thread, from `app_languages` = `download_app_languages`), resolved on the UI thread as at
  launch (`steamworks_language_effective`: the profile choice, otherwise Settings → Game language, otherwise the console language; the game does not
  have it → English → its first). Value: “Automatic (English)”, “French”, “English (chosen: Polish)”; note
  “Polish unavailable — English”. The cross opens the list (`NAV_PICK`, `APP_PICK_LANGUAGE`: Automatic + game languages,
  all when the list is unknown), arrows switch, square = Automatic (`UI_PFIELD_LANGUAGE`; outside the list →
  `EINVAL`). The editor saves via `game_launch_profile_edit`; a change of the saved language → `language_changed`
  (`download_game_language_changed`). Language names: `UiModel.language_names` (filled once by the bridge).
- The “→” character has no glyph in the atlas — texts use a comma/“—” (the Cloud step description on the launch screen was fixed too).
- Host tests: `tests.test_ui_bridge` (`disk_covers`, also under TSan; `ui_bridge_net` glue with new stubs),
  `tests.test_app_shell` 80–82, `tests.test_ui_screens` (new references `settings-covers`, `confirm-cache`, `details-tile`,
  `confirm-tile`, `details-signed-out`, `confirm-sign-in`, `game-profile-language`, `pick-language`; changed
  `settings*` and the “Game profile” screens — longer lists; PNGs reviewed 2026-10-28). PS5 trials — not done.

## Account status in the top bar, game exit shortcut (B2, B4 — 2026-10-29, host only)

**B2 — account badges.** Instead of a single dot with the combined state, the top bar (`top_bar`, `src/ui_screens.c`) shows from
the right edge a Steam badge and an Epic Games badge (Steam read first, Epic at the edge): the platform logo
`ui_provider_logo` 30 px (MONO style, like the tabs), a 6 px state dot in the bottom-right corner of the logo (with a 2 px cut-out in the
background color) and a short text. Further left, as before: downloads with a progress ring and “Connect a controller”.

| Badge (`UI_BADGE_*`) | Steam (`UiModel.account`) | Epic (`UiModel.epic`) | Dot | Text |
| --- | --- | --- | --- | --- |
| `ONLINE` | `UI_ACCOUNT_READY` | `SIGNED_IN` (also during sync) | green | “Online” |
| `OFFLINE` | `RECONNECTING` (state 7: saved session, library from disk) | `RECONNECTING` | yellow | “Offline” |
| `CONNECTING` | `CONNECTING` | `WAITING`, `CONNECTING`, phase `RESTORE` (session restore) | yellow | “Connecting…” („Łączenie…”) |
| `LOGOUT` | `LOGOUT_PENDING` | phase `LOGOUT` | yellow | “Signing out…” („Wylogowywanie…”) |
| `ERROR` | `ERROR` | `INVALID`, `FAILED` | red | “Error” („Błąd”) |
| `SIGNED_OUT` | `SIGNED_OUT` (and out-of-range values) | the rest (`SIGNED_OUT`, `DENIED`, `CANCELLED`, `EXPIRED`) | gray | “Signed out” („Wylogowano”) |

The pure function `ui_scr_account_badge(model, provider)` (`src/ui_screens_internal.h`) returns the badge or
`UI_BADGE_HIDDEN`; texts `ui_scr_badge_text`. The “Accounts” tile, the menu row and `accounts_state` are unchanged.

**Decision: a platform never used here is hidden.** The badge disappears when (a) the build has no Epic account
(`epic.feature != UI_FEATURE_READY`) or (b) the platform is signed out and the library has none of its games
(`UiModel.providers`, bit `PROVIDER_*`; 0 = library not known yet). An Epic-only console does not permanently show “Steam
Signed out” (the provider independence rule), a Steam-only console — “Epic Signed out”. A signed-out platform whose
games remained in the library (installed games, titles kept after sign-out) stays visible with “Signed out” — the player
sees that its games require signing in. When hiding would leave an empty corner (fresh console, nobody signed in, empty
library), all available platforms are shown with “Signed out”. The UI model has no persistent “signed in at some point” information,
so the library is its approximation; signing in to a new platform goes through “Accounts” anyway.

Width: two badges “Offline · Signing out…” ≈ 400 px; with downloads and “Connect a controller” the right side ends
at about x = 870, the title “PS5 PC GAME LAUNCHER · Game details” up to x ≈ 660 — no overlap (`topbar-*` views).

GPU variant (`draw_vk`) unchanged: a badge is just `dl_circle` and `ui_provider_logo` (circles, capsules, arcs — shapes
already supported by `batch.frag.glsl` and drawn on the GPU in the platform tabs), no new texture or shape.

Tests (`tests/test_ui_screens.py`): `test_b2_top_bar_badges_per_platform` (harness mode `badges`: a table of all
`UI_ACCOUNT_*` and `UI_EPIC_*`, phases `RESTORE`/`SYNC`/`LOGOUT`, hiding and the “nobody” case, out-of-range arguments,
texts without missing glyphs; pixels: Epic only = one badge at the edge, both signed out = two) and new views
`topbar-steam-online-epic-offline` (library), `topbar-epic-only` (Start), `topbar-signed-out` (no pad),
`topbar-error-connecting` (Help), `topbar-offline-logout` (details, no pad). The references of all views
with the top bar change (Steam logo in place of the dot) — to be reviewed and updated in the gate.

**B4 — game exit shortcut.** Help has a 10th row “In game” (Options + Create icons; description: holding for about 1 s closes
the game and returns to the app) — the panel up to y = 930 fits 10 rows of 60 px from y = 326. The launch screen shows below
the button (y ≈ 878–904) the Options + Create icons and “Hold for about 1 s in the game to close it and return to the app.”,
while the start is in progress (preparation, Cloud, waiting), and not on error or on the session result. The shortcut is handled by the runtime
(the `pw_hid_ps5` patch, [GAME_PAD.md](GAME_PAD.md)); the app only informs. The test
`test_b4_way_back_from_a_game_in_help_and_launch` checks the pixels: icons of the 10th row in the panel and nothing below the panel, icons
and hint text in `launch-waiting`/`launch-progress`, an empty area in `launch-result` (without the literal row text —
its content may change).

For the PS5 trial: both accounts online; Steam offline (no network at start) — “Offline”; Epic sign-out with Epic games
in the library — “Signed out”; console without Epic games — no Epic badge; Help — “In game” row; game start —
hint on the launch screen.

## App language (i18n, 2026-11-02)

- **Settings → “App language / Język aplikacji”** (in the Polish UI „Język aplikacji / App language”; last row of the list; bilingual label, so that a person

  who does not know the current language can find it): **System (…)** („Systemowy (…)”) / **Polski** / **English**, intent `UI_INTENT_PREF_APP_LANGUAGE`, the cross
  and ← → change the value. The whole screen changes from the next frame, without a restart (the renderer detects changed texts itself —
  no invalidation); saved in the background to `ui-lang.txt`. It does not change “Game language” in Settings („Język gier”) nor “Game language” in the profile („Język gry”).
- All UI 2.0 screens, the UI 1.0 fallback renderer, the GOG LAN page and the console payload notifications have an English
  translation (catalog `lang/*.lang`); texts from worker threads come to the screens as codes (`docs/I18N.md` §9).
- References: 149 Polish views unchanged + 39 views `<widok>-en` (list and review: `docs/I18N.md` §10).
- For the PS5 trial: `docs/I18N.md` §11.

## Interface sounds and version (2026-11-02, version 1.0.0)

- **Settings → “Interface sounds”** („Dźwięki interfejsu”; after the “App language” row): **On** (default) / **Off**
  (`ui-prefs.bin` v6, intent `UI_INTENT_PREF_SOUNDS`). A tick when the cursor moves and two tones when the library or game
  details tab changes: [UI_SOUNDS.md](UI_SOUNDS.md).
- **Settings → “App version”** („Wersja aplikacji”; the last row): `1.0.0 (build …)`, information only — no ✕ and ←/→ in the
  hints ([VERSIONING.md](VERSIONING.md)).
- Settings now has 17 rows (19 with the GOG account and data cleanup; limit `APP_MENU_MAX` 24). New references:
  `settings-sounds`, `settings-version`; the Settings views changed only in the length of the scroll bar.
