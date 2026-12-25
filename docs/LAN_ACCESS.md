# Dostęp przez sieć (import przez WWW i FTP)

[English version](en/LAN_ACCESS.md)

Wersja do prób na PS5. W tej gałęzi przełącznik „Dostęp przez sieć” jest ponownie widoczny.
Po włączeniu możesz przeglądać pliki, dodawać nowe gry i dogrywać pliki do istniejących gier.
Obie usługi działają tylko przy otwartej aplikacji. [Gry lokalne](LOCAL_GAMES.md)

**Włączaj dostęp wyłącznie w zaufanej sieci.** Każdy, kto ma kod, może dodawać pliki do folderów gier,
w tym pliki wykonywalne. Po transferze wyłącz dostęp. HTTP i FTP nie szyfrują danych.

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

Konsola udostępnia HTML, CSS, skrypt, fonty Barlow i świąteczne tło. Strona korzysta z palet Steam, Epic,
GOG i świątecznej z `ui_theme.h`. Gdy karta jest widoczna i nie trwa operacja, co 5 sekund sprawdza motyw
konsoli. Zmiana nie przerywa parowania ani transferu. Język polski lub angielski wybiera nagłówek
`Accept-Language`, w pozostałych przypadkach język aplikacji. Teksty `lan.web.*` pochodzą z wbudowanego katalogu.

1. **Kod parowania** — poprawny daje ciasteczko sesji (`pcgl`, 128 losowych bitów, `HttpOnly`, `SameSite=Strict`, bez daty
   ważności) i osobny token CSRF. Strona zapisuje token dla adresu i portu w pamięci karty, więc odświeżenie tej karty
   zachowuje parowanie. **5 błędnych kodów → blokada na 60 s** dla wszystkich. Aktywne są najwyżej 4 parowania (najstarsze wypada).
2. **Nośniki** — pamięć wewnętrzna, USB 1–8, pamięć rozszerzona, dysk SSD M.2: wolne miejsce i miejsce „na gry” = wolne
   − zapas aplikacji (`APP_PATHS_CONSOLE_RESERVE` 60 GiB na `/data`, `STORAGE_EXT_RESERVE` 16 GiB na `/mnt/ext*`) − 64 MiB.
   Pamięć wewnętrzna tylko wtedy, gdy katalog prywatny leży w `/data` (jak `APP_PATH_LOCAL`).
3. **Importuj grę** — wybierz nośnik, nazwę nowego folderu oraz folder gry lub pojedyncze pliki.
   Przeglądarka deklaruje liczbę plików podczas tworzenia importu. Każdy plik trafia strumieniem do pliku tymczasowego
   `.pcgl-upload-v2-<32 cyfry szesnastkowe>.pcgl-part` tworzonego na wyłączność w katalogu `ps5pcgl-import` nośnika.
   W pamięci wewnętrznej ten katalog leży w katalogu prywatnym aplikacji. Po synchronizacji plik trafia do nazwanego
   folderu importu i zostaje zapisany w wykazie w pamięci.
4. **Gotowe do dodania** — przeglądarka pokazuje **„Dodaj jako grę lokalną”** po zapisaniu wszystkich zadeklarowanych plików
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
5. **Przeglądanie plików** — wybierz nośnik i zakładkę `Games` lub `ps5pcgl-import`. Kliknij nazwę folderu,
   żeby wejść do środka. Wróć przez nazwę nośnika lub folderu na pasku ścieżki. Lista pokazuje do 256 pozycji
   na stronę i rozmiary plików. Po zmianie dysku lub zakończeniu transferu FTP wybierz **Odśwież**.
   Rozwijana lista **Gry lokalne** pokazuje gry wykryte przez skan biblioteki.
6. **Dograj pliki** — w `Games` otwórz folder istniejącej gry i ewentualnie podfolder. Wybierz pliki albo folder
   i kliknij **Wyślij na konsolę**. Przy dogrywaniu zostaje nazwa wybranego folderu. Przy imporcie nowej gry
   jego nazwa jest proponowaną nazwą gry. Dogrywanie nie wymaga ponownego dodawania gry do biblioteki.
   Każdy ukończony plik zostaje na dysku. Kolizja nazw przerywa wysyłanie, a dotychczasowy plik pozostaje bez zmian.

## 3. Bezpieczeństwo

| Zagrożenie | Ochrona |
| --- | --- |
| Dostęp spoza domu | Gniazdo tylko na prywatnym IPv4 konsoli (nigdy `0.0.0.0`), połączenia tylko z tej samej sieci /24 (inne zamykane bez odpowiedzi), serwer działa tylko przy włączonym przełączniku |
| Zgadywanie kodu | 6 cyfr, 5 prób, potem 60 s blokady; porównanie w stałym czasie |
| CSRF / inne strony | Ciasteczko `SameSite=Strict` oraz `X-PCGL-Token` są wymagane w każdym uwierzytelnionym żądaniu API, w tym `/api/state` i `/api/session`. Jeśli przeglądarka podaje `Origin`, musi on odpowiadać adresowi serwera. |
| DNS rebinding | Nagłówek `Host` musi być dokładnie `<IP>:<port>` (inaczej 421) |
| Ścieżki | Nowe nazwy mają 1–120 bajtów ze zbioru ASCII `[A-Za-z0-9 _.,'()+&!#@=~[]{}-]`. Wykluczone są kropka lub spacja na brzegach, nazwy zarezerwowane przez Windows i końcówka `.pcgl-part`. Istniejące nazwy w `Games` mogą zawierać UTF-8. Ścieżka w imporcie lub pod `Games` ma do 16 członów i mniej niż 512 bajtów. |
| Dowiązania | PS5 sprawdza łańcuch katalogów przez `lstat`, porównuje urządzenie i numer i-węzła z otwartym deskryptorem przez `fstat` i używa `O_NOFOLLOW`. Pliki tymczasowe mają losowe nazwy i są tworzone przez `O_EXCL`. Przed publikacją serwer ponownie otwiera miejsce docelowe i odrzuca zajętą nazwę. |
| Zakres zapisu | WWW i FTP pozwalają na import oraz tworzenie nowych plików i podfolderów w istniejących grach. W `Games` nie można zdalnie usuwać, zmieniać nazw, pobierać ani zastępować plików. Nowy katalog gry w `Games` powstaje po weryfikacji importu. |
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

