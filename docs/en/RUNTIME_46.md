# Runtime 0.2.0-ps5pcgl.46 — DEATHLOOP and Steam Online

[Wersja polska](../RUNTIME_46.md)

For app 1.5.1, following [runtime .45](RUNTIME_45.md). DEATHLOOP gets a private graphics driver and D3D12 core, faster process queries and two launch defaults. The **6 GiB memory budget and faster loading have been tested separately**. Their combination still needs a long play session.

> **Turn on "Thread scheduling" in the DEATHLOOP profile.** Without it the game can hang before the menu. The earlier warning about the klogsrv payload was most likely wrong ([DENUVO.md](DENUVO.md) §6). The measurements in the table were taken without it.

## 1. DEATHLOOP settings

Fork patch 0180 applies only to the exact basename `Deathloop.exe` (case-insensitive) with `PW_VK_DRIVER=deathloop` in the launch profile. The title adds each missing setting to the same Wine environment as the profile rows. The five-row limit and the app recipe stay unchanged.

| Setting | Default and overrides |
|---|---|
| `DXVK_CONFIG=dxgi.maxDeviceMemory=6144` | DXGI reports at most 6144 MiB of local video memory and caps the budget and reservation accordingly. A custom `DXVK_CONFIG` replaces the entire default, even if it contains only unrelated options. Include the cap in that value to keep it. |
| `PW_DEATHLOOP_LOAD=1` | Enables faster loading without turning on counters. Use `PW_DEATHLOOP_LOAD=0` for ordinary FIFO with the memory cap still in effect. `PW_DEATHLOOP_LOAD=stats` also requests counters as in 0178. An explicit `PW_SYSCALL_STATS` takes precedence. |

The ordinary session log records `PW_DEATHLOOP defaults dxvk_config=1 load=1` after Wine’s environment is set. Each 1 means the title supplied that default. A 0 means the profile already supplied the setting. The line contains no paths or setting values. Steam Online keeps its restricted log.

With SUD explicitly enabled, the usual four rows are `PW_SUD=1`, `PW_VK_DRIVER=deathloop`, `VKD3D_DEATHLOOP_TIER2=1` and `PW_SUD_FAST=31`. One manual row fits in place of the optional locale. With both overrides in the profile, the automatic fast mask can lose its slot. The private core accepts only `1` and `stats` for faster loading and also requires the game, Tier 2 switch, driver and absence of `PW_FPS_LIMIT`.

## 2. Measurements and the memory limit

The third .46 build predates 0180. An omitted setting in these runs was off.

| Run | Settings | Result |
|---|---|---|
| `run46r` | Faster loading, no cap | Level reached in about 130 s versus 155–170 s. The quiet phase took about 45 s versus 75 s. |
| `run46t` | Faster loading, no cap | 40–47 fps. In about 10 min free direct memory fell from 1238 to 122 MiB. The guard closed the game with `memory_direct`. Wine dmem stayed near 3.15 GB while GPU memory use grew. |
| `run46u` | 6144 MiB cap, ordinary FIFO | 17.5 min, no warning, normal `wine-exit` confirmed by the player. Free direct memory settled near 1.9–2.1 GB. Samples in MiB were 2548 → 2164 → 2051 → 1994 → 2010. |

Here the guard measures the largest contiguous block of free direct memory. Its default warning and stop thresholds are 512 and 128 MiB. The CPU and GPU share the pool. Reporting a smaller budget can prompt the game to keep fewer textures in memory. It neither frees allocations nor changes the reported current usage. The capped run retained enough headroom to justify this default. The two long runs also differed in loading mode, so they cannot isolate the cause of the growth or prove a leak.

Earlier measurements explain the other changes. The first build spent about 150 s on 2.62 million process opens. In `run46d` the same volume took about 2 s, with 2,619,701 IDs proven absent and zero pipe requests for those opens. The long loading stretch fell from roughly 320 to 80 s across several changes. During steady loading the caller spent 824 ms/s acquiring images, including 818 ms/s waiting for vblank. For all 3,905 sampled new fences, the worker published completion less than 1 ms after the first signal request. This pointed to display pacing as a source of delay. The later gameplay sample used 5.12 CPU cores, 73.8% of CPU time in the kernel.

## 3. Changes since .45

