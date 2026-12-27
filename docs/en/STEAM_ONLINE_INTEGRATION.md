# Steam Online for developers

[Polska wersja](../STEAM_ONLINE_INTEGRATION.md)

[Player guide](STEAM_ONLINE.md) · [Runtime .45](RUNTIME_45.md) · [Code origins](DEPENDENCIES.md)

- `scripts/native_app.py` compiles [steam_online](../../steam_online) and the shared helper core. LLVM 18 builds both PE files from source. Before packaging, compare their SHA-256 hashes with `host_sha` in `client.c`. Valve files stay outside the app package.
- Installation checks the complete archive inventory. Later launches verify DLL and EXE hashes while allowing changes to client data. Unexpected executables and libraries in the client root or `bin` are rejected. The session worker rechecks only the selected host and the libraries it loads. Hashing supports cancellation.
- The CEG scan skips installation metadata, redistributables and programs without PE signatures. Search limits set `SoCeg.incomplete`. Confirmed matches still count. A partial scan with no matches starts standard Online with a hint. CEG reserves all five entries for required variables, leaving saved settings intact.
- Only recognized partial downloads are eligible for removal. The installer preserves the current archive. Workshop prunes after a complete sync and on item removal. Incomplete lists never authorize pruning.
- `provider_steam.c` registers optional functions in `SteamNative`. The session worker reads QR response field 6 and handles events 766/767. It sends 716/815 outside the receiver after consent. The UI gets rows with i18n keys and display text.
- Under the game lock, restore originals, scan for CEG and reserve four or five rows in `build_spec`. Write `pending-*` before handoff. Only a successful `so_cleanup` permits replacing the record with `kept-*` for a consenting owner or dropping it. The `ids-*` records allow removal of owned ID files on return to offline play. Keep the `steam-online` directory and handoffs private.
- Workshop runs as a single operation between sessions. Refresh the ACF after changes and `mods.json` after installing the emulation layer. Presets never transfer consent.

Run `python3 -m unittest tests.test_steam_online tests.test_runtime45` and `python3 steam_online/tests/run.py --toolchain .toolchain` on the host. The `--fork` option also accepts a tree with 0165 applied and then tests the integrated title code.

## Title filesystem and startup

The 13.60 trial reached `library()` and left the ACF. The session is only written after `prepare_game()`. Both normal and kept-tile starts now publish [the Steam library entry](STEAM_INSTALL_L2.md) before removing the old registry setting, restoring the Steam API and placing the game IDs. No runtime capability or PE change is required.

**Why the game stays on Z:** `pw_wine_launch_parse` accepts both drive letters. In runtime .45, `native/wine64_main.c` passes the executable to Wine and maps the working directory with `src/pw_wine_launch.c`. C: becomes the prefix's physical `drive_c` path. Only Wine's wrapped lookups probe `.pw-symlinks` after a miss. `pw_cwd_set` stores a lexical path. The native `pw_game_ini_cleanup` later accesses `runtime.ini` at that physical path, which can miss the game. With `--fork`, the test runs the real mapper and `pw_cwd_links_parse`/`pw_cwd_follow` on the generated table and checks that only Wine resolves the C: alias.

- The profile keeps `windows_dir` empty. Executable, working directory, game-local saves, `GameInstall` Cloud rules and ID files all address the original installation. Valve uses `libraryfolders.vdf` and the matching C: manifest. `PW_HELPER` points directly to the private client on Z:. The ready file and account handoff live under `drive_c/ps5pcgl`.
- The separate launcher-to-game handoff requires two environment rows. Online reserves four or five of the five available. `dos_to_rel` only accepts Z: and `game_launch_finish` ignores that handoff for recent online launches. `runtime_session_find` matches the log header to the journal by game and start time. Crash classification, return arguments and session state use the session, profile and log records independently of the library alias.

### Filesystem audit

`scripts/native_app.py` selects the GPU bindings. The 13.60 disassembly in `platform-shims.txt` establishes wrapper behavior. The pinned SDK's `platform/src/directory.c` supplies descriptor bookkeeping. The successful account, index and manifest writes are evidence for internal storage. USB permission and directory-sync failures below are conservative host tests. The disassembly does not establish a particular mount's error codes.

