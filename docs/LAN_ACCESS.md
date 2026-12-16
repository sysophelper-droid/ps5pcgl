# Dostęp przez sieć (strona WWW do importu gier)

[English version](en/LAN_ACCESS.md)

Stan: 1.4.5 (test), zaimplementowane na hoście 2026-12-15; próby na konsoli: [LAN_ACCESS_VERIFICATION.md](LAN_ACCESS_VERIFICATION.md)
(dokument roboczy, poza repozytorium publicznym). Moduł: `src/lan_web.c` (`lan_web.h`), podłączenie w `src/ui_bridge_net.c`.

Przeglądarka na komputerze albo telefonie w tej samej sieci domowej wysyła gry na konsolę do **nowego folderu importu**
i dodaje je jako gry lokalne ([LOCAL_GAMES.md](LOCAL_GAMES.md)). Działa **tylko**, gdy gracz włączył przełącznik i aplikacja
jest otwarta. FTP: nie w tej wersji (do zrobienia osobno).

## 1. Na konsoli

Ustawienia > Biblioteka i pobieranie > **Dostęp przez sieć** (Wyłączone / Włączone).

| Zachowanie | Szczegóły |
| --- | --- |
| Domyślnie | Wyłączone przy każdym starcie aplikacji; wybór nie jest zapisywany |
| Włączenie | Serwer startuje od razu; panel opisu pokazuje adres `http://<IP konsoli>:<port>/`, kod QR tego adresu i **6-cyfrowy kod parowania** |
| Kod parowania | Losowy, nowy przy każdym włączeniu; nigdy nie trafia do logów ani diagnostyki |
| Start gry | Włączenie jest zablokowane podczas uruchamiania gry. Przed przekazaniem sterowania do runtime interfejs zleca zatrzymanie i czeka na zakończenie zapisów. Jeśli przez 10 sekund nie ma potwierdzenia, start kończy się błędem zajętości. Ponowne włączenie serwera wymaga nowego kodu. |
| Wyłączenie / wyjście z aplikacji | Wyłączenie natychmiast zamyka gniazdo nasłuchujące. Wiersz pokazuje „Zatrzymywanie…”, gdy wątek w tle przerywa żądanie i kończy rozpoczętą operację na dysku. Adres i kod znikają od razu. Sesje przeglądarek wygasają przy zatrzymaniu. |
| Błąd startu | Wiersz zostaje „Wyłączone”, opis: brak sieci lokalnej albo zajęte porty; ponowny wybór próbuje jeszcze raz |
| Port | Pierwszy wolny z 9040–9049 (9030–9039: strona logowania GOG, 9022: diagnostyka) |

Podczas pracy opis pokazuje też: „Trwa odbieranie pliku z przeglądarki” oraz blokadę po błędnych kodach.

## 2. Strona w przeglądarce

Strona jest wbudowana w aplikację (HTML + skrypt `/app.js`, bez zasobów z zewnątrz), po polsku albo angielsku według
nagłówka `Accept-Language` (inaczej: język aplikacji). Teksty pochodzą z wbudowanego katalogu (`lan.web.*`, chronione jak
`lan.page.*` — plik języka społeczności ich nie zmieni).

1. **Kod parowania** — poprawny daje ciasteczko sesji (`pcgl`, 128 losowych bitów, `HttpOnly`, `SameSite=Strict`, bez daty
   ważności) i osobny token CSRF. Strona zapisuje token dla adresu i portu w pamięci karty, więc odświeżenie tej karty
   zachowuje parowanie. **5 błędnych kodów → blokada na 60 s** dla wszystkich. Aktywne są najwyżej 4 parowania (najstarsze wypada).
2. **Nośniki** — pamięć wewnętrzna, USB 1–8, pamięć rozszerzona, dysk SSD M.2: wolne miejsce i miejsce „na gry” = wolne
   − zapas aplikacji (`APP_PATHS_CONSOLE_RESERVE` 60 GiB na `/data`, `STORAGE_EXT_RESERVE` 16 GiB na `/mnt/ext*`) − 64 MiB.
   Pamięć wewnętrzna tylko wtedy, gdy katalog prywatny leży w `/data` (jak `APP_PATH_LOCAL`).
