# Czas gry — Steam i Epic Games (pozycja 8 planu nocnego 2026-10-27)

[English version](en/PLAYTIME.md)

Stan 2026-10-27 (noc, tylko host): **zaimplementowane i przetestowane na hoście**, bez prób na PS5.
Zasada jak w [STEAM_PLAYTIME.md](STEAM_PLAYTIME.md): brak danych ≠ 0, nie podstawiamy wartości, w logach i diagnostyce
tylko stałe kody i liczniki (bez tokenów, accountId, SteamID, appName, AppID i nazw gier).

## 1. Ograniczenie platformy: aplikacja nie działa w trakcie gry

`runtime_launch_start` przekazuje grę do prospero-win (`PPSA99995`) przez `sceLncUtilLaunchApp` /
`sceSystemServiceLaunchApp` / launcher psfwd; system **zamyka naszą aplikację** (kod `0x80940010` „w kolejce”,
[GAME_LAUNCH.md](GAME_LAUNCH.md) §2) i uruchamia nas ponownie dopiero po grze (łatka powrotu runtime albo Home).
W trakcie gry nie istnieje więc proces aplikacji z połączeniem CM ani HTTP. Wynika z tego:

- **Steam** liczy czas i pokazuje „w grze” tylko na żywo, dopóki sesja CM zgłasza grę (`ClientGamesPlayed`).
  Steam nie ma API do dopisania czasu po fakcie (ani CM, ani Web API). Zgłoszenie z aplikacji przed startem gry
  trwałoby do zamknięcia aplikacji (sekundy) — dlatego sesję w trakcie gry utrzymuje osobny **payload obecności** (§2).
- **Epic** przyjmuje sesje po fakcie (`PUT …/playtime/account/{id}` z czasem początku i końca) — to robimy.

## 2. Steam

W przypadku [Rodziny Steam](STEAM_FAMILY.md) w 1.5.1 jednorazowe żądanie `PSPRES2` ma 40 bajtów. Dodatkowe pola wiążą gracza i właściciela egzemplarza. Tylko ten drugi trafia do pola 12 (`owner_id`) zgłoszenia gry. Własne egzemplarze zachowują poniższy format. Przy własnej grze w emulacji offline blokada sesji wpływa na raportowanie czasu. Przy grze rodziny lub w Steam Online zatrzymuje start.

Przy egzemplarzu rodziny aplikacja czeka do 2 s, aż payload otworzy plik żądania i usunie go z katalogu. Gdy nikt nie odbierze żądania, aplikacja je usuwa i uruchamia grę bez zgłaszania obecności. Awaria przed odbiorem może pozostawić żądanie lub plik tymczasowy do kolejnego startu. Aplikacja usuwa oba przy starcie nawet bez dziennika uruchomienia. Raport problemu nie odczytuje tych plików.

### Co jest gotowe (host)

- `steam_native_games_played(SteamNative*, appid)` (`src/steam_native.c`): `CMsgClientGamesPlayed` przez
  **EMsg 5410** (`ClientGamesPlayedWithDataBlob`, jak `steam-user` 5.3.0 `gamesPlayed`): `games_played` (pole 1) =
  `[{game_id (2, fixed64) = AppID}]`; `appid 0` = pusta lista (koniec gry). Tylko przy zalogowanym CM (stan 3);
  offline (stan 7, wylogowany) nic nie jest wysyłane i nic nie trafia do kolejki — `STEAM_IO_PROTOCOL`, gra zapomniana.
  Po ponownym połączeniu (logon w `steam_native_reconnect`) bieżąca gra jest wysyłana ponownie. Wylogowanie/anulowanie
  zeruje stan; `ClientLogOff` kończy sesję po stronie Steam.
- `ClientPlayingSessionState` (**EMsg 9600**, `playing_blocked` pole 2) → `steam_native_playing_blocked()`: inna sesja
  konta gra (np. PC) — wtedy Steam tej sesji nie liczy.
- Testy: `tests/test_steam_session.py::test_games_played_reports_session_resends_after_reconnect_and_never_offline`
  (fałszywy CM: dokładne bajty 5410, odmowa offline, ponowienie po reconnect, pusta lista, 9600).

