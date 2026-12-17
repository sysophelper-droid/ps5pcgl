# Runtime `0.2.0-ps5pcgl.40` — larger FPS counter, localized close hint and in-game controller switching

[Wersja polska](../RUNTIME_40.md)

2026-12-17. Local test build for app 1.4.6. See [RUNTIME_39.md](RUNTIME_39.md) for the previous release.
PS5 trials await the owner's approval.

## 0. App and runtime contract

| Patch | Manifest capability | Game profile entry |
| --- | --- | --- |
| 0123 | `hud_xl` | `[hud]` → `size = 3` |
| 0124 | `stall_hint` | `[stall]` → `text_hint` |
| 0125–0129, Wine 1280–1282 | `pad_switch` | `[overlay]` → `pad_switch = on` |

The launcher reads three separate flags outside the 32-bit mask. With older HUD parsers it selects size 2 in place of 3. The hint and controller switch each require their own flag.

## 1. Overlays

On the 64×64 cursor with 2× magnification, the XL rate uses 21 pixel rows, or 42 after magnification. Frame time in ms and CPU and GPU load percentages sit below it. Readings are rounded to whole numbers. A dash indicates missing data. The other sizes show seven readings. See [PERF_OVERLAY.md](PERF_OVERLAY.md).

When the game stops presenting, the cursor has room for three rows of instructions on closing the game. With an empty or longer translation the title uses its full built-in PL/EN hint. The remaining rows hold the message and timer. The preparation message can use all six rows.

## 2. Player 1 controller

The default is off. This setting requires the in-game menu and Xbox, DualSense or PlayStation (DualShock 4) mode. Patch 0127 separates the two choices. Options + Create selects the controller. Hold Create + Triangle for about a second to cycle through controller, mixed and keyboard modes. Keyboard mode keeps the selected device connected with neutral input. With device switching off, Sony modes retain their previous behaviour. Use the updated 1.4.6 build and matching `pw.bin` together.

The title clears inherited `PW_PAD_SWITCH`, rejects it in `[debug]` and sets it only from the profile selection.

Wine 1281 loads xinput1_3 for switching. Wine 1280 handles HID device changes. A request number associates confirmation with the latest selection. Removal is followed by a gap of about 0.5 s. After three failed creation attempts Wine tries to restore the previous device. Only player 1 switches. With switching enabled, only the title process with an active request creates the device. Helpers skip this step.

The menu enables switching after the first confirmation. It accepts a confirmation delayed by more than 5 s and an Xbox fallback after device loss. Switching stops vibration, preserves profile trigger resistance and ignores late XInput rumble for player 1 in Sony modes.

The Raw Input queue preserves arrival and removal order. Notifications wait in the queue while there is no foreground window. Wine continues refreshing the device list and confirming switches. Switching pauses before the 64-slot queue fills. Reports and window messages wait up to 2 s for refresh. After a change, window discovery repeats every 5 s. Windows may receive a message even without registration. Some games enumerate controllers only at startup.

**Patches 0128–0129 and Wine 1282.** The title enables switching only after the sink accepts the initial request. If the Wine identity call fails or returns no generation, the title can still create the configured fixed HID. A helper has no claim on the switched device, even when only its native environment identifies it as a child. Without an initial reply, the five-second timeout starts with game content (GDI or Vulkan). An earlier reply takes effect immediately. Subsequent requests still time out five seconds after selection.

The sink merges reports from the requested Sony device until the matching confirmation. A superseding request discards pending writes. The title consumes output only for the confirmed route. Holding Create + △ temporarily shows the mode colour and plays confirmation pulses. Once each effect ends, the latest game colour and motor levels return, including changes made during the shortcut. Trigger effects remain independent. The sink preserves the player LED field. The title does not drive the individual player LEDs.

## 3. Host checks

`scripts/fork.py check --wine` checked 128 patches. C tests with ASan/UBSan covered the HUD image, hint and timer, game profile, controller routing, superseded requests, rollback, queue and windows. `tests/test_runtime40.py` checks pins and local archives.

## 4. Builds

Title build ID `aa924869e60839c522a166a3ab5c602ef62c85fa`. Wine series (291 patches) `ff07be2c442d12c7755e36cf70cf8b212cb98c5850ab0f8387da5e0ede8645b3`. One daytime build after the review, without a second run to compare digests.

| Step | Command | Result |
| --- | --- | --- |
| Wine modules | `python3 scripts/runtime_build.py wine-ps5` | 13 modules changed since `.39`. See new digests below. |
| Title and host | `python3 scripts/runtime_build.py title`, then `title --in-title` | `eboot.bin` and `pw.bin`, tests in `host_tests.log`. |
| Template | `python3 scripts/runtime_build.py template-overlay` | Files from `.39` marked as `.40`. |
| Pin and package | `python3 scripts/runtime_build.py pin --derivation … --changed …`, then `package --in-title` | Lock copy in `.toolchain/runtime/package/0.2.0-ps5pcgl.40-in-title/`. |
| Local release files | `python3 scripts/runtime_build.py publish` | Generates `dist/release/runtime-0.2.0-ps5pcgl.40/` and `src/runtime_pin_data.h` on disk. Files stayed local. |

