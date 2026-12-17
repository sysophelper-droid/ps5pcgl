# Dane gier poza folderem gry: „Usuń grę i dane” i „Wyczyść dane odinstalowanych gier…”

[English version](en/GAME_DATA_CLEANUP.md)

Stan: 2026-10-29, **zaimplementowane i przetestowane na hoście**, do próby PS5 (P1–P5 niżej). Prośba właściciela: po
usunięciu gry zostaje za dużo profili i prefiksów — opcja usunięcia wszystkiego przy usuwaniu gry (lokalne, Steam, Epic,
GOG) oraz porządki w Ustawieniach, które zwalniają miejsce po grach już odinstalowanych.

## 1. Co gracz widzi

- **„Odinstaluj…”** (Steam, Epic, GOG) i **„Usuń grę…”** (gra lokalna) pytają teraz z trzema przyciskami:
  **„Nie”** / **„Usuń grę”** (jak dotąd: zapisy i ustawienia zostają) / **„Usuń grę i dane”**. Tekst pod pytaniem:
  - platformy: „Usuń grę: pliki gry znikną z nośnika, zapisy i ustawienia gry zostaną na konsoli. Usuń grę i dane: znikną też
    zapisy, ustawienia gry i jej prefiks Wine z PS5 — kopie w chmurze (Steam Cloud / Chmura Epic / Chmura GOG) zostają.”
  - gra lokalna: „Usuń grę: folder gry zniknie z nośnika, zapisy i ustawienia gry zostaną na konsoli. Usuń grę i dane: znikną
    też zapisy, ustawienia gry i jej prefiks Wine z PS5.”
  Strzałki lewo/prawo (i góra/dół) przechodzą między trzema przyciskami bez zawijania.
- **Ustawienia → „Wyczyść dane odinstalowanych gier…”** (od 1.4.3 ostatni wiersz grupy „Biblioteka i pobieranie”; wcześniej przed „Diagnostyka zapisu”; tylko gdy działa menedżer
  pobierania). Krzyżyk uruchamia sprawdzenie i otwiera pytanie „Wyczyścić dane odinstalowanych gier?”:
  - w trakcie: „Sprawdzanie danych gier na konsoli…”, przycisk „Wyczyść” nieaktywny (krzyżyk na nim: „Trwa inna operacja”);
  - wynik: „3 gry · 5,5 GB” (albo „co najmniej 5,5 GB”, gdy pomiar doszedł do limitu; „(pozostałe przy kolejnym
    czyszczeniu)”, gdy gier było więcej niż 256);
  - nic: „Nie znaleziono danych odinstalowanych gier.”; błąd: „Lista zainstalowanych gier jeszcze się wczytuje — spróbuj za
    chwilę.” / „Za dużo zainstalowanych gier, by bezpiecznie wskazać odinstalowane.” / „Nie udało się sprawdzić danych gier.”;
  - zawsze ostrzeżenie: „Zostaną usunięte zapisy, ustawienia i prefiksy Wine gier, których nie ma już na konsoli. Gry
    z niepodłączonych nośników USB też zostaną uznane za odinstalowane — podłącz je przed czyszczeniem.”
  - „Wyczyść” zamyka pytanie; wiersz pokazuje „Usuwanie… 1/3”, potem „Zwolniono 5,5 GB” (albo „Zwolniono … · nie wszystko
    usunięto”), a powiadomienie „Zwolniono 5,5 GB” / „Nie wszystko usunięto · zwolniono …”.
  Opis wiersza: „Usuwa z PS5 zapisy, ustawienia i prefiksy Wine gier, których nie ma już na konsoli (odinstalowanych wcześniej
  z zachowaniem danych). …”, na niebiesko ostrzeżenie o nośnikach USB i „Kopie zapisów w chmurze platform zostają.”

## 2. Co jest usuwane (dla jednej gry, stem `steam-<appid>`, `epic-<n>`, `gog-<n>`, `local-<n>`)

