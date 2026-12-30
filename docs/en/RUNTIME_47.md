# Runtime 0.2.0-ps5pcgl.47 for app 1.6.0

[Wersja polska](../RUNTIME_47.md)

30 December 2026 · Previous release [runtime .46](RUNTIME_46.md) for 1.5.1. Released with app 1.6.0 after the console trials of section 5. The launcher uses the existing capabilities and five environment rows.

## 1. Changes since .46

| Patch | Scope | Change |
|---|---|---|
| 0181 | Title | Scheduling by executable, DEATHLOOP memory defaults and samples from the existing guard |
| 0182 / Wine 1321 | All PS5 games | Omit the exact name `.ps5steam` in directory listings |
| 0183 / Wine 1322 | Top Spin 4 Recomp, issue 21 | Back large shared sections on demand in ntdll and wineserver |
| 0184 | Both title builds | Guard usable direct memory and contiguous requests, with a fast exit on measured exhaustion |
| 0185 | Both title builds | Mask individual Steam IDs in session diagnostics |
| 0186 / Wine 1323 | x64 and i386 | Retry a missing Authenticode issuer or root with nine legacy certificates |
| DXVK 0008 | Shared 2.6.2-prospero3 x64 and x86 | DEATHLOOP memory queries and two optional limits |
| VKD3D-Proton 0008 | DEATHLOOP only | Skip blocked loading presents before acquisition and retry a device OOM once after releasing idle scratch |
| RADV 0026 and heap 0001 | DEATHLOOP only | Share reset command stream storage, measure live bytes and return idle mappings |

The fork has **185 patch files** through 0186 and the Wine series has **323 patches**. The SHA-256 of the concatenated Wine patches in build order is `10b5fcc24e34c80f0379d6d519cd5252b34b54e4fc93d86a71ad1a51cb2264ec`. The existing .47 pins already cover the joint 1321–1322 rebuild of `ntdll.prx`, `ntdll.prx.elf` and `wineserver.prx`. The server exports `pw_wineserver_rex`. There is no new capability bit.

## 2. Behaviour and compatibility

**DEATHLOOP.** In an earlier trial the same save took about 202 s to load versus 440 s. That comparison changed two settings together. Later, 784 of 790 MiB of growth in driver memory outside live buffers tracked the platform heap. That measurement includes free space inside arenas. The new driver distinguishes used bytes from holes. The trial predates this allocator.

An omitted `thread_scheduling` defaults on for the exact case-insensitive basename `Deathloop.exe`, regardless of driver. An explicit `thread_scheduling=false` or `0` overrides the title marker. The app writes only true, so switching it off in the UI leaves the default in effect. With `PW_VK_DRIVER=deathloop`, the title supplies `dxgi.maxDeviceMemory=4096` and `PW_DEATHLOOP_LOAD=1`. A user `DXVK_CONFIG` replaces the entire default. Use one manual row in place of the optional locale.

| Manual row | Dedicated MiB | Local budget ceiling MiB | Reservation ceiling MiB |
|---|---:|---:|---:|
| Default or `PW_DEATHLOOP_MEM=1` | 4096 | 4096 | 2048 |
| `DXVK_CONFIG=dxgi.maxDeviceMemory=5120` | 5120 | 5120 | 2560 |
| `PW_DEATHLOOP_MEM=budget` | 5120 | 4096 | 2560 |
| `PW_DEATHLOOP_MEM=dedicated` | 4096 | 5120 | 2560 |
| `PW_DEATHLOOP_MEM=0` | 6144 | 6144 | 3072 |

Shared DXVK avoids a second prefix override and its cleanup on game or runtime changes. Both the driver and executable must match for the new query logging and split limits. Host tests run the same assertions on 0001–0007 and 0001–0008, including the 32-bit descriptor clamp, reservations, actual usage and the non-local segment. Usage may exceed budget. Test both rebuilt DLLs on hardware. DXVK 3, BeamNG’s private D3D11 and the Remedy pair retain their own pins.

The private core requires Tier 2, scheduling, no FPS limit and four qualifying unsynchronised intervals. Only `VK_NOT_READY` before image ownership can skip a blit. Queue and latency signals still run. A 50 ms gap or drought restores ordinary acquisition. `PW_DEATHLOOP_LOAD=0` disables acceleration. The driver starts arenas at 16 MiB, grows in separate 4 MiB units and can return one idle non-top segment per normal sample. `PW_DEATHLOOP_HEAP=0` restores the old growth policy while retaining measurements. `PW_DL arena`, `PW_DL live` and `PW_DL host` overlap. Compare trends without adding them. `PW_DL pool` still shows the largest free block. See 0184 for the guard decision.

**Alan Wake and other games.** Wine filters the exact, case-sensitive basename `.ps5steam` at any depth before caching directory results, including short-name searches. Opens by path and enumeration inside the directory still work. `steam_settings` stays visible. Recursive deletion can leave a nonempty parent. Long/short name conversion can fail. Restart with `PW_SHOW_PS5STEAM=1` to restore discovery. In the 32-bit Alan Wake replay, the pack search moved from write 37 to 28 in a 32-slot string ring and found the fixture pack. The ring can still wrap later.

