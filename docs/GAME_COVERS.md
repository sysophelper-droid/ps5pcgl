# Okładki gier — zadanie 23

[English version](en/GAME_COVERS.md)

Status: ukończone na PS5, build 45d903ee5200. Raport odbioru.

## Projekt

Odbiorca: użytkownik PS5 obsługujący bibliotekę DualSense z kanapy.
Kolory: tło #172638, panel #23374c, zaznaczenie #304c65, akcent #7eccef,
tekst #edf4f8, pomocniczy #9cb1c4. Barlow SemiCondensed Semibold dla tytułów,
Barlow Regular dla listy i danych. Zachowujemy osiem wierszy i istniejące przyciski.
Po lewej pionowa okładka aktualnie wskazanej gry, po prawej nazwa, typ i czas.
Wyróżnik: okładka zmienia się wraz z fokusem DualSense i nie zabiera czytelności
małym miniaturom w każdym wierszu. Ocena przed implementacją: pozostaje
charakter istniejącego interfejsu TV; duży plakat ma sens przy ośmiu wierszach.

## Implementacja i warunki odbioru

- [x] Chroniona trasa HTTPS: własne AppID i stałe źródło Steam, bez dowolnego proxy URL.
- [x] Ograniczone pobieranie, dekodowanie JPEG/PNG na PS5 i budżet pamięci.
- [x] Niezależny wątek obrazów, cache LRU i ochrona przed spóźnionymi odpowiedziami.
- [x] Grafika zastępcza przy braku, uszkodzeniu lub błędzie sieci.
- [x] Testy przypisania AppID, limitów, uszkodzonych danych i regresji.
- [x] Podglądy renderera i próba rzeczywistych okładek, zmiany wyboru oraz błędu na PS5.

Prototyp korzysta z Maca do przekazania publicznego obrazu Steam. Konsola
dekoduje oryginalny JPEG/PNG. Cache pamięci jest ograniczony; trwały cache
metadanych i pełny tryb offline pozostają zadaniem 29.

