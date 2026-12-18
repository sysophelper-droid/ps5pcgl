# Launching games, returning and per-game tiles

[Polska wersja](../GAME_LAUNCH.md)

Package WP-F. Runtime, profiles and prefixes: [GAME_RUNTIME.md](GAME_RUNTIME.md). Research:
research/PROSPERO_WIN_INTEGRATION.md §3, §10. Evidence and PS5 trials:
GAME_LAUNCH_VERIFICATION.md.

## 1. Modules

| Module | Role |
| --- | --- |
| `src/runtime_launch.{c,h}` | Handing the game over to `PPSA99995`: argv, `LaunchParameters`, order of methods, launch journal, return analysis (argv, `next.txt`, `session-N.log`), argv parser of our application (`--launch steam:<appid> --exit-after-game`). Injected backend (function pointers). |
| `src/psfwd_tile.{c,h}` | Per-game tile in PS5 Forwarder Format v1 (`forwarder.json`, `param.json`, 512×512 icon from the cover), ID allocation, removal, client of the launcher at 127.0.0.1:10199. |
| `src/smp_client.{c,h}` | ShadowMountPlus `http://127.0.0.1:10101`: registration state, adding a source + scan, removing a source, uninstalling. |
| `src/game_launch.{c,h}` | (integration, wave 3) Launch pipeline on top of the wave 1–2 modules: preparation (stages 1–8), start (9), post-session handling, download manager hook (`release`, `forget`), game tile. Services (download manager, catalog, console backend, 127.0.0.1) injected through `GameLaunchOps`. |

## 2. Launch sequence (from the library)

Preparation (`game_launch_prepare`, the UI bridge's “ui-io” thread, `launch_preflight`) — each stage reports
progress on the launch screen and ends with a fixed error code + a Polish detail (§2a):

1. **Runtime** — private root on `/data` (Lapy grant), `runtime_check(QUICK)` of the `PPSA99995` folder
   (version, `capabilities`).
2. **Game files** — folder from the manager's install table (`download_app_state` + storage ready; an unfinished operation
   in the queue = “busy”), the `install.rec` record in state `INSTALLED` and complete.
3. **Licence** — catalog of the signed-in account (`network_owns_app`) and SteamID; unknown (signed out) = “no
   connection”.