### Payload obecności — „w grze” i czas gry w trakcie gry (zaimplementowane 2026-10-27, host)

Proces w tle działający w czasie gry: **payload obecności** (`console/presence_payload.c` + logika
`src/steam_presence.c`), ELF dla elfldr **wbudowany w `eboot.bin`** (`build/presence_elf.h`, generowany przez
`scripts/native_app.py build`, więc `update` dostarcza go razem z aplikacją; nie przechodzi przez pldmgr — brak prefiksu
w `PLDMGR_OURS` i miejsca w limicie dwóch wersji). Ten sam kod sesji co aplikacja: `steam_native` + `steam_session_store`
(`session_store`/`private_store`, AES-256-GCM) w prywatnym katalogu `/data/ps5pcgamelauncher`.

**Aplikacja** (`game_launch_start`, hak `GameLaunchOps.presence` = `game_launch_presence_native`):

1. tuż przed `runtime_launch_start`, tylko gra Steam i tylko gdy `steamid()` ≠ 0 (zalogowane konto Steam); Epic — nigdy;
2. zatrzymuje ewentualny starszy payload (`presence.stop`, czeka do 4 s), zapisuje `presence.req` (32 B: magia `PSPRES1`,
   AppID, czas utworzenia i startu; 0600, zapis przez plik tymczasowy) i wysyła ELF do elfldr (`127.0.0.1:9021`, 3 s);
3. błąd (brak `/data`, brak wbudowanego ELF, elfldr nie słucha) **nigdy nie blokuje gry**: tylko `runtime.failed 854`
   (`1000·krok + errno`: 1 żądanie, 2 ELF, 3 wysyłka); żądanie jest wtedy usuwane;
4. start odrzucony przez system → `presence(0)`: usunięcie żądania i zatrzymanie payloadu;
5. powrót aplikacji (zadanie startowe `launch_recover` w `ui_bridge_net.c`) → `game_launch_presence_stop()`: flaga
   `presence.stop`, do 4 s na wylogowanie payloadu (`presence.run` znika), potem flagi usunięte.

**Payload** (`steam_presence_run`, pętla co 1 s):

1. czyta i usuwa `presence.req` (starsze niż 10 min / z przyszłości / nie-Steam → wyjście `END_BAD_REQUEST`);
2. **czeka na log sesji gry** (`/data/prospero-win/logs/session-0..7.log`: nagłówek `PW_REPORT/1 profile=steam-<appid>
   time=…`, czas od startu −5 s do +15 min) — loguje się do CM dopiero, gdy prospero-win uruchomił grę, czyli gdy nasza
   aplikacja jest już zamknięta: **nigdy dwie sesje CM konta naraz z tej konsoli**; brak logu przez 15 min → wyjście;
3. przywraca zapisaną sesję (`steam_native_restore`); brak sesji / wylogowanie w toku → wyjście (`END_NO_SESSION`);
4. w stanie 3 wysyła `games_played(appid)` raz na sesję CM; po zerwaniu i ponownym logowaniu (`steam_native_poll`:
   heartbeat, backoff 5/10/20/60 s) `steam_native` sam zgłasza grę ponownie, a gdy to się nie uda
   (`steam_native_playing_app` = 0) pętla zgłasza ją jeszcze raz;
5. koniec: log sesji z `PW_WINE64 session_end`/`exit`/`done` w ostatnich 8 KiB albo slot nadpisany/usunięty (sprawdzane co
   5 s), flaga `presence.stop` (aplikacja wróciła), **twardy limit 24 h**; wtedy `games_played(0)`, `ClientLogOff`
   (`steam_native_log_off` — **bez** usuwania zapisanej sesji), usunięcie `presence.run`, wyjście;
6. **offline:** jeśli pierwsze logowanie nie uda się w 240 s — ciche wyjście, nic nie trafia do kolejki (Steam nie ma API
   dopisania czasu po fakcie); po udanym logowaniu utrata sieci = dalsze ponawianie do końca gry;
7. token odrzucony przez Steam (stan 8) → wyjście (jak w aplikacji: sesja oznaczona do ponownego logowania).

