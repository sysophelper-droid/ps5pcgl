# Dostęp przez sieć (import przez WWW i FTP)

[English version](en/LAN_ACCESS.md)

Stan 1.4.5 (test). Moduły `src/lan_web.c`, `src/lan_ftp.c` i `src/lan_fs.c` są podłączone w `src/ui_bridge_net.c`.

Przeglądarka albo klient FTP w tej samej sieci domowej wysyła gry na konsolę do **nowego folderu importu**.
Z przeglądarki można dodać ukończony import jako grę lokalną. Dostęp działa, gdy gracz włączył przełącznik i aplikacja
jest otwarta. [Gry lokalne](LOCAL_GAMES.md)

> **1.4.5:** pozycja „Dostęp przez sieć” jest ukryta na konsoli — próba 2026-12-16 pokazała, że warstwa plików (operacje względem deskryptorów przez libkernel) nie dociera tam do dysków (USB nie na liście, zapis FTP nieudany). Kod i testy hosta zostają; dokończenie w backlogu.

## 1. Na konsoli

Ustawienia > Biblioteka i pobieranie > **Dostęp przez sieć** (Wyłączone / Włączone).

| Zachowanie | Szczegóły |
| --- | --- |
| Domyślnie | Wyłączone przy każdym starcie aplikacji; wybór nie jest zapisywany |
| Włączenie | Serwer startuje od razu; panel opisu pokazuje adres `http://<IP konsoli>:<port>/`, kod QR tego adresu, adres FTP i wspólny **6-cyfrowy kod parowania** |
| Kod parowania | Losowy, nowy przy każdym włączeniu; nigdy nie trafia do logów ani diagnostyki |
| Start gry | Włączenie jest zablokowane podczas uruchamiania gry. Przed przekazaniem sterowania do runtime interfejs zleca zatrzymanie i czeka na zakończenie zapisów. Jeśli przez 10 sekund nie ma potwierdzenia, start kończy się błędem zajętości. Ponowne włączenie serwera wymaga nowego kodu. |
| Wyłączenie / wyjście z aplikacji | Wyłączenie natychmiast zamyka gniazdo nasłuchujące. Wiersz pokazuje „Zatrzymywanie…”, gdy wątek w tle przerywa żądanie i kończy rozpoczętą operację na dysku. Adres i kod znikają od razu. Sesje przeglądarek wygasają przy zatrzymaniu. |
| Błąd startu | Przy błędzie WWW wiersz zostaje „Wyłączone”. Gdy zawiedzie sam FTP, panel pokazuje „FTP niedostępne”, a strona WWW działa dalej. |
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
   `.pcgl-upload-v2-<32 cyfry szesnastkowe>.pcgl-part` tworzonego na wyłączność w katalogu `ps5pcgl-import` nośnika.
   W pamięci wewnętrznej ten katalog leży w katalogu prywatnym aplikacji. Po synchronizacji plik trafia do nazwanego
   folderu importu i zostaje zapisany w wykazie w pamięci.
4. **Foldery importu** — przeglądarka pokazuje **„Dodaj jako grę lokalną”** po zapisaniu wszystkich zadeklarowanych plików
   i sprawdzeniu drzewa importu z jej parowania podczas tego uruchomienia serwera. Dodawanie ponawia sprawdzenie i zwraca 409,
   gdy brakuje pliku, plik został zmieniony, wykryto obcy plik lub odczyt drzewa się nie powiódł. Folder przenosi się
   w obrębie tego samego nośnika do `APP_PATH_LOCAL/<nazwa>` albo `<nośnik>/Games/<nazwa>`. Skan wybiera najmniejszy
   bajtowo wariant `Games` bez względu na wielkość liter, który musi być prawdziwym folderem. Dodawanie tworzy `Games`
   tylko przy braku wariantów. Istniejący klucz `data/<nazwa>` lub `usb/<nazwa>` powoduje odmowę bez względu na wielkość
   liter, także na innych nośnikach USB i rozszerzonych oraz w rejestrze ID gier lokalnych. Po przeniesieniu aplikacja
   synchronizuje oba katalogi nadrzędne, jeśli nośnik to obsługuje, i zleca skan biblioteki. Po rozpoznaniu typu przez
   `statfs` sprawdzenie ukończonego pliku na exFAT porównuje nazwę, rozmiar i czas modyfikacji do pełnej sekundy.
   Dla metadanych FAT sprawdzenie dopuszcza różnicę do 2 sekund. Nośniki FAT32 nie kwalifikują się jako cele gier.
   Przy starcie serwer usuwa rozpoznane pliki tymczasowe z głównego poziomu katalogu importu. Ponawia też usunięcie
   nazwy tymczasowej po publikacji przez dowiązanie. Plik staje się dostępny przez FTP po usunięciu tej drugiej nazwy.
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
| Zasoby | WWW obsługuje jedno połączenie naraz (kolejka 8). Pierwszy bajt w 2 s, całe nagłówki w 10 s od przyjęcia połączenia. Wysyłanie ma 30 s na rozpęd i wymaga 64 KiB/s w każdym 30-sekundowym oknie. Łączny termin to 30 s plus zadeklarowany rozmiar podzielony przez 64 KiB/s. Limity WWW to 8 KiB nagłówków, 2 KiB na wiersz żądania, 48 nagłówków i 256 B na logowanie. WWW i FTP dzielą limity 32 aktywnych importów, 8192 miejsc na pliki w wykazach i 16 384 operacji utworzenia pliku lub folderu na uruchomienie. Limit podfolderów w jednym imporcie to 8192. Każde połączenie przesyłające plik ma bufor 256 KiB z `memory_budget`. |
| Wstrzyknięcie treści | Strony stałe, teksty z ucieczką HTML, dane w JSON z ucieczką `<>&'"`, skrypt wstawia nazwy tylko jako `textContent`; CSP `default-src 'none'; script-src 'self'; …`, `X-Frame-Options: DENY`, `nosniff`, `no-referrer`, `no-store` |
| Podsłuch | **Zwykły HTTP bez szyfrowania** — tylko zaufana sieć domowa (napis na stronie i w opisie na konsoli) |
| Prywatność | Bez telemetrii; diagnostyka zawiera wyłącznie kody i liczby |

