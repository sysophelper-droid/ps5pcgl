# Runtime `0.2.0-ps5steam.30` — log, memory and names of the helper processes (C39)

[Polska wersja](../RUNTIME_30.md)

Status: 2026-11-17 (**built, not deployed**). Previous: `0.2.0-ps5steam.29` ([RUNTIME_29.md](RUNTIME_29.md)). What changes:
**`pw_child.elf`** (the loader of programs a game starts), the title's **`eboot.bin`** (the children's output filter, the summary
line, answers to name lookups) and, among the Wine modules, only **`ntdll.prx`** with **`ntdll.prx.elf`** (Wine patch 1231 and
the flexible-memory fallback in `pw_wine_dmem`; series of 274 patches). The other Wine modules, RADV, DXVK, VKD3D-Proton
and the prefix template (except the version in `template.json`) are byte for byte as in `.29`. **No new file** enters the package
(except patch 0100's source).

| Patch | What |
| --- | --- |
| fork **0100** | the child's log: the loader's own lines always, repeats folded, the first 2500 lines at once, the last 1500 at the end, always a `PW_CHILDREN summary` line; a child may go past the title's slice up to `PW_CHILD_DMEM_LIMIT_MIB` (1024 MiB), then Wine's flexible-memory fallback in a helper process (`WINE_PS5_HELPER_FLEX_MIB`, 256 MiB); `ws2_32.prx`'s 7 libSceNet functions by NID in the loader — the title answers name lookups; `exit`/`_exit` say their status |
| Wine **1231** (in fork 0100) | in a helper process the high area is `PW_CHILD_HIGH_RESERVE_GB` (64 GiB instead of 512), after a memory refusal no search of the next piece of the range, of the refused addresses in one search the first 8 are logged (the first with size, status and errno), the rest counted; the title unchanged |

## 1. Why

Console trial 2026-11-17 (runtime `.29`, Antstream Arcade with "Procesy pomocnicze" = `PW_CHILDREN=1`; the CEF helpers are
32-bit programs, WoW64). The title's reserve worked (`children direct reserve gave 384 MiB to a start`); the child:
`memory budget: flexible 8080 MiB free, direct reserve 384 MiB … (start)`, `direct memory 12288 MiB, largest free block 360 MiB
(status 0)`. Child 1387: ntdll and `wow64native`/`win32u`/`wowprospero` in user space, WoW64 runs `AntstreamArcade.exe` (a CEF
subprocess): `libcef.dll`, `chrome_elf.dll`, EOSSDK, ffmpeg, OpenSSL, `d3d11`/`dxgi` (DXVK), `opengl32`/`wined3d`; modules
`libfreetype`, `secur32`, `libgnutls`, `crypt32`, `dwrite`, `opengl32` with status 0; `wine-ps5: headless helper process: no
Vulkan, no display of its own`; Chromium code runs (`Shutdown handler: initalize`). Then:

```
memory budget: flexible 8080 MiB free, direct reserve 384 MiB, used 378 MiB, refusals 1 (first refusal)
memory budget: peak 378 MiB, 236 allocations, 29 releases, 1 over the cap, 0 GPU mappings refused (first refusal)
wine-ps5: direct memory allocate refused: address 0, 6553600 bytes, protection 0, status 0x8002000c, largest free block 5 MiB (refusal 1)
023c:err:virtual:map_free_area helper process: the search for 640000 bytes ends after 0 refused addresses, memory refused
023c:err:virtual:anon_mmap_tryfixed reservation refused for 8000000000-8000640000, which no mapping holds (query 0)
```

and 1024 more `reservation refused` 64 KiB apart (`…ends after 1024 refused addresses`), the same for every later allocation
(thread 0240 until the end of the output). The children end `how=output-closed after_s=1..3 lines=4000 dropped=1829..5908` — the
end of each child's output was lost behind the 4000-line cap. `ws2_32.prx` in the child: 7 unresolved imports (`Nlev7Lg8k3A`,
`dgJBaeJnGpo`, `C4UgDHHPvdw`, `Nd91WaWmG2w` and 3 more beyond the list). Nothing new on screen.

Analysis:

