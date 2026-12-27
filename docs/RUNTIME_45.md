# Runtime 0.2.0-ps5pcgl.45 — Steam Online

[English version](en/RUNTIME_45.md)

Zmiany względem [wersji .44](RUNTIME_44.md) dla aplikacji 1.5.0. Zbudowany 27 grudnia 2026 r. po dwóch próbach na konsoli, jeden przebieg bez porównania powtarzalności. Sumy w części 4 dotyczą tego pakietu.

## 1. Umowa z aplikacją

| Łatka | Możliwość manifestu | Zachowanie |
|---|---|---|
| 0164 | `debug_registers` | Wine 1307 włącza emulację Dr0–Dr7 przy `PW_DEBUG_REGS=1` wyłącznie w drzewie procesów CEG. |
| 0165 | `steam_online` | Tytuł czeka na obowiązkowy proces Steam i obsługuje powiadomienia oraz odpowiedzi L3 + R3. |
| 0166 | `steam_online` | Podczas gry online do dziennika trafiają tylko komunikaty stanu tytułu. |

Wymagana jest też możliwość `child_processes`. Aplikacja odczytuje nowe flagi z zainstalowanego manifestu poza zajętą maską 32-bitową. Wersja .44 nie udostępnia opcji online.

## 2. Gotowość

Tylko ścieżka `ps5pcgl/steam-host.ready` w `PW_HELPER_READY` wymaga potwierdzenia. Przed startem pomocnika wątek Wine otwiera kanał aktualnego prefiksu. Wymagane są działający mechanizm procesów potomnych, sukces pomocnika i wynik `pw_online_ready` równy 1. Limit to 90 s lub 120 s z CEG. Koniec procesu, spóźniona lub błędna odpowiedź przerywają start. Diagnostyka używa kodów stanu i etapu. Pozostali pomocnicy są opcjonalni.

[Zależności](DEPENDENCIES.md) opisują pochodzenie kanału i łatek Wine 1034 i 1059 z Playden. Po zmianie Wine przebuduj cały ntdll według [procedury runtime’u](RUNTIME_BUILD.md).

### Druga próba na 13.60

Aplikacja zapisała tabelę Wine i sesję, a LoadExec uruchomił tytuł. Pierwsza wersja w aplikacji miała 205 importów dynamicznych, samodzielny tytuł 203. W obu tylko `openat`, `unlinkat` i `renameat` nie miały dostawcy dostępnego dla tytułu. Wywołanie pustego wskaźnika pasuje do sygnału 11 i zerowego adresu instrukcji. Funkcje zastępcze aplikacji GPU nie przechodzą do osobno linkowanego tytułu.

Łatka 0165 buduje raz sześć ścieżek kanału pod `<prefiks>/drive_c/ps5pcgl`. Sprawdza każdy katalog przez `lstat`, otwiera ostatni bez podążania za dowiązaniami i porównuje urządzenie oraz numer i-węzła przed użyciem. Natywne `open`, `unlink` i `rename` dostają ścieżki bezwzględne. Nowe pliki powstają z `O_EXCL`, `O_NOFOLLOW` i prawami 0600. Odczyt odrzuca obiekty inne niż zwykłe pliki, wielokrotne dowiązania twarde i zbyt duże dane. PFS może zgłaszać zero dowiązań. Pozostają dotychczasowy muteks i nieblokująca obsługa pada. Katalogi nadrzędne muszą pozostawać stabilne podczas operacji na ścieżkach.

### Kolejne próby na 13.60: start klienta

Po poprawce importów pomocnik kończył się po 0,8 s (etap 226). `steamclient64.dll` przy starcie pyta o kartę przez `CreateDXGIFactory1`. Pomocnik nie ma Vulkana (`winevulkan=d`), a DXGI z DXVK wywołuje wtedy pusty `vkGetInstanceProcAddr`. Dotyczyło to obu znanych wersji klienta.

Pomocnik Steam dostaje teraz własne `WINEDLLOVERRIDES` z wyłączonymi `dxgi`, `d3d8`–`d3d12`, `nvapi64`, `vulkan-1` i `winevulkan`. Bez tej biblioteki klient przyjmuje brak karty i pracuje dalej. Reguły bibliotek z profilu gry go nie dotyczą, a gra i pozostali pomocnicy zachowują swoje.

Od żądania startu do gotowości dziennik prywatny zapisuje wybrane linie pomocnika jako `PW_ONLINE child`: numerowane kroki programu ładującego, `wine: …` oraz `err` z kanałów `module`, `process`, `seh` i `virtual`. Tekst klienta Valve i gry nadal jest odrzucany.

Wynik z 27 grudnia 2026 r., OTXO na USB: dwa starty z rzędu, gotowość po 12,3 s i 8,2 s, normalne wyjście z gry. Ta próba używała kompilacji ze śledzeniem wyjątków. W pakiecie z części 4 śledzenie jest wyłączone.

