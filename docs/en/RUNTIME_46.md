# Runtime 0.2.0-ps5pcgl.46 — DEATHLOOP and Steam Online trials

[Wersja polska](../RUNTIME_46.md)

Round four of unpublished .46 uses app 1.5.1. The checked-in lock and app pin still describe the **second trial** (`3d38ba3`, rounds two and three). Only that trial and its predecessors have console results here. [Runtime .45](RUNTIME_45.md) remains the previous release. Ownership, activation and the explicit SUD choice stay unchanged.

## 1. What the samples establish

### Second build, run46d

Complete local trace `.local/deathloop/run46d/s.txt`, Epic, DEATHLOOP driver, statistics on, mask 31. The player reports a large improvement and good picture and sound. Normal `wine-exit` at about 223 s. The long loading stretch fell from roughly 320 to 80 s by the observed phase boundaries. Multiple changes went in together.

* **Process scan.** Between PW_CPU samples 1 and 3 (2.015820 s), thread 0024 made 2,619,702 NT 38 calls. Request 27 had the same total, zero through the pipe, 2,619,701 proven absent. Previously the scan spanned about 150 s. Neither sud_open nor sud_qpc registered a direct guest entry. Kind 3 reported no losses.
* **Loading.** Times below start at PW_CPU 0 (9200.170 s). Fresh signals become sustained near 78 s, fall to 51 in the row at 149.49 s and vanish in the next. The swapchain changes near 155 s. For an interior comparison use CPU samples 81 → 145 (81.65–146.26 s), sums for 82–145 and the 64 rows from each graphics group ending inside those bounds. Normalize each group by its own summed dt_us.
* **Gameplay.** CPU samples 180 → 210 (181.55–211.85 s), sums for 181–210. Over 30.300430 s, 40.655632 user and 114.603303 kernel seconds give **5.12 cores, 3.78 in kernel, 73.8% of CPU**. The kernel share is kernel / (user + kernel), across the process including the in-process server.

| Per second unless marked | Loading | Gameplay |
|---|---:|---:|
| CPU cores / kernel share | 0.79 / 75.2% | 5.12 / 73.8% |
| Fresh / published / submitted flips | 60.95 / 60.95 / 59.94 | 0 / 0 / 29.22 |
| Caller acquire / vblank within acquire, ms | 824 / 818 | 1.63 / 0 |
| GPU busy / Execute submit / AGC suspend, ms | 8.86 / 36.7 / 14.4 | 209 / 393 / 191 |
| NT 49 / native QPC / refresh | 9,343 / 9,363 / 7,112 | 87,074 / 87,133 / 66,496 |
| clock_gettime / sched_yield / direct_protect | 28,431 / 2,889 / 243 | 333,454 / 1,429 / 241 |
| NT 14 SetEvent / 4 WaitForSingleObject | 188 / 1,251 | 12,497 / 12,429 |
| NT 103 AlertThreadByThreadId / 261 WaitForAlertByThreadId | 1,167 / 1,228 | 20,666 / 20,815 |
| Request 29 select / 31 event_op | 1,598 / 328 | 10,544 / 9,343 |
| Client sends / wake reads / wake writes | 447 / 1,227 / 1,227 | 442 / 9,253 / 9,253 |

All 3,905 fresh publications in the interior were under 1 ms in both histograms, on a presenting direct queue, with zero in_pre, in_back and done_pre. The transition at 9278.591 includes one above 20 ms. The interior suggests about one flush per flip and pressure **before** Signal. Aggregates cannot establish a one-to-one pairing or the number of frames required to load.

At sample 181 alone there were 340,190 clock calls, 92,980 native QPC answers and 72,561 refresh attempts in 1.011 s. Nearby rows show submit_us=483677 and suspend_us=235241. The latter runs under the winsys lock within submission. Timings overlap and include waits. They cannot be added to kernel CPU. QPC normally accounts for about 26% of the counted clock reads in gameplay. Refresh is already included. The rest can include shared-word spinning, direct request timekeeping, deadlines and timed alerts. A dispatch count does not say which calls blocked or how much CPU each consumed. No evidence supports removing the AGC kick, batching across dependencies or changing alert, wake or suspend semantics.

### Three trials on the same first .46 build

* **run46** used the DEATHLOOP driver, `PW_SYSCALL_STATS=1` and mask 7. During the black screen one thread made about 2.62 million NtOpenProcess calls in 150.2 s, about 17,400/s. Each NT 38 (0x26) had one request 27. All went through the pipe. The absence of matching close traffic suggests a scan for process IDs. The first counters did not record results.
* Samples 228–290 contain 2,914,268 NT 49 entries. One thread peaked near 131,000/s, all threads near 141,000/s. Later the total was about 85,000/s, with NT 103, 261 and 4 reaching about 12,000–17,000/s each. The level load ended in two refused maps, an 8 MiB Vulkan allocation failure and the deliberate abort (section 4).
* **run46b** switched to the Remedy driver with counters off. The player reached the level, saw no image faults and exited normally after about 14 minutes. Seconds 181–262 were busy. From 262 to 570 it held 60 fps at about 1.55 CPU cores with stable file counts. From 571 gameplay ran at 30 fps and about 5.3 cores. The third run identifies the corresponding long wait as loading. Driver and instrumentation both changed, so this is not a timing comparison.
* **run46c** used Remedy again with statistics on and mask 7. The player confirms the entire long stretch was the loading screen. Relative to the first alive record, the repeated yield dominates roughly 242–560 s, with a shorter episode around 201–221 s. The reported end was near 562 s both with and without counters. The broader phase estimates above use the earlier run’s markers. Direct memory was nearly flat until about 470 s, then moved in small steps. No new pipelines were reported.
* In the interior 245–550 s, 18,265 submitted flips over 304.729 s give 59.94/s and 477.215 CPU seconds give 1.57 cores. Of 297 alive samples 295 had zero queued flips, two had one, all had zero whole ms waiting on a flip fence. A submitted flip may still await display. Thread 0060 accounted for 11,587,515 of 11,587,539 yields. Each of requests 266–268 counted 17,663, NT 14 counted 40,271 and NT 91 counted 40,867. They count I/O completion requests, events and waits. GPU completions were unmeasured. A check of the complete log found 573 NT 6 (NtReadFile) calls in that interior, including 483 in one interval. None appear in 470–550 s. The read traffic was sporadic.