Źródła: [Steamworks — Library Assets](https://partner.steamgames.com/doc/store/assets/libraryassets),
[stb_image](https://github.com/nothings/stb/blob/013ac3beddff3dbffafd5177e7972067cd2b5083/stb_image.h).

## Limity i protokół

`GET /v1/covers?request_id=<32 hex>&appid=<uint32>` wymaga klucza konsoli,
aktywnej sesji właściciela i kompletnej listy własnych uprawnień. Po pobraniu
ponownie sprawdza sesję i uprawnienie. Odpowiedź 200 ma `application/octet-stream`,
ścisły Content-Length i prefiks `PS5COVER/1 <request_id> <appid>\n`, po którym
następuje oryginalny JPEG/PNG. Klient porównuje nonce i AppID przed dekodowaniem.
Brak obrazu daje 404. TLS i powiązanie z własnym CA pozostają takie jak w API.

Serwis używa tylko stałej domeny HTTPS `shared.fastly.steamstatic.com` i ścieżki
`/store_item_assets/steam/apps/<appid>/...`. Nazwa jest ograniczona do JPEG/PNG
z opcjonalnym hashem 40 hex z PICS; brak metadanych używa legacy library_600x900.jpg.
Żadnych przekierowań, ciasteczek ani tokenów Steam w żądaniu CDN. Limit 1 MiB,
3500 ms, dwie operacje naraz, LRU 32 wpisy / 8 MiB, braki przez 30 s.
Publiczne metadane 440 i 570 oraz oba warianty ścieżek sprawdzono 2026-10-22;
oba zwróciły JPEG 200. Nie odczytywano do tego prywatnej listy użytkownika.

PS5: osobny klient HTTPS i wątek obrazów; główny klient QR/katalogu pracuje
niezależnie. Po zatrzymaniu fokusu na 180 ms pobierana jest wybrana okładka.
Cache RAM: 12 wpisów LRU, maksymalnie 2 332 800 bajtów pikseli 180×270 RGB32.
Jedna kopia dla renderera ma 194 400 bajtów. Dekoder stb_image ograniczony do
JPEG/PNG, obrazy do 1200×1800, pionowe proporcje 1:1–1:3, 24 MiB alokacji.
Dekodery serializuje mutex, ponieważ natywny runtime nie udostępnia emulowanego TLS.
Cały obraz dopasowuje się w proporcji do pola; przezroczystość składa na tle UI.

Wpis cache jest kluczowany AppID; nieudany obraz jest oznaczony przez 30 s.
Spóźniony obraz trafia wyłącznie pod swoje AppID. Zmiana właściciela lub utrata
aktywnej sesji czyści cache i unieważnia odpowiedzi w locie. UI dodatkowo
sprawdza AppID przed narysowaniem. Grafika zastępcza jest rysowana kodem.
Logi zawierają jedynie wynik operacji, bez AppID, nazw, adresów obrazów i pikseli.

## Ocena po renderowaniu

Obejrzano syntetyczne ekrany gotowej okładki i jej braku. Po ocenie przesunięto
nazwy w prawo, aby pasek zaznaczenia nie dotykał pierwszej litery. Lista zachowuje
kolumny typu i czasu, osiem wierszy oraz bezpieczne marginesy TV. Obrazy podglądu
są syntetyczne; nie zapisujemy zrzutów prywatnej biblioteki.

## Weryfikacja na Macu

Chroniony handler HTTPS i rzeczywisty klient C pod ASan/UBSan: dekodowanie PNG/JPEG,
trafienie cache bez nowego żądania, LRU 12 wpisów, negatywny cache, uszkodzony obraz,
zły nonce, za duża deklarowana odpowiedź, spóźniona odpowiedź przy innym zaznaczeniu
i czyszczenie wraz z unieważnieniem operacji po wylogowaniu. Główny klient sesji
pozostaje aktywny. Renderer odmawia narysowania okładki o innym AppID i zachowuje
granice bufora w każdym stanie oraz po rozłączeniu pada.

Dodatkowe testy dekodera obejmują ogromne wymiary, nieobsługiwany format,
limit bajtów i wielokrotne błędy przeplatane poprawnym odczytem. Serwis sprawdza
PICS, stały URL, brak przekierowań i poświadczeń CDN, ograniczenia strumienia,
LRU, TTL oraz bramkę parowania/uprawnień przed dostępem do obrazu.

Odbiór sprzętowy i archiwum opisuje raport.

## Okładki w pełnej jakości (2026-10-25)

Miniatury 180×270 zostają dla siatki biblioteki. Ekran szczegółów (420×630), karuzela Start (300×450) i tło
szczegółów (hero 960×310) dostają osobne obrazy z publicznych zasobów Steam — bez serwisów zewnętrznych,
bez poświadczeń w żądaniu, tylko `shared.fastly.steamstatic.com/store_item_assets/steam/apps/<appid>/…`.

**Klient obrazów** (`network_large_update` / `network_large_take`, `src/network_client.h`): jeden wybór
(AppID, rodzaj), opóźnienie jak dla miniatur (180 ms), własny tryb zadania (20) w tym samym, jednym gnieździe
zadań wątku „images”. Kolejność źródeł okładki: `library_600x900_2x.jpg` (1200×1800) → `library_600x900.jpg`
→ ścieżka z PICS (`<hash>/library_600x900_2x.jpg`, potem `<hash>/library_600x900.jpg`); tło: `library_hero.jpg`
(1920×620). 404/410 przechodzi do następnego źródła, każdy inny błąd kończy próbę. Limit odpowiedzi 2 MiB.
Gotowy obraz jest przekazywany raz (własność pikseli przechodzi na wywołującego); błąd — „niedostępna” przez
30 s dla tej pary, interfejs dalej pokazuje miniaturę. Zmiana właściciela (wylogowanie, inne konto) czyści
wybór i unieważnia zadanie w locie; spóźniony wynik nigdy nie trafia do następnego konta.

**Skalowanie** (`cover_image_decode_kind`, `cover_image_resample`): dopasowanie całego obrazu (bez kadrowania),
pasy w kolorze tła; zmniejszanie dokładnym filtrem powierzchniowym (średnia pola z wagami ułamkowymi pikseli
brzegowych — test porównuje z obliczeniem w liczbach wymiernych, różnica ≤ 1), powiększanie dwuliniowe. Ten
sam filtr ma teraz miniatura siatki (wcześniej najbliższy sąsiad). JPEG i PNG bez przezroczystości są
dekodowane do RGB (o ¼ mniej pamięci dekodera), PNG z alfą do RGBA i składane na tle `#172638`.
Okładka 420×630 jest „matrycą”: karuzela 300×450 powstaje z niej (`cover_image_resample`) bez ponownego
pobierania ani dekodowania.

**Dysk** (`cover_cache_load_kind` / `cover_cache_save_kind_if`): osobne indeksy i sloty, ten sam format
rekordu i kontrole co miniatury (klucz pamięci, skrót pikseli, LRU, brak dowiązań, ponowna autoryzacja zapisu pod
blokadą `cover-cache.lock`). Od 2026-10-28 wylogowanie **nie** czyści okładek (sekcja „Okładki na dysku”); usuwa je tylko
„Wyczyść cache” (`cover_cache_clear_all`, wszystkie trzy pamięci każdego dostawcy razem z plikami `*.tmp`).

**Duplikaty w indeksie** (O6, `docs/research/PEERS_2026-12-12.md`): każdy odczyt indeksu sprawdza, czy żaden identyfikator
nie powtarza się w dwóch slotach. Wcześniejsze wersje porównywały każdą parę (523 776 porównań przy 1024 slotach),
1.4.3 miała tablicę mieszającą z próbkowaniem liniowym (szybka, ale ułożone złośliwie identyfikatory, wspólne 11 niskich
bitów, tworzą jeden łańcuch próbek: 430 µs; do tego własna alokacja, która przy braku pamięci dawała -1). Od 1.4.4
identyfikatory zajętych slotów trafiają do lokalnej tablicy 4 KiB (wątki okładek mają stos ≥ 512 KiB), są sortowane
własnym sortowaniem przez kopcowanie (bez alokacji i bez libc, O(n log n) dla dowolnej zawartości, najwyżej 1024 wpisy)
i porównywane parami sąsiednimi. Indeks przyjmowany i odrzucany jest dokładnie tak samo jak wcześniej (test różnicowy
`tests/cover_index_diff_harness.c`, także przez `load_index`: odrzucony plik zostawia pusty indeks z kluczem publicznym).
Ponieważ odczyt nie alokuje już nic poza buforem pliku, przy braku pamięci zwraca 0/-2 tam, gdzie tablica mieszająca
z 1.4.3 mogła zwrócić -1 (zamierzone). Zapis rezerwuje bufor indeksu przed podmianą pliku obrazu, więc brak pamięci
nie zostawia starego indeksu wskazującego nowy obraz. Pomiar na Macu (`-O2`, pełny indeks 1024 slotów): wobec porównywania par samo sprawdzenie
duplikatów 64 µs → 15 µs (najgorszy kształt danych 17 µs), cały odczyt indeksu 335 µs → 173 µs (resztę zajmuje SHA-256 pliku);
wobec tablicy mieszającej 1.4.3 zysk jest tylko w łańcuchu próbek (pomiar najgorszego przypadku: 432 µs → 15 µs) — przy
zwykłych identyfikatorach sprawdzenie trwa dłużej (0,8 µs → 15 µs), a cały odczyt 158 µs → 173 µs (cena gwarantowanej granicy).

Adresy okładek Epic zapisuje każda synchronizacja w prywatnym pliku `epic-art.bin` (związany z kontem skrótem, bez
identyfikatora konta, z sumą kontrolną); po starcie z biblioteką z cache adresy są wczytywane z niego, więc brakujące
okładki pobierają się bez ręcznej synchronizacji. Wylogowanie z Epic i „Wyczyść cache” usuwają plik. Opis: [LIBRARY_PROVIDERS.md](LIBRARY_PROVIDERS.md).

| Pamięć dyskowa | Pliki | Rozmiar slotu | Razem |
| --- | --- | --- | --- |
| miniatury 180×270 (od 2026-10-27: 1024 na dostawcę, wcześniej 256; stary indeks 256 czytany i poszerzany przy zapisie) | `cover-index.bin`, `cover-000…1023.bin` (Epic: `epic-cover-*`) | 194 496 B | 1024 × = 199,2 MB (~190 MiB) na dostawcę |
| matryce 420×630 | `cover-large-index.bin`, `cover-large-00…23.bin` | 1 058 496 B | 24 × = 25,4 MB |
| tła 960×310 | `cover-hero-index.bin`, `cover-hero-0…7.bin` | 1 190 496 B | 8 × = 9,5 MB |

**Pamięć RAM (rachunek dla minimalnego budżetu 64 MiB; od 2026-10-25 budżet rośnie do 512 MiB — sekcja „Pamięć i szybkość”)** — piksele 0x00RRGGBB, 4 B/piksel:

| Pozycja | Bajty |
| --- | --- |
| okładka szczegółów 420×630 | 1 058 400 |
| okładka karuzeli 300×450 | 540 000 |
| tło hero 960×310 | 1 190 400 |
| zadanie z dysku (bufor rekordu + matryca + indeks) | ≈ 2,13 MB chwilowo |
| zadanie z sieci: odpowiedź ≤ 2 MiB + matryca 1,06 MB + szczyt dekodera | ≤ 19,4 MB chwilowo (JPEG progresywny) |
| skalowanie (bufory wierszy) | < 16 KB |

Szczyt alokatora dekodera stb (`cover_image_stats`, zmierzone na hoście, `tests/test_cover_image.py`):
JPEG 1200×1800 4:2:0 bazowy 9 756 623 B, progresywny 16 265 468 B, PNG RGB 1200×1800 12 969 000 B,
JPEG 1920×620 (hero) 5 392 703 B; PNG RGBA 1200×1800 szacunkowo ≈ 17,3 MB. Limit dekodera pozostaje 24 MiB,
a dekodowania są szeregowane mutexem — jednocześnie trwa co najwyżej jeden szczyt (miniatury i duże okładki
dzielą wątek „images”). Przy budżecie: ramka 8,3 MB + UI ≈ 3,75 MB + sloty miniatur mostu ≤ 6,2 MB +
RAM-cache miniatur 16 × 194 400 B = 3,1 MB + biblioteka (20 000 gier, w trakcie odświeżania podwójnie)
≈ 14 MB + dekoder ≤ 16,3 MB + odpowiedź 2 MiB zostaje ≈ 10 MB zapasu na kopie dużych okładek w moście
(np. 6 × 1,06 MB = 6,35 MB) i tło hero (1,19 MB). Pobieranie gier (menedżer) zmniejsza sloty jak dotąd.

**Most UI i ekrany** (`ui_bridge_large_covers`, `ui_view_large_covers`, `docs/UI_2.md` §5): lista życzeń co klatkę —
okładka szczegółów (420×630) i tło hero gry na ekranie szczegółów (także pod oknem dialogowym), potem karta karuzeli z
fokusem i widoczne karty (300×450). Miniatura ma pierwszeństwo: gdy w moście czeka jeszcze miniatura, duża okładka nie
jest wybierana (jedno gniazdo zadań wątku „images”), więc siatka nigdy nie czeka na duży obraz. Gotowe piksele przechodzą
na własność mostu (bez kopii) do LRU **8 slotów** ograniczonego bajtami: **7 MiB** (`UI_LARGE_BYTES`; życzenia jednej
klatki to najwyżej 1 058 400 + 1 190 400 + 6 × 540 000 = 5 488 800 B), a gdy menedżer pobierania pracuje — **3 MiB**
(`UI_LARGE_BYTES_DOWNLOADING`: szczegóły + hero + jedna karta; nadmiar niechciany w tej klatce jest zwalniany od razu).
Duża okładka jest zamawiana tylko wtedy, gdy zmieści się w limicie bez wyrzucania chcianych. Bufor złego rozmiaru jest
odrzucany; brak odpowiedzi przez 15 s albo „niedostępna” → ponowna próba po 30 s, a do tego czasu ekran pokazuje
miniaturę (powiększaną dwuliniowo). Zmiana konta / wylogowanie czyści sloty; licznik pamięci wraca do 0 (test
`test_large_covers_priority_bounds_retry_timeout_and_owner_change`). Ekrany: szczegóły rysują 420×630 w polu 420×630
(1:1), karuzela 300×450 (fokus ×1,06), a hero 960×310 rozciągnięte na 1920×620 u góry ekranu szczegółów z przezroczystością
0,28 → 0 (gradient pionowy, tekst pozostaje czytelny). Złote obrazy `details-hd`, `start-carousel-hd`.

**Rachunek pamięci w najgorszym przypadku przy minimalnym budżecie** (64 MiB = 67,1 MB — tyle dostaje aplikacja, gdy zapytanie o pamięć konsoli zawiedzie): ramka 8,29 MB + UI (atlas, listy) 3,75 MB + sloty miniatur
mostu 32 × 194 400 B = 6,22 MB + RAM-cache miniatur klienta 16 × 194 400 B = 3,11 MB + biblioteka 20 000 gier w trakcie
odświeżania ≈ 14 MB + szczyt dekodera (JPEG progresywny 1200×1800) 16,27 MB + odpowiedź 2,10 MB + matryca 1,06 MB +
karuzela pochodna 0,54 MB + duże okładki mostu 7,34 MB = **62,7 MB**, czyli ≈ 4,4 MB zapasu nawet przy wszystkim naraz.
W trakcie pobierania duże okładki mają ≤ 3,15 MB, a RAM-cache miniatur klienta jest zmniejszany przez menedżer jak dotąd,
co zwalnia > 4 MB dla potoków pobierania. Dekodowanie i duże okładki nie zmieniają stałego zużycia siatki.

**Diagnostyka** (bez AppID, ścieżek i adresów): `steam.result` 30 = trafienie dysku (0/1), 35 = indeks źródła
(0 = 2x, 1 = 1x, 2/3 = ścieżki PICS; tło 0), 31 brak uprawnienia, 32 pamięć, 33 pobranie (`-STEAM_IO_*`),
34 dekodowanie, 36/37 powód i identyfikator błędu stb; `cover.result` jak dla miniatur.

## Pamięć i szybkość (2026-10-25)

Użytkownik woli szybkość od oszczędzania pamięci. Budżet zarządzanych buforów (`src/memory_budget.c`) nie jest już stałe
64 MiB: przy starcie natywnej aplikacji `memory_budget_probe` pyta system o wolną pamięć elastyczną tytułu
(`sceKernelAvailableFlexibleMemorySize`, z niej korzystają zarówno bloki `mmap` ≥ 64 KiB, jak i sterta libc z mbedTLS i cJSON)
i wybiera `(wolne − 160 MiB) × 3/4`, w dół do 16 MiB, w zakresie **64–512 MiB** (64 MiB, gdy zapytanie zawiedzie). Próba
sondy RetroArch na tej samej konsoli: 448 MiB skonfigurowane, 403 MiB wolne → **176 MiB**. Wybór trafia do logu jako
`ui.renderer` 20 (budżet w MiB), 21 (wolna pamięć elastyczna w MiB, −1 = błąd zapytania), 22 (skonfigurowana w MiB).
Pamięć bezpośrednia (12 GiB) nie jest używana dla tych buforów — ta droga nie była sprawdzona na tym tytule.

Pamięci podręczne rosną z budżetem (`memory_share`: podstawa + (budżet − 64 MiB) × udział, z limitem; przy 64 MiB każda ma
dawny rozmiar):

| Pamięć | 64 MiB | 176 MiB | 512 MiB | Udział / limit |
| --- | --- | --- | --- | --- |
| sloty miniatur mostu (`ui_bridge_cover_slots`, tekstury 180×270) | 32 (6,2 MB) | 204 (39,7 MB) | 640 (124,4 MB) | 2/7, ≤ 128 MiB, tabela 640 |
| duże okładki mostu (`UI_LARGE_BYTES`, 64 sloty) | 7 MiB | 23 MiB | 64 MiB | 1/7 |
| … w trakcie pobierania (`UI_LARGE_BYTES_DOWNLOADING`) | 3 MiB | 11 MiB | 32 MiB | 1/14 |
| bufory fragmentów pobierania (`DOWNLOAD_BUFFER_BUDGET`) | 16 MiB | 32 MiB | 64 MiB | 1/7 |
| zapas dla UI/dekodera przy pobieraniu (`DL_MEMORY_RESERVE`) | 8 MiB | 16 MiB | 40 MiB | 1/14 |

Rachunek przy 176 MiB (184,5 MB) w najgorszym przypadku: ramka 8,3 MB + UI 3,75 MB + miniatury mostu 39,7 MB + RAM-cache
miniatur klienta 16 × 194 400 B = 3,1 MB + biblioteka 20 000 gier w trakcie odświeżania ≈ 14 MB + szczyt dekodera 16,3 MB
+ odpowiedź własnej okładki ≤ 4,2 MB + matryca i miniatura 1,25 MB = 90,6 MB, do tego bez pobierania duże okładki 24,1 MB
(**≈ 115 MB**), a w trakcie pobierania duże okładki 11,5 MB + bufory fragmentów 33,6 MB (**≈ 136 MB**; zapas 16,8 MB liczony
przez menedżer zostaje wolny). Przy 512 MiB (536,9 MB): ≈ 242 MB bez pobierania, ≈ 276 MB w trakcie.

Prefetch (`src/ui_screens.c`): okno biblioteki obejmuje widoczne wiersze oraz **stronę przed i po** (`UI_WINDOW_MAX` 96), lista
życzeń miniatur (`UI_COVER_WANT_MAX` 192) idzie: fokus, widoczne wiersze, następna strona, poprzednia strona, wszystkie karty
karuzeli; duże okładki: karuzela (widoczne ± jedna karta) i **okładka szczegółów gry pod fokusem siatki** (ekran szczegółów
otwiera się od razu z nią; na końcu listy, więc miniatury mają pierwszeństwo). Opóźnienie 180 ms (`network_cover_update`)
dotyczy już tylko zmiany wyboru, gdy poprzednia okładka jeszcze się nie skończyła — kolejka prefetchu (poprzednia gotowa albo
„niedostępna”) idzie bez przerw. Pobieranie gier: do 16 połączeń CDN (`DOWNLOAD_CONNECTIONS`, było 8), 8 wątków przetwarzania
(było 4), kolejka 256 fragmentów (`DL_TODO`, było 64). Limit dekodera stb (24 MiB) bez zmian — największy zmierzony szczyt
to 16,3 MB (JPEG progresywny 1200×1800), a PNG RGBA 1920×1920 własnej okładki ≈ 14,7 MB obrazu + bufory wierszy mieści się
w nim. Bufory odświeżania biblioteki są dopasowane do liczby gier (do 20 000) i nie wymagały zmian.

Licznik zarządzanej pamięci nadal wraca do 0 przy zamknięciu (`perf.released`), a walidator `perf.memory`/`perf.released`
(`scripts/diagnostics.py`) przyjmuje wartości do 512 MiB.

## Własna okładka (2026-10-25)

Szczegóły gry → **Okładka…** (`NAV_COVER`) pokazuje pasek kart (6 na ekranie, ✕ wybiera, ←/→ albo ↑/↓ przesuwa, ○ wraca):

1. **Grafiki Steam tej gry** (publiczny CDN, bez poświadczeń, `shared.fastly.steamstatic.com/store_item_assets/steam/apps/<appid>/…`):
   `library_600x900_2x.jpg` („Okładka 2x”), `library_600x900.jpg` („Okładka”), ścieżka kapsuły z PICS, gdy różna („Okładka
   sklepu”), `header.jpg` („Nagłówek”), `capsule_616x353.jpg` („Kapsuła pozioma”), `library_hero.jpg` („Grafika tła”).
   Brak zasobu (404) → karta „brak grafiki”.
2. **SteamGridDB** — gdy w Ustawieniach zapisano darmowy klucz API: `GET https://www.steamgriddb.com/api/v2/grids/steam/<appid>?dimensions=600x900,342x482,660x930&types=static&mimes=image/png,image/jpeg&nsfw=false&humor=false`
   z `Authorization: Bearer <klucz>`; klient (`src/steamgriddb.c`) i tak odrzuca wpisy animowane, nsfw, humor, epilepsy,
   WebP, poziome i adresy spoza `https://cdn2.steamgriddb.com/grid|thumb/<32 hex>.<png|jpg>` (oba hosty sprawdzone
   2026-10-25: odpowiedź 200 bez przekierowań, certyfikat Google Trust Services WE1 → GTS Root R4 z pakietu Mozilli
   w `steam_roots.h`). Podgląd karty to `thumb` (≤ 1 MiB) — bez klucza w żądaniu; pełny obraz pobiera się raz, przy wyborze
   (≤ 4 MiB, sygnatura JPEG/PNG, APNG odrzucany). Klucz 401/403 → „SteamGridDB odrzucił klucz”, błąd sieci → tylko grafiki Steam.
3. **„Przywróć okładkę Steam”** — ostatnia karta, gdy gra ma własną okładkę.

**Wybór** (`network_cover_apply`, zadanie 22 wątku „images”): pobranie, dekodowanie `cover_image_decode_any` (dowolna
orientacja do 1920×1920, boki ≤ 4:1, dopasowanie bez kadrowania na tle `#172638` — poziomy nagłówek staje się pasem
w pionowej ramce) do matrycy 420×630 i miniatury 180×270, zapis obu w pamięciach dyskowych właściciela, zapis wyboru
(`src/cover_choice.c`: `<katalog prywatny>/cover-choices.bin`, PrivateStore 0600, wpisy `<appid> <źródło> <ścieżka|URL>`,
≤ 1024 gier) i podmiana miniatury w RAM; most dostaje licznik zmian (`network_cover_apply_state`) i zrzuca sloty tej gry,
więc siatka, karuzela i szczegóły od razu pokazują nową okładkę. Gdy wybór istnieje, zwykłe zadania miniatur i matrycy przy
braku wpisu na dysku pobierają **wybraną** grafikę zamiast domyślnej (tło hero zostaje ze Steam). Przywrócenie pobiera
domyślne grafiki Steam tak jak zwykłe zadania i dopiero po sukcesie usuwa wybór.

**Własność i wylogowanie:** wybory **przetrwają wylogowanie** (decyzja użytkownika, 2026-10-25): wylogowanie czyści tylko
pamięci okładek, a wybraną okładkę pobiera się ponownie z zapisanego odnośnika. **Klucz SteamGridDB też zostaje** — to klucz użytkownika SteamGridDB, nie dane konta
Steam (`steamgriddb-key.bin` w katalogu prywatnym: rekord 76 B, PrivateStore 0600, „Usuń klucz” = □ na wierszu w Ustawieniach).
Klucz wpisuje się klawiaturą ekranową (`UI_PTEXT_SGDB_KEY`, 16–64 liter/cyfr), przechodzi do wątku mostu tylko na czas zapisu
(bufory czyszczone), model zna wyłącznie „Zapisany / Brak”; nigdy nie trafia do logów ani diagnostyki, a bufor żądania
z nagłówkiem `Authorization` jest czyszczony po wysłaniu.

**Diagnostyka** (bez AppID, ścieżek, adresów i klucza): `steam.result` 38 = wynik listy SteamGridDB (0 ok, inaczej
−`STEAM_IO_*` albo 20 klucz / 21 odpowiedź), 39 = wybór/przywrócenie nieudane (−`STEAM_IO_*`), 40 = wybór zapisany
(źródło: 0 Steam domyślny, 1 zasób Steam, 2 SteamGridDB); `cover.result` jak dla miniatur.

**Testy:** `tests/test_steamgriddb.py` (20: parser, walidatory, magazyn klucza 0600, lokalny serwer TLS z testowym CA dla obu
przypiętych hostów, nagłówki, statusy, limity, sygnatury, anulowanie, zły certyfikat), `tests/test_cover_choice.py` (kodek,
walidacja, magazyn, wylogowanie, limit), `tests/test_native_adapter.py` (lista, podglądy, wybór SteamGridDB i Steam, wybór bez
wpisu na dysku, przywrócenie, odrzucony/brak klucza, gra spoza biblioteki), `tests/test_cover_image.py`
(`test_chosen_cover_any_orientation_is_fitted_and_bounded`), `tests/test_app_shell.py` (scenariusz 74), most
(`test_console_glue_download_manager_and_catalog_window_api`), złote obrazy `cover-pick`, `cover-pick-nokey`,
`cover-pick-loading`, `settings-sgdb`, `text-sgdb-key`.

## Okładki na dysku, równoległe pobieranie, „Pobierz wszystkie okładki”, „Wyczyść cache” (2026-10-28)

Backlog: „Okładki trwale na dysku, Epic i Steam”, „Okładki zostają w cache po wylogowaniu”, „Ustawienia: Pobierz wszystkie
okładki”, „Ustawienia: Wyczyść cache”. Zaimplementowane na hoście; próby PS5 — niżej.

### Okładki na dysku

- Okładki (miniatury 180×270, matryce 420×630, tła 960×310) to **publiczne grafiki gier**. Zostają w pamięci dyskowej
  niezależnie od wylogowania i zmiany konta, dla każdego dostawcy (Steam: tryb 18 i stan 8 sesji; Epic: `do_logout`). Ręczne
  wybory okładek zostawały już wcześniej.
- **Klucz pamięci**: pliki dostawcy (przedrostek `<klucz>-`, sekcja „Cache per dostawca” w LIBRARY_PROVIDERS.md) mają jeden
  klucz zapisany w indeksie i w nagłówku każdego obrazu. Nowy indeks dostaje SHA-256(`<klucz>:public`), czyli **żadnego
  konta**. Indeks z wcześniejszej wersji zachowuje swój klucz (SHA-256 SteamID / `epic:`+konto), a nowe wpisy do niego
  dołączają — wcześniej pobrane okładki zostają ważne bez migracji.
- **Odczyt nie wymaga konta** (`owner` ignorowany, może być NULL). Zainstalowana gra wylogowanego dostawcy ma więc okładkę
  i miniaturę z dysku. Klient obrazów przyjmuje każdy poprawny identyfikator gry (`cover_allowed_locked`). Pobieranie
  z sieci i zapis nadal wymagają konta dostawcy (`native_cover_authorized`, ponowna autoryzacja pod blokadą). Picker
  i zastosowanie wyboru — jak dotąd tylko przy znanym koncie (`cover_fetch_allowed_locked`).
- **Prywatność:** pamięć jest w katalogu prywatnym aplikacji (0600). Po zmianie konta pokazujemy wyłącznie okładki gier
  z biblioteki bieżącego konta — UI pyta tylko o swoje identyfikatory. Obecność okładki mówi najwyżej tyle, że gra była
  kiedyś w którejś bibliotece na tej konsoli. To ten sam poziom co pliki zainstalowanych gier. Nie ma tu tokenów ani
  identyfikatora konta jawnym tekstem.
- **Bez wygasania:** wpis nie przedawnia się (wcześniej po 30 dniach). Pobrany raz jest czytany z dysku przy każdym starcie.
  Odświeżenie: nowy wybór okładki albo „Wyczyść cache”. Limity bez zmian: 1024 miniatury, 24 matryce i 8 teł na dostawcę,
  LRU.

### Równoległe pobieranie (`network_cover_prefetch`)

- Klient obrazów ma `NETWORK_COVER_FETCHERS` = 4 wątki pobierające (start przy pierwszym użyciu, stos 1 MiB). Działają
  obok wątku zadań, który dalej obsługuje wybraną okładkę, duże okładki i picker.
- UI przekazuje listę brakujących okładek w kolejności: najpierw widoczne wiersze, potem strony z wyprzedzeniem (do
  `NETWORK_PREFETCH_MAX` = 64 i nie więcej niż slotów RAM). Wątki ładują je z dysku, a brakujące pobierają i zapisują na
  dysk, po kilka naraz, do slotów RAM. Kolejne `network_cover_update`/`network_cover_view` dostają gotowy obraz od razu.
- Nic nie jest pobierane dwa razy. Identyfikatora, który obrabia wątek pobierający, nie uruchamia zadanie miniatury, i na
  odwrót. Porażka wątku pobierającego (`fresh`) liczy się jako próba tej wizyty: wejście na wiersz nie ponawia od razu.
- Dotyczy Steam i Epic. Brakujące okładki Epic pobierają się także po starcie z cache, bez synchronizacji — adresy są
  w `epic-art.bin`.

### „Pobierz wszystkie okładki” (`network_cover_fetch_all`)

- Obejmuje wszystkie gry (`app_type` 0) z używalnej biblioteki zbiorczej: każdy zalogowany dostawca, Steam także offline
  (7). Pobiera tylko miniatury, bo pamięci matryc i teł to małe LRU. Działa w tle na wątkach pobierających, po liście
  widocznych. Najpierw jednym odczytem indeksu na dostawcę (`cover_cache_list`) odlicza okładki, które już są na dysku.
- Na jednego dostawcę bierze najwyżej `COVER_DISK_SLOTS` gier — reszta wypychałaby własne okładki (`skipped`).
- Postęp: `network_cover_fetch_status` → `{state, total, done, failed, skipped}`, procent = (done+failed)/total. Przerywają:
  `network_cover_fetch_cancel`, zmiana konta (zalogowanie, wylogowanie) i „Wyczyść cache”.
- Diagnostyka (tylko liczby): `steam.result` 41 = okładki obecne po przebiegu, 42 = nieudane.

### „Wyczyść cache” (`network_cache_clear` + `EPIC_CMD_CLEAR_CACHE`)

- Na wątku pobierającym: zrzuca okładki w RAM i bieżące pobieranie, przerywa „Pobierz wszystkie okładki”, potem usuwa pamięci
  okładek wszystkich dostawców (`cover_cache_clear_all`) i pliki metadanych wszystkich dostawców
  (`metadata_cache_clear_all`). Stan: `network_cache_clear_state` → `NET_CLEAR_{RUNNING,DONE,FAILED}` i errno. Diagnostyka:
  `steam.result` 43 z kodem błędu (0 = OK).
- Epic osobno: `epic_account_command(EPIC_CMD_CLEAR_CACHE)` usuwa odpowiedzi katalogu (`epic-catalog.bin`), `epic-art.bin`
  i `metadata-epic.bin`. Wynik: `epic_account_cache_clear_state`, diagnostyka `epic.library` 14.
- Usuwa też zapamiętane decyzje automatycznych okładek SteamGridDB (`sgdb-matches.bin`, sekcja niżej) — gry szukane są ponownie.
- **Zostają:** sesje kont, wybory okładek (`cover-choices.bin`), klucz SteamGridDB, tytuły zainstalowanych gier
  (`titles.bin`), zainstalowane gry i ich rekordy, fakty instalacji Epic (`epic-games.bin`). Biblioteki w RAM działają
  do następnego startu. Start bez pliku biblioteki synchronizuje ją ponownie (Epic: `sync_wanted = !part_count`).

### Testy (host)

`tests/test_cover_cache.py` (odczyt dowolnego konta i bez konta, brak wygasania, indeks z kluczem konta z wcześniejszej
wersji, `cover_cache_clear_all`, `cover_cache_list`, test różnicowy sprawdzania duplikatów indeksu na 9000 losowych
i uszkodzonych indeksach z ASan/UBSan), `tests/test_native_adapter.py` (okładki po wylogowaniu Steam i Epic
z dysku bez żądania; 32 okładki na 4 wątkach, w locie naraz 2–5, czas < ⅔ szeregowego; porażka bez natychmiastowego
ponowienia; „Pobierz wszystkie”: 360 gier, zapisane bez żądania, drugi przebieg bez żądań, przerwanie; „Wyczyść cache”
z zachowaniem wyborów; licznik pamięci 0), `tests/test_epic_account.py` (okładki Epic po wylogowaniu,
`EPIC_CMD_CLEAR_CACHE`).

## SteamGridDB dla gier spoza Steam (2026-10-29)

Wcześniej SteamGridDB działał tylko dla gier Steam i gier lokalnych z Steam AppID (`/api/v2/grids/steam/<appid>`). Okładki
GOG z API to poziome logo, okładki Epic są źle kadrowane do kafelka 600×900, a gra lokalna bez dopasowania nie ma żadnej.
Zakres (decyzja użytkownika): **ręcznie i automatycznie**. Zaimplementowane na hoście; próby PS5 — S1–S5 niżej.

### Ręcznie: „Okładka…” każdej gry (`native_pick_list`)

- **Steam bez zmian.** Gra lokalna **z** Steam AppID — jak dotąd lista po AppID.
- **Epic, GOG, gra lokalna bez AppID** (i każda gra spoza Steam po „Szukaj inną nazwą…”), gdy zapisano klucz:
  1. `GET https://www.steamgriddb.com/api/v2/search/autocomplete/<tytuł, percent-encoding UTF-8>` z `Authorization: Bearer
     <klucz>` (`sgdb_search`, odpowiedź ≤ 256 KiB, cJSON z budżetem pamięci, do 16 wyników, nazwy ≤ 127 B bez znaków
     sterujących). Tytuł: nazwa z katalogu albo z `titles.bin` (`network_title_lookup` przez `network_cover_titles`; gra
     lokalna — jej nazwa w bibliotece, także po „Zmień nazwę…”).
  2. Wybór gry: pierwszy wynik o **znormalizowanej** nazwie równej tytułowi, a gdy takiego nie ma — pierwszy wynik
     (`sgdb_match_pick`). Normalizacja (`sgdb_normalize`): litery ASCII małe, cyfry, `&` → `and`, reszta ASCII (spacje,
     interpunkcja) pomijana, pomijane też ™ ® ©, twarda spacja i typograficzne cudzysłowy/myślniki; inne znaki UTF-8 bez
     zmian (np. „ŻÓŁW” ≠ „żółw”).
  3. `GET /api/v2/grids/game/<id SteamGridDB>` z tym samym zapytaniem co dla Steam (600x900/342x482/660x930, static,
     png/jpeg, bez nsfw/humor) i tym samym parserem/filtrem (`sgdb_grids_game`); podglądy i pełny obraz z przypiętego
     `cdn2.steamgriddb.com` bez klucza — jak dotąd.
- Karty: najpierw grafiki platformy (podpis „Epic Games” / „GOG” / „Instalacja lokalna”), potem siatki SteamGridDB, potem
  **„Przywróć domyślną okładkę”** (dla Steam dalej „Przywróć okładkę Steam”) i na końcu **„Szukaj inną nazwą…”** (tylko gra
  spoza Steam, zapisany klucz, lista wczytana). Wiersz stanu pod paskiem:
  - „SteamGridDB: okładki gry »<nazwa>«.” / „SteamGridDB: gra »<nazwa>« nie ma pionowych okładek.” — nazwa dopasowanej gry
    SteamGridDB (pokazywana, nigdy logowana), żeby złe dopasowanie było widać;
  - „SteamGridDB nie znalazł gry o tej nazwie — wybierz »Szukaj inną nazwą…«.” (brak wyników albo gra bez tytułu);
  - „SteamGridDB ogranicza liczbę zapytań — spróbuj za chwilę.” (429);
  - „SteamGridDB jest teraz niedostępny — pokazano tylko grafiki platformy gry.” (błąd sieci, gra spoza Steam);
  - bez klucza: „SteamGridDB: dodaj darmowy klucz w Ustawieniach, aby zobaczyć okładki społeczności.” (teraz także dla Epic/GOG).
- **„Szukaj inną nazwą…”** otwiera klawiaturę (`UI_PTEXT_SGDB_QUERY`, nagłówek „Szukaj okładek inną nazwą”, podpowiedź „Nazwa
  gry w SteamGridDB, najlepiej angielska. Działa do zamknięcia aplikacji.”, wstępnie ostatnia wpisana nazwa albo nazwa gry,
  1–100 B). Picker zostaje otwarty pod klawiaturą; ✕ „Zapisz” → `network_cover_pick_query` → lista od nowa z wpisaną nazwą
  (zastępuje część SteamGridDB, grafiki platformy zostają). Nazwa jest **tylko w RAM** i tylko dla jednej gry (następna gra
  ją zastępuje); nie trafia na dysk ani do logów.
- Wybór siatki działa jak dotąd (`cover-choices.bin`, źródło 2) — dla gier Epic/GOG/lokalnych też.

### Automatycznie: „Okładki SteamGridDB dla GOG i Epic” (Ustawienia)

- Wiersz po „Synchronizuj biblioteki przy starcie”: „Okładki SteamGridDB dla GOG i Epic” — „Nie” / „Tak” / „Tak — brak
  klucza”. Opis: „Gry GOG i Epic Games bez wybranej okładki dostają pionową okładkę z SteamGridDB (najwyżej ocenioną), gdy
  wyszukanie po tytule daje jednoznaczny wynik. W innym razie zostaje okładka platformy.” Zapis w `ui-prefs.bin` **v4**
  (bajt 19: bit 0 synchronizacja przy starcie, bit 1 to ustawienie; plik v4 powstaje tylko przy włączonym ustawieniu, więc
  starsze wersje dalej czytają plik bez niego). Domyślnie wyłączone.
- Włączone: dla gry GOG/Epic **bez wyboru gracza** (`cover_choice_get` = brak) miniatura (wątki pobierające, zadanie miniatury,
  „Pobierz wszystkie okładki”) i matryca szczegółów biorą `auto_cover` przed pamięcią dyskową:
  1. decyzja z `sgdb-matches.bin`; brak decyzji (albo negatywna starsza niż 7 dni) → wyszukanie jak wyżej, ale **ściśle**:
     dokładnie jeden wynik o znormalizowanej nazwie równej tytułowi (`SGDB_FIND_EXACT`); 0 takich (`INEXACT`/`NONE`) albo
     ≥ 2 (`AMBIGUOUS`) → decyzja negatywna, zostaje okładka platformy;
  2. trafienie → lista siatek tej gry, **najwyżej oceniona** (`score`, przy remisie kolejność serwera; **UNVERIFIED**:
     znaczenie `score` w odpowiedzi API) → decyzja pozytywna (id gry SteamGridDB + skrót adresu siatki);
  3. obraz pobierany raz (≤ 4 MiB, bez klucza), dekodowany do **obu** rozmiarów (miniatura i matryca), zapis w pamięciach
     dyskowych, bity „zastosowano” w decyzji. Kolejne wizyty i restarty czytają dysk bez żądań.
- Błąd sieci, 401/403, 429, brak tytułu/klucza → **bez decyzji** (spróbuje przy następnym pobraniu), okładka platformy.
  Usunięta siatka (404 z cdn2) → decyzja negatywna na godzinę, okładka platformy, potem nowe wyszukanie.
- **Wybór gracza zawsze wygrywa**: gra z `cover-choices.bin` nie jest wyszukiwana ani ruszana; zastosowanie wyboru zeruje bity
  „zastosowano”. „Przywróć domyślną okładkę” przy włączonym ustawieniu i znalezionej siatce przywraca **tę siatkę**.
- **Wyłączenie** wraca do okładek platform: klient obrazów zrzuca okładki GOG/Epic z RAM (most — swoje sloty), a przy
  następnym pobraniu rodzaj, który trzyma siatkę, jest usuwany z pamięci dyskowej i pobierana jest okładka platformy.
  Decyzje zostają (ponowne włączenie nie szuka drugi raz, tylko pobiera obraz). Bez klucza działają zapisane decyzje; nowe
  wyszukiwania wymagają klucza.
- „Pobierz wszystkie okładki”: miniatura GOG/Epic na dysku liczy się jako gotowa dopiero, gdy decyzja jest rozstrzygnięta
  (`auto_settled`) — inaczej przebieg ją pobiera przez `auto_cover`. „Wyczyść cache” usuwa `sgdb-matches.bin`.

### Limity, kolejka i pamięć decyzji (`src/sgdb_match.c`)

- **Jedno żądanie API naraz** dla całego procesu (`sgdb_gate_enter/leave`), **≥ 300 ms** od końca poprzedniego
  (`PS5PCGL_SGDB_GAP_MS`). **429**: przerwa wg `Retry-After` (sekundy, ≤ 3600; data HTTP albo brak → 60 s); czekający, któremu
  przerwa nie zmieści się w limicie oczekiwania (picker 15 s, wątek pobierający 30 s), dostaje od razu `SGDB_E_RATE`.
  Obrazy z cdn2 nie przechodzą przez kolejkę (bez klucza, jak dotąd).
- `sgdb-matches.bin` (katalog prywatny, PrivateStore 0600, zapis atomowy, blokada `sgdb-matches.lock`): `"SGDM"`, wersja 1,
  3 bajty 0, liczba (u32 LE), rekordy po 32 B rosnąco po id gry (id, id gry SteamGridDB, czas decyzji — sekundy Unix, stan
  1 znaleziono / 2 brak, bity zastosowania, rozszerzenie .jpg/.png/.jpeg, 0, 16 B skrótu adresu), CRC-32 całości.
  ≤ 2048 decyzji (pełna tabela wypiera najstarszą). Uszkodzony plik = pusta tabela, zastępowana przy następnym zapisie;
  nieczytelny = bez zapisu (nie nadpisze zapisanych decyzji). Adres siatki tylko jako skrót — żadnych tytułów ani nazw.

### Diagnostyka (stałe kody, bez tytułów, zapytań, identyfikatorów, adresów i klucza)

`steam.result`: **50** wyszukanie w pickerze (0 ok, inaczej 20 klucz / 21 odpowiedź / 22 limit 429 / −`STEAM_IO_*`),
**51** jego dopasowanie (`SGDB_FIND_*`: 0 dokładne, 1 pierwszy wynik, 2 brak), **52** automatyczna decyzja nowego wyszukania
(0 dokładne, 2 brak, 3 niejednoznaczne, 4 bez dokładnej nazwy, 5 dokładne bez siatki), **53** automatyczne żądanie nieudane
(jak 50; bez zapisu decyzji), **54** obraz automatycznej siatki (0 zapisany, 8 usunięty z cdn2, inaczej −`STEAM_IO_*`),
**55** ustawienie zmienione (0 wył., 1 wł.). Kody 38–40 bez zmian.

### Testy (host)

`tests/test_steamgriddb.py` (31: + `score` i wybór najwyżej ocenionej, parser wyszukiwania, żądanie z percent-encoding
i kluczem, statusy 200/401/403/404/429 z `Retry-After`/5xx/HTML/za duża odpowiedź, zapytania odrzucane bez sieci, siatki gry,
normalizacja i reguły dopasowania, `sgdb_find` — dokładne/niejednoznaczne/pierwszy/brak/429 i odstęp ≥ 300 ms, kolejka i
przerwa po 429, magazyn decyzji: zapis/odczyt/świeżość/wypieranie/czyszczenie, uszkodzenia pliku),
`tests/test_native_adapter.py` (picker Epic: dopasowanie z ™, brak wyników, „Szukaj inną nazwą…” i jego błędy, pierwszy
wynik, gra bez siatek, klucz odrzucony/brak/429, wybór siatki; automatycznie: niejednoznaczne → platforma, wybór gracza bez
wyszukania, jednoznaczne → najwyżej oceniona siatka i obie wielkości z jednego pobrania, restart bez żądań, wątki pobierające,
404 → platforma i ponowienie po godzinie, wyłączenie → platforma, ponowne włączenie, przywrócenie do siatki),
`tests/test_app_shell.py` (wiersz Ustawień, karta „Szukaj inną nazwą…” — tylko gra spoza Steam z kluczem, klawiatura, picker
otwarty pod nią), `tests/test_ui_bridge.py` (`ui-prefs` v4, nazwa do klienta obrazów, stan wyszukania w modelu, ustawienie raz
na zmianę, źródło tytułów), złote obrazy `cover-pick-epic`, `cover-pick-nomatch`, `text-sgdb-query`, `settings-sgdb-auto`
(i przesunięte wiersze `settings*`). „Pobierz wszystkie okładki” z grami GOG/Epic (`auto_settled`) — bez osobnego testu
hosta (ta sama ścieżka `thumb_fetch` co wątki pobierające); sprawdzić w S4.

**UNVERIFIED (brak prawdziwych odpowiedzi API w tej sesji):** kształt odpowiedzi `/search/autocomplete` (`data[].id`,
`data[].name`) i `/grids/game/<id>` (jak `/grids/steam`), sortowanie wyników wyszukiwania, znaczenie `score`, nagłówek
`Retry-After` przy 429, rzeczywiste limity zapytań SteamGridDB.

### Próby PS5

| # | Próba | Oczekiwane |
|---|---|---|
| S1 | Gra GOG z poziomym logo → Szczegóły gry → Okładka… (klucz zapisany) | Karta „GOG”, potem siatki SteamGridDB i „SteamGridDB: okładki gry »…«”; wybór siatki zmienia kafelek w siatce, karuzeli i szczegółach; restart — zostaje. |
| S2 | Gra Epic (źle kadrowana) → Okładka… → wybór siatki → „Przywróć domyślną okładkę” | Jak S1; przywrócenie wraca do okładki Epic. Bez klucza: komunikat o kluczu, tylko karta Epic. |
| S3 | Gra lokalna bez dopasowania (Zarządzaj… bez Steam AppID) → Okładka… → „Szukaj inną nazwą…” → angielska nazwa | Przed: „SteamGridDB nie znalazł…” albo siatki po nazwie folderu; po: siatki wpisanej nazwy, nazwa wraca przy ponownym wejściu (do zamknięcia aplikacji). Gra lokalna z AppID: lista po AppID jak dotąd. |
| S4 | Ustawienia → „Okładki SteamGridDB dla GOG i Epic” → Tak; przewinąć bibliotekę GOG/Epic; „Pobierz wszystkie okładki”; restart; Nie | Okładki jednoznacznych tytułów zmieniają się na pionowe siatki stopniowo (≈ 2 żądania na grę, ≥ 300 ms odstępu), pozostałe zostają; gra z ręcznym wyborem bez zmian; po restarcie bez żądań; „Nie” przywraca okładki platform. |
| S5 | Logi UDP (`make capture`) podczas S1–S4 | Tylko `steam.result` 50–55 z liczbami; żadnych tytułów, zapytań, id, adresów `steamgriddb.com` ani klucza (`grep -i steamgriddb` w logu = 0). |


### Próby PS5 — build `23fa17e426c7` (2026-10-29)

| Próba | Wynik | Uwagi |
| --- | --- | --- |
| S1 (GOG, „Okładka…”) | ✅ zaliczone | Użytkownik: okładki z SteamGridDB się pokazują i działają (prawdziwe API: wyszukiwanie po tytule + `/grids/game`). |
| S4 (automat GOG/Epic) | ✅ zaliczone | Włączone (`steam.result 55 1`); 146 decyzji: 111 dokładnych dopasowań → podmiana (`52 0`), 11 niejednoznacznych (`52 3`) i 24 bez dokładnej nazwy (`52 4`) zostają przy okładce platformy; 112 obrazów zapisanych (`54 0`), 0 błędów żądań (`53`). Użytkownik: okładki się podmieniają. |
| Poprawki `14d66c40c5c0` | ✅ zaliczone | Przewijanie okna „Okładka…” przy wielu grafikach, wybór własnej grafiki GOG/Epic (wcześniej „Nie udało się pobrać wybranej okładki”, `steam.result 39 1`) i brak „Wczytywanie…” pod menu Options — potwierdzone przez użytkownika. |
