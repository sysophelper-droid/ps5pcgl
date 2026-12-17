# Samoaktualizacja aplikacji

[English version](en/APP_UPDATE.md)

Stan: **zaimplementowane i sprawdzone na hoście 2026-12-13** (`src/app_update.c`, wspólne pobieranie `src/release_fetch.c`;
testy `tests/test_app_update.py` 24/24, ASan/UBSan, commit `93b17d6`). Na konsoli — niesprawdzone
(APP_UPDATE_VERIFICATION.md). Plan: NIGHT_PLAN_2026-12-13.md
etap 1b. Projekt, stany i ograniczenia opisuje też nagłówek `src/app_update.h`.

## 1. Cel i UI

Aplikacja (`PPSA99587`, folder `/data/homebrew/PPSA99587`, widoczny jako `/app0`) sama sprawdza wydania GitHuba,
pobiera nowszą wersję, podmienia swój folder z kopią do wycofania i uruchamia się ponownie. Pobieranie runtime'u opisuje
[RUNTIME_FETCH.md](RUNTIME_FETCH.md).

W UI (opis ogólny; integracja jeszcze się zmienia): sprawdzenie przy starcie i na żądanie w Ustawieniach (wiersz
„Aktualizacja aplikacji”: wersja, notatki, instalacja, przywrócenie poprzedniej wersji), przełącznik kanału testowego,
po instalacji albo przywróceniu — ponowne uruchomienie aplikacji (`sceSystemServiceLoadExec("/app0/eboot.bin",
"updated=1")`).

## 2. Wybór wydania

| Reguła | Szczegół |
| --- | --- |
| Źródło | `GET https://api.github.com/repos/<owner>/<repo>/releases?per_page=10` (nigdy `latest`), bez logowania, odpowiedź do 2 MiB |
| Wersje robocze | pomijane (`draft`) |
| Prerelease | tylko na kanale testowym (`APP_UPDATE_CHANNEL_TEST`) |
| Tag | dokładnie `vX.Y.Z` (bez zer wiodących; MAJOR ≤ 99, MINOR/PATCH ≤ 999 — [VERSIONING.md](VERSIONING.md)); musi być wyższy od zainstalowanej wersji |
| Zasób | wydanie zwykłe: tylko `PPSA99587-X.Y.Z.zip`; prerelease: `PPSA99587-X.Y.Z-test.zip` (pierwszy), a gdy go nie ma — `PPSA99587-X.Y.Z.zip` (wydania sprzed 1.4.0); uszkodzony zasób `-test` nie jest zastępowany drugim; stan `uploaded`, rozmiar do 512 MiB |
| Suma | pole `digest` = `sha256:<hex>` z API; brak albo zły format → wydanie odrzucone (`APP_UPDATE_E_DIGEST`) |
| Ścisłość JSON | `draft`/`prerelease` muszą być wartościami logicznymi; powtórzony klucz spośród `tag_name`/`draft`/`prerelease`/`assets`/`name`/`digest`/`size`/`state` odrzuca wydanie |
| Notatki | czysty tekst UTF-8 do 2 KiB: znaczniki, znaki sterujące i sterujące kierunkiem (bidi) usunięte |
| Adres pobrania | budowany w kodzie (`/<owner>/<repo>/releases/download/<tag>/<zasób>` na `github.com`, zasób = jedna z dwóch stałych nazw wersji), nie brany z JSON; instalacja odrzuca nazwę `-test` bez `prerelease` |

Nazwa `-test` istnieje dla katalogu ProsperoStore: jego bot proponuje najnowsze wydanie łącznie z wydaniami wstępnymi, szukając
zasobu `PPSA99587-<nowa wersja>.zip` — wersja testowa pod inną nazwą nigdy nie trafia do katalogu ([VERSIONING.md](VERSIONING.md) §4).

Zainstalowana wersja = max(wersja builda, `contentVersion` z `sce_sys/param.json` folderu aplikacji) — po instalacji, przed
restartem, sprawdzenie już nie proponuje tej samej wersji.

## 3. Folder roboczy

`<prywatny korzeń /data>/update` = `/data/ps5pcgamelauncher/update` (ten sam system plików co `/data/homebrew`, własność
tego tytułu, poza zasięgiem skanów ShadowMount i ładowaczy homebrew — kopia leży trzy poziomy głębiej pod nazwą, która nie
jest Title ID).

