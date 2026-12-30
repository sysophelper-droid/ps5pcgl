# Local games (provider `local`) — MVP design

[Polska wersja](../LOCAL_GAMES.md)

Status: design 2026-10-29 (night, host only); **MVP implemented on the host 2026-10-29** (§10), PS5 trial 2026-10-29 (a game from USB
starts); **stage 2 implemented on the host 2026-10-29** (§11: management, Steam data, covers, descriptions), pending PS5 trials L11+. Research: research/NEXT_PLATFORMS.md §1
(PC5 `title/pc5_source.c`, LGPL-2.1-or-later; Playden, GPL-3.0). Interface: [PROVIDERS.md](PROVIDERS.md),
[LIBRARY_PROVIDERS.md](LIBRARY_PROVIDERS.md), research/DESIGN_H.md §1.2.

Goal: Windows games that the user copied themselves to a USB stick/drive (`/mnt/usbN/Games/<folder>`) or via FTP to
`/data/ps5pcgamelauncher/local/<folder>` appear in the library as the **“Local”** (Local) platform and start through
the existing `game_launch` pipeline (game profile, prospero-win) — **no account, no download, no Cloud**. The app must
work when local games are the only platform (requirement: any single provider).

## 0. Scope

| In the MVP | Outside the MVP (next steps) |
| --- | --- |
| Scan of `<USB>/Games/*` (8 slots) and `<private root>/local/*` at startup, after USB is plugged in/removed, and from the “Refresh local games” („Odśwież gry lokalne”) menu | Game folders at the top level of the USB drive (PC5 also scans the root) |
| Name = folder name (cleaned) | Name from the PE version resource (`ProductName`) — `pe_image.c` does not read resources today |
| `.exe` choice: ranking (role from `pe_classify_path`, PC5-style scoring, PE header) | Interpreting `.bat/.cmd` (`pc5_batch_read`), `launch.txt` |
| Stable identifier `GAME_ID(PROVIDER_LOCAL, n)` from the `local-ids.bin` registry | Games whose medium was unplugged shown as “Storage unavailable” („Nośnik niedostępny”) (today they disappear until plugged in again) |
| “Local” tab (existing `UI_TAB_LOCAL`, “drive” logo), badge, details, state “Installed · USB 1” („Zainstalowano · USB 1”) | “Copy to console” („Kopiuj na konsolę”) (USB → `/data`, with verification; a `download_manager` queue job) |
| Game profile (existing editor: `.exe`, arguments, directory, controls, graphics) | Covers by name (SteamGridDB) and `steam_appid.txt` (cover + Steamworks layer) |
| Start through `game_launch` (`local` branch: no licence, no SteamStub, no Steamworks layer, no Cloud) | Keeping saves on removal, update from a newer folder (PC5 §1.1 items 6–7) |
| Optionally in the MVP, if time allows: a `cover.jpg/.jpeg/.png` cover from the game folder (≤ 2 MiB) | Home-screen game tile for games from USB (needs a trial; may work unchanged) |

A game from USB runs **in place** (like “Play from drive” in Playden): the prospero-win profile's `install_dir` is
`Z:\mnt\usbN\Games\<folder>` — confirmed on PS5 2026-10-25 (Kao launched from `Z:\mnt\usb1\…`, `PROGRESS.md`).
Scanning, starting a game and game data only **read** the game folder (`opendir`, `stat`, `open(O_RDONLY)`). **From stage 2 (§11)** the app
copies, moves or deletes a local game's folder **only on the player's explicit command** („Kopiuj na konsolę”, “Move…” („Przenieś…”),
“Delete game…” („Usuń grę…”) with a confirmation question) — as a `download_manager` queue job with progress and cancellation; no automation (scan, start, Cloud,
updates, file checks) writes into the game folder. The profile, the Wine prefix and the `.profile` live as usual in the
private directory and `/data/prospero-win` (stem `local-<n>`) and are not touched by management.

### Attribution

The `.exe` ranking rules and the source layout (`Games/` on the medium) are **rewritten** based on a description of how PC5
works (`title/pc5_source.c`, bornaradusin/PC5, LGPL-2.1-or-later) — without copying code. The `local_games.c` header contains
the note (in Polish): “Program-selection heuristic inspired by PC5 (bornaradusin/PC5, LGPL-2.1-or-later), written from scratch.” („Heurystyka wyboru programu inspirowana PC5 (bornaradusin/PC5, LGPL-2.1-or-later), napisana od nowa.”).
`THIRD_PARTY.md` gets an informational entry (no checksums — we do not pin sources).

## 1. Files

