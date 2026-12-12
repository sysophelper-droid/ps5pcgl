# Opisy gier (wszystkie platformy)

[English version](en/GAME_DESCRIPTIONS.md)

Stan: krótki opis — **zaimplementowany na hoście 2026-10-29**, próby PS5 L19 (LOCAL_GAMES_VERIFICATION.md).
Pełny opis w zakładce „Opis”, Epic i GOG — **zaimplementowane na hoście 2026-10-30** (decyzja użytkownika 2026-10-30), do prób PS5 (§8).

## 1. Cel

Szczegóły gry mają dwie zakładki przełączane L1/R1: „Informacje” (dane gry, menu i krótki opis pod danymi) oraz „Opis” (cały opis
gry w przewijanym polu). Opis jest dla Steam, gier lokalnych z dopasowanym AppID, Epic Games i GOG. Brak opisu to „Brak opisu”,
błąd sieci to „Nie udało się wczytać opisu” z ponowieniem — nigdy niekończące się ładowanie ani tekst udający opis.

## 2. Źródła

| Platforma | Krótki opis | Pełny opis |
| --- | --- | --- |
| Steam | `https://store.steampowered.com/api/appdetails?appids=<id>&filters=basic&l=polish`, pole `short_description` | to samo zapytanie: `about_the_game`, pusty → `detailed_description` |
| Lokalne | to samo dla AppID gry (`steam_appid.txt`, dopasowanie automatyczne albo wybór gracza); bez AppID → „Brak opisu” | jak Steam |
| Epic Games | katalog (`epic_library.c`, zapytanie `bulk/items` już je zwraca): `description`; równe tytułowi → pomijane | `longDescription`; równe krótkiemu → pomijane |
| GOG | `https://api.gog.com/products/<id>?expand=description&locale=pl-PL`: `description.lead` | `description.full` |

- Jedno zapytanie daje oba teksty. Steam: polski bez żadnego z tekstów → `l=english`; GOG: `pl-PL` → `en-US`. Bez logowania,
  bez tokenów konta (GOG: tylko nagłówek `User-Agent`; host `api.gog.com` był już używany przez bibliotekę — w kodzie nie ma
  listy dozwolonych hostów, każdy host ma przypiętą weryfikację TLS w `steam_transport.c`).
- Epic: bez sieci — hak `description` (`provider_epic.c`) czyta `epic-games.bin` (id → namespace/catalogItemId) i
  `epic-catalog.bin` z ostatniej synchronizacji. Pamięć katalogu w formacie 2 (`PS5ECAT2`) ma dwa nowe teksty na wpis; plik
  formatu 1 (`PS5ECAT1`) jest odrzucany jak `gog-catalog.bin` w wersji 1 — następna synchronizacja pobiera katalog Epic od nowa
  (jednorazowo ok. 70 zapytań przy 567 pozycjach). Do tego czasu opis Epic jest w stanie błędu przejściowego (ponawiany).
  NIESPRAWDZONE na żywych danych: które pozycje katalogu mają `longDescription` (brak → zakładka pokazuje krótki tekst).
- GOG: hak `description` (`provider_gog.c`) bierze id produktu z tablicy okładek (`GogArt.product`, wypełnianej przy synchronizacji
  i przy starcie z `gog-catalog.bin`); gra spoza biblioteki → „Brak opisu”, biblioteka jeszcze nieznana → błąd przejściowy.
- Platforma podająca tylko pełny tekst: krótki = początek pełnego (linie złączone, „…”); tylko krótki: zakładka „Opis” pokazuje
  krótki.

Interfejs (`provider.h`): `int (*description)(uint32_t id, atomic_int *cancelled, char *out, size_t capacity, char *full, size_t
full_capacity)` — blokujący, bez instancji (wątek „Dane gier”), 0 (choć jeden tekst) / `STEAM_IO_NOT_FOUND` (brak: zapamiętane) /
inny `STEAM_IO_*` (przejściowy). Gdy hak jest `NULL`, a jest `steam_appid`, `game_meta.c` sam pobiera opisy Steam tego AppID.

