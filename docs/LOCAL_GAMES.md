# Gry lokalne (dostawca `local`) — projekt MVP

[English version](en/LOCAL_GAMES.md)

Stan: projekt 2026-10-29 (noc, tylko host); **MVP zaimplementowane na hoście 2026-10-29** (§10), próba PS5 2026-10-29 (gra z USB
startuje); **etap 2 zaimplementowany na hoście 2026-10-29** (§11: zarządzanie, dane ze Steam, okładki, opisy), do prób PS5 L11+. Rozpoznanie: research/NEXT_PLATFORMS.md §1
(PC5 `title/pc5_source.c`, LGPL-2.1-or-later; Playden, GPL-3.0). Interfejs: [PROVIDERS.md](PROVIDERS.md),
[LIBRARY_PROVIDERS.md](LIBRARY_PROVIDERS.md), research/DESIGN_H.md §1.2.

Cel: gry Windows, które użytkownik sam skopiował na pendrive/dysk USB (`/mnt/usbN/Games/<folder>`) albo przez FTP do
`/data/ps5pcgamelauncher/local/<folder>`, pojawiają się w bibliotece jako platforma **„Lokalne”** i startują przez
istniejący potok `game_launch` (profil gry, prospero-win) — **bez konta, bez pobierania, bez Cloud**. Aplikacja ma
działać, gdy jedyną platformą są gry lokalne (wymóg: dowolny pojedynczy dostawca).

## 0. Zakres

| W MVP | Poza MVP (kolejne kroki) |
| --- | --- |
| Skan `<USB>/Games/*` (8 gniazd) i `<prywatny korzeń>/local/*` przy starcie, po podłączeniu/odłączeniu USB i z menu „Odśwież gry lokalne” | Foldery gier na szczycie dysku USB (PC5 skanuje też korzeń) |
| Nazwa = nazwa folderu (oczyszczona) | Nazwa z zasobu wersji PE (`ProductName`) — `pe_image.c` nie czyta dziś zasobów |
| Wybór `.exe`: ranking (rola z `pe_classify_path`, punktacja w stylu PC5, nagłówek PE) | Interpretacja `.bat/.cmd` (`pc5_batch_read`), `launch.txt` |
| Stabilny identyfikator `GAME_ID(PROVIDER_LOCAL, n)` z rejestru `local-ids.bin` | Gry, których nośnik odłączono, widoczne jako „Nośnik niedostępny” (dziś znikają do ponownego podłączenia) |
| Zakładka „Lokalne” (istniejące `UI_TAB_LOCAL`, logo „dysk”), odznaka, szczegóły, stan „Zainstalowano · USB 1” | „Kopiuj na konsolę” (USB → `/data`, z weryfikacją; zadanie kolejki `download_manager`) |
| Profil gry (istniejący edytor: `.exe`, argumenty, katalog, sterowanie, grafika) | Okładki po nazwie (SteamGridDB) i `steam_appid.txt` (okładka + warstwa Steamworks) |
| Start przez `game_launch` (gałąź `local`: bez licencji, bez SteamStub, bez warstwy Steamworks, bez Cloud) | Zachowanie zapisów przy usuwaniu, aktualizacja z nowszego folderu (PC5 §1.1 p. 6–7) |
| Opcjonalnie w MVP, jeśli starczy czasu: okładka `cover.jpg/.jpeg/.png` z folderu gry (≤ 2 MiB) | Kafelek gry na ekranie głównym dla gier z USB (wymaga próby; może działać bez zmian) |

Gra z USB działa **w miejscu** (jak „Graj z dysku” w Playden): `install_dir` profilu prospero-win to
`Z:\mnt\usbN\Games\<folder>` — potwierdzone na PS5 2026-10-25 (Kao uruchomione z `Z:\mnt\usb1\…`, `PROGRESS.md`).
Skan, start gry i dane gier tylko **czytają** folder gry (`opendir`, `stat`, `open(O_RDONLY)`). **Od etapu 2 (§11)** aplikacja
kopiuje, przenosi albo usuwa folder gry lokalnej **wyłącznie na wyraźne polecenie gracza** („Kopiuj na konsolę”, „Przenieś…”,
„Usuń grę…” z pytaniem) — jako zadanie kolejki `download_manager` z postępem i anulowaniem; żaden automat (skan, start, Cloud,
aktualizacje, sprawdzanie plików) nie zapisuje w folderze gry. Profil, prefiks Wine i `.profile` leżą jak zwykle w katalogu
prywatnym i `/data/prospero-win` (stem `local-<n>`) i nie są ruszane przez zarządzanie.

### Atrybucja

Reguły rankingu plików `.exe` i układ źródeł (`Games/` na nośniku) są **przepisane** na podstawie opisu działania PC5
(`title/pc5_source.c`, bornaradusin/PC5, LGPL-2.1-or-later) — bez kopiowania kodu. Nagłówek `local_games.c` zawiera
wzmiankę: „Heurystyka wyboru programu inspirowana PC5 (bornaradusin/PC5, LGPL-2.1-or-later), napisana od nowa.”.
`THIRD_PARTY.md` dostaje wpis informacyjny (bez sum — nie przypinamy źródeł).

## 1. Pliki

