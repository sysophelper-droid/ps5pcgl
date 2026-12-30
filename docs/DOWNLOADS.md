# Menedżer pobierania (zadania 44, 45, 46)

[English version](en/DOWNLOADS.md)

Moduł: `src/download_manager.{h,c}` oraz rozszerzenia `src/network_client.{h,c}` i
`src/steam_backend.h` (wywołania CM z innych wątków, pojemność cache okładek, własność gier
z katalogu). Pakiet WP-D fali 2 (DESIGN_E_G.md §4).

Menedżer prowadzi trwałą kolejkę operacji na grach (instalacja, aktualizacja, „Sprawdź pliki”
z naprawą, odinstalowanie, przeniesienie między nośnikami), wykonuje je po jednej w osobnym
wątku pobierania i udostępnia UI migawkę stanu. Łączy moduły fali 1: wybór depotów i żądania CM
(WP-B, `steam_depot.h`), CDN i fragmenty (WP-C, `steam_cdn.h`), magazyn instalacji i nośniki
(WP-A, `install_store.h`, `storage_targets.h`), ścieżki prywatne i migrację `/data` (WP-F,
`app_paths.h`), Steam Cloud (WP-G, `steam_cloud.h`).

## 1. Wątki i blokady

| Wątek | Co robi | Stos |
| --- | --- | --- |
| UI | wyłącznie nieblokujące funkcje API (kopie pod `dm->lock`, bez IO) | — |
| „network” (istniejący worker `NetworkClient`) | **jedyny** właściciel sesji CM (`SteamNative`): appinfo, klucz depotu, kod manifestu, serwery CDN, Cloud, zapytania o rozmiar | 2 MiB |
| pobierania (nowy) | kolejka, zapis kolejki, cały dysk (plan, sesje, weryfikacja, usuwanie, przenoszenie), manifest z CDN, skan nośników | 2 MiB |
| pobierające fragmenty (1–8 na sesję depotu) | własne połączenie keep-alive z CDN, pobranie do bufora pobierania | 512 KiB |
| przetwarzające fragmenty (1–4 na sesję depotu) | `steam_chunk_process_inplace`: odszyfrowanie w miejscu, dekompresja do bufora wyjścia, Adler-32 + SHA-1 | 512 KiB |

Wątek pobierania nie dotyka CM: każde żądanie CM to `NetworkNativeCall` zlecone przez
`network_native_call` (blokujące oczekiwanie tylko w wątku pobierania; UI używa
`network_native_submit` + `network_native_poll`). Worker wykonuje wywołania między zadaniami
(naprzemiennie z zadaniami UI, kolejka FIFO ≤ 8), tylko gdy konto jest zalogowane
(`auth_state==3`, bez wylogowania) i SteamID zgadza się z oczekiwanym właścicielem; inaczej wynik
`NETWORK_CALL_OFFLINE` bez uruchamiania. Wywołanie, które zerwało sesję CM (stan 7/8), też zwraca
`OFFLINE`, a worker włącza obserwację sesji (tryb 11 odnawia połączenie). Wycofanie
(`network_native_withdraw`) usuwa wywołanie z kolejki albo czeka na trwające (żądania CM mają
własne limity czasu). Przy `network_destroy` wywołania z kolejki kończą się `STEAM_IO_CANCELLED`.

Kolejność blokad: `dm->lock` → blokada klienta sieci (`network_native_submit/poll` bywają
wołane pod `dm->lock`); kod uruchamiany na workerze bierze `dm->lock` tylko wtedy, gdy nie
trzyma niczego innego. Blokady puli fragmentów są liśćmi. Zapis do sesji instalacji wykonuje
wyłącznie wątek pobierania (sesja nie jest wielowątkowa).

## 2. Kolejność startu i zamknięcia (dla integratora: `main.c` / `video_ps5.c`, WP-J)

```c
/* main(), przed utworzeniem jakiegokolwiek wątku i magazynu: */
LapyResult g = {0};                                        // WP-F (lapy_client.h), tylko natywnie
lapy_grant_data(local_net_default(), lapy_native_host(), "<app0>/lapy.elf", LAPY_DATA_WAIT_MS, &g);
AppPathsReport rep; download_prepare_root(g.data_after, &rep);  // app_paths_init + mkdir 0700 korzenia
/* video_ps5.c: */
settings = settings_create(/* app_paths_private_root() */);
network  = network_create_with_store(app_paths_private_root());
images   = network_create_with_store(app_paths_private_root());
DownloadConfig dc = {.network = network, .images = images,          // język: NULL = język systemu konsoli
                     .prepare_game = game_launch_release, .prepare_ctx = NULL,
                     .forget_account = game_launch_forget};          // src/game_launch.c (integracja)
DownloadManager *dm = download_manager_create(&dc);
/* pętla UI: network_login_tick(network) jak dotąd; download_status(dm,&s) gdy potrzebne */
/* zamknięcie: */
download_manager_destroy(dm);   // wstrzymuje zadanie (dziennik zapisany), zapisuje kolejkę
network_destroy(images); network_destroy(network); settings_destroy(settings);
```

- `download_prepare_root` = `app_paths_init(grant)` (wybór korzenia prywatnego, migracja
  `/download0/ps5steam` → `/data/ps5pcgamelauncher` (najpierw rebranding `/data/ps5steam`, `docs/REBRAND.md`), przejęcie istniejącego katalogu) + `app_paths_mkdirs`
  aktywnego korzenia (0700). Wołać raz, jednowątkowo, **zanim** jakikolwiek magazyn
  (`settings`, `metadata`, `cover-cache`, sesja Steam, `downloads.bin`) zostanie otwarty.
  Zwraca `APP_PATHS_*` (wynik w `rep`), `-1`+`errno` gdy aktywnego korzenia nie da się utworzyć.
- `SETTINGS_DIRECTORY` w `settings_client.c` i `network_client.c:network_create` trzeba zastąpić
  `app_paths_private_root()` (raport WP-F, punkt 3) — wtedy wszystkie magazyny trafiają do
  aktywnego korzenia. `network_create_with_store(app_paths_private_root())` działa już dziś.
- Menedżer musi zostać zniszczony **przed** klientami sieci (używa ich w `destroy`).
- 1.4.5 (O5, `docs/research/PEERS_2026-12-12.md` §1): po helperze Lapy `lapy_grant_data` nie czeka już stałej
  sekundy — sprawdza co 50 ms, czy `/data` jest widoczne, przyznane i otwiera się jako katalog, i kończy po 3 udanych sprawdzeniach
  z rzędu (typowo 150 ms), najdłużej 1 s jak dotąd (po niej idzie dalej, jak 1.4.4). Czas oczekiwania na `/data`:
  `runtime.stage 201` (`error` = ms), czas ustalania: `runtime.stage 203` (`error` = ms).
