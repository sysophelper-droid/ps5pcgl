# Runtime `0.2.0-ps5steam.23` — projekty pokrewne, sekcje B i C (PEERS 2026-11-16, poz. 25–40)

[English version](en/RUNTIME_23.md)

Stan: 2026-11-17 (**tylko host**, konsola wyłączona; aplikacja 1.2.0). Wcześniej: `0.2.0-ps5steam.22`
([RUNTIME_22.md](RUNTIME_22.md)); próby na konsoli: RUNTIME_23_VERIFICATION.md. Źródło pozycji:
research/PEERS_2026-11-16.md (B poz. 25–35, C poz. 36–40); przebieg nocy:
NIGHT_PLAN_2026-11-16_BC.md; dokument poranny: MORNING_2026-11-17_PEERS_BC.md.

Zasady nocy (decyzja użytkownika): zmiany ryzykowne dla wszystkich gier są **za przełącznikiem, domyślnie wyłączone** (włączane
z profilu gry przez `[debug] env`), poprawki błędów **domyślnie włączone** z drogą powrotu. Każda przeniesiona łatka zachowuje autora
źródła i linię „Ported … from …” (LGPL-2.1+ dla Wine/tytułu, MIT dla Mesa, Zlib dla DXVK). Kod aplikacji Playdena (GPL-3.0-only) był
tylko pomysłem — reguły aplikacji napisano od nowa. Nic z tego nie działało jeszcze na PS5.

## Zestawienie

| Łatka | Poz. | Źródło | Co |
| --- | --- | --- | --- |
| fork **0074** — Wine **1122–1123** | 27 | PC5 Wine 0904, 1003 (bornaradusin) + nasze | renderer Vulkan wined3d: tylny bufor 16-bit przez łańcuch B8G8R8A8, rysowanie do przedniego bufora pokazywane; tytuł przyjmuje `[debug] env WINE_D3D_CONFIG` (możliwość `wine_d3d_config`, bit 30) |
| fork **0075–0077** | 29 | leolobato/prospero-win `ab6fc6e`, `74fa4b0`, `993297a` (Leonardo Lobato) | tłumacz x86 (32-bit): AAM/AAD/AAA/AAS/DAA/DAS, pamięć bloków od nowa przy 16 wycofanych blokach jednego adresu (kod samomodyfikujący — filmy Fallouta), `PUSH/POP m16` (Need for Speed III) |
| fork **0078–0079** | 29 | nasze | testy (pseudokod SDM, porównanie z i386), `PW_WOW_RETIRED_FLUSH` w `wowprospero.prx` (droga powrotu) |
| fork **0080** — Wine **1126–1128** | 30 | Playden Wine 1021 (`1922abe`, `bd2da43`), 1019 (`17ab677`); MihawkOS 2091 | **pożyczki deskryptorów** do zamknięcia i parkowanie plików zablokowanych (naprawia utratę danych naszego 0993/0994 — §1); obserwacja wielu katalogów i kqueue za `PW_DIR_WATCH=1` |
| fork **0081** — Wine **1132–1134** | 31 | MihawkOS 2454, 1172, 2405 + 2432 | wstrzymany wątek nie staje w blokadach Wine (`PW_SAFE_SUSPEND=1`), kontekst wątku wstrzymanego w powrocie z syscalla (domyślnie), sufit priorytetów Windows poniżej tytułu (`PW_THREAD_PRIORITY_CEILING`) |
| fork **0082** | 32 | PC5 0124, 0125 (bornaradusin) | tytuł: klawiatury USB 0–3, kolejność naciśnięcia i puszczenia w jednej paczce |
| fork **0083** — Wine **1137–1140** | 32 | upstream PR #746, PC5 Wine 1014, po MihawkOS 2480 | `MapVirtualKeyEx` dla kodów > 0xff; WGI `ArcadeStick`/`FlightStick` (+ `prefix-wgi.reg`); pad Xbox także jako HID gamepad Windows za `PW_XINPUT_HID=1` |
| fork **0084** — Wine **1142–1144** | 34 (częściowo) | nasze (pomysł: Playden Wine 1003/1008, 7tg/sahin 0480) | tablice sieciowe z `sceNetCtlGetInfo` (adapter, adres, trasy, DNS) za `PW_REAL_NETTABLES=1`; powiadomienia o zmianach (1143) domyślnie; tytuł: `native/pw_netctl_ps5.c` |
| fork **0085** — Wine **1147–1148** | 35 | Playden 0995 | kursor przy krawędzi kadru; okna w kolejności Z, odsłonięte odmalowane (`PW_WINDOW_ORDER=0` wraca) |
| fork **0086** — Wine **1150** | C36 | Playden Wine 0976 (lpw `5234b4b`) | małe anonimowe sekcje w pamięci bezpośredniej zamiast obiektów shm (`PW_SMALL_SECTIONS=1`) |
| fork **0087** — Wine **1175–1186** | C40 (filmy, częściowo) | MihawkOS/GE 2011, 2024, 2025, 2029, 2035, 2039, 2043, 2044, 2054, 2058, 2059, 2064 | amstream + opróżnianie dekodera (Trails in the Sky), filtr Colour quartz (+4 sekcje `prefix-media.reg`), skompresowane strumienie ASF w qasf, odwrócone wiersze (Ys: Memories of Celceta), wyciek rtworkq i zakleszczenie `MFShutdown`, mfmediaengine (AVPro), pakiety MP4 do odrzucenia (Grandia HD) |
| fork **0088** — Wine **1155–1159** | C39 P1 | Playden Wine 1011–1015 (leolobato/prospero-win `3c436a8`), MihawkOS 2300 | procesy pomocnicze na serwerze tytułu — tylko z `PW_CHILDREN=1` |
| fork **0089** — Wine **1160–1162** + `native/child/pw_child.c` | C39 P2/P3 | PC5 Wine 1000 (bornaradusin), pomysł MihawkOS 0929 | programy uruchamiane przez grę jako osobne procesy przez **elfldr** i `pw_child.elf` (lista dozwolonych), zdalne kończenie, liczenie fd/sekcji/pamięci ponad procesami, limit 4 (1–6); możliwość `child_processes` (bit 29) |
| fork **0090** | 30 (reszta) | Playden `tests/wine_written_files.c` (`1922abe`), `tests/wine_directory_watch.c` (`17ab677`) (Leonardo Lobato) | testy zgodności Wine na hoście (Wine hosta z serwerem i ntdll tej serii); `tools/build_host_wine.sh` stawia każdy nagłówek `pw_*.h` serii — nic wysyłanego się nie zmienia |
| fork **0091** — Wine **1187** | 34 (reszta, częściowo) | nasze (wzory `nsiproxy.sys` z Wine) | z `PW_REAL_NETTABLES=1` tablice TCP/UDP (`NSI_TCP_*`, `NSI_UDP_ENDPOINT`) wymieniają gniazda gry z wineserwera; statystyki dalej `ERROR_NOT_FOUND`; tytuł: sonda sysctl (2 linie logu) |
| fork **0092** — Wine **1191–1193** | C40 (reszta, częściowo) | GE-Proton `reader.c` przez MihawkOS 2002/2009/2055/2063 (GloriousEggroll, atty303, Mihawk), MihawkOS 2017 (Proton GE Team) | **`PW_MEDIA_GE=1`**: czytnik źródeł Media Foundation GE-Proton (odtworzony bajt w bajt, `reader_ge.c`) i czasy klatek VC-1/WMV3 z częstotliwości klatek (Deadly Premonition) |
| fork **0093** | C39 P4 (mechanizm) | nasze (pomysł `steam-host` Playdena, bez kodu) | pomocnik z profilu (`PW_HELPER`, `PW_HELPER_READY`) startowany przed grą — tylko z `PW_CHILDREN=1`; aplikacja zachowuje te wiersze tylko obok `PW_CHILDREN=1` |
| RADV **0013** | 25 | PC5 RADV 0009 (bornaradusin) | kopie, czyszczenia, resety i bariery też dzielą długi strumień poleceń (`RADV_PS5_SPLIT_TRANSFERS=0` wraca) |
| RADV **0014**, **0015** | 26 | PC5 RADV 0010, 0012 | nowsze mniejsze okno dostaje nigdy niepokazywany swapchain (prezentacje taktowane odświeżaniem — nasze), okno filmu przejmuje ekran, gdy właściciel stoi 0,5 s (`RADV_PS5_HIDDEN_SWAPCHAIN=0`, `RADV_PS5_MOVIE_TAKEOVER=0`) |
| Zink `zink/0001` | 28 | PC5 `a291400` `patches/zink/0002` (bornaradusin) | WGL `ChoosePixelFormat` wybiera tylko formaty, które przyjmie `SetPixelFormat` (Alone in the Dark: The New Nightmare); DLL Zinka powtarzalne bit w bit (`--no-insert-timestamp`) |
| DXVK 3.1.1 `dxvk3/0001–0019` | C37 | doitsujin/dxvk v3.1.1 + prospero3 (Manuel Pereira), lavavex/nfs-blackbox-ps5, nasze DXVK 0001–0007 | **obok tytułu** (`<tytuł>/dxvk3/{x64,x86}`), **opcja per gra** (możliwość `dxvk3`, bit 31); szablon zostaje przy DXVK 2.6.2 |
| `prefix-wgi.reg`, `prefix-media.reg` | 32, C40 | PC5 Wine 1014 (skrypt rejestracji), MihawkOS 2058 | klasy WGI (4 sekcje) w `system.reg` szablonu i obok tytułu; `prefix-media.reg` 64 → 68 sekcji (Color Space Converter) |
| aplikacja 1.2.0 | 24 (reszta), 27, 33, 38, 39 P0, 40 (dane) | pomysły PC5, Playdena, MihawkOS, umu-protonfixes (BSD-2) — napisane od nowa | tryby WineD3D, przepisy RE3 Seamless HD / Baldur's Gate II / HoMM IV, Steam Input i gbe dla kopii lokalnych, MSI/WiX Burn, pośrednik `libcef.dll`, tabela poprawek gier, reguła OpenGL — §0.4 |

