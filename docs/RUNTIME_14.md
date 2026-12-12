# Runtime `0.2.0-ps5steam.14` — okno bez pierwszego planu (Horizon Zero Dawn)

[English version](en/RUNTIME_14.md)

Stan: 2026-11-03, **wdrożony na konsolę** (HTTP: 1921 plików wysłanych, 2371 bez zmian), czeka na próby F1–F3. Poprzednio `0.2.0-ps5steam.13` ([RUNTIME_13.md](RUNTIME_13.md)).
Kontrakt aplikacja ↔ runtime **bez zmian** (manifest bez nowej możliwości). Wycofanie do `.13`: §5.

| Łatka | Co | Moduł |
| --- | --- | --- |
| fork 0041 = Wine **1000** | okno pokazane, gdy żadne nie ma pierwszego planu, dostaje go (`take_foreground`); linia `focus` także stąd | `x86_64-unix/win32u.prx` |
| fork 0041 | `tools/build_wine_ps5.sh` przyjmuje numery łatek Wine do 9999 (0999 była ostatnim wolnym) | narzędzie budowy |

## 1. Objaw (aplikacja 1.0.11, runtime `.13`)

Horizon Zero Dawn (Steam 1151640): po naprawie `mfc140.dll` ([VC_REDIST.md](VC_REDIST.md)) gra startuje, VKD3D-Proton tworzy
łańcuch wymiany 1920×1080, gra pokazuje ok. 10 klatek i dalej **czarny ekran**. Pętla gry żyje: `input api … key=` rośnie
(~170 `GetKeyState`/s), CPU ~24%, bez `stall start`. Każda linia `input api … focus=0 focus_changes=0`, w całym logu
**brak** linii `focus fg=…` — okno gry nigdy nie miało pierwszego planu.

## 2. Przyczyna

Na konsoli nie ma menedżera okien. Sterownik PS5 (`dlls/win32u/ps5drv.c`) daje pierwszy plan najnowszemu pokazanemu oknu
tylko w `ps5_ProcessEvents`, a ta funkcja działa wyłącznie wtedy, gdy tytuł wpisze do potoku wejścia zdarzenie klawiatury
albo myszy (`QS_DRIVER`). Gra pokazana bez aktywacji (`SWP_NOACTIVATE`/`SW_SHOWNA` — tak robi HZD), sterowana padem (DualSense
idzie przez `libScePad`, nie przez potok), nie dostaje pierwszego planu nigdy. Gra, która czeka, aż będzie aktywną
aplikacją, po pierwszych klatkach przestaje rysować. Ten sam brak tłumaczy, czemu `report_focus` (linia `focus`) nie ruszył.

## 3. Poprawka — Wine 1000 (`take_foreground`)

W `ps5_WindowPosChanged`, gdy okno najwyższego poziomu właśnie zostało pokazane (`repaint`), po zdjęciu blokady:
- jeśli **żadne** okno nie ma pierwszego planu — `NtUserSetForegroundWindow( hwnd )`, jak zrobiłby pulpit;
- `report_focus` (linia `PW_WINE64 focus fg=…`) także stąd, więc stan widać bez wejścia z klawiatury;
- pierwsze 8 pokazanych okien w logu (liczby i flagi, bez nazw):
  `err:ps5drv:take_foreground wine-ps5: window shown: foreground none|this window|another window, flags 0x…, taken|kept|left (PW_FOREGROUND_ON_SHOW=0)`.

Okno, które już ma pierwszy plan (albo inne okno go ma), zostaje bez zmian — to samo, co `ps5_ProcessEvents` robi przy
pierwszym naciśnięciu klawisza, tylko wcześniej. **Wyłączenie:** profil gry `[debug] env = PW_FOREGROUND_ON_SHOW=0`.

## 4. Próby na PS5 (jedno pytanie = jedna kontrola)

- F1. Horizon Zero Dawn: czy po starcie widać menu/intro zamiast czarnego ekranu?
- F2. Czy log ma `window shown: foreground none, flags …, taken` i potem `PW_WINE64 focus fg=1 …`, a w `input api` `focus=0x1…`?
- F3. Jeśli dalej czarno: przepisać linie `window shown …`, `focus fg=…` i ostatnią `alive tick` (czy `vk_shown` rośnie).
- R1. Regresja: gra sterowana klawiaturą/myszą (np. Fahrenheit) i gra w trybie Xbox (np. Trine 2) działają jak na `.13`.
- R2. Gra z oknem dialogowym/startowym (np. launcher Qt) — czy okno gry po nim dostaje klawiaturę.

## 5. Artefakty, wdrożenie, wycofanie

Sumy: §6 (uzupełniane po budowie pakietu). Seria Wine: **110** łatek. Moduły różne od `.13`: tylko `x86_64-unix/win32u.prx`
(ostrzeżenie budowy „the new Wine patches change a host build” dotyczy `ps5drv.c`, którego Wine hosta nie buduje do szablonu
— prefiks bez zmian, D13).

Wdrożenie (za zgodą użytkownika, `/usr/bin/python3`, aplikacja zamknięta): `make deploy-runtime DEPLOY_ARGS=--dry-run`,
potem `PS5_HOST=$PS5_HOST make deploy-runtime`. Aplikacja bez zmian.

**Wycofanie do `.13`:**
```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.13/UPSTREAM-0.2.0-ps5steam.13.json
```
najpierw z `--dry-run`.

## 6. Sumy

| Plik | SHA-256 | Uwagi |
| --- | --- | --- |
| łatka `0041-ps5steam-a-window-shown-while-none-has-the-foregroun.patch` | `602ee51f8943c8f1b166ce31e7f1d348daf3afc1182d88327af80459c369095a` | Wine 1000 + zakres numerów do 9999 |
| `eboot.bin` | `b14c212ce293db3cef8446662210b15ea74c1e85a5701a1d50cd6ced473eba15` | build id `6dbf4cacd42667504402e7e608f4650a4c9fe10f` (zmienia się tylko commit forka) |
| `x86_64-unix/win32u.prx` | `3edf229ee74b76126d1078501d1279ad8fac5fcc2b744371080ea710d999d175` | 2 453 138 B; Wine 1000 |
| pozostałe moduły Wine | jak w `.13` | bajt w bajt |
| pakiet `ps5steam-runtime-0.2.0-ps5steam.14.zip` | `89bd25904c47a6ad7e9193eb5f779bb814827ca0f2718bca96cda3b13965727b` | 243 405 193 B, 2 363 pliki; manifest `03f108975a8cc0bd35d8b538690d7148c913491ef0afd6df9cb1caae48b57f0f` |
| szablon `ps5steam-template-0.2.0-ps5steam.14.zip` | `9f026345dcf65a30fb2198ec7df759d833b2cfbf095f5a1963ee3384007f1bb7` | treść jak `.13` (1918 plików) |

Seria Wine: 110 łatek, `e384213a30b60b594d21f57dc165454594f3c1241949b921599b9ef0b295650c`. Tytuł i `wine-ps5` zbudowane dwa
razy — sumy identyczne. Testy hosta: `test_runtime14`, `test_runtime13/12/11/10`, `test_runtime_build` (piny `.14`, 110 łatek,
seria 0001–0041), `test_runtime_deploy`, `test_runtime_prospero` — **171/171 OK** (1 pominięty); test forka
`tests/test_build_wine_ps5.py` (zakres 0100–9999) OK. Na hoście nie da się sprawdzić zachowania okna gry (próby F1–F3).
