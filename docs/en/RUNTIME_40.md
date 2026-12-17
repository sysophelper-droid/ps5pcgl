# Runtime `0.2.0-ps5pcgl.40` — larger FPS counter, localized close hint and in-game controller switching

[Wersja polska](../RUNTIME_40.md)

2026-12-17. Local test build for app 1.4.6. See [RUNTIME_39.md](RUNTIME_39.md) for the previous release.
PS5 trials await the owner's approval.

## 0. App and runtime contract

| Patch | Manifest capability | Game profile entry |
| --- | --- | --- |
| 0123 | `hud_xl` | `[hud]` → `size = 3` |
| 0124 | `stall_hint` | `[stall]` → `text_hint` |
| 0125–0127, Wine 1280–1281 | `pad_switch` | `[overlay]` → `pad_switch = on` |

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

## 3. Host checks

`scripts/fork.py check --wine` checked 126 patches. C tests with ASan/UBSan covered the HUD image, hint and timer, game profile, controller routing, superseded requests, rollback, queue and windows. `tests/test_runtime40.py` checks pins and local archives.

## 4. Builds

Title build ID `8904f9dd91ff361b120dd0d1a85e62d580cfb587`. Wine series (290 patches) `6751f46a59eb35dc8eeac9b6876d0968c6377b5ca49d2682c0f683b170ad2fc9`. The Wine modules came from two matching overnight builds. After patch 0127 we built both title variants and archives once, without a second reproducibility run.

| Step | Command | Result |
| --- | --- | --- |
| Wine modules | `python3 scripts/runtime_build.py wine-ps5` | 13 modules changed since `.39`. See new digests below. |
| Title and host | `python3 scripts/runtime_build.py title`, then `title --in-title` | `eboot.bin` and `pw.bin`, tests in `host_tests.log`. |
| Template | `python3 scripts/runtime_build.py template-overlay` | Files from `.39` marked as `.40`. |
| Pin and package | `python3 scripts/runtime_build.py pin --derivation … --changed …`, then `package --in-title` | Lock copy in `.toolchain/runtime/package/0.2.0-ps5pcgl.40-in-title/`. |
| Local release files | `python3 scripts/runtime_build.py publish` | Generates `dist/release/runtime-0.2.0-ps5pcgl.40/` and `src/runtime_pin_data.h` on disk. Files stayed local. |

| File | Bytes | SHA-256 |
| --- | ---: | --- |
| `title/eboot.bin` | 359391 | `90d8e866e407b946e7c33042aec0d9c298ba5619923b2c551398365aef42b4af` |
| `pw_child.elf` | 205816 | `d9f18517206b0f2f171b02e47f34304c7dd79cd102379346d26476b08b7648a5` |
| `pw.bin` | 360207 | `d8d2e1783251a5f4286dd14a1499dafb54aa27053154ddc58c5363376874ac10` |
| `in-title ZIP` | 374498610 | `ee1fc7ba0a87a8960b700a8cf5451ce9980becd2f966eb5e98582cbd31b3833a` |
| `package.json` | 21304 | `27860dd318698d22566f278961758f022e577f5e2b2b4cab26960311680914fa` |
| `runtime ZIP` | 374311845 | `6e025968051843424d183154fd4e2d253176ef51f39c055191c61ed8673a6cbe` |
| `ps5pcgl-runtime.json` | 502538 | `5c4f38f28e8567bcbe9d9ce819a87b05e0c115f01e3c522d51b26586190442b1` |
| `template-build ZIP` | 150557642 | `72dbb1426ba1d9e7795e97772b2c2db7ca124f5b5e3759daca5435ee6e74af19` |
| `template ZIP` | 150526682 | `f2a94b71837563d60b06888caef1495965e1cf9035f4a369a60bc54721131eab` |
| `release.json` | 1532 | `49c57f686ab1c2d98ea8bd5f333e963145ffe5cc9ac2e05616b4b30a70cabce9` |
| `UPSTREAM-0.2.0-ps5pcgl.40.json` | 315394 | `0df0c4fe1e23be6c91c98246551964562ec8b990abcca37ce001c84eddb2250f` |
| `x86_64-unix/ntdll.prx` | 898066 | `f967db59ef629bb10415751fdfdf98174f88fda3abe22118a116e0df2cef9864` |
| `x86_64-unix/xinput1_3.prx` | 11334 | `3337ecd7c851030b9a7b4ab1459d88e1e005b819c5d93871a4ee97096a3b1fcf` |
| `x86_64-windows/ntdll.dll` | 4804552 | `3494d78e0f55989924e7a8c13d26a2695f7cde3562615f7dc2445845c8112d16` |
| `x86_64-windows/xinput1_3.dll` | 651474 | `c6d8983a9333965f51ea6a7c9ff6a728aa6dbc50648c185701357d2ef1f3f967` |
| `i386-windows/ntdll.dll` | 3793502 | `800687fb81de614cbc83a91b3c2b6ddf7233972664d7a857c9ce3093d613e838` |
| `i386-windows/xinput1_3.dll` | 574635 | `a6f37d23c01afb836e9416804bde993220687a971d3e672dcfc0529c7f48616f` |
| `x86_64-windows/dinput.dll` | 1792176 | `471273df0bc6f872c93e6db17f6778a8bc1bbaed6a104f3a23da04682d2930fd` |
| `i386-windows/dinput.dll` | 1506822 | `3d24d96c721fa565bbfb965ed88315a80ab667a1ed4b52721df818654acfb879` |
| `x86_64-windows/dinput8.dll` | 1787532 | `1f546d0bd8eebfea206d7235809512d98abfaed0411e871dc89f3b2d75b6b12e` |
| `i386-windows/dinput8.dll` | 1502420 | `29e009cd69dac062a86646f1061a4ab1884f77b6352b5dffb3e609995c98d2b1` |
| `x86_64-windows/windows.gaming.input.dll` | 1815488 | `89230be46ba507103b30ff7891c248f7a799a5065c66f467fc503becffcb7f80` |
| `i386-windows/windows.gaming.input.dll` | 1470935 | `b4922759af4e020de23455863915c773ee97c51aa216fb990161dc31e1c6f955` |
| `x86_64-unix/ntdll.prx.elf` | 1020884 | `78d1b35d77ac6ea5d7d2ca8e2efc7c07139cafed4091ce48a4cf19f92ea61d30` |

## 5. Console trial and rollback

Check input first with the option off. Then enable switching in one game and verify each pair of controllers and returning from the PS menu. Compare XL to size 2 at 1440p and 4K. During a stall check the timer and holding Options in PL and EN.

Restore app 1.4.5 with its matching `pw.bin` host and runtime `.39`. The commands below apply to the runtime after approval for a trial.

```sh
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --in-title --lock .toolchain/runtime/package/0.2.0-ps5pcgl.39-in-title/UPSTREAM-0.2.0-ps5pcgl.39.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --in-title --lock .toolchain/runtime/package/0.2.0-ps5pcgl.39-in-title/UPSTREAM-0.2.0-ps5pcgl.39.json
```
