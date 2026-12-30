# Warstwa Steamworks (gbe_fork) — zadanie 52

[English version](en/STEAMWORKS_LAYER.md)

Moduł `src/steamworks_layer.{c,h}` przygotowuje grę ze Steam API do uruchomienia
bez klienta Steam: podmienia `steam_api.dll` / `steam_api64.dll` gry na bibliotekę
**gbe_fork** (tryb „regular”, LGPL-3.0, binaria bez zmian z pakietu runtime) i zapisuje
obok niej `steam_settings/` z danymi **zalogowanego właściciela** i jego **prawdziwych
licencji**. Plik wykonywalny gry nie jest zmieniany. Oryginał zostaje jako
`<nazwa>.orig` i wraca przez `steamworks_restore`.

Gry ze starym API Steam2 (`steam.dll` klienta Steam, sprzed 2008 r.) nie używają gbe — dostają własny zastępnik: [STEAM2.md](STEAM2.md).

Źródła decyzji: research/STEAM_CLOUD_STEAMSTUB_GBE.md §4,
research/DESIGN_E_G.md (WP-G). Sposób działania (podmiana + `.orig`
+ ustawienia z licencji) jest wzorowany na playden-ps5 `runtime/steamworks` (GPL-3.0);
kod C jest własny. Listę rodzin interfejsów przejęto jako fakty z gbe_fork
`tools/generate_interfaces`.

## Granica licencji

`steamworks_apply` przyjmuje wynik sprawdzenia licencji (`SteamworksLicense`:
`appid`, `steamid`, `owned`). Bez `owned==1` albo przy niezgodnym AppID/SteamID
zwraca `STEAMWORKS_E_LICENSE` i **niczego nie dotyka** (test). Wywołujący (WP-D/WP-F)
ustala `owned` z licencji sesji (pakiety → AppID). Emulator odpowiada wyłącznie
w imieniu tego właściciela:

- `configs.app.ini`: `unlock_all=0` (domyślnie gbe ma 1!) i tylko **posiadane** DLC
  (`<appid>=DLC <appid>`, posortowane, bez duplikatów, bez AppID gry);
- `depots.txt`: zainstalowane depoty, po nich aplikacje z `owned_app_ids.txt` (pusty zbiór = brak pliku);
- `owned_app_ids.txt` (1.1.8, poz. 23a z research/PEERS_2026-11-16.md, pomysł z
  `kSourceSdkBaseApps` Playdena): posiadane przez konto aplikacje Source SDK Base (215, 218, 243730, 243750;
  `steamworks_source_sdk_owned` — tylko `owns()==1`, bez AppID gry, `SteamworksIdentity.owned_apps`, najwyżej 16). Gra lub mod
  Source pyta Steam, czy konto ma którąś z nich (Black Mesa bez 215: „A Source engine game is required to run mods”). Plik czyta
  gbe_fork z poprawkami leolobato `7100368e`/`ca45922c`; nasz niezmieniony gbe `release-2026_09_27` w `BIsSubscribedApp`
  sprawdza też listę `depots.txt`, dlatego te AppID trafiają również tam — nigdy na listę DLC. Plik jest per konto (usuwa go
  `steamworks_forget`);
- `configs.user.ini`: nazwa konta (lokalna, oczyszczona), SteamID64, język API,
  opcjonalnie kraj i `ticket=` (zaszyfrowany bilet aplikacji, base64),
  `local_save_path=C:\Program Files (x86)\Steam\userdata\<Steam3AccountID>`;
- W `configs.main.ini` zawsze obowiązują `offline=1`, `disable_networking=1`, `disable_lan_only=0`,
  `disable_source_query=1` i `share_leaderboards_over_network=0`. Tylko `disable_lobby_creation` zależy od gry i profilu.
- `supported_languages.txt` (kody API Steam; nieznany język → `english`),
  `steam_appid.txt`, `steam_interfaces.txt` (z oryginału, gdy coś znaleziono);
