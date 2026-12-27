# Steam Online dla programistów

[English version](en/STEAM_ONLINE_INTEGRATION.md)

[Instrukcja gracza](STEAM_ONLINE.md) · [Runtime .45](RUNTIME_45.md) · [Pochodzenie kodu](DEPENDENCIES.md)

- `scripts/native_app.py` kompiluje moduł [steam_online](../steam_online) i wspólny rdzeń pomocników. LLVM 18 buduje oba pliki PE ze źródeł. Przed pakowaniem porównujemy ich SHA-256 z `host_sha` w `client.c`. Pliki Valve pozostają poza pakietem aplikacji.
- Po instalacji sprawdzamy pełny wykaz z archiwum. Przy kolejnych uruchomieniach sprawdzamy sumy plików DLL i EXE, dopuszczając zmiany danych klienta. Dodatkowe programy i biblioteki w katalogu klienta oraz w `bin` są odrzucane. Wątek sesji ponownie sprawdza tylko wybranego pomocnika i ładowane przez niego biblioteki. Sprawdzanie sum można anulować.
- Skan CEG pomija metadane instalacji, redystrybucje i programy bez sygnatury PE. Ograniczenia przeszukiwania oznacza pole `SoCeg.incomplete`. Trafienia zachowują ważność, a niepełny skan bez trafień oznacza zwykły start online ze wskazówką. Przy CEG pięć wpisów zajmują wyłącznie wymagane zmienne. Ustawienia gracza zostają w profilu.
- Usuwamy tylko rozpoznane pliki częściowe. Instalator zachowuje bieżące archiwum, a Warsztat sprząta po pełnej liście i po usunięciu elementu. Niepełna lista nie upoważnia do sprzątania.
- `provider_steam.c` rejestruje opcjonalne funkcje w `SteamNative`. Wątek sesji odbiera pole 6 odpowiedzi QR i zdarzenia 766/767. Wysyłka 716/815 następuje poza odbiornikiem po zgodzie. UI dostaje wiersze z kluczami i18n i tekstem do wyświetlenia.
- Pod blokadą gry przywracamy oryginały, skanujemy CEG i rezerwujemy w `build_spec` cztery albo pięć wierszy. Pliki `pending-*` powstają przed przekazaniem. Po udanym `so_cleanup` wpis przechodzi do `kept-*` przy zgodzie właściciela lub znika. Wpisy `ids-*` pozwalają wycofać własne pliki ID przy powrocie offline. Katalog `steam-online` i dane przekazania pozostają prywatne.
- Warsztat działa w jednej operacji między sesjami. Po zmianie odnawiamy ACF, a po instalacji emulacji także `mods.json`. Nie przenosimy zgody w presetach.

Testy na hoście uruchamiają `python3 -m unittest tests.test_steam_online tests.test_runtime45` oraz `python3 steam_online/tests/run.py --toolchain .toolchain`. Opcja `--fork` przyjmuje także drzewo po 0165 i sprawdza wtedy gotowy kod tytułu.

## System plików tytułu i start gry

Próba na 13.60 dotarła do `library()` i pozostawiła ACF. Zapis sesji następuje dopiero po `prepare_game()`. Przy starcie z biblioteki i z kafelka z zachowaną sesją aplikacja najpierw tworzy [wpis w bibliotece Steam](STEAM_INSTALL_L2.md), a następnie usuwa starą konfigurację rejestru, przywraca Steam API i zapisuje identyfikatory gry. Nie wymaga to zmian w środowisku ani plikach PE.

**Dlaczego gra pozostaje na Z:** `pw_wine_launch_parse` akceptuje obie litery dysków. W wersji .45 `native/wine64_main.c` przekazuje program do Wine i przelicza katalog roboczy za pomocą `pw_wine_launch_host_dir` z `src/pw_wine_launch.c`. C: staje się fizyczną ścieżką w `drive_c` prefiksu. Po nieudanym wyszukaniu tylko funkcje opakowane przez Wine sprawdzają `.pw-symlinks`. `pw_cwd_set` zapisuje ścieżkę po uproszczeniu składni. Natywne `pw_game_ini_cleanup` szuka później `runtime.ini` pod fizyczną ścieżką i może nie znaleźć pliku gry. Test z `--fork` uruchamia rzeczywiste funkcje mapowania oraz `pw_cwd_links_parse`/`pw_cwd_follow` na wygenerowanej tabeli. Potwierdza, że tylko Wine rozwiązuje ten alias na C:.

