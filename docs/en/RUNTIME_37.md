# Runtime `0.2.0-ps5steam.37` — a performance overlay for every API and a frame limit

[Polska wersja](../RUNTIME_37.md)

Date: 2026-12-13. Previous release: [RUNTIME_36.md](RUNTIME_36.md). The title (`eboot.bin`, the in-title host `pw.bin`),
`libvulkan.prx` (RADV with a new patch + the overlay's corners, a bounded cursor lock and the flips' stop at exit in
`wine/ps5/pw_vulkan_radv.c`) and `ntdll.prx` (a new export `pw_wine_set_present_pace`: the GDI limit's wait before the sink's lock,
`wine/ps5/pw_wine_sink.c`) change; there is no Wine patch, `pw_child.elf`, DXVK, VKD3D-Proton and the prefix content are
unchanged. New capability **`hud`** (bit 7). The player's feature:
[PERF_OVERLAY.md](PERF_OVERLAY.md). The release is **not closed**: task T5 appends its patches here (fork 0115–0119, Wine
1250–1259); the pin (`runtime_build.py pin`) and the package are the integrator's, after T5.

| Patch | What |
| --- | --- |
| fork **0107** | the performance overlay on VideoOut cursor 1 for every API (`[hud]`), the frame limit (`[display] fps_limit`: `PW_FPS_LIMIT` for RADV, GDI frames in ntdll's `pw_wine_present` before the sink's lock), the corners of `pw_videoout_overlay` (its cursor lock within ~50 ms), the cursor on the title's output, the exit drain stopping RADV's flips, the module `native/pw_perf_hud.c` with a host test |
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
| `tests.test_runtime37` (lock, patches, the limit header and `pw_perf_hud.c` compiled from the patches with ASan/UBSan, docs) | see [PERF_OVERLAY_VERIFICATION.md](PERF_OVERLAY_VERIFICATION.md) |
| fork host tests `test_pw_perf_hud`, `test_pw_game_profile`, `test_pw_overlay`, `test_pw_url`, `test_pw_wine_sink` (with `test_present_pace`), `test_pw_videoout_quiesce` (clang-18 in the Wine image; in the title and Wine builds) | OK |
| `tests.test_runtime_prospero` (render of `[hud]`/`fps_limit`, the fork's parser takes them, the pinned one refuses) | see verification |

## 4. Builds

Each step once — single run (no reproducibility comparison); `package` and `pin` after T5.

| Step | Command | Result |
| --- | --- | --- |
| title | `python3 scripts/runtime_build.py title` | `eboot.bin` `d293d35431b4eb02657749ac1b86f71bc933d75b060a006b91e9f13c65cbfb3e`, build id `7ce1b915e8708e380f8cde3a5939610420418fdf` (106 patches); `pw_child.elf` unchanged (`d9f18517…`) |
| in-title host | `python3 scripts/runtime_build.py title --in-title` | `pw.bin` `ac2f89a14fc6dfcb8ad8c556bd5c341c88ff116a5f20bdff7dafc444750bb2ce` |
| RADV | `python3 scripts/runtime_build.py radv --jobs 4` | revision `6de06ab30df6fe9a973f1943daf5026877baac7c` (16 patches), archive `3650956fa6eafbed63ad64793b54970859ed7d33334a2d82d2f1b391b3320802` — written to the lock (`wine_ps5.radv`) |
| Wine modules + `libvulkan.prx` | `python3 scripts/runtime_build.py wine-ps5 --jobs 6` | three modules change: `libvulkan.prx` `405f955cb9c326457926caae400eb9fbdf32802fafcc6274096bdbfaad9a440b` (24,724,556 B; was `7df928f1…`), `ntdll.prx` `aeb19007a24b337537bf17e3670ffcbf2ee127c4b12e558324d1bc038cc2bf6f` (879,106 B; was `024444ef…`), `ntdll.prx.elf` `7a5da9d06fdbb094c6ef13342592deb3cf55fe72f92f62408b87350b437cd668` (1,003,180 B; was `5398321…`) — the old ones in the lock under `previous_modules_sha256["0.2.0-ps5steam.36"]`; the other 155 modules as in `.36` |

`.36` pins for the way back (in the lock under `previous`): `eboot.bin` `feea025702ec7f5e26d851fa09b0c1d96935dbb556b771778ba6aaa4080b1b0e`,
RADV `previous["0.2.0-ps5steam.36"]`: revision `4c20a72f082a48d82351f227ae9f3a0c2a094ca1`, archive
`546a024309ca241e2dab727b6a8f38dc688c346099fda5696c5ba75a39edac54` (15 patches).

## 5. Console trial and rollback

Trials: [PERF_OVERLAY_VERIFICATION.md](PERF_OVERLAY_VERIFICATION.md) §2. Rollback (the `.36` package must be present locally):

```sh
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5steam.36-in-title/UPSTREAM-0.2.0-ps5steam.36.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.36-in-title/UPSTREAM-0.2.0-ps5steam.36.json
```