| Część | Ścieżka | Uwagi |
| --- | --- | --- |
| Prefiks Wine (zapisy, ustawienia, rejestr) | `/data/prospero-win/prefixes/<stem>` | cały katalog, rekurencyjnie |
| Profil prospero-win | `/data/prospero-win/profiles/<stem>.profile` + jego wiersz `profiles.lst` | wiersz usuwa `list_drop` |
| Nasz profil gry | `<prywatny korzeń>/profiles/<stem>.bin` (+ `.bin.tmp`, obok `<stem>.x.bin`, `<stem>.y.bin`, `<stem>.exe.bin`, `<stem>.d.bin`, `<stem>.h.bin` i ich `.tmp`) | sterowanie, „Profil gry”, ostatnia sesja |
| Stan chmury | `<prywatny korzeń>/cloud/<appid>` (Steam), `cloud/<stem>` (Epic, GOG) | baseline, kopie zapasowe zapisów; **musi** zniknąć razem z zapisami — inaczej następna synchronizacja uznałaby brak plików za usunięcie i skasowała je w chmurze |
| Oczekujące wysłanie zapisów | wpis gry w `cloud-pending.bin` | tylko przy „Usuń grę i dane” platformy |

**Nigdy**: folder runtime (`/data/homebrew/PPSA99995`), szablony prefiksu (`<data>-runtime`), `prospero-win/logs`,
`prospero-win/input` (presety), inne wiersze `profiles.lst`, okładki (także wybrane ręcznie), sesje kont, `downloads.bin`,
rejestry (`local-ids.bin`, `epic-ids.bin`, `gog-ids.bin`), `local-meta.bin`, kolejki czasu gry, foldery gier i wszystko
o nazwie, która nie jest stemem.

## 3. Zasady bezpieczeństwa (jak zaimplementowane)

1. Ścieżki tylko z `app_paths_build` dla poprawnego `GAME_ID`; jedyny kod usuwający katalogi, `game_data_remove_dir`,
   przyjmuje wyłącznie `<prefixes>/<stem>` albo `<cloud>/<stem | AppID>` (rodzic dokładnie równy korzeniowi, nazwa parsowana
   ściśle: `<steam|epic|gog|local>-<cyfry bez zera wiodącego>` albo dziesiętne AppID 1..2^28−1). Wszystko inne → `EPERM`
   (diagnostyka `game.data 4`).
2. Korzeń (`prefixes`, `cloud`) musi być prawdziwym katalogiem (`lstat`); korzeń-dowiązanie → nic pod nim nie jest ruszane
   (`ENOTDIR`). Plik o nazwie stemu w `prefixes` → `ENOTDIR`, zostaje. 1.4.5: to samo dla korzeni plików (`profiles` prywatnego
   korzenia, `profiles` prospero-win): korzeń-dowiązanie → `ENOTDIR`, a pliki gry (rekord, kopia `.tmp`, `<stem>.x.bin`,
   `<stem>.y.bin`, `<stem>.exe.bin`, `<stem>.d.bin`, `<stem>.h.bin` i ich `.tmp`) są sprawdzane i usuwane względem otwartego deskryptora korzenia (`fstatat`/`unlinkat`). Skan
   znajduje też grę, po której zostały same pliki obok rekordu (liczone w rozmiarze).
3. Każdy katalog otwierany jest po `lstat`, a deskryptor porównywany (`st_dev`/`st_ino`) — podmiana na dowiązanie w trakcie →
   `ELOOP`. Dowiązania wewnątrz usuwane są same, cel **nigdy**; prefiks będący dowiązaniem: usuwane samo dowiązanie.
4. Limity: usuwanie ≤ 2 000 000 wpisów na grę, głębokość ≤ 32, ≤ 8 przebiegów listowania katalogu; skan ≤ 8192 nazw na korzeń,
   ≤ 1024 różnych gier, ≤ 256 kandydatów na raz; pomiar rozmiaru ≤ 500 000 wpisów na skan (dalej „co najmniej”).
5. „Usuń grę i dane”: znacznik `DL_ENQUEUE_PURGE` tylko w pamięci (`downloads.bin` bez zmian formatu; po restarcie aplikacji
   znika — resztę znajdzie czyszczenie w Ustawieniach). Dane znikają **tylko** po zadaniu zakończonym sukcesem: nie po
   błędzie, anulowaniu ani zamknięciu aplikacji w trakcie; wywołanie odbywa się na wątku pobierania, gdy wpis jest jeszcze
   „w toku” (żadne inne zadanie tej gry nie może być wtedy w kolejce), i nie, gdy gra ma jeszcze rekord instalacji (np. na
   innym nośniku — `game.data 3`). Usuwanie trzyma blokadę uruchamiania gier (`game_launch_purge`), więc nie biegnie równolegle
   z przygotowaniem startu; w czasie gry konsola i tak zamyka launcher.
