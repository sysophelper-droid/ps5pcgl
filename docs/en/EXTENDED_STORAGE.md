# PS5 extended storage (M.2 and USB) as an install target

[Polska wersja](../EXTENDED_STORAGE.md)

Status: 2026-12-13, version 1.4.2 (task T2). Implemented and tested on the host; **not checked on the console** — the
project owner has no M.2 drive, other people will run the trial (list in `docs/EXTENDED_STORAGE_VERIFICATION.md`).
Module: `src/storage_targets.{h,c}` (detection, labels, reserve), used in `download_manager.c`, `local_games.c`,
`local_library.c`, `game_preset.h`, `game_launch.c` (diagnostic code). Complements [STORAGE_TARGETS.md](STORAGE_TARGETS.md).

## 1. Targets

| Index | Id (settings) | Mount | Games folder | Label (key) |
| --- | --- | --- | --- | --- |
| 9 | `STORAGE_ID_EXT(0)` = 32 | `/mnt/ext0` — USB drive formatted by the console as extended storage | `/mnt/ext0/ps5pcgamelauncher/games` | “Extended storage” (`storage.ext.extended`) |
| 10 | `STORAGE_ID_EXT(1)` = 33 | `/mnt/ext1` — M.2 SSD in the console's slot | `/mnt/ext1/ps5pcgamelauncher/games` | “M.2 SSD” (`storage.ext.m2`) |

The mapping `/mnt/ext1` = M.2 and `/mnt/ext0` = USB extended storage comes from Playden
(`src/steam/install_volumes.cpp`, described in the private research notes). Kind `STORAGE_KIND_EXT` = 3, `slot` = N of
`/mnt/extN`. `STORAGE_TARGET_MAX` grows from 9 to 11 (`GAME_PRESET_MOUNTS`, `UI_TARGET_MAX` follow it). Ids are stable,
so a remembered default drive (`prefs.default_target`) works without migration. A label never contains a volume name.

`storage_kind_drive(kind)` = USB or extended storage: “a drive other than `/data`”. Every place that used to ask for
`STORAGE_KIND_USB` uses this condition (local games, their roots in copy/move jobs).

## 2. Detection

As for USB ([STORAGE_TARGETS.md](STORAGE_TARGETS.md), “Detection”), with two differences:

1. Strict mode: the `st_dev` of `/mnt/extN` must differ from `/mnt` — an empty directory without a drive is `ABSENT` (`ENXIO`).
2. **Write probe only in our own folder.** Extended storage is the console's drive (PS5 games, its database), so nothing
   but `ps5pcgamelauncher/` appears in its root: the folder is created (`mkdir 0777`) by the first probe and the probe
   file `.ps5pcgl-probe-<pid>` is written inside it (USB: in the root while the folder does not exist). A folder that is a
   file or a link → `NOT_WRITABLE` (`ENOTDIR`, never through a link); no write permission → `NOT_WRITABLE`
   (`EACCES`/`EPERM`); `ENOSPC`/`EDQUOT` → `FULL` (games stay visible). On extended storage only the name
   `ps5pcgamelauncher` counts — a `ps5steam` folder (the pre-item-67 fallback, USB only) is foreign there and used neither
   for the probe nor as the games folder. Descriptor details: section 9.