**Top Spin 4 Recomp.** The exact basename `topspin4.exe` selects a 4608 MiB window starting at 64 GiB. One AMD64 pagefile section over 4 GiB through 64 GiB with plain `SEC_RESERVE` or `SEC_COMMIT` can have up to 32 views. Aliases share a zeroed 2 MiB grant per touched section offset. The charge remains until the last view and handle close. Helpers, children, files and images keep their existing paths. `PW_TS4_DMEM=0` restores the old path on restart, including its risk of stalling.

### DEATHLOOP command streams, round four

**What grew.** The corrected round-three trace `.local/deathloop/run47c/round3-0008.log` ends mid-run with heap mode 1, 4096 MiB and scheduling on. The table uses MiB except for time and counts.

| t (s) | Mapped | Used | Free | CS capacity | Command buffers | Modules | Shaders + pipelines |
|---:|---:|---:|---:|---:|---:|---:|---:|
| 30933 | 280 | 247.2 | 32.8 | 56.1 | 679 | 30.2 | 14.3 |
| 31211 | 588 | 541.2 | 46.8 | 223.3 | 1664 | 63.6 | 36.3 |
| 32234 | 948 | 830.9 | 117.1 | 498.6 | 2219 | 65.4 | 39.1 |

CS accounted for 442.6 MiB of the 583.7 MiB increase in used space (76%). At 32181–32188 live BOs fell from 6456 to 3223 MiB while CS stayed near 497 MiB. All arena samples reported zero trimmed. PRX minus BO ended near 1086 MiB versus 1402 in round two. Dividing `PW_DL host cmd` by 20,608 bytes (0x5080 in the previous driver) gives live RADV objects including recycled ones. CS bytes per object rose from 84.6 to 230.1 KiB on average. Internal streams, extra chunks and gang streams also contribute. The trace cannot recover individual sizes, recorded bytes or the idle fraction.

**Ownership.** VKD3D-Proton’s `command.c` moves pending handles to a LIFO list on allocator reset, keeps up to 256 per primary or fallback pool, frees the excess and calls `vkResetCommandPool(..., 0)`. The separate eight-entry primary pool cache on allocator destruction requires `recycle_command_pools`. This run logged an empty `VKD3D_CONFIG` and the game has no such default. Mesa’s `vk_command_pool.c` can recycle freed handles by level even with release flags. `radv_reset_cmd_buffer` resets the main stream and destroys the gang stream. In `radv_ps5_cs.c` the old reset freed earlier chunks but kept the last array, usually 80, 160, 320, 640 or 1024 KiB. Even 2219 starting arrays would cost 173.4 MiB.

**Policy and cost.** By default or with `PW_DEATHLOOP_CS=1`, the private driver borrows storage at Begin after any implicit reset. Reset returns every chunk immediately, even if the handle is never used again. The next size grows on demand. Eight consecutive successful recordings at most one quarter full reduce it to the smallest class covering twice their peak. Internal streams without Begin keep their original path. Recording, executable and pending commands keep exclusive storage through reset or destruction. Submission still copies packets to the ring.

All families share the PS5’s single hardware queue and one CPU pool. Up to 24 separate platform mappings of 1 or 1.25 MiB bound the pool at **30 MiB per process**, including empty slots. Larger packets and overflow use ordinary malloc and free. Active storage outside the pool and residual space in heap segments have no such cap. A hit takes one mutex acquisition and a scan of at most 24 entries. Returning a slot takes one acquisition. No packet copy or allocation on a warm hit. A single-thread arm64 host loop with 32 small streams per synthetic frame took about 0.84 µs for Begin, finalize and reset versus 0.27 µs with pooling off (six runs of 50,000 frames, two initial maps, no misses). This excludes packet emission, contention and real platform calls. Console frame cost remains open.

**Release.** Each normal BO sample, at most once per five seconds, ages empty mappings and attempts to return up to two still empty since the preceding sample. A drop of at least 512 MiB in sampled live BOs approximates leaving a level. That drop, a positive largest free block of at most 512 MiB or a failed ordinary BO allocation triggers a full idle sweep and one 4 MiB attempt per available arena in small mode. A busy arena is skipped. A failed unmap stays charged and reusable. The driver retries once after an actual return, preserving existing sparse and retirement handling. VKD3D 0008 can still release idle scratch and retry on device OOM. This core has no `vkTrimCommandPool` call. Explicit trim destroys Mesa’s free handles and drains empty mappings, as does a pool reset with release flags. No scan of live command buffers is needed for reclaim.

