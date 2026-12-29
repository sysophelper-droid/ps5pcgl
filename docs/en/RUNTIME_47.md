# Runtime 0.2.0-ps5pcgl.47 — release candidate for 1.5.2

[Wersja polska](../RUNTIME_47.md)

30 December 2026 · Previous release [runtime .46](RUNTIME_46.md) for 1.5.1. **Prepared for a local build.** The private DEATHLOOP driver still needs a level-transition trial. The final package, console result and release hashes are pending. The launcher uses the existing capabilities and five environment rows.

## 1. Changes since .46

| Patch | Scope | Change |
|---|---|---|
| 0181 | Title | Scheduling by executable, DEATHLOOP memory defaults and samples from the existing guard |
| 0182 / Wine 1321 | All PS5 games | Omit the exact name `.ps5steam` in directory listings |
| 0183 / Wine 1322 | Top Spin 4 Recomp, issue 21 | Back large shared sections on demand in ntdll and wineserver |
| DXVK 0008 | Shared 2.6.2-prospero3 x64 and x86 | DEATHLOOP memory queries and two optional limits |
| VKD3D-Proton 0008 | DEATHLOOP only | Skip blocked loading presents before acquisition and retry a device OOM once after releasing idle scratch |
| RADV 0026 and heap 0001 | DEATHLOOP only | Share reset command stream storage, measure live bytes and return idle mappings |

The Wine series has **322 patches**. SHA-256 of their concatenated contents in build order is `f5a16273c8400b2e3070b8a2d2d6eb219ff50e83d14a38695d70a83fc6c1ca97`. Rebuild `ntdll.prx`, `ntdll.prx.elf` and `wineserver.prx` together. The server exports `pw_wineserver_rex`. There is no new capability bit.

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

The private core requires Tier 2, scheduling, no FPS limit and four qualifying unsynchronised intervals. Only `VK_NOT_READY` before image ownership can skip a blit. Queue and latency signals still run. A 50 ms gap or drought restores ordinary acquisition. `PW_DEATHLOOP_LOAD=0` disables acceleration. The driver starts arenas at 16 MiB, grows in separate 4 MiB units and can return one idle non-top segment per normal sample. `PW_DEATHLOOP_HEAP=0` restores the old growth policy while retaining measurements. `PW_DL arena`, `PW_DL live` and `PW_DL host` overlap. Compare trends without adding them. `PW_DL pool` reuses the largest free block. Guard thresholds stay at 512/128 MiB.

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

## 3. Sources and build

0181 adapts Leonardo Lobato’s Playden prospero-win b4f240364 (LGPL-2.1-or-later). VKD3D-Proton 0008 independently implements observations from Playden PS5_Mesa b691dcd3d and ee4ab404 (MIT). RADV 0026 uses maps adapted in 0023 from e9b8b93. 0183 ports PC5 0270 / Wine 1129 from bornaradusin/PC5 `ad763b5612b4dbfc9c1c416f8d928b15b3dfa40b` (GPL-3.0). DXVK 0008 is Zlib. See `ps5steam-source/deathloop/NOTICE.txt` and `SOURCES.txt`.

A clean checkout needs the native RADV source export. `python3 scripts/radv_build.py build` uses `third_party/radv/UPSTREAM.json` and `docker/radv/build-radv.sh` to archive the SDK commit with Git. The offline build expects the exported file or an identical cached copy at `.toolchain/radv/1ba9874f4786/sources/PS5_PayloadSDK-611893fc25ef3e138f5bc2c90d829d8b58174cd2.tar.gz`. SHA-256 is `3b9dc1eade09e07180c7ae87cf2f5b6480f38fbd15e0196ba0bdc485154adaad`. The driver also verifies both source files. Doug Lea’s dlmalloc 2.8.6 (`malloc.c`, MIT-0) and Mihawk’s `mspace.c` (GPL-3.0-or-later) replace only `mspace.o` in a disposable copy. The runtime RADV volume from `python3 scripts/runtime_build.py radv` retains SDK 95c08f2, its mappings and wrappers. The two builds supply different inputs.

