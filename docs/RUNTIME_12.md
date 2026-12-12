# Runtime `0.2.0-ps5steam.12` — Beyond: Two Souls bez reakcji na wejście

[English version](en/RUNTIME_12.md)

Stan: 2026-11-01, **zbudowany i sprawdzony na hoście, niewdrożony**. Na konsoli `0.2.0-ps5steam.11`
([RUNTIME_11.md](RUNTIME_11.md)). Kontrakt aplikacja ↔ runtime **bez zmian**: nie ma nowej możliwości w manifeście,
aplikacja (`src/`) nic nowego nie pisze, a nowe linie logu są tylko dodatkowe. Wycofanie do `.11` opisuje §6.

| Łatka forka | Co | Moduł |
| --- | --- | --- |
| 0036 = łatka Wine **0997** | klawiatura i mysz na liście urządzeń Raw Input (**poprawka klawiatury, domyślnie włączona**) | `win32u.prx` |
| 0037 = łatka Wine **0998** | liczniki wywołań API wejścia gry i stan pierwszego planu w logu sesji | `win32u.prx`, `ntdll.prx`, `eboot.bin` |
| 0038 | `runtime.ini` z `EnableSteam=0` obok Beyond (**poprawka pada, domyślnie włączona**) | `eboot.bin` |

Autor wszystkich łatek: sysophelper. Seria Wine ma teraz **108** łatek (106 z `.11` + 0997 + 0998).

## 1. Objaw

Runtime `.11`, logi `logs/beyond11/session-7.log` (tryb DualSense) i `session-0.log` (tryb Xbox, przełączanie
Create + △, klawiatura i mysz USB):
- `vk presenting=1` od 4,3 s, `loading done by=vulkan`, nakładka i zrzut wątków się nie włączyły — gra prezentuje
  klatki i gra dźwięk;
- wejście dociera do tytułu (`inputs=103` / `inputs=161` w linii `alive`, linie `hid keyboard state`, `hid mouse
  record`), ale gra na nic nie reaguje;
- `dualsense summary reads=0` — gra **nie przeczytała ani jednego** raportu DualSense (w God of War ta liczba rośnie);
- `close requested by=combo` → `close timeout` — Alt+F4 też nic nie dał;
- w `.11` nie ma linii `occlusion queries watched`: gra nie doszła do sceny z zapytaniami okluzji (zawieszenie z `.10`
  było tym samym stanem — klatki szły, ale `vk_shown` liczy tylko klatki tytułu).

## 2. Analiza statyczna (`BeyondTwoSouls_Steam.exe`, baza `0x140000000`)

Plik zdjęty z SteamStub 3.1 harnessem z `src/steamstub.c`, deasemblacja `llvm-objdump`. Klasy rozpoznane po RTTI
(`.?AV…@KINPUT@QDT@@`).

**Pętla główna i okno.** `0x1407ac320` (WinMain): `RegisterClassExA` z procedurą `0x1407acb30`,
`CreateWindowExA(0x90CB0000)` (widoczne `WS_POPUP|WS_CAPTION`), `SetWindowsHookExA(WH_KEYBOARD_LL, 0x1407ac730)`,
`WTSRegisterSessionNotification`, `RegisterDeviceNotificationA`, potem `PeekMessageA`/`TranslateMessage`/
`DispatchMessageA` i klatka gry w tym samym wątku. Procedura okna (tablica skoków `0x1407acb84`):
- `WM_SETFOCUS` → `0x1407aa800`: dla każdego urządzenia wejścia `vtbl+0x18` (klawiatura WinAPI: flaga `+0x218` = 1 i
  `SetFocus(GetActiveWindow())`; pad PS4: `+0x118` = 1; DirectInput: `Acquire`);
- `WM_KILLFOCUS` → `0x1407aa870`: `vtbl+0x20` (flagi = 0, `Unacquire`);
- `WM_ACTIVATEAPP` → bajt `0x141c78537` (używa go tylko hak `WH_KEYBOARD_LL`, który zjada Shift po Tab — nie blokuje);
- `WM_SYSKEYDOWN` Alt+Enter = pełny ekran, sam Alt = 0, reszta do `DefWindowProcA`; `WM_CLOSE` → `0x1407acf30`;
- `WM_DEVICECHANGE` → ponowne wyliczenie padów; `WM_WTSSESSION_CHANGE` 7/8 → pauza/wznowienie.

