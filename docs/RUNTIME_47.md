# Runtime 0.2.0-ps5pcgl.47 — kandydat do wydania z aplikacją 1.5.2

[English version](en/RUNTIME_47.md)

29 grudnia 2026 · Poprzednie wydanie to [runtime .46](RUNTIME_46.md) dla 1.5.1. **Przygotowano do lokalnej kompilacji.** Prywatny sterownik DEATHLOOP wymaga jeszcze próby przy zmianie poziomów. Czekamy na gotowy pakiet, wynik testu na konsoli i końcowe sumy. Launcher korzysta z dotychczasowych funkcji i pięciu wierszy zmiennych środowiska.

## 1. Zmiany od .46

| Łatka | Zakres | Zmiana |
|---|---|---|
| 0181 | Tytuł | Planowanie wątków według nazwy programu, domyślne limity DEATHLOOP i próbki z istniejącego strażnika |
| 0182 / Wine 1321 | Wszystkie gry na PS5 | Pomijanie dokładnej nazwy `.ps5steam` na listach plików |
| 0183 / Wine 1322 | Top Spin 4 Recomp, zgłoszenie 21 | Fizyczna pamięć dużych sekcji współdzielonych na żądanie w ntdll i wineserver |
| DXVK 0008 | Wspólny 2.6.2-prospero3 x64 i x86 | Pomiary zapytań o pamięć i dwa opcjonalne limity dla DEATHLOOP |
| VKD3D-Proton 0008 | Tylko DEATHLOOP | Pomijanie zablokowanych prezentacji przed pobraniem obrazu podczas wczytywania i jedna ponowna próba po zwolnieniu bezczynnej pamięci roboczej przy braku pamięci urządzenia |
| RADV 0026 i heap 0001 | Tylko DEATHLOOP | Pomiar żywych obiektów i zajętości sterty, mniejsze przyrosty i zwrot pustych segmentów |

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

## 3. Źródła i kompilacja

0181 adaptuje zmianę Leonarda Lobato z Playden prospero-win b4f240364 (LGPL-2.1-or-later). VKD3D-Proton 0008 niezależnie realizuje pomysł z Playden PS5_Mesa b691dcd3d i ee4ab404 (MIT). RADV 0026 korzysta z map zaadaptowanych w 0023 z e9b8b93. 0183 przenosi PC5 0270 / Wine 1129 z bornaradusin/PC5 `ad763b5612b4dbfc9c1c416f8d928b15b3dfa40b` (GPL-3.0). DXVK 0008 ma licencję Zlib. Zobacz `ps5steam-source/deathloop/NOTICE.txt` i `SOURCES.txt`.

Czysta kopia repozytorium wymaga eksportu źródeł z kompilacji natywnego RADV. `python3 scripts/radv_build.py build` korzysta z `third_party/radv/UPSTREAM.json` i `docker/radv/build-radv.sh`, aby zarchiwizować rewizję SDK za pomocą Git. Kompilacja offline oczekuje wyeksportowanego pliku lub identycznej kopii pod ścieżką `.toolchain/radv/1ba9874f4786/sources/PS5_PayloadSDK-611893fc25ef3e138f5bc2c90d829d8b58174cd2.tar.gz`. SHA-256 wynosi `3b9dc1eade09e07180c7ae87cf2f5b6480f38fbd15e0196ba0bdc485154adaad`. Sterownik sprawdza też oba pliki źródłowe. Z dlmalloc 2.8.6 Douga Lei (`malloc.c`, MIT-0) i `mspace.c` Mihawka (GPL-3.0-or-later) powstaje wyłącznie zamiennik `mspace.o` w tymczasowej kopii. Wolumin RADV runtime z `python3 scripts/runtime_build.py radv` zachowuje SDK 95c08f2, jego mapowania i funkcje pośredniczące. Obie kompilacje dostarczają różnych składników.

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

`VERSION` zawiera `1.5.2`, a `packaging/sce_sys/param.json` ma `contentVersion` `01.005.002`. Po akceptacji `bash .local/runtime47-rc/build.sh local-pins` uruchamia lokalnie `python3 scripts/runtime_build.py publish --sync-private-version`. Zapisuje `dist/release/runtime-0.2.0-ps5pcgl.47/`, generuje `src/runtime_pin_data.h` i ustawia `PS5PCGL_PRIVATE_RUNTIME_VERSION` w `src/runtime_prospero.h`. Do tego czasu oba nagłówki wskazują .46. Dopiero wtedy zbuduj aplikację. Zawiera ona `pw.bin`. Wpisz wyniki ostatniego przebiegu do tabeli, a identyfikator kompilacji i wynik sprawdzenia powtarzalności podaj osobno.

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

Testy na hoście obejmują zapytania, listy plików, wszystkie dziewięć widoków Top Spin, wycofywanie zmian po błędach, rozliczanie sterty i składniki prywatnego sterownika. Próba na konsoli pozostaje otwarta. Porównaj ten sam zapis i trasę w DEATHLOOP przy `PW_DEATHLOOP_HEAP=0` i `1`, bez klogsrv. Graj co najmniej 20 minut, wróć do odwiedzonych miejsc, dwukrotnie zmień poziom i wczytaj zapis. Sprawdź największy blok, segmenty, przejścia do alokatora zapasowego i przerwy między klatkami. Zwróć uwagę na pomijanie klatek w rozgrywce. Sprawdź paczki i czcionki Alan Wake, dziewięć wpisów `TS4 view` w Top Spin, rozgrywkę i prawidłowe wyjście. Uruchom też inną grę DXVK w wersji 32- i 64-bitowej.

Dla instalacji prywatnej przywróć aplikację 1.5.1 z odpowiednim programem startowym i sumami .46. W wariancie samodzielnym zestaw funkcji pozostał ten sam. Zamknij aplikację, upewnij się, że masz stary pakiet i najpierw sprawdź wynik próby bez zapisu.

```sh
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5pcgl.46/UPSTREAM-0.2.0-ps5pcgl.46.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5pcgl.46/UPSTREAM-0.2.0-ps5pcgl.46.json
```