### Język opisów (2026-11-02, wersja 1.0.3)

Opisy są w **języku aplikacji** („Język aplikacji”), z angielskim jako zapasem:

| Język aplikacji | Steam (`l=`) | GOG (`locale=`) | Epic (katalog, `locale=`) |
| --- | --- | --- | --- |
| Polski | `polish`, gdy brak tekstu → `english` | `pl-PL` → `en-US` | `pl-PL` |
| English i każdy inny | tylko `english` | tylko `en-US` | `en-US` |

- Wątek opisów czyta język przez `i18n_builtin_language()` (bezpieczne z każdego wątku) przy każdym zapytaniu.
- Język jest częścią klucza pamięci podręcznej (`descriptions.bin`, `descriptions-full.bin`): bit 29 pola źródła dla angielskiego (AppID Steam
  jest < 2^28; bit 28 z wersji 1.0.3 — z polskimi opisami Epic pod kluczem angielskim — już nie pasuje). Wpisy zapisane wcześniej (po polsku) zostają ważne dla polskiego; po zmianie języka opis gry jest pobierany na nowo.
  Format plików bez zmian. Jeden wpis na grę — powrót do poprzedniego języka pobiera opis jeszcze raz.
- Epic (1.0.4): teksty pochodzą z katalogu zapisanego przy synchronizacji. `epic-catalog.bin` w formacie 3 zapisuje język odpowiedzi
  (format 2 = `pl-PL`); synchronizacja używa zapisanych pozycji tylko w tym samym języku, inaczej pobiera katalog od nowa
  (ok. 70 zapytań przy 567 pozycjach, raz na zmianę języka). Wątek konta Epic co 30 s porównuje język katalogu z językiem
  aplikacji i przy różnicy **sam uruchamia synchronizację** (raz na język). Do jej końca opis Epic jest w stanie przejściowego
  błędu (ponawiany), nigdy z tekstem w innym języku. Wersja 1.0.3 tego nie robiła: synchronizacja zostawiała polskie pozycje,
  a pamięć opisów zapisywała je pod kluczem angielskim („dalej po polsku albo w ogóle”).
- Testy: `test_steam_store` (angielski: tylko `l=english`), `test_gog_library` (tylko `en-US`), `test_local_meta`
  (polski → angielski → polski: trzy zapytania `polish`, `english`, `polish`, właściwe teksty).

## 3. Tekst (HTML → czysty tekst)

Wspólny konwerter `html_text.c` (`html_text_convert`), czysty (bez alokacji i IO), dla Steam, GOG i Epic:

- znaczniki usuwane; `<script>`, `<style>`, `<noscript>`, `<template>`, `<svg>`, `<video>`, `<audio>`, `<object>`, `<iframe>`,
  `<head>`, `<title>` i komentarze — razem z treścią; obrazki nie zostawiają nic;
- tryb wielowierszowy (pełny opis): `<br>` — nowa linia (dwa z rzędu — pusta linia), `<p>`, `<h1>`–`<h6>`, `<ul>`, `<ol>`,
  `<table>`, `<hr>`, `<blockquote>`… — akapit (pusta linia), `<div>`, `<tr>` — nowa linia, `<li>` — nowa linia i „– ” (czcionka UI
  nie ma znaku „•”, więc U+2022 i podobne też stają się „–”), `<td>` — spacja; tryb jednowierszowy (krótki opis GOG/Epic) — każda
  przerwa to spacja;
- encje `&amp; &lt; &gt; &quot; &apos; &nbsp; &#N; &#xH;` i typograficzne (`&ndash; &mdash; &hellip; &bdquo; &rdquo;`…); nieznane
  zostają tekstem; nigdy znak sterujący ani surogat; `&shy;` i znaki zerowej szerokości usuwane;