Konstruktory urządzeń ustawiają flagi fokusu na 1 (`0x140bff234`, `0x140c067a3`, `0x140c07eff`), więc fokus odbiera
wejście tylko po `WM_KILLFOCUS` bez kolejnego `WM_SETFOCUS`. `GetForegroundWindow` gra porównuje tylko przy kursorze
(`0x1407ad358`, `0x140d37a80`: mysz poza oknem = -100) i pełnym ekranie (`0x140828cae`, `0x1408291ee`).

**Źródła wejścia** (`INPUT_SINGLETON`, tworzenie API w `0x140bf7df0`):

| API (RTTI) | Urządzenia | Biblioteka |
| --- | --- | --- |
| `INPUT_API_WINAPI` | `INPUT_DEVICE_WIN_KEYBOARD` (`GetKeyboardState`, `0x140c026cd`) | user32 |
| `INPUT_API_DX` | `INPUT_DEVICE_DX_KEYBOARD`, `INPUT_DEVICE_DX_MOUSE` | `DirectInput8Create` (`0x140bfeee8`) |
| `INPUT_API_SIMULATE` | — | — |
| `INPUT_API_CELL` | `INPUT_DEVICE_CELL_PAD_PS3` (XInput) | `libpad.dll` (importy po numerach) |
| `INPUT_API_ORBIS_FOR_WIN` | `INPUT_DEVICE_ORBIS_PAD_PS4` | `libScePad.dll` (`scePadOpen`/`scePadReadState`) |
| `INPUT_API_STEAM` | `INPUT_DEVICE_STEAM_PAD` | `steam_api64` (`SteamController007`) |

Gra nie woła `XInputGetState` sama (XInput tylko przez `libpad.dll`), nie rejestruje Raw Input
(`RegisterRawInputDevices` nie ma w imporcie), `GetRawInputDeviceList` służy tylko do sprawdzania obecności urządzeń.

**Przyczyna 1 — pady (pewna).** W `0x140bf7f7e`:
```
cmpb $0x0, 0x141c8b17f      ; EnableSteam
je   → INPUT_API_CELL (libpad) + INPUT_API_ORBIS_FOR_WIN (libScePad)
     → w przeciwnym razie tylko INPUT_API_STEAM
```
`0x141c8b17f` = zmienna INI `[INI] EnableSteam` (`0x1407aebcf` ← `0x1407b6890`), rejestrowana z wartością
domyślną **true** w `0x1407ba05c` (`movb $0x1, %r9b`). Przy włączonym Steam gra bierze pady **wyłącznie** z
`ISteamController` (`SteamController007`, kontekst `0x141b9caa0`: `Init`, `GetConnectedControllers` w `0x140bfe893`).
gbe_fork nie ma kontrolera bez mapowania zestawów akcji (`steam_settings/controller`), więc gra nie widzi żadnego pada:
ani XInput (tryb Xbox), ani DualSense (`dualsense summary reads=0`, `libScePad` nigdy nie czyta). Gra szuka INI kolejno:
`<katalog exe>/runtime.ini`, `runtime.ini`, `runtimeO.ini` w katalogu roboczym (`0x1407ad5d6…0x1407ad8fa`), a bez nich
`runtime.sdat`; parser (`INI_FILE`, `0x140bec230`) ma sekcje `[…]` i komentarze `;`, a wartość bool to `atoi`
(`0x140bed028`). Wersja Steam nie ma żadnego z tych plików (sprawdzone na konsoli, odczyt przez HTTP 8888: `file not
found`).

**Przyczyna 2 — klawiatura (pewna).** Aktualizacja `INPUT_API_WINAPI` (`0x140bff3b0`) przy każdym wywołaniu woła
`GetRawInputDeviceList` (`0x140bff3de`) i szuka `dwType == RIM_TYPEKEYBOARD` (`0x140bff435`). Jeśli klawiatury nie
ma, a urządzenie istnieje, woła `vtbl+0x10` = `0x140bff2d0`, które **niszczy** klawiaturę. W Wine na PS5 lista jest
pusta: nie działa menedżer urządzeń (`winedevice`, `winebus`, `hidclass`; log: `device_notify_proc failed to open RPC
handle`), więc nikt nie rejestruje interfejsów klawiatury i myszy. Na Windows klawiatura jest zawsze na liście.
`INPUT_API_STEAM` (`0x140bfeaf0`) tak samo sprawdza mysz (`RIM_TYPEMOUSE`).

