# Application names and types — task 14

[Polska wersja](../STEAM_CATALOG.md)

Status 2026-10-21: **completed and confirmed on PS5**, build `5003ce3004b2`.
337 owned AppIDs / 84 packages, names, types, filters and retry accepted.

## Usage and scope

Since task 15 the same screen also contains a playtime column, and Refresh library
refreshes it through our own CM session. [Current playtime](STEAM_PLAYTIME.md).

The service runs on the Mac, and the PS5 is paired. After Steam QR sign-in choose
**Start → Library** or **Steam account → Library**. The client downloads the whole entitlement snapshot
with names and types. When done, it shows eight entries at a time: name,
Polish type and playtime. Since task 22 the default filter is Games; the AppID stays in the preview. The bottom-right **Filter** button
cycles: all → games → DLC → tools → demos → other → unknown → all.
Changing the filter goes back to the first page; pages browse only the selected group.
Refresh library repeats the whole transfer and restores the Games filter; after an error the action is named Retry download. Circle goes back to the previous screen.
Since task 20 up/down selects a row, and X opens the basic preview; going back
keeps the page and row. [Current navigation](APP_NAVIGATION.md).
The network and filters do not require switching profile privacy.

The AppID counter covers all owned active entitlements, and **Games** only the
Steam Game type. We do not equate these numbers with the number of purchases or entries visible
in the official library; the [comparison protocol of task 19](STEAM_LIBRARY_COMPARISON.md) sets a common scope. We do not add
applications based on metadata, DLC relations or dependencies: only AppIDs from
received owned packages. AppIDs are deduplicated before metadata is downloaded;
the same application from several packages appears once.

Excluded: shared licences (including borrowed), expired ones, non-Steam entries
and applications without an active owned licence. Owned active free and time-limited ones
remain included, as in task 13; we do not call them permanent purchases.
This stage does not distinguish the purchase source of a single entry; playtime was added in task 15.

## Metadata and classification

The source is **steam-user 5.3.0 picsCache.apps[appid].appinfo.common** after
ownershipCached. Upstream finishes getProductInfo for package contents earlier.
Metadata is frozen together with the licence snapshot; later changes of cache objects
no longer change published pages. A change of licenses invalidates everything.
We do not use the public games list or the store API. A missing package cache
still ends the synchronisation with an error, as in task 13.

| Steam type (case-insensitive) | Group in the application |
| --- | --- |
| Game | Game |
| DLC | DLC |
| Tool, Server, DedicatedServer, Config | Tool |
| Demo | Demo |
| Application, Music, Video and any other valid type | Other; raw type kept |
| Missing / invalid type, Unknown | Unknown |

An unknown future type is not automatically a game. We do not copy missing
names from other sources. Missing appinfo/common or an empty name gives name=null;
the PS5 shows **[No name in Steam]** („[Brak nazwy w Steam]”) with the AppID. A missing type goes to Unknown.
The entry stays in the result, and the counters show what is missing. The user can retry
the transfer; nothing is silently skipped. Packages containing only depots still
count as packages, with no artificial application.

Names are NFC, with control characters and lone surrogates removed, whitespace collapsed,
a limit of 256 UTF-8 bytes at a code point boundary. The font covers ASCII, Latin-1,
Latin Extended-A, Polish letters and selected typographic characters. Long names are
truncated to the column width with “...”; characters outside the font show “?”.
The full name of up to 256 bytes stays in memory/DTO; the renderer does not end the application
because of a foreign character. Full support for all scripts is not claimed.

## API, consistency and memory

The protected GET /v1/catalog has the parameters request_id, limit 1–32 and an optional cursor,
like /v1/licenses. The new API 1 variant **catalog_page** does not change the old DTOs.
Fields: account_steam_id, snapshot_id, synchronized_at, total_count, package_count,
offset, next_cursor, apps, counts and missing_names. Each application has appid,
nullable name, app_type (game/dlc/tool/demo/other/unknown) and nullable source_type.
counts are six counters in this order; their sum equals total_count.
missing_names counts name=null, regardless of a missing type.

The pairing gate and the session owner are checked before the cache. The list is available
only after a matching loggedOn and ownershipCached. The cursor belongs to the snapshot and the limit.
The C client checks the nonce, the Steam source, the owner, the offset, an identical snapshot,
the time and the counters on all pages, and increasing AppIDs between pages.
After receiving everything it additionally recounts all types and missing names; only
then does it make the result available to the renderer. An error or cancellation does not publish a partial list.

Limits remain: 20000 AppIDs, 20000 packages, 32 entries per response, 64 KiB DTO,
180 s for the entitlement cache and 600 s for the whole transfer including retries/HTTP limits.
The client allocates the catalog on the heap only after the first valid page,
with a size following from total_count (up to the limit); an allocation error is explicit.
On a new download and on exit the buffer is freed. Eight records are copied
to the screen/stack. Filters and pages are local. Reading raw AppIDs from task 13
remains available through /v1/licenses and the client's diagnostic mode.

We do not save names, AppIDs, raw types, SteamID, cursors or tokens in logs
or private library files. The steam.catalog_ready log contains only six
type counters and the number of missing names; catalog.page/complete on the PS5 contain only
progress and the number of packages. Catalog metadata lives only in the Mac's memory and is downloaded again after a restart.
Since [task 16](STEAM_SESSION_STORAGE.md) a valid session is restored from the Keychain
without QR; [task 17](STEAM_RECONNECT.md) adds limited connection recovery,
and [task 18](STEAM_LOGOUT.md) full sign-out and removal of the binding.

Acceptance report, [owned licences](STEAM_LICENSES.md).
Sources: [SteamUser — ownershipCached](https://github.com/DoctorMcKay/node-steam-user#ownershipcached),
[getProductInfo](https://github.com/DoctorMcKay/node-steam-user#getproductinfoappids-packageids-includetokens-callback).

[Game list and distinguishing states — task 22](GAME_LIBRARY.md).
