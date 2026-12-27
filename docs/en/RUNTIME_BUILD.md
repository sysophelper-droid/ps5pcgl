# Windows game runtime artifacts — prospero-win, prefix template, gbe_fork, Lapy (WP-K)

[Polska wersja](../RUNTIME_BUILD.md)

Status 2026-10-25: fork title, Lapy helper, gbe_fork DLLs, runtime package and prefix template
**built and checked on the host** (the template was copied by the WP-F console code). None of it
has been run on the PS5 yet — trials in RUNTIME_BUILD_VERIFICATION.md.

Current runtime version: **`0.2.0-ps5steam.3`** — native DualSense: the game sees the controller as a
DualSense connected over USB (`054c:0ce6`: touchpad, gyroscope and accelerometer, PS buttons,
light bar and adaptive triggers when the game drives them) after `[input] mode = dualsense`.
Release v0.2.0 + fork title with patches 0001–0005 (new: 0004 = PC5 0004 “dualsense mode”, 0005 =
our light bar and trigger effects) + Wine modules rebuilt from v0.2.0 + #688 + the fork patches:
`ntdll.prx`, `xinput1_3.prx` and the PE modules `ntdll.dll`, `xinput1_3.dll` (i386, x86_64), `wow64win.dll`
(x86_64). Details: section [DualSense](#dualsense-0200-ps5steam3-pc5-0004).
The Wine diagnostic log (`[debug] winedebug`, 2026-10-26) **does not require a new version**: it is a key of the title itself since v0.2.0,
so it works on `.3` unchanged — decision **D16** below; `0.2.0-ps5steam.4` was not created.
Previously **`0.2.0-ps5steam.2`** — like `.1` (release v0.2.0 + fork title with
patches 0001–0003), but with `ntdll.prx` rebuilt from v0.2.0 + upstream `083d450` (#688,
“ntdll: report the PS5 title's memory budget”, Wine patch 0603). Reason: Euro Truck Simulator 2
on the console ended its startup with the message “Memory allocation failed”, because Wine v0.2.0 reported
546 MiB of physical memory and 0 MiB free (BSD sysctl in the title sandbox returns zeros).
Details: section [PS5 Wine modules](#ps5-wine-modules-0200-ps5steam2-688).
Basis: PROSPERO_WIN_INTEGRATION.md (§2, §3, §7, §10.5, §12),
STEAM_CLOUD_STEAMSTUB_GBE.md §4, design DESIGN_E_G.md WP-K.

## Scope

| File | Role |
| --- | --- |
| `scripts/runtime_build.py` | single entry point: download, verification, Docker builds, package, status |
| `docker/runtime/Dockerfile.title`, `build-title.sh` | Linux (native architecture) — our fork's `PPSA99995` title and the Lapy helper |
| `docker/runtime/Dockerfile.wine`, `build-template.sh` | Linux amd64 — `wineboot` and the prefix template (plus the `upstream` variant: host Wine via `tools/build_host_wine.sh`) |
| `docker/runtime/Dockerfile.winecross`, `build-host-wine-cross.sh`, `build-host-dbt.sh`, `host-wine-no-fs32.patch` | native Linux (arm64) — host Wine cross-compiled for x86-64 + the prospero-win IA-32 translator (DBT) (template build tools, not shipped) |
| `docker/runtime/Dockerfile.wineps5`, `build-wine-ps5.sh` | native Linux (arm64) — PS5 Wine modules (`*.prx` and changed PE modules) via the prospero-win `tools/build_wine_ps5.sh` script (v0.2.0 + upstream patches + fork patches, including the script changes from PC5 0004) |
| `docker/runtime/make_template.py` | “console” form of the prefix after `wineboot` + export (manifest, zip) |
| `docker/runtime/runtime_manifest.py` | manifest format and console parser rules (shared by the host and the container) |
| `third_party/prospero-win/` | `UPSTREAM.json` (all build pins), `LICENSE` (LGPL-2.1), `patches/*.patch` (title fork), `upstream-patches/*.patch` (upstream commits after v0.2.0 for the Wine modules) |
| `third_party/gbe_fork/` | `UPSTREAM.json` (release, DLL checksums), `LICENSE` (LGPL-3.0) |
| `tests/test_runtime_build.py`, `tests/fixtures/runtime_build/` | host tests (no network, no Docker) |
| `.toolchain/runtime/` | downloads and build outputs (not in the sources) |

The module adds no `src/*.c` — nothing from WP-K goes into the app build.

## Commands

```sh
python3 scripts/runtime_build.py fetch                # downloads with checksums → .toolchain/runtime/downloads/
python3 scripts/runtime_build.py verify               # locks, licenses, patches, downloads (--locks-only without downloads)
python3 scripts/runtime_build.py gbe                  # DLL gbe_fork → .toolchain/runtime/gbe/<tag>/ + gbe.json
python3 scripts/runtime_build.py title                # fork eboot.bin → title-build/title/ (≈ 1 min)
python3 scripts/runtime_build.py title --control      # v0.2.0 without patches, compared with the release eboot.bin
python3 scripts/runtime_build.py lapy                 # helper for PPSA99587 → .toolchain/runtime/lapy/PPSA99587/
python3 scripts/runtime_build.py template --detach    # host Wine + template (in the background, resumable)
python3 scripts/runtime_build.py template --wine-build upstream  # Wine built in amd64 (emulation: many hours)
python3 scripts/runtime_build.py wine-ps5             # PRX + PE: v0.2.0 + upstream-patches + patches → wine-ps5/patched/ (≈ 3 min)
python3 scripts/runtime_build.py wine-ps5 --control   # v0.2.0 without patches, modules compared with the release
python3 scripts/runtime_build.py template-retag       # content_version template under the runtime version (same files)
python3 scripts/runtime_build.py components           # .4: Wine Mono (without *-api), VKD3D-Proton, Microsoft.NET → components/ (.19: + Liberation fonts, Python 3.14)
python3 scripts/runtime_build.py template-overlay     # .4: content_version template + components + registries (no wineboot; .19: + user.reg, the `thin` description — RUNTIME_19.md §0.6)
python3 scripts/runtime_build.py status               # template / wine-ps5 progress and artifact checksums (JSON)
python3 scripts/runtime_build.py package              # runtime package → .toolchain/runtime/package/<version>/
python3 scripts/runtime_build.py upload-dir --since 0.2.0-ps5steam.2 --out dist/console-upload-runtime3  # changes for manual upload
python3 scripts/runtime_build.py package --upstream   # the same with the release eboot.bin (no fork capabilities)
python3 scripts/runtime_build.py manifest DIR --version V [--capability C]  # manifest of any directory
python3 scripts/runtime_build.py bump [--version V] [--origin T] [--capability C] [--dry-run]  # the next release in the lock (below)
python3 scripts/runtime_build.py pin --derivation T --changed T [--dry-run]  # pins from the builds + the lock copy beside the package
python3 scripts/runtime_build.py unpin [--dry-run]  # reopens the pins of the current, never deployed release for a rebuild (below)
python3 scripts/runtime_build.py publish            # GitHub release from the in-title package + the app's pin (below)
```

Every build first runs `verify`; the title and Lapy builds are **reproducible byte for byte**
and their output must equal the checksum in `third_party/prospero-win/UPSTREAM.json` (a different checksum =
different inputs: an error asking for a deliberate lock update). Scripts in the containers are
mounted from `docker/runtime` (read-only), the images contain only tools, sources are
fetched inside the container by commit ID and checked (`git rev-parse`).

## Pins

| Component | Version / commit | SHA-256 | License |
| --- | --- | --- | --- |
| prospero-win (release) | v0.2.0, `prospero-win-v0.2.0.zip` | `7585efc6…51626ca` (147 168 457 B) | LGPL-2.1-or-later (title with boilerplate: GPL-3.0) |
| prospero-win (fork sources) | tag v0.2.0 = `644e32e400c555e340d507383398c5d21b39b0b0` | patches: below | LGPL-2.1-or-later |
| ps5-native-app-boilerplate (foundation) | `9c0b994a048521af6fb84c73ded364504fe250e9` | `libc.prx` = `e6ff45d1…fb3ba0036` (reproduced) | GPL-3.0-or-later |
| ps5-payload-sdk (title) | v0.42 | `8cfbc7cd…23ec02da` | GPL-3.0 |
| ps5-payload-sdk (Lapy, `pw_child.elf`, app payloads) | `dfcd88c5b30c6afd60a8ee771e46fef23e6a6aa0`, firmware up to 14.42 | — (git) | GPL-3.0 |
| zlib (foundation host tool) | 1.3.2 | `bb329a0a…0119d16` | Zlib |
| Wine (host Wine, template) | `490f6d5dcbb2a5047345b8af88d114bbcaad69a8` + 88 patches from `wine/patches` v0.2.0 | — (git) | LGPL-2.1-or-later |
| prospero-win (PS5 Wine modules) | v0.2.0 + `083d450b153f187ae38afb6639ae40cb70f23730` (#688) + fork patches 0001–0005 → 92 Wine patches (series `5225538d…dcf10`) | patch `fb91f4d6…bc9f62`; 7 modules in `wine_ps5.modules_sha256` (e.g. `ntdll.prx` `73cff687…92080`) | LGPL-2.1-or-later |
| PC5 (source of patch 0004) | bornaradusin/PC5 v1.3.0 = `1109437a6d9df903f95bd497273189cb58f5e9d0`, `patches/prospero-win/0004` | upstream file `66806bfc…dbd34`, our version `9f0fa06e…9d75a` | LGPL-2.1-or-later |
| ps5-native-app-boilerplate (PRX foundation, `exp/prx-module`) | `30597512539e7edfde079cbcaf4a626bc0a948c5` | — (git) | GPL-3.0-or-later (build tool) |
| FreeType (required by `build_wine_ps5.sh`) | 2.13.3 | `05503506…63289` | FTL / GPL-2.0+ (not shipped — `libfreetype.prx` from the release) |
| DXVK (for the template) | 2.6.2-prospero2 | `c00c1cd7…f3c90` | Zlib |
| PS5-Lapy-JB-Daemon | v0.3.2-experimental = `b48b7d7236eca25c7b9dfd6c040c763ae05dde80` | release `lapy.elf` `43fab6d8…93c647`; protocol `bb02c4aa…0f869` | MIT |
| gbe_fork | `release-2026_09_27` = `7103add7ca6ef3ef8353279219880068f2494fc8`, `emu-win-release-vs22.7z` | `300186c3…c11e85` | LGPL-3.0 |

The full checksums are in `third_party/prospero-win/UPSTREAM.json` and `third_party/gbe_fork/UPSTREAM.json`.
DXVK: pinned to `2.6.2-prospero2` (the last release in `pw_install.py` v0.2.0); `prospero3`
adds the `menu` HUD element, which v0.2.0 does not have (decision D3).

## prospero-win fork (patches)

The patches are applied in order (`git am`, fixed identity and dates → fixed `PW_BUILD_ID`) on top of
the v0.2.0 sources; the title build produces `eboot.bin`. Since `.3` the same series (after upstream patch #688)
also goes into the Wine module build, because PC5 0004 changes Wine (DualSense section).

| Patch | Origin | Capability in the manifest |
| --- | --- | --- |
| `0001-ps5steam-return-to-the-calling-title…` | our own (LGPL-2.1+) | `return`, `exit` |
| `0002-ps5steam-a-library-of-128-games` | our own, the same change as part of PC5 0001 | `library128` |
| `0003-PC5-the-sticks-directions-as-keys…` | PC5 v1.3.0 `1109437a` 0003 (LGPL-2.1+), without the catalog test fragment | `stick_keys` |
| `0004-PC5-dualsense-mode-the-controller-as-the-DualSense…` | PC5 v1.3.0 `1109437a` 0004 (LGPL-2.1+), ported onto our series: different context in 4 hunks, added/removed lines unchanged | `dualsense` |
| `0005-ps5steam-dualsense-mode-the-game-s-light-bar…` | our own (LGPL-2.1+) | `dualsense` |

**0001 — return to the caller.** New argv words (malformed ones are ignored, the game starts):

| Word | Meaning |
| --- | --- |
| `return=<TITLEID>` (`^[A-Z]{4}[0-9]{5}$`) | after the game ends (Wine exit, the 5 s close timeout exceeded, start error) or on an unknown profile the title launches `TITLEID` with argv `from=prospero-win`, `session=<uuid>` (if it was given), `exit=unknown`, `reason=<wine-exit\|close-timeout\|start-failed\|refused>` |
| `session=<uuid>` (lowercase, 8-4-4-4-12) | run identifier; goes into the session log as the line `PW_WINE64 caller return=… session=… exit_after=…` |
| `exit=1` | after the game ends the title closes to the home screen (`sceSystemServiceLoadExec("exit")`) — game tile |

Mechanism (`native/pw_title_return.c`, tested on the host): `sceLncUtilInitialize` +
`sceLncUtilLaunchApp` resolved via `sceKernelDlsym` from module `0x80000010`
(`check_flag=0`), then `sceSystemServiceLaunchApp` with `check_flag=1`; 32 B parameter block
(`_Static_assert` on offsets 16/24); user from `sceUserServiceGetForegroundUser`;
acceptance: top bit 0 or `0x80940010` (queue). After acceptance the title waits up to 5 s to be
closed by the system, and then exits to the home screen itself; when both paths refuse —
also the home screen (the player opens PS5Steam). Without the new words the behaviour is identical to v0.2.0.
The only new static import: `sceSystemServiceLaunchApp` (comparison of `PW_DYNAMIC_IMPORTS.txt`).
`exit=` is always `unknown`: Wine does not pass the game's exit code to the title; the cause is carried by `reason=`.

**Not ported (for now):** PC5 0005 Windows.Gaming.Input and PC5 0013 dialog keys
(reasons: DualSense section), PC5 0008 HUD on the cursor plane (links against
RADV `libvulkan.prx`), `[display] menu` (upstream after v0.2.0, requires DXVK prospero3), the libkernel
linking fix `ded61f6` (only if v0.2.0 fails on 13.60 — trial 49). Since `.3`
`mode = dualsense` works (0004 + 0005) and the manifest announces `dualsense`.

## Title PPSA99995 (Docker, `build-title.sh`)

Ubuntu 24.04 container (pinned digest) in the native architecture (arm64 on the Mac: PS5 code is the
output of `clang-18 -target x86_64-sie-ps5`, independent of the build machine). Foundation
`9c0b994` gets SDK v0.42 and zlib from our downloads (checksums), `rebuild-libc.sh` reproduces
`libc.prx` with the release checksum, then the **unmodified** upstream `tools/build_native.sh`
(`PW_FOUNDATION_READY=1`). After the build, in the same container (Linux: `getdents`), the
fork's tests run: `test_pw_wine_launch`, `test_pw_title_return`, `test_pw_profile_catalog`,
`test_pw_wine_library`, `test_pw_game_profile`, `test_pw_wine_display`, `test_native_contract.py`,
`test_title_identity.py` (log: `title-build/title/host_tests.log`).

Environment fidelity (`title --control`): v0.2.0 without patches gives an `eboot.bin` of the same
length as the release (141 897 B); it differs in 822 B on 4 KiB pages no. 0, 30, 31, 34 — the order
of modules in the import table (`libkernel` vs `libSceLibcInternal`) and the hashes that cover it.
Code and data are identical. Fork output: `eboot.bin` 147 337 B,
`49ae1f91e704f356cf42566590af98b5c95286cfd573171a773251efee248431`, `PW_BUILD_ID`
`49fde748650c55f25203eaea97d333bcc58fc895`, repeated byte for byte.

## Lapy helper for PPSA99587

`tools/build_owned_daemon.py --elf-helper --title PPSA99587` from Lapy `b48b7d7`, SDK `dfcd88c5`,
log client `native/ps5log` from prospero-win v0.2.0 (as in Playden). Output:
`.toolchain/runtime/lapy/PPSA99587/lapy.elf` (155 032 B,
`ef448796a3c0f5526e6584b1991caf525665822d8c72dc5d494c27b7197bf736`, build ID
`b75ecb57…29d0`), `lapy-manifest.json` (mode `elf-helper`, feature `root_layout_probe_retry`,
`protocol_sha256` = `bb02c4aa…` as in the release and in `src/lapy_client.h`), `manifest.json`.
A `PPSA99995` variant built as a control has a different checksum than the release (`5d809952…` vs `43fab6d8…`,
155 032 vs 155 120 B): the helper's build ID is a hash of the input paths, and the release was made in a different
environment — so the PPSA99587 helper requires a trial on the console (`console_validated: false`).

## Prefix template (Docker, `build-template.sh`)

1. Fetch prospero-win `644e32e` and Wine `490f6d5` (shallow, by commit); check that
   `build_wine_ps5.sh` pins the same `WINE_COMMIT`.
2. Host Wine — two variants (`--wine-build`, default `cross` on an arm64 host):
   - **`cross`** (section “Host Wine: cross-compilation”) — in the native container, before
     the amd64 container; `build-template.sh` gets `WINE_BUILD=cross` and only checks the markers.
   - **`upstream`** — the **unmodified** `tools/build_host_wine.sh` (88 patches, WoW64 i386+x86_64,
     MinGW) in the amd64 container. Its fixed `configure` line has no `--without-x`, so the image has
     the Xlib headers. On an M-series Mac this is emulation (Rosetta): ~3 600 objects in 74 min, the whole thing
     takes many hours — hence a fallback variant (e.g. on an x86-64 host).
   The build trees are in the `ps5steam-runtime-work` volume — a rerun continues `make`.
3. `make_template.py prefix` as the Unix user **`prospero`** (`wineboot --init`,
   `WINEARCH=win64`, no Gecko/Mono, no `winemenubuilder`, 1 h timeout), check that the
   32-bit `wineboot` step really went through (`check_wow64`: `syswow64/{kernel32,ntdll,user32,msvcrt}.dll`,
   `rundll32.exe` and the key `Wow6432Node\Microsoft\Windows\CurrentVersion` in `system.reg` — without this
   `wineboot` ends in “success” with an empty `syswow64`), then the console form as in
   `pw_prefix.py push`: links outside the prefix → empty directories (file → copy), user
   directories (`AppData/Local/Temp`, `AppData/LocalLow`, `AppData/Roaming`, `Desktop`,
   `Documents`, `Saved Games`), `dosdevices/.pw-symlinks` = `c:\t../drive_c`, `z:\t/`
   (links removed — the title cannot create them), WoW64 CPU in `system.reg` →
   `wowprospero.dll` + the release file in `system32`, DXVK prospero2 in `system32`/`syswow64`
   **without** a registry override (DXVK is enabled by the profile's `dll_overrides … =n`), empty directories
   with a `.ps5steam-keep` file (the console copies files), no `drive_c/.ps5steam-template` stamp
   (written by `runtime_prefix_prepare` after a full copy — otherwise an interrupted copy would look finished).
4. `make_template.py export`: `template.json` (format below, `exec: false`, `dirs`),
   `<family>-template-<version>.zip` rooted at `/data` (`<family>/runtime/template/<version>/…`; family `ps5pcgl` from
   `0.2.0-ps5pcgl.37`, `ps5steam` before — `runtime_manifest.template_zip_name`/`zip_root`),
   `files.txt`, `SHA256SUMS`, `path-report.json`, `PROVENANCE.txt` (package versions).

Template version = runtime version (`0.2.0-ps5steam.1`), because `runtime_prefix_prepare` compares
`template.json.version` with the version it receives.

Output (2026-10-25, `cross` variant): `ps5steam-template-0.2.0-ps5steam.1.zip`
(124 052 576 B, `3a0e7209c7fdf789cf592c052b69038f01c434a435fabfa0424c1f1e90a34468`), 1 856 files,
165 directories, 350 854 281 B unpacked; `system32` 809 files, `syswow64` 850 (with DXVK x32),
`system.reg`: `Wow64\x86 = wowprospero.dll`, 7 618 `Wow6432Node` lines; users `prospero` and
`Public`; `wowprospero.dll` = the release file (`1db0e288…f1a977c`). The template **is not reproducible
byte for byte** (`wineboot` writes timestamps into the registry) — the checksum above is a reference
(also in `UPSTREAM.json` `build.template`), not a pin. Time: `wineboot` + export ≈ 2 min.

Known log noise: the `winedevice.exe` process hosting `winebth.sys` (Bluetooth, the driver does not
come up — `ZwLoadDriver … c00000e5`, the same without Rosetta) ends with a Rosetta assertion
`xsave_header.xfeatures` in `rt_sigreturn` (64-bit exception handling). It does not affect the template:
the `winebth` service is in the registry, `winebus`/`wineusb` install afterwards, `check_wow64` passes.

## Host Wine: cross-compilation (`build-host-wine-cross.sh`, `build-host-dbt.sh`)

The template must be written by Wine of the same revision and patch series as the runtime, but `wineboot` itself is
short — the compilation is what is long. So we compile Wine **on arm64 for x86-64 Linux** (the same
steps as `tools/build_host_wine.sh` v0.2.0: revision, the series from `build_wine_ps5.sh --check-patches`
in order, Vulkan/clock/input files, `--prefix=/usr --enable-archs=i386,x86_64 --disable-tests`,
install with `strip`), and run the result in an amd64 container. Differences from upstream, all
on the build-machine side:

- the Wine tools (`winebuild`, `widl`, `wrc`…) built natively, the tree configured with
  `--host=x86_64-linux-gnu --with-wine-tools=…`;
- the Unix side without X11 and FreeType (`--without-x --without-freetype`, `PKG_CONFIG=false`, so as
  not to pick up arm64 libraries) — `wineboot` works without a display; the PE modules (what goes into
  `system32`/`syswow64` of the template) are the same, only `winex11.drv` is missing, which the console does not use;
- the same MinGW (Ubuntu 24.04 `gcc-mingw-w64` 13) as the amd64 image; Ubuntu has no `g++-mingw-w64`
  in either image, so C++17 modules are skipped equally in both variants.

**IA-32 translator (DBT) for `wineboot`.** Rosetta in Docker Desktop does not execute 32-bit code
(a short program: `lretq` to segment 0x23 → SIGSEGV; qemu-user 8.2 likewise), and the
`wineboot` “Wow64Install” step is the 32-bit process `syswow64\rundll32.exe` — it is what fills `syswow64`
and the 32-bit registry view. The console has the same problem and solves it with the
`wowprospero` translator (prospero-win `wine/wowprospero`, `tools/pw_prefix.py`: “on the console 32-bit mode
is refused and prospero-win's DBT, wowprospero.dll, takes its place”). `build-host-dbt.sh` builds
it for host Wine exactly like `tools/build_wowprospero.sh` (the same sources and flags, cross
compilers), copies it into `lib/wine/x86_64-{windows,unix}` and in the host `wine.inf` sets
`[CurrentVersionWow64.ntamd64] HKLM\Software\Microsoft\Wow64\x86 = wowprospero.dll` — the same
value the console prefix has. Thanks to this the very first `wineboot --init` performs the
32-bit step through the DBT.

The DBT alone is not enough: the Unix part of Wine's `ntdll` on Linux gives every WoW64 thread a
32-bit `%fs` selector via `int $0x80` (`set_thread_area`/`modify_ldt`), which Rosetta does not
have either — the 32-bit process dies before the first PE instruction (established with `strace` and stage printouts
of `signal_init_process`). `host-wine-no-fs32.patch` does in the host `ntdll.so` the same as the
prospero-win patch 0500 does for `__PROSPERO__`: no selector, the DBT keeps its own FS base. Only
the Unix library `ntdll.so` changes (rebuild ~4 s) — nothing that goes into the prefix. The DBT is purely a build tool: the template's `system32/wowprospero.dll`
comes from the v0.2.0 release (PS5 version), nothing from `build-host-dbt.sh` is shipped.

## PS5 Wine modules (0.2.0-ps5steam.2, #688)

**Problem.** Euro Truck Simulator 2 on the console aborted its startup (“Memory allocation failed” in the game
log), because Wine v0.2.0 reported 546 MiB of physical memory and 0 MiB free to the game: in the title sandbox
FreeBSD `sysctl`/`sysconf(_SC_PHYS_PAGES)` return zeros, and Wine only adds the page file page.
Upstream fixed this after v0.2.0 with commit `083d450` (#688, “ntdll: report the PS5 title's memory
budget”): Wine patch **0603** (`dlls/ntdll/unix/system.c` `get_performance_info`, `virtual.c`
`virtual_get_system_info`, all under `#ifdef __PROSPERO__`) and the function
`__wine_ps5_memory_budget()` in `wine/ps5/pw_wine_dmem_ps5.c` (the title's direct memory pool
`sceKernelGetDirectMemorySize` as physical memory, the largest free block
`sceKernelAvailableDirectMemorySize` as available, minimum 1 GiB, 4 GiB when the pool = 0, a page
file of the same size — without reservation; a one-time log entry
`wine: memory N MiB, M MiB free, page file the same (sysctl …)`).

**Scope of the change (the smallest safe one).** v0.2.0 + only this commit — without the other 15
upstream commits after v0.2.0 (menu, DXVK prospero3, further Wine patches). The commit does not depend on
them: it applies to clean v0.2.0 (`git am`), the Wine series grows from 88 to 89 patches (0603 right after
0602), `build_wine_ps5.sh` already compiles `pw_wine_dmem_ps5.c` into `ntdll`, and both kernel functions are
in `libkernel.so` of SDK v0.42 (not only `libkernel_sys`). Later changes in `build_wine_ps5.sh`
(`fcada1a` rebased foundation, patches 0971–0973) concern other patches. Only **`ntdll.prx`**
changes; the title (fork `eboot.bin` with 0001–0003), the other PRX, PE modules, `wowprospero`,
DXVK and gbe stay byte for byte as in `0.2.0-ps5steam.1`.

**Build (`runtime_build.py wine-ps5`, `build-wine-ps5.sh`).** Native container (arm64,
`Dockerfile.wineps5`: clang/lld/llvm 18.1.3 Ubuntu 24.04, MinGW 13 for `configure` and the PE step,
`unifdef`). Inputs: SDK v0.42 and zlib from our downloads, FreeType 2.13.3 (pinned),
Wine `490f6d5` from gitlab.winehq.org, PRX foundation `30597512` (`exp/prx-module`; its
`ps5-native-tool` compiled the same way as in the foundation's `tools/build.sh`), Wine tools
(`winebuild`, `widl`…) built natively from unpatched Wine (no patch in the series touches
`tools/` — the script checks this). The prospero-win tree sits in the directory in which upstream built
the release (`__FILE__` paths in `ntdll.prx` v0.2.0: `/home/manuel/…/main-console-build-r5`,
`UPSTREAM.json` `wine_ps5.upstream_root`), with the script's default `.deps` layout; the variant's volume
is mounted under that path. Then the **unmodified** `tools/build_wine_ps5.sh --source …
--host-tools … --prx-foundation …` (without `--radv`/`--ps5vk-sdk` and without GnuTLS — `libvulkan`,
`libgnutls`, `secur32` are not built, we ship only `ntdll.prx`). The container runs a private
copy of the script (bash reads the script as it goes — editing `docker/runtime` does not break a running build).
Time: first build ≈ 4 min (Wine tools ≈ 20 s, `build_wine_ps5.sh` ≈ 3 min, `-j8`),
subsequent ones ≈ 3 min. Volumes: `ps5steam-runtime-wineps5-deps` (shared inputs),
`ps5steam-runtime-wineps5-patched` / `-control` (variant trees). Output:
`.toolchain/runtime/wine-ps5/<variant>/` (`prx/*.prx`, `ntdll.shared.elf`, the upstream script's `report.json`,
`compare.json` — each module against the release, `checks.txt`, `host-effect.txt`,
`host_tests.log`, `PROVENANCE.txt`, link logs).

**Environment control (`wine-ps5 --control`).** v0.2.0 without the patch in the same container gives
an `ntdll.prx` **identical byte for byte to the release** (`abf33f75…71d56b`), likewise `dwrite`,
`opengl32`, `wineps5`, `wineserver`, `winevulkan`, `wowprospero`, `ws2_32`, `xinput1_3`.
Only modules we do not ship differ: `win32u` (1 198 B at the same size),
`libfreetype` (124 B), `crypt32` (build without GnuTLS). So the new `ntdll.prx` differs from the
release solely as a result of #688.

**Result.** `ntdll.prx` 718 754 B (release 717 714 B),
`9c6d95bf40161bbbdbe645a2774c4408d85c0011c11095bd7a740bdf466b93d5` — the same in two runs,
pinned in `wine_ps5.modules_sha256` (a different checksum = error). Checks in the container (`checks.txt`):
in `ntdll.shared.elf` a new export `T __wine_ps5_memory_budget` and two new imports
`sceKernelGetDirectMemorySize`, `sceKernelAvailableDirectMemorySize` (otherwise exports 766→767
and imports 173→175 identical to the control, `NEEDED` unchanged: `libkernel.sprx`,
`libSceLibcInternal.sprx`); in `ntdll.prx` the strings
`wine: memory %llu MiB, %llu MiB free, page file the same (sysctl %llu MiB, %llu MiB free)` and
`wine-ps5: direct memory %zu MiB, largest free block %zu MiB (status %#x)` (absent in the control);
upstream report: 0 unresolved symbols, 0 imports only from `libkernel_sys`/WebKit, 0 raw
`syscall`. Upstream tests from #688 in the container: `test_pw_wine_dmem_ps5` (kernel stubs: pool
read, query error, 4 GiB fallback, 1 GiB minimum, limit to the total) and `tests/test_build_wine_ps5.py`
(“wine memory status integration passed: physical pages, commit budget and memory load” — the patched
Wine functions + conversion of the `MEMORYSTATUSEX` fields from `kernelbase`) — passed.

**Prefix template — no rebuild (`template-retag`).** The console looks for the template in
`runtime/template/<runtime version>/` and requires `template.json.version` = runtime version, so
`0.2.0-ps5steam.2` needs a template of that version. Its content does not change: `wineboot`
runs host Wine (without `__PROSPERO__`), and `unifdef -U__PROSPERO__` of the files changed by 0603
gives, after the patch, text identical to v0.2.0 (`host-effect.txt`; only the blank lines after the
removed block differ); the PE modules and DXVK come from the same release. `template-retag` takes the template
`build.template.content_version` (`0.2.0-ps5steam.1`, zip pinned `3a0e7209…`), checks every
file against its `template.json` and writes the same files under the new version with a new `template.json`
(`version`, `content_version`, `retag_reason`) — reproducibly:
`ps5steam-template-0.2.0-ps5steam.2.zip` `3c71fccd6dd25b2a64baf1b06a215ab196a717641aa69c0d295a92f7354d2b89`
(`build.template.zip_sha256`), `template.json` `4b4bc974…29bf1`. If a future Wine patch
changed anything outside `__PROSPERO__`, `build-wine-ps5.sh` warns and the template has to be built
(`runtime_build.py template`).

**Manual upload (`upload-dir`).** `python3 scripts/runtime_build.py upload-dir --since
0.2.0-ps5steam.1 --out dist/console-upload-runtime2` compares the package and template zips and
writes only the changed files under console paths (`data/…`, `ps5steam/` → `ps5steam-runtime/`
like `runtime_deploy.console_name`), `UPLOAD.txt` (steps) and `upload.json` (checksums, order:
manifests last). For 0.2.0-ps5steam.1 → .2: rename of the template directory
`/data/ps5steam-runtime/runtime/template/0.2.0-ps5steam.1` → `…/0.2.0-ps5steam.2` and 5 files:
`ntdll.prx`, `ps5steam-runtime.json`, `ps5steam-source/SOURCE.txt`,
`ps5steam-source/upstream/0001-upstream-083d450-….patch`, the template's `template.json`.
`--template full` (folder `dist/console-upload-runtime2-full-template`, 341 MB) uploads the whole
template instead of the rename. Both routes checked with the console code (verification). Full upload
by script: `make deploy-runtime` (package and template `0.2.0-ps5steam.2`, ~806 MB).

## DualSense (0.2.0-ps5steam.3, PC5 0004)

**Goal.** The game should see the controller as a DualSense, not as an Xbox pad: touchpad (two fingers),
gyroscope and accelerometer, PlayStation buttons in prompts, and whatever the game sends back —
motors, light bar colour and adaptive trigger effects — reaches the controller.

**Source.** `bornaradusin/PC5` v1.3.0 (`1109437a6d9df903f95bd497273189cb58f5e9d0`, LGPL-2.1-or-later),
`patches/prospero-win/0004-PC5-dualsense-mode-the-controller-as-the-DualSense-a.patch`
(sha256 of the upstream file `66806bfc6490616dc23f287d562d3ca7aac812d1f8707768fff7642cec2dbd34`). The research
clone was treated as data: the patch reviewed in full (no network, no files beyond the prefix's volatile registry
keys, no PC5 code outside `#ifdef PW_PC5`). It does not apply directly onto our series (v0.2.0 + 0001–0003)
— PC5 0001/0002 change the context of 4 hunks (`Makefile`,
`PUBLICATION_ALLOWLIST.txt`, `docs/WINE_PS5_BUILD.md`: the patch 0480 row; one hunk in
`native/wine64_main.c`: the PC5 pulse). Ported manually with the PC5 author, date and description (a note
`[PS5Steam: …]` about the port); the set of added and removed lines = PC5 0004 to the character
(line-by-line comparison). It applies on v0.2.0 + 0001–0003 and on v0.2.0 + #688 + 0001–0003.

**What 0004 does.**

| Part | Change |
| --- | --- |
| title (`native/wine64_main.c`, `pw_pad_ps5.c`, `pw_wine_display.c`) | in `mode = dualsense`: `PW_DUALSENSE=1` in the Wine environment, `scePadSetMotionSensorState(1)`, every frame the whole pad state (`pw_wine_set_dualsense`: buttons, sticks, triggers, touchpad, motion, time), receiving the game's output (`pw_wine_dualsense_output`) — motors always, light bar/triggers only with PC5 code (`PW_PC5`) |
| sink (`wine/ps5/pw_wine_sink.c`, in `ntdll.prx`) | DualSense state and the game's output reports under a separate lock; 4 new exports |
| `wine/ps5/input/pw_dualsense.h` | DualSense USB reports (input 1, output 2, feature reports: calibration, pairing, firmware), HID descriptor, conversion of trigger effects to libScePad modes |
| Wine 0474 (`wow64win`) | `INPUT` conversion in `NtUserSendHardwareInput` for 32-bit processes (without it the raw input of a 32-bit game arrived as message 0) |
| Wine 0475 (`xinput1_3`) | HID device `\Device\PwDualSense` in the game process (device manager in the server, volatile keys `Enum\HID\VID_054C&PID_0CE6&MI_03` and the HID interface, a thread handling I/O like hidclass.sys: report queues, 250 reports/s, HID ioctls, raw input; preparsed data from hidparse.sys code); XInput in this mode does not see the Xbox pad |
| Wine 0476 (`ntdll` PE) | with `PW_DUALSENSE=1` loads `system32\xinput1_3.dll` right after the main module's dependencies (in WoW64 the 32-bit side) |
| `tools/build_wine_ps5.sh` | `wow64win` among the PE modules (x86_64), `pw_dualsense.h` next to `xinput1_3/unixlib.c`, new `ntdll.prx` exports |

**Our 0005 (light bar, triggers).** Without `PW_PC5` (our title does not contain the PC5 screens) 0004
applies only the motors. 0005 sends the rest through libScePad: `scePadSetLightBar` and
`scePadSetTriggerEffect` (120-byte `ScePadTriggerEffectParam`, layout as in PC5
`title/pc5_game_ps5.c`, `_Static_assert`), each only once the game sets it and afterwards only on change
(`pw_wine_dualsense_feedback` — games repeat the report every frame); when the game closes (combination
or deadline) triggers with no effect and `scePadResetLightBar`, like stopping the motors. Logs:
`PW_WINE64 dualsense light=… / triggers=… / reset …` (the first change and every error). New
title imports: `scePadSetMotionSensorState` (0004), `scePadSetLightBar`, `scePadResetLightBar`,
`scePadSetTriggerEffect` (0005) — all in `libScePad.so` of SDK v0.42.

**Build.** `build-wine-ps5.sh` in the `patched` variant applies `upstream-patches/` (#688), then
the whole fork series (`patches/`, mounted at `/patches`) — the module tree = the tree from `ps5steam-source/`.
`build_wine_ps5.sh` is run in the form 0004 leaves it in (it adds `wow64win` and
header staging). `SOURCE_DATE_EPOCH` = v0.2.0 commit time (`1791634165`): the MinGW linker writes the
link time into the PE — the only difference of our PE modules from the release; with a fixed value the PE modules are
reproducible (PRX do not use it; the PRX control is still byte for byte). Outputs: `prx/`, `pe/<arch>-windows/`,
`compare.json` (PRX), `compare-pe.json` (PE: `identical`, `normalized_identical` — without the timestamp
and checksum, `code_identical` — sections as after loading, without `.buildid` and debug).

**Control (`wine-ps5 --control`, with the same `SOURCE_DATE_EPOCH`).** PRX as in `.2` (9 modules
byte for byte). All PE modules that `build_wine_ps5.sh` v0.2.0 makes (`ntdll`, `win32u`,
`xinput1_1/1_2/1_3/1_4/uap`, `quartz`, `winevulkan`, `wow64`; i386 and x86_64) = the release apart from the
timestamp and checksum (5–6 header bytes). The release's `wow64win.dll` comes from upstream host Wine
(strip, 512 alignment): the control builds it in the same tree — all sections at the same
addresses with the same content, only `.buildid` (debug info hash) differs. So the environment reproduces
upstream for PE too.

**Result (reproducible — two runs byte for byte).** Wine series of 92 patches (`5225538d…dcf10`).

| Module (`win/wine/lib/wine/…`) | Size | SHA-256 | Versus the control |
| --- | --- | --- | --- |
| `x86_64-unix/ntdll.prx` | 720 402 | `73cff6878d0ebfaf15aaa313cb2778c68296f212e9d11be96064c85bba392080` | +#688 +DualSense sink |
| `x86_64-unix/xinput1_3.prx` | 8 278 | `47d0b227d9b6375efc2cfe4862f89c3fb04e58db3064b3a67793de723664819e` | DualSense reports |
| `x86_64-windows/ntdll.dll` | 4 791 897 | `c5f1fe016b0cd8ac38bc907c17da06dbb37d86930149a2ed803b18574d74c0ad` | 0476 |
| `i386-windows/ntdll.dll` | 3 776 793 | `7d64fe4db5c31b12e9a30f745305fac982afbee0a91759ae6c2080f72648b69a` | 0476 |
| `x86_64-windows/xinput1_3.dll` | 594 204 | `a972c137bef7bcb1695ea930618fb675c6bfc36b3913e6aea5c4624908ec4ec1` | 0475 |
| `i386-windows/xinput1_3.dll` | 515 469 | `9386904d3fef7303d3d8263b94d113e7d631c4e748419c4300aca101774044c2` | 0475 |
| `x86_64-windows/wow64win.dll` | 2 065 214 | `d8bdb5a7cb1efb664ba8147cf931535090bd400a401c76057c10c50a67db4a3d` | 0474 (unstripped, as in PC5) |

`xinput1_1/1_2/1_4/uap` were also rebuilt (shared sources with `xinput1_3`), but they differ
only in debug information and `.buildid` (0475 shifts line numbers) — code = release, so they are not
shipped. The other PE modules are code-identical to the release. `ntdll.shared.elf`: exports 766 → 771
(`__wine_ps5_memory_budget`, `pw_wine_dualsense`, `pw_wine_dualsense_output`,
`pw_wine_dualsense_report`, `pw_wine_set_dualsense`), imports 173 → 175 (those from #688), `NEEDED`
unchanged; upstream report: 0 unresolved, 0 `title_unbound`/`webkit_unbound`, 0 raw `syscall`
(also for `xinput1_3`); link warnings = control. Tests in the container: `test_pw_wine_dmem_ps5`,
`tests/test_build_wine_ps5.py` (92 patches), `test_pw_dualsense`, `test_pw_wine_sink`,
`test_pw_wine_display`, `test_pw_pad_ps5` — passed. Title: `eboot.bin` 153 305 B
`8e0745ca0eeb4b24fc23141b444c01b65d9079aba0f16670050770c4b5458021`, `PW_BUILD_ID`
`ad9fb0244034ea6d4119651427f631a6f088086c` (two runs byte for byte), fork tests + `test_pw_pad_ps5`,
`test_pw_dualsense` on Linux.

**Template — `template-retag` (D13).** 0474–0476 are not under `__PROSPERO__` (`host-effect.txt`:
`dlls/ntdll/loader.c`, `dlls/wow64win/user.c`, `dlls/xinput1_3/*` differ in host Wine), so host
Wine with the new series would write different bytes into the prefix — but only in the PE placeholders (`system32`/`syswow64`
`ntdll.dll`, `xinput1_3.dll`, `wow64win.dll`, with the “Wine builtin DLL” signature). The Wine 490f6d5 loader
(`dlls/ntdll/unix/loader.c` `load_builtin`: `wine_builtin` → `LO_BUILTIN_NATIVE` → `find_builtin_dll`)
then loads the module from the runtime's `win/wine/lib/wine`, not the file from the prefix — this is already the case in `.1/.2`:
the template's `xinput1_3`/`ntdll` placeholders have different code than the release modules (the template is written by host Wine without
`__PROSPERO__`). `wineboot` does not execute the changed code (`PW_DUALSENSE` not set, xinput without
registration, no hardware input from 32-bit processes), so the registry and the other files would be
the same. A rebuild would give a different zip (`wineboot` is not reproducible) with no effect on behaviour.
Template `0.2.0-ps5steam.3` = the `.1` files + a new `template.json`: zip
`0779e0531c95f81cdaf2b69a39754bb5b0644c31c4583323ae34892053217eae` (124 053 048 B, two runs
byte for byte), `template.json` `2b91b3c4…13db`.

**What we do not port (assessed).**

- **PC5 0005 (Windows.Gaming.Input, Wine patch 0477)** — concerns only the `xinput` mode (“only xinput
  mode publishes the controller”), so it adds nothing to `dualsense`; it changes
  `windows.gaming.input.dll`, which the release takes from host Wine (strip) and which the PS5 build does not make —
  there is no control that would confirm the shipped module; the context of 3 documentation files does not match either.
  A candidate for a separate release with the goal “Unity games in xinput mode”.
- **PC5 0013 (dialog keys, Wine patch 0911)** — requires a rebuilt `win32u.prx`, and our
  `win32u.prx` control differs from the release in the code of two functions (1 198 B at the same size,
  cause not established): shipping it would also change win32u in a way no patch explains;
  it also changes the `xinput` mode along the way (Cross and the D-pad as Enter/arrows in dialogs). First
  explain the `win32u` difference.

**Profile (app generator).** The mode requires in the profile only an `[input]` section with the line
`mode = dualsense` (exactly like that, lowercase; parser from 0003). The app already emits it
(`runtime_profile_render` for `RUNTIME_INPUT_DUALSENSE`, refusal `RUNTIME_E_UNSUPPORTED` without
`RUNTIME_CAP_DUALSENSE`; WP-F harness `render` with `caps` 47 → `[input]\nmode = dualsense`). Notes:
the profile's `mode` wins over the preset's `mode`; button bindings (`cross = …`) and `mouse = …_stick`
still add keys/cursor alongside DualSense — for a “pure” DualSense no `preset`, no
bindings and no `mouse`; `PW_DUALSENSE` is set by the title (do not pass it in `[debug] env`). XInput sees
no pad at all in this mode, so XInput-only games will not see the controller — default `dualsense` only
for games that support DualSense/HID (SDL, Unity, Sony ports), the rest `xinput`.

## Runtime 0.2.0-ps5steam.4 (videos, pad, dnsapi, D3D12, .NET)

Full description, checksums, host trials, deployment and rollback: [RUNTIME_04.md](RUNTIME_04.md). In short:

- **Fork patches 0006–0014** (`git am` after 0001–0005; 0009 unused): 0006–0008 = PC5 v1.8.7 0009/0011/0037
  (winegstreamer Unix side on FFmpeg 8.1.3, `winedmo.prx`, `winegstreamer.prx`, Wine 0490/0491), 0010 = upstream
  #695 (DualSense vibration mode), 0011–0013 = dead zones and vibration strength (`[input] stick_deadzone`, `trigger_deadzone`,
  `rumble`, capability `deadzone`), 0014 = Wine patch 0919 from PC5 0021 (dnsapi without a Unix side). Wine series: 95 patches,
  SHA-256 `a56c88b70776a7ec11e0b44820dc46b244586cc39b195330552508557e1582f3`.
- **FFmpeg**: `build-wine-ps5.sh` (`patched` variant) fetches FFmpeg from git at the commit pinned by
  `tools/build_ffmpeg_ps5.sh` from 0006, and checks it matches `UPSTREAM.json wine_ps5.ffmpeg`; `build_wine_ps5.sh` gets
  `--ffmpeg-source`. The `ps5steam-runtime-wineps5:2` image has `nasm` (FFmpeg's x86 assembler). Post-build checks:
  the `winedmo`/`winegstreamer` PRX report is clean (`prx-media.txt`: `unresolved`, `errors`, `title_unbound`, `webkit_unbound`,
  `raw_syscalls` empty), FFmpeg `config.h` without GPL/nonfree/version3 (`ffmpeg-config.txt`), licenses → `licenses-ffmpeg/`.
- **PE `winegstreamer.dll`** (i386, x86_64): `build_wine_ps5.sh` does not build it (PC5 takes it from host Wine), so
  `build-wine-ps5.sh` configures a separate tree (`.deps/media-pe`) with the script's `CONFIGURE_ARGS` + `--enable-winegstreamer`
  and strips the result — byte for byte as in the video agent's build.
- **Modules new to the release**: `wine_ps5.added` (winedmo/winegstreamer PRX, `winegstreamer.dll`); `build_package`
  refuses a module outside the release that is not listed there. `dnsapi.dll` (i386, x86_64) replaces the release module.
- **Components** (`UPSTREAM.json components`, `runtime_build.py components`): Wine Mono 11.3.0 from the pinned archive without
  `lib/mono/*-api` and without links (519 files, tree checksum), VKD3D-Proton 3.0.1 with the PC5 FL 12_0 patch (four DLLs,
  from `scripts/runtime04_pe.py vkd3d-build`), `Microsoft.NET` from `winemono-support.msi` (60 files). The registry files
  `docker/runtime/prefix-media.reg` and `prefix-dotnet.reg` are in the repository (checksums in `components.*.files_in_repo`).
- **Template `.4`** = the template files of `content_version` (.1, checked against its `template.json`) + an overlay
  (VKD3D → `system32`/`syswow64`, `winegstreamer.dll` → `system32`/`syswow64`, `Microsoft.NET`) + both registry files merged
  into `system.reg` (`make_template.apply_overlay`/`merge_registry`, the same rule as the app's `runtime_prefix_registry`:
  the same keys replaced, `HKLM\System` skipped). No wineboot, so **reproducible** (`build.template.zip_sha256`).
  The full build (`template`) does the same (`make_template.py prefix --overlay/--registry`, `TEMPLATE_REGISTRIES`).
  `template-retag` refuses when the lock has components. `DisableGstByteStreamHandler` is not set (the PC5 path).
- **Package `.4`** additionally carries Wine Mono (`win/wine/share/wine/mono/wine-mono-11.3.0/`), the FFmpeg,
  VKD3D-Proton and Wine Mono licenses (`win/wine/share/wine/licenses/`), `prefix-media.reg` and `prefix-dotnet.reg` in the title
  directory (the app merges them once into older prefixes, capabilities `media`/`dotnet`) and the VKD3D patch in
  `ps5steam-source/vkd3d-proton/`; `SOURCE.txt` lists FFmpeg, VKD3D-Proton and Wine Mono.

## Runtime 0.2.0-ps5steam.5 (DualSense in game, control switching)

Full description, contract with the app, checksums, host trials, deployment and rollback to `.4`: [RUNTIME_05.md](RUNTIME_05.md). In short:

- **Fork patches 0015–0020** (`git am` after 0001–0014): 0015 trigger effects 0x11/0x12 and Machine, 0016 DualSense session
  summary (title + sink exports `pw_wine_dualsense_reads`/`pw_wine_dualsense_read_count` + **Wine patch 0920**
  in `wine/patches/`: xinput counts the input reports fetched by the game), 0017 = upstream #725 `83708cd` (cherry-pick,
  author preserved), 0018 `[input] trigger_rumble`/`trigger_resistance` (idea from #712 `26bf664`, PC5 rules), 0019
  `[input] light_bar`, 0020 `[input] switch`/`switch_preset` (Create + △). Capabilities: `ds_summary` (0016), `ds_extras`
  (0018, 0019), `input_switch` (0020); `docker/runtime/runtime_manifest.py` `CAPABILITIES` knows them.
- **Wine series: 96 patches** (95 from `.4` + 0920). Changed modules: `ntdll.prx` (two sink exports), `xinput1_3.prx`,
  PE `xinput1_3.dll` (i386, x86_64); the other shipped modules byte for byte as in `.4`.
- **Template `.5`** = `template-overlay` as in `.4` (the same files under the new version; the changed modules are not in the prefix,
  only in `win/wine/lib/wine` — D13).
- Order: `verify` → `title` → `wine-ps5` → `template-overlay` → `package` (components unchanged, from `.4`);
  logs: `logs/runtime05/`. Host tests: `tests/test_runtime05_pad.py`, `tests/test_runtime_build.py`.

## Runtime 0.2.0-ps5steam.23 (Zink patches, DXVK 3.1.1, the helper-process loader)

Full description, app contract, sums and rollback to `.22`: [RUNTIME_23.md](RUNTIME_23.md). New in the build:

- **RADV `--jobs`:** `python3 scripts/runtime_build.py radv --jobs 3` (default 6, passed as `JOBS` to
  `build-radv-title.sh`); RADV 0013–0015 in `third_party/prospero-win/patches/radv/`, `libvulkan.prx` relinked by `wine-ps5`.
  `build-wine-ps5.sh` refuses a `libvulkan.prx` without the strings `RADV_PS5_SPLIT_TRANSFERS`/`RADV_PS5_HIDDEN_SWAPCHAIN`/`RADV_PS5_MOVIE_TAKEOVER`.
- **Zink with patches:** `python3 scripts/runtime_build.py zink --jobs 3` applies `third_party/prospero-win/patches/zink/` on Zink's
  `components.zink.commit` as one commit with fixed names and dates (`docker/zink/build-zink.sh`) — revision
  `components.zink.patched_revision` (checked before the build), work folder `/w/zink-<revision12>` in the `ps5steam-zink` volume.
  The cross files get `-Wl,--no-insert-timestamp`, so the DLLs are reproducible bit for bit (before, they differed in the PE
  timestamp). The patch goes into the package as `ps5steam-source/zink/0001-…` with a line in `SOURCE.txt`.
- **DXVK 3.1.1 (`components.dxvk3`):** `python3 scripts/runtime04_pe.py dxvk3-build --source .local/runtime04/pe/build/dxvk3-src --jobs 3`
  (source: a clone of doitsujin/dxvk v3.1.1 with submodules; patches copied to `.local/runtime04/pe/patches/dxvk3`; the same image as
  `dxvk-build`, `git am --keep-non-patch`), two rounds in `/build/dxvk` must be identical; then `runtime_build.py components`.
  The package puts the DLLs **beside the title** (`to: dxvk3` → `homebrew/PPSA99995/dxvk3/{x64,x86}`), not into the template; the
  capability `dxvk3` is declared by `components.dxvk3.capabilities`.
- **The child loader `pw_child.elf` (C39):** `build-title.sh` builds it beside `eboot.bin` (+ `pw_child.elf.sha256`). Lock:
  `fork.child_loader_sha256` — `runtime_release.py pin` fills it from `title-build/title/pw_child.elf` when the fork declares
  `child_processes` (refuses a missing file or a digest other than the pinned one), `bump` moves it to `fork.previous[<old>]` and resets it.
  `runtime_build.py package` ships `pw_child.elf` **only** with the `child_processes` capability and refuses a file other than the pinned one
  (as for `eboot.bin`).
- **WGI registry:** `docker/runtime/prefix-wgi.reg` (`components.wgi_registry`) merged into the template's `system.reg`
  (`build.template.registries`) and shipped as `<runtime>/prefix-wgi.reg`; `prefix-media.reg` has 68 sections.
- `.23` order: `bump` → fork 0074–0089 → `title` ×2 → `radv` ×2 → `zink` ×2 → `dxvk3-build` ×2 → `wine-ps5` ×2 → `components`
  → `verify` → `template-overlay` ×2 → `pin` → `package` ×2 → `pin` → `upload-dir --since 0.2.0-ps5steam.22`. Host tests:
  `tests/test_runtime23.py`, `tests/test_runtime_build.py` (`Components23`).

## Runtime release: bump and pin

Two commands make release `0.2.0-ps5pcgl.N+1` in the lock (`scripts/runtime_release.py`, tests
`tests/test_runtime_bump.py`); before, this was done by hand (as `.22` was — [RUNTIME_22.md](RUNTIME_22.md)).

**Names (from `.37`, [REBRAND.md](REBRAND.md)):** versions `<upstream>-ps5pcgl.N` and the former `<upstream>-ps5steam.N` are one
numbering (`runtime_manifest.version_key`: `.37` ps5pcgl after `.36` ps5steam); `bump` always gives the `ps5pcgl` family (a
`--version` of the old family is refused), and `problems` refuses a `ps5steam` version after a `ps5pcgl` one. The names follow
from the version: `rm.manifest_name` (`ps5pcgl-runtime.json` / `ps5steam-runtime.json`), `rm.template_zip_name` and
`rm.zip_root` of the build's template, the console folders. A never released release is renamed by
`unpin --version 0.2.0-ps5pcgl.N` (the same number, the new family: version, `derivation_`/`files_`,
`wine_ps5.checks.runtime_`; `previous` unchanged; only `0.2.0-ps5steam.N` with N ≥ 37, refused on shipment evidence:
`eboot.bin`/`pw.bin` or files of `pw-<version>/` in any console's record in `deploy-state`, the release tag on `origin`; when `git ls-remote` cannot answer — refused unless `--offline-ok`), then `template-overlay`, `pin`, `package --in-title`, `publish` — that is how
`0.2.0-ps5steam.37` became `0.2.0-ps5pcgl.37` ([RUNTIME_37.md](RUNTIME_37.md) §11).

1. Fork patches in `third_party/prospero-win/patches/` (numbered on after the lock's last one).
2. `runtime_build.py bump` (`--dry-run` prints the lock's diff and writes nothing):
   - `fork.runtime_version` → the new version (`--version`, default the next number), the old one appended to
     `previous_runtime_versions`; `fork.previous[old]` = `{eboot_sha256, eboot_build_id}`;
     `build.template.previous_zip_sha256[old]` = the current `zip_sha256`;
   - the new release's pins (`fork.eboot_sha256`, `fork.eboot_build_id`, `build.template.zip_sha256`) stay empty (`""`)
     until `pin` — `title`, `template-overlay` and `package` then compare no digest;
   - new patches are appended to `fork.patches` with their digest, origin and capabilities: the origin from the `Subject:`
     of a patch sysophelper wrote (`PS5 PC Game Launcher (sysophelper), LGPL-2.1-or-later: …`), another author's patch
     needs `--origin` (`text` with one new patch, `NNNN=text` with several); capabilities `--capability cap` / `NNNN:cap`
     (new ones appended to `fork.capabilities`). `bump` unfolds `Subject:` and decodes RFC 2047 before writing the origin.
3. The builds as usual: `title`, `wine-ps5` (when Wine changes — the modules and `previous_modules_sha256` still by hand),
   `template-overlay` (or `template-retag`), `package`.
4. `runtime_build.py pin --derivation '…' --changed '…'` writes: the digest and build id of `eboot.bin` from
   `title-build/title/` (`build_id.txt`; `patches.txt` must hold as many patches as the lock), the template zip's digest with
   `derivation_<v>` and `files_<v>` (the file count of its `template.json`), the entry `wine_ps5.checks.runtime_<v>` (`date` —
   `--date`, default today, `changed_vs_<previous>`, `wine_series`) and — once the package exists — the lock's copy
   `.toolchain/runtime/package/<v>/UPSTREAM-<v>.json` (for a rollback with `runtime_deploy.py --lock`). No package yet:
   `package`, then `pin` again (a repeat with the same builds changes nothing).

**Rebuilding a release that was never deployed (`unpin`, since 2026-11-17):** when patches join a pinned but never deployed release
(the fold of fork 0090–0093 into `.23`), `runtime_build.py unpin` empties (`""`) its `fork.eboot_sha256`, `fork.eboot_build_id`,
`fork.child_loader_sha256` and `build.template.zip_sha256` and keeps the rest of the lock (patches, previous releases, `derivation_<v>`,
`wine_ps5`). It refuses when the lock is not a pinned release or when the pinned `eboot.bin` is in `.toolchain/runtime/deploy-state.json`
(deployed to a console — such a release does not change, only `bump`). Then as after `bump`: `title`, `wine-ps5`, `template-overlay`,
`pin`, `package`, `pin`. Tests: `tests/test_runtime_bump.py` class `Unpin`.

The lock is written in its own format (indent 2, key order, a newline at the end, `ensure_ascii` as in the file — reading and
writing it unchanged gives the same file byte for byte). Refused, nothing written: a lock in another format, versions out of
order, the current version among the previous ones, a patch whose digest is not the lock's, a new patch before the lock's last
one, a capability outside `runtime_manifest.CAPABILITIES`, a second `bump` before `pin`, `pin` of another build than the one
already pinned, the previous release's `eboot.bin`, a template of another version or with files its `template.json` does not
list, a package of another title.

The release tests take "the current version" from the lock: `tests/test_runtime_build.py` (`test_version_pin`, the package,
the patch numbers), `tests/test_runtime21.py`, `tests/test_runtime22.py` check their release's historical pins as current or
as `previous`, so a title-only release does not break older tests.

## Runtime package

`package/<version>/ps5steam-runtime-<version>.zip` — a reproducible zip (sorted entries, date
1980-01-01, Unix modes) **rooted at `/data`**:

```text
homebrew/PPSA99995/…                    release v0.2.0; fork eboot.bin (0755); since .2 ntdll.prx with #688 (0755);
                                        since .3 also xinput1_3.prx (0755) and PE ntdll/xinput1_3/wow64win (0644)
homebrew/PPSA99995/ps5steam-runtime.json  manifest (src/runtime_prospero.h RUNTIME_MANIFEST_NAME)
homebrew/PPSA99995/ps5steam-source/     fork patches + SOURCE.txt (source of the LGPL changes next to the binaries);
                                        upstream/ — upstream commits built into the Wine modules
ps5steam/runtime/gbe/release-2026_09_27/steam_api.dll, steam_api64.dll, LICENSE, SOURCE.txt, gbe.json
```

Alongside: `package.json` (version, zip checksum, capabilities, `eboot.bin` checksum, file count),
`ps5steam-runtime.json`, `SHA256SUMS`. The template is a separate zip (a different life cycle: it changes
only with Wine). Installation on the console (trial 49/50): unpack into `/data`, execute
permissions from the manifest (`runtime_check(..., RUNTIME_CHECK_REPAIR_EXEC)` repairs them after FTP).

Status: `0.2.0-ps5steam.4` — 2 333 files, 601 603 728 B, zip
`88ac7fac1b0120dee60f0bc112d168806b103940a6c619378f8b53efea6943b7` (235 149 401 B), manifest
`65dc4516f05305cac257948383dff5a8dd815051b44366a7b4b2d48c23db3ce8`, capabilities `return, exit, stick_keys, dualsense,
library128, vkd3d, deadzone, media, dotnet`; 13 Wine modules (4 new), 528 component files; template `.4`
1 918 files, zip `c68a6b505d733017bbe8fd7abcd7fd5ec0d7531851b74618e97fd6ce996b9991` ([RUNTIME_04.md](RUNTIME_04.md)).
Deployed on the console: `0.2.0-ps5steam.3` — 1 793 files, 436 077 588 B, zip
`3b307dea6bd019da5e503a4ab8713c99e90bb46bdcc0d65b6a33d2c63c9eece5` (154 903 645 B, two runs byte for
byte), manifest `938048fd20a3053e40415bffd65bcf85d0397c4c7f0dafb3f1955fea444fe7b1`, capabilities
`return, exit, stick_keys, dualsense, library128`; `package.json` has `wine_modules` (path → checksum,
7 modules) and `wine_patches`. Previously `0.2.0-ps5steam.2` — 1 791 files, 433 494 308 B, zip
`a38113a2c1fc4476ca43c76a5d79753359cc83f84a691eb0deff8b81feb070c0`, manifest `cce686ce…702790`;
`0.2.0-ps5steam.1` — 1 790 files, 433 474 421 B, zip `d8f3b696…6ed440`
(checksums in the verification).

## GitHub release of the runtime (`publish`)

`python3 scripts/runtime_build.py publish [--version V] [--package DIR] [--out DIR] [--pin FILE|--no-pin]` (2026-12-13)
turns the in-title package (`package --in-title`, default `.toolchain/runtime/package/<version>-in-title`) into the release
folder `dist/release/runtime-<version>/` from which the app downloads the runtime ([RUNTIME_FETCH.md](RUNTIME_FETCH.md)):

- `ps5pcgl-runtime-<version>.zip` — a reproducible zip (sorted entries, fixed timestamps) with `pw-<version>/` and
  `runtime/gbe/<tag>/` **without `pw.bin`**; the manifest inside loses the `pw.bin` entry;
- `ps5pcgl-runtime.json` (that manifest; up to `.36` `ps5steam-runtime.json`), `SHA256SUMS`, `SOURCES.txt` (LGPL: the fork patch series and pinned upstream
  revisions), `release.json` (digests, counts, unpacked size) and `pw.bin` for the app zip
  (`native_app.py release`);
- the app's pin `src/runtime_pin_data.h` (written last, only when it changes).

The folder is built in a temporary directory and checked before it is moved into place: safe names (`[A-Za-z0-9._-]`),
regular files only, every file of the manifest and of `gbe.json` present and matching, nothing outside the manifests, the
zip's CRC, `pw.bin` = the package manifest's entry. 5 assets go to GitHub (zip, manifest, `release.json`, `SHA256SUMS`,
`SOURCES.txt`) under the tag `runtime-<version>`. Tests: `tests/test_runtime_fetch.py` (`test_publish_*`). `.36`: zip
374,019,138 B, sha256 `d1939ef846086269206494a8bf5397340b79af2856f48db2d9ba0dd681977d37`, 2,487 entries.

## Manifest format (`docker/runtime/runtime_manifest.py`)

```json
{"format": "ps5steam-runtime/1", "version": "0.2.0-ps5steam.3",
 "capabilities": ["return", "exit", "stick_keys", "dualsense", "library128"],
 "kind": "prospero-win", "title_id": "PPSA99995", "base": "v0.2.0", "eboot": "fork",
 "patches": [{"file": "…", "sha256": "…"}],
 "wine": "rebuilt", "wine_patches": [{"file": "…", "sha256": "…", "commit": "083d450…"}],
 "wine_modules": [{"path": "win/wine/lib/wine/x86_64-unix/ntdll.prx", "sha256": "73cff687…"}, …],
 "template": "0.2.0-ps5steam.3", "gbe": "release-2026_09_27",
 "files": [{"exec": true, "path": "eboot.bin", "sha256": "…", "size": 147337}, …]}
```

Rules = the console parser (`runtime_manifest_parse`/`safe_relative`, WP-F): version 1–31 characters
`[A-Za-z0-9._+-]`; path 1–512 bytes of printable ASCII (0x20–0x7e) without characters forbidden
in Windows names (`\ : * ? " < > |`) — so `Program Files (x86)` passes — relative, without
empty/`.`/`..` components and without spaces at the edges of components; `sha256` 64 lowercase hex; `exec` bool; `size` a number ≥ 0;
≤ 65 536 files, ≤ 8 MiB JSON. One rejected entry = the console rejects the whole manifest,
so `make_template.py export` aborts the export on any problem (list in
`path-report.json`, no zip). Agreement of the rules with the console code is checked by the differential test
`ConsoleParserContract.test_path_rules_match_the_console`. Additionally on our side: no duplicates regardless of case
(exFAT/Windows). The console ignores extra keys. `template.json`
(`kind: wine-prefix-template`, `dirs`, `wine_commit`, `windows_user`) and `gbe.json` have the same format. The file
is stable: header, then one file per line.

## gbe_fork

We ship only `release/regular/x86/steam_api.dll` (9 192 360 B, `cae4372b…46a79c`) and
`release/regular/x64/steam_api64.dll` (11 431 336 B, `70d9826a…5445ea9`) — unmodified, checksums
matching the Playden pins. `src/steamworks_layer.c` (WP-G) gets the directory
`/data/ps5steam/runtime/gbe/release-2026_09_27/` as `emulator_dir`. The `steamclient_experimental` checksums
are in the lock only as a reference for experiment 52a; `steamclient_extra_x86/x64.dll`
(in-memory SteamStub patching regardless of the license) — we **never** ship. Observation:
the DOS stub marker `VLV\0` at 0x40 is present only in the x64 DLLs (`steam_api64`, `steamclient64`), not in x86.

## Progress

| Time (UTC) | Step |
| --- | --- |
| 2026-10-24 22:01 | downloads pinned (checksums match the research report) |
| 22:07 | first host Wine attempt: `configure` refused without X headers (fixed upstream line) → added `libx11-dev`, `libxext-dev` |
| 22:24 | host Wine start (`-j8`, amd64 emulation on M-series, ~840 lines of `make` log/min) |
| 22:27–22:38 | fork title, v0.2.0 control, Lapy helper, gbe DLLs, runtime package — done |
| 23:38 | the emulated build stopped after 74 min (~3 600 of ~8 000 objects) — too slow; switch to cross-compilation (D8) |
| 23:54 | cross Wine start (`-j10`, natively arm64) |
| 2026-10-25 01:01–01:05 | `make` done (67 min), install and `strip` (465 MB) |
| 01:06 | first `wineboot` under Rosetta: the 32-bit step fails (`syswow64` empty, `check_wow64` stops the build); `lretq` test to 0x23 — no 32-bit mode in Rosetta or qemu-user |
| 01:20–01:26 | DBT `wowprospero` + `wine.inf`; host `ntdll.so` without the 32-bit `%fs` selector (`int $0x80` kills the WoW64 process under Rosetta — diagnosed with `strace` + stage printouts) |
| 01:27 | test: `wineboot` 45 s, `syswow64` 850 files, 32-bit `cmd.exe /c echo` through the DBT → `hello32` |
| 01:28–01:30 | `runtime_build.py template` — template ready; copy by the WP-F code (`runtime_prefix_prepare`) rc 0, 1 856 files, `managed_end` 0 |
| 15:05–15:13 | **0.2.0-ps5steam.2** (#688): upstream investigation (`083d450` applies to v0.2.0, does not depend on the rest), `Dockerfile.wineps5`, `build-wine-ps5.sh`, pins in `UPSTREAM.json`, FreeType 2.13.3 downloaded (checksum matches) |
| 15:14–15:16 | first run: Wine tools natively OK; the foundation zlib needs `wget` → added to the image |
| 15:17 | `template-retag` → `ps5steam-template-0.2.0-ps5steam.2.zip` `3c71fccd…` (repeated: same checksum) |
| 15:18–15:21 | `wine-ps5` (patched, `-j8`): `build_wine_ps5.sh` 3 min, `ntdll.prx` `9c6d95bf…`, upstream checks and tests passed |
| 15:22–15:25 | `wine-ps5 --control`: `ntdll.prx` = release byte for byte (`abf33f75…`) + 7 other identical modules (first start aborted manually — script edited mid-run; since then the container runs a copy) |
| 15:25–15:31 | `wine-ps5` again (`host-effect` check without whitespace): the same `ntdll.prx`; `package` → `a38113a2…`; `upload-dir` (rename and full); check with the console code and tree comparison |
| 17:00–17:20 | **0.2.0-ps5steam.3**: review of PC5 0004/0005/0013, port of 0004 onto our series (4 contexts), our own 0005, review of 0475 (no network/files) |
| 17:21–17:22 | `title` → `8e0745ca…` (fork tests + `test_pw_pad_ps5`, `test_pw_dualsense`) |
| 17:21–17:33 | `wine-ps5` (4 attempts: the `host-effect` check for files created by the patch — `git apply` onto an empty file and `grep -v` with no output under `pipefail`; fixed), control, second run — modules reproducible |
| 17:35–17:45 | `template-retag` (×2) `0779e053…`, `package` (×2) `3b307dea…`, `upload-dir --since .2` (13 files + rename), console simulation with the WP-F harness |

Current state: `python3 scripts/runtime_build.py status` (field `wine_ps5` — the last stages and the state of the
`wine-ps5` containers, `artifacts.wine_ps5_ntdll` — checksum of the built `ntdll.prx`; field `runner` — the background process from
`--detach`, `cross_container`/`container` — container state, `wine_modules` — linked PE modules;
linking happens near the end of `make`, so this counter stays still for a long time). Resuming after a break (Docker
restart, Mac shut down): `python3 scripts/runtime_build.py template --detach` — the containers
start again, the trees in the volume remain; finished Wine is marked with the file
`/work/wine-cross/.ps5steam-done` (`upstream` variant: `/work/wine-host/.ps5steam-done`), the DBT with
`/work/wine-cross/install/.ps5steam-dbt` (input stamp), and they are not rebuilt.
The volume also contains the unfinished `wine-host` tree from the emulation attempt — it can be removed
(`docker run --rm -v ps5steam-runtime-work:/work ubuntu rm -rf /work/wine-host`).

## Decisions

- **D1** We build only the fork title and replace `eboot.bin` in the v0.2.0 release — a full
  Wine build for PS5 is not needed for the title patches (DESIGN WP-K).
- **D2** Title and Lapy in a native container (arm64), not amd64: PS5 code does not depend on the build
  machine, and emulation is ~9× slower (shell loop measurement: 12.1 s vs 1.3 s).
- **D3** DXVK 2.6.2-prospero2 (v0.2.0 pin), in the template without a registry override.
- **D4** Template without a stamp; empty directories with `.ps5steam-keep`; version = runtime version.
- **D5** Package rooted at `/data`; gbe in `/data/ps5steam/runtime/gbe/<tag>/` (not in the title
  directory, which we replace entirely on update).
- **D6** Fork without HUD/`menu` (reasons above); capabilities in the manifest only for what the title
  really does (`dualsense` since `.3`, when 0004 + 0005 and the Wine modules are in the package).
- **D7** Paths with `(`, `)` (e.g. `drive_c/Program Files (x86)`) stay in `template.json` —
  the template is meant to be faithful. The WP-F parser accepts them; since the verification `runtime_manifest.py` applies
  exactly the same rules (earlier it was stricter and only reported the parentheses), and a template export
  with any path rejected by the console ends with an error. `path-report.json`
  lists the rejections (for the finished template: none) and characters outside `[A-Za-z0-9/._+ -]` (`(`, `)`).
- **D8** Host Wine for the template cross-compiled on arm64 (about an hour instead of many hours of
  emulation); the `upstream` variant stays as a reference and fallback (x86-64 host).
- **D9** The 32-bit `wineboot` step through the prospero-win DBT (Rosetta without 32-bit mode);
  the host `wine.inf` points to `wowprospero.dll` — the same value as the console prefix.
- **D10** The memory fix (#688) as **v0.2.0 + one upstream commit**, not a move to newer
  upstream: the rest of the changes after v0.2.0 (menu, DXVK prospero3, patches 0145/0965/0970–0973) change
  behaviour and would require new trials; the fork title stays unchanged (`eboot.bin` `49ae1f91…`).
- **D11** Wine modules built natively (arm64) with the unmodified `build_wine_ps5.sh`, in the release
  build path — thanks to this the control build reproduces v0.2.0 `ntdll.prx` byte for byte.
  We ship only the modules from `wine_ps5.ship` (since `.3`: `ntdll.prx`, `xinput1_3.prx`, PE `ntdll`,
  `xinput1_3`, `wow64win`); the rest stays from the release (some differ in our build: no
  GnuTLS/RADV, `win32u`).
- **D12** The template of a new runtime version from the same files (`template-retag`) when new Wine patches
  do not change host Wine (`host-effect.txt`); `wineboot` is not reproducible, so a rebuild
  would give a different zip with no change in content. Template version still = runtime version (console requirement).

- **D13** Template `.3` = the `.1` files (`template-retag`), although 0474–0476 change host Wine: the differences
  would concern only the PE placeholders, which the loader replaces with runtime modules, and `wineboot` does not
  execute the changed code (DualSense section). When a future patch changes the registry, `wine.inf` or a module
  without a counterpart in `win/wine/lib/wine` — rebuild the template.
- **D14** We ship PE modules only when their code differs from the control (`compare-pe.json`
  `code_identical`); rebuilt with different line numbers but the same code — they stay from the release.
  PE reproducibility through `SOURCE_DATE_EPOCH` (v0.2.0 commit time), upstream script unchanged.
- **D16** (2026-10-26, step 4 of the night plan) No title patch and no `0.2.0-ps5steam.4` version for the “Wine
  diagnostic log”. Investigation in the title tree from the `ps5steam-runtime-title-work` volume (`ad9fb02` = v0.2.0 + 0001–0005):
  `src/pw_game_profile.c` `debug_field` accepts `[debug] winedebug = <channels>` (`[A-Za-z0-9_+\-,=.]`, < 128 B, once),
  `native/wine64_main.c` substitutes it for `PW_WINE64_DEBUG` (`err+all,+loaddll,+process`) in the Wine environment and logs
  `PW_WINE64 winedebug=…`; patches 0001–0005 do not touch these places, and the vendored parser
  (`third_party/prospero-win-parsers`) has the same code. A patch adding a second key (`wine_debug`) would duplicate the existing one,
  would require a new `eboot.bin` (new build id), shipping (`upload-dir`: `eboot.bin` + manifest), a `template-retag` template
  and title trials on the PS5 — with no functional gain.
  Instead, the app **derives the capability** `wine_debug` (a new name in `runtime_manifest.CAPABILITIES`) **from the version**
  `0.2.0`/`0.2.0-*` (`runtime_version_capabilities`); a runtime manifest of another version must declare it. The `.3` package
  and `dist/` unchanged (nothing to ship: `dist/console-upload-runtime4/` was not created).
- **D17** (`.4`) Videos via the PC5 route (winegstreamer Unix side on FFmpeg, 0490/0491), not Playden (GStreamer) nor
  winedmo from GE-Proton: the same base (v0.2.0 + Wine `490f6d5`) and confirmation on PC5 consoles. FFmpeg LGPL only.
- **D18** (`.4`) Registrations and files in the prefix: the template has both (host test: without either one `0xC00D36C4`), older
  prefixes get the DLLs through a refresh of `drive_c/windows` on a version change, and the registry through a one-time merge
  (`prefix-*.reg`, marker `.ps5steam-reg-<kind>` with a checksum). Template `.4` via an overlay on the `.1` files instead of a new
  wineboot: it changes only what we add, and it is reproducible.
- **D19** (`.4`) Wine Mono in the package without `lib/mono/*-api` and without links — exactly the set that since 2026-10-27
  works on the console (Brothers) and was tested on the host; `.NET` in the registry from `winemono-support.msi`, not via the msi
  in every prefix.
- **D20** (`.4`) VKD3D-Proton in the template without `DllOverrides`: `d3d12,d3d12core=n,b` is added by the app only for D3D12 games
  (capability `vkd3d`); other games load the release's built-in `d3d12` from `win/wine/lib/wine`.
- **D15** From PC5 we take only 0004 (+ our own 0005 instead of the PC5 screen code): PC5's 0005 (WGI) concerns
  the `xinput` mode and a module without a control, 0013 requires a `win32u.prx` with an unexplained difference from the release.

## Known gaps

- Template made with Wine without X11/FreeType on the Unix side: the font registry and
  `winex11.drv` differ from a PC build; the console has its own display driver, and win32u
  registers fonts at startup — to be confirmed in trial 49/50 (a game with GDI text).
- The `upstream` variant (full `build_host_wine.sh` under emulation) was not finished — on an M-series
  Mac it would take many hours; it stays as a reference for an x86-64 host.
- Nothing has been run on the PS5 (13.60): the fork title, the return path, the PPSA99587 helper.
- `exit=unknown` always (no game exit code in the title).
- The gbe patch for the ownership ticket (52a step 1) — outside WP-K, not done.
- `0.2.0-ps5steam.2` has not yet been run on the PS5: to check — the
  `wine: memory … MiB` line in the session log and the start of Euro Truck Simulator 2 (previously 546 MiB / 0 MiB).
  The values are an estimate (free direct memory block, minimum 1 GiB), without reservation — allocation may
  fail below the reported availability (upstream caveat).
- `win32u.prx` from our build differs from the release by 1 198 B (we do not ship it, cause not established;
  different code of two functions); if `win32u` ever has to be rebuilt (e.g. PC5 0013), first
  explain this difference.
- `0.2.0-ps5steam.3` has not been run on the PS5. The DualSense path (HID device in the game process,
  raw input, DirectInput, SDL HIDAPI) was tested by PC5 on PC Wine with a mock title, by us only
  with host tests (reports, sink, pad state, libScePad parameter) — behaviour in a game has not been seen.
  The `ScePadTriggerEffectParam` layout (120 B) taken from PC5 (used by PC5 on the console), not from SDK documentation.
- `[debug] winedebug` (D16) has not yet been used on the PS5: to check — the line `PW_WINE64 winedebug=err+all,+seh,…`
  in `/data/prospero-win/logs/session-N.log` and the extra channels (`+seh`, `+loaddll`) in the game log; with “Detailed” („Szczegółowy”)
  also whether log rotation (2 × 1 MB) and the 512 KiB buffer do not lose the start of the session.
- `0.2.0-ps5steam.4` has not been run on the PS5 (list of trials: [RUNTIME_04.md](RUNTIME_04.md)). Not ported: DXVK 0003
  PC5 (video D3D9→D3D11), PC5 0021 Wine 0917/0918/0920. `dnsapi.dll` shipped unstripped (409 KB / 344 KB), like ntdll.
- `wow64win.dll` shipped unstripped (2 MB instead of the release's 194 KB) — PC5 does the same; the code of the loaded
  sections as in the control apart from the 0474 change.