- 1.4.6 (O5): system wyświetla ekran powitalny podczas przyznawania dostępu do `/data`.
  Pomocnik wymaga procesu jednowątkowego. Uruchomienie Vulkan przed nim może utworzyć wątki sterownika.
  Bezpośrednie otwarcie VideoOut zajęłoby wyjście przed wyborem renderera z `ui-prefs.bin`.
  Po wybraniu katalogu i wznowieniu aktualizacji aplikacja wczytuje język z `ui-lang.txt`, wybiera renderer
  i wyświetla „Wczytywanie…” przed odczytem stanu runtime’u, migracją Wine i odświeżaniem kafelków.
  Pętla menu przejmuje ten sam wyświetlacz i bufory. Bezpośredni powrót do Home z gry z kafelka pomija tę klatkę.
  Na PS5 sprawdzić start w obu językach, wybór CPU i Vulkan oraz powrót z gry. Po udanej prezentacji
  `runtime.stage 204` (0 CPU, 1 Vulkan) powinien poprzedzać `video.ready`. W razie pominięcia wczesnej klatki
  ekran powitalny pozostaje do prezentacji menu. Sama klatka aplikacji przed uzyskaniem dostępu do danych pozostaje otwarta.

## 3. API (skrót; pełny kontrakt w `download_manager.h`)

- **Kolejka** (UI, nieblokujące): `download_enqueue_install(dm, appid, target_id, name)`,
  `_update`, `_verify`, `_uninstall`, `_move(appid, target_id)`, `download_pause`,
  `download_resume` (także ponowienie ostatniego wpisu FAILED), `download_cancel`,
  `download_move_up`, `download_clear_finished`, `download_check_updates(appid|0)`,
  `download_query_size(appid)`, `download_storage_refresh` (hot-plug).
  Błędy: `EINVAL`, `EAGAIN` (skan startowy trwa), `EEXIST` (niedokończony wpis albo gra już
  zainstalowana / częściowo na innym nośniku), `ENOENT`, `ENODEV`, `ENOSPC` (32 niedokończone
  wpisy; najstarszy zakończony wpis jest usuwany automatycznie, by zrobić miejsce).
- **Status** (UI, kopia pod blokadą, bez IO): `download_status` → `DownloadStatus`
  (≤ 32 wpisy, 6 424 B): `appid`, `op`, `state`, `phase`, `target_id`/`dest_id`,
  `bytes_done/total` (bajty sieci — skompresowane; w fazie „Sprawdzanie plików” bajty
  sprawdzone), `phase_done/total` (fazy lokalne: kopiowanie, „Weryfikacja”, „Zatwierdzanie”,
  „Sprawdzanie plików”, przenoszenie — bajty tej fazy; wtedy `speed`/`eta_seconds` też dotyczą
  fazy), `stopping` (1 wstrzymywanie, 2 anulowanie — zadanie jeszcze się zatrzymuje),
  `skipped_depots` (depoty pominięte bez licencji), `write_done/total` (bajty zapisane do plików gry), `files_done/total`
  (pliki zatwierdzone, aktualizowane po depocie), `speed` (B/s, EMA 0,3/0,7 z próbek ≥ 1 s),
  `eta_seconds` z `eta_known` (0 = nieznane, nigdy „0 s”), `retry_seconds` (WAITING),
  `error` (`DownloadError`) + `hint` (`DownloadHint`), `name` (UTF-8 ≤ 95 B).
  `revision` zmienia się przy każdej zmianie; `account_ready`, `persist_error`, `ready`.
  `download_app_state(appid)` → `DownloadAppState`: stan instalacji (`InstallState`), nośnik,
  rozmiar na dysku, build, aktualizacja (`DL_UPDATE_UNKNOWN/NONE/AVAILABLE`), indeks w kolejce,
  rozmiar instalacji/pobierania z zapytania. `download_storage_targets` → kopia listy nośników.
- **Teksty** (po polsku, nigdy NULL): `download_state_text`, `download_phase_text`,
  `download_op_text`, `download_error_text`, `download_hint_text`.
- **Steam Cloud**: `download_cloud_sync(appid, DL_CLOUD_BEFORE_LAUNCH|DL_CLOUD_AFTER_SESSION)`,
  `download_cloud_status` (`DownloadCloudStatus`: stan IDLE/RUNNING/DECISION/DONE/FAILED,
  podsumowanie planu do okna konfliktu, wynik, postęp bajtów, operacje innych urządzeń),
  `download_cloud_resolve(resolution, confirm_account)`, `download_cloud_dismiss`.
  Transport HTTP(S) dla `steam_cloud`: `download_cloud_http_send` (§7).
- **Start**: `download_prepare_root`, `download_manager_create`, `download_manager_destroy`.
- `DownloadConfig.prepare_game(ctx, appid, game_dir, reason)` — hak wołany w wątku pobierania
  przed „Sprawdź pliki”, aktualizacją, przeniesieniem i odinstalowaniem (podłączony:
  `game_launch_release` — `steamworks_restore`, usunięcie `*.ps5steam.exe`, przy odinstalowaniu
  kafelek, `steam-<appid>.profile` i jego linia `profiles.lst`; profil gry PS5Steam i prefiks z zapisami
  zostają). Wynik ≠ 0 przerywa operację (`DL_ERR_IO`); `game_launch_release` zawsze zwraca 0.
- `DownloadConfig.forget_account(ctx, appid, game_dir)` — (integracja) hak w wątku pobierania, raz na
  folder zainstalowanej gry po wylogowaniu (`logout_state` COMPLETE) albo zalogowaniu innego konta
  (podłączony: `game_launch_forget` — `steamworks_forget` i kopia bez SteamStub); `download.state 4220`.
- **Uruchamianie gry** (integracja): `download_installed(dm, appids, n)` (gry `INSTALLED`, bez IO) i
  blokujące `download_app_info(dm, appid, info, dlc_owned, cancel)` — appinfo przez wątek sieciowy z
  własnością DLC per depot (jak przy instalacji), tylko z wątków roboczych; `depot.failed 4219` przy błędzie.
- **Fala 4:**
  - `download_install_table(dm, &revision, out, n, &count)` (UI, kopia pod blokadą, bez IO) — tabela
    instalacji dla UI: każdy rekord `steam-<appid>` z ostatniego skanu nośników READY/READ_ONLY (także
    uszkodzone, `record != 0`) plus instalacje zakończone od tego czasu. Zwraca 0 (skopiowano, nowa
    `revision`), 2 (bez zmian — nic nie kopiuje), 1 (skan startowy jeszcze trwa, `EAGAIN`). UI nie skanuje
    już nośników samo (zakładka „Zainstalowane”, karuzela, profile).
  - `download_set_language(dm, name)` / `download_language(dm)` — język gry do wyboru depotów: nazwa Steam
    z `steamworks_language_choice` albo NULL/"" = język systemu konsoli (`steamworks_system_language`:
    `sceSystemServiceParamGetInt(SCE_SYSTEM_SERVICE_PARAM_ID_LANG)` w aplikacji natywnej, np. polski →
    `polish`; payload i host → `english`). `DownloadConfig.language` ma tę samą semantykę (wcześniej domyślnie
    `english`). Zmiana czyści zapamiętane rozmiary i stany aktualizacji; zainstalowana gra ma potem
    „aktualizację” z depotami nowego języka (jak w kliencie Steam). Indeks języka w atomiku — bez blokad.
  - `download_app_dlc(dm, appid, out, n, &count, cancel)` (blokujące, wątki robocze) — lista DLC gry z
    `extended/listofdlc` (i `common/listofdlc`) jej appinfo (`steam_native_app_info_text`), zawężona do DLC,
    które konto posiada według katalogu licencji (`network_owns_app`), także DLC **bez depotów**; dla warstwy
    Steamworks. `depot.failed 4224` przy błędzie CM. `download_parse_dlc_list` — czysty parser (testy).
  - Czekająca decyzja Steam Cloud danej gry jest odrzucana na początku jej przeniesienia albo odinstalowania
    (`DL_CLOUD_FAILED`, `STEAM_CLOUD_E_LOCAL_CHANGED` „Zapis na konsoli zmienił się od sprawdzenia. Sprawdź
    ponownie.”, `download.state 4223`): plan dotyczył starego folderu; nowe sprawdzenie widzi nowy.

