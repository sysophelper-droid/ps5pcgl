# Runtime 0.2.0-ps5pcgl.46 — próby DEATHLOOP i Steam Online

[English version](en/RUNTIME_46.md)

Do przeglądu i sprawdzenia na konsoli. Punktem wyjścia są [runtime .45](RUNTIME_45.md) i niewydana aplikacja 1.5.1. Opublikowany pakiet, plik blokady, wybór prywatnego środowiska i sumy pobierania zostają na .45 do chwili przygotowania .46 przez osobę budującą. Bez zmian w sprawdzaniu własności i aktywacji.

## 1. Co widać w próbkach

W znormalizowanym przebiegu między 3358 a 3500 s proces spędził w jądrze 93,7% zmierzonego czasu CPU i wykonał ok. 34 900 dobrowolnych przełączeń/s (70 przedziałów). Pomiar obejmuje serwer w procesie i wszystkie wątki. Nie powiodła się żadna z 15 prób pobrania próbki wątku 0024. Sonda używa SIGUSR2. Maska `server_block_set` blokuje ten sygnał podczas wywołań serwera, sekcji krytycznych Wine i inicjalizacji. Zwykłe krótkie wywołanie przywraca poprzednią maskę, więc sam brak odpowiedzi nie wskazuje żądania. Rejestrację SUD zapisano w 3354,056 s, pierwszą informację VKD3D w 3520,271 s. Ten przedział obejmuje więcej niż sam czarny ekran.

Między 3670 a 3914 s tak samo policzone wartości to 88,2% i ok. 46 200/s (120 przedziałów). Z 18 zapisów wątku 0060 w 13 jest `Deathloop.exe+0x16a76d6` przez SwitchToThread. Wiemy, który wątek odpytuje. Nie wiemy, na czyją pracę czeka ani czy ta pętla odpowiada za rozruch. Po zapisie awarii w 003c jest drugi z tego samego miejsca w 0060.

## 2. Praca jądra i przełączniki do prób

Poniżej liczba wywołań natywnego API w kodzie dla udanej ścieżki x64 bez rywalizacji, ponowień, śledzenia ani nadzorcy. ELF .45 zawiera oba odczyty statystyk wokół oddania procesora. SDK może część operacji wykonać w przestrzeni użytkownika. Dokładna liczba wejść do jądra i przełączeń wymaga pomiaru w jądrze. Z SUD każde rzeczywiste natywne wywołanie systemowe przechodzi też przez kstuff.

| Ścieżka | Zwykły koszt i możliwe przełączenia |
|---|---|
| Wejście NT, SUD i dyspozytor | Kod pośredniczący Wine wchodzi do wspólnego dyspozytora bez wywołania natywnego. Bezpośrednie wywołanie gry przechodzi raz przez kstuff. Trampolina wypełnia tę samą ramkę. Zapis selektora nie wchodzi do jądra. Zerowy selektor FS wymaga jednej naprawy przez sysarch. Obie ścieżki mogą obyć się bez zmiany wątku. |
| NtYieldExecution i nieprzerywalne opóźnienie zerowe | Dwa getrusage wokół jednego sched_yield. Jedna okazja do przełączenia bez gwarancji zmiany wątku. Jeśli pierwszy odczyt zawiedzie, pozostają dwa wywołania. Oba sprawdzenia zostają, bo wynik jest widoczny dla programu. |
| Opóźnienie nieprzerywalne | Względne uśpienie zwykle wymaga dwóch odczytów zegara systemowego, trzech wywołań przy oddaniu procesora i jednego select (sześć). Przyszły termin bezwzględny wymaga pięciu. Po terminie może odpaść select. Blokada może oddać procesor i wymagać powrotu. Przerwanie ponawia odczyt i sen. Nieskończone oczekiwanie powtarza select. |
| Żądanie serwera przez potok | Dwa pthread_sigmask, jeden write lub writev i jeden read, dodatkowy read dla danych odpowiedzi. Serwer dodaje read i write lub writev, kolejny read dla danych żądania oraz rozłożony między żądania koszt kevent i zegarów. Kolejne żądanie może przekazać wykonanie serwerowi i z powrotem. Nie zawsze są dwa przełączenia. |
| Żądanie bezpośrednie lub opóźnienie przerywalne przez APC | Ta sama para zmian maski wokół obsługi pod blokadą, zwykle gettimeofday i odczyt zegara monotonicznego w set_current_time, bez obowiązkowego przejścia przez potok. Ujemny czas dodaje odczyt licznika. Zablokowany wątek czyta potok budzenia po przywróceniu maski. APC może powtórzyć cykl. Po upływie czasu wątek oddaje procesor. Trafienia we współdzieloną synchronizację mogą ominąć serwer. |
| Zegary i informacje o procesie | NT QPC i czas systemowy zwykle po jednym clock_gettime, awaryjnie gettimeofday. Sprawdzony szybki QPC po stronie PE może użyć TSC między kalibracjami. Podstawowe dane procesu i port debugera zwykle wymagają po jednym żądaniu serwera. ProcessTimes dodaje dwa sysconf, getrusage i odczyt monotoniczny przez zastępczą funkcję czasu. Liczniki VM bieżącego procesu korzystają z istniejącej pamięci podręcznej Wine. Zwykły uchwyt może dodać żądanie VM i sprawdzenie tożsamości procesu. |

