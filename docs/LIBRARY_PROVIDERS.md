# Pozycja 66 — zbiorcza biblioteka i logo platform

[English version](en/LIBRARY_PROVIDERS.md)

Projekt: `docs/research/DESIGN_H.md` §2 (decyzje §0a są ostateczne). Implementacja: 2026-10-26, noc
(`docs/NIGHT_PLAN_2026-10-26.md`, krok 6). Odbiór: `docs/LIBRARY_PROVIDERS_VERIFICATION.md`.

## Cel

Jedna biblioteka dla wszystkich platform (Steam, Epic Games, GOG, instalacje lokalne). Każda gra ma przy sobie logo
swojej platformy, a gdy biblioteka obejmuje co najmniej dwie platformy, pojawiają się zakładki filtrujące po platformie.
Dla użytkownika samego Steam zmienia się tylko jedno: na okładkach i w szczegółach widać logo Steam.

## Scalanie — `src/library_merge.c`

- Każdy dostawca oddaje swoje gry jako `ContractApp` z identyfikatorem otagowanym dostawcą (4 górne bity,
  `game_id.h`). Biblioteka zbiorcza to jedna tablica rosnąca po tym identyfikatorze. Część każdego dostawcy jest więc
  jednym ciągłym zakresem: najpierw Steam, potem Epic, GOG i lokalne. `library_merge_range` znajduje go
  wyszukiwaniem binarnym. `LibraryIndex` działa na tej tablicy bez zmian.
- `library_merge(parts, …)` przyjmuje części w dowolnej kolejności. Każdy dostawca może wystąpić najwyżej raz, a
  każda część musi być rosnąca i zawierać wyłącznie identyfikatory tego dostawcy. Niepoprawna część daje `EINVAL`
  i nic nie zwraca.
- **Duplikaty** są usuwane tylko w obrębie dostawcy (ten sam identyfikator). Ta sama gra na Steam i w Epic to
  **dwa wpisy** (decyzja §0a.1). Licznik usuniętych powtórzeń trafia do `stats->duplicates`.
- **Limity:** Epic ma najwyżej 5 000 pozycji (`LIBRARY_EPIC_MAX`), pozostali dostawcy po 20 000, a łącznie można mieć
  20 000 pozycji (`CONTRACT_MAX_LIBRARY_GAMES`, bez zmian). Nadmiar jest odrzucany jawnie: zostają najniższe
  identyfikatory, w kolejności dostawców Steam → Epic → GOG → lokalne, a liczbę odrzuconych pokazuje
  `stats->dropped` / `NetworkStatus.library_dropped`. Nic nie znika po cichu.
- Statystyki scalenia: liczby wg typu, brakujące nazwy, czas gry (znany/zero/brak), wpisy i gry (`app_type 0`) per
  dostawca oraz maska dostawców obecnych w bibliotece.

## Klient sieci — `network_client.c`

- `owned_apps` jest teraz biblioteką zbiorczą. Nowa część jednego dostawcy zastępuje jego zakres, a zakresy innych
  dostawców są do niej dołączane. Scalanie odbywa się pod blokadą (to tylko kopiowanie), budowa indeksu poza nią.
  Licznik `catalog_epoch` wykrywa zmianę biblioteki w międzyczasie i wtedy scalanie powtarza się przed zatwierdzeniem.
- **Steam bez innych dostawców** (stan dzisiejszy) idzie ścieżką bez kopiowania: tablica Steam staje się biblioteką
  tak jak wcześniej. Budżet pamięci i zachowanie są takie same jak przed zmianą.
- `network_catalog_attach(c, provider, apps, count)` dołącza, zastępuje albo usuwa (`NULL, 0`) część innego
  dostawcy w zatwierdzonej bibliotece zalogowanego konta. To punkt wpięcia dla Epic A (krok 7). Część Steam
  przychodzi z wątku konta, więc `attach` jej nie przyjmuje.
