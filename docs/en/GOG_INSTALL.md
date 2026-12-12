# GOG — installation, updates, “Verify files”

[Polska wersja](../GOG_INSTALL.md)

Status: stage 2 (2026-10-29), **implemented and tested on the host only** (fake TLS servers). The console
and the real GOG servers are untouched. Design: `docs/research/GOG_DESIGN.md` §3. PS5 acceptance: trials G5–G7 below.

## Flow

A GOG game has the folder `games/gog-<n>` and uses the same queue, `install.rec` record, storage devices, verification, moving
and removal as Steam and Epic. Download thread (`download_manager.c`, `job_install_gog`):

1. **Product**: `GAME_ID(PROVIDER_GOG, n)` → product id from the `gog-ids.bin` registry (`gog_registry_load(facts_dir)`,
   `gog_registry_product`). No entry (library not synchronized) = “Waiting” („Oczekiwanie”) with “Not connected to your GOG account” („Brak połączenia z kontem GOG”)
   (`depot.failed 4259`).
2. **Session**: copy of `GogToken` from `DownloadGogOps.session` (without an account: waiting, as with Epic).
3. **Build** (`content-system.gog.com/products/{id}/os/windows/builds?generation=2`, Bearer): the first public one
   (`branch == null`). Generation 1 → message “This game has no version to download through GOG Galaxy (older file format or
   offline installer only)” and `depot.failed 4252` (no v1 implementation). Another generation → 4251. No builds → 4253.
4. **Meta** (CDN, zlib or JSON) → `gog_parse_meta`. `clientSecret` is kept only in the plan's memory (`gog_plan_free` clears it).
5. **Owned products**: `embed.gog.com/user/data/games` (one request per install/update/repair).
6. **Depot selection** (`gog_meta_select`): language from the profile's “Game language” („Język gry”) (Steam name → BCP-47, `gog_language_code`,
   e.g. `polish` → `pl-PL`), fallback `en-US`, then the build's first language; 64-bit preferred; Galaxy depots (`isGogDepot`)
   always; DLC only if owned.
7. **Dependencies** (`content-system.gog.com/dependencies/repository?generation=2` → repository manifest): dependencies from
   `meta.dependencies` whose `executable.path` does not start with `__redist` go into the game folder as a separate package
   `GOG_DEPENDENCY_PACKAGE` (`0x2fffffff`). `__redist` (vcredist, DirectX, .NET…) is skipped (`depot.stage 4262` = count).
8. **Secure link** for each product (`…/products/{id}/secure_link?_version=2&generation=2&path=/`, Bearer) and the public
   `open_link` of the dependency store. A DLC with 403/404 is skipped with a note (`skipped`, `depot.failed 4258`); a 401 of the account token
   = waiting for the account (`DL_ERR_OFFLINE`), never "no license".
9. **Depot manifests** (`gog-cdn-fastly.gog.com`, fallback `cdn.gog.com`; `…/content-system/v2/meta/<galaxy_path>`, dependencies
   `…/v2/dependencies/meta/…`) → `gog_install_model` → one `EpicManifest` (format `EPIC_MANIFEST_GOG`) per package.
10. **Engine** `epic_install_package` with the GOG chunk source (`gog_cdn.c`), then `DepotDirectory` (empty folders),
    record, `gog-game.bin` (`gog_install_info_build`, docs/GOG_LAUNCH.md) and the state “Installed” („Zainstalowano”).

## Generalization of the Epic engine (GOG_DESIGN §3.6)

| Element | Change | Epic |
| --- | --- | --- |
| `EpicPackageSpec.source` (`EpicChunkSource`) | chunk address on the mirror, decoding, renewal on 401/403 (≤ `EPIC_INSTALL_RENEWALS` = 3 per chunk; source: ≤ `GOG_SOURCE_RENEWALS` = 3 new links per run; a second thread within 3 s uses the already renewed one) | `source == NULL`: Epic path unchanged |
| File hash | `file_check`: SHA-1 (Epic), MD5 of the file (`EPIC_FILE_HASH_MD5`) or MD5 of each part against the MD5 of the chunk window (`EPIC_FILE_HASH_PARTS`, multi-part files without `md5`); bits computed only for the GOG format | unchanged |
| Names in `.ps5steam` | package with the GOG provider: `gog-manifest-`, `gog-journal-`, `gog-stage-`, `gog-direct-<pkg>`; `commit-<pkg>` shared | `epic-…` unchanged |
| Saved manifest | `STORED_VERSION_GOG` = 2 only for the GOG format (windows up to 24 MiB); Epic still writes version 1 byte for byte (an older application reads it), reading accepts both | unchanged |
| Buffers | GOG: compressed buffer = exact `compressedSize` of the plan's largest chunk, window = largest window; number of threads from the budget (`buffer_budget / (comp + window)`) | unchanged |
| Texts | `epic_install_error_text_for(code, PROVIDER_GOG)` | unchanged |

