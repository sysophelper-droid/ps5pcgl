# Game profiles and PE analysis (tasks 51 and 55 — data part)

[Polska wersja](../GAME_PROFILES.md)

Modules: `src/pe_image.{h,c}` (executable analysis and exe choice), `src/game_profile.{h,c}`
(persistent game profile). SteamStub: [STEAMSTUB.md](STEAMSTUB.md). Tests: `tests/test_pe_image.py`,
`tests/test_game_profile.py`. Evidence: GAME_PROFILES_VERIFICATION.md.

## 1. PE analysis (`pe_image`)

- Byte source: a file (`pe_reader_file`: read-only, `O_NOFOLLOW`, regular files only, `pread`)
  or a buffer (`pe_reader_memory`). No heap; `PeImage` has a fixed size (~3.5 KiB).
- `pe_parse`: DOS `MZ`, `e_lfanew` in the range 64 B…1 MiB, `PE\0\0`, COFF header, PE32 (`0x10B`) or PE32+ (`0x20B`)
  optional header, up to 16 data directories, 1–96 sections. Rejects
  (`EINVAL`): machine/format mismatch (i386 ↔ PE32, AMD64 ↔ PE32+), section data outside the file,
  address overflow, non-increasing section VAs, `SizeOfImage = 0`. Other machines (e.g. ARM64) are
  parsed with `arch = 0` — the profile marks them as unsupported.
- Regular and delay-load imports (up to 512 libraries per directory, names ≤ 255 B within section data).
  A broken import directory does not abort the analysis: `imports_valid = 0`.
- TLS: the first callback (RVA) — needed for SteamStub. CLR (directory 14) → `.NET`.
- PE checksum (`pe_compute_checksum`) — streamed, 16 KiB block on the stack.

### Import flags and graphics APIs

| Libraries (case-insensitive) | Flag |
| --- | --- |
| `d3d8.dll` | D3D8 |
| `d3d9.dll`, `d3dx9_*` | D3D9 |
| `d3d10.dll`, `d3d10_1.dll`, `d3d10core.dll`, `d3dx10*` | D3D10 |
| `d3d11.dll`, `d3dx11*` | D3D11 |
| `d3d12.dll` | D3D12 |
| `dxgi.dll` | DXGI |
| `opengl32.dll`, `glu32.dll` | OPENGL |
| `vulkan-1.dll` | VULKAN |
| `ddraw.dll` | DDRAW |
| `steam_api.dll` / `steam_api64.dll` | STEAM_API / STEAM_API64 |
| `mscoree.dll` | MSCOREE |
| `xinput*` / `dinput.dll`, `dinput8.dll` | XINPUT / DINPUT |
| `uplay_r1*`, `uplay_r2*`, `upc_r1_loader*`, `upc_r2_loader*` | UBISOFT (external launcher) |
| `eossdk-*` | EOS (informational) |
| `galaxy.dll`, `galaxy64.dll` | GOG_GALAXY (informational) |
| `easyanticheat*`, `beclient*` | ANTICHEAT |

Content markers (`pe_scan_markers`, case-insensitive ASCII or UTF-16LE, ≤ 64 MiB per library and ≤ 32 MiB for the exe, on
every launch preparation; the exe only when the imports have not already given both signals): `PE_HINT_SDL_PS5` (`SDL_JOYSTICK_HIDAPI_PS5` in a shipped `SDL2.dll`/`SDL3.dll` or in the exe),
`PE_HINT_UNITY_DUALSENSE` (`DualSenseGamepadHID` in `Unity.InputSystem.dll`), `PE_HINT_REWIRED_DUALSENSE` (`DualSense`
in `Rewired_Core.dll`), `PE_HINT_D3D12` (a shipped `D3D12Core.dll` — Agility SDK — or `d3d12.dll` in the exe, i.e.
`LoadLibrary`). Bits 23–26 of `import_flags`.

`pe_recommend_graphics`: D3D12 (import or `PE_HINT_D3D12`) → `d3d12`; D3D8/9/10/11/DXGI → `dxvk`; OpenGL → `opengl`; the rest
(Vulkan, DirectDraw, no imports — e.g. a dynamically loaded API) → `auto`. `gdi` is chosen only by the user.

In Auto, a `dxgi.dll` import in the start executable or a `DXGI_Helper.dll` in the game root or beside that executable enables DXVK’s DXGI (`dxgi=n`), including with native Vulkan rendering.

### File role (`pe_classify_path`)

Based on the name and directories (case-insensitive):

