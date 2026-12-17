# Pad w grze (pozycja 54)

[English version](en/GAME_PAD.md)

DualSense w grze Windows uruchamianej przez runtime prospero-win (`PPSA99995`): jako pad Xbox (XInput) albo jako natywny
DualSense (touchpad, żyroskop i akcelerometr, triggery adaptacyjne, wibracje, light bar), z wyborem w profilu gry.
W próbie K12 na PS5 gra z obsługą XInput ma reagować na gałki, przyciski i triggery. Gra z natywną obsługą
DualSense ma też obsługiwać dotyk, ruch i efekty pada, jeśli ich używa.

## 1. Podział pracy: aplikacja a runtime

| Część | Kto | Gdzie |
| --- | --- | --- |
| Odczyt pada w grze, XInput (kontroler 0), wibracje XInput | runtime v0.2.0 (`pw_pad_ps5`, Wine `xinput1_3` łatka 0470) | tytuł `PPSA99995` |
| Natywny DualSense: urządzenie USB `054c:0ce6` widziane przez SetupAPI/HID, DirectInput i raw input; touchpad (2 palce), czujniki ruchu, raporty wyjściowe gry | łatka forka 0004 (PC5, Wine 0474–0476), możliwość `dualsense` od `0.2.0-ps5steam.3` | tytuł + `ntdll`/`xinput1_3`/`wow64win` |
| Light bar i efekty triggerów z raportów gry (`scePadSetLightBar`, `scePadSetTriggerEffect`), przywrócenie koloru konsoli i wyłączenie efektów przy zamknięciu | łatka forka 0005 (PS5Steam) | tytuł |
| Wybór trybu w profilu gry, domyślny pad per gra, `[input]` w `.profile`, presety, odmowa trybu bez możliwości runtime | **aplikacja** | `game_profile.c`, `game_launch.c` (`build_spec`), `runtime_prospero.c`, edytor „Profil gry → Sterowanie” |
| Wyjście z gry Options + Create (1 s), fizyczna klawiatura i mysz USB | runtime (łatka 0001, `pw_hid_ps5`) | tytuł |

Aplikacja nie dotyka pada w czasie gry — wszystko po stronie gry robi runtime. Aplikacja odpowiada za to, **który tryb**
dostaje tytuł i że profil przejdzie przez parser zainstalowanego runtime (nieznany klucz = odrzucony cały profil).

## 2. Tryby i `[input]`

| Tryb w edytorze | `GAME_INPUT_*` | `.profile` | Co widzi gra |
| --- | --- | --- | --- |
| Pad Xbox | `XINPUT` | `preset = ps5steam-xinput`, `mode = xinput` | kontroler XInput 0 (przyciski, gałki, analogowe triggery, wibracje dwoma silnikami); SDL dostaje `SDL_JOYSTICK_RAWINPUT=0` |
| DualSense | `DUALSENSE` | `mode = dualsense` (bez presetu) | pad USB DualSense: touchpad, ruch, light bar, triggery adaptacyjne, wibracje; **XInput nie widzi żadnego pada** |
| Klawiatura i mysz | `KEYBOARD_MOUSE` | preset klawiatury + `mode = keyboard` + każdy przycisk jawnie | klawisze i kursor |
| Mieszany | `MIXED` | preset + `mode = xinput` + przypisane przyciski | pad XInput i przypisane klawisze naraz |
| Automatycznie | brak bitu `INPUT` | jak wyżej dla trybu wybranego regułą | §3 |

`mode = dualsense` tylko z możliwością `dualsense` runtime. Jawnie wybrany DualSense na runtime bez niej → XInput
(`input_fallback`), a edytor pokazuje pod wierszem trybu „Zainstalowany runtime nie obsługuje trybu DualSense: gra
dostanie pad Xbox (XInput).”.

**Tryb pada to sam pad** (poprawka nocy 2026-10-27): w `xinput` i `dualsense` generator nie pisze presetu klawiatury
(`runtime_preset_dropped`). Wcześniej „Pad Xbox” lub „DualSense” wybrany w profilu, który nadal miał preset `arrows`/`wasd`
(domyślna klawiatura starej gry albo wcześniejszy wybór gracza), dawał w tytule pad **plus** klawisze i kursor presetu —
`pw_game_input_overlay` zostawia przypisania presetu, a z profilu bierze tylko `mode`. `game_launch` i tak nie przekazuje
przypisań w trybach pada, więc teraz oba miejsca mówią to samo. Edytor przy wierszach kursora, prędkości i przypisań w
trybie pada pokazuje: „W trybie pada gra dostaje sam pad: przypisania i kursor nie działają. Pad z klawiszami: tryb
Mieszany.” Przypisania zostają w profilu (wracają po przejściu na Mieszany/Klawiaturę).

## 3. Domyślny pad (bez wyboru gracza)

