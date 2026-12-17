# GPU renderer: Vulkan (RADV) and the GPU probe (items 59, 60-GPU)

[Wersja polska](../GPU_RENDERER.md) · Verification: GPU_RENDERER_VERIFICATION.md

Work package WP-I of research/DESIGN_E_G.md. It is based on the report
research/GPU_RENDERER.md. Host evidence and the list of PS5 trials:
GPU_RENDERER_VERIFICATION.md.

## What was built

| Element | File | Role |
| --- | --- | --- |
| RADV build | `docker/radv/Dockerfile`, `docker/radv/build-radv.sh`, `scripts/radv_build.py` | Archive `libvulkan_radeon.ps5.a` (RADV+ACO+NIR, release without assertions), `libps5platform.a`, Vulkan headers, Linux builtins, linker script; everything from pinned revisions, in Docker |
| Pins | `third_party/radv/UPSTREAM.json`, `third_party/radv/PROVENANCE` | Revisions, checksums, licences; after a build the artefact checksums (`radv_build.py lock`) |
| Vulkan backend | `src/draw_vk.{c,h}` | Draws a `DrawList` (WP-H) from the same instance stream as `draw_cpu`; VK_KHR_display swapchain 1080p FIFO; glyph atlas; cover textures with LRU; "CPU raster, Vulkan present" mode |
| Shaders | `src/shaders/batch.{vert,frag}.glsl` → `*.spv.inc` | 1:1 port of the PS5_VKHomebrewUI batch shader (SDF), coverage glyph rule as in `draw_cpu` |
| GPU probe | `src/gpu_probe.{c,h}` | Animated test scene, time and memory measurements, `gpu.stage/gpu.failed` events |
| `--gpu` flavour | `scripts/native_app.py` | RADV link recipe (report §1.3), CRT with `ps5_fp_ieee()`, import checks |
| Tests | `tests/test_draw_vk.py`, `tests/draw_vk_harness.c`, `tests/draw_vk_fake.c`, `tests/draw_vk_lavapipe.c` | Fake Vulkan driver (ASan/UBSan), lavapipe in Docker, flavour compilation, link on the Mac |
| Item 60 | `src/ui_render.{c,h}`, `src/video_ps5.c`, `src/ui_screens.{c,h}`, `src/draw_vk.{c,h}` | 59.94 frames/s pacing of the `--gpu` flavour, screen transitions, frame and GPU memory measurement (`ui.renderer` codes 24/25/26) — section "Item 60" below |
| Item 60 tests | `tests/ui_render_harness.c` (`pacing`, `gpu_memory`), `tests/ui_screens_harness.c` (`transitions`, `transition-*` views), `tests/draw_vk_views_lavapipe.c` | FIFO model on a virtual µs clock, transitions on injected time, every view GPU↔CPU on lavapipe |

The default build (without `--gpu`) **does not change behaviour**: without `PS5PCGL_GPU=1`, `draw_vk.c`
and `gpu_probe.c` compile to stubs (`draw_vk_available()==0`, everything else returns `-1`/`ENOSYS`) and
reference neither Vulkan, RADV nor new `sce*` imports. The link path and objects of the default flavour
are the same as before the change.

## Building the RADV archive (Docker)

```
scripts/radv_build.py build      # image + archive → .toolchain/radv/1ba9874f4786/radv/
scripts/radv_build.py verify     # SHA256SUMS + PROVENANCE + pins
scripts/radv_build.py lock       # writes the artefact checksums into third_party/radv/UPSTREAM.json
scripts/radv_build.py headers    # Khronos headers v1.4.354 (host tests, no Docker)
scripts/radv_build.py glslang    # glslangValidator 14.0.0 built on the Mac (no CMake)
scripts/radv_build.py shaders [--check]
scripts/radv_build.py lavapipe   # draw_vk on lavapipe in the container, compared with draw_cpu
scripts/radv_build.py lavapipe-views [--dump DIR]   # every UI 2.0 view (139): draw_vk (lavapipe) vs draw_cpu (60, step 3)
```

- Image: `ubuntu:24.04@sha256:68ee2200…` (native `linux/arm64` on an Apple Silicon Mac; prospero-clang is
  the host clang with `-target x86_64-sie-ps5`, so PS5 objects do not depend on the container
  architecture). Tools: LLVM/Clang 18, libclc-18, SPIR-V LLVM Translator 18, SPIRV-Tools, meson 1.6.1
  (PyPI), glslang-tools, lavapipe. Exact package versions go to `packages.txt` next to the artefacts.
