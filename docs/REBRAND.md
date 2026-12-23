# Pozycja 67 — rebranding na PS5 PC Game Launcher z migracją danych

[English version](en/REBRAND.md)

Stan: **zaimplementowane i przetestowane na hoście 2026-10-26 (noc)**; odbiór na PS5 rano (pierwszy start nowej
wersji = migracja). Projekt: `docs/research/DESIGN_H.md` §4 i decyzje §0a. Kod: `src/app_paths.c`
(`app_paths_rebrand`, `app_paths_rebrand_mount`, `app_paths_games_dir`, `app_paths_init`), `src/storage_targets.c`
(USB przy wykryciu), `src/download_manager.c` (`download_prepare_root` rejestruje hak USB), `src/main.c`
(powiadomienie o konflikcie). Testy: `tests/test_rebrand.py`, `tests/test_app_paths.py`, `tests/test_storage_targets.py`,
`tests/test_runtime_deploy.py`, `tests/test_payload_retention.py`, `tests/test_runtime_launch.py`.

## Nazwy

| Co | Przed | Po |
| --- | --- | --- |
| Nazwa wyświetlana (kafelek `param.json`, nagłówek UI, powiadomienia, nazwa urządzenia w Steam Guard, `machine_name` logowania CM, nazwa maszyny Steam Cloud, `creator` kafelków psfwd, domyślna nazwa gracza gbe) | PS5Steam | **PS5 PC Game Launcher** |
| Identyfikator techniczny (katalogi danych, pole `app` diagnostyki) | `ps5steam` | **`ps5pcgamelauncher`** |
| Makra C / zmienne środowiskowe testów | `PS5STEAM_*` | **`PS5PCGL_*`** (np. `PS5PCGL_BACKEND_NATIVE`, `PS5PCGL_UPDATE_GOLDEN`) |
| Prefiksy payloadów pldmgr, nazwy ELF w `dist/` | `ps5steam{diag,install,update,…}`, `ps5steam-*.elf` | `ps5pcgl{…}`, `ps5pcgl-*.elf`; stare wpisy `ps5steam…` nadal liczą się do limitu dwóch wersji i są sprzątane |
| Dziennik startu gier | `ps5steam-launch/1` | zapis `ps5pcgl-launch/1`, odczyt obu |
| Runtime (od `.37`, decyzja 2026-12-14, [RUNTIME_37.md](RUNTIME_37.md) §11): wersja, tag i zasoby wydania, manifest, korzeń zipa szablonu z budowy | `0.2.0-ps5steam.N`, `runtime-0.2.0-ps5steam.N`, `ps5steam-runtime.json`, `ps5steam-template-<v>.zip` z korzeniem `ps5steam/` | `0.2.0-ps5pcgl.N` (pierwsza `0.2.0-ps5pcgl.37`), `runtime-0.2.0-ps5pcgl.N`, `ps5pcgl-runtime.json`, `ps5pcgl-template-<v>.zip` z korzeniem `ps5pcgl/`; katalogi na konsoli (`pw-<v>`, `runtime/template/<v>`, `.kept-pw-<v>`, `.old-template-<v>`) idą za wersją; aplikacja i skrypty czytają obie rodziny |
| User-Agent (Steam CDN, transport, SteamGridDB) | `PS5Steam/1` | `PS5PCGameLauncher/1` |
| Title ID / contentId | `PPSA99587`, `UP9000-PPSA99587_00-PS5STEAM00000001` | Title ID **bez zmian** (nowy Title ID = nowa aplikacja, nowe przyznanie `/data`); contentId od 1.2.13 `XX0000-PPSA99587_00-PS5PCGL000000001` (bez prefiksu Sony, [RELEASE.md](RELEASE.md)) |

## Co celowo zostaje (decyzje nocy, do przeglądu rano)

