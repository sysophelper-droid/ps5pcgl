# Runtime `0.2.0-ps5steam.6` — kółko i przyciski myszy, FAudio 26.10 (XAudio2), maska efektów DualSense, Create a zrzuty

[English version](en/RUNTIME_06.md)

Stan: 2026-10-30 (noc), **zbudowany i sprawdzony na hoście, niewdrożony**. Na konsoli `0.2.0-ps5steam.5` — `.6` wdrażamy
rano za zgodą użytkownika; wycofanie do `.5` w §5. Poprzednie wydanie: [RUNTIME_05.md](RUNTIME_05.md). Rozpoznanie zrzutów:
research/CREATE_SCREENSHOT.md.

## 0. Kontrakt aplikacja ↔ runtime — różnice względem `.5`

Wszystko z [RUNTIME_05.md](RUNTIME_05.md) §0 obowiązuje bez zmian, poza:

| Możliwość / linia | `.5` | `.6` | Aplikacja |
| --- | --- | --- | --- |
| `ds_summary`: pole `effects=` w `PW_WINE64 dualsense summary …` | `effects=0x<1–8 cyfr hex>`, bit = kod & 31 dla 0x01–0x27 (0x05 i 0x25 → ten sam bit `0x20`) | `effects=0x<16 cyfr hex>` — **zawsze dokładnie 16 cyfr**, maska 64-bit, bit = kod efektu (0x01–0x3F), np. 0x05 + 0x25 → `0x0000002000000020` | `src/runtime_launch.c` rozpoznaje format po liczbie cyfr: 1–8 = `.5`, 16 = `.6`, inne (9–15, 17+) = linia uszkodzona (jak dotąd: brak danych). `runtime.stage 859` (maska użycia) bez zmian; surowa maska w `RuntimeSessionReport.ds_effects`, `ds_effects_v6` = 1 dla `.6`. Aplikacja sprzed tej zmiany (np. `14d66c40c5c0`) traktuje linię `.6` jako uszkodzoną — brak `runtime.stage 859`, reszta działa. |
| `mouse_wheel` (nowa) | — | `[input] <przycisk> = mouse_x1 \| mouse_x2 \| mouse_wheel_up \| mouse_wheel_down \| mouse_wheel_left \| mouse_wheel_right` (przyciski boczne myszy; kółko: jeden ząbek na naciśnięcie) | Aplikacja **na razie nie pisze** tych wartości (brak wierszy w edytorze); parser `.5` odrzuciłby cały profil, więc przyszły zapis tylko gdy manifest deklaruje `mouse_wheel`. Nieznana nazwa możliwości jest dla aplikacji bitem 0 — bez skutków. |
| Fizyczna mysz USB | kółko odrzucane, 3 przyciski | kółko pionowe i poziome (`WM_MOUSEWHEEL`/`WM_MOUSEHWHEEL`, raw input, DirectInput oś Z), przyciski boczne X1/X2; kliknięcie kółka jak dotąd bit 4 → środkowy | bez zmian w aplikacji |
| `[debug] env` (diagnostyka, nazwy `PW_…` przechodzą walidator `.5` i `.6`) | — | `PW_MOUSE_WHEEL_INVERT=1` — odwraca kierunek obu kółek; `PW_CAPTURE_OFF=0` — w tej grze zrzuty i nagrywanie zostają włączone (domyślnie są zablokowane, §1, 0024; `=1` blokuje mimo pliku `capture-on`) | aplikacja ich nie pisze; ręcznie w profilu albo plik `/data/prospero-win/capture-on` |

Nowe linie logu sesji (`/data/prospero-win/logs/session-N.log`, tylko kody i liczniki):
- `PW_WINE64 hid mouse buttons new=<maska> seen=<maska>` — pierwszy raz bit przycisku poza lewym/prawym (który bit konsola daje kółku i przyciskom bocznym);
- `PW_WINE64 hid mouse wheel=<ząbki> tilt=<ząbki>` — pierwsze 3 odczyty z kółkiem (znak = kierunek);
- `PW_WINE64 hid mouse summary wheel=<ząbki> tilt=<ząbki> middle=<naciśnięcia> side=<naciśnięcia> buttons_seen=<maska>` — przy końcu gry, gdy mysz była otwarta;
- `PW_WINE64 capture off share=… init=… prohibit=… screenshot=… disable=… active=<0/1> gate=<default|env|file>` przy starcie gry i `PW_WINE64 capture on permit=… terminate=… enable=…` przy końcu — **domyślnie w każdej grze** (0024); `PW_WINE64 capture unchanged gate=<env|file>` — blokada wyłączona; `PW_WINE64 capture on skipped=pending` — wątek blokady nie skończył przed końcem gry (blokada kończy się z procesem); `PW_WINE64 capture off thread=<rc> …` — nie powstał wątek.