* **Wine and SUD.** Fork 0167–0179 adds Wine 1308–1320. The optional mask reduces the cost of fixed-size queries, yields whose return value is ignored and process timing calls. It skips a process lookup only for a proven empty ID. Bit 16 adds bounded 10 MHz performance-counter sampling, cycle timing for untimed shared waits and a shorter write-watch repair path. Timed waits keep native deadlines. Wine 1320 handles a refused guest system call under SUD when its number can be recovered unambiguously.
* **Graphics.** The x64 recipe selects `deathloop/d3d12core.dll` and `libvulkan-deathloop.prx` outside the template. VKD3D-Proton 0003–0007 limits the Tier 2 workaround to this game, moves eligible image acquisition to the caller and briefly polls new fences. RADV 0022–0025 counts visible memory once, reclaims idle sparse mappings using Leonardo Lobato’s Playden work and checks completion snapshots. The Remedy pair is unchanged. Set `PW_GAME_FIXES=0` to disable the automatic pair.
* **Presentation.** After eight qualifying light intervals the core can try up to 120 acquisitions/s. It discards an incoming frame only on `VK_NOT_READY`, before owning an image. Display remains synchronized to FIFO. Heavier work or two consecutive drops restore ordinary acquisition. The detector infers loading from timing, so check movies, audio and input if frames appear to skip.
* **Steam Online.** The launcher rechecks the executable. When SUD is requested, the title waits for successful registration before starting the Steam helper or running Windows code. Failed registration stops startup. Private child diagnostics retain numeric categories. Ownership and activation checks remain in place.

## 4. Open issues

**Marvel’s Midnight Suns still does not start.** The refused-call handler has not resolved startup. For DEATHLOOP, verify the combined defaults through extended play, repeated loads and a normal exit. Monitor the guard and check texture streaming. The Tier 2 workaround cannot supply all missing hardware features. If pacing breaks, use `PW_DEATHLOOP_LOAD=0` to return to the loading mode measured in `run46u`.

## 5. Release build

Start from the exact third-trial lock with the existing build caches. Run `prepare` once. The driver build must precede `round4.sh`, which rebuilds the core and copies that driver. `record` checks the new build provenance, all 160 Wine modules and both graphics binaries against the third-trial pins. The child loader stays pinned because it is built separately from the changed title code. `publish` stages the files locally and updates the app pin. Ship the matching `pw.bin` with the app.

```sh
set -eu
python3 scripts/runtime46.py prepare
python3 scripts/runtime_build.py verify
python3 scripts/runtime_build.py wine-ps5 --jobs 3
bash docker/runtime/deathloop/build.sh driver
bash docker/runtime/deathloop/round4.sh
python3 scripts/runtime46.py record
python3 scripts/runtime_build.py components
python3 scripts/runtime_build.py title
python3 scripts/runtime_build.py title --in-title
python3 scripts/runtime_build.py template-overlay
python3 scripts/runtime_build.py package
python3 scripts/runtime_build.py pin --changed '0167-0180, Wine 1308-1320, DEATHLOOP vkd3d 0003-0007 and RADV 0022-0025'
python3 scripts/runtime_build.py package --in-title
python3 scripts/runtime_build.py pin
python3 scripts/runtime_build.py verify
python3 -m unittest -q tests.test_runtime46 tests.test_runtime46_round2 tests.test_runtime46_round3 tests.test_runtime46_round4 tests.test_runtime46_release
python3 scripts/runtime_build.py publish
/usr/bin/python3 scripts/native_app.py build
```

| File | Size (B) | SHA-256 |
|---|---:|---|
| `ps5pcgl-runtime-0.2.0-ps5pcgl.46.zip` | 393391029 | `2b887812e2c35c4213e636cf853bf3733a14b03b42ab1d32fa826bdf33516058` |
| `ps5pcgl-template-0.2.0-ps5pcgl.46.zip` | 150526685 | `95fac3ebaa7a528eb302af5d26fea0cb59ccddad68f9d01b7cbcac2be44b6cb1` |
| `ps5pcgl-runtime.json` | 524915 | `dab4c86f719d76679ad533572d15f1a0d3e521acf189a9b43eb57239b7d1fe35` |
| `pw.bin` | 410383 | `3e5e6ad4b8e50184efa36d61dd019dcb3101fa66836ec75fea05c87482e3d646` |

Two builds of the title, the template and the package gave identical files. A fresh build of Wine and of the graphics pair reproduced the sums of the third trial. The release differs from the set used in `run46u` only in `pw.bin` (patch 0180), the manifest and the enclosed patch.
