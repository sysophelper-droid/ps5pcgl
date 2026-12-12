# Runtime `0.2.0-ps5steam.4` — in-game videos, rumble and dead zones, dnsapi, D3D12, .NET

[Polska wersja](../RUNTIME_04.md)

Status: 2026-10-28, **built and checked on the host, not deployed**. The console still has `0.2.0-ps5steam.3`
(app `26b2e3cc0259`). Deployment and trials — tomorrow, on the user's command (list of trials in §6).
Sources and plan: `docs/research/RUNTIME_PEERS_2026-10-27.md`; preparatory reports: `docs/research/VIDEO_CODECS.md`
(“Runtime .4: PC5 patches” („Runtime .4: łatki PC5”)), `docs/GAME_PAD.md` §6, `docs/research/D3D12.md`, `docs/research/WINE_MONO.md` §9.
Build: [RUNTIME_BUILD.md](RUNTIME_BUILD.md) (“Runtime 0.2.0-ps5steam.4”), pins: `third_party/prospero-win/UPSTREAM.json`.

## 1. What is in `.4`

| Change | From | Where | Capability |
| --- | --- | --- | --- |
| Media Foundation videos (H.264/AAC, VP8/Vorbis, …): winegstreamer Unix side on FFmpeg 8.1.3 (LGPL), `winedmo.prx`, `winegstreamer.prx`, PE `winegstreamer.dll` | PC5 v1.8.7 `cca88973` 0009, 0011, 0037 → fork patches **0006–0008** (Wine 0490, 0491) | modules in the package; `winegstreamer.dll` also in the template's `system32`/`syswow64`; registrations `prefix-media.reg` in the template's `system.reg` and in the package (merged once in older prefixes) | `media` |
| DualSense rumble: `scePadSetVibrationMode(handle, 2)` after `scePadOpen` | upstream prospero-win #695 `14f106e0` (Jonathan Litten) → **0010** | `eboot.bin` | — |
| Dead zones of the sticks and L2/R2, rumble strength: `[input] stick_deadzone` 0–50, `trigger_deadzone` 0–50, `rumble` 0–100 (the game's XInput pad and DualSense; cursor and arrow keys unchanged) | own **0011–0012** (key names as in Playden) | `eboot.bin` | `deadzone` |
| Log of the rumble mode result `PW_WINE64 pad vibration_mode=2 rc=…` | own **0013** | `eboot.bin` | — |
| dnsapi without a Unix side returns `ERROR_NOT_SUPPORTED` instead of an access violation (`GetAdaptersAddresses`/`DnsQueryConfig`) | PC5 0021 → Wine patch 0919 (MihawkOS 0965) in our **0014** | PE `dnsapi.dll` (i386, x86_64) | — |
| Direct3D 12: VKD3D-Proton 3.0.1 + PC5 patch FL 12_0 with tiled resources tier 1 | release `3b10bd7a`, PC5 patch `patches/vkd3d-proton/0001` | `d3d12.dll`, `d3d12core.dll` in the template's `system32`/`syswow64` (no `DllOverrides`; the app adds `d3d12,d3d12core=n,b` only for D3D12 games) | `vkd3d` |
| Wine Mono 11.3.0 in the package (without `lib/mono/*-api`, 519 files) | winehq archive | `win/wine/share/wine/mono/wine-mono-11.3.0/` (on the console uploaded manually until now) | — |
| .NET registry (`InstallRoot`, `NDP v4 Full` …, 53 keys) and `Microsoft.NET` (60 files) | `winemono-support.msi` from Wine Mono 11.3.0 | the template's `system.reg` + `drive_c/windows/Microsoft.NET`; `prefix-dotnet.reg` in the package (merged once in older prefixes) | `dotnet` |

Not carried over: DXVK 0003 PC5 (D3D9→D3D11 video), PC5 0021 Wine 0917/0918/0920, upstream after v0.2.0 except #688 and #695
(justifications in `UPSTREAM.json fork.not_carried`). Patch number 0009 unused.
`DisableGstByteStreamHandler` is **not** set (PC5 path: the stream handler is the FFmpeg parser from 0490).

## 2. Patches and provenance (SHA-256 of files in `third_party/prospero-win/patches/`)

| Patch | Author (preserved) | Source (SHA-256 of the source file) | SHA-256 |
| --- | --- | --- | --- |
| `0006-PC5-games-videos-and-sound-on-FFmpeg-patch-0490.patch` | bornaradusin | PC5 `cca88973` 0009 (`8fc0cdbf…8be2c5`), rebased: only the context of 2 documentation files | `6e711275dc9cbe0c00865eb682cb8246c43e0b5a6b9e3975e45ae0adf5a1ab01` |
| `0007-PC5-the-app-carries-winegstreamer.dll-with-the-FFmpe.patch` | bornaradusin | PC5 0011 (`86dbed46…678039`) | `ec531f315893a69165e959770f80f4213f8ac781c8b687734549d2b66de9ae08` |
| `0008-PC5-the-media-parser-s-read-requests-are-answered-on.patch` | SuperLeiyan | PC5 0037 (`b3a975bf…90cd13`) | `e9c3dd3a662f960c2a3a76056a1778bcb678fae66fe424f17649e963e82a4921` |
| `0010-upstream-14f106e-set-dualsense-to-compatible-vibration-m.patch` | Jonathan Litten | upstream `14f106e043098c542e0b14707c8483c7fc1c4869` (#695), cherry-pick, context only | `4e230751bab61b11cc38cd76cf452eb3741b72245ce816fad540db2f1d1c4f48` |
| `0011-ps5steam-input-stick_deadzone-trigger_deadzone-and-r.patch` | sysophelper | own | `023026935e0b9f6de25ac506222e4b0be25e4017a428798a839b5f3711ca4cbb` |
| `0012-ps5steam-the-dead-zones-and-rumble-strength-on-the-g.patch` | sysophelper | own | `5c97a173497205200bbd3bfd0ccd143b95670cd78410eab84f497f8358957132` |
| `0013-ps5steam-log-scePadSetVibrationMode-s-result.patch` | sysophelper | own | `ffeeec89af90e8b9a40e69e45fc7846e73b5e85855fb39ad28563e17894d294b` |
| `0014-ps5steam-dnsapi-without-its-resolver-reports-it-no-c.patch` | sysophelper | brings in byte for byte Wine 0919 from PC5 0021 (`02a524f9…013fed`; 0919 `87cad6d8…054124b`) | `e298b8b5afe3d548c4b8305510cb8ec9265e28bc34af7a96c6013b90fe28c133` |
| `vkd3d-proton/0001-vkd3d-Feature-level-12_0-with-tiled-resources-tier-1.patch` | (PC5) | PC5 `patches/vkd3d-proton/0001`, byte for byte | `e7c50f485b42506098c371af7a3c283ceafeb7f5a0450d4cc935e85c3ee6772a` |

Wine series: **95** patches (92 in `.3` + 0490, 0491, 0919), SHA-256 `a56c88b70776a7ec11e0b44820dc46b244586cc39b195330552508557e1582f3`.
The whole series (upstream 0001 + 0001–0014) applies with `git am` onto v0.2.0 `644e32e` (also checked in a separate clone).

## 3. Artifacts and checksums (2026-10-28)

| Artifact | SHA-256 | Notes |
| --- | --- | --- |
| `eboot.bin` (title PPSA99995) | `9ad8a6b629cd110173b3cf9bf6cfa795751588ee8096ac3e622aa1d539deef71` | build id `ed7350b9bea03cc1813d2f0a108d9613a0ea0225`; two builds identical |
| `x86_64-unix/winedmo.prx` (new) | `15cfe4e84b03c4b43c7c65cfde26b82e103d623ab41592774cbf03c05269bec8` | 17,180,211 B |
| `x86_64-unix/winegstreamer.prx` (new) | `c7c9f5278346446ca327ed4079d245ad9ecf64a6b70d6c83af0c20235c08c431` | 19,075,681 B |
| `x86_64-windows/winegstreamer.dll` (new) | `0fee2125d0ec5ae0540ce0c0ec5ac98d57927ff8e94647e25c78ce22d154d257` | 397,312 B |
| `i386-windows/winegstreamer.dll` (new) | `cce4df88f9a718f97b80f41a25f42af487afed884991336a49d836e5fc388ed1` | 454,670 B |
| `x86_64-windows/dnsapi.dll` | `3aa3924a36f9617c34ece42aa4bc3af999d706a11683e7f1cf3ce6e818d12cb5` | 409,406 B (unstripped, like ntdll) |
| `i386-windows/dnsapi.dll` | `ff49a311cc73a64ac15f0ad2c0b4e2e8ddfd84e01b203aa49cc833e599bbe747` | 343,906 B |
| `ntdll.prx`, `xinput1_3.prx`, PE `ntdll`/`xinput1_3`/`wow64win` | as in `.3` (byte for byte) | `UPSTREAM.json wine_ps5.modules_sha256` |
| package `ps5steam-runtime-0.2.0-ps5steam.4.zip` | `88ac7fac1b0120dee60f0bc112d168806b103940a6c619378f8b53efea6943b7` | 2,333 files, 601,603,728 B (zip 235 MB); manifest `65dc4516f05305cac257948383dff5a8dd815051b44366a7b4b2d48c23db3ce8` |
| template `ps5steam-template-0.2.0-ps5steam.4.zip` | `c68a6b505d733017bbe8fd7abcd7fd5ec0d7531851b74618e97fd6ce996b9991` | 1,918 files (1,856 from `.1` + 66, 4 replaced: `d3d12`/`d3d12core`), 369 MB; reproducible |

Capabilities in the manifest: `return, exit, stick_keys, dualsense, library128, vkd3d, deadzone, media, dotnet`
(the app derives `wine_debug` from the `0.2.0-*` version). Artifacts: `.toolchain/runtime/package/0.2.0-ps5steam.4/`,
`.toolchain/runtime/template-build/`. The `.3` package, the `.3` template and the `.3` lock
(`.toolchain/runtime/package/0.2.0-ps5steam.3/UPSTREAM-0.2.0-ps5steam.3.json`) stay for rollback.

Build order: `runtime_build.py verify` → `title` → `wine-ps5` → `components` → `template-overlay` → `package`
(logs: `logs/runtime04/`).

## 4. Host trials

- **Title**: the fork's host tests in `build-title.sh` pass, including the new ones: `game profile … dead zones and rumble strength`,
  `wine display … dead zones and rumble strength`; `eboot.bin` imports `scePadSetVibrationMode`, contains the strings
  `PW_WINE64 pad vibration_mode=%d rc=%d` and `PW_WINE64 input tuning …`. Second build: the same checksum.
- **Wine PS5** (`wine-ps5`): 95 patches; `wine ps5 patch series passed: 95 patch(es)`, the dmem, DualSense, sink,
  display, pad tests pass. PRX report: `winedmo` and `winegstreamer` — `unresolved=none errors=none title_unbound=none
  webkit_unbound=none raw_syscalls=none`, `needed=ntdll.prx,libSceLibcInternal.sprx,libkernel.sprx`, data import only
  `__stderrp`. FFmpeg `config.h`: `CONFIG_GPL 0`, `CONFIG_NONFREE 0`, `CONFIG_VERSION3 0`, `FFMPEG_LICENSE "LGPL version
  2.1 or later"`. The media modules and `winegstreamer.dll` **byte for byte** as in the independent build by the video agent;
  the other shipped modules byte for byte as in `.3`.
- **mftest** (`scripts/codecs_build.py media-host-test`, the template's host Wine, the same bytes of `winegstreamer.dll`
  and `prefix-media.reg`): `media` OK **60 frames, 96,256 samples**; `nv12`, `webm` (VP8/Vorbis), `x86` (32-bit through
  WoW64) — the same; `dmo` (with `DisableGstByteStreamHandler`) OK 60 / 97,280; the `nofile` and `noreg` controls — error
  `0xC00D36C4` (both elements needed).
- **Console code on real artifacts** (`tests.test_runtime_build.Runtime04Artifacts`, harness
  `src/runtime_prospero.c`): package manifest accepted (capabilities 3951), full check of the unpacked package 0 errors;
  prefix from the `.4` template; a prefix from the `.3` template refreshed to `.4` gets `winegstreamer.dll`, VKD3D,
  `Microsoft.NET`, keeps its `system.reg`, and merging `prefix-media.reg`/`prefix-dotnet.reg` gives rc 0, the second
  time 1 (once), 30 registrations of `winegstreamer.dll`, the `NDP\v4\Full` key, without `WINEBUS`; keys the same as in a fresh `.4`.
- **Rollback**: `runtime_deploy.py --dry-run` accepts the `.4` sources and (with `--lock` `.3`) the `.3` sources.
- **Unit tests** (without the full `make test`): `test_runtime_build` 68 (including `Runtime04` and `Runtime04Artifacts`),
  `test_runtime_prospero` 37, `test_runtime04_pad` 4, `test_codecs_build` 31 (1 skipped: no MinGW on the Mac),
  `test_runtime_deploy` 27, `test_runtime_launch` 9 — all OK.
- **Final gate** (2026-10-28): full `make test` **1405/1405** (1 skipped: no MinGW; 2049 s, log
  `logs/runtime04/make-test-gate.txt`), `make service-check` 83/83, app build `71001395d54d`.
- **Reproducibility**: a second `title`, a second `template-overlay` and a second `package` gave the same checksums.

## 5. Deployment (tomorrow, only on command) and rollback

Final order (2026-10-28, after the final gate):

0. Before deployment: the app on the console **closed** (no game or prospero-win session in progress); the user's consent
   to the upload. Commands connecting to the PS5 — with the system Python (`/usr/bin/python3`).
1. **Runtime `.4`**: `make deploy-runtime DEPLOY_ARGS=--dry-run`, then `PS5_HOST=$PS5_HOST make deploy-runtime`.
   Runtime ~670 MB (2,345 files), template ~369 MB (1,919 files, new directory `template/0.2.0-ps5steam.4/`).
   The `winedmo.prx` added manually on 2026-10-27 (`830b7a0e…`, FFmpeg 8.1.1) is overwritten by the version from the package.
2. **App**: `/usr/bin/python3 scripts/native_app.py update --host $PS5_HOST` with the build from the final gate
   `71001395d54d` (journal `PROGRESS.md` 2026-10-28) — pad mode, profile record v7, merging `prefix-*.reg`, D3D12;
   up to two payload versions according to `docs/DEPLOYMENT.md`. Without the new app the old prefixes will not get the video
   and .NET registries.
3. **Console trials** — §6, in order (video → .NET → pad → D3D12 → dnsapi → regression).
4. Runtime rollback: `/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock
   .toolchain/runtime/package/0.2.0-ps5steam.3/UPSTREAM-0.2.0-ps5steam.3.json` (details:
   `docs/DEPLOYMENT.md`, “Runtime update 0.2.0-ps5steam.3 → 0.2.0-ps5steam.4”); app — the previous build
   from `dist/known-good/`.

Diagnostics on the console (`/data/prospero-win/logs/session-N.log`, FTP 2121): `PW_WINE64 pad vibration_mode=2 rc=0`,
`PW_WINE64 input tuning stick_deadzone=… trigger_deadzone=… rumble=…`, no `pw_wine_dl: cannot open … winegstreamer`
/ `… winedmo`, no `class {…} not registered`; in the app log `runtime.stage 403` (prefix refresh) and `855`
(media 0/1, dotnet 4/5).

## 6. Console trials (one question = one check)

Video
1. Does Car Mechanic Simulator 2018 (Epic) play the tutorial video without the message “check your system video codecs”?
2. Is sound audible in this video?
3. Is the video smooth (no noticeable stutter or audio/video desync)?
4. Does the CMS 2018 session log contain no `pw_wine_dl: cannot open` for `winegstreamer` or `winedmo`?
5. Does the app log at the first CMS 2018 start have `runtime.stage 855` with value 0 (media merged), and at the
   second start 1?
6. After exiting CMS 2018, does the app return to the launcher without hanging?

.NET / Mono
7. Does Brothers: A Tale of Two Sons launch with Wine Mono from the package (without `*-api`) as on `.3`?
8. Does the Brothers session log contain no `LoadLibraryShim error reading registry key for installroot`?

Pad
9. In an XInput game with rumble (Xbox mode, profile without tuning), does the pad vibrate?
10. Does this game's session log contain `PW_WINE64 pad vibration_mode=2 rc=0`?
11. With “Rumble strength” („Siła wibracji”) at 30 % (the “Controls” („Sterowanie”) editor), is the rumble clearly weaker than with “As in game” („Jak w grze”)?
12. With a stick dead zone of 30 %, does a slight stick tilt do nothing?
13. With a stick dead zone of 30 %, does a full tilt still give maximum movement?
14. Does the session log contain `PW_WINE64 input tuning stick_deadzone=30 …`?
15. Does Trine 2 without a manual choice show “Automatic: Xbox pad” („Automatycznie: pad Xbox”) in the profile?
16. In Trine 2, does the right stick steer according to the tilt (not stuck “left”)?

D3D12
17. Does a game requiring DX12 (if there is one in the library) reach the menu with an image?
18. After exiting this game, does the app return correctly, and does the log have no `vkd3d`/`dxgi` errors when creating the device?

dnsapi
19. Does a game or launcher that previously crashed in `dnsapi`/`GetAdaptersAddresses` now start without an access violation?

Regression (games working on `.3`)
20. Does Euro Truck Simulator 2 start and drive as on `.3`?
21. Does art of rally start and work as on `.3`?
22. Does Mini Thief start and work as on `.3`?
23. Does a game installed anew on `.4` (new prefix from the `.4` template) start?

## 7. Open issues

- The editor patch (`.local/runtime04/app/ui-tuning-rows.patch`: rows “L2/R2 dead zone” („Martwa strefa L2/R2”) and “Rumble strength” („Siła wibracji”))
  **applied** in the final gate 2026-10-28 (build `71001395d54d`).
- Wine Mono in the package lacks 156 links from the archive (facades `lib/mono/4.0`/`4.5` to the GAC, msbuild/xbuild tools)
  — just like the copy on the console; should a .NET game not find an assembly from `lib/mono/4.5`, materialize the links as
  copies (+~55 MB).
- VKD3D-Proton linked against `msvcrt` (release: UCRT, like PC5) — watch for D3D12 games crashing in the CRT.
- Two prefixes on the console (`epic-71`, `steam-1190000`) have `DisableGstByteStreamHandler=1` from the 2026-10-27 trial; on the host
  it works with and without it — decision after trial 1–3.
- H.264 decoding performance and memory on the console unknown (media modules ~36 MiB, loaded at the first video).
- `scripts/codecs/Dockerfile.media` builds on the `ps5steam-runtime-wineps5:1` image (the image stays; `.4` uses `:2`).

## 8. Order for the morning (final, final gate 2026-10-28)

On the host: app `71001395d54d` (`dist/PPSA99587`, pad tuning rows in the editor, .NET note), runtime `.4`
— package `88ac7fac…43b7`, template `c68a6b50…9991`, `eboot.bin` `9ad8a6b6…ef71`. Console untouched
(still `26b2e3cc0259` + runtime `.3`).

a) **With the user's consent and with the app closed**: `make deploy-runtime DEPLOY_ARGS=--dry-run`, then
   `PS5_HOST=$PS5_HOST make deploy-runtime` (runtime `.4` + template `.4`; system `/usr/bin/python3`).
b) **App update** with the new build: `/usr/bin/python3 scripts/native_app.py update --host $PS5_HOST`
   (`71001395d54d`; up to two payload versions, `docs/DEPLOYMENT.md`). First (a), then (b): the new app merges
   `prefix-media.reg`/`prefix-dotnet.reg` only when the runtime has the `media`/`dotnet` capabilities.