- **Pełne części innych dostawców są przechowywane** (`parts[]`, przegląd 2026-10-26). Każde scalenie zaczyna się
  od pełnej części Epic/GOG/lokalnej, a nie od jej zakresu w bibliotece. Dzięki temu pozycje odrzucone ponad limit
  20 000 wracają, gdy Steam zwolni miejsce, a `library_dropped` jest zawsze dokładne. Wcześniej taka pozycja
  znikała do czasu ponownego `attach`. Koszt: kopia części Epic, najwyżej 5 000 rekordów (ok. 1,6 MiB). Część Steam
  jest brana z biblioteki, bo Steam jest pierwszy w kolejności i limit łączny go nie obcina.
- `attach` nie zmienia stanu odświeżania Steam (`refresh_state`, `licenses_failure`, `licenses_error`).
  Odświeżanie w toku i komunikat o błędzie zostają takie, jakie były.
- Steam bez innych dostawców (ścieżka bez kopiowania) odrzuca AppID ≥ 2^28 (`EINVAL`), tak samo jak scalanie.
  Taki identyfikator nie jest identyfikatorem gry i nie może trafić do zakładki innej platformy.
  `steam_catalog.c` i tak pomija takie AppID.
- `network_catalog_set_providers(c, mask)` wybiera platformy w widoku katalogu (zakładki platform). Nowa
  biblioteka przywraca `LIBRARY_PROVIDERS_ALL`.
- `network_catalog_set_view(c, filter, mask)` (O14, 1.4.4) ustawia filtr typu i maskę platform jednym wywołaniem.
  Gdy zmiana zakładki zmienia oba (np. Steam → „DLC i inne”), wybór jest liczony raz, a nie dwa razy. Wynik jest
  taki sam jak `set_filter`, a potem `set_providers`: ta sama kolejność, strona wraca do 0 tylko przy zmianie.
  Pomiar na 20 000 pozycjach jest w `tests/test_network_catalog.py`.
- `NetworkStatus` dostał pola `library_providers`, `catalog_providers`, `provider_games[]` i `library_dropped`.
- `LibraryIndex`: funkcja `library_index_select_providers(…, mask, …)` przyjmuje maskę dostawców. Maska
  „wszyscy” nie filtruje niczego, także identyfikatorów spoza znanych dostawców, więc dawne zachowanie zostaje.

## Zakładki platform — `ui_model.h`, `app_shell.c`, `ui_bridge.c`, `ui_screens.c`

- Nowe zakładki to `UI_TAB_STEAM`, `UI_TAB_EPIC`, `UI_TAB_GOG` i `UI_TAB_LOCAL`, z wartościami po `UI_TAB_OTHER`.
  Dotychczasowe wartości się nie zmieniły. Kolejność na ekranie (`ui_tab_order`): **Wszystkie | Zainstalowane |
  Ulubione | Steam | Epic | GOG | Lokalne | DLC i inne**. „DLC i inne” od 2026-10-30 domyślnie ukryta (Ustawienia → „Pokaż
  zakładkę DLC i inne”, `ui-prefs.bin` v5 bit 2 bajtu 19); ukrycie otwartej zakładki przenosi do „Wszystkie”.
- **Decyzja nocy (odstępstwo od §2):** zakładki platform widać dopiero, gdy biblioteka obejmuje **co najmniej dwie**
  platformy (`ui_tab_visible`). Przy jednej platformie taka zakładka powtarzałaby „Wszystkie”. Dlatego
  użytkownik samego Steam widzi te same zakładki co wcześniej. L1/R1 (`ui_tab_step`) pomijają zakładki ukryte. Jeśli
  platforma bieżącej zakładki zniknie z biblioteki, mostek wraca do „Wszystkie”. Intencja zakładki niewidocznej
  kończy się `EINVAL`.
- Zakładka platformy pokazuje **gry** tej platformy (`app_type 0`, jak „Wszystkie”). DLC i inne pozycje wszystkich
  platform są w „DLC i inne”. Licznik zakładki to `provider_games[p]`.
- Mostek ustawia platformy operacją `UiBridgeOps.catalog_providers` (opcjonalną) razem z filtrem typu. Bez tej
  operacji zakładki platform się nie pojawiają (`m->providers = 0`). Opcjonalna `catalog_select` (O14) robi oba kroki
  naraz i wtedy zastępuje obie operacje; mostek konsoli (`ui_bridge_net.c`) jej używa.