**Fokus i pierwszy plan (sprawdzone, nie przyczyna, ale mierzone).** Okno gry jest tworzone jako widoczne, więc Wine
je aktywuje (`set_foreground_window` w `set_window_pos`); `ps5_ProcessEvents` (łatka 0400) daje pierwszy plan
najnowszemu pokazanemu oknu, gdy nie ma żadnego. Log ma `SPI_SETSTICKYKEYS`/`SPI_SETFILTERKEYS` zaraz po utworzeniu okna
— gra przeszła inicjalizację okna. Nie znalazłem drugiego okna, które mogłoby odebrać fokus. Łatka 0998 to zmierzy.

**Inne warunki, sprawdzone:** brak pętli czekającej na `ISteamUser::BLoggedOn`/`GetSteamID`, `sceUserService` ani
synchronizację chmury przed wejściem; `libScePad`: `scePadInit` ignorowane, `scePadOpen(1..4)` bez ponawiania
(RUNTIME_11 §3); `IsIconic`, `GetFocus` nie są importowane.

**Porównanie z innymi.** Upstream prospero-win, Playden (leolobato/playden-ps5, lista zgodności w `COMPATIBILITY.md`,
commit `41a52fca`) i PC5: brak Beyond, brak wpisów o grze „bez reakcji na wejście” ani o `GetRawInputDeviceList`;
upstream nie ma łatki na listę urządzeń Raw Input. Proton działa, bo ma klawiaturę/mysz z `winebus` i prawdziwy Steam
Input. Na Steam Deck/PC pady działają przez klienta Steam (Steam Input); w wątku Steam o padzie, który działa tylko w
menu, pomogła konfiguracja w Big Picture — to też droga przez Steam Input.

## 3. Poprawka (domyślnie włączona)

1. **Wine 0997** (`dlls/win32u/rawinput.c`, tylko `WINE_PS5_USER_DRIVER`): gdy interfejsy urządzeń nie dały myszy ani
   klawiatury, lista dostaje urządzenia serwera z uchwytami `WINE_MOUSE_HANDLE` (1) i `WINE_KEYBOARD_HANDLE` (2) — tymi
   samymi, które `WM_INPUT` ma w `hDevice` dla wejścia tytułu i które `hidclass` nadaje prawdziwym — z danymi jak w
   `hidclass` (`RID_DEVICE_INFO_KEYBOARD {0,0,1,12,3,101}`, `RID_DEVICE_INFO_MOUSE {1,5,0,FALSE}`), ścieżki
   `\\?\ROOT#PS5_KEYBOARD#0000#{884b96c3-…}` / `\\?\ROOT#PS5_MOUSE#0000#{378de44c-…}`. `GetRawInputDeviceInfo` odpowiada
   teraz też dla `hDevice` z `WM_INPUT` (wcześniej `ERROR_INVALID_HANDLE`). Log raz:
   `WINESERVER wine-ps5: raw input keyboard and mouse: listed|off`.
2. **Tytuł, łatka 0038** (`native/pw_game_ini.c`): dla profilu `steam-960990` przed startem gry zapisuje w jej
   katalogu roboczym `runtime.ini`:
   ```
   [INI]
   EnableSteam=0
   ```
   tylko gdy `runtime.ini` nie istnieje (zapis przez plik tymczasowy i `rename`). Plik, który nie jest dokładnie tym
   tekstem, nigdy nie jest ruszany. Gra tworzy wtedy `libpad` (XInput — tryb Xbox) i `libScePad` (DualSense — tryb
   DualSense), jak wersja bez Steam. Log: `PW_WINE64 game ini file=runtime.ini status=written|ours|present|removed|off|
   failed errno=… steam_input=0|1`.