Opis i tabela sygnałów: [GAME_PROFILES.md](GAME_PROFILES.md) „Domyślny pad: wybierany per gra”. W skrócie: domyślnie
**pad Xbox**. DualSense tylko na runtime z możliwością `dualsense` **i** gdy gra naprawdę czyta DualSense: SDL z
obsługą HIDAPI PS5 (znacznik `SDL_JOYSTICK_HIDAPI_PS5` w `SDL2.dll`/`SDL3.dll` albo w exe), Unity Input System
z układem `DualSenseGamepadHID`, Rewired z nazwą DualSense, `libScePad`, lista znanych gier (porty Sony). Sama obecność
biblioteki nie wystarcza. Stare gry DirectDraw/D3D8 bez XInput → klawiatura (`arrows`).

**Trine 2 (K12, 2026-10-27).** Gra dostała „DualSense (automatycznie)”, a prawa gałka była stale w lewo. Diagnoza
(research/RUNTIME_PEERS_2026-10-27.md §2.3): runtime emuluje DualSense
poprawnie (USB: X/Y lewa gałka, Z/Rz prawa, Rx/Ry = L2/R2), ale gra bez obsługi DualSense czyta go jak zwykły joystick
z układem Xbox — oś L2 w spoczynku = prawa gałka X w lewo. Stara heurystyka liczyła sam plik SDL2/Unity/Rewired;
stary SDL2 (przed 2.0.14) nie ma sterownika PS5. Teraz liczy się tylko znacznik w treści pliku, a Trine 2 (`35720`)
jest dodatkowo na liście „zawsze Xbox”. Profil Trine 2 z konsoli ma bit `PE_IMPORT_SDL` bez nowych znaczników, więc
od razu pokazuje „Automatycznie: pad Xbox” (bez ponownego uruchomienia).

## 4. Diagnostyka (tylko kody)

| Zdarzenie | Wartość | Znaczenie |
| --- | --- | --- |
| `profile.stage 6` | `error` = `RUNTIME_INPUT_*` (+10) | tryb zapisany w `.profile`: 0 `xinput`, 1 `dualsense`, 2 `keyboard`, 3 mieszany; +10 = pominięty preset klawiatury w trybie pada |
| `profile.stage 2` | `RUNTIME_E_UNSUPPORTED` (15) | generator odrzucił profil (np. `dualsense` bez możliwości — nie powinno wystąpić, `build_spec` robi wcześniej fallback) |
| `profile.stage 7` (≥ 128) | maska sygnałów pada + 64 + 128 | `build_spec` każdego startu (§7): 1 SDL PS5, 2 libScePad, 4 Unity DualSense, 8 Rewired DualSense, 16 znana gra DualSense (AppID albo plik `.exe`), 32 lista „zawsze Xbox”, 64 = do `.profile` trafił tryb `dualsense`; 128 = znacznik tego zdarzenia (wykrycie ma własne `profile.stage 7` = `compat × 16 + reason` ≤ 54) |
| `runtime.stage 859` / `runtime.failed 859` | maska / liczba | linia `PW_WINE64 dualsense summary …` z `session-N.log` (runtime `.5`, §7): 1 gra czytała raport, 2 pisała raport wyjściowy, 4 silniki, 8 light bar, 16 efekty triggerów, 32 dotyk, 64 ruch; `failed` = `unknown` (> 0) |
| `runtime.stage 860` | liczba | `PW_WINE64 input switch count=<u>`: przełączenia trybu w sesji (runtime `.5`) |
| `runtime.stage 856` | 1 / 16 | 1: zapisane linie martwych stref / siły wibracji (bez zmian; triggery, light bar i przełączanie widać w `GameLaunchReport.tuning` bity 2 i 4); 16 (1.4.5, §9): light bar gry w kolorze okładki (`tuning` bit 16), nigdy sam kolor |
| `runtime.stage 863` / `runtime.failed 863` | liczba | przypisania myszy runtime `.6` (§8): `stage` = zapisane do `.profile` (`tuning` bit 8), `failed` = pominięte, bo runtime nie ma `mouse_wheel` (`GameLaunchReport.mouse_dropped`) |

Log runtime (`/data/prospero-win/logs/session-N.log`, FTP 2121): linia profilu z trybem wejścia (`xinput`/`dualsense`/
`keyboard`), `PW_WINE64 display … xinput=… dualsense=…`, w trybie DualSense `PW_WINE64 dualsense output=1 motion=OK`,
pierwsza zmiana wyjścia `PW_WINE64 dualsense output set=… motors=… light=RRGGBB triggers=…`, `PW_WINE64 dualsense
light=… status=…`, `… triggers=… status=…`, przy zamknięciu `PW_WINE64 dualsense reset triggers=… light=…`.

## 5. Ograniczenia

- Martwa strefa i siła wibracji: działają od runtime `0.2.0-ps5steam.4` (możliwość `deadzone`, §6). Na `.3` wartości
  zostają w profilu, a linie nie są pisane.
