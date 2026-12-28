# Steam Families

[Polski](../STEAM_FAMILY.md) · App 1.5.1, unreleased. Tried on the console on 2026-12-29 with a real Steam Family: games shown, two played, own games unchanged. Not tried: family DLC, lost access, offline start, a copy in use.

## Using shared games

Sign in with **your own Steam account**. In the Steam account window choose **Sync library**. Games shared with you appear in the library with a **Family** badge and a line in the details. If you also own the game, you see one personal entry. A shared copy adds no DLC to a personal copy.

You can browse your personal games while the Steam account screen says **Checking Steam Family games…**. If the check fails, a line on that screen says the list may be out of date. Earlier shared entries can stay visible. Sync again to retry.

Install, update, verify and play as usual. On first online use of a saved shared game, the launcher checks the copy during the licence or game data step. You can cancel. A failed confirmation stops the action and lets you retry. The DLC list depends on the selected copy and Steam's permissions. With several copies, the launcher uses the first matching owner in the Steam response. It does not combine members' DLC or switch copies after a refusal. Your achievements, playtime and Cloud saves use your account. Steam Online still uses Valve's client and its checks.

**Settings → General → Show Steam Family games** appears when there are shared games. It starts enabled. Hiding them filters the library, installed games, favourites and home carousel. It leaves installations, favourites and downloads intact. A library with only Epic, GOG or local games has no new setting.

If access ends, sync again. An installed game stays under **Installed**, with a notice and an uninstall action. Losing the licence leaves files and saves in place. If Steam blocks a shared game or Steam Online, close the other session and retry. For your own game in offline emulation, another active PC session can prevent Steam from counting playtime. You can still play. A block reported while the launcher was closed can appear on return. A session block alone does not identify a particular member or prove that the only copy was busy.

**Offline play** requires a known Steam account, an entry in its live or saved library and a complete installation. Personal games use the existing launch path even if a CM request times out while the app still shows connected (state 3), the licence list is pending or Steam is reconnecting (state 7). A saved shared copy can start offline only when already reconnecting. When Steam cannot supply launch data, a previous online preparation must have saved valid `.ps5steam/appinfo.bin` for this game. Normal runtime and game checks still apply. Signing out, a confirmed removal or an explicit refusal cannot be remedied by that file. A shared launch without a confirmed copy owner sends no presence report and queues no playtime. Steam Online needs the Valve client and its own authorization.

## How the launcher decides

The account worker publishes the personal catalogue before optional family requests. It keeps the existing package 0 and `Player.GetOwnedGames#1` classification. The player's package takes precedence even if the same game arrives in another package. The app asks the CM via message 151, first `FamilyGroups.GetFamilyGroupForUser#1`, then `FamilyGroups.GetSharedLibraryApps#1`. No Web API or new credentials are used.

| Evidence | Result after sync |
| --- | --- |
| Included game and an active matching licence | Add a family game if the player has no personal grant. |
| Explicit no group, empty successful list, excluded or missing game | Remove the corresponding shared entries, even if other-owner licences remain. |
| Group and games, but no matching active CM licences | No grant. A complete replacement licence list supersedes the earlier one. This can hide games if Steam omits family licences for the account. |
| Missing, repeated or out-of-group owner, duplicate AppID, missing package token, unknown or unreadable package | Drop the affected rows, including all occurrences of a duplicate AppID. Keep independent matches. |
| Service failure, missing answer, broken protobuf, wrong group, incomplete package scan or limit | Keep the same player's previous family rows alongside refreshed personal games. No new family grants. A complete service reply still removes exclusions if the package scan then fails. Online use must confirm the copy again. A broken CM reconnects. |

`ClientLicenseList` (780) separates foreign licences by owner and package. A conflicting token drops that foreign owner/package pair. An invalid foreign row is skipped, including when its owner comes last. Errors in personal rows and broken message framing still reject the list. The launcher ignores field 2 of the shared-list envelope. Only a nonzero other owner, a nonzero package, no Expired flag (8), non-free package billing and an owner listed for that app can match. Missing billing is unknown. Steam's protobuf defaults are Included (0) and Game (1). Every nonzero exclusion, including an unknown one, denies sharing. Non-games are requested to find DLC (32). DLC must be included for the same owner, linked to the game by its appinfo and licensed by app or depot. A package alone never populates the library. Games and DLC may be missing if Steam omits their owner or DLC data. The depot key, manifest code, ownership ticket and Steam Online checks keep their normal Steam responses. There is no new ticket requirement. CEG and the Denuvo/SUD guard are unchanged.