- **Memory.** 378 of the 384 MiB slice in three seconds: the slice is too small for CEF, and the cap was hard, while the
  application's pool has gigabytes free. PS5_MihawkOS gives its helper processes the whole pool (`ee6f530`
  `native/proton_payload_child.c`, `payload_allocate_direct`, no cap). The "8080 MiB free" of flexible memory is no budget:
  MihawkOS measured a payload's flexible memory as the system pool, shared with the console's processes
  (`docs/FLEXIBLE_MEMORY.md`: about 1 GiB on the Pro, the kernel trimming other processes from ~780 MiB;
  `sceKernelAvailableFlexibleMemorySize` in a payload reads ~8 GiB). So direct memory stays first (as MihawkOS: "helpers that
  keep all data in direct memory") and flexible memory is a bounded fallback — the opposite of "flexible first", on purpose.
- **Address space.** The refusals at `0x8000000000` are **not** a smaller user address space of the payload: ntdll reserves
  `0x1000000000` + 512 GiB (to `0x9000000000`), and `which no mapping holds` is its own reservation. After a memory refusal
  patch 1230 ended the search in the piece below the GPU region, and `ps5_map_free_area` started again in the piece above it
  (`0x8000000000`) — 1024 refusals more. MihawkOS uses the same high area in payloads (patch 2421 "as large as the kernel
  grants", its `tests/guest-address-space-probe.c` checks up to `0xfc00000000`), so a smaller area in a helper is our choice (a
  32-bit WoW64 program has its memory below 4 GiB), not a port.
- **Network.** The 7 NIDs are `sceNetInit` (`Nlev7Lg8k3A`), `sceNetPoolCreate` (`dgJBaeJnGpo`), `sceNetPoolDestroy`
  (`K7RlrTkI-mw`), `sceNetResolverCreate` (`C4UgDHHPvdw`), `sceNetResolverDestroy` (`kJlYH5uMAWI`), `sceNetResolverStartNtoa`
  (`Nd91WaWmG2w`), `sceNetResolverStartNtoa6` (`zl35YNs9jnI`) — all from the `libSceNet` library of `ws2_32.prx`'s import table
  (the common library letter `#C#D`; NIDs computed with the test's `nid()`) — the console's resolver, which Winsock asks for every
  dotted name (`wine/ps5/pw_ws2_32_libc.c`). A process elfldr starts has only the carrier in its module list (`at 120: modules
  1`), so no libSceNet; the first name lookup would have called a stub that ends the process. MihawkOS: loading libSceNet in a
  helper, with a second helper, brought the title's threads down (`docs/history/2026-10-07/docs/WINDOWS_PROCESSES.md`, "The
  network: names and TLS"), so there the title answers names — as here.

## 2. Behaviour

- **The child's log in the title** (`wine/ps5/children/pw_children_log.h`, pure, host test `test_pw_children_log`;
  `native/pw_children_run.c`):
  - the loader's own lines (`pw_child <hash>: …`, `pw_prx_elf: …`) always, at once;
  - repeats: a line with the same pattern as the one before (each run of hex digits holding a decimal digit → one `#`) is shown
    3 times in a row, the rest of the run counted and said in one line `... the line before repeated <n> more times`;
  - the first 2500 other lines at once, then a ring of the last 1500, written after the output ends (100 lines at a time with a
    20 ms pause, so the log's writer keeps up); what fell out of the ring is counted as `dropped`;
  - **always** a summary line at the end (below), also when the process ended by a signal or a failed step.
- **The child's memory** (`wine/ps5/children/pw_children_dmem.h`, `native/child/pw_child_dmem_ps5.c`): the slice from the title
  stays what the title holds in reserve; the child may go further from the pool (nothing held back) up to its limit
  `PW_CHILD_DMEM_LIMIT_MIB` from the game's environment (digits only; unset or anything else = 1024; `0` = the slice only, as
  `.29`; others clamped to 64–4096; never below the slice). `sceKernelAvailableDirectMemorySize` in the child reports what is
  left of the limit.
- **Wine's flexible-memory fallback** (`wine/ps5/pw_wine_dmem.{c,h}`, `pw_wine_dmem_ps5.c`): an optional `fallback` op; in a
  helper process (`WINE_PS5_SERVER_FD` set), when a range's direct memory is refused, the range gets ordinary memory (a fixed
  read-write mapping over the reservation, then protected) up to `WINE_PS5_HELPER_FLEX_MIB` (digits only; unset or anything else
  = 256; `0` = none; at most 1024). Its runs (`PW_WINE_DMEM_FLEXIBLE`) are counted and freed like the rest;
  `__wine_ps5_fallback_stats` (a new `ntdll.prx` export) gives the counters. In the title the op refuses at once (limit 0).