- opcjonalnie `app_ownership_ticket.bin` — bilet własności (EMsg 858) dla
  **łatanego** gbe (zadanie 52a, WP-K); zwykły gbe go ignoruje. Brak biletu w
  wywołaniu usuwa stary plik.
- `[app::cloud_save::win] dirN={::WinMyDocuments::}/...` z reguł `ufs` (tylko korzenie
  Windows znane gbe, ścieżki bez `..`, `:`, `%`, nieznanych `{}`; reguły innych
  platform i `gameinstall` pomijane), `create_specific_dirs=1` gdy jest choć jedna.

## Lokalne lobby w trybie offline (1.6.0)

**Ale & Tale Tavern** (Steam 2683150) tworzy lobby także dla jednego gracza. Tylko dla tej gry aplikacja domyślnie
zapisuje `disable_lobby_creation=0`. Pozostałe gry nadal dostają `1`. Gry, które po odmowie przechodzą do trybu solo,
po udanym utworzeniu lobby mogą pokazać opcje gry online albo czekać na graczy, którzy nie mogą dołączyć.

W **Profil gry → Opcje runtime → Zmienna środowiska** można zmienić to dla jednej gry.

- `PW_STEAM_LOBBY=1` (lub `on`) pozwala utworzyć lobby w procesie gry.
- `PW_STEAM_LOBBY=0` (lub `off`) przywraca odmowę tworzenia lobby z poprzedniej wersji.
- Usunięcie wiersza lub nieznana wartość przywraca ustawienie domyślne dla danego AppID.

Zmiana działa od następnego uruchomienia offline, również w już zainstalowanej grze. Aplikacja za każdym razem zapisuje
`steam_settings/configs.main.ini` obok biblioteki gbe lub w `.ps5steam-steamclient/steam_settings/`, nawet gdy DLL jest aktualna.
Ręczne zmiany w INI zostaną nadpisane. Kopia lokalna wymaga jak dotąd włączenia `PW_LOCAL_STEAM=1` i potwierdzonej licencji.
Wiersz dotyczący lobby czyta tylko aplikacja. Steam Online działa jak dotąd.

**Granice emulacji.** Wnioski dla gbe `release-2026_09_27` pochodzą z `release/steam_settings.EXAMPLE/configs.main.EXAMPLE.ini`,
napisów i analizy kodu maszynowego DLL. Lokalnie nie było źródeł forka. Przykład ostrzega, że bez sieci lobby może nie działać.
W tej wersji warunek `disable_lobby_creation` jest niezależny od transportu.

- Przy wartości `0` gbe trzyma lobby w pamięci gry. Gracz jest właścicielem i pierwszym członkiem. Można zapisywać
  i odczytywać dane lobby. Gra dostaje wynik wywołania oraz zdarzenia `LobbyCreated_t`, `LobbyEnter_t` i `LobbyDataUpdate_t`
  przy obsłudze wywołań zwrotnych.
- `disable_networking=1` pomija tworzenie gniazd UDP i TCP oraz zatrzymuje wysyłkę przed dostarczeniem pakietów do siebie.
  `disable_source_query=1` blokuje osobny nasłuch zapytań serwera. Sam uchwyt `CreateListenSocketP2P` nie zapewnia połączenia.
  Gry wymagające `ConnectP2P` lub `SendP2PPacket` do własnego SteamID mogą nadal utknąć przy starcie.
- `offline=1` zmienia stan logowania (`BLoggedOn()` zwraca fałsz). `disable_lan_only=0` zachowuje domyślne ograniczenie
  do LAN w eksperymentalnym trybie steamclient w Windows. Zwykła biblioteka pomija ten klucz. Gra może korzystać
  z własnych funkcji sieciowych poza gbe.

## Język gry (fala 4)

