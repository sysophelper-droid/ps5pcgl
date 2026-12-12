# Prezentacja czasu gry — zadanie 27

[English version](en/PLAYTIME_DISPLAY.md)

Status: ukończone na PS5, build d122fd0643a2. Odbiór.

„Czas łącznie” oznacza całkowity czas pojedynczej aplikacji zwrócony przez Steam,
w minutach, tym samym odczytem własnej sesji CM co w zadaniu 15. Nie jest to suma
biblioteki, czas ostatniej sesji ani czas z ostatnich dwóch tygodni.

| Dane Steam | Lista i szczegóły |
| --- | --- |
| Brak rekordu/pola (null) | Brak danych |
| Obecne 0 minut | 0 min |
| 1–59 minut | np. 29 min |
| Co najmniej 60 minut | np. 1 h 05 min, 24 h 00 min |

Oba ekrany korzystają z jednego formatera `playtime_display_format`. Wyświetlane
są pełne godziny i pozostałe minuty, bez zaokrąglania, konwersji na ułamki godzin
lub zawijania po 24 godzinach. Cały zakres uint32 mieści się w polu i kolumnie:
4294967295 min → 71582788 h 15 min. Nie sumujemy czasu gry bazowej i DLC.
Brak danych nie jest dowodem zera. Błąd odczytu czasu zachowuje metadane i jawne
braki, zgodnie z zadaniem 15.

Sortowanie pozostaje liczbowe według surowych minut. Brak danych pozostaje na
końcu w obu kierunkach, a znane 0 jest prawidłową liczbą. Wejście w szczegóły
kopiuje pole obecności i minuty wybranego AppID; zmiana kolejności ani powrót
nie przelicza czasu ani nie przypisuje czasu sąsiedniej gry.

Zachowano paletę, krój Barlow i układ zadań 22–26. Zmianie podlega podpis
kolumny i pola oraz krótsza postać minut poniżej godziny. Przegląd syntetycznego
PNG obejmuje obok siebie 0, 9, 29, 59, 60, 125, UINT32_MAX i brak danych.
Najdłuższy wynik mieści się bez wielokropka; szczegóły pokazują ten sam zapis.

Do porównania z oficjalnym Steam należy użyć tego samego konta i czasu całkowitego,
z uwzględnieniem zaokrąglania godzin przez oficjalny widok. Przykład: 1 h 49 min
może być prezentowane jako około 1,8 h. Nie żądamy publicznych szczegółów gier,
klucza Web API ani przepisywania prywatnych tytułów/czasów do logów.

[Odczyt i źródło danych](STEAM_PLAYTIME.md),
odbiór zadania 15,
odbiór prezentacji.