c) **Console trials** — one question = one check, order as in §6:
   1. CMS 2018 — tutorial video (items 1–6). **Decision on `user.reg.pre-winedmo`:** do not restore the whole
      file before the trial (it would revert the `HKCU` changes since 2026-10-27, including Unity game settings stored in the registry).
      First a trial with the current value `DisableGstByteStreamHandler=1` in `epic-71` (host: the `dmo` path also decodes,
      60 frames). Then, optionally, remove **only** this value from `user.reg` in `epic-71` and `steam-1190000` and repeat
      item 1 — this is the path of fresh `.4` prefixes; if the video does not work without the value, the value goes back, and the result goes
      into `PROGRESS.md`. Restoring `user.reg.pre-winedmo` only on an explicit command.
   2. Brothers: A Tale of Two Sons with Wine Mono from the package (items 7–8).
   3. Rumble in Xbox pad mode (items 9–10).
   4. From the “Controls” editor: stick dead zone, L2/R2 dead zone and rumble strength (items 11–14).
   5. Trine 2 — automatic mode = “Automatic: Xbox pad”, right stick correct (items 15–16).
   6. A D3D12 game, if there is one in the library (items 17–18).
   7. dnsapi — game/launcher without an access violation (item 19).
   8. Regression: ETS2, art of rally, Mini Thief, a game with a new `.4` prefix (items 20–23).
   Results: journal `PROGRESS.md`; item 68 to be ticked only after items 1–3 on the console.

**Rollback to `.3`** (on a regression in items 20–23 or a game start failure):
1. App closed; `/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock
   .toolchain/runtime/package/0.2.0-ps5steam.3/UPSTREAM-0.2.0-ps5steam.3.json` (first with `--dry-run`).
2. App `71001395d54d` also works with `.3` (pad tuning, registry merging and D3D12 depend on the capabilities
   from the manifest), so it usually stays. App rollback (to `26b2e3cc0259` — a copy of the package from the console is already in `dist/known-good/26b2e3cc0259/` (8 files, `SHA256SUMS`);
   older copy: `dist/known-good/aa8e246c67e2/`; `native_app.py update`)
   only on its own error; the older app rejects game profiles saved as v7 (with pad tuning,
   `profile.stage 4`) — then that game's profile has to be set up again.
3. Prefixes merged in `.4` keep the registry entries (harmless on `.3`); the first game after rollback refreshes
   `drive_c/windows` from the `.3` template (`docs/DEPLOYMENT.md`, “… and rollback”).
4. An entry in `PROGRESS.md` (what, why, build/runtime after rollback).