- Zakładka platformy ma przed etykietą logo platformy (30 px, styl odwrócony; na zakładce wybranej styl
  podstawowy). Pusta zakładka platformy pokazuje komunikat „Brak gier tej platformy”.

## Logo platform — `ui_icons.c`

- Logo to własne, uproszczone kształty wektorowe rysowane listą poleceń, w jednym kolorze motywu. Nie są to bitmapy
  znaków towarowych:
  - Steam: duże koło z tłokiem połączone z małym kołem,
  - Epic: tarcza z literą „E”,
  - GOG: romb z literą „G”,
  - instalacja lokalna: dysk z piastą i ramieniem.
- API: `ui_provider_logo(dl, provider, x, y, size, style)` (krążek + znak, style jak ikony przycisków) oraz
  `ui_provider_badge(dl, provider, x, y, size)` (odznaka okładki: jasny znak na półprzezroczystym ciemnym krążku z
  delikatną obwódką, czytelna na jasnych i ciemnych okładkach). Do tego `ui_provider_id` i `ui_provider_label`
  („Steam”, „Epic Games”, „GOG”, „Instalacja lokalna”).
- **Odstępstwo od §2:** logo nie należy do `UiIcon`, bo `UiIcon` to znaki przycisków DualSense z paska podpowiedzi i
  pomocy. Dzięki temu goldeny ikon przycisków się nie zmieniły. Logo ma osobną scenę goldenową `provider-logos`.
- **Rozmieszczenie (odstępstwo od §2):** odznaka 36 px (wysokość odznaki stanu instalacji, znak ok. 29 px) stoi
  w **lewym dolnym** rogu okładki w siatce i karuzeli. Lewy górny róg zajmuje odznaka stanu („Zainstalowano”), a
  obie nie mieszczą się obok siebie na karcie 228 px. Gdy widać pasek postępu, odznaka podnosi się nad niego.
  W szczegółach gry logo 28 px i nazwa platformy stoją nad tytułem. Logo widać przy **każdej** grze, także
  przy samym Steam (decyzja użytkownika: „logo platformy przy każdej grze”).

## Cache per dostawca

- **Metadane** (`metadata_cache.c`): Steam zostaje przy `metadata.bin` (format bajt w bajt bez zmian). Pozostali
  dostawcy zapisują `metadata-<klucz>.bin` (`metadata-epic.bin`, …). W polu właściciela nagłówka jest klucz dostawcy,
  a konto (Epic: 32 małe cyfry szesnastkowe, GOG: 1–20 cyfr, lokalne: `local`) zajmuje 32 bajty nagłówka od offsetu
  160, które w plikach Steam są zerami. Każdy identyfikator w pliku musi należeć do dostawcy. Plik Steam
  skopiowany pod nazwę Epic traktujemy jako dane innego konta (wynik 2) i nigdy go nie wczytujemy. API:
  `metadata_cache_{load,save,clear}_provider`, a dotychczasowe funkcje obsługują Steam.
- **Okładki** (`cover_cache.c`): **odstępstwo od §2** („pole provider i owner_hash per wpis w indeksie”). Każdy
  dostawca dostaje **własny komplet plików** z przedrostkiem `<klucz>-` (`epic-cover-index.bin`,
  `epic-cover-007.bin`, `epic-cover-large-…`, `epic-cover-hero-…`). Komplet ma własny limit, LRU i właściciela. Pliki
  Steam pozostają bez zmian, więc nie trzeba wersji indeksu, migracji ani unieważniania. Dostawcę wskazują bity
  identyfikatora gry, a API się nie zmieniło. Klucz właściciela: Steam SHA-256(SteamID) jak dotąd, pozostali
  SHA-256(`<klucz>:` + konto), zgodnie z §3 („SHA-256(`epic:` + accountId)”). `cover_cache_clear_provider` czyści
  tylko pliki jednego dostawcy, a `cover_cache_clear` wyłącznie pliki Steam. **Od 2026-10-28** okładki to dane publiczne:
  wylogowanie ich nie czyści, odczyt nie wymaga konta, a nowe indeksy mają klucz SHA-256(`<klucz>:public`).
  Szczegóły: [GAME_COVERS.md](GAME_COVERS.md), „Okładki na dysku”.
