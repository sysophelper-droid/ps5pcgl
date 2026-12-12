# Native Steam feasibility — task 32

[Polska wersja](../NATIVE_STEAM_FEASIBILITY.md)

2026-10-24: positive minimal hardware result. The native C probe a2d88802ba06
ran on PS5 13.60 / Relapse through pldmgr 0.6.3. The Mac Steam service remained
stopped; the Mac received aggregate UDP diagnostics only.

The probe resolved the public Steam directory, validated public TLS certificate
chains, upgraded to a Steam CM WebSocket, sent ClientHello (65580), encoded
protobuf headers and a non-authenticated service job, then successfully called
Authentication.BeginAuthSessionViaQR#1 for platform SteamClient. Steam result 1;
response was validated and its challenge accepted by our local QR generator.
The request ID, challenge and any account data were never logged or exported.
No user scanned the experimental challenge. This does not prove authenticated
session or library access; those remain tasks 33–38.

Eight complete diagnostic events, no sequence gaps, exit 0; managed buffers
released to zero. Full source manifest is saved beside the capture in
logs/task32-native/. The corresponding host C probe also returned Steam result
1. Four unit tests cover protobuf bounds, uint64 fields, duplicate/truncated
fields, a bounded writer, gzip checksums, truncation and expansion limits.

Existing local-only TLS needed SNI, RSA signatures/public chain support and
extended-master-secret support. The same pinned Mbed TLS 3.6.7 is extended;
certificate validation stays required. Mozilla public roots are pinned from
Node 22.23.2. One unsupported root is skipped by Mbed TLS; supported chains
are still validated against their loaded trust anchors. WebSocket client masks,
upgrade accept hash and protocol frame limits are checked. Further controlled
transport tests accompany implementation of the authenticated session.

Dependencies: Mbed TLS (Apache-2.0 OR GPL-2.0-or-later), miniz tinfl 3.1.0 (MIT),
Mozilla certificate data (MPL-2.0). Protocol behavior is referenced from the
already pinned MIT steam-user 5.3.0 and steam-session 1.9.4 packages, with
schema hashes in steam-protocol.lock.json; Node is not used by the native client.
miniz is used only for bounded CM multi-message decompression. Upstream files
and licenses are preserved. No official Sony SDK or Steam binary is embedded.

Decision: implement the native backend behind the existing frontend and catalog
adapter. Required work: QR approval, authenticated CM and heartbeat/reconnect,
own license filtering, PICS package/application metadata, own playtime, CDN
artwork, cancellation, session cleanup and an acceptance with no relay running.
The initial probe selected the explicitly allowed RAM-only credential policy;
plaintext refresh tokens must never be written. On 2026-10-24 the user superseded
that fallback by choosing automatic encrypted resume with a local private key,
accepting privileged-payload access to both key and ciphertext. The implementation
and pending hardware acceptance are tracked in
[NATIVE_STEAM_IMPLEMENTATION.md](NATIVE_STEAM_IMPLEMENTATION.md).

Sources: [steam-session](https://github.com/DoctorMcKay/node-steam-session),
[steam-user](https://github.com/DoctorMcKay/node-steam-user),
[miniz](https://github.com/richgel999/miniz/tree/3.1.0),
[Node certificate distribution](https://github.com/nodejs/node/blob/v22.23.2/src/node_root_certs.h).
