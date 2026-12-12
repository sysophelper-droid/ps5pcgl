# Runtime `0.2.0-ps5steam.5` — DualSense in game (54) and in-game input switching (56)

[Polska wersja](../RUNTIME_05.md)

Status: 2026-10-29 (night), **built and checked on the host, not deployed**. The console has `0.2.0-ps5steam.4` — `.5` is deployed in the morning with the user's consent;
rollback to `.4` as in [RUNTIME_04.md](RUNTIME_04.md) §5. Reconnaissance: research/DUALSENSE_FEATURES.md,
research/INGAME_OVERLAY.md.

## 0. Application ↔ runtime contract (agreed before implementation — both sides stick to exactly this)

The `.4` runtime profile parser rejects the whole profile with an unknown key, so the application writes new keys **only** when
the manifest of the installed runtime declares the corresponding capability (`capabilities` in the package manifest, like `deadzone`).

| Capability | `[input]` keys in `.profile` | Range / format | Meaning |
| --- | --- | --- | --- |
| `ds_extras` | `trigger_rumble = N` | 0–100 (0 = off, by default no line) | upstream #712: in Xbox pad mode the DualSense triggers vibrate together with the XInput rumble (strength N %). In `dualsense` mode only until the first trigger effect sent by the game (the game's effect wins). |
| `ds_extras` | `trigger_resistance = N` | 0–100 (0 = off) | in Xbox pad mode a constant trigger resistance (Feedback effect, strength N %); the game's effect in `dualsense` mode wins |
| `ds_extras` | `light_bar = RRGGBB` | 6 hex digits | light bar colour in Xbox pad / keyboard mode (e.g. the cover colour); on game exit back to the console colour; in `dualsense` mode the game's colour wins |
| `ds_summary` | — | — | on game exit the runtime writes one line in `session-N.log`: `PW_WINE64 dualsense summary reads=<u> writes=<u> touch=<u> motion=<u> effects=0x<hex> light=<0/1> motors=<0/1> unknown=<u>` (counters only; `effects` = bit mask of trigger effect codes, bit = code & 31 for codes 0x01–0x27 after composing `1u << (code & 31)`) |
| `input_switch` | `switch = 0/1` | by default no line = 0 | in-game input mode switching: **Create + △ held for about 1 s** cycles `xinput → mixed (pad + preset) → keyboard (preset) → xinput`; confirmation: a short rumble pulse (1×/2×/3× for the next mode) and the light bar colour (Xbox: white, mixed: yellow, keyboard: purple, about 1.5 s, then the game/profile colour) |
| `input_switch` | `switch_preset = <nazwa>` | name of a runtime keyboard preset (`arrows`, `wasd`, …) | preset for the mixed/keyboard modes when switching; without it — the preset from the profile, and without a preset the cycle is only `xinput` (switching inactive, log `switch=unavailable`). The runtime puts the profile's own `[input]` lines on top of it (they win), so the application writes `switch_preset` **only in pad mode** (`mode = xinput`); in the `keyboard`/`mixed` modes switching uses the profile's keys and there is no such line (fix after the 2026-10-29 review) |

**Application change 2026-10-30:** the application writes `switch = 1` in **every** profile except `dualsense` mode (without the
“In-game switching” („Przełączanie w grze”) row; the old profile byte is ignored), and in pad mode without a keyboard preset — `switch_preset` of Arrows
(instead of `switch=unavailable`). Runtime unchanged.

Switching log: on every change `PW_WINE64 input switch mode=<xinput|mixed|keyboard>`, on exit
`PW_WINE64 input switch count=<u>`. In `dualsense` mode switching is **disabled** (the DualSense HID device
is created only at startup — the limitation documented in §5) — log `PW_WINE64 input switch unavailable=dualsense`.
The Create + △ combination in switching mode does not reach the game (like Options + Create on exit).

Application diagnostics (codes and aggregates only): `runtime.stage 859` = mask from the summary line (1 the game read the report,
2 wrote an output report, 4 motors, 8 light bar, 16 triggers, 32 touch, 64 motion), `runtime.failed 859` = `unknown`;
`runtime.stage 860` = number of mode switches in the session; `profile.stage 7` = mask of pad signals (game_launch): `GAME_PAD_SIGNAL_*` + 64 (saved DualSense mode) + **128** (marker distinguishing this event from the earlier detection `profile.stage 7` = compat × 16 + reason, at most 54).