### Earlier baseline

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

Wine 1313 extends fork 0167. With `PW_SUD=1`, `PW_SUD_FAST` accepts decimal digits for 0–31. Missing, zero, signed, out-of-range or malformed values disable the trials. The four DEATHLOOP rows with SUD enabled are `PW_SUD=1`, `PW_VK_DRIVER=deathloop`, `VKD3D_DEATHLOOP_TIER2=1` and `PW_SUD_FAST=31`. The recipe supplies the last three. Player choices win. Manual `PW_SYSCALL_STATS=1` can use the fifth row ahead of the optional locale. There is no automatic statistics row. The recipe requires .46 or newer even if old files survive a rollback. Earlier Wine ignores the mask.

1. Bit 1, Wine 1308, moves fixed process information, debug, VM, thread information and thread times to the existing locked client path. It can remove a pipe round trip per hit. Variable request or reply data, unavailable direct service and all original fallbacks keep the pipe. No cached permissions or stale answers.
2. Bit 2, Wine 1309, saves two usage reads per ignored yield on server timeout and nonzero non-alertable delay. It retains scheduling, deadline checks, APC delivery and the status of explicit yields. It does nothing for the measured SwitchToThread loop.
3. Bit 4, Wine 1310, saves one clock read and a duplicate sysconf per successful ProcessTimes query. It preserves the shim’s tick rounding and the live server check. This can combine with bit 1.

4. **Bit 8, 0171 / Wine 1313** routes fixed open_process to the existing locked client handler. It calls get_process_from_id and alloc_handle with the original access and attributes. An invalid ID, denial, allocation error or success has the usual status and handle. The NT layer clears the output first and does not set Win32 last error.
5. **0172 / Wine 1314** publishes PTID occupancy before installing a process or thread and clears it after removal. Wine indexes by ID divided by four. Low-bit aliases can open a process, a thread alone cannot. A live matching caller TEB, enabled local server and stable even generation can prove absence. An overlapping update, occupied slot or uncertain identity takes the ordinary path. Above 8,192 slots the first overflow permanently disables high-ID negatives. A miss reads no object pointers and skips both masks and clocks. No scan is shortened.
6. **Bit 16, 0173 / Wine 1315** requests the title’s two 25 ms TSC measurements (agreement within 0.05%). The earlier run46 and run46c lack a fast_clock calibration record. The PE bypass in 0900 needs validation and frequency, so ordinary RtlQueryPerformanceCounter could reach the NT stub. A direct NT call also bypasses the PE optimization. 1311 cannot identify which entry was taken. In bit 16 mode the private PE anchor negotiation declines a second clock. All guest paths share the NT 10 MHz maximum, including native fallback. The ordered TSC read uses the 0900 conversion, a bracket of at most 5 µs and an anchor valid for at most a second. Contention falls back without spinning. A rejected bracket reuses its native sample. Wine still calculates wait deadlines and remaining timer time from native monotonic time.
7. **0174 / Wine 1316**, also bit 16, reuses the protection computed for one plain watched RW host page. It avoids a second view and page walk only when the guest page also permits writing after clearing the watch and no debug watch is active. Cache invalidation, host confirmation before clearing the watch, failure, mixed-page and guard handling remain. A reset still requires detecting the next write.

| Operation | First .46 | Round two |
|---|---|---|
| Failed fixed open | Client 2 masks + write + read, server read + write, plus shared poll and clock work | Proven empty 0. Locked path normally 2 masks + 2 clocks. Pipe fallback unchanged. |
| NT 49 | Normally 1 clock | 0 on TSC hit, normally 1 on refresh or native fallback. A stale read after refresh can need a second clock. Direct SUD entry still costs one dispatch. |
| NT 4 / 91, single / multiple wait | A cached nonalertable single hit can cost 0. A spin can read clocks repeatedly. A server select normally costs 2 masks + 2 clocks, plus a native read for a relative deadline, a wake read if blocked and a yield on timeout. | Same. Multiple waits ordinarily take select. APCs can repeat the sequence. |
| NT 14 / 221, set / reset event | Cached shared hit 0, otherwise event_op (31), usually locked. Signalling may write a wake pipe. | Same. |
| NT 103 / 261, alert / wait by thread ID | Mutex and condition variable with a pending flag. No mandatory pipe or clock on an untimed hit. Actual blocking and wakeups depend on libc. A relative timed wait can read time three times before sleeping. | Same. No changes to suspend guards or timeout semantics. |
| NT 9 / 217, remove completion / Ex | Each remove_completion (267) uses a pipe exchange. Pending can add select and get_thread_completion (268) via pipe. Ex can drain multiple entries. | Same. Samples 228–290 show 1,131 Ex calls, no NT 9, 1,131 request 267 and 1,130 request 268. |
| First watched write after reset | Fault and normally one protection operation for repair, separate from rearming | Same native work on the fast repair. No predicted reduction in trap count. |