Pozycje **już obecne** (bez łatki, z dowodem w notatkach grup): backend Vulkan wined3d budowany i wysyłany od wydania (27);
umieszczenie `no3d` i układ d3d9 RE3 (PC5 0973/0907) = nasze Wine 1042 i 1005 (27); Playden 0968 (kursor pod trybem wyświetlania,
35c) — nasza granica w prawdziwych pikselach (1017); MihawkOS 2008/2009/2022 = Wine 1117–1119 z `.21`, 2062 w samym Wine (C40);
PC5 Zink 0001 jest w Zinku Playdena `4778ff0` (28). Zarezerwowane, nieużyte: Wine 1124–1125, 1129–1131, 1135–1136, 1141,
1145–1146, 1149, 1151–1154, 1163–1174, 1188–1190, 1194, 1197–1199 (Wine 1187 i 1191–1193 dołożone
2026-11-17 — §4.1).

**Liczby:** seria Wine **271** łatek (229 z `.22` + 42), SHA-256 `8bdad88492b2b424258e63b194e6b4e3e92e5d7ac08b14fb1b9a514ebe0a0bb8`;
łatki forka 0001–0093 (92 pliki; numeru 0009 nie ma od początku); RADV 0001–0015, archiwum
`546a024309ca241e2dab727b6a8f38dc688c346099fda5696c5ba75a39edac54`; Zink `4778ff0` + `zink/0001` = rewizja `e80806494bab`; DXVK
2.6.2-prospero3-ps5steam.2 (szablon, bez zmian) i **3.1.1-ps5steam.1** (19 łatek, obok tytułu); VKD3D-Proton bez zmian. Manifest:
**29 możliwości** (`.22` + `wine_d3d_config`, `dxvk3`, `child_processes`; dołożenie bez nowego bitu). Moduły Wine: 31 zmienionych i 7 nowych w `ship`
(`wowprospero.prx`, `amstream`, `qasf`, `mfmediaengine` ×2 — wydanie v0.2.0 je ma, teraz z naszej budowy).

## 0. Kontrakt aplikacja ↔ runtime

Jak od `.19`: starszy tytuł **odrzuca cały profil** z nieznaną nazwą `[debug] env` spoza rodzin `PW_ DXVK_ MESA_ GALLIUM_ ZINK_ RADV_
VK_ VKD3D_` (+ `LC_ALL`, od `.23` `WINE_D3D_CONFIG`), więc aplikacja pisze nowe nazwy spoza rodzin **tylko przy możliwości
z manifestu**. Wszystkie nowe przełączniki `.23` są w rodzinie `PW_`/`RADV_` — starszy runtime je przyjmuje i ignoruje. Limity bez
zmian: 5 wierszy env, nazwa ≤ 47 znaków, wartość ≤ 95.

### 0.1 Możliwości

