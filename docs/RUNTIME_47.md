# Runtime 0.2.0-ps5pcgl.47 — kandydat do wydania z aplikacją 1.5.2

[English version](en/RUNTIME_47.md)

30 grudnia 2026 · Poprzednie wydanie to [runtime .46](RUNTIME_46.md) dla 1.5.1. **Przygotowano do lokalnej kompilacji.** Prywatny sterownik DEATHLOOP wymaga jeszcze próby przy zmianie poziomów. Czekamy na gotowy pakiet, wynik testu na konsoli i końcowe sumy. Launcher korzysta z dotychczasowych funkcji i pięciu wierszy zmiennych środowiska.

## 1. Zmiany od .46

| Łatka | Zakres | Zmiana |
|---|---|---|
| 0181 | Tytuł | Planowanie wątków według nazwy programu, domyślne limity DEATHLOOP i próbki z istniejącego strażnika |
| 0182 / Wine 1321 | Wszystkie gry na PS5 | Pomijanie dokładnej nazwy `.ps5steam` na listach plików |
| 0183 / Wine 1322 | Top Spin 4 Recomp, zgłoszenie 21 | Fizyczna pamięć dużych sekcji współdzielonych na żądanie w ntdll i wineserver |
| DXVK 0008 | Wspólny 2.6.2-prospero3 x64 i x86 | Pomiary zapytań o pamięć i dwa opcjonalne limity dla DEATHLOOP |
| VKD3D-Proton 0008 | Tylko DEATHLOOP | Pomijanie zablokowanych prezentacji przed pobraniem obrazu podczas wczytywania i jedna ponowna próba po zwolnieniu bezczynnej pamięci roboczej przy braku pamięci urządzenia |
| RADV 0026 i heap 0001 | Tylko DEATHLOOP | Wspólna pamięć strumieni poleceń po resecie, pomiar żywych bajtów i zwrot pustych mapowań |

Seria Wine zawiera **322 łatki**. SHA-256 ich połączonej treści w kolejności kompilacji wynosi `f5a16273c8400b2e3070b8a2d2d6eb219ff50e83d14a38695d70a83fc6c1ca97`. Razem trzeba przebudować `ntdll.prx`, `ntdll.prx.elf` i `wineserver.prx`. Serwer eksportuje `pw_wineserver_rex`. Bez nowego bitu funkcji.

## 2. Działanie i zgodność

**DEATHLOOP.** W poprzedniej próbie wczytanie tego samego zapisu trwało ok. 202 s wobec 440 s. Zmieniono wtedy dwa ustawienia naraz. Później wzrost sterty platformy odpowiadał za 784 z 790 MiB przyrostu pamięci sterownika poza czynnymi buforami. Pomiar obejmował także wolne miejsce w arenach. Nowy sterownik rozróżnia zajęte bajty i luki. Tamta próba poprzedza zmianę alokatora.

Przy pominięciu `thread_scheduling` planowanie włącza się dla dokładnej nazwy `Deathloop.exe`, bez rozróżniania wielkości liter i niezależnie od sterownika. Jawne `thread_scheduling=false` lub `0` ma pierwszeństwo przed znacznikiem tytułu. Aplikacja zapisuje tylko wartość prawdziwą, więc wyłączenie w interfejsie pozostawia ustawienie domyślne. Przy `PW_VK_DRIVER=deathloop` tytuł ustawia `dxgi.maxDeviceMemory=4096` i `PW_DEATHLOOP_LOAD=1`. Własne `DXVK_CONFIG` zastępuje całą wartość domyślną. Jeden ręczny wiersz mieści się w miejsce opcjonalnego języka.

| Ręczny wiersz | Pamięć dedykowana MiB | Limit budżetu lokalnego MiB | Limit rezerwacji MiB |
|---|---:|---:|---:|
| Domyślnie lub `PW_DEATHLOOP_MEM=1` | 4096 | 4096 | 2048 |
| `DXVK_CONFIG=dxgi.maxDeviceMemory=5120` | 5120 | 5120 | 2560 |
| `PW_DEATHLOOP_MEM=budget` | 5120 | 4096 | 2560 |
| `PW_DEATHLOOP_MEM=dedicated` | 4096 | 5120 | 2560 |
| `PW_DEATHLOOP_MEM=0` | 6144 | 6144 | 3072 |

