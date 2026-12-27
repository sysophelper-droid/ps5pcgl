# Runtime 0.2.0-ps5pcgl.45 — Steam Online

[Polska wersja](../RUNTIME_45.md)

Changes from [version .44](RUNTIME_44.md) for app 1.5.0. Built on 27 December 2026 after two console trials, in one pass, without a reproducibility comparison. The hashes in section 4 describe this package.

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

### Second trial on 13.60

The application wrote the Wine table and handoff, and LoadExec reached the title. The original in-title PIE had 205 dynamic imports. The standalone title had 203. In both, only `openat`, `unlinkat` and `renameat` lacked a title provider. A null call fits the recorded signal 11 and zero instruction pointer. The launcher’s GPU shims do not carry over to a separately linked title.

Patch 0165 builds the six channel paths once below `<prefix>/drive_c/ps5pcgl`. It checks each directory with `lstat`, opens the final directory without following links and retains its device and inode for comparison before use. Native `open`, `unlink` and `rename` take absolute paths. New files use `O_EXCL`, `O_NOFOLLOW` and 0600. Reads reject nonregular files, multiple hard links and oversized data. PFS can report zero links. The original mutex and nonblocking input poll remain. These path operations still require stable ancestors during each operation.

### Further trials on 13.60: client startup

With the imports fixed the helper ended after 0.8 s (stage 226). While starting, `steamclient64.dll` asks for the GPU through `CreateDXGIFactory1`. The helper has no Vulkan (`winevulkan=d`), and DXVK’s DXGI then calls a null `vkGetInstanceProcAddr`. Both known client versions were affected.

The Steam helper now gets its own `WINEDLLOVERRIDES` with `dxgi`, `d3d8`–`d3d12`, `nvapi64`, `vulkan-1` and `winevulkan` off. Without that library the client assumes no GPU and continues. DLL rules from the game’s profile do not apply to it. The game and other helpers keep theirs.

From the start request until readiness the private log keeps selected helper lines as `PW_ONLINE child`: the loader’s numbered steps, `wine: …`, and `err` from the `module`, `process`, `seh` and `virtual` channels. Text from Valve’s client and the game is still discarded.

Result on 27 December 2026, OTXO on USB: two starts in a row, ready after 12.3 s and 8.2 s, and a normal game exit. That trial used a build with exception tracing. The package in section 4 has it off.

### Provider checks

`docker/runtime/build-title.sh` records the linked PIE’s dynamic imports and the exports of its SDK and local AGC stubs. After the container returns, `scripts/runtime_build.py title` checks the reports for PPSA99995, `--in-title` (PPSA99587 `pw.bin`) and `--control`. Missing reports, empty imports and symbols without providers stop the build. `libkernel_sys`, `libkernel_web`, WebKit and weak stub copies cannot satisfy title imports. The app’s GPU and CPU `eboot.bin` paths check the input PIE before SELF conversion. The CPU build does not inherit GPU shims.

| Source | Provider or check |
| --- | --- |
| 0164, Wine patch 1307 | The ntdll change adds no title source. Its memory, mapping, signal and synchronization calls use existing Wine code or SDK exports including `shm_open`, `ftruncate`, `mmap`, `munmap`, `mprotect`, `close`, `pthread_sigmask` and mutex operations. The title check covers the PIE, not every PRX. |
| 0165, channel and notifications | `libkernel.so` provides the file operations, `__error`, mutex lock/trylock/unlock, `kill`, `sysctl` and `sceKernelDlsym`. `libSceLibcInternal.so` provides the string and formatting functions, `getenv`, `exit` and `atexit`. `pw_helper_channel.c` and `pw_helper_notify.c` parse buffers without opening files. |
| Late lookups | `environ` and `sceKernelSendNotificationRequest` are present in the kernel stub. Missing environment stops helper setup. `title_notify` checks its function pointer. The liveness probe treats EPERM as unknown and consults the process state for zombies. |
| 0166, diagnostics | Fixed milestone formats pass the private filter and wait for the writer before the next startup step. The signal path keeps its direct fault record and takes no lock. Ordinary Wine and helper output stays filtered. |
| `pw_child.elf` | elfldr loads a payload with its own CRT. Check its imports separately against the payload SDK stubs selected by `DT_NEEDED` and keep the firmware CRT check. The trial ELF’s 74 imports matched `libkernel_web`, `libSceLibcInternal` and `libSceNet`. The CRT recognizes multiple kernel library names. |

### Reading a private session

The title emits `PW_ONLINE` records without names, paths, account data, process IDs or program output. The existing session header still identifies the matching launch. `begin=1` marks online startup. `channel=N` is zero or the opening errno. `request=1` precedes helper startup. `spawned=1` confirms a child Wine thread and `spawned=0` means spawn failed. `helper=N` is the helper result. `wait=N ms=M` uses 0 for no wait, 1 for exact readiness, 2 for a reported failure, 3 for timeout, 4 for exit and 5 for an invalid acknowledgement. The existing failure record `status=N stage=S` carries the validated host stage. `game=1` releases the image load. `end=N` distinguishes other (0), normal Wine exit (1), startup failure (2), close timeout (3) and refusal (4). A fatal signal can prevent an end record.

The launcher accepts only complete title records with a numeric sequence and the writer’s nine-digit fractional timestamp. Explicit host codes 1–13 take priority. A fault before `game=1` uses the last startup milestone. A later fault remains a game crash. Older logs without a trusted marker cannot locate an early title crash. See [the stage table and helper access audit](STEAM_ONLINE_INTEGRATION.md#title-startup-stages).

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
| `ps5pcgl-runtime-0.2.0-ps5pcgl.45.zip` | `e4da80cb2bbbeaa43fa125425ce3a31cf0839eb409f9f65874ed7584dc464224` |
| `ps5pcgl-template-0.2.0-ps5pcgl.45.zip` | `91a3632de36e40c5b84a82d129800b04d479b2a65d4f1c9a287fe7bc3978f41a` |
| `ps5pcgl-runtime.json` | `a52f56f013391bcaa64fe5c17e3173afc7506db740e553ac21dc3c0117b85cb1` |
| `pw.bin` | `b45fd7c210aca400c3a3c9b80f3f2c36211782b3f27d8f698a22d08b145312c2` |

The release archive in `dist/release/runtime-0.2.0-ps5pcgl.45/` is 385,421,237 bytes. It omits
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
