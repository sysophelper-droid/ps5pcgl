# Kontrakt modułów PS5Steam — API 1

[English version](en/CONTRACT.md)

Stan: zadanie 08, 2026-10-21. Schemat: [v1.schema.json](../contract/v1.schema.json),
limity: [limits.json](../contract/limits.json), słowniki: [enums.json](../contract/enums.json).
To format wymiany danych i adapter testowy. Parowanie oraz ochrona API są opisane
w [PAIRING.md](PAIRING.md); integracja konta i sesji Steam należy do zadań 10–19.

## Granice modułów

| Moduł | Odpowiedzialność |
| --- | --- |
| SteamAdapter | start_auth, poll_auth(attempt_id), cancel_auth(attempt_id), library_page(limit, cursor); zwraca znormalizowane DTO albo AdapterError z ustalonego słownika |
| FixtureSteamAdapter | deterministyczne dane, stronicowanie i sterowanie próbą logowania w testach; bez połączenia ze Steam |
| contract.py + JSON Schema | walidacja przed wysłaniem, kodowanie UTF-8 i dodatkowe reguły zależne od stanu |
| service.py + contract_http.py | istniejący HTTPS i jawnie włączane trasy syntetyczne; brak prywatnego API Steam |
| network_client.c | weryfikacja TLS, deadline, ograniczony odbiór HTTP i powiązanie request_id z żądaniem |
| contract.c + cJSON | walidacja i zamiana wiadomości na ograniczone struktury C; przy błędzie poprzednia struktura pozostaje nienaruszona |
| renderer.c | wynik próby kontraktu, oznaczenie danych testowych, osobne liczniki zera i braku czasu |

Docelowy adapter Steam może zmienić język/implementację serwisu bez zmiany
formatu na przewodzie. Backend TypeScript/Node.js jest implementowany w zadaniu 09 i używa tego samego
schematu. Serwis Python pozostaje narzędziem diagnostycznym i regresyjnym.
Interfejs adaptera jest zapisany w scripts/steam_adapter.py; tokeny, cookies,
hasła i surowe odpowiedzi bibliotek Steam nie są jego publicznymi DTO.

## Koperta i wersjonowanie

Każda odpowiedź JSON ma dokładnie pięć pól:

```json
{"api_version":1,"request_id":"0123456789abcdef0123456789abcdef","source":"fixture","kind":"library_page","data":{}}
```

Powyżej pokazano samą kopertę; zawartość data musi odpowiadać schematowi kind.
Rodzaje: library_page, auth, error. source przyjmuje fixture albo steam;
fixture musi być prezentowane jako dane testowe. Aktualne trasy testowe odmawiają
wywołania adaptera o source=steam, zanim odczytają jego bibliotekę.

request_id to 32 małe cyfry szesnastkowe, generowane przez klienta z 16 losowych
bajtów i dokładnie odsyłane przez serwis. Klient odrzuca odpowiedź innego
żądania. To identyfikacja odpowiedzi, nie uwierzytelnienie ani token parowania.
Przy niepoprawnym/brakującym request_id błąd używa 32 zer; poprawny klient
nie uzna go za odpowiedź na inne żądanie.

API 1 odrzuca brakujące i nieznane pola, powtórzone klucze (także po dekodowaniu
escape), nieznane stany/kody i nieobsługiwany api_version. Zmiana wymaganego
formatu wymaga nowej wersji API; sama zmiana implementacji adaptera jej nie wymaga.
JSON jest UTF-8 bez BOM i bez znaków sterujących w tekstach. Wymagamy poprawnego
JSON, skończonych liczb całkowitych w zakresach oraz braku danych po wiadomości.

## Strona biblioteki i rekord gry

library_page: account_steam_id, snapshot_id, synchronized_at, total_count, games,
next_cursor. snapshot_id i niepusty next_cursor mają format 32 małych cyfr hex.
next_cursor=null kończy stronicowanie. Pusta biblioteka ma games=[], total_count=0,
next_cursor=null. Strony niekońcowe są niepuste. total_count dotyczy całego snapshotu.