6. Czyszczenie w Ustawieniach (osobny wątek, 512 KiB stosu): zachowane są gry z każdym rekordem tabeli instalacji (także
   uszkodzone i częściowe), każdym wpisem kolejki poza DONE/CANCELLED i **każdym numerem z `local-ids.bin`** (obecna gra lub
   nie — pendrive może być odłączony; odczyt `local_registry_numbers` bez zmiany nazwy pliku i bez zapisu). Tabela instalacji
   niegotowa → odmowa (`EAGAIN`), pełna (512 wpisów) → odmowa (`E2BIG`: brak gry nic nie dowodzi), rejestr lokalny
   nieczytelny → wszystkie `local-*` zostają (`game.data 15`). Przed usuwaniem lista jest **sprawdzana ponownie**: usuwane są
   tylko gry potwierdzone w pytaniu i nadal kandydujące (zainstalowana/kolejkowana w międzyczasie zostaje, `game.data 23`).
   Gra lokalna usunięta przez „Usuń grę” (dane zostają) ma dalej numer w rejestrze, więc czyszczenie jej nie ruszy — dane takiej
   gry usuwa tylko „Usuń grę i dane”.

## 4. Diagnostyka (`game.data`, INFO; nowe zdarzenie, kody 1–23)

Bez nazw, AppID i ścieżek — kody, liczby, MiB albo errno.

| Kod | Znaczenie | Wartość |
| --- | --- | --- |
| 1 | dane gry usunięte | MiB zwolnione |
| 2 | część danych gry została | errno pierwszej porażki |
| 3 | „Usuń grę i dane” pominięte: gra nadal ma rekord instalacji | 1 |
| 4 | odmowa ścieżki (poza korzeniem, nie stem, nie katalog, korzeń-dowiązanie) | errno |
| 10 | skan: liczba kandydatów (−1 = skan rozpoczęty) | liczba |
| 11 | skan: rozmiar | MiB |
| 12 | skan: limit (1 pomiar, 2 liczba gier, 3 oba) | flagi |
| 13 | skan nieudany | errno (`EAGAIN`, `E2BIG`, `ECANCELED`, …) |
| 14 | nazwy pominięte (nie stem) | liczba |
| 15 | rejestr gier lokalnych nieczytelny (wszystkie `local-*` zostają) | errno |
| 20 | czyszczenie rozpoczęte | liczba gier |
| 21 | czyszczenie zakończone | MiB zwolnione |
| 22 | gry z niepełnym usunięciem | liczba |
| 23 | gry potwierdzone, ale zachowane (zainstalowane/kolejkowane w międzyczasie) | liczba |

## 5. Moduły

- `src/game_data.c/.h` (**nowe**): `game_data_purge`, `game_data_scan`, `game_data_remove_dir` (limity i zasady §3).
- `src/download_manager.c/.h`: `DL_ENQUEUE_PURGE`, `download_enqueue_uninstall_ex`, `download_enqueue_local_ex`,
  `DownloadConfig.purge_game` (w aplikacji `game_launch_purge`), `Entry.purge` (tylko pamięć).
- `src/game_launch.c/.h`: `game_launch_purge` / `game_launch_data_purge` (blokada startu gier, wiersz `profiles.lst`).
- `src/local_games.c/.h`: `local_registry_numbers` (odczyt bez skutków ubocznych).
- `src/ui_bridge*.c/.h`, `src/ui_model.h`: `UI_REMOVE_PURGE`, `UI_INTENT_DATA_SCAN/CLEAN`, `UiDataClean`, operacje
  `data_scan/data_clean/data_status`, powiadomienia `UI_NOTICE_DATA_CLEANED/FAILED/EMPTY`.
- `src/app_shell.c/.h`, `src/navigation.c`, `src/ui_screens*.c`: trzy przyciski, wiersz Ustawień, pytanie, toast „Zwolniono …”.

## 6. Testy hosta (2026-10-29)