| Call or condition | Title behavior | Call sites and handling |
| --- | --- | --- |
| `symlink` | Fails with `EPERM` | `runtime_prospero.c` publishes the bounded Wine table for Online. Offline keeps the existing native-link path and fallback. |
| `readlink` | `lstat` failure passes through, otherwise `EINVAL` | Only an actual `S_ISLNK` in publication or release needs it. Never read a table through a link. Refuse an unreadable native link. |
| `link` | Fails with `EOPNOTSUPP` | Optional `redist_pool.c` publication already falls back to rename. Neither Steam restoration nor ID creation requires a hard link. |
| `access` | `F_OK` uses stat, execute checks mode, read/write use mode or open | No permission preflight in the online chain. `psfwd_tile.c` checks a cover during separate tile creation. Use actual opens and writes for launch. |
| `statvfs`, `fstatvfs` | Fixed 32 KiB units, 64 GiB total, 16 GiB available after stat | No launch decisions use those figures. `release_fetch_space` and prefix checks use `app_paths_free_bytes` and the kernel `fstatfs` query. |
| `futimens`, `utimensat` | Ordinary times truncate to microseconds, both NOW or null work, mixed sentinels fail with `ENOSYS` | Unused here. Cloud uses `futimes`. `online_refresh` validates the header and rewrites timestamp digits with `pread`/`pwrite` and file sync. |
| `posix_fallocate` | Extends regular files with 16 KiB zero writes, returns an error number | Unused. `so_partial`, `so_range`, unzip and Workshop stream data and check writes. |
| `openat`, `mkdirat`, `fstatat`, `renameat`, `unlinkat` | Rebuild paths within 1,024 bytes using 64 tracked directories. Untracked relative bases fail with `ENOSYS`. Rename resolves both bases. | `storage.c` opens roots with `AT_FDCWD` and walks components with tracked descriptors. `client.c`, `ceg.c`, `session.c`, `steam_online_store.c`, Workshop and `game_data.c` use registered bases. No plain `open` or `dup` as a relative base. Operations remain serialized with Wine stopped. |
| `fdopendir`, `dirfd`, `closedir` | A directory stream owns its input descriptor. No new path registration. Non-directory gives `ENOTDIR`. | CEG, client scans, Workshop, partial pruning, recursive removal and journal enumeration use tracked opens. Close the fd on conversion failure. `steamworks_restore` and Cloud use `getdents` on the title. |
| `O_NOFOLLOW`, `AT_SYMLINK_NOFOLLOW`, `fchmodat` | Open passes flags through. Stat selects `lstat`. `fchmodat` ignores flags and calls `chmod`. | Avoid `fchmodat`. Open components separately in `so_dir`, inspect real parents in the prefix and reject links at private files. `steamworks_layer.c` normalizes `EMLINK`/`ELOOP`. Reset and purge unlink entries without resolving table targets. |
| `st_nlink` | PFS can report zero, multiple links are unsafe for owned files | `so_file`, `so_atomic`, `so_partial`, CEG, client inventory, pending/kept markers, refresh and Wine table accept zero or one and reject or skip multiple links. The native settings check limits the zero exception to private roots. The generic release downloader's exact-one check is outside this path. Online uses its own partials and `release_fetch_unzip`. |
| `fchmod`, `fsync` on files and directories | Internal operations reached in the trial. A real error must be preserved. | `private_dir`, `kept`, session setup and private atomic files require 0700/0600. Client swaps, receipts, journal markers, cleanup, registry, profiles and launch journal retain sync checks. Failed handoff cleanup keeps the recovery index. Steamworks and Cloud sync file data and attempt parent sync. |
| USB exFAT | Case-insensitive, no links or meaningful Unix modes | Create public ID and marker exclusively without chmod. Reuse an equal shipped ID, reject a mismatch and delete only a marked exact match. Installation caches and exported Workshop metadata do not require mode changes. Credentials remain private. |

