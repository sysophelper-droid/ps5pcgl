# Controller light bar in the cover's colour (1.4.5)

[Polska wersja](../LIGHT_BAR.md)

While the app menu (UI 2.0) is on screen, the DualSense light bar takes the dominant colour of the cover of the game under the
cursor. The feature is **on by default** and has a switch in Settings.

The `test_pad_lightbar` host test covers colour selection, rate limiting and restoration of the system colour.
PS5 trials cover scrolling quickly through covers, reconnecting the controller, and returning from a game to the menu.

## 1. What the player sees

- Settings → **General** → **"Controller light bar"**: On (default) / Off. Cross, ← and → toggle it.
- On: the bar's colour follows the cursor — a library grid tile, a start screen carousel card, the game screen and the dialogs
  over it (profile, options). A game without a cover, with a black-and-white or grey cover, and screens without a game (Settings,
  Accounts): the system colour. A cover still loading: the previous colour stays (no flicker while scrolling).
- The system colour comes back: before a game starts (from the pre-start check on), when the app goes to the background, when
  you leave the app (also "Restart now" after an update) and after switching to Off.

## 2. The cover's colour

`lightbar_cover_color` (`src/pad_lightbar.c`) computes the colour once per cover from the already decoded thumbnail (180 × 270,
XRGB32):

1. Samples from a grid of at most 32 × 32 points (images up to 4096 × 4096; larger and invalid ones are refused, never read past).
2. Near-black (value < 40/255), near-white (smallest channel > 215) and grey (saturation < 50/255) samples are left out.
3. Colourful samples go to 24 hue bins (15° each) weighted by saturation × value; the bin with its neighbours of the largest
   weight wins, the colour is their weighted average.
4. Fewer than 2% colourful samples → no colour (the system colour).
5. Boost: saturation × 2 + 60 (at most 255), full brightness — an LED washes pale colours out, and the hue is what tells covers
   apart.

Cache: the last 64 covers (AppID + thumbnail texture), "no colour" too; a new texture (a changed cover) is computed again, the
oldest entry is replaced.

## 3. Writes to the pad

- `lightbar_step` once per frame: a colour is written (`scePadSetLightBar` through `pad_light_set`, `src/input_ps5.c`) only when it
  changes, **at most once per 100 ms** — a cursor flying over covers does not flood the pad, and the last colour arrives.
- The system colour comes back (`scePadResetLightBar`, `pad_light_reset`) **without delay**, only when we wrote a colour before.
- A failed call: retried after 1 s (colour or restore), the code in diagnostics. Exception: while a game is starting the
  system colour's restore does not wait for that delay — tried at once and every frame until it works (a quick start never gets
  our colour).
- The frame state (`lightbar_state`, `src/pad_lightbar.c`): "a game starting" = `UI_LAUNCH_PREFLIGHT`..`UI_LAUNCH_WAITING`
  (`lightbar_launching`; a `_Static_assert` pins the order of the states — a new state has to be classified there).
- A new pad handle (reconnect, user switch): the state is forgotten — a new handle has the system colour, the colour is written
  again.
- Background: `sceSystemServiceGetStatus` every 500 ms, byte 5 (`isInBackgroundExecution`). When the call fails there is no
  background detection (`ui.lightbar 4` once); a game start and exit still restore the colour.
- Exit: in the cleanup of `video_show_screen`, before the pad is closed. A process crash: the colour stays until the system
  closes the handle (not checked on the console).
- **Limitation — background:** the restore in the background works only while the app's UI loop runs. If the system suspends
  the app as soon as it leaves the foreground, the 500 ms poll never sees it — the system then decides the bar's colour (to be
  checked on the console, trial L8). Byte 5 of the status is the OpenOrbis/PS4 layout; a field that never changes is not
  detected (the "a 0 reading first" rule only guards against a stuck 1).

## 4. Diagnostics (`ui.lightbar`, INFO)

| `result` | Meaning | `error` |
|---|---|---|
| 1 | a light bar call failed (the first of a series) | negative SCE code |
| 2 | the system colour came back | 1 a game starts, 2 background, 3 exit |
| 3 | the background state changed | 0 foreground, 1 background |
| 4 | `sceSystemServiceGetStatus` does not work (once) | SCE code |
| 5 | at exit: the number of colour writes | 0–1,000,000 |

Never colours, AppIDs or game names.

## 5. The setting and its file

`UiPrefs.ext_flags` bit 0 (`UI_EXT_LIGHTBAR_OFF`) in a new file **`ui-ext.bin`** beside `ui-hz.bin` (24 B: `"PS5UIEX1"`, u32
version 1 @8, u32 flags @12, zeros @16..19, CRC-32 of bytes 0..19 @20). 1.4.4 and older never open it — a rollback loses nothing
they know, the bar simply does not light up in a cover's colour. Absent, corrupt or newer file = the defaults (On). Bits this
version does not know are kept when it saves. Intent `UI_INTENT_PREF_LIGHTBAR` (1 on / 0 off), written on the worker like the
other settings files (each file on its own). i18n keys: `settings.lightbar`, `settings.lightbar_help_on`,
`settings.lightbar_help_off`, `settings.lightbar_extra` (+ the General group description).

## 6. Modules and tests

- `src/pad_lightbar.c/.h` — colour, cache, decisions and the write limit (pure logic, host tests).
- `src/input_ps5.c` — `pad_light_set` / `pad_light_reset` on the pad handle.
- `src/ui_screens.c` — `ui_view_focus_game` (the game in focus).
- `src/video_ps5.c` — the frame loop: state (setting, game start, background, menu), cover, write, restore at exit.
- `src/ui_bridge.c` — `ui-ext.bin` (`ui_prefs_ext_encode/decode`); `src/app_shell.c`, `src/ui_screens_system.c` — the row and help.
- Tests: `tests.test_pad_lightbar` (synthetic images, refusals, cache, the 100 ms limit, restore at game start and exit, retries),
  `tests.test_ui_bridge` (the `ui-ext.bin` file, save and read back after a restart), `tests.test_app_shell` (the row),
  `tests.test_ui_screens` (`settings-lightbar`), `tests.test_diagnostics` (`ui.lightbar`).
