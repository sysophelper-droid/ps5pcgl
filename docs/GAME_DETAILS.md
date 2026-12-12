# Szczegóły gry — zadanie 26

[English version](en/GAME_DETAILS.md)

Status: ukończone na PS5, build f9cbb455c957. Odbiór.

## Zakres i plan wyglądu

Ekran pokazuje dane wybranego AppID z ukończonej, uwierzytelnionej synchronizacji:
pełną nazwę, okładkę, AppID, kategorię, oryginalny typ Steam, dostępny czas gry,
źródło uprawnienia i datę synchronizacji. Źródło to **własne aktywne pakiety Steam**:
serwis odczytuje własne pakiety z wyłączeniem współdzielenia i potwierdza ich
AppID. Nie rozróżnia zakupu, klucza, prezentu ani kanału nabycia; nie przypisuje
całkowitej liczby pakietów konta do pojedynczej gry. Metadane sklepu, których
obecny adapter nie pobiera, nie są dopisywane ani zgadywane.

Paleta: tło #172638, panel #23374c, fokus #304c65, akcent #7eccef, tekst #edf4f8,
podpisy #9cb1c4. Nagłówek Barlow SemiCondensed Semibold; nazwa i dane Barlow.
Układ: `nagłówek / okładka po lewej | pełna nazwa i metadane po prawej / powrót`.
Wyróżnik to duży grzbiet okładki i konsekwentne zachowanie tożsamości wybranej gry.

Przegląd przed implementacją: poprzedni podgląd miał jedną skróconą linię nazwy,
bez okładki. Zamiast kolejnej siatki kafelków wybieramy jeden czytelny panel,
pełne zawijanie nazwy i pięć wierszy danych. Brak obrazu otrzymuje tę samą grafikę
zastępczą co biblioteka. Jeden przycisk powrotu, obsługiwany X lub kółkiem.

## Inwarianty

- Kopia danych szczegółów jest przypisana do AppID i konta otwierającego ekran.
- Okładka jest żądana również podczas przebywania w szczegółach; opóźniony obraz
  innej gry nigdy nie zostaje narysowany jako okładka bieżącej.
- Brak nazwy, typu lub czasu jest jawnie oznaczony. Znane 0 min pozostaje zerem.
- Powrót nie zmienia filtra, zapytania, kolejności, strony ani wybranego wiersza.
- Odłączenie pada zachowuje ekran i dane. Utrata sesji lub zmiana konta usuwa kopię
  szczegółów i zamyka ekran. Nie wprowadzamy nowego trwałego cache.
- Diagnostyka nie zapisuje nazw, AppID wybranej gry, konta ani czasu gry.

## Realizacja i przegląd

Nazwa jest zawijana według rzeczywistej szerokości glifów Barlow, maksymalnie do
siedmiu wierszy, w pełnym limicie kontraktu 256 bajtów. Nie ma wielokropka listy.
Nieobsługiwane glify otrzymują widoczne `?`, zgodnie z pozostałymi metadanymi UI.
Syntetyczny podgląd 256 liter W zajmuje sześć wierszy; wszystkie pola mieszczą się
nad przyciskiem powrotu. Podgląd krótkiej nazwy zachowuje odstępy i dużą okładkę.
Sprawdzono obrazy gotowy/brak/w trakcie/stare AppID oraz nakładkę odłączonego pada.

Data jest prezentowana w UTC, co jest zaznaczone obok godziny. Przeliczenie działa
bez systemowej strefy czasu i nowych importów funkcji czasu. Zakres odpowiada
kontraktowi (1970–9999); nieznana data ma jawny komunikat. Źródło uprawnienia jest
ustawiane wyłącznie po otwarciu danych z ukończonego katalogu własnego konta.
Zmiana konta, utrata sesji lub utrata ukończonego katalogu usuwa kopię danych.

Zdjęcia prywatnej biblioteki nie są potrzebne do odbioru i nie są zapisywane.
Próby syntetyczne i potwierdzenia sprzętowe opisuje
raport odbioru.
