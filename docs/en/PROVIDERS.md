# Item 65 — game providers (platform interface)

[Polska wersja](../PROVIDERS.md)

Design: `docs/research/DESIGN_H.md` §1 (the decisions in §0a are final). Implementation: 2026-10-26, night
(`docs/NIGHT_PLAN_2026-10-26.md`, step 5). Acceptance: `docs/PROVIDERS_VERIFICATION.md`.

## Goal

Steam stops being the only, hard-coded platform. Account, library and covers work through a single table
of operations `ProviderOps` (`src/provider.h`). Steam is the first provider, Epic Games joins in steps 7–8 of the night plan.
Behaviour for the Steam user does not change: the same files, the same CM requests, the same paths.

## Game identity — `src/game_id.h`

- The game identifier is still a `uint32_t`. **The 4 upper bits indicate the provider**, the 28 lower bits are the local number:
  `PROVIDER_STEAM=0`, `PROVIDER_EPIC=1`, `PROVIDER_GOG=2`, `PROVIDER_LOCAL=3`.
- Steam has number 0, so **the AppID is the game identifier without any migration**. All files, caches, profiles,
  prospero-win prefixes and tiles remain valid.
- A Steam AppID ≥ 2^28 is explicitly rejected. `steam_catalog.c` skips such an AppID in the library, and
  `steam_native_asset` and `sgdb_grids` return `STEAM_IO_PROTOCOL`. Today the highest AppIDs are below 4·10^6.
- The name stem (`game_id_stem`) has the form `<key>-<number>`: `steam-440`, `epic-7`, `gog-3`. The parser
  `game_id_parse_stem` accepts only known keys, numbers without a leading zero and numbers in the range 1..2^28−1.
- The stem is used by `app_paths_build` (`APP_PATH_GAME_PROFILE`, `APP_PATH_GAME`, `APP_PATH_PW_PROFILE`,
  `APP_PATH_PW_PREFIX`), `game_profile` (record `profiles/<stem>.bin`), `install_store` (`<games>/<stem>`,
  scan of the directories of all providers) and `runtime_profile_id`. For Steam the result is byte for byte the same as before.
  Test: `GameIdTests` in `tests/test_provider_contract.py`.

## Interface — `src/provider.h`, `src/provider.c`

- `ProviderOps` covers:
  - account: `create`, `destroy`, `login_begin`, `login_poll`, `login_cancel`, `restore`, `reconnect`,
    `interrupt`, `logout`, `finish_logout`, `status`;
  - library: `library`, optionally `probe`;
  - covers: `artwork_known`, `cover`, `artwork_refs`, `asset`.

  The calls are synchronous and are executed by the network client's worker thread, as `steam_native_*` used to be.
- Compared with the sketch in DESIGN_H §1.3 there are a few changes:
  - `ProviderLogin` and `ProviderAccount` were merged into a single `ProviderStatus` (state, result, session medium, QR,
    user code, owner). The states are the `auth_states` codes from the contract (0–9), common to all platforms.
  - Steam needs the `reconnect`, `interrupt` and `finish_logout` operations. Today's client cycle (modes 8–18)
    uses them.
  - The cover operations **do not require a provider instance**, because the “images” client has no session. The provider
    is chosen by the bits of the game identifier (`provider_for_game`).
  - Candidates for large covers (`artwork_refs`) moved from `steam_backend.h` to the provider. Steam returns, in order:
    2x, 1x, the capsule from PICS and its `_2x` variant; for the background: `library_hero.jpg`.
  - The `playtime` function was not created. Playtime arrives together with the library (`MetadataSnapshot`), and missing data
    is explicit (`has_playtime=0`).
- The registry `provider_register` / `provider_ops` / `provider_for_game` is lock-free (atomic pointers).
  Registering the same table again is allowed. Another table with the same number gets `EEXIST`, and
  a mismatched key or a missing required operation — `EINVAL`. The network client registers Steam on creation.
- Return codes: `0` or the common transport codes `STEAM_IO_*`. The Epic modules already map their errors onto them.

## Steam behind the interface — `src/provider_steam.c`

- It is a thin adapter. The instance is `SteamNative` itself, and every operation calls an existing `steam_native_*` function.
  The guard `game_id_steam_appid` blocks identifiers of other providers before any request is made.
- `network_client.c` + `steam_backend.h` use the `provider_ops` and `provider` fields instead of `SteamNative *native`.
  Modes 8–18, the order of calls, diagnostics and files remained unchanged. Covers (modes 19–23) choose
  the provider by the game identifier.
- Native calls (`network_native_call`: download manager, Steam Cloud) still take `SteamNative *`
  (`provider_steam_native`). The client executes them only when its provider is Steam.

## Session per provider — `src/session_store.c`

- Each provider has one AES-256-GCM envelope with its own random installation key. Private files (0600):
  `<key>-session.bin`, `<key>-session.key`, lock `<key>-session.lock`, and during logout
  `<key>-logout.pending`.
- The content is opaque to the store (≤ 8192 B):
  - Steam stores the token as text. The file has the same format as before (`PS5SESS1`, `PS5LOGOUT1`),
    and `steam_session_store.c` is now a wrapper.
  - Epic stores the refresh token record (`PS5EPIC1`). `epic_auth_store_*` is also a wrapper, and the format
    remained compatible with the `test_epic_auth` tests.
  - GOG has a prepared format `PS5GOG01`. The `local` provider has no session (−1).
- A record moved under another provider's name fails authentication, because each provider has its own key.
  Logging out of one provider does not touch the others.

## Steps 5–7 (installation, Cloud, launching) — the night's decision