### 2.1. Round four, bit 16

**0176 / Wine 1318.** Startup calibration succeeded at 1,596,299,090 Hz. Across run46d, PW_FAST recorded zero TSC answers, 6,541,783 refreshes and 8,513,625 native answers. In 1315 a missing or invalid rate permanently disables refresh. Repeated attempts instead implicate STATUS_RETRY. The second trial’s ntdll.shared.elf places the wrapped clock call and conversion between RDTSC reads. A backward read or more than 7,981 cycles (5 µs) rejects the bracket. A slow native call under SUD is plausible. This log has neither widths nor a breakdown of kstuff overhead. Gate contention also gives a native answer without refresh.

The NT path caches the validated rate. Each refresh takes exactly one ordinary native sample and returns it, including on failure. Up to four **separate calls** contribute candidates. Accept ≤5 µs immediately, otherwise use the narrowest valid bracket ≤50 µs. Discard stale candidates and reject backward TSC, fallback to wall time and out-of-range values. Four misses skip the next 1,024 owner calls. Contention takes the plain clock without waiting. There is no second native read or retry loop. Ordered TSC, counters and the shared atomic maximum still have CPU cost. The separate PE negotiation stays disabled in bit 16 mode. Frequency stays 10 MHz and native deadlines are unchanged.

Limit extrapolation to **100 ms** from the midpoint, shorter than 1315’s second. Given a stable synchronized TSC and a clock sampled inside the bracket, midpoint uncertainty is at most about 25 µs. Add rate error times age and quantization (under 0.4 µs for 0900 conversion and 100 ns ticks here). For example 500 ppm adds 50 µs at expiry. The startup agreement test alone does not guarantee 500 ppm accuracy. Even endpoint uncertainty of 20 µs across 25 ms can contribute about 800 ppm. A jump or CPU skew breaks this model. The maximum prevents reversal but can repeat values while native time catches up.

**0177 / Wine 1319.** From 9381.016 to 9407.956 the spin log advanced by 327,680 attempts, 54,855 successes (16.7%). The existing 100 µs spin checks time every 64 polls. Only an infinite shared event/semaphore wait with bit 16 and a rate published by an accepted anchor may use cycles for this speculative budget. At most 1,024 groups, then the normal server path even if TSC stalls. The same word validation, SLOW transfer and CAS decide success. Finite waits retain native elapsed time and timeout accounting. No change to NT 103/261. The old log does not separate eligible waits.

With statistics, `PW_CLOCK` counts invalid rate (no_hz), bad sample (bad), widths (5,50] µs (over5), widths >50 µs (over50), accepted batches (anchors), failed batches (backoff), cycle-timed spin attempts (spin_tsc) and native spin clock calls (spin_clock).

## 3. Reading a trial

Fork 0168 and Wine 1311 enable counters only with `PW_SYSCALL_STATS=1`. The common x64 entry counts before the handler, including SUD. The server client counts before direct dispatch and separately before a pipe send. Direct C calls inside Wine are not new NT dispatches. The title samples about once per second on its own loop, even with no frames and blocked Wine signals. Use the record times for actual intervals. Divide interval counts by elapsed seconds to compare rates.

`PW_STATS s=N kind=K id=I n=C tid=T top=H` gives the sample index, type, decimal number, total, busiest Wine thread in hex and its count. Kind 0 is NT (low 14 bits including table), 1 all requests, 2 the pipe subset. ID 65535 is that kind’s total across numbers. Kind 3 reports dropped increments in n and counts missing from the thread ranking in top. Zero totals distinguish silence from missing records. The fixed 65,536 keys persist until exit, with 32 probes per key and 4,096 thread totals per poll. Concurrent increments can straddle a sample boundary. No argument, string or address is logged. Keep the first run short or capture the numeric lines live. The two 1 MiB session chunks rotate.

Decode against the patched `dlls/ntdll/ntsyscalls.h` and `include/wine/server_protocol.h`. NT 25, 49, 52, 70 and 90 are process information, performance counter, delay, yield and system time. Requests 9, 10, 12, 14, 15 and 29 are process information, debug information, VM counters, thread information, thread times and select.

**0175 / Wine 1317** uses the same manual poll. `PW_NATIVE` counts libc mprotect, sceKernelMprotect (`direct_protect`), clock_gettime and sched_yield through wrappers in the ntdll and wineserver PRXs. Add both protection columns. Pipe fields count actual client sends and reply reads, server reads and writes, and wake reads and writes including retries. Other modules, gettimeofday and libc internals are outside those counters. API attempts need not equal kernel traps.

`PW_FAST` reports proven absent opens (included in kind 1), TSC answers, anchor attempts, native QPC answers, SUD entries for QPC and open, watch repairs attempted, fast repair attempts and resets on valid ranges (explicit or GetWriteWatch with reset). Compare sud_qpc and sud_open with NT 49 and 38. The difference counts ordinary dispatcher entries, without identifying the calling code. `PW_CPU` gives cumulative wall, user and kernel microseconds from sample zero. Subtract endpoints at each observed phase boundary. Kernel CPU divided by user plus kernel CPU gives its CPU share. Divide by wall time for cores. This covers the title process including the server, without per-call timing.