| Plik | Zmiana |
| --- | --- |
| `src/local_games.h`, `src/local_games.c` (**nowe**) | Czysta logika bez wątków: skan źródeł, inspekcja folderu (bounded walk), ranking `.exe`, nazwa, rejestr id (`local-ids.bin`), migawka `LocalGameTable`. Hostowo testowalna. |
| `src/local_library.h`, `src/local_library.c` (**nowe**) | Wątek roboczy „Lokalne”: skan przy starcie, po zmianie `StorageTargetList.generation` (sonda co 5 s), na polecenie „Odśwież”; publikuje migawkę (mutex) i część biblioteki `network_catalog_attach(…, PROVIDER_LOCAL, …)`. API dla mostka i potoku startu: `local_library_locate`, `local_library_info`, `local_library_scan_entries`, `local_library_command`, `local_library_status`. |
| `src/provider_local.c` (+ deklaracja w `provider.h`) (**nowe**) | `ProviderOps` „local” (`label` „Instalacja lokalna”): konto zawsze „podpisane” bez sieci (stuby), `library()` z migawki, okładki: `artwork_known` = gra w migawce, `cover` = `cover.*` z folderu (opcjonalnie) albo `STEAM_IO_NOT_FOUND`, `artwork_refs` 0, `asset` `STEAM_IO_NOT_FOUND`, `artwork_owner` „local”. Rejestrowany w `local_library_create`. |
| `src/game_launch.c`, `src/game_launch.h` | Gałąź `local`: `prepare_local_locked` (wzór `prepare_epic_locked` bez konta/nakładki/kodu wymiany), `each_file` dla `local` = przejście katalogu (`local_games_walk`), dopuszczenie `PROVIDER_LOCAL` w `game_launch_prepare/start` (gdy `ops->local_info`), nowe opcjonalne `GameLaunchOps.local_info`. |
| `src/ui_bridge_net.c` | `gl_locate`: `PROVIDER_LOCAL` → `local_library_locate`; `gl_installed`: dopisuje obecne gry lokalne (profiles.lst ich nie gubi); `gl_local_info`; `ui_bridge_net_set_local(LocalLibrary*)`; operacje mostka `local_scan`, `local_rescan`, `local_status`. |
| `src/ui_bridge.c`, `src/ui_bridge.h`, `src/ui_model.h` | `accounts_known` zawsze z bitem `PROVIDER_LOCAL`; wpisy lokalne dołączane do tabeli zainstalowanych (`InstallScanEntry`, stan `INSTALL_INSTALLED`, `target_id`); intencja `UI_INTENT_LOCAL_RESCAN`; Cloud przed/po starcie pominięty dla `local`; akcje instalacji/weryfikacji/przeniesienia/odinstalowania niedostępne dla `local`; model `UiLocal {feature, scanning, games, roots, last_error}`. |
| `src/ui_screens.c`, `src/ui_screens_system.c` | Szczegóły gry lokalnej: blok „Chmura” = „Niedostępna dla gier lokalnych”, brak „Odinstaluj/Sprawdź pliki/Przenieś”; pusta biblioteka: „…albo skopiuj gry do folderu Games na USB”; wiersz menu biblioteki „Odśwież gry lokalne”; ekran startu — kroki Cloud jako „pominięte”. |
| `src/download_manager.c` | Straż: każde zlecenie (instalacja, weryfikacja, aktualizacja, przeniesienie, odinstalowanie) dla `PROVIDER_LOCAL` → `-1`/`ENOTSUP` (nigdy nie dotyka plików gry lokalnej). Etap 2 (§11): osobne zlecenia `DL_OP_LOCAL_*` tylko przez `download_enqueue_local`. |
| `src/app_paths.c/.h` | `APP_PATH_LOCAL` = `<prywatny korzeń>/local` (tworzony przy starcie, `0777`, by FTP mógł tam kopiować; tylko gdy korzeń jest w `/data`). Migracja starego korzenia pomija `local` na poziomie 0 (nie kopiuje, nie usuwa — zostaje jak nieznany wpis). |
| `src/diagnostics.h/.c` | Zdarzenie `DIAG_LOCAL_SCAN` („local.scan”), kody §6. |
| `src/video_ps5.c` | Utworzenie `local_library_create(app_paths_private_root(), network)` po Epic; `ui_bridge_net_set_local`; zniszczenie przy wyjściu. |
| `Makefile` / `scripts/native_app.py` (lista źródeł) | Nowe pliki `.c`. |
| `tests/local_games_harness.c`, `tests/test_local_games.py` (**nowe**) | §7. |
| `tests/game_launch_harness.c`, `tests/test_game_launch.py` | Przypadki `local` (§7). |
| `tests/ui_bridge_harness.c`, `tests/test_ui_bridge.py` | Konto lokalne „znane”, wpisy zainstalowane, brak Cloud, intencja „Odśwież”. |
| `docs/LOCAL_GAMES_VERIFICATION.md` (**nowe**), `PROGRESS.md` (dziennik) | Odbiór: testy hosta + próba PS5 §8. |

## 2. Źródła i skan (`local_games.c`)

### 2.1 Korzenie

| # | Korzeń | Warunek | Klucz nośnika w id |
| --- | --- | --- | --- |
| 0 | `<prywatny korzeń>/local` (`APP_PATH_LOCAL`, zwykle `/data/ps5pcgamelauncher/local`) | katalog istnieje, korzeń w `/data` (bez przyznania `/data` nie jest tworzony ani skanowany; migracja `app_paths_migrate` nigdy go nie kopiuje ani nie usuwa) | `data` |
| 1–8 | `<mount>/Games` dla `StorageTarget` USB ze statusem `READY`, `READ_ONLY` albo `FULL` | `Games` dopasowane bez wielkości liter (`storage_name_compare_fold`) | `usb` |

- Gniazdo USB (`usb0`…`usb7`) **nie** wchodzi do klucza — ten sam pendrive w innym porcie daje te same id (profil,
  ulubione i czas zostają).
- Pomijane nazwy na poziomie folderów gier: zaczynające się od `.`, `$RECYCLE.BIN`, `System Volume Information`,
  `ps5pcgamelauncher`, `ps5steam` (nasze instalacje), nazwy z błędem `storage_name_component_check` (licznik
  `invalid_names`).
- Dowiązania symboliczne (`lstat`) pomijane na każdym poziomie (exFAT ich nie ma; `/data` może).

### 2.2 Limity (jawne)

```c
#define LOCAL_GAMES_MAX 512u          /* folderów gier w jednym skanie (wszystkie korzenie) */
#define LOCAL_ROOT_ENTRIES_MAX 4096u  /* wpisów czytanych z jednego katalogu korzenia */
#define LOCAL_DEPTH_MAX 6u            /* poziomów pod folderem gry (jak PC5_DEPTH) */
#define LOCAL_WALK_ENTRIES_MAX 50000u /* wpisów odwiedzanych w jednym folderze gry */
#define LOCAL_EXE_MAX 64u             /* kandydatów .exe zbieranych w folderze */
#define LOCAL_PE_PARSE_MAX 8u         /* kandydatów z najwyższą punktacją wstępną czytanych przez pe_parse */
#define LOCAL_NAME_MAX CONTRACT_MAX_NAME_UTF8_BYTES /* nazwa gry */
#define LOCAL_REGISTRY_MAX 4096u      /* kluczy w local-ids.bin (numery nigdy nie wracają do puli) */
#define LOCAL_KEY_MAX 772u            /* "usb/" + nazwa folderu (≤ 255 UTF-16 → ≤ 765 B UTF-8) + NUL */
#define LOCAL_COVER_MAX (2u*1024u*1024u) /* cover.* (opcjonalnie) */
```

Przekroczenie limitu nie przerywa skanu: folder albo wpis jest pomijany, licznik w `LocalScanStats` rośnie i trafia
do diagnostyki jako agregat. Skan sprawdza `atomic_int *cancelled` co katalog (zamknięcie aplikacji, „Odśwież”
w trakcie).

### 2.3 Inspekcja folderu gry

`local_games_inspect(dir, folder_name, cancelled, LocalGame *out, LocalScanStats *st)`:

1. **Przejście** (iteracyjne, stos ścieżek w `memory_alloc`, głębokość ≤ `LOCAL_DEPTH_MAX`): sumuje rozmiar plików
   (`size_bytes`, `size_complete=0` gdy przekroczono limit wpisów — wtedy UI pokazuje „Rozmiar nieznany”, nie
   zaniżoną liczbę), zbiera ścieżki względne `*.exe` (bez wielkości liter) do `LOCAL_EXE_MAX`; foldery pomocnicze
   (lista `TOOL_DIRS`/`ANTICHEAT_DIRS` z `pe_image.c` przez `pe_classify_path` na ścieżce) nie są wykluczane z sumy
   rozmiaru, tylko ich `.exe` dostają rolę ≠ gra.
2. **Punktacja wstępna** (bez czytania plików) — reguły napisane od nowa na wzór PC5:
   - rola `pe_classify_path`: `TOOL`/`ANTICHEAT`/`THIRD_PARTY` → kandydat odrzucony (`-1000`), `LAUNCHER` −40;
   - `-shipping` w nazwie +60 (Unreal: `Binaries/Win64/<X>-Win64-Shipping.exe`);
   - podobieństwo do nazwy folderu (porównanie znormalizowane: tylko litery/cyfry ASCII, małe litery; równe +40,
     jedno zawiera drugie +20);
   - głębokość: −5 za każdy poziom;
   - rozmiar: > 1 MiB → +6·⌊log2(MiB)⌋, ≤ 1 MiB −20 (stub startujący właściwy program).
