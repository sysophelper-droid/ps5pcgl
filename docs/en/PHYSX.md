# PhysX System Software in older games

[Polska wersja](../PHYSX.md)

Status: **confirmed on PS5 2026-11-02** (version 1.0.2, build `97d7e082e588`): Borderlands GOTY 2009 — the app took both
libraries from the game's installer by itself (`runtime.stage 864 2`), the game starts.

## 1. The problem

Games on PhysX 2.x (the Unreal Engine 3 era, e.g. Borderlands GOTY 2009, Steam 8980) ship their own `PhysXCore.dll`, which imports
`physxcudart_20.dll`. Only “NVIDIA PhysX System Software” installs that library into `system32`: Steam runs the installer at the
game's first start according to `installscript.vdf` (`Prerequisites/PhysX_8.10.29_SystemSoftware.exe`, `"run process"`). Wine
on the PS5 does not create a second process, so the installer never ran.

The symptom in the runtime log (`/data/prospero-win/logs/session-N.log`, session `steam-8980`):

```
err:module:import_dll Library physxcudart_20.dll (which is needed by ...\Binaries\PhysXCore.dll) not found
err:seh:handle_syscall_fault syscall fault 0xc0000005 ...   (×6)
fixme:faultrep:ReportFault ...
wine: Unhandled page fault on read access to 00000000 at address 01838837
```

The game shows a small error window (294×173); after it is closed the game ends and returns to the app.

## 2. The fix

While preparing a launch (every provider: Steam, Epic, GOG, local games), before the Steamworks layer, `src/physx_redist.c`:

1. Looks for `PhysXCore.dll` (any letter case) in the folder of the game's program. None → nothing to do.
2. `physxcudart_20.dll` is already there → nothing to do (e.g. after an earlier start).
3. `PhysXCore.dll` does not mention `physxcudart_20.dll` (read up to 64 MiB) → nothing to do.
4. Looks for the installer in the game folder (up to 3 levels, at most 20,000 entries, hidden ones skipped): a file with “physx” in
   its name, `.exe` or `.msi`, 64 KiB–512 MiB.
5. Looks for MS Cabinet archives in the installer (`MSCF`, version 1.3, a size within the file; at most 16) — a WISE installer
   keeps them whole inside. **libmspack** decodes the archives (`cabd`: LZX, MSZIP, Quantum).
6. Takes `physxcudart_20.dll` and `PhysXDevice.dll` (the CAB names are MSI file keys: `physxcudart_20.dll.8411CAB1_…`) and writes
   them next to the program: a temporary file, `fsync`, `rename`; an existing file is never overwritten.

`physxcudart_20.dll` imports only `KERNEL32`; it loads the CUDA driver (`nvcuda.dll`) only on demand — without it PhysX computes on
the CPU. Nothing is downloaded; the libraries come from the installer shipped with the game. A failure of this step never blocks
the launch (diagnostics only).

## 2a. PhysX System Software — the loader and the engines (since 1.0.19)

A game that imports `PhysXLoader.dll` and has no engine (Shadowgrounds: Survivor, 11200) uses on Windows what the "PhysX
System Software" installer puts into the system. AGEIA's loader 2.7 reads `HKLM\Software\Ageia Technologies` → `PhysXCore Path`,
adds `\v<major>.<minor>.<bugfix>\` of the game's SDK version and loads `PhysXCore.dll` (and `NxCooking.dll`) from there. The game's
installer (`PhysX_7.09.13_SystemSoftware.exe`: WISE with 32 cabinets) has loader 2.7.3.7 and 21 engine versions (2.3.1–2.7.4).
`physx_redist_system`: when the program mentions `PhysXLoader.dll` and `<game>/.ps5steam/physx` has no engine — a pass over every
cabinet (up to 64): each 32-bit `PhysXCore`/`NxCooking`/`PhysXCooking` into `.ps5steam/physx/v<a.b.c>/` (the version from its own
version resource; 64-bit ones skipped), the loader next to the program when it lacks one. In the prefix registry step
(`prefix_registries`) a fragment `PhysXCore Path` = the folder's Windows path, both views (stamp `physx`).
Diagnostics: `runtime.stage 864` = 1000 + DLL count; `runtime.failed 864` = 100000 + `PHYSX_*`·1000 + errno (extraction) or
200000 + errno (registry).

## 3. Code and library

- `src/physx_redist.{h,c}` — detection, search, our own `mspack_system` (a file view from an offset: `<path>|<offset>|<length>`,
  atomic writes, memory from `memory_budget`, libmspack's messages never reach the logs).
- `third_party/libmspack/` — libmspack **v1.11** (`305907723a4e7ab2018e58040059ffb5e77db837`, LGPL-2.1-or-later), only the
  decompressors (`cabd.c`, `lzxd.c`, `mszipd.c`, `qtmd.c`, `system.c` + headers), hashes in `UPSTREAM.json`. Each file has its
  own translation unit `src/mspack_*.c` (the shared `readbits.h` with different settings rules out a single one); headers through
  `-idirafter third_party/libmspack/mspack` (searched last) in `native_app.py`, `ps5.py` and the tests.
- `src/game_launch.c` — the step before the Steamworks layer; the modules are in `PAYLOAD_NETWORK_SOURCES` (the payload flavour
  without the launch pipeline does not compile them).

## 4. Diagnostics

`runtime.stage 864` = the number of libraries written (1–2). `runtime.failed 864` = `PHYSX_* × 1000 + errno` (errno < 1000): 3000 no
installer in the game folder, 4000 an installer without these libraries, 5000 a write/read error. The “not needed” and “already
there” cases are not logged. No game names or paths.

## 5. Tests (host)

`tests/test_physx_redist.py` (ASan/UBSan, with the libmspack units): MSZIP, LZX and Quantum from
`tests/fixtures/libmspack/mszip_lzx_qtm.cab` (libmspack's test files) byte-identical to 7-Zip's output; an archive inside a larger
file with a fake `MSCF` header; MSI file-key names; an existing file is kept; damaged archives from libmspack's tests
(CVE-2015-4471, premature LZX matches) without a crash; the full preparation on a game tree and every case that writes nothing.
`tests/test_game_launch.py` and `tests/test_epic_only_stack.py` build the pipeline with the new sources.

Note: in the 2026-11-02 session the assistant's automatic permission mode did not allow running the tests with libmspack code —
the user runs them (§6).

## 6. PS5 trials

| No. | Trial | Expected |
| --- | --- | --- |
| X0 | By hand (2026-11-02): `physxcudart_20.dll` and `PhysXDevice.dll` from the installer uploaded to Borderlands' `Binaries` | **the game starts and runs** (the user) |
| X1 | App 1.0.2: remove those two files from `Binaries` (file manager), start Borderlands | **OK 2026-11-02**: `runtime.stage 864 2`, the files came back (197,912 B and 23,320 B), the game starts |
| X2 | A second start | no `864` (the files are there), the game starts |
| X3 | A game without PhysX (any) | no `864`, starts as before |