| Plik | Rola |
| --- | --- |
| `journal` | dziennik podmiany: operacja (1 instalacja, 2 przywrócenie) i stan 1–4; zapis atomowy |
| `download/<zasób>` (+ `.part`) | pobierany zip; wznawiany; ponownie użyty tylko, gdy to zwykły plik o rozmiarze zasobu i zgodnej sumie; stare zipy usuwane |
| `staging/PPSA99587/` | rozpakowana nowa wersja |
| `staging.lst` | SHA-256, rozmiar i nazwa każdego pliku staging (po walidacji, przed stanem 1) |
| `prev/` | pełna kopia poprzedniej wersji (do wycofania) |
| `prev.lst` | lista SHA-256 kopii (liczona przy przygotowaniu kopii) |
| `prev.added` | pliki dodane przez podmianę (przywrócenie je usuwa) |
| `prev.tmp/`, `prev.lst.tmp`, `prev.added.tmp`, `remove.lst` | pliki tymczasowe w trakcie podmiany |
| `check.next` | najbliższe dozwolone zapytanie API po 403/429 (najwyżej 24 h naprzód; wartości bezsensowne ignorowane) |

## 4. Instalacja, podmiana, przywrócenie, wznowienie

1. **Pobranie** do `download/` (nigdy do folderu aplikacji), kontrola rozmiaru i SHA-256 z API (wspólne gwarancje
   `release_fetch`: lista hostów, TLS, suma liczona ponownie z dysku — [RUNTIME_FETCH.md](RUNTIME_FETCH.md) §5).
2. **Rozpakowanie** do `staging/PPSA99587` (limity: 1 GiB po rozpakowaniu, 1024 pliki, głębokość 8, ścieżka 256 B) i
   **walidacja**: tylko zwykłe pliki i foldery, `sce_sys/param.json` z `titleId` `PPSA99587`, `contentVersion` = wersja z tagu
   i wyższa od zainstalowanej, jest `eboot.bin`.
3. **Miejsce:** zip + suma rozmiarów z katalogu centralnego (albo limit 1 GiB) + kopia folderu aplikacji, ponad rezerwę
   `/data` (60 GiB).
4. **Podmiana z dziennikiem:**

| Stan | Nazwa | Co się dzieje | Po przerwaniu |
| --- | --- | --- | --- |
| 1 | BACKUP | pełna kopia folderu aplikacji do `prev.tmp`, listy `prev.added.tmp` i `remove.lst` | odrzucane, folder aplikacji nietknięty |
| 2 | SWAP | `prev.tmp` → `prev` (stara kopia usuwana dopiero teraz), każdy plik staging przez `rename` na swoje miejsce, usunięcie plików z `remove.lst` | dokończone przy następnym starcie (pliki już zwalidowane); gdy się nie da → stan 4 |
| 3 | CLEANUP | usunięcie staging, zipa i list; dziennik na końcu | sprzątanie dokończone |
| 4 | RESTORE | folder aplikacji odtwarzany z `prev` (idempotentnie) | powtarzane przy następnym starcie; nigdy nie idzie z powrotem do przodu |

**1.4.6 (O18).** Podczas instalacji i wycofania aktualizator porównuje rozmiar, SHA-256 i uprawnienia
(0755 dla `.bin`, `.elf`, `.prx`, `.sprx`, 0644 dla reszty). Gdy pasują i plik ma jedno dowiązanie,
zachowuje zainstalowany plik. Zweryfikowaną kopię ze staging przenosi do `prev.tmp`, oszczędzając jeden zapis
zawartości pliku. Kopia jest niezależna. Nadal trzeba rozpakować cały pakiet i mieć miejsce na pełną kopię.
Przed podmianą i przy wznowieniu w stanie 2 każdy wpis `staging.lst` nieobecny w staging musi odpowiadać
plikowi na miejscu (również po wcześniejszym `rename`). Niezgodność uruchamia przywracanie z kopii.
W stanie 4 aktualizator najpierw sprawdza kompletność kopii względem `prev.lst`. Brak pliku, obca nazwa
lub rozbieżny rozmiar zatrzymuje przywracanie przed pierwszą podmianą. Dziennik czeka na naprawę kopii.

