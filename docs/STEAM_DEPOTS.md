# Depoty Steam: appinfo, klucze, manifesty (zadanie 41, WP-B)

[English version](en/STEAM_DEPOTS.md)

Stan: 2026-10-25, pakiet WP-B fali 1 (DESIGN_E_G.md §3).
Źródło faktów protokołu: STEAM_DEPOT_PROTOCOL.md
(SteamKit `2049844f`, DepotDownloader `6396afe2`, SteamDatabase/Protobufs `6c35e1ad`).
Kod jest własny (bez kopiowania z SteamKit/DepotDownloader/playden); fixture testowe SteamKit —
patrz [tests/fixtures/steam_manifest/PROVENANCE.md](../tests/fixtures/steam_manifest/PROVENANCE.md).

## 1. Co robi moduł

1. Pobiera **appinfo jednej posiadanej aplikacji** (PICS 8905 → 8903 z biletem dostępu) i zamienia
   tekstowe KeyValues na `SteamAppInstallInfo` (depoty, opcje uruchomienia, reguły Cloud).
2. **Wybiera depoty Windows** do instalacji (język, architektura, DLC, wykluczenia).
3. Sprawdza **własność depotu** w pakietach licencji (`depotids`) i — autorytatywnie — przez
   **klucz depotu** (EMsg 5438/5439; bez licencji Steam odmawia, na prawdziwym koncie EResult 15).
4. Pobiera **kod żądania manifestu** i **listę serwerów CDN** (usługi `ContentServerDirectory.*#1`).
5. Pobiera **bilet własności aplikacji** (EMsg 857/858) dla warstwy Steamworks/SteamStub (WP-E/WP-G).
6. **Parsuje manifest depotu** z CDN (ZIP → sekcje → protobuf), odszyfrowuje nazwy plików, waliduje
   ścieżki i fragmenty, buduje zwarty model `SteamManifest`.

Sam transfer HTTP manifestu i fragmentów należy do klienta CDN (WP-C, `steam_cdn.h`); kolejka i
zapis — do WP-D/WP-A.

## 2. Pliki i API

| Plik | Zmiana |
| --- | --- |
| `src/steam_depot.c` (nowy) | całe API z `steam_depot.h` |
| `src/steam_manifest.c` (nowy) | całe API z `steam_manifest.h` |
| `src/steam_vdf.{c,h}` | `steam_kv_package_ids` (appids + **depotids**), `steam_vdf_walk` (ogólny przegląd tekstowych KeyValues), `steam_vdf_key` (porównanie bez wielkości liter), eksport `steam_vdf_clean_name`; `steam_kv_package` i `steam_vdf_app` bez zmiany zachowania |
| `src/steam_catalog.c` | eksport pomocników PICS: `steam_native_keepalive`, `steam_native_ready`, `steam_native_wait_licenses`, `steam_pics_access_tokens`, `steam_pics_product`; katalog używa tylko `steam_native_keepalive` (identyczne zachowanie) |
| `src/steam_native_internal.h` | pola `cell_id`, zbiór posiadanych depotów (`owned_depots`, licznik, generacja, gotowość), deklaracje pomocników PICS |
| `src/steam_native.c` | `cell_id` (pole 7 `CMsgClientLogonResponse`, błędne/brak → 0), zwolnienie zbioru depotów w `steam_native_disconnect` |
| `src/steam_cm.c` | mapa oczekiwanych odpowiedzi: 5438→5439, 857→858, 5526→5527 (bilet szyfrowany — na przyszłość dla WP-G); flaga `steam_cm_broken` (nieudane wysłanie/odebranie) |

### 2.1 `steam_depot.h`

Wszystkie funkcje sesyjne działają **wyłącznie na wątku właściciela `SteamNative`** (wątek „network”)
i wymagają stanu 3 (`steam_native_ready`). Konwencja:

| Wynik | Znaczenie |
| --- | --- |
| `0` | sukces |
| `STEAM_IO_PROTOCOL` + `*eresult != 1` | odmowa Steam (np. 15 = AccessDenied — brak licencji); strumień CM nadaje się do dalszej pracy |
| `STEAM_IO_PROTOCOL` + `*eresult == 1` | Steam odpowiedział OK, ale treść jest błędna (np. klucz ≠ 32 B, kod 0, appinfo nieparsowalne) |
| `STEAM_IO_PROTOCOL` + `*eresult == 0` | brak odpowiedzi do oceny (zła ramka, sesja nieuwierzytelniona) |
| `STEAM_IO_NOT_FOUND` | Steam nie zna aplikacji (`unknown_appids`) / brak użytecznych serwerów CDN |
| `STEAM_IO_TIMEOUT/CANCELLED/ERROR` | błąd transportu — moduł sam wywołuje `steam_native_interrupt` (strumień CM mógł zostać przerwany w połowie ramki); sesja przechodzi w stan 7 i odnawia się automatycznie |
| `STEAM_IO_LIMIT` | brak pamięci; sesja zostaje (ponowne połączenie nic by nie dało), chyba że zawiodło samo odbieranie ramki |

**Kiedy sesja jest przerywana (poprawka weryfikatora).** O tym rozstrzyga flaga `steam_cm_broken`
z `steam_cm.c` (deklaracja w `steam_native_internal.h`), a nie sam kod błędu: błędy ramkowania
WebSocket to też `STEAM_IO_PROTOCOL`, a po nich strumień CM jest niezdatny do użycia. Flagę ustawia
każde nieudane wysłanie lub odebranie wiadomości; odrzucenie kompletnej ramki (zły EMsg odpowiedzi,
błędna treść, walidacja w tym module) jej nie ustawia. `steam_native_interrupt` jest wołane tylko w
stanie 3 — jeżeli powiadomienie (np. 757 wylogowanie, stan 8) zmieniło już stan sesji w trakcie
żądania, przejście należy do `steam_native_poll` i nie jest nadpisywane stanem 7.

| Funkcja | Szczegóły |
| --- | --- |
| `steam_native_app_info` | 8905 (bilet aplikacji; odmowa → `PROTOCOL`, eresult 15) → 8903 (aplikacja z biletem; `missing_token` → eresult 15; nieznana → `NOT_FOUND`). Tekst ≤ 4 MiB, kopiowany do pamięci zarządzanej, parsowany, zwalniany. `change_number` z koperty PICS. |
| `steam_native_app_info_text` | jak wyżej, zwraca surowy tekst (`memory_free`) — np. dla `rootoverrides` w WP-G (przez `steam_vdf_walk`). |
| `steam_native_owns_depot` | 1/0/<0. Zbiór = suma `depotids` ze wszystkich pakietów licencji (8903 dla pakietów z ich biletami, partie po 64). Pamięć podręczna ważna dla jednej generacji licencji (EMsg 780) i jednego połączenia CM. Zmiana licencji w trakcie skanu → `PROTOCOL` (ponów). Pakiet nieznany/bez biletu niczego nie przyznaje. To **filtr wstępny** — rozstrzyga klucz depotu. |
| `steam_native_depot_key` | 5438 `{1 depot, 2 app}` → 5439. Autorytatywny jest `eresult` z treści (pole 1, domyślnie 2). Wymagane: `depot_id` = żądany, klucz dokładnie 32 B. Bufor `key` zerowany na starcie i przy każdym błędzie; odpowiedź CM czyszczona (`steam_cm_forget_reply`). |
| `steam_native_manifest_code` | `GetManifestRequestCode#1 {1 app, 2 depot, 3 gid, 4 gałąź}` (gałąź pominięta dla `NULL`/`""`/`"public"`; inne: `[A-Za-z0-9_.-]{1,64}`, bez haseł). `eresult` = nagłówek; kod 0 = brak dostępu (błąd). Kod traktowany jak sekret (nie logowany, odpowiedź czyszczona). `app` = aplikacja zawierająca depot (`depot_from_app` lub sama aplikacja). |
| `steam_native_cdn_servers` | `GetServersForSteamPipe#1 {1 cell_id, 2 max=20}`. Zostają tylko `CDN`/`SteamCache`, bez `steam_china_only`, bez proxy, bez `allowed_app_ids`, z poprawną nazwą hosta (małe litery); `vhost` pusty → `host`; duplikaty `vhost` usuwane; sortowanie stabilne: HTTPS (`mandatory`/`optional`) najpierw, potem `weighted_load` (zaokrąglone; brak/NaN = ostatnie). ≤ 256 wpisów w odpowiedzi. |
| `steam_native_ownership_ticket` | 857 `{1 app}` → 858 `{1 eresult, 2 app, 3 ticket}`; bilet 1..16 KiB, kopiowany do pamięci zarządzanej (wywołujący: `steam_secure_zero` + `memory_free`). |
| `steam_appinfo_parse` | czysta funkcja (host). Patrz §3. |
| `steam_depot_select` | czysta funkcja. Patrz §4. |

