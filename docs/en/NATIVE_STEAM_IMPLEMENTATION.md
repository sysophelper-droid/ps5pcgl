# Native Steam backend — section D

[Polska wersja](../NATIVE_STEAM_IMPLEMENTATION.md)

Status: **section D, tasks32–38 accepted**, build **6a349431b634**. The PS5
runs authentication, private catalog, time, artwork and encrypted session resume
without the Mac relay. The user confirmed the two previously missing covers,
faster refresh, correct details and own prior logout/relogin testing. The final
verification report distinguishes captured telemetry, automated tests and user
observations: verification. Historical attempts
below remain recorded, including failures and partial captures.

## Architecture

The normal interactive build selects `PS5PCGL_BACKEND_NATIVE=1`. The existing
`NetworkClient` adapter, library index, navigation, search, sorting, details and
image cache remain the UI boundary. Network work belongs to its worker threads.
The previous Mac service implementation remains available in host regression
fixtures compiled without that flag; it is not contacted by the native worker.

The native implementation uses verified public TLS, Steam's WebSocket CM
transport and bounded protobuf messages. `steam_native.c` owns QR authentication,
CM identity, heartbeats, reconnects and credentials. `steam_catalog.c` obtains
own active licenses, package contents, app access tokens and PICS app metadata,
then calls `Player.ClientGetLastPlayedTimes#1`. `steam_vdf.c` parses text app info
and binary package info without allocating a full metadata tree.

Catalog results are staged until all requested IDs are accounted for. Duplicate,
unexpected, missing or malformed responses and changed licenses reject the
transaction. Metadata failure preserves the previous verified snapshot. Playtime
is optional: failures clear all staged minutes and report unavailable time;
explicit zero minutes remains distinct from an absent value. The adapter builds
the index off the UI thread, saves metadata and publishes only the current
request generation. Cancelling a partially consumed transport closes it before
reconnect; it is never reused as a valid WebSocket stream.

Artwork requests use only an authenticated account's verified app map, a fixed
public Steam CDN and validated asset paths. No token goes to the CDN. Metadata
cache does not contain PICS artwork paths: restored records may use the canonical
`library_600x900.jpg` until fresh synchronization supplies custom asset paths.
An absent/unavailable image retains the existing placeholder behavior.

Bounds: 20,000 apps/licenses, 8 MiB per CM message/expanded Multi, four nested
Multi envelopes, 2 MiB per PICS text/binary buffer, 64 products per batch and 64
app tokens per request. Existing 64 MiB managed-buffer and artwork limits remain
in force; Mbed TLS internal allocations are not included in that managed count.

## Session policy

The earlier build 3b9373ce3423 kept credentials in RAM and consequently
required another QR after process exit. The user explicitly chose automatic
resume for the next build and accepted a software key in the same private PS5
application directory as the encrypted record. This is **not a hardware-backed
keystore**: a privileged jailbreak payload may read both files. No PIN is required.
The app does not read the Mac Keychain or migrate the old relay pairing key.

The native client uses a random installation key and AES-256-GCM, a new
random nonce for each write, authenticated versioned headers, atomic replacement,
fsync and readback. Key and ciphertext are separate 0600 files under the private
0700 application directory. Secrets and temporary crypto buffers are wiped.
No plaintext credential fallback is written. A save failure keeps an active
session in RAM and visibly reports that another QR will be needed after restart.

On restart, decrypted claims must be valid for an individual Steam client;
Steam must then authenticate the expected account before its identity or cached
library is exposed. A different CM identity or terminal authentication rejection
removes the local credential. Network failures retain it for bounded reconnect.
Three bounded retries stop automatic reconnect. Daily renewal accepts a replacement
only for the same owner, and persists it atomically after validation.