- Steps (`docker/radv/build-radv.sh`, reproduced from PS5_Vulkan `tools/setup-native-dependencies.sh`
  and `tools/build-radv.sh release`): fetch of three repositories exactly at the pinned commits
  (`git fetch --depth 1 origin <sha>` + `HEAD` check), installation of the fork SDK
  (`platform/tools/setup-sdk.sh`: release v0.42 with a SHA-256 check + fork headers + `libps5platform.a`),
  host tools `mesa_clc`/`vtn_bindgen2`, meson cross build with the options of report §1.2
  (`-Dradv-winsys=ps5 -Db_ndebug=true …`), Linux builtins from the Ubuntu package (two SHA-256 checks),
  export, `PROVENANCE.txt`, `SHA256SUMS`, source archives (`sources/*.tar.gz`, GPL requirement).
- The volume `ps5steam-radv-work` keeps the sources and build trees (a rebuild is incremental).
- **No project directory is mounted** into the container: the result is copied with `docker cp`, and
  the lavapipe test sources are streamed as tar through stdin. Mounting a folder under `~/Documents`
  waits for the macOS privacy consent and blocks *every* container start in Docker Desktop (observed
  2026-10-24, described in VERIFICATION).
- Pinned: PS5_Mesa `1ba9874f…`, SDK fork `611893fc…`, PS5_Vulkan `f410e67a…`, builtins
  `libclang-rt-18-dev_18.1.8-20ubuntu11_amd64.deb` (deb `e7077f4f…`, file `61002d0f…`).
  The archive is built with clang 18 (upstream uses 22) — matching our LLVM 18.1.8 and the SDK's libc++ 18.
  Clang 18 difference: on the PS5 target it overrides the visibility of `extern` declarations
  (`-fvisibility-externs-nodllstorageclass=default`), so Mesa's hidden weak entry points (NULL when
  not implemented) became weak dynamic imports the title converter cannot resolve
  (`no public SDK stub exports required symbol radv_EnumeratePhysicalDevices`). We therefore build with
  `-Dc_args/-Dcpp_args=-fvisibility-externs-nodllstorageclass=keep` (the newer clang behaviour); the
  link checks that no weak import is left in `.dynsym`.

## The `--gpu` flavour in `scripts/native_app.py`

`native_app.py build --gpu` (probe: `--gpu-probe`, implies `--gpu`; the same for `install`/`update`):

1. `radv_build.verify()` — missing or changed artefacts stop the build.
2. Flags of our objects: the existing ones + `-fdenormal-fp-math=ieee -DPS5PCGL_GPU=1 -DVK_NO_PROTOTYPES
   -isystem <radv>/include` (+ `-DPS5PCGL_GPU_PROBE=1`). Objects in `build/native/gpu/`.
3. CRT: a copy of `third_party/native-app/app_crt.cpp` calling `ps5_fp_ieee()` before `_init_env`
   (MXCSR 0x1f80, x87 0x37f — the console starts a title with FTZ/DAZ; RADV/ACO assume IEEE). The vendor
   file stays untouched (checksums in `UPSTREAM.json`), the patch is narrow and checked.
4. Link (`gpu_link`): `-T ps5-pie-unwind.ld -L third_party/native-app` (INCLUDE `ps5-pie.ld`, `__eh_frame*`
   symbols for libunwind), `--whole-archive libvulkan_radeon.ps5.a`, a group libc++/libc++abi/libunwind
   (SDK v0.44) + Linux builtins + `libps5platform.a`, `--wrap` of threads, `fclose/fflush` and the
   allocator, `--defsym=<f>=ps5_<f>` for libc functions a title does not get (the report's list +
   optional `localeconv strcasestr mkstemp readlink link symlink` when the platform defines them), a
   version script making them local, `--exclude-libs=ALL`, our `app-symbols.map`.
5. Post-link checks: `libSceAgc.sprx` and `libSceAgcDriver.sprx` in `NEEDED`; `localeconv` must not stay
   unbound; **no import may come only from `libkernel_sys.so` / `libScePosixForWebKit.so`** (it would be
   NULL in a title); no weak imports without a provider. The existing AppContent checks keep working.
   `SDK/target/lib` goes to `-L` (`libunwind.a` asks for `pthread` through a dependent-library specifier).
6. `native-build-info.json` gets a `gpu` section (revisions, archive checksums, size of `eboot.bin`).

Size: the GPU flavour's `eboot` is about **29 MB** (trial link of the whole application; CPU flavour
2.7 MB), `llvm-pie.elf` about 100 MB (debug information of the `debugoptimized` archive, the converter
does not carry it). The installer and updater embed the package in the ELF as C arrays — for the GPU
flavour that is about 30–60 MB of payload through pldmgr (to check at the trial; alternative: FTP to
`/data/homebrew/PPSA99587`).

