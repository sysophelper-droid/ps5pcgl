# „Moje presety” — nazwane ustawienia gier, eksport i import

[English version](en/GAME_PRESETS.md)

Pozycja L3 nocy 2026-11-15 (NIGHT_PLAN_2026-11-15.md), tor B3 (aplikacja). Weryfikacja:
GAME_PRESETS_VERIFICATION.md. Profil gry: [GAME_PROFILES.md](GAME_PROFILES.md).

## 1. Cel

Gracz dobiera ustawienia jednej gry (sterowanie, grafika, opcje runtime…) i chce użyć tych samych w innych grach — dziś
trzeba je przeklikać w każdej. „Moje presety” zapisują ustawienia gry pod nazwą, pozwalają użyć ich w dowolnej grze, a gry
używające presetu **zmieniają się razem z nim**. Preset i ustawienia jednej gry można zapisać do pliku na USB lub `/data`
i wczytać z powrotem (np. na innej konsoli). Bez części społecznościowej i bez serwera.

## 2. Co obejmuje preset

Preset zawiera część profilu niezależną od konkretnej gry (`game_preset_capture`):

| Grupa | Pola profilu |
| --- | --- |
| Grafika | `graphics` (z bitem `GAME_OVERRIDE_GRAPHICS`; bez bitu = „Automatycznie” — w każdej grze jej wykrycie), `ddraw` |
| Sterowanie | `input_mode`, `preset`, `mouse_stick`, `mouse_speed`, `deadzone`, `trigger_deadzone`, `rumble`, `buttons[17]`, `stick_keys[8]` (z bitem `GAME_OVERRIDE_INPUT`; bez bitu = domyślne sterowanie gry, np. klawiatura dla starych gier DirectDraw) |
| Dodatki pada | `trigger_rumble`, `trigger_resistance`, `light_bar`, `input_switch`, `switch_preset` |
| Opcje runtime | cały blok `runtime` (pulpit, skalowanie, widok, nakładka FPS, CPU, harmonogram, wspólne wejście, szybki zegar, zmienne `[debug] env`), `wine_debug`, `wine_channels` |
| Pozostałe | `cloud_off` (synchronizacja z chmurą; „Włączona” — `cloud_on` z pliku obok rekordu — zostaje własnym wyborem gry: zapis i aktualizacja presetu z edytora zachowują ją i limit klatek tej gry, także niezapisane; preset Wyłączona ją wyłącza), `steam_mode` (emulacja Steam), `language` („Język gry”; gra bez tego języka dostaje zapas jak dotąd) |
| Runtime `.19` (rekord v12) | `players`, `audio`, `refresh`, `overlay`, `guard`, `no_frame`; tryb `GAME_INPUT_PLAYSTATION` w sterowaniu ([RUNTIME_INTEGRATION_19.md](RUNTIME_INTEGRATION_19.md) §2) |

Preset **nigdy** nie zawiera: pliku startowego, parametrów, katalogu roboczego, kopii bez SteamStub, wykrycia, ulubionych,
czasu gry, zgodności ani DRM — te należą do konkretnej gry.

## 3. Działanie

- **„Zapisz jako mój preset…”** — nazwa z klawiatury (1–47 bajtów UTF-8, bez znaków sterujących, spacje na brzegach
  usuwane, bez powtórzeń nazw — wielkość liter ASCII nie ma znaczenia). Preset dostaje ustawienia gry **tak, jak pokazuje
  edytor** (także niezapisane zmiany), gra od razu go używa, a jej zapisany profil dostaje te ustawienia (rekord powstaje
  także dla gry bez zapisanego profilu).
- **„Użyj dla tej gry”** — ustawienia presetu trafiają do zapisanego profilu gry (przez to samo scalanie, co zapis edytora:
  `game_launch_profile_edit`, pod blokadą potoku uruchomienia); plik, parametry i katalog gry zostają. Niezapisane zmiany
  edytora są najpierw zapisywane, potem edytor wczytuje profil ponownie.
- **„Zaktualizuj z ustawień tej gry”** — preset przejmuje obecne ustawienia gry, a **każda gra używająca presetu** dostaje
  je do swojego profilu (zmaterializowane: uruchomienie czyta tylko profil, potok startu bez zmian). Gra, której profilu
  już nie ma (usunięta z danymi), traci powiązanie; gra, której nie udało się zapisać, jest liczona — dymek „nie wszystkie
  gry udało się zmienić”.
