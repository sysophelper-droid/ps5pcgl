# Pad in a game (item 54)

[Polska wersja](../GAME_PAD.md)

The DualSense in a Windows game started by the prospero-win runtime (`PPSA99995`): as an Xbox pad (XInput) or as a native
DualSense (touchpad, gyroscope and accelerometer, adaptive triggers, rumble, light bar), chosen in the game profile.
In PS5 trial K12, an XInput game should respond to sticks, buttons and triggers. A game with native DualSense
support should also respond to touch, motion and controller effects where it uses them.

## 1. Division of work: the app and the runtime

| Part | Who | Where |
| --- | --- | --- |
| Reading the pad in the game, XInput (controller 0), XInput rumble | runtime v0.2.0 (`pw_pad_ps5`, Wine `xinput1_3` patch 0470) | title `PPSA99995` |
| Native DualSense: USB device `054c:0ce6` seen through SetupAPI/HID, DirectInput and raw input; touchpad (2 fingers), motion sensors, the game's output reports | fork patch 0004 (PC5, Wine 0474–0476), capability `dualsense` since `0.2.0-ps5steam.3` | title + `ntdll`/`xinput1_3`/`wow64win` |
| Light bar and trigger effects from the game's reports (`scePadSetLightBar`, `scePadSetTriggerEffect`), the console's colour restored and effects switched off on close | fork patch 0005 (PS5Steam) | title |
| Mode choice in the game profile, default pad per game, `[input]` in the `.profile`, presets, refusing a mode the runtime lacks | **app** | `game_profile.c`, `game_launch.c` (`build_spec`), `runtime_prospero.c`, editor “Game profile → Controls” |
| Leaving the game with Options + Create (1 s), physical USB keyboard and mouse | runtime (patch 0001, `pw_hid_ps5`) | title |

The app never touches the pad while a game runs — the runtime does everything on the game's side. The app is responsible
for **which mode** the title gets and for the profile passing the installed runtime's parser (an unknown key = the whole
profile refused).

## 2. Modes and `[input]`

| Mode in the editor | `GAME_INPUT_*` | `.profile` | What the game sees |
| --- | --- | --- | --- |
| Xbox controller | `XINPUT` | `preset = ps5steam-xinput`, `mode = xinput` | XInput controller 0 (buttons, sticks, analogue triggers, two-motor rumble); SDL gets `SDL_JOYSTICK_RAWINPUT=0` |
| DualSense | `DUALSENSE` | `mode = dualsense` (no preset) | USB DualSense pad: touchpad, motion, light bar, adaptive triggers, rumble; **XInput sees no pad at all** |
| Keyboard and mouse | `KEYBOARD_MOUSE` | keyboard preset + `mode = keyboard` + every button explicit | keys and the pointer |
| Mixed | `MIXED` | preset + `mode = xinput` + the bound buttons | the XInput pad and the bound keys at once |
| Automatic | no `INPUT` bit | as above for the mode the rule picks | §3 |

`mode = dualsense` only with the runtime's `dualsense` capability. A DualSense chosen explicitly on a runtime without it →
XInput (`input_fallback`), and the editor shows under the mode row “The installed runtime does not support DualSense mode: the game will
get an Xbox controller (XInput).”.

**A pad mode is the pad alone** (fix of the night of 2026-10-27): in `xinput` and `dualsense` the generator writes no
keyboard preset (`runtime_preset_dropped`). Before, “Xbox controller” or “DualSense” chosen in a profile that still had an
`arrows`/`wasd` preset (the keyboard default of an old game or an earlier choice of the player) gave the title the pad
**plus** the preset's keys and pointer — `pw_game_input_overlay` keeps the preset's bindings and takes only `mode` from the
profile. `game_launch` never passes bindings in the pad modes anyway, so now both places say the same. Next to the pointer,
speed and binding rows in a pad mode the editor shows: “Controller modes give the game only the controller: no bindings, no cursor.
Controller with keys: “Mixed”.”. The bindings stay in the profile (they come back after switching to mixed/keyboard).

