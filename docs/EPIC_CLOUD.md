# Epic B — zapisy w chmurze Epic (przed startem i po sesji)

[English version](en/EPIC_CLOUD.md)

Projekt: `docs/research/DESIGN_H.md` §3 „Cloud Epic”, protokół: `docs/research/EPIC_RESEARCH.md` §5, moduł `src/epic_cloud.c`.
Implementacja: 2026-10-26, noc (krok 8 / Epic B). Odbiór: `docs/EPIC_CLOUD_VERIFICATION.md`.

## Przebieg

Ten sam przepływ UI co Steam Cloud (`download_cloud_sync/resolve/dismiss/status`, ekran wyboru przy konflikcie,
przełącznik „Synchronizacja chmury” w profilu gry, `cloud-pending.bin`). Dla gry Epic synchronizacja działa na
**własnym wątku** (bez CM Steam):

1. `epic-game.bin` gry → `CloudSaveFolder` (brak → stan „Ta gra nie zapisuje stanu w chmurze Epic.”).
2. Rozwinięcie zmiennych w prefiksie gry (`{AppData}` = `drive_c/users/prospero/AppData/Local`, `{UserDir}`,
   `{InstallDir}`, `{EpicId}`…; wielkość liter jak w Windows).
3. Lista `savesync` (token z kopii sesji), skan lokalny z filtrami `CloudIncludeList/CloudExcludeList`, linia bazowa
   `cloud/epic-<n>/epic-baseline.bin` (skrót zestawu zapisów + nazwa manifestu po ostatniej udanej synchronizacji +
   skrót FNV-1a identyfikatora konta Epic, format `EPCB2`). Linia bazowa innego konta (albo starego formatu) jest
   pomijana — zapisy jednego konta nigdy nie są oceniane względem chmury innego (poprawka przeglądu 2026-10-26).
4. Decyzja (`epic_cloud_decide`): obie strony zmienione od linii bazowej → **konflikt** (ekran wyboru: „Zachowaj
   konsolę” = wysłanie, „Zachowaj chmurę” = pobranie); bez linii bazowej — zasada Legendary (60 s).
5. Pobranie: weryfikacja manifestu, chunków i plików, kopia zastępowanych plików do `cloud/epic-<n>/backup`,
   staging w `…/work`; wysłanie: manifest + chunki 1 MiB przez `writeLink`. Po sukcesie — nowa linia bazowa.
6. Po sesji (`AFTER_SESSION`) gra trafia na listę oczekujących wysyłek, dopóki synchronizacja się nie uda.

Komunikaty: `download_cloud_message` (polskie, z nazwą „chmura Epic”); błędy mapowane na kody `STEAM_CLOUD_E_*` UI.
Diagnostyka: `cloud.failed 40+etap` (kod `EPIC_CLOUD_E_*`), `cloud.stage 50+werdykt` (liczba plików), bez nazw plików,
kont i linków.

## Decyzje nocy (do przeglądu)

1. Oczekujące wysyłki Epic zapisywane bez konta (konto 0 = dowolne) — lista nie zna konta Epic; zabezpieczeniem
   jest linia bazowa związana z kontem (inne konto = brak linii bazowej = zasada Legendary).
2. Kopia zapasowa jednego poziomu (`backup/` nadpisywany przy kolejnym pobraniu), jak w module `epic_cloud`.
3. Synchronizacja Epic działa tylko z zalogowanym kontem Epic (`ENOTCONN` inaczej) — UI pomija ją jak przy Steam.


## Chmura offline przy starcie gry (2026-10-26)

Synchronizacja przed grą, która nie może wystartować (`ENOTCONN`: brak konta/połączenia) albo kończy się błędem
transportu / „niegotowe” (`STEAM_CLOUD_E_TRANSPORT`, `STEAM_CLOUD_E_NOT_READY` → `UiCloud.offline`), nie zatrzymuje startu:
krok pominięty, notatka na ekranie startu; wysyłanie po sesji trafia na listę oczekujących i ponawia się później.

## Wielkość liter w nazwach zapisów (2026-10-27, pozycja 5 planu nocy)

Gry Windows nie rozróżniają wielkości liter, system plików konsoli — tak. Ta sama reguła co `fold_dirs` w Steam Cloud
(`src/steam_cloud.c`, ETS2 2026-10-26):

- **Pobranie** (`fold_name` w `epic_cloud_download`, przed sprawdzeniem miejsc docelowych): każdy człon nazwy z manifestu
  przyjmuje pisownię istniejącego folderu/pliku w katalogu zapisów, który różni się tylko wielkością liter (dokładna pisownia
  ma pierwszeństwo, potem pierwsza w porządku bajtowym). Nowy folder zapisany w manifeście na dwa sposoby powstaje raz
  (pisownia pierwszego pliku). Plik o innej pisowni jest zastępowany w miejscu (kopia w `backup/` pod nazwą z dysku);
  folder o tej samej nazwie co plik z chmury blokuje pobranie przed jakąkolwiek zmianą (jak w Windows).
- Skrót zestawu po pobraniu liczony jest z nazw na dysku — następne sprawdzenie (skan lokalny) daje ten sam skrót,
  bez fałszywego „zmieniono na konsoli”.
- **Wysłanie**: zestaw, którego Windows nie pomieści (dwie nazwy równe bez względu na wielkość liter albo plik nazwany
  jak folder innego pliku) jest odrzucany (`EPIC_CLOUD_E_PATH` → komunikat „mapowanie”), nic nie jest wysyłane — taki
  manifest odrzuciłoby każde pobranie. Foldery o dwóch pisowniach z różnymi plikami są wysyłane bez zmian (w Windows to
  jeden folder).
- Filtry `CloudIncludeList/CloudExcludeList` i rozwinięcie `CloudSaveFolder` już wcześniej ignorowały wielkość liter.

Testy (obraz „Case-sensitive APFS” przez `hdiutil`): `test_download_joins_existing_folders_and_files_spelled_in_another_case`,
`test_upload_refuses_sets_windows_cannot_hold` w `tests/test_epic_cloud.py`.
