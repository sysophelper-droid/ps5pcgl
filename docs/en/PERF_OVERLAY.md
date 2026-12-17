# Performance overlay and frame limit (runtime `0.2.0-ps5pcgl.37`)

[Polska wersja](../PERF_OVERLAY.md)

State: 2026-12-13, app version 1.4.2 (task T4). Runtime: [RUNTIME_37.md](RUNTIME_37.md) (contract §0), acceptance:
`PERF_OVERLAY_VERIFICATION.md` (not published). Research: `docs/research/INGAME_OVERLAY.md` §1.2–1.3, §2.1, §4.4
(variant A — VideoOut cursor 1, like PC5's HUD).

## 1. What the player sees

- **Game's Runtime options → "Performance overlay"**: Off / **On (every API)** / Extended.
  - **On** (a runtime with the `hud` capability): the title draws the overlay on **VideoOut's second hardware cursor**. The
    display composes it over the game's picture, so it works with every API — DXVK (Direct3D 8–11), VKD3D-Proton (Direct3D 12),
    Zink (OpenGL), WineD3D and GDI — at no cost to the game's GPU. DXVK's counter (`show_fps`) is then off.
  - **Extended**: as before DXVK's HUD (`DXVK_HUD=fps,frametimes,memory,gpuload`) for games drawing through DXVK; other APIs get
    the cursor overlay (runtime with `hud`) or the runtime's counter (older runtime).
  - A runtime without `hud` (`.36` and older): unchanged behaviour (DXVK/Mesa counter).
- **Game's Runtime options → "Frame limit"** (only a runtime with `hud`, the row after "120 Hz output"): Default (the value from
  Settings) / No limit / 30 fps / **40 fps — only with this game's 120 Hz output on** (from 1.4.4 the effective
  value: the game's choice or Default from Settings, [GAME_PROFILES.md](GAME_PROFILES.md) "120 Hz output") / 60 fps.
- **Settings → Game defaults** (a group of Settings since 1.4.3): "Frame limit (default)" (No limit / 30 / 40 / 60; 40 works only in games with 120 Hz output, others run without a
  limit), "Performance overlay: corner" (top/bottom left/right), "Performance overlay: size" (Large 128 px by default,
  Small 64 px or Extra Large).

In 1.4.6 Extra Large uses 42-pixel-tall FPS digits on the same 128×128 plane.
It shows rounded FPS, frame time in ms and CPU and GPU load. Small and Large show all seven rows.
XL uses bit 1 in `ui-ext.bin`, so 1.4.5 can still read the previous size and cloud preferences after rollback.
Only manifests with both `hud` and `hud_xl` receive `[hud] size = 3`. With only `hud`, XL sends 2.
Check all four corners, size changes, a restart and rollback to runtime .39 on a TV at 1440p and 4K.

## 2. What the overlay shows

A 64×64 ARGB image (seven lines of ten characters of a 5×7 font, ASCII capitals), doubled by the display to 128×128 with the
"Large" size. Refreshed once a second. A value the title could not read is a dash "—", never zero.

| Line | Meaning | Source on the PS5 | When "—" |
| --- | --- | --- | --- |
| `FPS` | frames a second (to 0.1) | RADV's flips (`pw_videoout_stats`), for GDI the frames handed to the title (`frames.sequence`) | the first second; the flip counter went back (a new swapchain) |
| `MS` | the mean time between frames | as FPS | no frame in that second |
| `CPU` | the game process's CPU time (`getrusage`, user + system) over all cores (`sysctl hw.ncpu`) | the title's libc | `hw.ncpu` not read |
| `GPU` | the GPU's share of time on the game's work | RADV 0002 (`pw_gpu_busy_ns`, queue timestamps) | a GDI game (the title knows no GPU time), an old `libvulkan.prx` |
| `MEM` | the game's memory | Wine's direct memory (`__wine_ps5_memory_stats`), else the resident figure of the M2 memory guard | no source |
| `TCPU` | CPU temperature (°C) | `sceKernelGetCpuTemperature` (libkernel, looked up with `sceKernelDlsym`, not imported) | no symbol, an error or a value outside 1–150 |
| `TSOC` | SoC sensor temperature (°C) | `sceKernelGetSocSensorTemperature(0, …)` (as above) | as above |