The GOG model in `EpicManifest`: chunk = one `compressedMd5` (GUID), `file_size` = `compressedSize`, `window_size` = `size`,
`sha[0..15]` = MD5 of the window (`has_sha` 2), `group` = product slot in the source (game, DLC). File: part = whole chunk.
A multi-part file without `md5`: `sha` = MD5 of the list of part MD5s + `PRTS` (different lists = different files for the update plan).
The same name in several depots (case-insensitive, like gogdl): the later depot wins. A chunk shared by
files/depots is downloaded once. `body_sha[0..15]` = MD5 of the identifiers of the selected manifests; `manifest_gid` in the record =
first 8 bytes, `build_id` = CRC-32 of the `buildId` text.

## GOG chunk

`gog_chunk_decode`: MD5 of the bytes from the network = `compressedMd5` → zlib (tinfl, whole stream, exact size) → MD5 of the window =
`md5`. Otherwise: next mirror. Address: `parameters.path += "/" + galaxy_path(compressedMd5)`, then substitution of
`{key}` in `url_format` (e.g. `{base_url}/token=…{path}`); mirrors by descending `priority`. The `url` variant (open_link) =
`url + "/" + galaxy_path`. Addresses and the tokens in them are secrets: cleared, never in logs.

## Updates, “Verify files” („Sprawdź pliki”), removal, moving

- **Update check** (`check_gog`): builds + meta + owned + selection (no manifests); a different hash of the selected
  manifests (new build, different language, new/lost DLC) = `DL_UPDATE_AVAILABLE`.
- **Update**: a new plan against the saved manifest — unchanged files stay, changed ones are downloaded in full (no
  xdelta3 patches), removed ones disappear; a dependency package that dropped out is removed.
- **“Verify files”**: `job_verify_epic` (shared) reads `gog-manifest-*.bin` and checks MD5/parts without the network. Damage →
  repair via `gog_repair` (account required: without it, waiting), only the chunks of damaged files are downloaded.
- **Removal and moving**: shared (`install_store`), no GOG code.

## Diagnostics (codes and numbers only)

| Event | Code | Value |
| --- | --- | --- |
| `depot.failed` | 4250 engine (`EPIC_INSTALL_E_*`), 4251 generation, 4252 v1 only, 4253 builds (status), 4254 meta (status), 4255 manifest/dependencies (status or −parser code), 4256 secure link (status), 4257 last chunk error (HTTP or −`EPIC_CHUNK_E_*`), 4258 DLC skipped (status), 4259 product missing from the registry | |
| `depot.stage` | 4260 selected depots, 4261 start task found (0/1), 4262 skipped `__redist`, 4263 dependencies in the game folder, 4264 secure link renewals | counts |

## Host tests

`tests/test_gog_install.py` (7 tests, harness `download_manager_harness.c`: `gogon`, `gogready`, `gogreg`, `goginfo`):
full installation (two mirrors, mirror failure, shared chunk, multi-part file without md5, DLC, DOSBox, `__redist`
skipped, `DepotDirectory`, `gog-game.bin`), renewal of an expired link, rejected DLC, 401 → waiting, generation 1
→ error, no account/registry entry, update check + differential update + “Verify files” with repair,
uninstallation. Epic regression: `tests.test_epic_install` (assertions unchanged), `tests.test_download_manager`.
`tests/test_gog_launch.py`: model (depot merging) and `.info` files.

## UNVERIFIED / out of scope

- Semantics of mirror `priority` and the secure link lifetime (trial G5).
- Size before installation (`download_query_size`) for GOG is not done: the UI shows “Size unknown” („Rozmiar nieznany”), like Epic.
- v1 builds, small files container, xdelta3 patches, branches (`branch`) — not done.
- Large manifests: all depots of a package are parsed (cJSON within the budget) before merging; no streaming parser.
- Moving a GOG game between storage devices has no dedicated test (shared code).
- The update check queries the dependency repository for every game with dependencies.

## PS5 trials

| Trial | Steps | Criterion |
| --- | --- | --- |
| **G5** Installing a small v2 game | Install → watch progress → “Verify files” | state “Installed”; “Verify files” = 0 errors; logs contain only `depot.*` codes 4250–4264 |
| **G6** Game with DOSBox/ScummVM | Install a GOG classic | dependency files in the game folder (`DOSBOX/…`), `__redist` absent |
| **G7** Repair | delete one game file via FTP → “Verify files” | state damaged → the repair downloads only that file (downloaded bytes ≈ file size) |
