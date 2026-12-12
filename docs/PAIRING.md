# Parowanie PS5 i chroniony serwis — zadanie 09

[English version](en/PAIRING.md)

Stan 2026-10-21: **ukończone i potwierdzone na PS5**, końcowy build 2957317a9c5d.
Serwis działa w TypeScript na przypiętym Node.js 22.23.2. Zależności, w tym
walidator Ajv 8.20.0, są przypięte w service/package-lock.json. Node uruchamia
kod z usuwaniem typów; osobne `tsc --noEmit` sprawdza typy.

## Uruchomienie i konfiguracja

```sh
make service-setup
make service-check
make service
```

service-setup przygotowuje dotychczasowe lokalne certyfikaty i instaluje zależności
przez npm ci. config/network.json określa pojedynczy adres LAN i porty HTTPS.
Domyślnie Mac to $LOG_HOST, konsola $PS5_HOST; PS5_HOST zmienia dozwolony adres
konsoli w serwisie. Adresy w config/network.json oraz publiczne CA są wbudowywane
w klienta podczas kompilacji. Po zmianie adresu Maca wykonaj
`python3 scripts/service.py setup --host <adres>` i zbuduj klienta ponownie.
Nie używamy nasłuchu 0.0.0.0; dodatkowo odrzucane są adresy spoza listy host/PS5/loopback.
Sama lista adresów nie nadaje dostępu do prywatnego API.

Dotychczasowy Python pozostaje narzędziem generowania certyfikatów i regresji
transportu (`make service-legacy`). Nie uruchamiaj dwóch serwisów na tych samych
portach. Domyślny make service uruchamia już backend Node.

## Przebieg z pada

1. „Połączenie z Maciem” → „Test bez uprawnień” wysyła żądanie bez klucza;
   oczekiwany wynik: „Dostęp odrzucony. Wymagane zatwierdzone parowanie.”
2. „Paruj z Maciem” tworzy 32 losowe bajty klucza na konsoli i zapisuje je
   przed wysłaniem żądania. Na telewizorze pojawia się sześciocyfrowy kod,
   ważny 120 sekund. Ponowienie w tym czasie zwraca ten sam kod.
3. Właściciel porównuje kod na telewizorze i zatwierdza go **lokalnie na Macu**:

   ```sh
   node service/src/main.ts approve <kod-z-telewizora>
   ```

4. „Sprawdź dostęp” odczytuje chronione /v1/session. Dopiero po zatwierdzeniu
   pokazuje „Konsola sparowana. Dostęp do API przyznany.”. Przed zatwierdzeniem
   zwraca odmowę. Nie oznacza to jeszcze zalogowania do Steam.
5. „Cofnij parowanie” unieważnia klucz na serwerze, a po potwierdzeniu usuwa go
   z konsoli. Błąd sieci pozostawia lokalny klucz, żeby można było ponowić cofnięcie.

„Test bez uprawnień” zawsze pomija klucz, także po sparowaniu. Nie usuwa istniejącego
parowania. Zakończenie aplikacji anuluje operacje sieciowe; zapisany klucz przeżywa
restart aplikacji, a zatwierdzenie na Macu restart serwisu.

Administracja lokalna:

```sh
node service/src/main.ts status
node service/src/main.ts revoke-all
```

revoke-all natychmiast odbiera uprawnienia wszystkim urządzeniom. Konsola zachowuje
lokalny klucz, ale „Sprawdź dostęp” pokazuje odmowę. Brak lokalnego klucza po cofnięciu jest zwykłym stanem niesparowanym: „Sprawdź dostęp”
wysyła żądanie bez klucza i pokazuje odmowę. Ponowne cofnięcie w tym stanie także
pokazuje odmowę; nie jest błędem magazynu. Ponowne „Paruj z Maciem” wymaga
nowego kodu i zatwierdzenia; samo ponowienie żądania nie przywraca dostępu.

## Protokół i granice zaufania

Parowanie jest oddzielnym protokołem bootstrap PS5PAIR/1; nie zmienia koperty
kontraktu danych API 1. Wszystkie połączenia używają sprawdzonego TLS z weryfikacją
CA, nazwy/adresu i daty. Nie stosujemy automatycznego zaufania do obcego serwera.

