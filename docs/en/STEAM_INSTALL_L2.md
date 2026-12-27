# Steam install correctness (L2): DLC, one folder spelling, steamapps path, Cloud folders, large manifests

[Polska wersja](../STEAM_INSTALL_L2.md) · Verification: STEAM_INSTALL_L2_VERIFICATION.md

Status: night 2026-11-15/16 (item **B2 = L2** of NIGHT_PLAN_2026-11-15.md), host only — console trials
in the morning (list in the verification file). Inspired by Playden #805 (DLC after install), #544 (folder spelling), #826
(steamapps path), #714 (Cloud folders) and its note about lists > 16 MB. Own code (nothing copied from Playden).

## 1. DLC management after install

**Where:** details of an installed Steam game → "Manage…" → **"DLC…"**. The "DLC" menu lists every **owned** DLC with Windows
depots selected for the game's language (the install rules: `steam_depot_select`), with its library name ("DLC <AppID>" when
the library does not know it) and a value "On · 1.5 GB" / "Off · 1.5 GB" (size on disk from the appinfo; "· queued" while the
change waits). Cross toggles the DLC. A state row comes first ("Loading the DLC list…", "Could not load the DLC list", "No DLC
to manage"). DLC without depots (unlocked inside the game files) are not listed — there is nothing to download or remove;
the Steamworks layer still reports them.

**"DLC and more" tab:** stays hidden by default (the 2026-10-30 setting is unchanged). It lists DLC as *library entries* (to
browse/install with the base game), not the install state of one game — decision: management lives in the game's "Manage…",
next to the other file operations (Verify, Update, Move).

**How it works:**

1. The player's choice goes into `.ps5steam/options.bin` in the game folder (`install_options_*`, `install_store.h`): the DLC
   turned off (≤ `INSTALL_DLC_OFF_MAX` = 64) + the Steam path mode (§3). CRC-protected, atomic replace; a damaged file = no
   choices (never an error). Moves copy it (`skip_meta`), uninstalling removes it with the folder.
2. The UI (`download_set_dlc`, UI thread, no IO) adds a request to the manager's memory and queues an **update job**
   (`DL_OP_UPDATE`; a waiting update takes it along). The download thread writes the requests into `options.bin` (`apply_options`:
   in its loop and at the start of every install/update job), so the job always sees the latest choice.
3. Depot selection (`select_depots` → `dlc_owned`) skips DLC turned off. The update:
   - **off**: the depot leaves the selection → `install_begin` marks it for removal (`target_gid 0`) → the plan removes **only
     that depot's files**. The new `install_plan_keep` drops removals of paths another unchanged depot of the install lists (case
     insensitive) — such a file never goes. When the DLC overlaid a file of an earlier depot ("last depot wins"), **"Verify
     files"** is queued after the job and brings the base depot's version back (diagnostics `4271`);
   - **on**: the depot is selected again → only it is downloaded (the rest stays: `up_to_date` / unchanged plan).
4. Update checks (`check_one`) read `options.bin`: DLC turned off never mean "Update available".
5. Launch (`game_launch.c`): a DLC turned off is not in the Steamworks layer's owned DLC (gbe), `listofdlc` included — the game
   does not look for files that are not there.
6. Cancelling the update keeps the written choice: the next update applies it. A choice made a split second before the app
   closes, before the download thread wrote it, is lost — that update then changes nothing.

**Refusals** (`download_set_dlc`): `EBUSY` — another operation of the game (install, verify, move or a running update),
`ENOENT` — not installed, `ENOTSUP` — not a Steam game, `ENOSPC` — too many pending changes. UI: "Another operation is running…",
"The game is not installed", …; accepted: "The DLC change is waiting in the download queue".

**List** (`download_query_dlc` / `download_dlc_status`): appinfo on the network worker (`worker_app_info`, DLC ownership as for
installs), `install.rec` and `options.bin` read there; the pure `download_dlc_entries` (tests) groups depots by `dlcappid`, sums
`size`/`download`, `installed` = every depot in the record.

## 2. One folder spelling per install