`steamworks_language_resolve(override)` daje język używany przez warstwę i przez wybór depotów menedżera pobierania:
poprawny wybór gracza (`ui-prefs.bin`, wiersz „Język gier”) albo język systemu konsoli
(`steamworks_system_language`: w aplikacji natywnej raz `sceSystemServiceParamGetInt(1 = SCE_SYSTEM_SERVICE_PARAM_ID_LANG)`,
wynik w pamięci; payload i host → `english`). Mapowanie `SCE_SYSTEM_PARAM_LANG_*` → nazwa Steam
(`steamworks_language_for_system`):

| Wartość systemu | Steam | Wartość systemu | Steam |
| --- | --- | --- | --- |
| 0 japoński | `japanese` | 16 polski | `polish` |
| 1 angielski (US) / 18 (GB) | `english` | 17 portugalski (BR) | `brazilian` |
| 2 francuski / 22 (CA) | `french` | 19 turecki | `turkish` |
| 3 hiszpański | `spanish` | 20 hiszpański (LA) | `latam` |
| 4 niemiecki | `german` | 21 arabski | `arabic` |
| 5 włoski | `italian` | 23 czeski | `czech` |
| 6 niderlandzki | `dutch` | 24 węgierski | `hungarian` |
| 7 portugalski (PT) | `portuguese` | 25 grecki | `greek` |
| 8 rosyjski | `russian` | 26 rumuński | `romanian` |
| 9 koreański | `koreana` | 27 tajski | `thai` |
| 10 chiński tradycyjny | `tchinese` | 28 wietnamski | `vietnamese` |
| 11 chiński uproszczony | `schinese` | 29 indonezyjski | `indonesian` |
| 12 fiński, 13 szwedzki, 14 duński, 15 norweski | `finnish`, `swedish`, `danish`, `norwegian` | 30 ukraiński | `ukrainian` |

Inne wartości → `english`. Lista ustawień (`steamworks_language_choice`, indeks zapisywany w `ui-prefs.bin`, tylko dopisywana):
0 = automatycznie, potem 30 języków gbe z polskimi nazwami (`steamworks_language_label`), polski pierwszy.

## Cykl życia (wywołania tylko przy zatrzymanej grze, w wątku roboczym)

| Wywołanie | Działanie |
| --- | --- |
| `steamworks_find` | `steam_api.dll`/`steam_api64.dll` (dowolna wielkość liter) pod katalogiem gry; bez dowiązań i ukrytych folderów, głębokość ≤ 10, ≤ 16 DLL, ≤ 200 000 wpisów |
| `steamworks_apply` | dla każdej DLL: kopia `.orig` → zapis stanu → podmiana → `steam_settings/`; idempotentne |
| `steamworks_restore` | `.orig` → DLL (weryfikacja bajt w bajt), potem usuwa `.orig`, stan i pliki, które zapisała warstwa. Gdy DLL jest już oryginałem gry (naprawa „Sprawdź pliki” lub aktualizacja przy włączonej warstwie), sprząta pozostałości: `.orig` tylko wtedy, gdy to na pewno nasza kopia (te same bajty co DLL lub co zapisany oryginał), oraz `steam_settings/`; usuwa też pliki tymczasowe `.<nazwa>.ps5steam-tmp` po przerwanym zapisie |
| `steamworks_forget` | wylogowanie: usuwa pliki per konto (`configs.user.ini`, bilet), DLL zostają |
| `steamworks_interfaces[_file]` | skan wersji interfejsów jak gbe `generate_interfaces` (strumieniowo, bloki 64 KiB) |
| `steamworks_remote_dir` | folder ISteamRemoteStorage w prefiksie — ten sam, który mapuje Steam Cloud |

Rozpoznanie emulatora: kompilacje gbe zawierają domyślną nazwę folderu zapisów
`GSE Saves`; biblioteka Valve nigdy. Plik z tym znacznikiem **nigdy** nie zostaje
zapisany jako `.orig`, a `.orig` z tym znacznikiem jest odrzucany (`STEAMWORKS_E_ORIGINAL`).
Biblioteka emulatora musi mieć znacznik i architekturę zgodną z nazwą.

