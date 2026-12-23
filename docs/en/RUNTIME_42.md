# Runtime `0.2.0-ps5pcgl.42` — BeamNG.drive on PS5

[Polska wersja](../RUNTIME_42.md)

**Do not start BeamNG.drive. Risk of data loss on PS5.** After driving with patch 0137 the player
chose to return from Freeroam to the game's main menu. The PS5 froze. After restart the only
available option was a system software reinstall. The player recovered the console and lost data.
The cause of the system failure is unknown. The player returned to the menu once on patch 0142. The risk of data loss remains.

**Driving confirmed on Smallgrid.** On 19 December 2026 the player reached Freeroam with the default
Gavril D-Series and confirmed vehicle control. The trial used the local USB copy of 0.41.0.0 (build 332972),
app 1.4.8 `344f287038f6`, host .42 `212e6901ad36` and `wineserver.prx` with patches 1293–1294.
App and runtime versions stay fixed until release. Build IDs distinguish test iterations.
[Issue #8](https://github.com/sysophelper-droid/ps5pcgl/issues/8) remains open because earlier runs hung or
restarted the console. A later test also confirmed normal menu startup. First Drive on West Coast USA crashed.

## Direct Vulkan in BeamNG 0.41.0.0 x64

**On PS5, patch 0142 returned from Freeroam to the menu.** MainGEUI later ran out of memory during Rally. Patch 0143 has only been tested locally.

The engine handles [renderer selection](https://documentation.beamng.com/modding/programming/launch_arguments/).
With `-gfx vk` the main graphics path goes through `vulkan-1.dll`, WineVulkan, Wine's window
driver and RADV to VideoOut. It skips VKD3D-Proton's D3D12 translation. The game still uses Wine
and CEF. D3D12 also produces `vk_flips` records. The engine markers that distinguish the renderers
are `Vulkan render initialized` and `d3d12 render initialized`.

### Returning to the menu and Rally, 20 December 2026

**PS5, patch 0142.** PCGL 1.4.8 `2e1680469ac6`, .42 host `d683888af4a4`. Using the SSD profile
with Vulkan, six processors, Low and online features off, the player confirmed working Scintilla GTS
gauges, driving at Hirochi Raceway, returning to the main menu and starting Rally. The log contains
23,812 consecutive records. The frame buffers used 34,384 KiB of direct memory. The lowest free
flexible memory sample during the first drive was 43 MiB. No process starts hit the file limit.

| Event | Records | Outcome |
| --- | --- | --- |
| Leaving Freeroam | 10119–10172 | Renderer 2 exited with code 0. The game reached the main menu. |
| Rally selector | 10249–10337 | Free flexible memory fell from 208 to 0 MiB. The guard warned once. Four mappings of 0x401000 bytes failed with ENOMEM. One second after the warning 177 MiB was available. |
| Loading East Coast USA | 21245–21419 | The mapping estimate prevented two renderer starts at 119 and 123 files. The Scintilla GPS and gauges and the BX odometer reported errors. |
| Shutdown during Rally | 23590–23610 | 414 s after the warning MainGEUI reported `TS_PROCESS_OOM`. Renderer 3 exited with code `0xe0000008`. The game had 303 MiB of flexible memory free 168 ms earlier. |
| Return to PCGL | 23810–23812 | `wine-exit` with no close request from Memory Guard. |

The combined size of anonymous section views jumped from 262,044 to 643,892 KiB in 1.03 s when
the selector opened. Aliased views may count the same pages more than once. The burst coincided
with the UI transition. The records do not identify the owner or physical size of every allocation.
Renderer 3's first direct memory refusal (`dmem_refused=1`) was already reported during Freeroam.
The log cannot distinguish a per-process ceiling, a system refusal or an internal Chromium limit at
the final allocation.

**Patch 0143, host tests only.**

- For every game with `PW_CHILDREN=1`, including BeamNG, the title sums the title and helper
  estimates (`mmap` minus `munmap`). At 6,144 or more (75% of the 8,192-entry page-table pool)
  it refuses a new helper with reason `pages`. Failed calls and replacements can inflate this
  proxy. At the first Rally refusal the title alone reached 106,322 − 6 = 106,316.
  Wine 1299 counts live Wine views separately at index 12 of `__wine_virtual_stats`.
  The BeamNG title logs `PW_CEF views` for diagnosis only. Renderer reports use `mappings`
  for the guard estimate. A small view count cannot override a refusal.
- The BeamNG CEF 150 browser requests [low-end mode](https://raw.githubusercontent.com/chromium/chromium/150.0.7871.253/base/system/sys_info.cc)
  unless already configured either way. On Windows this lowers Chromium 150's default
  [discardable shared memory budget](https://raw.githubusercontent.com/chromium/chromium/150.0.7871.253/components/discardable_memory/service/discardable_shared_memory_manager.cc)
  from 512 to 64 MiB before other adjustments. This is a soft target. The x64 Windows default
  allocation block remains 4 MiB. Stage 7 adds bits 0x10 (added) and 0x20 (present).
  Renderer startup flag 0x10 confirms the option reached its command line.
- Each BeamNG renderer gets a default direct memory ceiling of 1,536 MiB instead of 1,024 MiB.
  The extra 512 MiB is a trial allowance after the early direct memory refusal. It may
  delay fallback to scarce flexible memory if the previous ceiling was the cause. It draws
  from the game's direct pool on demand and cannot replenish exhausted flexible memory
  or prevent a system refusal. An explicit profile limit takes precedence. Other helpers,
  reservation size and Memory Guard thresholds remain unchanged.
  Nonblocking `PW_CEF renderer` samples report direct usage in KiB and separate sticky
  `limit_refused` and `system_refused` flags.

The host tests exercised 100,000 view split and merge cycles, map replacements and failures,
the 6,144 threshold, rollback on allocation failure and CEF options. Peak usage in the selector,
renderer restarts and a full Rally stage remain unverified on PS5.

### Hirochi Raceway and Scintilla gauges on SSD, 20 December 2026

**PS5, patch 0141.** PCGL 1.4.8 `b0a0a52f5f93`, host .42 `9b842e9d2db7`, Vulkan,
six processors, Low, online features off. All 10,174 records were captured.
The engine initialized Vulkan in 2.78 s. The first present used family 0 with
`graphics=1 status=0`. The player confirmed visible output, continuous sound and
driving. From 50 to 70 s the audio counter advanced by 188–192 per sample.
Wine split the first three repeated scans of 16,848 entries into 317–550 turns.
The loading screen cleared at 295.2 s after presentation gaps of 94.2 and 63.8 s.

| Event | Free flexible memory | Files sampled |
| --- | ---: | ---: |
| Startup, record 993 | 307 MiB | 101 |
| Menu, record 1858 | 224 MiB | 196 |
| Vehicle list, record 2047 | 94 MiB | 409 |
| Configuration, record 2127 | 55 MiB | 495 |
| Loading the track, record 8881 | 0 MiB | 292 |
| Driving, record 10054 | 0 MiB | 248 |

Memory Guard requested shutdown after sustained pressure (10055–10057). The host
returned via `close-timeout` after five seconds. The MainGEUI termination followed
that request. The last guard sample still reported 3,582 MiB of direct memory available.
The ranking omitted 499 and 284 mappings in the two samples. Those gaps and cumulative
view counts preclude attributing the full decline to CEF or establishing a leak.

**Local changes in patch 0142.**

- Two private GDI frames of 1920×1200×4 bytes and VideoOut scratch match the 18,000
  and 16,384 KiB mappings present in both samples. The BeamNG host requests a
  process-lifetime direct allocation for these 34,384 KiB. Look for
  `PW_CEF frames_direct_kib=34384 status=0`. On refusal it uses the usual anonymous
  mappings. The host also drops the loading spinner's pixels after the first frame.
- Records 9091, 9126 and 9148 show 225, 235 and 233 files at renderer start attempts.
  For a fourth helper the threshold is 250 − 50 − 4×8 = 168. The failed client was
  `VehicleTex-@scintilla_gauges_screen`. Below that threshold, estimated mapping
  counts can still prevent a new process.
- Wine 1298 avoids both a cached descriptor copy and the extra server reference per
  view for unnamed client SEC_COMMIT shared memory objects in this profile. Section
  handles still support creating new views. Existing mappings continue to share data.
  Files, named sections, reservations and the server's own sections keep their original
  paths. The title clears any inherited `PS5PCGL_BEAMNG_SECTIONS` and sets it only for
  `BeamNG.drive.x64.exe` with both helpers and the CEF budget enabled. A profile's
  `[debug]` environment cannot supply this marker. Wine requires it for this optimization.
  The `wine-ps5: anonymous` line reports live section and view counts. If a removal would
  underflow a view or byte counter, Wine clamps it at zero and increments `underflows`
  without terminating the game.
  View sizes can count aliases more than once. `flexible_unranked_kib` sums bytes
  omitted by the ranking table.
- For the observed CEF 150 byte string API the browser proxy requests
  [renderer reuse](https://raw.githubusercontent.com/chromium/chromium/150.0.7871.253/content/browser/renderer_host/render_process_host_impl.cc)
  at two renderers and a 32 MiB [compositor tile budget](https://raw.githubusercontent.com/chromium/chromium/150.0.7871.253/third_party/blink/renderer/platform/widget/compositing/layer_tree_settings.cc).
  Explicit settings and site isolation are preserved. The budget applies to Chromium's UI
  and leaves the game's Vulkan memory unchanged. Stage 7 (0x01 and 0x02 added, 0x04 and
  0x08 present) does not prove reuse. A site may still require a separate process.

Host tests exercised allocation, mapping and release failures, 128 shared memory lifetimes,
and a second process writing after closing the descriptors. A comparison with 80 live views
after section handles closed retained 80 descriptors before and zero after. See the Rally section for the subsequent PS5 trial. Memory Guard and its thresholds remain unchanged.

### Black screen and audio interruptions on internal SSD, 20 December 2026

Patch 0140, PCGL 1.4.8 `5d5cbd537ed9`, host `61e9655edddd`, six processors,
Low and `-gfx vk`. The engine logged `Vulkan render initialized` at 3.23 s with
RADV 26.2.0. It created two successive 1280×720 B8G8R8A8Unorm swapchains with
three images each. The UI reached the online features prompt at 45.51 s.
The player saw a black screen and heard intermittent music. The PS button worked.
After closing PCGL the player opted out of online features in this installation.
The last samples showed 8,698 flips, 242 MiB of free flexible memory and zero
decommit, repair and reservation failures. Flip counts cannot confirm visible pixels.

**Display, Wine 1297.** VideoOut scales 1280×720 to 1920×1080. Mesa's
`videoout_surface_get_support` and `queue_supports_blit` check allowed a compute queue.
Only a graphics queue gets a scaled blit in `videoout_finish_create_scaled`.
A presentation on a compute-only queue can therefore flip unchanged display buffers.

The host sets `PW_BEAMNG_VK=1` in the BeamNG helper profile with a final `-gfx vk`
selection. Wine limits both Win32 and Vulkan surface presentation support to graphics
queues. Compute queues remain available for compute. A local replay of Mesa and Wine
conditions showed one missing blit across two eligible families before the change.
The remaining eligible family recorded a blit in the model. The previous log does not
identify the game's presentation family. The new `wine-ps5: BeamNG present family=…
graphics=… status=…` entry records the first present per family. The cause of the
observed black screen remains unconfirmed.

**Audio, Wine 1296.** From 50 to 70 seconds into the SSD session the flip and audio
counters slowed every other second. The ten slower samples averaged 45.3 and 142.6
increments respectively, the others 60.1 and 187.7. Previously only USB watches yielded
during large recurring directory scans. A long scan can recur every two seconds.

With `PW_CEF_BUDGET=1`, after an initial listing of at least 4,096 entries, recurring
scans on SSD now also yield after 128 steps or about 2 ms and resume after 10 ms.
The unstable file identity rule remains USB-only. Five repeat scans of 16,847 entries
on a Mac took one turn each (maximum 43.55 ms) before and 266 turns each (maximum
2.57 ms) after, including sorting and comparison. Initial listings, the final comparison
and individual system calls have no hard limit. The `wine-ps5: watch usb=0` log reports
work, peak batch and finish times in microseconds. The previous log lacks SSD scan
timings. Continuous audio on PS5 remains unverified.

### Archived PS5 measurements from 18 December 2026

Four distinct sessions of build 332972 confirm device creation on the PS5 GPU with RADV Mesa 26.2.0.
Copies of the same log from before and after restart count as one session. Times use the engine clock.
The presentation counter cannot establish visible output or count unique game frames.

| Host | Renderer startup | Last `vk_flips` | Outcome |
| --- | ---: | ---: | --- |
| .40 `aa924869e608` | 6.08 s | 77 | CEF launch refusals at 173 and 176 files. MainGEUI reported a launch failure. |
| .40 `aa924869e608`, sound off | 5.47 s | 33 | Refusals at 179 files, MainGEUI failure. The player reported a shutdown or restart after return. |
| Experiment `de4f3ace4b62` | 6.69 s | 307 | Refusal at four processes, MainGEUI failure. |
| Experiment `de4f3ace4b62` | 5.67 s | 600 | Five processes, metrics launch refused. Black screen and unresponsive controller. Incomplete log. |

### Comparison with .42 through patch 0140

- SHA-256 digests of eight files match across .40, .41 and .42. The runtime comparison covered
  `libvulkan.prx`, `winevulkan.prx`, `win32u.prx` and both x64 DLLs. The template comparison
  covered both DLLs in `system32` and `winevulkan.json`. The host, ntdll and CEF handling changed.
- [BeamNG requires Vulkan 1.3](https://documentation.beamng.com/support/troubleshooting/vulkan/).
  RADV source with the PS5 build flags declares API 1.4.354 and WineVulkan supports API 1.4.
  The game requested the same 8 instance and 27 device extensions in all four sessions.
  All appear in Wine's client extension lists. The PS5 driver translates
  `VK_KHR_win32_surface` to `VK_KHR_display`. Some RADV extensions depend on device configuration.
- RADV advertises `sparseBinding`, `sparseResidencyBuffer`, timeline semaphores, buffer addresses,
  descriptor indexing, subgroup operations, `robustBufferAccess2` and `robustImageAccess2`.
  The PS5 driver lacks full residency feedback in shaders (`has_sparse_prt=false`).
  Driver support does not establish that the game enables each feature. These findings cover SDR
  only. VR, HDR and optional effects remain untested.
- A USB profile test with a synthetic x64 executable, CEF 150 and `PW_CPU_CORES=6` exercises
  D3D12 → Vulkan → Vulkan with `breadcrumbs` → D3D12. The fork parser accepted each profile with
  a single `-gfx`. This test does not run the game. The Wine profile can retain D3D12 DLL overrides
  without forcing the engine to select the D3D12 renderer.

The evidence does not justify changing the default renderer. A performance comparison requires the
same runtime, map, vehicle, settings, CPU count and comparable cache state. Vulkan startup results
do not establish memory usage while driving or the safety of unloading a level.

## Failed decommits and a write fault loop in Wine 1295 (patch 0140)

**Host test result.** A 16 KiB PS5 page holds four 4 KiB Windows pages.
When a game uses Write Watch and an adjacent page is read-only, clearing the watch
bit can still leave the entire host page read-only. Wine reported success and
retried the same instruction.

The test runs Wine functions from both sides of the patch against a simulated host.
We stopped the original code after 10,000 retries with writing still disabled.
The patched handler opened the page for a single instruction on the first attempt.
Wine clears `VPROT_WRITEWATCH` only after the host accepts the protection change.
A refusal preserves the watch and returns an access violation without retrying.
A failed fixed replacement invalidates cached permissions. If a full-page decommit
fails, Wine returns an error and clears `VPROT_COMMITTED` and the cached protection
for the aligned interior, which may have lost its backing. A later `MEM_COMMIT` must
restore it. Partial edge pages keep their commit flags. Discarded data cannot be recovered.
These changes apply to all games using this PS5 Wine.

In the BeamNG profile the host records changes to `PW_CEF fixed_failed` (failed fixed
mappings), `decommit_failed` (failed full-page decommits) and `repair_failed` (failed
write-watch or hot subpage repairs). Counters can overlap. A failed fixed mapping can
also precede a successful file read through another path.

The last four samples from the Bolide drive show a steady 115 page faults.
None of the session's 48 `fault_top` records show the Write Watch bit set.
These records cover only the most frequent events. Capture stopped before leaving
Freeroam. We have no evidence that the loop occurred on PS5 or that this patch
prevents the system freeze.

## Releasing a level while keeping addresses reserved in patch 0139

In `unmap_area` Wine replaces views inside a reserved region with an empty mapping
(`PROT_NONE`). It calls `munmap` outside those regions. Patch 0138 corrected the latter path.
The last PS5 sample counted 16,517 calls to `mmap` and 6 calls to `munmap` in Wine. The counters
do not distinguish operations for the level, the menu and other work.

In a model with 5,303 blocks and a second thread simulating an allocation while rebuilding the menu,
the previous code released all physical blocks before reserving addresses again. The second thread
claimed the vacant range at the very first release. The reservation failed but the operation reported
success. The test controls the interleaving and does not measure its frequency on PS5.

With patch 0139 the allocator immediately attempts to reclaim the addresses without overwriting
an occupied range. It then returns the old physical blocks and moves the remaining table entries
once per operation. If reclaim fails the operation returns an error. Reuse requires a successful
reservation. With 64 outstanding conflicts the allocator rejects a replacement requiring another
slot before removing the view. This change applies to the shared Wine allocator.

In the BeamNG profile the `PW_CEF vm_mib` record reports direct memory usage and four counters.
`decommits` and `discards` count releases with and without a new reservation.
`reserve_failures` counts lost reservations and `missing` counts ranges still waiting for recovery.
These counters cover the game process. The separate `dmem_refused` signal comes from a helper.
A counter change alone does not establish a cause for a hang.

The two-thread test passed under ASan/UBSan and separately under TSan. The model also covered
partial overlaps, a full table, rollback after failed protection changes and 20,000 random operations.
The second thread could no longer claim the address in the reproduced scenario. No log was captured
at the time of the PS5 hang. This patch does not establish that the system failure has been resolved.

In a separate bulk release test with no competing claim, clearing all 5,303 blocks moved
337,398,072 bytes of bookkeeping entries in 5,302 calls before the change. The new code
moved none in that layout. These are synthetic copy counts, not frame timings.
The installer also verified the runtime and template and created a Wine prefix in an empty
directory on the host. The tests used local files only. No PS5 deployment or game run took place.

## Returning from Freeroam to the game menu and patch 0138

On build `44f18ef5d800` with host `eb112fdfbbda` and `PW_CPU_CORES=6`, the last local
log copy ends at record 4370. The game returned to `play` after pause and the radial menu.
Both renderers were still sending requests. Free flexible memory was 172 MiB.
The runtime reported 5,303 ranges and 3,645,408 KiB of direct memory. Collection reached
its sample limit before the player left Freeroam. No map unload, main menu return or failure
was captured. Returning to the menu in a running process differs from closing the entire
game through the PCGL overlay. The earlier Smallgrid exit log covers the latter path.

### Local reproductions

- On allocation refusal the helper ran diagnostics while holding the Wine allocator lock.
  Reading `__wine_ps5_fallback_stats` tried to acquire that same lock. Both a helper limit
  and a simulated system refusal timed out before reaching the flexible memory fallback.
  The allocator now only sets a flag. The helper sends it in the next report and the host logs
  `dmem_refused=1` once per process. This identifies a refusal regardless of fallback success.
- The runtime made two unmap calls for the same range, including a second call when the first
  failed. In the model this removed a mapping still present in the records.
  For all games, `__wine_ps5_munmap` now submits the whole range in one kernel call
  under the allocator lock if it intersects direct memory, including any intervening
  host pages. A refusal at the last region leaves the first region intact for retry.
  Only after success does Wine release backing, drop covered regions and update section
  references. Ordinary decommit retains a reservation.
- In the BeamNG profile the helper control thread and exit path skip blocking heap and direct
  memory statistics. The title loop uses `__wine_ps5_try_memory_stats`. If an allocator is busy
  it skips that sample and still reports available flexible memory. The six-processor profile
  filled all five environment slots. The host now defaults to `PW_SAFE_SUSPEND=1` for BeamNG
  with helpers and `PW_CEF_BUDGET=1`. An explicit profile setting still takes precedence.

Tests covered 1,000 refusals of each type, sampling during release, failed unmap and three
orders of releasing 5,303 ranges with the total size recorded in the log. Addresses and
ordering were synthetic. The discard fix applies to all users of the allocator and the refusal
flag to all helpers. The tests cannot establish which defect occurred in the missing tail of the session.

### Empty-directory install on the host

For patch 0138 we checked all 137 fork patches in both build orders.
The runtime suite reported 778 tests with 12 skipped and no failures.
A local test server supplied the actual .42 runtime and template archives to the installer.
It extracted 2,520 and 1,935 entries, verified digests and created a new Wine prefix from
the template. The test did not cover installation from ProsperoStore, launching on PS5
or returning from a running level to the game menu.

## Starting at the menu without forcing a map

On PS5 build `344f287038f6` we removed only `-level smallgrid` from the BeamNG profile.
We kept `-nocrashreport -gfx d3d12`, the `Bin64/BeamNG.drive.x64.exe` engine and helper processes enabled.
In this player's Wine prefix, in
`drive_c/users/prospero/AppData/Local/BeamNG/BeamNG.drive/current/settings/cloud/settings.json`,
we set `onboardingPopupShown` to the boolean `true`. This version of the game saves the same value
when the player skips the introduction. We preserved all other values including online service and telemetry choices.
This is a per-profile setting. The launcher does not automatically change other players' settings.

The game completed the transition to `menu` after 32.75 s. The player confirmed controller navigation and access to
Freeroam. Choose Freeroam for independent map and vehicle selection. The tested route
`menu.discover` → `firstDrive.onboarding` is a separate introduction with its own map and vehicle.

West Coast USA loaded after 134 s. When the Vivace digital instruments started, the host refused extra renderers
due to open file counts (212 and 221, `refusal=3`). The game reported that the process for
`VehicleTex-@vivace_gauges_screen` failed to start at 151 s. Spawning traffic also put pressure on direct memory
(142 MiB available at the warning, 164 MiB of free flexible memory).
The host returned via `close-timeout`, `left=0`, `pending=0`. The skip setting persisted after return.

## Freeroam and controller samples

The trial with app `52efa512f313` applied the game's Low preset and requested renderer reuse in CEF.
One renderer started. The game completed the menu transition at 28.96 s and reached
`menu.freeroamLevels` at 35.22 s. The player saw the map list but could not navigate it.
The console required a restart. Map and vehicle selection remain unverified.

The recovered log covers 364 s of host activity. The `inputs` counter reached 36 at 71 s of engine time
and stayed there. It counts posted keyboard and mouse events, including those mapped from the controller.
The game kept querying XInput. Vulkan counted 20,012 presentations. Neither measurement confirms
that the UI responded to the controller. Sampled free flexible memory stayed at or above 218 MiB.
There were no direct allocation failures or reports of renderer loss. The cause of the hang remains unknown.

Build `9ddf5d86bad8` drops forced `process-per-site` and `renderer-process-limit=1` for the CEF 150 byte string API.
Browser stage 6 only reports the presence of these switches (bits 1 and 2). Patch 0136 logs aggregate
`PW_WINE64 pad_stats` counters every 300 ticks in the BeamNG profile. The `fresh` field counts the first
connected sample and subsequent samples with a changed device timestamp. Empty reads, errors, system
interceptions and disconnected samples have separate counters. The record omits button values, device
timestamps and player identifiers.

### Repeat with two renderers

The PS5 ran app 1.4.8 `9ddf5d86bad8` and host .42 `2f1a04a1ba59` with the same Low profile.
We verified the digests of all ten app files, both host copies, the manifest and the Wine server.
CEF reported `0:6:00` and started two renderers. The menu opened at 31.78 s and the Freeroam
map list at 45.34 s. The player reported a frozen picture and an unresponsive PS button.
We stopped after this run.

The final live reading covered 2,700 native controller polls and 30,770 fresh samples.
No empty reads, errors, system interceptions or disconnects were recorded. Free flexible memory
was 215 MiB. There were no direct allocation failures or renderer errors before contact was lost.
The map list hang occurred with both one and two renderers.

After restart we recovered 2,393 consecutive records covering 121.46 s of host activity. Over about
70 s after opening the list, fresh samples increased from 30,770 to 77,947 without errors, empty reads,
disconnects or system interceptions. XInput queries increased from 1,132 to 5,281 and Vulkan presentations
from 1,157 to 5,307. Sampled free flexible memory stayed at or above 210 MiB. A changed sample timestamp
does not establish that the game received a particular button press.

In both Freeroam trials the CEF renderer with 27 threads went at least 5 s without sending a request
to the Wine server. The `PW_CHILDREN idle` record appeared 6.03 s after the list opened on the first run
and 5.93 s on the second. In the direct Smallgrid launch log only other helpers had such a record.
The host reports inactivity once per process. This record cannot establish whether communication
resumed or why the display and PS button stopped responding.

### Patch 0137 and CPU scheduling

The Wine server sets priorities for threads registered in its own process. A renderer thread registers
in a separate process. In the BeamNG profile the host defaults to `PW_THREAD_PRIORITY_CEILING=740`
for the game and respects explicit overrides. Only for a renderer in this profile, `pw_child.elf`
checks scheduling at Wine thread registration and selects `SCHED_RR` in the game's normal band.
It preserves lower priorities and policies other than FIFO and RR. It leaves the control thread alone
and reads back the result after a change.

Each `PW_CEF progress` record combines Wine requests, time since the last request, loader report count
and process CPU time. State 0 means no measurement, 1 means activity in the last 5 s and 2 means
a longer pause. The host reports transitions and every fifth sample. A value of `cpu_ms=-1` means
no CPU measurement. Registration counters `rr`, `fifo`, `other` and `errors` saturate at 255.
The `fifo` count describes the initial policy, so a successful switch can also increment `rr`
for that registration. Inactivity alone triggers neither shutdown nor restart.

### Patch 0137 trial on PS5

**The PS5 powered off near the end of loading. Do not start the game.** With app `44f18ef5d800`
and host `eb112fdfbbda` the player confirmed controller navigation for both map and vehicle selection.
The trial kept the same Low preset, D3D12 and two renderers at startup. Local checks covered 162 cases
with one skipped. We checked the 136 patches in both build orders and verified file digests after installation.

| Engine time | Event |
| --- | --- |
| 29.45 s | The game opened the menu. |
| 45.52–60.13 s | From the Freeroam list to Automation Test Track details. |
| 63.53–86.83 s | From the vehicle list through configuration to options. |
| 141.88–156.30 s | The game reported the map loaded, started spawning the Bolide and began the transition to `play`. |

Both CEF processes reported one registration each initially using FIFO. RR readback succeeded without errors.
During map selection renderer 3's request count rose from 65,931 to 80,827. Renderer 2 repeatedly returned
from state 2 to state 1. A five-second gap alone does not establish a hang. Scheduling changes and successful
navigation coincided in one trial. We could not establish whether thread starvation caused the earlier hangs.

During vehicle creation the host refused two additional renderer launches (`refusal=3`, 252 and 255 files).
Both existing processes continued to send requests. Between 161.84 and 187.17 s the Vulkan counter stayed
at 4,311. The last live sample showed 76 MiB of free flexible memory. The game did not confirm driving
readiness before contact was lost.

After power-on the runtime log ended at record 13,254 and the live capture at 13,318.
Together they cover a continuous interval through 187.17 s of engine time. The minimum free flexible
memory reading was 47 MiB. The records contain no allocation failure, renderer loss or explanation
of the shutdown. Both renderers had made requests within 301 ms of the final renderer sample.
Driving did not start in this trial.

### Driving after map selection in Freeroam

With the same app `44f18ef5d800` and host `eb112fdfbbda`, only the BeamNG profile was edited.
After a backup, `PW_CPU_CORES=6` was added to the game's environment. Wine reported 6 of 13 logical
processors to the game. This does not reserve physical cores. The profile kept D3D12, Low, helpers
and startup without `-level` or `-vehicle`. The launcher preserves the option on subsequent launches
and does not set it automatically for other profiles.

The player entered Freeroam. The game loaded Automation Test Track and the Bolide. The transition
to `play` started at 141.86 s. Presentation paused for 34.10 s and 71.74 s, then the loading screen
closed at 248.73 s of engine time. The player confirmed driving. Pause and resume also worked.
During the first minute after loading, samples showed 113–124 MiB of free flexible memory.
Between 10.89 and 59.74 s, the Vulkan counter advanced from 4,880 to 7,785 (about 59.5 presentations
per second). This measures presentations and does not count distinct game frames.

Two additional renderer launch refusals (`refusal=3`, 207 and 210 files) also occurred in this successful
trial. Both running renderers continued sending requests. The minimum free flexible memory reading
during loading and the first minute afterwards was 92 MiB. Differences in option selection and cache
state limit comparison between trials. We could not establish whether the CPU count change alone
prevents shutdown.

## Starting on Smallgrid

The profile used `Bin64/BeamNG.drive.x64.exe`, D3D12 and helper processes enabled. We kept
`-nocrashreport -gfx d3d12` and added the [game argument](https://documentation.beamng.com/modding/programming/launch_arguments/)
`-level smallgrid` to this profile. See the menu instructions above to undo this change.

In two earlier sessions the UI stopped on `onboarding` with `route_mounted_not_acknowledged`.
The recovered logs showed continuing engine activity, including 19,142 presents and 279 MiB of free flexible
memory in the last sample of the second session. A presentation counter alone cannot confirm an image on the monitor.
The cause of HDMI signal loss and unresponsive PS controls remains unknown.

With the updated profile the game selected `play`. The level loaded after 33 s and pickup creation started after 37 s.
Gaps between frames reached about 42 s. The loading screen closed about 134 s after engine startup.
Two renderers ran. The host refused one further renderer because of the mapping estimate (`refusal=6`).
Driving still worked. From 10 to 250 s after the loading screen closed, 49 samples showed 257–271 MiB of
free flexible memory. The Vulkan counter averaged about 59.8 presents per second over that interval.
The previous mapping failure did not recur. This result is limited to Smallgrid.

## Findings from the 2026-12-19 trial

On app 1.4.7 with [runtime .41](RUNTIME_41.md), the handoff from the root launcher to the engine saved its arguments
as player settings. The game waited for CrashRpt before its first frame. Manually skipping CrashRpt brought up
D3D12, but the menu stayed black. Four CEF processes started with full reservations. A request for a second renderer
exceeded the four-process limit (`refusal=1`, 98 files, no file refusal).
About 10 seconds later the first renderer exited with code `0x80000003`. The refusal and exception were separate events.
The renderer fault site is unknown. An earlier game-process exception in .40 at offset
`0x8e0ffec` followed a GPU process error. On .41, `beamng.log` confirms that the engine started shutting down
after losing the `MainGEUI` renderer (23.93 s). The later `NOTREACHED` in `browser_context_impl.cc` (line 145)
and the game process exception at `0x174697e` occurred during shutdown. The watchdog ended the stalled session.

## App change and hypothesis

The rule for `BeamNG.drive.x64.exe` beside `crashrpt.dll` adds a missing `-nocrashreport` even after handoff.
Explicit `-crashreport` opts out. Existing arguments stay intact. The rule also works without helpers.

Only in the engine profile with `PW_CHILDREN=1` and `PW_CEF_BUDGET=1`, once the title confirms its filter, the CEF
proxy asks Chromium to share a process within each site (`--process-per-site`) and disables
`SpareRendererForSitePerProcess`. The aim is to avoid an extra launch when all four slots are in use.
Whether the second request was for a spare or its refusal triggered the exception is unknown.
The proxy retains `--renderer-process-limit=1`. Lower player limits, memory and file thresholds and .41 supervision stay in place.

In the .40 trial without helpers, proxy code 02 indicates Chromium 138 or newer according to `cef_rule.h`.
The original CEF library on the USB drive reports `150.0.20.0` in its version resource.
From version 138, only in the browser process of the above profile, the proxy adds
[`--disable-site-isolation-trials`](https://www.chromium.org/Home/chromium-security/site-isolation/)
and merges [`SitePerProcess`](https://github.com/chromium/chromium/blob/main/chrome/common/chrome_features.cc)
into `--disable-features`, preserving existing entries and the 1023 UTF-16 unit limit. Code 09 indicates insufficient space.
A cross-site frame can require another process even with same-site sharing.
This experiment weakens isolation between sites in the game and still cannot guarantee one renderer, particularly with DevTools.

## Patch 0133 and diagnostics

The title sets `PS5PCGL_CEF_DIAG=1` after attaching the stderr filter (`diagnostics=1`). Only the renderer gets
`--enable-logging=stderr`, `--log-severity=error` and `--log-file=NUL`. The shared stderr filter keeps
`wine-ps5:` records (including SUD and address space status) and `err:` with an optional thread ID.
It masks sensitive arguments and preserves the `WINESERVER` tag required by the SUD refusal classifier.
Unhandled exception summaries retain the fault type and recognized code without addresses or paths.

Only codes from Chromium messages reach the session. `role=0 id=0` denotes the shared game and browser channel.
A positive `id` is the helper launch sequence number. The breakpoint marker identifies a renderer even with `id=0`.
Each reader allows 8 errors, 8 fatal errors, 4 breakpoints and one occurrence of each proxy code.
The session allows 64 such records across all readers and renderer restarts. At shutdown `suppressed=N`
counts recognized events dropped by the limits. Wine records do not consume this budget.

- For role 4, `flags` describes the arguments before the proxy callback. Bits 1, 2, 4 and 8 correspond to
  `--no-sandbox`, `--disable-gpu`, `--disable-gpu-compositing` and `--log-severity=disable`. On refusal compare `running` and `max`.
- `chromium=1/2` means ERROR/FATAL. `line` gives the source line number or 0 if unavailable.
  `reason=1…7` classifies message keywords as out of memory, GPU process, sandbox, shared memory,
  Mojo/IPC, CHECK or NOTREACHED. 0 means no match.
- Proxy code 11 confirms bounded mode. 12 indicates a renderer exception observer was installed, 13 that installation failed.
  The proxy saves module bases and `SizeOfImage` at registration. The observer compares ranges without the
  loader lock, fetches the current stderr handle and returns `EXCEPTION_CONTINUE_SEARCH`.
  For `break=1` (`0x80000003`), `module=1…5` identifies the real CEF library, ntdll, kernelbase,
  helper executable and kernel32 respectively. `rva` is the offset from the image base. `module=0` omits the offset.
- `census=0` with `reason=1/2/3` indicates waiting for the server, missing function or version below 2.
  `census=1` with `reason=0` confirms available data. On .41 the server reported ready about 52 ms after the first sample
  and later returned process data. Missing data does not advance the extra stall timer.

## Acceptance after separate approval

Check the engine handoff, a single `-nocrashreport`, the first frame and menu input.
Compare role 4 starts and refusals, reservation status and the order of Chromium, exception and exit codes.
A missing code cannot rule out a failure before the proxy callback. Check `readers=0`, `left=0`, `stop_drops`,
`pending=0` and launcher stability after return. Another game with helpers should emit no `PW_CEF`.

## PS5 trial on 2026-12-19

Runtime tests ran 774 cases with 11 skipped and no failures. The 225 launcher, proxy, PE helper and update tests passed.
A focused rerun covering CEF 150, the package and the version bump passed 57 tests. The upload transferred 1431.1 MB
and verified 22 executable files. Both the installed app and host matched their local SHA-256 digests.

The USB game launched directly via `Bin64/BeamNG.drive.x64.exe` with D3D12 and helpers enabled.
The saved arguments already included `-nocrashreport`. The generated profile contained it once.
This run did not exercise the handoff. The host reported `diagnostics=1` and `census=1 reason=0 version=2`.
All four helpers got full reservations. The renderer started with `flags=15`. Chromium requested another renderer
while `running=4 max=4` (98 files, no file refusal). The first renderer exited with `0x80000003` after about 13 s.
Neither proxy code 12 nor 13 nor a renderer breakpoint was recorded. The game's log reports loss of
`MainGEUI` after 27.62 s. The browser error on line 145 followed the loss of the renderer.

The menu was unusable. The host reported `vk_shown=33` before renderer exit and 36 during shutdown. The game returned via `wine-exit` with
`readers=0 killed=0 left=0 stop_drops=1`, `suppressed=4` and `status=0 pending=0`. The player confirmed
that the launcher responded after returning. These results do not establish that the refusal caused the exception.

### Second trial and rollback

Local app build `973f83a5aade` requested `--single-process` in the CEF 150 browser for the bounded BeamNG profile.
Proxy code 01 confirms the request. The GPU, network, storage and renderer helpers still launched.
Both runs refused a second renderer at four running helpers. The table measures elapsed time from the first
renderer start in each runtime log. The game has its own clock.

| Build | Second renderer refused | First renderer exited | Browser error, line 145 | Last `vk_shown` |
| --- | --- | --- | --- | --- |
| `3477dd0bfe58` | 0.727 s | 12.902 s | 14.552 s | 36 |
| `973f83a5aade` | 2.825 s | 16.770 s | 18.538 s | 35 |

The game reported loss of `MainGEUI` after 28.28 s. The renderer exited with `0x80000003` again.
The host returned via `wine-exit` with `readers=0 killed=0 left=0 stop_drops=1` and `status=0 pending=0`.
The experimental change was removed. All ten app files for build `3477dd0bfe58`, the shared .42 host
and the generated USB proxy matched their saved copies after rollback. Neither run located the renderer exception.
The next diagnostic should distinguish a missing environment flag from an unrecognized process type before relying
on renderer callback logging. Keep the four-helper limit.

## CEF 150.0.20 diagnostics and address space

Build `16f56deb4ea0` checks the process type before entering `cef_execute_process` and registers the
observer before Chromium calls back. The last live sample (record 1724) came after the fourth helper started and
the second renderer was refused. The console stopped responding and required a restart. The recovered file ends at
record 1628. Neither source establishes the cause of the console failure. The [public symbols](https://cef-builds.spotifycdn.com/index.html)
for this version have a different PDB GUID from the library on USB. They cannot reliably identify the exception site.

Each process emits `pcgl-cef150=role:stage:hex` at most once per stage. Roles 0–3 denote browser, renderer, another
helper or unknown. Stage 1 reports the host's stderr capability. In stage 2, bits 1, 2, 4 and 8 denote the capability,
a renderer callback, an empty callback type and availability of `has_switch`. Bits 16, 32 and 64 show which switches
CEF sees after the callback (`process-per-site`, `renderer-process-limit`, `in-process-gpu`). Stage 3 confirms the observer
(bit 1) and the CEF image range (bit 2). From `417d4fd8a01b`, stage 4 reports the bit width of the maximum application
address from `GetSystemInfo`. No argument or path is copied into these records.

[Chromium 150.0.7871.253](https://raw.githubusercontent.com/chromium/chromium/150.0.7871.253/DEPS) pins V8
`b1524991`. Its [Windows limit](https://raw.githubusercontent.com/v8/v8/b1524991aafc35dffd7787041401d8d1a7ce23d7/src/base/sys-info.cc) is the highest user address plus one.
[Initialization](https://raw.githubusercontent.com/v8/v8/b1524991aafc35dffd7787041401d8d1a7ce23d7/src/sandbox/sandbox.cc) rounds the software limit up to a power of two and takes
the lower of this and the hardware limit. The result must strictly exceed the [x64 sandbox size](https://raw.githubusercontent.com/v8/v8/b1524991aafc35dffd7787041401d8d1a7ce23d7/include/v8-internal.h)
of 1 TiB. Wine patch 1260 with `PW_PS5_VIRTUAL_LIMIT=1` reports `0xfc00000000` (1008 GiB).
That rounds to exactly 1 TiB and fails this check. A local replay using the fork's reporting function reproduced
the conflict. This explains a startup failure without proving the exact breakpoint location in the custom library.

For the BeamNG x64 engine with CEF 150 and helpers, the launcher now leaves Wine's 47-bit default in place.
It preserves `PW_PS5_HIGH_RESERVE_SHIFT=1`, explicit player choices, the four-helper cap and physical memory limits.
On PS5 the renderer reported `1:4:2f` (47 bits) and `1:3:03`. It exited with code 0 instead of `0x80000003`.
The engine had already reported `OnRenderProcessTerminated 4` for `MainGEUI`. In [this CEF revision](https://raw.githubusercontent.com/chromiumembedded/cef/a832838/include/internal/cef_types.h)
4 means `TS_LAUNCH_FAILED`. The host refused a second renderer at `running=4 max=4` with 97 files.
The later browser error at line 145 occurred during shutdown. The launcher responded after returning.

## Main menu and remaining memory issue on PS5

**1.4.8 GPU/RADV `344f287038f6` / .42, 2026-12-19, local test only.** The player confirmed that
the menu was visible and responded to the controller. The game was BeamNG.drive 0.41.0.0 build 332972
from USB, running `Bin64/BeamNG.drive.x64.exe` with D3D12 and helpers. Driving was not tested.
Earlier tests required a console restart. The USB notification changes described below were added after this run.

The earlier proxy recognized `--type=renderer` in Windows arguments but missed the corresponding CEF
callback string. This build checks for byte strings in CEF 150 before interpreting the program or process type
as UTF-16. CEF allows [different string representations](https://raw.githubusercontent.com/chromiumembedded/cef/a832838/include/internal/cef_string.h).
Stage 5 bit 1 denotes byte strings, bit 2 an eight-unit type. The browser reported `0:5:01`, both renderers
reported `1:5:03`. The proxy now uses byte strings for the browser service switches in this case
and leaves existing feature lists intact. The launch recipe also requests `--in-process-gpu` and
`--enable-features=NetworkServiceInProcess2` at engine startup, respecting player arguments.
These two changes were tested together.

| Session event | Result |
| --- | --- |
| Helper startup | Storage, two renderers, then metrics. No separate GPU or network helper. Four starts, zero refusals. Metrics exited with code 1. |
| MainGEUI | The local UI cache loaded at 39.41 s. The game reported the main menu at 57.21 s and UI ready at 57.34 s. No `OnRenderProcessTerminated` during startup. |
| Memory pressure | Flexible memory fell from 385 MiB to 29 MiB at the warning, then to 0 MiB while 5774 MiB of direct memory remained. Wine reported 48 failed mappings and shared memory error 12. |
| Shutdown | The overlay requested exit. Renderer 3 then exited with [Chromium out-of-memory code](https://raw.githubusercontent.com/chromium/chromium/150.0.7871.253/base/allocator/partition_allocator/src/partition_alloc/oom.h) `0xe0000008`. The host returned via `close-timeout`, `readers=0 killed=0 left=0 stop_drops=2`, `status=0 pending=0`. |

The late allocation failures are distinct from the earlier renderer startup failures. The samples do not establish which
allocations account for the entire drop. The next measurement should track live shared views and their sizes over time.
Cumulative view counts alone cannot establish a leak. The console restart has no confirmed cause.

## Where the memory went

Flexible memory ran out after about 126 s. Two samples 22.15 s apart showed a 44 MiB increase in a single group
of anonymous mappings. A previous run without renderers had a similar decline. Instrumenting the Wine server
separated directory reads from comparing snapshots and queuing notifications.

One scan of 16,847 USB entries allocated 82,022 blocks and freed 52,764. That left 29,258 additional allocations,
about 2.45 MiB of live data and 4 MiB of new heap mappings. The scan ran roughly every 2 s.
The next trial observed different file identities for 14,630 otherwise unchanged entries.
The previous code reported removal and addition for each such pair. Unread notifications stayed queued.

## Changes

- **0134 / Wine 1293** detects renumbering within a USB listing when it affects at least 32 entries
  and more than half of those matching by path, mode, size and modification time. That comparison uses
  names, type and metadata. It avoids pairing different names by unstable identifiers. A replacement with
  identical metadata can then go undetected. Notification storage is limited to 256 KiB per watch.
  On overflow the server discards the entire batch and asks the client to enumerate the directory again
  via the existing short-buffer path.
- **0135 / Wine 1294** splits subsequent scans of USB listings with at least 4096 entries in the `PW_CEF_BUDGET=1` profile.
  Each batch yields after at most 128 steps or about 2 ms and resumes after 10 ms. Only one scan can
  retain a single directory stream at a time. Comparison starts only after completing a listing.
  On both USB and SSD (Wine 1296), the server sorts and removes duplicate paths before
  comparison. Concurrent changes can still cause omissions. As in a full scan, the server
  skips failed `lstat` calls and inaccessible directories and truncates at `POLL_MAX_ITEMS`
  (200,000). Descriptor or memory exhaustion on `opendir`, a read or allocation failure,
  relocation or closure discards the pending listing.
  The initial scan, sorting, final comparison and individual system calls have no such time limit.

## PS5 observations

Tests used app 1.4.8 `344f287038f6` with the .42 host and a locally replaced `wineserver.prx`
and matching manifest. These measurements predate the repack of .42.

| Variant | Result |
| --- | --- |
| Instrumented baseline | 218 MiB left at 49 s. Closing from the overlay returned to the launcher. |
| Wine 1293 | 56 samples between 65 and 343 s showed 281–282 MiB free. Empty queue at scans 1, 16 and 60. Zero mapping failures. The player reported a frozen picture, an unresponsive PS button and intermittent music. After restart the recovered log showed that the presentation counter had continued rising. |
| Wine 1293 and 1294 | The last remote sample showed 289 MiB. The recovered log confirmed 279–280 MiB through 352 s. The player reported loss of controller input and picture, then no HDMI signal after changing monitor inputs. Both network services stopped replying. The cause remains open. |

## Verification

In the earlier trial before patch 0136, the 134 fork patches applied in both build orders. The combined .42 test run covered 270 cases, with three skipped and no failures.
Tests replayed 100 comparisons of 16,847 entries with 14,630 changed identifiers, exercised replacement, rename,
modification and queue overflow, and checked a sliced scan on a temporary filesystem including interruption and retry.
The repeated two-second music interruptions matched the old scan interval. We did not confirm a common cause.

## Current local .42 package

The hashes below describe the package **before the review fixes**. The amended patches
have only been tested on the host. The package and runtime pin remain unchanged.

App 1.4.8 `cbb548f9804f` pins the local .42 runtime with patch 0143. Compared with 0142, the host, CEF proxy,
helper loader, `ntdll.prx` and `ntdll.prx.elf` changed. The remaining 156 Wine files and
template kept their digests. One build pass without a reproducibility comparison.

| File | Size (B) | SHA-256 |
| --- | --- | --- |
| `eboot.bin (927e7d5dcc8e)` | 371439 | `d723b84b743c81a1d341bd0c8d2ce2c9575d8ad8a8350c37bbea22fe439ae824` |
| `pw.bin` | 372511 | `11d336f865af767354932a490eb514ae988f72fbaf741771147e38b340919c8b` |
| `pw_child.elf` | 206208 | `e8502b204fc1d830a7337e8dda7cb5f9a684d79342cf0db468bfe4ab505d75ed` |
| `ntdll.prx` | 902882 | `098e09fa3945eaf22528f7f020650550ffe81c113dc13a4b0c005ebb2abe3705` |
| `ntdll.prx.elf` | 1022404 | `cfa5e171d1001ef836228c683a0e482ea0cf0f602e52ad205fce93a4199d50e6` |
| `win32u.prx` | 2461586 | `6d133a74f77dbe0d853ec49d8aea2a299f148a5bc4ebdd0a9ac50ceb5d21c02a` |
| `wineserver.prx` | 804331 | `28f366344c8bb2f1cf2d6132869fa2b3f165633534ab483d8595e4230e4eb77d` |
| `ps5pcgl-runtime.json (in-title)` | 508429 | `f2981f9e8523fdab9b32a9139468bae316f1172aca6f73c381624adff076f4ff` |
| `package.json` | 21304 | `1843b3bc73976fd54757a07170568ac3fb1d6d642996f64c6e7115795649629a` |
| `ps5pcgl-runtime-0.2.0-ps5pcgl.42.zip (in-title)` | 374618416 | `abf5ad62abdef966a7bef23e47aa0f782c985ea6f1069f1d20aea059981072ad` |
| `ps5pcgl-runtime-0.2.0-ps5pcgl.42.zip (release)` | 374424604 | `a58ebf73af0efc23c91b066d240ac447748cc76c8b63ba433d6351f28e005b64` |
| `ps5pcgl-template-0.2.0-ps5pcgl.42.zip` | 150526684 | `70bcd6513f5ec3ddae822cf378946dcf88b98e7a5dea8703f4dab521f9d50def` |
| `UPSTREAM-0.2.0-ps5pcgl.42.json` | 325708 | `ab1fc47330ee54acddecd7735e8d3889b92e215e5785f53a3955868353c92141` |

## Rollback to 1.4.7 / .41

Close the game and app, then restore the .41 host together with the app from `dist/known-good/7c8ffc051aea/package/`.
Update the local deployment record to match. Both versions use the same capabilities, but the app
selects a specific runtime folder and both versions share the host.

```sh
lock=.toolchain/runtime/package/0.2.0-ps5pcgl.41-in-title/UPSTREAM-0.2.0-ps5pcgl.41.json
/usr/bin/python3 scripts/runtime_deploy.py --host "$PS5_HOST" --in-title --dry-run --lock "$lock"
/usr/bin/python3 scripts/runtime_deploy.py --host "$PS5_HOST" --in-title --lock "$lock"
```