## 1. Fork patches

| Patch | Scope | Source |
| --- | --- | --- |
| 0015 | DualSense: trigger effects Limited_Feedback (0x11) and Limited_Weapon (0x12), Machine fix | own, Nielk1 Rev 6 vectors (MIT) in tests |
| 0016 | DualSense: session summary (`ds_summary`) | own |
| 0017 | pad connected and neutral while the system menu takes the pad | upstream #725 `83708cd` (cherry-pick) |
| 0018 | `trigger_rumble`, `trigger_resistance` (gate, the game's effect wins) | upstream #712 `26bf664` + PC5 rules `pc5_game.c` (rewritten, attribution) |
| 0019 | `light_bar` in Xbox/keyboard mode | own (PC5 model) |
| 0020 | in-game mode switching (`input_switch`) | own (pad hold machine modelled on upstream `pw_game_menu_tick` #705) |

Behaviour details (supplementing §0, without changing the contract):

- `trigger_rumble`: trigger level 1–8 = `N·8/100` (min. 1, like PC5 `trigger_level`); amplitude 1…level from the stronger
  motor requested by the game (before `[input] rumble`), from 2/9 of travel, 30 Hz when the large motor leads, 60 Hz when the small one
  (#712). When the game stops the rumble — resistance (`trigger_resistance`), if set, otherwise triggers without effect.
  The effect is sent only on change. Works in Xbox mode (XInput rumble) and in `dualsense` (motors from report 2) until the
  first trigger effect from the game; in keyboard mode only resistance (the game has no XInput pad).
- `trigger_resistance`: Feedback from 3/9 of travel, strength 1–8 as above; set after the pad is opened.
- `light_bar`: set after the pad is opened in every mode; in `dualsense` the game overrides it from its first report with a light
  bar. At the end of the game (any: Options + Create, game exit, timeout) `scePadResetLightBar` and triggers
  without effect — from `.5` also the colour/effects set by the game in `dualsense` mode, when the game exited by itself.
- `summary`: the line **only in `dualsense` mode** (only there does the DualSense HID device exist); in other modes its
  absence = no data, not zero. `reads` is counted by xinput (Wine patch 0920: reads via `ReadFile`/`IOCTL_HID_READ_REPORT`
  and `IOCTL_HID_GET_INPUT_REPORT`; raw input `WM_INPUT` is not counted — Wine always sends it). Without the sink export
  (e.g. Wine modules from `.4`) instead of the line: `PW_WINE64 dualsense summary unavailable=sink`. `writes` = reports 2 that
  asked for something; `touch`/`motion` = states sent with a finger on the touchpad / with rotation > 0.1 rad/s on some axis;
  `unknown` counted when the effect code changes to an unknown one.
- `switch`: start in the mode from the profile: `xinput`, mixed (profile `mode = xinput` with its own keys — a preset or
  bindings; this is how the application saves the “pad + keys” mode, which also sends keys without switching) or keyboard; with `switch = 1` the XInput pad exists from the start (also
  in keyboard mode, neutral) and `SDL_JOYSTICK_RAWINPUT=0` is set. Colours: Xbox `ffffff`, mixed `ffd000`,
  keyboard `9030ff` (switching while the previous confirmation is still lit shows the new mode's colour); pulses 0xa0, ~130 ms + ~130 ms pause, during which the game's rumble waits. Keys held
  in the old mode are released on switching. Create + △ is hidden from the game from the moment both are pressed
  until each is released (the game gets the release of a button it has already seen) — if Create was pressed clearly
  earlier than △, the game will see a short press of Create (Back). Without keys (neither in `switch_preset` nor in the profile):
  `PW_WINE64 input switch=unavailable preset=<status>`. At startup: `PW_WINE64 input switch start=<tryb> preset=<0/1>`.
  `switch_preset` allowed only in the profile (a preset does not point to another preset).
- Additionally (0017, #725): when the system takes the pad (PS, Create), the game sees the pad connected and neutral instead of disconnected
  — for XInput (upstream) and, in 0020, for DualSense (resting state, 1 g on the Y axis); log `PW_WINE64 pad state=connected|system|disconnected`.

## 2. Patches and provenance (SHA-256 of files in `third_party/prospero-win/patches/`)

| Patch | Author (preserved) | Source | Capability | SHA-256 |
| --- | --- | --- | --- | --- |
| `0015-ps5steam-dualsense-Limited_Feedback-and-Limited_Weap.patch` | sysophelper | own; Nielk1 Rev 6 effect layouts (MIT) only as test data | — | `93c028c0b9273a4308a184b487d2a1f411028373fcb04439372986eccf698463` |
| `0016-ps5steam-dualsense-a-summary-of-the-session-in-the-l.patch` | sysophelper | own; brings the Wine patch `0920-xinput-ps5-count-the-dualsense-reports-games-take.patch` (`a9aeb45d5d9d1dab5d664d2d9efd54da4c342e9356b57ded8baed77ba3fb4fc6`) and the sink exports `pw_wine_dualsense_reads`, `pw_wine_dualsense_read_count` | `ds_summary` | `f2bad45dc3a6163a0a0147e26e75bf9a5b41dc3eb3fed412c452041eefa2cb93` |
| `0017-upstream-83708cd-the-controller-stays-connected-idle-wh.patch` | mpereiraesaa | upstream `83708cd6e74bf9b43788e67143d4124cf131aa64` (#725), `cherry-pick -x`, context only (without the menu #705/#707/#708) | — | `9252d448a7edd9e5a52265d7647cc5871b806333307c1e334f30ae6c8bc1a3e7` |
| `0018-ps5steam-input-trigger_rumble-and-trigger_resistance.patch` | sysophelper | rewritten from upstream `26bf664a1309` (#712, Barbaros G.) + PC5 rules `bb6b97e` `title/pc5_game.c` (LGPL-2.1+, attribution in the description) | `ds_extras` | `decb0460ef4c6ca9a45d38952c5b2255a626fb023f1534242f240d834e4f6f41` |
| `0019-ps5steam-input-light_bar-the-light-bar-s-colour-for-.patch` | sysophelper | own (PC5 “Light bar” model, no PC5 code) | `ds_extras` | `426bec154acf33242b9e00351c523053bbb93a98bfcbe54f4df75bee6c22fe6c` |
| `0020-ps5steam-switch-the-input-mode-in-a-game-Create-Tria.patch` | sysophelper | own; button holding modelled on upstream `pw_game_menu_tick` (#708 `a5d2a988`, rewritten) | `input_switch` | `4efa5c63701a60ed812c80f56a1b44dea0cdaa3b0c7fedc7f7235d1d2915e623` |

The whole series (0001–0020) applies with `git am` onto v0.2.0 `644e32e` (title) and onto v0.2.0 + upstream #688 (Wine).
Wine series: **98** patches (95 from `.4` + 0920 + 0604/0982 from upstream #727, §4a), SHA-256 `659ad18f185827c73a6b2440b04a1ae9c8c8d43013d74407f10c36bf9a8667bd`
(before the memory patches: 96, `5392b5e6c639319ec937f2d3b7c6f2ac66578c44682379e3344ab3c5fa994960`).
Pins and provenance: `third_party/prospero-win/UPSTREAM.json` (`fork.patches`, `fork.previous["0.2.0-ps5steam.4"]`,
`wine_ps5.previous_modules_sha256["0.2.0-ps5steam.4"]`, `wine_ps5.checks["runtime_0.2.0-ps5steam.5"]`); `fork.not_carried`
describes #712 in its upstream form, the FPS counter and the overlay on the cursor.

## 3. Artifacts and sums (2026-10-29)

| Artifact | SHA-256 | Notes |
| --- | --- | --- |
| `eboot.bin` (title PPSA99995) | `702deecd366ac2741defada1145da0d169c7323e5c91b0eb2df79523a64210b7` | 164 137 B, build id `e10b1fca930f5a4fe5ecc934a786c9081c6a4762`; two builds identical |
| `x86_64-unix/ntdll.prx` | `a98e34f59455d55e8badde1365b0df3dd3c5b39f88616487e5be46b7ca766d4c` | 725 026 B (`.4`: `73cff687…`; `.5` without memory patches: `166c21fb…`); +2 sink exports, 0982, 0604, #470 (§4a) |
| `x86_64-windows/ntdll.dll` | `619c315476b3afe0bd62212699778313716810ec5c9cd5e8d1015be588c0c1cd` | 4 800 117 B (`.4`: `c5f1fe01…`); 0604 (§4a) |
| `i386-windows/ntdll.dll` | `e7aa105257b8f37635d738e2290cd4a0b0355c68df42e3b287cc9f8d1aedf88a` | 3 780 918 B (`.4`: `7d64fe4d…`); 0604 (§4a) |
| `x86_64-unix/xinput1_3.prx` | `5563b112d9fec5ebda45b33796b9fe19398b1980ba29996a4d7ccb9b8179a3b5` | 8 358 B (`.4`: `47d0b227…`) |
| `x86_64-windows/xinput1_3.dll` | `cf72fb61041d571bf5300c8852ee2376cf00dda699dc6ab85f1a2f8b5f5ba918` | 590 108 B (`.4`: `a972c137…`) |
| `i386-windows/xinput1_3.dll` | `c38019f1b9606263176296f6c1a2c580dfd609c896b86286c83c17884cac8b2a` | 515 469 B (`.4`: `9386904d…`) |
| remaining Wine modules (PE `wow64win`, `dnsapi`, `winegstreamer`, PRX `winedmo`/`winegstreamer`) | as in `.4` | byte for byte (`compare.json`, `compare-pe.json`) |
| package `ps5steam-runtime-0.2.0-ps5steam.5.zip` | `0d9b215c42d59940694a09ce89af30bc41c2714fef8fb5bc5aafe6e47b87942d` | 2 342 files (+3 upstream patch sources), zip 235 221 684 B; manifest `4303cfbc6920d4e4c0da472a19a68d5e32925d7dc3797a3f896a4388d6e3d8b9`; two builds identical. Before the memory patches (not deployed): `e30f2ace…c8dc`, manifest `979c824b…688d` — copy in `.toolchain/runtime/archive/0.2.0-ps5steam.5-before-mem/` |
| template `ps5steam-template-0.2.0-ps5steam.5.zip` | `6dfdf7f2e85e473b7cd3c328d6989021357595fcfd56bc6716141564f9603b55` | 1 918 files (the same as `.4`, new version), 131 080 641 B; two builds identical |

Capabilities in the manifest: `return, exit, stick_keys, dualsense, library128, vkd3d, deadzone, media, dotnet, ds_extras,
ds_summary, input_switch`. Artifacts: `.toolchain/runtime/package/0.2.0-ps5steam.5/` (with `package.json`, `SHA256SUMS`,
`UPSTREAM-0.2.0-ps5steam.5.json`), `.toolchain/runtime/template-build/`. The `.4` package, the `.4` template and the `.4` lock
(`.toolchain/runtime/package/0.2.0-ps5steam.4/UPSTREAM-0.2.0-ps5steam.4.json`, SHA-256
`9ee21ea327d2e9babab3c6d28549397cb572fb9da344a6c070427346692eb63a`) stay for rollback.

Build order: `runtime_build.py verify` → `title` → `wine-ps5` → `template-overlay` → `package` (components unchanged;
logs `logs/runtime05/`). Wine modules **rebuilt** (not just `eboot.bin`): the full `wine-ps5` build took about 5 min.

## 4. Host trials

- **Title** (`build-title.sh`, Docker): the fork tests pass — `test_pw_game_profile` (keys `trigger_rumble`,
  `trigger_resistance`, `light_bar`, `switch`, `switch_preset`, ranges and rejections, preset under the profile,
  `pw_game_input_binds`), `test_pw_wine_display` (session summary, trigger effects from rumble/resistance and “the game
  wins”, switching machine: combination, button holding, pulses 1/2/3, colour for 90 ticks, start mode
  `pw_input_switch_start` — xinput with keys = mixed, switching again within the colour window sends the new colour
  `pw_input_switch_light`, #725 for DualSense), `test_pw_dualsense` (0x11, 0x12, Machine, `pw_dualsense_trigger_known`), `test_pw_pad_ps5` (#725),
  `test_native_contract.py`, `test_title_identity.py`. `eboot.bin` contains the texts of the contract lines (§0). Second build: the same sum.
- **Wine PS5**: `wine ps5 patch series passed: 96 patch(es)`; the dmem, DualSense, sink (read counter), display,
  pad tests pass. `ntdll.prx` exports `pw_wine_dualsense_reads`/`pw_wine_dualsense_read_count`, `xinput1_3.prx`
  looks for `pw_wine_dualsense_reads`; unresolved symbols as in `.4` (`pw_cwd_*`, `pw_wine_thread_set_priority`).
- **Fork host tests on the Mac** (clang, during the work): `test_pw_dualsense`, `test_pw_wine_display`,
  `test_pw_game_profile`, `test_pw_pad_ps5`, `test_pw_wine_sink` — OK (`test_pw_wine_library` only in Docker: `getdents`).
- **Project tests**: `tests.test_runtime05_pad` 10/10 (lock and provenance, log lines, switching machine compiled from patch 0020 — start `mixed`, colour on switching again, the `.5` parser accepts the §0 keys
  within ranges, the `.4` parser rejects every new key — the capability gate is needed; 10 000 random trigger
  effects: 0x11/0x12/0x27 consistent with an independent model, the rest byte for byte like the `.4` header; artifacts),
  `tests.test_runtime_build` 68/68 (including `Runtime04Artifacts` on the `.5` package and template: manifest and full check
  with console code with the full capability mask including `ds_extras`/`ds_summary`/`input_switch` (bits 12–14), prefix from `.5`, `.3` prefix refreshed to `.5` with registry merging, `.4` prefix refreshed to
  `.5` with `system.reg` preserved), `tests.test_runtime04_pad` 4/4, `tests.test_runtime_deploy` 27/27.
- **Dry-run deployment** (without the console): `runtime_deploy.py --dry-run` accepts the `.5` sources (2 351 + 1 919 files)
  and with `--lock …/UPSTREAM-0.2.0-ps5steam.4.json` the `.4` sources.
- Not run: the full `make test` (final gate), Wine on the host with a faked title side.

## 4a. Memory: God of War (upstream #470 and #727)

Diagnosis and sources: `docs/research/GOW_MEMORY.md`. GoW (Epic `epic-168`, 64-bit, DXVK) crashed on `.4` after ~10 s:
`err:virtual:map_view anon mmap error Cannot allocate memory, size 2d0000` → `LowMem` → ACCESS_VIOLATION, with
direct memory 1/3 used (`dmem_failures=0`) and constant flexible memory — the **address space** of
Wine's 16 GiB high area ran out, and the console rejects `mmap(NULL)`.

| Patch (`third_party/prospero-win/upstream-patches/`) | Author (preserved) | Upstream | Wine patch | SHA-256 |
| --- | --- | --- | --- | --- |
| `0002-upstream-22f0d48-wine-keep-the-unix-side-heap-in-direct-memo.patch` | Leo Lobato | `22f0d48` (#470): Unix-side heap in direct memory (headroom 256 MiB, spill 128 MiB) | — | `8f752a5c0669b9ac33db353fc4b3f929c1ea463afc43e268e611f09d6cf4d523` |
| `0003-upstream-ad7d313-ntdll-reserve-a-larger-ps5-high-area-for-6.patch` | Leonardo Lobato | `ad7d313` (#727): high area `0x1000000000` up to 512 GiB (halving down to 16 GiB) | `0982` `19ee21d6…aab7` | `697072b066ba4132af6897d9b3adffe005cbb2a4e1182af8f702da518cdde083` |
| `0004-upstream-d393828-ntdll-commit-thread-and-fiber-stacks-as-wi.patch` | Manuel Pereira | `d393828` (#727): thread and fiber stacks committed as on Windows | `0604` `636ccaeb…242a` | `44c329593b18f237835df09bed0eeafcc8868cb6d748f39961ad3527a405432c` |

Cherry-pick onto v0.2.0 + #688 (conflicts only in `PUBLICATION_ALLOWLIST.txt`, `docs/WINE_PS5_BUILD.md`, `Makefile`;
the documentation table row `| 0982 |` removed from 0003 so that fork patch 0016 applies). The Wine patch files and the
`wine/ps5/` code byte for byte as upstream `404cac6`. `git am` order: `upstream-patches/0001–0004`, then `patches/0001–0020`.

- Changed modules relative to `.5` without the memory patches: only `ntdll.prx`, `x86_64-windows/ntdll.dll`,
  `i386-windows/ntdll.dll` (§3); the rest of the package byte for byte, `eboot.bin` unchanged (`build-title.sh` does not apply
  `upstream-patches/`; the `PW_WINE64 memory` line stays without `heap_dmem`/`heap_spill`, backward compatible). Template
  unchanged (0604 outside `__PROSPERO__` acts only with host pages larger than 4 KiB). An independent build
  (`-mem` volumes) gave the same three modules byte for byte.
- New session log lines: `wine-ps5: address space: host limit …, high area 0x1000000000 +512 GiB (asked 512 GiB), heap area …`,
  `wine-ps5: heap in direct memory (headroom 256 MiB, spill 128 MiB)`.
- Profile: `[debug] env = PW_PS5_HIGH_RESERVE_GB=<GiB>` (first size tried; 0 = the old 16 GiB) — diagnostics only;
  `WINE_PS5_HEAP_*` does not pass the `[debug] env` validator.
- Host tests: `test_pw_wine_heap`, `test_pw_wine_dmem_ps5`, `test_pw_wine_dmem` (Linux), `test_build_wine_ps5.py`
  (98 patches); project: `tests.test_runtime_build` 69/69 (new `test_upstream_memory_patches`), `tests.test_runtime05_pad`
  10/10, `tests.test_runtime04_pad` 4/4, `tests.test_runtime_deploy` 27/27; `runtime_deploy.py --dry-run` without the console
  accepts the sources (2 354 + 1 919 entries). `tests/test_wine_fiber_stacks.py` was not run (requires a host Wine
  with patch 0974 — not carried; upstream checked it in #727 and on the console).

PS5 trials (after the §6 regression):
- M1. Does the `session-N.log` of any game contain `wine-ps5: address space: … +512 GiB (asked 512 GiB)`?
- M2. **Does God of War get through the first animation after the Sony logos (> 15 s) and reach the menu, without `anon mmap error`
  in the log?** Record the last `PW_WINE64 memory` line (dmem, `dmem_failures`, `flexible_free`).
- M3. GoW for a few minutes in game: `dmem_failures=0`? (DualSense 54 trials on GoW — as in §6.)
- M4. WoW64 regression (`i386-windows/ntdll.dll` changes): does a 32-bit game from the library start as on `.4`?
- If GoW still crashes: `[debug] winedebug = +loaddll,+process,+thread` (number of `RtlCreateUserStack`), log for analysis.

Rollback: as §5 (to `.4` via `--lock …/UPSTREAM-0.2.0-ps5steam.4.json`). The `.5` package without the memory patches is in
`.toolchain/runtime/archive/0.2.0-ps5steam.5-before-mem/` (the same module paths; manually three files from its zip,
sums in §3).

## 5. Deployment (in the morning, only with the user's consent) and rollback

0. The application on the console closed, no game in progress; commands connecting to the PS5 — `/usr/bin/python3`.
1. **Runtime `.5`**: `make deploy-runtime DEPLOY_ARGS=--dry-run`, then `PS5_HOST=$PS5_HOST make deploy-runtime`
   (after comparing sums with the console only the changed runtime files are sent: `eboot.bin`, 6 Wine modules (`ntdll.prx`, `xinput1_3.prx`, both `xinput1_3.dll`, both `ntdll.dll` — §3, §4a), the manifest, patch sources; the `.5` template is
   a new directory of ~369 MB). When FTP on the console is disabled, the default `--transport auto` switches by itself to the file
   manager on 8888; to force it: `PS5_HOST=$PS5_HOST make deploy-runtime TRANSPORT=http` (`--transport http`,
   [DEPLOYMENT.md](DEPLOYMENT.md) “Without FTP: file manager 8888”).
2. **Application** from the final gate (agent C: capabilities `ds_extras`/`ds_summary`/`input_switch`, editor rows,
   parsing of `summary`). Order: first (1), then (2) — the application writes new keys only when the runtime manifest
   declares them; the old application works with `.5` unchanged (the new keys are optional).
3. The first game after deployment refreshes the prefix's `drive_c/windows` from the `.5` template (content as `.4`; the game's `system.reg`
   stays).

**Rollback to `.4`** (regression in game start, pad or exit):
1. Application closed; `/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock
   .toolchain/runtime/package/0.2.0-ps5steam.4/UPSTREAM-0.2.0-ps5steam.4.json` (first with `--dry-run`).
2. The application stays (without the capabilities from the `.4` manifest it does not write new keys). Profiles already saved with the new keys
   will be rewritten by the generator at the next game start; the `.4` parser would reject a profile with them — so on rollback
   the runtime goes first, and games should be started only with an application that has read the `.4` manifest.
3. Record in `PROGRESS.md` (what, why, version after rollback).

**Application rollback** to `dist/known-good/8f14caef1666/`: the old application reads game profiles up to version 8. A profile saved
with the new options (version 9: “Triggers: rumble/resistance” („Triggery: wibracja/opór”), “Light bar”, “In-game switching: Enabled” („Przełączanie w grze: Włączone”), “Performance overlay:
Extended” („Nakładka wydajności: Rozszerzona”) — the last one also with runtime `.4`) is rejected by the old application (“…saved by a newer version” („…zapisała go nowsza wersja”)), and the only way out
in it is “Restore defaults” („Przywróć domyślne”) (erases all the game's settings). Before rolling back, set these options in the new application to their
default values (Disabled / Like the console / FPS or Disabled) — the record then goes back to version ≤ 8. A leftover choice
of “Switching keys” („Klawisze przełączania”) with switching disabled does not raise the version (since the 2026-10-29 fix; it is lost when saving ≤ 8).

Diagnostics (`/data/prospero-win/logs/session-N.log`): `PW_WINE64 input extras trigger_rumble=… trigger_resistance=…`,
`PW_WINE64 trigger extras=<resistance|rumble|reset> mode=… status=… rc=…`, `PW_WINE64 light_bar=… status=… rc=…`,
`PW_WINE64 light_bar reset …`, `PW_WINE64 dualsense summary …`, `PW_WINE64 input switch …`, `PW_WINE64 pad state=…`.

## 6. PS5 trials (one question = one check)

Before the trials: PS5 Settings → Accessibility → Controllers → “Trigger effect intensity” ≠ Off.

Regression
1. Does art of rally (`dualsense` mode) start and control as on `.4`?
2. Does a game in Xbox mode (e.g. Trine 2) start and control as on `.4`?
3. Does Options + Create for 1 s still close the game and return to the application?

DualSense summary (`ds_summary`)
4. Does the art of rally session log after exit have the line `PW_WINE64 dualsense summary reads=…` with `reads` > 0?
5. Is `light=1` in this line (art of rally sets the light bar)?
6. After exiting art of rally, does the light bar return to the console colour?

Triggers and light bar in Xbox mode (`ds_extras`)
7. An Xbox game with rumble and “Triggers: rumble” 100 %: do L2/R2 vibrate together with the game's rumble?
8. The same game: after the rumble stops, do the triggers return to the normal, light resistance?
9. “Trigger resistance” 50 %: do L2/R2 give noticeable resistance from about 1/3 of travel from the game's start?
10. After exiting this game: does the L2/R2 resistance disappear?
11. “Light bar” with a colour: does the light bar have this colour during the game?
12. After exit: does the light bar return to the console colour?
13. Does the session log have `PW_WINE64 trigger extras=rumble … status=OK`?

Triggers in DualSense mode (0015)
14. Ghostwire: Tokyo (DualSense profile, Adaptive Triggers = Yes): does R2 give resistance or vibrate when casting a spell?
15. Does the Ghostwire session log have a non-zero `effects=0x…` and `unknown=0` in `summary`?

Switching (`input_switch`, a game in Xbox mode without its own keys, with `switch_preset`, e.g. Hue)
16. Does Create + △ for 1 s change the light bar to yellow and give 2 pulses (mixed)?
17. In mixed mode, do the pad and the preset keys work simultaneously?
18. Does the next Create + △ give purple and 3 pulses, and the pad's sticks/buttons no longer control the game (keys only)?
19. Does the next Create + △ give white and 1 pulse, and the pad works without a “controller disconnected” message?
20. Did holding Create + △ not trigger a Back/Y action in the game?
21. After 1.5 s, does the light bar return to the game/profile colour (or the console's)?
22. Does the session log have `PW_WINE64 input switch mode=…` on every change and `count=<n>` after exit?
23. A game in DualSense mode with `switch = 1`: does the log have `PW_WINE64 input switch unavailable=dualsense`, and Create + △ changes nothing?

System
24. In an Xbox game: does opening the PS menu and returning not cause “controller disconnected”/pause, and the log has `pad state=system`, then `connected`?

Switching, start in mixed mode (a game in “pad + keys” mode with switching enabled)
25. Does the log have `PW_WINE64 input switch start=mixed`, and do the preset keys work from the start (without Create + △)?
26. Two switches quickly one after the other (the second before the first one's colour fades): does the light bar change to the colour
    of the second mode (e.g. from yellow to purple), and does the log have two `mode=…` lines?

Item 54 (DualSense): checked off according to `research/DUALSENSE_FEATURES.md` §6 (items 1, 3, 5, 9, 11 of that list);
item 56: “yes” in 16–19, 22 and 25 (or a documented limitation for `dualsense`, item 23).

## 7. Open issues

- **Frame/FPS counter in the session log** (INGAME_OVERLAY.md §4.3) — skipped: requires rebuilding `win32u.prx` (presentation
  counter in the PS5 driver; the control `win32u.prx` of this environment differs from the release by 1 198 B) or RADV.
- **Graphical overlay on the VideoOut cursor** (PC5 0001/0008/0049/0052) — skipped: requires rebuilding `libvulkan.prx`
  (RADV; the PS5_Mesa revision of the release is unknown). Confirmation of switching is only the light bar and rumble.
- Switching in `dualsense` mode unavailable (no HID hotplug in the title process) — limitation documented.
- `reads` does not count raw input (`WM_INPUT`): a game reading the DualSense only via raw input will show `reads=0`, although
  the pad works (`writes`, `light`, `motors` still say something).
- Create + △: when Create was pressed clearly before △, the game sees a short Create (Back). Delaying Create — only
  if trial 20 shows a problem.
- The combination and colours are a proposal from the reconnaissance (Create + △, 1 s) — change only by the user's decision.
- `trigger_rumble` in `dualsense` mode uses the motors from the game's report; a game that sets trigger effects only
  sometimes (e.g. “off” in the menu) disables the extras for the rest of the session with its very first report (PC5 rule).
- Rollback: profiles with new keys must be rewritten by the application after reading the `.4` manifest (§5).
- On the host, Wine with a faked title side (`ds5probe` — agent P) and the full `make test` (gate) were not run.

## 8. Order for the morning

On the host: runtime `.5` — package `0d9b215c…942d` (with memory patches, §4a), template `6dfdf7f2…3b55`, `eboot.bin` `702deecd…10b7`; application
from the final gate. Console untouched (runtime `.4`, application `8f14caef1666`; new application from the gate: `5484db7721d0`).

a) With the user's consent, application closed: `make deploy-runtime DEPLOY_ARGS=--dry-run`, then
   `PS5_HOST=$PS5_HOST make deploy-runtime`.
b) Application update with the build from the gate (`/usr/bin/python3 scripts/native_app.py update --host $PS5_HOST`).
c) §6 trials in order: regression (1–3) → summary (4–6) → Xbox mode (7–13) → Ghostwire (14–15) → switching (16–23) → 24.
   On regression in 1–3: rollback to `.4` (§5). Results: journal `PROGRESS.md`.