Stan per folder: `steam_settings/ps5steam-layer.txt` (`version=1`, wiersze
`dll<TAB>nazwa<TAB>rozmiar_oryg<TAB>fnv64_oryg<TAB>rozmiar_emu<TAB>fnv64_emu`).
FNV-1a 64 + rozmiar wykrywają przypadkowe uszkodzenie `.orig` (nie jest to ochrona
kryptograficzna — kto może pisać do katalogu gry, może zrobić wszystko). Moduł nie
używa mbedTLS, więc kompiluje się także w buildzie payloadu nieinteraktywnego.
Integralność samego gbe sprawdza manifest sum pakietu runtime (WP-F/WP-K).

Odporność na przerwanie: `.orig` i stan są zapisywane **przed** podmianą; każdy zapis
to plik tymczasowy w tym samym folderze + `fsync` + `rename` + `fsync` folderu.
Przerwanie po każdym kroku (`backup`, `swap`, `settings`) jest naprawiane kolejnym
`apply` (test „power loss” z `_exit`). Aktualizacja gry (nowa oryginalna DLL) staje
się nowym `.orig`; aktualizacja runtime (nowy gbe) jest podmieniana ponownie, `.orig`
zostaje.

## Tryb steamclient (gry sprawdzające podpis `steam_api.dll`)

Próba PS5 2026-10-25: DiRT Rally (310560, 32-bit) pokazuje logo i po ~4 s kończy się czysto (`wine-exit`).
`drt.exe` importuje `WINTRUST!WinVerifyTrust`, `CRYPT32!CryptVerifyMessageSignature` i
`imagehlp!ImageEnumerateCertificates` oraz zawiera napis `steam_api.dll`: sprawdza podpis Authenticode
Valve biblioteki, a podmieniona biblioteka gbe jest niepodpisana. Rozwiązanie (gbe_fork „experimental
steamclient”): **oryginalna, podpisana `steam_api.dll` zostaje**, a gbe udaje klienta Steam.

- Wykrycie (`pe_image.c`, `PE_IMPORT_SIGNATURE_CHECK`): wybrany plik `.exe` importuje po nazwie
  `WinVerifyTrust[Ex]` (wintrust.dll) albo `ImageEnumerateCertificates`/`ImageGetCertificateData`
  (imagehlp.dll) **i** `steam_api(64).dll`. Sama nazwa DLL nie wystarcza (np. `MapFileAndCheckSumA`).
- Wybór (`game_profile_steam_client`): „Profil gry → Emulacja Steam”: *Automatycznie* (powyższe wykrycie),
  *Biblioteka steam_api* (podmiana jak dotąd), *Klient Steam (steamclient)*. Rekord profilu v5 (bajt
  `steam_mode`) tylko przy wyborze gracza.
- `steamworks_apply_client(root, emulator_dir, arch, appid_dir, …)`: (1) podmienione wcześniej DLL wracają z `.orig`
  (logika `restore`), (2) do `<root>/.ps5steam-steamclient/` trafiają `steamclient(64).dll` + `GameOverlayRenderer(64).dll`
  architektury gry (kopiowane tylko przy różnicy rozmiaru/FNV; pliki drugiej architektury są usuwane), (3) obok nich
  `steam_settings/` (te same pliki co w trybie biblioteki, bez `steam_interfaces.txt` — steamclient obsługuje każdą wersję),
  (4) `steam_appid.txt` w folderze startowym gry (Valve `steam_api` czyta go z bieżącego katalogu), tylko gdy gra go nie ma;
  zapisany w `ps5steam-client.txt` i usuwany przy powrocie tylko, gdy nadal zawiera same cyfry.
- `steamworks_apply` (tryb biblioteki) i `steamworks_restore` usuwają folder steamclient i nasz `steam_appid.txt`;
  `steamworks_forget` usuwa też `configs.user.ini` i `owned_app_ids.txt` z folderu steamclient.
