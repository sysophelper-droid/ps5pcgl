# Runtime `0.2.0-ps5steam.5` — DualSense w grze (54) i przełączanie sterowania w grze (56)

[English version](en/RUNTIME_05.md)

Stan: 2026-10-29 (noc), **zbudowany i sprawdzony na hoście, niewdrożony**. Na konsoli `0.2.0-ps5steam.4` — `.5` wdrażamy rano za zgodą użytkownika;
wycofanie do `.4` jak w [RUNTIME_04.md](RUNTIME_04.md) §5. Rozpoznanie: research/DUALSENSE_FEATURES.md,
research/INGAME_OVERLAY.md.

## 0. Kontrakt aplikacja ↔ runtime (ustalony przed implementacją — obie strony trzymają się dokładnie tego)

Parser profilu runtime `.4` odrzuca cały profil z nieznanym kluczem, więc aplikacja pisze nowe klucze **tylko** gdy
manifest zainstalowanego runtime deklaruje odpowiednią możliwość (`capabilities` w manifeście pakietu, jak `deadzone`).

| Możliwość | Klucze `[input]` w `.profile` | Zakres / format | Znaczenie |
| --- | --- | --- | --- |
| `ds_extras` | `trigger_rumble = N` | 0–100 (0 = wył., domyślnie brak linii) | upstream #712: w trybie pada Xbox triggery DualSense drgają razem z wibracją XInput (siła N %). W trybie `dualsense` tylko do pierwszego efektu triggerów wysłanego przez grę (efekt gry wygrywa). |
| `ds_extras` | `trigger_resistance = N` | 0–100 (0 = wył.) | w trybie pada Xbox stały opór triggerów (efekt Feedback, siła N %); efekt gry w trybie `dualsense` wygrywa |
| `ds_extras` | `light_bar = RRGGBB` | 6 cyfr hex | kolor light bara w trybie pada Xbox / klawiatury (np. kolor okładki); przy zamknięciu gry powrót do koloru konsoli; w trybie `dualsense` kolor z gry wygrywa |
| `ds_summary` | — | — | runtime pisze w `session-N.log` przy zamknięciu gry jedną linię: `PW_WINE64 dualsense summary reads=<u> writes=<u> touch=<u> motion=<u> effects=0x<hex> light=<0/1> motors=<0/1> unknown=<u>` (tylko liczniki; `effects` = maska bitowa kodów efektów triggerów, bit = kod & 31 dla kodów 0x01–0x27 po złożeniu `1u << (code & 31)`) |
| `input_switch` | `switch = 0/1` | domyślnie brak linii = 0 | przełączanie trybu sterowania w grze: **Create + △ przytrzymane ok. 1 s** przełącza cyklicznie `xinput → mieszany (pad + preset) → klawiatura (preset) → xinput`; potwierdzenie: krótki impuls wibracji (1×/2×/3× dla kolejnego trybu) i kolor light bara (Xbox: biały, mieszany: żółty, klawiatura: fioletowy, ok. 1,5 s, potem kolor gry/profilu) |
| `input_switch` | `switch_preset = <nazwa>` | nazwa presetu klawiatury runtime (`arrows`, `wasd`, …) | preset dla trybów mieszany/klawiatura w przełączaniu; bez niej — preset z profilu, a bez presetu cykl tylko `xinput` (przełączanie nieaktywne, log `switch=unavailable`). Runtime kładzie pod nim własne linie `[input]` profilu (wygrywają), więc aplikacja pisze `switch_preset` **tylko w trybie pada** (`mode = xinput`); w trybach `keyboard`/`mixed` przełączanie używa klawiszy profilu i linii nie ma (poprawka po przeglądzie 2026-10-29) |

**Zmiana aplikacji 2026-10-30:** aplikacja pisze `switch = 1` w **każdym** profilu poza trybem `dualsense` (bez wiersza
„Przełączanie w grze”; dawny bajt profilu ignorowany), a w trybie pada bez presetu klawiatury — `switch_preset` Strzałek
(zamiast `switch=unavailable`). Runtime bez zmian.

Log przełączania: przy każdej zmianie `PW_WINE64 input switch mode=<xinput|mixed|keyboard>`, przy zamknięciu
`PW_WINE64 input switch count=<u>`. W trybie `dualsense` przełączanie jest **wyłączone** (urządzenie HID DualSense
powstaje tylko przy starcie — blokada udokumentowana w §5) — log `PW_WINE64 input switch unavailable=dualsense`.
Kombinacja Create + △ w trybie przełączania nie trafia do gry (jak Options + Create przy wyjściu).

