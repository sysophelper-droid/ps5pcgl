# Sortowanie biblioteki — zadanie 25

[English version](en/LIBRARY_SORT.md)

## Obsługa i reguły

Biblioteka startuje w kolejności **Nazwa A–Z**. Na wybranym wierszu naciśnij
**prawo**, aby przejść bez zmiany gry do przycisku **Sortuj** nad listą.
**X** przełącza kolejno: Nazwa Z–A, Czas rosnąco, Czas malejąco, Nazwa A–Z.
Po zmianie aplikacja otwiera stronę zawierającą dotychczas wybraną grę i zaznacza
jej nowy wiersz. Podgląd X i powrót kółkiem nadal dotyczą tego samego AppID.
Z pierwszego wiersza góra prowadzi do Szukaj; trzy przyciski nad listą są też
osiągalne lewo/prawo. Lewo z wiersza otwiera fokus przycisku Szukaj.

Nazwy są porównywane bez wielkości liter ASCII, z tym samym składaniem polskich
liter co w wyszukiwaniu (np. Ł/ł → l). Pozostałe znaki porównujemy według punktów
kodowych UTF-8. Nie jest to pełna polska kolacja ani pełny Unicode case folding;
cyfry są porównywane tekstowo. Pusta nazwa trafia na koniec w obu kierunkach.

Czas jest porównywany liczbowo w minutach, również dla 0 i UINT32_MAX. Znane
**0 min** wyprzedza dodatnie czasy w kolejności rosnącej. **Brak danych** zawsze
trafia za wszystkie znane czasy, także w kolejności malejącej. Przy równych
kluczach i w grupach brakujących danych obowiązuje AppID rosnąco, niezależnie
od kierunku. Wybór nie zależy od wcześniejszego układu stron.

Sortowanie działa na pełnym zweryfikowanym katalogu w pamięci, przed filtrem,
wyszukiwaniem i stronicowaniem. Zmiana filtra lub zapytania zachowuje kolejność
i wraca do pierwszej strony wyników. Odświeżenie zachowuje sortowanie i zapytanie,
a filtr wraca do Gry zgodnie z zadaniem 22. Start → Biblioteka i podgląd zachowują
stan w bieżącym procesie. Po ponownym uruchomieniu aplikacji wraca Nazwa A–Z;
nie dodajemy trwałego zapisu kolejności do ustawień.

## Implementacja

`library_sort.c` tworzy indeksy stabilnym scalaniem, bez rekursji,
locale lub importu qsort. Od zadania 30 `library_index.c` przygotowuje na workerze
pięć kolejności (także AppID) przed publikacją katalogu, poza blokadą UI.
Kolejności, indeks wyników i maska zajmują najwyżej 500 224 bajty;
tymczasowy bufor scalania to dodatkowe 80 000 bajtów. Zmiana trybu używa
przygotowanej kolejności, a strona kopiuje osiem rekordów bez sortowania
lub nowych alokacji. Główna tablica AppID pozostaje w kolejności protokołu.
Maska zapytania jest ponownie wykorzystywana przy zmianie filtra/kolejności.
Publikacja widocznego wyboru jest chroniona mutexem. Pomiary.

Kontroler zapamiętuje tożsamość wybranego wiersza przed przejściem na przycisk.
Zmiana strony, filtra i zapytania nie może pozostawić tożsamości spoza bieżącej
strony. Brak wyników nie tworzy fantomowego zaznaczenia. Ładowanie, błąd i brak
aktywnej sesji blokują sortowanie. Wylogowanie czyści dane biblioteki i porządek.

Diagnostyka `sort.applied` zawiera wyłącznie tryb 1–4 i liczbę wyników 0–20000.
Nie zapisuje nazw, AppID, czasu wybranej gry ani zawartości zapytania. Redakcja
pozycji klawiszy ekranowej klawiatury pozostaje aktywna.

## Plan wyglądu i przegląd

Zachowujemy paletę: tło #172638, panel #23374c, fokus #304c65, akcent #7eccef,
tekst #edf4f8, podpisy #9cb1c4. Nagłówek Barlow SemiCondensed Semibold, dane
Barlow Regular. Osiem wierszy, okładka i cztery dolne akcje pozostają czytelne.

Układ: `Biblioteka | Szukaj | Wyczyść | Sortuj: bieżąca kolejność`, pod nim
liczniki i strona, dalej lista z okładką, na dole dotychczasowe akcje.
Wyróżnikiem jest bezpośredni skok wybranej gry między stronami po sortowaniu.
Przed kodowaniem odrzucono dodatkowy dialog jako zbędny dla czterech trybów;
zawężono pole wyszukiwania i przycisk Wyczyść, pozostawiając 430 px na Sortuj.

Przegląd syntetycznych PNG po implementacji: najdłuższy podpis „Sortuj: Czas
malejąco” mieści się w przycisku; fokus jest wyraźny, lista zachowuje osiem
wierszy i szerokość kolumn, brak danych jest widoczny po znanych czasach.
Podglądy powstają z produkcyjnego renderera C i wyłącznie danych syntetycznych.

Odbiór sprzętowy i dowody: LIBRARY_SORT_VERIFICATION.md.