- Ulubione i wybory okładek są kluczowane otagowanym identyfikatorem (dla Steam nic się nie zmieniło).
- Koszt dysku: komplet okładek jednego dostawcy zajmuje najwyżej ok. 230 MiB (1024 miniatury po 194 496 B, 24 duże
  okładki, 8 teł). Do 2026-10-27 miniatur było 256 (pozycja 3 nocy 2026-10-27: okładki biblioteki Epic z 518 grami
  urywały się ok. litery K) — indeks 256 miniatur z wcześniejszych wersji jest czytany (pliki slotów bez zmian) i przy
  następnym zapisie poszerzany do 1024 (`COVER_DISK_SLOTS_V1`).

## Cache metadanych — walidacja (przegląd 2026-10-26)

- Plik `metadata-epic.bin` przyjmuje najwyżej `LIBRARY_EPIC_MAX` (5 000) pozycji, zarówno przy zapisie, jak
  i przy odczycie.
- `metadata.bin` (Steam) przyjmuje tylko AppID < 2^28 (`game_id_steam_appid`). Starszy plik z większym AppID
  zostałby odrzucony jako nieprawidłowy i odbudowany przy synchronizacji. W praktyce takich AppID nie ma.

## Prywatność i diagnostyka

Nie dodano nowych logów. Moduł scalania nie loguje niczego, a odrzucone pozycje są widoczne tylko jako licznik
w statusie. Konta Epic i GOG trafiają do nagłówków plików prywatnych (0600), nigdy do diagnostyki.

## Otwarte (dla kroków 7–8)

Stan po Epic A (2026-10-26, `docs/EPIC_ACCOUNT.md`): bufory właściciela okładek przyjmują konto Epic (właściciel per
dostawca z `ProviderOps.artwork_owner`, 65 B); część Epic jest dołączana ponownie przez wątek konta Epic, gdy po
wylogowaniu/resynchronizacji Steam zniknie z katalogu (`NetworkStatus.library_parts`). Etykieta „Steam Cloud” w
szczegółach gry Epic zostaje do Epic B.


- Bufory właściciela w `network_client` (`auth_steam_id`, `metadata_owner`, `cover_owner`: 21 B) zmieszczą konto
  Epic dopiero po rozszerzeniu w Epic A (ryzyko opisane już w DESIGN_H §1.5).
- Wylogowanie Steam i nowa synchronizacja „od zera” (`clear_owned_locked`) usuwają też części innych dostawców
  z biblioteki w RAM, razem z przechowywanymi częściami `parts[]`. Epic A musi je wtedy dołączyć ponownie (`network_catalog_attach`) albo wydzielić
  czyszczenie per dostawca. Dziś nie ma to skutków, bo Steam jest jedynym dostawcą.
- Etykieta „Steam Cloud” w szczegółach gry Epic zmieni się razem z Cloud Epic (krok 8).


## Biblioteki z cache i gra offline (2026-10-26, decyzja użytkownika)

- **Bez automatycznej synchronizacji.** Po starcie aplikacja pokazuje zapisane biblioteki Steam i Epic (cache na dysku)
  i nie synchronizuje ich sama. Synchronizacja tylko ręcznie („Odśwież bibliotekę” / „Synchronizuj bibliotekę”), przy
  pierwszym logowaniu (QR/kod) albo gdy cache nie istnieje. Odnowienie sesji/tokenu działa w tle i nie blokuje UI.
  Ustawienie **„Synchronizuj biblioteki przy starcie”** (Ustawienia, domyślnie wyłączone; pozycja 7 nocy 2026-10-27,
  `ui-prefs.bin` v3, bajt 19) — patrz niżej.
- **Steam offline.** Sesja z zapisanym tokenem, której nie da się odnowić (brak sieci), zostaje w stanie 7
  („łączenie ponownie”): SteamID z tokenu jest znany, biblioteka z cache jest dostępna, ponowienia 5/10/20 s, potem co
  60 s bez końca, dopóki Steam nie odrzuci tokenu (stan 8). Licencja z zapisanej listy (`network_owns_app_live` = -2)
  otwiera start gry (`GameLaunchReport.licence_cached`); dane startowe z ostatniego udanego startu online
  (`<gra>/.ps5steam/appinfo.bin`, `appinfo_cached`). Ryzyko: zwrot/koniec darmowego weekendu widać dopiero po ręcznej
  synchronizacji.
