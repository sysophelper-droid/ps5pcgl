# Runtime `0.2.0-ps5pcgl.39` — QR codes for links from Unity games, VideoOut's status in the 120 Hz log, triggers and light bar in the game, crash helpers, notices for a game that prepares or stops responding, a CJK font, Denuvo (experimental)

[Polska wersja](../RUNTIME_39.md)

Date: 2026-12-16 (night 2026-12-15/16, tasks R, T, HP, OV, CJK, D; the integrator's assembly, round 2). Previous release:
[RUNTIME_38.md](RUNTIME_38.md). Changed: the title (`eboot.bin`, the in-title host `pw.bin`), `ntdll.prx` / `ntdll.prx.elf`,
`win32u.prx`, the PE modules `ntdll.dll` (x86_64 and i386) and `wow64.dll` (Wine patches **1267–1270**, **1290–1292**) and the
prefix template (the Noto Sans CJK SC font and `prefix-cjk.reg`); `pw_child.elf`, RADV (`libvulkan.prx`), DXVK and
VKD3D-Proton are unchanged. No new capability (bit). App 1.4.5 (test) pins `.39`.

| Patch | What |
| --- | --- |
| fork **0115** | Wine patch **1267**: a web address opened through `rundll32.exe url.dll,FileProtocolHandler` (Unity games), `explorer.exe <address>` or `cmd /c start "" <address>` reaches the title's QR code the way patch 1084's `winebrowser.exe` address does (§1) |
| fork **0116** | for a game that wants 120 Hz, a new `PW_WINE64 120hz status` line with the return codes and refresh rates of `sceVideoOutGetOutputStatus` and `sceVideoOutGetResolutionStatus` — the evidence for 120 Hz over HDMI 2.0 (§2) |
| fork **0117** | the profile's triggers (`trigger_rumble`/`trigger_resistance`) without their effect while the in-game menu is open and back after it; a pad that comes back (reconnected, the system's menu) gets the trigger effect and the light bar again; a DualSense/PlayStation-mode game that sets the light bar itself owns it — the profile's/cover colour never overrides it again (§2a) |
| fork **0118** | Wine patch **1270**: a crash-reporting (e.g. Detroit: Become Human's `breakpad_server.exe`) or diagnostic helper a game starts is completed at once with event handles instead of taking over the game as a launcher hand-off (§2b) |
| fork **0119** | the VideoOut cursor shows "Preparing the game {time}" until the game presents, and "The game is not responding" (with a close by holding Options) when a started game stops presenting frames — title only (§2c) |
| fork **0120** | Wine patch **1268**: listing a prefix directory with its base layers indexes the names already seen instead of a quadratic scan (§2d) |
| fork **0121** | Wine patch **1269**: the template's CJK fallback font (`PS5Fallback`) stays in `SystemLink` when the game's locale changes the codepage; the template has Noto Sans CJK SC and `prefix-cjk.reg` (§2d) |
| fork **0122** | **experimental**, only with `PW_SUD=1`: Wine patches **1290–1292** — Denuvo's direct system calls through kstuff-ng's Syscall User Dispatch (port of PC5), eight NT functions off the kernel table's empty slots (1291, for every game), a game's CPU cores (`PW_CPU_CORES`) (§2e) |

Numbers: R — fork 0115–0116 from the reservation 0115–0119, Wine 1267 from 1267–1272, RADV 0017–0019 unused (§2); T, HP, OV, CJK, D — the fork patches took the next numbers **0117**–**0122** at export (the fork series must be consecutive; the reserved 0120/0123 unused). Wine patches: CJK 1268–1269, HP **1270** (1268 at its author — renumbered while assembling, since CJK also used 1268), D 1290–1292; T and OV have no Wine patch (title-only changes). Group H (switching the controller in the game, Wine 1280–1281) is **not** in `.39`.

## 0. App ↔ runtime contract

No new capability bit. Addresses from the new programs take the same path as 1084's
(`pw_wine_open_url` in `ntdll.prx`), so they work with every app that turns `[url] open` on (the title calls
`pw_wine_set_url_open`). A new `120hz status` line (only at 120 Hz); the app does not read it.

Fork 0117 does not change the contract: it applies to profiles that already have `trigger_rumble`, `trigger_resistance` or
`light_bar` (`ds_extras`). App 1.4.5 also writes `light_bar = RRGGBB` for "Match console" in the game's cover colour
([GAME_PAD.md](GAME_PAD.md) §9) — an existing `.5` key. Fork 0118 (HP) and 0120–0121 (CJK) add no keys; the `.39` template has the new font and the runtime package carries
`prefix-cjk.reg` — app 1.4.5 merges it into existing prefixes at a game's first start (app part). Fork 0119 (OV) reads the
existing `[stall] text_first`/`text_frozen` and `PW_STALL_OVERLAY`. Fork 0122 (D, experimental): the variables `PW_SUD=1`
and `PW_CPU_CORES=4|6|8` through `[debug] env`
(an older runtime ignores them; app 1.4.5 lets a Denuvo game start only from `.39`, by the version number — the capability
word is full).

**Rollback** to `.38`: app 1.4.4 with the `.38` host (§5). App 1.4.5 pins `.39` (`PS5PCGL_PRIVATE_RUNTIME_VERSION`,
`src/runtime_pin_data.h`).

## 1. QR codes for addresses from `rundll32`, `explorer` and `cmd` (fork 0115, Wine 1267)

- **Why.** Trial 5 of the morning document 2026-12-15: Art of Rally and 112 Operator (Unity, Epic) open links (Discord,
  YouTube) through `Application.OpenURL`, which on Windows is `rundll32.exe url.dll,FileProtocolHandler <address>`. Patch 1084
  (`.20`) handed the title only the address of a `winebrowser.exe` start (ShellExecute), so the start was refused ("process
  creation is not supported on PS5") and `url summary` had `taken=0` — no QR code.
- **Change.** `ps5_open_url` in `dlls/ntdll/unix/process.c` (the same place as 1084, before the game hand-off and 1160's allowed
  programs) recognises the program by its image name and reads the address from its command line by
  `wine/ps5/url/pw_url_cmd.h` (pure logic, host test `tests/test_pw_url_cmd.c`, copied with `pw_url.h` into `dlls/ntdll/unix` by
  `tools/build_wine_ps5.sh`):

  | Program | Recognised | Address |
  | --- | --- | --- |
  | `winebrowser.exe` | as 1084, unchanged | the last argument, quoted or not |
  | `rundll32.exe` | `url.dll` (`FileProtocolHandler`, `OpenURL` and their A/W names) or `shell32.dll` (`ShellExec_RunDLL`, A/W); the library with or without a folder, with or without `.dll`, quoted; a comma or a space before the entry name; any case | the rest of the line, one pair of quotes removed |
  | `explorer.exe` | exactly one argument | that argument |
  | `cmd.exe` | switches, then `/c` or `/k`, `start`, an optional quoted title and `start` switches; the whole command quoted too | the only argument after them; the first command only (up to `&` or `\|` outside quotes), `^x` outside quotes is `x` |

  For `rundll32`, `explorer` and `cmd` only an argument with a scheme (2 or more characters before `:` — not a drive letter) is
  an address, so `explorer.exe C:\Games` is still refused quietly. The address then goes 1084's way: the sink's rule
  (`pw_url_valid`: `http`/`https` only, a host of letters, digits, dots and dashes, printable ASCII without spaces, under 512
  bytes — `file:`, `javascript:`, `ftp:`, `mailto:` are refused) and its `taken`/`refused` counters (the title log's
  `url summary` counts these addresses too). The caller gets what 1084 gives: the process and thread handles are events already
  set (a wait ends at once), the client id is zero — the game does not hang. A command line whose UTF-8 might not fit the 4 KiB
  buffer gives no address (never a cut one). `start` switches with a value (`/d <folder>`, `/node`, `/affinity`, `/machine`)
  are skipped with their value. Any other start of these programs is refused as before.
- **Logs** (no address): for `winebrowser.exe` 1084's lines with the host, unchanged; for the others only the program's
  constant word: `wine-ps5: rundll32: a web address went to the title, as a program that started`. Every refused start (after
  the `.39` review) writes one constant line with the program's word (`rundll32`, `explorer`, `cmd`, `winebrowser` or
  `program` for any other image — never its name or command line) and a reason number: `wine-ps5: rundll32: a start refused,
  reason 1` (0 not an address program, 1 no address, 2 too long, 3 an address the title does not show, 4 the title takes no
  addresses, 5 no handles) — a trial shows which route the game took.
  `docker/runtime/build-wine-ps5.sh` checks `ntdll.prx` for the strings `fileprotocolhandler` and the taken line and runs
  `test_pw_url_cmd` with the fork's other host tests.
- **Host tests** (`test_pw_url_cmd`, ASan/UBSan): program recognition (paths, case, look-alike names), every `rundll32` variant
  (quotes, spaces, tabs, a comma with a space, `url` without `.dll`, a path to the DLL, A/W), other entries and libraries
  (`InetIsOffline`, `Control_RunDLL`, `OpenAs_RunDLL`, `setupapi`), `explorer` (a folder, `/select`, two arguments, a drive
  letter), `cmd` (title, switches, switches with a value, a quoted command, `&`, `^&`, a title alone, extra arguments), 1084's rule for `winebrowser`,
  refused schemes (`file:`, `javascript:`, `ftp:`, `mailto:`, `data:`, `steam:`), the longest address and one byte too long, an
  overlong line, a small buffer, `NULL`.

## 2. 120 Hz over HDMI 2.0: VideoOut's output status in the log (fork 0116)

> **Trial result 2026-12-17 and decision:** with the `attribute3` 0x80040 declaration in title PPSA99587's `param.json` (trial zip, re-registration `reregister --mode meta`) the Gigabyte monitor over HDMI 2.0 got **`presenting at 119.88 Hz`** (before: `refused (0x80290016)`); the menu stayed at 59.94 Hz (`res_refresh=3`), the in-game FPS counter reached 120. The declaration went into release 1.4.5 (`packaging/sce_sys/param.json`). Existing installs may need the title re-registered after the update so the console reads the new `param.json`. Automatic 1440p/1080p — not needed in this trial, stays in the backlog to confirm on other displays.

- **Problem.** Trial 4 of the morning document 2026-12-15 (a Gigabyte monitor over HDMI 2.0, no VRR): the title logged
  `120hz wanted=1 from=profile output=supported` (`sceVideoOutIsOutputSupported(15)` = 1), and RADV
  `119.88 Hz refused (0x80290016)` — the game stayed at 59.94 Hz.
- **What others measured.** PS5_Vulkan (`docs/HARDWARE_FINDINGS.md`, entry 2026-10-10, measured on a console) and AnyPS5's
  model (`libSceVideoOut`, `Output.cpp`): `IsOutputSupported(15)` answers 1 whatever the title declares;
  `ConfigureOutput(15)` gives **`0x80290016` when the title's `param.json` does not declare 120 Hz** (`attribute3` without
  `0x80040`), and `0x80290019` when the output has no 120 Hz format (the console at 1080p: then `IsOutputSupported` = 0 too).
  With the declaration, at a console resolution of 1440p, the console itself switched the signal to 1440p 119.88 Hz and mode 15
  went through (119.9 FPS) — no call changing the resolution is needed (and none is known). `GetResolutionStatus` reports
  3840×2160 at every console resolution; its refresh id differs (3 = 59.94 Hz, 13 = 119.88 Hz).
