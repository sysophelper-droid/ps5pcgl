# Runtime `0.2.0-ps5steam.28` — the Wine modules ntdll loads in a helper process (C39)

[Polska wersja](../RUNTIME_28.md)

Status: 2026-11-17 (**built, not deployed**). Previous: `0.2.0-ps5steam.27` ([RUNTIME_27.md](RUNTIME_27.md)). What changes:
**`pw_child.elf`** (the loader of programs a game starts) and the title's **`eboot.bin`** (the fork patch count only). The Wine
series (272 patches), every Wine module (also `ntdll.prx.elf`), RADV, DXVK, VKD3D-Proton and the prefix template (except the
version in `template.json`) are byte for byte as in `.27`. **No new file** enters the package (except patch 0098's source).

| Patch | What |
| --- | --- |
| fork **0098** | the Unix modules ntdll opens in the child (`wow64native`, `wowprospero`, `win32u`, `winevulkan`, …) are mapped by the user-space loader instead of the kernel: from `<path>.elf`, and when there is none, from the `.prx` itself (a plaintext signed container); imports between Wine modules through NID export tables; lines `at 130` … `at 136`; `at 120` names the lowest module (elfldr's carrier at 0x400000) |

## 1. Why

Console trial 2026-11-17 (runtime `.27`, Antstream Arcade with "Procesy pomocnicze" = `PW_CHILDREN=1`; the CEF helper is a
32-bit program, WoW64): ntdll loads in user space (`at 120`: libkernel candidates 0x1 and 0x2001; `at 124`: 183 by the
kernel's table, 2 ours, 0 unresolved; `at 127 … status 0`), steps 1–6, hooks, Wine's thread, "wine startup: … server
connected", `ntdll.dll` and `wow64.dll` (PE side) load. Then:

```
trace:seh:handle_syscall_fault code=c0000005 addr=800484000 ip=800484000 ...
err:seh:handle_syscall_fault syscall fault 0xc0000005 at 800484000
Unloaded module wow64native.dll
err:wow:load_environment_cpu_dll wow64native.dll not loaded (c0000142); using the prefix's CPU
```

and the same for `wowprospero.dll` at `0x800494000`, `err:wow:load_64bit_module failed to load dll c0000142`, end of the
process. The Unix side of those libraries (`wow64native.prx`, `wowprospero.prx`) goes through ntdll's `dlopen`, that is
`pw_wine_dl` and the `sceKernelLoadStartModule` import (NID `wzvqT4UqKX8`) from libkernel: the kernel's loader maps the
fake-signed module and its text gives the pager error — the same one that stopped ntdll itself in `.25`.

The second matter in that log: dozens of `err:virtual:anon_mmap_tryfixed reservation refused for 10000-68000000: 400000-454000
is "executable"`. That is not `pw_child.elf` — it is position independent (ET_DYN linked from 0) and elfldr maps it
elsewhere. The range `0x400000`–`0x584000` is held by the carrier elfldr starts every payload in (its `eboot.bin`, which the
kernel places exactly there; PS5_MihawkOS `docs/IA32_DESIGN.md` measured the same map: text `+0x54000` execute-only, two
read-only segments, data `+0x110000`). The carrier cannot be relinked. Wine places a relocatable program elsewhere (MihawkOS:
`0x110000`), and giving the carrier's range back (MihawkOS `carrier_release`) broke relocatable programs there (32-bit audio
and controller drivers, `c0000135`) and, without a further Wine patch (executable memory in the freed range turned into JIT
memory), could stop the process for good. So `.28` keeps the carrier and only shows the map (`at 120`); a program with the
fixed base `0x400000` stays out of the children's reach.

## 2. Behaviour

- `src/pw_prx_elf.c/.h` (pure, host-tested):
  - `pw_prx_elf_from_self`: the Wine build's `.prx` is a plaintext signed container (magic `0xEEF51454`, no stored segment
    encrypted or compressed). The ELF comes back as `ps5-native-tool self --extract` gives it (prx-foundation
    `tooling/native/self_container.cpp`): the stored ELF and program headers, each stored segment at its program header's
    offset, zeros elsewhere (no section headers and version records — the loader reads neither). An encrypted or compressed
    segment (a retail module) → `ERR_UNSUPPORTED`, that is the kernel. So no further unsigned ELF has to ship: every Unix
    module of the package, also `wow64native`, `libgnutls` and `secur32` from the prospero-win release (not from our Wine
    build), can be read as it is.
  - `pw_prx_elf_load` records the image's dynamic symbol table (size from `DT_SCE_SYMTABSZ`, else `DT_HASH`'s `nchain`, only
    when it lies in the image); `pw_prx_elf_export(image, NID)` — the address of a defined `NID#lib#mod` symbol, the export
    table the kernel matches a sibling's import with.
  - `pw_prx_elf_names_library` (`libSceNet.sprx` is `libSceNet`, not `libSceNetCtl`), `pw_prx_elf_routed` (a Wine module:
    `/<dir>/<name>.prx` outside `/system/`; never with `PW_CHILD_KERNEL_LOADER=1`) and the module registry (by path, library
    name and handle; ntdll keeps `0x7fe00001`, the next ones get the next handles, 32 at most; the same path is the same module
    and one reference more).