## 4. Diagnostyka

Zdarzenie `local.scan` ([LOCAL_GAMES.md](LOCAL_GAMES.md) §6), tylko kody i liczby:

| `result` | Znaczenie | `error_number` |
| --- | --- | --- |
| 40 | start serwera nieudany | errno (`EADDRNOTAVAIL` brak sieci lokalnej, `EADDRINUSE` porty zajęte) |
| 41 | serwer uruchomiony | 0 |
| 42 | błąd gniazda w trakcie pracy (serwer zatrzymany) | errno |
| 43 | serwer zatrzymany | liczba zapisanych plików |
| 44 | zlecono zatrzymanie serwera przed startem gry | 0 |
| 45 | start FTP nieudany, WWW nadal działa | errno |

W 1.4.6 build z adresem logów sprawdza dyski w wątku gier lokalnych przy starcie i ręcznym skanowaniu.
Próbę wykonujemy z podłączonym USB. LAN pozostaje ukryty, sonda tylko odczytuje dane i nie uruchamia serwera.
Porównać wynik z `storage.target`. Dla `local.scan 46` pole błędu jest maską dostępnych funkcji libkernel
(`syscall` 1, `__syscall` 2, `mkdirat` 4, `fstatat` 8, `unlinkat` 16, `renameat` 32, `linkat` 64).
Gdy brakuje obu pierwszych funkcji, sprawdzić dostępność poszczególnych operacji potrzebnych do importu.

Kody nośników mają postać `100 + 10 × indeks + etap`. Indeks 0 oznacza pamięć wewnętrzną, 1–8 USB, 9–10 pamięć
rozszerzoną. Etap 0 podaje stan ze zwykłego skanu. Dalej pole błędu to 0 albo errno dla otwarcia nośnika przez
LAN (1), `fstatat(".")` (2), otwarcia katalogu nadrzędnego importu (3) i sprawdzenia miejsca (4).
Przykładowo 110 = 0 i 111 = EINVAL oznacza, że zwykły skan widzi USB 1, a otwieranie przez LAN już zawodzi.
Odbiór zapisu FTP wymaga oddzielnej próby po przywróceniu dostępu.

## 5. Ograniczenia

- Strona odrzuca zestaw plików z nazwami spoza dozwolonego ASCII. Grę z takimi nazwami należy skopiować przez USB.
- Przerwany plik przesyła się od początku. WWW przyjmuje jeden zapis naraz. Podczas wysyłania przez FTP strona zwraca komunikat o zajętości przy próbie zapisu lub dodania gry.
- Inna podsieć niż /24 konsoli (np. telefon w sieci gościnnej) jest odrzucana.
- Wykaz wygasa po zatrzymaniu serwera. Nieukończone foldery pozostają w katalogu importu i można je usunąć ręcznie.
- Na nośnikach FreeBSD, które wymagają zmiany nazwy po sprawdzeniu celu, niezależny zapis może nastąpić między
  sprawdzeniem a zmianą nazwy. Import jest niedostępny, jeśli jądro odmawia operacji względem deskryptorów katalogów.