4. **Executable** — game profile (`game_profile_load`), appinfo with launch options and DLC ownership
   (`download_app_info` through the network thread), `.exe` files from the stored manifests, `pe_select_launch`
   (x64 preferred; the user's override takes precedence), `pe_parse`, `steamstub_detect`. With a file chosen by
   the player (“Game profile” → Launch file) that file is analysed: its architecture goes into the profile (`arch`),
   and detection still describes the file from Steam (its architecture is read separately — “Automatic” restores it in full).
   The manifest files also provide signals of native DualSense support (`SDL2.dll`/`SDL3.dll`, `libScePad*.dll`,
   `Unity.InputSystem.dll`, `Rewired_Core.dll`) for the game's default pad ([GAME_PROFILES.md](GAME_PROFILES.md)).
5. **SteamStub** — supported variant: `steamstub_unwrap_file` on the copy `<exe>.ps5steam.exe` with the licence from
   stage 3 (an overlay identifier of another application requires its licence); an up-to-date copy (not older than
   the original) is reused. `game_profile_apply_detection` + saving the profile **always** (DRM/compatibility state
   on the details screen, also after a refusal); the session result (works/problems) survives a new detection without a blocker.
   The save is a merge under the store lock (`profiles.lock`): re-reading the newest record and changing only the launch
   fields (detection, DRM, compatibility without overwriting the player's choice, copy without SteamStub; after a session: last played
   and compatibility). The player's overrides and what they cover, controls, graphics and DirectDraw saved in the meantime
   stay — and they are what goes into this launch. The same applies to the editor (`game_launch_profile_edit`)
   and the `release`/`forget` hooks. The UI bridge does not start preparation or the game start while a save of this game's editor
   is queued or in progress (unsaved changes of an open editor are saved first).
   Refusal: “unsupported” (variant 2.x, anti-cheat, launcher, architecture) or a mark in the profile.
6. **Steamworks** — when the installation has `steam_api(64).dll`: `steamworks_apply(emulator = <runtime>/steamworks)`
   with owned DLC, installed depots, Cloud rules and language; the original as `.orig`.
   - DLC (wave 4): appinfo depots with a `dlc_appid` owned by the account **plus** `GameLaunchOps.owned_dlc`
     (`download_app_dlc`: the game's `extended/listofdlc` narrowed to the account's licences — also DLC without depots, unlocked
     in the game files). No duplicates, no 0 and no AppID of the game itself, ≤ `STEAMWORKS_DLC_MAX` (4096). A list error does not abort
     the launch (DLC from depots remain); `runtime.stage 822` with the number added.
   - Language of `configs.user.ini` (wave 4): `steamworks_language_resolve(GameLaunchOps.language)` — the player's choice from
     settings or the console system language (`sceSystemServiceParamGetInt(SCE_SYSTEM_SERVICE_PARAM_ID_LANG)` →
     Steam name: Polish → `polish`, English US/GB → `english`, pt-BR → `brazilian`, es-LA → `latam`,
     Korean → `koreana`, Chinese → `schinese`/`tchinese`; unknown → `english`). The same language selects depots.
   - Other owned apps (1.1.8, item 23a of research/PEERS_2026-11-16.md): the Source SDK Base apps
     (215, 218, 243730, 243750) the account owns (`GameLaunchOps.owns` = 1; an unknown licence does not count) go to
     `SteamworksIdentity.owned_apps` → gbe's `owned_app_ids.txt` and `depots.txt` (Black Mesa asks for 215), never to the DLC list.
7. **Prefix** — template `<root>/runtime/template/<runtime version>/` → `/data/prospero-win/prefixes/steam-<appid>`
   (`runtime_prefix_prepare`, progress in bytes, cancellation with ○).
   - Registry from the runtime package (runtime `0.2.0-ps5steam.4`, 2026-10-27): with the `media` capability the file
     `<runtime>/prefix-media.reg` (Media Foundation/DirectShow classes of `winegstreamer`, like PC5's `pc5/prefix-media.reg`),
     with `dotnet` — `<runtime>/prefix-dotnet.reg` (.NET registry from `winemono-support`) merged into the prefix's `system.reg`
     (`runtime_prefix_registry`). A prefix from the `.3` template keeps its registry on refresh (`drive_c/windows`), and
     wineboot does not work in the title, so without this step old prefixes would not know the new classes. Key sections from the fragment
     replace the same keys in `system.reg` (case-insensitive), the rest stays byte for byte; `System\…` sections
     (devices, services) are skipped — PC5 1.8.7's `prefix-media.reg` has, besides 64 class keys, four
     `System\ControlSet001\Enum\WINEBUS…` keys of its own prefix (checked: merging this file gives 64 sections); the marker
     `<prefix>/.ps5steam-reg-<media|dotnet>` with the SHA-256 of the fragment makes subsequent launches a no-op, a new fragment (new
     runtime) is merged again. Format: Wine registry text relative to HKLM (like `system.reg`; optional header
     `WINE REGISTRY Version 2`, `;` comments, `#arch=` before the first section); a regedit/UTF-16 file → `EINVAL`.
     Limits: fragment 1 MiB, 8192 keys, `system.reg` 32 MiB. The step is “best effort” — an error does not abort
     the launch (`runtime.stage 855` / `runtime.failed 855`). The same applies to Epic games (after the EOS overlay).
     Since 1.2.0 (runtime `.23`, PEERS B32, Wine 1138) also `<runtime>/prefix-wgi.reg` (WGI classes `ArcadeStick`/`FlightStick`) —
     without a capability (the capability word is full): merged when the file is in the runtime folder (kind 2, stamp `wgi`);
     an older runtime has none — nothing.
     Since 1.4.5 (runtime `.39`) also `<runtime>/prefix-cjk.reg` (CJK fallback font, Noto Sans CJK SC): migration of prefixes
     made by an older template at game start — only when the runtime has that file and the font `NotoSansCJKsc-Regular.otf`
     is in the prefix or in the ready base layer of its version; `runtime_prefix_cjk_registry` adds missing
     `Fonts`/`FontSubstitutes` values and appends `SystemLink` links at the end of the list (existing values and order win), kind 3,
     stamp `cjk` (`runtime.stage 855` = 12 merged, 13 already present, 14 error).
     Since 1.0.12, at every start (every runtime, every provider): the key `HKLM\System\…\ComputerName\ActiveComputerName`,
     which Wine reads in `GetComputerName` and which only wineboot creates (a volatile key from the `ComputerName` name) —
     wineboot does not run in the title (`failed to start wineboot`). `runtime_prefix_computer_name` adds it once as a plain key
     with the `ComputerName` key's name (when missing or longer than 15 characters: `PS5`). Without it Minion Masters (Unity
     IL2CPP) read address 0 in `GameAssembly.dll` (`+0x3236F6`: `GetComputerNameW` → a string from the buffer without checking
     the result). `runtime.stage 866` 0 added / 1 already there / 2 no hive; `runtime.failed 866` errno.
   - Launcher hand-off (1.0.13, runtime `.15` fork 0049): when two `[debug] env` lines are free, the profile gets
     `PW_HANDOFF=<prefix>/.ps5steam-handoff` and `PW_HANDOFF_DIR=<game folder>` (Unix paths, at most 95 bytes each); the game folder
     goes to `<prefix>/.ps5steam-handoff-dir` and an old hand-off file is removed. A launcher that starts its game writes
     `<Windows path>\n<command line>\n<working folder>\n` there and ends (Wine 1069–1072). `game_launch_finish` (after the session)
     takes a program inside the game folder ending in `.exe` as the start file, the command line's words after the program's own as
     the arguments and the working folder (all three as overrides, visible in the editor) and removes the file. The program must
     exist inside the game folder at a valid relative path. The app refuses files with the `TOOL` or `ANTICHEAT` role.
     It records accepted hand-offs from every provider in `<prefix>/.ps5steam-handoff-epic`, which also records the Epic
     argument policy. Wine 1268 completes requests to start known helpers such as `breakpad_server.exe` by returning two
     signalled handles. The game continues. Wine logs `wine-ps5: helper: count=1` when it creates both handles (0 on failure).
     Code 869 records the write, refusal or profile repair (§7).
   - Steam2 stand-in (1.1.6, Steam games only, 32-bit): without the game's own `steam.dll` (the start file's folder, the working
     folder) our `steam.dll` goes into `<prefix>/drive_c/windows/syswow64/` — written only when missing or different, another
     program's file never overwritten ([STEAM2.md](STEAM2.md)); `runtime.stage 888` 1 written / 2 already there / 3 the game has
     its own / 4 another program's kept; `runtime.failed 888` errno. Graphics of a packed start file from the DLLs beside it
     (every provider): `runtime.stage 889` ([GAME_PROFILES.md](GAME_PROFILES.md) 2d).
   - System facts and recipes in the prefix (1.1.8, night 2026-11-16, items 21, 22, 24 of
     research/PEERS_2026-11-16.md); every step best effort, at every start, written only when
     something changes (`runtime_prefix_reg_set`: a value already there is replaced in place — Wine sorts a key's values when it
     writes the hive, so nothing moves; a missing one goes right after the key's header; a missing key at the end):
     - every provider: `HKLM\Hardware\Description\System\CentralProcessor\0…n-1` in `system.reg` (volatile keys only wineboot
       writes — and it never runs in the title): `ProcessorNameString` (the CPUID brand string, without it "AMD Zen 2 8-Core
       Processor"), `Identifier` "AMD64 Family 23 Model 71 Stepping 0" (from CPUID), `~MHz` 3500, `VendorIdentifier`
       "AuthenticAMD", and the `System` key's `Identifier` "AT compatible"; n = processors from `sysconf` (1–64, more → 64, 8 without it). Values as PC5's `pc5_prefix_hardware` (Pro Evolution
       Soccer 2013's system test, Unity's CPU presets). `runtime.stage 891` 0 written / 1 there; `runtime.failed 891` errno (no Wine
       hive: nothing);
     - Steam games: `SteamGameId` and `SteamAppId` (= appid) as `HKCU\Environment` values in `user.reg` — Wine adds them to the
       game's environment at the start (`add_registry_environment`), and the title's `[debug] env` takes no such names. Our Wine
       0042's `amd_ags` hook (3321460) reads it, as do other patches that look a game up by `SteamGameId` (as in Proton).
       `runtime.stage 892` 0 / 1; `runtime.failed 892` errno; other providers — never;
     - UDK (Unreal Development Kit; idea from Playden's `AcceptUe3Eula`): the start file in `Binaries/Win32` or `Binaries/Win64`,
       beside them `Binaries/UnSetup.exe` and `Binaries/InstallInfo.xml` with one `<InstallGuidString>` → `EULAAccepted` = 1 in
       `Software\[Wow6432Node\]Microsoft\Windows\CurrentVersion\Uninstall\UDK-<guid>` (without it the game runs
       `UnSetup.exe /EULA`, which the console cannot start). `runtime.stage 893` 0 / 1 / 2 (`InstallInfo.xml` without one GUID);
       `runtime.failed 893` errno;
     - game recipes ([GAME_PROFILES.md](GAME_PROFILES.md) 2f): the program's Windows version
       (`HKCU\Software\Wine\AppDefaults\<program>` `Version`), an installer's keys (PES6) and a file beside the start file when the
       game has none (GTA IV's `commandline.txt`). `runtime.stage 894` = `RECIPE_*` bits (no names); `runtime.failed 894` errno.
   - Steam install script (`installscript*.vdf` at the top of the game folder, `install_script.c`, since 1.0.13): the `Registry`
     section (only `HKEY_LOCAL_MACHINE\Software`, `string` and `dword` values, `%INSTALLDIR%`) goes into both registry views
     (`Software\…` and `Software\Wow6432Node\…`) through `runtime_prefix_registry` (stamp `installscript`). Since 1.1.8 (item 23c
     of research/PEERS_2026-11-16.md, idea from Playden's `install_script.cpp`): language subkeys
     (`"string" { "english" { "Language" "English" } "polish" { … } }`, Far Cry 3) — only the game language's subkey
     (`install_script_apply_language`, a Steam API name), without it `english`; a language's value replaces the plain one of the same
     name; duplicate keys and values (also a `string` and a `dword` of one name) give one value: the later script's, within a script
     the language's before the plain one, then the later one in the text; scripts read in file-name order (byte-wise, at most 4).
     The language is the launch's game language (`GameLaunchReport.language`, every provider).
     Another language changes the fragment, which is merged again. `runtime.stage 868` value count / `runtime.failed 868` errno.
8. **Profile** — `runtime_presets_install`, `game_profile` → `RuntimeLaunchSpec` (table below), check of the
   generator (`runtime_profile_render`), `runtime_profile_install` (SHA-256 into the journal). Keys dependent on
   runtime capabilities are created only when the installed runtime's manifest declares them (pad tuning
   `stick_deadzone`, `trigger_deadzone` 0–50 and `rumble` 0–100 only with `deadzone` — runtime `0.2.0-ps5steam.4`;
   the default values 0/0/100 are not written, [GAME_PAD.md](GAME_PAD.md) §6).
   - 1.1.8 (night 2026-11-16): NW.js gets `[debug] env PW_CHROMIUM_MEMORY=1` only with the `chromium_memory` capability (runtime
     `.21`: Wine clears freed pages beside guarded ones and answers `STATUS_COMMITMENT_LIMIT`; off for other games);
     `LC_ALL=<ll_CC>.UTF-8` (the game's Windows locale) only with the `game_locale` capability — from the "Game language" chosen for
     the game, else from the app language (`i18n_posix_locale`: `pl` → `pl_PL.UTF-8`, `en` → `en_US.UTF-8`, a community code — its
     region or the language's usual locale, unknown → `en_US.UTF-8`); the last env line when one is free (for HZD one stays for
     `VKD3D_DISABLE_EXTENSIONS`), the profile's own `LC_ALL` line wins, and without `game_locale` it is left out (an older parser
     refuses the profile). `runtime.stage 895` 1 written / 2 runtime without `game_locale` / 3 no free line / 4 the profile's line.
     A recipe's DXVK memory budget (2–6 GiB, else 4096 MiB) and its `dxvk.conf` lines in `<prefix>/drive_c/.ps5pcgl-dxvk.conf`
     (`DXVK_CONFIG_FILE=C:/.ps5pcgl-dxvk.conf`; an env line's value cannot hold `DXVK_CONFIG`'s `;`), last the game's own `dxvk.conf`
     of its working folder. A Watcom program (32-bit) → `[runtime] cpu = translator` unless the player chose the CPU
     ([GAME_PROFILES.md](GAME_PROFILES.md) 2e).
   - Epic games: the line with the exchange code is made from the profile's arguments — since 1.1.8 with the words `build_spec`
     adds (NW.js, Unity `-force-d3d11`, Godot, BlackBox `-dx11`, recipes); before, they were lost at the start. Words the Epic
     manifest's own line (`launch_args`) already has are not added again (an API word `-dx11`/`-dx12` included). The Epic start also
     reads the start file's headers and the engine rules (a fresh `Work`), so the rules of the PE image (Watcom, the OpenGL year)
     hold as at prepare.
   - Direct3D 12: detected D3D12 (import of `d3d12.dll`, a bundled Agility SDK `D3D12Core.dll`, the name `d3d12.dll` in the exe)
     with the `vkd3d` capability → D3D12 path (`dll_overrides = d3d8,d3d9,d3d10core,d3d11,dxgi=n;d3d12,d3d12core=n,b`,
     `graphics = dxvk`: VKD3D-Proton from the prefix over DXVK's `dxgi`, like PC5 and upstream PR #711). Without `vkd3d`: a game that
     also imports older Direct3D (or has only a soft signal) gets DXVK (`graphics_fallback`,
     `runtime.stage 857`); a game with only the `d3d12` import and the player's explicit choice “D3D12” → “The game needs Direct3D 12,
     but this runtime has no VKD3D.” („Gra wymaga Direct3D 12, a ten runtime nie ma VKD3D.”).

Between 8 and 9 the UI bridge runs Steam Cloud before the game (`download_cloud_sync(BEFORE_LAUNCH)`, conflict = the player's
decision). Start (`game_launch_start`, `launch_start`): `runtime_profiles_sync` (the game first, then installed games
that already have a `.profile`; a full list of foreign entries = “Library full”), then
`runtime_launch_start(backend, request, result)`:

1. Session = UUID v4 (entropy from `KERN_ARND`; without it — a deterministic identifier, it is not a secret).
2. argv (≤ 8 words, ≤ 512 B): `profile=steam-<appid>`, `session=<uuid>`, and `return=PPSA99587`
   (both library and tile with the in-title runtime). The legacy separate title used `exit=1` for tiles. Unknown words are ignored by an unpatched runtime version (checked with the v0.2.0 parser in tests).
3. Journal `<root>/launch/<session>.json` in state `launching` **before** the call (the system will close our application).
   The oldest entries beyond 16 are removed.
4. Methods in order (the first accepted wins; the result of each is saved in `codes[3]`):
   1. `sceLncUtilInitialize` (0 or `0x80940018` = ready) → `sceLncUtilLaunchApp(title, argv, {32, user, 0, 0, check_flag=0})`;
   2. `sceSystemServiceLaunchApp(…, check_flag=1)` (SkipLaunchCheck after the `/data` grant, Playden pattern);
   3. psfwd launcher 10199 (started through elfldr if it is silent).
   Acceptance: top bit of the code cleared or `0x80940010` (“queued”: the system will close the caller and start the target);
   for psfwd: stage 0, or stage 3 with both codes `0x80940010`. Without a user in the foreground, 1 and 2 are skipped.
5. Journal → `launched` (method, codes) or `failed` + `start-failed`. The application waits up to 20 s to be closed
   (`RUNTIME_LAUNCH_CLOSE_WAIT_MS`); if it is still running — the message “Runtime did not start” (UI, WP-J).

`LaunchParameters` = `{u32 size=32, u32 user, u32 options=0, u64 crash_report=0 @16, u32 check_flag @24}` — pinned with
`_Static_assert`. The native backend resolves functions dynamically (`sceSysmoduleLoadModuleInternal(0x80000010)`,
`sceSysmoduleGetModuleHandleInternal`, `sceKernelDlsym`), because static imports are empty on this path (Playden).

### 2a. Pipeline error codes and texts (`GAME_LAUNCH_E_*` → `UI_LAUNCH_E_*`)

| Code | Stage | Text (screen) | Example detail |
| --- | --- | --- | --- |
| `UNAVAILABLE` | 9 | “Launching games is not available in this version yet.” | build without the console backend (payload) |
| `RUNTIME_MISSING` / `RUNTIME_DAMAGED` | 1, 6, 7 | “Prospero Win … is missing…” / “The game runtime files are incomplete…” | “Game runtime files are missing.”, “No Windows environment template for this runtime version.” |
| `NO_DATA` | 1 | “No access to /data…” | — |
| `NOT_INSTALLED` / `BUSY` | 2, 4 | “The game is not installed…” / “The game has an unfinished operation in the download queue.” | “The storage with the game is unavailable.”, “The game files are incomplete. Use the Verify files option.” |
| `LICENSE` / `OFFLINE` | 3, 4, 5 | “This account has no license for this game.” / “No connection to Steam…” | “Sign in to Steam to confirm the licence.” |
| `EXECUTABLE` | 4, 5 | “The game's Windows executable was not found.” | “The game's executable does not exist.” |
| `UNSUPPORTED` / `DRM` | 5, 8 | “This game is not supported.” / “This game's DRM is not supported.” | “unsupported: anti-cheat”, “unsupported: SteamStub 2.1 (x86): …”, “The game requires Direct3D 12, and this runtime has no VKD3D.” |
| `STEAMWORKS` | 6 | “Could not prepare the Steamworks layer.” | `steamworks_message` |
| `PREFIX` / `SPACE` | 7 | “Could not prepare the Windows environment…” / “Not enough space on /data…” | “The Windows environment template is damaged.” |
| `PROFILE` / `LIBRARY_FULL` | 4, 8, 9 | “The game profile is invalid…” / “The Prospero Win library is full…” | “The game settings require a newer runtime version.” |
| `REFUSED` / `CANCELLED` / `FAILED` | 9 / any / any | “The system did not start…” / “Launch cancelled.” / “Could not launch the game.” | errno in the report |

**Mapping `game_profile` → `RuntimeLaunchSpec`:** paths relative to the installation (the copy without SteamStub, if there is one)
to `Z:\…`; graphics `auto/dxvk/opengl/gdi` 1:1, `d3d12` only with `vkd3d` (otherwise a refusal) — detected or chosen
in the editor (row “Graphics”, `GAME_OVERRIDE_GRAPHICS`); `ddraw = WINE` (row “DirectDraw”: Wine built-in) →
`ddraw_builtin` → `dll_overrides … ;ddraw=b` (the generator removes any other mention of `ddraw`, limit 256 characters);
controls without the player's choice — default preset from detection (old DirectDraw/D3D8 games without XInput → keyboard
`arrows`, [GAME_PROFILES.md](GAME_PROFILES.md) §2), and the default pad is DualSense only for a game with native DualSense support
on a runtime with the `dualsense` capability (otherwise an Xbox pad); modes `XINPUT`/`MIXED` →
`xinput`, `KEYBOARD_MOUSE` → `keyboard`, `DUALSENSE` → `dualsense` with the `dualsense` capability (without it XInput,
`input_fallback`); preset `xinput`/`arrows` → `ps5steam-xinput`/`ps5steam-arrows`, `wasd-mouse` → `ps5steam-wasd`
(with `stick_keys`) or `ps5steam-mouse`; in keyboard mode every button explicitly (`none` for free ones), in mixed mode
only the assigned ones; stick directions only with `stick_keys`; the dead zone is not emitted (the runtime does not have it).

**“Game profile” → `.profile`** (keys of the pinned v0.2.0 parser, without runtime capabilities; contract with the v0.2.0 parser
and the fork's parser: `tests/test_runtime_prospero.py`, `tests/test_game_launch.py`):

| Game profile | `.profile` |
| --- | --- |
| Launch file (player's choice) | `executable = Z:\…\<file>` (the copy of this file without SteamStub, if one was created), `architecture` from its PE header |
| Parameters (≤ 511 B, even number of `"`) | `arguments = …` (omitted when empty) |
| Working directory | player's choice → `working_directory = Z:\…\<folder>`; automatic → folder from the Steam options for the file from Steam, the file's folder for another file |
| Desktop resolution / Scaling / View / FPS counter | `[display] desktop = WxH` (automatic 1920x1080), `scaling = fit\|integer\|stretch`, `view = desktop` (only when selected), `show_fps = true\|false` |
| Processor for 32-bit games | `[runtime] cpu = native\|translator` — only `architecture = pe32` (omitted for pe64) |
| Thread scheduling / Shared input / Fast clock | `[runtime] thread_scheduling = true`, `shared_input = true`, `fast_clock = true` (only when enabled) |
| Environment variables (≤ 5) | `[debug] env = NAME=VALUE` — rules in `src/prospero_env.h`; the generator rejects the rest (`RUNTIME_E_ENV`) |

The list of `.exe` files and folders to choose from comes from `game_launch_list_files` (“ui-io” thread, under the pipeline lock): installation
manifests (without symlinks), `pe_classify_path` (role), the PE header of each shown file (architecture); at most 31
files (game, launcher, other, tools at the end; shallower and larger first) and 31 folders (game folder, folders of
`.exe` files, then the rest from the shallowest); `*_total` = how many were found. A game not installed (or with an unfinished operation
in the queue) → 1 (“no files to choose from”).

## 3. Return and session result — `runtime_launch_recover`

- A patched runtime (`RUNTIME_CAP_RETURN`, patch 1 of our fork — WP-K) starts us with `from=prospero-win session=<uuid>
  exit=<code|unknown>` → `runtime_launch_parse_return`. Unpatched: the game returns to the prospero-win launcher, the user returns
  via Home; at start we take the last journal entry in state `launching/launched`.
- Log: `next.txt` → searching `session-(next-1) … ` backwards (8 entries); the first line
  `PW_REPORT/1 … profile=steam-<appid> … time=<epoch>` must match the game and the time (from start −5 s to +15 min).
  Only the header is read first, the whole file only after a match (≤ 4 MiB from the budget; larger → result “unknown”).
- Classification (prospero-win v0.2.0 records):

| Result | Condition |
| --- | --- |
| `crash` | `PW_WINE64 fault signal=` (not `fault_top`, that is page statistics) |
| `start-failed` | `session_end reason=start-failed` or `done status≠0` without an image |
| `close-timeout` | `session_end reason=close-timeout` (the game did not close within 5 s) |
| `clean` | `exit` / `reason=wine-exit` and the game showed an image (`loading done by=…` ≠ `no-memory` or `alive …` with `shown>0`, `vk_shown>0` or `vk_flips>0` — Vulkan games: DXVK/VKD3D/Zink on RADV skip `shown`; since 1.1.1) |
| `no-frame` | ended without any frame |
| `unknown` | log cut off (closing from the PS menu, title crash) — then the `exit=` code from argv decides (0 → `clean`, other → `crash`) |
| `no-log` | no matching log |

- Journal → `ended` with the result and time; then `game_launch_finish`: “last played” = session start, compatibility
  (when the player has not set it and the game is not “unsupported”): `clean` → “Works”, `crash`/`no-frame`/`start-failed` →
  “Problems” with the note “last session: …”, `close-timeout` → “Problems” only from “Unknown”. The UI bridge runs
  Cloud after the game (WP-G) after sign-in. Since 1.1.1 the result screen after the return opens over the game's details, so
  "Close" goes back to the game (settings, Play again), not to the library.
- The launcher stays open after a game launched from a tile exits. It processes the session result, playtime and Cloud sync immediately.
- Since the night of 2026-11-15 (P1): `game_launch_finish` also stores the session's **reason** from the same log (missing DLL /
  MFC → Visual C++, wrong architecture, installer, OpenGL, crash module + offset) in `<private>/launch/<stem>.last`; the game
  details show "Last session: …" — [SESSION_REASON.md](SESSION_REASON.md).
- Stage 7 after `runtime_prefix_prepare` finishes a waiting "Reset Windows…" (`prefix_reset_finish`) —
  [WINDOWS_RESET.md](WINDOWS_RESET.md).

### Launch again after settings are adjusted (1.4.5)

After a crash, an exit before the first frame, a start error or a close timeout, the result screen asks the player to launch
again if the app saved a launch setting change for that game. The message lists the changes using fixed labels.
"Launch again" starts the normal launch flow for the same game, including sign-in and Epic session checks. The button stays
disabled while its Cloud upload is pending or active. "Close" and ○ return to the game's details.
After a clean exit, the result says the launcher closed before the game opened if Wine confirmed the hand-off, the app
saved a change, and either the log shows no completed loading or presented frames, or the session lasted under 180 seconds.
With a missing log or unknown outcome, a newly saved executable gives the general relaunch notice.

If the app also detected a memory issue, the existing consent question appears on the same screen. The relaunch button
waits while the answer is being saved. The player can then launch again with the updated profile.
See the [game profile](GAME_PROFILES.md) for what gets saved.

## 4. argv of our application

`runtime_launch_parse_app_args`: `--launch steam:<appid>` (or `--launch=steam:<appid>`) and optionally `--exit-after-game`;
appid 1–4294967295 without leading zeros; other words ignored; an invalid `--launch` → `-1` (`main.c`: `runtime.failed 850`,
normal start). Tile path (integrated): `main.c` → `ui_bridge_net_set_launch` → after sign-in and loading the
catalog and the install table (at most 60 s) the same progress screen → Cloud before the game →
`runtime_launch_start(origin=TILE)`. The `--exit-after-game` flag identifies the tile launch in the journal. The in-title runtime
receives `return=PPSA99587` and returns to PS5 PC Game Launcher on game exit.

## 5. Per-game tile (psfwd)

- Folder `/data/homebrew/PPSA992xx–998xx/`: `eboot.bin` + `sce_module/libc.prx` **byte for byte** from the psfwd template (SHA-256
  pinned, copied from `<app0>/psfwd/`, mode 0777), `forwarder.json`
  `{"format":"ps5-forwarder/1","target":"PPSA99587","args":["--launch","steam:<appid>","--exit-after-game"],"creator":"PS5Steam"}`,
  `sce_sys/param.json` (identical to `psfwd_param_json`, `contentId UP9000-<ID>_00-PS5FORWARDER0000`), `sce_sys/icon0.png`,
  and our record file `ps5steam-tile.json` (`{"format":"ps5steam-tile/1","appid":…,"title_id":…}`; readers ignore it).
- Built alongside (`.staging-<ID>`) and `rename`; an update of the same appid replaces the folder (`.old-<ID>`), and without a new cover
  keeps the existing icon (SPEC §4).
- ID: the lowest free in 99200–99899, skipping reserved ones (SPEC §5 + target registry + PPSA99587/PPSA99995) and
  existing folders; on install we additionally ask ShadowMountPlus whether the ID belongs to another application.
- Icon: PNG 512×512 RGB (deflate “stored”, valid CRC/Adler), the cover scaled bilinearly keeping proportions on a
  `#172638` background; without a cover — a placeholder spine.
- SMP registration after writing the folder; a registration failure does not remove the tile (SMP scans every 15 s), state in the report.
- Removal: only a folder with our `ps5steam-tile.json` (appid and ID must match) → first the folder (otherwise the scanner adds it
  again), then `manual/remove` and `games/uninstall`.
- “Remove tile”, the user's permanent opt-out (`tiles-optout.lst`) and tile state detection (`psfwd_tile_status`):
  `docs/GAME_TILES.md` (2026-10-28). Automatic creation (`PsfwdTileSpec.user_request = 0`) does not recreate a tile
  that the user removed (`ECANCELED`).

### Launcher 10199 (`psfwd_launcher_launch`)
Request 0x1020 B LE (`PFWL`, version 1, target 16 B, argc ≤ 64, bytes ≤ 4096), response 0x18 B (stage, two codes, user).
No response on the port → `launcher.elf` through elfldr (send, close the sending side, read until closed) and up to 3 s
of waiting. Stage 3 with two `0x80940010` = queued (success).

### The “Create tile” action (integration)
Game details → `UI_INTENT_TILE` → “ui-io” thread → `game_launch_tile`: requires the `/data` root (otherwise `EACCES`,
message “Tiles require access to /data.”), the cover from the UI slot (180×270) or a placeholder spine, template
`<app0>/psfwd`, `psfwd_tile_install` + SMP registration. Result: 0 registered (“Home screen tile created.”), 1 created,
registration in progress/uncertain (“The tile appears after ShadowMountPlus refreshes.”), -1 error. The option “Game tile after
install” does the same for installs completed while the application is running.

### Cleaning up `profiles.lst` at application start (wave 4)

`game_launch_profiles_cleanup(ops, &dropped)` — once after start, on the “ui-io” thread (the bridge's `launch_cleanup`), when the manager's
install table is ready: removes our `steam-<appid>.profile` lines whose `.profile` does not exist or whose game is not
in the install table (`ops->installed`). Foreign lines stay in place, `.profile` files are not deleted, and when nothing
is stale — the file is not rewritten. Without the `/data` grant it does nothing; a runtime that cannot be
checked also leaves the list unchanged (unknown limit 32/128). A game on a disconnected USB drive also
drops off the list; its next launch adds it back as the first one. A full table (≥ 128 games) never
removes lines because of absence. In passing, the same run checks the runtime (`runtime_check QUICK`) — the UI knows
its state and capabilities from the start. `runtime.stage 843` (number of removed lines).

### Download manager hook (`DownloadConfig.prepare_game` / `forget_account`)
`game_launch_release` (before “Verify files”, update, move, uninstall): `steamworks_restore`
(original DLLs), removing the `*.ps5steam.exe` copy from the profile (DRM goes back to “SteamStub”); uninstall additionally
removes the tile (folder + SMP), `steam-<appid>.profile` and its line in `profiles.lst` (foreign lines stay, the prefix with
saves stays). A cleanup error never blocks a repair (returns 0, `runtime.failed 841`).
`game_launch_forget` (after sign-out or an account change, once per installed game folder): `steamworks_forget`
(`configs.user.ini` with the SteamID, ticket) and the copy without SteamStub (tied to the account's licence).

## 6. ShadowMountPlus (`smp_client`)

Semantics as in Playden's `title_registry.cpp`: `POST /api/v1/games {}` → title state: `ABSENT`, `PENDING` (reported, waiting for
a scan), `READY` (`installed && source_available && source_type=folder`), `COLLISION` (different path, unmanaged, two rows),
`UNAVAILABLE` (an incomplete list never means absence). A “tombstone” row after removal is treated as absence.
`register`: READY/PENDING → we send nothing; ABSENT → `manual/add {"path":"/data/homebrew/<ID>"}` + `scan {}`; no response
after `add` → “uncertain” (`ETIMEDOUT`, from then on we only ask); a failed `scan` → `SCAN_DEFERRED` (success). Allowed only
`PPSA99995` and the tile range (without `PPSA99587`). HTTP/1.1, `Connection: close`, `Content-Length`/chunked/until close,
response ≤ 1 MiB, timeout 5 s; worker thread only.

## 7. Diagnostics

| Event | `result` | `error` |
| --- | --- | --- |
| `runtime.stage` | 500 launching (error = 0 library / 1 tile); 501/502/503 accepted by LncUtil/SystemService/psfwd; 510 resolved functions (bits 1 Lnc, 2 SystemService) | 1 = queued |
| `runtime.failed` | 500 all methods refused; 501 journal not saved (start aborted); 502 journal after start; 503 `psfwd/launcher.elf` with a SHA-256 different from the pinned one (not sent to elfldr) | last SCE code / errno (`EBADMSG`) |
| `runtime.stage` | 600+result (600 unknown … 606 no log) | frames displayed (≤ 10⁶) |
| `runtime.failed` | 602 saving the journal after return | errno |
| `runtime.stage` / `runtime.failed` | 700 SMP (error = stage `SMP_STAGE_*`), 701 `manual/add` failed | stage |
| `runtime.stage` | 710 tile saved (error 1 = replaced), 711 tile removed (error = SMP stage) | — |
| `runtime.failed` | 710 template/arguments, 711 no free ID, 712 writing the folder, 713 removal (after moving the folder to `.removing-<ID>` the SMP registration is removed anyway) | errno |
| `runtime.stage` | 801–809 start of a pipeline stage (1 runtime … 8 profile, 9 start) | 0 |
| `runtime.failed` | 801–809 pipeline stage ended with an error | `GAME_LAUNCH_E_*` |
| `runtime.stage` | 820 game prepared (`GAME_DRM_*`), 821 handed to the runtime (origin), 822 list of DLC without depots (added), 830 profile after the session (result), 840 `release` hook (operation), 842 `forget` hook, 843 `profiles.lst` cleanup (removed lines), 845 tile (SMP stage), 864 PhysX libraries from the game's installer (written; [PHYSX.md](PHYSX.md)) | as described |
| `runtime.failed` | 841 cleanup in the `release`/`forget` hook (Steamworks status / errno), 843 writing `profiles.lst` during cleanup (errno), 850 invalid `--launch` in the application arguments | code |
| `runtime.stage` | 855 registry from the runtime package (error = kind × 4 + state: kind 0 `media`, 1 `dotnet`, 2 `wgi`, 3 `cjk` (1.4.5); state 0 merged, 1 already present, 2 error), 856 pad tuning written into `.profile` (1), 857 D3D12 without VKD3D → DXVK (1) | as described |
| `runtime.failed` | 855 registry merge failed (e.g. `ENOENT` file missing in the package, `EINVAL` format) | errno |
| `runtime.stage` / `runtime.failed` | 869 hand-off from the game's launcher | stage 1 profile saved, 2 executable role refused, 3 repair saved. Failed 0 read or validation, 2 profile write, 3 marker write, 4 repair write |
| `runtime.stage` / `runtime.failed` | 880 reason of the last session ([SESSION_REASON.md](SESSION_REASON.md)): stage = `SESSION_REASON_*` code, for a missing MFC a second event 1000000 + Visual C++ year; failed = errno of the `.last` write | as described |
| `runtime.stage` / `runtime.failed` | 881 "Reset Windows…" ([WINDOWS_RESET.md](WINDOWS_RESET.md)): 1 begun, 2 finished, 3 finished (the rest of the old tree waits), 4 nothing to reset; failed = errno | as described |
| `runtime.stage` / `runtime.failed` | 890 engine rule ([GAME_PROFILES.md](GAME_PROFILES.md) 2e): 1 NW.js, 2 FNA without FNA3D, 3 MonoGame DesktopGL, 4 SIL, 5 XNA, 10 Watcom, 11 OpenGL-only program; 891 processor keys; 892 `SteamGameId`/`SteamAppId`; 893 UDK `EULAAccepted`; 894 game recipe (`RECIPE_*` bits: 1 graphics, 2 memory, 4 `dxvk.conf`, 8 arguments, 16 Windows version, 32 file, 64 installer keys, 128 WineD3D, 256 view, 512 env line (1.4.3) — never a name); 895 `LC_ALL` (1–4) | as described; failed = errno |
| `runtime.stage` / `runtime.failed` | since 1.2.0 ([GAME_PROFILES.md](GAME_PROFILES.md) 2e–2h): 896 `WINE_D3D_CONFIG` (1 vulkan, 2 no3d, +10 with `VideoMemorySize`, 3 runtime without `wine_d3d_config`, 4 no free line, 5 the profile names the variable itself); 897 `.23` switches (bits: 1 `PW_SMALL_SECTIONS`, 2 `PW_SAFE_SUSPEND`, 4 `PW_CHILDREN`, 8 option without `child_processes`, 16 no line for `PW_CHILDREN`, 32 one-process words left out, 64 a switch left out); 898 `libcef.dll` proxy (`CEF_PROXY_*` code +10 off +100 Chromium 138+); 899 MSI packages ([MSI_PACKAGE.md](MSI_PACKAGE.md)); 900 game fixes table (`GAME_FIXES_*` bits); 901 "DXVK" 3.1.1 (1–6, +10) | as described; failed = errno |
| `runtime.stage` / `runtime.failed` | 906 (1.4.5) memory fix after a crash ([GAME_PROFILES.md](GAME_PROFILES.md) "Memory fix after a crash"): 1 question on the result screen, 2 answered before, 3 runtime without Wine 1266, 4 variable named, 5 runtime unreadable, 6 refusal in the log outside the 180 s window, 10 Yes written, 11 No written | failed = errno (ENOSPC: no free env line) |
| `runtime.stage` / `runtime.failed` | since 1.4.5 (§9): 885 = 7 base layer ready after waiting for the background job; 407 background job (1 started, 2 installed, 3 ready already, 4 skipped, 5 cancelled; failed = errno), 408 its time in ms, 409 how long a game start waited, in ms; 920 file-system types at the DXVK 3 check (10 × `/data` class + game class); 921 start file list (1 from the kept one, 2 built and kept, 3 built, not kept, 4 built, keeping failed; failed = errno of reading it), 922 its time in ms | as described |

## 8. UI texts (for WP-J; English, Polish original in parentheses)


| Situation | Text |
| --- | --- |
| No runtime | “Prospero Win (PPSA99995) is missing. Install the runtime package.” („Brak środowiska Prospero Win (PPSA99995). Zainstaluj pakiet runtime.”) |
| Runtime damaged | “The game runtime files are incomplete or damaged. Install them again.” („Pliki środowiska gier są niekompletne lub uszkodzone. Zainstaluj je ponownie.”) |
| No `/data` | “No access to /data. Start elfldr (port 9021) and try again.” („Brak dostępu do /data. Uruchom elfldr (port 9021) i spróbuj ponownie.”) |
| Emergency migration | “Could not move data to /data. We will try again at the next start.” („Nie udało się przenieść danych do /data. Spróbujemy ponownie przy następnym uruchomieniu.”) |
| Unreadable old data | “Previous application data is unavailable. Sign in again with a QR code.” („Poprzednie dane aplikacji są niedostępne. Zaloguj się ponownie kodem QR.”) |
| Start refused | “The system did not start the game runtime.” („System nie uruchomił środowiska gier.”) |
| Not closed after 20 s | “The game runtime did not start. Try again.” („Środowisko gier nie wystartowało. Spróbuj ponownie.”) |
| prospero-win library full | “The Prospero Win library is full (32 entries). Remove unused profiles.” („Biblioteka Prospero Win jest pełna (32 pozycje). Usuń nieużywane profile.”) |
| Result: crash / no image / forced close | “The game ended with an error.” / “The game ended before displaying anything.” / “The game did not close and was terminated.” („Gra zakończyła się błędem.” / „Gra zakończyła się przed wyświetleniem obrazu.” / „Gra nie zamknęła się i została zakończona.”) |
| Tile | “Home screen tile created.” / “The tile appears after ShadowMountPlus refreshes.” / “Could not create the tile.” („Utworzono kafelek na ekranie głównym.” / „Kafelek pojawi się po odświeżeniu ShadowMountPlus.” / „Nie udało się utworzyć kafelka.”) |

## 9. Faster game start (1.4.5: O11, O8, O10)

Console trials: GAME_LAUNCH_VERIFICATION.md. Source: research/PEERS_2026-12-12.md §1.

### Wine base prepared ahead (O11)

The first game after a runtime change waited in stage 7 for the base layer `<pw>/base/<version>/` (`runtime_base_install`, a copy
of the template's `drive_c/windows` files with SHA-256 checks). Now a background thread prepares the layer
(`runtime_base_background_start`, `src/runtime_prospero.c`):

- start: in `main.c` right after the runtime selection (`system_update_base_start`, before the first "Play"; a new runtime is
  selected only by restarting the app), again after the check of the Settings start-up job and after every runtime or
  template-only download/repair that ended well — always only when `runtime_fetch` has just checked the template against the
  pinned `template.json` (`template_state` OK); the job never blocks games (the Settings "busy" state is unchanged), and a
  download job stops it first (`runtime_base_background_wait`) so it never reads a template being replaced;
- the thread checks the conditions itself: the `/data` root, `runtime_check` QUICK of the active package, the `base_layers`
  capability, active version = pinned version, the template folder — otherwise it ends without writing (407 = 4); it copies only
  from a `template.json` of the pinned SHA-256 (another: `EBADMSG`, nothing written);
- the `.ps5pcgl-base` marker holds the digest of the `template.json` its files were checked against; "ready" = that digest equals
  the current template's (a repaired or replaced template of the same version installs the layer again — files of the right digest
  stay; a 1.4.4 marker without a digest too). Before the marker every folder of the layer (and `windows/` and the root) is fsynced:
  after a power cut the marker never survives without its files;
- one layer install at a time in the process (the only writer of `<pw>/base`): the background job and a game start's stage 7 share
  one "slot" (`runtime_base_shared`). A game start meanwhile waits (every 50 ms; the stage 7 bar shows the background job's bytes;
  cancelling the start ends only the wait, never the job), then calls `runtime_base_install`, which returns at once once the marker
  is written (885 = 7) — no double copy and no race on the same folder;
- a stop (app Exit: `system_update_exit`, teardown: `system_update_stop` — after it no job starts any more; the Settings start-up
  job is not detached until it has decided on the queue) is checked after every file; files are copied through
  `.ps5steam-part` + `rename`, so a stopped job leaves only good files and no marker — the next job or a game start resumes them
  (files of the right size and SHA-256 are kept). A failed job = today's path in the game start.

Expected gain: the first game after a runtime update does not wait for the layer copy (on the console so far tens of seconds in
stage 7 — to be measured: 408 vs the old stage 7 time); a game started before the job ends waits only for the rest.

### Start file list (O8)

Every "Play" loaded all stored manifests of the install (Steam/Epic/GOG) to collect the `.exe` programs, Unity files,
`steam_api`, PE hints from names and libraries read for content (`collect_files`). The result is a pure function of the manifests
and of this app version's code, so it is kept in `<game>/.ps5steam/startfiles.bin` and used again while its key matches.

- Only on the console's own storage (record `target_id` = internal storage, file system not exFAT/FAT, a real `.ps5steam` folder,
  not a link): removable storage gives no reliable snapshot of the manifests — there the list is built as before (921 = 3).
- Key (SHA-256): the app build id (any other build rebuilds the list — the collecting logic may have changed), the list limits,
  the game id, every depot of the install record (id, installed and target manifest, bytes) and the `stat` of every stored
  manifest file (device, inode, size, `mtime` and `ctime` in ns). A manifest is written atomically (new file + `rename`), so an
  update, a repair or moving the game changes the key.
- Why it is safe: the list reads no game files, only the manifests; a manifest does not change without its `stat` changing. Any
  doubt = no key and a build as before: local games (their list is a walk of the folder — a file added in a subfolder does not
  change a cheap key), a record without manifests, a manifest that cannot be checked.
- The key is computed a second time after the list is read; another one (a manifest replaced meanwhile) = rebuilt. Every kept
  name must pass the install plan's name rules (`storage_relative_path_check`: no `..`, no absolute path) and be a regular file
  inside the game folder reached without links — the file's digest only guards against damage, not against a change by someone who
  can write the game folder. Read without blocking (`O_NONBLOCK`, a FIFO refused), written through a fresh temporary file (`O_EXCL`).
- The file: magic, key, counts, entries (size, offset), names, marker files, SHA-256 of everything at the end; limit
  `8+32+20+1024×12+128 KiB+8×263+32` B (about 143 KiB). Any size, bound, string or digest error = rebuilt and written again.
  A failed write (921 = 4) does not stop the start.

Expected gain: the second and later "Play" without loading the manifests (big Steam games: tens of thousands of entries, a few
MB on `/data` or USB); the time is in 922 (built vs kept).

### File-system type (O10, diagnostics only)

The DXVK 3 quick path (no re-hashing of the DLLs) depends on whether the file system of the prefix and of the game changes the
modification time reliably (on the console `/data` is `nullfs` over `bfs`, USB is exFAT). At the DXVK 3 check (only when 3.1.1 is
wanted) the app writes one event `runtime.stage 920` = 10 × class(`/data`: the private data root) + class(game folder) — before
the check itself, so also when it fails. Classes from a fixed
list (`app_paths_fs_class`, `f_fstypename` of `statfs`): 1 `bfs`, 2 `nullfs`, 3 exFAT (`exfat`, `exfatfs`), 4 `ufs`,
5 `msdosfs`, 6 `tmpfs`, 7 `pfs`, 8 `unionfs`, 9 any other name, 0 unknown (statfs failed). No names or paths. Example:
`920 = 23` — `/data` on `nullfs`, game on exFAT.

## Night 2026-11-15: L2 at start

After the prefix (stage 7): the `cloud_folders` op (save folders, `runtime.stage/failed 882`) and — with "Steam path" on
(`options.bin`) — the `steamapps\common\<installdir>` link in the prefix the `.profile` starts the game from (`runtime.stage 883`:
1 used, 2 not possible, 3 off, 4 no installdir). DLC turned off never reach gbe. Description:
[STEAM_INSTALL_L2.md](STEAM_INSTALL_L2.md) §1, §3, §4.

### DXVK 3 in 1.4.6 (O10)

On subsequent launches the byte comparison between each prefix copy and runtime DLL also computes the marker digest.
Ten unchanged pairs now take 20 full file reads instead of 30. Matching length and modification time alone cannot establish equality.
The launcher checks the digest of the bytes it copies before renaming. It syncs DLL directories before dropping older digests and the marker directory before copying, including after an interrupted write. Filesystems without directory sync support may return EINVAL or ENOTSUP from fsync.
PS5 trials on December 18, 2026 confirmed `920=22` for internal storage and `920=23` for USB on two launches from each drive.
On internal storage, DXVK 3.1.1 library preparation took 2686 ms on the first launch (`901=11`) and 283 ms on the next (`901=13`).
Switching back to the default DXVK still needs testing.