### Kontrola dostawców importów

`docker/runtime/build-title.sh` zapisuje importy dynamiczne zlinkowanego PIE oraz eksporty bibliotek SDK i lokalnych bibliotek AGC. Po powrocie z kontenera `scripts/runtime_build.py title` sprawdza te dane dla PPSA99995, `--in-title` (`pw.bin` w PPSA99587) i `--control`. Brak plików, pusta lista importów lub symbole bez dostawcy zatrzymują budowę. Tytuł nie może opierać się na `libkernel_sys`, `libkernel_web`, bibliotekach WebKit ani słabych kopiach bibliotek zastępczych. Warianty GPU i CPU aplikacji sprawdzają PIE przed konwersją do `eboot.bin`. Wariant CPU nie dziedziczy funkcji zastępczych GPU.

| Źródło | Dostawca lub kontrola |
| --- | --- |
| 0164, łatka Wine 1307 | Zmiana ntdll nie dodaje kodu do tytułu. Pamięć, mapowanie, sygnały i synchronizacja korzystają z kodu Wine lub eksportów SDK, m.in. `shm_open`, `ftruncate`, `mmap`, `munmap`, `mprotect`, `close`, `pthread_sigmask` i operacji na muteksach. Kontrola tytułu obejmuje PIE. Moduły PRX są osobne. |
| 0165, kanał i powiadomienia | `libkernel.so` dostarcza operacje plikowe, `__error`, lock/trylock/unlock, `kill`, `sysctl` i `sceKernelDlsym`. `libSceLibcInternal.so` zapewnia funkcje tekstowe, formatowanie, `getenv`, `exit` i `atexit`. `pw_helper_channel.c` i `pw_helper_notify.c` przetwarzają bufory bez otwierania plików. |
| Wyszukiwanie w czasie pracy | `environ` i `sceKernelSendNotificationRequest` występują w bibliotece zastępczej jądra. Brak środowiska zatrzymuje start pomocnika. `title_notify` sprawdza wskaźnik funkcji. Kontrola procesu uznaje EPERM za wynik nieznany i sprawdza stan procesu zombie. |
| 0166, diagnostyka | Stałe formaty etapów przechodzą przez filtr prywatny. Przed kolejnym krokiem tytuł czeka na zapis. Obsługa sygnału nadal zapisuje awarię bezpośrednio bez blokady. Filtr pomija zwykłe wyjście Wine i pomocnika. |
| `pw_child.elf` | elfldr uruchamia program z własnym CRT. Osobno sprawdzamy importy względem bibliotek SDK programu wybranych przez `DT_NEEDED` i zachowujemy kontrolę wersji CRT. Wszystkie 74 importy próbnej wersji miały dostawców w `libkernel_web`, `libSceLibcInternal` i `libSceNet`. CRT rozpoznaje kilka nazw biblioteki jądra. |

### Odczyt prywatnej sesji

Wpisy `PW_ONLINE` nie zawierają nazw, ścieżek, danych konta, numerów procesów ani tekstu z programu. Dotychczasowy nagłówek sesji nadal pozwala dobrać dziennik. `begin=1` oznacza początek startu online. `channel=N` zawiera zero lub errno otwierania. `request=1` poprzedza start pomocnika. `spawned=1` potwierdza wątek Wine w procesie potomnym, a `spawned=0` oznacza nieudany start procesu. `helper=N` podaje wynik pomocnika. W `wait=N ms=M` wartości oznaczają brak oczekiwania (0), dokładne potwierdzenie (1), zgłoszony błąd (2), przekroczenie czasu (3), zakończenie procesu (4) i błędne potwierdzenie (5). Dotychczasowy wpis błędu `status=N stage=S` podaje sprawdzony etap pomocnika. `game=1` zezwala na ładowanie gry. `end=N` oznacza inny powód (0), zwykłe wyjście Wine (1), błąd startu (2), przekroczenie czasu zamykania (3) albo odmowę (4). Sygnał awarii może uniemożliwić zapis końca.