| Role | Examples |
| --- | --- |
| `ANTICHEAT` | `EasyAntiCheat*`, `start_protected_game.exe`, `BEService*`, `BattlEye`, `EAAntiCheat`, `vgc.exe`, directories `EasyAntiCheat/`, `BattlEye/` |
| `THIRD_PARTY` | `EADesktop`, `Origin.exe`, `Link2EA`, `uplay*`, `upc.exe`, `UbisoftConnect`, `RockstarLauncher`, `PlayGTAV.exe`, `SocialClub*`, `EpicGamesLauncher`, `Battle.net` |
| `TOOL` | `unins*`, `vc_redist`, `DXSETUP`, `CrashReportClient`, `UnityCrashHandler*`, `*installer*`, `setup.exe`, directories `_CommonRedist/`, `Redist/`, `DirectX/`, `Support/`, `__Installer/` … |
| `LAUNCHER` | `*launcher*`, `*config*` (also configurator), `*settings*`, `*editor*`, `*setup*`, `*crash*`, `*report*` (the game's configurator, editor etc. — works, but a worse choice) |
| `GAME` | everything else |

### Executable choice (`pe_select_launch`)

Input: `SteamAppInstallInfo.launch[]` (WP-B) and the list of installation files (`PeInstallFile{path,size}`,
paths from the manifest, separator `/`). Rules:

1. Candidates: options without `betakey` (public branch), for Windows or without an OS list, an `.exe` file,
   a normalized path (`\`→`/`, no `..`, no absolute paths or drive letters, no control
   characters and `:`) that **exists** in the installation (ASCII case-insensitive comparison; the result keeps the
   exact spelling from the manifest).
2. Ranking: unblocked role (not anti-cheat/external launcher/tool) → game role before
   launcher → default type → architecture (`prefer_arch` 64: first `osarch 64`, then no
   `osarch`, 32 last) → order in PICS.
2a. The chosen option is a launcher/configurator (role `LAUNCHER`), and the installation has an `.exe` with the game role:
   prospero-win runs a single process (no `CreateProcess`), so “starting” the launcher would just
   exit. The game is chosen instead: first files with the same name stem (`trine1` from
   `trine1_launcher.exe` → `trine1_game.exe`), then the largest, then one in the launcher's folder;
   `confidence = 1`, `launch_index = -1`, without the launcher's arguments, working directory = the game's folder.
   The player's file override takes precedence (`GAME_OVERRIDE_EXECUTABLE`).
   When automatic selection picks `X_Debug.exe` and the same folder contains a game named `X.exe`, the app starts `X.exe`
   regardless of size or letter case. A lone debug build stays available. This also applies to the game behind a launcher,
   Epic and GOG manifests and the local scan's result at launch. In Age of Wonders III, `AoW3.exe` takes precedence over
   `AoW3Launcher.exe`, the editors and the package manager in the same folder. The offline guest setup below
   can temporarily start the launcher. The app refuses a hand-off back to the launcher from the game to prevent a loop.
2a′. A file next to the chosen `<stem>.exe` in the same folder: `<stem>_game.exe` (EOS bootstrapper, Trine 4) or — since 1.0.8 —
   `<stem>Sub.exe` (the Qt launcher of Fahrenheit: Indigo Prophecy, 312840, whose libraries are in `Fahrenheit.exe.local/`,
   a folder Wine does not search) — that file is chosen, as in 2a.
2b. Unreal Engine bootstrap (since 1.0.6): the chosen `.exe` is in the installation root, and next to it there is
   `<Project>/Binaries/<Platform>/<Project>-<Platform>-Shipping.exe` — that file is chosen (`Win64` first,
   then the largest), as in 2a: `confidence = 1`, `launch_index = -1`, no arguments, working directory = the file's folder.
   The same applies to the heuristic (3). The bootstrap alone starts the game with `CreateProcess`, so in prospero-win it
   only shows a small error window (Demon Of The Dark, 2582100).
2c. The game's engine from the files beside the start file (since 1.0.13; Playden's `game_probe.cpp` rules): engines that load
   their graphics library at run time get an import hint when the program imports none itself — LÖVE (`love.dll`), Java
   (a `jre` folder without Direct3D imports, or `java.exe`/`javaw.exe`), XNA on Wine Mono's FNA (a .NET assembly naming
   `Microsoft.Xna.Framework.Game`, `Microsoft.Xna.Framework.Graphics` or `GraphicsDeviceManager` — since 1.1.8; the name
   `Microsoft.Xna.Framework` alone is no game yet: Borderlands 2's launcher reads only the pad through `Microsoft.Xna.Framework.Input`)
   and HashLink with `sdl.hdll` → OpenGL; HashLink with `directx.hdll` and GameMaker (`data.win`) → DXVK.
   Unity whose `UnityPlayer.dll` imports only OpenGL (Unity 2021+ loads Direct3D 11 at run time) counts as Direct3D 11 →
   DXVK (since 1.1.7; 112 Operator: on OpenGL, wined3d without `GetSharedHandle` blocked the video player).
   Unity with `UnityPlayer.dll` on DXVK gets the argument `-force-d3d11` (Unity's player settings may pick Direct3D 12), and Godot
   (`<stem>.pck`) `--rendering-driver vulkan` (Godot 4 does not open its OpenGL window under Zink); a device word in the player's
   arguments (`-force-…`, `--rendering-driver`) is left as it is.
   Unreal Engine with AccelByte BlackBox SDK (after 1.1.4): the start file is `[<Project>/]Binaries/<Platform>/<file>.exe` and
   `blackbox-core.dll` lies beside the program or the folder `<Project>/Plugins/BlackBoxSDK/` exists (any letter case) → DXVK
   graphics and the argument `-dx11` (an Epic UE 4.27 game crashed on the render thread in `blackbox-core.dll`'s Direct3D 12
   hook — `update_backbuffer_texture<ID3D12Resource>`, a call to address 0 ~25 s after the start; with `-dx11` that crash is
   gone). The files are checked at every start (not from the cached install scan). The rule does not apply when the player
   chose the graphics (`GAME_OVERRIDE_GRAPHICS`) or the arguments contain an API word (`-dx11`, `-d3d11`, `-dx12`, `-d3d12`,
   `-vulkan`, `-opengl`, any case) — the detected path then stays. The engine version (UE4/UE5) is not told apart: BlackBox and
   the Unreal folder layout decide.
2d. A packed start file (since 1.1.6; Shadowgrounds, Steam 2500): a program without a graphics import, with at most 4 imported
   DLLs and not .NET (the encrypted `Shadowgrounds.exe` has only `.text`/`.rsrc` sections and imports `kernel32.dll`) gets its
   graphics from the import tables of the `.dll` files in the **same** folder (`storm3dv2.dll` → `d3d9.dll`): Direct3D 8–11/DXGI →
   DXVK, OpenGL → OpenGL, DirectDraw → as for the program's own import (`pe_recommend_graphics`); Direct3D 12 and Vulkan of a side
   library are not taken into account. Limits: at most 64 `.dll` files, each a regular file (no links) of up to 256 MiB, no
   subfolders. Applies only when the 2c rules found no engine (e.g. Java with its libraries in `jre/bin` stays on OpenGL). The
   files are read at every start (not from the cached scan); the player's graphics choice wins as always. Diagnostics
   `runtime.stage 889` = the graphics `PE_IMPORT_*` bits found beside it (0 none), +1000 when the file limit was reached. Before,
   "Automatic" gave this game wined3d ("no DirectX"); DXVK works.
2e. Engine rules of the night 2026-11-16 (since 1.1.8; items 20 and 22 of research/PEERS_2026-11-16.md —
   ideas of PC5's `pc5_library.c`/`pc5_source.c` and Playden's `game_probe.cpp`/`game_settings.cpp`, code written anew;
   `runtime.stage 890`):
   - **NW.js / RPG Maker MV and MZ** (`nw.dll`, `nw_elf.dll`, `nw.pak` or `package.nw` — file or folder — beside the program): WebGL
     through ANGLE's Direct3D 11 → DXVK, and the arguments get `--single-process --in-process-gpu --no-sandbox --disable-gpu-sandbox
     --js-flags=--max-old-space-size=1024` (Chromium starts helper processes, which a PS5 title cannot — the game waited on its
     launch screen: Fear & Hunger, Summer Memories; a 32-bit V8 without the larger limit runs out at ~124 MiB of heap). A word the
     player already has (`--js-flags=…` by its name) is not repeated; the player's own `--single-process` = nothing is added. On a
     runtime with the `chromium_memory` capability (`.21`) also `[debug] env PW_CHROMIUM_MEMORY=1` (item 7: freed pages beside
     guarded ones cleared and `STATUS_COMMITMENT_LIMIT` — for these games only), unless the profile names the variable.
   - **CEF** (`libcef.dll` beside the program, not NW.js; app 1.1.14): an app's embedded Chromium also starts helper processes
     (`--type=utility`, `--type=renderer`) — the arguments get `--single-process --in-process-gpu --no-sandbox --disable-gpu-sandbox`
     (without NW.js's V8 limit, graphics unchanged), `PW_CHROMIUM_MEMORY=1` as above; the player's own `--single-process` = nothing.
     `runtime.stage 890` = 6. Antstream Arcade: without it CEF crashed on an SRW lock at `0xC`.
     Since 1.2.0 (C39 P0) a CEF game also gets a **`libcef.dll` proxy** (the real library as `libcef_pcgl_real.dll`,
     `src/cef_proxy.c` + `pe_helpers/cef/`): it adds the one-process switches inside `cef_initialize`/`cef_execute_process`, also
     when the CEF app does not read its command line; from Chromium 138 on without `--single-process` (one renderer:
     `--renderer-process-limit=1`, the same words in the arguments). Before verify, update, move and uninstall the real library is
     put back. Off: `[debug] env PW_CEF_PROXY=0`. Since 1.2.4, with "Helper processes" the proxy stays but without the one-process
     mode: Chromium keeps its processes, the GPU stays in the game's process and off (`--in-process-gpu`, `--disable-gpu`,
     `--disable-gpu-compositing`; log `ps5pcgl-cef: 10`) — a helper process has no display and no Vulkan (runtime `.30`). Since 1.2.5
     this mode also writes Chromium's log (`--enable-logging`, `--log-severity=info`); since 1.2.7 to the debugger only
     (`--log-file=NUL`): the lines reach the runtime log through `OutputDebugString`, masked there. The `ps5pcgl-chromium.log` file
     of 1.2.5/1.2.6 carried an Epic exchange code and user name from the page's console — removed. `runtime.stage 898` = the `CEF_PROXY_*` code
     (0 unchanged, 1 installed, 2 updated, 3 restored, 4 stale copy removed, 5 no library, 6 foreign file) + 10 off
     + 100 Chromium 138+; `runtime.failed 898` = errno.
   - **FNA without FNA3D** (`FNA.dll` beside, no `FNA3D.dll`: FNA before 2020 draws only with OpenGL) and **MonoGame DesktopGL**
     (`MonoGame.Framework.dll` and `SDL2.dll`, no `SharpDX*` library — the DirectX build has one) → OpenGL.
   - **Ren'Py** (`runtime.stage 890` = 12) → OpenGL (Zink). The program must have both `renpy/` and either `lib/windows-*` or
     `lib/py*-windows-*` directories beside it. The rule also works after a handoff to the player in that `lib/` subfolder.
     The check skips symbolic links and examines up to 256 entries in `lib/`. The player's graphics choice wins.
     In Steam 877360, `pygame_sdl2` loads `opengl32` at run time. DXVK gave “No matching GL pixel format available” and
     Zink worked. Versions 7.4+ and 8 with this layout get the same hint and still need a console trial. Check the engine
     version and selected renderer in the game's `log.txt`. OpenGL fits `gl2`. For `angle2` using Direct3D, try DXVK.
     The presence of `libEGL.dll` and `libGLESv2.dll` alone is inconclusive. Both runs of 877360 loaded them.
     The `py*` folder prefix also gives no indication of the active renderer.
   - **SIL** (FTL: the `SIL_WINDOWS_USE_` settings' names in the program) → OpenGL even when the program imports Direct3D (on DXVK it
     quit right after setting up video); the program is read only when the imports leave the API open (no graphics import, or
     OpenGL beside Direct3D), up to 16 MiB.
   - **Watcom** (a 32-bit program with a `BEGTEXT` or `DGROUP` section: Fallout 1/2) → `[runtime] cpu = translator` unless the
     player chose the CPU: Watcom's runtime reloads FS, and on the native WoW64 CPU the reloaded selector's base is not the thread's TEB.
   - **OpenGL only** (since 1.2.0; console test 2026-11-16: ARMA: Cold War Assault Remastered, GOG, `Remastered\PoseidonGame.exe`,
     SDL + OpenGL 3.3): a 32- or 64-bit program whose imports name `OPENGL32` and none of `d3d8`, `d3d9`, `d3d10*`, `d3d11`, `d3d12`,
     `dxgi`, `ddraw` → OpenGL, with no Direct3D 12 hint from a `d3d12.dll` name in the file (a statically linked SDL lists its
     renderers) or from the Agility SDK beside it. Before, "Automatic" took the Direct3D 12 path (DXVK + VKD3D) and an empty
     `opengl32` (`No matching GL pixel format`, a read at address 0). Every engine rule above comes first (Unity: 112 Operator's
     `UnityPlayer.dll` imports only `OPENGL32` yet needs Direct3D 11 — DXVK); the player's graphics choice wins. `runtime.stage 890` = 11.
   - **Unity bootstrap** and **known starters** (`pe_launch_instead`, in `pe_select_launch` and for the Epic/GOG manifest's program;
     the player's choice wins): a program beside `UnityPlayer.dll` without its own `<stem>_Data` folder starts the player as a child
     process (SUPERHOT.exe → SH.exe) — the one other program of the folder whose `<stem>_Data` holds Unity's data
     (`globalgamemanagers`, `data.unity3d`, `mainData`, `Managed/`, `il2cpp_data/`) is chosen; two such or none — unchanged. For this
     the installation's file list holds, besides `.exe` files, `UnityPlayer.dll` and those data files. `PlayGTAIV.exe` (the Rockstar
     Games Launcher stub), `LaunchGTAIV.exe`, `LaunchEFLC.exe` → `GTAIV.exe` / `EFLC.exe` beside them; since 1.4.8 `Control.exe` → `Control_DX11.exe`.
   - **UDK**: the `EULAAccepted` key ([GAME_LAUNCH.md](GAME_LAUNCH.md) §2, step 7).
2f. Game recipes (since 1.1.8; item 24 — data from PC5 v2.3.13 `recipes[]`, `known_games[]`, `program_versions[]`,
   `installer_keys[]` (LGPL-2.1+) and prospero-win-profiles `2db551b` (MIT); the `recipes[]` table in `src/game_launch.c`): a recipe
   matches the profile's start file name (any case; since 1.4.5 a generic name only together with the file's traits: architecture,
   size, version resource), a file beside it, or a Steam appid; at every start, the player's choices win.
   | Game | File / condition | Recipe |
   | --- | --- | --- |
   | Age of Wonders III | 32-bit `AoW3.exe` (Steam 226840, by file name outside Steam) | Automatic offline play uses the adjacent `AoW3Launcher.exe` to create a missing guest profile. With a usable profile or no launcher, the game starts with `-profile "GUEST" -offline`. See the exceptions below. |
   | GTA IV: Complete Edition | `GTAIV.exe` | `commandline.txt` beside it when missing (`-availablevidmem 1536 -nomemrestrict -norestrictions -width/-height` of the desktop `-refreshrate 60 -fullscreen`, one per line); `d3d9.weakRenderTargetFlushHint = True` |
   | GTA: San Andreas | `gta_sa.exe`, `gta-sa.exe` | `d3d9.asyncSmallReadback = True`, `d3d9.padVsOutputs = True`, `dxvk.numCompilerThreads = 4` |
   | Black Mesa | `bms.exe` or Steam 362890 | `-oldgameui` (the 2020 Qt menu is a shared Direct3D texture DXVK cannot create without `VK_KHR_external_memory_win32`) |
   | Splinter Cell: Conviction | `Conviction_game.exe` | Windows 7 (`AppDefaults`; its system check refuses Windows 10) |
   | Pro Evolution Soccer 6 | `PES6.exe` beside | installer keys `HKLM\Software\[Wow6432Node\]KONAMIPES6\PES6`: `installdir` (the folder, trailing `\`), `lang_e/f/g/i/s/p` by `dat/<c>_text.afs` (the first when none), key `1.0` |
   | Gears of War: E-Day | `GoWEDay-Steam.exe` | 6144 MiB of DXVK memory |
   | Heroes of Might and Magic IV | `HEROES4.EXE` | GDI graphics (DirectDraw and GDI on one window); since 1.2.0 with `wine_d3d_config` also `WINE_D3D_CONFIG=renderer=no3d,VideoMemorySize=2048` |
   | Deus Ex: Mankind Divided (since 1.4.6) | `DXMD.exe` next to `Tobii.EyeX.Client.dll` | Wine requests an initial reservation of 896 GiB of virtual address space (`PW_PS5_HIGH_RESERVE_GB=896`). A profile value takes precedence. The size refers to virtual addresses, not physical RAM. |
   | Icewind Dale II (since 1.4.6) | `IWD2.exe` next to `icewind2.ini` | With `wine_d3d_config`, use WineD3D on Vulkan for DirectDraw. OpenGL showed alternating menu and loading frames. A manual graphics choice takes precedence. |
   | STRETCHER.MEN | `stretchermen.exe` | `-dx11` (unless the arguments name an API) |
   | Dying Light (since 1.4.8, [#15](https://github.com/sysophelper-droid/ps5pcgl/issues/15)) | `DyingLightGame.exe` beside `rd3d11_x64_rwdi.dll` | Direct3D 12 graphics (DXVK's `d3d11` draws, which the game loads itself). Xbox pad: the list by file name in `game_pad_known_executable` |
   | Control Ultimate Edition (since 1.4.8, [#13](https://github.com/sysophelper-droid/ps5pcgl/issues/13)) | `Control_DX11.exe` beside `renderer_rmdwin7_f.dll` | Direct3D 12 graphics, as above. The starter `Control.exe` → `Control_DX11.exe` beside it (2e) |
   | CONTROL Resonant (since 1.4.9, [#14](https://github.com/sysophelper-droid/ps5pcgl/issues/14)) | `CONTROLResonant.exe` | only with runtime `.44` or later: Direct3D 12, a driver and `d3d12core.dll` of its own ([RUNTIME_44.md](RUNTIME_44.md)), `PW_CHILDREN=1`, `DXVK_CONFIG=dxgi.maxDeviceMemory=6144`. The first start writes `renderer.ini`: FSR with frame generation, 1129×635 → 1920×1080 |
   | Alan Wake 2 (since 1.4.9, [#12](https://github.com/sysophelper-droid/ps5pcgl/issues/12)) | `AlanWake2.exe` | as above and `VKD3D_DISABLE_EXTENSIONS=VK_EXT_mesh_shader` (all five variables, so no `LC_ALL`). `renderer.ini`: 1280×720 → 1920×1080. Both games: the profile's own lines win, `PW_GAME_FIXES=0` or graphics other than Direct3D 12 turns all of it off |
   | Resident Evil 3 with Seamless HD (since 1.2.0) | `bio3hd.asi` beside it | only with `wine_d3d_config`: Wine's own Direct3D (WineD3D) on Vulkan instead of DXVK — `WINE_D3D_CONFIG=renderer=vulkan,VideoMemorySize=2048` |
   | Baldur's Gate II (since 1.2.0) | `BGMain.exe` | only with `wine_d3d_config`: `WINE_D3D_CONFIG=renderer=vulkan,VideoMemorySize=2048` (graphics from the detection) |
   | Call of Juarez (since 1.2.9) | `CoJ.exe` beside `ChromeEngine3.dll` | “View: whole Wine desktop” while the profile says “Game window” (bit `RECIPE_VIEW` 256): the Java window before DXVK left a small shown view and the PS5 driver stopped the pointer and mouse look there |
   | [BeamNG.drive #8](RUNTIME_42.md) | `BeamNG.drive.x64.exe` next to `crashrpt.dll` | Adds a missing `-nocrashreport` unless `-crashreport` is set. With x64 CEF 150 and helpers, keeps high reservation relocation, leaves the Wine address width at its default and asks the browser to host GPU and network services. Experimental, risk of console restart. Since 1.4.8 by default: helper processes, `PW_CPU_CORES=6` and `-gfx vk`. `PW_CHILDREN=0` in the profile's variables turns them off (the “Child processes” switch does not for this game). `-gfx` in the arguments or graphics chosen by hand turns `-gfx vk` off. A core count of the player's own wins. `Bin64/BeamNG.drive.x64.exe` starts in place of `BeamNG.drive.exe` (2e). Before the first start the app writes the game's settings into the prefix: 1920×1080 (or the profile's smaller desktop), Low quality, online features and telemetry off. Settings files that exist are not changed. |
   | Death Stranding (since 1.4.3) | `DeathStranding.exe` (Epic build; not the generic `ds.exe`) | env line `PW_PS5_VIRTUAL_LIMIT=1` (bit `RECIPE_ENV` 512) unless the profile names `PW_PS5_VIRTUAL_LIMIT` itself: the address space the game is told of ends where the title can map (Wine 1260 in runtime `.37`, [RUNTIME_37.md](RUNTIME_37.md) §6); since 1.4.4 also the line `PW_PS5_HIGH_RESERVE_SHIFT=1` (each line on its own: a profile with `PW_PS5_HIGH_RESERVE_SHIFT=0` turns off only that one): fixed reservations beyond the title's address space are moved by one offset below its limit (Wine 1266 in runtime `.38`, [RUNTIME_38.md](RUNTIME_38.md)); an older runtime ignores both variables |
   | Death Stranding from Steam and Director's Cut (since 1.4.5) | Steam 1190460 and 1850570 (any start file); outside Steam (Epic: Director's Cut) `ds.exe` only with the file's traits: 64-bit PE, 8–2048 MiB, its version resource's `ProductName` or `FileDescription` holds "DEATH STRANDING" (any case; `pe_version_string`) | the same two env lines as above (bit `RECIPE_ENV` 512, each yields to the profile); other `ds.exe` files (no version resource, another product name, smaller, 32-bit) do not match. The traits of the non-Epic builds are assumed from the engine (Decima) — not checked on a Steam/DC copy (host tests on synthetic PEs) |

   **Age of Wonders III (local 1.6.0 candidate).** On a fresh prefix, the Steam game handed control back to the launcher.
   With automatic settings and Steam Online off, the launch screen now prompts you to choose **Guest** and press **Play**
   in the launcher. The app starts the launcher without adding the guest arguments. The launcher creates the profile
   and hands the game back to the app. The app runs `AoW3.exe` immediately with the supplied arguments and working
   folder. This hand-off applies once and leaves the saved launch settings unchanged.

   On each launch the app checks `drive_c/users/prospero/Documents/My Games/AoW3/Profiles/GUEST[OFFLINE]` in the
   prefix for two nonempty regular files, `GUEST[OFFLINE].APS` and `GUEST[OFFLINE].APD`. The check ignores letter
   case and follows no symbolic links. The app never creates or edits the guest files. With both files present,
   subsequent starts go straight to the game. GOG, Epic and local copies use the same file name rule.

   The app keeps the player's start file. Choosing `AoW3.exe` itself by hand works like the automatic choice, including the
   guest setup. On Steam so do saved arguments identical to the automatic ones (`-profile "GUEST" -offline`), e.g. typed
   from the advice for 1.5.1. Other custom arguments (even an empty override), a command that specifies a profile or online/offline mode, and
   Steam Online all disable automatic guest setup and the guest arguments. A manually entered `-offline` still passes
   through. To clear a launcher choice saved by an older build, restore automatic file and argument selection.

   A recipe's DXVK memory (2048–6144 MiB) replaces the 4096 MiB of `DXVK_CONFIG=dxgi.maxDeviceMemory=…`; a recipe's `dxvk.conf`
   lines go with the budget into `<prefix>/drive_c/.ps5pcgl-dxvk.conf` (`DXVK_CONFIG_FILE=C:/.ps5pcgl-dxvk.conf` — an env line's
   value cannot hold `DXVK_CONFIG`'s `;`), followed by the game's own `dxvk.conf` of its working folder (DXVK reads that one only
   without `DXVK_CONFIG_FILE`). The profile's own `DXVK_CONFIG` stays (the file without the budget), its own `DXVK_CONFIG_FILE`
   turns the recipe off. The WineD3D recipes (RE3 Seamless HD, Baldur's Gate II, HoMM IV's renderer — since 1.2.0, item 24 rest and
   B27) work only with a runtime declaring `wine_d3d_config` (`.23`): without it the RE3 recipe does nothing and the others write
   no line (the game as on `.22`). The player's graphics choice turns a recipe's renderer off. Bit `RECIPE_WINED3D` = 128 in
   `runtime.stage 894`.
2g. WineD3D modes and runtime `.23` switches (since 1.2.0; night 2026-11-16/17, PEERS B27, C31, C36,
   C39; the idea of the modes from PC5 `pc5_profile_text_at`, the code written anew):
   - **"WineD3D on Vulkan"** („WineD3D na Vulkanie”, `graphics` 5): Wine's own Direct3D 8–11 and DXGI (`dll_overrides
     d3d8,d3d9,d3d10core,d3d11,dxgi=b`, `graphics = dxvk` — no Zink) and `[debug] env WINE_D3D_CONFIG=renderer=vulkan`; **"2D only
     (DirectDraw)"** („Tylko 2D”, `graphics` 6): `graphics = gdi` and `WINE_D3D_CONFIG=renderer=no3d`. A 32-bit program also gets
     `,VideoMemorySize=2048` (PC5's rule: an older game misreads 8 GiB in 32 bits); a 64-bit one does not. Only the player's choice
     or a recipe, never the detection. The line needs the capability **`wine_d3d_config`** (bit 30, runtime `.23`): an older title
     refuses the whole name, so without it the app writes no line, "WineD3D on Vulkan" becomes WineD3D on OpenGL (`graphics =
     opengl`) and "2D only" plain GDI (the editor shows a note). The profile's own `WINE_D3D_CONFIG` line wins (no second one);
     without the capability it is left out too. The value follows the title's grammar (`prospero_env_wine_d3d_config`, editor
     error code `PROSPERO_ENV_D3D_CONFIG`): 1–3 items separated by `,`, each once — `renderer=vulkan|gl|no3d`,
     `VideoMemorySize=256–16384` (MiB, no leading zero), `csmt=0|1`. A manual example for Romance of the Three Kingdoms XI (DXVK,
     DirectDraw movies): `WINE_D3D_CONFIG=renderer=vulkan,VideoMemorySize=2048` in "Environment variable". `runtime.stage 896`:
     1 vulkan, 2 no3d (+10 with `VideoMemorySize`), 3 runtime without `wine_d3d_config`, 4 no free line, 5 the profile names the
     variable itself.
   - **Chromium games** (NW.js and CEF, rule 2e) also get `PW_SMALL_SECTIONS=1` (C36: small anonymous sections in direct memory
     instead of shm objects, of which there are ~405) and `PW_SAFE_SUSPEND=1` (C31: a suspended thread never stops inside Wine's
     locks) — each only while the DXVK budget, `LC_ALL` and the VKD3D line still fit after it; the launcher hand-off
     (`PW_HANDOFF`, two lines) comes after them for NW.js games (an NW.js game hands nothing over), while a CEF program (it may be a
     launcher) keeps it before them, as on `.22`. Never `PW_SMALL_SECTIONS=1` next to `PW_CHILDREN=1` (multi-process Chromium shares
     unnamed sections with its children, and a small section lives only in the title's memory — C36). The profile's own line wins
     (`=0` turns one off). Without a capability: an older runtime ignores both variables. Every other game — nothing.
   - **"Helper processes"** („Procesy pomocnicze”, record v13, a "Runtime options" row shown only with the capability
     **`child_processes`**, bit 29, C39): `PW_CHILDREN=1` as the first line after the profile's own lines. An NW.js/CEF game with
     this option then does not get the one-process words (`--single-process …`; NW.js keeps only the V8 limit). Without the
     capability: nothing (the profile's own `PW_CHILDREN` line is left out too), the words stay.
   - **"DXVK"** (record v14, a row of "Runtime options" shown only with the capability **`dxvk3`**, bit 31, C37): `Default (2.6.2)`
     or `3.1.1 (test)`. With 3.1.1 and DXVK graphics the app copies `<runtime>/dxvk3/{x64,x86}/{d3d8,d3d9,d3d10core,d3d11,dxgi}.dll`
     into the prefix's `system32`/`syswow64` at every start (`src/dxvk_select.c`, atomic writes, marker
     `drive_c/windows/.ps5pcgl-dxvk3` with sizes and digests); every other start — also of other graphics or on a runtime without
     `dxvk3` after a rollback — gives the template's 2.6.2 back (thin prefix: removes its own copies). A file that is neither the
     template's nor 3.1.1 (the game's own `d3d9.dll`) blocks the change (one DXVK version per architecture). A game without the
     choice is not read. The title's profile does not change. A failure never stops the start. `runtime.stage 901`: 1 3.1.1
     copied, 2 2.6.2 put back, 3 as asked, 4 foreign file, 5 runtime without `dxvk3`, 6 the game does not draw through DXVK; +10 when
     3.1.1 was chosen and used; `runtime.failed 901` = errno.
     From 1.4.4 (O10, partly): the marker is not written again when its text would not change — a start that changes nothing
     does not rewrite the marker (no write and no `fsync`; a `.new` file left by an interrupted start is still removed); every start still reads and compares the files. Deferred (backlog): a quick path from file
     metadata (`/data` is nullfs over bfs; no console evidence yet) and durable ordering (folder `fsync` before an older digest
     or the marker goes away).
   - The other `.23` switches — only through "Environment variable" (or the `game_fixes` data, item 40): `PW_REAL_NETTABLES=1`
     (B34: real network tables — Blur, RE Engine games, Slay the Spire; `=0` turns off the default-on fix 1143),
     `PW_THREAD_PRIORITY_CEILING=1` or `701`–`767` (B31), `PW_SAFE_SUSPEND=0` (way back from the system call return fix),
     `PW_XINPUT_HID=1` (B32: the Xbox pad also as HID), `PW_DIR_WATCH=1` (B30, budget `PW_POLL_BUDGET_US`), `PW_FD_LOANS=0` and
     `PW_PARK_LOCKED=0` (B30, ways back), `PW_WOW_RETIRED_FLUSH=0` or `2`–`65536` (B29, way back), `PW_WINDOW_ORDER=0` (B35, way
     back), `RADV_PS5_*` (B25/B26, ways back). `PW_MEDIA_GE` (C40) does not exist in `.23` (no patch reads it) — do not set it.
   - **A helper started before the game** (C39 P4, Playden's `[helper]` idea, written anew; a title with the fork's C39 P4 patch —
     `native/pw_children_helper.c`): `PW_HELPER=C:/steam/steam.exe` and optionally `PW_HELPER_READY=[seconds:]path` (below
     `drive_c`, `/` for `\`, parts of `[A-Za-z0-9._+-]`, no spaces, `.`/`..`; seconds 1–120, 30 by default). The title starts the
     program before the game as a process of its own without a window or GPU (the helper processes' path: `pw_child.elf` through
     elfldr) and waits for the ready file (`ok` = ready, `failed…` = the helper gave up); the game always starts. The app keeps both
     lines only next to `PW_CHILDREN=1` ("Helper processes" or the profile's own line, so only with `child_processes`) and in the form
     the title takes; otherwise it leaves both out (bit 256). An older title takes and ignores them (`PW_` family). There is no Steam
     helper for TF2/Portal 2 (see [RUNTIME_23.md](RUNTIME_23.md) C39).
   - `runtime.stage 897` = bits: 1 `PW_SMALL_SECTIONS`, 2 `PW_SAFE_SUSPEND`, 4 `PW_CHILDREN`, 8 option on without
     `child_processes`, 16 no line for `PW_CHILDREN`, 32 one-process words left out (helper processes), 64 a switch left out (no room),
     128 helper lines kept, 256 helper lines left out (no `PW_CHILDREN=1` or the wrong form); from 1.4.5 also
     512 `PW_SUD=1`, 1024 `PW_CPU_CORES`, 2048 one of them without a free line ([DENUVO.md](DENUVO.md)).
2h. Game fixes from Proton's community knowledge (since 1.2.0; night 2026-11-16/17, PEERS C40 —
   data from umu-protonfixes `9466f1e`, BSD-2-Clause, read with the `ast` module, nothing of it is executed; mapping and deny-lists
   after MihawkOS `docs/PROTON_GAME_KNOWLEDGE.md`): table `assets/game_fixes.tsv` → `src/game_fixes_data.h`
   (`python3 scripts/game_fixes_gen.py`, `--check` in `make test`), module `src/game_fixes.c`. Key: the store's id — Steam app id,
   GOG product id (`gog-game.bin`), Epic appName (`epic-game.bin`); local games have no rows. At every start:
   - **variables** of `[debug] env` only in the title's families (`PW_ DXVK_ MESA_ GALLIUM_ ZINK_ RADV_ VK_ VKD3D_`), at most 2 per
     game, only for the graphics they act on (`DXVK_` with DXVK/D3D12, `MESA_`/`GALLIUM_`/`ZINK_` with OpenGL/WineD3D, `VKD3D_` with
     D3D12 and `vkd3d_env`; any with `auto`) — after the profile's lines, before the engine rules' lines, keeping room for the DXVK
     budget, `LC_ALL` and VKD3D's line; never `LC_ALL` (the game profile decides), `PW_CHILDREN`, `PW_CHROMIUM_MEMORY`, `DXVK_CONFIG*`;
   - **DLL load orders** appended after the graphics table (`dll_overrides`, at most 180 B); never the graphics table's libraries,
     `opengl32`, `winevulkan` (`vulkan-1` only `=b`), XInput, Steam, Wine's core, `amd_ags_x64`, NVIDIA; a native-only entry (`=n`) only when the
     DLL is beside the start file or in the prefix's `system32`/`syswow64`; the player's "Wine ddraw" wins (`ddraw=b` last);
   - **words** of the arguments (a row as a whole; left out when its first word is already there), after the player's words,
     before the engine rules' words (`-force-d3d11`, `--rendering-driver`, BlackBox `-dx11` see them); none when the player chose
     the arguments or the graphics or a recipe (2f) has words; GOG games get none (the line is the FileTask's and the
     player's words, `gog_launch_line`);
   - **registry** (the prefix's `user.reg`/`system.reg`) before the recipe (the recipe wins on the same value); including the Windows
     version of the winetricks verbs `winxp`/`win7`/`win10`… (`HKCU\Software\Wine` `Version`).
   Order: the player's profile > recipe (2f) > table > engine rules (2e). Off for one game: the line `PW_GAME_FIXES=0` in
   "Environment variable" (the title ignores it); registry values written before stay in the prefix until it is reset. Hand rows (source `manual…`, kept by `extract`): the `.23` switches per game —
   today `PW_REAL_NETTABLES=1` for Slay the Spire, RE2, RE3, RE7, RE Village, DMC5, MH Rise (B34). Skipped categories (winetricks
   verbs, Proton switches, Linux host steps, conditional code, GOG/Epic files keyed by a Steam app id — they need umu-database) with
   counts in the table's header. `runtime.stage 900` = bits: 1 env, 2 DLL, 4 words, 8 registry, 16 off (`PW_GAME_FIXES=0`), 32 a row
   did not fit, 128 the game has rows, 256 a native-only DLL not there, 512 a row gave way to the profile/recipe/player's choice;
   `runtime.failed 900` = errno of a registry write. No ids, no names.
3. No usable option → heuristic over the installation's `.exe` files: skips tools, game role > launcher >
   blocked, shallowest, largest, alphabetical. `confidence = 1`, `launch_index = -1`.
4. Working directory: from the option (exact spelling from the installation); `.` = the game directory; directory
   missing from the installation or an unsafe path → the exe file's directory and `working_dir_fallback = 1`;
   no `workingdir` → the exe file's directory.
5. Arguments: control characters → spaces, trimmed; quotes unchanged (prospero-win syntax validation
   is done by the profile generator in WP-F).

Returns `0` (chosen), `1` (nothing to launch), `-1` (`EINVAL`, e.g. `prefer_arch ∉ {0,32,64}`).

## 2. Game profile (`game_profile`)

### Fields

| Group | Fields |
| --- | --- |
| Start | `executable`, `arguments`, `working_dir` (relative to the game directory, `/`), `unwrapped` (copy without SteamStub), `arch` (32/64/0) |
| Graphics | `graphics`: `auto`, `dxvk`, `opengl`, `gdi`, `d3d12`, from record v13 also `wined3d` (5, "WineD3D on Vulkan") and `2d` (6, "2D only") — 2g; `ddraw`: `GAME` (the game's DirectDraw library / Wine default), `WINE` (Wine's built-in ddraw, `dll_overrides ddraw=b`) — player's choice only, record v2 |
| Runtime options | `runtime` (record v3): `desktop_width × desktop_height` (0×0 = 1920×1080, otherwise 320–3840 × 200–2160), `scaling` (fit/integer/stretch), `view` (game window / whole desktop), `show_fps`, `cpu` (automatic / native / translator — 32-bit games only), `thread_scheduling`, `shared_input`, `fast_clock`, up to 5 × `env` (`NAME=VALUE`, rules below); `wine_debug` (record v6, outside the v3 block): “Wine diagnostic log” 0 = Off, 1 = Basic, 2 = Detailed (below); `wine_channels` (record v10): “Custom Wine channels” (below) |
| Controls | `input_mode`: `XINPUT` (“Xbox controller”), `DUALSENSE`, `KEYBOARD_MOUSE` (“Keyboard and mouse”), `MIXED` (“Mixed”); `preset`; `buttons[17]`, `stick_keys[8]` (sticks × 4 directions), `mouse_stick` (none/left/right), `mouse_speed` 1–20,000 px/s (default 1200), `deadzone` (sticks) and `trigger_deadzone` (L2/R2) 0–50 % (default 0 = the game's zone), `rumble` 0–100 % (default 100) — record v7 |
| Library | `favorite`, `last_played` (UTC, 0 = never) |
| Helper processes | `children` (record v13): 0/1 — `PW_CHILDREN=1` with the capability `child_processes` (2g) |
| DXVK | `dxvk` (record v14): 0 the default 2.6.2, 3 DXVK 3.1.1 in the prefix with the capability `dxvk3` (2g) |
| Cloud (Steam Cloud, Epic, GOG Cloud) | `cloud_off` (record v4) and `cloud_on` (the `<stem>.x.bin` sidecar, flag 8 of byte 29; 1.4.3): “Cloud sync” = Default (both 0: the value of Settings → Game defaults → “Cloud saves”, on by default) / On (`cloud_on` 1) / Off (`cloud_off` 1). Off: launch without downloading saves before start and without uploading after the session ([STEAM_CLOUD.md](STEAM_CLOUD.md)). App 1.4.2 reads a game with `cloud_on` as on (its record has `cloud_off` 0) and skips the sidecar. The manual sync from the game details always works. |
| 120 Hz output | `refresh` (record v12, only 0/1 on disk) and the `<stem>.y.bin` file (1.4.4): “120 Hz output” in Runtime options = Default (`refresh` 0: the value of Settings → Game defaults → “120 Hz output”, off by default) / On (`refresh` 1, the record's byte as before) / Off (`GAME_REFRESH_OFF` 2 in memory only: record 0 + `<stem>.y.bin`). Details below (“120 Hz output”). |
| Denuvo and CPU cores | `sud` and `cpu_cores` (the `<stem>.d.bin` file, 1.4.5): “Denuvo: direct system calls” Off/On (`PW_SUD=1`; a game refused only as Denuvo starts on runtime `0.2.0-ps5pcgl.39` or later) and “CPU cores” Auto/4/6/8 (`PW_CPU_CORES=N`, independent of the Denuvo option) in Runtime options, every runtime (the `PW_` family). The file has the shape of `<stem>.y.bin` (`"PS5GPRD\0"`, u8 `sud` @28, u8 `cpu_cores` @29, bound to the record file @24/@32); 1.4.4 and older never open it, so after a rollback both options are off. Presets do not carry them. Details: [DENUVO.md](DENUVO.md). |
| Switch controller in game (test) | Since 1.4.6 each game has its own `pad_switch` (0 by default, 1 when enabled). Presets preserve each game's choice without copying it between games. Enabling writes a separate `<stem>.h.bin` file (56 B, same layout as the final `<stem>.y.bin`, `"PS5GPRH\0"`, version 1, u8 1 @28, zeros @29–31). The app checks the game ID, file CRC @20, record CRC @24 and record file identity @32. A missing or invalid file means off. Version 1.4.5 ignores this file and saving in that version invalidates the choice even if the record bytes stay the same. Disabling or resetting removes the file. |
| Steam emulation | `steam_mode` (record v5): 0 = “Automatic” (Steam client when the game checks the `steam_api.dll` signature — `PE_IMPORT_SIGNATURE_CHECK` + `steam_api` import), 1 = “steam_api library” (replaced by gbe), 2 = “Steam client (steamclient)” ([STEAMWORKS_LAYER.md](STEAMWORKS_LAYER.md) “steamclient mode”) |
| Game language | `language` (record v8): index into the “Game language” list from Settings (`steamworks_language_choice`), 0 = “Default” (the global setting); the language actually used is chosen by the fallback (see “Game language” below) |
| Status | `compat` (Unknown/Works/Issues/Unsupported) + `reason` + `compat_note` (Polish), `drm` |
| Detected | `detected` (exe, arguments, directory, arch, graphics, DRM, compatibility, SteamStub variant and app id, imports, confidence, role, note) |
| Overrides | `overrides`: `EXECUTABLE`, `ARGUMENTS`, `WORKING_DIR`, `GRAPHICS`, `INPUT`, `COMPAT` |

Button order and `scePadRead` masks match the prospero-win `[input]` keys (report §4.3):
`cross 0x4000, circle 0x2000, square 0x8000, triangle 0x1000, l1 0x400, r1 0x800, l2 0x100, r2 0x200,
l3 0x2, r3 0x4, up 0x10, down 0x40, left 0x80, right 0x20, options 0x8, create 0x1, touchpad 0x100000`
(`game_button_token`, `game_button_mask`). The stick keys `left_stick_up … right_stick_right` are the names from
PC5 patch 0003 — the WP-F generator emits them only when the runtime supports them.

Bindings (`uint16`): `0` none, `1–254` Windows virtual-key code, `0x100/0x101/0x102` mouse
buttons. Tokens (`game_binding_token`/`game_binding_parse`) are exactly the prospero-win values:
`a–z`, `0–9`, `f1–f24`, `space enter escape tab backspace shift ctrl alt pause pageup pagedown home end
insert delete up down left right semicolon equals comma minus period slash backquote lbracket backslash
rbracket quote`, `vk:0xNN`, `mouse_left|mouse_right|mouse_middle`, `none`.

### “Game profile” („Profil gry”) choices (file, parameters, working directory)

Setters for the editor (`game_profile_set_executable/arguments/working_dir`, NULL = “Automatic”): a player value sets
the bit `GAME_OVERRIDE_EXECUTABLE/ARGUMENTS/WORKING_DIR` (the bits exist since v1, so older builds respect them),
“Automatic” clears the bit and restores the value from the last detection (without a detection — an empty string, the launch will determine it).
The player's file must be a normalized `.exe` path (the list in the editor comes from the installation manifests); the file's `arch`
(32/64, from the PE header at listing time) is saved together with it, and launch preparation takes the architecture
from the analysed image of that file anyway. **A working directory without its own choice follows the file**: for the detected file — the folder
from the Steam launch option, for another file — its own folder (`""` = the file's folder in the generator). The same is done by
`game_profile_reset_overrides` on every new detection. Parameters “Restore from Steam” (Steam games; other games: below)
= the launch option's parameters from the detection. The detection (`detected`) always describes the file from Steam (with another player file, its architecture is read
separately by launch preparation).

### Rows per provider (1.4.3)

The game profile is provider-neutral: Steam-only rows and texts are seen only by Steam games ("Steam emulation" also by
local copies of Steam games); other games get their provider's texts or generic ones. Logic:
`app_shell_game_profile_shown` / `_logical` / `_visible` (visible row number ↔ `APP_GP_*`; a new row added to the enum
goes through this mapping on its own) and `app_shell_profile_provider` (index of the `[PROVIDER_COUNT]` text tables in
`ui_screens_system.c`). Test: `tests.test_ui_screens` "profile-providers" (full console state for a Steam, Epic, GOG and
local game: every label drawn, no "Steam" text beyond the loading screen).

| Row | Providers | Label before | Label now | Provider-specific texts |
|---|---|---|---|---|
| Executable | all | Executable | unchanged | help: Steam launch options / Epic Games manifest / GOG task / file detected in the folder; list: "chosen from Steam/the Epic Games manifest/the GOG task at launch", "detected at launch" |
| Launch arguments | all | Arguments | Launch arguments | automatic value: "From Steam: …" / "From Epic Games: …" ("Epic Games' own only") / "From GOG: …" ("GOG's own only") / "Detected: …"; Square: "Restore from Steam" / "Clear" / "Restore detected"; keyboard: "From Steam" / "Detected" / none |
| Working folder | all | Working folder | unchanged | help and list: Steam option / the file's folder (Epic) / GOG task folder / detected folder; folder row "from Steam/from Epic Games/from GOG/detected" |
| Graphics, DirectDraw, Controls, Runtime options, My presets | all | unchanged | unchanged | — (generic texts; "My presets" only with the presets feature) |
| Cloud sync | Steam, Epic, GOG | Cloud sync | unchanged; hidden for local games (no cloud) | help: Steam Cloud / Epic Games cloud / GOG cloud |
| Steam emulation | Steam; local with `steam_api`/Steamworks in the detection or with a choice | Steam emulation | unchanged; hidden for Epic and GOG | — (Steam-only row) |
| Game language | all | Game language | unchanged | help: Steamworks and language files / `-epiclocale` / GOG language version / regional settings; list: "Steam language versions" only for Steam |

Runtime options and Controls have no Steam texts (checked by the same test). **Launch arguments** is one record field for
every game (`arguments`, bit `GAME_OVERRIDE_ARGUMENTS`, no format or version change — 1.4.2 reads and writes this field
the same way, no `<stem>.x.bin` file). The 1.4.2 compatibility covers the arguments field, not the whole profile: a local game
started by a `.bat` batch file (1.4.3, `local_batch`) has a target the 1.4.2 reader does not accept (`.exe` paths only; it
refused the whole record as damaged). So `game_profile_save` writes the record without the `.bat` paths (empty executable
and detected executable, no `GAME_OVERRIDE_EXECUTABLE` bit) and keeps the `.bat` target in the `<stem>.x.bin` file, version
4 (flags @29, paths after the header; described at `sidecar_encode`). After "Restore" 1.4.2 reads the profile (the player's
arguments stay) and starts its own default file; once 1.4.2 saves the profile, the `<stem>.x.bin` file no longer matches it
and 1.4.3 detects the target again. Epic Games and GOG arguments: the field holds 511 bytes, but the whole command line
with the platform's arguments (account, language, GOG task) may have at most 512 bytes — a longer one stops the launch with
the message "Launch arguments are too long…" (the row's help says so). Automatic: the detected arguments — for Steam the launch options (replaced by the
player's arguments), for Epic Games and GOG empty, because the platform adds its own at every launch (account, language,
GOG task arguments) and the player's are appended after them; for local games the arguments detected in the folder (e.g. a
GOG task), usually none. Compatibility tests: `tests.test_game_profile`
`test_launch_arguments_are_one_field_for_every_provider_and_stay_readable_by_1_4_2` and
`test_local_batch_targets_keep_the_profile_readable_by_1_4_2` (a reader built from `git archive v1.4.2 src`).

### 4:3 desktops and Windows system language

In **Game profile → Runtime options → Desktop resolution**, 1024×768, 1152×864 and 1280×960 follow 3840×2160.
The default remains 1920×1080. **Fit (keep aspect)** preserves 4:3 with side bars on a 16:9 display.
Changing the resolution keeps the selected scaling mode. The `test_four_three_desktops_fit_in_fork` test
checks all three `[display] desktop` values with `scaling = fit` in the fork parser.

**Windows system language** is available for every provider when the runtime advertises `game_locale`.
Cross opens the list, left/right cycles the choices and Square restores **Follow game language**. By default Wine
uses the language selected in the game profile, falling back to the app language. The separate choices are English,
Polish, German, French, Spanish, Italian, Russian, Japanese, Simplified or Traditional Chinese and Korean.
This changes only `LC_ALL` at Wine startup. The language the store passes to the game and the files it downloads stay the same.

Your own `LC_ALL` entry takes priority. The choice leaves all editor rows free. At launch the app adds the variable
only if it fits within the five-line limit. A full recipe such as the one for Alan Wake 2 keeps all five lines.
The game stores the choice in `<stem>.l.bin` (56 bytes, row number @28, CRC and record binding as in `.h.bin`).
The record version stays at most 15. Older apps ignore the file and saving in one invalidates the choice. Presets leave it alone.

### Environment variables `[debug] env`

The rules of the pinned parser (prospero-win v0.2.0 `debug_env_field`; the fork's patches do not change them) are in a single header
`src/prospero_env.h` (no link dependencies), used by the record (`game_profile_validate`), the editor (`app_shell`,
bridge) and the generator (`runtime_profile_render`): name `[A-Z0-9_]{1,47}` starting with `PW_ DXVK_ MESA_ GALLIUM_ ZINK_
RADV_ VK_` (and `VKD3D_` — VKD3D-Proton's switches, e.g. `VKD3D_DISABLE_EXTENSIONS`; written only for a runtime with `vkd3d_env`, `.16`+,
left out for an older one; since 1.1.8 also one name outside the families: `LC_ALL` with a locale name `[a-z]{2,3}(_[A-Z]{2})?(.UTF-8)?` —
written only for a runtime with `game_locale`, `.21`+, left out for an older one; since 1.2.0 also `WINE_D3D_CONFIG` with wined3d's
settings (grammar in 2g) — only for a runtime with `wine_d3d_config`, `.23`+; `PW_CHILDREN` is left out without `child_processes`), never `PW_QPC_TSC_*` or the title's variables (`PW_VK_BATCH`, `PW_INPUT_SHARED_FAST`, `GALLIUM_DRIVER`), `DXVK_HUD`/
`GALLIUM_HUD` only with the FPS counter off; value `[A-Za-z0-9_+\-,.=:/]{1,95}`; at most 5 lines, each name once.
`game_profile_set_env(slot, "NAME=VALUE" | NULL)` replaces/appends/removes (list without gaps) and returns a
`PROSPERO_ENV_*` code for the editor message. Rule compatibility with the parser (both parsers: v0.2.0 and the fork's) is checked by the test
`test_env_rules_of_the_editor_match_the_runtime_parser_exactly` (`tests/test_runtime_prospero.py`) on 40 candidates.

A line the app reads itself (1.2.0, item 33a of research/PEERS_2026-11-16.md): `PW_STEAM_INPUT=off|auto|full`
(also `0|1|2`) — the game's Steam Input map for gbe_fork (`steam_input_policy`, [STEAMWORKS_LAYER.md](STEAMWORKS_LAYER.md) "Steam Input
map"). Off by default (built-in list: No Man's Sky → `auto`); the runtime gets the line unchanged and ignores it.
A second such line (item 33b, local games): `PW_LOCAL_STEAM=1|0` (also `on|off`) — `1` gives an owned copy of a Steam game the
gbe layer (written into the copy's folder), `0` puts back a layer written earlier; without the line the copy is not touched
([STEAMWORKS_LAYER.md](STEAMWORKS_LAYER.md) "Local copies of Steam games").
As of 1.6.0 the app reads `PW_STEAM_LOBBY=1|0` (also `on|off`) and omits the line from the profile sent to the runtime.
The value `1` allows a local lobby with gbe networking disabled, and `0` restores the refusal. With no line, only
Ale & Tale Tavern (2683150) gets lobbies. See [local lobbies in offline mode](STEAMWORKS_LAYER.md).
Lines read by the app and skipped by the runtime as well: `PW_CEF_PROXY=0` (no `libcef.dll` proxy, 2e) and `PW_GAME_FIXES=0`
(no rows of the fixes table, 2h).

### Wine diagnostic log (`[debug] winedebug`)

The “Wine diagnostic log” („Log diagnostyczny Wine”) row in “Runtime options” (←/→ or ✕: Off → Basic → Detailed) saves the level
in the profile (`wine_debug`, record v6 — only when different from Off). The generator turns it into
`[debug] winedebug = <channels>` (`game_wine_debug_channels`), which the prospero-win title sets as this game's `WINEDEBUG`
in place of its own `err+all,+loaddll,+process`:

| Level | `WINEDEBUG` |
| --- | --- |
| Off | no key — the title's channels `err+all,+loaddll,+process` |
| Basic | `err+all,+seh,+loaddll,+process` |
| Detailed | `warn+all,+seh,+loaddll,+process,+file,+module` |

Wine syntax is `class+channel`: `err+all`/`warn+all` enable the class for all channels (a bare `err` would be a channel
name), and both levels keep the title's `+loaddll,+process`, because `winedebug` replaces its whole list. The value we
write satisfies `prospero_winedebug_check` (`[a-z0-9_+\-,]{1,95}`, narrower than the title's parser: `[A-Za-z0-9_+\-,=.]{1,127}`).
`WINEDEBUG` in `[debug] env` is still rejected (name family) — this row is the only way. The key goes into the
`.profile` file only with the runtime capability `wine_debug` ([GAME_RUNTIME.md](GAME_RUNTIME.md)); without it the editor shows
the note “The installed runtime does not support this option…”, and the game starts with the title's channels. Log: the title's `ps5log`
stream and `/data/prospero-win/logs/session-N.log` (last 8 sessions, 2 × 1 MB each). `+seh` and `+file` greatly increase
the number of lines (WoW64 reports `80000026` callback exceptions many times per second), so with the log on the editor
reminds the player to turn it off after diagnosis.

**Custom Wine channels** (2026-10-30, requested 2026-10-29). The “Custom Wine channels” row under “Wine diagnostic log” (✕
opens the keyboard, □ removes the list) accepts a custom channel list, e.g. `+reg,+seh` or `warn+all,+d3d`. The editor
and the UI bridge check it with `prospero_winedebug_check` (only `[a-z0-9_+\-,]`, 1–95 characters — the limit of the
`RuntimeLaunchSpec.winedebug` field; otherwise a message under the keyboard and the list does not reach the profile). A set list
**wins over the level** (`game_profile_wine_channels`: custom list, otherwise the level's channels, otherwise no key); the level
row then shows “Custom channels”. An empty list restores the level. The list goes into `[debug] winedebug` under the same
rules as the level (only with the `wine_debug` capability). The list's content does not go into diagnostics or app logs.

### Presets

| Input | `xinput` | `wasd-mouse` | `arrows` |
| --- | --- | --- | --- |
| Mode | Xbox pad | Keyboard and mouse | Keyboard and mouse |
| Left stick | pad | W / S / A / D | arrows |
| Right stick | pad | mouse cursor | mouse cursor |
| ✕ ○ □ △ | pad | space, c, r, e | enter, escape, space, backspace |
| L1 R1 | pad | q, f | pageup, pagedown |
| L2 R2 | pad | right, left mouse button | right, left mouse button |
| L3 R3 | pad | shift, middle button | —, middle button |
| D-pad | pad | 1 2 3 4 | arrows |
| Options / Create / Touchpad | Start / — / Back | escape / tab / m | escape / tab / — |

Xbox pad (`xinput` and the pad part of `MIXED`) since runtime `0.2.0-ps5steam.22` (fork 0073, [RUNTIME_22.md](RUNTIME_22.md)): the
touchpad's click is **Back** (View), and **Create does not reach the game** — it opens the console's capture menu and only serves
the title's combinations (Options + Create, Create + △). Before (up to `.21`, as upstream v0.2.0) Create was Back and the touchpad
Guide. DualSense and PlayStation (DualShock 4) modes are unchanged: Create/Share and the touchpad as on a PlayStation pad on a PC.

`game_profile_apply_preset` changes the mode and mapping, it does not touch the dead zone or speed.
`MIXED`: the pad works as XInput, and assigned buttons send keys/mouse — requires support
in the runtime (WP-F decides about emitting it; a physical USB keyboard and mouse work in every mode).

### Detection vs user overrides

`game_profile_apply_detection(profile, {image, launch, stub, unwrapped, steam_api_present})` saves
`detected` and refreshes **only** the fields without an override bit (`arch` goes together with `executable`). Controls
without the `INPUT` bit get the default preset from the detection (below); with the `INPUT` bit (any change in the editor)
they are never changed. `game_profile_reset_overrides(bits)` clears the bits and restores the detected values
(controls → default preset from the detection, dead zone and speed default).

### Default controls (`game_profile_preset_for_imports`)

Games without XInput do not see the prospero-win pad (Kao the Kangaroo 2000: DirectDraw + DirectInput, in the runtime
log `inputs=0`). Without an `INPUT` override, detection chooses the `arrows` preset (Keyboard and mouse:
arrows, Enter, Esc …) when the imports of the chosen exe (together with the copy without SteamStub and a shipped `ddraw.dll`):

1. do **not** contain XInput, `mscoree` (.NET loads everything dynamically), Direct3D 9/10/11/12, DXGI or
   Vulkan — otherwise always `xinput`;
2. and contain DirectDraw or Direct3D 8 (an old game), **or** DirectInput with no graphics
   import at all (D3D, DXGI, DirectDraw, OpenGL, Vulkan).

In every other case (also no detection, no imports, OpenGL + DirectInput) `xinput` stays.
The rule is deliberately cautious: a missing XInput import by itself means nothing (Unity/Unreal and SDL load
it dynamically), and a game with DirectInput and modern graphics usually supports XInput too. The player's choice
(`INPUT` bit) always wins; there is no “Automatic” for controls in the editor — deleting the profile
restores the rule.

### Default pad: chosen per game (runtime `0.2.0-ps5steam.3`)

A profile **without a player choice** (no `INPUT` bit) with the `xinput` preset is the “default pad”
(`game_profile_input_default`). It is not saved as DualSense. In `mode = dualsense` XInput sees no pad
(runtime .3 report), so XInput-only games (most of them, e.g. Mini Thief, OTXO) would lose the pad. That is why
`game_profile_input_mode(profile, dualsense)` gives DualSense **only** when the runtime declares the `dualsense` capability
(PC5 patch 0004) **and** the last detection found native DualSense support in the game (`game_profile_dualsense_native`,
mask `GAME_DUALSENSE_SIGNALS` in `detected.import_flags`) or the game is on the known list (`game_pad_known`);
in other games — the Xbox pad (`xinput`). Signals (2026-10-27, after Trine 2 — the mere presence of a library is no longer enough):

| Signal | Source | Flag |
| --- | --- | --- |
| SDL with the HIDAPI PS5 driver (SDL2 ≥ 2.0.14, SDL3) | marker `SDL_JOYSTICK_HIDAPI_PS5` in a shipped `SDL2.dll`/`SDL3.dll` or in the exe (statically linked SDL) | `PE_HINT_SDL_PS5` |
| Sony pad library (`libScePad*.dll`, PlayStation ports on PC) | import or file in the installation | `PE_IMPORT_SCE_PAD` |
| Unity Input System with the DualSense layout | `DualSenseGamepadHID` in `Unity.InputSystem.dll` (`*_Data/Managed/`) | `PE_HINT_UNITY_DUALSENSE` |
| Rewired with DualSense | `DualSense` (ASCII/UTF-16) in `Rewired_Core.dll` | `PE_HINT_REWIRED_DUALSENSE` |
| Known games list | `game_profile_pad_known` (2026-10-29: also by `.exe` file name for every provider — `GoW.exe`, `Spider-Man.exe`, `tlou-i.exe`, `RiftApart.exe`, `GhostOfTsushima.exe`, `HorizonForbiddenWest.exe`; God of War from Epic) and `game_pad_known`: DualSense — Sony ports (God of War 1593500, Spider-Man Remastered 1817070, The Last of Us Part I 1888930, Returnal 1649240, Ratchet & Clank: Rift Apart 1895880, Ghost of Tsushima 2215430, Horizon Forbidden West 2420110); always Xbox — Trine 2 (35720) and since 1.4.8 Dying Light (`DyingLightGame.exe`) | — |

The bare files `SDL2.dll`/`SDL3.dll` (`PE_IMPORT_SDL`), `Unity.InputSystem.dll` (`PE_HINT_UNITY_INPUT`) and
`Rewired_Core.dll` (`PE_HINT_REWIRED`) are still recorded in the detection, but they do not decide: an old SDL2 sees DualSense as
a generic joystick (Trine 2: right stick = L2 axis). We also do not count `hid.dll`/`setupapi.dll` or `UnityPlayer.dll` alone.
The flags go into the detection's `import_flags` (bits 18–26; older builds ignore them — `detected_ok` does not check masks),
so the record does not change version. Previously saved profiles (without the new bits) immediately return to the Xbox pad; a game
with real DualSense support will regain it at the next launch preparation (new detection). The default keyboard for old games (`arrows`) and every player choice stay unchanged (an old DirectDraw game
with SDL still gets the keyboard). An explicitly chosen DualSense on a runtime without the capability → XInput (`input_fallback`), and the editor
shows under the mode row “The installed runtime does not support DualSense mode: the game will get an Xbox controller (XInput).”.

The editor (“Game profile” → “Controls”) has an **“Automatic”** item in the mode: without a player choice the row shows
“Automatic: DualSense” / “Automatic: Xbox controller” / “Automatic: keyboard”, and the game details “DualSense
(automatic)” etc. The first change of controls saves the mode the editor was showing; choosing “Automatic” clears
the `INPUT` bit and restores the game's default controls (`game_profile_reset_overrides(INPUT)`, also when merging the editor's
save with the profile on disk). Changing only graphics/DirectDraw/runtime options leaves the controls automatic.

Detected compatibility is never “Works” (downloaded ≠ launchable). Rules (first match):

| Condition | `compat` / `reason` | Note |
| --- | --- | --- |
| no exe file | Unsupported / `NO_EXECUTABLE` | `niewspierane: brak pliku wykonywalnego Windows` (unsupported: no Windows executable) |
| chosen file is a DLL | Unsupported / `NO_EXECUTABLE` | `niewspierane: wybrany plik jest biblioteką DLL` (unsupported: the chosen file is a DLL library) |
| machine other than x86/x64 | Unsupported / `ARCHITECTURE` | `niewspierane: nieobsługiwana architektura procesora` (unsupported: unsupported CPU architecture) |
| anti-cheat role or anti-cheat import | Unsupported / `ANTICHEAT` | `niewspierane: anti-cheat` (unsupported: anti-cheat) |
| Denuvo (since 1.0.18): sections `.xtext`, `.xcode` and `.srdata` together (`PE_HINT_DENUVO`; Planet Coaster, Marvel's Midnight Suns — online activation in the real Steam client) | Unsupported / `ANTICHEAT` | `niewspierane: Denuvo (wymaga aktywacji w kliencie Steam)` (unsupported: Denuvo (needs activation in the Steam client)) |
| external launcher (role or Ubisoft import) | Unsupported / `LAUNCHER` | `niewspierane: wymaga zewnętrznego launchera` (unsupported: requires an external launcher) |
| SteamStub not removable and no copy | Unsupported / `STEAMSTUB` | `niewspierane: SteamStub 2.1 (x86)` (unsupported: SteamStub 2.1 (x86)) etc. |
| everything else | Unknown | `.NET`: `aplikacja .NET: Wine Mono jest w runtime z .NET (0.2.0-ps5steam.4), starszy go nie ma` (.NET application: Wine Mono is in the runtime with .NET (0.2.0-ps5steam.4), older ones lack it) |

DRM: `UNSUPPORTED` (anti-cheat/Denuvo/launcher) > `STEAMSTUB_UNWRAPPED` (a copy exists) > `STEAMSTUB` >
`STEAMWORKS` (`steam_api(64)` import or file in the installation) > `NONE` (exe analysed) > `UNKNOWN`.

### Game language (default, override, automatic fallback — 2026-10-28)

Reason: DiRT Rally crashed after the logo with `language=polish` (the game has no `pol` files); with English it works completely
(research/DIRT_RALLY.md). The Steam client never gives a game a language outside its list.

- **Requested language**: the profile's `language` (≠ 0) → otherwise “Settings → Game language” (`GameLaunchOps.language`,
  `download_set_language`) → otherwise the console language (`steamworks_language_resolve`).
- **Game languages** (mask `steamworks_language_bit`, 30 gbe languages; 0 = unknown):
  - Steam: the appinfo lists `common/languages` (value ≠ `0`/`false`) and `common/supported_languages` (the language block, provided
    `supported` ≠ `false`/`0`) — `download_parse_languages` / `download_app_languages` (a separate PICS query for the appinfo
    text at game start, `GameLaunchOps.app_languages`) — plus the `config/language` attributes of Windows depots (without
    `lowviolence`) with English added (`steamworks_languages_of_depots`: English sits in the base depots).
    The list from the last online start goes to `<game>/.ps5steam/languages.bin` (16 B: `"PS5LNG1\0"`, u32 mask, u32 source
    `GAME_LANGUAGES_APPINFO|DEPOTS`) — offline start and the choice in the profile use it without network.
  - Epic: the manifest and launch data have no language list (install tags are not languages) → mask 0.
- **Fallback** (`steamworks_language_effective`): the requested language when the game has it or the list is unknown; otherwise English;
  without English — the game's first language in the order of the Settings list. Reason `STEAMWORKS_LANGUAGE_*`: 0 chosen, 1 list
  unknown, 2 English, 3 the game's first language; UI note `steamworks_language_note`: “Polish unavailable — English”.
- **One result everywhere**: gbe `configs.user.ini language=` and `supported_languages.txt` (the game's languages + the one used; list
  unknown → all gbe languages), `-epiclocale` for Epic games, depot choice (`download_game_language`: profile override
  via `DownloadConfig.game_language` + depot mask; `steam_depot_select` still falls back to English as a safety
  net and never takes the “first” language depot — such a depot could overwrite base files with a translation).
  Launch report: `GameLaunchReport.language`, `language_reason`, `language_note`; diagnostics `runtime.stage 858` =
  reason × 4 + source, `depot.stage 4235` (fallback reason at depot choice), `depot.failed 4236` (CM list error) — without
  language or game names.
- **API for the UI**: `game_launch_languages(ops, id, network, &GameLanguageInfo)` (worker thread) — mask, source, the profile's
  choice, requested/used language, reason, note and the `choices` list (Settings indices in their order; all of them when the list is
  unknown; the player's choice is always on the list) + “Default” (0). Saving the choice: `game_profile_set_language` +
  `game_launch_profile_edit` (merged with `language`), then `download_game_language_changed(dm, id)` (size and update
  state of this game recomputed — another language may add a depot). `game_launch_language_choice` = the
  `DownloadConfig.game_language` hook.

### 120 Hz output (default for games and the game's choice, 1.4.4)

Up to 1.4.3 “120 Hz output” was per game only (Yes/No: `refresh` 1/0). From 1.4.4 Settings → **Game defaults** has a
**“120 Hz output”** row (Off — the default / On; `UiPrefs.refresh_120`), and the game's row has three values:

| Value in Runtime options | `GameProfile.refresh` | Stored | Effect |
|---|---|---|---|
| Default (On/Off) | `GAME_REFRESH_DEFAULT` 0 | record 0 | the value of Settings (the brackets show which one applies) |
| On | `GAME_REFRESH_120` 1 | record 1 (v12, as before) | 120 Hz |
| Off | `GAME_REFRESH_OFF` 2 (in memory only) | record 0 + `<stem>.y.bin` | 60 Hz, also with the global On |

**A rollback to 1.4.3 loses nothing 1.4.3 knows.** The new data lives only in files 1.4.3 and older never open; the formats 1.4.3
reads are byte for byte those of 1.4.3:

- The global “120 Hz output”: a separate file **`ui-hz.bin`** (24 B: `"PS5UIHZ1"`, u32 version 1, u8 `refresh_120` @12, zeros up to
  @19, CRC-32 @20) beside `ui-perf.bin`; `ui-perf.bin` stays version 1/2. Absent, corrupt or newer `ui-hz.bin` = Off.
  Each settings file is written on its own: a failure of `ui-prefs.bin`/`ui-perf.bin` does not skip `ui-hz.bin` (nor the other way
  round), and a file whose write failed stays pending and goes out with the next settings save.
- A game's Off: the file **`<stem>.y.bin`** (56 B: `"PS5GPRY\0"`, u32 version 1, size, appid, CRC, the record's CRC @24, u8 2 @28,
  the record file's identity @32 — bound like the `<stem>.x.bin` sidecar, which stays version 4). It counts only beside that very
  record file with `refresh` 0; foreign, unbound (an older app saved the record, even byte for byte) or beside `refresh` 1 =
  Default. The record holds only 0/1 on disk (the encoder writes Off as 0, the decoder refuses 2).
  **Save order of Off (1.4.5 — without the crash window of 1.4.4):** first a **pending** `<stem>.y.bin` version 2 (64 B: the CRC of
  the record about to be written @24; byte @29 bit 0 = the replaced record was Off; the replaced record file's identity @32 and its
  CRC @56, zeros @60..63), then the record, then the final `<stem>.y.bin` version 1 bound to the new record file, last the sidecar.
  Version 2 counts (a) beside that same, never replaced record file — its state before the save (bit 0), or (b) beside a record
  with the new CRC whose file was made at most 10 s after the pending file (the save stopped after the record) — Off. An older app
  saving the record later (even byte for byte) is outside that window: Default. 1.4.4 reads version 2 as foreign (Default). A crash
  or a failure at any step leaves the old or the new state, never Default in between: a failed pending write fails the save before
  the record (nothing changes), a failed final write keeps the pending file (still Off, `profile.stage` 10, the save succeeds). A
  choice other than Off: the record, then the removal of `<stem>.y.bin`; a failed removal does not abort the save (`profile.stage`
  9; the leftover is bound to the replaced record file, so unused). **"Restore defaults" (profile reset):** the record, the
  sidecar, then `<stem>.y.bin` — when only that last removal fails, the reset succeeds (`profile.stage` 9; the file is bound to a
  file that no longer exists).
  "Clear data of uninstalled games" also removes `<stem>.x.bin`, `<stem>.y.bin` and their `.tmp` copies; a `profiles` directory
  that is a link is refused (nothing is removed through the link, files are removed relative to the opened directory), and a game
  that left only files beside a record is found and removed (1.4.5).

After “Restore” 1.4.3 reads the whole profile (a local game's `.bat` target, the frame limit, “Cloud sync: On”, 120 Hz On) and every
setting of Settings; a game on Off runs at 60 Hz (the same output), and with the global On the games on Default run at 60 Hz as in
1.4.3. When 1.4.3 saves the profile, 1.4.4 reads back everything it saved; only Off, which 1.4.3 does not know, then returns to
Default (the settings of the app that saved last — as with the sidecar).
Migration: profiles from before 1.4.4 without 120 Hz have `refresh` 0, i.e. Default; with the global Off (the default) — 60 Hz as
before. A profile with 120 Hz stays On. Presets (a record without the files beside it) carry only On; a game's Off stays under a
preset without 120 Hz (like the cloud's “On”), a preset with 120 Hz replaces it.

Launch (`game_launch.c`, `runtime19_spec`): the value of Settings arrives through `ops.perf` (bit 11 of `UI_PERF_PACK_ALL`), also
for a game started from its tile before the UI. `[display] refresh = 120` only when the runtime declares `refresh_120` **and** the
effective value (`game_refresh_effective_120`) is On; otherwise no line — the runtime contract is unchanged. The 40 fps “Frame
limit” only with that output: the game's row skips 40 without `refresh_120` or with the effective Off (`app_shell_profile_120`), the
note “40 fps needs 120 Hz output” uses the same, and a launch without it drops the limit (`fps_limit_dropped`) — also Settings' 40
for a game on Default. Tests: `tests.test_game_profile` (`<stem>.y.bin`, the v1.4.3 tag reader: full read and round trip),
`tests.test_game_preset`, `tests.test_game_launch` (`test_120hz_default_follows_the_global_setting_and_the_game_choice`),
`tests.test_ui_bridge` (`ui-hz.bin`; `ui-perf.bin` unchanged), `tests.test_app_shell`, `tests.test_ui_screens` (`settings-games-hz`,
`runtime-hz-default`).

### Memory fix after a crash (1.4.5)

A semi-automatic step for games that, like Death Stranding, make fixed reservations beyond the title's address space (Wine
1260/1266, [RUNTIME_38.md](RUNTIME_38.md)). Back from a session (`game_launch_memory_offer`, before `game_launch_finish`), the
session result screen asks "This game needs a memory fix. Turn it on for this game?" (keys `crash.memory_fix.*`) when all of these
hold:

| Condition | Detail |
| --- | --- |
| short session | the game's session as the Epic/GOG playtime takes it: start = the time in the head of `session-N.log` (without it: the hand-off to the runtime), end = the log's last write (mtime); the end < 180 s after the start (`SESSION_MEMFIX_WINDOW_S`), any session outcome; a late return to the app does not lose the question |
| Wine 1260's refusal in the log | one whole line `wine-ps5: a fixed reservation of … lies beyond the title's address space …): status 0xc0000018` in the last 1 MiB of `session-N.log` (`SESSION_MEMFIX_TAIL`; a line cut by the tail's start and lines > 1024 B are skipped); status 0 (the reservation placed elsewhere) is not enough |
| runtime with Wine 1266 | `0.2.0-ps5pcgl.N` with N ≥ 38 or a version of another shape (private runtime); `ps5steam.N` and `ps5pcgl` < 38 — no question; an unreadable runtime — no question |
| variable not named yet | neither the game profile's env nor the session's `.profile` (a recipe's line, e.g. Death Stranding) holds `PW_PS5_HIGH_RESERVE_SHIFT=` (the player's `=0` too) |
| no answer yet | no `<private>/launch/<stem>.memfix` (a damaged file counts as an answer) |

"Yes, turn the fix on" adds `PW_PS5_HIGH_RESERVE_SHIFT=1`, then `PW_PS5_VIRTUAL_LIMIT=1` to the profile's env (a name the profile
already has stays as it is; the next launch has both variables, Runtime options show them and they can be removed or set to
`=0`); "No, do not ask again" changes nothing. The answer (`ps5pcgl-memfix/1`, `answer=yes|no`, 0600) is written by the bridge's
worker (`JOB_MEMORY_FIX`); the game is not asked again until its profile is reset (`game_launch_profile_reset` removes the file).
When there is no free line for the shift variable (5 env lines), nothing is written (ENOSPC), the screen says a line has to be
freed, and the next such session asks again. "Close" without an answer writes nothing either. Clearing the game's data (the profile
with the fix goes) removes the answer too. Diagnostics `runtime.stage 906`:
1 asked, 2 answered before, 3 runtime without Wine 1266, 4 variable named, 5 runtime unreadable, 6 the refusal is in the log but
the session was not short (or its times are unknown), 10 Yes, 11 No; failure = errno —
never a game's name or the line's addresses. Turning it on by default for every game only after more games without regressions.