The problem (Playden #544): manifests may have `Content/…` and `content/…` (in one depot or across depots/builds). On `/data`
(case sensitive) two folders appear while Wine sees one; on exFAT a file renamed only by case between builds ended deleted
(write `file.pak`, then remove the "old" `File.pak` = the same file).

`install_manifest_spell` (called by `manifests_load` for every new target manifest, before the plan): every folder component gets
the **first spelling met** — the installed manifest of the depot, other depots of the install (installed layers, earlier
targets), folders already in the game folder (readdir, bounded), finally the manifest's own first spelling (files in
case-insensitive order). A whole path a reference manifest lists in another case (renamed by case only) keeps the installed
spelling. Only **same-length ASCII case variants** are rewritten (in place; sorting unchanged; non-ASCII names untouched). The
stored manifest carries the canonical spelling, so later updates compare against it. Diagnostics: `install.stage 23` (paths
rewritten), `download.state 4270` / `depot.failed 4270`. Epic/GOG games are out of this item's scope.

## 3. The `C:\Program Files (x86)\Steam\steamapps\common\<installdir>` path

Steam Online publishes the folder from appinfo in the prefix's Steam library. The manifest uses the same single Windows-safe component. The game and its working directory stay on `Z:`. See [the launch and filesystem audit](STEAM_ONLINE_INTEGRATION.md#title-filesystem-and-startup).

- On a host that supports links, the launcher reuses or replaces the actual symlink and removes duplicate Wine entries. A physical file or directory always wins. The launcher drops a conflicting table entry and refuses the online launch.
- In the GPU title, `ps5_symlink` returns `EPERM`. On that error, `ENOTSUP`/`EOPNOTSUPP` or `ENOSYS`, `runtime_prefix_steam_link` publishes `name<TAB>absolute game path<LF>` in `steamapps/common/.pw-symlinks`. Other errors stop preparation. Wine can resolve this link outside the prefix, including on USB.
- Under the game lock, before Wine starts, read at most 4,096 bytes. Reject NUL, an oversized table, a nonregular table or reported multiple hard links. Keep foreign lines byte for byte. Replace all rows of the exact name with one row at the front. Reject tabs and newlines in the target, paths of 1,024 bytes or more and more than 64 link rows. The game goes first because each Wine module also uses its 64 slots for other directories. Publish by file sync, rename in the same directory and directory sync.
- The per-prefix `.ps5pcgl-steam-link` records the name and target. Move and uninstall release that pair. Reset removes it before carrying `Program Files (x86)` forward. Purge and data cleanup remove files and native links without resolving their contents. Cloud excludes the Steam library, table files and launch metadata from scanning, mapping and backup. A normal return can reuse the library. A moved game gets an updated target on its next online start.

**Offline** keeps the original switch in Manage. New installations can already have `steam_path = ON`. Older installations without options default to off. With the switch on, a real symlink still enables a C: profile on supporting hosts. On the console the existing Z: fallback remains in effect, even with that fresh-install default. The offline path does not create a Wine table. Diagnostics 883 still mean 1 for a native link, 2 for unavailable, 3 for off and 4 for missing metadata.

## 4. Steam Cloud folders before launch

