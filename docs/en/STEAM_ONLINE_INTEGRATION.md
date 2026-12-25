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

## Client selection and compatibility

The first Online install and the settings worker use a verified HTTPS GET of `steam_client_win64` with a generic user agent and no account data. Only the complete first `win64` object is parsed. The player’s decision refers to the same `bins_win64` descriptor shown in the window. The worker serializes installs with app and runtime jobs. The game lock excludes launches and Workshop operations. The private parent stores the inventory digest separately from the client directory. Staging is verified before moving the old tree aside. Recovery restores it if the second rename did not finish.

`resolver.c` reads file-backed PE sections as data. It follows MSVC RTTI to each map’s primary vtable and checks method labels referenced by RIP-relative loads or immediate pushes. Ownership uses public SteamApps009. Its private counterpart is a test of drift (181 to 182), never called. For CEG the service has a named export, `SteamService_StartThread`.

The `CLIENTENGINE_INTERFACE_VERSION005` string and the five code patterns are preliminary checks. The concrete engine vtable grew from 81 to 84 entries between the two examined builds. The helpers rebuild the slot table from the measured DLL before loading it. A known client digest also requires the recorded layout. An unknown digest can pass with a unique match for every method. Indices are 16-bit with a 512-entry search limit. The older byte tables are rebuilt locally.

On both architectures in both packages, the constructors install `IClientUserMap`, `IClientFriendsMap` and `IClientSharedConnectionMap` in the fields returned by slots 8, 13 and 69 (24, 32, 280 bytes on x64 and 20, 24, 148 on x86). Slot 14 returns `IClientUtilsMap` from the pipe record. Each map inherits the corresponding interface at offset zero through `InterfaceMapBase`. The helpers verify the exact `CSteamClient` vtable and slot 2’s nonzero user and pipe. Before invoking any returned interface and again before giving Valve the token, they check each live vptr, complete object locator, primary nonvirtual base chain and method addresses within the loaded DLL. Only the vptr word itself can come from the heap, via a checked OS read. These checks establish interface layout, not the semantics of arbitrary future machine code.

The private receipt binds the entire inventory and both 16-bit slot tables to their DLLs. Each helper compares all 40 index bytes, then dispatches only through its own reconstructed table. The on-disk table is a cross-check. The installer uses a bounded 256 KiB inventory buffer. A receipt left by an interrupted install can be replaced only if neither active nor prior client owns it. A change to the launcher version or either helper digest triggers local resolution again, including missing modes.

The settings worker takes `game_lock` for recovery and again for the final identity check and swap. Downloads, unpacking, verification, progress and the cancellation boundary run outside it. The system update mutex is released before trying the game lock. The initial launch installer already runs under the game lock. Repair can replace the same version only after verification fails. The only permitted downgrade is the explicitly accepted fallback package for a failed or missing mode.

The helper durably records the mode and measured client digest before the first `LoadLibrary`, then replaces this marker before login. Stages 04, 05 and 13 trigger immediate recovery. Two unfinished early starts in one mode also trigger it. Stage 07 identifies an interface mismatch. Only proven mismatches on unreviewed DLLs can suppress a version, scoped to the mode, app version and helper digests. File, allocation and handle failures, login and network errors do not create such a verdict.

Recovery journals the action before consuming `.client-result`. Invalid records are discarded. Replaying a power cut cannot count one start twice. Keep `.client-prior` until all modes supported by that client report ready or the new client reaches three successful starts. A failed trial restores the backup or offers 1792618285 if no backup exists. Free-space checks budget the new tree and archive alongside retained clients.

Run `steam_online/tests/run.py` with `--valve VDF ZIP --second VDF ZIP` for the two reviewed builds, mutation tests and an upgrade. Never execute or commit the inputs.