| File | Change |
| --- | --- |
| `src/local_games.h`, `src/local_games.c` (**new**) | Pure logic without threads: source scan, folder inspection (bounded walk), `.exe` ranking, name, id registry (`local-ids.bin`), `LocalGameTable` snapshot. Testable on the host. |
| `src/local_library.h`, `src/local_library.c` (**new**) | “Local” worker thread: scan at startup, after `StorageTargetList.generation` changes (probe every 5 s), on the “Refresh” („Odśwież”) command; publishes the snapshot (mutex) and the library part `network_catalog_attach(…, PROVIDER_LOCAL, …)`. API for the bridge and the launch pipeline: `local_library_locate`, `local_library_info`, `local_library_scan_entries`, `local_library_command`, `local_library_status`. |
| `src/provider_local.c` (+ declaration in `provider.h`) (**new**) | `ProviderOps` “local” (`label` “Local install” („Instalacja lokalna”)): account always “signed in” without network (stubs), `library()` from the snapshot, covers: `artwork_known` = game in the snapshot, `cover` = `cover.*` from the folder (optional) or `STEAM_IO_NOT_FOUND`, `artwork_refs` 0, `asset` `STEAM_IO_NOT_FOUND`, `artwork_owner` “local”. Registered in `local_library_create`. |
| `src/game_launch.c`, `src/game_launch.h` | `local` branch: `prepare_local_locked` (modelled on `prepare_epic_locked` without account/overlay/exchange code), `each_file` for `local` = directory walk (`local_games_walk`), `PROVIDER_LOCAL` admitted in `game_launch_prepare/start` (when `ops->local_info`), new optional `GameLaunchOps.local_info`. |
| `src/ui_bridge_net.c` | `gl_locate`: `PROVIDER_LOCAL` → `local_library_locate`; `gl_installed`: appends present local games (so profiles.lst does not lose them); `gl_local_info`; `ui_bridge_net_set_local(LocalLibrary*)`; bridge operations `local_scan`, `local_rescan`, `local_status`. |
| `src/ui_bridge.c`, `src/ui_bridge.h`, `src/ui_model.h` | `accounts_known` always with the `PROVIDER_LOCAL` bit; local entries added to the installed table (`InstallScanEntry`, state `INSTALL_INSTALLED`, `target_id`); intent `UI_INTENT_LOCAL_RESCAN`; Cloud before/after start skipped for `local`; install/verify/move/uninstall actions unavailable for `local`; model `UiLocal {feature, scanning, games, roots, last_error}`. |
| `src/ui_screens.c`, `src/ui_screens_system.c` | Local game details: “Cloud” block = “Unavailable for local games” („Niedostępna dla gier lokalnych”), no “Uninstall/Verify files/Move” („Odinstaluj/Sprawdź pliki/Przenieś”); empty library: “…or copy games to the Games folder on a USB drive” („…albo skopiuj gry do folderu Games na USB”); library menu row “Refresh local games”; launch screen — Cloud steps as “skipped” („pominięte”). |
| `src/download_manager.c` | Guard: every job (install, verify, update, move, uninstall) for `PROVIDER_LOCAL` → `-1`/`ENOTSUP` (never touches local game files). Stage 2 (§11): separate `DL_OP_LOCAL_*` jobs only through `download_enqueue_local`. |
| `src/app_paths.c/.h` | `APP_PATH_LOCAL` = `<private root>/local` (created at startup, `0777` so FTP can copy into it; only when the root is in `/data`). Migration of the old root skips `local` at level 0 (does not copy, does not delete — it stays like an unknown entry). |
| `src/diagnostics.h/.c` | Event `DIAG_LOCAL_SCAN` (“local.scan”), codes in §6. |
| `src/video_ps5.c` | Creation of `local_library_create(app_paths_private_root(), network)` after Epic; `ui_bridge_net_set_local`; destruction on exit. |
| `Makefile` / `scripts/native_app.py` (source list) | New `.c` files. |
| `tests/local_games_harness.c`, `tests/test_local_games.py` (**new**) | §7. |
| `tests/game_launch_harness.c`, `tests/test_game_launch.py` | `local` cases (§7). |
| `tests/ui_bridge_harness.c`, `tests/test_ui_bridge.py` | Local account “known”, installed entries, no Cloud, “Refresh” intent. |
| `docs/LOCAL_GAMES_VERIFICATION.md` (**new**), `PROGRESS.md` (log) | Acceptance: host tests + PS5 trial §8. |

## 2. Sources and scan (`local_games.c`)

### 2.1 Roots

| # | Root | Condition | Medium key in the id |
| --- | --- | --- | --- |
| 0 | `<private root>/local` (`APP_PATH_LOCAL`, usually `/data/ps5pcgamelauncher/local`) | directory exists, root in `/data` (without the `/data` grant it is neither created nor scanned; the `app_paths_migrate` migration never copies or deletes it) | `data` |
| 1–8 | `<mount>/Games` for a USB `StorageTarget` with status `READY`, `READ_ONLY` or `FULL` | `Games` matched case-insensitively (`storage_name_compare_fold`) | `usb` |

- The USB slot (`usb0`…`usb7`) is **not** part of the key — the same stick in another port gives the same ids (profile,
  favourites and playtime stay).
- Names skipped at the game-folder level: starting with `.`, `$RECYCLE.BIN`, `System Volume Information`,
  `ps5pcgamelauncher`, `ps5steam` (our installations), names failing `storage_name_component_check` (counter
  `invalid_names`).
- Symbolic links (`lstat`) are skipped at every level (exFAT has none; `/data` may).

### 2.2 Limits (explicit)

```c
#define LOCAL_GAMES_MAX 512u          /* folderów gier w jednym skanie (wszystkie korzenie) */
#define LOCAL_ROOT_ENTRIES_MAX 4096u  /* wpisów czytanych z jednego katalogu korzenia */
#define LOCAL_DEPTH_MAX 6u            /* poziomów pod folderem gry (jak PC5_DEPTH) */
#define LOCAL_WALK_ENTRIES_MAX 50000u /* wpisów odwiedzanych w jednym folderze gry */
#define LOCAL_EXE_MAX 64u             /* kandydatów .exe zbieranych w folderze */
#define LOCAL_PE_PARSE_MAX 8u         /* kandydatów z najwyższą punktacją wstępną czytanych przez pe_parse */
#define LOCAL_NAME_MAX CONTRACT_MAX_NAME_UTF8_BYTES /* nazwa gry */
#define LOCAL_REGISTRY_MAX 4096u      /* kluczy w local-ids.bin (numery nigdy nie wracają do puli) */
#define LOCAL_KEY_MAX 772u            /* "usb/" + nazwa folderu (≤ 255 UTF-16 → ≤ 765 B UTF-8) + NUL */
#define LOCAL_COVER_MAX (2u*1024u*1024u) /* cover.* (opcjonalnie) */
```

(Code comments as in the source, in Polish: game folders per scan (all roots); entries read from one root directory;
levels below a game folder (like `PC5_DEPTH`); entries visited in one game folder; `.exe` candidates collected per folder;
top pre-scored candidates read by `pe_parse`; game name; keys in `local-ids.bin` (numbers never return to the pool);
`"usb/"` + folder name + NUL; optional `cover.*`.)

Exceeding a limit does not abort the scan: the folder or entry is skipped, a counter in `LocalScanStats` grows and goes
to diagnostics as an aggregate. The scan checks `atomic_int *cancelled` per directory (app shutdown, “Refresh” during
the scan).

### 2.3 Game folder inspection

`local_games_inspect(dir, folder_name, cancelled, LocalGame *out, LocalScanStats *st)`:

1. **Walk** (iterative, path stack in `memory_alloc`, depth ≤ `LOCAL_DEPTH_MAX`): sums file sizes
   (`size_bytes`, `size_complete=0` when the entry limit was exceeded — the UI then shows “Size unknown” („Rozmiar nieznany”), not
   an understated number), collects relative `*.exe` paths (case-insensitive) up to `LOCAL_EXE_MAX`; helper folders
   (the `TOOL_DIRS`/`ANTICHEAT_DIRS` list from `pe_image.c` via `pe_classify_path` on the path) are not excluded from the size
   sum, only their `.exe` files get a role ≠ game.
