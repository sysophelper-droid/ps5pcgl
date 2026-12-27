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

Compared with .44, `ntdll.prx`, the title program and `pw_child.elf` changed. The Windows template has the same files.

| File | SHA-256 |
|---|---|
| `ps5pcgl-runtime-0.2.0-ps5pcgl.45.zip` | `ecb7bfd5beeb60064d4e5234f7dd5c4f860804529683dc29399ab9203104f424` |
| `ps5pcgl-template-0.2.0-ps5pcgl.45.zip` | `91a3632de36e40c5b84a82d129800b04d479b2a65d4f1c9a287fe7bc3978f41a` |
| `ps5pcgl-runtime.json` | `0239ad1956d12af55ab07de869f88d9a889b06fd0409fd74c2058b6ef4159583` |
| `pw.bin` | `513d294010120111563d225f85a26e71775ac56d4480ade37576fe58c4064692` |

The release archive in `dist/release/runtime-0.2.0-ps5pcgl.45/` is 385,416,791 bytes. It omits
`lapy.elf` and `pw.bin`. The intermediate ZIP in `.toolchain/runtime/package/0.2.0-ps5pcgl.45-in-title/`
still includes `pw.bin` and a different manifest. Both archives include `pw_child.elf`.
Replacing that file would change the release archive digest. `tests.test_runtime45` checks the pin
and verifies the bytes and contents of the local release ZIP when available.

## 5. Executables and issues #22, #23, #24 and #26

Cause: `lapy.elf` built with SDK v0.42 ended before it started on 14.x, because the SDK startup code knew kernels only up to 13.60. The app
got no rights to `/data` or the drives (Lapy 201, errno 54). Playden 0.14.0 and PC5 fixed it the same way.

From 1.5.0 the files marked "Yes" (except the development tools `hello`, `performance` and `native-probe`) are built with a separate SDK from
`toolchain.lock.json` → `payload_sdk`: revision `dfcd88c5`, firmware up to 14.42, built from source. `ps5.check_payload` checks at every
build that the finished file holds the 14.x kernel table. The app, the tile and `pw.bin` stay on their present SDK.
We have not tested firmware 14.00–14.42 on a console. A failed helper can limit features in a running title.

| File | How it starts | Depends on payload SDK startup code |
|---|---|---|
| `lapy.elf` | elfldr, separate app file | Yes |
| `presence.elf`, `tile_remover.elf` | elfldr, embedded in the app | Yes |
| `psfwd/launcher.elf` | elfldr, separate file and a copy embedded in the tile | Yes |
| `ps5pcgl-install-screen.elf`, `ps5pcgl-update-screen.elf`, `ps5pcgl-repair-screen.elf`, `ps5pcgl-reregister-screen.elf` | pldmgr, installation maintenance tools | Yes |
| `ps5pcgl-hello.elf` | TCP or pldmgr, diagnostic variants | Yes |
| `ps5pcgl-performance.elf`, `ps5pcgl-native-probe.elf` | pldmgr, development probes | Yes |
| `pw_child.elf` | elfldr, runtime child processes | Yes |
| `ntdll.prx.elf` | Wine module loaded in the child process | No |
| `eboot.bin`, `psfwd/eboot.bin`, `pw.bin` | native title programs, runtime host via LoadExec | No |

The older standalone PPSA99995 variant has its own `lapy.elf`. It is outside the in-title release.
Intermediate linker files and PRX libraries do not start as standalone payloads.