### Automatic changes after a session (1.4.5)

When a game's launcher hands off to another program, the app can save a different executable, arguments and working
directory. For Epic games, it also records whether the new program uses the store's arguments. The saved arguments omit
one-time values. The result screen receives codes for the changes successfully saved and displays their fixed labels after
a failed session. Last played, compatibility and the session reason are game information.

At launch the app can restore the detected executable, arguments and working directory if the saved override names a
helper and the hand-off marker names the same file. With the marker absent, the app restores only the executable and
requires all three overrides and a known crash-reporter name. Explicit editor picks for helper executables are saved
alongside the profile in `<stem>.exe.bin` and take precedence. If saving the repair fails, the current launch uses the
detected executable.

The app prepares the prefix, registry, redistributables and graphics choice before launch. The hand-off target becomes known
once the launcher runs. The memory fix requires a player answer and has its own question on the result screen.
See [game launch](GAME_LAUNCH.md) for the flow. The trials are in `GAME_LAUNCH_VERIFICATION.md`.

### Binary record v1–v11 (`<profiles directory>/steam-<appid>.bin`)

Little endian. Header: `"PS5GPRF\0"` @0, u32 version (1, 2 or 3) @8, u32 total size @12, u32 app id @16,
u32 CRC-32 (zlib) of bytes 0–19 and 24–end @20. Body @24: u32 `overrides`; bytes `arch, graphics,
input_mode, preset, mouse_stick, deadzone, favorite, compat, reason, drm, detected_valid` @28–38, byte @39:
v1 — padding `0`, v2 — `ddraw` (0/1);
u16 `mouse_speed` @40; 17 × u16 buttons @42; 8 × u16 sticks @76; u64 `last_played` @92; from @100 strings
(u16 length + bytes, no NUL): `executable, arguments, working_dir, unwrapped, compat_note`; then
`detected`: 8 bytes (`arch, graphics, drm, compat, reason, variant, confidence, role`), u32 imports,
u32 overlay app id, strings `executable, arguments, working_dir, note`. **v3** appends after the detection a runtime-options block:
u16 `desktop_width`, u16 `desktop_height`, bytes `scaling, view, show_fps, cpu, thread_scheduling, shared_input,
fast_clock, env_count` (≤ 5), then `env_count` strings `NAME=VALUE` (u16 length + bytes). **v4** appends after the
runtime-options block (always present in v4, even when default: 12 zero bytes) a `cloud_off` byte (0/1). **v5** appends a
`steam_mode` byte (0–2; written only for a player choice, `cloud_off` is then always present). **v6** appends a
`wine_debug` byte (0–2; written only with the Wine log on, `cloud_off` and `steam_mode` are then always present). **v7**
appends the bytes `trigger_deadzone` (0–50) and `rumble` (0–100) and changes the meaning of the `deadzone` byte @33: 0–50, 0 = the game's/runtime's
zone (no `stick_deadzone` line). Written only when one of the three values differs from 0/0/100. Reading
v1–v6: `deadzone` 20 (the former default, never applied) → 0, above 50 → 50 (above 90 still `EINVAL`),
`trigger_deadzone` 0, `rumble` 100. At most 4096 B.
**v8** appends a `language` byte (0–30; written only when the game language is overridden, the v4–v7 bytes are then always
present); v1–v7 are read as 0 (“Default”). **v9** (2026-10-29, runtime `0.2.0-ps5steam.5`, [GAME_PAD.md](GAME_PAD.md) §7)
appends 5 bytes: `trigger_rumble` (0–100), `trigger_resistance` (0–100), `light_bar` (`GAME_LIGHT_*` 0–7),
`input_switch` (0/1), `switch_preset` (`GAME_SWITCH_PRESET_*` 0–2), and the `show_fps` byte of the runtime-options block may be 2
(“Performance overlay: Extended”, `GAME_FPS_EXTENDED`). Written only when one of them differs from 0; v1–v8
are read as 0, and `show_fps` = 2 in a v3–v8 record is an error (`EINVAL`, an older build would reject it too).
Since 2026-10-30 in-game switching is always on: the `input_switch` byte stays (read and write unchanged, game start
does not read it), and `switch_preset` ≠ 0 alone also requires v9. **v10** (2026-10-30) appends a `wine_channels` string (u16 length
+ bytes, 1–95 characters `[a-z0-9_+\-,]`) — written only when a list is set (the v4–v9 bytes are then always present);
v1–v9 are read as an empty list; an empty string or a disallowed character in v10 → `EINVAL`. An older app rejects a v10
record (`ENOTSUP`, profile read-only) — before rolling the app back, remove the custom channels.
**v11** (2026-10-30, runtime `0.2.0-ps5steam.6`, capability `mouse_wheel`, [GAME_PAD.md](GAME_PAD.md) §8) has the v10 layout,
but the `wine_channels` string is always present and may be empty (u16 length 0). The binding words (17 buttons @42, 8 sticks
@76) may hold the values `0x103`–`0x108` (`GAME_BIND_MOUSE_X1`, `_X2`, `_WHEEL_UP`, `_WHEEL_DOWN`, `_WHEEL_LEFT`,
`_WHEEL_RIGHT`). A v11 record is written only when at least one binding has such a value (the v4–v9 bytes are then always
present); without them the record stays at the lowest version as before (v1–v10). A v1–v10 record with one of these words is an
error (`EINVAL`) — an older build would reject it the same way. **Effects of an app rollback:** an older app (e.g. `14d66c40c5c0`)
reads a v11 record as newer (`ENOTSUP`, `profile.stage 4`, profile read-only, the game's launch refused with a message about
a damaged or newer profile, the editor offers “Restore defaults”) — before rolling the app back, remove the `.6` mouse
bindings in the new one (the profile goes back to v10 or lower). This applies only to games with such bindings.
With `show_fps` = 2 the `env` list has at most 4 variables and no `DXVK_HUD`/`GALLIUM_HUD` (one line is for the DXVK HUD). (The largest possible v4 profile — all strings, 5 variables of 143 B each and the Cloud switch — is 3379 B; test `encode 9 5`.)