- **Epic offline.** Bez sesji Epic gra startuje bez słów logowania (`-AUTH_PASSWORD` itd., jak Legendary `--offline`),
  także gdy Epic nie wyda kodu wymiany (`epic_offline`; ekran startu: „Bez połączenia z Epic: gra uruchomiona offline
  (część gier wymaga logowania)”). Gry z tokenem własności (`-epicovt`) offline startują bez niego — mogą odmówić.
- **Chmura przed grą offline.** Błąd transportu / brak zalogowania (`UiCloud.offline`) nie zatrzymuje startu: krok
  „pominięte (brak połączenia)”, notatka „Brak połączenia — zapisy w chmurze nie zostały zsynchronizowane.”; wysyłanie po
  sesji trafia do istniejącej listy oczekujących (`cloud-pending.bin`).
- **Szybsza synchronizacja Epic.** 8 połączeń katalogu; katalog przyrostowy: `epic-catalog.bin` (prywatny katalog,
  rekordy z datą odpowiedzi) — znane pozycje (≤ 30 dni) bez zapytań, pobierane tylko nowe/stare/bez odpowiedzi
  (mody nie są zapisywane i są pytane ponownie). Plik usuwany przy wylogowaniu z Epic.

## Bez konta Steam — żaden dostawca nie jest wymagany (pozycja 15, noc 2026-10-27)

Wymóg użytkownika: aplikacja działa w pełni z jednym kontem (np. tylko Epic) — wiele kont istnieje po to, żeby żadna
platforma nie była obowiązkowa.

- **Katalog bez Steam** (`network_client.c`). Część innego dostawcy (`network_catalog_attach`) nie czeka już na katalog
  Steam: bez zatwierdzonego katalogu sama staje się katalogiem (z pozostałymi zapisanymi częściami). Flaga
  `steam_committed` (w statusie `NetworkStatus.steam_catalog`) mówi, czy część Steam jest w katalogu. Katalog jest gotowy
  (`catalog_ready_locked`), gdy konto Steam jest znane (3 albo 7 z właścicielem) **albo** katalog nie ma części Steam.
- **Wylogowanie jednego nie usuwa drugiego.** Wylogowanie Steam (`wipe_account_locked`), sesja odrzucona (8,
  `library_auth_locked`), nowy QR / anulowanie (`cancel_locked`) usuwają tylko część Steam (`steam_clear_locked`), części
  innych dostawców zostają i są od razu zatwierdzane jako katalog (`parts_commit_locked`). Stan Steam, który nie jest
  „znany” (np. 9 po błędzie), zdejmuje część Steam (`steam_drop_locked` w `native_publish_locked`); po powrocie konta
  biblioteka Steam wraca z dysku (`load_metadata`, także po trybie 16 „Ponów połączenie”). Pliki cache Steam przy
  wylogowaniu Steam: tylko `metadata.bin` i `cover-*` (okładki `epic-cover-*` zostają; test `test_native_adapter`).
  Wylogowanie Epic bez Steam: brak katalogu (stan „niezalogowano”, nie „pusta biblioteka”).
- **Okładki bez Steam.** Właściciel okładek Steam = konto Steam znane (3 lub 7: okładki z dysku offline); okładki
  innego dostawcy wymagają tylko jego własnego właściciela (`ProviderOps.artwork_owner`), nie konta Steam
  (`job_owner_locked`, `cover_allowed_locked`). Zmiana konta Epic czyści okładki w RAM (klucz `cover_others`).
