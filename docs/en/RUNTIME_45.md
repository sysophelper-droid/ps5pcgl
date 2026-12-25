# Runtime 0.2.0-ps5pcgl.45 — Steam Online

[Polska wersja](../RUNTIME_45.md)

Changes from [version .44](RUNTIME_44.md) for app 1.5.0. Built on 25 December 2026 in one pass, without a reproducibility comparison. Console checks remain pending.

## 1. App contract

| Patch | Manifest capability | Behaviour |
|---|---|---|
| 0164 | `debug_registers` | Wine 1307 enables Dr0–Dr7 emulation with `PW_DEBUG_REGS=1` only for the CEG process tree. |
| 0165 | `steam_online` | The title waits for the required Steam process and handles notifications and L3 + R3 responses. |
| 0166 | `steam_online` | Only title status records reach the log during an online game. |

The runtime also needs `child_processes`. The app reads both new flags from the installed manifest separately from the full 32-bit mask. Version .44 has no online option.

## 2. Readiness

Only the `ps5pcgl/steam-host.ready` path in `PW_HELPER_READY` requires acknowledgement. Before starting the helper, the Wine thread opens the channel for the current prefix. The title requires a working child process hook, successful helper status and a return value of 1 from `pw_online_ready`. The timeout is 90 s or 120 s with CEG. Process exit, timeout or malformed responses abort launch. Diagnostics use status and stage codes. Other helpers remain optional.

[Dependencies](DEPENDENCIES.md) covers the channel and Wine patches 1034 and 1059 from Playden. After a Wine change rebuild all of ntdll using the [runtime procedure](RUNTIME_BUILD.md).

## 3. Verification and rollback

Run `tests.test_runtime45`, `tests.test_runtime_prospero`, `tests.test_runtime_launch` and `tests.test_steam_online`. Check the series in both orders and the package once pinned. On console check offline launch, refusal after interrupted sign-in, an invitation, CEG, tile return and session removal. Back up saves before testing Steam Cloud.

Before reverting to .44 disable saved sign-in and select offline. These commands require a retained .44 package and deployment approval.

```sh
python3 scripts/runtime_deploy.py --host "$PS5_HOST" --dry-run --lock ".toolchain/runtime/package/0.2.0-ps5pcgl.44-in-title/UPSTREAM-0.2.0-ps5pcgl.44.json"
python3 scripts/runtime_deploy.py --host "$PS5_HOST" --lock ".toolchain/runtime/package/0.2.0-ps5pcgl.44-in-title/UPSTREAM-0.2.0-ps5pcgl.44.json"
```

## 4. Package

Compared with .44, `ntdll.prx` and the title program changed. The Windows template has the same files.

| File | SHA-256 |
|---|---|
| `ps5pcgl-runtime-0.2.0-ps5pcgl.45.zip` | `c42946a0f262793b6527598fb8a352a6f77c100e39fbc8a2f66eb416816bbfad` |
| `ps5pcgl-template-0.2.0-ps5pcgl.45.zip` | `91a3632de36e40c5b84a82d129800b04d479b2a65d4f1c9a287fe7bc3978f41a` |
| `ps5pcgl-runtime.json` | `3d2ab584b17915d8871adc46d58f40ca3156ea58101418340d1606b4369d9835` |
| `pw.bin` | `513d294010120111563d225f85a26e71775ac56d4480ade37576fe58c4064692` |
