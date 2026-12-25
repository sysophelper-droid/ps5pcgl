# Steam Online integration guide

[Wersja polska](../STEAM_ONLINE_INTEGRATION.md)

Branch `codex/steam-online`, base `c62440f`, implementation `8304587`. Status as of 25 December 2026. All code lives under [steam_online](../../steam_online). The main application and runtime retain their existing behaviour. Screen wiring, release builds, publication and console testing remain outstanding. See §8 for host checks.

## 1. Scope and choices

| Player choice | Behaviour |
|---|---|
| Offline, default | Existing `gbe_fork`. No Steam session passes to the game. |
| Online | The game's original Steam API talks to Valve's client in a second Wine process. Valve handles achievement storage, server tickets and networking. The x64 host also serves x86 games. |
| Online with CEG | A dedicated x86 host loads `steamclient.dll` and `bin/SteamService.dll`. It asks Valve's service to prepare the account's game files. Requires compatible Wine and a writable game folder. |
| Sign in at each launch | Single-use handoff. A game with a separate launcher may pass the session once to the next program. |
| Keep for PS5 Home | Requires acknowledgement of the risk. The token stays in this game's prefix. Account switching, disabling the option and signing out require cleanup as described in §5. |
| Workshop | Read Steam subscriptions, download, update, disable and remove local copies. Players manage subscriptions on Steam. |

**Limits.** Online mode is experimental. The game records achievements through Steamworks. There is no import of offline achievements or Steam overlay. The x64 host shows notifications and handles invites. The CEG host provides sign-in and CEG support without custom achievement notifications, persona switching or invites. A game must support the requested lobby action. Anti-cheat compatibility is unknown. Start with private sessions without anti-cheat.

## 2. Source and code review

