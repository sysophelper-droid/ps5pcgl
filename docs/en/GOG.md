# GOG — account, sign-in and library (part A)

[Polska wersja](../GOG.md)

State: 2026-10-29, **implemented and tested on the host** (tree copy `tree-gog-a`). Not run on the console —
acceptance in `docs/GOG_VERIFICATION.md` (trials G0–G4, G9). Design and protocol sources: `docs/research/GOG_DESIGN.md`.
Installation, launching, GOG Cloud and play time are **part B** ([GOG_INSTALL.md](GOG_INSTALL.md), [GOG_LAUNCH.md](GOG_LAUNCH.md),
[GOG_CLOUD.md](GOG_CLOUD.md)); both parts merged 2026-10-29 (section “Integration A + B”).

## What the player sees

- **Settings → “GOG account”** („Konto GOG”) (row below “Epic Games account”) and **“Accounts” („Konta”) → “GOG account”** (third row with the GOG logo).
  The row shows the state: “Not connected”, “Signing in…”, the GOG account name, “Reconnecting…”, “Signing out…”.
  A build without a GOG account does not show the row at all.
- **“GOG account” screen** (`NAV_GOG`):
  - **“Sign in with phone”** („Zaloguj przez telefon”) (default): the console starts a one-time page on the home network and shows two QR codes —
    a large “Console page” (address `http://<console IP>:9030/g/<token>`, also as text below the code) and a smaller
    “GOG sign-in” (the `auth.gog.com` page). The phone opens the console page, chooses “Sign in to GOG”, signs in, copies
    the address from the browser bar (`https://embed.gog.com/on_login_success?…code=…`), returns to the console tab, pastes it
    and chooses “Send to console”. A countdown “Page expires in m:ss” (10 min) and the counter “failed attempts: n/5”.
  - **“Sign in with code…”** („Zaloguj kodem…”) (fallback, when the phone is on a different network): a QR for GOG sign-in and “Enter code…” — the keyboard accepts
    the whole address or just the value after `code=` (up to 511 B, character counter). Bad text stays in the field with a reason
    (“This is not a GOG sign-in address…”), a code rejected by GOG gives “Code rejected or expired…”.
  - Signed in: “Account: <name>”, “Games · DLC · no Windows version”, synchronisation date, “Sync library”,
    “Sign out of GOG” (question: the GOG session and library data will be deleted; covers and installed games remain).
  - QR codes are hidden when the controller is disconnected (as in Epic).
- **Library**: GOG games join the unified library with the GOG logo; the “GOG” tab with a counter appears with at
  least two platforms (like Steam/Epic). DLC go to “DLC & more”. A game without a Windows version is visible
  with the note “Unsupported: no Windows version.” and cannot be installed.
- **Installation**: “Install…”, “Verify files”, updates, moving and uninstalling through the shared queue
  (part B). Until the integration (part A on its own) this showed “coming soon” — the switch `UI_GOG_INSTALL_READY` is set to `1` today.
  “Uninstall…” asks as for Steam and Epic: “No” / “Delete game” / “Delete all” („Usuń grę i dane”) — the last also removes the Wine prefix
  (`prefixes/gog-<n>`), profiles and the GOG Cloud state (`cloud/gog-<n>`) from the console; copies in GOG Cloud remain
  (docs/GAME_DATA_CLEANUP.md).
- Top bar: a GOG badge (Online / Offline / “Connecting…” / “Signing out…” / “Error”) like Steam and Epic.
- The application works with **a GOG account alone** (without Steam and Epic): “Accounts” → “GOG account” → sign-in → library, refresh,
  restart without a network with the library and covers from memory (`tests/test_gog_only_stack.py`).

## Decisions