What the PS5 does **not** give as a number: CPU/GPU clocks and a GDI game's GPU load — not shown at all, or shown as "—". The
temperatures come from the same calls PC5 uses (`title/pc5_game_ps5.c`); on FW 13.60 they need a console trial (list of
trials in `PERF_OVERLAY_VERIFICATION.md` (not published)).

## 3. How it works (runtime)

- **VideoOut cursor 1** (fork 0107; `libvulkan.prx`, `wine/ps5/pw_vulkan_radv.c`, export `pw_videoout_overlay` since `.20`): images 3–4 of the
  cursor memory, written alternately (the display never reads an image being written). Since `.37` it takes four corners
  (`PW_VIDEOOUT_OVERLAY_TOP_LEFT/BOTTOM_LEFT/BOTTOM_RIGHT`, before top right and centre only); a margin of 1/24 of the picture's
  height.
- **The GDI path** (variant A′): while the title has the output itself, the same image goes on its cursor 1
  (`pw_videoout_ps5_overlay`, 64 KiB of direct memory). The memory goes back only once the display no longer reads it: after the
  cursor's disable succeeded or once the output is closed; a failed disable, unmap or release keeps the state for the next try.
- A web address's QR code (`[url] open`, `.20`) comes first: when it shows, the title hides the overlay first (also when the code
  goes as the full picture because it does not fit the cursor, and on the title's own output with GDI); it comes back once it
  closes.
- **A session's end never hangs**: the title hides the overlay after Wine ended the game's threads; `libvulkan.prx`'s cursor lock is
  taken within ~50 ms at most (else −4 and nothing changes), the GDI limit's counts are read with `trylock` (else −1 in the log).
