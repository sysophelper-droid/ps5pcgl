# Runtime `0.2.0-ps5steam.23` — peer projects, sections B and C (PEERS 2026-11-16, items 25–40)

[Polska wersja](../RUNTIME_23.md)

State: 2026-11-17 (**host only**, console off; app 1.2.0). Before: `0.2.0-ps5steam.22`
([RUNTIME_22.md](RUNTIME_22.md)); console trials: RUNTIME_23_VERIFICATION.md. Source of the items:
research/PEERS_2026-11-16.md (B items 25–35, C items 36–40); the night:
NIGHT_PLAN_2026-11-16_BC.md; morning doc: MORNING_2026-11-17_PEERS_BC.md.

Rules of the night (user decision): changes that are risky for every game are **behind a switch, off by default** (turned on from
the game's profile through `[debug] env`), bug fixes are **on by default** with a way back. Every ported patch keeps the source's
author and a "Ported … from …" line (LGPL-2.1+ for Wine/the title, MIT for Mesa, Zlib for DXVK). Playden's app code (GPL-3.0-only)
was an idea only — the app rules were written anew. None of this has run on a PS5 yet.

## Summary

| Patch | Item | Source | What |
| --- | --- | --- | --- |
| fork **0074** — Wine **1122–1123** | 27 | PC5 Wine 0904, 1003 (bornaradusin) + ours | wined3d's Vulkan renderer: 16-bit back buffer through a B8G8R8A8 swapchain, drawing to the front buffer is presented; the title takes `[debug] env WINE_D3D_CONFIG` (capability `wine_d3d_config`, bit 30) |
| fork **0075–0077** | 29 | leolobato/prospero-win `ab6fc6e`, `74fa4b0`, `993297a` (Leonardo Lobato) | x86 translator (32-bit): AAM/AAD/AAA/AAS/DAA/DAS, the block cache starts over at 16 retired blocks of one address (self-modifying code — Fallout's movies), `PUSH/POP m16` (Need for Speed III) |
| fork **0078–0079** | 29 | ours | tests (SDM pseudocode, i386 differential), `PW_WOW_RETIRED_FLUSH` in `wowprospero.prx` (way back) |
| fork **0080** — Wine **1126–1128** | 30 | Playden Wine 1021 (`1922abe`, `bd2da43`), 1019 (`17ab677`); MihawkOS 2091 | **descriptor loans** until close and parking of locked files (fixes the data loss of our 0993/0994 — §1); many watched directories and kqueue behind `PW_DIR_WATCH=1` |
| fork **0081** — Wine **1132–1134** | 31 | MihawkOS 2454, 1172, 2405 + 2432 | a suspended thread never stops inside Wine's locks (`PW_SAFE_SUSPEND=1`), the context of a thread suspended in a syscall return (default), a ceiling for Windows priorities below the title (`PW_THREAD_PRIORITY_CEILING`) |
| fork **0082** | 32 | PC5 0124, 0125 (bornaradusin) | title: USB keyboards 0–3, press and release order within one batch |
| fork **0083** — Wine **1137–1140** | 32 | upstream PR #746, PC5 Wine 1014, after MihawkOS 2480 | `MapVirtualKeyEx` for codes > 0xff; WGI `ArcadeStick`/`FlightStick` (+ `prefix-wgi.reg`); the Xbox pad also as a Windows HID gamepad behind `PW_XINPUT_HID=1` |
| fork **0084** — Wine **1142–1144** | 34 (partial) | ours (idea: Playden Wine 1003/1008, 7tg/sahin 0480) | network tables from `sceNetCtlGetInfo` (adapter, address, routes, DNS) behind `PW_REAL_NETTABLES=1`; change notifications (1143) by default; title: `native/pw_netctl_ps5.c` |
| fork **0085** — Wine **1147–1148** | 35 | Playden 0995 | the pointer at a frame's edge; windows in Z order, uncovered ones repainted (`PW_WINDOW_ORDER=0` goes back) |
| fork **0086** — Wine **1150** | C36 | Playden Wine 0976 (lpw `5234b4b`) | small anonymous sections in direct memory instead of shm objects (`PW_SMALL_SECTIONS=1`) |
| fork **0087** — Wine **1175–1186** | C40 (videos, partial) | MihawkOS/GE 2011, 2024, 2025, 2029, 2035, 2039, 2043, 2044, 2054, 2058, 2059, 2064 | amstream + decoder flush (Trails in the Sky), quartz Colour filter (+4 sections of `prefix-media.reg`), compressed ASF streams in qasf, flipped rows (Ys: Memories of Celceta), rtworkq leak and `MFShutdown` deadlock, mfmediaengine (AVPro), MP4 packets marked for discard (Grandia HD) |
| fork **0088** — Wine **1155–1159** | C39 P1 | Playden Wine 1011–1015 (leolobato/prospero-win `3c436a8`), MihawkOS 2300 | helper processes on the title's server — only with `PW_CHILDREN=1` |
| fork **0089** — Wine **1160–1162** + `native/child/pw_child.c` | C39 P2/P3 | PC5 Wine 1000 (bornaradusin), MihawkOS 0929's idea | programs a game starts run as processes of their own through **elfldr** and `pw_child.elf` (allow-list), remote kill, fd/section/memory accounting across processes, limit 4 (1–6); capability `child_processes` (bit 29) |
| fork **0090** | 30 (rest) | Playden `tests/wine_written_files.c` (`1922abe`), `tests/wine_directory_watch.c` (`17ab677`) (Leonardo Lobato) | host Wine conformance tests (a host Wine with this series' server and ntdll); `tools/build_host_wine.sh` stages every `pw_*.h` header of the series — nothing shipped changes |
| fork **0091** — Wine **1187** | 34 (rest, partial) | ours (Wine's `nsiproxy.sys` formulas) | with `PW_REAL_NETTABLES=1` the TCP/UDP tables (`NSI_TCP_*`, `NSI_UDP_ENDPOINT`) list the game's sockets from the wineserver; statistics still `ERROR_NOT_FOUND`; title: a sysctl probe (2 log lines) |
| fork **0092** — Wine **1191–1193** | C40 (rest, partial) | GE-Proton's `reader.c` through MihawkOS 2002/2009/2055/2063 (GloriousEggroll, atty303, Mihawk), MihawkOS 2017 (Proton GE Team) | **`PW_MEDIA_GE=1`**: GE-Proton's Media Foundation source reader (rebuilt byte for byte, `reader_ge.c`) and VC-1/WMV3 frame times from the frame rate (Deadly Premonition) |
| fork **0093** | C39 P4 (mechanism) | ours (Playden's `steam-host` idea, no code) | a helper the profile names (`PW_HELPER`, `PW_HELPER_READY`) starts before the game — only with `PW_CHILDREN=1`; the app keeps these lines only next to `PW_CHILDREN=1` |
| RADV **0013** | 25 | PC5 RADV 0009 (bornaradusin) | copies, clears, resets and barriers also split a long command stream (`RADV_PS5_SPLIT_TRANSFERS=0` goes back) |
| RADV **0014**, **0015** | 26 | PC5 RADV 0010, 0012 | a newer, smaller window gets a never-shown swapchain (presents paced at the refresh — ours), a movie's window takes the display while the owner stalls 0.5 s (`RADV_PS5_HIDDEN_SWAPCHAIN=0`, `RADV_PS5_MOVIE_TAKEOVER=0`) |
| Zink `zink/0001` | 28 | PC5 `a291400` `patches/zink/0002` (bornaradusin) | WGL `ChoosePixelFormat` picks only formats `SetPixelFormat` accepts (Alone in the Dark: The New Nightmare); Zink DLLs reproducible bit for bit (`--no-insert-timestamp`) |
| DXVK 3.1.1 `dxvk3/0001–0019` | C37 | doitsujin/dxvk v3.1.1 + prospero3 (Manuel Pereira), lavavex/nfs-blackbox-ps5, our DXVK 0001–0007 | **beside the title** (`<title>/dxvk3/{x64,x86}`), **opt-in per game** (capability `dxvk3`, bit 31); the template stays on DXVK 2.6.2 |
| `prefix-wgi.reg`, `prefix-media.reg` | 32, C40 | PC5 Wine 1014 (registration script), MihawkOS 2058 | WGI classes (4 sections) in the template's `system.reg` and beside the title; `prefix-media.reg` 64 → 68 sections (Color Space Converter) |
| app 1.2.0 | 24 (rest), 27, 33, 38, 39 P0, 40 (data) | ideas of PC5, Playden, MihawkOS, umu-protonfixes (BSD-2) — written anew | WineD3D modes, recipes RE3 Seamless HD / Baldur's Gate II / HoMM IV, Steam Input and gbe for local copies, MSI/WiX Burn, `libcef.dll` proxy, game fixes table, OpenGL rule — §0.4 |

Items **already present** (no patch, evidence in the group notes): wined3d's Vulkan backend built and shipped since the release (27);
`no3d` placement and RE3's d3d9 layout (PC5 0973/0907) = our Wine 1042 and 1005 (27); Playden 0968 (pointer under a display mode,
35c) — our limit is in real pixels (1017); MihawkOS 2008/2009/2022 = Wine 1117–1119 of `.21`, 2062 in Wine itself (C40);
PC5 Zink 0001 is in Playden's Zink `4778ff0` (28). Reserved, unused: Wine 1124–1125, 1129–1131, 1135–1136, 1141,
1145–1146, 1149, 1151–1154, 1163–1174, 1188–1190, 1194, 1197–1199 (Wine 1187 and 1191–1193 added on
2026-11-17 — §4.1).

**Figures:** Wine series **271** patches (229 of `.22` + 42), SHA-256 `8bdad88492b2b424258e63b194e6b4e3e92e5d7ac08b14fb1b9a514ebe0a0bb8`;
fork patches 0001–0093 (92 files; number 0009 has never existed); RADV 0001–0015, archive
`546a024309ca241e2dab727b6a8f38dc688c346099fda5696c5ba75a39edac54`; Zink `4778ff0` + `zink/0001` = revision `e80806494bab`; DXVK
2.6.2-prospero3-ps5steam.2 (template, unchanged) and **3.1.1-ps5steam.1** (19 patches, beside the title); VKD3D-Proton unchanged. Manifest:
**29 capabilities** (`.22` + `wine_d3d_config`, `dxvk3`, `child_processes`; the fold adds no bit). Wine modules: 31 changed and 7 new in `ship`
(`wowprospero.prx`, `amstream`, `qasf`, `mfmediaengine` ×2 — the v0.2.0 release has them, now from our build).

## 0. App ↔ runtime contract

As since `.19`: an older title **refuses the whole profile** with an unknown `[debug] env` name outside the families `PW_ DXVK_ MESA_ GALLIUM_ ZINK_ RADV_
VK_ VKD3D_` (+ `LC_ALL`, since `.23` `WINE_D3D_CONFIG`), so the app writes new names outside the families **only with a capability
from the manifest**. All new `.23` switches are in the `PW_`/`RADV_` families — an older runtime accepts and ignores them. Limits
unchanged: 5 env lines, name ≤ 47 characters, value ≤ 95.

### 0.1 Capabilities

| Bit | Name | Patch | What the app does |
| --- | --- | --- | --- |
| 29 | `child_processes` | fork 0089 (Wine 1160–1162, `pw_child.elf`) | profile option "Helper processes" (record v13) → `[debug] env PW_CHILDREN=1`; an NW.js/CEF game then gets no one-process words |
| 30 | `wine_d3d_config` | fork 0074 | modes "WineD3D on Vulkan" (`renderer=vulkan`) and "2D only" (`renderer=no3d`), 32-bit with `VideoMemorySize=2048`; recipes RE3 Seamless HD, Baldur's Gate II, HoMM IV |
| 31 | `dxvk3` | `components.dxvk3` | row "DXVK" in "Runtime options" (record v14): `Default (2.6.2)` / `3.1.1 (test)`; `src/dxvk_select.c` copies the 3.1.1 DLLs into the prefix and puts 2.6.2 back |

**The capability word is full (bits 0–31).** The next capability needs a second word in the app (`runtime_prospero.h`) — which is
why `prefix-wgi.reg` has no bit: the app merges the file when it lies beside `prefix-media.reg` (no file = nothing).
Without these capabilities (runtime `.22` and older) app 1.2.0 writes neither `WINE_D3D_CONFIG` nor `PW_CHILDREN` (the profile's own
lines are skipped too), and the DXVK 3.1.1 choice is ignored (a marker from `.23` restores 2.6.2).

### 0.2 Environment switches

Each is read once per process; a log line only for a non-default value. Set through `[debug] env` in the game's profile
("Environment variable") or the `game_fixes` data (item 40).

| Variable | Default | Read by | Set by | Way back / notes |
| --- | --- | --- | --- | --- |
| `WINE_D3D_CONFIG` | unset | title (fork 0074) → wined3d | app with `wine_d3d_config` (modes 5/6, recipes); player | `renderer=vulkan\|gl\|no3d`, `VideoMemorySize=256..16384`, `csmt=0\|1`, ≤ 3 items, each once; anything else refuses the whole profile |
| `PW_CHILDREN` | off | title + ntdll (Wine 1155–1162) | app with `child_processes` and the "Helper processes" option | exactly `1`; without it `.22` behaviour (test `Runtime23Children`) |
| `PW_CHILDREN_MAX` | 4 | title (`pw_children_budget.h`) | player | 1–6 children at once; 64 starts per session |
| `PW_SMALL_SECTIONS` | off | ntdll + wineserver (1150) | app for NW.js/CEF games; player | exactly `1`; never together with `PW_CHILDREN=1` (the app sees to it) |
| `PW_SAFE_SUSPEND` | guard off, rewind on | ntdll (1132, 1133) | app for NW.js/CEF (`=1`); player | `1` guard + rewind; `0` both off (way back from fix 1133) |
| `PW_THREAD_PRIORITY_CEILING` | off | wineserver (1134) | player | `1` (floor 767) or `701`–`767`; wins over `WINE_PS5_SCHED` |
| `PW_XINPUT_HID` | off | xinput1_3, ntdll loader, dinput (1139, 1140) | player / `game_fixes` | exactly `1`; `PW_DUALSENSE=1` takes precedence |
| `PW_REAL_NETTABLES` | unset: 1143 on, 1142/1144/1187 off | nsi, iphlpapi, title | player / `game_fixes` (Blur, RE Engine games, Slay the Spire) | `1` the console's tables + DNS, TCP/UDP tables from the game's sockets (1187), the title's sysctl probe; `0` = everything as `.22` (1143 too) |
| `PW_DIR_WATCH` | off | wineserver (1127, 1128) | player | `1` (Project Zomboid, Java games with WatchService) |
| `PW_POLL_BUDGET_US` | 1000 | wineserver (1127) | player | µs per polling tick, only with `PW_DIR_WATCH=1` |
| `PW_FD_LOANS` | on | wineserver + ntdll (1126) | player | `0` = 0993's 100 ms grace as in `.22` |
| `PW_PARK_LOCKED` | on | wineserver (1126) | player | `0` = host locks, locked files keep their fd |
| `PW_WINDOW_ORDER` | on | win32u ps5drv (1148) | player | a value starting with `0` = `.22` composition (1147 has no switch) |
| `PW_WOW_RETIRED_FLUSH` | 16 | `wowprospero.prx` (fork 0079) | player | `0` = never start over (`.22`), `2`–`65536` = threshold |
| `RADV_PS5_SPLIT_TRANSFERS` | on | RADV 0013 (`libvulkan.prx`) | player | `0` = splitting only as in 0006 |
| `RADV_PS5_HIDDEN_SWAPCHAIN` | on | RADV 0014 | player | `0` = `.22` behaviour; also turns off 0015 |
| `RADV_PS5_MOVIE_TAKEOVER` | on | RADV 0015 | player | `0` = a movie's window does not take the display |
| `PW_MEDIA_GE` | off | mfreadwrite (1192, once in `DllMain`), winegstreamer Unix (1193) | player (`[debug] env`); `game_fixes` never sets it | exactly `1`: GE-Proton's source reader for every MF source reader and VC-1/WMV3 frame times; otherwise Wine's reader as before |
| `PW_HELPER` | unset | title (fork 0093) | player; the app keeps it only next to `PW_CHILDREN=1` | `C:/dir/program.exe` (`/` slashes, no spaces); ignored without `PW_CHILDREN=1` |
| `PW_HELPER_READY` | unset | title (fork 0093) | player | `[s:]path` below `drive_c`; waits 1–120 s (default 30) for a file `ok`/`failed…`; the game always starts |

App-only switches (the title ignores them): `PW_CEF_PROXY=0` (no `libcef.dll` proxy), `PW_GAME_FIXES=0` (no fixes
table), `PW_STEAM_INPUT=off|auto|full`, `PW_LOCAL_STEAM=1` (gbe for local copies of Steam games — off by default); per game
the file `<game>/.ps5steam/msi-off` (no MSI install). Details: [GAME_PROFILES.md](GAME_PROFILES.md) 2e–2h.

### 0.3 Renamed: `PW_FD_LOANS`, `PW_PARK_LOCKED`, `PW_POLL_BUDGET_US`

Group B30 named the ways back `WINE_PS5_FD_LOANS`, `WINE_PS5_PARK_LOCKED` and `WINE_PS5_POLL_BUDGET_US`. The title takes from a profile
only the families `PW_ DXVK_ MESA_ GALLIUM_ ZINK_ RADV_ VK_ VKD3D_` (+ `LC_ALL`, `WINE_D3D_CONFIG`), and a new name would need a
capability bit, of which none is left — integration renamed them `PW_FD_LOANS`, `PW_PARK_LOCKED` and `PW_POLL_BUDGET_US` (Wine 1126/1127,
`pw_fd_loans.h`, host test, `build-wine-ps5.sh`). So every `.23` way back works from a game's profile. The `fd` group's notes
and the original commit message use the old names — the new ones apply.

### 0.4 App 1.2.0 (items 24, 27, 33, 38, 39 P0, 40; described in the app docs)

- **27 WineD3D modes** — "WineD3D on Vulkan" (`graphics` 5) and "2D only (DirectDraw)" (`graphics` 6), profile record **v13**;
  `runtime.stage 896` ([GAME_PROFILES.md](GAME_PROFILES.md) 2g).
- **24 rest** — recipes RE3 Seamless HD (`bio3hd.asi` → WineD3D on Vulkan), Baldur's Gate II (`BGMain.exe`), HoMM IV (`no3d`);
  `RECIPE_WINED3D` = 128 in `runtime.stage 894`. RotTK XI and A Tear of Vermillion — a manual line (start-file names unknown).
- **OpenGL rule** (ARMA: Cold War Assault Remastered trial, 2026-11-16) — a program importing `OPENGL32` without Direct3D/DXGI/DirectDraw
  (64- and 32-bit) → OpenGL; Unity wins (112 Operator stays on DXVK); `runtime.stage 890` = 11.
- **C36/C31 for Chromium** — NW.js/CEF games get `PW_SMALL_SECTIONS=1` and `PW_SAFE_SUSPEND=1` (`runtime.stage 897`).
- **C39 P0 `libcef.dll` proxy** — `pe_helpers/cef` (x86 + x64), export table from the real DLL at launch (`src/cef_proxy.c`),
  CEF < 138 single-process, ≥ 138 `renderer-process-limit=1`; `runtime.stage 898`.
- **C39 P4 helper (the fold of 2026-11-17)** — `src/game_launch.c` keeps the `PW_HELPER`/`PW_HELPER_READY` lines only next to `PW_CHILDREN=1`
  and only in the form the title accepts; `runtime.stage 897` bit 128 = kept, 256 = dropped ([GAME_PROFILES.md](GAME_PROFILES.md)).
- **C38 MSI and WiX Burn** — `src/msi_package.c`, `src/burn_bundle.c`, `src/redist_install.c`: files and registry of "Run Process"
  packages without running the installer ([MSI_PACKAGE.md](MSI_PACKAGE.md)); `runtime.stage 899`.
- **40 game fixes table** — `assets/game_fixes.tsv` (90 rows, 71 games from umu-protonfixes `9466f1e` + 7 rows
  `PW_REAL_NETTABLES=1`) → `src/game_fixes_data.h`, `src/game_fixes.c`; `runtime.stage 900` ([GAME_PROFILES.md](GAME_PROFILES.md) 2h).
- **C37 DXVK 3.1.1** — §0.1; `runtime.stage 901`.
- **33 Steam Input and local copies** — `src/steam_input.c` (Steam Input manifest → gbe configuration, `PW_STEAM_INPUT`, off by default,
  built-in AUTO only for No Man's Sky 275850); gbe for local copies of owned Steam games (`PW_LOCAL_STEAM=1`);
  `runtime.stage 5106–5113` ([STEAMWORKS_LAYER.md](STEAMWORKS_LAYER.md)).
- **32 WGI** — `prefix-wgi.reg` merged once into existing prefixes (`runtime.stage 855` kind 2 = 8/9/10).

## 1. Behaviour changes every game sees

- **File writes (B30, Wine 1126)** — every game: a descriptor lent to a copy is counted until close, locked files are parked.
  Fixes the bug of 0993/0994 the `fd` group confirmed (the file position of a lent copy after parking — a write overwritten by
  the next one; reproduced in `tests/test_pw_fd_loans.c`). The server protocol changes (961 → 962, new request `release_fd_loan`)
  and 66 close sites in ntdll. First console trial: game saves (V1). Way back: `PW_FD_LOANS=0`, `PW_PARK_LOCKED=0`.
- **Windows and pointer (B35, Wine 1147/1148)** — the pointer drawn at a frame's edge, windows composed in Z order, uncovered ones
  repainted, a full-screen visible area clipped. Possibly extra repaints in games that restack several windows every frame —
  `PW_WINDOW_ORDER=0`.
- **RADV (B25/B26)** — long copy/clear/barrier streams split; a newer, smaller window gets a hidden swapchain paced at the
  59.94/119.88 Hz refresh (our change — watch Blade & Sword's fps); a movie's window takes the display after 0.5 s of the owner's silence.
  A game presenting slower than 2 fps beside a newer smaller window may hand the display back and forth (`RADV_PS5_MOVIE_TAKEOVER=0`).
- **Threads (B31, Wine 1133)** — the context of a thread suspended in a syscall return is rewound to before the syscall (default; matters
  for CEF and stack samplers). Way back `PW_SAFE_SUSPEND=0`.
- **x86 translator (B29)** — 32-bit games through the translator: new BCD instructions and `PUSH/POP m16`, the block cache starts over at
  16 retired blocks of one address (`retired_flushes=` in the cache report); way back `PW_WOW_RETIRED_FLUSH=0`.
- **Input (B32)** — `MapVirtualKeyEx` > 0xff as Windows does, USB keyboards 1–3 beside 0, press order within one batch; WGI classes
  in the registry. Touchpad = Back of `.22` unchanged.
- **Videos (C40, Wine 1175–1186)** — 12 Media Foundation/DirectShow fixes for every game (no switch).
- **Network (B34, Wine 1143)** — NSI notification requests wait (`ERROR_IO_PENDING`) instead of failing; `NotifyIpInterfaceChange`/
  `NotifyRouteChange2` give the initial notification and a real handle. Way back `PW_REAL_NETTABLES=0`.
- **The title imports `libSceNetCtl`** (`sceNetCtlInit`, `sceNetCtlGetInfo`, `PW_DYNAMIC_IMPORTS.txt`) **for every game** — it calls
  them only with `PW_REAL_NETTABLES=1` (7tg/sahin precedent). The import is untested on a console: the first start of any game on `.23`
  shows whether the console accepts it (V0).
- **The title also imports `sysctlbyname`** (the fold of 2026-11-17, fork 0091; `PW_DYNAMIC_IMPORTS.txt` +1) **for every game** — it
  calls it only with `PW_REAL_NETTABLES=1` (the probe); the SDK's libkernel exports it, MihawkOS and Playden call it on a PS5. V0 checks it.
- **Zink (B28)** — OpenGL games get only pixel formats `SetPixelFormat` accepts (before, a 16-bit choice could fail).
- **Registry** — `.23` template: `system.reg` 17190 → 17198 sections (WGI ×4, Color Space Converter ×4). Older prefixes: the app merges
  `prefix-wgi.reg` once (stamp `wgi`) and `prefix-media.reg` again (stamp = the SHA-256 of the fragment, which changed).
- **Package** — new files beside the title: `dxvk3/{x64,x86}` (10 DLLs), `pw_child.elf`, `prefix-wgi.reg`; unused without `PW_CHILDREN` and
  without the DXVK 3.1.1 choice.

## 2. Logs (numbers, addresses and constant codes only — no names, tokens, player paths)

| Source | Line |
| --- | --- |
| fork 0079 | one stderr line when `PW_WOW_RETIRED_FLUSH` ≠ default; the block cache report with `retired_flushes=` |
| Wine 1126/1127 | one line with `PW_FD_LOANS=0` / `PW_PARK_LOCKED=0`; the server's file census with `lent=`, `locked=`, `loans=`; with `PW_DIR_WATCH=1`: `PW_DIR_WATCH=1`, `directory changes by kqueue and polling`, census `dirs=N/M` |
| Wine 1132/1133 | `wine-ps5: safe suspend on (PW_SAFE_SUSPEND=1)`; `wine-ps5: the system call return rewind is off (PW_SAFE_SUSPEND=0)` |
| Wine 1134 | `wine-ps5: thread priority ceiling on: Windows threads SCHED_RR 767 to 761 (PW_THREAD_PRIORITY_CEILING)` |
| Wine 1139 | `xinput: PW_XINPUT_HID=1: player 0's Xbox controller is also Windows' HID gamepad` + a "HID gamepad is there" line |
| fork 0082 | `keyboard index=<n> open=<0\|1>` (keyboards 1–3) |
| fork 0084 / Wine 1142 | title: `PW_WINE64 net netctl init=<code> status=<code> fields=0x<bits>` (no addresses); Wine: `PW_REAL_NETTABLES=1: NSI lists the console's network: a /NN adapter, N routes…` |
| Wine 1148 | `wine-ps5: PW_WINDOW_ORDER=0: windows are composed without their order` |
| Wine 1150 | `wine-ps5: PW_SMALL_SECTIONS=1: small anonymous sections in direct memory` (once, at the first section) |
| fork 0091 / Wine 1187 | title (with `PW_REAL_NETTABLES=1`): two lines `PW_WINE64 net sysctl …` (rc, errno, sizes, record count, first record's length — no contents); Wine: `wine: PW_REAL_NETTABLES=1: NSI table <n> asked for; …` once per table |
| Wine 1192/1193 | `mfreadwrite: PW_MEDIA_GE=1, GE-Proton's source reader selected`; `winegstreamer: PW_MEDIA_GE=1, VC-1/WMV3 frame times follow the frame rate` |
| fork 0093 | `PW_WINE64 helper parse=<code> run=<code> program=<hash> ready_file=<0\|1> wait_s=<s>`; `PW_HELPER status=<ready\|late\|failed\|no_program\|no_env\|…> program=<hash> pid=… waited_ms=…`; child `class=helper` |
| fork 0088/0089 | `wine-ps5: PW_CHILDREN=1: helper processes may run on this title's server`; `PW_WINE64 children spawn=1 loader=… loader_bytes=… max_running=4`; `PW_CHILDREN started pid=… program=<hash> class=…`; `PW_CHILD <pid>: …`; `PW_WINE64 children census why=alive …` (every ~10 s); `PW_CHILDREN ended … how=…`; `PW_CHILDREN stop …`; failure: `PW_CHILDREN start failed … step=<limit\|slot\|socket\|boot\|elfldr\|send\|accept\|hello\|handover\|held\|ready\|thread>` |
| RADV 0013–0015 | one stderr line with `=0`; 0014/0015: "never shown", "takes the display … that stopped presenting", back "inside it" |
| wined3d (1122/1123) | `Using the Vulkan renderer.`, `Disabling 3D support.`; WARN `Failed to present the front buffer` |
| app | `runtime.stage/failed 855` (WGI kind 2), `890` = 11 (OpenGL), `896` (`WINE_D3D_CONFIG`), `897` (switch bits), `898` (CEF), `899` (MSI), `900` (fixes table), `901` (DXVK 3), `5106–5113` (local Steam, Steam Input) |

A program started as a child appears in the log only as an FNV-1a hash and a class (`cef`, `tool`, `installer`), never by name.

## 3. Known limits and partial items

- **B34 partial** — after the fold's 0091/Wine 1187 (2026-11-17): with `PW_REAL_NETTABLES=1` the TCP/UDP connection tables (`NSI_TCP_*`,
  `NSI_UDP_ENDPOINT`) list **the game's own sockets** from the wineserver (`get_tcp_connections`/`get_udp_endpoints`, as `nsiproxy.sys`;
  ≤ 1024 rows; a server error = the old empty table). Checked only against a fake server (the host's Wine 10 has another protocol).
  IP/ICMP/TCP/UDP statistics and the compartment table still `ERROR_NOT_FOUND` — **deliberately no fake zeros**; the title's sysctl
  probe (`PW_WINE64 net sysctl …`, P34c) decides their source. If every row comes out `ESTAB`, `getsockopt(TCP_INFO)` fails in the title.
  No IPv6 in the statistics. 1143 reports no later changes (no source); a cancel does not wake a thread already blocked
  in `GetOverlappedResult(…, TRUE)` without an event. `WINE_PS5_NETCTL` (IP/MAC) is visible in the game's environment (not in the log).
- **C40 partial** — after the fold's 0092/Wine 1191–1193 (2026-11-17) `PW_MEDIA_GE=1` **works** (opt-in, off by default): GE-Proton's
  source reader rebuilt byte for byte from Proton's base `34215c3` + MihawkOS 2002/2009/2055/2063 (`3b55129`) and VC-1/WMV3 frame
  times (part of 2017; the duration rule follows 2017's description, not GE's code heuristic). Checked on the host only (no Wine
  mfreadwrite conformance tests). **Still not ported:** 2003 (session/EVR) and the dependent 2030/2034/2056/2057; of 2017 the queue cap,
  the threaded `async_reader`, the clock start (needs wmvcore) and qasf's `DedicatedDeliveryThread=FALSE`. 1180: a graph mixing
  compressed and decoded streams of one ASF file is still unsupported. Minor: a VC-1/WMV3 frame without a duration and with a rate
  outside 5–240 fps gets no duration.
- **B30** — after the fold's 0090 (2026-11-17) the host Wine conformance tests are in the fork (Playden's programs `wine_written_files.c`,
  `wine_directory_watch.c`): on a host Wine with this series' server and ntdll (512-descriptor limit) written files pass 5/5, with
  `PW_FD_LOANS=0` they fail at `stress-size` 5/5 (0993's data-loss bug shown on real Wine), the directory watch passes 3/3 with
  `PW_DIR_WATCH=1` (a test-only polling server). Remaining: 1128's kqueue path only on the console; `ps5_release_process_loans` (a process
  killed holding loans) has no host test; the fork's publication audit fails since 0073 (files off the list). `wine_server_handle_to_fd`
  keeps a file live to the end (as Playden); a file written, parked and then made read-only through another handle does not reopen.
- **C39 (helper processes)** — only the console answers: whether `kill()` from the title reaches an elfldr process (STOP frames are the
  primary path), whether elfldr closes its copy of the stream, whether `sceKernelGetResidentFmemCount` works in a payload (otherwise MEMORY = `UNKNOWN`), whether
  a payload's ntdll needs `libSceNet` (CEF's network service), the child's direct memory pool (elfldr's), 32-bit (wow64) children, grandchildren
  started while a parent is still starting. Children have no window or GPU (Chromium falls back to SwiftShader), no console handles of the parent.
  The page-table pool is an estimate. The `AddLocalProcess`/`bdj.elf` route — described only. **Never `rfork` from the title.**
- **C39 P4** (fork 0093, 2026-11-17) — the mechanism for a helper started before the game works on the host; **there is no Steam client
  helper for TF2/Portal 2 online** (no Steam host program — Playden's `steam-host` is GPL-3.0-only, an idea only; no Valve client files,
  no token hand-off within the secrets rules, no `nsiproxy`/`libSceNet` in the helper process). The console has to confirm: the start from
  the server-connected hook, a process without a parent through `pw_wineserver_connect`, the lookup of libkernel's `environ`
  (`sceKernelDlsym`; otherwise `status=no_env`), the main thread waiting at startup (worst case about 210 s) against the stall watch;
  a 32-bit helper is unknown. The ready wait does not end early if the helper dies (at most `wait_s`).
- **C37 DXVK 3.1.1** — the Vulkan device may refuse features 3.x needs (the first game tells), larger DLLs in 32 bits,
  D3D9 through dxbc-spirv instead of DXSO; `d3d9.padVsOutputs` ignored by 3.x. One DXVK version per architecture in the prefix (a game's own
  `d3d9.dll` blocks the change).
- **B32** — extra keyboards only when keyboard 0 opens (as PC5); 1139's error texts say "no DualSense" also for the
  Xbox identity (cosmetic).
- **B31** — unguarded windows: a few instructions of the alert waiter between dropping the guard and the kernel sleep, one-time locks,
  the `pw_wine_dl`/`pw_wine_sink` locks, Wine's own mutexes; native threads of Unix libraries (Mesa/RADV) outside the priority ceiling.
- **B27** — RotTK XI and A Tear of Vermillion without a recipe (start-file names unknown — a manual line); `renderer=vulkan` for
  every DXVK game (as PC5) not ported (a change for every game — to decide).
- **App** — NW.js always gets `--single-process` even with Chromium ≥ 138; GOG games lose engine and table words
  (`gog_launch_line` builds the line anew); Epic verify flags the `libcef.dll` proxy as damaged (re-download, the
  next start installs it again); local Steam copies without steamclient mode and without `depots.txt`/Cloud; No Man's Sky may need gbe
  with `509fcb90` (a gbe update in the runtime — not in `.23`).
- The fork's `docs/WINE_PS5_BUILD.md` table has no rows past 1119 (practice since `.21`); the full map: the lock (`fork.patches[].origin`,
  `wine_ps5.wine_series.added`).

## 4. Build and package (host, 2026-11-16/17)

- **Fork:** the groups' 14 patches 0074–0087 (order of the numbering table), then children 0088–0089; `fork.py check --wine` OK (92 patches after the fold of 0090–0093, §4.1),
  `fork.py status` clean. Patch 1132 rebased on 1126 (`write_gather_start`), 0081 adapted to the Wine context
  (`pw_wine_heap`). Fork host tests (Docker clang-18, Wine context): 28 changed/new + `pw_children_*` — OK.
- **Title** ×2 (`runtime_build.py title`): `eboot.bin` `8ca0db2706f48c697115ba37a67a77a07ba6f814b1c77eed5a2797fa4253c9b1`
  (308 111 B), build id `585542196a2ef7b4cb69a4d68926d016cc85d89d`; `pw_child.elf`
  `63e3f2eda8850a403e0693cf030d64023353ff0f6d0af52313dac9b8e1d47d6b` (113 472 B, pinned in the lock as `fork.child_loader_sha256`);
  two builds identical.
- **wine-ps5** ×2 (`-j3`): 271 patches, `SHA256SUMS` (175 modules) identical between builds; `build-wine-ps5.sh` checks strings
  and exports of every group (also `RADV_PS5_SPLIT_TRANSFERS` in `libvulkan.prx`) and runs their host tests. Fixed a bug in
  the children patch's export check: `strings | grep -qx` under `pipefail` failed falsely through SIGPIPE — now
  `grep -x … >/dev/null`.
- **RADV** ×2 (`runtime_build.py radv --jobs 3`): revision `4c20a72f082a48d82351f227ae9f3a0c2a094ca1`, archive `546a0243…` (= the group's
  build in a separate volume). **Zink** ×2 (full recompile): four DLLs identical, PE timestamp 0. **DXVK 3.1.1** ×2
  (`runtime04_pe.py dxvk3-build`): 10 DLLs = the pins (five identical builds with the group's and the review's).
- **Template** ×2 (`template-overlay`): `76411a1450cc1551eabf659f17bbc54d78b8765dc32d5a1464d845170eb9e89f` (1932 files); against `.22`
  only `winegstreamer.dll` ×2, `system.reg`, `template.json` changed. DXVK in the template: 2.6.2.

| Artifact | SHA-256 | Size (B) |
| --- | --- | --- |
| `ps5steam-runtime-0.2.0-ps5steam.23.zip` | `9e00b4a943e92bafe4a7cb6e0ddd452ebfc28ccc50d1d368b8192cb6ca06c6e4` | 373 667 745 (2466 files in the manifest, 1 030 021 317 unpacked) |
| manifest `ps5steam-runtime.json` | `c87cc72e9901aad473d0b3a659e18e8b3eadf8947df98dbbf448c4b0ef065e6c` | 490 441 |
| `package.json` | `9ceb83e9cc6c2d88bb6d97707dad38adf6746a5a539e0a79032182e27baa1f22` | 21 004 |
| package `SHA256SUMS` | `7e4490fc020b8d19e289dadf3c2129441f5b1b85ac27ebcc3134949cc2c57dfa` | 193 |
| title `eboot.bin` | `8ca0db2706f48c697115ba37a67a77a07ba6f814b1c77eed5a2797fa4253c9b1` | 308 111 |
| `pw_child.elf` | `63e3f2eda8850a403e0693cf030d64023353ff0f6d0af52313dac9b8e1d47d6b` | 113 472 |
| template `ps5steam-template-0.2.0-ps5steam.23.zip` | `76411a1450cc1551eabf659f17bbc54d78b8765dc32d5a1464d845170eb9e89f` | 136 971 101 (1932 files) |
| `template-0.2.0-ps5steam.23.json` | `00231808353fe465d4bf23f9ab43ba6c2fbab2920dabb5f0fd809deffc5c31da` | 335 128 |
| lock copy `UPSTREAM-0.2.0-ps5steam.23.json` (= `UPSTREAM.json`) | `54062f12829ca50abe1581e8f23888b4a237525e10fc51b0874125c4bccef4ac` | 265 628 |
| `dist/console-upload-runtime23/upload.json` | `a12e45b3f637064c24e9bad83a1c220b8047adf0935a050e99427b0ab95a3987` | 25 222 |

Two `package` runs identical (zip, manifest, `package.json`, `SHA256SUMS`). Against the `.22` package: nothing gone; 53 new
zip members (10 `dxvk3` DLLs, `prefix-wgi.reg`, `pw_child.elf`, the DXVK 3 licence, 40 source patches: 20 fork, 19 `dxvk3`, 1 Zink).
Folder for a manual upload: `dist/console-upload-runtime23/` (`UPLOAD.txt`: rename of the template folder `.22` → `.23` + 103 files,
261 848 353 B, manifests last, nothing to remove). Tests: `tests/test_runtime23.py` (classes `Runtime23*`, among them `Runtime23Children`,
`Runtime23Radv`, `Runtime23Zink`, `Runtime23Dxvk3`, `Runtime23Docs`), all `tests/test_runtime*.py` — results in
MORNING_2026-11-17_PEERS_BC.md §6.

### 4.1 The fold of 2026-11-17 (phase 2, before release)

The night's partial items, finished and reviewed (each "fixed", builds OK), were folded into **the same, never deployed** version `.23`:
fork **0090** (B30, host Wine conformance tests), **0091** (B34, Wine 1187), **0092** (C40, Wine 1191–1193, `PW_MEDIA_GE`),
**0093** (C39 P4, `PW_HELPER`); no new capability. While merging, the fork's tests found two gaps where 0090 meets 0091/0092
(`build_host_wine.sh` did not stage `pw_media_ge.h` into `dlls/mfreadwrite`, `test_build_wine_ps5.py` did not know `pw_nettables.h`) — fixed
in the groups' commits; the `nsi: 1187` check uses `grep -F … >/dev/null` (the children stage's SIGPIPE trap), and `mfreadwrite: 1192` is new.
`.23`'s pins were reopened with the new `runtime_build.py unpin` (refused when the pinned `eboot.bin` was deployed; test `Unpin`), then
the full cycle under the lock:

- **Title** ×2: `eboot.bin` `8ca0db2706f48c697115ba37a67a77a07ba6f814b1c77eed5a2797fa4253c9b1` (308 111 B), build id `585542196a2ef7b4cb69a4d68926d016cc85d89d`, two builds identical; `pw_child.elf` unchanged
  (`63e3f2ed…`); `PW_DYNAMIC_IMPORTS.txt` +1 (`sysctlbyname`, 0091's probe).
- **wine-ps5** ×2: 271 patches, series `8bdad88492b2b424258e63b194e6b4e3e92e5d7ac08b14fb1b9a514ebe0a0bb8`; `SHA256SUMS` identical between builds (`5c7df3e751f57727…`); modules changed
  against the 04:35 build: `winegstreamer.prx`, `nsi.dll` ×2, `mfreadwrite.dll` ×2, `qasf.dll` ×2 (7 of 175).
- **Template**: unchanged — `template-overlay` gave the same zip `76411a14…` (1932 files; the fold's modules are builtins from `win/wine/lib/wine`, not from the prefix).
- **Package** ×2 identical: `9e00b4a943e92bafe4a7cb6e0ddd452ebfc28ccc50d1d368b8192cb6ca06c6e4`; `.23`'s pins before the fold: `eboot.bin` `c37e66db…` / `9f99b17d…`, package `7ed43eba…`,
  template `76411a14…` — obsolete (never deployed anywhere). The manual upload folder was rebuilt (`upload-dir --since 0.2.0-ps5steam.22`).
- **App** 1.2.0 rebuilt: `221b2064680c` (C39 P4 in `src/game_launch.c`: helper lines only next to `PW_CHILDREN=1`,
  `runtime.stage 897` bits 128/256).
- Tests: `tests/test_runtime23.py` (class `Runtime23Fold` and additions to other classes), `tests/test_runtime_bump.py` (`Unpin`),
  all `tests/test_runtime*.py`, `test_fork_tool`, `test_runtime_deploy`, `test_game_launch` — results in
  MORNING_2026-11-17_PEERS_BC.md §6.

## 5. Deployment and rollback

Deployment only with the user's consent — MORNING_2026-11-17_PEERS_BC.md §3; trials:
RUNTIME_23_VERIFICATION.md.

Rollback to `.22` through the lock (the `.22` package is full and also has the release's `wowprospero.prx`, `amstream`/`qasf`/`mfmediaengine`,
so it overwrites all 38 modules `.23` changes or adds; `runtime_deploy.py` removes nothing):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5steam.22/UPSTREAM-0.2.0-ps5steam.22.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.22/UPSTREAM-0.2.0-ps5steam.22.json
```

After a rollback these stay on the console, unused by `.22`: `dxvk3/`, `pw_child.elf`, `prefix-wgi.reg`, the DXVK 3 licence and the new
source patches. App 1.2.0 on `.22` should be safe (inferred from the code, checked by trial W1): without bits 29–31 it writes neither `PW_CHILDREN` nor `WINE_D3D_CONFIG`, and a game on DXVK 3.1.1
gets 2.6.2 back by the marker (`runtime.stage 901` = 2, then 5). **Note:** app 1.2.0 merges `prefix-wgi.reg`
as long as the file lies in the runtime folder (it only checks it is there) — these are WGI class registrations the `.22` `windows.gaming.input.dll`
does not serve; harmless by the code (activating the class fails as without the entry). The `PW_SMALL_SECTIONS`/`PW_SAFE_SUSPEND` switches for Chromium
games have no effect on `.22` (they take two env lines).

Single ways back without a full rollback (per game, `[debug] env`): `PW_FD_LOANS=0`, `PW_PARK_LOCKED=0`, `PW_WINDOW_ORDER=0`,
`PW_WOW_RETIRED_FLUSH=0`, `PW_SAFE_SUSPEND=0`, `PW_REAL_NETTABLES=0`, `RADV_PS5_SPLIT_TRANSFERS=0`, `RADV_PS5_HIDDEN_SWAPCHAIN=0`,
`RADV_PS5_MOVIE_TAKEOVER=0`; in the app: `PW_CEF_PROXY=0`, `PW_GAME_FIXES=0`, `<game>/.ps5steam/msi-off`, "DXVK: Default".
