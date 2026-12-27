# Windows game runtime (prospero-win) — application side

[Polska wersja](../GAME_RUNTIME.md)

Work package WP-F (tasks 49, 50, 54, 55, 55a, 56 — application part). Design: research/DESIGN_E_G.md §3 WP-F,
research: research/PROSPERO_WIN_INTEGRATION.md. Launching games, return, tiles and
ShadowMountPlus are described in [GAME_LAUNCH.md](GAME_LAUNCH.md). Evidence and PS5 trials: GAME_RUNTIME_VERIFICATION.md.

## 1. What this part does

| Module | Role |
| --- | --- |
| `src/app_paths.{c,h}` | Path layout on the console, choice of the private root, **migration** `/download0/ps5steam` → `/data/ps5pcgamelauncher` (first the rebrand of `/data/ps5steam`, `docs/REBRAND.md`), free space via `_fstatfs`, directory listing via `getdents` (native). |
| `src/lapy_client.{c,h}` | Sending the Lapy helper to elfldr (127.0.0.1:9021) and the `/data` grant protocol (ELV1); shared local TCP layer (`LocalNetOps`) for Lapy, ShadowMountPlus and the psfwd launcher. |
| `src/runtime_prospero.{c,h}` | Generator of `steam-<appid>.profile`, presets `input/ps5steam-*.input` (preset names stay after item 67) and merging of `profiles.lst` exactly according to the schema of the pinned runtime; runtime folder check against the sum manifest; the game's Wine prefix from the template (space, version stamp, resume). Helpers: SHA-256, bounded JSON reader, atomic write. |
| changes in `settings_platform.c`, `settings_store.c`, `private_store.c`, `metadata_cache.c`, `pairing_store.c` | The “owner uid 0 / `st_nlink==0`” exception allowed for **both** private roots (`app_paths_is_private_root`), not only `SETTINGS_DIRECTORY`; free space of the `/data` root via `_fstatfs`. |

None of the modules uses mbedTLS. `app_paths.c`, `runtime_prospero.c` and `runtime_launch.c` do not depend on the network (they go
into every build variant). `lapy_client.c`, `smp_client.c` and `psfwd_tile.c` use `net_platform.c` — see “Integration” in the report.

## 2. Data layout on the console

| What | Path | Owner / mode |
| --- | --- | --- |
| Private root | `/download0/ps5steam` (without a grant) or `/data/ps5steam` (after migration) — `app_paths_private_root()` | 0700, files 0600 |
| Root marker | `<root>/app-root.bin` (64 B: `PS5ROOT1`, version 1, size 64, files, directories, bytes, UTC time, source 0 fresh / 1 migration / 2 unreadable `/download0`, CRC-32) | 0600 |
| PS5Steam game profiles (WP-E) | `<root>/profiles/steam-<appid>.bin` | 0600 |
| Cloud (WP-G) | `<root>/cloud/` | 0700 |
| Launch journal | `<root>/launch/<session>.json` | 0700/0600 |
| Prefix template | `<root>/runtime/template/<version>/` + `template.json` | — |
| Runtime | `/data/homebrew/PPSA99995/` + `ps5steam-runtime.json` (manifest of our package, WP-K) | exec 0755 for `exec` files |
| prospero-win profiles | `/data/prospero-win/profiles/steam-<appid>.profile`, `profiles.lst` | 0666, directories 0777 (the runtime title reads them) |
| Presets | `/data/prospero-win/input/ps5steam-{xinput,mouse,arrows,wasd}.input` | 0666 |
| Game prefix | `/data/prospero-win/prefixes/steam-<appid>/` (+ stamp `drive_c/.ps5steam-template`) | 0666/0777 (Wine in the runtime title writes) |
| Runtime logs | `/data/prospero-win/logs/next.txt`, `session-0..7.log` | read only |
| Game | `/data/ps5pcgamelauncher/games/steam-<appid>/` or `/mnt/usbN/ps5pcgamelauncher/games/steam-<appid>/` (`APP_PATH_GAME`) | WP-A |

The 0777/0666 modes for data shared with the runtime title are deliberate: it is a different title (different credentials), and Playden
does the same for shared directories. Private data (session, metadata) stays 0700/0600 in the private root.

## 3. `/data` grant (Lapy) — `lapy_grant_data`

Sequence (following prospero-win `pw_data_mount.c` / `pw_lapy_elevation.c`, own implementation):

