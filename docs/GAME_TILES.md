# Kafelki gier: usuwanie i wykrywanie

[English version](en/GAME_TILES.md)

Pozycja z `docs/BACKLOG.md` „Kafelki gier: usuwanie i wykrywanie” (2026-10-27). Stan: **zaimplementowane na hoście
2026-10-28** (`src/psfwd_tile.c`, testy `tests/test_psfwd_tile_removal.py`), podłączenie do UI i `game_launch` — osobno,
próby na PS5 — niewykonane. Format kafelka i tworzenie: `docs/GAME_LAUNCH.md` §5.

## 1. Dlaczego usunięte kafelki wracały

Kafelek gry to folder `/data/homebrew/PPSA992xx–998xx` (psfwd) zarejestrowany przez ShadowMountPlus (SMP). SMP co ~15 s
przegląda `/data/homebrew` (pomija nazwy zaczynające się od kropki) i **każdy** folder z `sce_sys/param.json`, którego
tytułu nie ma w `app.db`, instaluje ponownie (`sm_scan.c`: `handle_existing_directory_candidate` → rejestracja;
po udanej instalacji SMP czyści licznik prób, więc nic tego nie blokuje). Usunięcie kafelka w menu PS5 kasuje tylko wiersz
`app.db` i metadane systemowe — folder zostaje, więc najbliższy skan (albo restart konsoli i start SMP) przywraca kafelek.

Aplikacja sama tworzy kafelek automatycznie tylko przy opcji „Kafelek gry po instalacji” — dla instalacji zakończonych
w trakcie działania (także po aktualizacji gry przez kolejkę). Dotąd nic nie pamiętało, że użytkownik kafelka nie chce.

Wniosek: kafelek da się trwale usunąć tylko z aplikacji — usuwając **folder**, a potem rejestrację w SMP — i zapamiętując
decyzję użytkownika poza `/data/homebrew`.

## 2. API (`src/psfwd_tile.h`)

| Funkcja | Działanie |
|---|---|
| `psfwd_tile_status(appid, smp, &st)` | Wykrywanie: `st.state` = `PSFWD_TILE_NONE` (brak folderu), `READY` (folder + SMP: zainstalowany, jest na ekranie głównym), `PENDING` (zgłoszony, czeka na skan/instalację), `UNREGISTERED` (folder, SMP go nie zna — doda przy skanie), `UNKNOWN` (folder, SMP nie odpowiada albo `smp = NULL`), `COLLISION` (ID zajęte przez inną aplikację/ścieżkę), `LEFTOVER` (folderu brak, ale SMP nadal rejestruje ID, które usunęliśmy). Dodatkowo `st.smp` (`SMP_*`), `st.user_removed` (1/0, -1 lista nieczytelna), `st.title_id`. Tylko odczyt: SMP dostaje wyłącznie `POST /api/v1/games`. Wątek roboczy (do 5 s na SMP). |
| `psfwd_tile_remove_user(appid, smp, &report)` | „Usuń kafelek”: najpierw zapis rezygnacji (z ID kafelka), potem `psfwd_tile_remove` (folder przeniesiony do `.removing-<ID>` i skasowany, `manual/remove`, `games/uninstall`). Gdy folderu już nie ma, a SMP wciąż rejestruje zapisane ID — ponawia samo sprzątanie SMP, **tylko** jeśli pod `/data/homebrew/<ID>` nic nie leży (nigdy nie wyrejestrowuje cudzej aplikacji, która przejęła ID). Idempotentne: 0 usunięto/posprzątano, 1 nic do usunięcia, -1 `errno` (np. nie da się zapisać rezygnacji — wtedy niczego nie usuwa). Nie dotyka plików gry ani innych kafelków. |
| `psfwd_tile_optout_get(appid, id)` / `psfwd_tile_optout_set(appid, removed, id)` | Lista rezygnacji `<prywatny korzeń>/tiles-optout.lst` (`/data/ps5pcgamelauncher/tiles-optout.lst`): nagłówek `ps5pcgl-tile-optout/1`, wiersze `<id gry> <ID kafelka albo ->`, limit `PSFWD_OPTOUT_LIMIT` = 20 000, zapis atomowy (plik tymczasowy + `fsync` + `rename`, tryb 0600). Id gry pełne (z dostawcą w górnych bitach) — gotowe na kafelki innych dostawców. Błędne wiersze są pomijane; obcy nagłówek → `get` = -1 (`EBADMSG`), `set` zastępuje plik. |
| `PsfwdTileSpec.user_request` | 1 = użytkownik wybrał „Utwórz kafelek” (po sukcesie rezygnacja jest kasowana), 0 (domyślnie po `memset`) = automatycznie: przy rezygnacji albo nieczytelnej liście `psfwd_tile_create/install` zwracają -1 `ECANCELED` i niczego nie tworzą ani nie wysyłają do SMP. |
| `psfwd_tile_remove(appid, smp, &report)` | Bez zmian (usuwanie przy odinstalowaniu gry): nie ustawia i nie kasuje rezygnacji. |

