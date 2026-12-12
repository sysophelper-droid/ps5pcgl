# Large library and smoothness — task 30

[Polska wersja](../LARGE_LIBRARY.md)

Automated validation; no additional manual trials on the user's library.
Results and limits of the measurements.

## Index and interface work

The limit remains 20 000 applications. The catalogue stores one record per
application; at most eight visible rows reach the renderer. The new index
contains five orders (AppID, name in both directions, time in both directions),
the search mask and the index of the current filter. It takes at most 500 224 bytes;
the records together with the index take 6 980 224 bytes. The temporary sort buffer is
80 000 bytes for the maximum catalogue.

The network thread builds the orders before the catalogue is published, outside the UI lock.
Changing the page copies eight records without searching the names again,
sorting or allocating. Changing the sort uses a ready order and keeps
the AppID of the selected game. Changing the filter reuses the query mask.
Changing the query compiles the KMP pattern once, then scans the names in a stream
with the existing UTF-8 and Polish-letter handling. The mask and the result index do not
allocate memory. Ties and missing values keep the rules of task 25.

A refresh keeps the previous valid set and a separate working set.
Only full verification and a built index allow the data to be published.
Out of memory produces a separate message. The previous list and the saved copy remain
intact; on the first download an error does not pretend to be an empty library.
The format and isolation of the private cache from task 29 remain compatible.

## Memory and images

The shared atomic budget (until 2026-10-25 a fixed **64 MiB**; now chosen at startup from the title's free flexible memory,
64–512 MiB — [GAME_COVERS.md](GAME_COVERS.md) “Memory and speed”) covers the explicit allocations of the network client,
records and indices, the metadata cache, covers, the decoder and the linear
renderer buffer. The counter includes allocator headers, the temporary reservation and the working
buffer during a refresh. A rejected realloc keeps the previous block.
This limit is not a process RSS limit: it does not cover stacks, libraries, TLS,
cJSON, the small settings client or VideoOut system memory. Diagnostics
report graphics direct memory separately; we do not add it to the heap again.

The production cache still holds at most **12 images of 180 × 270**, i.e.
**2 332 800 bytes** of pixels. One worker downloads/decodes images one by one.
While a new image is being decoded, one extra result of 194 400
bytes and a response buffer limited to 1 MiB may exist. The decoder itself has a working limit of
**24 MiB**, counted at the same time against the shared budget. The source size
remains limited to 1200 × 1800; formats other than PNG/JPEG are rejected.
Revisions, account ownership and ignoring late images keep the existing
rules. An image is copied to the UI only when its revision changes.

Converting a frame to the VideoOut layout computes 512 column permutations once
per frame, instead of repeating bit operations for each of more than two million
pixels. A test compares the whole result with the independent previous mapping.

The service keeps the limit of 240 requests/min for bootstrap. Correctly authenticated
GET /licenses, /catalog, /playtime and /covers in API v1 have a separate shared
budget of 2048/min. One full catalogue is 625 pages of 32 entries. The change does not
increase the anonymous, pairing or sign-in start budget.

## Repeatable validation

- `python3 scripts/performance_host.py`: comparison of the code from archive 807e6fabfa89
  with the new index; three runs of 1000/10 000/20 000 entries.
- `python3 scripts/performance.py --run`: a standalone ELF via pldmgr,
  without the tile application, pads, VideoOut, files or account access. It uses
  the production index, renderer, navigation, swizzle and decoder. It requires
  a ready loader and addresses in the `--host` / `--ps5` parameters.
- Test `test_c_large_catalog_transport_paging_artwork_budget_and_memory_failure`
  in tests/test_qr.py: the full 20 000 records through production HTTPS/API,
  the production cover cache, delayed responses and memory budget exhaustion,
  under ASan/UBSan on the Mac. The test service does not contact Steam.
- `make test`, `npm --prefix service run check`, `npm --prefix service test`:
  functional regression, memory, sorting/search, cache and safeguards.

Thresholds adopted before acceptance: page p95 ≤1 ms, order change including finding
the selection p95 ≤33 ms, new query p95 ≤100 ms; navigation loop during
rendering and decoding p95 ≤50 ms / maximum ≤250 ms; off-screen
rendering p95 ≤33 ms / maximum ≤250 ms. Index building runs in the background, with a limit of
10 s. P95 is the upper bound of a histogram bucket, not an exact percentile.

A normal build does not enable the synthetic generator. The optional
`native_app.py build --performance-probe` is a developer tool.
Passive perf.* events contain only aggregate times, counters and bytes;
they do not record names, AppIDs, SteamIDs, search phrases or image contents.
We do not claim that the off-screen measurement measures the physical latency of the pad/TV
or the FPS of the tile application. The full MVP scenario remains task 31.
