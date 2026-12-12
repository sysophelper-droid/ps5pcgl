# Visual C++ libraries from the game's installers

[Polska wersja](../VC_REDIST.md)

Status: **confirmed on PS5 2026-11-02** (version 1.0.9, build `52027dbaee2b`): Fahrenheit: Indigo Prophecy Remastered (Steam 312840)
— the VC 2005 depot downloaded with the game's update, `mfc80.dll` (1,101,824 B) written beside `FahrenheitSub.exe`, Wine loads it
(`Loaded …\MFC80.DLL … native`), the game works.

## 1. Problem

On Windows, Steam runs the Visual C++ installers (`vcredist_x86.exe`, `vc_redist.x64.exe`) at a game's first start, from the
shared “Steamworks Common Redistributables” depots (app 228980) or from the game's `_CommonRedist`. The console cannot start
a second process, and the app did not download shared depots at all. Wine has most libraries built in (CRT `msvcr*`,
`msvcp*`, `vcruntime*`, `atl*`, `vcomp*`), but not **MFC** (`mfc80.dll`, `mfc90.dll`, `mfc140.dll`…). A game that imports MFC
ends before its first frame: `import_dll Library MFC80.DLL … not found`, `c0000135`.
Example: `FahrenheitSub.exe` (Fahrenheit: Indigo Prophecy Remastered).

## 2. Download (Steam)

`steam_depot_vc_redist`: shared depots of app 228980 named “VC <year> Redist” (or, without a name, 228981–228989 — VC++ 2005…2022; 228990 is DirectX; since 1.0.11, because Horizon Zero Dawn lists depot 228988 without a name), no larger
than 128 MiB, are selected together with the game and go into its folder (`_CommonRedist/vcredist/<year>/…`). The name,
manifest gid and size come from app 228980's appinfo (one PICS request per game). The other shared redistributables
(DirectX, .NET, XNA…) are still skipped. The manifest request code is asked of app 228980 (`depotfromapp`), the depot key
as for any depot; a refused key skips the depot with a note (`depot.failed 4225`) and the install goes on.

Installed games get these depots with their next update (a new depot in the selection = an update to download).

## 3. Before a game starts

`vc_redist_prepare` (the step after PhysX in `game_launch.c`, every provider, never blocks the start):

1. Imports of the game's program and of the `.dll` files beside it (same architecture, up to 256 files; regular and delay-load).
2. Missing = not in the program's folder and not a Wine builtin of that architecture
   (`<runtime>/win/wine/lib/wine/i386-windows` or `x86_64-windows`). Without a readable builtin folder only MFC counts.
   `api-ms-*`/`ext-ms-*` names are skipped.
3. Installers in the game's folder (up to 4 levels, no `.` folders): `vcredist*.exe`, `vc_redist*.exe`, `vc_red*.msi`.
4. Recursive unpacking in `<game>/.ps5steam/vcredist/` (temporary files removed as it goes):
   MS Cabinet (libmspack through `cab_view.c`, one decompressor per cabinet) → files; OLE compound file (MSI, merge module
   `.msm`) → streams that start like a container or a PE; `.exe` → the cabinets inside it (IExpress, WiX Burn container);
   `.dll` → a candidate. A library is recognised by its **export directory name and architecture** (`pe_export_name`), not by
   MSI file keys (`nosxs_mfc80.dll.9BAE…`, `FL_mfc90_dll_…`).
   VC++ 2005: `exe → cabinet → vcredist.msi → Microsoft_VC80_MFC_x86.msm → MergeModule.CABinet → mfc80.dll`.
5. The libraries found are written beside the program (the import's name in lower case; atomically; an existing file is kept).
   The new libraries' imports are checked once more (up to 3 rounds).
6. A fruitless search writes `vcredist.stamp` (a hash of the missing names and the installers: path, size, time) — later
   starts in the same state unpack nothing (`VC_REDIST_UNCHANGED`).

Limits: containers nested up to 6 levels, one file up to 256 MiB, 1 GiB and 20,000 files in total per start, installers up
to 512 MiB, 32 missing names at once. Mini streams (< 4 KiB) of OLE files and cabinet files smaller than 4 KiB are skipped without
being unpacked or counted (since 1.0.10: the VC++ 2015–2022 bundle has ~17,000 small XML manifests in nested cabinets, which used up
the 20,000-file limit before the cabinet with `mfc140.dll`).

The real `vcredist_x86.exe` 2005 SP1 (8.0.50727.6195, 2,710,520 B): 14 containers; `mfc80.dll`, `mfc80u.dll`, `mfcm80.dll`,
`msvcr80.dll` identical to 7-Zip's output, 0.7 s on the Mac (a local trial; the file is not in the repository).
The real `vc_redist.x64.exe` 2015–2022 (25,635,768 B, WiX Burn: a container attached to the `.exe`, MSZIP → `a0…a13` → MSI cabinets):
`mfc140.dll`, `mfc140u.dll`, `mfcm140.dll` in 1.5 s (Horizon Zero Dawn imports `mfc140.dll`).

## 4. Diagnostics

`runtime.stage 865` = libraries written. `runtime.failed 865` = `VC_REDIST_* × 1000 + number of missing names`:
2000 no installer, 3000 not in the installers, 4000 error. No library names or paths.

## 5. Tests

`tests/test_vc_redist.py` (ASan/UBSan, libmspack): a synthetic VC++ 2005 layout (exe → cabinet → MSI → `.msm` → cabinet →
DLL), recognition by export name and machine, an existing file kept, damaged containers without crashes, `prepare` on a game
tree (the missing library written once, a library needed by a DLL beside the program), the stamp, no builtin folder.
`tests/test_steam_depot.py`: the VC depot selected (by name), DirectX and an oversized depot left out.

## 6. PS5 acceptance

| Step | Action | Expected |
|------|--------|----------|
| V1 | Update Fahrenheit (the VC 2005 depot appears) | a few MB downloaded, `_CommonRedist/vcredist/2005/` in the game folder |
| V2 | Start (profile: automatic file = `FahrenheitSub.exe`) | `runtime.stage 865 ≥ 1`, `mfc80.dll` beside the program, the game starts |
| V3 | Second start | nothing unpacked (the library is there), no `runtime.failed 865` |

Result 2026-11-02: V1 and V2 **OK** (the game works; the mouse — wheel and middle button — too). V3 not checked separately.