- **Frame limit**: the title sets `PW_FPS_LIMIT=<n>` (unless a `[debug] env` line already set it). RADV's flip thread (RADV
  patch 0016, `wsi_common_videoout_limit.h`) waits before the flip: where the rate divides the refresh — every Nth vblank (30 at
  59.94 Hz: every second one; 30/40/60 at 119.88 Hz: every fourth/third/second), otherwise (40 at 59.94 Hz) by the clock every
  1/fps s. The present queue fills, so the game waits at its next `vkAcquireNextImageKHR` — for DXVK, VKD3D-Proton, Zink and
  WineD3D on Vulkan. The first flip waits for a vblank too (the phase is known from the start); a late frame goes at once and
  the next one counts from the vblank it will show on (the last vblank's phase), so the N-vblank interval holds from the first
  frames and after a stall. GDI frames wait in ntdll's `pw_wine_present` **before** the sink's lock (the
  `pw_wine_set_present_pace` call), so the wait holds only the game's thread, never the title's input and pad calls, which take
  the same lock.
- **Leaving a game**: before it closes, the title drains VideoOut's flips (`pw_videoout_quiesce`; a process replaced with a flip
  on its way stayed at the "Closing" screen). Each poll calls `wsi_videoout_stop_flips` (RADV 0016, no locks): from then on the
  flip thread submits no flip (the limit's wait sleeps in 2 ms slices, so it ends at once), and a present it holds between the
  frame's fence and its submit counts as pending until it lets go.
- **No double limit**: the app does not add DXVK's `dxgi.maxFrameRate`/`d3d9.maxFrameRate`. A player who sets it in
  `[debug] env DXVK_CONFIG=…` gets the lower of the two limits (both work independently and agree).

## 4. App ↔ runtime contract

`.profile` keys (written only for a runtime with the `hud` capability; an older parser would refuse the profile):

```ini
[display]
fps_limit = 30            ; 1..240 albo off; brak wiersza = bez limitu

[hud]
show = on                 ; on|off
corner = top_left         ; top_left|top_right|bottom_left|bottom_right
size = 2                  ; 1 (64 px), 2 (128 px, domyślnie), 3 (XL, wymaga hud_xl)
```

(The comments in the block are the Polish original's: `1..240` or `off`, no line = no limit; size 2 = 128 px is the default. Size 3 requires hud_xl.)
Details (values, log codes, rollback): [RUNTIME_37.md](RUNTIME_37.md) §0. Capability bit `hud` (7) has been reserved since `.4`
("PC5 0008 cursor-plane HUD") and `.37` declares it for the first time.

## 5. The app

| File | Change |
| --- | --- |
| `src/game_profile.c` | `fps_limit` (`GAME_FPS_LIMIT_*`) in the file beside the record, `<stem>.x.bin`, not in the record (§6) |
| `src/ui_bridge.c` | Frame limit and overlay in `ui-perf.bin`, XL in `ui-ext.bin` beside `ui-prefs.bin` (§6); `ops.perf` to the launches |
| `src/game_launch.c` | `[hud]` for "On" (and "Extended" outside DXVK), `fps_limit` (40 only with 120 Hz), report `overlay` = 3 |
| `src/runtime_prospero.c` | `fps_limit` and `[hud]` written only with `RUNTIME_CAP_HUD` |
| `src/app_shell.c`, `src/ui_screens_system.c` | the "Frame limit" row, three Settings rows, help texts |
| `lang/pl.lang`, `lang/en.lang` | keys `perf.*`, `fps.*` |

A fix on the way: saving the profile editor (`merge_edit`) dropped "Native D3DX" (record version 15); it now copies `d3dx` and
`fps_limit`.

## 6. App rollback ("Restore")

App 1.4.1 refuses a profile record of a version above 15 (`ENOTSUP`, the game does not start) and any extra byte, and takes a
`ui-prefs.bin` above version 7 as read-only. So the new settings do not go into those files:

| File | Content | Older app |
| --- | --- | --- |
| `<stem>.bin` (record) | as before, version 1–15 | reads it as always |
| `<stem>.x.bin` | `PS5GPRX\0` (bytes `50 53 35 47 50 52 58 00`), version 2, 56 B: appid, the CRC of the record it was written with, the `fps_limit` byte, the record file's identity (inode, modification time, size); from 1.4.3 version 4: the same header, a flags byte @29 (a local game's `.bat` targets, cloud "On") and the `.bat` paths after the header; 1.4.3 also reads versions 2 and 3 of earlier test builds | never opens it |
| `ui-prefs.bin` | as before, version 1–7 | reads it as always |
| `ui-perf.bin` | `PS5UIPF1`, version 1, 24 B: limit, corner, size; version 2 (1.4.3, only with "Cloud saves" off or "Keys after Create + Triangle" set): + byte 15 `cloud_off`, byte 16 `switch_keys` | never opens it |

The file beside the record counts only with the same record file (the same CRC, inode, modification time and size): once an
older app saves the record, that game's limit is back to "Default" (the settings are those of the app that saved last). This
also holds when 1.4.1 removes the profile and recreates an identical one (the same bytes and CRC): 1.4.1 writes the record as a
new file renamed over the old one (a new inode) and always later than this app (a rollback needs a restart), so the stale
`<stem>.x.bin` 1.4.1 never removes does not revive the limit. A copy of the profiles folder (new inodes) drops the binding too. A new file absent, of a newer version or corrupt = the
defaults, never an error nor read-only. "Default" removes `<stem>.x.bin`, removing the profile removes both files. Presets ("My
presets") carry no frame limit (the record in a preset has none), so a preset leaves it alone. `ui-perf.bin` is read
independently of `ui-prefs.bin`: a missing or corrupt `ui-prefs.bin` does not lose the limit and the overlay, also for a game
started from its tile before the UI loads the settings.