2. **Pre-scoring** (without reading files) — rules written from scratch, modelled on PC5:
   - `pe_classify_path` role: `TOOL`/`ANTICHEAT`/`THIRD_PARTY` → candidate rejected (`-1000`), `LAUNCHER` −40;
   - `-shipping` in the name +60 (Unreal: `Binaries/Win64/<X>-Win64-Shipping.exe`);
   - similarity to the folder name (normalized comparison: ASCII letters/digits only, lower case; equal +40,
     one contains the other +20);
   - depth: −5 per level;
   - size: > 1 MiB → +6·⌊log2(MiB)⌋, ≤ 1 MiB −20 (a stub that starts the real program).
3. **PE header** for the `LOCAL_PE_PARSE_MAX` best: `pe_reader_file` + `pe_parse`. Not PE / error → rejected;
   `is_dll` → rejected; `arch` ∉ {32, 64} → rejected; `subsystem == CONSOLE` −30; `arch == 64` +10;
   `PE_IMPORT_ANTICHEAT` or a “third party” import → rejected with a reason.
4. **Choice**: highest score; tie → smaller depth → larger file → byte order of the path
   (deterministic). A sole candidate with the `LAUNCHER` role (e.g. only `editor.exe`) is admitted (like PC5's “lone
   program”). No candidate → the game **is** in the library with `exe[0]==0` and `problem=LOCAL_PROBLEM_NO_EXE`; details:
   “The game program was not found — choose the file in the game profile.” („Nie znaleziono programu gry — wybierz plik w profilu gry.”); start ends with `GAME_LAUNCH_E_EXECUTABLE`
   (the profile editor lets the player point to the `.exe` manually: `game_launch_list_files` for `local` uses the same
   walk).
5. **Name**: folder name → control characters to spaces, invalid UTF-8 → `?`, spaces trimmed, ≤ `LOCAL_NAME_MAX`
   on a character boundary (like `clean_name` in `runtime_prospero.c`). `_` stays (we do not guess).

The scan **does not write** the `.exe` choice into the profile — only `prepare` does that (as for Steam/Epic: detection →
`game_profile_apply_detection`), so the player's manual choice (`GAME_OVERRIDE_EXECUTABLE`) always wins.

### 2.4 Structures

```c
enum {LOCAL_ROOT_DATA=0,LOCAL_ROOT_USB=1};
enum {LOCAL_PROBLEM_NONE=0,LOCAL_PROBLEM_NO_EXE=1,LOCAL_PROBLEM_UNSUPPORTED=2 /* anti-cheat / launcher wydawcy */};
typedef struct {
    uint32_t id;                    /* GAME_ID(PROVIDER_LOCAL,n) */
    uint32_t target_id;             /* STORAGE_ID_INTERNAL / STORAGE_ID_USB(slot) */
    uint8_t root_kind,arch,problem,size_complete;
    uint64_t size_bytes;
    char dir[STORAGE_PATH_MAX];     /* absolutna ścieżka folderu gry (nigdy w logach) */
    char exe[PE_PATH_MAX];          /* względna, '/'; "" brak */
    char name[LOCAL_NAME_MAX+1];
} LocalGame;
typedef struct {
    uint32_t roots_scanned,roots_absent,folders,games,no_exe,unsupported,invalid_names,skipped_symlinks,
             limit_games,limit_entries,limit_exe,duplicates,registry_new,registry_full;
} LocalScanStats;
typedef struct {LocalGame *games;uint32_t count;uint32_t generation;LocalScanStats stats;} LocalGameTable; /* sort po id */

int local_games_scan(const StorageTargetList *targets,const char *data_root,LocalRegistry *registry,atomic_int *cancelled,
                     LocalGameTable *out);          /* 0; -1 errno (ENOMEM, ECANCELED); out->games z memory_alloc */
void local_games_table_free(LocalGameTable *t);
const LocalGame *local_games_find(const LocalGameTable *t,uint32_t id);   /* bsearch */
int local_games_walk(const char *dir,LocalVisit visit,void *ctx,atomic_int *cancelled); /* te same limity; dla game_launch */
int local_games_to_apps(const LocalGameTable *t,ContractApp **apps,uint32_t *count);   /* app_type 0, has_playtime 0 */
```

(Code comments in Polish: anti-cheat / publisher launcher; absolute game folder path (never in logs); relative, `'/'`,
`""` = none; sorted by id; `out->games` from `memory_alloc`; the same limits, for `game_launch`.)

Memory: `LocalGame` ≈ 2.4 KiB → 512 games ≈ 1.2 MiB from `memory_alloc` (the counter returns to zero after `table_free`).

## 3. Game identifier

- **Key**: `"<data|usb>/"` + folder name case-folded like `storage_name_hash_fold` — exFAT is case-insensitive,
  so `Games/Foo` and `Games/FOO` are the same game. The relative path is just the folder name (games lie
  exactly one level below the root).
- **Number**: `n0 = FNV-1a32(key) & 0x0fffffff` (0 → 1). The `local-ids.bin` registry (PrivateStore, 0600, atomic write:
  header `"LCID"`, version 1, `count` u32 LE, entries `{u32 n, u16 len, key}`; file ≤ 4 MiB, each entry checked: n in 1…2^28−1, unique, UTF-8 key ≤ `LOCAL_KEY_MAX`) maps key ↔ number.
  - known key → its number (stable, even if a collision appeared later);
  - new key, `n0` free → `n0`; taken by another key → **probing** `n_k = FNV-1a32(key + "#" + k) & 0x0fffffff`,
    k = 1…16, then linearly `+1` (skipping 0); `duplicates`/collision counter in the statistics;
  - registry full (`LOCAL_REGISTRY_MAX`) → game skipped (`registry_full`, diagnostics), never a shared number.
- Registry unreadable/corrupted → work on an empty registry in RAM (numbers = `n0`, i.e. the same as with the registry in
  the absence of collisions), writing does not overwrite the corrupted file (it stays as `local-ids.bin.bad`); diagnostics code 7.
- The same key twice in one scan (the same folder on two sticks, or `usb0`+`usb1`) → the first in root order
  (data, usb0…usb7) is taken, the rest skipped (`duplicates`). A folder in `/data/…/local` and on
  USB are **different** games (different keys) — on purpose: the copy on the console has its own profile.
