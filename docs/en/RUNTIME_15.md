# Runtime `0.2.0-ps5steam.15` — game fixes from PC5 and Playden

[Polska wersja](../RUNTIME_15.md)

Status: 2026-11-03, **deployed to the console** (HTTP: 1950 files sent, 2293 unchanged) with app 1.0.13 / `6fab424b4910`; waiting for trials R1–R11. Before: `0.2.0-ps5steam.14`
([RUNTIME_14.md](RUNTIME_14.md)). Survey: PC5 v2.2.2 (`bornaradusin/PC5`, series 0001–0117, about 95 Wine patches) and
Playden's runtime (`leolobato/prospero-win` `7cccb5d`, kit 0.18) against our series; the earlier survey:
research/RUNTIME_PEERS_2026-10-27.md.

| Fork patch | What |
| --- | --- |
| 0042 | 60 Wine patches (1001–1060) from PC5 and Playden, content unchanged (authorship kept, each with a “Ported … from …” line); `tools/build_wine_ps5.sh` rebuilds the PE modules they change |
| 0043 | the title sets `OPENSSL_ia32cap=:~0x20000000` for every game (OpenSSL 1.0.2–1.0.2k in UE 4.13–4.21 games crashes on a CPU with the SHA instructions), as Proton does (PC5 0025) |
| 0044 | the title starts from the newest `/mnt/sandbox/PPSA99995_<NNN>` with its `eboot.bin` instead of always `_000` (Playden `c290606`: games started once, then “runtime not at” until the console restarted) |
| 0045 | the pad answers a game's pop-up and launch window: Cross and the D-pad also go as “dialog keys” (Enter, arrows; the title's side from PC5 0013, input type 5, as 4 is the mouse wheel) + Wine **1062** (PC5 0911 + 0979 on our `ps5drv.c`: only to a dialog box or Nixxes' launch window, Spider-Man Remastered); Wine **1061** (PC5 0994 on our `fd.c`: a parked file that exFAT on USB renumbered is taken by its name instead of `STATUS_FILE_DELETED`) |
| 0046 | the game gets `WM_DEVICECHANGE` when the pad connects or disconnects: a counter in the title's sink (`pw_wine_pad_changes`) + Wine **1063** (Playden 0984, upstream #734, on our `ps5drv.c`); a UE4 game did not find the pad again after it reconnected |
| 0047 | sub-page protection: with 16 KiB host pages a 4 KiB page made read-only or inaccessible beside a writable one stayed writable — Wine **1064–1065** (PC5 0974/0975, upstream #718/#739) and **1066–1068** (Playden's later fixes 0987–0989: a hot host page keeps the union of protections — Darkwood 5 fps; no report beside a code page — Slay the Spire 2; the kernel's own writes succeed — `ReadFile`/`ERROR_NOACCESS`; a hot write reported only with `PW_SUBPAGE_REPORT=1`); emulators that recompile code (DuckStation) |
| 0048 | sound over 8 channels: the mixer takes every Windows speaker position and folds the height speakers into their sides (7.1.4 spatial audio, CRIWARE; PC5 0039); `wineps5` reports an HD Audio device path (Splinter Cell: Conviction's system check; PC5 0063); `wineps5.prx` is shipped from our build from now on; host test `test_pw_audio_mix` |
| 0049 | a game's launcher hands its game over: Wine **1069–1071** (PC5 0923/0931/0995) — with `PW_HANDOFF` (a file) and `PW_HANDOFF_DIR` (the game folder) a Windows program in that folder started by another (not a helper: crash reporters, installers, updaters, settings tools, CEF) is written to the file (path, command line, working folder) and the process ends; **1072** (ours): `PW_HANDOFF_DIR` may be a Unix path (a profile's env takes no backslash). The app makes the handed program the start file (§3) |
| 0050 | the controller for games that read it through DirectInput or winmm's joystick calls, or Windows.Gaming.Input: Wine **1073** (PC5 0477: a WGI Gamepad and RawGameController read through xinput's Unix library — Unity's input, Deep Rock Galactic Survivor), **1074** (PC5 0926: controllers 0–3 where the title keeps more players, `pw_wine_pad_at`; ours keeps controller 0, which the patch falls back to), **1075** (PC5 0927: a DirectInput joystick as Windows shows an Xbox 360 controller, `IG_` path, winmm through DirectInput), **1076** (PC5 0933: listed as an XInput device — Batman: Arkham Knight). Only a connected controller (xinput mode) is published; keyboard and dualsense modes unchanged. `dinput`, `dinput8`, `windows.gaming.input` built (`PE_MODULES`) |

Component: **OpenAL Soft 1.25.2** (LGPL-2.1+, release `openal-soft-1.25.2-bin.zip`, sums in `UPSTREAM.json` `components.openal_soft`) —
`OpenAL32.dll` in the template (`system32` x64, `syswow64` x86); existing prefixes get it on the version change (the
`drive_c/windows` files). Wine has no `openal32`: a game that imports it without shipping it ended with `c0000135` (Playden
`7a9640a`). A game's own copy beside the program wins.

Component: **DXVK 2.6.2-prospero3** (`mpereiraesaa/dxvk` `4228f2e`, Zlib) with PC5's DXVK patches **0001–0006** (sharing
textures between d3d9 and d3d11 within the process, a shared render-target surface that can be sampled, a window-message filter
that skips a window already gone, the video memory budget follows `dxgi.maxDeviceMemory` — the app's `DXVK_CONFIG` (§3), a video
device's shared textures), built by `scripts/runtime04_pe.py dxvk-build` (MinGW GCC 13.2, meson 1.3.2; two builds byte for byte the
same): `d3d8`, `d3d9`, `d3d10core`, `d3d11`, `dxgi` (x64 `system32`, x86 `syswow64`) **replace** the template's prospero2 file for file
(`UPSTREAM.json` `components.dxvk`, patches in `third_party/prospero-win/patches/dxvk/`).

RADV: **`libvulkan.prx` built from source** in place of the release's (whose PS5_Mesa revision is unknown), as PC5 v2.2.2 does:
`mpereiraesaa/PS5_Vulkan` `8aee3af` (its `tools/setup-native-dependencies.sh`, `tools/build-radv.sh release`), its pinned
`mpereiraesaa/PS5_Mesa` `01d7057` with PC5's **RADV 0001–0008** applied as one commit (`3244c92`, fixed names and dates), linked by the
fork's `tools/link_radv_prx.sh` (`build_wine_ps5.sh --radv`). The patches: a newer window's picture takes the display (0003: Clickteam
Fusion menus — Chronicles of the Wolf, Aggelos 2: black screen with music) but only one that covers the owner's (0005: Blade & Sword's
movie window) and an older window takes it back from one left behind (0007: Ruined King's resolution change); a long run of timestamps
is split (0006: Marvel's Spider-Man Remastered lost the device after its launch window); `PW_PC5_STRETCH=1` (0001), `PW_PC5_HIGH_REFRESH`
(0004/0008: 120 Hz output where the title declares it, or `=1` — a profile `[debug] env` line) and the GPU-busy counter (0002, for an
overlay) as PC5. `scripts/runtime_build.py radv` (the `ps5steam-radv` image, volume `ps5steam-pc5-radv`; archive
`fe9e297b…`, rebuilt the same); `UPSTREAM.json` `wine_ps5.radv`, patches in `third_party/prospero-win/patches/radv/`.

Zink: **`win/mesa-zink` (`opengl32.dll`, `libgallium_wgl.dll`, both architectures) from Playden's PS5_Mesa `4778ff0`** in place of
the release's `e4607ef`: a context destroyed before its end-of-frame flush no longer keeps its swapchain (Balatro and other LÖVE
games; leolobato/prospero-win `46a3203`). Built by the fork's own `tools/build_mesa_zink.sh` (prospero-win v0.2.0, vendored in
`docker/zink/tools/`) with only the Mesa commit changed, as Playden's recipe; llvm-mingw 20260922 (pinned SHA-256), linux/amd64:
`scripts/runtime_build.py zink`; `UPSTREAM.json` `components.zink` (the package replaces the release's four files).

New manifest capability: **`amd_ags`** (Wine 1045: Wine's own `amd_ags_x64.dll`).

## 1. Wine patches 1001–1060

Each patch names its game and symptom in its message (e.g. 1025/1027 Far Cry: no crash at start — the nested-task flag,
SGDT/SIDT emulated; 1046 Source games: a deadlock registering classes; 1033 Godot 4: the pixel format with a native `opengl32`;
1045 amd_ags_x64: Spider-Man Remastered and TLOU II see a driver; 1004 xlive: GFWL games offline). The only content change: **1012** (4 GiB for 32-bit programs) by
default works as Windows does — only an image with the “large address aware” flag; `PW_LARGE_ADDRESS_AWARE=1` in the profile
gives every one 4 GiB (PC5 gave it to all and turned it off in its “Auto” setting).

| Our no. | Source | Topic |
| --- | --- | --- |
| 1001 | PC5 0480 | xaudio2: Keep an effect alive while a voice holds it. |
| 1002 | PC5 0481 | xaudio2: Calls on a destroyed voice do nothing. |
| 1003 | PC5 0486 | kernelbase: The computer name without wineboot. |
| 1004 | PC5 0906 | xlive: Games for Windows - LIVE offline, so the games made for it start. |
| 1005 | PC5 0907 | d3d9: A 2D texture keeps its width, height and locked level 0 data where Microsoft's d3d9 does. |
| 1006 | PC5 0912 | kernelbase: Report where an unhandled crash happened. |
| 1007 | PC5 0913 | kernelbase: Find the drives without a mount manager. |
| 1008 | PC5 0915 | ntdll: Wait for a thread alert without a descriptor on PS5. |
| 1009 | PC5 0917 | ntdll: a FreeBSD machine without a battery is on mains power |
| 1010 | PC5 0918 | ntdll: on PS5, a process whose image is missing is not found |
| 1011 | PC5 0920 | dxcore: a GPU adapter has the graphics and compute attributes |
| 1012 | PC5 0921 | ntdll: Give a 32-bit program 4 GiB of address space on PS5. |
| 1013 | PC5 0924 | kernelbase: Report a crash before the program's own crash handler takes it. |
| 1014 | PC5 0925 | musl: Compute in SSE2 on i386, whatever the x87's precision. |
| 1015 | PC5 0928 | ntdll: Repair the FS base of 32-bit code that loaded FS again on PS5. |
| 1016 | PC5 0929 | ntdll, krnl386: No LDT on PS5, so no 16-bit kernel. |
| 1017 | PC5 0932 | win32u: Centre the part of the desktop a PS5 display mode covers. |
| 1018 | PC5 0934 | nsi: Answer with a loopback interface where the PS5 title has no nsiproxy. |
| 1019 | PC5 0935 | ntdll: Do the %fs: MOV of 32-bit code whose FS base repair didn't take on PS5. |
| 1020 | PC5 0936 | ntdll: List a directory by its NT name when the server keeps no Unix name for it on PS5. |
| 1021 | PC5 0937 | win32u: Allocate memory a program asks to share as ordinary memory when the PS5 can't export it. |
| 1022 | PC5 0938 | ntdll: Log which step refuses a directory listing on PS5. |
| 1023 | PC5 0939 | kernelbase: The crash report names a C++ exception and shows the code at the fault. |
| 1024 | PC5 0940 | ntdll: Make the missing parents of a folder made in a user's folders on PS5. |
| 1025 | PC5 0941 | ntdll: Clear the nested-task flag a program set when a return to it faults on PS5. |
| 1026 | PC5 0943 | ntdll: Look a name up in a root directory by its name when its descriptor can't be used on PS5. |
| 1027 | PC5 0944 | ntdll: Emulate the descriptor-table instructions UMIP refuses on PS5. |
| 1028 | PC5 0945 | ntdll: PS5: read ahead for small reads. |
| 1029 | PC5 0948 | ntdll: PS5: gather small writes. |
| 1030 | PC5 0953 | wow64: PS5: a 32-bit allocation stays below the process's limit. |
| 1031 | PC5 0954 | server: PS5: resolve an opened file's directory once. |
| 1032 | PC5 0955 | ntdll: PS5: keep the directories a process resolved, and do not ask a file system's case. |
| 1033 | PC5 0956 | gdi32: keep a window's pixel format with a native opengl32 |
| 1034 | PC5 0958 | ntdll: Honor WINE_CPU_TOPOLOGY's processor count. |
| 1035 | PC5 0959 | vkd3d-shader/fx: Implement pass assignment for fx_2_0 |
| 1036 | PC5 0960 | vkd3d-shader/fx: Write sampler state initializers for fx_2_0. |
| 1037 | PC5 0961 | vkd3d-shader/fx: Accept TRUE and FALSE for any fx_2_0 state. |
| 1038 | PC5 0962 | vkd3d-shader/fx: Write NULL shader and texture states for fx_2_0. |
| 1039 | PC5 0963 | vkd3d-shader/hlsl: Compile ps_1_x effect shaders as ps_2_0. |
| 1040 | PC5 0965 | win32u: Don't post a pixel format to the PS5's desktop. |
| 1041 | PC5 0971 | kernelbase: Do not start a debugger in a PS5 title. |
| 1042 | PC5 0973 | win32u: PS5: show a mode-sized window where it is. |
| 1043 | PC5 0976 | ntdll: PS5: boolean socket options read back as 1. |
| 1044 | PC5 0977 | win32u: the cursor clip stays inside the virtual screen. |
| 1045 | PC5 0978 | amd_ags_x64: AMD's GPU services library, so AMD-sponsored games see a driver. |
| 1046 | PC5 0981 | win32u: Register the builtin classes without waiting on another thread. |
| 1047 | PC5 0982 | d3dx11: Shader resource views from a file, memory or a resource. |
| 1048 | PC5 0983 | ntdll: Name the occupant of a refused reservation on PS5. |
| 1049 | PC5 0985 | ntdll: Serve Wine's own DLLs missing from a PS5 prefix's system32. |
| 1050 | PC5 0986 | ntdll: PS5: list Wine's DLLs in a prefix's system32, and copy one in before a game changes it. |
| 1051 | PC5 0987 | nsi: PS5: list a wired adapter with its cable out beside the loopback interface. |
| 1052 | PC5 0988 | kernelbase: PS5: do the work of fxc.exe, the shader compiler a game starts, in its own process. |
| 1053 | PC5 0989 | ntdll: PS5: keep the process memory counts for a second. |
| 1054 | PC5 0990 | kernelbase: PS5: the shader compiler's listing in Microsoft's syntax. |
| 1055 | PC5 0991 | ntdll: Leave room after a large heap block. |
| 1056 | PC5 0996 | server: PS5: open an absolute unix name that comes with a root folder. |
| 1057 | PC5 0997 | kernelbase: PS5: the shader compiler's def values without an exponent, and vs_1_x shaders it can't compile as vs_2_0. |
| 1058 | PC5 0998 | ntdll: PS5: a wait on an event or a semaphore spins briefly before it blocks. |
| 1059 | Playden 0998 | win32u: Keep the video memory size within 32 bits. |
| 1060 | Playden 0482 | rtworkq: Release cleanup groups with queues. |

Modules rebuilt in addition (PE, both architectures): `kernelbase`, `d3d9`, `dxcore`, `nsi`, `d3dx11_43`, `gdi32`, `wined3d`
(it holds vkd3d-shader: `fx_2_0` effects), `rtworkq`, the C runtimes that link musl (`crtdll`, `msvcr70`–`msvcr120`, `msvcrt`,
`msvcrtd`, `ucrtbase`), the new `amd_ags_x64`, `xlive`; `wow64` (x86_64). Modules a prefix lacks in `system32` (`xlive`,
`amd_ags_x64`) Wine serves from the runtime folder (1049/1050 “serve Wine's own DLLs missing from system32”).

## 2. What we did not port (and why)

| PC5 / Playden | Reason |
| --- | --- |
| Playden 0994/0996/0997 (hand-off through LoadExec) | the same goal as PC5 0923/0931/0995 (ported, fork 0049) — our app restarts the game itself |
| PC5's four-player title side (PC5 0033: other signed-in users' controllers), Playden 0951–0954, 0966, 0990–0992 (HID gamepads, DualShock 4 mode) | need the title to open other users' controllers and a HID bus (winebus/hidclass/ntoskrnl in the title); Wine 1073–1076 (fork 0050) already take controllers 1–3 when a title offers them |
| PC5 0908, 0922, 0930, 0942, 0992, 0999, 0980 | `ps5drv.c` (loading screen, dialog keys, keyboard, cursor) — they do not apply over our 0921/0998/1000; part are PC5 UI features |
| PC5 0914, 0916 | already covered: our `virtual_get_system_info` reports the title's memory budget (`__wine_ps5_memory_budget`), and upstream 0982/0604 give the high area up to 512 GiB |
| Playden 0986 | an earlier variant of sub-page protection that conflicts with PC5 0974 (fork 0047 takes PC5 0974/0975 + Playden's later 0987–0989, which fixed the Darkwood/Slay the Spire 2 regressions) |
| PC5 0946/0947, Playden 0983 | 120 Hz — need title code and the video output mode (a separate stage) |
| PC5 0116/0949 | 5.1/7.1 output to the console (speaker layout) — needs title code for a multichannel `sceAudioOut` port; games already get up to 7.1.4 folded to stereo (0048) |
| PC5 0972 | FAudio — we have 26.10 (0922) |
| Playden 0145/0170 | names relative to a directory — the ported 1020/1026 (PC5 0936/0943) fix the same |
| upstream #698 | **Correction 2026-11-16:** #698 (`2ccffbbd`) is not Mesa Zink but draining VideoOut's pending flips before `LoadExec` (`pw_videoout_quiesce`) — not ported in `.15`, ported in runtime `.21` as fork 0060 ([RUNTIME_21.md](RUNTIME_21.md)). Zink for the title is separately Playden's Zink (`4778ff0`, see the Zink paragraph). (RADV 0001–0008 and DXVK 0001–0006: ported, above) |

## 3. App changes (1.0.12+, no runtime, or by capability)

- `ActiveComputerName` in the prefix (Minion Masters) — [GAME_LAUNCH.md](GAME_LAUNCH.md) step 7.
- `DXVK_CONFIG=dxgi.maxDeviceMemory=4096` for games through DXVK unless the profile has its own `DXVK_CONFIG` (PC5 2.1.2:
  games ran the console's memory out with textures sized to 8 GiB).
- `dll_overrides … amd_ags_x64=b` when `amd_ags_x64.dll` is beside the program and the runtime has the `amd_ags` capability (as Proton).
  Since app 1.2.3: when a 64-bit game has no such file and the exe does not import it — `amd_ags_x64=d` (as on Windows, where only the game
  brings AGS; Wine's copy without a version resource loaded itself in `agsGetVersionNumber` until the stack overflowed — Blade of Darkness, bgfx).
- A GC heap limit `System.GC.HeapHardLimit` = 2 GiB in `*.runtimeconfig.json` beside `coreclr.dll` (.NET 7+, Slay the Spire 2;
  Playden's `dotnet_heap.cpp`) — `runtime.stage 867`.
- The `Registry` section of the game's `installscript*.vdf` (since 1.0.20 also in Steam's scripts that end with a `"kvsignatures"` block — before, such a whole script was refused: The Witcher EE without `InstallFolder`) into the prefix's `system.reg` (`string`/`dword` values of
  `HKLM\Software`, in both registry views, `%INSTALLDIR%` = the game folder; Fallout: New Vegas; Playden's `install_script.cpp`)
  — `runtime.stage 868`.
- The launcher hand-off (fork 0049): the profile gets `PW_HANDOFF=<prefix>/.ps5steam-handoff` and `PW_HANDOFF_DIR=<game folder>`
  (when two `[debug] env` lines are free; the folder is also written to `<prefix>/.ps5steam-handoff-dir`). After the session the
  handed program (inside the game folder, `.exe`) becomes the profile's start file with the command line's words after the
  program's own and its working folder (overrides, so the editor shows them); the file goes; a program outside the game folder is
  refused — `runtime.stage 869` (1 taken), `runtime.failed 869`. Older runtimes ignore the variables.
- `MESA_EXTENSION_MAX_YEAR=2003` for an OpenGL program built before 2006 (the COFF time stamp): Quake III engine era games copied
  the extension list into a fixed buffer and overflowed it with today's (Return to Castle Wolfenstein; Playden's `game_probe`),
  unless the profile sets the variable itself.

## 4. PS5 trials

- R1. Regression: Fahrenheit, Detroit, Trine 2, CMS 2015 start and work as on `.14`.
- R2. HZD: with `amd_ags_x64=b` (app 1.0.13), is the intro/menu visible? (the game ships its own `amd_ags_x64.dll`)
- R3. Minion Masters (1.0.12) — a start without the crash in `GameAssembly.dll`.
- R4. Log: `PW_WINE64 sandbox app0=/mnt/sandbox/PPSA99995_000/app0 found=1`; a second game start without restarting the console.
- R5. A 32-bit game with and without the LAA flag — the log `wine-ps5: a 32-bit program without the large-address flag: 2 GiB …`.
- R6. A game with its own launcher (e.g. a Qt/.NET start window that starts the game): the first start ends after the launcher,
  `runtime.stage 869`, the profile's start file is the game; the second start goes straight to the game.
- R7. DXVK prospero3: a D3D9/D3D11 game (Fahrenheit, Trine 2) as on `.14`; the log names `2.6.2-prospero3-ps5steam.1`.
- R8. A game with 7.1.4 spatial audio (CRIWARE) has sound; Splinter Cell: Conviction's sound check passes.
- R9. An emulator that recompiles code (DuckStation) — no stale code; Darkwood and Slay the Spire 2 without a regression.
- R10. RADV from source: every game as on `.14` (DXVK, VKD3D, OpenGL/Zink); a Clickteam Fusion game's menu is visible; Spider-Man
  Remastered past its launch window.
- R11. A DirectInput-only game (an older title with a joystick menu) and a Windows.Gaming.Input game (Unity input, Deep Rock Galactic
  Survivor) see the controller in xinput mode; in keyboard mode nothing doubles the keys.

## 5. Artifacts and rollback

Sums: §6 (after the build). Rollback to `.14`:
```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.14/UPSTREAM-0.2.0-ps5steam.14.json
```

## 6. Sums

| File | SHA-256 | Notes |
| --- | --- | --- |
| patch `0042-…-ported-from-PC5-and-Playden-Wine.patch` | `838cb8ba9f26b2fff5069c7a2033dae1855c924162591ab002ba1941ba16d142` | Wine 1001–1060 + `PE_MODULES` |
| patch `0043-…-OpenSSL-s-SHA-code-off.patch` | `692a699771fa310050809a384707076105c17a7165fa99f2214d8a8ea5fa8b5a` | title |
| patch `0044-…-sandbox-the-console-gave-fro.patch` | `11be3ec204f62271412d9cac5460f41d8971164f3aef7f54e18a6a0d5365a5f0` | title + `test_pw_title_sandbox` |
| patch `0045-…-pop-up-and-launch-window…patch` | `f92407973e2cef782f5361fe3e54c871a22897acd98c6ad63612ff56a69a2c1f` | Wine 1061, 1062 + the title's side (input type 5) |
| patch `0046-…-controller…patch` | `a847ca93f7da6373d5f16ddb7da065307319cfe167b441fd11efaa8ce65a8859` | Wine 1063 + `pw_wine_pad_changes` in the sink |
| patch `0047-…-protected-pages-that-share-a-host-page-with.patch` | `d21927ca19510bce1530a44e78ed365990f20f9c14e2dc8d7c3cb106497798b5` | Wine 1064–1068 |
| patch `0048-…-sound-with-more-than-8-channels-and-the-spe.patch` | `ca16e0bfc7098e8955f7869269b432e39f46325cc4eca7691ee44969a4e629cb` | title mixer + `wineps5` + `test_pw_audio_mix` |
| patch `0049-…-a-game-s-launcher-hands-its-game-over-Wine-.patch` | `9a420a9fefc4b77745782812d7a0daa31539821a240d92f0b6e6a2b9387d5ba9` | Wine 1069–1072 |
| patch `0050-…-the-controller-for-DirectInput-winmm-and-Wi.patch` | `320f2077af4e2cfd445b1aa10bbbffd82dba09c1c1202f7a8a9dd1c7fb725685` | Wine 1073–1076 + `PE_MODULES` |
| `eboot.bin` | `01c0d640fa59751e8dae508f9affeecce429c348345e6483593cf0b0b7dfe475` | fork 0042–0050
| `x86_64-unix/ntdll.prx` | `68e315093a646942395d8344921998390f94ac082e537cc1480dc2c88429b099` | 831,122 B; Wine 1064–1072 |
| `x86_64-unix/wineserver.prx` | `b080d3a5755cea0c3537286f925d89fb7a55f6f032cf7e5bcf04a9e0993deec2` | 786,267 B |
| `x86_64-unix/wineps5.prx` | `e146cbd3f60e3955bd435f4202c1c4cfe74dcc508c211d45c769d5eed13153be` | 44,787 B; shipped from our build from `.15` on (fork 0048) |
| `x86_64-unix/xinput1_3.prx` | `0bef39ac1c9e8e3ebfc71ac1627d6f153e2fba6ffa870b6f5f118252c3710552` | 8,870 B; Wine 1074 |
| `x86_64-unix/libvulkan.prx` | `db02416e13ffe7b73cfa6a87648e20cf4d6bd5fe7e00f773d5619408691e7212` | 24,717,532 B; RADV PS5_Mesa `3244c92` (01d7057 + PC5 RADV 0001–0008) |
| `win/mesa-zink/*` | x64 `opengl32.dll` `92f79497…`, `libgallium_wgl.dll` `df67770d…`; x86 `74f79842…`, `342b79b1…` | PS5_Mesa `4778ff0` |
| package `ps5steam-runtime-0.2.0-ps5steam.15.zip` | `43ef0ac733b389ab9d972fadedc006a9b41841c3aaebcfdbe9390b467895728e` | 291,468,326 B, 2,385 files; manifest `725eb8723fa2e4185dea11759938c6de520f16c938d0f6aa12a252e834fd97b0` |
| template `ps5steam-template-0.2.0-ps5steam.15.zip` | `65921be4b9b235e17efcb420d5a90bcb05ab4ec843d84a868ba9f4909fec00b6` | `.14`'s content + `OpenAL32.dll` + DXVK prospero3 in place of prospero2 (10 DLLs): 1920 files |

Wine series: 186 patches, `c79711c511347f4383f2a1ff451120c7669a08d396665ba8806ded543966063d` (173 before fork 0047–0050); 88 modules in the package (changed or new
against `.14`: new `wineps5.prx`, `libvulkan.prx`, `dinput`, `dinput8`, `windows.gaming.input`, sums in `UPSTREAM.json` `wine_ps5.modules_sha256`). Build: the series changes `configure` (the new `xlive`,
`amd_ags_x64`), so `docker/runtime/build-wine-ps5.sh` builds from an empty tree every time (an incremental build broke
`config.h`); the host-effect check compares files `unifdef` cannot read (`configure`, `.spec`) as they are.
Host tests: `test_runtime15`, `test_runtime14/13/12/11/10`, `test_runtime_build` (`.15` pins), `test_runtime_deploy`,
`test_runtime_prospero` — **175/175 OK** (1 skipped); app: `test_game_launch` (new AGS + DXVK test), `test_dotnet_heap`,
`test_vc_redist`, Epic-only — 118 OK. After fork 0047–0049 and DXVK prospero3 (rebuilt 2026-11-03): the runtime's
`test_runtime15/14/13/12/11/10`, `test_runtime_build`, `test_runtime_deploy`, `test_runtime06` — **143/143 OK** (1 skipped); `test_game_launch`
69/69 (launcher hand-off, engine rules).
