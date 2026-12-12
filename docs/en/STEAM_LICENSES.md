# Own AppIDs from licences — task 13

[Polska wersja](../STEAM_LICENSES.md)

State 2026-10-21: **completed and confirmed on PS5**, build `5602c963334f`.
Real result: 337 AppIDs / 84 packages with private game details.

## Usage

Since task 14 the “Own AppIDs” button („Własne AppID”) is named “Account apps” („Aplikacje konta”) and opens
the catalog with names and types. The description below documents the original acceptance of task 13;
the raw /v1/licenses remains available. [Current usage](STEAM_CATALOG.md).

Leave Steam → profile → Edit profile → Privacy settings → Game details
set to Private. On the Mac `make service` is running. On the PS5 open Steam Sign-in,
start the QR and approve your own account in Steam Guard. After “Steam session active.” („Sesja Steam aktywna.”)
the bottom-left button changes from “Cancel attempt” („Anuluj próbę”) to **“Own AppIDs”**.

This button opens the entitlement preview and fetches all pages. Until the cache
and the whole transfer are complete, a waiting state and progress are shown.
The finished result shows AppIDs: received / all, the number of own packages and
a preview page. Next / Previous page browse 32 numbers at a time from memory.
Download again repeats the whole transfer; Circle returns to the menu. The network runs in the background.

This is a raw list of entitlements, **not a number of games or a catalog with names**. The numbers may
include games, DLC, tools and other applications from own packages. Metadata and
type filtering belong to task 14, playtime to 15.

## Source and scope

SteamUser 5.3.0 has enablePicsCache=true; the cache stays in memory only
(dataDirectory=null). After licenses we invalidate the previous snapshot. Only
ownershipCached allows reading getOwnedPackages/getOwnedApps with the filter:

```
excludeShared: true
excludeFree: false
excludeExpiring: false
```

We exclude shared and expired licences. We include own active
paid, free and time-limited licences. “Own” does not mean only purchases
nor only perpetual access here. Free applications are present only when
they result from an active licence of this account. We do not fetch the public games list
nor require a Steam Web API key or making the profile public.

Upstream may skip packages without metadata, so we additionally check every
own active package and the consistency of the AppID union with getOwnedApps. Missing packageinfo,
an invalid AppID or an inconsistent result cause an error, not a finished partial list.
A package without the appids field may legitimately contain no applications (e.g. depots only).
AppIDs are deduplicated, sorted numerically and limited to uint32 > 0.
Limits: 20000 AppIDs and 20000 package entries. An empty result is ready only
after a valid ownershipCached and checking the cache.

## API and consistency

The protected GET /v1/licenses takes request_id (32 hex), limit (1–32, default 32)
and an optional cursor (32 hex). The production TypeScript handler returns a new variant
of API 1, licenses_page, source=steam:

| Field | Meaning |
| --- | --- |
| account_steam_id | Owner of the active session, uint64 as text |
| snapshot_id | Random snapshot of a specific cache |
| synchronized_at | Snapshot creation time, UTC seconds |
| total_count | All unique own AppIDs |
| package_count | Unique active own packages |
| offset | Position of the page start |
| appids | Up to 32 ascending AppID numbers |
| next_cursor | Next page or null at the end |

The snapshot lives in session memory. A new licenses list, sign-out/CM loss,
session replacement and pairing revocation invalidate it. The cursor is bound
to the snapshot and the page limit; an old or foreign cursor gives SNAPSHOT_EXPIRED.
A new licence requires a new fetch from the beginning; pages are not combined from different
snapshots. A different paired owner gets AUTH_REQUIRED; an unpaired client
PAIRING_REQUIRED before reading. No ready cache gives STEAM_UNAVAILABLE,
an incomplete/faulty cache INTERNAL_ERROR, exceeding the size LIMIT_EXCEEDED.

The JSON Schema/Node/Python/C validators cover the same variant: ranges, types,
no extra fields, ascending AppIDs, offset and the pagination end condition.
The existing library_page and auth keep their format unchanged.

The C client fetches all pages into a bounded in-memory buffer. It checks
the response nonce, owner, snapshot, time, constant counters, offset and AppID order
also across pages. Only receiving exactly total_count and the end of
pagination sets the ready state and makes the numbers available to the renderer. Corruption,
cancellation, account change, error and timeout do not publish a partial result.
The cache without a response has a 180 s limit; the whole client transfer is limited to
600 s, including waiting for the cache and HTTP limits. RATE_LIMITED respects
retry_after_ms. There is no unbounded loop or silent truncation to a single page.

In the logs we record only fixed events, stages and counters:
steam.ownership_loading/ready/failed and licenses.page/complete on the console.
We do not record AppIDs, package numbers, SteamID, the snapshot, cursors or tokens.
No file with the library is created; private numbers are visible only in the protected API
and on the TV. Tokens and the session are still only in the Mac's memory.

Acceptance report, [SteamUser session](STEAM_CLIENT.md).
Source: [SteamUser — getOwnedApps and ownershipCached](https://github.com/DoctorMcKay/node-steam-user#getownedappsfilter).
