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
| Start gry | Serwer zatrzymywany jak przy wyłączeniu (zasoby dla gry, żadnych zapisów na nośnikach w trakcie gry); po grze wiersz pokazuje Wyłączone — gracz włącza go ponownie (nowy kod) |
| Wyłączenie / wyjście z aplikacji | Serwer kończy pracę, port jest wolny, rozpoczęte wysyłanie jest przerywane (plik `.pcgl-part` usuwany), sesje przeglądarek wygasają |
| Błąd startu | Wiersz zostaje „Wyłączone”, opis: brak sieci lokalnej albo zajęte porty; ponowny wybór próbuje jeszcze raz |
| Port | Pierwszy wolny z 9040–9049 (9030–9039: strona logowania GOG, 9022: diagnostyka) |

Podczas pracy opis pokazuje też: „Trwa odbieranie pliku z przeglądarki” oraz blokadę po błędnych kodach.

## 2. Strona w przeglądarce

Strona jest wbudowana w aplikację (HTML + skrypt `/app.js`, bez zasobów z zewnątrz), po polsku albo angielsku według
nagłówka `Accept-Language` (inaczej: język aplikacji). Teksty pochodzą z wbudowanego katalogu (`lan.web.*`, chronione jak
`lan.page.*` — plik języka społeczności ich nie zmieni).

1. **Kod parowania** — poprawny daje ciasteczko sesji (`pcgl`, 128 losowych bitów, `HttpOnly`, `SameSite=Strict`, bez daty
   ważności: znika z serwerem) i token CSRF dla skryptu. **5 błędnych kodów → blokada na 60 s** (dla wszystkich).
   Najwyżej 4 sparowane przeglądarki naraz (najstarsza wypada).
2. **Nośniki** — pamięć wewnętrzna, USB 1–8, pamięć rozszerzona, dysk SSD M.2: wolne miejsce i miejsce „na gry” = wolne
   − zapas aplikacji (`APP_PATHS_CONSOLE_RESERVE` 60 GiB na `/data`, `STORAGE_EXT_RESERVE` 16 GiB na `/mnt/ext*`) − 64 MiB.
   Pamięć wewnętrzna tylko wtedy, gdy katalog prywatny leży w `/data` (jak `APP_PATH_LOCAL`).
3. **Nowa gra do folderu importu** — nośnik, nazwa nowego folderu, wybór folderu gry (albo pojedynczych plików), „Wyślij na
   konsolę”. Pliki trafiają do `<nośnik>/ps5pcgl-import/<nazwa>/` (pamięć wewnętrzna: `<katalog prywatny>/ps5pcgl-import/`),
   po jednym, strumieniem prosto na dysk do `<plik>.pcgl-part`, po całości `fsync` i zmiana nazwy. Wznawianie przerwanych
   plików: nie ma (folder można usunąć i wysłać od nowa pod inną nazwą).
4. **Foldery importu** — lista folderów w `ps5pcgl-import` każdego nośnika z przyciskiem **„Dodaj jako grę lokalną”**:
   folder jest przenoszony (zmiana nazwy w obrębie tego samego dysku) do korzenia gier lokalnych — `<USB>/Games/<nazwa>`
   (ten sam folder co skan gier lokalnych: z wpisów pasujących do `Games` bez wielkości liter najmniejszy bajtowo, musi być
   prawdziwym folderem; tworzony tylko, gdy żaden wpis nie pasuje) albo `APP_PATH_LOCAL/<nazwa>` — a biblioteka „Lokalne”
   skanuje ponownie (`LOCAL_CMD_RESCAN`). Gra o tej samej nazwie w korzeniu → odmowa; folder z niedokończonym plikiem
   `.pcgl-part` → odmowa 409. Po zmianie nazwy (pliku i folderu gry) `fsync` folderu nadrzędnego.
   Pozostałe pliki `.pcgl-part` (np. zanik zasilania w trakcie wysyłania) są usuwane pod korzeniami importu przy starcie
   serwera (bez wchodzenia w dowiązania).
5. **Gry lokalne** — lista nazw gier lokalnych (tylko tekst).

## 3. Bezpieczeństwo

| Zagrożenie | Ochrona |
| --- | --- |
| Dostęp spoza domu | Gniazdo tylko na prywatnym IPv4 konsoli (nigdy `0.0.0.0`), połączenia tylko z tej samej sieci /24 (inne zamykane bez odpowiedzi), serwer działa tylko przy włączonym przełączniku |
| Zgadywanie kodu | 6 cyfr, 5 prób, potem 60 s blokady; porównanie w stałym czasie |
| CSRF / inne strony | Ciasteczko `SameSite=Strict` + nagłówek `X-PCGL-Token` przy każdej zmianie; nagłówek `Origin` (jeśli jest) musi być adresem konsoli |
| DNS rebinding | Nagłówek `Host` musi być dokładnie `<IP>:<port>` (inaczej 421) |
| Ścieżki | Nazwy tylko z bezpiecznego zestawu ASCII `[A-Za-z0-9 _.,'()+&!#@=~[]{}-]`, 1–120 bajtów, bez kropki/spacji na początku i końcu, bez zarezerwowanych nazw Windows i bez `.pcgl-part`; ścieżka pliku: ≤ 16 poziomów, < 512 bajtów, bez `..`, bez ścieżek bezwzględnych i pustych członów |
| Dowiązania | Każdy folder sprawdzany `lstat` (dowiązanie = odmowa), plik otwierany z `O_NOFOLLOW`, bez nadpisywania istniejących plików |
| Zapis poza importem | Wysyłanie tylko do folderów utworzonych w tej sesji serwera; lista tylko bezpośrednich podfolderów `ps5pcgl-import` |
| Przepełnienie dysku | `Content-Length` wymagane i sprawdzane z wolnym miejscem minus zapas przed pierwszym bajtem; `ENOSPC` w trakcie → plik usuwany |
| Zasoby | Jedno połączenie naraz (kolejka 8), więc jedno wysyłanie naraz; nagłówki ≤ 8 KiB, wiersz żądania ≤ 2 KiB, ≤ 48 nagłówków, ciało logowania ≤ 256 B, pierwszy bajt żądania w 2 s (bezczynne połączenie szybko zwalnia miejsce), całe nagłówki w 10 s, przy wysyłaniu 30 s bez danych = przerwanie; bez `Transfer-Encoding` (501) i `Expect` (417); bufor 256 KiB przez `memory_budget` |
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
| 44 | serwer zatrzymany przez start gry | 0 |

## 5. Ograniczenia

- Nazwy plików spoza zestawu ASCII (np. polskie litery, japońskie znaki) są pomijane przez stronę (licznik „Pominięte pliki”);
  gra z takimi plikami wymaga kopiowania przez USB.
- Brak wznawiania przerwanego pliku i brak równoległego wysyłania (jedno połączenie naraz).
- Inna podsieć niż /24 konsoli (np. telefon w sieci gościnnej) jest odrzucana.
- Start gry zatrzymuje serwer (także przerywa wysyłanie); po grze trzeba go włączyć ponownie.
- FTP: poza zakresem tej wersji.

## 6. Testy

`tests/test_lan_web.py` (ASan/UBSan, prawdziwe gniazda na pętli zwrotnej, foldery tymczasowe jako nośniki), `tests/test_qr.py`
(kod QR adresu), `tests/test_ui_bridge.py` (`lan_web`), `tests/test_app_shell.py` (wiersz Ustawień). Wyniki:
[LAN_ACCESS_VERIFICATION.md](LAN_ACCESS_VERIFICATION.md).
