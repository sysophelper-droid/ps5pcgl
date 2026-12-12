# prospero-win fork patches (PS5Steam)

PS5Steam ships the prospero-win runtime (title `PPSA99995`) as the pinned
upstream release **v0.2.0** (`644e32e400c555e340d507383398c5d21b39b0b0`,
LGPL-2.1-or-later) with one file replaced: `eboot.bin`, rebuilt from that
revision with the patches in `patches/`, applied in order with `git am`.
Since runtime `0.2.0-ps5steam.2` a second file is replaced:
`win/wine/lib/wine/x86_64-unix/ntdll.prx`, rebuilt by prospero-win's own
`tools/build_wine_ps5.sh` from that revision plus the upstream commits in
`upstream-patches/` (today only `083d450`, #688 "ntdll: report the PS5
title's memory budget", Wine patch 0603), applied in order with `git am`.
Since runtime `0.2.0-ps5steam.3` (native DualSense) the Wine build also
applies this folder's `patches/` after `upstream-patches/` (PC5 0004 changes
Wine: patches 0474-0476 and `tools/build_wine_ps5.sh`), and the package
replaces `x86_64-unix/xinput1_3.prx` and the PE modules `ntdll.dll`,
`xinput1_3.dll` (i386, x86_64) and `wow64win.dll` (x86_64) too.
Since runtime `0.2.0-ps5steam.4` the series also carries PC5's game videos
(0006-0008: winegstreamer's Unix side on FFmpeg 8.1.3, LGPL-only), upstream's
DualSense vibration mode (#695, 0010), our dead zones and rumble strength
(0011-0013) and PC5 0021's dnsapi fix (0014, Wine patch 0919). The package then
replaces `x86_64-windows/dnsapi.dll` and `i386-windows/dnsapi.dll` too and adds
four modules the release lacks (`wine_ps5.added`): `x86_64-unix/winedmo.prx`,
`x86_64-unix/winegstreamer.prx` and the PE `winegstreamer.dll` (i386,
x86_64). It also carries the components of `UPSTREAM.json` `components`:
Wine Mono 11.3.0 (without `lib/mono/*-api`) in `win/wine/share/wine/mono`, the
licences of FFmpeg, VKD3D-Proton and Wine Mono in `win/wine/share/wine/licenses`,
and the registry fragments `prefix-media.reg` and `prefix-dotnet.reg` the app
merges once into older prefixes. VKD3D-Proton 3.0.1 with PC5's
`patches/vkd3d-proton/0001` (kept in `patches/vkd3d-proton/`, not part of the
`git am` series), winegstreamer.dll and winemono-support's `Microsoft.NET`
go into the prefix template (`scripts/runtime_build.py template-overlay`).
Everything else in the release (the other Wine PRX, PE DLLs, Mesa, libc.prx,
lapy.elf) is unmodified. Pins and hashes: `UPSTREAM.json` (`fork`,
`wine_ps5`, `components`). Build and package: `scripts/runtime_build.py
title|wine-ps5|components|template-overlay|package` (docs/RUNTIME_BUILD.md,
docs/RUNTIME_04.md).

| Patch | Origin | What it adds |
| --- | --- | --- |
| 0001 | PS5Steam | `return=<TITLE>`, `session=<uuid>`, `exit=1` launch words; LncUtil/SystemService launch of the caller when the game ends (`native/pw_title_return.c`) |
| 0002 | PS5Steam (as PC5 0001) | library of 128 profiles instead of 32 |
| 0003 | bornaradusin/PC5 v1.3.0 0003 | `[input] left_stick_up … right_stick_right` keys |
| 0004 | bornaradusin/PC5 v1.3.0 (`1109437a`) 0004, rebased (context only) | `[input] mode = dualsense`: the controller as a USB DualSense (HID device in the game's process, Wine patches 0474-0476) |
| 0005 | PS5Steam | dualsense mode without PC5's title code: the game's light bar and trigger effects through libScePad |
| 0006 | bornaradusin/PC5 v1.8.7 (`cca88973`) 0009, rebased (context only; author kept) | winegstreamer's Unix side on FFmpeg 8.1.3 (Wine patch 0490), `winedmo.prx` and `winegstreamer.prx`, `tools/build_ffmpeg_ps5.sh` |
| 0007 | PC5 v1.8.7 0011 (author kept) | `package_release.sh` carries `winegstreamer.dll` |
| 0008 | PC5 v1.8.7 0037 (SuperLeiyan), rebased (context only) | Wine patch 0491: each read request of the media parser answered once |
| 0009 | — | unused |
| 0010 | mpereiraesaa/prospero-win #695 (`14f106e`, Jonathan Litten), cherry-picked (context only) | `scePadSetVibrationMode(handle, 2)` after `scePadOpen`: rumble on the DualSense |
| 0011 | PS5 PC Game Launcher (key names as Playden's) | `[input] stick_deadzone`, `trigger_deadzone` (0-50), `rumble` (0-100) |
| 0012 | PS5 PC Game Launcher | the dead zones and the rumble strength on the game's XInput controller and DualSense |
| 0013 | PS5 PC Game Launcher | `scePadSetVibrationMode`'s result in the log |
| 0014 | PS5 PC Game Launcher, adding PC5 0021's Wine patch 0919 byte for byte (MihawkOS 0965) | dnsapi without its Unix side reports `ERROR_NOT_SUPPORTED` instead of crashing; dnsapi among the PE modules |

Later patches are described in `UPSTREAM.json` (`fork.patches[].origin`) and
in `docs/RUNTIME_*.md`. Runtime `0.2.0-ps5steam.21` adds 0060 (upstream #698
`2ccffbbd`, ported by hand: VideoOut's pending flips drained before the title
leaves) and 0061-0072: one patch per group of the peers' fixes (PEERS
2026-11-16 items 1-19), each adding its Wine patches 1085-1121 (authors and
"Ported from" lines kept in each Wine patch), its `wine/ps5` headers, host
tests and build-script lines - net 0061 (1085-1088), memory 0062 (1089-1094,
exported with two lines of context because its `pw_wine_dmem_ps5.c` hunk
sits next to a line upstream-patch 0001 changes), disk 0063-0065 (PC5 0120
and 0132 as they are, then Wine 1095-1096), ntdll 0066 (1097-1100), misc
0067 (1101-1104), d3dx9 0068 (1105-1106), crypto 0069 (1107-1109), media
0070 (1112-1119), GPU 0071 (1120-1121) and the title's `[debug] env LC_ALL`
(0072). They add iphlpapi, msvcp80, msvcp90, d3dx9_24 ... d3dx9_43,
dbghelp, colorcnv, msvproc, mfplat, mfreadwrite and mf to the PE modules the
runtime ships. RADV's `patches/radv` gains 0011 (leolobato/PS5_Mesa
`15f78ec3`: pixel shaders in wave32, `RADV_PS5_PS_WAVE64=1` restores wave64)
and 0012 (PC5 `patches/radv/0011`: PCI ID 1002:73DF).
The PE components gain `patches/dxvk/0007` (leolobato/dxvk `7337645d`, PR
doitsujin/dxvk#6028: a shared D3D11 fence that cannot be exported gives out
no handle; DXVK `2.6.2-prospero3-ps5steam.2`) and `patches/vkd3d-proton/0002`
(PC5 vkd3d-proton 0002 with MihawkOS vkd3d 0003's `OpenSharedHandle` guard:
shared resources without `VK_KHR_external_memory_win32`; VKD3D-Proton
`3.0.1-ps5steam.2`); like 0001-0006 and 0001 they are built by
`scripts/runtime04_pe.py`, not applied with `git am`. Details:
docs/RUNTIME_21.md. Runtime `0.2.0-ps5steam.22` adds 0073 (ours): in xinput
mode the touchpad's click is XInput Back and Create is no XInput button (the
console's capture menu and the title's combinations), where v0.2.0 had Create
as Back and the touchpad as Guide; only the title changes
(docs/RUNTIME_22.md).

The patches, like prospero-win, are LGPL-2.1-or-later; each taken patch keeps
its author and names its source commit and the source file's SHA-256 (in the
commit message and in `UPSTREAM.json`). The package carries them beside the
binaries (`homebrew/PPSA99995/ps5steam-source/`, the upstream commits in its
`upstream/` folder, the VKD3D-Proton patch in `vkd3d-proton/`).

The Wine prefix template (`scripts/runtime_build.py template`) is made by a
host Wine of the same revision and patch series. On an Apple Silicon Mac that
Wine is cross-compiled and runs under Rosetta, which has no 32-bit mode, so
the template build also uses prospero-win's own IA-32 DBT (`wine/wowprospero`)
and a host-only ntdll.so change (`docker/runtime/host-wine-no-fs32.patch`,
the `__PROSPERO__` behaviour: no 32-bit `%fs` selector). Neither is shipped:
they are tools of the template build (docs/RUNTIME_BUILD.md, D8/D9).
