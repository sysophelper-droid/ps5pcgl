# Runtime `0.2.0-ps5steam.7` — filmy MCI (A.D. 2044) i blokada zrzutów, która się ładuje

[English version](en/RUNTIME_07.md)

Stan: 2026-10-30, **zbudowany i sprawdzony na hoście, niewdrożony**. Na konsoli `0.2.0-ps5steam.6` (działa; GRIP cały
wyścig bez wysypania) — `.7` wdrażamy za zgodą użytkownika; wycofanie do `.6` w §4. Pełny opis `.6`:
[RUNTIME_06.md](RUNTIME_06.md). Kontrakt aplikacja ↔ runtime **bez zmian** względem `.6` (§0 tam): żadnej nowej
możliwości ani klucza profilu, aplikacja się nie zmienia.

## 1. Zmiany względem `.6`

| Łatka forka | Co | SHA-256 |
| --- | --- | --- |
| `0025-ps5steam-MCI-AVI-plays-to-the-length-it-reports-Wine.patch` | łatka Wine **0923** (`mciavi32`) + `build_wine_ps5.sh` buduje `mciavi32.dll` (i386, x86_64) | `cd7f09664b27f53abf261d2cb11bd6bf3097cd69572e5106bbb04ebcb5f840b4` |
| `0026-ps5steam-load-the-capture-modules-before-the-data-gr.patch` | `pw_hid_ps5_preload` ładuje także `libSceShare` i `libSceScreenShot` przed nadaniem `/data` | `357bfda8f8e350b1d21308e15d4a987d7fb58e29b7e33f509f08bb6c48d7a0f3` |

Autor obu: sysophelper. Seria Wine: **101** łatek (100 z `.6` + 0923), SHA-256 `a4493c33b0564fa06008c89ccb42d23fbae70ad7e5f8428cfd96e39a2218c8e2`.

### 0025 / Wine 0923 — A.D. 2044: „brak zainstalowanych sterowników multimedialnych”
Diagnoza z logu `+mci,+mciavi` (`logs/ad2044/run3-session-5.log`): gra wysyła `MCI_PLAY` (urządzenie 6, flagi 0x0d =
`MCI_NOTIFY|MCI_FROM|MCI_TO`, od 0 do 2095), Wine zwraca `0x11a` = `MCIERR_OUTOFRANGE`. `INTRO0.AVI`: avih
`dwTotalFrames` = 2095, strh vids `dwLength` = 2086, w indeksie 2086 klatek. W Wine `MCI_STATUS_LENGTH` zwraca
`mah.dwTotalFrames` (2095, `info.c`), a Play/Seek/Step odrzucają klatkę > `dwPlayableVideoFrames`, które
`MCIAVI_GetInfoVideo` przycina do liczby klatek w indeksie (2086) — Wine przeczy sam sobie.

Poprawka: `MCIAVI_ClampToPlayable` — klatka docelowa **większa niż `dwPlayableVideoFrames`, ale nie większa niż
`mah.dwTotalFrames`** staje się `dwPlayableVideoFrames`; powyżej `dwTotalFrames` nadal `MCIERR_OUTOFRANGE`, plik
o zgodnych liczbach — bez zmian. Dotyczy Play (`MCI_TO`), Seek (`MCI_TO`) i **Step** (spójnie: Seek i Step do tej samej
pozycji dają ten sam wynik; inaczej gra krokująca do podanej długości dostałaby ten sam błąd).
Bezpieczeństwo końca `dwPlayableVideoFrames`: to ten sam koniec, którego Play używa bez `MCI_TO` (`dwToFrame =
dwPlayableVideoFrames`); odtwarzacz kończy przy `dwCurrVideoFrame >= dwToVideoFrame` (`<` w pętli klatek), a
`MCIAVI_PaintFrame` dla pozycji ≥ `dwPlayableVideoFrames` maluje ostatnią klatkę z indeksu — żadnego odczytu poza
`lpVideoIndex`. Upstream Wine (master, 2026-10; ostatnie zmiany końca pozycji: Akihiro Sagawa `e2705a12`, `0380c732`,
`ab0624ba`, 2026-03 — są już w 490f6d5) ma te same sprawdzenia; w bugzilli brak zgłoszenia — poprawka własna.
`mciavi32.dll` ładuje się z `win/wine/lib/wine/<arch>-windows/` (wbudowana z katalogu bibliotek wygrywa z kopią w
`system32` prefiksu — potwierdzone też na hoście `+loaddll`), szablon bez zmian.

