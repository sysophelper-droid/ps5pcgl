# Runtime `0.2.0-ps5steam.24` — wineboot at a game's start with `PW_CHILDREN=1` is refused again

[Polska wersja](../RUNTIME_24.md)

State: 2026-11-17 (**built, not deployed**). Before: `0.2.0-ps5steam.23` ([RUNTIME_23.md](RUNTIME_23.md)). **Only `ntdll.prx`**
(Wine) changes, and the title by its fork patch count — every other Wine module, RADV, DXVK, VKD3D-Proton, `pw_child.elf` and
the prefix template (apart from the version in `template.json`) are byte for byte `.23`'s.

| Patch | What |
| --- | --- |
| fork **0094** — Wine **1163** | `ps5_spawn_class()` (Wine 1160) returns "not allowed" while `peb->ProcessParameters` is NULL — the start of `wineboot.exe --init` during the process's setup is refused as in `.22` and in `.23` without the switch |

## 1. Why

Console trial 2026-11-17 (app 1.2.2, runtime `.23`, Antstream Arcade with "Procesy pomocnicze" = `PW_CHILDREN=1`): the title
died at startup with `PW_WINE64 fault signal=0xb addr=0x68 … ntdll_segment=0 offset=0x26027`. In `.23`'s `ntdll.shared.elf`
offset 0x26027 is `NtCreateUserProcess+0x1317`: `mov rax,[peb]; mov rax,[rax+0x20]; mov rdi,[rax+0x68]` =
`peb->ProcessParameters->ImagePathName.Buffer` with `ProcessParameters` NULL.

A process's first `NtCreateUserProcess` is ntdll's own: `run_wineboot()` (`wineboot.exe --init`) from `build_initial_params()`,
before the PEB has its process parameters. Patch 1160 (fork 0089) read the running program's path from them in
`ps5_spawn_class()` (to tell a Chromium sub-process of the same executable). Without `PW_CHILDREN` the function returns earlier,
so only games with the switch died. Before 1160 that start was simply refused (log `err:environ:run_wineboot failed to start
wineboot c00000bb`) and the game ran on.

## 2. Behaviour

- Wine 1163: in `ps5_spawn_class()` after the early return without the switch, **before** anything is allocated or read:
  `if (!peb->ProcessParameters) return PW_CHILDREN_CLASS_NONE;`. The start of wineboot during the setup gets
  `STATUS_NOT_SUPPORTED` as without the switch (`c00000bb` in the log), and the game starts on.
- Programs a game starts later (the PEB has its parameters by then) are classified as in `.23` — the allow-list is unchanged.
- The other reads of `peb->ProcessParameters` on this path were checked: `ps5_spawn_process()` (1160) and patches 1161–1162 do
  not read it; the launcher's game hand-off (1069/1072) reads it only for a GUI program, and wineboot is a console program
  (`-mconsole`). Upstream Wine checks `peb->ProcessParameters` the same way in `spawn_process` and `fork_and_exec`.
- Switch: `PW_CHILDREN=1` (off by default); without it nothing changes. No new log lines.
- No new capability (29 as in `.23`) and no app change: app 1.2.2 works with `.24` as with `.23`.

## 3. Tests

- Compile of `dlls/ntdll/unix/process.o` in a private copy of the Wine volume (`ps5steam-runtime-wineps5-patched` → copy, PS5
  clang): OK, one `-Wswitch` warning (`PW_TITLE_MENU_PROCESS_INFO`) — the same without the patch, no new warnings.
- `python3 scripts/fork.py check --wine`: 93 patches, every one applies (also after `upstream-patches/`).
- No fork host test: the guard lives inside Wine's `NtCreateUserProcess` path, not in a pure `wine/ps5/` header.
- `tests/test_runtime24.py`: the lock (version, `.23`'s pins for the way back, patch 0094 with its digest, no capability, series
  order, Wine series 272, only `ntdll.prx` changes), the patch's content (author, its only file, **1163 adds the NULL guard** after
  the return without the switch and before the allocation, added lines only; 1160 reads `peb->ProcessParameters` — from the fork
  tree), the message (the console evidence), the docs, the package.

## 4. Package

| File | SHA-256 | Notes |
| --- | --- | --- |
| `ps5steam-runtime-0.2.0-ps5steam.24.zip` | `59f8c50d75aea6e9c6bee90f873a90fc619554ff905b1eb64f1dce26b13ede03` | 373,670,046 B, 2467 files; two runs identical |
| manifest `ps5steam-runtime.json` | `a76a1af6360d58cb8c8c35c3623157fc57d115c4258b184e5f44dfaf1b591d3c` | 29 capabilities (as `.23`) |
| `package.json` | `0d861f405ff5d97bd62cc679d08bfc361b2e92b188a913a480c57063264e7e4f` | |
| title `eboot.bin` | `8f4d5c23cc830afce594d88f4b6230cce36f675875a1da0a46c319f061bac13b` | fork 0001–0094, build id `a8d3624ee6d89393554f72e81babce9a4add10c6`; two builds identical |
| `pw_child.elf` | `63e3f2eda8850a403e0693cf030d64023353ff0f6d0af52313dac9b8e1d47d6b` | as `.23` |
| `ntdll.prx` (`x86_64-unix`) | `42d5b2ddf30801affbae15ee5ab16f11269baeecf125d36099e54d9d0513ced8` | 873,042 B; `.23`: `b2860244d7c9ff67222405c724d4e9fa239134fb2da35adc57ffc05adf10459b` |
| template `ps5steam-template-0.2.0-ps5steam.24.zip` | `2601d4f6bd1b9bfeb3d7fbf3c5383eef2946ca5f51c4b6e6de14d332e8a156f3` | 1932 files, as `.23` apart from the version; two runs identical |
| lock copy `UPSTREAM-0.2.0-ps5steam.24.json` | `b5088ebead5875b3d7288a4c3762d2453c2804e936a1f9169b9fc800ea9e35e2` | in `.toolchain/runtime/package/0.2.0-ps5steam.24/` |

`wine-ps5`: Wine series **272** patches, SHA-256 `75af2dae516ed71491bf2fe3d8006966d7bb25a68b6fb3d02155665b9af7cd80`; two builds
with identical `SHA256SUMS` (`1afe90ea9d125c1f634ace31ce506959a80a5fd24e2b1e3a3586305d0a67d8b3`); against `.23` **only**
`prx/ntdll.prx` differs. `runtime_build.py verify` OK. Folder for a manual upload: `dist/console-upload-runtime24` (5 files:
manifest, `eboot.bin`, patch 0094's source, `ntdll.prx`, `template.json`).

## 5. Console trial

1. Antstream Arcade with "Procesy pomocnicze" on (`PW_CHILDREN=1`): the title starts (no `PW_WINE64 fault … offset=0x26027`),
   the session log has `run_wineboot failed to start wineboot c00000bb` as in `.22`, then `wine-ps5: program … runs as process N`
   lines for the Chromium sub-processes.
2. Any game without "Procesy pomocnicze" (e.g. the last one played): starts and plays as in `.23`.

Rollback to `.23` through the lock (app 1.2.2 works with `.23` — the same capability bits):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5steam.23/UPSTREAM-0.2.0-ps5steam.23.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.23/UPSTREAM-0.2.0-ps5steam.23.json
```
