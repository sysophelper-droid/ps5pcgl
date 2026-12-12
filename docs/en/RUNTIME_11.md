# Runtime `0.2.0-ps5steam.11` — a "the game shows nothing" overlay, a thread dump and occlusion queries (Beyond: Two Souls)

[Polska wersja](../RUNTIME_11.md)

Status: 2026-11-01, **built and checked on the host, not deployed**. The console runs `0.2.0-ps5steam.10`
([RUNTIME_10.md](RUNTIME_10.md)). The app ↔ runtime contract is **unchanged**: there is no new manifest capability, the
app writes nothing new, and the new log lines only add to what was there. Rollback to `.10` is in §6.

| Fork patch | What | Module |
| --- | --- | --- |
| 0033 | an on-screen overlay after 10 s without a frame; `stall` lines; a thread dump at 20 s | `eboot.bin` |
| 0034 = Wine patch **0995** | `__wine_ps5_thread_dump`: where each Wine thread is | `ntdll.prx` |
| 0035 = Wine patch **0996** | occlusion queries that never complete (**the fix candidate for Beyond, on by default**) | `win32u.prx` |

All three patches are by sysophelper. The Wine series now has **106** patches (104 from `.10`, plus 0995 and 0996).

## 1. The overlay (part A, 0033)

The report: "the game shows no sign of life; how is the player to know they must wait before they get annoyed?"

**What counts as a frame.** The title counts two events as a frame:
- a GDI frame the game handed over through `present_sink` (the `frames_put` count in the `alive` line);
- a Vulkan swapchain present (DXVK/VKD3D).

The title does not see swapchain frames directly, because they go through RADV's VideoOut WSI. So I checked in the
release's RADV code (`libvulkan.prx`, disassembled) what `pw_videoout_idle()` means. It returns 1 when all of these hold:
- the output is open;
- the present queue is empty;
- ≥ **150 ms** (`0x8f0d180` ns) have passed since the last swapchain flip.

Only the swapchain presenter thread writes that timestamp. The title's own flips (`pw_videoout_show_tiled`) leave it as it
is. So `!idle()` means the game is presenting, and the title's overlay never hides a hang.

**Kinds of stall** (`native/pw_stall.c`, tests in `tests/test_pw_stall.c`):