The 14-minute trace counted about 239,000 VM protection requests after cache skips, around 240/s in the quiet interval and 1,600/s near seconds 600–625. Splits and lazy mapping can change the number of native calls. The leading write entry reached 12,575. The host byte before repair was 0x63 (committed RW plus write watch), the guest byte afterward 0x23 (committed RW), result 1. No guard bit. The bounded ranking keeps the last PC, not a histogram by PC. It cannot prove a single writer or distinguish a guest reset from other rearming. There were 11,623 NT 222 resets in samples 228–290, without a range correlation.

## 4. Graphics and the deliberate crash

The earlier minidump shows 0xc0000005, a write to zero on 003c at 0x140b8f0f0. The reported sentinel write at `Deathloop.exe+0xb8f0f0` is consistent with a deliberate fatal path. That dump alone did not identify the trigger. The report shows local 8428/8192 MiB and shared 0/3860 MiB. The last pre-crash Wine direct counter was 3921248 KiB. Its one recorded failure was already present before graphics. Wine’s allocator and the driver track different allocations.

VKD3D-Proton’s `libs/vkd3d/memory.c` reads VK_EXT_memory_budget for diagnostics. DXVK’s `src/dxgi/dxgi_adapter.cpp` answers QueryVideoMemoryInfo using `src/dxvk/dxvk_adapter.cpp`. For matching heaps usage is `max(heapUsage, DXVK allocated) - DXVK allocated + DXVK used` with that extension. The DXGI cap can lower Budget and reservation, not CurrentUsage. No capture proves which API the crash reporter used.

The PS5 winsys counts backed buffer allocations in `radv_ps5_allocated_bytes`. Sparse virtual reservations return before that increment. Physical tile heaps and actual fallback allocations cost memory. In `src/amd/vulkan/radv_physical_device.c` the adapter assigned the same driver total to visible and non-visible VRAM. Both APU paths add them. The budget is capped at heap size, usage can exceed it. With zero DXVK adjustment 4214 MiB becomes exactly 8428 MiB. This is a real double count and a plausible explanation for the number, not proof of an out-of-memory abort.

The shared figure provides a cross-check. The split APU path exposes two thirds of the pool locally. The logged 8589934592-byte heap implies a 12288 MiB pool. If 8428 MiB dominates the global consumption estimate, the remaining 3860 MiB all go to the shared budget because the local heap already looks full. This reproduces all four numbers. After the fix the local budget may also change, since RADV distributes free space using the larger of driver usage and its pool consumption estimate. Fragmentation can still reduce that estimate of available space. In `libs/vkd3d/resource.c`, unsupported sparse texture formats or sample counts can fall back to committed memory. The session contains no corresponding fallback warning.

