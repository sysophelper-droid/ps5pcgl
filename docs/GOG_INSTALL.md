# GOG — instalacja, aktualizacje, „Sprawdź pliki”

[English version](en/GOG_INSTALL.md)

Stan: etap 2 (2026-10-29), **zaimplementowane i przetestowane wyłącznie na hoście** (fałszywe serwery TLS). Konsola
i prawdziwe serwery GOG nietknięte. Projekt: `docs/research/GOG_DESIGN.md` §3. Odbiór na PS5: próby G5–G7 niżej.

## Przebieg

Gra GOG ma folder `games/gog-<n>` i używa tej samej kolejki, rekordu `install.rec`, nośników, weryfikacji, przenoszenia
i usuwania co Steam i Epic. Wątek pobierania (`download_manager.c`, `job_install_gog`):

1. **Produkt**: `GAME_ID(PROVIDER_GOG, n)` → id produktu z rejestru `gog-ids.bin` (`gog_registry_load(facts_dir)`,
   `gog_registry_product`). Brak wpisu (biblioteka niezsynchronizowana) = `Oczekiwanie` z „Brak połączenia z kontem GOG”
   (`depot.failed 4259`).
2. **Sesja**: kopia `GogToken` z `DownloadGogOps.session` (bez konta: oczekiwanie jak w Epic).
3. **Build** (`content-system.gog.com/products/{id}/os/windows/builds?generation=2`, Bearer): pierwszy publiczny
   (`branch == null`). Generacja 1 → komunikat „Brak wersji tej gry do pobrania przez GOG Galaxy (starszy format plików lub
   tylko instalator offline)” i `depot.failed 4252` (bez implementacji v1). Inna generacja → 4251. Brak buildów → 4253.
4. **Meta** (CDN, zlib albo JSON) → `gog_parse_meta`. `clientSecret` zostaje tylko w pamięci planu (`gog_plan_free` czyści).
5. **Posiadane produkty**: `embed.gog.com/user/data/games` (jedno żądanie przy każdej instalacji/aktualizacji/naprawie).
6. **Wybór depotów** (`gog_meta_select`): język z „Język gry” profilu (nazwa Steam → BCP-47, `gog_language_code`,
   np. `polish` → `pl-PL`), zapas `en-US`, potem pierwszy język buildu; 64 bit preferowane; depoty Galaxy (`isGogDepot`)
   zawsze; DLC tylko posiadane.
7. **Zależności** (`content-system.gog.com/dependencies/repository?generation=2` → manifest repozytorium): zależności z
   `meta.dependencies`, których `executable.path` nie zaczyna się od `__redist`, trafiają do folderu gry jako osobny pakiet
   `GOG_DEPENDENCY_PACKAGE` (`0x2fffffff`). `__redist` (vcredist, DirectX, .NET…) pomijamy (`depot.stage 4262` = liczba).
8. **Secure link** każdego produktu (`…/products/{id}/secure_link?_version=2&generation=2&path=/`, Bearer) i publiczny
   `open_link` magazynu zależności. DLC z 403/404 jest pomijane z notatką (`skipped`, `depot.failed 4258`); 401 tokenu konta
   = oczekiwanie na konto (`DL_ERR_OFFLINE`), nigdy „brak licencji”.
9. **Manifesty depotów** (`gog-cdn-fastly.gog.com`, zapas `cdn.gog.com`; `…/content-system/v2/meta/<galaxy_path>`, zależności
   `…/v2/dependencies/meta/…`) → `gog_install_model` → jeden `EpicManifest` (format `EPIC_MANIFEST_GOG`) na pakiet.
10. **Silnik** `epic_install_package` ze źródłem chunków GOG (`gog_cdn.c`), potem `DepotDirectory` (puste foldery),
    rekord, `gog-game.bin` (`gog_install_info_build`, docs/GOG_LAUNCH.md) i stan `Zainstalowano`.

## Uogólnienie silnika Epic (GOG_DESIGN §3.6)

| Element | Zmiana | Epic |
| --- | --- | --- |
| `EpicPackageSpec.source` (`EpicChunkSource`) | adres chunka na lustrze, dekodowanie, odnowienie na 401/403 (≤ `EPIC_INSTALL_RENEWALS` = 3 na chunk; źródło: ≤ `GOG_SOURCE_RENEWALS` = 3 nowe linki na przebieg; drugi wątek w ciągu 3 s korzysta z już odnowionego) | `source == NULL`: ścieżka Epic bez zmian |
| Skrót pliku | `file_check`: SHA-1 (Epic), MD5 pliku (`EPIC_FILE_HASH_MD5`) albo MD5 każdej części wobec MD5 okna chunka (`EPIC_FILE_HASH_PARTS`, pliki wieloczęściowe bez `md5`); bity liczone tylko dla formatu GOG | bez zmian |
| Nazwy w `.ps5steam` | pakiet z dostawcą GOG: `gog-manifest-`, `gog-journal-`, `gog-stage-`, `gog-direct-<pkg>`; `commit-<pkg>` wspólne | `epic-…` bez zmian |
| Zapisany manifest | `STORED_VERSION_GOG` = 2 tylko dla formatu GOG (okna do 24 MiB); Epic nadal pisze wersję 1 bajt w bajt (starsza aplikacja czyta), odczyt przyjmuje obie | bez zmian |
| Bufory | GOG: bufor skompresowany = dokładny `compressedSize` największego chunka planu, okno = największe okno; liczba wątków z budżetu (`buffer_budget / (comp + window)`) | bez zmian |
| Teksty | `epic_install_error_text_for(code, PROVIDER_GOG)` | bez zmian |

