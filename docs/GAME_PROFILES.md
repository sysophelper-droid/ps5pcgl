# Profile gier i analiza PE (zadania 51 i 55 — część danych)

[English version](en/GAME_PROFILES.md)

Moduły: `src/pe_image.{h,c}` (analiza pliku wykonywalnego i wybór exe), `src/game_profile.{h,c}`
(trwały profil gry). SteamStub: [STEAMSTUB.md](STEAMSTUB.md). Testy: `tests/test_pe_image.py`,
`tests/test_game_profile.py`. Dowody: GAME_PROFILES_VERIFICATION.md.

## 1. Analiza PE (`pe_image`)

- Źródło bajtów: plik (`pe_reader_file`: tylko odczyt, `O_NOFOLLOW`, wyłącznie zwykły plik, `pread`)
  albo bufor (`pe_reader_memory`). Bez sterty; `PeImage` ma stały rozmiar (~3,5 KiB).
- `pe_parse`: DOS `MZ`, `e_lfanew` w zakresie 64 B…1 MiB, `PE\0\0`, nagłówek COFF, nagłówek
  opcjonalny PE32 (`0x10B`) lub PE32+ (`0x20B`), do 16 katalogów danych, 1–96 sekcji. Odrzuca
  (`EINVAL`): niezgodność maszyny i formatu (i386 ↔ PE32, AMD64 ↔ PE32+), dane sekcji poza plikiem,
  przepełnienie adresów, nierosnące VA sekcji, `SizeOfImage = 0`. Inne maszyny (np. ARM64) są
  parsowane z `arch = 0` — profil oznacza je jako niewspierane.
- Importy zwykłe i opóźnione (do 512 bibliotek na katalog, nazwy ≤ 255 B w obrębie danych sekcji).
  Błędny katalog importów nie przerywa analizy: `imports_valid = 0`.
- TLS: pierwsze wywołanie zwrotne (RVA) — potrzebne do SteamStub. CLR (katalog 14) → `.NET`.
- Suma kontrolna PE (`pe_compute_checksum`) — strumieniowo, blok 16 KiB na stosie.

### Flagi importów i API graficzne

| Biblioteki (bez wielkości liter) | Flaga |
| --- | --- |
| `d3d8.dll` | D3D8 |
| `d3d9.dll`, `d3dx9_*` | D3D9 |
| `d3d10.dll`, `d3d10_1.dll`, `d3d10core.dll`, `d3dx10*` | D3D10 |
| `d3d11.dll`, `d3dx11*` | D3D11 |
| `d3d12.dll` | D3D12 |
| `dxgi.dll` | DXGI |
| `opengl32.dll`, `glu32.dll` | OPENGL |
| `vulkan-1.dll` | VULKAN |
| `ddraw.dll` | DDRAW |
| `steam_api.dll` / `steam_api64.dll` | STEAM_API / STEAM_API64 |
| `mscoree.dll` | MSCOREE |
| `xinput*` / `dinput.dll`, `dinput8.dll` | XINPUT / DINPUT |
| `uplay_r1*`, `uplay_r2*`, `upc_r1_loader*`, `upc_r2_loader*` | UBISOFT (zewnętrzny launcher) |
| `eossdk-*` | EOS (informacyjnie) |
| `galaxy.dll`, `galaxy64.dll` | GOG_GALAXY (informacyjnie) |
| `easyanticheat*`, `beclient*` | ANTICHEAT |

Znaczniki treści (`pe_scan_markers`, ASCII bez wielkości liter albo UTF-16LE, ≤ 64 MiB biblioteki i ≤ 32 MiB exe, przy
każdym przygotowaniu startu; exe tylko, gdy importy nie dały już obu sygnałów): `PE_HINT_SDL_PS5` (`SDL_JOYSTICK_HIDAPI_PS5` w dostarczonym `SDL2.dll`/`SDL3.dll` albo w exe),
`PE_HINT_UNITY_DUALSENSE` (`DualSenseGamepadHID` w `Unity.InputSystem.dll`), `PE_HINT_REWIRED_DUALSENSE` (`DualSense`
w `Rewired_Core.dll`), `PE_HINT_D3D12` (dostarczony `D3D12Core.dll` — Agility SDK — albo `d3d12.dll` w exe, czyli
`LoadLibrary`). Bity 23–26 `import_flags`.

`pe_recommend_graphics`: D3D12 (import albo `PE_HINT_D3D12`) → `d3d12`; D3D8/9/10/11/DXGI → `dxvk`; OpenGL → `opengl`; reszta
(Vulkan, DirectDraw, brak importów — np. API ładowane dynamicznie) → `auto`. `gdi` wybiera tylko użytkownik.

W trybie „Automatycznie” import `dxgi.dll` przez plik startowy lub `DXGI_Helper.dll` w katalogu gry albo obok pliku startowego zapewnia DXGI z DXVK (`dxgi=n`), również przy natywnym renderowaniu Vulkan.

### Rola pliku (`pe_classify_path`)

Na podstawie nazwy i katalogów (bez wielkości liter):

| Rola | Przykłady |
| --- | --- |
| `ANTICHEAT` | `EasyAntiCheat*`, `start_protected_game.exe`, `BEService*`, `BattlEye`, `EAAntiCheat`, `vgc.exe`, katalogi `EasyAntiCheat/`, `BattlEye/` |
| `THIRD_PARTY` | `EADesktop`, `Origin.exe`, `Link2EA`, `uplay*`, `upc.exe`, `UbisoftConnect`, `RockstarLauncher`, `PlayGTAV.exe`, `SocialClub*`, `EpicGamesLauncher`, `Battle.net` |
| `TOOL` | `unins*`, `vc_redist`, `DXSETUP`, `CrashReportClient`, `UnityCrashHandler*`, `*installer*`, `setup.exe`, katalogi `_CommonRedist/`, `Redist/`, `DirectX/`, `Support/`, `__Installer/` … |
| `LAUNCHER` | `*launcher*`, `*config*` (też configurator), `*settings*`, `*editor*`, `*setup*`, `*crash*`, `*report*` (konfigurator, edytor itp. gry — działa, ale gorszy wybór) |
| `GAME` | pozostałe |

### Wybór pliku wykonywalnego (`pe_select_launch`)

Wejście: `SteamAppInstallInfo.launch[]` (WP-B) i lista plików instalacji (`PeInstallFile{path,size}`,
ścieżki z manifestu, separator `/`). Reguły:

1. Kandydaci: opcje bez `betakey` (gałąź publiczna), dla Windows lub bez listy systemów, plik `.exe`,
   ścieżka znormalizowana (`\`→`/`, bez `..`, bez ścieżek absolutnych i liter dysków, bez znaków
   sterujących i `:`) i **istniejąca** w instalacji (porównanie bez wielkości liter ASCII; wynik ma
   dokładną pisownię z manifestu).
2. Ranking: rola niezablokowana (nie anti-cheat/zewnętrzny launcher/narzędzie) → rola gra przed
   launcherem → typ domyślny → architektura (`prefer_arch` 64: najpierw `osarch 64`, potem bez
   `osarch`, na końcu 32) → kolejność w PICS.
2a. Wybrana opcja to launcher/konfigurator (rola `LAUNCHER`), a w instalacji jest `.exe` roli gra:
   prospero-win uruchamia jeden proces (bez `CreateProcess`), więc „Start” launchera tylko by się
   zakończył. Wybierana jest gra: najpierw pliki o tym samym rdzeniu nazwy (`trine1` z
   `trine1_launcher.exe` → `trine1_game.exe`), potem największy, potem w folderze launchera;
   `confidence = 1`, `launch_index = -1`, bez argumentów launchera, katalog roboczy = folder gry.
   Nadpisanie pliku przez gracza ma pierwszeństwo (`GAME_OVERRIDE_EXECUTABLE`).
   Gdy automat wybierze `X_Debug.exe`, a w tym samym folderze jest `X.exe` o roli gry, startuje `X.exe` niezależnie od rozmiaru
   i wielkości liter. Samotny plik debug pozostaje dostępny. Reguła obejmuje też wybór za launcherem, manifesty Epic i GOG
   oraz wynik skanowania gry lokalnej przy starcie. W Age of Wonders III pierwszeństwo przed `AoW3Launcher.exe`, edytorami
   i menedżerem pakietów ma leżący obok `AoW3.exe`. Przy zakładaniu profilu gościa offline aplikacja może jednorazowo
   uruchomić launcher, jak opisano niżej. Aplikacja odrzuca powrót z gry do launchera, żeby uniknąć pętli.
2a′. Plik obok wybranego `<rdzeń>.exe` w tym samym folderze: `<rdzeń>_game.exe` (bootstrapper EOS, Trine 4) albo — od 1.0.8 —
   `<rdzeń>Sub.exe` (launcher Qt Fahrenheit: Indigo Prophecy, 312840, którego biblioteki leżą w `Fahrenheit.exe.local/`,
   a tego katalogu Wine nie przeszukuje) — wybierany jest ten plik, jak w 2a.
2b. Bootstrap Unreal Engine (od 1.0.6): wybrany `.exe` leży w katalogu głównym instalacji, a obok jest
   `<Projekt>/Binaries/<Platforma>/<Projekt>-<Platforma>-Shipping.exe` — wybierany jest ten plik (najpierw `Win64`,
   potem największy), jak w 2a: `confidence = 1`, `launch_index = -1`, bez argumentów, katalog roboczy = folder pliku.
   Tak samo w heurystyce (3). Sam bootstrap uruchamia grę przez `CreateProcess`, więc w prospero-win pokazuje tylko
   małe okno błędu (Demon Of The Dark, 2582100).
2c. Silnik gry z plików obok pliku startowego (od 1.0.13; reguły `game_probe.cpp` Playdena): silniki, które ładują bibliotekę
   grafiki w trakcie działania, dostają podpowiedź importu, gdy program sam żadnej nie importuje — LÖVE (`love.dll`), Java
   (folder `jre` bez importów Direct3D albo `java.exe`/`javaw.exe`), XNA na FNA z Wine Mono (zestaw .NET z nazwą
   `Microsoft.Xna.Framework.Game`, `Microsoft.Xna.Framework.Graphics` albo `GraphicsDeviceManager` — od 1.1.8; sama nazwa
   `Microsoft.Xna.Framework` to jeszcze nie gra: launcher Borderlands 2 czyta przez `Microsoft.Xna.Framework.Input` tylko pad)
   i HashLink z `sdl.hdll` → OpenGL; HashLink z `directx.hdll` i GameMaker (`data.win`) → DXVK.
   Unity, którego `UnityPlayer.dll` importuje tylko OpenGL (Unity 2021+ ładuje Direct3D 11 w trakcie działania), liczy się
   jako Direct3D 11 → DXVK (od 1.1.7; 112 Operator: na OpenGL wined3d bez `GetSharedHandle` blokował odtwarzacz filmów).
   Unity z `UnityPlayer.dll` na DXVK dostaje argument `-force-d3d11` (ustawienia gracza Unity mogą wybrać Direct3D 12), a Godot
   (`<rdzeń>.pck`) `--rendering-driver vulkan` (Godot 4 nie otwiera okna OpenGL pod Zinkiem); słowo urządzenia w argumentach
   gracza (`-force-…`, `--rendering-driver`) zostaje bez zmian.
   Unreal Engine z AccelByte BlackBox SDK (po 1.1.4): plik startowy `[<Projekt>/]Binaries/<Platforma>/<plik>.exe`, a obok
   programu `blackbox-core.dll` albo folder `<Projekt>/Plugins/BlackBoxSDK/` (dowolna wielkość liter) → grafika DXVK i argument
   `-dx11` (gra Epic na UE 4.27 padała na wątku renderowania w haku Direct3D 12 biblioteki `blackbox-core.dll`
   — `update_backbuffer_texture<ID3D12Resource>`, wywołanie adresu 0 ok. 25 s po starcie; z `-dx11` ten błąd znika). Pliki
   sprawdzane przy każdym starcie (nie z zapamiętanego skanu instalacji). Reguła nie działa, gdy gracz wybrał grafikę
   (`GAME_OVERRIDE_GRAPHICS`) albo argumenty zawierają słowo API (`-dx11`, `-d3d11`, `-dx12`, `-d3d12`, `-vulkan`, `-opengl`,
   dowolna wielkość liter) — wtedy zostaje wykryta ścieżka. Wersja silnika (UE4/UE5) nie jest rozróżniana: o regule decyduje
   BlackBox i układ folderów Unreal.
2d. Spakowany plik startowy (od 1.1.6; Shadowgrounds, Steam 2500): program bez importu grafiki, z co najwyżej 4 importowanymi
   DLL i nie .NET (zaszyfrowany `Shadowgrounds.exe` ma tylko sekcje `.text`/`.rsrc` i import `kernel32.dll`) dostaje grafikę
   z tabel importów plików `.dll` w **tym samym** folderze (`storm3dv2.dll` → `d3d9.dll`): Direct3D 8–11/DXGI → DXVK, OpenGL →
   OpenGL, DirectDraw → jak dla importu programu (`pe_recommend_graphics`); Direct3D 12 i Vulkan biblioteki pobocznej nie są
   brane pod uwagę. Limity: najwyżej 64 pliki `.dll`, każdy zwykły plik (bez dowiązań) do 256 MiB, bez podfolderów. Działa tylko,
   gdy reguły 2c nie rozpoznały silnika (np. Java ze swoimi bibliotekami w `jre/bin` zostaje przy OpenGL). Pliki czytane przy
   każdym starcie (nie z zapamiętanego skanu); wybór grafiki gracza wygrywa jak zawsze. Diagnostyka `runtime.stage 889` = bity
   `PE_IMPORT_*` grafiki znalezione obok (0 brak), +1000 po osiągnięciu limitu plików. Wcześniej „Automatycznie” dawało tej grze
   wined3d („no DirectX”); DXVK działa.
2e. Reguły silników nocy 2026-11-16 (od 1.1.8; poz. 20 i 22 z research/PEERS_2026-11-16.md — pomysły
   PC5 `pc5_library.c`/`pc5_source.c` i `game_probe.cpp`/`game_settings.cpp` Playdena, kod napisany od nowa; `runtime.stage 890`):
   - **NW.js / RPG Maker MV i MZ** (`nw.dll`, `nw_elf.dll`, `nw.pak` albo `package.nw` — plik lub folder — obok programu): WebGL przez
     Direct3D 11 ANGLE → DXVK, a argumenty dostają `--single-process --in-process-gpu --no-sandbox --disable-gpu-sandbox
     --js-flags=--max-old-space-size=1024` (Chromium uruchamia procesy pomocnicze, których tytuł PS5 nie uruchomi — gra czekała na
     ekranie startowym: Fear & Hunger, Summer Memories; 32-bitowy V8 bez większego limitu kończy się na ~124 MiB sterty). Słowo,
     które gracz już ma (`--js-flags=…` po nazwie), nie jest powtarzane; własne `--single-process` gracza = nic nie jest dodawane.
     Przy runtime z możliwością `chromium_memory` (`.21`) także `[debug] env PW_CHROMIUM_MEMORY=1` (poz. 7: czyszczenie zwolnionych
     stron obok chronionych i `STATUS_COMMITMENT_LIMIT` — tylko dla tych gier), chyba że profil ma tę zmienną.
   - **CEF** (`libcef.dll` obok programu, nie NW.js; aplikacja 1.1.14): wbudowany Chromium aplikacji też uruchamia procesy pomocnicze
     (`--type=utility`, `--type=renderer`) — argumenty dostają `--single-process --in-process-gpu --no-sandbox --disable-gpu-sandbox`
     (bez limitu V8 z NW.js, grafika bez zmian), `PW_CHROMIUM_MEMORY=1` jak wyżej; własne `--single-process` gracza = nic.
     `runtime.stage 890` = 6. Antstream Arcade: bez tego CEF padał na blokadzie SRW pod `0xC`.
     Od 1.2.0 (C39 P0) gra CEF dostaje też **pośrednika `libcef.dll`** (prawdziwa biblioteka jako `libcef_pcgl_real.dll`,
     `src/cef_proxy.c` + `pe_helpers/cef/`): dokłada przełączniki jednego procesu w `cef_initialize`/`cef_execute_process`, także gdy
     aplikacja CEF nie czyta wiersza poleceń; od Chromium 138 bez `--single-process` (jeden renderer: `--renderer-process-limit=1`,
     te same słowa w argumentach). Przed weryfikacją, aktualizacją, przeniesieniem i odinstalowaniem prawdziwa biblioteka wraca na
     miejsce. Wyłączenie: `[debug] env PW_CEF_PROXY=0`. Od 1.2.4 przy „Procesy pomocnicze” pośrednik zostaje, ale bez trybu jednego
     procesu: Chromium zachowuje swoje procesy, a GPU zostaje w procesie gry i wyłączone (`--in-process-gpu`, `--disable-gpu`,
     `--disable-gpu-compositing`; log `ps5pcgl-cef: 10`) — proces pomocniczy nie ma wyświetlacza ani Vulkana (runtime `.30`). Od 1.2.5
     w tym trybie także log Chromium (`--enable-logging`, `--log-severity=info`); od 1.2.7 tylko do debugera (`--log-file=NUL`):
     linie trafiają do logu runtime przez `OutputDebugString`, tam maskowane. Plik `ps5pcgl-chromium.log` z 1.2.5/1.2.6 zawierał
     z konsoli strony kod wymiany i nazwę użytkownika Epic — usunięty. `runtime.stage 898` = kod `CEF_PROXY_*`
     (0 bez zmian, 1 zainstalowany, 2 odświeżony, 3 przywrócony, 4 usunięta stara kopia, 5 brak biblioteki, 6 obcy plik) + 10
     wyłączony + 100 Chromium 138+; `runtime.failed 898` = errno.
   - **FNA bez FNA3D** (`FNA.dll` obok, brak `FNA3D.dll`: FNA sprzed 2020 rysuje tylko OpenGL) i **MonoGame DesktopGL**
     (`MonoGame.Framework.dll` i `SDL2.dll`, bez biblioteki `SharpDX*` — wersja DirectX ją ma) → OpenGL.
   - **Ren'Py** (`runtime.stage 890` = 12) → OpenGL (Zink). Obok programu muszą być foldery `renpy/` i `lib/windows-*` albo
     `lib/py*-windows-*`. Reguła działa też po przekazaniu sterowania do programu w tym podfolderze `lib/`. Wyszukiwanie
     pomija dowiązania i sprawdza do 256 wpisów w `lib/`. Wybór grafiki gracza ma pierwszeństwo.
     W grze Steam 877360 `pygame_sdl2` ładuje `opengl32` w trakcie działania. Na DXVK gra kończyła się komunikatem
     „No matching GL pixel format available”, na Zinku działała. Wersje 7.4+ i 8 z takim układem folderów dostają tę samą
     podpowiedź. Trzeba je sprawdzić na konsoli. W `log.txt` gry sprawdź wersję silnika i wybrany renderer. Dla `gl2`
     odpowiedni jest OpenGL, dla `angle2` przez Direct3D warto wypróbować DXVK. Same biblioteki `libEGL.dll` i `libGLESv2.dll`
     nie rozstrzygają wyboru. W grze 877360 ładowały się w obu próbach. Prefiks `py*` w nazwie folderu też nie określa renderera.
   - **SIL** (FTL: w programie nazwy ustawień `SIL_WINDOWS_USE_`) → OpenGL także wtedy, gdy program importuje Direct3D (pod DXVK
     kończył się zaraz po ustawieniu obrazu); program czytany tylko, gdy importy zostawiają API otwarte (brak importu grafiki albo
     OpenGL obok Direct3D), do 16 MiB.
   - **Watcom** (32-bitowy program z sekcją `BEGTEXT` albo `DGROUP`: Fallout 1/2) → `[runtime] cpu = translator`, chyba że gracz
     wybrał procesor: środowisko Watcom przeładowuje FS, a na natywnym CPU WoW64 baza przeładowanego selektora nie jest TEB wątku.
   - **Tylko OpenGL** (od 1.2.0; próba na konsoli 2026-11-16: ARMA: Cold War Assault Remastered, GOG, `Remastered\PoseidonGame.exe`,
     SDL + OpenGL 3.3): program 32- albo 64-bitowy, którego importy nazywają `OPENGL32`, a żadnej z `d3d8`, `d3d9`, `d3d10*`, `d3d11`,
     `d3d12`, `dxgi`, `ddraw` → OpenGL, bez wskazówki Direct3D 12 z nazwy `d3d12.dll` w pliku (statycznie dołączony SDL wymienia swoje
     renderery) ani z Agility SDK obok. Wcześniej „Automatycznie” wybierało ścieżkę Direct3D 12 (DXVK + VKD3D) i pusty `opengl32`
     (`No matching GL pixel format`, odczyt spod adresu 0). Każda reguła silnika powyżej ma pierwszeństwo (Unity: `UnityPlayer.dll`
     112 Operator importuje tylko `OPENGL32`, a potrzebuje Direct3D 11 — DXVK), wybór grafiki gracza wygrywa. `runtime.stage 890` = 11.
   - **Bootstrap Unity** i **znane programy startowe** (`pe_launch_instead`, w `pe_select_launch` i dla programu z manifestu Epic/GOG;
     wybór gracza wygrywa): program obok `UnityPlayer.dll` bez własnego folderu `<rdzeń>_Data` uruchamia odtwarzacz procesem
     potomnym (SUPERHOT.exe → SH.exe) — wybierany jest jedyny inny program folderu, którego `<rdzeń>_Data` ma dane Unity
     (`globalgamemanagers`, `data.unity3d`, `mainData`, `Managed/`, `il2cpp_data/`); dwa takie albo żaden — bez zmian. Lista plików
     instalacji zawiera w tym celu oprócz `.exe` także `UnityPlayer.dll` i te pliki danych. `PlayGTAIV.exe` (zaślepka Rockstar
     Games Launcher), `LaunchGTAIV.exe`, `LaunchEFLC.exe` → `GTAIV.exe` / `EFLC.exe` obok; od 1.4.8 `Control.exe` → `Control_DX11.exe`.
   - **UDK**: klucz `EULAAccepted` ([GAME_LAUNCH.md](GAME_LAUNCH.md) §2, krok 7).
2f. Przepisy gier (od 1.1.8; poz. 24 — dane z PC5 v2.3.13 `recipes[]`, `known_games[]`, `program_versions[]`, `installer_keys[]`
   (LGPL-2.1+) i prospero-win-profiles `2db551b` (MIT); tabela `recipes[]` w `src/game_launch.c`): przepis pasuje do nazwy pliku
   startowego z profilu (dowolna wielkość liter; od 1.4.5 ogólna nazwa tylko razem z cechami pliku: architektura, rozmiar, zasób
   wersji), pliku obok niego albo appid Steam; przy każdym starcie, wybory gracza wygrywają.
   | Gra | Plik / warunek | Przepis |
   | --- | --- | --- |
   | Age of Wonders III | 32-bitowy `AoW3.exe` (Steam 226840, poza Steamem według nazwy pliku) | Przy automatycznym starcie offline sąsiedni `AoW3Launcher.exe` zakłada brakujący profil gościa. Gdy profil jest gotowy lub brakuje launchera, gra startuje z `-profile "GUEST" -offline`. Wyjątki opisano niżej. |
   | GTA IV: Complete Edition | `GTAIV.exe` | `commandline.txt` obok, gdy go nie ma (`-availablevidmem 1536 -nomemrestrict -norestrictions -width/-height` pulpitu `-refreshrate 60 -fullscreen`, po linii); `d3d9.weakRenderTargetFlushHint = True` |
   | GTA: San Andreas | `gta_sa.exe`, `gta-sa.exe` | `d3d9.asyncSmallReadback = True`, `d3d9.padVsOutputs = True`, `dxvk.numCompilerThreads = 4` |
   | Black Mesa | `bms.exe` albo Steam 362890 | `-oldgameui` (menu Qt 2020 to tekstura współdzielona Direct3D, której DXVK bez `VK_KHR_external_memory_win32` nie utworzy) |
   | Splinter Cell: Conviction | `Conviction_game.exe` | Windows 7 (`AppDefaults`; test systemu odrzuca Windows 10) |
   | Pro Evolution Soccer 6 | `PES6.exe` obok | klucze instalatora `HKLM\Software\[Wow6432Node\]KONAMIPES6\PES6`: `installdir` (folder, `\` na końcu), `lang_e/f/g/i/s/p` wg `dat/<c>_text.afs` (pierwszy, gdy brak), klucz `1.0` |
   | Gears of War: E-Day | `GoWEDay-Steam.exe` | 6144 MiB pamięci DXVK |
   | Heroes of Might and Magic IV | `HEROES4.EXE` | grafika GDI (DirectDraw i GDI w jednym oknie); od 1.2.0 z `wine_d3d_config` także `WINE_D3D_CONFIG=renderer=no3d,VideoMemorySize=2048` |
   | Deus Ex: Mankind Divided (od 1.4.6) | `DXMD.exe` obok `Tobii.EyeX.Client.dll` | Przy starcie Wine próbuje zarezerwować 896 GiB przestrzeni adresowej (`PW_PS5_HIGH_RESERVE_GB=896`). Własna wartość w profilu ma pierwszeństwo. Rozmiar dotyczy adresów wirtualnych, nie fizycznej pamięci RAM. |
   | Icewind Dale II (od 1.4.6) | `IWD2.exe` obok `icewind2.ini` | Z `wine_d3d_config` DirectDraw korzysta z WineD3D na Vulkanie. Na OpenGL menu wyświetlało się na przemian z ekranem ładowania. Ręczny wybór grafiki ma pierwszeństwo. |
   | STRETCHER.MEN | `stretchermen.exe` | `-dx11` (chyba że argumenty nazywają API) |
   | Dying Light (od 1.4.8, [#15](https://github.com/sysophelper-droid/ps5pcgl/issues/15)) | `DyingLightGame.exe` obok `rd3d11_x64_rwdi.dll` | grafika Direct3D 12 (rysuje `d3d11` z DXVK, który gra ładuje sama). Pad Xbox: lista po nazwie pliku w `game_pad_known_executable` |
   | Control Ultimate Edition (od 1.4.8, [#13](https://github.com/sysophelper-droid/ps5pcgl/issues/13)) | `Control_DX11.exe` obok `renderer_rmdwin7_f.dll` | grafika Direct3D 12, jak wyżej. Starter `Control.exe` → `Control_DX11.exe` obok (2e) |
   | CONTROL Resonant (od 1.4.9, [#14](https://github.com/sysophelper-droid/ps5pcgl/issues/14)) | `CONTROLResonant.exe` | tylko z runtime'em od `.44`: Direct3D 12, osobny sterownik i `d3d12core.dll` ([RUNTIME_44.md](RUNTIME_44.md)), `PW_CHILDREN=1`, `DXVK_CONFIG=dxgi.maxDeviceMemory=6144`. Pierwszy start zapisuje `renderer.ini`: FSR z generowaniem klatek, 1129×635 → 1920×1080 |
   | Alan Wake 2 (od 1.4.9, [#12](https://github.com/sysophelper-droid/ps5pcgl/issues/12)) | `AlanWake2.exe` | jak wyżej, dodatkowo `VKD3D_DISABLE_EXTENSIONS=VK_EXT_mesh_shader` (zajmuje wszystkie pięć zmiennych, więc bez `LC_ALL`). `renderer.ini`: 1280×720 → 1920×1080. Obie gry: własne wiersze profilu mają pierwszeństwo, `PW_GAME_FIXES=0` albo inna grafika niż Direct3D 12 wyłącza całość |
   | Resident Evil 3 z Seamless HD (od 1.2.0) | `bio3hd.asi` obok | tylko z `wine_d3d_config`: Direct3D z Wine (WineD3D) na Vulkanie zamiast DXVK — `WINE_D3D_CONFIG=renderer=vulkan,VideoMemorySize=2048` |
   | Baldur's Gate II (od 1.2.0) | `BGMain.exe` | tylko z `wine_d3d_config`: `WINE_D3D_CONFIG=renderer=vulkan,VideoMemorySize=2048` (grafika z wykrycia) |
   | Call of Juarez (od 1.2.9) | `CoJ.exe` obok `ChromeEngine3.dll` | „Widok: Cały pulpit Wine”, gdy profil ma „Okno gry” (bit `RECIPE_VIEW` 256): okno Javy przed DXVK zostawiało mały obszar widoku i sterownik PS5 zatrzymywał na nim kursor i obrót kamery |
   | [BeamNG.drive #8](RUNTIME_42.md) | `BeamNG.drive.x64.exe` obok `crashrpt.dll` | Dodaje brakujące `-nocrashreport`, chyba że jest `-crashreport`. Przy CEF 150 x64 z pomocnikami zachowuje przenoszenie wysokich rezerwacji i domyślną szerokość adresu Wine oraz prosi przeglądarkę o obsługę GPU i sieci we własnym procesie. Eksperyment z ryzykiem restartu konsoli. Od 1.4.8 domyślnie: procesy pomocnicze, `PW_CPU_CORES=6` i `-gfx vk`. Wyłącza je `PW_CHILDREN=0` w zmiennych profilu (przełącznik „Procesy pomocnicze” nie wyłącza ich dla tej gry). `-gfx` w parametrach albo ręczny wybór grafiki wyłącza `-gfx vk`. Własna liczba rdzeni ma pierwszeństwo. Zamiast `BeamNG.drive.exe` startuje `Bin64/BeamNG.drive.x64.exe` (2e). Przed pierwszym startem aplikacja zapisuje w prefiksie ustawienia gry: 1920×1080 (albo mniejszy pulpit z profilu), jakość Low, funkcje online i telemetria wyłączone. Istniejących plików ustawień nie zmienia. |
   | Death Stranding (od 1.4.3) | `DeathStranding.exe` (wersja Epic; nie ogólne `ds.exe`) | wiersz env `PW_PS5_VIRTUAL_LIMIT=1` (bit `RECIPE_ENV` 512), chyba że profil sam ma `PW_PS5_VIRTUAL_LIMIT`: przestrzeń adresowa podawana grze kończy się tam, gdzie tytuł może mapować (Wine 1260 w runtime `.37`, [RUNTIME_37.md](RUNTIME_37.md) §6); od 1.4.4 także wiersz `PW_PS5_HIGH_RESERVE_SHIFT=1` (każdy wiersz osobno: profil z `PW_PS5_HIGH_RESERVE_SHIFT=0` wyłącza tylko ten): stałe rezerwacje poza przestrzenią tytułu przesuwane o jedno przesunięcie poniżej jego limitu (Wine 1266 w runtime `.38`, [RUNTIME_38.md](RUNTIME_38.md)); starszy runtime ignoruje obie zmienne |
   | Death Stranding ze Steama i Director's Cut (od 1.4.5) | Steam 1190460 i 1850570 (dowolny plik startowy); poza Steamem (Epic: Director's Cut) `ds.exe` tylko z cechami pliku: PE 64-bit, 8–2048 MiB, w zasobie wersji `ProductName` albo `FileDescription` zawiera „DEATH STRANDING” (dowolna wielkość liter; `pe_version_string`) | te same dwa wiersze env co wyżej (bit `RECIPE_ENV` 512, każdy ustępuje profilowi); inne `ds.exe` (bez zasobu wersji, inna nazwa produktu, mniejsze, 32-bit) nie pasują. Cechy wersji spoza Epic przyjęte z silnika (Decima) — niesprawdzone na kopii Steam/DC (testy hosta na syntetycznych PE) |

   **Age of Wonders III (lokalny kandydat 1.6.0).** Na świeżym prefiksie gra ze Steama przekazała sterowanie
   z powrotem do launchera. Przy ustawieniach automatycznych i wyłączonym Steam Online ekran startowy podpowiada,
   by w launcherze wybrać grę jako **gość** i nacisnąć **Graj**. Aplikacja uruchamia launcher bez dodawania argumentów
   gościa. Launcher tworzy profil i przekazuje grę aplikacji. Ta od razu uruchamia `AoW3.exe` z przekazanymi argumentami
   i katalogiem roboczym. Przekazanie działa jednorazowo i nie zmienia zapisanych ustawień startu.

   Przy każdym starcie aplikacja sprawdza, czy w katalogu `drive_c/users/prospero/Documents/My Games/AoW3/Profiles/GUEST[OFFLINE]`
   w prefiksie są dwa niepuste zwykłe pliki, `GUEST[OFFLINE].APS` i `GUEST[OFFLINE].APD`. Przy sprawdzaniu pomija wielkość
   liter i nie podąża za dowiązaniami symbolicznymi. Nie tworzy ani nie zmienia plików gościa. Gdy oba pliki są na miejscu,
   przy kolejnych startach uruchamia grę bezpośrednio. Ta sama reguła według nazwy pliku obejmuje GOG, Epic i gry lokalne.

   Aplikacja zachowuje plik startowy wybrany przez gracza. Ręczny wybór samego `AoW3.exe` działa jak automatyczny, także
   przy zakładaniu profilu. Na Steamie dotyczy to też zapisanych argumentów identycznych z automatycznymi
   (`-profile "GUEST" -offline`), np. wpisanych według porad dla 1.5.1. Inne własne argumenty (nawet puste), polecenie określające profil albo tryb online/offline oraz Steam Online
   wyłączają automatyczne zakładanie profilu gościa i dodawanie jego argumentów. Aplikacja nadal przekazuje ręcznie
   wpisane `-offline`. Aby usunąć wybór launchera lub inne argumenty zapisane przez starszą wersję, przywróć automatyczny wybór pliku i argumentów.

   Pamięć DXVK z przepisu (2048–6144 MiB) zastępuje 4096 MiB w `DXVK_CONFIG=dxgi.maxDeviceMemory=…`; linie `dxvk.conf` przepisu
   trafiają razem z budżetem do `<prefiks>/drive_c/.ps5pcgl-dxvk.conf` (`DXVK_CONFIG_FILE=C:/.ps5pcgl-dxvk.conf` — wartość wiersza env
   nie może mieć `;` z `DXVK_CONFIG`), po nich własny `dxvk.conf` gry z jej katalogu roboczego (DXVK czyta go tylko bez
   `DXVK_CONFIG_FILE`). Własny `DXVK_CONFIG` profilu zostaje (plik bez budżetu), własny `DXVK_CONFIG_FILE` wyłącza przepis.
   Przepisy WineD3D (RE3 Seamless HD, Baldur's Gate II, renderer HoMM IV — od 1.2.0, poz. 24 reszta i B27) działają tylko przy
   runtime z możliwością `wine_d3d_config` (`.23`): bez niej przepis RE3 nie działa wcale, a pozostałe nie piszą wiersza
   (gra jak na `.22`). Wybór grafiki gracza wyłącza renderer przepisu. Bit `RECIPE_WINED3D` = 128 w `runtime.stage 894`.
2g. Tryby WineD3D i przełączniki runtime `.23` (od 1.2.0; noc 2026-11-16/17, PEERS B27, C31, C36, C39;
   pomysł trybów z PC5 `pc5_profile_text_at`, kod napisany od nowa):
   - **„WineD3D na Vulkanie”** (`graphics` 5): Direct3D 8–11 i DXGI z Wine (`dll_overrides d3d8,d3d9,d3d10core,d3d11,dxgi=b`,
     `graphics = dxvk` — bez Zinka) i `[debug] env WINE_D3D_CONFIG=renderer=vulkan`; **„Tylko 2D (DirectDraw)”** (`graphics` 6):
     `graphics = gdi` i `WINE_D3D_CONFIG=renderer=no3d`. Program 32-bitowy dostaje też `,VideoMemorySize=2048` (reguła PC5: starsza
     gra źle czyta 8 GiB w 32 bitach); 64-bitowy — nie. Tylko wybór gracza albo przepis, nigdy wykrycie. Wiersz wymaga możliwości
     **`wine_d3d_config`** (bit 30, runtime `.23`): starszy tytuł odrzuca całą nazwę, więc bez niej aplikacja wiersza nie pisze,
     „WineD3D na Vulkanie” staje się WineD3D na OpenGL (`graphics = opengl`), a „Tylko 2D” zwykłym GDI (edytor pokazuje uwagę).
     Własny wiersz `WINE_D3D_CONFIG` profilu wygrywa (bez drugiego); bez możliwości też jest pomijany. Wartość według gramatyki
     tytułu (`prospero_env_wine_d3d_config`, kod błędu edytora `PROSPERO_ENV_D3D_CONFIG`): 1–3 pozycje rozdzielone `,`, każda raz —
     `renderer=vulkan|gl|no3d`, `VideoMemorySize=256–16384` (MiB, bez zera wiodącego), `csmt=0|1`. Przykład ręczny dla Romance of
     the Three Kingdoms XI (DXVK, filmy DirectDraw): `WINE_D3D_CONFIG=renderer=vulkan,VideoMemorySize=2048` w „Zmienna środowiska”.
     `runtime.stage 896`: 1 vulkan, 2 no3d (+10 z `VideoMemorySize`), 3 runtime bez `wine_d3d_config`, 4 brak wolnego wiersza,
     5 profil sam nazywa zmienną.
   - **Gry Chromium** (NW.js i CEF, reguła 2e) dostają dodatkowo `PW_SMALL_SECTIONS=1` (C36: małe anonimowe sekcje w pamięci
     bezpośredniej zamiast obiektów shm, których jest ~405) i `PW_SAFE_SUSPEND=1` (C31: wstrzymany wątek nie staje w blokadach Wine) —
     każdy tylko wtedy, gdy po nim zmieszczą się jeszcze budżet DXVK, `LC_ALL` i wiersz VKD3D; przekazanie launchera (`PW_HANDOFF`,
     dwa wiersze) idzie dla gier NW.js po nich (gra NW.js niczego nie przekazuje), a program CEF (może być launcherem) zachowuje je
     przed nimi, jak w `.22`. Nigdy `PW_SMALL_SECTIONS=1` obok `PW_CHILDREN=1` (wieloprocesowy Chromium dzieli z dziećmi sekcje
     bez nazwy, a mała sekcja żyje tylko w pamięci tytułu — C36). Własny wiersz profilu wygrywa (`=0` wyłącza).
     Bez możliwości: starszy runtime ignoruje obie zmienne. Dla wszystkich innych gier — nic.
   - **„Procesy pomocnicze”** (rekord v13, wiersz „Opcje runtime” widoczny tylko przy możliwości **`child_processes`**, bit 29, C39):
     `PW_CHILDREN=1` jako pierwszy wiersz po własnych wierszach profilu. Gra NW.js/CEF z tą opcją nie dostaje wtedy słów jednego
     procesu (`--single-process …`; NW.js zostaje tylko z limitem V8). Bez możliwości: nic (także własny wiersz `PW_CHILDREN` profilu
     jest pomijany), słowa zostają.
   - **„DXVK”** (rekord v14, wiersz „Opcje runtime” widoczny tylko przy możliwości **`dxvk3`**, bit 31, C37): `Domyślny (2.6.2)`
     albo `3.1.1 (test)`. Przy 3.1.1 i grafice DXVK aplikacja przy każdym starcie kopiuje
     `<runtime>/dxvk3/{x64,x86}/{d3d8,d3d9,d3d10core,d3d11,dxgi}.dll` do `system32`/`syswow64` prefiksu (`src/dxvk_select.c`, zapis atomowy, znacznik
     `drive_c/windows/.ps5pcgl-dxvk3` z rozmiarami i skrótami); każdy inny start — także innej grafiki albo na runtime bez `dxvk3`
     po wycofaniu — oddaje 2.6.2 szablonu (prefiks cienki: usuwa własne kopie). Plik, który nie jest ani szablonu, ani 3.1.1 (własna
     `d3d9.dll` gry), blokuje zmianę (jedna wersja DXVK na architekturę). Gra bez wyboru nie jest czytana. Profil tytułu się nie
     zmienia. Błąd nie zatrzymuje startu. `runtime.stage 901`: 1 skopiowano 3.1.1, 2 przywrócono 2.6.2, 3 jak trzeba, 4 obcy plik,
     5 runtime bez `dxvk3`, 6 gra nie rysuje przez DXVK; +10 gdy 3.1.1 wybrane i użyte; `runtime.failed 901` = errno.
     Od 1.4.4 (O10, częściowo): znacznik nie jest zapisywany ponownie, gdy jego treść by się nie zmieniła — start, który niczego
     nie zmienia, nie przepisuje znacznika (bez zapisu i `fsync`; pozostały plik `.new` po przerwanym starcie jest nadal usuwany); przy każdym starcie pliki są nadal czytane i porównywane. Odłożone (zaległości):
     szybka ścieżka z metadanych plików (`/data` to nullfs nad bfs; brak dowodów z konsoli) i kolejność trwałości (`fsync`
     folderów przed usunięciem starego skrótu albo znacznika).
   - Pozostałe przełączniki `.23` — wyłącznie przez „Zmienna środowiska” (albo dane `game_fixes`, poz. 40): `PW_REAL_NETTABLES=1`
     (B34: prawdziwe tablice sieciowe — Blur, gry RE Engine, Slay the Spire; `=0` wyłącza poprawkę 1143 włączoną domyślnie),
     `PW_THREAD_PRIORITY_CEILING=1` albo `701`–`767` (B31), `PW_SAFE_SUSPEND=0` (powrót z poprawki powrotu z syscalla), `PW_XINPUT_HID=1`
     (B32: pad Xbox także jako HID), `PW_DIR_WATCH=1` (B30, budżet `PW_POLL_BUDGET_US`), `PW_FD_LOANS=0` i `PW_PARK_LOCKED=0`
     (B30, powroty), `PW_WOW_RETIRED_FLUSH=0` albo `2`–`65536` (B29, powrót), `PW_WINDOW_ORDER=0` (B35, powrót),
     `RADV_PS5_*` (B25/B26, powroty). `PW_MEDIA_GE` (C40) w `.23` nie istnieje (żadna łatka go nie czyta) — nie wpisywać.
   - **Pomocnik uruchamiany przed grą** (C39 P4, pomysł Playdena `[helper]`, napisany od nowa; tytuł z łatką forka C39 P4 —
     `native/pw_children_helper.c`): `PW_HELPER=C:/steam/steam.exe` i opcjonalnie `PW_HELPER_READY=[sekundy:]ścieżka` (pod
     `drive_c`, `/` zamiast `\`, części z `[A-Za-z0-9._+-]`, bez spacji, `.`/`..`; sekundy 1–120, domyślnie 30). Tytuł uruchamia
     program przed grą jako osobny proces bez okna i GPU (ta sama droga co procesy pomocnicze: `pw_child.elf` przez elfldr) i czeka
     na plik gotowości (`ok` = gotowy, `failed…` = pomocnik zrezygnował); gra startuje zawsze. Aplikacja zostawia oba wiersze tylko
     obok `PW_CHILDREN=1` („Procesy pomocnicze” albo własny wiersz profilu, czyli tylko przy `child_processes`) i w formie, którą
     przyjmie tytuł; inaczej oba pomija (bit 256). Starszy tytuł przyjmuje i ignoruje (rodzina `PW_`). Pomocnika Steam dla TF2/Portal 2
     nie ma (opis w [RUNTIME_23.md](RUNTIME_23.md) C39).
   - `runtime.stage 897` = bity: 1 `PW_SMALL_SECTIONS`, 2 `PW_SAFE_SUSPEND`, 4 `PW_CHILDREN`, 8 opcja włączona bez `child_processes`,
     16 brak wiersza dla `PW_CHILDREN`, 32 słowa jednego procesu pominięte (procesy pomocnicze), 64 przełącznik pominięty (brak miejsca),
     128 wiersze pomocnika zostawione, 256 wiersze pomocnika pominięte (bez `PW_CHILDREN=1` albo w złej formie); od 1.4.5 także
     512 `PW_SUD=1`, 1024 `PW_CPU_CORES`, 2048 jedno z nich bez wolnego wiersza ([DENUVO.md](DENUVO.md)).
2h. Poprawki gier z wiedzy społeczności Protona (od 1.2.0; noc 2026-11-16/17, PEERS C40 — dane
   z umu-protonfixes `9466f1e`, BSD-2-Clause, czytane modułem `ast`, nic z nich nie jest uruchamiane; mapowanie i listy odrzuceń
   za MihawkOS `docs/PROTON_GAME_KNOWLEDGE.md`): tabela `assets/game_fixes.tsv` → `src/game_fixes_data.h`
   (`python3 scripts/game_fixes_gen.py`, `--check` w `make test`), moduł `src/game_fixes.c`. Klucz: identyfikator sklepu — appid
   Steam, id produktu GOG (`gog-game.bin`), appName Epic (`epic-game.bin`); gry lokalne nie mają wierszy. Przy każdym starcie:
   - **zmienne** `[debug] env` tylko z rodzin tytułu (`PW_ DXVK_ MESA_ GALLIUM_ ZINK_ RADV_ VK_ VKD3D_`), najwyżej 2 na grę, tylko dla
     grafiki, na którą działają (`DXVK_` przy DXVK/D3D12, `MESA_`/`GALLIUM_`/`ZINK_` przy OpenGL/WineD3D, `VKD3D_` przy D3D12 i
     `vkd3d_env`; przy `auto` każda) — po wierszach profilu, przed wierszami reguł silników, z zapasem na budżet DXVK, `LC_ALL`
     i wiersz VKD3D; nigdy `LC_ALL` (decyduje profil gry), `PW_CHILDREN`, `PW_CHROMIUM_MEMORY`, `DXVK_CONFIG*`;
   - **kolejność ładowania DLL** dopisana za tabelą grafiki (`dll_overrides`, najwyżej 180 B); nigdy biblioteki tabeli grafiki,
     `opengl32`, `winevulkan` (`vulkan-1` tylko `=b`), XInput, Steam, rdzeń Wine, `amd_ags_x64`, NVIDIA; wpis tylko-natywny (`=n`) tylko gdy DLL
     jest obok pliku startowego albo w `system32`/`syswow64` prefiksu; „Wine ddraw” gracza wygrywa (`ddraw=b` na końcu);
   - **słowa** argumentów (wiersz w całości; pominięty, gdy jego pierwsze słowo już jest), po słowach gracza, przed słowami reguł
     silników (`-force-d3d11`, `--rendering-driver`, `-dx11` BlackBox widzą je); żadnych, gdy gracz wybrał argumenty albo grafikę
     albo przepis (2f) ma słowa; gry GOG bez słów (wiersz to słowa FileTask i gracza, `gog_launch_line`);
   - **rejestr** (`user.reg`/`system.reg` prefiksu) przed przepisem (przepis wygrywa na tej samej wartości); w tym wersja Windows
     z czasowników winetricks `winxp`/`win7`/`win10`… (`HKCU\Software\Wine` `Version`).
   Kolejność: profil gracza > przepis (2f) > tabela > reguły silników (2e). Wyłączenie dla gry: wiersz `PW_GAME_FIXES=0`
   w „Zmienna środowiska” (tytuł go ignoruje); wartości rejestru zapisane wcześniej zostają w prefiksie do jego resetu. Ręczne wiersze (źródło `manual…`, `extract` je zachowuje): przełączniki `.23` per gra —
   dziś `PW_REAL_NETTABLES=1` dla Slay the Spire, RE2, RE3, RE7, RE Village, DMC5, MH Rise (B34). Pominięte kategorie (czasowniki
   winetricks, przełączniki Protona, kroki hosta Linux, kod warunkowy, pliki GOG/Epic kluczowane appid Steam — wymagają umu-database)
   z licznikami w nagłówku tabeli. `runtime.stage 900` = bity: 1 env, 2 DLL, 4 słowa, 8 rejestr, 16 wyłączone (`PW_GAME_FIXES=0`),
   32 wiersz się nie zmieścił, 128 gra ma wiersze, 256 DLL tylko-natywna nieobecna, 512 wiersz ustąpił profilowi/przepisowi/wyborowi
   gracza; `runtime.failed 900` = errno zapisu rejestru. Bez identyfikatorów i nazw.
3. Brak używalnej opcji → heurystyka po plikach `.exe` instalacji: pomija narzędzia, rola gra > launcher >
   zablokowane, najpłycej położony, największy, alfabetycznie. `confidence = 1`, `launch_index = -1`.
4. Katalog roboczy: z opcji (dokładna pisownia z instalacji); `.` = katalog gry; brak katalogu
   w instalacji lub ścieżka niebezpieczna → katalog pliku exe i `working_dir_fallback = 1`;
   brak `workingdir` → katalog pliku exe.
5. Argumenty: znaki sterujące → spacje, przycięcie; cudzysłowy bez zmian (walidację składni
   prospero-win robi generator profilu w WP-F).

Zwraca `0` (wybrano), `1` (nic do uruchomienia), `-1` (`EINVAL`, np. `prefer_arch ∉ {0,32,64}`).

## 2. Profil gry (`game_profile`)

### Pola

| Grupa | Pola |
| --- | --- |
| Start | `executable`, `arguments`, `working_dir` (względne wobec katalogu gry, `/`), `unwrapped` (kopia bez SteamStub), `arch` (32/64/0) |
| Grafika | `graphics`: `auto`, `dxvk`, `opengl`, `gdi`, `d3d12`, od rekordu v13 także `wined3d` (5, „WineD3D na Vulkanie”) i `2d` (6, „Tylko 2D”) — 2g; `ddraw`: `GAME` (biblioteka DirectDraw z gry / domyślna Wine), `WINE` (wbudowany ddraw Wine, `dll_overrides ddraw=b`) — tylko wybór gracza, rekord v2 |
| Opcje runtime | `runtime` (rekord v3): `desktop_width × desktop_height` (0×0 = 1920×1080, inaczej 320–3840 × 200–2160), `scaling` (fit/integer/stretch), `view` (okno gry / cały pulpit), `show_fps`, `cpu` (automatycznie / natywny / translator — tylko gry 32-bitowe), `thread_scheduling`, `shared_input`, `fast_clock`, do 5 × `env` (`NAZWA=WARTOŚĆ`, reguły niżej); `wine_debug` (rekord v6, poza blokiem v3): „Log diagnostyczny Wine” 0 = Wyłączony, 1 = Podstawowy, 2 = Szczegółowy (niżej); `wine_channels` (rekord v10): „Własne kanały Wine” (niżej) |
| Sterowanie | `input_mode`: `XINPUT` (Pad Xbox), `DUALSENSE`, `KEYBOARD_MOUSE` (Klawiatura i mysz), `MIXED` (Mieszany); `preset`; `buttons[17]`, `stick_keys[8]` (gałki × 4 kierunki), `mouse_stick` (brak/lewa/prawa), `mouse_speed` 1–20 000 px/s (domyślnie 1200), `deadzone` (gałki) i `trigger_deadzone` (L2/R2) 0–50 % (domyślnie 0 = strefa gry), `rumble` 0–100 % (domyślnie 100) — rekord v7 |
| Biblioteka | `favorite`, `last_played` (UTC, 0 = nigdy) |
| Procesy pomocnicze | `children` (rekord v13): 0/1 — `PW_CHILDREN=1` przy możliwości `child_processes` (2g) |
| DXVK | `dxvk` (rekord v14): 0 domyślny 2.6.2, 3 DXVK 3.1.1 w prefiksie przy możliwości `dxvk3` (2g) |
| Chmura (Steam Cloud, Epic, GOG Cloud) | `cloud_off` (rekord v4) i `cloud_on` (plik obok `<stem>.x.bin`, flaga 8 bajtu 29; 1.4.3): „Synchronizacja z chmurą” = Domyślnie (oba 0: wartość z Ustawienia → Domyślne ustawienia gier → „Zapisy w chmurze”, domyślnie włączone) / Włączona (`cloud_on` 1) / Wyłączona (`cloud_off` 1). Wyłączona: bez pobrania zapisów przed startem i bez wysyłania po sesji ([STEAM_CLOUD.md](STEAM_CLOUD.md)). Aplikacja 1.4.2 czyta grę z `cloud_on` jako włączoną (rekord ma `cloud_off` 0), a plik obok pomija. Ręczna synchronizacja ze szczegółów gry działa zawsze. |
| Wyjście 120 Hz | `refresh` (rekord v12, na dysku tylko 0/1) i plik `<stem>.y.bin` (1.4.4): „Wyjście 120 Hz” w Opcjach runtime = Domyślne (`refresh` 0: wartość z Ustawienia → Domyślne ustawienia gier → „Wyjście 120 Hz”, domyślnie wyłączone) / Włączone (`refresh` 1, bajt rekordu jak dotąd) / Wyłączone (`GAME_REFRESH_OFF` 2 tylko w pamięci: rekord 0 + `<stem>.y.bin`). Opis niżej („Wyjście 120 Hz”). |
| Denuvo i rdzenie CPU | `sud` i `cpu_cores` (plik `<stem>.d.bin`, 1.4.5): „Denuvo: bezpośrednie wywołania” Wyłączone/Włączone (`PW_SUD=1`; gra odrzucana tylko jako Denuvo startuje przy runtimie `0.2.0-ps5pcgl.39` lub nowszym) i „Rdzenie CPU” Automatycznie/4/6/8 (`PW_CPU_CORES=N`, niezależnie od opcji Denuvo) w Opcjach runtime, każdy runtime (rodzina `PW_`). Plik ma kształt `<stem>.y.bin` (`"PS5GPRD\0"`, u8 `sud` @28, u8 `cpu_cores` @29, powiązanie z plikiem rekordu @24/@32); 1.4.4 i starsze go nie otwierają, więc po wycofaniu obie opcje są wyłączone. Presety ich nie przenoszą. Opis: [DENUVO.md](DENUVO.md). |
| Zmiana pada w grze (test) | Od 1.4.6 każda gra ma własne `pad_switch` (0 domyślnie, 1 po włączeniu). Presety zachowują wybór gry i nie przenoszą go między grami. Włączenie zapisuje osobny plik `<stem>.h.bin` (56 B, układ jak końcowy `<stem>.y.bin`, `"PS5GPRH\0"`, wersja 1, u8 1 @28, zera @29–31). Aplikacja sprawdza identyfikator gry, CRC pliku @20 oraz CRC @24 i tożsamość @32 pliku rekordu. Brak lub błąd pliku oznacza wyłączenie. Wersja 1.4.5 pomija plik, a jej zapis unieważnia poprzedni wybór nawet przy identycznej treści rekordu. Wyłączenie lub reset usuwa plik. |
| Emulacja Steam | `steam_mode` (rekord v5): 0 = „Automatycznie” (klient Steam, gdy gra sprawdza podpis `steam_api.dll` — `PE_IMPORT_SIGNATURE_CHECK` + import `steam_api`), 1 = „Biblioteka steam_api” (podmiana na gbe), 2 = „Klient Steam (steamclient)” ([STEAMWORKS_LAYER.md](STEAMWORKS_LAYER.md) „Tryb steamclient”) |
| Język gry | `language` (rekord v8): indeks listy „Język gier” z Ustawień (`steamworks_language_choice`), 0 = „Domyślny” (ustawienie globalne); język faktycznie użyty wybiera zapas (niżej „Język gry”) |
| Status | `compat` (Nieznany/Działa/Problemy/Niewspierane) + `reason` + `compat_note` (PL), `drm` |
| Wykryte | `detected` (exe, argumenty, katalog, arch, grafika, DRM, zgodność, wariant i app id SteamStub, importy, pewność, rola, notatka) |
| Nadpisania | `overrides`: `EXECUTABLE`, `ARGUMENTS`, `WORKING_DIR`, `GRAPHICS`, `INPUT`, `COMPAT` |

Kolejność przycisków i maski `scePadRead` zgodne z kluczami `[input]` prospero-win (raport §4.3):
`cross 0x4000, circle 0x2000, square 0x8000, triangle 0x1000, l1 0x400, r1 0x800, l2 0x100, r2 0x200,
l3 0x2, r3 0x4, up 0x10, down 0x40, left 0x80, right 0x20, options 0x8, create 0x1, touchpad 0x100000`
(`game_button_token`, `game_button_mask`). Klucze gałek `left_stick_up … right_stick_right` to nazwy
łatki PC5 0003 — generator WP-F emituje je tylko, gdy runtime je obsługuje.

Wiązania (`uint16`): `0` brak, `1–254` kod wirtualnego klawisza Windows, `0x100/0x101/0x102` przyciski
myszy. Tokeny (`game_binding_token`/`game_binding_parse`) są dokładnie wartościami prospero-win:
`a–z`, `0–9`, `f1–f24`, `space enter escape tab backspace shift ctrl alt pause pageup pagedown home end
insert delete up down left right semicolon equals comma minus period slash backquote lbracket backslash
rbracket quote`, `vk:0xNN`, `mouse_left|mouse_right|mouse_middle`, `none`.

### Wybory „Profil gry” (plik, parametry, katalog roboczy)

Settery dla edytora (`game_profile_set_executable/arguments/working_dir`, NULL = „Automatycznie”): wartość gracza ustawia
bit `GAME_OVERRIDE_EXECUTABLE/ARGUMENTS/WORKING_DIR` (bity istnieją od v1, więc starsze buildy je respektują),
„Automatycznie” czyści bit i przywraca wartość z ostatniego wykrycia (bez wykrycia — pusty napis, ustali go uruchomienie).
Plik gracza musi być znormalizowaną ścieżką `.exe` (lista w edytorze pochodzi z manifestów instalacji); `arch` pliku
(32/64, z nagłówka PE przy listowaniu) zapisuje się razem z nim, a przygotowanie uruchomienia i tak bierze architekturę
z analizowanego obrazu tego pliku. **Katalog roboczy bez własnego wyboru idzie za plikiem**: dla wykrytego pliku — folder
z opcji uruchomienia Steam, dla innego pliku — jego własny folder (`""` = folder pliku w generatorze). To samo robi
`game_profile_reset_overrides` przy każdym nowym wykryciu. Parametry „Przywróć ze Steam” (gry Steam; inne gry: niżej)
= parametry opcji uruchomienia z wykrycia. Wykrycie (`detected`) zawsze opisuje plik ze Steam (przy innym pliku gracza jego architekturę odczytuje
osobno przygotowanie uruchomienia).

### Wiersze według dostawcy (1.4.3)

Profil gry jest neutralny względem dostawcy: wiersze i teksty tylko dla Steam widzą wyłącznie gry Steam (a „Emulacja
Steam” także lokalne kopie gier Steam), inne gry dostają teksty swojego dostawcy albo ogólne. Logika:
`app_shell_game_profile_shown` / `_logical` / `_visible` (widoczny numer wiersza ↔ `APP_GP_*`; nowy wiersz dodany do
wyliczenia sam przechodzi przez to mapowanie) i `app_shell_profile_provider` (indeks tablic tekstów `[PROVIDER_COUNT]`
w `ui_screens_system.c`). Test: `tests.test_ui_screens` „profile-providers” (pełny stan konsoli dla gry Steam, Epic, GOG
i lokalnej: każda etykieta narysowana, żadnego tekstu „Steam” poza ekranem wczytywania).

| Wiersz | Dostawcy | Etykieta przed | Etykieta teraz | Teksty zależne od dostawcy |
|---|---|---|---|---|
| Plik uruchomieniowy | wszyscy | Plik uruchomieniowy | bez zmian | pomoc: opcje uruchomienia Steam / manifest Epic Games / zadanie GOG / plik wykryty w folderze; lista: „wybór ze Steam/z manifestu Epic Games/z zadania GOG przy uruchomieniu”, „wykrywany przy uruchomieniu” |
| Parametry uruchomienia | wszyscy | Parametry | Parametry uruchomienia | wartość automatyczna: „Ze Steam: …” / „Z Epic Games: …” („Tylko z Epic Games”) / „Z GOG: …” („Tylko z GOG”) / „Wykryte: …”; kwadrat: „Przywróć ze Steam” / „Wyczyść” / „Przywróć wykryte”; klawiatura: „Ze Steam” / „Wykryte” / brak |
| Katalog roboczy | wszyscy | Katalog roboczy | bez zmian | pomoc i lista: opcja Steam / folder pliku (Epic) / folder zadania GOG / folder wykryty; wiersz folderu „ze Steam/z Epic Games/z GOG/wykryty” |
| Grafika, DirectDraw, Sterowanie, Opcje runtime, Moje presety | wszyscy | bez zmian | bez zmian | — (teksty ogólne; „Moje presety” tylko z funkcją presetów) |
| Synchronizacja z chmurą | Steam, Epic, GOG | Synchronizacja z chmurą | bez zmian; ukryty dla gier lokalnych (brak chmury) | pomoc: Steam Cloud / chmura Epic Games / chmura GOG |
| Emulacja Steam | Steam; lokalne z `steam_api`/Steamworks w wykryciu albo z wyborem | Emulacja Steam | bez zmian; ukryty dla Epic i GOG | — (wiersz tylko Steam) |
| Język gry | wszyscy | Język gry | bez zmian | pomoc: Steamworks i pliki językowe / `-epiclocale` / wersja językowa GOG / ustawienia regionalne; lista: „wersje językowe Steam” tylko dla Steam |

Opcje runtime i Sterowanie nie mają tekstów Steam (sprawdzone tym samym testem). **Parametry uruchomienia** to jedno pole
rekordu dla każdej gry (`arguments`, bit `GAME_OVERRIDE_ARGUMENTS`, bez zmiany formatu ani wersji — samo to pole 1.4.2 czyta
i zapisuje tak samo, bez pliku `<stem>.x.bin`). Zgodność z 1.4.2 dotyczy pola parametrów, nie całego profilu: gra lokalna
uruchamiana plikiem wsadowym `.bat` (1.4.3, `local_batch`) ma cel, którego czytnik 1.4.2 nie przyjmuje (ścieżki tylko `.exe`;
odrzucał cały rekord jako uszkodzony). Dlatego `game_profile_save` zapisuje rekord bez ścieżek `.bat` (pusty plik
uruchomieniowy i wykryty plik, bez bitu `GAME_OVERRIDE_EXECUTABLE`), a cel `.bat` trzyma w pliku `<stem>.x.bin` w wersji 4
(flagi @29, ścieżki po nagłówku; opis przy `sidecar_encode`). Po „Przywróć” 1.4.2 czyta profil (parametry gracza zostają),
uruchamia swój domyślny plik; gdy 1.4.2 zapisze profil, plik `<stem>.x.bin` przestaje do niego pasować i 1.4.3 wykrywa cel
od nowa. Parametry Epic Games i GOG: pole mieści 511 bajtów, ale cały wiersz poleceń razem z parametrami platformy (konto,
język, zadanie GOG) może mieć najwyżej 512 bajtów — za długi zatrzymuje uruchomienie z komunikatem „Parametry uruchomienia są za
długie…” (pomoc wiersza o tym mówi). Automatycznie: parametry z wykrycia — dla Steam opcje uruchomienia (zastępowane
przez parametry gracza), dla Epic Games i GOG pusto, bo platforma dokłada własne przy każdym uruchomieniu (konto, język,
parametry zadania GOG), a parametry gracza są dopisywane po nich; dla gier lokalnych parametry wykryte w folderze (np. zadanie
GOG), zwykle brak. Testy zgodności: `tests.test_game_profile`
`test_launch_arguments_are_one_field_for_every_provider_and_stay_readable_by_1_4_2` i
`test_local_batch_targets_keep_the_profile_readable_by_1_4_2` (czytnik zbudowany z `git archive v1.4.2 src`).

### Pulpit 4:3 i język systemu Windows

W **Profil gry → Opcje runtime → Rozdzielczość pulpitu** po 3840×2160 są też 1024×768, 1152×864 i 1280×960.
Domyślnie pozostaje 1920×1080. **Dopasuj (proporcje)** zachowuje 4:3 z pasami po bokach na ekranie 16:9.
Zmiana rozdzielczości zachowuje wybrany sposób skalowania. Test `test_four_three_desktops_fit_in_fork` sprawdza
wszystkie trzy wartości `[display] desktop` z `scaling = fit` w parserze forka.

**Język systemu Windows** jest dostępny dla wszystkich platform, gdy runtime zgłasza `game_locale`.
Krzyżyk otwiera listę, lewo/prawo zmienia wybór, a kwadrat przywraca **Jak język gry**. Domyślnie Wine
dostaje język wybrany w profilu gry, a przy braku wyboru język aplikacji. Osobno można wybrać angielski,
polski, niemiecki, francuski, hiszpański, włoski, rosyjski, japoński, chiński uproszczony lub tradycyjny i koreański.
Zmienia się tylko `LC_ALL` przy starcie Wine. Język przekazywany grze przez sklep i pobierane pliki zostają bez zmian.

Własny wpis `LC_ALL` ma pierwszeństwo. Wybór nie zajmuje wiersza w edytorze. Przy starcie aplikacja dodaje
zmienną tylko wtedy, gdy jest miejsce w limicie pięciu wierszy. Pełny zestaw, np. dla Alan Wake 2, zostaje w całości.
Wybór gry zapisuje się w `<stem>.l.bin` (56 B, numer wiersza @28, CRC i powiązanie z rekordem jak w `.h.bin`).
Rekord pozostaje w wersji najwyżej 15. Starsza aplikacja pomija plik, a jej zapis unieważnia wybór. Presety go nie przenoszą.

### Zmienne środowiska `[debug] env`

Reguły przypiętego parsera (prospero-win v0.2.0 `debug_env_field`, łatki forka ich nie zmieniają) są w jednym nagłówku
`src/prospero_env.h` (bez zależności linkowania), którego używają rekord (`game_profile_validate`), edytor (`app_shell`,
most) i generator (`runtime_profile_render`): nazwa `[A-Z0-9_]{1,47}` zaczynająca się od `PW_ DXVK_ MESA_ GALLIUM_ ZINK_
RADV_ VK_` (oraz `VKD3D_` — przełączniki VKD3D-Proton, np. `VKD3D_DISABLE_EXTENSIONS`; zapisywane tylko dla runtime’u z `vkd3d_env`, `.16`+,
pomijane dla starszego; od 1.1.8 także jedna nazwa spoza rodzin: `LC_ALL` z nazwą lokalizacji `[a-z]{2,3}(_[A-Z]{2})?(.UTF-8)?` —
zapisywana tylko dla runtime’u z `game_locale`, `.21`+, pomijana dla starszego; od 1.2.0 także `WINE_D3D_CONFIG` z ustawieniami wined3d
(gramatyka w 2g) — tylko dla runtime’u z `wine_d3d_config`, `.23`+; `PW_CHILDREN` jest pomijana bez `child_processes`), nigdy `PW_QPC_TSC_*` ani zmienne tytułu (`PW_VK_BATCH`, `PW_INPUT_SHARED_FAST`, `GALLIUM_DRIVER`), `DXVK_HUD`/
`GALLIUM_HUD` tylko przy wyłączonym liczniku FPS; wartość `[A-Za-z0-9_+\-,.=:/]{1,95}`; najwyżej 5 linii, każda nazwa raz.
`game_profile_set_env(slot, "NAZWA=WARTOŚĆ" | NULL)` zastępuje/dopisuje/usuwa (lista bez dziur) i zwraca kod
`PROSPERO_ENV_*` dla komunikatu edytora. Zgodność reguł z parserem (oba parsery: v0.2.0 i forka) sprawdza test
`test_env_rules_of_the_editor_match_the_runtime_parser_exactly` (`tests/test_runtime_prospero.py`) na 40 kandydatach.

Linia czytana przez aplikację (1.2.0, poz. 33a z research/PEERS_2026-11-16.md): `PW_STEAM_INPUT=off|auto|full`
(też `0|1|2`) — mapa Steam Input gry dla gbe_fork (`steam_input_policy`, [STEAMWORKS_LAYER.md](STEAMWORKS_LAYER.md) „Mapa Steam
Input”). Domyślnie wyłączona (wbudowana lista: No Man's Sky → `auto`); runtime dostaje linię bez zmian i ją pomija.
Druga taka linia (poz. 33b, gry lokalne): `PW_LOCAL_STEAM=1|0` (też `on|off`) — `1` daje posiadanej kopii gry Steam warstwę gbe
(zapis w folderze kopii), `0` przywraca warstwę zapisaną wcześniej; bez linii kopia nie jest ruszana ([STEAMWORKS_LAYER.md](STEAMWORKS_LAYER.md)
„Lokalne kopie gier Steam”).
Od 1.6.0 aplikacja odczytuje `PW_STEAM_LOBBY=1|0` (także `on|off`) i pomija ten wiersz w profilu przekazywanym do runtime’u.
Wartość `1` pozwala na lokalne lobby bez sieci gbe, `0` przywraca odmowę. Bez wiersza lobby jest włączone tylko dla
Ale & Tale Tavern (2683150). Zobacz [lokalne lobby w trybie offline](STEAMWORKS_LAYER.md).
Linie czytane przez aplikację i pomijane przez runtime także: `PW_CEF_PROXY=0` (bez pośrednika `libcef.dll`, 2e) i `PW_GAME_FIXES=0`
(bez wierszy tabeli poprawek, 2h).

### Log diagnostyczny Wine (`[debug] winedebug`)

Wiersz „Log diagnostyczny Wine” w „Opcje runtime” (←/→ albo ✕: Wyłączony → Podstawowy → Szczegółowy) zapisuje poziom
w profilu (`wine_debug`, rekord v6 — tylko gdy różny od Wyłączony). Generator zamienia go na
`[debug] winedebug = <kanały>` (`game_wine_debug_channels`), co tytuł prospero-win ustawia jako `WINEDEBUG` tej gry
w miejsce własnego `err+all,+loaddll,+process`:

| Poziom | `WINEDEBUG` |
| --- | --- |
| Wyłączony | brak klucza — kanały tytułu `err+all,+loaddll,+process` |
| Podstawowy | `err+all,+seh,+loaddll,+process` |
| Szczegółowy | `warn+all,+seh,+loaddll,+process,+file,+module` |

Składnia Wine to `klasa+kanał`: `err+all`/`warn+all` włączają klasę dla wszystkich kanałów (samo `err` byłoby nazwą
kanału), a oba poziomy zachowują `+loaddll,+process` tytułu, bo `winedebug` zastępuje całą jego listę. Wartość, którą
piszemy, spełnia `prospero_winedebug_check` (`[a-z0-9_+\-,]{1,95}`, węższe niż parser tytułu: `[A-Za-z0-9_+\-,=.]{1,127}`).
`WINEDEBUG` w `[debug] env` dalej jest odrzucane (rodzina nazw) — jedyną drogą jest ten wiersz. Klucz trafia do pliku
`.profile` tylko przy możliwości runtime `wine_debug` ([GAME_RUNTIME.md](GAME_RUNTIME.md)); bez niej edytor pokazuje
uwagę „Zainstalowany runtime nie obsługuje tej opcji…”, a gra startuje z kanałami tytułu. Log: strumień `ps5log`
tytułu i `/data/prospero-win/logs/session-N.log` (8 ostatnich sesji, po 2 × 1 MB). `+seh` i `+file` mocno zwiększają
liczbę linii (WoW64 zgłasza wyjątki zwrotne `80000026` wiele razy na sekundę), dlatego edytor przy włączonym logu
przypomina o wyłączeniu go po diagnozie.

**Własne kanały Wine** (2026-10-30, prośba 2026-10-29). Wiersz „Własne kanały Wine” pod „Log diagnostyczny Wine” (✕
otwiera klawiaturę, □ usuwa listę) przyjmuje własną listę kanałów, np. `+reg,+seh` albo `warn+all,+d3d`. Edytor
i most UI sprawdzają ją `prospero_winedebug_check` (tylko `[a-z0-9_+\-,]`, 1–95 znaków — limit pola
`RuntimeLaunchSpec.winedebug`; inaczej komunikat pod klawiaturą i lista nie trafia do profilu). Ustawiona lista
**wygrywa z poziomem** (`game_profile_wine_channels`: własna lista, inaczej kanały poziomu, inaczej brak klucza); wiersz
poziomu pokazuje wtedy „Własne kanały”. Pusta lista przywraca poziom. Lista trafia do `[debug] winedebug` na tych samych
zasadach co poziom (tylko z możliwością `wine_debug`). Treść listy nie trafia do diagnostyki ani logów aplikacji.

### Presety

| Wejście | `xinput` | `wasd-mouse` | `arrows` |
| --- | --- | --- | --- |
| Tryb | Pad Xbox | Klawiatura i mysz | Klawiatura i mysz |
| Lewa gałka | pad | W / S / A / D | strzałki |
| Prawa gałka | pad | kursor myszy | kursor myszy |
| ✕ ○ □ △ | pad | space, c, r, e | enter, escape, space, backspace |
| L1 R1 | pad | q, f | pageup, pagedown |
| L2 R2 | pad | prawy, lewy przycisk myszy | prawy, lewy przycisk myszy |
| L3 R3 | pad | shift, środkowy przycisk | —, środkowy przycisk |
| Krzyżak | pad | 1 2 3 4 | strzałki |
| Options / Create / Touchpad | Start / — / Back | escape / tab / m | escape / tab / — |

Pad Xbox (`xinput` i część padowa `MIXED`) od runtime `0.2.0-ps5steam.22` (fork 0073, [RUNTIME_22.md](RUNTIME_22.md)): kliknięcie
touchpada to **Back** (View), a **Create nie trafia do gry** — otwiera menu zrzutów konsoli i służy tylko kombinacjom tytułu
(Options + Create, Create + △). Wcześniej (do `.21`, jak upstream v0.2.0) Create było Back, a touchpad Guide. Tryby DualSense i
PlayStation (DualShock 4) bez zmian: Create/Share i touchpad jak na padzie PlayStation podłączonym do PC.

`game_profile_apply_preset` zmienia tryb i mapowanie, nie rusza martwej strefy ani prędkości.
`MIXED`: pad działa jako XInput, a przypisane przyciski wysyłają klawisze/mysz — wymaga obsługi
w runtime (WP-F decyduje o emisji; fizyczna klawiatura i mysz USB działają w każdym trybie).

### Wykrycie a nadpisania użytkownika

`game_profile_apply_detection(profile, {image, launch, stub, unwrapped, steam_api_present})` zapisuje
`detected` i odświeża **tylko** pola bez bitu nadpisania (`arch` idzie razem z `executable`). Sterowanie
bez bitu `INPUT` dostaje domyślny preset z wykrycia (niżej); z bitem `INPUT` (każda zmiana w edytorze)
nigdy nie jest zmieniane. `game_profile_reset_overrides(bits)` czyści bity i przywraca wartości wykryte
(sterowanie → domyślny preset z wykrycia, martwa strefa i prędkość domyślne).

### Domyślne sterowanie (`game_profile_preset_for_imports`)

Gry bez XInput nie widzą pada prospero-win (Kao the Kangaroo 2000: DirectDraw + DirectInput, w logu
runtime `inputs=0`). Bez nadpisania `INPUT` wykrycie wybiera preset `arrows` (Klawiatura i mysz:
strzałki, Enter, Esc …), gdy importy wybranego exe (razem z kopią bez SteamStub i dołączonym `ddraw.dll`):

1. **nie** zawierają XInput, `mscoree` (.NET ładuje wszystko dynamicznie), Direct3D 9/10/11/12, DXGI ani
   Vulkan — wtedy zawsze `xinput`;
2. i zawierają DirectDraw albo Direct3D 8 (stara gra), **albo** DirectInput przy braku jakiegokolwiek
   importu grafiki (D3D, DXGI, DirectDraw, OpenGL, Vulkan).

W każdym innym przypadku (także brak wykrycia, brak importów, OpenGL + DirectInput) zostaje `xinput`.
Reguła jest celowo ostrożna: brak importu XInput sam w sobie nic nie znaczy (Unity/Unreal i SDL ładują
go dynamicznie), a gra z DirectInput i nowoczesną grafiką zwykle obsługuje też XInput. Wybór gracza
(bit `INPUT`) zawsze wygrywa; „Automatycznie” dla sterowania nie istnieje w edytorze — usunięcie profilu
przywraca regułę.

### Domyślny pad: wybierany per gra (runtime `0.2.0-ps5steam.3`)

Profil **bez wyboru gracza** (brak bitu `INPUT`) z presetem `xinput` to „domyślny pad”
(`game_profile_input_default`). Nie jest zapisywany jako DualSense. W `mode = dualsense` XInput nie widzi żadnego pada
(raport runtime .3), więc gry tylko z XInput (większość, np. Mini Thief, OTXO) straciłyby pad. Dlatego
`game_profile_input_mode(profile, dualsense)` daje DualSense **tylko**, gdy runtime deklaruje możliwość `dualsense`
(łatka PC5 0004) **i** ostatnie wykrycie znalazło w grze natywną obsługę DualSense (`game_profile_dualsense_native`,
maska `GAME_DUALSENSE_SIGNALS` w `detected.import_flags`) albo gra jest na liście znanych (`game_pad_known`);
w pozostałych grach — pad Xbox (`xinput`). Sygnały (2026-10-27, po Trine 2 — sama obecność biblioteki już nie wystarcza):

| Sygnał | Skąd | Flaga |
| --- | --- | --- |
| SDL ze sterownikiem HIDAPI PS5 (SDL2 ≥ 2.0.14, SDL3) | znacznik `SDL_JOYSTICK_HIDAPI_PS5` w dostarczonym `SDL2.dll`/`SDL3.dll` albo w exe (SDL statycznie) | `PE_HINT_SDL_PS5` |
| Biblioteka pada Sony (`libScePad*.dll`, porty PlayStation na PC) | import albo plik w instalacji | `PE_IMPORT_SCE_PAD` |
| Unity Input System z układem DualSense | `DualSenseGamepadHID` w `Unity.InputSystem.dll` (`*_Data/Managed/`) | `PE_HINT_UNITY_DUALSENSE` |
| Rewired z DualSense | `DualSense` (ASCII/UTF-16) w `Rewired_Core.dll` | `PE_HINT_REWIRED_DUALSENSE` |
| Lista znanych gier | `game_profile_pad_known` (2026-10-29: także po nazwie pliku `.exe` dla każdego dostawcy — `GoW.exe`, `Spider-Man.exe`, `tlou-i.exe`, `RiftApart.exe`, `GhostOfTsushima.exe`, `HorizonForbiddenWest.exe`; God of War z Epic) i `game_pad_known`: DualSense — porty Sony (God of War 1593500, Spider-Man Remastered 1817070, The Last of Us Part I 1888930, Returnal 1649240, Ratchet & Clank: Rift Apart 1895880, Ghost of Tsushima 2215430, Horizon Forbidden West 2420110); zawsze Xbox — Trine 2 (35720) i od 1.4.8 Dying Light (`DyingLightGame.exe`) | — |

Same pliki `SDL2.dll`/`SDL3.dll` (`PE_IMPORT_SDL`), `Unity.InputSystem.dll` (`PE_HINT_UNITY_INPUT`) i
`Rewired_Core.dll` (`PE_HINT_REWIRED`) nadal są zapisywane w wykryciu, ale nie decydują: stary SDL2 widzi DualSense jako
zwykły joystick (Trine 2: prawa gałka = oś L2). Nie liczymy też `hid.dll`/`setupapi.dll` ani samego `UnityPlayer.dll`.
Flagi trafiają do `import_flags` wykrycia (bity 18–26; starsze buildy je ignorują — `detected_ok` nie sprawdza masek),
więc rekord nie zmienia wersji. Zapisane wcześniej profile (bez nowych bitów) od razu wracają do pada Xbox; gra
z prawdziwą obsługą DualSense odzyska go przy następnym przygotowaniu startu (nowe wykrycie). Domyślna klawiatura starych gier (`arrows`) i każdy wybór gracza zostają bez zmian (stara gra DirectDraw
z SDL nadal dostaje klawiaturę). Jawnie wybrany DualSense na runtime bez możliwości → XInput (`input_fallback`), a edytor
pokazuje pod wierszem trybu „Zainstalowany runtime nie obsługuje trybu DualSense: gra dostanie pad Xbox (XInput).”.

Edytor („Profil gry” → Sterowanie) ma w trybie pozycję **Automatycznie**: bez wyboru gracza wiersz pokazuje
„Automatycznie: DualSense” / „Automatycznie: pad Xbox” / „Automatycznie: klawiatura”, a szczegóły gry „DualSense
(automatycznie)” itd. Pierwsza zmiana sterowania zapisuje tryb, który edytor pokazywał; wybór „Automatycznie” czyści
bit `INPUT` i przywraca domyślne sterowanie gry (`game_profile_reset_overrides(INPUT)`, także przy scaleniu zapisu
edytora z profilem na dysku). Zmiana tylko grafiki/DirectDraw/opcji runtime zostawia sterowanie automatyczne.

Zgodność wykryta nigdy nie jest „Działa” (pobrano ≠ można uruchomić). Reguły (pierwsza pasująca):

| Warunek | `compat` / `reason` | Notatka |
| --- | --- | --- |
| brak pliku exe | Niewspierane / `NO_EXECUTABLE` | `niewspierane: brak pliku wykonywalnego Windows` |
| wybrany plik to DLL | Niewspierane / `NO_EXECUTABLE` | `niewspierane: wybrany plik jest biblioteką DLL` |
| maszyna inna niż x86/x64 | Niewspierane / `ARCHITECTURE` | `niewspierane: nieobsługiwana architektura procesora` |
| rola anti-cheat lub import anti-cheat | Niewspierane / `ANTICHEAT` | `niewspierane: anti-cheat` |
| Denuvo (od 1.0.18): sekcje `.xtext`, `.xcode` i `.srdata` razem (`PE_HINT_DENUVO`; Planet Coaster, Marvel's Midnight Suns — aktywacja online w prawdziwym kliencie Steam) | Niewspierane / `ANTICHEAT` | `niewspierane: Denuvo (wymaga aktywacji w kliencie Steam)` |
| zewnętrzny launcher (rola lub import Ubisoft) | Niewspierane / `LAUNCHER` | `niewspierane: wymaga zewnętrznego launchera` |
| SteamStub niezdejmowalny i brak kopii | Niewspierane / `STEAMSTUB` | `niewspierane: SteamStub 2.1 (x86)` itd. |
| pozostałe | Nieznany | `.NET`: `aplikacja .NET: Wine Mono jest w runtime z .NET (0.2.0-ps5steam.4), starszy go nie ma` |

DRM: `UNSUPPORTED` (anti-cheat/Denuvo/launcher) > `STEAMSTUB_UNWRAPPED` (kopia istnieje) > `STEAMSTUB` >
`STEAMWORKS` (import `steam_api(64)` lub plik w instalacji) > `NONE` (przeanalizowano exe) > `UNKNOWN`.

### Język gry (domyślny, nadpisanie, automatyczny zapas — 2026-10-28)

Powód: DiRT Rally padał po logo z `language=polish` (gra nie ma plików `pol`); z angielskim działa w całości
(research/DIRT_RALLY.md). Klient Steam nigdy nie podaje grze języka spoza jej listy.

- **Język żądany**: `language` profilu (≠ 0) → inaczej „Ustawienia → Język gier” (`GameLaunchOps.language`,
  `download_set_language`) → inaczej język konsoli (`steamworks_language_resolve`).
- **Języki gry** (maska `steamworks_language_bit`, 30 języków gbe; 0 = nieznane):
  - Steam: listy appinfo `common/languages` (wartość ≠ `0`/`false`) i `common/supported_languages` (blok języka, o ile
    `supported` ≠ `false`/`0`) — `download_parse_languages` / `download_app_languages` (osobne zapytanie PICS o tekst
    appinfo przy starcie gry, `GameLaunchOps.app_languages`) — plus atrybuty `config/language` depotów Windows (bez
    `lowviolence`) z dodanym angielskim (`steamworks_languages_of_depots`: angielski siedzi w depotach bazowych).
    Lista z ostatniego startu online trafia do `<gra>/.ps5steam/languages.bin` (16 B: `"PS5LNG1\0"`, u32 maska, u32 źródło
    `GAME_LANGUAGES_APPINFO|DEPOTS`) — start offline i wybór w profilu korzystają z niej bez sieci.
  - Epic: manifest i dane uruchomienia nie mają listy języków (tagi instalacji nie są językami) → maska 0.
- **Zapas** (`steamworks_language_effective`): język żądany, gdy gra go ma albo lista jest nieznana; inaczej angielski;
  bez angielskiego — pierwszy język gry w kolejności listy Ustawień. Powód `STEAMWORKS_LANGUAGE_*`: 0 wybrany, 1 lista
  nieznana, 2 angielski, 3 pierwszy język gry; notka dla UI `steamworks_language_note`: „polski niedostępny — angielski”.
- **Jeden wynik wszędzie**: gbe `configs.user.ini language=` i `supported_languages.txt` (języki gry + użyty; lista
  nieznana → wszystkie języki gbe), `-epiclocale` gier Epic, wybór depotów (`download_game_language`: nadpisanie profilu
  przez `DownloadConfig.game_language` + maska depotów; `steam_depot_select` dalej wraca do angielskiego jako siatka
  bezpieczeństwa i nigdy nie bierze „pierwszego” depotu językowego — taki depot może nadpisać pliki bazy tłumaczeniem).
  Raport startu: `GameLaunchReport.language`, `language_reason`, `language_note`; diagnostyka `runtime.stage 858` =
  powód × 4 + źródło, `depot.stage 4235` (powód zapasu przy wyborze depotów), `depot.failed 4236` (błąd CM listy) — bez
  nazw języków i gier.
- **API dla UI**: `game_launch_languages(ops, id, network, &GameLanguageInfo)` (wątek roboczy) — maska, źródło, wybór
  profilu, język żądany/użyty, powód, notka i lista `choices` (indeksy Ustawień w ich kolejności; wszystkie, gdy lista
  nieznana; wybór gracza zawsze na liście) + „Domyślny” (0). Zapis wyboru: `game_profile_set_language` +
  `game_launch_profile_edit` (scalane z `language`), potem `download_game_language_changed(dm, id)` (rozmiar i stan
  aktualizacji tej gry liczone od nowa — inny język może dodać depot). `game_launch_language_choice` = hak
  `DownloadConfig.game_language`.

### Wyjście 120 Hz (domyślne dla gier i wybór gry, 1.4.4)

Do 1.4.3 „Wyjście 120 Hz” było tylko per gra (Tak/Nie: `refresh` 1/0). Od 1.4.4 Ustawienia → **Domyślne ustawienia gier** mają
wiersz **„Wyjście 120 Hz”** (Wyłączone — domyślnie / Włączone; `UiPrefs.refresh_120`), a wiersz gry ma trzy wartości:

| Wartość w Opcjach runtime | `GameProfile.refresh` | Zapis | Działanie |
|---|---|---|---|
| Domyślne (Włączone/Wyłączone) | `GAME_REFRESH_DEFAULT` 0 | rekord 0 | wartość z Ustawień (w nawiasie widać, jaka obowiązuje) |
| Włączone | `GAME_REFRESH_120` 1 | rekord 1 (v12, jak dotąd) | 120 Hz |
| Wyłączone | `GAME_REFRESH_OFF` 2 (tylko w pamięci) | rekord 0 + `<stem>.y.bin` | 60 Hz, także przy globalnym Włączone |

**Wycofanie do 1.4.3 nie traci niczego, co 1.4.3 zna.** Nowe dane leżą tylko w plikach, których 1.4.3 i starsze nie otwierają;
formaty, które 1.4.3 czyta, są bajt w bajt takie jak w 1.4.3:

- Globalne „Wyjście 120 Hz”: osobny plik **`ui-hz.bin`** (24 B: `"PS5UIHZ1"`, u32 wersja 1, u8 `refresh_120` @12, zera do @19,
  CRC-32 @20) obok `ui-perf.bin`; `ui-perf.bin` zostaje w wersji 1/2. Brak, uszkodzony albo nowszy `ui-hz.bin` = Wyłączone.
  Każdy plik ustawień zapisuje się niezależnie: błąd `ui-prefs.bin`/`ui-perf.bin` nie pomija `ui-hz.bin` (i odwrotnie), a plik,
  którego zapis się nie udał, czeka i idzie z następnym zapisem ustawień.
- Wyłączone gry: plik **`<stem>.y.bin`** (56 B: `"PS5GPRY\0"`, u32 wersja 1, rozmiar, appid, CRC, CRC rekordu @24, u8 2 @28,
  tożsamość pliku rekordu @32 — powiązanie jak w pliku obok `<stem>.x.bin`, który zostaje w wersji 4). Liczy się tylko obok tego
  samego pliku rekordu z `refresh` 0; obcy, niepowiązany (starsza aplikacja zapisała rekord, nawet bajt w bajt) albo obok
  `refresh` 1 = Domyślne. Rekord ma na dysku tylko 0/1 (koder zapisuje Wyłączone jako 0, dekoder odrzuca 2).
  **Kolejność zapisu Wyłączone (1.4.5 — bez okna awarii z 1.4.4):** najpierw **oczekujący** `<stem>.y.bin` w wersji 2 (64 B: CRC
  rekordu, który zaraz zostanie zapisany, @24; bajt @29 bit 0 = zastępowany rekord był Wyłączone; tożsamość zastępowanego pliku
  rekordu @32 i jego CRC @56, zera @60..63), potem rekord, potem końcowy `<stem>.y.bin` w wersji 1 powiązany z nowym plikiem
  rekordu, na końcu plik obok. Wersja 2 liczy się (a) obok tego samego, niezastąpionego pliku rekordu — jego stan sprzed zapisu
  (bit 0), albo (b) obok rekordu z nowym CRC, którego plik powstał najwyżej 10 s po pliku oczekującym (zapis przerwany po rekordzie)
  — Wyłączone. Starsza aplikacja zapisująca rekord później (nawet bajt w bajt) jest poza tym oknem: Domyślne. 1.4.4 czyta wersję 2
  jako obcą (Domyślne). Awaria albo błąd na dowolnym kroku zostawia stary albo nowy stan, nigdy Domyślne pomiędzy: nieudany zapis
  pliku oczekującego kończy zapis błędem przed rekordem (nic się nie zmienia), nieudany zapis końcowego zostawia plik oczekujący
  (nadal Wyłączone, `profile.stage` 10, zapis się udaje). Inny wybór niż Wyłączone: rekord, potem usunięcie `<stem>.y.bin`;
  nieudane usunięcie nie przerywa zapisu (`profile.stage` 9; pozostawiony plik jest powiązany z zastąpionym plikiem rekordu, więc
  nieużywany). **„Przywróć domyślne” (reset profilu):** rekord, plik obok, potem `<stem>.y.bin` — gdy zawiedzie tylko to ostatnie
  usunięcie, reset się udaje (`profile.stage` 9; plik jest powiązany z plikiem, którego już nie ma).
  „Wyczyść dane odinstalowanych gier” usuwa też `<stem>.x.bin`, `<stem>.y.bin` i ich kopie `.tmp`; katalog `profiles`, który jest
  dowiązaniem, jest odrzucany (nic nie jest usuwane przez dowiązanie, pliki usuwane względem otwartego katalogu), a gra, po której
  zostały same pliki obok rekordu, jest znajdowana i usuwana (1.4.5).

Po „Przywróć” 1.4.3 czyta cały profil (cel `.bat` gry lokalnej, limit klatek, „Synchronizacja z chmurą: Włączona”, 120 Hz
Włączone) i wszystkie ustawienia Ustawień; gra z Wyłączone działa w 60 Hz (to samo wyjście), a przy globalnym Włączone gry na
Domyślne działają w 60 Hz jak w 1.4.3. Gdy 1.4.3 zapisze profil, 1.4.4 czyta z powrotem wszystko, co zapisała; samo Wyłączone,
którego 1.4.3 nie zna, wraca wtedy do Domyślne (ustawienia aplikacji, która zapisała ostatnia — jak w pliku obok).
Migracja: profile sprzed 1.4.4 bez 120 Hz mają `refresh` 0, czyli Domyślne; przy globalnym Wyłączone (domyślnie) — 60 Hz jak dotąd.
Profil z 120 Hz zostaje Włączone. Presety (rekord bez plików obok) przenoszą tylko Włączone; Wyłączone gry zostaje przy presecie
bez 120 Hz (jak „Włączona” chmury), preset z 120 Hz je zastępuje.

Uruchomienie (`game_launch.c`, `runtime19_spec`): wartość z Ustawień dociera przez `ops.perf` (bit 11 `UI_PERF_PACK_ALL`), także
dla gry startowanej z kafelka przed UI. `[display] refresh = 120` tylko gdy runtime deklaruje `refresh_120` **i** wartość
efektywna (`game_refresh_effective_120`) jest Włączone; inaczej żadnej linii — kontrakt runtime'u bez zmian. „Limit klatek”
40 kl./s tylko z takim wyjściem: wiersz gry pomija 40 bez `refresh_120` albo przy efektywnym Wyłączone
(`app_shell_profile_120`), uwaga „40 kl./s wymaga wyjścia 120 Hz” liczy to samo, a uruchomienie bez niego pomija limit
(`fps_limit_dropped`) — także 40 z Ustawień dla gry na Domyślny. Testy: `tests.test_game_profile` (`<stem>.y.bin`, czytnik z tagu
v1.4.3: pełny odczyt i powrót), `tests.test_game_preset`, `tests.test_game_launch`
(`test_120hz_default_follows_the_global_setting_and_the_game_choice`), `tests.test_ui_bridge` (`ui-hz.bin`; `ui-perf.bin` bez
zmian), `tests.test_app_shell`, `tests.test_ui_screens` (`settings-games-hz`, `runtime-hz-default`).

### Poprawka pamięci po awarii (1.4.5)

Półautomat dla gier, które jak Death Stranding robią stałe rezerwacje poza przestrzenią adresową tytułu (Wine 1260/1266,
[RUNTIME_38.md](RUNTIME_38.md)). Po powrocie z sesji (`game_launch_memory_offer`, przed `game_launch_finish`) aplikacja pyta na
ekranie wyniku sesji: „Ta gra potrzebuje poprawki pamięci. Włączyć ją dla tej gry?” (klucze `crash.memory_fix.*`), gdy wszystkie
warunki są spełnione:

| Warunek | Szczegół |
| --- | --- |
| krótka sesja | sesja gry jak przy czasie gry Epic/GOG: start = czas z nagłówka `session-N.log` (bez niego: przekazanie do runtime'u), koniec = ostatni zapis logu (mtime); koniec < 180 s po starcie (`SESSION_MEMFIX_WINDOW_S`), dowolny wynik sesji; późny powrót do aplikacji nie gubi pytania |
| odmowa Wine 1260 w logu | jeden cały wiersz `wine-ps5: a fixed reservation of … lies beyond the title's address space …): status 0xc0000018` w ostatnim 1 MiB `session-N.log` (`SESSION_MEMFIX_TAIL`; wiersz przecięty początkiem ogona i wiersze > 1024 B pomijane); status 0 (rezerwacja umieszczona gdzie indziej) nie wystarcza |
| runtime z Wine 1266 | `0.2.0-ps5pcgl.N` z N ≥ 38 albo wersja innego kształtu (runtime prywatny); `ps5steam.N` i `ps5pcgl` < 38 — bez pytania; runtime nieczytelny — bez pytania |
| zmienna jeszcze nienazwana | ani env profilu gry, ani `.profile` sesji (wiersz przepisu, np. Death Stranding) nie zawiera `PW_PS5_HIGH_RESERVE_SHIFT=` (także `=0` gracza) |
| jeszcze bez odpowiedzi | brak `<prywatne>/launch/<stem>.memfix` (uszkodzony plik liczy się jak odpowiedź) |

„Tak, włącz poprawkę” dopisuje do env profilu `PW_PS5_HIGH_RESERVE_SHIFT=1`, potem `PW_PS5_VIRTUAL_LIMIT=1` (nazwa, którą profil już
ma, zostaje bez zmian; następne uruchomienie ma obie zmienne, w Opcjach runtime widać je i można je usunąć albo ustawić `=0`);
„Nie, nie pytaj ponownie” niczego nie zmienia. Odpowiedź (`ps5pcgl-memfix/1`, `answer=yes|no`, 0600) zapisuje wątek roboczy mostu
(`JOB_MEMORY_FIX`); gra nie jest pytana ponownie, dopóki profil nie zostanie zresetowany (`game_launch_profile_reset` usuwa plik).
Gdy dla zmiennej przesunięcia nie ma wolnego wiersza (5 linii env), nic nie jest zapisane (ENOSPC), ekran mówi, że trzeba zwolnić
wiersz, a następna taka sesja zapyta ponownie. „Zamknij” bez odpowiedzi też nic nie zapisuje. Wyczyszczenie danych gry (profil
z poprawką znika) usuwa też odpowiedź. Diagnostyka `runtime.stage 906`:
1 zapytano, 2 odpowiedź już jest, 3 runtime bez Wine 1266, 4 zmienna nazwana, 5 runtime nieczytelny, 6 odmowa w logu, ale sesja
nie była krótka (albo jej czasy nieznane), 10 Tak, 11 Nie; błąd = errno —
nigdy nazwa gry ani adresy z wiersza. Domyślne włączenie dla wszystkich gier dopiero po kolejnych grach bez regresji.

### Automatyczne zmiany po sesji (1.4.5)

Po przekazaniu przez launcher gry aplikacja może zapisać inny plik uruchomieniowy, argumenty i katalog roboczy. W grze Epic
zapisuje także, czy przekazany program używa argumentów sklepu. Wartości jednorazowe są usuwane z zapisywanych argumentów.
Ekran wyniku dostaje kody faktycznie zapisanych zmian i pokazuje ich stałe etykiety po nieudanej sesji.
„Ostatnio grane”, ocena zgodności i przyczyna zakończenia sesji służą do wyświetlania informacji o grze.

Przy starcie aplikacja może przywrócić wykryty plik, argumenty i katalog, jeśli zapisane nadpisanie wskazuje pomocnika
i znacznik przekazania wskazuje ten sam plik. Gdy znacznika brakuje, aplikacja przywraca tylko wykryty plik i wymaga
wszystkich trzech nadpisań oraz znanej nazwy programu zgłaszającego awarie. Wybór pomocnika w edytorze jest zapisywany
obok profilu w `<stem>.exe.bin` i ma pierwszeństwo. Jeśli zapis naprawy się nie powiedzie, bieżący start używa wykrytego
pliku.

Prefiks, rejestr, redystrybucje i wybór grafiki są przygotowywane przed startem. Program przekazywany przez launcher jest
znany dopiero po jego uruchomieniu. Poprawka pamięci wymaga odpowiedzi gracza i ma własne pytanie na ekranie wyniku.
Przebieg opisuje [Uruchamianie gier](GAME_LAUNCH.md). Próby są w `GAME_LAUNCH_VERIFICATION.md`.

### Rekord binarny v1–v11 (`<katalog profili>/steam-<appid>.bin`)

Little endian. Nagłówek: `"PS5GPRF\0"` @0, u32 wersja (1–11) @8, u32 rozmiar całkowity @12, u32 app id @16,
u32 CRC-32 (zlib) bajtów 0–19 i 24–końca @20. Treść @24: u32 `overrides`; bajty `arch, graphics,
input_mode, preset, mouse_stick, deadzone, favorite, compat, reason, drm, detected_valid` @28–38, bajt @39:
v1 — wypełnienie `0`, v2 — `ddraw` (0/1);
u16 `mouse_speed` @40; 17 × u16 przycisków @42; 8 × u16 gałek @76; u64 `last_played` @92; od @100 napisy
(u16 długość + bajty, bez NUL): `executable, arguments, working_dir, unwrapped, compat_note`; potem
`detected`: 8 bajtów (`arch, graphics, drm, compat, reason, wariant, confidence, role`), u32 importy,
u32 app id nakładki, napisy `executable, arguments, working_dir, note`. **v3** dopisuje po wykryciu blok opcji runtime:
u16 `desktop_width`, u16 `desktop_height`, bajty `scaling, view, show_fps, cpu, thread_scheduling, shared_input,
fast_clock, env_count` (≤ 5), potem `env_count` napisów `NAZWA=WARTOŚĆ` (u16 długość + bajty). **v4** dopisuje po bloku
opcji runtime (zawsze obecnym w v4, także domyślnym: 12 bajtów zer) bajt `cloud_off` (0/1). **v5** dopisuje bajt
`steam_mode` (0–2; zapisywany tylko przy wyborze gracza, `cloud_off` jest wtedy zawsze obecny). **v6** dopisuje bajt
`wine_debug` (0–2; zapisywany tylko przy włączonym logu Wine, `cloud_off` i `steam_mode` są wtedy zawsze obecne). **v7**
dopisuje bajty `trigger_deadzone` (0–50) i `rumble` (0–100) i zmienia znaczenie bajtu `deadzone` @33: 0–50, 0 = strefa
gry/runtime (bez linii `stick_deadzone`). Zapisywany tylko, gdy któraś z trzech wartości odbiega od 0/0/100. Odczyt
v1–v6: `deadzone` 20 (dawna domyślna, nigdy niestosowana) → 0, powyżej 50 → 50 (powyżej 90 nadal `EINVAL`),
`trigger_deadzone` 0, `rumble` 100. Maksymalnie 4096 B
**v8** dopisuje bajt `language` (0–30; zapisywany tylko przy nadpisaniu języka gry, bajty v4–v7 są wtedy zawsze
obecne); v1–v7 czytane jako 0 („Domyślny”). **v9** (2026-10-29, runtime `0.2.0-ps5steam.5`, [GAME_PAD.md](GAME_PAD.md) §7)
dopisuje 5 bajtów: `trigger_rumble` (0–100), `trigger_resistance` (0–100), `light_bar` (`GAME_LIGHT_*` 0–7),
`input_switch` (0/1), `switch_preset` (`GAME_SWITCH_PRESET_*` 0–2), a bajt `show_fps` bloku opcji runtime może mieć 2
(„Nakładka wydajności: Rozszerzona”, `GAME_FPS_EXTENDED`). Zapisywany tylko, gdy któreś z nich odbiega od 0; v1–v8
czytane jako 0, a `show_fps` = 2 w rekordzie v3–v8 to błąd (`EINVAL`, starszy build też by go odrzucił).
Od 2026-10-30 przełączanie w grze jest zawsze włączone: bajt `input_switch` zostaje (odczyt i zapis bez zmian, start gry
go nie czyta), a sam `switch_preset` ≠ 0 też wymaga v9. **v10** (2026-10-30) dopisuje napis `wine_channels` (u16 długość
+ bajty, 1–95 znaków `[a-z0-9_+\-,]`) — zapisywany tylko przy ustawionej liście (bajty v4–v9 są wtedy zawsze obecne);
v1–v9 czytane jako pusta lista; pusty napis albo niedozwolony znak w v10 → `EINVAL`. Starsza aplikacja odrzuca rekord
v10 (`ENOTSUP`, profil tylko do odczytu) — przed wycofaniem aplikacji usunąć własne kanały.
**v11** (2026-10-30, runtime `0.2.0-ps5steam.6`, możliwość `mouse_wheel`, [GAME_PAD.md](GAME_PAD.md) §8) ma układ v10,
ale napis `wine_channels` jest zawsze obecny i może być pusty (u16 długość 0). Słowa przypisań (17 przycisków @42, 8 gałek
@76) mogą mieć wartości `0x103`–`0x108` (`GAME_BIND_MOUSE_X1`, `_X2`, `_WHEEL_UP`, `_WHEEL_DOWN`, `_WHEEL_LEFT`,
`_WHEEL_RIGHT`). Rekord v11 jest zapisywany tylko, gdy choć jedno przypisanie ma taką wartość (bajty v4–v9 są wtedy zawsze
obecne); bez nich zapis zostaje przy najniższej wersji jak dotąd (v1–v10). Rekord v1–v10 z którymś z tych słów to błąd
(`EINVAL`) — tak samo odrzuciłby go starszy build. **Skutki wycofania aplikacji:** starsza aplikacja (np. `14d66c40c5c0`)
czyta rekord v11 jako nowszy (`ENOTSUP`, `profile.stage 4`, profil tylko do odczytu, start tej gry odmówiony z komunikatem
o uszkodzonym albo nowszym profilu, edytor proponuje „Przywróć domyślne”) — przed wycofaniem aplikacji usunąć w nowej
przypisania myszy `.6` (profil wraca do v10 lub niższej). Dotyczy to tylko gier z takimi przypisaniami.
Przy `show_fps` = 2 lista `env` ma najwyżej 4 zmienne i bez `DXVK_HUD`/`GALLIUM_HUD` (jedna linia jest dla HUD-a DXVK). (największy możliwy profil v4 — wszystkie napisy, 5 zmiennych po 143 B i przełącznik Cloud — ma 3379 B; test `encode 9 5`).

Dekodowanie odrzuca (`EINVAL`) każdy błąd sumy, długości, wypełnienia, wartości spoza zakresu, ścieżkę
nieznormalizowaną, `exe` bez `.exe`, niepoprawny UTF-8, znaki sterujące; wersja > 11 → `ENOTSUP`; v1–v10 ze słowem przypisania `0x103`–`0x108` → `EINVAL`; v10 odrzuca pustą albo niepoprawną listę kanałów; v9 odrzuca wartości spoza zakresów i brak bajtów; v8 odrzuca `language` > 30 i brak bajtu; v4 odrzuca `cloud_off` > 1 i brak bajtu, v5 `steam_mode` > 2, v6 `wine_debug` > 2, v7 strefy > 50 i `rumble` > 100; v3 odrzuca też zmienne środowiska niezgodne z regułami runtime i wartości spoza zakresu.

Zgodność wersji (jak `ui-prefs.bin`): zapis wybiera **najniższą** wersję, która mieści profil — v1, dopóki
`ddraw` i opcje runtime są domyślne (starsze buildy dalej czytają i zapisują plik), v2 z `ddraw = WINE` przy domyślnych
opcjach runtime, v3 dopiero gdy któraś opcja runtime różni się od domyślnej, **v4 tylko przy wyłączonej synchronizacji Steam
Cloud** (włączona — domyślna — nigdy nie podnosi wersji; starszy build traktuje rekord v4 jak każdy nowszy: nie nadpisze go i nie
uruchomi tej gry, dopóki gracz nie włączy synchronizacji z powrotem albo profil nie zostanie usunięty) (starszy build traktuje rekord v2/v3 jak
nowszą wersję: nie nadpisze go i nie uruchomi tej gry, dopóki profil nie wróci do wartości domyślnych w nowym buildzie
albo nie zostanie usunięty). Wybory pliku, parametrów i katalogu roboczego nie podnoszą wersji (pola i bity są w v1).
Rekordy v1 i v2 wczytują się bez zmian (`ddraw = GAME` w v1, opcje runtime domyślne).

**v13** (od 1.2.0, runtime `.23`): układ v12 + bajt `children` (0/1, „Procesy pomocnicze”); bajt `graphics` @29 może mieć 5
(`wined3d`) albo 6 (`2d`), a `detected.graphics` nadal najwyżej 4. Zapisywany tylko, gdy `graphics` > 4 albo `children` = 1;
v1–v12 czytane jako `children` 0, a `graphics` 5/6 w rekordzie v1–v12 to błąd (`EINVAL`). Starsza aplikacja (1.1.x) czyta rekord v13
jako nowszy (`ENOTSUP`, profil tylko do odczytu) — przed wycofaniem aplikacji wybrać inną grafikę i wyłączyć procesy pomocnicze.

**v14** (od 1.2.0, runtime `.23`): układ v13 + bajt `dxvk` (0 albo 3, „DXVK”). Zapisywany tylko, gdy `dxvk` = 3 (v14 z zerem, 1, 2
albo 4+ to błąd `EINVAL`); v1–v13 czytane jako 0. Aplikacja 1.1.x czyta rekord v14 jako nowszy — przed wycofaniem wybrać „Domyślny”.

### Triggery i light bar w grze (1.4.5, runtime `.39`)

Bez zmiany rekordu i plików profilu (wycofanie do 1.4.4 niczego nie traci). „Triggery: wibracja” i „Triggery: opór”
(rekord v9, 10–100 % co 10) to emulacja triggerów adaptacyjnych w trybie Xbox od runtime `.5`; od runtime `.39` (fork 0117)
efekt znika na czas menu w grze i wraca po nim, a pad, który wraca (ponowne połączenie, menu systemu), dostaje go ponownie
razem z kolorem light bara. „Light bar: Jak konsola” przy włączonym „Podświetlenie pada” (Ustawienia → Ogólne) oznacza kolor
okładki gry z menu aplikacji (linia `light_bar` w `.profile`, tylko z `ds_extras`); własny kolor profilu ma pierwszeństwo.
Szczegóły, przepływ i diagnostyka: [GAME_PAD.md](GAME_PAD.md) §9.

### Magazyn

- `game_profile_store_open(store, katalog)` tworzy katalog (0700) i otwiera go przez `PrivateStore`
  z blokadą `profiles.lock`; zapis atomowy (`*.tmp` → `rename`, `fsync`, odczyt kontrolny).
- `game_profile_load`: `0` wczytano, `1` brak (zwraca wartości domyślne), `-1` (`EINVAL` uszkodzony lub
  innej aplikacji, `ENOTSUP` nowsza wersja).
- `game_profile_save`: nie nadpisuje rekordu nowszej wersji (`ENOTSUP`) ani rekordu większego niż
  4096 B (`EFBIG` — nie wiemy, czyj jest; usunięcie tylko jawne przez `game_profile_remove`).
  Uszkodzony rekord bieżącej wersji wolno nadpisać.
- Brak wyliczania katalogu (celowo): `opendir/readdir/closedir` nie są eksportowane przez natywny shim
  libc (`third_party/native-app/runtime/api-surface.txt`). Listę gier daje skan instalacji (WP-A).

### Diagnostyka `profile.stage`

| `result` | Etap | `error` |
| --- | --- | --- |
| 1 | wczytano | 0 |
| 2 | brak profilu (domyślny) | 0 |
| 3 | rekord uszkodzony / niebezpieczny | `errno` |
| 4 | rekord nowszej wersji lub za duży | `ENOTSUP` / `EFBIG` |
| 5 | zapisano | 0 |
| 6 | zapis nieudany | `errno` |
| 7 | wykrycie zastosowane | `compat × 16 + reason` (≤ 54) |
| 7 | (z `game_launch`, każdy start) sygnały pada | ≥ 128: maska [GAME_PAD.md](GAME_PAD.md) §4 + 64 (tryb `dualsense`) + 128 |
| 8 | usunięto | 0 |
| 9 | (1.4.4) nie udało się usunąć `<stem>.y.bin` — zapis albo reset profilu się udał, plik nieużywany | `errno` |
| 10 | (1.4.5) nie udało się zapisać końcowego `<stem>.y.bin` — zostaje plik oczekujący (gra nadal Wyłączone), zapis się udał | `errno` |
| 11 | (1.4.5) nie udało się usunąć `<stem>.d.bin` — zapis profilu się udał, plik nieużywany | `errno` |
| 12 | (1.4.6) nie udało się usunąć `<stem>.h.bin`. Zapis lub reset profilu się udał, aplikacja pomija stary plik | `errno` |
| 21–31 | polecenie „Moje presety” (20 + `GAME_PRESET_CMD_*`, [GAME_PRESETS.md](GAME_PRESETS.md) §7) | `errno` albo 0 |
| 33 | aktualizacja presetu zapisała gry | liczba gier |
| 34 | gra odłączona od presetu po własnej zmianie | 0 |

### Moje presety (noc 2026-11-15, L3)

Nazwane presety ustawień gry (grafika, sterowanie, opcje runtime, chmura, emulacja Steam, log Wine, dodatki pada, „Język
gry”) w `<prywatny korzeń>/presets/presets.bin`; gry używające presetu dostają każdą jego aktualizację do swojego profilu
(format profilu v1–v11 bez zmian). Eksport/import do plików `.ps5pcgl`. Opis: [GAME_PRESETS.md](GAME_PRESETS.md).

### Pliki konfiguracyjne

W **Profilu gry → Pliki konfiguracyjne** wybierz plik, a potem wiersz. Krzyżyk otwiera klawiaturę, trójkąt
dodaje wiersz poniżej zaznaczenia (lub pierwszy w pustym pliku), kwadrat prosi o potwierdzenie usunięcia.
**Zapisz** na klawiaturze od razu zapisuje plik. Kółko anuluje wpisywanie. L2 i R2 przewijają po osiem pozycji.
Options wyszukuje tekst do 64 bajtów od następnego wiersza, bez rozróżniania wielkości liter ASCII. Po ostatnim
wierszu szukanie wraca na początek. Ponowne zatwierdzenie tego samego tekstu znajduje kolejne wystąpienie.

- Lista obejmuje `.ini`, `.cfg`, `.txt` i `.conf` z folderu instalacji oraz z `drive_c/users/<user>/Documents`,
  `drive_c/users/<user>/Saved Games` i `drive_c/users/<user>/AppData` w prefiksie tej gry. Pliki o nazwach
  sugerujących ustawienia trafiają na początek. Skan pomija dowiązania, ukryte pliki, dane aplikacji, rejestr
  i znane ustawienia emulatorów. Limity to 8192 wpisy instalacji i 4096 w prefiksie, do 8 poziomów podfolderów,
  ścieżka względna do 383 bajtów i 128 wyników.
- Plik może mieć do 64 KiB i 4096 wierszy. Klawiatura mieści 511 bajtów UTF-8. Dłuższy wiersz nie trafia
  do klawiatury, pozostałe można edytować. Obsługiwane są UTF-8 z BOM lub bez niego oraz UTF-16LE z BOM
  (bez BOM tylko przy rozpoznawalnym układzie bajtów ASCII). W starszych plikach 8-bitowych edytuj ASCII.
  Podgląd pokazuje wyższe bajty jako Latin-1, a zapis wymaga zachowania ich kolejności. Edytor odrzuca dane
  binarne i nieobsługiwane kodowania. Zachowuje bajty poza zmianą, w tym BOM, odstępy, zakończenia wierszy
  i brak końcowego znaku nowego wiersza. Przy wstawianiu używa lokalnego zakończenia, domyślnie CRLF.
  Jeśli zmiana zostawiłaby na końcu pusty wiersz i dodała końcowy znak nowego wiersza, edytor jej odmówi.
  Przy usuwaniu ostatniego wiersza najpierw usuń poprzedzający go pusty wiersz.
- Przed pierwszą zmianą aplikacja zachowuje oryginał w prywatnym katalogu `config-backups/`.
  **L1** przywraca poprzednią wersję, **R1** oryginał. Obie operacje wymagają potwierdzenia i zachowują
  bieżący plik jako poprzednią wersję. Kopie dotyczą danej gry, folderu źródłowego i ścieżki względnej.
  Edytor nie zmienia formatu rekordu profilu.
- Zamknij grę i poczekaj na zakończenie operacji na plikach. Zadania wykonuje wątek `ui-io`, który na czas
  operacji rezerwuje kolejkę i wyklucza zapisy przez sieć. Pliku tylko do odczytu nie można zmienić.
  Zapis wymaga sprawdzonej kopii i porównania pliku na dysku z otwartą wersją. W razie konfliktu otwórz plik
  ponownie. Aplikacja zapisuje plik tymczasowy w tym samym katalogu, odczytuje go kontrolnie i podmienia atomowo.

**„Sprawdź pliki” i aktualizacje.** Jeśli manifest instalacji obejmuje edytowany plik, weryfikacja może uznać
zmianę za uszkodzenie i pobrać oryginalną wersję. Aktualizacja również może zastąpić plik. Aplikacja nie nakłada
ponownie Twoich zmian. Te operacje nie naprawiają plików z folderów użytkownika w prefiksie, ale może je zmienić
gra lub synchronizacja zapisów. Jeśli gra pozwala wybrać, użyj ustawień użytkownika.

## 3. Decyzje

- Ścieżki w profilu są względne wobec katalogu gry (`/`); WP-F zamienia je na `Z:\…` (prospero-win).
- Kopia bez SteamStub leży obok oryginału (`*.ps5steam.exe`); profil wskazuje ją w `unwrapped`,
  a o jej użyciu decyduje launcher po ponownej kontroli licencji.
- Tryb sterowania zmienia się automatycznie tylko według ostrożnej reguły z §2 (stare gry DirectDraw/D3D8
  albo DirectInput bez importów grafiki, bez XInput); XInput bywa ładowany dynamicznie, więc sam brak
  importu XInput nie wystarcza. Wybór gracza (bit `INPUT`) nigdy nie jest zmieniany.
- DirectDraw (`ddraw`) nie jest wykrywane — to przełącznik do prób na konsoli (wrapper gry kontra ddraw Wine).
- (2026-10-25, „Profil gry”) Domyślny pad wybierany **per gra**: DualSense tylko dla gier z natywną obsługą DualSense
  (SDL2/SDL3, libScePad, Unity Input System, Rewired), bo w `mode = dualsense` XInput nie widzi pada; reszta — pad Xbox.
  Wynik wykrycia widać w edytorze („Automatycznie: …”) i zawsze można go zmienić.
- (2026-10-27, runtime `.4`) Domyślny pad: DualSense tylko przy znaczniku treści albo z listy znanych gier (Trine 2 →
  zawsze Xbox). Strojenie pada w rekordzie v7 (`deadzone`, `trigger_deadzone`, `rumble`; nazwy i zakresy Playdena).
  D3D12: wykrycie także z Agility SDK i nazwy `d3d12.dll` w exe; bez VKD3D gra ze starszym Direct3D przechodzi na DXVK
  zamiast odmowy ([GAME_LAUNCH.md](GAME_LAUNCH.md) krok 8). Testy: `test_dualsense_default_needs_real_support_and_trine_2_keeps_the_xbox_pad`,
  `test_version_7_record_carries_pad_tuning_and_reads_the_old_dead_zone_default_as_none` (`tests/test_game_profile.py`),
  `test_content_markers_ascii_utf16_case_and_block_boundaries` (`tests/test_pe_image.py`),
  `test_trine_2_old_sdl2_and_bare_input_libraries_keep_the_xbox_pad`, `test_direct3d_12_path_with_vkd3d_and_fallback_without_it`,
  `test_pad_tuning_reaches_a_runtime_04_profile`, `test_media_and_dotnet_registry_reach_existing_prefixes_once`
  (`tests/test_game_launch.py`).
- (2026-10-25) Opcje runtime (rekord v3) tylko z kluczami przypiętego parsera v0.2.0 (`[display]`, `[runtime]`,
  `[debug] env`) — bez możliwości runtime; `cpu` generator emituje tylko dla gier 32-bitowych.
- (2026-10-25) Parametry: limit edytora 511 bajtów (pole profilu ma 512 B z NUL; generator i parser dopuszczają 512) —
  zmiana pola na 513 B zepsułaby odczyt rekordów w starszych buildach.
- (2026-10-26) „Emulacja Steam” (rekord v5, ostatni wiersz huba „Profil gry”, ←/→ albo ✕, □ = Automatycznie; hub
  przewija się jak „Opcje runtime”, 9 wierszy): tryb steamclient dla DiRT Rally. Przy okazji: edytor zapisywał
  „Synchronizację Steam Cloud” tylko w pamięci — `merge_edit` (`game_launch.c`) nie przenosił `cloud_off` do zapisanego
  rekordu; teraz przenosi `cloud_off` i `steam_mode` (test `test_signature_checking_game_runs_with_the_steamclient…`).
- (2026-10-26) „Log diagnostyczny Wine” (rekord v6, wiersz „Opcje runtime” przed zmiennymi środowiska — 14 wierszy):
  krok 4 planu nocnego. Rozpoznanie: tytuł prospero-win **od v0.2.0** ma klucz `[debug] winedebug` (`pw_game_profile.c`
  `debug_field`, `native/wine64_main.c`: `extra[0]` = `WINEDEBUG`, rekord telemetrii `PW_WINE64 winedebug=`), nietknięty
  przez łatki forka — sprawdzone w drzewie tytułu `ad9fb02` (v0.2.0 + 0001–0005) i w vendorowanym parserze. Łatka runtime
  i wersja `0.2.0-ps5steam.4` nie są więc potrzebne; możliwość `wine_debug` aplikacja przyjmuje dla każdej wersji
  runtime `0.2.0` / `0.2.0-*` (`runtime_version_capabilities`), a inny runtime musi ją zadeklarować w manifeście.
  Testy: `test_version_6_record_carries_the_wine_diagnostic_log_level`, `test_wine_diagnostic_log_levels_are_valid_wine_channel_lists`
  (`tests/test_game_profile.py`), `test_wine_debug_is_written_only_for_the_capability_and_both_parsers_take_it`,
  `test_wine_debug_capability_follows_the_runtime_version_or_its_declaration` (`tests/test_runtime_prospero.py`),
  `test_wine_diagnostic_log_reaches_the_profile_only_for_a_runtime_with_wine_debug` (`tests/test_game_launch.py`),
  scenariusz 73 `tests/app_shell_harness.c`, `ui_bridge_harness` 2741, widoki `game-profile-wine-debug(-unsupported)`.
- (2026-10-25) „Synchronizacja Steam Cloud” (rekord v4, wiersz huba „Profil gry”, ←/→ albo ✕): wyłączenie pomija oba
  kroki Cloud uruchomienia; opis i komunikaty ekranów w [STEAM_CLOUD.md](STEAM_CLOUD.md). Test
  `tests/test_game_profile.py::test_version_4_record_carries_the_cloud_switch_and_default_on_keeps_the_lower_versions`.

## Steam Online 1.5.0

[Steam Online](STEAM_ONLINE.md) zapisuje tryb, widoczność i zgodę dla kafelka PS5 oddzielnie dla każdego konta i gry. Domyślnie gra działa offline. Import profilu i kopie ustawień nie przenoszą tych wyborów. Start online używa oryginalnego EXE i Steam API. Pomocnik zajmuje cztery wpisy środowiska. CEG wymaga piątego, `PW_DEBUG_REGS=1`. Usuń sprzeczne wpisy przed uruchomieniem. Gra zachowuje prefiks i zapisy.
