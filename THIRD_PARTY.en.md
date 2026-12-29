# Dependencies and sample provenance

[Polska wersja](THIRD_PARTY.md)

For version 1.3.0, the app ZIP contains the launcher, Lapy helper, Home tile forwarder,
and Wine host (`pw.bin`). Wine modules and game compatibility components are distributed in the
[0.2.0-ps5steam.36 runtime release](../../releases/tag/runtime-0.2.0-ps5steam.36).
That release is also the source reference for `pw.bin`.

The notification ABI code in `src/main.c` is based on the `samples/hello_world/main.c` sample
from [ps5-payload-sdk v0.44](https://github.com/ps5-payload-dev/sdk/tree/v0.44/samples/hello_world).
Original sample: Copyright (C) 2023 John Törnblom, GPL-3.0-or-later.
The prototype's own code is also released under GPL-3.0-or-later; the licence text is in `LICENSE`.
The choice of licence does not mean the project or user data is published.

The SDK is downloaded from the author's repository and kept locally in `.toolchain/`.
According to its README, most of the SDK is GPLv3+, and the FreeBSD headers carry BSD licences.
LLVM is a separate dependency from Homebrew; its licence is Apache-2.0 WITH LLVM-exception.
We do not copy libraries or headers from Sony's official, closed SDK.

Client JSON parser: [cJSON v1.7.19](https://github.com/DaveGamble/cJSON/tree/v1.7.19),
Copyright (c) 2009–2017 Dave Gamble and cJSON contributors, MIT. The original files
and the licence are in `third_party/cjson/`, with pinned SHA-256 sums in UPSTREAM.json.
`src/contract_json.c` sets a nesting limit and locally silences SDK/macOS header
compatibility warnings when compiling the dependency; it does not change its sources.
Validation of UTF-8, duplicates, numbers, ranges and DTOs is the contract's own layer.

The host-side [jsonschema](https://github.com/python-jsonschema/jsonschema) 4.26.0 (MIT)
and its dependencies are pinned in `contract/requirements.txt` and installed in
`.toolchain/contract-python/`. They serve the diagnostic service and the tests;
they do not go into the PS5 package. The schema uses JSON Schema Draft 2020-12.

Mbed TLS 3.6.7 is built from the official archive whose checksum is pinned
in `network-deps.lock.json`. Authors: The Mbed TLS Contributors. Dual licence
Apache-2.0 OR GPL-2.0-or-later; the full text is kept in `third_party/mbedtls/LICENSE`.
The feature selection in `src/tls_config.h` is based on the `configs/config-suite-b.h` configuration.
[Source release](https://github.com/Mbed-TLS/mbedtls/releases/tag/mbedtls-3.6.7).
The declarations of the native network functions match the public APIs from
[SDK netdb.c](https://github.com/ps5-payload-dev/sdk/blob/v0.44/libc/netdb.c)
and [OpenOrbis Net.h](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/blob/master/include/orbis/Net.h).

Sources: [SDK](https://github.com/ps5-payload-dev/sdk),
[LLVM](https://llvm.org/docs/DeveloperPolicy.html#licensing).

## Graphics backend

The ABI declarations and VideoOut initialisation in `src/video_ps5.c` were adapted from
[SDL_ps5video.c](https://github.com/ps5-payload-dev/SDL/blob/ee4c47dc0d617b3bc8f35108f9956baf228a1322/src/video/ps5/SDL_ps5video.c),
Copyright (C) 1997–2018 Sam Lantinga. The memory layout algorithm in
`src/video_layout.c` was adapted from
[SDL_ps5tilemap.c](https://github.com/ps5-payload-dev/SDL/blob/37acbcac579944f196c1620c44b108cf52985749/src/video/ps5/SDL_ps5tilemap.c),
Copyright (C) 2026 John Törnblom. Both sources are under the zlib licence;
the full notices are kept in `assets/SDL-LICENSE.txt`. Our files are marked as adaptations;
they are not original SDL code. The project does not link the whole SDL library.

The ABI declarations and the pad initialisation scheme in `src/input_ps5.c` were adapted
from [SDL_ps5joystick.h](https://github.com/ps5-payload-dev/SDL/blob/ee4c47dc0d617b3bc8f35108f9956baf228a1322/src/joystick/ps5/SDL_ps5joystick.h)
and [SDL_ps5joystick.c](https://github.com/ps5-payload-dev/SDL/blob/ee4c47dc0d617b3bc8f35108f9956baf228a1322/src/joystick/ps5/SDL_ps5joystick.c),
Copyright (C) 1997–2015 Sam Lantinga, zlib. The full notice is included
in `assets/SDL-LICENSE.txt`; the sources are also pinned in `assets/graphics-sources.json`.

## Fonts

Barlow Regular and Barlow Semi Condensed SemiBold: Copyright 2017 The Barlow
Project Authors, [Barlow project](https://github.com/jpt/barlow), licence
SIL Open Font License 1.1, full text in `assets/fonts/OFL.txt`.
The files come from the Google Fonts repository. Exact revisions and SHA-256 sums are recorded
in `assets/fonts/sources.json`. `assets/font_data.h` contains glyph bitmaps
generated from these fonts by `scripts/generate_fonts.py`.
Pillow 12.0.0 is used only for generating fonts and for previews on the Mac;
it is not part of the code that runs on the PS5.

## Native app package

`third_party/native-app/` contains the build tools, the linker script,
the CRT and the sources of the start-module generator from ps5-native-app-boilerplate,
Copyright (C) 2026 BlackBearReloaded, GPL-3.0-or-later.
The exact source copy comes from
[the mpereiraesaa fork, revision 38c9175869f101c8ab7f2c14195c69c5e581e905](https://github.com/mpereiraesaa/ps5-native-app-boilerplate/tree/38c9175869f101c8ab7f2c14195c69c5e581e905).
The original BlackBearReloaded repository returned HTTP 404 at download time;
the available fork was used and the original authorship was kept. The file list and checksums
are in `third_party/native-app/UPSTREAM.json`; the full licence is in the same directory.

The pinned files remain unchanged. `scripts/native_imports.py` generates
a copy of the metadata reader in `build/native/elf_object.cpp` with one correction of our own:
for the `libSceAppContent` library the module name is `libSceAppContentUtil`.
The difference was confirmed by reading the export metadata on our own 13.60 console.
The package manifest records this mapping and the checksums of the generator sources. The resulting ELF
is additionally checked for the correct pair of names.
`console/appcontent_stub.c` contains only our own linker metadata;
its implementations do not go into the package. The app calls the system module.

`sce_module/libc.prx` is generated from these sources, not copied from the console
or from the closed SDK. The SHA-256 of the result must be
`e6ff45d16adf687855cc3b33b0c8a4132b6504360b221e0a34c7e99fb3ba0036`.
It is a loader compatibility module, not a C library implementation.
The host tool links zlib from macOS to compress the container.

## Node/TypeScript service — task 09

Host runtime: Node.js 22.23.2 (Node.js, MIT licence and the licences of components
in the distribution). The service code uses the built-in HTTPS, Crypto, FS and Net.
npm dependencies are pinned with archive integrity in service/package-lock.json:
Ajv 8.20.0 (MIT) with its dependencies; developer tools TypeScript 7.0.2
(Apache-2.0) and @types/node 22.20.5 (MIT). npm ci is run with --ignore-scripts.
The licence files stay in the installed node_modules packages; that directory
is not copied to the PS5 or to the source archive. The archive keeps the lockfile.

Sources: https://nodejs.org/ and https://github.com/ajv-validator/ajv,
https://github.com/microsoft/TypeScript and https://github.com/DefinitelyTyped/DefinitelyTyped.

## Steam QR — task 10

steam-session 1.9.4 (Alex Corn / DoctorMcKay, MIT), together with the dependencies pinned
in service/package-lock.json. Source: https://github.com/DoctorMcKay/node-steam-session.
It runs on the Mac and is not copied to the PS5 as a runtime. Our own adapter removes
the raw debug listener and exposes only the contract DTOs.

QR-Code-generator by Project Nayuki (MIT), C: third_party/qrcodegen/qrcodegen.c and .h,
revision 3c6d0b3cefb4e049dc337e82237c9644399716a8. The original sources and the licence
in the headers are kept unchanged; checksums are recorded in UPSTREAM.json and checked
before compilation. Our own wrapper limits the input to the Steam challenge and version 10.
On the native PS5 it maps the missing __assert symbol to an internal trap, keeping
invariant checks. Source: https://github.com/nayuki/QR-Code-generator.
The same files, unchanged (sums as above), are copied into the prospero-win runtime fork (patch 0059: `native/qrcodegen.c/.h`,
runtime `0.2.0-ps5steam.20`, the QR code of a web address a game opens — [docs/en/RUNTIME_20.md](docs/en/RUNTIME_20.md) §0.2);
built there without `assert` (`native/pw_url_qr.c`), the MIT licence in their headers and in the fork's `THIRD_PARTY.md`.

## Steam client session — task 12

steam-user 5.3.0 (Alex Corn / DoctorMcKay, MIT), types @types/steam-user 5.1.1
(MIT). Source: https://github.com/DoctorMcKay/node-steam-user.
Versions and integrity of all npm dependencies: service/package-lock.json;
installed with --ignore-scripts. The runtime runs only on the Mac.
The adapter disables file writes, automatic renewal and automatic web
login. For the pinned version it wraps the internal _getLoginSession to remove
raw debug listeners before tokens are used. Upstream files are not modified.

## Native Steam transport (section D)

Public protocol references: steam-session 1.9.4 and steam-user 5.3.0 (MIT),
with reference hashes in steam-protocol.lock.json. Their Node implementations
remain reference/test tools, not part of the PS5 native runtime.

miniz tinfl 3.1.0, Rich Geldreich and contributors, MIT: third_party/miniz/.
Upstream source: [miniz 3.1.0](https://github.com/richgel999/miniz/tree/3.1.0).
Unmodified upstream files are hashed in UPSTREAM.json; miniz_export.h is a
small generated export macro header. Only inflate is compiled.

Mozilla CA certificate data from the built-in root list distributed by
Node.js v22.23.2, MPL-2.0: assets/certificates/steam-roots.pem. Provenance, count
and SHA-256 are in the neighboring UPSTREAM.json. The generated public C
representation is src/steam_roots.h. No private keys are included.

## Sections E–G: game downloads, runtime, Steamworks, UI 2.0 (integration)

The exact URLs, revisions and SHA-256 sums of every file are in `third_party/*/UPSTREAM.json`
(and in the `PROVENANCE` files); below is a summary. Components marked “build/tests only” do not go
into the PS5 package.

### Compiled into the PS5 app

- **stb_image 2.30** — [nothings/stb](https://github.com/nothings/stb/tree/013ac3beddff3dbffafd5177e7972067cd2b5083),
  MIT or public domain (`third_party/stb/LICENSE`). `src/cover_image.c` compiles the vendored header with JPEG and
  PNG support. The revision and file hashes are in `third_party/stb/UPSTREAM.json`.
- **LZMA SDK 25.01** (Igor Pavlov, [ip7z/7zip](https://github.com/ip7z/7zip) revision
  `5e96a8279489832924056b1fa82f29d5837c9469`, archive SHA-256 `723adfb79067f4f6611a12228017f8528a617b23ec5e1b55273732f534015069`),
  public domain (file headers “Igor Pavlov : Public domain”; `License.txt` is the general 7-Zip notice).
  Only the `LzmaDec.c` decoder + headers in `third_party/lzma/`, compiled via `src/steam_lzma.c`.
- **zstd v1.5.7** (Meta Platforms, [facebook/zstd](https://github.com/facebook/zstd) revision
  `f8745da6ff1ad1e7bab384bd1f9d742439278e99`, archive SHA-256 `eb33e51f49a15e023950cd7825ca74a4a2b43db8354825ac24fc1b7ee09e6fa3`),
  dual licence BSD-3-Clause / GPL-2.0-only — we use it under **BSD-3-Clause** (`third_party/zstd/LICENSE`).
  Only the decompressor (`lib/common` + `lib/decompress`, without assembly, legacy and the compressor; 31 files
  with checksums), compiled via `src/steam_zstd.c`.
- **`--gpu` variant (RADV)** — built locally in Docker (`scripts/radv_build.py`, image
  `ubuntu:24.04@sha256:68ee22004a9109b44973313b02ff7b1de250f1de0f5ecb628d73f579aaff33ac`), statically linked only into the `--gpu`/`--gpu-probe` variants;
  provenance in `third_party/radv/PROVENANCE` and `UPSTREAM.json`:
  - Mesa 26.2.0 with the PS5 winsys — [mihawk-99/PS5_Mesa](https://github.com/mihawk-99/PS5_Mesa)
    `1ba9874f478657ccf6da72ce55f0260164cc0bd0`, MIT (Mesa, PS5 winsys, `wsi_common_videoout.c`), zlib (meson wrap) — Zlib;
  - `libps5platform.a` — the platform layer from [mihawk-99/PS5_PayloadSDK](https://github.com/mihawk-99/PS5_PayloadSDK)
    `611893fc25ef3e138f5bc2c90d829d8b58174cd2` (on the ps5-payload-sdk v0.42 release, SHA-256 `8cfbc7cd5811e719eb4f0c47eea668d3dc7b40bc8ab11c4a5031d40c23ec02da`),
    GPL-3.0-or-later; contains dlmalloc 2.8.6 and regex from musl 1.2.5 (MIT);
  - `libclang_rt.builtins-x86_64.a` (LLVM compiler-rt 18.1.8 from the Ubuntu package
    `libclang-rt-18-dev_18.1.8-20ubuntu11_amd64.deb`, member SHA-256 `61002d0f8fa316a09db9c97f47744cfa5866862e9dc3fdd554d7cf6fdc3c2566`), Apache-2.0 WITH LLVM-exception;
  - the linker script `ps5-pie-unwind.ld` and the link recipe from [mihawk-99/PS5_Vulkan](https://github.com/mihawk-99/PS5_Vulkan)
    `f410e67a0241b3e8edcdbcd2a9b285dfc4a412ed` (GPL-3.0-or-later, recipe moved into `scripts/native_app.py`)
    and PS5_VulkanTemplate `91179df7` `link-title.sh` (MIT);
  - Vulkan headers (Khronos Vulkan-Headers v1.4.354, SHA-256 `4ca3606e57728febf8aef097c9d7ba6c52385955bb4a6dc06fcf9fc3d76541de`), Apache-2.0 OR MIT.
  The release ZIP uses the GPU build and links libc++, libc++abi and libunwind from
  [ps5-payload-sdk v0.44](https://github.com/ps5-payload-dev/sdk/tree/v0.44) under Apache-2.0 WITH LLVM-exception.
  `radv_build.py` archives the pinned sources.
- **Shaders and the SDF rasteriser** (`src/shaders/*.glsl`, `src/draw_cpu.c`, `src/draw_list.c`) — ported
  from PS5_VKHomebrewUI revision `2188642afbcc8d84d36149124f3d9e39dc1b1a05` (`draw_list.cpp`,
  `src/gfx/vk/shaders/batch.{vert,frag}`), GPL-3.0-or-later; distance functions after Inigo Quilez (MIT).
  No files are vendored. Shader build tool: glslang 14.0.0 (SHA-256 `80bbb916a23e94ea9cbfb1acb5d1a44a7e0c9613bcf5b5947c03f2273bdc92b0`,
  BSD-3-Clause/BSD-2-Clause/MIT/Apache-2.0/GPL-3.0-or-later WITH Bison-exception) — nothing is linked.
- **SteamStub** (`src/steamstub.c`): 1.0 and 3.x (including start with TLS) — our own implementation based on public
  facts about the format, without Steamless code.
  **2.1 and 2.0 (x86)** — a port to C of the logic from Playden ([leolobato/playden-ps5](https://github.com/leolobato/playden-ps5),
  GPL-3.0, commit `41a52fcab0c5436c3777b189ad5d381a639b1b1c`, `src/runtime/steam_stub.cpp`: field detection from the start
  function, XOR chains, XTEA of SteamDRMP.dll, field patterns, AES/XOR of the code, entry point and checksum zeroing;
  see `docs/STEAMSTUB.md` §2.2). The test generators `wrap_v21`/`wrap_v20` in `tests/make_test_pe.py`
  are modelled on Playden's `tests/steam_stub_fixture.h`. The same Playden file (`Inspect3`/`Apply`) is also the source of
  the 3.x convention “code size = SizeOfRawData” (stolen block + first size − 16 B of the section; `wrap_v3(whole_section=True)`). Playden reproduces the behaviour of Steamless (atom0s, CC BY-NC-ND 4.0);
  Steamless code was neither read nor taken over.
- **Steamworks and Steam Cloud** (`src/steamworks_layer.c`, `src/steam_cloud.c`): our own code. The algorithm design
  is modelled on playden-ps5 `runtime/steamworks`, `cloud_sync`, `cloud_mapping` (GPL-3.0, no code copied);
  the list of Steamworks interfaces as facts from gbe_fork `tools/generate_interfaces` (LGPL-3.0); protobuf field
  numbers from [SteamDatabase/Protobufs](https://github.com/SteamDatabase/Protobufs).
- **psfwd tile format** — [heydemoura/ps5-forwarder-format](https://github.com/heydemoura/ps5-forwarder-format)
  `22e8762ad7dbd01e18bd8c0e95f86461fdf8aaf4`, GPL-3.0-or-later (`third_party/ps5-forwarder-format/`):
  the app ships the rebuilt tile `eboot.bin` and `launcher.elf` from `src-upstream/` with patches 0001–0006,
  plus the `sce_module/libc.prx` loader shim described above. The source and patch hashes are in
  `third_party/ps5-forwarder-format/UPSTREAM.json`. The reference library is used in host tests.
- **Lapy PS5 helper** — `lapy.elf` in the app ZIP uses the MIT-licensed helper listed in the historical notes below.
  The upstream revision and the title-specific helper hash are in `third_party/prospero-win/UPSTREAM.json` under `build.lapy`.
- **Windows helpers** — the launcher embeds its own GPL-3.0-or-later Steam2 and CEF helper DLLs.
  Source and build details are in [pe_helpers/README.en.md](pe_helpers/README.en.md).

### Runtime 0.2.0-ps5pcgl.47

See the [release notes](docs/en/RUNTIME_47.md) and [bundled notice](docker/runtime/deathloop/NOTICE.txt).
Fork 0181 adapts Leonardo Lobato’s Playden scheduling default (prospero-win b4f240364, LGPL-2.1-or-later).
0182 adds Wine 1321 under the same licence. 0183 and Wine 1322 adapt PC5 0270 / Wine 1129
(bornaradusin/PC5 `ad763b5612b4dbfc9c1c416f8d928b15b3dfa40b`, GPL-3.0).
DXVK 2.6.2-prospero3-ps5pcgl.3 includes 0008 under Zlib on both architectures.

The DEATHLOOP core (VKD3D-Proton 0003–0008, LGPL-2.1-or-later) draws on observations from Playden PS5_Mesa.
The private driver (GPL-3.0-or-later) includes Mesa 0022–0026 (MIT) and the Playden occupancy maps credited in 0023.
Its replacement `mspace.o` uses Doug Lea’s dlmalloc 2.8.6 (MIT-0) with heap 0001 and Mihawk’s wrapper
(GPL-3.0-or-later) from PS5_PayloadSDK `611893fc25ef3e138f5bc2c90d829d8b58174cd2`.

### Game runtime 0.2.0-ps5steam.36 (in-title)

The [runtime lock](third_party/prospero-win/UPSTREAM.json) records the inputs and patch hashes. See the release
linked above for the source asset and the [runtime build instructions](docs/en/RUNTIME_BUILD.md) for the build recipes.
`ps5pcgl-runtime.json` (up to runtime `0.2.0-ps5steam.36` `ps5steam-runtime.json`) lists runtime files and their hashes. Runtime notices are under `LICENSES/`,
`win/wine/share/wine/licenses/`, and the gbe_fork directory.

| Component | Version or revision | License and source |
| --- | --- | --- |
| Wine host (`pw.bin`), helper (`pw_child.elf`), and PS5 integration | prospero-win v0.2.0, `644e32e400c555e340d507383398c5d21b39b0b0`, with the 0.2.0-ps5steam.36 patch series through 0106 | LGPL-2.1-or-later for [prospero-win](https://github.com/mpereiraesaa/prospero-win). The linked host is distributed under GPL-3.0 with [native app boilerplate](https://github.com/mpereiraesaa/ps5-native-app-boilerplate) `9c0b994a048521af6fb84c73ded364504fe250e9` and [PS5 payload SDK v0.42](https://github.com/ps5-payload-dev/sdk/tree/v0.42), both GPL-3.0-or-later. The PRX builder uses boilerplate `30597512539e7edfde079cbcaf4a626bc0a948c5`. |
| Wine modules, fonts, locale data, and prefix template | Wine 11.17, `490f6d5dcbb2a5047345b8af88d114bbcaad69a8`, with upstream and fork patches | LGPL-2.1-or-later. [Wine source](https://gitlab.winehq.org/wine/wine) and the prospero-win patch series pin bundled code and data. See the bundled Wine notices below. |
| RADV (`libvulkan.prx`) | [PS5_Mesa](https://github.com/mpereiraesaa/PS5_Mesa) `01d70579b8d410d6a482e36c6f184798ae4c83ad`, patched to `4c20a72f082a48d82351f227ae9f3a0c2a094ca1` | Mesa is primarily MIT. The resulting module is GPL-3.0, with [PS5_Vulkan](https://github.com/mpereiraesaa/PS5_Vulkan) `8aee3afb37bcfad06f0c7d263b901040f08ebbd0` and [PS5_PayloadSDK](https://github.com/mihawk-99/PS5_PayloadSDK) `95c08f27386fc698f6bbe21dde3030140a41d10b` (GPL-3.0-or-later). |
| Mesa WGL/Zink | Mesa 26.2.0, [PS5_Mesa](https://github.com/leolobato/PS5_Mesa) `4778ff0a643eb7eb45d43c412d4d3d776444060c`, patched to `e80806494bab0843f9a3aa11a4a921bd23c8b489` | Primarily MIT. Mesa notices are in `LICENSES/mesa/`. The [llvm-mingw 20260922 UCRT toolchain](https://github.com/mstorsjo/llvm-mingw/releases/tag/20260922) provides LLVM runtime code (Apache-2.0 WITH LLVM-exception) and MinGW-w64 runtime code (component terms in `LICENSES/llvm-mingw/`). |
| DXVK | 2.6.2-prospero3-ps5steam.2 and optional 3.1.1-ps5steam.1 | Zlib. [PS5 fork](https://github.com/mpereiraesaa/dxvk) `4228f2e06b410df7ea3f552f07c2fd7c9d368df6` plus seven patches. [DXVK 3.1.1](https://github.com/doitsujin/dxvk) `b1a1c99ab52b687cf950d62c88bc2fa316b41663` plus nineteen patches. See `components.dxvk` and `components.dxvk3` in the lock. |
| VKD3D-Proton | 3.0.1-ps5steam.2 | LGPL-2.1-or-later, with MIT-licensed dxil-spirv and dxbc-spirv. [Source](https://github.com/HansKristian-Work/vkd3d-proton) at `3b10bd7a7ec6a7347e616cf8bea59333afec2255` plus the two patches in `components.vkd3d_proton`. |
| Files of CONTROL Resonant and Alan Wake 2 (`remedy/d3d12core.dll`, `libvulkan-remedy.prx`) | VKD3D-Proton and RADV as above, each with one more patch | Licensed as VKD3D-Proton and RADV are. The RADV patch is Leonardo Lobato's change from [PS5_Mesa](https://github.com/leolobato/PS5_Mesa/commit/e9b8b93203c171494853d0f98063f09f04ac5e50) (Playden), adapted. See `components.remedy`. |
| OpenAL Soft | 1.25.2 for x86 and x64 | LGPL-2.1-or-later, with BSD-style PFFFT terms in `LICENSE-pffft`. [Source and binaries](https://github.com/kcat/openal-soft/releases/tag/1.25.2). |
| FFmpeg, Wine Mono, Liberation fonts, gbe_fork | 8.1.3, 11.3.0, 2.1.5, release-2026_09_27 | FFmpeg LGPL-2.1-or-later, Wine Mono mixed licenses, Liberation OFL-1.1, gbe_fork LGPL-3.0-only. See the source links, license texts, and exact upstream revisions in the entries below. |
| FreeType and native PS5 module support | FreeType 2.13.3 and SDK v0.42 | [FreeType](https://download.savannah.gnu.org/releases/freetype/freetype-2.13.3.tar.xz) under the FreeType License. The module includes FreeType's copy of zlib (Zlib). PS5 modules use LLVM runtime pieces from the pinned SDK (Apache-2.0 WITH LLVM-exception). |
| Runtime TLS and root certificates | GnuTLS 3.8.13, Nettle 3.10.2, Mozilla CA bundle 2026-09-25 | [GnuTLS](https://www.gnupg.org/ftp/gcrypt/gnutls/v3.8/gnutls-3.8.13.tar.xz) is LGPL-2.1-or-later. Its bundled libtasn1 is LGPL-2.1-or-later, libunistring is LGPL-2.1-or-later with its Unicode tables under LGPL-3.0-or-later or GPL-2.0-or-later, and inih is BSD-3-Clause. [Nettle](https://ftp.gnu.org/gnu/nettle/nettle-3.10.2.tar.gz), including hogweed and mini-gmp, is used under LGPL-3.0-or-later. The [CA bundle](https://curl.se/ca/cacert-2026-09-25.pem) is MPL-2.0. |

Wine's imported code and data use the terms in `LICENSES/wine/NOTICES.md` and `LICENSES/wine/libs/`.
Those files cover Wine's bundled copies, including Capstone, FluidSynth, ICU, JPEG, JPEG XR, lcms2,
OpenLDAP, mpg123, musl, libpng, SymCrypt, libtiff, Wine's internal vkd3d, libxml2, libxslt, zlib, and LLVM libraries.
The pinned Wine tree and patches identify the source of those copies. FAudio uses the Zlib license. The rebuilt
XAudio2 modules use FAudio 26.10 via Wine commit `c23103d8083872c75cd4f9a5d6`. Inherited modules can also carry
the 26.09 import from the upstream Wine tree.

### Historical runtime provenance (separate title `PPSA99995`)

Built by `scripts/runtime_build.py` in Docker (images `ubuntu:24.04@sha256:68ee22004a9109b44973313b02ff7b1de250f1de0f5ecb628d73f579aaff33ac`);
pins in `third_party/prospero-win/UPSTREAM.json`:

- [ps5-payload-sdk `dfcd88c5`](https://github.com/ps5-payload-dev/sdk/tree/dfcd88c5b30c6afd60a8ee771e46fef23e6a6aa0) (GPL-3.0-or-later): startup code of the programs elfldr or pldmgr starts
  (`lapy.elf`, `pw_child.elf`, the app's payloads), from 1.5.0. Built from source, `toolchain.lock.json` → `payload_sdk`.
- **prospero-win v0.2.0** — [mpereiraesaa/prospero-win](https://github.com/mpereiraesaa/prospero-win)
  `644e32e400c555e340d507383398c5d21b39b0b0`, LGPL-2.1-or-later; release `prospero-win-v0.2.0.zip`
  (SHA-256 `7585efc624c2f8077c0d579a045ef808129a7b0bc525a9dd9c5c6db0c51626ca`). **Our fork** `0.2.0-ps5steam.1` (eboot SHA-256 `49ae1f91e704f356cf42566590af98b5c95286cfd573171a773251efee248431`)
  with patches in `third_party/prospero-win/patches/`:
  `0001` return to the calling title / `exit` (PS5Steam, LGPL-2.1-or-later),
  `0002` 128-game library (PS5Steam, the same change as PC5 0001),
  `0003` stick directions as keys (from bornaradusin/PC5 v1.3.0 `1109437a6d9df903f95bd497273189cb58f5e9d0`, LGPL-2.1-or-later).
  From `0.2.0-ps5steam.3` also `0004`/`0005` (DualSense), from `0.2.0-ps5steam.4` `0006`–`0014` (eboot SHA-256
  `9ad8a6b629cd110173b3cf9bf6cfa795751588ee8096ac3e622aa1d539deef71`; section “Runtime `0.2.0-ps5steam.4`” below).
  Title build foundation: ps5-native-app-boilerplate `9c0b994a048521af6fb84c73ded364504fe250e9` (GPL-3.0-or-later),
  ps5-payload-sdk v0.42 (SHA-256 `8cfbc7cd5811e719eb4f0c47eea668d3dc7b40bc8ab11c4a5031d40c23ec02da`), zlib 1.3.2 (SHA-256 `bb329a0a2cd0274d05519d61c667c062e06990d72e125ee2dfa8de64f0119d16`, Zlib).
- **Wine prefix template** — Wine `490f6d5dcbb2a5047345b8af88d114bbcaad69a8` + the prospero-win patch series
  (series SHA-256 `451b11db16ce1ef6193caf2e4f6838406938c01305ed25702f27fb338828ae1e`), LGPL-2.1-or-later; the host-only patch `docker/runtime/host-wine-no-fs32.patch`
  is not distributed. The `wineboot` output is not bit-for-bit reproducible (registry timestamps); reference zip
  SHA-256 `3a0e7209c7fdf789cf592c052b69038f01c434a435fabfa0424c1f1e90a34468` (1856 files).
- **DXVK 2.6.2-prospero2** — [mpereiraesaa/dxvk](https://github.com/mpereiraesaa/dxvk), Zlib
  (archive SHA-256 `c00c1cd7df7ce70e89130b61c1fcd2d3a18ac473f274a219da4478147e4f3c90`).
- **Lapy** — [mpereiraesaa/PS5-Lapy-JB-Daemon](https://github.com/mpereiraesaa/PS5-Lapy-JB-Daemon)
  v0.3.2-experimental `b48b7d7236eca25c7b9dfd6c040c763ae05dde80`, MIT; released `lapy.elf` SHA-256 `43fab6d8045b525403f025a7b15e313aeaeac174bba6bff19a32b0000293c647`,
  helper for `PPSA99587` SHA-256 `7d52677d4b3b50e5363109e454dcd50829bf3252848a7041d107dc7422985752`. The `/data` grant protocol was reimplemented from scratch
  in `src/lapy_client.c`.
- **gbe_fork** `release-2026_09_27` — [Detanup01/gbe_fork](https://github.com/Detanup01/gbe_fork)
  `7103add7ca6ef3ef8353279219880068f2494fc8`, LGPL-3.0-only (`third_party/gbe_fork/LICENSE`); archive
  `emu-win-release-vs22.7z` SHA-256 `300186c34f49a9ea75b33ce2af299267cc1dad0225cf45e81a229578d4e11c85c85`. Only the following go into the runtime package:
  unmodified `release/regular/x86/steam_api.dll` (`cae4372bceda997d6c73cebc1c14eb27d39b74a7999d8f28384bdfd8d746a79c`) and `x64/steam_api64.dll` (`70d9826a402d3a78b0c07e9f7ea7c6832468a1113013f31ea570fccaa5445ea9`), swapped
  in the game folder only after a confirmed licence; since 2026-10-26 also the unmodified `release/steamclient_experimental/`
  `steamclient.dll` (`64ce34be…4345`), `steamclient64.dll` (`319051c7…90d3`), `GameOverlayRenderer.dll` (`1d5774dc…65ab`),
  `GameOverlayRenderer64.dll` (`2348ed93…8a75`) — copied into the game in steamclient mode (games that check the signature of
  `steam_api.dll`) — and `steamclient_loader_x86.exe`/`_x64.exe` (only in the package, unused); full checksums in
  `third_party/gbe_fork/UPSTREAM.json`. `steamclient_extra*` are never distributed.

### Host tests only

- **prospero-win-parsers** (`third_party/prospero-win-parsers/`, prospero-win v0.2.0 `644e32e400c555e340d507383398c5d21b39b0b0`, LGPL-2.1-or-later):
  parsers for the profile, input presets, `profiles.lst` and runtime argv — a contract test only, outside `src/`.
- **SteamKit fixture** ([SteamRE/SteamKit](https://github.com/SteamRE/SteamKit) `2049844fdf746420c9f31a9575d4b75c40a5d575`,
  `SteamKit2/Tests/Files`, LGPL-2.1): the depot 440 manifest and CDN chunks as protocol vectors
  (`tests/fixtures/steam_manifest/PROVENANCE.md`, `tests/fixtures/steam_chunk/PROVENANCE.json` with checksums);
  test data, not code.

### Historical runtime `0.2.0-ps5steam.4`

Built by `scripts/runtime_build.py` (`title`, `wine-ps5`, `components`, `template-overlay`, `package`);
pins in `third_party/prospero-win/UPSTREAM.json` (`fork`, `wine_ps5`, `components`), description: `docs/RUNTIME_04.md`.

- **prospero-win fork patches 0006–0014** (`third_party/prospero-win/patches/`, LGPL-2.1-or-later, authorship kept
  in the headers): `0006`/`0007` — bornaradusin/PC5 v1.8.7 `cca889738e922229d73cd314888c9ce88faef801`
  `patches/prospero-win/0009` (SHA-256 at PC5 `8fc0cdbfa8a44e432fda2691af7b8852a1a132d3d43c7f85a502d3c6ab8be2c5`)
  and `0011` (`86dbed4611582e11effb985a19a5f5df41f0ebdfdff4cd721ea40d7281678039`), author bornaradusin; `0008` — PC5 `0037`
  (`b3a975bf2cdc5a1e3cc6478ba6d07949bb54b5018c9c0196cfd17d145590cd13`), author SuperLeiyan; the Wine patches 0490/0491 in them
  are byte for byte as in PC5. `0010` — upstream prospero-win #695 `14f106e043098c542e0b14707c8483c7fc1c4869` (Jonathan Litten).
  `0011`–`0013` — our own (key names as in Playden `leolobato/playden-ps5` `9f5a7cbe`, GPL-3.0: names only, no code).
  `0014` — our own, brings in byte for byte the Wine patch `0919-dnsapi-report-unavailable-unix-backend.patch` from PC5 `0021`
  (SHA-256 of the PC5 file `02a524f9796de3e68fcfd9e753d970895ea95930e272558a560c08c500013fed`, of patch 0919
  `87cad6d86c1f3c98dccee27e226249dbc4ae4218a153f49e2baaa588e054124b`; its header points to MihawkOS 0965).
- **FFmpeg 8.1.3** — [github.com/FFmpeg/FFmpeg](https://github.com/FFmpeg/FFmpeg), tag `n8.1.3`, commit
  `1041abdc962f4cc4f394aa8de9dc5236c0c3b9e7` (pinned by `tools/build_ffmpeg_ps5.sh` from fork patch 0006 = PC5 0009;
  `build-wine-ps5.sh` checks it against `UPSTREAM.json`). Release archive `ffmpeg-8.1.3.tar.xz`, SHA-256
  `7138d28c96d9d3e3af4ee3d8cad72741f8ffb40da90c1112235dea3ecd3178a3`, the `.asc` signature verified with the release key
  `FCF986EA15E6E293A5644F10B4322F04D67658D8`; content equal to the commit. **LGPL-2.1-or-later**: the PC5 configuration without
  `--enable-gpl/--enable-nonfree/--enable-version3` (in `config.h` of the `.4` build: `CONFIG_GPL 0`, `CONFIG_NONFREE 0`,
  `CONFIG_VERSION3 0`, `FFMPEG_LICENSE "LGPL version 2.1 or later"`). Statically in `winedmo.prx` and `winegstreamer.prx`;
  licences in the package: `win/wine/share/wine/licenses/ffmpeg/` (`COPYING.LGPLv2.1`, `LICENSE.md`). Build: nasm 2.16.01
  (Ubuntu 24.04, image `ps5steam-runtime-wineps5:2`). H.264 and AAC are covered by patents (MPEG LA / Via LA) — a note for
  private, non-commercial homebrew, not a blocker. The earlier FFmpeg 8.1.1 attempt (`scripts/codecs_build.py`,
  `winedmo.prx` `830b7a0e…` added manually on the console on 2026-10-27) is superseded.
- **VKD3D-Proton 3.0.1** — [HansKristian-Work/vkd3d-proton](https://github.com/HansKristian-Work/vkd3d-proton)
  `3b10bd7a7ec6a7347e616cf8bea59333afec2255`, LGPL-2.1-or-later (dxil-spirv, dxbc-spirv: MIT); release
  `vkd3d-proton-3.0.1.tar.zst` SHA-256 `3cf2315522af5e43605ef6d3c41dad91387040bf97199934f3f7ab76caaa2f0c`; rebuilt
  (`scripts/runtime04_pe.py vkd3d-build`, reproducibly) with the PC5 patch `patches/vkd3d-proton/0001` (FL 12_0 with tiled
  resources tier 1, byte for byte, SHA-256 `e7c50f485b42506098c371af7a3c283ceafeb7f5a0450d4cc935e85c3ee6772a`,
  `third_party/prospero-win/patches/vkd3d-proton/`). `d3d12.dll`/`d3d12core.dll` (checksums in `UPSTREAM.json`) in the prefix
  template; licences in `win/wine/share/wine/licenses/vkd3d-proton/`, the patch in `ps5steam-source/vkd3d-proton/`.
- **Wine Mono 11.3.0** (the version required by Wine 11.17: `WINE_MONO_VERSION`) — [dl.winehq.org](https://dl.winehq.org/wine/wine-mono/11.3.0/),
  archive `wine-mono-11.3.0-x86.tar.xz` SHA-256 `54a1b0111c3fe4b785eae688af94d27e64995707ad648b6fee8000381b80d298`;
  in the package without `lib/mono/*-api` (compiler reference assemblies) and without 156 symbolic links: 519 files,
  127 202 289 B, tree checksum in `UPSTREAM.json`. `wine-mono-11.3.0-x86.msi`
  SHA-256 `df2dfc1665c2511882e7cabd56eafd0c0a3d94e5a7e86f969277f6c189d418d3` — from it `winemono-support.msi`:
  60 files of `drive_c/windows/Microsoft.NET` in the template and 53 .NET registry keys (`docker/runtime/prefix-dotnet.reg`).
  Mixed licences according to [COPYING](https://gitlab.winehq.org/mono/wine-mono/-/raw/wine-mono-11.3.0/COPYING)
  (SHA-256 `0265443ffc97c9450dbcf402c2430bf9fe87d7a6c92d5d7684fcecfe749bf75d`, in the package
  `win/wine/share/wine/licenses/wine-mono/COPYING`): Mono — MIT X11 or LGPL (ICSharpCode.SharpZipLib — GPL with exception),
  Mono Basic — MIT/LGPL-2, FNA — MS-PL/MIT, FAudio/FNA3D/MojoShader/SDL — zlib, FNAMF, winforms, WPF, monoDX,
  System.Speech and the rest — MIT. Files unchanged.
- **Media Foundation registrations** `docker/runtime/prefix-media.reg` — from the PC5 v1.8.7 package `PPSA11018.zip`
  (SHA-256 `070339b4055c66f7abf9e4ec0ec4aaf803c9ffa736875448ff6f4f96fc42caa7`) `pc5/prefix-media.reg`
  (`a8657e20511761d5eec2908531ee9d36109c7989700092f7cb94a0e4f55f09af`) without the four HID/WINEBUS device sections;
  Wine registration data (LGPL-2.1-or-later).
- **Preparation tool only** (`scripts/codecs_build.py`, not in the `.4` package): FFmpeg 8.1.1 — archive
  [ffmpeg-8.1.1.tar.xz](https://ffmpeg.org/releases/ffmpeg-8.1.1.tar.xz) SHA-256
  `b6863adde98898f42602017462871b5f6333e65aec803fdd7a6308639c52edf3` (signature verified with the same key), configuration
  LGPL only; from it the `winedmo.prx` `830b7a0e…` of the 2026-10-27 trial, which `.4` replaces.
- **Host test only** (`scripts/codecs/host-test.sh`, image `scripts/codecs/Dockerfile.mfhost`): Ubuntu `ffmpeg`
  (24.04 package, GPL, with libx264) creates only the test files `test.mp4`/`test.webm`; it does not go into the package.
  `mftest.exe` and `hello.cs` are our own code (GPL-3.0-or-later).
- **Local games heuristic** (`src/local_games.c`, `docs/LOCAL_GAMES.md`) — the rules for choosing the `.exe` program (the `Games/` folder
  on the drive, preference for `-Shipping`, demoting small launchers and tools) **written from scratch** based on
  the description of how PC5 works (`title/pc5_source.c`, bornaradusin/PC5, LGPL-2.1-or-later). PC5 code is neither copied nor
  pinned (informational entry, no checksums).
- **Liberation fonts 2.1.5** (runtime `0.2.0-ps5steam.19`, the prefix template, `docs/en/RUNTIME_19.md` §0.6) —
  [liberationfonts/liberation-fonts](https://github.com/liberationfonts/liberation-fonts), SIL Open Font License 1.1;
  12 files `Liberation{Sans,Serif,Mono}-*.ttf` from the Ubuntu package `fonts-liberation_2.1.5-3_all.deb` (SHA-256
  `065c2ab1abc9108b17d401016dc594b79750904390f095845c93bb06e1153acc`), unmodified, under the Windows names (`arial*.ttf`,
  `times*.ttf`, `cour*.ttf`) in the template's `drive_c/windows/Fonts`; the licence (`LICENSE` 2.1.5, SHA-256
  `93fed46019c38bbe566b479d22148e2e8a1e85ada614accb0211c37b2c61c19b`) in the runtime package at
  `win/wine/share/wine/licenses/liberation-fonts/LICENSE`; each file's digest in `UPSTREAM.json` `components.liberation_fonts`.
  The Visual C++ 2010–2013 registry values (`docker/runtime/prefix-vcredist.reg`) follow PC5 2.2.6 (`title/pc5_game.c`,
  LGPL-2.1-or-later; values only, no code). Wine patch 1083 (fork 0057) extends 1049/1050 from PC5 0985/0986.
- **Noto Sans CJK SC Regular 2.004** (runtime `0.2.0-ps5pcgl.39`, prefix template) —
  [notofonts/noto-cjk](https://github.com/notofonts/noto-cjk/tree/523d033d6cb47f4a80c58a35753646f5c3608a78),
  SIL Open Font License 1.1. The unmodified [NotoSansCJKsc-Regular.otf](https://raw.githubusercontent.com/notofonts/noto-cjk/523d033d6cb47f4a80c58a35753646f5c3608a78/Sans/OTF/SimplifiedChinese/NotoSansCJKsc-Regular.otf) (SHA-256
  `2c76254f6fc379fddfce0a7e84fb5385bb135d3e399294f6eeb6680d0365b74b`) is installed at
  `drive_c/windows/Fonts/NotoSansCJKsc-Regular.otf`. The upstream [LICENSE](https://raw.githubusercontent.com/notofonts/noto-cjk/523d033d6cb47f4a80c58a35753646f5c3608a78/LICENSE) (SHA-256
  `6a73f9541c2de74158c0e7cf6b0a58ef774f5a780bf191f2d7ec9cc53efe2bf2`) is installed at
  `drive_c/windows/NotoSansCJK-LICENSE.txt`. Both files are pinned in `UPSTREAM.json` under `components.cjk_fonts`.

## Version 1.0.0: sounds, Home background, `.pkg` package (2026-11-02)

- **Interface sounds** (`src/ui_sound.c`) — synthesized in our own code, no samples. The `sceAudioOut*` calls (system user,
  main port, S16 stereo, 48 kHz) as in the
  [SDL for PS5](https://github.com/ps5-payload-dev/SDL/blob/ee4c47dc0d617b3bc8f35108f9956baf228a1322/src/audio/ps5/SDL_ps5audio.c)
  audio backend (zlib, the same revision as the video backend above); no code is copied. The `libSceAudioOut` library — a
  system import from the ps5-payload-sdk v0.44 SDK.
- **Home background** (`scripts/home_background.py`, `packaging/bc7_dds.c`) — our own art and BC7 encoder (GPL-3.0-or-later).
  The `pic0.dds`/`pic1.dds` header format was read from the `sce_sys/pic0.dds` file of the
  [OpenNOW-PS5](https://github.com/OpenCloudGaming/OpenNOW-PS5) project (only the first 300 bytes, for comparison; the file
  is not included). Format requirements: [OpenNOW-PS5 docs/PLATFORM_NOTES.md](https://github.com/OpenCloudGaming/OpenNOW-PS5).
  Metadata copying by ShadowMountPlus (`src/sm_install.c`, `copy_sce_sys_to_appmeta`) — for the description only.
- **The `.pkg` package** — the tool `packaging/pkgtool` (our own, GPL-3.0-or-later) on the
  [LibProsperoPkg](https://github.com/drakmor/LibProsperoPkg) library (SvenGDK/drakmor, **GPL-3.0-or-later**), revision
  `be79990357efa6c1a873ae7443dec6e640172914` (`packaging/pkgtool/UPSTREAM.json`). The library is **not included** in the
  repository or in the app: `scripts/pkg_build.py` fetches it into `.toolchain/pkg-src/` only to build the package (it carries
  the data for signing PS5 packages and the `right.sprx` module, which the library puts into the package). Needs the .NET 10 SDK.
- **libmspack v1.11** ([kyz/libmspack](https://github.com/kyz/libmspack), `305907723a4e7ab2018e58040059ffb5e77db837`,
  **LGPL-2.1-or-later**, `third_party/libmspack/COPYING.LIB`) — the MS Cabinet decompressor (`cabd`, LZX, MSZIP, Quantum) for the
  PhysX libraries from the installer shipped with a game ([docs/en/PHYSX.md](docs/en/PHYSX.md)); files and hashes in
  `third_party/libmspack/UPSTREAM.json`, compiled unchanged through `src/mspack_*.c`. libmspack's test files in
  `tests/fixtures/libmspack/` (tests only). NVIDIA PhysX libraries are not included in the project: the app takes them from the
  installer that is in the user's game folder.

## Community game-fix data

- **umu-protonfixes** ([Open-Wine-Components/umu-protonfixes](https://github.com/Open-Wine-Components/umu-protonfixes),
  `9466f1e`, **BSD-2-Clause**, Copyright (c) 2018, Chris Simons) — only the per-game fix **data** (`[debug] env` variable names
  and values, DLL load orders, arguments, registry values) in `assets/game_fixes.tsv` → `src/game_fixes_data.h`.
  `scripts/game_fixes_gen.py extract` reads the fix files with Python's `ast` module (nothing of them is executed); no Python code
  enters the project. The licence text is also in the header of `src/game_fixes_data.h`; condition 2 of the licence (the notice
  reproduced with a binary distribution) is met by this document:

    Copyright (c) 2018, Chris Simons
    All rights reserved.

    Redistribution and use in source and binary forms, with or without
    modification, are permitted provided that the following conditions are met:

    1. Redistributions of source code must retain the above copyright notice, this
       list of conditions and the following disclaimer.

    2. Redistributions in binary form must reproduce the above copyright notice,
       this list of conditions and the following disclaimer in the documentation
       and/or other materials provided with the distribution.

    THIS SOFTWARE IS PROVIDED BY THE AUTHOR AND CONTRIBUTORS "AS IS"
    AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
    IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
    DISCLAIMED. IN NO EVENT SHALL THE AUTHOR OR CONTRIBUTORS BE LIABLE
    FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
    DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
    SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
    CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
    OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
    OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

- **MihawkOS** `docs/PROTON_GAME_KNOWLEDGE.md` (mihawk-99/PS5_MihawkOS `ee6f530`, GPL-3.0-or-later) — the knowledge which Proton/Wine
  switches act on a PS5 and the "data, not code" rule; the deny-lists in `scripts/game_fixes_gen.py` are written anew.

## Steam Online 1.5.0

The [helper sources and core tests](steam_online/host) adapt `tools/steam-host` and `tests/steam_host_core_test.cpp` from [Playden](https://github.com/leolobato/playden-ps5/tree/885008491202515f8c22ab4e5b3f8e2f7a8fa2ae) by Leonardo Lobato, GPL-3.0-or-later. Changes include bilingual messages, session expiry and the ready handshake. Persistent helper logging and the test login bypass were removed.

The notification channel and Wine 1307 adapt [prospero-win](https://github.com/leolobato/prospero-win/tree/e15fc3af1137f73b37e7a31295a000df5733fd24) from Playden, including Wine patches 1034 and 1059, [LGPL-2.1-or-later](steam_online/runtime/COPYING.LGPL). See fork patches 0164 and 0165. Distribute corresponding sources and notices with the binaries. The app package excludes Valve’s client.
