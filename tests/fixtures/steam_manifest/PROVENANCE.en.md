# Provenance of the `steam_manifest` fixture

[Polska wersja](PROVENANCE.md)

Test files (test data only, not code) copied unchanged from
[SteamRE/SteamKit](https://github.com/SteamRE/SteamKit), directory `SteamKit2/Tests/Files`,
commit `2049844fdf746420c9f31a9575d4b75c40a5d575` (2026-10-23). SteamKit project license:
LGPL-2.1. The content is the public manifest of depot 440 (Team Fortress 2), gid
`1118032470228587934`, used by SteamKit (`Tests/DepotManifestFacts.cs`) as a test
vector. The key of depot 440 is given openly in the same SteamKit test file.

| File | SHA-256 | Content |
| --- | --- | --- |
| `depot_440_1118032470228587934.manifest` | `210a8929be38b50c37a0af9adaa536f5691dbf89de74f52ad0691975c5dd3240` | sections PAYLOAD/METADATA/SIGNATURE/END, encrypted names |
| `depot_440_1118032470228587934_decrypted.manifest` | `b60334ace1c7c696039ca8299e43679621254971995e69efc0b837a1a3c8f338` | the same manifest with plain-text names (SteamKit serialization) |
| `depot_440_1118032470228587934_v4.manifest` | `2ef384d588b95684517c3913e6a3a0f359f7ce123d33de66ef5994329501a5f8` | the old binary Steam3 v4 format (must be rejected) |

The files are “raw” sections (without the ZIP layer from the CDN); the test `tests/test_steam_manifest.py`
wraps them in ZIP itself (deflate and stored) with Python's `zipfile` module.
The expected values (names, sizes, CRC, chunks) come from `DepotManifestFacts.cs`.