1. `/data` visible **and** `lstat("/data")` works → already elevated permissions, we send nothing.
   (`stat` works and `lstat` gives `EPERM` → `/data` only “shown” by another payload; then we ask the helper.)
2. Reading the helper (`<app0>/lapy.elf`, ≤ 4 MiB) → connection to elfldr `127.0.0.1:9021` → sending the ELF → on the same
   socket `REQUEST` (24 B LE: `ELV1`, version 1, size 24, kind, capability 1 = file system, PID, status).
3. Response `PREPARE` (status 0) → **`seteuid(geteuid())`** → `PREPARED` → final `RESPONSE`. A `RESPONSE` with OK without a prior
   `PREPARE` is rejected (`EPROTO`). Statuses → errno: 4 `ESRCH`, 5 `ENOENT`, 6 `EPERM`, 9 `ETIMEDOUT`, others `EACCES`.
4. Poll every 100 ms for up to 5 s. Settling usually takes three checks at 50 ms intervals, up to 1 s.
5. Before selecting the store, the app calls `storage_data_access()` even when it detects existing permissions.
   Seeing `/data` (for example with nexHEN) does not establish access. The app opens the directory and queries
   its filesystem as it does when detecting drives. This check creates no files. The install target refresh
   tests writes separately.

If access fails, the app stays on `/download0`. One startup notification, the drive picker and the settings
for install location, runtime and app updates show the cause, firmware, Lapy stage and errno.
An unreadable version stays unknown. On failure with firmware newer than 14.42 the app reports missing support.
The message threshold does not confirm compatibility with earlier versions. The QR issue report retains the numeric codes
([ISSUE_REPORTING.md](ISSUE_REPORTING.md)).

**Requirement:** call at the beginning of `main`, before threads are created (network, covers, settings) — `seteuid` changes the
process credentials, and the helper clones them for exactly this PID. The helper must be built for `PPSA99587` (WP-K:
`make owned-helper TARGET_TITLE=PPSA99587`). Without elfldr or the helper the result is `-1` and the application keeps running on `/download0`.

## 4. Private root and migration — `app_paths_init(granted)`

- Without a grant: root `/download0/ps5steam` (as before), result `APP_PATHS_LEGACY_ONLY`.
- With a grant: first the rebrand `app_paths_rebrand(/data/ps5steam, /data/ps5pcgamelauncher)` (item 67, `docs/REBRAND.md`), then
  `app_paths_migrate(/download0/ps5steam, /data/ps5pcgamelauncher)` (the description below uses the names from before item 67):
  1. `/data/ps5steam` exists and has a valid `app-root.bin` → done (`DATA_READY`); possible pending cleanup.
     It exists without a marker (e.g. a runtime package unpacked over FTP created `/data/ps5steam/runtime/template/…` before
     the first start with a grant) → the directory is **taken over**: the copy goes directly into it (instead of staging),
     existing files with other names stay, the directory gets 0700, the marker is still written at the end — until that
     moment the old store remains active. (Verifier fix: previously `EEXIST` = permanent degraded mode.)
  2. Plan: walk of the source tree (depth ≤ 4), only the names of our stores `[a-z0-9._-]{1,80}`, without `*.tmp`/`*.lock`,
     only regular files and directories (links and foreign names skipped, counted in `skipped`), limits of 4096 files and 1 GiB.
  3. Space: plan + 64 MiB, and on `/data` additionally the console reserve of 60 GiB (Playden: writes end with `ENOSPC` ~5.3 GB before zero).
  4. Copy to `/data/ps5steam.migrating/` (or into the taken-over `/data/ps5steam`): each file through `.mig-part` (0600, `fsync`), **byte-by-byte comparison with the source**,
     only then `rename`. Resume: a file in staging with the same content is reused (`reused`).
  5. The marker `app-root.bin` written at the end, `fsync`, `rename(staging → /data/ps5steam)` (without takeover), `fsync` of the parent.
  6. Cleanup of `/download0/ps5steam` (only our names, bottom-up). After the grant, writing to `/download0` may give `EACCES` —
     then `legacy-cleanup.pending` in the new root and a retry at every start (the source data does not get in the way).
- Interruption at any moment: either the untouched old store (still active), or the complete, marked new one.
- Unreadable `/download0` after the grant (`EACCES`/`EPERM` on the directory) → fresh root, `legacy_unreadable=1`
  (the session cannot be moved — you have to log in again with a QR code; the old files stay untouched).