Kolejność wdrożenia: najpierw runtime, potem (opcjonalnie) aplikacja z nowym parserem — obie kolejności działają, bo
aplikacja nie pisze nic nowego. Aplikacja z tej gałęzi działa z `.5` bez zmian (format `.5` nadal parsowany).

## 1. Łatki forka

| Łatka | Zakres | Źródło |
| --- | --- | --- |
| 0021 | mysz: kółko, kółko poziome, przyciski boczne, diagnostyka; wiązania pada `mouse_x1/x2`, `mouse_wheel_*`; łatka Wine **0921** (sterownik PS5 w win32u) | własna |
| 0022 | `dualsense summary`: maska `effects` 64-bit, 16 cyfr | własna |
| 0023 | łatka Wine **0922** = commit Wine `c23103d80838` (FAudio 26.10) bez zmian; `build_wine_ps5.sh` buduje `xaudio2_0`–`xaudio2_9` | upstream Wine (Alexandre Julliard) / FAudio (Ethan Lee, Bart van der Werf) |
| 0024 | blokada zrzutów i nagrywania wideo konsoli na czas gry, **domyślnie włączona** (decyzja użytkownika 2026-10-30); wyłączenie: `PW_CAPTURE_OFF=0` / plik `capture-on` | własna; nazwy i wartości API wg SharpProspero (SvenGDK) |

### 0021 — mysz
Tytuł sumował kółko z rekordów `sceMouseRead` i je gubił; ujście (`pw_wine_sink`) nie miało typu zdarzenia, a sterownik
znał 3 przyciski. Teraz: nowy typ wejścia ujścia **4 = kółko** (`code` 0 pionowe / 1 poziome, `x` = ruch w jednostkach
`WHEEL_DELTA`, + od użytkownika / w prawo, ≤ 64 ząbki na odczyt), przyciski **3 = X1, 4 = X2** (bity 8 i 16 rekordu,
`SCE_MOUSE_BUTTON_OPTIONAL2/3`). Łatka Wine 0921 wysyła je jako `MOUSEEVENTF_WHEEL`/`HWHEEL` i `XDOWN`/`XUP`
(`XBUTTON1/2`) — serwer Wine robi z tego `WM_MOUSEWHEEL`, `WM_MOUSEHWHEEL`, `WM_XBUTTON*` oraz raw input (`RI_MOUSE_WHEEL`,
oś Z i przyciski 3–4 DirectInput). Starszy sterownik ignoruje typ 4 i przyciski > 2, starszy tytuł ich nie wysyła.
**Środkowy przycisk** był już przekazywany (bit 4 → `MIDDLEDOWN`); skoro w grach nie działał, możliwe, że konsola
daje kliknięciu kółka inny bit — dlatego linia `hid mouse buttons new=…` (próba M2). Znak kółka nie jest znany
z dokumentacji — linia `hid mouse wheel=…` i `mouseprobe.exe` pokażą; `PW_MOUSE_WHEEL_INVERT=1` odwraca bez przebudowy.
Wymaga przebudowy **`win32u.prx`** (pierwszy raz w pakiecie, §3a).

### 0022 — maska efektów
`effects |= 1ull << code` dla 0x01–0x3F, `snprintf("effects=0x%016llx")`, bufor linii 256 B.