| Topic | Decision |
| --- | --- |
| Default sign-in (§13.1 of the design) | Page on the local network (`lan_paste`) — coordinator's decision. The keyboard (“Sign in with code…”, `UI_PTEXT_GOG_CODE = 66`) is the fallback. |
| `User-Agent` (§13.2) | Unchanged after stage 1: `GOG_USER_AGENT` = `GOGGalaxyClient/2.0.75.1 (Windows_32bit)` (**UNVERIFIED** version) in one place (`gog_auth.h`). |
| Exchanging the code from the LAN page | On the page thread (the instance is not touched): `gog_auth_code_extract` + `gog_auth_exchange_code` with an 18 s deadline; the token passes to the account thread under a lock (`provider_gog.c`, “handoff”). The phone gets a response after the exchange (≤ ~20 s), the console shows “Checking the code from the phone…” (`CONNECTING`). |
| Failed attempts | The page counts bad POSTs (wrong shape, different host, code rejected by GOG); 5 → page closed, account `DENIED`, error “Too many failed attempts. Start signing in again.” No response from GOG in time (network) is not counted (“Check the console screen.”). |
| Bind and subnet | The page listens only on the console's IPv4 address (`np_local_ipv4`: default route, without sending a packet); the address must be private (RFC 1918 or link-local), the phone — on the same /24 network. Otherwise: no page (“The local network page did not start. Select “Sign in with code…”.”). |
| Ports | 9030, if taken the next ones up to 9039 (`LAN_PASTE_PORT`/`LAN_PASTE_PORTS`). |
| Session | `GOGS1` in `session_store(PROVIDER_GOG)` (stage 1). Access token only in RAM; after startup a refresh (`RECONNECTING` → `SIGNED_IN`), a check every 30 s and renewal 5 min before expiry, retries 5/10/20/40/60 s, a rejected refresh → `INVALID` (credentials deleted, the GOG part disappears from the library, cache files remain for this account). |
| Restart | Like Epic: library from memory (`metadata-gog.bin`) immediately, without synchronisation at startup (unless “Sync libraries at start”). |
| Synchronisation | `userData.json` (name + `checksum.games`) → the same checksum and `gog-catalog.bin` younger than 24 h = no further requests (**UNVERIFIED** whether the checksum changes with every purchase — the 24 h window bounds staleness). Otherwise: `getFilteredProducts` (pages) → `user/data/games` (owned ids; missing ones appended as DLC candidates) → metadata from `gog-catalog.bin` (≤ 30 days) → `products?ids=` only for the rest (batches of 50) → owned items outside the list that are not DLC (films, bundles, extras) drop out → classification. |
| Mapping | `ContractApp`: `appid = GAME_ID(PROVIDER_GOG, n)` from the registry `gog-ids.bin`; `app_type` 0 game / 1 DLC; `source_type` `game` / `dlc` / `no_windows`; play time: no data (`has_playtime 0`). |
| Covers | Artwork address table in the process, bound to `user_id`, rebuilt after a restart from `gog-catalog.bin` + `gog-ids.bin` (without a separate file like `epic-art.bin`). Thumbnail: `images.logo2x` (horizontal), and when it is missing — `image` from the list + **`GOG_COVER_SUFFIX` = `_196.jpg`** (**UNVERIFIED**, one constant in `provider_gog.h`). Details: `logo`, then `tile`; background: `background`. Only the hosts `images-1..4.gog.com`, `images.gog.com`, `images.gog-statics.com`, without a token. |
| Sign-out | GOG has no revocation of the token used by clients — the session is forgotten locally: barrier `begin_logout` → deleting the credentials → `metadata-gog.bin` and `gog-catalog.bin` deleted → `finish_logout`. Remaining: the registry `gog-ids.bin` (numbers of installed games), covers, cover choices, `titles.bin`. |
| “Clear cache…” | Also deletes `gog-catalog.bin` and `metadata-gog.bin` (the library in RAM stays). |
| “Galaxy” | The field `UiGameDetail.galaxy` and the text in the details: “The game uses GOG Galaxy — GOG achievements and online play are unavailable.” (§4.3). The flag will be set by part B from the PE of the installed game (`PE_IMPORT_GOG_GALAXY`). |

## Boundary between parts A and B (contract)

Part B (installation, launch, Cloud, play time) uses the account through `gog_account.h` (any thread, non-blocking):

```c
int gog_account_ready(GogAccount *);                    /* 1: zalogowane, access token ważny jeszcze >= 60 s */
int gog_account_session(GogAccount *, GogToken *out);   /* 0 kopia (access, refresh, user_id, username) / -1 ENOTCONN; wywołujący czyści gog_token_wipe */
const char *gog_account_facts_dir(GogAccount *);        /* katalog prywatny (= store_dir z gog_account_create) */
```

