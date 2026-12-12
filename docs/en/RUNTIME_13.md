# Runtime `0.2.0-ps5steam.13` — the pad in Beyond: Two Souls (and Quantic Dream's engine)

[Polska wersja](../RUNTIME_13.md)

Status: 2026-11-02, **built and checked on the host, not deployed**. The console runs `0.2.0-ps5steam.12`
([RUNTIME_12.md](RUNTIME_12.md)); this iteration's app is not installed either. The app ↔ runtime contract is
**unchanged** (no new manifest capability). Rollback to `.12`: §7.

| Patch | What | Module |
| --- | --- | --- |
| fork 0039 = Wine **0999** | Quantic Dream's `EnableSteam` default turned off in memory (**pad fix, default**) | `x86_64-windows/ntdll.dll` (PE) |
| fork 0040 | the title no longer writes `runtime.ini` and removes the one `.12` wrote | `eboot.bin` |
| app (`src/`) | gbe_fork Steam Input map `steam_settings/controller/GamepadSetting.txt` for the QD engine (fallback path) | `game_launch.c`, `steamworks_layer.c`, `pe_image.h` |

Author: sysophelper. Wine series: **109** patches (108 + 0999).

## 1. `.12` on the PS5

Keyboard and mouse work (Wine 0997), the user reached gameplay. **The pad works in neither mode**:
`logs/beyond12/session-3.log` — every `input api … xinput=0 ds_reads=0`, `focus=0x11f` (foreground, active, focus in the
window), `input summary … xinput=0 ds_reads=0`. The game created neither `INPUT_API_CELL` (`libpad`/XInput) nor
`INPUT_API_ORBIS_FOR_WIN` (`libScePad`). The `runtime.ini` (20 B) was in the game folder.

## 2. Why `EnableSteam=0` in `runtime.ini` did nothing

Disassembly (base `0x140000000`):
- The code that builds the INI candidates (`<exe dir>/runtime.ini`, `runtime.ini`, `runtimeO.ini`, then `runtime.sdat`)
  and loads the file into the settings registry `0x141c8ee68` (`0x140bcbb20`) is the function
  **`0x1407ad4f0`…`0x1407adff8`**.
- **Nothing calls it**: no rel32 `call`/`jmp`, RIP-relative `lea` or 8-byte pointer to `0x1407ad4f0` anywhere in the file
  (`.text`, `.rdata`, `.data` searched); the only references are an exception-table entry (`0x1418f3818`) and `.pdata`.
  In the Steam build INI loading is dead code, so the file name, folder and format (`[INI]`, `=`, CRLF, UTF-16) do not
  matter: the file is never read.
- The command line (`0x1407b1730`, from `__p___argv`) knows only `--nolog`, `-useAppHomePath`, `-useBDPath`,
  `-skipMoveChunks`, `--norecap`, `--ttylisten`; the game imports no registry API (`RegOpenKey*`).
- `EnableSteam` is registered at `0x1407b8440` (a dynamic initializer): `lea rax,["EnableSteam"]` at `0x1407ba03b`,
  `mov r9b, 1` at **`0x1407ba04a`** (value byte at `0x1407ba04c`). The getter `0x1407b6890` reads the variable; apart from
  the dead loader nothing changes it → always `true` → at `0x140bf7f7e` only `INPUT_API_STEAM`.

## 3. Path 1 (default): Wine 0999 — `EnableSteam` off in memory