- **Stage 2 (§11.4)**: “Move…” re-keys the registry entry (`local_registry_rekey`) — the moved game keeps its number, hence
  `GAME_ID`, profile, favourites, prefix and playtime; “Copy to console” creates a new key and a new number (a separate game).
- File stem: `local-<n>` (`game_id_stem`), Wine prefix `prefixes/local-<n>`, profile `profiles/local-<n>.bin`.

## 4. Library and thread (`local_library.c`)

- `local_library_create(private_root, NetworkClient*)`: registers `provider_local_ops()`, loads the registry, creates
  `APP_PATH_LOCAL`, starts the thread (256 KiB stack). The first scan runs immediately.
- Loop (5 s tick, `pthread_cond_timedwait`): `storage_targets_presence` (only `stat`/`statfs` of the mount point and
  the read-only flag — **without** the write probe, which only `download_manager` does; `generation` also changes on a
  different `st_dev` or medium size in the same slot, never on FULL↔READY) → on a `generation` change
  or the `LOCAL_CMD_RESCAN` command → scan → snapshot swap under the mutex → `local_games_to_apps` →
  `network_catalog_attach(c, PROVIDER_LOCAL, apps, n)` (0 games → the part disappears; with no other parts the library
  returns to the “no library” state). `EAGAIN` from attach → retry on the next tick.
