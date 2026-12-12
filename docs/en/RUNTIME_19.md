# Runtime `0.2.0-ps5steam.19` — memory guard, 5.1/7.1 sound, 120 Hz (and the further lane A items)

[Polska wersja](../RUNTIME_19.md)

Status: 2026-11-15/16 (night, **host only**), built during the night (NIGHT_PLAN_2026-11-15.md).
Before: `0.2.0-ps5steam.18` ([RUNTIME_18.md](RUNTIME_18.md)). The release agent builds the package; console trials:
RUNTIME_19_VERIFICATION.md.

| Patch | What |
| --- | --- |
| fork **0054** (A1: M2 + P2) | title: memory and frame guard (`[guard]`, session-state file), 5.1/7.1 sound (`[audio] speakers`, PC5 0116), 120 Hz output (`[display] refresh = 120`, the title part of PC5 0096); Wine **1078** (PC5 0949: mmdevapi takes the driver's speakers), **1079**/**1080** (MihawkOS 0924/1188 via PC5 0946/0947: 120 Hz modes in win32u); `mmdevapi` in `PE_MODULES` |
| fork **0055** (A2: L1) | title: up to 4 controllers — other signed-in PS5 users'/guests' pads as XInput controllers 1–3 (`[input] players`, sink `pw_wine_pad_at`, ported from Playden d9c00be / upstream #713/#714); `[input] mode = playstation` — the controller as a DualShock 4; Wine **1081** (0475's DualSense device as 054c:09cc, reports after Playden 0990) |
| fork **0056** (A3: M3) | title: in-game overlay on a short Options + Create (`[overlay] menu`, `text_<key>` texts from the app): Exit, Statistics (FPS, frame time, GPU load from RADV 0002 through the export `pw_gpu_busy_ns`, memory), Controller (`input_switch`), Mouse, an on-screen keyboard typing key by key, Close; drawn by the HUD of DXVK 2.6.2-prospero3 (item `menu`); Wine **1082** (`ProcessWineTitleMenu`, port of upstream 0973/#705); `ntdll.prx`'s descriptor gains 0055's controller 1–3 calls |
| fork **0057** (A4: M1) | title: `[prefix] base` (1–4 read-only base layers, mirrors of `C:\windows`) → `PW_BASE_DIRS`, the prefix layout from the stamp (`thin/1:<version>`); Wine **1083** (extends 1049/1050 = PC5 0985/0986 from Wine's own folder to the layers: lookup in every folder of `C:\windows`, listings, the copy before a change, `FILE_OPEN_IF`); template: Visual C++ 2010–2013 in the registry, Liberation fonts as Arial/Times New Roman/Courier New, the `thin` description in `template.json` |
| RADV **0010** (ours) | 119.88 Hz the player asked for (`PW_PC5_HIGH_REFRESH=1`) stays on despite a longer idle vblank period (VRR) |

New manifest capabilities: **`memory_guard`**, **`audio_surround`**, **`refresh_120`**, **`players4`**, **`pad_playstation`**, **`overlay`**, **`base_layers`**.

## 0. App ↔ runtime contract

Each lane A item adds its part here. An older runtime (`.18`) **refuses** unknown profile sections and keys ("a typo never
plays with defaults"), so the app writes the new lines **only with the manifest capability**. App 1.0.20 ignores unknown
capability names, so rolling the runtime back does not break it.

### 0.1 M2 — memory and frame guard (capability `memory_guard`)

Profile section `[guard]` (optional, once; each key once; all optional):

| Key | Values | Default | Meaning |
| --- | --- | --- | --- |
| `memory` | `on`/`off` (`true`/`false`, `1`/`0`) | `on` | `off` turns the memory marks off; the frame watch stays |
| `model` | `auto`, `ps5`, `pro` | `auto` | whose default marks; `auto`: a Pro when the application's direct memory is > 12288 MiB (as MihawkOS) |
| `resident_warn_mib` / `resident_stop_mib` | 0–65535 (0 = off) | PS5: 1750 / 0; Pro: 850 / 950 | the title's resident flexible memory (`sceKernelGetResidentFmemCount`) **reaches** the mark; MihawkOS v5.0.0-alpha-5's values for this counter |
| `direct_warn_mib` / `direct_stop_mib` | 0–65535 | 512 / 128 | the largest free block of direct memory **falls** to the mark |
| `flexible_warn_mib` / `flexible_stop_mib` | 0–65535 | 32 / 4 | free flexible memory (`sceKernelAvailableFlexibleMemorySize`) falls to the mark |
| `stop_after_s` | 1–600 | 10 | how long a stop mark must hold before the game is closed |
| `no_frame_s` | 0–3600 (0 = off) | 180 | no frame for this many seconds closes the game |
| `state` | absolute path: letters, digits, `_ - . /`; no `..`, `//`, trailing `/`; ≤ 187 B | none | the session-state file (below); without the key there is none |
| `warn_text`, `close_text`, `stall_text` | UTF-8 without control characters, 1–159 B | the title's English | notification texts: warning, close for memory, close for no frames — the app writes them in the app language from the i18n catalog |

Behaviour (title, `src/pw_memory_guard.c`, about once a second from the game's start):

- **Warning**: a pool reaches its warning mark → a console notification (`sceKernelSendNotificationRequest`), once; again
  only after it came back past the mark by the hysteresis (64 MiB; flexible 8 MiB).
- **Close**: a stop mark held for `stop_after_s`, or no frame for `no_frame_s` → a notification and a **clean close** as
  Options + Create (Alt+F4; after 5 s the title leaves the game as before: `close-timeout`). Once per session.
- **A frame** = a swapchain flip (RADV 0009 counter), or, before the first frame, any frame. A GDI game is not watched
  after its first frame (a still GDI screen sends no frames).
- **Suspension**: a gap > 5 s between samples (rest mode, the title in the background) restarts the frame and stop clocks.
- The kernel counters `sceKernelGetResidentFmemCount` and `sceKernelAvailableDirectMemorySize` are looked up in libkernel
  (`sceKernelDlsym(0x2001, …)`, as Playden does); without them that pool is "unknown" and decides nothing.
- Page tables cannot be read in the title (MihawkOS takes them from a kernel census) — there is **no** page-table mark.

The session-state file (`native/pw_session_state.h`): ASCII, `key=value` lines in this order, ≤ 640 B, replaced whole
(written to `<state>.tmp` + `rename`) at the game's start, at a warning, at the guard's close and at the end:

```
format=ps5pcgl-session-state/1
session=<uuid from argv session=, or ->
state=running|closing|ended
reason=none|memory_resident|memory_direct|memory_flexible|no_frame
warning=none|memory_resident|memory_direct|memory_flexible
end=-|wine-exit|close-timeout|start-failed|refused
model=ps5|pro
resident_peak_mib=<n>|-
direct_free_min_mib=<n>|-
flexible_free_min_mib=<n>|-
warnings=<n>
suspensions=<n>
longest_frame_gap_s=<n>
frames=<n>
uptime_s=<n>
```

- `reason` — why the guard closed the game (`none`: it did not); `warning` — the last warning; `end` — how the title left
  (the `reason=` word of the return argv). `state=running` after the return = the title ended without a word (a crash, the
  console stopping it). No game names, paths or secrets; the log has codes and numbers only (`PW_WINE64 guard …`).
- Suggested path (the integration decides): `/data/ps5pcgamelauncher/launch/<session>.state` beside the launch journal.
- `argv reason=` does not change (app 1.0.20 knows only 4 words) — the state file carries the cause.

### 0.2 P2 — 5.1/7.1 sound (capability `audio_surround`)

Section `[audio]`, key `speakers` = `stereo` (default) | `5.1` | `7.1` (also `2`, `6`, `8`). The title opens the
`sceAudioOut` port in 8 channels in Windows' order (format 6, volume for 8 channels), sets `WINE_PS5_SPEAKERS` (6 or 8),
Wine's driver gives the game a 5.1/7.1 mix format and `PhysicalSpeakers`, the mixer routes each channel to its own speaker
(5.1's back pair without sides on the sides), Wine 1078 refreshes the speakers in the registry at each start (DirectSound).
The console refuses 7.1 → stereo as before (log `PW_WINE64 audio surround refused`). Log: `PW_WINE64 audio … speakers=… channels=…`.

### 0.3 P2 — 120 Hz output (capability `refresh_120`)

`[display] refresh = 120` (the key existed and was ignored): the title sets `PW_PC5_HIGH_REFRESH=1` (RADV asks VideoOut for
119.88 Hz, RADV 0010 keeps it under VRR) and, where the output takes the high-frame-rate mode, `WINE_PS5_REFRESH=120`
(win32u reports 120 Hz modes, also in a virtual desktop). `refresh = 60` → `PW_PC5_HIGH_REFRESH=0`. No key → as before.
A `[debug] env = PW_PC5_HIGH_REFRESH=…` line takes precedence. A "global" setting is, on the app side, the same line in
every profile. Log: `PW_WINE64 120hz wanted=… from=profile|env|- output=supported|not-supported|unknown` and RADV's
`wsi/videoout: presenting at 119.88 Hz …`. On an older runtime the app **need not** gate `refresh` (the key was accepted),
but without `refresh_120` it does nothing.

**Open (VRR):** Playden's kit 0.20 also sets the VRR bit in the title's `param.json` (`attribute3` 0x40000) so the system
drives a VRR display up to 120 Hz without "Apply to Unsupported Games". Our `param.json` comes from the PPSA99995 release
and changing it would need the title registered again — not tonight. Until then: with VRR on, turn "Apply to Unsupported
Games" off (as PC5 and Playden advise).

### 0.4 L1 — up to 4 players (capability `players4`) and the PlayStation controller (capability `pad_playstation`)

Two new keys in the `[input]` section (game profile **and** input preset; each once; the profile overrides the preset):

| Key | Values | Default | Capability | Meaning |
| --- | --- | --- | --- | --- |
| `players` | `1`–`4` (anything else → profile refused) | `1` | `players4` | how many controllers the game gets: the title's own pad (the foreground user) + up to 3 pads of **other signed-in PS5 users or guests** |
| `mode` | the existing ones + **`playstation`** | as before | `pad_playstation` | like `dualsense`, but the game sees a wired **DualShock 4** (054c:09cc, "Wireless Controller") — games that take their prompts from the controller (SDL HIDAPI, Unity Input System) show PlayStation buttons |

Writing rules (integration): `players` only with `players4` and only when > 1 (`players = 1` ≡ no line);
`mode = playstation` only with `pad_playstation` (otherwise `xinput`). Runtime `.18` refuses both.

**`players` — behaviour (title, `native/pw_pad_ps5.c` `pw_pad_players_*`, ported from Playden d9c00be / upstream #713/#714):**

- The sign-in list (`sceUserServiceGetLoginUserIdList`, 4 places) at the game's start and every 2 s; each other user takes
  the first free slot (1–3 = XInput controller 1–3) and keeps it while signed in; signing out closes the pad and frees the
  slot. The pad is opened with `scePadOpen(user)` in the compatible vibration mode (as player 1's). A pad that failed to
  open is not retried until its user signs out and in.
- Every frame each pad's state goes to the sink (`pw_wine_set_pad_at`) with the profile's dead zones; the rumble a game
  asks of controller N (`pw_wine_rumble_at`) drives pad N at the profile's `rumble` strength. Wine 1073–1076 (in since
  `.15`) see controllers 0–3 in **XInput**, **DirectInput/winmm** and **Windows.Gaming.Input** (the last at game start only).
- Player 1 only: key bindings, the pointer, the mode switch (Create + △), closing (Options + Create), the profile's light
  bar and trigger effects, the overlay. In `dualsense`/`playstation` mode player 1 is a HID device (DualSense/DualShock 4)
  and players 2–4 are XInput controllers 1–3 (Xbox prompts).
- **Single-pad regression:** `players` 1 or absent — the sign-in list is never read, nothing else is opened, and the sink's
  controller 0 calls are index 0's (same answers, same read counter). Wine 1074 on `.18` (without `pw_wine_pad_at`) gave
  the same: controller 0 from `pw_wine_pad`, 1–3 disconnected.
- Log (numbers only, no user ids): `PW_WINE64 input tuning … players=N`,
  `PW_WINE64 players asked=N sink=1 pad=ok at_start=K login_users_us=…`, `PW_WINE64 players open=K opens=… closes=…
  open_errors=… wanted=0x…` (on change), `PW_WINE64 players rumble controller=N status=…` (first rumble),
  `PW_WINE64 players summary limit=… open=… opens=… closes=… open_errors=… list_errors=… scans=…` (game end).
  `sink=0` = a Wine without `pw_wine_set_pad_at` (older package) → one controller.

**`mode = playstation` — behaviour (Wine 1081 + `wine/ps5/input/pw_dualsense.h`):**

- The title sets `PW_DUALSENSE=1` and `PW_DUALSENSE_PAD=dualshock4`; xinput makes 0475's HID device a DualShock 4: the
  descriptor and input report 1 (every button; Create = Share, the touchpad click, both touchpad fingers — Y scaled to 943,
  gyro/accelerometer in the calibration's units, a wired full battery), feature reports 2/0x12/0x81/0xa3, output report 5
  (motors and light bar → as the DualSense's report 2, at the `rumble` strength). The PS button stays the console's. No
  XInput controller 0 and no mode switch — as in `dualsense`. No adaptive trigger effects from the game (a DualShock 4 has
  none); the profile's `trigger_rumble`/`trigger_resistance` work as in `dualsense`.
- Log: `PW_WINE64 profile … mode=playstation`, `PW_WINE64 pad identity=dualshock4 sink=1`, Wine
  `xinput: the controller is a DualShock 4 (054c:09cc, 64-byte reports, … bytes of preparsed data)`.
- Games that read only XInput see no controller in this mode (as on a PC with a DualShock 4 alone) — `xinput` stays the
  default; the mode is a per-game choice.

No new state files and no variables the app sets. Suggested UI (integration, texts from the i18n catalogue): a game
setting "Players: 1/2/3/4" and a "PlayStation (DualShock 4)" entry in the controller mode.

### 0.5 M3 — in-game overlay (capability `overlay`)

Profile section `[overlay]` (optional, once; each key once; **game profile only**, not a controls preset):

| Key | Values | Default | Meaning |
| --- | --- | --- | --- |
| `menu` | `on`/`off` (`true`/`false`, `1`/`0`) | `off` | turns the overlay on Options + Create on |
| `text_<key>` | UTF-8 without control characters, 1–95 B | the title's English | one word/line of the overlay (table below) |

**Behaviour (title, `native/pw_overlay.c`, loop in `native/wine64_main.c`):**

- **Options + Create pressed together and released within 1 s** opens the overlay (and closes it again).
  **Held for 1 s** — as before: Alt+F4 and after 5 s the title leaves (`close-timeout`); an open overlay goes away.
- The overlay opens **only while something draws it**: the HUD of DXVK 2.6.2-prospero3 (item `menu`, shipped since
  `.15`) asks ntdll for the snapshot every frame (Wine **1082**, class `ProcessWineTitleMenu` 0x50574D01, port of
  upstream #705), and the sink counts the asks (`pw_wine_menu_queries`). The count grew in the last 2 s → the menu opens;
  otherwise (Direct3D 12 via VKD3D-Proton, OpenGL via Zink, GDI, an older Wine without 1082) the short press opens
  nothing (log `overlay unavailable`) and the hold closes the game — **the fallback is today's behaviour**.
- With `menu = on` the title adds the item `menu` to `DXVK_HUD` (`fps,menu` with `show_fps`, else `menu`). A
  `[debug] env = DXVK_HUD=…` line is then refused (the profile does not start), **unless** `show_fps = false` and its
  item list contains `menu` (e.g. the app's extended counter `DXVK_HUD=fps,frametimes,memory,gpuload,menu`) — that line
  then is the HUD variable. The HUD draws the menu in the middle of the picture (title red, selected line yellow with
  `>`), without a background.
- While the overlay is open the game sees an **idle pad**: no buttons, centred sticks, released triggers (in
  `dualsense`/`playstation` mode the HID device too); keys from bindings are released. Options and Create never reach the
  game while both are down; a button held when the menu closes reaches the game again only after it is released (as
  upstream's `pw_game_menu_tick`, #708). Without `menu = on` none of this runs (regression test in the patch).
- Menu controls: d-pad up/down (on the keyboard also left/right), **✕** picks, **○** goes back (closes on the main page).

**Entries** (main page, in order):

1. **Exit game** — the same as holding Options + Create (log `close requested by=overlay`).
2. **Statistics** — a page refreshed every 0.5 s: frames per second and mean frame time (RADV flips, counter 0009; a GDI
   game — its frames), **GPU load** (GPU time on the game's work from RADV **0002** through the new `libvulkan.prx`
   export `pw_gpu_busy_ns`; none → `-`), **game memory** (Wine's direct memory, `__wine_ps5_memory_stats`; without it the
   resident flexible memory of the M2 guard) and **free memory** (the largest free direct-memory block from the M2 guard's
   sample, A1). No data = `-`, never zero.
3. **Controller: <mode>** — the modes switched live: **Xbox / mixed / keyboard** (the `input_switch` mechanism, confirmed
   with the light bar and rumble like Create + △), **only when the profile has `[input] switch`** (needs key bindings).
   Without it, and always in `dualsense`/`playstation` mode, the page shows the `mode_locked` text and "Back":
   **live DualSense/DualShock 4 switching is blocked** (the HID device is created only at start, no hotplug in the
   title's Wine; MihawkOS α8 switches because it owns its desktop and process — blocker described in
   `docs/research/INGAME_OVERLAY.md` §3.3).
4. **Mouse: on/off** — off: the stick pointer (`[input] mouse`) and the USB mouse (motion, wheels, presses; releases pass
   so nothing stays pressed) do not reach the game. The USB keyboard always works.
5. **On-screen keyboard** — types **into the game key by key** (Windows virtual keys through the sink, US layout): grid
   `1–0`, `Q–P`, `A–L -`, `Z–M , . /`, row `Shift Space Backspace Enter`; ✕ — the key under the cursor, **□ — Backspace**,
   △ — space, L1 — Shift (for the next letter), R1 — Enter; ○ — back. The line `> …_` shows the end of the typed text
   (on screen only; nothing typed reaches the log).
6. **Close**.

**Texts** (`text_<key>`; the app writes them in the app language from the i18n catalog, suggested keys `overlay.<key>`
in `lang/*.lang`; no line → the title's English). The title **folds them to ASCII** (the HUD font has no other glyphs):
Latin letters lose their diacritics (`Wyjdź` → `Wyjdz`, `ß` → `ss`), typographic quotes/dashes → plain ones, other
characters → `?`; a line is cut at 47 columns (label + value on one line: keep it short, ≤ ~30 characters).
Write button symbols in the hint as ASCII: `X` (✕), `[]` (□), `/\` (△), `O` (○).

| `text_…` | The title's English (built in) | Where |
| --- | --- | --- |
| `text_title` | Game menu | main page title |
| `text_exit` | Exit game | entry 1 |
| `text_statistics` | Statistics | entry 2, page title |
| `text_controller` | Controller | entry 3 ("<text>: <mode>"), page title |
| `text_mouse` | Mouse | entry 4 ("<text>: <on/off>") |
| `text_keyboard` | On-screen keyboard | entry 5, page title |
| `text_close` | Close | entry 6 |
| `text_on` / `text_off` | on / off | mouse state |
| `text_fps` | Frame rate | statistics |
| `text_frame_time` | Frame time | statistics (value `16.7 ms`) |
| `text_gpu` | GPU load | statistics (`63 %`) |
| `text_memory` | Game memory | statistics (`1234 MiB`) |
| `text_free` | Free memory | statistics (`512 MiB`) |
| `text_mode_xinput` | Xbox controller | mode |
| `text_mode_mixed` | Controller and keys | mode |
| `text_mode_keyboard` | Keyboard and mouse | mode |
| `text_mode_dualsense` | DualSense | mode (shown only) |
| `text_mode_playstation` | PlayStation (DualShock 4) | mode (shown only) |
| `text_mode_locked` | Change it in the game's settings | mode page without switching |
| `text_back` | Back | last line of pages |
| `text_key_shift` / `text_key_space` / `text_key_backspace` / `text_key_enter` | Shift / Space / Backspace / Enter | keyboard special row |
| `text_keyboard_hint` | `X type  [] delete  /\ space  O back` | hint under the keyboard |

Example (app in Polish):

```ini
[overlay]
menu = on
text_title = Menu gry
text_exit = Wyjdź z gry
text_controller = Tryb pada
text_mode_locked = Zmień w ustawieniach gry
text_keyboard_hint = X pisz  [] usuń  /\ spacja  O wstecz
```

**Writing rules (integration):** `[overlay]` only with the capability `overlay` (runtime `.18` refuses an unknown
section); game setting "In-game overlay (Options + Create)" — suggested default **on** for DXVK games (D3D8–11), for the
others a note "a short press does nothing, holding closes the game"; with the overlay on and the extended FPS counter the
app adds `menu` to its `DXVK_HUD` line (see above) or does not combine the two. Texts — all 26 keys in the app language
(may be skipped for English). Help "In game": short Options + Create = overlay, hold = exit.

**Logs** (codes and numbers only): `PW_WINE64 overlay menu=options+create sink=1 readers=1 mode=<0–4> switchable=<0/1>
texts=<n>` at start, `overlay open|closed by=menu|hold tick=…`, `overlay unavailable sink=… readers=…` (up to 20
lines), `overlay mouse=0/1`, `input switch mode=… by=overlay|combo`, `close requested by=overlay`, at the end
`overlay summary opens=… unavailable=… exits=… modes=… mouse_changes=… keys=… readers=…`; `vulkan frames … gpu_busy=1`.

**A2 fix on the way:** the export descriptor of `ntdll.prx` lacked the sink calls for controllers 1–3
(`pw_wine_set_pad_at`, `pw_wine_rumble_at`, `pw_wine_pad_at`, `pw_wine_set_rumble_at`, `pw_wine_pads_wanted`) — the title
(`pw_prx_lookup`) and Wine (`dlsym`) find only listed names, so `players4` would have logged `sink=0`. 0056 adds them
(the check in `build-wine-ps5.sh` now looks for the names in `ntdll.prx` itself).

**Not done tonight (BACKLOG):** universal drawing on the VideoOut cursor plane (PC5 0008/0052) for non-DXVK games —
needs PC5's HUD moved into `libvulkan.prx` and a 5×7 font for the 64×64 cursor (128×128 magnified); a persistent
statistics box in a corner (like MihawkOS) — today a menu page or `show_fps`/the extended DXVK counter; live DualSense
(blocked, above).

### 0.6 M1 — fat runtime, thin prefix: base layers (capability `base_layers`)

The runtime side of M1 (fork **0057**, Wine **1083**). A thin prefix holds only what belongs to the game (registry,
`dosdevices`, user folders, the folders of `drive_c/windows`); Wine serves the files every game shares from read-only
**base layers**. Applies **only to new games** (and "Reset Windows", P3) — the user's decision; existing games stay thick.

**Profile** — a new `[prefix]` section (optional, once; **game profile only**, not an input preset):

| Key | Values | Meaning |
| --- | --- | --- |
| `base` | absolute path: letters, digits, `_ - . /`; no `..`, no `.` element, no `//`, no trailing `/`; < 192 B; 1–4 lines, each distinct (a fifth → `PW_ERR_LIMIT`, a repeat/malformed one → profile refused) | a folder that **mirrors `C:\windows`** (its `system32`, `syswow64`, `Fonts`, `Microsoft.NET`, …); line order = search order |

The title (`native/pw_wine_prefix.c` `pw_wine_prefix_base_dirs`) keeps the lines that are folders and joins them with
`:` into **`PW_BASE_DIRS`** (the title's environment, which Wine takes over); a missing folder is left out and counted in
the log. A `[debug] env = PW_BASE_DIRS=…` line is refused (only the title sets it). Without `[prefix]` nothing changes
(no `PW_BASE_DIRS`; Wine 1083 behaves as 1049/1050).

**Wine 1083** (`dlls/ntdll/unix/file.c`, logic in `wine/ps5/files/pw_base_dirs.h` — the same code the host tests run):

- **Name lookup** in `C:\windows\<rel>\<name>` (any folder below `C:\windows`; `FILE_OPEN`/`FILE_OVERWRITE` opens,
  attributes, `LoadLibrary`): (1) the prefix's file — **always wins** (a game's or an installer's copy); (2) the layers in
  order: `<layer><rel>/<name>` as a regular file — exact name, lower case, then any spelling from the folder listing;
  (3) for `system32`/`syswow64` Wine's own folder (1049). ASCII names ≤ 255 B only; **folders are never served**.
- **Folder listing** (`FindFirstFile`, win32u's font loader for `C:\windows\Fonts`): the prefix's names, then the
  layers' regular files not listed yet, then Wine's own files (system32/syswow64) — each with its own size and time.
- **A change** (write, rename, attributes, delete on close, overwrite): the layer's file is **copied into the prefix
  first** (as 1050 does for Wine's files; logged once, "copied into the game's Windows before it changes it") — layers are
  never written. `NtDeleteFile` of a served file: success, the file stays (this Windows has no copy of it).
- **`FILE_OPEN_IF`** (`OPEN_ALWAYS`) of a name the prefix lacks but a layer or Wine serves: opens that file (read) or the
  game's copy (write) — before, an empty file was made (also for Wine's files under 1049).
- `PW_BASE_DIRS` is read once: ≤ 4 layers, path < 256 B, the title's rules (other entries skipped, counted as `refused`).

**Paths on the console (proposal for the integration):**

| What | Path | Written by | Notes |
| --- | --- | --- | --- |
| runtime layer | `/data/prospero-win/base/<runtime version>/windows/` | the app, once per version | the template's files under `drive_c/windows/` per `template.json` `thin` (below), SHA-256 checked against `template.json`; files 0666, folders 0777 (as prefixes — another title reads them); marker `/data/prospero-win/base/<version>/.ps5pcgl-base` = `ps5pcgl-base/1 <version> <files> <bytes>` written **last** (no marker = incomplete, finish it); keep the current and the previous version (rollback) |
| redistributable pool | `/data/prospero-win/redist/windows/system32/` (x64), `…/syswow64/` (x86) | the app (`vc_redist.c`, `physx_redist.c`) | Visual C++/MFC and PhysX DLLs (`physxcudart_20.dll`, `PhysXDevice.dll`) **taken from owned games' installers**, lower-case name, atomic write (temporary + `rename`), an existing file stays; only names Wine has no builtin for (the `vc_redist.c` rule), since for builtins from `system32` Wine picks its own anyway; **no Microsoft binaries in the package** |

The app's private root (`/data/ps5pcgamelauncher`, 0700) is no place for layers — the runtime is another title; hence the
shared `/data/prospero-win` area (like `prefixes/`, `profiles/`).

Profile of a new game (thin prefix):

```ini
[prefix]
base = /data/prospero-win/base/0.2.0-ps5steam.19/windows
base = /data/prospero-win/redist/windows
```

A game with a thick prefix may get the pool line alone (MFC/PhysX from the pool for every game). Writing rule: `[prefix]`
**only with the `base_layers` capability** (runtime `.18` refuses an unknown section) and only with layers the app prepared.

**Thin prefix layout `ps5pcgl-thin/1`** (also described in `template.json` → `"thin"`; `scripts/runtime_build.py`
`THIN_LAYOUT`/`thin_split`):

- **every folder** of the template (`template.json` `dirs` + the parent folders of every file) — Wine serves no folders;
- **own** files: everything outside `drive_c/windows/` (`*.reg`, `.update-timestamp`, `dosdevices/.pw-symlinks`,
  `drive_c/users/**`, `drive_c/ProgramData/**`, `drive_c/Program Files*/**`) and, from `drive_c/windows/`, `keep`
  (`win.ini`, `system.ini`) and files named in `keep_names` (`.ps5steam-keep`);
- **layer** files: the other files of `drive_c/windows/**` — **not** copied into the prefix (they are in the runtime layer);
- stamp `drive_c/.ps5steam-template` = **`thin/1:<version>`** (e.g. `thin/1:0.2.0-ps5steam.19`), written last. The title
  reads it (`pw_wine_prefix_layout`) and logs the layout; thin without a layer → a warning in the log. App 1.0.20
  (rollback) sees a stamp other than the version → refreshes `drive_c/windows/**` and missing files from the template,
  i.e. **turns the prefix thick** — a safe rollback;
- `template.json` → `"thin"`: `format`, `base_root`, `stamp`, `keep`, `keep_names`, `own_files`, `base_files`, `base_bytes`;
- a new runtime version for a thin prefix: first the new version's layer, then refresh the own files of `drive_c/windows`
  (`keep`), new folders and the stamp; the rest of the prefix stays;
- files the title copies at launch (`wow64native.dll` of the native CPU, Zink) still go into the prefix's `system32`.

**Template `.19`** (`runtime_build.py template-overlay`, shared by thick and thin):

- `prefix-vcredist.reg` → `system.reg`: **Visual C++ 2010, 2012, 2013** recorded as installed (`VisualStudio\10.0\VC\VCRedist`,
  `11.0`/`12.0\VC\Runtimes`, `Installed=1`, the versions of Wine's builtin msvcr100/110/120; both registry views, x64 and
  x86 — values from PC5 2.2.6). **2015–2022** (`VisualStudio\14.0\VC\Runtimes`) is already in Wine's `wine.inf`.
  **2005/2008** have no such record (MSI products and WinSxS; Wine has builtin msvcr80/90) — not faked; Steam's
  `CommonRedist\vcredist\<year>` markers stay with the app (`installscript.vdf`).
- `prefix-fonts.reg` → `user.reg`: `HKCU\Software\Wine\Fonts\Replacements` — Arial, Helvetica → Liberation Sans; Times New
  Roman, Times → Liberation Serif; Courier New → Liberation Mono.
- **Liberation 2.1.5 fonts** (SIL OFL 1.1) in `drive_c/windows/Fonts/` under the Windows names (`arial.ttf`, `arialbd.ttf`,
  `ariali.ttf`, `arialbi.ttf`, `times*.ttf`, `cour*.ttf` — 12 files, about 4.3 MB) — games opening `arial.ttf` by name find
  them too. Pinned source: Ubuntu package `fonts-liberation_2.1.5-3_all.deb` (`065c2ab1…`) and the licence (`93fed460…`) —
  the same digests as PC5's `tools/build.sh`; each font's digest in `UPSTREAM.json` `components.liberation_fonts`; the
  licence in the package: `win/wine/share/wine/licenses/liberation-fonts/LICENSE`.
- Both fragments are also in the runtime package: `<runtime>/prefix-vcredist.reg` (into `system.reg`) and
  `<runtime>/prefix-fonts.reg` (into **`user.reg`**) — like `prefix-media.reg`/`prefix-dotnet.reg`; the integration may merge
  them into a prefix it makes or resets (P3), whatever the template version. Format: Wine registry, no regedit header.
- New games (thin and thick) get these from the template; existing thick prefixes get the fonts when `drive_c/windows/**`
  is refreshed after the runtime update, but not the registry entries (the game's registry stays).

**Logs** (numbers and words, no game names): `PW_WINE64 base layers=N asked=N missing=N layout=thin|thick|none`,
`PW_WINE64 base warning: a thin prefix without a base layer, …`; Wine: `wine-ps5: base layers=N missing=M refused=R`,
`wine-ps5: base layer K serves C:\windows\<rel>\<file> (later ones are not logged)` (each layer's first file), the copy
before a change as in 1050.

**Limits:** folders are not served (a thin prefix must have every folder of the template); non-ASCII names are not served;
listing a large folder (`system32`, ~860 files) compares names quadratically — as 1050; a layer file named like a Wine
builtin DLL loads only with a `=n` override (as DXVK — the profile already has it).

## 1. Trials and rollback

Trials: RUNTIME_19_VERIFICATION.md. Rollback to `.18`:

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.18/UPSTREAM-0.2.0-ps5steam.18.json
```

## 2. Build (A1)

- `runtime_build.py title`: `eboot.bin` `cf6dfdef71e8ce8f343337167e43acecb77d17209191246452f67977102a6972` (fork 0042–0054,
  PW_BUILD_ID `0b2135b03e5f…`), reproduced; the fork's tests in the container, including the new `test_pw_memory_guard`,
  `test_pw_session_state`, `test_pw_audio_ps5`, and the extended `test_pw_game_profile`, `test_pw_audio_mix`. New static
  title import: `sceVideoOutIsOutputSupported` (`libvulkan.prx` imports it too); the notification and memory counters are
  looked up at run time.
- RADV 0010 (`runtime_build.py radv`, reproduced) and `wine-ps5` (changed: `win32u.prx`, `wineps5.prx`, `libvulkan.prx`, new `mmdevapi.dll` x64/x86): §3.
- Host tests: `tests/test_runtime19.py`.

## 2a. Build (A2: L1)

- `runtime_build.py title`: `eboot.bin` `3e25be0569e53e6e930e1e5fc44ab3dfe069ac56d6a8af850de98e5a65a87cda` (fork 0042–0055,
  PW_BUILD_ID `6f4274deca3d…`), two builds identical; replaces A1's eboot (`cf6dfdef…`). The fork's tests in the container
  extended: `test_pw_pad_ps5` (the players' slots, sign-in/sign-out, refused pads, the limit), `test_pw_wine_sink`
  (controllers 1–3, their rumble, a DualShock 4's report 5), `test_pw_dualsense` (the DualShock 4's descriptor and reports),
  `test_pw_game_profile` (`players`, `mode = playstation`). New static title import: `sceUserServiceGetLoginUserIdList`.
- `wine-ps5` (191 patches): changed `ntdll.prx` (the sink), `xinput1_3` (.prx, .dll x64/x86) and `dinput`, `dinput8`,
  `windows.gaming.input` (x64/x86 — they build xinput's `unixlib.h` in, code unchanged); `build-wine-ps5.sh` checks: the
  `pw_wine_pad_at`… symbols in ntdll, the "the controller is a DualShock 4" string and `PW_DUALSENSE_PAD` in both `xinput1_3.dll`.
- Host tests: `tests/test_runtime19.py` (class `Patch0055`), updated pins in `tests/test_runtime_build.py`.

## 2b. Build (A3: M3)

- `runtime_build.py title`: `eboot.bin` `4e6d97266b8ddc6f0f4510cc56aebe4da0c3b10db70e51898e9414469b28cd5b` (fork 0042–0056,
  PW_BUILD_ID `e6fa817f7a50…`), two identical builds; replaces the A2 eboot (`3e25be05…`). New fork test in the container:
  `test_pw_overlay` (short press and hold, the pad as the game sees it, every entry, the keyboard, ASCII folding);
  extended `test_pw_wine_sink` (menu snapshot, ask counter), `test_pw_game_profile` (`[overlay]`, `DXVK_HUD`),
  `test_pw_wine_display` (`pw_input_switch_select`). The overlay module lives in `native/` (the `src/` core formats no
  text — `test_native_contract`). No new static title imports.
- `wine-ps5` (192 patches): **only** `ntdll.prx` (class 1082 and the menu sink; descriptor with the controller 1–3
  calls), `libvulkan.prx` (export `pw_gpu_busy_ns`) and `x86_64-windows/wow64.dll` (passes the class through) change. The
  class is a constant of the shared header, not a new name in `winternl.h` — a first version with the name in
  `winternl.h` changed the debug information of ~50 PE modules. `build-wine-ps5.sh` checks: the names
  `pw_wine_set_menu`, `pw_wine_menu`, `pw_wine_menu_queries` and `pw_wine_set_pad_at`… in `ntdll.prx` itself,
  `pw_gpu_busy_ns` in `libvulkan.prx`. A second build gave the same modules (§3).
- Host tests: `tests/test_runtime19.py` (class `Patch0056`, compiles and runs `test_pw_overlay` from the patch), pins in
  `tests/test_runtime_build.py` (series 0056, capability `overlay`, `pw_overlay_text.h` in the parser test).

## 2c. Build (A4: M1)

- `runtime_build.py title`: `eboot.bin` `31aef331b29e1534d5cfdf88fb30ee3b3e40f64d043a2c95dddcc76663bd561e` (fork 0042–0057,
  PW_BUILD_ID `cb331ec67014…`), two identical builds; replaces the A3 eboot (`4e6d9726…`). New fork test in the container
  `test_pw_base_layers` (`PW_BASE_DIRS` parsing, the path below `C:\windows`, a layer's file in any spelling, layer order,
  a path's owner, `pw_wine_prefix_base_dirs`, `pw_wine_prefix_layout`); extended `test_pw_game_profile` (`[prefix] base`,
  refusals, `PW_BASE_DIRS` in `[debug] env`). No new static title imports.
- `wine-ps5` (193 patches, series `12250bd4…`): **only** `x86_64-unix/ntdll.prx` changes (Wine 1083 in `file.c`; two builds gave the same module); the header
  `wine/ps5/files/pw_base_dirs.h` is staged into `dlls/ntdll/unix` (and into the configure fingerprint).
  `build-wine-ps5.sh` check: `PW_BASE_DIRS` and the message `wine-ps5: base layers=…` in `ntdll.prx`.
- `runtime_build.py components` + `template-overlay`: template `.19` `c11ebcda…` (1932 files = the 1920 of `.15`–`.18` + 12 fonts;
  `prefix-vcredist.reg` in `system.reg`, `prefix-fonts.reg` in `user.reg`; `template.json` → `thin`: 73 own files, 1859 layer
  files, 375,712,784 B), two runs gave the same zip. New downloads: `fonts-liberation_2.1.5-3_all.deb`,
  `liberation-fonts-2.1.5-LICENSE` (`runtime_build.py fetch`). `runtime_build.py` reads the package's `data.tar.zst` through
  `compression.zstd` (Python 3.14).
- Host tests: `tests/test_runtime19.py` (classes `Patch0057`, `Template19`), pins in `tests/test_runtime_build.py`
  (series 0057, capability `base_layers`, the template's registries).

## 3. Hashes

| File | SHA-256 | Notes |
| --- | --- | --- |
| patch `0054-ps5steam-a-memory-and-frame-guard-5.1-7.1-sound-and-.patch` | `6d4ebe72d3dd11affa682a7cad687690218fa28230f794e5f3d490e4fea810b6` | Wine 1078–1080 |
| RADV `0010-wsi-videoout-120-Hz-output-the-player-asked-for-stay.patch` | `b4d5808c734fc5bd9f79c11f9928b44606f0fd953483ab390015f07b9182c29d` | PS5_Mesa `01d7057` + 10 → `ddb399b`, archive `6326cd45…` |
| `eboot.bin` | `cf6dfdef71e8ce8f343337167e43acecb77d17209191246452f67977102a6972` | fork 0042–0054, two builds identical |
| `x86_64-unix/win32u.prx` | `accfeab9e40f6eb045ca8272025c4b3b5ed27b5edc0770b2fc57ce986ca72d2e` | Wine 1079/1080 |
| `x86_64-unix/wineps5.prx` | `aca9c3399ebf031a35bb3920038015cb9362e6119274bd05a5d359d4f277737c` | 7.1 in the driver |
| `x86_64-unix/libvulkan.prx` | `da70f0276acce4f4ee19544a1fc7520a0a0b0791b774cd3c46fdac4ad6572a71` | RADV 0010 |
| `x86_64-windows/mmdevapi.dll` | `368b9fec9a4f596a82f3dc42a3066f3f65a60b0b7c5edf4981c42fb24761425c` | Wine 1078, new in the package |
| `i386-windows/mmdevapi.dll` | `fb8917527b4f00ce1177048883cc0e6c704117d65d360b2d1979de349fbb6db1` | Wine 1078, new in the package |
| patch `0055-ps5steam-up-to-four-controllers-and-the-controller-a.patch` | `6f67783d1858e48d312380e0ab1d0b43696cc4e8a35730ca0c2daaf04988935d` | Wine 1081 |
| `eboot.bin` (A2) | `3e25be0569e53e6e930e1e5fc44ab3dfe069ac56d6a8af850de98e5a65a87cda` | fork 0042–0055, two builds identical |
| `x86_64-unix/ntdll.prx` | `3d4b80b97cca03fa704feacf39ac01f4bb14c6c4e1b8f4d9c1ffb37587a91f56` | sink: controllers 1–3 (0055) |
| `x86_64-unix/xinput1_3.prx` | `ed46fcf7af994e2098f45490d9ca0ee2fba5c140ad047a04e0eb0478a462b2b7` | DualShock 4 reports (1081) |
| `x86_64-windows/xinput1_3.dll` | `b673b3f09cb23f79e5625d106bc6a3c0a21232ee1ffcb9f6c4c2cd5319ce4c40` | DualShock 4 device (1081) |
| `i386-windows/xinput1_3.dll` | `5ab35fce78345fe04467703cc24736c048fe3938cc67823eb4788357413c9823` | DualShock 4 device (1081) |
| `x86_64-windows/dinput.dll` | `6332f4c2f1c37116c1437b040a5415c3c525f49a842e92371bdb6f203250bd45` | builds xinput's `unixlib.h` in (A2) |
| `i386-windows/dinput.dll` | `b8e343ecf5327cb3791396db78acac80e5d1738ab510f1b37a9d839247e520cd` | builds xinput's `unixlib.h` in (A2) |
| `x86_64-windows/dinput8.dll` | `791b9396eb68d9a24cc4cd07ef3af7edb4c070db75027dca3551e01a50d858f1` | builds xinput's `unixlib.h` in (A2) |
| `i386-windows/dinput8.dll` | `22c851f11992caa3abf5a3a35230b2fe1a54ebb4bb0b95c1ddf705b3c1e585d7` | builds xinput's `unixlib.h` in (A2) |
| `x86_64-windows/windows.gaming.input.dll` | `bb7ee4241d5617085bbe235af21df652cfb8df1e15bc2112e4ac97e73b1c0224` | builds xinput's `unixlib.h` in (A2) |
| `i386-windows/windows.gaming.input.dll` | `37d7b2b707c8a47b5d09300d2885cf9f45a5ae8cab8d7e3801b17fc2b6ac2f72` | builds xinput's `unixlib.h` in (A2) |
| patch `0056-ps5steam-an-in-game-menu-on-Options-Create-drawn-by-.patch` | `167520b89147cfc3c49e1117a0d9fb17ba1654428c116db052f6537f2412b8fa` | Wine 1082 |
| `eboot.bin` (A3) | `4e6d97266b8ddc6f0f4510cc56aebe4da0c3b10db70e51898e9414469b28cd5b` | fork 0042–0056, two identical builds |
| `x86_64-unix/ntdll.prx` (A3) | `43330ee16837b2b1c2215505cd6187dc96c964e3961dbde553a541bcfe70b844` | 1082, menu sink, descriptor |
| `x86_64-unix/libvulkan.prx` (A3) | `cebb64f923bb16a38ad8a76eb5ecb2132bd9d6126c480c7bd20583e8692bd888` | `pw_gpu_busy_ns` |
| `x86_64-windows/wow64.dll` | `f60d653da5c8a6b96805b55c4dc01665685c7f42a466fe91b6124da864b99dba` | 1082 |
| patch `0057-ps5steam-read-only-Windows-base-layers-for-a-thin-pr.patch` | `8c620c2f4c31beb0c66e21c6bd2e60b5d14bca56b6f043abe325bdd6e1873715` | Wine 1083 |
| `eboot.bin` (A4) | `31aef331b29e1534d5cfdf88fb30ee3b3e40f64d043a2c95dddcc76663bd561e` | fork 0042–0057, two identical builds |
| `x86_64-unix/ntdll.prx` (A4) | `c2d461fd9d152975e88b75bcfe6c768c3a6b1a41e2056bf511a9463d6041f560` | 1083: base layers |
| `ps5steam-template-0.2.0-ps5steam.19.zip` | `c11ebcda6741458ef3b1448718bb2333b37c32b057bd1964b90809d97b3b0d65` | 1932 files; `.18`: `a5294bc6…` |
| `fonts-liberation_2.1.5-3_all.deb` | `065c2ab1abc9108b17d401016dc594b79750904390f095845c93bb06e1153acc` | Liberation 2.1.5 fonts (OFL-1.1) |

Wine series: 190 patches, `c18bb77266eea8b1d1ee7120d98b083f538c64b233ab09cfb95c306968e0875b`; two `wine-ps5` builds gave the same modules.
After A2: 191 patches, `681afe0c4150d6494a290698e2940e3d4ce71ed8d60cd201cb84e95ca17bce53` (A2's modules in the table above).
After A3: 192 patches, `70abfc987cec45543ab171f7ef80449397db5328f199098fd8621ad446a4456f` (A3 modules in the table above).
After A4: 193 patches, `12250bd4d72aab0c73819fcad3cbfc8f1cec13366a6312f6354955574112e752` (the A4 module in the table above).
Every other module as in `.18`.

### 3a. The `.19` release package (release agent, 2026-11-15)

Order: `title` (again, `31aef331…` = the lock) → `wine-ps5` (again, series `12250bd4…`, the same modules) → `package`
(two runs, the same zip). RADV (`ddb399b`), the components and the `.19` template come from lane A's builds (A1, A4), unchanged.

| File | SHA-256 | Notes |
| --- | --- | --- |
| package `ps5steam-runtime-0.2.0-ps5steam.19.zip` | `25138959dfc1c54e91e101dc5c8ec7bca7a888ddb4d7452542971267b5a29ee8` | 2395 files, 786,804,133 B (zip 292,315,156 B); 544 component files; two runs identical |
| manifest `ps5steam-runtime.json` | `413b9409e4c89ea4dcebccba4534276bc0ca8d64da6679ad5bbd342cdda0e583` | 22 capabilities (`…vkd3d_env`, `memory_guard`, `audio_surround`, `refresh_120`, `players4`, `pad_playstation`, `overlay`, `base_layers`) |
| `eboot.bin` (release) | `31aef331b29e1534d5cfdf88fb30ee3b3e40f64d043a2c95dddcc76663bd561e` | fork 0042–0057 (= A4) |
| template `ps5steam-template-0.2.0-ps5steam.19.zip` | `c11ebcda6741458ef3b1448718bb2333b37c32b057bd1964b90809d97b3b0d65` | 1932 files |
| lock `UPSTREAM-0.2.0-ps5steam.19.json` | `ec0765c71b1b2edaf6d43337b78b1e38ceab8c4000420e7865f2d627e3c3b768` | copy of `third_party/prospero-win/UPSTREAM.json` in `.toolchain/runtime/package/0.2.0-ps5steam.19/` |

Deploy (in the morning, with consent; `--dry-run` first):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST
```

Rollback to `.18` by lock (package `93a14ed1…` and template `a5294bc6…` checked locally through `runtime_deploy.sources`):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.18/UPSTREAM-0.2.0-ps5steam.18.json
```
