# Runtime 0.2.0-ps5pcgl.46 — DEATHLOOP and Steam Online trials

[Wersja polska](../RUNTIME_46.md)

Pending review and console verification. The starting point is [runtime .45](RUNTIME_45.md) and the unreleased 1.5.1 app. The published package, lock, private runtime selection and download pins remain at .45 until the builder prepares .46. No change to ownership or activation.

## 1. What the samples establish

In the normalized run, from 3358 to 3500 s, the process spent 93.7% of measured CPU time in the kernel and made about 34,900 voluntary switches/s (70 intervals). This includes the in-process server. It is not a measurement of one thread. All 15 requests to sample thread 0024 missed. The sampler uses SIGUSR2, blocked by `server_block_set` around calls and Wine critical sections, also during bootstrap. A normal short call restores the prior mask, so the misses alone cannot identify a request. SUD registration was logged at 3354.056 and the first VKD3D information at 3520.271. These markers span more than the black screen alone.

From 3670 to 3914 s the same calculation gives 88.2% and about 46,200/s (120 intervals). Of 18 records for thread 0060, 13 include `Deathloop.exe+0x16a76d6` via SwitchToThread. That identifies a polling thread. It cannot identify what should finish the work or prove that this loop accounts for startup. A second sample at the abort site on 0060 follows the one on 003c.

## 2. Kernel work and trial switches

Counts below are source-level native API calls for a successful, uncontended x64 path with no retries, tracing or watchdog. The .45 ELF contains both usage reads around the yield. The SDK may serve some APIs in user space. An exact trap or context-switch count requires kernel measurements. Under SUD each actual native syscall also crosses kstuff.

| Path | Normal cost and possible switches |
|---|---|
| NT stub, SUD, dispatcher | A Wine stub enters the common dispatcher without a native call. A direct guest syscall incurs one dispatch through kstuff. The trampoline fills the same frame. Selector writes cost no syscall. A null FS selector adds one sysarch repair. Neither path requires a scheduler switch. |
| NtYieldExecution, non-alertable zero delay | Two getrusage calls around one sched_yield. One yield opportunity, no guaranteed switch. A failed first read leaves two calls. Windows observes the return status, so both checks stay. |
| Non-alertable delay | A relative sleep normally takes two system clock reads, the three yield calls and one select (six). A future absolute deadline takes five. An expired deadline can avoid select. A blocking sleep can switch out and back. Interruption repeats clock and sleep. Infinite delay loops on select. |
| Server request via pipe | Two pthread_sigmask calls, one write or writev and one read, plus a read for reply data. Server side adds read and write or writev, another read for request data, and amortized kevent and clock work. A serial round trip can hand execution to the server and back. This is not a fixed two-switch charge. |
| Direct request or alertable delay | The same mask pair around a locked handler, normally gettimeofday and a monotonic read in set_current_time, no mandatory pipe handoff. A negative wait adds a counter read. A pending wait reads its wake pipe after mask restoration. APC processing can repeat. A timeout yields. Shared sync hits can bypass the server. |
| Clocks and process queries | NT QPC and system time normally call clock_gettime once each, with gettimeofday on failure. Validated PE fast QPC can use TSC between anchors. Basic process information and debug port normally use one server request. ProcessTimes also calls sysconf twice, getrusage and a monotonic read via the time shim. Current-process VM counters use Wine’s existing cache. A real handle can add a VM request and a process identity check. |

Fork 0167 requires `PW_SUD=1` and an explicit `PW_SUD_FAST` mask from 1 to 7. Missing, zero and malformed values leave all three changes off. The order below ranks possible savings per matching workload. No elapsed speedup can be inferred yet.

1. Bit 1, Wine 1308, moves fixed process information, debug, VM, thread information and thread times to the existing locked client path. It can remove a pipe round trip per hit. Variable request or reply data, unavailable direct service and all original fallbacks keep the pipe. No cached permissions or stale answers.
2. Bit 2, Wine 1309, saves two usage reads per ignored yield on server timeout and nonzero non-alertable delay. It retains scheduling, deadline checks, APC delivery and the status of explicit yields. It does nothing for the measured SwitchToThread loop.
3. Bit 4, Wine 1310, saves one clock read and a duplicate sysconf per successful ProcessTimes query. It preserves the shim’s tick rounding and the live server check. This can combine with bit 1.

## 3. Reading a trial

Fork 0168 and Wine 1311 enable counters only with `PW_SYSCALL_STATS=1`. The common x64 entry counts before the handler, including SUD. The server client counts before direct dispatch and separately before a pipe send. Direct C calls inside Wine are not new NT dispatches. The title samples about once per second on its own loop, even with no frames and blocked Wine signals. Use the record times for actual intervals.

`PW_STATS s=N kind=K id=I n=C tid=T top=H` gives the sample index, type, decimal number, total, busiest Wine thread in hex and its count. Kind 0 is NT (low 14 bits including table), 1 all requests, 2 the pipe subset. ID 65535 is that kind’s total across numbers. Kind 3 reports dropped increments in n and counts missing from the thread ranking in top. Zero totals distinguish silence from missing records. The fixed 65,536 keys persist until exit, with 32 probes per key and 4,096 thread totals per poll. Concurrent increments can straddle a sample boundary. No argument, string or address is logged. Keep the first run short or capture the numeric lines live. The two 1 MiB session chunks rotate.