| Bit | Nazwa | Łatka | Co aplikacja robi |
| --- | --- | --- | --- |
| 29 | `child_processes` | fork 0089 (Wine 1160–1162, `pw_child.elf`) | opcja profilu „Procesy pomocnicze” (rekord v13) → `[debug] env PW_CHILDREN=1`; gra NW.js/CEF nie dostaje wtedy słów jednego procesu |
| 30 | `wine_d3d_config` | fork 0074 | tryby „WineD3D na Vulkanie” (`renderer=vulkan`) i „Tylko 2D” (`renderer=no3d`), 32-bit z `VideoMemorySize=2048`; przepisy RE3 Seamless HD, Baldur's Gate II, HoMM IV |
| 31 | `dxvk3` | `components.dxvk3` | wiersz „DXVK” w „Opcje runtime” (rekord v14): `Domyślny (2.6.2)` / `3.1.1 (test)`; `src/dxvk_select.c` kopiuje DLL 3.1.1 do prefiksu i oddaje 2.6.2 |

**Słowo możliwości jest pełne (bity 0–31).** Następna możliwość wymaga drugiego słowa w aplikacji (`runtime_prospero.h`) — z tego
powodu `prefix-wgi.reg` nie ma bitu: aplikacja scala plik, gdy leży obok `prefix-media.reg` (brak pliku = nic).
Bez tych możliwości (runtime `.22` i starsze) aplikacja 1.2.0 nie pisze `WINE_D3D_CONFIG` ani `PW_CHILDREN` (własne wiersze profilu
też są pomijane), a wybór DXVK 3.1.1 jest ignorowany (znacznik z `.23` przywraca 2.6.2).

### 0.2 Przełączniki środowiska

Każdy czytany raz na proces; linia logu tylko przy wartości innej niż domyślna. Ustawiane przez `[debug] env` w profilu gry
(„Zmienna środowiska”) albo dane `game_fixes` (poz. 40).

| Zmienna | Domyślnie | Czyta | Kto ustawia | Powrót / uwagi |
| --- | --- | --- | --- | --- |
| `WINE_D3D_CONFIG` | brak | tytuł (fork 0074) → wined3d | aplikacja przy `wine_d3d_config` (tryby 5/6, przepisy); gracz | `renderer=vulkan\|gl\|no3d`, `VideoMemorySize=256..16384`, `csmt=0\|1`, ≤ 3 pozycje, każda raz; inaczej cały profil odrzucony |
| `PW_CHILDREN` | wył. | tytuł + ntdll (Wine 1155–1162) | aplikacja przy `child_processes` i opcji „Procesy pomocnicze” | dokładnie `1`; bez niego zachowanie `.22` (test `Runtime23Children`) |
| `PW_CHILDREN_MAX` | 4 | tytuł (`pw_children_budget.h`) | gracz | 1–6 dzieci naraz; 64 starty na sesję |
| `PW_SMALL_SECTIONS` | wył. | ntdll + wineserver (1150) | aplikacja dla gier NW.js/CEF; gracz | dokładnie `1`; nigdy razem z `PW_CHILDREN=1` (aplikacja tego pilnuje) |
| `PW_SAFE_SUSPEND` | strażnik wył., cofnięcie wł. | ntdll (1132, 1133) | aplikacja dla NW.js/CEF (`=1`); gracz | `1` strażnik + cofnięcie; `0` oba wyłączone (powrót z poprawki 1133) |
| `PW_THREAD_PRIORITY_CEILING` | wył. | wineserver (1134) | gracz | `1` (podłoga 767) albo `701`–`767`; wygrywa z `WINE_PS5_SCHED` |
| `PW_XINPUT_HID` | wył. | xinput1_3, loader ntdll, dinput (1139, 1140) | gracz / `game_fixes` | dokładnie `1`; `PW_DUALSENSE=1` ma pierwszeństwo |
| `PW_REAL_NETTABLES` | brak: 1143 wł., 1142/1144/1187 wył. | nsi, iphlpapi, tytuł | gracz / `game_fixes` (Blur, gry RE Engine, Slay the Spire) | `1` tablice + DNS z konsoli, tablice TCP/UDP z gniazd gry (1187), sonda sysctl tytułu; `0` = wszystko jak `.22` (także 1143) |
| `PW_DIR_WATCH` | wył. | wineserver (1127, 1128) | gracz | `1` (Project Zomboid, gry Java z WatchService) |
| `PW_POLL_BUDGET_US` | 1000 | wineserver (1127) | gracz | µs na takt odpytywania, tylko z `PW_DIR_WATCH=1` |
| `PW_FD_LOANS` | wł. | wineserver + ntdll (1126) | gracz | `0` = 100 ms łaski 0993 jak w `.22` |
| `PW_PARK_LOCKED` | wł. | wineserver (1126) | gracz | `0` = blokady hosta, pliki zablokowane trzymają fd |
| `PW_WINDOW_ORDER` | wł. | win32u ps5drv (1148) | gracz | wartość zaczynająca się od `0` = kompozycja `.22` (1147 bez przełącznika) |
| `PW_WOW_RETIRED_FLUSH` | 16 | `wowprospero.prx` (fork 0079) | gracz | `0` = nigdy od nowa (`.22`), `2`–`65536` = próg |
| `RADV_PS5_SPLIT_TRANSFERS` | wł. | RADV 0013 (`libvulkan.prx`) | gracz | `0` = podział tylko jak w 0006 |
| `RADV_PS5_HIDDEN_SWAPCHAIN` | wł. | RADV 0014 | gracz | `0` = zachowanie `.22`; wyłącza też 0015 |
| `RADV_PS5_MOVIE_TAKEOVER` | wł. | RADV 0015 | gracz | `0` = okno filmu nie przejmuje ekranu |
| `PW_MEDIA_GE` | wył. | mfreadwrite (1192, raz w `DllMain`), winegstreamer Unix (1193) | gracz (`[debug] env`); `game_fixes` go nie ustawia | dokładnie `1`: czytnik źródeł GE-Proton dla każdego czytnika MF i czasy klatek VC-1/WMV3; inaczej czytnik Wine jak dotąd |
| `PW_HELPER` | brak | tytuł (fork 0093) | gracz; aplikacja zostawia tylko obok `PW_CHILDREN=1` | `C:/dir/program.exe` (ukośniki `/`, bez spacji); bez `PW_CHILDREN=1` ignorowany |
| `PW_HELPER_READY` | brak | tytuł (fork 0093) | gracz | `[s:]ścieżka` pod `drive_c`; czekanie 1–120 s (domyślnie 30) na plik `ok`/`failed…`; gra startuje zawsze |