**Reading the trace.** `PW_DL cs` reports live `cmds` and `streams`. `capacity` equals attached `host cs` bytes. `recent` sums each live stream’s last finalized or reset word count in bytes, including earlier chunks and parked handles. `recorded` counts finalized bytes still attached. `mapped` includes the pool’s checked-out `busy` subset. Total CS backing is approximately `capacity + mapped - busy`. Arena totals already include these mappings. Compare deltas of `resets`, size-hint `shrinks`, `hits`, new `maps`, malloc `misses`, bytes `returned`, refused unmaps, driver `retries` and pressure-only `heap_returned`. `pressure` and `trim_ns` describe the sample’s sweep. Counters are sampled independently.

**Remaining memory.** Used space excluding CS was 191 MiB at 30933 and 332 MiB at 32234. Public modules ended at 68,537,320 bytes (65.4 MiB). Mesa’s `vk_shader_module.c` copies SPIR-V until the caller destroys the handle. With the identifier disk cache, VKD3D’s `state.c` can discard separate SPIR-V and keep `graphics.stages[i].module` on a graphics PSO for late variants. Fully dynamic PSOs drop the modules, as do paths that can recreate them from retained code. Compute frees its temporary module. The log cannot attribute every handle. RADV also copies stages for future graphics-library links on cache hits. New `PW_DL live gpl_modules` isolates those copies, overlapping `ralloc4k` for large allocations. Measure that overlap before considering deduplication. Keep caller-owned handles and the cache intact. Late compilation can still need them, and these totals changed little during play.

### Direct memory and the guard in 0184

**What the traces establish.** In `.local/deathloop/guard47/tavern-close.log` the largest block stayed at 528 MiB during play, reached 512 at the warning and was 64 in the next periodic sample. Frames continued. The closing frame gap was zero. The Wine run counter `dmem_failures=1` was already 1 early in startup and did not rise during the load. The final 6,029,280 KiB of Wine backing measures only part of the 12,288 MiB pool. No range sum was recorded. The replay tries both 768 MiB usable and true depletion at the same 64 MiB largest block.

In `.local/deathloop/guard47/deathloop-3loads.log` the two warnings coincide with 378 and 356 MiB largest. Subtracting Wine and PRX KiB from the pool leaves about 717 and 623 MiB unaccounted for. The next sample after 378 gives 324 largest and about 655 unaccounted for. Other owners, alignment, concurrent changes and fragmentation matter. The tests use 650 and 620 MiB as plausible **simulated** usable values. Both would clear the warning. Neither trace proves that an allocation would succeed.

**What needs a contiguous grant.** Paths below refer to the applied fork, the Mesa PS5 winsys and the pinned component patches. `tools/link_radv_prx.sh` exports `pw_radv_direct` for the shared and private drivers. Its eighth value is 1 in `wine/ps5/pw_radv_direct.c`. The guard checks the live export. A 32-bit GPU address window is a BO flag independent of the game's CPU architecture.

| Consumer and code | Minimum and upper bound for one physical range | Failure path |
|---|---|---|
| Shared RADV, `radv_ps5_platform.c`, `radv_ps5_bo.c`, RADV 0017–0021 | Page-rounded from 16 KiB, alignment at least 64 KiB and at least 2 MiB from 2 MiB up. Ordinary BOs through 2 MiB need one run. After a physical refusal, larger BOs can use up to 256 aligned ranges. Each can hold many 2 MiB pieces. The first attempt can be the whole request. `radv_constants.h` advertises `0xFFFFFFFC` bytes before rounding. | Release partial grants. Reclaim or wait for retirement, then retry. Device OOM on final refusal, host OOM for metadata. A stalled GPU can block a wait. DXVK `dxvk_memory.cpp` also retries smaller chunks and can return null. The game may exit. |
| All RADV variants, `radv_ps5_platform.h`, `radv_ps5_memory_alloc_replayable`, `wsi_common_videoout.c` | Window and replay allocations stay contiguous, from a page up to the request and available window. The window is 4 GiB, replay inside it uses 2–256 MiB. The ring is 16 MiB. A fresh five-buffer display set needs 10–160 MiB aligned to 2 MiB, 50 at 1080p. `native/pw_videoout_ps5.c` separately takes 48 MiB and a 64 KiB cursor. | OOM, invalid replay address or display initialization error. Sparse aliases do not create free backing. A new 4K set can fail with 64 MiB largest. |
| CONTROL Resonant and Alan Wake 2, `remedy/radv-0022`. DEATHLOOP, `deathloop/radv-0023` through 0026 and `heap-0001` | Both keep the same BO limits and add sparse reclamation. Driver heap segments require a single run, normally 16 MiB per arena. DEATHLOOP can grow in 4 MiB multiples, with 1 or 1.25 MiB CS mappings. Large grants depend on the request. | Retry after reclaim, then Vulkan error. CS pool misses use malloc. DEATHLOOP VKD3D 0008 can trim scratch and retry device OOM once. `vkd3d_allocate_device_memory` can return `E_OUTOFMEMORY`. |
| OpenGL through Zink, `zink_bo.c`, `bo_create_internal` and `zink_bo_create` | Slabs share Vulkan memory. Direct grants follow RADV's 16 KiB page through the same BO limits, with no separate physical allocator. | Cache cleanup and retry, then null. GL can report `GL_OUT_OF_MEMORY`. `ZINK_DEBUG_MEM` can abort. The available Mesa 1ba9874 source is a reference. The shipped 4778ff0 DLL contains the Vulkan entry and failure strings. Its exact source and every GL caller were not verified offline. |
| Wine views, `pw_wine_dmem.c`, `back` and `pw_wine_dmem_protect`, `pw_wine_dmem_ps5.c` | 16 KiB minimum and alignment. Each new uncovered run or fixed replacement can require the entire requested extent, with no smaller general cap. A small direct section takes up to 16 MiB, a lazy image fault up to 256 KiB and Top Spin 4 takes 2 MiB per touched offset. | `ENOMEM`, `STATUS_NO_MEMORY` or `STATUS_COMMITMENT_LIMIT` (Wine 1090). A failed fault can end the process. Only the bounded BeamNG title retries eligible read/write commits through 1 GiB in up to 128 parts, starting at 16 MiB and shrinking to pages (0146–0150). |
| Wine Unix heap, `pw_wine_heap.c` and upstream patch 0002 `heap_map` | 16 KiB alignment. A 1.5 MiB table, 1 MiB small spans, large mappings from 80 KiB through 4 GiB including headers and rounding. Each takes one run. | Prefer flexible memory below 256 MiB headroom within a 128 MiB spill allowance. A refused direct grant can also fall back. Final failure returns null. |
| Helpers, `native/pw_children_ps5.c`, `native/child/pw_child_dmem_ps5.c` and `pw_children_dmem.h` | One contiguous 2 MiB-aligned reserve slice at a time, 64–4096 MiB, normally 384. Child Wine grants start at 16 KiB, limited by remaining allowance, normally 1024 MiB per process, 1536 for the bounded renderer. | A short reserve stops refilling. The child tries the app pool then the system pool within its cap. Flexible view fallback defaults to 256 MiB. A helper can fail or exit. Admission and reserve relief still use largest. |