Decode against the patched `dlls/ntdll/ntsyscalls.h` and `include/wine/server_protocol.h`. NT 25, 49, 52, 70 and 90 are process information, performance counter, delay, yield and system time. Requests 9, 10, 12, 14, 15 and 29 are process information, debug information, VM counters, thread information, thread times and select. Thread 0024 should be compared across all kinds. A quiet NT and request trace during high kernel time calls for native tracing, including work inside a single long call.

## 4. Graphics and the deliberate crash

The minidump shows 0xc0000005, a write to zero on 003c at 0x140b8f0f0. The reported sentinel write at `Deathloop.exe+0xb8f0f0` is consistent with a deliberate fatal path. The trigger is unknown. The report shows local 8428/8192 MiB and shared 0/3860 MiB. The last pre-crash Wine direct counter was 3921248 KiB. Its one recorded failure was already present before graphics. Wine’s allocator and the driver track different allocations.

VKD3D-Proton’s `libs/vkd3d/memory.c` reads VK_EXT_memory_budget for diagnostics. DXVK’s `src/dxgi/dxgi_adapter.cpp` answers QueryVideoMemoryInfo using `src/dxvk/dxvk_adapter.cpp`. For matching heaps usage is `max(heapUsage, DXVK allocated) - DXVK allocated + DXVK used` with that extension. The DXGI cap can lower Budget and reservation, not CurrentUsage. No capture proves which API the crash reporter used.

The PS5 winsys counts backed buffer allocations in `radv_ps5_allocated_bytes`. Sparse virtual reservations return before that increment. Physical tile heaps and actual fallback allocations cost memory. In `src/amd/vulkan/radv_physical_device.c` the adapter assigned the same driver total to visible and non-visible VRAM. Both APU paths add them. The budget is capped at heap size, usage can exceed it. With zero DXVK adjustment 4214 MiB becomes exactly 8428 MiB. This is a real double count and a plausible explanation for the number, not proof of an out-of-memory abort.

The shared figure provides a cross-check. The split APU path exposes two thirds of the pool locally. The logged 8589934592-byte heap implies a 12288 MiB pool. If 8428 MiB dominates the global consumption estimate, the remaining 3860 MiB all go to the shared budget because the local heap already looks full. This reproduces all four numbers. After the fix the local budget may also change, since RADV distributes free space using the larger of driver usage and its pool consumption estimate. Fragmentation can still reduce that estimate of available space. In `libs/vkd3d/resource.c`, unsupported sparse texture formats or sample counts can fall back to committed memory. The session contains no corresponding fallback warning.

The separate `libvulkan-deathloop.prx` leaves non-visible usage zero. It changes no allocation and grants no extra memory. Neither a DXGI cap nor a new `config.cfg` is justified yet. The collected settings already exist and include high model, terrain and shadow presets. Try lower settings manually only as a separate variable.

The x64 recipe for `Deathloop.exe` uses `deathloop/d3d12core.dll` and `PW_VK_DRIVER=deathloop` with `VKD3D_DEATHLOOP_TIER2=1`. Both files and VKD3D environment support are required. The core itself checks the exact basename without regard to case, the exact switch and the observed missing pair. Other prerequisites stay mandatory. An explicit 0 or `PW_GAME_FIXES=0` disables the pair. The existing prefix hash marker protects foreign files. Check for the manually installed trial DLL before comparing. Keep it backed up outside the test prefix. A zero page does not implement shaderResourceResidency or residencyNonResidentStrict. Shaders may fail to compile, report the wrong tiles, read incorrect data or write unexpectedly. Corruption, missing textures, a stalled streaming loop and GPU failure remain possible.

## 5. Steam safety and private records

The launcher checks the selected PE before client installation and session preparation, including compatibility overrides and Home starts. A changed executable stops the attempt. Detected Denuvo requires explicit SUD and .46 or later for Steam Online, except Planet Coaster (493340). That exception adds no SUD line. An explicit SUD request still requires .46 and an actual final line, even on a different game. CEG already uses all five rows. Offline activation guidance points Steam owners to Steam Online.

Fork 0169 and Wine 1312 use the first actual registration result. A launcher QUERY cannot prove that the title will get a slot. The ordinary server hook runs before Wine 1290 probes. With SUD requested it connects without spawning Steam. After the probe and ON, the one-shot callback runs before any Windows instruction. Missing export, missing requested setting or failed registration stops startup. A mismatched older host is refused by Wine before its early helper hook. `PW_ONLINE sud=0` after begin gives stage 233. Fatal Wine failures may end earlier. Only success may proceed through the [existing handshake](RUNTIME_45.md).