Diagnostyka aplikacji (tylko kody i agregaty): `runtime.stage 859` = maska z linii summary (1 gra czytała raport,
2 pisała raport wyjściowy, 4 silniki, 8 light bar, 16 triggery, 32 dotyk, 64 ruch), `runtime.failed 859` = `unknown`;
`runtime.stage 860` = liczba przełączeń trybu w sesji; `profile.stage 7` = maska sygnałów pada (game_launch): `GAME_PAD_SIGNAL_*` + 64 (zapisany tryb DualSense) + **128** (znacznik odróżniający to zdarzenie od wcześniejszego `profile.stage 7` wykrywania = compat × 16 + powód, najwyżej 54).

## 1. Łatki forka

| Łatka | Zakres | Źródło |
| --- | --- | --- |
| 0015 | DualSense: efekty triggerów Limited_Feedback (0x11) i Limited_Weapon (0x12), poprawka Machine | własna, wektory Nielk1 Rev 6 (MIT) w testach |
| 0016 | DualSense: podsumowanie sesji (`ds_summary`) | własna |
| 0017 | pad podłączony i neutralny, gdy menu systemu zabiera pad | upstream #725 `83708cd` (cherry-pick) |
| 0018 | `trigger_rumble`, `trigger_resistance` (bramka, efekt gry wygrywa) | upstream #712 `26bf664` + reguły PC5 `pc5_game.c` (przepisane, atrybucja) |
| 0019 | `light_bar` w trybie Xbox/klawiatury | własna (wzór PC5) |
| 0020 | przełączanie trybu w grze (`input_switch`) | własna (maszyna wstrzymania pada wzorem upstream `pw_game_menu_tick` #705) |

Szczegóły zachowania (uzupełnienie §0, bez zmiany kontraktu):

- `trigger_rumble`: poziom triggerów 1–8 = `N·8/100` (min. 1, jak PC5 `trigger_level`); amplituda 1…poziom z silniejszego
  silnika, o który prosi gra (przed `[input] rumble`), od 2/9 skoku, 30 Hz gdy prowadzi duży silnik, 60 Hz gdy mały
  (#712). Gdy gra zatrzyma wibrację — opór (`trigger_resistance`), jeśli ustawiony, inaczej triggery bez efektu.
  Efekt wysyłany tylko przy zmianie. Działa w trybie Xbox (wibracja XInput) i `dualsense` (silniki z raportu 2) do
  pierwszego efektu triggerów od gry; w trybie klawiatury tylko opór (gra nie ma pada XInput).
- `trigger_resistance`: Feedback od 3/9 skoku, siła 1–8 jak wyżej; ustawiany po otwarciu pada.
- `light_bar`: ustawiany po otwarciu pada w każdym trybie; w `dualsense` gra nadpisuje go od pierwszego raportu z light
  barem. Przy końcu gry (każdym: Options + Create, wyjście gry, przekroczenie czasu) `scePadResetLightBar` i triggery
  bez efektu — od `.5` także kolor/efekty ustawione przez grę w trybie `dualsense`, gdy gra wyszła sama.
- `summary`: linia **tylko w trybie `dualsense`** (tylko tam istnieje urządzenie HID DualSense); w innych trybach jej
  brak = brak danych, nie zero. `reads` liczy xinput (łatka Wine 0920: odczyty `ReadFile`/`IOCTL_HID_READ_REPORT`
  i `IOCTL_HID_GET_INPUT_REPORT`; raw input `WM_INPUT` nie jest liczony — Wine wysyła go zawsze). Bez eksportu sinka
  (np. moduły Wine z `.4`) zamiast linii: `PW_WINE64 dualsense summary unavailable=sink`. `writes` = raporty 2, które
  o coś prosiły; `touch`/`motion` = stany wysłane z palcem na touchpadzie / z obrotem > 0,1 rad/s na którejś osi;
  `unknown` liczony przy zmianie kodu efektu na nieznany.
- `switch`: start w trybie z profilu: `xinput`, mieszany (profil `mode = xinput` z własnymi klawiszami — preset albo
  wiązania; tak aplikacja zapisuje tryb „pad + klawisze”, który bez przełączania też wysyła klawisze) albo klawiatura; przy `switch = 1` pad XInput istnieje od startu (także
  w trybie klawiatury, neutralny) i ustawiane jest `SDL_JOYSTICK_RAWINPUT=0`. Kolory: Xbox `ffffff`, mieszany `ffd000`,
  klawiatura `9030ff` (przełączenie w czasie świecenia poprzedniego potwierdzenia pokazuje kolor nowego trybu); impulsy 0xa0, ~130 ms + ~130 ms przerwy, w tym czasie wibracja gry czeka. Klawisze trzymane
  w starym trybie są puszczane przy przełączeniu. Create + △ jest ukryte przed grą od chwili, gdy oba są wciśnięte,
  do puszczenia każdego (gra dostaje puszczenie przycisku, który już widziała) — jeśli Create wciśnięto wyraźnie
  wcześniej niż △, gra zobaczy krótkie naciśnięcie Create (Back). Bez klawiszy (ani w `switch_preset`, ani w profilu):
  `PW_WINE64 input switch=unavailable preset=<status>`. Przy starcie: `PW_WINE64 input switch start=<tryb> preset=<0/1>`.
  `switch_preset` dozwolony tylko w profilu (preset nie wskazuje innego presetu).
- Dodatkowo (0017, #725): gdy system zabiera pad (PS, Create), gra widzi pad podłączony i neutralny zamiast odłączonego
  — dla XInput (upstream) i, w 0020, dla DualSense (stan spoczynku, 1 g w osi Y); log `PW_WINE64 pad state=connected|system|disconnected`.

## 2. Łatki i pochodzenie (SHA-256 plików w `third_party/prospero-win/patches/`)

| Łatka | Autor (zachowany) | Źródło | Możliwość | SHA-256 |
| --- | --- | --- | --- | --- |
| `0015-ps5steam-dualsense-Limited_Feedback-and-Limited_Weap.patch` | sysophelper | własna; układy efektów Nielk1 Rev 6 (MIT) tylko jako dane testowe | — | `93c028c0b9273a4308a184b487d2a1f411028373fcb04439372986eccf698463` |
| `0016-ps5steam-dualsense-a-summary-of-the-session-in-the-l.patch` | sysophelper | własna; wnosi łatkę Wine `0920-xinput-ps5-count-the-dualsense-reports-games-take.patch` (`a9aeb45d5d9d1dab5d664d2d9efd54da4c342e9356b57ded8baed77ba3fb4fc6`) i eksporty sinka `pw_wine_dualsense_reads`, `pw_wine_dualsense_read_count` | `ds_summary` | `f2bad45dc3a6163a0a0147e26e75bf9a5b41dc3eb3fed412c452041eefa2cb93` |
| `0017-upstream-83708cd-the-controller-stays-connected-idle-wh.patch` | mpereiraesaa | upstream `83708cd6e74bf9b43788e67143d4124cf131aa64` (#725), `cherry-pick -x`, tylko kontekst (bez menu #705/#707/#708) | — | `9252d448a7edd9e5a52265d7647cc5871b806333307c1e334f30ae6c8bc1a3e7` |
| `0018-ps5steam-input-trigger_rumble-and-trigger_resistance.patch` | sysophelper | przepisane z upstream `26bf664a1309` (#712, Barbaros G.) + reguły PC5 `bb6b97e` `title/pc5_game.c` (LGPL-2.1+, atrybucja w opisie) | `ds_extras` | `decb0460ef4c6ca9a45d38952c5b2255a626fb023f1534242f240d834e4f6f41` |
| `0019-ps5steam-input-light_bar-the-light-bar-s-colour-for-.patch` | sysophelper | własna (wzór PC5 „Light bar”, bez kodu PC5) | `ds_extras` | `426bec154acf33242b9e00351c523053bbb93a98bfcbe54f4df75bee6c22fe6c` |
| `0020-ps5steam-switch-the-input-mode-in-a-game-Create-Tria.patch` | sysophelper | własna; wstrzymanie przycisków wzorem upstream `pw_game_menu_tick` (#708 `a5d2a988`, przepisane) | `input_switch` | `4efa5c63701a60ed812c80f56a1b44dea0cdaa3b0c7fedc7f7235d1d2915e623` |

Cała seria (0001–0020) nakłada się przez `git am` na v0.2.0 `644e32e` (tytuł) i na v0.2.0 + upstream #688 (Wine).
Seria Wine: **98** łatek (95 z `.4` + 0920 + 0604/0982 z upstream #727, §4a), SHA-256 `659ad18f185827c73a6b2440b04a1ae9c8c8d43013d74407f10c36bf9a8667bd`
(przed łatkami pamięci: 96, `5392b5e6c639319ec937f2d3b7c6f2ac66578c44682379e3344ab3c5fa994960`).
Pinezki i pochodzenie: `third_party/prospero-win/UPSTREAM.json` (`fork.patches`, `fork.previous["0.2.0-ps5steam.4"]`,
`wine_ps5.previous_modules_sha256["0.2.0-ps5steam.4"]`, `wine_ps5.checks["runtime_0.2.0-ps5steam.5"]`); `fork.not_carried`
opisuje #712 w postaci upstream, licznik FPS i nakładkę na kursorze.

## 3. Artefakty i sumy (2026-10-29)

| Artefakt | SHA-256 | Uwagi |
| --- | --- | --- |
| `eboot.bin` (tytuł PPSA99995) | `702deecd366ac2741defada1145da0d169c7323e5c91b0eb2df79523a64210b7` | 164 137 B, build id `e10b1fca930f5a4fe5ecc934a786c9081c6a4762`; dwie budowy identyczne |
| `x86_64-unix/ntdll.prx` | `a98e34f59455d55e8badde1365b0df3dd3c5b39f88616487e5be46b7ca766d4c` | 725 026 B (`.4`: `73cff687…`; `.5` bez łatek pamięci: `166c21fb…`); +2 eksporty sinka, 0982, 0604, #470 (§4a) |
| `x86_64-windows/ntdll.dll` | `619c315476b3afe0bd62212699778313716810ec5c9cd5e8d1015be588c0c1cd` | 4 800 117 B (`.4`: `c5f1fe01…`); 0604 (§4a) |
| `i386-windows/ntdll.dll` | `e7aa105257b8f37635d738e2290cd4a0b0355c68df42e3b287cc9f8d1aedf88a` | 3 780 918 B (`.4`: `7d64fe4d…`); 0604 (§4a) |
| `x86_64-unix/xinput1_3.prx` | `5563b112d9fec5ebda45b33796b9fe19398b1980ba29996a4d7ccb9b8179a3b5` | 8 358 B (`.4`: `47d0b227…`) |
| `x86_64-windows/xinput1_3.dll` | `cf72fb61041d571bf5300c8852ee2376cf00dda699dc6ab85f1a2f8b5f5ba918` | 590 108 B (`.4`: `a972c137…`) |
| `i386-windows/xinput1_3.dll` | `c38019f1b9606263176296f6c1a2c580dfd609c896b86286c83c17884cac8b2a` | 515 469 B (`.4`: `9386904d…`) |
| pozostałe moduły Wine (PE `wow64win`, `dnsapi`, `winegstreamer`, PRX `winedmo`/`winegstreamer`) | jak w `.4` | bajt w bajt (`compare.json`, `compare-pe.json`) |
| pakiet `ps5steam-runtime-0.2.0-ps5steam.5.zip` | `0d9b215c42d59940694a09ce89af30bc41c2714fef8fb5bc5aafe6e47b87942d` | 2 342 pliki (+3 źródła łatek upstream), zip 235 221 684 B; manifest `4303cfbc6920d4e4c0da472a19a68d5e32925d7dc3797a3f896a4388d6e3d8b9`; dwie budowy identyczne. Przed łatkami pamięci (niewdrożony): `e30f2ace…c8dc`, manifest `979c824b…688d` — kopia w `.toolchain/runtime/archive/0.2.0-ps5steam.5-before-mem/` |
| szablon `ps5steam-template-0.2.0-ps5steam.5.zip` | `6dfdf7f2e85e473b7cd3c328d6989021357595fcfd56bc6716141564f9603b55` | 1 918 plików (te same co `.4`, nowa wersja), 131 080 641 B; dwie budowy identyczne |

Możliwości w manifeście: `return, exit, stick_keys, dualsense, library128, vkd3d, deadzone, media, dotnet, ds_extras,
ds_summary, input_switch`. Artefakty: `.toolchain/runtime/package/0.2.0-ps5steam.5/` (z `package.json`, `SHA256SUMS`,
`UPSTREAM-0.2.0-ps5steam.5.json`), `.toolchain/runtime/template-build/`. Pakiet `.4`, szablon `.4` i lock `.4`
(`.toolchain/runtime/package/0.2.0-ps5steam.4/UPSTREAM-0.2.0-ps5steam.4.json`, SHA-256
`9ee21ea327d2e9babab3c6d28549397cb572fb9da344a6c070427346692eb63a`) zostają do wycofania.

Kolejność budowy: `runtime_build.py verify` → `title` → `wine-ps5` → `template-overlay` → `package` (komponenty bez zmian;
logi `logs/runtime05/`). Moduły Wine **przebudowane** (nie tylko `eboot.bin`): pełna budowa `wine-ps5` trwała ok. 5 min.

## 4. Próby na hoście

- **Tytuł** (`build-title.sh`, Docker): testy forka przechodzą — `test_pw_game_profile` (klucze `trigger_rumble`,
  `trigger_resistance`, `light_bar`, `switch`, `switch_preset`, zakresy i odrzucenia, preset pod profilem,
  `pw_game_input_binds`), `test_pw_wine_display` (podsumowanie sesji, efekty triggerów z wibracji/oporu i „gra
  wygrywa”, maszyna przełączania: kombinacja, wstrzymanie przycisków, impulsy 1/2/3, kolor 90 tików, tryb startowy
  `pw_input_switch_start` — xinput z klawiszami = mieszany, ponowne przełączenie w oknie koloru wysyła nowy kolor
  `pw_input_switch_light`, #725 dla DualSense), `test_pw_dualsense` (0x11, 0x12, Machine, `pw_dualsense_trigger_known`), `test_pw_pad_ps5` (#725),
  `test_native_contract.py`, `test_title_identity.py`. `eboot.bin` ma teksty linii kontraktu (§0). Druga budowa: ta sama suma.
- **Wine PS5**: `wine ps5 patch series passed: 96 patch(es)`; testy dmem, DualSense, sink (licznik odczytów), display,
  pad przechodzą. `ntdll.prx` eksportuje `pw_wine_dualsense_reads`/`pw_wine_dualsense_read_count`, `xinput1_3.prx`
  szuka `pw_wine_dualsense_reads`; nierozwiązane symbole jak w `.4` (`pw_cwd_*`, `pw_wine_thread_set_priority`).
- **Testy hosta forka na Macu** (clang, w trakcie pracy): `test_pw_dualsense`, `test_pw_wine_display`,
  `test_pw_game_profile`, `test_pw_pad_ps5`, `test_pw_wine_sink` — OK (`test_pw_wine_library` tylko w Dockerze: `getdents`).
- **Testy projektu**: `tests.test_runtime05_pad` 10/10 (lock i pochodzenie, linie logu, maszyna przełączania skompilowana z łatki 0020 — start `mixed`, kolor przy ponownym przełączeniu, parser `.5` przyjmuje klucze §0
  w zakresach, parser `.4` odrzuca każdy nowy klucz — bramka możliwości jest potrzebna; 10 000 losowych efektów
  triggerów: 0x11/0x12/0x27 zgodne z niezależnym modelem, pozostałe bajt w bajt jak nagłówek `.4`; artefakty),
  `tests.test_runtime_build` 68/68 (w tym `Runtime04Artifacts` na pakiecie i szablonie `.5`: manifest i pełna kontrola
  kodem konsoli z pełną maską możliwości łącznie z `ds_extras`/`ds_summary`/`input_switch` (bity 12–14), prefiks z `.5`, prefiks `.3` odświeżony do `.5` ze scaleniem rejestrów, prefiks `.4` odświeżony do
  `.5` z zachowanym `system.reg`), `tests.test_runtime04_pad` 4/4, `tests.test_runtime_deploy` 27/27.
- **Wdrożenie na sucho** (bez konsoli): `runtime_deploy.py --dry-run` przyjmuje źródła `.5` (2 351 + 1 919 plików)
  i z `--lock …/UPSTREAM-0.2.0-ps5steam.4.json` źródła `.4`.
- Nie uruchamiano: pełnego `make test` (bramka końcowa), Wine na hoście z udawaną stroną tytułu.

## 4a. Pamięć: God of War (upstream #470 i #727)

Diagnoza i źródła: `docs/research/GOW_MEMORY.md`. GoW (Epic `epic-168`, 64-bit, DXVK) padał na `.4` po ~10 s:
`err:virtual:map_view anon mmap error Cannot allocate memory, size 2d0000` → `LowMem` → ACCESS_VIOLATION, przy
direct memory zajętej w 1/3 (`dmem_failures=0`) i stałej pamięci elastycznej — skończyła się **przestrzeń adresowa**
16 GiB obszaru wysokiego Wine, a `mmap(NULL)` konsola odrzuca.

| Łatka (`third_party/prospero-win/upstream-patches/`) | Autor (zachowany) | Upstream | Łatka Wine | SHA-256 |
| --- | --- | --- | --- | --- |
| `0002-upstream-22f0d48-wine-keep-the-unix-side-heap-in-direct-memo.patch` | Leo Lobato | `22f0d48` (#470): sterta strony Unix w direct memory (zapas 256 MiB, spill 128 MiB) | — | `8f752a5c0669b9ac33db353fc4b3f929c1ea463afc43e268e611f09d6cf4d523` |
| `0003-upstream-ad7d313-ntdll-reserve-a-larger-ps5-high-area-for-6.patch` | Leonardo Lobato | `ad7d313` (#727): obszar wysoki `0x1000000000` do 512 GiB (połowienie do 16 GiB) | `0982` `19ee21d6…aab7` | `697072b066ba4132af6897d9b3adffe005cbb2a4e1182af8f702da518cdde083` |
| `0004-upstream-d393828-ntdll-commit-thread-and-fiber-stacks-as-wi.patch` | Manuel Pereira | `d393828` (#727): stosy wątków i fiberów commitowane jak w Windows | `0604` `636ccaeb…242a` | `44c329593b18f237835df09bed0eeafcc8868cb6d748f39961ad3527a405432c` |

Cherry-pick na v0.2.0 + #688 (konflikty tylko w `PUBLICATION_ALLOWLIST.txt`, `docs/WINE_PS5_BUILD.md`, `Makefile`;
z 0003 usunięty wiersz tabeli `| 0982 |` dokumentacji, żeby nakładała się łatka forka 0016). Pliki łatek Wine i kod
`wine/ps5/` bajt w bajt jak upstream `404cac6`. Kolejność `git am`: `upstream-patches/0001–0004`, potem `patches/0001–0020`.

- Zmienione moduły względem `.5` bez łatek pamięci: tylko `ntdll.prx`, `x86_64-windows/ntdll.dll`,
  `i386-windows/ntdll.dll` (§3); reszta pakietu bajt w bajt, `eboot.bin` bez zmian (`build-title.sh` nie nakłada
  `upstream-patches/`; linia `PW_WINE64 memory` zostaje bez `heap_dmem`/`heap_spill`, zgodnie wstecz). Szablon bez
  zmian (0604 poza `__PROSPERO__` działa tylko przy stronach hosta większych niż 4 KiB). Niezależny build
  (wolumeny `-mem`) dał te same trzy moduły bajt w bajt.
- Nowe linie logu sesji: `wine-ps5: address space: host limit …, high area 0x1000000000 +512 GiB (asked 512 GiB), heap area …`,
  `wine-ps5: heap in direct memory (headroom 256 MiB, spill 128 MiB)`.
- Profil: `[debug] env = PW_PS5_HIGH_RESERVE_GB=<GiB>` (pierwszy próbowany rozmiar; 0 = stare 16 GiB) — tylko diagnostyka;
  `WINE_PS5_HEAP_*` nie przechodzi walidatora `[debug] env`.
- Testy hosta: `test_pw_wine_heap`, `test_pw_wine_dmem_ps5`, `test_pw_wine_dmem` (Linux), `test_build_wine_ps5.py`
  (98 łatek); projekt: `tests.test_runtime_build` 69/69 (nowy `test_upstream_memory_patches`), `tests.test_runtime05_pad`
  10/10, `tests.test_runtime04_pad` 4/4, `tests.test_runtime_deploy` 27/27; `runtime_deploy.py --dry-run` bez konsoli
  przyjmuje źródła (2 354 + 1 919 pozycji). Nie uruchomiono `tests/test_wine_fiber_stacks.py` (wymaga hostowego Wine
  z łatką 0974 — nieniesioną; upstream sprawdził go w #727 i na konsoli).

Próby PS5 (po §6 regresji):
- M1. Czy w `session-N.log` dowolnej gry jest `wine-ps5: address space: … +512 GiB (asked 512 GiB)`?
- M2. **Czy God of War przechodzi pierwszą animację po logach Sony (> 15 s) i dochodzi do menu, bez `anon mmap error`
  w logu?** Zapisać ostatnią linię `PW_WINE64 memory` (dmem, `dmem_failures`, `flexible_free`).
- M3. GoW kilka minut w grze: `dmem_failures=0`? (próby DualSense 54 na GoW — jak w §6.)
- M4. Regresja WoW64 (zmienia się `i386-windows/ntdll.dll`): czy gra 32-bit z biblioteki startuje jak na `.4`?
- Gdy GoW nadal pada: `[debug] winedebug = +loaddll,+process,+thread` (liczba `RtlCreateUserStack`), log do analizy.

Wycofanie: jak §5 (do `.4` przez `--lock …/UPSTREAM-0.2.0-ps5steam.4.json`). Pakiet `.5` bez łatek pamięci jest w
`.toolchain/runtime/archive/0.2.0-ps5steam.5-before-mem/` (te same ścieżki modułów; ręcznie trzy pliki z jego zip,
sumy w §3).

## 5. Wdrożenie (rano, tylko za zgodą użytkownika) i wycofanie

0. Aplikacja na konsoli zamknięta, żadna gra w toku; polecenia łączące się z PS5 — `/usr/bin/python3`.
1. **Runtime `.5`**: `make deploy-runtime DEPLOY_ARGS=--dry-run`, potem `PS5_HOST=$PS5_HOST make deploy-runtime`
   (po porównaniu sum z konsolą wysyłane są tylko zmienione pliki runtime: `eboot.bin`, 6 modułów Wine (`ntdll.prx`, `xinput1_3.prx`, oba `xinput1_3.dll`, oba `ntdll.dll` — §3, §4a), manifest, źródła łatek; szablon `.5` to
   nowy katalog ~369 MB). Gdy FTP na konsoli jest wyłączony, domyślne `--transport auto` samo przechodzi na menedżer
   plików 8888; wymuszenie: `PS5_HOST=$PS5_HOST make deploy-runtime TRANSPORT=http` (`--transport http`,
   [DEPLOYMENT.md](DEPLOYMENT.md) „Bez FTP: menedżer plików 8888”).
2. **Aplikacja** z bramki końcowej (agent C: możliwości `ds_extras`/`ds_summary`/`input_switch`, wiersze edytora,
   parsowanie `summary`). Kolejność: najpierw (1), potem (2) — aplikacja pisze nowe klucze tylko, gdy manifest
   runtime je deklaruje; stara aplikacja działa z `.5` bez zmian (nowe klucze są opcjonalne).
3. Pierwsza gra po wdrożeniu odświeża `drive_c/windows` prefiksu z szablonu `.5` (zawartość jak `.4`; `system.reg` gry
   zostaje).

**Wycofanie do `.4`** (regresja startu gier, pada albo wyjścia):
1. Aplikacja zamknięta; `/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock
   .toolchain/runtime/package/0.2.0-ps5steam.4/UPSTREAM-0.2.0-ps5steam.4.json` (najpierw z `--dry-run`).
2. Aplikacja zostaje (bez możliwości z manifestu `.4` nie pisze nowych kluczy). Profile zapisane już z nowymi kluczami
   generator przepisze przy następnym starcie gry; parser `.4` odrzuciłby profil z nimi — dlatego przy wycofaniu
   najpierw runtime, a gry uruchamiać dopiero aplikacją, która odczytała manifest `.4`.
3. Zapis w `PROGRESS.md` (co, dlaczego, wersja po wycofaniu).

**Wycofanie aplikacji** do `dist/known-good/8f14caef1666/`: stara aplikacja czyta profile gier do wersji 8. Profil zapisany
z nowymi opcjami (wersja 9: „Triggery: wibracja/opór”, „Light bar”, „Przełączanie w grze: Włączone”, „Nakładka wydajności:
Rozszerzona” — ta ostatnia także przy runtime `.4`) stara aplikacja odrzuca („…zapisała go nowsza wersja”), a jedyne wyjście
w niej to „Przywróć domyślne” (kasuje wszystkie ustawienia gry). Przed wycofaniem w nowej aplikacji ustawić te opcje na
wartości domyślne (Wyłączone / Jak konsola / FPS albo Wyłączona) — zapis wraca wtedy do wersji ≤ 8. Sam pozostawiony wybór
„Klawisze przełączania” przy wyłączonym przełączaniu nie podnosi wersji (od poprawki 2026-10-29; przy zapisie ≤ 8 ginie).

Diagnostyka (`/data/prospero-win/logs/session-N.log`): `PW_WINE64 input extras trigger_rumble=… trigger_resistance=…`,
`PW_WINE64 trigger extras=<resistance|rumble|reset> mode=… status=… rc=…`, `PW_WINE64 light_bar=… status=… rc=…`,
`PW_WINE64 light_bar reset …`, `PW_WINE64 dualsense summary …`, `PW_WINE64 input switch …`, `PW_WINE64 pad state=…`.

## 6. Próby PS5 (jedno pytanie = jedna kontrola)

Przed próbami: Ustawienia PS5 → Ułatwienia dostępu → Kontrolery → „Intensywność efektu triggerów” ≠ Wył.

Regresja
1. Czy art of rally (tryb `dualsense`) startuje i steruje się jak na `.4`?
2. Czy gra w trybie Xbox (np. Trine 2) startuje i steruje się jak na `.4`?
3. Czy Options + Create przez 1 s nadal zamyka grę i wraca do aplikacji?

Podsumowanie DualSense (`ds_summary`)
4. Czy log sesji art of rally po wyjściu ma linię `PW_WINE64 dualsense summary reads=…` z `reads` > 0?
5. Czy w tej linii `light=1` (art of rally ustawia light bar)?
6. Czy po wyjściu z art of rally light bar wraca do koloru konsoli?

Triggery i light bar w trybie Xbox (`ds_extras`)
7. Gra Xbox z wibracjami i „Triggery: wibracja” 100 %: czy L2/R2 drgają razem z wibracją gry?
8. Ta sama gra: czy po ustaniu wibracji triggery wracają do zwykłego, lekkiego oporu?
9. „Opór triggerów” 50 %: czy L2/R2 stawiają wyczuwalny opór od ok. 1/3 skoku od startu gry?
10. Po wyjściu z tej gry: czy opór L2/R2 znika?
11. „Light bar” z kolorem: czy w czasie gry light bar ma ten kolor?
12. Po wyjściu: czy light bar wraca do koloru konsoli?
13. Czy log sesji ma `PW_WINE64 trigger extras=rumble … status=OK`?

Triggery w trybie DualSense (0015)
14. Ghostwire: Tokyo (profil DualSense, Adaptive Triggers = Yes): czy R2 stawia opór lub drga przy rzucaniu czaru?
15. Czy log sesji Ghostwire ma w `summary` niezerowe `effects=0x…` i `unknown=0`?

Przełączanie (`input_switch`, gra w trybie Xbox bez własnych klawiszy, z `switch_preset`, np. Hue)
16. Czy Create + △ przez 1 s zmienia light bar na żółty i daje 2 impulsy (mieszany)?
17. Czy w trybie mieszanym działają jednocześnie pad i klawisze presetu?
18. Czy kolejne Create + △ daje fiolet i 3 impulsy, a gałki/przyciski pada nie sterują już grą (tylko klawisze)?
19. Czy kolejne Create + △ daje biel i 1 impuls, a pad działa bez komunikatu „kontroler odłączony”?
20. Czy przytrzymanie Create + △ nie wywołało w grze akcji Back/Y?
21. Czy po 1,5 s light bar wraca do koloru gry/profilu (albo konsoli)?
22. Czy log sesji ma `PW_WINE64 input switch mode=…` przy każdej zmianie i `count=<n>` po wyjściu?
23. Gra w trybie DualSense z `switch = 1`: czy log ma `PW_WINE64 input switch unavailable=dualsense`, a Create + △ nic nie zmienia?

System
24. W grze Xbox: czy otwarcie menu PS i powrót nie powoduje „kontroler odłączony”/pauzy, a log ma `pad state=system`, potem `connected`?

Przełączanie, start w trybie mieszanym (gra w trybie „pad + klawisze” z włączonym przełączaniem)
25. Czy log ma `PW_WINE64 input switch start=mixed`, a klawisze presetu działają od startu (bez Create + △)?
26. Dwa przełączenia szybko po sobie (drugie przed zgaśnięciem koloru pierwszego): czy light bar zmienia się na kolor
    drugiego trybu (np. z żółtego na fiolet), a log ma dwie linie `mode=…`?

Pozycja 54 (DualSense): odznaczenie wg `research/DUALSENSE_FEATURES.md` §6 (p. 1, 3, 5, 9, 11 tamtej listy);
pozycja 56: „tak” w 16–19, 22 i 25 (albo udokumentowana blokada dla `dualsense`, p. 23).

## 7. Otwarte sprawy

- **Licznik klatek/FPS w logu sesji** (INGAME_OVERLAY.md §4.3) — pominięty: wymaga przebudowy `win32u.prx` (licznik
  prezentacji w sterowniku PS5; kontrolny `win32u.prx` tego środowiska różni się od wydania o 1 198 B) albo RADV.
- **Nakładka graficzna na kursorze VideoOut** (PC5 0001/0008/0049/0052) — pominięta: wymaga przebudowy `libvulkan.prx`
  (RADV; rewizja PS5_Mesa wydania nieznana). Potwierdzenie przełączenia jest tylko light barem i wibracją.
- Przełączanie w trybie `dualsense` niedostępne (brak hotplugu HID w procesie tytułu) — blokada udokumentowana.
- `reads` nie liczy raw input (`WM_INPUT`): gra czytająca DualSense wyłącznie przez raw input pokaże `reads=0`, choć
  pad działa (`writes`, `light`, `motors` nadal coś mówią).
- Create + △: gdy Create wciśnięto wyraźnie przed △, gra widzi krótkie Create (Back). Opóźnianie Create — tylko,
  jeśli próba 20 pokaże problem.
- Kombinacja i kolory to propozycja z rozpoznania (Create + △, 1 s) — zmiana tylko na decyzję użytkownika.
- `trigger_rumble` w trybie `dualsense` korzysta z silników z raportu gry; gra, która ustawia efekty triggerów tylko
  czasem (np. w menu „off”), już pierwszym raportem wyłącza dodatki na resztę sesji (reguła PC5).
- Wycofanie: profile z nowymi kluczami muszą zostać przepisane przez aplikację po odczycie manifestu `.4` (§5).
- Na hoście nie uruchamiano Wine z udawaną stroną tytułu (`ds5probe` — agent P) ani pełnego `make test` (bramka).

## 8. Kolejność na rano

Na hoście: runtime `.5` — pakiet `0d9b215c…942d` (z łatkami pamięci, §4a), szablon `6dfdf7f2…3b55`, `eboot.bin` `702deecd…10b7`; aplikacja
z bramki końcowej. Konsola nietknięta (runtime `.4`, aplikacja `8f14caef1666`; nowa aplikacja z bramki: `5484db7721d0`).

a) Za zgodą użytkownika, aplikacja zamknięta: `make deploy-runtime DEPLOY_ARGS=--dry-run`, potem
   `PS5_HOST=$PS5_HOST make deploy-runtime`.
b) Aktualizacja aplikacji buildem z bramki (`/usr/bin/python3 scripts/native_app.py update --host $PS5_HOST`).
c) Próby §6 po kolei: regresja (1–3) → summary (4–6) → tryb Xbox (7–13) → Ghostwire (14–15) → przełączanie (16–23) → 24.
   Przy regresji w 1–3: wycofanie do `.4` (§5). Wyniki: dziennik `PROGRESS.md`.
