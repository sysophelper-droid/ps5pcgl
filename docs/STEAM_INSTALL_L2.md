# Poprawność instalacji Steam (L2): DLC, jedna pisownia folderów, ścieżka steamapps, foldery Cloud, duże manifesty

[English version](en/STEAM_INSTALL_L2.md) · Weryfikacja: STEAM_INSTALL_L2_VERIFICATION.md

Stan: noc 2026-11-15/16 (pozycja **B2 = L2** z NIGHT_PLAN_2026-11-15.md), tylko host — próby na konsoli
rano (lista w pliku weryfikacji). Inspiracja: Playden #805 (DLC po instalacji), #544 (pisownia folderów), #826 (ścieżka
steamapps), #714 (foldery Cloud), uwaga o listach > 16 MB. Kod własny (bez kopiowania z Playdena).

## 1. Zarządzanie DLC po instalacji

**Gdzie:** szczegóły zainstalowanej gry Steam → „Zarządzaj…” → **„DLC…”**. Menu „DLC” pokazuje każde **posiadane** DLC,
które ma depoty Windows wybrane dla języka gry (te same reguły co instalacja: `steam_depot_select`), z nazwą z biblioteki
(„DLC <AppID>”, gdy biblioteka jej nie zna) i wartością „Włączone · 1,5 GB” / „Wyłączone · 1,5 GB” (rozmiar na dysku z appinfo;
„· w kolejce”, gdy zmiana czeka). Krzyżyk przełącza DLC. Najpierw pokazuje się wiersz stanu („Wczytywanie listy DLC…”,
„Nie udało się wczytać listy DLC”, „Brak DLC do zarządzania”). DLC bez depotów (odblokowanie w plikach gry) nie są na liście —
nie ma czego pobierać ani usuwać; warstwa Steamworks nadal je zgłasza.

**Zakładka „DLC i inne”:** zostaje ukryta domyślnie (ustawienie z 2026-10-30 bez zmian). To lista DLC jako *pozycji biblioteki*
(do przeglądania/instalacji z grą podstawową), a nie miejsce na stan instalacji konkretnej gry — decyzja: zarządzanie jest w
„Zarządzaj…” gry, gdzie są już inne operacje na plikach (Sprawdź, Aktualizuj, Przenieś).

**Jak działa:**

1. Wybór gracza trafia do `.ps5steam/options.bin` w folderze gry (`install_options_*`, `install_store.h`): lista
   wyłączonych DLC (≤ `INSTALL_DLC_OFF_MAX` = 64) + tryb ścieżki Steam (§3). Plik ma CRC i podmianę atomową; uszkodzony = brak
   wyborów (nigdy błąd). Przenoszenie gry kopiuje go (`skip_meta`), odinstalowanie usuwa razem z folderem.
2. UI (`download_set_dlc`, wątek UI, bez IO) dopisuje żądanie do pamięci menedżera i dodaje **zadanie aktualizacji** do kolejki
   (`DL_OP_UPDATE`; gdy aktualizacja już czeka — dołącza do niej). Wątek pobierania zapisuje żądania do `options.bin`
   (`apply_options`: w pętli i na starcie każdego zadania instalacji/aktualizacji), więc zadanie zawsze widzi ostatni wybór.
3. Wybór depotów (`select_depots` → `dlc_owned`) pomija DLC wyłączone. Aktualizacja:
   - **wyłączenie**: depot znika z wyboru → `install_begin` oznacza go do usunięcia (`target_gid 0`) → plan usuwa **tylko pliki
     tego depotu**. Nowe `install_plan_keep` usuwa z planu ścieżki, które wymienia inny, niezmieniony depot instalacji (bez
     wielkości liter) — taki plik nigdy nie znika. Jeśli wyłączane DLC nadpisywało plik wcześniejszego depotu („wygrywa ostatni
     depot”), po zadaniu kolejka dostaje **„Sprawdź pliki”**, które przywraca wersję depotu podstawowego (dziennik: `4271`);
   - **włączenie**: depot wraca do wyboru → pobierany jest tylko on (reszta zostaje, `up_to_date` / plan bez zmian).
4. Sprawdzanie aktualizacji (`check_one`) czyta `options.bin`: wyłączone DLC nie dają „Dostępna aktualizacja”.
5. Uruchomienie (`game_launch.c`): DLC wyłączone nie trafia na listę posiadanych DLC warstwy Steamworks (gbe), także z
   `listofdlc` — gra nie szuka plików, których nie ma.