Aplikacja przyjmuje wyłącznie pełne rekordy tytułu z liczbowym numerem kolejnym i dziewięcioma cyframi po kropce w czasie. Jawne kody pomocnika 1–13 mają pierwszeństwo. Awaria przed `game=1` dostaje ostatni etap startu. Późniejsza pozostaje awarią gry. Starszy dziennik bez wiarygodnego znacznika nie pozwala ustalić miejsca wczesnej awarii. Zobacz [etapy i kontrolę dostępu pomocnika](STEAM_ONLINE_INTEGRATION.md#etapy-startu-tytułu).

## 3. Weryfikacja i wycofanie

Uruchom `tests.test_runtime45`, `tests.test_runtime_prospero`, `tests.test_runtime_launch` i `tests.test_steam_online`. Sprawdź serię w obu kolejnościach i pakiet po przypięciu sum. Na konsoli sprawdź start offline, odmowę po przerwaniu logowania, zaproszenie, CEG, powrót z kafelka i usunięcie sesji. Przed próbą Steam Cloud wykonaj kopię zapisów.

Przed powrotem do .44 wyłącz zapamiętywanie i wybierz offline. Poniższe polecenia wymagają zachowanego pakietu .44 oraz zgody na wdrożenie.

```sh
python3 scripts/runtime_deploy.py --host "$PS5_HOST" --dry-run --lock ".toolchain/runtime/package/0.2.0-ps5pcgl.44-in-title/UPSTREAM-0.2.0-ps5pcgl.44.json"
python3 scripts/runtime_deploy.py --host "$PS5_HOST" --lock ".toolchain/runtime/package/0.2.0-ps5pcgl.44-in-title/UPSTREAM-0.2.0-ps5pcgl.44.json"
```

## 4. Pakiet

Względem .44 zmieniły się `ntdll.prx`, program tytułu i `pw_child.elf`. Szablon Windows ma te same pliki.

| Plik | SHA-256 |
|---|---|
| `ps5pcgl-runtime-0.2.0-ps5pcgl.45.zip` | `e4da80cb2bbbeaa43fa125425ce3a31cf0839eb409f9f65874ed7584dc464224` |
| `ps5pcgl-template-0.2.0-ps5pcgl.45.zip` | `91a3632de36e40c5b84a82d129800b04d479b2a65d4f1c9a287fe7bc3978f41a` |
| `ps5pcgl-runtime.json` | `a52f56f013391bcaa64fe5c17e3173afc7506db740e553ac21dc3c0117b85cb1` |
| `pw.bin` | `b45fd7c210aca400c3a3c9b80f3f2c36211782b3f27d8f698a22d08b145312c2` |

Archiwum wydania w `dist/release/runtime-0.2.0-ps5pcgl.45/` ma 385 421 237 bajty. Nie zawiera
`lapy.elf` ani `pw.bin`. Pośredni ZIP w `.toolchain/runtime/package/0.2.0-ps5pcgl.45-in-title/`
zawiera jeszcze `pw.bin` i inny manifest. Oba archiwa zawierają `pw_child.elf`.
Zmiana tego pliku zmieniłaby sumę archiwum wydania. `tests.test_runtime45` sprawdza przypięcie
oraz bajty i zawartość lokalnego ZIP-a wydania, jeśli jest dostępny.

## 5. Pliki wykonywalne a zgłoszenia #22, #23, #24 i #26

Przyczyna: `lapy.elf` zbudowany SDK v0.42 kończył się na 14.x przed startem, bo kod startowy SDK znał jądra tylko do 13.60. Aplikacja
nie dostawała praw do `/data` ani dysków (Lapy 201, errno 54). Tak samo naprawiły to Playden 0.14.0 i PC5.

Od 1.5.0 pliki oznaczone „Tak” (poza narzędziami deweloperskimi `hello`, `performance` i `native-probe`) buduje osobne SDK z
`toolchain.lock.json` → `payload_sdk`: rewizja `dfcd88c5`, firmware do 14.42, budowane ze źródeł. `ps5.check_payload` sprawdza przy każdej
budowie, czy gotowy plik zawiera tablicę jądra 14.x. Aplikacja, kafelek i `pw.bin` zostają na dotychczasowym SDK.
Nie testowaliśmy na konsoli firmware 14.00–14.42. Awaria pomocnika może ograniczyć funkcje działającego tytułu.

| Plik | Sposób startu | Zależny od kodu startowego SDK payloadów |
|---|---|---|
| `lapy.elf` | elfldr, osobny plik aplikacji | Tak |
| `presence.elf`, `tile_remover.elf` | elfldr, osadzone w aplikacji | Tak |
| `psfwd/launcher.elf` | elfldr, osobny plik oraz kopia osadzona w kafelku | Tak |
| `ps5pcgl-install-screen.elf`, `ps5pcgl-update-screen.elf`, `ps5pcgl-repair-screen.elf`, `ps5pcgl-reregister-screen.elf` | pldmgr, narzędzia utrzymania instalacji | Tak |
| `ps5pcgl-hello.elf` | TCP lub pldmgr, warianty diagnostyczne | Tak |
| `ps5pcgl-performance.elf`, `ps5pcgl-native-probe.elf` | pldmgr, sondy deweloperskie | Tak |
| `pw_child.elf` | elfldr, procesy potomne runtime'u | Tak |
| `ntdll.prx.elf` | moduł Wine ładowany w procesie potomnym | Nie |
| `eboot.bin`, `psfwd/eboot.bin`, `pw.bin` | natywne programy tytułów, host runtime'u przez LoadExec | Nie |

Osobny, starszy wariant dla PPSA99995 ma własny `lapy.elf`. Nie należy on do wydania w tytule.
Pliki pośrednie linkera oraz biblioteki PRX nie startują jako samodzielne payloady.