**Decision.** Once per second `native/wine64_main.c` reads the largest free block L. When the driver confirms support and the walk completes, usable memory U is the greater of L and the sum of whole 2 MiB pieces. Round each start up and each end down independently. Never add L twice. `src/pw_memory_guard.c` warns at U ≤ 512 MiB or L ≤ 256 MiB. The latter preserves Wine's spill margin. Rearming requires both readings to exceed their warning marks by more than 64 MiB for 30 seconds (0160).

| Direct memory at the default marks | When the guard requests close | Alt+F4 grace |
|---|---|---|
| U ≤ 128 MiB or L ≤ 32 MiB | After 10 seconds at the stop level | 5 s |
| Rapid fall to U ≤ 128 MiB | On the second consecutive drop of at least 64 MiB each, averaging at least 160 MiB/s over both intervals | 250 ms |
| Critical U ≤ 64 MiB | After 3 seconds of consecutive complete readings in this band | 250 ms |

Only the two emergency rules shorten the grace. Each requires U at or below `direct_stop` (128 MiB by default). A reading above 64 MiB resets the critical hold even if the ordinary stop continues. At one sample per second, four critical readings span three seconds. An incomplete reading or a gap over 2 seconds breaks both emergency histories. Profile marks apply to U and cap L's marks. Zero disables the corresponding mark. A zero direct stop also disables both emergencies.

The 32 MiB floor is twice Wine's 16 MiB small-section limit (`wine/ps5/memory/pw_small_sections.h`). At L = 64 MiB with ample U, Tavern can keep playing after a warning. A new display set is rare during play and can still fail, as can a large Wine view, helper refill or GPU mapping.

**Timing against .46.** With complete readings, 0184 cannot close earlier than .46 unless U itself is at or below the direct stop. Since U ≥ L, an ordinary direct stop also meets .46's limit on L. When several pools are low, .46 times one reason at a time and gives direct memory priority over flexible memory. A change in that priority restarts the flexible hold even if U keeps the direct stop clear.

**Loads and limits.** In the 4 seconds before the DEATHLOOP warning at L = 356 MiB, combined Wine and PRX usage rose by about 1.2 GiB. L was still 356 MiB a second later. By the next report PRX usage had fallen by about 1 GiB.

The host tests simulate U falling at 300 MiB/s for 4 seconds, staying at the bottom for 5 seconds and recovering by 1 GiB. The game stays open at 300, 200 and 140 MiB. At 100 MiB only the rapid rule can close the game during this load, and it fires on arrival. At 40 MiB/s the game survives the same five seconds at 100 MiB and recovers.

As in .46, a fall of 1 GiB in 5 seconds (about 205 MiB/s) can outrun the one-second sampler. After readings of 1024, 820, 614, 410 and 204 MiB, the pool can run out before the next reading. In the previous exhaustion incident the game crashed and the console kept running.

