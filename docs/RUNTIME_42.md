# Runtime `0.2.0-ps5pcgl.42` — BeamNG.drive na PS5

[English version](en/RUNTIME_42.md)

**Nie uruchamiaj BeamNG.drive. Ryzyko utraty danych na PS5.** Po jeździe z łatką 0137 gracz
wybrał powrót z Freeroam do menu głównego gry. PS5 zawiesiła się. Po restarcie dostępna była
wyłącznie reinstalacja oprogramowania systemu. Gracz przywrócił konsolę i utracił dane.
Nie znamy przyczyny awarii systemu. Łatki 0138 i 0139 sprawdzono tylko lokalnie.

**Potwierdzono jazdę na Smallgrid.** 19 grudnia 2026 gracz uruchomił tryb swobodnej jazdy z domyślnym
Gavrilem D-Series i potwierdził sterowanie. Próba dotyczy lokalnej kopii USB 0.41.0.0 (build 332972),
aplikacji 1.4.8 `344f287038f6`, hosta .42 `212e6901ad36` i modułu `wineserver.prx` z łatkami 1293–1294.
Numerów aplikacji ani runtime’u nie zmieniamy przed wydaniem. Kolejne kompilacje rozróżniamy po identyfikatorach.
[Zgłoszenie #8](https://github.com/sysophelper-droid/ps5pcgl/issues/8) pozostaje otwarte z powodu wcześniejszych
zawieszeń i restartów. Późniejszy test potwierdził też zwykły start do menu. First Drive na West Coast USA zakończyło się awarią.

## Bezpośredni Vulkan w BeamNG 0.41.0.0 x64

**Potwierdzono inicjalizację na wcześniejszym runtime.** Analiza .42 z łatką 0139 odbyła się
wyłącznie na komputerze. Nie potwierdzono działania menu, jazdy ani powrotu do menu z Vulkanem.
Ostrzeżenie o ryzyku utraty danych pozostaje aktualne.

[Wybór renderera](https://documentation.beamng.com/modding/programming/launch_arguments/) odbywa się w silniku.
Przy `-gfx vk` główna ścieżka grafiki prowadzi przez `vulkan-1.dll`, WineVulkan, sterownik okna
Wine i RADV do VideoOut. Pomija tłumaczenie D3D12 przez VKD3D-Proton. Gra nadal działa pod Wine
i korzysta z CEF. Sam wpis `vk_flips` pojawia się też przy D3D12. W logach rozróżniamy
`Vulkan render initialized` oraz `d3d12 render initialized`.

### Archiwalne pomiary na PS5 z 18 grudnia 2026

Cztery różne sesje buildu 332972 potwierdzają utworzenie urządzenia na GPU PS5 z RADV Mesa 26.2.0.
Kopie tego samego logu sprzed i po restarcie liczą się jako jedna sesja. Czasy pochodzą z zegara gry.
Licznik prezentacji nie potwierdza widocznego obrazu ani liczby unikalnych klatek.

| Host | Start renderera | Ostatni `vk_flips` | Wynik |
| --- | ---: | ---: | --- |
| .40 `aa924869e608` | 6,08 s | 77 | Odmowy startu CEF przy 173 i 176 plikach. MainGEUI zgłosił błąd startu. |
| .40 `aa924869e608`, bez dźwięku | 5,47 s | 33 | Odmowy przy 179 plikach, błąd MainGEUI. Po powrocie zgłoszono wyłączenie lub restart PS5. |
| Eksperyment `de4f3ace4b62` | 6,69 s | 307 | Odmowa przy czterech procesach, błąd MainGEUI. |
| Eksperyment `de4f3ace4b62` | 5,67 s | 600 | Pięć procesów, odmowa startu metryk. Czarny ekran i brak reakcji pada. Zapis niepełny. |

### Porównanie z .42

- Sumy SHA-256 ośmiu plików są zgodne między .40, .41 i .42. W runtime sprawdzono
  `libvulkan.prx`, `winevulkan.prx`, `win32u.prx` i obie biblioteki DLL x64. W szablonie
  porównano obie biblioteki w `system32` i `winevulkan.json`. Host, ntdll i obsługa CEF zmieniły się.
- [Wymagania BeamNG](https://documentation.beamng.com/support/troubleshooting/vulkan/) obejmują Vulkan 1.3.
  Kod RADV z parametrami kompilacji PS5 deklaruje API 1.4.354, a WineVulkan obsługuje API 1.4.
  Gra we wszystkich czterech sesjach żądała tych samych 8 rozszerzeń instancji i 27 urządzenia.
  Wszystkie występują w listach rozszerzeń klienta Wine. Sterownik PS5 przekłada
  `VK_KHR_win32_surface` na `VK_KHR_display`. Niektóre rozszerzenia RADV zależą od konfiguracji urządzenia.
- RADV deklaruje m.in. `sparseBinding`, `sparseResidencyBuffer`, semafory osi czasu, adresy buforów,
  indeksowanie deskryptorów, operacje podgrup, `robustBufferAccess2` i `robustImageAccess2`.
  Sterownik PS5 nie oferuje pełnego raportowania rezydencji w shaderach (`has_sparse_prt=false`).
  Obsługa funkcji w sterowniku nie dowodzi ich włączenia w grze. Wynik dotyczy zwykłego obrazu SDR,
  bez weryfikacji VR, HDR i opcjonalnych efektów.
- Test profilu USB z syntetycznym plikiem x64, CEF 150 i `PW_CPU_CORES=6` sprawdza przejście
  D3D12 → Vulkan → Vulkan z `breadcrumbs` → D3D12. Parser forka przyjął każdy profil z pojedynczym
  `-gfx`. Test nie wykonuje kodu gry. Nazwy bibliotek D3D12 mogą pozostać w profilu Wine bez
  wymuszania renderera D3D12.

Brak podstaw do zmiany domyślnego renderera. Porównanie wydajności wymaga tej samej wersji runtime’u,
mapy, auta, ustawień, liczby procesorów i porównywalnego stanu pamięci podręcznej. Wyniki startu
Vulkana nie pozwalają oszacować zużycia pamięci w trakcie jazdy ani bezpieczeństwa zwalniania mapy.

## Zwolnienie mapy z zachowaniem adresów w łatce 0139

W `unmap_area` Wine zastępuje widoki w zarezerwowanym obszarze pustym mapowaniem
(`PROT_NONE`). Przy usuwaniu widoku spoza takiego obszaru woła `munmap`. Łatka 0138
poprawiła tę drugą ścieżkę. Ostatni pomiar z PS5 obejmował 16 517 wywołań `mmap` i 6 wywołań
`munmap` w licznikach Wine. Nie znamy podziału tych operacji między grę, menu i inne zadania.

W modelu z 5303 blokami i drugim wątkiem symulującym alokację przy odtwarzaniu menu
poprzedni kod zwalniał wszystkie bloki pamięci fizycznej przed ponownym zarezerwowaniem adresów.
Drugi wątek zajął wolny zakres już przy pierwszym zwolnieniu. Rezerwacja się nie udała, ale
funkcja zwróciła sukces. Test kontroluje kolejność zdarzeń i nie mierzy częstości tego zjawiska na PS5.

W łatce 0139 alokator od razu próbuje odzyskać adresy bez nadpisywania zajętego zakresu.
Dopiero potem oddaje stare bloki pamięci. Przesuwa pozostałe wpisy tabeli raz na operację.
Jeżeli odzyskanie adresów się nie uda, operacja zwraca błąd. Kolejna operacja na tym zakresie
wymaga udanej rezerwacji. Przy 64 zapamiętanych konfliktach alokator odmawia kolejnej podmiany
wymagającej wolnego wpisu, zanim usunie widok. Poprawka dotyczy wspólnego alokatora Wine.

W profilu BeamNG wpis `PW_CEF vm_mib` podaje wielkość pamięci bezpośredniej i cztery liczniki.
`decommits` i `discards` zliczają zwolnienia z ponowną rezerwacją i bez niej.
`reserve_failures` zlicza utracone rezerwacje, a `missing` podaje liczbę zakresów nadal
oczekujących na odzyskanie. Te liczniki dotyczą procesu gry. `dmem_refused` pochodzi
z osobnego procesu pomocniczego. Sam wzrost licznika nie ustala przyczyny zawieszenia.

Test z dwoma wątkami przeszedł pod ASan/UBSan i osobno pod TSan. Model sprawdził także
częściowe nakładanie się adresów, nasycenie ewidencji, cofnięcie nieudanej zmiany ochrony
i 20 000 losowych operacji. Po poprawce drugi wątek nie przejął adresu w odtworzonym scenariuszu.
Nie ma logu z chwili zawieszenia na PS5. Łatka nie dowodzi usunięcia przyczyny awarii systemu.

W osobnym teście zbiorczego zwolnienia wszystkich 5303 bloków bez konkurencyjnej alokacji
poprzedni kod przesunął 337 398 072 bajty wpisów ewidencji w 5302 wywołaniach. W tym samym
układzie nowy kod nie musiał przesuwać wpisów. Te liczby opisują test syntetyczny i nie mówią
o czasie klatki na konsoli. Instalator zweryfikował też runtime i szablon oraz utworzył prefiks
Wine w pustym katalogu na komputerze. Nie było wdrożenia ani uruchomienia gry na PS5.

## Powrót z Freeroam do menu gry i łatka 0138

Na buildzie `44f18ef5d800` z hostem `eb112fdfbbda` i `PW_CPU_CORES=6` ostatnia lokalna
kopia logu kończy się na wpisie 4370. Po pauzie i menu kołowym gra wróciła do `play`.
Oba renderery nadal wysyłały żądania. Pozostawało 172 MiB wolnej pamięci elastycznej.
Runtime raportował 5303 zakresy i 3 645 408 KiB pamięci bezpośredniej. Odczyt zakończył się
po ustalonej liczbie próbek, zanim gracz opuścił Freeroam. Nie zarejestrowano zwalniania mapy,
powrotu do menu ani awarii. Wyjście z mapy w działającym procesie różni się od zamknięcia
całej gry przez nakładkę PCGL. Wcześniejszy log z zamykania Smallgrid dotyczy tej drugiej ścieżki.

### Co odtworzono lokalnie

- Przy odmowie alokacji pomocnik wywoływał diagnostykę jeszcze pod blokadą alokatora Wine.
  Odczyt `__wine_ps5_fallback_stats` próbował zdobyć tę samą blokadę. W modelu limit pomocnika
  i odmowa systemowa kończyły się przekroczeniem czasu przed próbą użycia pamięci elastycznej.
  Teraz alokator ustawia tylko flagę. Pomocnik wysyła ją w kolejnym raporcie, a host zapisuje
  `dmem_refused=1` raz na proces. Wpis mówi o odmowie, nie o wyniku próby użycia pamięci zapasowej.
- Przy usuwaniu mapowania runtime wykonywał dwa wywołania usuwające ten sam zakres.
  Drugie następowało także po błędzie pierwszego. W modelu zniknęło wtedy mapowanie nadal
  obecne w ewidencji. `pw_wine_dmem_discard` usuwa je raz pod blokadą. Ewidencja i referencje
  do widoku zmieniają się dopiero po powodzeniu. Zwykła dekomitacja zachowuje rezerwację.
- W profilu BeamNG wątek obsługi pomocnika i ścieżka kończenia procesu omijają blokujące
  odczyty statystyk sterty i pamięci bezpośredniej. Pętla hosta korzysta z
  `__wine_ps5_try_memory_stats`. Przy zajętym alokatorze pomija próbkę i nadal mierzy
  wolną pamięć elastyczną. Pełny profil z sześcioma procesorami zajmował wszystkie pięć
  miejsc na zmienne. Host ustawia teraz domyślnie `PW_SAFE_SUSPEND=1` w profilu BeamNG
  z pomocnikami i `PW_CEF_BUDGET=1`. Jawna opcja profilu zachowuje pierwszeństwo.

Testy objęły po 1000 odmów obu typów, odczyt podczas zwalniania, błąd usuwania i trzy
kolejności zwalniania 5303 zakresów o sumarycznym rozmiarze z logu. Adresy i kolejność
były syntetyczne. Poprawka usuwania dotyczy wszystkich użytkowników alokatora, a flaga odmowy
wszystkich pomocników. Testy nie ustalają, który z błędów wystąpił w utraconej końcówce sesji.

### Instalacja w pustym katalogu na komputerze

Dla łatki 0138 sprawdzono 137 łatek forka w obu kolejnościach budowania.
Zestaw testów runtime’u objął 778 testów, 12 pominięto, bez błędów.
Lokalny serwer testowy podał instalatorowi rzeczywiste archiwa runtime’u i szablonu .42.
Instalator rozpakował 2520 i 1935 wpisów, sprawdził sumy i utworzył nowy prefiks Wine
z szablonu. Test nie obejmował instalacji z ProsperoStore, uruchomienia gry na PS5
ani powrotu do menu z aktywnego świata.

## Powrót do menu bez narzuconej mapy

Na PS5 z buildem `344f287038f6` usunięto z profilu BeamNG tylko `-level smallgrid`.
Pozostały `-nocrashreport -gfx d3d12`, silnik `Bin64/BeamNG.drive.x64.exe` i włączeni pomocnicy.
W ustawieniach tego gracza w prefiksie Wine, w pliku
`drive_c/users/prospero/AppData/Local/BeamNG/BeamNG.drive/current/settings/cloud/settings.json`,
ustawiono `onboardingPopupShown` na wartość logiczną `true`. Taką samą wartość zapisuje funkcja pomijania
wprowadzenia w tej wersji gry. Pozostałe wartości, w tym zgody na usługi online i telemetrię, zachowano.
To ustawienie konkretnego profilu. Launcher nie zmienia automatycznie ustawień innych graczy.

Gra zakończyła przejście do `menu` po 32,75 s. Gracz potwierdził sterowanie padem i dostępność Freeroam.
Do samodzielnego wyboru mapy i samochodu służy Freeroam. Wybrana w tej próbie ścieżka
`menu.discover` → `firstDrive.onboarding` jest osobnym wprowadzeniem z własną mapą i pojazdem.

West Coast USA załadowało się po 134 s. Przy uruchamianiu cyfrowych zegarów Vivace host odrzucił dodatkowe
renderery z powodu liczby otwartych plików (212 i 221, `refusal=3`). Gra zgłosiła błąd startu procesu
`VehicleTex-@vivace_gauges_screen` po 151 s. W trakcie tworzenia ruchu wystąpił też niedobór pamięci
bezpośredniej (142 MiB dostępne przy ostrzeżeniu, 164 MiB wolnej pamięci elastycznej).
Host wrócił przez `close-timeout`, `left=0`, `pending=0`. Ustawienie pominięcia wprowadzenia przetrwało powrót.

## Freeroam i odczyty pada

W próbie z aplikacją `52efa512f313` ustawiono profil grafiki Low z gry i poproszono CEF o ponowne
użycie renderera. Uruchomił się jeden renderer. Gra zakończyła przejście do menu po 28,96 s,
a do `menu.freeroamLevels` po 35,22 s. Gracz widział listę map, ale nie mógł się po niej poruszać.
Konsola wymagała restartu. Nie potwierdzono wyboru mapy ani auta.

Odzyskany log obejmuje 364 s pracy hosta. Licznik `inputs` wzrósł do 36 po 71 s od startu silnika
i już się nie zmienił. Zlicza on przekazane zdarzenia klawiatury i myszy, także te przypisane do pada.
Gra nadal pytała o stan XInput. Licznik Vulkan osiągnął 20 012 prezentacji. Żaden z tych pomiarów
nie potwierdza reakcji interfejsu na pad. Zostało co najmniej 218 MiB pamięci elastycznej w próbkach,
bez błędów alokacji pamięci bezpośredniej i bez zgłoszenia utraty renderera. Przyczyna zawieszenia pozostaje otwarta.

W buildzie `9ddf5d86bad8` wycofano wymuszanie `process-per-site` i `renderer-process-limit=1` dla bajtowego API CEF 150.
Etap 6 przeglądarki raportuje tylko obecność tych opcji (bity 1 i 2). Łatka 0136 zapisuje w profilu BeamNG
co 300 cykli zbiorcze liczniki `PW_WINE64 pad_stats`. Pole `fresh` zlicza pierwszą próbkę podłączonego pada
i kolejne ze zmienionym czasem urządzenia. Osobno widać puste odczyty, błędy, próbki przejęte przez system
i rozłączenia. Wpis nie zawiera przycisków, czasu urządzenia ani identyfikatorów gracza.

### Powtórzenie z dwoma rendererami

Na PS5 z aplikacją 1.4.8 `9ddf5d86bad8` i hostem .42 `2f1a04a1ba59` zachowano ten sam profil Low.
Sprawdzono sumy dziesięciu plików aplikacji, obu kopii hosta, manifestu i serwera Wine.
CEF zgłosił `0:6:00` i uruchomił dwa renderery. Menu otworzyło się po 31,78 s,
a lista map Freeroam po 45,34 s. Gracz zgłosił zatrzymanie obrazu i brak reakcji przycisku PS.
Nie uruchamiano ponownie gry.

Ostatni odczyt na żywo obejmował 2700 wywołań odczytu pada i 30 770 świeżych próbek.
Nie było pustych odczytów, błędów, przejęcia przez system ani rozłączeń. Pozostawało 215 MiB
pamięci elastycznej. Przed utratą połączenia nie wystąpił błąd alokacji pamięci bezpośredniej
ani błąd renderera. Zawieszenie na liście map wystąpiło przy jednym i przy dwóch rendererach.

Po restarcie odzyskano 2393 kolejne wpisy z 121,46 s pracy hosta. Przez około 70 s po otwarciu
listy licznik świeżych próbek wzrósł z 30 770 do 77 947, bez błędów, pustych odczytów, rozłączeń
ani przejęcia przez system. Licznik zapytań XInput wzrósł z 1132 do 5281, a prezentacji Vulkan
z 1157 do 5307. Próbki pamięci elastycznej wskazywały co najmniej 210 MiB wolnego miejsca.
Zmiana czasu próbki nie oznacza, że gra otrzymała konkretne naciśnięcie przycisku.

W obu próbach Freeroam proces renderera CEF z 27 wątkami nie wysłał żądania do serwera Wine
przez co najmniej 5 s. Wpis `PW_CHILDREN idle` pojawił się 6,03 s po otwarciu listy w pierwszej
próbie i 5,93 s w drugiej. W logu bezpośredniego startu Smallgrid taki wpis dotyczył tylko
innych pomocników. Host raportuje bezczynność raz na proces. Wpis nie rozstrzyga, czy renderer
wznowił komunikację ani co spowodowało utratę obrazu i reakcji przycisku PS.

### Łatka 0137 i czas procesora

Serwer Wine ustawia priorytety wątków zarejestrowanych we własnym procesie. Wątek renderera
rejestruje się w osobnym procesie. W profilu BeamNG host domyślnie ustawia
`PW_THREAD_PRIORITY_CEILING=740` dla gry, zachowując jawne ustawienie profilu. Tylko dla renderera
w tym profilu moduł `pw_child.elf` sprawdza zasady planowania przy rejestracji wątku Wine i ustawia
`SCHED_RR` w zwykłym paśmie gry. Zachowuje niższe priorytety i inne zasady niż FIFO oraz RR.
Nie zmienia wątku sterującego procesem. Po zmianie odczytuje i sprawdza wynik.

Wpis `PW_CEF progress` łączy liczbę żądań do Wine, czas od ostatniego żądania, liczbę raportów
modułu i czas CPU procesu. Stan 0 oznacza brak pomiaru, 1 aktywność w ostatnich 5 s, 2 dłuższą przerwę.
Host raportuje zmiany stanu i co piątą próbkę. Pole `cpu_ms=-1` oznacza brak danych.
Liczniki `rr`, `fifo`, `other` i `errors` dotyczą rejestracji wątków i zatrzymują się na 255.
`fifo` wskazuje zastany tryb, więc ta sama rejestracja może też zwiększyć `rr` po udanej zmianie.
Sama bezczynność nie wyzwala zamknięcia ani restartu.

### Próba 0137 na PS5

**Wyłączenie PS5 pod koniec ładowania. Nie uruchamiaj gry.** Na aplikacji `44f18ef5d800`
i hoście `eb112fdfbbda` gracz potwierdził działanie wyboru mapy i samochodu padem.
Pozostał ten sam profil Low, D3D12 oraz dwóch aktywnych przy starcie rendererów.
Testy lokalne objęły 162 przypadki, w tym jeden pominięty. Sprawdzono serię 136 łatek
w obu kolejnościach budowania i sumy plików po instalacji.

| Czas silnika | Zdarzenie |
| --- | --- |
| 29,45 s | Gra otworzyła menu. |
| 45,52–60,13 s | Od listy Freeroam do szczegółów Automation Test Track. |
| 63,53–86,83 s | Od listy aut przez konfigurację do opcji. |
| 141,88–156,30 s | Gra zgłosiła załadowanie mapy, rozpoczęła tworzenie Bolide i przejście do `play`. |

Oba procesy CEF zgłosiły po jednej rejestracji z początkowym FIFO. Po zmianie odczytano RR
bez błędów. W czasie wyboru mapy licznik żądań renderera 3 wzrósł z 65 931 do 80 827.
Renderer 2 wielokrotnie wracał ze stanu 2 do 1. Samo pięć sekund bez żądań nie dowodzi
zawieszenia. Zmiana planowania i udana nawigacja wystąpiły razem w jednej próbie.
Nie ustalono, czy przyczyną wcześniejszych zawieszeń było zagłodzenie wątków.

Przy tworzeniu auta host dwukrotnie odmówił startu dodatkowego renderera
(`refusal=3`, 252 i 255 plików). Oba wcześniejsze procesy nadal wysyłały żądania.
Między 161,84 a 187,17 s licznik Vulkan pozostawał na 4311. W ostatnim odczycie na żywo
było wolne 76 MiB pamięci elastycznej. Gra nie potwierdziła gotowości do jazdy przed utratą połączenia.

Po ponownym włączeniu PS5 log runtime’u kończył się na wpisie 13 254, a zapis na żywo na 13 318.
Łącznie zachowano ciągły zapis do 187,17 s czasu silnika. Minimalny odczyt wolnej pamięci elastycznej
wyniósł 47 MiB. Do końca zapisu nie odnotowano błędu alokacji, utraty renderera ani przyczyny
wyłączenia. W ostatniej próbce CEF czas od ostatniego żądania wynosił 301 i 253 ms.
W tej próbie nie doszło do jazdy.

### Jazda po wyborze mapy w Freeroam

Na tej samej aplikacji `44f18ef5d800` i hoście `eb112fdfbbda` zmieniono tylko profil BeamNG.
Po zachowaniu kopii dodano `PW_CPU_CORES=6` w zmiennych środowiskowych gry. Wine potwierdził
6 z 13 procesorów logicznych. Jest to liczba widoczna dla gry, bez rezerwacji rdzeni fizycznych.
Pozostały D3D12, Low, pomocnicy i start bez `-level` ani `-vehicle`. Launcher zachowuje tę opcję
przy następnym starcie i nie ustawia jej automatycznie dla pozostałych profili.

Gracz wszedł do Freeroam. Gra wczytała Automation Test Track i Bolide. Log potwierdza rozpoczęcie
przejścia do `play` po 141,86 s, przerwy w prezentacji klatek trwające 34,10 s i 71,74 s,
a następnie zamknięcie ekranu ładowania po 248,73 s od startu silnika. Gracz potwierdził jazdę.
Zadziałały też pauza i wznowienie. W pierwszej minucie po ładowaniu próbki wskazywały
113–124 MiB wolnej pamięci elastycznej. Od 10,89 do 59,74 s licznik Vulkan wzrósł z 4880 do 7785
(około 59,5 prezentacji na sekundę). To licznik prezentacji, a nie pomiar unikalnych klatek gry.

Dwie odmowy uruchomienia dodatkowego renderera (`refusal=3`, 207 i 210 plików) wystąpiły także
w tej udanej próbie. Oba działające renderery nadal wysyłały żądania. Minimalny odczyt wolnej
pamięci elastycznej podczas ładowania i pierwszej minuty po nim wynosił 92 MiB. Różnice
w wyborze opcji i stanie pamięci podręcznej między próbami ograniczają porównanie.
Nie ustalono, czy sama zmiana liczby procesorów wystarczy do uniknięcia wyłączenia.

## Uruchomienie na Smallgrid

W profilu gry wybrano `Bin64/BeamNG.drive.x64.exe`, D3D12 i włączone procesy pomocnicze. Zachowano
`-nocrashreport -gfx d3d12` i dopisano [argument gry](https://documentation.beamng.com/modding/programming/launch_arguments/)
`-level smallgrid`. Ustawienie dotyczy tego profilu. Powrót do menu opisano powyżej.

W dwóch wcześniejszych sesjach interfejs zatrzymał się na `onboarding` z `route_mounted_not_acknowledged`.
Odzyskane logi nadal pokazywały pracę silnika, w tym 19 142 prezentacje i 279 MiB wolnej pamięci elastycznej
w ostatniej próbce drugiej sesji. Sam licznik prezentacji nie potwierdza obrazu na monitorze. Przyczyna utraty
sygnału HDMI i reakcji przycisku PS pozostaje nieznana.

Po zmianie profilu gra wybrała `play`. Wczytała mapę po 33 s i rozpoczęła tworzenie pickupa po 37 s.
Pojawiły się przerwy między klatkami do około 42 s. Ekran ładowania zniknął po około 134 s od startu silnika.
Dwa renderery działały. Jedną dodatkową próbę startu renderera host odrzucił z powodu oszacowania liczby mapowań
(`refusal=6`), bez przerwania jazdy. W 49 próbkach od 10 do 250 s po zniknięciu ekranu ładowania było wolne
257–271 MiB pamięci elastycznej. W tym przedziale licznik Vulkan wskazał średnio około 59,8 prezentacji na sekundę.
Nie wystąpił błąd mapowania z poprzedniej próby. Ten wynik dotyczy tylko Smallgrid.

## Wnioski z próby 2026-12-19

W aplikacji 1.4.7 z [runtime’em .41](RUNTIME_41.md) przekazanie startu z programu głównego do silnika zapisało argumenty
jako ustawienia gracza. Gra czekała na CrashRpt przed pierwszą klatką. Po ręcznym pominięciu CrashRpt ruszył
D3D12, ale menu pozostało czarne. Wystartowały cztery procesy CEF z pełną rezerwacją. Próba dodania drugiego
renderera przekroczyła limit czterech procesów (`refusal=1`, 98 plików, bez odmowy z powodu plików).
Po około 10 s pierwszy renderer zakończył się z kodem `0x80000003`. Odmowa i wyjątek to osobne zdarzenia.
Nie znamy miejsca wyjątku w rendererze. Wcześniejszy wyjątek w procesie gry w .40 pod przesunięciem
`0x8e0ffec` nastąpił po błędzie procesu GPU. W .41 plik `beamng.log` potwierdza zamknięcie silnika
po utracie renderera `MainGEUI` (23,93 s). Późniejszy `NOTREACHED` z `browser_context_impl.cc` (wiersz 145)
i wyjątek w procesie gry pod `0x174697e` wystąpiły już podczas zamykania. Nadzór zakończył sesję po utracie postępu.

## Zmiana w aplikacji i hipoteza

Reguła dla `BeamNG.drive.x64.exe` z sąsiednim `crashrpt.dll` dodaje brakujące `-nocrashreport` także po przekazaniu.
Jawne `-crashreport` wyłącza dodawanie. Istniejące argumenty pozostają bez zmian. Reguła działa też bez pomocników.

Tylko w profilu silnika z `PW_CHILDREN=1` i `PW_CEF_BUDGET=1`, po potwierdzeniu filtra przez hosta, pośrednik CEF
prosi Chromium o współdzielenie procesu w obrębie witryny (`--process-per-site`) i wyłącza
`SpareRendererForSitePerProcess`. Celem jest uniknięcie zbędnego startu przy zajętych czterech miejscach.
Nie wiemy, czy drugie żądanie dotyczyło procesu zapasowego ani czy jego odmowa wywołała wyjątek.
Pozostają `--renderer-process-limit=1`, niższy limit gracza, progi pamięci i plików oraz nadzór z .41.

W próbie .40 bez pomocników kod 02 według `cef_rule.h` wskazuje na Chromium 138 lub nowsze.
Zasób wersji oryginalnej biblioteki CEF z kopii USB podaje `150.0.20.0`.
Od wersji 138 wyłącznie w procesie przeglądarki powyższego profilu pośrednik dodaje
[`--disable-site-isolation-trials`](https://www.chromium.org/Home/chromium-security/site-isolation/)
i dopisuje [`SitePerProcess`](https://github.com/chromium/chromium/blob/main/chrome/common/chrome_features.cc)
do `--disable-features`, zachowując istniejące wpisy i limit 1023 jednostek UTF-16. Kod 09 oznacza brak miejsca.
Ramka z innej witryny może wymagać osobnego procesu mimo współdzielenia w obrębie witryny.
Ta próba osłabia izolację stron w grze i nadal nie gwarantuje jednego renderera, zwłaszcza przy użyciu DevTools.

## Łatka 0133 i diagnostyka

Host udostępnia `PS5PCGL_CEF_DIAG=1` po podłączeniu filtra stderr (`diagnostics=1`). Tylko renderer dostaje
`--enable-logging=stderr`, `--log-severity=error` i `--log-file=NUL`. Filtr wspólnego stderr zachowuje wpisy
`wine-ps5:` (w tym stan SUD i przestrzeni adresowej) oraz `err:` z opcjonalnym identyfikatorem wątku.
Maskuje poufne argumenty i zachowuje znacznik `WINESERVER` wymagany przez klasyfikator odmowy SUD.
Ze zgłoszeń nieobsłużonych wyjątków pozostaje rodzaj błędu i rozpoznany kod, bez adresu i ścieżki.

Z komunikatów Chromium trafiają do sesji wyłącznie kody. `role=0 id=0` oznacza wspólny kanał gry i przeglądarki.
Dodatnie `id` oznacza numer startu pomocnika. Znacznik punktu przerwania pochodzi z renderera również przy `id=0`.
Każdy czytnik dopuszcza 8 błędów, 8 błędów krytycznych, 4 punkty przerwania i po jednym wystąpieniu kodu pośrednika.
Łączny limit to 64 takie wpisy na sesję, także po ponownym starcie renderera. Przy zamykaniu `suppressed=N`
podaje liczbę rozpoznanych wpisów pominiętych przez limity. Wpisy Wine nie zużywają tej puli.

- Dla roli 4 maska `flags` opisuje argumenty przed wywołaniem pośrednika. Bity 1, 2, 4 i 8 oznaczają odpowiednio
  `--no-sandbox`, `--disable-gpu`, `--disable-gpu-compositing` i `--log-severity=disable`. Przy odmowie porównaj `running` i `max`.
- `chromium=1/2` oznacza ERROR/FATAL. `line` podaje numer wiersza źródła lub 0 przy braku danych.
  `reason=1…7` klasyfikuje słowa komunikatu jako brak pamięci, proces GPU, sandbox, pamięć współdzieloną,
  Mojo/IPC, CHECK lub NOTREACHED. 0 oznacza brak dopasowania.
- Kod pośrednika 11 potwierdza tryb ograniczony. 12 oznacza instalację obserwatora wyjątków w rendererze, 13 jej niepowodzenie.
  Przy instalacji pośrednik zapisuje bazę i `SizeOfImage` modułów. Obserwator porównuje zakresy bez blokady
  programu ładującego, pobiera aktualny uchwyt stderr i zwraca `EXCEPTION_CONTINUE_SEARCH`.
  Dla `break=1` (`0x80000003`) pole `module=1…5` oznacza kolejno właściwą bibliotekę CEF, ntdll, kernelbase,
  program pomocniczy i kernel32. `rva` jest przesunięciem od początku obrazu. Przy `module=0` brak przesunięcia.
- `census=0` z `reason=1/2/3` oznacza oczekiwanie na serwer, brak funkcji lub wersję poniżej 2.
  `census=1` z `reason=0` potwierdza dostępność danych. W .41 serwer zgłosił gotowość około 52 ms po pierwszej próbce,
  później zwracał dane procesów. Brak danych nie uruchamia dodatkowego zegara zastoju.

## Odbiór po osobnej zgodzie

Sprawdź przekazanie do silnika, pojedyncze `-nocrashreport`, pierwszą klatkę i reakcję menu na sterowanie.
Porównaj liczbę startów i odmów roli 4, wynik rezerwacji i kolejność kodów Chromium, wyjątku i wyjścia.
Brak kodu nie wyklucza awarii przed wywołaniem pośrednika. Sprawdź `readers=0`, `left=0`, `stop_drops`,
`pending=0` i stabilność launchera po powrocie. Inna gra z pomocnikami nie powinna emitować `PW_CEF`.

## Próba PS5 z 2026-12-19

Zestaw runtime’u obejmował 774 testy, 11 pominięto, bez błędów. Przeszło 225 testów launchera, pośrednika,
pomocników PE i aktualizacji. Dodatkowa seria obejmująca CEF 150, pakiet i zmianę wersji zaliczyła 57 testów.
Wysłano 1431,1 MB i potwierdzono 22 pliki wykonywalne. Sumy SHA-256 zainstalowanej aplikacji i hosta zgadzały się z lokalnymi.

Gra z USB ruszyła bezpośrednio przez `Bin64/BeamNG.drive.x64.exe` z D3D12 i włączonymi pomocnikami.
Zapisane argumenty już zawierały `-nocrashreport`. W wygenerowanym profilu wystąpił raz.
Ta próba nie sprawdzała przekazania. Host zgłosił `diagnostics=1` i `census=1 reason=0 version=2`.
Wszyscy czterej pomocnicy dostali pełne rezerwacje. Renderer ruszył z `flags=15`. Chromium poprosiło o kolejny
renderer przy `running=4 max=4` (98 plików, bez odmowy z powodu plików). Pierwszy renderer zakończył się
z kodem `0x80000003` po około 13 s. Brak kodów 12 i 13 oraz znacznika wyjątku renderera. Log gry wskazuje
utratę `MainGEUI` po 27,62 s. Błąd przeglądarki w wierszu 145 pojawił się po utracie renderera.

Menu nie działało. Przed wyjściem renderera odczytano `vk_shown=33`, podczas zamykania 36. Powrót przez `wine-exit` z
`readers=0 killed=0 left=0 stop_drops=1`, `suppressed=4` oraz `status=0 pending=0`. Gracz potwierdził,
że po powrocie launcher reaguje. Nie ustalono, czy odmowa spowodowała wyjątek.

### Druga próba i wycofanie eksperymentu

Lokalny build aplikacji `973f83a5aade` poprosił o `--single-process` w przeglądarce CEF 150 w ograniczonym profilu BeamNG.
Kod 01 pośrednika potwierdza żądanie. Mimo to wystartowały osobne procesy GPU, sieci, magazynu i renderera.
W obu próbach host odmówił startu drugiego renderera przy czterech działających pomocnikach. Czasy w tabeli
liczymy od startu pierwszego renderera w każdym logu runtime’u. Gra ma własny zegar.

| Build | Odmowa drugiego renderera | Wyjście pierwszego renderera | Błąd przeglądarki, wiersz 145 | Ostatni `vk_shown` |
| --- | --- | --- | --- | --- |
| `3477dd0bfe58` | 0,727 s | 12,902 s | 14,552 s | 36 |
| `973f83a5aade` | 2,825 s | 16,770 s | 18,538 s | 35 |

Gra zgłosiła utratę `MainGEUI` po 28,28 s. Renderer ponownie zakończył się kodem `0x80000003`.
Host wrócił przez `wine-exit` z `readers=0 killed=0 left=0 stop_drops=1` oraz `status=0 pending=0`.
Wycofano eksperyment. Po przywróceniu wszystkich dziesięciu plików aplikacji `3477dd0bfe58`, hosta .42
i wygenerowanego pośrednika na USB sprawdzono ich zgodność z kopiami. Żadna próba nie ustaliła miejsca wyjątku renderera.
W kolejnej diagnostyce trzeba rozróżnić brak zmiennej środowiskowej od nierozpoznanego typu procesu przed
użyciem logowania z funkcji zwrotnej renderera. Limit czterech pomocników pozostaje.

## Diagnostyka CEF 150.0.20 i przestrzeń adresowa

Build `16f56deb4ea0` rozpoznaje typ procesu przed wejściem do `cef_execute_process` i rejestruje obserwatora
przed wywołaniem zwrotnym Chromium. Ostatnia próbka na żywo (wpis 1724) pochodzi z chwili po starcie czwartego
pomocnika i odmowie drugiego renderera. Konsola przestała odpowiadać i wymagała restartu. Odzyskany plik kończy się
na wpisie 1628. Żaden zapis nie wskazuje przyczyny awarii konsoli. [Publiczne symbole](https://cef-builds.spotifycdn.com/index.html)
tej wersji mają inny GUID PDB niż biblioteka z USB. Nie można z nich wiarygodnie ustalić miejsca wyjątku.

Każdy proces emituje `pcgl-cef150=rola:etap:hex` najwyżej raz na etap. Role 0–3 oznaczają przeglądarkę, renderer,
innego pomocnika lub brak rozpoznania. Etap 1 wskazuje dostępność filtra stderr hosta. W etapie 2 bity 1, 2, 4 i 8
oznaczają filtr, wywołanie dla renderera, pusty typ i dostępność `has_switch`. Bity 16, 32 i 64 potwierdzają
widoczność przełączników po wywołaniu zwrotnym (`process-per-site`, `renderer-process-limit`, `in-process-gpu`).
Etap 3 potwierdza obserwatora (bit 1) i zakres obrazu CEF (bit 2). Od `417d4fd8a01b` etap 4 podaje liczbę bitów
maksymalnego adresu aplikacji według `GetSystemInfo`. Wpisy nie zawierają argumentów ani ścieżek.

[Chromium 150.0.7871.253](https://raw.githubusercontent.com/chromium/chromium/150.0.7871.253/DEPS) przypina V8
`b1524991`. [Limit w Windows](https://raw.githubusercontent.com/v8/v8/b1524991aafc35dffd7787041401d8d1a7ce23d7/src/base/sys-info.cc) to ostatni adres aplikacji plus jeden.
[Inicjalizacja](https://raw.githubusercontent.com/v8/v8/b1524991aafc35dffd7787041401d8d1a7ce23d7/src/sandbox/sandbox.cc) zaokrągla limit systemowy w górę do potęgi dwójki i bierze
mniejszą wartość z niego i limitu sprzętu. Wynik musi być większy niż [rozmiar piaskownicy x64](https://raw.githubusercontent.com/v8/v8/b1524991aafc35dffd7787041401d8d1a7ce23d7/include/v8-internal.h)
wynoszący 1 TiB. Łatka Wine 1260 przy `PW_PS5_VIRTUAL_LIMIT=1` zgłasza `0xfc00000000` (1008 GiB).
Po zaokrągleniu wychodzi dokładnie 1 TiB, co nie spełnia warunku. Lokalne odtworzenie z funkcją forka potwierdziło
konflikt. Wyjaśnia on błąd startu, ale nie dowodzi dokładnego miejsca wyjątku w tej kompilacji biblioteki.

Dla silnika BeamNG x64 z CEF 150 i pomocnikami launcher pozostawia domyślne 47 bitów Wine.
Zachowuje `PW_PS5_HIGH_RESERVE_SHIFT=1`, jawne wybory gracza, limit czterech pomocników i progi pamięci fizycznej.
Na PS5 renderer zgłosił `1:4:2f` (47 bitów) oraz `1:3:03`. Zakończył się kodem 0 zamiast `0x80000003`.
Wcześniej silnik zgłosił `OnRenderProcessTerminated 4` dla `MainGEUI`. W [tej rewizji CEF](https://raw.githubusercontent.com/chromiumembedded/cef/a832838/include/internal/cef_types.h)
4 oznacza `TS_LAUNCH_FAILED`. Host odmówił startu drugiego renderera przy `running=4 max=4` i 97 plikach.
Późniejszy błąd przeglądarki w wierszu 145 nastąpił podczas zamykania. Po powrocie launcher reagował.

## Menu główne i pozostały problem z pamięcią na PS5

**1.4.8 GPU/RADV `344f287038f6` / .42, 2026-12-19, tylko test lokalny.** Gracz potwierdził widoczne menu
i reakcję na pada. Próba dotyczyła BeamNG.drive 0.41.0.0 build 332972 z USB, z pliku
`Bin64/BeamNG.drive.x64.exe`, z D3D12 i pomocnikami. Nie testowano jazdy.
Wcześniejsze próby wymagały restartu konsoli. Opisaną niżej poprawkę powiadomień USB dodano po tej próbie.

Wcześniej pośrednik rozpoznawał `--type=renderer` w argumentach Windows, ale nie rozpoznawał tego typu w wywołaniu
zwrotnym CEF. Nowy build sprawdza ciągi bajtowe w CEF 150 przed odczytem programu lub typu procesu jako UTF-16.
CEF dopuszcza [różne reprezentacje tekstu](https://raw.githubusercontent.com/chromiumembedded/cef/a832838/include/internal/cef_string.h).
W etapie 5 bit 1 oznacza ciągi bajtowe, bit 2 oznacza typ o długości ośmiu jednostek. Przeglądarka zgłosiła
`0:5:01`, oba renderery `1:5:03`. W tym wariancie pośrednik przekazuje przełączniki usług przeglądarki
jako ciągi bajtowe i zachowuje istniejące listy funkcji. Reguła startu dodatkowo podaje silnikowi
`--in-process-gpu` i `--enable-features=NetworkServiceInProcess2` z zachowaniem wyborów gracza.
Obie zmiany sprawdzono łącznie.

| Zdarzenie w sesji | Wynik |
| --- | --- |
| Start pomocników | Magazyn danych, dwa renderery i metryki. Brak osobnych procesów GPU i sieci. Cztery starty, zero odmów. Proces metryk zakończył się kodem 1. |
| MainGEUI | Lokalna pamięć podręczna interfejsu załadowana po 39,41 s. Gra zgłosiła menu główne po 57,21 s i gotowość UI po 57,34 s. Brak `OnRenderProcessTerminated` przy starcie. |
| Pamięć | Dostępna pamięć elastyczna spadła z 385 MiB do 29 MiB przy ostrzeżeniu, następnie do 0 MiB przy 5774 MiB wolnej pamięci bezpośredniej. Wine zgłosił 48 nieudanych mapowań i błąd pamięci współdzielonej 12. |
| Zamykanie | Po żądaniu wyjścia z nakładki renderer 3 zakończył się [kodem braku pamięci Chromium](https://raw.githubusercontent.com/chromium/chromium/150.0.7871.253/base/allocator/partition_allocator/src/partition_alloc/oom.h) `0xe0000008`. Host wrócił przez `close-timeout`, `readers=0 killed=0 left=0 stop_drops=2`, `status=0 pending=0`. |

Późniejsze błędy alokacji to osobny problem od wcześniejszych awarii startu renderera. Pomiary nie wskazują,
które alokacje odpowiadają za cały spadek. Kolejny pomiar powinien śledzić liczbę i rozmiar aktywnych widoków
pamięci współdzielonej w czasie. Łączna liczba mapowań nie dowodzi wycieku. Przyczyna restartu PS5 pozostaje nieznana.

## Skąd znikała pamięć

Pula elastyczna wyczerpała się po około 126 s. Pomiędzy dwoma odczytami oddalonymi o 22,15 s jedna grupa
anonimowych mapowań zwiększyła się o 44 MiB. Podobny spadek wystąpił w starszej sesji bez rendererów.
Pomiar serwera Wine rozdzielił odczyt katalogu od porównania kolejnych spisów i zapisu powiadomień.

W jednym skanie 16 847 pozycji na USB serwer wykonał 82 022 alokacje i 52 764 zwolnienia. Pozostało
29 258 dodatkowych alokacji, około 2,45 MiB danych i 4 MiB kolejnych mapowań sterty. Skan powtarzał się
co około 2 s. W kolejnej próbie 14 630 niezmienionych pozycji otrzymało inne identyfikatory plików.
Poprzedni kod traktował każdą taką parę jako usunięcie i dodanie. Niewybrane powiadomienia pozostawały w kolejce.

## Poprawki

- **0134 / Wine 1293** wykrywa zmianę identyfikatorów w obrębie spisu USB, gdy dotyczy co najmniej 32 pozycji
  i ponad połowy pozycji o tej samej ścieżce, trybie, rozmiarze i czasie modyfikacji. W takim przebiegu porównuje
  nazwy, typ i metadane. Nie łączy różnych nazw na podstawie niestabilnych numerów. Podmiana pliku o identycznych
  metadanych może wtedy pozostać niezauważona. Limit danych powiadomień wynosi 256 KiB na obserwowany katalog.
  Po przepełnieniu serwer odrzuca całą partię i przez istniejącą obsługę krótkiego bufora prosi o ponowny odczyt katalogu.
- **0135 / Wine 1294** rozkłada kolejne odczyty spisów od 4096 pozycji na USB w profilu `PW_CEF_BUDGET=1`.
  Po maksymalnie 128 krokach lub około 2 ms kod oddaje sterowanie. Wznawia po 10 ms. W danej chwili
  jeden skan może zachować jeden otwarty katalog. Porównanie następuje dopiero po zebraniu całego spisu.
  Zamknięcie obserwacji, zmiana katalogu i błąd przerywają odczyt i zwalniają jego zasoby. Pierwszy spis,
  sortowanie, końcowe porównanie i pojedyncze operacje systemowe nie mają takiego limitu czasu.

## Pomiary na PS5

Próby wykonano na aplikacji 1.4.8 `344f287038f6` z hostem .42 i podmienionym lokalnie modułem
`wineserver.prx` oraz zgodnym manifestem. Pomiary wykonano przed ponownym spakowaniem .42.

| Wariant | Wynik |
| --- | --- |
| Pomiar przed poprawką | Po 49 s pozostało 218 MiB. Wyjście przez nakładkę zakończyło się powrotem do launchera. |
| Wine 1293 | W 56 próbkach od 65. do 343. sekundy pozostało 281–282 MiB. Pusta kolejka przy skanach 1, 16 i 60. Zero błędów mapowania. Gracz zgłosił zatrzymany obraz, brak reakcji na przycisk PS oraz przerwy w muzyce. Po restarcie odczytano log, w którym licznik prezentacji nadal rósł. |
| Wine 1293 i 1294 | Ostatni pomiar zdalny pokazał 289 MiB, zapis po restarcie potwierdził 279–280 MiB do 352 s. Gracz zgłosił brak reakcji pada i obrazu, po zmianie wejścia monitora brak sygnału HDMI. Obie usługi sieciowe przestały odpowiadać. Przyczyna pozostaje otwarta. |

## Weryfikacja

We wcześniejszym teście przed łatką 0136 seria 134 łatek forka nałożyła się w obu kolejnościach budowania. W zestawie 270 testów scalonej .42 pominięto trzy, bez błędów.
Testy odtworzyły 100 porównań 16 847 wpisów z 14 630 zmienionymi identyfikatorami, sprawdziły podmianę pliku,
zmianę nazwy, modyfikację i przepełnienie kolejki oraz odczyt partiami w tymczasowym drzewie z przerwaniem i wznowieniem.
Przerwy w muzyce co dwie sekundy odpowiadały odstępowi między skanami. Nie potwierdzono wspólnej przyczyny.

## Bieżący pakiet lokalny .42

Aplikacja 1.4.8 `924bddb2bc52` wskazuje lokalny runtime .42 z łatką 0139. Względem 0138 zmieniły się
host i dwa pliki Wine, `ntdll.prx` i `ntdll.prx.elf`. Moduł pomocniczy, pozostałe 156 plików
Wine i szablon zachowały sumy. Jeden przebieg kompilacji, bez porównania powtarzalności.

| Plik | Rozmiar (B) | SHA-256 |
| --- | --- | --- |
| `eboot.bin (2e7f13073eae)` | 369775 | `473eb9a9397f6c53fdee69e1d37486b3253dd1ff4aaf5b459dabb6ea4fca7e9a` |
| `pw.bin` | 370767 | `67f896b570069b51efc27993b44fb453a86581533ac469c36ac93f70be313c89` |
| `pw_child.elf` | 206104 | `fb54ce50653ce1b474762994fa9f31b59b9fa2bef90111540d406dd308949289` |
| `ntdll.prx` | 901586 | `ec578616511a7feadca408367b4107fe5b1fd3099dbc4e4c77e390f89599990f` |
| `ntdll.prx.elf` | 1022372 | `6beebe18f7263ff91dda7ba8d152121d47b688c662f210cbbe115120c6487fe0` |
| `wineserver.prx` | 803163 | `cb8d9ae07e371df3b82760c5bb5d3e4e187051e1f25f129ffbe442c0214160cb` |
| `ps5pcgl-runtime.json (in-title)` | 506989 | `002e8f0bcda10df82a9fb79f4e35abb170a1f85c53f1bfd521752e1fc685bfa7` |
| `package.json` | 21304 | `f4ed53c5c56214344390a80691fd5216fade19e2d51f7d845b8cd17176aaf5b9` |
| `ps5pcgl-runtime-0.2.0-ps5pcgl.42.zip (in-title)` | 374587997 | `6cc587922e47e053520768dbcc477141302d18449ee67d26364c25d5ded71c80` |
| `ps5pcgl-runtime-0.2.0-ps5pcgl.42.zip (wydanie)` | 374395056 | `43f1261348090f1fc1ab6b279035baee1dd222733ab69bae787b35786b71c128` |
| `ps5pcgl-template-0.2.0-ps5pcgl.42.zip` | 150526684 | `70bcd6513f5ec3ddae822cf378946dcf88b98e7a5dea8703f4dab521f9d50def` |
| `UPSTREAM-0.2.0-ps5pcgl.42.json` | 323277 | `9100fbddce6699d3a193e2a2e16505f813e3cae072db52484afb1d844dc900d4` |

## Wycofanie do 1.4.7 / .41

Po zamknięciu gry i aplikacji przywróć hosta .41 razem z aplikacją z `dist/known-good/7c8ffc051aea/package/`.
Uzgodnij lokalny zapis wdrożenia z przywróconą wersją. Wersje używają tych samych funkcji, ale aplikacja
wybiera konkretny katalog runtime’u, a host jest wspólny dla obu wersji.

```sh
lock=.toolchain/runtime/package/0.2.0-ps5pcgl.41-in-title/UPSTREAM-0.2.0-ps5pcgl.41.json
/usr/bin/python3 scripts/runtime_deploy.py --host "$PS5_HOST" --in-title --dry-run --lock "$lock"
/usr/bin/python3 scripts/runtime_deploy.py --host "$PS5_HOST" --in-title --lock "$lock"
```
