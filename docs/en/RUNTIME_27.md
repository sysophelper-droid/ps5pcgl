# Runtime `0.2.0-ps5steam.27` — ntdll's libkernel imports in a helper process (C39)

[Polska wersja](../RUNTIME_27.md)

Status: 2026-11-17 (**built, not deployed**). Previous: `0.2.0-ps5steam.26` ([RUNTIME_26.md](RUNTIME_26.md)). What changes:
**`pw_child.elf`** (the loader of programs a game starts) and the title's **`eboot.bin`** (the fork patch count, and finishing
the read of a child's output before its stream is closed). The Wine series (272 patches), every Wine module (also
`ntdll.prx.elf`), RADV, DXVK, VKD3D-Proton and the prefix template (except the version in `template.json`) are byte for byte
as in `.26`.

| Patch | What |
| --- | --- |
| fork **0097** | ntdll's libkernel imports tried in order against every candidate (each `libkernel*` module of the list, then handles 0x1 and 0x2001); an `at 120` line naming the candidates and a second `at 124` line with counts; a function of its own for each unresolved NID; the title reads the rest of a child's output before the stream `shutdown` |

## 1. Why

Console trial 2026-11-17 (runtime `.26`, Antstream Arcade with "Procesy pomocnicze" = `PW_CHILDREN=1`), the child's log:

```
at 121: ntdll.prx.elf read, 1002572 bytes
at 122: 3227648 bytes mapped read-write, reserved 1
at 123: relocated, status 0, 5 segments, 2 libraries
at 124: imports 0 by dlsym, 66 by the kernel's table, 2 ours, 117 unresolved
unresolved import mqQMh1zPPT8 / 7H0iTOciTLo / 9BcDykPmo1I / PfccT7qURYE
at 125: protections next, 6 runs
at 126: text 1 by JIT memory, 0 by the kernel's mprotect, 0 refused; read-only data 0 refused
at 127: ntdll ma
```

then `PW_CHILDREN start failed … step=ready errno=54`. The kernel's symbol table (`kernel_dynlib_resolve`) resolved all 66
`libSceLibcInternal` imports, and every `libkernel` import failed (119, two of them ours). `scan_modules` in
`native/pw_prx_elf_ps5.c` took **only the first** module whose name starts with `libkernel`, and took 0x2001 only when none
matched. In an elfldr process the payload SDK (`rtld_sprx.c`) looks for libkernel at handle **0x1**, and takes 0x2001 only
when 0x1 has no `sceKernelDlsym`. `sceKernelDlsym` with a NID resolved nothing (0 by dlsym).

The cut `at 127` line is the title's doing, not the child's: the child writes lines of up to 400 B, and the title reads the
stream 1024 B at a time. Most likely the title did `shutdown(SHUT_RDWR)` after the failed start, and FreeBSD's `soshutdown`
then flushes the receive buffer. The rest of the line was lost, and so was everything after it, including the
unresolved-import function's line (it writes to fd 1, which reaches the title like the `say` lines).

## 2. Behaviour

- `src/pw_prx_elf.c/.h`: a new pure function `pw_prx_elf_kernel_candidates(names, handles, count, fixed, fixed_count, out,
  capacity)`. It returns every module of the list named `libkernel*` with a handle > 0 (in list order), then the fixed
  handles. Each handle appears once, there are at most `PW_PRX_ELF_KERNEL_CANDIDATES` = 8 entries, and room is always kept
  for the fixed handles.