Adapter zwraca rekordy rosnąco po unikatowym AppID. Cursor jest nieprzezroczysty,
obowiązuje dla tego samego snapshotu, konta i limitu. Zmiana snapshotu nie może
po cichu podmienić danych kolejnej strony. Niepoprawny cursor daje INVALID_CURSOR,
a rozpoznany wygasły snapshot — SNAPSHOT_EXPIRED. Adapter testowy ma niezmienny
snapshot i deterministyczne cursory. Łączenie stron w ekran biblioteki powstaje
w dalszych zadaniach; obecna sonda PS5 pobiera jedną stronę testową.

| Pole gry | Typ / znaczenie |
| --- | --- |
| appid | liczba całkowita 1..4294967295 |
| name | niepusty tekst, najwyżej 256 bajtów UTF-8; nazwa z samych spacji jest błędem |
| app_type | game, dlc, tool, demo, unknown; określenie typu nie oznacza jeszcze filtrowania biblioteki |
| entitlement | owned, free, temporary, family; samo DTO nie deklaruje obsługi danej licencji · [Rodzina Steam w bibliotece natywnej](STEAM_FAMILY.md) |
| cover_key | null albo klucz 1..128 znaków a-z, 0-9, podkreślenia i myślnika; nie jest dowolnym URL ani ścieżką |
| playtime_minutes | null albo całkowite minuty 0..4294967295; pole jest wymagane |
| last_played_at | null albo sekundy Unix UTC 0..253402300799 |

account_steam_id jest **tekstem** reprezentującym uint64 bez zer wiodących,
w zakresie 1..18446744073709551615. Nie konwertujemy go na JSON number, double
ani JavaScript Number. To reprezentacja identyfikatora; walidacja nie potwierdza
istnienia konta ani uprawnień do niego.

playtime_minutes=0 oznacza znane zero minut; null oznacza brak wiarygodnej wartości.
Nieobecność pola jest błędem. Struktura C zachowuje osobne has_playtime i
has_last_played, więc null nie zostaje zamieniony na zero. synchronized_at to
czas synchronizacji całego snapshotu, dziedziczony przez jego rekordy.

## Stany logowania

DTO auth ma state, attempt_id, steam_id, challenge_uri, expires_at, poll_after_ms.
Wszystkie pola są wymagane; nieużywane mają null.

| Stan | attempt_id | steam_id | Wyzwanie i expires_at | poll_after_ms |
| --- | --- | --- | --- | --- |
| signed_out | null | null | null | null |
| waiting_for_confirmation | ID próby | null | HTTPS URI i czas Unix UTC | 1000..30000 |
| connecting | ID próby | null | null | 1000..30000 |
| authenticated | null | ID konta jako tekst | null | null |
| denied, cancelled, expired, failed | ID zakończonej próby | null | null | null |
| reconnecting | null | ID konta jako tekst | null | 1000..30000 |
| session_invalid | null | null | null | null |

ID próby ma 32 małe cyfry hex. Zdarzenia i anulowanie muszą być powiązane
z konkretnym attempt_id. Rozpoczęcie nowej próby unieważnia poprzednią. Próba
odrzucona, anulowana, wygasła lub zakończona błędem nie może później zalogować
konta. Aktualny FixtureSteamAdapter sprawdza te przejścia przez testowy driver;
nie realizuje logowania QR. Przykłady auth-* to osobne syntetyczne stany,
nie aktywne próby; ich daty są stałe, a adres example.invalid nie loguje do Steam.
Rzeczywisty QR i cykl życia próby potwierdzono w zadaniach 10–11; odtwarzanie sesji i reconnect pozostają w dalszych zadaniach.

## Błędy i ograniczenia

DTO error: code i retry_after_ms. Zamiast swobodnego komunikatu serwera klient
otrzymuje ustalony kod; nie kopiujemy wyjątków ani danych Steam do odpowiedzi.

| code | HTTP |
| --- | --- |
| INVALID_REQUEST, INVALID_CURSOR | 400 |
| AUTH_REQUIRED | 401 |
| PAIRING_REQUIRED, AUTH_DENIED | 403 |
| STALE_ATTEMPT, AUTH_CANCELLED, SNAPSHOT_EXPIRED | 409 |
| AUTH_EXPIRED | 410 |
| LIMIT_EXCEEDED | 413 |
| UNSUPPORTED_VERSION | 426 |
| RATE_LIMITED | 429 |
| INTERNAL_ERROR | 500 |
| STEAM_UNAVAILABLE | 503 |

