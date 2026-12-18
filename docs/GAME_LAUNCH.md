# Uruchamianie gier, powrót i kafelki per gra

[English version](en/GAME_LAUNCH.md)

Pakiet WP-F. Runtime, profile i prefiksy: [GAME_RUNTIME.md](GAME_RUNTIME.md). Rozpoznanie:
research/PROSPERO_WIN_INTEGRATION.md §3, §10. Dowody i próby PS5:
GAME_LAUNCH_VERIFICATION.md.

## 1. Moduły

| Moduł | Rola |
| --- | --- |
| `src/runtime_launch.{c,h}` | Przekazanie gry do `PPSA99995`: argv, `LaunchParameters`, kolejność metod, dziennik uruchomień, analiza powrotu (argv, `next.txt`, `session-N.log`), parser argv naszej aplikacji (`--launch steam:<appid> --exit-after-game`). Backend wstrzykiwany (wskaźniki funkcji). |
| `src/psfwd_tile.{c,h}` | Kafelek per gra w formacie PS5 Forwarder Format v1 (`forwarder.json`, `param.json`, ikona 512×512 z okładki), przydział ID, usuwanie, klient launchera 127.0.0.1:10199. |
| `src/smp_client.{c,h}` | ShadowMountPlus `http://127.0.0.1:10101`: stan rejestracji, dodanie źródła + skan, usunięcie źródła, odinstalowanie. |
| `src/game_launch.{c,h}` | (integracja, fala 3) Potok uruchomienia nad modułami fal 1–2: przygotowanie (etapy 1–8), start (9), obsługa po sesji, hak menedżera pobierania (`release`, `forget`), kafelek gry. Usługi (menedżer pobierania, katalog, backend konsoli, 127.0.0.1) wstrzykiwane przez `GameLaunchOps`. |

## 2. Sekwencja uruchomienia (z biblioteki)

Przygotowanie (`game_launch_prepare`, wątek „ui-io” mostu UI, `launch_preflight`) — każdy etap raportuje
postęp na ekran uruchamiania i kończy się stałym kodem błędu + polskim szczegółem (§2a):

1. **Runtime** — korzeń prywatny na `/data` (przyznanie Lapy), `runtime_check(QUICK)` folderu `PPSA99995`
   (wersja, `capabilities`).
2. **Pliki gry** — folder z tabeli instalacji menedżera (`download_app_state` + nośnik gotowy; nieukończona operacja
   w kolejce = „zajęta”), rekord `install.rec` w stanie `INSTALLED` i kompletny.
3. **Licencja** — katalog zalogowanego konta (`network_owns_app`) i SteamID; nieznana (wylogowany) = „brak
   połączenia”.
4. **Plik wykonywalny** — profil gry (`game_profile_load`), appinfo z opcjami uruchomienia i własnością DLC
   (`download_app_info` przez wątek sieciowy), pliki `.exe` z zapisanych manifestów, `pe_select_launch`
   (preferencja x64; nadpisanie użytkownika ma pierwszeństwo), `pe_parse`, `steamstub_detect`. Przy pliku wybranym przez
   gracza („Profil gry” → Plik uruchomieniowy) analizowany jest ten plik: jego architektura trafia do profilu (`arch`),
   a wykrycie dalej opisuje plik ze Steam (jego architektura jest czytana osobno — „Automatycznie” przywraca go w całości).
   Pliki manifestów dają też sygnały natywnej obsługi DualSense (`SDL2.dll`/`SDL3.dll`, `libScePad*.dll`,
   `Unity.InputSystem.dll`, `Rewired_Core.dll`) do domyślnego pada gry ([GAME_PROFILES.md](GAME_PROFILES.md)).
5. **SteamStub** — wariant obsługiwany: `steamstub_unwrap_file` na kopii `<exe>.ps5steam.exe` z licencją z
   etapu 3 (identyfikator nakładki innej aplikacji wymaga jej licencji); kopia aktualna (nie starsza od
   oryginału) jest używana ponownie. `game_profile_apply_detection` + zapis profilu **zawsze** (stan DRM/zgodności
   na ekranie szczegółów, także po odmowie); wynik sesji (działa/problemy) przetrwa nowe wykrycie bez blokera.
   Zapis to scalenie pod blokadą magazynu (`profiles.lock`): ponowny odczyt najnowszego rekordu i zmiana tylko pól
   uruchamiania (wykrycie, DRM, zgodność bez nadpisania gracza, kopia bez SteamStub; po sesji: ostatnio grane
   i zgodność). Nadpisania gracza i to, co obejmują, sterowanie, grafika i DirectDraw zapisane w międzyczasie
   zostają — i to one trafiają do tego uruchomienia. To samo dotyczy edytora (`game_launch_profile_edit`)
   i haków `release`/`forget`. Most UI nie startuje przygotowania ani startu gry, dopóki zapis edytora tej gry
   jest w kolejce lub trwa (niezapisane zmiany otwartego edytora są najpierw zapisywane).
   Odmowa: „niewspierane” (wariant 2.x, anti-cheat, launcher, architektura) albo oznaczenie w profilu.
6. **Steamworks** — gdy instalacja ma `steam_api(64).dll`: `steamworks_apply(emulator = <runtime>/steamworks)`
   z posiadanymi DLC, zainstalowanymi depotami, regułami Cloud i językiem; oryginał jako `.orig`.
   - DLC (fala 4): depoty appinfo z `dlc_appid` posiadanym przez konto **plus** `GameLaunchOps.owned_dlc`
     (`download_app_dlc`: `extended/listofdlc` gry zawężone do licencji konta — także DLC bez depotów, odblokowywane
     w plikach gry). Bez duplikatów, bez 0 i AppID samej gry, ≤ `STEAMWORKS_DLC_MAX` (4096). Błąd listy nie przerywa
     uruchomienia (zostają DLC z depotów); `runtime.stage 822` z liczbą dodanych.
   - Język `configs.user.ini` (fala 4): `steamworks_language_resolve(GameLaunchOps.language)` — wybór gracza z
     ustawień albo język systemu konsoli (`sceSystemServiceParamGetInt(SCE_SYSTEM_SERVICE_PARAM_ID_LANG)` →
     nazwa Steam: polski → `polish`, angielski US/GB → `english`, pt-BR → `brazilian`, es-LA → `latam`,
     koreański → `koreana`, chiński → `schinese`/`tchinese`; nieznany → `english`). Ten sam język wybiera depoty.
   - Inne posiadane aplikacje (1.1.8, poz. 23a z research/PEERS_2026-11-16.md): aplikacje Source
     SDK Base (215, 218, 243730, 243750), które konto posiada (`GameLaunchOps.owns` = 1; nieznana licencja się nie liczy), trafiają
     do `SteamworksIdentity.owned_apps` → `owned_app_ids.txt` i `depots.txt` gbe (Black Mesa pyta o 215), nigdy na listę DLC.
