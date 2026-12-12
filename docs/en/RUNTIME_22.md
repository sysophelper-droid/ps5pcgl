# Runtime `0.2.0-ps5steam.22` — the touchpad as Back, Create only for the console and combinations (Xbox pad)

[Polska wersja](../RUNTIME_22.md)

State: 2026-11-16. Before: `0.2.0-ps5steam.21` ([RUNTIME_21.md](RUNTIME_21.md)). **Only the title** changes — the Wine modules,
RADV, DXVK, VKD3D-Proton and the prefix template (apart from the version in `template.json`) are byte for byte `.21`'s.

| Patch | What |
| --- | --- |
| fork **0073** | `xinput` mode (the game's Xbox pad): the touchpad's click → XInput **Back** (View), **Create is no XInput button**; nothing is Guide |

## 1. Why

Up to `.21` (as upstream prospero-win v0.2.0, `native/pw_wine_display.c` `pad_buttons`) Create was XInput Back and the touchpad's
click Guide. On the PS5 Create opens the capture menu and serves the title's combinations (Options + Create — in-game menu and
quitting, Create + △ — switching the controls); the game saw Back every time the player began a combination with Create (the title
withholds buttons only once the combination is formed — fork 0020/0056). Guide is hidden by `XInputGetState`, so the touchpad did
nothing in most games.

## 2. Mapping

| Button | Xbox pad (`xinput`, the pad part of `MIXED`) `.21` | `.22` | DualSense / PlayStation (DS4) |
| --- | --- | --- | --- |
| Create | Back | **—** (the game does not see it) | Create / Share (unchanged) |
| Touchpad click | Guide | **Back** | touchpad click (unchanged) |
| Options | Start | Start | Options |
| PS | console | console | console |

- Other buttons, sticks and triggers unchanged. Players 2–4 (`[input] players`) use the same table.
- DirectInput/winmm and Windows.Gaming.Input (fork 0050) read the same XInput state — they too see the touchpad as Back and do not
  see Create.
- `dualsense` and `playstation` modes unchanged (a PlayStation pad as on a PC). Key bindings from the profile (keyboard, `MIXED`)
  unchanged — in the keyboard presets Create is still `tab`.
- No new capability and no app change: app 1.1.8 works with `.22` as with `.21`.

## 3. Tests

- Fork: `tests/test_pw_wine_display.c` (in the patch) — the table button by button (touchpad → Back), Create alone and in
  combinations (Options + Create → Start only, Create + △ → Y only), no bit gives Guide; run in the container by the title build.
- `tests/test_runtime22.py`: the lock (version, `.21` in previous, patch 0073 with its hash, no capability), the mapping read from
  the patch before and after (Create → nothing, touchpad → Back, the rest unchanged), documentation, package.

## 4. Package

| File | SHA-256 | Notes |
| --- | --- | --- |
| `ps5steam-runtime-0.2.0-ps5steam.22.zip` | `bbde2bc5a42ab7686702c4879b3eb36401cc90b76e51e9c97ca8b0c42e36c008` | 352,567,848 B, 2413 files (`.21` + the source of patch 0073); two identical runs |
| manifest `ps5steam-runtime.json` | `358693d397e2c14d449887e23d2add623bc8e5ff8d0328f8f039a6a6d0533d1f` | 26 capabilities (as `.21`) |
| `package.json` | `f5cb757fd33b3e51cb0dd14c414845cb75c5c37471dbb00a82a06b1de4a4635c` | |
| title `eboot.bin` | `1ef231826749855823c04e62ed75f20ce0d7c37ea0977a5f62c09edfc8861839` | fork 0001–0073, build id `e6e31c38…`; two identical builds, the fork's host tests OK |
| template `ps5steam-template-0.2.0-ps5steam.22.zip` | `d55bd8f6f11be7e2acc444c4eabe210949e740a964a08ff7a6f6e4c0b4d49701` | 1932 files, as `.21` apart from the version; two identical runs |
| lock copy `UPSTREAM-0.2.0-ps5steam.22.json` | `72193f0539aa62960e60aa3c28920ff908dbf3cbacf22e21910feb85aa7d023e` | in `.toolchain/runtime/package/0.2.0-ps5steam.22/` |

`wine-ps5` with fork 0001–0073: the Wine series unchanged (229 patches, `e44cdcfb…`), every module equal to the `.21` pins.

## 5. Console trial

1. A game in Xbox pad mode (e.g. Batman: Arkham Origins, ETS2): the touchpad's click works as View/Back (map, select menu), Create
   does nothing in the game (it only opens the console's capture menu).
2. Options + Create and Create + △ work as before, the game does not react to Create when they begin.
3. A game in DualSense or PlayStation mode: Create/Share and the touchpad as before.

Rollback to `.21` through the lock:

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.21/UPSTREAM-0.2.0-ps5steam.21.json
```