- W profilu `windows_dir` pozostaje puste. Program, katalog roboczy, zapisy obok gry, reguły Cloud `GameInstall` i pliki ID odnoszą się do rzeczywistej instalacji. Valve korzysta z `libraryfolders.vdf` i zgodnego manifestu na C:. `PW_HELPER` prowadzi bezpośrednio do prywatnego klienta na Z:. Pliki gotowości i sesji znajdują się w `drive_c/ps5pcgl`.
- Osobny mechanizm przekazania sterowania z programu startowego do gry potrzebuje dwóch wierszy środowiska. Tryb online rezerwuje cztery lub pięć z dostępnych pięciu. `dos_to_rel` przyjmuje wyłącznie Z:, a `game_launch_finish` pomija takie przekazanie po starcie online. `runtime_session_find` łączy nagłówek dziennika z wpisem startu według gry i czasu. Klasyfikacja awarii, argumenty powrotu i stan sesji korzystają z zapisów sesji, profilu i dziennika niezależnie od aliasu w bibliotece.

### Audyt systemu plików

`scripts/native_app.py` wybiera funkcje dla GPU. Dezasemblacja w `platform-shims.txt` pokazuje działanie funkcji zastępczych, a `platform/src/directory.c` z przypiętego SDK wyjaśnia rejestrację deskryptorów. Udany zapis konta, indeksu i manifestu potwierdza działanie odpowiednich operacji w pamięci wewnętrznej. Testy na hoście zakładają możliwość odmowy zmiany praw i synchronizacji katalogu na USB. Z samej dezasemblacji nie wynikają kody błędów konkretnego woluminu.

