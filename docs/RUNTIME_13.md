# Runtime `0.2.0-ps5steam.13` — pad w Beyond: Two Souls (i silnik Quantic Dream)

[English version](en/RUNTIME_13.md)

Stan: 2026-11-02, **zbudowany i sprawdzony na hoście, niewdrożony**. Na konsoli `0.2.0-ps5steam.12`
([RUNTIME_12.md](RUNTIME_12.md)); aplikacja z tej iteracji też niewgrana. Kontrakt aplikacja ↔ runtime **bez zmian**
(manifest bez nowej możliwości). Wycofanie do `.12`: §7.

| Łatka | Co | Moduł |
| --- | --- | --- |
| fork 0039 = Wine **0999** | domyślna wartość `EnableSteam` silnika Quantic Dream wyłączona w pamięci (**poprawka pada, domyślnie**) | `x86_64-windows/ntdll.dll` (PE) |
| fork 0040 | tytuł nie pisze już `runtime.ini` i usuwa plik zapisany przez `.12` | `eboot.bin` |
| aplikacja (`src/`) | mapa Steam Input gbe_fork `steam_settings/controller/GamepadSetting.txt` dla silnika QD (droga zapasowa) | `game_launch.c`, `steamworks_layer.c`, `pe_image.h` |

Autor: sysophelper. Seria Wine: **109** łatek (108 + 0999).

## 1. Wynik `.12` na PS5

Klawiatura i mysz działają (Wine 0997), użytkownik doszedł do rozgrywki. **Pad nie działa w żadnym trybie**:
`logs/beyond12/session-3.log` — każda linia `input api … xinput=0 ds_reads=0`, `focus=0x11f` (pierwszy plan, aktywne,
fokus w oknie), `input summary … xinput=0 ds_reads=0`. Gra nie utworzyła ani `INPUT_API_CELL` (`libpad`/XInput), ani
`INPUT_API_ORBIS_FOR_WIN` (`libScePad`). Plik `runtime.ini` (20 B) był w folderze gry.

## 2. Dlaczego `EnableSteam=0` w `runtime.ini` nic nie dało

Deasemblacja (baza `0x140000000`):
- Kod, który składa kandydatów INI (`<katalog exe>/runtime.ini`, `runtime.ini`, `runtimeO.ini`, potem `runtime.sdat`) i
  ładuje plik do rejestru ustawień `0x141c8ee68` (`0x140bcbb20`), to funkcja **`0x1407ad4f0`…`0x1407adff8`**.
- **Nikt jej nie wywołuje**: brak `call`/`jmp` rel32, `lea` RIP-relative ani wskaźnika 8-bajtowego do `0x1407ad4f0` w
  całym pliku (przeszukane sekcje `.text`, `.rdata`, `.data`); jedyne odwołanie to wpis tablicy wyjątków
  (`0x1418f3818`) i `.pdata`. W buildzie Steam ładowanie INI jest martwym kodem, więc nazwa pliku, katalog, format
  (`[INI]`, `=`, CRLF, UTF-16) nie mają znaczenia: plik nie jest czytany wcale.
- Linia poleceń (`0x1407b1730`, z `__p___argv`) zna tylko `--nolog`, `-useAppHomePath`, `-useBDPath`, `-skipMoveChunks`,
  `--norecap`, `--ttylisten`; rejestru gra nie importuje (`RegOpenKey*` nie ma).
- `EnableSteam` rejestruje się w `0x1407b8440` (dynamiczny inicjalizator): `lea rax,["EnableSteam"]` w `0x1407ba03b`,
  `mov r9b, 1` w **`0x1407ba04a`** (bajt wartości w `0x1407ba04c`). Getter `0x1407b6890` czyta wartość zmiennej; poza
  martwym loaderem nic jej nie zmienia → zawsze `true` → w `0x140bf7f7e` tylko `INPUT_API_STEAM`.

## 3. Droga 1 (domyślna): Wine 0999 — `EnableSteam` wyłączone w pamięci

`dlls/ntdll/loader.c` (strona PE), w `loader_init` zaraz po `load_dualsense()`, przed wywołaniami zwrotnymi TLS i kodem
exe (inicjalizatory dynamiczne CRT działają dopiero w punkcie wejścia):
1. Główny moduł 64-bitowy (`IMAGE_FILE_MACHINE_AMD64`) z nazwą RTTI `.?AVINPUT_API_STEAM@KINPUT@QDT@@` w sekcji
   niewykonywalnej — **cecha silnika, nie ID gry**.