### Stany wpisu

`QUEUED` → `RUNNING` → `DONE` | `FAILED` | `CANCELLED`; `PAUSED` (gracz albo brak miejsca),
`WAITING` (automatyczne ponowienie: sieć, konto, nośnik, pamięć; `retry_seconds`). Wpis
`RUNNING`/`WAITING` zapisuje się jako `QUEUED`, więc po restarcie wraca do kolejki. Zadania
wymagające konta (instalacja, aktualizacja, naprawa) czekają w `WAITING` z `DL_ERR_OFFLINE`
i podpowiedzią „Zaloguj się…”, aż konto będzie gotowe (wtedy ruszają od razu). Uruchamiany jest
pierwszy gotowy wpis w kolejności kolejki (`download_move_up` zmienia kolejność; trwające zadanie
nie jest przerywane).

### Zmiana wersji gry Steam

[Wersja gry](STEAM_DEPOTS.md) zapisuje do 512 wyborów innych niż domyślny według AppID
w prywatnym pliku pomocniczym `steam-branches.bin` (CRC-32, zapis atomowy). Działa też
przed utworzeniem profilu gry. Odinstalowanie usuwa wybór. Format profilu gry pozostaje bez zmian.
Zadanie dostaje kopię nazwy gałęzi przy dodaniu do kolejki. Zachowuje ją po wstrzymaniu,
ponowieniu i restarcie. Kolejka z betą używa wersji 2. Wpisy wersji 1 nadal oznaczają `public`.

Menedżer odczytuje wybory przed uruchomieniem wątku i ponawia nieudany odczyt. Uszkodzony plik
odkłada jako `steam-branches.bin.bad`. Zainstalowana beta zapisuje nazwę gałęzi i źródło każdego
współdzielonego manifestu w `.ps5steam/branch.bin`. Pozwala to uruchomić grę z właściwej
pamięci podręcznej już przy starcie aplikacji. Jeśli brakuje prywatnego wpisu lub różni się on
od tej kopii, „Wersja gry” pokazuje `?`. Ponowny wybór bety lub świadome przejście na `public`
naprawia wpis. Automatyczne aktualizacje czekają na wybór. Pozostałe gry działają normalnie.

Dla zainstalowanej gry wątek pobierania najpierw oblicza plan aktualizacji bez wprowadzania zmian.
Może zaczekać na trwające pobieranie. Okno potwierdzenia pokazuje szacowany rozmiar pobierania,
jeśli jest znany. Wcześniej zrób kopię zapisów gry. Starsza wersja może nie odczytać nowszych
zapisów. Po potwierdzeniu do kolejki trafia zwykła aktualizacja, która wykorzystuje pasujące
fragmenty plików. Nowy wybór obowiązuje po jej powodzeniu. Weryfikacja i naprawa używają
identyfikatorów zainstalowanych manifestów, również przy ponownym pobieraniu utraconego manifestu.
Kontrole dostępu Rodziny Steam i DLC pozostają w mocy. Bety pomijają listę `skipped.bin` wersji
publicznej. Dane startowe z pamięci podręcznej muszą odpowiadać wybranej wersji. Steam Online
dostaje nazwę gałęzi, a emulator pole `branch_name` w `configs.app.ini`.

## 4. Przebieg zadań

**Instalacja / aktualizacja** (faza w nawiasie):
1. (APPINFO) appinfo przez CM; własność DLC per depot: najpierw katalog licencji
   (`network_owns_app`), potem `steam_native_owns_depot`; gid depotów z `depotfromapp`
   z appinfo aplikacji-właściciela (do 4 aplikacji). Pusta nazwa wpisu → nazwa z appinfo.