Decoding rejects (`EINVAL`) any error in the checksum, lengths, padding, out-of-range values, a
non-normalized path, an `exe` without `.exe`, invalid UTF-8, control characters; version > 11 → `ENOTSUP`; v1–v10 with a binding word `0x103`–`0x108` → `EINVAL`; v10 rejects an empty or invalid channel list; v9 rejects out-of-range values and missing bytes; v8 rejects `language` > 30 and a missing byte; v4 rejects `cloud_off` > 1 and a missing byte, v5 `steam_mode` > 2, v6 `wine_debug` > 2, v7 zones > 50 and `rumble` > 100; v3 also rejects environment variables not matching the runtime rules and out-of-range values.

Version compatibility (like `ui-prefs.bin`): writing chooses the **lowest** version that fits the profile — v1 as long as
`ddraw` and runtime options are default (older builds still read and write the file), v2 with `ddraw = WINE` and default
runtime options, v3 only when a runtime option differs from the default, **v4 only with Steam Cloud
sync turned off** (on — the default — never raises the version; an older build treats a v4 record like any newer one: it will not overwrite it and will not
launch that game until the player turns sync back on or the profile is deleted) (an older build treats a v2/v3 record as a
newer version: it will not overwrite it and will not launch that game until the profile returns to default values in the new build
or is deleted). Choices of file, parameters and working directory do not raise the version (the fields and bits exist in v1).
v1 and v2 records load unchanged (`ddraw = GAME` in v1, default runtime options).