`presence.run` (8 B, czas UTC) odświeżany co 30 s; starszy niż 90 s = payload nie działa (aplikacja nie czeka).

**Pamięć (budżet):** zarządzane bufory przez `memory_budget` z limitem minimalnym (64 MiB to tylko górny pułap); faktyczne
użycie: struktura `SteamNative` ≈ 10 KiB, bufor wiadomości CM rośnie tylko do rozmiaru odebranych ramek (w praktyce
pojedyncze KiB — payload nie pobiera licencji ani PICS poza tym, co Steam przyśle sam; twardy limit 8 MiB jak w aplikacji),
Mbed TLS ≈ 50–100 KiB sterty, stos 1 wątku. Oczekiwane łącznie < 1 MiB; ELF ≈ 0,6 MB. Licznik zarządzanej pamięci
po zakończeniu musi wracać do zera (`perf.released` w diagnostyce payloadu).

**Diagnostyka payloadu** (UDP 9022, ten sam build id co aplikacja): `steam.stage 901` żądanie, `902` log sesji
(wartość: numer slotu 0–7), `903` zalogowano (liczba logowań), `904` liczba zgłoszeń gry, `905` koniec (`1` gra
zakończona, `2` powrót aplikacji, `3` limit 24 h, `4` offline, `5` brak sesji, `6` token odrzucony, `7` gra nie
wystartowała, `8` złe żądanie); `steam.failed 906` (`1000` brak pamięci/katalogu, `2000+stan` magazynu sesji,
`3000+kod` pierwszego logowania). Aplikacja: `runtime.stage 854` (`1` payload wysłany, `0` nie wysłany, `2` brak sesji Steam,
`3` start odrzucony — żądanie wycofane, `4` payload zatrzymany po powrocie). Żadnych tokenów, SteamID, AppID ani nazw.

Testy (host): `tests/test_steam_presence.py` (pętla z fałszywą sesją i zegarem, żądanie, obserwacja logu, strona
aplikacji, statyczny test diagnostyki), `tests/test_steam_session.py::test_presence_payload_restores_reports_and_logs_off_keeping_the_saved_session`
(prawdziwy `steam_native` z fałszywym CM: przywrócenie, 5410, ponowne zgłoszenie po reconnect, pusta lista + 706, magazyn
zachowany), `tests/test_game_launch.py` (`test_steam_presence_*`: hak tylko dla Steam z sesją, nie dla Epic/bez sesji,
błąd nie blokuje startu, odrzucony start wycofuje żądanie).

**Znane ryzyka (do prób):** uprawnienia payloadu elfldr do `/data/ps5pcgamelauncher` (właściciel plików, liczba dowiązań
— przy odmowie `steam.failed 906` = `2004` i brak obecności, gra działa normalnie); czy elfldr przyjmuje drugi payload,
gdy aplikacja jest zamykana; czy Steam liczy czas z sesji bez „machine id” jak dla `steam-user`.

### Odświeżenie czasu Steam po sesji (B3, zrobione na hoście 2026-10-29 — do próby PS5)

Czas biblioteki Steam pochodzi z `Player.ClientGetLastPlayedTimes#1` (cała lista konta, `steam_catalog.c`). Od payloadu
obecności Steam zlicza sesję (próba 2026-10-27: „Steam pokazał sesję 2 min”), więc po powrocie z gry aplikacja czyta czas
sama, bez „Odśwież bibliotekę”:

1. `net_launch_recover` (`ui_bridge_net.c`, po `game_launch_finish`, nie przy `start-failed`) → dla gry Steam
   `network_playtime_after_session(appid, started_at)`; zapamiętane jest jedno żądanie (nowsza sesja zastępuje
   oczekujące): `min_last_played = started_at − 300`, termin pierwszego odczytu **+10 s**, wygaśnięcie po **10 min**.
2. `network_login_tick` (`network_client.c`) zgłasza wywołanie natywne (`NetworkNativeCall`, wątek konta), gdy termin
   minął, konto jest zalogowane (stan 3, bez wylogowania) i katalog Steam jest zatwierdzony — aplikacja startuje po grze,
   więc żądanie czeka na przywrócenie sesji i katalogu (offline cały czas → wygasa, jak dotąd). Wylogowanie Steam kasuje
   oczekujące żądanie; nieznany początek sesji = ostatnia doba (nigdy cała lista konta).
