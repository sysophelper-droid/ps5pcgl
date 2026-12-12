# Czas gry własnego prywatnego konta — zadanie 15

[English version](en/STEAM_PLAYTIME.md)

Stan 2026-10-21: **ukończone i potwierdzone na PS5**, build `37be46dfec96`.
14 dostępnych czasów / 323 braki; użytkownik potwierdził zgodność 3 gier z oficjalnym Steam.

## Obsługa i znaczenie danych

Start → Biblioteka albo Konto Steam → Biblioteka pobiera katalog oraz czas przez sesję CM
właściciela. Każda pozycja zachowuje nazwę, typ i AppID; osobna kolumna pokazuje
całkowity czas w godzinach/minutach, jawne **0 min** albo **Brak danych**.
Podział na gry/DLC/narzędzia/dema/inne/nieznane i stronicowanie pozostają lokalne.
Odśwież bibliotekę rozpoczyna nowy odczyt czasu ze Steam, tworzy nową migawkę
oraz od zadania 22 przywraca filtr Gry i stronę pierwszą. Sieć nie blokuje pada.

Nagłówek pokazuje źródło czasu (odczytany/niedostępny), liczbę dostępnych czasów,
liczbę jawnych zer i braków. Dostępny obejmuje także zera; Dostępny + Brak danych
równa się całkowitej liczbie własnych AppID. To liczniki wszystkich typów,
nie tylko gier z bieżącego filtra. Niedostępność źródła daje czytelny komunikat
i brak czasu, zachowując poprawnie odczytane nazwy/typy oraz uprawnienia.

Źródłową jednostką są minuty. Nie sumujemy czasów Windows/macOS/Linux i nie
sumujemy czasu DLC z grą nadrzędną. Nie wyliczamy zera z braku historii, braku
aplikacji w odpowiedzi ani z samej licencji. Gra nigdy nieuruchomiona może
pozostać z Brak danych, jeżeli Steam nie przekazał jawnej wartości. Zero jest
pokazywane wyłącznie dla obecnego pola playtime_forever o wartości 0.

Oficjalny Steam może zaokrąglać godziny do jednego miejsca po przecinku; PS5
pokazuje dokładne otrzymane minuty. W odbiorze porównujemy kilka rozpoznanych
gier tego samego konta, z uwzględnieniem sposobu prezentacji w oficjalnym kliencie.
Przy rozbieżności nie podmieniamy danych ani nie uznajemy samego HTTP 200 za odbiór.

## Źródło i prywatność

Wywołujemy **Player.ClientGetLastPlayedTimes#1** przez istniejące uwierzytelnione CM
SteamUser 5.3.0, z min_last_played=0. Żądanie nie zawiera SteamID do wyszukania;
metoda dotyczy zalogowanego właściciela. Schemat jest dołączony do przypiętego
steam-user. Adapter używa istniejącego _send (jak upstream CMAuthTransport),
nie modyfikuje node_modules i nie dodaje biblioteki. Odpowiedź wymaga EResult OK,
zgodnej nazwy metody i poprawnego protobuf. Brakujące opcjonalne pola dekodujemy
bez wartości domyślnych, zachowując różnicę między brakiem i zerem.

Nie korzystamy z publicznej listy profilu, klucza Web API, plików oficjalnego
klienta ani zapisu aktywności. Nie zgłaszamy uruchomionej gry i nie dopisujemy
czasu. Licencje z zadania 13 są jedynym źródłem listy: historia może zawierać
nieposiadane już aplikacje, ale ich nie dodajemy do własnego katalogu.

Wartość playtime_forever musi być całkowita i nieujemna do uint32; nieprawidłowe
rekordy, duplikaty ID, brak sukcesu CM lub przekroczenie limitu dają niedostępność
źródła i null dla czasu, nigdy częściową pozornie poprawną mapę. Nieobecny rekord
lub pole w poprawnej odpowiedzi daje null wyłącznie dla tej aplikacji.

Tokeny, surowa historia, AppID i czasy pozostają w pamięci. Logi zawierają tylko
stałe zdarzenia, etapy/kody i liczniki: steam.playtime_loading/ready/unavailable/
error oraz playtime.complete/zero/state na PS5. Nie zapisujemy minut ani tytułów,
SteamID, protobuf, tokenów i kursorów. Po restarcie serwisu czas pobieramy ponownie; ważna zapisana sesja może wrócić
bez QR od [zadania 16](STEAM_SESSION_STORAGE.md).

## Kontrakt i cykl odczytu

Chronione POST /v1/playtime?request_id=...&limit=32 rozpoczyna odświeżenie.
GET tej samej trasy z opcjonalnym cursor pobiera strony. Przed gotowym wynikiem
API zwraca STEAM_UNAVAILABLE z retry_after_ms. Pierwszy GET może rozpocząć odczyt,
gdy cache uprawnień dopiero stał się gotowy. Nowy POST unieważnia poprzedni odczyt.
Limit sześciu rozpoczęć na minutę; HTTP RATE_LIMITED jest respektowane przez klienta.

Nowy wariant API 1 **playtime_page** rozszerza catalog_page, bez zmiany starych DTO:
każda aplikacja otrzymuje nullable playtime_minutes; strona ma playtime_status
(ready/unavailable), playtime_counts [dostępne, jawne zera, braki] i nullable
playtime_synced_at w sekundach UTC. unavailable wymaga zerowej liczby dostępnych
czasów, wszystkich wartości null i pustego czasu synchronizacji.

Cały transfer korzysta z niezmiennej migawki uprawnień, nazw i czasów. Zmiana
licenses, wylogowanie, utrata CM lub cofnięcie parowania unieważnia cache.
Spóźnione odpowiedzi są odrzucane przez generację; oczekujące żądania są abortowane,
a callback CM jest usuwany z kolejki zadań. C sprawdza stałą migawkę, właściciela,
liczniki typów i czasu oraz przelicza wszystkie wyniki przed publikacją.

Limity: 20000 rekordów historii i AppID, odpowiedź protobuf do 4 MiB, do 32 pozycji
JSON/64 KiB na stronę, do 10 s na żądanie CM i 12 s na odczyt w cache. Cały transfer
C ma limit 600 s wraz z oczekiwaniem i retry. Alokacja nazw na PS5 pozostaje leniwa
według rzeczywistego rozmiaru; brak nowego dużego bufora przy starcie aplikacji.

Raport odbioru, [katalog](STEAM_CATALOG.md).
Źródła: [przypięty schemat klienta](https://github.com/DoctorMcKay/node-steam-user/blob/master/protobufs/steammessages_player.steamclient.proto),
[transport CM upstream](https://github.com/DoctorMcKay/node-steam-user/blob/master/components/classes/CMAuthTransport.js).