## 6. Testy

`tests/test_lan_web.py` (ASan/UBSan, prawdziwe gniazda na pętli zwrotnej, foldery tymczasowe jako nośniki), `tests/test_qr.py`
(kod QR adresu), `tests/test_ui_bridge.py` (zatrzymanie, przełącznik i równoległy start),
`tests/test_app_shell.py` i `tests/test_ui_screens.py` (wiersz Ustawień). Testy hosta obejmują parowanie i blokadę po błędnych
kodach, przesłanie i dodanie folderu gry oraz odrzucanie ścieżek spoza katalogu importu. Próby na PS5 obejmują parowanie
z telefonu, import na USB exFAT oraz zatrzymanie serwera podczas uruchamiania gry.


## 7. Dostęp przez FTP

Włącz **Dostęp przez sieć** i użyj adresu FTP z panelu. W FileZilli wybierz zwykłe połączenie FTP bez TLS.
Pozostaw domyślny tryb pasywny, transfer **Auto** i domyślną liczbę połączeń. W Eksploratorze plików Windows
wpisz adres FTP w pasku adresu. W obu klientach podaj użytkownika `ps5` i **ten sam 6-cyfrowy kod co w przeglądarce**.

| Ustawienie | Wartość |
| --- | --- |
| Port sterujący | Pierwszy wolny port TCP z 9050–9059. Panel pokazuje wybrany port. |
| Port danych | Jeden port TCP z 9060–9069 na transfer lub listowanie (`PASV` / `EPSV`). Gniazdo przyjmuje dane tylko z IPv4 połączenia sterującego. |
| Widoczne nośniki | `/internal`, `/usb0`–`/usb7`, `/extended` i `/m2`, zależnie od dostępności. Widoczne są tylko katalogi importu i istniejące korzenie gier lokalnych pod nazwą `Games`. |
| Katalog importu | Wewnątrz `/<nośnik>/ps5pcgl-import/` można tworzyć foldery, przesyłać i pobierać pliki, zmieniać nazwy i usuwać pliki lub puste foldery. `Games` pozwala przeglądać zawartość bez pobierania i zmian. |
| Parowanie | Tylko prywatny IPv4 konsoli i ta sama podsieć /24. Pięć nieudanych prób łącznie przez WWW i FTP blokuje parowanie w obu protokołach na minutę. |
| Limity | Trzy sesje sterujące i po jednym połączeniu danych na sesję. Jeden zapis na ścieżkę pliku. Limit to 1024 bajty na polecenie z CRLF i 131 072 polecenia na sesję. Logowanie ma 30 s, bezczynne sterowanie 120 s, gotowość portu pasywnego 15 s, przerwa w danych 30 s. Transfer pliku wymaga średnio 64 KiB/s w każdym oknie 60 s i może trwać tak długo, jak utrzymuje tę prędkość. |

FTP używa tych samych reguł nazw importu co WWW. Operacje sprawdzają katalogi przez deskryptory i pomijają dowiązania.
`STOR` tworzy plik tymczasowy na wyłączność. Sprawdza zapas miejsca na początku, co najwyżej po kolejnych 64 MiB i przed
publikacją ukończonego pliku pod wolną nazwą. `TYPE A` oraz `TYPE I` zachowują bajty pliku w obu kierunkach.
`ABOR` przerywa transfer i usuwa plik tymczasowy, a sesja pozostaje otwarta. Wyłączenie przełącznika, wyjście z aplikacji
i uruchomienie gry zamykają obie usługi. FTP działa bez szyfrowania w zaufanej sieci domowej.

Prześlij cały folder gry jako nowy folder w `/<nośnik>/ps5pcgl-import/`. Gdy kolejka FTP się zakończy, otwórz stronę WWW,
sparuj ją kodem z konsoli i odśwież listę importów. Kliknij **Dodaj jako grę lokalną** przy folderze i podaj łączną liczbę
plików w folderze źródłowym razem z podfolderami. Przycisk sprawdza liczbę i całe drzewo na podstawie tego samego wykazu
ukończonych plików i utworzonych podfolderów co przy wysyłaniu przez WWW. Puste podfoldery utworzone w tym imporcie
są zachowywane. Podfoldery spoza wykazu blokują dodanie. Dodaj folder przed wyłączeniem dostępu. Zmiany nazw plików z bieżącego
importu FTP są dozwolone w obrębie tego samego importu.

`tests/test_lan_ftp.py` sprawdza m.in. transfer pasywny, przerwanie transferu i import z podfolderami. Próby na PS5 z
FileZillą i Eksploratorem plików Windows, w tym przesłanie i dodanie gry z USB exFAT, są do wykonania.
