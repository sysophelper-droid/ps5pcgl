# Runtime 0.2.0-ps5pcgl.47 dla aplikacji 1.6.0

[English version](en/RUNTIME_47.md)

30 grudnia 2026 · Poprzednie wydanie to [runtime .46](RUNTIME_46.md) dla 1.5.1. Wydany razem z aplikacją 1.6.0 po próbach na konsoli z sekcji 5. Launcher korzysta z dotychczasowych funkcji i pięciu wierszy zmiennych środowiska.

## 1. Zmiany od .46

| Łatka | Zakres | Zmiana |
|---|---|---|
| 0181 | Tytuł | Planowanie wątków według nazwy programu, domyślne limity DEATHLOOP i próbki z istniejącego strażnika |
| 0182 / Wine 1321 | Wszystkie gry na PS5 | Pomijanie dokładnej nazwy `.ps5steam` na listach plików |
| 0183 / Wine 1322 | Top Spin 4 Recomp, zgłoszenie 21 | Fizyczna pamięć dużych sekcji współdzielonych na żądanie w ntdll i wineserver |
| 0184 | Obie kompilacje tytułu | Strażnik sprawdza użyteczną pamięć i ciągłe przydziały, a przy zmierzonym wyczerpaniu przyspiesza wyjście |
| 0185 | Obie kompilacje tytułu | Maskowanie indywidualnych identyfikatorów Steam w dzienniku sesji |
| 0186 / Wine 1323 | x64 i i386 | Ponowna weryfikacja Authenticode z dziewięcioma starszymi certyfikatami przy braku wystawcy lub korzenia |
| DXVK 0008 | Wspólny 2.6.2-prospero3 x64 i x86 | Pomiary zapytań o pamięć i dwa opcjonalne limity dla DEATHLOOP |
| VKD3D-Proton 0008 | Tylko DEATHLOOP | Pomijanie zablokowanych prezentacji przed pobraniem obrazu podczas wczytywania i jedna ponowna próba po zwolnieniu bezczynnej pamięci roboczej przy braku pamięci urządzenia |
| RADV 0026 i heap 0001 | Tylko DEATHLOOP | Wspólna pamięć strumieni poleceń po resecie, pomiar żywych bajtów i zwrot pustych mapowań |

Fork zawiera **185 plików łatek** do 0186 włącznie, a seria Wine liczy **323 łatki**. SHA-256 połączonej treści łatek Wine w kolejności kompilacji wynosi `10b5fcc24e34c80f0379d6d519cd5252b34b54e4fc93d86a71ad1a51cb2264ec`. Obecne sumy .47 obejmują już wspólną kompilację `ntdll.prx`, `ntdll.prx.elf` i `wineserver.prx` z 1321–1322. Serwer eksportuje `pw_wineserver_rex`. Zestaw funkcji się nie zmienił.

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

Prywatny rdzeń wymaga Tier 2, planowania, braku limitu klatek i czterech pasujących odstępów bez synchronizacji. Tylko `VK_NOT_READY` przed przejęciem obrazu pozwala pominąć kopiowanie. Sygnały kolejki i opóźnienia pozostają aktywne. Przerwa lub brak obrazu przez 50 ms przywraca zwykłe pobieranie. `PW_DEATHLOOP_LOAD=0` wyłącza przyspieszenie. Sterownik zaczyna od 16 MiB na arenę, rozszerza ją osobnymi odcinkami po 4 MiB i może zwrócić jeden wolny segment poza szczytem przy zwykłym pomiarze. `PW_DEATHLOOP_HEAP=0` przywraca dawną zasadę wzrostu z zachowaniem pomiarów. Zakresy `PW_DL arena`, `PW_DL live` i `PW_DL host` nachodzą na siebie. Porównuj trendy bez sumowania. `PW_DL pool` nadal pokazuje największy wolny blok. Zasady decyzji strażnika opisano przy 0184.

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

### Pamięć bezpośrednia i strażnik w 0184

**Co wiadomo z dzienników.** W `.local/deathloop/guard47/tavern-close.log` największy blok przez kilka minut miał 528 MiB, przy ostrzeżeniu 512, a w kolejnej próbce okresowej 64. Klatki nadal przychodziły. Przy zamknięciu przerwa od ostatniej klatki wynosiła zero. Licznik Wine `dmem_failures=1` miał wartość 1 już przy starcie i nie wzrósł przy wczytywaniu zapisu. Końcowe 6 029 280 KiB pamięci widoków Wine obejmuje tylko część puli 12 288 MiB. Brakuje sumy wolnych zakresów. Test porównuje dwa warianty przy tym samym największym bloku 64 MiB, z dostępnymi 768 MiB oraz przy rzeczywistym wyczerpaniu.

W `.local/deathloop/guard47/deathloop-3loads.log` przy dwóch ostrzeżeniach największy blok miał 378 i 356 MiB. Po odjęciu liczników Wine i PRX w KiB pozostaje około 717 i 623 MiB poza tymi licznikami. W następnej próbce po 378 największy blok miał 324 MiB, a poza licznikami pozostało około 655 MiB. Znaczenie mają inni właściciele, wyrównanie, równoczesne zmiany i fragmentacja. W testach 650 i 620 MiB to **symulowane** wartości użytecznej pamięci. Przy obu ostrzeżenie znika. Żaden z dzienników nie dowodzi, że kolejny przydział by się udał.

