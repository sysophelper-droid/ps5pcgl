# Nazwy i typy aplikacji — zadanie 14

[English version](en/STEAM_CATALOG.md)

Stan 2026-10-21: **ukończone i potwierdzone na PS5**, build `5003ce3004b2`.
337 własnych AppID / 84 pakiety, nazwy, typy, filtry i ponowienie odebrane.

## Obsługa i zakres

Od zadania 15 ten sam ekran zawiera także kolumnę czasu, a Odśwież bibliotekę
odświeża go przez własną sesję CM. [Bieżący czas gry](STEAM_PLAYTIME.md).

Na Macu działa serwis, a PS5 jest sparowana. Po zalogowaniu Steam QR wybierz
**Start → Biblioteka** albo **Konto Steam → Biblioteka**. Klient pobiera całą migawkę uprawnień
z nazwami i typami. Po zakończeniu pokazuje po osiem pozycji: nazwę,
polski typ i czas. Od zadania 22 domyślny filtr to Gry; AppID pozostaje w podglądzie. Dolny prawy przycisk **Filtr**
przełącza: wszystkie → gry → DLC → narzędzia → dema → inne → nieznane → wszystkie.
Zmiana filtra wraca do pierwszej strony, strony przeglądają wyłącznie wybraną grupę.
Odśwież bibliotekę ponawia cały transfer i przywraca filtr Gry; po błędzie akcja ma nazwę Ponów pobieranie. Kółko wraca do poprzedniego ekranu.
Od zadania 20 góra/dół wybiera wiersz, a X otwiera podstawowy podgląd; powrót
zachowuje stronę i wiersz. [Bieżąca nawigacja](APP_NAVIGATION.md).
Sieć i filtry nie wymagają przełączania prywatności profilu.

Licznik AppID obejmuje wszystkie własne aktywne uprawnienia, a **Gry** tylko typ
Steam Game. Nie utożsamiamy tych liczb z liczbą zakupów lub pozycji widocznych
w oficjalnej bibliotece; [protokół porównania zadania 19](STEAM_LIBRARY_COMPARISON.md) ustala wspólny zakres. Nie dodajemy
aplikacji na podstawie metadanych, relacji DLC ani zależności: tylko AppID z
odebranych własnych pakietów. AppID jest deduplikowane przed pobraniem metadanych;
ta sama aplikacja z kilku pakietów występuje raz.

Wykluczone: licencje współdzielone (w tym pożyczone), wygasłe, pozycje spoza Steam
oraz aplikacje bez aktywnej własnej licencji. Własne aktywne darmowe i czasowe
pozostają uwzględnione, jak w zadaniu 13; nie nazywamy ich trwałymi zakupami.
Ten etap nie rozróżnia źródła zakupu dla pojedynczej pozycji; czas gry dodano w zadaniu 15.

## Metadane i klasyfikacja

Źródło to **steam-user 5.3.0 picsCache.apps[appid].appinfo.common** po
ownershipCached. Upstream wcześniej kończy getProductInfo dla zawartości pakietów.
Metadane są zamrażane wraz z migawką licencji; późniejsze zmiany obiektów cache
nie zmieniają już opublikowanych stron. Zmiana licenses unieważnia całość.
Nie korzystamy z publicznej listy gier ani z API sklepu. Brak cache pakietu
nadal kończy synchronizację błędem, zgodnie z zadaniem 13.

| Typ Steam (bez względu na wielkość liter) | Grupa w aplikacji |
| --- | --- |
| Game | Gra |
| DLC | DLC |
| Tool, Server, DedicatedServer, Config | Narzędzie |
| Demo | Demo |
| Application, Music, Video i pozostały poprawny typ | Inne; surowy typ zachowany |
| Brak / niepoprawny typ, Unknown | Nieznany |

