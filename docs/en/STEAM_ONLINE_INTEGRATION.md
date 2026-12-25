# Steam Online for developers

[Polska wersja](../STEAM_ONLINE_INTEGRATION.md)

[Player guide](STEAM_ONLINE.md) · [Runtime .45](RUNTIME_45.md) · [Code origins](DEPENDENCIES.md)

- `scripts/native_app.py` compiles [steam_online](../../steam_online) and the shared helper core. LLVM 18 builds both PE files from source. Before packaging, compare their SHA-256 hashes with `host_sha` in `client.c`. Valve client 1792618285 is fetched at game launch and stays outside the app package.
- Installation checks the complete archive inventory. Later launches verify DLL and EXE hashes while allowing changes to client data. Unexpected executables and libraries in the client root or `bin` are rejected. The session worker rechecks only the selected host and the libraries it loads. Hashing supports cancellation.
- The CEG scan skips installation metadata, redistributables and programs without PE signatures. Search limits set `SoCeg.incomplete`. Confirmed matches still count. A partial scan with no matches starts standard Online with a hint. CEG reserves all five entries for required variables, leaving saved settings intact.
- Only recognized partial downloads are eligible for removal. The installer preserves the current archive. Workshop prunes after a complete sync and on item removal. Incomplete lists never authorize pruning.
- `provider_steam.c` registers optional functions in `SteamNative`. The session worker reads QR response field 6 and handles events 766/767. It sends 716/815 outside the receiver after consent. The UI gets rows with i18n keys and display text.
- Under the game lock, restore originals, scan for CEG and reserve four or five rows in `build_spec`. Write `pending-*` before handoff. Only a successful `so_cleanup` permits replacing the record with `kept-*` for a consenting owner or dropping it. The `ids-*` records allow removal of owned ID files on return to offline play. Keep the `steam-online` directory and handoffs private.
- Workshop runs as a single operation between sessions. Refresh the ACF after changes and `mods.json` after installing the emulation layer. Presets never transfer consent.

Run `python3 -m unittest tests.test_steam_online tests.test_runtime45` and `python3 steam_online/tests/run.py --toolchain .toolchain` on the host. The `--fork` option also accepts a tree with 0165 applied and then tests the integrated title code.