Każdy `rename` jest atomowy w obrębie `/data`: każda ścieżka to zawsze stary albo nowy plik; działający `eboot.bin` zachowuje
swój stary i-węzeł. Przed każdym zapisem dziennika foldery dotknięte przez `rename` lub kopię są `fsync`owane; staging jest
`fsync`owany przed stanem 2. Pliki staging są porównywane z `staging.lst` przed aktywacją i ponownie przy odzysku (niezgodność
→ przywrócenie, nigdy dokończenie). Nieczytelny dziennik (tylko uszkodzenie z zewnątrz) = stan 2, gdy są `prev` i staging bez
`prev.tmp`, inaczej porzucany.

5. **Przywrócenie** (`app_update_rollback`): ta sama podmiana, ze źródłem = kopia `prev` (tylko gdy każdy plik zgadza się
   z `prev.lst`) i listą usuwania = `prev.added`; po nim `prev` zawiera opuszczoną wersję, więc przywrócenie da się cofnąć.
6. **Wznowienie przy starcie** (`app_update_resume_on_start`, po `app_paths_init`, przed wątkami): 0 nic, 1 dokończone,
   2 porzucone, 3 cofnięte z kopii; błąd → dziennik zostaje, ponowna próba przy następnym starcie. Resztki bez dziennika są
   sprzątane.
7. **Restart** (`app_update_restart`) do nowej wersji.

Bez dowiązań w żadnym składniku ścieżki pod folderem roboczym i folderem aplikacji (`lstat` na każdym poziomie, pliki
`O_NOFOLLOW|O_NONBLOCK`, tymczasowe `O_EXCL`); wpisy `remove.lst`/`prev.added` stosowane tylko, gdy należą do zbiorów
plików tej transakcji. Folder roboczy i folder aplikacji na różnych systemach plików → `APP_UPDATE_E_XDEV`, nic nie
zmienione (sprawdzane próbnym `rename`).

## 5. Ograniczenie zapytań

- API GitHuba bez logowania: 60 zapytań/h na adres IP — najwyżej jedno zapytanie na start, wynik w pamięci.
- „Sprawdź teraz” w Ustawieniach używa wyniku młodszego niż 60 s (`APP_UPDATE_RECHECK_SECONDS`).
- Odpowiedź 403/429 → `APP_UPDATE_E_RATE` i blokada zapytań na 900 s (`APP_UPDATE_RATE_BLOCK_SECONDS`), zapisana w
  `check.next` (przetrwa restart). Nagłówki `Retry-After`/`X-RateLimit-Reset` nie są czytane — stała blokada.
- Brak sieci nie jest zapamiętywany: automatyczne sprawdzenie ponawia po 60 s, wymuszone — od razu.

## 6. Kody wyników

| Kod | Nazwa | Znaczenie |
| --- | --- | --- |
| 0 | `APP_UPDATE_OK` | jest aktualizacja / zrobione |
| 1 | `APP_UPDATE_NONE` | aplikacja aktualna / nic do zrobienia |
| −1 | `APP_UPDATE_E_ARG` | zły argument |
| −2 | `APP_UPDATE_E_NET` | połączenie, TLS, odczyt |
| −3 | `APP_UPDATE_E_HTTP` | nieoczekiwany status (np. 404 przy prywatnym repozytorium) |
| −4 | `APP_UPDATE_E_RATE` | 403/429: limit zapytań, blokada na chwilę |
| −5 | `APP_UPDATE_E_JSON` | odpowiedź nie jest listą wydań |
| −6 | `APP_UPDATE_E_SIZE` | odpowiedź albo zasób ponad limit |
| −7 | `APP_UPDATE_E_DIGEST` | nowsze wydanie bez poprawnej sumy albo zła suma pobranego pliku |
| −8 | `APP_UPDATE_E_ASSET` | nowsze wydanie bez przyjmowanego zasobu (wydanie zwykłe: `PPSA99587-X.Y.Z.zip`; prerelease: `PPSA99587-X.Y.Z-test.zip`, a zapasowo `PPSA99587-X.Y.Z.zip`) albo ze złym rozmiarem |
| −9 | `APP_UPDATE_E_DOWNLOAD` | inny błąd pobierania |
| −10 | `APP_UPDATE_E_ZIP` | rozpakowanie nieudane (uszkodzenie, ucieczka ścieżki, limity) |
| −11 | `APP_UPDATE_E_PACKAGE` | zły pakiet: brak `PPSA99587/`, `eboot.bin`, `param.json`, dowiązanie, za głęboko / za dużo |
| −12 | `APP_UPDATE_E_TITLE` | `titleId` w `param.json` to nie `PPSA99587` |
| −13 | `APP_UPDATE_E_VERSION` | `contentVersion` nie wyższa od zainstalowanej albo inna niż w tagu |
| −14 | `APP_UPDATE_E_SPACE` | za mało miejsca na `/data` |
| −15 | `APP_UPDATE_E_IO` | operacja na plikach (errno w statusie) |
| −16 | `APP_UPDATE_E_XDEV` | folder roboczy i folder aplikacji na różnych systemach plików |
| −17 | `APP_UPDATE_E_ROOT` | brak prywatnego korzenia `/data`: aktualizacje niedostępne |
| −18 | `APP_UPDATE_E_BUSY` | trwa inna operacja aktualizacji |
| −19 | `APP_UPDATE_E_CANCELLED` | anulowane (możliwe do początku podmiany) |
| −20 | `APP_UPDATE_E_NO_PREV` | brak poprawnej kopii do przywrócenia |
| −21 | `APP_UPDATE_E_JOURNAL` | niedokończona podmiana albo nieczytelny dziennik |
| −22 | `APP_UPDATE_E_MEMORY` | brak pamięci |
| −23 | `APP_UPDATE_E_LIMIT` | folder aplikacji ponad limity plików, głębokości albo nazw |