**Które przydziały muszą być ciągłe.** Ścieżki dotyczą forka po nałożeniu łatek, warstwy Mesa PS5 winsys i przypiętych łatek komponentów. `tools/link_radv_prx.sh` eksportuje `pw_radv_direct` w sterowniku wspólnym i prywatnych. Ósma wartość w `wine/ps5/pw_radv_direct.c` wynosi 1. Strażnik sprawdza eksport załadowanego sterownika. Flaga BO wybierająca 32-bitowe okno adresów GPU jest niezależna od architektury procesora gry.

| Odbiorca i kod | Minimum i górna granica pojedynczego zakresu fizycznego | Skutek odmowy |
|---|---|---|
| Wspólny RADV, `radv_ps5_platform.c`, `radv_ps5_bo.c`, RADV 0017–0021 | Pełne strony od 16 KiB, wyrównanie co najmniej 64 KiB, od 2 MiB co najmniej 2 MiB. Zwykłe BO do 2 MiB wymagają jednego odcinka. Po odmowie przydziału fizycznego większe BO mogą użyć do 256 zakresów złożonych z pełnych, wyrównanych fragmentów po 2 MiB. Pierwsza próba obejmuje całe żądanie. `radv_constants.h` podaje limit `0xFFFFFFFC` bajtów przed zaokrągleniem. | Zwrot częściowych przydziałów. Odzyskanie pamięci lub oczekiwanie na zakończenie pracy GPU i ponowna próba. Ostatecznie błąd braku pamięci urządzenia, dla metadanych pamięci hosta. Zatrzymanie GPU może zablokować oczekiwanie. DXVK `dxvk_memory.cpp` próbuje też mniejszych bloków i może zwrócić null. Gra może się zakończyć. |
| Wszystkie odmiany RADV, `radv_ps5_platform.h`, `radv_ps5_memory_alloc_replayable`, `wsi_common_videoout.c` | Okno i odtwarzanie przechwyconych adresów wymagają ciągłości od strony do rozmiaru żądania i dostępnego okna. Okno ma 4 GiB, odtwarzanie wewnątrz niego używa 2–256 MiB. Bufor cykliczny ma 16 MiB. Nowy zestaw pięciu buforów wyświetlania wymaga 10–160 MiB z wyrównaniem 2 MiB, przy 1080p 50 MiB. `native/pw_videoout_ps5.c` osobno pobiera 48 MiB i 64 KiB na kursor. | Brak pamięci, nieprawidłowy adres odtwarzania lub błąd inicjalizacji wyświetlania. Aliasy zasobów rzadkich nie tworzą wolnej pamięci. Przy największym bloku 64 MiB nowy zestaw 4K może się nie zmieścić. |
| CONTROL Resonant i Alan Wake 2, `remedy/radv-0022`. DEATHLOOP, `deathloop/radv-0023` do 0026 i `heap-0001` | Oba sterowniki zachowują granice BO i odzyskują pamięć zasobów rzadkich. Każdy segment sterty sterownika wymaga jednego odcinka, zwykle 16 MiB na arenę. DEATHLOOP może zwiększać arenę o wielokrotności 4 MiB i mapuje dla CS 1 lub 1,25 MiB. Duże przydziały zależą od żądania. | Ponowienie po odzyskaniu pamięci, potem błąd Vulkan. Po wyczerpaniu puli CS pozostaje malloc. W DEATHLOOP VKD3D 0008 może oddać pamięć roboczą i raz ponowić próbę po odmowie urządzenia. `vkd3d_allocate_device_memory` może zwrócić `E_OUTOFMEMORY`. |
| OpenGL przez Zink, `zink_bo.c`, `bo_create_internal` i `zink_bo_create` | Małe bufory współdzielą pamięć Vulkan. Przydziały bezpośrednie podlegają zasadom RADV od strony 16 KiB po te same limity BO, bez oddzielnego alokatora fizycznego. | Czyszczenie pamięci podręcznej i ponowienie, potem null. GL może zgłosić `GL_OUT_OF_MEMORY`. `ZINK_DEBUG_MEM` może przerwać proces. Dostępny kod Mesy 1ba9874 jest punktem odniesienia. Dostarczana biblioteka 4778ff0 zawiera nazwę funkcji Vulkan i komunikaty błędów. Bez sieci nie potwierdzono jej dokładnego źródła ani obsługi błędów we wszystkich wywołaniach GL. |
| Widoki Wine, `pw_wine_dmem.c`, `back` i `pw_wine_dmem_protect`, `pw_wine_dmem_ps5.c` | Minimum i wyrównanie 16 KiB. Nowa luka lub podmiana pod stałym adresem może wymagać całego żądanego zakresu, bez mniejszego ogólnego limitu. Mała sekcja w pamięci bezpośredniej zajmuje do 16 MiB, doładowanie obrazu do 256 KiB, a Top Spin 4 pobiera 2 MiB na użyte przesunięcie. | `ENOMEM`, `STATUS_NO_MEMORY` lub `STATUS_COMMITMENT_LIMIT` (Wine 1090). Nieobsłużony błąd strony może zakończyć proces. Tylko główny proces BeamNG z aktywnym budżetem ponawia kwalifikujące się przydziały do odczytu i zapisu do 1 GiB w maksymalnie 128 częściach, od 16 MiB do pojedynczych stron (0146–0150). |
| Sterta uniksowa Wine, `pw_wine_heap.c` i łatka upstream 0002 `heap_map` | Wyrównanie 16 KiB. Tablica 1,5 MiB, odcinki 1 MiB na małe obiekty, duże mapowania od 80 KiB do 4 GiB z nagłówkami i zaokrągleniem. Każde wymaga jednego odcinka. | Gdy zapas spada poniżej 256 MiB, preferowana jest pamięć elastyczna do limitu 128 MiB. Po odmowie przydziału bezpośredniego także możliwe jest przejście na pamięć elastyczną. Ostatecznie null. |
| Procesy pomocnicze, `native/pw_children_ps5.c`, `native/child/pw_child_dmem_ps5.c` i `pw_children_dmem.h` | Jeden ciągły odcinek rezerwy wyrównany do 2 MiB, 64–4096 MiB, zwykle 384. Przydziały Wine procesu potomnego od 16 KiB do pozostałego limitu, zwykle 1024 MiB na proces, 1536 dla renderera z budżetem. | Odmowa zatrzymuje uzupełnianie rezerwy. W granicach limitu proces próbuje puli aplikacji, potem systemowej. Zapas elastyczny na widoki wynosi domyślnie 256 MiB. Proces może zgłosić błąd lub się zakończyć. Dopuszczanie procesów i zwalnianie rezerwy nadal uwzględniają największy blok. |

