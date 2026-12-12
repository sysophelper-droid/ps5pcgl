# Runtime `0.2.0-ps5steam.18` — aligned XAudio2 buffers (Metro: Last Light)

[Polska wersja](../RUNTIME_18.md)

Status: 2026-11-03, **deployed** (HTTP: 1931 files sent, 2377 unchanged); trial M1 passed 2026-11-03 (Metro: Last Light starts and runs). Before: `0.2.0-ps5steam.17` ([RUNTIME_17.md](RUNTIME_17.md)). App ↔ runtime contract
unchanged; the app unchanged (1.0.17).

| Patch | What |
| --- | --- |
| fork **0053** = Wine **1077** (ours) | `xaudio2`'s allocator hands FAudio 16-byte aligned blocks (the block from `CoTaskMemAlloc` and the size kept just before it — for `free`/`realloc`) |

## 1. Symptom

Metro: Last Light (Steam 43160, 32-bit) ended at its first sound: `Unhandled page fault on read access to FFFFFFFF at address
004D96C0` in `MetroLL.ps5steam.exe+0xd96c0`, called from `xaudio2_7.dll` (effect processing). The code there: `0f 28 08` =
`movaps xmm1,[eax]`, `eax=1ba37688` — an address aligned to 8 bytes only. The game's own sound effect (XAPO) reads the buffer with
an SSE load that needs 16 bytes; Windows' XAudio2 gives effects such buffers, while FAudio in Wine took memory from
`CoTaskMemAlloc` (8-byte alignment in a 32-bit process) — a protection fault, which Wine reports as a read of `FFFFFFFF`.

## 2. PS5 trials

- M1. Metro: Last Light starts and has sound.
- R1. Regression: XAudio2 games (e.g. Samurai Warriors 4 DX, Trine 2) as on `.17`.

## 3. Rollback

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.17/UPSTREAM-0.2.0-ps5steam.17.json
```

## 4. Sums

| File | SHA-256 | Notes |
| --- | --- | --- |
| patch `0053-ps5steam-16-byte-aligned-memory-for-FAudio-s-effect-.patch` | `dc71ced0c9c6efed44ef2377c539ffc62304be110f886699bad07799a372168f` | Wine 1077 |
| `eboot.bin` | `c6076bf0290efad64a1d2496107c9b5f4bf74710e8d5089c8268090d930083e0` | fork 0042–0053 |
| package `ps5steam-runtime-0.2.0-ps5steam.18.zip` | `93a14ed1a1638e56449289c34d44a381a302015a1ce5e0879659bfe4091f4f2a` | 2388; manifest `58d4926b463f1952a092ad0a9063786ac094feea84882146c62f229b590113e1`; 20 `xaudio2_0`–`_9` modules (x86, x64) changed |
| template `ps5steam-template-0.2.0-ps5steam.18.zip` | `a5294bc6ce8ed1b20bf4c764318f1decd3de20d21f4b26db38a3837354c461b0` | `.17`’s content |

Wine series: 187 patches, `95d17103e9effef2d5662424f5cb6f84d51ba3d2815d7219ed9ba1ad4b43bde9`. Tests: `test_runtime18/17/16`, `test_runtime_build`, `test_runtime_deploy` — 108 OK.

