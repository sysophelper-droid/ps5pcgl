# Text input: pad shortcuts and USB keyboard

[Wersja polska](../TEXT_INPUT.md) · Verification: TEXT_INPUT_VERIFICATION.md

Applies to both on-screen keyboards of the application (UI 2.0):

- **library search** (`NAV_SEARCH`, `SearchEditor`, 64 characters / 128 B),
- **text field** (`NAV_TEXT`, `TextEditor`, up to 511 B): launch arguments, environment variables, SteamGridDB key,
  Epic code, GOG code/address, local game name, “Find game data…” („Wyszukaj dane gry…”), “Search covers by another name” („Szukaj okładek inną nazwą…”).

User requests: pad shortcuts (2026-10-30), USB keyboard everywhere in the application (2026-10-29).

## 1. Caret inside the text

The field has a caret inside the text (previously editing only at the end). The caret is a byte offset, always on a
UTF-8 character boundary (`text_caret`); moving, erasing and inserting work on whole characters ("ż" = 2 bytes). On-screen
keys, space and “Backspace” („Usuń znak”) act at the caret; “Backspace” removes the character **before** it. After opening the field
and after “From Steam” („Ze Steam”) the caret is at the end. A long text scrolls so the caret stays visible ("…" on the left).

Functions (`src/library_search.c`): `search_editor_edit`/`text_editor_edit` (`TEXT_MOVE_LEFT/RIGHT/HOME/END`,
`TEXT_ERASE_BACK/FORWARD/ALL`), `search_editor_insert`/`text_editor_insert` (one character, valid UTF-8, no control
characters; byte and character limits as before), `*_shift`, `text_case_swap`.

## 2. Pad shortcuts

| Button | Action |
|---|---|
| ✕ | types the focused key (unchanged) |
| L2 / R2 | caret left / right (holding repeats: 450 ms, then every 130 ms) |
| L1 | erases the character before the caret |
| R1 | space |
| △ | clears the field |
| Options | applies: “Search” / “Save” („Szukaj” / „Zapisz”; same rules as the on-screen key) |
| ○ | cancels (unchanged) |
| R3 | one-shot Shift: the next letter key types a capital (on the "ABC" page a small letter), then Shift turns off |
| L3 | next character page "abc" → "ABC" → "#+= ąę" (text field only; previously △) |
| □ | unchanged: “From Steam” in the launch-arguments field |

Shift also applies to Polish letters (ą→Ą …). Space does not consume Shift. The state is shown on the line above the field:
the R3 icon and "Shift" (highlighted while on); the keys then show letters in the case they will type.

Footer hints (max. 8): search — ✕ Type, L2 R2 Cursor, L1 Delete, R1 Space, △ Clear, Options Search, ○ Cancel; text
field — the same with “Save” and L3 (name of the next page); in the arguments field □ From Steam replaces ✕ Type.
Help (Options → Help) has a “Typing” („Pisanie”) row (L3 + R3).

## 3. USB keyboard

A physical keyboard connected to the PS5 types into the open on-screen keyboard:

| Key | Action |
|---|---|
| characters | inserted at the caret |
| Enter (keypad too) | applies (“Search” / “Save”) |
| Esc | cancels (like ○) |
| Backspace / Delete | erases the character before / after the caret |
| ← / → , Home / End | caret |
| Caps Lock | toggles capitals (letters only) |

**Library:** typing a character (other than space) on the library grid opens a **new** search with that character.