3. Odczyt: `steam_native_playtime_since` (`steam_catalog.c`) — ten sam `ClientGetLastPlayedTimes#1`, ale z polem 1
   `min_last_played`, więc Steam zwraca tylko gry grane od tej chwili (zwykle jedną). Walidacja jak w katalogu
   (zero/duplikat/AppID ≥ 2^31/minuty > INT32_MAX → `STEAM_IO_PROTOCOL`), wpis bez pola 4 = brak danych (pomijany, nie 0),
   do 64 wpisów; błąd transportu przerywa sesję CM (nigdy nie używamy ponownie połowicznego strumienia).
4. Zmienione wpisy (tylko `has_playtime`/`playtime_minutes` gier obecnych w katalogu) → kopia części Steam,
   zapis `metadata.bin` (ten sam właściciel, te same `synchronized_at`/`playtime_sync`/flagi — następny start bez
   synchronizacji pokazuje nowy czas) i zatwierdzenie jak przy synchronizacji (widok, filtr, strona, baner odświeżania
   i znacznik „z dysku” bez zmian).
5. Gdy gra z sesji nie wróciła albo jej minuty się nie zmieniły (Steam zapisuje czas z opóźnieniem po `ClientLogOff`
   payloadu), **druga i ostatnia** próba po **+60 s**; błąd odczytu liczy się jak próba.

UI: `NetworkStatus.catalog_revision` rośnie przy każdym zatwierdzeniu katalogu (synchronizacja, część Epic, czas po
sesji) i wchodzi do klucza katalogu (`ui_bridge.c` `catalog_key`) — okno listy wczytuje się ponownie; otwarte szczegóły
gry (`model_detail`) przy zmianie rewizji czytają ponownie tylko czas gry tej gry (reszta szczegółów zostaje).

Diagnostyka (bez AppID i nazw; `steam.stage` bez wartości, jak wymaga `scripts/diagnostics.py`): `steam.stage 14` =
zatwierdzono + `steam.result 46` = liczba zmienionych wpisów; `steam.stage 15` = koniec bez zmiany + `steam.result 47` =
liczba odczytów (0 = wygasło bez odczytu); `steam.failed 14` = kod `STEAM_IO_*` odczytu; `metadata.failed 2` = błąd
zapisu `metadata.bin`.

### Nazwa konta Steam (B1, zrobione na hoście 2026-10-29 — do próby PS5)

Steam sam wysyła po zalogowaniu `ClientAccountInfo` (EMsg 768, czasem dwa razy); pole 1 `persona_name` (nazwa
wyświetlana, nie nazwa logowania) trafia do `SteamNativeStatus.persona` → `ProviderStatus.display_name` →
`NetworkStatus.auth_display_name` → `UiModel.steam_name` (tylko w stanach 3 i 7) → wiersz „Konto Steam” w Ustawieniach
(`app_shell.c`; bez nazwy dalej „Połączono”). Walidacja jak nazwy Epic (poprawny UTF-8, bez znaków sterujących C0/DEL/C1,
bez surogatów, 1–128 B); zła lub brakująca nazwa daje „” i **nigdy** nie zrywa sesji CM; ostatnia wiadomość wygrywa.
Nazwa jest tylko w RAM (start offline ze stanem 7 nie ma nazwy — wiersz pokazuje „Ponowne łączenie…”), zerowana przy
anulowaniu, wylogowaniu, odrzuconym tokenie i `log_off`; przy przerwaniu połączenia (7) zostaje. Diagnostyka: tylko
`steam.stage 16` (nazwa przyjęta) / `steam.stage 17` (odrzucona albo brak) — stałe kody, nigdy nazwa. Znaki spoza atlasu czcionki (cyrylica, CJK,
emoji) są rysowane jako puste miejsca.

## 3. Epic Games

### Rozpoznanie API (2026-10-27)

