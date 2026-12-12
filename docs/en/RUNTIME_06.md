# Runtime `0.2.0-ps5steam.6` — mouse wheel and buttons, FAudio 26.10 (XAudio2), DualSense effects mask, Create and screenshots

[Polska wersja](../RUNTIME_06.md)

Status: 2026-10-30 (night), **built and checked on the host, not deployed**. The console runs `0.2.0-ps5steam.5` — `.6`
goes out in the morning with the user's consent; rollback to `.5` in §5. Previous release: [RUNTIME_05.md](RUNTIME_05.md)
(Polish). Screenshot research: research/CREATE_SCREENSHOT.md.

## 0. App ↔ runtime contract — differences from `.5`

Everything in [RUNTIME_05.md](RUNTIME_05.md) §0 still holds, except:

| Capability / line | `.5` | `.6` | App |
| --- | --- | --- | --- |
| `ds_summary`: the `effects=` field of `PW_WINE64 dualsense summary …` | `effects=0x<1–8 hex digits>`, bit = code & 31 for 0x01–0x27 (0x05 and 0x25 → the same bit `0x20`) | `effects=0x<16 hex digits>` — **always exactly 16 digits**, 64-bit mask, bit = effect code (0x01–0x3F), e.g. 0x05 + 0x25 → `0x0000002000000020` | `src/runtime_launch.c` tells the formats apart by the digit count: 1–8 = `.5`, 16 = `.6`, anything else (9–15, 17+) = damaged line (as before: no data). `runtime.stage 859` (use mask) unchanged; the raw mask in `RuntimeSessionReport.ds_effects`, `ds_effects_v6` = 1 for `.6`. An app without this change (e.g. `14d66c40c5c0`) treats a `.6` line as damaged — no `runtime.stage 859`, everything else works. |
| `mouse_wheel` (new) | — | `[input] <button> = mouse_x1 \| mouse_x2 \| mouse_wheel_up \| mouse_wheel_down \| mouse_wheel_left \| mouse_wheel_right` (the mouse's side buttons; wheel: one notch per press) | The app **does not write** these yet (no editor rows); a `.5` parser would refuse the whole profile, so a future writer needs `mouse_wheel` in the manifest. An unknown capability name is bit 0 for the app — no effect. |
| Physical USB mouse | wheel dropped, 3 buttons | vertical and horizontal wheel (`WM_MOUSEWHEEL`/`WM_MOUSEHWHEEL`, raw input, DirectInput Z axis), side buttons X1/X2; the wheel click stays bit 4 → middle | no app change |
| `[debug] env` (diagnostics; `PW_…` names pass both the `.5` and `.6` validator) | — | `PW_MOUSE_WHEEL_INVERT=1` — flips both wheels; `PW_CAPTURE_OFF=0` — screenshots and video recording stay on in this game (they are blocked by default, §1, 0024; `=1` blocks despite the `capture-on` file) | the app does not write them; by hand in a profile, or the file `/data/prospero-win/capture-on` |

New session log lines (`/data/prospero-win/logs/session-N.log`, codes and counts only):
- `PW_WINE64 hid mouse buttons new=<mask> seen=<mask>` — the first time a button bit beyond left/right comes (which bit the console gives the wheel click and side buttons);
- `PW_WINE64 hid mouse wheel=<notches> tilt=<notches>` — the first 3 reads with the wheel (the sign is the direction);
- `PW_WINE64 hid mouse summary wheel=<notches> tilt=<notches> middle=<presses> side=<presses> buttons_seen=<mask>` — at the game's end, when a mouse was open;
- `PW_WINE64 capture off share=… init=… prohibit=… screenshot=… disable=… active=<0/1> gate=<default|env|file>` at the game's start and `PW_WINE64 capture on permit=… terminate=… enable=…` at its end — **by default in every game** (0024); `PW_WINE64 capture unchanged gate=<env|file>` — blocking turned off; `PW_WINE64 capture on skipped=pending` — the blocking thread had not finished by the game's end (the prohibition ends with the process); `PW_WINE64 capture off thread=<rc> …` — the thread could not be created.

Deployment order: runtime first, then (optionally) the app with the new parser — either order works, the app writes
nothing new. The app from this branch works with `.5` unchanged (the `.5` format still parses).

## 1. Fork patches

| Patch | Scope | Source |
| --- | --- | --- |
| 0021 | mouse: wheel, horizontal wheel, side buttons, diagnostics; pad bindings `mouse_x1/x2`, `mouse_wheel_*`; Wine patch **0921** (the PS5 driver in win32u) | own |
| 0022 | `dualsense summary`: 64-bit `effects` mask, 16 digits | own |
| 0023 | Wine patch **0922** = Wine commit `c23103d80838` (FAudio 26.10) unchanged; `build_wine_ps5.sh` builds `xaudio2_0`–`xaudio2_9` | upstream Wine (Alexandre Julliard) / FAudio (Ethan Lee, Bart van der Werf) |
| 0024 | the console's screenshots and video recording blocked during a game, **on by default** (user's decision 2026-10-30); off with `PW_CAPTURE_OFF=0` / the `capture-on` file | own; API names and values as SharpProspero (SvenGDK) declares them |