**Decyzja.** Raz na sekundę `native/wine64_main.c` odczytuje rozmiar największego wolnego bloku L. Gdy sterownik potwierdzi obsługę fragmentów i przegląd zakończy się w całości, użyteczna pamięć U to większa z dwóch wartości, L oraz sumy pełnych fragmentów po 2 MiB. Początek każdego zakresu zaokrąglamy w górę, a koniec w dół. L nie jest doliczane drugi raz. `src/pw_memory_guard.c` ostrzega przy U ≤ 512 MiB lub L ≤ 256 MiB. Drugi próg uwzględnia zapas dla sterty Wine. Ponowne ostrzeżenie wymaga przekroczenia obu progów ostrzegania o ponad 64 MiB przez 30 sekund (0160).

| Pamięć bezpośrednia przy domyślnych progach | Kiedy strażnik żąda zamknięcia | Czas na wyjście po Alt+F4 |
|---|---|---|
| U ≤ 128 MiB lub L ≤ 32 MiB | Po 10 sekundach utrzymania stanu zatrzymania | 5 s |
| Szybki spadek do U ≤ 128 MiB | Przy drugim z dwóch kolejnych spadków o co najmniej 64 MiB każdy, jeśli średnie tempo w obu przedziałach łącznie wynosi co najmniej 160 MiB/s | 250 ms |
| Stan krytyczny U ≤ 64 MiB | Po 3 sekundach kolejnych pełnych pomiarów w tym zakresie | 250 ms |

Czas na wyjście skraca się do 250 ms tylko przy szybkim spadku lub utrzymującym się stanie krytycznym. W obu przypadkach U musi spaść do progu `direct_stop` (domyślnie 128 MiB) lub poniżej niego. Odczyt powyżej 64 MiB zeruje licznik stanu krytycznego, nawet jeśli nadal trwa zwykłe odliczanie do zamknięcia. Przy pomiarach co sekundę od pierwszego do czwartego odczytu krytycznego mijają trzy sekundy. Niepełny odczyt lub przerwa ponad 2 sekundy przerywa ciąg pomiarów dla obu reguł awaryjnych. Progi profilu dotyczą U i ograniczają progi L. Zero wyłącza odpowiedni próg. Zerowy próg zatrzymania dla pamięci bezpośredniej wyłącza też obie reguły awaryjne.

Próg 32 MiB to dwukrotność limitu 16 MiB dla małej sekcji Wine (`wine/ps5/memory/pw_small_sections.h`). Przy L = 64 MiB i dużym U po ostrzeżeniu można dalej grać w Tavern. Nowy zestaw buforów wyświetlania jest rzadko potrzebny podczas gry. Może się nie zmieścić, podobnie jak duży widok Wine, nowy odcinek rezerwy procesu pomocniczego lub mapowanie GPU.

**Czas zamknięcia względem .46.** Przy pełnych pomiarach 0184 może zamknąć grę wcześniej niż .46 tylko wtedy, gdy samo U osiągnie próg zatrzymania lub spadnie poniżej niego. Ponieważ U ≥ L, zwykłe zatrzymanie z powodu pamięci bezpośredniej spełnia również warunek .46 dla L. Gdy brakuje pamięci w kilku pulach, .46 odmierza czas dla jednej przyczyny i daje pierwszeństwo pamięci bezpośredniej przed elastyczną. Zmiana tego pierwszeństwa rozpoczyna odliczanie dla pamięci elastycznej od nowa, nawet jeśli dzięki wysokiemu U strażnik nie zatrzymuje gry z powodu pamięci bezpośredniej.

**Wczytywanie i ograniczenia.** W ciągu 4 sekund przed ostrzeżeniem w DEATHLOOP przy L = 356 MiB łączne zużycie pamięci przez Wine i PRX wzrosło o około 1,2 GiB. Sekundę później L nadal wynosiło 356 MiB. Do następnego raportu zużycie pamięci przez PRX spadło o około 1 GiB.