The file system type is unknown (probably UFS/the console's own, not exFAT). `exfat` → EXFAT, `ufs`/`pfs`/… → POSIX,
anything else → UNKNOWN — all accepted; FAT → `UNSUPPORTED`, `MNT_RDONLY` → `READ_ONLY`. The rename hook
`app_paths_rebrand_mount` (item 67) does not apply to `/mnt/ext*`: old versions never wrote there.

`storage_targets_presence` (readers, local games every 5 s) writes nothing — on extended storage too.

`storage.target` diagnostics: `result = index×100 + state×10 + type`, so `/mnt/ext0` is 900–999, `/mnt/ext1`
1000–1099; `error` = free GiB or `errno`. No paths or names.

## 3. Space reserve

| Drive | Reserve (native app) | Reason |
| --- | --- | --- |
| `/data` | `APP_PATHS_CONSOLE_RESERVE` = 60 GiB | the console refuses writes at ~50–60 GB “free” |
| `/mnt/ext*` | `STORAGE_EXT_RESERVE` = 16 GiB | the console's drive; how much the system keeps for itself is unknown (cautious assumption to check on the PS5) |
| `/mnt/usbN` | 0 | the drive is ours only |

`storage_target_reserve(t)` returns the reserve by kind; `storage_target_usable` = free − reserve. The reserve counts
everywhere the `/data` reserve counted before: the default drive choice (`storage_targets_default`), the space check of
“Install”/“Move…” in the UI bridge, the download manager's `console_reserve` (Steam install, Epic and GOG `spec.reserve`,
game move, local game copy/move). Outside the native app (host tests) the reserve is 0; `storage_targets_set_ext_reserve`
sets it in tests.

## 4. File names

Unchanged: the exFAT + Windows rules (`storage_name_component_check`, `storage_relative_path_check`) apply to every path
below a game folder on every drive. The extended storage file system is unknown, and these rules are the common safe
subset (exFAT, UFS, Wine): no `<>:"/\|?*`, control characters, trailing space/dot, reserved names, at most 255 UTF-16
units per name and 1023 bytes per path. A game moved from the M.2 to a USB exFAT drive therefore never hits a name exFAT
refuses.

## 5. Where it works

| Feature | How |
| --- | --- |
| New install (Steam, Epic, GOG) | target `STORAGE_ID_EXT(n)` like any other; `install_game_dir(<games>)` |
| “Move…” (provider games) | `install_move_ex` between any two targets; the destination's reserve in the space check |
| Local games | `<mount>/Games` (any case) on `/mnt/ext*` scanned like on USB; “Move…”/“Copy to console”/removal accept this root |
| Drive label in the details | `storage_target_label` → “M.2 SSD” / “Extended storage” (PL “Dysk SSD M.2” / „Pamięć rozszerzona”) |
| Uninstall, clean-up after cancel, installed scan | loops over all targets (`STORAGE_TARGET_MAX`) — no code change |
| Presets (export/import) | `<mount>/ps5pcgamelauncher/presets` on `/mnt/ext*` too |
| Cloud saves | do not depend on the drive: saves live in the Wine prefix on `/data` |

Local game ids: `LOCAL_ROOT_USB` means “a `Games` folder on a drive other than `/data`” — one key space for USB and
extended storage, so a game moved from USB to the M.2 keeps its number (profile, playtime, cover).

## 6. Launch

The game path reaches the runtime with no allowlist of mounts: `runtime_windows_path` turns `/mnt/ext1/…` into
`Z:\mnt\ext1\…` (drive `Z:` = `/`), and the L2 profile (`C:\…\steamapps\common\<installdir>`) is a link in the prefix to
the same folder. Review: in `src/` the only comparison with `/mnt/usb` is diagnostic code 861 (`DIAG_LOCAL_PREPARED`, now
`root_kind` 0 `/data`, 1 USB, 2 `/mnt/ext*`); in the fork patches (`third_party/prospero-win/patches`) `/mnt` appears only
as `/mnt/sandbox/<title>_NNN/app0` (0044, 0089, 0104) — **the runtime does not restrict mounts, no fork change is needed**.

Unknowns for the PS5 trial (they cannot be checked on the host):

- whether the game process (title `PPSA99587`, Wine) sees `/mnt/ext*` like `/mnt/usbN`;
- whether the mount allows `mmap` with `PROT_EXEC` (Wine loads PE files from the game folder) — with `noexec` the game
  would not start (symptom: a load error of the `.exe`/`.dll` in `session-N.log`);
- the file system type (`fs_name` in the `storage.target` diagnostics), the speed of creating many files;
- whether the console tolerates a foreign folder in the extended storage root (e.g. after a restart, during a drive check).

## 7. Tests (host)