- **Własna zmiana ustawienia odłącza grę** — po każdym zapisie edytora (`net_profile_save` → `game_preset_saved`) gra
  z presetem, której ustawienia objęte presetem różnią się od niego, przestaje go używać (jej ustawienia zostają). Dzięki
  temu kolejna aktualizacja presetu nie nadpisuje wyboru gracza.
- **„Odłącz od presetu”** — gra przestaje się zmieniać z presetem; ustawienia zostają.
- **„Zmień nazwę…”**, **„Usuń preset…”** (z pytaniem) — po usunięciu gry zachowują obecne ustawienia.
- **„Eksportuj do pliku…” / „Eksportuj ustawienia gry…”** — wybór dysku (gotowe: pamięć wewnętrzna `/data`, USB), plik
  `<dysk>/ps5pcgamelauncher/presets/preset-<nazwa>.ps5pcgl` albo `…/game-<stem>.ps5pcgl` (stem = `steam-220`, `epic-7`…;
  nigdy nazwa gry). Ten sam plik jest nadpisywany (zapis atomowy: plik tymczasowy, `fsync`, `rename`).
- **„Importuj z pliku…”** — lista plików `.ps5pcgl` (wielkość liter rozszerzenia dowolna) z `ps5pcgamelauncher/presets/`
  i z katalogu głównego każdego zamontowanego dysku (także USB tylko do odczytu), do 24 pozycji, posortowane: dysk, ścieżka.
  Dowiązania, katalogi, pliki uszkodzone i za duże są pomijane. Preset z pliku dodaje się jako nowy (zajęta nazwa →
  „Nazwa (2)”…); ustawienia gry trafiają do bieżącej gry (plik, parametry i katalog roboczy tylko z pliku **tej samej**
  gry), a gra traci powiązanie z presetem.

## 4. Interfejs

„Profil gry” ma ostatni wiersz **„Moje presety”** (wartość: nazwa używanego presetu albo „Własne ustawienia”) — tylko gdy
build ma operację (`UiBridgeOps.preset_run`; bez niej wiersza nie ma i ekran wygląda jak dotąd). Krzyżyk otwiera menu po
prawej (`NAV_CONTEXT`, `APP_MENU_PRESETS`) i odświeża listę:

| Menu | Wiersze |
| --- | --- |
| Moje presety | presety (wartość „Używany” albo „N gier”) lub wiersz stanu (wczytywanie / brak / błąd / uszkodzony plik), „Zapisz jako mój preset…”, „Odłącz od presetu” (gdy gra używa presetu), „Eksportuj ustawienia gry…”, „Importuj z pliku…” |
| Preset (nazwa w podtytule) | „Użyj dla tej gry”, „Zaktualizuj z ustawień tej gry”, „Zmień nazwę…”, „Eksportuj do pliku…”, „Usuń preset…” |
| Eksportuj do | dyski z wolnym miejscem; niegotowe wyłączone |
| Importuj z pliku | pliki (preset: jego nazwa; gra: „Ustawienia gry”, wartość „plik · dysk”) lub wiersz stanu |

Podmenu zmieniają się w miejscu; kółko w podmenu wraca do listy, kółko na liście — do „Profil gry”. Menu, klawiatura nazwy
i pytanie o usunięcie należą do edytora (nie zamykają go i nie zapisują); wyjście z nich gdzie indziej zapisuje edytor jak
dotąd. Podczas pracy polecenia wiersze są wyłączone, a dymek mówi o wyniku (`UI_NOTICE_PRESET_*`, teksty `notice.preset_*`).

## 5. Pliki i formaty

- `<prywatny korzeń>/presets/presets.bin` (`PrivateStore`, blokada `presets.lock`, zapis atomowy z odczytem kontrolnym):
  `"PS5PSET\0"`, `u32` wersja (1), `u32` rozmiar, `u32` CRC-32 (pole CRC wyzerowane), `u32 next_id`, `u16` liczba
  presetów, `u16` liczba powiązań; potem presety `{u32 id, u8 długość nazwy, u16 długość rekordu, nazwa, rekord profilu}`
  (rekord = `game_profile_encode`, appid `GAME_PRESET_RECORD_ID` 0x0fffffff — wersjonowanie i walidacja jak profilu gry)
  i powiązania `{u32 gra, u32 preset}` rosnąco po grze. Limity jawne: 32 presety, 2048 powiązań, plik ≤ ~146 KiB
  (`GAME_PRESET_SET_FILE_MAX`), bufory przez `memory_budget`. Plik uszkodzony albo nowszej wersji: lista pokazuje
  „Plik presetów jest uszkodzony”, nic nie jest zmieniane ani nadpisywane.
