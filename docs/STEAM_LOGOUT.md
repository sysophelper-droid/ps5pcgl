# Wylogowanie i usunięcie powiązania PS5

[English version](en/STEAM_LOGOUT.md)

Na ekranie „Konto Steam” wybierz **Wyloguj i rozłącz PS5**. Potwierdzenie
zaczyna od „Zostań”; X na „Zostań” lub kółko anuluje bez zmiany konta.
Dopiero wybranie „Wyloguj i rozłącz” rozpoczyna usuwanie.

Operacja kończy sesję Steam używaną przez PS5Steam, przerywa QR i ponowne
łączenie, czyści tożsamość, nazwy, uprawnienia i czas gry z pamięci klienta
oraz serwisu. Serwis cofa klucz tej konsoli i usuwa jej wpis sesji z Pęku kluczy
macOS, sprawdzając niezależnym odczytem brak wpisu. PS5 usuwa swój klucz dopiero
po zweryfikowanej odpowiedzi serwisu. Zwykłe ustawienia aplikacji oraz anonimowe
logi diagnostyczne pozostają. Inne oficjalne urządzenia Steam zachowują sesje.

## Brak połączenia lub błąd usuwania

Po potwierdzeniu PS5 zapisuje prywatny znacznik `logout.pending` (0600), natychmiast
ukrywa dane konta i blokuje pobieranie biblioteki oraz nowe parowanie. Niedostępny
Mac lub błąd magazynu powoduje komunikat **Wylogowanie nieukończone. Połącz z
Maciem i ponów.** Klucz jest wtedy zachowany wyłącznie do dokończenia operacji.

Przywróć serwis i użyj „Dokończ wylogowanie” albo uruchom aplikację ponownie.
Przy starcie aplikacja automatycznie podejmuje jedną próbę dokończenia. Nie
uruchamia nieograniczonej pętli i nie odtwarza starego konta w trakcie usuwania.
Po sukcesie pojawia się **Wylogowano. Powiązanie PS5 usunięte.** Następne
połączenie wymaga nowego zatwierdzenia parowania i nowego logowania Steam Guard.

## Kontrakt i odporność na przerwanie

`POST /v1/session/logout?request_id=<32 hex>` używa istniejącego HTTPS i nagłówka
Bearer. Odpowiedź API 1 to `auth / signed_out`, bez danych konta. HTTP 200 jest
wysyłane dopiero po trwałym cofnięciu powiązania i potwierdzeniu usunięcia tokena.
Operacja jest idempotentna także dla już cofniętego klucza: utrata odpowiedzi po
usunięciu nie uniemożliwia jej dokończenia. Nieznany poprawny składniowo klucz
może jedynie wylogować własny identyfikator; nie udostępnia danych innego konta.

Kolejność PS5: utrwal znacznik → zablokuj dostęp → uzyskaj potwierdzenie serwisu
→ usuń klucz i synchronizuj katalog → usuń znacznik i ponownie synchronizuj.
Spóźnione odpowiedzi HTTP i zdarzenia starego klienta Steam nie mogą przywrócić
konta. Błąd uprawnień, niebezpieczny plik lub niepełny zapis zatrzymuje operację
bez ogłoszenia sukcesu. Bezpieczny, uszkodzony znacznik można naprawić przez
ponowne świadome potwierdzenie operacji. Dowiązania i niewłaściwe tryby są odrzucane.

Zapisane wcześniej tokeny nie są eksportowane, archiwizowane ani przesyłane do PS5.
Usuwanie dotyczy aplikacyjnych poświadczeń i danych; nie deklaruje fizycznego
nadpisania pamięci flash, swapu ani kopii systemowych macOS.
