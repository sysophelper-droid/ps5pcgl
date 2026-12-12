# Steam2 stand-in (`steam.dll`) — since 1.1.6

[Polska wersja](../STEAM2.md)

Steam games from before 2008 use the old **Steam2 API**: the program loads `steam.dll` from the Steam client folder
(`LoadLibraryA("steam.dll")`) and fetches its functions with `GetProcAddress`. Example: Shadowgrounds (Steam 2500, a 2006
build) — the encrypted `Shadowgrounds.exe` (`.text`/`.rsrc` sections, only `kernel32.dll` imported) calls `SteamStartup`,
`SteamIsAppSubscribed`, `SteamCleanup`. Without `steam.dll` the game shows "failed to find steam", with an empty DLL "problem
accessing steam". Console trial 2026-11-15: a hand-built stand-in started the game, playable (with DXVK,
[GAME_PROFILES.md](GAME_PROFILES.md) 2d).

## 1. The library

Source: `pe_helpers/steam2/steam2.c` (own code, GPL-3.0-or-later; [pe_helpers/README.en.md](../../pe_helpers/README.en.md)).
x86, no CRT and no imports, no state. Exports (all `__cdecl`, result 1 = success, `TSteamError` cleared):

| Function | Answer |
| --- | --- |
| `SteamStartup(mask, err)`, `SteamCleanup(err)`, `SteamClearError(err)` | success |
| `SteamIsAppSubscribed(app, *sub, *pending, err)`, `SteamIsSubscribed(…)` | `*sub = 1`, `*pending = 0` |
| `SteamIsLoggedIn(*in, err)` | `*in = 1` |
| `SteamGetCurrentEmailAddress(buf, size, *len, err)` | empty text, length 0 (the address is unknown — no data, not a made-up value) |
| `PS5PCGL_STEAM2_STANDIN` (data) | marker `ps5pcgl-steam2/1` — the file is ours |

`TSteamError` = `{int eSteamError, eDetailedErrorType, nDetailedErrorCode; char szDesc[255];}`. The entry point `DllEntry`
(`__stdcall`) returns 1.

## 2. Build (reproducible)

`python3 scripts/pe_helpers_build.py` — the pinned LLVM (`toolchain.lock.json`: Homebrew `llvm@18` 18.1.8, or
`PE_HELPERS_LLVM=<bin folder>`): `clang --target=i686-pc-windows-msvc -O2 -ffreestanding -fno-stack-protector -fno-builtin
-fno-ident` in an empty temporary folder, `lld-link /dll /nodefaultlib /entry:DllEntry /subsystem:windows /machine:x86
/Brepro /opt:ref` (no debug info; time stamp = hash of the image). The result goes into the generated header
`src/steam2_stub_data.h` (bytes, size, SHA-256 of the DLL and of the source) — the header is checked in, the app build needs
no Windows compiler. `--check` compares (0 identical, 1 differs, 77 tools missing — skipped).

Build 1.1.6: `steam.dll` **2560 B**, SHA-256 `d65ce0c818b0bdb11e3b7a99ebf0ffa2fef024b2ac1286add1bf2247b5dca376`.

Test `tests/test_pe_helpers.py`: the header matches the source (SHA-256), an i386 DLL without imports with every export and the
marker; with the LLVM present a rebuild gives identical bytes (otherwise the test is skipped).

## 3. At the game's start (`src/game_launch.c` `steam2_standin`)

Only **Steam** games (`prepare_locked`), **32-bit** (`p->arch == 32`), after the prefix is prepared (stage 7, after "Reset
Windows"). Best effort — it never blocks the start.

1. The game has its own `steam.dll` (any letter case) in the start file's folder or the working folder → nothing is written;
   our file in the prefix (when there) is removed (a copy in the working folder would lose to the system folder).
2. `<prefix>/drive_c/windows/syswow64/steam.dll` identical byte for byte → no change.
3. A file without the `ps5pcgl-steam2/` marker (another program's), a link, a file > 256 KiB or a `steam.dll` in another letter
   case → **kept** (another program's file is never overwritten).
4. No file or an older build of ours (with the marker) → atomic write (temporary + `rename`, 0644).

Wine looks for `steam.dll` in the program's folder first, then in the system folder (`syswow64` for a 32-bit process), so a
game's own `steam.dll` always wins. Games that never load `steam.dll` see no difference. 64-bit games (Steam2 was 32-bit only)
and other providers (Epic, GOG, local) never get the file.

**Why the prefix and not a shared layer (M1):** the runtime's base layer is made from that version's template (sums from
`template.json`), and the redist pool (`/data/prospero-win/redist/windows/syswow64`) is shared by **all** games, GOG and local
ones too — there `steam.dll` would pose as a Steam client to games that do not ask for one, and only on runtimes with
`base_layers`. A file in the prefix concerns only the games that meet the conditions, works on every runtime, and in a thin
prefix the prefix's file wins over the layers anyway (Wine 1083) — a thin prefix keeps its own `drive_c/windows` folders.
A refresh of the prefix from the template or "Reset Windows" may remove the file — it comes back at the next start.

Diagnostics `runtime.stage 888`: 1 written, 2 already there, 3 the game has its own `steam.dll` (ours removed), 4 another
program's `steam.dll` kept; `runtime.failed 888` = errno. No names or paths.
