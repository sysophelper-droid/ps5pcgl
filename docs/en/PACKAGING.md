# PS5 package (.pkg) and the Home screen background

[Polska wersja](../PACKAGING.md)

**2026-11-02, PS5:** the Home screen background **works** (1.0.1 / `16b95e2207d1`, folder install). The `.pkg` installs but **does not start** (CE-100096-6, §6) — to be explained; distribution is the folder install for now.

Status: **implemented on the host 2026-11-02** (version 1.0.0). Background: build `a44672558143` (`pic0.dds`/`pic1.dds` in
the package). First package: **`PS5-PC-Game-Launcher-1.0.0.pkg`**, build `60b652e5e41c` (no log host), 52,644,411 B,
SHA-256 `acad221fa7a0539b2f3406f1341d019779657d2952eb8b0dc309e0481661295a`, a `\x7FFIH` image, launch-readiness report with
no issues (`eboot.bin: FakeAuthoritySelf`) — 2026-11-02 (§2.4); PS5 trials — §5.

## 1. Home screen background

The PS5 Home screen shows the app's art behind the selected tile. The icon (`sce_sys/icon0.png`, 512×512) has been there since
item 67; since version 1.0.0 the package also has a background:

| File | Meaning | Format |
| --- | --- | --- |
| `sce_sys/pic0.dds` | background of the selected tile | 3840×2160, BC7_UNORM, DDS header with DX10, 1 surface, 1 mip level |
| `sce_sys/pic1.dds` | background of the launch transition | as above (the same bytes as `pic0.dds`) |

- The art is drawn from code on every build (`scripts/home_background.py`, Pillow): a dark navy gradient in the icon's colours
  (`#172638`, accent `#7eccef`), light streaks, a dimmed grid of game cards (the library) and the icon's monitor, large, with a
  play mark on the right — the left part stays calm because the console draws the name and the icon there. No third-party art.
- BC7 encoding: our own tool `packaging/bc7_dds.c` (C, built on the Mac by `native_app.py`): BC7 mode 6 for every 4×4 block
  (principal-axis endpoints + one least-squares refinement, p-bit 1 so opacity stays 255). The header is as in the
  `pic0.dds` files of other PS5 apps (flags `0xA1007`, `DXGI_FORMAT_BC7_UNORM` = 98, alpha mode 1); size 8,294,548 bytes.
- Folder install (`/data/homebrew/PPSA99587` through ShadowMountPlus): SMP copies the `*.png`, `*.dds` and `*.at9` files of
  `sce_sys` to `/user/appmeta/PPSA99587` **only at the first registration**. On a console where the tile already exists the
  background appears after `python3 scripts/native_app.py reregister --mode meta` (the tool now also writes `pic0.dds`/`pic1.dds`
  to `/user/appmeta/PPSA99587` and `/user/app/PPSA99587/sce_sys`, with a backup and the `restore` mode as for the icon;
  [REBRAND.md](REBRAND.md) “Home tile”) and a console restart. An install from the `.pkg` copies them by itself.
- The background files are in `PACKAGE_FILES` (`scripts/native_app.py`), so they go into the installer, the updater (the
  updater's file limit 8 → 10, `console/update_screen.c`) and the `.pkg`.

## 2. The `.pkg` package

### 2.1 What for

Distribution to other people: one file installed on a jailbroken console with a package manager, with no Mac, no pldmgr
and no installer payload. The existing path (`native_app.py install`/`update` through pldmgr, [DEPLOYMENT.md](DEPLOYMENT.md))
stays for development.

### 2.2 Building

```sh
python3 scripts/native_app.py pkg          # GPU build without --log-host, then packing
```

Output in `dist/pkg/`:

- `PS5-PC-Game-Launcher-<version>.pkg` — the package (a PS5 homebrew application debug fPKG),
- `PS5-PC-Game-Launcher-<version>.pkg.sha256`,
- `pkg-build-info.json` — version, build, Content ID, `contentVersion`, package version, size, SHA-256, file hashes, library
  revision, launch-readiness report and warnings.

Rules:

- The distribution package is always built **without** `--log-host` — the app then sends no UDP diagnostics to the author's
  Mac (`pkg_build.build_pkg` refuses a package with a log host set).
- Contents: exactly the app's package files (`PACKAGE_FILES`: `eboot.bin`, `sce_module/libc.prx`, `sce_sys/icon0.png`,
  `pic0.dds`, `pic1.dds`, `param.json`, `lapy.elf`, `psfwd/…`), copied into a clean folder `build/pkg-stage`; each file is
  checked against its hash in `dist/native-build-info.json`.
