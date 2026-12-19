# Runtime `0.2.0-ps5pcgl.42` — BeamNG.drive renderer candidate

[Polska wersja](../RUNTIME_42.md)

**Do not launch BeamNG.drive.** After an earlier trial the console shut down or restarted after returning to the launcher.
The cause remains unknown. [Issue #8](https://github.com/sysophelper-droid/ps5pcgl/issues/8) remains open.
Local test build 1.4.8 / `3477dd0bfe58` pins this runtime.

## Findings from the 2026-12-19 trial

On app 1.4.7 with [runtime .41](RUNTIME_41.md), the handoff from the root launcher to the engine saved its arguments
as player settings. The game waited for CrashRpt before its first frame. Manually skipping CrashRpt brought up
D3D12, but the menu stayed black. Four CEF processes started with full reservations. A request for a second renderer
exceeded the four-process limit (`refusal=1`, 98 files, no file refusal).
About 10 seconds later the first renderer exited with code `0x80000003`. The refusal and exception were separate events.
The renderer fault site is unknown. An earlier game-process exception in .40 at offset
`0x8e0ffec` followed a GPU process error. On .41, `beamng.log` confirms that the engine started shutting down
after losing the `MainGEUI` renderer (23.93 s). The later `NOTREACHED` in `browser_context_impl.cc` (line 145)
and the game process exception at `0x174697e` occurred during shutdown. The watchdog ended the stalled session.

## App change and hypothesis

The rule for `BeamNG.drive.x64.exe` beside `crashrpt.dll` adds a missing `-nocrashreport` even after handoff.
Explicit `-crashreport` opts out. Existing arguments stay intact. The rule also works without helpers.

Only in the engine profile with `PW_CHILDREN=1` and `PW_CEF_BUDGET=1`, once the title confirms its filter, the CEF
proxy asks Chromium to share a process within each site (`--process-per-site`) and disables
`SpareRendererForSitePerProcess`. The aim is to avoid an extra launch when all four slots are in use.
Whether the second request was for a spare or its refusal triggered the exception is unknown.
The proxy retains `--renderer-process-limit=1`. Lower player limits, memory and file thresholds and .41 supervision stay in place.

In the .40 trial without helpers, proxy code 02 indicates Chromium 138 or newer according to `cef_rule.h`.
The original CEF library on the USB drive reports `150.0.20.0` in its version resource.
From version 138, only in the browser process of the above profile, the proxy adds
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

## Local package (2026-12-19)

Each build step ran once without a repeatability check. Both hosts use 132 patches.
The file manifests differ from .41 only in `pw.bin` and the addition of patch 0133.
The capabilities, child loader, Wine modules and prefix contents are unchanged.
GPU/RADV app 1.4.8 has build ID `3477dd0bfe58`. The release archives were generated locally.

| File | Size (B) | SHA-256 |
| --- | --- | --- |
| `eboot.bin (212e6901ad36)` | 367951 | `62a3d648b05ea9a41aa7e92337c88075b93d8208d26abfa1c050d8c6cf513a66` |
| `pw.bin` | 369071 | `b3eeb18ef1a98574df199161bf77d4155a6cfc55293b300a0f1f1e940c5adfcf` |
| `ps5pcgl-runtime.json (in-title)` | 504830 | `013e55f5c7d89fed25bc2a9a57455b788608d45f36fe383fd9d036d9e4af4cfc` |
| `package.json` | 21304 | `5bf8ba3659906474b902df5e8437fc98d60b0c327436ddf64482ee51ea3309ba` |
| `ps5pcgl-runtime-0.2.0-ps5pcgl.42.zip (in-title)` | 374547790 | `41bb4d98c9d23c62251dfefb0bd4ee8b0fa1304dff2eaf5f0388489383a12323` |
| `ps5pcgl-runtime-0.2.0-ps5pcgl.42.zip (release)` | 374355817 | `bd66f40d46ffd4dd409d86d3da15255749b209ef9bcf4da4d447ff573251e80f` |
| `ps5pcgl-template-0.2.0-ps5pcgl.42.zip` | 150526684 | `70bcd6513f5ec3ddae822cf378946dcf88b98e7a5dea8703f4dab521f9d50def` |
| `UPSTREAM-0.2.0-ps5pcgl.42.json` | 320318 | `aecde277a6d57dcb9ccc05b54acf60e07504e4ada9dbdafe1c7b79ef75a071ea` |

## Acceptance after separate approval

Check the engine handoff, a single `-nocrashreport`, the first frame and menu input.
Compare role 4 starts and refusals, reservation status and the order of Chromium, exception and exit codes.
A missing code cannot rule out a failure before the proxy callback. Check `readers=0`, `left=0`, `stop_drops`,
`pending=0` and launcher stability after return. Another game with helpers should emit no `PW_CEF`.

## PS5 trial on 2026-12-19

Runtime tests ran 774 cases with 11 skipped and no failures. The 225 launcher, proxy, PE helper and update tests passed.
A focused rerun covering CEF 150, the package and the version bump passed 57 tests. The upload transferred 1431.1 MB
and verified 22 executable files. Both the installed app and host matched their local SHA-256 digests.

The USB game launched directly via `Bin64/BeamNG.drive.x64.exe` with D3D12 and helpers enabled.
The saved arguments already included `-nocrashreport`. The generated profile contained it once.
This run did not exercise the handoff. The host reported `diagnostics=1` and `census=1 reason=0 version=2`.
All four helpers got full reservations. The renderer started with `flags=15`. Chromium requested another renderer
while `running=4 max=4` (98 files, no file refusal). The first renderer exited with `0x80000003` after about 13 s.
Neither proxy code 12 nor 13 nor a renderer breakpoint was recorded. The game's log reports loss of
`MainGEUI` after 27.62 s. The browser error on line 145 followed the loss of the renderer.

The menu was unusable. The host reported `vk_shown=33` before renderer exit and 36 during shutdown. The game returned via `wine-exit` with
`readers=0 killed=0 left=0 stop_drops=1`, `suppressed=4` and `status=0 pending=0`. The player confirmed
that the launcher responded after returning. These results do not establish that the refusal caused the exception.

### Second trial and rollback

Local app build `973f83a5aade` requested `--single-process` in the CEF 150 browser for the bounded BeamNG profile.
Proxy code 01 confirms the request. The GPU, network, storage and renderer helpers still launched.
Both runs refused a second renderer at four running helpers. The table measures elapsed time from the first
renderer start in each runtime log. The game has its own clock.

| Build | Second renderer refused | First renderer exited | Browser error, line 145 | Last `vk_shown` |
| --- | --- | --- | --- | --- |
| `3477dd0bfe58` | 0.727 s | 12.902 s | 14.552 s | 36 |
| `973f83a5aade` | 2.825 s | 16.770 s | 18.538 s | 35 |

The game reported loss of `MainGEUI` after 28.28 s. The renderer exited with `0x80000003` again.
The host returned via `wine-exit` with `readers=0 killed=0 left=0 stop_drops=1` and `status=0 pending=0`.
The experimental change was removed. All ten app files for build `3477dd0bfe58`, the shared .42 host
and the generated USB proxy matched their saved copies after rollback. Neither run located the renderer exception.
The next diagnostic should distinguish a missing environment flag from an unrecognized process type before relying
on renderer callback logging. Keep the four-helper limit.

## CEF 150.0.20 diagnostics and address space

Build `16f56deb4ea0` checks the process type before entering `cef_execute_process` and registers the
observer before Chromium calls back. The last live sample (record 1724) came after the fourth helper started and
the second renderer was refused. The console stopped responding and required a restart. The recovered file ends at
record 1628. Neither source establishes the cause of the console failure. The [public symbols](https://cef-builds.spotifycdn.com/index.html)
for this version have a different PDB GUID from the library on USB. They cannot reliably identify the exception site.

Each process emits `pcgl-cef150=role:stage:hex` at most once per stage. Roles 0–3 denote browser, renderer, another
helper or unknown. Stage 1 reports the host's stderr capability. In stage 2, bits 1, 2, 4 and 8 denote the capability,
a renderer callback, an empty callback type and availability of `has_switch`. Bits 16, 32 and 64 show which switches
CEF sees after the callback (`process-per-site`, `renderer-process-limit`, `in-process-gpu`). Stage 3 confirms the observer
(bit 1) and the CEF image range (bit 2). From `417d4fd8a01b`, stage 4 reports the bit width of the maximum application
address from `GetSystemInfo`. No argument or path is copied into these records.

[Chromium 150.0.7871.253](https://raw.githubusercontent.com/chromium/chromium/150.0.7871.253/DEPS) pins V8
`b1524991`. Its [Windows limit](https://raw.githubusercontent.com/v8/v8/b1524991aafc35dffd7787041401d8d1a7ce23d7/src/base/sys-info.cc) is the highest user address plus one.
[Initialization](https://raw.githubusercontent.com/v8/v8/b1524991aafc35dffd7787041401d8d1a7ce23d7/src/sandbox/sandbox.cc) rounds the software limit up to a power of two and takes
the lower of this and the hardware limit. The result must strictly exceed the [x64 sandbox size](https://raw.githubusercontent.com/v8/v8/b1524991aafc35dffd7787041401d8d1a7ce23d7/include/v8-internal.h)
of 1 TiB. Wine patch 1260 with `PW_PS5_VIRTUAL_LIMIT=1` reports `0xfc00000000` (1008 GiB).
That rounds to exactly 1 TiB and fails this check. A local replay using the fork's reporting function reproduced
the conflict. This explains a startup failure without proving the exact breakpoint location in the custom library.

For the BeamNG x64 engine with CEF 150 and helpers, the launcher now leaves Wine's 47-bit default in place.
It preserves `PW_PS5_HIGH_RESERVE_SHIFT=1`, explicit player choices, the four-helper cap and physical memory limits.
On PS5 the renderer reported `1:4:2f` (47 bits) and `1:3:03`. It exited with code 0 instead of `0x80000003`.
The engine had already reported `OnRenderProcessTerminated 4` for `MainGEUI`. In [this CEF revision](https://raw.githubusercontent.com/chromiumembedded/cef/a832838/include/internal/cef_types.h)
4 means `TS_LAUNCH_FAILED`. The host refused a second renderer at `running=4 max=4` with 97 files.
The later browser error at line 145 occurred during shutdown. The launcher responded after returning.

## Main menu and remaining memory issue on PS5

**1.4.8 GPU/RADV `344f287038f6` / .42, 2026-12-19, local test only.** The player confirmed that
the menu was visible and responded to the controller. The game was BeamNG.drive 0.41.0.0 build 332972
from USB, running `Bin64/BeamNG.drive.x64.exe` with D3D12 and helpers. Driving was not tested.
Earlier tests required a console restart. The memory issue below still makes general use unsafe.

The earlier proxy recognized `--type=renderer` in Windows arguments but missed the corresponding CEF
callback string. This build checks for byte strings in CEF 150 before interpreting the program or process type
as UTF-16. CEF allows [different string representations](https://raw.githubusercontent.com/chromiumembedded/cef/a832838/include/internal/cef_string.h).
Stage 5 bit 1 denotes byte strings, bit 2 an eight-unit type. The browser reported `0:5:01`, both renderers
reported `1:5:03`. The proxy now uses byte strings for the browser service switches in this case
and leaves existing feature lists intact. The launch recipe also requests `--in-process-gpu` and
`--enable-features=NetworkServiceInProcess2` at engine startup, respecting player arguments.
These two changes were tested together.

| Session event | Result |
| --- | --- |
| Helper startup | Storage, two renderers, then metrics. No separate GPU or network helper. Four starts, zero refusals. Metrics exited with code 1. |
| MainGEUI | The local UI cache loaded at 39.41 s. The game reported the main menu at 57.21 s and UI ready at 57.34 s. No `OnRenderProcessTerminated` during startup. |
| Memory pressure | Flexible memory fell from 385 MiB to 29 MiB at the warning, then to 0 MiB while 5774 MiB of direct memory remained. Wine reported 48 failed mappings and shared memory error 12. |
| Shutdown | The overlay requested exit. Renderer 3 then exited with [Chromium out-of-memory code](https://raw.githubusercontent.com/chromium/chromium/150.0.7871.253/base/allocator/partition_allocator/src/partition_alloc/oom.h) `0xe0000008`. The host returned via `close-timeout`, `readers=0 killed=0 left=0 stop_drops=2`, `status=0 pending=0`. |

The late allocation failures are distinct from the earlier renderer startup failures. The samples do not establish which
allocations account for the entire drop. The next measurement should track live shared views and their sizes over time.
Cumulative view counts alone cannot establish a leak. The console restart has no confirmed cause.

## Rollback to 1.4.7 / .41

Close the game and app, then restore the .41 host together with the app from `dist/known-good/7c8ffc051aea/package/`.
Update the local deployment record to match. Both versions use the same capabilities, but the app
selects a specific runtime folder and both versions share the host.

```sh
lock=.toolchain/runtime/package/0.2.0-ps5pcgl.41-in-title/UPSTREAM-0.2.0-ps5pcgl.41.json
/usr/bin/python3 scripts/runtime_deploy.py --host "$PS5_HOST" --in-title --dry-run --lock "$lock"
/usr/bin/python3 scripts/runtime_deploy.py --host "$PS5_HOST" --in-title --lock "$lock"
```
