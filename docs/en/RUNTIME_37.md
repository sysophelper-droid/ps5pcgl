# Runtime `0.2.0-ps5pcgl.37` — a performance overlay for every API and a frame limit

[Polska wersja](../RUNTIME_37.md)

Date: 2026-12-13 (T4), completed 2026-12-14 (T5). Previous release: [RUNTIME_36.md](RUNTIME_36.md). The title (`eboot.bin`,
the in-title host `pw.bin`), `libvulkan.prx` (RADV with a new patch + the overlay's corners, a bounded cursor lock and the
flips' stop at exit in `wine/ps5/pw_vulkan_radv.c`) and `ntdll.prx` (a new export `pw_wine_set_present_pace`: the GDI limit's
wait before the sink's lock, `wine/ps5/pw_wine_sink.c`; Wine patch **1260** on request, §6) change; `pw_child.elf`, DXVK,
VKD3D-Proton and the prefix content are unchanged (`.36`'s template under the new version). New capability **`hud`** (bit 7).
The player's feature: [PERF_OVERLAY.md](PERF_OVERLAY.md). T5 added the in-game menu on the cursor (§7), the fixes after the T4
verification (§8), the in-title package, the release with the template as its own asset and the pin (§9), and after the review the fixes of §10. The first
release with the public `ps5pcgl` names: until 2026-12-14 (unpublished) it was called `0.2.0-ps5steam.37`; the same files under the
new name — §11, [REBRAND.md](REBRAND.md). Older rows of the tables in §4 and §10 describe runs under the old name. Acceptance and
console trials: private verification notes (not published).

| Patch | What |
| --- | --- |
| fork **0107** | the performance overlay on VideoOut cursor 1 for every API (`[hud]`), the frame limit (`[display] fps_limit`: `PW_FPS_LIMIT` for RADV, GDI frames in ntdll's `pw_wine_present` before the sink's lock), the corners of `pw_videoout_overlay` (its cursor lock within ~50 ms), the cursor on the title's output, the exit drain stopping RADV's flips, the module `native/pw_perf_hud.c` with a host test |
| fork **0108** | Wine patch **1260**: the address space a game is told of ends where the title can map — only with `PW_PS5_VIRTUAL_LIMIT=1` (§6) |
| fork **0109** | a failed overlay hide for a web address is retried; the full-frame QR picture never under the overlay (§8) |
| fork **0110** | the in-game menu on VideoOut's cursor for VKD3D-Proton, Zink and GDI (§7) |
| RADV **0016** | the flip thread holds a swapchain to `PW_FPS_LIMIT` flips a second — every Nth vblank where the rate divides the refresh, otherwise by the clock (`wsi_common_videoout_limit.h`); `wsi_videoout_stop_flips` for the exit drain |

## 0. App ↔ runtime contract

Capability `hud` (bit 7, in `docker/runtime/runtime_manifest.py` since `.4`, never declared until now) covers **both** new keys;
the 32-bit mask has no free bits left, so the frame limit has none of its own. The app writes them only for a runtime with `hud`
(the `.36` parser refuses an unknown key and an unknown section, the profile would not start).

| Key | Values | Default | Meaning |
| --- | --- | --- | --- |
| `[display] fps_limit` | `1`–`240`, `off`, `0` | no limit | the title sets `PW_FPS_LIMIT=<n>` unless a `[debug] env` line did; GDI: the game's thread waits in `pw_wine_present` before the sink's lock |
| `[hud] show` | `on`/`off` (`true`/`false`, `1`/`0`) | `off` | the performance overlay on VideoOut cursor 1 |
| `[hud] corner` | `top_left`, `top_right`, `bottom_left`, `bottom_right` | `top_left` | the corner of the game's picture (a margin of 1/24 of its height) |
| `[hud] size` | `1`, `2` | `2` | `2` = the display's 2× magnification (128×128) |

Each key once, the `[hud]` section once (otherwise the profile is refused). The app (`src/game_launch.c`): "Performance overlay:
On" → `[hud] show = on` with Settings' corner and size and `show_fps = false`; "Extended" → DXVK's HUD for DXVK, `[hud]` for other
APIs; the profile's or Settings' "Frame limit" → `fps_limit` (40 only with `refresh = 120`, otherwise no line and
`fps_limit_dropped`). Launch report: `overlay` = 3 (the cursor overlay), `fps_limit` (the number written).

Title logs (codes and numbers only): `PW_WINE64 fps_limit=<n> from=profile|env`, `PW_WINE64 hud show=1 corner=<0-3> size=<1|2>
cpus=<n> cpu_temp=<0|1> soc_temp=<0|1>`, `PW_WINE64 hud draw on=vulkan|title rc=<n>` and `PW_WINE64 hud hide for=url rc=<n>`
(at most 6 together), at the end `PW_WINE64 hud summary show= draws= failed= cpus= cpu_temp= soc_temp= hide= gdi_limit=
gdi_paced= gdi_waited= gdi_late=` (`-1`: the counts not read within ~50 ms). RADV: `wsi/videoout: frames limited to <n> a second:
a flip every <N> vblanks` or `… by the clock`; at exit `wsi/videoout: the title is leaving: flips are no longer submitted` (once).

**Rollback** to `.36`: app 1.4.2 works (without `hud` it writes no new key — "Frame limit" disappears from Runtime options, the
overlay falls back to DXVK's counter). App rollback to 1.4.1 ("Restore"): the profile record and `ui-prefs.bin` stay in versions
1.4.1 reads; the limit and the overlay are in files beside them (`<stem>.x.bin`, `ui-perf.bin`) that 1.4.1 never opens
([PERF_OVERLAY.md](PERF_OVERLAY.md) §6).

## 1. Why

The app's frame counter was DXVK's HUD — Direct3D 8–11 only. Games on VKD3D-Proton (Direct3D 12), Zink (OpenGL) and GDI had
nothing, and a frame limit was possible only through DXVK's `dxgi.maxFrameRate` in a `[debug] env` line. VideoOut cursor 1
(research `docs/research/INGAME_OVERLAY.md` §1.3 variant A, like PC5's HUD) is composed by the display over any picture, and
RADV's flip thread is the one place every Vulkan frame passes.

## 2. Behaviour

- Overlay: seven lines (FPS, MS, CPU, GPU, MEM, TCPU, TSOC), once a second; sources and the "—" cases in
  [PERF_OVERLAY.md](PERF_OVERLAY.md) §2. A web address's QR code (`[url]`) has the cursor first.
- The limit in RADV (`wsi_common_videoout_limit.h`): 30 at 59.94 Hz every 2nd vblank; 30/40/60 at 119.88 Hz every 4th/3rd/2nd;
  40 at 59.94 Hz by the clock every 25 ms; a rate at or above the refresh limits nothing. The thread sleeps until half a period
  before the right vblank, waits for it and only then submits the flip (without holding the lock). The first flip waits for a
  vblank too (the phase is known from the start); a late frame (after its vblank) goes at once, and the next one counts from the
  vblank this one will show on (the phase of the last vblank waited for) — N vblanks apart from the first frames and after a
  stall. Sleeps in 2 ms slices. CPU frames (`wsi_videoout_show_tiled`) are not limited.
- Leaving: `pw_videoout_quiesce` calls `wsi_videoout_stop_flips` on every poll — from the first call the flip thread submits no
  flip (it drops the present), and while it holds a present between the fence and the submit the answer is "pending". The
  "Closing" hang of a flip submitted after the drain has no window left, also with a 1 fps limit.
- GDI: `pw_frame_limit_wait` — a cadence of 1/fps s, lateness shorter than an interval keeps it, a longer pause starts it again;
  it waits in ntdll's `pw_wine_present` before the sink's lock (the `pw_wine_set_present_pace` callback), so the title's input and
  pad never stall. An older `ntdll.prx` without the export: GDI without a limit (`gdi_paced=0`).

## 3. Tests

Single run (no reproducibility comparison), 2026-12-13:

| Test | Result |
| --- | --- |
| `tests.test_runtime37` (lock, patches, the limit header and `pw_perf_hud.c` compiled from the patches with ASan/UBSan, docs) | see the verification notes (not published) |
| fork host tests `test_pw_perf_hud`, `test_pw_game_profile`, `test_pw_overlay`, `test_pw_url`, `test_pw_wine_sink` (with `test_present_pace`), `test_pw_videoout_quiesce` (clang-18 in the Wine image; in the title and Wine builds) | OK |
| `tests.test_runtime_prospero` (render of `[hud]`/`fps_limit`, the fork's parser takes them, the pinned one refuses) | see verification |
| T5, 2026-12-14: `test_runtime*` (693; after the lock fix `test_runtime3*` 71 OK), `tests.test_runtime37` 22 OK (with the from-scratch test), `test_game_launch` + `test_game_fixes` + `test_app_paths` 153 OK, app tests 263 + 71 OK, fork host tests `test_pw_overlay`, `test_pw_perf_hud`, `test_pw_url`, `test_pw_wine_vm` (ASan/UBSan) | OK |

## 4. Builds

Each step once — single run (no reproducibility comparison). The T4 rows (2026-12-13) were superseded by T5's runs (2026-12-14) below.

| Step | Command | Result |
| --- | --- | --- |
| title | `python3 scripts/runtime_build.py title` | `eboot.bin` `d293d35431b4eb02657749ac1b86f71bc933d75b060a006b91e9f13c65cbfb3e`, build id `7ce1b915e8708e380f8cde3a5939610420418fdf` (106 patches); `pw_child.elf` unchanged (`d9f18517…`) |
| in-title host | `python3 scripts/runtime_build.py title --in-title` | `pw.bin` `ac2f89a14fc6dfcb8ad8c556bd5c341c88ff116a5f20bdff7dafc444750bb2ce` |
| RADV | `python3 scripts/runtime_build.py radv --jobs 4` | revision `6de06ab30df6fe9a973f1943daf5026877baac7c` (16 patches), archive `3650956fa6eafbed63ad64793b54970859ed7d33334a2d82d2f1b391b3320802` — written to the lock (`wine_ps5.radv`) |
| Wine modules + `libvulkan.prx` | `python3 scripts/runtime_build.py wine-ps5 --jobs 6` | three modules change: `libvulkan.prx` `405f955cb9c326457926caae400eb9fbdf32802fafcc6274096bdbfaad9a440b` (24,724,556 B; was `7df928f1…`), `ntdll.prx` `aeb19007a24b337537bf17e3670ffcbf2ee127c4b12e558324d1bc038cc2bf6f` (879,106 B; was `024444ef…`), `ntdll.prx.elf` `7a5da9d06fdbb094c6ef13342592deb3cf55fe72f92f62408b87350b437cd668` (1,003,180 B; was `5398321…`) — the old ones in the lock under `previous_modules_sha256["0.2.0-ps5steam.36"]`; the other 155 modules as in `.36` |
| T5: RADV | `python3 scripts/runtime_build.py radv --jobs 4` | revision `970a04786009dc7dc786d9adcab5b0561d905ed3` (16 patches, 0016 fixed), archive `93decb3216ef97a6a9be36f51fcd2ef5a487b70754bd1286279a21e18449486b` |
| T5: Wine modules | `python3 scripts/runtime_build.py wine-ps5 --jobs 6` (full rebuild, series of 278 patches `cf39b5a3…`, ~50 min) | `ntdll.prx` `e93c3eed7c61199c5848ffa528860dc83e68d4c1ab6c663929bde04c42f66e29` (880,066 B), `ntdll.prx.elf` `c15438fffb59c6db65949cd2de004a8ae81e56ca062e97bbf6c72afe67f78554` (1,003,228 B), `libvulkan.prx` `cfad37ce5d4403ab1d1ca298b2289fdf3f0b18fdbaf00bb7437a48506780a4f5` (24,724,572 B); the other 155 and every PE module as in `.36` |
| T5: in-title host | `python3 scripts/runtime_build.py title --in-title` | `pw.bin` `b905f39afaa42ea7374ac63833de61d16d899a1846ff1ae25468320efdcf646f` |
| T5: title | `python3 scripts/runtime_build.py title` | `eboot.bin` `92e6c9b1589f9176a772034dc7d940d5d3593fc0f8b8f6c31d157709c691a936`, build id `8c7c1b5700428c73e3f75a98a8ab4a5db917a71c` (109 patches); `pw_child.elf` unchanged (`d9f18517…`) |
| T5: template | `python3 scripts/runtime_build.py template-overlay` | `ps5steam-template-0.2.0-ps5steam.37.zip` `bb84afe716cae6507e1840e67b8962c5b393954b1cf5848123b7f83c78ed5307` (1932 files, `.36`'s content) |
| T5: in-title package | `python3 scripts/runtime_build.py package --in-title` | `ps5pcgl-runtime-0.2.0-ps5steam.37.zip` `84edcac5e35868af87e5a424261093f6c6a9125564e7f34a12086bdfa71c54c5` (2480 files) |
| T5: pin | `python3 scripts/runtime_build.py pin --derivation … --changed …` | lock: `eboot.bin`, build id, `pw_child.elf`, template, `checks.runtime_0.2.0-ps5steam.37`; lock copy `.toolchain/runtime/package/0.2.0-ps5steam.37-in-title/UPSTREAM-0.2.0-ps5steam.37.json` |
| T5: GitHub release | `python3 scripts/runtime_build.py publish` | §9 |

`.36` pins for the way back (in the lock under `previous`): `eboot.bin` `feea025702ec7f5e26d851fa09b0c1d96935dbb556b771778ba6aaa4080b1b0e`,
RADV `previous["0.2.0-ps5steam.36"]`: revision `4c20a72f082a48d82351f227ae9f3a0c2a094ca1`, archive
`546a024309ca241e2dab727b6a8f38dc688c346099fda5696c5ba75a39edac54` (15 patches).

## 5. Console trial and rollback

Trials: the verification notes (not published), §2. Rolling back to `.36` means the app **1.4.2 / `afcae2269c66`** with its host,
not the runtime alone: 1.4.3 pins `.37` (`PS5PCGL_PRIVATE_RUNTIME_VERSION`, `RUNTIME_PIN_*`) and launches the `.37`
`/app0/pw.bin` (`2c256dbe…`); the `.36` host (`pw.bin` `9a62f403c701…`) comes with the app 1.4.2.

1. Restore 1.4.2 from the copy `dist/known-good/afcae2269c66/` (make it before deploying 1.4.3; skill `app-change`, "Rollback"):
   the files of `package/` to `/data/homebrew/PPSA99587/` (with the `.36` `pw.bin`), then the copy to `.toolchain/deployed/PPSA99587/`.
2. The `.36` runtime stays on the console (`pw-0.2.0-ps5steam.36`, `runtime/template/0.2.0-ps5steam.36`; fetching `.37` does not
   touch them). Only when its files must be uploaded again - always with `--in-title` (package `package/0.2.0-ps5steam.36-in-title`;
   the script also copies its `pw.bin` to `/data/homebrew/PPSA99587/pw.bin`, the same host as 1.4.2, so never with the app
   1.4.3):

```sh
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --in-title --lock .toolchain/runtime/package/0.2.0-ps5steam.36-in-title/UPSTREAM-0.2.0-ps5steam.36.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --in-title --lock .toolchain/runtime/package/0.2.0-ps5steam.36-in-title/UPSTREAM-0.2.0-ps5steam.36.json
```

3. Check: Settings show the runtime `0.2.0-ps5steam.36` as ready; launch one game (start, play, back to the launcher) and read
   `session-N.log`.

## 6. Wine 1260 on request and the Death Stranding rule (T5, fork 0108)

Fork **0108** carries Wine patch **1260** (`dlls/ntdll/unix/virtual.c`, `system.c`, `unix_private.h`, all under `__PROSPERO__`)
and the helper `wine/ps5/memory/pw_wine_vm.h` (`PW_WINE_VM_KERNEL_TOP`, `pw_wine_vm_reported_limit`,
`pw_wine_vm_reported_region`) with the host test `reported_space()`. Only the Unix side changes (`ntdll.prx`, `ntdll.prx.elf`);
PE modules are unchanged. Diagnosis, review and risks: `.local/night/142/t6/NOTES.md` (not published).

- **Off by default.** `PW_PS5_VIRTUAL_LIMIT=1` (exactly "1") lowers the report: `HighestUserAddress` /
  `lpMaximumApplicationAddress` = `0xfbffffffff`, `GlobalMemoryStatusEx.ullTotalVirtual` ≈ 1008 GiB, a free region in
  `VirtualQuery` ends at `0xfc00000000`, and the GPU driver's region `0x4000000000–0x8000000000` (while 1094 is active) shows as
  `MEM_RESERVE`. Without the variable the report is `.36`'s, byte for byte; the only difference is one log line when a fixed
  reservation beyond the title's space is refused (`wine-ps5: a fixed reservation of … lies beyond the title's address space …`).
- **Known limitation (documented, not fixed):** `NtQueryVirtualMemory(MemoryRegionInformation)` still describes views only — for
  the GPU region with the variable on it disagrees with `VirtualQuery` (`MemoryBasicInformation`), which shows it as reserved. No
  known game reads it; a fix would need a `get_memory_region_info` change and a new review.
- **App (1.4.3):** a game recipe in `src/game_launch.c` for the start file `DeathStranding.exe` (confirmed in the Epic log) adds
  the env line `PW_PS5_VIRTUAL_LIMIT=1` (bit `RECIPE_ENV` 512 in `runtime.stage 894`) unless the profile names
  `PW_PS5_VIRTUAL_LIMIT` itself (e.g. `=0` turns it off). The generic `ds.exe` (Steam) is not matched. An older runtime ignores
  the variable. [GAME_PROFILES.md](GAME_PROFILES.md) 2f.

## 7. The in-game menu on VideoOut's cursor (T5, fork 0110)

The Options + Create menu was drawn by DXVK's HUD only (Direct3D 8–11); for VKD3D-Proton (Direct3D 12), Zink (OpenGL) and GDI a
short press did nothing. Now, when DXVK's HUD does not read the menu (no reads for 2 s), the title shows it on VideoOut's cursor
like the performance overlay: `libvulkan.prx`'s `pw_videoout_overlay` (place centre, 2× magnification → 128×128) with a
swapchain, and the title's output for a GDI game (`pw_videoout_ps5_overlay`, centre of 1920×1080). The same state machine
(`native/pw_overlay.c`: pages, actions: exit game, statistics, controller mode, mouse, on-screen keyboard; the game gets no pad
while the menu is open); the new `pw_overlay_cursor` gives 7 lines of 10 characters (short English words, capitals only:
`EXIT GAME`, `STATS`, `PAD:XINPUT`, `MOUSE:ON`, `KEYBOARD`, `CLOSE`; keyboard: the typed text, 4 key rows, `^ SP BK EN`), and
`pw_perf_hud_text` draws them in the 5×7 font with a mark band (new glyphs `, _ * ^`). The picture is drawn only when the lines
change; a failed show/hide (bounded cursor lock) is retried every 250 ms. A web address's QR code has priority (the menu waits),
the performance overlay steps aside while the menu is open and comes back after it closes. Log: `PW_WINE64 overlay cursor rc=`
(failure), at the end `overlay summary … cursor_shows= cursor_failed= cursor_hide=`. The profile's words (`text_*`) stay for
DXVK's HUD.

**Not done (A.2):** a Polish layout and Unicode characters on the on-screen keyboard — needs a new input type in the sink
(`PW_WINE_INPUT_CHAR`), a Wine patch in the `win32u` driver (`KEYEVENTF_UNICODE`) and glyphs (DXVK's HUD has ASCII only); moved on —
done in `.38` ([RUNTIME_38.md](RUNTIME_38.md) §1).

## 8. Fixes after the T4 verification (fork 0109, RADV 0016)

- **RADV 0016 — the interval after a stall with a wake-up delay.** The vblank phase is now taken 1/8 of a period before the
  vblank wait returned: a late flip submitted right after a real vblank (e.g. 10 µs) but before the wait would have returned
  (30 µs) counts from that vblank — before, it counted from the previous one and the next flip came a vblank early (one vblank
  apart at 30 fps). The wake-up delay must stay under 1/8 of a period (1 ms at 119.88 Hz); a flip in the last 1/8 before a
  vblank counts from it (the next one at worst a vblank later, never earlier). Simulation in `tests.test_runtime37`: for four
  (fps, Hz) pairs and 69 landing points in a period no interval is shorter than N vblanks (the old version fails).
- **Fork 0109 — a failed HUD hide for a web address.** It no longer clears `hud_where`: the hide is retried every 250 ms until it
  succeeds (log `hud hide for=url again rc=`), the full-frame QR picture waits while the HUD is on the Vulkan cursor, and a QR
  code on the cursor (the same cursor) replaces the HUD. At the end `hud summary … hide_failed=`.

## 9. The GitHub release with the template and the app's pin (T5)

`runtime_build.py publish` → `dist/release/runtime-0.2.0-ps5pcgl.37/` (not uploaded; the integrator uploads it). Since the
1.4.2 hotfix (issue #1) the prefix template is a release asset of its own. Values after the rename (§11):

| File | Size | SHA-256 |
| --- | --- | --- |
| `ps5pcgl-runtime-0.2.0-ps5pcgl.37.zip` (without `pw.bin`; 2491 entries, 2479 files) | 374,064,715 B | `bf88a39f0f2602fb521b897473a2200904f93b1bb81e2d31ae38f33ec4f04ccd` |
| `ps5pcgl-template-0.2.0-ps5pcgl.37.zip` (1933 entries, 1932 files + `template.json`) | 136,932,447 B | `1f0c53d37a5ab0ed37bdc20ba88a58565c3ee4a0c34b2b6e758eb1444a061bbd` |
| `ps5pcgl-runtime.json` (manifest) | — | `6700ac59a97dccd6c00de74dce4abb880a135f7e668bc4e51d15dfdf29a26ba2` |
| the template's `template.json` | — | `45e74d2e9b1eef8d203493be9831685a00dd48095c9588a2493b86ee1dac3962` |
| `pw.bin` (for the app's zip) | — | `2c256dbee1a4eae17932082f0c06842a3f4017755ac73b61bff1a9da7018571f` |
| `SOURCES.txt` | — | `e19557004b885f8a4af93184ba67bd7d4d35d06ab814fac35a15bdd3e7cf1054` |
| `release.json` | — | `03537c973dfabd6b989e5c060a0e59dac8afa6a03b83aca428f9edc2e1b6df56` |

App 1.4.3: `src/runtime_pin_data.h` (generated by `publish`: zip, manifest, gbe, entry counts, template — name, size, SHA-256,
`template.json` SHA-256, entries, files, unpacked size) and `PS5PCGL_PRIVATE_RUNTIME_VERSION` in `src/runtime_prospero.h` =
`0.2.0-ps5pcgl.37`. **Before app 1.4.3 is released, the GitHub release `runtime-0.2.0-ps5pcgl.37` must be published with both
assets** (otherwise "Download runtime" gets a 404). From-scratch test
(`tests.test_runtime37.Runtime37Package.test_from_scratch_on_the_host`): empty data folder → `runtime_fetch` downloads the real
runtime and template zips from a local fake GitHub → FULL check OK → a game's prefix prepared from the installed template.

## 10. Fixes after the review (T5, 2026-12-14)

| Review finding | Fix |
| --- | --- |
| the cursor menu takes the pad before it is visible; Cross acts on a selection not shown (high) | `native/pw_overlay.c` (fork 0110): `pw_overlay_cursor_path` — when the menu shows only as the cursor's picture it opens on `CLOSE` (not `EXIT GAME`) and until the first successful draw (`pw_overlay_cursor_drawn`) the pad stays with the game and nothing is acted on; Cross/Square/Triangle/R1 act only on the selection of the last successful draw and never together with a move; 4 failed draws in a row (~1 s) or no way to show it close the menu and give the pad back to the game (`pw_overlay_cursor_failed`); log `overlay closed by=draw|hidden|url`, summary `cursor_refused= cursor_closes=`; host test `test_cursor_path` |
| the cursor handoff to a web address (medium) | the cursor menu closes for the address and its picture leaves the cursor on both outputs (Vulkan and GDI): `menu_where` stays until a hide works (retried every 250 ms, `overlay cursor hide for=url rc=`) or the QR replaces the picture on the same cursor; the full-frame QR picture waits (`menu_where != 2`); while the old picture shows no press reaches the game |
| `pw_videoout_overlay` takes a refused `sceVideoOutCursorDisable` for success (medium) | `wine/ps5/pw_vulkan_radv.c` (fork 0109, `libvulkan.prx`): the disable's result is returned (`-2`), the `enabled` flag stays until it is confirmed or a new output opens (the handle is remembered); host test `tests/test_pw_videoout_overlay_hide.py` (the function cut out of the file, VideoOut with an injected refusal, then the retry) |
| "Automatic" does not turn the menu on outside DXVK (P2) | `src/game_launch.c`: `[overlay] menu = on` for "Automatic" also for VKD3D-Proton, Zink and GDI on runtimes with the `hud` capability (from `.37`, together with the cursor menu); "Off" and older runtimes unchanged; test `test_runtime_37_automatic_menu_for_every_api` |
| tests need artifacts and private notes (P1/P2) | `tests.test_runtime37`: the package and `dist/release` checks are skipped without the artifacts (`skipUnless`), the source checks always run; documents no longer link the private `*_VERIFICATION.md`, tests do not read them |
| an app release before the runtime assets are uploaded (high, process) | [RELEASE.md](RELEASE.md) "Runtime release", item 5: mandatory `python3 scripts/release_check_runtime_assets.py` (downloads both pinned assets from GitHub over HTTPS and compares size and SHA-256 with `src/runtime_pin_data.h`) before an app is published; nothing was uploaded |

Rebuilds (single run, each step once):

| Step | Result |
| --- | --- |
| `wine-ps5 --jobs 6` | only `libvulkan.prx` changes: `02f944ea3f03256ee04abae6961526c3964c89ad41315d3c660a2d238f3429ae` (24 724 636 B; T5 first run `cfad37ce…`) — written to the lock; `ntdll.prx`, `ntdll.prx.elf` and every other module as in the first run |
| `title --in-title` | `pw.bin` `b2d1cb9b0c9956d86bac20905d26cdb8ff69f8b99d13bfec730ec0c35c449968` |
| `title` | `eboot.bin` `c761c50171a3ce5a44e7036011d2fa03c5903c148e888b6c452689e8eb3056f1`, build id `443099582f02ae40610994ea469f7ef83cdd9c11` (109 patches) |
| `template-overlay` | not repeated: the `.37` template's content and zip unchanged (`bb84afe716cae6507e1840e67b8962c5b393954b1cf5848123b7f83c78ed5307`) |
| `package --in-title` | `ps5pcgl-runtime-0.2.0-ps5steam.37.zip` `071ce0bce0a0431740831dad0c420bd232fd4a617cf6346f91341676a64675a5` |
| `unpin` + `pin` | the `.37` pin moved to the new title; lock copy `.toolchain/runtime/package/0.2.0-ps5steam.37-in-title/UPSTREAM-0.2.0-ps5steam.37.json` |
| `publish` | runtime zip `4e0bdb33f76c0da99201355c47905958c1a7491bcfd1ec482f15eb13f19bca87` (374067768 B), template zip `eb5108878727a377a1eff91f7f3686ff519f5f3db4eb2fa8baa4ff066865a17b` (136936309 B), `release.json` `3010cc74a0519e97c36fa1b9147d64db53e202b08d9e6745a567019826627f3f`; `src/runtime_pin_data.h` regenerated |

Patches after the fixes: 0109 `cf8355c3b1d5960a643a9240b50fcc3f59419cb7148d7c3376c7a5a5281e0a0e`, 0110 `c6ed0a85b95609545f3433c01cf33a2ae83cb55c96b7323d9402c0ff50008dfe` (0108 unchanged). Table §4 describes T5's first run; the values of this
section apply (table §9 already after the fixes).

### 10.1 Second round of fixes (verification, 2026-12-14)

| Verification finding | Fix |
| --- | --- |
| the neutral-pad filter (0110) also ran with no address visible and zeroed the input before the live cursor menu read it — the menu could not be moved or closed (new regression) | `native/wine64_main.c` (fork 0110): neutral pad only when an address is visible **and** the closed menu's old picture is still on screen (`url_overlay.visible && menu_where`); otherwise the menu always reads the real pad (the menu block runs only with no address visible) |
| closing the QR ignored a refused hide (`-2`) and cleared `cursor_shown` — the QR could stay up with no retry | `native/wine64_main.c` (fork 0110): a refusal keeps `cursor_shown`, the hide is retried every 250 ms (`hide_retry`, log `url cursor hide rc=`, summary `hide_failed=`) until it works, the HUD's or the menu's picture takes that cursor, or the output closes |
| a failed Vulkan cursor **image** update was masked by a successful position update — confirmation against the old picture, a falsely successful QR replacement released `menu_where` | `wine/ps5/pw_vulkan_radv.c` (fork 0109, `libvulkan.prx`): a refused `sceVideoOutCursorEnable`/`SetImageAddress` gives `-3` whatever the position does; `shown` is written only after success (the same picture is sent again); in the title the "QR too large for the cursor" code changed from `-3` to `-10`, so the library's `-3` is no longer taken for shown, and a refused new HUD picture keeps `hud_where` (the old one is still up and still has to be hidden); host test `test_pw_videoout_overlay_hide.py` extended (image refused with a successful position, retry, refused first Enable) |
| a menu open on DXVK's HUD that moves to the cursor accepted Cross before its first cursor draw | `native/pw_overlay.c` (fork 0110): `pw_overlay_cursor_path` marks an open menu moving from the HUD to the cursor `unseen` — the pad stays with the game and nothing is acted on until the first successful draw; host test in `test_cursor_path` |
| the runtime asset check before an app release was manual | `scripts/native_app.py release` (stable and `--prerelease`) runs `scripts/release_check_runtime_assets.py` before the build and produces no zip unless it exits 0; `--skip-runtime-asset-check` for tests only ([RELEASE.md](RELEASE.md) item 5); tests in `tests.test_update.ReleaseZipTests` |
| the `.toolchain` link in the worktree | unchanged: untracked, the integrator leaves it out |

Second-round rebuilds (single run, each step once; they replace the values of the §9 and §10 tables above):

| Step | Result |
| --- | --- |
| `wine-ps5 --jobs 8` | only `libvulkan.prx` changes: `ce467d844d9c09f27c1e59991232030d6c7d17a64ae4bd060e03c6cfc629f846` (24724700 B; before `02f944ea…`) — written into the lock (`modules_sha256`, `modules_size`); the other modules match the lock |
| `unpin` + `title --in-title` | `pw.bin` `2c256dbee1a4eae17932082f0c06842a3f4017755ac73b61bff1a9da7018571f` |
| `title` | `eboot.bin` `54c606a8defa111ac006259ecef12dfeae6af5bca3a8e9df8b234f004c81c818`, build id `218102cfc339afbc62f5dfb80031c619e660f3f7` (109 patches), `pw_child.elf` unchanged `d9f18517…` |
| `template-overlay` | not rerun: template zip unchanged `bb84afe716cae6507e1840e67b8962c5b393954b1cf5848123b7f83c78ed5307` |
| `pin` | `.37` pinned to the new title; lock copy `.toolchain/runtime/package/0.2.0-ps5steam.37-in-title/UPSTREAM-0.2.0-ps5steam.37.json` |
| `package --in-title` | `ps5pcgl-runtime-0.2.0-ps5steam.37.zip` `d0454d5faf171f4ea42132f829d205439574461a0f544c82fb4178b14956e7e2` |
| `publish` | runtime zip `da53d293cb492dd09b891cdf814764e53be2b7dcd81034f1576d43209aadeb7c` (374069675 B), template zip `eb5108878727a377a1eff91f7f3686ff519f5f3db4eb2fa8baa4ff066865a17b` (136936309 B, unchanged), manifest `e8b0f97bf6ca6a7e6f7e243ceac8f9e7196231e1f34b41a8d7f538cb2c7d7d39`, `release.json` `1842ba2581496f2806d3c4505cd71b9c4bc29540af83e2236c8f884d0182a470`; `src/runtime_pin_data.h` regenerated |

Patches after round two: 0109 `6a8f111ca0182376a07388fb8c7d2f315c3f6a1eb90735e3464f593ca7ded3eb`, 0110
`ff37eec34641047720634d5d5ac7c14e85e5185e4fedbfede4866288f76b3ec9` (0108 unchanged). Nothing was uploaded.

## 11. Public `ps5pcgl` names (2026-12-14)

User decision 2026-12-14: from `.37` the runtime's public names say `ps5pcgl` ([REBRAND.md](REBRAND.md)). `.37` was never
published, so it is renamed itself; `0.2.0-ps5steam.36` and older stay as they were published.

| What | Was | Is |
| --- | --- | --- |
| version | `0.2.0-ps5steam.37` | `0.2.0-ps5pcgl.37` |
| release tag | `runtime-0.2.0-ps5steam.37` | `runtime-0.2.0-ps5pcgl.37` |
| assets | `ps5pcgl-runtime-0.2.0-ps5steam.37.zip`, `ps5pcgl-template-0.2.0-ps5steam.37.zip`, `ps5steam-runtime.json` | `ps5pcgl-runtime-0.2.0-ps5pcgl.37.zip`, `ps5pcgl-template-0.2.0-ps5pcgl.37.zip`, `ps5pcgl-runtime.json` |
| manifest in `pw-<version>/` | `ps5steam-runtime.json` | `ps5pcgl-runtime.json` |
| the build's template zip (`template-build`) | `ps5steam-template-0.2.0-ps5steam.37.zip`, root `ps5steam/` | `ps5pcgl-template-0.2.0-ps5pcgl.37.zip`, root `ps5pcgl/` |
| folders on the console | `pw-0.2.0-ps5steam.37`, `runtime/template/0.2.0-ps5steam.37` | `pw-0.2.0-ps5pcgl.37`, `runtime/template/0.2.0-ps5pcgl.37` (also `.kept-pw-…`, `.old-template-…`) |

The title and Wine contain neither the version nor the manifest's name (the title takes its folder from LoadExec's `runtime=`):
`eboot.bin`, `pw.bin`, `pw_child.elf` and the Wine modules are not rebuilt, the fork is unchanged. Runs (single run, each step once;
they replace the values of §10.1):

| Step | Result |
| --- | --- |
| `unpin --version 0.2.0-ps5pcgl.37` | the lock's version, `derivation_`/`files_` and `wine_ps5.checks.runtime_` under the new name; `previous` (`.36` and older) unchanged |
| `title`, `title --in-title` | not repeated: `eboot.bin` `54c606a8defa111ac006259ecef12dfeae6af5bca3a8e9df8b234f004c81c818`, build id `218102cfc339afbc62f5dfb80031c619e660f3f7`, `pw.bin` `2c256dbee1a4eae17932082f0c06842a3f4017755ac73b61bff1a9da7018571f` |
| `template-overlay` | `ps5pcgl-template-0.2.0-ps5pcgl.37.zip` `c819845ac1fcc016c90bb394e7c694072bb5facf84ab5e7d0dcab01303a23386` (1932 files, the same as in `bb84afe7…`; only `version` in `template.json` changes) |
| `pin` | `.37` pinned under the new name (the same title, the new template) |
| `package --in-title` | `ps5pcgl-runtime-0.2.0-ps5pcgl.37.zip` `d87860eb39f5528cf4e9af22ee047eacc0ed048f390f210b0fe01ef68a904108` (the same 2480 files, manifest `ps5pcgl-runtime.json`); lock copy `.toolchain/runtime/package/0.2.0-ps5pcgl.37-in-title/UPSTREAM-0.2.0-ps5pcgl.37.json` |
| `publish` | table in §9; `src/runtime_pin_data.h` regenerated |

The app reads both manifests (`RUNTIME_MANIFEST_NAME` `ps5pcgl-runtime.json`, then `RUNTIME_MANIFEST_OLD_NAME`
`ps5steam-runtime.json`: PPSA99995 with `.33`, copies `.kept-pw-0.2.0-ps5steam.36`) and touches only the folders of the pinned
version; `runtime_deploy.py` recognises the roots `ps5steam/`, `ps5pcgamelauncher/` and `ps5pcgl/`. Rollback to `.36`: §5 (the app
1.4.2 with the `.36` host, not the runtime alone). The old copies `dist/release/runtime-0.2.0-ps5steam.37` were removed (never uploaded).

Fixes after the review (2026-12-14): `runtime_check` counts a manifest only under the name of its version's family (private:
only the pinned one); with two (PPSA99995 after a standalone `.37` → `.33`) the one whose files are there with their sizes wins,
the newer first. After a verified upload of a standalone runtime `runtime_deploy.py` overwrites the other family's manifest in
PPSA99995 with a short retirement note (nothing deleted or renamed). The app's pin carries the manifest name
(`RUNTIME_PIN_MANIFEST`): a build pinned to `.36` fetches, checks and repairs with `ps5steam-runtime.json`. `unpin --version`
renames only an unpublished `0.2.0-ps5steam.N` with N ≥ 37 and refuses on any shipment evidence (`eboot.bin`, in-title `pw.bin`,
files of `pw-<version>/` in `deploy-state`, the release tag on `origin`). Pin, artefacts and §9 sums unchanged apart from the new
`RUNTIME_PIN_MANIFEST` line in `src/runtime_pin_data.h`.
