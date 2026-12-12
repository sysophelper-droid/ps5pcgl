# Runtime `0.2.0-ps5steam.26` — ntdll loaded in a helper process without the kernel (C39)

[Polska wersja](../RUNTIME_26.md)

State: 2026-11-17 (**built, not deployed**). Before: `0.2.0-ps5steam.25` ([RUNTIME_25.md](RUNTIME_25.md)). What changes:
**`pw_child.elf`** (the loader of programs a game starts), the title through the fork's patch count, and **a new file**
`win/wine/lib/wine/x86_64-unix/ntdll.prx.elf` (ntdll's unsigned ELF, which the Wine build signs into `ntdll.prx`). The Wine series
(272 patches), every existing Wine module (`ntdll.prx` too), RADV, DXVK, VKD3D-Proton and the prefix template (apart from the
version in `template.json`) are byte for byte `.25`'s.

| Patch | What |
| --- | --- |
| fork **0096** | `pw_child.elf` maps `ntdll.prx.elf` itself (the user-space loader ported from PS5_MihawkOS `ee6f530`, GPL-3.0-or-later) and hands the result to `pw_wine_start_load` as its `load_start`/`module_info`; `PW_CHILD_KERNEL_LOADER=1` keeps the kernel's loader |

## 1. Why

Console trial 2026-11-17 (runtime `.25`, Antstream Arcade with "Procesy pomocnicze" = `PW_CHILDREN=1`, elfldr on 9021), every
child (pid 897…902) alike:

```
PW_CHILD 897: pw_child e82c52d8: at 5: ntdll next, prefix 1
PW_CHILD 897: pw_child e82c52d8: at 102: ntdll step 1 (0)
PW_CHILD 897: pw_child e82c52d8: fault signal=11 addr=0x800484000 pc=0x800484000 at=102 module=none
```

Checkpoint 102 is the call `sceKernelLoadStartModule(ntdll.prx)`: the kernel's module loader stops an elfldr-started process
inside the load of our (fake-signed) `ntdll.prx`, while the title loads the same file without trouble. PS5_MihawkOS documents
exactly this in `src/pw_prx_elf.h` (11.00, 12.40, 13.40, 13.59: a pager error at `ntdll.prx`'s text, errno 92), which is why each
of its helper processes maps the module's unsigned ELF itself.

## 2. Behaviour

Ported from PS5_MihawkOS `ee6f530` (Mihawk, GPL-3.0-or-later; the files keep their SPDX and carry a line "Ported from
PS5_MihawkOS ee6f530 <path> (GPL-3.0-or-later, Mihawk)", the fork's `LICENSING.md` says only `pw_child.elf` links them):

| Fork file | From | What |
| --- | --- | --- |
| `src/pw_prx_elf.c/.h` | `src/pw_prx_elf.c/.h` | the pure core `pw_prx_elf_load` unchanged: PT_LOADs through a callback, copy, RELA/JMPREL (RELATIVE, GLOB_DAT, JUMP_SLOT, 64), the `NID#lib#mod` import split, protection after relocation, the PRXDESC1 descriptor and `module_start`; added here (pure, bounds-checked): the image span, the `SCE_IMPORT_LIB` table, the library letter, the `SceKernelModuleInfo` record, the page protection plan, the loader choice |
| `native/pw_prx_elf_ps5.c/.h` | `native/pw_prx_elf_ps5.c/.h` | reading `<ntdll.prx>.elf`, a range from `sceKernelReserveVirtualRange` mapped RW, imports, text into JIT memory (`jit_over`), read-only data read-only; without moving data to direct memory, the export table and sibling modules |
| `tests/test_pw_prx_elf.c` | `tests/test_pw_prx_elf.c` | their test + a two-segment image shaped like `ntdll.prx.elf` (0xFE18, `NID#B#C`/`NID#A#B` through the import table, a changed bias refused), the module-info record read back, the protection plan |

How the child loads ntdll now (`native/child/pw_child.c`):

1. Path: `boot.ntdll` (the same `ntdll.prx` as before) + `.elf` → `…/x86_64-unix/ntdll.prx.elf` (up to 64 MiB, read into memory).
2. The image range (`0x314000` B for ntdll) from `sceKernelReserveVirtualRange`, mapped `MAP_FIXED` anonymous RW (without a
   reservation: `sceKernelMmap` where the kernel puts it).
3. The core copies 5 segments and applies the relocations. Imports: ntdll's `sceKernelGetModuleInfo` (NID `kUpgrXIrz7Q`) gets our
   function, the rest — library letter → name from the `SCE_IMPORT_LIB` table (ntdll: A = `libSceLibcInternal`, B = `libkernel`)
   → handle from the process's module list (`libkernel` falling back to 0x2001, `libSceLibcInternal` falling back to a load of
   `/system/common/lib/libSceLibcInternal.sprx`) → `sceKernelDlsym(handle, NID)`, then the payload SDK's `kernel_dynlib_resolve`
   (the kernel's symbol table). An unresolved import gets a function that says so and ends the process; the load goes on so one
   run counts them all.
4. Page protection (16 KiB; write wins, then execute, else read): text copied into JIT memory (`sceKernelJitCreateSharedMemory`,
   RX), when that is refused — the SDK's `kernel_mprotect`; read-only data `sceKernelMprotect`.
5. Handle `0x7fe00001` goes back to `pw_wine_start_load`, which continues as with the kernel: module info (from the image, text
   as execute-only — the descriptor is in data), descriptor, `__wine_main`, `module_start` (ntdll's constructors),
   `pw_wine_dl_adopt`. The same `sceKernelGetModuleInfo` in ntdll serves our handle and passes every other one to the kernel, so
   `dladdr` and ntdll's adoption work with no change to Wine. `src/pw_wine_start.c` unchanged; the title loads ntdll through the
   kernel as before.

New lines (numbers and fixed text only; the import counters count relocations):

| Line | Meaning |
| --- | --- |
| `at 5: ntdll next, prefix <0\|1>, user-space loader <0\|1>` | which loader |
| `at 121: ntdll.prx.elf read, <n> bytes` | file read |
| `at 122: <n> bytes mapped read-write, reserved <0\|1>` | range mapped |
| `at 123: relocated, status <s>, <n> segments, <n> libraries` | result of `pw_prx_elf_load` (0 = OK) |
| `at 124: imports <a> by dlsym, <b> by the kernel's table, <c> ours, <d> unresolved` (+ `unresolved import <NID>`, up to 4) | import resolution |
| `at 125: protections next, <n> runs` | protection plan |
| `at 126: text <j> by JIT memory, <k> by the kernel's mprotect, <f> refused; read-only data <r> refused` | protection |
| `at 127: ntdll mapped in user space, status 0` | done; then `at 103: ntdll step 1 done, 2145386497` (the handle) and steps 2–6 |

The `fault …` line takes the image's segments before `pw_wine_start` has its own (`ntdll_segment=<i> offset=0x…` also during
steps 121–127). Switch `PW_CHILD_KERNEL_LOADER=1` (the `PW_` family): `.25`'s kernel path (with the retry after the title's
`libc.prx`) for comparison. No new capability (29 as `.25`); app 1.2.2 works with `.26` as with `.25`.

## 3. Tests

- Fork host test `test_pw_prx_elf` (in the title build, clang-18; added to the test loop in `docker/runtime/build-title.sh`):
  their cases (mapping with a bias and fixed, BSS, RELATIVE/GLOB_DAT/JUMP_SLOT/64, protection after relocation, descriptor,
  `module_start`, typed failures) + ours (a two-segment 0xFE18 image, the import table, a changed bias, the module-info record,
  the protection plan, the switch). Also under gcc with ASan/UBSan in the `ps5steam-runtime-wineps5:2` image — OK.
- `tests/runtime26_prx_elf_harness.c` (ASan/UBSan, clang on the Mac, from `tests/test_runtime26.py`): the fork's core loads the
  **packaged** `ntdll.prx.elf` into host memory: 5 segments, a descriptor with 59 exports (`__wine_main`, `module_start`,
  `pw_wine_dl_adopt`, `__wine_ps5_set_spawn`, `__wine_ps5_set_thread_registry`), import relocations 66 × `libSceLibcInternal` +
  119 × `libkernel` (2 × `sceKernelGetModuleInfo` among them), 0 plain names, 6 protection runs, the module-info record read back
  finds the same descriptor.
- `pw_child.elf` compiled with payload SDK v0.42 (`-Werror`); `kernel_dynlib_resolve` and `kernel_mprotect` from the SDK's `crt1.o`.
- `python3 scripts/fork.py check --wine`: 95 patches, each applies (also after `upstream-patches/`).
- `tests/test_runtime26.py` (15 tests): lock (version, `.25` pins for rollback, patch 0096 with its origin, series order, Wine
  series 272 and `.25`'s modules + the new `ntdll.prx.elf` in `ship`/`added`), patch content (author, files, licences and
  "Ported from" lines, the core, the console code, the `sceKernelGetModuleInfo` NID computed in Python, lines `at 121`–`127`
  without `%s`, the switch), scripts (`build-wine-ps5.sh`, `ship_name_ok`), docs, package (the ELF in the zip: 0xFE18,
  `PRXDESC1`, import `kUpgrXIrz7Q`) and the harness.
- `tests/test_runtime_build.py`: `test_ship_names` and `test_build_pins` know `x86_64-unix/ntdll.prx.elf` (added, nothing removed).
- Results: all `tests/test_runtime*.py` — 540 OK (7 skipped); `tests.test_runtime_bump`, `tests.test_fork_tool`,
  `tests.test_runtime_deploy` — 59 OK; full `make test` not run.

## 4. Package

| File | SHA-256 | Notes |
| --- | --- | --- |
| `ps5steam-runtime-0.2.0-ps5steam.26.zip` | `9a0116378bc78d1a745243314ceb36a02b5dafb3c62e6b44e7aa66531fbb55f7` | 374 098 485 B, 2470 files (+ `ntdll.prx.elf`, the source of patch 0096); two runs identical |
| manifest `ps5steam-runtime.json` | `d8d54d7e86b638548be3fe319ea6ec940de11caa30b99f23e3f171c08633e076` | 491 841 B, 29 capabilities (as `.25`) |
| `package.json` | `6d7dbe7035e0902f7f247683685b57ced4faefa7eded7718519699e888f6b871` | 21 123 B |
| title `eboot.bin` | `5323c549f2b0b800c36cde106ed95d4d508218cb7fb489203d178778df2da8e7` | 308 495 B, fork 0001–0096, build id `d42fdea4e044192ad2c7d0b876aae8924ce65257`; two builds identical |
| `pw_child.elf` | `57c31c4bc93b40d04d0b380fb5685b6f2cce1de73e7616917010293f17deb783` | 148 448 B (`.25`: 146 592 B, `3d8b3db81846d32930453f895378171d591cc1a7698248393bf36a855062d674`); two builds identical; pinned as `fork.child_loader_sha256` |
| `x86_64-unix/ntdll.prx.elf` (new) | `ac0257b79fc4f06be7f7c555f9d54b7472fdd3100f653081b1026c6ae0ec090d` | 1 002 572 B, type 0xFE18, 5 PT_LOADs (p_align 0x4000), PRXDESC1; `wine_ps5.ship`/`added`, `previous_modules_sha256[".25"]` = null |
| template `ps5steam-template-0.2.0-ps5steam.26.zip` | `9e3977cf32c189947ddff6e3a872d9c217faabe17cbebdf0c21b6561b1422c2a` | 136 971 101 B, 1932 files, as `.25` apart from the version; two runs identical |
| `template.json` | `04b940f304412d94b433b94e0cffbea4ad9f2efe586e1a8384ce59571f39bd0c` | 335 128 B |
| lock copy `UPSTREAM-0.2.0-ps5steam.26.json` (= `UPSTREAM.json`) | `6575cf7151c6dca5df099507e79c5df6c3d7ba7c3723ff0d01abd329d46a1303` | 271 906 B, in `.toolchain/runtime/package/0.2.0-ps5steam.26/` |

`wine-ps5` (changed `docker/runtime/build-wine-ps5.sh`: copies `ntdll.elf` as `prx/ntdll.prx.elf`, checks it and lists it in
`SHA256SUMS`) built twice, both full rebuilds: identical `SHA256SUMS` (`6aa7d2ab4d49188e08ddfa53f2be39acc9c701e332ce75cbcee8fc277ce9a462`);
without the `ntdll.prx.elf` line it is exactly the `.24`/`.25` `SHA256SUMS`
(`1afe90ea9d125c1f634ace31ce506959a80a5fd24e2b1e3a3586305d0a67d8b3`), so every module (`ntdll.prx`
`42d5b2ddf30801affbae15ee5ab16f11269baeecf125d36099e54d9d0513ced8` among them) is byte for byte as pinned. `runtime_build.py verify`
OK. Folder for a manual upload: `dist/console-upload-runtime26` (rename of the template folder `.25` → `.26` + 7 files: `eboot.bin`,
`pw_child.elf`, manifest, the source of patch 0096, `SOURCE.txt`, `template.json`, `ntdll.prx.elf`; `upload.json`
`def9339121c4f2f29b71ab74d2380958bc4cb5646f9a8e4aea3af4e5078f3fdf`).

## 5. Console trial and next step

1. Antstream Arcade with "Procesy pomocnicze" (`PW_CHILDREN=1`), elfldr on 9021: in `session-N.log` the child's lines
   `at 5: … user-space loader 1`, then `at 121` … `at 127` and on to `at 103` … `at 113` (the steps of `pw_wine_start_load`), `at 7`
   … `at 11`. To read: the numbers in `at 124` (how many imports through `sceKernelDlsym`, how many through the kernel's table,
   how many unresolved — then their NIDs too) and `at 126` (whether the text went into JIT memory or through `kernel_mprotect`).
   A `fault …` line with `ntdll_segment=<i> offset=0x…` can be read in `ntdll.shared.elf`/`ntdll.prx.elf`.
2. Comparison: the same trial with `PW_CHILD_KERNEL_LOADER=1` in the game's profile — `.25`'s behaviour expected (`fault … at=102`).
3. Any game without "Procesy pomocnicze": starts and plays as with `.25` (the title loads ntdll as before).

**Next step (outside `.26`):** the modules ntdll in the child loads itself (`win32u.prx`, `libfreetype.prx`, `wineps5`,
`winevulkan`/`libvulkan`, …) still go through the kernel's `sceKernelLoadStartModule` (`pw_wine_dl`) and will most likely stop
the same way. MihawkOS does for them: (a) `pw_wine_dl_configure` with its own `load_start`/`module_info`
(`pw_prx_elf_ps5_load_start` loads `<path>.elf`, handle = image index), (b) an export table of every loaded module from its
`NID#…` symbols (`win32u`'s imports from ntdll), (c) the `.prx.elf` of every module in the package (`tools/stage-wine.py`: every
`*.elf` but `*.shared.elf`, plus its own `win32u-helper`/`libvulkan-helper`), (d) the modules' data in direct memory. Here it is
enough to point ntdll's import of `sceKernelLoadStartModule` (NID `wzvqT4UqKX8`) at the user-space loader in `resolve_import`
(no `pw_wine_dl_configure` export in Wine needed) and add NID exports. The second matter: executable memory for PE code in an
elfldr-started process — MihawkOS gives ntdll its own `mmap`/`mprotect` through JIT memory (`__wine_ps5_set_payload_memory`,
Wine patches), which our Wine does not have.

Rollback to `.25` through the lock (app 1.2.2 works with `.25` — the same capability bits; the new `ntdll.prx.elf` stays, unused):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5steam.25/UPSTREAM-0.2.0-ps5steam.25.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.25/UPSTREAM-0.2.0-ps5steam.25.json
```