**Fallback and cost.** `native/pw_guard_direct.h` reuses the 16 KiB root query, searches disjoint spans and rechecks the root offset and size. Skipping subtrees smaller than 2 MiB avoids walking every crumb. The bound is 64 stack entries, at most two queries per candidate plus the recheck, 512 extra queries, 256 contributing ranges and a 1.5 ms budget per sample. No allocation, wait or module load. A kernel call in progress can overrun the budget. The old page walk in the archived .43 BeamNG run took a median 1026 µs over 162 samples at 512 calls. The 12-range Tavern model costs 25 extra queries. A stable largest block cannot rule out concurrent changes in other ranges. Measure frame gaps and the new walk on hardware. Above 1024 MiB largest, walk only on reports unless a profile mark or its hysteresis requires more. A failed clock, query, invalid interval, changed root or exhausted bound discards the entire sum. Missing driver support keeps the original largest-only marks and timing. A failed initial reading remains unknown. Resident, flexible and no-frame thresholds stay unchanged.

**Scope and rollback.** Shared RADV, Zink over RADV, DEATHLOOP and both Remedy games use the new rule when the loaded driver reports support. Budgets, placement, drivers and retries stay unchanged. BeamNG with `cef_budget > 0` keeps 0145 reserve relief, 0148 placement, 0158's 1024 MiB gate and partial budget result, marks, holds and normal exit grace. It ignores this rollback. For other games restart with one `[debug]` row `env = PW_GUARD_PIECES=0` to restore the previous decision. In Alan Wake 2's full five-row recipe use `PW_GUARD_PIECES=0+children` instead. The title consumes that row and restores the displaced `PW_CHILDREN=1`. An explicit helper setting wins. The switch requires a launch that forwards manual rows. Steam Online CEG reserves all five (`src/game_launch.c`). Remove the row to restore the default.

**Reading the trace.** `PW_WINE64 guard pool` reports on warnings, close and every 30th sample including the first. `usable_mib` is the measured value or fallback, `largest_mib` the original sample, `ranges` the contributing ranges, `wine_kib` and `prx_kib` independently sampled shares. Missing values are −1. Heap and live BOs are already included. `calls` and `us` measure the extra walk. `status` is 0 complete, 1 budget, 2 error, 3 moved or inconsistent, 4 unread, 5 no pieces, 6 disabled. `urgent` marks the short exit. `verdict` is 0 fine, 1 warning, 2 close. No identifiers. `PW_DL pool` retains the largest and component detail at that cadence. The overlay and session minimum use the guard input. A diagnostic walk above the pressure band does not affect that input.

### 0185 · Session privacy

The diagnostics writer masks each digit with `*` in its private batch before rotation and ps5log forwarding, outside both locks. It recognizes decimal runs of exactly 17 digits from `76561197960265728` through `76561202255233023` inclusive. Letters count as boundaries. Other numbers stay intact. The account field of `[U:1:n]`, `userdata\<accountid>` or `userdata/<accountid>` accepts one to ten digits through 4294967295. The directory match ignores ASCII case and accepts doubled backslashes in Wine traces. A bare account number is ambiguous and stays visible.

Wine, stdout and server readers already assemble lines across writes and reads. On forced 1023-byte cuts, each reader carries up to 20 bytes to the next record. Child output also handles the 511-byte boundary and the shorter tail ring. The writer sees text after conversion, including UTF-16 converted to UTF-8. Raw UTF-16 and arbitrary encodings are outside this filter. The session header, truncated records and closing message get the same protection. The emergency handler emits fixed labels and 16-digit hex fields only. It is unchanged. No new locks or allocations. The scan is linear and keeps byte counts. `pw_online_trace_line` still classifies the original child line before private logging discards free text. Process traffic, restart detection and game files are unchanged. Review other personal information before sharing a log.

On an arm64 host with Clang `-O2`, the scan alone took about 1.0 ms of CPU per 10,000 synthetic 128-byte records and 8.6 ms per 10,000 1024-byte records, with or without one ID each. These measurements cover 320 batches of 512 KiB per case and exclude formatting, I/O and console scheduling.

### 0186 · Authenticode

Metal Gear Solid V checks the signature of `steam_api64.dll`. The two supplied patches contain identical root arrays and engine code. Wine 1323 adapts Leonardo Lobato’s Playden 1051, `leolobato/prospero-win` commit `ced042091a73341542e4312579b320330566b4b2` (LGPL-2.1-or-later). PC5 0257 / Wine 1121 (GPL-3.0) served only as a comparison. The origin of the DER files from Microsoft’s root program is in `dlls/wintrust/codesign_roots.h`. Host checks compared all 8147 bytes with both inputs.

