# Steam depots: appinfo, keys, manifests (task 41, WP-B)

[Polska wersja](../STEAM_DEPOTS.md)

Status: 2026-10-25, wave 1 package WP-B (DESIGN_E_G.md §3).
Source of protocol facts: STEAM_DEPOT_PROTOCOL.md
(SteamKit `2049844f`, DepotDownloader `6396afe2`, SteamDatabase/Protobufs `6c35e1ad`).
The code is our own (nothing copied from SteamKit/DepotDownloader/playden); SteamKit test fixtures —
see [tests/fixtures/steam_manifest/PROVENANCE.en.md](../../tests/fixtures/steam_manifest/PROVENANCE.en.md).

## 1. What the module does

1. Fetches the **appinfo of a single owned application** (PICS 8905 → 8903 with an access token) and turns
   the text KeyValues into `SteamAppInstallInfo` (depots, launch options, Cloud rules).
2. **Selects the Windows depots** to install (language, architecture, DLC, exclusions).
3. Checks **depot ownership** in the license packages (`depotids`) and — authoritatively — through the
   **depot key** (EMsg 5438/5439; without a license Steam refuses, on a real account EResult 15).
4. Fetches the **manifest request code** and the **CDN server list** (services `ContentServerDirectory.*#1`).
5. Fetches the **app ownership ticket** (EMsg 857/858) for the Steamworks/SteamStub layer (WP-E/WP-G).
6. **Parses the depot manifest** from the CDN (ZIP → sections → protobuf), decrypts file names, validates
   paths and chunks, builds the compact `SteamManifest` model.

The HTTP transfer of the manifest and chunks itself belongs to the CDN client (WP-C, `steam_cdn.h`); the queue and
writing — to WP-D/WP-A.

## 2. Files and API

| File | Change |
| --- | --- |
| `src/steam_depot.c` (new) | the whole API of `steam_depot.h` |
| `src/steam_manifest.c` (new) | the whole API of `steam_manifest.h` |
| `src/steam_vdf.{c,h}` | `steam_kv_package_ids` (appids + **depotids**), `steam_vdf_walk` (generic walk over text KeyValues), `steam_vdf_key` (case-insensitive comparison), export of `steam_vdf_clean_name`; `steam_kv_package` and `steam_vdf_app` with unchanged behaviour |
| `src/steam_catalog.c` | export of PICS helpers: `steam_native_keepalive`, `steam_native_ready`, `steam_native_wait_licenses`, `steam_pics_access_tokens`, `steam_pics_product`; the catalog uses only `steam_native_keepalive` (identical behaviour) |
| `src/steam_native_internal.h` | fields `cell_id`, the set of owned depots (`owned_depots`, count, generation, readiness), declarations of the PICS helpers |
| `src/steam_native.c` | `cell_id` (field 7 of `CMsgClientLogonResponse`, invalid/missing → 0), freeing the depot set in `steam_native_disconnect` |
| `src/steam_cm.c` | map of expected replies: 5438→5439, 857→858, 5526→5527 (encrypted ticket — for the future, for WP-G); flag `steam_cm_broken` (failed send/receive) |

### 2.1 `steam_depot.h`

All session functions run **only on the thread owning `SteamNative`** (the “network” thread)
and require state 3 (`steam_native_ready`). Convention:

| Result | Meaning |
| --- | --- |
| `0` | success |
| `STEAM_IO_PROTOCOL` + `*eresult != 1` | Steam refusal (e.g. 15 = AccessDenied — no license); the CM stream is fit for further work |
| `STEAM_IO_PROTOCOL` + `*eresult == 1` | Steam answered OK, but the content is invalid (e.g. key ≠ 32 B, code 0, unparsable appinfo) |
| `STEAM_IO_PROTOCOL` + `*eresult == 0` | no reply to evaluate (bad frame, unauthenticated session) |
| `STEAM_IO_NOT_FOUND` | Steam does not know the application (`unknown_appids`) / no usable CDN servers |
| `STEAM_IO_TIMEOUT/CANCELLED/ERROR` | transport error — the module itself calls `steam_native_interrupt` (the CM stream may have been cut in the middle of a frame); the session goes to state 7 and renews automatically |
| `STEAM_IO_LIMIT` | out of memory; the session stays (reconnecting would not help), unless receiving the frame itself failed |

