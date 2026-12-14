# Epic A — Epic Games account, library and covers

[Polska wersja](../EPIC_ACCOUNT.md)

Design: `docs/research/DESIGN_H.md` §3 (the §0a decisions are final), API research: `docs/research/EPIC_RESEARCH.md`.
Implementation: 2026-10-26, night (`docs/NIGHT_PLAN_2026-10-26.md`, step 7). Acceptance: `docs/EPIC_ACCOUNT_VERIFICATION.md`.
Epic installation, launching and Cloud are step 8 (Epic B): `docs/EPIC_INSTALL.md`, `EPIC_LAUNCH.md`, `EPIC_CLOUD.md`
(since Epic B the synchronisation also writes `epic-games.bin`, and the account thread shares a copy of the session with other threads).

## Goal

Epic Games is the second platform. In **Accounts → “Epic Games account”** („Konto Epic Games”; up to 1.4.2 also in Settings) the player signs in with a QR code (device code) or,
as a fallback, with an authorization code copied from the phone. Epic games join the unified library (Epic logo, the “Epic”
tab), and have covers, details artwork and a background. The session comes back after the application is restarted without a new sign-in.

## Modules

| File | Role |
| --- | --- |
| `src/provider_epic.c/.h` | Epic `ProviderOps`: QR sign-in (Fortnite Switch client → exchange code → `launcherAppClient2`), authorization code (`provider_epic_code_login`), session restore and refresh, sign-out, `library()` (library → `ContractApp` tagged `PROVIDER_EPIC`), covers without an instance (artwork table bound to the account) |
| `src/epic_account.c/.h` | Epic account thread: commands from the UI (`EPIC_CMD_LOGIN/CANCEL/CODE/LOGOUT/SYNC`), refresh at startup, device code polling, token renewal, library synchronisation, attaching the Epic part to the `NetworkClient` library, `epic.*` diagnostics |
| `src/epic_auth.c`, `src/epic_library.c` | Protocol (step 2 of the night plan), no behaviour change apart from the library token limit (below) |
| `src/network_client.c`, `steam_backend.h` | The cover client chooses the cache owner per provider (`job_owner_locked`), decodes other providers' artwork “whole” (`cover_image_decode_any`), the cover choice for other providers' games shows their artwork; `NetworkStatus.library_parts` (mask of attached parts) |
| `src/ui_screens_system.c`, `app_shell.c`, `ui_bridge*.c`, `navigation.c` | The “Epic Games account” row in Settings, the `NAV_EPIC` screen, the code keyboard, the sign-out question, the “Unsupported” marker |
| `src/qr_code.c` | `qr_generate_https` — QR for sign-in pages of other platforms (https, ≤ 200 characters, version ≤ 10) |
| `src/steam_transport.c` | Extra headers up to 4 096 B (eg1 tokens are JWTs of 1–3 KB); a `User-Agent:` line in the headers replaces the default one |

## Flows

### Application start
1. `epic_account_create(private root, network)` in `video_ps5.c` (interactive UI 2.0 build only), registration of the
   Epic provider.
2. `restore`: the encrypted `epic-session.bin` (refresh token, account, name). Missing → “Not connected”. A sign-out
   interrupted earlier (`epic-logout.pending`) → it is finished first.
