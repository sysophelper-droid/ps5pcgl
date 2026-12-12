# Playtime of your own private account — task 15

[Polska wersja](../STEAM_PLAYTIME.md)

Status 2026-10-21: **complete and confirmed on PS5**, build `37be46dfec96`.
14 available times / 323 missing; the user confirmed agreement of 3 games with official Steam.

## Handling and meaning of the data

Start → Library or Steam account → Library fetches the catalog and the playtime through the owner's
CM session. Each entry keeps the name, type and AppID; a separate column shows
total time in hours/minutes, an explicit **0 min** or **No data** („Brak danych”).
The split into games/DLC/tools/demos/other/unknown and paging remain local.
Refresh library starts a new playtime read from Steam, creates a new snapshot
and, since task 22, restores the Games filter and the first page. The network does not block the pad.

The header shows the playtime source (read/unavailable), the number of available times,
the number of explicit zeros and of missing values. Available also includes zeros; Available + No data
equals the total number of owned AppIDs. These are counters for all types,
not only the games in the current filter. An unavailable source gives a clear message
and no playtime, keeping the correctly read names/types and entitlements.

The source unit is minutes. We do not sum Windows/macOS/Linux times and do not
add DLC time to the parent game. We do not derive zero from missing history, from an
application missing in the response or from the license alone. A game that was never launched may
remain at No data if Steam did not pass an explicit value. Zero is
shown only for a present playtime_forever field with the value 0.

Official Steam may round hours to one decimal place; the PS5
shows the exact minutes received. In acceptance we compare several recognised
games of the same account, taking into account how the official client presents them.
In case of a discrepancy we do not substitute data, nor do we treat a bare HTTP 200 as acceptance.

## Source and privacy

We call **Player.ClientGetLastPlayedTimes#1** through the existing authenticated CM of
SteamUser 5.3.0, with min_last_played=0. The request contains no SteamID to look up;
the method concerns the logged-in owner. The schema ships with the pinned
steam-user. The adapter uses the existing _send (like upstream CMAuthTransport),
does not modify node_modules and adds no library. The response requires EResult OK,
a matching method name and valid protobuf. We decode missing optional fields
without default values, preserving the difference between missing and zero.

We do not use the public profile list, a Web API key, files of the official
client or activity recording. We do not report a running game and do not add
time. The licenses from task 13 are the only source of the list: the history may contain
applications no longer owned, but we do not add them to our own catalog.

The playtime_forever value must be an integer and non-negative up to uint32; invalid
records, duplicate IDs, CM failure or exceeding a limit make the source
unavailable and the playtime null, never a partial seemingly correct map. An absent record
or field in a valid response gives null only for that application.

Tokens, raw history, AppIDs and times stay in memory. Logs contain only
fixed events, stages/codes and counters: steam.playtime_loading/ready/unavailable/
error and playtime.complete/zero/state on PS5. We do not store minutes or titles,
SteamID, protobuf, tokens or cursors. After a service restart we fetch the playtime again; a valid stored session can return
without QR since [task 16](STEAM_SESSION_STORAGE.md).

## Contract and read cycle

A protected POST /v1/playtime?request_id=...&limit=32 starts a refresh.
A GET of the same route with an optional cursor fetches pages. Before the result is ready
the API returns STEAM_UNAVAILABLE with retry_after_ms. The first GET may start the read
when the entitlement cache has only just become ready. A new POST invalidates the previous read.
A limit of six starts per minute; HTTP RATE_LIMITED is respected by the client.

The new API 1 variant **playtime_page** extends catalog_page, without changing the old DTOs:
each application gets a nullable playtime_minutes; the page has playtime_status
(ready/unavailable), playtime_counts [available, explicit zeros, missing] and a nullable
playtime_synced_at in UTC seconds. unavailable requires a zero number of available
times, all values null and an empty synchronisation time.

The whole transfer uses an immutable snapshot of entitlements, names and times. A change of
licenses, logout, loss of CM or revocation of pairing invalidates the cache.
Late responses are rejected by generation; pending requests are aborted,
and the CM callback is removed from the job queue. C checks the fixed snapshot, the owner,
the type and playtime counters and recomputes all results before publishing.

Limits: 20000 history records and AppIDs, a protobuf response up to 4 MiB, up to 32 entries
JSON/64 KiB per page, up to 10 s per CM request and 12 s per cache read. The whole
C transfer has a 600 s limit including waiting and retries. Name allocation on PS5 remains lazy,
according to the actual size; no new large buffer at application start.

Acceptance report, [catalog](STEAM_CATALOG.md).
Sources: [pinned client schema](https://github.com/DoctorMcKay/node-steam-user/blob/master/protobufs/steammessages_player.steamclient.proto),
[upstream CM transport](https://github.com/DoctorMcKay/node-steam-user/blob/master/components/classes/CMAuthTransport.js).