Nieznany przyszły typ nie jest automatycznie grą. Nie przepisujemy brakujących
nazw z innych źródeł. Brak appinfo/common lub pustej nazwy daje name=null;
PS5 pokazuje **[Brak nazwy w Steam]** z AppID. Brak typu trafia do Nieznane.
Pozycja pozostaje w wyniku, a liczniki pokazują braki. Użytkownik może ponowić
transfer; nie ma cichego pominięcia. Pakiety zawierające tylko depoty nadal
liczą się jako pakiety, bez sztucznej aplikacji.

Nazwy NFC, usunięte znaki sterujące i pojedyncze surrogaty, białe znaki zwinięte,
limit 256 bajtów UTF-8 na granicy kodpunktu. Czcionka obejmuje ASCII, Latin-1,
Latin Extended-A, polskie litery i wybrane znaki typograficzne. Długie nazwy są
przycinane do szerokości kolumny z „...”; znaki spoza czcionki pokazują „?”.
Pełna nazwa do 256 bajtów pozostaje w pamięci/DTO; renderer nie kończy aplikacji
przez obcy znak. Pełne wsparcie wszystkich alfabetów nie jest deklarowane.

## API, spójność i pamięć

Chronione GET /v1/catalog ma parametry request_id, limit 1–32 i opcjonalny cursor,
jak /v1/licenses. Nowy wariant API 1 **catalog_page** nie zmienia starych DTO.
Pola: account_steam_id, snapshot_id, synchronized_at, total_count, package_count,
offset, next_cursor, apps, counts i missing_names. Każda aplikacja ma appid,
nullable name, app_type (game/dlc/tool/demo/other/unknown) i nullable source_type.
counts to sześć liczników w tej kolejności, ich suma równa się total_count.
missing_names liczy name=null, niezależnie od brakującego typu.

Bramka parowania i właściciel sesji są sprawdzane przed cache. Lista jest dostępna
wyłącznie po zgodnym loggedOn i ownershipCached. Kursor należy do migawki i limitu.
Klient C sprawdza nonce, źródło Steam, właściciela, offset, identyczną migawkę,
czas i liczniki na wszystkich stronach oraz rosnące AppID między stronami.
Po odebraniu całości dodatkowo przelicza wszystkie typy i braki nazw; dopiero
wtedy udostępnia wynik rendererowi. Błąd lub anulowanie nie publikuje częściowej listy.

Limity pozostają: 20000 AppID, 20000 pakietów, 32 pozycje w odpowiedzi, 64 KiB DTO,
180 s na cache uprawnień i 600 s na cały transfer wraz z retry/limitami HTTP.
Klient przydziela katalog na stercie dopiero po pierwszej poprawnej stronie,
w rozmiarze wynikającym z total_count (do limitu); błąd alokacji jest jawny.
Przy nowym pobraniu i zakończeniu bufor jest zwalniany. Na ekran/stack kopiowanych jest
osiem rekordów. Filtry i strony są lokalne. Odczyt surowych AppID z zadania 13
pozostaje dostępny przez /v1/licenses i tryb diagnostyczny klienta.

Nie zapisujemy nazw, AppID, surowych typów, SteamID, kursorów ani tokenów w logach
lub plikach prywatnej biblioteki. Log steam.catalog_ready zawiera tylko sześć
liczników typów i liczbę braków nazw; catalog.page/complete na PS5 zawierają tylko
postęp i liczbę pakietów. Metadane katalogu żyją wyłącznie w pamięci Maca i są pobierane ponownie po restarcie.
Od [zadania 16](STEAM_SESSION_STORAGE.md) ważna sesja jest odtwarzana z Keychain
bez QR; [zadanie 17](STEAM_RECONNECT.md) dodaje ograniczone odzyskiwanie połączenia,
a [zadanie 18](STEAM_LOGOUT.md) pełne wylogowanie i usunięcie powiązania.

Raport odbioru, [własne licencje](STEAM_LICENSES.md).
Źródła: [SteamUser — ownershipCached](https://github.com/DoctorMcKay/node-steam-user#ownershipcached),
[getProductInfo](https://github.com/DoctorMcKay/node-steam-user#getproductinfoappids-packageids-includetokens-callback).

[Lista gier i rozróżnienie stanów — zadanie 22](GAME_LIBRARY.md).