2. Wszystkie wystąpienia `"EnableSteam\0"` w sekcjach niewykonywalnych.
3. W sekcjach wykonywalnych: `lea r64,[rip+disp32]` (`48|4c 8d`, ModRM `00 xxx 101`) na jeden z tych napisów, a w 32
   bajtach dalej `41 b1 01` (`mov r9b, 1`). Musi być **dokładnie jedno** takie miejsce (w Beyond: getter też ma `lea`,
   ale bez `mov r9b,1`).
4. Bajt `01` → `00` (`NtProtectVirtualMemory` na 1 bajt, zapis, przywrócenie ochrony, `NtFlushInstructionCache`). Plik
   gry się nie zmienia.

Gra tworzy wtedy `libpad` (XInput — tryb Xbox, licznik `xinput=` rośnie) i `libScePad` (DualSense — tryb DualSense,
`ds_reads=` rośnie), jak jej buildy bez Steam. Log (raz, linia WINE):
```
wine-ps5: Quantic Dream input: EnableSteam default off at +0x7ba04c status 0 (pads through libpad and libScePad)
wine-ps5: Quantic Dream input: Steam Input kept (PW_QD_STEAM_INPUT=1) at +0x7ba04c
wine-ps5: Quantic Dream input: EnableSteam default not found (N sites, M keys)
```
Dla gier bez klasy `INPUT_API_STEAM@KINPUT` nic się nie dzieje (brak linii). Sprawdzone na hoście: to samo wyszukiwanie
w Pythonie na odpakowanym exe Beyond daje jedno miejsce `0x1407ba04c` (`tests/test_runtime13.py`, `BEYOND_EXE=…`).