- **UI.** `network_steam_known`, `network_library_usable`, `network_library_owner` (`network_client.h`) — wspólne reguły
  dla mostu i kontrolera: ulubione i sloty okładek mają klucz konta Steam albo `NETWORK_LIBRARY_OTHERS` („providers”) dla
  biblioteki bez Steam. Zalogowane Epic bez części w bibliotece (pierwsza synchronizacja) = biblioteka „Wczytywanie”.
  Operacje sieciowe zależą od dostawcy gry (`provider_online` w `ui_bridge.c`): Steam — stan 3, Epic — zalogowany
  (wysyłanie zapisów po sesji, oczekujące wysyłki, wybór okładki). Start z kafelka (`net_launch_auto`): gra Steam, gdy
  konto znane (3 z kontem kolejki albo 7), gra innego dostawcy, gdy biblioteka ją zawiera.
- **Ekran „Konta”** (`NAV_ACCOUNTS`, kafelek Start i pozycja menu): Konto Steam / Konto Epic Games ze stanem. Biblioteka
  bez żadnego konta prowadzi do „Konta”, nie do kodu QR Steam (ekran legacy bez zmian). „Odśwież bibliotekę”
  synchronizuje każde zalogowane konto (Steam przez sieć, Epic — `UI_EPIC_CMD_SYNC`); offline: komunikat „brak połączenia”.
  Od 2026-10-30: „Synchronizuj biblioteki…” (to samo + przejście do „Konta”, gdzie wiersz każdego konta pokazuje
  synchronizację), a Konto Steam ma wiersz „Synchronizuj bibliotekę” ze stanem — [STEAM_LIBRARY_SYNC.md](STEAM_LIBRARY_SYNC.md).
- Testy: `test_network_catalog` (tylko Epic, oba, 7, 9, wylogowanie Steam, anulowanie QR, wylogowanie Epic),
  `test_native_adapter` (okładki offline z dysku w stanie 7, okładki dostawcy bez konta Steam, okładki Epic po wylogowaniu
  Steam), `test_epic_account` (Epic bez Steam: biblioteka, okładki, start offline, wylogowanie), `test_ui_bridge`
  (scenariusz `providers`, auto-start z kafelka), `test_app_shell` (scenariusze 76–78), `test_ui_screens` (`accounts`,
  `accounts-epic`, `start-epic-only`).

## Liczniki zakładek, okładki ponad limit, synchronizacja przy starcie (noc 2026-10-27, pozycje 2, 3, 7)

- **Liczniki zakładek** (`ui_screens.c`, `draw_library`): każda zakładka ma liczbę pozycji z `UiModel.tab_counts`
  („Wszystkie 567”, „Steam 49”, „Epic 518” — gry, `app_type 0`, jak filtr typu tych zakładek; „DLC i inne” — reszta;
  „Zainstalowane”, „Ulubione” — ich listy). Liczby dotyczą całej biblioteki, nie wyszukiwania; nieznana liczba
  (`UI_UNKNOWN`) = sama etykieta. Gdy wiersz się nie mieści, maleją odstępy, a potem znika etykieta sortowania (jest
  w menu opcji). Wyszukiwanie przeniosło się do nagłówka obok „Biblioteka”: „Szukaj: <tekst> · N wyników”.
- **Okładki Epic po restarcie** (`provider_epic.c`): po synchronizacji adresy `keyImages` trafiają do `epic-art.bin`
  (prywatny plik, powiązany z kontem przez SHA-256(„epic-art:” + accountId), CRC-32, adresy sprawdzane ponownie przy
  odczycie, ≤ 5 000 pozycji). Sesja odtworzona przy starcie (bez synchronizacji) dostaje adresy z pliku
  (`provider_epic_artwork_seed(dir, …)`), więc okładka, której nie ma w cache dysku, jest pobierana jak po
  synchronizacji. Wcześniej tabela po starcie nie miała adresów: widać było tylko okładki z cache (256), reszta zostawała
  pusta do ręcznej synchronizacji — to była właściwa przyczyna „okładek do litery K”. Uszkodzony plik albo plik innego
  konta nie dodaje adresów. Wylogowanie Epic usuwa plik (`provider_epic_artwork_forget`).
- Widoczne okładki są pobierane pierwsze (bez zmian: lista życzeń `ui_view_covers` — fokus, widoczne wiersze, potem
  strona niżej i wyżej).
