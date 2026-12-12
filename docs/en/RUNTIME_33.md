# Runtime `0.2.0-ps5steam.33` — the view follows the Vulkan window (Call of Juarez's mouse)

[Polska wersja](../RUNTIME_33.md)

Date: 2026-11-18. Previous release: [RUNTIME_32.md](RUNTIME_32.md). `win32u.prx` and the title change; `pw_child.elf`, RADV,
DXVK, VKD3D-Proton and the prefix content are unchanged. No new capability (the app is unchanged; 1.2.10 works with `.32` and `.33`).

| Patch | What |
| --- | --- |
| fork **0103** | adds Wine patch 1234 to the series |
| Wine **1234** (in fork 0103) | win32u (`ps5drv.c`): the top-level window a Vulkan surface was made for is remembered; `view_rect` gives its visible rectangle while it is shown, and `move_cursor` takes the view from `view_rect` instead of the last GDI frame |
| fork **0084** (changed) | host test vectors only (`tests/test_pw_netctl*.c`): documentation addresses `192.0.2.x` and MAC `02:00:00:a1:b2:c3` instead of private ones; the title's code is the same, the series' commit ids and the title's build id change |

## 1. Why

Console trial (app 1.2.9, runtime `.32`): in Call of Juarez (GOG, DXVK, 1920×1080) the cursor did not leave the top-left
corner, and mouse look stopped turning at that box's edge. Before the engine starts the game shows a small Java window; that
was the last GDI frame before DXVK took the screen. The PS5 driver recomputes the view (the area it keeps the pointer in — Wine
0670) only in `present_screen`, that is for GDI frames, so under Vulkan the Java window's small rectangle stayed. “View: whole
Wine desktop” fixed it on the console; app 1.2.10 sets it for `CoJ.exe` through a recipe. `.33` fixes the cause for every game
on Vulkan (DXVK, VKD3D-Proton).

## 2. Behaviour

- Creating a Vulkan surface (`ps5_vulkan_surface_create`, a display plane surface) remembers that surface's top-level window
  (`NtUserGetAncestor(…, GA_ROOT)`).
- From then on `view_rect` returns that window's visible rectangle (clipped to the screen) while the window is shown; otherwise
  as before (the display mode's window, the windows' bounding box or the whole desktop).
- Under Vulkan `move_cursor` takes the view from `view_rect` (GDI frames do not update it).
- GDI games, display modes and games without a shown Vulkan window — unchanged. Nothing changes off the console.

| Log line | Meaning |
| --- | --- |
| `wine-ps5: the shown view follows the Vulkan window` | once per session: the first Vulkan surface; from then on the view and the pointer follow its window |

## 3. Tests

- `tests/test_runtime33.py`: the lock (version, `.32` pins for the way back, a patch without a capability, series order, a Wine
  series of 277 patches, only `win32u.prx`), the content of patch 1234 (files, code, the only removed line `shown = view;`),
  the docs, the package.
- `python3 scripts/fork.py check --wine`: 102 fork patches, each applies (also after `upstream-patches/`).
- `tests.test_fork_tool`, `tests.test_runtime_build`: the series tip = `eboot_build_id` (after re-pinning patch 0084).
- The object `dlls/win32u/ps5drv.o` compiled in a copy of the build tree without warnings; a full `wine-ps5` build.

## 4. Package

A single run (no reproducibility comparison) of each step: `wine-ps5`, `title`, `template-overlay`, `package`.

| File | SHA-256 | Notes |
| --- | --- | --- |
| `ps5steam-runtime-0.2.0-ps5steam.33.zip` | `490e49f85c09d87cf61622fa37529f7539ac34a6f467b936da0abd0d01780a66` | 374 266 635 B, 2489 files, 29 capabilities as `.32` |
| manifest `ps5steam-runtime.json` | `d180f114c311dc70f5e99f6ada6fb9eb3ffcbf35c6de899b43262de4f2a1af55` | 494 362 B |
| `package.json` | `88ec879d4c1333bfbbfebc2c0d847ab66544e34e7074b874316f7b242b29f926` | 21 123 B |
| title `eboot.bin` | `6ab4703105cd49717fa4001e2dbd122415b5a44835b9cab63596a17ef3ad092e` | 327 119 B, fork 0001–0103, build id `fe369c6cc385972d8c844a0ef11fedcc369ba1af` |
| `pw_child.elf` | `d9f18517206b0f2f171b02e47f34304c7dd79cd102379346d26476b08b7648a5` | unchanged since `.32` |
| `win32u.prx` | `54706779602c8bb6007c31cbf2ab26cd333c5c80c7f74c6d2f656cc9031e8099` | 2 459 810 B (`.32`: `a0fc21d1…`); Wine 277 patches, series `fac272379087e2aa483e7ef12be7e57aeb04d8c75854365bfc5a23caf63eedae`; the other modules as `.32` |
| template `ps5steam-template-0.2.0-ps5steam.33.zip` | `289e8120ed9a42f9e4f724f458334b5d95897f446368f92ee1950dcb16247a9d` | 136 971 102 B, 1932 files, content as `.32` apart from the version |
| `template.json` | `faeb24f0d12b4e5dd306e1a745dbce1bbcaef625cbedbb3545d05472917e87ae` | 317 854 B |
| lock copy `UPSTREAM-0.2.0-ps5steam.33.json` | `4d29e37711ea2c0e42d536387974e8c2c35648f2284fec516e1ca305168b3959` | 288 751 B, in `.toolchain/runtime/package/0.2.0-ps5steam.33/` |

## 5. Console trial and rollback

1. Any DXVK or VKD3D-Proton game: the line `wine-ps5: the shown view follows the Vulkan window` once in `session-N.log`, the
   cursor over the whole game screen. Best a game that shows a small window (a launcher) before its picture, with “View: game
   window”. Call of Juarez does not test the driver, since the 1.2.10 recipe gives it the whole desktop anyway.
2. A GDI game (e.g. a DirectDraw classic): the cursor and the picture as in `.32`, without that line.

Rollback to `.32` through the lock (app 1.2.10 works with `.32` — the same capability bits):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5steam.32/UPSTREAM-0.2.0-ps5steam.32.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.32/UPSTREAM-0.2.0-ps5steam.32.json
```