- niepoprawny UTF-8 → `?`, znaki sterujące usuwane, białe znaki zwinięte, najwyżej jedna pusta linia, bez spacji na końcach linii;
- dłuższy tekst: cięcie na granicy znaku i „…” (`*truncated`);
- bezpieczny przy obciętym/złośliwym wejściu: każde przeszukanie ograniczone rozmiarem i pierwszym NUL, bez rekurencji;
  niedomknięty znacznik/komentarz/cudzysłów kończy tekst.

Krótki opis Steam nadal przechodzi przez `steam_store_text_clean` (jak dotąd; ≤ 1023 B).

## 4. Limity i pamięć

| Limit | Wartość | Gdzie |
| --- | --- | --- |
| Krótki opis | ≤ 1023 B + NUL (`STEAM_STORE_DESCRIPTION_MAX`, `HTML_TEXT_SHORT_MAX`, `EPIC_DESC_SHORT_MAX`) | wszystkie |
| Pełny opis po konwersji | ≤ 16 383 B + NUL (`HTML_TEXT_FULL_MAX` = `GAME_META_FULL_MAX` = `UI_DESC_FULL_BYTES`), cięcie z „…” | wszystkie |
| Odpowiedź Steam `appdetails` | ≤ 2 MiB (`STEAM_STORE_DETAILS_LIMIT`) | `steam_store.c` |
| Odpowiedź GOG `products/<id>` | ≤ 1 MiB (`GOG_DESCRIPTION_JSON_MAX`) | `gog_library.c` |
| Strona katalogu Epic | ≤ 4 MiB (`EPIC_JSON_MAX`, bez zmian) | `epic_library.c` |
| Teksty Epic w pamięci biblioteki | arena ≤ 4 MiB (`EPIC_DESC_ARENA_MAX`); po jej zapełnieniu tylko krótki tekst, potem nic | `epic_library.c` |
| `epic-catalog.bin` | ≤ 12 MiB (`EPIC_CATALOG_FILE_MAX`, wcześniej 8 MiB); zapis alokuje dokładny rozmiar | `epic_library.c` |
| Pamięć podręczna krótkich opisów | ≤ 256 wpisów (`descriptions.bin`, bez zmian formatu) | `game_meta.c` |
| Pamięć podręczna pełnych opisów | ≤ 64 wpisy (`GAME_META_FULL_ENTRIES`) i ≤ `memory_share(256 KiB, 1, 256, 2 MiB)` bajtów tekstu (256 KiB przy budżecie 64 MiB, 2 MiB od 512 MiB); LRU | `game_meta.c` |
| Wiersze zakładki „Opis” | ≤ 1024 wiersze po zawinięciu (`UI_DESC_LINES_MAX`), dłuższy tekst ucięty | `ui_screens.c` |

Pełne opisy: każdy tekst w osobnym buforze `memory_alloc` (długość + 1), zwalniany przy wyparciu i przy `game_meta_destroy` —
licznik pamięci wraca do zera (testy sprawdzają `memory_current == 0`). Bufory robocze (1 KiB + 16 KiB) tylko na czas zapytania.

## 5. Wątek, pamięć podręczna, UI

`game_meta.c`: jeden wątek, jedno zapytanie naraz, ≥ 2 s odstępu (opisy, wyszukiwanie, automat gier lokalnych). Wątek UI:
`game_meta_description(id)` (krótki) i `game_meta_full_description(id, …, &revision)` (pełny; 16 KiB kopiowane tylko przy zmianie
rewizji). Stany `LOADING` → `READY` / `MISSING` / `ERROR`. Zapytanie idzie, gdy brak lub przeterminowany jest krótki **albo**
pełny wpis (pamięć z poprzedniej wersji bez pełnych tekstów: jedno zapytanie na grę przy pierwszym otwarciu).

- `descriptions.bin` (bez zmian, wersja 1): krótkie opisy, ≤ 256 wpisów.
- `descriptions-full.bin` (nowy): `"GMDF"`, wersja 1, liczba, wpisy `{u32 id, u32 źródło (AppID), u8 znaleziono, u64 czas,
  u32 długość, tekst}` od najświeżej używanych, CRC-32; `PrivateStore`, zapis atomowy, ten sam zamek `descriptions.lock`. Plik
  uszkodzony (CRC, niepoprawny UTF-8, długości) — odrzucany w całości (diagnostyka 12). Mniejszy budżet przy starcie — wczytywane
  tylko najświeższe wpisy, które się mieszczą.
