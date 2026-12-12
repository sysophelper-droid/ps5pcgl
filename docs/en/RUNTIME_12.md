# Runtime `0.2.0-ps5steam.12` — Beyond: Two Souls takes no input

[Polska wersja](../RUNTIME_12.md)

Status: 2026-11-01, **built and checked on the host, not deployed**. The console runs `0.2.0-ps5steam.11`
([RUNTIME_11.md](RUNTIME_11.md)). The app ↔ runtime contract is **unchanged**: no new capability in the manifest, the
app (`src/`) writes nothing new, and the new log lines are only additions. Rolling back to `.11`: §7.

| Fork patch | What | Module |
| --- | --- | --- |
| 0036 = Wine patch **0997** | a keyboard and a mouse in the Raw Input device list (**keyboard fix, on by default**) | `win32u.prx` |
| 0037 = Wine patch **0998** | counts of the game's input API calls and the foreground state in the session log | `win32u.prx`, `ntdll.prx`, `eboot.bin` |
| 0038 | `runtime.ini` with `EnableSteam=0` beside Beyond (**pad fix, on by default**) | `eboot.bin` |

All patches by sysophelper. The Wine series now has **108** patches (`.11`'s 106 + 0997 + 0998).

## 1. Symptom

Runtime `.11`, logs `logs/beyond11/session-7.log` (DualSense mode) and `session-0.log` (Xbox mode, Create + △
switching, USB keyboard and mouse):
- `vk presenting=1` from 4.3 s, `loading done by=vulkan`, neither the overlay nor the thread dump started — the game
  presents frames and plays sound;
- input reaches the title (`inputs=103` / `inputs=161` in the `alive` line, `hid keyboard state`, `hid mouse record`
  lines), but the game reacts to nothing;
- `dualsense summary reads=0` — the game **never read a single** DualSense report (God of War's count grows);
- `close requested by=combo` → `close timeout` — Alt+F4 did nothing either;
- `.11` has no `occlusion queries watched` line: the game never reached a scene with occlusion queries (the `.10`
  "hang" was the same state — frames kept coming, but `vk_shown` counts only the title's frames).

## 2. Static analysis (`BeyondTwoSouls_Steam.exe`, base `0x140000000`)

The file was unwrapped from SteamStub 3.1 with the `src/steamstub.c` harness and disassembled with `llvm-objdump`.
Classes identified by RTTI (`.?AV…@KINPUT@QDT@@`).

**Main loop and window.** `0x1407ac320` (WinMain): `RegisterClassExA` with window procedure `0x1407acb30`,
`CreateWindowExA(0x90CB0000)` (visible `WS_POPUP|WS_CAPTION`), `SetWindowsHookExA(WH_KEYBOARD_LL, 0x1407ac730)`,
`WTSRegisterSessionNotification`, `RegisterDeviceNotificationA`, then `PeekMessageA`/`TranslateMessage`/
`DispatchMessageA` and the game frame on the same thread. The window procedure (jump table `0x1407acb84`):
- `WM_SETFOCUS` → `0x1407aa800`: `vtbl+0x18` of every input device (WinAPI keyboard: flag `+0x218` = 1 and
  `SetFocus(GetActiveWindow())`; PS4 pad: `+0x118` = 1; DirectInput: `Acquire`);
- `WM_KILLFOCUS` → `0x1407aa870`: `vtbl+0x20` (flags = 0, `Unacquire`);
- `WM_ACTIVATEAPP` → byte `0x141c78537` (used only by the `WH_KEYBOARD_LL` hook, which eats Shift after Tab — not a
  gate);
- `WM_SYSKEYDOWN` Alt+Enter = full screen, Alt alone = 0, the rest to `DefWindowProcA`; `WM_CLOSE` → `0x1407acf30`;
- `WM_DEVICECHANGE` → pads enumerated again; `WM_WTSSESSION_CHANGE` 7/8 → pause/resume.

The device constructors set the focus flags to 1 (`0x140bff234`, `0x140c067a3`, `0x140c07eff`), so focus takes input
away only after a `WM_KILLFOCUS` with no `WM_SETFOCUS` after it. The game compares `GetForegroundWindow` only for the
cursor (`0x1407ad358`, `0x140d37a80`: mouse outside the window = -100) and full screen (`0x140828cae`, `0x1408291ee`).

**Input sources** (`INPUT_SINGLETON`, APIs created at `0x140bf7df0`):

| API (RTTI) | Devices | Library |
| --- | --- | --- |
| `INPUT_API_WINAPI` | `INPUT_DEVICE_WIN_KEYBOARD` (`GetKeyboardState`, `0x140c026cd`) | user32 |
| `INPUT_API_DX` | `INPUT_DEVICE_DX_KEYBOARD`, `INPUT_DEVICE_DX_MOUSE` | `DirectInput8Create` (`0x140bfeee8`) |
| `INPUT_API_SIMULATE` | — | — |
| `INPUT_API_CELL` | `INPUT_DEVICE_CELL_PAD_PS3` (XInput) | `libpad.dll` (imports by ordinal) |
| `INPUT_API_ORBIS_FOR_WIN` | `INPUT_DEVICE_ORBIS_PAD_PS4` | `libScePad.dll` (`scePadOpen`/`scePadReadState`) |
| `INPUT_API_STEAM` | `INPUT_DEVICE_STEAM_PAD` | `steam_api64` (`SteamController007`) |

The game does not call `XInputGetState` itself (XInput only through `libpad.dll`), does not register Raw Input
(`RegisterRawInputDevices` is not imported), and uses `GetRawInputDeviceList` only to check which devices exist.

**Cause 1 — pads (certain).** At `0x140bf7f7e`:
```
cmpb $0x0, 0x141c8b17f      ; EnableSteam
je   → INPUT_API_CELL (libpad) + INPUT_API_ORBIS_FOR_WIN (libScePad)
     → otherwise only INPUT_API_STEAM
```
`0x141c8b17f` is the INI variable `[INI] EnableSteam` (`0x1407aebcf` ← `0x1407b6890`), registered with the default
**true** at `0x1407ba05c` (`movb $0x1, %r9b`). With Steam on, the game takes pads **only** from `ISteamController`
(`SteamController007`, context `0x141b9caa0`: `Init`, `GetConnectedControllers` at `0x140bfe893`). gbe_fork has no
controller without an action-set mapping (`steam_settings/controller`), so the game sees no pad at all: neither XInput
(Xbox mode) nor the DualSense (`dualsense summary reads=0`, `libScePad` never reads). The game looks for its INI as
`<exe dir>/runtime.ini`, then `runtime.ini`, `runtimeO.ini` in the working directory (`0x1407ad5d6…0x1407ad8fa`), else
`runtime.sdat`; the parser (`INI_FILE`, `0x140bec230`) has `[…]` sections and `;` comments, and a bool value is `atoi`
(`0x140bed028`). The Steam build ships none of these files (checked on the console, read-only over HTTP 8888: `file not
found`).

**Cause 2 — keyboard (certain).** The `INPUT_API_WINAPI` update (`0x140bff3b0`) calls `GetRawInputDeviceList`
(`0x140bff3de`) on every call and looks for `dwType == RIM_TYPEKEYBOARD` (`0x140bff435`). With no keyboard listed and
a device present it calls `vtbl+0x10` = `0x140bff2d0`, which **destroys** the keyboard. In Wine on the PS5 the list is
empty: no device manager runs (`winedevice`, `winebus`, `hidclass`; log: `device_notify_proc failed to open RPC
handle`), so nothing registers keyboard and mouse interfaces. Windows always lists a keyboard. `INPUT_API_STEAM`
(`0x140bfeaf0`) checks for a mouse (`RIM_TYPEMOUSE`) the same way.

**Focus and foreground (checked, not the cause, but now measured).** The game's window is created visible, so Wine
activates it (`set_foreground_window` in `set_window_pos`); `ps5_ProcessEvents` (patch 0400) gives the foreground to
the newest shown window when there is none. The log has `SPI_SETSTICKYKEYS`/`SPI_SETFILTERKEYS` right after the window
is created — the game finished its window setup. I found no second window that could take the focus. Patch 0998
measures it.

**Other conditions, checked:** no loop waiting for `ISteamUser::BLoggedOn`/`GetSteamID`, `sceUserService` or a cloud
sync before input; `libScePad`: `scePadInit` ignored, `scePadOpen(1..4)` without retries (RUNTIME_11 §3); `IsIconic`,
`GetFocus` are not imported.

**Others.** Upstream prospero-win, Playden (leolobato/playden-ps5, compatibility list in `COMPATIBILITY.md`, commit
`41a52fca`) and PC5: no Beyond, no entry about a game "taking no input" or about `GetRawInputDeviceList`; upstream has
no patch for the Raw Input device list. Proton works because it has a keyboard/mouse from `winebus` and real Steam
Input. On Steam Deck/PC pads work through the Steam client (Steam Input); in a Steam thread about a pad that worked
only in menus, configuring it in Big Picture helped — again the Steam Input path.

## 3. The fix (on by default)

1. **Wine 0997** (`dlls/win32u/rawinput.c`, `WINE_PS5_USER_DRIVER` only): when the device interfaces gave no mouse or
   no keyboard, the list gets the server's devices with handles `WINE_MOUSE_HANDLE` (1) and `WINE_KEYBOARD_HANDLE`
   (2) — the same ones `WM_INPUT` carries in `hDevice` for the title's input and `hidclass` gives real devices — with
   `hidclass`'s info (`RID_DEVICE_INFO_KEYBOARD {0,0,1,12,3,101}`, `RID_DEVICE_INFO_MOUSE {1,5,0,FALSE}`), paths
   `\\?\ROOT#PS5_KEYBOARD#0000#{884b96c3-…}` / `\\?\ROOT#PS5_MOUSE#0000#{378de44c-…}`. `GetRawInputDeviceInfo` now also
   answers for the `hDevice` of `WM_INPUT` (before: `ERROR_INVALID_HANDLE`). Logged once:
   `WINESERVER wine-ps5: raw input keyboard and mouse: listed|off`.
2. **Title, patch 0038** (`native/pw_game_ini.c`): for the profile `steam-960990`, before the game starts, the title
   writes `runtime.ini` into its working directory:
   ```
   [INI]
   EnableSteam=0
   ```
   only when no `runtime.ini` exists (through a temporary file and `rename`). A file that is not exactly this text is
   never touched. The game then makes `libpad` (XInput — Xbox mode) and `libScePad` (DualSense — DualSense mode), as
   its non-Steam build does. Log: `PW_WINE64 game ini file=runtime.ini status=written|ours|present|removed|off|failed
   errno=… steam_input=0|1`.

**Side effect of `EnableSteam=0`:** the game calls neither `SteamAPI_Init` (`0x1407b1a60` → `0x1407ac8e0`) nor
`SteamAPI_RunCallbacks` (`0x1407ae8b2`), so gbe_fork achievements will not be recorded. Saves: if the game kept them
under a Steam-dependent path, they may appear in another folder (trial B4). The app's Steam Cloud sync works on files,
independent of the game's API calls.

**Why this is safe for other games:** 0997 acts only when the list has no keyboard/mouse (always on the console) and
gives what every Windows has; Wine's DirectInput enumerates its own keyboard/mouse anyway. 0038 acts only for
`steam-960990`.

## 4. Diagnostics (patch 0037 = Wine 0998)

```
PW_WINE64 input watch stats=0|1
PW_WINE64 focus fg=… newest=… active=… focus=… inside=… iconic=… windows=… changes=… at_ms=…   (first 40 changes)
PW_WINE64 input api raw_list=… raw_data=… raw_buffer=… raw_register=… key_state=… key_state_none=… async_key=… key=… xinput=… ds_reads=… focus=0x… focus_changes=…   (every 5 s)
PW_WINE64 input summary …   (at the session's end, same fields)
```
- `raw_list` — `GetRawInputDeviceList`; `raw_data`/`raw_buffer`/`raw_register` — Raw Input; `key_state` —
  `GetKeyboardState` (`key_state_none`: answers of all zeros, from a thread with no input state); `async_key`, `key` —
  `GetAsyncKeyState`, `GetKeyState`;
- `xinput` — XInput pad reads (`pw_wine_pad` calls, i.e. `XInputGetState` etc. through `libpad`); `ds_reads` —
  DualSense reports the game took (`libScePad`, patch 0920);
- `focus` — `fg` there is a foreground window, `newest` it is the newest shown window, `active` its thread's active
  window, `focus`/`inside` the thread has a focus window and it lies inside the foreground window, `iconic`
  minimized, `windows` the number of shown windows. The driver looks at most every 250 ms and reports changes only.
- `ISteamInput`/`ISteamController` are not counted (gbe_fork is PE and has no counter); with `EnableSteam=0` the game
  does not use them.

Numbers and flags only — no names, text or keys.

## 5. Candidates — trial steps (in this order)

Switches in the game's profile `steam-960990` (`[debug] env = …`, no rebuild):

| # | Setting | Checks | Expected in the log |
| --- | --- | --- | --- |
| K1 | *(nothing — default)* | both fixes | `game ini … status=written` (then `ours`), `raw input keyboard and mouse: listed`; in `input api`: `raw_list` grows, `key_state` grows with the keyboard; DualSense mode `ds_reads` > 0, Xbox mode `xinput` > 0. The game reacts to pad, keyboard and mouse. |
| K2 | `env = PW_BEYOND_STEAM_INPUT=1` | keyboard only (pads as in `.11`) | `game ini … status=removed` (then `off`); pad dead, keyboard works → confirms cause 1. |
| K3 | `env = PW_RAWINPUT_DEVICES=0` | pads only (keyboard as in `.11`) | `raw input keyboard and mouse: off`; pad works, keyboard does not → confirms cause 2. |
| K4 | `[input] mode = xinput` / `dualsense` | both pad paths | Xbox: `xinput` grows; DualSense: `ds_reads` grows, rumble/light bar through `libScePad`. |

If the game still does not react with K1: copy the `focus …` lines (especially `focus=0` or `inside=0` after the
start) and `input api …` — `key_state` = 0 means the game does not read the keyboard (another game state),
`key_state_none` > 0 that it reads it from a thread with no input state.

## 6. Artifacts and checksums (2026-11-01)

| Fork patch | SHA-256 |
| --- | --- |
| `0036-ps5steam-a-keyboard-and-a-mouse-in-the-raw-input-dev.patch` | `f26425e4881ce5c613aab8865ae6436181701cfdf042875cda53ea9daa33ac0b` |
| `0037-ps5steam-a-game-s-input-calls-and-the-foreground-in-.patch` | `6c1998adfb421efeae1a7cef6aaf67e54d18981177f4bac67ad8b96658273420` |
| `0038-ps5steam-Beyond-Two-Souls-takes-its-pads-without-Ste.patch` | `d3e8326e9b30588af599bc4560f05a036f1760780dba587f7dcd1e52fb212d9b` |

| Artifact | SHA-256 | Notes |
| --- | --- | --- |
| `eboot.bin` | `e479c96a72e2254f0c7f4938449ed005dd6d8d712702fb385f301d45d59c0826` | 186,985 B, build id `e8d63c688008ba2420cd7da897df8e9b2af3069e` (`.11`: `37053eb8…b6af`); dynamic imports as in `.11` |
| `x86_64-unix/ntdll.prx` | `fa766b3a2aa7fba0a6c21110a05f5aaaeb5a4d7c2d35c5bb2475e7a20ee1ab71` | 730,370 B; sink: `pw_wine_input_api/_focus/_stats` |
| `x86_64-unix/win32u.prx` | `902bb3a260d46520a41e43f9a440b76e14ecd3f1908fee8e7db9ccc0afa01b7e` | 2,452,658 B; 0997, 0998 |
| other Wine modules | as in `.11` | byte for byte |
| package `ps5steam-runtime-0.2.0-ps5steam.12.zip` | `4bd690564de43c1006d5d1a31cd52a4b77d671f503c4f9e023adfa436a43e52a` | 243,388,452 B, 2,360 files; manifest `fe90ea5f467580cc94c089ae0bdb470ab1c6f82ae5f81574361809f57daf4819` |
| template `ps5steam-template-0.2.0-ps5steam.12.zip` | `516b6157b11c07ab0bdb27253aff57d49f520e16e4a9d510a68d1068b2e193d9` | 1,918 files (content as in `.11`) |
| lock `UPSTREAM-0.2.0-ps5steam.12.json` (in the package folder) | `2a99c7f4bdcd5796a50707d7ae02f7cc8a3e794d55a2de519953f441ecda80dc` | |

Wine series: 108 patches, SHA-256 `1d3e3495bd8128226f7c442603813b8627f4945beb6aaacb24273b37797b1e81`.

**Reproducibility:** two builds each of the title, `wine-ps5`, `template-overlay` and `package` — identical checksums
(the title and every `prx/` and `pe/` module byte for byte, the same template and package zips).

## 7. Deployment and rollback

1. With the user's consent, the app closed, through `/usr/bin/python3`:
   - first `make deploy-runtime DEPLOY_ARGS=--dry-run`;
   - then `PS5_HOST=$PS5_HOST make deploy-runtime` (from the main tree).

   Sent: `eboot.bin`, `ntdll.prx`, `win32u.prx`, the manifest and the patch sources; the `.12` template is a new folder
   (same content as `.11`).
2. **Rollback to `.11`:**
   ```
   /usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.11/UPSTREAM-0.2.0-ps5steam.11.json
   ```
   First with `--dry-run`. Record the rollback in `PROGRESS.md`. The `runtime.ini` written by `.12` stays in the game
   folder and works on `.11` too (pads); to remove it: one start on `.12` with `PW_BEYOND_STEAM_INPUT=1`, or by hand
   through the file manager (`/data/ps5pcgamelauncher/games/steam-960990/runtime.ini`). `PW_*` lines in the profile
   are harmless for `.11`.
3. `.11`'s build inputs are in `.toolchain/runtime/archive/0.2.0-ps5steam.11-build/` (`title`, `wine-ps5-patched`),
   the `.11` package in `.toolchain/runtime/package/0.2.0-ps5steam.11/` — untouched.

## 8. Host checks

- Fork (Mac, clang): `test_pw_game_ini` (write, "ours", `PW_BEYOND_STEAM_INPUT=1` removes only the title's own file,
  a foreign `runtime.ini` untouched, no temporary file left, `ENOENT`/`ENAMETOOLONG` errors; also with ASan/UBSan),
  `test_pw_wine_sink` (API counters, foreground state, pad reads), `test_pw_stall`.
- Title build in Docker: the fork's host tests (+ `test_pw_game_ini`, `test_pw_wine_sink`, added to
  `docker/runtime/build-title.sh`), `native contract`, `title identity` — OK; dynamic imports unchanged.
- PS5 Wine build: the 108-patch series applies and compiles; only `ntdll.prx` and `win32u.prx` change against `.11`;
  linker warnings as in `.11`; `win32u.prx` holds `PW_RAWINPUT_DEVICES`, `pw_wine_input_api`, the device paths (UTF-16).
- Project tests: `tests.test_runtime12` (lock, authors, 0997/0998, win32u counter indices ↔ sink, the `pw_game_ini`
  host test from the patch, docs, package artifacts), `test_runtime11`, `test_runtime10` (rollback pins),
  `test_runtime_build` (`.12` pins, 108 patches, series 0001–0038), `test_runtime_deploy`, `test_runtime_prospero` —
  **OK** (161 tests, 0 failures).
- `runtime_deploy.py --dry-run` (no console) for `.12` and with the `.11` lock — sources checked.
- Not checkable on the host: the game's behaviour with `EnableSteam=0` and with the Raw Input list (trials B1–B6).

## 9. PS5 trials (one question = one check)

- B1. (K1, DualSense mode) Does the game react to the pad (menu, selection)? Does the log have `game ini …
  status=written` and `ds_reads` > 0?
- B2. (K1, Xbox mode) Does the game react to the pad? `xinput` > 0?
- B3. (K1) Do the USB keyboard and mouse work? `raw input keyboard and mouse: listed`, `key_state` > 0?
- B4. After saving and restarting: is the save there? (side effect of `EnableSteam=0`)
- B5. If B1–B3 fail: K2 and K3 separately, plus the `focus …` and `input api …` lines.
- B6. Regression: GRIP, Arkham Origins, God of War (DualSense), art of rally — input as on `.11`; the log has `raw
  input keyboard and mouse: listed` and nothing else changes.

## 10. Confidence and risks

- **Pads: high.** The branch at `0x140bf7f7e` and the default `EnableSteam=true` are certain from the code; `reads=0`
  in the log agrees. Risk: INI syntax — the `[INI]` section and `atoi` follow from the parser's code and the variable's
  registration, but were not tried on the game; with wrong syntax the game behaves as on `.11` (log: `status=written`,
  `ds_reads=0`).
- **Keyboard: high** that the game destroys its device; medium that it is the only obstacle (e.g. focus) — the
  `focus` lines will show it.
- **Mouse:** through DirectInput (`INPUT_DEVICE_DX_MOUSE`); the game uses the cursor only while it has the foreground
  and the cursor is in its window (`0x140d37a80`).
- **Other games (0997):** a game that behaves differently when a Raw Input keyboard exists (e.g. shows keyboard
  prompts instead of pad ones) — turn it off with `PW_RAWINPUT_DEVICES=0`.
- **Achievements** in Beyond will not work with `EnableSteam=0`.
