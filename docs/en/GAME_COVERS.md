# Game covers — task 23

[Polska wersja](../GAME_COVERS.md)

Status: completed on PS5, build 45d903ee5200. Acceptance report.

## Design

Audience: a PS5 user browsing the library with a DualSense from the couch.
Colors: background #172638, panel #23374c, selection #304c65, accent #7eccef,
text #edf4f8, secondary #9cb1c4. Barlow SemiCondensed Semibold for titles,
Barlow Regular for the list and data. We keep eight rows and the existing buttons.
On the left a portrait cover of the currently focused game, on the right the name, type and time.
Distinguishing feature: the cover changes with the DualSense focus and does not take legibility away
from the small thumbnails in every row. Assessment before implementation: the character of the
existing TV interface is preserved; a large poster makes sense with eight rows.

## Implementation and acceptance criteria

- [x] Protected HTTPS route: own AppIDs and a fixed Steam source, no arbitrary URL proxy.
- [x] Bounded download, JPEG/PNG decoding on PS5 and a memory budget.
- [x] Independent image thread, LRU cache and protection against late responses.
- [x] Placeholder artwork when the image is missing, corrupt or a network error occurs.
- [x] Tests for AppID assignment, limits, corrupt data and regressions.
- [x] Renderer previews and a trial of real covers, selection changes and an error on PS5.

The prototype uses the Mac to relay the public Steam image. The console
decodes the original JPEG/PNG. The memory cache is bounded; a persistent metadata
cache and full offline mode remain task 29.