| Certificate | Valid through UTC | SHA-1 | SHA-256 |
|---|---|---|---|
| VeriSign Class 3 G5 | 2036-07-16 | `4eb6d578499b1ccf5f581ead56be3d9b6744a5e5` | `9acfab7e43c8d880d06b262a94deeee4b4659989c3d0caf19baf6405e41ab7df` |
| VeriSign Universal | 2037-12-01 | `3679ca35668772304d30a5fb873b0fa77bb70d54` | `2399561127a57125de8cefea610ddf2fa078b5c8067f4e828290bfb860e84b3c` |
| VeriSign Class 3 G3 | 2036-07-16 | `132d0d45534b6997cdb2d5c339e25576609b5cc6` | `eb04cf5eb1f39afa762f2bb120f296cba520c1b97db1589565b81cb9a17b7244` |
| VeriSign Class 3 | 2028-08-01 | `742c3192e607e424eb4549542be1bbc53e6174e2` | `e7685634efacf69ace939a6b255b7b4fabef42935b50a265acb5cb6027e44e70` |
| VeriSign Class 3 | 2028-08-02 | `a1db6393916f17e4185509400415c70240b0ae6b` | `a4b6b3996fc2f306b3fd8681bd63413d8c5009cc4fa329c2ccf0e2fa1b140305` |
| thawte Primary | 2036-07-16 | `91c6d6ee3e8ac86384e548c299295c756c817b81` | `8d722f81a9c113c0791df136a2966db26c950a971db46b4199f4ea54b78bfb9f` |
| Thawte Timestamping | 2020-12-31 | `be36a4562fb2ee05dbb3d32323adf445084ed656` | `6b6c1e01f590f5afc5fcf85cd0b9396884048659fc2c6d1170d68b045216c3fd` |
| GeoTrust Primary | 2036-07-16 | `323c118e1bf7b8b65254e2e2100dd6029037f096` | `37d51006c512eaab626421f1ec8c92013fc5f82ae98ee533eb4619b8deb4d06c` |
| GeoTrust Global | 2022-05-21 | `de28f4a4ffe5b92fa3c503d1a349a7f9962a8212` | `ff856a2d251dcd88d36656f450126798cfabaade40799c722de4d2b5db36a73a` |

The default engine runs first. Only a missing root or issuer for a PE file under `WINTRUST_ACTION_GENERIC_VERIFY_V2` with no custom engine or requested usage triggers a retry. The per-call collection combines system Root with an in-memory store through `hExclusiveRoot`. It requests code signing and keeps the normal image hash, signer and final policy checks. Nothing is imported into Root. Generic certificates, catalogs, crypt32, WinHTTP, Schannel and the TLS bundle keep their existing trust paths. None of the nine DER certificates is in the stock TLS bundle of 121 certificates. The audit checks its SHA-256 separately in both ZIPs.

Wine at the pinned revision reads the counter-signing date without authenticating it and can fall back to file creation time. The new retry checks the signed content digest and accepts a historical date only for a verified legacy RSA PKCS #9 countersignature bound to the primary signature, with timestamping usage and a valid chain at that date. Otherwise it checks at current time, including lifetime signing. There is no global expiry exception. Thawte Timestamping and GeoTrust Global were valid in 2015 and expired by 2026. Host tests use OpenSSL, a signed Wine test PE and simulated chain results. The retry does not backdate an RFC 3161 token. Windows equivalence for all policies, actual linked WinVerifyTrust calls and the MGSV file remain unverified.

## 3. Sources and build

0185 and the 1323 adaptation are LGPL-2.1-or-later. 0181 adapts Leonardo Lobato’s Playden prospero-win b4f240364 (LGPL-2.1-or-later). VKD3D-Proton 0008 independently implements observations from Playden PS5_Mesa b691dcd3d and ee4ab404 (MIT). RADV 0026 uses maps adapted in 0023 from e9b8b93. 0183 ports PC5 0270 / Wine 1129 from bornaradusin/PC5 `ad763b5612b4dbfc9c1c416f8d928b15b3dfa40b` (GPL-3.0). DXVK 0008 is Zlib. See `ps5steam-source/deathloop/NOTICE.txt` and `SOURCES.txt`.

A clean checkout needs the native RADV source export. `python3 scripts/radv_build.py build` uses `third_party/radv/UPSTREAM.json` and `docker/radv/build-radv.sh` to archive the SDK commit with Git. The offline build expects the exported file or an identical cached copy at `.toolchain/radv/1ba9874f4786/sources/PS5_PayloadSDK-611893fc25ef3e138f5bc2c90d829d8b58174cd2.tar.gz`. SHA-256 is `3b9dc1eade09e07180c7ae87cf2f5b6480f38fbd15e0196ba0bdc485154adaad`. The driver also verifies both source files. Doug Lea’s dlmalloc 2.8.6 (`malloc.c`, MIT-0) and Mihawk’s `mspace.c` (GPL-3.0-or-later) replace only `mspace.o` in a disposable copy. The runtime RADV volume from `python3 scripts/runtime_build.py radv` retains SDK 95c08f2, its mappings and wrappers. The two builds supply different inputs.

**Incremental build from 0184.** Run `bash .local/runtime47-rc/build.sh wintrust`. Repeat the command to resume. It verifies the old inputs with `python3 scripts/runtime47.py record --base-only`. The exact 0183 or 0184 receipt for Wine 1322 remains valid only for the 160 unchanged pinned modules. The new `wine-ps5 --wintrust-only` targets get a separate 0186 receipt under `patched/wintrust`. A full build uses one current receipt. The script rechecks completed steps by SHA-256 and rebuilds both hosts in order. The title builds also emit the unchanged child. DXVK, the private pair, GBE and the base template are reused.