- **„Synchronizuj biblioteki przy starcie”** (`app_shell.c`): ustawienie czytane raz, gdy wczytają się preferencje
  (zmiana działa od następnego uruchomienia). Włączone: Steam synchronizuje się raz, gdy jego sesja działa (stan 3, nigdy
  offline 7) i biblioteka Steam jest z dysku (wczytanie z sieci przy braku cache liczy się jako synchronizacja); Epic raz,
  gdy jest zalogowany i bezczynny, a w tym uruchomieniu jeszcze się nie synchronizował (`UI_EPIC_SYNC_NONE`). Konto, które
  łączy się później (np. po powrocie sieci), synchronizuje się wtedy. Wyłączone (domyślnie): bez zmian względem decyzji
  2026-10-26.
- Testy: `test_cover_cache` (1024 miniatury i LRU, biblioteka Epic 600 pozycji, migracja indeksu 256), `test_epic_account`
  (`test_restored_session_fetches_uncached_covers_without_a_sync`: okładka spoza cache po restarcie bez synchronizacji,
  plik uszkodzony; `epic-art.bin` usunięty przy wylogowaniu), `test_app_shell` (scenariusz 79), `test_ui_bridge`
  (`ui-prefs` v3: zapis, odczyt, migracja v1/v2, wersja 4 tylko do odczytu), `test_ui_screens` (`library-query`, wzorce).

## Tytuły zainstalowanych gier i wylogowany dostawca (2026-10-28)

Backlog: „Defekt: zainstalowane gry wylogowanego dostawcy bez nazw” (próba B6, `26b2e3cc0259`). Przyczyna: wylogowanie
czyści plik metadanych dostawcy, a nazwy zainstalowanych gier brały się wyłącznie z katalogu.

- **`titles.bin`** (`metadata_titles_load/save`, katalog prywatny, 0600, CRC). Przechowuje rekordy `appid`, `app_type`
  i nazwę zainstalowanych gier **każdego** dostawcy, rosnąco, najwyżej `METADATA_TITLES_MAX` = 1024. Bez czasu gry
  i bez wiązania z kontem — zainstalowane gry i tak leżą na dyskach konsoli. Wylogowanie i „Wyczyść cache” go nie
  usuwają. Dobór: tylko zainstalowane gry, nie cała biblioteka, żeby po wylogowaniu nie została lista posiadanych gier
  konta.
- **`network_titles_keep(library, appids, count)`** przyjmuje identyfikatory zainstalowanych gier z ostatniego skanu
  instalacji. Nazwa pochodzi z używalnego katalogu, a gdy dostawca jest wylogowany — z `titles.bin`. Gra bez znanej nazwy
  jest pomijana (bez wymyślonych nazw). Gry spoza listy (odinstalowane) wypadają. Plik zapisuje się tylko przy zmianie.
  Wywołanie: z wątku roboczego (IO), po każdym skanie instalacji i po każdej zmianie rewizji katalogu. Pierwsze wywołanie
  wczytuje plik.
- **`network_title_lookup(library, appid, out)`** — rekord do wyświetlenia (tylko RAM): 0 z katalogu, 2 z zachowanego
  tytułu (dostawca wylogowany; gra **nie** jest przez to „posiadana” — bramki licencji dalej używają
  `network_owns_app*`), 1 nieznany.
- **Uruchomienie:** `network_launch_sign_in(status, known_mask, appid)` zwraca −1, gdy konto platformy gry jest znane (Steam:
  `network_steam_known`; Epic: bit z `epic_account_known`). W przeciwnym razie zwraca `PROVIDER_*` platformy, do której
  trzeba się zalogować — UI pokazuje „Zaloguj się do Steam/Epic Games” i niczego nie uruchamia. Symetrycznie dla obu
  dostawców.
- **Okładki** takich gier pochodzą z dysku bez konta ([GAME_COVERS.md](GAME_COVERS.md), „Okładki na dysku”).
- Testy: `tests/test_network_catalog.py` (Steam wylogowany, Epic dalej; oba wylogowane; ponowny start z `titles.bin`;
  odinstalowanie; nieznana nazwa; bramka uruchomienia), `tests/test_epic_account.py`
  (`test_installed_title_cover_and_sign_in_gate_survive_logout_and_epic_cache_clear`), `tests/test_metadata_cache.py`
  (format, walidacja, uszkodzenie, usunięcie).