7. **Prefiks** — szablon `<root>/runtime/template/<wersja runtime>/` → `/data/prospero-win/prefixes/steam-<appid>`
   (`runtime_prefix_prepare`, postęp w bajtach, anulowanie przez ○).
   - Rejestr z pakietu runtime (runtime `0.2.0-ps5steam.4`, 2026-10-27): przy możliwości `media` plik
     `<runtime>/prefix-media.reg` (klasy Media Foundation/DirectShow `winegstreamer`, jak `pc5/prefix-media.reg` PC5),
     przy `dotnet` — `<runtime>/prefix-dotnet.reg` (rejestr .NET z `winemono-support`) scalane z `system.reg` prefiksu
     (`runtime_prefix_registry`). Prefiks z szablonu `.3` zachowuje swój rejestr przy odświeżeniu (`drive_c/windows`), a
     wineboot w tytule nie działa, więc bez tego kroku stare prefiksy nie znałyby nowych klas. Sekcje kluczy z fragmentu
     zastępują te same klucze w `system.reg` (bez wielkości liter), reszta zostaje bajt w bajt; sekcje `System\…`
     (urządzenia, usługi) są pomijane — `prefix-media.reg` PC5 1.8.7 ma obok 64 kluczy klas cztery klucze
     `System\ControlSet001\Enum\WINEBUS…` swojego prefiksu (sprawdzone: scalenie tego pliku daje 64 sekcje); znacznik
     `<prefiks>/.ps5steam-reg-<media|dotnet>` z SHA-256 fragmentu robi z kolejnych uruchomień no-op, nowy fragment (nowy
     runtime) scala się ponownie. Format: tekst rejestru Wine względem HKLM (jak `system.reg`; opcjonalny nagłówek
     `WINE REGISTRY Version 2`, komentarze `;`, `#arch=` przed pierwszą sekcją); plik regedit/UTF-16 → `EINVAL`.
     Limity: fragment 1 MiB, 8192 klucze, `system.reg` 32 MiB. Krok jest „best effort” — błąd nie przerywa
     uruchomienia (`runtime.stage 855` / `runtime.failed 855`). To samo dla gier Epic (po nakładce EOS).
     Od 1.2.0 (runtime `.23`, PEERS B32, Wine 1138) także `<runtime>/prefix-wgi.reg` (klasy WGI `ArcadeStick`/`FlightStick`) —
     bez możliwości (słowo możliwości jest pełne): scalany, gdy plik jest w folderze runtime’u (rodzaj 2, znacznik `wgi`);
     starszy runtime go nie ma — nic.
     Od 1.4.5 (runtime `.39`) także `<runtime>/prefix-cjk.reg` (czcionka zastępcza CJK, Noto Sans CJK SC): migracja prefiksów
     utworzonych starszym szablonem przy starcie gry — tylko gdy runtime ma ten plik, a czcionka `NotoSansCJKsc-Regular.otf`
     jest w prefiksie albo w gotowej warstwie bazowej jego wersji; `runtime_prefix_cjk_registry` dopisuje brakujące wartości
     `Fonts`/`FontSubstitutes` i łącza `SystemLink` na końcu listy (istniejące wartości i kolejność wygrywają), rodzaj 3, znacznik
     `cjk` (`runtime.stage 855` = 12 scalony, 13 już był, 14 błąd).
     Od 1.0.12 przy każdym starcie (każdy runtime, każdy dostawca): klucz `HKLM\System\…\ComputerName\ActiveComputerName`,
     który Wine czyta w `GetComputerName`, a tworzy go tylko wineboot (lotny klucz z nazwy `ComputerName`) — wineboot w tytule
     nie działa (`failed to start wineboot`). `runtime_prefix_computer_name` dopisuje go raz jako zwykły klucz z nazwą klucza
     `ComputerName` (gdy jej brak albo ma ponad 15 znaków: `PS5`). Minion Masters (Unity IL2CPP) bez niego czytał adres 0 w
     `GameAssembly.dll` (`+0x3236F6`: `GetComputerNameW` → ciąg z bufora bez sprawdzenia wyniku). `runtime.stage 866`
     0 dopisany / 1 już był / 2 brak rejestru; `runtime.failed 866` errno.
   - Przekazanie gry przez launcher (1.0.13, runtime `.15` fork 0049): gdy wolne są dwa wiersze `[debug] env`, profil dostaje
     `PW_HANDOFF=<prefiks>/.ps5steam-handoff` i `PW_HANDOFF_DIR=<folder gry>` (ścieżki uniksowe, każda do 95 bajtów); folder gry trafia
     do `<prefiks>/.ps5steam-handoff-dir`, a stary plik przekazania jest usuwany. Launcher, który uruchamia swoją grę, zapisuje tam
     `<ścieżka Windows>\n<wiersz poleceń>\n<folder roboczy>\n` i kończy się (Wine 1069–1072). `game_launch_finish` (po sesji)
     przyjmuje program z folderu gry z końcówką `.exe` jako plik startowy, wyrazy wiersza poleceń po nazwie programu jako argumenty
     i folder roboczy (wszystkie trzy jako nadpisania, widoczne w edytorze) i usuwa plik. Program musi istnieć w folderze gry
     pod poprawną ścieżką względną. Aplikacja odrzuca pliki o roli `TOOL` lub `ANTICHEAT`. Przyjęte przekazanie każdego
     sklepu zapisuje w `<prefiks>/.ps5steam-handoff-epic`, gdzie znajduje się również informacja o argumentach Epic.
     Wine 1268 kończy żądania uruchomienia znanych pomocników, takich jak `breakpad_server.exe`, zwracając dwa
     zasygnalizowane uchwyty. Gra działa dalej. Wine zapisuje `wine-ps5: helper: count=1` po utworzeniu obu uchwytów
     (0 przy błędzie). Kod 869 sygnalizuje zapis, odrzucenie lub naprawę profilu (§7).
   - Zastępnik Steam2 (1.1.6, tylko gry Steam, 32-bitowe): bez własnego `steam.dll` gry (folder pliku startowego, katalog
     roboczy) nasz `steam.dll` trafia do `<prefiks>/drive_c/windows/syswow64/` — zapis tylko gdy brak lub inny, cudzy plik nigdy
     nadpisany ([STEAM2.md](STEAM2.md)); `runtime.stage 888` 1 zapisany / 2 już był / 3 gra ma własny / 4 cudzy zostawiony;
     `runtime.failed 888` errno. Grafika spakowanego pliku startowego z DLL obok (każdy dostawca): `runtime.stage 889`
     ([GAME_PROFILES.md](GAME_PROFILES.md) 2d).
   - Fakty o systemie i przepisy w prefiksie (1.1.8, noc 2026-11-16, poz. 21, 22, 24 z
     research/PEERS_2026-11-16.md); każdy krok „best effort”, przy każdym starcie, zapis tylko gdy
     coś się zmienia (`runtime_prefix_reg_set`: wartość już obecna jest zastępowana w miejscu — Wine sortuje wartości klucza
     przy zapisie gałęzi, więc nic się nie przesuwa; brakująca idzie zaraz za nagłówkiem klucza; brakujący klucz na koniec):
     - każdy dostawca: `HKLM\Hardware\Description\System\CentralProcessor\0…n-1` w `system.reg` (lotne klucze, które pisze tylko
       wineboot — a ten w tytule nie działa): `ProcessorNameString` (napis CPUID, bez niego „AMD Zen 2 8-Core Processor”),
       `Identifier` „AMD64 Family 23 Model 71 Stepping 0” (z CPUID), `~MHz` 3500, `VendorIdentifier` „AuthenticAMD”, a w kluczu
       `System` `Identifier` „AT compatible”; n = liczba procesorów z `sysconf` (1–64, więcej → 64, bez niej 8). Wartości jak `pc5_prefix_hardware` PC5 (Pro Evolution Soccer 2013 — test systemu,
       Unity — presety wg CPU). `runtime.stage 891` 0 zapisane / 1 już były; `runtime.failed 891` errno (bez gałęzi Wine: nic);
     - gry Steam: `SteamGameId` i `SteamAppId` (= appid) jako wartości `HKCU\Environment` w `user.reg` — Wine dokłada je do
       środowiska gry przy starcie (`add_registry_environment`), a `[debug] env` tytułu takich nazw nie przyjmuje. Czyta je hak
       `amd_ags` naszego Wine 0042 (3321460) i — jak w Protonie — inne łatki szukające gry po `SteamGameId`. `runtime.stage 892`
       0 / 1; `runtime.failed 892` errno; inni dostawcy — nigdy;
     - UDK (Unreal Development Kit; pomysł z `AcceptUe3Eula` Playdena): plik startowy w `Binaries/Win32` lub `Binaries/Win64`, obok
       `Binaries/UnSetup.exe` i `Binaries/InstallInfo.xml` z jednym `<InstallGuidString>` → `EULAAccepted` = 1 w
       `Software\[Wow6432Node\]Microsoft\Windows\CurrentVersion\Uninstall\UDK-<guid>` (bez tego gra uruchamia `UnSetup.exe /EULA`,
       którego konsola nie uruchomi). `runtime.stage 893` 0 / 1 / 2 (`InstallInfo.xml` bez jednego GUID); `runtime.failed 893` errno;
     - przepisy gier ([GAME_PROFILES.md](GAME_PROFILES.md) 2f): wersja Windows programu (`HKCU\Software\Wine\AppDefaults\<program>`
       `Version`), klucze instalatora (PES6) i plik obok pliku startowego, gdy gra go nie ma (GTA IV `commandline.txt`).
       `runtime.stage 894` = bity `RECIPE_*` (bez nazw); `runtime.failed 894` errno.
   - Skrypt instalacyjny Steama (`installscript*.vdf` w głównym folderze gry, `install_script.c`, od 1.0.13): sekcja `Registry`
     (tylko `HKEY_LOCAL_MACHINE\Software`, wartości `string` i `dword`, `%INSTALLDIR%`) trafia do obu widoków rejestru
     (`Software\…` i `Software\Wow6432Node\…`) przez `runtime_prefix_registry` (znacznik `installscript`). Od 1.1.8 (poz. 23c
     z research/PEERS_2026-11-16.md, pomysł z `install_script.cpp` Playdena): podklucze językowe
     (`"string" { "english" { "Language" "English" } "polish" { … } }`, Far Cry 3) — tylko podklucz języka gry
     (`install_script_apply_language`, nazwa Steam API), bez niego `english`, wartość językowa zastępuje zwykłą o tej samej nazwie;
     zduplikowane klucze i wartości (także `string` i `dword` o jednej nazwie) dają jedną wartość: z późniejszego skryptu, w
     skrypcie językową przed zwykłą, potem późniejszą w tekście; skrypty czytane w kolejności nazw plików (bajtowo, najwyżej 4).
     Język to język gry tego uruchomienia (`GameLaunchReport.language`, wszyscy dostawcy).
     Zmiana języka zmienia fragment, który scala się ponownie. `runtime.stage 868` liczba wartości / `runtime.failed 868` errno.