| Module | What it checks |
| --- | --- |
| `tests.test_storage_targets` | ids 32/33, indices 9/10, kind, paths, PL/EN labels, write probe only in `ps5pcgamelauncher/`, folder-as-file and link refused, no write access, strict mode, a real exFAT image mounted as `ext1`, reserve and default choice; a link as the slot, `games`, `presets` → refused; `ps5steam` on extended storage ignored |
| `tests.test_download_manager` | install on the M.2, move M.2 → USB → `ext0`, the extended storage reserve (move paused with “no space”), uninstall; local game USB → M.2 → copy to the console → removal; staging and trash only in `ps5pcgamelauncher/`, a source from a drive without a writable folder, size sums without overflow |
| `tests.test_install_store` | a move carries every launch record (Epic/GOG), no session state; a “moved” record on a drive without a private transaction does not remove the source; a linked `games` is not followed |
| `tests.test_game_preset` | a linked `presets` on a drive: no export, listing or import through the link |
| `tests.test_local_meta` | the cleanup removes only names we make (`.ps5pcgl-copy-`/`-trash-` + 8 hex digits) |
| `tests.test_local_games` | `Games` on `ext0`/`ext1` scanned, game number kept after a move from USB to the M.2 |
| `tests.test_game_launch` | local game from `mnt/ext1/Games`: profile with `Z:\…\mnt\ext1\…`, game folder untouched; an Epic and a GOG game moved to the M.2 (the Epic one on to `ext0`) prepare for launch |
| `tests.test_runtime_prospero` | `runtime_windows_path` and a whole profile for `/mnt/ext1`, `/mnt/ext0` |
| `tests.test_ui_bridge` | the M.2 in the drive list with its PL/EN label and free space, install to the M.2, reserve → “no space” |

Results: `docs/EXTENDED_STORAGE_VERIFICATION.md`.

## 8. Decisions and limits

- The 16 GiB reserve is an assumption — to be corrected after the first trials (constant `STORAGE_EXT_RESERVE`).
- The install screen shows “not enough space” from the free space without the reserve (as so far for `/data`); the final
  check at “Install” and in the download manager subtracts the reserve.
- Order in the list: internal, USB 1–8, extended storage, M.2 (index order).
- Formatting and managing extended storage stays with the console; the app never formats or mounts anything there.

## 9. Drive safety (1.4.2 review)

Threat model: other homebrew on the console is not a trust boundary (it could replace our `eboot`), but **the content of
removable drives and extended storage is untrusted** — it can be prepared on a PC. Races that need a concurrent hostile
writer on the mounted drive are outside the model.

| Risk | Protection |
| --- | --- |
| The `/mnt/extN`/`/mnt/usbN` slot as a link, or an empty directory after unplugging | the slot is opened `O_NOFOLLOW\|O_DIRECTORY`; `st_dev` is checked on that descriptor (strict mode); a link → `ABSENT` |
| The app folder created off the mounted drive | `mkdir` by path, then `openat(<slot descriptor>, "ps5pcgamelauncher", O_NOFOLLOW\|O_DIRECTORY)` with the slot's `st_dev` — else `NOT_WRITABLE` |
| The probe file | a name unique to the process, `openat(…, O_CREAT\|O_EXCL\|O_NOFOLLOW)` relative to the folder descriptor, read back through the descriptor (content unique to the probe: exFAT changes inode numbers on rename); the old fixed names are removed only as regular files |
| `games`/`presets` as a link (USB and extended storage) | drive probe: `NOT_WRITABLE`; `install_store` (`root_safe`): the last two levels of the games root checked with `lstat` on install, move, scan and removal; presets: `lstat` of the folders on export, import and listing |
| A move losing metadata | everything in `.ps5steam/` is copied except the install record and session state (journals, staging, `commit-`/`epic-direct-` marks, `*.tmp`); a `readdir` error aborts the copy; before the source goes, the copy's inventory (files, bytes) must match |
| A “moved” record on a drive removing the source on another drive | private transaction `move-<id>.txn` in `state_dir` (`/data`), written after the copy was verified, naming both targets and the inventory; recovery removes the source only with it and a matching inventory |
| Staging and trash of local games in `<mount>/Games` | both in `<mount>/<app folder>` (on `/data`: the private local-games folder); cleanup only of the names `.ps5pcgl-copy-`/`-trash-` + 8 hex digits |
| Sizes from the drive overflowing the sum | the size sum saturates; need = bytes + one block per file and folder + 64 MiB + reserve, every addition checked; the reserve is checked again before the copy is published |