In the probe flavour `video_ps5.c` is compiled with `-Dvideo_show_screen=video_show_screen_cpu`, and
`gpu_probe.c` provides `video_show_screen()`: the GPU probe first; a failure before the point of no return
→ the ordinary CPU screen (`video_show_screen_cpu`), which opens VideoOut itself.

## The `draw_vk` backend

API (`src/draw_vk.h`): `draw_vk_init`, `draw_vk_attach_display`, `draw_vk_frame`, `draw_vk_present`,
`draw_vk_frame_pixels`, `draw_vk_readback`, `draw_vk_texture_forget`, `draw_vk_stats`,
`draw_vk_shutdown`, `draw_vk_display_claimed`, `draw_vk_last_error`, `draw_vk_available` and the pure
helpers `draw_vk_scissor` and `draw_vk_compare`.

Order (report §2) and **the point-of-no-return rule**:

1. `draw_vk_init`: `MESA_SHADER_CACHE_DISABLE=true` (the default RADV cache lives in `/app0`, whose files
   our updater hashes), Vulkan 1.3 instance (`VK_KHR_surface`+`VK_KHR_display`), device
   (`VK_KHR_swapchain`, `dynamicRendering`, `synchronization2`), pipeline from SPIR-V arrays, frame
   resources, glyph atlas upload (`R8_UNORM`), **offscreen self-test**: a 128×128 scene (gradient, border,
   circle, capsule, triangle, RGBA image, text "Ąż") from the GPU compared with `draw_cpu` (max difference
   ≤ 16, mean ≤ 1 level). Any error → `-1`, everything released, VideoOut untouched: the caller stays
   on the CPU renderer.
2. `draw_vk_attach_display`: `vkGetPhysicalDeviceDisplayPropertiesKHR`, then **the point of no return**
   (`draw_vk_display_claimed()=1` before `vkGetDisplayModePropertiesKHR`, which in RADV opens VideoOut for
   the rest of the process), the 1920×1080 mode closest to 59.94 Hz, plane surface 0, swapchain
   `B8G8R8A8_UNORM`, FIFO, at least 3 images. An error after this step cannot open VideoOut again: what
   remains is the "CPU raster, Vulkan present" mode or ending the application. A failed attach releases a
   partially created surface, swapchain, views and semaphores, so it can be retried (the VideoOut claim
   stays).
3. Frame: 2 frames in flight (fence, acquire semaphore per slot, render semaphore per swapchain image),
   an instance buffer per slot (`max_instances × 96 B`, 768 KiB by default), texture staging
   `DRAW_VK_UPLOAD_LIMIT` = 8 MiB per slot (holds a 1920×1080 RGBA image; a larger image is skipped like
   a missing texture). Each run (`DlRun`) = scissor (pixel-centre rule as in `draw_cpu`:
   `[floor(e+0.5), …)`) + texture descriptor set + `vkCmdDraw(6, n, 0, first)`. The atlas is in set 0 for
   the whole frame. Blending: straight alpha (SRC_ALPHA/ONE_MINUS_SRC_ALPHA, alpha ONE/ONE_MINUS_SRC_ALPHA)
   — as in `draw_cpu`. The time of `vkAcquireNextImageKHR` is kept in `DrawVkStats.last_acquire_us`
   (item 60 pacing).
4. Textures: id → image (through the same `DrawCpuSources.lookup` as the CPU), formats `RGBA8`
   (identity), `XRGB32` (`B8G8R8A8_UNORM` + swizzle A=1, the `CoverView` buffer), `R8` (swizzle 1,1,1,R),
   linear clamp-to-edge sampler. LRU in bytes (max. 1024 textures); budget (item 60, step 5) = 1/32 of the
   free direct memory (`sceKernelAvailableDirectMemorySize` on the console in the GPU build,
   `DrawVkConfig.direct_free` in tests) within 32–96 MiB, 64 MiB when unknown (host); an explicit
   `texture_budget` wins. Textures used in the last 2 frames are never evicted; when there is no room or no
   staging the image is skipped in this frame (counter `texture_misses`), like a missing texture in
   `draw_cpu`. Out of memory in the driver when creating a texture (`VK_ERROR_OUT_OF_*_MEMORY`): the
   budget drops to half of the bytes held by the cache (not below 8 MiB, never up), LRU frees down to it,
   the texture is retried once; `ui.renderer 13` with `error` = −new budget in MiB (at most once per frame;
   negative because the positive code 13 of `ui_render` counts missing textures);
   `DrawVkStats.texture_budget/direct_free/texture_oom`. New content under the same id needs
   `draw_vk_texture_forget` or a new id (the `dl_damage` rule).
   O16 prepares textures referenced by the list once the frame slot is available. The pixel
   lookup, image, memory and descriptor allocation, and row copy into staging finish before
   `vkBeginCommandBuffer`. The command buffer records barriers and GPU copies before drawing.
   The frame keeps its 8 MiB staging cap and one submission with the existing slot synchronization.
   An image deferred by the staging cap schedules another frame even on a static screen.
   If submission fails, the new textures are removed from the LRU so they can be prepared again.