8. **Profil** — `runtime_presets_install`, `game_profile` → `RuntimeLaunchSpec` (tabela niżej), kontrola
   generatora (`runtime_profile_render`), `runtime_profile_install` (SHA-256 do dziennika). Klucze zależne od
   możliwości runtime powstają tylko, gdy manifest zainstalowanego runtime je deklaruje (strojenie pada
   `stick_deadzone`, `trigger_deadzone` 0–50 i `rumble` 0–100 tylko z `deadzone` — runtime `0.2.0-ps5steam.4`;
   wartości domyślne 0/0/100 nie są pisane, [GAME_PAD.md](GAME_PAD.md) §6).
   - 1.1.8 (noc 2026-11-16): NW.js dostaje `[debug] env PW_CHROMIUM_MEMORY=1` tylko przy możliwości `chromium_memory`
     (runtime `.21`: czyszczenie zwolnionych stron obok chronionych i `STATUS_COMMITMENT_LIMIT` w Wine, dla innych gier wyłączone);
     `LC_ALL=<ll_CC>.UTF-8` (lokalizacja Windows gry) tylko przy możliwości `game_locale` — z „Języka gry” wybranego dla gry, inaczej
     z języka aplikacji (`i18n_posix_locale`: `pl` → `pl_PL.UTF-8`, `en` → `en_US.UTF-8`, kod społeczności — jego region albo
     zwykła lokalizacja języka, nieznany → `en_US.UTF-8`); ostatni wiersz env, gdy jest wolny (przy HZD jeden zostaje dla
     `VKD3D_DISABLE_EXTENSIONS`), własny wiersz `LC_ALL` profilu wygrywa, a bez `game_locale` jest pomijany (starszy parser
     odrzuca profil). `runtime.stage 895` 1 zapisany / 2 runtime bez `game_locale` / 3 brak wolnego wiersza / 4 wiersz profilu.
     Budżet pamięci DXVK z przepisu (2–6 GiB, inaczej 4096 MiB) i linie `dxvk.conf` przepisu w pliku
     `<prefiks>/drive_c/.ps5pcgl-dxvk.conf` (`DXVK_CONFIG_FILE=C:/.ps5pcgl-dxvk.conf`; wartość wiersza env nie może zawierać `;`
     z `DXVK_CONFIG`), na końcu własny `dxvk.conf` gry z jej katalogu roboczego. Program Watcom (32-bit) → `[runtime] cpu =
     translator`, chyba że gracz wybrał procesor ([GAME_PROFILES.md](GAME_PROFILES.md) 2e).
   - Gry Epic: wiersz z kodem wymiany powstaje z argumentów profilu — od 1.1.8 razem ze słowami, które dodaje `build_spec`
     (NW.js, Unity `-force-d3d11`, Godot, BlackBox `-dx11`, przepisy); wcześniej ginęły przy starcie. Słowa, które ma już
     wiersz manifestu Epic (`launch_args`), nie są dodawane drugi raz (także wybór API: `-dx11`/`-dx12`). Start Epic czyta też nagłówki
     pliku startowego i reguły silników (świeży `Work`), więc reguły z obrazu PE (Watcom, rok OpenGL) działają jak przy przygotowaniu.
   - Direct3D 12: wykryte D3D12 (import `d3d12.dll`, dostarczony Agility SDK `D3D12Core.dll`, nazwa `d3d12.dll` w exe)
     przy możliwości `vkd3d` → ścieżka D3D12 (`dll_overrides = d3d8,d3d9,d3d10core,d3d11,dxgi=n;d3d12,d3d12core=n,b`,
     `graphics = dxvk`: VKD3D-Proton z prefiksu nad `dxgi` DXVK, jak PC5 i PR upstream #711). Bez `vkd3d`: gra, która
     importuje też starsze Direct3D (albo ma tylko miękki sygnał), dostaje DXVK (`graphics_fallback`,
     `runtime.stage 857`); gra z samym importem `d3d12` i jawny wybór gracza „D3D12” → „Gra wymaga Direct3D 12,
     a ten runtime nie ma VKD3D.”.

Między 8 a 9 most UI uruchamia Steam Cloud przed grą (`download_cloud_sync(BEFORE_LAUNCH)`, konflikt = decyzja
gracza). Start (`game_launch_start`, `launch_start`): `runtime_profiles_sync` (gra pierwsza, potem zainstalowane gry,
które mają już `.profile`; pełna lista obcych wpisów = „Biblioteka pełna”), potem
`runtime_launch_start(backend, request, result)`:

1. Sesja = UUID v4 (entropia `KERN_ARND`; bez niej — deterministyczny identyfikator, to nie sekret).
2. argv (≤ 8 słów, ≤ 512 B): `profile=steam-<appid>`, `session=<uuid>`, oraz `return=PPSA99587`
   (biblioteka i kafelek z runtime’em w aplikacji). Starszy, osobny tytuł używał dla kafelka `exit=1`. Nieznane słowa są ignorowane przez niezałataną wersję runtime (sprawdzone parserem v0.2.0 w testach).
3. Dziennik `<root>/launch/<sesja>.json` w stanie `launching` **przed** wywołaniem (system zamknie naszą aplikację).
   Najstarsze wpisy ponad 16 są usuwane.
4. Metody po kolei (pierwsza zaakceptowana wygrywa; wynik każdej zapisany w `codes[3]`):
   1. `sceLncUtilInitialize` (0 lub `0x80940018` = gotowe) → `sceLncUtilLaunchApp(title, argv, {32, user, 0, 0, check_flag=0})`;
   2. `sceSystemServiceLaunchApp(…, check_flag=1)` (SkipLaunchCheck po przyznaniu `/data`, wzorzec Playden);
   3. launcher psfwd 10199 (start przez elfldr, jeśli milczy).
   Akceptacja: górny bit kodu wyzerowany albo `0x80940010` („w kolejce”: system zamknie wywołującego i uruchomi cel);
   dla psfwd: etap 0, albo etap 3 z oboma kodami `0x80940010`. Bez użytkownika na pierwszym planie pomijane są 1 i 2.
5. Dziennik → `launched` (metoda, kody) albo `failed` + `start-failed`. Aplikacja czeka do 20 s na zamknięcie
   (`RUNTIME_LAUNCH_CLOSE_WAIT_MS`); jeśli nadal działa — komunikat „Runtime nie wystartował” (UI, WP-J).

`LaunchParameters` = `{u32 size=32, u32 user, u32 options=0, u64 crash_report=0 @16, u32 check_flag @24}` — przypięte
`_Static_assert`. Natywny backend rozwiązuje funkcje dynamicznie (`sceSysmoduleLoadModuleInternal(0x80000010)`,
`sceSysmoduleGetModuleHandleInternal`, `sceKernelDlsym`), bo importy statyczne są w tej ścieżce puste (Playden).

### 2a. Kody i teksty błędów potoku (`GAME_LAUNCH_E_*` → `UI_LAUNCH_E_*`)

| Kod | Etap | Tekst (ekran) | Przykład szczegółu |
| --- | --- | --- | --- |
| `UNAVAILABLE` | 9 | „Uruchamianie gier nie jest jeszcze dostępne w tej wersji.” | build bez backendu konsoli (payload) |
| `RUNTIME_MISSING` / `RUNTIME_DAMAGED` | 1, 6, 7 | „Brak środowiska Prospero Win…” / „Pliki środowiska gier są niekompletne…” | „Brakuje plików środowiska gier.”, „Brak szablonu środowiska Windows dla tej wersji runtime.” |
| `NO_DATA` | 1 | „Brak dostępu do /data…” | — |
| `NOT_INSTALLED` / `BUSY` | 2, 4 | „Gra nie jest zainstalowana…” / „Gra ma nieukończoną operację w kolejce pobierania.” | „Nośnik z grą jest niedostępny.”, „Pliki gry są niekompletne. Użyj opcji Sprawdź pliki.” |
| `LICENSE` / `OFFLINE` | 3, 4, 5 | „To konto nie ma licencji na tę grę.” / „Brak połączenia ze Steam…” | „Zaloguj się do Steam, aby potwierdzić licencję.” |
| `EXECUTABLE` | 4, 5 | „Nie znaleziono pliku wykonywalnego Windows tej gry.” | „Plik wykonywalny gry nie istnieje.” |
| `UNSUPPORTED` / `DRM` | 5, 8 | „Ta gra nie jest wspierana.” / „Zabezpieczenie DRM tej gry nie jest obsługiwane.” | „niewspierane: anti-cheat”, „niewspierane: SteamStub 2.1 (x86): …”, „Gra wymaga Direct3D 12, a ten runtime nie ma VKD3D.” |
| `STEAMWORKS` | 6 | „Nie udało się przygotować warstwy Steamworks.” | `steamworks_message` |
| `PREFIX` / `SPACE` | 7 | „Nie udało się przygotować środowiska Windows…” / „Za mało miejsca na /data…” | „Szablon środowiska Windows jest uszkodzony.” |
| `PROFILE` / `LIBRARY_FULL` | 4, 8, 9 | „Profil gry jest niepoprawny…” / „Biblioteka Prospero Win jest pełna…” | „Ustawienia gry wymagają nowszej wersji runtime.” |
| `REFUSED` / `CANCELLED` / `FAILED` | 9 / dowolny / dowolny | „System nie uruchomił…” / „Uruchamianie anulowano.” / „Nie udało się uruchomić gry.” | errno w raporcie |

**Mapowanie `game_profile` → `RuntimeLaunchSpec`:** ścieżki względne instalacji (kopia bez SteamStub, jeśli jest)
na `Z:\…`; grafika `auto/dxvk/opengl/gdi` 1:1, `d3d12` tylko z `vkd3d` (inaczej odmowa) — wykryta albo wybrana
w edytorze (wiersz „Grafika”, `GAME_OVERRIDE_GRAPHICS`); `ddraw = WINE` (wiersz „DirectDraw”: Wbudowany Wine) →
`ddraw_builtin` → `dll_overrides … ;ddraw=b` (każdą inną wzmiankę o `ddraw` generator usuwa, limit 256 znaków);
sterowanie bez wyboru gracza — domyślny preset z wykrycia (stare gry DirectDraw/D3D8 bez XInput → klawiatura
`arrows`, [GAME_PROFILES.md](GAME_PROFILES.md) §2), a domyślny pad to DualSense tylko dla gry z natywną obsługą DualSense
na runtime z możliwością `dualsense` (inaczej pad Xbox); tryby `XINPUT`/`MIXED` →
`xinput`, `KEYBOARD_MOUSE` → `keyboard`, `DUALSENSE` → `dualsense` z możliwością `dualsense` (bez niej XInput,
`input_fallback`); preset `xinput`/`arrows` → `ps5steam-xinput`/`ps5steam-arrows`, `wasd-mouse` → `ps5steam-wasd`
(z `stick_keys`) albo `ps5steam-mouse`; w trybie klawiatury każdy przycisk jawnie (`none` dla wolnych), w mieszanym
tylko przypisane; kierunki gałek tylko z `stick_keys`; martwa strefa nie jest emitowana (runtime jej nie ma).

**„Profil gry” → `.profile`** (klucze przypiętego parsera v0.2.0, bez możliwości runtime; kontrakt z parserem v0.2.0
i parserem forka: `tests/test_runtime_prospero.py`, `tests/test_game_launch.py`):

| Profil gry | `.profile` |
| --- | --- |
| Plik uruchomieniowy (wybór gracza) | `executable = Z:\…\<plik>` (kopia bez SteamStub tego pliku, jeśli powstała), `architecture` z jego nagłówka PE |
| Parametry (≤ 511 B, parzysta liczba `"`) | `arguments = …` (pominięte, gdy puste) |
| Katalog roboczy | wybór gracza → `working_directory = Z:\…\<folder>`; automatycznie → folder opcji Steam dla pliku ze Steam, folder pliku dla innego pliku |
| Rozdzielczość pulpitu / Skalowanie / Widok / Licznik FPS | `[display] desktop = WxH` (automatycznie 1920x1080), `scaling = fit\|integer\|stretch`, `view = desktop` (tylko gdy wybrany), `show_fps = true\|false` |
| Procesor gier 32-bitowych | `[runtime] cpu = native\|translator` — tylko `architecture = pe32` (dla pe64 pominięte) |
| Planowanie wątków / Wspólne wejście / Szybki zegar | `[runtime] thread_scheduling = true`, `shared_input = true`, `fast_clock = true` (tylko włączone) |
| Zmienne środowiska (≤ 5) | `[debug] env = NAZWA=WARTOŚĆ` — reguły `src/prospero_env.h`; generator odrzuca resztę (`RUNTIME_E_ENV`) |

Listę plików `.exe` i folderów do wyboru daje `game_launch_list_files` (wątek „ui-io”, pod blokadą potoku): manifesty
instalacji (bez dowiązań), `pe_classify_path` (rola), nagłówek PE każdego pokazanego pliku (architektura); najwyżej 31
plików (gra, launcher, inne, narzędzia na końcu; płycej i większe najpierw) i 31 folderów (folder gry, foldery plików
`.exe`, potem pozostałe od najpłytszych); `*_total` = ile znaleziono. Gra niezainstalowana (albo z nieukończoną operacją
w kolejce) → 1 („brak plików do wyboru”).

## 3. Powrót i wynik sesji — `runtime_launch_recover`

- Załatany runtime (`RUNTIME_CAP_RETURN`, łatka 1 naszego forka — WP-K) uruchamia nas z `from=prospero-win session=<uuid>
  exit=<kod|unknown>` → `runtime_launch_parse_return`. Niezałatany: gra wraca do launchera prospero-win, użytkownik wraca
  przez Home; przy starcie bierzemy ostatni wpis dziennika w stanie `launching/launched`.
- Log: `next.txt` → przeszukanie `session-(next-1) … ` wstecz (8 wpisów); pierwszy wiersz
  `PW_REPORT/1 … profile=steam-<appid> … time=<epoch>` musi pasować do gry i czasu (od startu −5 s do +15 min).
  Czytany najpierw sam nagłówek, cały plik dopiero po dopasowaniu (≤ 4 MiB z budżetu; większy → wynik „nieznany”).
- Klasyfikacja (rekordy prospero-win v0.2.0):

| Wynik | Warunek |
| --- | --- |
| `crash` | `PW_WINE64 fault signal=` (nie `fault_top`, to statystyka stron) |
| `start-failed` | `session_end reason=start-failed` albo `done status≠0` bez obrazu |
| `close-timeout` | `session_end reason=close-timeout` (gra nie zamknęła się w 5 s) |
| `clean` | `exit` / `reason=wine-exit` i gra pokazała obraz (`loading done by=…` ≠ `no-memory` albo `alive …` z `shown>0`, `vk_shown>0` lub `vk_flips>0` — gry Vulkan: DXVK/VKD3D/Zink na RADV pomijają `shown`; od 1.1.1) |
| `no-frame` | zakończenie bez żadnej klatki |
| `unknown` | log urwany (zamknięcie z menu PS, awaria tytułu) — wtedy kod `exit=` z argv rozstrzyga (0 → `clean`, inny → `crash`) |
| `no-log` | brak pasującego logu |

- Dziennik → `ended` z wynikiem i czasem; potem `game_launch_finish`: „ostatnio grane” = start sesji, zgodność
  (gdy gracz jej nie ustawił i gra nie jest „niewspierana”): `clean` → „Działa”, `crash`/`no-frame`/`start-failed` →
  „Problemy” z notatką „ostatnia sesja: …”, `close-timeout` → „Problemy” tylko z „Nieznany”. Most UI uruchamia
  Cloud po grze (WP-G) po zalogowaniu. Od 1.1.1 ekran wyniku po powrocie otwiera się nad szczegółami gry, więc „Zamknij”
  wraca do gry (ustawienia, ponowne „Graj”), a nie do biblioteki.
- Po wyjściu z gry uruchomionej z kafelka aplikacja pozostaje otwarta. Od razu przetwarza wynik sesji, czas gry i synchronizację Cloud.
- Od nocy 2026-11-15 (P1): `game_launch_finish` zapisuje też **przyczynę** sesji z tego samego logu (brakująca DLL / MFC →
  Visual C++, zła architektura, instalator, OpenGL, moduł + przesunięcie awarii) w `<private>/launch/<stem>.last`; szczegóły
  gry pokazują „Ostatnia sesja: …” — [SESSION_REASON.md](SESSION_REASON.md).
- Etap 7 po `runtime_prefix_prepare` dokańcza czekający „Resetuj Windows…” (`prefix_reset_finish`) —
  [WINDOWS_RESET.md](WINDOWS_RESET.md).

### Ponowny start po dostosowaniu ustawień (1.4.5)

Po awarii, wyjściu bez klatki, błędzie startu lub przekroczeniu czasu zamykania ekran wyniku prosi o ponowny start, jeśli
aplikacja zapisała zmianę ustawień uruchamiania dla tej gry. Pod komunikatem są stałe etykiety zapisanych zmian.
„Uruchom ponownie” rozpoczyna zwykłą procedurę uruchamiania tej samej gry, w tym sprawdzenie logowania i sesji Epic.
Przycisk jest nieaktywny, dopóki wysyłanie zapisów do chmury czeka lub trwa. „Zamknij” i ○ wracają do szczegółów gry.
Po poprawnym zakończeniu ekran wyjaśnia, że launcher zamknął się przed otwarciem gry, jeśli Wine potwierdziło przekazanie,
aplikacja zapisała zmianę, a log nie wskazuje zakończenia wczytywania ani wyświetlenia klatki lub sesja trwała krócej niż
180 sekund. Przy braku logu lub nieznanym wyniku zapisanie innego pliku startowego daje ogólny komunikat o ponownym starcie.

Jeśli aplikacja wykryła również problem z pamięcią, na tym samym ekranie pojawia się istniejące pytanie o zgodę.
Podczas zapisywania odpowiedzi przycisk ponownego startu czeka. Po zapisaniu można ponowić próbę z nowym profilem.
Reguły zapisu opisuje [Profil gry](GAME_PROFILES.md).

## 4. argv naszej aplikacji

`runtime_launch_parse_app_args`: `--launch steam:<appid>` (lub `--launch=steam:<appid>`) i opcjonalnie `--exit-after-game`;
appid 1–4294967295 bez zer wiodących; inne słowa ignorowane; błędne `--launch` → `-1` (`main.c`: `runtime.failed 850`,
zwykły start). Ścieżka kafelka (zintegrowana): `main.c` → `ui_bridge_net_set_launch` → po zalogowaniu i wczytaniu
katalogu oraz tabeli instalacji (najdłużej 60 s) ten sam ekran postępu → Cloud przed grą →
`runtime_launch_start(origin=TILE)`. Flaga `--exit-after-game` oznacza w dzienniku start z kafelka. Runtime w aplikacji
otrzymuje `return=PPSA99587` i po zakończeniu gry wraca do PS5 PC Game Launcher.

## 5. Kafelek per gra (psfwd)

- Folder `/data/homebrew/PPSA992xx–998xx/`: `eboot.bin` + `sce_module/libc.prx` **bajt w bajt** z szablonu psfwd (SHA-256
  przypięte, kopiowane z `<app0>/psfwd/`, tryb 0777), `forwarder.json`
  `{"format":"ps5-forwarder/1","target":"PPSA99587","args":["--launch","steam:<appid>","--exit-after-game"],"creator":"PS5Steam"}`,
  `sce_sys/param.json` (identyczny z `psfwd_param_json`, `contentId UP9000-<ID>_00-PS5FORWARDER0000`), `sce_sys/icon0.png`,
  oraz nasz plik ewidencyjny `ps5steam-tile.json` (`{"format":"ps5steam-tile/1","appid":…,"title_id":…}`; czytniki go ignorują).
- Budowa obok (`.staging-<ID>`) i `rename`; aktualizacja tego samego appid zastępuje folder (`.old-<ID>`), a bez nowej okładki
  zachowuje dotychczasową ikonę (SPEC §4).
- ID: najniższe wolne w 99200–99899, z pominięciem zarezerwowanych (SPEC §5 + rejestr celów + PPSA99587/PPSA99995) i
  istniejących folderów; przy instalacji dodatkowo pytamy ShadowMountPlus, czy ID nie należy do innej aplikacji.
- Ikona: PNG 512×512 RGB (deflate „stored”, poprawne CRC/Adler), okładka skalowana dwuliniowo z zachowaniem proporcji na tle
  `#172638`; bez okładki — zastępczy grzbiet.
- Rejestracja SMP po zapisie folderu; niepowodzenie rejestracji nie usuwa kafelka (SMP skanuje co 15 s), stan w raporcie.
- Usunięcie: tylko folder z naszym `ps5steam-tile.json` (appid i ID muszą się zgadzać) → najpierw folder (inaczej skaner doda go
  ponownie), potem `manual/remove` i `games/uninstall`.
- „Usuń kafelek”, trwała rezygnacja użytkownika (`tiles-optout.lst`) i wykrywanie stanu kafelka (`psfwd_tile_status`):
  `docs/GAME_TILES.md` (2026-10-28). Automatyczne tworzenie (`PsfwdTileSpec.user_request = 0`) nie odtwarza kafelka,
  który użytkownik usunął (`ECANCELED`).

### Launcher 10199 (`psfwd_launcher_launch`)
Żądanie 0x1020 B LE (`PFWL`, wersja 1, cel 16 B, argc ≤ 64, bajty ≤ 4096), odpowiedź 0x18 B (etap, dwa kody, użytkownik).
Brak odpowiedzi na porcie → `launcher.elf` przez elfldr (wysłanie, zamknięcie strony wysyłającej, odczyt do zamknięcia) i do 3 s
oczekiwania. Etap 3 z dwoma `0x80940010` = w kolejce (sukces).

### Akcja „Utwórz kafelek” (integracja)
Szczegóły gry → `UI_INTENT_TILE` → wątek „ui-io” → `game_launch_tile`: wymaga korzenia `/data` (inaczej `EACCES`,
komunikat „Kafelki wymagają dostępu do /data.”), okładka z gniazda UI (180×270) albo grzbiet zastępczy, szablon
`<app0>/psfwd`, `psfwd_tile_install` + rejestracja SMP. Wynik: 0 zarejestrowany („Utworzono kafelek…”), 1 utworzony,
rejestracja w toku/niepewna („Kafelek pojawi się po odświeżeniu ShadowMountPlus.”), -1 błąd. Opcja „Kafelek gry po
instalacji” robi to samo dla instalacji zakończonych w trakcie działania aplikacji.

### Porządek `profiles.lst` przy starcie aplikacji (fala 4)

`game_launch_profiles_cleanup(ops, &dropped)` — raz po starcie, na wątku „ui-io” (`launch_cleanup` mostu), gdy tabela
instalacji menedżera jest gotowa: usuwa nasze linie `steam-<appid>.profile`, których `.profile` nie ma albo gry nie ma
w tabeli instalacji (`ops->installed`). Obce linie zostają na miejscu, pliki `.profile` nie są kasowane, a gdy nic
nie jest nieaktualne — plik nie jest przepisywany. Bez przyznania `/data` nic nie robi; runtime, którego nie da się
sprawdzić, też zostawia listę bez zmian (nieznany limit 32/128). Gra na odłączonym USB też
wypada z listy; jej następne uruchomienie dopisuje ją z powrotem jako pierwszą. Tabela pełna (≥ 128 gier) nigdy nie
usuwa linii z powodu nieobecności. Przy okazji ten sam przebieg sprawdza runtime (`runtime_check QUICK`) — UI zna
jego stan i możliwości od startu. `runtime.stage 843` (liczba usuniętych linii).

### Hak menedżera pobierania (`DownloadConfig.prepare_game` / `forget_account`)
`game_launch_release` (przed „Sprawdź pliki”, aktualizacją, przeniesieniem, deinstalacją): `steamworks_restore`
(oryginalne DLL), usunięcie kopii `*.ps5steam.exe` z profilu (DRM wraca do „SteamStub”); deinstalacja dodatkowo
usuwa kafelek (folder + SMP), `steam-<appid>.profile` i jego linię w `profiles.lst` (obce linie zostają, prefiks z
zapisami zostaje). Błąd sprzątania nigdy nie blokuje naprawy (zwraca 0, `runtime.failed 841`).
`game_launch_forget` (po wylogowaniu lub zmianie konta, raz na folder zainstalowanej gry): `steamworks_forget`
(`configs.user.ini` ze SteamID, bilet) i kopia bez SteamStub (związana z licencją konta).

## 6. ShadowMountPlus (`smp_client`)

Semantyka jak Playden `title_registry.cpp`: `POST /api/v1/games {}` → stan tytułu: `ABSENT`, `PENDING` (zgłoszony, czeka na
skan), `READY` (`installed && source_available && source_type=folder`), `COLLISION` (inna ścieżka, niezarządzany, dwa wiersze),
`UNAVAILABLE` (niepełna lista nigdy nie oznacza braku). Wiersz-„nagrobek” po usunięciu jest traktowany jak brak.
`register`: READY/PENDING → nic nie wysyłamy; ABSENT → `manual/add {"path":"/data/homebrew/<ID>"}` + `scan {}`; brak odpowiedzi
po `add` → „niepewne” (`ETIMEDOUT`, odtąd tylko pytamy); nieudany `scan` → `SCAN_DEFERRED` (sukces). Dozwolone tylko
`PPSA99995` i zakres kafelków (bez `PPSA99587`). HTTP/1.1, `Connection: close`, `Content-Length`/chunked/do zamknięcia,
odpowiedź ≤ 1 MiB, limit czasu 5 s; tylko wątek roboczy.

## 7. Diagnostyka

| Zdarzenie | `result` | `error` |
| --- | --- | --- |
| `runtime.stage` | 500 uruchamianie (error = 0 biblioteka / 1 kafelek); 501/502/503 zaakceptowane przez LncUtil/SystemService/psfwd; 510 rozwiązane funkcje (bity 1 Lnc, 2 SystemService) | 1 = w kolejce |
| `runtime.failed` | 500 wszystkie metody odrzucone; 501 dziennik niezapisany (start przerwany); 502 dziennik po starcie; 503 `psfwd/launcher.elf` z inną sumą SHA-256 niż przypięta (nie jest wysyłany do elfldr) | ostatni kod SCE / errno (`EBADMSG`) |
| `runtime.stage` | 600+wynik (600 nieznany … 606 brak logu) | wyświetlone klatki (≤ 10⁶) |
| `runtime.failed` | 602 zapis dziennika po powrocie | errno |
| `runtime.stage` / `runtime.failed` | 700 SMP (error = etap `SMP_STAGE_*`), 701 `manual/add` nieudany | etap |
| `runtime.stage` | 710 kafelek zapisany (error 1 = zastąpiony), 711 kafelek usunięty (error = etap SMP) | — |
| `runtime.failed` | 710 szablon/argumenty, 711 brak wolnego ID, 712 zapis folderu, 713 usunięcie (po przeniesieniu folderu do `.removing-<ID>` rejestracja SMP jest i tak usuwana) | errno |
| `runtime.stage` | 801–809 początek etapu potoku (1 runtime … 8 profil, 9 start) | 0 |
| `runtime.failed` | 801–809 etap potoku zakończony błędem | `GAME_LAUNCH_E_*` |
| `runtime.stage` | 820 gra przygotowana (`GAME_DRM_*`), 821 przekazana do runtime (pochodzenie), 822 lista DLC bez depotów (dodane), 830 profil po sesji (wynik), 840 hak `release` (operacja), 842 hak `forget`, 843 porządek `profiles.lst` (usunięte linie), 845 kafelek (etap SMP), 864 biblioteki PhysX z instalatora gry (zapisane; [PHYSX.md](PHYSX.md)) | jak opisano |
| `runtime.failed` | 841 sprzątanie w haku `release`/`forget` (status Steamworks / errno), 843 zapis `profiles.lst` przy porządkach (errno), 850 błędny `--launch` w argumentach aplikacji | kod |
| `runtime.stage` | 855 rejestr z pakietu runtime (error = rodzaj × 4 + stan: rodzaj 0 `media`, 1 `dotnet`, 2 `wgi`, 3 `cjk` (1.4.5); stan 0 scalony, 1 już był, 2 błąd), 856 strojenie pada zapisane w `.profile` (1), 857 D3D12 bez VKD3D → DXVK (1) | jak opisano |
| `runtime.failed` | 855 scalanie rejestru nieudane (np. `ENOENT` brak pliku w pakiecie, `EINVAL` format) | errno |
| `runtime.stage` / `runtime.failed` | 869 przekazanie startu z launchera gry | stage 1 profil zapisany, 2 odrzucona rola pliku, 3 zapisana naprawa. Failed 0 odczyt lub walidacja, 2 zapis profilu, 3 zapis znacznika, 4 zapis naprawy |
| `runtime.stage` / `runtime.failed` | 880 przyczyna ostatniej sesji ([SESSION_REASON.md](SESSION_REASON.md)): stage = kod `SESSION_REASON_*`, dla brakującego MFC drugie zdarzenie 1000000 + rok Visual C++; failed = errno zapisu `.last` | jak opisano |
| `runtime.stage` / `runtime.failed` | 881 „Resetuj Windows…” ([WINDOWS_RESET.md](WINDOWS_RESET.md)): 1 rozpoczęty, 2 dokończony, 3 dokończony (reszta starego drzewa czeka), 4 nie było czego resetować; failed = errno | jak opisano |
| `runtime.stage` / `runtime.failed` | 890 reguła silnika ([GAME_PROFILES.md](GAME_PROFILES.md) 2e): 1 NW.js, 2 FNA bez FNA3D, 3 MonoGame DesktopGL, 4 SIL, 5 XNA, 10 Watcom, 11 program tylko z OpenGL; 891 klucze procesora; 892 `SteamGameId`/`SteamAppId`; 893 UDK `EULAAccepted`; 894 przepis gry (bity `RECIPE_*`: 1 grafika, 2 pamięć, 4 `dxvk.conf`, 8 argumenty, 16 wersja Windows, 32 plik, 64 klucze instalatora, 128 WineD3D, 256 widok, 512 wiersz env (1.4.3) — nigdy nazwa); 895 `LC_ALL` (1–4) | jak opisano; failed = errno |
| `runtime.stage` / `runtime.failed` | od 1.2.0 ([GAME_PROFILES.md](GAME_PROFILES.md) 2e–2h): 896 `WINE_D3D_CONFIG` (1 vulkan, 2 no3d, +10 z `VideoMemorySize`, 3 runtime bez `wine_d3d_config`, 4 brak wolnego wiersza, 5 profil sam nazywa zmienną); 897 przełączniki `.23` (bity: 1 `PW_SMALL_SECTIONS`, 2 `PW_SAFE_SUSPEND`, 4 `PW_CHILDREN`, 8 opcja bez `child_processes`, 16 brak wiersza dla `PW_CHILDREN`, 32 słowa jednego procesu pominięte, 64 przełącznik pominięty); 898 pośrednik `libcef.dll` (kod `CEF_PROXY_*` +10 wyłączony +100 Chromium 138+); 899 pakiety MSI ([MSI_PACKAGE.md](MSI_PACKAGE.md)); 900 tabela poprawek gier (bity `GAME_FIXES_*`); 901 „DXVK” 3.1.1 (1–6, +10) | jak opisano; failed = errno |
| `runtime.stage` / `runtime.failed` | 906 (1.4.5) poprawka pamięci po awarii ([GAME_PROFILES.md](GAME_PROFILES.md) „Poprawka pamięci po awarii”): 1 pytanie na ekranie wyniku, 2 odpowiedź już jest, 3 runtime bez Wine 1266, 4 zmienna nazwana, 5 runtime nieczytelny, 6 odmowa w logu poza oknem 180 s, 10 Tak zapisane, 11 Nie zapisane | failed = errno (ENOSPC: brak wolnego wiersza env) |
| `runtime.stage` / `runtime.failed` | od 1.4.5 (§9): 885 = 7 warstwa bazowa gotowa po czekaniu na zadanie w tle; 407 zadanie w tle (1 start, 2 zainstalowana, 3 już gotowa, 4 pominięte, 5 przerwane; failed = errno), 408 jego czas w ms, 409 czas czekania startu gry w ms; 920 typy systemów plików przy sprawdzeniu DXVK 3 (10 × klasa `/data` + klasa gry); 921 wykaz plików startowych (1 z zachowanego, 2 zbudowany i zachowany, 3 zbudowany bez zachowania, 4 zbudowany, zapis nieudany; failed = errno odczytu), 922 jego czas w ms | jak opisano |

## 8. Teksty UI (po polsku, dla WP-J)

| Sytuacja | Tekst |
| --- | --- |
| Brak runtime | „Brak środowiska Prospero Win (PPSA99995). Zainstaluj pakiet runtime.” |
| Runtime uszkodzony | „Pliki środowiska gier są niekompletne lub uszkodzone. Zainstaluj je ponownie.” |
| Brak `/data` | „Brak dostępu do /data. Uruchom elfldr (port 9021) i spróbuj ponownie.” |
| Migracja awaryjna | „Nie udało się przenieść danych do /data. Spróbujemy ponownie przy następnym uruchomieniu.” |
| Nieczytelne stare dane | „Poprzednie dane aplikacji są niedostępne. Zaloguj się ponownie kodem QR.” |
| Start odrzucony | „System nie uruchomił środowiska gier.” |
| Brak zamknięcia po 20 s | „Środowisko gier nie wystartowało. Spróbuj ponownie.” |
| Pełna biblioteka prospero-win | „Biblioteka Prospero Win jest pełna (32 pozycje). Usuń nieużywane profile.” |
| Wynik: awaria / brak obrazu / wymuszone zamknięcie | „Gra zakończyła się błędem.” / „Gra zakończyła się przed wyświetleniem obrazu.” / „Gra nie zamknęła się i została zakończona.” |
| Kafelek | „Utworzono kafelek na ekranie głównym.” / „Kafelek pojawi się po odświeżeniu ShadowMountPlus.” / „Nie udało się utworzyć kafelka.” |

## 9. Szybszy start gry (1.4.5: O11, O8, O10)

Próby na konsoli: GAME_LAUNCH_VERIFICATION.md. Źródło: research/PEERS_2026-12-12.md §1.

### Baza Wine przygotowana z wyprzedzeniem (O11)

Pierwsza gra po zmianie runtime'u czekała w etapie 7 na warstwę bazową `<pw>/base/<wersja>/` (`runtime_base_install`, kopia
plików `drive_c/windows` szablonu z kontrolą SHA-256). Teraz warstwę przygotowuje wątek w tle (`runtime_base_background_start`,
`src/runtime_prospero.c`):

