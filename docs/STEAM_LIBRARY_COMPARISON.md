# Porównanie biblioteki z oficjalnym Steam — zadanie 19

[English version](en/STEAM_LIBRARY_COMPARISON.md)

Porównujemy PS5Steam i oficjalny Steam zalogowany na **to samo konto** przy
prywatnym profilu i prywatnych szczegółach gier. Nie używamy publicznej listy
profilu ani klucza Web API. Użytkownik weryfikuje oficjalny widok; diagnostyka
serwisu i PS5 potwierdza świeży transfer i liczniki.

## Zakres porównania

- **AppID**: wszystkie własne aktywne uprawnienia, także DLC, narzędzia i dema.
- **Gry**: wyłącznie aplikacje sklasyfikowane przez Steam jako Game.
- **Pakiety**: źródła licencji; nie są liczbą gier ani zakupów.
- **Czas**: całkowite minuty zwrócone dla zalogowanego właściciela. Godziny
  w oficjalnym Steam mogą być zaokrąglone. Brak pola nie oznacza zera.

W oficjalnym widoku wyłączamy wyszukiwanie oraz ograniczenia do zainstalowanych
gier i jednej platformy. Oddzielamy inne konta/Steam Families, gry spoza Steam,
ukryte pozycje i typy inne niż gry. Te kategorie są możliwymi przyczynami różnic;
nie uznajemy ich za wyjaśnienie konkretnej różnicy bez obserwacji użytkownika.
Własne aktywne darmowe i czasowe licencje są uwzględnione; wygasłe i pożyczone nie.

## Przebieg odbioru

1. Ponowne parowanie po pełnym wylogowaniu z zadania 18, nowy QR i zgodne konto.
2. Świeży transfer prywatnej biblioteki na PS5; zapis liczników według typów,
   liczby pakietów oraz dostępnych/zerowych/brakujących czasów.
3. Ustalenie oficjalnego widoku porównawczego i jego filtrów. Zanotowanie liczby
   gier lub jawnie opisanie braku porównywalnego licznika.
4. Wybór pięciu gier z różnych miejsc listy PS5: co najmniej trzy z dostępnym
   czasem oraz, jeśli występują, gra bez historii i pozycja z końca listy.
   Weryfikacja obecności tych samych gier w oficjalnym Steam i zgodności czasu
   przy uwzględnieniu zaokrągleń. Braki pozostają jawnie oznaczone.
5. Wyjaśnienie każdej stwierdzonej różnicy licznika na podstawie rzeczywistego
   zakresu i filtrów. Nierozwiązana różnica pozostawia zadanie otwarte.
6. Ponowne pobranie, brak regresji danych i poprawne zakończenie aplikacji.

## Dowody i ograniczenia

Raport przechowuje liczniki, zakres filtrów i wynik porównania, bez SteamID,
sekretów, tytułów prywatnej biblioteki i indywidualnych wartości czasu. Gry
próbne można oznaczyć A–E. Odbiór próby nie jest deklaracją równości wszystkich
rekordów ani zgodności gier PC z PS5. Nie zmieniamy klasyfikacji lub wartości
czasu po to, by dopasować wynik do licznika o innym zakresie.

[Źródło i klasyfikacja](STEAM_CATALOG.md), [czas gry](STEAM_PLAYTIME.md),
postęp. Odbiór sprzętowy i wyjaśnienie licznika 51/49.
