# Runtime `0.2.0-ps5steam.32` — native WoW64 in helper processes (C39)

[Polska wersja](../RUNTIME_32.md)

Status: 2026-11-18 (**built, not deployed**). Previous: `0.2.0-ps5steam.31` ([RUNTIME_31.md](RUNTIME_31.md)). What changes:
**`pw_child.elf`** (the helper processes' loader gives ntdll a `syscall` instruction of its own), the title's **`eboot.bin`**
(the same fork series, a new build id; the title's code unchanged) and, among the Wine modules, **`ntdll.prx`** with
**`ntdll.prx.elf`** (Wine patch 1233; series of 276 patches). The other Wine modules, RADV, DXVK, VKD3D-Proton and the prefix
template (except the version in `template.json`) are byte for byte as in `.31`. **No new file** enters the package (except
patch 0102's source).

| Patch | What |
| --- | --- |
| fork **0102** | the child loader (`native/child/pw_child.c`): a `syscall; jb; ret` instruction in its own code, handed to ntdll through `__wine_ps5_set_helper_syscall` before Wine's thread starts, and the line `native WoW64: this loader's syscall instruction given to ntdll`; the rules `wine/ps5/children/pw_children_kernel.h` (pure, host test `test_pw_children_kernel`); ntdll's export and the header in `tools/build_wine_ps5.sh` (and its test `tests/test_build_wine_ps5.py`), the header also in `tools/build_host_wine.sh` |
| Wine **1233** (in fork 0102) | ntdll (`signal_x86_64.c`): only a helper process, only when patch 0883's search found nothing and only after 0883's proof takes the loader's instruction; then the signal-frame check and the readiness as in the title; one new helper line (`helper native caps`); `PW_CHILD_NATIVE_WOW64=0` keeps a helper on the translator; the title unchanged |

## 1. Why

Console trial 2026-11-18 (runtime `.31`, Antstream Arcade with "Procesy pomocnicze" = `PW_CHILDREN=1`), log
`PW_CHILD 204:` (the CEF 75 renderer, a 32-bit program in a helper process):

- The IPC plumbing works: `PW_CHILDREN shm probe … map=0 read=ok write=ok`, `census2 section_fds=121 section_views=23
  fd_send_failed=0 dup_handles=15 inherited=7`.
- The renderer stalls after about 5 s (`PW_CHILDREN idle pid=204 threads=10 last_request_s=5 requests=3286`).
- **Native WoW64 does not start in the helper:** `wine-ps5: helper process: native WoW64 caps 0: libkernel syscall 0, sysarch 0,
  cs 0x43, ds 0x3b, xstate features 0x7, signal xstate size 320` and `wow64native asked for native caps (version 1): 0, it needs
  0x7` → `err:wow:process_init wow64native.dll did not start (c00000bb); using wowprospero.dll`. So the 32-bit renderer runs on
  the `wowprospero` translator, while in the title the same game has `wow64native initialized: cs32=0033 ss32=003b cs64=0043 avx=1`.

Where the zero comes from: Wine patch 0883 registers Wine's signal handlers through **the kernel's own `sigaction`** (system call
416, because libkernel's wrapper enters a handler through code that reads TLS through `%fs`, and in 32-bit code `%fs` holds the
guest's TEB). It takes the `syscall` instruction from the title's libkernel: the module record of handle `0x2001` named
`libkernel.sprx`, `getppid + 10` (`native_libkernel_resolver.c`). Without it `caps` = 0, and `wow64native` needs 7. A helper
process runs in elfldr's carrier: its libkernel is `libkernel_sys.sprx` at handle `0x1` (PS5_MihawkOS `ee6f530`,
`docs/IA32_DESIGN.md`, M0; our loader: `libkernel candidate 0: (fixed), handle 0x1`, `libkernel by candidate 109 0`), its module
list has one module (`modules 1 (list 0)`, `eboot.bin 0x400000-0x584000`) — 0883's search finds nothing and clears both fields
(hence `sysarch 0`, although ntdll's `sysarch` import is resolved). The selectors (`cs 0x43`, `ds 0x3b`) and the xstate layout
(7, 320) are the title's.

MihawkOS measured in payload processes (M0): 32-bit code runs under the GDT selector `0x33` (FreeBSD's `cs32_sel` and our
`wow64native`'s `PW_NATIVE_CS32`), there is no user LDT (`I386_SET_LDT`/`GET_LDT`: `EINVAL`) — not needed, the kernel's
`sigaction` through the payload SDK's raw `syscall()` works, and its helper loader gives ntdll exactly such a raw `sigaction`
(`__wine_ps5_set_payload_sigaction`, "a payload may make the system call"). The SDK v0.44 `syscall()` is a `syscall` instruction
in the payload's own code (checked by disassembling `libc.a`).

**The translator anomaly (`syscall 0x43 came back replaced`).** In Wine's 32-bit table (`dlls/ntdll/ntsyscalls.h`) `0x43` is
**`NtContinue`** and `0xd5` is **`NtRaiseException`**. Both replace the thread's context by definition, so `wowprospero` sees the
`RESET_STATE` flag and logs `log_reset` (the first 64 of each kind). For a new thread `LdrInitializeThunk` ends with `NtContinue`
on the start context, which Wine builds with `Eax` = the thread's start routine and `Eip` = `RtlUserThreadStart`
(`dlls/ntdll/unix/signal_x86_64.c`) — hence the address-like "status" (`0x68e74430` for four threads with the same routine) and
`eip … -> 0x6d82e450` (`RtlUserThreadStart` in the 32-bit ntdll at `0x6D820000`). `0xd5` → `eip … -> 0x6d82e34c`
(`KiUserExceptionDispatcher`) are the program's exceptions (CEF raises them, e.g. to name threads). This is neither a broken
thread start nor the cause of the stall; the lines are also in `.30`/`hang` (always only in helpers — the title is native). No
change in `.32`.

## 2. Behaviour

- **The child loader** (`native/child/pw_child.c`): `pw_child_syscall` — `syscall; jb 1f; ret; 1: mov $-1,%rax; ret` in
  `pw_child.elf`'s text (entered as libkernel's stubs from their instruction on: `%rax` the number, `%rdi`, `%rsi`, `%rdx` the
  arguments; an error → −1, errno not set — ntdll only compares with −1). After ntdll's exports are found (`at 8`) and before
  Wine's thread (`at 10`) it calls `__wine_ps5_set_helper_syscall` when ntdll has it and writes `native WoW64: this loader's
  syscall instruction given to ntdll` (or `not taken (ntdll from before Wine 1233)`).
- **ntdll** (Wine 1233, `pw_native_resolve_kernel`): first 0883's search as before (for the title the only change: the early
  `return` became a condition — the same call). Then, **only in a helper process** (`ps5_children_role() == PW_CHILDREN_CHILD`,
  i.e. `WINE_PS5_SERVER_FD`): `pw_children_kernel_choose` — 0883's result wins; otherwise, without `PW_CHILD_NATIVE_WOW64=0`, with
  an instruction from the loader and the `sysarch` import — 0883's proof: `getpid` and `getppid` through the same instruction give
  the process's two ids (swapped calls are answered only by a real instruction), a raw `sigaction(SIGSEGV)` query answers 0. Only
  then `pw_native_kernel = { the loader's instruction, the sysarch import }`. The rest is unchanged: the signal-frame check
  (`SIGUSR2` with a marked MXCSR, `PW_NATIVE_FRAME unverified` on a mismatch), the nine handlers registered through raw entries,
  `caps` = 7 with `cs 0x43`, `ds 0x3b`, xstate 7/320. `wow64native`'s `process_init` reads `caps`, sets `fs_set_proc` to `sysarch`
  and enters 32-bit code through `0x33`; when it refuses, `wowprospero` stays (`wow64native.dll did not start …; using
  wowprospero.dll`, the path of patch 0614).
- **The switch:** `PW_CHILD_NATIVE_WOW64=0` (exactly `0`) in the game's environment — passed down to helpers
  (`pw_children_env_drop` keeps it; in the app through the game profile's `[debug] env`) — keeps a helper on the translator as
  in `.31`. Choosing the "translator" CPU in the game profile (`WINE_PS5_WOW64_CPU` unset) applies to the title and helpers alike.
- **LDT** — information only: `sysarch(I386_GET_LDT, {0, &descriptor, 1})` once in a helper; `wow64native` uses no LDT (the
  GDT's 32-bit selector `0x33`).

| Line | Meaning |
| --- | --- |
| `pw_child <hash>: native WoW64: this loader's syscall instruction given to ntdll` | child: the instruction handed over (`not taken (ntdll from before Wine 1233)` — an old ntdll) |
| `wine-ps5: helper native caps: syscall gadget <a> from <where>, sysarch <found\|missing>, ldt <ok\|refused errno <e>\|not asked>, frame <ok\|unverified\|not tried>, caps <c>` | the helper's ntdll (Wine 1233): `from the child loader` (expected), `from libkernel (as the title)` (0883 found it after all), `from nowhere (<why>)`: `PW_CHILD_NATIVE_WOW64=0`, `the loader gave none`, `no sysarch`, `getpid/getppid did not come back`, `the raw sigaction query failed`; `caps 0x7` = `wow64native` can start |
| `wine-ps5: helper process: native WoW64 caps <c>: libkernel syscall <0\|1>, sysarch <0\|1>, …` | as in `.31` (kept); on success `caps 0x7: libkernel syscall 1, sysarch 1` |
| `wine-ps5: helper process: wow64native asked for native caps (version 1): <c>, it needs 0x7` | as in `.31`; on success `0x7` |
| `wow64native initialized: cs32=0033 ss32=003b cs64=0043 avx=1` | `wow64native` (unchanged): in a helper as in the title — **the goal of `.32`** |

**Guarantee for ordinary games (without "Procesy pomocnicze") and for the title:** the new path runs only with
`ps5_children_role() == PW_CHILDREN_CHILD` (the variable `WINE_PS5_SERVER_FD`, which only the child loader sets; host test
`test_pw_children_kernel`: without the helper role — even when the loader handed something over — the result is `not a helper`
and no call is made), and in the title the order and calls of 0883's search are the same (the only change: `if (…) return;` →
`if (!…) resolve(…)`; the frame check's result stored in a variable that only the helper line reads). The title never calls the
export `__wine_ps5_set_helper_syscall`. Off the console: everything under `__PROSPERO__`; `unifdef -U__PROSPERO__` of
`signal_x86_64.c` before and after patch 1233 gives an identical file (checked 2026-11-18). `pw_child.elf` runs only with
"Procesy pomocnicze".

No new capability (29 as in `.31`); app 1.2.6 works with `.32` as with `.31`.

## 3. Tests

- Fork host tests: the new `test_pw_children_kernel` (a fake kernel: 0883's result wins for everyone, without the helper role
  nothing is called, the switch only as exactly `0`, no instruction/`sysarch`, the proof — swapped ids, a refused `sigaction`
  also as the SDK raw call's positive errno — the line's format, truncation in a short buffer, the `i386_ldt_args` layout) —
  clang on the Mac with ASan/UBSan, clang-18 and gcc with ASan/UBSan in the image `ps5steam-runtime-wineps5:2`, OK;
  `test_pw_children_rules` — OK. The Wine build runs `test_pw_children_kernel` and checks the line's string, the switch and the
  export in `ntdll.prx`.
- `signal_x86_64.o` with patch 1233 compiled with the PS5 compiler in a copy of the Wine volume: the same two warnings as before
  the patch (`thread_data`, `fs32_sel`), no new ones; `pw_child.c` compiled with the payload compiler with `-Wall -Wextra
  -Werror` (disassembly: `syscall; jb; ret; mov $-1,%rax; ret`); `fork.py check --wine`: 101 patches, each applies.
- `tests/test_runtime32.py` (12 tests): the lock, the patch's content (loader, rules, Wine 1233: only a helper, the title's
  search the same call), host tests under ASan/UBSan, docs, package.
- Results: all `tests/test_runtime*.py` — 621 OK (7 skipped); `tests.test_runtime_bump`, `tests.test_fork_tool`,
  `tests.test_runtime_deploy` — 59 OK; full `make test` not run.

## 4. Package

Builds: single run (no reproducibility comparison) — `wine-ps5` once (after an attempt stopped by a test, below); `title`,
`template-overlay` and `package` once per version of patch 0102 (two, below).

| File | SHA-256 | Notes |
| --- | --- | --- |
| `ps5steam-runtime-0.2.0-ps5steam.32.zip` | `e041e7bf5a91431bf6f8c54558490bf6cc1bbb23c1a49b35e12f2c5a1b20211e` | 374,263,590 B, 2476 files (+ patch 0102's source) |
| manifest `ps5steam-runtime.json` | `3f9616702b7ff830563747592bb1473bf049ca91ba8f95099f487147afc591d8` | 494,003 B, 29 capabilities, as `.31` |
| `package.json` | `500df05e2674f1bc42374bb41cb49fabca3f5cc8fe85dcc8c45da9cb80ae1ec4` | 21,123 B |
| title `eboot.bin` | `e7b1e84bf9508bda56e6cf47ddf80ccaaff2e9cdd8a9a79ac160a5234d0967a9` | 327,119 B, fork 0001–0102, build id `c02a3e74fb37bf257e97a8ac786c0334facb8fc7` |
| `pw_child.elf` | `d9f18517206b0f2f171b02e47f34304c7dd79cd102379346d26476b08b7648a5` | 205,816 B (`.31`: 205,776 B, `72a781c3…`); pinned as `fork.child_loader_sha256` |
| `ntdll.prx` | `024444efd225e586ca473ec04bdbab878308f94569ebfa6321cb0d7669939462` | 878,930 B (`.31`: 877,426 B, `1966f621…`); Wine 276 patches, series `10526efbdb59d07fcf068e3bb2d133079826cacae7a65bf13b9373a56c9b52ec` |
| `ntdll.prx.elf` | `5398321565be098f97360e444e5e1cfb8ba7fdd883ae832990c16b6295dd9354` | 1,003,068 B (`.31`: 1,002,868 B, `33702503…`); the other 156 Wine modules = `.31` (also `wineserver.prx` `aa27f657…`) |
| template `ps5steam-template-0.2.0-ps5steam.32.zip` | `0dd86dbd57b638659563fb34098ce5e49b5d475096106cf4a01ddeb22d19fef4` | 1932 files, as `.31` except the version |
| `template.json` | `e63d1983910f9453444b6155f963a77ee8dcb728508861b78104e435011a5771` | 335,128 B |
| lock copy `UPSTREAM-0.2.0-ps5steam.32.json` (= `UPSTREAM.json`) | `210c6a8b41c59874584fc673f8f0feeb9425235799bbe1be80c51ca9088b2b3b` | 286,435 B, in `.toolchain/runtime/package/0.2.0-ps5steam.32/` |

`runtime_build.py verify` OK. The first `wine-ps5` attempt stopped before compiling on the fork test `tests/test_build_wine_ps5.py`
(it did not know the new header `pw_children_kernel.h`; the test was completed in patch 0102, the lock got the patch's new sha);
the second passed — this was not a reproducibility comparison. Then the fork test `tests/test_build_host_wine_staging.py` (through
`tests/test_runtime23.py`) showed that `tools/build_host_wine.sh` did not stage the new header: added in patch 0102 (the header
sits in a `__PROSPERO__` block, the host build does not change), so `unpin`, a second `title`, `template-overlay` and `package`
with the new patch 0102 (not a reproducibility comparison either: `pw_child.elf`, the template and the Wine modules came out the
same, `eboot.bin` has a new build id); `wine-ps5` was not repeated — no file of the Wine build changed (`build_host_wine.sh` serves
the template's host build). Folder for a manual upload: `dist/console-upload-runtime32` (a rename
of the template directory `.31` → `.32` + 7 files: `eboot.bin`, `pw_child.elf`, `ntdll.prx`, `ntdll.prx.elf`, the manifest, patch
0102's source, `template.json`; `upload.json` `25848e839842b49aa18f97999a6ed47e48e100cc3cb6a5ada970c058eba6807e`).

## 5. Console trial and rollback

1. Antstream Arcade with "Procesy pomocnicze" (`PW_CHILDREN=1`), a moment in the game, then close it. In `session-N.log` for the
   renderer (`PW_CHILD <pid>:`):
   - `native WoW64: this loader's syscall instruction given to ntdll`;
   - `wine-ps5: helper native caps: syscall gadget 0x2… from the child loader, sysarch found, ldt …, frame ok, caps 0x7` —
     **the goal**; `frame unverified` = the signal frame in elfldr's carrier differs from the title's (report the
     `PW_NATIVE_FRAME unverified` line); `from nowhere (getpid/getppid did not come back)` or `(the raw sigaction query failed)` =
     the kernel does not accept `syscall` from the loader's text;
   - `wow64native asked for native caps (version 1): 0x7` and **`wow64native initialized: cs32=0033 …`** in a `PW_CHILD` line;
     no `wow64native.dll did not start`;
   - whether the renderer still stalls (`PW_CHILDREN idle pid=… last_request_s=…`) and whether the `came back replaced` lines
     are gone (they are `wowprospero`'s);
   - new helper failures after 32-bit code starts (`PW_CHILD … fault`, `exit status`) — then trial 2;
   - at the end, as in `.31`, `PW_CHILDREN stop before exit: … left=0`.
2. If the renderer fails with native WoW64: the same session with `PW_CHILD_NATIVE_WOW64=0` in the game profile's `[debug] env`
   (the title native, helpers on the translator as in `.31`).
3. Any game without "Procesy pomocnicze" (preferably a 32-bit one): starts and plays as with `.31`, the title's log has
   `wow64native initialized` as before, no `helper native caps` line.

**What remains (outside `.32`):** why the renderer stalls (if not because of the translator); executable memory for V8's JIT
code in a helper's native mode (anonymous `PAGE_EXECUTE_*` pages in an elfldr process — the helper's 64-bit PE modules already
run natively, 32-bit code has not run there yet); a signal on a loader thread without Wine's alternate stack (as in the title for
its own threads).

Rollback to `.31` through the lock (app 1.2.6 works with `.31` — the same capability bits):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5steam.31/UPSTREAM-0.2.0-ps5steam.31.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.31/UPSTREAM-0.2.0-ps5steam.31.json
```
