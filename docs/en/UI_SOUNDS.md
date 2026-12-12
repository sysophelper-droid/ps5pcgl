# Interface sounds

[Polska wersja](../UI_SOUNDS.md)

Status: **confirmed on PS5 2026-11-02** (version 1.0.1, build `16b95e2207d1`, folder install): the move and tab sounds and the switch work (the user: “all the features work”).

## 1. Goal

A short sound when the cursor moves between menu items and when a tab changes (library, game details), like in the console's
menus. Settings has an “Interface sounds” row („Dźwięki interfejsu”): **On** (default) / **Off**.

## 2. Sounds

Both sounds are synthesized in code (`src/ui_sound.c`), with no sound files and no third-party samples: 48 kHz, 16-bit,
stereo (the same signal in both channels), sines with an exponential decay and a 1 ms attack (no click at the start).

| Sound | When | Character | Length |
| --- | --- | --- | --- |
| Move (`UI_SOUND_MOVE`) | the cursor went to another element: a list, the library grid, the Start carousel, the on-screen keyboard, dialog buttons, scrolling the text in the “Description” tab | a short “tick” at about 2.1 kHz with a quiet octave | about 30 ms |
| Tab (`UI_SOUND_TAB`) | a library tab change (L1/R1 or the “Show” row of the □ menu) and the game details tabs “Info” \| “Description” | two tones (about 1.05 and 1.57 kHz), stronger than the move | about 85 ms |

- The cursor at the edge of a list that does not wrap (e.g. the last dialog button) makes no sound: navigation counts a move
  only when the focus really changed (`Navigation.moves`). The Settings and menu lists wrap — going from the last row to the
  first one is a move.
- Changing a row's value (←/→, ✕) has no sound; neither does closing the “Description” tab by leaving the details.
- A tab wins over a move in the same frame; a new sound cuts off the previous one (fast scrolling does not queue sounds).
- The console sets the volume (the system's main port); the app has no separate slider.

## 3. Code

- `src/app_shell.c` (pure, no IO): at the end of `app_shell_update_ui` it sets `AppActions.sound` = `APP_SOUND_TAB` when the
  frame produced a `UI_INTENT_TAB` intent or the details switched the “Description” tab, otherwise `APP_SOUND_MOVE` when the
  navigation's `moves` counter grew.
- `src/video_ps5.c` (frame loop, UI 2.0 only): plays the sound when the preferences are loaded and `UiPrefs.sounds_off == 0`
  (before the preferences load — nothing, so “off” never plays at startup).
- `src/ui_sound.c`: one thread with a `sceAudioOut` port (system user `0xFF`, main port, 256 frames per `sceAudioOutOutput`
  call, S16 stereo, as in the SDL audio backend for PS5). The port opens at the first sound and stays open until the app exits;
  after a sound the thread sends two silent grains and sleeps. `ui_sound_play` never blocks the UI thread. A failure of the
  init, the port open or the output turns the sounds off until the end of this run (reported once in diagnostics). Outside the
  native app (payload flavour, host tests) the object is silent.
- Preference: `ui-prefs.bin` **version 6**, byte 19 bit 3 = “off” (`UiPrefs.sounds_off`). The file is written with the lowest
  version that holds the values, so with the sounds on older builds still read it; older files (v1–v5) load with the sounds on.
  Intent `UI_INTENT_PREF_SOUNDS` (value 1 on, 0 off).
- Texts: `shell.item.set_sounds`, `shell.value.on`/`off`, `sys.settings.help.sounds` (`lang/pl.lang`, `lang/en.lang`).

## 4. Diagnostics `ui.sound`

Fixed codes (`UI_SOUND_D_*`), the second value 0 or a negative SCE code — never data: 1 port opened, 2 `sceAudioOutInit`
failed (information only, the port open decides), 3 the port open failed, 4 `sceAudioOutOutput` failed, 5 the thread could not
be created. The `scripts/diagnostics.py` decoder accepts only codes 1–5 with a value ≤ 0.

## 5. Tests (host)

- `tests/test_ui_sound.py` (ASan/UBSan): lengths, silence after the end, no clipping and no click, the same result for any
  split into grains, unknown kinds = silence, the host object is silent.
- `tests/test_app_shell.py` (scenario 56 and the library/details scenarios): the “Interface sounds” row (values, intents),
  `AppActions.sound` — moves in the grid and in a list, list wrap, L1/R1 in the library, “Info” \| “Description”, no
  sound when a value changes or when the details are left.
- `tests/test_ui_bridge.py`: `ui-prefs.bin` v6 (encoding, migration v5 → sounds on, corrupt byte 19), the intent.
- `tests/test_diagnostics.py`: the `ui.sound` event.

## 6. PS5 trials

| No. | Trial | Expected |
| --- | --- | --- |
| S1 | Moving around Start, the library, Settings, the □ menu | a tick on every step, none when trying to go past the edge of a dialog/buttons |
| S2 | L1/R1 in the library; “Info” \| “Description” in the details | the tab sound |
| S3 | Settings → “Interface sounds” → Off; moves and tabs; app restart | silence, also after the restart |
| S4 | On again | the sounds come back at once |
| S5 | Fast scrolling (holding an arrow, L2/R2 in the library) | no stutter of the picture and no queue of sounds |
| S6 | A game launched from the app, then back | the game's sound undisturbed (the app is closed then); after the return the sounds work |
| S7 | The `ui.sound` log | `1` (port opened) at the first sound; no codes 2–5 |
