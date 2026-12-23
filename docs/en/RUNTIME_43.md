# Runtime 0.2.0-ps5pcgl.43: BeamNG.drive and Spyro's videos

[Wersja polska](../RUNTIME_43.md)

The runtime for app 1.4.8. It holds fork patches 0144–0160, the RADV driver with patches 0017–0021, a DXVK library of its own for BeamNG
and corrected `mf.dll` and `resampledmo.dll`. The number has stayed `.43` since the first candidate; builds are told apart by the file's sum.

## 1. Contents

| Fork patches | Change |
|---|---|
| 0144 | review fixes for `.42`'s memory and folder scanning |
| 0145–0152 | BeamNG's direct memory: the reserve is given back, Wine's large allocations are made of pieces, smaller gaps first, measurements |
| 0153–0154 | Spyro Reignited Trilogy: 48 kHz sound time stamps (`resampledmo.dll`), the PCM16 frame size (`mf.dll`) |
| 0155–0156 | an x64 `d3d11.dll` of its own for BeamNG (Snowy Mountain's terrain textures), refusals of CEF processes told apart |
| 0157 | the code of large libraries is read when first used (Wine 1304), `PW_LAZY_IMAGES=0` turns it off |
| 0158 | Memory Guard counts free 2 MiB pieces when the driver can make buffers of them |
| 0159 | sound: small folders are scanned in turns (Wine 1305), a queue of four grains in front of the port, a higher mixer priority |
| 0160 | Memory Guard: one warning for a map load. The next one only after memory was back above the mark for 30 s without a break |

RADV: 0017–0019 are Mihawk's changes from PS5_Mesa (`53cc83f`, `249fe49`, `f5610fe`): a buffer made of several memory ranges, safe addresses
for the pieces, a freed buffer keeps its memory until the GPU is done. 0020 and 0021 are ours: another try when the GPU gave memory back
meanwhile, and a place for the pieces outside the region Wine reserves.

## 2. Memory in BeamNG

Changing to a large map ended in `Out of VRAM memory` with about 10.3 of 12 GB accounted for and a largest free block of 13–24 MiB. Memory was
in small pieces and the driver needed one continuous block. PS5_Mesa's solution alone did not work here: Wine reserves the addresses
`0x1000000000` + 512 GiB, the driver's region included, so every first piece was given back.

Measured on a PS5, internal storage, 1920×1080:

| Trial | Result |
|---|---|
| Menu, largest block | 5990 → 7046 MiB with 0157 |
| Low: Italy → Snowy Mountain → Italy → Small Island | one session, a normal exit, 11 buffers made of pieces |
| Normal: Italy from a fresh start | about 4.5 min with traffic 6/6 |
| Normal: Italy → Snowy Mountain | closed, out of memory (52 MiB left, about 134 MiB asked for) |

**Low** is the recommended setting for this release. App 1.4.8 sets it itself before the game's first start, with 1080p and the online features off.

**Internal storage** is recommended too. From USB the first load of West Coast USA took about 4 min (trial on 2026-12-23); sound held 187.5 grains/s and driving 44–49 fps.

## 3. Sound in BeamNG

The port got 174–176 grains a second instead of 187.5, only in BeamNG and in every session after the first full load of Snowy Mountain.
Comparing 13 sessions (Codex) showed that since then the same start-up step works on files for 635–704 ms instead of 282–306 ms.

Wine's server scanned folders under 4096 entries in one go and again after eight times the scan's length. A scan of some hundred entries
takes about 10 ms, a grain of sound 5.33 ms. **The cause follows from the code and a model**; on the console only the effect of the fix was measured. In 3 s of the model
the old code holds the server longer than a grain 79 times, the new one never.

The protection works whatever the cause: the queue `PW_AUDIO_QUEUE` (up to 4 grains, 21 ms) with a thread of the launcher. The lead grows one grain at a time and a short sound plays without waiting for the next. By default only in BeamNG's
profile; `PW_AUDIO_QUEUE=0` turns it off.

PS5 trial on 2026-12-23 (app `505a8e6d084d`, Low, internal storage, about 44 min, Italy → Snowy Mountain → Italy, traffic 6/6): 187.5 grains
a second while driving, 186.5–187.5 in the menu and while loading, the queue empty 20 times in the whole session, a normal exit. The player confirmed better sound and smoother driving.

Counters in the log:

- `PW_WINE64 audio_queue … dry= late= port_max_us=`: an empty queue, late grains from the mixer and the port's own time.
- `wine-ps5: audio mixer … starved= event_max_us= lock_max_us=`: no data from the game and time spent waiting for the server.
- `wine-ps5: watch … tick_peak_us= long_lists=`: the longest the scanning held the server.

## 4. Tests

`tests/test_runtime43.py`, `tests/test_beamng_*.py`. In the fork `test_pw_lazy_image`, `test_pw_direct_ranges`, `test_pw_audio_queue` and `test_pw_memory_guard`.
The driver's code was also run over a model of memory in pieces with Wine's reservation: 284 buffers made of pieces, 1022 freed before the GPU was done.

## 5. To check on the console

1. BeamNG: one Memory Guard warning when Snowy Mountain loads (0160).
2. BeamNG in a fresh prefix: 1080p, Low and no question about online features. In one of three starts of the USB copy, the first on fresh data, the interface process ended (`TS_PROCESS_CRASHED`) and the game closed.
3. Dying Light and Control after restoring the defaults (app `a9448df3db60`).

Confirmed by the player on 2026-12-23 (app `505a8e6d084d`, the same driver and Wine): several other games without regressions, two with videos among them, Spyro's third game, a game update.
