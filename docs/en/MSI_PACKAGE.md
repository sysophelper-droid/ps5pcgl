# MSI packages and WiX Burn bundles without running the installer

[Polska wersja](../MSI_PACKAGE.md)

Status: **host only** (night 2026-11-16/17, item C38 of research/PEERS_2026-11-16.md); console
trials in §9. The idea comes from Playden (`redist_install.cpp`, `msi_package.cpp`, `burn_bundle.cpp`, GPL-3.0-only) — the code is
written anew in C (file descriptors, `memory_budget`, libmspack through `cab_view.c`).

## 1. Problem

On Windows, Steam runs the "Run Process" entries of `installscript*.vdf` at a game's first start: redistributable installers
(PhysX, XNA, Games for Windows Live, vendor runtimes). The console cannot start a second process, so only two narrow paths
worked so far: the Visual C++ libraries (`vc_redist.c`, [VC_REDIST.md](VC_REDIST.md)) and two PhysX libraries (`physx_redist.c`,
[PHYSX.md](PHYSX.md)). Every other redistributable shipped as a Windows Installer package (`.msi`) or a WiX Burn bundle
(`Setup.exe`) never reached the prefix.

## 2. Modules

| Module | Role |
|---|---|
| `src/msi_package.c` | OLE compound file (v3/v4, mini stream, DIFAT, at an offset in a file), installer database (2/3-byte string pool, long strings, `_Columns`, column-major tables), conditions, the install plan, writing files and registry |
| `src/burn_bundle.c` | WiX Burn bundle: the `.wixburn` section, the UX container with manifest `0`, attached containers (also after a signature), the XML manifest, `MsiPackage` packages |
| `src/redist_install.c` | the game's install scripts, "Run Process" entries, classification, stamps, Steam's `HasRunKey` marker, redistributable folders without a script |

## 3. Install rules

A package is read the way `msiexec /i <package> ALLUSERS=1 /quiet` would install it on 64-bit Windows 7 (properties
`VersionNT=VersionNT64=601`, `Msix64`, `Privileged`, `INSTALLLEVEL` from the package):

- **Folders**: the `Directory` table (`target:source`, `short|long`), a folder placed by a property (`INSTALLDIR="C:\..."`), the
  standard folders below; per-user folders (`AppDataFolder`, `PersonalFolder`, `TempFolder`…) and loops in the table — files skipped.
- **Features and components**: `Feature` (level 1…`INSTALLLEVEL`, parent selected too), `Condition`, `FeatureComponents`; a false
  component condition — skipped, an unparseable one — does not exclude; attribute `0x100` = a 64-bit component.
- **Files**: `File` + `Media` (the first row whose `LastSequence` ≥ the file's sequence): an embedded cabinet (`#name` — a stream of
  the package; a contiguous stream is read in place through a file view, a fragmented one is copied), an external one (beside the
  package, any case) or an uncompressed file (attribute `0x2000` / no cabinet: the `Directory` source tree beside the package). The
  cabinet member's size must equal `FileSize`.
- **Nothing is overwritten**: an existing file (name matched without case) stays; a file that would go to `windows/system32` (x64)
  or `windows/syswow64` (x86) while Wine has it as a builtin of that architecture — skipped.