Wspólny DXVK pozwala uniknąć dodatkowej podmiany biblioteki w prefiksie i jej cofania po zmianie gry lub runtime. Nowe logowanie zapytań i rozdzielenie limitów wymagają zgodnego sterownika i nazwy programu. Testy na hoście sprawdzają takie same wyniki przy 0001–0007 i 0001–0008, w tym 32-bitowe ograniczenie opisu, rezerwacje, faktyczne użycie i segment nielokalny. Użycie może przekraczać budżet. Obie przebudowane biblioteki wymagają próby na sprzęcie. DXVK 3, prywatny D3D11 BeamNG i para Remedy zachowują własne sumy.

Prywatny rdzeń wymaga Tier 2, planowania, braku limitu klatek i czterech pasujących odstępów bez synchronizacji. Tylko `VK_NOT_READY` przed przejęciem obrazu pozwala pominąć kopiowanie. Sygnały kolejki i opóźnienia pozostają aktywne. Przerwa lub brak obrazu przez 50 ms przywraca zwykłe pobieranie. `PW_DEATHLOOP_LOAD=0` wyłącza przyspieszenie. Sterownik zaczyna od 16 MiB na arenę, rozszerza ją osobnymi odcinkami po 4 MiB i może zwrócić jeden wolny segment poza szczytem przy zwykłym pomiarze. `PW_DEATHLOOP_HEAP=0` przywraca dawną zasadę wzrostu z zachowaniem pomiarów. Zakresy `PW_DL arena`, `PW_DL live` i `PW_DL host` nachodzą na siebie. Porównuj trendy bez sumowania. `PW_DL pool` korzysta z wielkości największego wolnego bloku. Progi strażnika pozostają na poziomie 512/128 MiB.

**Alan Wake i inne gry.** Wine pomija dokładną nazwę `.ps5steam` z uwzględnieniem wielkości liter na każdej głębokości przed zapisaniem listy do pamięci podręcznej, również przy szukaniu krótkiej nazwy. Nadal można otwierać pliki po ścieżce i czytać zawartość katalogu. `steam_settings` pozostaje widoczny. Usuwanie rekurencyjne może zostawić niepusty katalog nadrzędny. Zamiana długiej nazwy na krótką lub odwrotnie może się nie udać. Ponowne uruchomienie z `PW_SHOW_PS5STEAM=1` przywraca widoczność. W odtworzeniu 32-bitowego Alan Wake wyszukanie paczek przesunęło się z zapisu 37 na 28 w buforze cyklicznym o 32 pozycjach i znalazło testową paczkę. Później bufor nadal może się zawinąć.

**Top Spin 4 Recomp.** Dokładna nazwa `topspin4.exe` wybiera okno o rozmiarze 4608 MiB od adresu 64 GiB. Jedna sekcja AMD64 bez pliku o rozmiarze powyżej 4 GiB do 64 GiB z samym `SEC_RESERVE` lub `SEC_COMMIT` może mieć do 32 widoków. Aliasy współdzielą wyzerowany przydział 2 MiB dla użytego przesunięcia w sekcji. Obciążenie pozostaje do zamknięcia ostatniego widoku i uchwytu. Procesy pomocnicze, potomne, pliki i obrazy zachowują dotychczasową obsługę. `PW_TS4_DMEM=0` przywraca dawną ścieżkę po restarcie wraz z ryzykiem zawieszenia.

### Strumienie poleceń DEATHLOOP, czwarta próba

**Źródło wzrostu.** Dziennik poprawionej trzeciej próby `.local/deathloop/run47c/round3-0008.log` skopiowano podczas gry przy trybie sterty 1, limicie 4096 MiB i włączonym planowaniu. Poza czasem i liczbą buforów wartości podano w MiB.

| t (s) | Zmapowane | Zajęte | Wolne | Pojemność CS | Bufory poleceń | Moduły | Shadery + potoki |
|---:|---:|---:|---:|---:|---:|---:|---:|
| 30933 | 280 | 247,2 | 32,8 | 56,1 | 679 | 30,2 | 14,3 |
| 31211 | 588 | 541,2 | 46,8 | 223,3 | 1664 | 63,6 | 36,3 |
| 32234 | 948 | 830,9 | 117,1 | 498,6 | 2219 | 65,4 | 39,1 |