**v13** (since 1.2.0, runtime `.23`): the v12 layout + a `children` byte (0/1, "Helper processes"); the `graphics` byte @29 may hold
5 (`wined3d`) or 6 (`2d`), `detected.graphics` still at most 4. Written only when `graphics` > 4 or `children` = 1; v1–v12 read as
`children` 0, and `graphics` 5/6 in a v1–v12 record is an error (`EINVAL`). An older app (1.1.x) reads a v13 record as newer
(`ENOTSUP`, the profile read-only) — before rolling the app back, choose another graphics mode and turn helper processes off.

**v14** (since 1.2.0, runtime `.23`): the v13 layout + a `dxvk` byte (0 or 3, "DXVK"). Written only when `dxvk` = 3 (v14 with a zero,
1, 2 or 4+ is an error, `EINVAL`); v1–v13 read as 0. App 1.1.x reads a v14 record as newer — before rolling back choose "Default".

### Triggers and the light bar in the game (1.4.5, runtime `.39`)

No change to the record or the profile files (a rollback to 1.4.4 loses nothing). "Triggers: vibration" and "Triggers:
resistance" (record v9, 10–100 % in steps of 10) are the adaptive trigger emulation in Xbox mode since runtime `.5`; since
runtime `.39` (fork 0117) the effect is off while the in-game menu is open and comes back after it, and a pad that comes back
(reconnected, the system's menu) gets it again together with the light bar colour. "Light bar: Match console" with
"Controller light bar" on (Settings → General) means the game's cover colour from the app menu (the `light_bar` line in the
`.profile`, only with `ds_extras`); the profile's own colour wins. Details, flow and diagnostics: [GAME_PAD.md](GAME_PAD.md) §9.