- **Conclusion.** The standard PPSA99587 `param.json` has `"attribute3": 0` (the tiles too, `src/psfwd_tile.c`).
  RADV 0008 treats the title as declaring 120 Hz support when `PW_PC5_HIGH_REFRESH=1`, so the missing title declaration is
  the most likely reason mode 15 was refused. Automatic fallback to 1440p/1080p is deferred. RADV patch slots 0017–0019
  are still available. The 40 FPS, `refresh_120` and `PW_FPS_LIMIT` logic uses the refresh rate actually selected.
- **Change (diagnostics only, proposal A).** When a game wants 120 Hz — and only then — the title reads
  `sceVideoOutGetOutputStatus` and `sceVideoOutGetResolutionStatus` (read only, each into its own zeroed 64 B buffer; decoding
  in `native/pw_videoout_status.h`, host test `test_pw_videoout_status`) and writes one line of numbers:
  `PW_WINE64 120hz status out_rc=0x00000000 out_resolution=N out_refresh=N res_rc=0x00000000 res_size=3840x2160 res_refresh=N`.
  A refused call keeps its code and its fields are 0. A start without 120 Hz calls neither function.
- **Proposal B (approved for testing).** The package `dist/release/PPSA99587-1.4.5-hz120-test.zip` (build `780d0255ab33`)
  declares 120 Hz through `"attribute3": 524352` (`0x80040`) in `sce_sys/param.json`. The value `0x200` causes
  `sceVideoOutOpen` to fail with `0x80290001`. VRR (`0x40000`) requires a separate trial. Close the app, back up the current
  title folder outside `/data/homebrew/`, extract the ZIP, and replace the entire `/data/homebrew/PPSA99587/` folder.
  Register the title again through ShadowMountPlus so the console reads `param.json` at installation. App data stays in
  `/data/ps5pcgamelauncher/`. The standard and trial variants share `contentVersion` (`01.004.005`), so the in-app updater
  does not switch between them. To return to the standard variant, follow the same manual reinstall steps with
  `dist/release/PPSA99587-1.4.5-test.zip`.
  The console result is pending. The trial covers the HDMI 2.0 monitor at Automatic, 1440p and 1080p, any signal switch
  at menu startup, behaviour with 120 Hz output disabled, and the menu, overlay and keyboard on a 60 Hz TV and a 4K@120 TV.

