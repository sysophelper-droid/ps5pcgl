# Runtime `0.2.0-ps5steam.17` — a threads' dump at a set time (Horizon Zero Dawn)

[Polska wersja](../RUNTIME_17.md)

Status: 2026-11-03, **deployed** (HTTP: 1922 files sent) with app 1.0.16 / `e0bd5f6cf125`; waiting for trial H3. Before: `0.2.0-ps5steam.16` ([RUNTIME_16.md](RUNTIME_16.md)). App ↔ runtime contract
unchanged (no new capability). App: 1.0.16.

| Patch | What |
| --- | --- |
| fork **0052** | `[debug] env = PW_THREAD_DUMP_MS=<ms>` (1000–600000): the title dumps the threads once at that time after the start (two rounds, Wine 0995), frames or not; log `PW_WINE64 thread dump at_ms=…`, `thread dump requested …`, `stall threads …` |

## 1. Why

On `.16` HZD presents ~58 black frames/s (`vk_flips` grows, `vk_queued=0`), so the stall watch never begins a stall and never dumps
the threads. Tried before: without `VK_KHR_present_wait`, without `VK_EXT_descriptor_buffer`, the PC's `graphicsconfig.ini` set
for the console (monitor 0, 1920×1080, no DLSS) — still black. Other D3D12 games work (report).

## 2. App 1.0.16

For HZD (Steam 1151640) the line `PW_THREAD_DUMP_MS=30000` when two `env` lines are free (one stays for the generator's
`VKD3D_DISABLE_EXTENSIONS`); an older title ignores the variable. Any other profile can add the line in the editor.

## 3. Planet Coaster (Steam 493340) — Denuvo

The message at start comes from the **Denuvo** protection in `PlanetCoaster.exe` (sections `.xtext`, `.xcode`, `.xtls`, `.xpdata`,
`.srdata`, the entry point in `.xtext`; a table of texts in many languages: "Steam is currently in Offline Mode, for the first
launch go in Online Mode … Go Online…"). At the first start Denuvo activates the game online with a ticket from the real Steam
client; the Steamworks emulator (gbe) has none to give. Like GTA IV (Rockstar's launcher): not workable — listed as unsupported in
[GAME_COMPATIBILITY.md](GAME_COMPATIBILITY.md).

## 4. PS5 trials

- H3. HZD: after ~30 s the log has `thread dump requested` and `stall threads n=…` — where the main thread stands.

## 4a. Result of H3 (2026-11-03)

The dump at 30 s (55 threads, two rounds): the main thread `0024` does not answer (it runs game code, it does not wait in Wine), Decima's workers and `d3d12core` (VKD3D) sleep — no deadlock, no wait on the GPU. The game does not load XInput (`xinput=0`), loads `hid.dll`, polls the keyboard; in keyboard mode the keys arrive (`inputs=124`, `key_state=53`), the screen stays black. Conclusion: HZD runs and draws black frames — the cause is in rendering, not in waiting.

## 5. Rollback

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.16/UPSTREAM-0.2.0-ps5steam.16.json
```

## 6. Sums

| File | SHA-256 | Notes |
| --- | --- | --- |
| patch `0052-ps5steam-PW_THREAD_DUMP_MS-dumps-the-threads-at-a-se.patch` | `8cd9fedd64fc2c0e3c44a213a3398ec8c461af1d104c39542f536f5df2eaa059` | title |
| `eboot.bin` | `1b63d448217224b15c61a177213db2281ee4b587656aa710e934159c2d4e885f` | fork 0042–0052 |
| package `ps5steam-runtime-0.2.0-ps5steam.17.zip` | `f336dabbe001562b42817d25671685fa9856a6266c7bc53aebb37425e09ef174` | 2387 files; manifest `3d1cbef3faf8e37eec8c158a975d6df311335b7ccf3e90e9a4ede39091545cec`; Wine modules as in `.16` |
| template `ps5steam-template-0.2.0-ps5steam.17.zip` | `7cf5302aa3382b58931658f164e12f272e4636da9b3f66e85b98321116e4ecf6` | `.16`’s content |