Lista nie jest sekretem (te same id co `profiles.lst`), ale nie trafia do logów; diagnostyka zawiera tylko kody.

### Podłączenie (poza modułem; opis dla `game_launch.c` / `ui_bridge*.c`)

- `game_launch_tile(...)`: przekazać, czy to prośba użytkownika (`spec.user_request`); akcja „Utwórz kafelek” = 1, kolejka
  „Kafelek gry po instalacji” = 0. Przy `ECANCELED` z automatu — bez komunikatu (cicho pominięte).
- Nowe: `game_launch_tile_remove(ops, appid, &report)` → pod `game_lock` `psfwd_tile_remove_user` z `smp_client_init`
  (wymaga korzenia `/data`, inaczej `EACCES`); `game_launch_tile_status(ops, appid, &status)` → `psfwd_tile_status`
  (wątek „ui-io”, nie wątek rysowania).
- Szczegóły gry: wiersz „Kafelek na ekranie głównym: …” i akcja „Usuń kafelek” (gdy stan ≠ `NONE`) obok „Utwórz kafelek”.

Proponowane teksty UI:

| Stan / wynik | Tekst |
|---|---|
| `READY` | „Kafelek: na ekranie głównym” |
| `PENDING` / `UNREGISTERED` | „Kafelek: czeka na ShadowMountPlus” |
| `UNKNOWN` | „Kafelek: zainstalowany (ShadowMountPlus nie odpowiada)” |
| `COLLISION` | „Kafelek: konflikt ID z inną aplikacją” |
| `LEFTOVER` | „Kafelek: usunięty, rejestracja do wyczyszczenia — wybierz „Usuń kafelek” ponownie” |
| `NONE` + `user_removed` | „Kafelek: usunięty przez Ciebie (nie będzie tworzony automatycznie)” |
| usunięcie 0 / 1 / -1 | „Usunięto kafelek.” / „Kafelek był już usunięty.” / „Nie udało się usunąć kafelka.” |

## 3. Diagnostyka

| Zdarzenie | Kod | `error` |
|---|---|---|
| `runtime.stage` | 711 kafelek usunięty | etap SMP (`SMP_STAGE_*`; 8 = gotowe) |
| `runtime.stage` | 714 automatyczne tworzenie pominięte | 0 rezygnacja użytkownika, inaczej `errno` odczytu listy |
| `runtime.stage` | 715 lista rezygnacji: pominięte błędne wiersze | liczba (≤ 1000) |
| `runtime.failed` | 714 zapis/odczyt listy rezygnacji | `errno` |
| `runtime.failed` | 715 lista rezygnacji uszkodzona i zastąpiona | `EBADMSG` |

## 4. Testy hosta (`tests/test_psfwd_tile_removal.py`)

Fałszywy SMP odwzorowuje skaner (instaluje każdy folder z `param.json` spoza `app.db`), `manual/add`, `manual/remove`,
`games/uninstall` (wiersz-nagrobek) i usunięcie z menu PS5.