- `native/pw_prx_elf_ps5.c/.h`: every module this loader maps gets from it, instead of from libkernel,
  `sceKernelLoadStartModule` (`wzvqT4UqKX8`), `sceKernelStopUnloadModule` (`QKd0qM58Qes`) and `sceKernelDlsym` (`LwG8g3niqwA`) —
  besides `.26`'s `sceKernelGetModuleInfo` (`kUpgrXIrz7Q`). A Wine module is read from `<path>.elf` when the package has it
  (ntdll), else from the container itself; mapped as ntdll is (reserved range, relocations, text into JIT memory). Its imports
  of a Wine module the loader already holds (library `ntdll`, `win32u` from the module's `SCE_IMPORT_LIB` table) go through
  that module's export table; a sibling it imports from and that is not held yet is loaded first from the same directory (4
  levels at most). libkernel's imports as in `.27`; another system library's by the module list's names (the list read again
  once when it does not name it; **never** loaded here: MihawkOS saw a system module's load in this carrier stop the process
  for good). `module_start` is called by `pw_wine_dl`, as with the kernel's loader. A system library, a missing file or a
  container that cannot be read → the kernel. An unload drops a reference and keeps the mapping (code may still point into
  the module; loading it again gives the same handle). Module info and `dlsym` answer the loader's handles from the image (NID
  export, then the descriptor's name), any other handle from the kernel. The unresolved import's function now says
  `pw_prx_elf: unresolved import <NID> of a Wine module was called`.
- `native/child/pw_child.c`: new lines (names of Wine's own modules and numbers, nothing else).

| Line | Meaning |
| --- | --- |
| `at 120: lowest module <name> 0x<s>-0x<e>, this loader's text 0x<a>` | the list's lowest mapped module (elfldr's carrier) and the loader's text |
| `at 130: module <m> user-space next, <n> bytes from its .elf\|the container, depth <d>` | the module goes to the user-space loader |
| `at 131: module <m> user-space, status <s>, <n> segments, <n> libraries, handle 0x<h>` | the result (0 = OK) and handle |
| `at 131: module <m> imports <a> by Wine modules, <b> by dlsym, <c> by the kernel's table, <d> ours, <u> unresolved; text <j> by JIT memory, <k> by the kernel's mprotect, <f> refused; list again <r>` | imports and text protection |
| `module <m>: unresolved import <NID>` (up to 4) | unresolved imports |
| `at 132: module <m> kernel (<reason>)` | to the kernel: `not a Wine module`, `no file`, `not a plaintext container`, `no slot left` |
| `at 133: module <m> kernel, handle 0x<h>` | the kernel's answer |
| `at 134: module <m> needs <library>, loaded first` | a sibling loaded first (then its `at 130`/`131`) |
| `at 135: module <m> again, handle 0x<h>, references <n>` | the module is loaded already |
| `at 136: module <m> unload, handle 0x<h>, references <n>, kept mapped` | an unload |
| `pw_prx_elf: unresolved import <NID> of a Wine module was called` | an unresolved import was called (the process ends) |

The `fault …` line is unchanged; once Wine runs, Wine reports faults (`handle_syscall_fault` as in `.27`). The switch
`PW_CHILD_KERNEL_LOADER=1` still means the kernel's loader for everything (none of these overrides apply then). No new
capability (29 as `.27`); app 1.2.3 works with `.28` as with `.27`.

## 3. Tests

- Fork host test `test_pw_prx_elf` (in the title build, clang-18, `host_tests.log`: `prx elf passed: … plaintext container,
  export table, routing, registry`) with the new `test_runtime28`: a container around the test image rebuilt and loaded,
  refusals (capacity, an encrypted and a compressed segment, no container, cut, an id past the headers), the export table (no
  size → no table, a size past the image → 0, an undefined symbol and a NID prefix do not match), library names, the routing
  rule, the registry to 32 modules. Also gcc with ASan/UBSan in the `ps5steam-runtime-wineps5:2` image — OK.
- `pw_child.elf` compiled with payload SDK v0.42 (`-Werror`) in the title build.
- `python3 scripts/fork.py check --wine`: 97 patches, each applies (also after `upstream-patches/`).
- `tests/runtime28_modules_harness.c` (ASan/UBSan, clang on the Mac, from `tests/test_runtime28.py`): the fork's core rebuilds
  each of the 18 Unix modules of the **packaged** `.28` from its container and loads it into host memory, ntdll first: all
  load (5 segments, `module_start`), every import of `ntdll`/`win32u` resolves through the export table (`wow64native` 5,
  `wowprospero` 13, `win32u` 91, `winevulkan` 8, 0 unresolved); `winevulkan` alone loads `ntdll`, then `win32u` first; the
  rebuilt ntdll equals `ntdll.prx.elf` in its headers, 5 PT_LOADs and PT_DYNAMIC.