Źródła: dokumentacja społeczności `LeleDerGrasshalmi/FortniteEndpointsDocumentation`
(`EpicGames/LibraryService/Playtime/*`, odczyt 2026-10-27), uprawnienia klienta `34a02cf8…`
(research/EPIC_RESEARCH.md §2). **Heroic nie synchronizuje czasu Epic** — sprawdzone w
źródłach `HeroicGamesLauncher` (gałąź `main`, 2026-10-27): synchronizacja czasu (`playtimeSyncQueue`,
`updateGOGPlaytime`, `syncQueuedPlaytime`) dotyczy wyłącznie GOG („currently only GOG is supported” w ustawieniach);
dla Epic Heroic liczy czas lokalnie (`tsStore`). Przyjęliśmy zachowanie EGL (Epic Games Launcher) opisane niżej
i kolejkę na wzór GOG w Heroic.

Host: `library-service.live.use1a.on.epicgames.com`, nagłówek `Authorization: bearer <access token>` (klient
launchera, ten sam token co biblioteka). `artifactId` = `appName`.

| Wywołanie | Uprawnienie | Odpowiedź |
| --- | --- | --- |
| `GET /library/api/public/playtime/account/{accountId}/all` | `library:public:{accountId}:playtime:all READ` | `[{"accountId","artifactId","totalTime"}]`, `totalTime` w **sekundach** |
| `GET /library/api/public/playtime/account/{accountId}/artifact/{artifactId}` | `library:public:{accountId}:playtime READ` | `{"accountId","artifactId","totalTime"}` |
| `PUT /library/api/public/playtime/account/{accountId}` | `library:public:{accountId}:playtime UPDATE` | 204; treść niżej |
| `PUT /library/api/public/playtime/account/{accountId}/bulk` | jw. | 204; `{"playtimeAddList":[…]}` (nieużywane) |

Treść `PUT`: `{"machineId":"<UUID v4>","artifactId":"<appName>","startTime":"<ISO 8601 UTC>","endTime":"…",
"startSegment":true,"endSegment":true}` (EGL wysyła oba znaczniki `true`; „startTime nie może być dużo wcześniej
niż endTime, inaczej czas nie zostanie dodany” — dokładny limit nieznany). `machineId`: nasz losowy UUID v4,
wygenerowany raz i trzymany w pliku kolejki. Błędy usługi: `errors.com.epicgames.playtime.*` (`forbidden`,
`invalid_request`, `not_found`, `conflict`).

**Niepewne do próby rano:** czy token klienta launchera ma uprawnienie `UPDATE` (odczyt `playtime:all` jest w jego
liście); czy jedna długa sesja (startSegment+endSegment) zostaje przyjęta w całości.

### Odczyt (biblioteka)

- `epic_library_refresh` po udanym kroku listy wywołuje hak `EPIC_LIBRARY_PLAYTIME_FETCH`
  (`epic_playtime_library_hook`): najpierw wysyła zaległe sesje (niżej), potem `GET …/all`, dopasowanie po `appName`
  do świeżych rekordów; `epic_library_assign_ids` wywołuje `EPIC_LIBRARY_PLAYTIME_IDS` → tabela *id gry → sekundy*
  (`epic_playtime_publish`) i plik `epic-playtime.bin` (PrivateStore, CRC-32, powiązany z kontem) do startu offline.
  Hak nigdy nie psuje synchronizacji biblioteki.
- `network_catalog_attach` (część Epic) przepuszcza wpisy przez `epic_playtime_apply`: `has_playtime=1` i minuty
  (`seconds/60`) dla gier z tabeli, `has_playtime=0` („Brak danych”) dla pozostałych. Gra nieobecna w poprawnej
  odpowiedzi `/all` = brak danych (jak Steam: nie wyliczamy zera z braku rekordu). Jawne `totalTime: 0` = „0 min”.
- Odpowiedź z rekordem błędnym (brak pól, ułamek, ujemna, > 2³²−1, cudzy `accountId`, duplikat, > 20 000
  rekordów, > 2 MiB, śmieci po JSON) → cała odpowiedź odrzucona, żadnej częściowej mapy. Nieudany odczyt zostawia
  tabelę tego samego konta, a tabelę **innego** konta usuwa (nie pokazujemy cudzych czasów).