### Store

- `game_profile_store_open(store, directory)` creates the directory (0700) and opens it via `PrivateStore`
  with the `profiles.lock` lock; atomic write (`*.tmp` → `rename`, `fsync`, verification read).
- `game_profile_load`: `0` loaded, `1` missing (returns default values), `-1` (`EINVAL` corrupted or
  belonging to another app, `ENOTSUP` newer version).
- `game_profile_save`: does not overwrite a newer-version record (`ENOTSUP`) or a record larger than
  4096 B (`EFBIG` — we do not know whose it is; removal only explicitly via `game_profile_remove`).
  A corrupted record of the current version may be overwritten.
- No directory enumeration (on purpose): `opendir/readdir/closedir` are not exported by the native libc
  shim (`third_party/native-app/runtime/api-surface.txt`). The game list comes from the installation scan (WP-A).

### Diagnostics `profile.stage`

| `result` | Stage | `error` |
| --- | --- | --- |
| 1 | loaded | 0 |
| 2 | no profile (default) | 0 |
| 3 | record corrupted / unsafe | `errno` |
| 4 | record of a newer version or too large | `ENOTSUP` / `EFBIG` |
| 5 | saved | 0 |
| 6 | save failed | `errno` |
| 7 | detection applied | `compat × 16 + reason` (≤ 54) |
| 7 | (from `game_launch`, every start) pad signals | ≥ 128: mask [GAME_PAD.md](GAME_PAD.md) §4 + 64 (`dualsense` mode) + 128 |
| 8 | removed | 0 |
| 9 | (1.4.4) `<stem>.y.bin` could not be removed — the profile save or reset succeeded, the file is unused | `errno` |
| 10 | (1.4.5) the final `<stem>.y.bin` could not be written — the pending file stays (the game still Off), the save succeeded | `errno` |
| 11 | (1.4.5) `<stem>.d.bin` could not be removed — the profile save succeeded, the file is unused | `errno` |
| 12 | (1.4.6) could not remove `<stem>.h.bin`. The profile save or reset succeeded and the app ignores the stale file | `errno` |
| 21–31 | a "My presets" command (20 + `GAME_PRESET_CMD_*`, [GAME_PRESETS.md](GAME_PRESETS.md) §7) | `errno` or 0 |
| 33 | a preset update wrote games | number of games |
| 34 | a game unlinked from its preset after its own change | 0 |