- start: w `main.c` zaraz po wyborze runtime'u (`system_update_base_start`, przed pierwszym „Graj”; nowy runtime wybiera dopiero
  ponowne uruchomienie aplikacji), ponownie po sprawdzeniu w zadaniu startowym Ustawień i po każdym udanym pobraniu/naprawie
  runtime'u albo samego szablonu — zawsze tylko gdy `runtime_fetch` właśnie sprawdził szablon względem przypiętego `template.json`
  (`template_state` OK); zadanie nie blokuje gier („zajęty” w Ustawieniach zostaje bez zmian), a zadanie pobierania najpierw je
  zatrzymuje (`runtime_base_background_wait`), by nie czytało podmienianego szablonu;
- wątek sam sprawdza warunki: katalog `/data`, `runtime_check` QUICK aktywnego pakietu, zdolność `base_layers`, wersja aktywna =
  przypięta, folder szablonu — inaczej kończy się bez zapisu (407 = 4); kopiuje tylko z `template.json` o przypiętej sumie SHA-256
  (inna: `EBADMSG`, nic nie zapisane);
- znacznik `.ps5pcgl-base` zawiera sumę `template.json`, z którym sprawdzono pliki; „gotowa” = ta suma równa sumie obecnego szablonu
  (naprawiony albo podmieniony szablon tej samej wersji instaluje warstwę ponownie — pliki o dobrej sumie zostają; znacznik 1.4.4 bez
  sumy też). Przed znacznikiem `fsync` każdego folderu warstwy (oraz `windows/` i korzenia): po utracie zasilania znacznik nie
  przetrwa bez plików;