Przełączniki tylko aplikacji (tytuł je ignoruje): `PW_CEF_PROXY=0` (bez pośrednika `libcef.dll`), `PW_GAME_FIXES=0` (bez tabeli
poprawek), `PW_STEAM_INPUT=off|auto|full`, `PW_LOCAL_STEAM=1` (gbe dla kopii lokalnych gier Steam — domyślnie wyłączone); per gra
plik `<gra>/.ps5steam/msi-off` (bez instalacji MSI). Szczegóły: [GAME_PROFILES.md](GAME_PROFILES.md) 2e–2h.

### 0.3 Zmiana nazw: `PW_FD_LOANS`, `PW_PARK_LOCKED`, `PW_POLL_BUDGET_US`

Grupa B30 nazwała drogi powrotu `WINE_PS5_FD_LOANS`, `WINE_PS5_PARK_LOCKED` i `WINE_PS5_POLL_BUDGET_US`. Tytuł przyjmuje z profilu
tylko rodziny `PW_ DXVK_ MESA_ GALLIUM_ ZINK_ RADV_ VK_ VKD3D_` (+ `LC_ALL`, `WINE_D3D_CONFIG`), a nowa nazwa wymagałaby bitu
możliwości, którego już nie ma — integracja zmieniła nazwy na `PW_FD_LOANS`, `PW_PARK_LOCKED` i `PW_POLL_BUDGET_US` (Wine 1126/1127,
`pw_fd_loans.h`, test hosta, `build-wine-ps5.sh`). Dzięki temu każda droga powrotu `.23` działa z profilu gry. Notatki grupy `fd`
i komunikat oryginalnego commita używają starych nazw — obowiązują nowe.

### 0.4 Aplikacja 1.2.0 (poz. 24, 27, 33, 38, 39 P0, 40; opis w dokumentach aplikacji)

- **27 tryby WineD3D** — „WineD3D na Vulkanie” (`graphics` 5) i „Tylko 2D (DirectDraw)” (`graphics` 6), rekord profilu **v13**;
  `runtime.stage 896` ([GAME_PROFILES.md](GAME_PROFILES.md) 2g).
- **24 reszta** — przepisy RE3 Seamless HD (`bio3hd.asi` → WineD3D na Vulkanie), Baldur's Gate II (`BGMain.exe`), HoMM IV (`no3d`);
  `RECIPE_WINED3D` = 128 w `runtime.stage 894`. RotTK XI i A Tear of Vermillion — ręczny wiersz (nazwy plików startowych nieznane).
- **Reguła OpenGL** (próba ARMA: Cold War Assault Remastered, 2026-11-16) — program z importem `OPENGL32` bez Direct3D/DXGI/DirectDraw
  (64- i 32-bit) → OpenGL; Unity ma pierwszeństwo (112 Operator dalej DXVK); `runtime.stage 890` = 11.
- **C36/C31 dla Chromium** — gry NW.js/CEF dostają `PW_SMALL_SECTIONS=1` i `PW_SAFE_SUSPEND=1` (`runtime.stage 897`).
- **C39 P0 pośrednik `libcef.dll`** — `pe_helpers/cef` (x86 + x64), tabela eksportów z prawdziwej DLL przy starcie (`src/cef_proxy.c`),
  CEF < 138 jednoprocesowy, ≥ 138 `renderer-process-limit=1`; `runtime.stage 898`.
- **C39 P4 pomocnik (dołożenie 2026-11-17)** — `src/game_launch.c` zostawia wiersze `PW_HELPER`/`PW_HELPER_READY` tylko obok `PW_CHILDREN=1`
  i tylko w postaci, którą tytuł przyjmie; `runtime.stage 897` bit 128 = zachowane, 256 = odrzucone ([GAME_PROFILES.md](GAME_PROFILES.md)).
- **C38 MSI i WiX Burn** — `src/msi_package.c`, `src/burn_bundle.c`, `src/redist_install.c`: pliki i rejestr pakietów z „Run Process”
  bez uruchamiania instalatora ([MSI_PACKAGE.md](MSI_PACKAGE.md)); `runtime.stage 899`.
- **40 tabela poprawek gier** — `assets/game_fixes.tsv` (90 wierszy, 71 gier z umu-protonfixes `9466f1e` + 7 wierszy
  `PW_REAL_NETTABLES=1`) → `src/game_fixes_data.h`, `src/game_fixes.c`; `runtime.stage 900` ([GAME_PROFILES.md](GAME_PROFILES.md) 2h).