| Trasa | Wymaganie | Odpowiedź |
| --- | --- | --- |
| POST /v1/pairings?request_id=32hex | Authorization: Bearer 64hex; brak ciała | PS5PAIR/1 request_id PENDING 6cyfr albo PAIRED, zakończone LF |
| POST /v1/pairings/revoke?request_id=32hex | ten sam klucz, także przy ponowieniu cofnięcia | PS5PAIR/1 request_id REVOKED + LF |
| GET /v1/session?request_id=32hex | zatwierdzony klucz | auth zgodne z API 1; obecnie signed_out |
| GET /v1/library?request_id=32hex[&limit=1..32][&cursor=32hex] | zatwierdzony klucz, sprawdzany przed wywołaniem adaptera | library_page albo AUTH_REQUIRED, dopóki nie ma sesji Steam |

Błędy są JSON-em zgodnym z API 1. Brak, niepoprawny, oczekujący lub cofnięty klucz
na prywatnej trasie daje HTTP 403 / PAIRING_REQUIRED. Domyślna polityka wszystkich
innych tras jest odmową przed dostępem do adaptera, również dla nieznanej wersji
API. Po uwierzytelnieniu nieobsługiwana wersja daje 426. Brak/niepoprawny request_id
używa 32 zer w błędzie; klient wiąże poprawną odpowiedź ze swoim losowym żądaniem.

Publiczne pozostają tylko dotychczasowe health, rozpoczęcie/cofnięcie parowania
(operujące na posiadanym kluczu) oraz jawnie włączone --fixtures. Dane fixture są
zawsze syntetyczne i nie wywołują adaptera Steam. `make service` włącza je do
regresji; `node service/src/main.ts serve` ich nie udostępnia.

Klucze nie są akceptowane w URL, cookies ani treści. Nagłówek Authorization musi
być pojedynczy i mieć dokładny format. Żądania z Origin, niepustym ciałem,
Transfer-Encoding albo powtórzonymi parametrami są odrzucane. Nie ma sieciowego
endpointu zatwierdzania. Administracja używa lokalnego Unix socket admin.sock
z uprawnieniami 0600, w katalogu 0700. Dostęp do konta macOS jest granicą zaufania.

Limity: nagłówki 4096 B, cel żądania 1024 B, odpowiedź 65536 B, timeouty nagłówków
5 s i połączenia 6 s, 120 żądań/min na listener, 6 nowych prób/min globalnie,
8 oczekujących prób i 8 zatwierdzonych urządzeń. Kod jest unikatowy wśród aktywnych
prób i wygasa po 120 s; restart usuwa niezatwierdzone próby. Limity chronią zasoby,
nie zapewniają odporności na atak dowolnego urządzenia w LAN.

## Magazyn danych i diagnostyka

PS5: /download0/ps5steam/pairing.bin, tryb 0600, katalog 0700. Rekord PS5PAIR1
zawiera klucz i SHA-256 powiązania host/port/nazwa TLS/publiczne CA. Niezgodność
powiązania, uszkodzenie, zły tryb, link lub obcy właściciel blokują odczyt i
regenerację. Zapis ma niezależną blokadę, plik roboczy, fsync i atomowe rename.
Używamy tej samej sprawdzonej interpretacji właściciela i st_nlink=0 na PFS co
w zadaniu 07. Klucz jest lokalnym sekretem w pliku; nie jest szyfrowany i nie
chroni przed właścicielem systemu z dostępem root/jailbreak.

Mac: .local/service/devices.json zawiera wyłącznie skróty SHA-256 zatwierdzonych
kluczy, nigdy ich wartości. Tryb 0600, katalog 0700, sprawdzanie linków/właściciela,
atomowy zapis i fsync przed nadaniem uprawnień. Porównania skrótów mają stały czas.
Uruchamianie drugiego serwisu blokuje service.lock; zatwierdzenia i cofnięcia mają
jednego zapisującego. Brak lub uszkodzenie stanu nie nadaje uprawnień.

Logi zawierają ustalone zdarzenia, statusy i liczby. Nie zapisują nagłówków,
kluczy, kodów parowania, request_id, SteamID, DTO ani treści wyjątków. Na PS5
pairing.state raportuje enum: 1 oczekiwanie, 2 dostęp przyznany, 3 odmowa,
4 cofnięcie; błąd magazynu ma oddzielne zdarzenie. Archiwum działającej wersji
pomija .local i dane z dysku PS5.

## Dowody i źródła

Raport odbioru, [kontrakt danych](CONTRACT.md).
Dokumentacja użytych mechanizmów:
[Node HTTPS](https://nodejs.org/docs/latest-v22.x/api/https.html),
[Node Crypto](https://nodejs.org/docs/latest-v22.x/api/crypto.html),
[Node TypeScript](https://nodejs.org/docs/latest-v22.x/api/typescript.html).