5. "CPU raster, Vulkan present": `draw_vk_frame_pixels` uploads a buffer in the `renderer.c` format (bytes
   R,G,B,A) into a texture and draws one quad with a nearest sampler → bit-exact result (lavapipe: max
   difference 0).
   Since 1.4.6 VideoOut reserves 8,294,400 B for the raster before the library workers start.
   On allocation failure at draw time it drops in-memory thumbnails and retries.
   Vulkan allocates on demand. On failure it borrows the current frame's texture staging
   after the GPU finishes (`ui.renderer 29`). Each borrowed frame and the first frame after
   recovery redraw in full. Losing both buffers ends the loop with `DIAG_VIDEO_MEMORY_FAILED`.
6. Error after acquiring an image: an empty submit consumes the semaphore and the image goes back through
   `present`, so the swapchain and semaphores stay consistent for the next frame or the CPU mode. A failed
   `vkQueuePresentKHR` (also in this path) or a failed empty submit can leave a semaphore signalled: after
   `vkDeviceWaitIdle` it is destroyed and recreated (if recreation fails, `begin_frame` retries it before
   the acquire). The `recover` test checks that after any single error in the frame phase the following
   frames succeed.
7. `draw_vk_shutdown` with a frame drawn but not presented presents it first (the image and semaphore are
   not destroyed while in use).

Memory: host bookkeeping through `memory_budget` (the structure, texture table, run set table ≈ 200 KiB);
Vulkan/driver memory is outside the managed budget (64–512 MiB) and reported in `DrawVkStats.device_bytes`
(lavapipe, 1080p offscreen: ≈ 51 MiB with the readback buffer and 2 × 8 MiB staging; on the console the
swapchain adds 5 × 10 MiB according to the report). Threads: one owner (the UI thread).

## GPU probe (`gpu_probe`)

`gpu_probe_run(config, report)`: atlas → `draw_vk_init` (self-test) → `draw_vk_attach_display` →
animated scene (`gpu_probe_scene`: background gradient, title and a Polish pangram, cards with a shadow
and focus zoom, a synthetic cover with rounded corners, an arc spinner, pad symbols ✕ ○ △ □, a star, a
rotated rectangle, a chamfered rectangle, a progress bar, a glow with clip and opacity, a frame counter,
the build) for `seconds` seconds → `cpu_frames` frames of the "CPU raster, Vulkan present" mode →
statistics → shutdown. After the first present `sceSystemServiceHideSplashScreen()` and `ui.renderer` (1).
Result: 0 — GPU frames shown; −1 — failure before the point of no return (the application goes on with the
CPU); 1 — failure after claiming VideoOut (the ordinary CPU renderer can no longer open VideoOut, the
application exits with code 1). A GPU frame error after the display was attached does not stop the probe:
the "CPU raster, Vulkan present" phase (`cpu_frames`) still runs and is reported (codes 44/45; if no GPU
frame was shown — hiding the splash and `ui.renderer` 2), only then result 1. That is exactly the fallback
path WP-J uses in this situation.

### Diagnostic codes

`gpu.stage`: `result` = code, `error` = value. `gpu.failed`: `result` = stage, `error` = `VkResult`
(negative) or `-errno`. Event `ui.renderer`: `result` 1 = GPU, 0 = back to the CPU (`error` = stage),
2 = CPU raster with Vulkan present after a GPU error (`error` = stage of the error).