**Skutki uboczne:** gra nie woła `SteamAPI_Init`/`RunCallbacks` → brak osiągnięć gbe. Zapisy gry: ścieżka z
`SHGetFolderPathA` + `\Saved Games\…\Save\` (`0x140bbd9f0`), bez Steam ID — nie zmienia się. Synchronizacja Steam Cloud
aplikacji działa na plikach.

## 4. Droga 2 (przełącznik): Steam Input przez gbe_fork

`[debug] env = PW_QD_STEAM_INPUT=1` zostawia `EnableSteam` (Steam Input). gbe_fork `release-2026_09_27` ma emulację
kontrolera (`dll/steam_controller.cpp`, `CONTROLLER_SUPPORT` w buildzie: `steam_api64.dll` importuje `XINPUT1_4.dll`):
`steam_settings/controller/<zestaw akcji>.txt`, linie `akcja=PRZYCISK` / `akcja=LJOY=joystick_move`. Bez tego folderu
`disabled` → `GetConnectedControllers` = 0 (stan `.11`/`.12`).

Gra (`0x140c01fb9…`, `ISteamController007`) prosi o zestaw **`GamepadSetting`**, 15 akcji cyfrowych (`button_start`,
`button_a/b/x/y`, `dpad_up/down/left/right`, `left/right_bumper`, `left/right_trigger`, `left/right_stick_click`) i 2
analogowe (`left_stick`, `right_stick`). Aplikacja (`src/`):
- `pe_image.h`: `PE_HINT_QD_INPUT` (RTTI `INPUT_API_STEAM@KINPUT`) i `PE_HINT_QD_GAMEPAD` (napis `GamepadSetting`) ze
  skanu exe (`content_hints`, gdy exe importuje `steam_api64`);
- `steamworks_layer.c`: przy obu flagach zapisuje `steam_settings/controller/GamepadSetting.txt` (17 linii, spusty jako
  `DLTRIGGER`/`DRTRIGGER`, gałki `LJOY`/`RJOY=joystick_move`), w przeciwnym razie go usuwa; przywracanie oryginałów usuwa
  też folder `controller` (gdy pusty).
- Plik jest zapisywany zawsze dla silnika QD (przy drodze 1 gra nie inicjuje Steam, więc nic nie czyta).

**Ograniczenie:** gbe czyta pad przez XInput (`xinput1_4`), a ten widzi pad tytułu tylko w **trybie Xbox**. W trybie
DualSense droga 2 nie da pada. Wibracje przez gbe nie są mapowane na DualSense.

## 5. Diagnostyka

- Linia `wine-ps5: Quantic Dream input: …` (§3) mówi, czy `EnableSteam` zostało wyłączone.
- `PW_WINE64 input api … xinput=… ds_reads=…` (od `.12`): `xinput` > 0 — gra (`libpad`) albo gbe czyta pad XInput;
  `ds_reads` > 0 — `libScePad` czyta DualSense. Przy drodze 1 jedno z nich musi rosnąć (zależnie od trybu).
- Wywołań `ISteamInput`/`ISteamController` po stronie gbe nie liczę (gbe to niezmieniony PE); przy drodze 2 widać je
  pośrednio przez `xinput` (gbe woła `XInputGetState`).
- `PW_WINE64 game ini file=runtime.ini status=removed` — raz, gdy tytuł usunie plik z `.12`.

## 6. Kroki próby (w tej kolejności)

| # | Ustawienie | Oczekiwane |
| --- | --- | --- |
| P1 | tryb DualSense, nic więcej | `EnableSteam default off`, `ds_reads` rośnie; pad działa (menu, rozgrywka), wibracje i lightbar przez `libScePad` |
| P2 | tryb Xbox | `xinput` rośnie; pad działa |
| P3 | tryb Xbox + `[debug] env = PW_QD_STEAM_INPUT=1` | `Steam Input kept`; `xinput` rośnie (gbe); pad działa przez Steam Input; osiągnięcia gbe |
| P4 | zapis gry i ponowny start | zapis widoczny |
| P5 | klawiatura i mysz | jak w `.12` |
| P6 | regresja: GRIP, Arkham Origins, God of War, art of rally | brak linii `Quantic Dream input`, wejście jak w `.12` |

Jeśli P1/P2 zawiodą przy `EnableSteam default off`: przepisać `xinput`, `ds_reads` i spróbować P3.

## 7. Artefakty, sumy, wdrożenie, wycofanie

| Plik | SHA-256 | Uwagi |
| --- | --- | --- |
| łatka `0039-ps5steam-Quantic-Dream-s-games-take-their-pads-witho.patch` | `c64670818031dd6e159031b9944a359b5e3b1d4bccf32eb8fa2cf463eed40e36` | Wine 0999 |
| łatka `0040-ps5steam-remove-the-runtime.ini-runtime-.12-wrote-be.patch` | `7da5131bef3d9976347fca853ba6a7914efbd6d8025456c6318c4eb5def4d8f8` | |
| `eboot.bin` | `7c0bd922104473b7bf666f4e0cd6df4c2a501dea587384bbf741421730e18fd0` | build id `4f7659ddac6cfcfc218fc71604c7935d684ce808`; importy dynamiczne jak w `.12` |
| `x86_64-windows/ntdll.dll` | `3b3261e9aa9fd383567539a8dd68b0b6ee7c057725c40a9a01e068f8d6c32f96` | 4 804 279 B; 0999 |
| `i386-windows/ntdll.dll` | `85a57269bef0721939b63bb395f5ee7e559345e0a6a2b3d7cc2b34067aa4977d` | 3 780 985 B; ten sam `loader.c` (dla 32 bitów 0999 nic nie robi) |
| pozostałe moduły Wine | jak w `.12` | bajt w bajt |
| pakiet `ps5steam-runtime-0.2.0-ps5steam.13.zip` | `0ff6a2beed6099a9f008c355802bf42c81c5871c783d4888b1be94f8dbc681b2` | 243 401 332 B, 2 362 pliki; manifest `01d690dc37ee85a882faaf49c7e193716fcbc104e9cec6eac789e6480faee407` |
| szablon `ps5steam-template-0.2.0-ps5steam.13.zip` | `a6abf74c3bffbf504b295f56c3623f5172dbdafa13502fb3c9f00b574d395bb4` | treść jak `.12` |
| lock `UPSTREAM-0.2.0-ps5steam.13.json` (katalog pakietu) | `bda6de807974d259ce094f5ccf19210dee70b4fa61d25ba68915f67770235c4f` | |
| aplikacja (droga 2) | build `0b9266517bf9` | `dist/PPSA99587`, niewgrana |

Seria Wine: 109 łatek, `035e00e865245a79f0098e1dea0e1177ff8bd07103d5f2458c54893688304278`.
**Powtarzalność:** tytuł, `wine-ps5` (wszystkie `prx/` i `pe/`), `template-overlay` i `package` zbudowane dwa razy —
sumy identyczne.

Wdrożenie (za zgodą użytkownika, `/usr/bin/python3`, aplikacja zamknięta): `make deploy-runtime DEPLOY_ARGS=--dry-run`,
potem `PS5_HOST=$PS5_HOST make deploy-runtime`; oraz aplikacja (`scripts/native_app.py build`/`update`) dla drogi 2.
Droga 1 działa bez nowej aplikacji.

**Wycofanie do `.12`:**
```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.12/UPSTREAM-0.2.0-ps5steam.12.json
```
najpierw z `--dry-run`. Wejścia budowy `.12`: `.toolchain/runtime/archive/0.2.0-ps5steam.12-build/`; pakiet `.12` i
starsze nietknięte. Plik `steam_settings/controller/GamepadSetting.txt` jest dla `.12` nieszkodliwy.

## 8. Próby na hoście

- Testy runtime: `test_runtime13` (lock, 0999, wyszukiwanie miejsca w exe Beyond w Pythonie → `0x1407ba04c` przy
  `BEYOND_EXE=…`, test hosta `pw_game_ini` (sprzątanie), dokumenty, artefakty), `test_runtime12/11/10` (piny wycofania),
  `test_runtime_build` (piny `.13`, 109 łatek, seria 0001–0040), `test_runtime_deploy`, `test_runtime_prospero` —
  **167/167 OK**.
- Aplikacja: `test_steamworks_layer` (nowy test mapy `GamepadSetting`: zapis w obu folderach, usunięcie bez flagi i
  przy przywracaniu, cudzy plik w `controller/` zostaje), `test_game_launch` (nowy: flagi `PE_HINT_QD_*` ze skanu exe →
  mapa; bez zestawu akcji albo inna gra → brak), `test_pe_image`, `test_game_profile` — **145/145 OK** (65 + 80).
- Fork: `test_pw_game_ini` (ASan/UBSan), testy hosta w budowie tytułu, `native contract`, `title identity` — OK.
- `runtime_deploy.py --dry-run` (bez konsoli) — źródła sprawdzone. Pełnego `make test` nie uruchamiałem.
- Nie da się sprawdzić na hoście: zachowanie gry po zmianie bajtu (próby P1–P6).

## 9. Gry Quantic Dream

| | Beyond: Two Souls | Heavy Rain | Detroit: Become Human |
| --- | --- | --- | --- |
| Steam | 960990 | 960910 | 1222140 |
| DRM Steam | SteamStub 3.1 (zdejmowany), bez Denuvo | bez Denuvo (Epic miał Denuvo); SteamStub — **nie wiadomo** | bez Denuvo (Epic miał Denuvo); SteamStub — **nie wiadomo** |
| Grafika | DX11 (DXVK) | według publicznych źródeł DX11 — do sprawdzenia | **Vulkan natywnie** (wymagania oficjalne) — u nas inna ścieżka: RADV bezpośrednio, bez DXVK |
| ProtonDB | Platinum | Gold (102 raporty) | Gold, trend Platinum (447 raportów) |
| Silnik/wejście | KINPUT, `EnableSteam`, `libScePad`, `libpad` | prawdopodobnie ten sam (wspólne `libScePad`/`libpad` w portach QD) — do sprawdzenia | jw. |

Co działa **automatycznie** (po cechach pliku, nie po ID):
- Wine 0999 — dla każdego 64-bitowego exe z `INPUT_API_STEAM@KINPUT` i jednym miejscem `lea "EnableSteam"` + `mov r9b,1`;
  inaczej linia `not found` i nic się nie zmienia (bez ryzyka złej łatki).
- Mapa gbe `GamepadSetting` — gdy exe ma też ten napis.
- Wine 0997 (klawiatura i mysz Raw Input) — dla wszystkich gier.

Do sprawdzenia przy Heavy Rain i Detroit (pliki nie są zainstalowane, nie pobierałem):
1. wariant SteamStub (log `profile.stage`/komunikat aplikacji);
2. linia `wine-ps5: Quantic Dream input: …` — `default off` czy `not found` (inny kompilator może dać inny rejestr niż
   `r9b` albo inną kolejność); przy `not found` analiza exe jak w §2;
3. nazwa zestawu akcji (jeśli nie `GamepadSetting`, droga 2 nie ma mapy);
4. Detroit: Vulkan bez DXVK — wymagania pamięci GPU i rozszerzeń RADV na PS5 (osobny temat), obecność `libScePad`.

Źródła: DSOGaming „Detroit: Become Human, Beyond: Two Souls available on Steam without Denuvo” (wszystkie trzy gry na
Steam bez Denuvo), wymagania Detroit (Vulkan; Guru3D/TweakTown), ProtonDB (API podsumowań, 2026-11-02).

## 10. Ryzyka

- **Droga 1:** z kodu pewne, że `EnableSteam=false` prowadzi do `libpad`+`libScePad` (`0x140bf7f7e`); niepewne, czy reszta
  gry nie zakłada Steam (sprawdzone 4 miejsca odczytu `EnableSteam`: tworzenie API, `SteamAPI_Init`, `RunCallbacks`,
  zamknięcie — wszystkie warunkowe). Możliwy brak osiągnięć.
- **Ochrona pamięci:** zapis w `.text` obrazu przez `NtProtectVirtualMemory` — na PS5 strony obrazu są prywatne
  (copy-on-write), błąd ochrony dałby `status` ≠ 0 w logu i stan jak `.12`.
- **Droga 2:** tylko tryb Xbox; mapa oparta na nazwach akcji z exe, bez pliku VDF gry.