`steam_online_app.c` delegates storage. Friends, menu, subscriptions and the resolver add no relative filesystem bases. `game_online_originals` restores managed copies before the scan. `steamworks_restore` checks the original and uses a same-directory temporary file, file sync and rename. Prefix copy and registry edits, presets, profile, list and launch journal stay internal. Cloud runs before the final account check. Cancellation or refused LoadExec revokes the handoff. Recovery clears credentials unless explicitly kept by the same owner. The ID index remains until cleanup has the current game folder.

### Numeric failure stages

The screen identifies Steam Online and shows a translated reason. The issue's `codes` field carries the same `online=N` from `steam_online_stage.h`. Only the allowlisted number is added. No names, identifiers, path strings or free-form notes enter that field.

| Codes | Operations in order |
| --- | --- |
| 100–107 | Runtime support, recovery, previous IDs, originals, CEG scan, mode check, reservation, client installation |
| 108–115 | Game selection, prefix, Steam2 cleanup, environment plan, login, pending index, authorization, social selection |
| 116–123 | Client verification, cleanup, session directory, library/ACF, **120 library link**, **121 registry**, **122 Steam API restore**, **123 game ID files** |
| 124–130 | Invites, session write, kept tile, profile, list/start checks, **129 refresh after Cloud**, **130 runtime launch** |
| 200–213 | 200 plus the validated runtime `PW_ONLINE` failure stage 0–13. Example 208 is a sign-in refusal. |

Run `python3 -m unittest tests.test_steam_online tests.test_steam_install_l2 tests.test_steam_online_privacy tests.test_issue_report`. The integrated fixture uses a synthetic account, client and launch backend. It covers internal storage and USB for x64 and 32-bit CEG. For the standalone suite, `--reuse-hosts` checks already built images against the pins and `--fork` adds the source-level path test. The archive tests read local Valve packages as data. Console checks still include Valve discovery, helper sign-in and readiness, a real LoadExec, game-local saves and return on both volumes.

### Title startup stages

The launcher keeps `online_failure` for exact host records and `online_start_stage` for title startup. Both use the same numeric stage on the result screen and in the issue report. A validated nonzero host stage wins. Stage zero without newer evidence retains code 200. No stage is guessed from a leftover ID marker. See [runtime .45](RUNTIME_45.md) for the private log grammar and import checks.

| Code | Last evidence before failure |
| --- | --- |
| 220 | Online title selected, no channel result yet |
| 221 | Channel opening or setup, check `channel` for errno |
| 222 | Helper startup requested, no child acknowledgement yet |
| 223 | Child acknowledged or waiting for the host |
| 224 | Ready response under validation, game load still gated |
| 225–227 | Timeout, early child exit, loader or server hook setup failure |
| 228–230 | Missing program, environment unavailable, Wine server socket unavailable |
| 231–232 | Invalid ready response, path mapping failure |

**Verified from the sources.** With the in-title runtime kit, `wine64_main.c` selects the kit’s `pw_child.elf` and ntdll. The standalone title checks app0 and the sandbox path. `pw_helper_start` maps the configured `Z:/data/.../client/steam.exe` or `steam-ceg.exe` to its native file and converts slashes for Wine. `pw_helper_env` keeps `WINEPREFIX` and `WINEDEBUG=-all`, removes the helper and parent launch variables and supplies headless child flags. The child receives the server socket, restores the environment and starts Wine with the helper’s absolute Windows path. The loader’s READY means a Wine thread started. It does not confirm the first PE instruction.

The PE derives `g_dir` from `GetModuleFileNameW`. Session input and responses use absolute `C:\ps5pcgl` paths. The executable’s folder supplies `.slots64` or `.slots32` and the client libraries before `SetCurrentDirectoryW`. The helper validates the session, slot table, file identity and interface layout before `ClientResult(SHC_BEGIN)`. That function creates `.client-result.tmp` beside the executable, writes 65 bytes, flushes, closes and moves it to `.client-result` before loading the Valve DLL. A missing result alone cannot distinguish failure to enter the PE from an earlier check or write failure.