[Playden](https://github.com/leolobato/playden-ps5/tree/885008491202515f8c22ab4e5b3f8e2f7a8fa2ae) by Leonardo Lobato provided the reference. Its strengths are a separately tested core, reuse of Valve's client and separation of sign-in from one-launch actions. The main risk is reliance on positional calls to private client interfaces. The author's reference builds were 1788652215 and 1792618285. A matching download digest cannot establish interface compatibility.

- [Host programs](../../steam_online/host) and [core tests](../../steam_online/tests/steam_host_core_test.cpp) adapt `tools/steam-host` and `tests/steam_host_core_test.cpp` from that revision, GPL-3.0-or-later per source headers, [project license](../../LICENSE). Retain author and modification notices. Changes remove the test switch that skipped sign-in, persistent helper logging and in-memory changes to Wine networking and directory functions. This fork supplies network tables. Initial CEG launches may take longer. Additions include Polish messages, handoff freshness checks and x64 client readiness verification.
- [Runtime sources](../../steam_online/runtime) include `pw_helper_channel.*`, `pw_helper_notify.*` and ports of patches 1034 and 1059 from [Playden's prospero-win](https://github.com/leolobato/prospero-win/tree/e15fc3af1137f73b37e7a31295a000df5733fd24), [LGPL-2.1-or-later](../../steam_online/runtime/COPYING.LGPL). The new `pw_online.*` files belong to this project. At release, include the sources and licenses in both dependency inventories and provide corresponding source with the distribution.
- Launcher code is a new C11 implementation using the existing CM, protobuf, VDF, HTTPS, PE, Steamworks and ZIP code. References include Playden's `online_session.cpp`, `steam_client_install.cpp`, `steam_library.cpp`, `cm_client.cpp` and Workshop modules. See [Valve's Workshop documentation](https://partner.steamgames.com/doc/features/workshop/implementation).

## 3. Build and packaging

From the worktree root, point the variables at the project's toolchain directory and assembled fork. Tests need no Steam account connection.

```sh
steam_online/build_hosts.sh
python3 steam_online/tests/run.py --toolchain "$TOOLS" --fork "$FORK"
python3 steam_online/tests/run.py --toolchain "$TOOLS" --fork "$FORK" --valve "$VDF" "$ZIP"
```

1. LLVM 18 with `llvm-dlltool`, `clang` and `lld-link` builds `build/steam-online/steam.exe` and `build/steam-online/steam-ceg.exe`. Package only these two project programs in a trusted directory such as `/app0/steam-online`. Their digests must match `host_sha` in `steam_online/client.c`. After changing the code, build twice and compare before updating pins.
2. In the application compilation loop in `scripts/native_app.py`, add `steam_online/*.c` and `steam_online/host/core/shc.c`, including headers from `src` and `steam_online`. Prefix object names to avoid collisions. Exclude Windows hosts, tests and title sources. Keep them out of `PRESENCE_SOURCES`.
3. Create a private directory `/data/ps5pcgamelauncher/steam-online` with mode 0700 for the in-title build. Pass that directory as `parent` and the trusted directory from step 1 as `hosts`. Use real directories accessible to both the launcher and its helper, with exclusive writer access. Exclude them from LAN sharing, profile backups, cloud sync and reports.
4. Before online launch, call `so_client_install` off the UI thread with a non-null cancel flag. Fetch the `steam_client_win64` manifest and `bins_win64` package from [Valve's CDN](https://client-update.akamai.steamstatic.com/steam_client_win64). The installer uses 4 MiB ranges, verifies SHA-256 before ZIP separator conversion and checks paths, CRC, a 2048-entry ceiling and 512 MiB extracted size. It removes crash reporters, verifies hosts and records both client DLL digests and the service digest. On update the old installation remains available until replacement. Exclude Valve's files from distribution. Never update during play.
5. Append `steam_online/lang/pl.lang` and `steam_online/lang/en.lang` to the corresponding application catalogs. Run `python3 scripts/i18n.py codegen` and `python3 scripts/i18n.py check`. Refresh the module map for the chosen file locations. The UI resolves keys from [menu.h](../../steam_online/menu.h). A return of 1 from `so_menu_change` requests confirmation without changing the setting. Repeat that specific action with confirmation only after the player accepts.

## 4. Account, friends and invitations

The [online.h](../../steam_online/online.h) interface assumes a single writer. Perform all `SteamNative` operations on the session's owning worker. Copy display data before crossing threads. Never send a token, account login or full session object to the UI.

1. In `src/steam_native.c`, inside `steam_native_poll` after accepting the QR token and determining its SteamID, **before** `logon`, pass the `Authentication.PollAuthSessionStatus#1` reply to `so_account_from_poll`. Field 6 supplies the login name. Message 768 supplies a display name and cannot replace it. After successful logon use `so_account_store` in the private directory beside the account store. On session restore use `so_account_load` with the restored owner. Older sessions without that field require a new QR login when first choosing online play.
2. Before pumping CM at each logon call `so_friends_create` with that SteamID. In `steam_native_notify`, forward 767 and 766 to `so_friends_event`, including during connection setup. Avoid recursive requests from the receiver. Call `so_friends_flush` after logon and after processing notifications. It sends persona state 716 and batches of up to 100 new friends in 815. Use existing reconnect handling on transport errors. Destroy state with `so_friends_destroy` on disconnect and begin the new connection with a full list.
3. `so_friends_list` returns a borrowed array of up to 4096 friends. NULL means a full list is pending. Display persona, status and game. `so_menu_friend` selects a friend to join or up to 16 invitees. Pass a copy of that choice in `SoLaunch.social`. At launch the module checks friendship, game and lobby again. Clear selections after the attempt. Invites are sent once the game enters a lobby.

## 5. Game preparation and cleanup

Only the Steam branch of `src/game_launch.c` changes. Keep Epic, GOG and local games unchanged. Give `so_get_options` and `so_set_options` a separate private directory per account. Missing settings mean offline. Keep consent out of community profiles.

1. Under the game lock in `prepare_locked`, decide the mode before stage 5. On install or build change, call `so_ceg_scan` on original files. It scans EXEs and their local imported libraries, with limits of 128 programs, 2 GiB read and 32 matches. A scan error is inconclusive. For a match, set `SoMenu.ceg` and after online consent pass `SoCeg` in `SoLaunch.ceg`. An x86 executable alone does not establish CEG.
2. For online play use the original executable and license. Skip SteamStub copy preparation, `gbe_fork` installation, the Steam2 stand-in and emulator client registration. Keep prefix preparation, save directories and step 7b setting Steam IDs. Use `runtime_spec_init` and `build_spec`. Build with child processes enabled from the start. Reserve four of five environment slots before optional engine defaults. Preserve explicit player choices and report conflicts.
3. After `build_spec` and before `runtime_profile_install`, call `so_prepare` on the session owner. Fill `SoLaunch` with the prefix, client directory, appinfo install folder name, selected language and branch, installation size, update time, depot manifest records, account, friends, options and runtime capabilities. Set `debug_registers` only after verifying the runtime from §6. Zero is success. Abort launch on failure and pass `so_message` to the UI.
4. The module checks token identity and app ownership, restores original libraries, sets up the Steam library in the prefix and writes the app manifest including `checkguid` for CEG. It adds missing `steam_appid.txt` files with ownership markers. A mismatched ID stops launch. The session handoff is the last write. On profile write or launch failure call `so_cleanup` with zero and `so_game_ids` with the removal flag. Only unchanged ID files marked by this module are removed.
5. In `game_launch_start`, skip `o->presence` and duplicate playtime reporting for online launches. Stop any previous reporting process. Keep launch journaling and profile digest checks. Before release, test how Steam Cloud interacts with the existing synchronization on backed-up saves.
6. For a Home tile with explicit `keep` consent, call `so_prepare_tile` with the active owner and an empty social selection. A client update, expired token or changed settings may require a full library launch. The tile contains no credentials.
7. On return, startup after a crash and in `game_launch_finish`, call `so_cleanup(prefix,parent,preserve_owner)`. Pass the current SteamID only with retention enabled. Otherwise pass zero. Also clear handoffs across affected prefixes before account switching, disabling retention, resetting a prefix, uninstalling or signing out. On logout remove the binding with `so_account_store(dir,NULL)` and wipe RAM with `so_account_clear`. Retry failed cleanup.

**Privacy.** The file `drive_c/ps5pcgl/online-session.txt` uses mode 0600 and its directory 0700. A single-use handoff expires after 180 s, lobby requests after 120 s. A chained launcher's freshness stamp lasts 15 s. Retention leaves a plaintext token in the prefix. File permissions do not protect against code running with the same permissions or privileged console access. Exclude names, IDs, response bodies and full paths from diagnostics.

## 6. Runtime and Wine

1. In a separate fork release add the [Wine patch](../../steam_online/runtime/1307-ntdll-ps5-emulate-debug-registers.patch) after 1306. If the number is taken, renumber and update provenance. Apply it to Wine sources inside the fork's patch series. It preserves 1108's cached reads, SUD field layout and FS repair while supporting four pages per instruction. Check both application orders and rebuild all of ntdll following the [fork procedure](FORK_TREE.md) and [runtime build](RUNTIME_BUILD.md). The `child_processes` capability alone does not establish Dr0–Dr7 emulation.
2. Add the three C files and their headers from `steam_online/runtime` to the title. In `native/wine64_main.c`, recognise only this module's readiness path. For this launch call `pw_online_begin` with the prefix before `pw_helper_start`. Retain the returned status and allow the game to run only when `pw_online_ready` returns 1. Route process launch failure, a missing server, timeout or invalid acknowledgement to controlled launch failure. The current `children_helper_start` discards the result. This check is required during integration.
3. On the title thread call `pw_online_poll` with monotonic time in ms, the current simultaneous L3 and R3 state and `title_notify`. It polls files at most once per 200 ms, limits messages to four per 10 s and requires a fresh press after a question. Call `pw_online_end` even on failure. Leave other helpers unchanged.

```ini
[debug]
env = PW_CHILDREN=1
env = PW_HELPER=Z:/data/ps5pcgamelauncher/steam-online/client/steam.exe
env = PW_HELPER_READY=60:ps5pcgl/steam-host.ready
env = PW_REAL_NETTABLES=1
```

For CEG use `steam-ceg.exe` and a 120 s timeout. Exclude `PW_SMALL_SECTIONS=1`. Never place a token in the profile or arguments.

## 7. Workshop

See [workshop.h](../../steam_online/workshop.h). Perform these operations between play sessions, under the game lock and within a single job. Serialize them with installation, export and other ZIP extraction work. A job specifies the prefix, AppID, owner and cancellation flag.

1. `so_subscriptions` reads the depot from appinfo and requests `mysubscriptions` via `PublishedFile.GetUserFiles#1`. The limit is 10 pages of 100. Show a warning for `complete == 0`. Always release the snapshot with `so_subscriptions_free`.
2. Join the list with `so_workshop_list` and `so_workshop_enabled` by ID. Passing zero to `so_workshop_enable` remembers the disabled state and removes the copy. Enabling permits a download on sync. `so_workshop_remove` only removes the local copy. A later sync can restore it.
3. `so_workshop_sync` downloads into a separate directory, verifies the files and retains the previous copy through replacement. It handles SteamPipe and legacy HTTPS files under `steamusercontent.com` with a SHA-1 in the URL. It rejects links and reserved names. Each item is limited to 32 GiB and each legacy file to 2 GiB minus one byte. Display `SoReport` counts. Automatic removal of missing subscriptions requires a complete successful pass. Manually placed folders and other owners' copies are preserved.
4. After changes, including partial success, call `so_workshop_export`. NULL as the second argument updates only `appworkshop_<appid>.acf` below `drive_c/Program Files (x86)/Steam/steamapps/workshop`. For offline play supply each trusted `steam_settings` directory after layer preparation. The generated `mods.json` includes manual mods and respects hand edits. Re-export repairs an incomplete view update. Players must trust the mods they install.

## 8. Verification and rollback

- **Local checks.** LLVM 18 built both Windows hosts. SDK v0.44 compiled PS5 objects. ASan and UBSan passed for core and module tests using the real profile, helper, PE, manifest and chunk parsers. Coverage includes ownership changes, denied licenses, Home tile mode, invitations, L3 + R3, expiry, cancellation, damaged files, both Workshop delivery paths, incomplete lists, recovery and manual mods. Managed memory returned to zero.
- **Valve package.** Fetched the manifest and 72,768,158 bytes for version 1797911173. SHA-256 `ae4f05b1baf411d7f560621f664fcdf23946a7b5e984e316bf93b449bbde6f7c`. The server returned 206 for a 128-byte range. The installation test replayed responses from local files. Valve libraries were never executed. Live CM, sign-in and game servers remain untested.
- **Wine.** Applied the patch to a copy of the project's source tree. Its output matched the compiled sources byte for byte. Built `signal_x86_64.o`, `virtual.o`, `thread.o`. Warnings about `fs32_sel` and a numeric format in `thread.c` also occur on the baseline. Full linking and hardware tests are pending.
- **Post-integration acceptance.** Back up saves, prefixes and the working runtime. Check offline play, switching back from online, x86 and x64, refused sign-in, network loss, client update, sign-out and changing accounts. With two accounts, verify presence, an achievement saved on Steam, invitations in both directions and P2P gameplay. Test first and subsequent launches of Space Marine and Duke Nukem Forever for CEG. For Workshop, check both download paths in-game, unsubscribing, a manually installed mod, low storage and power interruption. Keep the backlog item open until these checks pass.
- **Rollback.** Stop the game and helper, perform §5 cleanup for all prefixes, restore offline settings and regenerate profiles. Restore the previous application and matching runtime together. Keep saves and manual mods. If the CEG service changed a game executable, use normal Steam file verification. Revoke the Steam session if a token was exposed.