- `tests/test_runtime28.py` (13 tests): lock (version, `.27`'s pins for rollback, own pins, patch 0098 without a capability,
  series order, Wine unchanged and ntdll's the only `.prx.elf`), patch content (author, files, core, console code with NIDs
  computed in Python, child lines, message), docs, package (lock copy, `pw_child.elf` in the zip, the list of Unix modules) and
  the harness.
- Results: all `tests/test_runtime*.py` — 567 OK (7 skipped); `tests.test_runtime_bump`, `tests.test_fork_tool`,
  `tests.test_runtime_deploy` — 59 OK; full `make test` not run.

## 4. Package

Builds: single run (no reproducibility comparison) — `title`, `template-overlay` and `package` once each. `wine-ps5` was not
built (Wine unchanged).

| File | SHA-256 | Notes |
| --- | --- | --- |
| `ps5steam-runtime-0.2.0-ps5steam.28.zip` | `72b2dcb0457bae43dde2a5891d728fcdf1c397401a9c6113be8ba6fad712b022` | 374,145,376 B, 2472 files (+ patch 0098's source) |
| manifest `ps5steam-runtime.json` | `92a0010030c5994955452237fa3bdad5c1720376f2d4699d142f646d0e89b46b` | 492,561 B, 29 capabilities (as `.27`) |
| `package.json` | `f0bfa5ddca49aa7654301fec6381ffe303ed44e799c369bd5f186d2d5207143f` | 21,123 B |
| title `eboot.bin` | `43e3cb9ea29d374ce428eab73ff7f44c18536b3fef207852b0d9cdcc3dc13e9a` | 308,943 B, fork 0001–0098, build id `f87cfe0d4e58adf92f9f8774ce3c2148db12bedb` |
| `pw_child.elf` | `d462c34290c3b163e70df3c4fd773f6359d0826fd07e1f3f15c6aac49a3ced96` | 186,584 B (`.27`: 185,800 B, `66962744…`); pinned as `fork.child_loader_sha256` |
| template `ps5steam-template-0.2.0-ps5steam.28.zip` | `ccd3680c834761acc1a09878eee66d4b3882f3adbf3d155c306192a97b9a093a` | 136,971,101 B, 1932 files, as `.27` but for the version |
| `template.json` | `f743a58da8c9c1cb415e7d9c517bb87989090422e7636f9577a1538df3ab1b16` | 335,128 B |
| lock copy `UPSTREAM-0.2.0-ps5steam.28.json` (= `UPSTREAM.json`) | `8a816a6f0d9d640ebbf4874984ab1bf0b9fa26f8f008d31ef6af279a42298aff` | 275,932 B, in `.toolchain/runtime/package/0.2.0-ps5steam.28/` |

`runtime_build.py verify` OK. Folder for a manual upload: `dist/console-upload-runtime28` (the template directory renamed
`.27` → `.28` + 5 files: `eboot.bin`, `pw_child.elf`, manifest, patch 0098's source, `template.json`; `upload.json`
`92e7f83c4705a4ed8c21ef18d6d7d88d219c7a16ada7c0bcb5d83387eef7ad95`).

## 5. Console trial and rollback

1. Antstream Arcade with "Procesy pomocnicze" (`PW_CHILDREN=1`): in `session-N.log` the child's lines as in `.27` (`at 120` …
   `at 127`, `at 103` … `at 113`, `at 7` … `at 11`) and the new `at 120: lowest module …`. After "wine startup", for each Unix
   module ntdll opens: `at 130` and `at 131` (status 0, `unresolved` 0) — first `wow64native.prx` and `wowprospero.prx`, then
   `win32u.prx` and others. No `handle_syscall_fault … at 800484000` and no `wow64native.dll not loaded`.
2. What to read when something fails: `at 131` with `status` ≠ 0 or `unresolved` > 0 (then `module <m>: unresolved import
   <NID>`), `at 132` (which module went to the kernel and why), `text … refused` (JIT memory). The `at 120: lowest module` line
   should show `eboot.bin 0x400000-0x584000` and the loader's text high up; other values mean a map other than MihawkOS's.
3. Any game without "Procesy pomocnicze": start and play as in `.27` (the title loads modules through the kernel as before).

**What remains (outside `.28`):** executable memory for PE code in an elfldr process (MihawkOS gives ntdll its own
`mmap`/`mprotect` through JIT — Wine patches our Wine does not have) — the next obstacle if WoW64 gets going; a program with
the fixed base `0x400000` in a child (needs the carrier's range given back and executable memory turned into JIT in Wine).

Rollback to `.27` through the lock (app 1.2.3 works with `.27` — the same capability bits):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5steam.27/UPSTREAM-0.2.0-ps5steam.27.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.27/UPSTREAM-0.2.0-ps5steam.27.json
```