- Identifiers from `param.json`: Title ID `PPSA99587`, Content ID `XX0000-PPSA99587_00-PS5PCGL000000001` (since 1.2.13; before
  `UP9000-PPSA99587_00-PS5STEAM00000001` with Sony's prefix; the same Title ID and tile as the folder install), `contentVersion` from the app version ([VERSIONING.md](VERSIONING.md)).
- Package version (`NN.NN`, required by the format): `MAJOR.MINOR` of the app version (1.0.0 → `01.00`). The patch number is
  in the file name and in `contentVersion`.

### 2.3 The tool

- `packaging/pkgtool/` — a small .NET program (`Program.cs`, `pkgtool.csproj`, GPL-3.0-or-later) on the
  [LibProsperoPkg](https://github.com/drakmor/LibProsperoPkg) library (GPL-3.0-or-later). It calls
  `ProsperoPackageBuilder.Build` in `Homebrew` mode, format `DebugImage` (mount key from the Content ID and the zero passcode
  — no license/RIF).
- **Modules are not re-signed.** `eboot.bin` and `psfwd/eboot.bin` are already signed by `native_app.py` (SELF), `libc.prx`
  is a signed system module. But `lapy.elf` and `psfwd/launcher.elf` are raw ELF files the app itself sends to the ELF loader
  — the library's ready-made “homebrew packager” would turn every `*.elf` into a SELF and break them; that is why the tool
  uses the general builder with `LicenseFree=false`, `FakeSignSelfModules=false`.
- The library is **not in the repository**: `scripts/pkg_build.py` fetches it into `.toolchain/pkg-src/LibProsperoPkg` at the
  revision from `packaging/pkgtool/UPSTREAM.json` (it checks the revision and that the checkout is clean) and builds the tool
  with `dotnet build` into `build/pkgtool`. **On macOS in the container** `mcr.microsoft.com/dotnet/sdk:10.0` (Docker Desktop):
  .NET for macOS has no SHA3-256 (`SHA3_256.IsSupported` = false), which the PS5 PFS uses for its keys and digests — the first
  attempt on the host on 2026-11-02 ended with `PlatformNotSupportedException`. The repository is mounted at the same path,
  the NuGet cache lives in `.toolchain/nuget`. On Linux the .NET 10 SDK is enough. The library carries the data for
  signing PS5 (debug) packages — which is why we keep it outside the repository.

### 2.4 Permission to run the library

Building and running the tool executes code fetched from outside (LibProsperoPkg, .NET NuGet packages, the .NET SDK image).
In the 2026-11-02 session the assistant's automatic permission mode blocked this step, so the user runs
`python3 scripts/native_app.py pkg` in a terminal. The first run (the tool on the macOS host) stopped on the missing SHA3-256;
the second (the .NET container) built package 1.0.0.

### 2.5 Installing on the console

Requirements: a jailbroken PS5 with fPKG support (on FW 13.60: Relapse with `kstuff` — needed to run fPKG packages — and a
package installer, e.g. etaHEN “Direct Package Installer”/Itemzflow or PS5 Xplorer).

1. Copy `PS5-PC-Game-Launcher-<version>.pkg` to a USB drive (exFAT) or send it over the network with a package manager.
2. Install the package with the jailbreak's installer.
3. Start the “PS5 PC Game Launcher” tile. The app's data is outside the package (`/data/ps5pcgamelauncher`), so reinstalling
   and updating the package does not remove it.

**Note — a console with the folder install:** the package has the same Title ID (`PPSA99587`) as the install in
`/data/homebrew/PPSA99587` (ShadowMountPlus). Do not install the package next to an active folder install until trial P4 (§5)
confirms how the system and SMP behave then; remove the folder tile in SMP first (the data in `/data/ps5pcgamelauncher` stays).

## 3. Tests (host)

- `tests/test_bc7_dds.py` — the BC7 encoder (ASan/UBSan): a header identical to the PS5 files, an independent mode 6 decoder
  (PSNR > 36 dB on a noisy gradient, opacity), flat and two-colour blocks, refusal of bad sizes and input.
- `tests/test_pkg_build.py` — the `VERSION` format, `contentVersion`, the package version, the packing folder (exactly the
  package files, no links), refusals before the library is used (log host, stale `param.json`, a changed file).
- `tests/test_reregister.py`, `tests/test_update.py`, `tests/test_installer.py` — 10 package files, `pic0`/`pic1` in the META
  and `restore` modes.

## 4. Files

`scripts/home_background.py`, `packaging/bc7_dds.c`, `scripts/pkg_build.py`, `packaging/pkgtool/{Program.cs,pkgtool.csproj,UPSTREAM.json}`,
`scripts/native_app.py` (`render_background`, `write_param`, the `pkg` action), `console/reregister_screen.c`, `console/update_screen.c`.

## 5. PS5 trials

| No. | Trial | Expected |
| --- | --- | --- |
| P1 | Update (`native_app.py update`), then `reregister --mode meta`, console restart | the selected tile shows the new background; icon and name unchanged |
| P2 | Start from the tile | the launch-transition background (`pic1.dds`), the app starts normally |
| P3 | `reregister --mode restore` (rollback) | the previous metadata state comes back |
| P4 | `.pkg` on a console **without** the folder install (or after removing it in SMP): install, start, sign-in without QR (data in `/data`), a game | everything as with the folder install; background and icon from the package |
| P5 | Updating the `.pkg` with a newer version | the installer accepts the newer version; the data stays |

## 6. Package 1.0.0 does not start (2026-11-02) — signing variants

The user's trial: after installing `PS5-PC-Game-Launcher-1.0.0.pkg` the background worked, but the old folder install was what
started (the same Title ID, SMP mounts `/data/homebrew/PPSA99587`). After a full uninstall and an install from the package the
app **does not start**. The package had no log host, so it is unknown whether `eboot.bin` loaded at all.

The difference from homebrew packed by LibProsperoPkg: our `eboot.bin` (a SELF from the `native_app.py` tool) has the authority
id `0x3100000000000002` (like a dynamic library), while the library gives an executable (`e_type 0xFE10`)
`0x3100000000000001`; our `libc.prx` has the `0xEEF51454` container, while the library makes a `0x1D3D154F` SELF. The folder
install through SMP tolerates this; in a package (PFS) — probably not (UNVERIFIED).

Variants (`native_app.py pkg --sign a|b`):

| Variant | `eboot.bin`, `sce_module/libc.prx` | Name |
| --- | --- | --- |
| `a` | as in the folder install (signed by `native_app.py`) | `…-a.pkg` |
| `b` (default since 1.0.1) | the raw ELFs of the same build (`build/native/eboot.elf`, `libc.raw.elf`, hashes in `native-build-info.json` `raw_sha256`) fake-signed by the library's `ProsperoFself.MakeFself` | `….pkg` |

`lapy.elf` and `psfwd/launcher.elf` stay raw in both variants (the app sends them to the ELF loader).

Diagnostics (the author's console only): `python3 scripts/native_app.py pkg --diagnostic --log-host $LOG_HOST --sign b` →
`…-diag-b.pkg` with UDP logs; receiving: `/usr/bin/python3 scripts/native_app.py capture --host $PS5_HOST` before starting the
tile. No `app.start` = the loader refused a module (signature/package); `app.start` and further events = a problem in the app.
Environment check: the library's sample package `src/HomebrewTest/UP9000-PPSA99099_00-PROSPERO00000000-A0100-V0100.pkg`
(in `.toolchain/pkg-src/LibProsperoPkg`) — if it does not start either, the console lacks fPKG support (kstuff).

**A library bug with variant `b` (2026-11-02):** `IndexOutOfRangeException` in `ProsperoNapsLayoutBuilder.BuildU2c`. When the
image's block count (`NumUBlocks`) is a multiple of 8, the format has one more, trailing u2c group (`(NumUBlocks + 8) >> 3`), and
the code read its base from `first[8 * g]` — past the end of the array. Variant `a` built only because its sizes gave another block
count. The patch `packaging/pkgtool/patches/0001-naps-u2c-trailing-group.patch`: the trailing group's base = the terminator index
(as `Delta` does for blocks past the last one). `scripts/pkg_build.py` resets the fetched library to the pinned revision and
applies the patches of that folder (described in `UPSTREAM.json` `patches`). The earlier 17-minute “hang” of the same build had
no output (the progress was captured) — from now on the tool prints its progress with the time as it goes.
