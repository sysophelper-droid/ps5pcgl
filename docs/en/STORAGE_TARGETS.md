# Game storage targets — task 40 (WP-A)

[Polska wersja](../STORAGE_TARGETS.md)

Status: implemented and tested on the host (macOS, APFS + exFAT/FAT32 images).
PS5 trials — to be carried out with the user (verification).
Module: `src/storage_targets.{h,c}`. No network, no mbedTLS, no secrets; compiles
in all three variants (payload, interactive payload, native).

## Targets

| Index | Id (settings) | Mount point | Games directory | Label |
| --- | --- | --- | --- | --- |
| 0 | `STORAGE_ID_INTERNAL` = 1 | `/data` | `/data/ps5pcgamelauncher/games` | “Internal storage” („Pamięć wewnętrzna”) |
| 1–8 | `STORAGE_ID_USB(n)` = 16+n | `/mnt/usb0` … `/mnt/usb7` | `/mnt/usbN/ps5pcgamelauncher/games` | “USB 1” … “USB 8” |
| 9–10 | `STORAGE_ID_EXT(n)` = 32+n | `/mnt/ext0` (USB extended storage), `/mnt/ext1` (M.2) | `/mnt/extN/ps5pcgamelauncher/games` | “Extended storage”, “M.2 SSD” — [EXTENDED_STORAGE.md](EXTENDED_STORAGE.md) |

The label never contains the volume name (it may contain personal data) or the device
path. The id is fixed for a mount slot and is used to remember the default
storage device in the settings (the integrator adds the field to the settings store).

## Detection (`storage_targets_refresh`, `storage_target_probe`)

For each slot, in order:

1. `stat(mount)` — missing/not a directory → `ABSENT` (`ENOENT`/`ENOTDIR`).
2. USB (strict mode, the default): the slot's `st_dev` must differ from `/mnt`. An empty directory
   `/mnt/usbN` left behind after unplugging → `ABSENT` (`ENXIO`).
3. `fstatfs` (natively on the console `_fstatfs` from `libkernel` — `fstatfs` is exported only by
   `libkernel_sys`; in the payload `fstatfs` from `libc.a`): file system type, free
   (`f_bavail × f_bsize`, negative → 0) and total space, block size.
4. Type: `exfat`/`exfatfs` → EXFAT; `msdos`/`msdosfs`/`vfat` → FAT → `UNSUPPORTED`
   (`EFBIG`: 4 GiB per-file limit); `ufs`/`apfs`/`zfs`/`tmpfs`/`pfs`/… → POSIX;
   others → UNKNOWN (allowed; the exFAT naming rules apply everywhere anyway).
5. `MNT_RDONLY` → `READ_ONLY` (`EROFS`).
6. Atomic write test (`.ps5pcgl-probe`) in `<mount>/ps5pcgamelauncher` (as long as only the old one exists: `<mount>/ps5steam`), if it exists, or in `<mount>`. A USB device that has just become ready first goes through `app_paths_rebrand_mount` (item 67, `docs/REBRAND.md`):
   since 1.4.2 `.ps5pcgl-probe-<pid>.tmp` (`openat` relative to the folder descriptor, `O_CREAT|O_EXCL|O_NOFOLLOW`, 512 B
   of content unique to the probe, `fsync`) → `rename` to `.ps5pcgl-probe-<pid>` → read back through the descriptor and
   compare → `unlink`. A drive slot is opened without following a link, the app folder through `openat(…, O_NOFOLLOW)` on
   the same device, linked `games`/`presets` → `NOT_WRITABLE` (`docs/EXTENDED_STORAGE.md` section 9). A leftover after a
   crash (a regular file with the old fixed name `.ps5pcgl-probe`/`.ps5steam-probe`) is removed; a foreign entry with such
   a name (e.g. a directory) is not touched and is no obstacle. Failure → `NOT_WRITABLE` with `errno` (e.g. `/data` without
   a grant from Lapy → `EACCES`/`EPERM`). The test is serialized with a mutex: a concurrent
   `refresh` (hot-plug thread) and `storage_target_probe` (download manager) in one process would use the same
   file name and delete each other's file (false `NOT_WRITABLE`; verifier fix).
7. Free space read again → `READY`.

`storage_targets_refresh` returns the number of ready targets and increments `generation` only
when the id/state/type/path of some slot changed (USB plugged/unplugged,
`/data` granted). The UI may call it periodically from a worker thread (file operations —
not from the UI thread) and refresh the view when `generation` changes.

## Default choice (`storage_targets_default`)

Order: the remembered id (when `READY` and it fits `required`) → internal storage →
the ready USB device with the most free space. None ready → `-1/ENOENT`, all
too small → `-1/ENOSPC`. The caller passes `required` already including the margin
(`INSTALL_SPACE_RESERVE`, 64 MiB) — see [INSTALL_STORE.md](INSTALL_STORE.md).

## Naming rules (exFAT + Windows/Wine)

`storage_name_component_check` / `storage_relative_path_check` return `STORAGE_NAME_*`:

| Code | Rule |
| --- | --- |
| `EMPTY` | empty name, `//`, trailing `/` |
| `DOT` | component `.` or `..` |
| `CHAR` | `< > : " / \ \| ? *` (also `C:`, `\`) |
| `CONTROL` | 0x00–0x1F and 0x7F |
| `TRAILING` | space or dot at the end of a component |
| `RESERVED` | `CON PRN AUX NUL COM1–9 LPT1–9`, regardless of case and extension (`con.txt`) |
| `TOO_LONG` | component > 255 UTF-16 code units (a character outside the BMP counts twice) |
| `UTF8` | invalid UTF-8 (overlong encoding, surrogates, > U+10FFFF, truncated) |
| `PATH_TOO_LONG` | path ≥ 1024 bytes |
| `ABSOLUTE` | path starts with `/` |

Case-insensitive comparison (`storage_name_compare_fold`, `storage_name_hash_fold`):
simple uppercase mapping for ASCII, Latin-1, Latin Extended-A (including Polish
letters), basic Greek and Cyrillic. Other scripts are compared exactly — the exFAT upcase
table covers more characters, so a collision in another script may go undetected
(known limitation; in practice Steam manifests use ASCII).

## Diagnostics

The `storage.target` event on every slot change in `refresh`:
`result = slot×100 + state×10 + type` (slot 0 internal, 1–8 USB, 9–10 `/mnt/ext0`–`/mnt/ext1`; state
`STORAGE_STATUS_*` 0–5; type `STORAGE_FS_*` 0–3), `error` = free GiB (≤ 1,000,000) for
`READY`, otherwise `errno`. No paths, volume names or identifiers.

## UI texts (`storage_status_text`)

Ready · Storage not connected · Cannot write to storage ·
Storage is read-only · Unsupported file system (use exFAT) ·
Storage read error.


## Testability

`storage_targets_set_roots_for_test(internal, usb_parent, require_usb_mount)` replaces
the roots (`/data`, `/mnt`); `require_usb_mount=0` allows ordinary directories to be used as
USB slots. Static settings — only before `refresh`, not multithreaded.

## Decisions

- PS5 extended storage (`/mnt/ext*`) since 1.4.2: [EXTENDED_STORAGE.md](EXTENDED_STORAGE.md) (out of scope before — no way to test).
- FAT32 is rejected as a game target (files > 4 GiB); the PS5 does not mount NTFS.
- The application's private root (`app_paths`, WP-F) is not used here: the games directory on
  internal storage is always `/data/ps5pcgamelauncher/games` (DESIGN §2); without the `/data` grant
  the internal target is simply not ready.