The hung session reached helper readiness and game release, with no normal end. It does not prove a direct syscall or a kernel panic. As in [section 1 of runtime .31](RUNTIME_31.md), the server owns anonymous sections sent via SCM_RIGHTS. The child already notices control-channel loss and calls _exit after cleanup. EOF can arrive after teardown starts, or be delayed by another descriptor or scheduling. Even immediate exit cannot order unmapping before the kernel reclaims the title. Removing sharing would break shared Windows mappings. A separate owner or a kernel lifetime guarantee needs independent validation. No watchdog guarantees safety.

Fork 0170 keeps only numeric child categories 1–9 for start, end, loader step, exit, page fault, module, process, exception and virtual memory. Arbitrary output never becomes a private record. The shipped `steam_appid.txt` scanner handles split numbers and whitespace beyond byte 31, rejects overflow or an unresolved 64 KiB prefix in a required location and leaves side folders and existing files alone.

## 6. Builder handoff

From the repository root with the existing .45 build inputs and volumes. Only after review. The new helper saves the old pins for the three affected modules and checks build provenance before recording new hashes. The local publish subcommand below stages the test files and writes the app pin. It does not upload anything. Do not mix the host, modules, template or app from different builds.

```sh
set -eu
python3 scripts/runtime_build.py bump --version 0.2.0-ps5pcgl.46
python3 scripts/runtime46.py prepare
python3 scripts/runtime_build.py verify
python3 scripts/runtime_build.py wine-ps5 --jobs 3
bash docker/runtime/deathloop/build.sh
python3 scripts/runtime46.py record
python3 scripts/runtime_build.py verify
python3 scripts/runtime_build.py components
python3 scripts/runtime_build.py title
python3 scripts/runtime_build.py title --in-title
python3 scripts/runtime_build.py template-overlay
python3 scripts/runtime_build.py pin --derivation 'Same overlay as .45 under .46, private graphics pair outside template' --changed '0167-0170, Wine 1308-1312, DEATHLOOP graphics pair'
python3 scripts/runtime_build.py package
python3 scripts/runtime_build.py package --in-title
python3 scripts/runtime_build.py pin
python3 scripts/runtime_build.py publish --out build/trial46
python3 - <<'PY'
from pathlib import Path
p = Path('src/runtime_prospero.h')
s = p.read_text()
old = '#define PS5PCGL_PRIVATE_RUNTIME_VERSION "0.2.0-ps5pcgl.45"'
assert s.count(old) == 1
p.write_text(s.replace(old, old.replace('.45"', '.46"')))
PY
/usr/bin/python3 scripts/native_app.py build
```

Check the staged host at `build/trial46/runtime-0.2.0-ps5pcgl.46/pw.bin` against pw_bin_sha256 in the staged release metadata. The app build alone does not install it. The complete Wine series has 312 patches. Its expected SHA-256 is `5670e6385bb7d1ac157291ea8ab250e8f4df7d342090711ecc82d88aadd58c44`. Review any unexpected changes before pinning. Repeat builds for reproducibility before a release. The focused host checks are in `tests/test_runtime46.py` and the launch, Steam and session tests. Full linking, packaging and console behaviour are unverified.

Trial package, built on 28 December 2026 in one pass, without a reproducibility comparison. Not deployed and not published.

| File | SHA-256 |
|---|---|
| `ps5pcgl-runtime-0.2.0-ps5pcgl.46.zip` | `0cd14f31c5f7487653222ac462d646a1e7041db7169f886a425324cea57ee84a` |
| `ps5pcgl-template-0.2.0-ps5pcgl.46.zip` | `95fac3ebaa7a528eb302af5d26fea0cb59ccddad68f9d01b7cbcac2be44b6cb1` |
| `ps5pcgl-runtime.json` | `e563978787aa4a73d5aa4e0a696f4ac6bf6f1923cc8a63d84ffb6e4fa35abf76` |
| `pw.bin` | `884f6f48b897daf9e9415bd7ec807eea8db09e587bcab53abbbc7d4b2b3a47a6` |

## 7. Trials in increasing risk

1. Back up saves and the working app/runtime pair. Verify .46 hashes, imports, normal offline launch and return. Test refusal with the Denuvo option off, including a compatibility override. No title should start.
2. Use a disposable ordinary Steam game with SUD explicitly on where unavailable. Expect 233 and no request, spawn or game release. Stop on any discrepancy. Verify normal Steam Online and Planet Coaster with no SUD request separately.
3. On confirmed kstuff-ng with SUD, test Epic DEATHLOOP to the menu only. Use stats with the fast mask absent, then 1, 2, 4 and 7 only where the counts support them. Keep the same prefix, settings and driver. Compare time to the first graphic, switches/s and requests on 0024. Repeat without counters.
4. Only then try one level with corrected accounting. Compare actual usage, progress and 0060 with unchanged settings. Stop on memory warnings, corruption or lost responsiveness. A second test at lower presets can separate real pressure from reporting. Avoid intentionally provoking another abort.
5. Keep Midnight Suns last and optional, only after a harmless title has shown `sud=1` before the Steam request on the same setup. Never reproduce the unguarded hang. Unexpected title death remains dangerous. Roll back the app and runtime together, with Steam Online disabled.