- **USB removed**: (a) between scans — the next tick sees the `generation` change and the games disappear; (b) during a scan —
  `opendir/stat` return an error, the folder is skipped, the scan ends normally; (c) during a game — as for a USB
  installation today (prospero-win); (d) `local_library_locate` checks `stat(dir)` and the scan's `st_dev` before returning 0,
  otherwise 3 (“The game's storage is unavailable.” („Nośnik z grą jest niedostępny.”)) — a namesake on another stick in the same slot will not be launched;
  (e) a `readdir` error during the game-folder walk → folder skipped in this scan (no partial size marked
  as complete and no “no program” verdict).
- API (all non-blocking, snapshot under the mutex):
  - `int local_library_locate(LocalLibrary*,uint32_t id,char *dir,size_t cap)` → 0 / 1 unknown / 3 medium unavailable;
  - `int local_library_info(LocalLibrary*,uint32_t id,LocalGame *out)` → copy of the entry (exe, arch, problem, size);
  - `unsigned local_library_scan_entries(LocalLibrary*,InstallScanEntry *out,unsigned cap)` → “installed” entries
    (`state=INSTALL_INSTALLED`, `record=0`, `target_id`, `size_on_disk` = `size_bytes` when `size_complete`, otherwise 0
    + unknown-size flag);
  - `int local_library_command(LocalLibrary*,int cmd)` (`LOCAL_CMD_RESCAN`);
  - `void local_library_status(LocalLibrary*,LocalStatus*)` (`scanning`, `games`, `roots_usb`, `last_scan_utc`,
    `revision`, aggregate statistics).
- Metadata: no `metadata-local.bin` in the MVP (the local library is always current after a scan, startup takes <1 s for
  a typical 5–20 games). Playtime: `has_playtime=0` (no data ≠ 0); “Recently played” („Ostatnio grane”) from the profile works as for the others.

## 5. Game start (`game_launch.c`)

`game_launch_prepare(ops, id)` for `PROVIDER_LOCAL` (when `ops->local_info`) → `prepare_local_locked`:

| Stage | Local game |
| --- | --- |
| 1 RUNTIME | as Epic (requires `/data`, runtime OK) |
| 2 INSTALL | `ops->locate` → directory; 3 → “The game's storage is unavailable.”; no install record (not required) |
| 3 LICENSE | skipped (no account); `problem==UNSUPPORTED` → `GAME_LAUNCH_E_UNSUPPORTED` “unsupported: needs the publisher's launcher or anti-cheat” („niewspierane: wymaga launchera wydawcy albo anti-cheat”) — unless the player chose a file in the profile (`GAME_OVERRIDE_EXECUTABLE`): then the imports of the chosen file are assessed (stage 4) |
| 4 EXECUTABLE | `ops->local_info` → the scan's `exe` (confidence 1) or the profile override; `collect_files` via `local_games_walk` (SDL/Unity/Rewired markers, `ddraw.dll`, `steam_api*.dll`); `pe_parse`; `game_profile_apply_detection` |
| 5 DRM | **skipped** in the MVP (SteamStub on a copy from a PC: reported as DRM from the profile detection; no unwrapping — it would require writing a copy next to the game on USB) |
| 6 STEAMWORKS | **skipped** (gbe needs an AppID: `steam_appid.txt` — outside the MVP; a game with `steam_api` may not start — a trial determines compatibility) |
| 7 PREFIX | as Epic (`prefixes/local-<n>`), `prefix_registries` |
| 8 PROFILE | `build_spec` (`install_dir` = folder on USB/`/data`), `runtime_profile_render/install` |

`game_launch_start`: the generic path (no Epic, no Steam presence). `game_launch_finish`: `merge_session` (compatibility
from the session result) as for Steam. `game_launch_release/forget`: not applicable (we write nothing in the game folder).
`game_launch_list_files` (`.exe` choice in the profile editor): `local` branch via `local_games_walk`.
`game_launch_profiles_cleanup`: `gl_installed` also returns present local games, so their entries in `profiles.lst` stay
(unplugged USB → the entry drops out, the next start adds it back first — as today for USB installations).

`GameLaunchOps` gets:

```c
/* Local games (docs/LOCAL_GAMES.md; NULL: local games are not launched): the scan's entry of id (exe, arch, problem). 0 or -1. */
int (*local_info)(void *context,uint32_t id,char *exe,size_t capacity,uint8_t *arch,uint8_t *problem);
```

## 6. Diagnostics

New event `DIAG_LOCAL_SCAN` (“local.scan”, INFO). Only codes and aggregates — **no folder names, game names,
paths or volume labels**.

| `result` | Meaning | `error_number` |
| --- | --- | --- |
| 1 | scan started (reason) | 1 startup, 2 media change, 3 “Refresh” |
| 2 | scan finished | number of games (≤ 512) |
| 3 | root skipped | errno (`ENOENT` no `Games`, `EIO`, `ENXIO` …) |
| 4 | `LOCAL_GAMES_MAX` limit | number of skipped folders |
| 5 | entry / depth limit in a game folder | number of such folders |
| 6 | duplicate keys | count |
| 7 | registry unreadable | errno |
| 8 | registry: write failed | errno |
| 9 | registry full | number of skipped games |
| 10 | folders without a game program | count |
| 11 | invalid names / links skipped | count |
| 12 | `network_catalog_attach` failed | errno |
| 13 | scan cancelled | 0 |
| 14 | local games outside the installed table (`UI_INSTALLED_MAX` = 256 shared with Steam/Epic installations; change of count) | count |
| 40–44 | "Network access" (1.4.5): start failed / started / socket error / stopped / stop requested for game launch — [LAN_ACCESS.md](LAN_ACCESS.md) §4 | errno or number of files |

Local game start: the existing `runtime.stage/failed` (800–849) unchanged; an additional `DIAG_RUNTIME_STAGE` code **861**
`DIAG_LOCAL_PREPARED` “local game prepared” (`error_number` = `root_kind`: 0 `/data`, 1 USB, 2 extended storage `/mnt/ext*` — [EXTENDED_STORAGE.md](EXTENDED_STORAGE.md); 851–860 are taken — checked 2026-10-29).

## 7. Tests (host)

`tests/test_local_games.py` (C harness with ASan/UBSan, `storage_targets_set_roots_for_test(tmp/data, tmp/mnt, 0)`,
PE programs from `tests/make_test_pe.py`):

1. `test_scan_usb_games_folder` — `usb1/Games/{A,B}` → 2 games, `target_id=STORAGE_ID_USB(1)`, names from folders, sorted by id.
2. `test_scan_data_local_folder` — `<private>/local/C` → game with `root_kind=data`.
3. `test_games_folder_case_insensitive` — `GAMES/`, `games/` recognized.
4. `test_skips_system_and_own_folders` — `$RECYCLE.BIN`, `.hidden`, `ps5pcgamelauncher`, `System Volume Information` skipped.
5. `test_folder_without_exe_listed_with_problem` — folder with only `.txt` files → `problem=NO_EXE`, `exe=""`.
6. `test_rank_prefers_shipping_over_stub` — `X.exe` (200 KiB stub) + `Binaries/Win64/X-Win64-Shipping.exe` (3 MiB) → Shipping.
7. `test_rank_rejects_uninstaller_crash_launcher_tools` — `unins000.exe`, `CrashReporter.exe`, `UnityCrashHandler64.exe`,
   `vc_redist.x64.exe`, `_CommonRedist/…` → the game program is chosen; only `Launcher.exe` → chosen as the sole one.
8. `test_rank_rejects_non_pe_and_dll_and_arm64` — an `.exe` that is text, a DLL with the `.exe` extension, ARM64 → rejected.
9. `test_rank_prefers_name_like_folder_and_shallow` — tie broken by name, then depth, then size.
10. `test_depth_and_entry_limits` — `.exe` at depth 7 not found; 50,001 entries → `size_complete=0`, counter 5.
11. `test_games_limit` — 513 folders → 512 games + statistics.
12. `test_symlinks_skipped` — a link to a directory and to an `.exe` skipped.
13. `test_id_stable_across_slot_and_rescan` — the same folder in `usb0`, then `usb3` → the same id; rescan → the same id.
14. `test_id_case_fold` — `Foo` and `FOO` → the same id; in one scan → duplicate skipped.
15. `test_id_collision_probe` — forced collision (test hash hook) → different numbers, both persistent after reloading the registry.
16. `test_registry_corrupt_and_full` — corrupted file → work in RAM, `.bad`; full registry → game skipped, code 9.
17. `test_usb_removed_mid_scan` — a test hook removes the directory during the walk → the scan finishes, game skipped, no leak.
18. `test_names_cleaned` — control characters, invalid UTF-8, name > limit → cleaned on a character boundary.
19. `test_no_writes_in_game_folder` — after the scan and `local_games_walk` the game tree is byte-for-byte identical and `mtime` unchanged.
20. `test_memory_returns_to_zero` — `memory_stats()` — the in-use counter returns to its pre-test value after `table_free`/freeing the registry.
21. `test_diagnostics_have_no_names` — captured `diag_emit` calls contain only numbers (no bytes of names/paths).

`tests/test_library_merge.py`: the `PROVIDER_LOCAL` part alone and with Epic (tab, `provider_games[3]`).

`tests/test_game_launch.py`: `test_local_prepare_builds_profile_from_usb_dir` (Z:\mnt\usb1\Games\X\…),
`test_local_profile_override_wins`, `test_local_drive_missing` (locate 3 → `NOT_INSTALLED`/ENODEV),
`test_local_no_exe` (`E_EXECUTABLE`), `test_local_unsupported`, `test_local_without_ops_refused` (`local_info` NULL →
`E_UNAVAILABLE`), `test_local_no_steamworks_no_unwrap` (game folder unchanged).

`tests/test_ui_bridge.py`: local account always “known” (no sign-in prompt), local game “Installed · USB N”,
Cloud skipped at start, remove/verify actions unavailable, the “Refresh” intent invokes the operation,
a library with only local games is usable (`network_library_usable`).

`tests/test_download_manager.py`: jobs for `PROVIDER_LOCAL` → `ENOTSUP`.

UI preview (`make preview-ui2`): scenes with changes — local game details (new scene), empty library (text),
library menu („Odśwież gry lokalne”), tabs with “Local”. Golden images are not updated at night — the list
of changed PNGs goes into the report.

## 8. PS5 trial (acceptance criteria)

Preparation: an exFAT stick with `Games/<game A>` (a simple DirectX 9/11 game without DRM, e.g. a free one from itch.io) and
`Games/<game B>` (Unreal with `-Shipping.exe` or Unity with `UnityCrashHandler64.exe`); a third game via FTP to
`/data/ps5pcgamelauncher/local/<game C>`.

| # | Trial | Criterion |
| --- | --- | --- |
| L1 | App start **without** Steam and Epic **accounts**, stick inserted | Library shows A, B, C; “drive” logo on covers; no sign-in prompt |
| L2 | Tabs with Steam or Epic signed in | “Local” tab with counter 3; L1/R1 switch tabs |
| L3 | Details of B | Name from the folder, “Installed · USB N”, size, Cloud “Unavailable…” („Niedostępna…”); no “Uninstall” |
| L4 | Start A from USB | Game starts (`Z:\mnt\usbN\Games\…`), after exit compatibility saved, “Recently played” set |
| L5 | Start B | `-Shipping.exe` / Unity program chosen (not the crash handler) — check in the profile editor |
| L6 | Start C from `/data` | Game starts |
| L7 | Removing the stick with the library open | A, B disappear within ≤ 10 s, C stays, app stable; re-inserting → they come back with the same ids (favourite A is still a favourite) |
| L8 | Stick in another port | Same ids (profile of A with previous settings) |
| L9 | “Refresh local games” after adding a folder via FTP | The new game appears |
| L10 | Logs (`make capture`) | Only `local.scan` with codes and numbers — no names/paths |

Check off in `PROGRESS.md` only after L1, L4, L7 and L10 with the build and date recorded.

## 9. Decisions and risks

- **Play in place, no copying** (MVP): zero risk of data loss, immediate; downside — the stick must be
  inserted, and loading speed depends on USB. “Copy to console” is the next step (`download_manager` queue,
  read-back verification as in PC5 §1.1 item 5).
- **No accounts = no prompt**: `accounts_known` always contains `PROVIDER_LOCAL`; `provider_online` for `local` = 0
  (nothing network-related is offered).
- Games requiring a publisher launcher, anti-cheat or the Steam client (`steam_api` without gbe) may not work — we detect
  what we can (role/imports) and show a message, not a promise.
- Games with `steam_api.dll`: no Steamworks layer in the MVP. Next step: `steam_appid.txt` → AppID → the existing gbe
  layer (`steamworks_layer.c`) with a DLL copy in the prefix instead of writing to USB.
  **1.2.0 (item 33b):** the layer for an owned copy of a Steam game is now available, but it writes into the copy's folder (as
  PC5 does) — the only exception to the rule "no automatic step writes in the game folder", so only on the player's explicit
  request: the profile line `PW_LOCAL_STEAM=1` (`0` puts it back, without the line nothing changes;
  [STEAMWORKS_LAYER.md](STEAMWORKS_LAYER.md) "Local copies of Steam games"). The variant with the DLL in the prefix
  (steamclient mode through the prefix registry) remains the next step.

