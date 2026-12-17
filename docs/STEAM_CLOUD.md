# Synchronizacja Steam Cloud — zadanie 53

[English version](en/STEAM_CLOUD.md)

Moduł `src/steam_cloud.{c,h}` synchronizuje zapisy jednej gry między konsolą
(folder gry + prefiks Wine prospero-win) a Steam Cloud zalogowanego konta.
Pobranie przed startem i wysłanie po zakończeniu gry, wykrywanie konfliktów
z decyzją użytkownika, kopia zapasowa obu stron przed każdą podmianą, tryb ręczny
(te same wywołania ze strony szczegółów gry). **Znaczniki czasu nigdy nie decydują.**

Źródła: research/STEAM_CLOUD_STEAMSTUB_GBE.md §1–2,
research/DESIGN_E_G.md (WP-G). Numery pól: SteamDatabase/Protobufs
`steammessages_cloud.steamclient.proto` (fakty). Projekt algorytmu (scalanie trójstronne,
ochrona pierwszego nadpisania, kopie obu stron, przerwanie przy zmianie numeru zmian,
tabela korzeni prefiksu) za playden-ps5 `cloud_sync`/`cloud_mapping` (GPL-3.0); kod C własny.

## Transport

- **CM:** wyłącznie metody usług `Cloud.<Metoda>#1` przez EMsg 151 (odpowiedź 147),
  wstrzykiwane przez `SteamCloudRpc`. Adapter `steam_cloud_rpc_cm(SteamCM*)` /
  `steam_cloud_rpc_native(SteamNative*)` wywołuje `steam_cm_request(cm,151,…,20 s)`;
  `forget` = `steam_cm_forget_reply` (czyści podpisane bilety). Bez komunikatów UFS.
  Używane: `GetAppFileChangelist` (zawsze pełna lista, odpowiedź „delta” = błąd),
  `ClientFileDownload`, `BeginAppUploadBatch`, `ClientBeginFileUpload`,
  `ClientCommitFileUpload`, `ClientDeleteFile`, `CompleteAppUploadBatchBlocking`,
  opcjonalnie `SignalAppLaunchIntent` (`steam_cloud_launch_intent`).
- **HTTP pobrań/wysyłek:** wstrzykiwany `SteamCloudHttp.send` (strumieniowo: treść
  żądania przez `body(offset,…)`, odpowiedź przez `sink`). Host `[A-Za-z0-9.-]`,
  ścieżka od `/` bez spacji/znaków sterujących, nagłówki bez CR/LF (≤ 32). Metody
  wysyłki tylko POST/PUT. `https` zgodnie z odpowiedzią Steam (integralność daje SHA-1
  z CM). **Integrator** podłącza tu klienta HTTP(S) opartego o `steam_transport`/`steam_cdn`
  (`download_cloud_http_send`).
- **Nagłówki ramki z biletu:** bilety Steam (S3) zawierają `Host: <url_host>` (także
  `Content-Length`/`Expect`/`Connection` w blokach wysyłki). Transport sam pisze `Host`,
  `Content-Length` i `Connection: close` i odrzuca żądanie, które podaje je ponownie — dlatego
  `steam_cloud` usuwa `Host` zgodny z `url_host` (bez wielkości liter, opcjonalny `:port`),
  `Content-Length` równy długości treści, `Connection` i `Expect` (bez 100-continue); `Host` innego
  serwera, inny `Content-Length` lub `Transfer-Encoding` → `E_PROTOCOL` (bilet odrzucony).
  Przed poprawką (build `0e41925d7608`) każde pobranie kończyło się `cloud.failed 6/10`
  (ETS2 227300: 74 pliki). `ClientFileDownload` wysyła `realm = 1` (globalny), jak klient Steam.
- Ścieżki URL i wartości nagłówków to podpisane sekrety: kopiowane do własnych buforów,
  czyszczone po użyciu, nigdy nie trafiają do logów/diagnostyki.

## Mapowanie `ufs` → pliki

Wejście: `SteamAppInstallInfo` (`has_cloud`, `cloud_quota`, `cloud_max_files`,
`cloud[]` = `root`, `path`, `pattern`, `recursive`, `os_*`). Reguła tylko innej
platformy (`os_other && !os_windows`) jest pomijana. Placeholdery `{64BitSteamID}`
i `{Steam3AccountID}` rozwijane SteamID właściciela.