| Code | Stage / meaning | `error` |
| --- | --- | --- |
| 1 | loading entry points (`vk_icdGetInstanceProcAddr`) | — |
| 2 | instance (display extensions) | VkResult |
| 3 | physical device (Vulkan ≥ 1.3, graphics queue) | VkResult |
| 4 | logical device, swapchain ext. | VkResult |
| 5 | pipeline, samplers, descriptors, shaders | VkResult |
| 6 | frame resources | VkResult |
| 7 | glyph atlas | VkResult |
| 8 | offscreen self-test vs `draw_cpu` | `-EIO` on mismatch |
| 9 | display properties (before the point of no return) | VkResult |
| 10 | modes (VideoOut open) — no 1080p | VkResult |
| 11 | plane surface | VkResult |
| 12 | swapchain and views | VkResult |
| 13 | frame (acquire, submit) | VkResult |
| 14 | present | VkResult |
| 15 | texture | VkResult |
| 16 | offscreen readback | VkResult |
| 17 | CPU frame (CPU raster, Vulkan present) | VkResult/-errno |
| 30 | probe start | 0 |
| 31 | atlas ready | KiB |
| 32 | `draw_vk_init` finished | ms |
| 33 / 34 | self-test: max difference / mean ×1000 | levels |
| 35 | display attached (point of no return passed) | ms |
| 36 | first present (since probe start) | ms |
| 37 / 38 / 39 | GPU frames / p95 / max frame interval | count / µs / µs |
| 40 / 41 | available direct memory before / after | MiB |
| 42 | RADV driver heap (`radv_ps5_winsys_heap_usage`) | MiB |
| 43 | Vulkan memory allocated by `draw_vk` | KiB |
| 44 / 45 | CPU-raster frames / p95 | count / µs |
| 46 | back to the CPU renderer | stage of the error |
| 47 | probe end | 0 ok, 1 error |
| 48 | swapchain images | count |
| 49 | uploaded textures | count |
| 50 | CPU raster p95, regular memory | µs |
| 51 | frames presented from staging memory | count |
| 52 | CPU raster p95, staging memory | µs |
| 53 / 54 | full frame from staging memory, p95 / max | µs |

For O15 the dedicated `--gpu-probe` replays the same 120 scenes with a regular buffer and with the current Vulkan staging slot.
It frees the regular buffer before the second pass. This exercises the fallback without exhausting the console's memory.
Compare 50 with 52 for clearing and drawing, then 45 with 53 for the entire frame including waiting for the slot, upload and presentation.
Both 44 and 51 must be 120 and 47 must be zero. The p95 buckets are 100 µs wide and saturate at 1 s. Use 54 for the longest frame.
Regular GPU builds do not run this benchmark. Timing on the console is pending.

## Item 60: 60 frames/s, screen transitions, GPU memory budget

Status 2026-10-30: **done and checked on the host, not deployed**; the criterion "every screen on the GPU at
60 frames/s" is confirmed only by the PS5 trial (list below, host evidence in
GPU_RENDERER_VERIFICATION.md §8). Earlier steps (measurement 18/19, texture
budget, view comparison on lavapipe) — research/GPU_RENDERER_60_PLAN.md
(Polish).

### What was already there (atlas, images, rounded shapes, shared scene)

Glyph atlas with Polish characters (`font_atlas`, R8, uploaded once), images/covers with rounded corners and
a texture LRU, 9 SDF shapes (rounded rectangles, shadows, capsules, arcs…), the shared scene description
`DrawList` drawn by `draw_cpu` (reference raster) and `draw_vk` (RADV). Every UI 2.0 view (139 today,
including 4 transition frames) is compared GPU↔CPU on lavapipe (both frames of every view, max ≤ 16, mean
≤ 1 level per channel).

### Pacing (`--gpu` flavour)

Until now the `video_ps5.c` loop drew at most every 32 ms (ceiling ~31 frames/s), and since the night of
2026-10-29 every 17 ms on Vulkan (≤ 58.8 frames/s — a repeated frame about once a second). Now
(`ui_render_frame_due/_wait_us/_done`, microsecond clock):

- **Motion on Vulkan** (scrolling, focus zoom, transitions; `UI_ANIMATING_MOTION`) follows a **fixed
  schedule with the period of the display mode**: `draw_vk` picks the 1920×1080 mode nearest to 59.94 Hz
  (it accepts ±1 Hz) and stores its `refreshRate` in `DrawVkStats.refresh_mhz`; `ui_render_attach` derives
  the period from it (`ui_render_period_us`: 59.94 Hz → 16 683 µs, 60.000 Hz → 16 667 µs; unknown →
  `UI_RENDER_VK_PERIOD_US` = 16 683 µs). The next frame at `due_us += period`; a late frame does not shift
  the grid, a frame late by a whole period (or the first one) re-anchors it. While the display really runs at
  the mode's rate, the loop produces as many frames as the display shows and the FIFO queue holds at most one
  frame ahead (latency 1–2 vblanks).