- Odświeżanie: znaleziony po 30 dniach, „brak” po 7 dniach (do tego czasu stary wpis); zmiana AppID gry lokalnej unieważnia
  oba wpisy. Błąd sieci → `ERROR` od razu, ponowienie samo po 60 s albo od razu przez ✕ „Spróbuj ponownie”
  (`UI_INTENT_DESC_RETRY` → `game_meta_retry`; nadal ≥ 2 s odstępu między zapytaniami).

UI (`ui_screens.c`, `app_shell.c`):

- Pasek zakładek na wierszu platformy (prawa strona): ikona L1, „Informacje”, „Opis”, ikona R1; aktywna podkreślona. Dwie
  zakładki: L1 i R1 przełączają (każdy przycisk zmienia zakładkę). Pasek podpowiedzi „Informacji”: L1 R1 „Opis”.
- „Informacje” — jak dotąd; krótki opis pod danymi (3–4 wiersze, „…”), „Wczytywanie opisu…”, „Brak opisu”, „Nie udało się
  wczytać opisu”.
- „Opis” — nieprzezroczysty panel zamiast danych i menu (tytuł gry zostaje widoczny): tekst czcionką BODY, zawijanie wierszy
  po spacjach (polskie znaki liczone pełnymi znakami UTF-8, `ui_text_layout`), pasek przewijania, gdy tekst dłuższy niż panel.
  Krzyżak w górę/w dół i lewa gałka (z powtarzaniem nawigacji) przewijają o 2 wiersze, L2/R2 o 10 wierszy; pozycja ograniczana na
  ekranie. Stany: „Wczytywanie opisu…”, „Brak opisu” („Platforma nie podaje opisu tej gry.”), „Nie udało się wczytać opisu”
  („Sprawdź połączenie z internetem i spróbuj ponownie.”, podpowiedź ✕ „Spróbuj ponownie”). Podpowiedzi: L1 R1 „Informacje”,
  krzyżak „Przewiń” i L2 R2 „Strona” (tylko gdy jest co przewijać), ✕ „Spróbuj ponownie” (tylko po błędzie), ○ „Wstecz”.
- Mechanika (bez zmian w `navigation.c`): w zakładce „Opis” lista `NAV_GAME` ma 3 wiersze i wraca na środkowy; ruch w górę/w dół
  to przewinięcie (`AppShell.desc_moves`), ekran stosuje różnicę z ograniczeniem (`UiViewState.desc_top`). Wiersz menu
  „Informacji” jest pamiętany i przywracany. Wyjście ze szczegółów (○, □ „Zarządzaj”, Options) zamyka zakładkę; ponowne otwarcie
  zaczyna od góry. ✕ w „Opisie” nie uruchamia pozycji menu. △ nie otwiera już panelu opisu.
- L1/R1 na ekranie szczegółów nie były wcześniej używane (w bibliotece przełączają zakładki biblioteki — inny widok).
- Pomoc (`ui_screens_system.c`): wiersz L1/R1 „Zakładki” — „Biblioteka: Wszystkie, Zainstalowane, Ulubione, DLC i inne.
  Szczegóły gry: Informacje, Opis.”
- Teksty nowych komunikatów UI są w jednej tablicy `desc_texts` w `ui_screens.c` (do przyszłego katalogu tłumaczeń).

## 6. Diagnostyka `game.meta`