### 0023 — FAudio 26.10 (wysypania GRIP w `XAudio2_7.dll`)
Diagnoza (§4b): oba wysypania GRIP (UE4, XAudio2_7) to wątek miksera FAudio — `+0xF20D` = wywołanie
`callback->OnLoopEnd` w `end_buffer` (zaraz po zwolnieniu blokad), `+0xCF52` = zapis zdekodowanych próbek
w `FAudio_INTERNAL_Convert_S16_To_F32_SSE2` (`DecodePCM16` → `decoded_audio`). Wine 490f6d5 ma FAudio **26.09**, którego
resampler pisał poza `resampled_audio`/`decoded_audio`, gdy głos grał z ratio 1, a potem zmienił wysokość (silnik
w grze wyścigowej!) — FAudio [#414](https://github.com/FNA-XNA/FAudio/issues/414), [#422](https://github.com/FNA-XNA/FAudio/issues/422),
Wine [bug 60294](https://bugs.winehq.org/show_bug.cgi?id=60294) („Multiple games crash after FAudio 26.09 import”).
Poprawki FAudio `a3b49d6`, `2ead980`, `ee01836`, `833705a`, `81a5b8a` są w FAudio 26.10, a Wine zaimportował 26.10
commitem [`c23103d80838`](https://gitlab.winehq.org/wine/wine/-/commit/c23103d80838) — łatka Wine 0922 to ten commit
bajt w bajt (SHA-256 `61ff6864…1c7781`, nakłada się czysto na 490f6d5). Budujemy z nim wszystkie `xaudio2_0`–`xaudio2_9`
(i386 + x86_64); XACT, X3DAudio, XAPOFX zostają z wydania (26.09). Bez binariów Microsoftu.

### 0024 — Create a zrzut ekranu (blokada domyślna)
Decyzja użytkownika (2026-10-30): kombinacje z Create zostają, a na czas gry wyłączamy systemowe zrzuty ekranu i nagrywanie
wideo. Szczegóły i źródła: research/CREATE_SCREENSHOT.md.
- **Domyślnie w każdej grze**, po ustawieniu środowiska Wine: `libSceShare` (sysmodule 0x010F)
  `sceShareInitialize(128 KiB, 700, 0)` + `sceShareFeatureProhibit(1|2)` (nagrywanie wideo + zrzut; Prohibit próbowany
  także, gdy Initialize odmówi — mógł być już zainicjowany), potem `libSceScreenShot` (0x009C) `sceScreenShotDisable()`.
  Przy **każdym** końcu gry (`session_end`: Options + Create, wyjście gry, powrót do aplikacji) `sceShareFeaturePermit(3)`,
  `sceShareTerminate()` (tylko po udanym Initialize), `sceScreenShotEnable()` — tylko to, co się udało.
- **Wyłączenie** (np. żeby nagrać grę): `[debug] env = PW_CAPTURE_OFF=0` w profilu gry albo pusty plik
  `/data/prospero-win/capture-on` (dla wszystkich gier). `PW_CAPTURE_OFF=1` w profilu blokuje mimo pliku (profil wygrywa).
  Plik `capture-off` z pierwszej wersji jest zbędny i nic nie robi. Log: `gate=default|env|file`.
- **Gra startuje zawsze**: wywołania systemu idą w osobnym, odłączonym wątku, raz na proces tytułu (ponowne wejście w tę
  ścieżkę w tym samym procesie nic nie robi). Zawieszone albo odrzucone `sceShareInitialize`/`Prohibit` nie wstrzymuje
  startu Wine — skutkiem jest tylko linia logu. Koniec gry cofa blokadę tylko wtedy, gdy wątek skończył; inaczej
  `capture on skipped=pending` (blokada i inicjalizacja Share kończą się z procesem tytułu, który zaraz potem się zamyka
  albo uruchamia ponownie). Brak modułu lub funkcji = pominięcie (`-1`), nigdy wywołanie przez NULL; kody bez zmian.
- `sceShareInitialize` dwa razy: w jednym procesie nie zdarza się (blokada stanu); po ponownym uruchomieniu tytułu
  (restart do launchera) to nowy proces — poprzednia inicjalizacja skończyła się z poprzednim procesem. Gdyby system
  odmówił (`init=0x8…`), Prohibit i tak jest próbowany, Terminate nie — wynik w logu (próba Z2).

## 2. Łatki i pochodzenie (SHA-256 plików w `third_party/prospero-win/patches/`)

| Łatka | Autor (zachowany) | Źródło | Możliwość | SHA-256 |
| --- | --- | --- | --- | --- |
| `0021-ps5steam-the-mouse-wheel-its-click-and-the-side-butt.patch` | sysophelper | własna; wnosi łatkę Wine `0921-win32u-ps5-the-mouse-wheel-and-the-side-buttons.patch` | `mouse_wheel` | `49ac67efa7a95a58c27c031d634c03ef13e32f79503300e9529121d5b4d799b4` |
| `0022-ps5steam-dualsense-summary-a-bit-for-every-trigger-e.patch` | sysophelper | własna | — (`ds_summary`, nowy format) | `0ea6dbc2c76b7a5d7a38b7dedf9eb7162ec8681849a82199d8df70402639cd13` |
| `0023-ps5steam-FAudio-26.10-in-the-XAudio2-modules-Wine-pa.patch` | sysophelper (łatka forka); w środku łatka Wine `0922-faudio-import-upstream-release-26-10.patch` = commit Wine `c23103d8083872c75cd4f9a5d6b54ad222177e50`, autor **Alexandre Julliard**, bajt w bajt (`61ff6864860ab23c944cd80cbc7db691893e13e29eb0993f4ad58d9ade1c7781`); poprawki FAudio: Ethan Lee (`a3b49d6`, `2ead980`, `ee01836`, `833705a`), Bart van der Werf (`81a5b8a`) | upstream Wine / FAudio (LGPL-2.1+ / zlib) | — | `a61fa38cebf669dfecd4cbf72e7878d6f8f9c87a698e0cc2056008b59763883c` |
| `0024-ps5steam-the-console-s-capture-prohibited-while-a-ga.patch` | sysophelper | własna; nazwy/wartości API wg SharpProspero (SvenGDK) — bez kodu | — (domyślnie; wyłączenie `[debug] env`/plik) | `87d2e3cbfff154508171a5016f31d1850d118df14835cca8eca85eeb97550737` |

Cała seria (upstream-patches 0001–0004 + patches 0001–0024) nakłada się przez `git am` na v0.2.0 `644e32e`.
Seria Wine: **100** łatek (98 z `.5` + 0921 + 0922), SHA-256 `d74351eafaa54b8fe199e5ceb7e24082b56533f97875b3ce498754ef99e820ac`.
Pinezki: `third_party/prospero-win/UPSTREAM.json` (`fork.patches`, `fork.previous["0.2.0-ps5steam.5"]`,
`wine_ps5.previous_modules_sha256["0.2.0-ps5steam.5"]`, `wine_ps5.wine_series.previous["0.2.0-ps5steam.5"]`,
`build.template.previous_zip_sha256["0.2.0-ps5steam.5"]`; `fork.not_carried` — FAudio dla XACT/X3DAudio/XAPOFX).

## 3. Artefakty i sumy (2026-10-30)

| Artefakt | SHA-256 | Uwagi |
| --- | --- | --- |
| `eboot.bin` (tytuł PPSA99995) | `af0595773ca559c3ee942aa56aaba12407494fec7bdfc7c379298211695a0ef1` | 168 169 B, build id `9081fc3249f6ddad069e34fa7b45680122f13e19` (`.5`: `702deecd…10b7`); dwie budowy identyczne; importy dynamiczne jak w `.5` |
| `x86_64-unix/ntdll.prx` | `56b8caae6f2f3e49971901ba70cb8681e3c4d3976e7342aceb367a2000b8b6cf` | 725 090 B (`.5`: `a98e34f5…6d4c`) — ujście: typ 4, przyciski 3–4 |
| `x86_64-unix/win32u.prx` (**nowy w pakiecie**) | `54e8394cac3662c3c261927e20b03ea879020cda478998c5e8cc114c7e03bb99` | 2 448 786 B (wydanie: `bea94442…72fb`, 2 448 674 B), §3a |
| `x86_64-windows/xaudio2_7.dll` | `25d607945f1f627815ca7761b4021180d1a15bc7ea26faa8f82991976859ebf9` | 1 695 500 B (nieprzycięty); pozostałe `xaudio2_0`–`_9` x86_64/i386 — sumy w `UPSTREAM.json wine_ps5.modules_sha256` |
| `i386-windows/xaudio2_7.dll` | `638c503bbb6ae6f033075ec79c7bce8090d6aaac735d8056d44c0ee49692ed36` | 1 413 384 B |
| pozostałe moduły Wine (`xinput1_3`, `ntdll.dll`, `dnsapi`, `wow64win`, media) | jak w `.5` | bajt w bajt |
| pakiet `ps5steam-runtime-0.2.0-ps5steam.6.zip` | `8c44479e279084bbef6e3c895c84dfa7e2c25818c57ac6ddfa8743de1a560daf` | 2 346 plików, zip 243 116 747 B (628 089 306 B rozpakowane); manifest `a7c47eda017b936e5c590882df0f3cf626a9ca51595fb88478e99dc620a71118`; dwie budowy identyczne |
| szablon `ps5steam-template-0.2.0-ps5steam.6.zip` | `522c89b74a04d8072bb165af571ef74e26c7e9e9e2c50ec5f1860401952d013c` | 1 918 plików (te same co `.5`, nowa wersja), 131 080 641 B; dwie budowy identyczne |
| lock `UPSTREAM-0.2.0-ps5steam.6.json` (w katalogu pakietu) | `c3eacbc344cc47e371b84639081d85b51eaaf852da74cc8ceb14b4d8d118cf3a` | do wycofania z `.7` |
| `mouseprobe.exe` (program testowy) | `d557d85972c4850965c5c3a35c13bfb7d74266c7c7b172b5a0582f728e89f961` | 119 296 B, `.toolchain/runtime/probes-0.2.0-ps5steam.6/` (`scripts/ds5probe/mouseprobe.c`, ten sam obraz MinGW co `ds5probe`; `ds5probe.exe` obok — bajt w bajt jak dotąd) |

Przebudowa 2026-10-30 (blokada zrzutów domyślna, nowa 0024): zmieniły się tylko `eboot.bin`, źródło łatki 0024 i manifest;
moduły Wine (druga budowa `wine-ps5` z końcową serią: te same 34 sumy) i szablon (`522c89b7…013c`) bez zmian. Poprzednie
sumy pakietu (`3fb9801d…393f`, `eboot.bin` `87939ccf…a458`) — nieaktualne, nigdy niewdrożone.

Możliwości w manifeście: `return, exit, stick_keys, dualsense, library128, vkd3d, deadzone, media, dotnet, ds_extras,
ds_summary, input_switch, mouse_wheel`. Artefakty: `.toolchain/runtime/package/0.2.0-ps5steam.6/` (`package.json`,
`SHA256SUMS`, `ps5steam-runtime.json`, `UPSTREAM-0.2.0-ps5steam.6.json`), `.toolchain/runtime/template-build/`.
Pakiet `.5` (`0d9b215c…942d`), szablon `.5` (`6dfdf7f2…3b55`) i lock `.5` — **nietknięte**.

Kolejność budowy (logi `logs/runtime06/` w drzewie roboczym): `verify` → `title` → `wine-ps5` (ok. 11 min) → `title`
(druga, ta sama suma) → `wine-ps5` (druga, te same 34 moduły) → `template-overlay` (2×) → `package` (2×).

### 3a. `win32u.prx` — pierwszy raz w pakiecie
Kontrolny `win32u.prx` (v0.2.0, 88 łatek, to samo środowisko) różni się od wydania o 1 198 B przy tym samym rozmiarze —
dotąd powód, by go nie wysyłać. Rozpoznanie tej nocy: wszystkie różnice w kodzie leżą w **dwóch funkcjach FreeType
`freetype_load_font` i `AddFontToList`** (`dlls/win32u/freetype.c`) i są różnicą generowania kodu (kolejność/rejestry
instrukcji, ta sama logika — porównanie disassemblera), plus nagłówek/sumy. Żadna łatka `.5` nie dotyka win32u, więc
`win32u.prx` `.5`-owej budowy = kontrolny. W `.6` dochodzi tylko 0921: porównanie tablic symboli `win32u.shared.elf`
(kontrolny vs `.6`, 2 996 funkcji) — jedyna funkcja o innym rozmiarze to `ps5_ProcessEvents` (1 445 → 1 541 B; plus
statyczne kopie `wine_dbg_log`/`wine_dbg_sprintf` z tej samej jednostki). Ryzyko: czcionki (dwie funkcje FreeType) — próba R4 (§6).

### 3b. Moduły XAudio2
`xaudio2_0`–`xaudio2_9` z budowy (`build_wine_ps5.sh`, MinGW z obrazu `ps5steam-runtime-wineps5:2`, ten sam, którym
pozostałe moduły PE wychodzą jak w wydaniu poza znacznikiem czasu), nieprzycinane (jak `dnsapi`/`ntdll` — symbole pomogą
przy następnym wysypaniu). Ładowane z `win/wine/lib/wine/<arch>-windows/` jak `xinput1_3.dll` (moduł wbudowany z katalogu
bibliotek wygrywa z kopią w prefiksie — tak działa DualSense od `.3`), więc szablon prefiksu się nie zmienia.

## 4. Próby na hoście

- **Tytuł** (`build-title.sh`, Docker): testy forka przechodzą (`test_pw_game_profile` — wiązania `mouse_x1/x2`,
  `mouse_wheel_*`, odrzucenie `mouse_wheel`; `test_pw_wine_display` — ząbek kółka tylko przy naciśnięciu, X2, maska
  `effects` 64-bit i linia z 16 cyframi, 0x05 i 0x25 osobno; `test_pw_dualsense`, `test_native_contract.py`,
  `test_title_identity.py`). `eboot.bin` ma teksty linii §0; importy dynamiczne identyczne z `.5` (pierwsza wersja
  używała `access()` — nowy import, zamienione na `stat()`). Druga budowa: ta sama suma.
- **Testy hosta forka na Macu** (clang): `test_pw_hid` (przyciski 3–4), `test_pw_hid_ps5` (kółko + tilt, surowe bity,
  linie `mouse buttons new=`/`mouse wheel=`, liczniki; 0024 z atrapami: bramka `pw_capture_ps5_gate` — domyślnie blokada,
  wyłączenie przez env `0` i przez plik, env `1` wygrywa z plikiem; brak modułów, oba, odmowa Share, odmowa Initialize),
  `test_pw_wine_sink` (typ 4 i przyciski 3–4 przyjęte, kółko 0 / poza zakresem / `code` 2 odrzucone), `test_pw_wine_display`,
  `test_pw_game_profile`, `test_pw_dualsense`, `test_pw_pad_ps5` — OK.
- **Wine PS5** (`wine-ps5`): `wine ps5 patch series passed: 100 patch(es)`; testy dmem, DualSense, sink, display, pad
  przechodzą; łatka 0921 nakłada się `git apply` w budowie i w kontroli `host-effect` (poprawka kontrolera: łatki bez
  nagłówka `diff --git`, np. 0670, też są nakładane — `docker/runtime/build-wine-ps5.sh`). Druga budowa: 34 wysyłane moduły
  bajt w bajt. `host-effect`: 0921 tylko w `WINE_PS5_USER_DRIVER`, 0922 zmienia FAudio także dla Wine hosta (szablon nie
  wymaga zmian — §3b).
- **Testy projektu**: `tests.test_runtime06` 8/8 (lock, autorzy, 0922 = commit Wine bajt w bajt po SHA-256, 0921, moduły,
  linie kontraktu, artefakty), `tests.test_runtime_build` 69/69 (w tym `Runtime04Artifacts` na pakiecie i szablonie
  **`.6`** kodem konsoli `src/runtime_prospero.c`: manifest, pełna kontrola plików, prefiks z `.6`, odświeżenie prefiksów
  `.3`/`.4`), `tests.test_runtime05_pad` 10/10 (artefakty `.5` względem ich własnego locka), `tests.test_runtime04_pad`,
  `tests.test_runtime_deploy`, `tests.test_ds5probe`, `tests.test_runtime_launch` 11/11 (nowy
  `test_runtime_06_effects_mask`), `tests.test_game_launch`, `tests.test_runtime_prospero` — wyniki w raporcie nocy.
- **Wdrożenie na sucho** (bez konsoli): `runtime_deploy.py --dry-run` przyjmuje źródła `.6` (2 358 + 1 919 pozycji,
  696,1 + 369,4 MB) i z `--lock …/UPSTREAM-0.2.0-ps5steam.5.json` źródła `.5` (2 354 + 1 919).
- `mouseprobe.exe`: kompilacja MinGW `-Werror` OK; `--selftest` pod hostowym Wine szablonu **nie zadziałał** — Wine hosta
  nie ma sterownika grafiki (okno się nie tworzy, tak samo `ds5probe --window`: `window ok=0`).
- Nie uruchamiano: pełnego `make test` (bramka), Wine na hoście z udawaną stroną tytułu (sterownik PS5 z 0921).

### 4b. Analiza wysypań GRIP
Logi sesji GRIP (`session-5/6`) nie zostały zachowane na Macu — tylko przesunięcia z [GAME_COMPATIBILITY.md](GAME_COMPATIBILITY.md).
Disassembler `XAudio2_7.dll` (x86_64) z wydania: `+0xF20D` `call *0x10(%rbx)` = `OnLoopEnd` (offset 0x10 struktury
`FAudioVoiceCallback`) po trzech `FAudio_PlatformUnlockMutex`; `+0xCF52` `movss %xmm0,(%rax,%rdx,2)` = pętla skalarna
`Convert_S16_To_F32_SSE2` (zapis). Oba miejsca to pamięć sterty, którą mógł wcześniej nadpisać przepełniony resampler.
Rozważony też wyścig w `FAudio_INTERNAL_DecodeBuffers` (`dst`/`buffer` liczone przed `start_buffer`, który zwalnia blokady
na czas `OnBufferStart`) — realny w kodzie, ale słabo pasuje (`XA2VoiceImpl` nie jest zwalniany w czasie gry, realokacje
rzadkie); nie łatany (nie ma go upstream).
**Pewność: ok. 75 %**, że 26.10 usuwa wysypania GRIP (ten sam wzorzec co w zgłoszeniach #414/#422: wątek miksera, zapis
poza buforem po kilku minutach, gry z modulacją wysokości); ok. 15 %, że przyczyna jest inna (wtedy: log z adresem błędu,
`[debug] winedebug = +xaudio2` krótko).

## 5. Wdrożenie (rano, tylko za zgodą użytkownika) i wycofanie

0. Aplikacja na konsoli zamknięta, żadna gra w toku; polecenia łączące się z PS5 — `/usr/bin/python3`.
   `runtime_deploy` bierze wersję z `third_party/prospero-win/UPSTREAM.json` drzewa, w którym go uruchomiono — `.6`
   wdrażać z drzewa po scaleniu tej gałęzi (albo z `.local/night-2026-10-30/tree-rt`); główne drzewo przed scaleniem wdraża `.5`.
1. **Runtime `.6`**: `make deploy-runtime DEPLOY_ARGS=--dry-run`, potem `PS5_HOST=$PS5_HOST make deploy-runtime`
   (domyślnie `--transport auto`: FTP 2121, a gdy wyłączony — menedżer plików 8888; wymuszenie
   `PS5_HOST=$PS5_HOST make deploy-runtime TRANSPORT=http`). Po porównaniu sum wysyłane są tylko zmienione pliki: `eboot.bin`,
   `ntdll.prx`, `win32u.prx`, 20 × `xaudio2_*.dll`, manifest, źródła łatek; szablon `.6` to nowy katalog (~369 MB, treść jak `.5`).
2. **Aplikacja** (opcjonalnie, parser `effects`): build z tej gałęzi po bramce końcowej. Bez niej `.6` działa, tylko
   `runtime.stage 859` znika (linia summary nierozpoznana).
3. Pierwsza gra po wdrożeniu odświeża `drive_c/windows` prefiksu z szablonu `.6` (te same pliki co `.5`).
   Od `.6` zrzuty ekranu i nagrywanie wideo konsoli są w grach **domyślnie zablokowane** (0024); kto chce nagrywać —
   pusty plik `/data/prospero-win/capture-on` (menedżer plików 8888 / FTP) albo `[debug] env = PW_CAPTURE_OFF=0` w profilu gry.
4. `mouseprobe.exe` (próby M): skopiować `.toolchain/runtime/probes-0.2.0-ps5steam.6/mouseprobe.exe` jako grę lokalną
   (jak `ds5probe.exe`, research/DS5PROBE.md).

**Wycofanie do `.5`** (regresja startu gier, myszy, czcionek, dźwięku):
1. Aplikacja zamknięta; `/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock
   .toolchain/runtime/package/0.2.0-ps5steam.5/UPSTREAM-0.2.0-ps5steam.5.json` (najpierw z `--dry-run`).
   Przywraca `eboot.bin`, `ntdll.prx`, `win32u.prx` i `xaudio2_*.dll` z wydania/`.5` oraz szablon `.5`.
2. Aplikacja zostaje (nie pisze nic, czego `.5` nie zna). Profile z ręcznie dopisanym `mouse_x1`/`mouse_wheel_*` —
   usunąć te linie (parser `.5` odrzuci profil). `[debug] env = PW_…` jest dla `.5` nieszkodliwe.
3. Pliki `/data/prospero-win/capture-on`/`capture-off` dla `.5` nic nie znaczą (można zostawić). Na `.5` zrzuty przy Create wracają.
4. Zapis w `PROGRESS.md`.

Kopie budowy `.5` (wejścia pakietu): `.toolchain/runtime/archive/0.2.0-ps5steam.5-build/` (tytuł, `wine-ps5/patched`);
pakiet `.5`, szablon `.5` i lock `.5` bez zmian w `.toolchain/runtime/package/0.2.0-ps5steam.5/` i `template-build/`.

## 6. Próby PS5 (jedno pytanie = jedna kontrola)

Regresja
- R1. Czy gra w trybie Xbox (np. Trine 2) startuje i steruje się jak na `.5`?
- R2. Czy art of rally (tryb `dualsense`) startuje i działa jak na `.5`?
- R3. Czy Options + Create przez 1 s nadal zamyka grę i wraca do aplikacji?
- R4. Czy teksty w grze z czcionkami Windows (np. menu Brothers / gra GDI) wyglądają jak na `.5` (nowy `win32u.prx`)?
- R5. Czy log sesji nie ma `pw_wine_dl: cannot open` dla `win32u`/`xaudio2_*`?

Mysz (fizyczna mysz USB; `mouseprobe.exe` albo gra przewijająca kółkiem, np. strategia/menu z listą)
- M1. `mouseprobe.exe`: czy obrót kółka w górę daje w kolumnie „Komunikaty okna” `WM_MOUSEWHEEL` z sumą rosnącą (+120 na ząbek)?
- M2. Czy wciśnięcie kółka zaznacza „środkowy (kółko): WCIŚNIĘTY”? (jeśli nie — linia `hid mouse buttons new=…` z logu)
- M3. Czy przyciski boczne dają X1/X2 (jeśli mysz je ma)?
- M4. Czy kolumny „Raw input” i „DirectInput 8” też liczą kółko i przyciski?
- M5. Czy kółko poziome (pochylenie kółka, jeśli mysz ma) daje `WM_MOUSEHWHEEL`?
- M6. W grze: czy kółko przewija/przybliża tak, jak w grze na PC (kierunek zgodny)? Jeśli odwrotnie — `[debug] env = PW_MOUSE_WHEEL_INVERT=1` i powtórzyć.
- M7. Czy log sesji ma `PW_WINE64 hid mouse summary wheel=<n> … buttons_seen=…` po wyjściu?

Dźwięk (GRIP)
- A1. Czy GRIP gra > 10 min (najlepiej 15) bez wysypania?
- A2. Czy dźwięk silnika i muzyka grają jak na `.5` (bez trzasków/zaników)?
- A3. Jeśli GRIP się wysypie: czy log ma `Unhandled page fault` w `xaudio2_7`? (zapisać adres i linię, pobrać log)

DualSense (`ds_summary`)
- D1. God of War (tryb `dualsense`): czy po wyjściu log ma `dualsense summary … effects=0x<16 cyfr>`?
- D2. Czy aplikacja (z nowym parserem) emituje `runtime.stage 859` jak na `.5`?

Create → zrzuty i nagrywanie (0024, blokada domyślna; bez pliku `capture-on`, profil bez `PW_CAPTURE_OFF`)
- Z1. Czy gra startuje normalnie, a log ma `PW_WINE64 capture off … gate=default` — z jakimi `init=`, `prohibit=`, `disable=`, `active=`?
- Z2. W grze: czy Create (krótko, potem Create + △ / Options + Create) **nie** zapisuje zrzutu ekranu? Co widać (nic, komunikat „nie można przechwycić”, menu Create)?
- Z3. W grze: czy z menu Create **nie** da się zapisać klipu wideo (nagranie od teraz)?
- Z4. W grze: czy z menu Create **nie** da się zapisać nagrania ostatniej rozgrywki?
- Z5. Z plikiem `/data/prospero-win/capture-on` (albo `[debug] env = PW_CAPTURE_OFF=0`): czy log ma `capture unchanged gate=file` (`env`) i czy zrzut przy Create znów się zapisuje?
- Z6. Po wyjściu z gry (Options + Create): czy log ma `capture on permit=… enable=…` i czy Create w systemie (poza grą) znów robi zrzuty?

## 7. Otwarte sprawy

- ~~Kierunek kółka~~ i ~~środkowy przycisk~~ — **potwierdzone 2026-11-02** (runtime `.13`, Fahrenheit: Indigo Prophecy): przewijanie
  kółkiem w grze działa w dobrym kierunku, wciśnięcie kółka działa jako środkowy przycisk; log
  `hid mouse summary wheel=9 tilt=0 middle=2 side=0 buttons_seen=0x7` (M2, M6, M7).
- Edytor „Sterowanie” w aplikacji nie oferuje jeszcze `mouse_x1/x2` ani `mouse_wheel_*` (bramka `mouse_wheel` gotowa).
- XACT/X3DAudio/XAPOFX nadal FAudio 26.09 (brak zgłoszeń), wyścig w `DecodeBuffers` nie łatany (§4b).
- Zrzuty ekranu: blokada domyślna działa tylko, jeśli system przyjmie wywołania od tytułu podpisanego „fake” (nieznane do prób Z1–Z4); naciśnięcie Create i tak trafia do systemu (możliwy komunikat). Decyzja użytkownika: kombinacje z Create zostają (research/CREATE_SCREENSHOT.md §5).
- `mouseprobe.exe` nie uruchomiony pod Wine hosta (hostowy Wine szablonu nie ma sterownika grafiki — tak samo `ds5probe`).