Łatka forka 0167 wymaga `PW_SUD=1` i jawnej maski `PW_SUD_FAST` od 1 do 7. Brak, zero i błędna wartość wyłączają wszystkie trzy zmiany. Kolejność poniżej odzwierciedla możliwe oszczędności przy pasującym obciążeniu. Nie da się jeszcze wyliczyć skrócenia rozruchu.

1. Bit 1, Wine 1308, przenosi żądania o stałym rozmiarze dotyczące procesu, debugowania, VM, wątku i jego czasów na istniejącą ścieżkę klienta pod blokadą. Każde trafienie może oszczędzić jedną wymianę przez potok. Dane zmiennej długości w żądaniu lub odpowiedzi, niedostępna obsługa bezpośrednia i wszystkie dotychczasowe wyjątki zachowują potok. Bez zapamiętywania uprawnień i odpowiedzi.
2. Bit 2, Wine 1309, oszczędza dwa odczyty statystyk przy oddaniu procesora z ignorowanym wynikiem po upływie czasu oczekiwania na serwerze i przy niezerowym opóźnieniu nieprzerywalnym. Zachowuje planowanie, terminy, dostarczanie APC i wynik jawnego oddania procesora. Nie zmienia zmierzonej pętli SwitchToThread.
3. Bit 4, Wine 1310, oszczędza jeden odczyt zegara i ponowny sysconf na udane pytanie ProcessTimes. Zachowuje zaokrąglenie do taktów i bieżące sprawdzenie serwera. Można łączyć z bitem 1.

## 3. Odczyt próby

Łatka 0168 i Wine 1311 włączają liczniki tylko przez `PW_SYSCALL_STATS=1`. Wspólne wejście x64 liczy przed obsługą, także dla SUD. Klient serwera liczy przed obsługą bezpośrednią i osobno przed wysyłką potokiem. Bezpośrednie wywołania C wewnątrz Wine nie są nowymi wejściami NT. Tytuł odczytuje liczniki mniej więcej co sekundę we własnej pętli, również bez klatek i przy zablokowanych sygnałach Wine. Rzeczywiste odstępy wynikają z czasów wpisów.

`PW_STATS s=N kind=K id=I n=C tid=T top=H` podaje numer próbki, rodzaj, numer dziesiętny, liczbę wywołań, najaktywniejszy wątek Wine szesnastkowo i jego wynik. Rodzaj 0 oznacza NT (dolne 14 bitów z numerem tabeli), 1 wszystkie żądania, 2 podzbiór przez potok. ID 65535 to suma danego rodzaju po wszystkich numerach. Rodzaj 3 podaje w n utracone zliczenia, w top zliczenia pominięte w rankingu wątków. Zerowe sumy odróżniają ciszę od braku wpisów. Stała tabela zachowuje do końca procesu 65 536 kluczy, z 32 próbami na klucz i 4096 sumami wątków na odczyt. Równoczesne wywołania mogą trafić po obu stronach granicy próbki. Bez argumentów, tekstów wejściowych i adresów. Pierwszą próbę zakończ wcześnie lub zbieraj wiersze liczbowe na żywo. Dwie części dziennika po 1 MiB podlegają rotacji.

Numery odczytuj z `dlls/ntdll/ntsyscalls.h` i `include/wine/server_protocol.h` po łatkach. NT 25, 49, 52, 70 i 90 to informacje o procesie, licznik wydajności, opóźnienie, oddanie procesora i czas systemowy. Żądania 9, 10, 12, 14, 15 i 29 to dane procesu, debugowania, VM, wątku, jego czasy i select. Porównaj 0024 we wszystkich rodzajach. Przy dużym czasie jądra i ciszy w licznikach NT i serwera trzeba prześledzić operacje natywne, także wewnątrz jednego długiego wywołania.