Tylko kody i liczby (nigdy nazwy, frazy, AppID, id produktów ani tekst): 1 opis pobrany (`error` 0 jest, 1 brak), 2 opis — błąd
przejściowy (−`STEAM_IO_*`), 3 wyszukiwanie gracza (liczba wyników), 4 wyszukiwanie — błąd, 5 automat dopasował (rodzaj 1
wyszukiwanie / 2 nazwa z `steam_appid.txt`), 6 automat bez wyniku (liczba wyników), 7 automat — błąd, 8 `descriptions.bin`
nieczytelny (errno), 9 zapis nieudany (errno), 10 zmiana gracza zapisana (rodzaj), 11 zmiana gracza nieudana (errno),
**12 `descriptions-full.bin` nieczytelny / odrzucony (errno, `EBADMSG` uszkodzony), 13 zapis `descriptions-full.bin` nieudany
(errno), 14 „Spróbuj ponownie” gracza (0)** — nowe 2026-10-30. Moduły `html_text.c`, `epic_library.c`, `gog_library.c` i haki
dostawców nic nie logują.

## 7. Testy (host)

- `tests.test_html_text` (nowy, ASan/UBSan, wejście bez NUL): struktura, encje, UTF-8, cięcie, obcięte/złośliwe wejście, losowe dane.
- `tests.test_steam_store`: `about_the_game` / `detailed_description`, cięcie 16 KiB, polski → angielski.
- `tests.test_local_meta`: pełny opis Steam z dysku bez zapytania, stara pamięć bez pełnych tekstów, hak dostawcy (stany, błąd
  → ponowienie, rewizja), limity wpisów i bajtów (budżet 64 i 512 MiB), plik uszkodzony; offline = `ERROR`, nie `LOADING`.
- `tests.test_gog_library`: parser `description` i zapytanie `pl-PL` → `en-US` bez tokenu (fałszywy `api.gog.com`).
- `tests.test_gog_account`: hak `description` dostawcy GOG po synchronizacji.
- `tests.test_epic_library`: `description`/`longDescription`, `PS5ECAT2`, odrzucenie `PS5ECAT1`, arena 4 MiB.
- `tests.test_epic_account`: hak `description` dostawcy Epic po synchronizacji (bez zapytań).
- `tests.test_app_shell` (scenariusz 84): R1/L1, przewijanie, L2/R2, ✕ „Spróbuj ponownie”, powrót do wiersza menu.
- `tests.test_ui_screens`: sceny `details-description`, `details-description-open` (zakładka „Opis”), `details-description-loading`,
  `-empty`, `-error`, `-scrolled`, `details-local-no-description`, `help`.

## 8. Próby PS5

| Nr | Próba | Oczekiwane |
| --- | --- | --- |
| D1 | Gra Steam (np. z polskim opisem): szczegóły → R1 | Zakładka „Opis”: akapity, listy z „–”, polskie znaki; pasek przewijania; L1 wraca do „Informacji” na ten sam wiersz menu |
| D2 | Długi opis: krzyżak, lewa gałka (przytrzymanie), L2/R2 | Płynne przewijanie, zatrzymanie na początku i końcu, brak „?” w tekście |
| D3 | Gra Epic po pierwszej synchronizacji nowej wersji | Katalog Epic pobrany raz od nowa; opis z `longDescription` albo krótki; bez zapytań przy kolejnych otwarciach |
| D4 | Gra GOG | Opis po polsku (albo angielsku), bez obrazków i znaczników |
| D5 | Gra lokalna z AppID / bez AppID | Opis Steam / „Brak opisu” w obu zakładkach |
| D6 | Gra bez opisu na platformie | „Brak opisu”, nie „Wczytywanie…” |
| D7 | Offline (kabel/Wi-Fi wyłączone), gra bez opisu w pamięci | „Nie udało się wczytać opisu”; po włączeniu sieci ✕ „Spróbuj ponownie” wczytuje opis |
| D8 | Offline, gra oglądana wcześniej | Oba opisy z dysku (`descriptions*.bin`) |
| D9 | Ponowne uruchomienie aplikacji | Opisy bez zapytań (diagnostyka `game.meta` bez kodu 1 dla oglądanych gier) |
| D10 | Logi `game.meta` po próbach | Tylko kody/liczby (1, 2, 12–14), bez nazw i tekstów |