### 2.2 `steam_manifest.h`

`steam_manifest_parse(body,size,key,out)` — `body` to treść odpowiedzi CDN (ZIP). `key` może być
`NULL` tylko dla manifestu z jawnymi nazwami. Wywołujący **musi porównać** `out->depot_id` i
`out->gid` z żądaniem (kontrakt nie przekazuje oczekiwanych wartości). `filenames_encrypted`
odzwierciedla stan manifestu źródłowego; nazwy w modelu są już odszyfrowane.
`steam_manifest_find` — dokładne porównanie, czas liniowy.

## 3. Appinfo → `SteamAppInstallInfo`

Przegląd przez `steam_vdf_walk` (ten sam tokenizer co katalog; dokładnie jeden korzeń `appinfo`,
dozwolone końcowe NUL, klucze bez wielkości liter, limit wartości 4 KiB, głębokość 32).

| Ścieżka | Pole | Reguła |
| --- | --- | --- |
| `appinfo/appid` | — | musi równać się żądanemu (inaczej `PROTOCOL`) |
| `common/name` | `name` | jak w katalogu (`steam_vdf_clean_name`); błędny UTF-8 → puste |
| `config/installdir` | `install_dir` | jeden komponent: UTF-8 ścisły, `<>:"/\|?*` i sterujące → `_`, bez spacji/kropek na końcu, `.`/`..` → puste (folder gry i tak to `steam-<appid>`) |
| `config/launch/<n>/{executable,arguments,workingdir,description,type}` + `config/{oslist,osarch,betakey}` | `launch[]` | wpis bez `executable` pomijany; za długie pola → wpis pomijany i `truncated=1` (nigdy nie obcinamy ścieżek/argumentów); `is_default` = brak `type` lub `default` |
| `depots/<liczba>/…` | `depots[]` | `dlcappid`, `depotfromapp` (błędna liczba → depot pomijany, `truncated=1`), `sharedinstall`, `systemdefined`, `optional` (poziom depotu; razem z `config/optionaldlc` → `optional`), `config/{oslist,osarch,language,lowviolence,optionaldlc,realm}` (`realm` bez `steamglobal` na liście po przecinkach → `other_realm=1`; pusty = globalny), `manifests/<branch>/{gid,size,download}` lub stary format `manifests/<branch> "<gid>"`; zduplikowany numer depotu → `PROTOCOL`; język za długi → `"?"` (nigdy „wszystkie języki”) |
| `depots/branches/<branch>/buildid` | `build_id` | Wybrana wersja |
| `ufs` (+`quota`, `maxnumfiles`, `savefiles/<n>/{root,path,pattern,recursive,platforms}`) | `cloud[]`, `has_cloud` | platforma `Windows`/`All` → `os_windows`, inna → `os_other`; brak = wszystkie; `rootoverrides` — w surowym tekście dla WP-G |
| > 64 depotów / 16 opcji / 16 reguł | `truncated=1` | |

### Wersje gier Steam

W opcjach gry przed instalacją i po niej wybierz **Wersja gry**. Krzyżakiem wskaż wiersz,
aby przeczytać opis. Krzyżykiem przejdź do potwierdzenia, kółkiem wróć bez zmian.
Nazwy, opisy i daty (UTC z `timeupdated`) pochodzą ze Steam. Brakujące pola pozostają puste.
Domyślna gałąź `public` jest pierwsza. Lista mieści 40 wersji łącznie z `public`.
Nazwa może mieć 1–64 litery ASCII, cyfry, podkreślenia, myślniki lub kropki, z wykluczeniem
`.` i każdego `..`. Po oczyszczeniu opis zajmuje do 256 bajtów UTF-8. Lista pomija wersje chronione
hasłem i te z zaszyfrowaną zawartością podstawową. Po zastosowaniu filtrów planowanie uwzględnia
`encryptedmanifests` tylko dla potrzebnych depotów. Aplikacja nie pyta o hasło ani nie żąda
prywatnych wersji beta. Przy ponad 64 depotach odrzuca plan bety, aby nie pominąć plików
na podstawie niepełnych danych.