6. Anulowanie aktualizacji zostawia zapisany wybór: następna aktualizacja go zastosuje. Wybór złożony tuż przed zamknięciem
   aplikacji, zanim wątek pobierania go zapisał (ułamek sekundy), przepada — aktualizacja wtedy nic nie zmienia.

**Odmowy** (`download_set_dlc`): `EBUSY` — gra ma inną operację (instalacja, sprawdzanie, przenoszenie albo trwająca
aktualizacja), `ENOENT` — nie zainstalowana, `ENOTSUP` — nie gra Steam, `ENOSPC` — za dużo oczekujących zmian. UI: komunikat
„Trwa inna operacja…”, „Gra nie jest zainstalowana” itd.; po przyjęciu: „Zmiana DLC czeka w kolejce pobierania”.

**Lista** (`download_query_dlc` / `download_dlc_status`): appinfo na wątku sieciowym (`worker_app_info`, własność DLC jak
przy instalacji), `install.rec` i `options.bin` czytane tam; czysta funkcja `download_dlc_entries` (testy) grupuje depoty
po `dlcappid`, sumuje `size`/`download`, `installed` = wszystkie depoty w rekordzie.

## 2. Jedna pisownia folderów w instalacji

Problem (Playden #544): manifesty potrafią mieć `Content/…` i `content/…` (w jednym depocie albo między depotami/wersjami). Na
`/data` (rozróżnia wielkość liter) powstają dwa foldery, a Wine widzi tylko jeden; na exFAT zmiana wielkości liter samego pliku
między wersjami kończyła się usunięciem nowo zapisanego pliku (zapis `file.pak`, potem usunięcie „starego” `File.pak` = ten sam plik).

`install_manifest_spell` (wołane w `manifests_load` dla każdego nowego manifestu docelowego, przed planem): każdy komponent
folderu dostaje **pierwszą napotkaną pisownię** — kolejno: zainstalowany manifest tego depotu, inne depoty instalacji
(zainstalowane warstwy, wcześniejsze cele), foldery już istniejące w folderze gry (readdir, z limitem wpisów), na końcu
pierwsza pisownia w samym manifeście (pliki w kolejności bez wielkości liter). Cała ścieżka pliku, którą manifest odniesienia
ma w innej wielkości liter (zmiana tylko wielkości), zostaje w pisowni zainstalowanej. Przepisywane są **tylko warianty ASCII o
tej samej długości** (w miejscu; kolejność sortowania bez zmian; nazwy spoza ASCII nietknięte). Zapisany manifest ma już
pisownię kanoniczną, więc kolejne aktualizacje porównują się z nią. Dziennik: `install.stage 23` (liczba przepisanych ścieżek),
`download.state 4270` / `depot.failed 4270`. Gry Epic/GOG — poza zakresem tej pozycji.

## 3. Ścieżka `C:\Program Files (x86)\Steam\steamapps\common\<installdir>`

Steam Online udostępnia folder z appinfo w bibliotece Steam w prefiksie. Manifest używa tej samej jednoczłonowej nazwy dozwolonej w Windows. Gra i jej katalog roboczy pozostają na `Z:`. Szczegóły zawiera [audyt startu i systemu plików](STEAM_ONLINE_INTEGRATION.md#system-plików-tytułu-i-start-gry).

- Na hoście z obsługą dowiązań aplikacja zachowuje lub zastępuje rzeczywiste dowiązanie symboliczne i usuwa powielone wpisy Wine. Istniejący plik lub katalog ma pierwszeństwo. Aplikacja usuwa sprzeczny wpis w tabeli i zatrzymuje start online.
- W tytule GPU funkcja `ps5_symlink` zwraca `EPERM`. Po tym błędzie, `ENOTSUP`/`EOPNOTSUPP` lub `ENOSYS` funkcja `runtime_prefix_steam_link` zapisuje `nazwa<TAB>bezwzględna ścieżka gry<LF>` w `steamapps/common/.pw-symlinks`. Inne błędy zatrzymują przygotowanie. Wine może odczytać cel poza prefiksem, także na USB.
- Pod blokadą gry, przed startem Wine, aplikacja czyta najwyżej 4096 bajtów. Odrzuca bajt NUL, zbyt dużą tabelę, plik inny niż zwykły lub wykryte wielokrotne dowiązania twarde. Zachowuje obce wiersze bajt po bajcie. Wszystkie wpisy o dokładnie tej nazwie zastępuje jednym na początku. Odrzuca tabulator i znak końca wiersza w celu, ścieżki od 1024 bajtów i ponad 64 wpisy. Gra trafia na początek, bo każdy moduł Wine dzieli 64 miejsca między różne katalogi. Zapis kończy się synchronizacją pliku, zmianą nazwy w tym samym katalogu i synchronizacją katalogu.
- Plik `.ps5pcgl-steam-link` w prefiksie przechowuje nazwę i cel. Przenoszenie i odinstalowanie usuwają tę parę. Reset usuwa ją przed przeniesieniem zawartości `Program Files (x86)`. Usuwanie prefiksu i sprzątanie danych kasują pliki i dowiązania bez wchodzenia do celu. Cloud wyklucza bibliotekę Steam, tabele i metadane startu ze skanowania, mapowania i kopii. Po zwykłym powrocie można ponownie użyć biblioteki. Po zmianie położenia gry następny start online aktualizuje cel.

**Offline** zachowuje przełącznik w menu „Zarządzaj”. Nowa instalacja może już mieć `steam_path = ON`. W starszej instalacji bez ustawień opcja jest domyślnie wyłączona. Po włączeniu na hoście z obsługą rzeczywistych dowiązań profil nadal może wskazywać C:. Na konsoli pozostaje dotychczasowe Z:, również przy domyślnym ustawieniu nowej instalacji. Start offline nie tworzy tabeli Wine. Kod 883 nadal ma wartości 1 dla rzeczywistego dowiązania, 2 dla braku takiej możliwości, 3 dla wyłączonej opcji i 4 dla braku metadanych.

## 4. Foldery Steam Cloud przed startem

Steam tworzy foldery zapisów z reguł `ufs` zanim gra wystartuje; niektóre gry bez nich nie zapisują albo się wywracają (Playden
#714). Nowe `steam_cloud_prepare_folders` (bez sieci) mapuje reguły Windows (`root` + `path` z `{64BitSteamID}`/`{Steam3AccountID}`,
foldery powłoki z `user.reg` prefiksu, jak synchronizacja) i folder `remote` gbe, i zakłada brakujące foldery 0777 w prefiksie
(oraz w folderze gry dla `GameInstall`, bez `.ps5steam`/`steam_settings`). Istniejąca pisownia jest używana (Windows ignoruje
wielkość liter); plik albo dowiązanie po drodze → ta reguła jest pomijana (`cloud.failed 13` = errno). Działa także przy
wyłączonej synchronizacji Cloud i dla gier bez zapisów w chmurze — jak Steam. Wołane przez nowy op `GameLaunchOps.cloud_folders`
(`ui_bridge_net.c`) po przygotowaniu prefiksu; błąd nie blokuje startu (`runtime.failed 882`, `runtime.stage 882` = liczba
utworzonych folderów, `cloud.stage 13` = to samo w module Cloud).

## 5. Bardzo duże manifesty i listy plików

| Limit | Było | Jest | Uwagi |
| --- | --- | --- | --- |
| treść ZIP manifestu (`STEAM_MANIFEST_MAX_BYTES`) | 64 MiB | **128 MiB** | i tak ≤ wolna pamięć zarządzana (`memory_headroom`) |
| strumień po rozpakowaniu | 512 MiB | **1 GiB** | strumieniowo przez okno 32 KiB, nigdy w całości |
| pliki / fragmenty (`STEAM_MANIFEST_MAX_FILES/CHUNKS`) | 200 000 / 2 000 000 | **1 000 000 / 8 000 000** | też limit zapisanego modelu (`install_manifest_load`) |
| jeden `FileMapping` | 16 MiB | 16 MiB | ≈ 280 000 fragmentów jednego pliku |
| appinfo | 4 MiB | 4 MiB | |

Model w pamięci zarządzanej ≈ 56 B/plik + 40 B/fragment + nazwy, więc rzeczywistą granicą jest budżet `memory_limit()`
(64–512 MiB). **Jawne podniesienie przez `memory_budget`:** przed pobraniem manifestu, gdy wolne miejsce w budżecie
(`memory_headroom`) jest mniejsze niż limit manifestu, menedżer zmniejsza pamięć podręczną okładek (`shrink_covers`, wraca po
zadaniu), a brak pamięci kończy się jak dotąd `DL_ERR_MEMORY` (ponawiane, potem błąd z podpowiedzią). Test hosta: manifest
> 16 MB (3 pliki × 140 000 fragmentów, ZIP bez kompresji) parsuje się, szczyt pamięci < 64 MiB.

## 6. Pliki i API

| Plik | Zmiana |
| --- | --- |
| `src/install_store.{h,c}` | `InstallOptions` + `install_options_load/save/dlc_off/set_dlc` (`options.bin`, kopiowany przy przenoszeniu), `install_manifest_spell`, `install_plan_keep`, `install.stage 23` |
| `src/download_manager.{h,c}` | DLC: `download_query_dlc`, `download_dlc_status`, `download_set_dlc`, `download_dlc_entries` (czysta); `download_set_steam_path`; `DownloadAppState.steam_path`; wyłączone DLC w `select_depots`/`check_one`; `apply_options`; ochrona usuwania + „Sprawdź pliki” po nakładce; jedna pisownia (`spell_manifest`); `steam_path=ON` dla nowych instalacji; okładki zmniejszane przed dużym manifestem |
| `src/steam_manifest.{h,c}` | podniesione limity (§5) |
| `src/steam_cloud.{h,c}` | `steam_cloud_prepare_folders`, `cloud.stage/failed 13` |
| `src/runtime_prospero.{h,c}` | `RuntimeLaunchSpec.windows_dir`, `runtime_windows_path_at`, `runtime_prefix_steam_link` |
| `src/game_launch.{h,c}` | `options.bin` przy starcie, op `cloud_folders`, dowiązanie steamapps, wyłączone DLC poza gbe, `runtime.stage 882/883` |
| `src/ui_model.h`, `src/ui_bridge.{h,c}`, `src/ui_bridge_net.c` | `UiDlcList`, `UiGameDetail.steam_path`, ops `dlc_query/dlc_status/dlc_set/steam_path_set`, intencje `UI_INTENT_DLC_LIST/DLC_SET/STEAM_PATH`, komunikaty `UI_NOTICE_DLC_QUEUED/STEAM_PATH` |
| `src/app_shell.{h,c}`, `src/ui_screens.c` | menu `APP_MENU_DLC`, wiersze `APP_ITEM_DLC/STEAM_PATH/DLC_ENTRY/DLC_STATUS`, `AppMenuItem.index`, `APP_MENU_MAX` 40, przewijanie długiego menu |
| `lang/pl.lang`, `lang/en.lang` | `menu.dlc`, `shell.item.dlc*`, `shell.item.steam_path`, `shell.value.dlc_*`, `shell.value.steam_path_*`, `notice.dlc_queued`, `notice.steam_path` |

## 7. Diagnostyka (tylko kody, nigdy AppID/nazwy/ścieżki)

| Zdarzenie | Znaczenie |
| --- | --- |
| `download.state 4270` | ścieżki przepisane na jedną pisownię (liczba); `depot.failed 4270` = errno |
| `download.state 4271` | „Sprawdź pliki” dodane po wyłączeniu DLC nakładającego pliki (0 ok, inaczej errno) |
| `depot.failed 4272` | zapis `options.bin` nowej instalacji nie wyszedł (errno) |
| `download.state 4273` | zapis wyborów gracza (0 ok, 1 nie wyszedł — gra zniknęła/IO) |
| `install.stage 23` | `install_manifest_spell`: przepisane ścieżki |
| `cloud.stage 13` / `cloud.failed 13` | foldery zapisów utworzone (liczba) / reguła pominięta (errno) |
| `runtime.stage 882` / `runtime.failed 882` | foldery Cloud przed startem (liczba / errno) |
| `runtime.stage 883` / `runtime.failed 883` | ścieżka steamapps: 1 użyta, 2 niemożliwa, 3 wyłączona, 4 brak installdir / errno |

## 8. Co zostaje otwarte

- Próby na konsoli (plik weryfikacji): wyłączenie/włączenie DLC prawdziwej gry, gra z `Content/content`, odczyt gry przez
  klienta Valve za pomocą tabeli Wine (na `/data` i `/mnt/usbN`), foldery Cloud.
- Jedna pisownia i zarządzanie DLC tylko dla Steam (Epic/GOG mają własne silniki; Epic już usuwa pakiety DLC, których nie ma).
- Wybór zapisany w ułamku sekundy przed zamknięciem aplikacji może przepaść (§1.6).
- Menu DLC ma ≤ 38 wierszy (`UI_DLC_MAX`); gry z większą liczbą posiadanych DLC z depotami pokażą pierwsze 38.