- Lista/szczegóły pokazują wartość istniejącym `playtime_display_format` (UI bez zmian: kolumna i sortowanie po
  `ContractApp.has_playtime/playtime_minutes`).

### Zgłaszanie sesji (kolejka)

Plik `epic-playtime-queue.bin` w prywatnym katalogu (PrivateStore, CRC-32): `machineId` + do **64** wpisów
`{id gry, stan otwarty/zamknięty, próby, appName, accountId|"", UUID sesji, początek, koniec, utworzono}`.

1. `game_launch_start` (po przyjęciu startu) → `epic_playtime_begin` (wpis otwarty; konto = sesja uruchomienia,
   `""` przy starcie offline = „wyślij z kontem zalogowanym przy wysyłce”).
2. `game_launch_finish` (po powrocie) → `epic_playtime_end`: początek = czas `time=` z nagłówka `PW_REPORT/1` logu
   sesji (albo start z dziennika), koniec = czas ostatniego zapisu `session-N.log` (prospero-win dopisuje
   `session_end` przy końcu gry). Odczyt **przed** czyszczeniem logów Epic (`epic_scrub_logs` przepisuje plik).
   Brak logu, `start-failed`, koniec ≤ początek albo > 24 h → wpis usunięty.
3. Wysyłka (`epic_playtime_flush`): w haku biblioteki (każda synchronizacja Epic) i po sesji
   (`download_set_playtime_hook` → wątek Epic Cloud po `DL_CLOUD_AFTER_SESSION`, z sesją Epic; zmiana tabeli →
   `network_catalog_playtime_refresh`). Wyniki: 2xx → usunięty i odczyt `GET …/artifact/{appName}` do tabeli;
   401 → stop, wpis zostaje bez zmian (token odświeży się przy następnej synchronizacji); 403 (np. brak uprawnienia
   `UPDATE`), 429, 5xx, błąd transportu → stop, `próby+1`, po 10 próbach usunięty; inne 4xx → usunięty (odrzucony).
   Wpisy innego konta czekają.
   **B3 (2026-10-29):** po powrocie z gry Epic `net_launch_recover` woła też `epic_account_playtime_after_session`
   (flaga w wątku konta Epic, nie komenda — nie zastępuje oczekującej): gdy konto jest zalogowane, wątek konta wysyła
   kolejkę tym samym hakiem (`epic_account_set_playtime_hook` → `epic_playtime_after_session`) — **także gdy Epic Cloud
   jest wyłączony w profilu gry, niedostępny albo krok Cloud się nie uruchomił**; wynik 1 → `network_catalog_playtime_refresh`.
   Podwójnego `PUT` nie ma: `epic_playtime_flush` jest serializowany (`flush_lock`), a wysłane wpisy znikają z kolejki,
   więc drugi z dwóch zgłaszających (wątek Cloud, wątek konta) nie ma już czego wysłać. Wylogowanie Epic kasuje flagę.
4. Porządki przy każdym dostępie: otwarte starsze niż 2 dni (aplikacja ubita, gra bez powrotu), zamknięte starsze niż
   30 dni, przy przepełnieniu najstarszy. Uszkodzony plik kolejki jest zastępowany pustym.

Znane ryzyko: po udanym `PUT`, ale nieudanym zapisie usunięcia wpisu (awaria pamięci) sesja poszłaby drugi raz.

### Kody diagnostyczne

- `runtime.stage 853`: 2 sesja zamknięta w kolejce, 3 sesja bez czasu (usunięta).
- `runtime.failed 853`: `1000·etap + errno` (etap 1 otwarcie wpisu, 2 zamknięcie).

## 4. Integracja (procesowe haki, ustawiane w `ui_bridge_net_set_epic`)

| Hak | Moduł | Funkcja |
| --- | --- | --- |
| `epic_library_set_playtime` | `epic_library.c` | `epic_playtime_library_hook` |
| `network_set_playtime_hook` | `network_client.c` | `epic_playtime_apply` |
| `download_set_playtime_hook` | `download_manager.c` | `epic_playtime_after_session` |
| `epic_account_set_playtime_hook` (B3) | `epic_account.c` | `epic_playtime_after_session` |
| `epic_playtime_set_transport` | `epic_playtime.c` | `epic_cloud_transport_https` |
| `epic_playtime_set_dir` | `epic_playtime.c` | `app_paths_private_root()` |