### 0026 — blokada zrzutów (0024) naprawdę działa
Log `.6` z konsoli: `capture off share=0x80020063 init=0xffffffff prohibit=0xffffffff screenshot=0x80020063
disable=0xffffffff active=0 gate=default` — po nadaniu `/data` system nie ładuje modułów (ten sam `0x80020063` co
klawiatura przed wczesnym ładowaniem; aplikacja na PS5 potwierdziła to samo). `pw_hid_ps5_preload` (`wine64_main.c`,
przed `open_library`) ładuje teraz wszystkie 4 moduły tabeli — klawiatura, mysz, `libSceShare` (0x010F),
`libSceScreenShot` (0x009C) — samym `sceSysmoduleLoadModule` (bez Initialize), z linią `PW_WINE64 hid preload <nazwa>
id=… status=… handle=…` dla każdego. Późniejsze `load()` w `pw_capture_ps5_off` bierze uchwyt
(`sceSysmoduleGetModuleHandleInternal`). Reszta 0024 bez zmian (domyślnie włączona, osobny wątek, wyłączenie
`PW_CAPTURE_OFF=0` / plik `capture-on`, Permit/Enable przy końcu gry — [RUNTIME_06.md](RUNTIME_06.md) §1).

## 2. Artefakty i sumy (2026-10-30)

| Artefakt | SHA-256 | Uwagi |
| --- | --- | --- |
| `eboot.bin` | `40a64f0446e48f157ccec92407ae69cf3faf93547d6c81180ccaa48a7313dffb` | 168 457 B, build id `e12f6484c2b357225f02c1cd4f7d3263491de570` (`.6`: `af059577…0ef1`); importy dynamiczne jak w `.6` |
| `x86_64-windows/mciavi32.dll` (**nowy w pakiecie**) | `ea6ad534579bbe4eb4366e9d8af948e1ee15a6eb2538322610e9d464502a76d8` | 413 627 B, nieprzycięty (jak `dnsapi`) |
| `i386-windows/mciavi32.dll` (**nowy w pakiecie**) | `0fc45cc3283c34acc617e76aae13268874ff179a048853c97efeb866a959a702` | |
| pozostałe moduły Wine (34) | jak w `.6` | bajt w bajt |
| pakiet `ps5steam-runtime-0.2.0-ps5steam.7.zip` | `92cea7e5cbfdb5b600ea65be081772498835673745e8b743f9d786ae7570e54e` | 243 289 457 B (628 726 923 B rozpakowane); manifest `25c64fa933f67c2912a6a0a13614626a885346cd7eb1369d8da5d8bcce56de7d` |
| szablon `ps5steam-template-0.2.0-ps5steam.7.zip` | `e5fec8efec26fdf5bde0df054568434555560dcd81dc33a1db00e54e73fe80a1` | 1 918 plików (treść jak `.6`, nowa wersja) |
| lock `UPSTREAM-0.2.0-ps5steam.7.json` (w katalogu pakietu) | `b522fd783a44e1e77ec571676ad904b83a882eb94f905a1f1bfa7c030ebacc64` | |
| `mcitest.exe` + `mismatch.avi` (próba hosta) | `.toolchain/runtime/probes-0.2.0-ps5steam.7/SHA256SUMS` | `scripts/mcitest/` |

Powtarzalność: dwie budowy tytułu (ta sama suma), dwie `wine-ps5` (te same 36 modułów), dwa `template-overlay`, dwa
`package` — sumy identyczne. Artefakty `.6` (pakiet `8c44479e…0daf`, szablon `522c89b7…013c`, lock) i `.5` nietknięte;
wejścia budowy `.6`: `.toolchain/runtime/archive/0.2.0-ps5steam.6-build/`.

## 3. Próby na hoście

- `scripts/mcitest` (`make_avi.py`: AVI 8×8 z avih `dwTotalFrames` 12, strh `dwLength` i indeksem 10; `mcitest.c`:
  open, `MCI_STATUS_LENGTH`, seek/step/play do długości, do długości + 1 i do klatek z indeksu; `wine-check.sh`: Wine
  hosta szablonu ze sterownikiem grafiki `null`). **Kontrola** (mciavi32 Wine hosta, bez 0923): długość 12, seek/step/play
  do 12 → `0x11a` (błąd A.D. 2044 odtworzony). **Z 0923** (`mciavi32.dll` x86_64 tej budowy podmontowany w miejsce
  kopii hosta, `+loaddll` potwierdza wbudowaną z katalogu bibliotek): wszystkie sprawdzenia OK — do 12 przyjęte, do 13
  nadal `0x11a`, odtwarzanie z czekaniem kończy się poprawnie (`mcitest ok`).
- Tytuł: testy forka w `build-title.sh` przechodzą; `test_pw_hid_ps5` (Mac, clang) OK.
- Wine PS5: `wine ps5 patch series passed: 101 patch(es)`, testy dmem/DualSense/sink/display/pad OK.
- Testy projektu: `tests.test_runtime07` (lock, 0923 w 0025, tylko `mciavi32` zmienione względem `.6`, preload, AVI
  o niezgodnych nagłówkach; `MCITEST_WINE=1` — kontrola i poprawka pod Wine hosta), `tests.test_runtime06` (`.6`
  względem własnego locka), `tests.test_runtime_build`, `tests.test_runtime_deploy`, `tests.test_runtime_prospero` — wyniki w raporcie.
