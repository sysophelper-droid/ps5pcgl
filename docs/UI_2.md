# UI 2.0 (WP-J1: zadania 61-integracja, 62, 63, 64; WP-J2: pozostałe ekrany)

[English version](en/UI_2.md)

Status 2026-10-25: **zbudowane i przetestowane na Macu; na PS5 nic jeszcze nie uruchamiano.**
Pakiet WP-J1 dostarcza szkielet UI 2.0 na liście rysowania (WP-H) z wyborem backendu (CPU / Vulkan z WP-I),
nową mapę przycisków DualSense, ekrany Start, Biblioteka (siatka), Szczegóły gry, okno instalacji,
menu □, menu Options, potwierdzenie i kolejkę pobierania, pasek podpowiedzi z ikonami pada oraz most
danych (`ui_bridge`) do NetworkClient, menedżera pobierania (WP-D), profili gier, nośników i instalacji.
WP-J2 przeniósł na listę rysowania wszystkie pozostałe ekrany (Konto Steam z QR, Wylogowanie, Połączenie,
Diagnostyka sieci/zapisu, Ustawienia z nowymi opcjami, Pomoc z legendą przycisków, Zakończenie, klawiatura
wyszukiwania) i dodał: edytor profilu sterowania z ekranowym wyborem klawisza, okno decyzji Steam Cloud
oraz ekran uruchamiania gry z wynikiem sesji (§3a, §4a, §5a). W trybie UI 2.0 `renderer.c` nie rysuje
już żadnego ekranu — zostaje wyłącznie dla trybu dawnego (awaryjnego).
Weryfikacja i próby na konsoli: UI_2_VERIFICATION.md.

## 1. Architektura

```
pad_poll ──► nav_update ──► app_shell_update_ui ──► AppActions (sieć, intencje, skok, fokus)
   │             ▲                 ▲                        │
input.raw     nav_grid/            │                        ▼
              nav_list/        UiModel ◄── ui_bridge_sync ◄── NetworkClient, DownloadManager,
              nav_carousel         │                          storage, install_scan, profile, ulubione
                                   ▼
                     ui_screen_draw (DrawList) ──► ui_render: CPU raster (dl_damage) + VideoOut
                                                             albo Vulkan (draw_vk) w buildzie --gpu
```

| Plik | Rola |
| --- | --- |
| `src/navigation.{c,h}` | Maszyna stanów: dwa modele sterowania (`ui2` = 0 dawny, 1 UI 2.0), historia, fokus, powtarzanie, L2/R2 z powtarzaniem |
| `src/input_ps5.{c,h}` | DualSense przez `scePad`: pełna mapa bitów, histereza L2/R2 analogowych, `input.raw` |
| `src/app_shell.{c,h}` | Kontroler (czysty, bez IO): reguły konta/QR/wyszukiwania (wspólne) + UI 2.0: menu gry, okno instalacji, potwierdzenia, intencje |
| `src/ui_model.h` | Dane rysowane przez ekrany (POD): okno biblioteki, karuzela, pobierania, nośniki, szczegóły gry, komunikaty |
| `src/ui_bridge.{c,h}` | Wypełnia `UiModel` (wątek UI, bez blokowania) + wątek „ui-io” (ulubione, nośniki, skan instalacji, profile); okładki w slotach tekstur |
| `src/ui_bridge_net.c` | Operacje konsoli: NetworkClient, DownloadManager, `storage_targets`, `install_scan`, `game_profile`, `private_store`, potok uruchamiania i kafelki (`game_launch.c`) |
| `src/ui_widgets.{c,h}` | Elementy na liście rysowania: tekst (także niezaufany), panele, przyciski, postęp, spinner, okładka, toast, pasek podpowiedzi, animacje czasowe |
| `src/ui_screens.{c,h}` | Ekrany UI 2.0 (WP-J1), geometria siatki, okno żądania mostu, lista okładek, teksty startu/uruchamiania |
| `src/ui_screens_system.c`, `src/ui_screens_internal.h` | Ekrany WP-J2: Konto Steam, Wylogowanie, Zakończenie, Połączenie, Diagnostyka sieci/zapisu, Ustawienia, Pomoc, klawiatura, Profil sterowania, Wybór klawisza, Steam Cloud, Uruchamianie |
| `src/ui_render.{c,h}` | Atlas fontu + 2 listy, raster CPU z prostokątem zmian, wybór i obsługa Vulkan, `ui.renderer` |
| `src/video_ps5.c` | Pętla: wejście → nawigacja → kontroler → usługi → rysowanie; VideoOut tylko gdy nie prezentuje Vulkan |

**Tryb dawny jako awaryjny.** `nav_init` i `app_shell_update` zachowują dokładnie dawne zachowanie (2×3 kafelki,
lista 8 wierszy, tylko ✕/○). `video_ps5.c` włącza UI 2.0 (`nav_set_ui2`) dopiero gdy powstaną atlas, listy
rysowania i most; przy braku pamięci aplikacja działa na dawnych ekranach (`ui.renderer` 4). Dzięki temu
istniejące testy (`test_app_shell` 0–46, `test_qr`, `test_renderer`) sprawdzają dawną ścieżkę bez zmian.

## 2. Mapa przycisków (zadanie 62)

| Przycisk | Bit `scePad` | `NAV_*` | Status na 13.60 | Akcja UI 2.0 |
| --- | --- | --- | --- | --- |
| Krzyżak ↑ ↓ ← → | 0x10 0x40 0x80 0x20 | UP/DOWN/LEFT/RIGHT | potwierdzone (zad. 20) | ruch fokusu (także lewa gałka) |
| ✕ | 0x4000 | ACCEPT | potwierdzone | wybór / potwierdzenie |
| ○ | 0x2000 | BACK | potwierdzone | powrót; na Start: Zakończenie |
| △ | 0x1000 | TRIANGLE | **do potwierdzenia** | Biblioteka: szukaj; okno instalacji: odśwież nośniki; Pobieranie: anuluj |
| □ | 0x8000 | SQUARE | **do potwierdzenia** | menu kontekstowe (sortuj, pokaż, ulubione, instaluj, zarządzaj); Pobieranie: wstrzymaj/wznów |
| L1 / R1 | 0x400 / 0x800 | L1 / R1 | **do potwierdzenia** | poprzednia / następna zakładka (Wszystkie, Zainstalowane, Ulubione, platformy, DLC i inne — ta ostatnia tylko z „Pokaż zakładkę DLC i inne” w Ustawieniach, od 2026-10-30), z zawijaniem i pomijaniem ukrytych |
| L2 / R2 | 0x100 / 0x200 + analog ≥160 | L2 / R2 | **do potwierdzenia** | poprzednia / następna litera (sortowanie po nazwie) albo ±2 rzędy; trzymanie powtarza (450 ms, potem co 130 ms) |
| L3 | 0x2 | L3 | **do potwierdzenia** | (wolny) |
| R3 | 0x4 | R3 | **do potwierdzenia** | ulubione: przełącz (siatka, karuzela, szczegóły) |
| Options | 0x8 | OPTIONS | **do potwierdzenia** | menu główne (Biblioteka, Pobieranie, Konto Steam, Połączenie, Ustawienia, Pomoc, Zakończ); drugie naciśnięcie zamyka |
| Create | 0x1 | CREATE | **do potwierdzenia** | (wolny) |
| Panel dotykowy | 0x100000 | TOUCHPAD | **do potwierdzenia** | (wolny) |

Bity „do potwierdzenia” pochodzą z OpenOrbis `Pad.h`. L2/R2 liczą się też z wartości analogowych
(histereza: wciśnięcie ≥ 160, puszczenie ≤ 96), na wypadek innych bitów cyfrowych w tym firmware.
Obie strony naraz (L2+R2) nie robią nic. Po (ponownym) podłączeniu pada przyciski trzymane podczas
łączenia są ignorowane aż do puszczenia (jak dotąd). Options nie działa na klawiaturze wyszukiwania,
w potwierdzeniach, menu □ i oknie instalacji.

**`input.raw`** (bez danych użytkownika — tylko maski bitów; `result` = kod, `error` = wartość):

| `result` | Znaczenie | `error` |
| --- | --- | --- |
| 1 | maska surowych bitów się zmieniła (pierwsze 256 zmian w uruchomieniu) | maska (bity 0–30) |
| 2 | urosła suma wszystkich zobaczonych bitów | suma |
| 3 | zobaczono bity spoza mapy | suma takich bitów |
| 4 | zobaczono wejście analogowe | bit 1 L2, 2 R2, 4 prawa gałka |
| 5 | osiągnięto limit zdarzeń 1 | liczba zmian |

## 3. Ekrany (zadanie 63) i pasek podpowiedzi (zadanie 61)

Wszystkie teksty są po polsku. Pasek podpowiedzi (y = 978) pokazuje **wyłącznie ikony pada** z `ui_icons`
i krótki tekst akcji (bez słów „kółko”, „X”); po lewej identyfikator buildu. Nazwy gier są niezaufane:
zawsze `dl_text_fit`/`ui_text_wrap` (nieobsługiwane znaki → „?”, skrót „…”), nigdy w diagnostyce.

1. **Start** (`NAV_MENU`): górny pasek (PS5STEAM, stan pobierania z pierścieniem postępu, stan konta,
   „Podłącz kontroler” gdy brak pada), karuzela 300×450 (okładki w pełnej jakości 300×450, do tego czasu miniatury) („Ostatnio grane” wg `last_played` z profili,
   inaczej „Zainstalowane”, „Ulubione”, „Z Twojej biblioteki”), nazwa i stan gry z fokusem, kafelki
   Biblioteka (liczba gier), Pobieranie (liczba zadań), Konto Steam (stan), Ustawienia. Fokus karuzeli:
   `NAV_CAROUSEL_FOCUS + i` (16..31), kafelki 0..3; ↑ z kafelków wraca na ostatnią kartę karuzeli.
   Puste stany: „Zaloguj się do Steam”, „Wczytywanie biblioteki…” (spinner), błąd, brak gier.
   Zapisany kafelek startowy (0–4 dawnej numeracji) mapuje się: Biblioteka→Biblioteka, Konto→Konto,
   Ustawienia→Ustawienia, Pomoc/Połączenie→Biblioteka.
2. **Biblioteka** (`NAV_LICENSES`): zakładki L1/R1 z ikonami, licznik i sortowanie, chip wyszukiwania,
   siatka 6 kolumn okładek 228×342 (nazwa pod okładką, odznaka stanu: Zainstalowano / % / Wstrzymano /
   W kolejce / Aktualizacja / Uszkodzona / Usuwanie, pasek postępu, gwiazdka ulubionych), fokus z
   powiększeniem 1,06 i poświatą, pasek przewijania, nakładka litery/pozycji po L2/R2 (700 ms).
   **Wirtualizacja**: rysowane są tylko rzędy przecinające obszar (2–3), most dostaje okno widocznych
   rzędów + następny (≤ 24 pozycje, limit 64), okładki: fokus → widoczne → następny rząd.
   **Płynne przewijanie**: cel = rząd z fokusem na górze (ograniczony do końca listy), animacja 180 ms
   ease-out zależna od czasu; skok > 3 rzędów jest natychmiastowy (bez pobierania pośrednich okien).
   20 000 pozycji kosztuje tyle samo co 60 (test `virtual`).