Na CS przypadło 442,6 z 583,7 MiB wzrostu zajętej pamięci (76%). Między 32181 a 32188 żywe BO spadły z 6456 do 3223 MiB, a CS pozostały blisko 497 MiB. Wszystkie próbki aren wykazały zerowy zwrot. Różnica PRX minus BO wyniosła pod koniec ok. 1086 MiB wobec 1402 w drugiej próbie. Podzielenie `PW_DL host cmd` przez 20 608 bajtów (0x5080 w poprzednim sterowniku) daje liczbę żywych obiektów RADV wraz z zachowanymi do ponownego użycia. Na obiekt przypadało średnio od 84,6 do 230,1 KiB pojemności CS. Wliczono też strumienie wewnętrzne, dodatkowe bloki i strumienie pomocnicze. Z dziennika nie da się odtworzyć poszczególnych rozmiarów, liczby zapisanych bajtów ani udziału bezczynnych buforów.

**Własność.** Przy resecie alokatora VKD3D-Proton w `command.c` przenosi oczekujące uchwyty na stos, zostawia do 256 na pulę główną lub zapasową, zwalnia nadmiar i wywołuje `vkResetCommandPool(..., 0)`. Osobne zachowywanie do ośmiu pul głównych przy niszczeniu alokatora wymaga `recycle_command_pools`. W tej próbie `VKD3D_CONFIG` był pusty, a gra nie ma takiego ustawienia domyślnego. Mesa w `vk_command_pool.c` może zachowywać zwolnione uchwyty według poziomu nawet z flagą zwolnienia zasobów. `radv_reset_cmd_buffer` resetuje główny strumień i niszczy pomocniczy. Dawny reset w `radv_ps5_cs.c` zwalniał wcześniejsze bloki i zatrzymywał ostatnią tablicę, zwykle 80, 160, 320, 640 lub 1024 KiB. Już 2219 tablic początkowych zajęłoby 173,4 MiB.

**Zasady i koszt.** Domyślnie lub z `PW_DEATHLOOP_CS=1` prywatny sterownik pobiera pamięć przy Begin po ewentualnym niejawnym resecie. Reset oddaje od razu wszystkie bloki, nawet jeśli uchwyt nigdy więcej nie zostanie użyty. Rozmiar na następne użycie rośnie według potrzeb. Osiem kolejnych udanych zapisów do jednej czwartej pojemności obniża go do najmniejszej klasy mieszczącej dwukrotność ich maksimum. Strumienie wewnętrzne bez Begin zachowują dawną obsługę. Strumień w trakcie zapisu, gotowy do wykonania lub oczekujący na zakończenie ma pamięć na wyłączność do resetu lub zniszczenia. Wysyłanie nadal kopiuje pakiety do bufora cyklicznego.

Wszystkie rodziny korzystają z jednej sprzętowej kolejki PS5 i wspólnej puli CPU. Maksymalnie 24 osobne mapowania platformy po 1 lub 1,25 MiB ograniczają pulę do **30 MiB na proces** wraz z wolnymi miejscami. Większe pakiety i nadmiarowe przydziały korzystają ze zwykłych malloc i free. Ograniczenie nie obejmuje czynnej pamięci poza pulą ani luk w segmentach sterty. Trafienie wymaga jednego zajęcia blokady i sprawdzenia do 24 wpisów, a zwrot jednego zajęcia blokady. Trafienie nie wymaga kopiowania pakietów ani alokacji. W jednowątkowej pętli na hoście arm64 dla 32 małych strumieni na symulowaną klatkę Begin, zakończenie i reset zajęły ok. 0,84 µs wobec 0,27 µs po wyłączeniu puli (sześć serii po 50 000 klatek, dwa początkowe mapowania, same trafienia po rozgrzaniu). Pomiar pomija zapis pakietów, rywalizację wątków i rzeczywiste wywołania platformy. Koszt na konsoli pozostaje do sprawdzenia.