**Round four needs only `bash .local/runtime47-rc/driver.sh` after the previous full build.** Keep `USE_SPIN_LOCKS=1`, `MMAP_CLEARS=1` and `MLOCK_T dl_lock` in heap 0001. The pthread configuration called a NULL `pthread_mutexattr_init` at startup. The host checks the eight undefined symbols of the rebuilt PS5 object including `sched_yield`. The native 611893f archive differs. `build47.sh` compares directly with the runtime SDK object. With the native Mesa export and PyYAML available, the host also cross-compiles the stream, BO and platform files before and after 0026 and compares partial-link imports. The existing final `tests.test_runtime47_release.Inputs` step checks the linked private PRX for added undefined dynamic symbols and providers against the pinned stock `libvulkan.prx`. Both checks matter because a missing linker target may never appear in the final import table.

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
python3 scripts/runtime_build.py pin --derivation 'Base .1 with .47 overlay including DXVK 2.6.2-prospero3 0001-0008 on x64/x86, private pair outside template' --changed '0181-0183, Wine 1321-1322, DXVK 0008, DEATHLOOP vkd3d 0008, RADV 0026 and heap 0001'
python3 scripts/runtime_build.py verify
.toolchain/contract-python/bin/python -m unittest discover -s tests -p 'test_runtime47*.py'
```

On the build host `bash .local/runtime47-rc/build.sh` runs independent steps concurrently, with logs under `.local/runtime47-rc/out`. After one successful build, use `bash .local/runtime47-rc/driver.sh` for reviewed edits to RADV 0026 or heap 0001. It runs `prepare --driver-only`, rebuilds the driver, verifies reuse with `record --driver-only`, stages the pair, repacks both layouts and refreshes the lock copy. Wine, both titles, the core, DXVK and the template are reused.

If the driver changes before the first full build, refresh just its reviewed inputs with `python3 scripts/runtime47.py prepare --driver-only` before starting that build.

## 4. Package and app

`VERSION` is `1.5.2` and `packaging/sce_sys/param.json` carries `contentVersion` `01.005.002`. After acceptance, `bash .local/runtime47-rc/build.sh local-pins` runs `python3 scripts/runtime_build.py publish --sync-private-version` locally. It writes `dist/release/runtime-0.2.0-ps5pcgl.47/`, generates `src/runtime_pin_data.h` and sets `PS5PCGL_PRIVATE_RUNTIME_VERSION` in `src/runtime_prospero.h`. The local .47 headers from the previous candidate must be refreshed after the driver trial. Build the app only after this step. The app includes `pw.bin`. Complete the table from the final run and record the build ID and repeatability separately.

| Artifact | Bytes | SHA-256 |
|---|---:|---|
| `ps5pcgl-runtime-0.2.0-ps5pcgl.47.zip` (release) | — | — |
| `ps5pcgl-runtime.json` (release) | — | — |
| `ps5pcgl-template-0.2.0-ps5pcgl.47.zip` (release) | — | — |
| `template.json` | — | — |
| `pw.bin` | — | — |
| `eboot.bin` | — | — |
| `package.json` (standalone) | — | — |
| `package.json` (in-title) | — | — |
| `UPSTREAM-0.2.0-ps5pcgl.47.json` | — | — |
| `d3d12core.dll` | — | — |
| `libvulkan-deathloop.prx` | — | — |

## 5. Acceptance and rollback

**Console trial pending.** Start with the rebuilt private driver. Verify startup, the first playable frame and clean exit. Keep scheduling on, 4096 MiB, heap mode 1 and loading mode 1. Leave klogsrv off. Compare default pooling against a restart with just `PW_DEATHLOOP_CS=0` in the optional row. Keep the allocator constant. Reserve `PW_DEATHLOOP_HEAP=0` for a separate experiment.

Play the same save and route for at least 21 minutes, revisit areas, change level twice and reload. Record the end of loading, both sides of each BO drop and the return to play. Look for resets, reuse and declining capacity despite many live handles. Verify `mapped` on the CS line stays at or below 31,457,280 bytes. Compare total CS backing, arena used/free and segments, PRX minus BO, largest free block, fallbacks, `PW_DL retry`, loading time and frame gaps. Rising `recorded` with few resets would indicate ongoing retention of executable commands. Frequent misses or spikes around returns require review. Stop on a guard warning, NULL call, GPU stall, corrupt rendering or drops during gameplay.

Verify Alan Wake pack and font loading, Top Spin’s nine `TS4 view` records, gameplay and clean exit. Smoke-test another 32-bit and 64-bit DXVK game.

For a private install, restore app 1.5.1 with its matching .46 host and pins. For standalone rollback, the capability set is unchanged. With the app closed and the old package available, review the dry run first.

```sh
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5pcgl.46/UPSTREAM-0.2.0-ps5pcgl.46.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5pcgl.46/UPSTREAM-0.2.0-ps5pcgl.46.json
```