3. **Szczegóły gry** (`NAV_GAME`): okładka 420×630 (w pełnej jakości `library_600x900_2x` dekodowana do 420×630, do tego
   czasu miniatura; tło hero `library_hero` u góry ekranu — §5, [GAME_COVERS.md](GAME_COVERS.md)), nazwa (do 2 wierszy), czas gry, typ, pliki (stan +
   nośnik), rozmiar instalacji (z menedżera pobierania: `download_query_size`) lub na dysku, zgodność,
   DRM i tryb sterowania (profil gry), Steam Cloud, ostatnio grane, data danych biblioteki; lista akcji
   zależna od stanu: Graj / Aktualizuj / Zarządzaj… (zainstalowana), Wstrzymaj / Wznów / Anuluj
   pobieranie, Sprawdź pliki / Odinstaluj… (uszkodzona), Zainstaluj… (DLC: wyłączone, „z grą
   podstawową”), Ulubione, Profil gry, Steam Cloud, Utwórz kafelek. „Sterowanie” w danych pokazuje tryb z dopiskiem
   „(automatycznie)”, gdy gracz go nie wybrał (domyślny pad wybierany per gra). Akcje bez usługi są
   widoczne z dopiskiem „niedostępne” i pokazują komunikat zamiast udawać działanie.
4. **Okno instalacji / przenoszenia** (`NAV_INSTALL`): wymagane miejsce (+64 MB zapasu) albo
   „Sprawdzanie rozmiaru…”, lista nośników (bez pustych gniazd USB) z wolnym/całym miejscem, paskiem
   zajętości, stanem (Gotowy / Za mało miejsca / Tylko do odczytu / FAT32 — użyj exFAT / Brak uprawnień
   zapisu …) i oznaczeniem domyślnego. ✕ instaluje/przenosi, △ odświeża nośniki, ○ anuluje. Most
   ponownie sprawdza miejsce i gotowość nośnika przed wysłaniem intencji.
5. **Menu □** (`NAV_CONTEXT`, panel z prawej): dla gry z siatki/karuzeli: Szczegóły, Zainstaluj/Graj/
   Wstrzymaj…, Ulubione, Sortowanie (Nazwa A–Z → Z–A → Czas malejąco → rosnąco; menu zostaje otwarte),
   Pokaż (zakładka), Szukaj…, Wyczyść wyszukiwanie, Synchronizuj biblioteki… (od 2026-10-30, dawniej „Odśwież bibliotekę”:
   synchronizuje konta i otwiera „Konta” ze stanem każdego, [STEAM_LIBRARY_SYNC.md](STEAM_LIBRARY_SYNC.md)). Ze Szczegółów („Zarządzaj”):
   Sprawdź pliki, Aktualizuj, Przenieś… (wymaga drugiego nośnika), Odinstaluj….
6. **Menu główne** (`NAV_MAIN_MENU`, Options, panel z lewej) z wartościami (stan konta, liczba zadań).
7. **Potwierdzenie** (`NAV_CONFIRM`): odinstalowanie / anulowanie pobierania; fokus zawsze na „Nie”.
8. **Pobieranie** (`NAV_DOWNLOADS`): kolejka z menedżera (niedokończone, potem nieudane): nazwa,
   operacja · faza/stan, błąd z poradą (stałe teksty `download_*_text`), pobrane z całości, prędkość,
   pozostały czas, ponowna próba za N s, pasek postępu. □ wstrzymaj/wznów, △ anuluj (potwierdzenie),
   ✕ szczegóły gry.

Nakładki (menu, okno, potwierdzenie) rysują pod sobą przyciemniony widok-rodzic (także zakładki i
siatkę z zachowanym fokusem); nad dawnym ekranem — samo tło. Komunikaty (`UiModel.notice`, 3 s) są
toastem nad paskiem podpowiedzi.

## 4. Kontroler (`app_shell`, zadanie 64)

`app_shell_update_ui(shell, nav, before, network, model)` — model wymagany gdy `nav->ui2`. Zwraca
`AppActions`: dawne pola (tryb sieci, zapytanie, sortowanie, wylogowanie…) oraz `intents[4]`
(`UiIntent`: TAB, FAVORITE, INSTALL, PLAY, VERIFY, UPDATE, MOVE, UNINSTALL, TILE, CLOUD, PAUSE, RESUME,
CANCEL, REFRESH_TARGETS, PROFILE), `jump` (±1), `notice` (odmowa bez usługi), `focus_first` (nowe
zapytanie). Pętla wykonuje intencje przez `ui_bridge_intent`, skok przez `ui_bridge_jump`.

Zasady:
- przyciski inne niż ✕/○/Options działają tylko na widoku, na którym je wciśnięto;
- lista wierszy `NAV_GAME`/`NAV_CONTEXT` jest budowana co klatkę z modelu (`app_shell_list_count`
  zasila `nav_list` przed `nav_update`); okno instalacji, menu i potwierdzenie zaczynają od 1. pozycji;
- fokus siatki śledzi grę (`grid_appid`); po zmianie zakładki/sortowania gra jest szukana ponownie
  przez `ui_bridge_find` przez 30 klatek; dla zakładek katalogu pozycję daje `network_catalog_sort`
  (strona × 8 + wiersz); nowe zapytanie ustawia fokus na pierwszą pozycję;
- utrata sesji zamyka szczegóły, menu gry, okno i potwierdzenia i prowadzi do Konta Steam;
- Start w UI 2.0 raz na logowanie prosi o bibliotekę (karuzela i kafelki jej potrzebują), nigdy w trakcie
  pracy klienta ani wylogowania; wyjście z Biblioteki **nie** anuluje odświeżania (w trybie dawnym nadal tak).

Nawigacja: `nav_grid(count ≤ 20 000, kolumny 1–16)` — bez zawijania, ↓ z krótszego ostatniego rzędu
prowadzi do ostatniej pozycji; listy zawijają; `nav_focus_view` ustawia fokus widoku pod nakładką;
`list_owner` pilnuje, by liczba wierszy jednej listy nie obcinała fokusu innej. Diagnostyka
`navigation.focus` ogranicza fokus do 4095 (walidator: widok < 64 od 1.4.3, fokus ≤ 4095), klawiatura → 0.

## 5. Most danych (`ui_bridge`)

`ui_bridge_sync(bridge, network, request, now)` raz na klatkę (wątek UI, bez IO) i `UiViewRequest`
(okno biblioteki, gra na ekranie, czy okno instalacji jest otwarte). Usługi przez `UiBridgeOps`
(testowalne z atrapami). Wątek „ui-io” (stos 512 KiB od WP-J2 — sprawdzanie runtime i profile gier):
zapis/odczyt ulubionych i ustawień UI, profil sterowania, kontrole przed startem, wynik sesji, odświeżenie nośników
(start i co 5 s przy otwartym oknie instalacji), profile gier (zainstalowane + gra na ekranie), jednorazowe porządki
startowe (fala 4). Lista instalacji pochodzi z tabeli menedżera pobierania (`install_table`, wątek UI, bez IO);
własny skan `install_scan` zostaje tylko zastępstwem dla mostu bez tej operacji. Rewizja modelu zmienia się tylko przy zmianie danych (pętla przerysowuje wtedy ekran).

- **Okno biblioteki**: pobierane tylko gdy zmieni się zakres, zakładka albo stan katalogu (klucz FNV
  ze stanu `NetworkStatus`). Zakładki Wszystkie/DLC i inne — katalog `NetworkClient` (filtr gry /
  „nie gry”); Zainstalowane/Ulubione — lokalna lista (≤ 512) sortowana i filtrowana tym samym
  zapytaniem i sortowaniem.