### My presets (night 2026-11-15, L3)

Named presets of a game's settings (graphics, controls, runtime options, cloud, Steam emulation, Wine log, pad extras, "Game
language") in `<private root>/presets/presets.bin`; games using a preset get each of its updates in their profile (profile
format v1–v11 unchanged). Export/import to `.ps5pcgl` files. Description: [GAME_PRESETS.md](GAME_PRESETS.md).

### Configuration files

Under **Game profile → Configuration files**, select a file and then a line. Cross opens the keyboard, Triangle
adds a line below the selection (or the first line in an empty file), and Square asks you to confirm deletion.
**Save** on the keyboard writes the file immediately. Circle cancels typing. L2 and R2 scroll eight rows at a time.
Options finds up to 64 bytes of text starting on the next line, ignoring ASCII letter case. Search wraps to the
beginning after the last line. Confirm the same query again to find the next match.

- The list covers `.ini`, `.cfg`, `.txt` and `.conf` files in the install folder and under `drive_c/users/<user>/Documents`,
  `drive_c/users/<user>/Saved Games` and `drive_c/users/<user>/AppData` in this game's prefix. Likely settings
  files appear first. The scan skips links, hidden files, launcher data, the registry and known emulator settings.
  It examines up to 8,192 install entries and 4,096 prefix entries, with up to 8 subfolder levels, relative paths
  of up to 383 bytes and 128 results.