**Zwalnianie.** Przy zwykłej próbce BO, najwyżej raz na pięć sekund, sterownik oznacza puste mapowania i próbuje zwrócić do dwóch pustych od poprzedniej próbki. Spadek sumy żywych BO o co najmniej 512 MiB między próbkami przybliża opuszczenie poziomu. Taki spadek, dodatni rozmiar największego wolnego bloku do 512 MiB lub nieudany zwykły przydział BO uruchamiają zwrot wszystkich pustych mapowań oraz jedną próbę zwrotu 4 MiB na dostępną arenę w trybie małych przyrostów. Zajęta arena jest pomijana. Po odmowie zwrotu mapowanie pozostaje w rozliczeniu i nadaje się do użycia. Sterownik ponawia przydział raz po faktycznym zwrocie, zachowując obsługę zasobów rzadkich i oczekiwanie na GPU. VKD3D 0008 nadal może oddać bezczynną pamięć roboczą i ponowić próbę przy braku pamięci urządzenia. Ten rdzeń nie wywołuje `vkTrimCommandPool`. Jawne przycięcie niszczy wolne uchwyty Mesy i oddaje puste mapowania, podobnie jak reset puli z flagą zwolnienia zasobów. Odzyskiwanie nie wymaga przeglądania żywych buforów poleceń.

**Odczyt dziennika.** `PW_DL cs` podaje liczby żywych `cmds` i `streams`. `capacity` odpowiada bajtom `host cs` przypisanym do strumieni. `recent` sumuje bajty ostatniego zapisu przy zakończeniu lub resecie każdego żywego strumienia, łącznie z wcześniejszymi blokami i bezczynnymi uchwytami. `recorded` liczy nadal przypisane bajty zakończonych zapisów. `mapped` obejmuje zajętą część puli `busy`. Łączna pamięć CS to w przybliżeniu `capacity + mapped - busy`. Sumy aren uwzględniają już te mapowania. Porównuj przyrosty liczników resetów `resets`, zmniejszeń rozmiaru `shrinks`, trafień `hits`, nowych mapowań `maps`, przejść do malloc `misses`, zwróconych bajtów `returned`, odmów zwrotu, ponownych prób sterownika `retries` i zwrotów z aren pod presją `heap_returned`. `pressure` i `trim_ns` opisują zwalnianie przy danej próbce. Odczyty liczników są niezależne.

**Pozostała pamięć.** Po odjęciu CS było zajęte 191 MiB przy 30933 i 332 MiB przy 32234. Publiczne moduły zajmowały pod koniec 68 537 320 bajtów (65,4 MiB). Mesa w `vk_shader_module.c` zachowuje kopię SPIR-V do zniszczenia uchwytu przez wywołującego. Przy pamięci podręcznej na dysku z identyfikatorami VKD3D w `state.c` może zwolnić osobny SPIR-V i zachować `graphics.stages[i].module` w graficznym PSO na potrzeby późniejszych wariantów. W pełni dynamiczne PSO zwalniają moduły, podobnie jak ścieżki mogące je odtworzyć z zachowanego kodu. Potok obliczeniowy zwalnia tymczasowy moduł. Dziennik nie wskazuje właściciela każdego uchwytu. Przy trafieniu w pamięci podręcznej RADV kopiuje także etapy do późniejszego łączenia bibliotek graficznych. Nowy licznik `PW_DL live gpl_modules` wyodrębnia te kopie, które dla większych przydziałów wchodzą też do `ralloc4k`. Przed rozważeniem deduplikacji zmierz tę część wspólną. Pozostaw uchwyty wywołującego i pamięć podręczną bez zmian. Mogą być potrzebne do późniejszej kompilacji, a podczas gry te wartości zmieniały się nieznacznie.

## 3. Źródła i kompilacja

0181 adaptuje zmianę Leonarda Lobato z Playden prospero-win b4f240364 (LGPL-2.1-or-later). VKD3D-Proton 0008 niezależnie realizuje pomysł z Playden PS5_Mesa b691dcd3d i ee4ab404 (MIT). RADV 0026 korzysta z map zaadaptowanych w 0023 z e9b8b93. 0183 przenosi PC5 0270 / Wine 1129 z bornaradusin/PC5 `ad763b5612b4dbfc9c1c416f8d928b15b3dfa40b` (GPL-3.0). DXVK 0008 ma licencję Zlib. Zobacz `ps5steam-source/deathloop/NOTICE.txt` i `SOURCES.txt`.

