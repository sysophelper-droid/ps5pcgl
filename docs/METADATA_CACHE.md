# Odświeżanie i cache metadanych — zadanie 29

[English version](en/METADATA_CACHE.md)

Status: ukończone i odebrane na PS5, build 807e6fabfa89. Wyniki prób.

## Obsługa

Biblioteka pokazuje datę ostatniej ukończonej synchronizacji w UTC. Datę nadaje
PS5 po odebraniu i sprawdzeniu całego katalogu; nie oznacza ona daty zmiany
danych przez Steam. Szczegóły pokazują tę samą datę. Brak poprawnego zegara
pozostawia jawny brak daty.

Po ponownym uruchomieniu aplikacja potwierdza sesję z Maciem, a następnie
wczytuje zapis dla tego samego konta, serwisu i klucza parowania. Dopisek
„zapis” oraz wskazówka odświeżenia odróżniają dane historyczne od nowego
odczytu. Szczegóły oznaczają źródło uprawnienia jako zapis własnych pakietów.
Cache nie jest bieżącym potwierdzeniem prawa instalowania gry.

„Odśwież bibliotekę” pobiera pełny katalog do osobnej pamięci roboczej.
Licznik oczekiwania na ponowienie pozostaje widoczny także przy starej liście.
Poprzednia lista, wyszukiwanie, sortowanie, strony i szczegóły pozostają
dostępne podczas pobierania. Nowy zestaw zastępuje listę dopiero po sprawdzeniu
wszystkich stron, konta, snapshotu, liczników, typów i czasu. Udane odświeżenie
zachowuje sortowanie i zapytanie, wraca do filtra Gry i pierwszej strony.

Błąd pobierania zachowuje poprzednią listę i jej datę. Komunikat wyjaśnia
przyczynę i proponuje ponowienie; częściowe wiersze nie trafiają do listy.
Bez poprzedniego zestawu obowiązują stany oczekiwania/błędu z zadania 28.
Kółko przerywa kolejkę, wraca do poprzedniego ekranu i zachowuje poprawne dane.
Odmowa sesji lub uprawnień ukrywa dane i wymaga ponownego uwierzytelnienia.

## Plik i aktualizacja

Prywatny katalog `/download0/ps5steam` ma tryb 0700. Pliki `metadata.bin`,
`metadata.tmp` i `metadata.lock` mają 0600. Format PS5META1/version1 składa się
z nagłówka 192 bajtów i rekordów 322 bajty, bez paddingu struktur C.
Limit 20 000 aplikacji daje maksymalnie 6 440 192 bajty. Zapis obejmuje nazwy,
typy, czas, liczniki, identyfikator konta, daty oraz skrót powiązania;
nie zawiera hasła ani tokena Steam lub klucza parowania.

Powiązanie to SHA-256 tożsamości serwisu i klucza parowania. Dane innego konta
lub powiązania nie są publikowane i są usuwane. Nieznana przyszła wersja
formatu nie jest nadpisywana. Nagłówek i rekordy mają sumy CRC32 do wykrywania
uszkodzeń, a nie do ochrony kryptograficznej przed osobą mającą dostęp do pliku.

Operacje wykonuje wątek sieciowy, poza blokadą interfejsu. Nieblokujący flock
chroni przed współbieżnym zapisem. Zapis: plik tymczasowy, fsync pliku,
atomowy rename, fsync katalogu. Błąd przed rename pozostawia stary plik;
błąd po rename może oznaczać pełną nową wersję bez potwierdzonej trwałości.
Odczyt sprawdza rozmiar, CRC, wersję, konto, powiązanie, kolejność unikalnych
AppID, UTF-8, zakresy i liczniki. Symlinki, hardlinki i niebezpieczne tryby są
odrzucane. Zachowano wyłącznie istniejące wyjątki ABI PFS opisane w zadaniu 07.

Przy błędzie zapisu poprawne dane mogą pozostać w RAM z ostrzeżeniem; poprzedni
plik nie jest celowo usuwany. Po restarcie może wrócić starszy poprawny zestaw.
Porzucony plik tymczasowy nie jest publikowany. Spóźniona odpowiedź po wyjściu
z ekranu nie zmienia interfejsu; kompletna wersja może zostać zapisana, jeśli
anulowanie nastąpiło już podczas końcowej operacji dyskowej.

## Wylogowanie i granice

Zatwierdzone wylogowanie najpierw trwale zapisuje zamiar, czyści RAM i usuwa
oba pliki metadanych, także przy niedostępnym Macu. Nieudane usunięcie daje
błąd i wymaga ponowienia. Zapisany zamiar blokuje odtworzenie konta po restarcie;
po powrocie Maca klient kończy wylogowanie i usuwa parowanie według zadania 18.
Pusty plik blokady nie zawiera danych konta. Nowy QR i cofnięcie parowania
również usuwają metadane. Obrazy pozostają wyłącznie w ograniczonym cache RAM.

Nie dodajemy pełnego logowania offline: przy pierwszym uruchomieniu bez Maca
prywatny cache nie jest pokazywany. Konto musi zostać potwierdzone, zanim
aplikacja odczyta zapis. Osobno sprawdzamy izolację kont syntetycznie;
nie wymaga to drugiego rzeczywistego konta Steam użytkownika.

Diagnostyka metadata.loaded/saved zapisuje tylko liczbę pozycji,
metadata.miss kod 1/2, metadata.cleared zera, metadata.failed etap 1–3 i errno.
Nie logujemy nazw, AppID, SteamID, skrótów powiązania ani zawartości plików.

Postęp, [błędy i ponawianie](ERROR_RECOVERY.md),
zapis ustawień, [wylogowanie](STEAM_LOGOUT.md).