retry_after_ms jest wymaganym czasem 1000..300000 wyłącznie dla RATE_LIMITED
i STEAM_UNAVAILABLE; w innych błędach ma null. Polityka rzeczywistych ponowień
jest częścią późniejszych integracji, nie adaptera danych testowych.
Produkcję klienta opisują obecnie [zasady błędów i ponawiania](ERROR_RECOVERY.md).

| Limit | Wartość API 1 |
| --- | --- |
| Ciało odpowiedzi | 65536 bajtów UTF-8 |
| Nagłówki odpowiedzi klienta | 4096 bajtów |
| Głębokość JSON | 16 |
| Rekordy na stronę | 1..32, biblioteka pusta może zwrócić 0 |
| Rekordy w snapshotcie | 20000; nadmiar daje błąd, nie uciętą listę |
| Nazwa gry | 256 bajtów UTF-8 |
| challenge_uri | 2048 bajtów UTF-8, HTTPS |
| Cel żądania tras testowych | 1024 bajty |
| Żądanie klienta PS5 | deadline 5000 ms, istniejący connect timeout 2000 ms |

JSON Schema ogranicza także liczbę znaków, natomiast obie implementacje
sprawdzają dokładniejszy limit bajtów UTF-8. Klient wymaga Content-Length
i dla JSON typu application/json (opcjonalnie charset=utf-8). Odrzuca redirect,
Transfer-Encoding, powtórzone długości/typy, złożone nagłówki i odebrane bajty
po deklarowanym ciele. Nie podąża automatycznie za URL-ami z danych.

## Działające trasy i uruchomienie

```sh
make contract-setup
make test
make service
```

make service uruchamia Node z jawnie włączonym --fixtures. Bez tej flagi backend
Node nie udostępnia tras syntetycznych. Samo scripts/service.py serve pozostawia
wyłącznie dawną diagnostykę health; Python nie obsługuje prywatnego API.

- GET /v1/fixtures/library?request_id=<32hex>[&limit=1..32][&cursor=<32hex>]
- GET /v1/fixtures/auth?request_id=<32hex>&state=<stan ze słownika>
- GET /v1/health?nonce=<32hex> zachowuje tekstowy protokół diagnostyki zadania 06.

Powyższe trasy opisują pierwotny serwis diagnostyczny zadania 08. Backend Node
chroni pozostałe trasy parowaniem przed sprawdzeniem wersji API. /v1/session
zwraca obecnie signed_out, a /v1/library po sparowaniu AUTH_REQUIRED. Logowanie
do Steam pozostaje otwarte; szczegóły dostępu i protokołu bootstrap: [PAIRING.md](PAIRING.md).
Żadne dodanie fixture lub zielony test nie odznacza zadań rzeczywistej sesji Steam.

W aplikacji: „Połączenie z Maciem” → „Sprawdź kontrakt danych”. Sonda wymaga
źródła fixture i znanego testowego SteamID jako dokładnego tekstu. Pokazuje
6 pozycji, 2 rekordy z zerowym czasem oraz 1 z nieznanym czasem. Pozostałe
przyciski nadal sprawdzają zły certyfikat, timeout i anulowanie. Diagnostyka
zapisuje tylko ustalone zdarzenia, liczby i kody; bez DTO, request_id i wyzwań.

## Źródła i weryfikacja