(Code comments as in the source: `gog_account_ready` returns 1 when signed in and the access token is valid for at least another 60 s;
`gog_account_session` returns 0 with a copy (access, refresh, user_id, username) or -1 `ENOTCONN`, and the caller wipes it with
`gog_token_wipe`; `gog_account_facts_dir` returns the private directory (= `store_dir` from `gog_account_create`).)

- The registry `gog-ids.bin` (`GOG_REGISTRY_FILE`, lock `gog-ids.lock`) lies in `gog_account_facts_dir()` =
  `app_paths_private_root()`. `GAME_ID` → product id: `gog_registry_load(dir,&reg)` + `gog_registry_key(reg,id)` (text)
  or `gog_registry_product(reg,id)`; numbers are never reused, the file survives sign-out. Format `GGID` v1 — unchanged.
- `gog-catalog.bin` (the same directory) contains synchronisation facts (flags, DLC → game, artwork) and is bound to the account
  (SHA-256 `gog-catalog:` + `user_id`); `gog_catalog_load(dir, user_id, …)`.
- One switch in the UI: **`UI_GOG_INSTALL_READY`** (`src/ui_model.h`, `1` after the integration). `1` enables “Install…” for GOG games
  in `app_shell.c` and lifts the `UI_INTENT_INSTALL` block in `ui_bridge.c`; the rest (queue, launch) is `download_manager.c`
  and `game_launch.c` of part B. `download_manager.c` and `game_launch.c` were not changed in part A.
- `video_ps5.c` creates `GogAccount *gog` right after Epic and destroys it after Epic, before the network clients — that is where the coordinator
  hooks up `DownloadGogOps` / `GameLaunchOps.gog_*` of part B.

## Modules

| File | Role |
| --- | --- |
| `src/net_platform.c/.h` | `np_listen_tcp` (bind only to the given address, never `0.0.0.0`), `np_accept_timeout`, `np_local_ipv4`; on the PS5 `sceNetBind/Listen/Accept/Getsockname` (present in `libSceNet.so` of SDK v0.44), on the host POSIX |
| `src/lan_paste.c/.h` | one-time LAN page (shared with future platforms) |
| `src/provider_gog.c/.h` | GOG `ProviderOps`, sign-in via the LAN page and via code, library → `ContractApp`, covers |
| `src/gog_account.c/.h` | account thread, state for the UI, session copy, `gog.*` diagnostics |
| `src/gog_library.c/.h` | + `gog_parse_owned`, `gog_library_owned`, `gog_library_sync`, `gog_library_progress`, `gog_catalog_save/load/clear` |
| `src/qr_code.c/.h` | + `qr_generate_lan` (strictly `http://IPv4:port/g/<26 base32 characters>`) |
| UI | `ui_model.h` (`UiGog`, `UI_GOG_*`, `UI_INTENT_GOG`, `UI_PTEXT_GOG_CODE`, `UI_NOTICE_SIGN_IN_GOG`/`GOG_SOON`), `navigation` (`NAV_GOG`), `app_shell` (rows, keyboard, confirmation, refresh, synchronisation at startup, the “Sign in to GOG” gate), `ui_bridge(_net)`, `ui_screens(_system)` |
| `src/diagnostics.*`, `scripts/diagnostics.py` | `gog.state`, `gog.auth`, `gog.library`, `gog.lan` |
| `scripts/ps5.py` | `gog_account.c`, `provider_gog.c`, `lan_paste.c` outside the non-interactive payload |

**SteamGridDB covers (2026-10-29):** the horizontal GOG logo can be replaced with a vertical SteamGridDB grid — manually in “Cover…”
(search by title, “Search by another name…”) or automatically with the setting “SteamGridDB covers for GOG and Epic” (only
unambiguous titles). Details and trials S1–S5: `docs/GAME_COVERS.md`, section “SteamGridDB for non-Steam games”.

## Local network page — security