Testy na hoście symulują spadek U w tempie 300 MiB/s przez 4 sekundy, utrzymanie najniższego poziomu przez 5 sekund i odzyskanie 1 GiB. Przy 300, 200 i 140 MiB gra działa dalej. Przy 100 MiB w tym scenariuszu grę może zamknąć tylko reguła szybkiego spadku. Zadziała od razu po osiągnięciu 100 MiB. Przy spadku o 40 MiB/s gra wytrzymuje te same pięć sekund przy 100 MiB i odzyskuje pamięć.

Tak jak w .46, przy spadku o 1 GiB w 5 sekund (około 205 MiB/s) pomiary co sekundę mogą nie wystarczyć. Po odczytach 1024, 820, 614, 410 i 204 MiB pula może się wyczerpać przed kolejnym pomiarem. Przy poprzednim wyczerpaniu pamięci gra zakończyła się błędem, a konsola działała dalej.

**Powrót do poprzednich zasad i koszt.** `native/pw_guard_direct.h` wykorzystuje pierwszy odczyt z wyrównaniem 16 KiB, przeszukuje rozłączne zakresy i ponownie sprawdza początek oraz rozmiar największego bloku. Pomija poddrzewa mniejsze od 2 MiB, dzięki czemu nie musi sprawdzać każdego drobnego fragmentu. Granice to 64 wpisy na stosie, do dwóch zapytań na kandydata i końcowa kontrola, 512 dodatkowych zapytań, 256 uwzględnionych zakresów i budżet 1,5 ms na próbkę. Bez alokacji, oczekiwania ani ładowania modułów. Trwające wywołanie jądra może przekroczyć budżet. W archiwalnym przebiegu BeamNG na .43 mediana czasu dawnego przeglądu stron dla 162 próbek po 512 wywołań wynosiła 1026 µs. Model Tavern z 12 zakresami wymaga 25 dodatkowych zapytań. Stały największy blok nie wyklucza równoczesnych zmian w innych zakresach. Na sprzęcie zmierz odstępy między klatkami oraz czas nowego przeglądu. Powyżej 1024 MiB największego bloku przegląd odbywa się tylko przy raportowaniu, chyba że próg profilu lub histereza wymagają więcej. Błąd zegara, zapytania, niepoprawny przedział, zmiana największego bloku lub wyczerpanie limitu powoduje odrzucenie całej sumy. Bez obsługi w sterowniku obowiązują pierwotne progi i czasy dla największego bloku. Nieudany pierwszy odczyt pozostaje nieznany. Progi pamięci rezydentnej i elastycznej oraz limit czasu bez klatki pozostają bez zmian.

**Zakres i wycofanie.** Wspólny RADV, Zink przez RADV, DEATHLOOP i obie gry Remedy stosują nowe zasady, gdy załadowany sterownik potwierdzi obsługę. Budżety, rozmieszczenie przydziałów, sterowniki i ponowienia pozostają bez zmian. BeamNG przy `cef_budget > 0` zachowuje zwalnianie rezerwy z 0145, rozmieszczenie z 0148, granicę 1024 MiB i częściowy wynik po wyczerpaniu budżetu z 0158, progi, czasy i zwykłe oczekiwanie na wyjście. Pomija przełącznik wycofania. W innych grach dodaj jeden wiersz `env = PW_GUARD_PIECES=0` w `[debug]` i uruchom grę ponownie, by przywrócić poprzednie decyzje. W pełnym, pięciowierszowym zestawie Alan Wake 2 użyj zamiast niego `PW_GUARD_PIECES=0+children`. Tytuł wykorzysta ten wiersz i odtworzy wyparte `PW_CHILDREN=1`. Jawne ustawienie procesów pomocniczych ma pierwszeństwo. Przełącznik wymaga uruchomienia przekazującego ręczne wiersze. Steam Online CEG rezerwuje wszystkie pięć (`src/game_launch.c`). Usuń wiersz, by wrócić do ustawień domyślnych.

**Odczyt dziennika.** `PW_WINE64 guard pool` pojawia się przy ostrzeżeniach, zamknięciu i co 30 próbek, począwszy od pierwszej. `usable_mib` to zmierzona wartość lub wartość zastępcza, `largest_mib` to pierwotny odczyt, `ranges` to liczba uwzględnionych zakresów, `wine_kib` i `prx_kib` to niezależne pomiary udziałów. Brak danych oznacza −1. Sterta i aktywne BO są już wliczone. `calls` i `us` mierzą dodatkowy przegląd. `status` wynosi 0 dla pełnego wyniku, 1 dla limitu, 2 dla błędu, 3 dla zmiany lub niespójności, 4 przy braku pomiaru, 5 przy braku obsługi fragmentów i 6 przy wyłączeniu. `urgent` oznacza skróconą procedurę wyjścia. `verdict` wynosi 0 przy zwykłej pracy, 1 przy ostrzeżeniu, 2 przy zamknięciu. Bez identyfikatorów. `PW_DL pool` zachowuje największy blok i szczegóły składników z tą samą częstotliwością. Nakładka i minimum sesji używają wartości przekazanej strażnikowi. Pomiar diagnostyczny powyżej pasma ostrzegania nie wpływa na tę wartość.

### 0185 · Prywatność w dzienniku sesji

