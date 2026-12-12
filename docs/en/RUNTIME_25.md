# Runtime `0.2.0-ps5steam.25` — diagnostics of the helper-process loader (C39)

[Polska wersja](../RUNTIME_25.md)

State: 2026-11-17 (**built, not deployed**). Before: `0.2.0-ps5steam.24` ([RUNTIME_24.md](RUNTIME_24.md)). **Only the title
(`eboot.bin`) and `pw_child.elf`** change — a diagnostic patch on the title side. The Wine modules (series of 272 patches), RADV,
DXVK, VKD3D-Proton and the prefix template (apart from the version in `template.json`) are byte for byte `.24`'s.

| Patch | What |
| --- | --- |
| fork **0095** | `pw_child.elf`: numbered checkpoints `at <n>: …` on the way to Wine (with the steps of `pw_wine_start_load` through the new, optional `PwWineStartOps.progress`) and one line for a fatal signal before Wine has handlers of its own; the title writes its `PW_CHILDREN …` lines and the child's forwarded lines into the session log too |

## 1. Why

Console run 2026-11-17 (app 1.2.2, runtime `.24`, Antstream Arcade with "Procesy pomocnicze" = `PW_CHILDREN=1`, elfldr on port
9021; the title's ps5log through `dev.conf`):

```
PW_CHILDREN ready loader_bytes=113472 max_running=4 supervisor=1
PW_CHILDREN hand-over sockets in folder 4 of 4
PW_CHILD 864: pw_child e82c52d8: pid 864 starts (game's)
PW_CHILDREN ended pid=864 program=e82c52d8 class=cef how=output-closed after_s=0 lines=1 dropped=0 alive=1
PW_CHILDREN start failed program=e82c52d8 class=cef step=ready errno=54 pid=864
```

Three identical attempts, about 0.7 s each. elfldr, the send, `accept`, `HELLO`, `HANDOVER` and `HELD` work; then `pw_child.elf`
ends without a word: none of its later lines (`ntdll.prx did not load…`, `ntdll load status=…`, `failed at …`) arrive, so a
signal ends the process somewhere between `HELD` and the end of `pw_wine_start_load()` (the environment loop, `setenv`,
`sceKernelLoadStartModule` of `ntdll.prx`, its `module_start`, the symbol lookups). The title's `PW_CHILDREN …` lines went to
ps5log only, not to `/data/prospero-win/logs/session-N.log` (which had only Wine's "did not start as a process of its own
(errno 54)").

The child's start path shows no single concrete cause that could be fixed safely without evidence (candidates: loading
`ntdll.prx` from the title's sandbox path in a process elfldr started, ntdll's `module_start` needing state only the title has,
the kernel killing the process); hence **diagnostics only** — the next run names the step.

## 2. Behaviour

Nothing changes in what the loader or the title does. New lines (numbers and fixed text only — never paths, names or environment
values), in the log as `PW_CHILD <pid>: pw_child <hash>: …`:

| Line | Meaning |
| --- | --- |
| `at 1: fault report <n>, standard input <0\|1>` | signal handling installed (`13` = six signals on an alternate stack); `/dev/null` as input |
| `at 2: held, <n> environment entries` | after `HELD` and closing the hand-over socket |
| `at 3: environment set, <k> of <n>` | the environment Wine gave is set |
| `at 4: server socket variables set` | `WINESERVERSOCKET`, `WINE_PS5_SERVER_FD`, `WINE_PS5_HEADLESS`, `PW_CHILD` |
| `at 5: ntdll next, prefix <0\|1>` | right before `pw_wine_start_load` |
| `at 1NN: ntdll step <s> (<v>)` / `… done, <result>` | inside `pw_wine_start_load`: before (`NN` = 2·s) and after (2·s+1) a step: 1 `sceKernelLoadStartModule` (result = handle), 2 `sceKernelGetModuleInfo`, 3 descriptor (before: segment count), 4 `__wine_main` found, 5 ntdll's `module_start` (result), 6 `pw_wine_dl_adopt` |
| `at 6: ntdll again after libc.prx (result <r>)` | the second try after the title's `libc.prx` |
| `at 7` … `at 11` | ntdll loaded (segments, `module_start` result), hook lookups, hooks set, Wine's environment, Wine's thread started (`READY` next) |
| `fault signal=<n> addr=0x… pc=0x… at=<n> ntdll_segment=<i> offset=0x…` | a fatal signal (SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGSYS) before Wine's handlers; `module=none` when `pc` is outside ntdll's segments (or they are not known yet); then `_exit(128+signal)` |

The last `at …` line before the end names the step. With `SIGKILL` (it cannot be caught) there is no `fault` line — then the
last `at` line alone is the answer. The signal handling lasts until Wine installs its own (in `__wine_main`).

Title: the lines of `pw_children_ps5.c` (`PW_CHILDREN …`, `PW_CHILD <pid>: …`, the `PW_WINE64 children census …`) go through
`pw_diagnostics_log` like `wine64_main.c`'s, so they are in `session-N.log` without `dev.conf` (and on ps5log as before).

Switch: `PW_CHILDREN=1` (off by default); without it nothing changes. No new capability (29 as in `.24`); app 1.2.2 works with
`.25` as with `.24`.

## 3. Tests

- Fork host tests (in the title build, clang-18): the new `test_pw_children_fault` (segment and offset, `module=none`, the widest
  line, a short buffer) and the extended `test_pw_wine_start` (`progress` steps with their values, the stop on a failure) — both
  added to the test loop of `docker/runtime/build-title.sh`; the rest of the loop unchanged, all OK.
- `python3 scripts/fork.py check --wine`: 94 patches, each applies (also after `upstream-patches/`).
- `tests/test_runtime25.py` (14 tests): lock (version, `.24`'s pins for the way back, the new `child_loader_sha256`, patch 0095
  without capability, series order, Wine unchanged), patch content (author, files, checkpoints 1–11 without `%s`, signal handling
  with `write(2)` only, `progress`, lines into the session), the title build script, docs, package.
- Results: all `tests/test_runtime*.py` — 525 OK (8 skipped); `tests.test_runtime_bump`, `tests.test_fork_tool`,
  `tests.test_runtime_deploy` — 59 OK; full `make test` not run.

## 4. Package

| File | SHA-256 | Notes |
| --- | --- | --- |
| `ps5steam-runtime-0.2.0-ps5steam.25.zip` | `6dff9a2288a920b2c1768ad57d9e5a43a294bd519fd7fdd45a39840f1790fe0c` | 373 684 754 B, 2468 files (+ patch 0095's source); two runs identical |
| manifest `ps5steam-runtime.json` | `dd2ba5a34054a432df24b2d9701af8ec8ed71f9ec3aee5d33035d0a902dea9b6` | 491 160 B, 29 capabilities (as `.24`) |
| `package.json` | `7d6378af5ee1e8870227652dc0ac01fedc3044f96627bd9c1120863858281c26` | 21 004 B |
| title `eboot.bin` | `28b4ba290c57a6fbc6969d5965710fdeb3d11a86a21e3e563a0a2cd1868baeae` | 308 495 B, fork 0001–0095, build id `c4adb07eed69719b01bb58ae2fd3b114239eed07`; two builds identical |
| `pw_child.elf` | `3d8b3db81846d32930453f895378171d591cc1a7698248393bf36a855062d674` | 146 592 B (`.24`: 113 472 B, `63e3f2eda8850a403e0693cf030d64023353ff0f6d0af52313dac9b8e1d47d6b`); two builds identical; pinned as `fork.child_loader_sha256` |
| template `ps5steam-template-0.2.0-ps5steam.25.zip` | `7327c153cd63c7648b8ef45834be1df3cdc1d5b6153f5a0f3125740ca5f366e9` | 136 971 101 B, 1932 files, as `.24` apart from the version; two runs identical |
| `template.json` | `0eb0d7dd018f67c9d56985082e8bc2ca97c52490babbc76aac3bbc6543625070` | 335 128 B |
| lock copy `UPSTREAM-0.2.0-ps5steam.25.json` (= `UPSTREAM.json`) | `e84272a090290195f992a077fcfc73830b93a9a87760edf962914246ba310d42` | 269 686 B, in `.toolchain/runtime/package/0.2.0-ps5steam.25/` |

`wine-ps5` was not built (Wine unchanged: series of 272 patches `75af2dae516ed71491bf2fe3d8006966d7bb25a68b6fb3d02155665b9af7cd80`,
`ntdll.prx` `42d5b2ddf30801affbae15ee5ab16f11269baeecf125d36099e54d9d0513ced8` as in `.24`). `runtime_build.py verify` OK. Folder
for a manual upload: `dist/console-upload-runtime25` (rename of the template folder `.24` → `.25` + 5 files: `eboot.bin`, patch
0095's source, `pw_child.elf`, manifest, `template.json`; `upload.json`
`f0bd12506e4d7427e49441fbd773e44e8b36f766cc5c67e78a327f94a7964d30`).

## 5. Console test

1. Antstream Arcade with "Procesy pomocnicze" on (`PW_CHILDREN=1`), elfldr on 9021 (no `dev.conf`): `session-N.log` now has the
   `PW_CHILDREN …` and `PW_CHILD <pid>: pw_child <hash>: at <n>: …` lines. The last `at …` line (and a `fault …` line, if any)
   names the step where the child dies; with `ntdll_segment=<i> offset=0x…` the offset can be looked up in `ntdll.shared.elf`
   (as `0x26027` was for `.24`).
2. Any game without "Procesy pomocnicze": starts and plays as in `.24`.

Rollback to `.24` through the lock (app 1.2.2 works with `.24` — the same capability bits):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5steam.24/UPSTREAM-0.2.0-ps5steam.24.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.24/UPSTREAM-0.2.0-ps5steam.24.json
```