- `runtime_deploy.py --dry-run` (bez konsoli): źródła `.7` (2 360 + 1 919) i z `--lock …/UPSTREAM-0.2.0-ps5steam.6.json` `.6`.

## 4. Wdrożenie (za zgodą użytkownika) i wycofanie

1. Aplikacja zamknięta, `/usr/bin/python3`: `make deploy-runtime DEPLOY_ARGS=--dry-run`, potem
   `PS5_HOST=$PS5_HOST make deploy-runtime` (z głównego drzewa; `--transport auto` / `TRANSPORT=http`). Wysyłane:
   `eboot.bin`, 2 × `mciavi32.dll`, manifest, źródła łatek; szablon `.7` to nowy katalog (~369 MB, treść jak `.6`).
2. Aplikacja bez zmian.
3. **Wycofanie do `.6`**: `/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock
   .toolchain/runtime/package/0.2.0-ps5steam.6/UPSTREAM-0.2.0-ps5steam.6.json` (najpierw `--dry-run`) — przywraca
   `eboot.bin` `.6`, `mciavi32.dll` z wydania i szablon `.6`. Profile i pliki `capture-on` bez zmian. Zapis w `PROGRESS.md`.

## 5. Próby PS5 (jedno pytanie = jedna kontrola)

A.D. 2044 (GOG)
- F1. Czy po starcie leci film intro (`INTRO0.AVI`) zamiast komunikatu o braku sterowników multimedialnych?
- F2. Czy film dochodzi do końca (ostatnie ~9 klatek bez obrazu z indeksu to ułamek sekundy) i gra przechodzi dalej (menu)?
- F3. Czy log sesji (z `[debug] winedebug = +mci`) ma przy `MCI_PLAY` urządzenia 6 wynik `00000000` zamiast `0000011a`?

Zrzuty i nagrywanie (0024 + 0026; bez pliku `capture-on`, profil bez `PW_CAPTURE_OFF`)
- Z1. Czy log ma `PW_WINE64 hid preload libSceShare … handle=<≥0>` i `… libSceScreenShot … handle=<≥0>`, a przy starcie gry `PW_WINE64 capture off … active=1 gate=default` (z jakimi `init=`, `prohibit=`, `disable=`)?
- Z2. W grze: czy Create (krótko, potem Create + △ / Options + Create) **nie** zapisuje zrzutu? Co widać (nic, komunikat, menu Create)?
- Z3. W grze: czy z menu Create **nie** da się zapisać klipu wideo?
- Z4. W grze: czy z menu Create **nie** da się zapisać nagrania ostatniej rozgrywki?
- Z5. Z plikiem `/data/prospero-win/capture-on` (albo `[debug] env = PW_CAPTURE_OFF=0`): czy log ma `capture unchanged gate=file` (`env`) i zrzut przy Create znów się zapisuje?
- Z6. Po wyjściu z gry: czy log ma `capture on permit=0 … enable=0` i Create w systemie znów robi zrzuty?

Regresja
- R1. Czy GRIP i gra w trybie Xbox startują i działają jak na `.6`?
- R2. Czy klawiatura i mysz USB działają jak na `.6` (preload ładuje teraz 4 moduły)?

## 6. Pewność i ryzyka

- **A.D. 2044 (0923): wysoka**, że `MCI_PLAY` przejdzie (błąd odtworzony i usunięty na hoście tym samym `mciavi32.dll`).
  Nieznane: czy film dalej się wyświetli (Cinepak przez `msvfw32`/ICM, okno MCI w sterowniku PS5) i czy pozostałe
  `Bad uDeviceID` z logu nie zatrzymają gry — wtedy następny log `+mci,+mciavi,+msvideo`.
- **Zrzuty (0026): średnia**, że moduły się załadują (ten sam mechanizm co klawiatura, potwierdzony na konsoli);
  **nieznana**, czy system przyjmie Prohibit/Disable od tytułu „fake” — zobaczymy w `prohibit=`/`disable=` (Z1). Start gry
  nie zależy od wyniku (osobny wątek). Załadowanie `libSceShare`/`libSceScreenShot` bez Initialize w każdym starcie
  tytułu — niskie ryzyko.

## Wynik prób PS5 (2026-11-01)

Wdrożony z aplikacją `4410b01e5859`. F (A.D. 2044 — intro), Z (zrzuty i nagrywanie zablokowane w grze, po wyjściu działają; skuteczny `sceScreenShotDisable`, `libSceShare` bez efektu), R1–R2 (GRIP, klawiatura i mysz USB w grze) — **zaliczone** (użytkownik).