3. **Nowa gra do folderu importu** — wybierz nośnik, nazwę nowego folderu oraz folder gry lub pojedyncze pliki.
   Przeglądarka deklaruje liczbę plików podczas tworzenia importu. Każdy plik trafia strumieniem do pliku tymczasowego
   `.pcgl-upload-<32 cyfry szesnastkowe>.pcgl-part` tworzonego na wyłączność w katalogu `ps5pcgl-import` nośnika.
   W pamięci wewnętrznej ten katalog leży w katalogu prywatnym aplikacji. Po synchronizacji plik trafia do nazwanego
   folderu importu i zostaje zapisany w wykazie w pamięci.
4. **Foldery importu** — przeglądarka pokazuje **„Dodaj jako grę lokalną”** po zapisaniu wszystkich zadeklarowanych plików
   i sprawdzeniu drzewa importu z jej parowania podczas tego uruchomienia serwera. Dodawanie ponawia sprawdzenie i zwraca 409,
   gdy brakuje pliku, plik został zmieniony, wykryto obcy plik lub odczyt drzewa się nie powiódł. Folder przenosi się
   w obrębie tego samego nośnika do `APP_PATH_LOCAL/<nazwa>` albo `<nośnik>/Games/<nazwa>`. Skan wybiera najmniejszy
   bajtowo wariant `Games` bez względu na wielkość liter, który musi być prawdziwym folderem. Dodawanie tworzy `Games`
   tylko przy braku wariantów. Istniejący klucz `data/<nazwa>` lub `usb/<nazwa>` powoduje odmowę bez względu na wielkość
   liter, także na innych nośnikach USB i rozszerzonych oraz w rejestrze ID gier lokalnych. Po przeniesieniu aplikacja
   synchronizuje oba katalogi nadrzędne, jeśli nośnik to obsługuje, i zleca skan biblioteki. Start serwera usuwa rozpoznane
   zwykłe pliki tymczasowe z jednym dowiązaniem, wyłącznie z głównego poziomu katalogu importu dostępnych nośników.
5. **Gry lokalne** — lista nazw gier lokalnych (tylko tekst).

## 3. Bezpieczeństwo

