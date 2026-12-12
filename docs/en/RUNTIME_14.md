# Runtime `0.2.0-ps5steam.14` — a window without the foreground (Horizon Zero Dawn)

[Polska wersja](../RUNTIME_14.md)

Status: 2026-11-03, **deployed to the console** (HTTP: 1921 files sent, 2371 unchanged), waiting for trials F1–F3. Before: `0.2.0-ps5steam.13` ([RUNTIME_13.md](RUNTIME_13.md)).
App ↔ runtime contract **unchanged** (no new capability in the manifest). Rollback to `.13`: §5.

| Patch | What | Module |
| --- | --- | --- |
| fork 0041 = Wine **1000** | a window shown while none has the foreground takes it (`take_foreground`); the `focus` line from there too | `x86_64-unix/win32u.prx` |
| fork 0041 | `tools/build_wine_ps5.sh` accepts Wine patch numbers up to 9999 (0999 was the last free one) | build tool |

## 1. Symptom (app 1.0.11, runtime `.13`)

Horizon Zero Dawn (Steam 1151640): after the `mfc140.dll` fix ([VC_REDIST.md](VC_REDIST.md)) the game starts, VKD3D-Proton
creates a 1920×1080 swapchain, the game shows ~10 frames and then a **black screen**. The game loop is alive: `input api … key=`
grows (~170 `GetKeyState`/s), CPU ~24%, no `stall start`. Every line says `input api … focus=0 focus_changes=0`, and the whole
log has **no** `focus fg=…` line — the game's window never had the foreground.

## 2. Cause

The console has no window manager. The PS5 driver (`dlls/win32u/ps5drv.c`) gives the newest shown window the foreground only
in `ps5_ProcessEvents`, which runs only when the title writes a keyboard or mouse event into the input pipe (`QS_DRIVER`). A
game shown without activation (`SWP_NOACTIVATE`/`SW_SHOWNA` — as HZD does), played with a pad (the DualSense goes through
`libScePad`, not through the pipe), never gets the foreground. A game that waits to be the active application stops drawing
after its first frames. The same gap explains why `report_focus` (the `focus` line) never ran.

## 3. Fix — Wine 1000 (`take_foreground`)

In `ps5_WindowPosChanged`, when a top-level window has just been shown (`repaint`), after the lock is released:
- if **no** window has the foreground — `NtUserSetForegroundWindow( hwnd )`, as a desktop would do;
- `report_focus` (the `PW_WINE64 focus fg=…` line) from there too, so the state shows without keyboard input;
- the first 8 shown windows in the log (counts and flags, no names):
  `err:ps5drv:take_foreground wine-ps5: window shown: foreground none|this window|another window, flags 0x…, taken|kept|left (PW_FOREGROUND_ON_SHOW=0)`.

A window that already has the foreground (or when another window has it) is left as it is — the same thing `ps5_ProcessEvents`
does at the first key press, only earlier. **Off switch:** the game profile's `[debug] env = PW_FOREGROUND_ON_SHOW=0`.

## 4. PS5 trials (one question = one check)

- F1. Horizon Zero Dawn: after the start, is the menu/intro visible instead of a black screen?
- F2. Does the log have `window shown: foreground none, flags …, taken` and then `PW_WINE64 focus fg=1 …`, and `focus=0x1…` in `input api`?
- F3. If still black: copy the `window shown …`, `focus fg=…` lines and the last `alive tick` (does `vk_shown` grow).
- R1. Regression: a game played with keyboard/mouse (e.g. Fahrenheit) and a game in Xbox mode (e.g. Trine 2) work as on `.13`.
- R2. A game with a dialog/start window (e.g. a Qt launcher) — does the game's window get the keyboard after it.

## 5. Artifacts, deployment, rollback

Sums: §6 (filled in after the package build). Wine series: **110** patches. Modules that differ from `.13`: only
`x86_64-unix/win32u.prx` (the build warning “the new Wine patches change a host build” is about `ps5drv.c`, which the host Wine
does not build into the template — the prefix is unchanged, D13).

Deployment (with the user's consent, `/usr/bin/python3`, app closed): `make deploy-runtime DEPLOY_ARGS=--dry-run`,
then `PS5_HOST=$PS5_HOST make deploy-runtime`. The app is unchanged.

**Rollback to `.13`:**
```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.13/UPSTREAM-0.2.0-ps5steam.13.json
```
with `--dry-run` first.

## 6. Sums

| File | SHA-256 | Notes |
| --- | --- | --- |
| patch `0041-ps5steam-a-window-shown-while-none-has-the-foregroun.patch` | `602ee51f8943c8f1b166ce31e7f1d348daf3afc1182d88327af80459c369095a` | Wine 1000 + patch numbers up to 9999 |
| `eboot.bin` | `b14c212ce293db3cef8446662210b15ea74c1e85a5701a1d50cd6ced473eba15` | build id `6dbf4cacd42667504402e7e608f4650a4c9fe10f` (only the fork commit changes) |
| `x86_64-unix/win32u.prx` | `3edf229ee74b76126d1078501d1279ad8fac5fcc2b744371080ea710d999d175` | 2,453,138 B; Wine 1000 |
| other Wine modules | as in `.13` | byte for byte |
| package `ps5steam-runtime-0.2.0-ps5steam.14.zip` | `89bd25904c47a6ad7e9193eb5f779bb814827ca0f2718bca96cda3b13965727b` | 243,405,193 B, 2,363 files; manifest `03f108975a8cc0bd35d8b538690d7148c913491ef0afd6df9cb1caae48b57f0f` |
| template `ps5steam-template-0.2.0-ps5steam.14.zip` | `9f026345dcf65a30fb2198ec7df759d833b2cfbf095f5a1963ee3384007f1bb7` | same content as `.13` (1918 files) |

Wine series: 110 patches, `e384213a30b60b594d21f57dc165454594f3c1241949b921599b9ef0b295650c`. The title and `wine-ps5` built
twice — identical sums. Host tests: `test_runtime14`, `test_runtime13/12/11/10`, `test_runtime_build` (`.14` pins, 110 patches,
series 0001–0041), `test_runtime_deploy`, `test_runtime_prospero` — **171/171 OK** (1 skipped); the fork's test
`tests/test_build_wine_ps5.py` (range 0100–9999) OK. The game window's behaviour cannot be checked on the host (trials F1–F3).