| Wywołanie lub warunek | Działanie w tytule | Miejsce i obsługa |
| --- | --- | --- |
| `symlink` | Zwraca `EPERM` | `runtime_prospero.c` tworzy ograniczoną tabelę Wine dla trybu online. Offline zachowuje dotychczasowe dowiązanie lub ścieżkę zapasową. |
| `readlink` | Błąd `lstat` lub `EINVAL` dla istniejącego obiektu | Tylko rzeczywisty `S_ISLNK` przy tworzeniu i usuwaniu. Aplikacja odrzuca nieczytelne dowiązanie i nie czyta tabeli przez dowiązanie. |
| `link` | Zwraca `EOPNOTSUPP` | Opcjonalne `redist_pool.c` używa wtedy zmiany nazwy. Przywracanie Steam i zapis ID nie wymagają dowiązań twardych. |
| `access` | `F_OK` przez stat, wykonanie według praw, odczyt i zapis przez prawa lub otwarcie | Start online sprawdza wyniki rzeczywistego otwarcia i zapisu. `psfwd_tile.c` sprawdza okładkę podczas osobnej operacji tworzenia kafelka. |
| `statvfs`, `fstatvfs` | Po stat zwracają stałe 32 KiB na blok, 64 GiB łącznie i 16 GiB dostępne | Te wartości nie decydują o starcie. `release_fetch_space` i kontrola prefiksu używają `app_paths_free_bytes` i funkcji jądra `fstatfs`. |
| `futimens`, `utimensat` | Zwykłe czasy tracą dokładność poniżej mikrosekundy. Dwa NOW lub null działają, mieszane wartości specjalne dają `ENOSYS`. | Brak wywołań. Cloud używa `futimes`. `online_refresh` sprawdza nagłówek i zmienia cyfry czasu przez `pread`/`pwrite` oraz synchronizację pliku. |
| `posix_fallocate` | Rozszerza zwykły plik zerami po 16 KiB, zwraca numer błędu | Brak wywołań. `so_partial`, `so_range`, rozpakowanie i Warsztat sprawdzają wyniki zapisu strumieniowego. |
| `openat`, `mkdirat`, `fstatat`, `renameat`, `unlinkat` | Odtwarzają ścieżki w buforze 1024 bajtów. Rejestr mieści 64 katalogi. Niezarejestrowana baza względna daje `ENOSYS`. Zmiana nazwy rozwiązuje obie bazy. | `storage.c` otwiera korzenie przez `AT_FDCWD` i przechodzi po komponentach. `client.c`, `ceg.c`, `session.c`, `steam_online_store.c`, Warsztat i `game_data.c` używają zarejestrowanych baz. Zwykłe `open` i `dup` nie służą jako bazy. Operacje odbywają się kolejno przy zatrzymanym Wine. |
| `fdopendir`, `dirfd`, `closedir` | Strumień przejmuje deskryptor bez nowej rejestracji ścieżki. Zwykły plik daje `ENOTDIR`. | CEG, klient, Warsztat, częściowe pobrania, usuwanie drzew i odczyt dziennika korzystają z zarejestrowanych otwarć. Przy błędzie zamykamy deskryptor. `steamworks_restore` i Cloud na konsoli używają `getdents`. |
| `O_NOFOLLOW`, `AT_SYMLINK_NOFOLLOW`, `fchmodat` | Otwarcie przekazuje flagi. Stat wybiera `lstat`. `fchmodat` ignoruje flagi i wywołuje `chmod`. | Nie używamy `fchmodat`. `so_dir` otwiera kolejne katalogi. Prefiks sprawdza rzeczywiste katalogi nadrzędne. Pliki prywatne odrzucają dowiązania. `steamworks_layer.c` ujednolica `EMLINK`/`ELOOP`. Reset i usuwanie danych nie rozpoznają celów z tabel. |
| `st_nlink` | PFS może zwracać zero. Wielokrotne dowiązania są ryzykowne dla własnych plików. | `so_file`, `so_atomic`, `so_partial`, CEG, wykaz klienta, znaczniki pending/kept, odświeżanie i tabela Wine akceptują zero lub jeden. Większe wartości odrzucają lub pomijają. Kontrola ustawień dopuszcza zero tylko w prywatnym katalogu. Zwykłe pobieranie wydań wymagające jednego dowiązania leży poza tym torem. Online używa własnych plików częściowych i `release_fetch_unzip`. |
| `fchmod`, `fsync` plików i katalogów | Próba potwierdza działanie użytych operacji w pamięci wewnętrznej. Błędów zapisu nie wolno ukrywać. | `private_dir`, `kept`, tworzenie sesji i prywatne pliki wymagają 0700/0600. Zmiana klienta, potwierdzenia, znaczniki, sprzątanie, rejestr, profile i dziennik startu nadal sprawdzają synchronizację. Nieudane usuwanie sesji zachowuje indeks do ponowienia. Steamworks i Cloud synchronizują dane i próbują synchronizować katalog. |
| USB exFAT | Bez rozróżniania wielkości liter, dowiązań i praw uniksowych | Plik ID i znacznik tworzymy na wyłączność bez chmod. Zgodny plik dostarczony z grą pozostaje, obcy numer blokuje start. Usuwamy tylko oznaczony plik o identycznej treści. Pamięć podręczna instalacji i eksport Warsztatu nie wymagają zmiany praw. Dane logowania pozostają prywatne. |

`steam_online_app.c` zleca operacje na plikach. Lista znajomych, menu, subskrypcje i rozpoznawanie interfejsów nie dodają baz dla ścieżek względnych. `game_online_originals` przywraca oryginały przed skanowaniem. `steamworks_restore` sprawdza oryginał, synchronizuje plik tymczasowy w tym samym katalogu i zmienia jego nazwę. Prefiks, rejestr, presety, profil, lista i dziennik startu pozostają w pamięci wewnętrznej. Po Cloud ponownie sprawdzamy konto. Anulowanie lub odmowa LoadExec wycofuje przekazanie. Odzyskiwanie usuwa dane logowania poza jawną zgodą tego samego właściciela. Indeks ID pozostaje do czasu sprzątania z aktualnym katalogiem gry.