Wątek zapisu zastępuje cyfry znakiem `*` we własnym buforze przed rotacją i wysyłką do ps5log, poza obiema blokadami. Rozpoznaje ciągi dokładnie 17 cyfr od `76561197960265728` do `76561202255233023` włącznie. Litery też wyznaczają granicę. Pozostałe liczby zostają bez zmian. Pole konta w `[U:1:n]`, `userdata\<accountid>` lub `userdata/<accountid>` może mieć od jednej do dziesięciu cyfr o wartości do 4294967295. Przy nazwie katalogu wielkość liter ASCII nie ma znaczenia. Dopuszczalne są też podwójne ukośniki odwrotne w śladach Wine. Sam numer konta jest niejednoznaczny i pozostaje widoczny.

Czytniki Wine, stdout i serwera składają wiersze z wielu zapisów i odczytów. Przy wymuszonym podziale po 1023 bajtach każdy czytnik przenosi do 20 bajtów do następnego rekordu. Obsługa procesów potomnych uwzględnia też granicę 511 bajtów i krótszy bufor ostatnich wierszy. Do zapisu trafia tekst po konwersji, w tym z UTF-16 na UTF-8. Filtr nie dekoduje surowego UTF-16 ani dowolnych kodowań. Obejmuje także nagłówek sesji, ucięte rekordy i komunikat końcowy. Niezmieniona obsługa sygnałów wypisuje tylko stałe etykiety i 16 cyfr szesnastkowych na pole. Nie dodano blokad ani alokacji. Skanowanie ma koszt liniowy i zachowuje liczbę bajtów. `pw_online_trace_line` nadal rozpoznaje kategorię wiersza procesu potomnego przed odrzuceniem dowolnego tekstu w trybie prywatnym. Komunikacja procesów, rozpoznawanie restartu i pliki gry pozostają bez zmian. Przed publikacją dziennika sprawdź, czy nie ma w nim innych danych osobowych.

Na hoście arm64 z Clang `-O2` sam filtr zużywał około 1,0 ms czasu procesora na 10 000 sztucznych rekordów po 128 bajtów i 8,6 ms na 10 000 rekordów po 1024 bajty, z jednym identyfikatorem w każdym lub bez niego. Pomiar obejmuje po 320 buforów po 512 KiB w każdym wariancie. Nie obejmuje formatowania, operacji wejścia i wyjścia ani planowania wątków na konsoli.

### 0186 · Authenticode

Metal Gear Solid V sprawdza podpis `steam_api64.dll`. Obie dostarczone łatki zawierają identyczne tablice certyfikatów i kod silnika. Wine 1323 adaptuje łatkę Playden 1051 Leonarda Lobato z `leolobato/prospero-win`, rewizja `ced042091a73341542e4312579b320330566b4b2` (LGPL-2.1-or-later). PC5 0257 / Wine 1121 (GPL-3.0) posłużyła tylko do porównania. Pochodzenie plików DER z programu certyfikatów Microsoftu opisuje `dlls/wintrust/codesign_roots.h`. Testy na hoście porównały wszystkie 8147 bajtów z obiema łatkami.

| Certyfikat | Ważny do UTC | SHA-1 | SHA-256 |
|---|---|---|---|
| VeriSign Class 3 G5 | 2036-07-16 | `4eb6d578499b1ccf5f581ead56be3d9b6744a5e5` | `9acfab7e43c8d880d06b262a94deeee4b4659989c3d0caf19baf6405e41ab7df` |
| VeriSign Universal | 2037-12-01 | `3679ca35668772304d30a5fb873b0fa77bb70d54` | `2399561127a57125de8cefea610ddf2fa078b5c8067f4e828290bfb860e84b3c` |
| VeriSign Class 3 G3 | 2036-07-16 | `132d0d45534b6997cdb2d5c339e25576609b5cc6` | `eb04cf5eb1f39afa762f2bb120f296cba520c1b97db1589565b81cb9a17b7244` |
| VeriSign Class 3 | 2028-08-01 | `742c3192e607e424eb4549542be1bbc53e6174e2` | `e7685634efacf69ace939a6b255b7b4fabef42935b50a265acb5cb6027e44e70` |
| VeriSign Class 3 | 2028-08-02 | `a1db6393916f17e4185509400415c70240b0ae6b` | `a4b6b3996fc2f306b3fd8681bd63413d8c5009cc4fa329c2ccf0e2fa1b140305` |
| thawte Primary | 2036-07-16 | `91c6d6ee3e8ac86384e548c299295c756c817b81` | `8d722f81a9c113c0791df136a2966db26c950a971db46b4199f4ea54b78bfb9f` |
| Thawte Timestamping | 2020-12-31 | `be36a4562fb2ee05dbb3d32323adf445084ed656` | `6b6c1e01f590f5afc5fcf85cd0b9396884048659fc2c6d1170d68b045216c3fd` |
| GeoTrust Primary | 2036-07-16 | `323c118e1bf7b8b65254e2e2100dd6029037f096` | `37d51006c512eaab626421f1ec8c92013fc5f82ae98ee533eb4619b8deb4d06c` |
| GeoTrust Global | 2022-05-21 | `de28f4a4ffe5b92fa3c503d1a349a7f9962a8212` | `ff856a2d251dcd88d36656f450126798cfabaade40799c722de4d2b5db36a73a` |