## 10. Implementation status (2026-10-29, host only)

Implemented according to §1–§7, with differences:

- **“Refresh local games”**: instead of a separate library menu row, the existing “Refresh library” („Odśwież bibliotekę”; since
  2026-10-30 “Sync libraries…”, [STEAM_LIBRARY_SYNC.md](STEAM_LIBRARY_SYNC.md)) also sends
  `UI_INTENT_LOCAL_RESCAN` (when the “Local” thread is running) — one command refreshes all platforms; having no accounts no longer
  gives the “unavailable” („niedostępne”) message. Model: `UiLocal` (`feature`, `scanning`, `ready`, `games`, `roots_usb`, `no_exe`,
  `unsupported`), bridge operations `local_status`/`local_rescan`.
- **Local game details**: the “Cloud” block = “Unavailable” („Niedostępna”) (the full sentence did not fit in the column), no
  “Cloud” („Chmura”) row, no “Manage…” („Zarządzaj…”), “Update” („Aktualizuj”) or the □ hint; □ does not open the management menu.
- **Installed table**: `net_install_table` merges a copy of the download manager's table with the `local_library_scan_entries` entries
  (one combined revision); `net_launch_cleanup` waits for the first scan so that `profiles.lst` does not lose local games.
  The table is not created before the download manager's first scan (review 2026-10-29: the local part alone caused
  `titles_keep` to remove retained titles of installed games of a signed-out provider). Local games that do not fit
  in the table (256) are counted (`UiLocal.overflow`, diagnostics code 14), and their details say “Installed games limit reached — this
  game cannot be launched.” („Limit zainstalowanych gier: tej gry nie można uruchomić.”).
- **Start from a tile** (`--exit-after-game`): a local game waits (up to `UI_NET_AUTO_LAUNCH_WAIT_MS`) for the first “Local”
  scan and for the game to be attached to the catalogue (`network_owns_app == 1`) — another provider's catalogue is not enough.
- **`local_library_create(private_root, local_dir, attach, ctx, tick_ms)`** — an `attach` callback
  (in the app `network_catalog_attach`, `video_ps5.c`) instead of a `NetworkClient` pointer (testable without the network client).
  Shutdown order: after the cover client (`provider_local.cover` reads the snapshot), before the account client.
- **Cover** `cover.jpg/.jpeg/.png` (≤ 2 MiB) from the game folder — implemented (`local_library_cover`), not tested on PS5.
- The `local-ids.bin` registry requires a `PrivateStore` directory (0700) — the app's private root; otherwise numbers live only in RAM
  (code 7), the same as with the registry in the absence of collisions.
- The thread checks media every 5 s via `storage_targets_presence` (review 2026-10-29: no write probe — only the
  download manager does that, every 10 s; nothing is written to the medium with games by the “Local” thread).

Host acceptance: LOCAL_GAMES_VERIFICATION.md.

## 11. Stage 2 (2026-10-29, host only): management, Steam data, covers, descriptions

Player feedback after the PS5 trial (`PROGRESS.md`, 2026-10-29 ~13:40): management (moving between media, deleting), covers
(“the search spins with no result”), game data (name, cover), game descriptions for all platforms. Descriptions: [GAME_DESCRIPTIONS.md](GAME_DESCRIPTIONS.md).

### 11.1 Bug: the cover picker spun forever

**Cause**: “Cover…” („Okładka…”) for a local game opened the cover picker, but `ui_bridge.c` (`custom_covers_poll`) reset the picker when
the game's provider was not “online” — and `provider_online` for `local` always returned 0. The screen (`ui_scr_cover_pick`) in the
`UI_PICK_NONE` state showed “Loading covers…” („Wczytywanie okładek…”) with a spinner that nothing ever ended. The same applied to every game of a provider
that was offline (Steam state 7, Epic reconnecting).

**Fix**: `artwork_online` — a local game can always list (its own `cover.*`, the public Steam CDN for its AppID, no account);
an offline provider yields the **“failed”** state (`pick_refused` → `UI_PICK_FAILED`, screen without a spinner). A local game's list:
`cover.*` + Steam artwork of the matched AppID + SteamGridDB grids for that AppID (when a key is saved; new optional hook
`ProviderOps.steam_appid`). A local game with no cover and no AppID: the thumbnail ends with `COVER_UNAVAILABLE` (placeholder with a letter
and the platform logo), never in a “loading” state. Regression test: `tests.test_ui_bridge` (scenario `local_stage2`, codes 4801–4806).

