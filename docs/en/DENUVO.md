# Denuvo: direct system calls and CPU cores (1.4.5, runtime 0.2.0-ps5pcgl.39)

[Polska wersja](../DENUVO.md)

Two options of a game in "Game profile → Runtime options", both off by default:

- **"Denuvo: direct system calls"** (Off / On): for games with Denuvo Anti-Tamper that close on the PS5 right after they start
  (CE-108255-1). Needs **kstuff-ng with Syscall User Dispatch (SUD)** loaded in place of the usual kstuff.
- **"CPU cores"** (Auto / 4 / 6 / 8): how many processors the game sees.

Console acceptance: `DENUVO_VERIFICATION.md` (not published). Storage in the profile: [GAME_PROFILES.md](GAME_PROFILES.md).

## 1. Why games with Denuvo close

Denuvo does not call part of what it needs through `ntdll.dll`'s exports. It reads the NT system call number out of ntdll's
code (`mov r10,rcx; mov eax,N; …`) and runs its own `syscall` instruction from its own section (usually RWX, unnamed). On
Windows that is an ordinary NT system call. Wine on Linux catches it with the kernel's Syscall User Dispatch: a `syscall`
outside Wine's code becomes SIGSYS and Wine runs the NT function. The PS5 kernel (FreeBSD/Prospero) has no such mechanism
and refuses every `syscall` outside `libkernel`, so the title ends with CE-108255-1. That matches the DEATHLOOP report
(issue #4, Epic): the crash comes right after the game turns its own `.rdata` section read-only, when Denuvo finishes unpacking
and makes its first direct call. Playden documents the same code for Maneater without SUD. A console trial confirmed
it: with SUD the game works (§6).

## 2. kstuff-ng with SUD

The kernel call `kekcall #8` of [kstuff-ng PR #9](https://github.com/EchoStretch/kstuff-ng/pull/9) (not merged; users load a
test build in place of the usual kstuff):

| Item | Meaning |
| --- | --- |
| call | `getppid` through `libkernel`'s `syscall` instruction, `rax = 39 \| 8 << 32` |
| `rdi` | mode: 0 OFF, 1 ON, 2 QUERY |
| `rsi`, `rdx` | the allowed range (`libkernel`'s code) |
| `r8` | the thread's selector byte: 0 lets calls through, 1 redirects them |
| `r9` | the handler's address in the process |
| QUERY answer | 0 or 1 from kstuff-ng with SUD; a kernel without it runs a plain `getppid` and returns the parent's pid |

After the first ON, kstuff moves the whole process to its own system call table, where every non-NULL entry below 0x200
goes through kstuff. So every call of the process, the game's and Wine's, gets slower. Playden measured Cyberpunk 2077 at
9 fps with SUD and 35 fps without, and since 2.6.2-test2 PC5 turns SUD on only for the game that asks. NULL entries of the PS5
table are not redirected (ENOSYS). PC5 found eight such numbers on FW 13.60 that Wine's NT functions sat on.

## 3. How it works here

| Part | What it does |
| --- | --- |
| app | option on → `[debug] env PW_SUD=1`; a game that detection (`PE_HINT_DENUVO`) refused as Denuvo starts — only with runtime `0.2.0-ps5pcgl.39` or later (by version, the capability word is full) and only when the final `[debug] env` really holds `PW_SUD=1` (not the profile's own `PW_SUD=0`, not when no line was free); the row's note says plainly that without kstuff-ng with SUD the game closes after it starts |
| Wine 1290 (fork 0122) | with `PW_SUD=1`, once per process after the signal frame check, a probe: QUERY answers 0/1 other than the parent's pid, and only after that an unknown mode fails with EINVAL — the reply pattern of the inspected kstuff-ng build (`c1dc126`), as there is no SUD version or capability query; only then every Windows thread registers (ON) with `libkernel`'s range, the `syscall_dispatch` selector and a handler that enters Wine's system call dispatcher (with `RESTORE_FLAGS_INSTRUMENTATION` while an instrumentation callback is set, as on Linux) |
| Wine 1291 | eight NT functions moved off the PS5 table's NULL entries (0x0d, 0x11, 0x43, 0x48, 0x8b, 0x9d, 0xbb, 0xe4) to neighbouring numbers |
| Wine 1292 | `PW_CPU_CORES=4\|6\|8` lowers the processor count like `WINE_CPU_TOPOLOGY` (Wine 1034); independent of `PW_SUD` ("CPU cores" works without the Denuvo option and without kstuff-ng) |
| `pw_sud.h` | pure rules: the kekcall, the query verdict, `libkernel`'s code range, a number's route, the NULL entries, the core values (test `test_pw_sud`) |

A number is routed exactly as every call the game makes through Wine: table `(eax >> 12) & 3`, entry `eax & 0xfff` below
`ServiceLimit`, any other number returns `STATUS_INVALID_SYSTEM_SERVICE`. The numbers are Wine's, the ones Denuvo read from our
`ntdll`, so no table of a particular Windows build is needed.

**Safety (fail closed).** Without the option nothing calls kstuff. With the option but no kstuff-ng with SUD (another kstuff,
an unexpected answer, a helper process, an unproven `libkernel` `syscall` instruction, no code range) Wine turns nothing on
and the game starts as on `.39` without the option. A refusal of the **first** thread that kstuff-ng returns before it
switches the process (EINVAL, EPERM, EOPNOTSUPP, ENOMEM) turns SUD off as well (reason 5). Once the process is switched (the
system call table and origin rule stay until it exits), a thread that cannot register never enters game code: Wine ends the
process with exit code 93 and a constant line, and the game details show "Last session: closed — kstuff-ng refused a game
thread direct system calls" (`session_reason` `sud-refused`). Wine threads without a TEB run no game code.

**Exit without a window for native calls.** kstuff-ng clears every slot of the process in its hook of the `exit` (and
`execve`) system call, before the kernel stops the other threads. So **every** exit of a switched process
(`exit_process`, `abort_process`) first marks the calling thread as exiting and waits (5 s at most) until every registered
thread has reached its exit (`pthread_exit_wrapper` → `ps5_sud_thread_gone`) or entered a process exit itself (two threads
ending the process together never wait for each other), and if one does not, ends the process with SIGKILL (without the `exit`
system call kstuff-ng keeps the slots, and the kernel stops the other threads at their next kernel entry; the log line may
then be lost). The refused thread writes its line with one non-blocking `send` to fd 2, starts a watchdog with its own
deadline (the server request may block; no watchdog: SIGKILL at once), has the server end
every other thread (`NtTerminateProcess( 0 )`; a thread handles the termination signal before another game instruction) and
ends the process the ordinary way, `exit_process`: the title's exit handler writes the session log and returns to the
launcher. The app treats a session with the refusal line as a crash, never as clean (`runtime_launch.c`), and shows
`sud-refused` — only for exactly Wine's record (`REC … WINESERVER wine-ps5: sud: a thread could not be registered (errno N),
the game is closed (exit code 93)`, the whole line); a game's output (`STDOUT`) or the text inside a line never counts.

**Flags and signals in the trampoline.** kstuff-ng's IRET leaves the game's TF set, and its ABI cannot clear it. The frame
keeps the game's flags for the return (with TF, the return goes through `CONTEXT_CONTROL`, as on Linux); `cld` always runs
before the dispatcher, and the trampoline touches no stack. The game's step traps after the trampoline's first instruction:
`trap_handler` takes exactly that trap (RIP = `ps5_sud_handler_step`, TF live and in the game's saved flags, `si_code`
`TRAP_TRACE`) and only clears TF; any other SIGTRAP goes on as before. On FreeBSD `TRAP_TRACE` also covers other debug events, but none can coincide here:
user mode cannot read DR6 on the PS5, and no hardware breakpoint or watchpoint is ever armed for the process (no ptrace;
Wine 1108: a game's debug registers are only cached). From the trampoline until the common dispatcher
prologue switches stacks (`sud_entry`, labels in the prologue, no instruction changed), SIGUSR1 (suspension,
GetThreadContext) and SIGQUIT rewind the thread to its `syscall` instruction with the game's registers (from kstuff-ng's
context, the live registers, or the frame for those the prologue reuses), with RCX = the return address and R11 = the game's
flags, so the context is coherent and the resumed call goes through SUD again (the NT service has not run yet); the full-width RAX comes from `frame->rax`, which the trampoline stores. When a signal
returns into Windows code other than what it interrupted (`setup_raise_exception`: the exception dispatcher or the
instrumentation callback), the selector becomes 1 and a begun entry is abandoned. Otherwise signal
handlers never change the selector: Wine's Unix code on the PS5 runs no `syscall` instruction outside `libkernel`, so the
selector keeps the interrupted code's value through any nesting; only the dispatcher (entry 0, return 1), the trampoline (0)
and the rewind (1) change it.

Session log (`session-N.log`, constant texts, no paths or names):

| Line | Meaning |
| --- | --- |
| `wine-ps5: sud: asked, kstuff-ng with SUD answered the probe; libkernel code 0x… bytes` | the probe passed (not readiness) |
| `wine-ps5: sud: asked, off (reason N): the game runs without direct system calls` | 1 helper process, 2 no `libkernel` `syscall` instruction, 3 no code range, 4 no kstuff-ng with SUD, 5 first thread refused before the process was switched |
| `wine-ps5: sud: on, the game's direct system calls go to Wine` | the first registered thread: SUD works |
| `wine-ps5: sud: a thread could not be registered (errno E), the game is closed (exit code 93)` | process switched, thread refused: the game is closed |
| `wine-ps5: sud: registered threads still running after N ms, the process is killed` | rare: SIGKILL instead of the ordinary exit |
| `wine-ps5: PW_CPU_CORES=N: C of T processors` | "CPU cores" |

App diagnostics: `runtime.stage 897` bits 512 (`PW_SUD=1`), 1024 (`PW_CPU_CORES`), 2048 (no free `[debug] env` line).

## 4. Limits

- Steam: Denuvo with online activation (Planet Coaster) needs a Steam ownership token, which the offline `gbe_fork` emulation
  cannot give. Expected: the game gets further than before and stops at activation. Epic (DEATHLOOP) gets its token from the
  Epic launch.
- Denuvo **Anti-Cheat** (a Windows kernel driver) will never work.
- The list of NULL entries comes from PC5's trials on FW 13.60; other NT numbers that hit NULL entries get ENOSYS.
- Wine 1291 changes the numbers of eight NT functions for every game (also without the option). A program that calls through
  `ntdll` sees no difference; code with hard-coded `.39` numbers would reach another service. An old `ntdll.dll`/`wow64.dll`
  next to the new dispatcher is not possible: `ntdll` (64- and 32-bit) always loads from the runtime's library folder
  (`load_ntdll`, `load_wow64_ntdll` → `find_builtin_dll`), and the files in `system32`/`syswow64` of the template, the base
  layer and a game's prefix are Wine builtins or placeholders, for which the loader takes the runtime's copy anyway
  (`load_builtin`).
- Accepted (user decision): 1291 moves eight rare services onto empty entries of the PS5 table in exchange for the ones
  Denuvo needs (e.g. `NtFlushBuffersFile` now has 0x48, also `NtFindAtom`, `NtOpenTimer`, `NtReplyPort`, `NtAcceptConnectPort`,
  `NtCommitTransaction`, `NtCreateSymbolicLinkObject`, `NtMapUserPhysicalPagesScatter`), so a direct call of them under SUD
  gets ENOSYS (a call through `ntdll` works).
- kstuff-ng has no versioned SUD query. The gate is the reply pattern of the inspected build (`c1dc126`). A query that would
  replace it must be read-only and return: the ABI version, the size and layout of `struct kstuff_sud_context`, the range of
  hooked numbers (today 0–0x1ff) and the empty-entry policy, firmware support (today EOPNOTSUPP only at ON), the number of free
  thread slots (today 128), and the behaviour at `exit`/`execve` (slot clearing).
- The option is **experimental**. Known limits: the `_exit(127)` emergency paths of Wine's signal setup do not wait for
  threads (they happen before any registration); after SIGKILL the refusal line may not reach the log (then a plain crash);
  kstuff-ng's reply pattern does not confirm the context layout or the range of hooked numbers. Also: an exception a
  debugger handles (`restore_context`) returns with the interrupted code's selector; `_exit(127)` while a new worker thread
  starts (FS/GS setup failure) does not wait for the other threads; the step-trap predicate is not checked on the console (a
  coincident hardware event is assumed impossible); the title's stderr forwarding thread may not deliver the refusal line
  before the log closes.
- 32-bit games: SUD covers 64-bit code only.
- "CPU cores" changes what the game sees (the processor count and affinity masks), not which cores the title's threads run on.

## 5. Sources

- kstuff-ng PR #9 (youss17x, `include/kstuff_sud.h`, `src/uelf/sud.c`), state `c1dc126`.
- PC5 (bornaradusin/PC5 `1c8b40c`, GPL-3.0): fork 0190/0202 (Wine 1058/1069), 0196/0207/0210/0219 (Wine 1064/1072/1075/1083),
  release notes 2.6.2-test…test8 ("Direct system calls" and "CPU cores" options).
- Playden (`COMPATIBILITY.md`: Maneater, Hi-Fi RUSH, Mad Max and others with SUD; `src/runtime/game_settings.cpp`: "DRM system calls").

## 6. DEATHLOOP (since app 1.5.1 and runtime 0.2.0-ps5pcgl.46)

Checked on the console on 2026-12-29, Epic version, firmware 13.60. Measurements: [RUNTIME_46.md](RUNTIME_46.md).

1. Load kstuff-ng with SUD in place of the usual kstuff.
2. Turn on "Denuvo: direct system calls" in the game profile.
3. On runtime `.46` also turn on "Thread scheduling". From `.47` it is on for this game by default. Without it the game can hang
   on a black screen before the menu.

**Correction (2026-12-30).** We used to warn about the klogsrv payload, because the game froze with it in four trials out of four.
Later it froze at the same place without it, and no longer with thread scheduling. Klogsrv was most likely not the cause.
We have not tried it together with thread scheduling, so if the game does not start, try without it.

The runtime picks the other settings itself: a separate graphics driver, a video memory limit (6144 MB in `.46`, 4096 MB from `.47`)
and faster loading. On `.46` memory can run out when moving to another level, `.47` uses clearly less ([RUNTIME_47.md](RUNTIME_47.md)).
A value of your own in the game profile wins.

Marvel's Midnight Suns still does not start, with SUD either.