## 4. Grafika i celowa awaria

Minizrzut potwierdza 0xc0000005, zapis pod zero w 003c pod adresem 0x140b8f0f0. Opisany zapis wartości kontrolnej w `Deathloop.exe+0xb8f0f0` pasuje do celowego przerwania. Przyczyna wejścia na tę ścieżkę jest nieznana. Raport podaje lokalnie 8428/8192 MiB i wspólnie 0/3860 MiB. Ostatni licznik pamięci bezpośredniej Wine przed awarią wynosił 3921248 KiB. Jedyną nieudaną alokację zarejestrowano już przed grafiką. Alokator Wine i sterownik śledzą różne przydziały.

W VKD3D-Proton `libs/vkd3d/memory.c` odczytuje VK_EXT_memory_budget na potrzeby diagnostyki. W DXVK `src/dxgi/dxgi_adapter.cpp` odpowiada na QueryVideoMemoryInfo na podstawie `src/dxvk/dxvk_adapter.cpp`. Dla pasujących stert z tym rozszerzeniem zużycie wynosi `max(heapUsage, DXVK allocated) - DXVK allocated + DXVK used`. Limit DXGI może obniżyć Budget i rezerwację, nie zmienia CurrentUsage. Nie mamy śladu wywołania API przez moduł raportowania awarii.

Kod PS5 liczy bufory z przydzieloną pamięcią w `radv_ps5_allocated_bytes`. Rezerwacje wirtualne zasobów rzadkich wracają przed zwiększeniem licznika. Fizyczne sterty kafelków i rzeczywiste alokacje zastępcze kosztują pamięć. W `src/amd/vulkan/radv_physical_device.c` sterownik przypisywał tę samą sumę do widocznej i niewidocznej pamięci VRAM. Obie ścieżki APU je dodają. Budżet ogranicza rozmiar sterty, zużycie może go przekroczyć. Przy zerowej korekcie DXVK z 4214 MiB wychodzi dokładnie 8428 MiB. Podwójne liczenie jest rzeczywiste i może wyjaśnić tę liczbę. Nie dowodzi awarii z braku pamięci.

Wartość wspólna pozwala sprawdzić rachunek. W trybie dwóch stert APU dwie trzecie puli przypadają na pamięć lokalną. Zapisane 8589934592 bajty oznaczają pulę 12288 MiB. Jeśli 8428 MiB przeważa nad oszacowaniem zużycia całej puli, pozostałe 3860 MiB przypada w całości na budżet wspólny, bo lokalna sterta wygląda już na pełną. Daje to wszystkie cztery liczby z raportu. Po poprawce budżet lokalny też może się zmienić, bo RADV rozdziela wolne miejsce według większej z dwóch wartości, zużycia sterownika i oszacowania zużycia puli. Fragmentacja nadal może zmniejszać oszacowanie wolnego miejsca. W `libs/vkd3d/resource.c` nieobsługiwane formaty lub liczby próbek tekstur rzadkich mogą wymusić przydział pełnej pamięci. W sesji nie ma odpowiadającego temu ostrzeżenia.

Osobny `libvulkan-deathloop.prx` zostawia niewidoczne zużycie równe zero. Nie zmienia przydziałów ani dostępnej pamięci. Brak podstaw, by teraz ograniczać DXGI lub tworzyć nowy `config.cfg`. Zebrane ustawienia już istnieją i zawierają wysokie poziomy szczegółów modeli, terenu i cieni. Niższe ustawienia sprawdź ręcznie jako osobną zmianę.

Reguła x64 dla `Deathloop.exe` używa `deathloop/d3d12core.dll` oraz `PW_VK_DRIVER=deathloop` z `VKD3D_DEATHLOOP_TIER2=1`. Potrzebne są oba pliki i obsługa środowiska VKD3D. Sam rdzeń sprawdza dokładną nazwę pliku niezależnie od wielkości liter, dokładną wartość opcji oraz zaobserwowaną parę braków. Inne warunki nadal obowiązują. Jawne 0 lub `PW_GAME_FIXES=0` wyłącza parę. Dotychczasowy znacznik sumy w prefiksie chroni obce pliki. Przed porównaniem sprawdź ręcznie zainstalowaną próbną DLL. Zachowaj jej kopię poza prefiksem próbnym. Strona zerowa nie realizuje shaderResourceResidency ani residencyNonResidentStrict. Shadery mogą nie przejść kompilacji, zgłaszać niewłaściwe kafelki, czytać błędne dane lub nieoczekiwanie zapisywać. Możliwe są przekłamania, brak tekstur, zatrzymanie wczytywania i awaria GPU.