`steam_native_app_branch` korzysta z odpowiedzi PICS tego samego konta co `steam_native_app_info`.
Podgląd, instalacja i sprawdzanie aktualizacji używają wybranej kompilacji i tych samych zasad.

- Depot gry lub DLC bez manifestu na wybranej gałęzi nie należy do tej wersji. Zmiana wersji
  usuwa jego pliki tak jak wyłączenie DLC, zachowując pliki potrzebne innym depotom.
- Dla `depotfromapp` bez własnych manifestów wybieramy manifest z tej samej gałęzi aplikacji
  udostępniającej depot. Gdy go brakuje, używamy jej manifestu `public`. Dla Steamworks Common
  Redistributables (228980) wystarcza zawsze jedno zapytanie o `public`.
- Rozmiary pochodzą z wybranego manifestu. Każde żądanie `GetManifestRequestCode`, także przy
  odświeżaniu i naprawie, podaje gałąź, z której pochodzi GID. Dla `public` pomija pole 4.
- Beta wymaga podstawowej zawartości gry dla Windows. Wycofana lub zablokowana gałąź, szyfrowanie
  potrzebnego manifestu lub brak zawartości podstawowej zatrzymują plan z błędem `DL_ERR_BRANCH`.
  Wybór obowiązuje, aż gracz sam wybierze inną wersję. Zobacz [Pobieranie](DOWNLOADS.md).
- Zainstalowana gra z wycofaną wersją nadal startuje, na danych zapisanych przy ostatnim udanym starcie online.

## 4. Wybór depotów (`steam_depot_select`)

1. Kandydat: Windows (`oslist` zawiera `windows` lub brak `oslist`), nie `lowviolence`, nie `optionaldlc`,
   nie z innego regionu Steam (1.1.8, poz. 23b z research/PEERS_2026-11-16.md, pomysł z
   `RealmIsGlobal` Playdena: `config/realm` musi być pusty albo wymieniać `steamglobal` — depot `steamchina` to chińska
   kompilacja tych samych plików; zainstalowany obok globalnego nadpisał pliki Magicraft; `steam_depot_global_realm`),
   bez `sharedinstall` poza bibliotekami Visual C++, ma manifest wybranej wersji **lub**
   `depotfromapp` (gid pobiera wtedy wywołujący z appinfo tamtej aplikacji), DLC tylko gdy
   `owned_dlc(ctx, dlcappid) > 0` (`NULL` = tylko gra bazowa).
2. Język: depoty bez języka + depoty z wybranym językiem; gdy żaden kandydat nie ma wybranego języka — `english`.
3. Architektura: jeśli istnieje kandydat `osarch=64`, depoty `osarch=32` odpadają; inaczej 32-bit zostają.
4. Wynik: indeksy w kolejności z appinfo; `-1` gdy `capacity` za małe.

## 5. Manifest

- **ZIP**: EOCD (z komentarzem dokładnie do końca), dokładnie 1 wpis, bez szyfrowania i ZIP64,
  metoda 0 lub 8, nagłówek lokalny zgodny, dane w granicach katalogu centralnego.
- **Strumieniowo**: wpis jest dekompresowany przez okno 32 KiB (`tinfl`), więc w pamięci jest tylko
  model (pliki, fragmenty, nazwy), nigdy cały zdekompresowany manifest. CRC-32 i rozmiar wpisu
  sprawdzane na końcu; po `END` nie może być żadnych bajtów.
- **Sekcje**: PAYLOAD, METADATA, SIGNATURE — każda dokładnie raz, dowolna kolejność, potem END;
  stary Steam3 v4 i nieznane magiczne liczby → błąd. Podpis jest pomijany (klucz Valve nieznany —
  zaufanie: HTTPS + depot/gid + CRC).
- **CRC ładunku**: `CRC-32(u32le(len) || payload)` porównywane z `crc_encrypted` (nazwy szyfrowane)
  lub `crc_clear` (jawne), gdy pole ≠ 0. Na prawdziwym koncie wszystkie 5 manifestów przeszło tę kontrolę.