2. (DEPOTS) `steam_depot_select` (Windows, język gry — wybór gracza albo język konsoli — z powrotem do angielskiego,
   64-bit przed 32-bit, tylko posiadane DLC, bez lowviolence/optional/shared) i tylko depoty
   z gid wybranej wersji. Brak depotów publicznych → `DL_ERR_NO_DEPOTS`. Brak podstawy bety → `DL_ERR_BRANCH`. Zgodny rekord `INSTALLED` → gotowe bez zmian.
   **Depoty bez licencji (Trine 2 na konsoli: odmowa klucza jednego depotu, EResult 15, przerywała
   całą instalację):** depot „podstawowy” = bez DLC, nie opcjonalny, bez języka, z tej samej aplikacji.
   (a) Gdy listy `depotids` posiadanych pakietów obejmują grę (wymieniają któryś depot podstawowy),
   depoty niepodstawowe spoza tych list są pomijane jeszcze przed żądaniem klucza
   (`steam_native_owns_depot`); pakiety bez list depotów nie usuwają niczego. (b) Klucze depotów
   do pobrania są pobierane przed `install_begin`, a od 1.0.17 razem z kodem żądania manifestu (Steam potrafi dać klucz i odmówić
   kodu: Marvel's Midnight Suns, `depot.failed 4227` EResult — liczone jak odmowa klucza); odmowa (EResult > 1, nie „spróbuj później”) dla
   depotu niepodstawowego pomija go (`depot.failed 4225` EResult, `download.state 4225` liczba),
   odmowa dla depotu podstawowego jest pomijana tak samo (`depot.failed 4226`), gdy inny depot
   podstawowy gry dostał klucz albo jest zainstalowany (konto ma grę, a jego pakiet nie obejmuje
   tego depotu — DiRT Rally 310563); bez takiego dowodu kończy się `DL_ERR_NOT_OWNED`. Pominięte depoty trafiają do
   `.ps5steam/skipped.bin` z buildem aplikacji — sprawdzanie aktualizacji i kolejne instalacje tego
   buildu ich nie ponawiają (nie ma wiecznej „aktualizacji dostępnej”), nowy build pyta raz jeszcze;
   „Sprawdź pliki” sprawdza tylko depoty z rekordu. Wpis pokazuje uwagę „Pominięto N depot(y/ów) bez
   licencji” (`skipped_depots`, nie błąd).
   **Przyczyna dla Trine 2 (prawdziwe konto, 2026-10-25):** odrzucany depot 35724 ma `"optional" "1"` na poziomie
   depotu (bez `dlcappid`/`oslist`), a parser znał tylko `config/optionaldlc` — depot był „podstawowy Windows”, więc
   odmowa kończyła instalację. Teraz `optional` z poziomu depotu = opcjonalny (nigdy wybierany, nigdy podstawowy);
   Trine 2 instaluje 35721 + posiadane DLC 35725 ([STEAM_DEPOTS.md](STEAM_DEPOTS.md) §9.1). Appinfo aplikacji
   `depotfromapp` nie jest pobierane dla depotów `sharedinstall` (redystrybucje i tak nie są instalowane).
3. Hak `prepare_game` (gdy gra była zainstalowana), kontrola nośnika (`storage_target_probe`),
   `install_begin` (gid docelowe; depoty, których już nie ma, są usuwane).
4. (MANIFEST) dla depotów do zmiany: klucz depotu, kod żądania manifestu (CM, aplikacja
   zawierająca = `depotfromapp` albo appid), manifest z CDN, `steam_manifest_parse`, kontrola
   `depot_id`/`gid`; poprzedni manifest z dysku (`install_manifest_load`).
5. (PLAN) `install_plan_build` (nowa instalacja lub różnica wersji, ponowne użycie fragmentów
   z całego depotu), `install_plans_check` (kolizje między depotami), kontrola miejsca
   `install_space_check(Σ (required_bytes − zapisane) [+ 60 GiB rezerwy konsoli dla /data, tylko natywnie])`;
   „zapisane” (`install_plan_written`, od 1.0.7) to bajty fragmentów, które przerwana sesja już zapisała w dzienniku
   zgodnym z planem — wznowienie potrzebuje miejsca tylko na resztę (wcześniej liczyło całość i odmawiało dokończenia).
6. Dla każdego depotu: `install_session_open` (dziennik — wznowienie), (REUSE)
   `install_session_reuse`, (DOWNLOAD) równoległe pobieranie brakujących fragmentów, (VALIDATE
   „Weryfikacja”, potem COMMIT „Zatwierdzanie”) `install_session_finish` (SHA-1 tylko fragmentów
   niesprawdzonych przy pobraniu — reguła w [INSTALL_STORE.md](INSTALL_STORE.md), z postępem i
   punktem kontrolnym; wynik 1 → ponowne pobranie złych fragmentów, maks. 3 rundy).
7. Rekord kompletny → `INSTALLED`, build z appinfo zapisany w rekordzie; flaga aktualizacji
   „brak”.

**Sprawdź pliki** (VERIFY): hak `prepare_game`, `install_verify` każdego zainstalowanego depotu
(postęp: bajty sprawdzonych depotów). Bez uszkodzeń → `DONE` (rekord `BROKEN` wraca do
`INSTALLED`, jeśli kompletny). Uszkodzenia → rekord `BROKEN`, potem naprawa: wymaga konta
(inaczej `WAITING`/`OFFLINE`), `install_begin` z tymi samymi gid, klucz, plan naprawy
`install_plan_build(m, m, &raport)` — pobierane są tylko złe fragmenty, dobre kopiowane lokalnie.
Utracony zapisany manifest → manifest pobierany z CDN i depot zapisywany od nowa.

**Odinstalowanie** (REMOVE): hak, `install_remove` (tylko `steam-<appid>`, odporne na przerwanie).
**Przeniesienie** (MOVE): hak, kontrola obu nośników, `install_move` (kopia + weryfikacja +
przełączenie), potem odzyskiwanie i skan.

### Pobieranie fragmentów (potok, 2026-10-25)

Na konsoli pobieranie miało ~20 MB/s (PC w tej samej sieci 60–80 MB/s): 4 wątki robiły po kolei
żądanie, programowe AES (TLS + fragment), dekompresję i SHA-1, a zapis (z `fsync`) w wątku
pobierania blokował przydział następnych fragmentów. Teraz:

- **Potok**: do 16 wątków pobierających (`DOWNLOAD_CONNECTIONS`, `DownloadConfig.connections`; do 2026-10-25: 8), każdy
  z jednym połączeniem keep-alive, pobiera do wolnego bufora pobierania; do 8 wątków przetwarzających (wcześniej 4)
  (`DOWNLOAD_PROCESSORS`, `DownloadConfig.processors` ≤ połączeń) bierze najstarszy pobrany fragment,
  odszyfrowuje go w miejscu (bez bufora roboczego), dekompresuje do wolnego bufora wyjścia i sprawdza
  Adler-32 + SHA-1; wątek pobierania wrzuca do kolejki do 256 indeksów fragmentów (wcześniej 64), odbiera wyniki i
  zapisuje je `install_session_write_verified` (bez ponownego haszowania przed zatwierdzeniem).
  Wolny fragment LZMA zajmuje jeden wątek przetwarzający — pobierające działają dalej, dopóki są
  wolne bufory. Zapis na dysk i synchronizacja plików nakładają się na sieć i przetwarzanie.
- **Lokalność zapisu Steam (O12)**. Kolejka podaje serie fragmentów jednego pliku w kolejności z manifestu.
  Wątek zapisu porządkuje gotowe fragmenty w odebranej partii według pliku i przesunięcia.
  Magazyn trzyma do 32 deskryptorów plików roboczych i jeden bit na plik dla oczekującej synchronizacji.
  Po ostatnim brakującym fragmencie wykonuje
  `fsync` pliku i zamyka jego deskryptor. Przy wyparciu niekompletnego pliku zamyka deskryptor,
  a znacznik zapisu pozostaje w pamięci. Przy punkcie kontrolnym (32 MiB / 1024 fragmenty / 2 s,
  zamknięcie lub przed zatwierdzeniem) magazyn synchronizuje zmienione pliki, w tym ponownie otwarte
  pliki wyparte z cache, potem atomowo zapisuje `verified-<depot>.bin`, a na końcu
  `journal-<depot>.bin`. Błąd synchronizacji zatrzymuje zapis metadanych. Przy wznowieniu bit w
  `verified-<depot>.bin` obowiązuje tylko wraz z bitem ukończenia w dzienniku.
- **Ograniczenia**: bufor pobierania na wątek pobierający + 1 zapasowy, bufor wyjścia na wątek
  przetwarzający + 1 zapasowy, ≤ 29 wyników w kolejce; rozmiar wg największego fragmentu do
  pobrania w tej sesji (bufory mapowane liczone z zaokrągleniem 16 KiB). Budżet = min(`DOWNLOAD_BUFFER_BUDGET`,
  zapas pamięci = budżet zarządzany − użycie − `DL_MEMORY_RESERVE`); oba rosną z budżetem pamięci wybranym przy starcie
  (16 → 64 MiB i 8 → 40 MiB dla budżetu 64 → 512 MiB, [GAME_COVERS.md](GAME_COVERS.md) „Pamięć i szybkość”); przy braku
  najpierw znikają bufory zapasowe, potem wątki przetwarzające i pobierające (co najmniej 1+1). Dla fragmentów 1 MiB pełny
  potok 16/8 to ~26 MiB (przy budżecie 176 MiB limit 32 MiB). Inaczej `WAITING`/`DL_ERR_MEMORY`.
- **Sprzęt**: AES-NI w Mbed TLS na PS5 (`tls_config.h`: `MBEDTLS_AESNI_C` +
  `MBEDTLS_AES_USE_HARDWARE_ONLY`, bo cel `x86_64-sie-ps5` = Zen 2 ma `__AES__`/`__PCLMUL__`;
  bez CPUID i bez programowego AES) — szyfr TLS AES-GCM (PCLMUL dla GHASH) i AES-256-CBC fragmentów;
  na hoście Apple arm64 rozszerzenia ARMv8 (`MBEDTLS_AESCE_C`). SHA-1 nadal programowe (Mbed TLS
  nie ma SHA-NI dla SHA-1).
- **Pomiar na hoście** (Mac M-series, `-O2` bez sanitizerów, fałszywe CDN TLS w Pythonie na
  127.0.0.1, 48 fragmentów po 1 MiB VZa/VSZa/PK; kopia źródeł sprzed zmiany vs po, 2026-10-25):

  | Konfiguracja | bez opóźnienia | 30 ms na żądanie |
  | --- | --- | --- |
  | przed (4 wątki szeregowe, programowe AES) | 79 MB/s | 47 MB/s |
  | stare 4 wątki + sprzętowe AES | 102 MB/s | 52 MB/s |
  | po (potok 8/4 + sprzętowe AES) | 234 MB/s | 123 MB/s |

  Test `DownloadThroughputBenchmark` (tests/test_download_manager.py) wypisuje bieżące wartości
  (32 × 1 MiB, 1/1 i 8/4 wątki) i sprawdza tylko luźne minimum. Pojedynczy fragment 1 MiB
  (`test_steam_chunk`): VSZa 135 → ~255 MiB/s (sprzętowe AES), VZa ~41 → ~43 MiB/s (LZMA).
- Na czas pobierania cache okładek w RAM zmniejsza się z 64 do 16 miejsc
  (`network_cover_capacity`, zwalnia ~9,3 MB); po zadaniu wraca do 64. Najświeższe okładki
  zostają, LRU działa dalej, cache dyskowy bez zmian.
- Każdy wątek pobierający trzyma się „swojego” serwera (przydział `pick_server(i + rotacja)`
  odświeżany w każdej pętli); nieudane żądanie przesuwa rotację. Gdy wszystkie serwery są
  wyłączone, wątki pobierające czekają, a lista jest odświeżana dopiero, gdy żaden nie pobiera.
- Fragment, który się nie udał, jest ponawiany w kolejnym przejściu sesji; 4 przejścia bez
  ani jednego zapisanego fragmentu → `WAITING` (sieć albo CDN, gdy dane były uszkodzone).

## 5. Błędy, ponowienia, serwery

| Sytuacja | Zachowanie |
| --- | --- |
| konto niezalogowane / CM zerwane w trakcie | `WAITING`, `DL_ERR_OFFLINE`; start natychmiast po zalogowaniu. Dotyczy też „Sprawdź pliki”, które znalazło uszkodzenia bez konta: wpis czeka na zalogowanie zamiast ponownie sprawdzać całą grę przy każdej próbie |
| EResult 10, 16, 20, 48, 84 (CM) lub błąd transportu | `WAITING`, `DL_ERR_NETWORK` |
| odmowa klucza / appinfo (EResult ≠ 1, inne), kod manifestu 0 | `FAILED`, `DL_ERR_NOT_OWNED`, „Sprawdź, czy gra jest na Twoim koncie Steam.” |
| CDN: 3 kolejne błędy serwera | serwer wyłączony na min(12 × baza, 60 s); następny serwer |
| Steam CDN: 429/503 z `Retry-After` | serwer wyłączony na podany czas (≤ 3600 s, WP-C), bez ponowienia na nim |
| Epic/GOG CDN: 429/503 (O17) | od razu kolejne lustro; `Retry-After` (1–120 s) odczekiwane tylko przed ponowieniem na tym samym serwerze |
| wszystkie serwery wyłączone | jednorazowe odświeżenie listy (CM), potem czekanie ≤ 30 s albo `WAITING` |
| manifest: 401/403/404/410 | jedno odświeżenie kodu żądania, potem kolejne serwery; 3× 404/410 → `FAILED` `DL_ERR_MANIFEST` |
| kod żądania manifestu starszy niż 5 min | pobierany ponownie przed żądaniem |
| manifest uszkodzony 3× | `FAILED`, `DL_ERR_MANIFEST` |
| `ENOSPC` (plan, sesja, zapis) | `PAUSED`, `DL_ERR_SPACE`, „Zwolnij miejsce lub wybierz inny nośnik.” (wznowienie ręczne) |
| nośnik zniknął / błąd IO (po ponownej próbie `storage_target_probe`) | `WAITING`, `DL_ERR_STORAGE`; zmiana listy nośników → ponowienie od razu |
| nazwy niezgodne z exFAT/Windows, kolizje | `FAILED`, `DL_ERR_PLAN` |
| brak pamięci | `WAITING`, `DL_ERR_MEMORY` |

Odstęp ponowień: `baza × 2^(n−1)` (baza 5 s, maks. 5 min, lub dłużej, gdy serwer podał
`Retry-After`). Błędy CDN, pamięci i uszkodzeń po 8 ponowieniach kończą wpis jako `FAILED`;
błędy sieci, konta i nośnika ponawiane są bez limitu (warunki zewnętrzne). Ponowione zadanie
zaczyna od appinfo, ale dziennik sprawia, że pobrane fragmenty nie są pobierane drugi raz.

Epic i GOG odczytują `Retry-After` jako liczbę sekund albo datę HTTP w UTC. Wartość zero i data
z przeszłości oznaczają 1 s. Brak lub błąd nagłówka uruchamia odczekanie 1, 2, 4, 8 lub 16 s
z losowym dodatkiem 0–255 ms przed kolejną próbą w tej samej serii. Anulowanie i wstrzymanie
przerywają czekanie. Po ostatniej próbie wskazówka z CDN wydłuża odstęp kolejki, jeśli jej
dotychczasowe opóźnienie jest krótsze. Obowiązują dotychczasowe limity prób.

Wskazówka opisuje serwer, który ją wysłał, a nie kolejne lustro. Odmowa 429/503 przełącza więc
od razu na inne lustro (manifest Epic, bazy fragmentów Epic/GOG, hosty manifestów zależności
i depotów GOG). Czekanie dotyczy tylko kolejnej próby na serwerze, który odmówił (jedna baza,
powrót rotacji do tej bazy). Gdy odmówiły już wszystkie lustra w rundzie, próba czeka do końca
najkrótszej wskazówki. Kolejny depot GOG zaczyna od hosta, który ostatnio odpowiedział.

Nieudana świeża instalacja (np. odmowa licencji) przed pobraniem danych usuwa pusty folder gry
tylko wtedy, gdy ten folder powstał w tym przebiegu. Instalacja wznowiona z dziennika po
restarcie, która skończy się `FAILED`, zostawia pobrane dane: „Ponów” je wykorzystuje,
„Anuluj” albo „Odinstaluj” usuwa (poprawka weryfikatora).

Nie zaimplementowano tokenu CDN (`GetCDNAuthToken`) dla odpowiedzi 403 — `steam_depot.h` go
nie udostępnia; 403 traktowane jest jak błąd serwera (rotacja), a dla manifestu — jak odmowa kodu.

### Ponowne użycie HTTPS (O4)

Wątki katalogu i biblioteki Epic oraz wątki okładek Epic/GOG mogą wysyłać kolejne żądania GET
przez to samo połączenie TLS. Wątek przechowuje do czterech połączeń, po jednym dla każdej
pary host–port. Zamyka je po 15 s bezczynności lub po zakończeniu pracy. Gdy zabraknie miejsca,
zamyka najdawniej używane połączenie. Weryfikacja łańcucha certyfikatu i nazwy hosta odbywa się
przy każdym nowym połączeniu.

Transport odczytuje całe ciało według `Content-Length` albo do końca kodowania chunked wraz
z trailerami. Limity obejmują 8 KiB nagłówka, 64 pola, 32 pola trailera i podany przez wywołującego
rozmiar ciała. Niejednoznaczne obramowanie, nadmiarowe bajty i krótki odczyt kończą połączenie.
Bajty po poprawnie obramowanej odpowiedzi (np. dodatkowy CRLF) zamykają tylko gniazdo razem z nimi;
żądanie zwraca odczytane ciało.
Po `Connection: close` i po ciele ograniczonym zamknięciem gniazda kolejne żądanie otwiera
nowe połączenie. Jeżeli używane ponownie gniazdo zamknie się przed pierwszym bajtem odpowiedzi,
transport może powtórzyć GET raz na nowym połączeniu.

Wewnętrzne próby odbioru opisuje `DOWNLOADS_VERIFICATION.md`.

## 6. Wstrzymanie, anulowanie, restart

Fazy lokalne (2026-10-25): „Kopiowanie istniejących danych”, „Weryfikacja” (przed zatwierdzeniem),
„Zatwierdzanie”, „Sprawdzanie plików”, „Przenoszenie” mają postęp bajtowy (`phase_done/total`),
własną prędkość (EMA) i czas do końca — ekran Pobieranie pokazuje fazę, „X z Y”, pasek, prędkość
i „zostało …” zamiast „nieznany”. Wstrzymanie/anulowanie działa w nich w ≤ ~1 s (flaga sprawdzana
co fragment / ≤ 1 MiB odczytu / plik); do czasu zatrzymania wpis pokazuje „Wstrzymywanie…” /
„Anulowanie…” (`stopping`). Weryfikacja jest wznawiana od punktu kontrolnego, nie od zera.

- **Wstrzymanie** trwającego zadania: flaga anulowania zadania → wątki pobierające przerywają
  żądania, sesja zamyka się z zapisem dziennika; wpis `PAUSED`. Wznowienie pobiera tylko
  brakujące fragmenty. „Wznów” naciśnięte, zanim zadanie się zatrzymało, cofa wstrzymanie:
  zadanie zatrzymuje się (dziennik zapisany) i od razu wraca do kolejki, a nie kończy jako
  `PAUSED`. Wpis wstrzymany przez gracza w chwili wybierania go do uruchomienia nie startuje.
- **Anulowanie**: świeża instalacja → `install_remove` (cały `steam-<appid>`, także staging);
  aktualizacja → usunięcie kopii roboczych i dzienników niedokończonych depotów
  (`.ps5steam/staging/<depot>-*`, `.ps5steam/journal-<depot>.bin` — układ z
  [INSTALL_STORE.md](INSTALL_STORE.md)) i rekord z powrotem na zainstalowane manifesty
  (`INSTALLED`; depoty już zatwierdzone przez tę aktualizację zostają nowe — sprawdzenie
  aktualizacji pokaże „dostępna”); anulowana naprawa → gra zostaje oznaczona jako uszkodzona.
  Przegląd fali 4: pierwsza instalacja, która nigdy się nie zakończyła (`INSTALL_FLAG_FRESH`),
  jest usuwana także po zatwierdzeniu części depotów; po przerwanym commicie (stan `VERIFYING`
  albo znacznik `commit-<depot>`) dane nie są odrzucane — gra jest oznaczana jako uszkodzona.
  Wpis `FAILED` też można anulować („Anuluj”) albo ponowić („Ponów”, `download_resume`).
  Zadanie wybrane w chwili zamykania aplikacji albo gdy ruszyła synchronizacja Cloud tej gry nie
  startuje; brak pamięci na zadanie = `WAITING` z błędem pamięci i odstępem (bez pętli).
  Wpis anulowany poza zadaniem (oczekujący/wstrzymany) dostaje trwałą flagę sprzątania —
  wykonuje ją wątek pobierania (także po restarcie).
- **Restart / awaria**: wpis wraca jako `QUEUED`, `install_recover` + `install_scan` przy starcie
  i po każdej zmianie listy nośników (przed wznowieniem sesji), dziennik wznawia sesję.
- `download_manager_destroy`: wstrzymuje zadanie (dziennik zapisany, wpis pozostaje `QUEUED`),
  zapisuje kolejkę, wycofuje wywołania sieciowe, łączy wątki, przywraca 64 miejsca okładek.

## 7. Steam Cloud

- `download_cloud_sync` (UI) wylicza ścieżki bez IO: katalog gry z tabeli instalacji,
  prefiks `APP_PATH_PW_PREFIX` (`/data/prospero-win/prefixes/steam-<appid>`), stan
  `APP_PATH_CLOUD/<appid>` (`<korzeń prywatny>/cloud/<appid>`), i zleca wywołanie na workerze
  (stos 2 MiB ≥ 512 KiB wymaganych przez `steam_cloud`).
- Worker: appinfo (reguły `ufs`), `steam_cloud_rpc_native`, dla `BEFORE_LAUNCH` i gier z Cloud
  `steam_cloud_launch_intent` (liczba operacji innych urządzeń → `pending_remote`),
  `steam_cloud_check`; `CONFLICT`/`NEEDS_ACCOUNT` → stan `DECISION` (plan trzymany do decyzji,
  podsumowanie dla okna konfliktu), `READY` → `steam_cloud_apply` od razu, pozostałe → `DONE`.
  `download_cloud_resolve` → `steam_cloud_resolve` + `apply` na workerze. Jedna synchronizacja
  naraz; odmowa, gdy zadanie kolejki tej gry właśnie trwa. W drugą stronę: dopóki trwa
  synchronizacja gry, jej wpis w kolejce czeka (np. odinstalowanie nie usuwa folderu, do którego
  Cloud właśnie zapisuje). Czekająca decyzja konfliktu nie blokuje kolejki.
- **Transport HTTP(S)** `download_cloud_http_send` (dla `SteamCloudHttp.send`): zawsze TLS
  przez `steam_transport` (korzenie Steam; żądanie z `https=0` idzie HTTPS-em do tego samego
  hosta — decyzja §10), port 443, jedno żądanie na połączenie (`Connection: close`), dokładnie
  podane nagłówki (odrzucane CR/LF, `Host`/`Content-Length`/`Connection`/`Transfer-Encoding`
  dodaje transport), `Content-Length` przy PUT/POST, treść strumieniowo blokami 64 KiB,
  odpowiedź: `Content-Length`, `chunked` albo do zamknięcia (tylko z poprawnym `close_notify`),
  limit `response_limit`; treść odpowiedzi ≠ 2xx nie jest czytana (połączenie i tak jest
  zamykane), status trafia do wywołującego, nigdy nic do `sink` — duża strona błędu nie zamienia
  statusu w błąd transportu. Termin 10 s na połączenie, 30 s bez postępu na każdy blok. Kopia żądania
  (ścieżka z podpisem, nagłówki) jest czyszczona; nic nie jest logowane.

## 8. Trwałość kolejki

Plik `downloads.bin` w katalogu stanu (domyślnie `app_paths_private_root()`), przez
`private_store` (blokada `downloads.lock`, zapis `.tmp` + `fsync` + odczyt kontrolny + `rename`):

| Offset | Pole |
| --- | --- |
| 0 | `"PS5DLQ1\0"` |
| 8 / 12 / 16 / 20 | wersja (1 albo 2) / rozmiar nagłówka (32) / rozmiar wpisu (128 albo 193) / liczba wpisów (≤ 32) |
| 24 / 28 | CRC-32 wpisów / CRC-32 bajtów 0..27 |
| wpis +0 | appid (u32), op (u8), stan (u8), błąd (u8), podpowiedź (u8) |
| wpis +8 / +12 / +16 / +24 | nośnik (u32) / cel przeniesienia (u32) / dodano UTC (u64) / flaga sprzątania (u8), potwierdzenie zmiany wersji (u8), 6 B zer |
| wpis +32 | nazwa (96 B UTF-8, NUL) |
| wpis +128 | tylko wersja 2, gałąź Steam (65 B, NUL, pusta dla public) |

Bez danych konta, kluczy, kodów i ścieżek. Uszkodzony plik → pusta kolejka, `persist_error =
EBADMSG`, nadpisany przy następnym zapisie. Wersja nowsza → `ENOTSUP`, plik nigdy nie jest
nadpisywany (kolejka działa tylko w pamięci). Zapis wykonuje wyłącznie wątek pobierania
(po każdej zmianie); błąd zapisu ustawia `persist_error` i ponawia po 5 s (`DL_SAVE_RETRY_MS`;
bez pętli aktywnej i bez zalewu zdarzeniami 4213); zamknięcie zawsze próbuje zapisać ostatni raz.
Przy pełnej kolejce przy dodawaniu usuwany jest najstarszy zakończony wpis, ale nigdy taki,
który czeka na sprzątanie po anulowaniu.

Nazwa wyświetlana: tylko poprawny UTF-8 (formy nadmiarowe, surogaty, punkty kodowe powyżej
U+10FFFF, znaki sterujące C0/C1 zamieniane na `?`), cięta na granicy znaku.

## 9. Pamięć

| Element | Rozmiar |
| --- | --- |
| `DownloadManager` (kolejka, tabela 512 instalacji, 2 listy nośników) | 39 344 B |
| `Job` (+ `SteamAppInstallInfo` 30 952 B, depoty 536 B/szt.) | 6 728 B |
| bufory fragmentów | ≤ `DOWNLOAD_BUFFER_BUDGET` (16–64 MiB wg budżetu; typowo 17 buforów pobierania + 9 wyjścia ≈ 26 MiB dla fragmentów 1 MiB) |
| manifest + plan | wg [STEAM_DEPOTS.md](STEAM_DEPOTS.md) §5 / [INSTALL_STORE.md](INSTALL_STORE.md) (≈ 56 B/plik + 40 B/fragment; plan ≈ 9 B/plik + 4 B/fragment) |
| manifest w trakcie pobierania | ≤ min(64 MiB `STEAM_MANIFEST_MAX_BYTES`, zapas pamięci) |
| HTTP Cloud | 16 KiB nagłówki + 64 KiB bufor na żądanie |

Wszystko przez `memory_budget`; po `download_manager_destroy` licznik wraca do stanu sprzed
utworzenia (testy: 0). Klucze depotów i kody manifestów są czyszczone po użyciu.

## 10. Decyzje podjęte samodzielnie

1. Nowe „tryby” workera zrealizowane jako ogólne wywołania natywne (`NetworkNativeCall`
   z funkcją uruchamianą na workerze) zamiast numerów trybów: jednoslotowa kolejka zadań UI
   zostaje nietknięta, a typowane operacje CM (appinfo, własność depotu, klucz, kod manifestu,
   serwery CDN, bilet, Cloud) są funkcjami w `download_manager.c`.
2. Brak miejsca (`ENOSPC`) kończy się `PAUSED` z podpowiedzią, nie `FAILED` — gracz zwalnia
   miejsce i wznawia.
3. Anulowanie aktualizacji zostawia depoty już zatwierdzone przez tę aktualizację w nowej wersji
   (bez cofania plików); rekord wraca do `INSTALLED`, sprawdzenie pokaże dostępną aktualizację.
4. Sprzątanie anulowanej aktualizacji usuwa pliki robocze według udokumentowanego układu
   `install_store` (brak funkcji API do porzucenia sesji).
5. Cloud HTTP zawsze przez TLS (także gdy Steam poda `https=0`); hosty Steam obsługują HTTPS —
   do potwierdzenia na konsoli (lista prób).
6. Rezerwa 60 GiB dla `/data` (pomiar Playden z `app_paths.h`) dodawana do kontroli miejsca tylko
   w buildzie natywnym.
7. Postęp publikowany co ≥ 250 ms; zdarzenie `download.progress` co 5 % albo przy zmianie fazy.
8. `download_query_size` asynchronicznie na workerze (UI nie czeka na trwające pobieranie);
   sprawdzanie aktualizacji między zadaniami w wątku pobierania (wymaga odczytu rekordów z dysku),
   automatycznie dla wszystkich zainstalowanych gier po każdym zalogowaniu.

## 11. Diagnostyka (wyłącznie istniejące zdarzenia)

Nigdy: appid, nazwy, ścieżki, hosty, klucze, kody, tokeny.

| Zdarzenie | `result` | `error` |
| --- | --- | --- |
| `download.state` | `op×100 + stan` (101…506) | `DownloadError` |
| `download.state` | 4211 odzyskiwanie po starcie/hot-plug | liczba operacji |
| `download.state` | 4212 kolejka wczytana | liczba wpisów albo −errno |
| `download.state` | 4213 zapis kolejki nieudany | errno |
| `download.state` | 4216 „Sprawdź pliki” zakończone | uszkodzone fragmenty + brakujące pliki |
| `download.state` | 4217 sprzątanie po anulowaniu | 1 usunięto instalację, 2 przywrócono wersję, 3 naprawa → uszkodzona, 4 przerwany commit → uszkodzona |
| `download.state` | 4218 sprawdzenie aktualizacji (do 1.4.1; od 1.4.2 zastąpione przez 4274) | `DL_UPDATE_*` |
| `download.state` | 4274 sprawdzenie aktualizacji gry (od 1.4.2, [GAME_UPDATES.md](GAME_UPDATES.md)) | `DL_UPDATE_*` |
| `download.state` | 4275 aktualizacja dostępna, rozmiaru nie da się oszacować | 0 |
| `download.state` | 4276 nie zapisano stanu aktualizacji ani serwerów pobierania (ponowienie później) | 0 |
| `download.state` | 4220 hak `forget_account` po wylogowaniu / zmianie konta | liczba folderów gier |
| `download.state` | 4223 decyzja Cloud odrzucona (gra przenoszona/odinstalowywana) | 0 |
| `download.state` | 4225 depoty pominięte bez licencji (filtr pakietów + odmowy klucza) | liczba |
| `depot.failed` | 4225 odmowa klucza depotu niepodstawowego (pominięty, nie błąd zadania) | EResult |
| `depot.failed` | 4227 odmowa kodu żądania manifestu przed planem (dalej jak odmowa klucza: 4225/4226) | EResult |
| `depot.failed` | 4226 odmowa klucza depotu podstawowego przy potwierdzonym posiadaniu gry (inny depot gry ma klucz lub jest zainstalowany; pominięty, np. DiRT Rally 310563) | EResult |
| `download.progress` | promile pobranych bajtów | KiB/s (EMA) |
| `depot.stage` | 30 plan depotu | fragmenty do pobrania |
| `depot.stage` | 31 lista serwerów CDN | liczba serwerów |
| `depot.stage` | 32 depot zatwierdzony | zapisane pliki |
| `depot.stage` | 70 pierwsza odpowiedź 429 lub 503 dla fragmentu Epic/GOG (raz na status w pakiecie) | status HTTP |
| `depot.stage` | 4277 test serwerów pobierania zakończony (od 1.4.2) | liczba pomiarów |
| `depot.failed` | 4201 transport CDN fragmentu | `STEAM_IO_*` |
| `depot.failed` | 4203 status HTTP ≠ 2xx | status |
| `depot.failed` | 4204 fragment uszkodzony (deszyfrowanie/dekompresja/suma) | `STEAM_IO_*` |
| `depot.failed` | 4205 manifest (transport/parsowanie) | `STEAM_IO_*` |
| `depot.failed` | 4206 plan odrzucony / 3 rundy weryfikacji | `INSTALL_PLAN_*` / 0 |
| `depot.failed` | 4207 błąd magazynu instalacji / brak miejsca | errno |
| `depot.failed` | 4208 serwer wyłączony | sekundy |
| `depot.failed` | 4209 żądanie CM | EResult > 1 albo `STEAM_IO_*` / 1 (offline) |
| `depot.failed` | 4214 hak `prepare_game` odmówił | operacja |
| `depot.failed` | 4215 brak depotów do instalacji | liczba (≤ 0) |
| `depot.failed` | 4278 zmierzony serwer pobierania zawiódł, jego ocena unieważniona (od 1.4.2) | 0 |
| `depot.failed` | 4219 appinfo dla uruchamiania gry (`download_app_info`) nieudane | EResult > 1 albo 0 |
| `depot.failed` | 4224 lista DLC gry (`download_app_dlc`) nieudana | 0 |

Zdarzenia 4201/4203/4204 są ograniczone do 64 na zadanie (limit 16 384 zdarzeń na uruchomienie).
Moduły fali 1 emitują własne kody (`depot.stage` 1–8 i 20, `install.*`, `storage.target`,
`cloud.*`). Kody 4202 i 4210 z [STEAM_CDN.md](STEAM_CDN.md) nie są używane.

## 12. Znane braki

- Brak tokenu CDN dla 403, gałęzi chronionych hasłem, `encryptedmanifests` i `FreeToDownload` (aplikacja
  zawierająca to zawsze `depotfromapp`).
- Ten sam fragment występujący wielokrotnie w depocie jest pobierany dla każdego wystąpienia
  (ograniczenie `install_store`).
- ~~Faza kopiowania lokalnego i weryfikacji nie raportuje postępu~~ — od 2026-10-25 raportuje (§6).
- Wyniki już przetworzone w potoku w chwili wstrzymania są odrzucane (≤ 13 fragmentów pobieranych
  ponownie po wznowieniu).
- Jedno zadanie naraz (brak równoległych pobrań różnych gier).
- Brak automatycznego pobierania aktualizacji (tylko flaga „dostępna”; UI kolejkuje).
- Testy hosta zastępują `steam_depot.c` i `steam_cloud.c` fałszywkami (są testowane osobno
  przez WP-B/WP-G); selektor depotów w fałszywce odwzorowuje kontrakt `steam_depot_select`.
- (weryfikator) `download_query_size`: nieudane zapytanie (offline, brak licencji, brak depotów)
  nie jest widoczne — `size_known` po prostu zostaje 0. Fala 4: UI pokazuje „Rozmiar nieznany” po
  `UI_SIZE_TIMEOUT_MS` (20 s) bez odpowiedzi (`UiGameDetail.size_unknown`).
- ~~Decyzja konfliktu Cloud zapamiętuje ścieżki z chwili sprawdzenia~~ — fala 4: decyzja jest odrzucana
  na początku przeniesienia/odinstalowania tej gry (§3, `download.state 4223`).
- Zmiana języka gry nie pobiera nic sama: gra dostaje stan „aktualizacja dostępna” po następnym
  sprawdzeniu i nowe depoty dopiero po „Aktualizuj”. Depoty starego języka usuwa ta aktualizacja.
- (weryfikator) Worker sieci zeruje flagę anulowania przed wywołaniem natywnym; `network_cancel`
  naciśnięte dokładnie wtedy, gdy zadanie UI czeka w kolejce za wywołaniem natywnym, może zostać
  zgubione (zadanie trwające jest anulowane poprawnie). Bardzo wąskie okno, zostawione.
- (weryfikator) Wszystkie wywołania CM idą przez jeden worker: długa synchronizacja Cloud
  wstrzymuje w tym czasie sprawdzanie aktualizacji i etapy CM pobierania (pobieranie fragmentów
  z CDN trwa dalej).

## 13. Integracja (zmiany w cudzych plikach)

Opisane w raporcie końcowym WP-D i w DOWNLOADS_VERIFICATION.md §4.

## 14. Noc 2026-11-15: L2 (DLC, jedna pisownia, ścieżka steamapps)

Opis: [STEAM_INSTALL_L2.md](STEAM_INSTALL_L2.md). Skrót dla kolejki: `download_set_dlc` dodaje zadanie aktualizacji (DLC
wyłączone wypadają z wyboru depotów, ich pliki usuwa plan; ścieżki innych depotów zostają, `install_plan_keep`; nakładka na plik
wcześniejszego depotu → „Sprawdź pliki” po zadaniu), `download_query_dlc`/`download_dlc_status` dają listę DLC z rozmiarami,
`download_set_steam_path` przełącza ścieżkę steamapps; wybory w `.ps5steam/options.bin`, zapisywane przez wątek pobierania
(`apply_options`). Nowy manifest dostaje jedną pisownię folderów (`install_manifest_spell`), przed dużym manifestem zmniejszana jest
pamięć okładek. Nowe kody: `download.state 4270/4271/4273`, `depot.failed 4270/4272`.
