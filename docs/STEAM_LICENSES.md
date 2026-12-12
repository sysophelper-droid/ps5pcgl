# Własne AppID z licencji — zadanie 13

[English version](en/STEAM_LICENSES.md)

Stan 2026-10-21: **ukończone i potwierdzone na PS5**, build `5602c963334f`.
Rzeczywisty wynik: 337 AppID / 84 pakiety przy prywatnych szczegółach gier.

## Obsługa

Od zadania 14 przycisk „Własne AppID” jest nazwany „Aplikacje konta” i otwiera
katalog z nazwami oraz typami. Poniższy opis dokumentuje pierwotny odbiór zadania 13;
surowe /v1/licenses pozostaje dostępne. [Bieżąca obsługa](STEAM_CATALOG.md).

Pozostaw Steam → profil → Edytuj profil → Ustawienia prywatności → Szczegóły gier
na Prywatne. Na Macu działa `make service`. Na PS5 otwórz Logowanie Steam,
rozpocznij QR i zatwierdź własne konto w Steam Guard. Po „Sesja Steam aktywna.”
dolny lewy przycisk zmienia się z „Anuluj próbę” na **„Własne AppID”**.

Ten przycisk otwiera podgląd uprawnień i pobiera wszystkie strony. Do czasu
zakończenia cache oraz całego transferu widoczny jest stan oczekiwania i postęp.
Gotowy wynik pokazuje AppID: odebrane / wszystkie, liczbę własnych pakietów oraz
stronę podglądu. Następna / Poprzednia strona przeglądają po 32 numery z pamięci.
Pobierz od nowa ponawia cały transfer; kółko wraca do menu. Sieć działa w tle.

To surowa lista uprawnień, **nie liczba gier ani katalog z nazwami**. Numery mogą
obejmować gry, DLC, narzędzia i inne aplikacje z własnych pakietów. Metadane oraz
filtrowanie typów należą do zadania 14, czas gry do 15.

## Źródło i zakres

SteamUser 5.3.0 ma enablePicsCache=true; cache pozostaje tylko w pamięci
(dataDirectory=null). Po licenses unieważniamy poprzednią migawkę. Dopiero
ownershipCached pozwala odczytać getOwnedPackages/getOwnedApps z filtrem:

```
excludeShared: true
excludeFree: false
excludeExpiring: false
```

Wykluczamy licencje współdzielone i wygasłe. Uwzględniamy własne aktywne
licencje płatne, darmowe oraz czasowe. „Własne” nie oznacza tu wyłącznie zakupów
ani wyłącznie bezterminowego dostępu. Bezpłatne aplikacje są obecne tylko wtedy,
gdy wynikają z aktywnej licencji tego konta. Nie pobieramy publicznej listy gier
ani nie wymagamy klucza Steam Web API lub upubliczniania profilu.

Upstream może pomijać pakiety bez metadanych, dlatego dodatkowo sprawdzamy każdy
własny aktywny pakiet i zgodność unii AppID z getOwnedApps. Brak packageinfo,
nieprawidłowe AppID lub niespójny wynik powodują błąd, a nie gotową częściową listę.
Pakiet bez pola appids może prawidłowo nie zawierać aplikacji (np. same depoty).
AppID są deduplikowane, sortowane numerycznie i ograniczone do uint32 > 0.
Limity: 20000 AppID oraz 20000 wpisów pakietów. Pusty wynik jest gotowy dopiero
po prawidłowym ownershipCached i sprawdzeniu cache.

## API i spójność

Chronione GET /v1/licenses przyjmuje request_id (32 hex), limit (1–32, domyślnie 32)
i opcjonalny cursor (32 hex). Produkcyjny handler TypeScript zwraca nowy wariant
API 1, licenses_page, source=steam:

| Pole | Znaczenie |
| --- | --- |
| account_steam_id | Właściciel aktywnej sesji, tekst uint64 |
| snapshot_id | Losowa migawka konkretnego cache |
| synchronized_at | Czas utworzenia migawki, sekundy UTC |
| total_count | Wszystkie unikalne własne AppID |
| package_count | Unikalne aktywne własne pakiety |
| offset | Pozycja początku strony |
| appids | Do 32 rosnących numerów AppID |
| next_cursor | Następna strona lub null na końcu |

Migawka żyje w pamięci sesji. Nowa lista licenses, wylogowanie/utrata CM,
zastąpienie sesji i cofnięcie parowania unieważniają ją. Kursor jest związany
z migawką i limitem strony; stary lub obcy kursor daje SNAPSHOT_EXPIRED.
Nowa licencja wymaga nowego pobrania od początku; strony nie są łączone z różnych
migawek. Inny sparowany właściciel dostaje AUTH_REQUIRED; niesparowany klient
PAIRING_REQUIRED przed odczytem. Brak gotowego cache daje STEAM_UNAVAILABLE,
niekompletny/błędny cache INTERNAL_ERROR, przekroczenie rozmiaru LIMIT_EXCEEDED.

Walidatory JSON Schema/Node/Python/C obejmują ten sam wariant: zakresy, typy,
brak dodatkowych pól, rosnące AppID, offset i warunek końca stronicowania.
Istniejące library_page i auth pozostają bez zmiany formatu.

Klient C pobiera wszystkie strony do ograniczonego bufora w pamięci. Sprawdza
nonce odpowiedzi, właściciela, snapshot, czas, stałe liczniki, offset i kolejność
AppID także między stronami. Dopiero odebranie dokładnie total_count i końca
stronicowania ustawia stan gotowy i udostępnia numery rendererowi. Uszkodzenie,
anulowanie, zmiana konta, błąd i timeout nie publikują częściowego wyniku.
Cache bez odpowiedzi ma limit 180 s; cały transfer klienta jest ograniczony do
600 s, wliczając oczekiwanie na cache i limity HTTP. RATE_LIMITED respektuje
retry_after_ms. Nie ma nieograniczonej pętli ani cichego przycięcia do jednej strony.

W logach zapisujemy tylko stałe zdarzenia, etapy i liczniki:
steam.ownership_loading/ready/failed oraz licenses.page/complete na konsoli.
Nie zapisujemy AppID, numerów pakietów, SteamID, migawki, kursorów ani tokenów.
Nie powstaje plik z biblioteką; prywatne numery widać tylko w chronionym API
oraz na telewizorze. Tokeny i sesja nadal są wyłącznie w pamięci Maca.

Raport odbioru, [sesja SteamUser](STEAM_CLIENT.md).
Źródło: [SteamUser — getOwnedApps i ownershipCached](https://github.com/DoctorMcKay/node-steam-user#getownedappsfilter).
