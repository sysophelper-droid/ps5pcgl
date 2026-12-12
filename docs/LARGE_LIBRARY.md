# Duża biblioteka i płynność — zadanie 30

[English version](en/LARGE_LIBRARY.md)

Walidacja automatyczna; bez dodatkowych ręcznych prób na bibliotece użytkownika.
Wyniki i granice pomiarów.

## Indeks i praca interfejsu

Limit pozostaje równy 20 000 aplikacji. Katalog przechowuje jeden rekord na
aplikację; do renderera trafia najwyżej osiem widocznych wierszy. Nowy indeks
zawiera pięć kolejności (AppID, nazwa w obie strony, czas w obie strony),
maskę wyszukiwania i indeks aktualnego filtra. Zajmuje najwyżej 500 224 bajty;
rekordy z indeksem zajmują 6 980 224 bajty. Tymczasowy bufor sortowania to
80 000 bajtów przy maksymalnym katalogu.

Wątek sieciowy buduje kolejności przed publikacją katalogu, poza blokadą UI.
Zmiana strony kopiuje osiem rekordów bez ponownego przeszukiwania nazw,
sortowania lub alokacji. Zmiana sortowania używa gotowej kolejności i zachowuje
AppID zaznaczonej gry. Zmiana filtra ponownie wykorzystuje maskę zapytania.
Zmiana zapytania kompiluje wzorzec KMP raz, następnie przegląda nazwy strumieniowo
z dotychczasową obsługą UTF-8 i polskich liter. Maska i indeks wyników nie
alokują pamięci. Remisy i braki zachowują reguły zadania 25.

Odświeżanie utrzymuje poprzedni poprawny zestaw oraz osobny zestaw roboczy.
Dopiero pełna weryfikacja i zbudowany indeks pozwalają opublikować dane.
Brak pamięci daje osobny komunikat. Poprzednia lista i zapis pozostają
zachowane; przy pierwszym pobraniu błąd nie udaje pustej biblioteki.
Format i izolacja prywatnego cache z zadania 29 pozostają zgodne.

## Pamięć i obrazy

Wspólny atomowy budżet (do 2026-10-25 stałe **64 MiB**; teraz wybierany przy starcie z wolnej pamięci elastycznej
tytułu, 64–512 MiB — [GAME_COVERS.md](GAME_COVERS.md) „Pamięć i szybkość”) obejmuje jawne alokacje klienta sieciowego,
rekordów i indeksów, cache metadanych, okładek, dekodera oraz liniowego bufora
renderera. Licznik uwzględnia nagłówki alokatora, chwilową rezerwację i bufor
roboczy podczas odświeżania. Odrzucony realloc zachowuje poprzedni blok.
Ten limit nie jest limitem RSS procesu: nie obejmuje stosów, bibliotek, TLS,
cJSON, małego klienta ustawień ani pamięci systemowej VideoOut. Diagnostyka
wykazuje pamięć bezpośrednią grafiki osobno; nie dodajemy jej ponownie do heap.

Cache produkcyjny nadal ma najwyżej **12 obrazów 180 × 270**, czyli
**2 332 800 bajtów** pikseli. Jeden worker pobiera/dekoduje obrazy po kolei.
Podczas dekodowania nowego obrazu może dodatkowo istnieć jeden wynik 194 400
bajtów i ograniczony do 1 MiB bufor odpowiedzi. Sam dekoder ma limit roboczy
**24 MiB**, wliczany jednocześnie do wspólnego budżetu. Rozmiar źródła
pozostaje ograniczony do 1200 × 1800; odrzucamy inne formaty niż PNG/JPEG.
Rewizje, własność konta i ignorowanie spóźnionych obrazów zachowują dotychczasowe
reguły. Kopia obrazu do UI następuje tylko przy zmianie rewizji.

Przekształcanie klatki do układu VideoOut oblicza 512 permutacji kolumn raz
na klatkę, zamiast ponawiać operacje bitowe dla każdego z ponad dwóch milionów
pikseli. Test porównuje cały wynik z niezależnym dotychczasowym mapowaniem.

Serwis zachowuje limit 240 żądań/min dla bootstrapu. Poprawnie uwierzytelnione
GET /licenses, /catalog, /playtime i /covers w API v1 mają osobny wspólny
budżet 2048/min. Jeden pełny katalog to 625 stron po 32 pozycje. Zmiana nie
zwiększa budżetu anonimowego, parowania ani rozpoczynania logowania.

## Powtarzalna walidacja

- `python3 scripts/performance_host.py`: porównanie kodu z archiwum 807e6fabfa89
  z nowym indeksem; trzy przebiegi 1000/10 000/20 000 pozycji.
- `python3 scripts/performance.py --run`: samodzielny ELF przez pldmgr,
  bez aplikacji kafelkowej, padów, VideoOut, plików i dostępu do konta. Korzysta
  z produkcyjnego indeksu, renderera, nawigacji, swizzle i dekodera. Wymaga
  gotowego loadera i adresów w parametrach `--host` / `--ps5`.
- Test `test_c_large_catalog_transport_paging_artwork_budget_and_memory_failure`
  w tests/test_qr.py: pełne 20 000 rekordów przez produkcyjne HTTPS/API,
  produkcyjny cache okładek, opóźnione odpowiedzi i wyczerpanie budżetu pamięci,
  pod ASan/UBSan na Macu. Serwis testowy nie kontaktuje się ze Steam.
- `make test`, `npm --prefix service run check`, `npm --prefix service test`:
  regresja funkcjonalna, pamięć, sortowanie/wyszukiwanie, cache i zabezpieczenia.

Przyjęte progi przed odbiorem: strona p95 ≤1 ms, zmiana kolejności z odnalezieniem
zaznaczenia p95 ≤33 ms, nowe zapytanie p95 ≤100 ms; pętla nawigacji podczas
renderowania i dekodowania p95 ≤50 ms / maksimum ≤250 ms; renderowanie poza
ekranem p95 ≤33 ms / maksimum ≤250 ms. Budowa indeksu pracuje w tle, z limitem
10 s. P95 jest górną granicą przedziału histogramu, a nie dokładnym percentylem.

Normalny build nie włącza generatora syntetycznego. Opcjonalne
`native_app.py build --performance-probe` jest narzędziem deweloperskim.
Pasywne zdarzenia perf.* zawierają tylko czasy zbiorcze, liczniki i bajty;
nie zapisują nazw, AppID, SteamID, wyszukiwanych fraz ani zawartości obrazów.
Nie twierdzimy, że pomiar poza ekranem mierzy fizyczne opóźnienie pada/telewizora
lub FPS aplikacji kafelkowej. Pełny scenariusz MVP pozostaje zadaniem 31.