- Files can contain up to 64 KiB and 4,096 lines. The keyboard holds 511 UTF-8 bytes. Longer lines stay out of
  the keyboard, and other lines remain editable. The editor supports UTF-8 with or without a BOM and UTF-16LE
  with a BOM (without one only when an ASCII byte pattern is recognizable). In older 8-bit files, edit ASCII.
  The preview displays high bytes as Latin-1 and saving requires keeping them in order. The editor rejects binary
  data and unsupported encodings. It preserves bytes outside the change, including the BOM, spacing, line endings
  and an absent final newline. Inserted lines use the local line ending, defaulting to CRLF. If an edit would leave
  an empty last line and introduce a final newline, the editor refuses it. Delete a preceding blank line first.
- Before the first change the app keeps the original in its private `config-backups/` directory.
  **L1** restores the previous version and **R1** restores the original. Both actions ask for confirmation and
  keep the current file as the previous version. Copies belong to the game, source folder and relative path.
  The editor leaves the profile record format unchanged.
- Close the game and wait for file operations to finish. The `ui-io` worker reserves the queue and excludes
  network writes for each operation. Read-only files cannot be changed. Saving requires a verified backup and
  a comparison of the file on disk with the version you opened. Reopen the file after a conflict. The app writes
  a temporary file in the same directory, reads it back and replaces the target atomically.

**“Verify files” and updates.** If the installation manifest includes the edited file, verification can treat
the change as damage and download the original version. An update can also replace the file. The app does not
reapply your edits. These operations do not repair files in the prefix's user folders, although the game or
save synchronization may change them. Prefer user settings when the game offers a choice.

## 3. Decisions

- Paths in the profile are relative to the game directory (`/`); WP-F turns them into `Z:\…` (prospero-win).
- The copy without SteamStub lies next to the original (`*.ps5steam.exe`); the profile points to it in `unwrapped`,
  and the launcher decides whether to use it after re-checking the licence.
- The control mode changes automatically only according to the cautious rule from §2 (old DirectDraw/D3D8 games
  or DirectInput without graphics imports, without XInput); XInput is sometimes loaded dynamically, so a missing
  XInput import alone is not enough. The player's choice (`INPUT` bit) is never changed.
- DirectDraw (`ddraw`) is not detected — it is a switch for trials on the console (the game's wrapper vs Wine's ddraw).
- (2026-10-25, “Game profile”) The default pad is chosen **per game**: DualSense only for games with native DualSense support
  (SDL2/SDL3, libScePad, Unity Input System, Rewired), because in `mode = dualsense` XInput does not see the pad; the rest — Xbox pad.
  The detection result is visible in the editor (“Automatic: …”) and can always be changed.
- (2026-10-27, runtime `.4`) Default pad: DualSense only with a content marker or from the known games list (Trine 2 →
  always Xbox). Pad tuning in record v7 (`deadzone`, `trigger_deadzone`, `rumble`; Playden's names and ranges).
  D3D12: detection also from the Agility SDK and the `d3d12.dll` name in the exe; without VKD3D a game with older Direct3D falls back to DXVK
  instead of refusing ([GAME_LAUNCH.md](GAME_LAUNCH.md) step 8). Tests: `test_dualsense_default_needs_real_support_and_trine_2_keeps_the_xbox_pad`,
  `test_version_7_record_carries_pad_tuning_and_reads_the_old_dead_zone_default_as_none` (`tests/test_game_profile.py`),
  `test_content_markers_ascii_utf16_case_and_block_boundaries` (`tests/test_pe_image.py`),
  `test_trine_2_old_sdl2_and_bare_input_libraries_keep_the_xbox_pad`, `test_direct3d_12_path_with_vkd3d_and_fallback_without_it`,
  `test_pad_tuning_reaches_a_runtime_04_profile`, `test_media_and_dotnet_registry_reach_existing_prefixes_once`
  (`tests/test_game_launch.py`).
- (2026-10-25) Runtime options (record v3) only with keys of the pinned v0.2.0 parser (`[display]`, `[runtime]`,
  `[debug] env`) — without runtime capabilities; the generator emits `cpu` only for 32-bit games.
- (2026-10-25) Parameters: editor limit 511 bytes (the profile field has 512 B with NUL; the generator and parser allow 512) —
  changing the field to 513 B would break reading records in older builds.
- (2026-10-26) “Steam emulation” (record v5, last row of the “Game profile” hub, ←/→ or ✕, □ = Automatic; the hub
  scrolls like “Runtime options”, 9 rows): steamclient mode for DiRT Rally. Along the way: the editor saved
  “Steam Cloud sync” only in memory — `merge_edit` (`game_launch.c`) did not carry `cloud_off` into the saved
  record; now it carries `cloud_off` and `steam_mode` (test `test_signature_checking_game_runs_with_the_steamclient…`).
- (2026-10-26) “Wine diagnostic log” (record v6, a “Runtime options” row before the environment variables — 14 rows):
  step 4 of the night plan. Research: the prospero-win title **since v0.2.0** has the `[debug] winedebug` key (`pw_game_profile.c`
  `debug_field`, `native/wine64_main.c`: `extra[0]` = `WINEDEBUG`, telemetry record `PW_WINE64 winedebug=`), untouched
  by the fork's patches — checked in the title tree `ad9fb02` (v0.2.0 + 0001–0005) and in the vendored parser. A runtime patch
  and version `0.2.0-ps5steam.4` are therefore not needed; the app accepts the `wine_debug` capability for every runtime version
  `0.2.0` / `0.2.0-*` (`runtime_version_capabilities`), and any other runtime must declare it in its manifest.
  Tests: `test_version_6_record_carries_the_wine_diagnostic_log_level`, `test_wine_diagnostic_log_levels_are_valid_wine_channel_lists`
  (`tests/test_game_profile.py`), `test_wine_debug_is_written_only_for_the_capability_and_both_parsers_take_it`,
  `test_wine_debug_capability_follows_the_runtime_version_or_its_declaration` (`tests/test_runtime_prospero.py`),
  `test_wine_diagnostic_log_reaches_the_profile_only_for_a_runtime_with_wine_debug` (`tests/test_game_launch.py`),
  scenario 73 in `tests/app_shell_harness.c`, `ui_bridge_harness` 2741, views `game-profile-wine-debug(-unsupported)`.
- (2026-10-25) “Steam Cloud sync” (record v4, a row of the “Game profile” hub, ←/→ or ✕): turning it off skips both
  Cloud steps of the launch; description and screen messages in [STEAM_CLOUD.md](STEAM_CLOUD.md). Test
  `tests/test_game_profile.py::test_version_4_record_carries_the_cloud_switch_and_default_on_keeps_the_lower_versions`.

## Steam Online 1.5.0

[Steam Online](STEAM_ONLINE.md) stores mode, visibility and PS5 Home consent separately for each account and game. The default is offline. Profile imports and backups carry none of these settings. An online launch uses the original EXE and Steam API. Four environment entries belong to the helper. CEG requires a fifth, `PW_DEBUG_REGS=1`. Remove conflicting overrides before launching. The game keeps its prefix and saves.