3. **Nagłówek PE** dla `LOCAL_PE_PARSE_MAX` najlepszych: `pe_reader_file` + `pe_parse`. Nie-PE / błąd → odrzucony;
   `is_dll` → odrzucony; `arch` ∉ {32, 64} → odrzucony; `subsystem == CONSOLE` −30; `arch == 64` +10;
   `PE_IMPORT_ANTICHEAT` lub import „third party” → odrzucony z powodem.
4. **Wybór**: najwyższa punktacja; remis → mniejsza głębokość → większy plik → porządek bajtowy ścieżki
   (deterministycznie). Jedyny kandydat z rolą `LAUNCHER` (np. tylko `editor.exe`) jest dopuszczony (jak PC5 „lone
   program”). Brak kandydata → gra **jest** w bibliotece z `exe[0]==0` i `problem=LOCAL_PROBLEM_NO_EXE`; szczegóły:
   „Nie znaleziono programu gry — wybierz plik w profilu gry.”; start kończy się `GAME_LAUNCH_E_EXECUTABLE`
   (edytor profilu pozwala wskazać `.exe` ręcznie: `game_launch_list_files` dla `local` korzysta z tego samego
   przejścia).
5. **Nazwa**: nazwa folderu → kontrolne znaki na spację, niepoprawny UTF-8 → `?`, przycięcie spacji, ≤ `LOCAL_NAME_MAX`
   na granicy znaku (jak `clean_name` w `runtime_prospero.c`). `_` pozostaje (nie zgadujemy).

Skan **nie zapisuje** wyniku wyboru `.exe` do profilu — robi to dopiero `prepare` (jak dla Steam/Epic: wykrycie →
`game_profile_apply_detection`), więc ręczny wybór gracza (`GAME_OVERRIDE_EXECUTABLE`) zawsze wygrywa.

### 2.4 Struktury

```c
enum {LOCAL_ROOT_DATA=0,LOCAL_ROOT_USB=1};
enum {LOCAL_PROBLEM_NONE=0,LOCAL_PROBLEM_NO_EXE=1,LOCAL_PROBLEM_UNSUPPORTED=2 /* anti-cheat / launcher wydawcy */};
typedef struct {
    uint32_t id;                    /* GAME_ID(PROVIDER_LOCAL,n) */
    uint32_t target_id;             /* STORAGE_ID_INTERNAL / STORAGE_ID_USB(slot) */
    uint8_t root_kind,arch,problem,size_complete;
    uint64_t size_bytes;
    char dir[STORAGE_PATH_MAX];     /* absolutna ścieżka folderu gry (nigdy w logach) */
    char exe[PE_PATH_MAX];          /* względna, '/'; "" brak */
    char name[LOCAL_NAME_MAX+1];
} LocalGame;
typedef struct {
    uint32_t roots_scanned,roots_absent,folders,games,no_exe,unsupported,invalid_names,skipped_symlinks,
             limit_games,limit_entries,limit_exe,duplicates,registry_new,registry_full;
} LocalScanStats;
typedef struct {LocalGame *games;uint32_t count;uint32_t generation;LocalScanStats stats;} LocalGameTable; /* sort po id */

int local_games_scan(const StorageTargetList *targets,const char *data_root,LocalRegistry *registry,atomic_int *cancelled,
                     LocalGameTable *out);          /* 0; -1 errno (ENOMEM, ECANCELED); out->games z memory_alloc */
void local_games_table_free(LocalGameTable *t);
const LocalGame *local_games_find(const LocalGameTable *t,uint32_t id);   /* bsearch */
int local_games_walk(const char *dir,LocalVisit visit,void *ctx,atomic_int *cancelled); /* te same limity; dla game_launch */
int local_games_to_apps(const LocalGameTable *t,ContractApp **apps,uint32_t *count);   /* app_type 0, has_playtime 0 */
```

Pamięć: `LocalGame` ≈ 2,4 KiB → 512 gier ≈ 1,2 MiB z `memory_alloc` (licznik wraca do zera po `table_free`).

## 3. Identyfikator gry

- **Klucz**: `"<data|usb>/"` + nazwa folderu złożona (fold) jak `storage_name_hash_fold` — exFAT nie rozróżnia
  wielkości liter, więc `Games/Foo` i `Games/FOO` to ta sama gra. Ścieżka względna to sama nazwa folderu (gry leżą
  dokładnie jeden poziom pod korzeniem).
- **Numer**: `n0 = FNV-1a32(klucz) & 0x0fffffff` (0 → 1). Rejestr `local-ids.bin` (PrivateStore, 0600, zapis atomowy:
  nagłówek `"LCID"`, wersja 1, `count` u32 LE, wpisy `{u32 n, u16 len, klucz}`; plik ≤ 4 MiB, każdy wpis sprawdzany: n w 1…2^28−1, unikalny, klucz UTF-8 ≤ `LOCAL_KEY_MAX`) mapuje klucz ↔ numer.
  - klucz znany → jego numer (stabilny, nawet gdy później pojawiła się kolizja);
  - nowy klucz, `n0` wolny → `n0`; zajęty przez inny klucz → **sondowanie** `n_k = FNV-1a32(klucz + "#" + k) & 0x0fffffff`,
    k = 1…16, potem liniowo `+1` (z pominięciem 0); licznik `duplicates`/kolizji w statystyce;
  - rejestr pełny (`LOCAL_REGISTRY_MAX`) → gra pominięta (`registry_full`, diagnostyka), nigdy wspólny numer.
- Rejestr nieczytelny/uszkodzony → praca na pustym rejestrze w RAM (numery = `n0`, czyli te same co z rejestrem w
  braku kolizji), zapis nie nadpisuje uszkodzonego pliku (zostaje `local-ids.bin.bad`); diagnostyka kod 7.