**Skutek uboczny `EnableSteam=0`:** gra nie woła `SteamAPI_Init` (`0x1407b1a60` → `0x1407ac8e0`) ani
`SteamAPI_RunCallbacks` (`0x1407ae8b2`), więc osiągnięcia gbe_fork nie powstaną. Zapisy gry: jeśli gra trzymała je pod
ścieżką zależną od Steam, mogą pojawić się w innym katalogu (do sprawdzenia w próbie B4). Synchronizacja Steam Cloud
aplikacji działa na plikach, niezależnie od API w grze.

**Dlaczego to bezpieczne dla innych gier:** 0997 działa tylko, gdy lista nie ma klawiatury/myszy (zawsze na konsoli) i
daje to, co ma każdy Windows; DirectInput Wine i tak wylicza własną klawiaturę/mysz. 0038 działa tylko dla
`steam-960990`.

## 4. Diagnostyka (łatka 0037 = Wine 0998)

```
PW_WINE64 input watch stats=0|1
PW_WINE64 focus fg=… newest=… active=… focus=… inside=… iconic=… windows=… changes=… at_ms=…   (pierwsze 40 zmian)
PW_WINE64 input api raw_list=… raw_data=… raw_buffer=… raw_register=… key_state=… key_state_none=… async_key=… key=… xinput=… ds_reads=… focus=0x… focus_changes=…   (co 5 s)
PW_WINE64 input summary …   (na końcu sesji, te same pola)
```
- `raw_list` — `GetRawInputDeviceList`; `raw_data`/`raw_buffer`/`raw_register` — Raw Input; `key_state` —
  `GetKeyboardState` (`key_state_none`: odpowiedzi samymi zerami, z wątku bez stanu wejścia); `async_key`,
  `key` — `GetAsyncKeyState`, `GetKeyState`;
- `xinput` — odczyty pada XInput (wywołania `pw_wine_pad`, czyli `XInputGetState` itp. przez `libpad`); `ds_reads` —
  raporty DualSense pobrane przez grę (`libScePad`, łatka 0920);
- `focus` — `fg` jest okno pierwszego planu, `newest` to najnowsze pokazane okno, `active` to aktywne okno jego wątku,
  `focus`/`inside` wątek ma okno z fokusem i leży ono w oknie pierwszego planu, `iconic` zminimalizowane, `windows`
  liczba pokazanych okien. Sterownik sprawdza to co najwyżej co 250 ms i zgłasza tylko zmiany.
- `ISteamInput`/`ISteamController` nie są liczone (gbe_fork jest PE i nie ma licznika); przy `EnableSteam=0` gra ich
  nie używa.

Same liczby i flagi — żadnych nazw, tekstów, klawiszy.

## 5. Kandydaci — kroki próby (w tej kolejności)

Przełączniki w profilu gry `steam-960990` (`[debug] env = …`, bez przebudowy):

| # | Ustawienie | Co sprawdza | Co ma być w logu |
| --- | --- | --- | --- |
| K1 | *(nic — domyślne)* | obie poprawki | `game ini … status=written` (potem `ours`), `raw input keyboard and mouse: listed`; w `input api`: `raw_list` rośnie, `key_state` rośnie przy klawiaturze; w trybie DualSense `ds_reads` > 0, w trybie Xbox `xinput` > 0. Gra reaguje na pad, klawiaturę i mysz. |
| K2 | `env = PW_BEYOND_STEAM_INPUT=1` | tylko klawiatura (stan pada jak w `.11`) | `game ini … status=removed` (potem `off`); pad nie działa, klawiatura działa → potwierdza przyczynę 1. |
| K3 | `env = PW_RAWINPUT_DEVICES=0` | tylko pady (klawiatura jak w `.11`) | `raw input keyboard and mouse: off`; pad działa, klawiatura nie → potwierdza przyczynę 2. |
| K4 | `[input] mode = xinput` / `dualsense` | obie drogi pada | Xbox: `xinput` rośnie; DualSense: `ds_reads` rośnie, rumble/lightbar przez `libScePad`. |

Jeśli przy K1 gra nadal nie reaguje: przepisać linie `focus …` (szczególnie `focus=0` lub `inside=0` po starcie) i
`input api …` — `key_state` = 0 oznacza, że gra nie czyta klawiatury (inny stan gry), `key_state_none` > 0 — czyta z
wątku bez stanu wejścia.