Sources: [Steamworks — Library Assets](https://partner.steamgames.com/doc/store/assets/libraryassets),
[stb_image](https://github.com/nothings/stb/blob/013ac3beddff3dbffafd5177e7972067cd2b5083/stb_image.h).

## Limits and protocol

`GET /v1/covers?request_id=<32 hex>&appid=<uint32>` requires the console key,
an active owner session and the complete list of the owner's entitlements. After the download
it checks the session and the entitlement again. A 200 response has `application/octet-stream`,
a strict Content-Length and the prefix `PS5COVER/1 <request_id> <appid>\n`, followed by
the original JPEG/PNG. The client compares the nonce and the AppID before decoding.
A missing image yields 404. TLS and pinning to our own CA stay the same as in the API.

The service uses only the fixed HTTPS domain `shared.fastly.steamstatic.com` and the path
`/store_item_assets/steam/apps/<appid>/...`. The file name is restricted to JPEG/PNG
with an optional 40-hex hash from PICS; missing metadata falls back to legacy library_600x900.jpg.
No redirects, cookies or Steam tokens in the CDN request. Limit 1 MiB,
3500 ms, two operations at once, LRU 32 entries / 8 MiB, misses cached for 30 s.
Public metadata for 440 and 570 and both path variants were checked on 2026-10-22;
both returned JPEG 200. The user's private list was not read for this.

PS5: a separate HTTPS client and image thread; the main QR/catalog client works
independently. After the focus rests for 180 ms the selected cover is downloaded.
RAM cache: 12 LRU entries, at most 2 332 800 bytes of 180×270 RGB32 pixels.
One copy for the renderer is 194 400 bytes. The stb_image decoder is restricted to
JPEG/PNG, images up to 1200×1800, portrait aspect ratios 1:1–1:3, 24 MiB of allocations.
Decoders are serialized by a mutex, because the native runtime does not provide emulated TLS.
The whole image is fitted proportionally into the box; transparency is composited onto the UI background.

A cache entry is keyed by AppID; a failed image is marked for 30 s.
A late image goes only under its own AppID. A change of owner or loss of
the active session clears the cache and invalidates in-flight responses. The UI additionally
checks the AppID before drawing. The placeholder artwork is drawn in code.
Logs contain only the result of the operation, without AppIDs, names, image addresses or pixels.

## Assessment after rendering

Synthetic screens of a ready cover and a missing one were reviewed. After the review the
names were moved to the right so that the selection bar does not touch the first letter. The list keeps
the type and time columns, eight rows and the safe TV margins. Preview images
are synthetic; we do not store screenshots of the private library.

## Verification on the Mac

Protected HTTPS handler and the real C client under ASan/UBSan: PNG/JPEG decoding,
a cache hit without a new request, 12-entry LRU, negative cache, corrupt image,
wrong nonce, an oversized declared response, a late response with a different selection
and clearing together with invalidation of operations after logout. The main session client
stays active. The renderer refuses to draw a cover with a different AppID and keeps
buffer bounds in every state and after the pad disconnects.

Additional decoder tests cover huge dimensions, an unsupported format,
the byte limit and repeated errors interleaved with a valid read. The service checks
PICS, the fixed URL, the absence of redirects and CDN credentials, stream limits,
LRU, TTL and the pairing/entitlement gate before image access.

Hardware acceptance and the archive are described in the report.

## Full-quality covers (2026-10-25)

180×270 thumbnails remain for the library grid. The details screen (420×630), the Start carousel (300×450) and the
details background (hero 960×310) get separate images from public Steam assets — no external services,
no credentials in the request, only `shared.fastly.steamstatic.com/store_item_assets/steam/apps/<appid>/…`.

**Image client** (`network_large_update` / `network_large_take`, `src/network_client.h`): one selection
(AppID, kind), the same delay as for thumbnails (180 ms), its own job mode (20) in the same single job
slot of the "images" thread. Cover source order: `library_600x900_2x.jpg` (1200×1800) → `library_600x900.jpg`
→ path from PICS (`<hash>/library_600x900_2x.jpg`, then `<hash>/library_600x900.jpg`); background: `library_hero.jpg`
(1920×620). 404/410 moves to the next source, any other error ends the attempt. Response limit 2 MiB.
A finished image is handed over once (pixel ownership passes to the caller); on error — "unavailable" for
30 s for that pair, and the interface keeps showing the thumbnail. A change of owner (logout, another account) clears
the selection and invalidates the in-flight job; a late result never reaches the next account.

**Scaling** (`cover_image_decode_kind`, `cover_image_resample`): the whole image is fitted (no cropping),
with bars in the background color; downscaling uses an exact area filter (box average with fractional weights for edge
pixels — the test compares against a computation in rational numbers, difference ≤ 1), upscaling is bilinear. The grid
thumbnail now uses the same filter (previously nearest neighbor). JPEG and PNG without transparency are
decoded to RGB (¼ less decoder memory), PNG with alpha to RGBA and composited onto the `#172638` background.
The 420×630 cover is the "master": the 300×450 carousel image is derived from it (`cover_image_resample`) without
downloading or decoding again.

**Disk** (`cover_cache_load_kind` / `cover_cache_save_kind_if`): separate indexes and slots, the same record format
and checks as thumbnails (store key, pixel digest, LRU, no links, re-authorization of the write under
the `cover-cache.lock` lock). Since 2026-10-28 logout does **not** clear covers (section "Covers on disk"); they are removed only by
“Clear cache…” („Wyczyść cache…”) (`cover_cache_clear_all`, all three stores of every provider together with `*.tmp` files).

**Duplicates in the index** (O6, `docs/research/PEERS_2026-12-12.md`): every index read checks that no id appears in two
slots. Earlier builds compared every pair (523 776 comparisons at 1024 slots), 1.4.3 had a linear-probing hash set (fast,
but maliciously arranged ids sharing the 11 low bits form one probe chain: 430 µs; plus an allocation of its own that
returned -1 under memory pressure). Since 1.4.4 the ids of used slots go to a 4 KiB local array (cover threads have
stacks ≥ 512 KiB), are sorted by an in-file heapsort (no allocation, no libc, O(n log n) for any content, at most 1024
entries) and adjacent pairs are compared. The index is accepted and rejected exactly as before (differential test
`tests/cover_index_diff_harness.c`, also through `load_index`: a rejected file leaves an empty index with the public key).
As a read now allocates nothing but the file buffer, under memory pressure it returns 0/-2 where the 1.4.3 hash set
could return -1 (intended). A save reserves the index buffer before replacing the image file, so a lack of
memory never leaves the old index naming a new image. Measured on a Mac (`-O2`, full 1024-slot index): against the pairwise comparison the duplicate check
alone 64 µs → 15 µs (worst data shape 17 µs), the whole index read 335 µs → 173 µs (the rest is the file's SHA-256);
against 1.4.3's hash set the gain is only in the probe chain (the worst-case benchmark: 432 µs → 15 µs) — with ordinary
ids the check takes longer (0.8 µs → 15 µs) and the whole read 158 µs → 173 µs (the price of a guaranteed bound).

Epic cover URLs are saved by every sync into the private file `epic-art.bin` (bound to the account by a digest, without
the account identifier, with a checksum); after a start with the library from cache, the URLs are loaded from it, so missing
covers download without a manual sync. Logging out of Epic and “Clear cache…” remove the file. Description: [LIBRARY_PROVIDERS.md](LIBRARY_PROVIDERS.md).

| Disk store | Files | Slot size | Total |
| --- | --- | --- | --- |
| 180×270 thumbnails (since 2026-10-27: 1024 per provider, previously 256; the old 256 index is read and widened on write) | `cover-index.bin`, `cover-000…1023.bin` (Epic: `epic-cover-*`) | 194 496 B | 1024 × = 199.2 MB (~190 MiB) per provider |
| 420×630 masters | `cover-large-index.bin`, `cover-large-00…23.bin` | 1 058 496 B | 24 × = 25.4 MB |
| 960×310 backgrounds | `cover-hero-index.bin`, `cover-hero-0…7.bin` | 1 190 496 B | 8 × = 9.5 MB |

**RAM (accounting for the minimum budget of 64 MiB; since 2026-10-25 the budget grows up to 512 MiB — section "Memory and speed")** — 0x00RRGGBB pixels, 4 B/pixel:

| Item | Bytes |
| --- | --- |
| details cover 420×630 | 1 058 400 |
| carousel cover 300×450 | 540 000 |
| hero background 960×310 | 1 190 400 |
| job from disk (record buffer + master + index) | ≈ 2.13 MB transiently |
| job from network: response ≤ 2 MiB + master 1.06 MB + decoder peak | ≤ 19.4 MB transiently (progressive JPEG) |
| scaling (row buffers) | < 16 KB |

Peak of the stb decoder allocator (`cover_image_stats`, measured on the host, `tests/test_cover_image.py`):
JPEG 1200×1800 4:2:0 baseline 9 756 623 B, progressive 16 265 468 B, PNG RGB 1200×1800 12 969 000 B,
JPEG 1920×620 (hero) 5 392 703 B; PNG RGBA 1200×1800 estimated ≈ 17.3 MB. The decoder limit stays 24 MiB,
and decodes are serialized by a mutex — at most one peak happens at a time (thumbnails and large covers
share the "images" thread). Within the budget: frame 8.3 MB + UI ≈ 3.75 MB + bridge thumbnail slots ≤ 6.2 MB +
thumbnail RAM cache 16 × 194 400 B = 3.1 MB + library (20 000 games, doubled during a refresh)
≈ 14 MB + decoder ≤ 16.3 MB + response 2 MiB leaves ≈ 10 MB of headroom for copies of large covers in the bridge
(e.g. 6 × 1.06 MB = 6.35 MB) and the hero background (1.19 MB). Game downloads (the manager) shrink the slots as before.

**UI bridge and screens** (`ui_bridge_large_covers`, `ui_view_large_covers`, `docs/UI_2.md` §5): a wish list every frame —
the details cover (420×630) and the game's hero background on the details screen (also under a dialog), then the focused
carousel card and the visible cards (300×450). Thumbnails take priority: while the bridge is still waiting for a thumbnail, a large cover
is not selected (one job slot of the "images" thread), so the grid never waits for a large image. Finished pixels pass
into the bridge's ownership (no copy) into an LRU of **8 slots** bounded by bytes: **7 MiB** (`UI_LARGE_BYTES`; the wishes of one
frame are at most 1 058 400 + 1 190 400 + 6 × 540 000 = 5 488 800 B), and while the download manager is working — **3 MiB**
(`UI_LARGE_BYTES_DOWNLOADING`: details + hero + one card; surplus not wanted in that frame is freed immediately).
A large cover is requested only when it fits in the limit without evicting wanted ones. A buffer of the wrong size is
rejected; no response for 15 s or "unavailable" → retry after 30 s, and until then the screen shows the
thumbnail (upscaled bilinearly). An account change / logout clears the slots; the memory counter returns to 0 (test
`test_large_covers_priority_bounds_retry_timeout_and_owner_change`). Screens: details draw 420×630 in a 420×630 box
(1:1), the carousel 300×450 (focus ×1.06), and the hero 960×310 stretched to 1920×620 at the top of the details screen with opacity
0.28 → 0 (vertical gradient, the text stays legible). Golden images `details-hd`, `start-carousel-hd`.

**Worst-case memory accounting at the minimum budget** (64 MiB = 67.1 MB — what the application gets when the console memory query fails): frame 8.29 MB + UI (atlas, lists) 3.75 MB + bridge thumbnail
slots 32 × 194 400 B = 6.22 MB + client thumbnail RAM cache 16 × 194 400 B = 3.11 MB + library of 20 000 games during
a refresh ≈ 14 MB + decoder peak (progressive JPEG 1200×1800) 16.27 MB + response 2.10 MB + master 1.06 MB +
derived carousel 0.54 MB + bridge large covers 7.34 MB = **62.7 MB**, i.e. ≈ 4.4 MB of headroom even with everything at once.
During downloads large covers take ≤ 3.15 MB, and the client thumbnail RAM cache is shrunk by the manager as before,
which frees > 4 MB for the download pipelines. Decoding and large covers do not change the grid's steady-state usage.

**Diagnostics** (no AppIDs, paths or addresses): `steam.result` 30 = disk hit (0/1), 35 = source index
(0 = 2x, 1 = 1x, 2/3 = PICS paths; background 0), 31 no entitlement, 32 memory, 33 download (`-STEAM_IO_*`),
34 decoding, 36/37 stb failure reason and identifier; `cover.result` as for thumbnails.

## Memory and speed (2026-10-25)

The user prefers speed over saving memory. The budget of managed buffers (`src/memory_budget.c`) is no longer a fixed
64 MiB: at native application start, `memory_budget_probe` asks the system for the title's free flexible memory
(`sceKernelAvailableFlexibleMemorySize`; both `mmap` blocks ≥ 64 KiB and the libc heap with mbedTLS and cJSON draw from it)
and picks `(free − 160 MiB) × 3/4`, rounded down to 16 MiB, in the range **64–512 MiB** (64 MiB when the query fails). A trial
of the RetroArch probe on the same console: 448 MiB configured, 403 MiB free → **176 MiB**. The choice is logged as
`ui.renderer` 20 (budget in MiB), 21 (free flexible memory in MiB, −1 = query error), 22 (configured in MiB).
Direct memory (12 GiB) is not used for these buffers — that path has not been tested on this title.

Caches grow with the budget (`memory_share`: base + (budget − 64 MiB) × share, with a cap; at 64 MiB each has
its former size):

| Store | 64 MiB | 176 MiB | 512 MiB | Share / cap |
| --- | --- | --- | --- | --- |
| bridge thumbnail slots (`ui_bridge_cover_slots`, 180×270 textures) | 32 (6.2 MB) | 204 (39.7 MB) | 640 (124.4 MB) | 2/7, ≤ 128 MiB, table 640 |
| bridge large covers (`UI_LARGE_BYTES`, 64 slots) | 7 MiB | 23 MiB | 64 MiB | 1/7 |
| … during downloads (`UI_LARGE_BYTES_DOWNLOADING`) | 3 MiB | 11 MiB | 32 MiB | 1/14 |
| download chunk buffers (`DOWNLOAD_BUFFER_BUDGET`) | 16 MiB | 32 MiB | 64 MiB | 1/7 |
| reserve for UI/decoder during downloads (`DL_MEMORY_RESERVE`) | 8 MiB | 16 MiB | 40 MiB | 1/14 |

Worst-case accounting at 176 MiB (184.5 MB): frame 8.3 MB + UI 3.75 MB + bridge thumbnails 39.7 MB + client thumbnail
RAM cache 16 × 194 400 B = 3.1 MB + library of 20 000 games during a refresh ≈ 14 MB + decoder peak 16.3 MB
+ custom cover response ≤ 4.2 MB + master and thumbnail 1.25 MB = 90.6 MB, plus large covers 24.1 MB without downloads
(**≈ 115 MB**), and during downloads large covers 11.5 MB + chunk buffers 33.6 MB (**≈ 136 MB**; the 16.8 MB reserve counted
by the manager stays free). At 512 MiB (536.9 MB): ≈ 242 MB without downloads, ≈ 276 MB during them.

Prefetch (`src/ui_screens.c`): the library window covers the visible rows plus **one page before and after** (`UI_WINDOW_MAX` 96), the
thumbnail wish list (`UI_COVER_WANT_MAX` 192) goes: focus, visible rows, next page, previous page, all carousel
cards; large covers: the carousel (visible ± one card) and **the details cover of the game under the grid focus** (the details screen
opens immediately with it; at the end of the list, so thumbnails take priority). The 180 ms delay (`network_cover_update`)
now applies only to a selection change while the previous cover has not finished yet — the prefetch queue (previous one done or
"unavailable") runs without pauses. Game downloads: up to 16 CDN connections (`DOWNLOAD_CONNECTIONS`, was 8), 8 processing threads
(was 4), a queue of 256 chunks (`DL_TODO`, was 64). The stb decoder limit (24 MiB) is unchanged — the largest measured peak
is 16.3 MB (progressive JPEG 1200×1800), and a custom-cover PNG RGBA 1920×1920 of ≈ 14.7 MB image + row buffers fits
in it. Library refresh buffers are sized to the number of games (up to 20 000) and needed no changes.

The managed memory counter still returns to 0 on exit (`perf.released`), and the `perf.memory`/`perf.released` validator
(`scripts/diagnostics.py`) accepts values up to 512 MiB.

## Custom cover (2026-10-25)

Game details → **Cover…** („Okładka…”) (`NAV_COVER`) shows a strip of cards (6 on screen, ✕ selects, ←/→ or ↑/↓ moves, ○ goes back):

1. **This game's Steam artwork** (public CDN, no credentials, `shared.fastly.steamstatic.com/store_item_assets/steam/apps/<appid>/…`):
   `library_600x900_2x.jpg` (“Cover 2x”), `library_600x900.jpg` (“Cover”), the capsule path from PICS when different (“Store
   cover”), `header.jpg` (“Header”), `capsule_616x353.jpg` (“Wide capsule”), `library_hero.jpg` (“Background art”).
   Missing asset (404) → a “no image” card.
2. **SteamGridDB** — when a free API key has been saved in Settings: `GET https://www.steamgriddb.com/api/v2/grids/steam/<appid>?dimensions=600x900,342x482,660x930&types=static&mimes=image/png,image/jpeg&nsfw=false&humor=false`
   with `Authorization: Bearer <key>`; the client (`src/steamgriddb.c`) still rejects animated, nsfw, humor and epilepsy entries,
   WebP, landscape ones and addresses outside `https://cdn2.steamgriddb.com/grid|thumb/<32 hex>.<png|jpg>` (both hosts checked
   2026-10-25: 200 response without redirects, certificate Google Trust Services WE1 → GTS Root R4 from the Mozilla bundle
   in `steam_roots.h`). The card preview is the `thumb` (≤ 1 MiB) — no key in the request; the full image is downloaded once, on selection
   (≤ 4 MiB, JPEG/PNG signature, APNG rejected). Key 401/403 → “SteamGridDB rejected the key — check it in Settings.”, network error → Steam artwork only.
3. **“Restore Steam cover”** („Przywróć okładkę Steam”) — the last card, when the game has a custom cover.

**Selection** (`network_cover_apply`, job 22 of the "images" thread): download, decoding with `cover_image_decode_any` (any
orientation up to 1920×1920, sides ≤ 4:1, fitted without cropping onto the `#172638` background — a landscape header becomes a strip
in a portrait frame) into the 420×630 master and the 180×270 thumbnail, saving both in the owner's disk stores, saving the choice
(`src/cover_choice.c`: `<private directory>/cover-choices.bin`, PrivateStore 0600, entries `<appid> <source> <path|URL>`,
≤ 1024 games) and swapping the thumbnail in RAM; the bridge gets a change counter (`network_cover_apply_state`) and drops that game's slots,
so the grid, carousel and details show the new cover immediately. When a choice exists, the regular thumbnail and master jobs, when there is
no entry on disk, download the **chosen** artwork instead of the default one (the hero background stays from Steam). Restoring downloads
the default Steam artwork like the regular jobs and removes the choice only after success.

**Ownership and logout:** choices **survive logout** (user's decision, 2026-10-25): logout clears only
the cover stores, and the chosen cover is downloaded again from the saved reference. **The SteamGridDB key stays too** — it is the user's SteamGridDB key, not Steam
account data (`steamgriddb-key.bin` in the private directory: 76 B record, PrivateStore 0600, “Delete key” = □ on the row in Settings).
The key is typed on the on-screen keyboard (`UI_PTEXT_SGDB_KEY`, 16–64 letters/digits), passes to the bridge thread only for the duration of the save
(buffers cleared), the model knows only “Saved” / “None — enter a key”; it never reaches logs or diagnostics, and the request buffer
with the `Authorization` header is cleared after sending.

**Diagnostics** (no AppIDs, paths, addresses or key): `steam.result` 38 = SteamGridDB list result (0 ok, otherwise
−`STEAM_IO_*` or 20 key / 21 response), 39 = selection/restore failed (−`STEAM_IO_*`), 40 = choice saved
(source: 0 Steam default, 1 Steam asset, 2 SteamGridDB); `cover.result` as for thumbnails.

**Tests:** `tests/test_steamgriddb.py` (20: parser, validators, 0600 key store, local TLS server with a test CA for both
pinned hosts, headers, statuses, limits, signatures, cancellation, bad certificate), `tests/test_cover_choice.py` (codec,
validation, store, logout, limit), `tests/test_native_adapter.py` (list, previews, SteamGridDB and Steam selection, selection without
an entry on disk, restore, rejected/missing key, game outside the library), `tests/test_cover_image.py`
(`test_chosen_cover_any_orientation_is_fitted_and_bounded`), `tests/test_app_shell.py` (scenario 74), bridge
(`test_console_glue_download_manager_and_catalog_window_api`), golden images `cover-pick`, `cover-pick-nokey`,
`cover-pick-loading`, `settings-sgdb`, `text-sgdb-key`.

## Covers on disk, parallel downloading, “Download all covers”, “Clear cache…” (2026-10-28)

Backlog: “Covers persistently on disk, Epic and Steam”, “Covers stay in the cache after logout”, “Settings: Download all
covers”, “Settings: Clear cache”. Implemented on the host; PS5 trials — below.

### Covers on disk

- Covers (180×270 thumbnails, 420×630 masters, 960×310 backgrounds) are **public game artwork**. They stay in the disk store
  regardless of logout and account change, for every provider (Steam: mode 18 and session state 8; Epic: `do_logout`). Manual
  cover choices already stayed before.
- **Store key**: a provider's files (prefix `<key>-`, section "Cache per provider" in LIBRARY_PROVIDERS.md) have one
  key stored in the index and in the header of every image. A new index gets SHA-256(`<key>:public`), i.e. **no
  account**. An index from an earlier version keeps its key (SHA-256 of the SteamID / `epic:`+account), and new entries are
  appended to it — previously downloaded covers stay valid without migration.
- **Reading does not require an account** (`owner` ignored, may be NULL). An installed game of a logged-out provider therefore has its cover
  and thumbnail from disk. The image client accepts any valid game identifier (`cover_allowed_locked`). Downloading
  from the network and saving still require the provider's account (`native_cover_authorized`, re-authorization under the lock). The picker
  and applying a choice — as before only with a known account (`cover_fetch_allowed_locked`).
- **Privacy:** the store lives in the application's private directory (0600). After an account change we show only covers of games
  from the current account's library — the UI asks only for its own identifiers. The presence of a cover reveals at most that the game was
  once in some library on this console. That is the same level as the files of installed games. There are no tokens or
  account identifiers in plain text here.
- **No expiry:** an entry does not expire (previously after 30 days). Once downloaded, it is read from disk at every start.
  Refresh: a new cover choice or “Clear cache…”. Limits unchanged: 1024 thumbnails, 24 masters and 8 backgrounds per provider,
  LRU.

### Parallel downloading (`network_cover_prefetch`)

- The image client has `NETWORK_COVER_FETCHERS` = 4 fetcher threads (started on first use, 1 MiB stack). They work
  alongside the job thread, which still handles the selected cover, large covers and the picker.
- The UI passes a list of missing covers in order: first the visible rows, then the pages ahead (up to
  `NETWORK_PREFETCH_MAX` = 64 and no more than the RAM slots). The threads load them from disk, and download the missing ones and save them to
  disk, several at once, into the RAM slots. Subsequent `network_cover_update`/`network_cover_view` calls get the finished image immediately.
- Nothing is downloaded twice. An identifier being processed by a fetcher thread is not started by the thumbnail job, and vice
  versa. A fetcher thread failure (`fresh`) counts as the attempt for this visit: entering the row does not retry immediately.
- Applies to Steam and Epic. Missing Epic covers also download after a start from cache, without a sync — the URLs are
  in `epic-art.bin`.

### “Download all covers” („Pobierz wszystkie okładki”) (`network_cover_fetch_all`)

- Covers all games (`app_type` 0) of the usable aggregated library: every logged-in provider, Steam also offline
  (7). It downloads only thumbnails, because the master and background stores are small LRUs. It runs in the background on the fetcher threads, after the
  visible list. First, with one index read per provider (`cover_cache_list`), it subtracts the covers already on disk.
- Per provider it takes at most `COVER_DISK_SLOTS` games — the rest would evict its own covers (`skipped`).
- Progress: `network_cover_fetch_status` → `{state, total, done, failed, skipped}`, percent = (done+failed)/total. Interrupted by:
  `network_cover_fetch_cancel`, an account change (login, logout) and “Clear cache…”.
- Diagnostics (numbers only): `steam.result` 41 = covers present after the pass, 42 = failed.

### “Clear cache…” („Wyczyść cache…”) (`network_cache_clear` + `EPIC_CMD_CLEAR_CACHE`)

- On a fetcher thread: drops the covers in RAM and the current download, interrupts “Download all covers”, then removes the cover
  stores of all providers (`cover_cache_clear_all`) and the metadata files of all providers
  (`metadata_cache_clear_all`). State: `network_cache_clear_state` → `NET_CLEAR_{RUNNING,DONE,FAILED}` and errno. Diagnostics:
  `steam.result` 43 with the error code (0 = OK).
- Epic separately: `epic_account_command(EPIC_CMD_CLEAR_CACHE)` removes the catalog responses (`epic-catalog.bin`), `epic-art.bin`
  and `metadata-epic.bin`. Result: `epic_account_cache_clear_state`, diagnostics `epic.library` 14.
- It also removes the remembered automatic SteamGridDB cover decisions (`sgdb-matches.bin`, section below) — games are searched again.
- **Kept:** account sessions, cover choices (`cover-choices.bin`), the SteamGridDB key, installed game titles
  (`titles.bin`), installed games and their records, Epic installation facts (`epic-games.bin`). Libraries in RAM keep working
  until the next start. A start without a library file syncs it again (Epic: `sync_wanted = !part_count`).

### Tests (host)

`tests/test_cover_cache.py` (reading with any account and with no account, no expiry, an index with an account key from an earlier
version, `cover_cache_clear_all`, `cover_cache_list`, a differential test of the index duplicate check on 9000 random
and damaged indexes with ASan/UBSan), `tests/test_native_adapter.py` (covers after Steam and Epic logout
from disk without a request; 32 covers on 4 threads, 2–5 in flight at once, time < ⅔ of serial; failure without immediate
retry; “Download all covers”: 360 games, saved without a request, second pass without requests, interruption; “Clear cache…”
preserving choices; memory counter 0), `tests/test_epic_account.py` (Epic covers after logout,
`EPIC_CMD_CLEAR_CACHE`).

## SteamGridDB for non-Steam games (2026-10-29)

Previously SteamGridDB worked only for Steam games and local games with a Steam AppID (`/api/v2/grids/steam/<appid>`). GOG covers
from the API are a horizontal logo, Epic covers are badly cropped for the 600×900 tile, and a local game without a match has none.
Scope (user's decision): **manual and automatic**. Implemented on the host; PS5 trials — S1–S5 below.

### Manual: “Cover…” („Okładka…”) of every game (`native_pick_list`)

- **Steam unchanged.** A local game **with** a Steam AppID — as before, a list by AppID.
- **Epic, GOG, local game without an AppID** (and any non-Steam game after “Search by another name…” („Szukaj inną nazwą…”)), when a key is saved:
  1. `GET https://www.steamgriddb.com/api/v2/search/autocomplete/<title, UTF-8 percent-encoding>` with `Authorization: Bearer
     <key>` (`sgdb_search`, response ≤ 256 KiB, cJSON with a memory budget, up to 16 results, names ≤ 127 B without control
     characters). Title: the name from the catalog or from `titles.bin` (`network_title_lookup` via `network_cover_titles`; local
     game — its name in the library, also after “Rename…”).
  2. Game selection: the first result whose **normalized** name equals the title, and if there is none — the first result
     (`sgdb_match_pick`). Normalization (`sgdb_normalize`): ASCII letters lowercased, digits, `&` → `and`, the rest of ASCII (spaces,
     punctuation) skipped, also skipped ™ ® ©, the no-break space and typographic quotes/dashes; other UTF-8 characters
     unchanged (e.g. "ŻÓŁW" ≠ "żółw").
  3. `GET /api/v2/grids/game/<SteamGridDB id>` with the same query as for Steam (600x900/342x482/660x930, static,
     png/jpeg, no nsfw/humor) and the same parser/filter (`sgdb_grids_game`); previews and the full image from the pinned
     `cdn2.steamgriddb.com` without the key — as before.
- Cards: first the platform artwork (caption “Epic Games” / “GOG” / “Local install”), then the SteamGridDB grids, then
  **“Restore default cover”** (for Steam still “Restore Steam cover”) and finally **“Search by another name…”** (only a
  non-Steam game, saved key, list loaded). Status line under the strip:
  - “SteamGridDB: covers for “<name>”.” / “SteamGridDB: “<name>” has no portrait covers.” — the name of the matched SteamGridDB
    game (shown, never logged), so that a wrong match is visible;
  - “SteamGridDB found no game with this name — select “Search by another name…”.” (no results or a game without a title);
  - “SteamGridDB is limiting requests — try again shortly.” (429);
  - “SteamGridDB is unavailable now — showing only the game platform's images.” (network error, non-Steam game);
  - without a key: “SteamGridDB: add a free key in Settings to see community covers.” (now also for Epic/GOG).
- **“Search by another name…”** („Szukaj inną nazwą…”) opens the keyboard (`UI_PTEXT_SGDB_QUERY`, heading “Search covers by another name”, hint “Game
  name on SteamGridDB, ideally English. Kept until the app closes.”, prefilled with the last name typed or the game's name,
  1–100 B). The picker stays open under the keyboard; ✕ “Save” → `network_cover_pick_query` → the list starts over with the typed name
  (replaces the SteamGridDB part, the platform artwork stays). The name is **only in RAM** and only for one game (the next game
  replaces it); it does not reach the disk or the logs.
- Selecting a grid works as before (`cover-choices.bin`, source 2) — for Epic/GOG/local games too.

### Automatic: “SteamGridDB covers for GOG and Epic” („Okładki SteamGridDB dla GOG i Epic”) (Settings)

- A row after “Sync libraries at start”: “SteamGridDB covers for GOG and Epic” — “No” / “Yes” / “Yes — no
  key”. Description: “GOG and Epic Games games without a chosen cover get a portrait cover from SteamGridDB (the highest rated)
  when a title search gives one clear match. Otherwise the platform cover stays.” Saved in `ui-prefs.bin` **v4**
  (byte 19: bit 0 sync at startup, bit 1 this setting; a v4 file is created only when the setting is enabled, so
  older versions still read the file without it). Disabled by default.
- Enabled: for a GOG/Epic game **without a player choice** (`cover_choice_get` = none) the thumbnail (fetcher threads, thumbnail job,
  “Download all covers”) and the details master use `auto_cover` before the disk store:
  1. a decision from `sgdb-matches.bin`; no decision (or a negative one older than 7 days) → a search as above, but **strict**:
     exactly one result whose normalized name equals the title (`SGDB_FIND_EXACT`); 0 such (`INEXACT`/`NONE`) or
     ≥ 2 (`AMBIGUOUS`) → negative decision, the platform cover stays;
  2. hit → the list of that game's grids, **the highest rated** (`score`, on a tie the server's order; **UNVERIFIED**:
     the meaning of `score` in the API response) → positive decision (SteamGridDB game id + digest of the grid URL);
  3. the image is downloaded once (≤ 4 MiB, without the key), decoded to **both** sizes (thumbnail and master), saved in the disk
     stores, "applied" bits in the decision. Later visits and restarts read the disk without requests.
- Network error, 401/403, 429, missing title/key → **no decision** (it will try at the next download), platform cover.
  A deleted grid (404 from cdn2) → a negative decision for an hour, platform cover, then a new search.
- **The player's choice always wins**: a game in `cover-choices.bin` is neither searched nor touched; applying a choice clears the
  "applied" bits. “Restore default cover” with the setting enabled and a grid found restores **that grid**.
- **Disabling** returns to platform covers: the image client drops GOG/Epic covers from RAM (the bridge — its slots), and at the
  next download the kind holding a grid is removed from the disk store and the platform cover is downloaded.
  Decisions stay (re-enabling does not search a second time, only downloads the image). Without a key the saved decisions work; new
  searches require a key.
- “Download all covers”: a GOG/Epic thumbnail on disk counts as done only when the decision is settled
  (`auto_settled`) — otherwise the pass downloads it via `auto_cover`. “Clear cache…” removes `sgdb-matches.bin`.

### Limits, queue and decision store (`src/sgdb_match.c`)

- **One API request at a time** for the whole process (`sgdb_gate_enter/leave`), **≥ 300 ms** after the end of the previous one
  (`PS5PCGL_SGDB_GAP_MS`). **429**: a pause according to `Retry-After` (seconds, ≤ 3600; an HTTP date or none → 60 s); a waiter whose
  pause does not fit in its wait limit (picker 15 s, fetcher thread 30 s) immediately gets `SGDB_E_RATE`.
  Images from cdn2 do not go through the queue (no key, as before).
- `sgdb-matches.bin` (private directory, PrivateStore 0600, atomic write, lock `sgdb-matches.lock`): `"SGDM"`, version 1,
  3 zero bytes, count (u32 LE), 32 B records sorted ascending by game id (id, SteamGridDB game id, decision time — Unix seconds, state
  1 found / 2 none, applied bits, extension .jpg/.png/.jpeg, 0, 16 B URL digest), CRC-32 of the whole.
  ≤ 2048 decisions (a full table evicts the oldest). A corrupt file = an empty table, replaced at the next write;
  an unreadable one = no write (it will not overwrite saved decisions). The grid URL only as a digest — no titles or names.

### Diagnostics (fixed codes, no titles, queries, identifiers, addresses or key)

`steam.result`: **50** picker search (0 ok, otherwise 20 key / 21 response / 22 limit 429 / −`STEAM_IO_*`),
**51** its match (`SGDB_FIND_*`: 0 exact, 1 first result, 2 none), **52** automatic decision of a new search
(0 exact, 2 none, 3 ambiguous, 4 no exact name, 5 exact without a grid), **53** automatic request failed
(as 50; no decision saved), **54** automatic grid image (0 saved, 8 deleted from cdn2, otherwise −`STEAM_IO_*`),
**55** setting changed (0 off, 1 on). Codes 38–40 unchanged.

### Tests (host)

`tests/test_steamgriddb.py` (31: + `score` and choosing the highest rated, search parser, request with percent-encoding
and key, statuses 200/401/403/404/429 with `Retry-After`/5xx/HTML/oversized response, queries rejected without the network, game grids,
normalization and match rules, `sgdb_find` — exact/ambiguous/first/none/429 and a gap ≥ 300 ms, queue and
pause after 429, decision store: write/read/freshness/eviction/clearing, file corruption),
`tests/test_native_adapter.py` (Epic picker: match with ™, no results, “Search by another name…” and its errors, first
result, game without grids, key rejected/missing/429, grid selection; automatic: ambiguous → platform, player choice without
a search, unambiguous → highest-rated grid and both sizes from one download, restart without requests, fetcher threads,
404 → platform and retry after an hour, disabling → platform, re-enabling, restore to the grid),
`tests/test_app_shell.py` (Settings row, the “Search by another name…” card — only a non-Steam game with a key, keyboard, picker
open under it), `tests/test_ui_bridge.py` (`ui-prefs` v4, name to the image client, search state in the model, setting once
per change, title source), golden images `cover-pick-epic`, `cover-pick-nomatch`, `text-sgdb-query`, `settings-sgdb-auto`
(and the shifted `settings*` rows). “Download all covers” with GOG/Epic games (`auto_settled`) — no separate host
test (the same `thumb_fetch` path as the fetcher threads); to be checked in S4.

**UNVERIFIED (no real API responses in this session):** the shape of the `/search/autocomplete` response (`data[].id`,
`data[].name`) and `/grids/game/<id>` (like `/grids/steam`), the ordering of search results, the meaning of `score`, the
`Retry-After` header on 429, SteamGridDB's actual rate limits.

### PS5 trials

| # | Trial | Expected |
|---|---|---|
| S1 | GOG game with a horizontal logo → Game details → Cover… (key saved) | A “GOG” card, then SteamGridDB grids and “SteamGridDB: covers for “…”.”; selecting a grid changes the tile in the grid, carousel and details; after a restart — it stays. |
| S2 | Epic game (badly cropped) → Cover… → select a grid → “Restore default cover” | As S1; restoring returns to the Epic cover. Without a key: the key message, only the Epic card. |
| S3 | Local game without a match (Manage… without a Steam AppID) → Cover… → “Search by another name…” → English name | Before: “SteamGridDB found no game…” or grids by the folder name; after: grids for the typed name, the name comes back when re-entering (until the application is closed). Local game with an AppID: list by AppID as before. |
| S4 | Settings → “SteamGridDB covers for GOG and Epic” → Yes; scroll the GOG/Epic library; “Download all covers”; restart; No | Covers of unambiguous titles change to portrait grids gradually (≈ 2 requests per game, ≥ 300 ms apart), the others stay; a game with a manual choice unchanged; after a restart no requests; “No” restores the platform covers. |
| S5 | UDP logs (`make capture`) during S1–S4 | Only `steam.result` 50–55 with numbers; no titles, queries, ids, `steamgriddb.com` addresses or the key (`grep -i steamgriddb` in the log = 0). |


### PS5 trials — build `23fa17e426c7` (2026-10-29)

| Trial | Result | Notes |
| --- | --- | --- |
| S1 (GOG, “Cover…”) | ✅ passed | User: covers from SteamGridDB show up and work (real API: search by title + `/grids/game`). |
| S4 (automatic GOG/Epic) | ✅ passed | Enabled (`steam.result 55 1`); 146 decisions: 111 exact matches → replaced (`52 0`), 11 ambiguous (`52 3`) and 24 without an exact name (`52 4`) stay with the platform cover; 112 images saved (`54 0`), 0 request errors (`53`). User: covers get replaced. |
| Fixes `14d66c40c5c0` | ✅ passed | Scrolling of the “Cover…” window with many artworks, selecting a custom GOG/Epic artwork (previously “Could not download the chosen cover — try another.”, `steam.result 39 1`) and no “Loading…” under the Options menu — confirmed by the user. |