- Rejestr prefiksu (`runtime_prefix_steamclient`, `runtime_prospero.c`): w `user.reg` klucz
  `HKCU\Software\Valve\Steam\ActiveProcess` = `SteamClientDll`, `SteamClientDll64` (ścieżki `Z:\…\.ps5steam-steamclient\…`),
  `pid` = `0x20`, `ActiveUser` = `0x771F810D` (stała z ColdClientLoader, bez danych konta), `Universe` = `Public`.
  Blok jest zastępowany w całości, reszta rejestru bajt w bajt bez zmian; brak `user.reg` (Wine jeszcze nie działał w
  prefiksie) → plik z nagłówkiem Wine. Tryb biblioteki usuwa klucz. Zapis tylko przy zatrzymanym Wine (etap przygotowania).
- **Dlaczego bez ColdClientLoadera:** loader uruchamia grę przez `CreateProcess` (wstrzymany proces + wstrzyknięcie)
  i czeka na nią. Tytuł prospero-win uruchamia jeden proces Wine (`run_wineboot failed to start wineboot c00000bb`
  w każdym logu sesji = `STATUS_NOT_SUPPORTED` przy tworzeniu procesu), więc loader by nie wystartował gry. Pliki
  `steamclient_loader_x86/x64.exe` są w pakiecie tylko informacyjnie. Zamiast loadera warstwa sama zapisuje to, co loader
  ustawia w rejestrze.
- **`pid` (niepotwierdzone na PS5):** Valve `steam_api` uznaje Steam za uruchomiony, gdy proces z `ActiveProcess\pid`
  żyje. Bez loadera żyje tylko sama gra; Wine nadaje pierwszemu procesowi id `0x20` (główny wątek `0x24` — tak jest w
  logach sesji DiRT Rally). Gdy runtime zacznie uruchamiać inne procesy przed grą (np. działający `wineboot`), id się
  przesunie i trzeba będzie innego rozwiązania (np. łatka tytułu ustawiająca `pid` po starcie).
- **Podpis w Wine (niepotwierdzone):** czy `WinVerifyTrust`/`CryptVerifyMessageSignature` Wine akceptują podpis Valve
  (łańcuch do głównego CA w magazynie Wine). W Proton gra działa z oryginalną biblioteką, co sugeruje, że tak.
- Brak plików steamclient w pakiecie runtime (starszy pakiet): tryb biblioteki, `runtime.failed 847` (error = arch),
  `GameLaunchReport.steam_client_fallback = 1`.

## Mapa Steam Input (poz. 33a, aplikacja 1.2.0)

Pozycja 33a z research/PEERS_2026-11-16.md; pomysł z Playden `src/runtime/steam_input.cpp`
(leolobato/playden-ps5 `98cb2d9`, GPL-3.0) — kod C własny (`src/steam_input.{c,h}`), bez kopiowania.