1. **`.ps5steam/` w katalogach gier i kopie `*.ps5steam.exe`** — §0a.7 (zgodność z zainstalowanymi grami).
   Tak samo pozostałe nazwy wewnątrz folderów gier i prefiksów: `.ps5steam-steamclient/`, `ps5steam-layer.txt`,
   `ps5steam-client.txt`, sufiksy `.ps5steam-tmp` / `.ps5steam-part` (Steam Cloud i `runtime_write_atomic` je
   rozpoznają przy sprzątaniu; zmiana zostawiłaby nierozpoznane resztki), znacznik `drive_c/.ps5steam-template`.
2. **`/download0/ps5steam`** (stary prywatny katalog sprzed przyznania `/data`) — źródło starej migracji.
3. **Pakiet runtime do `.36` włącznie**: opublikowane wersje `0.2.0-ps5steam.N` (`.36`, zapas `.33` w `PPSA99995`) z ich
   `ps5steam-runtime.json`, korzeniem zipów `ps5steam/runtime/...` i nazwami zasobów — opublikowanych artefaktów się nie
   zmienia. **Od `0.2.0-ps5pcgl.37`** publiczne nazwy mówią `ps5pcgl` (tabela wyżej); `runtime_check` czyta oba
   manifesty (`ps5pcgl-runtime.json`, `ps5steam-runtime.json`) i liczy tylko ten pod nazwą rodziny jego wersji (prywatnie: tylko
   przypiętej; przy dwóch ten, którego pliki są na miejscu, najpierw nowszy), pin aplikacji niesie nazwę manifestu
   (`RUNTIME_PIN_MANIFEST`), `runtime_deploy.py` po samodzielnym wgraniu wycofuje manifest drugiej rodziny w PPSA99995, a `runtime_fetch` usuwa tylko starsze wydania ps5pcgl,
   zachowując `pw-0.2.0-ps5steam.36` i `.kept-pw-…` ([RUNTIME_FETCH.md](RUNTIME_FETCH.md) §13); `runtime_build.py`/`runtime_release.py` traktują obie rodziny jako jedną
   numerację (`.37` ps5pcgl po `.36` ps5steam, nowa wersja zawsze ps5pcgl), `runtime_deploy.py` mapuje korzenie `ps5steam/`,
   `ps5pcgamelauncher/` i `ps5pcgl/` (`console_name`). Zostają też: nazwy obrazów i wolumenów Dockera (`ps5steam-runtime-*`,
   `ps5steam-radv-*`), katalogi drzewa budowy, łatki prospero-win (prefiks tematu `ps5steam:` starszych), folder źródeł LGPL
   `ps5steam-source/` w pakiecie (ścieżki `files_in_repo` komponentów w locku), identyfikatory formatów
   (`ps5steam-runtime/1` w manifestach, `ps5steam-runtime-package/1`), wersje komponentów (`3.1.1-ps5steam.1` DXVK itd.).
4. **Presety wejścia `ps5steam-xinput/-wasd/-mouse/-arrows`** — zapisane w profilach gier użytkownika (`profiles/*.bin`)
   i w plikach `/data/prospero-win/input`; zmiana wymagałaby migracji profili. Komentarze w generowanych plikach
   mówią już „PS5 PC Game Launcher”.
5. **Znacznik kafelków psfwd `ps5steam-tile.json` / format `ps5steam-tile/1`** — po nim aplikacja rozpoznaje własne
   kafelki w `/data/homebrew/PPSA99xxx`; zmiana osierociłaby kafelki zrobione wcześniej.
6. **Przestrzeń nazw aktualizatora** `.ps5steam-old-<build>-<n>`, `.ps5steam-new-…`, `.ps5steam-update-lock`
   (w katalogu aplikacji) — przerwana aktualizacja starszej wersji nadal jest rozpoznawana.
7. **Tożsamość adaptera Epic** `ps5steam-epic-library/1` (SHA-256 w `metadata-epic.bin`) — zmiana unieważniłaby cache.
8. **Legacy serwis M1** (`service/`, protokół `PS5STEAM/1 … READY`, `urn:ps5steam:contract:v1`, nazwy w Keychain,
   CN certyfikatów w `scripts/service.py`) — zachowany backend testów regresji, nie rozwijamy go.
