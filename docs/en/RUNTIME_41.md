# Runtime `0.2.0-ps5pcgl.41` — BeamNG.drive candidate

[Polska wersja](../RUNTIME_41.md)

**Do not launch the game.** A previous trial ended in a console shutdown or restart after the launcher returned.
The cause is unknown. [Issue #8](https://github.com/sysophelper-droid/ps5pcgl/issues/8) describes earlier trials.
These are source changes for app 1.4.7 and runtime .41. They have not been tested on PS5.

## Launch conditions

The rule requires `BeamNG.drive.x64.exe` and an adjacent `crashrpt.dll`. **It also runs with helper processes
disabled.** It appends `-nocrashreport` once so the engine skips the CrashSender wait, unless the player set
custom arguments or supplied `-crashreport`. The defaults `PW_PS5_HIGH_RESERVE_SHIFT=1` and `PW_PS5_VIRTUAL_LIMIT=1`
use Wine 1266 and 1260. Without relocation the 32 GiB reservation failed with `0xc0000018`.
Profile values take precedence. The rule leaves the graphics API unchanged.

When CEF is detected and the player enables helper processes (`PW_CHILDREN=1`), the app adds
`PW_CEF_BUDGET=1`. Launch stops if there is no slot for this setting. Setting it to 0 disables the CEF rule. Trials need a clean profile without experimental settings.
Proxy code 11 requests one Chromium renderer (`--renderer-process-limit=1`). Chromium may still request another
process. The limit alone does not establish that MainGEUI works.

## Patches and diagnostics

- **0130 / Wine 1283**. The host checks the engine name and both switches. It sets `WINE_PS5_CACHED_FILES=16`
  and `WINE_PS5_PARK_FILES=24` before Wine starts. It allows up to four helpers even with a leftover
  `PW_CHILDREN_MAX=5`. A lower cap stays in effect. Helpers default to 192 GiB of virtual address space to fit
  a contiguous 64 GiB span. An explicit `PW_CHILD_HIGH_RESERVE_GB` wins. Global limits and admission thresholds stay unchanged.
- **0131** adds counters by process role, renderer monitoring and helper shutdown before return.
  The host stops accepting starts, sends STOP, kills remaining helpers after 2 s and checks for survivors
  for up to 3 s. It also waits briefly for the readers to finish.
- **0132** keeps the profile timeout before the first game frame (180 s by default). GDI/VideoOut and Vulkan
  game frames count. The launcher loading animation is excluded. After the first frame, 90 s without both
  new frames and renderer activity in the Wine server triggers a close request (`stall=1`).
  If server data is unavailable, the host logs `census=0` once and skips this additional rule.
  The regular frame timeout still applies. `no_frame_s=0` disables both frame rules.

Sampling gaps over 5 s restart the clocks. After 120 s without title loop progress a separate thread asks
the loop to close (`stall=2`). It can take over only after another 10 s without a response (`stall=3`).
Resuming cancels stale requests. Only one thread performs the return. Other callers wait for completion
for up to 25 s. When the send lock is busy, the host retries STOP up to four times at 2 ms intervals.
`stop_drops` counts unsent commands. Forced termination remains available as a fallback.

`PW_CEF` records carry codes and counts. Roles 1–7 denote GPU, network, storage, renderer, metrics, another utility
and other processes, respectively. `id` is the start sequence. `reserve=1/0/-1` denotes a full area, a smaller area
or no report. `file_refusals` counts file budget refusals. `exit=1/2` gives the exit code, 3 a signal, 4 a startup failure, 5 a missing import, 0 no data.
Acceptance requires menu input response, `readers=0`, `left=0`, no pending flips and a stable launcher after return.
A complete log alone cannot rule out a restart. Roll back to app 1.4.6 and runtime [.40](RUNTIME_40.md) together.

## Package (2026-12-19, candidate, not released)

One run of each step (no reproducibility comparison): `wine-ps5`, `title`, `title --in-title`, `template-overlay`, `pin`, `package --in-title`, `publish` (local files). Wine series of 292 patches `bea6da9e…`; against `.40` only `ntdll.prx` (`e7fb9256…`, 898,898 B) and its `ntdll.prx.elf` changed.

| File | Size (B) | SHA-256 |
| --- | --- | --- |
| `eboot.bin` (title, 131 patches, `824e5fb3bbea`) | — | `897ebdf82eead4747750c4c76295ad0a1b90d1ff2c519152db33ccb46f213636` |
| `pw.bin` (host in the title) | 365167 | `b17de71901c0787ad4b67af2cbfd845e03ceaaa8a7e98d5d2b48d21d28774d8a` |
| `ps5pcgl-runtime-0.2.0-ps5pcgl.41.zip` (in-title package) | 374536607 | `b4e9dbc5e9b1cc6b7d27c0a977aba03d6874467308cd8908c21bd300e9694714` |
| `ps5pcgl-runtime-0.2.0-ps5pcgl.41.zip` (release) | 374346753 | `7d0aeca1fae6b1f3f9292ab893e9e4feb0a0b2931d0e22cae06fea8e7a4ea7aa` |
| `ps5pcgl-template-0.2.0-ps5pcgl.41.zip` (release) | 150526683 | `2d777b893ea83696b3e2523b0b56829a09c21b4e3cd45a8e614b27e601eb98d6` |
| `UPSTREAM-0.2.0-ps5pcgl.41.json` (lock copy for rollback) | 319023 | `aa611091c84823876266bc91ea572efe5564caf2a5944661e3b73855c251011a` |

Tests: `test_runtime*.py` 770, OK (11 skipped), `test_runtime_bump` 25 OK. App 1.4.7 GPU/RADV `7c8ffc051aea` pins `.41`. Console trials: `docs/APP_147_VERIFICATION.md`.