- Gra z manifestem akcji Steam Input (`steam_input_manifest.vdf`, dowolna wielkość liter, głębokość ≤ 6, bez dowiązań i
  ukrytych folderów, ≤ 50 000 wpisów) wskazuje konfigurację na typ pada: bierzemy `controller_xboxone`, potem
  `controller_xbox360`, `controller_ps5`, `controller_ps4` (pierwsza `path`). Ścieżka względem folderu manifestu, każdy człon
  w dowolnej wielkości liter, bez `..` i ścieżek bezwzględnych; `\` jak pisze Steam zamieniany na `/`.
- Konfiguracja (`controller_mappings`) → jeden plik gbe_fork na zestaw akcji: `steam_settings/controller/<zestaw>.txt`, linie
  `AKCJA=PRZYCISK[,PRZYCISK][=tryb]` (nazwy przycisków i osi z gbe_fork `README.release.md` „Controller”). Tylko presety
  zestawów akcji (warstwy akcji i „modeshift” pomijamy), tylko aktywatory `Full_Press` z wiązaniem `game_action` (długie /
  podwójne naciśnięcia odpadają: gbe ma tylko zwykły przycisk). Źródła: `button_diamond`/`switch` (A, B, X, Y, START, BACK,
  LBUMPER, RBUMPER, krzyżak), `joystick`/`right_joystick` (`joystick_move`/`joystick_camera` → `LJOY`/`RJOY`, klik →
  `LSTICK`/`RSTICK`, tryb `dpad` → `DLJOY*`/`DRJOY*`), `dpad` (`DUP`… albo `DPAD`), spusty (`trigger` → `LTRIGGER`/`RTRIGGER`,
  pełne wciśnięcie → `DLTRIGGER`/`DRTRIGGER`).
- **Utracona akcja**: drążek lub spust w trybie, którego gbe nie odtworzy (mysz, flick stick). Polityka `AUTO` nie zapisuje
  wtedy żadnej mapy (gra, która czyta też XInput, chowa ten pad, gdy Steam Input zgłosi kontroler — przypadek Euro Truck
  Simulator 2 u Playdena); `FULL` zapisuje mapę bez tych akcji.
- **Przełącznik (domyślnie wyłączony)**: linia profilu gry `[debug] env` `PW_STEAM_INPUT=off|auto|full` (też `0|1|2`) —
  czyta ją aplikacja (`steam_input_policy`); runtime dostaje ją bez zmian i ją pomija. Bez linii: wbudowana lista (No Man's Sky
  275850 → `AUTO`), inaczej `OFF`. `OFF` usuwa mapę zapisaną wcześniej.
- Warstwa (`SteamworksIdentity.input`): zapisuje pliki obok każdej DLL (i w trybie steamclient), ich nazwy w
  `steam_settings/ps5steam-input.txt`; zestaw zapisany wcześniej, a nieobecny teraz, usuwa; pliku o tej nazwie, którego nie
  zapisała (gracza), nie nadpisuje ani nie usuwa (zestaw pominięty). Zestaw `GamepadSetting` z manifestu zastępuje mapę
  silnika Quantic Dream. `restore` usuwa wszystko, co warstwa zapisała.
- Limity (przekroczenie = brak mapy, nigdy obcięta): 32 zestawy, 256 akcji na zestaw, 8 przycisków na akcję, 8 KiB tekstu na
  zestaw, 1024 grupy, 4096 wiązań, plik ≤ 4 MiB.
- Uwaga: No Man's Sky czeka na wywołania zwrotne Steam Input (podłączenie, wczytanie konfiguracji), które gbe_fork wysyła
  dopiero z poprawką leolobato `509fcb90` (Detanup01/gbe_fork#648); nasz niezmieniony `release-2026_09_27` ich nie ma — sama
  mapa może nie wystarczyć (próba PS5, ewentualnie nowy gbe w runtime).

## Lokalne kopie gier Steam (poz. 33b, aplikacja 1.2.0)

Gra lokalna ([LOCAL_GAMES.md](LOCAL_GAMES.md)) będąca kopią gry Steam, którą **posiada zalogowane konto Steam**, dostaje tę
samą warstwę co zainstalowana gra Steam. Pomysły (własny `steam_appid.txt` kopii, brakujący `steam_api`, ColdClientLoader,
inne emulatory zostawione w spokoju) z PC5 `title/pc5_steam.c` (bornaradusin/PC5 `3a2decc`, LGPL-2.1+); kod własny.

- `steamworks_local_inspect` (tylko odczyt): DLL `steam_api*` kopii i ich rodzaj — podpisana przez Valve (tabela certyfikatów
  PE wymienia „Valve”; rozpoznanie, nie kryptograficzna weryfikacja), już nasza (`.orig` albo notatka dodania), cudza (znacznik
  gbe bez naszego stanu) albo niepodpisana; pliki innych emulatorów/poprawek (`steam_emu.ini`, `OnlineFix*`, `SmartSteamEmu*`,
  `steam_api*_o.dll`, `cream_api.ini`, `ALI213.ini`, `valve.ini`, `CPY.ini`, `CODEX.ini`, `3DMGAME.ini`) w katalogu głównym,
  folderze startowym i obok DLL; brakujący `steam_api(64).dll` przy zwykłym (nie opóźnionym) imporcie programu.
- Kandydaci AppID (kolejno, bez powtórzeń): `steam_appid.txt` obok programu, w katalogu głównym, obok biblioteki Valve;
  `AppId=` z `ColdClientLoader.ini`; dopasowanie okładki z biblioteki (`local_library_steam_appid`).
- Werdykt: `READY`, `NONE` (nic do zrobienia), `NO_APPID`, `FOREIGN` (inny emulator — kopia bez zmian), `UNSIGNED` (biblioteka
  bez podpisu Valve — bez zmian).
- **Przełącznik (domyślnie wyłączony, przegląd 2026-11-16/17)**: warstwa zapisuje w folderze kopii (podmiana `steam_api`,
  `.orig`, `steam_settings/`, dodana DLL), a [LOCAL_GAMES.md](LOCAL_GAMES.md) nie pozwala na to żadnemu automatowi — dlatego
  decyduje gracz, per gra: linia profilu `[debug] env` `PW_LOCAL_STEAM=1` (też `on`) włącza warstwę dla posiadanej kopii;
  `PW_LOCAL_STEAM=0` (`off`) przywraca warstwę zapisaną wcześniej (droga powrotu, bez konta); bez linii (albo inna wartość)
  kopii nawet nie oglądamy — jak przed 1.2.0. Linię czyta aplikacja; runtime dostaje ją bez zmian i ją pomija.
- Bramka licencji (`game_launch.c`, przy `PW_LOCAL_STEAM=1` i zalogowanym koncie Steam): pierwszy kandydat z `owns()==1` → `steamworks_apply_local`
  (brakujący `steam_api` trafia obok programu, najpierw notatka `<dll>.ps5steam-added`; `restore` usuwa oba) i mapa Steam Input
  jak wyżej. Żaden kandydat nieposiadany → wcześniejsza warstwa przywrócona; licencja nieznana (`-1`, `-2`) → kopia bez zmian.
  Program sprawdzający podpis `steam_api` (tryb steamclient) — kopia bez zmian (tryb steamclient dla kopii lokalnych: do zrobienia).
- ColdClientLoader (loader gbe uruchamia grę jako drugi proces — konsola tego nie potrafi): gdy skan wybrał
  `steamclient_loader*.exe`, start dostaje program z `Exe=` pliku `ColdClientLoader.ini` (względem folderu loadera, w obrębie
  kopii, każdy człon w dowolnej wielkości liter, plik `*.exe`), a biblioteka Valve dostaje warstwę.

## Statusy (`steamworks_message` — po polsku)

| Kod | Znaczenie |
| --- | --- |
| 0 `OK` | gotowe |
| 1 `E_ARGUMENT` | błędne dane (AppID/SteamID 0, za dużo DLC > 4096 / depotów > 256, bilety > 4096 B) |
| 2 `E_LICENSE` | brak potwierdzonej licencji tej gry na koncie |
| 3 `E_EMULATOR` | brak/uszkodzony gbe w runtime (bez znacznika lub zła architektura) |
| 4 `E_READ` | nie można odczytać DLL / katalogu gry |
| 5 `E_BACKUP` | nie można zachować `.orig` |
| 6 `E_ORIGINAL` | utracony lub uszkodzony oryginał — „Sprawdź pliki” |
| 7 `E_WRITE` | podmiana/przywrócenie nie powiodło się |
| 8 `E_SETTINGS` | zapis `steam_settings/` |
| 9 `E_LIMIT` | limity (liczba DLL, długość ścieżki, plik > 32 MiB) |
| 10 `E_UNSAFE` | dowiązanie lub katalog w miejscu pliku |

Plik DLL o nazwie niezgodnej z architekturą (np. PE32 jako `steam_api64.dll`) jest
pomijany (`skipped`) i nietknięty.

## Diagnostyka (tylko liczby)

`runtime.stage`: `5100` start `apply` (error 0), `5101` koniec `apply` (error = liczba DLL),
`5102` koniec `restore` (error = przywrócone), `5103` koniec `forget` (error = liczba DLL),
`5104` start trybu steamclient (error = arch), `5105` koniec (error = skopiowane pliki).
Uruchamianie (`game_launch.c`): `runtime.stage 846` tryb (error 1 biblioteka, 2 steamclient), `runtime.failed 847`
brak steamclient w pakiecie (error = arch), `runtime.failed 848` zapis rejestru prefiksu (error = errno).
`runtime.failed`: `5100 + status` (5101–5110), error = errno. Zakres 5100–5199 jest
zarezerwowany dla warstwy Steamworks (WP-F używa `runtime.*` dla runtime/uruchamiania).
Poz. 33 (1.2.0): `5106` kopia lokalna (error = werdykt × 10 + źródło pierwszego AppID), `5107` dodany `steam_api` (error = arch),
`5108` bramka licencji kopii lokalnej (1 warstwa, 2 nieposiadana, 3 licencja nieznana, 4 tryb steamclient, 5 brak konta,
6 `PW_LOCAL_STEAM=0` — warstwa przywrócona),
`5110 + status` mapa Steam Input (`5110` zestawy, `5111` brak, `5112` utracone akcje, `5113` błąd — error = errno).
Ścieżki, nazwy konta, SteamID i bilety nie trafiają do diagnostyki.

## Integracja (wykonuje integrator)

- Źródło gbe: `third_party/gbe_fork/` (WP-K), tag `release-2026_09_27`, `release/regular/x32|x64`;
  w pakiecie runtime np. `<runtime>/steamworks/steam_api.dll` i `steam_api64.dll`
  — tę ścieżkę przekazać jako `emulator_dir`.
- Kolejność startu gry: licencja → `steamworks_apply` → Cloud (pobranie) → start
  → Cloud (wysłanie). Wylogowanie: `steamworks_forget` dla zainstalowanych gier.
- „Sprawdź pliki”/aktualizacja (WP-A/WP-D): podmieniona DLL różni się od manifestu.
  Przed weryfikacją wywołać `steamworks_restore` (albo traktować `steam_api*.dll`
  ze stanem warstwy jako oczekiwaną zmianę); następny start ponownie wywoła `apply`.
- Stos: ok. 40 KiB (ścieżki 1 KiB), wywoływać z wątku roboczego.

## Znane ograniczenia

- Tryb `steamclient` bez ColdClientLoadera (rejestr prefiksu zamiast procesu loadera) — opis wyżej; `pid` i akceptacja
  podpisu przez Wine czekają na próbę PS5 (DiRT Rally).
- Plik `steam_interfaces.txt` dostarczony ręcznie zostaje, gdy skan nic nie znalazł,
  ale `restore` go usuwa.
- DLL 32- i 64-bitowa w **tym samym** folderze dzielą jeden `steam_settings/`; `steam_interfaces.txt`
  pochodzi z ostatnio przetworzonej (zwykle obie mają ten sam zestaw interfejsów).
- Wyszukiwanie DLL przechodzi całe drzewo gry (≤ 200 000 wpisów, głębokość ≤ 10) przy każdym `apply`;
  na USB exFAT z bardzo wieloma plikami może to trwać kilka sekund (do zmierzenia na PS5).
- Nie zapisujemy `steam_appid.txt` obok DLL (gbe czyta `steam_settings/`); gry,
  które same sprawdzają ten plik, wymagają próby na PS5.
- Mapa Steam Input: tylko presety zestawów akcji (bez warstw, „modeshift”, długich naciśnięć); żyroskop i touchpad pomijane;
  nazwy akcji spoza `[A-Za-z0-9_-]` pomijane. Plik konfiguracji w UTF-16 — brak mapy (`5113`).
- Kopie lokalne: tylko tryb biblioteki; brak listy depotów i reguł Steam Cloud (gbe bez `depots.txt`, zapisy tylko lokalnie).