### 0021 — mouse
The title summed the wheel of the `sceMouseRead` records and dropped it; the sink (`pw_wine_sink`) had no event for it and
the driver knew 3 buttons. Now: a new sink input type **4 = wheel** (`code` 0 vertical / 1 horizontal, `x` = motion in
`WHEEL_DELTA` units, + away from the user / right, ≤ 64 notches a read), buttons **3 = X1, 4 = X2** (record bits 8 and 16,
`SCE_MOUSE_BUTTON_OPTIONAL2/3`). Wine patch 0921 sends them as `MOUSEEVENTF_WHEEL`/`HWHEEL` and `XDOWN`/`XUP`
(`XBUTTON1/2`) — Wine's server turns that into `WM_MOUSEWHEEL`, `WM_MOUSEHWHEEL`, `WM_XBUTTON*` and raw input
(`RI_MOUSE_WHEEL`, DirectInput's Z axis and buttons 3–4). An older driver ignores type 4 and buttons > 2, an older title
never sends them. **The middle button** was already passed on (bit 4 → `MIDDLEDOWN`); since it did not work in games, the
console may give the wheel click another bit — hence the `hid mouse buttons new=…` line (trial M2). The wheel's sign is
not documented — the `hid mouse wheel=…` line and `mouseprobe.exe` will show it; `PW_MOUSE_WHEEL_INVERT=1` flips it
without a rebuild. Needs **`win32u.prx`** rebuilt (shipped for the first time, §3a).

### 0022 — effects mask
`effects |= 1ull << code` for 0x01–0x3F, `snprintf("effects=0x%016llx")`, 256-byte line buffer.

### 0023 — FAudio 26.10 (GRIP's crashes in `XAudio2_7.dll`)
Diagnosis (§4b): both GRIP crashes (UE4, XAudio2_7) are FAudio's mixer thread — `+0xF20D` = the call of
`callback->OnLoopEnd` in `end_buffer` (right after the locks are released), `+0xCF52` = the store of decoded samples in
`FAudio_INTERNAL_Convert_S16_To_F32_SSE2` (`DecodePCM16` → `decoded_audio`). Wine 490f6d5 carries FAudio **26.09**, whose
resampler wrote past `resampled_audio`/`decoded_audio` once a voice played at ratio 1 and then changed pitch (an engine in
a racing game!) — FAudio [#414](https://github.com/FNA-XNA/FAudio/issues/414), [#422](https://github.com/FNA-XNA/FAudio/issues/422),
Wine [bug 60294](https://bugs.winehq.org/show_bug.cgi?id=60294) ("Multiple games crash after FAudio 26.09 import").
FAudio's fixes `a3b49d6`, `2ead980`, `ee01836`, `833705a`, `81a5b8a` are in FAudio 26.10, which Wine imported as
[`c23103d80838`](https://gitlab.winehq.org/wine/wine/-/commit/c23103d80838) — Wine patch 0922 is that commit byte for byte
(SHA-256 `61ff6864…1c7781`, applies cleanly to 490f6d5). Every `xaudio2_0`–`xaudio2_9` (i386 + x86_64) is built with it;
XACT, X3DAudio, XAPOFX stay the release's (26.09). No Microsoft binaries.

### 0024 — Create and the screenshot (blocked by default)
The user's decision (2026-10-30): the Create combinations stay, and the system's screenshots and video recording are turned
off while a game runs. Details and sources: research/CREATE_SCREENSHOT.md.
- **By default in every game**, once Wine's environment is set: `libSceShare` (sysmodule 0x010F)
  `sceShareInitialize(128 KiB, 700, 0)` + `sceShareFeatureProhibit(1|2)` (video recording + screenshot; Prohibit is tried
  even when Initialize refuses — it may be initialized already), then `libSceScreenShot` (0x009C) `sceScreenShotDisable()`.
  At **every** end of the game (`session_end`: Options + Create, the game exiting, return to the app)
  `sceShareFeaturePermit(3)`, `sceShareTerminate()` (only after a good Initialize), `sceScreenShotEnable()` — only what succeeded.
- **Turning it off** (e.g. to record a game): `[debug] env = PW_CAPTURE_OFF=0` in the game's profile, or an empty file
  `/data/prospero-win/capture-on` (all games). `PW_CAPTURE_OFF=1` in a profile blocks despite the file (the profile wins).
  The first version's `capture-off` file is no longer needed and does nothing. Log: `gate=default|env|file`.
- **The game always starts**: the system calls run on a detached thread of their own, once per title process (entering that
  path again in the same process does nothing). A hanging or refused `sceShareInitialize`/`Prohibit` never holds Wine's start
  — its only effect is a log line. The end undoes the prohibition only when the thread has finished; otherwise
  `capture on skipped=pending` (the prohibition and Share's initialization end with the title's process, which closes or
  restarts right after). A missing module or function is skipped (`-1`), never called through NULL; codes unchanged.
- `sceShareInitialize` twice: it does not happen within one process (the state guard); after the title restarts (back to
  the launcher) it is a new process — the previous initialization ended with the previous process. Should the system refuse
  (`init=0x8…`), Prohibit is tried anyway, Terminate is not — the result is in the log (trial Z2).

## 2. Patches and provenance (SHA-256 of the files in `third_party/prospero-win/patches/`)

| Patch | Author (kept) | Source | Capability | SHA-256 |
| --- | --- | --- | --- | --- |
| `0021-ps5steam-the-mouse-wheel-its-click-and-the-side-butt.patch` | sysophelper | own; brings Wine patch `0921-win32u-ps5-the-mouse-wheel-and-the-side-buttons.patch` | `mouse_wheel` | `49ac67efa7a95a58c27c031d634c03ef13e32f79503300e9529121d5b4d799b4` |
| `0022-ps5steam-dualsense-summary-a-bit-for-every-trigger-e.patch` | sysophelper | own | — (`ds_summary`, new format) | `0ea6dbc2c76b7a5d7a38b7dedf9eb7162ec8681849a82199d8df70402639cd13` |
| `0023-ps5steam-FAudio-26.10-in-the-XAudio2-modules-Wine-pa.patch` | sysophelper (fork patch); inside, Wine patch `0922-faudio-import-upstream-release-26-10.patch` = Wine commit `c23103d8083872c75cd4f9a5d6b54ad222177e50`, author **Alexandre Julliard**, byte for byte (`61ff6864860ab23c944cd80cbc7db691893e13e29eb0993f4ad58d9ade1c7781`); FAudio fixes: Ethan Lee (`a3b49d6`, `2ead980`, `ee01836`, `833705a`), Bart van der Werf (`81a5b8a`) | upstream Wine / FAudio (LGPL-2.1+ / zlib) | — | `a61fa38cebf669dfecd4cbf72e7878d6f8f9c87a698e0cc2056008b59763883c` |
| `0024-ps5steam-the-console-s-capture-prohibited-while-a-ga.patch` | sysophelper | own; API names/values as SharpProspero (SvenGDK) declares them — no code | — (default; off with `[debug] env`/file) | `87d2e3cbfff154508171a5016f31d1850d118df14835cca8eca85eeb97550737` |

The whole series (upstream-patches 0001–0004 + patches 0001–0024) applies with `git am` to v0.2.0 `644e32e`. Wine series:
**100** patches (`.5`'s 98 + 0921 + 0922), SHA-256 `d74351eafaa54b8fe199e5ceb7e24082b56533f97875b3ce498754ef99e820ac`.
Pins: `third_party/prospero-win/UPSTREAM.json` (`fork.patches`, `fork.previous["0.2.0-ps5steam.5"]`,
`wine_ps5.previous_modules_sha256["0.2.0-ps5steam.5"]`, `wine_ps5.wine_series.previous["0.2.0-ps5steam.5"]`,
`build.template.previous_zip_sha256["0.2.0-ps5steam.5"]`; `fork.not_carried` — FAudio for XACT/X3DAudio/XAPOFX).

## 3. Artifacts and checksums (2026-10-30)

| Artifact | SHA-256 | Notes |
| --- | --- | --- |
| `eboot.bin` (title PPSA99995) | `af0595773ca559c3ee942aa56aaba12407494fec7bdfc7c379298211695a0ef1` | 168 169 B, build id `9081fc3249f6ddad069e34fa7b45680122f13e19` (`.5`: `702deecd…10b7`); two builds identical; dynamic imports as in `.5` |
| `x86_64-unix/ntdll.prx` | `56b8caae6f2f3e49971901ba70cb8681e3c4d3976e7342aceb367a2000b8b6cf` | 725 090 B (`.5`: `a98e34f5…6d4c`) — sink: type 4, buttons 3–4 |
| `x86_64-unix/win32u.prx` (**new in the package**) | `54e8394cac3662c3c261927e20b03ea879020cda478998c5e8cc114c7e03bb99` | 2 448 786 B (release: `bea94442…72fb`, 2 448 674 B), §3a |
| `x86_64-windows/xaudio2_7.dll` | `25d607945f1f627815ca7761b4021180d1a15bc7ea26faa8f82991976859ebf9` | 1 695 500 B (unstripped); the other `xaudio2_0`–`_9` x86_64/i386 — checksums in `UPSTREAM.json wine_ps5.modules_sha256` |
| `i386-windows/xaudio2_7.dll` | `638c503bbb6ae6f033075ec79c7bce8090d6aaac735d8056d44c0ee49692ed36` | 1 413 384 B |
| other Wine modules (`xinput1_3`, `ntdll.dll`, `dnsapi`, `wow64win`, media) | as in `.5` | byte for byte |
| package `ps5steam-runtime-0.2.0-ps5steam.6.zip` | `8c44479e279084bbef6e3c895c84dfa7e2c25818c57ac6ddfa8743de1a560daf` | 2 346 files, zip 243 116 747 B (628 089 306 B unpacked); manifest `a7c47eda017b936e5c590882df0f3cf626a9ca51595fb88478e99dc620a71118`; two builds identical |
| template `ps5steam-template-0.2.0-ps5steam.6.zip` | `522c89b74a04d8072bb165af571ef74e26c7e9e9e2c50ec5f1860401952d013c` | 1 918 files (the same as `.5`, new version), 131 080 641 B; two builds identical |
| lock `UPSTREAM-0.2.0-ps5steam.6.json` (in the package folder) | `c3eacbc344cc47e371b84639081d85b51eaaf852da74cc8ceb14b4d8d118cf3a` | for a rollback from `.7` |
| `mouseprobe.exe` (test program) | `d557d85972c4850965c5c3a35c13bfb7d74266c7c7b172b5a0582f728e89f961` | 119 296 B, `.toolchain/runtime/probes-0.2.0-ps5steam.6/` (`scripts/ds5probe/mouseprobe.c`, the same MinGW image as `ds5probe`; `ds5probe.exe` beside it — byte for byte as before) |

Rebuilt 2026-10-30 (screenshot blocking by default, new 0024): only `eboot.bin`, patch 0024's source and the manifest
changed; the Wine modules (a second `wine-ps5` build with the final series: the same 34 checksums) and the template
(`522c89b7…013c`) are unchanged. The earlier package checksums (`3fb9801d…393f`, `eboot.bin` `87939ccf…a458`) are
superseded, never deployed.

Manifest capabilities: `return, exit, stick_keys, dualsense, library128, vkd3d, deadzone, media, dotnet, ds_extras,
ds_summary, input_switch, mouse_wheel`. Artifacts: `.toolchain/runtime/package/0.2.0-ps5steam.6/` (`package.json`,
`SHA256SUMS`, `ps5steam-runtime.json`, `UPSTREAM-0.2.0-ps5steam.6.json`), `.toolchain/runtime/template-build/`.
The `.5` package (`0d9b215c…942d`), `.5` template (`6dfdf7f2…3b55`) and `.5` lock — **untouched**.

Build order (logs in the work tree's `logs/runtime06/`): `verify` → `title` → `wine-ps5` (~11 min) → `title` (second,
same checksum) → `wine-ps5` (second, the same 34 modules) → `template-overlay` (2×) → `package` (2×).

### 3a. `win32u.prx` — shipped for the first time
The control `win32u.prx` (v0.2.0, 88 patches, this environment) differs from the release's in 1 198 B at the same size —
so far the reason not to ship it. Tonight's analysis: every code difference lies in **two FreeType functions,
`freetype_load_font` and `AddFontToList`** (`dlls/win32u/freetype.c`), and is a code-generation difference (instruction
order/registers, the same logic — compared in a disassembler), plus header/checksums. No `.5` patch touches win32u, so
the `.5` build's `win32u.prx` = the control one. `.6` adds only 0921: comparing the symbol tables of `win32u.shared.elf`
(control vs `.6`, 2 996 functions), the only function of another size is `ps5_ProcessEvents` (1 445 → 1 541 B; plus the
static `wine_dbg_log`/`wine_dbg_sprintf` copies of the same unit). Risk: fonts (the two FreeType functions) — trial R4 (§6).

### 3b. The XAudio2 modules
`xaudio2_0`–`xaudio2_9` from the build (`build_wine_ps5.sh`, MinGW of the `ps5steam-runtime-wineps5:2` image, which builds
the other PE modules as the release's but for the link stamp), unstripped (as `dnsapi`/`ntdll` — symbols help at the next
crash). Loaded from `win/wine/lib/wine/<arch>-windows/` like `xinput1_3.dll` (the builtin from the library folder wins over
the prefix's copy — that is how the DualSense works since `.3`), so the prefix template does not change.

## 4. Host checks

- **Title** (`build-title.sh`, Docker): the fork's tests pass (`test_pw_game_profile` — bindings `mouse_x1/x2`,
  `mouse_wheel_*`, `mouse_wheel` refused; `test_pw_wine_display` — a wheel notch on press only, X2, the 64-bit `effects`
  mask and the 16-digit line, 0x05 and 0x25 apart; `test_pw_dualsense`, `test_native_contract.py`,
  `test_title_identity.py`). `eboot.bin` carries the §0 lines; dynamic imports identical to `.5` (a first version used
  `access()` — a new import, replaced with `stat()`). Second build: the same checksum.
- **Fork host tests on the Mac** (clang): `test_pw_hid` (buttons 3–4), `test_pw_hid_ps5` (wheel + tilt, raw bits, the
  `mouse buttons new=`/`mouse wheel=` lines, counts; 0024 with stubs: the `pw_capture_ps5_gate` decision — blocked by
  default, off by env `0` and by the file, env `1` wins over the file; no modules, both, Share refusing, Initialize refusing),
  `test_pw_wine_sink` (type 4 and buttons 3–4 accepted, wheel 0 / out of range / `code` 2 refused),
  `test_pw_wine_display`, `test_pw_game_profile`, `test_pw_dualsense`, `test_pw_pad_ps5` — OK.
- **Wine PS5** (`wine-ps5`): `wine ps5 patch series passed: 100 patch(es)`; dmem, DualSense, sink, display, pad tests
  pass; 0921 applies with `git apply` in the build and in the `host-effect` check (checker fix: patches without a
  `diff --git` header, e.g. 0670, are applied too — `docker/runtime/build-wine-ps5.sh`). Second build: the 34 shipped
  modules byte for byte. `host-effect`: 0921 only inside `WINE_PS5_USER_DRIVER`, 0922 changes FAudio for a host Wine too
  (the template needs no change — §3b).
- **Project tests**: `tests.test_runtime06` (lock, authors, 0922 = Wine's commit byte for byte by SHA-256, 0921, modules,
  contract lines, artifacts), `tests.test_runtime_build` 69/69 (incl. `Runtime04Artifacts` on the **`.6`** package and
  template with the console's code `src/runtime_prospero.c`: manifest, full file check, a prefix from `.6`, `.3`/`.4`
  prefixes refreshed), `tests.test_runtime05_pad` 10/10 (the `.5` artifacts against their own lock),
  `tests.test_runtime04_pad`, `tests.test_runtime_deploy`, `tests.test_ds5probe`, `tests.test_runtime_launch` 11/11 (new
  `test_runtime_06_effects_mask`), `tests.test_game_launch`, `tests.test_runtime_prospero` — results in the night's report.
- **Dry-run deployment** (no console): `runtime_deploy.py --dry-run` accepts the `.6` sources (2 358 + 1 919 entries,
  696.1 + 369.4 MB) and, with `--lock …/UPSTREAM-0.2.0-ps5steam.5.json`, the `.5` sources (2 354 + 1 919).
- `mouseprobe.exe`: MinGW `-Werror` build OK; `--selftest` under the template's host Wine **did not run** — the host Wine
  has no graphics driver (no window, as `ds5probe --window`: `window ok=0`).
- Not run: the full `make test` (gate), Wine on the host with a fake title side (the PS5 driver with 0921).

### 4b. GRIP crash analysis
GRIP's session logs (`session-5/6`) were not kept on the Mac — only the offsets in [GAME_COMPATIBILITY.md](GAME_COMPATIBILITY.md).
Disassembly of the release's `XAudio2_7.dll` (x86_64): `+0xF20D` `call *0x10(%rbx)` = `OnLoopEnd` (offset 0x10 of
`FAudioVoiceCallback`) after three `FAudio_PlatformUnlockMutex`; `+0xCF52` `movss %xmm0,(%rax,%rdx,2)` = the scalar loop of
`Convert_S16_To_F32_SSE2` (a store). Both are heap memory an overflowing resampler may have overwritten before.
A race in `FAudio_INTERNAL_DecodeBuffers` was also considered (`dst`/`buffer` computed before `start_buffer`, which drops
the locks around `OnBufferStart`) — real in the code but a weak fit (`XA2VoiceImpl` is not freed during play,
reallocations are rare); not patched (not upstream).
**Confidence: about 75 %** that 26.10 ends GRIP's crashes (the same pattern as #414/#422: mixer thread, a store past a
buffer after minutes, games modulating pitch); about 15 % that the cause is another (then: the log with the fault
address, briefly `[debug] winedebug = +xaudio2`).

## 5. Deployment (morning, only with the user's consent) and rollback

0. The app on the console closed, no game running; commands that reach the PS5 — `/usr/bin/python3`.
   `runtime_deploy` takes the version from the `third_party/prospero-win/UPSTREAM.json` of the tree it runs in — deploy
   `.6` from the tree after this branch is merged (or from `.local/night-2026-10-30/tree-rt`); the main tree before the
   merge deploys `.5`.
1. **Runtime `.6`**: `make deploy-runtime DEPLOY_ARGS=--dry-run`, then `PS5_HOST=$PS5_HOST make deploy-runtime`
   (default `--transport auto`: FTP 2121, and when it is off the 8888 file manager; to force it
   `PS5_HOST=$PS5_HOST make deploy-runtime TRANSPORT=http`). After comparing checksums only the changed files go:
   `eboot.bin`, `ntdll.prx`, `win32u.prx`, 20 × `xaudio2_*.dll`, the manifest, patch sources; the `.6` template is a new
   folder (~369 MB, the same content as `.5`).
2. **App** (optional, the `effects` parser): a build of this branch after the final gate. Without it `.6` works, only
   `runtime.stage 859` disappears (summary line not recognised).
3. The first game after the deployment refreshes the prefix's `drive_c/windows` from the `.6` template (the same files as `.5`).
   From `.6` on the console's screenshots and video recording are **blocked in games by default** (0024); to record — an
   empty file `/data/prospero-win/capture-on` (8888 file manager / FTP) or `[debug] env = PW_CAPTURE_OFF=0` in the game's profile.
4. `mouseprobe.exe` (M trials): copy `.toolchain/runtime/probes-0.2.0-ps5steam.6/mouseprobe.exe` as a local game (like
   `ds5probe.exe`, research/DS5PROBE.md).

**Rollback to `.5`** (regression in game start, mouse, fonts, sound):
1. App closed; `/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock
   .toolchain/runtime/package/0.2.0-ps5steam.5/UPSTREAM-0.2.0-ps5steam.5.json` (first with `--dry-run`). It restores
   `eboot.bin`, `ntdll.prx`, `win32u.prx` and `xaudio2_*.dll` from the release/`.5` and the `.5` template.
2. The app stays (it writes nothing `.5` does not know). Profiles with a hand-written `mouse_x1`/`mouse_wheel_*` — remove
   those lines (a `.5` parser refuses the profile). `[debug] env = PW_…` is harmless for `.5`.
3. The `/data/prospero-win/capture-on`/`capture-off` files mean nothing to `.5` (they may stay). On `.5` the screenshots on Create are back.
4. A `PROGRESS.md` entry.

Copies of the `.5` build (package inputs): `.toolchain/runtime/archive/0.2.0-ps5steam.5-build/` (title, `wine-ps5/patched`);
the `.5` package, template and lock unchanged in `.toolchain/runtime/package/0.2.0-ps5steam.5/` and `template-build/`.

## 6. PS5 trials (one question = one check)

Regression
- R1. Does a game in Xbox mode (e.g. Trine 2) start and play as on `.5`?
- R2. Does art of rally (`dualsense` mode) start and work as on `.5`?
- R3. Does Options + Create for 1 s still close the game and return to the app?
- R4. Does text in a game with Windows fonts (e.g. Brothers' menu / a GDI game) look as on `.5` (new `win32u.prx`)?
- R5. Is the session log free of `pw_wine_dl: cannot open` for `win32u`/`xaudio2_*`?

Mouse (physical USB mouse; `mouseprobe.exe` or a game that scrolls with the wheel, e.g. a strategy game / a menu with a list)
- M1. `mouseprobe.exe` (its labels are Polish, as `ds5probe`'s): does turning the wheel up give `WM_MOUSEWHEEL` in the “Window messages” („Komunikaty okna”) column
 with a growing sum (+120 a notch)?
- M2. Does pressing the wheel show “middle (wheel): PRESSED” („środkowy (kółko): WCIŚNIĘTY” — the label as shown)? (if not — the `hid mouse buttons new=…` log line)
- M3. Do the side buttons give X1/X2 (if the mouse has them)?
- M4. Do the "Raw input" and "DirectInput 8" columns count the wheel and buttons too?
- M5. Does the horizontal wheel (tilting the wheel, if the mouse has it) give `WM_MOUSEHWHEEL`?
- M6. In a game: does the wheel scroll/zoom as the game does on a PC (the right direction)? If reversed — `[debug] env = PW_MOUSE_WHEEL_INVERT=1` and again.
- M7. Does the session log have `PW_WINE64 hid mouse summary wheel=<n> … buttons_seen=…` after leaving?

Sound (GRIP)
- A1. Does GRIP play > 10 min (better 15) without a crash?
- A2. Do the engine sound and music play as on `.5` (no crackles/drop-outs)?
- A3. If GRIP crashes: does the log have `Unhandled page fault` in `xaudio2_7`? (note the address and line, fetch the log)

DualSense (`ds_summary`)
- D1. God of War (`dualsense` mode): after leaving, does the log have `dualsense summary … effects=0x<16 digits>`?
- D2. Does the app (with the new parser) emit `runtime.stage 859` as on `.5`?

Create → screenshots and recording (0024, blocked by default; no `capture-on` file, no `PW_CAPTURE_OFF` in the profile)
- Z1. Does the game start normally, and does the log have `PW_WINE64 capture off … gate=default` — with which `init=`, `prohibit=`, `disable=`, `active=`?
- Z2. In the game: does Create (short, then Create + △ / Options + Create) **not** save a screenshot? What shows (nothing, a "can't capture" notice, the Create menu)?
- Z3. In the game: is saving a video clip (recording from now) from the Create menu **not** possible?
- Z4. In the game: is saving the recent gameplay from the Create menu **not** possible?
- Z5. With the file `/data/prospero-win/capture-on` (or `[debug] env = PW_CAPTURE_OFF=0`): does the log have `capture unchanged gate=file` (`env`), and does Create save a screenshot again?
- Z6. After leaving the game (Options + Create): does the log have `capture on permit=… enable=…`, and does Create in the system (outside games) take screenshots again?

## 7. Open issues

- ~~The wheel's direction~~ and ~~the middle button~~ — **confirmed 2026-11-02** (runtime `.13`, Fahrenheit: Indigo Prophecy): scrolling
  with the wheel in the game works in the right direction, pressing the wheel works as the middle button; log
  `hid mouse summary wheel=9 tilt=0 middle=2 side=0 buttons_seen=0x7` (M2, M6, M7).
- The app's "Controls" editor does not offer `mouse_x1/x2` or `mouse_wheel_*` yet (the `mouse_wheel` gate is ready).
- XACT/X3DAudio/XAPOFX still FAudio 26.09 (no reports); the `DecodeBuffers` race not patched (§4b).
- Screenshots: the default blocking works only if the system accepts the calls from a fake-signed title (unknown until trials Z1–Z4); the Create press still reaches the system (a notice is possible). The user's decision: the Create combinations stay (research/CREATE_SCREENSHOT.md §5).
- `mouseprobe.exe` not run under the host Wine (the template's host Wine has no graphics driver — as for `ds5probe`).