**When the session is interrupted (verifier's fix).** This is decided by the `steam_cm_broken` flag
from `steam_cm.c` (declared in `steam_native_internal.h`), not by the error code alone: WebSocket framing
errors are also `STEAM_IO_PROTOCOL`, and after them the CM stream is unusable. The flag is set by
every failed send or receive of a message; rejecting a complete frame (wrong reply EMsg,
invalid content, validation in this module) does not set it. `steam_native_interrupt` is called only in
state 3 — if a notification (e.g. 757 logoff, state 8) has already changed the session state during the
request, the transition belongs to `steam_native_poll` and is not overwritten with state 7.

| Function | Details |
| --- | --- |
| `steam_native_app_info` | 8905 (app token; refusal → `PROTOCOL`, eresult 15) → 8903 (app with token; `missing_token` → eresult 15; unknown → `NOT_FOUND`). Text ≤ 4 MiB, copied to managed memory, parsed, freed. `change_number` from the PICS envelope. |
| `steam_native_app_info_text` | as above, returns the raw text (`memory_free`) — e.g. for `rootoverrides` in WP-G (through `steam_vdf_walk`). |
| `steam_native_owns_depot` | 1/0/<0. The set = union of `depotids` from all license packages (8903 for packages with their tokens, batches of 64). The cache is valid for one license generation (EMsg 780) and one CM connection. License change during the scan → `PROTOCOL` (retry). An unknown package / package without a token grants nothing. This is a **pre-filter** — the depot key decides. |
| `steam_native_depot_key` | 5438 `{1 depot, 2 app}` → 5439. The `eresult` from the body is authoritative (field 1, default 2). Required: `depot_id` = the requested one, key exactly 32 B. The `key` buffer is zeroed at the start and on every error; the CM reply is cleared (`steam_cm_forget_reply`). |
| `steam_native_manifest_code` | `GetManifestRequestCode#1 {1 app, 2 depot, 3 gid, 4 branch}` (branch omitted for `NULL`/`""`/`"public"`; others: `[A-Za-z0-9_.-]{1,64}`, no passwords). `eresult` = header; code 0 = no access (error). The code is treated as a secret (not logged, reply cleared). `app` = the application containing the depot (`depot_from_app` or the application itself). |
| `steam_native_cdn_servers` | `GetServersForSteamPipe#1 {1 cell_id, 2 max=20}`. Only `CDN`/`SteamCache` are kept, without `steam_china_only`, without proxy, without `allowed_app_ids`, with a valid host name (lower case); empty `vhost` → `host`; duplicate `vhost` removed; stable sort: HTTPS (`mandatory`/`optional`) first, then `weighted_load` (rounded; missing/NaN = last). ≤ 256 entries in the reply. |
| `steam_native_ownership_ticket` | 857 `{1 app}` → 858 `{1 eresult, 2 app, 3 ticket}`; ticket 1..16 KiB, copied to managed memory (caller: `steam_secure_zero` + `memory_free`). |
| `steam_appinfo_parse` | pure function (host). See §3. |
| `steam_depot_select` | pure function. See §4. |

### 2.2 `steam_manifest.h`

`steam_manifest_parse(body,size,key,out)` — `body` is the CDN response body (ZIP). `key` may be
`NULL` only for a manifest with plain-text names. The caller **must compare** `out->depot_id` and
`out->gid` with the request (the contract does not pass the expected values). `filenames_encrypted`
reflects the state of the source manifest; names in the model are already decrypted.
`steam_manifest_find` — exact comparison, linear time.

## 3. Appinfo → `SteamAppInstallInfo`

Walk through `steam_vdf_walk` (the same tokenizer as the catalog; exactly one `appinfo` root,
trailing NULs allowed, case-insensitive keys, value limit 4 KiB, depth 32).

| Path | Field | Rule |
| --- | --- | --- |
| `appinfo/appid` | — | must equal the requested one (otherwise `PROTOCOL`) |
| `common/name` | `name` | as in the catalog (`steam_vdf_clean_name`); invalid UTF-8 → empty |
| `config/installdir` | `install_dir` | a single component: strict UTF-8, `<>:"/\|?*` and control characters → `_`, no trailing spaces/dots, `.`/`..` → empty (the game folder is `steam-<appid>` anyway) |
| `config/launch/<n>/{executable,arguments,workingdir,description,type}` + `config/{oslist,osarch,betakey}` | `launch[]` | an entry without `executable` is skipped; fields too long → entry skipped and `truncated=1` (we never truncate paths/arguments); `is_default` = no `type` or `default` |
| `depots/<number>/…` | `depots[]` | `dlcappid`, `depotfromapp` (invalid number → depot skipped, `truncated=1`), `sharedinstall`, `systemdefined`, `optional` (depot level; together with `config/optionaldlc` → `optional`), `config/{oslist,osarch,language,lowviolence,optionaldlc,realm}` (`realm` whose comma list lacks `steamglobal` → `other_realm=1`; empty = global), `manifests/<branch>/{gid,size,download}` or the old format `manifests/<branch> "<gid>"`; duplicate depot number → `PROTOCOL`; language too long → `"?"` (never “all languages”) |
| `depots/branches/<branch>/buildid` | `build_id` | Selected version |
| `ufs` (+`quota`, `maxnumfiles`, `savefiles/<n>/{root,path,pattern,recursive,platforms}`) | `cloud[]`, `has_cloud` | platform `Windows`/`All` → `os_windows`, other → `os_other`; missing = all; `rootoverrides` — in the raw text for WP-G |
| > 64 depots / 16 options / 16 rules | `truncated=1` | |

### Steam game versions

The game menu offers **Game version** before installation and after it. Use the D-pad to
highlight a row and read its description, then press Cross to review the change. Circle cancels.
Steam supplies the names, descriptions and dates (UTC from `timeupdated`). Missing fields stay blank.
The default `public` comes first. The list has room for 40 versions including `public`.
Names use 1–64 ASCII letters, digits, underscores, hyphens or dots, excluding `.` and any `..`.
Descriptions are cleaned and limited to 256 UTF-8 bytes. The picker hides password-protected branches and
those with encrypted base content. The planner checks `encryptedmanifests` for the depots the
player needs after filtering. There is no password entry or private beta request.
The planner rejects beta builds with more than 64 depots to avoid acting on incomplete data.

`steam_native_app_branch` uses the same account's PICS response as `steam_native_app_info`.
Preview, installation and update checks use the selected build and the same depot rules.

- A game or DLC depot with no manifest on that branch is absent from the version. Switching
  removes its files just like disabling a DLC, preserving files needed by other depots.
- For a `depotfromapp` reference without manifests of its own, use the owner's manifest on
  the selected branch, then the owner's `public` manifest if missing. Steamworks Common
  Redistributables (228980) always use a single lookup of `public`.
- Sizes come from the chosen manifest. Each `GetManifestRequestCode` request, including
  refresh and repair, uses the branch that supplied the GID. For `public`, field 4 is omitted.
- A beta needs Windows base content. A withdrawn or locked branch, a required encrypted
  manifest or an empty base selection stops the plan with `DL_ERR_BRANCH`. The selection
  stays in place until the player chooses another version. See [Downloads](DOWNLOADS.md).
- An installed game whose version was withdrawn still starts, from the data kept at its last successful online start.

## 4. Depot selection (`steam_depot_select`)

1. Candidate: Windows (`oslist` contains `windows` or no `oslist`), not `lowviolence`, not `optionaldlc`,
   not of another Steam realm (1.1.8, item 23b of research/PEERS_2026-11-16.md, idea from
   Playden's `RealmIsGlobal`: `config/realm` must be empty or name `steamglobal` — a `steamchina` depot is the Chinese build of
   the same files; installed beside the global one it overwrote Magicraft's files; `steam_depot_global_realm`),
   excludes `sharedinstall` except Visual C++ redistributables, has a manifest on the selected branch **or**
   `depotfromapp` (the caller then fetches the gid from that application's appinfo), DLC only when
   `owned_dlc(ctx, dlcappid) > 0` (`NULL` = base game only).
2. Language: depots without a language + depots with the selected language; when no candidate has the selected language — `english`.
3. Architecture: if an `osarch=64` candidate exists, `osarch=32` depots are dropped; otherwise 32-bit ones stay.
4. Result: indices in appinfo order; `-1` when `capacity` is too small.

## 5. Manifest

- **ZIP**: EOCD (with the comment reaching exactly to the end), exactly 1 entry, no encryption and no ZIP64,
  method 0 or 8, matching local header, data within the central directory bounds.
- **Streaming**: the entry is decompressed through a 32 KiB window (`tinfl`), so only the model
  (files, chunks, names) is in memory, never the whole decompressed manifest. CRC-32 and entry size
  are checked at the end; no bytes may follow `END`.
- **Sections**: PAYLOAD, METADATA, SIGNATURE — each exactly once, in any order, then END;
  the old Steam3 v4 and unknown magic numbers → error. The signature is skipped (Valve's key is unknown —
  trust: HTTPS + depot/gid + CRC).
- **Payload CRC**: `CRC-32(u32le(len) || payload)` compared with `crc_encrypted` (encrypted names)
  or `crc_clear` (plain), when the field ≠ 0. On a real account all 5 manifests passed this check.
- **Names**: base64 (ignores CR/LF, strict padding) → `steam_symm_decrypt` → removal of trailing NULs.
  Path: strict UTF-8, no control characters and NUL, `\` → `/`, no `:` (drive letters, streams),
  no absolute paths, no empty components and no `.`/`..`, ≤ 1024 B, component ≤ 255 B.
  Collisions differing only in letter case are **not** an error here — the install plan decides (WP-A).
  Link target (`linktarget`): decrypted, UTF-8, `\`→`/`, ≤ 1024 B (policy — WP-A).
- **Files** sorted case-insensitively (ASCII, like SteamKit), exact duplicates → error.
  A directory (flag 64) may not have chunks or a size.
- **Chunks**: SHA-1 20 B, `crc` as fixed32, `cb_original` and `cb_compressed` 1..32 MiB;
  sorted by offset, no overlaps, `offset + cb_original ≤ size`; holes allowed (filled with zeros).
- `total_original/total_compressed` from the metadata; when 0 — computed from the files/chunks.

| Limit | Value |
| --- | --- |
| ZIP body | `STEAM_MANIFEST_MAX_BYTES` (128 MiB since L2, 64 MiB before) |
| decompressed stream | 1 GiB (since L2, 512 MiB before) |
| files / chunks | `STEAM_MANIFEST_MAX_FILES` 1 000 000 / `STEAM_MANIFEST_MAX_CHUNKS` 8 000 000 (since L2, 200 000 / 2 000 000 before; [STEAM_INSTALL_L2.md](STEAM_INSTALL_L2.md) §5) |
| a single `FileMapping` | 16 MiB |
| METADATA / SIGNATURE | 4 KiB / 64 KiB |
| stored name (base64) | 4 KiB |

Model memory ≈ 56 B/file + 40 B/chunk + names; temporarily up to ~2× while arrays grow.
Host measurement: 50 000 files / 150 000 chunks (encrypted names) → 0.28 s, model 14.3 MB,
peak 24.7 MB. On PS5 large manifests must fit in the managed budget (64–512 MiB, chosen at startup) together with the rest of the application
(WP-D: shrinking the cover cache during downloads).

## 6. Diagnostics (only `depot.stage` / `depot.failed`)

`result` = stage, `error` = aggregate (stage) or EResult > 1 / `STEAM_IO_*` code (failed).

| `result` | `depot.stage` (`error`) | `depot.failed` (`error`) |
| --- | --- | --- |
| 1 | appinfo request (0) | appinfo: EResult (15 = token refused / no token) or IO code |
| 2 | appinfo ready (number of depots) | — |
| 3 | package scan (number of licenses) | package scan: IO code |
| 4 | depot set ready (number of depots) | — |
| 5 | depot key received (0) | key: EResult or IO code |
| 6 | manifest code received (0) | manifest code: EResult or IO code |
| 7 | CDN servers (count) | servers: EResult or IO code |
| 8 | ownership ticket (0) | ticket: EResult or IO code |
| 20 | manifest parsed (number of files) | manifest: reason 1 arguments, 2 ZIP, 3 deflate, 4 sections, 5 payload, 6 metadata, 7 limits, 8 decryption/missing key, 9 path, 10 chunks, 11 duplicate, 12 payload CRC, 13 memory |

Never sent to diagnostics: AppIDs, names, keys, request codes, tickets, hosts.

## 7. Secrets and threads

- Depot key: only in the caller's buffer; zeroed on error; CM reply cleared.
  Manifest code and ticket: CM reply cleared; the caller is responsible for its copies.
- PICS access tokens: local copies zeroed after use (package scan).
- A single CM owner (the “network” thread, CODEBASE_MAP.md §2.1): all
  session functions must be called from it (a new job mode in WP-D). The functions send heartbeat 703
  when it is due.

## 8. Decisions made independently (for review)

1. `eresult` in the API: 1 = Steam accepted (local/content error), 0 = no evaluation, other = refusal. A PICS
   token refusal is reported as 15 (AccessDenied).
2. Unknown packages and packages without a token are skipped in the ownership scan (they grant no depots),
   instead of blocking the whole scan.
3. Servers with `allowed_app_ids` are skipped (the API does not know the AppID); servers without HTTPS stay at the end of the list
   (the decision about HTTP is made by WP-C; manifest only over HTTPS — research §3.3).
4. A CRC value of 0 in the metadata = field missing (proto2/3 defaults); any other value must match.
5. `sha_filename` is not checked (SteamKit/DepotDownloader do not check it either; the normalization rule is uncertain).
6. Depot-level `optional` **is** used (fix 2026-10-25, console: Trine 2): it is “on demand” content that
   no package of the account grants, so Steam refuses the key (EResult 15). It counts like `config/optionaldlc`
   (never automatically, never a base depot); `"optional" "0"` does not cancel `optionaldlc`.
   `systemdefined` is informational only (it also appears on base depots, e.g. Trine 2 35721). `ownsdlc` in launch options — outside the contract.
7. Letter-case collisions in the manifest and the link policy — in the install plan (WP-A).
8. The 5526→5527 mapping (encrypted app ticket) added right away so that WP-G does not have to change `steam_cm.c`.
9. (Verifier) `steam_cm_broken` declared in `steam_native_internal.h`, because `steam_cm.h` does not belong to WP-B;
   the integrator may move the declaration to `steam_cm.h`. The `GetServersForSteamPipe` reply is freed
   (`steam_cm_forget_reply`) on every path; the PICS 8903 request (access tokens on the stack) is cleared after sending.

## 9. Host preflight (task 39)

### 9.1 Trine 2 on a real account (2026-10-25)

Console (build `330982517608`): installing Trine 2 (35720) ended with “Steam denied access”
(`depot.failed 5/15` on the depot taken to be the base one). One-off host diagnostics (outside the repository, credential
from the Keychain as in `steam_candidates.py`, only the public appinfo structure and request results) showed the depots of 35720:
`228990` (redistributable `depotfromapp 228980`, `sharedinstall`), `35721` (Windows, base, in the account's package),
`35722`/`35726` (macOS), `35727` (Linux), `35723` (DLC 35723, `optional`), `35725` (DLC 35725, Windows) and
**`35724`: `"optional" "1"`, `systemdefined`, without `dlcappid` and `oslist`**. The parser read only `config/optionaldlc`,
so 35724 was “base Windows”; no package of the account contains it, and the key (with appid 35720 and with every other Trine
appid) gives EResult 15. Keys 35721 and 35725 with appid 35720 — OK; the appid in the key request (the game) is the right one — with another appid
Steam answers EResult 9, and with the appid of the `depotfromapp` application it is sometimes rejected (e.g. 372531/372530: EResult 40). After the fix the selection for Trine 1–4 is
`35701`, `35721`+`35725`, `319911`, `690641` respectively — each with a key and a manifest code on a real account.
Regression: `tests/test_steam_depot.py::test_depot_level_optional_is_never_selected_as_base_content` (public
appinfo structure of 35720). In addition, the appinfo of the `depotfromapp` application is no longer fetched for `sharedinstall` depots
(never installed).

`scripts/steam_candidates.py` + `tests/steam_candidates_preflight.c` — description and result in
[GAME_CANDIDATES.md](GAME_CANDIDATES.md) and GAME_CANDIDATES_VERIFICATION.md.