- `native/pw_prx_elf_ps5.c`: the module list is read at the start of the load. The fixed handles are 0x1 (the SDK's) and
  0x2001 (the title's). An import of a `libkernel*` library goes through the candidates in order (`sceKernelDlsym`, then
  `kernel_dynlib_resolve`, for each), and `by_candidate[i]` records which candidate resolved it. An import of another library
  that its own handle did not answer (and a name with no library) also tries the candidates, then, when it has no handle of
  its own, `libSceLibcInternal`, as before. `libSceLibcInternal`'s imports resolve as in `.26`.
- An unresolved import: each distinct NID gets a function of its own (128 slots; later ones share one without a NID). When
  called, it writes `pw_prx_elf: unresolved import <NID> of ntdll was called` and ends the process (`_exit(3)`).
- `native/pw_children_run.c` (title): on a failed start and when the control socket closes, `drain_output` gives the output
  reader time to finish reading before the stream is closed: it stops after 60 ms with no new bytes, or after 500 ms at most.

New and changed child lines (numbers and system library names only, sanitised to `[A-Za-z0-9_.-]`):

| Line | Meaning |
| --- | --- |
| `at 120: modules <n> (list <s>), libSceLibcInternal 0x<h>, <k> libkernel candidates` | the module list (`<s>` = `sceKernelGetModuleList`'s result) |
| `libkernel candidate <i>: <name>, handle 0x<h>` (up to 8; `(fixed)` for 0x1/0x2001) | the candidates in the order tried |
| `at 124: imports <a> by dlsym, <b> by the kernel's table, <c> ours, <d> unresolved` | as in `.26` |
| `at 124: libkernel by candidate <n0> <n1> …; other libraries by a candidate <m>` | how many libkernel imports each candidate resolved |
| `pw_prx_elf: unresolved import <NID> of ntdll was called` | an unresolved import was called (the process ends) |

No new capability (29, as `.26`); app 1.2.3 works with `.27` as with `.26`.

## 3. Tests

- The fork's host tests (in the title build, clang-18, `host_tests.log`): `test_pw_prx_elf` + `test_kernel_candidates`
  (order, handle 0 and repeats skipped, no list, room for the fixed handles, bad arguments) — `prx elf passed: … libkernel
  candidates`. `test_pw_children_run` + mode `MODE_DIES`: 41 lines, the end before READY, a reader that takes 64 B per 5 ms
  and a `stream_shutdown` that drops unread bytes as FreeBSD does. The last line is in the log (`pw_children_run: ok`). On
  the old `pw_children_run.c` this case fails (checked). The final descriptor count waits 700 ms instead of 50. Also gcc with
  ASan/UBSan in the `ps5steam-runtime-wineps5:2` image: both OK (`test_pw_children_run` 5 runs).
- `pw_child.elf` compiled with the payload SDK v0.42 (`-Werror`) in the title build.
- `python3 scripts/fork.py check --wine`: 96 patches, each applies (also after `upstream-patches/`).
- `tests/runtime27_candidates_harness.c` (ASan/UBSan, clang on the Mac, from `tests/test_runtime27.py`): the candidate choice
  on lists shaped like an elfldr process's.
- `tests/test_runtime27.py` (14 tests): the lock (version, `.26`'s rollback pins, own pins, patch 0097 without a capability,
  series order, Wine unchanged), the patch's content (author, files, core, console code, lines, `drain_output`, message),
  docs, package (lock copy) and the harness.
- Results: all `tests/test_runtime*.py` — 554 OK (7 skipped); `tests.test_runtime_bump`, `tests.test_fork_tool`,
  `tests.test_runtime_deploy` — 59 OK; full `make test` not run.

## 4. Package

Builds: the user's instruction "single run (no reproducibility comparison)" arrived when `title`, `template-overlay` and
`package` had already run twice each. Both runs of each step gave identical files (sums below); nothing was repeated after
that instruction.

| File | SHA-256 | Notes |
| --- | --- | --- |
| `ps5steam-runtime-0.2.0-ps5steam.27.zip` | `972f4fd2bdfc5518400ea3c4191150445ffaa6f0e7f7dabdbc266fa2dc340dc6` | 374,119,010 B, 2471 files (+ patch 0097's source) |
| manifest `ps5steam-runtime.json` | `651acfe7558a12bea91f0df411c1df529ddf791aef63b10940dae0a5559c3df0` | 492,201 B, 29 capabilities (as `.26`) |
| `package.json` | `49b97a0d47fc9d693748024aa46f563ddbb02101009fe80489ec42d39064c9fd` | 21,123 B |
| title `eboot.bin` | `5d7522427b9dcb5b2e2a9866d7492539610642c7a57266b2a56d075f50b76353` | 308,943 B, fork 0001–0097, build id `3fe6e9ba135e4ce1331fccfbb774eceea884f9d6` |
| `pw_child.elf` | `6696274421a7393c08dabcdf866677f49eff22d9cac47cce1837cafcf2a4cc11` | 185,800 B (`.26`: 148,448 B, `57c31c4b…`); pinned as `fork.child_loader_sha256` |
| template `ps5steam-template-0.2.0-ps5steam.27.zip` | `d730babfb042cc72dd498fe24498fc41818bc0ed305fcea6ab78e8c48031abfa` | 136,971,101 B, 1932 files, as `.26` except the version |
| `template.json` | `de696786237183580224f8c9f7cb7be30bb8456705c0364cf4ebbe866cb78b24` | 335,128 B |
| lock copy `UPSTREAM-0.2.0-ps5steam.27.json` (= `UPSTREAM.json`) | `d9f1a5bbe49ca4ed3ab51aca2172a81ca0464b07da93f75ad9b1c6fc8e21c87a` | 273,839 B, in `.toolchain/runtime/package/0.2.0-ps5steam.27/` |

`wine-ps5` was not built (Wine unchanged). `runtime_build.py verify` OK. Folder for a manual upload:
`dist/console-upload-runtime27` (rename of the template folder `.26` → `.27` + 5 files: `eboot.bin`, `pw_child.elf`, the
manifest, patch 0097's source, `template.json`; `upload.json`
`cbcdcb89ee667c3ff40b3674db0de53ecaca24629db126ec31a0900ad4918b4f`).

## 5. Console trial and rollback

1. Antstream Arcade with "Procesy pomocnicze" (`PW_CHILDREN=1`): in `session-N.log` an `at 120` line with the list of
   candidates (name and handle), then `at 121` … `at 127` in full. What to read: the second `at 124` line, i.e. which
   candidate resolved the libkernel imports; if some are still unresolved, their NIDs (`unresolved import …`) and possibly
   the line `pw_prx_elf: unresolved import <NID> of ntdll was called`. Then `at 103` … `at 113`, `at 7` … `at 11`.
2. If no candidate resolves the libkernel imports: the names in `at 120` show whether the process's libkernel is on the list
   and under which handle. The next step is then trying every module of the list, or copying the symbol table ourselves.
3. Any game without "Procesy pomocnicze": starts and plays as with `.26`.

Rollback to `.26` through the lock (app 1.2.3 works with `.26` — the same capability bits):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5steam.26/UPSTREAM-0.2.0-ps5steam.26.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.26/UPSTREAM-0.2.0-ps5steam.26.json
```