- jedna instalacja warstwy naraz w procesie (jedyny zapisujący `<pw>/base`): zadanie w tle i etap 7 startu gry dzielą jedno
  „miejsce” (`runtime_base_shared`). Start gry w tym czasie czeka (co 50 ms; pasek etapu 7 pokazuje bajty zadania w tle; anulowanie
  startu kończy tylko czekanie, nie zadanie), potem wywołuje `runtime_base_install`, które przy zapisanym znaczniku kończy się od
  razu (885 = 7) — bez podwójnej kopii i bez wyścigu na tym samym katalogu;
- przerwanie (Wyjście z aplikacji: `system_update_exit`, koniec pracy: `system_update_stop` — po nim żadne zadanie już nie startuje;
  zadanie startowe Ustawień nie jest odłączane, dopóki nie zdecyduje o kolejce) sprawdzane po każdym pliku; pliki
  kopiowane są przez `.ps5steam-part` + `rename`, więc przerwane zadanie zostawia tylko dobre pliki bez znacznika — następne
  zadanie albo start gry je wznawia (pliki o dobrym rozmiarze i SHA-256 zostają). Błąd zadania = dzisiejsza ścieżka w starcie gry.

Oczekiwany zysk: pierwsza gra po aktualizacji runtime'u nie czeka na kopię warstwy (na konsoli dotąd kilkadziesiąt sekund
w etapie 7 — do zmierzenia: 408 vs dawny czas etapu 7); jeśli gra startuje, zanim zadanie skończy, czeka tylko na resztę.