- Ten sam klucz dwa razy w jednym skanie (ten sam folder na dwóch pendrive'ach albo `usb0`+`usb1`) → bierze się
  pierwszy w kolejności korzeni (data, usb0…usb7), reszta pominięta (`duplicates`). Folder w `/data/…/local` i na
  USB to **różne** gry (różne klucze) — celowo: kopia na konsoli ma własny profil.
- **Etap 2 (§11.4)**: „Przenieś…” przepina klucz w rejestrze (`local_registry_rekey`) — przeniesiona gra zachowuje numer, więc
  `GAME_ID`, profil, ulubione, prefiks i czas gry; „Kopiuj na konsolę” tworzy nowy klucz i nowy numer (osobna gra).
- Stem plików: `local-<n>` (`game_id_stem`), prefiks Wine `prefixes/local-<n>`, profil `profiles/local-<n>.bin`.

## 4. Biblioteka i wątek (`local_library.c`)

- `local_library_create(private_root, NetworkClient*)`: rejestruje `provider_local_ops()`, ładuje rejestr, tworzy
  `APP_PATH_LOCAL`, startuje wątek (stos 256 KiB). Pierwszy skan od razu.
- Pętla (tick 5 s, `pthread_cond_timedwait`): `storage_targets_presence` (tylko `stat`/`statfs` punktu montowania i
  flaga tylko-do-odczytu — **bez** sondy zapisu, którą robi wyłącznie `download_manager`; zmiana `generation` także przy
  innym `st_dev` albo rozmiarze nośnika w tym samym gnieździe, nigdy przy FULL↔READY) → przy zmianie
  `generation` albo poleceniu `LOCAL_CMD_RESCAN` → skan → zamiana migawki pod mutexem → `local_games_to_apps` →
  `network_catalog_attach(c, PROVIDER_LOCAL, apps, n)` (0 gier → część znika; przy braku innych części biblioteka
  wraca do stanu „brak biblioteki”). `EAGAIN` z attach → ponowienie przy następnym ticku.
- **Wyjęty USB**: (a) między skanami — następny tick widzi zmianę `generation` i gry znikają; (b) w trakcie skanu —
  `opendir/stat` zwracają błąd, folder pomijany, skan kończy się normalnie; (c) w trakcie gry — jak dla instalacji na
  USB dziś (prospero-win); (d) `local_library_locate` sprawdza `stat(dir)` i `st_dev` ze skanu przed zwróceniem 0,
  inaczej 3 („Nośnik z grą jest niedostępny.”) — imiennik na innym pendrive w tym samym gnieździe nie zostanie uruchomiony;
  (e) błąd `readdir` w trakcie przejścia folderu gry → folder pomijany w tym skanie (bez częściowego rozmiaru oznaczonego
  jako pełny i bez werdyktu „brak programu”).
- API (wszystkie nieblokujące, migawka pod mutexem):
  - `int local_library_locate(LocalLibrary*,uint32_t id,char *dir,size_t cap)` → 0 / 1 nieznana / 3 nośnik niedostępny;
  - `int local_library_info(LocalLibrary*,uint32_t id,LocalGame *out)` → kopia wpisu (exe, arch, problem, rozmiar);
  - `unsigned local_library_scan_entries(LocalLibrary*,InstallScanEntry *out,unsigned cap)` → wpisy „zainstalowane”
    (`state=INSTALL_INSTALLED`, `record=0`, `target_id`, `size_on_disk` = `size_bytes` gdy `size_complete`, inaczej 0
    + flaga nieznanego rozmiaru);
  - `int local_library_command(LocalLibrary*,int cmd)` (`LOCAL_CMD_RESCAN`);
  - `void local_library_status(LocalLibrary*,LocalStatus*)` (`scanning`, `games`, `roots_usb`, `last_scan_utc`,
    `revision`, statystyki-agregaty).
- Metadane: brak `metadata-local.bin` w MVP (biblioteka lokalna jest zawsze aktualna po skanie, start trwa <1 s dla
  typowych 5–20 gier). Czas gry: `has_playtime=0` (brak danych ≠ 0); „Ostatnio grane” z profilu działa jak dla innych.

## 5. Start gry (`game_launch.c`)

`game_launch_prepare(ops, id)` dla `PROVIDER_LOCAL` (gdy `ops->local_info`) → `prepare_local_locked`:

| Etap | Gra lokalna |
| --- | --- |
| 1 RUNTIME | jak Epic (wymaga `/data`, runtime OK) |
| 2 INSTALL | `ops->locate` → katalog; 3 → „Nośnik z grą jest niedostępny.”; brak rekordu instalacji (nie wymagany) |
| 3 LICENSE | pominięty (brak konta); `problem==UNSUPPORTED` → `GAME_LAUNCH_E_UNSUPPORTED` „niewspierane: wymaga launchera wydawcy albo anti-cheat” — chyba że gracz wybrał plik w profilu (`GAME_OVERRIDE_EXECUTABLE`): wtedy oceniane są importy wybranego pliku (etap 4) |
| 4 EXECUTABLE | `ops->local_info` → `exe` skanu (pewność 1) albo override profilu; `collect_files` przez `local_games_walk` (markery SDL/Unity/Rewired, `ddraw.dll`, `steam_api*.dll`); `pe_parse`; `game_profile_apply_detection` |
| 5 DRM | **pominięty** w MVP (SteamStub na kopii z PC: zgłoszony jako DRM z wykrycia profilu; brak zdejmowania — wymagałby zapisu kopii obok gry na USB) |
| 6 STEAMWORKS | **pominięty** (gbe wymaga AppID: `steam_appid.txt` — poza MVP; gra z `steam_api` może nie wystartować — zgodność ustala próba) |
| 7 PREFIX | jak Epic (`prefixes/local-<n>`), `prefix_registries` |
| 8 PROFILE | `build_spec` (`install_dir` = folder na USB/`/data`), `runtime_profile_render/install` |

`game_launch_start`: ścieżka ogólna (bez Epic, bez obecności Steam). `game_launch_finish`: `merge_session` (zgodność
z wyniku sesji) jak dla Steam. `game_launch_release/forget`: nie dotyczy (nic nie zapisujemy w folderze gry).
`game_launch_list_files` (wybór `.exe` w edytorze profilu): gałąź `local` przez `local_games_walk`.
`game_launch_profiles_cleanup`: `gl_installed` zwraca też obecne gry lokalne, więc ich wpisy w `profiles.lst` zostają
(odłączony USB → wpis wypada, następny start dopisuje go pierwszy — jak dziś dla instalacji na USB).

`GameLaunchOps` dostaje:

```c
/* Local games (docs/LOCAL_GAMES.md; NULL: local games are not launched): the scan's entry of id (exe, arch, problem). 0 or -1. */
int (*local_info)(void *context,uint32_t id,char *exe,size_t capacity,uint8_t *arch,uint8_t *problem);
```

## 6. Diagnostyka

Nowe zdarzenie `DIAG_LOCAL_SCAN` („local.scan”, INFO). Tylko kody i agregaty — **żadnych nazw folderów, nazw gier,
ścieżek ani etykiet woluminów**.

| `result` | Znaczenie | `error_number` |
| --- | --- | --- |
| 1 | skan rozpoczęty (przyczyna) | 1 start, 2 zmiana nośników, 3 „Odśwież” |
| 2 | skan zakończony | liczba gier (≤ 512) |
| 3 | korzeń pominięty | errno (`ENOENT` brak `Games`, `EIO`, `ENXIO` …) |
| 4 | limit `LOCAL_GAMES_MAX` | liczba pominiętych folderów |
| 5 | limit wpisów / głębokości w folderze gry | liczba takich folderów |
| 6 | duplikaty kluczy | liczba |
| 7 | rejestr nieczytelny | errno |
| 8 | rejestr: zapis nieudany | errno |
| 9 | rejestr pełny | liczba pominiętych gier |
| 10 | folderów bez programu gry | liczba |
| 11 | niepoprawne nazwy / dowiązania pominięte | liczba |
| 12 | `network_catalog_attach` nieudane | errno |
| 13 | skan anulowany | 0 |
| 14 | gry lokalne poza tabelą zainstalowanych (`UI_INSTALLED_MAX` = 256 wspólne z instalacjami Steam/Epic; zmiana liczby) | liczba |
| 40–44 | „Dostęp przez sieć” (1.4.5): start nieudany / uruchomiony / błąd gniazda / zatrzymany / zlecono zatrzymanie przed startem gry — [LAN_ACCESS.md](LAN_ACCESS.md) §4 | errno albo liczba plików |

Start gry lokalnej: istniejące `runtime.stage/failed` (800–849) bez zmian; dodatkowy kod `DIAG_RUNTIME_STAGE` **861**
`DIAG_LOCAL_PREPARED` „przygotowanie gry lokalnej” (`error_number` = `root_kind`: 0 `/data`, 1 USB, 2 pamięć rozszerzona `/mnt/ext*` — [EXTENDED_STORAGE.md](EXTENDED_STORAGE.md); 851–860 są zajęte — sprawdzone 2026-10-29).

## 7. Testy (host)

`tests/test_local_games.py` (harness C z ASan/UBSan, `storage_targets_set_roots_for_test(tmp/data, tmp/mnt, 0)`,
programy PE z `tests/make_test_pe.py`):

1. `test_scan_usb_games_folder` — `usb1/Games/{A,B}` → 2 gry, `target_id=STORAGE_ID_USB(1)`, nazwy z folderów, sort po id.
2. `test_scan_data_local_folder` — `<private>/local/C` → gra `root_kind=data`.
3. `test_games_folder_case_insensitive` — `GAMES/`, `games/` rozpoznane.
4. `test_skips_system_and_own_folders` — `$RECYCLE.BIN`, `.hidden`, `ps5pcgamelauncher`, `System Volume Information` pominięte.
5. `test_folder_without_exe_listed_with_problem` — folder z samymi `.txt` → `problem=NO_EXE`, `exe=""`.
6. `test_rank_prefers_shipping_over_stub` — `X.exe` (stub 200 KiB) + `Binaries/Win64/X-Win64-Shipping.exe` (3 MiB) → Shipping.
7. `test_rank_rejects_uninstaller_crash_launcher_tools` — `unins000.exe`, `CrashReporter.exe`, `UnityCrashHandler64.exe`,
   `vc_redist.x64.exe`, `_CommonRedist/…` → wybrany program gry; tylko `Launcher.exe` → wybrany jako jedyny.
8. `test_rank_rejects_non_pe_and_dll_and_arm64` — `.exe` będący tekstem, DLL z rozszerzeniem `.exe`, ARM64 → odrzucone.
9. `test_rank_prefers_name_like_folder_and_shallow` — remis rozstrzygany nazwą, potem głębokością, potem rozmiarem.
10. `test_depth_and_entry_limits` — `.exe` na głębokości 7 nieznaleziony; 50 001 wpisów → `size_complete=0`, licznik 5.
11. `test_games_limit` — 513 folderów → 512 gier + statystyka.
12. `test_symlinks_skipped` — dowiązanie do katalogu i do `.exe` pominięte.
13. `test_id_stable_across_slot_and_rescan` — ten sam folder w `usb0`, potem `usb3` → to samo id; ponowny skan → to samo id.
14. `test_id_case_fold` — `Foo` i `FOO` → to samo id; w jednym skanie → duplikat pominięty.
15. `test_id_collision_probe` — wymuszona kolizja (hak testowy hasza) → różne numery, oba trwałe po ponownym wczytaniu rejestru.
16. `test_registry_corrupt_and_full` — uszkodzony plik → praca w RAM, `.bad`; pełny rejestr → gra pominięta, kod 9.
17. `test_usb_removed_mid_scan` — hak testowy usuwa katalog w trakcie przejścia → skan kończy się, gra pominięta, bez wycieku.
18. `test_names_cleaned` — znaki kontrolne, niepoprawny UTF-8, nazwa > limitu → oczyszczona na granicy znaku.
19. `test_no_writes_in_game_folder` — po skanie i `local_games_walk` drzewo gry bajt w bajt i `mtime` bez zmian.
20. `test_memory_returns_to_zero` — `memory_stats()` — licznik w użyciu wraca do wartości sprzed testu po `table_free`/zwolnieniu rejestru.
21. `test_diagnostics_have_no_names` — przechwycone `diag_emit` zawierają tylko liczby (żadnych bajtów nazw/ścieżek).

`tests/test_library_merge.py`: część `PROVIDER_LOCAL` sama i z Epic (zakładka, `provider_games[3]`).

`tests/test_game_launch.py`: `test_local_prepare_builds_profile_from_usb_dir` (Z:\mnt\usb1\Games\X\…), 
`test_local_profile_override_wins`, `test_local_drive_missing` (locate 3 → `NOT_INSTALLED`/ENODEV),
`test_local_no_exe` (`E_EXECUTABLE`), `test_local_unsupported`, `test_local_without_ops_refused` (`local_info` NULL →
`E_UNAVAILABLE`), `test_local_no_steamworks_no_unwrap` (folder gry niezmieniony).

`tests/test_ui_bridge.py`: konto lokalne zawsze „znane” (brak monitu logowania), gra lokalna „Zainstalowano · USB N”,
Cloud pominięty przy starcie, akcje usuwania/weryfikacji niedostępne, intencja „Odśwież” wywołuje operację,
biblioteka z samymi grami lokalnymi jest używalna (`network_library_usable`).

`tests/test_download_manager.py`: zlecenia dla `PROVIDER_LOCAL` → `ENOTSUP`.

Podgląd UI (`make preview-ui2`): sceny ze zmianą — szczegóły gry lokalnej (nowa scena), pusta biblioteka (tekst),
menu biblioteki („Odśwież gry lokalne”), zakładki z „Lokalne”. Wzorców (golden) nie aktualizujemy w nocy — lista
zmienionych PNG trafia do raportu.

## 8. Próba PS5 (kryteria odbioru)

Przygotowanie: pendrive exFAT z `Games/<gra A>` (prosta gra DirectX 9/11 bez DRM, np. darmowa z itch.io) i
`Games/<gra B>` (Unreal z `-Shipping.exe` albo Unity z `UnityCrashHandler64.exe`); trzecia gra przez FTP do
`/data/ps5pcgamelauncher/local/<gra C>`.

| # | Próba | Kryterium |
| --- | --- | --- |
| L1 | Start aplikacji **bez kont** Steam i Epic, pendrive włożony | Biblioteka pokazuje A, B, C; logo „dysk” na okładkach; brak monitu logowania |
| L2 | Zakładki przy Steam lub Epic zalogowanym | Zakładka „Lokalne” z licznikiem 3; L1/R1 przechodzą |
| L3 | Szczegóły B | Nazwa z folderu, „Zainstalowano · USB N”, rozmiar, Chmura „Niedostępna…”; brak „Odinstaluj” |
| L4 | Start A z USB | Gra startuje (`Z:\mnt\usbN\Games\…`), po wyjściu zgodność zapisana, „Ostatnio grane” ustawione |
| L5 | Start B | Wybrany `-Shipping.exe` / program Unity (nie crash handler) — sprawdzić w edytorze profilu |
| L6 | Start C z `/data` | Gra startuje |
| L7 | Wyjęcie pendrive'a przy otwartej bibliotece | A, B znikają w ≤ 10 s, C zostaje, aplikacja stabilna; włożenie → wracają z tymi samymi id (ulubiona A dalej ulubiona) |
| L8 | Pendrive w innym porcie | Te same id (profil A z poprzednimi ustawieniami) |
| L9 | „Odśwież gry lokalne” po dograniu folderu przez FTP | Nowa gra pojawia się |
| L10 | Logi (`make capture`) | Tylko `local.scan` z kodami i liczbami — żadnych nazw/ścieżek |

Odznaczenie w `PROGRESS.md` dopiero po L1, L4, L7 i L10 z zapisanym buildem i datą.

## 9. Decyzje i ryzyka

- **Gra w miejscu, bez kopiowania** (MVP): zero ryzyka utraty danych, natychmiastowe; minus — pendrive musi być
  włożony, a prędkość wczytywania zależy od USB. „Kopiuj na konsolę” to następny krok (kolejka `download_manager`,
  weryfikacja odczytem jak PC5 §1.1 p. 5).
- **Brak kont = brak monitu**: `accounts_known` zawsze zawiera `PROVIDER_LOCAL`; `provider_online` dla `local` = 0
  (nic sieciowego nie jest proponowane).
- Gry wymagające launchera wydawcy, anti-cheat lub klienta Steam (`steam_api` bez gbe) mogą nie działać — wykrywamy
  co się da (rola/importy) i pokazujemy komunikat, nie obietnicę.
- Gry z `steam_api.dll`: bez warstwy Steamworks w MVP. Następny krok: `steam_appid.txt` → AppID → istniejąca warstwa
  gbe (`steamworks_layer.c`) z kopią DLL w prefiksie zamiast zapisu na USB.
  **1.2.0 (poz. 33b):** warstwa dla posiadanej kopii gry Steam jest już dostępna, ale zapisuje w folderze kopii (jak PC5) —
  jedyny wyjątek od zasady „żaden automat nie zapisuje w folderze gry”, dlatego tylko na wyraźne polecenie gracza: linia
  profilu `PW_LOCAL_STEAM=1` (`0` przywraca, bez linii nic się nie zmienia; [STEAMWORKS_LAYER.md](STEAMWORKS_LAYER.md)
  „Lokalne kopie gier Steam”). Wariant z DLL w prefiksie (tryb steamclient z rejestrem prefiksu) pozostaje następnym krokiem.

## 10. Stan implementacji (2026-10-29, tylko host)

Zaimplementowane zgodnie z §1–§7, z różnicami:

- **„Odśwież gry lokalne”**: zamiast osobnego wiersza menu biblioteki istniejące „Odśwież bibliotekę” (od 2026-10-30
  „Synchronizuj biblioteki…”, [STEAM_LIBRARY_SYNC.md](STEAM_LIBRARY_SYNC.md)) wysyła też
  `UI_INTENT_LOCAL_RESCAN` (gdy działa wątek „Lokalne”) — jedno polecenie odświeża wszystkie platformy; brak kont nie daje
  już komunikatu „niedostępne”. Model: `UiLocal` (`feature`, `scanning`, `ready`, `games`, `roots_usb`, `no_exe`,
  `unsupported`), operacje mostka `local_status`/`local_rescan`.
- **Szczegóły gry lokalnej**: blok „Chmura” = „Niedostępna” (pełne zdanie nie mieściło się w kolumnie), brak wiersza
  „Chmura”, „Zarządzaj…”, „Aktualizuj” i podpowiedzi □; □ nie otwiera menu zarządzania.
- **Tabela zainstalowanych**: `net_install_table` łączy kopię tabeli menedżera pobierania z wpisami `local_library_scan_entries`
  (jedna łączona rewizja); `net_launch_cleanup` czeka na pierwszy skan, żeby `profiles.lst` nie gubiło gier lokalnych.
  Tabela nie powstaje przed pierwszym skanem menedżera pobierania (recenzja 2026-10-29: sama część lokalna sprawiała, że
  `titles_keep` usuwał zachowane tytuły zainstalowanych gier wylogowanego dostawcy). Gry lokalne, które nie mieszczą się
  w tabeli (256), są liczone (`UiLocal.overflow`, diagnostyka kod 14), a ich szczegóły mówią „Limit zainstalowanych gier:
  tej gry nie można uruchomić.”.
- **Start z kafelka** (`--exit-after-game`): gra lokalna czeka (do `UI_NET_AUTO_LAUNCH_WAIT_MS`) na pierwszy skan
  „Lokalne” i dołączenie gry do katalogu (`network_owns_app == 1`) — katalog innego dostawcy nie wystarcza.
- **`local_library_create(private_root, local_dir, attach, ctx, tick_ms)`** — wywołanie zwrotne `attach`
  (w aplikacji `network_catalog_attach`, `video_ps5.c`) zamiast wskaźnika `NetworkClient` (testowalne bez klienta sieci).
  Kolejność zamykania: po kliencie okładek (`provider_local.cover` czyta migawkę), przed klientem konta.
- **Okładka** `cover.jpg/.jpeg/.png` (≤ 2 MiB) z folderu gry — zaimplementowana (`local_library_cover`), bez testu na PS5.
- Rejestr `local-ids.bin` wymaga katalogu `PrivateStore` (0700) — prywatny korzeń aplikacji; inaczej numery tylko w RAM
  (kod 7), takie same jak z rejestrem przy braku kolizji.
- Wątek sprawdza nośniki co 5 s przez `storage_targets_presence` (recenzja 2026-10-29: bez sondy zapisu — tę robi tylko
  menedżer pobierania co 10 s; nic nie jest zapisywane na nośniku z grami przez wątek „Lokalne”).

Odbiór hosta: LOCAL_GAMES_VERIFICATION.md.

## 11. Etap 2 (2026-10-29, tylko host): zarządzanie, dane ze Steam, okładki, opisy

Uwagi gracza po próbie PS5 (`PROGRESS.md`, 2026-10-29 ~13:40): zarządzanie (przeniesienie między nośnikami, usuwanie), okładki
(„wyszukiwanie kręci się bez wyniku”), dane gry (nazwa, okładka), opisy gier wszystkich platform. Opisy: [GAME_DESCRIPTIONS.md](GAME_DESCRIPTIONS.md).

### 11.1 Błąd: wybór okładki kręcił się bez końca

**Przyczyna**: „Okładka…” gry lokalnej otwierała wybór okładki, ale `ui_bridge.c` (`custom_covers_poll`) zerował wybór, gdy
dostawca gry nie był „online” — a `provider_online` dla `local` zawsze zwracał 0. Ekran (`ui_scr_cover_pick`) przy stanie
`UI_PICK_NONE` pokazywał „Wczytywanie okładek…” ze spinnerem, którego nic nie kończyło. To samo dotyczyło każdej gry dostawcy
offline (Steam 7, Epic łączy się ponownie).

**Poprawka**: `artwork_online` — gra lokalna zawsze może listować (własny `cover.*`, publiczny CDN Steam jej AppID, bez konta);
dostawca offline daje stan **„nie udało się”** (`pick_refused` → `UI_PICK_FAILED`, ekran bez spinnera). Lista gry lokalnej:
`cover.*` + grafiki Steam dopasowanego AppID + siatki SteamGridDB tego AppID (gdy zapisany klucz; nowy opcjonalny hak
`ProviderOps.steam_appid`). Gra lokalna bez okładki i bez AppID: miniatura kończy się `COVER_UNAVAILABLE` (zastępnik z literą
i logo platformy), nigdy stanem „ładowanie”. Test regresji: `tests.test_ui_bridge` (scenariusz `local_stage2`, kody 4801–4806).

### 11.2 Dane gry: AppID Steam, nazwa, okładka

Źródła AppID (pierwsze wygrywa): **„Usuń dopasowanie”** (brak AppID) → **wybór gracza** („Wyszukaj dane gry…”) →
**`steam_appid.txt`** w korzeniu folderu (`O_NOFOLLOW`, plik zwykły ≤ 64 B, opcjonalny BOM i białe znaki, 1–9 cyfr, 1…2^28−1)
→ **automatyczne wyszukanie** po nazwie folderu. Nazwa: „Zmień nazwę…” gracza → nazwa sklepu dopasowanego AppID → nazwa folderu.

Automat (`game_meta.c`, wątek „Dane gier”): jedno zapytanie naraz, co najmniej 2 s odstępu, publiczny
`https://store.steampowered.com/api/storesearch/?term=<urlencoded>&l=english&cc=US` (bez logowania, przypięty host, ≤ 256 KiB,
cJSON z budżetem pamięci — `gog_json.c`). Fraza = nazwa folderu: `_`/`.` → spacja, bez `[…]`, `(…)`, `{…}`, ≤ 128 B.
Dopasowanie **tylko** gdy dokładnie jeden wynik typu `app` ma nazwę równą frazie po normalizacji (małe litery ASCII, bez
interpunkcji i spacji, bez ™ ® © ’ – „ ” i bloków U+00A0–U+00BF, U+2000–U+206F, U+2100–U+214F); dwa równe albo żaden → brak
dopasowania (nigdy zgadywanie). Gra z `steam_appid.txt` dostaje nazwę z `api/appdetails?appids=<id>&filters=basic&l=english`.
Wynik ujemny zapisywany z czasem (`checked_utc`) — ponowna próba po 7 dniach; błąd sieci → tylko w RAM, ponowienie po 10 min.

Okładka z AppID (`provider_local.c`): miniatura `cover.*` folderu, inaczej `library_600x900.jpg`, potem `header.jpg`
z publicznego `shared.fastly.steamstatic.com/store_item_assets/steam/apps/<id>/` (istniejące `steam_native_asset`, bez konta);
duża okładka: `cover.*`, `library_600x900_2x.jpg`, `library_600x900.jpg`, `header.jpg`; tło: `library_hero.jpg`. Zmiana
dopasowania → `network_cover_invalidate` (RAM, pliki okładek trzech rodzajów, epoka zmian dla UI); wybrana ręcznie okładka zostaje.

UI („Zarządzaj…” gry lokalnej, □ albo wiersz w szczegółach): **Wyszukaj dane gry…** (klawiatura z obecną nazwą → do 10 wyników
sklepu na ekranie „Dane gry” `NAV_META`, △ szuka ponownie, ✕ wybiera), **Zmień nazwę…** (pusta przywraca nazwę folderu),
**Usuń dopasowanie** (aktywne przy AppID albo zmienionej nazwie: wraca nazwa folderu i lokalna okładka; blokuje też
`steam_appid.txt` i automat). Szczegóły pokazują źródło („Dane ze Steam (steam_appid.txt / dopasowano automatycznie / wybrane
przez Ciebie)”, „Nazwa zmieniona przez Ciebie”) — nigdy samego AppID w logach.

### 11.3 `local-meta.bin`

Prywatny katalog (`PrivateStore`, 0600, zapis atomowy, blokada `local-meta.lock`): `"LCMD"`, wersja 1, `count`, wpisy
`{u16 len, klucz, u32 appid, u8 source, u8 flags, u64 checked_utc, u64 updated_utc, u16 len, nazwa gracza, u16 len, nazwa
sklepu}`, na końcu CRC-32 całości. ≤ `LOCAL_META_MAX` = 512 wpisów (≤ limit gier), plik ≤ 1 MiB; każdy wpis sprawdzany (klucz
`data/…` albo `usb/…`, UTF-8 bez znaków sterujących, unikalny po złożeniu wielkości liter, `source` zgodne z `appid`). Pełny
plik: wypada najstarszy wpis bez wyboru gracza (automat i wyniki ujemne wrócą same); same wybory gracza → `ENOSPC`. Uszkodzony
→ `local-meta.bin.bad`, praca od zera (diagnostyka `local.scan` kod 15; nieudany zapis kod 16).

### 11.4 Zarządzanie plikami (tylko na polecenie gracza)

Zlecenia `download_manager` (`download_enqueue_local`), **nie zapisywane** w `downloads.bin` (stare wersje aplikacji czytają
plik bez zmian; przerwane zadanie zostawia tylko folder roboczy, usuwany później): `DL_OP_LOCAL_COPY` („Kopiuj na konsolę”: USB
→ `<prywatny korzeń>/local/<folder>`), `DL_OP_LOCAL_MOVE` („Przenieś…”: wybór nośnika jak dla Steam — konsola albo inny USB,
`<mount>/Games` tworzony w razie braku), `DL_OP_LOCAL_DELETE` („Usuń grę…”, pytanie „Usunąć grę z nośnika?”). Każdy inny
rodzaj zlecenia dla `PROVIDER_LOCAL` dalej → `ENOTSUP`. Postęp, anulowanie (△ w Pobieraniu / „Anuluj operację”) i błędy
jak dla instalacji; teksty: „Kopiowanie na konsolę · Kopiowanie i weryfikacja”, „Przenoszenie gry”, „Usuwanie gry”.

Przebieg (`job_local`, `local_manage.c`):

1. Folder gry z migawki „Lokalne”; **odmowa** (`DL_ERR_INTERNAL`, diagnostyka 4230), gdy nie jest dokładnie
   `<korzeń>/<jeden składnik>` dla rozpoznanego korzenia (`<prywatny>/local`, `<USB>/Games` obecnych nośników) albo jest
   dowiązaniem.
   Dla instalacji offline launcher akceptuje też `<mount>/ps5pcgamelauncher/games` po sprawdzeniu znacznika `.ps5pcgl-offline` i urządzenia źródłowego.
   Usuwanie korzysta z folderu roboczego na tym samym nośniku. Instalator w `gameinstall` zostaje na miejscu.
2. Kopia/przeniesienie: cel ≠ źródło, nośnik gotowy, w celu **nie ma** folderu o tej nazwie (porównanie bez wielkości liter) →
   inaczej `DL_ERR_EXISTS` „Na nośniku docelowym jest już folder o tej nazwie” (nic nie nadpisujemy ani nie łączymy).
3. Pomiar (≤ 200 000 wpisów, głębokość ≤ 32; dowiązanie, urządzenie, przekroczenie → `DL_ERR_PLAN`, kopia musi być pełna);
   miejsce: `rozmiar + blok na każdy plik i folder + 64 MiB + rezerwa celu` (60 GiB `APP_PATHS_CONSOLE_RESERVE` na konsoli
   wewnętrznej, `STORAGE_EXT_RESERVE` na pamięci rozszerzonej; od 1.4.2 każda suma sprawdzana, rozmiary z dysku nasycane)
   → inaczej `DL_ERR_SPACE`; rezerwa sprawdzana ponownie przed `rename` kopii.
4. Kopia do `<folder roboczy>/.ps5pcgl-copy-<id>`, gdzie folder roboczy (od 1.4.2) to prywatny `<prywatny>/local` na
   `/data`, a na nośniku `<mount>/ps5pcgamelauncher` (ten sam system plików, nigdy wspólny `<mount>/Games`): każdy plik zapisany, `fsync`, odczytany ponownie i
   porównany z źródłem (rozmiar + SHA-256); każdy błąd albo anulowanie usuwa folder roboczy.
5. `rename` na nazwę docelową (ponowne sprawdzenie konfliktu), potem `local_library_placed`: **przeniesienie** przepina klucz
   rejestru (`local_registry_rekey`: `usb/X` → `data/X`, ten sam numer, więc **to samo `GAME_ID`**, profil, ulubione, prefiks
   i czas gry zostają; ewentualny numer, który skan zdążył nadać nowemu kluczowi, trafia do `retired/<n>`) i wpis
   `local-meta.bin`; **kopia** dostaje nowy numer (własny profil, jak w §3) i wybory gracza (nazwa, ręczne dopasowanie).
6. Przeniesienie: dopiero teraz źródło → `.ps5pcgl-trash-<id>` w folderze roboczym nośnika źródła (gra znika z biblioteki), potem usunięcie bez podążania za
   dowiązaniami (dowiązanie usuwane samo, cel nigdy). Nieudane przemianowanie źródła → `DL_ERR_IO`, kopia zostaje (4233).
7. Usunięcie: folder → `.ps5pcgl-trash-<id>` w folderze roboczym tego nośnika, ponowny skan, usuwanie (nieprzerywane — gry
   już nie ma); resztki usuwa start wątku „Lokalne” (`<prywatny>/local`) i każde następne zadanie lokalne (folder roboczy
   celu) — tylko nazwy dokładnie w tej postaci (`.ps5pcgl-copy-`/`-trash-` + 8 cyfr szesnastkowych). Źródłem może być
   `Games` nośnika, którego folder aplikacji nie przechodzi testu zapisu (`NOT_WRITABLE`): kopia na konsolę działa.

**Prefiks Wine i zapisy zostają** przy „Usuń grę” (`prefixes/local-<n>`, `profiles/local-<n>.bin` nie są ruszane). Od
2026-10-29 pytanie „Usunąć grę z nośnika?” ma trzeci przycisk **„Usuń grę i dane”**: po udanym usunięciu folderu znikają też
prefiks Wine, `prospero-win/profiles/local-<n>.profile` i nasz profil gry (`DL_ENQUEUE_PURGE`, `game_launch_purge`;
[GAME_DATA_CLEANUP.md](GAME_DATA_CLEANUP.md)). Numer w `local-ids.bin` zostaje zawsze, więc „Wyczyść dane odinstalowanych gier…” w Ustawieniach
nie rusza gier lokalnych z rejestru (także z odłączonego pendrive'a). Gra przeniesiona z powrotem na USB odzyskuje ten sam numer
(ten sam mechanizm rekey).

### 11.5 Pliki

| Plik | Zmiana |
| --- | --- |
| `src/steam_store.c/.h` (**nowe**) | Publiczny sklep Steam: wyszukiwanie, nazwa i krótki opis AppID, czyszczenie HTML, normalizacja nazw, dopasowanie |
| `src/local_meta.c/.h` (**nowe**) | `local-meta.bin` (§11.3) |
| `src/local_manage.c/.h` (**nowe**) | Pomiar, kopia z weryfikacją odczytem, usuwanie bez dowiązań, sprawdzenie korzeni, sprzątanie |
| `src/game_meta.c/.h` (**nowe**) | Wątek „Dane gier”: opisy z pamięcią na dysku, wyszukiwanie, wybór/zmiana nazwy/usunięcie dopasowania, automat |
| `src/local_games.c/.h` | `steam_appid.txt`, klucz i nazwa folderu w `LocalGame`, `local_registry_rekey` |
| `src/local_library.c/.h` | Metadane w skanie (§11.2), API zmian, `local_library_source/placed`, przepinanie klucza w wątku |
| `src/provider_local.c`, `src/provider.h`, `src/provider_steam.c` | Okładki Steam po AppID, hak `steam_appid`, opcjonalny `description` |
| `src/download_manager.c/.h` | `DL_OP_LOCAL_*`, `DL_ERR_EXISTS`, `DownloadLocalOps`, `download_enqueue_local`, bez zapisu w kolejce |
| `src/network_client.c/.h`, `src/steam_backend.h` | `network_cover_invalidate`; lista okładek gry lokalnej z SteamGridDB jej AppID |
| `src/ui_bridge*.c/.h`, `src/ui_model.h`, `src/app_shell.c/.h`, `src/navigation.c/.h`, `src/ui_screens*.c` | §11.1, „Zarządzaj…” gry lokalnej, `NAV_META`, klawiatura nazwy/frazy, pytanie o usunięcie, opis w szczegółach |
| `src/video_ps5.c`, `src/diagnostics.c/.h`, `scripts/ps5.py` | Wątek „Dane gier”, `DownloadLocalOps`, zdarzenie `game.meta`, nowe moduły poza payloadem nieinteraktywnym |

### 11.6 Diagnostyka (tylko kody i liczby)

`local.scan`: 15 `local-meta.bin` nieczytelny (errno), 16 zapis nieudany (errno), 17 przepięcie klucza po przeniesieniu (0 / errno).
`download.state`: 4230 folder poza rozpoznanymi korzeniami, 4231 resztki usuwania zostały (errno), 4232 `placed` nieudane (errno),
4233 źródło przeniesienia nie dało się usunąć (errno). `game.meta` ([GAME_DESCRIPTIONS.md](GAME_DESCRIPTIONS.md) §5): 3/4
wyszukiwanie (liczba wyników / −kod), 5/6/7 automat (dopasowano: rodzaj / brak: liczba wyników / błąd: −kod), 10/11 zmiana gracza
(rodzaj / errno). Nigdy: nazwy, frazy, AppID, ścieżki.

### 11.7 Ograniczenia i ryzyka

- `fsync` + odczyt może trafić w pamięć podręczną systemu (nie gwarantuje odczytu z nośnika); wykrywa błędy zapisu i zmiany
  źródła w trakcie kopii, nie uszkodzenia samego nośnika po fakcie.
- Kopia z USB na `/data` dużej gry trwa długo (prędkość USB); pauza/anulowanie zaczyna kopię od nowa.
- Skan w trakcie kopii może na chwilę nadać kopii nowy numer — `rekey` go wycofuje (§11.4 p. 5).
- Pobieranie grafik i opisów dopasowanych gier zależy od publicznych adresów Steam (bez logowania); nazwy dopasowane
  automatycznie mogą być angielskie — gracz zmienia je „Zmień nazwę…”.

## 12. Instalatory offline i skrypty startowe

Plik ZIP z grą w `Games/` na USB, w `/data/ps5pcgamelauncher/local/` lub w katalogu głównym USB albo `/data` pojawia się na liście **Instalatory offline**.
Gry można też zainstalować z pasującego zestawu `setup_*.exe` i plików `setup_*-N.bin` w folderze `gameinstall/` na dysku exFAT.
Szczegóły opisuje [Instalatory offline](OFFLINE_INSTALLERS.md).

W profilu gry lokalnej można wybrać `.bat` lub `.cmd`. Jeżeli ranking nie znajdzie programu EXE, może użyć jedynego skryptu.
Launcher rozpoznaje `cd`, `cd /d`, `start ""`, `start /d`, prosty start EXE z argumentami, cudzysłowy, `%~dp0` w ścieżkach,
`@echo off`, `rem` oraz `::`. Skrypt wybrany przez gracza bez własnego katalogu roboczego startuje w swoim folderze,
jak po dwukrotnym kliknięciu w Eksploratorze. Program i katalog roboczy muszą leżeć w folderze gry. Scalenie argumentów odbywa się w kolejności
skrypt, profil gry. Skrypty z poleceniami spoza tej gramatyki zachowują dotychczasowe zachowanie startu, z kodem diagnostycznym.