Logout sends ClientLogOff when possible and wipes private RAM even without a
network. A durable `steam-logout.pending` marker fences restoration while token,
installation key, metadata and thumbnail files are removed. Startup completes
interrupted cleanup before authenticating anything. The marker is removed only
after successful cleanup; failures remain retryable. No remote revocation of the
Steam device family or sign-out of other devices is claimed.

Operational diagnostics contain fixed states, error numbers and aggregate
counts only. QR URLs, request IDs, tokens, SteamIDs and account titles never
enter them. SteamIDs are displayed locally in the account UI as before.

## Accepted evidence by task

| Task | Evidence now | Still required |
| --- | --- | --- |
| 32 | Native PS5 public TLS/WebSocket/CM QR creation, build a2d88802ba06; feasibility report | Complete |
| 33 | Real anonymous native QR creation on PS5 and host; QR state-machine tests | Complete: official Steam Guard approval and expected CM identity, build 0a63e0c4ad47; library failure tracked separately |
| 34 | User confirmed brief PS5 network recovery without QR and complete refresh; real production C host forced CM reconnect and terminal rejection | Complete. The PS5 interruption did not itself show a new CM logon; host evidence is identified separately |
| 35 | PS5 build 3b9373ce3423: 337 apps / 84 packages and committed metadata; user confirmed names and 51 games / 337 apps. Host C types match the accepted prototype | Complete; session acceptance tracked separately in 34 |
| 36 | PS5 mapped-buffer fix:41 new covers, no decoder/allocation failures; user confirms Dota2/DiRT and faster refresh/details | Complete; no precise final refresh timing claimed |
| 37 | PS5 resume without QR, user confirms own logout/relogin test; automatic cleanup/rotation tests and log privacy audit | Complete; no new full logout trace claimed |
| 38 | Standalone path accepted with relay absent;326 Python/C and81 Node regressions | Complete |

Repeatable local checks:

```sh
python3 -m unittest tests.test_steam_wire tests.test_steam_catalog tests.test_steam_session tests.test_native_adapter tests.test_steam_transport -v
python3 scripts/native_app.py build --log-host $LOG_HOST
```

Test TLS trust injection is compiled only with `STEAM_TRANSPORT_TEST`; production
uses the pinned Mozilla bundle. The build verifies miniz source hashes and that
the embedded CA header exactly matches its pinned public PEM. Protocol references
are recorded in `steam-protocol.lock.json`.

Evidence: `logs/section-d-native-unit.txt`, `logs/section-d-transport-test.txt`,
`logs/section-d-public-endpoints.json`, `logs/section-d-native-build.txt` and the
section-D checkpoint. Synthetic tests exercise the actual production parsers and
state machines against a controlled boundary; they are not evidence of real
owned-game compatibility. Games, Wine/Proton and downloads are outside section D.

## First real account run, 2026-10-24

Build 0a63e0c4ad47 reached authenticated CM state after official Steam Guard
approval. The next library operation failed with a protocol error and closed
its transport; reconnect then failed. Exit was clean. A successful capture
summary describes log delivery and exit, **not** library acceptance.

The CM decoder incorrectly required every body to be protobuf. Steam's protocol
uses an independent header encoding and can deliver legacy binary notifications
inside a protobuf header or a Multi envelope. The correction validates headers,
skips irrelevant binary notifications, and retains strict parsing for required
messages. A compressed mixed-envelope test reproduces this case. The refresh-
token logon flag now matches the pinned client reference; that server-side flag
does not write any local credential. Later PS5 runs authenticated and recovered
the CM connection but stopped while parsing package data. The first run alone
does not establish the exact failing transport packet.

## PICS package correction and real-account host preflight

Builds 4d660f184c30 and 28c87c91e5b8 still failed to read the library. The latter
reported the bounded package-parser stage 16/code 5. Its capture received a clean
exit but missed initial packets, so it is not evidence of complete log delivery.