## 5. Bezpieczeństwo Steam i prywatne wpisy

Aplikacja sprawdza wybrany PE przed instalacją klienta i przygotowaniem sesji, również przy ręcznie ustawionej zgodności i starcie z Home. Zmiana pliku startowego przerywa próbę. Wykryte Denuvo wymaga jawnego SUD i .46 lub nowszego dla Steam Online z wyjątkiem Planet Coaster (493340). Wyjątek nie dodaje wiersza SUD. Jawne żądanie SUD nadal wymaga .46 i faktycznego wiersza w gotowym profilu, nawet w innej grze. CEG zajmuje już pięć wierszy. W trybie offline wskazówka kieruje użytkowników wersji Steam do aktywacji przez Steam Online.

Łatka 0169 i Wine 1312 korzystają z wyniku pierwszej rzeczywistej rejestracji. QUERY w aplikacji nie gwarantuje wolnego miejsca dla tytułu. Zwykła funkcja podłączenia serwera działa przed sondą Wine 1290. Przy żądaniu SUD łączy się bez uruchamiania Steam. Po sondzie i ON, przed pierwszą instrukcją Windows, działa jednorazowa funkcja zwrotna. Brak eksportu, zgubione ustawienie lub odmowa rejestracji zatrzymują start. Wine odmawia starszemu hostowi przed jego wczesnym startem pomocnika. `PW_ONLINE sud=0` po begin daje etap 233. Krytyczna awaria Wine może zakończyć proces wcześniej. Dopiero sukces pozwala przejść do [dotychczasowego potwierdzenia](RUNTIME_45.md).

W zawieszonej sesji pomocnik potwierdził gotowość, tytuł pozwolił uruchomić grę, brak normalnego końca. Nie dowodzi to wywołania bezpośredniego ani paniki jądra. Jak w [części 1 runtime’u .31](RUNTIME_31.md), serwer jest właścicielem sekcji anonimowych przesyłanych przez SCM_RIGHTS. Dziecko już wykrywa utratę kanału sterowania i po sprzątaniu wywołuje _exit. EOF może przyjść po rozpoczęciu likwidacji tytułu lub opóźnić się przez inny deskryptor albo planowanie. Nawet natychmiastowe wyjście nie zapewnia odmapowania przed odzyskaniem zasobów przez jądro. Usunięcie współdzielenia zepsułoby wspólne mapowania Windows. Osobny właściciel albo gwarancja czasu życia w jądrze wymagają oddzielnej weryfikacji. Nadzorca nie zapewni bezpieczeństwa.

Łatka 0170 zachowuje wyłącznie kody dziecka 1–9 dla startu, końca, etapu ładowacza, wyjścia, błędu strony, modułu, procesu, wyjątku i pamięci wirtualnej. Dowolny tekst programu nie trafia do prywatnego wpisu. Odczyt dostarczonego `steam_appid.txt` uwzględnia liczby podzielone między odczyty i odstępy za bajtem 31, odrzuca przepełnienie lub nierozstrzygnięte pierwsze 64 KiB w wymaganym miejscu, pozostawia katalogi poboczne i istniejące pliki bez zmian.

## 6. Przekazanie do budowy

Z katalogu głównego repozytorium z dotychczasowymi plikami i woluminami budowy .45. Dopiero po przeglądzie. Nowy skrypt zachowuje poprzednie sumy trzech zmienianych modułów i sprawdza pochodzenie budowy przed wpisaniem nowych sum. Lokalne polecenie publish poniżej przygotowuje pliki do próby i zapisuje sumy dla aplikacji. Niczego nie wysyła. Nie mieszaj hosta, modułów, szablonu ani aplikacji z różnych budów.