- Plik wymiany `.ps5pcgl` (jawny, przenośny): `"PS5PCGLP"`, `u32` wersja (1), `u32` rozmiar, `u32` CRC, `u8` rodzaj
  (1 preset, 2 ustawienia gry), `u8` długość nazwy, `u16` długość rekordu, `u32` id gry (rodzaj 2), nazwa, rekord profilu.
  Rozmiar ≤ `GAME_PRESET_FILE_MAX`. Odczyt: `O_NOFOLLOW`, tylko zwykły plik, ścieżka tylko z dwóch miejsc listy.
  Plik nie zawiera sekretów (tokenów, kont); rodzaj 2 zawiera id gry i jej ścieżki względne (plik startowy itp.).

## 6. Moduły

- `src/game_preset.{h,c}` — czysty model (przechwycenie/zastosowanie/porównanie ustawień, nazwy, zbiór z powiązaniami,
  kodeki), magazyn i pliki (blokujące IO, wątek roboczy) oraz `game_preset_run` (jedno polecenie) i `game_preset_saved`
  (odłączenie po zapisie edytora). Bez sieci; w ładunku nieinteraktywnym pominięty razem z `game_profile.c`
  (`scripts/ps5.py`).
- `src/ui_bridge.c` — `JOB_PRESET` (jedno polecenie naraz na wątku `ui-io`, po zapisie edytora z tej samej pobudki),
  `preset_begin`/`preset_poll`, intencja `UI_INTENT_PRESET` (`UI_PRESET_VALUE(polecenie, wiersz, dysk)`), nazwy przez
  `ui_bridge_profile_text` (`UI_PTEXT_PRESET_NAME`, `UI_PTEXT_PRESET_RENAME + wiersz`), model `UiPresets`.
- `src/ui_bridge_net.c` — `net_preset_run` (dyski z `storage_targets_refresh`, katalog prywatny, zapis profili przez
  `game_launch_profile_edit`), hak w `net_profile_save`.
- `src/app_shell.c`, `src/ui_screens.c`, `src/ui_screens_system.c` — wiersz, menu, pytanie, klawiatura; teksty w
  `lang/pl.lang`, `lang/en.lang` (`menu.preset*`, `shell.item.preset_*`, `shell.value.preset_*`, `shell.gp.preset*`,
  `notice.preset_*`, `confirm.preset_delete.*`, `sys.edit.preset_*`, `sys.profile.help.presets`).

## 7. Diagnostyka

`profile.stage` (bez nazw presetów i gier — tylko kody): `20 + polecenie` (21 lista, 22 zapis, 23 użycie, 24 odłączenie,
25 aktualizacja, 26 zmiana nazwy, 27 usunięcie, 28 eksport presetu, 29 eksport gry, 30 skan, 31 import), `error` = errno
albo 0; 33 = gry zapisane przy aktualizacji (`error` = liczba); 34 = gra odłączona po własnej zmianie.

## 8. Ograniczenia i otwarte sprawy

- Zmiana wpisana w edytorze w czasie, gdy polecenie zapisuje profil tej gry, jest zastępowana wczytanym profilem
  (polecenie i tak dotyczy tych ustawień).
- Gra usunięta z danymi zachowuje powiązanie do najbliższej aktualizacji presetu (wtedy jest usuwane, profil nie powstaje).
- Wiersz „Moje presety” pokazuje nazwę presetu dopiero po pierwszym otwarciu menu w tej sesji edytora (lista czytana na
  żądanie, bez IO przy każdym otwarciu „Profil gry”).
- Kontrakty runtime z tej nocy (np. nowe klucze profilu z toru A) trafiają do presetu automatycznie, jeśli integracja doda
  je do pól z §2 (`game_preset_capture`/`apply`/`same` w jednym miejscu).
