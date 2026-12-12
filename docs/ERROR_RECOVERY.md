# Błędy i ponawianie — zadanie 28

[English version](en/ERROR_RECOVERY.md)

Status: ukończone i odebrane na PS5, build 0641008e2042. Raport.

## Zachowanie interfejsu

Biblioteka odróżnia niedostępny Mac, timeout, niezaufany certyfikat,
błędną odpowiedź, niepełny lub wygasły zestaw stron, niedostępny Steam,
limit prób, błąd serwisu i niezgodną wersję API. Pokazuje ustalony polski
komunikat i przycisk ponowienia; nie wyświetla treści wyjątków serwera.
Błąd nie jest pustą biblioteką ani licznikiem zero gier.

Odpowiedź AUTH_REQUIRED/AUTH_EXPIRED/AUTH_DENIED ukrywa dane konta i prowadzi
do Konta Steam; PAIRING_REQUIRED prowadzi do Połączenia. Nie usuwa lokalnego
klucza ani zapisanej sesji na podstawie samego błędu HTTP. Rzeczywista odmowa
Steam nadal usuwa nieważną sesję według zasad zadania 17.

Znany właściciel podczas ponownego łączenia transportu CM dostaje 503
STEAM_UNAVAILABLE z czasem oczekiwania, a nie fałszywą informację o wygaśnięciu.
Inny właściciel nadal dostaje AUTH_REQUIRED, bez informacji o cudzej sesji.

Po wyczerpaniu prób transportu CM samo GET nie rozpoczyna nowego cyklu.
Ręczne odświeżenie biblioteki (POST) wznawia ograniczony cykl z zachowaną
sesją, respektując cooldown Steam. Faktyczna nieważność tokena pozostaje
osobnym stanem i wymaga ponownego QR.

## Polityka prób

503 STEAM_UNAVAILABLE i 429 RATE_LIMITED: najwyżej trzy automatyczne ponowienia
po pierwszej odpowiedzi, z zachowaniem retry_after_ms (1–300 sekund).
Po wyczerpaniu prób pozostaje błąd i ręczne ponowienie; nie ma pętli bez końca.
Odliczanie odświeża się także bez naciskania pada. Przycisk nie rozpoczyna
nowej próby przed upływem wskazanego czasu. Błędy transportu, certyfikatu,
kontraktu i integralności wymagają jawnego ponowienia. Oczekiwanie nie blokuje
nawigacji ani kółka. Kółko zatrzymuje kolejkę i unieważnia spóźnioną odpowiedź.
Ograniczenie całej synchronizacji pozostaje 10 minut; pojedyncze żądania mają
istniejące limity zaufanego HTTPS.

Ręczne ponowienie pobiera cały katalog od początku, bez restartu aplikacji.
Zachowuje wybrane sortowanie i zapytanie; domyślny filtr to Gry. Wiersze
udostępniamy dopiero po weryfikacji wszystkich stron i liczników. W zadaniu 29
dodano osobny zestaw roboczy: poprzednia poprawna lista pozostaje dostępna
podczas odświeżania i po błędzie. Zasady trwałego zapisu i jego odbioru opisuje
[cache metadanych](METADATA_CACHE.md).

Nieudany odczyt opcjonalnego czasu gry pozostawia nazwy i typy, oznacza czasy
jako Brak danych i pokazuje wskazówkę odświeżenia. Brak pojedynczej nazwy,
nieznany typ i brak okładki nadal mają oznaczenia z zadań 14 i 23.

## Diagnostyka i testy

library.failed zapisuje tylko klasę błędu i kod; library.retry klasę i numer
ponowienia. Brak nazw, identyfikatorów konta, treści odpowiedzi, kluczy i tokenów.
Odbiornik odrzuca nieznane klasy i niedozwolone numery prób.

| Klasa w logu | Znaczenie |
| --- | --- |
| 1 | Połączenie z Maciem |
| 2 | Limit czasu |
| 3 | Niezaufany certyfikat |
| 4 | Błędna odpowiedź |
| 5 | Steam niedostępny |
| 6 | Limit prób Steam |
| 7 | Niepełny lub wygasły zestaw danych |
| 8 | Wymagane logowanie |
| 9 | Wymagane parowanie |
| 10 | Magazyn klucza konsoli |
| 11 | Niezgodna wersja API |
| 12 | Wewnętrzny błąd serwisu |

Mac: rzeczywisty klient C i chroniony serwer HTTPS, ASan/UBSan; błędny JSON,
urwane ciało, niewłaściwy request_id/API, zmieniony snapshot, timeout,
wygasły snapshot, wersja API, błąd wewnętrzny, 503/429, brak sesji/uprawnień.
Każda próba ma powrót do poprawnych danych w tym samym procesie. Osobno
sprawdzamy limit 1+3, cooldown i kółko podczas oczekiwania na kolejną próbę.
Renderer: granice bufora, polskie glify, szerokość komunikatów i brak ukrytych
wierszy na ekranach błędu/oczekiwania.

Postęp, [kontrakt](CONTRACT.md), odbiór.