Najpierw działa domyślny silnik. Ponowną próbę wywołuje tylko brak korzenia lub wystawcy dla pliku PE przy `WINTRUST_ACTION_GENERIC_VERIFY_V2`, bez własnego silnika i wskazanego zastosowania. Kolekcja tworzona na czas wywołania łączy systemowy Root z magazynem w pamięci przez `hExclusiveRoot`. Wymaga użycia do podpisywania kodu i zachowuje sprawdzanie skrótu obrazu, podpisu i końcowej polityki. Do Root nic nie trafia. Zwykłe certyfikaty, katalogi, crypt32, WinHTTP, Schannel i pakiet TLS zachowują dotychczasowe zasady. Żaden z dziewięciu certyfikatów DER nie występuje w podstawowym pakiecie 121 certyfikatów TLS. Kontrola sprawdza jego SHA-256 osobno w obu archiwach ZIP.

Ta rewizja Wine odczytuje datę kontrasygnaty bez jej uwierzytelnienia i może użyć czasu utworzenia pliku. Nowa próba sprawdza podpisany skrót zawartości. Datę historyczną dopuszcza tylko dla zweryfikowanej kontrasygnaty RSA PKCS #9 powiązanej z podpisem głównym, z zastosowaniem do znakowania czasem i prawidłowym łańcuchem w tej dacie. W pozostałych przypadkach obowiązuje czas bieżący, także przy ograniczeniu do okresu ważności podpisu. Nie ma globalnego wyjątku dla upływu ważności. Thawte Timestamping i GeoTrust Global były ważne w 2015 roku, a w 2026 już wygasły. Testy na hoście korzystają z OpenSSL, podpisanego pliku testowego PE z Wine i symulacji wyników budowy łańcucha. Ponowna próba nie używa daty z tokenu RFC 3161. Nadal brak potwierdzenia pełnej zgodności z politykami Windows, rzeczywistych wywołań WinVerifyTrust po linkowaniu i wyniku dla pliku MGSV.

## 3. Źródła i kompilacja

0185 i adaptacja 1323 mają licencję LGPL-2.1-or-later. 0181 adaptuje zmianę Leonarda Lobato z Playden prospero-win b4f240364 (LGPL-2.1-or-later). VKD3D-Proton 0008 niezależnie realizuje pomysł z Playden PS5_Mesa b691dcd3d i ee4ab404 (MIT). RADV 0026 korzysta z map zaadaptowanych w 0023 z e9b8b93. 0183 przenosi PC5 0270 / Wine 1129 z bornaradusin/PC5 `ad763b5612b4dbfc9c1c416f8d928b15b3dfa40b` (GPL-3.0). DXVK 0008 ma licencję Zlib. Zobacz `ps5steam-source/deathloop/NOTICE.txt` i `SOURCES.txt`.

Czysta kopia repozytorium wymaga eksportu źródeł z kompilacji natywnego RADV. `python3 scripts/radv_build.py build` korzysta z `third_party/radv/UPSTREAM.json` i `docker/radv/build-radv.sh`, aby zarchiwizować rewizję SDK za pomocą Git. Kompilacja offline oczekuje wyeksportowanego pliku lub identycznej kopii pod ścieżką `.toolchain/radv/1ba9874f4786/sources/PS5_PayloadSDK-611893fc25ef3e138f5bc2c90d829d8b58174cd2.tar.gz`. SHA-256 wynosi `3b9dc1eade09e07180c7ae87cf2f5b6480f38fbd15e0196ba0bdc485154adaad`. Sterownik sprawdza też oba pliki źródłowe. Z dlmalloc 2.8.6 Douga Lei (`malloc.c`, MIT-0) i `mspace.c` Mihawka (GPL-3.0-or-later) powstaje wyłącznie zamiennik `mspace.o` w tymczasowej kopii. Wolumin RADV runtime z `python3 scripts/runtime_build.py radv` zachowuje SDK 95c08f2, jego mapowania i funkcje pośredniczące. Obie kompilacje dostarczają różnych składników.

**Kompilacja przyrostowa od 0184.** Uruchom `bash .local/runtime47-rc/build.sh wintrust`. To samo polecenie wznawia pracę. Skrypt sprawdza stare dane przez `python3 scripts/runtime47.py record --base-only`. Dokładny zapis pochodzenia 0183 lub 0184 dla Wine 1322 jest ważny tylko dla 160 niezmienionych modułów ze znanymi sumami. Nowe cele `wine-ps5 --wintrust-only` mają osobny zapis 0186 w `patched/wintrust`. Pełna kompilacja ma jeden aktualny zapis. Skrypt sprawdza SHA-256 gotowych kroków i kolejno przebudowuje oba warianty tytułu. Powstaje też niezmieniony program ładujący procesy potomne. DXVK, prywatna para, GBE i bazowy szablon pozostają z poprzedniej kompilacji.

Jedyne zmiany Wine względem 0184 to `x86_64-windows/wintrust.dll` i `i386-windows/wintrust.dll`. Blokada łączy każdą ścieżkę runtime z kopią w szablonie w `build.template.wine_pe_0.2.0-ps5pcgl.47`. Przebuduj nakładkę, aby te same biblioteki trafiły odpowiednio do `drive_c/windows/system32` i `drive_c/windows/syswow64`. Bez wineboot. Trzeba ponownie spakować oba warianty. Kontrola sprawdza też 18 niewysyłanych wyników kompilacji, a przed zatwierdzeniem sum porównuje z 0184 wszystkie 1633 ścieżki Wine w obu archiwach i 1934 pliki szablonu. Zachowaj lokalny `.local/runtime47-rc/0184-files.json` do szczegółowej diagnostyki. Przed próbą użyj świeżego prefiksu lub odśwież poprzednią bazę .47 i prefiks. Sam numer wersji nie rozróżnia obu kandydatów.