Steam creates the save folders of the `ufs` rules before a game starts; some games do not save or crash without them (Playden
#714). The new `steam_cloud_prepare_folders` (no network) maps the Windows rules (`root` + `path` with
`{64BitSteamID}`/`{Steam3AccountID}`, shell folders from the prefix's `user.reg`, as the sync does) and gbe's `remote` folder and
creates the missing folders 0777 in the prefix (and in the game folder for `GameInstall`, never `.ps5steam`/`steam_settings`).
An existing spelling is reused (Windows ignores case); a file or link on the way → that rule is skipped (`cloud.failed 13` =
errno). It also runs with Cloud sync off and for games without cloud saves — as Steam does. Called through the new
`GameLaunchOps.cloud_folders` op (`ui_bridge_net.c`) after the prefix is prepared; a failure never blocks the start
(`runtime.failed 882`, `runtime.stage 882` = folders created, `cloud.stage 13` = the same in the Cloud module).

## 5. Very large manifests and file lists

| Limit | Was | Is | Notes |
| --- | --- | --- | --- |
| manifest ZIP body (`STEAM_MANIFEST_MAX_BYTES`) | 64 MiB | **128 MiB** | still ≤ free managed memory (`memory_headroom`) |
| inflated stream | 512 MiB | **1 GiB** | streamed through a 32 KiB window, never held |
| files / chunks (`STEAM_MANIFEST_MAX_FILES/CHUNKS`) | 200 000 / 2 000 000 | **1 000 000 / 8 000 000** | also the stored model limit (`install_manifest_load`) |
| one `FileMapping` | 16 MiB | 16 MiB | ≈ 280 000 chunks of one file |
| appinfo | 4 MiB | 4 MiB | |

The model in managed memory is ≈ 56 B/file + 40 B/chunk + names, so the real bound is the `memory_limit()` budget (64–512 MiB).
**Explicit raise through `memory_budget`:** before a manifest is fetched, when the budget's free room (`memory_headroom`) is below
the manifest limit, the manager shrinks the cover cache (`shrink_covers`, restored after the job); running out still ends as
`DL_ERR_MEMORY` (retried, then an error with a hint). Host test: a manifest > 16 MB (3 files × 140 000 chunks, stored ZIP) parses,
peak memory < 64 MiB.

## 6. Files and API

| File | Change |
| --- | --- |
| `src/install_store.{h,c}` | `InstallOptions` + `install_options_load/save/dlc_off/set_dlc` (`options.bin`, copied by moves), `install_manifest_spell`, `install_plan_keep`, `install.stage 23` |
| `src/download_manager.{h,c}` | DLC: `download_query_dlc`, `download_dlc_status`, `download_set_dlc`, `download_dlc_entries` (pure); `download_set_steam_path`; `DownloadAppState.steam_path`; DLC turned off in `select_depots`/`check_one`; `apply_options`; removal safety + "Verify files" after an overlay; one spelling (`spell_manifest`); `steam_path=ON` for new installs; covers shrunk before a large manifest |
| `src/steam_manifest.{h,c}` | raised limits (§5) |
| `src/steam_cloud.{h,c}` | `steam_cloud_prepare_folders`, `cloud.stage/failed 13` |
| `src/runtime_prospero.{h,c}` | `RuntimeLaunchSpec.windows_dir`, `runtime_windows_path_at`, `runtime_prefix_steam_link` |
| `src/game_launch.{h,c}` | `options.bin` at start, `cloud_folders` op, steamapps link, DLC turned off kept out of gbe, `runtime.stage 882/883` |
| `src/ui_model.h`, `src/ui_bridge.{h,c}`, `src/ui_bridge_net.c` | `UiDlcList`, `UiGameDetail.steam_path`, ops `dlc_query/dlc_status/dlc_set/steam_path_set`, intents `UI_INTENT_DLC_LIST/DLC_SET/STEAM_PATH`, notices `UI_NOTICE_DLC_QUEUED/STEAM_PATH` |
| `src/app_shell.{h,c}`, `src/ui_screens.c` | `APP_MENU_DLC` menu, rows `APP_ITEM_DLC/STEAM_PATH/DLC_ENTRY/DLC_STATUS`, `AppMenuItem.index`, `APP_MENU_MAX` 40, a long menu scrolls |
| `lang/pl.lang`, `lang/en.lang` | `menu.dlc`, `shell.item.dlc*`, `shell.item.steam_path`, `shell.value.dlc_*`, `shell.value.steam_path_*`, `notice.dlc_queued`, `notice.steam_path` |

## 7. Diagnostics (codes only, never AppIDs/names/paths)

| Event | Meaning |
| --- | --- |
| `download.state 4270` | paths rewritten to one spelling (count); `depot.failed 4270` = errno |
| `download.state 4271` | "Verify files" queued after a DLC that overlaid files was turned off (0 ok, else errno) |
| `depot.failed 4272` | writing a new install's `options.bin` failed (errno) |
| `download.state 4273` | the player's choices written (0 ok, 1 failed — game gone / IO) |
| `install.stage 23` | `install_manifest_spell`: paths rewritten |
| `cloud.stage 13` / `cloud.failed 13` | save folders created (count) / a rule skipped (errno) |
| `runtime.stage 882` / `runtime.failed 882` | Cloud folders before the start (count / errno) |
| `runtime.stage 883` / `runtime.failed 883` | steamapps path: 1 used, 2 not possible, 3 off, 4 no installdir / errno |

## 8. Still open

- Console trials (verification file): DLC off/on of a real game, a game with `Content/content`, Valve client lookup through Wine's table
  (both `/data` and `/mnt/usbN`), Cloud folders.
- One spelling and DLC management are Steam only (Epic/GOG have their own engines; Epic already removes DLC packages that left).
- A choice written a split second before the app closes may be lost (§1.6).
- The DLC menu has ≤ 38 rows (`UI_DLC_MAX`); games with more owned DLC with depots show the first 38.