**Layout:** US + Polish letters of "Polish (programmers)": right Alt (or Ctrl + left Alt) + a c e l n o s x z →
ą ć ę ł ń ó ś ź ż, capitals with Shift or Caps Lock. Chords with Ctrl, left Alt or Win type nothing. The keypad always types
digits (the system's Num Lock is not read). Repeat: the last pressed key (characters, Backspace, Delete, arrows) after
450 ms every 50 ms; Enter, Esc and Caps Lock do not repeat. Caps Lock is tracked by the application (off at start),
not read from the system.

**Architecture** (`src/input_keyboard.c/.h`):

- pure part, tested on the host: `kbd_parse_state` (96-byte record), `kbd_map` (HID usage → character/key), `kbd_feed`
  (new presses, repeat, Caps Lock, rollover ignored);
- platform layer (`PS5PCGL_NATIVE_APP`): the system module `libSceKeyboard` loaded by id **0x0106**
  (`sceSysmoduleLoadModule`; loading by path is refused with 0x80020063), the module handle from
  `sceSysmoduleGetModuleHandleInternal(0x0106 | 0x80000000)`, functions via `sceKernelDlsym`: `sceKeyboardInit`,
  `sceKeyboardOpen(user, 0, 0, param[8])`, `sceKeyboardReadState(handle, state[96])`, `sceKeyboardClose`. prospero-win
  does the same (`native/pw_hid_ps5.c`, item 55a — works on the console), and Playden in its UI;
- `video_ps5.c` reads the keyboard every frame (user: the pad's, `sceUserServiceGetForegroundUser`) and passes events via
  `app_shell_keys`; `app_shell` routes them to the open field. The queue (32 events per frame) is zeroed after use (the
  text may be a secret: codes, keys).

**Plug/unplug:** when `sceKeyboardOpen` fails (no keyboard) it is retried every 2 s; a read error closes the handle and
reopens after 2 s; "connected" byte = 0 means unplugged (keys released). No module or functions → keyboard off for the
rest of the run, the application works as before.

**Game start:** while a game is being prepared and started (`UiLaunch` in PREFLIGHT, CLOUD, STARTING, WAITING) the
application closes its keyboard handle so the game (prospero-win) can open it itself (55a); it reopens after the return.

## 4. Diagnostics

Event `input.raw` (the same as the pad button map; pad codes 1–5); keyboard codes in `result`, value in `error`. **Never**
key codes, characters or text.

| result | Meaning | error |
|---|---|---|
| 20 | `sceSysmoduleLoadModule(0x0106)` | status (once) |
| 21 | functions found | bits: 1 Init, 2 Open, 4 ReadState, 8 Close (once) |
| 22 | `sceKeyboardInit` | status (once) |
| 23 | keyboard opened | handle |
| 24 | `sceKeyboardOpen` refused | status (only when it changes) |
| 25 / 26 | keyboard connected / disconnected | 0 |
| 27 | `sceKeyboardReadState` error | status |
| 28 | handle closed | 0 read error, 1 game start, 2 user change, 3 end |
| 29 | layout check: first 3 states with keys | the "key count" field |
| 30 | keyboard unavailable | 1 no imports, 2 no module handle, 3 no Open/ReadState |

## 5. Limitations

- No layouts other than US + Polish (programmers); no dead keys or input methods (IME).
- The system's Num Lock and Caps Lock are not read (the record's "locks" field is unused).
- The USB keyboard does not drive the rest of the UI (arrows outside a text field do nothing).
- The legacy controller (`renderer.c`, fallback) has only the search: USB works there, pad shortcuts do not.
- To be settled on the console: whether `sceKeyboardOpen` returns a handle without a keyboard attached (both paths are
  handled) and whether the application's handle in the background would block the keyboard for the game (closed while a
  game starts).

## 6. Host tests

- `tests.test_library_search` — caret on UTF-8 boundaries, insertion in the middle with the limit, control characters
  refused, one-shot Shift, case swap (Polish too), pages + Shift.
- `tests.test_input_keyboard` (`tests/input_keyboard_harness.c`, ASan/UBSan) — record layout, US map, Shift, Caps Lock,
  Polish letters (right Alt, Ctrl + left Alt), chords without characters, special keys, repeat, rollover, capacity, the
  platform loop over fakes (no keyboard, 2 s retry, failure logged once, plug/unplug, read error, release for a game
  start, user change); the `PS5PCGL_NATIVE_APP` variant without system functions.
- `tests.test_app_shell` (scenarios 53 and 72) — pad shortcuts in both keyboards, Options = apply, L3 pages, USB events
  (characters, Home/End, Delete, Backspace, Enter, Esc), a letter in the library opens the search.
- `tests.test_ui_screens` — goldens: "search" (caret inside, Shift on), "game-profile-text-env" (caret inside), the other
  text fields (new hints, Shift indicator), Help ("Pisanie" row).

## Fix after the PS5 trial (2026-10-30, app `05998cd14290`)

On the console the keyboard did not work: `input.raw` 20 = `0x80020063`, 30 = 2 — the system refused to load
`libSceKeyboard` because the app loaded it **after** the Lapy `/data` grant (the grant changes the title's credentials;
prospero-win measured the same, `pw_hid_ps5_preload`). Now `kbd_preload()` loads the module at the very start of
`prepare_data_root` (`main.c`), before the grant; the later open only looks up the module's handle, and code 20 reports the
early load's status. Test: `test_main_startup` (order `kbd_preload` → `lapy`).