W kompilacji z adresem logów skan biblioteki uruchamia sondę tylko do odczytu, także przy wyłączonym dostępie.
`local.scan 46` z wartością 128 oznacza sprawdzane ścieżki. Poprzedni kod sprawdzał eksporty libkernel.
W logach z PS5 maska wynosiła 0, otwarcie USB zwracało `EINVAL` (111), a odczyt metadanych pamięci wewnętrznej
`ENOSYS` (102). Nowa ścieżka aplikacji natywnej używa zwykłych operacji na plikach bez wywołań `*at`.

Kody mają postać `100 + 10 × indeks + etap`. Indeks 0 oznacza pamięć wewnętrzną, 1–8 USB, 9 pamięć rozszerzoną,
10 M.2. Etap 0 podaje stan ze zwykłego skanu. Etapy 1–4 podają 0 albo errno dla otwarcia nośnika, odczytu
metadanych, otwarcia katalogu nadrzędnego importu i sprawdzenia miejsca. Etap 5 otwiera katalog główny nośnika
i czyta do czterech pierwszych wpisów z pominięciem `.` i `..`. Zwraca 0 także dla pustego katalogu, a przy błędzie
otwarcia lub odczytu podaje errno. Porównaj `110–115` dla USB 1 oraz `200–205` dla M.2 z `storage.target`.
Sam odczyt nie potwierdza zapisu.

## 5. Ograniczenia

- Strona odrzuca zestaw plików z nazwami spoza dozwolonego ASCII. Grę z takimi nazwami należy skopiować przez USB.
- Przerwany plik przesyła się od początku. WWW przyjmuje jeden zapis naraz. Podczas wysyłania przez FTP strona zwraca komunikat o zajętości przy próbie zapisu lub dodania gry.
- Inna podsieć niż /24 konsoli (np. telefon w sieci gościnnej) jest odrzucana.
- Wykaz wygasa po zatrzymaniu serwera. Nieukończone foldery pozostają w katalogu importu i można je usunąć ręcznie.
- Aplikacja na PS5 nie ma atomowej zmiany nazwy z zakazem nadpisania. WWW i FTP współdzielą blokadę zapisu.
  Inny program może zmienić katalog lub plik między ostatnim sprawdzeniem a operacją. Podczas transferu
  nie modyfikuj tych samych folderów innym narzędziem.

## 6. Testy

`tests/test_lan_web.py` i `tests/test_lan_ftp.py` używają prawdziwych gniazd na pętli zwrotnej oraz katalogów
tymczasowych. `tests/test_lan_console.py` powtarza oba zestawy z obsługą ścieżek z PS5 i symuluje brak informacji
o liczbie dowiązań (0 zamiast 1, jak na PFS). Testy obejmują m.in. oba dyski,
zmiany nośników, parowanie, próby wyjścia poza folder, kontrolę nazw, przerwane zapisy i integralność importu.
`tests/test_ui_bridge.py`, `tests/test_app_shell.py` i `tests/test_ui_screens.py` sprawdzają ustawienia, motywy
i zatrzymanie serwera. Na konsoli trzeba oddzielnie sprawdzić M.2 oraz USB exFAT, oba protokoły i start gry.

## 7. Dostęp przez FTP

Włącz **Dostęp przez sieć** i użyj adresu FTP z panelu. W FileZilli wybierz zwykłe połączenie FTP bez TLS.
Pozostaw domyślny tryb pasywny, transfer **Auto** i domyślną liczbę połączeń. W Eksploratorze plików Windows
wpisz adres FTP w pasku adresu. W obu klientach podaj użytkownika `ps5` i **ten sam 6-cyfrowy kod co w przeglądarce**.

| Ustawienie | Wartość |
| --- | --- |
| Port sterujący | Pierwszy wolny port TCP z 9050–9059. Panel pokazuje wybrany port. |
| Port danych | Jeden port TCP z 9060–9069 na transfer lub listowanie (`PASV` / `EPSV`). Gniazdo przyjmuje dane tylko z IPv4 połączenia sterującego. |
| Widoczne nośniki | `/internal`, `/usb0`–`/usb7`, `/extended` i `/m2`, zależnie od dostępności. Widoczne są tylko katalogi importu i istniejące korzenie gier lokalnych pod nazwą `Games`. |
| Katalog importu | Wewnątrz `/<nośnik>/ps5pcgl-import/` można tworzyć foldery, przesyłać i pobierać pliki, zmieniać nazwy i usuwać pliki lub puste foldery. W `Games/<istniejąca gra>/` możesz przeglądać pliki i tworzyć nowe pliki (`STOR`) i podfoldery (`MKD`). |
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