## 6. Artefakty i sumy (2026-11-01)

| Łatka forka | SHA-256 |
| --- | --- |
| `0036-ps5steam-a-keyboard-and-a-mouse-in-the-raw-input-dev.patch` | `f26425e4881ce5c613aab8865ae6436181701cfdf042875cda53ea9daa33ac0b` |
| `0037-ps5steam-a-game-s-input-calls-and-the-foreground-in-.patch` | `6c1998adfb421efeae1a7cef6aaf67e54d18981177f4bac67ad8b96658273420` |
| `0038-ps5steam-Beyond-Two-Souls-takes-its-pads-without-Ste.patch` | `d3e8326e9b30588af599bc4560f05a036f1760780dba587f7dcd1e52fb212d9b` |

| Artefakt | SHA-256 | Uwagi |
| --- | --- | --- |
| `eboot.bin` | `e479c96a72e2254f0c7f4938449ed005dd6d8d712702fb385f301d45d59c0826` | 186 985 B, build id `e8d63c688008ba2420cd7da897df8e9b2af3069e` (`.11`: `37053eb8…b6af`); importy dynamiczne jak w `.11` |
| `x86_64-unix/ntdll.prx` | `fa766b3a2aa7fba0a6c21110a05f5aaaeb5a4d7c2d35c5bb2475e7a20ee1ab71` | 730 370 B; ujście: `pw_wine_input_api/_focus/_stats` |
| `x86_64-unix/win32u.prx` | `902bb3a260d46520a41e43f9a440b76e14ecd3f1908fee8e7db9ccc0afa01b7e` | 2 452 658 B; 0997, 0998 |
| pozostałe moduły Wine | jak w `.11` | bajt w bajt |
| pakiet `ps5steam-runtime-0.2.0-ps5steam.12.zip` | `4bd690564de43c1006d5d1a31cd52a4b77d671f503c4f9e023adfa436a43e52a` | 243 388 452 B, 2 360 plików; manifest `fe90ea5f467580cc94c089ae0bdb470ab1c6f82ae5f81574361809f57daf4819` |
| szablon `ps5steam-template-0.2.0-ps5steam.12.zip` | `516b6157b11c07ab0bdb27253aff57d49f520e16e4a9d510a68d1068b2e193d9` | 1 918 plików (treść jak `.11`) |
| lock `UPSTREAM-0.2.0-ps5steam.12.json` (w katalogu pakietu) | `2a99c7f4bdcd5796a50707d7ae02f7cc8a3e794d55a2de519953f441ecda80dc` | |

Seria Wine: 108 łatek, SHA-256 `1d3e3495bd8128226f7c442603813b8627f4945beb6aaacb24273b37797b1e81`.

**Powtarzalność:** po dwie budowy tytułu, `wine-ps5`, `template-overlay` i `package` — sumy identyczne (tytuł i
wszystkie moduły `prx/` i `pe/` bajt w bajt, szablon i pakiet ten sam zip).

## 7. Wdrożenie i wycofanie

1. Za zgodą użytkownika, z zamkniętą aplikacją i przez `/usr/bin/python3`:
   - najpierw `make deploy-runtime DEPLOY_ARGS=--dry-run`;
   - potem `PS5_HOST=$PS5_HOST make deploy-runtime` (z głównego drzewa).

   Wysyłane są `eboot.bin`, `ntdll.prx`, `win32u.prx`, manifest i źródła łatek; szablon `.12` to nowy katalog (treść
   jak `.11`).
2. **Wycofanie do `.11`:**
   ```
   /usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.11/UPSTREAM-0.2.0-ps5steam.11.json
   ```
   Najpierw z `--dry-run`. Wycofanie zapisać w `PROGRESS.md`. Plik `runtime.ini` zapisany przez `.12` zostaje w
   katalogu gry i działa też na `.11` (pady); żeby go usunąć: jeden start na `.12` z `PW_BEYOND_STEAM_INPUT=1` albo
   ręcznie przez menedżer plików (`/data/ps5pcgamelauncher/games/steam-960990/runtime.ini`). Linie `PW_*` w profilu
   są dla `.11` nieszkodliwe.