- **Nazwy**: base64 (ignoruje CR/LF, ścisłe dopełnienie) → `steam_symm_decrypt` → usunięcie końcowych NUL.
  Ścieżka: ścisły UTF-8, bez znaków sterujących i NUL, `\` → `/`, bez `:` (litery dysków, strumienie),
  bez absolutnych, bez pustych komponentów oraz `.`/`..`, ≤ 1024 B, komponent ≤ 255 B.
  Kolizje różniące się tylko wielkością liter **nie** są tu błędem — rozstrzyga plan instalacji (WP-A).
  Cel dowiązania (`linktarget`): odszyfrowany, UTF-8, `\`→`/`, ≤ 1024 B (polityka — WP-A).
- **Pliki** sortowane bez wielkości liter (ASCII, jak SteamKit), dokładne duplikaty → błąd.
  Katalog (flaga 64) nie może mieć fragmentów ani rozmiaru.
- **Fragmenty**: SHA-1 20 B, `crc` jako fixed32, `cb_original` i `cb_compressed` 1..32 MiB;
  sortowane po offsecie, bez nakładania, `offset + cb_original ≤ size`; dziury dozwolone (wypełnianie zerami).
- `total_original/total_compressed` z metadanych; gdy 0 — liczone z plików/fragmentów.

| Limit | Wartość |
| --- | --- |
| treść ZIP | `STEAM_MANIFEST_MAX_BYTES` (128 MiB od L2, wcześniej 64 MiB) |
| strumień zdekompresowany | 1 GiB (od L2, wcześniej 512 MiB) |
| pliki / fragmenty | `STEAM_MANIFEST_MAX_FILES` 1 000 000 / `STEAM_MANIFEST_MAX_CHUNKS` 8 000 000 (od L2, wcześniej 200 000 / 2 000 000; [STEAM_INSTALL_L2.md](STEAM_INSTALL_L2.md) §5) |
| jeden `FileMapping` | 16 MiB |
| METADATA / SIGNATURE | 4 KiB / 64 KiB |
| nazwa zapisana (base64) | 4 KiB |

Pamięć modelu ≈ 56 B/plik + 40 B/fragment + nazwy; podczas wzrostu tablic do ~2× chwilowo.
Pomiar hosta: 50 000 plików / 150 000 fragmentów (nazwy szyfrowane) → 0,28 s, model 14,3 MB,
szczyt 24,7 MB. Na PS5 duże manifesty muszą zmieścić się w budżecie zarządzanym (64–512 MiB, wybierany przy starcie) razem z resztą aplikacji
(WP-D: zmniejszanie cache okładek w trakcie pobierania).

## 6. Diagnostyka (wyłącznie `depot.stage` / `depot.failed`)

`result` = etap, `error` = agregat (stage) albo EResult > 1 / kod `STEAM_IO_*` (failed).

| `result` | `depot.stage` (`error`) | `depot.failed` (`error`) |
| --- | --- | --- |
| 1 | żądanie appinfo (0) | appinfo: EResult (15 = odmowa biletu / brak biletu) lub kod IO |
| 2 | appinfo gotowe (liczba depotów) | — |
| 3 | skan pakietów (liczba licencji) | skan pakietów: kod IO |
| 4 | zbiór depotów gotowy (liczba depotów) | — |
| 5 | klucz depotu otrzymany (0) | klucz: EResult lub kod IO |
| 6 | kod manifestu otrzymany (0) | kod manifestu: EResult lub kod IO |
| 7 | serwery CDN (liczba) | serwery: EResult lub kod IO |
| 8 | bilet własności (0) | bilet: EResult lub kod IO |
| 20 | manifest sparsowany (liczba plików) | manifest: powód 1 argumenty, 2 ZIP, 3 deflate, 4 sekcje, 5 ładunek, 6 metadane, 7 limity, 8 odszyfrowanie/brak klucza, 9 ścieżka, 10 fragmenty, 11 duplikat, 12 CRC ładunku, 13 pamięć |

Nigdy nie trafiają do diagnostyki: AppID, nazwy, klucze, kody żądań, bilety, hosty.

## 7. Sekrety i wątki

- Klucz depotu: tylko w buforze wywołującego; zerowany przy błędzie; odpowiedź CM czyszczona.
  Kod manifestu i bilet: odpowiedź CM czyszczona; wywołujący odpowiada za swoje kopie.
- Bilety dostępu PICS: lokalne kopie zerowane po użyciu (skan pakietów).
- Jeden właściciel CM (wątek „network”, CODEBASE_MAP.md §2.1): wszystkie
  funkcje sesyjne muszą być wołane z niego (nowy tryb zadania w WP-D). Funkcje wysyłają heartbeat 703,
  gdy minął jego termin.

## 8. Decyzje podjęte samodzielnie (do przeglądu)

1. `eresult` w API: 1 = Steam przyjął (błąd lokalny/treści), 0 = brak oceny, inne = odmowa. Odmowa
   biletu PICS raportowana jako 15 (AccessDenied).
2. Nieznane pakiety i pakiety bez biletu w skanie własności są pomijane (nie przyznają depotów),
   zamiast blokować cały skan.
3. Serwery z `allowed_app_ids` są pomijane (API nie zna AppID); serwery bez HTTPS zostają na końcu listy
   (decyzję o HTTP podejmuje WP-C; manifest tylko przez HTTPS — badanie §3.3).
4. Wartość CRC 0 w metadanych = brak pola (proto2/3 domyślne); inna wartość musi się zgadzać.
5. `sha_filename` nie jest sprawdzane (SteamKit/DepotDownloader też nie; reguła normalizacji niepewna).
6. Depot-level `optional` **jest** używane (poprawka 2026-10-25, konsola: Trine 2): to treść „na życzenie”, której
   nie przyznaje żaden pakiet konta, więc Steam odmawia klucza (EResult 15). Liczy się jak `config/optionaldlc`
   (nigdy automatycznie, nigdy depot bazowy); `"optional" "0"` nie kasuje `optionaldlc`.
   `systemdefined` tylko informacyjnie (bywa też na depocie bazowym, np. Trine 2 35721). `ownsdlc` w opcjach uruchomienia — poza kontraktem.
7. Kolizje wielkości liter w manifeście i polityka dowiązań — w planie instalacji (WP-A).
8. Mapowanie 5526→5527 (zaszyfrowany bilet aplikacji) dodane od razu, by WP-G nie musiał zmieniać `steam_cm.c`.
9. (Weryfikator) `steam_cm_broken` zadeklarowane w `steam_native_internal.h`, bo `steam_cm.h` nie należy do WP-B;
   integrator może przenieść deklarację do `steam_cm.h`. Odpowiedź `GetServersForSteamPipe` jest zwalniana
   (`steam_cm_forget_reply`) na każdej ścieżce; żądanie PICS 8903 (bilety dostępu na stosie) jest czyszczone po wysłaniu.

## 9. Preflight hosta (zadanie 39)

### 9.1 Trine 2 na prawdziwym koncie (2026-10-25)

Konsola (build `330982517608`): instalacja Trine 2 (35720) kończyła się „Steam odmówił dostępu”
(`depot.failed 5/15` na depocie uznanym za bazowy). Jednorazowa diagnostyka hosta (poza repozytorium, poświadczenie
z Pęku kluczy jak w `steam_candidates.py`, tylko publiczna struktura appinfo i wyniki żądań) pokazała depoty 35720:
`228990` (redystrybucja `depotfromapp 228980`, `sharedinstall`), `35721` (Windows, bazowy, w pakiecie konta),
`35722`/`35726` (macOS), `35727` (Linux), `35723` (DLC 35723, `optional`), `35725` (DLC 35725, Windows) oraz
**`35724`: `"optional" "1"`, `systemdefined`, bez `dlcappid` i `oslist`**. Parser czytał tylko `config/optionaldlc`,
więc 35724 był „bazowy Windows”; żaden pakiet konta go nie zawiera i klucz (z appid 35720 i z każdym innym appid
Trine) daje EResult 15. Klucze 35721 i 35725 z appid 35720 — OK; appid w żądaniu klucza (gra) jest właściwy — z innym appid
Steam odpowiada EResult 9, a z appid aplikacji `depotfromapp` bywa odrzucony (np. 372531/372530: EResult 40). Po poprawce wybór dla Trine 1–4 to
odpowiednio `35701`, `35721`+`35725`, `319911`, `690641` — każdy z kluczem i kodem manifestu na prawdziwym koncie.
Regresja: `tests/test_steam_depot.py::test_depot_level_optional_is_never_selected_as_base_content` (publiczna
struktura appinfo 35720). Dodatkowo appinfo aplikacji `depotfromapp` nie jest już pobierane dla depotów `sharedinstall`
(nigdy instalowanych).

`scripts/steam_candidates.py` + `tests/steam_candidates_preflight.c` — opis i wynik w
[GAME_CANDIDATES.md](GAME_CANDIDATES.md) oraz GAME_CANDIDATES_VERIFICATION.md.