## 3. Default pad (no choice of the player)

Description and the table of signals: [GAME_PROFILES.md](GAME_PROFILES.md) “Default pad: chosen per game” („Domyślny pad: wybierany per gra”). In short:
the default is the **Xbox pad**. DualSense only on a runtime with the `dualsense` capability **and** when the game really
reads a DualSense: SDL with the HIDAPI PS5 driver (marker `SDL_JOYSTICK_HIDAPI_PS5` in `SDL2.dll`/`SDL3.dll` or in the exe),
Unity Input System with the `DualSenseGamepadHID` layout, Rewired with the DualSense name, `libScePad`, the list of known
games (Sony's ports). The bare presence of a library is not enough. Old DirectDraw/D3D8 games without XInput → keyboard
(`arrows`).

**Trine 2 (K12, 2026-10-27).** The game got "DualSense (automatic)", and the right stick was stuck to the left. Diagnosis
(research/RUNTIME_PEERS_2026-10-27.md §2.3): the runtime emulates the DualSense
correctly (USB: X/Y left stick, Z/Rz right, Rx/Ry = L2/R2), but a game without DualSense support reads it as a plain joystick
with the Xbox layout — the L2 axis at rest = right stick X to the left. The old heuristic counted the bare SDL2/Unity/Rewired
file; an old SDL2 (before 2.0.14) has no PS5 driver. Now only the marker in the file's content counts, and Trine 2 (`35720`)
is also on the "always Xbox" list. The Trine 2 profile from the console has the `PE_IMPORT_SDL` bit without the new markers,
so it shows “Automatic: Xbox controller” right away (no new launch needed).

## 4. Diagnostics (codes only)

| Event | Value | Meaning |
| --- | --- | --- |
| `profile.stage 6` | `error` = `RUNTIME_INPUT_*` (+10) | mode written to the `.profile`: 0 `xinput`, 1 `dualsense`, 2 `keyboard`, 3 mixed; +10 = keyboard preset left out in a pad mode |
| `profile.stage 2` | `RUNTIME_E_UNSUPPORTED` (15) | the generator refused the profile (e.g. `dualsense` without the capability — should not happen, `build_spec` falls back earlier) |
| `profile.stage 7` (≥ 128) | pad signal mask + 64 + 128 | `build_spec` of every launch (§7): 1 SDL PS5, 2 libScePad, 4 Unity DualSense, 8 Rewired DualSense, 16 known DualSense game (AppID or `.exe` file), 32 the "always Xbox" list, 64 = the `dualsense` mode went into the `.profile`; 128 = the marker of this event (the detection has its own `profile.stage 7` = `compat × 16 + reason` ≤ 54) |
| `runtime.stage 859` / `runtime.failed 859` | mask / count | the line `PW_WINE64 dualsense summary …` of `session-N.log` (runtime `.5`, §7): 1 the game read the report, 2 wrote an output report, 4 motors, 8 light bar, 16 trigger effects, 32 touch, 64 motion; `failed` = `unknown` (> 0) |
| `runtime.stage 860` | count | `PW_WINE64 input switch count=<u>`: mode switches in the session (runtime `.5`) |
| `runtime.stage 856` | 1 / 16 | 1: dead zone / rumble strength lines written (unchanged; triggers, light bar and the switch show in `GameLaunchReport.tuning` bits 2 and 4); 16 (1.4.5, §9): the game's light bar in the cover's colour (`tuning` bit 16), never the colour itself |
| `runtime.stage 863` / `runtime.failed 863` | count | runtime `.6` mouse bindings (§8): `stage` = written to the `.profile` (`tuning` bit 8), `failed` = left out because the runtime lacks `mouse_wheel` (`GameLaunchReport.mouse_dropped`) |

Runtime log (`/data/prospero-win/logs/session-N.log`, FTP 2121): the profile line with the input mode (`xinput`/`dualsense`/
`keyboard`), `PW_WINE64 display … xinput=… dualsense=…`, in the DualSense mode `PW_WINE64 dualsense output=1 motion=OK`,
the first output change `PW_WINE64 dualsense output set=… motors=… light=RRGGBB triggers=…`, `PW_WINE64 dualsense
light=… status=…`, `… triggers=… status=…`, on close `PW_WINE64 dualsense reset triggers=… light=…`.

## 5. Limits

- Dead zone and rumble strength: work from runtime `0.2.0-ps5steam.4` (capability `deadzone`, §6). On `.3` the values stay
  in the profile and the lines are not written.
- Switching the mode during a game: from runtime `.5` (capability `input_switch`, §7) Create + △ for about 1 s in the Xbox,
  mixed and keyboard modes — since 2026-10-30 **always on** in every game (no “Switching in game” row). On runtime `.4`
  and older — only in the profile before the launch (Options + Create closes the game).
  **Fixed controller (criterion 56).** Without the §10 option the title creates the DualSense HID device at startup,
  and XInput sees no pad in `dualsense` mode. In Sony modes Create + △ requires controller switching (§10).
- A second DualSense (upstream #427) is not carried over: one pad, the user's in the foreground.
- Windows.Gaming.Input (PC5 0005) not carried over — UWP/GameInput games see the pad through XInput only.
- In the DualSense mode XInput-only games see no pad — that is why only games with the §3 signals get DualSense by default.

## 6. Runtime `0.2.0-ps5steam.4`: rumble and pad tuning (prepared 2026-10-27, no PS5 trials)

Fork patches 0010–0013 wait in `.local/runtime04/pad/` (integration steps: `INTEGRATION.md` there). Until `.4` is deployed,
§5 applies.

| Patch | Origin | Change |
| --- | --- | --- |
| 0010 | upstream prospero-win #695 (`14f106e`, LGPL-2.1+) | `scePadSetVibrationMode(handle, 2)` right after the pad is opened. The DualSense opens in the haptics mode (1), in which `scePadSetVibration` returns 0 but the motors stay still. The likely cause of K12 "no rumble in any game" |
| 0011 | PS5Steam, names and ranges as in Playden | `[input]` parser: `stick_deadzone` 0–50, `trigger_deadzone` 0–50, `rumble` 0–100 (defaults 0/0/100) |
| 0012 | PS5Steam | the title applies them to XInput pad 0 and the game's DualSense: round stick zone stretched to the full travel, L2/R2 zone, percent of both motors' strength |
| 0013 | PS5Steam | the result of `scePadSetVibrationMode` in the log |

Runtime capability: **`deadzone`**. The generator (`runtime_prospero.c`) writes the three lines only with it, and the `.3`
parser refuses each of them. The zones do not apply to the pointer (`mouse = …`) or to the stick direction keys, which have
their own thresholds. `rumble = 0` switches the motors off; the light bar and the adaptive triggers stay unchanged.

App (done 2026-10-27): the game profile has `deadzone` (sticks), `trigger_deadzone` (L2/R2), both 0–50, and `rumble`
0–100 (record v7, [GAME_PROFILES.md](GAME_PROFILES.md)). Defaults 0/0/100 = the game's own behaviour, so no lines are
written. Records v1–v6 had a dead zone of 20 as the default, which no runtime applied; reading turns 20 into 0 and cuts
values above 50 to 50. `build_spec` cuts to 50/100, `GameLaunchReport.tuning` = lines written (`runtime.stage 856`).
Compatibility test with the `.4` parser: `tests/test_runtime04_pad.py`. Editor: the rows “Stick dead
zone”, “L2/R2 dead zone” (0–50, by 5, 0 = “Game default”) and “Vibration strength” (0–100, by
10, 100 = “Game default”, 0 = “Off”) are ready as the patch `.local/runtime04/app/ui-tuning-rows.patch`
(`app_shell`, `ui_model`, `ui_bridge`, `ui_screens_system`, harnesses and golden images after a PNG review); to be applied by
the owner of `app_shell`.

New runtime log lines: `PW_WINE64 pad vibration_mode=2 rc=…`,
`PW_WINE64 input tuning stick_deadzone=… trigger_deadzone=… rumble=…`.

PS5 trials (after `.4` is deployed):

1. An XInput game with rumble, a profile without tuning: does the pad rumble? In the log `vibration_mode=2 rc=0` and `PW_WINE64 rumble …`.
2. The same game in the DualSense mode (if it supports it): does it rumble?
3. `rumble = 30`: is the rumble clearly weaker than in item 1? `rumble = 0`: is it gone?
4. `stick_deadzone = 30`: does a slight tilt of the stick do nothing, while a full tilt still gives the maximum movement (running, camera)?
5. `trigger_deadzone = 30`: does a slight press of L2/R2 do nothing, while a full press gives full throttle?
6. A game with `mouse = right_stick`, a profile with `stick_deadzone = 50`: does the pointer move as before the change?

## 7. Runtime `0.2.0-ps5steam.5`: DualSense in a game and switching the controls (app, 2026-10-29, no PS5 trials)

Contract with the runtime: [RUNTIME_05.md](RUNTIME_05.md) §0 (capability names, keys, log lines, codes). Research:
research/DUALSENSE_FEATURES.md §5.2, research/INGAME_OVERLAY.md §6.

**Known DualSense games whatever the provider.** `game_pad_known` compares only the Steam AppID, and God of War from Epic has
the id `epic-N` — the game got the Xbox pad. Now `game_profile_pad_known` checks, after the AppID list, also the name of the
`.exe` file (chosen by the player or detected, without the folder and case): `GoW.exe`, `Spider-Man.exe`, `tlou-i.exe`,
`RiftApart.exe`, `GhostOfTsushima.exe`, `HorizonForbiddenWest.exe` (Sony's ports; Returnal left out — file name not
established). The "always Xbox" list (Trine 2) wins over the file name.

**New profile fields (record v9, [GAME_PROFILES.md](GAME_PROFILES.md)) and `[input]` lines.** The generator writes them
only when the runtime manifest declares the capability — the `.4` parser refuses the whole profile with an unknown key (test
`test_runtime_prospero.test_runtime_05_keys_follow_their_capabilities_and_the_04_parser_refuses_them`, the `.4` parser
assembled from the fork patches up to 0014):

| Editor row (“Game profile → Controls”) | Values | Line | Capability |
| --- | --- | --- | --- |
| Triggers: vibration | Off, 10–100 % (by 10) | `trigger_rumble = N` | `ds_extras` |
| Triggers: resistance | Off, 10–100 % (by 10) | `trigger_resistance = N` | `ds_extras` |
| Light bar | As the console, Blue `0030FF`, Red `FF0000`, Green `00C000`, Orange `FF6000`, Pink `FF2080`, Turquoise `00C0C0`, Off `000000` | `light_bar = RRGGBB` (as the console — no line) | `ds_extras` |
| (no row — always on in Xbox, mixed and keyboard modes since 2026-10-30, also in Sony modes with the §10 option) | — | `switch = 1` | `input_switch` |
| Switch keys | From the profile, Arrows, WASD + mouse | `switch_preset = ps5steam-arrows` / `ps5steam-wasd` (without stick keys: `ps5steam-mouse`) | `input_switch` |

The rows show only with the installed runtime's capability (after “Vibration strength”, before the bindings); without it the
editor looks as before. They are not a "choice of controls" (they do not set the `INPUT` bit), so the game's automatic mode
stays. “From profile”: the profile's preset; when a pad mode leaves the keyboard preset out
(`runtime_preset_dropped`), `build_spec` writes it as `switch_preset` so the switch has keys. Without any preset (preset
“Xbox controller”/custom in a pad mode) `build_spec` writes Arrows (decision 2026-10-30, before: `switch=unavailable`) — the editor
says so in a note. In the keyboard and mixed modes the runtime lays the profile's own `[input]` lines over `switch_preset`
(patch 0020), so `build_spec` does not write it there — the switch uses the profile's keys, and the editor shows next to
“Switch keys” the note “In keyboard and mixed modes switching uses this profile's keys…”. Since 2026-10-30 `switch_preset` alone raises the record to
version 9 (the switch is always on, so the choice of keys must survive); the former `input_switch` byte stays in the record
and is read without an error, but a launch does not read it. The cover colour as the light bar — since 1.4.5 (§9).

Editor notes in the DualSense mode: at “Control mode” — “Game haptics (audio) are not supported: the game gets regular
motor rumble.” (only with `ds_extras`), at the triggers — the game's effect wins, at the light bar — the game sets the colour.
In Sony modes “Switch keys” explains the §10 requirement. Help shows the Create + △ row only with `input_switch`.

**Diagnostics (§4).** `profile.stage 7` of every launch (pad signal mask, no game names) tells without FTP why a game got a
given mode. After the session `runtime_session_classify` reads `PW_WINE64 dualsense summary …` and `PW_WINE64 input switch
count=…`; a damaged line (field missing, `light`/`motors` > 1, bad hex, a number > 19 digits) = no line, so no event;
`game_launch_finish` sends `runtime.stage/failed 859` and `runtime.stage 860` (tests: `test_runtime_launch`,
`test_game_launch`, harness with ASan/UBSan).

**Performance overlay (works already on runtime `.4`).** “Runtime options → Performance overlay”: Off / FPS / Extended (the
`show_fps` byte 0/1/2, record v9). Extended = `show_fps = false` + `[debug] env =
DXVK_HUD=fps,frametimes,memory,gpuload` (Playden's values), only for Direct3D 8–11 games through DXVK; OpenGL (Zink), GDI
and Direct3D 12 get the plain counter (`show_fps = true`), the editor says so. The HUD takes 1 of the 5 `env` lines: with
five variables of the player the choice is refused (message “The runtime will not accept
this value”), and with the overlay on a fifth variable — `PROSPERO_ENV_TOO_MANY`. `GameLaunchReport.overlay` = 0/1/2.

PS5 trials (after `.5` is deployed, one question = one check):

1. God of War (Epic) without a choice of controls: does “Control mode” show “Automatic: DualSense”?
2. That game after the launch: is there `profile.stage 7` in the logs with a value ≥ 128 and bit 16 (e.g. 144 or 208)?
3. An XInput game (Hue), “Triggers: resistance” 50 %: do L2/R2 resist in the game?
4. The same game, “Triggers: vibration” 50 %: do the triggers vibrate together with the rumble?
5. The same game, “Light bar: Orange”: does the bar glow orange in the game and go back to the console's colour after leaving?
6. Hue with “Switch keys: Arrow keys”: does Create + △ for 1 s change the mode (1/2/3 pulses)?
7. After leaving that game: is there `runtime.stage 860` in the logs with the number of switches?
8. art of rally (DualSense): after leaving, is there `runtime.stage 859` with bit 1 (the game read the report)?
9. A game in the DualSense mode: does Create + △ change nothing (blocker)?
10. A DXVK game (OTXO) with “Performance overlay: Extended” on runtime `.4`: is FPS, a frame time graph and memory visible in the corner?
11. An OpenGL game with “Extended”: is the plain FPS counter visible?
12. Runtime `.4` with a profile that has triggers/light bar set: does the game start (lines left out)?

## 8. Runtime `0.2.0-ps5steam.6`: mouse wheel and side buttons on the pad (app, 2026-10-30, no PS5 trials)

Contract with the runtime: [RUNTIME_06.md](RUNTIME_06.md) §0 and §1 "0021 — mouse". Fork patch 0021 accepts new binding
values for a button or a stick direction in the profile's `[input]`: `mouse_x1`, `mouse_x2` (the mouse's side buttons: back,
forward) and `mouse_wheel_up`, `mouse_wheel_down`, `mouse_wheel_left`, `mouse_wheel_right` (one wheel notch — `WHEEL_DELTA`
120 — per press; a stick direction works like a button, so one notch per tilt). The runtime declares this with the
capability **`mouse_wheel`** (`RUNTIME_CAP_MOUSE_WHEEL`). The `.5` parser refuses the whole profile with any of these names,
so the app writes them only for a runtime with that capability.

**Editor (“Game profile → Controls” → key picker).** The “Choose a key” window gets a seventh row only when
the installed runtime declares `mouse_wheel`: “Mouse X1”, “Mouse X2”, “Wheel U”, “Wheel D”, “Wheel L”, “Wheel R” (wheel up,
down, left, right — short like “Mouse L/R”; the binding row shows the full name: “Mouse: X1 (back)”, “Wheel: down” and so
on). Without the capability (runtime `.5` or not checked yet) the window looks as before (66 keys), and the UI bridge refuses
such a value (`EINVAL`). Help of a row bound to the wheel: “Mouse wheel: one notch per press. Side buttons:
X1 back, X2 forward.”. The row works in the keyboard
and mixed modes, like other keys (in the pad modes bindings do nothing — §2).

**A profile saved earlier, a runtime without `mouse_wheel`** (e.g. the runtime rolled back to `.5`). `build_spec` turns
every such binding into `none` (a button without a key: nothing in the keyboard mode, the plain pad button in the mixed
mode — not the preset's key), counts them in `GameLaunchReport.mouse_dropped` and sends `runtime.failed 863` = the count.
The generator (`runtime_profile_render`) would refuse such a value without the capability anyway (`RUNTIME_E_UNSUPPORTED`),
but it never gets one — **the game always starts**. Under the row of such a binding the editor shows the note “Works from
runtime 0.2.0-ps5steam.6. The installed runtime skips this binding.”; the binding stays in the profile and works again once `.6` is installed. With the
capability: the lines go into the `.profile`, `tuning` bit 8, `runtime.stage 863` = the number written.

**Game profile format: record v11** ([GAME_PROFILES.md](GAME_PROFILES.md)). A binding is a 16-bit word; the new values
`0x103`–`0x108` (`GAME_BIND_MOUSE_X1` … `GAME_BIND_MOUSE_WHEEL_RIGHT`) fit in it without a layout change, but an app from
before this change would take a v10 record with them as corrupt (`EINVAL`, `profile.stage 3`). That is why a record with at
least one such binding has version **11** (the v10 layout, the “Custom Wine channels” string always present, possibly empty);
without them a record is still written with the lowest version that holds it (v1–v10). Reading v1–v10 is unchanged; v1–v10
with a value `0x103`–`0x108` = corrupt.

**Effects of rolling the app back.** An older app (e.g. `14d66c40c5c0`) reads a v11 record as "newer" (`ENOTSUP`,
`profile.stage 4`) and does not overwrite it: launching that game ends with the message “The game profile is damaged or
was saved by a newer version.”, and the editor offers
“Restore defaults” (removes this game's profile). This affects only games where the player bound a `.6`
mouse value; all other profiles have version ≤ 10 and keep working. Before rolling the app back it is enough to remove those
bindings in the new one (square on the row) — the profile goes back to v10 or lower.

**Presets — unchanged (decision).** The app's presets are “Xbox controller”, “WASD + mouse” and “Arrow keys”
(`game_profile_apply_preset`, files `ps5steam-*.input`); there is no strategy preset. The wheel was not added to a preset
because: (1) a preset stored in the profile would raise the record to v11 for everyone who picks it and break rolling the
app back; (2) on runtime `.5` the binding would be left out, so the preset would behave differently depending on the
runtime; (3) in “Arrow keys” scrolling is already on L1/R1 (PgUp/PgDn), and “WASD + mouse” has no free buttons; (4) the wheel on
a stick gives one notch per tilt, not continuous scrolling. The player binds the wheel themselves (e.g. L3/R3 in “Arrow keys”
or the d-pad in the mixed mode).

Tests (host): `test_game_profile` (words `0x103`–`0x108`, names, record v11 and refusing v1–v10 with them),
`test_runtime_prospero` (names only with `mouse_wheel`; the `.5` parser — patches up to 0020 — refuses the profile, the fork
parser with 0021 takes it), `test_game_launch` (runtime `.5`: `none` + `runtime.failed 863`, the game starts; runtime `.6`:
the lines and `runtime.stage 863`), `test_app_shell`/`test_navigation` (the seventh row only with the capability, grid
bounds), `test_ui_bridge` (refused without the capability), `test_ui_screens` (views `keys-mouse`, `profile-mouse-wheel`,
`profile-mouse-unsupported`).

PS5 trials (after runtime `.6` and this app are deployed; no physical mouse needed, one question = one check):

1. “Controls” of a game in the keyboard mode, the key picker: is there a seventh row “Mouse X1 … Wheel R”?
2. R1 = “Wheel D”, L1 = “Wheel U”, `mouseprobe.exe` as a local game: does one press of R1 give one `WM_MOUSEWHEEL`
   (−120), and L1 (+120)?
3. The same game, L3 = “Mouse X1”: does `mouseprobe.exe` show `WM_XBUTTONDOWN`/`UP` (X1)?
4. A game that scrolls a list with the wheel (e.g. a strategy menu) in the mixed mode, R3 = “Wheel D”: does the list scroll by
   one step per press, while the pad keeps working?
5. Logs (`make capture`) of the launches in items 2–3: does the launch of item 2 (R1 + L1) give `runtime.stage 863` with the
   number 2, and the launch of item 3 (+ L3) the number 3 (every runtime `.6` mouse binding is counted at launch), with no
   `runtime.failed 863`?
6. The runtime rolled back to `.5`, the same game: does it start, do the wheel buttons do nothing, and is there
   `runtime.failed 863` in the logs (with the number 3 after item 3)?
7. On runtime `.5`: does the key picker have no seventh row, and does the R1 row show the note “Works from runtime 0.2.0-ps5steam.6…”?

## 9. 1.4.5: the light bar in the cover's colour, the triggers in the in-game menu and after the pad comes back (runtime `0.2.0-ps5pcgl.39`, fork 0117)

Backlog item "Light bar from the cover or picture colour, adaptive trigger emulation in Xbox mode" (PC5,
research/PEERS_2026-12-12.md §2.2). Trigger emulation in Xbox mode exists since runtime `.5` (§7:
"Triggers: vibration" and "Triggers: resistance", 10–100 % in steps of 10 — more than the proposed 25/50/75/100 %, so the
record and the rows stay). 1.4.5 adds what was missing:

**The light bar in the cover's colour (app).** A game on "Light bar: Match console" gets the line `light_bar = RRGGBB` in its
`.profile` with the colour the pad's light bar had in the app menu for the cover of **this** game ([LIGHT_BAR.md](LIGHT_BAR.md),
`lightbar_cover_color`) — only when Settings → General "Controller light bar" is on (the default) and the runtime has
`ds_extras`. The profile's own colour (Blue … Off) wins. Without a colour (a grey cover, a cover still loading, a game started
from its Home tile, the setting off): no line, as before. Flow: the frame loop (`video_ps5.c`) →
`ui_bridge_cover_light(appid, colour)` (on a change only) → `UiBridgeOps.cover_light` → `NetOps.cover_light` (atomic,
`appid << 32 | RRGGBB`) → `GameLaunchOps.cover_light_appid/cover_light` → `build_spec` (only for the matching AppID). No new
file or profile field — a rollback to 1.4.4 loses nothing. The app sends the colour in
every mode; the runtime decides whether it shows (below, "The light bar's owner"). App diagnostics: `runtime.stage 856` = 16
and `GameLaunchReport.tuning` bit 16, without the colour; the runtime's session log is colour-free too since `.39`:
`PW_WINE64 light_bar=set status=…` (up to `.38`: `light_bar=RRGGBB`).

**The light bar's owner (runtime, fork 0117; user decision 2026-12-15).** A game in DualSense or PlayStation (DualShock 4)
mode that sets the light bar itself (an output report with a colour) uses its own colours natively and changes them freely
throughout the session: each of its reports reaches the pad as before, and from its first such report the setting's colour
(the cover or the profile's colour) is **never** sent again — not when the pad comes back (the runtime then sends the game's
last colour, which the reconnected pad lost), not after the in-game menu closes, not after a mode switch or a re-created
device. Until the game sets a colour, and in every other case (Xbox and keyboard modes, a HID-mode game that never sets the
light bar), the light bar has the setting's colour from the pad's opening. The setting's colour is visible before the game's
first report with a colour — accepted by the user (no waiting, no recognising the game). Logic: `PwLightOwner`
(`native/pw_wine_display.h`), host test `test_light_owner` (among others five successive game colours with nothing of ours in
between). Log: at the end `game_light=<n>` (the game's colours) in the `PW_WINE64 pad extras …` line.

**The triggers in the in-game menu and a pad that comes back (runtime, fork 0117).** The profile's effect ("resistance" or
"vibration") is taken off when the in-game menu opens (Options + Create) and comes back as it is at that moment when the
menu closes (the game's rumble is followed meanwhile, but not sent). A pad that comes back (reconnected, or handed back by
the system's menu) gets the trigger effect and the owner's light bar again (the game's colour when it set its own, else the
setting's colour if it was already sent) — so far they were set only when the pad opened; the input switch's colour, while
it shows, stays. Trigger effects the game set are never touched. Log: `PW_WINE64 trigger extras=menu|resume|again`
(the first send or a failure), `PW_WINE64 light_bar again status=…` on a failure, at the end `PW_WINE64 pad extras
backs=<n> menu_pauses=<n> game_light=<n>` (numbers only). The `[input]` contract is unchanged — the new behaviour applies to profiles that
already have these keys.

**Row descriptions.** "Triggers: vibration" / "Triggers: resistance" say "not in the in-game menu", "Light bar" —
"Match console: the cover color when "Controller light bar" is on in Settings" (keys
`profile.trigger.help_*`, `profile.lightbar.help`; the former `sys.controls.help.trigger_rumble/trigger_resistance/light_bar`
removed).

**Tests (host).** Fork: `test_pw_wine_display` (`test_trigger_extras_menu_and_back`: the menu, the pad coming back; `test_light_owner`: the light bar's owner; Mac ASan/UBSan and the Linux image). App: `test_game_launch.test_cover_light_bar_for_a_console_light_bar_profile`,
`test_ui_bridge` (scenario `wave4`, 4374–4380). PS5 trials cover choosing the cover and profile colours, retaining
the colour set by the game, and restoring the colour and trigger effects after reconnecting the controller.

## 10. Switch controller in game (test, 1.4.6 + runtime .40)

Turn on “Switch controller in game (test)” in Game profile → Controls. It defaults to off per game.
The row requires both `overlay` and `pad_switch`. With the Options + Create menu enabled and Xbox, DualSense
or PlayStation selected, the launcher writes `pad_switch = on` in `[overlay]`. It also keeps
`switch = 1` and `switch_preset` in `[input]`. Pair app 1.4.6 with the `pw.bin` containing patch 0127.

- **Options + Create** opens the controller selection menu. Changing the controller preserves the current mapping.
- **Hold Create + △** for about one second to cycle through controller → mixed → keyboard → controller.
  Mixed mode sends both controller and key input. In keyboard mode the selected controller stays connected
  with neutral input. Switching back restores input from the last selected controller.

Starting in mixed or keyboard mode, disabling the menu or using an older runtime retains the previous behaviour.
After a menu change the game must detect a reconnected controller. Some games need a restart.
The starting mode in the profile remains independent. To revert, turn the option off and restart the game.

The row disappears when the launcher detects a missing or outdated runtime. A custom `DXVK_HUD` must include
`menu` or leave room to append `,menu`. Otherwise the keyboard shortcut retains its previous behaviour.
The launcher ignores `PW_PAD_SWITCH` in old profiles and rejects it in the editor. The title sets it.