**Console only.** The app creates private directories and helpers with 0700 and session and slot files with 0600. The child runs under elfldr’s credentials. A successful parent open does not establish that the child can traverse both trees, read the session and slot files, or create, flush and rename files in both directories. Check the sequence through `spawned`, `wait`, `status` and `game` on both architectures. Do not loosen permissions or copy account data into logs.

## Client selection and compatibility

The first Online install and the settings worker use a verified HTTPS GET of `steam_client_win64` with a generic user agent and no account data. Only the complete first `win64` object is parsed. The player’s decision refers to the same `bins_win64` descriptor shown in the window. The worker serializes installs with app and runtime jobs. The game lock excludes launches and Workshop operations. The private parent stores the inventory digest separately from the client directory. Staging is verified before moving the old tree aside. Recovery restores it if the second rename did not finish.

`resolver.c` reads file-backed PE sections as data. It follows MSVC RTTI to each map’s primary vtable and checks method labels referenced by RIP-relative loads or immediate pushes. Ownership uses public SteamApps009. Its private counterpart is a test of drift (181 to 182), never called. For CEG the service has a named export, `SteamService_StartThread`.

The `CLIENTENGINE_INTERFACE_VERSION005` string and the five code patterns are preliminary checks. The concrete engine vtable grew from 81 to 84 entries between the two examined builds. The helpers rebuild the slot table from the measured DLL before loading it. A known client digest also requires the recorded layout. An unknown digest can pass with a unique match for every method. Indices are 16-bit with a 512-entry search limit. The older byte tables are rebuilt locally.

On both architectures in both packages, the constructors install `IClientUserMap`, `IClientFriendsMap` and `IClientSharedConnectionMap` in the fields returned by slots 8, 13 and 69 (24, 32, 280 bytes on x64 and 20, 24, 148 on x86). Slot 14 returns `IClientUtilsMap` from the pipe record. Each map inherits the corresponding interface at offset zero through `InterfaceMapBase`. The helpers verify the exact `CSteamClient` vtable and slot 2’s nonzero user and pipe. Before invoking any returned interface and again before giving Valve the token, they check each live vptr, complete object locator, primary nonvirtual base chain and method addresses within the loaded DLL. Only the vptr word itself can come from the heap, via a checked OS read. These checks establish interface layout, not the semantics of arbitrary future machine code.

The private receipt binds the entire inventory and both 16-bit slot tables to their DLLs. Each helper compares all 40 index bytes, then dispatches only through its own reconstructed table. The on-disk table is a cross-check. The installer uses a bounded 256 KiB inventory buffer. A receipt left by an interrupted install can be replaced only if neither active nor prior client owns it. A change to the launcher version or either helper digest triggers local resolution again, including missing modes.

The settings worker takes `game_lock` for recovery and again for the final identity check and swap. Downloads, unpacking, verification, progress and the cancellation boundary run outside it. The system update mutex is released before trying the game lock. The final swap retries a busy lock for up to two seconds. The initial launch installer already runs under the game lock. Repair can replace the same version only after verification fails. The only permitted downgrade is the explicitly accepted fallback package for a failed or missing mode.

The helper durably records the mode and measured client digest before the first `LoadLibrary`, then replaces this marker before login. Stages 04, 05 and 13 trigger immediate recovery. Two unfinished early starts or three consecutive `RETRY` results in one mode also trigger it. `PASSED` resets the counter for that mode. A scoped failed-start record survives rollback and fallback installation. It silences startup offers and adds a warning to manual offers. Stage 07 identifies an interface mismatch. Only proven mismatches on unreviewed DLLs can suppress a version, scoped to the mode, app version and helper digests. File, allocation and handle failures, login and network errors do not create such a verdict.

Recovery journals the action before consuming `.client-result`. Invalid records are discarded. Replaying a power cut cannot count one start twice. Keep `.client-prior` until all modes supported by that client report ready or the new client reaches three successful starts. A failed trial restores the backup or offers 1792618285 if no backup exists. Free-space checks budget the new tree and archive alongside retained clients.

Run `steam_online/tests/run.py` with `--valve VDF ZIP --second VDF ZIP` for the two reviewed builds, mutation tests and an upgrade. Never execute or commit the inputs.