### Wykaz plików startowych (O8)

Każde „Graj” wczytywało wszystkie zapisane manifesty instalacji (Steam/Epic/GOG), by zebrać programy `.exe`, pliki Unity,
`steam_api`, wskazówki PE z nazw i biblioteki do odczytu treści (`collect_files`). Wynik jest czystą funkcją manifestów i kodu
tej wersji aplikacji, więc jest zapisywany w `<gra>/.ps5steam/startfiles.bin` i używany ponownie, gdy zgadza się klucz.

- Tylko na pamięci konsoli (rekord `target_id` = pamięć wewnętrzna, system plików nie exFAT/FAT, prawdziwy folder `.ps5steam`, nie
  dowiązanie): na nośniku wymiennym nie ma pewnej migawki manifestów — tam wykaz budowany jak dotąd (921 = 3).
- Klucz (SHA-256): identyfikator buildu aplikacji (każdy inny build buduje wykaz od nowa — logika zbierania mogła się zmienić),
  limity wykazu, identyfikator gry, każdy depot rekordu instalacji (id, zainstalowany i docelowy manifest, bajty) oraz `stat`
  każdego zapisanego pliku manifestu (urządzenie, i-węzeł, rozmiar, `mtime` i `ctime` w ns). Manifest jest zapisywany
  atomowo (nowy plik + `rename`), więc aktualizacja, naprawa albo przeniesienie gry zmienia klucz.