**Zmiany samego sterownika po 0186.** Zachowaj `USE_SPIN_LOCKS=1`, `MMAP_CLEARS=1` i `MLOCK_T dl_lock` w heap 0001. Wersja z pthread wywołała przy starcie `pthread_mutexattr_init` pod adresem NULL. Host sprawdza osiem niezdefiniowanych symboli przebudowanego obiektu PS5, w tym `sched_yield`. Natywne archiwum 611893f różni się od SDK runtime. `build47.sh` porównuje bezpośrednio z obiektem tego SDK. Gdy dostępne są natywny eksport Mesy i PyYAML, host kompiluje też na PS5 pliki obsługi strumieni, BO i platformy przed i po 0026 oraz porównuje importy po częściowym linkowaniu. Istniejący końcowy krok `tests.test_runtime47_release.Inputs` sprawdza, czy po linkowaniu prywatny PRX zawiera nowe niezdefiniowane symbole dynamiczne lub nowych dostawców względem przypiętego standardowego `libvulkan.prx`. Potrzebne są oba testy, bo brakujący cel wywołania może nie trafić do końcowej tabeli importów.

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
python3 scripts/runtime47.py audit
python3 scripts/runtime_build.py pin --derivation 'Base .1 with .47 overlay including wintrust.dll x64/i386 and DXVK 2.6.2-prospero3 0001-0008 on x64/x86, private pair outside template' --changed '0181-0186, Wine 1321-1323, DXVK 0008, DEATHLOOP vkd3d 0008, RADV 0026 and heap 0001'
python3 scripts/runtime_build.py verify
.toolchain/contract-python/bin/python -m unittest discover -s tests -p 'test_runtime47*.py'
```

Na komputerze do kompilacji `bash .local/runtime47-rc/build.sh` wykonuje niezależne kroki równolegle i zapisuje dzienniki w `.local/runtime47-rc/out`. Po jednym udanym przebiegu dla sprawdzonych zmian RADV 0026 lub heap 0001 użyj `bash .local/runtime47-rc/driver.sh`. Skrypt wykonuje `prepare --driver-only`, przebudowuje sterownik, sprawdza pozostałe pliki przez `record --driver-only`, kopiuje parę, ponownie pakuje oba warianty i odświeża kopię blokady. Korzysta z gotowego Wine, obu tytułów, rdzenia, DXVK i szablonu.

Jeżeli sterownik zmieni się przed pierwszą pełną kompilacją, najpierw odśwież jego sprawdzone źródła poleceniem `python3 scripts/runtime47.py prepare --driver-only`.

## 4. Pakiet i aplikacja

`VERSION` zawiera `1.6.0`, a `packaging/sce_sys/param.json` ma `contentVersion` `01.006.000`. Po akceptacji `bash .local/runtime47-rc/build.sh local-pins` uruchamia lokalnie `python3 scripts/runtime_build.py publish --sync-private-version`. Zapisuje `dist/release/runtime-0.2.0-ps5pcgl.47/`, generuje `src/runtime_pin_data.h` i ustawia `PS5PCGL_PRIVATE_RUNTIME_VERSION` w `src/runtime_prospero.h`. Aplikacja powstaje po tym kroku i zawiera `pw.bin`.

Dwie pełne budowy od podstaw dały identyczne co do bajta pakiety, manifest, szablon i sumy. Tabela opisuje wydane pliki.

| Plik | Bajty | SHA-256 |
|---|---:|---|
| `ps5pcgl-runtime-0.2.0-ps5pcgl.47.zip` (wydanie) | 394004009 | `ab694373525f1bed5fcfc76dbd34c4ba7c9ecc4e26391879e16b07290a03b031` |
| `ps5pcgl-runtime.json` (wydanie) | 527853 | `879f807427e28710f43e854ad5090fca47b1524eaaccaaefcdcbd171f492db12` |
| `ps5pcgl-template-0.2.0-ps5pcgl.47.zip` (wydanie) | 151033200 | `a9e137d3e432cb5332c2197db1c72240258334d38781d6c181f17740e5ae0e2c` |
| `template.json` | 335979 | `3d0fd2eb078a47421fa7c3b47e51614f167aa1b193a61d621271a470f7d164d1` |
| `pw.bin` | 419455 | `b2c39f69c7f3b52782fcbd7207f2210ab1ba525b3376d8840e63ac31e4dbebc2` |
| `eboot.bin` | 414447 | `876f40f8e69d20e3ee40f091740c1f1b1abacb25aa1e8c79871c91964afa155e` |
| `package.json` (samodzielny) | 21754 | `d3c767fe6d0fb6c24c453b0a13ba2a7418f207cad5948475e6597a4a0a3fd5ca` |
| `package.json` (w tytule) | 21833 | `fa984f991a62e35ad7a073cec7ed12950c36af0d72365d3f0c213d67560101bd` |
| `UPSTREAM-0.2.0-ps5pcgl.47.json` | 381371 | `a71ae77be89f3c9dd09111e6c1c7e6bd5d33fd7affc0d13d75f6f1015c87b5a3` |
| `x86_64-windows/wintrust.dll` | 1006599 | `106779a39783ed85cb07c04970d680979a36d7f4d57aac5a78c9aa673965d651` |
| `i386-windows/wintrust.dll` | 799534 | `dd21316bf644419ef2e5ef865275d9a053398ac68397ecaaf81ba1699aa42675` |
| `pw_child.elf` | 223528 | `ef32bd3a066437d4ca7b2fe0ae89403bcb6237e0a06c5ccb1901b70c27a42ebd` |
| `d3d12core.dll` | 5730304 | `b4db603bdb4b05fdb9e2249c20cded40e34e50dc0a357753713cf8b997aa5953` |
| `libvulkan-deathloop.prx` | 24752812 | `f457b7659d91d0b0a904252c9161ff7cb622852aedf9933f2476423c8488f0b6` |

## 5. Odbiór i powrót do .46

**0185 i 1323 na konsoli, jeszcze niewykonane.** W dziennikach prób nie było żadnego identyfikatora Steam, także zamaskowanego. Użyj sztucznych identyfikatorów z obu końców przedziału i liczby tuż poza nim. Podziel zapisy w Wine, stdout i stderr. Lokalnie sprawdź nagłówek, poprzedni plik po rotacji, proces potomny, tekst po konwersji, wyjście i kody kategorii Steam Online. Porównaj czasy klatek i straty przy 10 000 wierszy/s. Sprawdź, czy gra otrzymuje niezmienione dane. Z nowym szablonem uruchom MGSV z oryginalną podpisaną biblioteką. Wykonaj próby podpisów dla x64 i i386 z zaufaną próbką historyczną, obcym niezaufanym plikiem i zmodyfikowaną kopią testową. Ostatnie dwie próby muszą się nie powieść. Sprawdź, czy domyślny silnik nadal odrzuca łańcuch TLS oparty wyłącznie na jednym z dodanych korzeni.

**Dłuższa próba 0184 w innych grach.** Na zgodnej, przebudowanej aplikacji wczytaj ten sam zapis Tavern, graj dłużej niż dawne dziesięć sekund do zamknięcia i porównaj dziennik przed wczytaniem i po nim. Porównaj z jednym ponownym uruchomieniem z `PW_GUARD_PIECES=0`. Powtórz zmiany poziomu w DEATHLOOP i wczytanie w jednej grze Remedy. Porównaj pierwszą zmianę mapy BeamNG z dawnym strażnikiem. Zapisz U, L, liczbę zakresów, stan, udziały składników, czas pomiaru, przerwy między klatkami i powrót do aplikacji. Przerwij przy ostrzeżeniu o rzeczywistym braku pamięci, wielokrotnym przekroczeniu budżetu lub zastoju. Wymuszone wyczerpanie pozostaw testom na hoście.

**Wyniki z 30 grudnia 2026, zestaw przed 0184–0186.**

| Gra | Wynik |
|---|---|
| DEATHLOOP, czwarta próba sterownika | Trzy wczytania w jednej sesji ok. 34 min, bez nieudanego przydziału. W szczycie wolne 1496, 656 i 624 MiB, największy blok 1192, 324 i 356 MiB. Pula CS do 31 457 280 bajtów, PRX minus BO ok. 580–596 MiB, `split_fail=0`. Strażnik ostrzegł przy drugim i trzecim wczytaniu |
| Alan Wake | Start i gra, 52–58 kl./s, normalne wyjście |
| Ale & Tale Tavern | Nowa gra offline działa. Po wczytaniu zapisu największy blok spadł z 528 do 64 MiB i dawny strażnik zamknął grę. To powód łatki 0184 |
| 18+ (OpenGL), Asterix & Obelix XXL (OpenGL), Death Squared (DXVK) | Działają na ustawieniach domyślnych |

**Wyniki z 0184–0186, aplikacja 1.6.0.** W Ale & Tale Tavern wczytano dwa zapisy. Najniższy odczyt to 470 MiB użytecznej pamięci. Chwilę później największy blok miał 48 MiB przy 818 MiB użytecznych, a gra działała dalej. Strażnik tylko ostrzegł. Pomiar trwał do 0,4 ms. Plague Inc: Evolved i pozostałe próby bez ostrzeżeń.

**Do sprawdzenia:** przejście DEATHLOOP na inny poziom (dziennik nie pokazał pełnego przeładowania), maskowanie 0185 w dzienniku, Top Spin 4 (dziewięć wpisów `TS4 view`) i Metal Gear Solid V z oryginalną podpisaną biblioteką. Na tych grach nie potwierdzamy jeszcze poprawek 0183 i 1323. Do porównań służą `PW_DEATHLOOP_CS=0` (bez wspólnej puli) i osobno `PW_DEATHLOOP_HEAP=0` (dawny alokator), każdy jako jedyny ręczny wiersz profilu.

Dla instalacji prywatnej przywróć aplikację 1.5.1 z odpowiednim programem startowym i sumami .46. W wariancie samodzielnym zestaw funkcji pozostał ten sam. Zamknij aplikację, upewnij się, że masz stary pakiet i najpierw sprawdź wynik próby bez zapisu.

```sh
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5pcgl.46/UPSTREAM-0.2.0-ps5pcgl.46.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5pcgl.46/UPSTREAM-0.2.0-ps5pcgl.46.json
```