- `tests/test_game_data.py` (nowy, ASan/UBSan): usunięcie tylko tego stemu (sąsiedzi `steam-2200`, `steam-22.bin`,
  `cloud/2200`, `epic-220` zostają), dowiązania nie są śledzone, Epic/GOG/lokalne stemy, odmowy ścieżek spoza korzeni / nazw
  nie-stem / pliku / korzenia-dowiązania, kandydaci (zainstalowane i rejestr lokalny zachowane, śmieci pominięte, suma
  rozmiarów, „co najmniej” przy limicie 10 wpisów), skan bez korzeni.
- `tests/test_download_manager.py`: „Usuń grę i dane” po sukcesie (dokładnie jedno wywołanie, wpis jeszcze RUNNING, dane
  innej gry zostają), bez znacznika nic, anulowane odinstalowanie i nieudane usunięcie lokalne nic, lokalne „Usuń grę i dane”,
  `EINVAL` dla złych flag.
- `tests/test_ui_bridge.py`: scenariusz `data_clean` (wartość intencji, stany, jedno powiadomienie, odmowy) i klej konsoli
  (`DL_ENQUEUE_PURGE`, wątek: zachowane gry, ponowne sprawdzenie przed usunięciem, odmowa przy niegotowej tabeli).
- `tests/test_app_shell.py` (scenariusz 86), `tests/test_ui_screens.py` (widoki `confirm-uninstall-data`, `settings-data`,
  `confirm-data-clean`, `confirm-data-scanning`; zmienione `confirm`, `local-delete-confirm`), `tests/test_local_games.py`
  (`local_registry_numbers`).

## 7. Próby PS5 (do wykonania)

- **P1** Steam: zainstalowana gra po co najmniej jednym uruchomieniu (jest `prefixes/steam-<appid>`), „Odinstaluj…” →
  „Usuń grę i dane”. Po „Gotowe” w Pobieraniu: brak `prefixes/steam-<appid>`, `profiles/steam-<appid>.profile`, wiersza
  w `profiles.lst`, `<prywatny>/profiles/steam-<appid>.bin`, `cloud/<appid>`; inne gry nietknięte; log `game.data 1`.
- **P2** Gra lokalna (USB): „Usuń grę…” → „Usuń grę i dane” — folder znika z pendrive'a, `prefixes/local-<n>` i profile
  znikają. Druga gra: „Usuń grę” — dane zostają (jak dotąd).
- **P3** Anulowanie: „Usuń grę i dane” i od razu △ „Anuluj” w Pobieraniu (zanim zadanie ruszy) — gra i dane zostają.
- **P4** Ustawienia → „Wyczyść dane odinstalowanych gier…” z podłączonymi wszystkimi nośnikami: liczba gier i rozmiar
  zgodne z prefiksami bez gry (porównać z listingiem `/data/prospero-win/prefixes` przez FTP), „Wyczyść” → postęp i „Zwolniono
  X GB”; ponowne sprawdzenie → „Nie znaleziono…”; gry zainstalowane i lokalne z rejestru uruchamiają się z zapisami.
- **P5** Czyszczenie z odłączonym pendrive'em z grą Steam: ta gra pojawia się w liczbie (ostrzeżenie w pytaniu) — wybrać
  „Nie”, podłączyć nośnik, sprawdzić ponownie: gra znika z kandydatów. Gra lokalna z odłączonego pendrive'a nie jest
  kandydatem nigdy (rejestr).

## 8. Próby PS5 — build `c627fe6c87f9` (2026-10-29)

| Próba | Wynik | Uwagi |
| --- | --- | --- |
| P1 (platforma: „Usuń grę i dane”) | ✅ zaliczone | GOG The Ultimate Doom: pytanie z trzema przyciskami czytelne (użytkownik), dane usunięte po odinstalowaniu — `game.data 1` = 371 MiB (prefiks Wine i pozostałe pliki gry); ponowna instalacja i start działają. |
| P4 (czyszczenie w Ustawieniach) | ✅ zaliczone | Skan: 10 gier, 3203 MiB (`game.data 10/11`), 2 nazwy pominięte jako nie-stem (`14` = 2); użytkownik: liczba się zgadza. „Wyczyść”: `game.data 20` = 10, `21` = 3203 MiB, bez `22`/`23` (bez częściowych usunięć); UI „Zwolniono 3,1 GB”. |