### 11.2 Game data: Steam AppID, name, cover

AppID sources (first wins): **“Remove match”** (Remove match) (no AppID) → **player's choice** (“Find game data…” („Wyszukaj dane gry…”)) →
**`steam_appid.txt`** in the folder root (`O_NOFOLLOW`, regular file ≤ 64 B, optional BOM and whitespace, 1–9 digits, 1…2^28−1)
→ **automatic search** by folder name. Name: the player's “Rename…” („Zmień nazwę…”) → store name of the matched AppID → folder name.

Automation (`game_meta.c`, “Game data” („Dane gier”) thread): one query at a time, at least 2 s apart, the public
`https://store.steampowered.com/api/storesearch/?term=<urlencoded>&l=english&cc=US` (no sign-in, pinned host, ≤ 256 KiB,
cJSON with a memory budget — `gog_json.c`). Query = folder name: `_`/`.` → space, without `[…]`, `(…)`, `{…}`, ≤ 128 B.
A match **only** when exactly one result of type `app` has a name equal to the query after normalization (ASCII lower case, no
punctuation and spaces, no ™ ® © ’ – „ ” and the blocks U+00A0–U+00BF, U+2000–U+206F, U+2100–U+214F); two equal or none → no
match (never guessing). A game with `steam_appid.txt` gets its name from `api/appdetails?appids=<id>&filters=basic&l=english`.
A negative result is saved with a timestamp (`checked_utc`) — retried after 7 days; a network error → RAM only, retried after 10 min.

Cover from the AppID (`provider_local.c`): thumbnail `cover.*` from the folder, otherwise `library_600x900.jpg`, then `header.jpg`
from the public `shared.fastly.steamstatic.com/store_item_assets/steam/apps/<id>/` (the existing `steam_native_asset`, no account);
large cover: `cover.*`, `library_600x900_2x.jpg`, `library_600x900.jpg`, `header.jpg`; background: `library_hero.jpg`. A change of
the match → `network_cover_invalidate` (RAM, cover files of all three kinds, change epoch for the UI); a manually chosen cover stays.

UI (a local game's “Manage…”, □ or a row in the details): **“Find game data…”** (keyboard with the current name → up to 10 store
results on the “Game data” („Dane gry”) screen `NAV_META`, △ searches again, ✕ selects), **“Rename…”** (empty restores the folder name),
**“Remove match”** (active with an AppID or a changed name: the folder name and local cover come back; it also blocks
`steam_appid.txt` and the automation). Details show the source (“Steam data (steam_appid.txt / matched automatically / chosen by you)”
(„Dane ze Steam (steam_appid.txt / dopasowano automatycznie / wybrane przez Ciebie)”), “Name changed by you” („Nazwa zmieniona przez Ciebie”)) — never the AppID itself in logs.

### 11.3 `local-meta.bin`

Private directory (`PrivateStore`, 0600, atomic write, lock `local-meta.lock`): `"LCMD"`, version 1, `count`, entries
`{u16 len, key, u32 appid, u8 source, u8 flags, u64 checked_utc, u64 updated_utc, u16 len, player name, u16 len, store
name}`, CRC-32 of the whole at the end. ≤ `LOCAL_META_MAX` = 512 entries (≤ the game limit), file ≤ 1 MiB; each entry checked (key
`data/…` or `usb/…`, UTF-8 without control characters, unique after case folding, `source` consistent with `appid`). Full
file: the oldest entry without a player choice is dropped (automation and negative results will come back by themselves); only player choices → `ENOSPC`. Corrupted
→ `local-meta.bin.bad`, start from scratch (diagnostics `local.scan` code 15; failed write code 16).

### 11.4 File management (only on the player's command)

`download_manager` jobs (`download_enqueue_local`), **not saved** in `downloads.bin` (old app versions read
the file unchanged; an interrupted job leaves only a working folder, removed later): `DL_OP_LOCAL_COPY` (“Copy to console”: USB
→ `<private root>/local/<folder>`), `DL_OP_LOCAL_MOVE` (“Move…”: medium choice as for Steam — the console or another USB,
`<mount>/Games` created if missing), `DL_OP_LOCAL_DELETE` (“Delete game…”, question “Delete the game from storage?” („Usunąć grę z nośnika?”)). Any other
kind of job for `PROVIDER_LOCAL` still → `ENOTSUP`. Progress, cancellation (△ in Downloads / “Cancel operation” („Anuluj operację”)) and errors
as for installations; texts: “Copy to console · Copying and validating” („Kopiowanie na konsolę · Kopiowanie i weryfikacja”), “Move game” („Przenoszenie gry”), “Delete game” („Usuwanie gry”).

Flow (`job_local`, `local_manage.c`):

1. Game folder from the “Local” snapshot; **refusal** (`DL_ERR_INTERNAL`, diagnostics 4230) when it is not exactly
   `<root>/<one component>` for a recognized root (`<private>/local`, `<USB>/Games` of present media) or is
   a link.
   An offline installation under `<mount>/ps5pcgamelauncher/games` also qualifies if it has a valid `.ps5pcgl-offline` marker on the expected device.
   Deletion uses the work folder on that same device. The installer in `gameinstall` stays in place.
2. Copy/move: target ≠ source, medium ready, the target has **no** folder with that name (case-insensitive comparison) →
   otherwise `DL_ERR_EXISTS` “A folder with this name already exists at the destination” („Na nośniku docelowym jest już folder o tej nazwie”) (we never overwrite or merge).
3. Measurement (≤ 200,000 entries, depth ≤ 32; link, device, limit exceeded → `DL_ERR_PLAN`, the copy must be complete);
   space: `size + one block per file and folder + 64 MiB + the target's reserve` (60 GiB `APP_PATHS_CONSOLE_RESERVE` on the
   internal console storage, `STORAGE_EXT_RESERVE` on extended storage; since 1.4.2 every addition checked, sizes from the
   drive saturated) → otherwise `DL_ERR_SPACE`; the reserve is checked again before the copy's `rename`.