The only Wine changes against 0184 are `x86_64-windows/wintrust.dll` and `i386-windows/wintrust.dll`. The lock pairs each runtime path with its template copy under `build.template.wine_pe_0.2.0-ps5pcgl.47`. Rebuild the overlay so the same DLLs reach `drive_c/windows/system32` and `drive_c/windows/syswow64` respectively. No wineboot. Both packages must be recreated. The audit checks 18 other unshipped outputs too, then compares all 1633 Wine paths in each ZIP and all 1934 template files against 0184 before pinning. Keep the local `.local/runtime47-rc/0184-files.json` for detailed diagnostics. Use a fresh prefix or refresh the old .47 base and prefix before testing. The version string alone cannot distinguish the two candidates.

**Driver-only changes after 0186.** Keep `USE_SPIN_LOCKS=1`, `MMAP_CLEARS=1` and `MLOCK_T dl_lock` in heap 0001. The pthread configuration called a NULL `pthread_mutexattr_init` at startup. The host checks the eight undefined symbols of the rebuilt PS5 object including `sched_yield`. The native 611893f archive differs. `build47.sh` compares directly with the runtime SDK object. With the native Mesa export and PyYAML available, the host also cross-compiles the stream, BO and platform files before and after 0026 and compares partial-link imports. The existing final `tests.test_runtime47_release.Inputs` step checks the linked private PRX for added undefined dynamic symbols and providers against the pinned stock `libvulkan.prx`. Both checks matter because a missing linker target may never appear in the final import table.

The following order assumes populated images, volumes, downloads, PE source checkouts and the base template. `prepare` runs the normal bump on a temporary .46 lock or validates the existing candidate. `record` checks Wine provenance, every shipped module, both DXVK architectures and the private pair before updating hashes.

```sh
set -eu
export PS5PCGL_RUNTIME_OFFLINE=1
python3 scripts/runtime47.py prepare
python3 scripts/runtime_build.py verify
python3 scripts/runtime_build.py wine-ps5 --jobs 3
python3 scripts/runtime_build.py title
python3 scripts/runtime_build.py title --in-title
python3 scripts/runtime04_pe.py dxvk-build --jobs 3
bash docker/runtime/deathloop/build47.sh all
python3 scripts/runtime47.py record
python3 scripts/runtime_build.py components
python3 scripts/runtime_build.py template-overlay
python3 scripts/runtime_build.py package
python3 scripts/runtime_build.py package --in-title
python3 scripts/runtime47.py audit
python3 scripts/runtime_build.py pin --derivation 'Base .1 with .47 overlay including wintrust.dll x64/i386 and DXVK 2.6.2-prospero3 0001-0008 on x64/x86, private pair outside template' --changed '0181-0186, Wine 1321-1323, DXVK 0008, DEATHLOOP vkd3d 0008, RADV 0026 and heap 0001'
python3 scripts/runtime_build.py verify
.toolchain/contract-python/bin/python -m unittest discover -s tests -p 'test_runtime47*.py'
```

On the build host `bash .local/runtime47-rc/build.sh` runs independent steps concurrently, with logs under `.local/runtime47-rc/out`. After one successful build, use `bash .local/runtime47-rc/driver.sh` for reviewed edits to RADV 0026 or heap 0001. It runs `prepare --driver-only`, rebuilds the driver, verifies reuse with `record --driver-only`, stages the pair, repacks both layouts and refreshes the lock copy. Wine, both titles, the core, DXVK and the template are reused.

If the driver changes before the first full build, refresh just its reviewed inputs with `python3 scripts/runtime47.py prepare --driver-only` before starting that build.

## 4. Package and app

`VERSION` is `1.6.0` and `packaging/sce_sys/param.json` carries `contentVersion` `01.006.000`. After acceptance, `bash .local/runtime47-rc/build.sh local-pins` runs `python3 scripts/runtime_build.py publish --sync-private-version` locally. It writes `dist/release/runtime-0.2.0-ps5pcgl.47/`, generates `src/runtime_pin_data.h` and sets `PS5PCGL_PRIVATE_RUNTIME_VERSION` in `src/runtime_prospero.h`. The app is built after this step and includes `pw.bin`.

Two full builds from scratch gave byte for byte identical packages, manifest, template and sums. The table describes the released files.