9. Stałe `APP_PATHS_OLD_NAME`, `APP_PATHS_OLD_DATA_ROOT` i rozpoznawanie starych nazw zostają w kodzie na stałe
   (konsola może być aktualizowana z dowolnej starszej wersji).

## Migracja (`app_paths_init` z przyznaniem `/data`, przed wątkami roboczymi)

Kroki (`app_paths_rebrand(old, new)`):

1. `lstat` obu katalogów: tylko stary → migracja; tylko nowy → dokończenie kroków 4–6, jeśli jest w nim
   `rebrand.pending` (oraz ponowienie samego runtime, jeśli wcześniej się nie udało); **oba → nic nie jest ruszane**
   (`rebrand.stage 90`), używany jest nowy, powiadomienie startowe mówi o konflikcie; żaden → świeża instalacja w nowym.
   Stary katalog będący dowiązaniem albo plikiem nie jest nasz: nigdy nie jest przenoszony ani śledzony.
   Nowa nazwa zajęta przez plik albo dowiązanie (nie nasz katalog): nic nie jest ruszane (`rebrand.stage 92`, `ENOTDIR`),
   a sesja używa **starego** katalogu (z kontem i grami), zamiast spaść do pustego `/download0/ps5steam`
   (przegląd 2026-10-26; tak samo wybór katalogu gier na `/data` i USB).
2. `rebrand.pending` zapisany w starym katalogu (`fsync` pliku i katalogu) — wędruje razem z katalogiem.
3. `rename(/data/ps5steam, /data/ps5pcgamelauncher)` — jedna atomowa operacja, bez kopiowania (sesja Steam/Epic,
   cache, profile, dziennik startu i **gry z `/data/…/games`** przechodzą razem). Błąd (`EXDEV`, `EBUSY`, `EACCES`…)
   → stary katalog obsługuje tę sesję (`rebrand.stage 91`, `AppRebrandReport.state = FALLBACK`), ponowienie
   przy następnym starcie.
4. `/data/ps5steam-runtime` → `/data/ps5pcgamelauncher-runtime` tak samo (stage 10 przeniesiony, 11 oba istnieją,
   12 błąd). Aplikacja czyta runtime z nowego katalogu, a gdy istnieje tylko stary — ze starego.