The earlier dump motivated **deathloop/radv-0022**. It corrects the APU budget in radv_physical_device.c. In run46 a 465,829,888-byte direct map was refused with status 0x8002000c despite a largest free block of 2,545 MiB. A 256 KiB map also failed. Accounting alone was insufficient. This matches the [roughly 16,380 page tables of 2 MiB each](RUNTIME_44.md#3-closing-in-large-areas), without directly measuring exhaustion. In run46b there were zero refusals, a sweep released 6,305 pieces and a later sample showed about 8,300 reserved of 12,161 total. The driver threshold was 10,240.

**deathloop/radv-0023** carries Leonardo Lobato’s Playden PS5_Mesa e9b8b93 reclaim with the base43 adaptations. Its four PS5 winsys files handle binding, reservations, queue drain, deferred frees and counters separately from budget reporting. Only the diagnostic prefixes differ from the Remedy implementation. The Remedy driver stays unchanged. Under pressure wholly idle pieces outside the 32-bit window can lose their zero mapping. GPU access can fault. The combined driver completed run46d. No restart change is warranted. The remedy branch also calls pw_restart_game, which specifically requires AlanWake2.exe. Neither trial indicated a DEATHLOOP self-relaunch.

Keep the same graphics settings for comparison. No DXGI cap or new `config.cfg` is applied.

The x64 recipe for `Deathloop.exe` uses `deathloop/d3d12core.dll` and `PW_VK_DRIVER=deathloop` with `VKD3D_DEATHLOOP_TIER2=1`. Both files and VKD3D environment support are required. The core itself checks the exact basename without regard to case, the exact switch and the observed missing pair. Other prerequisites stay mandatory. An explicit 0 or `PW_GAME_FIXES=0` disables the pair. The existing prefix hash marker protects foreign files. Check for the manually installed trial DLL before comparing. Keep it backed up outside the test prefix. A zero page does not implement shaderResourceResidency or residencyNonResidentStrict. Shaders may fail to compile, report the wrong tiles, read incorrect data or write unexpectedly. Corruption, missing textures, a stalled streaming loop and GPU failure remain possible.

### 4.1. Round three — what can wait for a frame

**The loop is synchronous. The first build did not count completions.** The supplied code at RVA 0x16a7620 creates an ordinary fence at 0, submits work and signals 1 under a critical section. It compares slot 0x40 with 1 after every SwitchToThread (return RVA 0x16a76d6), then releases and resets. The wrapper calls are outside the excerpt. It gives neither the queue identity nor the number of iterations. At 60 completions/s the observed rate would imply about 630 yields per completion. A single much longer wait also fits the yield count.

The following paths are in VKD3D-Proton 3.0.1, Mesa base43 and the PS5 winsys. Times are **minimum imposed delays**. An uncontended lock, a ready condition or an already completed fence adds no fixed delay. Thread scheduling, contention and GPU work have no useful upper bound here.

| Stage | What can block and for how long |
|---|---|
| D3D12 entry | In `libs/vkd3d/command.c`, ExecuteCommandLists and Signal enqueue separate records on the same D3D12 queue. Signal retains the fence. The queue lock, condition wake, worker scheduling and earlier FIFO records have no timer floor. Each D3D12 queue has its own submission and fence threads. A previous Wait can block on a future signal or a CPU timeline wait. Sparse batches flush before a different record. Transition-buffer reuse and optional staggered execution wait for previous GPU work. |
| Execute and Signal | `d3d12_command_queue_execute` locks the mapped VkQueue and submits with a submission timeline point. Commands can split within that call. The normal Signal flushes outstanding waits under that lock (an extra submit if needed), associates the virtual value and update number with the **last point on this D3D12 queue**, and enqueues the callback. A new D3D12 fence need not generate another GPU packet. No periodic flush. |
| Vulkan | Wine's Vulkan bridge passes Submit2 and WaitSemaphores to RADV. Graphics has one VkQueue. Compute and transfer can use four logical queues on the same graphics ring. VKD3D normally falls back from dedicated transfer to compute. Queue aliases share the VKD3D mutex. All queues and devices ultimately share one PS5 submit lock, ring and marker. No independent hardware copy engine on this path. |
| Mesa runtime | `vk_device.c` selects emulated timelines over binary syncs, hence deferred submission. `vk_queue_submit` immediately invokes `vk_device_flush`, which retries queues while progressing. A missing timeline point stalls the FIFO head until submission of the dependency. Queue and timeline mutexes, point installation and condition wakeups have no refresh or batch timer. The dedicated threaded sparse family is disabled for this sync type. |
| RADV and AGC | `radv_queue_submit` handles binds (CPU mapping changes can require a full dependency wait). Normal and empty submits reach `radv_ps5_cs_submit`. Binary dependencies need their producing sequence submitted. Empty work inherits max(previous, dependencies). Ring space, tessellation changes, allocation retries and the sparse sweep can drain GPU work. DCB submission and sceAgcSuspendPoint run under submit_lock for each part. The latter is already present to kick work promptly. Neither has a known fixed delay. GPU work ahead on the one ring can still cost a frame. |
| Completion | The last part ends with a cache-flushing RELEASE_MEM writing the low 32 sequence bits. `radv_ps5_sync_signal_seq` publishes a **pending** sequence. `vk_common_WaitSemaphores` → `vk_sync_wait_many` → `vk_sync_timeline_wait_locked` waits for point installation, then checks binary points in order, dropping the timeline mutex for a blocking wait. `radv_ps5_sync_wait_many` polls the flushed marker. A submitted single wait tests immediately, spins up to 1.5 ms, then requests 1 ms sleeps, with a 10 s no-progress watchdog. The 1 ms condition recheck for missing binary submissions can wake early. The 100 µs wait-any sleep does not apply to a single point. |
| Fence worker | `vkd3d_fence_worker_main` wakes on a condition and processes records in order, including allocator and resource releases. `vkd3d_wait_for_gpu_timeline_semaphore` uses vkWaitSemaphores on RADV, normally infinite (5 s diagnostics timeout with breadcrumbs or fault tracking). The NVIDIA proxy and shared-fence worker are separate paths. On success `vkd3d_waiting_fence_signal_fence` calls `d3d12_fence_signal` under the fence mutex, applying ordered updates, events and wait tickets. GetCompletedValue reads virtual_value there. Delayed wake, earlier callbacks, event delivery or mutex contention can delay observation without a timer floor. |
| Presentation | The Present callback runs **on the presenting D3D12 submission worker**. Old acquire-semaphore reuse, blit and present-fence reuse can wait for GPU completion. In the first trial vkAcquireNextImageKHR could park this worker outside the VkQueue lock. With all images held, pending, shown or awaiting display, VideoOut waits on a condition (20 ms recheck) or the next vblank (0 to about 16.68 ms at 59.94 Hz, repeatable). vkQueuePresentKHR holds the VkQueue lock across WSI's per-image throttle fence and enqueue. Hidden chains can sleep to the next refresh there. Recreation can drain fences, the waiter, flips or the queue. |
| Other threads | The existing flip thread waits for the image fence with the output lock released. Patch 0009 observes it. 0016 applies PW_FPS_LIMIT here, in ≤2 ms sleep slices plus optional vblank. The limit is off for unset or ≥ refresh. SubmitFlip can take time under the output lock. The VKD3D latency worker waits for the present ID (VideoOut tracks the GPU semaphore, which may signal before scanout) or blit completion, then may pace to a target by sleeping and spinning. Present can wait for a latency token on its caller. The trace shows a 60 fps target and three images with internal latency 3. None of these guarantees a 16.68 ms wait for every Signal. |

### 4.2. Private graphics changes and measurement

* **vkd3d-0004** tries to acquire a stable FIFO image on the Present caller before enqueue. The prior callback must have published its count with release/acquire ordering. An auto-reset event is only a wake hint, with at most two 20 ms waits. A first, nonblocking, changing, busy or unconsumed slot takes the normal path. Acquisition requests 20 ms (WSI can overshoot by a wait interval). Timeout falls back. Success transfers one exact image and semaphore through the queue's existing handoff. Errors and suboptimal results reach the normal callback once. Retries acquire afresh. All blits, submission order, present, ownership and destruction drains stay on the original path. This can move backpressure to the render thread and reduce overlap. Check pacing and resize transitions. 0004 alone adds no swapchain buffers or frame dropping and preserves Vulkan queue locking.
* **vkd3d-0005** allows up to 2,048 PAUSE instructions before the locked read on the first ordinary 0 → 1 queue signal. A CPU signal, later queue signal or worker publication retires the hint. The hint never supplies the value. Each avoided trip through SwitchToThread saves two getrusage calls and sched_yield. An actual NT 70 still needs all three on success. The .46 ELF compares both thread switch counts. A cached baseline could count a preemption between calls, and sched_yield success alone cannot establish a switch. At 38,000/s the ceiling is roughly 114,000 native API calls/s avoided. PAUSE still uses CPU and could delay a competing worker. Measure kernel and wall time separately.
* **radv-0024** fixes a possible early completion. Reading submitted=1 before a concurrent marker=2 could underflow the expanded sequence to nearly UINT64_MAX. Read the marker between the known completion and submitted counts. Accept only a sequence within that window, which must fit the 4,096-entry ring. Keep the monotone completed maximum. Snapshot highest_past under the timeline mutex for counter queries. There is no evidence this race happened during loading.

**vkd3d-0006 and radv-0025** require manual `PW_SYSCALL_STATS=1`. Use the ordinary Epic log with VKD3D info enabled. Private Steam log filtering stays intact. The D3D group is emitted on active Signal/Present calls and the GPU group on the title's VideoOut poll, each about once per second. Normalize each group by its own dt_us, skip the first partial interval, align by log time and use several seconds. Quiet groups can have gaps. Related increments can straddle rows. Durations are summed wall microseconds across calls and threads, often overlapping.

| Records | Interpretation |
|---|---|
| PW_FENCE / PW_HIST | create counts allocated CreateFence objects, signal all queue Signal calls, cpu explicit regular CPU signals. fresh counts first ordinary 0 → 1 requests, done their GPU publications. poll counts hint attempts and hit those returning 1. Histograms run from Signal enqueue or the matching last Execute Vulkan submit start to publication. Unmatched submits are omitted. Bins in ms are [0,1), [1,4), [4,12), [12,20], >20. |
| PW_ROUTE / PW_WORK | same and same_vk identify queues used for Present. in_pre / in_back count fresh requests during caller / worker acquire on that D3D queue. done_pre counts publications during caller acquire. push_lock / push_held time producer mutex acquisition and hold. direct / compute / copy give queue types. post spans request to pending update, worker spans pending to publication, wait sums all fence-worker Vulkan waits. On every eighth eligible miss starting with the first, probe queries the timeline until observed ready. ready and lag measure cases and minimum time already complete before publication. Probes can perturb timing and never authorize release. |
| PW_QUEUE | lock / held cover VKD3D VkQueue acquisition and hold. submit covers Execute submit calls, present covers QueuePresentKHR. latency covers the internal frame token. pre counts successful caller acquires, back worker attempts. pre_us includes timeouts, back_us includes reuse checks. prep_us covers setup on paths reaching caller acquire. |
| PW_GPU / PW_MARK | dcb counts nonempty sequences, empty counts dependencies without work. blocked counts deferred head misses, defer measures queue residence until final submission. sync is the binary submission wait. lock / held cover winsys submission, agc / suspend its two platform calls. seen uses the same bins from send to first CPU observation of the newest marker, skipping intermediate sequences on jumps. This is an upper bound on GPU completion latency. stamps / busy use retired GPU timestamps at 100 MHz. sleeps / sleep measure post-spin sleeps. |
| PW_FLIP | flips counts successful flip submissions. fence, limit and flip time the flip thread's GPU wait, limiter and submit. blank and buffer measure image acquisition vblank and condition waits. hidden measures offscreen pacing. |

### 4.3. Round four, private vkd3d-0007

Off by default. Keep the four rows in section 2. Use **one** fifth row.

| Row | Trial |
|---|---|
| `PW_SYSCALL_STATS=1` | Measured FIFO control |
| `PW_DEATHLOOP_LOAD=stats` | Loading experiment with the same counters. Fork 0178 requests statistics for Deathloop.exe within the five-row limit. |
| `PW_DEATHLOOP_LOAD=1` | Loading experiment without requesting counters |
| Missing, 0 or other load value | Ordinary FIFO |

The private core requires the existing Deathloop.exe and Tier 2 check, driver setting `deathloop` and no PW_FPS_LIMIT. Detection runs without statistics. Use ordinary unflagged Present with no parameters on stable FIFO, interval 0 or 1. Reject low latency, explicit limiter or mode overrides, timing feedback, mode switching, HDR updates and any nonzero target outside 16.5–16.8 ms. The caller must pass 0004’s callback, recreation, image and semaphore checks.

Arm after eight consecutive qualifying intervals on the presenting direct queue. Require one or two new ordinary 0 → 1 signals and as many quick first GPU publications. Both Signal and matched Execute submit must be less than 1 ms old at publication. The previous frame’s completion timeline must have retired, the caller must return within 12 ms of the last acquire ending, and each warm-up interval must follow an 8–24 ms acquire. These are proxies for light work and FIFO pressure. No direct GPU utilization measurement enters the decision.

Space fast acquire attempts at least 8,333,334 ns apart on the caller, with a sleep and recheck, no catch-up. Only these requests skip the wait worker’s separate 60 fps delay. A zero-timeout acquire uses the existing checked semaphore. **Only VK_NOT_READY drops the incoming frame** before any image is owned. VideoOut’s free-buffer check leaves held, queued and shown images alone. Mesa returns before setting acquired or signaling the semaphore. Actual flips remain synchronized FIFO. Success or SUBOPTIMAL goes through the normal blit and present. Timeout, errors and retries retain 0004’s handling.

A dropped request still rotates the DXGI index, increments the user and callback counts, submits the ordered complete-semaphore value and queues an ID-zero wait on that value. Both latency releases and teardown drains stay in place. No fabricated Vulkan present ID, binary semaphore consumption or display count. DXGI completion statistics can advance without a flip. A missing or slow flush, a failed check or two successive drops forces ordinary acquisition on the next decision and a new warm-up. `PW_LOAD` reports qualifying intervals (match), fast acquisitions including misses (fast), discarded requests (drop) and caller sleep time (cap_us). Compare with pre + back + drop, done and physical flip submissions over several rows.

The loading screen is a reasonable trial because work is light, flushes are short and the pattern disappears before gameplay. It is not a game-state signal. A false match in a menu, movie or scripted scene can skip an important image or accelerate frame-counted animation, simulation, input or timeouts. More work can starve audio or streaming. There is no clock scaling, audio change or proof that the engine uses elapsed time throughout. No speedup is assumed.

### 4.4. Direct memory

**Keep the uncapped settings.** The guard reports the largest available contiguous block here. The special CEF walk at or below 1,024 MiB did not apply. In run46d it was 2,706 MiB twice during loading, then 1,988, 2,224 and 1,392 MiB. In run46c gameplay it was 3,416, 3,400 and 3,384 MiB. Both Wine dmem series sit near 3.22 million KiB in play with peaks 4,035,424 versus 4,039,088 KiB. The single run46d failure predates DXVK and never increases. No new map refusal or guard warning. The sweep released 6,311 pieces with zero refusals.

Both drivers reach mapped/reserved 3,837/8,324 out of 12,161 sparse pieces. At that split buffer_tables was 2,757 in run46d versus 2,357 in run46c. By driver ms 216974 the former reached 4,772 mapped and 3,565 buffer tables. Remedy remained near 3,837 and 2,360 in several late samples. The mapping count describes virtual pieces. Tables round each non-window allocation up to a multiple of 2 MiB and include pending frees. Neither is a physical byte counter. `radv_ps5_bo.c` subtracts driver usage at destruction but retains backing until the submitted sequence completes. The reclaim and retirement policy matches Remedy. The snapshot fix can prevent premature completion. There is no new image pool or evidence of a growing Wine allocation.

More active graphics backing is consistent with the corrected budget allowing more streaming. Fragmentation, different scenes and pending retirement remain possible. No per-allocation lifetime or game budget decision was captured. A DXGI cap lowers the reported budget and reservation without reclaiming memory. Reconsider only after matching the route and repeating loads and unloads, particularly on a downward trend, a refusal or a guard warning (512 MiB, stop mark 128 MiB). Compare live and retired bytes separately before diagnosing retention.

## 5. Steam safety and private records

The launcher checks the selected PE before client installation and session preparation, including compatibility overrides and Home starts. A changed executable stops the attempt. Detected Denuvo requires explicit SUD and .46 or later for Steam Online, except Planet Coaster (493340). That exception adds no SUD line. An explicit SUD request still requires .46 and an actual final line, even on a different game. CEG already uses all five rows. Offline activation guidance points Steam owners to Steam Online.

Fork 0169 and Wine 1312 use the first actual registration result. A launcher QUERY cannot prove that the title will get a slot. The ordinary server hook runs before Wine 1290 probes. With SUD requested it connects without spawning Steam. After the probe and ON, the one-shot callback runs before any Windows instruction. Missing export, missing requested setting or failed registration stops startup. A mismatched older host is refused by Wine before its early helper hook. `PW_ONLINE sud=0` after begin gives stage 233. Fatal Wine failures may end earlier. Only success may proceed through the [existing handshake](RUNTIME_45.md).

The hung session reached helper readiness and game release, with no normal end. It does not prove a direct syscall or a kernel panic. As in [section 1 of runtime .31](RUNTIME_31.md), the server owns anonymous sections sent via SCM_RIGHTS. The child already notices control-channel loss and calls _exit after cleanup. EOF can arrive after teardown starts, or be delayed by another descriptor or scheduling. Even immediate exit cannot order unmapping before the kernel reclaims the title. Removing sharing would break shared Windows mappings. A separate owner or a kernel lifetime guarantee needs independent validation. No watchdog guarantees safety.

Fork 0170 keeps only numeric child categories 1–9 for start, end, loader step, exit, page fault, module, process, exception and virtual memory. Arbitrary output never becomes a private record. The shipped `steam_appid.txt` scanner handles split numbers and whitespace beyond byte 31, rejects overflow or an unresolved 64 KiB prefix in a required location and leaves side folders and existing files alone.

## 6. Host checks and builder handoff

```sh
python3 -m unittest -q tests.test_runtime46 tests.test_runtime46_round2 tests.test_runtime46_round3 tests.test_runtime46_round4
bash -n docker/runtime/deathloop/round4.sh
```

29 focused tests passed locally. The C harnesses use Clang with ASan and UBSan. They simulate 8–31 µs reads mixed with 90 µs outliers, the 50 µs boundary, expiry, backoff, contention and backward samples, spin termination, five-row selection and FIFO acquisition with unavailable images, short sleep, recovery, errors and resize. With the pinned VKD3D checkout available, the callback and waiter test ran 100 requests through the patched functions with stubbed Vulkan and sync handles. It observed 67 real-present waits, 33 completion waits and 100 releases on each latency handle. Lock transitions use fixtures. Replaying the cached fork, Wine and VKD3D sources succeeded, as did the fork’s Wine series, QPC arithmetic and TSC calibration checks. These tests do not exercise console scheduling, real GPU synchronization or game logic.

**For the later builder run.** The following build commands have not been run. Work in a separate copy with the second trial’s exact lock, all new files, existing caches, build volumes and the second driver in `.local/runtime04/pe/dlls/deathloop`. Preserve the working package, host and prefix separately. Before prepare, normal lock verification should report the three unlisted fork patches. Prepare once in the copy. Record checks Wine provenance, the reviewed 319-patch series (`181e2a344743cc991d258ecc03c48bc36c32476b4a822854a27f2e87a5337de8`), changed ntdll PRX/ELF and wineserver, a new core with PW_LOAD and an identical RADV PRX. The wrapper builds only the core and stages the pair separately. The source kit includes nine graphics patches and three scripts. Local publish writes the app pin and staging directory without uploading.

```sh
set -eu
python3 scripts/runtime46.py prepare
python3 scripts/runtime_build.py verify
python3 scripts/runtime_build.py wine-ps5 --jobs 3
bash docker/runtime/deathloop/round4.sh
python3 scripts/runtime46.py record
python3 scripts/runtime_build.py verify
python3 scripts/runtime_build.py components
python3 scripts/runtime_build.py title
python3 scripts/runtime_build.py title --in-title
python3 scripts/runtime_build.py template-overlay
python3 scripts/runtime_build.py package
python3 scripts/runtime_build.py pin --derivation 'Same overlay as .45 under .46, private graphics pair outside template' --changed '0167-0178, Wine 1308-1319, DEATHLOOP vkd3d 0003-0007 and RADV 0022-0025'
python3 scripts/runtime_build.py package --in-title
python3 scripts/runtime_build.py pin
python3 scripts/runtime_build.py verify
python3 scripts/runtime_build.py publish --out build/trial46-round4
/usr/bin/python3 scripts/native_app.py build
```

Check `build/trial46-round4/runtime-0.2.0-ps5pcgl.46/pw.bin` against pw_bin_sha256 in release.json. The app build does not install that host. Keep app, host, modules and template together. Repeat the build before release. The following SHA-256 values identify the **second trial** for rollback.

| File | SHA-256 |
|---|---|
| `ps5pcgl-runtime-0.2.0-ps5pcgl.46.zip` | `e3ac30af64eac2d883e910905315ca8bc9bba0db07063a25da88192f509e3aca` |
| `ps5pcgl-template-0.2.0-ps5pcgl.46.zip` | `95fac3ebaa7a528eb302af5d26fea0cb59ccddad68f9d01b7cbcac2be44b6cb1` |
| `ps5pcgl-runtime.json` | `4456f3ac146602684eaed35f6b63f59f0b2bfc09b7944d8ae453b00ededc9fe2` |
| `pw.bin` | `91074b1069881d7c6659b2d57b914e121b84e2e24c48e323088da6d13d6b9695` |

## 7. DEATHLOOP trial plan

1. Back up saves and the working pair. Verify hashes, imports, selected core and driver. Use the same Epic prefix, level, route, settings, 60 Hz display, cache state and explicit SUD. Capture the ordinary log live. Mark launch, menu, save selection, end of loading, return of control, open area and exit.
2. Start with `PW_SYSCALL_STATS=1` and FIFO. Compare masks 15 and 31 on the same build and 31 against run46d. Bit 16 also enables watch repair and spin timing, so this is not isolated QPC attribution. Check calibration, tsc hits, bounded refresh, rejection bins, spin counters, losses, kernel CPU and real elapsed time. Check waits, timers, dialogue, music and controller response.
3. With mask 31 replace only the fifth row by `PW_DEATHLOOP_LOAD=stats`. Expect match then fast and some drops only in light loading. Look for higher done/s, reduced blank_us and pre_us, at most 120 fast attempts/s over sustained intervals, normal scanout and a shorter wall wait. Verify immediate FIFO recovery and zero fast activity in gameplay. Check the first and last frame, subtitles, animation speed, sound alignment, menu, focus, resize, reload and clean exit.
4. Repeat without statistics, first with the load option omitted, then with `=1`. Revisit the same area and unload several times. Track guard minima, dmem, mapped/reserved pieces and buffer tables. Stop on pacing or clock errors, corruption, frozen image, desync, lost response, memory warnings or refusals. Remove the load row for FIFO, use mask 15 to remove bit 16, or restore the complete second trial. A driver-only change leaves the new core active.
