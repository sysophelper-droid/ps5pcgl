# Steamworks layer (gbe_fork) — task 52

[Polska wersja](../STEAMWORKS_LAYER.md)

The module `src/steamworks_layer.{c,h}` prepares a game that uses the Steam API to run
without the Steam client: it replaces the game's `steam_api.dll` / `steam_api64.dll` with the
**gbe_fork** library (“regular” mode, LGPL-3.0, binaries unchanged from the runtime package) and writes
`steam_settings/` next to it with the data of the **logged-in owner** and their **real
licences**. The game's executable is not modified. The original is kept as
`<name>.orig` and comes back through `steamworks_restore`.

Games with the old Steam2 API (the Steam client's `steam.dll`, before 2008) do not use gbe — they get our own stand-in: [STEAM2.md](STEAM2.md).

Sources of the decisions: research/STEAM_CLOUD_STEAMSTUB_GBE.md §4,
research/DESIGN_E_G.md (WP-G). The approach (replacement + `.orig`
+ settings from the licence) is modelled on playden-ps5 `runtime/steamworks` (GPL-3.0);
the C code is our own. The list of interface families was taken as facts from gbe_fork
`tools/generate_interfaces`.

## Licence boundary

`steamworks_apply` takes the result of the licence check (`SteamworksLicense`:
`appid`, `steamid`, `owned`). Without `owned==1`, or with a mismatched AppID/SteamID, it
returns `STEAMWORKS_E_LICENSE` and **touches nothing** (test). The caller (WP-D/WP-F)
determines `owned` from the session's licences (packages → AppID). The emulator answers only
on behalf of that owner:

- `configs.app.ini`: `unlock_all=0` (gbe defaults to 1!) and only **owned** DLC
  (`<appid>=DLC <appid>`, sorted, no duplicates, without the game's AppID);
- `depots.txt`: installed depots, after them the apps of `owned_app_ids.txt` (empty set = no file);
- `owned_app_ids.txt` (1.1.8, item 23a of research/PEERS_2026-11-16.md, idea from Playden's
  `kSourceSdkBaseApps`): the Source SDK Base apps the account owns (215, 218, 243730, 243750; `steamworks_source_sdk_owned` —
  only `owns()==1`, never the game's own AppID, `SteamworksIdentity.owned_apps`, at most 16). A Source game or mod asks Steam
  whether the account owns one (Black Mesa without 215: "A Source engine game is required to run mods"). The file is read by a
  gbe_fork with leolobato's `7100368e`/`ca45922c`; our unmodified gbe `release-2026_09_27` also checks the `depots.txt` list in
  `BIsSubscribedApp`, so these AppIDs go there too — never to the DLC list. The file is per account (`steamworks_forget`
  removes it);
- `configs.user.ini`: account name (local, sanitised), SteamID64, API language,
  optionally country and `ticket=` (encrypted app ticket, base64),
  `local_save_path=C:\Program Files (x86)\Steam\userdata\<Steam3AccountID>`;
- `configs.main.ini` always sets `offline=1`, `disable_networking=1`, `disable_lan_only=0`,
  `disable_source_query=1` and `share_leaderboards_over_network=0`. Only `disable_lobby_creation` depends on the game and profile.
- `supported_languages.txt` (Steam API codes; unknown language → `english`),
  `steam_appid.txt`, `steam_interfaces.txt` (from the original, when something was found);
- optionally `app_ownership_ticket.bin` — the ownership ticket (EMsg 858) for the
  **patched** gbe (task 52a, WP-K); plain gbe ignores it. A call without a ticket
  removes the old file.
- `[app::cloud_save::win] dirN={::WinMyDocuments::}/...` from the `ufs` rules (only Windows roots
  known to gbe, paths without `..`, `:`, `%`, unknown `{}`; rules for other
  platforms and `gameinstall` are skipped), `create_specific_dirs=1` when there is at least one.

## Local lobbies in offline mode (1.6.0)

**Ale & Tale Tavern** (Steam 2683150) creates a lobby even for one player. This is the only game that gets
`disable_lobby_creation=0` by default. Other games keep `1`. Games that fall back to solo play when lobby creation fails
may show online options or wait for players who cannot join if creation succeeds.

To change this for one game, go to **Game profile → Runtime options → Environment variable**.

- `PW_STEAM_LOBBY=1` (or `on`) allows the game to create a lobby inside its own process.
- `PW_STEAM_LOBBY=0` (or `off`) restores the previous refusal to create a lobby.
- Removing the line or setting an unknown value restores the default for that AppID.

The change takes effect on the next offline launch, including for installed games. The app rewrites
`steam_settings/configs.main.ini` beside each gbe library or in `.ps5steam-steamclient/steam_settings/` even when the DLL is current.
This overwrites manual INI edits. A local copy still requires `PW_LOCAL_STEAM=1` and a confirmed licence.
Only the app reads the lobby switch. Steam Online is unchanged.

**Emulation limits.** The findings for gbe `release-2026_09_27` come from `release/steam_settings.EXAMPLE/configs.main.EXAMPLE.ini`,
DLL strings and disassembly. There was no local copy of the fork's source. The example warns that lobbies can fail without
networking. In this build the `disable_lobby_creation` check is independent of the transport.

- With the flag at `0`, gbe keeps the lobby in the game's memory. The player is the owner and first member. The game can
  write and read lobby data. When it pumps callbacks, it receives the call result and the `LobbyCreated_t`, `LobbyEnter_t`
  and `LobbyDataUpdate_t` events.
- `disable_networking=1` skips UDP and TCP socket creation and stops sends before self-delivery.
  `disable_source_query=1` blocks the separate server query listener. A `CreateListenSocketP2P` handle alone cannot establish
  a connection. Games that need `ConnectP2P` or `SendP2PPacket` to their own SteamID may still stall at startup.
- `offline=1` changes the login state (`BLoggedOn()` returns false). `disable_lan_only=0` keeps the default LAN restriction
  in experimental steamclient mode on Windows. The regular library ignores that key. Games can make their own network
  calls outside gbe.

## Game language (wave 4)

`steamworks_language_resolve(override)` gives the language used by the layer and by the download manager's depot choice:
the player's valid choice (`ui-prefs.bin`, the “Game language” („Język gier”) row) or the console's system language
(`steamworks_system_language`: in the native app `sceSystemServiceParamGetInt(1 = SCE_SYSTEM_SERVICE_PARAM_ID_LANG)` once,
result kept in memory; payload and host → `english`). Mapping `SCE_SYSTEM_PARAM_LANG_*` → Steam name
(`steamworks_language_for_system`):

| System value | Steam | System value | Steam |
| --- | --- | --- | --- |
| 0 Japanese | `japanese` | 16 Polish | `polish` |
| 1 English (US) / 18 (GB) | `english` | 17 Portuguese (BR) | `brazilian` |
| 2 French / 22 (CA) | `french` | 19 Turkish | `turkish` |
| 3 Spanish | `spanish` | 20 Spanish (LA) | `latam` |
| 4 German | `german` | 21 Arabic | `arabic` |
| 5 Italian | `italian` | 23 Czech | `czech` |
| 6 Dutch | `dutch` | 24 Hungarian | `hungarian` |
| 7 Portuguese (PT) | `portuguese` | 25 Greek | `greek` |
| 8 Russian | `russian` | 26 Romanian | `romanian` |
| 9 Korean | `koreana` | 27 Thai | `thai` |
| 10 Traditional Chinese | `tchinese` | 28 Vietnamese | `vietnamese` |
| 11 Simplified Chinese | `schinese` | 29 Indonesian | `indonesian` |
| 12 Finnish, 13 Swedish, 14 Danish, 15 Norwegian | `finnish`, `swedish`, `danish`, `norwegian` | 30 Ukrainian | `ukrainian` |

Other values → `english`. The settings list (`steamworks_language_choice`, index stored in `ui-prefs.bin`, append-only):
0 = automatic, then the 30 gbe languages with Polish names (`steamworks_language_label`), Polish first.

## Life cycle (calls only while the game is stopped, on a worker thread)

| Call | Action |
| --- | --- |
| `steamworks_find` | `steam_api.dll`/`steam_api64.dll` (any letter case) under the game folder; no symlinks and no hidden folders, depth ≤ 10, ≤ 16 DLLs, ≤ 200,000 entries |
| `steamworks_apply` | for each DLL: `.orig` copy → state written → replacement → `steam_settings/`; idempotent |
| `steamworks_restore` | `.orig` → DLL (byte-for-byte verification), then removes `.orig`, the state and the files the layer wrote. When the DLL is already the game's original (a “Verify files” („Sprawdź pliki”) repair or an update with the layer enabled), it cleans up leftovers: `.orig` only when it is certainly our copy (the same bytes as the DLL or as the recorded original), and `steam_settings/`; it also removes `.<name>.ps5steam-tmp` temporary files after an interrupted write |
| `steamworks_forget` | sign-out: removes per-account files (`configs.user.ini`, ticket), the DLLs stay |
| `steamworks_interfaces[_file]` | scan of interface versions like gbe `generate_interfaces` (streaming, 64 KiB blocks) |
| `steamworks_remote_dir` | the ISteamRemoteStorage folder in the prefix — the same one Steam Cloud maps |

Recognising the emulator: gbe builds contain the default save folder name
`GSE Saves`; the Valve library never does. A file with this marker is **never**
saved as `.orig`, and an `.orig` with this marker is rejected (`STEAMWORKS_E_ORIGINAL`).
The emulator library must have the marker and an architecture matching its name.

Per-folder state: `steam_settings/ps5steam-layer.txt` (`version=1`, lines
`dll<TAB>name<TAB>orig_size<TAB>orig_fnv64<TAB>emu_size<TAB>emu_fnv64`).
FNV-1a 64 + size detect accidental damage to `.orig` (this is not cryptographic
protection — whoever can write to the game folder can do anything). The module does not
use mbedTLS, so it also compiles in the non-interactive payload build.
The integrity of gbe itself is checked by the runtime package's checksum manifest (WP-F/WP-K).

Resilience to interruption: `.orig` and the state are written **before** the replacement; every write
is a temporary file in the same folder + `fsync` + `rename` + `fsync` of the folder.
An interruption after any step (`backup`, `swap`, `settings`) is repaired by the next
`apply` (“power loss” test with `_exit`). A game update (a new original DLL) becomes
the new `.orig`; a runtime update (a new gbe) is replaced again, `.orig`
stays.

## steamclient mode (games that check the `steam_api.dll` signature)

PS5 trial 2026-10-25: DiRT Rally (310560, 32-bit) shows the logo and exits cleanly after ~4 s (`wine-exit`).
`drt.exe` imports `WINTRUST!WinVerifyTrust`, `CRYPT32!CryptVerifyMessageSignature` and
`imagehlp!ImageEnumerateCertificates` and contains the string `steam_api.dll`: it checks the library's Valve
Authenticode signature, and the replaced gbe library is unsigned. Solution (gbe_fork “experimental
steamclient”): **the original, signed `steam_api.dll` stays**, and gbe pretends to be the Steam client.

- Detection (`pe_image.c`, `PE_IMPORT_SIGNATURE_CHECK`): the selected `.exe` imports by name
  `WinVerifyTrust[Ex]` (wintrust.dll) or `ImageEnumerateCertificates`/`ImageGetCertificateData`
  (imagehlp.dll) **and** `steam_api(64).dll`. The DLL name alone is not enough (e.g. `MapFileAndCheckSumA`).
- Choice (`game_profile_steam_client`): “Game profile → Steam emulation” („Profil gry → Emulacja Steam”): *Automatic*
  (*Automatycznie*, the detection above), *steam_api library* (*Biblioteka steam_api*, replacement as before),
  *Steam client (steamclient)* (*Klient Steam (steamclient)*). Profile record v5 (byte
  `steam_mode`) only on the player's choice.
- `steamworks_apply_client(root, emulator_dir, arch, appid_dir, …)`: (1) previously replaced DLLs come back from `.orig`
  (the `restore` logic), (2) `<root>/.ps5steam-steamclient/` receives `steamclient(64).dll` + `GameOverlayRenderer(64).dll`
  of the game's architecture (copied only when size/FNV differ; files of the other architecture are removed), (3) next to them
  `steam_settings/` (the same files as in library mode, without `steam_interfaces.txt` — steamclient handles every version),
  (4) `steam_appid.txt` in the game's start folder (Valve `steam_api` reads it from the current directory), only when the game
  does not have one; recorded in `ps5steam-client.txt` and removed on restore only if it still contains digits only.
- `steamworks_apply` (library mode) and `steamworks_restore` remove the steamclient folder and our `steam_appid.txt`;
  `steamworks_forget` also removes `configs.user.ini` and `owned_app_ids.txt` from the steamclient folder.
- Prefix registry (`runtime_prefix_steamclient`, `runtime_prospero.c`): in `user.reg` the key
  `HKCU\Software\Valve\Steam\ActiveProcess` = `SteamClientDll`, `SteamClientDll64` (paths `Z:\…\.ps5steam-steamclient\…`),
  `pid` = `0x20`, `ActiveUser` = `0x771F810D` (a constant from ColdClientLoader, no account data), `Universe` = `Public`.
  The block is replaced as a whole, the rest of the registry stays byte-for-byte unchanged; no `user.reg` (Wine has not yet
  run in the prefix) → a file with the Wine header. Library mode removes the key. Written only while Wine is stopped
  (preparation stage).
- **Why without ColdClientLoader:** the loader starts the game through `CreateProcess` (suspended process + injection)
  and waits for it. The prospero-win title runs a single Wine process (`run_wineboot failed to start wineboot c00000bb`
  in every session log = `STATUS_NOT_SUPPORTED` when creating a process), so the loader would not start the game. The
  `steamclient_loader_x86/x64.exe` files are in the package for information only. Instead of the loader, the layer itself
  writes what the loader sets in the registry.
- **`pid` (unconfirmed on PS5):** Valve `steam_api` considers Steam running when the process from `ActiveProcess\pid`
  is alive. Without the loader only the game itself is alive; Wine gives the first process id `0x20` (main thread `0x24` —
  as in the DiRT Rally session logs). If the runtime starts running other processes before the game (e.g. a working
  `wineboot`), the id will shift and another solution will be needed (e.g. a title patch setting `pid` after start).
- **Signature in Wine (unconfirmed):** whether Wine's `WinVerifyTrust`/`CryptVerifyMessageSignature` accept the Valve
  signature (chain to a root CA in the Wine store). Under Proton the game works with the original library, which suggests so.
- No steamclient files in the runtime package (older package): library mode, `runtime.failed 847` (error = arch),
  `GameLaunchReport.steam_client_fallback = 1`.

## Steam Input map (item 33a, app 1.2.0)

Item 33a of research/PEERS_2026-11-16.md; idea from Playden `src/runtime/steam_input.cpp`
(leolobato/playden-ps5 `98cb2d9`, GPL-3.0) — our own C code (`src/steam_input.{c,h}`), nothing copied.

- A game with a Steam Input action manifest (`steam_input_manifest.vdf`, any case, depth ≤ 6, no links or hidden folders,
  ≤ 50,000 entries) names a configuration per pad type: we take `controller_xboxone`, then `controller_xbox360`,
  `controller_ps5`, `controller_ps4` (first `path`). The path is relative to the manifest's folder, each part in any case, no
  `..` and no absolute paths; a `\` as Steam writes it becomes `/`.
- Configuration (`controller_mappings`) → one gbe_fork file per action set: `steam_settings/controller/<set>.txt`, lines
  `ACTION=BUTTON[,BUTTON][=mode]` (button and axis names from gbe_fork `README.release.md` "Controller"). Action set presets
  only (action layers and "modeshift" are left out), `Full_Press` activators with a `game_action` binding only (long / double
  presses drop out: gbe has only the plain button). Sources: `button_diamond`/`switch` (A, B, X, Y, START, BACK, LBUMPER,
  RBUMPER, d-pad), `joystick`/`right_joystick` (`joystick_move`/`joystick_camera` → `LJOY`/`RJOY`, click →
  `LSTICK`/`RSTICK`, `dpad` mode → `DLJOY*`/`DRJOY*`), `dpad` (`DUP`… or `DPAD`), triggers (`trigger` → `LTRIGGER`/`RTRIGGER`,
  full press → `DLTRIGGER`/`DRTRIGGER`).
- **Lost action**: a stick or trigger in a mode gbe cannot reproduce (mouse, flick stick). The `AUTO` policy then writes no
  map at all (a game that also reads XInput hides that pad once Steam Input reports a controller — Playden's Euro Truck
  Simulator 2 case); `FULL` writes the map without those actions.
- **Switch (off by default)**: the game profile's `[debug] env` line `PW_STEAM_INPUT=off|auto|full` (also `0|1|2`) — read by
  the app (`steam_input_policy`); the runtime gets it unchanged and ignores it. Without the line: the built-in list (No Man's Sky
  275850 → `AUTO`), else `OFF`. `OFF` removes a map written earlier.
- The layer (`SteamworksIdentity.input`) writes the files beside every DLL (and in steamclient mode), their names in
  `steam_settings/ps5steam-input.txt`; a set written earlier and absent now is removed; a file of that name it did not write
  (the player's) is neither overwritten nor removed (the set is skipped). A `GamepadSetting` set from the manifest replaces the
  Quantic Dream engine map. `restore` removes everything the layer wrote.
- Limits (exceeded = no map, never a cut one): 32 sets, 256 actions per set, 8 buttons per action, 8 KiB of text per set,
  1024 groups, 4096 bindings, file ≤ 4 MiB.
- Note: No Man's Sky waits for Steam Input callbacks (device connected, configuration loaded) that gbe_fork posts only with
  leolobato's fix `509fcb90` (Detanup01/gbe_fork#648); our unmodified `release-2026_09_27` lacks them — the map alone may not be
  enough (PS5 trial, possibly a newer gbe in the runtime).

## Local copies of Steam games (item 33b, app 1.2.0)

A local game ([LOCAL_GAMES.md](LOCAL_GAMES.md)) that is a copy of a Steam game **the signed-in Steam account owns** gets the
same layer as an installed Steam game. Ideas (the copy's own `steam_appid.txt`, a missing `steam_api`, ColdClientLoader, other
emulators left alone) from PC5 `title/pc5_steam.c` (bornaradusin/PC5 `3a2decc`, LGPL-2.1+); our own code.

- `steamworks_local_inspect` (read only): the copy's `steam_api*` DLLs and what they are — signed by Valve (the PE
  certificate table names "Valve"; a recognition, not a cryptographic check), already ours (`.orig` or the added note),
  somebody else's (gbe marker without our state) or unsigned; files of other emulators/fixes (`steam_emu.ini`, `OnlineFix*`,
  `SmartSteamEmu*`, `steam_api*_o.dll`, `cream_api.ini`, `ALI213.ini`, `valve.ini`, `CPY.ini`, `CODEX.ini`, `3DMGAME.ini`) in the
  root, the start folder and beside the DLLs; a missing `steam_api(64).dll` for a regular (not delay-load) import of the program.
- AppID candidates (in order, unique): `steam_appid.txt` beside the program, in the root, beside Valve's library;
  `AppId=` of `ColdClientLoader.ini`; the library's cover match (`local_library_steam_appid`).
- Verdict: `READY`, `NONE` (nothing to do), `NO_APPID`, `FOREIGN` (another emulator — copy unchanged), `UNSIGNED` (a library
  without Valve's signature — unchanged).
- **Switch (off by default, review 2026-11-16/17)**: the layer writes into the copy's folder (`steam_api` swapped, `.orig`,
  `steam_settings/`, an added DLL), which [LOCAL_GAMES.md](LOCAL_GAMES.md) lets no automatic step do — so the player decides,
  per game: the profile's `[debug] env` line `PW_LOCAL_STEAM=1` (also `on`) turns the layer on for an owned copy;
  `PW_LOCAL_STEAM=0` (`off`) puts back a layer written earlier (the way back, no account needed); without the line (or with
  another value) the copy is not even looked at — as before 1.2.0. The app reads the line; the runtime gets it unchanged and
  ignores it.
- Licence gate (`game_launch.c`, with `PW_LOCAL_STEAM=1` and a signed-in Steam account): the first candidate with `owns()==1` →
  `steamworks_apply_local` (a missing `steam_api` goes beside the program, the `<dll>.ps5steam-added` note first; `restore`
  removes both) and the Steam Input map as above. No candidate owned → an earlier layer is put back; licence unknown (`-1`,
  `-2`) → copy unchanged. A program that checks the `steam_api` signature (steamclient mode) — copy unchanged (steamclient mode
  for local copies: to do).
- ColdClientLoader (gbe's loader starts the game as a second process — the console cannot): when the scan picked
  `steamclient_loader*.exe`, the launch takes the program named by `Exe=` of `ColdClientLoader.ini` (relative to the loader's
  folder, inside the copy, each part in any case, an `*.exe` file), and Valve's library gets the layer.

## Statuses (`steamworks_message` — in Polish)

| Code | Meaning |
| --- | --- |
| 0 `OK` | done |
| 1 `E_ARGUMENT` | invalid data (AppID/SteamID 0, too many DLC > 4096 / depots > 256, tickets > 4096 B) |
| 2 `E_LICENSE` | no confirmed licence for this game on the account |
| 3 `E_EMULATOR` | gbe missing/damaged in the runtime (no marker or wrong architecture) |
| 4 `E_READ` | cannot read the DLL / game folder |
| 5 `E_BACKUP` | cannot keep `.orig` |
| 6 `E_ORIGINAL` | original lost or damaged — “Verify files” („Sprawdź pliki”) |
| 7 `E_WRITE` | replacement/restore failed |
| 8 `E_SETTINGS` | writing `steam_settings/` |
| 9 `E_LIMIT` | limits (number of DLLs, path length, file > 32 MiB) |
| 10 `E_UNSAFE` | symlink or directory in place of a file |

A DLL file whose name does not match its architecture (e.g. PE32 as `steam_api64.dll`) is
skipped (`skipped`) and left untouched.

## Diagnostics (numbers only)

`runtime.stage`: `5100` start of `apply` (error 0), `5101` end of `apply` (error = number of DLLs),
`5102` end of `restore` (error = restored), `5103` end of `forget` (error = number of DLLs),
`5104` start of steamclient mode (error = arch), `5105` end (error = files copied).
Launching (`game_launch.c`): `runtime.stage 846` mode (error 1 library, 2 steamclient), `runtime.failed 847`
no steamclient in the package (error = arch), `runtime.failed 848` writing the prefix registry (error = errno).
`runtime.failed`: `5100 + status` (5101–5110), error = errno. The range 5100–5199 is
reserved for the Steamworks layer (WP-F uses `runtime.*` for the runtime/launching).
Item 33 (1.2.0): `5106` local copy (error = verdict × 10 + source of the first AppID), `5107` `steam_api` added (error = arch),
`5108` licence gate of a local copy (1 layer, 2 not owned, 3 licence unknown, 4 steamclient mode, 5 no account,
6 `PW_LOCAL_STEAM=0` — layer put back),
`5110 + status` Steam Input map (`5110` sets, `5111` none, `5112` lost actions, `5113` error — error = errno).
Paths, account names, SteamIDs and tickets do not go into diagnostics.

## Integration (done by the integrator)

- gbe source: `third_party/gbe_fork/` (WP-K), tag `release-2026_09_27`, `release/regular/x32|x64`;
  in the runtime package e.g. `<runtime>/steamworks/steam_api.dll` and `steam_api64.dll`
  — pass this path as `emulator_dir`.
- Game start order: licence → `steamworks_apply` → Cloud (download) → start
  → Cloud (upload). Sign-out: `steamworks_forget` for installed games.
- “Verify files”/update (WP-A/WP-D): the replaced DLL differs from the manifest.
  Before verification call `steamworks_restore` (or treat `steam_api*.dll`
  with layer state as an expected change); the next start will call `apply` again.
- Stack: about 40 KiB (1 KiB paths), call from a worker thread.

## Known limitations

- `steamclient` mode without ColdClientLoader (prefix registry instead of a loader process) — described above; `pid` and
  acceptance of the signature by Wine await a PS5 trial (DiRT Rally).
- A manually supplied `steam_interfaces.txt` file stays when the scan found nothing,
  but `restore` removes it.
- 32- and 64-bit DLLs in the **same** folder share one `steam_settings/`; `steam_interfaces.txt`
  comes from the one processed last (usually both have the same set of interfaces).
- DLL search walks the whole game tree (≤ 200,000 entries, depth ≤ 10) on every `apply`;
  on USB exFAT with very many files this can take a few seconds (to be measured on PS5).
- We do not write `steam_appid.txt` next to the DLL (gbe reads `steam_settings/`); games
  that check this file themselves require a trial on PS5.
- Steam Input map: action set presets only (no layers, "modeshift", long presses); gyro and touchpad are left out; action
  names outside `[A-Za-z0-9_-]` are skipped. A configuration file in UTF-16 — no map (`5113`).
- Local copies: library mode only; no depot list and no Steam Cloud rules (gbe without `depots.txt`, saves stay local).