5. Odwołania w plikach prospero-win (zapis atomowy `<plik>.rebrand-tmp` + `rename`, tryb pliku zachowany, `0666`
   prefiksów zostaje):
   - zarządzane profile `/data/prospero-win/profiles/<dostawca>-<n>.profile` (`executable =`, `working_directory =`;
     i tak są generowane przed każdym startem), obce profile i `profiles.lst` (same nazwy) — bez zmian;
   - `user.reg`, `system.reg`, `userdef.reg` w `/data/prospero-win/prefixes/<dostawca>-<n>/` — m.in.
     `HKCU\Software\Valve\Steam\ActiveProcess` (`SteamClientDll*` trybu steamclient, i tak przepisywany przed
     startem) oraz ścieżki instalacji zapisane przez same gry.
   Dopasowanie: `<sep><segmenty montowania><sep>ps5steam` zakończone końcem składnika ścieżki, gdzie `<sep>` to `\`,
   `\\` (format `.reg`) albo `/`; wielkość liter dowolna (Wine); przed pierwszym separatorem nie może stać znak
   ścieżki (`/x/data/ps5steam` nie jest naszym katalogiem). `ps5steamx`, `ps5steam.bak`, `C:\games\ps5steam` zostają.
   `…\ps5steam-runtime` jest przepisywane tylko, gdy runtime został przeniesiony. Pliki > 8 MiB, dowiązania i pliki
   nieczytelne są pomijane (liczone, `rebrand.stage 93`). Ograniczenie: wartości zakodowane szesnastkowo
   (`hex(2):`/`hex(7):` UTF-16 w `.reg`) nie są przepisywane.
   `/data/prospero-win/logs/next.txt` zawiera tylko numer kolejnej sesji (bez ścieżek) — nic do zmiany.
6. `rebrand.done` (stały tekst) zapisany, `rebrand.pending` usunięty, `fsync` (stage 3 migracja, 4 wznowienie;
   20/21 liczba przepisanych profili/rejestrów).

Warunek „brak uruchomionej gry”: na PS5 działa jedna aplikacja pierwszego planu — start naszej aplikacji zamyka
tytuł runtime, więc gra nie działa w chwili migracji. Dzienniki startu (`launch/*.json`) przechodzą z katalogiem;
`profile_sha256` w dzienniku jest tylko informacyjny, więc przepisanie profilu nie psuje odzyskiwania sesji.
Pobieranie: wątek menedżera pobierania startuje dopiero po `download_prepare_root`.

Przerwanie w dowolnym miejscu (test `test_every_interruption_point_resumes_without_losing_data`, punkt po punkcie)
zostawia dane **dokładnie w jednym** z katalogów; kolejny start kończy pracę. Bez przyznania `/data` nic nie jest
ruszane (`/download0/ps5steam` jak wcześniej).

### USB

`storage_targets_refresh`: nośnik właśnie wykryty i gotowy (także każdy przy starcie aplikacji; nie przy przejściu
z `FULL`/`NOT_WRITABLE`), przechodzi
`app_paths_rebrand_mount(/mnt/usbN)` pod blokadą sond zapisu: `/mnt/usbN/ps5steam` → `/mnt/usbN/ps5pcgamelauncher`
(rename w obrębie woluminu exFAT) i przepisanie odwołań `Z:\mnt\usbN\ps5steam` w profilach/rejestrach (stage 30).
Katalog gier celu (`StorageTarget.games`) to nowy katalog, a gdy istnieje tylko stary (zmiana nazwy nieudana albo
jeszcze nie wykonana) — stary; gry pozostają widoczne. Sondy zapisu używają nazw `.ps5pcgl-probe-<pid>(.tmp)` (od 1.4.2), stare resztki
`.ps5steam-probe(.tmp)` i `.ps5pcgl-probe(.tmp)` są usuwane, obcy katalog o starej nazwie zostaje. Na pamięci rozszerzonej
(`/mnt/ext*`) stary folder `ps5steam` nie jest używany (`docs/EXTENDED_STORAGE.md`).

## Przegląd po wdrożeniu (2026-10-26, noc)

- **Token własności Epic** (`drive_c/.../Temp/<nazwa>.ovt`, sekret jednorazowy) ma nową nazwę `ps5pcgl-<n>.ovt`;
  `epic_scrub` usuwa teraz także plik o starej nazwie `ps5steam-<n>.ovt` (sesja przerwana na starszej wersji
  zostawiłaby go na dysku na zawsze). Test: `test_game_launch.test_epic_ownership_token_file_argument_and_cleanup`.
- Bufory przepisywanych profili/rejestrów są zerowane przed zwolnieniem (profil przerwanego startu Epic może zawierać
  słowa jednorazowe).
- Nowa nazwa zajęta przez plik/dowiązanie → stary katalog w tej sesji (wyżej, krok 1). Test:
  `test_rebrand.test_new_name_taken_by_a_file_keeps_the_old_folder_in_use`.
- Zmiana nazwy na USB tylko przy **wykryciu** nośnika (pierwsze odświeżenie listy albo slot wcześniej `ABSENT`).
  Wcześniej także przy przejściu `FULL`/`NOT_WRITABLE` → `READY`, czyli mogła trafić w trwające pobieranie do starego
  katalogu tego nośnika (po nieudanej pierwszej próbie). Teraz taki nośnik używa starego katalogu do ponownego
  podłączenia albo następnego startu. Test: `test_storage_targets.test_usb_folder_rebranded_once_when_detected`.

## Wycofanie (powrót do wersji sprzed pozycji 67)

Stara wersja aplikacji nie zna nowych ścieżek; dowiązań symbolicznych nie używamy (kod celowo je odrzuca).

1. Zainstaluj poprzednią wersję (aktualizatorem z `dist/known-good/…` albo `scripts/native_app.py repair`).
2. **Zanim ją uruchomisz**, menedżerem plików/FTP zmień nazwy: `/data/ps5pcgamelauncher` → `/data/ps5steam`,
   `/data/ps5pcgamelauncher-runtime` → `/data/ps5steam-runtime`, na każdym USB `ps5pcgamelauncher` → `ps5steam`.
   (`rebrand.done` może zostać — stara wersja go nie czyta.)
3. Profile prospero-win stara wersja i tak generuje przed każdym startem gry; ścieżki zapisane przez gry
   w rejestrach prefiksów wskazują nowy katalog — po wycofaniu mogą wymagać ręcznej poprawki (rzadkie).

Jeśli stara wersja zostanie uruchomiona bez zmiany nazw, utworzy nowy, pusty `/data/ps5steam` (logowanie QR od nowa).
Po ponownej aktualizacji powstaje **konflikt** (oba katalogi): używany jest nowy (z grami i sesją), stary zostaje
nietknięty, powiadomienie startowe o tym informuje — usuń go ręcznie po sprawdzeniu.

## Kafelek na Home — ponowna rejestracja (noc 2026-10-27, plan nocy pozycja 11)

Stan: **zaimplementowane i przetestowane na hoście**; próba na PS5 rano (procedura: `docs/DEPLOYMENT.md`
„Rano 2026-10-27: kafelek na Home”). Kod: `console/reregister_screen.c`, `scripts/native_app.py` (`reregister`,
`write_reregister_data`, `render_icon`). Testy: `tests/test_reregister.py` (21).

### Dlaczego kafelek ma starą nazwę i ikonę

Dwie niezależne przyczyny:

1. **Ikona pakietu się nie zmieniła.** `native_app.build` rysował `icon0.png` z napisem „PS5 / STEAM” także po
   rebrandingu. Teraz `render_icon` rysuje monitor z „PS5” i napisem „PC GAME LAUNCHER” (`ICON_SCRIPT`). Nowa ikona trafia
   na konsolę dopiero z następną aktualizacją (`update`; `icon0.png` jest plikiem pakietu, aktualizator ją podmienia).
2. **Metadane w pamięci podręcznej systemu.** Kafelek `PPSA99587` rejestruje ShadowMountPlus (SMP), który skanuje
   `/data/homebrew`. Według źródeł SMP (`sm_install.c` `mount_and_install`, `sm_scan.c`
   `handle_existing_directory_candidate`) przy rejestracji kopiuje `sce_sys` do `/user/app/<ID>/sce_sys`, `icon0.png`
   do `/user/app/<ID>/icon0.png`, `param.json` i obrazy do `/user/appmeta/<ID>/`, `param.json` do
   `/system_data/priv/appmeta/<ID>/` i woła `sceAppInstUtilAppInstallTitleDir` (wiersz tytułu w `app.db`).
   Gdy tytuł jest już w `app.db`, a `/user/appmeta/<ID>` istnieje i `mount.lnk` wskazuje ten sam folder, SMP tylko
   go **montuje ponownie** — nic nie kopiuje i nie rejestruje. Aktualizacja `param.json` w `/data/homebrew/PPSA99587`
   nie dociera więc ani do kopii w `/user/appmeta`, ani do nazwy w `app.db`. Title ID bez zmian, więc nic nie wymusza
   nowej rejestracji.

### Mechanizm (`native_app.py reregister --mode meta|full|restore`)

Osobny payload pldmgr (nie aplikacja: tytuł nie może wyrejestrować sam siebie). Tryb jest wkompilowany
(`-DREREGISTER_MODE`), payload osadza `param.json` i `icon0.png` (od wersji 1.0.0 także `pic0.dds` = `pic1.dds`, tło na Home —
[PACKAGING.md](PACKAGING.md)) **pakietu zainstalowanego na konsoli**
(`.toolchain/deployed/PPSA99587` — ostatnia udana aktualizacja) oraz rozmiar i SHA-256 jego plików (od 1.0.0: 10). Generator odmawia,
jeśli `param.json` nie ma nazwy „PS5 PC Game Launcher” we wszystkich `localizedParameters`. Gdy `dist/` różni się od
pakietu na konsoli, skrypt to wypisuje i używa wersji z konsoli (najpierw `update`).

Wspólne zasady: blokada `/data/ps5pcgl-reregister/.lock` (pozostała po awarii → etap 950, `EEXIST`; usunąć ręcznie),
kopie w `/data/ps5pcgl-reregister/` (płaskie nazwy `meta-<n>.bak`, `meta-<n>.none`, `package-<n>.bak` — nic, co SMP
uznałby za tytuł; poza `/data/homebrew`), zapis przez `<plik>.ps5pcgl-tmp` + `fsync` + sprawdzenie bajtów + `rename`,
dowiązania nigdy nie są śledzone ani zastępowane, brak usuwania rekurencyjnego. `/data/ps5pcgamelauncher` (sesje, cache,
gry) nie jest otwierany — tryb `full` sprawdza tylko, że istnieje.

| Tryb | Co robi | Ryzyko |
| --- | --- | --- |
| `meta` (domyślny) | Sprawdza, że pakiet na konsoli = osadzony (inaczej 951, nic nie zmienione). Zastępuje kopie `param.json`/`icon0.png` w 6 miejscach (wyżej) — od 1.0.0 także `pic0.dds`/`pic1.dds` w `/user/appmeta/<ID>` i `/user/app/<ID>/sce_sys` (razem 10) — bajtami pakietu; folder, którego nie ma, jest pomijany (903), brakujący plik w istniejącym folderze jest tworzony (904, znacznik `.none`). Najpierw wszystko sprawdza (dowiązanie/nie-plik → 952 bez zmian), potem kopie zapasowe (pierwszy oryginał zostaje, powtórka go nie nadpisuje), potem podmiana; błąd w trakcie → wycofanie wszystkich (954). Tryb pliku zachowany. Bez SMP i bez `app.db`. Idempotentny (powtórka: `905 0`). | Najmniejsze. Ikona powinna się zmienić po restarcie konsoli; **nazwa prawdopodobnie nie** (siedzi w `app.db`). |
| `full` | Wymaga `/data/ps5pcgamelauncher` (957) i pakietu = osadzony (951). SMP `POST /api/v1/games` musi znać `PPSA99587` w `/data/homebrew/PPSA99587` (inaczej 955/956 — nic nie zmienione). Kopia 8 plików pakietu (911, sprawdzona SHA-256), `POST /api/v1/games/uninstall {"title_id":"PPSA99587"}` (odmowa → 958 ze statusem SMP; brak odpowiedzi → 913 i dalsza obserwacja), sprawdzenie pakietu i odtworzenie z kopii plików, które uninstall uszkodził (914), `POST /api/v1/scan`, odpytywanie co 2 s do 120 s, aż SMP znów zgłosi tytuł jako zainstalowany (916; po połowie czasu, gdy tytułu brak, jednorazowo `manual/add` + `scan`, 915). Na końcu tryb `meta` (zwykle `905 0`, bo SMP skopiował już nowe pliki). | Kafelek znika na kilka-kilkanaście sekund. System przy odinstalowaniu może usunąć dane systemowe tytułu (dane pobierania `/download0` — po migracji tylko stara kopia sprzed `/data`). Nie wiadomo, czy uninstall SMP odmontowuje folder przed usunięciem `/user/app/<ID>` — stąd kopia i automatyczne odtworzenie pakietu. |
| `restore` | Przywraca kopie `meta-<n>.bak` (tylko gdy plik się różni) i usuwa pliki utworzone przez `meta` (tylko jeśli nadal mają nasze bajty); kopie zużyte są usuwane, kopie z folderu, którego już nie ma, zostają. Pliki pakietu różne od osadzonych odtwarza z `package-<n>.bak`, jeśli kopia ma właściwą sumę (inaczej tylko ostrzeżenie `install.error 960`). | Bez SMP. |

Payload kończy się powiadomieniem („Metadane kafelka odswiezone…”, „Kafelek zarejestrowany ponownie…”, „Przywrocono…”;
przy błędzie „Kafelek: rejestracja nieudana (etap N, blad E). Dane aplikacji nietkniete.”). Nazwa pliku pldmgr:
`ps5pcglreregister<build>.elf`, gdy `scripts/ps5.py` zna ten przedrostek, inaczej wspólna pula `ps5pcglrepair<build>.elf`
(limit dwóch wersji obowiązuje). Logi zbiera `native_app.py` (180 s).

Nie robimy: bezpośredniej edycji `app.db` (SQLite otwarty przez ShellUI — ryzyko uszkodzenia bazy całej biblioteki).

### Diagnostyka (`install.stage` / `install.failed`, `result` = kod, `error` = wartość/errno)

| Kod | Znaczenie |
| --- | --- |
| 900 | start (`error` = tryb 1/2/3) |
| 901 | pakiet zgodny z osadzonym (`error` = liczba plików) |
| 903 / 904 / 905 | `meta`: pominięte foldery / brakujące pliki do utworzenia / gotowe (`error` = zmienione pliki) |
| 910 | stan SMP przed (`error`: 1 oczekuje, 2 zarejestrowany) |
| 911 | kopia pakietu gotowa |
| 912 / 913 | uninstall przyjęty / bez odpowiedzi (`error` = errno) |
| 914 | odtworzone pliki pakietu (`error` = liczba) |
| 915 | wysłano `manual/add` |
| 916 | tytuł znów zarejestrowany (`error` = sekundy) |
| 920 / 921 | `restore`: przywrócone metadane / pliki pakietu |
| 950–961 (`install.failed`) | 950 blokada, 951 pakiet niezgodny, 952 kopia w pamięci podręcznej nie jest zwykłym plikiem, 953 zapis kopii zapasowej, 954 podmiana (wycofana), 955 SMP niedostępny, 956 SMP nie zna tytułu (`ENOENT`) / inny folder (`EEXIST`), 957 brak `/data/ps5pcgamelauncher`, 958 SMP odmówił uninstall (`error` = status), 959 brak ponownej rejestracji w czasie (`ETIMEDOUT`; `EALREADY` = SMP ani razu nie pokazał zmiany), 960 nie da się odtworzyć pakietu, 961 błąd przywracania |

## Diagnostyka `rebrand.stage` (INFO; wynik = kod etapu, błąd = errno lub liczba)

| Kod | Znaczenie |
| --- | --- |
| 3 / 4 | migracja `/data` wykonana / dokończona po przerwaniu |
| 10 / 11 / 12 | runtime przeniesiony / oba katalogi runtime / błąd zmiany nazwy runtime (errno) |
| 20 / 21 | liczba przepisanych profili / plików rejestru |
| 30 | katalog na USB przeniesiony |
| 90 | oba katalogi danych istnieją (konflikt, nic nie ruszone) |
| 91 | zmiana nazwy nieudana — stary katalog w tej sesji (errno) |
| 92 | błąd kroku po zmianie nazwy (errno); `rebrand.pending` powtórzy go przy następnym starcie |
| 93 | pominięte pliki (za duże, dowiązania, nieczytelne) |

Walidator `scripts/diagnostics.py` przyjmuje pole `app` `ps5pcgamelauncher` oraz `ps5steam` (stare logi).
