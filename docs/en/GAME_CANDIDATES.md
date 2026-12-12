# Candidates for the first games (task 39)

[Polska wersja](../GAME_CANDIDATES.md)

Generated: 2026-10-25 by `scripts/steam_candidates.py` (host preflight on a real account, credential from the Keychain via stdin, no SteamID/tokens/keys in the results).

The matrix **distinguishes file availability** (depot licence confirmed by a key, manifest downloaded and parsed) from **launch compatibility** (requires PE analysis — task 51, SteamStub — 52a, PS5 trials — 57). Hints about the engine/graphics API come solely from file names in the manifest.

## Account summary (aggregates)

| Measure | Value |
| --- | --- |
| Applications in the library | 337 |
| Games (type `game`) | 51 |
| Games with appinfo parsed by `steam_appinfo_parse` | 51 |
| Games with Windows depots selected by `steam_depot_select` | 51 |
| Single-player games (category 2) | 47 |
| CDN servers (HTTPS) | 16 (16) |
| `cell_id` from sign-in | yes |
| Managed memory after finishing | 0 B |

## Depot without a licence (DoD of task 41)

AppID 1091500, depot 1091501: account packages contain the depot: no; key request: **refused** (code -6, EResult 15); key buffer zeroed: yes.

## Matrix

| Game (AppID) | Windows size | Arch | Files | File availability | Steam API | Engine / API (file names) | Pad | Steam Deck | Launch compatibility |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Mini Thief (481870) | 19.0 MiB | any | 55 | available (key + manifest) | steam_api64 | GameMaker | full | no data | unknown — SteamStub: checked after download (task 51/52a) |
| OTXO (1608640) | 203.6 MiB | any | 22 | available (key + manifest) | steam_api64 | GameMaker | full | verified | unknown — SteamStub: checked after download (task 51/52a) |
| Kao the Kangaroo (2000 re-release) (2360020) | 257.0 MiB | any | 12 | available (key + manifest) | not detected | no hints | no data | playable | unknown — SteamStub: checked after download (task 51/52a) |
| Hue (383270) | 316.9 MiB | any | 331 | available (key + manifest) | steam_api | Mono, .NET | full | playable | unknown — SteamStub: checked after download (task 51/52a) |
| Kao the Kangaroo: Mystery of the Volcano (2360030) | 476.8 MiB | any | 38 | available (key + manifest) | not detected | no hints | partial | playable | unknown — SteamStub: checked after download (task 51/52a) |

## Candidate details

### Mini Thief (481870)

- Single-player: yes, multiplayer: yes; Steam Cloud: yes (save file rules: 2).
- Launch (appinfo): `MiniThief.exe` (Windows, any, default); `Mini_Thief` (other OS, any, default)

- Depot 481871: 19.0 MiB, arch any, language `all`; package: 1; key: 0 (EResult 1); manifest code: 0; HTTP: 200; manifest: 0; manifest 6.9 KiB (ZIP), download+parse 530 ms; files 55, directories 1, symlinks 0, case collisions 0, longest path 21 B, chunks 70, largest chunk 1.0 MiB (1.0 MiB on the CDN); exe in the root folder: `MiniThief.exe`

### OTXO (1608640)

- Single-player: yes, multiplayer: no; Steam Cloud: yes (save file rules: 1).
- Launch (appinfo): `OTXO_Release.exe` (Windows, any, default)

- Depot 1608641: 203.6 MiB, arch any, language `all`; package: 1; key: 0 (EResult 1); manifest code: 0; HTTP: 200; manifest: 0; manifest 10.2 KiB (ZIP), download+parse 484 ms; files 22, directories 0, symlinks 0, case collisions 0, longest path 34 B, chunks 231, largest chunk 1.0 MiB (1.0 MiB on the CDN); exe in the root folder: `OTXO_Release.exe`

### Kao the Kangaroo (2000 re-release) (2360020)

