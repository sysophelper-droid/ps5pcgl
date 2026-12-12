# Runtime `0.2.0-ps5steam.21` — fixes from related projects (PEERS 2026-11-16, A1 + A2)

[Polish version](../RUNTIME_21.md)

Status: 2026-11-16 (**host only**, console off; app 1.1.8). Previous: `0.2.0-ps5steam.20` ([RUNTIME_20.md](RUNTIME_20.md));
console trials: RUNTIME_21_VERIFICATION.md. Source of the items:
research/PEERS_2026-11-16.md (A1 items 1–19 — runtime, A2 items 20–24 — app); the night's log:
NIGHT_PLAN_2026-11-16.md.

The night's rule: a patch that did not apply to our base was **adapted**, never dropped. Every ported patch keeps its source
author and a "Ported … from …" line (LGPL-2.1+ for Wine/title and VKD3D-Proton, MIT for Mesa, Zlib for DXVK). Playden's app
code (GPL-3.0-only) was not copied — the app rules were written anew.

## Overview

| Patch | Item | Source | What |
| --- | --- | --- | --- |
| fork **0060** | 17 | upstream prospero-win `2ccffbbd` (#698, mpereiraesaa), ported by hand | the title drains VideoOut's pending flips (`pw_videoout_quiesce` in `libvulkan.prx`, every 4 ms, 5 quiet polls, 500 ms limit) before `LoadExec`/return to the app/exit to Home |
| fork **0061** — Wine **1085–1087** | 1 | Playden runtime 1016–1018 (leolobato/prospero-win `244a115`) | FreeBSD sockets: `IP_RECVTOS`/`IP_RECVTTL` control messages (1085), `SO_SNDBUF=0` (1086); `GetAdaptersAddresses` no longer fails when `DnsQueryConfig` returns an error (1087 — repairs the effect of our own 0014/Wine 0919) |
| fork 0061 — Wine **1088** | 14 | PC5 Wine 1002 (0130) | a socket buffer the kernel refuses (`ENOBUFS`/`EINVAL`) is halved until accepted (min. 4096 B, ≤ 32 tries) |
| fork **0062** — Wine **1089–1090** | 7 | Playden 0975 (= PC5 1009), Playden 1020 | V8/Chromium memory: a decommitted page beside a protected one is cleared through its host page, and `STATUS_COMMITMENT_LIMIT` instead of `ACCESS_DENIED` — **only with `PW_CHROMIUM_MEMORY=1`** (capability `chromium_memory`) |
| fork 0062 — Wine **1091–1092** | 8 | Playden 1000 (part), 1007 | a 32-bit program with 4 GiB (image flag or `PW_LARGE_ADDRESS_AWARE=1` of Wine 1012) really reserves 2 GiB–`0xfff00000`; "free" below 4 GiB only inside reserved areas |
| fork 0062 — Wine **1093–1094** | 18 | MihawkOS 2430, 2461 (adapted) | a fixed committed reservation above the host limit (~1 TiB) is placed elsewhere; RADV's device-memory region `0x4000000000` + 256 GiB taken out of Wine's free ranges, the lost 256 GiB reserved again at `0x9000000000` |
| fork **0063**, **0064** | 6 | PC5 0120, 0132 (unchanged, author bornaradusin) | `fstatvfs` from libkernel's `_fstatfs`; `pw_cwd_follow` follows a link with a trailing slash (`dosdevices/z:/`) |
| fork **0065** — Wine **1095–1096** | 6 | Playden 0979 + ours | Z:\ (the title root) reports `/data`; the free space of `/data`'s volume less the console's **60 GiB** reserve (`PW_DATA_RESERVE_MB`) |
| fork **0066** — Wine **1097–1100** | 15 | PC5 0957, 0967, 0968, 0969 (after MihawkOS 2427/2457) | every file belongs to the player (uid→SID), `ProcessCommandLineInformation`, API-set `GetModuleHandle` without `NULL+1`, processor number from RDTSCP and thread time from `CLOCK_THREAD_CPUTIME_ID` |
| fork **0067** — Wine **1101–1102** | 9 | Playden 0967, 0969 (= PC5 1012) | a cross-thread `SendMessage` to the desktop window does not wait (The Evil Within); `msvcp90/80 ctype<char>::narrow` as a jump through the vtable |
| fork 0067 — Wine **1103–1104** | 16 | PC5 0951 + 0964, 0952 | windowless console (`SetConsoleTitle`, an empty 80×25 screen buffer, `Get/SetConsoleCursorInfo`); vkd3d-shader: `saturate` as min/max before vs_3_0 |
| fork **0068** — Wine **1105–1106** | 10 | Playden 1001 (= PC5 1011), PC5 1015 | d3dx9 `ID3DXEffectCompiler`: `GetFunctionByName`, `CompileShader`, `CompileEffect`; **d3dx9_24…43 shipped from our build for the first time** |
| fork **0069** — Wine **1107** | 11 | PC5 1005 (0136) + a loader pin | `libgnutls` stays loaded: a pin in `pw_wine_dl` (`ntdll.prx`) — works with the release's crypt32/secur32; 1107 itself waits for crypt32/secur32 rebuilt with GnuTLS (§3) |
| fork 0069 — Wine **1108–1109** | 19 | MihawkOS 2083, 2101 | a thread reads its own Dr0–Dr7; dbghelp/`MiniDumpWriteDump` for a live process (dbghelp in `ship`) |
| fork **0070** — Wine **1112–1116** | 12 | PC5 1006, 1004, 1007, 1008, 1013 | videos: colorcnv/msvproc single-threaded, MP4 stream order and ids from 1, `AddBuffer(NULL)`, ASF/WMV frame rate (winedmo exactly as PC5, winegstreamer through `pw_media_frame_rate`) |
| fork 0070 — Wine **1117–1119** | 13 | MihawkOS 2008, 2009, 2022 (GloriousEggroll) | `StopWhenReady` gives up after 100 ms, late MF events after `Shutdown`, the sample grabber calls the app outside its lock |
| fork **0071** — Wine **1120–1121** | 5 | MihawkOS 2408, 2409 (without the GPL-3.0 header) | the adapter is named "AMD Radeon PlayStation 5 GPU"; AGS reports RDNA2, 36 CU, 2230 MHz, 448 GB/s, 10.28 TFLOPS |
| fork **0072** | 21 | after PC5 0001 (ours) | `[debug] env` takes `LC_ALL` with a locale name (capability `game_locale`) |
| RADV **0011** | 4 | leolobato/PS5_Mesa `15f78ec3` (Leonardo Lobato) | pixel shaders in **wave32** for every game; `RADV_PS5_PS_WAVE64=1` brings wave64 back |
| RADV **0012** | 5 | PC5 `patches/radv/0011` (bornaradusin) | GPU PCI ID **1002:73DF** (was 1002:0000) |
| DXVK **0007** | 2 | leolobato/dxvk `7337645d` (PR doitsujin/dxvk#6028) + adaptation | a shared D3D11 fence that cannot be exported → `E_INVALIDARG` instead of a jump to address 0; the same for `OpenSharedFence` and for a driver without `VK_KHR_external_semaphore_win32` |
| VKD3D-Proton **0002** | 3 | PC5 vkd3d-proton 0002 + MihawkOS vkd3d 0003 + ours | shared resources and fences without `VK_KHR_external_memory_win32`: an ordinary allocation, `CreateSharedHandle`/`OpenSharedHandle` → `E_NOTIMPL`; `kmt_local = 0` (non-zeroed memory in 3.0.1) |
| app 1.1.8 | 20–24 | ideas from PC5, Playden, MihawkOS, prospero-win-profiles (written anew) | NW.js, system facts (processor, `LC_ALL`, `SteamGameId`), engine rules, Source SDK Base / `realm` / `installscript.vdf` language, game recipes — §0.4 |

Items **already present** (no patch, with evidence): **13d** (MihawkOS 2087, 32-bit `demuxer_destroy`) — the line is in Wine 11.17
itself (`git blame` → `490f6d5`, upstream); **19a** (MihawkOS 2100, bcrypt without IV) — our bcrypt is PE on SymCrypt
(`dlls/bcrypt/Makefile.in` builds only `bcrypt_main.c`, `alloc_key` zeroes the vector, the release has no `bcrypt.prx`, the
release's GnuTLS 3.8.13 lacks the 3.8.9 bug). Reserved, unused: Wine 1110–1111.

**Figures:** Wine series of **229** patches (`.20`'s 194 + 35), SHA-256
`e44cdcfbdd92cc1e35e494eabaf8355192e444665ced6a4903048a239180c88d`; fork patches 0001–0072; RADV `PS5_Mesa 01d70579` + 0001–0012 =
`a13d2e2370ac`, archive `d795bad8…`; DXVK `2.6.2-prospero3-ps5steam.2` (0001–0007), VKD3D-Proton `3.0.1-ps5steam.2` (0001–0002).
Manifest: 26 capabilities (`.20` + `chromium_memory`, `game_locale`).

## 0. App ↔ runtime contract

As in `.19`/`.20`: an older runtime **refuses** an unknown `[debug] env` name outside the families, so the app writes new lines
**only with the capability from the manifest**. Limits unchanged on both sides: 5 env lines, name ≤ 47 characters (48 B), value
≤ 95 (96 B), families `PW_ DXVK_ MESA_ GALLIUM_ ZINK_ RADV_ VK_ VKD3D_` (+ `LC_ALL` since 0072).

### 0.1 Capabilities

| Bit | Name | Patch | What the app does |
| --- | --- | --- | --- |
| 27 | `chromium_memory` | fork 0062 (Wine 1089/1090) | an NW.js game (rule 2e) gets `[debug] env PW_CHROMIUM_MEMORY=1` when a line is free and the profile does not name the variable |
| 28 | `game_locale` | fork 0072 | every game gets `LC_ALL=<ll_CC>.UTF-8` (the last line, when free) — §0.3 |

Without these capabilities (runtime `.20` and older) app 1.1.8 writes neither `PW_CHROMIUM_MEMORY` nor `LC_ALL` (the profile's own
`LC_ALL` is dropped, the generator refuses with `RUNTIME_E_ENV`), so the profile passes the older parser.

### 0.2 Environment switches

| Variable | Default | Read by | Set by | Notes |
| --- | --- | --- | --- | --- |
| `PW_CHROMIUM_MEMORY` | off | Wine 1089/1090 (`ntdll.prx`, `virtual.c`) | the app — NW.js + `chromium_memory` only; the player through `[debug] env` | exactly `1`; read once; otherwise the code is `.20`'s byte for byte |
| `PW_DATA_RESERVE_MB` | 61440 (60 GiB) | Wine 1096 (`file.c`) and fork 0065 (`fstatvfs`) | nobody (a trial escape hatch: `[debug] env PW_DATA_RESERVE_MB=0`) | decimal MiB; `0` = no reserve; empty/non-digit/above 16 TiB → the default 60 GiB (a typo never hands a game the console's own space); only `/data`'s volume |
| `RADV_PS5_PS_WAVE64` | off (wave32) | RADV 0011 (`libvulkan.prx`) | the player through `[debug] env RADV_PS5_PS_WAVE64=1` (`RADV_` family) | `1/y/yes/t/true`; with `RADV_PERFTEST=pswave32` also set, wave32 wins; pixel shaders only |
| `PW_PS5_GPU_REGION` | on | Wine 1094 | the player: `PW_PS5_GPU_REGION=0` restores `.20`'s layout | escape hatch when a 64-bit game fails to start with the new memory layout |
| `WINE_PS5_HIGH_RESERVE_ELSEWHERE` | auto | Wine 1093 | **not through a profile** — the `WINE_` family is not taken by `[debug] env` | `0` turns it off, `1` forces the move; developer trials only (name from MihawkOS) |
| `PW_LARGE_ADDRESS_AWARE` | off | Wine 1012 (`.15`) + **1091** | player/profile (unchanged) | since `.21` really reserves 2–4 GiB for a 32-bit program |
| `LC_ALL` | — | Wine `ntdll/unix/env.c` (`unix_to_win_locale`) | the app with `game_locale` | §0.3 |
| `DXVK_CONFIG_FILE` | — | DXVK | app 1.1.8 (recipes, item 24) | `C:/.ps5pcgl-dxvk.conf`; the `DXVK_` family works on `.20` too — no capability |

`SteamGameId`/`SteamAppId` (item 21) do **not** go through env (the title refuses those names): the app writes them into `user.reg`
`[Environment]` (HKCU) of Steam games, and Wine adds HKCU\Environment to the process environment (`add_registry_environment`) —
Wine 0042's `amd_ags` hook (3321460) finally works. No runtime change.

### 0.3 `LC_ALL` (capability `game_locale`, fork 0072)

- The title (`debug_env_field` in the fork's `src/pw_game_profile.c`) takes one name outside the families: `LC_ALL` with a value
  `[a-z]{2,3}(_[A-Z]{2})?(.UTF-8)?` (`pl_PL.UTF-8`, `en_US.UTF-8`, `fil_PH.UTF-8`, `pl`, `pl_PL`); `C`, `pl_PL.utf8`, `PL_pl.UTF-8`, a
  duplicate → profile refused (`PW_ERR_MALFORMED`); `LANG`, `LC_MESSAGES`, `LC_ALLX` → unsupported name. The app has the same
  rule (`prospero_env_locale`, code `PROSPERO_ENV_LOCALE`).
- The app's value: the "Game language" chosen for the game (Steam name → code → POSIX), otherwise the app language
  (`i18n_posix_locale`: `pl` → `pl_PL.UTF-8`, `en` → `en_US.UTF-8`, a community code → its region or the language's usual locale,
  unknown → `en_US.UTF-8`). The profile's own `LC_ALL` wins. Diagnostics `runtime.stage 895` (1 written, 2 runtime without
  `game_locale`, 3 no free line, 4 profile's line).
- **Effect**: Wine takes the game's Windows locale from `LC_ALL` (when `setlocale` says "C") — a game in a Polish app sees a Polish
  Windows locale: ANSI code page **CP1250** and a **comma** decimal separator. A game that parses numbers with the current culture
  behaves as on a Polish PC. Escape hatch: "Game language: English" for that game, or `[debug] env LC_ALL=en_US.UTF-8`.

### 0.4 App 1.1.8 (items 20–24; details in the app documents)

- **20 NW.js / RPG Maker MV/MZ** — `nw.dll`/`nw_elf.dll`/`nw.pak`/`package.nw` → DXVK + `--single-process --in-process-gpu
  --no-sandbox --disable-gpu-sandbox --js-flags=--max-old-space-size=1024` (+ `PW_CHROMIUM_MEMORY=1`); `runtime.stage 890` = 1
  ([GAME_PROFILES.md](GAME_PROFILES.md) 2e).
- **21 system facts** — `CentralProcessor\N` (`ProcessorNameString`, `Identifier`, `~MHz`, `VendorIdentifier`) and
  `System\Identifier = AT compatible` in `system.reg` (diag 891); `SteamGameId`/`SteamAppId` in `user.reg` (diag 892); `LC_ALL` (§0.3)
  ([GAME_LAUNCH.md](GAME_LAUNCH.md) steps 7–8).
- **22 engine rules** — FNA without FNA3D and MonoGame DesktopGL → OpenGL, SIL (FTL) → OpenGL, XNA only with `Game`/`Graphics`,
  Watcom → x86 translator, Unity bootstrap (`pe_launch_instead`), UDK `EULAAccepted` (diag 890/893).
- **23 Steamworks and install** — Source SDK Base (215/218/243730/243750) owned by the account → gbe `owned_app_ids.txt` +
  `depots.txt`; depots with `realm` ≠ `steamglobal` skipped; `installscript.vdf` language subkey by the game language
  ([STEAMWORKS_LAYER.md](STEAMWORKS_LAYER.md), [STEAM_DEPOTS.md](STEAM_DEPOTS.md)).
- **24 game recipes** — the `recipes[]` table (GTA IV CE, GTA SA, Black Mesa, Splinter Cell: Conviction, PES6, Gears of War: E-Day,
  HoMM IV, STRETCHER.MEN), DXVK memory per game 2–6 GiB, `d3d9.*` lines in `C:/.ps5pcgl-dxvk.conf` (diag 894)
  ([GAME_PROFILES.md](GAME_PROFILES.md) 2f).

## 1. Behaviour changes every game sees

- **wave32 by default** (RADV 0011): `ps_wave_size` is part of RADV's shader cache key, and the new library changes the cache UUID
  anyway — **the first start of every game after the update recompiles its pipelines** (a longer load once). Difference from
  Playden: Playden keeps wave64 for existing ("version 1") profiles, we switch every game (the night's decision).
- **GPU name and ID**: Vulkan, DXGI (DXVK), VKD3D-Proton and AGS see 1002:73DF "AMD Radeon PlayStation 5 GPU" (before: "PS5"
  1002:0000; wined3d knows 0x73df as RX 6700 XT). The adapter's registry key changes from `DEV_0000` to `DEV_73DF` — an existing
  prefix gets a new entry and LUID (win32u's `cleanup_devices` removes the old one — checked in source, not on the console); DXVK/VKD3D
  pipeline caches keyed by the ID rebuild once. AGS: RDNA2, 36 CU / 18 WGP, 64 ROPs, 2230 MHz, 1750 MHz memory, 448 GB/s, 10.28
  TFLOPS (when the ID is 73DF and the name contains "PlayStation 5 GPU").
- **Free space**: `GetDiskFreeSpace(Ex)` for C:\ and Z:\ (and a folder on `/data`) = statfs free − 60 GiB, never below 0; the disk
  size unchanged; USB — the USB drive's full free space. With statfs < 60 GiB a game sees 0 B free (the app refuses installs in that
  state anyway).
- **64-bit memory layout** (Wine 1094): every game — RADV's region excluded, 256 GiB more reserved at `0x9000000000`.
- **Leaving a game** (fork 0060): Vulkan games (DXVK/VKD3D/Zink/RADV) wait on exit, usually 16–40 ms, at most 500 ms; GDI games —
  unchanged.
- **VKD3D-Proton**: a new build id (`v3.0.1-2-g3772b8d5`) — D3D12 games rebuild their pipeline cache once.
- The runtime upload grows by about 150 MB (d3dx9_24…43 ×2) plus the other new modules.

## 2. Logs (numbers, addresses and fixed codes only — no names, tokens, player paths)

| Source | Line |
| --- | --- |
| title (0060) | `PW_WINE64 display quiesce reason=<reason> status=<0 drained, 1 no output, -1 timeout> waited_ms=<ms> pending=<n>`; `… status=unavailable` (no export in `libvulkan.prx`) |
| Wine 1088 | `wine-ps5: socket <receive buffer\|send buffer> of <N> bytes refused by the kernel, <M> set` (at most 8 times) |
| Wine 1089 | `wine-ps5: PW_CHROMIUM_MEMORY=1: a page decommitted beside a protected one is cleared through its host page, a commit without memory reports the commit limit` |
| Wine 1091 | `wine-ps5: a 32-bit program's 4 GiB of address space: <N> of 2047 MiB above 2 GiB reserved in <P> pieces (image flag <0\|1>)` |
| Wine 1093 | `wine-ps5: a reservation of <size> bytes asked at <address>, above the console's <limit>, placed at <address> (WINE_PS5_HIGH_RESERVE_ELSEWHERE; only the first is said)` |
| Wine 1094 | `wine-ps5: the GPU driver's device memory 0x4000000000-0x8000000000 is no place for Windows memory (PW_PS5_GPU_REGION=0 gives it back): 256 GiB of the high area lie there, 256 GiB more reserved at 0x9000000000` |
| fork 0062 (`pw_wine_dmem_ps5.c`) | `wine-ps5: direct memory <step> refused: address …, … bytes, protection …, status …, largest free block <N> MiB (refusal <n>)` (first 32, then every 1000th) |
| Wine 1106 | `FIXME: Failed to compile the effect, hr …: <compiler messages>` (d3dx channel) |
| DXVK 0007 | `Exporting semaphores of type 8 not supported by device` (a shared fence that cannot be exported) |
| VKD3D 0002 | `Can't share a resource without VK_KHR_external_memory_win32.`, `Can't share a fence without VK_KHR_external_semaphore_win32.`, `Can't open shared handle … without Win32 external handles.`, `Shared resource without VK_KHR_external_memory_win32: it can't be shared.` |
| app | `runtime.stage/failed 890–895` (engine rule, processor, `SteamGameId`, UDK, recipe — bits, `LC_ALL`) |

Wine 1095/1096, 1097–1100, 1103, 1107–1109, 1112–1119, 1120/1121 and RADV 0011/0012 add no log line (only Wine TRACE/WARN). Expected
to disappear: `Unhandled IPPROTO_IP message header type 68` (FIXME), a failing `GetAdaptersAddresses`, wined3d's `Failed to retrieve
GPU description for device "PS5" 1002:0000`, `[ScePthread/System] Internal Memory is running out.` (Spec Ops).

## 3. Known limits

- **Wine 1107 dormant**: the runtime ships `crypt32.prx`, `secur32.prx` and `libgnutls.prx` from the v0.2.0 release (built
  `--without-gnutls`), so 1107 takes effect only after crypt32/secur32 are rebuilt with GnuTLS (the `ps5steam-runtime-wineps5:2` image
  lacks `pkg-config`; a full Wine rebuild). The effective fix for item 11 is the `libgnutls` pin in `ntdll.prx`'s loader (fork 0069).
  Our crypt32 without GnuTLS must **not** be shipped (it loses PFX import).
- **Item 1 without real adapters**: 1087 fixes how the call fails, not what it returns — `GetAdaptersAddresses` returns loopback and an
  unplugged "Ethernet" without DNS; Steam's ICE still has no host candidate (relay/STUN unaffected). Real tables: nsiproxy or an
  adapter from `sceNetCtlGetInfo` (PEERS B34, BACKLOG.md).
- **1094 is on for every 64-bit game** — check a .NET 7+ game (256 GiB GC reservation); escape hatch `PW_PS5_GPU_REGION=0`.
- **1091**: many kernel mappings in 2–4 GiB can split the reservation into pieces and fill the 64-region dmem table (the log line gives
  the piece count; on overflow the known "no direct memory region" line).
- **1093** cannot be controlled from a profile (`WINE_` family).
- **1096 / reserve**: `mountmgr.sys` (volume size through the mount manager device, rare) still calls libc's `fstatvfs` without the root
  rule and the reserve. FreeBSD zeroes `f_fsid` for a title, so "same volume" is recognised by block size + total size.
- **1100**: the thread clock only for the `GetCurrentThread()` pseudo handle; TSC_AUX content on the PS5 kernel unproven (if 0 —
  behaviour as before).
- **1105/1106**: the other `ID3DXEffectCompiler` methods (GetDesc, GetFunction, techniques, SetLiteral) remain stubs; creating the
  compiler now preprocesses the source (a source Wine's preprocessor rejects fails at creation — as native does).
- **1113**: MP4 stream ids start at 1 (as on Windows); 1115 acts only with `DisableGstByteStreamHandler` (our runtime does not set it —
  the default path is winegstreamer/1116).
- **1101**: a `WH_CALLWNDPROC` hook on the desktop's thread no longer sees cross-thread sends (as in Playden).
- **wave32 for everyone** — games verified on wave64 change shader mode; a "keep wave64 per profile" rule like Playden's is an app
  decision for later (BACKLOG.md).
- **VKD3D 0002**: the shared-fence branches cannot be reached on the PS5 (the fence is a regular one) — covered by reading the code only.
- PE modules from our wine-ps5 build (the 60 new ones too) carry DWARF debug sections (e.g. d3dx9_43 x64: 621 KB in the release →
  4.3 MB), hence +187 MB unpacked; stripping them would change every module pin — a candidate for BACKLOG.md.

## 4. Build (host, 2026-11-16)

- `runtime_build.py radv`: RADV `a13d2e2370ac52af1822d39accbb04a1084d5f1f`, archive
  `d795bad8cd31ce4ebf0f7dbcdc9f137cd2a003b504eefb6ffc7862dae6d0949d` (= the lock; the `.20` pair in `radv.previous`). RADV 0011
  `0e69cde2…`, 0012 `6193e8e7…`.
- `runtime_build.py title` (×2): `eboot.bin` `6014da6d6ccd9f156dd9d006ef8984115c4d9c444f2131f937eb34c36814a0b5`, build id
  `6f84ec071d154933159a6034d5c5bac88ff7c69a` (fork 0001–0072), two builds identical; `.20` (`b1dfcea0…`) in `fork.previous`. Fork tests
  in the container: `test_pw_videoout_quiesce`, `test_display_quiesce_wiring.py`, `test_pw_game_profile` (with `LC_ALL`), the contract,
  the title identity.
- `runtime_build.py wine-ps5` (×2): 229 patches, exit 0, `SHA256SUMS` of 169 modules identical between builds. 17 modules changed
  (`ntdll`, `wineserver`, `win32u`, `winedmo`, `winegstreamer`, `libvulkan` `.prx`; `ntdll`, `kernelbase`, `wined3d`, `amd_ags_x64`,
  `winegstreamer` `.dll` ×2; `wow64.dll`), **60 new in `ship`**: `iphlpapi`, `msvcp80`, `msvcp90`, `d3dx9_24…43`, `dbghelp`, `quartz`,
  `colorcnv`, `msvproc`, `mfplat`, `mfreadwrite`, `mf` (i386 + x86_64). `.20` pins: `previous_modules_sha256["0.2.0-ps5steam.20"]`
  (new modules = `null`). The full list with hashes: `third_party/prospero-win/UPSTREAM.json` (`wine_ps5`).
- `build-wine-ps5.sh` checks among others the `pw_videoout_quiesce` export, the `RADV_PS5_PS_WAVE64` string, the names
  `PW_CHROMIUM_MEMORY`, `PW_PS5_GPU_REGION`, `WINE_PS5_HIGH_RESERVE_ELSEWHERE`, `PW_DATA_RESERVE_MB` in `ntdll.prx`, the 1088/1094/1120
  strings, the new PE modules of both architectures, `amd_ags` 1121; it runs the fork's 14 new host tests and 5 harnesses
  (`test_wine_bsd_control_messages`, `test_wine_sndbuf_zero`, `test_wine_adapters_without_dns`, `test_wine_sock_buffer_halving`,
  `test_wine_gpu_identity`).
- `runtime04_pe.py vkd3d-build` (×2 identical): VKD3D-Proton `3.0.1-ps5steam.2` — new `d3d12core.dll` x64 `179f05e8…`, x86
  `8008c62d…`; `d3d12.dll` unchanged. `dxvk-build` (×2 identical): DXVK `2.6.2-prospero3-ps5steam.2` — new `d3d9`, `d3d11`, `dxgi`
  (x64 `35532b2e…`, `a73f4136…`, `af8838ef…`; x86 `1e5fe379…`, `6009a92e…`, `90e81fac…`), `d3d8` and `d3d10core` unchanged.
  Lock: `components.dxvk`, `components.vkd3d_proton` (a `patches` list with each patch's origin).
- `runtime_build.py verify` and `components`: OK. Host tests: `tests/test_runtime*.py` 313 OK (5 skipped); app — tests of the
  changed modules OK, GPU build without warnings.
- The full patch map (group → Wine patches → files, hashes): `third_party/prospero-win/UPSTREAM.json` (`fork.patches[].origin`) and
  [third_party/prospero-win/README.md](../../third_party/prospero-win/README.md).

## 5. Package, deployment and rollback

Package stage (2026-11-16 05:08, host; `.toolchain/runtime/package/0.2.0-ps5steam.21/`):

| Artefact | SHA-256 | Notes |
| --- | --- | --- |
| `ps5steam-runtime-0.2.0-ps5steam.21.zip` | `cad701e727ca11c4c26cd5909c5d0b510218f8069f50d92885b2a93ca92dc934` | 352,565,599 B; 2412 files in the manifest, 2424 in the zip, 974,123,190 B unpacked (`.20`: 787 MB); two identical runs |
| `ps5steam-runtime.json` (manifest) | `9f29983f60ab1a458fefc499cbfcc0c64701fae857c698637e4b764e9822367d` | 26 capabilities |
| template `ps5steam-template-0.2.0-ps5steam.21.zip` | `2d89352ce30f117321e9394a31aee32a2fe0a1a3b2e4662f028db8c3a62154ef` | 1932 files, 136,970,625 B; three identical runs; against `.20` only d3d9/d3d11/dxgi/d3d12core/winegstreamer (system32 + syswow64) and `template.json` change |
| lock copy `UPSTREAM-0.2.0-ps5steam.21.json` | `d33936a7254711115977e81ad34b39dc34b804f5bf017520db882c145d485924` | = `third_party/prospero-win/UPSTREAM.json` (checked in the Release stage) |
| title `eboot.bin` | `6014da6d6ccd9f156dd9d006ef8984115c4d9c444f2131f937eb34c36814a0b5` | fork 0001–0072 |

Against `.20`: 15 new zip members (sources 0060–0072, `dxvk/0007`, `vkd3d-proton/0002`), 80 changed, 0 removed.
Folder for a manual upload: `dist/console-upload-runtime21/` (`UPLOAD.txt`: rename the template folder `.20` → `.21` + 106 files,
415.4 MB, manifests last). Tests: `tests/test_runtime21.py`. Deploy only with the user's consent —
MORNING_2026-11-16_PEERS.md, trials: RUNTIME_21_VERIFICATION.md.

Rollback to `.20` through the lock (the `.20` package is complete — 2409 files — so it overwrites the 17 changed modules and the 60
modules `.21` replaces with the `.20`/release copies; `runtime_deploy.py` deletes nothing):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.20/UPSTREAM-0.2.0-ps5steam.20.json
```

App 1.1.8 on `.20` is safe: without `chromium_memory`/`game_locale` it writes neither `PW_CHROMIUM_MEMORY` nor `LC_ALL`; the
other app changes (recipes, engine rules, processor keys, `SteamGameId` in `user.reg`, `DXVK_CONFIG_FILE`) work on any runtime.
Undoing one change without a full rollback: `[debug] env RADV_PS5_PS_WAVE64=1` (wave64), `PW_PS5_GPU_REGION=0` (memory layout),
`PW_DATA_RESERVE_MB=0` (raw free space).