Model GOG w `EpicManifest`: chunk = jeden `compressedMd5` (GUID), `file_size` = `compressedSize`, `window_size` = `size`,
`sha[0..15]` = MD5 okna (`has_sha` 2), `group` = gniazdo produktu w źródle (gra, DLC). Plik: część = cały chunk.
Plik wieloczęściowy bez `md5`: `sha` = MD5 listy MD5 części + `PRTS` (różne listy = różne pliki dla planu aktualizacji).
Ta sama nazwa w kilku depotach (bez względu na wielkość liter, jak gogdl): wygrywa późniejszy depot. Chunk dzielony przez
pliki/depoty pobieramy raz. `body_sha[0..15]` = MD5 identyfikatorów wybranych manifestów; `manifest_gid` w rekordzie =
pierwsze 8 bajtów, `build_id` = CRC-32 tekstu `buildId`.

## Chunk GOG

`gog_chunk_decode`: MD5 bajtów z sieci = `compressedMd5` → zlib (tinfl, cały strumień, dokładny rozmiar) → MD5 okna =
`md5`. Inaczej: następne lustro. Adres: `parameters.path += "/" + galaxy_path(compressedMd5)`, potem podstawienie
`{klucz}` w `url_format` (np. `{base_url}/token=…{path}`); lustra wg `priority` malejąco. Wariant `url` (open_link) =
`url + "/" + galaxy_path`. Adresy i tokeny w nich to sekrety: czyszczone, nigdy w logach.

## Aktualizacje, „Sprawdź pliki”, usuwanie, przenoszenie

- **Sprawdzanie aktualizacji** (`check_gog`): builds + meta + posiadane + wybór (bez manifestów); inny skrót wybranych
  manifestów (nowy build, inny język, nowe/utracone DLC) = `DL_UPDATE_AVAILABLE`.
- **Aktualizacja**: nowy plan wobec zapisanego manifestu — niezmienione pliki zostają, zmienione pobieramy w całości (bez
  łatek xdelta3), usunięte znikają; pakiet zależności, który odpadł, jest usuwany.
- **„Sprawdź pliki”**: `job_verify_epic` (wspólny) czyta `gog-manifest-*.bin` i sprawdza MD5/części bez sieci. Uszkodzenie →
  naprawa przez `gog_repair` (konto potrzebne: bez niego oczekiwanie), pobierane są tylko chunki uszkodzonych plików.
- **Usuwanie i przenoszenie**: wspólne (`install_store`), bez kodu GOG.

## Diagnostyka (tylko kody i liczby)

| Zdarzenie | Kod | Wartość |
| --- | --- | --- |
| `depot.failed` | 4250 silnik (`EPIC_INSTALL_E_*`), 4251 generacja, 4252 tylko v1, 4253 builds (status), 4254 meta (status), 4255 manifest/zależności (status albo −kod parsera), 4256 secure link (status), 4257 ostatni błąd chunka (HTTP albo −`EPIC_CHUNK_E_*`), 4258 DLC pominięte (status), 4259 brak produktu w rejestrze | |
| `depot.stage` | 4260 wybrane depoty, 4261 zadanie startowe znalezione (0/1), 4262 pominięte `__redist`, 4263 zależności w folderze gry, 4264 odnowienia secure linku | liczby |

## Testy hosta

`tests/test_gog_install.py` (7 testów, harness `download_manager_harness.c`: `gogon`, `gogready`, `gogreg`, `goginfo`):
pełna instalacja (dwa lustra, awaria lustra, chunk dzielony, plik wieloczęściowy bez md5, DLC, DOSBox, `__redist`
pominięte, `DepotDirectory`, `gog-game.bin`), odnowienie wygasłego linku, odrzucone DLC, 401 → oczekiwanie, generacja 1
→ błąd, brak konta/wpisu rejestru, sprawdzenie aktualizacji + aktualizacja różnicowa + „Sprawdź pliki” z naprawą,
odinstalowanie. Regresja Epic: `tests.test_epic_install` (asercje bez zmian), `tests.test_download_manager`.
`tests/test_gog_launch.py`: model (scalanie depotów) i pliki `.info`.

## UNVERIFIED / poza zakresem

- Semantyka `priority` luster i czas życia secure linku (próba G5).
- Rozmiar przed instalacją (`download_query_size`) dla GOG nie jest zrobiony: UI pokazuje „Rozmiar nieznany”, jak Epic.
- Build v1, small files container, łatki xdelta3, gałęzie (`branch`) — nie zrobione.
- Duże manifesty: wszystkie depoty pakietu są parsowane (cJSON w budżecie) przed scaleniem; brak parsera strumieniowego.
- Przenoszenie gry GOG między nośnikami nie ma osobnego testu (kod wspólny).
- Sprawdzanie aktualizacji odpytuje repozytorium zależności przy każdej grze z zależnościami.

## Próby PS5

| Próba | Kroki | Kryterium |
| --- | --- | --- |
| **G5** Instalacja małej gry v2 | Zainstaluj → obserwuj postęp → „Sprawdź pliki” | stan Zainstalowano; „Sprawdź pliki” = 0 błędów; w logach tylko kody `depot.*` 4250–4264 |
| **G6** Gra z DOSBox/ScummVM | Zainstaluj klasyk GOG | pliki zależności w folderze gry (`DOSBOX/…`), `__redist` nieobecne |
| **G7** Naprawa | usuń jeden plik gry przez FTP → „Sprawdź pliki” | stan uszkodzona → naprawa pobiera tylko ten plik (bajty pobrania ≈ rozmiar pliku) |