Bez haków (testy innych modułów, payload nieinteraktywny) nic się nie zmienia.

Czytnik czasu Steam po sesji (B3): `network_set_playtime_reader(steam_native_playtime_since)` w `ui_bridge_net_create`
(bez czytnika żądanie wygasa bez odczytu).

## 5. Testy (host)

- `tests/test_epic_playtime.py` (ASan/UBSan, fałszywy transport): parsery, ISO 8601, treść `PUT`, kolejka
  (limity, wiek, walidacja, uszkodzony plik), wysyłka (204/401/400/500/transport, limit prób, konta), tabela
  (trwałość, konto, `forget`), hak biblioteki (flush → `/all` → id), `after_session`.
- `tests/test_game_launch.py::test_epic_launch_with_exchange_code_and_scrub_after_the_session`: wpis otwarty przy
  starcie, zamknięty po powrocie z czasem z logu.
- `tests/test_network_catalog.py`: hak przy `attach` i `network_catalog_playtime_refresh`.
- `tests/test_steam_session.py`: `games_played` i ścieżka payloadu (wyżej); `tests/test_steam_presence.py`: payload obecności.
- B1/B3 (2026-10-29): `tests/test_steam_session.py` (768: nazwa, walidacja, „ostatnia wygrywa”, sesja trwa, zerowanie),
  `tests/test_provider_contract.py` (`display_name` w stanach 3/7), `tests/test_app_shell.py` (wiersz „Konto Steam”),
  `tests/test_steam_catalog.py::test_playtime_since_…` (bajty żądania, parsowanie, walidacja, przerwanie przy błędzie
  transportu, stan ≠ 3 bez ruchu), `tests/test_network_playtime.py` (nowy: termin, tylko zwrócone wpisy, `metadata.bin`,
  `catalog_revision`, druga próba, błędy, zastąpienie, wygaśnięcie offline, żądanie sprzed katalogu; statyczny test „nazwa
  nie trafia do diagnostyki”), `tests/test_ui_bridge.py` (okno i otwarte szczegóły po zmianie rewizji, `steam_name`;
  `net_launch_recover` → Steam/Epic, nic przy `start-failed`), `tests/test_epic_account.py` (flaga po zalogowaniu,
  skasowana przez wylogowanie, wynik 1 → odświeżenie części Epic).

## 6. Próby na PS5 (rano)

1. Epic: po zalogowaniu i synchronizacji — czy gry Epic grane wcześniej na PC pokazują czas zgodny z EGL / stroną konta?
2. Epic: czy gra nigdy nieuruchomiona pokazuje „Brak danych” (nie „0 min”)?
3. Epic: zagrać ~10 min, wrócić do aplikacji (Cloud po grze przy zalogowaniu) — czy czas gry wzrósł o ~10 min na liście
   (i w EGL na PC)? Jeśli nie: log `runtime.stage 853` i czy `PUT` dostał 403 (brak uprawnienia `UPDATE`).
4. Epic offline: zagrać bez sieci, potem połączyć i odświeżyć bibliotekę — czy czas doszedł po synchronizacji?
5. Steam: czy w trakcie gry znajomi widzą „w grze” i czy czas rośnie w Steam (payload obecności, §2; pełna lista w
   MORNING_2026-10-27.md).
6. (B3) Gra Steam ~5 min, powrót: czy w ciągu ~1 min, bez „Odśwież bibliotekę”, szczegóły gry pokazują czas większy o ~5 min?
7. (B3) Zamknięcie i ponowne uruchomienie aplikacji bez synchronizacji przy starcie: czy nowy czas Steam z p. 6 zostaje?
8. (B3) Gra Epic z wyłączoną chmurą w profilu, ~5 min, powrót: czy czas w szczegółach wzrósł w ciągu ~1 min?
9. (B1) Ustawienia → „Konto Steam”: czy wiersz pokazuje nazwę konta Steam zamiast „Połączono”?