- Dlaczego to bezpieczne: wykaz nie czyta plików gry, tylko manifesty; manifest nie zmienia się bez zmiany swojego `stat`.
  Każda wątpliwość = brak klucza i budowa jak dotąd: gry lokalne (wykaz to przejście po folderze — dodany plik w podfolderze
  nie zmienia taniego klucza), rekord bez manifestów, manifest, którego nie da się sprawdzić.
- Klucz liczony jest drugi raz po odczytaniu wykazu; inny (manifest podmieniony w międzyczasie) = budowa od nowa. Każda zachowana
  nazwa musi przejść reguły nazw planu instalacji (`storage_relative_path_check`: bez `..`, bez ścieżki bezwzględnej) i być zwykłym
  plikiem w folderze gry, osiągniętym bez dowiązań — suma pliku chroni tylko przed uszkodzeniem, nie przed zmianą przez kogoś, kto
  może pisać w folderze gry. Odczyt bez blokowania (`O_NONBLOCK`, FIFO odrzucony), zapis przez świeży plik tymczasowy (`O_EXCL`).
- Plik: magia, klucz, liczniki, wpisy (rozmiar, przesunięcie), nazwy, pliki znaczników, na końcu SHA-256 całości; limit
  `8+32+20+1024×12+128 KiB+8×263+32` B (ok. 143 KiB). Każdy błąd rozmiaru, granicy, napisu albo sumy = budowa od nowa i zapis.
  Zapis nieudany (921 = 4) nie przerywa startu.

