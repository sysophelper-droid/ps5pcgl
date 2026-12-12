# Runtime `0.2.0-ps5steam.29` — direct memory for the helper processes (C39)

[Polska wersja](../RUNTIME_29.md)

Status: 2026-11-17 (**built, not deployed**). Previous: `0.2.0-ps5steam.28` ([RUNTIME_28.md](RUNTIME_28.md)). What changes:
**`pw_child.elf`** (the loader of programs a game starts), the title's **`eboot.bin`** (a direct-memory reserve with
`PW_CHILDREN=1`) and, among the Wine modules, only **`ntdll.prx`** with **`ntdll.prx.elf`** (Wine patch 1230; series of 273
patches). The other Wine modules, RADV, DXVK, VKD3D-Proton and the prefix template (except the version in `template.json`) are
byte for byte as in `.28`. **No new file** enters the package (except patch 0099's source).

| Patch | What |
| --- | --- |
| fork **0099** | the child takes its direct memory with `sceKernelAllocateDirectMemoryForApp` (the application's pool) within a cap from the title; with `PW_CHILDREN=1` the title holds a reserve (`PW_CHILDREN_DMEM_MIB`, default 1536 MiB) in slices and gives one back before every start; the child's `memory budget` lines and the title's `children direct reserve` lines |
| Wine **1230** (in fork 0099) | in a helper process `map_free_area` ends its search at once when memory is refused and after 1024 refused addresses; the title searches as before |

## 1. Why

Console trial 2026-11-17 (runtime `.28`, Antstream Arcade with "Procesy pomocnicze" = `PW_CHILDREN=1`; the CEF helper is a
32-bit program, WoW64). Child 1324: ntdll in user space (115 libkernel imports by candidate 0x1), Wine starts and connects to the
server, `wow64native.prx`, `win32u.prx`, `wowprospero.prx` in user space with status 0 and 0 unresolved. Then:

```
wine-ps5: direct memory 12288 MiB, largest free block 0 MiB (status 0x8002000c)
wine-ps5: direct memory allocate refused: address 0, 52428800 bytes, protection 0, status 0x80020023, largest free block 0 MiB (refusal 1)
err:virtual:try_map_free_area mmap() error Cannot allocate memory, range 100000000-103200000, unix_prot 0x3.
err:virtual:anon_mmap_tryfixed reservation refused for 1000240000-1003440000, which no mapping holds (query 0)
```

and about 3800 more `reservation refused` 0x10000 apart — the process lives on (`census running=2 processes=2`) doing nothing.
Children 1325–1327 end at once: the heap table (1.5 MiB) is refused (`heap stays in flexible memory`), then
`map_fixed_area out of memory for 7ffe0000-7ffe1000` and `virtual_alloc_first_teb wine: failed to map the shared user data:
c0000017`.

The title at the same time: `PW_WINE64 guard sample … direct_free_mib=11290` — **the title did not take the pool**. The cause:
`sceKernelAllocateMainDirectMemory` in a payload elfldr started draws on the system partition, which has next to no budget there
(status `0x80020023`, EAGAIN). The first child got a little from it (the heap table, the self-check page), the later ones nothing —
so the shared user data page at `0x7ffe0000` in children 1325–1327 is **the same cause** (a 16 KiB direct-memory commit refused), not
a separate bug. PS5_MihawkOS measured the same and takes a payload's memory with `sceKernelAllocateDirectMemoryForApp` from the
running application's pool (`ee6f530` `native/proton_payload_child.c`, `payload_allocate_direct`; "MainDirectMemory selects the
system partition in a budget-0 payload"). The idea is carried over, not the code.

The endless loop is a separate Wine matter: after memory is refused (ENOMEM) `try_map_free_area` returns NULL, but `map_free_area`
moves on to the next gap between views — into the 512 GiB area ntdll reserved itself at `0x1000000000`, where every reservation
attempt is refused ("which no mapping holds" is Wine's own reservation), and steps 64 KiB at a time through 512 GiB.

## 2. Behaviour

- **Rules** (`wine/ps5/children/pw_children_dmem.h`, pure, host test `test_pw_children_dmem`): `PW_CHILDREN_DMEM_MIB` — the
  reserve in MiB (digits only; unset or anything else = 1536; `0` = the title holds no reserve; other values clamped to
  256–4096); a slice = reserve / `PW_CHILDREN_MAX` (4 by default → 384 MiB) in whole 2 MiB pages, at least 64 MiB; the title holds
  as many slices as programs may still start; the child's books (cap, claim before the kernel call, settled after it, a release
  never below zero).
- **Title** (`native/pw_children_ps5.c`, **only with `PW_CHILDREN=1`**: the code runs in `pw_children_ps5_start`): at the start it
  takes the slices with `sceKernelAllocateDirectMemory` and never maps them; just before each program's start
  (`pw_children_ps5_spawn` — now the start function for ntdll and for the profile's helper, C39 P4) it gives one slice back to the
  pool; it takes back the slices of programs that ended at the next start and at the census, and right after a failed start.
  `native/pw_children_run.c` sends the slice as the hand-over (`HANDOVER`) frame's value — the child's cap in MiB.
- **Child** (`native/child/pw_child_dmem_ps5.c`, only in `pw_child.elf`): the modules the user-space loader maps get four libkernel
  functions from here instead of the kernel (by NID; `pw_prx_elf_ps5_set_override`, asked after the loader's own overrides):

  | Function (NID) | In the child |
  | --- | --- |
  | `sceKernelAllocateMainDirectMemory` (`B+vc2AO2Zrc`) | `sceKernelAllocateDirectMemoryForApp` over the whole pool within the cap; the plain call (system partition) only when ForApp refuses |
  | `sceKernelAvailableDirectMemorySize` (`C0f7TJcbfac`) | what is left of the cap as one block (ntdll's heap and its lines see the child's budget, not the empty partition) |
  | `sceKernelReleaseDirectMemory` (`MBuItvba6z8`) | the kernel, then the books |
  | `sceKernelMapDirectMemory` (`L-Q3LEjIbgA`) | the kernel; a mapping with GPU bits is refused (MihawkOS: a payload never maps that way — releasing wired GPU memory hangs the console) |

  `pw_child.c` reads the cap from the hand-over frame (0 from an older title = the default 384 MiB), sets
  `WINE_PS5_HEAP_HEADROOM_MB=0` unless the game's environment has the variable (the cap bounds the heap, and a payload has no
  flexible memory to spill to), and prints the budget lines. With `PW_CHILD_KERNEL_LOADER=1` (the kernel's loader) the overrides do
  not apply — as in `.28`.
- **Wine 1230** (`dlls/ntdll/unix/virtual.c`, rule `pw_children_free_area_stop` in `pw_children_rules.h`): in a helper process
  (`WINE_PS5_SERVER_FD` set) `map_free_area` ends its search at once when memory was refused (another address has no more memory)
  and after 1024 refused addresses in one search; `map_view` returns `STATUS_NO_MEMORY`, the program sees a failed allocation and the
  process ends with an error instead of hanging. The title and a process with no role: the rule answers 0 — the search as before.

**Guarantee for normal games (without "Procesy pomocnicze"):** `pw_children_ps5_start` does not run, so the title takes no reserve,
does not replace the start function and sends no frames; the change in `pw_children_run.c` concerns only the frame to a child;
Wine 1230 answers "go on searching" for the title (host test for the roles `OFF` and `TITLE` at every refusal count and with memory
refused) and all new Wine code sits under `#ifdef __PROSPERO__`. A game with "Procesy pomocnicze" has 1536 MiB (default) less in
the pool until programs start.

| Line | Meaning |
| --- | --- |
| `PW_WINE64 children direct reserve <r> MiB: <k> slices of <s> MiB, held <h>, per program <s> MiB, status 0x<x>` | title: the reserve at the start (`status` = the kernel's last refusal, 0 = none) |
| `PW_WINE64 children direct reserve gave <s> MiB to a start (started\|failed): held <h> of <k>, given <g>, taken back <t>` | a slice given back before a start |
| `PW_WINE64 children direct reserve <why>: held <h> of <k> slices of <s> MiB, running <n>, status 0x<x>` | slices taken back (`before a start`, `after a failed start`, the census reason) or a take refused |
| `memory budget: flexible <x> MiB free, direct reserve <y> MiB, used <z> MiB, refusals <n> (<when>)` | child: `start`, `first refusal`, `failed`, `end` (flexible −1 = not readable) |
| `memory budget: peak <p> MiB, <a> allocations, <r> releases, <c> over the cap, <g> GPU mappings refused (<when>)` | child: second line |
| `heap headroom 0 MiB` / `from the environment` | child: ntdll's heap headroom |
| `err:virtual:map_free_area helper process: the search for <size> bytes ends after <n> refused addresses[, memory refused]` | Wine 1230: the search ends in a helper process |

No new capability (29 as in `.28`); app 1.2.3 works with `.29` as with `.28`.

## 3. Tests

- Fork host tests (clang-18 in the `ps5steam-runtime-wineps5:2` image and gcc with ASan/UBSan): the new `test_pw_children_dmem`
  (reserve from the variable, slices, target, cap from the frame, claim/settle/release), `test_pw_children_rules` with
  `test_free_area` (the title and a process with no role never stop; a helper stops after refused memory and after 1024 refusals),
  `test_pw_children_run` (the hand-over frame carries 384), `test_pw_children_budget`, `test_pw_prx_elf` — OK.
  `test_pw_children_dmem` is added to the host tests of the title and Wine builds (`docker/runtime/build-title.sh`,
  `build-wine-ps5.sh`); the Wine build checks patch 1230's string in `ntdll.prx`.
- `virtual.o` with patch 1230 compiled by the PS5 compiler in a copy of the Wine volume without warnings; `fork.py check --wine`: 98
  patches, each applies (also after `upstream-patches/`).
- `tests/test_runtime29.py` (14 tests): lock (version, `.28` rollback pins, own pins, Wine series 273 with `.28` under
  `previous`, the old `ntdll.prx`/`ntdll.prx.elf` pins), patch content (files, rules, NIDs computed in Python, the child's
  overrides, the title's reserve, Wine 1230 with code only under `__PROSPERO__`, message), the fork's host tests with ASan/UBSan by
  clang on the Mac, docs, package (lock copy, `pw_child.elf`, `ntdll.prx` with the 1230 string).
- Results: all `tests/test_runtime*.py` — 581 OK (7 skipped; the older `test_runtime24`–`27` and `test_runtime_build` moved to the current-or-previous pattern for the Wine series); `tests.test_runtime_bump`, `tests.test_fork_tool`,
  `tests.test_runtime_deploy` — 59 OK; full `make test` not run.

## 4. Package

Builds: single run (no reproducibility comparison) — `wine-ps5`, `title`, `template-overlay` and `package` once each.

| File | SHA-256 | Notes |
| --- | --- | --- |
| `ps5steam-runtime-0.2.0-ps5steam.29.zip` | `9e93e8749906c388f4a1f3e3100025c275d7019245f0b1c99dcc3b71c390c509` | 374 166 489 B, 2473 files (+ patch 0099's source) |
| manifest `ps5steam-runtime.json` | `e636e2bad46f5162799242a9a6e05f1d9febe9a6b91a5fc6e877c5ca2d8b62b6` | 492 921 B, 29 capabilities (as `.28`) |
| `package.json` | `9ce4262977e024988f8d8f23fefbd01a6cfedb79cdf191b41451941237c61dec` | 21 123 B |
| `eboot.bin` (title) | `468c7da1ca5dee8b465ef67ac318278fdb0f93cd67715a7ff11cab8dfaefd685` | 310 991 B, fork 0001–0099, build id `71c5ce94888d09616b077281347f6647d811e00d` |
| `pw_child.elf` | `66f0456bf1a232bd8c6ec6178713fd375cb97d1269447988edac9f71fef805c9` | 187 728 B (`.28`: 186 584 B, `d462c342…`); pinned as `fork.child_loader_sha256` |
| `ntdll.prx` | `4403f05c44b8a8ddcdeeea3e28d391e3bc9fe8b3ef8d7d238f0f5a2994896e5a` | 873 602 B (`.28`: 873 042 B, `42d5b2dd…`); Wine 273 patches, series `2321a1741c0252f86ec0bc4f6ca0363b573c7c390271d20a8dc3a98553697121` |
| `ntdll.prx.elf` | `730f61ff6eaec1bf02986f3234e16b465f0bd2f1eac8d707908ed44b6eaaef93` | 1 002 588 B (`.28`: 1 002 572 B, `ac0257b7…`); the other 156 Wine modules = `.28` |
| template `ps5steam-template-0.2.0-ps5steam.29.zip` | `b70086ba39d2ba1a970ccb984eacc4daa4d6d01000d4d4b5a5f0c42e34c7d2a3` | 1932 files, as `.28` except the version |
| `template.json` | `b278459d3f57ad45cf9298304fcad08d68749e7c052777f03e3f7faa7db27ca4` | |
| lock copy `UPSTREAM-0.2.0-ps5steam.29.json` (= `UPSTREAM.json`) | `1722bd812d3f273bafbdafd71d4df24acf4121491d85919512803c3ced91d601` | 278 523 B, in `.toolchain/runtime/package/0.2.0-ps5steam.29/` |

`runtime_build.py verify` OK. Folder for a manual upload: `dist/console-upload-runtime29` (rename of the template folder `.28` → `.29` + 7 files: `eboot.bin`, `pw_child.elf`, `ntdll.prx`, `ntdll.prx.elf`, the manifest, patch 0099's source, `template.json`; `upload.json` `9d8be05db139bfc21f8161189e973ea20bff5c2748c771574c7ae141a85ebcae`).

## 5. Console trial and rollback

1. Antstream Arcade with "Procesy pomocnicze" (`PW_CHILDREN=1`): in `session-N.log` the title's line `children direct reserve 1536
   MiB: 4 slices of 384 MiB, held 4` (status 0), and `gave 384 MiB to a start` at every start. In the child `memory budget: … direct
   reserve 384 MiB, used 0 MiB, refusals 0 (start)` and `heap headroom 0 MiB`; then `wine-ps5: heap in direct memory`, **no**
   `direct memory allocate refused … 0x80020023` and no run of `reservation refused`. Later children (1325+) without
   `out of memory for 7ffe0000`.
2. To read when something fails: `memory budget … (first refusal)` (how much was `used` at the refusal; `over the cap` > 0 = the cap is
   too small → try `PW_CHILDREN_DMEM_MIB=3072` in the profile's environment), `GPU mappings refused` > 0, `direct reserve … status
   0x…` in the title (the kernel refused the reserve), `helper process: the search … ends` (the process ended for want of memory
   instead of hanging).
3. Any game without "Procesy pomocnicze": start and play as in `.28` (no `children direct reserve` line).

**What remains (outside `.29`):** executable memory for PE code in an elfldr process (MihawkOS gives ntdll its own `mmap`/`mprotect`
through JIT); between a slice given back and the child's allocation the game may take that memory (a short window, not closed); the
payload's flexible memory (thread stacks, the loader's libc heap) stays outside the reserve; a program with a fixed base of
`0x400000` in the child.

Rollback to `.28` through the lock (app 1.2.3 works with `.28` — the same capability bits):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5steam.28/UPSTREAM-0.2.0-ps5steam.28.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.28/UPSTREAM-0.2.0-ps5steam.28.json
```