3. There is a session: `metadata-epic.bin` (the account's library cache) joins the library **before** the network response, and the artwork
   table gets game identifiers without addresses (covers from the disk cache work offline).
4. `reconnect` = the `refresh_token` grant (Epic rotates the refresh token — the new one is saved immediately). Success → library
   synchronisation. Network error → “Reconnecting…”, retry after 5, 10, 20, 40, 60 s; the library from memory stays.
   Rejected token → state “Session expired”: credentials deleted, the Epic part disappears from the library (cache files
   remain for a later sign-in to the same account; sign-out deletes them).

### Sign-in with a QR code (default)
`client_credentials` (Switch) → `deviceAuthorization` → QR from `verification_uri_complete` + user code in a large font
and a countdown → polling every `interval` (`authorization_pending`, `slow_down`, up to 3 transient errors) → Switch token
→ `GET oauth/exchange` → `exchange_code` grant for the launcher client → closing the Switch session → saving the session →
synchronisation. Expiry, denial and cancellation are separate states. The QR code is hidden when the controller is disconnected.

### Sign-in with an authorization code (fallback)
“Sign in with authorization code…” („Zaloguj kodem autoryzacyjnym…”) shows a QR of the sign-in page (`epic_auth_code_url`, redirect to JSON
with `authorizationCode`) and instructions. “Enter code…” opens the keyboard (`UI_PTEXT_EPIC_CODE`, limit 40 B). The code is
checked before sending (32 characters 0–9/a–f, spaces and quotes at the edges allowed), goes straight to the account
thread and is kept nowhere (buffers cleared). Rejected code → “Code rejected. Get a new code…”.

### Library synchronisation
`epic_library_refresh` (list of owned items with a cursor, Windows/Live assets, catalogue per namespace; `country=PL`,
`locale=pl-PL`; header `User-Agent: UELauncher/…` like Legendary) → registry `appName` ↔ number (`epic-ids.bin`,
numbers are never reused) → `ContractApp`:
- `appid` = `GAME_ID(PROVIDER_EPIC, number)`, `name` = title from the catalogue (control characters → space; no catalogue = no
  name, we do not invent one), `app_type` 0 game / 1 DLC (`mainGameItem`), play time: **no data** (`has_playtime 0`; play time
  endpoint unconfirmed [Z]).
- `source_type`: `game`, `dlc` or `third_party` — a game managed by the publisher's launcher (Ubisoft Connect, EA app):
  visible with the marker **“Unsupported: requires the publisher's launcher.”** in the details and a disabled “Install…”
  (value “unsupported”), decision §0a.3.
- Skipped (counted in `dropped`): entries without a Windows build that are not DLC (Mac-only games, bundles, cards),
  entries without a number (full registry). An unreadable or unsaved registry aborts the synchronisation (`epic.library 21`)
  instead of numbering games differently from the files of previous sessions.
- Result → `metadata-epic.bin` (owner: the Epic account), the Epic part of the library (`network_catalog_attach`, ≤ 5 000).

### Attaching to the unified library
The account thread keeps the full Epic part and attaches a **copy** when there is no Epic part in the library
(`NetworkStatus.library_parts`) or the part has changed — with or without a Steam account (item 15, 2026-10-27: without
a Steam catalogue the Epic part is the library on its own; Steam sign-out does not remove it). `EAGAIN` (only when the catalogue contains
the Steam part of an account that stopped being known — transiently) is retried every tick (100 ms); other errors after 5 s.

### Covers
- Artwork table (`provider_epic.c`) — process-wide, mutex, bound to the account: game identifier → `keyImages` URL
  (vertical `DieselGameBoxTall` > `OfferImageTall` > `DieselStoreFrontTall` > horizontal fallbacks; background `DieselGameBox` >
  `OfferImageWide` > `DieselStoreFrontWide`). Pinned hosts (`cdn1.epicgames.com`, `cdn2/cdn1.unrealengine.com`),
  no token, JPEG/PNG only (APNG rejected), 404/410 → next candidate.
- Size via the Epic store's CDN parameters: thumbnail `?h=480&quality=medium&resize=1&w=360`, details cover
  `?h=900&quality=high&resize=1&w=675`, background `?h=540&quality=high&resize=1&w=960` [Z: form taken from the Epic store; a CDN that does
  not know them will send the original — it fits within the 2–4 MiB limit, and the decoder accepts up to 1920×1920].
- New optional operation `ProviderOps.artwork_owner`: the cover client (`network_client.c`) takes the cache owner of
  an Epic game from the Epic account (32 hex), Steam unchanged. The Epic cover cache = a separate `epic-cover-*` set (item 66).
- The addresses from the last synchronisation are saved in `epic-art.bin` (item 3 of the 2026-10-27 night; private file, bound to the account
  by the hash SHA-256(“epic-art:” + accountId), CRC-32, addresses re-checked on read). A restored session (without
  synchronisation at startup) loads them together with the library from cache, so covers outside the disk cache are downloaded without
  synchronisation. Thumbnail cache: 1024 per provider (previously 256).
- Epic artwork is fitted whole (letterbox, `cover_image_decode_any`); a 16:9 background has bars on the sides.
- “Cover…” for an Epic game: Epic cover and background (no SteamGridDB, which indexes Steam AppIDs). Cover choices remain after
  sign-out (user's decision).

### Sign-out
“Sign out of Epic Games” → question (“The Epic session and Epic library data will be removed from the PS5. Chosen covers
are kept.”) → persistent sign-out marker → closing the session on the server (best effort) → deleting the credentials →
detaching the Epic part → `metadata-epic.bin`, `epic-art.bin` and `epic-cover-*` deleted → marker removed. The number registry (`epic-ids.bin`)
and cover choices remain (game numbers must be stable for profiles and installations).

## UI

- Settings: new row **“Epic Games account”** (before “Storage diagnostics”); value: account name / “Not connected” /
  “Signing in…” / “Reconnecting…” / “Signing out…”. The eight rows have a 76 px pitch (they end above the hint bar).
- `NAV_EPIC` “Epic Games account”: QR panel (device code or the authorization-code page; after sign-in the Epic logo),
  state, error (fixed Polish sentences, never server text), three lines of instructions / summary (account, games, DLC,
  unsupported, synchronisation date), user code and validity, state-dependent buttons:
  - not signed in: “Sign in with QR code”, “Sign in with authorization code…”;
  - QR in progress: “Cancel sign-in”, “Sign in with authorization code…” (cancels the QR);
  - code page: “Enter code…”, “Sign in with QR code”;
  - signed in: “Sync library”, “Sign out of Epic Games”.
  While the account thread is working the rows are disabled (“busy” notification).
- The code keyboard and the sign-out question belong to Settings: they do not close when there is no Steam session (Epic works
  independently of the Steam sign-in; the Epic library appears in the grid when there is a Steam account catalogue).
- Goldens: `settings` and `settings-sgdb` (intended change: new row), new `settings-epic`, `epic-qr`, `epic-code`,
  `epic-signed-in`, `text-epic-code`, `confirm-epic-logout`, `details-unsupported`.

## Diagnostics (fixed codes; never tokens, codes, account identifiers, names or titles)

| Event | `result` | `error` |
| --- | --- | --- |
| `epic.state` | account state 0–9 (like `auth.state`) | session store state 0–4 (`PROVIDER_STORE_*`) |
| `epic.auth` | stage 1–9 (`EPIC_AUTH_STAGE_*`: 1 client, 2 device, 3 polling, 4 exchange, 5 launcher, 6 refresh, 7 verification, 8 sign-out, 9 authorization code) | return code (`EPIC_AUTH_*`, `STEAM_IO_*`, −100..2) |
| `epic.auth` | 101–109 = 100 + stage | HTTP status of the error response |
| `epic.library` | 1 synchronisation start, 2 success (entries), 3 error (code), 4 cache loaded (entries), 5 no cache (1 missing / 2 other account / errno), 6 attached (entries), 7 attach failed (errno), 8 unsupported (count), 9 skipped (count), 10 sign-out (0 / errno), 11 cache save failed (errno), 12 without catalogue metadata (count), 20 library error (`EPIC_E_*`), 21 registry (errno, `ENOSPC` = full), 22 token too long | as beside |

The validator `scripts/diagnostics.py` knows these events and their ranges.

## Night decisions (for review in the morning)

1. **A separate Epic account thread** instead of a second provider in `NetworkClient`: client modes 8–18 stay for Steam
   unchanged; Epic attaches the library through `network_catalog_attach` (the hook point from item 66).
2. **The Epic library requires a Steam account catalogue** (the grid is built from the signed-in account's catalogue). Epic sign-in
   works without Steam, but Epic games appear after signing in to Steam. A standalone Epic library — later.
3. **Refresh at startup** with the library from cache before the network; a rejected refresh token deletes only the credentials.
4. **Authorization code available immediately** (decision §0a.5), also when QR works — in case the Switch → launcher transition
   were not accepted by Epic.
5. **Entries without a Windows build** (except DLC) skipped and counted; **publisher games** shown with a marker.
6. **Artwork**: CDN downscaling parameters, whole fit, Epic cover choice without SteamGridDB.
7. **Transport**: header limit 4 096 B and a custom `User-Agent` for the Epic library hosts; library token limit
   990 → 3 900 characters (boundary tests of `test_epic_library` shifted, not weakened).
8. Epic play time: no data (no guessing of the endpoint).
9. **Account thread command queue** (review 2026-10-26): a newer command replaces a waiting one, but a confirmed
   sign-out is never lost — a later synchronisation/cancel is skipped, a later sign-in runs after
   the sign-out. A phase promised to the UI (“Signing out…”) does not fall back to idle while the command is waiting. The request
   abort flag is cleared under the lock together with fetching the command (a command added at that moment still
   aborts the next request).
10. **Cancelling is not an error**: a sign-in interrupted by the player (QR start, Switch → launcher exchange, authorization
   code) ends with the “cancelled” state without an error message; an interrupted synchronisation (e.g. by a sign-out)
   does not show a service error either.

## Risks

- The Switch → `launcherAppClient2` transition with an exchange code and the acceptance of the `User-Agent`/downscaling parameters are
  unconfirmed on a real account [Z] — first trial in the morning; the authorization code is the fallback.
- The catalogue is downloaded in batches per namespace sequentially: a library of several hundred games may take
  a few dozen seconds to synchronise (the library from cache is visible immediately).
- The `cdn2.unrealengine.com` hosts may ignore the downscaling parameters; a background larger than 1920×1920 is then
  unavailable (the view without a background remains).
- Nothing has been run on the PS5 yet.


## Library and catalogue cache (2026-10-26)

A restored session does not synchronise the library (only when there is no cache); a new QR/code sign-in synchronises.
Incremental catalogue in `epic-catalog.bin` (`EPIC_CATALOG_FILE`, max. 12 MiB — 8 MiB before descriptions, age ≤ 30 days), cleared on sign-out.
Format 2 (`PS5ECAT2`, 2026-10-30) adds game descriptions ([GAME_DESCRIPTIONS.md](GAME_DESCRIPTIONS.md) §2); a format 1 file is not used — the next synchronisation downloads the catalogue again.
Details: [LIBRARY_PROVIDERS.md](LIBRARY_PROVIDERS.md) “Libraries from cache and offline play”.