Etapy (`APP_UPDATE_STAGE_*`): 1 sprawdzenie, 2 pobieranie, 3 rozpakowanie, 4 kontrola, 5 kopia, 6 podmiana, 7 sprzątanie,
8 gotowe, 9 wznowienie, 10 przywrócenie. Diagnostyka (kody 1100+ `runtime.stage`/`runtime.failed`, z HTTP i errno):
[DIAGNOSTICS.md](DIAGNOSTICS.md), „Pobieranie runtime'u i aktualizacja aplikacji”.

## 7. Znane ograniczenia (z decyzji)

- **Brak podpisu:** nie ma manifestu wydań podpisanego kluczem spoza GitHuba; jedynym zaufaniem jest suma `digest` z API
  GitHuba przez TLS. Przejęte konto albo repozytorium może opublikować wersję, którą aplikacja zainstaluje.
- **Brak progu bezpieczeństwa przy wycofaniu:** przywrócić można dowolną wersję z kopii, także z poprawionym błędem.
- **Wycofane pliki zostają:** pliki starej wersji, których nowy pakiet nie ma, zostają w folderze (nieszkodliwe).
- **Wielkość liter:** nazwy porównywane dokładnie — zakładamy, że `/data` na PS5 (UFS) rozróżnia wielkość liter.
- Inne homebrew z tymi samymi uprawnieniami może zmienić te pliki bezpośrednio — żadna kontrola tu tego nie zapobiegnie.
- Repozytorium prywatne → API zwraca 404 (`APP_UPDATE_E_HTTP`): aktualizacje działają dopiero po upublicznieniu.

## 8. Publikacja wydania aplikacji

1. `VERSION` → nowa wersja ([VERSIONING.md](VERSIONING.md)); `contentVersion` w `param.json` wynika z niej.
2. `python3 scripts/native_app.py release` → `dist/release/PPSA99587-<wersja>.zip` (folder `PPSA99587/` na górze, z
   `pw.bin` z `dist/release/runtime-<wersja runtime'u>/` — najpierw `runtime_build.py publish`) i `.sha256`; z `--prerelease`
   → `PPSA99587-<wersja>-test.zip`. Zatrzymuje się, gdy `contentVersion` w `packaging/sce_sys/param.json` nie odpowiada
   `VERSION` albo zbudowana ikona różni się od `packaging/sce_sys/icon0.png`.
3. Wydanie GitHuba: tag `vX.Y.Z`, zasób `PPSA99587-X.Y.Z.zip` (prerelease: `PPSA99587-X.Y.Z-test.zip`; GitHub sam liczy `digest`), notatki po angielsku (aplikacja
   pokaże pierwsze 2 KiB czystego tekstu). Runtime przypięty w tym buildzie musi być już opublikowany
   ([RUNTIME_FETCH.md](RUNTIME_FETCH.md) §10).
4. **Wersja testowa:** to samo z kolejną wersją (np. `1.4.1`) z `--prerelease`, oznaczoną jako **prerelease** — widzą ją tylko
   konsole z włączonym kanałem testowym. Wydanie stabilne to zawsze nowa wersja MINOR (`X.(Y+1).0`) z nazwą bez `-test`
   (kanał stabilny nie przyjmie zasobu `-test`, [VERSIONING.md](VERSIONING.md) §4).
