# Runtime `0.2.0-ps5steam.7` — MCI videos (A.D. 2044) and a screenshot block that loads

[Polska wersja](../RUNTIME_07.md)

Status: 2026-10-30, **built and checked on the host, not deployed**. The console runs `0.2.0-ps5steam.6` (works; GRIP a
whole race without a crash) — `.7` goes out with the user's consent; rollback to `.6` in §4. Full description of `.6`:
[RUNTIME_06.md](RUNTIME_06.md). The app ↔ runtime contract is **unchanged** from `.6` (§0 there): no new capability or
profile key, the app does not change.

## 1. Changes from `.6`

| Fork patch | What | SHA-256 |
| --- | --- | --- |
| `0025-ps5steam-MCI-AVI-plays-to-the-length-it-reports-Wine.patch` | Wine patch **0923** (`mciavi32`) + `build_wine_ps5.sh` builds `mciavi32.dll` (i386, x86_64) | `cd7f09664b27f53abf261d2cb11bd6bf3097cd69572e5106bbb04ebcb5f840b4` |
| `0026-ps5steam-load-the-capture-modules-before-the-data-gr.patch` | `pw_hid_ps5_preload` also loads `libSceShare` and `libSceScreenShot` before the `/data` grant | `357bfda8f8e350b1d21308e15d4a987d7fb58e29b7e33f509f08bb6c48d7a0f3` |