- **Skok literowy** (L2/R2): przy sortowaniu po nazwie początek następnej/poprzedniej grupy liter
  (`ui_bridge_letter`: litery łacińskie i polskie wg litery bazowej, reszta „#”); inaczej ±2 rzędy.
- **Okładki**: istniejące API jednego wyboru (`network_cover_update/view`) prowadzone kolejno po liście
  życzeń; każda zdekodowana okładka jest kopiowana do jednego z 32 slotów tekstur (LRU, przypięte
  widoczne, nowy identyfikator tekstury przy każdym wypełnieniu — `dl_damage` i cache Vulkan widzą
  zmianę), niedostępne ponawiane po 30 s, limit oczekiwania 6 s, zmiana konta czyści sloty. Most
  zmniejsza RAM-cache klienta obrazów do 16 slotów (`network_cover_capacity`), bo sam trzyma kopie.
- **Okładki w pełnej jakości** (`ui_bridge_large_covers`, operacje `large_request/large_take` = `network_large_update/take`):
  lista życzeń `ui_view_large_covers` (szczegóły 420×630 + hero 960×310, potem karuzela 300×450), miniatury mają
  pierwszeństwo w jedynym gnieździe zadań wątku „images”; piksele przechodzą na własność mostu do LRU 8 slotów ≤ 7 MiB
  (≤ 3 MiB w trakcie pobierania), wspólna przestrzeń identyfikatorów tekstur (`ui_bridge_texture` zwraca prawdziwy rozmiar),
  niedostępne/bez odpowiedzi przez 15 s → ponowienie po 30 s, ekran rysuje do tego czasu miniaturę (`cover_best`).
  Szczegóły i rachunek pamięci: [GAME_COVERS.md](GAME_COVERS.md) „Okładki w pełnej jakości”.
- **Ulubione**: zbiór per konto (≤ 256 AppID z nazwami), plik `favorites-<FNV-1a 64 SteamID>.bin` w
  katalogu prywatnym przez `PrivateStore` (atomowo). Format: `PS5FAVS1`, u32 wersja 1 @8, u32 liczba
  @12, u32 długość danych @16, u32 CRC-32 danych @20, potem wpisy rosnąco po AppID: u32 AppID, u16
  długość nazwy, nazwa UTF-8 (≤ 256 B, bez NUL). Uszkodzony plik → pusty zbiór (następny zapis go
  zastępuje); nowsza wersja albo błąd odczytu → tylko do odczytu, nigdy nie nadpisywany. Pole
  `favorite` w `game_profile` nie jest używane przez UI (decyzja: ulubione są per konto).
- **Pobieranie** (WP-D): `download_status` → `UiModel.downloads` (≤ 8: niedokończone, potem nieudane),
  stan instalacji gry nadpisywany tylko przez aktywne wpisy; intencje → `download_enqueue_*`,
  `download_pause/resume/cancel`, `download_storage_refresh`; szczegóły → `download_app_state`
  (+ jednorazowe `download_query_size`, aktualizacja dostępna → stan „Aktualizacja”).
- **Komunikaty**: odmowy i wyniki intencji (`ENOSYS` → „Ta funkcja nie jest jeszcze dostępna”,
  `EEXIST/EBUSY` → „Trwa inna operacja…”, `ENODEV` → „Wybrany nośnik jest niedostępny”).

Zaślepki `INTEGRATION:` w `ui_bridge_net.c` (działające zastępstwa albo `ENOSYS`):

| Brakujące API | Zastępstwo dziś |
| --- | --- |
| — | fala 4: tabela instalacji menedżera (`download_install_table`) zastąpiła własny skan; `net_install_scan` usunięto |

Uruchamianie gry i kafelki są zintegrowane (fala 3, krok 2): `net_launch_preflight`/`net_launch_start` wołają
potok `src/game_launch.c` ([GAME_LAUNCH.md](GAME_LAUNCH.md) §2), a kafelek — `game_launch_tile` na wątku „ui-io” (§5a).

Od integracji (fala 3) katalog idzie wyłącznie przez API `NetworkClient`: `network_catalog_window`
(jedna blokada, O(wierszy) przez `library_index_window` — skok przez 20 000 pozycji to jedno wywołanie),
`network_catalog_set_filter` z filtrem `NETWORK_FILTER_NOT_GAMES` (-2 = każdy `app_type` ≠ gra, „DLC i inne”),
`network_catalog_find` (pozycja w bieżącym wyborze) i `network_catalog_lookup` (rekord po AppID, wyszukiwanie
binarne, dowolny filtr). Zastępstwo przez kursor 8-wierszowych stron usunięto (test `test_ui_bridge` linkuje
zaślepkę klienta bez `network_licenses_page`). Pomiar hosta (ASan): okno 64 wierszy ≈ 9 µs, wyszukanie ≈ 0,4 µs
(`tests/test_network_catalog.py`).

Od WP-J2 podłączone: Steam Cloud (`download_cloud_status/sync/resolve/dismiss` menedżera WP-D), profil
sterowania (`game_profile_load/save/validate/apply_preset`), domyślny nośnik (plik ustawień UI), stan Cloud
gry w szczegółach, wynik sesji (`runtime_launch_recover`), kontrole przed startem (`runtime_check`, rekord
instalacji, profil i DRM).

## 3a. Ekrany WP-J2 (`ui_screens_system.c`)

Wszystkie teksty po polsku, pasek podpowiedzi tylko z ikonami pada; teksty i znaczenie fokusu ekranów
konta, połączenia, diagnostyki i klawiatury są takie jak w `renderer.c` (wspólne reguły kontrolera), zmienia
się wygląd. Zrzuty: `tests/ui_screens_harness views <katalog>` (54 widoki, §UI_2_VERIFICATION 1).

1. **Konto Steam** (`NAV_LOGIN`): kod QR rysowany jako poziome odcinki prostokątów (całkowity rozmiar
   modułu, biała strefa ciszy 4 moduły — ostry na CPU i GPU), stan próby (te same zdania co dotąd),
   kroki 1–3, ważność kodu z paskiem, po zalogowaniu stan sesji; przyciski 2×2: Rozpocznij logowanie /
   Zaloguj ponownie / Połącz konsolę, Sprawdź stan / Ponów połączenie, Anuluj próbę / Wstrzymaj łączenie /
   Biblioteka, Wyloguj (Dokończ wylogowanie). Przy odłączonym padzie kod jest ukryty („Kod ukryty”).
2. **Wylogowanie** (`NAV_LOGOUT`) i **Zakończenie** (`NAV_EXIT`): okna nad poprzednim ekranem, fokus
   zawsze na „Zostań”; Zakończenie mówi, że pobieranie zostanie wstrzymane i wznowione przy następnym starcie.
3. **Połączenie**, **Diagnostyka sieci** (natywnie 2×2: Sprawdź stan Steam, Sprawdź HTTPS, Ponów,
   Anuluj; serwis Maca 2×4 z parowaniem), **Diagnostyka zapisu** (katalog danych z `app_paths`, stan
   magazynu ustawień, 2×2: Start, Zapisz, Przerwij zapis (test), Wczytaj): panel stanu + przyciski.
4. **Ustawienia** (`NAV_SETTINGS`, w UI 2.0 lista): Ekran startowy (Biblioteka / Konto Steam /
   Ustawienia — zapis od razu), Domyślny nośnik (Automatycznie albo gotowy nośnik), Renderer
   (Automatycznie / Procesor (CPU), działa po ponownym uruchomieniu; panel pokazuje backend w użyciu),
   Kafelek gry po instalacji (Nie/Tak), Diagnostyka zapisu. ✕ i → następna wartość, ← poprzednia.
5. **Pomoc** (`NAV_DETAIL`): legenda 10 grup przycisków z ikonami w kolorach PlayStation (od 2026-10-29 ostatni wiersz „W grze”: Options + Create — sekcja „Status kont w pasku górnym, skrót wyjścia z gry”).
6. **Klawiatura** (`NAV_SEARCH`): pole z kursorem (koniec długiego zapytania z „…”), 50 klawiszy 5×10 i
   wiersz akcji (Spacja, Usuń znak, Wyczyść, Szukaj, Anuluj), licznik znaków, komunikat limitu.
7. **Profil gry** (`NAV_GAME_PROFILE`, ze Szczegółów gry — zastąpił „Profil sterowania”): jedno miejsce do
   dostosowania gry bez zmian w kodzie. 7 wierszy: **Plik uruchomieniowy** („Automatycznie (wykryto: Game.exe)” albo
   wybrana ścieżka; ✕ otwiera listę, □ automatycznie), **Parametry** („Ze Steam: …” / własne; ✕ klawiatura, □ „Przywróć
   ze Steam”), **Katalog roboczy** („Automatycznie (bin)” / folder; ✕ lista folderów, □ automatycznie), **Grafika**
   (Automatycznie (wykryto: …) / DXVK (Direct3D 8–11) / OpenGL (Zink) / GDI / Direct3D 12; ✕ / → następna, ← poprzednia,
   □ automatycznie; Direct3D 12 bez VKD3D — ostrzeżenie), **DirectDraw** (Z gry / Wbudowany Wine), **Sterowanie** (✕
   edytor sterowania, wartość = tryb, np. „Automatycznie: DualSense”), **Opcje runtime** (✕ ekran opcji, wartość =
   podsumowanie „1600×900, dopasuj, FPS, zmienne”). Panel z prawej opisuje wiersz (dla pliku: „Teraz: … (32-bit)”, dla
   parametrów: „Ze Steam: …”) i stan zapisu. ○ „Zapisz i wróć” — wszystkie zmiany grupy ekranów zapisują się przy wyjściu
   z „Profil gry” (`PROFILE_CLOSE`).
7a. **Plik uruchomieniowy / Katalog roboczy** (`NAV_PICK`): „Automatycznie” + do 31 plików `.exe` instalacji (ścieżka,
   x64/x86, rozmiar, rola: gra / launcher / zewnętrzny launcher / anti-cheat / narzędzie, „wykryto”, „wybrany”) albo do
   31 folderów („Folder gry”, foldery plików `.exe`, potem pozostałe; „ze Steam”, „wybrany”); lista z manifestów
   instalacji i nagłówków PE (`game_launch_list_files` na wątku „ui-io”); „Pokazano N z M”, gdy jest ich więcej. Gra
   niezainstalowana → komunikat „brak plików do wyboru”. Fokus startuje na obecnym wyborze. ✕ wybiera i wraca.
7b. **Opcje runtime** (`NAV_RUNTIME`, 14 wierszy z przewijaniem): Rozdzielczość pulpitu (Automatycznie (1920×1080),
   1280×720, 1600×900, 1920×1080, 2560×1440, 3840×2160), Skalowanie (Dopasuj / Całkowita wielokrotność / Rozciągnij),
   Widok (Okno gry / Cały pulpit Wine), Licznik FPS, Procesor gier 32-bitowych (Automatycznie / Natywny / Translator;
   dla gry 64-bitowej „Nie dotyczy”, wiersz wyłączony), Planowanie wątków, Wspólne wejście, Szybki zegar (TSC), Log
   diagnostyczny Wine (Wyłączony / Podstawowy / Szczegółowy; kanały i ścieżka logu w panelu, uwaga przy runtime bez
   `wine_debug` i przypomnienie o wyłączeniu przy włączonym logu; podsumowanie w hubie „…, log Wine”), Zmienna
   środowiska 1–5 („— (dodaj)”; ✕ klawiatura, □ usuwa). ✕ / → następna wartość, ← poprzednia.
7c. **Edycja tekstu** (`NAV_TEXT`): klawiatura wyszukiwania (ten sam układ 5×10 + wiersz akcji, ta sama nawigacja; akcja
   „Zapisz”) na trzech stronach znaków (△: abc → ABC → `#+=` z polskimi literami), licznik bajtów (511 dla parametrów, 143
   dla zmiennej), błąd reguły runtime pod klawiaturą (np. „Nazwa musi zaczynać się od PW_, DXVK_…”, „Zamknij cudzysłów
   "…”) — „Zapisz” nie zamyka klawiatury przy błędzie. □ (parametry) wstawia parametry ze Steam. Fokus klawiszy nie trafia
   do diagnostyki (`navigation.focus` = 0, jak w wyszukiwaniu). Options nie działa na żadnym ekranie „Profil gry”.
7d. **Sterowanie** (`NAV_PROFILE`, z „Profil gry”): 30 wierszy — Tryb sterowania (**Automatycznie** → Pad Xbox → DualSense
   → Klawiatura i mysz → Mieszany; bez wyboru gracza „Automatycznie: DualSense / pad Xbox / klawiatura”), Preset (Pad
   Xbox, WASD + mysz, Strzałki; „Własny” po zmianie przypisania), Kursor myszy (gałka), Prędkość kursora (100–20 000
   px/s, krok 100, powyżej 2000 — 500), Martwa strefa (0–90 %, krok 5), 17 przycisków i 8 kierunków gałek z ikonami i
   przypisanym klawiszem. ✕ zmienia / otwiera wybór klawisza, ← → wartość, □ czyści przypisanie, ○ wraca do „Profil gry”.
   Panel z prawej opisuje wiersz (kierunki gałek: wymagają runtime z łatką PC5 0003; DualSense na runtime bez tej
   możliwości — uwaga). Grafika i DirectDraw przeniesiono do „Profil gry”.
8. **Wybór klawisza** (`NAV_KEYS`, okno): 66 klawiszy 11×6 (A–Z, 0–9, F1–F12, Spacja, Enter, Esc, Tab,
   Shift, Ctrl, Alt, Backspace, strzałki, PgUp, PgDn, 3 przyciski myszy, Brak); fokus startuje na obecnym
   klawiszu, obecny ma obramowanie. ✕ przypisuje, ○ anuluje.
9. **Steam Cloud** (`NAV_CLOUD`, okno): konflikt — dwie karty „Na tej konsoli (PS5)” / „W chmurze
   Steam” (ostatnia zmiana UTC, rozmiar, liczba plików, odznaka „Nowsze”), liczba plików zmienionych po
   obu stronach, informacja o kopii zapasowej (5 ostatnich), ostrzeżenie o nadpisaniu zapisów spoza tej
   konsoli albo o innym urządzeniu; wybór: Zachowaj zapisy z PS5 / Pobierz zapisy z chmury / Nie
   synchronizuj teraz. Potwierdzenie konta (pierwsza synchronizacja): Potwierdź konto i synchronizuj /
   Nie synchronizuj teraz.
10. **Uruchamianie** (`NAV_LAUNCH`): okładka, nazwa, kroki z oznaczeniem stanu (oczekuje, trwa — spinner,
    gotowe ✓, pominięto, błąd ✗): Sprawdzanie gry i środowiska, Steam Cloud: pobieranie zapisów (pasek
    postępu), Uruchamianie Prospero Win; czekanie na zamknięcie z odliczaniem 20 s; błąd z tekstem z
    GAME_LAUNCH.md §8 i opcjami Uruchom bez synchronizacji (po błędzie Cloud) / Spróbuj ponownie /
    Zamknij. **Wynik sesji** po powrocie z gry: „Gra została zamknięta.” / „Gra zakończyła się błędem.” /
    „… przed wyświetleniem obrazu.” / „… nie zamknęła się i została zakończona.” / brak raportu, czas
    sesji, krok „Steam Cloud: wysyłanie zapisów”. Okładkę gry zamawia `ui_view_covers` dla ekranu uruchamiania (także pod
    oknem Steam Cloud nad nim) — po powrocie z gry aplikacja startuje od nowa i nic innego jej nie zamawiało, więc ekran
    wysyłania zapisów pokazywał tylko zastępnik (konsola 2026-10-25). Tak samo zamawiana jest okładka szczegółów gry
    pod oknem dialogowym. Złote obrazy: `launch-return`, `launch-return-cloud` (harness udostępnia wtedy tylko okładki
    zamówione w tej klatce).
11. **Pobieranie** (WP-J1) pokazuje teraz także nośnik operacji („· USB 1”, cel przenoszenia).

## 4a. Kontroler WP-J2 (`app_shell`)

- Wiersze Ustawień, okna Cloud i ekranu uruchamiania są pozycjami menu (`APP_ITEM_SET_*`,
  `APP_ITEM_CLOUD_*`, `APP_ITEM_LAUNCH_*`) budowanymi co klatkę z modelu; wiersze profilu są stałe
  (`APP_PROFILE_ROWS` = 32, `app_shell_profile_row`; 7 wierszy wartości, potem przypisania). ← → na listach przychodzą jako `NAV_LEFT/RIGHT`
  w `Navigation.pressed` (z powtarzaniem 450/130 ms).
- Ustawienia: ekran startowy → `AppActions.settings_tile` (±1; pętla zapisuje przez `settings_request`),
  nośnik/renderer/kafelki → intencje `DEFAULT_TARGET`, `PREF_RENDERER`, `PREF_TILES`.
- Profil: „Profil gry” w Szczegółach (włączony, gdy `profile_feature`; nie dla DLC) → intencja
  `PROFILE` (wczytanie profilu i listy plików) i widok `NAV_GAME_PROFILE`; każda zmiana to jedno `PROFILE_SET`
  (`UI_PROFILE_VALUE(pole, wartość)`, pola MODE, INPUT_AUTO, PRESET, MOUSE, SPEED, DEADZONE, GRAPHICS (0 = automatycznie,
  1–4 = `GAME_GRAPHICS_*`), DDRAW (`GAME_DDRAW_*`), EXECUTABLE/WORKDIR (0 = automatycznie, i+1 = pozycja listy plików/folderów),
  ARGS_RESET, DESKTOP (0–5), SCALING, VIEW, FPS, CPU, THREADS, SHARED_INPUT, FAST_CLOCK, ENV_CLEAR (slot), BIND+slot);
  tekst z klawiatury (parametry, zmienna środowiska) wraca w `AppActions.text_field/text_appid/text` i pętla podaje go do
  `ui_bridge_profile_text` (app_shell sprawdza reguły runtime przed zamknięciem klawiatury, most jeszcze raz). Opuszczenie
  grupy ekranów „Profil gry” (`NAV_GAME_PROFILE`, `NAV_PROFILE`, `NAV_KEYS`, `NAV_PICK`, `NAV_RUNTIME`, `NAV_TEXT`), także
  utrata sesji → `PROFILE_CLOSE` (zapis zmian).
- **Okna, które otwierają się same**: decyzja Cloud (`UiCloud.state` DECISION, raz na `revision`) i ekran
  uruchamiania (`UiLaunch.session`, raz na przebieg/wynik) — nigdy nad klawiaturą, edytorem, wyborem
  klawisza, innym oknem ani menu (pokażą się po ich zamknięciu); decyzja Cloud tylko po zalogowaniu, wynik
  sesji także przed odtworzeniem sesji. Okno Cloud może otworzyć się nad ekranem uruchamiania.
- ○ w oknie Cloud = „Nie synchronizuj teraz” (`CLOUD_DISMISS`); ○ na ekranie uruchamiania: w trakcie
  kontroli/Cloud — `LAUNCH_CANCEL`, po błędzie/wyniku — `LAUNCH_CLOSE`, w trakcie startu runtime — tylko
  powrót (start trwa dalej).
- „Graj” zamyka menu □ i wysyła `PLAY`; „Steam Cloud” w Szczegółach (gra zainstalowana) → `CLOUD`.
- Okno instalacji startuje na nośniku domyślnym (ustawienie albo najwięcej miejsca).

## 5a. Most WP-J2 (`ui_bridge`)

- **Ustawienia UI** — plik `ui-prefs.bin` w katalogu prywatnym przez te same operacje co ulubione:
  24 B: `PS5UIPR1`, u32 wersja @8, u32 domyślny nośnik @12, u8 renderer @16, u8 kafelki @17, u8 język gry @18
  (wersja 2; w wersji 1 zawsze 0), u8 0 @19, u32 CRC-32 bajtów 0..19 @20 (LE). Zapis: wersja 1, dopóki język jest
  automatyczny (starsze buildy dalej czytają plik), wersja 2 z wybranym językiem; wersja > 2 → tylko do odczytu. Brak/uszkodzony → domyślne (następny zapis zastępuje); nowsza wersja
  albo błąd odczytu → tylko do odczytu (nigdy nie nadpisywany, komunikat). Wczytywany raz na urządzenie;
  `video_ps5.c` czyta go synchronicznie przed `ui_render_create` (`ui_bridge_net_prefs_load`), żeby
  „Procesor (CPU)” w ogóle nie podnosił Vulkan. Domyślny nośnik zastępuje `preferred_target`.
- **Profil gry** — `GameProfile` wczytywany i zapisywany na wątku „ui-io” (`profile_load/save`,
  własny bufor wątku; wymiana przez migawkę zapisu i wynik wczytania pod blokadą, wynik z AppID — decyzja 17),
  edytowany na wątku UI (kopia w moście), preset przez `profile_preset`
  (`game_profile_apply_preset`). Każda zmiana sterowania ustawia `GAME_OVERRIDE_INPUT` (późniejsze wykrycie nie
  nadpisze wyboru gracza), zmiana przypisania ustawia preset „Własny”. Grafika: wartość 1–4 ustawia
  `graphics` i `GAME_OVERRIDE_GRAPHICS`, „Automatycznie” czyści bit i wraca do grafiki wykrytej przy ostatnim
  uruchomieniu (wiersz pokazuje ją jako „wykryto: …”); DirectDraw zmienia `ddraw` (bez bitu). Zapis
  (`game_launch_profile_edit`) łączy pola edytora z profilem na dysku: sterowanie tylko z bitem `INPUT`
  (inaczej zostaje domyślne z wykrycia), grafika i `ddraw` zawsze. Walidacja zakresów w moście,
  `game_profile_validate` przed zapisem. Zapis po wyjściu z edytora (i przy zamykaniu mostu — wątek wykonuje
  zaległe zapisy przed końcem); otwarcie innej gry w trakcie zapisu czeka na jego koniec. Profil nieczytelny
  lub nowszej wersji → stan „błąd”, nigdy nadpisany.
  „Profil gry” (2026-10-25): model `UiProfileEdit` ma też plik/parametry/katalog (z wartościami wykrytymi i flagami
  „automatycznie”), architekturę, opcje runtime, zmienne środowiska oraz `input_auto`/`auto_mode` (co da „Automatycznie”:
  DualSense tylko dla gier z natywną obsługą na runtime z tą możliwością). Zmiany przez settery `game_profile_set_*`
  (pole/folder z listy `UiProfileFiles` po indeksie — nigdy dowolna ścieżka z UI), `game_profile_set_env` (reguły
  `prospero_env.h`; licznik FPS nie włączy się przy `DXVK_HUD`/`GALLIUM_HUD` — komunikat), INPUT_AUTO =
  `game_profile_reset_overrides(INPUT)`. Lista plików: zadanie `JOB_FILES` (operacja `profile_files` =
  `game_launch_list_files`), stan `UI_FILES_LOADING/READY/MISSING/FAILED`, czyszczona przy `PROFILE_CLOSE`. Zapis
  (`game_launch_profile_edit`) scala pola gracza z profilem na dysku: bity EXECUTABLE/ARGUMENTS/WORKING_DIR i ich wartości,
  opcje runtime, a „automatycznie” odświeża z wykrycia na dysku; sterowanie bez bitu `INPUT` wraca do domyślnego gry.
- **Steam Cloud** — stan menedżera (`download_cloud_status`) co klatkę → `UiCloud` (decyzja: konflikt albo
  konto, podsumowanie stron, komunikat z `steam_cloud_*_message`, bez nazw plików i tekstów serwera);
  „Steam Cloud” w Szczegółach = `download_cloud_sync(AFTER_SESSION)` (bez sygnału startu gry) z
  komunikatem po zakończeniu; decyzja → `download_cloud_resolve`, pominięcie → `download_cloud_dismiss`.
  Szczegóły gry pokazują stan Cloud tylko dla gry ostatniej synchronizacji (menedżer ma jedną naraz).
- **Uruchamianie** — maszyna stanów IDLE → PREFLIGHT (`launch_preflight` na wątku) → CLOUD
  (`cloud_sync(BEFORE_LAUNCH)`, czeka na DONE / decyzję; IDLE po pominięciu = krok pominięty; zajęty dłużej
  niż 10 s albo błąd = błąd kroku z opcją startu bez synchronizacji) → STARTING (`launch_start` na wątku) →
  WAITING (20 s na zamknięcie aplikacji przez system, potem „Środowisko gier nie wystartowało”) → FAILED.
  Każdy przebieg ma nowy `session`; wyniki spóźnione (anulowanie) są odrzucane. Anulowanie możliwe w
  PREFLIGHT i CLOUD (wycofuje synchronizację), w STARTING/WAITING — „Trwa inna operacja”.
  **Wynik sesji**: przy tworzeniu mostu wątek wywołuje `launch_recover` (`runtime_launch_recover` z
  argumentami powrotu z `ui_bridge_net_set_return` albo z najnowszego wiszącego wpisu dziennika) → stan
  RESULT; potem, po zalogowaniu, `cloud_sync(AFTER_SESSION)` (ponawiane co 2 s, rezygnacja po 120 s).
  `net_launch_preflight` = `game_launch_prepare` (etapy 1–8: runtime, pliki gry, licencja, plik wykonywalny,
  SteamStub, Steamworks, prefiks, profil — [GAME_LAUNCH.md](GAME_LAUNCH.md) §2), `net_launch_start` =
  `game_launch_start` (`profiles.lst` + `runtime_launch_start`; pochodzenie TILE, gdy aplikację uruchomił
  kafelek tej gry z `--exit-after-game`). Po powrocie `launch_recover` woła też `game_launch_finish`
  (ostatnio grane, zgodność z wyniku sesji).
- **Postęp i szczegół błędu (integracja)** — opcjonalne operacje: `launch_progress` (UI, co klatkę w
  PREFLIGHT/STARTING: etap `UI_LAUNCH_STAGE_*` + bajty kopii prefiksu → `UiLaunch.stage/stage_done/stage_total`;
  ekran pokazuje „Przygotowanie: <etap> — N%” z paskiem) i szczegół ostatniego błędu (`UiLaunch.reason`, stały
  tekst po polsku, np. „niewspierane: SteamStub 2.1 (x86): …”, druga linia pod tekstem błędu), `launch_cancel`
  (○ w PREFLIGHT przerywa kopię prefiksu i oczekiwanie na CM; wynik i tak jest odrzucany). Nowe kody
  `UI_LAUNCH_E_BUSY/OFFLINE/EXECUTABLE/UNSUPPORTED/STEAMWORKS/SPACE/CANCELLED`.
- **Start z kafelka** — `main.c` przekazuje `--launch steam:<appid> [--exit-after-game]`
  (`runtime_launch_parse_app_args`) do `ui_bridge_net_set_launch`; operacja `launch_auto` zwraca AppID raz,
  gdy konto jest zalogowane, katalog i tabela instalacji gotowe (albo po 60 s), a most zaczyna zwykły przebieg
  (po wyniku poprzedniej sesji i jej wysyłce Cloud). Błędny `--launch` → `runtime.failed 850`, zwykły start.
- **Fala 4** (operacje opcjonalne):
  - `install_table` (UI, co klatkę, kopiowanie tylko przy nowej rewizji) — tabela instalacji menedżera
    (`download_install_table`), także rekordy uszkodzone („Uszkodzona”); do pierwszej tabeli liczba
    „Zainstalowane” jest nieznana, nie 0.
  - **Język gry** — `UI_INTENT_PREF_LANGUAGE` (wartość 0 = automatycznie, 1…30 = `steamworks_language_choice`),
    zapis w `ui-prefs.bin`, operacja `language` (menedżer: `download_set_language`; potok uruchamiania:
    `GameLaunchOps.language` → `configs.user.ini`) po wczytaniu ustawień i przy każdej zmianie;
    `ui_bridge_net_create` ustawia język menedżera już przy tworzeniu (przed pierwszym zadaniem). Model:
    `prefs.language`, `language_label` („Automatycznie (polski)” / „niemiecki”). Wiersz „Język gier” w Ustawieniach
    wymaga łatki `app_shell.{c,h}` (raport fali 4); opis wiersza w `ui_screens_system.c` jest gotowy
    (`APP_SHELL_LANGUAGE_ROW`).
  - **Rozmiar nieznany** — zapytanie o rozmiar instalacji bez odpowiedzi przez `UI_SIZE_TIMEOUT_MS` (20 s) →
    `UiGameDetail.size_unknown`: Szczegóły „Rozmiar nieznany”, okno instalacji „Rozmiar nieznany (Steam nie
    odpowiedział) — sprawdzany przed pobraniem”. Inna gra ma własne odliczanie.
  - `launch_cleanup` (wątek „ui-io”, raz) — po gotowej tabeli instalacji: `runtime_check` (stan runtime i
    `runtime_caps` dla ekranów od startu) i `game_launch_profiles_cleanup` (nieaktualne linie `profiles.lst`);
    „jeszcze nie” → ponowienie po `UI_CLEANUP_RETRY_MS` (1 s).
  - Edytor profilu: przy znanych możliwościach runtime opis wiersza dodaje, że runtime pominie ustawienie
    (martwa strefa bez `deadzone`, klawisze gałek bez `stick_keys`).
- **Kafelki** — `UI_INTENT_TILE` (Szczegóły → „Utwórz kafelek”, gdy gra zainstalowana i `/data` przyznane)
  → zadanie `JOB_TILE` na wątku „ui-io” → `tile_create` (= `game_launch_tile`: `psfwd_tile_install` +
  ShadowMountPlus) z kopią okładki z gniazda, jeśli jest gotowa; wynik jako komunikat: utworzono / pojawi się
  po odświeżeniu SMP / wymaga `/data` / błąd. Jedno zadanie naraz („Trwa inna operacja”). Opcja „Kafelek gry
  po instalacji”: `tile_wanted` zwraca AppID instalacji zakończonej w trakcie działania aplikacji (wpisy DONE
  z wczytanej kolejki są tylko zapamiętywane); przy włączonej opcji most kolejkuje kafelek (≤ 8).

## 6. Backend rysowania (`ui_render`, zadanie 61-integracja)

- **CPU (domyślny build)**: `ui_render_begin` → ekran nagrywa listę → `ui_render_cpu` liczy
  `dl_damage(poprzednia, bieżąca)`: 0 = nic (klatka nie jest przesyłana), 1 = raster tylko prostokąta,
  2 = pełna klatka; potem dotychczasowe `video_swizzle` + flip. Bufor liniowy jest trwały, więc wystarcza
  bieżący prostokąt zmian; klatka dawnego ekranu unieważnia historię (`ui_render_invalidate`).
- **Vulkan (`native_app.py build --gpu`, `PS5PCGL_GPU=1`)**: `draw_vk_init` (autotest offscreen)
  **przed** otwarciem VideoOut; błąd → CPU (`ui.renderer` 0 z etapem). `draw_vk_attach_display` to punkt
  bez powrotu; od tej chwili VideoOut nie jest otwierany przez aplikację, splash znika po pierwszej
  prezentacji. Klatka UI 2.0 → `draw_vk_frame`+`present`; dawny ekran → `draw_vk_frame_pixels`.
  Błąd klatki GPU po zajęciu wyświetlacza → tryb „raster CPU, prezentacja Vulkan” (`ui.renderer` 2);
  `EAGAIN` pomija klatkę (ponowienie); 8 kolejnych nieudanych prezentacji = utrata wyświetlacza → koniec
  pętli. Wariant `--gpu-probe` zostawia GPU próbie (`gpu_probe.c`), a ten ekran działa na CPU.
- Pamięć (budżet): atlas 2 064 384 B + 2 listy 1 639 568 B + `UiRender` ≈ 3,75 MB (zmierzone
  `managed_peak` 3 748 304 B); most ≈ 0,5 MB + sloty okładek ≤ 32 × 194 400 B = 6,2 MB; RAM-cache
  obrazów zmniejszony z 64 do 16 slotów (−9,3 MB), więc suma okładek spada z 12,4 do 9,3 MB.

**`ui.renderer`** (`result` = kod, `error` = wartość; bez danych użytkownika):

| `result` | Znaczenie | `error` |
| --- | --- | --- |
| 0 | powrót do CPU po błędzie Vulkan przed punktem bez powrotu | etap `DRAW_VK_STAGE_*` |
| 1 | Vulkan aktywny (wyświetlacz podłączony) | 0 |
| 2 | raster CPU + prezentacja Vulkan po błędzie klatki GPU | etap |
| 3 | backend CPU | 0 build domyślny, 1 Vulkan żądany, ale nie wkompilowany, 2 build GPU z rendererem „Procesor (CPU)” w Ustawieniach (WP-J2) |
| 4 | UI 2.0 niedostępne — tylko dawne ekrany | errno |
| 10 | lista przepełniona w klatce (przy zmianie) | `DlStats.dropped` |
| 12 | odrzucone instancje (nagranie + raster; przy zmianie) | liczba; ujemna = `-errno` błędu rastra |
| 13 | brakujące tekstury w klatce (przy zmianie) | liczba |
| 14 | średni czas rastra CPU (co ≥ 5 s) | µs |
| 15 | brakujące glify w klatce (przy zmianie) | liczba |
| 16 | narysowane klatki w ostatnich ≥ 5 s | liczba |
| 17 | błędy klatek/prezentacji Vulkan (przy zmianie) | liczba |
| 18 | tempo prezentacji w ostatnich ≥ 5 s (pozycja 60, krok 1): odstępy między pokazanymi klatkami UI 2.0 rysowanymi bez przerwy (animacja, ponowienie; bez przerw bezczynności); wysyłane tylko, gdy takie odstępy są | dziesiętnie `PPPQQQMMM`: P = p50, Q = p95 w 0,1 ms, M = najdłuższy w ms (każde ≤ 999); np. `167168033` = 16,7 / 16,8 / 33 ms |
| 19 | praca na klatkę w ostatnich ≥ 5 s | dziesiętnie `RRIIIPPPT`: R = p95 nagrania listy (`ui_screen_draw`) w 0,1 ms (≤ 99), I = najwięcej instancji w klatce / 10 (≤ 999), P = najwięcej przebiegów (`DlRun`, partie rysowania GPU) w klatce (≤ 999), T = brakujące tekstury w oknie (raster CPU + `texture_misses` draw_vk, ≤ 9) |
| 20 | budżet zarządzanej pamięci wybrany przy starcie (`memory_budget_probe`, raz) | MiB (64–512) |
| 21 | wolna pamięć elastyczna tytułu przy starcie (raz) | MiB, −1 = zapytanie nieudane |
| 22 | skonfigurowana pamięć elastyczna tytułu (raz) | MiB, −1 = zapytanie nieudane |

Kody 0–2 są zgodne z `gpu_probe.c`. Tabela WP-H z `UI_RENDERER.md` §7 (kod 1 = backend z wartością
0/1/2) była propozycją dla integratora; obowiązuje tabela powyżej (decyzja WP-J1, zgodność z próbą GPU).

## 7. Pętla (`video_ps5.c`)

Klatka: `network_status` → (`ui_view_request` → `ui_bridge_sync` → `nav_grid/carousel/list`) →
`pad_poll` → `nav_update` → ustawienia (bez zmian) → `app_shell_update_ui` → akcje sieci, intencje,
skok, odtwarzanie fokusu → `network_login_tick` → okładki (`ui_view_covers` → `ui_bridge_covers`) →
diagnostyka wejścia/fokusu → rysowanie gdy coś się zmieniło (nawigacja, model, okładki, animacja) i
minęły ≥ 32 ms (`ui_render_frame_due`; raster CPU, „raster CPU + prezentacja Vulkan” i dawne ekrany). Widoki UI 2.0
na backendzie Vulkan (pozycja 60, krok 2) rysują wejście i animację ruchu (`UI_ANIMATING_MOTION`) co ≥ 17 ms — dłużej
niż vblank, żeby kolejka FIFO łańcucha wymiany nie rosła (płot czeka na GPU, nie na flip) — a samą animację „tła”
(kursor, spinner, pasek nieokreślony: `UI_ANIMATING_AMBIENT`) co 32 ms; pominięta prezentacja (`EAGAIN`) jest
ponawiana po 4, 8, 16, 32, 64 ms, po 8 kolejnych — `VULKAN_CPU` (`UiRenderLoop`, `ui_render_frame_done`). Kolejność zamykania: most, menedżer pobierania, klienci sieci, pad, VideoOut, backend.
Menedżer pobierania powstaje w trybie interaktywnym gdy działa UI 2.0 (`PS5PCGL_UI_DOWNLOADS`,
domyślnie 1). Wybór katalogu prywatnego (`download_prepare_root`/`app_paths_init`) należy do `main.c`
(integrator).

## 8. Decyzje zapisane w trakcie pracy

1. `InputSample` zachowuje dawny układ 4 pól (pozycyjne inicjalizatory w cudzych harnessach); surowa
   maska, prawa gałka i spusty są w `PadContext`.
2. Dawny kontroler zostaje jako tryb awaryjny i dla istniejących testów; UI 2.0 włącza `nav_set_ui2`.
3. Ulubione per konto w osobnym pliku (szybka zakładka bez skanowania profili).
4. Ostatnio grane = `last_played` z `game_profile` zainstalowanych gier (czytane na wątku „ui-io”).
5. Tabela `ui.renderer` zgodna z `gpu_probe.c` (§6).
6. RAM-cache obrazów 16 slotów, most 32 sloty (od 2026-10-25 sloty mostu i duże okładki rosną z budżetem pamięci:
   32–640 slotów, 7–64 MiB — [GAME_COVERS.md](GAME_COVERS.md) „Pamięć i szybkość”).
7. Podglądy UI 2.0 generuje harness (`tests/ui_screens_harness.c views <katalog>`), nie `preview_main.c`
   (lista źródeł podglądu w `scripts/ps5.py` nie jest własnością WP-J1).
8. (WP-J2) Ustawienia UI 2.0 (domyślny nośnik, renderer, kafelki) są w osobnym pliku `ui-prefs.bin`
   mostu, nie w `settings.bin` (format magazynu ustawień nie należy do WP-J; ekran startowy zostaje tam).
   Zmiany w Ustawieniach zapisują się od razu (jak w menu PS5) — bez przycisków „Zapisz/Wczytaj”, które
   zostały w Diagnostyce zapisu.
9. (WP-J2) Ekran startowy w UI 2.0 wybiera spośród Biblioteka / Konto Steam / Ustawienia (numeracja
   magazynu 0/2/4); dawne wartości 1 (Pomoc) i 3 (Połączenie) otwierają Bibliotekę, jak dotąd.
10. (WP-J2) Renderer „Procesor (CPU)” działa od następnego startu: Vulkan musi powstać przed VideoOut,
    przełączanie w biegu oznaczałoby utratę wyświetlacza.
11. (WP-J2) Profil sterowania zapisuje się przy wyjściu z edytora (○), bez osobnego „Zapisz”; nieudany zapis
    zostawia zmiany w edytorze i pokazuje komunikat.
12. (WP-J2) Okno Cloud i ekran uruchamiania otwierają się same (raz na decyzję / przebieg), bo decyzja może
    przyjść z wątku menedżera w dowolnej chwili; nie przerywają edycji ani innych okien.
13. (WP-J2) Wynik sesji i wysyłkę zapisów po grze robi most (wątek „ui-io”), nie `main.c` — jedno miejsce
    wywołania `runtime_launch_recover` (inaczej dwa wywołania „zjadłyby” wpis dziennika).
14. (WP-J2) Ręczna synchronizacja Cloud ze Szczegółów używa fazy AFTER_SESSION (bez sygnału startu gry do
    Steam), przed grą — BEFORE_LAUNCH.
15. (WP-J2) Okno instalacji startuje na nośniku domyślnym (wcześniej: pierwszy na liście).
16. (weryfikacja fali 2) Historia nawigacji UI 2.0 przy pełnych 8 ramkach usuwa najstarszą ramkę zamiast
    ignorować otwarcie widoku. Wcześniej po długim chodzeniu przez Options (np. Biblioteka → Szczegóły →
    Połączenie → Diagnostyka sieci → Ustawienia → Diagnostyka zapisu → Konto → Pomoc) Options przestawało
    działać, a okno decyzji Cloud i ekran uruchamiania nie otwierały się wcale (były oznaczane jako pokazane),
    przez co przebieg uruchamiania czekał na niewidoczną decyzję. ○ z dna historii prowadzi na Start. Tryb
    dawny bez zmian (otwarcie przy pełnej historii jest ignorowane). `app_shell` oznacza okno Cloud / ekran
    uruchamiania jako pokazane dopiero, gdy widok faktycznie się otworzył.
17. (weryfikacja fali 2) Edytor profilu: wątek „ui-io” ma własny bufor `GameProfile`, a wymiana z wątkiem UI
    idzie przez dwa bufory chronione blokadą (migawka do zapisu, wynik wczytania z AppID wczytanej gry).
    Wcześniej wspólny bufor był czytany/zerowany przez wątek UI w trakcie wczytywania na wątku (wyścig
    danych wykryty przez TSan): po „otwórz A → wyjdź → otwórz B” spóźniony wynik A dawał stan „błąd” dla B,
    a zapis zlecony w trakcie drugiego wczytania mógł zapisać wczytane (stare) wartości albo wyzerowany profil.
    Wynik wczytania innej gry (albo wcześniejszego wczytania tej samej, gdy w kolejce jest nowsze) jest
    pomijany — liczy się wczytanie, na które edytor czeka.
18. (weryfikacja fali 2) Gdy most UI 2.0 nie powstanie (tryb dawny na VideoOut), `video_ps5.c` zwalnia
    atlas i listy rysowania (~3,7 MB) oraz menedżer pobierania (dawne ekrany nie pokazują ani nie sterują
    kolejką, więc pobieranie nie działa w tle bez kontroli). Przy Vulkan (wyświetlacz już przejęty) backend
    zostaje do prezentacji dawnych ekranów.

## 9. Znane braki

- „Profil gry” na konsoli niesprawdzony (próby: wybór innego `.exe` i katalogu, parametry z cudzysłowem, opcje runtime
  i zmienna `DXVK_LOG_LEVEL`, „Automatycznie: DualSense” dla gry SDL, okładki 2x i tło hero na szczegółach).
- Lista plików pokazuje 31 pozycji; pliki `.exe` spoza listy (zwykle narzędzia głęboko w drzewie) nie są do wyboru.
- Arch pliku na liście pochodzi z nagłówka PE; plik bez czytelnego nagłówka ma „?” i jego architekturę ustala dopiero
  przygotowanie uruchomienia.

- Nic nie było uruchomione na PS5: bity przycisków poza ✕/○/krzyżakiem, czas rastra, Vulkan w pętli.
- Uruchamianie i kafelki działają tylko na hoście (testy); na konsoli niesprawdzone (lista prób w
  GAME_LAUNCH_VERIFICATION.md). Payload (bez `PS5PCGL_NATIVE_APP`) nie ma
  backendu uruchamiania → „Graj” niedostępne.
- Okładki ładują się po jednej (debounce 180 ms klienta obrazów): pełny ekran siatki ≈ 24 × ≥ 180 ms.
- Sortowanie „ostatnio grane” w siatce nie istnieje (`library_index` nie zna `last_played`).
- Klawisze gałek w profilu wymagają runtime z łatką PC5 0003 — edytor ich nie ukrywa; od fali 4 opis wiersza
  mówi, gdy zainstalowany runtime ich nie obsługuje (tak samo dla martwej strefy).
- Wiersz „Język gier” czeka na łatkę `app_shell.{c,h}` (+ harnessy i złoty obraz „settings”), do tego czasu język
  to język konsoli albo wartość z istniejącego `ui-prefs.bin` v2.
- Lista klawiszy wyboru ma 66 pozycji; inne kody VK (np. Win) zapisane w profilu pokazują się jako „VK 0x5B”
  i można je tylko zastąpić.
- Okno Cloud pokazuje podsumowanie stron, nie listę plików (nazwy plików nie są przekazywane do UI).

## 10. „Profil gry” i okładki w pełnej jakości (2026-10-25)

Złote obrazy zmienione celowo (przegląd wizualny): `details`, `details-installed` (pozycja „Profil gry”, „(automatycznie)”
przy sterowaniu), `profile`, `profile-loading`, `keys`, `profile-runtime`, `profile-dualsense` (edytor sterowania pod
„Profil gry”, bez wierszy grafiki), `profile-graphics`, `profile-d3d12` (wiersze Grafika/DirectDraw teraz w hubie
„Profil gry”). Nowe: `game-profile`, `game-profile-pick`, `game-profile-dirs`, `game-profile-runtime`,
`game-profile-text-args`, `game-profile-text-env`, `profile-auto`, `details-hd`, `start-carousel-hd`. Siatka biblioteki
i Start bez dużych okładek — bez zmian pikseli.

## 11. Własna okładka, klucz SteamGridDB, przełącznik Steam Cloud (2026-10-25)

- **Okładka…** (Szczegóły gry, `APP_ITEM_COVER`, gdy most ma operacje `cover_*`) otwiera `NAV_COVER` (nowy widok na końcu
  numeracji, tytuł „Okładka”): pasek 6 kart 228×342 (`UI_COVER_PICK_VISIBLE`), ✕ „Wybierz” (karta gotowa i niewybrana) /
  „Przywróć” (ostatnia karta, gdy gra ma własną okładkę), ←/→ i ↑/↓ przesuwają o kartę, ○ wraca (`UI_INTENT_COVER_CLOSE`).
  Karta: podgląd 180×270 (tekstura mostu), źródło („Steam” / „SteamGridDB”), rodzaj albo wymiary, „brak grafiki”, plakietka
  „Wybrana”. Linie stanu: zapis w toku / błąd, stan SteamGridDB (brak klucza, odrzucony klucz, niedostępny, brak okładek).
  Model: `UiCoverPick` (`cover_pick`), intencje `UI_INTENT_COVER_OPEN/SET/CLOSE` (`UI_COVER_RESTORE`), most:
  `custom_covers_poll` (ops `cover_pick`, `cover_pick_status`, `cover_pick_pixels`, `cover_apply`, `cover_apply_state`);
  zmieniona okładka zrzuca sloty miniatury i duże okładki tej gry. Szczegóły: [GAME_COVERS.md](GAME_COVERS.md) „Własna okładka”.
- **Ustawienia → Klucz SteamGridDB** (wartość „Zapisany” / „Brak — wpisz klucz” / „Zapisywanie…”, nigdy sam klucz): ✕ otwiera
  klawiaturę (`NAV_TEXT`, pole `UI_PTEXT_SGDB_KEY`, pusty szkic, 16–64 liter/cyfr sprawdzane przed wyjściem — `APP_TEXT_KEY_ERROR`),
  □ „Usuń klucz” (`UI_INTENT_SGDB_REMOVE`). Zapis/usunięcie i stan pliku na wątku mostu (`JOB_SGDB_*`, ops `sgdb_key_*`); bufory
  z kluczem (szkic, `AppActions.text`, kopia mostu) są czyszczone. Wyjście z klawiatury klucza nie zamyka profilu gry.
- **Profil gry → Synchronizacja Steam Cloud** (`APP_GP_CLOUD`, ostatni wiersz huba, ←/→/✕, `UI_PFIELD_CLOUD`): opis w panelu
  pomocy, uwaga przy „Wyłączona”. Ekran uruchamiania: „Steam Cloud: pobieranie zapisów — wyłączone w profilu gry”; ekran wyniku:
  „Steam Cloud: wysyłanie zapisów — wyłączone w profilu gry”. Szczegóły gry: „Steam Cloud: Wyłączona w profilu” /
  „Zapis oczekuje” + wiersz ostrzeżenia ([STEAM_CLOUD.md](STEAM_CLOUD.md)).
- Wiersze listy (`value_rows`): krótka wartość oddaje miejsce długiej etykiecie; nagłówek panelu pomocy przechodzi na mniejszy
  krój zamiast skracania.
- Złote obrazy: `cover-pick`, `cover-pick-nokey`, `cover-pick-loading`, `settings-sgdb`, `text-sgdb-key`, `game-profile-cloud`,
  `launch-cloud-off`, `launch-result-pending`, `details-cloud-pending` (przejrzane 2026-10-25; zmienione też `details`,
  `details-installed`, `details-hd` — wiersz „Okładka…”, `settings` — wiersz klucza, `game-profile`, `profile-graphics`,
  `profile-d3d12` — nowy wiersz huba / szersze etykiety).


## Start gry offline (2026-10-26)

Ekran startu: krok chmury „pominięte (brak połączenia)” (`UiLaunch.cloud_offline`) i notatki (`UiLaunch.note`):
Epic bez logowania, licencja/dane gry Steam z zapisanej biblioteki. Biblioteka Steam jest dostępna także w stanie
konta 7 (łączenie ponownie z zapisaną sesją) — `model_account` „usable”.

## Konta i biblioteka bez Steam (pozycja 15, 2026-10-27)

- Nowy widok `NAV_ACCOUNTS` „Konta” (lista: Konto Steam → `NAV_LOGIN`, otwierane przez `navigation.c`; Konto Epic Games →
  `NAV_EPIC`). Kafelek Start „Konta” (podtytuł: połączone platformy, np. „Steam, Epic Games”) i pozycja menu Options
  prowadzą tutaj; ustawienie „Ekran startowy” nazywa kafelek „Konta”.
- Kafelek „Konta” i wiersz menu pokazują łączny stan kont (lepszy z Steam i Epic: Online > Ponowne łączenie > Wylogowywanie >
  Łączenie > Błąd > Niezalogowano). Pasek górny od B2 (2026-10-29) ma osobną plakietkę każdej platformy — sekcja
  „Status kont w pasku górnym”.
- Biblioteka bez żadnego konta: komunikat „Zaloguj się do Steam lub Epic Games”, przejście do „Konta”; utrata sesji
  Steam zamyka ekrany gry tylko wtedy, gdy nie zostaje biblioteka innego dostawcy.
- „Odśwież bibliotekę” synchronizuje każde zalogowane konto; offline (Steam 7 / Epic „ponowne łączenie”) — komunikat
  „brak połączenia”. Od 2026-10-30 wpis nazywa się „Synchronizuj biblioteki…” i po starcie otwiera „Konta”; Konto Steam ma
  własny wiersz „Synchronizuj bibliotekę” z etapem, licznikami, wynikiem i błędem jak Epic i GOG
  ([STEAM_LIBRARY_SYNC.md](STEAM_LIBRARY_SYNC.md)).
- Okno wylogowania Steam: „Zainstalowane gry, ustawienia i konta innych platform zostają na konsoli.”
- Wzorce przejrzane 2026-10-27 (PNG): nowe `accounts`, `accounts-epic`, `start-epic-only`; zmienione `start`,
  `start-carousel`, `start-carousel-hd`, `carousel-providers`, `start-signed-out`, `main-menu`, `help`, `exit`, `logout`,
  `settings`, `settings-sgdb`, `settings-epic` (nazwa „Konta”, łączny stan kont).
- Stan 7 (offline, zapisana sesja Steam) — przegląd warunków `auth_state==3` (pozycja 6): przeglądanie, wyszukiwanie,
  sortowanie, szczegóły, okładki z dysku, ulubione i start gier działają; operacje sieciowe (synchronizacja, Steam Cloud
  po sesji i oczekujące wysyłki, wybór okładki, pobieranie) czekają na stan 3.

## Liczniki zakładek, Konto Steam w Ustawieniach, synchronizacja przy starcie (noc 2026-10-27, pozycje 2, 4, 7)

- **Zakładki biblioteki** mają liczniki (`UiModel.tab_counts`, szary tekst po etykiecie; na zakładce wybranej w kolorze
  panelu): „Wszystkie 567 · Zainstalowane 4 · Ulubione 3 · Steam 49 · Epic 518 · DLC i inne 120”. Wiersz liczy szerokość
  przed rysowaniem: najpierw maleją odstępy (40 → 24 px, przerwa 12 → 6 px), potem znika etykieta sortowania (zostaje
  w opcjach). Wyszukiwanie: pigułka w nagłówku obok „Biblioteka” („Szukaj: wied · 7 wyników”), bo wiersz zakładek jest
  pełny; liczba „N pozycji” zniknęła z wiersza zakładek (liczniki ją zastępują).
- **Do sprawdzenia** pojawia się na końcu zakładek (L1/R1), gdy choć jedna gra wymaga uwagi. Po zniknięciu
  ostatniej takiej gry widok wraca do „Wszystkie”. Każda okładka pokazuje jeden powód. Działają wyszukiwanie i sortowanie.
  Przy braku miejsca zostaje licznik wybranej zakładki.
  - Most korzysta z tabeli instalacji (do 256 wpisów), kolejki i podsumowań profili. Uwzględnia przerwaną instalację,
    aktualizację lub weryfikację, uszkodzony lub brakujący rekord instalacji i wykryte uszkodzenia po weryfikacji.
    Przy wielu kopiach liczy się ta, którą aplikacja uruchamia. Zadanie w kolejce, także wstrzymane lub czekające
    na ponowienie, ukrywa grę. Brak nośnika lub niepotwierdzone montowanie nie oznacza awarii.
  - Wątek profili sprawdza zapisany plik startowy i strukturę prefiksu, bez przeszukiwania katalogów. Sygnalizuje też
    uszkodzony profil. Sam brak profilu, poprzedniej sesji albo prefiksu nie jest błędem. Folder zapisów utworzony
    przez chmurę przed pierwszym startem nie wymaga jeszcze rejestru Windows. Filtr niczego nie naprawia ani nie usuwa.
- **Ustawienia** (10 wierszy): Ekran startowy, Domyślny nośnik, Renderer, Kafelek gry po instalacji, Język gier, Klucz
  SteamGridDB, **Konto Steam** (stan jak przy Epic: „Połączono”, „Ponowne łączenie…”, „Nie połączono”…; krzyżyk otwiera
  ekran konta Steam: kod QR, „Wyloguj z PS5”), Konto Epic Games, **Synchronizuj biblioteki przy starcie** (Tak/Nie,
  `UI_INTENT_PREF_SYNC`, `ui-prefs.bin` v3), Diagnostyka zapisu. Lista pokazuje 8 wierszy i przewija się z fokusem (fokus
  zostaje wiersz nad ostatnim widocznym), pasek przewijania po prawej. Opisy nowych wierszy w panelu po prawej.
- `ui-prefs.bin` v3: bajt 19 = synchronizacja przy starcie (0/1). Zapis używa najniższej wersji, która mieści wartości
  (v1 bez języka, v2 z językiem, v3 z włączoną synchronizacją), więc starsze wersje aplikacji czytają plik, dopóki
  ustawienie jest wyłączone. Pliki v1/v2 wczytują się z ustawieniem wyłączonym; v4 i nowsze — tylko do odczytu.
- Wzorce przejrzane 2026-10-27 (PNG): nowe `settings-steam`, `settings-sync`, `library-query`; zmienione `library`,
  `library-scrolled`, `library-letter`, `library-empty-favorites`, `context`, `grid-providers` (liczniki), `settings`,
  `settings-sgdb`, `settings-epic` (Konto Steam, przewijana lista). `flow2` przechodzi całą listę ustawień (widok
  `settings-scrolled`).

## 5c. Okładki na dysku, cache, gry wylogowanej platformy, kafelki, język gry (2026-10-28, tylko host)

Podłączenie backendu z `docs/GAME_COVERS.md` („Okładki na dysku…”), `docs/LIBRARY_PROVIDERS.md` („Tytuły zainstalowanych
gier…”), `docs/GAME_TILES.md` i `docs/GAME_PROFILES.md` („Język gry”). Wszystkie nowe operacje `UiBridgeOps` są opcjonalne
(brak = funkcja „niedostępne”); konsolowe w `ui_bridge_net.c`.

- **Równoległe pobieranie okładek.** `ui_bridge_covers` przekazuje `cover_prefetch` (`network_cover_prefetch`) listę
  okładek, których most nie ma (brak slotu albo niedostępna z minionym `until`) — w kolejności priorytetu, najwyżej
  `UI_PREFETCH_MAX` = 64 i tyle, ile mieści limit slotów; tylko gdy lista się zmieniła (skrót FNV), pusta lista, gdy ekran
  nie pokazuje okładek. Okładki są publiczne: most prosi o nie (miniatury i duże) także bez żadnego konta; sloty nadal
  czyszczą się przy zmianie biblioteki.
- **Ustawienia → „Pobierz wszystkie okładki”** (`APP_ITEM_SET_COVERS`, `UI_INTENT_COVERS_ALL` 1/0): start przy najbliższej
  synchronizacji z kontem (`cover_fetch_all` → `network_cover_fetch_all`), krzyżyk w trakcie przerywa
  (`cover_fetch_cancel`). Wartość wiersza: „33% (120/360)”, „Gotowe · nieudane: N”, „Przerwano (n/N)”; opis z liczbą
  pobranych/nieudanych/pominiętych ponad limit dysku. Komunikaty: „Pobieranie okładek w tle…”, „Pobrano okładki
  biblioteki”, „Przerwano pobieranie okładek”, „Brak gier do pobrania okładek” (`ENOENT`), zajęte (`EBUSY`).
- **Ustawienia → „Wyczyść cache…”** (`APP_ITEM_SET_CACHE`): pytanie `APP_CONFIRM_CLEAR_CACHE` („Wyczyścić cache?”, zostają
  sesje, wybrane okładki, zainstalowane gry) → `UI_INTENT_CACHE_CLEAR` → `cache_clear` (`network_cache_clear` +
  `EPIC_CMD_CLEAR_CACHE`, gdy jest konto Epic). Stan `UiModel.cache_clear` (`cache_clear_state`: łącznie obraz i Epic);
  po końcu most zwalnia wszystkie sloty okładek (ekran pobiera je ponownie), komunikat „Wyczyszczono cache” / „Nie udało się
  wyczyścić całego cache”. Pytanie nie zamyka się przy utracie sesji (nie jest ekranem gry).
- **Gry wylogowanej platformy.** Po każdej zmianie instalacji i każdej nowej bibliotece (rewizja katalogu, synchronizacja
  Epic) wątek „ui-io” woła `titles_keep` (`network_titles_keep`) z identyfikatorami zainstalowanych gier. `game_lookup`
  sięga po `title_lookup` (`network_title_lookup`), gdy biblioteka nie zna gry (bez czasu gry — brak danych ≠ zero);
  `UiGameDetail.kept_title`. Karuzela Start „Ostatnio grane/Zainstalowane” powstaje z tabeli instalacji także bez
  biblioteki (nikt niezalogowany); szczegóły zainstalowanej gry otwierają się bez konta.
- **Bramka uruchomienia.** `UiModel.accounts_known` (bit `PROVIDER_*`: Steam znany, Epic `ui_epic_known` — zalogowany,
  ponowne łączenie albo przywracanie sesji; bez konta Epic w buildzie nie pyta). „Graj” gry, której platforma nie jest
  znana (`app_shell_sign_in_needed` = `network_launch_sign_in`): pytanie `APP_CONFIRM_SIGN_IN` „Zaloguj się do Steam /
  Epic Games”, przycisk „Zaloguj się” otwiera Konto Steam (`NAV_LOGIN`) albo Konto Epic Games (`NAV_EPIC`); nic się nie
  uruchamia. Bez żadnej biblioteki to samo pytanie daje krzyżyk na grze z karuzeli Start. Most odrzuca też samo
  `UI_INTENT_PLAY` i start z kafelka (`launch_auto`) z komunikatem „Zaloguj się do …, aby uruchomić tę grę”. Szczegóły
  pokazują wtedy „Zaloguj się do Steam, aby grać.”.
- **Kafelek gry w szczegółach.** Stan z `tile_status` (wątek „ui-io”, `psfwd_tile_status` z SMP; tylko gry zainstalowane,
  raz na grę i po każdej operacji kafelka): `UiGameDetail.tile` (`UI_TILE_*`), wiersz „Kafelek: na ekranie głównym /
  czeka na ShadowMountPlus / zainstalowany (ShadowMountPlus nie odpowiada) / konflikt ID / do wyczyszczenia / usunięty przez
  Ciebie / brak”. Jeden wiersz menu: „Usuń kafelek…” (z pytaniem `APP_CONFIRM_TILE_REMOVE`, `UI_INTENT_TILE_REMOVE` →
  `tile_remove` = `psfwd_tile_remove_user`, wymaga `/data`), gdy kafelek jest (`ui_tile_present`), inaczej „Utwórz
  kafelek”; wartość wiersza = krótki stan. `tile_create(…, user)`: 1 dla „Utwórz kafelek” (glue kasuje wcześniej
  rezygnację `psfwd_tile_optout_set(appid, 0)`), 0 dla „Kafelek gry po instalacji” (rezygnacja → `ECANCELED`, bez
  komunikatu). Komunikaty: „Usunięto kafelek.”, „Kafelek był już usunięty.”, „Nie udało się usunąć kafelka.”.
- **„Język gry” w „Profil gry”** (`APP_GP_LANGUAGE`, ostatni wiersz, 10 wierszy): języki gry z `game_languages`
  (`game_launch_languages`, wątek „ui-io”, z `app_languages` = `download_app_languages`), wyliczenie na wątku UI jak przy
  starcie (`steamworks_language_effective`: wybór profilu, inaczej Ustawienia → Język gier, inaczej język konsoli; gra go nie
  ma → angielski → jej pierwszy). Wartość: „Automatycznie (angielski)”, „francuski”, „angielski (wybrano: polski)”; notka
  „polski niedostępny — angielski”. Krzyżyk otwiera listę (`NAV_PICK`, `APP_PICK_LANGUAGE`: Automatycznie + języki gry,
  wszystkie przy nieznanej liście), strzałki przełączają, kwadrat = Automatycznie (`UI_PFIELD_LANGUAGE`; spoza listy →
  `EINVAL`). Zapis edytora przez `game_launch_profile_edit`; zmiana zapisanego języka → `language_changed`
  (`download_game_language_changed`). Nazwy języków: `UiModel.language_names` (wypełniane raz przez most).
- Znak „→” nie ma glifu w atlasie — teksty używają przecinka/„—” (poprawiony też opis kroku Cloud na ekranie startu).
- Testy hosta: `tests.test_ui_bridge` (`disk_covers`, także pod TSan; glue `ui_bridge_net` z nowymi zaślepkami),
  `tests.test_app_shell` 80–82, `tests.test_ui_screens` (nowe wzorce `settings-covers`, `confirm-cache`, `details-tile`,
  `confirm-tile`, `details-signed-out`, `confirm-sign-in`, `game-profile-language`, `pick-language`; zmienione
  `settings*` i ekrany „Profil gry” — dłuższe listy; PNG przejrzane 2026-10-28). Próby na PS5 — niewykonane.

## Status kont w pasku górnym, skrót wyjścia z gry (B2, B4 — 2026-10-29, tylko host)

**B2 — plakietki kont.** Zamiast jednej kropki z łącznym stanem pasek górny (`top_bar`, `src/ui_screens.c`) pokazuje od
prawej krawędzi plakietkę Steam i plakietkę Epic Games (Steam czytany pierwszy, Epic przy krawędzi): logo platformy
`ui_provider_logo` 30 px (styl MONO, jak zakładki), kropka stanu 6 px w prawym dolnym rogu logo (z wycięciem 2 px w kolorze
tła) i krótki tekst. Dalej w lewo, jak dotąd: pobieranie z pierścieniem postępu i „Podłącz kontroler”.

| Plakietka (`UI_BADGE_*`) | Steam (`UiModel.account`) | Epic (`UiModel.epic`) | Kropka | Tekst |
| --- | --- | --- | --- | --- |
| `ONLINE` | `UI_ACCOUNT_READY` | `SIGNED_IN` (także w trakcie synchronizacji) | zielona | „Online” |
| `OFFLINE` | `RECONNECTING` (stan 7: zapisana sesja, biblioteka z dysku) | `RECONNECTING` | żółta | „Offline” |
| `CONNECTING` | `CONNECTING` | `WAITING`, `CONNECTING`, faza `RESTORE` (przywracanie sesji) | żółta | „Łączenie…” |
| `LOGOUT` | `LOGOUT_PENDING` | faza `LOGOUT` | żółta | „Wylogowywanie…” |
| `ERROR` | `ERROR` | `INVALID`, `FAILED` | czerwona | „Błąd” |
| `SIGNED_OUT` | `SIGNED_OUT` (i wartości spoza zakresu) | pozostałe (`SIGNED_OUT`, `DENIED`, `CANCELLED`, `EXPIRED`) | szara | „Wylogowano” |

Funkcja czysta `ui_scr_account_badge(model, provider)` (`src/ui_screens_internal.h`) zwraca plakietkę albo
`UI_BADGE_HIDDEN`; teksty `ui_scr_badge_text`. Kafelek „Konta”, wiersz menu i `accounts_state` bez zmian.

**Decyzja: platforma nigdy tu nieużywana jest ukryta.** Plakietka znika, gdy (a) build nie ma konta Epic
(`epic.feature != UI_FEATURE_READY`) albo (b) platforma jest wylogowana i biblioteka nie ma jej gier
(`UiModel.providers`, bit `PROVIDER_*`; 0 = biblioteka jeszcze nieznana). Konsola tylko z Epic nie pokazuje stale „Steam
Wylogowano” (zasada niezależności dostawców), konsola tylko ze Steam — „Epic Wylogowano”. Wylogowana platforma, której
gry zostały w bibliotece (zainstalowane gry, tytuły zachowane po wylogowaniu), zostaje widoczna z „Wylogowano” — gracz
widzi, że jej gry wymagają zalogowania. Gdy ukrycie zostawiłoby pusty róg (świeża konsola, nikt nie zalogowany, pusta
biblioteka), widać wszystkie dostępne platformy z „Wylogowano”. Model UI nie ma trwałej informacji „kiedyś logowano”,
więc biblioteka jest jej przybliżeniem; logowanie do nowej platformy i tak prowadzi przez „Konta”.

Szerokość: dwie plakietki „Offline · Wylogowywanie…” ≈ 400 px; z pobieraniem i „Podłącz kontroler” prawa strona kończy
się ok. x = 870, tytuł „PS5 PC GAME LAUNCHER · Szczegóły gry” do x ≈ 660 — bez nakładania (widoki `topbar-*`).

Wariant GPU (`draw_vk`) bez zmian: plakietka to tylko `dl_circle` i `ui_provider_logo` (koła, kapsuły, łuki — kształty
już obsługiwane przez `batch.frag.glsl` i rysowane na GPU w zakładkach platform), bez nowej tekstury ani kształtu.

Testy (`tests/test_ui_screens.py`): `test_b2_top_bar_badges_per_platform` (tryb harnessu `badges`: tabela wszystkich
`UI_ACCOUNT_*` i `UI_EPIC_*`, fazy `RESTORE`/`SYNC`/`LOGOUT`, ukrywanie i przypadek „nikt”, argumenty spoza zakresu,
teksty bez brakujących glifów; piksele: tylko Epic = jedna plakietka przy krawędzi, oba wylogowane = dwie) i nowe widoki
`topbar-steam-online-epic-offline` (biblioteka), `topbar-epic-only` (Start), `topbar-signed-out` (bez pada),
`topbar-error-connecting` (Pomoc), `topbar-offline-logout` (szczegóły, bez pada). Zmieniają się wzorce wszystkich
widoków z paskiem górnym (logo Steam w miejscu kropki) — do przeglądu i aktualizacji w bramce.

**B4 — skrót wyjścia z gry.** Pomoc ma 10. wiersz „W grze” (ikony Options + Create; opis: przytrzymanie ok. 1 s zamyka
grę i wraca do aplikacji) — panel do y = 930 mieści 10 wierszy po 60 px od y = 326. Ekran uruchamiania pokazuje pod
przyciskiem (y ≈ 878–904) ikony Options + Create i „Przytrzymaj ok. 1 s w grze, aby ją zamknąć i wrócić do aplikacji.”,
gdy start trwa (przygotowanie, Cloud, oczekiwanie), a nie przy błędzie ani przy wyniku sesji. Skrót obsługuje runtime
(łatka `pw_hid_ps5`, [GAME_PAD.md](GAME_PAD.md)); aplikacja tylko informuje. Test
`test_b4_way_back_from_a_game_in_help_and_launch` sprawdza piksele: ikony 10. wiersza w panelu i nic pod panelem, ikony
i tekst podpowiedzi w `launch-waiting`/`launch-progress`, pusty obszar w `launch-result` (bez dosłownego tekstu wiersza —
jego treść może się zmienić).

Do próby PS5: oba konta online; Steam offline (bez sieci przy starcie) — „Offline”; wylogowanie Epic przy grach Epic
w bibliotece — „Wylogowano”; konsola bez gier Epic — brak plakietki Epic; Pomoc — wiersz „W grze”; start gry —
podpowiedź na ekranie uruchamiania.

## Język aplikacji (i18n, 2026-11-02)

- **Ustawienia → „Język aplikacji / App language”** (ostatni wiersz listy; etykieta dwujęzyczna, żeby znalazła ją osoba
  nieznająca bieżącego języka): **Systemowy (…)** / **Polski** / **English**, intencja `UI_INTENT_PREF_APP_LANGUAGE`, krzyżyk
  i ← → zmieniają wartość. Cały ekran zmienia się od następnej klatki, bez restartu (renderer sam wykrywa zmienione teksty —
  bez unieważniania); zapis w tle w `ui-lang.txt`. Nie zmienia „Języka gier” ani „Języka gry” w profilu.
- Wszystkie ekrany UI 2.0, renderer zapasowy UI 1.0, strona LAN GOG i powiadomienia payloadów konsoli mają tłumaczenie
  angielskie (katalog `lang/*.lang`); teksty z wątków roboczych przychodzą do ekranów jako kody (`docs/I18N.md` §9).
- Wzorce: 149 polskich widoków bez zmian + 39 widoków `<widok>-en` (lista i przegląd: `docs/I18N.md` §10).
- Do próby PS5: `docs/I18N.md` §11.

## Dźwięki interfejsu i wersja (2026-11-02, wersja 1.0.0)

- **Ustawienia → „Dźwięki interfejsu”** (po wierszu „Język aplikacji”): **Włączone** (domyślnie) / **Wyłączone**
  (`ui-prefs.bin` v6, intencja `UI_INTENT_PREF_SOUNDS`). Tyknięcie przy ruchu kursora i dwa tony przy zmianie zakładki
  biblioteki lub szczegółów gry: [UI_SOUNDS.md](UI_SOUNDS.md).
- **Ustawienia → „Wersja aplikacji”** (ostatni wiersz): `1.0.0 (build …)`, tylko informacja — bez ✕ i ←/→ w podpowiedziach
  ([VERSIONING.md](VERSIONING.md)).
- Ustawienia mają teraz 17 wierszy (19 z kontem GOG i czyszczeniem danych; limit `APP_MENU_MAX` 24). Nowe wzorce:
  `settings-sounds`, `settings-version`; widoki Ustawień zmieniły się tylko długością paska przewijania.
