# GOG — uruchamianie

[English version](en/GOG_LAUNCH.md)

Stan: etap 2 (2026-10-29), **tylko host**. Projekt: `docs/research/GOG_DESIGN.md` §4. Kod: `src/gog_launch.c`
(fakty instalacji, linia poleceń, fragment rejestru), `src/game_launch.c` (`prepare_gog_locked`), `src/gog_install.c`
(`gog_parse_info`, `gog_install_info_build`).

## Fakty instalacji — `.ps5steam/gog-game.bin`

Tekst `gog-install/1` z liniami `klucz=wartość` i CRC-32 na końcu, zapis atomowy. Pola: `id`, `flags`
(`GOG_INFO_SCRIPT` — meta `scriptInterpreter`, `GOG_INFO_TASK` — znaleziono zadanie, `GOG_INFO_DOSBOX` — plik startowy w
pakiecie zależności, `GOG_INFO_DEPENDENCIES`), `product`, `build`, `version`, `client` (clientId gry — dla Cloud; **sekret
nie jest zapisywany**), `language`, `dir` (`installDirectory`), `exe`, `workdir`, `args`, `dlc`.

Powstaje po zatwierdzeniu instalacji z `goggame-<produkt>.info` (szukany bez względu na wielkość liter w plikach pakietu,
limit 256 KiB). Wybór zadania (`playTasks`):

1. `FileTask` z `isPrimary: true`;
2. pierwszy `FileTask` z `category: "game"` i bez `isHidden`;
3. pierwszy `FileTask`;
4. brak — heurystyka plików `.exe` (`pe_select_launch`), jak Epic bez `launch_exe`.

