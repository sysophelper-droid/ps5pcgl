# Pochodzenie fixture `steam_manifest`

[English version](PROVENANCE.en.md)

Pliki testowe (wyłącznie dane testowe, nie kod) skopiowane bez zmian z
[SteamRE/SteamKit](https://github.com/SteamRE/SteamKit), katalog `SteamKit2/Tests/Files`,
commit `2049844fdf746420c9f31a9575d4b75c40a5d575` (2026-10-23). Licencja projektu SteamKit:
LGPL-2.1. Zawartość to publiczny manifest depotu 440 (Team Fortress 2), gid
`1118032470228587934`, używany przez SteamKit (`Tests/DepotManifestFacts.cs`) jako wektor
testowy. Klucz depotu 440 jest jawnie podany w tym samym pliku testów SteamKit.

| Plik | SHA-256 | Zawartość |
| --- | --- | --- |
| `depot_440_1118032470228587934.manifest` | `210a8929be38b50c37a0af9adaa536f5691dbf89de74f52ad0691975c5dd3240` | sekcje PAYLOAD/METADATA/SIGNATURE/END, nazwy zaszyfrowane |
| `depot_440_1118032470228587934_decrypted.manifest` | `b60334ace1c7c696039ca8299e43679621254971995e69efc0b837a1a3c8f338` | ten sam manifest z jawnymi nazwami (serializacja SteamKit) |
| `depot_440_1118032470228587934_v4.manifest` | `2ef384d588b95684517c3913e6a3a0f359f7ce123d33de66ef5994329501a5f8` | stary binarny format Steam3 v4 (musi być odrzucony) |

Pliki są „surowymi” sekcjami (bez warstwy ZIP z CDN); test `tests/test_steam_manifest.py`
sam opakowuje je w ZIP (deflate i stored) modułem `zipfile` Pythona.
Oczekiwane wartości (nazwy, rozmiary, CRC, fragmenty) pochodzą z `DepotManifestFacts.cs`.