Czysta kopia repozytorium wymaga eksportu źródeł z kompilacji natywnego RADV. `python3 scripts/radv_build.py build` korzysta z `third_party/radv/UPSTREAM.json` i `docker/radv/build-radv.sh`, aby zarchiwizować rewizję SDK za pomocą Git. Kompilacja offline oczekuje wyeksportowanego pliku lub identycznej kopii pod ścieżką `.toolchain/radv/1ba9874f4786/sources/PS5_PayloadSDK-611893fc25ef3e138f5bc2c90d829d8b58174cd2.tar.gz`. SHA-256 wynosi `3b9dc1eade09e07180c7ae87cf2f5b6480f38fbd15e0196ba0bdc485154adaad`. Sterownik sprawdza też oba pliki źródłowe. Z dlmalloc 2.8.6 Douga Lei (`malloc.c`, MIT-0) i `mspace.c` Mihawka (GPL-3.0-or-later) powstaje wyłącznie zamiennik `mspace.o` w tymczasowej kopii. Wolumin RADV runtime z `python3 scripts/runtime_build.py radv` zachowuje SDK 95c08f2, jego mapowania i funkcje pośredniczące. Obie kompilacje dostarczają różnych składników.

**Po poprzedniej pełnej kompilacji do czwartej próby wystarczy `bash .local/runtime47-rc/driver.sh`.** Zachowaj `USE_SPIN_LOCKS=1`, `MMAP_CLEARS=1` i `MLOCK_T dl_lock` w heap 0001. Wersja z pthread wywołała przy starcie `pthread_mutexattr_init` pod adresem NULL. Host sprawdza osiem niezdefiniowanych symboli przebudowanego obiektu PS5, w tym `sched_yield`. Natywne archiwum 611893f różni się od SDK runtime. `build47.sh` porównuje bezpośrednio z obiektem tego SDK. Gdy dostępne są natywny eksport Mesy i PyYAML, host kompiluje też na PS5 pliki obsługi strumieni, BO i platformy przed i po 0026 oraz porównuje importy po częściowym linkowaniu. Istniejący końcowy krok `tests.test_runtime47_release.Inputs` sprawdza, czy po linkowaniu prywatny PRX zawiera nowe niezdefiniowane symbole dynamiczne lub nowych dostawców względem przypiętego standardowego `libvulkan.prx`. Potrzebne są oba testy, bo brakujący cel wywołania może nie trafić do końcowej tabeli importów.

Poniższa kolejność zakłada gotowe obrazy, woluminy, pobrane pliki, drzewa źródeł PE i bazowy szablon. `prepare` uruchamia zwykły bump na tymczasowej kopii blokady .46 lub sprawdza już przygotowanego kandydata. `record` przed zapisaniem sum sprawdza pochodzenie Wine, każdy dołączony moduł, obie architektury DXVK i prywatną parę.

```sh
set -eu
export PS5PCGL_RUNTIME_OFFLINE=1
python3 scripts/runtime47.py prepare
python3 scripts/runtime_build.py verify
python3 scripts/runtime_build.py wine-ps5 --jobs 3
python3 scripts/runtime_build.py title
python3 scripts/runtime_build.py title --in-title
python3 scripts/runtime04_pe.py dxvk-build --jobs 3
bash docker/runtime/deathloop/build47.sh all
python3 scripts/runtime47.py record
python3 scripts/runtime_build.py components
python3 scripts/runtime_build.py template-overlay
python3 scripts/runtime_build.py package
python3 scripts/runtime_build.py package --in-title
python3 scripts/runtime_build.py pin --derivation 'Base .1 with .47 overlay including DXVK 2.6.2-prospero3 0001-0008 on x64/x86, private pair outside template' --changed '0181-0183, Wine 1321-1322, DXVK 0008, DEATHLOOP vkd3d 0008, RADV 0026 and heap 0001'
python3 scripts/runtime_build.py verify
.toolchain/contract-python/bin/python -m unittest discover -s tests -p 'test_runtime47*.py'
```

Na komputerze do kompilacji `bash .local/runtime47-rc/build.sh` wykonuje niezależne kroki równolegle i zapisuje dzienniki w `.local/runtime47-rc/out`. Po jednym udanym przebiegu dla sprawdzonych zmian RADV 0026 lub heap 0001 użyj `bash .local/runtime47-rc/driver.sh`. Skrypt wykonuje `prepare --driver-only`, przebudowuje sterownik, sprawdza pozostałe pliki przez `record --driver-only`, kopiuje parę, ponownie pakuje oba warianty i odświeża kopię blokady. Korzysta z gotowego Wine, obu tytułów, rdzenia, DXVK i szablonu.

