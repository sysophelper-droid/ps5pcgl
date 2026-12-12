# Runtime `0.2.0-ps5steam.16` — Horizon Zero Dawn: a stall watch on flips and VKD3D without `present_wait`

[Polska wersja](../RUNTIME_16.md)

Status: 2026-11-03, **deployed to the console** (HTTP: 1922 files sent, 2394 unchanged) with app 1.0.14 / `2db3edaee298`; waiting for trials H1–H2. Before: `0.2.0-ps5steam.15` ([RUNTIME_15.md](RUNTIME_15.md)). New manifest
capability: **`vkd3d_env`**. App: 1.0.14 (§3).

| Patch | What |
| --- | --- |
| fork **0051** | the title's stall watch counts a Vulkan frame only when RADV flipped (`pw_videoout_stats`); the `alive` line gives `vk_flips`, `vk_queued`, `vk_wait_ms`; `[debug] env` takes VKD3D-Proton's variables (`VKD3D_*`) |
| RADV **0009** (ours) | `wsi_videoout_stats`: the flips so far, the presents queued and how long the flip thread has waited on the oldest one's fence; `libvulkan.prx` exports `pw_videoout_stats` |

## 1. Symptom (app 1.0.13, runtime `.15`)

Horizon Zero Dawn (Steam 1151640): the window has the foreground (`focus fg=1`), the game loads its data and saves, VKD3D-Proton
creates a 1920×1080 swapchain (the display gets a 1908×1042 picture, scaled), after ~9 s the screen stays black. The game loop is
alive (≈170 `GetKeyState`/s, sound produced, ~20% of one core), no crash. The title logged `vk presenting=1` and nothing more: the
swapchain was "busy", so the stall watch took it for frames and **never dumped the threads**. `vk_shown` counts GDI frames only.

## 2. Changes

- **Diagnostics (fork 0051 + RADV 0009).** A Vulkan frame = a flip that happened. A present stuck on its GPU fence is no frame any
  more: after `PW_STALL_AFTER_MS` the log gets `stall start kind=frozen`, after `PW_STALL_DUMP_MS` the threads' dump (Wine 0995). The
  `alive` line tells the cause: `vk_flips` grows → the game presents (black) frames; `vk_flips` stands, `vk_queued>0`, `vk_wait_ms`
  grows → the GPU never finishes a frame.
- **A candidate fix (app).** For HZD on the D3D12 path: `env = VKD3D_DISABLE_EXTENSIONS=VK_KHR_present_wait` (VKD3D-Proton without
  waiting for its presents). The generator writes the line only with the `vkd3d_env` capability (an older parser would refuse the
  `VKD3D_` family) and when one of the 5 `env` lines is free.
- **Wine's file log turned off** in HZD's profile on the console (`wine_debug` 2 → 0; the file
  `/data/ps5pcgamelauncher/profiles/steam-1151640.bin` rewritten with the `game_profile` code, its sum checked after the upload).

## 2a. The trial on `.16` (app 1.0.14 / `2db3edaee298`): still black

`VK_KHR_present_wait` is off (VKD3D: "supports neither present_wait1 or present_wait2"), the screen black: `vk_flips` grows ~58/s,
`vk_queued=0`, `vk_wait_ms=0` — the game **presents black frames**, nothing waits on the GPU; sound produced but silent
(`audible=0`). VKD3D-Proton uses the PS5 port's RADV `VK_EXT_descriptor_buffer` (a little-tried path). App 1.0.15: HZD's line is
`VKD3D_DISABLE_EXTENSIONS=VK_KHR_present_wait,VK_EXT_descriptor_buffer`, and the profile editor takes `VKD3D_*` lines of its own
(e.g. `VKD3D_CONFIG=…`) — further trials without a new version; on a runtime without `vkd3d_env` they are left out.

## 3. App 1.0.14

`RUNTIME_CAP_VKD3D_ENV` (1<<17), `RuntimeLaunchSpec.vkd3d_no_present_wait`, set for Steam 1151640 with D3D12 graphics
(`src/game_launch.c`), the line in `runtime_profile_render`. Tests: `test_runtime_prospero` (new test: the line only with the
capability), `test_game_launch` 69/69.

## 4. PS5 trials

- H1. HZD: is the intro/menu visible?
- H2. If still black: the lines `alive … vk_flips=… vk_queued=… vk_wait_ms=…`, `stall start` and `stall threads` (the threads' dump).
- R1. Regression: Vulkan/DXVK/VKD3D games as on `.15` (Detroit, Fahrenheit, Trine 2).

## 5. Artifacts and rollback

Sums: §6. Rollback to `.15`:
```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.15/UPSTREAM-0.2.0-ps5steam.15.json
```

## 6. Sums

| File | SHA-256 | Notes |
| --- | --- | --- |
| patch `0051-ps5steam-a-stall-watch-that-counts-flips-and-VKD3D_-.patch` | `57c2103367d97fe3c41ea2b44a44e6e044531525f72909836648b7b45a0fd52b` | title, `pw_vulkan_radv.c`, `link_radv_prx.sh` |
| RADV `0009-wsi-videoout-Flips-queued-presents-and-the-fence-wai.patch` | `6604b3b64c144491a25f4ec6d80a3f73e423e31b51787493238af45e7e75f968` | PS5_Mesa `01d7057` + 9 → `d067533`, archive `3f15df36…` |
| `eboot.bin` | `4eb5f2b0fd37c5946b69ccce40fb54d384f9172aab2a6a3a243b57ea09cc7359` | fork 0042–0051 |
| `x86_64-unix/libvulkan.prx` | `7d0c56d0267dfa3d50b190c78c3145308d24052bf22322719e85823d2df44d26` | 24718028 B; the only Wine module changed against `.15` |
| package `ps5steam-runtime-0.2.0-ps5steam.16.zip` | `ce9ec390695092a581138256151e034e580ad5098c5c35032da2d2569747bf32` | 291 471 377 B, 2386; manifest `9bf8297230e8f8633a2c790d9d432d62dfa6aceed8ba8a7b8f48175cc56b5747` |
| template `ps5steam-template-0.2.0-ps5steam.16.zip` | `9ab71635af2cd9c5815364427abba5efd242a8f4e00a9e023133f7ca8139cd01` | `.15`’s content |

Tests: `test_runtime16/15/14`, `test_runtime_build`, `test_runtime_deploy`, `test_runtime06`, `test_runtime_prospero` — 162 OK; `test_game_launch` 69/69; the fork parser test `test_pw_game_profile` OK (`VKD3D_`).

