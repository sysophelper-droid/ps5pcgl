# "My presets" — named game settings, export and import

[Polska wersja](../GAME_PRESETS.md)

Item L3 of the night of 2026-11-15 (NIGHT_PLAN_2026-11-15.md), lane B3 (app). Verification:
GAME_PRESETS_VERIFICATION.md. Game profile: [GAME_PROFILES.md](GAME_PROFILES.md).

## 1. Goal

A player tunes one game's settings (controls, graphics, runtime options…) and wants the same in other games — today they
have to be clicked through in each one. "My presets" save a game's settings under a name, let any game use them, and the
games that use a preset **change together with it**. A preset and one game's settings can be written to a file on USB or
`/data` and read back (e.g. on another console). No community part, no server.

## 2. What a preset covers

A preset holds the game-independent part of the profile (`game_preset_capture`):

| Group | Profile fields |
| --- | --- |
| Graphics | `graphics` (with the `GAME_OVERRIDE_GRAPHICS` bit; no bit = "Automatic" — each game's own detection), `ddraw` |
| Controls | `input_mode`, `preset`, `mouse_stick`, `mouse_speed`, `deadzone`, `trigger_deadzone`, `rumble`, `buttons[17]`, `stick_keys[8]` (with the `GAME_OVERRIDE_INPUT` bit; no bit = the game's default controls, e.g. keyboard for old DirectDraw games) |
| Pad extras | `trigger_rumble`, `trigger_resistance`, `light_bar`, `input_switch`, `switch_preset` |
| Runtime options | the whole `runtime` block (desktop, scaling, view, FPS overlay, CPU, scheduling, shared input, fast clock, `[debug] env` variables), `wine_debug`, `wine_channels` |
| Other | `cloud_off` (cloud sync; "On" - `cloud_on` from the file beside the record - stays the game's own choice: saving and updating a preset from the editor keep it and the game's frame limit, unsaved too; an Off preset turns it off), `steam_mode` (Steam emulation), `language` ("Game language"; a game without it gets the fallback as before) |
| Runtime `.19` (record v12) | `players`, `audio`, `refresh`, `overlay`, `guard`, `no_frame`; the `GAME_INPUT_PLAYSTATION` mode in the controls ([RUNTIME_INTEGRATION_19.md](RUNTIME_INTEGRATION_19.md) section 2) |

A preset **never** holds the executable, arguments, working directory, SteamStub-free copy, detection, favourite, play
time, compatibility or DRM — those belong to one game.

## 3. Behaviour

- **"Save as my preset…"** — name from the keyboard (1–47 bytes of UTF-8, no control characters, surrounding spaces
  dropped, no duplicate names — ASCII case ignored). The preset takes the game's settings **as the editor shows them**
  (unsaved changes too), the game uses it at once and its stored profile gets the settings (a record is made also for a
  game without a stored profile).
- **"Use for this game"** — the preset's settings go into the game's stored profile (through the editor's own merge:
  `game_launch_profile_edit`, under the launch pipeline's lock); the game's executable, arguments and folder stay. The
  editor's unsaved changes are saved first, then the editor loads the profile again.
- **"Update from this game's settings"** — the preset takes the game's current settings and **every game using the
  preset** gets them in its profile (materialised: the launch reads only the profile, the launch pipeline is unchanged).
  A game whose profile is gone (removed with its data) loses its link; a game that could not be written is counted — the
  notice says "not every game could be changed".
- **An own change of a setting unlinks the game** — after every editor save (`net_profile_save` → `game_preset_saved`)
  a linked game whose covered settings differ from its preset stops using it (its settings stay). So the next preset
  update never overwrites the player's choice.
- **"Stop using the preset"** — the game no longer changes with the preset; its settings stay.
- **"Rename…"**, **"Delete preset…"** (asks first) — after a delete the games keep their current settings.
- **"Export to file…" / "Export game settings…"** — choose a drive (ready ones: internal `/data`, USB); the file is
  `<drive>/ps5pcgamelauncher/presets/preset-<name>.ps5pcgl` or `…/game-<stem>.ps5pcgl` (stem = `steam-220`, `epic-7`…;
  never the game's name). The same file is replaced (atomic: temporary file, `fsync`, `rename`).
- **"Import from file…"** — `.ps5pcgl` files (any extension case) from `ps5pcgamelauncher/presets/` and from the root of
  every mounted drive (read-only USB too), up to 24, sorted by drive then path. Links, folders, damaged and oversized files
  are skipped. A preset file becomes a new preset (a taken name → "Name (2)"…); game settings go into the current game
  (executable, arguments and working directory only from a file of the **same** game) and the game loses its preset link.

## 4. Interface

"Game profile" gets a last row **"My presets"** (value: the preset in use or "Own settings") — only when the build has the
op (`UiBridgeOps.preset_run`; without it there is no row and the screen looks as before). Cross opens a menu on the right
(`NAV_CONTEXT`, `APP_MENU_PRESETS`) and reads the list again:

| Menu | Rows |
| --- | --- |
| My presets | the presets (value "In use" or "N games") or a state row (loading / none / failed / damaged file), "Save as my preset…", "Stop using the preset" (when the game uses one), "Export game settings…", "Import from file…" |
| Preset (name as the subtitle) | "Use for this game", "Update from this game's settings", "Rename…", "Export to file…", "Delete preset…" |
| Export to | drives with their free space; drives that are not ready are disabled |
| Import from file | the files (preset: its name; game: "Game settings", value "file · drive") or a state row |

Sub-menus switch in place; circle in a sub-menu goes back to the list, circle on the list back to "Game profile". The menus,
the name keyboard and the delete question belong to the editor (they neither close nor save it); leaving them elsewhere
saves the editor as before. While a command runs the rows are disabled; a notice tells its result (`UI_NOTICE_PRESET_*`,
texts `notice.preset_*`).

## 5. Files and formats

- `<private root>/presets/presets.bin` (`PrivateStore`, lock `presets.lock`, atomic write with read-back): `"PS5PSET\0"`,
  `u32` version (1), `u32` size, `u32` CRC-32 (CRC field zeroed), `u32 next_id`, `u16` preset count, `u16` link count;
  then presets `{u32 id, u8 name length, u16 record length, name, profile record}` (record = `game_profile_encode`, appid
  `GAME_PRESET_RECORD_ID` 0x0fffffff — versioned and validated like a game profile) and links `{u32 game, u32 preset}`
  sorted by game. Explicit limits: 32 presets, 2048 links, file ≤ ~146 KiB (`GAME_PRESET_SET_FILE_MAX`), buffers through
  `memory_budget`. A damaged or newer-version file: the list shows "The presets file is damaged", nothing is changed or
  overwritten.
- Exchange file `.ps5pcgl` (plain, portable): `"PS5PCGLP"`, `u32` version (1), `u32` size, `u32` CRC, `u8` kind (1 preset,
  2 game settings), `u8` name length, `u16` record length, `u32` game id (kind 2), name, profile record. Size ≤
  `GAME_PRESET_FILE_MAX`. Read with `O_NOFOLLOW`, regular files only, paths only from the two listed places. The file holds
  no secrets (tokens, accounts); kind 2 holds the game id and its relative paths (executable etc.).

## 6. Modules

- `src/game_preset.{h,c}` — pure model (capture/apply/compare settings, names, the set with links, codecs), store and files
  (blocking IO, worker thread), `game_preset_run` (one command) and `game_preset_saved` (unlink after an editor save). No
  network; left out of the non-interactive payload together with `game_profile.c` (`scripts/ps5.py`).
- `src/ui_bridge.c` — `JOB_PRESET` (one command at a time on the `ui-io` worker, after an editor save of the same wake),
  `preset_begin`/`preset_poll`, intent `UI_INTENT_PRESET` (`UI_PRESET_VALUE(command, row, drive)`), names through
  `ui_bridge_profile_text` (`UI_PTEXT_PRESET_NAME`, `UI_PTEXT_PRESET_RENAME + row`), model `UiPresets`.
- `src/ui_bridge_net.c` — `net_preset_run` (drives from `storage_targets_refresh`, private folder, profile writes through
  `game_launch_profile_edit`), hook in `net_profile_save`.
- `src/app_shell.c`, `src/ui_screens.c`, `src/ui_screens_system.c` — row, menus, question, keyboard; texts in
  `lang/pl.lang`, `lang/en.lang` (`menu.preset*`, `shell.item.preset_*`, `shell.value.preset_*`, `shell.gp.preset*`,
  `notice.preset_*`, `confirm.preset_delete.*`, `sys.edit.preset_*`, `sys.profile.help.presets`).

## 7. Diagnostics

`profile.stage` (no preset or game names — codes only): `20 + command` (21 list, 22 save, 23 use, 24 unlink, 25 update,
26 rename, 27 delete, 28 export preset, 29 export game, 30 scan, 31 import), `error` = errno or 0; 33 = games written by an
update (`error` = count); 34 = a game unlinked after its own change.

## 8. Limits and open points

- A change typed in the editor while a command writes that game's profile is replaced by the reloaded profile (the command
  is about those settings anyway).
- A game removed with its data keeps its link until the next update of the preset (then it is dropped; no profile is made).
- The "My presets" row shows the preset's name only after the menu was opened once in this editor session (the list is read
  on demand, no IO on every "Game profile" open).
- Runtime contracts of this night (e.g. new profile keys of lane A) reach presets automatically once the integration adds
  them to the fields of §2 (`game_preset_capture`/`apply`/`same` in one place).