- **Full queue**: the frame fence waits for the GPU, not for the flip, so `draw_vk` times
  `vkAcquireNextImageKHR` (`DrawVkStats.last_acquire_us`). An acquire ≥ 2 ms (`UI_RENDER_QUEUE_WAIT_US`) =
  every image but the shown one queued (the display is slower than the schedule: clock drift). That only shows
  once (images − 1) frames are queued, so **the latency bound is (images − 1) vblanks** (3 images: 2, i.e.
  ≤ 36 ms at 59.0 Hz; 5 images: 4, ≤ 70 ms in the model). Once detected, the schedule skips one slot in each
  of the next `ui_render_drain_slots` = max(images − 2, 1) frames, which drains the queue back to one frame
  without an empty vblank (5 images at 59.0 Hz: mean latency 44 ms instead of ~49 ms). Texture uploads or a
  long list recording never count as a full queue. A tighter bound with 5 images would need a vblank/flip
  counter (e.g. `VK_KHR_present_wait`, `vkGetSwapchainCounterEXT`) — only if trial P1 shows more than 3 images.
- **A single input after idle**: at the earliest one period after the previous frame. **Ambient
  animations** (caret, spinner, indeterminate bar; `UI_ANIMATING_AMBIENT`) — every 32 ms as before. Retry
  (`EAGAIN`) — gaps of 4…64 ms as before.
- **CPU build unchanged**: CPU, `VULKAN_CPU` and legacy screens draw every 32 ms (the same thresholds, only
  in µs); transitions are off on the CPU. The `test_ui_screens` performance test (20 000 entries) is
  unchanged (ratio to the WP-H scene 1.03).
- The pad is polled before every frame; the loop sleeps at most 4 ms (`UI_RENDER_POLL_US`), less when a
  frame is due sooner.

### UI loop while idle and ~31 fps in windows (PEERS O7, 1.4.5)

The pad and keyboard are polled every iteration (about every 4 ms while idle). When the pad reports a button or stick
movement, or the keyboard reports an event, `video_ps5.c` syncs the model before processing input. Navigation gets the
row count and current menu rows from that snapshot. Focus follows a menu item if it still exists at a different index.
If the library shrinks and the clamped focus falls outside the fetched window, the loop fetches its new window in the same poll.
Before drawing, the loop derives the view request again. `UI_SYNC_DRAW` reuses the iteration’s sync if it matches the
current request, network state, language and bridge changes. The loop refreshes rows and focus from the same model
used to draw that frame. The order of the steps (pad, gate, keyboard, navigation, draw-time sync, frame acknowledgement) lives
in `src/ui_poll.c` and is host-tested (`tests/test_ui_poll.py`).

| State source | When the loop refreshes the model or frame |
| --- | --- |
| UI-thread changes | First sync, a new `UiViewRequest` (library window, details, storage, game updates, CDN), i18n generation, intents, editor text, notices, view or renderer changes. |
| Network and accounts | A new Steam revision or retry count. Every poll during sign-in, sign-out and library sync. Waiting for the Epic code or GOG LAN page also counts in the `IDLE` phase. Play rechecks the published Epic session at admission. |
| Downloads and installs | Running or stopping queue item, retry countdown, install and storage scans, offline installers, DLC options and listing, Steam size query. The manager snapshot also covers game update checks and CDN tests away from those screens. |
| Cloud, game launch, runtime and app | Cloud sync, post-session upload, retries for pending uploads, game preparation and launch, runtime check, download or repair, and app update check, install or rollback. |
| Game data and artwork | Local library scan, metadata search and matching, short and full descriptions, game-data and cache cleanup, bulk cover downloads, cover picker listings and previews, saving and restoring covers. Regular and large covers, settings state and the issue-report QR are checked separately every iteration. |
| Bridge worker | A queued or running job, or a result since the last sync. Covers favourites and preferences, language settings, storage, titles and profile summaries, profile editing, game files and languages, presets, Home tiles, SteamGridDB key, Reset Windows, and launch preparation, result recovery and cleanup. |
| Deadlines and clock | Toast and runtime result banner expiry, periodic storage refresh in the install dialog, system startup check and retry deadlines, and the name on the session result. Wall-clock seconds refresh visible Steam, Epic and GOG QR countdowns. |
| Animations and other asynchronous changes | Motion and ambient animations schedule frames through the renderer. Changes without a revision or a sampled busy state reach the model through the 16 ms fallback, checked at each poll. |

A manual Cloud result is saved as a toast before a retry or game launch can reuse the Cloud status slot. If the operation
was still running when sampled, the next attempt can use the slot once the bridge has read the result. A retry can
start as soon as the result is captured. Its outcome gets a separate toast, including consecutive failures. The loop
acknowledges each result after any shown frame, including one with draw-list errors. If the renderer reports none, the
bridge releases the gate itself after `UI_NOTICE_MS`, so later toasts and Cloud cannot wedge.

| Host measurement (20,000-entry catalog, 64-row window) | Before | After |
| --- | --- | --- |
| Syncs in a simulated idle second (250 iterations) | 250 | 62 |
| Syncs with ambient animation every 32 ms | 250 | 62 |
| Syncs in the active runtime download test (1.5 s) | 375 | 375 |

