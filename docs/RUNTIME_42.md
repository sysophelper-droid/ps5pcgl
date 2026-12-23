# Runtime `0.2.0-ps5pcgl.42` — BeamNG.drive na PS5

[English version](en/RUNTIME_42.md)

**Nie uruchamiaj BeamNG.drive. Ryzyko utraty danych na PS5.** Po jeździe z łatką 0137 gracz
wybrał powrót z Freeroam do menu głównego gry. PS5 zawiesiła się. Po restarcie dostępna była
wyłącznie reinstalacja oprogramowania systemu. Gracz przywrócił konsolę i utracił dane.
Nie znamy przyczyny awarii systemu. Z łatką 0142 gracz raz wrócił do menu. Ryzyko utraty danych pozostaje.

**Potwierdzono jazdę na Smallgrid.** 19 grudnia 2026 gracz uruchomił tryb swobodnej jazdy z domyślnym
Gavrilem D-Series i potwierdził sterowanie. Próba dotyczy lokalnej kopii USB 0.41.0.0 (build 332972),
aplikacji 1.4.8 `344f287038f6`, hosta .42 `212e6901ad36` i modułu `wineserver.prx` z łatkami 1293–1294.
Numerów aplikacji ani runtime’u nie zmieniamy przed wydaniem. Kolejne kompilacje rozróżniamy po identyfikatorach.
[Zgłoszenie #8](https://github.com/sysophelper-droid/ps5pcgl/issues/8) pozostaje otwarte z powodu wcześniejszych
zawieszeń i restartów. Późniejszy test potwierdził też zwykły start do menu. First Drive na West Coast USA zakończyło się awarią.

## Bezpośredni Vulkan w BeamNG 0.41.0.0 x64

**Na PS5 z łatką 0142 udało się wrócić z Freeroam do menu.** Później podczas Rally zabrakło pamięci w MainGEUI. Łatkę 0143 sprawdzono lokalnie.

[Wybór renderera](https://documentation.beamng.com/modding/programming/launch_arguments/) odbywa się w silniku.
Przy `-gfx vk` główna ścieżka grafiki prowadzi przez `vulkan-1.dll`, WineVulkan, sterownik okna
Wine i RADV do VideoOut. Pomija tłumaczenie D3D12 przez VKD3D-Proton. Gra nadal działa pod Wine
i korzysta z CEF. Sam wpis `vk_flips` pojawia się też przy D3D12. W logach rozróżniamy
`Vulkan render initialized` oraz `d3d12 render initialized`.

### Powrót do menu i Rally, 20 grudnia 2026

**PS5, łatka 0142.** PCGL 1.4.8 `2e1680469ac6`, host .42 `d683888af4a4`. W profilu SSD z Vulkanem,
sześcioma procesorami, ustawieniami Low i trybem offline gracz potwierdził działanie zegarów
Scintilli GTS, jazdę po Hirochi Raceway, powrót do menu i rozpoczęcie Rally. Mamy 23 812 kolejnych
rekordów. Bufory obrazu zajęły 34 384 KiB pamięci bezpośredniej. Podczas pierwszej jazdy najniższa
próbka wolnej pamięci elastycznej wyniosła 43 MiB. W całej sesji nie było odmów z powodu liczby plików.

| Zdarzenie | Wpisy | Wynik |
| --- | --- | --- |
| Koniec Freeroam | 10119–10172 | Renderer 2 zakończył pracę z kodem 0. Gra wyświetliła menu. |
| Wybór Rally | 10249–10337 | Wolna pamięć elastyczna spadła z 208 do 0 MiB. Guard ostrzegł raz. Cztery próby mapowania po 0x401000 bajtów zwróciły ENOMEM. Sekundę po ostrzeżeniu dostępne było 177 MiB. |
| Ładowanie East Coast USA | 21245–21419 | Dwie odmowy startu renderera z powodu szacowanej liczby mapowań przy 119 i 123 plikach. Błędy GPS i zegarów Scintilli oraz licznika BX. |
| Zamknięcie w trakcie Rally | 23590–23610 | 414 s po ostrzeżeniu proces MainGEUI zgłosił `TS_PROCESS_OOM`. Renderer 3 zakończył się z kodem `0xe0000008`. W próbce 168 ms wcześniej grze pozostawały 303 MiB pamięci elastycznej. |
| Powrót do PCGL | 23810–23812 | `wine-exit`, bez żądania zamknięcia przez Memory Guard. |

Podczas otwierania selektora rozmiar widoków sekcji anonimowych wzrósł z 262 044 do 643 892 KiB
w 1,03 s. Widoki mogą powielać te same strony. To wskazuje na gwałtowny wzrost użycia zasobów UI,
ale nie określa ich właściciela ani liczby fizycznych bajtów. Wcześniejszy wpis
`dmem_refused=1` renderera 3 odnotował pierwszą odmowę już podczas Freeroam, wiele minut
przed awarią. Brak danych, czy ostatnia alokacja trafiła na limit procesu, odmowę systemu czy
ograniczenie wewnętrzne Chromium.

**Łatka 0143, tylko lokalnie.**

- W każdej grze z `PW_CHILDREN=1`, także w BeamNG, host sumuje oszacowania dla gry i jej
  pomocników (liczba wywołań `mmap` minus `munmap`). Od 6144 włącznie (75% z 8192 wpisów
  puli tablic stron) odmawia uruchomienia pomocnika z powodem `pages`. Nieudane wywołania
  i podmiany mapowań mogą zawyżać wynik. Przy pierwszej odmowie w Rally sama gra osiągnęła
  106 322 − 6 = 106 316. Wine 1299 zlicza osobno aktywne widoki w polu 12 `__wine_virtual_stats`.
  Host BeamNG zapisuje `PW_CEF views` tylko do diagnostyki. Raport renderera podaje
  oszacowanie używane przez zabezpieczenie w polu `mappings`. Mała liczba widoków nie znosi odmowy.
- Przeglądarka CEF 150 w profilu BeamNG włącza [tryb małej pamięci](https://raw.githubusercontent.com/chromium/chromium/150.0.7871.253/base/system/sys_info.cc),
  jeśli użytkownik ani gra nie wybrali inaczej. W Chromium 150 obniża to domyślną
  [bazę budżetu pamięci współdzielonej podlegającej odzyskaniu](https://raw.githubusercontent.com/chromium/chromium/150.0.7871.253/components/discardable_memory/service/discardable_shared_memory_manager.cc)
  na Windows z 512 do 64 MiB przed pozostałymi ograniczeniami. Nie jest to twardy limit.
  Rozmiar domyślnego bloku Windows x64 pozostaje 4 MiB. Etap 7 dodaje bity 0x10
  (dodano) i 0x20 (obecny), a flaga 0x10 przy starcie renderera potwierdza przekazanie opcji.
- Domyślny limit pamięci bezpośredniej pojedynczego renderera BeamNG wynosi 1536 MiB
  zamiast 1024 MiB. Po wczesnej odmowie przydziału próbnie dodano 512 MiB. Jeśli przyczyną
  był poprzedni limit, może to opóźnić sięgnięcie po pamięć elastyczną. Renderer pobiera
  pamięć bezpośrednią z puli gry na żądanie. Wyższy limit nie uzupełni wyczerpanej pamięci
  elastycznej ani nie zapobiegnie odmowie systemu. Jawny limit profilu ma pierwszeństwo.
  Limity innych pomocników, rezerwa i progi Memory Guarda pozostają bez zmian.
  Nieblokująca próbka `PW_CEF renderer` podaje zużycie w KiB i osobne flagi
  `limit_refused` oraz `system_refused` od początku pracy procesu.

Na komputerze sprawdzono 100 000 cykli dzielenia i łączenia widoków, odmowy i zastępowanie mapowań,
próg 6144, wycofanie nieudanego przydziału i ustawienia CEF. Na konsoli trzeba jeszcze sprawdzić
szczyt zużycia przy wyborze Rally, możliwość ponownego uruchomienia renderera i przebieg całego rajdu.

### Hirochi Raceway i zegary Scintilli na SSD, 20 grudnia 2026

**PS5, łatka 0141.** PCGL 1.4.8 `b0a0a52f5f93`, host .42 `9b842e9d2db7`, Vulkan,
sześć procesorów, Low, funkcje online wyłączone. Zachowano wszystkie 10 174 wpisy.
Silnik potwierdził Vulkan po 2,78 s. Pierwsza prezentacja na rodzinie 0 miała
`graphics=1 status=0`. Gracz potwierdził obraz, ciągły dźwięk i możliwość jazdy.
W sekundach 50–70 licznik audio rósł o 188–192 na próbkę. Wine dzieliło spisy 16 848
pozycji na 317–550 tur w pierwszych trzech odczytach. Ekran ładowania zniknął po
295,2 s, po przerwach w prezentacji trwających m.in. 94,2 i 63,8 s.

| Zdarzenie | Pamięć elastyczna | Pliki w próbce |
| --- | ---: | ---: |
| Początek, wpis 993 | 307 MiB | 101 |
| Menu, wpis 1858 | 224 MiB | 196 |
| Lista pojazdów, wpis 2047 | 94 MiB | 409 |
| Konfiguracja auta, wpis 2127 | 55 MiB | 495 |
| Ładowanie toru, wpis 8881 | 0 MiB | 292 |
| Jazda, wpis 10054 | 0 MiB | 248 |

Po utrzymującym się niedoborze Memory Guard zażądał zamknięcia gry (10055–10057).
Po pięciu sekundach host zakończył sesję przez `close-timeout`. Wpis o zatrzymaniu
MainGEUI nastąpił po żądaniu zamknięcia. Przy ostatnim pomiarze strażnika pozostawało
3582 MiB dostępnej pamięci bezpośredniej. Brakujące w rankingu mapowania (499 i 284
w dwóch pomiarach) oraz sumaryczne liczniki widoków nie pozwalają przypisać całego
zużycia do CEF. Sam przyrost liczników nie dowodzi wycieku.

**Zmiany lokalne w łatce 0142.**

- Dwie prywatne klatki GDI 1920×1200×4 i bufor roboczy VideoOut odpowiadają
  widocznym w obu próbkach mapowaniom 18 000 i 16 384 KiB. W profilu BeamNG host
  przenosi te 34 384 KiB do pamięci bezpośredniej na czas działania procesu. Oczekiwany
  wpis to `PW_CEF frames_direct_kib=34384 status=0`. Przy odmowie pozostają zwykłe
  mapowania. Po pierwszej klatce zwalniane są również piksele animacji ładowania.
- Wpisy 9091, 9126 i 9148 podają 225, 235 i 233 pliki przy próbie uruchomienia
  kolejnego renderera. Dla czwartego procesu pomocniczego próg wynosi
  250 − 50 − 4×8 = 168. Pojawił się błąd `VehicleTex-@scintilla_gauges_screen`.
  Nawet poniżej progu może zadziałać limit szacowanej liczby mapowań.
- Wine 1298 przestaje przechowywać dodatkową kopię deskryptora w pamięci podręcznej
  i referencję w każdym widoku anonimowej sekcji SHM typu SEC_COMMIT. Dotyczy tylko
  nienazwanych sekcji klientów w profilu BeamNG. Uchwyty sekcji nadal pozwalają
  tworzyć kolejne widoki, a istniejące mapowania zachowują wspólne dane. Pozostawiono
  obsługę plików, sekcji nazwanych, rezerwacji i sekcji własnych serwera. Host usuwa
  odziedziczoną zmienną `PS5PCGL_BEAMNG_SECTIONS` i ustawia ją tylko dla `BeamNG.drive.x64.exe`
  z włączonymi pomocnikami i budżetem CEF. Profil nie może jej ustawić w sekcji `[debug]`.
  Wine wymaga tej zmiennej do optymalizacji. Wpis `wine-ps5: anonymous` mierzy aktywne sekcje
  i widoki. Gdy po usunięciu widoku liczba widoków lub bajtów spadłaby poniżej zera,
  Wine ustawia taki licznik na zero i zwiększa `underflows` bez przerywania gry.
  Rozmiary widoków mogą obejmować
  te same bajty kilka razy. Dodatkowy licznik `flexible_unranked_kib` podaje sumę
  pominiętą przez tablicę rankingu.
- W wykrytym wariancie CEF 150 z ciągami bajtowymi pośrednik prosi o
  [ponowne użycie istniejących rendererów](https://raw.githubusercontent.com/chromium/chromium/150.0.7871.253/content/browser/renderer_host/render_process_host_impl.cc)
  od dwóch procesów i ustawia [budżet kafelków kompozytora](https://raw.githubusercontent.com/chromium/chromium/150.0.7871.253/third_party/blink/renderer/platform/widget/compositing/layer_tree_settings.cc)
  na 32 MiB. Zachowuje jawne ustawienia i izolację witryn. Budżet dotyczy interfejsu
  Chromium. Nie ogranicza pamięci Vulkana gry. Etap 7 (0x01 i 0x02 dodano,
  0x04 i 0x08 stwierdzono obecność) nie potwierdza jeszcze wykorzystania rendererów.
  Wymóg osobnego procesu może mieć pierwszeństwo.

Testy na Macu obejmowały odmowę alokacji, odwzorowania i zwrotu pamięci, 128 cykli
otwarcia i zamknięcia sekcji oraz zapis poprzez drugi proces po zamknięciu deskryptorów.
Próba porównawcza 80 żywych widoków po zamknięciu uchwytów pozostawiła 80 deskryptorów
przed zmianą i zero po niej. Późniejszą próbę na PS5 opisano w sekcji o Rally. Memory Guard i jego progi pozostały bez zmian.

### Czarny ekran i przerywanie muzyki na wewnętrznym SSD, 20 grudnia 2026

Próba z łatką 0140, PCGL 1.4.8 `5d5cbd537ed9`, host `61e9655edddd`, sześć procesorów,
Low i `-gfx vk`. Silnik potwierdził `Vulkan render initialized` po 3,23 s na RADV 26.2.0.
Dwukrotnie utworzył trzy obrazy B8G8R8A8Unorm 1280×720. Po 45,51 s interfejs zakończył
przejście na ekran wyboru funkcji online. Gracz widział czarny ekran i słyszał przerywaną
muzykę. Przycisk PS działał. Po zamknięciu PCGL gracz wybrał tryb offline, który zapisano
w profilu tej kopii. W ostatniej próbce licznik prezentacji wynosił 8698, dostępna pamięć
elastyczna 242 MiB, a liczniki błędów zwalniania, przywracania dostępu i rezerwacji wynosiły
zero. Wzrost licznika prezentacji nie potwierdza widoczności pikseli gry.

**Obraz, Wine 1297.** VideoOut skaluje 1280×720 do 1920×1080. Funkcja
`videoout_surface_get_support` i test `queue_supports_blit` w Mesa dopuszczały
kolejkę obliczeniową. W `videoout_finish_create_scaled` tylko kolejka graficzna
otrzymuje polecenie skopiowania przeskalowanego obrazu. Na pozostałych kolejkach
można więc zgłosić prezentację bez nowej zawartości bufora wyświetlacza.

W profilu BeamNG z procesami pomocniczymi i ostatnim wyborem `-gfx vk` host ustawia
`PW_BEAMNG_VK=1`. Wine ogranicza odpowiedzi na oba zapytania o obsługę prezentacji
(Win32 i powierzchni Vulkan) do kolejek graficznych. Pozostawia kolejki obliczeniowe do
obliczeń. W lokalnym teście warunków z kodu Mesa i Wine przed zmianą jedna z dwóch
dopuszczonych rodzin pomijała kopiowanie obrazu. Po zmianie dopuszczona rodzina wykonała
kopiowanie w modelu. Log poprzedniej wersji nie podaje rodziny użytej przez grę.
Nowy wpis `wine-ps5: BeamNG present family=… graphics=… status=…` rejestruje pierwszą
prezentację każdej rodziny. Nie wiadomo jeszcze, czy ten błąd spowodował czarny ekran.

**Dźwięk, Wine 1296.** Między 50. a 70. sekundą w logu z SSD przyrosty liczników
prezentacji i dźwięku spadały co drugą sekundę. W 10 wolniejszych próbkach średnie
przyrosty wynosiły odpowiednio 45,3 i 142,6, a w pozostałych 60,1 i 187,7.
Dotychczas tylko na USB duży powtarzany odczyt katalogów oddawał sterowanie
serwerowi Wine. Długi odczyt może powtarzać się co dwie sekundy.

W profilu `PW_CEF_BUDGET=1` po pierwszym pełnym spisie od 4096 wpisów serwer także na
SSD przerywa kolejne odczyty po 128 krokach lub około 2 ms i wznawia po 10 ms.
Reguła niestabilnych identyfikatorów pozostała ograniczona do USB. Pięć kolejnych
odczytów drzewa 16 847 wpisów na Macu zajmowało po jednej turze (maks. 43,55 ms)
przed zmianą i po 266 tur (maks. 2,57 ms) po niej. Pomiar obejmował sortowanie
i porównanie. Pierwszy spis, końcowe porównanie i pojedyncze operacje systemowe
nadal nie mają ścisłego limitu. Log `wine-ps5: watch usb=0` podaje czas pracy,
najdłuższej partii i zakończenia w mikrosekundach. W poprzednim logu nie ma czasów
skanowania SSD. Płynność dźwięku na PS5 wymaga weryfikacji.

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

### Porównanie z .42 do łatki 0140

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

## Odmowa zwolnienia pamięci i pętla zapisu w Wine 1295 (łatka 0140)

**Wynik testu lokalnego.** Na PS5 jedna strona pamięci hosta o rozmiarze 16 KiB mieści
cztery strony Windows po 4 KiB. Jeżeli gra śledzi zapis przez mechanizm Write Watch,
a sąsiednia strona jest tylko do odczytu, zdjęcie znacznika śledzenia nadal może pozostawić
zakaz zapisu na całej stronie hosta. Wine zgłaszało sukces i ponawiało tę samą instrukcję.

Test uruchamia funkcje Wine sprzed zmiany i po niej na symulowanym hoście. W wersji
sprzed poprawki zatrzymaliśmy test po 10 000 ponowień bez możliwości zapisu. Po poprawce
Wine otworzyło stronę na jedną instrukcję już za pierwszym razem. Wine usuwa znacznik
`VPROT_WRITEWATCH` dopiero po udanej zmianie praw dostępu. Przy odmowie pozostawia
znacznik i zgłasza naruszenie dostępu bez ponawiania instrukcji. Nieudana podmiana
mapowania unieważnia zapamiętane prawa dostępu. Jeśli zwolnienie pełnych stron się nie
powiedzie, Wine zwraca błąd i usuwa `VPROT_COMMITTED` oraz zapamiętane prawa dostępu
dla wyrównanego wnętrza zakresu, które mogło utracić mapowanie. Kolejne `MEM_COMMIT`
musi je przywrócić. Niepełne strony na brzegach zachowują znaczniki zatwierdzenia.
Nie da się odzyskać usuniętych danych. Zmiany dotyczą wszystkich gier w tym Wine na PS5.

W profilu BeamNG host raportuje zmiany liczników `PW_CEF fixed_failed` (nieudane mapowania
pod konkretnym adresem), `decommit_failed` (odmowy przy zwalnianiu pełnych stron) i
`repair_failed` (odmowy przy ponawianiu zapisu lub dostępu do strony współdzielonej).
Liczniki mogą opisywać tę samą operację. Nieudana próba mapowania może też poprzedzać
udany odczyt pliku inną metodą.

W ostatnich czterech próbkach z jazdy Bolide licznik błędów stron pozostawał na poziomie
115. Żaden z 48 wpisów `fault_top` tej sesji nie pokazuje ustawionego bitu Write Watch.
To zestawienie obejmuje tylko najczęstsze zdarzenia. Zapis kończy się przed wyjściem
z Freeroam. Nie ma dowodu, że ta pętla wystąpiła na konsoli lub że poprawka zapobiega
zawieszeniu systemu.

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
  obecne w ewidencji. We wszystkich grach `__wine_ps5_munmap` przekazuje teraz cały zakres
  przecinający region pamięci bezpośredniej do jednego wywołania jądra pod blokadą alokatora.
  Obejmuje ono też strony hosta pomiędzy regionami. Przy odmowie w ostatnim regionie pierwszy
  pozostaje nienaruszony do ponownej próby. Dopiero po sukcesie Wine zwalnia pamięć, usuwa
  objęte regiony i aktualizuje referencje do sekcji. Zwykła dekomitacja zachowuje rezerwację.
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
  Na USB i SSD (Wine 1296) serwer sortuje ścieżki i usuwa duplikaty przed porównaniem.
  Równoczesne zmiany nadal mogą spowodować pominięcia. Tak jak przy pełnym odczycie serwer
  pomija wpisy z błędem `lstat` oraz niedostępne katalogi i kończy spis na `POLL_MAX_ITEMS`
  (200 000). Brak deskryptorów lub pamięci przy `opendir`, błąd odczytu lub alokacji, zmiana
  katalogu bazowego albo zamknięcie obserwacji powodują odrzucenie bieżącego spisu. Pierwszy spis,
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

Poniższe sumy dotyczą pakietu **sprzed poprawek po przeglądzie kodu**. Zmienione łatki
sprawdzono tylko na komputerze. Pakiet i przypięta wersja runtime’u pozostają bez zmian.

Aplikacja 1.4.8 `cbb548f9804f` wskazuje lokalny runtime .42 z łatką 0143. Względem 0142 zmieniły się
host, pośrednik CEF, moduł pomocniczy oraz pliki `ntdll.prx` i `ntdll.prx.elf`.
Pozostałe 156 plików Wine i szablon zachowały sumy. Jeden przebieg kompilacji, bez porównania powtarzalności.

| Plik | Rozmiar (B) | SHA-256 |
| --- | --- | --- |
| `eboot.bin (927e7d5dcc8e)` | 371439 | `d723b84b743c81a1d341bd0c8d2ce2c9575d8ad8a8350c37bbea22fe439ae824` |
| `pw.bin` | 372511 | `11d336f865af767354932a490eb514ae988f72fbaf741771147e38b340919c8b` |
| `pw_child.elf` | 206208 | `e8502b204fc1d830a7337e8dda7cb5f9a684d79342cf0db468bfe4ab505d75ed` |
| `ntdll.prx` | 902882 | `098e09fa3945eaf22528f7f020650550ffe81c113dc13a4b0c005ebb2abe3705` |
| `ntdll.prx.elf` | 1022404 | `cfa5e171d1001ef836228c683a0e482ea0cf0f602e52ad205fce93a4199d50e6` |
| `win32u.prx` | 2461586 | `6d133a74f77dbe0d853ec49d8aea2a299f148a5bc4ebdd0a9ac50ceb5d21c02a` |
| `wineserver.prx` | 804331 | `28f366344c8bb2f1cf2d6132869fa2b3f165633534ab483d8595e4230e4eb77d` |
| `ps5pcgl-runtime.json (in-title)` | 508429 | `f2981f9e8523fdab9b32a9139468bae316f1172aca6f73c381624adff076f4ff` |
| `package.json` | 21304 | `1843b3bc73976fd54757a07170568ac3fb1d6d642996f64c6e7115795649629a` |
| `ps5pcgl-runtime-0.2.0-ps5pcgl.42.zip (in-title)` | 374618416 | `abf5ad62abdef966a7bef23e47aa0f782c985ea6f1069f1d20aea059981072ad` |
| `ps5pcgl-runtime-0.2.0-ps5pcgl.42.zip (wydanie)` | 374424604 | `a58ebf73af0efc23c91b066d240ac447748cc76c8b63ba433d6351f28e005b64` |
| `ps5pcgl-template-0.2.0-ps5pcgl.42.zip` | 150526684 | `70bcd6513f5ec3ddae822cf378946dcf88b98e7a5dea8703f4dab521f9d50def` |
| `UPSTREAM-0.2.0-ps5pcgl.42.json` | 325708 | `ab1fc47330ee54acddecd7735e8d3889b92e215e5785f53a3955868353c92141` |

## Wycofanie do 1.4.7 / .41

Po zamknięciu gry i aplikacji przywróć hosta .41 razem z aplikacją z `dist/known-good/7c8ffc051aea/package/`.
Uzgodnij lokalny zapis wdrożenia z przywróconą wersją. Wersje używają tych samych funkcji, ale aplikacja
wybiera konkretny katalog runtime’u, a host jest wspólny dla obu wersji.

```sh
lock=.toolchain/runtime/package/0.2.0-ps5pcgl.41-in-title/UPSTREAM-0.2.0-ps5pcgl.41.json
/usr/bin/python3 scripts/runtime_deploy.py --host "$PS5_HOST" --in-title --dry-run --lock "$lock"
/usr/bin/python3 scripts/runtime_deploy.py --host "$PS5_HOST" --in-title --lock "$lock"
```