PICS package data begins with a four-byte little-endian version marker before
BinaryKV. Our synthetic package fixture omitted that marker. The production
parser now consumes version 1 and rejects unknown/truncated versions.
[SteamKit's package callback](https://github.com/SteamRE/SteamKit/blob/master/SteamKit2/SteamKit2/Steam/Handlers/SteamApps/Callbacks.cs)
explicitly reads the leading uint32 before parsing BinaryKV. Differential tests
compare 100 versioned fixtures with the independently installed Node parser.
Multipart tests also cover a response that omits `response_pending`; completion
requires every requested product rather than that flag alone.

`scripts/native_account_preflight.py` compiles the actual production C modules
with AddressSanitizer/UndefinedBehaviorSanitizer and uses the existing Mac
Keychain credential over a private stdin pipe. It reads via the hash-verified
vault helper with Keychain UI disabled. Credentials remain on the Mac in RAM;
the script neither starts the relay nor writes/transfers a credential to PS5.
Its output contains fixed aggregate fields only.

Before the correction, the real-account host test reproduced stage 16/code 5.
After it, the test read 337 apps from 84 packages, with types
51 games / 100 DLC / 175 tools / 6 demos / 3 other / 2 unknown, 14 available
times and 323 missing times. Two of three sampled covers decoded; an unavailable
cover is allowed to retain the placeholder. The extended run closed its real
CM transport, reconnected automatically without QR, obtained an identical second
catalog and verified RAM/session/artwork removal on logout. Sanitizers were
clean and managed allocation accounting returned to zero.

A separate host run sent one altered signature for the same account to Steam.
Steam returned authentication result 121; production C classified it as terminal,
cleared the credential/identity and did not reconnect. The stored Keychain
credential was read only and was not replaced. See
`logs/section-d-host-account-rejection.json`. Expiry result 27 is additionally
covered by the native state-machine tests; this real rejection is not presented
as evidence of a token naturally expiring on PS5.

Evidence: `logs/section-d-host-account-before-kv-fix.json`,
`logs/section-d-host-account-after-kv-fix.json`,
`logs/section-d-host-account-lifecycle.json`, and
`logs/section-d-pics-format-{red,green}.txt`. These were host results preceding the successful PS5 library run; they alone do not
close hardware acceptance criteria. They establish a real-protocol gate before the
next console trial, rather than relying on another fixture-only build.

The subsequent PS5 trial of build 3b9373ce3423 completed the same catalog stages,
committed 337 records from 84 packages and decoded public CDN covers. The user
confirmed the library count, names, time and matching artwork. These newer
hardware results accept 35; task 36 was subsequently reopened after artwork
and refresh feedback. Restart/logout and the final path remain separately tracked. Capture and aggregate evidence:
`logs/section-d-pics-fixed/session-20261024T173705Z-aac81f41.jsonl` and
`logs/section-d-ps5-library-evidence.json`.

Console deployment retains at most two PS5Steam payload entries, sharing a
single limit across installers, updates and probes. Recovery copies remain on
the Mac. See [deployment policy](DEPLOYMENT.md).

## Local persistence, artwork and refresh corrections, 2026-10-24

The shipped native build refresh took 15.31–15.36 seconds on PS5; app metadata
alone took 12.30 seconds in sequential batches of eight. The updated bounded
batch size of 64 reduced the real production C host measurement from
16.30–16.51 seconds to 4.24–4.30 seconds, with identical catalog, types and time.
This is a host comparison, not a promised PS5 timing. A 65-product multipart
boundary test covers both full and partial batches.

Native artwork now retains **64 decoded thumbnails in RAM** (no success TTL)
and **256 owner-bound thumbnails on disk**, with a 30-day disk freshness limit.
Only fixed 180×270 pixels are cached; the disk bound is about 47.5 MiB plus the
index. Version, owner, AppID, dimensions and SHA-256 must match before loading.
Atomic image/index replacement makes an interrupted save a miss rather than a
wrong image. Logout clears both files and crash temporaries. A worker rechecks
authorization under the disk-cache lock to prevent a late download recreating
cache after logout. The unchanged legacy relay fixture still uses 12 RAM slots.

The first candidate used three-second transient and five-minute HTTP404 negative
cache periods. User feedback superseded that policy: e58f71bc337e immediately
retries any missing image on selection reentry, including HTTP404 and decode
errors. Keeping the same row selected does not run an automatic retry loop. CDN requests explicitly accept JPEG/PNG.
A production-worker test fills all 64 RAM entries, recreates the worker with the
CDN offline, restores all 64 from disk without HTTP, retries a transient failure
and checks logout cleanup under ASan/UBSan.

For the user-reported Euro Truck Simulator 2 case, an authenticated production C
host audit fetched and decoded the owned game's public artwork **18/18 times**,
including two complete catalog refreshes, with identical image bytes and no
sanitizer errors. Intermittent failure was not reproduced on the host; this does
not establish its original PS5 cause. The persistent cache avoids depending on a
new download whenever a previously viewed thumbnail leaves the smaller RAM cache.
Only aggregate audit results are retained, without titles, IDs, URLs or body hashes.
Artwork diagnostics distinguish authorization (21), allocation (22), fetch (23)
and decode (24) failures using fixed stage/error codes. Stage 20 reports disk
cache hit/miss only; no asset paths or account identifiers enter diagnostics.

Evidence: `logs/section-d-host-catalog-performance-{before,after}.json`,
`logs/section-d-host-ets2-cover-audit.json`,
`logs/section-d-cover-disk-tests.txt`,
`logs/section-d-session-store-final.txt`,
`logs/section-d-native-worker-persistence-final.txt`, and
`logs/section-d-production-persistent-adapter-render.txt`.

Final pre-deployment gate: **321 Python/C regression tests passed**. The only
later production change adds fixed artwork diagnostic stage codes; **23 focused
adapter/diagnostic tests** and a separate worker assertion test passed afterward.
The earlier five core/store modules passed Clang static analysis without diagnostics;
the later mapped allocator also has no analyzer warnings. The expanded decoder
analysis reports two existing dead stores inside the pinned stb implementation.
The signed native package retained the pinned shim hash and matches its archived
source/package manifest. Update payload e0aae7179e7e completed all four verified
package files with complete logs and exit 0. Exactly two own payload entries
remain. Evidence: `logs/session-20261024T183305Z-fb36c203.summary.json` and
`dist/candidates/e4cc6033a8ad/candidate-status.json`. These verify deployment,
not the pending console restart/artwork acceptance.

## Historical checkpoint: encrypted restart accepted, artwork open

The user confirmed that account and private library returned without QR after
closing e4cc6033a8ad. The second capture shows authenticated state 3 without a QR
state, metadata loaded337,11disk thumbnail hits,zero new successful decodes and
23decode failures. Both processes exited0 and released managed buffers to zero.
The capture's `application_error` outcome comes from optional artwork failures
being emitted at ERROR severity; the underlying image failures are real and
remain open. Original captures are preserved. Candidate e58f71bc337e reports
optional failures using bounded informational codes instead and adds decoder
classification without tokens, paths or image hashes. Stage25=reason,
26=JPEG/PNG/unknown,27=23-bit FNV identifier of a fixed stb error string.

Candidate e58f71bc337e also implements the user's requested immediate retry when
returning to a missing image. The30-test focused gate covers native64RAM/disk
restart, immediate recovery after transport/404/decode failure, no hover loop,
baseline/progressive JPEG corruption recovery and explicit memory failure.
An independent production C host decoder accepts the canonical public artwork of
ETS2,DiRT Rally and Dota2; all three are300×450baseline JPEG. This does not prove
native PS5 decoding. Encrypted logout and final standalone acceptance remain open.
Evidence: `logs/section-d-encrypted-restart-evidence.json`,
`logs/section-d-encrypted-log-privacy-audit.json`,
`logs/section-d-public-canonical-C-decoder.json`,
`logs/section-d-cover-reentry-final-gate.txt` and
`logs/session-20261024T184849Z-5411a053.summary.json`.

## Historical investigation: decoder allocation failure and mapped candidate

Build e58f71bc337e identified the console failure precisely: JPEG input,
`COVER_IMAGE_MEMORY`,fixed stb message `outofmem` (identifier 5629503),with tracked
managed peak 13,697,323 bytes. The process's libc/TLS/runtime heap is distinct
from the64 MiB managed budget; the exact native heap capacity was not measured. (2026-10-25: the budget is now chosen at
start-up from `sceKernelAvailableFlexibleMemorySize`, 64–512 MiB, logged as `ui.renderer` 20/21/22 — see
docs/research/CODEBASE_MAP.md section 5.)
The53 observed failures explain why decoded disk thumbnails worked while new
JPEGs did not. Capture expired before exit,so it is partial and is not evidence
of complete shutdown. See `logs/section-d-native-image-OOM-evidence.json`.

Candidate 6a349431b634 routes buffers of at least64 KiB to private anonymous
read/write `mmap` mappings. It includes16 KiB page rounding in the same64 MiB
budget, uses no executable pages,and unmaps on free. Small allocations retain
libc behavior. A mapping failure falls back to the prior heap path and is counted;
it cannot silently masquerade as a successful mapped backend. Reallocation
preserves the old buffer if a bounded replacement fails. Copying a growing
mapping temporarily needs space for both mappings; rejection preserves data.
The pinned libc shim is unchanged. The SDK exports `mmap`/`munmap` from libkernel,
and the native executable's imports match that module.

A deterministic constrained-heap integration test reproduces the failure class:
with a simulated16 MiB heap and4 MiB runtime reservation,the heap path decodes
15/64 progressive 300×450 JPEG thumbnails;the mapped path decodes 64/64 with zero
memory failures. Both release all managed buffers. The simulated cap is a test
condition,not a measurement of the PS5 heap. Tests also check page accounting,
alignment,realloc data retention,64 MiB rejection,explicit mapping fallback and
native worker/disk cache lifetimes under ASan/UBSan. Console acceptance of the
new backend remains pending. Fixed diagnostic stages28/29 count heap/mapping
failures;30/31 report current/peak mapped KiB.

Evidence: `logs/section-d-mapped-memory-final.txt`,
`logs/section-d-mapped-native-adapter-gate.txt`,
`logs/section-d-mapped-import-audit.json`,
`logs/section-d-mapped-native-build.txt` and the full regression log
`logs/section-d-regression-mapped-final.txt`: **326 tests passed**.
The mapped candidate is deployed with matching archive hashes; its four-file
update completed with exit0 and complete diagnostics. Exactly two own payloads
remain. Runtime mapping/decode acceptance is pending. Update receipt:
`logs/session-20261024T190805Z-fbd89324.summary.json`.

## Final acceptance, 2026-10-24

Build6a349431b634 is accepted. Its complete capture has699 events, no missing
sequences, exit0, no ERROR events and zero managed bytes after cleanup. It
records41 successful new artwork jobs,6 disk hits and no decoder, heap or
mapping failures. Twelve HTTP404/410 artwork misses remain legitimate unavailable
images; this is not a claim that every Steam app has upstream artwork. Mapped
peak is18,960 KiB; managed peak is19,501,182 bytes, not total process RSS.

The user confirmed matching Dota2/DiRT covers, full51/337 catalog and time,
faster refresh and correct details. Precise final PS5 refresh milliseconds were
not captured. The user confirmed prior own logout/relogin testing and session
persistence across launches; no additional repeated console test was required.
Production worker/session-store tests cover credential/key/cache cleanup, durable
logout, rotation and rejection. The later mid-run capture is partial and is not
evidence of a fresh logout/startup. The local key policy remains the explicitly
accepted software-only protection. SeeNATIVE_STEAM_VERIFICATION.md.
