# Runtime `0.2.0-ps5pcgl.42` — BeamNG.drive renderer candidate

[Polska wersja](../RUNTIME_42.md)

**Do not launch BeamNG.drive.** After an earlier trial the console shut down or restarted after returning to the launcher.
The cause remains unknown. [Issue #8](https://github.com/sysophelper-droid/ps5pcgl/issues/8) remains open.
These are proposed source changes. There is no new pin, runtime build or PS5 trial.

## Findings from the 2026-12-19 trial

On app 1.4.7 with [runtime .41](RUNTIME_41.md), the handoff from the root launcher to the engine saved its arguments
as player settings. The game waited for CrashRpt before its first frame. Manually skipping CrashRpt brought up
D3D12, but the menu stayed black. Four CEF processes started with full reservations. A request for a second renderer
exceeded the four-process limit (`refusal=1`, 98 files, no file refusal).
About 10 seconds later the first renderer exited with code `0x80000003`. The refusal and exception were separate events.
The renderer fault site is unknown. An earlier game-process exception in .40 at offset
`0x8e0ffec` followed a GPU process error. The .41 watchdog closed the game after progress stopped.

## App change and hypothesis

The rule for `BeamNG.drive.x64.exe` beside `crashrpt.dll` adds a missing `-nocrashreport` even after handoff.
Explicit `-crashreport` opts out. Existing arguments stay intact. The rule also works without helpers.

Only in the engine profile with `PW_CHILDREN=1` and `PW_CEF_BUDGET=1`, once the title confirms its filter, the CEF
proxy asks Chromium to share a process within each site (`--process-per-site`) and disables
`SpareRendererForSitePerProcess`. The aim is to avoid an extra launch when all four slots are in use.
Whether the second request was for a spare or its refusal triggered the exception is unknown.
The proxy retains `--renderer-process-limit=1`. Lower player limits, memory and file thresholds and .41 supervision stay in place.

In the .40 trial without helpers, proxy code 02 indicates Chromium 138 or newer according to `cef_rule.h`.
The exact version is unknown. Starting at that threshold, only in the browser process of the above profile, the proxy adds
[`--disable-site-isolation-trials`](https://www.chromium.org/Home/chromium-security/site-isolation/)
and merges [`SitePerProcess`](https://github.com/chromium/chromium/blob/main/chrome/common/chrome_features.cc)
into `--disable-features`, preserving existing entries and the 1023 UTF-16 unit limit. Code 09 indicates insufficient space.
A cross-site frame can require another process even with same-site sharing.
This experiment weakens isolation between sites in the game and still cannot guarantee one renderer, particularly with DevTools.

## Patch 0133 and diagnostics

The title sets `PS5PCGL_CEF_DIAG=1` after attaching the stderr filter (`diagnostics=1`). Only the renderer gets
`--enable-logging=stderr`, `--log-severity=error` and `--log-file=NUL`. The shared stderr filter keeps
`wine-ps5:` records (including SUD and address space status) and `err:` with an optional thread ID.
It masks sensitive arguments and preserves the `WINESERVER` tag required by the SUD refusal classifier.
Unhandled exception summaries retain the fault type and recognized code without addresses or paths.

Only codes from Chromium messages reach the session. `role=0 id=0` denotes the shared game and browser channel.
A positive `id` is the helper launch sequence number. The breakpoint marker identifies a renderer even with `id=0`.
Each reader allows 8 errors, 8 fatal errors, 4 breakpoints and one occurrence of each proxy code.
The session allows 64 such records across all readers and renderer restarts. At shutdown `suppressed=N`
counts recognized events dropped by the limits. Wine records do not consume this budget.

- For role 4, `flags` describes the arguments before the proxy callback. Bits 1, 2, 4 and 8 correspond to
  `--no-sandbox`, `--disable-gpu`, `--disable-gpu-compositing` and `--log-severity=disable`. On refusal compare `running` and `max`.
- `chromium=1/2` means ERROR/FATAL. `line` gives the source line number or 0 if unavailable.
  `reason=1…7` classifies message keywords as out of memory, GPU process, sandbox, shared memory,
  Mojo/IPC, CHECK or NOTREACHED. 0 means no match.
- Proxy code 11 confirms bounded mode. 12 indicates a renderer exception observer was installed, 13 that installation failed.
  The proxy saves module bases and `SizeOfImage` at registration. The observer compares ranges without the
  loader lock, fetches the current stderr handle and returns `EXCEPTION_CONTINUE_SEARCH`.
  For `break=1` (`0x80000003`), `module=1…5` identifies the real CEF library, ntdll, kernelbase,
  helper executable and kernel32 respectively. `rva` is the offset from the image base. `module=0` omits the offset.
- `census=0` with `reason=1/2/3` indicates waiting for the server, missing function or version below 2.
  `census=1` with `reason=0` confirms available data. On .41 the server reported ready about 52 ms after the first sample
  and later returned process data. Missing data does not advance the extra stall timer.

## Acceptance after separate approval

Check the engine handoff, a single `-nocrashreport`, the first frame and menu input.
Compare role 4 starts and refusals, reservation status and the order of Chromium, exception and exit codes.
A missing code cannot rule out a failure before the proxy callback. Check `readers=0`, `left=0`, `stop_drops`,
`pending=0` and launcher stability after return. Another game with helpers should emit no `PW_CEF`.