- Single-player: yes, multiplayer: no; Steam Cloud: no (save file rules: 0).
- Launch (appinfo): `kao.exe` (Windows, any, default); `Configuration.exe` (Windows, any)

- Depot 2360021: 257.0 MiB, arch any, language `all`; package: 1; key: 0 (EResult 1); manifest code: 0; HTTP: 200; manifest: 0; manifest 10.9 KiB (ZIP), download+parse 369 ms; files 12, directories 0, symlinks 0, case collisions 0, longest path 17 B, chunks 282, largest chunk 1.0 MiB (896.8 KiB on the CDN); exe in the root folder: `Configuration.exe`, `kao.exe`

### Hue (383270)

- Single-player: yes, multiplayer: no; Steam Cloud: yes (save file rules: 0).
- Launch (appinfo): `Hue.exe` (Windows, any, default); `Hue.app\Contents\MacOS\Hue` (other OS, any, default); `Hue.x86` (other OS, x86, default); `Hue.x86_64` (other OS, x64, default)

- Depot 383271: 316.9 MiB, arch any, language `all`; package: 1; key: 0 (EResult 1); manifest code: 0; HTTP: 200; manifest: 0; manifest 52.1 KiB (ZIP), download+parse 485 ms; files 331, directories 12, symlinks 0, case collisions 0, longest path 56 B, chunks 575, largest chunk 1.0 MiB (1.0 MiB on the CDN); exe in the root folder: `Hue.exe`

### Kao the Kangaroo: Mystery of the Volcano (2360030)

- Single-player: yes, multiplayer: no; Steam Cloud: no (save file rules: 0).
- Launch (appinfo): `kao_tw.exe` (Windows, any, default)

- Depot 2360031: 476.8 MiB, arch any, language `all`; package: 1; key: 0 (EResult 1); manifest code: 0; HTTP: 200; manifest: 0; manifest 20.9 KiB (ZIP), download+parse 751 ms; files 38, directories 6, symlinks 0, case collisions 0, longest path 38 B, chunks 521, largest chunk 1.0 MiB (1.0 MiB on the CDN); exe in the root folder: `Configuration.exe`, `kao_tw.exe`

## Legend and limitations

- “File availability”: depot key (EMsg 5438/5439, EResult 1) + manifest code + manifest downloaded over HTTPS (`steam_http_get`, 8 MiB limit) and parsed by `steam_manifest_parse` (CRC, name decryption, path validation). Manifests larger than 8 MiB wait for the CDN client (WP-C).
- “Launch compatibility”: always “unknown” until PE analysis (task 51), SteamStub (52a) and PS5 trials (57). Anti-cheat/DRM hints lower the chances.
- The “Pad” column comes from `common/controller_support` and categories 18/28; “Steam Deck” from `common/steam_deck_compatibility/category` (1–3) — indicative only (Proton ≠ prospero-win).
- Candidates: the smallest single-player games with Windows content ≤ 8 GiB (when there are fewer than 3 of them — any games).


## PS5 trial results (2026-10-25)

| Game | Storage | Result |
| --- | --- | --- |
| Mini Thief (481870) | internal storage | install OK (55 files, ~4.5 s), Steamworks (gbe), start in prospero-win, controls, return to PS5Steam and Cloud after the game — **works** |
| OTXO (1608640) | chosen by the user | start, picture, sound, pad, return — **works** (0e41925d7608) |
| Hue (383270) | chosen by the user | start, picture, sound, pad, return — **works** (0e41925d7608) |
| Kao the Kangaroo (2000) (2360020) | USB exFAT | install OK, SteamStub removed from the copy, start from USB, OpenGL (Zink); XInput pad does not work (game without XInput), pad-to-keyboard mapping works, sound OK; graphics with the bundled `ddraw.dll` wrapper wrong; after setting **DirectDraw = Built-in Wine** („Wbudowany Wine”, `ddraw=b`) in the profile, graphics correct — **works** (build 0e41925d7608) |