### Numery etapów awarii

Ekran wskazuje Steam Online i przetłumaczoną przyczynę. Pole `codes` zgłoszenia zawiera ten sam `online=N` z `steam_online_stage.h`. Dodajemy tylko dozwolony numer. Do pola nie trafiają nazwy, identyfikatory, ścieżki ani swobodny tekst.

| Kody | Operacje po kolei |
| --- | --- |
| 100–107 | Obsługa przez środowisko, odzyskiwanie, stare ID, oryginały, skan CEG, kontrola trybu, rezerwacja, instalacja klienta |
| 108–115 | Wybór programu, prefiks, usuwanie Steam2, plan środowiska, logowanie, indeks pending, autoryzacja, znajomi |
| 116–123 | Sprawdzenie klienta, sprzątanie, katalog sesji, biblioteka/ACF, **120 dowiązanie biblioteki**, **121 rejestr**, **122 przywracanie Steam API**, **123 pliki ID gry** |
| 124–130 | Zaproszenia, zapis sesji, kafelek, profil, lista i kontrole startu, **129 odświeżenie po Cloud**, **130 uruchomienie środowiska** |
| 200–213 | 200 plus sprawdzony etap awarii `PW_ONLINE` od 0 do 13. Przykładowo 208 oznacza odmowę logowania. |

Uruchom `python3 -m unittest tests.test_steam_online tests.test_steam_install_l2 tests.test_steam_online_privacy tests.test_issue_report`. Test integracji podstawia konto, klienta i mechanizm uruchamiania. Obejmuje pamięć wewnętrzną i USB dla x64 oraz 32-bitowego CEG. Osobny zestaw z `--reuse-hosts` porównuje gotowe programy z przypiętymi sumami, a `--fork` dodaje test ścieżek na źródłach Wine. Archiwa Valve są tylko danymi wejściowymi. Na konsoli trzeba jeszcze sprawdzić wykrycie gry przez Valve, logowanie i gotowość pomocnika, rzeczywiste LoadExec, zapis obok gry i powrót z obu nośników.

### Etapy startu tytułu

Pole `online_failure` jest przeznaczone dla dokładnych wpisów pomocnika, a `online_start_stage` dla startu tytułu. Ekran wyniku i zgłoszenie pokazują ten sam numer. Sprawdzony niezerowy etap pomocnika ma pierwszeństwo. Etap zero bez nowszych danych zachowuje kod 200. Pozostawiony znacznik ID nie jest podstawą do odgadywania etapu. [Runtime .45](RUNTIME_45.md) opisuje format prywatnych wpisów i kontrolę importów.

| Kod | Ostatnia informacja przed błędem |
| --- | --- |
| 220 | Tytuł wybrał tryb online, brak wyniku otwierania kanału |
| 221 | Otwieranie lub przygotowanie kanału, errno w `channel` |
| 222 | Żądanie uruchomienia pomocnika, brak potwierdzenia procesu potomnego |
| 223 | Potwierdzenie procesu lub oczekiwanie na pomocnika |
| 224 | Kontrola odpowiedzi o gotowości przed zezwoleniem na start gry |
| 225–227 | Limit czasu, wczesne zakończenie pomocnika, błąd programu ładującego lub mechanizmu serwera |
| 228–230 | Brak programu, niedostępne środowisko, niedostępne gniazdo serwera Wine |
| 231–232 | Błędne potwierdzenie gotowości, błąd mapowania ścieżki |

**Potwierdzone w źródłach.** Dla środowiska wewnątrz aplikacji `wine64_main.c` wybiera `pw_child.elf` i ntdll z katalogu pakietu. Samodzielny tytuł sprawdza app0 i ścieżkę w piaskownicy. `pw_helper_start` mapuje `Z:/data/.../client/steam.exe` lub `steam-ceg.exe` na rzeczywisty plik i zamienia ukośniki dla Wine. `pw_helper_env` zachowuje `WINEPREFIX` i `WINEDEBUG=-all`, usuwa zmienne startowe pomocnika i rodzica oraz dodaje flagi pracy w tle. Proces potomny otrzymuje gniazdo serwera, odtwarza środowisko i uruchamia Wine z bezwzględną ścieżką Windows. READY programu ładującego potwierdza uruchomienie wątku Wine. Nie dowodzi wykonania pierwszej instrukcji PE.