- **GAC**: files of components in `MsiAssembly` without `File_Application` are not installed (counted).
- **Registry** (`runtime_prefix_reg_set`, other values of the keys stay): `HKLM`/`-1` → `system.reg`, a 32-bit component under
  `Software\Wow6432Node\`; `HKCR` → `Software\Classes` (32-bit: `Software\Classes\Wow6432Node`); `HKCU` → `user.reg`; `HKU` skipped;
  formatted text `[Property]`, `[#File]`, `[$Component]`, `[\x]`, `[%ENV]` (empty); `#n` → `dword`, `#%` → `str(2)`, `#x` → `hex`,
  `##` → a string starting with `#`; a multi-string `[~]` skipped; the default value (no name) as `@=` only with the
  `runtime_prospero_default_value.patch` patch (skipped without it). An `Environment` row appending to the machine `PATH` — merged
  with the current `PATH` value in `system.reg`. The `Uninstall\{ProductCode}` key (`DisplayName`, `DisplayVersion`, `Publisher`).
- **Registry only once every file is in place** — a half-installed package does not look installed.
- Custom actions, `SelfReg`, transforms, patches and UI — not run (counted).

## 4. Scripts and classification

`installscript*.vdf` at the top of the game folder and in the redistributable folders (`_CommonRedist`, `CommonRedist`, `Redist`,
`__redist`, `Support`, `__Installer`, `Installers`, `Prerequisites`, `PhysX`, `DirectX`, `vcredist`, `dotnet`…, up to 4 levels):

| Entry | Action |
|---|---|
| `msiexec … /i "%INSTALLDIR%\…\x.msi"` or a bare `…\x.msi` in the game folder | MSI package (`msi_package.c`) |
| a `Setup.exe` that is a WiX Burn bundle (a `.wixburn` section or cabinets with the manifest) | its `MsiPackage` packages (a false `InstallCondition` — skipped; version literals `v6.1` as `601`) |
| another setup program carrying a package (WISE, PhysX System Software) | the first compound file after offset 0 that is a package with files |
| `vcredist*`, `vc_redist*`, `vc_red*.msi`, `vc_runtime*.msi`, `DXSETUP`, `dotnetfx*`, `ndp*`, `xnafx*`, `oalinst` | "covered" — skipped (VC++: `vc_redist.c` and Wine's builtins; XNA 4.0: Wine Mono; OpenAL Soft) |
| PhysX System Software (an entry or package with "physx" in its name) | only when the game's program imports `PhysXLoader.dll` and has none beside it; otherwise "covered" (`physx_redist.c`, the game's own PhysX, PhysX 3+) — a game that runs today gets no system PhysX |
| a path outside the game folder, another `%TOKEN%` | not run |

A game without a script (Epic, GOG, local) gets the `.msi` packages of the redistributable folders (flag
`REDIST_INSTALL_SCAN_FOLDERS`), without the covered ones; a game with a script gets only what its scripts run (as from Steam). After a script's package installs, Steam's marker is written: a `DWORD`
named after the entry under the `HasRunKey` key (32-bit view) — unless that key already has a value of that name (the package
wrote it itself, e.g. "PhysX Version" under AGEIA Technologies, which the PhysX loader reads; it is not overwritten). `%WINDIR%`/`%SYSTEMROOT%` in the `msiexec` path = `C:\Windows`.

## 5. Stamps and the way back

`<prefix>/.ps5pcgl-msi/` (made only at the first package): `<fingerprint>.done` — the list of installed files (checked at every
launch: a prefix that lost them installs again), `.none` — a program without a package, `.fail` — an unreadable package
(`EINVAL`/`ENOENT`/`EIO`; other errors such as `ENOSPC` are retried). Fingerprint: the path relative to the game, size, time,
offset (Burn: + the package id; a whole Burn bundle has its own stamp, so it is not unpacked again). "Reset Windows" removes the
stamps with the prefix. **Per-game way back**: the file `<game>/.ps5steam/msi-off` — nothing is installed (the change only adds
files and values, never overwrites, so it is on by default like a bug fix).

## 6. Limits

| Limit | Value |
|---|---|
| package / Burn bundle / setup program | 1 GiB / 1 GiB / 512 MiB |
| FAT sectors, directory entries, mini stream | 4 Mi, 16,384, 16 MiB |
| table stream, string pool entries, table rows | 16 MiB, 1 Mi, 65,536 |
| files / registry values / cabinets of one plan | 20,000 / 4096 / 64 |
| bytes written by one install | 2 GiB (+ the console's 60 GiB reserve on `/data`) |
| Burn manifest, containers, payloads, packages | 4 MiB, 64, 4096, 128 |
| scripts, entries, packages without a script, candidates in a program | 16, 64, 32, 16 |
| nesting of a condition / folder chain | 32 / 64 |

## 7. Diagnostics

`runtime.stage 899` = packages installed now × 1000 + files written (< 1000); `runtime.failed 899` = failed packages × 1000 +
`errno`. No game, package or path names.

## 8. Tests

`tests/test_msi_package.py` (ASan/UBSan, every `memory_budget` byte freed) from the `tests/msi_fixture.py` fixtures (no downloaded
binaries): v3/v4 streams, mini stream, DIFAT (> 109 FAT sectors), fragmented chains, an offset; tables, 3-byte references and a
string > 64 KiB; 36 conditions; the full plan (folders, features, conditions, GAC, per-user folders, a `Directory` loop, Wine's
builtins, an existing file, registry of every kind, `PATH`, `Uninstall`); MSZIP, an external cabinet, uncompressed files; a size
mismatch (no registry), a missing cabinet; 160 package mutations and 60 Burn bundle mutations; Burn bundles with a section, with a
signature, without a section, with an external payload, with a wrong size; entry classification; a game with entries of every
kind, stamps, a reinstall after a lost file, the way back, a game without a script, `.none`, `.fail`, PhysX only for a program that
needs the system `PhysXLoader.dll`.

## 9. Acceptance on PS5

| Step | Action | Expected |
|---|---|---|
| M1 | A Steam game with "Run Process" to a `.msi` package other than VC++/XNA (e.g. Games for Windows Live `xliveredist.msi`, a vendor runtime) | `runtime.stage 899 ≥ 1000`, files in `drive_c`, the game gets further than before the change |
| M2 | The same start a second time | no `runtime.stage 899` (the `.done` stamp), no `runtime.failed 899` |
| M3 | Borderlands GOTY (8980) and Batman: Arkham Origins (209000) — PhysX games that run today | PhysX "covered": nothing of PhysX in `drive_c`, the games run as before the change |
| M4 | A game with a WiX Burn bundle in `Redist` (e.g. `UE4PrereqSetup`) | `MsiPackage` packages installed, `ExePackage` skipped, no crash |
| M5 | `<game>/.ps5steam/msi-off` | nothing installed, the game starts as before the change |

## 10. Not done

Custom actions (including folders set by a type 51 action), `SelfReg` (COM DLL registration), GAC, `DuplicateFile`, `MoveFile`,
`IniFile`, `CreateFolder`, `RemoveFile`, shortcuts, services, `.msp` patches, `.mst` transforms, cabinets spanning several media,
registry multi-strings; `.msi` packages whose compression flag is only in the `SummaryInformation` stream (without a cabinet in
`Media` a file is taken as uncompressed); Burn variables other than the Windows version in `InstallCondition`; NSIS/Inno Setup
installers (no package inside).