| Artifact | Bytes | SHA-256 |
|---|---:|---|
| `ps5pcgl-runtime-0.2.0-ps5pcgl.47.zip` (release) | 394004009 | `ab694373525f1bed5fcfc76dbd34c4ba7c9ecc4e26391879e16b07290a03b031` |
| `ps5pcgl-runtime.json` (release) | 527853 | `879f807427e28710f43e854ad5090fca47b1524eaaccaaefcdcbd171f492db12` |
| `ps5pcgl-template-0.2.0-ps5pcgl.47.zip` (release) | 151033200 | `a9e137d3e432cb5332c2197db1c72240258334d38781d6c181f17740e5ae0e2c` |
| `template.json` | 335979 | `3d0fd2eb078a47421fa7c3b47e51614f167aa1b193a61d621271a470f7d164d1` |
| `pw.bin` | 419455 | `b2c39f69c7f3b52782fcbd7207f2210ab1ba525b3376d8840e63ac31e4dbebc2` |
| `eboot.bin` | 414447 | `876f40f8e69d20e3ee40f091740c1f1b1abacb25aa1e8c79871c91964afa155e` |
| `package.json` (standalone) | 21754 | `d3c767fe6d0fb6c24c453b0a13ba2a7418f207cad5948475e6597a4a0a3fd5ca` |
| `package.json` (in-title) | 21833 | `fa984f991a62e35ad7a073cec7ed12950c36af0d72365d3f0c213d67560101bd` |
| `UPSTREAM-0.2.0-ps5pcgl.47.json` | 381371 | `a71ae77be89f3c9dd09111e6c1c7e6bd5d33fd7affc0d13d75f6f1015c87b5a3` |
| `x86_64-windows/wintrust.dll` | 1006599 | `106779a39783ed85cb07c04970d680979a36d7f4d57aac5a78c9aa673965d651` |
| `i386-windows/wintrust.dll` | 799534 | `dd21316bf644419ef2e5ef865275d9a053398ac68397ecaaf81ba1699aa42675` |
| `pw_child.elf` | 223528 | `ef32bd3a066437d4ca7b2fe0ae89403bcb6237e0a06c5ccb1901b70c27a42ebd` |
| `d3d12core.dll` | 5730304 | `b4db603bdb4b05fdb9e2249c20cded40e34e50dc0a357753713cf8b997aa5953` |
| `libvulkan-deathloop.prx` | 24752812 | `f457b7659d91d0b0a904252c9161ff7cb622852aedf9933f2476423c8488f0b6` |

## 5. Acceptance and rollback

**0185 and 1323 on console, not done yet.** The logs of the trials contained no Steam ID at all, masked or not. Use synthetic IDs at both ends of the interval and a number just outside it. Split writes across Wine, stdout and stderr. Check the header, rotated file, child, converted text, exit and Steam Online category codes locally. Compare frame times and drops during a 10,000-line/s burst. Check that the game receives the original input. With the new template, start MGSV using its original signed DLL. Run x64 and i386 signature probes with a trusted historical sample, an unrelated untrusted file and a modified disposable copy. Require the latter two to fail. Check that a TLS-only chain to one of the added roots still fails under the default engine.

**Longer 0184 check for other games.** On the matching rebuilt app, load the same Tavern save, play past the old ten-second close and compare the log before and after the load. Compare one restart with `PW_GUARD_PIECES=0`. Repeat the DEATHLOOP transitions and a Remedy reload. Check the first BeamNG map change against the old guard. Record U, L, range count, status, component shares, walk time, frame gaps and return to the launcher. Stop at a real pressure warning, repeated budget misses or a stall. Keep forced exhaustion in the host tests.

**Results of 30 December 2026, the set before 0184–0186.**

| Game | Result |
|---|---|
| DEATHLOOP, fourth driver trial | Three loads in one session of about 34 min, no failed allocation. Free at the peak 1496, 656 and 624 MiB, largest block 1192, 324 and 356 MiB. CS pool up to 31,457,280 bytes, PRX minus BO about 580–596 MiB, `split_fail=0`. The guard warned on the second and third load |
| Alan Wake | Starts and plays, 52–58 fps, normal exit |
| Ale & Tale Tavern | A new offline game works. After loading a save the largest block fell from 528 to 64 MiB and the old guard closed the game. This is the reason for patch 0184 |
| 18+ (OpenGL), Asterix & Obelix XXL (OpenGL), Death Squared (DXVK) | Work with default settings |

**Results with 0184–0186, app 1.6.0.** In Ale & Tale Tavern two saves were loaded. The lowest reading was 470 MiB of usable memory. A moment later the largest block was 48 MiB with 818 MiB usable, and the game went on. The guard only warned. A measurement took up to 0.4 ms. No warnings in Plague Inc: Evolved and the other trials.

**Still to check:** a DEATHLOOP change to another level (the log showed no full reload), the 0185 masking in a log, Top Spin 4 (nine `TS4 view` records) and Metal Gear Solid V with its original signed library. Fixes 0183 and 1323 are not confirmed on those games yet. For comparisons use `PW_DEATHLOOP_CS=0` (no shared pool) and, separately, `PW_DEATHLOOP_HEAP=0` (the old allocator), each as the only manual profile row.

For a private install, restore app 1.5.1 with its matching .46 host and pins. For standalone rollback, the capability set is unchanged. With the app closed and the old package available, review the dry run first.

```sh
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5pcgl.46/UPSTREAM-0.2.0-ps5pcgl.46.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5pcgl.46/UPSTREAM-0.2.0-ps5pcgl.46.json
```