```sh
set -eu
python3 scripts/runtime_build.py bump --version 0.2.0-ps5pcgl.46
python3 scripts/runtime46.py prepare
python3 scripts/runtime_build.py verify
python3 scripts/runtime_build.py wine-ps5 --jobs 3
bash docker/runtime/deathloop/build.sh
python3 scripts/runtime46.py record
python3 scripts/runtime_build.py verify
python3 scripts/runtime_build.py components
python3 scripts/runtime_build.py title
python3 scripts/runtime_build.py title --in-title
python3 scripts/runtime_build.py template-overlay
python3 scripts/runtime_build.py pin --derivation 'Same overlay as .45 under .46, private graphics pair outside template' --changed '0167-0170, Wine 1308-1312, DEATHLOOP graphics pair'
python3 scripts/runtime_build.py package
python3 scripts/runtime_build.py package --in-title
python3 scripts/runtime_build.py pin
python3 scripts/runtime_build.py publish --out build/trial46
python3 - <<'PY'
from pathlib import Path
p = Path('src/runtime_prospero.h')
s = p.read_text()
old = '#define PS5PCGL_PRIVATE_RUNTIME_VERSION "0.2.0-ps5pcgl.45"'
assert s.count(old) == 1
p.write_text(s.replace(old, old.replace('.45"', '.46"')))
PY
/usr/bin/python3 scripts/native_app.py build
```

Porównaj hosta z `build/trial46/runtime-0.2.0-ps5pcgl.46/pw.bin` z polem pw_bin_sha256 w lokalnych metadanych. Sama budowa aplikacji go nie instaluje. Pełna seria Wine ma 312 łatek. Oczekiwana suma SHA-256 to `5670e6385bb7d1ac157291ea8ab250e8f4df7d342090711ecc82d88aadd58c44`. Wyjaśnij nieoczekiwane zmiany przed przypięciem sum. Przed wydaniem powtórz budowy dla sprawdzenia powtarzalności. Wybrane testy hosta są w `tests/test_runtime46.py` i testach startu, Steam i sesji. Pełne linkowanie, pakowanie i działanie na konsoli pozostają niesprawdzone.

Pakiet próbny, zbudowany 28 grudnia 2026 r. w jednym przebiegu, bez porównania powtarzalności. Nie wgrany i nieopublikowany.

| Plik | SHA-256 |
|---|---|
| `ps5pcgl-runtime-0.2.0-ps5pcgl.46.zip` | `0cd14f31c5f7487653222ac462d646a1e7041db7169f886a425324cea57ee84a` |
| `ps5pcgl-template-0.2.0-ps5pcgl.46.zip` | `95fac3ebaa7a528eb302af5d26fea0cb59ccddad68f9d01b7cbcac2be44b6cb1` |
| `ps5pcgl-runtime.json` | `e563978787aa4a73d5aa4e0a696f4ac6bf6f1923cc8a63d84ffb6e4fa35abf76` |
| `pw.bin` | `884f6f48b897daf9e9415bd7ec807eea8db09e587bcab53abbbc7d4b2b3a47a6` |

## 7. Próby według rosnącego ryzyka

1. Zabezpiecz zapisy oraz sprawną parę aplikacja i runtime. Sprawdź sumy .46, importy, zwykły start offline i powrót. Sprawdź odmowę przy wyłączonej opcji Denuvo, także z ręczną zgodnością. Tytuł nie powinien się uruchomić.
2. Na zwykłej grze testowej Steam jawnie włącz SUD tam, gdzie jest niedostępny. Oczekuj 233 bez żądania, startu pomocnika i zwolnienia gry. Przy rozbieżności przerwij. Osobno sprawdź zwykły Steam Online i Planet Coaster bez żądania SUD.
3. Na potwierdzonym kstuff-ng z SUD sprawdź Epic DEATHLOOP tylko do menu. Włącz statystyki bez maski, potem 1, 2, 4 i 7 tylko tam, gdzie uzasadniają to liczniki. Zachowaj prefiks, ustawienia i sterownik. Porównaj czas do pierwszego obrazu, przełączenia/s i żądania 0024. Powtórz bez liczników.
4. Dopiero potem sprawdź jeden poziom z poprawionym liczeniem. Porównaj rzeczywiste zużycie, postęp i 0060 przy niezmienionych ustawieniach. Przerwij przy ostrzeżeniach pamięci, przekłamaniach lub utracie reakcji. Druga próba na niższych ustawieniach może oddzielić rzeczywisty brak pamięci od raportowania. Nie wywołuj celowo kolejnej awarii.
5. Midnight Suns zostaw na koniec jako próbę opcjonalną. Najpierw bezpieczny tytuł musi pokazać `sud=1` przed żądaniem Steam na tym samym zestawie. Nigdy nie odtwarzaj zawieszenia bez ochrony. Nagła śmierć tytułu pozostaje niebezpieczna. Wycofuj razem aplikację i runtime przy wyłączonym Steam Online.