4. Copy to `<work folder>/.ps5pcgl-copy-<id>`, where the work folder (since 1.4.2) is the private `<private>/local` on
   `/data` and `<mount>/ps5pcgamelauncher` on a drive (the same file system, never the shared `<mount>/Games`): each file written, `fsync`, read back and
   compared with the source (size + SHA-256); any error or cancellation removes the working folder.
5. `rename` to the target name (conflict re-checked), then `local_library_placed`: a **move** re-keys the
   registry (`local_registry_rekey`: `usb/X` → `data/X`, the same number, so **the same `GAME_ID`**, profile, favourites, prefix
   and playtime stay; any number the scan managed to assign to the new key goes to `retired/<n>`) and the
   `local-meta.bin` entry; a **copy** gets a new number (its own profile, as in §3) and the player's choices (name, manual match).
6. Move: only now is the source renamed → `.ps5pcgl-trash-<id>` in the work folder of the source's drive (the game disappears from the library), then deleted without following
   links (a link is removed itself, never its target). Failed rename of the source → `DL_ERR_IO`, the copy stays (4233).
7. Delete: folder → `.ps5pcgl-trash-<id>` in the work folder of that drive, rescan, deletion (not interruptible — the game
   is already gone); leftovers are removed by the “Local” thread's start (`<private>/local`) and by every subsequent local
   job (the target's work folder) — only names of exactly that form (`.ps5pcgl-copy-`/`-trash-` + 8 hex digits). The
   source may be the `Games` folder of a drive whose app folder fails the write probe (`NOT_WRITABLE`): a copy to the
   console works.

**The Wine prefix and saves stay** with “Delete game” („Usuń grę”) (`prefixes/local-<n>`, `profiles/local-<n>.bin` are not touched). Since
2026-10-29 the question “Delete the game from storage?” has a third button **“Delete all”** („Usuń grę i dane”): after the folder is successfully deleted, the
Wine prefix, `prospero-win/profiles/local-<n>.profile` and our game profile are removed too (`DL_ENQUEUE_PURGE`, `game_launch_purge`;
[GAME_DATA_CLEANUP.md](GAME_DATA_CLEANUP.md)). The number in `local-ids.bin` always stays, so “Clear data of uninstalled games…” („Wyczyść dane odinstalowanych gier…”) in Settings
does not touch local games from the registry (including those from an unplugged stick). A game moved back to USB recovers the same number
(the same rekey mechanism).

### 11.5 Files

| File | Change |
| --- | --- |
| `src/steam_store.c/.h` (**new**) | Public Steam store: search, name and short description of an AppID, HTML cleanup, name normalization, matching |
| `src/local_meta.c/.h` (**new**) | `local-meta.bin` (§11.3) |
| `src/local_manage.c/.h` (**new**) | Measurement, copy with read-back verification, deletion without following links, root checks, cleanup |
| `src/game_meta.c/.h` (**new**) | “Game data” thread: descriptions with an on-disk cache, search, choose/rename/remove match, automation |
| `src/local_games.c/.h` | `steam_appid.txt`, folder key and name in `LocalGame`, `local_registry_rekey` |
| `src/local_library.c/.h` | Metadata in the scan (§11.2), change API, `local_library_source/placed`, re-keying in the thread |
| `src/provider_local.c`, `src/provider.h`, `src/provider_steam.c` | Steam covers by AppID, `steam_appid` hook, optional `description` |
| `src/download_manager.c/.h` | `DL_OP_LOCAL_*`, `DL_ERR_EXISTS`, `DownloadLocalOps`, `download_enqueue_local`, not saved in the queue |
| `src/network_client.c/.h`, `src/steam_backend.h` | `network_cover_invalidate`; a local game's cover list from SteamGridDB for its AppID |
| `src/ui_bridge*.c/.h`, `src/ui_model.h`, `src/app_shell.c/.h`, `src/navigation.c/.h`, `src/ui_screens*.c` | §11.1, a local game's “Manage…”, `NAV_META`, keyboard for name/query, delete question, description in the details |
| `src/video_ps5.c`, `src/diagnostics.c/.h`, `scripts/ps5.py` | “Game data” thread, `DownloadLocalOps`, `game.meta` event, new modules excluded from the non-interactive payload |

### 11.6 Diagnostics (codes and numbers only)

`local.scan`: 15 `local-meta.bin` unreadable (errno), 16 write failed (errno), 17 key re-keyed after a move (0 / errno).
`download.state`: 4230 folder outside recognized roots, 4231 deletion leftovers remained (errno), 4232 `placed` failed (errno),
4233 the move source could not be deleted (errno). `game.meta` ([GAME_DESCRIPTIONS.md](GAME_DESCRIPTIONS.md) §5): 3/4
search (number of results / −code), 5/6/7 automation (matched: kind / none: number of results / error: −code), 10/11 player change
(kind / errno). Never: names, queries, AppIDs, paths.

### 11.7 Limitations and risks

- `fsync` + read-back may hit the system cache (it does not guarantee reading from the medium); it detects write errors and source
  changes during the copy, not corruption of the medium itself after the fact.
- Copying a large game from USB to `/data` takes long (USB speed); pause/cancel restarts the copy from scratch.
- A scan during a copy may briefly assign the copy a new number — `rekey` withdraws it (§11.4 item 5).
- Downloading artwork and descriptions of matched games depends on public Steam addresses (no sign-in); automatically matched
  names may be in English — the player changes them with “Rename…”.

## 12. Offline installers and launch scripts

A game ZIP in `Games/` on USB, in `/data/ps5pcgamelauncher/local/`, at the root of a USB drive or in `/data` appears under **Offline installers**.
Games can also be installed from a matching `setup_*.exe` and `setup_*-N.bin` set in `gameinstall/` on an exFAT drive.
See [Offline installers](OFFLINE_INSTALLERS.md) for details.

A local game's profile can select a `.bat` or `.cmd`. If ranking finds no EXE, it can use the sole script in the game folder.
The launcher recognises `cd`, `cd /d`, `start ""`, `start /d`, a plain EXE command with arguments, quoting, `%~dp0` in paths,
`@echo off`, `rem` and `::`. A script the player selects without a working directory
override starts in its own folder, as with a double click in Explorer. The program and working directory must stay inside the game folder. Script arguments precede
profile arguments. Scripts with commands outside this grammar retain the previous launch behaviour and record a diagnostic code.
