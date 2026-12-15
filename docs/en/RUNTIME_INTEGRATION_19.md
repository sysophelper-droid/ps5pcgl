# Runtime `.19` integration in the app — M1, M2, M3, P2, L1

[Wersja polska](../RUNTIME_INTEGRATION_19.md)

The "Integration" item of the 2026-11-15 night (NIGHT_PLAN_2026-11-15.md): the app side of the
contracts in [RUNTIME_19.md](RUNTIME_19.md) §0 (runtime `0.2.0-ps5steam.19`). Verification and console trials:
RUNTIME_INTEGRATION_19_VERIFICATION.md. Status: **host only** (nothing was run on
the console).

## 1. Rule: only what the runtime declares

Runtime `.18` refuses a whole profile with an unknown section or key, so every new profile line is written **only for a
capability in the manifest** (`ps5steam-runtime.json` → `capabilities`), and the settings rows in the UI appear only then.
The app knows seven new names (`src/runtime_prospero.h`, bits 18–24, the same in `src/ui_model.h` as `UI_RUNTIME_CAP_*`):

| Capability | Bit | What the generator writes (`runtime_profile_render`) | UI setting |
| --- | --- | --- | --- |
| `memory_guard` | 18 | `[guard]` (always with this capability): `memory = off`, `no_frame_s`, `state`, `warn_text`/`close_text`/`stall_text` | Runtime options: "Memory guard", "Close when frames stop" |
| `audio_surround` | 19 | `[audio] speakers = 5.1` / `7.1` (stereo = no section) | Runtime options: "Sound output" |
| `refresh_120` | 20 | `[display] refresh = 120` (or `60`) | Runtime options: "120 Hz output" |
| `players4` | 21 | `[input] players = 2..4` (1 = no line) | Controls: "Players" |
| `pad_playstation` | 22 | `[input] mode = playstation` | Controls: mode "PlayStation (DualShock 4)" |
| `overlay` | 23 | `[overlay] menu = on` + 26 × `text_<key>` | Runtime options: "In-game menu (Options + Create)" |
| `base_layers` | 24 | `[prefix] base = <folder>` (1–4) | none (automatic, new games) |