`dlls/ntdll/loader.c` (PE side), in `loader_init` right after `load_dualsense()`, before TLS callbacks and the exe's code
(the CRT's dynamic initializers run only from the entry point):
1. A 64-bit main module (`IMAGE_FILE_MACHINE_AMD64`) with the RTTI name `.?AVINPUT_API_STEAM@KINPUT@QDT@@` in a
   non-executable section — **an engine feature, not a game id**.
2. Every `"EnableSteam\0"` in non-executable sections.
3. In executable sections: `lea r64,[rip+disp32]` (`48|4c 8d`, ModRM `00 xxx 101`) to one of those strings, followed
   within 32 bytes by `41 b1 01` (`mov r9b, 1`). There must be **exactly one** such site (in Beyond the getter also has a
   `lea`, without `mov r9b,1`).
4. Byte `01` → `00` (`NtProtectVirtualMemory` on 1 byte, write, protection restored, `NtFlushInstructionCache`). The game
   file is not changed.

The game then makes `libpad` (XInput — Xbox mode, the `xinput=` counter grows) and `libScePad` (DualSense — DualSense
mode, `ds_reads=` grows), as its builds without Steam do. Log (once, a WINE line):
```
wine-ps5: Quantic Dream input: EnableSteam default off at +0x7ba04c status 0 (pads through libpad and libScePad)
wine-ps5: Quantic Dream input: Steam Input kept (PW_QD_STEAM_INPUT=1) at +0x7ba04c
wine-ps5: Quantic Dream input: EnableSteam default not found (N sites, M keys)
```
Games without the `INPUT_API_STEAM@KINPUT` class are untouched (no line). Checked on the host: the same search in Python
over Beyond's unwrapped exe finds one site, `0x1407ba04c` (`tests/test_runtime13.py`, `BEYOND_EXE=…`).

**Side effects:** the game calls no `SteamAPI_Init`/`RunCallbacks` → no gbe achievements. Saves: the path is
`SHGetFolderPathA` + `\Saved Games\…\Save\` (`0x140bbd9f0`), with no Steam ID — unchanged. The app's Steam Cloud sync
works on files.

## 4. Path 2 (switch): Steam Input through gbe_fork

`[debug] env = PW_QD_STEAM_INPUT=1` keeps `EnableSteam` (Steam Input). gbe_fork `release-2026_09_27` emulates a
controller (`dll/steam_controller.cpp`, built with `CONTROLLER_SUPPORT`: `steam_api64.dll` imports `XINPUT1_4.dll`):
`steam_settings/controller/<action set>.txt`, lines `action=BUTTON` / `action=LJOY=joystick_move`. Without that folder it
is `disabled` → `GetConnectedControllers` = 0 (the `.11`/`.12` state).

The game (`0x140c01fb9…`, `ISteamController007`) asks for the action set **`GamepadSetting`**, 15 digital actions
(`button_start`, `button_a/b/x/y`, `dpad_up/down/left/right`, `left/right_bumper`, `left/right_trigger`,
`left/right_stick_click`) and 2 analog ones (`left_stick`, `right_stick`). The app (`src/`):
- `pe_image.h`: `PE_HINT_QD_INPUT` (RTTI `INPUT_API_STEAM@KINPUT`) and `PE_HINT_QD_GAMEPAD` (the string `GamepadSetting`)
  from the exe scan (`content_hints`, when the exe imports `steam_api64`);
- `steamworks_layer.c`: with both flags it writes `steam_settings/controller/GamepadSetting.txt` (17 lines, triggers as
  `DLTRIGGER`/`DRTRIGGER`, sticks `LJOY`/`RJOY=joystick_move`), otherwise removes it; restoring the originals also
  removes the `controller` folder (when empty).
- The file is always written for the QD engine (with path 1 the game does not start Steam, so nothing reads it).

**Limit:** gbe reads the pad through XInput (`xinput1_4`), which sees the title's pad only in **Xbox mode**. In DualSense
mode path 2 gives no pad. Rumble through gbe is not mapped to the DualSense.

## 5. Diagnostics

- The `wine-ps5: Quantic Dream input: …` line (§3) says whether `EnableSteam` was turned off.
- `PW_WINE64 input api … xinput=… ds_reads=…` (since `.12`): `xinput` > 0 — the game (`libpad`) or gbe reads the XInput
  pad; `ds_reads` > 0 — `libScePad` reads the DualSense. With path 1 one of them must grow (depending on the mode).
- `ISteamInput`/`ISteamController` calls inside gbe are not counted (gbe is an unmodified PE); with path 2 they show
  indirectly through `xinput` (gbe calls `XInputGetState`).
- `PW_WINE64 game ini file=runtime.ini status=removed` — once, when the title removes `.12`'s file.

## 6. Trial steps (in this order)

| # | Setting | Expected |
| --- | --- | --- |
| P1 | DualSense mode, nothing else | `EnableSteam default off`, `ds_reads` grows; the pad works (menu, gameplay), rumble and light bar through `libScePad` |
| P2 | Xbox mode | `xinput` grows; the pad works |
| P3 | Xbox mode + `[debug] env = PW_QD_STEAM_INPUT=1` | `Steam Input kept`; `xinput` grows (gbe); the pad works through Steam Input; gbe achievements |
| P4 | save and restart | the save is there |
| P5 | keyboard and mouse | as on `.12` |
| P6 | regression: GRIP, Arkham Origins, God of War, art of rally | no `Quantic Dream input` line, input as on `.12` |

If P1/P2 fail with `EnableSteam default off`: copy `xinput`, `ds_reads` and try P3.

## 7. Artifacts, checksums, deployment, rollback

| File | SHA-256 | Notes |
| --- | --- | --- |
| patch `0039-ps5steam-Quantic-Dream-s-games-take-their-pads-witho.patch` | `c64670818031dd6e159031b9944a359b5e3b1d4bccf32eb8fa2cf463eed40e36` | Wine 0999 |
| patch `0040-ps5steam-remove-the-runtime.ini-runtime-.12-wrote-be.patch` | `7da5131bef3d9976347fca853ba6a7914efbd6d8025456c6318c4eb5def4d8f8` | |
| `eboot.bin` | `7c0bd922104473b7bf666f4e0cd6df4c2a501dea587384bbf741421730e18fd0` | build id `4f7659ddac6cfcfc218fc71604c7935d684ce808`; dynamic imports as in `.12` |
| `x86_64-windows/ntdll.dll` | `3b3261e9aa9fd383567539a8dd68b0b6ee7c057725c40a9a01e068f8d6c32f96` | 4,804,279 B; 0999 |
| `i386-windows/ntdll.dll` | `85a57269bef0721939b63bb395f5ee7e559345e0a6a2b3d7cc2b34067aa4977d` | 3,780,985 B; the same `loader.c` (0999 does nothing for 32 bits) |
| other Wine modules | as in `.12` | byte for byte |
| package `ps5steam-runtime-0.2.0-ps5steam.13.zip` | `0ff6a2beed6099a9f008c355802bf42c81c5871c783d4888b1be94f8dbc681b2` | 243,401,332 B, 2,362 files; manifest `01d690dc37ee85a882faaf49c7e193716fcbc104e9cec6eac789e6480faee407` |
| template `ps5steam-template-0.2.0-ps5steam.13.zip` | `a6abf74c3bffbf504b295f56c3623f5172dbdafa13502fb3c9f00b574d395bb4` | content as in `.12` |
| lock `UPSTREAM-0.2.0-ps5steam.13.json` (package folder) | `bda6de807974d259ce094f5ccf19210dee70b4fa61d25ba68915f67770235c4f` | |
| app (path 2) | build `0b9266517bf9` | `dist/PPSA99587`, not installed |

Wine series: 109 patches, `035e00e865245a79f0098e1dea0e1177ff8bd07103d5f2458c54893688304278`.
**Reproducibility:** the title, `wine-ps5` (every `prx/` and `pe/`), `template-overlay` and `package` built twice —
identical checksums.

Deployment (with the user's consent, `/usr/bin/python3`, app closed): `make deploy-runtime DEPLOY_ARGS=--dry-run`, then
`PS5_HOST=$PS5_HOST make deploy-runtime`; and the app (`scripts/native_app.py build`/`update`) for path 2. Path 1 works
without the new app.

**Rollback to `.12`:**
```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.12/UPSTREAM-0.2.0-ps5steam.12.json
```
first with `--dry-run`. `.12`'s build inputs: `.toolchain/runtime/archive/0.2.0-ps5steam.12-build/`; the `.12` package
and older are untouched. `steam_settings/controller/GamepadSetting.txt` is harmless for `.12`.

## 8. Host checks

- Runtime tests: `test_runtime13` (lock, 0999, the site search in Beyond's exe in Python → `0x1407ba04c` with
  `BEYOND_EXE=…`, the `pw_game_ini` host test (cleanup), docs, artifacts), `test_runtime12/11/10` (rollback pins),
  `test_runtime_build` (`.13` pins, 109 patches, series 0001–0040), `test_runtime_deploy`, `test_runtime_prospero` —
  **167/167 OK**.
- App: `test_steamworks_layer` (new test of the `GamepadSetting` map: written in both folders, removed without the flag
  and on restore, a foreign file in `controller/` stays), `test_game_launch` (new: `PE_HINT_QD_*` flags from the exe scan
  → map; without the action set or another game → none), `test_pe_image`, `test_game_profile` — **145/145 OK** (65 + 80).
- Fork: `test_pw_game_ini` (ASan/UBSan), host tests in the title build, `native contract`, `title identity` — OK.
- `runtime_deploy.py --dry-run` (no console) — sources checked. Full `make test` not run.
- Not checkable on the host: the game's behaviour after the byte change (trials P1–P6).

## 9. Quantic Dream games

| | Beyond: Two Souls | Heavy Rain | Detroit: Become Human |
| --- | --- | --- | --- |
| Steam | 960990 | 960910 | 1222140 |
| Steam DRM | SteamStub 3.1 (unwrapped), no Denuvo | no Denuvo (Epic had Denuvo); SteamStub — **unknown** | no Denuvo (Epic had Denuvo); SteamStub — **unknown** |
| Graphics | DX11 (DXVK) | DX11 per public sources — to check | **native Vulkan** (official requirements) — a different path here: RADV directly, no DXVK |
| ProtonDB | Platinum | Gold (102 reports) | Gold, trending Platinum (447 reports) |
| Engine/input | KINPUT, `EnableSteam`, `libScePad`, `libpad` | probably the same (QD ports share `libScePad`/`libpad`) — to check | likewise |

What works **automatically** (by file features, not ids):
- Wine 0999 — for every 64-bit exe with `INPUT_API_STEAM@KINPUT` and one `lea "EnableSteam"` + `mov r9b,1` site;
  otherwise a `not found` line and nothing changes (no risk of a wrong patch).
- The gbe `GamepadSetting` map — when the exe also has that string.
- Wine 0997 (Raw Input keyboard and mouse) — for all games.

To check with Heavy Rain and Detroit (their files are not installed; I downloaded nothing):
1. the SteamStub variant (log `profile.stage` / the app's message);
2. the `wine-ps5: Quantic Dream input: …` line — `default off` or `not found` (another compiler may use a register other
   than `r9b` or another order); with `not found`, analyse the exe as in §2;
3. the action set name (if not `GamepadSetting`, path 2 has no map);
4. Detroit: Vulkan without DXVK — GPU memory and RADV extension needs on the PS5 (a separate topic), `libScePad` present.

Sources: DSOGaming "Detroit: Become Human, Beyond: Two Souls available on Steam without Denuvo" (all three games on Steam
without Denuvo), Detroit's requirements (Vulkan; Guru3D/TweakTown), ProtonDB (summary API, 2026-11-02).

## 10. Risks

- **Path 1:** certain from the code that `EnableSteam=false` leads to `libpad`+`libScePad` (`0x140bf7f7e`); uncertain
  whether the rest of the game assumes Steam (the 4 readers of `EnableSteam` checked: API creation, `SteamAPI_Init`,
  `RunCallbacks`, shutdown — all conditional). Probably no achievements.
- **Memory protection:** a write to the image's `.text` via `NtProtectVirtualMemory` — image pages on the PS5 are private
  (copy-on-write); a protection failure would show `status` ≠ 0 in the log and the `.12` state.
- **Path 2:** Xbox mode only; the map is based on the action names in the exe, without the game's VDF.