| Korzeń (bez wielkości liter) | Folder lokalny |
| --- | --- |
| `gameinstall` | katalog gry (`game_root`) |
| `WinMyDocuments`, `SteamCloudDocuments` | `prefiks/drive_c/users/prospero/Documents` |
| `WinAppDataLocal` / `LocalLow` / `Roaming` | `…/AppData/Local` / `LocalLow` / `Roaming` |
| `WinSavedGames` | `…/Saved Games` |
| `WinProgramData` | `prefiks/drive_c/ProgramData` |
| `Root`, `WindowsHome`, `ROOT_MOD` | `prefiks/drive_c/users/prospero` |
| `SteamUserData`, `SteamUserBaseStorage`, nazwy „gołe” | `prefiks/drive_c/Program Files (x86)/Steam/userdata/<Steam3AccountID>/<appid>/remote` (= `local_save_path` gbe, `steamworks_remote_dir`) |
| inne (`MacHome`, `Linux*`, …) | nieobsługiwane → status `UNSUPPORTED` |

Foldery powłoki Wine są czytane z `prefiks/user.reg`
(`User Shell Folders`: `Personal`, `AppData`, `Local AppData`, GUID Saved Games
i LocalLow; wartości `%USERPROFILE%\…` lub `C:\…`), z tabelą powyżej jako zapasem.
Nazwy w chmurze: `%Korzeń%ścieżka/plik` (kanoniczna pisownia korzeni, aliasy jak wyżej)
lub nazwa gołą. Porównania bez wielkości liter (ASCII); `%Root%/dir` = `%Root%dir`.
Pisownia: plik pobrany do nowego miejsca dostaje pisownię nazwy z chmury (np. szesnastkowe
identyfikatory profili ETS2 wielkimi literami — system plików konsoli rozróżnia wielkość liter);
istniejący plik lokalny o innej wielkości liter jest tym samym slotem i zachowuje swoją pisownię.
Gry korzystające tylko z API (`ISteamRemoteStorage`; `ufs` ma jedynie `quota`/`maxnumfiles`, np. Trine 35700,
ETS2 227300) mają wyłącznie nazwy gołe → folder `remote` gbe (`local_save_path` warstwy Steamworks) 1:1,
z podfolderami tworzonymi w prefiksie; `\` w nazwie = separator folderu, nazwa przy wysyłce jak w chmurze.
Odrzucane (nigdy nie dotykane, liczone jako `unmapped`): `..`, `.`, ścieżki
bezwzględne, `:`, `\` po normalizacji, `%`/`{}` po rozwinięciu, znaki sterujące,
komponenty kończące się spacją/kropką, nieznane korzenie, pliki poza regułami.
Plik z chmury pasujący do dwóch slotów lub dwie nazwy na jeden plik lokalny → błąd
mapowania (bez zmian). Dowiązanie/folder w miejscu zapisu → `UNAVAILABLE`.

## Algorytm

**Sprawdzenie** (`steam_cloud_check`): lista z Cloud (duplikaty, brak SHA-1/rozmiaru,
zły indeks prefiksu → błąd protokołu) → skan lokalny (≤ 10 000 plików, ≤ 512 MiB,
plik ≤ 64 MiB, głębokość ≤ 16, bez dowiązań) → SHA-1 (mbedTLS) → stan uzgodniony
(baseline) → decyzja per plik (L lokalny, C chmura, B baseline; „równe” = rozmiar i SHA-1):

| Sytuacja | Akcja |
| --- | --- |
| L = C | bez zmian (`reupload_requested` → wysłanie) |
| tylko C | B = C → **konflikt** (usunięte tu celowo?), inaczej pobranie |
| tylko L | B = L → **konflikt** (usunięte w chmurze?), inaczej wysłanie |
| B = L | pobranie |
| B = C | wysłanie |
| inaczej | **konflikt** |
| Cloud „Forgotten”, gra niezainstalowana (dla `gameinstall`), dowiązanie | `UNAVAILABLE` (nietknięte) |
| Ścieżki PS5Steam w folderze gry (`.ps5steam/…`, `…/steam_settings/…`) | nigdy nie skanowane ani zapisywane (pozycje Cloud o takich nazwach są „unmapped”) |

**Ochrona pierwszego nadpisania:** jeśli ta konsola nigdy nie wysłała zapisów tej gry
(`uploaded=0`), a wysłanie zastąpiłoby **inny** plik w chmurze, wszystkie wysłania
stają się konfliktami (`first_overwrite`). **Konto:** bez baseline dla tego konta
wysłania wymagają potwierdzenia (`NEEDS_ACCOUNT`; `steam_cloud_resolve(...,confirm=1)`).
Sprawdzenie zgodnego stanu odświeża baseline (gdy konto zaufane lub coś się zgadza).

Statusy planu: `NONE` (gra bez Cloud — bez żadnego wywołania Steam; także sekcja `ufs` bez
quoty, limitu plików i lokalizacji Windows), `UNSUPPORTED`,
`UP_TO_DATE`, `READY`, `CONFLICT`, `NEEDS_ACCOUNT`. Podsumowanie (`steam_cloud_plan_summary`)
daje liczby, bajty i najnowszy czas UTC obu stron dla okna konfliktu; lista pozycji
(`steam_cloud_plan_item`) — nazwy tylko do wyświetlenia, nie do logów.

**Rozstrzygnięcie** (`steam_cloud_resolve`): `KEEP_LOCAL` → wysłanie / usunięcie
w chmurze, `KEEP_CLOUD` → pobranie / usunięcie lokalne — dla całego zestawu.

**Zastosowanie** (`steam_cloud_apply`, plan jednorazowy):

1. Ponowna lista; inny numer zmian → `E_CHANGED` (nic nie zmieniono).
2. Lokalne pliki do podmiany/usunięcia muszą być takie jak przy sprawdzeniu → inaczej
   `E_LOCAL_CHANGED` (nowszy zapis nigdy nie jest nadpisany).
3. Pobrania: bilet (`encrypted` → `E_ENCRYPTED`; `is_explicit_delete`/inny SHA-1/rozmiar →
   `E_CHANGED`), HTTP GET do `work/` (plik pusty: bez HTTP, sprawdzany SHA-1 pustej treści), ZIP (gdy `file_size ≠ raw_file_size`: pierwszy wpis,
   stored/deflate strumieniowo przez tinfl, CRC-32, bez szyfrowania/zip64), SHA-1 i rozmiar →
   **kopia lokalnego pliku** do `backup/<ts>/local/…` → zapis atomowy (plik tymczasowy
   `.<nazwa>.ps5steam-tmp` w folderze docelowym, fsync, rename, fsync folderu) →
   mtime = czas z chmury.
4. Usunięcia lokalne: kopia, potem `unlink`.
5. Wysłania/usunięcia w chmurze: ponowny SHA-1 plików, **kopia wersji z chmury** do
   `backup/<ts>/cloud/…`, `BeginAppUploadBatch` (`machine_name=PS5Steam`, `client_id`
   z `client-id.txt`; `app_change_number` ≠ 0 i ≠ plan+1 → zamknięcie partii z błędem,
   `E_CHANGED`), na plik: `ClientBeginFileUpload` (`can_encrypt=0`, bez kompresji;
   `encrypt_file=1` → `E_ENCRYPTED`), bloki HTTP (okna pliku czytane z dysku lub
   `explicit_body_data`; **każdy blok: 3 próby (przerwy 0,5 s i 1 s) przy statusach 408, 425, 429, 5xx i błędzie protokołu,
   5 prób (przerwy 1, 2, 4, 8 s) przy awarii sieci — DNS, połączenie/IO, przekroczony czas** (od 2026-10-25, sekcja „Awaria
   DNS po sesji”); każdą przerwę kończy anulowanie; nie są ponawiane anulowanie, pamięć i certyfikat; inne 4xx są ostateczne; PUT/POST
   podpisanego adresu z tymi samymi bajtami jest idempotentny, więc ponawiany jest też blok z utraconą odpowiedzią), `ClientCommitFileUpload` (uczciwe `transfer_succeeded`;
   `file_committed` musi być 1), potem `ClientDeleteFile`, na końcu
   `CompleteAppUploadBatchBlocking(1)`. Każdy błąd (także anulowanie) zamyka partię
   z `eresult=2`; commit z `transfer_succeeded=false` jest wysyłany także po anulowaniu w trakcie pliku.
6. Ponowna lista → nowy baseline = pliki zgodne bajt w bajt po obu stronach;
   `uploaded=1` po pierwszym wysłaniu. Nieudane zastosowanie **nie zmienia** baseline.

Kopie zapasowe: najnowsze **5** folderów `backup/<unix-ts>[-k]` (zawsze nowszy niż
istniejące, także w tej samej sekundzie).

## Pliki stanu (`state_root`, np. `<private_root>/cloud/<appid>/`, 0700, poza instalacją)

| Plik | Zawartość |
| --- | --- |
| `baseline.txt` | `version=1`, `account=<SHA-256("steam:<SteamID64>") hex>`, `change=`, `uploaded=0/1`, wiersze `sha1hex<TAB>rozmiar<TAB>nazwa` |
| `client-id.txt` | losowy niezerowy u64 (`np_random`) |
| `cloud.lock` | `flock` — druga synchronizacja tej gry → `E_BUSY` |
| `backup/<ts>/{local,cloud}/{game,prefix}/…` | kopie zapasowe (dane użytkownika, nie do logów) |
| `work/` | pliki tymczasowe pobrań, usuwane po każdym zastosowaniu |

Uszkodzony/obcy baseline = brak baseline (wysłania wymagają potwierdzenia konta).

## Kody błędów (`steam_cloud_failure_message` — po polsku)

1 argument, 2 transport CM, 3 odmowa Steam (EResult w `outcome.eresult`), 4 protokół,
5 brak prefiksu/folderu, 6 za duże, 7 IO lokalne, 8 chmura zmieniła się, 9 plik lokalny
zmienił się, 10 pobranie HTTP, 11 uszkodzony plik, 12 wysyłanie HTTP, 13 brak potwierdzenia
commit/partii, 14 szyfrowane, 15 wymagana decyzja, 16 wymagane potwierdzenie konta,
17 inne konto, 18 kopia zapasowa, 19 stan, 20 anulowano, 21 zajęte, 22 mapowanie,
23 plan nieaktualny/zużyty. Funkcje zwracają 0 albo `STEAM_IO_*`.

## Diagnostyka (`cloud.stage` / `cloud.failed`, tylko liczby)

| `result` | `cloud.stage` (`error`) | `cloud.failed` (`error`) |
| --- | --- | --- |
| 1 | start sprawdzenia (0) | sprawdzenie nieudane (kod błędu) |
| 2 | lista pobrana (liczba plików w chmurze) | — |
| 3 | skan lokalny (liczba plików) | — |
| 4 | plan gotowy (status) | — |
| 5 | start zastosowania (0) | zastosowanie odrzucone przed IO (kod) |
| 6 | zmiany lokalne (pobrania+usunięcia) | błąd na etapie pobrań (kod) |
| 7 | zmiany w chmurze (wysłania+usunięcia) | błąd na etapie wysyłania (kod) |
| 8 | baseline zapisany (liczba wpisów) | błąd końcowej listy/baseline (kod) |
| 9 | zamiar uruchomienia (liczba operacji) | błąd zamiaru (kod) |
| 10 | — | Steam odmówił (EResult) |
| 11 | — | nieudana próba bloku wysyłki: status HTTP albo kod `STEAM_IO_*` (ujemny); do 3 zdarzeń na blok (5 przy awarii sieci) |
| 12 | — | pobranie pliku z chmury ponawiane po awarii sieci przed pierwszym bajtem (`STEAM_IO_*`); do 4 zdarzeń na plik |
| 13 | — | lista zapisów oczekujących (`cloud-pending.bin`) nie zapisała się (`errno`) |

## Wysyłka przerywana raz (konsola, 2026-10-25, build `330982517608`)

Trine 4 po sesji: `cloud.stage 1, 2 (0 w chmurze), 3 (3 lokalne), 4 (plan 5), 5`, potem `cloud.failed 7/12`
(`E_UPLOAD`: blok HTTP wysyłki nie dał 2xx); następne uruchomienie: w chmurze już 2 pliki, `stage 7` (1 wysłanie),
`stage 8` (baseline 3). Dwa pierwsze pliki przeszły, trzeci zawiódł raz, a jedna nieudana próba porzucała całą partię.
Poprawki:

- `steam_cloud.c`: ograniczone ponawianie bloku (wyżej) i diagnostyka `cloud.failed 11` (status/kod każdej nieudanej próby —
  następny błąd pokaże przyczynę bez sekretów).
- `download_cloud_http_send` (`download_manager.c`): tymczasowe nagłówki 1xx (`100 Continue`, `103 Early Hints`, do 8) są
  pomijane zamiast kończyć żądanie błędem protokołu; `101` → błąd; odpowiedź na wysyłkę (bez `sink`) kończy się na
  statusie — treść nie jest czytana, więc 2xx bez długości zakończone resetem połączenia (bez `close_notify`) nie jest już
  błędem transportu.

Testy: `tests/test_steam_cloud.py::test_transient_upload_block_failures_are_retried` (500, utracona odpowiedź i błąd
transportu → sukces; 403 bez ponawiania), `test_upload_http_fault_commits_failure_honestly` (3× 500 → `E_UPLOAD`,
uczciwy commit, 3 zdarzenia `11/500`), `tests/test_download_manager.py::test_cloud_upload_reply_variants_are_not_transport_failures`.

## Awaria DNS po sesji i zapis oczekujący (konsola, 2026-10-25)

Car Mechanic Simulator 2021 po sesji: `cloud.failed 11/-4` (`STEAM_IO_DNS`) trzy razy w ≈ 2 s, potem `cloud.failed 7/12`
(`E_UPLOAD`) — trzy krótkie próby nie przeczekały chwilowej awarii resolvera tuż po powrocie aplikacji, a nieudane wysłanie
po sesji przepadało (następne uruchomienie gry pobierało starsze zapisy z chmury — chronione tylko przez konflikt). Zmiany:

- `net_platform.c` (np_lookup): pamięć podręczna i ponawianie zapytań DNS (zmiana prowadzącego).
- `steam_cloud.c`: polityka ponawiania zależna od rodzaju błędu — awaria sieci (DNS, połączenie/IO, czas) dostaje **5 prób
  z przerwami 1, 2, 4, 8 s** (≈ 15 s), odpowiedzi HTTP 408/425/429/5xx i błędy protokołu jak dotąd 3 próby (0,5 s, 1 s),
  4xx bez ponawiania; przerwy kończy anulowanie. Pobranie pliku z chmury (GET) zerwane przez sieć przed pierwszym bajtem
  też jest ponawiane tą samą polityką do świeżego pliku `download.part` (`cloud.failed 12`).
- **Zapis oczekujący** (`download_manager.c`, `<katalog prywatny>/cloud-pending.bin`, PrivateStore 0600): wiersze
  `<appid> <16 hex FNV-1a 64 SteamID>` — bez nazw i bez SteamID. Gra trafia na listę, gdy most odbiera wynik sesji (worker,
  zanim spróbuje wysłać; konto jeszcze nieznane = 0, „dowolne”) i gdy rusza synchronizacja `AFTER_SESSION`; schodzi z niej
  dopiero po synchronizacji tej gry, która się zastosowała albo nie miała nic do zrobienia (także `BEFORE_LAUNCH` — plan przed
  kolejnym uruchomieniem wysyła to, co zostawiła poprzednia sesja). Nieudana zostaje. `download_cloud_pending` (wątek UI) podaje
  gry oczekujące dla zalogowanego konta.
- Most (`ui_bridge.c`, `pending_poll`): po starcie aplikacji i zalogowaniu każda oczekująca gra dostaje jedną synchronizację
  `AFTER_SESSION` na uruchomienie aplikacji, po jednej, co ≥ 5 s, tylko gdy nic innego nie używa Steam Cloud i nie trwa
  uruchamianie ani wysyłanie wyniku sesji; gra z wyłączoną synchronizacją w profilu jest pomijana. Szczegóły gry pokazują
  „Steam Cloud: **Zapis oczekuje**” i wiersz „Zapis do chmury oczekuje na wysłanie.”; ekran wyniku sesji po błędzie:
  „Zapis do chmury oczekuje — ponowimy przy następnym starcie aplikacji.”.

Testy: `tests/test_steam_cloud.py::test_network_failures_are_retried_longer_and_cancel_stops_them`,
`::test_download_http_faults_leave_local_file_intact` (zerwane połączenie → ponowione pobranie),
`tests/test_download_manager.py::test_failed_upload_after_a_session_stays_pending_across_restarts_until_a_sync_applies`,
`tests/test_ui_bridge.py::test_cloud_switch_off_skips_both_syncs_and_pending_uploads_are_retried_at_start`.

## Synchronizacja wyłączona w profilu gry (2026-10-25)

Profil gry → **Synchronizacja Steam Cloud: Włączona** (domyślnie) / **Wyłączona** (`GameProfile.cloud_off`, rekord v4 —
patrz [GAME_PROFILES.md](GAME_PROFILES.md)). Wyłączona: uruchomienie pomija pobranie przed startem (krok „Steam Cloud:
pobieranie zapisów — wyłączone w profilu gry”), a powrót z gry nie wysyła zapisów (ekran wyniku: „Steam Cloud: wysyłanie
zapisów — wyłączone w profilu gry”, „Zapisy zostały tylko na konsoli”); gra nie trafia na listę zapisów oczekujących.
Most czyta przełącznik z zapisanego profilu na swoim wątku (po sprawdzeniu gry i przy odbiorze wyniku sesji), więc decyduje
stan po zapisie edytora. Ręczna synchronizacja ze szczegółów gry („Steam Cloud”) działa dalej — to jawna decyzja gracza.

## Wymagania i integracja

- Wywoływać w wątku, który ma sesję CM (worker sieci), z ≥ 512 KiB stosu
  (rekurencja skanu do 16 poziomów, bufory ścieżek 1 KiB).
- Kolejność startu gry: prefiks gotowy (WP-F) → `steamworks_apply` → `check` →
  (konflikt/konto: UI, WP-J) → `apply` → start; po wyjściu: `check` → `apply`.
- Pamięć: plan ≈ 60 KiB + ~200 B na plik; bufory 64 KiB; pobrania/wysyłki strumieniowo
  (bez całego pliku w RAM).
- Moduł nazwany `steam_*` (mbedTLS) — wykluczony z payloadu nieinteraktywnego.


## Chmura offline przy starcie gry (2026-10-26)

Synchronizacja przed grą, która nie może wystartować (`ENOTCONN`: brak konta/połączenia) albo kończy się błędem
transportu / „niegotowe” (`STEAM_CLOUD_E_TRANSPORT`, `STEAM_CLOUD_E_NOT_READY` → `UiCloud.offline`), nie zatrzymuje startu:
krok pominięty, notatka na ekranie startu; wysyłanie po sesji trafia na listę oczekujących i ponawia się później.


## Foldery różniące się wielkością liter (2026-10-26, build `52980392cf73`)

ETS2 na konsoli: wcześniejsza synchronizacja zostawiła `profiles/626b…/config.cfg`, kolejna pobrała resztę profilu pod
pisownią z chmury `profiles/626B…/` — system plików konsoli rozróżnia wielkość liter, więc powstały dwa foldery, a gra
(przez Wine) widziała profil bez `profile.sii` („Failed to load profile”). Od tej wersji nowy plik z chmury trafia do
**istniejącego** folderu o tej samej nazwie bez względu na wielkość liter (`fold_dirs`, jak w Windows). Test
`test_new_save_joins_an_existing_folder_spelled_in_another_case` działa na obrazie „Case-sensitive APFS” (dysk Maca
nie rozróżnia wielkości liter, więc wcześniejsze testy tego nie wykrywały). Istniejący podział u użytkownika naprawiony
ręcznie (plik `config.cfg` przeniesiony z weryfikacją SHA-1 zgodną z chmurą, stary folder usunięty).

## Noc 2026-11-15: foldery zapisów przed startem (L2)

`steam_cloud_prepare_folders` zakłada foldery reguł `ufs` (Windows) i `remote` gbe w prefiksie (0777, istniejąca pisownia, plik po
drodze = reguła pominięta) przed każdym startem gry Steam, także z wyłączoną synchronizacją; `cloud.stage 13` (liczba) /
`cloud.failed 13` (errno). Opis: [STEAM_INSTALL_L2.md](STEAM_INSTALL_L2.md) §4.

## Wynik ręcznej synchronizacji przy starcie gry (1.4.6)

Steam, Epic i GOG korzystają ze wspólnego miejsca na stan Cloud. Most UI odczytuje wynik ręcznej synchronizacji
przed ponowieniem lub synchronizacją poprzedzającą start gry. Pierwsze powiadomienie czeka na pokazanie klatki
albo upływ `UI_NOTICE_MS` ([GPU_RENDERER.md](GPU_RENDERER.md)). Po 10 s oczekiwania na wolne miejsce gracz może
pominąć synchronizację przed startem. Od 1.4.6 ta decyzja dotyczy tylko operacji rozpoczętej przez bieżący start gry.
Ręczna synchronizacja zachowuje wynik nawet wtedy, gdy zakończyła się między ostatnim odczytem stanu a decyzją gracza.