| File | Bytes | SHA-256 |
| --- | ---: | --- |
| `title/eboot.bin` | 359759 | `37c170ec026219831d5e614ff71ea5bd8bc85313a1ada3fd9fa00b414ad0bf47` |
| `pw_child.elf` | 205816 | `d9f18517206b0f2f171b02e47f34304c7dd79cd102379346d26476b08b7648a5` |
| `pw.bin` | 360527 | `8539b08cf93ef88361961a04ca1e5e36f0ae36721ee07840043fcb685bc47c43` |
| `in-title ZIP` | 374509741 | `a5bcaf3b0977205fc9d65cdcbde557ec8aa8cc6f2934bc38f8a9761c9e06965a` |
| `package.json` | 21304 | `bf1d2fb25cc9f3cc932ebfc33a1cb921315966b0a7031d62d686db10508182fd` |
| `runtime ZIP` | 374322765 | `c2c8b4c9e733bdf4d45e49edbd28c7bee210ea4f2107c25db24c95e683b35440` |
| `ps5pcgl-runtime.json` | 503258 | `a3786e0f236b8004c296ea67773ec69c8ded12e3a9f653879c9f64fe6923c553` |
| `template-build ZIP` | 150557642 | `72dbb1426ba1d9e7795e97772b2c2db7ca124f5b5e3759daca5435ee6e74af19` |
| `template ZIP` | 150526682 | `f2a94b71837563d60b06888caef1495965e1cf9035f4a369a60bc54721131eab` |
| `release.json` | 1532 | `10c5220a429be7d4ece9c205e026c8d53ce1f2f160b4dee0871dc9a8fc774dc3` |
| `UPSTREAM-0.2.0-ps5pcgl.40.json` | 316331 | `cb9969bbd62b61f5a8ce6bd8e9043e18eb880f91ebec1d983e44ae4db524ce65` |
| `x86_64-unix/ntdll.prx` | 898642 | `a3d9930e100cb0a0fe5633e8bbf4785e5bc59e9112ff2a4f22eeced84b250aba` |
| `x86_64-unix/xinput1_3.prx` | 11430 | `35010027815139bb48ad39e88a0e3e02219e3a86aea69dc858eac8d05eade62f` |
| `x86_64-windows/ntdll.dll` | 4804552 | `3494d78e0f55989924e7a8c13d26a2695f7cde3562615f7dc2445845c8112d16` |
| `x86_64-windows/xinput1_3.dll` | 655570 | `0ade7e67a2fe5905bcf5de8b89fbd1e2547188ab3234b0614fbc589abed624ef` |
| `i386-windows/ntdll.dll` | 3793502 | `800687fb81de614cbc83a91b3c2b6ddf7233972664d7a857c9ce3093d613e838` |
| `i386-windows/xinput1_3.dll` | 574635 | `aae5db11b334616788069047393b5705989aaa88493585f6de9b58747be14320` |
| `x86_64-windows/dinput.dll` | 1792176 | `471273df0bc6f872c93e6db17f6778a8bc1bbaed6a104f3a23da04682d2930fd` |
| `i386-windows/dinput.dll` | 1506822 | `3d24d96c721fa565bbfb965ed88315a80ab667a1ed4b52721df818654acfb879` |
| `x86_64-windows/dinput8.dll` | 1787532 | `1f546d0bd8eebfea206d7235809512d98abfaed0411e871dc89f3b2d75b6b12e` |
| `i386-windows/dinput8.dll` | 1502420 | `29e009cd69dac062a86646f1061a4ab1884f77b6352b5dffb3e609995c98d2b1` |
| `x86_64-windows/windows.gaming.input.dll` | 1815488 | `89230be46ba507103b30ff7891c248f7a799a5065c66f467fc503becffcb7f80` |
| `i386-windows/windows.gaming.input.dll` | 1470935 | `b4922759af4e020de23455863915c773ee97c51aa216fb990161dc31e1c6f955` |
| `x86_64-unix/ntdll.prx.elf` | 1021028 | `badde61285013ca9da7d4c065377ffb4893687834fcda61dc0d1262736760f72` |

## 5. Console trial and rollback

Check input first with the option off. Then enable switching in one game and verify each pair of controllers and returning from the PS menu. Compare XL to size 2 at 1440p and 4K. During a stall check the timer and holding Options in PL and EN.

Restore app 1.4.5 with its matching `pw.bin` host and runtime `.39`. The commands below apply to the runtime after approval for a trial.

```sh
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --in-title --lock .toolchain/runtime/package/0.2.0-ps5pcgl.39-in-title/UPSTREAM-0.2.0-ps5pcgl.39.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --in-title --lock .toolchain/runtime/package/0.2.0-ps5pcgl.39-in-title/UPSTREAM-0.2.0-ps5pcgl.39.json
```