Without the capability the generator leaves the line out (the game starts with the runtime's defaults). One exception: the
PlayStation mode on a runtime without `pad_playstation` — `build_spec` uses the Xbox controller and sets `input_fallback`
(like DualSense without `dualsense`), as contract §0.4 says. Values are always checked (error = `RUNTIME_E_*`), whatever the
capabilities, with the title parser's own rules: `runtime_profile_path_ok` (the `[guard] state` and `[prefix] base` paths) and
`runtime_profile_text_ok` (UTF-8 texts without control characters, 159/95 byte limits).

## 2. Game settings (profile record version 12)

`GameProfile` (`src/game_profile.h`) gets six bytes after version 11: `players`, `audio`, `refresh`, `overlay`, `guard`,
`no_frame`, and `input_mode` may be `GAME_INPUT_PLAYSTATION` (4). The record is written as version 12 only when one of them
differs from its default — older builds keep reading every other profile; an older build treats a version 12 profile as
newer (ENOTSUP) and does not overwrite it. Versions 1–11 with mode 4 are corrupt.

| Field | Values | Default |
| --- | --- | --- |
| `players` | 0/1 = one controller, 2–4 | 0 |
| `audio` | `GAME_AUDIO_STEREO` / `_51` / `_71` | stereo |
| `refresh` | `GAME_REFRESH_DEFAULT` / `_120` | no line |
| `overlay` | `GAME_OVERLAY_AUTO` (on for DXVK) / `_ON` / `_OFF` | automatic |
| `guard` | `GAME_GUARD_ON` / `_OFF` (turns the memory marks off; the frame watch stays) | on |
| `no_frame` | `GAME_NO_FRAME_DEFAULT` (180 s, no line) / `_60` / `_600` / `_OFF` (0) | 180 s |

Presets (L3, [GAME_PRESETS.md](GAME_PRESETS.md)) carry all six (`copy_rest`, `game_preset_same`); the PlayStation mode is part
of the controls (`copy_controls`). The preset and exchange files encode profiles through `game_profile_encode`, so their
format changes only by the record version.

UI (`src/app_shell.c`, `src/ui_screens_system.c`, `src/ui_bridge.c`):

- **Controls**: a "Players: 1–4" row (logical `APP_PROFILE_PLAYERS` after the runtime `.5` rows); the control mode gets a
  sixth choice "PlayStation (DualShock 4)" only with `pad_playstation`; the PlayStation mode counts as DualSense for the
  "pad only" notes and the trigger/light bar rows.
- **Runtime options**: five rows after "Fast clock (TSC)", each only with its capability (`app_shell_runtime_rows`,
  `app_shell_runtime_logical`; without the capabilities the rows and their numbering are as before). On "In-game menu" for a
  game that is not DXVK, a note "a short Options + Create does nothing, holding it closes the game".
- **Help → In game**: "Short press: in-game menu (DXVK games, runtime .19). Hold about 1 s: closes the game."
- Every text comes from the i18n catalogue (`lang/pl.lang`, `lang/en.lang`): `shell.rt.*`, `shell.controls.players`,
  `shell.controls.mode_playstation`, `mod.game.input.playstation`, `sys.runtime.help.*`, `sys.controls.help.*`.

**Done in 1.4.4:** a global "120 Hz for every game" — Settings → Game defaults → "120 Hz output", the game's row Default/On/Off,
with the effective On the same line `[display] refresh = 120` in the profile (contract §0.3 unchanged;
[GAME_PROFILES.md](GAME_PROFILES.md) "120 Hz output"). **Not done:** the memory guard marks (MiB) have no UI rows: the generator can write them (`guard_marks`), the app keeps the
title's defaults (MihawkOS α5) until console trial G1.

## 3. M2 — memory guard and the session state file

- With `memory_guard` every profile gets `[guard]` — the guard works in every game with the title's marks. The game setting
  turns the memory marks off (`memory = off`) or changes the no-frame time (`no_frame_s = 60/600/0`).
- **State file**: `/data/prospero-win/state/<stem>.state` (`APP_PATH_PW_STATE`, folder 0777). A1 suggested the app's private
  root (0700), but **another title** (the runtime) writes the file — the same reason the M1 layers live in
  `/data/prospero-win` ([RUNTIME_19.md](RUNTIME_19.md) §0.6). One path per game (not per session): the folder stays small.
  Before every launch the old file is removed (`runtime19_spec`) so it never speaks for the new session. A path that breaks
  the title's rules (≤ 187 B, allowed characters) is left out (no state file — the game starts).
- **After the session** (`session_reason_note` in `src/game_launch.c`, before "Last session" is stored): `session_state_read`
  (`src/session_state.c`, a pure parser of `ps5pcgl-session-state/1`: fixed order of 15 keys, ≤ 640 B, the whole file refused
  when damaged) → `session_state_guard`: `reason=memory_*` → `SESSION_GUARD_MEMORY` (P1 code **13**), `reason=no_frame` →
  `SESSION_GUARD_NO_FRAME` (code **14**, seconds = `longest_frame_gap_s`); `state=running` after the return (the title ended
  without a word) is not a guard close — the log decides. A guard close wins over the log.
- Notification texts: `guard.warn`, `guard.close`, `guard.stall` from the catalogue.
- Diagnostics (codes only): `runtime.stage 884` = guard reason (0–4) + 10 × warnings (max 9) + 100 when the file says
  "running"; `runtime.failed 884` = errno of reading (no file = no event).

## 4. M3 — in-game menu

- `[overlay] menu = on` when the game setting is "On", or "Automatic" with DXVK graphics (Direct3D 8–11 — only there does
  DXVK's HUD draw it); `GameLaunchReport.menu = 1`.
- 26 `text_<key>` texts from the catalogue (`overlay.*`, order `runtime_overlay_text_keys` = `pw_overlay_text.h` of patch
  0056). The worker thread takes the text from the built-in table of the active language (`i18n_builtin_language`: Polish or
  English; a community catalogue → English; [I18N.md](I18N.md)). A text the title would refuse stays empty (the title's
  English). Button symbols in the keyboard hint are ASCII (`X`, `[]`, `/\`, `O`).
- The extended counter ("Performance overlay: Extended") is a `[debug] env = DXVK_HUD=…` line without `show_fps`: with the menu
  the generator appends `,menu` to it (the title would refuse the profile otherwise, §0.5). When the value with `,menu` would
  exceed 95 B, the menu is left out (the game starts, the hold still closes it).

## 5. P2 — 5.1/7.1 sound and 120 Hz

`[audio] speakers = 5.1|7.1` with `audio_surround`, `[display] refresh = 120` with `refresh_120` (the `[display]` section
existed, the key is in the pinned parser). Off by default; per game, from 1.4.4 also as the default of games (Settings → Game
defaults → "120 Hz output"; a game on Default uses it, the game's On/Off wins).

## 6. L1 — players and the PlayStation controller

`[input] players = N` (2–4) with `players4`; `mode = playstation` with `pad_playstation` (the control preset is then left out
as in DualSense — `runtime_preset_dropped`; no Create + △ switch). The help texts mention the controllers of other signed-in
users and guests.

## 7. M1 — base layer, thin prefix, redistributable pool

- **Runtime layer** (`runtime_base_install`): the template's files under `drive_c/windows/` except `win.ini`, `system.ini`
  and `.ps5steam-keep` (`runtime_thin_base_file`) are copied to `/data/prospero-win/base/<version>/windows/`, SHA-256 checked
  against `template.json`, files 0666, folders 0777, resumable (a file of the right size and digest stays), free space checked
  (console reserve), marker `.ps5pcgl-base` = `ps5pcgl-base/1 <version> <files> <bytes>` written **last**
  (`runtime_base_ready`). A template without `"thin": {"format": "ps5pcgl-thin/1"}` → `ENOTSUP` (everything stays thick).
- **Thin prefix** (`runtime_prefix_prepare_layout`, flags `RUNTIME_PREFIX_THIN_OK` / `RUNTIME_PREFIX_THIN_NEW`): only for a
  **new** prefix (a new game, or "Reset Windows" moved the old one away — `prefix_reset_pending`) and only when the layer of
  that version is ready: every template folder (`dirs` + the parent of every file, layer files too — Wine 1083 serves no
  folders), the own files, stamp `thin/1:<version>` last. An existing thick prefix is never made thin. A thin prefix on a new
  runtime version: the new version's layer first, then the own files under `drive_c/windows`, missing folders/files and the
  stamp. Without the layer (e.g. a rollback to a runtime without `base_layers`) a thin prefix **becomes thick** (the old
  refresh of `drive_c/windows/**` and of missing files) — the game still starts.
- **`[prefix] base` lines** (`base_lines`, stateless — also when the Epic profile is rendered again at the start): the layer of
  the thin prefix's stamped version when its marker is ready; then the pool when its folder exists (thick prefixes too:
  MFC/PhysX from the pool for every game).
- **Pool** (`src/redist_pool.c`): `/data/prospero-win/redist/windows/{system32,syswow64}/` (`APP_PATH_PW_REDIST`). When the
  runtime has `base_layers`, `vc_redist_prepare_pool` adds every DLL found in a game's installer (MFC etc.) to the pool, and a
  name the pool already has is not "missing" (another game needs no installer); `physx_redist`, after an extraction, adds
  `physxcudart_20.dll` and `PhysXDevice.dll`. Rules: DLL name `[A-Za-z0-9_.-]`, lower case, folder by PE machine (i386 →
  `syswow64`, x86-64 → `system32`, others refused), a name Wine has as a builtin is not pooled, an existing file stays, atomic
  write (never over a file: `link`), ≤ 64 MiB. No Microsoft binaries in the package — only what owned games' installers had.
- Diagnostics `runtime.stage 885`: 1 layer installed, 2 layer ready already, 3 new prefix thin, 4 thin kept, 5 thin → thick,
  6 + 10 × n — n DLLs added to the pool; `runtime.failed 885` = errno of the layer install (the prefix stays / becomes thick).

**Not done (BACKLOG):** removing layers older than the previous version (contract: keep the current and the previous — today
all stay, each about the size of the template's `drive_c/windows`); merging `<runtime>/prefix-vcredist.reg` /
`prefix-fonts.reg` into existing prefixes (new prefixes get them from the `.19` template); publishing DLLs extracted before the
update to the pool (the pool collects from the first start on `.19`).

## 8. Files

`src/runtime_prospero.{h,c}` (capabilities, generator, thin prefix, layer), `src/game_profile.{h,c}` (record v12),
`src/game_preset.c`, `src/game_launch.{h,c}` (`prefix_stage`, `base_lines`, `runtime19_spec`, M2 in `session_reason_note`,
the pool in the PhysX/VC++ step), `src/session_state.{h,c}`, `src/redist_pool.{h,c}`, `src/vc_redist.{h,c}`,
`src/app_paths.{h,c}` (`APP_PATH_PW_BASE`, `_REDIST`, `_STATE`), `src/ui_model.h`, `src/ui_bridge.c`, `src/app_shell.{h,c}`,
`src/ui_screens_system.c`, `lang/*.lang`.