Oczekiwany zysk: drugie i kolejne „Graj” bez wczytywania manifestów (duże gry Steam: dziesiątki tysięcy wpisów, kilka MB
na `/data` albo USB); czas widać w 922 (zbudowany vs zachowany).

### Typ systemu plików (O10, tylko diagnostyka)

Szybka ścieżka DXVK 3 (bez ponownego haszowania DLL) zależy od tego, czy system plików prefiksu i gry wiarygodnie zmienia czas
modyfikacji (na konsoli `/data` to `nullfs` nad `bfs`, USB to exFAT). Przy sprawdzeniu DXVK 3 (tylko gdy 3.1.1 jest chciany)
aplikacja zapisuje jedno zdarzenie `runtime.stage 920` = 10 × klasa(`/data`: prywatny katalog danych) + klasa(folder gry) — przed
samym sprawdzeniem, więc także gdy ono się nie uda. Klasy ze stałej
listy (`app_paths_fs_class`, `f_fstypename` z `statfs`): 1 `bfs`, 2 `nullfs`, 3 exFAT (`exfat`, `exfatfs`), 4 `ufs`,
5 `msdosfs`, 6 `tmpfs`, 7 `pfs`, 8 `unionfs`, 9 inna nazwa, 0 nieznany (statfs nieudany). Bez nazw i ścieżek. Przykład:
`920 = 23` — `/data` na `nullfs`, gra na exFAT.

## Noc 2026-11-15: L2 przy starcie

Po prefiksie (etap 7): op `cloud_folders` (foldery zapisów, `runtime.stage/failed 882`) i — gdy „Ścieżka Steam” jest włączona
(`options.bin`) — dowiązanie `steamapps\common\<installdir>` w prefiksie, z którego `.profile` startuje grę
(`runtime.stage 883`: 1 użyta, 2 niemożliwa, 3 wyłączona, 4 brak installdir). DLC wyłączone nie trafiają do gbe. Opis:
[STEAM_INSTALL_L2.md](STEAM_INSTALL_L2.md) §1, §3, §4.

### DXVK 3 w 1.4.6 (O10)

Przy kolejnych startach z identycznym DXVK 3 porównanie kopii w prefiksie z biblioteką runtime’u jednocześnie oblicza skrót dla znacznika.
Dla dziesięciu niezmienionych par oznacza to 20 odczytów całych plików zamiast 30. Ta sama długość i data modyfikacji nie wystarczają do uznania plików za identyczne.
Podczas kopiowania aplikacja sprawdza skrót zapisanych bajtów przed zmianą nazwy. Synchronizuje katalogi DLL przed usunięciem starych skrótów i katalog znacznika przed kopiowaniem, także po przerwanym zapisie. Na systemach bez obsługi synchronizacji katalogu akceptuje EINVAL i ENOTSUP z fsync.
Próba PS5 z 18 grudnia 2026 potwierdziła `920=22` dla pamięci wewnętrznej i `920=23` dla USB przy dwóch startach z każdego nośnika.
Na pamięci wewnętrznej przy pierwszym starcie z DXVK 3.1.1 przygotowanie bibliotek trwało 2686 ms (`901=11`), a przy kolejnym 283 ms (`901=13`).
Do sprawdzenia pozostaje powrót do domyślnego DXVK.