- Przełączanie trybu w trakcie gry: od runtime `.5` (możliwość `input_switch`, §7) Create + △ przez ok. 1 s w trybach Xbox,
  mieszanym i klawiatury — od 2026-10-30 **zawsze włączone** w każdej grze (bez wiersza „Przełączanie w grze”). Na runtime `.4` i starszych — tylko w profilu przed startem (Options + Create zamyka grę).
  **Stały typ pada (kryterium 56).** Bez opcji z §10 urządzenie HID DualSense powstaje przy starcie,
  a w trybie `dualsense` XInput nie widzi pada. Skrót Create + △ działa w trybach Sony po włączeniu zmiany pada (§10).
- Drugi DualSense (upstream #427) nie jest przeniesiony: jeden pad, użytkownika na pierwszym planie.
- Windows.Gaming.Input (PC5 0005) nieprzeniesione — gry UWP/GameInput widzą pad tylko przez XInput.
- W trybie DualSense gry tylko z XInput nie widzą pada — dlatego domyślnie DualSense dostają wyłącznie gry z sygnałami §3.

## 6. Runtime `0.2.0-ps5steam.4`: wibracje i strojenie pada (przygotowane 2026-10-27, bez prób PS5)

Łatki forka 0010–0013 czekają w `.local/runtime04/pad/` (kroki integracji: `INTEGRATION.md` tamże). Do czasu wdrożenia
`.4` obowiązuje §5.

| Łatka | Pochodzenie | Zmiana |
| --- | --- | --- |
| 0010 | upstream prospero-win #695 (`14f106e`, LGPL-2.1+) | `scePadSetVibrationMode(handle, 2)` zaraz po otwarciu pada. DualSense otwiera się w trybie haptyki (1), w którym `scePadSetVibration` zwraca 0, ale silniki stoją. To prawdopodobna przyczyna K12 „brak wibracji w żadnej grze” |
| 0011 | PS5Steam, nazwy i zakresy jak w Playden | parser `[input]`: `stick_deadzone` 0–50, `trigger_deadzone` 0–50, `rumble` 0–100 (domyślnie 0/0/100) |
| 0012 | PS5Steam | tytuł stosuje je do pada XInput 0 i DualSense gry: okrągła strefa gałek z rozciągnięciem do pełnego wychylenia, strefa L2/R2, procent siły obu silników |
| 0013 | PS5Steam | wynik `scePadSetVibrationMode` w logu |

Możliwość runtime: **`deadzone`**. Generator (`runtime_prospero.c`) pisze trzy linie tylko przy niej, a parser `.3`
odrzuca każdą z nich. Strefy nie dotyczą kursora (`mouse = …`) ani klawiszy kierunków gałek, które mają własne progi.
`rumble = 0` wyłącza silniki, a light bar i triggery adaptacyjne zostają bez zmian.

Aplikacja (zrobione 2026-10-27): profil gry ma `deadzone` (gałki), `trigger_deadzone` (L2/R2), oba 0–50, i `rumble`
0–100 (rekord v7, [GAME_PROFILES.md](GAME_PROFILES.md)). Domyślnie 0/0/100 = zachowanie gry, więc linie nie są pisane.
Rekordy v1–v6 miały martwą strefę 20 jako wartość domyślną, której żaden runtime nie stosował; odczyt zamienia 20 na 0,
a wartości powyżej 50 obcina do 50. `build_spec` obcina do 50/100, `GameLaunchReport.tuning` = linie zapisane
(`runtime.stage 856`). Test zgodności z parserem `.4`: `tests/test_runtime04_pad.py`. Edytor: wiersze „Martwa strefa
gałek”, „Martwa strefa L2/R2” (0–50, co 5, 0 = „Jak w grze”) i „Siła wibracji” (0–100, co 10, 100 = „Jak w grze”,
0 = „Wyłączone”) są gotowe jako łatka `.local/runtime04/app/ui-tuning-rows.patch` (`app_shell`, `ui_model`, `ui_bridge`,
`ui_screens_system`, harnessy i złote obrazy po przeglądzie PNG); do nałożenia przez właściciela `app_shell`.

Nowe linie logu runtime: `PW_WINE64 pad vibration_mode=2 rc=…`,
`PW_WINE64 input tuning stick_deadzone=… trigger_deadzone=… rumble=…`.

Próby PS5 (po wdrożeniu `.4`):

1. Gra XInput z wibracjami, profil bez strojenia: czy pad wibruje? W logu `vibration_mode=2 rc=0` i `PW_WINE64 rumble …`.
2. Ta sama gra w trybie DualSense (jeśli go obsługuje): czy wibruje?
3. `rumble = 30`: czy wibracja jest wyraźnie słabsza niż w p. 1? `rumble = 0`: czy jej nie ma?
4. `stick_deadzone = 30`: czy lekkie wychylenie gałki nic nie robi, a pełne nadal daje maksymalny ruch (bieg, kamera)?
5. `trigger_deadzone = 30`: czy lekkie wciśnięcie L2/R2 nic nie robi, a pełne daje pełny gaz?
6. Gra z `mouse = right_stick`, profil ze `stick_deadzone = 50`: czy kursor porusza się jak przed zmianą?

## 7. Runtime `0.2.0-ps5steam.5`: DualSense w grze i przełączanie sterowania (aplikacja, 2026-10-29, bez prób PS5)

Kontrakt z runtime: [RUNTIME_05.md](RUNTIME_05.md) §0 (nazwy możliwości, klucze, linie logu, kody). Rozpoznanie:
research/DUALSENSE_FEATURES.md §5.2, research/INGAME_OVERLAY.md §6.

**Znane gry DualSense niezależnie od dostawcy.** `game_pad_known` porównuje tylko Steam AppID, a God of War z Epic ma id
`epic-N` — gra dostawała pad Xbox. Teraz `game_profile_pad_known` sprawdza po liście AppID także nazwę pliku `.exe`
(wybranego przez gracza albo wykrytego, bez folderu i wielkości liter): `GoW.exe`, `Spider-Man.exe`, `tlou-i.exe`,
`RiftApart.exe`, `GhostOfTsushima.exe`, `HorizonForbiddenWest.exe` (porty Sony; Returnal pominięty — nazwa pliku
nieustalona). Lista „zawsze Xbox” (Trine 2) wygrywa z nazwą pliku.

**Nowe pola profilu (rekord v9, [GAME_PROFILES.md](GAME_PROFILES.md)) i linie `[input]`.** Generator pisze je tylko, gdy
manifest runtime deklaruje możliwość — parser `.4` odrzuca cały profil z nieznanym kluczem (test
`test_runtime_prospero.test_runtime_05_keys_follow_their_capabilities_and_the_04_parser_refuses_them`, parser `.4` złożony
z łatek forka do 0014):

| Wiersz edytora („Profil gry → Sterowanie”) | Wartości | Linia | Możliwość |
| --- | --- | --- | --- |
| Triggery: wibracja | Wyłączone, 10–100 % (co 10) | `trigger_rumble = N` | `ds_extras` |
| Triggery: opór | Wyłączony, 10–100 % (co 10) | `trigger_resistance = N` | `ds_extras` |
| Light bar | Jak konsola, Niebieski `0030FF`, Czerwony `FF0000`, Zielony `00C000`, Pomarańczowy `FF6000`, Różowy `FF2080`, Turkusowy `00C0C0`, Wyłączony `000000` | `light_bar = RRGGBB` (Jak konsola — brak linii) | `ds_extras` |
| (bez wiersza — od 2026-10-30 zawsze w trybach Xbox, mieszanym i klawiatury, w trybach Sony z opcją z §10) | — | `switch = 1` | `input_switch` |
| Klawisze przełączania | Z profilu, Strzałki, WASD + mysz | `switch_preset = ps5steam-arrows` / `ps5steam-wasd` (bez klawiszy gałek: `ps5steam-mouse`) | `input_switch` |

Wiersze są widoczne tylko z możliwością zainstalowanego runtime (po „Siła wibracji”, przed przypisaniami); bez niej
edytor wygląda jak dotąd. Nie są „wyborem sterowania” (nie ustawiają bitu `INPUT`), więc automatyczny tryb gry zostaje.
„Z profilu”: preset profilu; gdy tryb pada pomija preset klawiatury (`runtime_preset_dropped`), `build_spec` wpisuje go
jako `switch_preset`, żeby przełączanie miało klawisze. Bez żadnego presetu (preset „Pad Xbox”/własny w trybie pada)
`build_spec` wpisuje Strzałki (decyzja 2026-10-30, wcześniej `switch=unavailable`) — edytor mówi to w notce. W trybach klawiatury i mieszanym runtime kładzie własne linie
`[input]` profilu na `switch_preset` (łatka 0020), więc `build_spec` go tam nie pisze — przełączanie używa klawiszy profilu,
a edytor pokazuje przy „Klawisze przełączania” notkę „W trybach klawiatury i mieszanym przełączanie używa klawiszy tego profilu…”.
Od 2026-10-30 sam `switch_preset` podnosi rekord do wersji 9 (przełączanie jest zawsze, więc wybór klawiszy musi przetrwać);
dawny bajt `input_switch` zostaje w rekordzie i jest odczytywany bez błędu, ale start gry go nie czyta. Kolor okładki jako light bar — od 1.4.5 (§9).

Notki edytora w trybie DualSense: przy „Tryb sterowania” — „Haptyka gry (audio) nie jest obsługiwana: gra dostaje zwykłe
wibracje silników.” (tylko z `ds_extras`), przy triggerach — efekt gry ma pierwszeństwo, przy light barze — kolor ustawia
gra. W trybach Sony „Klawisze przełączania” informują o wymaganej opcji z §10.
Pomoc pokazuje wiersz „Sterowanie” Create + △ tylko przy dostępnej możliwości `input_switch`.

**Diagnostyka (§4).** `profile.stage 7` z każdego startu (maska sygnałów pada, bez nazw gier) pozwala bez FTP ustalić,
czemu gra dostała dany tryb. Po sesji `runtime_session_classify` czyta `PW_WINE64 dualsense summary …` i `PW_WINE64 input
switch count=…`; uszkodzona linia (brak pola, `light`/`motors` > 1, zły hex, liczba > 19 cyfr) = brak linii, więc bez
zdarzenia; `game_launch_finish` wysyła `runtime.stage/failed 859` i `runtime.stage 860` (testy: `test_runtime_launch`,
`test_game_launch`, harness z ASan/UBSan).

**Nakładka wydajności (działa już na runtime `.4`).** „Opcje runtime → Nakładka wydajności”: Wyłączona / FPS /
Rozszerzona (bajt `show_fps` 0/1/2, rekord v9). Rozszerzona = `show_fps = false` + `[debug] env =
DXVK_HUD=fps,frametimes,memory,gpuload` (wartości Playden), tylko dla gier Direct3D 8–11 przez DXVK; OpenGL (Zink), GDI
i Direct3D 12 dostają zwykły licznik (`show_fps = true`), edytor to mówi. HUD zajmuje 1 z 5 linii `env`: przy pięciu
zmiennych gracza wybór jest odrzucany (komunikat „Runtime nie przyjmie tej wartości”), a przy włączonej nakładce piąta
zmienna — `PROSPERO_ENV_TOO_MANY`. `GameLaunchReport.overlay` = 0/1/2.

Próby PS5 (po wdrożeniu `.5`, jedno pytanie = jedna kontrola):

1. God of War (Epic) bez wyboru sterowania: czy „Tryb sterowania” pokazuje „Automatycznie: DualSense”?
2. Ta gra po starcie: czy w logach jest `profile.stage 7` z wartością ≥ 128 i bitem 16 (np. 144 albo 208)?
3. Gra XInput (Hue), „Triggery: opór” 50 %: czy L2/R2 stawiają opór w grze?
4. Ta sama gra, „Triggery: wibracja” 50 %: czy triggery drgają razem z wibracją?
5. Ta sama gra, „Light bar: Pomarańczowy”: czy pasek świeci na pomarańczowo w grze i wraca do koloru konsoli po wyjściu?
6. Hue z „Klawisze przełączania: Strzałki”: czy Create + △ przez 1 s zmienia tryb (1/2/3 impulsy)?
7. Po wyjściu z tej gry: czy w logach jest `runtime.stage 860` z liczbą przełączeń?
8. art of rally (DualSense): czy po wyjściu jest `runtime.stage 859` z bitem 1 (gra czytała raport)?
9. Gra w trybie DualSense: czy Create + △ nic nie zmienia (blokada)?
10. Gra DXVK (OTXO) z „Nakładka wydajności: Rozszerzona” na runtime `.4`: czy w rogu widać FPS, wykres czasów klatek i pamięć?
11. Gra OpenGL z „Rozszerzona”: czy widać zwykły licznik FPS?
12. Runtime `.4` z profilem, który ma ustawione triggery/light bar: czy gra startuje (linie pominięte)?

## 8. Runtime `0.2.0-ps5steam.6`: kółko i boczne przyciski myszy na padzie (aplikacja, 2026-10-30, bez prób PS5)

Kontrakt z runtime: [RUNTIME_06.md](RUNTIME_06.md) §0 i §1 „0021 — mysz”. Łatka forka 0021 przyjmuje w `[input]` profilu
nowe wartości przypisania przycisku albo kierunku gałki: `mouse_x1`, `mouse_x2` (boczne przyciski myszy: wstecz, dalej)
oraz `mouse_wheel_up`, `mouse_wheel_down`, `mouse_wheel_left`, `mouse_wheel_right` (jeden ząbek kółka — `WHEEL_DELTA` 120 —
na każde naciśnięcie; kierunek gałki działa jak przycisk, więc jeden ząbek na każde wychylenie). Runtime deklaruje to
możliwością **`mouse_wheel`** (`RUNTIME_CAP_MOUSE_WHEEL`). Parser `.5` odrzuca cały profil z którąkolwiek z tych nazw, więc
aplikacja pisze je wyłącznie dla runtime z tą możliwością.

**Edytor („Profil gry → Sterowanie” → wybór klawisza).** Okno „Wybierz klawisz” dostaje siódmy rząd tylko wtedy, gdy
zainstalowany runtime deklaruje `mouse_wheel`: „Mysz X1”, „Mysz X2”, „Kółko G”, „Kółko D”, „Kółko L”, „Kółko P” (góra, dół,
lewo, prawo — skróty jak „Mysz L/P”; wiersz przypisania pokazuje pełną nazwę: „Mysz: X1 (wstecz)”, „Kółko: w dół” itd.).
Bez możliwości (runtime `.5` albo jeszcze niesprawdzony) okno wygląda jak dotąd (66 klawiszy), a most UI odrzuca taką
wartość (`EINVAL`). Pomoc wiersza z przypisaniem kółka: „Kółko myszy: jeden ząbek na każde naciśnięcie. Boczne przyciski:
X1 wstecz, X2 dalej.” Rząd działa w trybach klawiatury i mieszanym, jak inne klawisze (w trybach pada przypisania nie
działają — §2).

**Profil zapisany wcześniej, runtime bez `mouse_wheel`** (np. wycofanie runtime do `.5`). `build_spec` zamienia każde takie
przypisanie na `none` (przycisk bez klawisza: w trybie klawiatury nic, w trybie mieszanym zwykły przycisk pada — nie klawisz
presetu), liczy je w `GameLaunchReport.mouse_dropped` i wysyła `runtime.failed 863` = liczba. Generator
(`runtime_profile_render`) i tak odrzuciłby taką wartość bez możliwości (`RUNTIME_E_UNSUPPORTED`), ale do niego nie dociera —
**gra zawsze startuje**. Edytor pod wierszem takiego przypisania pokazuje notkę „Działa od runtime 0.2.0-ps5steam.6.
Zainstalowany runtime pomija to przypisanie.”; przypisanie zostaje w profilu i wraca do działania po instalacji `.6`.
Z możliwością: linie trafiają do `.profile`, `tuning` bit 8, `runtime.stage 863` = liczba zapisanych.

**Format profilu gry: rekord v11** ([GAME_PROFILES.md](GAME_PROFILES.md)). Przypisanie to 16-bitowe słowo; nowe wartości
`0x103`–`0x108` (`GAME_BIND_MOUSE_X1` … `GAME_BIND_MOUSE_WHEEL_RIGHT`) mieszczą się w nim bez zmiany układu, ale aplikacja
sprzed tej zmiany uznałaby rekord v10 z nimi za uszkodzony (`EINVAL`, `profile.stage 3`). Dlatego rekord z choć jednym takim
przypisaniem ma wersję **11** (układ v10, napis „Własne kanały Wine” zawsze obecny, może być pusty); bez nich zapis zostaje
przy najniższej wersji jak dotąd (v1–v10). Odczyt v1–v10 bez zmian; v1–v10 z wartością `0x103`–`0x108` = uszkodzony.

**Skutki wycofania aplikacji.** Starsza aplikacja (np. `14d66c40c5c0`) czyta rekord v11 jako „nowszy” (`ENOTSUP`,
`profile.stage 4`) i go nie nadpisuje: start tej gry kończy się komunikatem „Profil gry jest uszkodzony albo zapisała go
nowsza wersja.”, a edytor proponuje „Przywróć domyślne” (usuwa profil tej gry). Dotyczy to tylko gier, w których gracz
przypisał mysz `.6`; pozostałe profile mają wersję ≤ 10 i działają. Przed wycofaniem aplikacji wystarczy w nowej usunąć te
przypisania (kwadrat w wierszu) — profil wraca do v10 lub niższej.

**Presety — bez zmian (decyzja).** Presety aplikacji to „Pad Xbox”, „WASD + mysz” i „Strzałki” (`game_profile_apply_preset`,
pliki `ps5steam-*.input`); presetu strategii nie ma. Kółko w presecie nie zostało dodane, bo: (1) preset zapisany w profilu
podniósłby rekord do v11 dla każdego, kto go wybierze, i zepsuł wycofanie aplikacji; (2) na runtime `.5` przypisanie byłoby
pominięte, czyli preset działałby inaczej w zależności od runtime; (3) w „Strzałkach” przewijanie już dają L1/R1 (PgUp/PgDn),
a w „WASD + mysz” wolnych przycisków nie ma; (4) kółko na gałce daje jeden ząbek na wychylenie, nie ciągłe przewijanie.
Gracz przypisuje kółko sam (np. L3/R3 w „Strzałkach” albo krzyżak w trybie mieszanym).

Testy (host): `test_game_profile` (słowa `0x103`–`0x108`, nazwy, rekord v11 i odrzucenie v1–v10 z nimi),
`test_runtime_prospero` (nazwy tylko z `mouse_wheel`; parser `.5` — łatki do 0020 — odrzuca profil, parser forka z 0021 go
przyjmuje), `test_game_launch` (runtime `.5`: `none` + `runtime.failed 863`, gra startuje; runtime `.6`: linie i
`runtime.stage 863`), `test_app_shell`/`test_navigation` (siódmy rząd tylko z możliwością, granice siatki),
`test_ui_bridge` (odrzucenie bez możliwości), `test_ui_screens` (widoki `keys-mouse`, `profile-mouse-wheel`,
`profile-mouse-unsupported`).

Próby PS5 (po wdrożeniu runtime `.6` i tej aplikacji; fizyczna mysz niepotrzebna, jedno pytanie = jedna kontrola):

1. „Sterowanie” gry w trybie klawiatury, wybór klawisza: czy jest siódmy rząd „Mysz X1 … Kółko P”?
2. R1 = „Kółko D”, L1 = „Kółko G”, `mouseprobe.exe` jako gra lokalna: czy jedno naciśnięcie R1 daje jeden `WM_MOUSEWHEEL`
   (−120), a L1 (+120)?
3. Ta sama gra, L3 = „Mysz X1”: czy `mouseprobe.exe` pokazuje `WM_XBUTTONDOWN`/`UP` (X1)?
4. Gra przewijająca listę kółkiem (np. menu strategii) w trybie mieszanym, R3 = „Kółko D”: czy lista przewija się o jeden krok
   na naciśnięcie, a pad działa dalej?
5. Logi (`make capture`) z uruchomień w p. 2–3: czy start z p. 2 (R1 + L1) daje `runtime.stage 863` z liczbą 2, a start
   z p. 3 (+ L3) z liczbą 3 (liczone są wszystkie przypisania myszy `.6` przy starcie), bez `runtime.failed 863`?
6. Runtime wycofany do `.5`, ta sama gra: czy startuje, przyciski z kółkiem nic nie robią, a w logach jest `runtime.failed 863`
   (z liczbą 3 po p. 3)?
7. Na runtime `.5`: czy wybór klawisza nie ma siódmego rzędu, a wiersz R1 pokazuje notkę „Działa od runtime 0.2.0-ps5steam.6…”?

## 9. 1.4.5: light bar w kolorze okładki, triggery w menu w grze i po powrocie pada (runtime `0.2.0-ps5pcgl.39`, fork 0117)

Pozycja backlogu „Light bar z koloru okładki lub obrazu, emulacja triggerów adaptacyjnych w trybie Xbox” (PC5,
research/PEERS_2026-12-12.md §2.2). Emulacja triggerów w trybie Xbox istnieje od runtime `.5` (§7:
„Triggery: wibracja” i „Triggery: opór”, 10–100 % co 10 — więcej niż proponowane 25/50/75/100 %, więc bez zmiany rekordu i
wierszy). 1.4.5 dokłada to, czego brakowało:

**Light bar w kolorze okładki (aplikacja).** Gra z „Light bar: Jak konsola” dostaje w `.profile` linię
`light_bar = RRGGBB` z kolorem, który pasek pada miał w menu aplikacji dla okładki **tej** gry ([LIGHT_BAR.md](LIGHT_BAR.md),
`lightbar_cover_color`) — tylko gdy w Ustawieniach → Ogólne „Podświetlenie pada” jest włączone (domyślnie tak) i runtime ma
`ds_extras`. Własny kolor profilu (Niebieski … Wyłączony) ma pierwszeństwo. Bez koloru (szara okładka, okładka jeszcze się
wczytuje, gra uruchomiona z kafelka Home, ustawienie wyłączone): brak linii, jak dotąd. Przepływ: pętla klatek
(`video_ps5.c`) → `ui_bridge_cover_light(appid, kolor)` (tylko przy zmianie) → `UiBridgeOps.cover_light` →
`NetOps.cover_light` (atomowo, `appid << 32 | RRGGBB`) → `GameLaunchOps.cover_light_appid/cover_light` → `build_spec`
(tylko przy zgodnym AppID). Bez nowego pliku i pola profilu — wycofanie do 1.4.4 niczego nie traci. Aplikacja wysyła kolor
w każdym trybie; o tym, czy się pokaże, decyduje runtime (niżej, „Właściciel light bara”). Diagnostyka aplikacji:
`runtime.stage 856` = 16 i `GameLaunchReport.tuning` bit 16, bez koloru; log sesji runtime'u od `.39` też bez koloru:
`PW_WINE64 light_bar=set status=…` (do `.38`: `light_bar=RRGGBB`).

**Właściciel light bara (runtime, fork 0117; decyzja użytkownika 2026-12-15).** Gra w trybie DualSense albo PlayStation
(DualShock 4), która sama ustawia light bar (raport wyjściowy z kolorem), używa natywnie własnych kolorów i zmienia je
dowolnie przez całą sesję: każdy jej raport trafia do pada jak dotąd, a od pierwszego takiego raportu kolor ustawienia
(okładka albo kolor profilu) **nigdy** nie jest już wysyłany — ani po powrocie pada (wtedy runtime wysyła ostatni kolor gry,
bo pad po ponownym połączeniu go stracił), ani po zamknięciu menu w grze, ani po przełączeniu trybu czy odtworzeniu
urządzenia. Dopóki gra nie ustawi koloru, i we wszystkich innych przypadkach (tryby Xbox i klawiatury, gra w trybie HID,
która nigdy nie ustawia light bara), light bar ma kolor ustawienia od otwarcia pada. Kolor ustawienia przed pierwszym
raportem gry z kolorem jest widoczny — zaakceptowane przez użytkownika (bez czekania i bez rozpoznawania gry). Logika:
`PwLightOwner` (`native/pw_wine_display.h`), test hosta `test_light_owner` (m.in. pięć kolejnych kolorów gry bez żadnego
naszego pomiędzy). Log: przy końcu `game_light=<n>` (liczba kolorów gry) w linii `PW_WINE64 pad extras …`.

**Triggery w menu w grze i pad, który wraca (runtime, fork 0117).** Efekt profilu („opór” albo „wibracja”) jest zdejmowany,
gdy otwiera się menu w grze (Options + Create), i wraca po jego zamknięciu w stanie z tej chwili (wibracja gry jest w tym
czasie śledzona, ale nie wysyłana). Pad, który wraca (ponowne połączenie albo powrót z menu systemu), dostaje ponownie efekt
triggerów i light bar właściciela (kolor gry, gdy ustawiła własny, inaczej kolor ustawienia, jeśli już był wysłany) — dotąd
ustawiane tylko przy otwarciu pada; kolor przełącznika trybu, gdy akurat świeci, zostaje. Efektów triggerów ustawionych
przez grę runtime nie dotyka. Log: `PW_WINE64 trigger extras=menu|resume|again` (pierwsze wysłanie albo błąd),
`PW_WINE64 light_bar again status=…` przy błędzie, przy końcu `PW_WINE64 pad extras backs=<n> menu_pauses=<n> game_light=<n>` (tylko
liczby). Kontrakt `[input]` bez zmian — nowe zachowanie dotyczy profili, które już mają te klucze.

**Opis wierszy.** „Triggery: wibracja” / „Triggery: opór” mówią „poza menu w grze”, „Light bar” — „Jak konsola: kolor
okładki, gdy w Ustawieniach włączone jest „Podświetlenie pada”” (klucze `profile.trigger.help_*`,
`profile.lightbar.help`; dawne `sys.controls.help.trigger_rumble/trigger_resistance/light_bar` usunięte).

**Testy (host).** Fork: `test_pw_wine_display` (`test_trigger_extras_menu_and_back`: menu, powrót pada; `test_light_owner`: właściciel light bara;
Mac ASan/UBSan i obraz Linux). Aplikacja: `test_game_launch.test_cover_light_bar_for_a_console_light_bar_profile`,
`test_ui_bridge` (scenariusz `wave4`, 4374–4380). Próby na PS5 obejmują wybór koloru okładki i koloru profilu,
zachowanie koloru ustawionego przez grę oraz powrót koloru i efektów triggerów po ponownym podłączeniu pada.

## 10. Zmiana pada w grze (test, 1.4.6 + runtime .40)

W Profilu gry → Sterowanie włącz „Zmiana pada w grze (test)”. Domyślnie wyłączona dla każdej gry.
Wiersz wymaga możliwości `overlay` i `pad_switch`. Przy włączonym menu Options + Create w trybie Xbox, DualSense
lub PlayStation aplikacja zapisuje `pad_switch = on` w sekcji `[overlay]`. Równocześnie w sekcji `[input]`
zostają `switch = 1` i `switch_preset`. Użyj aplikacji 1.4.6 razem z `pw.bin` z łatką 0127.

- **Options + Create** otwiera menu wyboru typu pada. Zmiana typu zachowuje bieżące mapowanie.
- **Create + △** przytrzymane przez około sekundę przełącza sterowanie w kolejności pad → mieszane → klawiatura → pad.
  W trybie mieszanym działają pad i klawisze. W trybie klawiatury gra nadal widzi podłączony pad, ale otrzymuje
  neutralny stan. Po powrocie do sterowania padem działa ostatnio wybrany typ.

Przy starcie z profilem mieszanym lub klawiatury, z wyłączonym menu lub ze starszym runtime’em obowiązują dotychczasowe zasady.
Po zmianie w menu gra musi rozpoznać ponownie podłączony kontroler. Niektóre gry wymagają ponownego uruchomienia.
Wybór początkowego trybu w profilu pozostaje niezależny. Przy wycofaniu wyłącz opcję i uruchom grę ponownie.

Wiersz znika, gdy aplikacja wykryje brak lub nieaktualny runtime. Własny wpis `DXVK_HUD` musi już zawierać
`menu` lub mieć miejsce na dopisanie `,menu`. W przeciwnym razie skrót klawiatury zachowuje dotychczasowe działanie.
Aplikacja pomija `PW_PAD_SWITCH` ze starych profili i odrzuca tę zmienną w edytorze. Steruje nią tytuł.