Platform limit: the title's `libkernel` exports only `_openat` (no `mkdirat`, `renameat`, `unlinkat`), so the `mkdir`, the
rename and the removal of the probe file go by path and their effect is checked through the descriptors. Leftovers named
`.ps5pcgl-copy-*`/`-trash-*` in `<mount>/Games` from versions before 1.4.2 are no longer removed automatically.

On the console (1.4.3, FW 13.60) `_openat` with a directory descriptor returns `EINVAL` for every flag set — the drive probe
then marked `/data` and every USB drive `NOT_WRITABLE` (`storage.target` 23/121, error 22) and the installed games vanished.
Since the 1.4.3 fix a refused `openat` (`EINVAL`, `ENOSYS`, `EOPNOTSUPP`) switches the module to paths as in 1.4.2: the
name is opened by path with `O_NOFOLLOW` (the last component is never a link) after checking that the folder is a
directory on the same `st_dev` as its descriptor; a refused `O_DIRECTORY` when opening the slot — `lstat` (a link =
`ELOOP`) and a plain `open` compared by `st_dev`/`st_ino`. A one-time `storage.target` event 9900 (error = the `openat`
errno) marks path mode. Installed-game visibility does not depend on the write probe: `storage_target_listable` — `READY`,
`READ_ONLY`, `FULL`, or `NOT_WRITABLE` whose folders passed the checks without writing (`StorageTarget.readable`).

Fixes after the 1.4.3 review. **No blocking:** in path mode an existing entry is looked at with `lstat` first — a FIFO,
device or socket where a folder or the probe file is expected is refused before any `open` (`ENOTDIR` for a folder, else
`ENXIO`; a link = `ELOOP`), and the `open` itself has `O_NONBLOCK`. **Anchoring the write:** without `openat` a creation
cannot be pinned to the descriptor, so before the probe file is created every component of the folder path below the mount
point passes `lstat` (a directory, not a link, the same `st_dev`), the file is created with `O_CREAT|O_EXCL|O_NOFOLLOW`,
and before a single byte is written: `fstat` (a regular file, the drive's `st_dev`), the folder `lstat`-ed again (the same
`st_dev`+`st_ino` as verified) and the file path `lstat`-ed (it is the same file). After the rename, the read-back (content
unique to the probe) and the same checks; the file is removed by path only while the path still names that file. When
anything changed, the drive's writability stays unverified: `NOT_WRITABLE` with error `ESTALE` — its games are listed when
the folders pass the read checks, but the drive is never an install target. **Residual risk:** a folder swapped and swapped
back exactly between two checks stays undetected, and in `openat` mode an empty file can be left in the swapped-out
(renamed) folder. Threat model: other homebrew is not a trust boundary (same privileges); removable drives are untrusted,
but exFAT has no symbolic links, and a swap during the probe needs a program running on the console. **Duplicates:** an
install on a `NOT_WRITABLE` drive (listed only through the read checks) never replaces the same game on a verified target
(`READY`, `READ_ONLY`, `FULL`) or on the internal drive — `install_scan` drops that duplicate, and the UI
(`installed_find`) and the download manager (`installed_locked`: details, launch) pick the same way: the first valid
`INSTALLED` record in scan order, else the first record. **Queue:** the "try now" retry of an entry waiting for its drive
(`DL_ERR_STORAGE`) applies only to an identical request — the same operation, target, move destination and "Remove game
and data" choice; otherwise `EEXIST`.