3. Wejścia budowy `.11` są w `.toolchain/runtime/archive/0.2.0-ps5steam.11-build/` (`title`, `wine-ps5-patched`),
   pakiet `.11` w `.toolchain/runtime/package/0.2.0-ps5steam.11/` — nietknięte.

## 8. Próby na hoście

- Fork (Mac, clang): `test_pw_game_ini` (zapis, „ours”, `PW_BEYOND_STEAM_INPUT=1` usuwa tylko własny plik, obcy
  `runtime.ini` nietknięty, brak pliku tymczasowego, błędy `ENOENT`/`ENAMETOOLONG`; też z ASan/UBSan),
  `test_pw_wine_sink` (liczniki API, stan pierwszego planu, odczyty pada), `test_pw_stall`.
- Budowa tytułu w Dockerze: testy hosta forka (+ `test_pw_game_ini`, `test_pw_wine_sink`, dopisane do
  `docker/runtime/build-title.sh`), `native contract`, `title identity` — OK; importy dynamiczne bez zmian.
- Budowa Wine PS5: seria 108 łatek nakłada się i kompiluje; zmienione względem `.11` tylko `ntdll.prx` i `win32u.prx`;
  ostrzeżenia linkera jak w `.11`; `win32u.prx` ma `PW_RAWINPUT_DEVICES`, `pw_wine_input_api`, ścieżki urządzeń (UTF-16).
- Testy projektu: `tests.test_runtime12` (lock, autorzy, 0997/0998, zgodność indeksów liczników win32u ↔ ujście,
  test hosta `pw_game_ini` z łatki, dokumenty, artefakty pakietu), `test_runtime11`, `test_runtime10` (piny
  wycofania), `test_runtime_build` (piny `.12`, 108 łatek, seria 0001–0038), `test_runtime_deploy`,
  `test_runtime_prospero` — **OK** (161 testów, 0 błędów).
- `runtime_deploy.py --dry-run` (bez konsoli) dla `.12` i z lockiem `.11` — źródła sprawdzone.
- Nie da się sprawdzić na hoście: zachowanie gry z `EnableSteam=0` i z listą Raw Input (próby B1–B6).

## 9. Próby PS5 (jedno pytanie = jedna kontrola)

- B1. (K1, tryb DualSense) Czy gra reaguje na pad (menu, wybór)? Czy log ma `game ini … status=written` i
  `ds_reads` > 0?
- B2. (K1, tryb Xbox) Czy gra reaguje na pad? `xinput` > 0?
- B3. (K1) Czy klawiatura i mysz USB działają? `raw input keyboard and mouse: listed`, `key_state` > 0?
- B4. Po zapisie gry i ponownym starcie: czy zapis jest widoczny? (skutek `EnableSteam=0`)
- B5. Jeśli B1–B3 nie: K2 i K3 osobno, plus linie `focus …` i `input api …`.
- B6. Regresja: GRIP, Arkham Origins, God of War (DualSense), art of rally — wejście jak na `.11`; log ma `raw input
  keyboard and mouse: listed` i brak zmian w zachowaniu.

## 10. Pewność i ryzyka

- **Pady: wysoka.** Rozgałęzienie w `0x140bf7f7e` i domyślne `EnableSteam=true` są pewne z kodu; `reads=0` w logu się
  zgadza. Ryzyko: składnia INI — sekcja `[INI]` i `atoi` wynikają z kodu parsera i rejestracji zmiennej, ale nie były
  testowane na grze; przy złej składni gra zachowa się jak w `.11` (log: `status=written`, `ds_reads=0`).
- **Klawiatura: wysoka** co do usuwania urządzenia przez grę; średnia co do tego, że to jedyna przeszkoda (np. fokus) —
  linie `focus` to pokażą.
- **Mysz:** przez DirectInput (`INPUT_DEVICE_DX_MOUSE`); kursor gra liczy tylko, gdy jest pierwszy plan i kursor w
  oknie (`0x140d37a80`).
- **Inne gry (0997):** gra, która przy obecności klawiatury Raw Input zachowa się inaczej (np. pokaże podpowiedzi
  klawiatury zamiast pada) — wyłączenie `PW_RAWINPUT_DEVICES=0`.
- **Osiągnięcia** w Beyond nie będą działać przy `EnableSteam=0`.