A personal launch makes no extra CM call. Package 0, free packages, tools, demos and games moved to Other keep their personal status. A display title in `titles.bin` alone proves neither ownership nor revocation. An unlisted app follows the previous depot and DLC checks. A live or cached Family marker requires confirmation online, including for verification, repair and updates. Local file checks remain possible offline.

The member and package mapping lives in RAM for one licence generation. A cached row (`-2`) is checked by its marker. After a successful check, later steps reuse that answer while the worker still checks the current player, generation and play block. A disconnect, list replacement or sign-out clears it. The library stores the entitlement only (byte 7 of the existing record, formerly zero). The filter uses bit 4 of `ui-ext.bin`, default 0. For a shared game outside Steam Online, the separate presence process needs the selected account for `ClientGamesPlayed.GamePlayed.owner_id` (field 12). The private one-use `presence.req` envelope `PSPRES2` (40 bytes, mode 0600) adds the player and owner account numbers to the regular request. The payload unlinks it on open and checks the player and game before reporting. If the payload never starts, the launcher removes the unread request after 2 seconds and continues without presence. A crash before pickup can leave the file until the next app start. Startup removes both `presence.req` and `presence.req.tmp` even without a game journal. Cancellation, send failure and sign-out also clean up. The issue report uses an allowlist of fields and reads neither file. The account session stays the player's. `ClientPlayingSessionState` (9600) reports a block. The empty `presence.blocked` marker carries it across return. `NotifyRunningApps` is not a reservation or a reliable sole-copy refusal.

Limits are 6 members including the player, 20,000 personal and 100,000 foreign licence rows, 64 KiB for the group, 8 MiB for the shared list and 20,000 returned apps. Package scans use batches of 64, at most 524,288 app references and 262,144 depot references. Both sync and on-demand Family checks allow 10 s for the group, 20 s for the shared list and 15 s per PICS batch, with a single 60 s budget. Cancel, sign-out or exit interrupts a pending read. After a receive timeout the worker discards the possibly incomplete frame and reconnects. The 20,000-row library reserves space for personal entries first. Large buffers use `memory_budget`.

## Reading one sync log

`catalog.breakdown` records fixed field numbers and counts. Read the sync's entries before any later install-time check. No identities, game titles or tokens appear in these events.

| Field | Meaning |
| --- | --- |
| 31 / 75 | Other-owner licences seen / retained after filtering and deduplication |
| 70 | 0 complete, 1 no group, 2 no foreign licences, 3 group request failed, 4 apps request failed, 5 invalid reply, 6 limit, 7 package scan failed, 8 generation changed, 9 stream already unavailable |
| 71 / 72 | All returned apps / included games |
| 73 / 74 | Shared games added / hidden because personally owned |
| 76 / 77 | Excluded or unsupported rows / games without a matching package |
| 78 / 79 | Games beyond the catalogue limit / included DLC candidates before the game-specific check |
| 80 | Cached shared games carried forward on an inconclusive sync |
| 81 / 82 | Skipped app rows / unavailable or unreadable packages |
| 83 | Malformed or conflicting foreign licence rows, recorded when the licence list arrives |

Compare 72 with 73, 74 and 77. A group with 72 above zero and 75 at zero is worth checking on the console. Counts explain the stage where entries disappeared, without identifying a specific game.

## Console trial

1. Sync a large family. Check the personal preview, both languages, badge positions and counts 70–83. Interrupt one sync, then retry after reconnect.
2. Restart without syncing. Play a personal game with another PC session open. Check a shared game online, then offline with saved launch data. Check Steam Online separately.
3. Install, update and verify a shared copy with DLC. Cancel during confirmation. Revoke sharing, sync and check that saves survive. Test sign-out and a missing presence payload, then inspect the private directory after restart and the generated problem report.

The protocol definitions come from [SteamDatabase/Protobufs](https://github.com/SteamDatabase/Protobufs). The two-source comparison and per-game precedence draw on [Playden](https://github.com/leolobato/playden-ps5) (GPL-3.0-or-later), especially `family_groups` and `entitled_library`. See [library sync](STEAM_LIBRARY_SYNC.md) and [playtime](PLAYTIME.md).