- **ntdll's heap in the child**: `WINE_PS5_HEAP_HEADROOM_MB=64` (was 0) unless the game's environment sets it: the heap spills to
  flexible memory (`WINE_PS5_HEAP_SPILL_MB`, 128 MiB) before the limit runs out, and the last 64 MiB stay for Wine's commits.
- **Names** (`native/child/pw_child_net_ps5.{c,h}`, frames `PW_CHILDREN_RESOLVE`/`PW_CHILDREN_RESOLVED` in
  `pw_children_wire.h`): the 7 libSceNet functions by NID from the user-space loader; init, pools and resolvers are bookkeeping,
  a lookup (`StartNtoa`/`StartNtoa6`) goes to the title in a frame and waits for the answer (40 s at most, 8 at once). The title
  (`native/pw_children_run.c`, `pw_children_ps5.c`) asks its own resolver on a thread of its own (5 s, 2 retries, a pool and a
  resolver per question — as the title's Winsock; 8 at once at most, refused beyond) and answers only the program that asked, if
  it still runs. **Names never reach the log**; counters in the summary and in the child's end lines.
- **The program's end** (`native/child/pw_child.c`): `exit` (`uMei1W9uyNo`) and `_exit` (`6Z83sYWFlA8`) of the loader's modules
  go through the loader: a line `exit status <n> (exit|_exit)`, then the end `memory budget` lines (once).
- **Wine 1231** (`dlls/ntdll/unix/virtual.c`, rules in `pw_children_rules.h`, host test `test_pw_children_rules`): in a helper
  process the high area is `PW_CHILD_HIGH_RESERVE_GB` (digits 1–512, else 64; `PW_PS5_HIGH_RESERVE_GB` stays the title's) — it
  ends below the GPU region, so nothing is reserved above it; a search after a memory refusal does not go on to the next piece of
  the range; of the refused addresses in one search the first with size, status and errno, then only 8, and a search that finds
  room after more refusals says so.

**Guarantee for ordinary games (without "Procesy pomocnicze"):** all new title code runs in `pw_children_run` (output filter,
summary, answers to `RESOLVE`), which `pw_children_ps5_start` does not start without `PW_CHILDREN=1` — as in `.29`. In Wine: the
rules answer "unchanged" for the roles `OFF` and `TITLE` (`pw_children_high_reserve_gb` 0, `pw_children_refusal_logged` 1,
`pw_children_flex_mib` 0; host test for both roles), 1230's stop (on which the new loop break in `ps5_map_free_area` depends)
never happens for the title, and the `fallback` op in the title refuses at once — the same refusal path as in `.29`. Nothing
changes off the console: `unifdef -U__PROSPERO__` of `virtual.c` before and after patch 1231 gives an identical file (checked
2026-11-17).

| Line | Meaning |
| --- | --- |
| `PW_CHILD <pid>: ... the line before repeated <n> more times` | title: a run of one pattern folded |
| `PW_CHILD <pid>: ... past the first <k> lines: <d> left out, the last <t> follow` | title: after the output ends, before the ring of last lines |
| `PW_CHILDREN summary pid=<p> program=<hash> end=<exit n\|_exit n\|signal n\|failed-<step>\|unresolved-import\|unknown> last_at=<n> budget_end=<0\|1> lines=<n> shown=<n> folded=<n> tail=<n> dropped=<n> names=<n> names_failed=<n>` | title: always after a program's output |
| `exit status <n> (exit\|_exit)` | child: the end's status |
| `memory budget: limit <l> MiB, <a> allocations past the slice; Wine flexible fallback <f> MiB (peak <p>), <m> maps, <r> refused; heap direct <h> MiB, spilled <s> MiB; names <q> asked, <o> answered (<when>)` | child: third budget line (`start`, `first refusal`, `failed`, `end`; −1 = not readable) |
| `libSceNet <function> (<NID>): this loader's, names go to the title` | child: each libSceNet NID's first resolution |
| `heap headroom 64 MiB` / `from the environment` | child: ntdll's heap headroom |
| `wine-ps5: helper process: direct memory refused, flexible memory instead (WINE_PS5_HELPER_FLEX_MIB <n> MiB)` | Wine: the fallback's first use |
| `wine-ps5: helper process: flexible fallback full, direct memory refused (WINE_PS5_HELPER_FLEX_MIB <n> MiB)` | Wine: the fallback's first refusal |
| `err:virtual:anon_mmap_tryfixed helper process: a search for <size> bytes: reservation refused at <address>, status <s>, errno <e>; the first 8 of this search are logged` | Wine 1231: a search's first refused address |
| `err:virtual:try_map_free_area helper process: the search for <size> bytes found room at <address> after <n> refused addresses (the first 8 logged)` | Wine 1231 |
| `wine-ps5: address space: … high area 1000000000 +64 GiB (asked 64 GiB, a helper process's) …` | Wine 1231: a helper's high area |

No new capability (29 as `.29`); app 1.2.3 works with `.30` as with `.29`.

## 3. Tests

- Fork host tests (clang-18 in the `ps5steam-runtime-wineps5:2` image, the pure ones also ASan/UBSan with clang on the Mac, and
  `test_pw_children_run` and `test_pw_wine_dmem` gcc with ASan/UBSan in the image): new `test_pw_children_log` (patterns,
  folding, 2500 + ring of 1500, end notes), `test_pw_children_rules` with `test_helper_memory` (high area, logged refusals,
  fallback — title and a process without a role unchanged), `test_pw_children_dmem` with `test_limit` (378 MiB + 6.25 MiB goes
  through), `test_pw_children_wire` with `test_resolve`, `test_pw_wine_dmem` with `test_fallback` (the fallback zeroed, counted,
  joined only with its own kind, freed), `test_pw_children_run` (two names through the title's resolver, names not in the log, a
  long output: `folded=297 tail=507 dropped=0`, `end=exit 0`), and in the Wine tree (after `upstream-patches/`) also
  `test_pw_wine_dmem_ps5` and `test_pw_wine_dmem_sections` — OK. `test_pw_children_log` added to the host tests of the title and
  Wine builds; the Wine build checks 1231's and the fallback's strings and the `__wine_ps5_fallback_stats` export in `ntdll.prx`.
- `virtual.o` with patch 1231 compiled with the PS5 compiler in a copy of the Wine volume without warnings (with
  `-Wdeclaration-after-statement`); `fork.py check --wine`: 99 patches, each applies (also after `upstream-patches/`).
- `tests/test_runtime30.py` (14 tests): lock, patch content (log, limit and fallback, the child with NIDs computed in Python,
  the title's resolver, Wine 1231), host tests under ASan/UBSan, docs, package.
- Results: all `tests/test_runtime*.py` — 595 OK (7 skipped; `test_runtime_build` moved to the current-or-previous pattern for the Wine series count); `tests.test_runtime_bump`, `tests.test_fork_tool`, `tests.test_runtime_deploy` — 59 OK; full `make test` not run.

## 4. Package

Builds: single run (no reproducibility comparison) — `wine-ps5`, `title`, `template-overlay` and `package` once each.

| File | SHA-256 | Notes |
| --- | --- | --- |
| `ps5steam-runtime-0.2.0-ps5steam.30.zip` | `5ab0bec6841b2cf32578f087ec9051afcf84020f7f687ade313a3679a2cd2033` | 374 209 497 B, 2474 files (+ patch 0100's source) |
| manifest `ps5steam-runtime.json` | `1128644ed79a705a867c85f67ed2f13983dae7e081e5edf662b00bde16af6ddb` | 493 282 B, 29 capabilities (as `.29`) |
| `package.json` | `cac240b6b669952fb9e02799cba49b6d1b203270a37f2746a988413088fd950b` | 21 123 B |
| `eboot.bin` tytułu | `ca31374db0ef08ad4f991bbe8c5d4687866755f807bc8c5335a4f2f3e0c82a5f` | 317 279 B, fork 0001–0100, build id `c2a3e8bfa9693c873468c7663555628d26af1d54` |
| `pw_child.elf` | `4e345cfe7b61ae8779c48e9f7a97c901695f79886994b78f164d7fb6696914d7` | 205 656 B (`.29`: 187 728 B, `66f0456b…`); pinned as `fork.child_loader_sha256` |
| `ntdll.prx` | `e68f91f9ad781d84c69ccb8da66917be66ad91206b4be74270996d8ee87134bd` | 876 114 B (`.29`: 873 602 B, `4403f05c…`); Wine 274 patches, series `b052a35a1d8aa8295640561df141a0e63ae18b1861d8038315cdb0b68dd3d9bd` |
| `ntdll.prx.elf` | `61e56878a4578c490b35162b0c930ff79748d3436b11ef407e5275fce8249263` | 1 002 772 B (`.29`: 1 002 588 B, `730f61ff…`); the other 156 Wine modules = `.29` |
| szablon `ps5steam-template-0.2.0-ps5steam.30.zip` | `3636f284a4487106a25b7f0861c09d97273be7680eb54145d33dcbeff80803c5` | 1932 files, as `.29` except the version |
| `template.json` | `bfbd08f75786fae824ac4dfaec13c9598886c2bcc43aac48c5f3ed6d35993981` | |
| lock copy `UPSTREAM-0.2.0-ps5steam.30.json` (= `UPSTREAM.json`) | `979763ec289359ed8bfe733a6f5dd4ae819294ba47d4d473be5e4d56496c010e` | 281 270 B, in `.toolchain/runtime/package/0.2.0-ps5steam.30/` |

`runtime_build.py verify` OK. Folder for a manual upload: `dist/console-upload-runtime30` (rename of the template folder `.29` → `.30` + 7 files: `eboot.bin`, `pw_child.elf`, `ntdll.prx`, `ntdll.prx.elf`, manifest, patch 0100's source, `template.json`; `upload.json` `b8d6365ea3ff287b74bb46f0f93030c8085e8bc4a9bf6e6cfc833b025db3382a`).

## 5. Console trial and rollback

1. Antstream Arcade with "Procesy pomocnicze" (`PW_CHILDREN=1`). In `session-N.log`, for every child, a line
   `PW_CHILDREN summary pid=… end=…` — it says how the program ended (`end=`, `last_at=`, `budget_end=1`); before it, when the
   output was long, `... past the first 2500 lines` and the last lines.
2. In the child: `wine-ps5: address space: … +64 GiB (asked 64 GiB, a helper process's)`, `heap headroom 64 MiB`,
   `memory budget: limit 1024 MiB …`; under heavy use `allocations past the slice` > 0 **without** a refusal at 378 MiB; at most 8
   `reservation refused` per search. `libSceNet sceNetInit (Nlev7Lg8k3A): this loader's, names go to the title` and
   `names <q> asked, <o> answered` in the end budget; `names=`/`names_failed=` in the title's summary.
3. To read when something fails: `Wine flexible fallback` > 0 (the application's pool refused too) and `flexible fallback full`;
   `end=signal 11` with `last_at` (the step); `end=unresolved-import` (another missing function — the line `unresolved import …
   was called`); a limit too small → `PW_CHILD_DMEM_LIMIT_MIB=2048` in the profile's environment.
4. Any game without "Procesy pomocnicze": start and play as with `.29` (no `PW_CHILDREN` lines).

**What remains (outside `.30`):** executable memory for PE code in an elfldr process (MihawkOS: JIT); the window between giving a
slice back and the child's allocation; thread stacks and the loader's libc heap still in flexible memory; names IPv4/IPv6 with one
address each (as the title's Winsock); whether CEF draws anything after these fixes — to be seen on the console.

Rollback to `.29` through the lock (app 1.2.3 works with `.29` — the same capability bits):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5steam.29/UPSTREAM-0.2.0-ps5steam.29.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.29/UPSTREAM-0.2.0-ps5steam.29.json
```