- Migration error (e.g. no space) → `APP_PATHS_DEGRADED`: the root stays on `/download0` (reading the session/library works),
  writes may fail until the next attempt at the next start. The UI should show a message (item 9).
- `app_paths_is_private_root(dir)` (inline, stateless): `true` for both roots and their direct subdirectories with safe
  names — used only in native builds for the uid 0 / `st_nlink 0` exceptions in the stores.

## 5. Profile generator — `runtime_profile_render` / `runtime_profile_install`

Wave 1 input: `RuntimeLaunchSpec` (the integrator maps it from WP-E's `game_profile`). Output: text ≤ 8192 B, atomic write
`/data/prospero-win/profiles/steam-<appid>.profile` (tmp + `fsync` + `rename` + directory `fsync`), SHA-256 of the content for the journal.

| Field | Rule |
| --- | --- |
| `id`, `prefix` | `steam-<appid>` |
| `name` | control characters → space, invalid UTF-8 → `?`, trimmed, ≤ 96 B on a character boundary; empty → `Steam <appid>` |
| `executable` | `Z:` + game folder + relative path (separators `/` and `\`), components without `..`, `:`, `<>"|?*`, control characters, trailing dot/space; strict UTF-8; ≤ 259 characters; must end with `.exe` |
| `working_directory` | relative working directory from Steam or the directory of the `.exe` file |
| `arguments` | ≤ 512 B, printable, strict UTF-8, even number of `"` (like `pw_wine_launch_split`) |
| `dll_overrides` | graphics table + `extra_dll_overrides` (WINEDLLOVERRIDES characters, ≤ 256); with `ddraw_builtin` every mention of `ddraw` (`ddraw`, `ddraw.dll`, `*ddraw`) removed and `ddraw=b` appended (`runtime_dll_overrides_set`) |
| `runtime` | `wine-wow64` |
| `architecture` | `pe32` / `pe64` |

| Graphics (`RUNTIME_GFX_*`) | `graphics` | `dll_overrides` | Condition |
| --- | --- | --- | --- |
| AUTO | `auto` | — | — |
| GDI | `gdi` | — | — |
| DXVK (D3D8–11) | `dxvk` | `d3d8,d3d9,d3d10core,d3d11,dxgi=n` | — |
| OPENGL | `opengl` | — (the title adds `opengl32=n`; own `opengl32` rejected) | — |
| D3D12 | `dxvk` | `d3d8,d3d9,d3d10core,d3d11,d3d12,d3d12core,dxgi=n` | `RUNTIME_CAP_VKD3D` |

`[display]`: `desktop` (default 1920x1080, 320x200–3840x2160), `scaling`, optionally `view = desktop`, always `show_fps`
(default `false`), `menu = true` only with `RUNTIME_CAP_MENU`. `[runtime]` only when something is set (`cpu`, `thread_scheduling`,
`shared_input`, `fast_clock`). `[debug] env = NAME=VALUE` (≤ 5, `RuntimeLaunchSpec.env`) only when there are variables; the rules
of the pinned parser (name families, title variables, `DXVK_HUD`/`GALLIUM_HUD` with `show_fps`, value characters, duplicates) are in
`src/prospero_env.h`, shared with the “Game profile” („Profil gry”) editor; a violation → `RUNTIME_E_ENV` (18). All these keys are in v0.2.0
(the fork's patches do not change them), so they do not require runtime capabilities. Exception: `[debug] winedebug = <channels>`
(`RuntimeLaunchSpec.winedebug`, “Wine diagnostic log” („Log diagnostyczny Wine”) from [GAME_PROFILES.md](GAME_PROFILES.md)) is the first line of the
`[debug]` section only with `RUNTIME_CAP_WINE_DEBUG`; a value outside `[a-z0-9_+\-,]{1,95}` (`prospero_winedebug_check`) → `RUNTIME_E_ENV`.
Without the capability there is no key (the game starts with the title's `WINEDEBUG` `err+all,+loaddll,+process`), and `[debug]` is created only
for `env`.

### Controls (tasks 54, 55, 55a)

| Game profile mode | `[input] mode` | Notes |
| --- | --- | --- |
| `XINPUT` (Xbox pad) | `xinput` | DualSense as XInput controller 0 |
| `MIXED` | `xinput` + bindings | XInput pad **and** bound keys/mouse at the same time |
| `KEYBOARD_MOUSE` | `keyboard` + bindings | games without pad support (task 55) |
| `DUALSENSE` | `dualsense` | only with `RUNTIME_CAP_DUALSENSE` (PC5 patch 0004 of our fork); default pad of games without a player's choice (without a preset line) — [GAME_PROFILES.md](GAME_PROFILES.md) |

**Pad mode is the pad alone** (2026-10-27, `runtime_preset_dropped`): in `xinput` and `dualsense` the generator does not write the keyboard
preset line (`ps5steam-arrows`, `-mouse`, `-wasd`), and in `dualsense` also not `ps5steam-xinput`. The title overlays the profile on the preset
(`pw_game_input_overlay`) and keeps the preset's bindings and cursor with the `mode` from the profile, so “Xbox pad” chosen in a game
with a default keyboard (an old DirectDraw game → `arrows`) in practice gave mixed mode. Pad with keys: `MIXED`.
Description of the whole item 54 and trial K12: [GAME_PAD.md](GAME_PAD.md), GAME_PAD_VERIFICATION.md.

A physical USB keyboard and mouse (55a) work in every mode (prospero-win `pw_hid_ps5`) — the profile does not need to enable anything.
Bindings: 17 buttons (`cross … touchpad`, order of `PW_GAME_BUTTON`) with values exactly from the runtime dictionary
(`a–z`, `0–9`, `f1–f24`, key names, `vk:0xNN` in lowercase, `mouse_left|right|middle`, `none`); `mouse` (inherit /
`none` / `left_stick` / `right_stick`), `mouse_speed` 1–20000. Stick directions (`left_stick_up` …) only with `RUNTIME_CAP_STICK_KEYS`
(PC5 patch 0003). Dead zone: in v0.2.0 and in the pinned fork it is fixed (`PW_WINE_POINTER_DEADZONE` 20/128 for the cursor,
hysteresis 64/48 of stick directions in patch 0003), so the WP-E profile field (`deadzone`, %) goes into `RuntimeLaunchSpec.deadzone`,
but the line `stick_deadzone = <%>` is produced **only** with the `deadzone` capability (wave 4). None of the carried patches
declares it — as of today the line is never emitted, and the profile editor shows that the runtime will not use it.

Presets (`runtime_presets_install`): `ps5steam-xinput`, `ps5steam-mouse` (left stick = cursor), `ps5steam-arrows` (d-pad =
arrows, right stick = cursor), `ps5steam-wasd` (WASD on the left stick + cursor on the right; requires `RUNTIME_CAP_STICK_KEYS`).
WP-E preset mapping: `xinput` → `ps5steam-xinput`, `wasd-mouse` → `ps5steam-wasd` (without the capability: `ps5steam-mouse`),
`arrows` → `ps5steam-arrows`. Profile lines override the preset (`pw_game_input_overlay` semantics).

### Runtime capabilities

The prospero-win parser **rejects the whole profile** on an unknown key or value. That is why the generator emits extensions only
when the manifest of the installed runtime declares them (`"capabilities"`): `return`, `exit`, `stick_keys`, `dualsense`, `menu`,
`library128`, `vkd3d`, `hud`, `deadzone` (wave 4), `wine_debug`. Unknown names are ignored. Upstream v0.2.0 without a list =
no declared capabilities. One capability follows from the version (`runtime_version_capabilities`, added by
`runtime_manifest_parse` to `RuntimeInfo.capabilities`): `wine_debug` for versions `0.2.0` and `0.2.0-*`, because `[debug] winedebug`
is a key of the title itself since v0.2.0 (`pw_game_profile.c` `debug_field`; `native/wine64_main.c` sets `WINEDEBUG` and logs
`PW_WINE64 winedebug=`) — the same in the upstream release as in the fork `0.2.0-ps5steam.1–3`. A runtime of another version must
declare it.
Tests confirm that output with capabilities is rejected by the v0.2.0 parser — the key to matching the generator to the version.

Pinned fork (`third_party/prospero-win/UPSTREAM.json`, `fork.capabilities`, checked by the test
`test_wave4_dead_zone_is_written_only_when_the_runtime_declares_it`):

| Capability | Fork patch | What it enables in the application |
| --- | --- | --- |
| `return`, `exit` | 0001 | arguments `return=PPSA99587` / `exit=1` (an unpatched runtime ignores them) |
| `library128` | 0002 | `profiles.lst` limit 128 instead of 32 |
| `stick_keys` | 0003 (PC5) | stick directions as keys, preset `ps5steam-wasd` |
| `dualsense` | 0004 (PC5), since `0.2.0-ps5steam.3` | `mode = dualsense`; default pad of games without a player's choice; the title's parser accepts the value since patch 0003 (contract test with the fork's parser: `fork_parsers` in `tests/test_runtime_prospero.py`) |
| `menu`, `vkd3d`, `hud` | not carried | without `menu`, D3D12 rejected |
| `deadzone` | none | `stick_deadzone` is not emitted |
| `wine_debug` | no patch — upstream v0.2.0 key; from version `0.2.0`/`0.2.0-*` | `[debug] winedebug` from “Wine diagnostic log” (tests `test_wine_debug_is_written_only_for_the_capability_and_both_parsers_take_it`, `test_wine_debug_capability_follows_the_runtime_version_or_its_declaration`) |

The name `deadzone` must also be accepted by `docker/runtime/runtime_manifest.py` (`CAPABILITIES`, WP-K) before a fork patch declares it.
The application knows the capabilities from the start (order of `profiles.lst`, [GAME_LAUNCH.md](GAME_LAUNCH.md) §5) and shows in the profile
editor which settings the runtime will skip (`UiModel.runtime_caps`).

## 6. `profiles.lst` — `runtime_profiles_merge` / `runtime_profiles_sync`

- The index exists → foreign lines and comments kept in order; old `steam-<digits>.profile` removed and appended anew
  in priority order (first = the game being launched, then recently played); invalid or duplicated foreign entries are
  **commented out** (`# ps5steam: invalid|duplicate entry disabled: …`), because one bad line invalidates the whole index in the title.
- No index → created from the directory listing (foreign `*.profile` sorted) + our entries; otherwise the user's existing games
  would disappear from the launcher (the index replaces scanning).
- Limit of 32 entries (128 with `library128`); foreign entries count towards the limit; if foreign ones fill the limit — `ENOSPC` (we do not push out others').
- File ≤ 64 KiB, atomic write 0666.

## 7. Runtime check — `runtime_check(dir, flags)`

Manifest `ps5steam-runtime.json` (format agreed with WP-K, strict JSON):

```json
{"version":"0.2.0-ps5steam1","capabilities":["return","exit"],
 "files":[{"path":"eboot.bin","sha256":"<64 hex małymi>","exec":true,"size":143974}, ...]}
```

(`<64 hex małymi>` = 64 lowercase hex digits.)

`version` `[A-Za-z0-9._+-]{1,31}`; `path` relative, printable ASCII without `\ : * ? " < > |` (the Wine prefix has
`Program Files (x86)`), without `..`, `.`, empty components, spaces at the edges of a component (≤ 512 B);
`exec` and `size` optional; additional keys ignored (forward compatibility); ≤ 65 536 files, manifest ≤ 8 MiB.
Levels: `QUICK` (presence, size, exec bit), `FULL` (+ streamed SHA-256, 64 KiB buffer from the budget),
`REPAIR_EXEC` (sets 0755 for `exec` files — typical after FTP without `SITE CHMOD`). Statuses: `OK`, `MISSING`, `MANIFEST`,
`FILE_MISSING`, `SIZE`, `HASH`, `EXEC`, `IO` (first error + number of bad files).

## 8. Game prefix — `runtime_prefix_prepare(template, prefix, version, …)`

- Template: `<root>/runtime/template/<version>/` with `template.json` (the same format; `version` must equal the runtime version).
- Stamp `prefix/drive_c/.ps5steam-template` = version → when it matches, nothing happens (`already`).
- No prefix: copy to `<prefix>.staging`, each file through `.ps5steam-part` with SHA-256 computation and comparison with the manifest
  (damaged template → `EIO`, the prefix is not created), stamp, `rename` into place. Resume: a file in staging with the correct
  size and digest is reused.
- Prefix with a different stamp (runtime update): **only** `drive_c/windows/**` and `dosdevices/**` (Wine DLLs must
  match the runtime) and missing files **are refreshed**; game saves, the user registry and data in `drive_c/users` stay.
- Space: needed bytes + 256 MiB of margin (+ the 60 GiB reserve on `/data`), checked before the copy and every 64 files; progress via a
  callback (cancellation → `ECANCELED`).

### 8a. Prefix registry for steamclient mode — `runtime_prefix_steamclient(prefix, client32, client64, pid)`

Games that check the signature of `steam_api.dll` (DiRT Rally) keep the original Valve library; it loads the Steam client
from `HKCU\Software\Valve\Steam\ActiveProcess`. After the prefix is prepared (stage 7, Wine is not running) the generator replaces
in `<prefix>/user.reg` the whole block of this key: `ActiveUser` (constant `0x771F810D`), `pid` (`0x20`, the first Wine process =
the game itself), `SteamClientDll`, `SteamClientDll64` (Windows paths to `.ps5steam-steamclient` in the game folder; only
printable ASCII, `\` and `"` escaped), `Universe` = `Public`. Other keys stay byte for byte; file ≤ 8 MiB, atomic
write 0666 (the title rewrites the registry on exit). Without `user.reg` a file with the Wine header is created. `client32 = NULL`
removes the block (library mode). Details and limitations: [STEAMWORKS_LAYER.md](STEAMWORKS_LAYER.md) “Steamclient mode”.

## 9. Diagnostics (codes only — no paths, names, appids)

| Event | `result` | `error` |
| --- | --- | --- |
| `runtime.stage` | 100 `/download0` only, 101 `/data` ready, 102 migrated, 103 fresh root, 104 degraded mode | 0 / `cleanup_pending` |
| `runtime.failed` | 100 migration failed, 101 cannot create the active root (`main.c` → `download_prepare_root`) | errno |
| `runtime.stage` | 200 `/data` already granted, 201 granted by Lapy | ms of waiting |
| `runtime.failed` | 200 no helper, 201 Lapy exchange failed, 202 no `/data` after consent | errno / Lapy status / ms |
| `runtime.failed` | 203 the app cannot use `/data` after reported success | errno |
| `runtime.stage` / `runtime.failed` | 300 runtime OK / 300+status (`301`…`307`) | files / bad files |
| `runtime.stage` | 400 prefix current, 401 copied, 403 refreshed | reused files |
| `runtime.failed` | 400 prefix failed | errno |
| `profile.stage` | 1 profile written, 2 rejected by the generator, 3 write error, 4 `profiles.lst` written, 5 index error | 0 / `RUNTIME_E_*` / errno |
| `profile.stage` | 6 controls of the written profile (after 1) | `RUNTIME_INPUT_*` (0 `xinput`, 1 `dualsense`, 2 `keyboard`, 3 mixed) + 10 when the keyboard preset was skipped in pad mode |

Codes 500–713 (launching, return, ShadowMountPlus, tiles) — [GAME_LAUNCH.md](GAME_LAUNCH.md) §7.

## 10. Decisions (2026-10-25, autonomous work)

1. **Stateless `app_paths_is_private_root` in the header** — the changed stores do not get a new link dependency, so
   existing tests (e.g. `test_storage_platform`) compile without changes.
2. **Unreadable `/download0` after the grant → fresh root** instead of a permanent degraded mode: otherwise the application could not
   write anything. The cost is logging in again with QR; the old files stay.
3. **60 GiB reserve** on `/data` (Playden measurement) for migration and the prefix.
4. **`getdents` instead of `opendir`** in the native build: the native application's libc shim does not export `opendir/readdir/closedir`
   (checked against the NIDs in `api-surface.txt`); `getdents` is in libkernel, 64 KiB buffer like in prospero-win.
5. **Refreshing the prefix** is limited to `drive_c/windows` and `dosdevices` — it protects game saves at the cost of possibly
   stale template registry entries (to be checked at the first runtime update).
6. **D3D12** as `graphics = dxvk` + DLL overrides (there is no `vkd3d` value in the schema), only when the runtime declares `vkd3d`.
7. Game paths in the profile via `Z:` (prospero-win maps `Z:` to `/`), also for `/mnt/usbN` — USB visibility after the grant
   is a PS5 trial.
8. **Taking over `/data/ps5steam` without a marker** (verifier) instead of `EEXIST`: the directory belongs to PS5Steam by its name, and the runtime/
   template package creates it before the first migration. Safety preserved — the active root changes only after the marker.
9. **Paths in manifests** (verifier): printable ASCII without `\ : * ? " < > |`, because the Wine prefix contains `Program Files (x86)`.
   `docker/runtime/runtime_manifest.py` (WP-K, `PATH_CHARS`) must be aligned with this rule (section “Integration”).