Pomocnik PE wyznacza `g_dir` przez `GetModuleFileNameW`. Pliki sesji i odpowiedzi mają bezwzględne ścieżki pod `C:\ps5pcgl`. Jeszcze przed `SetCurrentDirectoryW` pomocnik szuka obok programu `.slots64` lub `.slots32` i bibliotek klienta. Przed `ClientResult(SHC_BEGIN)` sprawdza sesję, tabelę, tożsamość plików i układ interfejsów. Ta funkcja tworzy obok programu `.client-result.tmp`, zapisuje 65 bajtów, synchronizuje, zamyka i przenosi plik do `.client-result` przed załadowaniem DLL Valve. Brak wyniku może oznaczać brak startu PE, błąd wcześniejszej kontroli lub brak możliwości zapisu.

**Tylko na konsoli.** Aplikacja tworzy prywatne katalogi i programy z prawami 0700, a pliki sesji i tabel z 0600. Proces potomny korzysta z uprawnień elfldr. Udane otwarcie przez rodzica nie potwierdza możliwości przejścia przez oba drzewa, odczytu sesji i tabel ani tworzenia, synchronizacji i zmiany nazw w obu katalogach przez proces potomny. Na obu architekturach sprawdź kolejność `spawned`, `wait`, `status` i `game`. Zachowaj prawa dostępu i nie kopiuj danych konta do dziennika.

## Wybór i zgodność klienta

Przy pierwszej instalacji online i w wątku ustawień pobieramy `steam_client_win64` przez HTTPS z weryfikacją certyfikatu, ogólnym nagłówkiem User-Agent i bez danych konta. Czytamy tylko pierwszy kompletny obiekt `win64`. Decyzja gracza dotyczy dokładnie tego opisu `bins_win64`, który pokazano w oknie. Wspólny wątek wyklucza równoczesną aktualizację aplikacji lub runtime’u. Blokada gry wyklucza start i zadania Warsztatu. Suma wykazu plików trafia do prywatnego katalogu nadrzędnego poza folderem klienta. Sprawdzamy nowy katalog przed przeniesieniem starego. Po przerwaniu drugiej zmiany nazwy odzyskujemy starą wersję.

`resolver.c` czyta sekcje PE z pliku jako dane. Z RTTI MSVC odnajduje główną tablicę metod każdej klasy mapującej i sprawdza nazwy wskazywane względem RIP lub przez instrukcje push z adresem. Licencję sprawdzamy publicznym SteamApps009. Prywatny odpowiednik służy wyłącznie do sprawdzenia przesunięcia (181 na 182). W CEG usługa udostępnia nazwany eksport `SteamService_StartThread`.

Sam napis Napis `CLIENTENGINE_INTERFACE_VERSION005` i pięć wzorców kodu służą do kontroli wstępnej. Między badanymi wersjami tablica silnika wzrosła z 81 do 84 wpisów. Przed załadowaniem DLL pomocnicy odtwarzają tablicę metod z pliku o sprawdzonej sumie. Dla znanej sumy wymagamy też zgodności z zapisanym układem. Nowa suma jest dopuszczalna po jednoznacznym rozpoznaniu każdej metody. Indeksy mają 16 bitów, a limit wyszukiwania wynosi 512 wpisów. Starsze tablice bajtowe odtwarzamy lokalnie.