Author of both: sysophelper. Wine series: **101** patches (`.6`'s 100 + 0923), SHA-256 `a4493c33b0564fa06008c89ccb42d23fbae70ad7e5f8428cfd96e39a2218c8e2`.

### 0025 / Wine 0923 — A.D. 2044: "no multimedia drivers installed"
Diagnosis from the `+mci,+mciavi` log (`logs/ad2044/run3-session-5.log`): the game sends `MCI_PLAY` (device 6, flags 0x0d
= `MCI_NOTIFY|MCI_FROM|MCI_TO`, from 0 to 2095), Wine returns `0x11a` = `MCIERR_OUTOFRANGE`. `INTRO0.AVI`: avih
`dwTotalFrames` = 2095, strh vids `dwLength` = 2086, 2086 frames in the index. In Wine `MCI_STATUS_LENGTH` returns
`mah.dwTotalFrames` (2095, `info.c`), while Play/Seek/Step refuse a frame > `dwPlayableVideoFrames`, which
`MCIAVI_GetInfoVideo` cuts to the indexed frame count (2086) — Wine contradicts itself.

Fix: `MCIAVI_ClampToPlayable` — a target frame **greater than `dwPlayableVideoFrames` but not greater than
`mah.dwTotalFrames`** becomes `dwPlayableVideoFrames`; past `dwTotalFrames` it is still `MCIERR_OUTOFRANGE`, a file whose
counts agree is unchanged. It covers Play (`MCI_TO`), Seek (`MCI_TO`) and **Step** (consistently: a seek and a step to the
same position give the same result; otherwise a game stepping to the reported length would get the same error).
Safety of `dwPlayableVideoFrames` as the end: it is the end Play already uses without `MCI_TO` (`dwToFrame =
dwPlayableVideoFrames`); the player stops at `dwCurrVideoFrame >= dwToVideoFrame` (`<` in the frame loop), and
`MCIAVI_PaintFrame` paints the last indexed frame for a position ≥ `dwPlayableVideoFrames` — no read past
`lpVideoIndex`. Upstream Wine (master, 2026-10; the latest end-position changes, Akihiro Sagawa `e2705a12`, `0380c732`,
`ab0624ba`, 2026-03, are already in 490f6d5) has the same checks; nothing in bugzilla — our own fix.
`mciavi32.dll` loads from `win/wine/lib/wine/<arch>-windows/` (the builtin of the library folder wins over the prefix's
copy in `system32` — confirmed on the host with `+loaddll` too); the template does not change.

### 0026 — the screenshot block (0024) really works
`.6`'s log on the console: `capture off share=0x80020063 init=0xffffffff prohibit=0xffffffff screenshot=0x80020063
disable=0xffffffff active=0 gate=default` — after the `/data` grant the system does not load the modules (the same
`0x80020063` the keyboard had before it was loaded early; the app on the PS5 confirmed the same). `pw_hid_ps5_preload`
(`wine64_main.c`, before `open_library`) now loads all 4 modules of the table — keyboard, mouse, `libSceShare` (0x010F),
`libSceScreenShot` (0x009C) — with `sceSysmoduleLoadModule` only (no Initialize), with a `PW_WINE64 hid preload <name>
id=… status=… handle=…` line for each. `load()` in `pw_capture_ps5_off` later takes the handle
(`sceSysmoduleGetModuleHandleInternal`). The rest of 0024 is unchanged (on by default, a thread of its own, off with
`PW_CAPTURE_OFF=0` / the `capture-on` file, Permit/Enable at the game's end — [RUNTIME_06.md](RUNTIME_06.md) §1).

## 2. Artifacts and checksums (2026-10-30)

| Artifact | SHA-256 | Notes |
| --- | --- | --- |
| `eboot.bin` | `40a64f0446e48f157ccec92407ae69cf3faf93547d6c81180ccaa48a7313dffb` | 168 457 B, build id `e12f6484c2b357225f02c1cd4f7d3263491de570` (`.6`: `af059577…0ef1`); dynamic imports as in `.6` |
| `x86_64-windows/mciavi32.dll` (**new in the package**) | `ea6ad534579bbe4eb4366e9d8af948e1ee15a6eb2538322610e9d464502a76d8` | 413 627 B, unstripped (as `dnsapi`) |
| `i386-windows/mciavi32.dll` (**new in the package**) | `0fc45cc3283c34acc617e76aae13268874ff179a048853c97efeb866a959a702` | |
| other Wine modules (34) | as in `.6` | byte for byte |
| package `ps5steam-runtime-0.2.0-ps5steam.7.zip` | `92cea7e5cbfdb5b600ea65be081772498835673745e8b743f9d786ae7570e54e` | 243 289 457 B (628 726 923 B unpacked); manifest `25c64fa933f67c2912a6a0a13614626a885346cd7eb1369d8da5d8bcce56de7d` |
| template `ps5steam-template-0.2.0-ps5steam.7.zip` | `e5fec8efec26fdf5bde0df054568434555560dcd81dc33a1db00e54e73fe80a1` | 1 918 files (content as `.6`, new version) |
| lock `UPSTREAM-0.2.0-ps5steam.7.json` (in the package folder) | `b522fd783a44e1e77ec571676ad904b83a882eb94f905a1f1bfa7c030ebacc64` | |
| `mcitest.exe` + `mismatch.avi` (host check) | `.toolchain/runtime/probes-0.2.0-ps5steam.7/SHA256SUMS` | `scripts/mcitest/` |

Reproducibility: two title builds (same checksum), two `wine-ps5` (the same 36 modules), two `template-overlay`, two
`package` — identical checksums. The `.6` artifacts (package `8c44479e…0daf`, template `522c89b7…013c`, lock) and `.5`
untouched; the `.6` build inputs: `.toolchain/runtime/archive/0.2.0-ps5steam.6-build/`.

## 3. Host checks

- `scripts/mcitest` (`make_avi.py`: an 8×8 AVI with avih `dwTotalFrames` 12, strh `dwLength` and index 10; `mcitest.c`:
  open, `MCI_STATUS_LENGTH`, seek/step/play to the length, to length + 1 and to the indexed frames; `wine-check.sh`: the
  template's host Wine with the `null` graphics driver). **Control** (the host Wine's mciavi32, no 0923): length 12,
  seek/step/play to 12 → `0x11a` (A.D. 2044's error reproduced). **With 0923** (this build's x86_64 `mciavi32.dll` mounted
  over the host's copy, `+loaddll` confirms the builtin from the library folder): every check passes — to 12 accepted, to
  13 still `0x11a`, a waited play ends cleanly (`mcitest ok`).
- Title: the fork's tests in `build-title.sh` pass; `test_pw_hid_ps5` (Mac, clang) OK.
- Wine PS5: `wine ps5 patch series passed: 101 patch(es)`, dmem/DualSense/sink/display/pad tests OK.
- Project tests: `tests.test_runtime07` (lock, 0923 inside 0025, only `mciavi32` changed vs `.6`, preload, the AVI with
  disagreeing headers; `MCITEST_WINE=1` — control and fix under the host Wine), `tests.test_runtime06` (`.6` against its own
  lock), `tests.test_runtime_build`, `tests.test_runtime_deploy`, `tests.test_runtime_prospero` — results in the report.
- `runtime_deploy.py --dry-run` (no console): the `.7` sources (2 360 + 1 919) and, with `--lock …/UPSTREAM-0.2.0-ps5steam.6.json`, `.6`.

## 4. Deployment (with the user's consent) and rollback

1. App closed, `/usr/bin/python3`: `make deploy-runtime DEPLOY_ARGS=--dry-run`, then `PS5_HOST=$PS5_HOST make
   deploy-runtime` (from the main tree; `--transport auto` / `TRANSPORT=http`). Sent: `eboot.bin`, 2 × `mciavi32.dll`, the
   manifest, patch sources; the `.7` template is a new folder (~369 MB, content as `.6`).
2. The app does not change.
3. **Rollback to `.6`**: `/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock
   .toolchain/runtime/package/0.2.0-ps5steam.6/UPSTREAM-0.2.0-ps5steam.6.json` (first `--dry-run`) — restores `.6`'s
   `eboot.bin`, the release's `mciavi32.dll` and the `.6` template. Profiles and `capture-on` files unchanged. A `PROGRESS.md` entry.

## 5. PS5 trials (one question = one check)

A.D. 2044 (GOG)
- F1. After the start, does the intro video (`INTRO0.AVI`) play instead of the "no multimedia drivers" message?
- F2. Does the video reach its end (the last ~9 frames without an indexed picture are a fraction of a second) and the game go on (menu)?
- F3. Does the session log (with `[debug] winedebug = +mci`) show `00000000` instead of `0000011a` for device 6's `MCI_PLAY`?

Screenshots and recording (0024 + 0026; no `capture-on` file, no `PW_CAPTURE_OFF` in the profile)
- Z1. Does the log have `PW_WINE64 hid preload libSceShare … handle=<≥0>` and `… libSceScreenShot … handle=<≥0>`, and at the game's start `PW_WINE64 capture off … active=1 gate=default` (with which `init=`, `prohibit=`, `disable=`)?
- Z2. In the game: does Create (short, then Create + △ / Options + Create) **not** save a screenshot? What shows (nothing, a notice, the Create menu)?
- Z3. In the game: is saving a video clip from the Create menu **not** possible?
- Z4. In the game: is saving the recent gameplay from the Create menu **not** possible?
- Z5. With the file `/data/prospero-win/capture-on` (or `[debug] env = PW_CAPTURE_OFF=0`): does the log have `capture unchanged gate=file` (`env`), and does Create save a screenshot again?
- Z6. After leaving the game: does the log have `capture on permit=0 … enable=0`, and does Create in the system take screenshots again?

Regression
- R1. Do GRIP and a game in Xbox mode start and work as on `.6`?
- R2. Do the USB keyboard and mouse work as on `.6` (the preload now loads 4 modules)?

## 6. Confidence and risks

- **A.D. 2044 (0923): high** that `MCI_PLAY` goes through (the error reproduced and removed on the host with the same
  `mciavi32.dll`). Unknown: whether the video then shows (Cinepak through `msvfw32`/ICM, the MCI window in the PS5 driver)
  and whether the other `Bad uDeviceID` lines of the log stop the game — then the next log `+mci,+mciavi,+msvideo`.
- **Screenshots (0026): medium** that the modules load (the keyboard's mechanism, confirmed on the console); **unknown**
  whether the system accepts Prohibit/Disable from a fake-signed title — `prohibit=`/`disable=` will tell (Z1). The game's
  start does not depend on the result (a thread of its own). Loading `libSceShare`/`libSceScreenShot` without Initialize at
  every title start — low risk.

## PS5 trial results (2026-11-01)

Deployed with app `4410b01e5859`. F (A.D. 2044 — intro), Z (screenshots and recording blocked in game, working again after it; `sceScreenShotDisable` is effective, `libSceShare` has no effect), R1–R2 (GRIP, USB keyboard and mouse in game) — **passed** (user).