- **C37 DXVK 3.1.1** — §0.1; `runtime.stage 901`.
- **33 Steam Input i kopie lokalne** — `src/steam_input.c` (manifest Steam Input → konfiguracja gbe, `PW_STEAM_INPUT`, domyślnie wył.,
  wbudowane AUTO tylko No Man's Sky 275850); gbe dla kopii lokalnych posiadanych gier Steam (`PW_LOCAL_STEAM=1`);
  `runtime.stage 5106–5113` ([STEAMWORKS_LAYER.md](STEAMWORKS_LAYER.md)).
- **32 WGI** — `prefix-wgi.reg` scalany raz do istniejących prefiksów (`runtime.stage 855` rodzaj 2 = 8/9/10).

## 1. Zmiany zachowania widoczne dla wszystkich gier

- **Zapis plików (B30, Wine 1126)** — każda gra: deskryptor pożyczony kopii jest liczony do zamknięcia, pliki zablokowane parkowane.
  Naprawia potwierdzony przez grupę `fd` błąd 0993/0994 (pozycja pliku z pożyczonej kopii po zaparkowaniu — zapis nadpisywany
  następnym; odtworzone w `tests/test_pw_fd_loans.c`). Zmienia się protokół serwera (961 → 962, nowe żądanie `release_fd_loan`)
  i 66 miejsc zamykania w ntdll. Pierwsza próba na konsoli: zapisy gier (V1). Powrót: `PW_FD_LOANS=0`, `PW_PARK_LOCKED=0`.
- **Okna i kursor (B35, Wine 1147/1148)** — kursor rysowany przy krawędzi kadru, okna składane w kolejności Z, odsłonięte
  odmalowane, widoczny obszar pełnego ekranu przycięty. Możliwe dodatkowe odmalowania w grach, które co klatkę zmieniają kolejność
  kilku okien — `PW_WINDOW_ORDER=0`.
- **RADV (B25/B26)** — długie strumienie kopii/czyszczeń/barier dzielone; nowsze mniejsze okno dostaje ukryty swapchain taktowany
  odświeżaniem 59,94/119,88 Hz (nasza zmiana — obserwować fps Blade & Sword); okno filmu przejmuje ekran po 0,5 s ciszy właściciela.
  Gra prezentująca wolniej niż 2 kl./s obok nowszego mniejszego okna może oddawać ekran tam i z powrotem (`RADV_PS5_MOVIE_TAKEOVER=0`).
- **Wątki (B31, Wine 1133)** — kontekst wątku wstrzymanego w powrocie z syscalla cofany do stanu sprzed syscalla (domyślnie; dotyczy
  CEF i samplerów stosu). Powrót `PW_SAFE_SUSPEND=0`.
- **Tłumacz x86 (B29)** — gry 32-bit przez tłumacz: nowe instrukcje BCD i `PUSH/POP m16`, pamięć bloków od nowa przy 16 wycofanych
  blokach jednego adresu (`retired_flushes=` w raporcie pamięci); powrót `PW_WOW_RETIRED_FLUSH=0`.
- **Wejście (B32)** — `MapVirtualKeyEx` > 0xff jak Windows, klawiatury USB 1–3 obok 0, kolejność naciśnięć w jednej paczce; klasy WGI
  w rejestrze. Touchpad = Back z `.22` bez zmian.
- **Filmy (C40, Wine 1175–1186)** — 12 poprawek Media Foundation/DirectShow dla każdej gry (bez przełącznika).
- **Sieć (B34, Wine 1143)** — żądania powiadomień NSI czekają (`ERROR_IO_PENDING`) zamiast zawodzić; `NotifyIpInterfaceChange`/
  `NotifyRouteChange2` dają powiadomienie początkowe i prawdziwy uchwyt. Powrót `PW_REAL_NETTABLES=0`.
- **Tytuł importuje `libSceNetCtl`** (`sceNetCtlInit`, `sceNetCtlGetInfo`, `PW_DYNAMIC_IMPORTS.txt`) **dla każdej gry** — wywołuje
  je tylko przy `PW_REAL_NETTABLES=1` (precedens 7tg/sahin). Import niesprawdzony na konsoli: pierwszy start dowolnej gry na `.23`
  pokazuje, czy konsola go przyjmuje (V0).
- **Tytuł importuje też `sysctlbyname`** (dołożenie 2026-11-17, fork 0091; `PW_DYNAMIC_IMPORTS.txt` +1) **dla każdej gry** — wywołuje
  go tylko przy `PW_REAL_NETTABLES=1` (sonda); libkernel SDK go eksportuje, MihawkOS i Playden wołają go na PS5. Sprawdza V0.
- **Zink (B28)** — gry OpenGL dostają tylko formaty pikseli, które `SetPixelFormat` przyjmie (wcześniej mógł paść wybór 16-bit).
- **Rejestr** — szablon `.23`: `system.reg` 17190 → 17198 sekcji (WGI ×4, Color Space Converter ×4). Starsze prefiksy: aplikacja scala
  `prefix-wgi.reg` raz (znacznik `wgi`) i ponownie `prefix-media.reg` (znacznik = SHA-256 fragmentu, który się zmienił).
- **Pakiet** — nowe pliki obok tytułu: `dxvk3/{x64,x86}` (10 DLL), `pw_child.elf`, `prefix-wgi.reg`; bez `PW_CHILDREN` i wyboru
  DXVK 3.1.1 nieużywane.

## 2. Logi (tylko liczby, adresy i stałe kody — bez nazw, tokenów, ścieżek gracza)

| Źródło | Linia |
| --- | --- |
| fork 0079 | jedna linia stderr przy `PW_WOW_RETIRED_FLUSH` ≠ domyślnego; raport pamięci bloków z `retired_flushes=` |
| Wine 1126/1127 | jedna linia przy `PW_FD_LOANS=0` / `PW_PARK_LOCKED=0`; spis plików serwera z `lent=`, `locked=`, `loans=`; z `PW_DIR_WATCH=1`: `PW_DIR_WATCH=1`, `directory changes by kqueue and polling`, spis `dirs=N/M` |
| Wine 1132/1133 | `wine-ps5: safe suspend on (PW_SAFE_SUSPEND=1)`; `wine-ps5: the system call return rewind is off (PW_SAFE_SUSPEND=0)` |
| Wine 1134 | `wine-ps5: thread priority ceiling on: Windows threads SCHED_RR 767 to 761 (PW_THREAD_PRIORITY_CEILING)` |
| Wine 1139 | `xinput: PW_XINPUT_HID=1: player 0's Xbox controller is also Windows' HID gamepad` + linia „HID gamepad is there” |
| fork 0082 | `keyboard index=<n> open=<0\|1>` (klawiatury 1–3) |
| fork 0084 / Wine 1142 | tytuł: `PW_WINE64 net netctl init=<kod> status=<kod> fields=0x<bity>` (bez adresów); Wine: `PW_REAL_NETTABLES=1: NSI lists the console's network: a /NN adapter, N routes…` |
| Wine 1148 | `wine-ps5: PW_WINDOW_ORDER=0: windows are composed without their order` |
| Wine 1150 | `wine-ps5: PW_SMALL_SECTIONS=1: small anonymous sections in direct memory` (raz, przy pierwszej sekcji) |
| fork 0091 / Wine 1187 | tytuł (z `PW_REAL_NETTABLES=1`): dwie linie `PW_WINE64 net sysctl …` (rc, errno, rozmiary, liczba rekordów, długość pierwszego — bez treści); Wine: `wine: PW_REAL_NETTABLES=1: NSI table <n> asked for; …` raz na tablicę |
| Wine 1192/1193 | `mfreadwrite: PW_MEDIA_GE=1, GE-Proton's source reader selected`; `winegstreamer: PW_MEDIA_GE=1, VC-1/WMV3 frame times follow the frame rate` |
| fork 0093 | `PW_WINE64 helper parse=<kod> run=<kod> program=<skrót> ready_file=<0\|1> wait_s=<s>`; `PW_HELPER status=<ready\|late\|failed\|no_program\|no_env\|…> program=<skrót> pid=… waited_ms=…`; dziecko `class=helper` |
| fork 0088/0089 | `wine-ps5: PW_CHILDREN=1: helper processes may run on this title's server`; `PW_WINE64 children spawn=1 loader=… loader_bytes=… max_running=4`; `PW_CHILDREN started pid=… program=<skrót> class=…`; `PW_CHILD <pid>: …`; `PW_WINE64 children census why=alive …` (co ~10 s); `PW_CHILDREN ended … how=…`; `PW_CHILDREN stop …`; błąd: `PW_CHILDREN start failed … step=<limit\|slot\|socket\|boot\|elfldr\|send\|accept\|hello\|handover\|held\|ready\|thread>` |
| RADV 0013–0015 | jedna linia stderr przy `=0`; 0014/0015: „never shown”, „takes the display … that stopped presenting”, powrót „inside it” |
| wined3d (1122/1123) | `Using the Vulkan renderer.`, `Disabling 3D support.`; WARN `Failed to present the front buffer` |
| aplikacja | `runtime.stage/failed 855` (WGI rodzaj 2), `890` = 11 (OpenGL), `896` (`WINE_D3D_CONFIG`), `897` (bity przełączników), `898` (CEF), `899` (MSI), `900` (tabela poprawek), `901` (DXVK 3), `5106–5113` (Steam lokalnie, Steam Input) |

Program uruchamiany jako dziecko jest w logu tylko skrótem FNV-1a i klasą (`cef`, `tool`, `installer`), nigdy nazwą.

## 3. Znane ograniczenia i pozycje częściowe

- **B34 częściowo** — po dołożeniu 0091/Wine 1187 (2026-11-17): z `PW_REAL_NETTABLES=1` tablice połączeń TCP/UDP (`NSI_TCP_*`,
  `NSI_UDP_ENDPOINT`) wymieniają **własne gniazda gry** z wineserwera (`get_tcp_connections`/`get_udp_endpoints`, jak `nsiproxy.sys`;
  ≤ 1024 wiersze; błąd serwera = dawna pusta tablica). Działanie sprawdzone tylko z udawanym serwerem (Wine 10 hosta ma inny protokół).
  Statystyki IP/ICMP/TCP/UDP i tablica przedziałów dalej `ERROR_NOT_FOUND` — **celowo bez fikcyjnych zer**; źródło rozstrzygnie sonda
  sysctl tytułu (`PW_WINE64 net sysctl …`, P34c). Jeśli każdy wiersz wychodzi `ESTAB`, `getsockopt(TCP_INFO)` zawodzi w tytule.
  Bez IPv6 w statystykach. 1143 nie zgłasza późniejszych zmian (brak źródła); anulowanie nie budzi wątku już zablokowanego
  w `GetOverlappedResult(…, TRUE)` bez zdarzenia. `WINE_PS5_NETCTL` (IP/MAC) jest widoczne w środowisku gry (nie w logu).
- **C40 częściowo** — po dołożeniu 0092/Wine 1191–1193 (2026-11-17) `PW_MEDIA_GE=1` **działa** (opcja, domyślnie wyłączona): czytnik
  źródeł GE-Proton odtworzony bajt w bajt z bazy Protona `34215c3` + MihawkOS 2002/2009/2055/2063 (`3b55129`) i czasy klatek
  VC-1/WMV3 (część 2017; reguła czasu trwania z opisu 2017, nie heurystyka kodu GE). Sprawdzone tylko na hoście (bez testów zgodności
  mfreadwrite Wine). **Dalej nieprzeniesione:** 2003 (sesja/EVR) i zależne 2030/2034/2056/2057; z 2017 limit kolejki, wątkowy
  `async_reader`, start zegara (wymaga wmvcore) i `DedicatedDeliveryThread=FALSE` w qasf. 1180: wykres mieszający strumienie
  skompresowane i dekodowane jednego pliku ASF dalej nieobsługiwany. Drobne: klatka VC-1/WMV3 bez czasu trwania i z częstotliwością
  poza 5–240 kl./s nie dostaje czasu trwania.
- **B30** — po dołożeniu 0090 (2026-11-17) testy zgodności Wine na hoście są w forku (programy Playdena `wine_written_files.c`,
  `wine_directory_watch.c`): na Wine hosta z serwerem i ntdll tej serii (limit 512 fd) zapisy przechodzą 5/5, z `PW_FD_LOANS=0` padają
  na `stress-size` 5/5 (błąd utraty danych 0993 pokazany na prawdziwym Wine), obserwacja katalogów przechodzi 3/3 z `PW_DIR_WATCH=1`
  (testowy serwer odpytujący). Zostaje: ścieżka kqueue 1128 tylko na konsoli; `ps5_release_process_loans` (proces zabity z pożyczkami)
  bez testu hosta; audyt publikacji forka pada od 0073 (pliki spoza listy). `wine_server_handle_to_fd` trzyma plik żywy do końca (jak
  Playden); plik zapisany, zaparkowany i potem ustawiony tylko do odczytu innym uchwytem nie otworzy się ponownie.
- **C39 (procesy pomocnicze)** — tylko konsola odpowie: czy `kill()` z tytułu dosięga procesu elfldr (podstawą są ramki STOP), czy
  elfldr zamyka swoją kopię strumienia, czy `sceKernelGetResidentFmemCount` działa w payloadzie (inaczej MEMORY = `UNKNOWN`), czy
  ntdll payloadu potrzebuje `libSceNet` (usługa sieci CEF), pula pamięci bezpośredniej dziecka (elfldr), dzieci 32-bit (wow64), wnuki
  startowane w trakcie startu rodzica. Dzieci są bez okna i GPU (Chromium spada na SwiftShader), bez uchwytów konsoli rodzica.
  Pula tablic stron to szacunek. Droga `AddLocalProcess`/`bdj.elf` — tylko opisana. **Nigdy `rfork` z tytułu.**
- **C39 P4** (fork 0093, 2026-11-17) — mechanizm pomocnika startowanego przed grą działa na hoście; **pomocnika klienta Steam dla
  TF2/Portal 2 online nie ma** (brak programu-gospodarza Steam — `steam-host` Playdena to GPL-3.0-only, tylko pomysł; brak plików
  klienta Valve, przekazania tokenu zgodnego z zasadami sekretów, `nsiproxy`/`libSceNet` w procesie pomocnika). Konsola musi
  potwierdzić: start z haka połączenia z serwerem, proces bez rodzica przez `pw_wineserver_connect`, wyszukanie `environ` libkernel
  (`sceKernelDlsym`; inaczej `status=no_env`), czekanie wątku głównego na starcie (najgorzej ok. 210 s) wobec strażnika przestoju;
  pomocnik 32-bit nieznany. Czekanie na plik gotowości nie kończy się wcześniej, gdy pomocnik zginie (najwyżej `wait_s`).
- **C37 DXVK 3.1.1** — urządzenie Vulkan może odmówić funkcji wymaganych przez 3.x (sprawdzi pierwsza gra), większe DLL w 32 bitach,
  D3D9 przez dxbc-spirv zamiast DXSO; `d3d9.padVsOutputs` ignorowane przez 3.x. Jedna wersja DXVK na architekturę w prefiksie (własna
  `d3d9.dll` gry blokuje zmianę).
- **B32** — dodatkowe klawiatury tylko, gdy otwiera się klawiatura 0 (jak PC5); teksty błędów 1139 mówią „no DualSense” także dla
  tożsamości Xbox (kosmetyczne).
- **B31** — niezabezpieczone okna: kilka instrukcji oczekującego na alert między zdjęciem strażnika a snem jądra, blokady jednorazowe,
  blokady `pw_wine_dl`/`pw_wine_sink`, własne muteksy Wine; wątki natywne bibliotek Unix (Mesa/RADV) poza sufitem priorytetów.
- **B27** — RotTK XI i A Tear of Vermillion bez przepisu (nazwy plików startowych nieznane — ręczny wiersz); `renderer=vulkan` dla
  wszystkich gier DXVK (jak PC5) nieprzeniesiony (zmiana dla wszystkich gier — do decyzji).
- **Aplikacja** — NW.js zawsze z `--single-process` także przy Chromium ≥ 138; gry GOG tracą słowa silnika i tabeli
  (`gog_launch_line` buduje wiersz od nowa); weryfikacja Epic oznacza pośrednika `libcef.dll` jako uszkodzony (ponowne pobranie,
  następny start znów go zakłada); kopie lokalne Steam bez trybu steamclient i bez `depots.txt`/Cloud; No Man's Sky może wymagać gbe
  z `509fcb90` (aktualizacja gbe w runtime — nie w `.23`).
- Tabela `docs/WINE_PS5_BUILD.md` forka nie ma wierszy po 1119 (praktyka od `.21`); pełna mapa: zamek (`fork.patches[].origin`,
  `wine_ps5.wine_series.added`).

## 4. Budowa i pakiet (host, 2026-11-16/17)

- **Fork:** 14 łatek grup 0074–0087 (kolejność tabeli numeracji), potem children 0088–0089; `fork.py check --wine` OK (92 łatki po dołożeniu 0090–0093, §4.1),
  `fork.py status` czysty. Łatka 1132 przebudowana na 1126 (`write_gather_start`), 0081 dopasowana do kontekstu Wine
  (`pw_wine_heap`). Testy hosta forka (Docker clang-18, kontekst Wine): 28 zmienionych/nowych + `pw_children_*` — OK.
- **Tytuł** ×2 (`runtime_build.py title`): `eboot.bin` `8ca0db2706f48c697115ba37a67a77a07ba6f814b1c77eed5a2797fa4253c9b1`
  (308 111 B), build id `585542196a2ef7b4cb69a4d68926d016cc85d89d`; `pw_child.elf`
  `63e3f2eda8850a403e0693cf030d64023353ff0f6d0af52313dac9b8e1d47d6b` (113 472 B, przypięty w zamku jako `fork.child_loader_sha256`);
  dwie budowy identyczne.
- **wine-ps5** ×2 (`-j3`): 271 łatek, `SHA256SUMS` (175 modułów) identyczne między budowami; `build-wine-ps5.sh` sprawdza napisy
  i eksporty wszystkich grup (także `RADV_PS5_SPLIT_TRANSFERS` w `libvulkan.prx`) i uruchamia ich testy hosta. Poprawiony błąd
  sprawdzania eksportów z łatki children: `strings | grep -qx` pod `pipefail` dawało fałszywy błąd przez SIGPIPE — teraz
  `grep -x … >/dev/null`.
- **RADV** ×2 (`runtime_build.py radv --jobs 3`): rewizja `4c20a72f082a48d82351f227ae9f3a0c2a094ca1`, archiwum `546a0243…` (= budowa
  grupy w osobnym woluminie). **Zink** ×2 (pełna rekompilacja): cztery DLL identyczne, znacznik czasu PE 0. **DXVK 3.1.1** ×2
  (`runtime04_pe.py dxvk3-build`): 10 DLL = przypięcia (pięć identycznych budów razem z grupą i przeglądem).
- **Szablon** ×2 (`template-overlay`): `76411a1450cc1551eabf659f17bbc54d78b8765dc32d5a1464d845170eb9e89f` (1932 pliki); względem `.22`
  zmienione tylko `winegstreamer.dll` ×2, `system.reg`, `template.json`. DXVK w szablonie: 2.6.2.

| Artefakt | SHA-256 | Rozmiar (B) |
| --- | --- | --- |
| `ps5steam-runtime-0.2.0-ps5steam.23.zip` | `9e00b4a943e92bafe4a7cb6e0ddd452ebfc28ccc50d1d368b8192cb6ca06c6e4` | 373 667 745 (2466 pliki w manifeście, 1 030 021 317 po rozpakowaniu) |
| manifest `ps5steam-runtime.json` | `c87cc72e9901aad473d0b3a659e18e8b3eadf8947df98dbbf448c4b0ef065e6c` | 490 441 |
| `package.json` | `9ceb83e9cc6c2d88bb6d97707dad38adf6746a5a539e0a79032182e27baa1f22` | 21 004 |
| `SHA256SUMS` pakietu | `7e4490fc020b8d19e289dadf3c2129441f5b1b85ac27ebcc3134949cc2c57dfa` | 193 |
| `eboot.bin` tytułu | `8ca0db2706f48c697115ba37a67a77a07ba6f814b1c77eed5a2797fa4253c9b1` | 308 111 |
| `pw_child.elf` | `63e3f2eda8850a403e0693cf030d64023353ff0f6d0af52313dac9b8e1d47d6b` | 113 472 |
| szablon `ps5steam-template-0.2.0-ps5steam.23.zip` | `76411a1450cc1551eabf659f17bbc54d78b8765dc32d5a1464d845170eb9e89f` | 136 971 101 (1932 pliki) |
| `template-0.2.0-ps5steam.23.json` | `00231808353fe465d4bf23f9ab43ba6c2fbab2920dabb5f0fd809deffc5c31da` | 335 128 |
| kopia zamka `UPSTREAM-0.2.0-ps5steam.23.json` (= `UPSTREAM.json`) | `54062f12829ca50abe1581e8f23888b4a237525e10fc51b0874125c4bccef4ac` | 265 628 |
| `dist/console-upload-runtime23/upload.json` | `a12e45b3f637064c24e9bad83a1c220b8047adf0935a050e99427b0ab95a3987` | 25 222 |

Dwa przebiegi `package` identyczne (zip, manifest, `package.json`, `SHA256SUMS`). Względem pakietu `.22`: nic nie znika; 53 nowych
członków zipu (10 DLL `dxvk3`, `prefix-wgi.reg`, `pw_child.elf`, licencja DXVK 3, 40 łatek źródłowych: 20 forka, 19 `dxvk3`, 1 Zink).
Folder do ręcznego wgrania: `dist/console-upload-runtime23/` (`UPLOAD.txt`: zmiana nazwy katalogu szablonu `.22` → `.23` + 103 plików,
261 848 353 B, manifesty na końcu, nic do usunięcia). Testy: `tests/test_runtime23.py` (klasy `Runtime23*`, w tym `Runtime23Children`,
`Runtime23Radv`, `Runtime23Zink`, `Runtime23Dxvk3`, `Runtime23Docs`), wszystkie `tests/test_runtime*.py` — wyniki w
MORNING_2026-11-17_PEERS_BC.md §6.

### 4.1 Dołożenie 2026-11-17 (faza 2, przed wydaniem)

Pozycje częściowe nocy dokończone i przejrzane (każda „fixed”, budowy OK) dołożono do **tej samej, niewgranej** wersji `.23`:
fork **0090** (B30, testy zgodności Wine na hoście), **0091** (B34, Wine 1187), **0092** (C40, Wine 1191–1193, `PW_MEDIA_GE`),
**0093** (C39 P4, `PW_HELPER`); bez nowej możliwości. Przy łączeniu testy forka znalazły dwie luki styku 0090 z 0091/0092
(`build_host_wine.sh` nie stawiał `pw_media_ge.h` w `dlls/mfreadwrite`, `test_build_wine_ps5.py` nie znał `pw_nettables.h`) — poprawione
w commitach grup; sprawdzanie `nsi: 1187` przez `grep -F … >/dev/null` (pułapka SIGPIPE z etapu children), nowe `mfreadwrite: 1192`.
Przypięcia `.23` otwarto nowym `runtime_build.py unpin` (odmawia, gdy przypięty `eboot.bin` był wgrany; test `Unpin`), potem
pełny cykl pod blokadą:

- **Tytuł** ×2: `eboot.bin` `8ca0db2706f48c697115ba37a67a77a07ba6f814b1c77eed5a2797fa4253c9b1` (308 111 B), build id `585542196a2ef7b4cb69a4d68926d016cc85d89d`, dwie budowy identyczne; `pw_child.elf` bez zmian
  (`63e3f2ed…`); `PW_DYNAMIC_IMPORTS.txt` +1 (`sysctlbyname`, sonda 0091).
- **wine-ps5** ×2: 271 łatek, seria `8bdad88492b2b424258e63b194e6b4e3e92e5d7ac08b14fb1b9a514ebe0a0bb8`; `SHA256SUMS` identyczne między budowami (`5c7df3e751f57727…`); zmienione moduły
  względem budowy z 04:35: `winegstreamer.prx`, `nsi.dll` ×2, `mfreadwrite.dll` ×2, `qasf.dll` ×2 (7 ze 175).
- **Szablon**: bez zmian — `template-overlay` dał ten sam zip `76411a14…` (1932 pliki; moduły dołożenia są wbudowane z `win/wine/lib/wine`, nie z prefiksu).
- **Pakiet** ×2 identyczny: `9e00b4a943e92bafe4a7cb6e0ddd452ebfc28ccc50d1d368b8192cb6ca06c6e4`; przypięcia `.23` sprzed dołożenia: `eboot.bin` `c37e66db…` / `9f99b17d…`, pakiet `7ed43eba…`,
  szablon `76411a14…` — nieaktualne (nigdzie niewgrane). Folder do ręcznego wgrania przebudowany (`upload-dir --since 0.2.0-ps5steam.22`).
- **Aplikacja** 1.2.0 przebudowana: `221b2064680c` (C39 P4 w `src/game_launch.c`: wiersze pomocnika tylko obok `PW_CHILDREN=1`,
  `runtime.stage 897` bity 128/256).
- Testy: `tests/test_runtime23.py` (klasa `Runtime23Fold` i dopisane pozycje innych klas), `tests/test_runtime_bump.py` (`Unpin`),
  wszystkie `tests/test_runtime*.py`, `test_fork_tool`, `test_runtime_deploy`, `test_game_launch` — wyniki w
  MORNING_2026-11-17_PEERS_BC.md §6.

## 5. Wdrożenie i wycofanie

Wdrożenie tylko za zgodą użytkownika — MORNING_2026-11-17_PEERS_BC.md §3; próby:
RUNTIME_23_VERIFICATION.md.

Wycofanie do `.22` przez zamek (pakiet `.22` jest pełny i ma także `wowprospero.prx`, `amstream`/`qasf`/`mfmediaengine` z wydania,
więc nadpisuje wszystkie 38 modułów, które `.23` zmienia albo dokłada; `runtime_deploy.py` niczego nie usuwa):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5steam.22/UPSTREAM-0.2.0-ps5steam.22.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.22/UPSTREAM-0.2.0-ps5steam.22.json
```

Po wycofaniu zostają na konsoli, nieużywane przez `.22`: `dxvk3/`, `pw_child.elf`, `prefix-wgi.reg`, licencja DXVK 3 i nowe łatki
źródłowe. Aplikacja 1.2.0 na `.22` powinna być bezpieczna (wniosek z kodu, sprawdza próba W1): bez bitów 29–31 nie pisze `PW_CHILDREN` ani `WINE_D3D_CONFIG`, a gra na DXVK 3.1.1
dostaje z powrotem 2.6.2 według znacznika (`runtime.stage 901` = 2, potem 5). **Uwaga:** aplikacja 1.2.0 scala `prefix-wgi.reg`,
dopóki plik leży w katalogu runtime (sprawdza tylko jego obecność) — to rejestracje klas WGI, których `windows.gaming.input.dll` `.22`
nie obsługuje; z kodu nieszkodliwe (aktywacja klasy zawiedzie jak bez wpisu). Przełączniki `PW_SMALL_SECTIONS`/`PW_SAFE_SUSPEND` dla gier
Chromium są na `.22` bez skutku (zajmują dwa wiersze env).

Pojedyncze cofnięcia bez wycofania całości (per gra, `[debug] env`): `PW_FD_LOANS=0`, `PW_PARK_LOCKED=0`, `PW_WINDOW_ORDER=0`,
`PW_WOW_RETIRED_FLUSH=0`, `PW_SAFE_SUSPEND=0`, `PW_REAL_NETTABLES=0`, `RADV_PS5_SPLIT_TRANSFERS=0`, `RADV_PS5_HIDDEN_SWAPCHAIN=0`,
`RADV_PS5_MOVIE_TAKEOVER=0`; w aplikacji: `PW_CEF_PROXY=0`, `PW_GAME_FIXES=0`, `<gra>/.ps5steam/msi-off`, „DXVK: Domyślny”.
