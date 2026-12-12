# Runtime `0.2.0-ps5steam.15` — poprawki gier z PC5 i Playdena

[English version](en/RUNTIME_15.md)

Stan: 2026-11-03, **wdrożony na konsolę** (HTTP: 1950 plików wysłanych, 2293 bez zmian) z aplikacją 1.0.13 / `6fab424b4910`; czeka na próby R1–R11. Wcześniej `0.2.0-ps5steam.14`
([RUNTIME_14.md](RUNTIME_14.md)). Rozpoznanie: przegląd PC5 v2.2.2 (`bornaradusin/PC5`, seria 0001–0117, ok. 95 łatek Wine)
i runtime’u Playdena (`leolobato/prospero-win` `7cccb5d`, kit 0.18) względem naszej serii; poprzednie rozpoznanie:
research/RUNTIME_PEERS_2026-10-27.md.

| Łatka forka | Co |
| --- | --- |
| 0042 | 60 łatek Wine (1001–1060) z PC5 i Playdena, bez zmian treści (autorstwo zachowane, w każdej linia „Ported … from …”); `tools/build_wine_ps5.sh` przebudowuje moduły PE, które zmieniają |
| 0043 | tytuł ustawia każdej grze `OPENSSL_ia32cap=:~0x20000000` (OpenSSL 1.0.2–1.0.2k w grach UE 4.13–4.21 pada na procesorze z instrukcjami SHA), jak Proton (PC5 0025) |
| 0044 | tytuł startuje z najnowszego `/mnt/sandbox/PPSA99995_<NNN>` z jego `eboot.bin` zamiast zawsze `_000` (Playden `c290606`: gry startowały raz, potem do restartu konsoli „runtime not at”) |
| 0045 | pad odpowiada na okienko gry i okno startowe: krzyżyk i krzyżak idą też jako „klawisze okna dialogowego” (Enter, strzałki; strona tytułu z PC5 0013, typ wejścia 5, bo 4 to kółko myszy) + Wine **1062** (PC5 0911 + 0979 na naszym `ps5drv.c`: tylko do okna dialogowego lub okna startowego Nixxes, Spider-Man Remastered); Wine **1061** (PC5 0994 na naszym `fd.c`: zaparkowany plik, któremu exFAT na USB nadał nowy numer, jest przyjmowany po nazwie, zamiast `STATUS_FILE_DELETED`) |
| 0046 | gra dostaje `WM_DEVICECHANGE`, gdy pad się łączy lub rozłącza: licznik w zlewie tytułu (`pw_wine_pad_changes`) + Wine **1063** (Playden 0984, upstream #734, na naszym `ps5drv.c`); gra UE4 nie odnajdywała pada po ponownym połączeniu |
| 0047 | ochrona podstron: przy stronach hosta 16 KiB strona 4 KiB ustawiona jako tylko do odczytu lub niedostępna obok zapisywalnej pozostawała zapisywalna — Wine **1064–1065** (PC5 0974/0975, upstream #718/#739) i **1066–1068** (późniejsze poprawki Playdena 0987–0989: „gorąca” strona hosta zachowuje sumę uprawnień — Darkwood 5 fps; brak zgłoszeń obok strony kodu — Slay the Spire 2; zapisy samego jądra przechodzą — `ReadFile`/`ERROR_NOACCESS`; gorący zapis zgłaszany tylko z `PW_SUBPAGE_REPORT=1`); emulatory rekompilujące kod (DuckStation) |
| 0048 | dźwięk z ponad 8 kanałami: mikser przyjmuje każdą pozycję głośnika Windows i składa głośniki wysokościowe do bocznych (dźwięk przestrzenny 7.1.4, CRIWARE; PC5 0039); `wineps5` podaje ścieżkę urządzenia HD Audio (test systemu Splinter Cell: Conviction; PC5 0063); `wineps5.prx` odtąd z naszej budowy; test hosta `test_pw_audio_mix` |
| 0049 | launcher gry przekazuje grę: Wine **1069–1071** (PC5 0923/0931/0995) — przy `PW_HANDOFF` (plik) i `PW_HANDOFF_DIR` (folder gry) program Windows z tego folderu uruchomiony przez inny (nie pomocniczy: zgłaszanie awarii, instalatory, aktualizatory, ustawienia, CEF) trafia do pliku (ścieżka, wiersz poleceń, folder roboczy), a proces się kończy; **1072** (nasza): `PW_HANDOFF_DIR` może być ścieżką uniksową (env profilu nie przyjmuje ukośnika wstecznego). Aplikacja robi z przekazanego programu plik startowy (§3) |
| 0050 | pad dla gier, które czytają go przez DirectInput lub wywołania joysticka winmm albo Windows.Gaming.Input: Wine **1073** (PC5 0477: Gamepad i RawGameController WGI czytane przez bibliotekę uniksową xinput — wejście Unity, Deep Rock Galactic Survivor), **1074** (PC5 0926: pady 0–3, gdy tytuł trzyma więcej graczy, `pw_wine_pad_at`; nasz trzyma pad 0, do którego łatka wraca), **1075** (PC5 0927: joystick DirectInput tak, jak Windows pokazuje pad Xbox 360, ścieżka `IG_`, winmm przez DirectInput), **1076** (PC5 0933: wpis jako urządzenie XInput — Batman: Arkham Knight). Publikowany jest tylko podłączony pad (tryb xinput); tryby klawiatury i dualsense bez zmian. Budowane `dinput`, `dinput8`, `windows.gaming.input` (`PE_MODULES`) |

Komponent: **OpenAL Soft 1.25.2** (LGPL-2.1+, wydanie `openal-soft-1.25.2-bin.zip`, sumy w `UPSTREAM.json` `components.openal_soft`) —
`OpenAL32.dll` w szablonie (`system32` x64, `syswow64` x86); istniejące prefiksy dostają go przy zmianie wersji (pliki
`drive_c/windows`). Wine nie ma `openal32`: gra, która go importuje i nie dostarcza, kończyła się `c0000135` (Playden `7a9640a`).
Własna kopia gry obok programu ma pierwszeństwo.

Komponent: **DXVK 2.6.2-prospero3** (`mpereiraesaa/dxvk` `4228f2e`, Zlib) z łatkami DXVK z PC5 **0001–0006** (współdzielenie
tekstur między d3d9 i d3d11 w procesie, współdzielona powierzchnia render target do próbkowania, filtr komunikatów okna
pomijający okno, którego już nie ma, budżet pamięci wideo zgodny z `dxgi.maxDeviceMemory` — `DXVK_CONFIG` aplikacji (§3),
współdzielone tekstury urządzenia wideo), zbudowany przez `scripts/runtime04_pe.py dxvk-build` (MinGW GCC 13.2, meson 1.3.2; dwie
budowy bajt w bajt identyczne): `d3d8`, `d3d9`, `d3d10core`, `d3d11`, `dxgi` (x64 `system32`, x86 `syswow64`) **zastępują** w szablonie
pliki prospero2 (`UPSTREAM.json` `components.dxvk`, łatki w `third_party/prospero-win/patches/dxvk/`).

RADV: **`libvulkan.prx` budowany ze źródeł** zamiast tego z wydania (rewizja PS5_Mesa nieznana), tak jak w PC5 v2.2.2:
`mpereiraesaa/PS5_Vulkan` `8aee3af` (jego `tools/setup-native-dependencies.sh`, `tools/build-radv.sh release`), przypięta tam
`mpereiraesaa/PS5_Mesa` `01d7057` z łatkami **RADV 0001–0008** z PC5 nałożonymi jako jeden commit (`3244c92`, stałe nazwy i daty),
linkowany przez `tools/link_radv_prx.sh` forka (`build_wine_ps5.sh --radv`). Łatki: obraz nowszego okna przejmuje ekran (0003: menu gier
Clickteam Fusion — Chronicles of the Wolf, Aggelos 2: czarny ekran z muzyką), ale tylko okna zakrywającego właściciela (0005: okno filmu
Blade & Sword), a starsze okno odbiera ekran porzuconemu (0007: zmiana rozdzielczości w Ruined King); długi ciąg znaczników czasu jest
dzielony (0006: Marvel's Spider-Man Remastered tracił urządzenie po oknie startowym); `PW_PC5_STRETCH=1` (0001), `PW_PC5_HIGH_REFRESH`
(0004/0008: wyjście 120 Hz, gdy tytuł je deklaruje, albo `=1` — wiersz `[debug] env` profilu) i licznik zajętości GPU (0002, dla
nakładki) jak w PC5. `scripts/runtime_build.py radv` (obraz `ps5steam-radv`, wolumin `ps5steam-pc5-radv`; archiwum `fe9e297b…`,
przebudowa daje to samo); `UPSTREAM.json` `wine_ps5.radv`, łatki w `third_party/prospero-win/patches/radv/`.

Zink: **`win/mesa-zink` (`opengl32.dll`, `libgallium_wgl.dll`, obie architektury) z PS5_Mesa Playdena `4778ff0`** zamiast `e4607ef`
z wydania: kontekst zniszczony przed opróżnieniem końca klatki nie trzyma już swojego łańcucha wymiany (Balatro i inne gry LÖVE;
leolobato/prospero-win `46a3203`). Budowany własnym `tools/build_mesa_zink.sh` forka (prospero-win v0.2.0, kopia w
`docker/zink/tools/`) ze zmienionym tylko commitem Mesy, jak przepis Playdena; llvm-mingw 20260922 (przypięty SHA-256), linux/amd64:
`scripts/runtime_build.py zink`; `UPSTREAM.json` `components.zink` (pakiet zastępuje cztery pliki wydania).

Nowa możliwość w manifeście: **`amd_ags`** (Wine 1045: własna biblioteka `amd_ags_x64.dll`).

## 1. Łatki Wine 1001–1060

Każda łatka w swoim opisie podaje grę i objaw (np. 1025/1027 Far Cry: start bez awarii — flaga zadania zagnieżdżonego,
emulacja SGDT/SIDT; 1046 gry Source: zakleszczenie przy rejestracji klas; 1033 Godot 4: format pikseli z natywnym `opengl32`;
1045 amd_ags_x64: Spider-Man Remastered i TLOU II widzą sterownik; 1004 xlive: gry GFWL offline). Jedyna zmiana treści: **1012** (4 GiB dla programów 32-bitowych) domyślnie
działa jak Windows — tylko obraz z flagą „large address aware”; `PW_LARGE_ADDRESS_AWARE=1` w profilu daje 4 GiB każdemu
(PC5 domyślnie dawał wszystkim i wyłączał w ustawieniu „Auto”).

| Nasz nr | Źródło | Temat |
| --- | --- | --- |
| 1001 | PC5 0480 | xaudio2: Keep an effect alive while a voice holds it. |
| 1002 | PC5 0481 | xaudio2: Calls on a destroyed voice do nothing. |
| 1003 | PC5 0486 | kernelbase: The computer name without wineboot. |
| 1004 | PC5 0906 | xlive: Games for Windows - LIVE offline, so the games made for it start. |
| 1005 | PC5 0907 | d3d9: A 2D texture keeps its width, height and locked level 0 data where Microsoft's d3d9 does. |
| 1006 | PC5 0912 | kernelbase: Report where an unhandled crash happened. |
| 1007 | PC5 0913 | kernelbase: Find the drives without a mount manager. |
| 1008 | PC5 0915 | ntdll: Wait for a thread alert without a descriptor on PS5. |
| 1009 | PC5 0917 | ntdll: a FreeBSD machine without a battery is on mains power |
| 1010 | PC5 0918 | ntdll: on PS5, a process whose image is missing is not found |
| 1011 | PC5 0920 | dxcore: a GPU adapter has the graphics and compute attributes |
| 1012 | PC5 0921 | ntdll: Give a 32-bit program 4 GiB of address space on PS5. |
| 1013 | PC5 0924 | kernelbase: Report a crash before the program's own crash handler takes it. |
| 1014 | PC5 0925 | musl: Compute in SSE2 on i386, whatever the x87's precision. |
| 1015 | PC5 0928 | ntdll: Repair the FS base of 32-bit code that loaded FS again on PS5. |
| 1016 | PC5 0929 | ntdll, krnl386: No LDT on PS5, so no 16-bit kernel. |
| 1017 | PC5 0932 | win32u: Centre the part of the desktop a PS5 display mode covers. |
| 1018 | PC5 0934 | nsi: Answer with a loopback interface where the PS5 title has no nsiproxy. |
| 1019 | PC5 0935 | ntdll: Do the %fs: MOV of 32-bit code whose FS base repair didn't take on PS5. |
| 1020 | PC5 0936 | ntdll: List a directory by its NT name when the server keeps no Unix name for it on PS5. |
| 1021 | PC5 0937 | win32u: Allocate memory a program asks to share as ordinary memory when the PS5 can't export it. |
| 1022 | PC5 0938 | ntdll: Log which step refuses a directory listing on PS5. |
| 1023 | PC5 0939 | kernelbase: The crash report names a C++ exception and shows the code at the fault. |
| 1024 | PC5 0940 | ntdll: Make the missing parents of a folder made in a user's folders on PS5. |
| 1025 | PC5 0941 | ntdll: Clear the nested-task flag a program set when a return to it faults on PS5. |
| 1026 | PC5 0943 | ntdll: Look a name up in a root directory by its name when its descriptor can't be used on PS5. |
| 1027 | PC5 0944 | ntdll: Emulate the descriptor-table instructions UMIP refuses on PS5. |
| 1028 | PC5 0945 | ntdll: PS5: read ahead for small reads. |
| 1029 | PC5 0948 | ntdll: PS5: gather small writes. |
| 1030 | PC5 0953 | wow64: PS5: a 32-bit allocation stays below the process's limit. |
| 1031 | PC5 0954 | server: PS5: resolve an opened file's directory once. |
| 1032 | PC5 0955 | ntdll: PS5: keep the directories a process resolved, and do not ask a file system's case. |
| 1033 | PC5 0956 | gdi32: keep a window's pixel format with a native opengl32 |
| 1034 | PC5 0958 | ntdll: Honor WINE_CPU_TOPOLOGY's processor count. |
| 1035 | PC5 0959 | vkd3d-shader/fx: Implement pass assignment for fx_2_0 |
| 1036 | PC5 0960 | vkd3d-shader/fx: Write sampler state initializers for fx_2_0. |
| 1037 | PC5 0961 | vkd3d-shader/fx: Accept TRUE and FALSE for any fx_2_0 state. |
| 1038 | PC5 0962 | vkd3d-shader/fx: Write NULL shader and texture states for fx_2_0. |
| 1039 | PC5 0963 | vkd3d-shader/hlsl: Compile ps_1_x effect shaders as ps_2_0. |
| 1040 | PC5 0965 | win32u: Don't post a pixel format to the PS5's desktop. |
| 1041 | PC5 0971 | kernelbase: Do not start a debugger in a PS5 title. |
| 1042 | PC5 0973 | win32u: PS5: show a mode-sized window where it is. |
| 1043 | PC5 0976 | ntdll: PS5: boolean socket options read back as 1. |
| 1044 | PC5 0977 | win32u: the cursor clip stays inside the virtual screen. |
| 1045 | PC5 0978 | amd_ags_x64: AMD's GPU services library, so AMD-sponsored games see a driver. |
| 1046 | PC5 0981 | win32u: Register the builtin classes without waiting on another thread. |
| 1047 | PC5 0982 | d3dx11: Shader resource views from a file, memory or a resource. |
| 1048 | PC5 0983 | ntdll: Name the occupant of a refused reservation on PS5. |
| 1049 | PC5 0985 | ntdll: Serve Wine's own DLLs missing from a PS5 prefix's system32. |
| 1050 | PC5 0986 | ntdll: PS5: list Wine's DLLs in a prefix's system32, and copy one in before a game changes it. |
| 1051 | PC5 0987 | nsi: PS5: list a wired adapter with its cable out beside the loopback interface. |
| 1052 | PC5 0988 | kernelbase: PS5: do the work of fxc.exe, the shader compiler a game starts, in its own process. |
| 1053 | PC5 0989 | ntdll: PS5: keep the process memory counts for a second. |
| 1054 | PC5 0990 | kernelbase: PS5: the shader compiler's listing in Microsoft's syntax. |
| 1055 | PC5 0991 | ntdll: Leave room after a large heap block. |
| 1056 | PC5 0996 | server: PS5: open an absolute unix name that comes with a root folder. |
| 1057 | PC5 0997 | kernelbase: PS5: the shader compiler's def values without an exponent, and vs_1_x shaders it can't compile as vs_2_0. |
| 1058 | PC5 0998 | ntdll: PS5: a wait on an event or a semaphore spins briefly before it blocks. |
| 1059 | Playden 0998 | win32u: Keep the video memory size within 32 bits. |
| 1060 | Playden 0482 | rtworkq: Release cleanup groups with queues. |

Moduły przebudowywane dodatkowo (PE, obie architektury): `kernelbase`, `d3d9`, `dxcore`, `nsi`, `d3dx11_43`, `gdi32`, `wined3d`
(zawiera vkd3d-shader: efekty `fx_2_0`), `rtworkq`, biblioteki C, które linkują musl (`crtdll`, `msvcr70`–`msvcr120`, `msvcrt`,
`msvcrtd`, `ucrtbase`), nowe `amd_ags_x64`, `xlive`; `wow64` (x86_64). Moduły, których prefiks nie ma w `system32`
(`xlive`, `amd_ags_x64`), Wine podaje z katalogu runtime’u (1049/1050 „serve Wine's own DLLs missing from system32”).

## 2. Czego nie przenieśliśmy (i dlaczego)

| PC5 / Playden | Powód |
| --- | --- |
| Playden 0994/0996/0997 (przekazanie przez LoadExec) | ten sam cel co PC5 0923/0931/0995 (przeniesione, fork 0049) — grę uruchamia ponownie nasza aplikacja |
| strona tytułu PC5 dla 4 graczy (PC5 0033: pady innych zalogowanych użytkowników), Playden 0951–0954, 0966, 0990–0992 (pady HID, tryb DualShock 4) | wymagają, by tytuł otwierał pady innych użytkowników i magistralę HID (winebus/hidclass/ntoskrnl w tytule); Wine 1073–1076 (fork 0050) już przyjmują pady 1–3, gdy tytuł je da |
| PC5 0908, 0922, 0930, 0942, 0992, 0999, 0980 | `ps5drv.c` (ekran ładowania, klawisze okien dialogowych, klawiatura, kursor) — nie nakładają się na nasze 0921/0998/1000; część to funkcje interfejsu PC5 |
| PC5 0914, 0916 | już pokryte: nasz `virtual_get_system_info` podaje budżet pamięci tytułu (`__wine_ps5_memory_budget`), a obszar wysoki do 512 GiB daje upstream 0982/0604 |
| Playden 0986 | wcześniejszy wariant ochrony podstron, kolidujący z PC5 0974 (fork 0047 bierze PC5 0974/0975 + późniejsze 0987–0989 Playdena, które naprawiły regresje Darkwood/Slay the Spire 2) |
| PC5 0946/0947, Playden 0983 | odświeżanie 120 Hz — wymaga kodu tytułu i trybu wyjścia wideo (osobny etap) |
| PC5 0116/0949 | wyjście 5.1/7.1 na konsolę (układ głośników) — wymaga kodu tytułu dla wielokanałowego portu `sceAudioOut`; gry dostają już do 7.1.4 złożone do stereo (0048) |
| PC5 0972 | FAudio — mamy 26.10 (0922) |
| Playden 0145/0170 | nazwy względem katalogu — to samo naprawiają przeniesione 1020/1026 (PC5 0936/0943) |
| upstream #698 | **Korekta 2026-11-16:** #698 (`2ccffbbd`) to nie Mesa Zink, tylko opróżnianie oczekujących flipów VideoOut przed `LoadExec` (`pw_videoout_quiesce`) — w `.15` nieprzeniesione, przeniesione w runtime `.21` jako fork 0060 ([RUNTIME_21.md](RUNTIME_21.md)). Zink dla tytułu to osobno Zink Playdena (`4778ff0`, akapit o Zinku). (RADV 0001–0008 i DXVK 0001–0006: przeniesione, wyżej) |

## 3. Zmiany w aplikacji (1.0.12+, bez runtime’u lub z możliwością)

- `ActiveComputerName` w prefiksie (Minion Masters) — [GAME_LAUNCH.md](GAME_LAUNCH.md) krok 7.
- `DXVK_CONFIG=dxgi.maxDeviceMemory=4096` dla gier przez DXVK, chyba że profil ma własne `DXVK_CONFIG` (PC5 2.1.2: gry
  wyczerpywały pamięć konsoli teksturami na 8 GiB).
- `dll_overrides … amd_ags_x64=b`, gdy obok programu jest `amd_ags_x64.dll`, a runtime ma możliwość `amd_ags` (jak Proton).
  Od aplikacji 1.2.3: gdy gry 64-bit nie ma takiego pliku i exe go nie importuje — `amd_ags_x64=d` (jak w Windows, gdzie AGS daje tylko gra;
  kopia Wine bez zasobu wersji ładowała samą siebie w `agsGetVersionNumber` aż do przepełnienia stosu — Blade of Darkness, bgfx).
- Limit sterty GC `System.GC.HeapHardLimit` = 2 GiB w `*.runtimeconfig.json` obok `coreclr.dll` (.NET 7+, Slay the Spire 2;
  Playden `dotnet_heap.cpp`) — `runtime.stage 867`.
- Sekcja `Registry` z `installscript*.vdf` gry do `system.reg` prefiksu (od 1.0.20 także w skryptach Steama zakończonych blokiem
  `"kvsignatures"` — wcześniej cały taki skrypt był odrzucany: The Witcher EE bez `InstallFolder`) (wartości `string`/`dword` z `HKLM\Software`, w obu
  widokach rejestru, `%INSTALLDIR%` = folder gry; Fallout: New Vegas; Playden `install_script.cpp`) — `runtime.stage 868`.
- Przekazanie gry przez launcher (fork 0049): profil dostaje `PW_HANDOFF=<prefiks>/.ps5steam-handoff` i `PW_HANDOFF_DIR=<folder gry>`
  (gdy wolne są dwa wiersze `[debug] env`; folder trafia też do `<prefiks>/.ps5steam-handoff-dir`). Po sesji przekazany program
  (w folderze gry, `.exe`) staje się plikiem startowym profilu, z wyrazami wiersza poleceń po nazwie programu i jego folderem
  roboczym (nadpisania, więc edytor je pokazuje); plik znika; program spoza folderu gry jest odrzucany — `runtime.stage 869`
  (1 przyjęty), `runtime.failed 869`. Starsze runtime’y ignorują zmienne.
- `MESA_EXTENSION_MAX_YEAR=2003` dla programu OpenGL zbudowanego przed 2006 (znacznik czasu COFF): gry ery Quake III kopiowały
  listę rozszerzeń do stałego bufora i przepełniały go dzisiejszą (Return to Castle Wolfenstein; Playden `game_probe`), chyba
  że profil ustawia zmienną sam.

## 4. Próby na PS5

- R1. Regresja: Fahrenheit, Detroit, Trine 2, CMS 2015 startują i działają jak na `.14`.
- R2. HZD: czy z `amd_ags_x64=b` (aplikacja 1.0.13) widać intro/menu? (gra ma własne `amd_ags_x64.dll`)
- R3. Minion Masters (1.0.12) — start bez awarii w `GameAssembly.dll`.
- R4. Log: `PW_WINE64 sandbox app0=/mnt/sandbox/PPSA99995_000/app0 found=1`; drugi start gry bez restartu konsoli.
- R5. Gra 32-bit z flagą LAA i bez — log `wine-ps5: a 32-bit program without the large-address flag: 2 GiB …`.
- R6. Gra z własnym launcherem (np. okno startowe Qt/.NET uruchamiające grę): pierwszy start kończy się po launcherze,
  `runtime.stage 869`, plikiem startowym profilu jest gra; drugi start od razu do gry.
- R7. DXVK prospero3: gra D3D9/D3D11 (Fahrenheit, Trine 2) jak na `.14`; log podaje `2.6.2-prospero3-ps5steam.1`.
- R8. Gra z dźwiękiem przestrzennym 7.1.4 (CRIWARE) ma dźwięk; test dźwięku Splinter Cell: Conviction przechodzi.
- R9. Emulator rekompilujący kod (DuckStation) — bez starego kodu; Darkwood i Slay the Spire 2 bez regresji.
- R10. RADV ze źródeł: każda gra jak na `.14` (DXVK, VKD3D, OpenGL/Zink); menu gry Clickteam Fusion jest widoczne; Spider-Man
  Remastered przechodzi okno startowe.
- R11. Gra tylko z DirectInput (starszy tytuł z menu joysticka) i gra z Windows.Gaming.Input (wejście Unity, Deep Rock Galactic
  Survivor) widzą pad w trybie xinput; w trybie klawiatury nic nie dubluje klawiszy.

## 5. Artefakty i wycofanie

Sumy: §6 (po budowie). Wycofanie do `.14`:
```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.14/UPSTREAM-0.2.0-ps5steam.14.json
```

## 6. Sumy

| Plik | SHA-256 | Uwagi |
| --- | --- | --- |
| łatka `0042-…-ported-from-PC5-and-Playden-Wine.patch` | `838cb8ba9f26b2fff5069c7a2033dae1855c924162591ab002ba1941ba16d142` | Wine 1001–1060 + `PE_MODULES` |
| łatka `0043-…-OpenSSL-s-SHA-code-off.patch` | `692a699771fa310050809a384707076105c17a7165fa99f2214d8a8ea5fa8b5a` | tytuł |
| łatka `0044-…-sandbox-the-console-gave-fro.patch` | `11be3ec204f62271412d9cac5460f41d8971164f3aef7f54e18a6a0d5365a5f0` | tytuł + `test_pw_title_sandbox` |
| łatka `0045-…-pop-up-and-launch-window…patch` | `f92407973e2cef782f5361fe3e54c871a22897acd98c6ad63612ff56a69a2c1f` | Wine 1061, 1062 + strona tytułu (typ wejścia 5) |
| łatka `0046-…-controller…patch` | `a847ca93f7da6373d5f16ddb7da065307319cfe167b441fd11efaa8ce65a8859` | Wine 1063 + `pw_wine_pad_changes` w zlewie |
| łatka `0047-…-protected-pages-that-share-a-host-page-with.patch` | `d21927ca19510bce1530a44e78ed365990f20f9c14e2dc8d7c3cb106497798b5` | Wine 1064–1068 |
| łatka `0048-…-sound-with-more-than-8-channels-and-the-spe.patch` | `ca16e0bfc7098e8955f7869269b432e39f46325cc4eca7691ee44969a4e629cb` | mikser tytułu + `wineps5` + `test_pw_audio_mix` |
| łatka `0049-…-a-game-s-launcher-hands-its-game-over-Wine-.patch` | `9a420a9fefc4b77745782812d7a0daa31539821a240d92f0b6e6a2b9387d5ba9` | Wine 1069–1072 |
| łatka `0050-…-the-controller-for-DirectInput-winmm-and-Wi.patch` | `320f2077af4e2cfd445b1aa10bbbffd82dba09c1c1202f7a8a9dd1c7fb725685` | Wine 1073–1076 + `PE_MODULES` |
| `eboot.bin` | `01c0d640fa59751e8dae508f9affeecce429c348345e6483593cf0b0b7dfe475` | fork 0042–0050
| `x86_64-unix/ntdll.prx` | `68e315093a646942395d8344921998390f94ac082e537cc1480dc2c88429b099` | 831 122 B; Wine 1064–1072 |
| `x86_64-unix/wineserver.prx` | `b080d3a5755cea0c3537286f925d89fb7a55f6f032cf7e5bcf04a9e0993deec2` | 786 267 B |
| `x86_64-unix/wineps5.prx` | `e146cbd3f60e3955bd435f4202c1c4cfe74dcc508c211d45c769d5eed13153be` | 44 787 B; od `.15` z naszej budowy (fork 0048) |
| `x86_64-unix/xinput1_3.prx` | `0bef39ac1c9e8e3ebfc71ac1627d6f153e2fba6ffa870b6f5f118252c3710552` | 8870 B; Wine 1074 |
| `x86_64-unix/libvulkan.prx` | `db02416e13ffe7b73cfa6a87648e20cf4d6bd5fe7e00f773d5619408691e7212` | 24 717 532 B; RADV PS5_Mesa `3244c92` (01d7057 + PC5 RADV 0001–0008) |
| `win/mesa-zink/*` | x64 `opengl32.dll` `92f79497…`, `libgallium_wgl.dll` `df67770d…`; x86 `74f79842…`, `342b79b1…` | PS5_Mesa `4778ff0` |
| pakiet `ps5steam-runtime-0.2.0-ps5steam.15.zip` | `43ef0ac733b389ab9d972fadedc006a9b41841c3aaebcfdbe9390b467895728e` | 291 468 326 B, 2385 plików; manifest `725eb8723fa2e4185dea11759938c6de520f16c938d0f6aa12a252e834fd97b0` |
| szablon `ps5steam-template-0.2.0-ps5steam.15.zip` | `65921be4b9b235e17efcb420d5a90bcb05ab4ec843d84a868ba9f4909fec00b6` | zawartość `.14` + `OpenAL32.dll` + DXVK prospero3 zamiast prospero2 (10 DLL): 1920 plików |

Seria Wine: 186 łatek, `c79711c511347f4383f2a1ff451120c7669a08d396665ba8806ded543966063d` (173 przed forkiem 0047–0050); 88 modułów w pakiecie (zmienione lub nowe
względem `.14`: nowe `wineps5.prx`, `libvulkan.prx`, `dinput`, `dinput8`, `windows.gaming.input`, sumy w `UPSTREAM.json` `wine_ps5.modules_sha256`). Budowa: seria zmienia `configure` (nowe `xlive`,
`amd_ags_x64`), więc `docker/runtime/build-wine-ps5.sh` za każdym razem buduje od pustego drzewa (przyrostowa budowa
psuła `config.h`); sprawdzenie „host-effect” porównuje pliki, których `unifdef` nie czyta (`configure`, `.spec`), wprost.
Testy hosta: `test_runtime15`, `test_runtime14/13/12/11/10`, `test_runtime_build` (piny `.15`), `test_runtime_deploy`,
`test_runtime_prospero` — **175/175 OK** (1 pominięty); aplikacja: `test_game_launch` (nowy test AGS + DXVK),
`test_dotnet_heap`, `test_vc_redist`, Epic-only — 118 OK. Po forku 0047–0049 i DXVK prospero3 (przebudowa 2026-11-03): runtime’owe
`test_runtime15/14/13/12/11/10`, `test_runtime_build`, `test_runtime_deploy`, `test_runtime06` — **143/143 OK** (1 pominięty); `test_game_launch`
69/69 (przekazanie gry, reguły silników).