`idle_cost` measures about 6 µs per unchanged model sync and 1.5 µs per gated iteration (host, `-O2`).
`sync_review` records 41 identical runtime download progress frames (time and value, first at 20 ms).
In the no-activity case, a fallback-sampled change was drawn up to 12 ms later. `ui.renderer` code 27 records the model
sync count about every 5 s. Code 28 records UI-thread CPU microseconds when the system provides that measurement.

O7 host tests covered input after idle, runtime download progress and retrying a manual Cloud sync.
PS5 trials will check these behaviours and measure UI-thread CPU time while idle.

Ambient animation in a Cloud or install window uses a 32 ms interval (`UI_RENDER_CPU_FRAME_MS`). Code 18 measures
continuous drawing intervals (p50 about 32.1 ms), and code 24 also includes frames triggered by byte progress.
That produced 31.7–41.5 fps in the observed window. Vulkan motion continues on the display period.

### Screen transitions

`ui_screen_draw` remembers the view drawn last (`UiViewState.shown_view/shown_parent`); a view change starts
a transition at the first frame of the new view (`UiFrameInput.now` — injected time, so tests are
deterministic):

| Change | Transition | Duration |
| --- | --- | --- |
| new screen (Start → Library, Library → details, back) | opacity 0.35 → 1 and a slide 24 → 0 px upwards | `UI_TRANSITION_SCREEN_MS` = 180 ms |
| an overlay opens (menu, question dialog, Cloud, buttons) | opacity 0 → 1 (with the scrim) and 16 → 0 px, the parent underneath unchanged | `UI_TRANSITION_OVERLAY_MS` = 140 ms |
| an overlay closes (back to the view under it) | no transition (the parent was visible all the time) | — |

Curve: cubic ease-out (`ui_ease_out`, the same as scrolling). Offsets in whole pixels (glyphs land on whole
pixels), **no scaling** (crisp text on both backends). A transition reports `UI_ANIMATING_MOTION`, so on
Vulkan it runs at 60 frames/s; at the end the picture is bit-exact the same as without a transition. Only
`UiFrameInput.transitions` turns them on (`video_ps5.c`: backend `UI_BACKEND_VULKAN`); the CPU build and the
`VULKAN_CPU` mode switch views immediately as before (a full CPU raster frame takes 20–30 ms, a transition
would give 5–6 frames and delay the reaction). Golden pictures: `transition-library`, `transition-details`,
`transition-context`, `transition-confirm` (middle of the transition, CPU raster of the same list).

### GPU memory budget

| Resource | Limit | When memory is short |
| --- | --- | --- |
| Textures (covers, backgrounds) | 1/32 of free direct memory within 32–96 MiB (64 MiB when unknown), max. 1024 textures; LRU without the textures of 2 frames in flight | driver OOM: budget → half of the cached bytes (≥ 8 MiB), LRU frees, one retry; then 30 frames without new textures; after 600 frames without OOM the budget doubles up to its initial value; a skipped image = a missing texture (as in `draw_cpu`), never a frame error |
| Texture staging | `DRAW_VK_UPLOAD_LIMIT` 8 MiB per slot (2 slots) | a larger image is skipped |
| Instances | `max_instances` × 96 B per slot (8192 by default = 768 KiB) | the excess is cut and counted (`dropped_instances`, code 10) |
| Swapchain | FIFO, `max(minImageCount, 3)` 1080p images (unconfirmed on PS5 — code 26 in trial P1; probe 59 code 48) | — |
| Host structures | `memory_budget` (atlas 2 MiB, 2 lists 1.6 MiB, `draw_vk` tables ≈ 200 KiB) | creation error → CPU renderer |

`draw_vk_shutdown` releases everything (fake driver: 0 live objects and bytes; `memory_budget` returns to 0
— tests `oom`, `gpu_memory`, every `draw_vk_harness` scenario).

### Frame and memory measurement (diagnostics)

`ui.renderer` (`result` = code, `error` = value; aggregates only, no user data), every ≥ 5 s while drawing:

| Code | `error` | Expected on `--gpu` while scrolling |
| --- | --- | --- |
| 16 | frames drawn in the window | ~300 in 5 s of continuous motion |
| 18 | `PPPQQQMMM`: p50 and p95 of the present interval in 0.1 ms, the longest in ms (only intervals of continuous drawing) | `167167017` (p95 ≤ 175 = 17.5 ms) |
| 19 | `RRIIIPPPT`: p95 of list recording (0.1 ms), max instances/10, max runs, missing textures | R ≤ 20 (2 ms), T = 0 |
| 24 | `RRRRLLLWW`: frames/s × 100 of continuous drawing, intervals > 25 ms (a vblank without a new frame; an interval after a schedule slot skipped on purpose counts only above 25 ms + one period), acquires with a full queue | R ≥ 5900, L ≤ 3 (≤ 1 %), W small |
| 26 | `HHHHHII` (once, at `ui_render_attach`): refresh rate of the chosen mode in 0.01 Hz, swapchain image count | `599403` (59.94 Hz, 3 images) |
| 25 | `BBBTTTDDD`: texture budget, texture bytes, all `draw_vk` memory (MiB; only on change) | B 32–96, D stable after a few minutes |
| 13 | negative: new texture budget after OOM (MiB) | none |

On the CPU build code 24 shows ~3125 (32 ms) and L = every interval (> 25 ms) — that is expected. L only sees
present intervals: a frame repeated by a display faster than the mode (unknown to the schedule) does not show
in L — hence code 26.

### PS5 trials (morning, with the user)

Build: `python3 scripts/native_app.py build --gpu --log-host <Mac>` → `update --gpu --host <PS5>` (updater
~33 MB through pldmgr, confirmed in 59); logs with `make capture` (UDP :9022). Rollback: `update` with the
CPU build (without `--gpu`) or "Renderer: Procesor (CPU)" in Settings + restart.

| # | Check | Pass |
| --- | --- | --- |
| P1 | Tile start | `ui.renderer 1`, no black screen; record code 26 (mode and swapchain image count, cf. probe 59 code 48 = image count): `599403` expected, another rate or > 3 images → note it (latency bound = images − 1 vblanks) |
| P2 | Library: D-pad held for 10 s (grid scrolling) | code 18: QQQ ≤ 175, MMM ≤ 34; code 24: RRRR ≥ 5900, LLL ≤ 3; visually smooth |
| P3 | Every screen: Start/carousel, details (Information/Description), search, downloads, Settings, Accounts, Steam/Epic/GOG QR, "Game profile" and "Controls", Cloud dialog, launch screen | correct picture (Polish characters, covers, rounded shapes); in motion codes 18/24 as in P2 |
| P4 | Transitions: Start → Library → details → menu (□) → question dialog → back | smooth fade with a slide, no flicker and no "empty" frame; closing an overlay is immediate |
| P5 | 5 min of scrolling a large library | code 25: D without growth > 10 MiB between minute 2 and 5; code 19 T = 0 on a still view; no code 13 |
| P6 | "Renderer: Procesor (CPU)" → restart | `ui.renderer 3 error 2`, behaves like the CPU build (no transitions, code 24 ≈ 3125) |
| P7 | Game start → exit → application start again | the tile starts, VideoOut claimed again (`ui.renderer 1`) |
| P8 | CPU build (default) after the rollback | unchanged against `14d66c40c5c0` (no transitions, code 18 ≈ 330) |

Ticking 60 in `PROGRESS.md`: P1–P7 passed with evidence (build, date, values of codes 18/24/25).

## Decisions (WP-I)

- Ubuntu 24.04 arm64 instead of Arch amd64: native speed on the Mac, LLVM 18/libclc/translator packages
  available; the archive's compiler version = ours (18). Recorded in `PROVENANCE.txt`/`packages.txt`.
- Our own container script instead of running upstream `build-radv.sh`: pins come only from our lock
  (upstream pins a different SDK fork commit).
- SDK fork `611893fc` (the report's choice) — only to build the archive and `libps5platform.a`; our objects
  stay on SDK v0.44.
- RADV lock in `third_party/radv/UPSTREAM.json` (not in `toolchain.lock.json`, which does not belong to
  WP-I; the integrator may move the entry).
- glslang built on the Mac from the pinned source (14.0.0 = the version in the image), without CMake and
  without running scripts from the archive; the SPIR-V arrays are in the repository, the build does not
  generate them.
- No sanitizers in the lavapipe test (the image has no `libclang-rt-18-dev`); ASan/UBSan cover the harness
  with the fake driver on the host.
- RADV shader cache disabled (2 shaders, the self-test compiles them at start anyway).

## Item 60 acceptance (2026-11-01)

PS5 trials G1–G5 passed on build `9e2b6b94551e` (59.9 fps while navigating, p95 16.9 ms, 59.94 Hz / 3 images). From this day `scripts/native_app.py build|update|install` builds the GPU variant by default; `--cpu` is the fallback without Vulkan. Open observation: ~31 fps windows during background work (Cloud, installation). Details: `PROGRESS.md` item 60. Explained 2026-12-15 (1.4.4): it is the 32 ms pacing of ambient animation — section "UI loop while idle and ~31 fps in windows".