`URLTask` i `supportTasks` pomijamy. Ścieżki: `\` → `/`, bez `..`, liter dysków i ścieżek bezwzględnych. Exe dostaje
pisownię z manifestu (exFAT, wielkość liter), `workingDir` — pisownię folderu exe, gdy go nazywa. `arguments` zostają
tylko, gdy są drukowalnym ASCII ze zrównoważonymi cudzysłowami (< 256 B); inaczej są pomijane (exe zostaje).

## Przygotowanie (`prepare_gog_locked`)

| Etap | GOG |
| --- | --- |
| 1 runtime | jak Epic |
| 2 instalacja | rekord INSTALLED + `gog-game.bin`; brak pliku → „Brak danych instalacji gry GOG. Użyj opcji Sprawdź pliki.” |
| 3 konto | **brak** — gry GOG są DRM-free; start zawsze bez konta i offline |
| 4 exe | `exe` z faktów albo wybór gracza; katalog roboczy = `workdir` (względny do folderu gry), bez niego folder exe; analiza PE; import `Galaxy.dll`/`Galaxy64.dll` → `GameLaunchReport.gog_galaxy = 1` (szczegóły gry: osiągnięcia i gra sieciowa GOG niedostępne) |
| 5–6 | pominięte (bez SteamStub i warstwy Steamworks) |
| 7 prefiks | `prefixes/gog-<n>`; rejestry runtime; dla `GOG_INFO_SCRIPT` fragment GOG (niżej); akcje skryptu instalacyjnego `goggame-<produkt>.script` (od 1.2.8, niżej) |
| 8 profil | linia = `args` zadania, potem argumenty profilu gracza, potem słowa dodane przez `build_spec` (reguły silników, tabela poprawek, przepis — `engine_args`, jak w linii Epic; od 1.2.8) (`gog_launch_line`), bez zmian (`\` zostaje dla Wine); > 512 B albo > 31 słów → „Argumenty gry są za długie dla Prospero Win.” bez startu |

Start (`game_launch_start`) nie ma kroku sieci; kafelek/profil `gog-<n>` jak Epic. Czas gry: otwarcie wpisu kolejki
przy starcie, zamknięcie z czasami dziennika sesji w `game_launch_finish` (docs/GOG_CLOUD.md „Czas gry”).

W 1.4.6 dla Deus Ex: Invisible War (GOG 1207659068) pierwszy start zachowuje `-NoIMeanItReally`. Przy przekazaniu do `System/Ion Launcher.exe` pomijamy parametr GOG. Po powrocie do `System/DX2Main.exe` argumenty przejścia mają postać `Mapa.gmp?-LoadTravel dummy`. Samą mapę gra odrzuca, a z odwrotną kolejnością szuka `dummy.gmp`. Reguła dotyczy zapisanego przekazania. Nie modyfikuje plików gry i nie uruchamia automatycznie kolejnego programu.

## Rejestr dla gier z `scriptInterpreter` (GOG_DESIGN §4.4, krok 1)

`gog_registry_fragment` tworzy `.ps5steam/gog-registry.reg` (tekst rejestru Wine, klucze względne do HKLM) z sekcjami
`[Software\\GOG.com\\Games\\<produkt>]` i `[Software\\Wow6432Node\\GOG.com\\Games\\<produkt>]` i wartościami `buildId`, `exe`,
`gameID`, `gameName`, `lang_code`, `language`, `launchCommand`, `path`, `productID`, `ver`, `workingDir` (ścieżki
`Z:\…`, escape Wine). `runtime_prefix_registry(prefix, plik, "gog<n>")` scala go raz z `system.reg` (SHA-256 w
`.ps5steam-reg-gog<n>`; zmiana buildu = nowa treść = ponowne scalenie). Tylko ASCII; inaczej pomijamy (start trwa dalej).
Znacznik czasu kluczy (`[…] <czas>`) to ostatnia zmiana zapisu instalacji (`updated_utc`: instalacja, aktualizacja,
weryfikacja, przeniesienie), nigdy zegar startu; klucze skryptu mają stały znacznik. Ta sama instalacja daje więc ten sam
fragment i ten sam skrót — kolejny start go nie scala (855 = 9); scala tylko prawdziwa zmiana: język, exe, ścieżka, DLC,
skrypt albo nowa wersja instalacji (O9, `research/PEERS_2026-12-12.md`).
Diagnostyka: `runtime.stage 855` = 8 + (0 scalono / 1 już było / 2 błąd), błąd z errno w `runtime.failed 855`.
**UNVERIFIED**: nazwy wartości (próba G5 na grze z ISI). Krok 2 („Przygotuj grę” z ISI) — poza zakresem.

## Skrypt instalacyjny (`gog_script.c`, od 1.2.8)

Na Windows GOG Galaxy uruchamia akcje „install” z `goggame-<produkt>.script` (obok `.info`), a wiele gier potrzebuje ich
efektów: Call of Juarez kończy się sam bez `HKLM\Software\Techland\CallOfJuarez` (`SerialNumber`, `DestinationDir`,
`WriteDir`), Bound in Blood czyta śmieci bez `WriteDir`, Gunslinger pada na `std::filesystem` bez folderu
`{localappdata}/Techland/COJGunslinger/out/save`. Przy **każdym** starcie gry GOG (prefiks mógł powstać od nowa), także bez
flagi `scriptInterpreter`, `gog_script_load` czyta skrypt produktu bazowego i zainstalowanych DLC (do 8, bez dowiązań,
do 256 KiB każdy) i wykonuje — niczego nie uruchamiając:

| Akcja | Co robimy |
| --- | --- |
| `setRegistry` HKLM | wartości `string` (domyślnie), `expandString`, `dword` (liczba albo tekst dziesiętny / `0x`); sam klucz bez `valueName`; klucze `Software\…` w obu widokach rejestru (też `Software\Wow6432Node\…`, jak 32-bitowy interpreter); dopisane do fragmentu `gog-registry.reg` scalanego z `system.reg` |
| `setRegistry` HKCU | `runtime_prefix_reg_set(prefiks, "user.reg", …)` |
| `supportData` (folder, bez `source`) | folder pod `{app}` albo folderem użytkownika prefiksu; istniejące nazwy dopasowane bez rozróżniania wielkości liter, bez przechodzenia przez dowiązania |

Symbole: `{app}` (folder gry, w rejestrze jako `Z:\…`), `{userdocs}`/`{documents}`, `{localappdata}`, `{localappdatalow}`,
`{userappdata}`/`{appdata}`, `{savedgames}`, `{userprofile}`, `{commonappdata}`/`{allusersappdata}`. Pomijane (licznik
`skipped`): inne symbole, pliki kopiowane z `{supportDir}` (nie pobieramy ich), inne typy wartości, klucze `System\…`,
klucze i nazwy spoza drukowalnego ASCII, uszkodzony JSON skryptu. Wartości spoza ASCII idą jako `\xXXXX`. Akcje, których
lista `languages` nie zawiera `*`, `Neutral` ani zainstalowanego języka, nie są brane. `deleteSubkeys` nie usuwa podkluczy
(wartości nadpisują istniejące). `Execute`, `savePath` i skróty nie są wykonywane (licznik `unsupported`). Jedna wartość
nazwy w kluczu — wygrywa późniejsza akcja. Limity: 1024 akcje, 256 wpisów rejestru, 32 foldery, 16 poziomów, 128 KiB
fragmentu. Wartości (np. klucze produktu) nie trafiają do logów ani diagnostyki.

Diagnostyka: `runtime.stage 870` = wartości rejestru (HKLM + HKCU, < 1000) + 1000 × utworzone foldery; `runtime.failed 870`
= errno (< 1000) albo 1000 + pominięte akcje. Łatka Wine 1024 (`ps5_make_parent`, brakujący `Techland` Gunslingera) zostaje
jako zabezpieczenie dla gier spoza GOG.

## Testy hosta

- `tests/test_game_launch.py` `test_gog_launch_task_working_dir_arguments_registry_and_no_account`: pełne przygotowanie i
  start bez żadnych hooków konta, exe zależności, katalog roboczy, argumenty z `\` i cudzysłowami, fragment w `system.reg`,
  stempel, oznaczenie Galaxy, limit słów, brak `gog-game.bin`.
- `tests/test_game_launch.py` `test_gog_registry_merge_skipped_when_only_the_clock_changes` (O9): pierwszy start scala (8),
  starty o innym czasie pomijają (9, `system.reg` i fragment bez zmian), zmiana języka, exe albo `updated_utc` scala ponownie.
- `tests/test_game_launch.py` `test_gog_install_script_keys_folders_and_user_values`: klucze HKLM w obu widokach, folder
  `supportData`, wartość HKCU i kod 870 bez flagi `scriptInterpreter`; `test_fixes_table_keyed_by_gog_product_and_epic_app_name`:
  słowa tabeli w linii GOG.
- `tests/test_gog_script.py`: akcje skryptu pod ASan/UBSan (Call of Juarez, Gunslinger, języki, typy, symbole, escape, HKCU,
  pominięte, limity, `gog_script_load`/`apply` na prawdziwych folderach).
- `tests/test_gog_launch.py`: plik faktów (odczyt, CRC, odrzucenia), `gog_launch_line`, dokładny tekst fragmentu, mapowanie
  języków, reguły zadań 1–3, model scalonych depotów, fakty z zainstalowanego folderu.

## Próby PS5

| Próba | Kryterium |
| --- | --- |
| **G5** (część startowa) | gra startuje z `playTasks`; dla gry z `scriptInterpreter` wpisy GOG widoczne w `system.reg` prefiksu |
| **G6** (DOSBox/ScummVM) | start przez zadanie DOSBox; wynik w `docs/GAME_COMPATIBILITY.md` |
| **G11** skrypt instalacyjny | Call of Juarez, Bound in Blood i Gunslinger (GOG) startują; klucze `Techland` w `system.reg`, folder `out/save` Gunslingera w prefiksie |
| **G10** Galaxy SDK | gra z `Galaxy64.dll` startuje offline; szczegóły pokazują informację o Galaxy; wynik w `GAME_COMPATIBILITY.md` |