- Address `/g/<token>`: 128 bits from `np_random`, base32 (26 characters), constant-time comparison, wiped on close;
  every sign-in has a new token. Another path: `404` without a body (no “almost right” difference).
- It works only while the screen shows the QR: it ends after the code is accepted, after 10 min, after 5 bad POSTs, after 30 connections, after
  “Cancel sign-in”, “Sign in with code…”, sign-out and closing the application. The socket is closed, the port released.
- Limits: headers 4 KiB (`431`), body 2 KiB (`413`), `chunked` (`411`), `Expect` (`417`), 5 s per request (`408`),
  one connection at a time, `Connection: close`.
- Headers: `Content-Security-Policy: default-src 'none'; style-src 'unsafe-inline'; form-action 'self'`,
  `Referrer-Policy: no-referrer`, `Cache-Control: no-store`, `X-Frame-Options: DENY`, `X-Content-Type-Options: nosniff`;
  the link to GOG with `rel="noreferrer noopener"`.
- The pages are static (in Polish, without JS); the pasted text never comes back in a response or in the logs. The `gog.lan` diagnostics
  have only counters and codes.
- Deliberate risk (§1.4 item 7): HTTP on a home network can be eavesdropped; the code is one-time and exchanged immediately.
  The screen warns against public networks.

## Diagnostics (fixed codes, no secrets)

| Event | `result` | `error` |
| --- | --- | --- |
| `gog.state` | state `PROVIDER_AUTH_*` 0–9 | store state `PROVIDER_STORE_*` 0–4 |
| `gog.auth` | stage `GOG_AUTH_STAGE_*` 1–5, 10 (LAN page start) | code `GOG_AUTH_E_*`/`STEAM_IO_*`/errno; `100+stage` with the HTTP code |
| `gog.library` | 1 start, 2 ok, 3 error, 4 cache loaded, 5 no cache, 6 attached, 7 attach error, 8 —, 9 skipped, 10 sign-out, 11 cache save, 12 without metadata, 13 `checksum.games` digest, 14 “Clear cache…”, 20–23 provider traces (library, registry, token, catalogue), 51 games, 52 DLC, 53 without Windows | count / errno / code |
| `gog.lan` | 1 start (`error` = port − 9000), 2 rejected connections, 3 bad token, 4 bad POSTs, 5 codes rejected by GOG, 6 accepted, 7 expired, 8 socket error, 9 locked, 10 limits exceeded | counter / errno |

Never: tokens, codes, `user_id`, name, e-mail, product ids, titles, the page address, the phone's IP address.

## Integration A + B (2026-10-29, host only)

Parts A (account, library, UI) and B (installation, launch, Cloud, play time) were developed in parallel in tree copies and were
merged three-way together with stage 2 of local games ([LOCAL_GAMES.md](LOCAL_GAMES.md) §11). Hook-up:

- `video_ps5.c`: `DownloadGogOps {gog, gog_account_ready, gog_account_session, gog_account_facts_dir(gog)}` in
  `DownloadConfig.gog`; the download manager is destroyed before the GOG account (like Epic).
- `ui_bridge_net.c`: `GameLaunchOps.gog_session` (only Cloud and play time — launching does not require the account),
  `gog_playtime_set_transport(gog_cloud_http)` + `download_set_gog_playtime_hook(gog_playtime_after_session)` in
  `ui_bridge_net_set_gog`; account readiness for the post-session upload: `provider_ready` from the manager, with the account model as a fallback.
- `UI_GOG_INSTALL_READY 1`.
- **“Galaxy”**: installation writes `GOG_INFO_GALAXY` to `gog-game.bin` when the game contains `Galaxy.dll`/`Galaxy64.dll`
  (any letter case); the installed-games scan carries the flag in the field `DownloadAppState.epic_eos`, and the game details
  show “The game uses GOG Galaxy — GOG achievements and online play are unavailable.”.
- Enum numbers after the merge: `NAV_META` 28, `NAV_GOG` 29; `UI_PTEXT_LOCAL_NAME` 66, `UI_PTEXT_LOCAL_QUERY` 67,
  `UI_PTEXT_GOG_CODE` 68 (the design assumed 66 — the value is not stored anywhere).
