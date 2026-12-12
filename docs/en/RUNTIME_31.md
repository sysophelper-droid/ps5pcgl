# Runtime `0.2.0-ps5steam.31` — helper processes end before the title, a section probe, census v2, arguments without text (C39)

[Polska wersja](../RUNTIME_31.md)

Status: 2026-11-18 (**built, not deployed**). Previous: `0.2.0-ps5steam.30` ([RUNTIME_30.md](RUNTIME_30.md)). What changes:
the title's **`eboot.bin`** (helper processes ended before the title leaves, the section probe, census v2 and `idle` lines,
secret argument values masked, the game's arguments as counts only), **`pw_child.elf`** (the probe's answer, a fourth
`memory budget` line) and, among the Wine modules, **`ntdll.prx`** with **`ntdll.prx.elf`** and **`wineserver.prx`** (Wine patch
1232; series of 275 patches). The other Wine modules, RADV, DXVK, VKD3D-Proton and the prefix template (except the version in
`template.json`) are byte for byte as in `.30`. **No new file** enters the package (except patch 0101's source).

| Patch | What |
| --- | --- |
| fork **0101** | all games: the argument line as counts only (`words=`, `dashed=`), the values of secret arguments (`-AUTH_PASSWORD=` etc.) in every forwarded Wine and child line as `***`; with `PW_CHILDREN=1`: every pid of a start kept until it is gone, on every way out of the title STOP, SIGKILL and a wait (at most 2 s + 3 s) — also for children whose output already ended; a `shm_open(SHM_ANON)` probe at the hand-over (frames `PROBE`/`PROBED`); the server's census v2 with `census2` and `idle` lines; a fourth `memory budget` line in the child |
| Wine **1232** (in fork 0101) | server: census v2 (section descriptors and views, failed descriptor sends, duplicated handles, inherited handles, a process table with the last request), `inherited` and `not sent` lines; ntdll in a helper process: counters of sections, maps and missing descriptors, a `no descriptor came` line, what native WoW64 readiness was made of; the title unchanged |

## 1. Why

Console trials 2026-11-17/18 (runtime `.30`, Antstream Arcade with "Procesy pomocnicze" = `PW_CHILDREN=1`):

- **Children outlived the title.** Children ended `PW_CHILDREN ended … how=output-closed … alive=1` — the output closed, the
  process still running — and the stop counted only programs with an open output and channel (`PW_CHILDREN stop running=1`, then
  `PW_CHILDREN stopped killed=0 left=1`). After sessions that ended `session_end reason=close-timeout` the console hung once at
  the next launcher start. PS5_MihawkOS describes a kernel panic (an FMEM leak) when a title ends while its helper processes
  still map its `SHM_ANON` sections (`docs/history/2026-10-07/docs/WINDOWS_PROCESSES.md`). Anonymous sections are the server's
  `shm_open(SHM_ANON)` objects (`server/mapping.c`), which a helper process receives through `SCM_RIGHTS` on its socket — so
  they are the title's objects.
- **The renderer process stalled.** The rendering helper never created a section and stopped sending requests to the server
  about 3.5 s after its start; `.30`'s census counted only live sections the helpers created (`sections=`), and `shm=-1` meant the
  title's sysctl failed (not "unavailable"). Native WoW64 in a helper refuses (`wow64native.dll did not start (c00000bb); using
  wowprospero.dll`) without saying why.
- **Arguments in the log.** The title logged the game's whole argument line (`PW_WINE64 arguments words=N line=…`); for an Epic
  game that is the one-time exchange code (`-AUTH_PASSWORD`), `-epicusername` and `-epicuserid`. The app removes such lines
  from the logs after the session (`src/game_launch.c`), but the log also goes live to the log host.

## 2. Behaviour

- **The game's arguments** (`native/wine64_main.c`, all games): `PW_WINE64 arguments words=<n> dashed=<n>` (the number of words
  and of words starting with `-`) and `PW_WINE64 arguments refused: bytes=<n>` — never the text. Every Wine output line the
  title logs (`WINE …`) and every line of a child's output (`PW_CHILD <pid>: …`) goes through `native/pw_log_redact.h` (pure,
  host test `test_pw_log_redact`): the value of an argument `-NAME=VALUE`, `--NAME=VALUE` or `/NAME=VALUE` (also `:`) whose
  name contains `password`, `token`, `secret`, `auth_login`, `epicusername`, `epicuserid`, `epicovt`, an exchange/auth code,
  `ticket`, `credential` or an API key becomes `***` (quoted: all of it). The name stays. Wine with the `+process` channel prints
  `trace:process:CreateProcessInternalW … cmdline …` lines — they are masked too (the channel is off by default). The title's
  and the child's other lines (`PW_CHILDREN …`, `PW_HELPER …`, `wine-ps5: program %08x …`) carry no argument or environment
  text — checked in the code.
- **Children end before the title** (`native/pw_children_run.c`, `PW_CHILDREN=1` only): every pid a start got (after `HELLO`) is
  kept until the supervisor (every second) sees it gone — a pid taken as dead is never signalled (another process may get the
  number). `pw_children_run_stop` on every way out of the title (Wine's exit `wine-exit`, `close-timeout`, the return to the
  app, the home screen, a restart, the end of `main` — `done`): refuses new starts (`PW_CHILDREN start refused …
  reason=title-ending`), sends STOP to every program with an open control channel, after `stop_ms` (2 s) SIGKILLs every pid of
  the run that still runs — also those whose output and channel already ended — and waits up to 3 s for them to go, then one
  line `PW_CHILDREN stop before exit: killed=<n> waited_ms=<n> left=<n> reason=<r>`. A second stop with nothing to do is
  silent. Whether a pid runs (`native/pw_children_ps5.c`): `kern.proc.pid` (a zombie — waiting for elfldr, mapping nothing — is
  "not running"; `kill(pid, 0)` answers 0 for a zombie) when the record has this SDK's size and pid, otherwise `kill(pid, 0)`.
  The crash path: the title's early fault handler (before Wine's handlers) SIGKILLs without waiting (`pw_children_run_kill_now`,
  `kill()` only); a game crash after Wine started ends through `exit()` → `leave_game` → the stop above.
- **The section probe** (`wine/ps5/children/pw_children_wire.h`: `PROBE` 13, `PROBED` 14): after `HELD` the title makes a
  64 KiB `shm_open(SHM_ANON)` + `ftruncate` object (as the server makes a section), writes a pattern into the first half, sends
  it as the frame's right and keeps its view and descriptor until the answer (a descriptor in flight is never left without a
  holder). The loader (`native/child/pw_child.c`, in its frame loop after `READY`) maps it `MAP_SHARED` RW, checks the pattern,
  writes the second half, unmaps, closes and answers (the map's `errno`, the read and write results); the title checks the
  second half through its own view. One line per program: `PW_CHILDREN shm probe pid=<p> map=<0|errno>
  read=<ok|bad|not-tried> write=<ok|bad|not-tried>`, without an answer `… map=- read=not-tried write=not-tried (no answer:
  control-closed|start-failed)`. It never ends a start.
- **Census v2** (Wine 1232, `wine/ps5/children/pw_children_budget.h`): the title sets `version=2` before the call; the server
  fills the v2 fields only then (an older title zeroes the structure and gets version 1 in its smaller structure). After each
  `children census` line: `PW_WINE64 children census2 why=<w> section_fds=<n> section_views=<n> fd_send_failed=<n>
  dup_handles=<n> inherited=<n> listed=<n>`; about every 2 s while programs run, and at each census: `PW_CHILDREN idle pid=<p>
  threads=<t> last_request_s=<s> requests=<n>` — once per program alive in the server, with threads, without a request for
  more than 5 s.
- **A helper's counters** (Wine 1232 in ntdll, `wine/ps5/pw_wine_dmem_ps5.c` `__wine_ps5_helper_note`, rules
  `PW_CHILDREN_HELPER_*` in `pw_children_rules.h`): anonymous `NtCreateSection` calls and refusals, sections mapped by
  `map_file_into_view` and refused `mmap`s (the first errno), descriptors that did not come after `get_handle_fd`
  (`err:server:server_get_unix_fd helper process: no descriptor came for handle <h> type <t>`, the first 8).
  `__wine_ps5_fallback_stats` gives 10 figures (was 4); the loader writes a fourth budget line.
- **Native WoW64 in a helper** (Wine 1232, `signal_x86_64.c`, diagnostics only): what the readiness was made of
  (`wine-ps5: helper process: native WoW64 caps <c>: libkernel syscall <0|1>, sysarch <0|1>, cs …, ds …, xstate features …,
  signal xstate size …`) and what `wow64native` read (`… wow64native asked for native caps (version 1): <c>, it needs 0x7`).
  No second line at a refusal = `wow64native` did not find ntdll's export.

**Guarantee for ordinary games (without "Procesy pomocnicze"):** apart from the argument line and the masked secret
argument values nothing changes. All the title's new code for children runs in `pw_children_run`/`pw_children_ps5`, which
`pw_children_ps5_start` does not start without `PW_CHILDREN=1` (`pw_children_ps5_stop`, `_idle`, `_kill_now` return at once
when nothing started). In Wine 1232: the server's rules ask whether a process has another native pid (only programs started
by patch 1160), ntdll's rules whether this process is a helper (`pw_children_helper_counts`: the title and a process without a
role count nothing; host test for every role); a title request costs one check of the `ps5_remote` field. Off the console:
everything under `__PROSPERO__`; `unifdef -U__PROSPERO__` of the ten Wine files before and after patch 1232 gives identical
`thread.c`, `thread.h`, `mapping.c`, `request.c`, `sync.c`, `signal_x86_64.c`, `unix_private.h`, and in `handle.c`, `virtual.c`,
`server.c` only an empty line and braces around the same statement differ (checked 2026-11-18).

| Line | Meaning |
| --- | --- |
| `PW_WINE64 arguments words=<n> dashed=<n>` | title, every game: the number of arguments (was: the whole line) |
| `PW_CHILDREN stop running=<n> alive=<n> reason=<r>` | title: the stop begins (running programs, live pids) |
| `PW_CHILDREN stop before exit: killed=<n> waited_ms=<n> left=<n> reason=<r>` | title: the stop before leaving ends (`left=0` — no helper survived) |
| `PW_CHILDREN start refused program=<hash> class=<c> reason=title-ending` | title: a start after the stop |
| `PW_CHILDREN shm probe pid=<p> map=<0\|errno> read=<ok\|bad\|not-tried> write=<ok\|bad\|not-tried>` | title: the section probe |
| `PW_WINE64 children census2 why=<w> section_fds=<n> section_views=<n> fd_send_failed=<n> dup_handles=<n> inherited=<n> listed=<n>` | title: census v2 |
| `PW_CHILDREN idle pid=<p> threads=<t> last_request_s=<s> requests=<n>` | title: a helper without requests for more than 5 s |
| `shm probe: map <e>, read <ok\|bad\|not-tried>, wrote <ok\|not-tried>` | child: its side of the probe |
| `memory budget: sections <n> asked, <n> refused; views <n> mapped, <n> refused (first errno <e>); descriptors <n> not received (<when>)` | child: the fourth budget line (−1 = ntdll without the counters) |
| `wine-ps5: program pid <p> inherited <m> handles` | server (Wine 1232): a helper's handles at its first thread |
| `wine-ps5: a descriptor for program pid <p> not sent: sendmsg <r>, errno <e> (<k> failed)` | server (Wine 1232): the first 8 |
| `err:server:server_get_unix_fd helper process: no descriptor came for handle <h> type <t>` | a helper's ntdll (Wine 1232): the first 8 |
| `wine-ps5: helper process: native WoW64 caps <c>: …` / `… wow64native asked for native caps …` | a helper's ntdll (Wine 1232) |

No new capability (29 as `.30`); app 1.2.6 works with `.31` as with `.30`.

## 3. Tests

- The fork's host tests (clang on the Mac with ASan/UBSan, clang-18 in the `ps5steam-runtime-wineps5:2` image,
  `test_pw_children_run` and `test_pw_log_redact` also gcc with ASan/UBSan in the image): the new `test_pw_log_redact` (Epic's
  arguments, a `+process` trace, quoted values, a short buffer, every byte at every position), `test_pw_children_run` (the probe
  both ways, masking in a child's output, the new `test_output_gone`: a program whose output closed while it runs, killed at the
  stop, `left=0`, no start after the stop, a second stop silent), `test_pw_children_wire` (`test_probe`: frames and pattern),
  `test_pw_children_budget` (`test_census_v2`: the v1 layout unchanged, the version on request, idle time, the server's table),
  `test_pw_children_rules` (`test_helper_counters`: only a helper counts) — OK; in the Wine build also `test_pw_wine_dmem` and
  the Wine tree's tests — OK. `test_pw_log_redact` added to the title build's host tests; the Wine build checks 1232's strings
  in `wineserver.prx` and `ntdll.prx`.
- Every `dlls/ntdll/unix/*.o` and `server/*.o` object with patch 1232 compiled with the PS5 compiler in a copy of the Wine volume
  with no new warnings (the first full `wine-ps5` build stopped at `uint64_t` in `unix_private.h` — the declaration became
  `unsigned int`, the second build passed; this was not a reproducibility comparison); `pw_wine_dmem_ps5.c` in the Wine context
  with `-Werror`; `wine64_main.c`, `pw_children_ps5.c`, `pw_children_run.c`, `pw_child.c` syntax-checked with the title's
  compiler before the build; `fork.py check --wine`: 100 patches, each applies (also after `upstream-patches/`).
- `tests/test_runtime31.py` (14 tests): lock, patch content (arguments, stop, probe, census v2, Wine 1232), host tests under
  ASan/UBSan, docs, package.
- Results: all `tests/test_runtime*.py` — 609 OK (7 skipped); `tests.test_runtime_bump`, `tests.test_fork_tool`, `tests.test_runtime_deploy` —
  59 OK; full `make test` not run.

## 4. Package

Builds: single run (no reproducibility comparison) — `wine-ps5`, `title`, `template-overlay` and `package` once each.

| File | SHA-256 | Notes |
| --- | --- | --- |
| `ps5steam-runtime-0.2.0-ps5steam.31.zip` | `b897fd76c08a1f11bd62a5b2f9ed822428a5b17f0d8b781077ceaec2e90adc9f` | 374 251 283 B, 2475 files (+ patch 0101's source) |
| manifest `ps5steam-runtime.json` | `b56665848aa1af6ed96ea68e54d5a344f73849ad3aa4e496af483f8e23fd6bef` | 493 643 B, 29 capabilities, as (`.30`) |
| `package.json` | `a50832fb8ceffdbea3e23ec1f8a298e668a16b89d64a8550551379f32bebfd2c` | 21 123 B |
| the title's `eboot.bin` | `7ba9b53fed85db4c21abf9637e9994996a6476f8d940b689a526eacaec3ab7e8` | 327 119 B, fork 0001–0101, build id `156515ddf26794f77977a75e526f9822f7d71bd1` |
| `pw_child.elf` | `72a781c3f985d5f8d21f420ab2a030bbaed2d95a939af3f2d9824a522e52b3e2` | 205 776 B (`.30`: 205 656 B, `4e345cfe…`); pinned as `fork.child_loader_sha256` |
| `ntdll.prx` | `1966f6214fa3ab907d218167e3dcdd34a1dde5c6f284bf643918e0731245abb3` | 877 426 B (`.30`: 876 114 B, `e68f91f9…`); Wine 275 patches, series `f9a1dd6e9b0b65adb77218c443a2c320c9b0065670b881840dbb721a63c7aac3` |
| `ntdll.prx.elf` | `3370250306a70a19ccf3970af582f5698aaa4f5f739ca0306a1057041e6ef945` | 1 002 868 B (`.30`: 1 002 772 B, `61e56878…`) |
| `wineserver.prx` | `aa27f657d870d49adfd30a04ab5b2b81d946cd3b74758f8bd0d6ffea5930c3d6` | 800 123 B (`.30`: 797 643 B, `c00638d8…`); the other 155 Wine modules = `.30` |
| template `ps5steam-template-0.2.0-ps5steam.31.zip` | `78f148d36cbb87d8025f14011f7c07f68bb2834c492ac431a1dfc440c321b7c9` | 1932 files, as `.30` except the version |
| `template.json` | `bfe38df16c6d99f4dcd865d9ab3e1ae0e0c9ded55a94ced0f70e22d9057d4d3c` | 335 128 B |
| lock copy `UPSTREAM-0.2.0-ps5steam.31.json` (= `UPSTREAM.json`) | `d0fc61d35e9eaf70f4aafcf5b6be3c09fc6cf4061728b23b0c086eac90778275` | 283 994 B, in `.toolchain/runtime/package/0.2.0-ps5steam.31/` |

`runtime_build.py verify` OK. Folder for a manual upload: `dist/console-upload-runtime31` (rename of the template folder `.30` → `.31` + 8 files: `eboot.bin`, `pw_child.elf`, `ntdll.prx`, `ntdll.prx.elf`, `wineserver.prx`, the manifest, patch 0101's source, `template.json`; `upload.json` `6d0d78c2fd8f48d0cd2adbc6d79921215eb6fe86f5b7f859e187f15d19be08a1`).

## 5. Console trial and rollback

1. Antstream Arcade with "Procesy pomocnicze" (`PW_CHILDREN=1`), a moment in the game, then close it (Options+Create, also up
   to `close-timeout`). In `session-N.log`:
   - for each child `PW_CHILDREN shm probe pid=… map=0 read=ok write=ok` — the helper can use the title's shared memory;
     `map=<errno>` or `read=bad` = the problem is with sections (compare with the child's `memory budget: sections … views …`);
   - `wine-ps5: program pid … inherited … handles` at each helper's start;
   - `PW_WINE64 children census2 …` about every 10 s (`section_fds`, `section_views` > 0 = helpers get sections),
     `fd_send_failed` > 0 and `a descriptor for program pid … not sent` lines = the server could not send a descriptor;
   - `PW_CHILDREN idle pid=… last_request_s=…` = a helper stopped talking to the server (`.30`'s renderer);
   - in the child the fourth line `memory budget: sections …` and possibly `no descriptor came`, `native WoW64 caps …`;
   - at the end `PW_CHILDREN stop before exit: killed=… waited_ms=… left=0` — **`left=0` is the condition**; `left>0` = a helper
     outlived the title: do not start the launcher again, report it.
2. After leaving the game the launcher starts normally (no hang, as there was after `close-timeout`); then a second Antstream session.
3. Any Epic game: the log has `PW_WINE64 arguments words=… dashed=…`, nowhere `-AUTH_PASSWORD=` with a value (at most `=***`).
4. Any game without "Procesy pomocnicze": starts and plays as in `.30` (no `PW_CHILDREN` lines).

**What remains (outside `.31`):** why the renderer stalls (after these lines); `wow64native` in a helper still refuses — `.31`
only says why; the title's crash path after Wine started depends on `exit()`; a pid the title may not ask about (`EPERM`) is not
counted in `left`; executable memory for PE code in an elfldr process.

Rollback to `.30` through the lock (app 1.2.6 works with `.30` — the same capability bits):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5steam.30/UPSTREAM-0.2.0-ps5steam.30.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.30/UPSTREAM-0.2.0-ps5steam.30.json
```