| Test | Sprawdza |
|---|---|
| `test_optout_list_format_and_limits` | format pliku, tryb 0600, zastępowanie wpisu, czyszczenie, odrzucenie złych ID, pomijanie błędnych wierszy, uszkodzony plik (`EBADMSG`, potem zastąpiony), brak plików tymczasowych |
| `test_automatic_creation_respects_the_user_removal` | automat → `ECANCELED`, zero folderów i ruchu SMP; uszkodzona lista też blokuje; „Utwórz kafelek” tworzy i kasuje tylko swoją rezygnację; później automat może zastąpić kafelek |
| `test_status_reports_folder_and_registration` | `NONE`/`UNKNOWN` (bez SMP i gdy SMP milczy)/`UNREGISTERED`/`PENDING`/`READY`/`COLLISION`; wykrywanie nie wysyła nic poza `games` |
| `test_user_removal_stops_the_rescan_from_bringing_it_back` | odtworzenie błędu (usunięcie w menu → skan przywraca), potem „Usuń kafelek”: folder, `manual/remove`, `games/uninstall`, inne kafelki, obcy folder i pliki gry nietknięte, skan już nie przywraca, ponowne usunięcie = 1 bez zmian w SMP, automat zablokowany |
| `test_leftover_registration_is_cleaned_by_a_second_removal` | SMP niedostępny przy usuwaniu → `LEFTOVER` → drugie „Usuń kafelek” sprząta rejestrację; ID przejęte przez inną aplikację nie jest wyrejestrowywane |
| `test_user_removal_refused_when_the_choice_cannot_be_saved` | brak zapisu rezygnacji → nic nie usunięto; potem idempotencja |
| `test_game_uninstall_removal_keeps_the_opt_out_untouched` | `psfwd_tile_remove` (odinstalowanie gry) nie zmienia listy |

Wynik 2026-10-28: `tests.test_psfwd_tile_removal` 7/7, `tests.test_psfwd_tile` 10/10, `tests.test_smp_client` 4/4,
`test_game_launch` (testy kafelka) 2/2.

## 5. Próba na PS5 (po podłączeniu UI)

Przygotowanie: aplikacja z podłączonym „Usuń kafelek”, SMP uruchomiony, gra Steam zainstalowana. Odbiór logów `make capture`.
Przed i po każdym kroku można sprawdzić przez FTP (2121): `ls /data/homebrew` i `cat /data/ps5pcgamelauncher/tiles-optout.lst`.

1. „Utwórz kafelek” dla gry A → po ≤ 15 s kafelek na ekranie głównym; szczegóły: „Kafelek: na ekranie głównym”.
2. Odtworzenie przyczyny (opcjonalnie): usunąć kafelek A w menu PS5 → po ~15–30 s wraca (folder został). Szczegóły gry w tym
   czasie: „czeka na ShadowMountPlus” albo „na ekranie głównym”.
3. „Usuń kafelek” dla A → komunikat „Usunięto kafelek.”; na ekranie głównym kafelka brak po odświeżeniu (wyjście do Home);
   w `/data/homebrew` brak folderu A (ani `.removing-…`), inne kafelki i `PPSA99587`/`PPSA99995` są; w liście rezygnacji wiersz
   `<appid A> PPSA992xx`; diagnostyka `runtime.stage 711` z `error 8`.
4. Odczekać ≥ 1 min (kilka skanów SMP) → kafelek A nie wraca. Szczegóły: „usunięty przez Ciebie”.
5. **Restart konsoli**, uruchomić jailbreak i SMP, odczekać ≥ 1 min → kafelek A nadal nie wraca; gra A uruchamia się
   z biblioteki aplikacji.
6. Włączona opcja „Kafelek gry po instalacji”: zainstalować/zaktualizować grę A → kafelek **nie** powstaje (`runtime.stage 714`).
7. Ponownie „Utwórz kafelek” dla A → kafelek wraca, wiersz A znika z listy rezygnacji; kafelek uruchamia grę.
8. „Usuń kafelek” dwa razy pod rząd → drugi raz „Kafelek był już usunięty.”, nic innego się nie zmienia.
9. (Jeśli da się wymusić) SMP zatrzymany w chwili usuwania → folder znika, szczegóły: „rejestracja do wyczyszczenia”;
   po uruchomieniu SMP ponowne „Usuń kafelek” → stan „usunięty przez Ciebie”, w menu PS5 brak martwego kafelka.

## 6. Budowanie szablonu forwardera

`/usr/bin/python3 scripts/native_app.py forwarder` sprawdza SHA-256 źródeł i numerowanych łatek z
`third_party/ps5-forwarder-format/UPSTREAM.json`. Buduje `launcher.elf` i osadza go w natywnym
`eboot.bin`. Wyniki trafiają do `build/forwarder/template/`, a sumy do `build/forwarder/manifest.json`.
Build aplikacji pakuje te pliki pod `psfwd/` i kompiluje weryfikator z sumami tego samego szablonu.

Launcher i kafelek używają `127.0.0.1:10197`. Kod `0x80940010` oznacza start w kolejce, więc launcher kończy
obsługę żądania, a kafelek się zamyka. Kody wywołań są zapisywane w `/data/ps5pcgamelauncher/forwarder-launcher.log`.