| Kind | When | What is shown | When it goes away |
| --- | --- | --- | --- |
| `first` | ≥ 10 s since the start, and the game has shown nothing yet (the loading spinner's rule) | Below the spinner: “**Preparing the game… M:SS**” („Przygotowywanie gry… M:SS”; time since the start) and “(the first start can take a few minutes)” („(pierwsze uruchomienie może potrwać kilka minut)”) — the overlay text is in Polish | At the first content |
| `frozen` | The swapchain has presented before, and for ≥ 10 s there has been neither a present nor a GDI frame | A black screen with “**The game has not responded for M:SS**” („Gra nie odpowiada od M:SS”; time since the last frame), drawn every 250 ms through RADV's WSI while it is idle | At the first swapchain flip, which covers it |

- Both kinds also show “**Options + Create (1 s) — close the game**” („Options + Create (1 s) — zamknij grę”).
- A GDI-only game redraws only what changed, so a still screen is normal for it. It never becomes `frozen`.
- Behaviour does not change while the game shows a picture: the overlay only appears after 10 s with no frame at all.

**How it is drawn.** The overlay uses the same paths as the release's loading spinner: the title's own VideoOut before the
display is handed over, then `pw_videoout_show_tiled`, only while the WSI is idle. No game frame is replaced or changed.
The image is 960×540, scaled 2× like the spinner, with the text on a dark band below the spinner's ring.

**Polish letters.** The title only had a 5×7 font of capital ASCII letters (`pw_launcher_render.c`). So I added a small
5×10 atlas of its own, with no dependencies:
- ASCII: capital and small letters, digits, `: ( ) + - . , / ? !`;
- **ą ć ę ł ń ó ś ź ż**;
- the ellipsis "…" and the em dash "—".

A test checks that every character of the text has its own glyph rather than "?". `eboot.bin` grows by about 10 KB. The
title's dynamic imports do not change.

**Off switch:** `[debug] env = PW_STALL_OVERLAY=0` (the log lines stay).

**Log:**
```
PW_WINE64 stall watch overlay=<0|1> dump=<0|1> threads=<0|1> after_ms=10000
PW_WINE64 stall start kind=first|frozen after_ms=… overlay=… vk_presenting=… frames_put=… vk_shown=…
PW_WINE64 stall end kind=first|frozen after_ms=…
PW_WINE64 vk presenting=0|1 at_ms=…        (the first 40 changes: whether the swapchain presents)
```

## 2. The thread dump (part B, 0034 = Wine 0995)

When one stall lasts ≥ **20 s**, a separate, detached title thread takes the dump. It does this once per session, and a
second dump follows **5 s** later for comparison. The main loop keeps reading the pad, so Options + Create still works.

**The chosen method: a signal.** The options considered:
- `SuspendThread` / `NtGetContextThread` must be called from a Wine thread (a TEB) and go through the Wine server (SIGUSR1
  and `wait_suspend`). The title is not a Wine thread, and suspending a thread that holds a lock could stop the game.
- `ptrace` does not exist for a title.
- `sysctl kern.proc` returned `errno=2` on `.10`.

How the dump works:
1. Wine patch 0995 exports `__wine_ps5_thread_dump` from `ntdll.prx`.
2. The function takes the list of Wine threads (the TEB list). It only **tries** to take `virtual_mutex`, for up to 0.5 s,
   because a stalled game may hold it. If it fails, it writes `status=1`.
3. It sends **SIGUSR2** to each thread in turn. Wine used that signal only once, at startup, to check the signal frame.
4. The handler runs on the thread's signal stack, through the same raw entry as Wine's own handlers (host FS first). It
   only copies:
   - the interrupted `rip` and `rsp`;
   - the Windows side's `pc`: in a system call this is the syscall frame's `rip`, the place the Windows code called Wine
     from;
   - up to 192 words of the Windows stack between `rsp` and the TEB's `StackBase`;
   - the thread's CPU time (`clock_gettime(CLOCK_THREAD_CPUTIME_ID)`).
5. The handler takes no lock and changes nothing in the thread.
6. SIGUSR2 is in `server_block_set`, so a thread inside a server call answers when the call ends, or not at all (we wait
   20 ms per thread). It is then logged as `at=none`.
7. Interrupted system calls: Wine handles `EINTR` (`server.c`, `sync.c`), as it does for SIGUSR1.

How code is named:
- A module is the `SEC_IMAGE` view the address lies in, with the name from its export directory, e.g. `d3d11.dll+0x1234`.
  An image without a name is written as `0x140000000+0x7c45e` (this is how the game's exe appears).
- Frames are up to 6 return addresses from the copied stack. Each must follow a `call` instruction in the image's
  executable pages. The stack is not walked by RBP or through `.pdata`: MSVC x64 code rarely keeps RBP frames, and
  `RtlVirtualUnwind` runs on the PE side, not on a title thread.
- The image bases match the `trace:loaddll … at 0000…` lines in the same log.

**Off switch:** `[debug] env = PW_STALL_DUMP=0`.

**Log:**
```
PW_WINE64 stall threads n=<asked> total=<Wine threads> answered=<n> round=1|2 status=<0 ok|1 list busy|2 no SIGUSR2|3 images busy>
PW_WINE64 stall thread tid=00d4 cpu_ms=<total> dcpu_ms=<since round 1|-> at=win|syscall|handler|none pc=<image>+0x<rva> [rip=0x<host>] frames=<image>+0x<rva>,…
PW_WINE64 stall image base=0x… size=0x… name=<export name|->
```
- In round 2, `dcpu_ms` shows which threads spin: a fully busy core gives about 5000 per 5 s.
- When `ntdll.prx` lacks the function (for example after rolling back `ntdll` alone), the `stall watch` line has
  `threads=0` and there is no dump.

## 3. Beyond: Two Souls — static analysis (no console)

Sources:
- the logs `logs/beyond/run2-session-5.log` and `session-4.log`;
- `BeyondTwoSouls_Steam.exe` (SteamStub 3.1), unwrapped with a harness built from the current `src/steamstub.c` (the old
  `ssh` refused 3.1) and disassembled with `llvm-objdump`;
- the DXVK v2.6.2 sources and the PS5 Mesa sources (volume `ps5steam-radv-work`, `PS5_Mesa` `1ba9874f`).

Addresses below assume the image base `0x140000000`.

**What the log shows.** On `.10` the `alive` line has `vk_shown` = 21 and `frames_put` = 6. Both count the **title's**
frames (the spinner) and GDI frames; the `alive` line does not count swapchain frames. We also know that:
- `loading done by=vulkan` after 3.3 s means DXVK's swapchain presented without a break for ≥ 1 s;
- after that, `cpu_ms` grows by about 2.9 s/s, the sound plays (`audible` grows), and `faults` stays at 196.

**Facts from the game's code:**

1. **Occlusion queries: the only loop that runs until it succeeds.**
   - The game creates 4 sets of 512 `D3D11_QUERY_OCCLUSION` queries (`0x140c7fb19…`).
   - After every `Present` (`0x140cbc460`) it reads back the oldest set (`0x140c7c380`).
   - The loop at `0x140c7c420`:
     `GetData(..., 8, flags = DONOTFLUSH when byte this+0xc6)` → `cmp eax, 1` (S_FALSE) → jump back.
   - The loop has no limit, no `Sleep` and no `pause`. It is the only `GetData`-until-`S_OK` loop in the exe. The
     timestamp and pipeline-statistics reads do not loop.
   - In DXVK 2.6.2, `GetData` ignores `DONOTFLUSH` (on S_FALSE it calls `ConsiderFlush`). A query stays S_FALSE while
     `vkGetQueryPoolResults` returns `VK_NOT_READY`.
   - RADV (`radv_query.c`) reports an occlusion query as available only once **every** RB in `enabled_rb_mask` has bit 63
     set in both its begin and end values.
   - The PS5 winsys assumes `enabled_rb_pipes_mask = 0xffff`, `num_rb_pipes = 16` "provisionally, until S6"
     (`radv_ps5_winsys.c`).
   - Conclusion: one slot that is never written, or a GPU submission that never completes, makes the render thread spin
     forever while the sound keeps playing. That is exactly what the log shows.
2. **`libScePad.dll`**:
   - Imports: `scePadInit`, `scePadOpen`, `scePadReadState`, `scePadSetVibration`, `scePadResetOrientation`,
     `scePadClose`.
   - `scePadInit` (`0x140bffde2`): the result is ignored.
   - `scePadOpen(1..4, 0, 0, 0)` is called once per pad (`0x140c08f23`), with no retry. The handle is kept only when the
     result is > 0.
   - `scePadReadState` runs every frame (`0x140c08f8c`): any error means "pad disconnected".
   - **There is no loop waiting for a device, and no `Sleep`.**
   - `libpad.dll` (imports by ordinal 1, 2, 3, 7, 17, 18, 19) is a separate, parallel path (XInput/DirectInput).
   - We do not know what `libScePad.dll` exports, because we do not have the file. The exe uses only the 6 functions
     listed above.
3. **`amd_ags_x64.dll`**:
   - Imports: `agsInit`, `agsDeInit`, `agsDriverExtensionsDX11_Init` / `_DeInit` / `_SetDepthBounds`.
   - Each is called once, and the results only set flags. There is no loop.
4. **DXGI:**
   - The game uses `CreateSwapChainForHwnd`: FLIP_SEQUENTIAL, 3 buffers, **Flags = 0**.
   - It does **not** use `IDXGISwapChain2`, `GetFrameLatencyWaitableObject` or `SetMaximumFrameLatency`. The
     `IDXGISwapChain2` IID does not appear in the file.
   - So the frame-latency object plays no part.
5. **The game's threads:**
   - 11 workers wait in `WaitForSingleObject(INFINITE)`.
   - Job waits loop on `SwitchToThread`, and spinlocks use `lock cmpxchg` + `Sleep(0)`.
   - The whole exe contains a single `pause` instruction.
6. **`fault_top pc=0x1406750e8`** is `__chkstk` (`0x1406750b0`), `movb $0,(%r11)`. The stack probe touches successive
   pages below `StackLimit`, i.e. the guard pages of the threads' stacks:
   - `vprot=0x23` means R|W|COMMITTED;
   - the 16 KiB host page has `GUARD` (`host_vprot=0x33`).

   The faults are resolved (`result=1`), and their count stays at 196 for the whole hang. **They are not the cause.**
7. **Bink:** `BinkDoFrameAsyncWait` blocks rather than spins. Bink's sound goes through XAudio2, which fits "the sound
   plays".
8. **On the web:**
   - Proton [#4372](https://github.com/ValveSoftware/Proton/issues/4372) (Beyond, opened by minionprocyk): crackling and a
     hang at exit, fixed in Proton 6.3-7/7.0-4.
     - It mentions a workaround, `WINEDLLOVERRIDES="xaudio2_7=n,b"` (SimpliFly03). That does not apply to our symptom.
   - ProtonDB: Platinum.
   - Detroit (same engine): [#4003](https://github.com/ValveSoftware/Proton/issues/4003) is about RADV GPU hangs on Navi10
     in 2020.
     - Mesa's "Quantic Dream Engine" drirc profile applies to Detroit's Vulkan engine, not to Beyond (DX11).
   - I found no report of a hang caused by libScePad or occlusion queries.

**Hypotheses (not facts), most likely first:**
1. Occlusion queries never become available on the PS5's RADV, because of the RB mask or because the ZPASS_DONE write
   does not reach all 16 slots. The game then spins at `0x140c7c420`.
   - A weakness of this hypothesis: according to `radv_ps5_winsys.c`, the measurement "a full-screen occlusion = 1/16 of
     the samples" was read back, so the query was available then. We do not know which flags were used to read it.
2. A GPU submission that never completes (a GPU or WSI hang): every query stays pending, with the same symptom. The fix
   in §4 would then free the CPU, but frames would not come back.
3. The job system waiting on a blocked worker. Unlikely, because the workers block on events.
4. The pad (`libScePad`) or AGS. Very unlikely: there are no loops there, and every result is tolerated.

The dump from §2 will tell them apart:
- under (1)/(2), the thread with `dcpu_ms` ≈ 5000 has its `pc` or `frames` in `0x140000000+0xc7c4xx` and/or in
  `d3d11.dll`;
- under (3), the threads in `SwitchToThread` spin.

## 4. Fix candidates — test steps, most likely first

Each one is switched on or off in the game's profile (`[debug] env = …`, up to 5 lines), with no rebuild. The Beyond
profile is `steam-960990` in the title's library under `/data/prospero-win`. The `[debug]` lines are typed in by hand, as
on `.10`.

| # | Profile line | What it does | What should change in the log |
| --- | --- | --- | --- |
| K1 | *(nothing — on by default)* | 0996: an occlusion pool that has given no complete result for **500 ms** and is polled without `WAIT` reads its not-ready queries with `VK_QUERY_RESULT_PARTIAL_BIT` (the samples of the RBs that did write) and reports them available. This lasts until its first complete result. | `WINESERVER wine-ps5: occlusion queries watched timeout_ms=500` at the first pool. When the workaround acts: `… occlusion queries partial=1/2/4/8… not_ready=…` (powers of two), then `vk presenting=1`, `stall end kind=frozen`, and the game goes on. |
| K2 | `env = PW_VK_OCCLUSION_TIMEOUT_MS=100` | A shorter threshold (fewer hitches when the game hits it often). | As K1, with `timeout_ms=100`. |
| K3 | `env = PW_VK_OCCLUSION_TIMEOUT_MS=0` | Turns 0996 off (the `.10` state), for comparison. | `occlusion queries not watched`. Under hypothesis 1, the hang comes back and the dump shows `0x140000000+0xc7c4…`. |
| K4 | `[input] mode = xinput` instead of `dualsense` (an `[input]` line, not `[debug]`) | The DualSense is not visible as HID, so `libScePad` finds no pad and the game uses `libpad`/XInput. A weak candidate (the code has no loop), but cheap. | `dualsense=0` in the `display` line; no `xinput: the controller is a DualSense`. |
| K5 | `env = PW_STALL_DUMP=0` / `PW_STALL_OVERLAY=0` | Only if the dump or the overlay gets in the way. | `stall watch overlay=0` / `dump=0`. |

Rejected, with reasons:
- **The DXGI latency object** (`dxgi.maxFrameLatency`, `DXVK_CONFIG`): the game does not use it, and DXVK signals it
  itself, without our sink being involved.
- **A query "flush" in DXVK:** `GetData` in DXVK 2.6.2 already calls `ConsiderFlush`.
- **An empty `amd_ags_x64.dll`:** the game retries nothing on AGS. Disabling the DLL (`=d`) would break the static import,
  and the exe would not load.

**Why K1 is on by default:**
- It acts in only one situation: an occlusion pool has returned no complete result for half a second, yet the game keeps
  polling it. Without the workaround, the game spins forever in that situation.
- A pool that completes its queries (any other game, any healthy frame) never gets there. The `partial` count in the log
  shows every time it acts.
- The risk is an occlusion count that is briefly too low when the GPU really is more than 500 ms late. The effect would
  be something like a flare flickering.

## 5. Artifacts and checksums (2026-11-01)

| Fork patch | SHA-256 |
| --- | --- |
| `0033-ps5steam-a-game-that-shows-nothing-says-so-on-the-sc.patch` | `892a9495b241abb91b9c1f8d9bc6629efdaa5e35494eef6551bb9c76d0f978ff` |
| `0034-ps5steam-where-each-Wine-thread-is-for-a-stalled-gam.patch` | `4c68dfed6aece28754edc8df4d30a8393bfc91491cdc4a974cddb718c7ac859b` |
| `0035-ps5steam-occlusion-queries-that-never-complete-Wine-.patch` | `a3020f3ebbe46445289349b486a898c29dec708629ae8e7af850e050829abf4d` |

| Artifact | SHA-256 | Notes |
| --- | --- | --- |
| `eboot.bin` | `d150922a0ccd1a523c9a2c64e4ed9135e94f0c657bbf9a790579f342267a26b5` | 184,329 B, build id `37053eb832786ad57f6d2e2f11183b3d9236b6af` (`.10`: `91e1eb74…c033`); dynamic imports as in `.10` |
| `x86_64-unix/ntdll.prx` | `477aa2c37368100e9a2237c6395e0aa6f662b9b7e8ed4aaf51eb0288c34fbf05` | 0995 |
| `x86_64-unix/win32u.prx` | `13f8a40af3422558134977d8976edbddea5769fbad544202ad88c2336a56d48a` | 0996 |
| other Wine modules (35) | as in `.10` | byte for byte |
| package `ps5steam-runtime-0.2.0-ps5steam.11.zip` | `004413caf2f4b889018dcce641b9ba7a8ccd0b53122e987e7278a3c2515e2bd0` | 243,371,273 B (628,963,630 B unpacked, 2,357 files); manifest `20ed957836f5c7e244f886732ab5a83043426a60b0c43557583af4f1b9dd5eae` |
| template `ps5steam-template-0.2.0-ps5steam.11.zip` | `35fecb70b8500309d113df4a12d722bf0eca733857c824ef054ef0626d75c335` | 1,918 files (content as in `.10`) |
| lock `UPSTREAM-0.2.0-ps5steam.11.json` (in the package folder) | `4d65c198f8df0baa8a76c0d2c998038318f326b3b9d3714feff5d39cb6cf2733` | |

Wine series: 106 patches, SHA-256 `36298a73f08e6e638e5039ac9d41e543ca4765aad70236968a12fa26193e8b76`.

**Reproducibility:** the title, `wine-ps5`, `template-overlay` and `package` were each built twice; the checksums of both
builds are identical (§7).

**Rollback:** the `.10` artifacts and older ones are untouched. The `.10` build inputs are in
`.toolchain/runtime/archive/0.2.0-ps5steam.10-build/` (`title`, `wine-ps5-patched`).

## 6. Deployment and rollback

1. With the user's consent, with the app closed, and using `/usr/bin/python3`:
   - first `make deploy-runtime DEPLOY_ARGS=--dry-run`;
   - then `PS5_HOST=$PS5_HOST make deploy-runtime` (from the main tree).

   This uploads `eboot.bin`, `ntdll.prx`, `win32u.prx`, the manifest and the patch sources. The `.11` template is a new
   folder.
2. **Rollback to `.10`:**
   ```
   /usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.10/UPSTREAM-0.2.0-ps5steam.10.json
   ```
   Run it with `--dry-run` first, and record the rollback in `PROGRESS.md`. `PW_STALL_*` and `PW_VK_OCCLUSION_TIMEOUT_MS`
   lines in profiles do no harm to `.10` (they are unknown variables).
3. To compare without rolling back, the switches are enough: K3 (`PW_VK_OCCLUSION_TIMEOUT_MS=0`), `PW_STALL_OVERLAY=0`
   and `PW_STALL_DUMP=0`.

## 7. Host checks

- `tests/test_pw_stall.c` (on the Mac with clang + ASan/UBSan, and in the title build in Docker) checks:
  - the `first`/`frozen` states, their start and end;
  - that the dump is taken once;
  - the M:SS text;
  - that every character of the text has its own glyph, and that a malformed UTF-8 sequence gives "?";
  - clipping;
  - that the overlay sits below the spinner's ring;
  - the dump lines, and that the structure layout matches 0995 (88/48/7192 B).
- `test_native_contract` and `test_title_identity` pass. (A first version of `src/pw_stall.c` used `snprintf`, which the
  core contract forbids, so the file moved to `native/`.)
- Wine PS5 build: ``wine ps5 patch series passed: 106 patch(es)`, the dmem/DualSense/sink/display/pad tests pass; the PRX report has no unresolved imports (`win32u.prx` now imports the data symbol `__stderrp`, as `ntdll`, `opengl32` and `winedmo` do); `ntdll.prx` exports `__wine_ps5_thread_dump`; two builds give the same 37 modules byte for byte, and only `ntdll.prx` and `win32u.prx` differ from `.10``.
- Project tests (results in the report):
  - `tests.test_runtime11`: the lock, the authors, the lines, 0995/0996, the `pw_stall` host test built from the patch,
    the documents, the artifacts;
  - `tests.test_runtime10` (`.10` as the rollback pin);
  - `tests.test_runtime_build`, `tests.test_runtime_deploy`, `tests.test_runtime_prospero`.
- `runtime_deploy.py --dry-run` for `.11`, and with the `.10` lock.
- What the host cannot check (PS5 tests):
  - SIGUSR2 and `CLOCK_THREAD_CPUTIME_ID` on the console;
  - the real behaviour of `idle()` during a game;
  - whether 0996 works in Beyond.

## 8. PS5 tests (one question = one check)

Beyond: Two Souls (K1 by default)
- B1. Does the game get further than on `.10` (logos, menu, a picture that stays)? Does the log have
  `occlusion queries partial=…`?
- B2. If it still hangs: after about 10 s, is “The game has not responded for 0:1x” („Gra nie odpowiada od 0:1x”) shown, and does the log have
  `stall start kind=frozen`?
- B3. After 20 s: copy out `stall threads … round=1/2`, the thread lines with the highest `dcpu_ms` (`pc=`, `frames=`) and
  the `stall image` lines.
- B4. Does Options + Create (1 s) close the game while the overlay is shown?
- B5. With K3 (`PW_VK_OCCLUSION_TIMEOUT_MS=0`): does the hang come back, with the dump pointing at `0x140000000+0xc7c4…`
  (confirming hypothesis 1)?
- B6. If K1 does not help: K4 (`[input] mode = xinput`).

Overlay
- N1. A first start of a game with a long compile (e.g. a new DXVK game, or Beyond after clearing `<data>/cache/radv`):
  after 10 s, is “Preparing the game… 0:10” („Przygotowywanie gry… 0:10”) shown below the spinner, with the time counting up? Are the Polish letters
  readable?
- N2. Does the overlay disappear at the game's first picture (`stall end kind=first`)?

Regression (as on `.10`)
- R1. GRIP (a whole race), Batman: Arkham Origins (play, loading a save), A.D. 2044 (intro film, play): is there no overlay
  during normal play, and no `stall start` in the log outside loading screens?
- R2. Do DX11 games log `occlusion queries watched` but **no** `partial=` (their pools complete their queries)?
- R3. Do keyboard/mouse, the DualSense and the capture block work as on `.10`?

## 9. Confidence and risks

- **K1 for Beyond: medium.**
  - The loop in the game is certain (disassembly).
  - It is not known whether the queries fail to complete because of the RBs (then K1 helps) or because of a hung GPU
    submission (then K1 only trades the spin for a missing picture). The dump and K3 will tell.
- **K1 for other games: low risk.** It acts only on a pool that has made no progress for 500 ms.
- **The dump:** the signal interrupts system calls (`EINTR`, which Wine retries) and takes ≤ 20 ms per thread. It runs
  once per session, and only after 20 s of stall. It can still land in a long but healthy load (`kind=first`).
  - If SIGUSR2 did not arrive on the console: `answered=0` and `at=none`, and the game carries on.
  - If the handler misbehaved: switch it off with `PW_STALL_DUMP=0` (test B3).
- **The `frozen` overlay:**
  - A DX game that loads for more than 10 s without any present shows “The game has not responded” („Gra nie odpowiada”) until its first frame. This is
    intended, since the time counts up.
  - A GDI game never becomes `frozen`.