Steps 5–7 from DESIGN_H §1.4 require extracting `ProviderInstaller` from `download_manager.c` (2085 lines), `cloud_sync.c`
from `steam_cloud.c` and `launch_prepare` from `game_launch.c`. Today only one implementation exists (Steam), and the Epic modules
(`epic_manifest/chunk/cloud/launch`) are not hooked in yet. So in this step **hook-point types**
(`ProviderInstaller`, `ProviderCloud`, `ProviderLaunch`) and **guards** were created:

- `download_enqueue_*` for a game of another provider returns `-1` with `ENOTSUP`. The queue and the journal remain untouched.
- `game_launch_prepare/start` returns `GAME_LAUNCH_E_UNAVAILABLE` with the reason “Launching games of this platform is not
  supported yet.” („Uruchamianie gier tej platformy nie jest jeszcze obsługiwane.”), before any file is created.
- `psfwd_forwarder_json` (tile `steam:<id>`) accepts only Steam identifiers.
- Review (2026-10-26): `install_scan` sees the `<key>-<number>` folders of every provider (common record format,
  recovery after an interruption works for all). Therefore all entry points of the download manager that ask
  Steam about a game also reject foreign identifiers (`ENOTSUP`, without a request to CM): `download_check_updates`
  (and checking all games skips games of other providers), `download_query_size`, `download_app_dlc`,
  `download_app_info`, `download_cloud_sync` and `download_cloud_pending_add`. Previously an `epic-<n>` folder
  with a valid record went into the update check and sent to Steam PICS an identifier that is not an
  AppID (test `test_scanned_games_of_other_providers_never_reach_steam_pics_or_cloud`).

We do the extraction together with the second implementation (step 8 of the night plan, Epic B), so that the installer interface is created
for two real cases, not in advance. The `test_download_manager` and `test_game_launch` tests pass without changes to
assertions, only guard tests were added.

**Epic B (2026-10-26, night):** Epic games pass through the guards when the application has an Epic account
(`DownloadConfig.epic`, `GameLaunchOps.epic_*`): the queue, update checking, Cloud and start branch on
`GAME_ID_PROVIDER` (`docs/EPIC_INSTALL.md`, `EPIC_LAUNCH.md`, `EPIC_CLOUD.md`). Without these hooks (e.g. Steam tests,
a build without an Epic account) the guards work as above. The common interface `ProviderInstaller/Cloud/Launch` still has not
been created — the night's decision in `DESIGN_H.md` §3.2. The Home tile and the size query remain Steam-only.

## Contract tests — `tests/test_provider_contract.py`

The same suite (`ProviderContract`) is run for two providers:

- **Steam**: the real `provider_steam.c` + `steam_native.c` + `steam_catalog.c` on a scripted CM
  (`tests/provider_contract_fake.c`: requests, PICS streams, messages, the public cover CDN);
- **fake provider** (`tests/provider_fake.c`): GOG identifiers, device code login, session
  in `gog-session.bin`.

The suite checks:

- identity and the registry;
- initial state without secrets;
- QR and cancellation, which clears it;
- login with an owner;
- refusal and expiry as different final states;
- interruption and reconnection as the same owner;
- the session only in its own files (0600, encrypted) and its restoration;
- the restore lock until logout completes;
- a library with tagged, unique identifiers and the limit of 20,000;
- covers only for the owner's games;
- rejection of other providers' identifiers without any network request.

In every test the `memory_budget` counter returns to zero, and the CM consumes every scheduled step.

## Epic Games — `src/provider_epic.c` (Epic A, `docs/EPIC_ACCOUNT.md`)

- The second registered provider. The instance is driven by the Epic account thread (`epic_account.c`), not by `NetworkClient`.
- New **optional** operation `artwork_owner(out, capacity)`: the key of the account whose artwork the provider knows (Epic: 32 hex).
  The cover client (`steam_backend.h`, `job_owner_locked`) takes the cache owner for this provider's games from it; for
  Steam the owner remains the account from the status (`cover_owner`). The registry does not require this operation (Steam and the fake
  provider do not have it).
- `library()` returns `ContractApp` with `source_type` `game` / `dlc` / `third_party` (a game of the publisher's launcher).

## Risks and next steps

- Steps 5–7 (installer, Cloud, start) are not extracted as provider tables; Epic B hooked Epic in directly
  (branching by provider). The third platform (GOG) is a good moment for a common interface.
- `metadata_cache` and `cover_cache` have a single owner (the Steam account). The aggregated library (item 66) must
  split them per provider or merge the snapshots (owner key `<key>:<owner>`).
- Cover choice (`cover_choice`) and SteamGridDB work only for Steam: `sgdb_grids` rejects other identifiers.
- Nothing has been checked on the console yet. The change is a refactor without protocol changes, but it requires a trial of
  login, session restore, library and covers on the PS5 (K-list in the acceptance file).

## Provider independence (item 15, 2026-10-27)

No provider is required: the catalog may consist solely of the parts of other providers
(`docs/LIBRARY_PROVIDERS.md` “Without a Steam account”). `ProviderOps.artwork_owner` is the only condition for covers of another
provider (previously also the owner of the Steam catalog). Logging out of a provider removes only its part of the library and its
cache files (`*_clear_provider`).

Settings (item 4, night 2026-10-27): every account has a row there in the same form — **Steam account** („Konto Steam”) and **Epic
Games account** („Konto Epic Games”) (state; account screen: QR code login, logout). The setting “Sync libraries at startup”
(„Synchronizuj biblioteki przy starcie”, item 7) synchronizes each logged-in provider separately when it is online.