Jeżeli sterownik zmieni się przed pierwszą pełną kompilacją, najpierw odśwież jego sprawdzone źródła poleceniem `python3 scripts/runtime47.py prepare --driver-only`.

## 4. Pakiet i aplikacja

`VERSION` zawiera `1.5.2`, a `packaging/sce_sys/param.json` ma `contentVersion` `01.005.002`. Po akceptacji `bash .local/runtime47-rc/build.sh local-pins` uruchamia lokalnie `python3 scripts/runtime_build.py publish --sync-private-version`. Zapisuje `dist/release/runtime-0.2.0-ps5pcgl.47/`, generuje `src/runtime_pin_data.h` i ustawia `PS5PCGL_PRIVATE_RUNTIME_VERSION` w `src/runtime_prospero.h`. Po próbie sterownika trzeba odświeżyć lokalne nagłówki .47 z poprzedniego kandydata. Dopiero wtedy zbuduj aplikację. Zawiera ona `pw.bin`. Wpisz wyniki ostatniego przebiegu do tabeli, a identyfikator kompilacji i wynik sprawdzenia powtarzalności podaj osobno.

| Plik | Bajty | SHA-256 |
|---|---:|---|
| `ps5pcgl-runtime-0.2.0-ps5pcgl.47.zip` (wydanie) | — | — |
| `ps5pcgl-runtime.json` (wydanie) | — | — |
| `ps5pcgl-template-0.2.0-ps5pcgl.47.zip` (wydanie) | — | — |
| `template.json` | — | — |
| `pw.bin` | — | — |
| `eboot.bin` | — | — |
| `package.json` (samodzielny) | — | — |
| `package.json` (w tytule) | — | — |
| `UPSTREAM-0.2.0-ps5pcgl.47.json` | — | — |
| `d3d12core.dll` | — | — |
| `libvulkan-deathloop.prx` | — | — |

## 5. Odbiór i powrót do .46

**Próba na konsoli pozostaje otwarta.** Zacznij od przebudowanego prywatnego sterownika. Sprawdź start, pierwszą grywalną klatkę i prawidłowe wyjście. Pozostaw włączone planowanie, 4096 MiB, tryb sterty 1 i tryb wczytywania 1. Nie uruchamiaj klogsrv. Porównaj domyślną pulę z ponownym uruchomieniem z samym `PW_DEATHLOOP_CS=0` w opcjonalnym wierszu. Zachowaj ten sam alokator. Osobno można sprawdzić `PW_DEATHLOOP_HEAP=0`.

Graj na tym samym zapisie i trasie co najmniej 21 minut, wróć do odwiedzonych miejsc, dwukrotnie zmień poziom i wczytaj zapis. Zapisz wyniki na koniec wczytywania, przed każdym spadkiem BO i po nim oraz po powrocie do gry. Sprawdź resety, ponowne użycie i spadek pojemności mimo wielu żywych uchwytów. Upewnij się, że `mapped` w wierszu CS nie przekracza 31 457 280 bajtów. Porównaj łączną pamięć CS, zajęte i wolne miejsce w arenach, segmenty, PRX minus BO, największy wolny blok, przejścia do alokatora zapasowego, `PW_DL retry`, czas wczytywania i przerwy między klatkami. Wzrost `recorded` przy rzadkich resetach wskazywałby na utrzymywanie poleceń gotowych do wykonania. Częste chybienia lub skoki czasu przy zwrotach wymagają analizy. Przerwij próbę przy ostrzeżeniu strażnika, wywołaniu NULL, zastoju GPU, błędach obrazu lub pomijaniu klatek w grze.

Sprawdź paczki i czcionki Alan Wake, dziewięć wpisów `TS4 view` w Top Spin, rozgrywkę i prawidłowe wyjście. Uruchom też inną grę DXVK w wersji 32- i 64-bitowej.

Dla instalacji prywatnej przywróć aplikację 1.5.1 z odpowiednim programem startowym i sumami .46. W wariancie samodzielnym zestaw funkcji pozostał ten sam. Zamknij aplikację, upewnij się, że masz stary pakiet i najpierw sprawdź wynik próby bez zapisu.

```sh
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5pcgl.46/UPSTREAM-0.2.0-ps5pcgl.46.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5pcgl.46/UPSTREAM-0.2.0-ps5pcgl.46.json
```
