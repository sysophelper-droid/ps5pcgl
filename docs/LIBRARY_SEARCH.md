# Wyszukiwanie padem — zadanie 24

[English version](en/LIBRARY_SEARCH.md)

Status: ukończone na PS5, build 7fd40441ab52. Raport.

## Projekt interfejsu

Użytkownik siedzi przed telewizorem i wyszukuje grę samym DualSense.
Zachowujemy projekt z frontend-design: tło #172638, panel #23374c,
fokus #304c65, akcent #7eccef, tekst #edf4f8, tekst pomocniczy #9cb1c4.
Barlow SemiCondensed Semibold: tytuł ekranu; Barlow Regular: tekst i klawisze.

Dwa przyciski nad listą: „Szukaj” z bieżącym zapytaniem i „Wyczyść”.
Klawiatura zajmuje osobny ekran: zapytanie, pięć rzędów po dziesięć znaków,
a pod nimi Spacja / Usuń znak / Wyczyść / Szukaj / Anuluj. Wyróżnik: widoczne
polskie litery i zgodność wyszukiwania z zapisem bez ogonków. Ocena przed budową:
natywny ekran współdzieli marginesy, fokus i nawigację biblioteki; duże klawisze
pozostają czytelne na TV. Nie zmieniamy ośmiu wierszy i przycisków stronicowania.

## Kontrakt zachowania

- Klawiatura własna, rysowana na PS5, sterowana krzyżakiem/lewą gałką i X.
- Kółko albo Anuluj odrzuca robocze zmiany, zachowuje zapytanie, stronę i listę.
- Szukaj zatwierdza podciąg nazwy: bez rozróżniania ASCII A–Z i polskich ogonków.
  Nie jest to pełne Unicode case folding. Inne znaki porównywane są dosłownie.
- Zapytanie: maks. 64 znaki / 128 bajtów UTF-8; obcinamy zewnętrzne spacje.
  Kasowanie usuwa cały ostatni znak UTF-8. Pole nie zawiera tokenów ani SteamID.
- Szukanie działa na pełnym, zweryfikowanym katalogu w RAM i łączy się z filtrem
  typu; nie tylko na bieżącej stronie. Zatwierdzenie i czyszczenie wracają na
  pierwszą stronę i pierwszy wynik; brak wyników kieruje do Wyczyść.
- Brak wyników jest odrębnym stanem, z dostępnymi Szukaj/Wyczyść.
- Podgląd, powrót przez Start i strony zachowują zatwierdzone zapytanie.
- Odświeżenie zachowuje zapytanie, przywracając domyślny filtr Gry i stronę 1.
- Robocze i zatwierdzone zapytania nie trafiają do serwisu, ustawień ani logów;
  wylogowanie i utrata aktywnej sesji je czyszczą. Nie zapisujemy zapytania na dysk.

## Ocena podglądów

Obejrzano klawiaturę oraz pusty wynik z fokusem na Wyczyść. Zachowane zostały
bezpieczne marginesy TV, duże litery klawiszy i wyraźne zatwierdzenie. Pole
długiego zapytania pokazuje jego końcówkę z kursorem; licznik znaków i komunikat
limitu pozostają widoczne. Dane w podglądach są syntetyczne.

Test C/HTTPS pod ASan/UBSan potwierdził edycję przez produkcyjny kontroler,
pełny katalog, brak wyników/czyszczenie, strony, filtr, odświeżenie, anulowanie
oraz wylogowanie. Testy jednostkowe obejmują polskie litery, podciągi, limity,
UTF-8 i osiągalność wszystkich 55 klawiszy. Odbiór sprzętowy opisano w raporcie.

Diagnostyka pomija pozycje klawiszy edytora: fokus klawiatury jest redagowany
do zera i nie emituje zmian klawisza. Zdarzenie search.applied zawiera tylko
liczbę wyników i znaków. Normalizacja ma własne ograniczone przesunięcie bufora,
bez dodawania nowego importu memmove do natywnego runtime.