| Zagrożenie | Ochrona |
| --- | --- |
| Dostęp spoza domu | Gniazdo tylko na prywatnym IPv4 konsoli (nigdy `0.0.0.0`), połączenia tylko z tej samej sieci /24 (inne zamykane bez odpowiedzi), serwer działa tylko przy włączonym przełączniku |
| Zgadywanie kodu | 6 cyfr, 5 prób, potem 60 s blokady; porównanie w stałym czasie |
| CSRF / inne strony | Ciasteczko `SameSite=Strict` oraz `X-PCGL-Token` są wymagane w każdym uwierzytelnionym żądaniu API, w tym `/api/state` i `/api/session`. Jeśli przeglądarka podaje `Origin`, musi on odpowiadać adresowi serwera. |
| DNS rebinding | Nagłówek `Host` musi być dokładnie `<IP>:<port>` (inaczej 421) |
| Ścieżki | Nazwy tylko z bezpiecznego zestawu ASCII `[A-Za-z0-9 _.,'()+&!#@=~[]{}-]`, 1–120 bajtów, bez kropki/spacji na początku i końcu, bez zarezerwowanych nazw Windows i bez `.pcgl-part`; ścieżka pliku: ≤ 16 poziomów, < 512 bajtów, bez `..`, bez ścieżek bezwzględnych i pustych członów |
| Dowiązania | Każdy człon ścieżki jest otwierany przez zweryfikowany deskryptor katalogu z `O_DIRECTORY\|O_NOFOLLOW` i sprawdzany przez `fstat`. Pliki tymczasowe mają losowe nazwy i są tworzone z `O_EXCL`. Istniejący cel publikacji jest odrzucany. |
| Zapis poza importem | Wysyłanie i weryfikacja używają deskryptorów katalogów wybranego nośnika oraz importu utworzonego przez to parowanie. Sprzątanie używa deskryptorów katalogów i omija dowiązania. |
| Przepełnienie dysku | Świeży odczyt miejsca z deskryptora musi się udać i wykazać dostępne miejsce przed utworzeniem pliku lub folderu. Do budżetu wliczają się `Content-Length`, rezerwa nośnika i metadane. Podczas długiego zapisu miejsce jest sprawdzane ponownie. |
| Zasoby | Jedno połączenie naraz (kolejka 8). Pierwszy bajt w 2 s, całe nagłówki w 10 s od przyjęcia połączenia. Wysyłanie ma 30 s na rozpęd i wymaga 64 KiB/s w każdym 30-sekundowym oknie. Łączny termin to 30 s plus zadeklarowany rozmiar podzielony przez 64 KiB/s. Limity to 8 KiB nagłówków, 2 KiB na wiersz żądania, 48 nagłówków, 256 B na logowanie, 32 aktywne importy, 8192 planowane pliki i 16 384 utworzone pliki i foldery na uruchomienie serwera. Bufor wysyłania zajmuje 256 KiB z `memory_budget`. |
| Wstrzyknięcie treści | Strony stałe, teksty z ucieczką HTML, dane w JSON z ucieczką `<>&'"`, skrypt wstawia nazwy tylko jako `textContent`; CSP `default-src 'none'; script-src 'self'; …`, `X-Frame-Options: DENY`, `nosniff`, `no-referrer`, `no-store` |
| Podsłuch | **Zwykły HTTP bez szyfrowania** — tylko zaufana sieć domowa (napis na stronie i w opisie na konsoli) |
| Prywatność | Bez telemetrii; moduł niczego nie loguje — kod, tokeny, nazwy plików i adresy nie opuszczają modułu |

## 4. Diagnostyka

Zdarzenie `local.scan` ([LOCAL_GAMES.md](LOCAL_GAMES.md) §6), tylko kody i liczby:

| `result` | Znaczenie | `error_number` |
| --- | --- | --- |
| 40 | start serwera nieudany | errno (`EADDRNOTAVAIL` brak sieci lokalnej, `EADDRINUSE` porty zajęte) |
| 41 | serwer uruchomiony | 0 |
| 42 | błąd gniazda w trakcie pracy (serwer zatrzymany) | errno |
| 43 | serwer zatrzymany | liczba zapisanych plików |
| 44 | zlecono zatrzymanie serwera przed startem gry | 0 |

## 5. Ograniczenia

- Strona odrzuca zestaw plików z nazwami spoza dozwolonego ASCII. Grę z takimi nazwami należy skopiować przez USB.
- Brak wznawiania przerwanego pliku i brak równoległego wysyłania (jedno połączenie naraz).
- Inna podsieć niż /24 konsoli (np. telefon w sieci gościnnej) jest odrzucana.
- Wykaz wygasa po zatrzymaniu serwera. Nieukończone foldery pozostają w katalogu importu i można je usunąć ręcznie.
- Na nośnikach FreeBSD, które wymagają zmiany nazwy po sprawdzeniu celu, niezależny zapis może nastąpić między
  sprawdzeniem a zmianą nazwy. Import jest niedostępny, jeśli jądro odmawia operacji względem deskryptorów katalogów.
- FTP: poza zakresem tej wersji.

## 6. Testy

`tests/test_lan_web.py` (ASan/UBSan, prawdziwe gniazda na pętli zwrotnej, foldery tymczasowe jako nośniki), `tests/test_qr.py`
(kod QR adresu), `tests/test_ui_bridge.py` (zatrzymanie, przełącznik i równoległy start),
`tests/test_app_shell.py` i `tests/test_ui_screens.py` (wiersz Ustawień). Wyniki i próby na konsoli opisuje
[LAN_ACCESS_VERIFICATION.md](LAN_ACCESS_VERIFICATION.md).