- [cJSON v1.7.19](https://github.com/DaveGamble/cJSON/tree/v1.7.19): parser C, MIT;
  pliki i SHA-256 w third_party/cjson/UPSTREAM.json. Warstwa kontraktu dodatkowo
  odrzuca powtórzone klucze, niepoprawne UTF-8, osadzone NUL i niepoprawne liczby.
- [JSON Schema Draft 2020-12](https://json-schema.org/draft/2020-12/json-schema-core):
  schemat obiektów; hostowy walidator i zależności przypięte w contract/requirements.txt.
- [steam-session](https://github.com/DoctorMcKay/node-steam-session): QR, cancel,
  timeout i rozdzielenie tokenów od tożsamości; integracja w następnych zadaniach.
- [steam-user](https://github.com/DoctorMcKay/node-steam-user): sesja klienta i adapter
  własności; schemat pozostaje niezależny od obiektów tej biblioteki.

Dowody aktualnego odbioru i ograniczenia: CONTRACT_VERIFICATION.md.

## Rozszerzenie zadania 13

API 1 zawiera dodatkowy wariant licenses_page dla surowych własnych AppID.
GET /v1/licenses w serwisie TypeScript jest chronione parowaniem i właścicielem
sesji. Dane są dostępne po ownershipCached. [Format, zakres i spójność](STEAM_LICENSES.md).
Walidatory Node, Python i C sprawdzają także ten wariant; dodano dwie złote
wiadomości: licenses.json i licenses-empty.json.

## Rozszerzenie zadania 14: catalog_page

Chronione `/v1/catalog?request_id=...&limit=32[&cursor=...]` zwraca `source=steam`,
`kind=catalog_page`. Pola licencji (właściciel, migawka, czas, total_count,
package_count, offset i next_cursor) zachowują znaczenie. Zamiast appids jest apps:
appid, name (tekst do 256 bajtów UTF-8 lub null), app_type
(game/dlc/tool/demo/other/unknown) i source_type (małe ASCII alfanumeryczne/_ do
48 znaków lub null). Dodatkowe counts to dokładnie sześć liczników typów w tej
kolejności, o sumie równej total_count. missing_names liczy name=null.

ID są ściśle rosnące. Liczba typów i braków na stronie nie może przekraczać
liczników globalnych. Klient C po całym transferze przelicza te liczniki i
sprawdza ich zgodność przed publikacją. Brak nazwy/typu nie usuwa uprawnienia.
Stare library_page, licenses_page, auth i error zachowują format. Szczegóły
klasyfikacji i interfejsu: [STEAM_CATALOG.md](STEAM_CATALOG.md).

## Rozszerzenie zadania 15: playtime_page

Chronione POST `/v1/playtime` rozpoczyna odświeżenie, GET zwraca strony z limit/cursor.
Envelope `kind=playtime_page` zachowuje pola katalogu i dodaje nullable
playtime_minutes do aplikacji, playtime_status (ready/unavailable),
playtime_counts [dostępne, zera, braki] oraz nullable playtime_synced_at (sekundy UTC).
Dostępne + Braki = total_count, Zera <= Dostępne. unavailable wymaga Dostępne=0
i playtime_synced_at=null. Brak historii/pola nie jest zerem. Walidatory i klient
C sprawdzają liczniki także po zakończeniu pełnego transferu.
[Źródło i dokładny cykl](STEAM_PLAYTIME.md). Stare DTO pozostają bez zmiany.

## Rozszerzenie zadania 17: odzyskiwanie sesji

GET `/v1/session` pozostaje odczytem bez rozpoczynania nowych prób. Chronione
POST `/v1/session/retry?request_id=…` jawnie wznawia zatrzymany cykl;
POST `/v1/session/cancel?request_id=…` wstrzymuje ponawianie. Wymagane parowanie
właściciela, brak body i dodatkowych parametrów. Odpowiedź to dotychczasowe
`auth` API 1, bez nowych pól lub sekretów. `reconnecting` zawiera znany SteamID
jako tekst, null w attempt/QR i wskazówkę poll_after_ms, ale nie daje dostępu
do prywatnego katalogu. `session_invalid` nie zawiera tożsamości ani wskazówki
odpytywania. [Zachowanie, limity i przykłady](STEAM_RECONNECT.md).

## Rozszerzenie zadania 18: wylogowanie

POST `/v1/session/logout?request_id=…` zwraca `auth / signed_out` API 1 dopiero
po cofnięciu powiązania i sprawdzeniu usunięcia zapisu sesji. Wymagany pojedynczy
nagłówek Bearer (64 małe cyfry hex), brak body i dodatkowych parametrów.
Odpowiedź nie zawiera tożsamości, QR ani danych biblioteki. Błąd usuwania daje
`INTERNAL_ERROR` bez potwierdzenia sukcesu.

Trasa przyjmuje także cofnięty klucz wyłącznie do idempotentnego dokończenia
usuwania jego własnych danych. Pozostałe prywatne trasy nadal wymagają aktywnego
parowania. To pozwala powtórzyć operację po utracie odpowiedzi bez przywracania
uprawnień. Nieznany klucz nie wylogowuje innego właściciela. [Zakres i cykl](STEAM_LOGOUT.md).