### 2a. The profile's triggers in the in-game menu and a pad that comes back (fork 0117)

- **Why.** Backlog "Light bar from the cover or picture colour, adaptive trigger emulation in Xbox mode" (PC5). The profile's
  trigger resistance or vibration (`.5`) stayed on L2/R2 in the in-game menu too (Options + Create), and a pad that
  reconnected (or came back from the system's menu) lost the effect and the light bar colour — the runtime set them only when
  the pad opened.
- **Change.** `pw_trigger_extras_pause` takes the effect off when the menu opens and sends the effect as it is at that moment
  when it closes (the game's rumble is followed meanwhile, not sent); `pw_trigger_extras_again` sends it again when the pad
  comes back. `pw_pad_extras_back` tells a comeback (the "connected" state after "disconnected" or "system", never the first
  reading). The light bar has an owner (`PwLightOwner`, user decision 2026-12-15): a game in `dualsense` or `playstation`
  mode that writes a light bar in an output report changes its colours freely, and the profile's colour (also the app's
  cover colour) is never sent again — not when the pad comes back (the game's last colour then), not after the in-game menu,
  a switch or a re-created device. Until then, and in every other case: the profile's colour from the pad's opening (visible
  also before the game's first report — accepted). The game's trigger effects are never touched.
- **Log.** `PW_WINE64 light_bar=set status=…` at the pad's opening (no colour since `.39`), `PW_WINE64 trigger extras=menu|resume|again` (the first send or a failure), `PW_WINE64 light_bar again status=…`
  on a failure, at the end `PW_WINE64 pad extras backs=<n> menu_pauses=<n> game_light=<n>` (numbers only).
- **Tests.** `test_pw_wine_display` (`test_trigger_extras_menu_and_back`, `test_light_owner` — among others five successive
  game colours with nothing of ours in between) on the Mac (clang, ASan/UBSan) and in the Wine image
  (clang-18); the objects `native/wine64_main.c` and `native/pw_wine_display.c` compiled with the PS5 compiler and `-Werror`
  (volume `ps5steam-runtime-title-work`, read only). `test_runtime39.py` (class `Patch0117`).

### 2b. Crash helpers do not take over the game (fork 0118, Wine 1270)

- **Why.** Detroit: Become Human (Steam) starts `breakpad_server.exe` at launch. The launcher hand-off (Wine 1069) took it for
  the game and replaced the real game with it; the profile saved the wrong executable and the next start ended in the helper.
- **Change.** `ps5_open_url`/hand-off in `dlls/ntdll/unix/process.c`: after Wine checks the file, a program named like a known
  crash-reporting or diagnostic helper (name rule `wine/ps5/ntdll/pw_handoff_helper.h`, the UTF-16 base name, case-insensitive:
  among others breakpad, crashpad, CrashReporter, BugReport, ErrorReporter, WargamingErrorMonitor, DxDiag) completes at once
  as in 1267: the caller gets two event handles already set, the game keeps running. Installers and Chromium processes stay
  with Wine 1160's rules.
- **Log.** `wine-ps5: helper: count=1` (or `count=0` when the events could not be made) — no program name.
  `build-wine-ps5.sh` checks that line in `ntdll.prx` and runs the host test `test_pw_handoff_helper`.
- **Number.** Wine patch 1268 at its author; moved to **1270** while assembling (CJK took 1268/1269): the file name and the
  fork patch's subject.

### 2c. "Preparing the game" and "The game is not responding" on the VideoOut cursor (fork 0119)

- **Why.** Games with a long first load (Warcraft III: about 25 s of black after the first picture) and games that stop
  presenting frames looked like a hung console.
- **Change (title only: `native/pw_stall.{c,h}`, `native/wine64_main.c`).** The VideoOut cursor shows a preparation timer from
  the start; with RADV flip statistics the timer and spinner wait for two successful swapchain flips or a GDI game frame (a
  lone device-creation flip is not enough). The second flip arms the warning after 10 s without frames; later flips push it
  back. Texts from the existing `[stall] text_first` / `text_frozen` with `{time}` (the app translates them), PL/EN fallback;
  a 64×64 panel with margins, "Hold Options to close" — holding Options for a second while the warning shows closes the game
  through the existing Alt+F4 path. The menu and QR code take precedence, the warning precedes the performance HUD.
  `PW_STALL_OVERLAY=0` turns the notices off.
- **Log and tests.** `PW_WINE64 stall cursor on=vulkan|title rc=N`. Host test `test_pw_stall` (long load, resume, GDI handover,
  language, margins, Options hold) — in the title build.

### 2d. A CJK font in the template and faster directory listings (fork 0120–0121, Wine 1268–1269)

- **Why.** Chinese, Japanese and Korean games showed boxes instead of characters (no CJK font in the prefix). Listing large
  directories in a thin prefix (prefix + base layers, patches 1050/1083) was quadratic.
- **Template.** Noto Sans CJK SC Regular 2.004 (OFL-1.1, one OTF file of 16 437 364 B, `2c76254f…`, licence `6a73f954…`;
  `components.cjk_fonts` in the lock) in `drive_c/windows/Fonts/`, registration and fallback links from
  `docker/runtime/prefix-cjk.reg` (`Fonts`, `FontLink\SystemLink` as `REG_MULTI_SZ`, `FontSubstitutes`: MS Gothic, MS UI Gothic,
  SimSun, Gulim, Meiryo, Microsoft YaHei), merged into the template's `system.reg` (`build.template.registries`); the `.reg`
  file ships in the runtime package and the app merges it into existing prefixes (app part, diagnostics 855 stages 12–14).
  Licence notice: `THIRD_PARTY.md`.
- **Wine 1269** (win32u): when the default system links are rewritten after a codepage change (the game's `LC_ALL`), it appends
  the template's `SystemLink\PS5Fallback\Link` after the locale's preferred fonts.
- **Wine 1268** (ntdll): merging a directory listing from the layers uses one shared name index (case-insensitive) instead of
  scanning the list for each candidate; the index lives only during the merge, the old path on an allocation failure. Host
  measurement: 12 000 names 5.25 s → 3.9 ms. Header `wine/ps5/files/pw_dir_name_index.h`, host test `test_pw_dir_name_index`.
- **While assembling** the fork `PUBLICATION_ALLOWLIST.txt` changes were taken out of both patches (the v0.2.0 release's list;
  in the Wine build order, after `upstream-patches/`, they did not apply, and no other fork patch changes it).

### 2e. Experimental: Denuvo's direct system calls through kstuff-ng's SUD, CPU cores (fork 0122, Wine 1290–1292)

**Experimental** — it works only with `PW_SUD=1` (a game option, off by default) and a test build of kstuff-ng with SUD (PR #9,
not merged); without them `.39` behaves as without this patch (except 1291, below). After the fourth review round: the game
is closed when kstuff-ng refuses after a thread registered (`wine-ps5: sud: a thread could not be registered … (exit code 93)`,
the app's session reason `sud-refused`), a two-question probe (QUERY and the unknown mode 3), a thread interrupted in the
trampoline is rewound. The fifth and sixth rounds (clones `b527375`, `1777fdb`) remove the hang and needless-SIGKILL risks at process exit and on a refusal that
Codex's last reviews pointed out (sixth: a non-blocking stderr fallback, the watchdog no longer stands down early) (details in [DENUVO.md](DENUVO.md)).

- **Why.** Denuvo Anti-Tamper reads the system call number out of `ntdll`'s code and runs its own `syscall` instruction. The
  PS5 kernel refuses a `syscall` from outside `libkernel`; the game ends with CE-108255-1 about 2 s after the start
  (DEATHLOOP, issue #4; Maneater at Playden). kstuff-ng (PR #9, not merged yet) has Syscall User Dispatch: such a `syscall`
  from a registered thread goes to a handler in the process.
- **Change.** **Wine 1290** (port of PC5 Wine 1058 + 1069, author youss17x kept, LGPL): only with `PW_SUD=1` — one QUERY per
  process (detection: only an answer of 0/1 other than the parent's pid = kstuff-ng with SUD, otherwise nothing is turned on,
  one line with the reason); then every Windows thread registers with `libkernel`'s code range, the `syscall_dispatch`
  selector and a handler that builds the frame as Wine's Linux SIGSYS handler does and enters Wine's system call dispatcher
  (numbers, bounds and `STATUS_INVALID_SYSTEM_SERVICE` are Wine's; `RESTORE_FLAGS_INSTRUMENTATION` as on Linux).
  **Wine 1291** (PC5 1064/1072/1075/1083): eight NT functions moved off numbers that are empty in the PS5 kernel's table
  (kstuff-ng does not dispatch them) — **for every game**, not only with the option; programs calling through `ntdll` see no
  difference. It stays by the user's decision (2026-12-15): without it the Denuvo option would be useless. It also changes the
  PE `ntdll.dll` and `wow64.dll`. **Wine 1292** (ours, PC5's idea): `PW_CPU_CORES=4|6|8` lowers the core count the game sees
  (never above the process's CPUs; the masks follow the count, no thread pinning) when `WINE_CPU_TOPOLOGY` is not set.
  Rules: `wine/ps5/sud/pw_sud.h` (host test `test_pw_sud`).
- **Contract.** Variables of the `PW_` family (every title passes them, an older one ignores them) — no capability bit.
  App 1.4.5 writes them as `[debug] env` from the game options "Denuvo: direct system calls" and "CPU cores", and lets a
  Denuvo game start only on runtime `0.2.0-ps5pcgl.39` or later — description: [DENUVO.md](DENUVO.md).
- **Note.** Without the test kstuff-ng with SUD (PR #9) the option gives only a line with the refusal reason (fail closed).
  With it every system call of the process goes through kstuff — a slowdown (Playden: Cyberpunk 2077 at 9 instead of 35 fps),
  hence a per-game option, off by default. Steam Denuvo games with online activation will still stop (offline emulation).

## 3. Tests

Fork host tests (Mac, clang, ASan/UBSan, from the fork tree at the build's commit `2674570f…`, class `ForkHostTests`):
`test_pw_url_cmd`, `test_pw_url`, `test_pw_wine_sink`, `test_pw_videoout_status`, `test_pw_wine_display`,
`test_pw_handoff_helper`, `test_pw_stall`, `test_pw_dir_name_index`, `test_pw_sud`. The Wine build runs the Wine host tests in
`host_tests.log` (also `test_pw_handoff_helper`, `test_pw_dir_name_index`, `test_pw_sud`), the title build the title host
tests (among them `test_pw_stall`, `test_pw_wine_display`). The fork's header staging tests (`test_build_wine_ps5.py`,
`test_build_host_wine_staging.py`) through `test_runtime23`. `fork.py check --wine`: 121 patches, every one applies (also after
`upstream-patches/`). Project tests: `tests/test_runtime39.py` and the other `test_runtime*` — results in the verification notes.

## 4. Builds

The integrator's assembly, round 2 (2026-12-16, 03:00–04:50; D in its sixth round from 04:35): R (0115–0116) + T (0117) + HP (0118) + OV (0119) + CJK
(0120–0121) + D (0122, experimental); no H. Wine modules: the final build (D round 6) in one run; both earlier series (D rounds 4 and 5) gave two runs each with identical `SHA256SUMS`; the title, the in-title
host, the template, the package and the release —
single run (no reproducibility comparison). The template was rebuilt (`template-overlay`): the same zip `61054e27…` as the
CJK group's independent host build.

| Step | Command | Result |
| --- | --- | --- |
| bump | `python3 scripts/runtime_build.py bump` (R), then entries 0117–0122 in the lock by hand and `unpin` | `0.2.0-ps5pcgl.38` → `0.2.0-ps5pcgl.39`, 121 fork patches (0115–0122) |
| Wine modules | `python3 scripts/runtime_build.py wine-ps5` (×1; earlier series ×2, identical) | series of 288 patches `1c7cd8103bcdc1aa0eb66f17eab661f0bb89d9de9d7b116a63eada9381ded557` (`.38`: 281, `401d003b…`); 6 modules changed (table below; the old ones under `previous_modules_sha256["0.2.0-ps5pcgl.38"]`, by hand); `libvulkan.prx`, `xinput1_3`, `dinput` and the rest as in `.38`; Wine host tests OK, the strings of 1267, 1270, 1290/1292 checked by `build-wine-ps5.sh` |
| title | `python3 scripts/runtime_build.py title` | `eboot.bin` `7b94ff02f378bb9d717f41678974f78b98076a3350e87df48f9d078093cf6a7a`, build id `2674570f299a228ea31a86db59fb2c20e05fc822` (121 patches); `pw_child.elf` unchanged (`d9f18517…`); title host tests OK |
| in-title host | `python3 scripts/runtime_build.py title --in-title` | `pw.bin` `3b6f18e4b20f0a6590464ea20711e9ae7f31599d10da3362053e0f3beccc2c50` (354 751 B) |
| template | `python3 scripts/runtime_build.py template-overlay` | `ps5pcgl-template-0.2.0-ps5pcgl.39.zip` `61054e2735771d800c64f549012422f76ac08ea3b1bd5a0b97c6ec3ae4e93de9` (1934 files: those of `.38` + the CJK font and its licence; `system.reg` with `prefix-cjk.reg`) |
| pin | `python3 scripts/runtime_build.py pin --derivation … --changed …` | `eboot.bin`, build id, `pw_child.elf`, template, `checks.runtime_0.2.0-ps5pcgl.39` (series 288); lock copy `.toolchain/runtime/package/0.2.0-ps5pcgl.39-in-title/UPSTREAM-0.2.0-ps5pcgl.39.json` (by hand, as for `.38`) |
| in-title package | `python3 scripts/runtime_build.py package --in-title` | `ps5pcgl-runtime-0.2.0-ps5pcgl.39.zip` `f2a48e05fd3201d94af6dc2edc255e108597b89903be3face84728f017f1eed5` (2493 files, with `prefix-cjk.reg`) |
| release (local) | `python3 scripts/runtime_build.py publish` | `dist/release/runtime-0.2.0-ps5pcgl.39/` (not uploaded), table below; `src/runtime_pin_data.h` regenerated, `src/runtime_prospero.h` pins `.39` |
| verify | `python3 scripts/runtime_build.py verify --locks-only` | OK |

| Module | Size | SHA-256 |
| --- | --- | --- |
| `x86_64-unix/ntdll.prx` | 896 706 B | `18c121554854fceaa38fb390a72f9d7bc72ce7356ce8d7001f3b73a920801fa8` |
| `x86_64-unix/ntdll.prx.elf` | 1 020 516 B | `1a7cf84b238641db4616296ffcdf6e8f67dd223f3f93949d79ff4f03b6ec8947` |
| `x86_64-unix/win32u.prx` | 2 460 722 B | `1fb7a97a340250b3a5e9fe2ee237faaee8326749222b45c5817b81e2f50dcb45` |
| `x86_64-windows/ntdll.dll` | 4 804 521 B | `dfffc67a332410521bd2d6dfb45082c836aa384ebb10e7aec75651e4b0834943` |
| `i386-windows/ntdll.dll` | 3 793 470 B | `aa7215e8d7068dd8654eaae8ed7ccbf193b0dae5220a5217574560299af6e522` |
| `x86_64-windows/wow64.dll` | 1 588 722 B | `2f8abf54f7652ecba216edde2989ca09a1f0845597e5a98049a5a163499b9d1c` |

| File | Size | SHA-256 |
| --- | --- | --- |
| `ps5pcgl-runtime-0.2.0-ps5pcgl.39.zip` (no `pw.bin`; 2504 zip entries) | 374 205 345 B | `6aa4e8c8b10e1200e36cae679cac483557229f83b376de4fdc1ee7ab3ba06733` |
| `ps5pcgl-template-0.2.0-ps5pcgl.39.zip` (1935 entries, 1934 files + `template.json`) | 150 526 684 B | `2c428226cd9906a6a3fe73653601cdda11dffdfd73cf590d8eed18d0f0901fcd` |
| `ps5pcgl-runtime.json` (manifest) | 500 700 B | `bff1acba793c94fe51550762a7ea0da2426832dba1d38bf1704f7f01a2966759` |
| the template's `template.json` | — | `0151b1b39c39d3738f425c33e37f6a8c65d15fba0c9db5e810a140f8e17d5b3f` |
| `pw.bin` (for the app zip) | 354 751 B | `3b6f18e4b20f0a6590464ea20711e9ae7f31599d10da3362053e0f3beccc2c50` |
| `SOURCES.txt` | 23 275 B | `5ecfe70fc7ba2fed7c674e2fca0dd24bf3b10241a528c82acc21be6c8908e337` |
| `release.json` | 1 532 B | `e7c94da5171ea6cbe320a773271ba524168a5bb2eb3ad2df230a1f1018ef13c5` |
| lock copy `UPSTREAM-0.2.0-ps5pcgl.39.json` | — | `392d78483532d5634980534bd398daa5a3afc469d95d3914db36a28a5f065464` |

**Before app 1.4.5 is released, the GitHub release `runtime-0.2.0-ps5pcgl.39` with 6 assets must be published** (the folder above
without `pw.bin`, which goes into the app zip).

| Patch | SHA-256 |
| --- | --- |
| fork 0115 | `9bd7fb2df2cb6cbb77055bf235fe18397b9b253f06ec25db2ee3c7e49fd407d3` |
| fork 0116 | `1449b5614cbcc9c149cebee33491fc33119919b966f5feef13ec6b9f585979ad` |
| fork 0117 | `ac8a2653d5e009a4427ab8d0348af29e84548630b19df691c51fedd1f4ab526c` |
| fork 0118 | `033b004846a8ab600b7dea87b29b4cc457cafb2de2a52aaa2cc864cb5736bdce` |
| fork 0119 | `f4e7395ba834fb484f892c78bd90612fec53a269e72df88b9e1ca8d2fc41daf3` |
| fork 0120 | `1b71ee348db86addec33df540877a6d3a89e1afb2d599e7eb59d115a352da423` |
| fork 0121 | `a65f00e52e62423644cdae626fc12d1cddc81d44696d22693828ac3f54bd9880` |
| fork 0122 | `74ba557adef56278d47886d8bcff8d3294a3c0cd4873be09fd4c3ddc30d57109` |
| Wine 1267 | `09df80c6de1f4235df1585c122e13a36638f5cb6466d462f56fc55d521d794d3` |
| Wine 1268 | `bd4251e4509efb690d049be91b6c205a1ba53ca65e1bcfaf126dadac08b7e879` |
| Wine 1269 | `054f25e50815f4f704d0908d83984a1e2c9df256e4cf92921b8566a9c7002170` |
| Wine 1270 | `99b7c1110f4480bf3ee95c029d0783ae1e3fab549ce07cc14c4c887904e630f8` |
| Wine 1290 | `9aac00d71e9f02ae436245527998f0d7b3b2e968fa61b9e55eb8e106bb1595c2` |
| Wine 1291 | `a4d029065aae991ff282d276cc07ba2cfc8e36c006f2ef714df119ba201a333e` |
| Wine 1292 | `15e35a17660920b5cdb296d78e99bb64db8e828e635f3a62177bbc0f0b9032e8` |

## 5. Console trial and rollback

Trials (private verification notes, unpublished): a Discord/YouTube link in Art of Rally → QR code (`url summary taken=1`, the
line `wine-ps5: rundll32: a web address went to the title`; otherwise the line `a start refused, reason N` tells which route
the game took); the same in 112 Operator; 120 Hz on the HDMI 2.0 monitor (the `120hz status` line at the console resolution
Automatic, 1440p and 1080p — codes and refresh ids); 120 Hz on a 4K@120 TV unchanged; regression of the menu, overlay,
on-screen keyboard and the Epic sign-in QR code (`winebrowser`). Repeat the 120 Hz trials after manually installing variant B (§2).

Trials of T, HP, OV, CJK, D (the same private notes, one set per group): an Xbox-mode game with "Triggers: resistance" 50 % — the
in-game menu takes the resistance off, closing it brings it back, a pad switched off and on in the game and a return from
the system's menu (PS) bring back the resistance and the light bar colour, a DualSense game that sets the light bar keeps
its colours (the line `pad extras backs=… menu_pauses=… game_light=…`); Detroit: Become Human with the profile that saved `breakpad_server.exe` — two starts to the menu (`wine-ps5: helper:
count=1`); Warcraft III (long first load: "Preparing the game" until the second flip), Beyond: Two Souls PL/EN, a frozen
picture and the close by holding Options; a Japanese/Chinese/Korean game in a new prefix and in a prefix from `.38`
(characters instead of boxes, a second start, a non-English `LC_ALL`), the time to list a large directory; the Denuvo option (experimental) in an ordinary game has no effect, DEATHLOOP with the option and the usual kstuff (the
refusal line, reason 4), with the test kstuff-ng with SUD ("answers"/"on" lines, does the game get past `.rdata`), Planet
Coaster (stops at online activation), CPU cores 4/8 (the line), rollback to 1.4.4.

Rolling back to `.38` is app **1.4.4** with its host, not the runtime alone: 1.4.5 pins `.39` and runs the `.39` `/app0/pw.bin`.

1. Restore 1.4.4 from its zip (`PPSA99587-1.4.4-test.zip`, the `.38` host `pw.bin` `b45e44b9…`), then `package/` and
   `manifest.json` into `.toolchain/deployed/PPSA99587/` (skill `app-change`, "Rollback").
2. Runtime `.38` stays on the console (`pw-0.2.0-ps5pcgl.38`, `runtime/template/0.2.0-ps5pcgl.38`). Only when its files must be
   uploaded again — always with `--in-title`:

```sh
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --in-title --lock .toolchain/runtime/package/0.2.0-ps5pcgl.38-in-title/UPSTREAM-0.2.0-ps5pcgl.38.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --in-title --lock .toolchain/runtime/package/0.2.0-ps5pcgl.38-in-title/UPSTREAM-0.2.0-ps5pcgl.38.json
```

3. Check: Settings show runtime `0.2.0-ps5pcgl.38` as ready; start one game and read `session-N.log`.

Previous `.38` title: `eboot.bin` `a0c88f9c43b473391dcab1b3f4559459a413d21ba7cb6ead1e33b27f1d30ddec`. App 1.4.4 on `.38` works as
before this night (links from Unity games without a QR code).