Na obu architekturach w obu pakietach konstruktory umieszczają `IClientUserMap`, `IClientFriendsMap` i `IClientSharedConnectionMap` w polach zwracanych przez pozycje 8, 13 i 69 (24, 32, 280 bajtów w x64 i 20, 24, 148 w x86). Pozycja 14 zwraca `IClientUtilsMap` z rekordu kanału. Każda klasa dziedziczy odpowiedni interfejs z przesunięciem zero przez `InterfaceMapBase`. Pomocnicy wymagają dokładnej tablicy `CSteamClient` oraz niezerowych uchwytów użytkownika i kanału z pozycji 2. Przed wywołaniem metod zwróconych interfejsów oraz ponownie przed przekazaniem tokena sprawdzają wskaźniki tablic, lokalizatory obiektów RTTI, główny łańcuch niewirtualnych klas bazowych i adresy metod w załadowanej DLL. Jedynie sam wskaźnik tablicy może pochodzić ze sterty. Odczytuje go system. Kontrole potwierdzają układ interfejsów, ale nie dowodzą znaczenia dowolnego przyszłego kodu maszynowego.

Prywatny zapis instalacji wiąże wykaz plików i obie tablice 16-bitowych indeksów z bibliotekami DLL. Każdy pomocnik porównuje wszystkie 40 bajtów indeksów i wywołuje metody wyłącznie według własnej odtworzonej tablicy. Kopia na dysku służy do porównania. Bufor wykazu ma limit 256 KiB. Zapis po przerwanej instalacji można zastąpić, tylko jeśli nie należy do bieżącej ani poprzedniej wersji. Zmiana wersji aplikacji lub sumy któregokolwiek pomocnika powoduje ponowne ustalenie metod z lokalnych plików, także dla brakujących trybów.

Wątek ustawień zajmuje `game_lock` na czas odzyskiwania oraz ponownie na czas końcowej kontroli tożsamości i zamiany katalogów. Pobieranie, rozpakowanie, weryfikacja, zgłaszanie postępu i zamknięcie możliwości anulowania odbywają się poza blokadą. Wątek zwalnia muteks aktualizacji przed próbą zajęcia blokady gry. Przy końcowej zamianie ponawia próbę zajęcia blokady przez maksymalnie dwie sekundy. Pierwsza instalacja w trakcie startu gry już odbywa się pod jej blokadą. Naprawa może zastąpić tę samą wersję tylko po nieudanej weryfikacji. Cofnięcie wersji wymaga jawnego wyboru pakietu awaryjnego dla trybu, który nie działa lub nie jest obsługiwany.

Pomocnik zapisuje trwale tryb i sumę klienta przed pierwszym `LoadLibrary`, a przed logowaniem zastępuje ten znacznik. Etapy 04, 05 i 13 uruchamiają odzyskiwanie od razu. Tak samo działają dwa niedokończone wczesne starty lub trzy kolejne wyniki `RETRY` w jednym trybie. `PASSED` zeruje licznik tego trybu. Wpis o nieudanym starcie dla danej aplikacji i pomocników pozostaje po przywróceniu kopii lub instalacji awaryjnej. Wycisza propozycje przy starcie i dodaje ostrzeżenie przy ręcznym sprawdzaniu. Etap 07 oznacza niezgodność interfejsu. Tylko potwierdzona niezgodność niesprawdzonej wcześniej DLL może wykluczyć wersję dla danego trybu, wersji aplikacji i sum pomocników. Błędy plików, alokacji, uchwytów, logowania i sieci nie powodują takiego wykluczenia.

Odzyskiwanie zapisuje akcję w dzienniku przed usunięciem `.client-result`. Błędne wpisy usuwa. Ponowienie po utracie zasilania nie nalicza tego samego startu dwukrotnie. Zachowujemy `.client-prior` do potwierdzenia gotowości wszystkich trybów poprzedniej wersji lub do trzeciego udanego startu nowej. Po nieudanej próbie przywracamy kopię albo proponujemy 1792618285, jeśli kopii nie ma. Kontrola miejsca uwzględnia nowy katalog i archiwum obok zachowanych klientów.

Uruchom `steam_online/tests/run.py` z opcjami `--valve VDF ZIP --second VDF ZIP`, aby sprawdzić obie wersje, zmodyfikowane pliki i aktualizację. Nie uruchamiaj ani nie dodawaj do repozytorium materiałów wejściowych.
