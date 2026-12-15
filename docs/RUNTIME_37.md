# Runtime `0.2.0-ps5pcgl.37` — nakładka wydajności dla każdego API i limit klatek

[English version](en/RUNTIME_37.md)

Data: 2026-12-13 (T4), uzupełnione 2026-12-14 (T5). Poprzednie wydanie: [RUNTIME_36.md](RUNTIME_36.md). Zmieniają się tytuł
(`eboot.bin`, host `pw.bin`), `libvulkan.prx` (RADV z nową łatką + rogi nakładki, ograniczona blokada kursora i zatrzymanie
flipów przy wyjściu w `wine/ps5/pw_vulkan_radv.c`) i `ntdll.prx` (nowy eksport `pw_wine_set_present_pace`: czekanie limitu GDI
przed blokadą ujścia, `wine/ps5/pw_wine_sink.c`; łatka Wine **1260** na żądanie, §6); `pw_child.elf`, DXVK, VKD3D-Proton i
zawartość prefiksu bez zmian (szablon `.36` pod nową wersją). Nowa możliwość **`hud`** (bit 7). Funkcja dla gracza:
[PERF_OVERLAY.md](PERF_OVERLAY.md). T5 dopisał menu w grze na kursorze (§7), poprawki po weryfikacji T4 (§8), pakiet in-title,
wydanie z szablonem jako osobnym zasobem i przypięcie (§9), a po przeglądzie poprawki §10. Pierwsze wydanie z publicznymi
nazwami `ps5pcgl`: do 2026-12-14 (nieopublikowane) nazywało się `0.2.0-ps5steam.37`; te same pliki pod nową nazwą — §11,
[REBRAND.md](REBRAND.md). Starsze wpisy tabel §4 i §10 opisują przebiegi pod starą nazwą. Odbiór i próby na konsoli: prywatne
notatki weryfikacji (niepublikowane).

| Łatka | Co |
| --- | --- |
| fork **0107** | nakładka wydajności na kursorze 1 VideoOut dla każdego API (`[hud]`), limit klatek (`[display] fps_limit`: `PW_FPS_LIMIT` dla RADV, klatki GDI w `pw_wine_present` ntdll przed blokadą ujścia), rogi `pw_videoout_overlay` (blokada kursora najwyżej ~50 ms), kursor na wyjściu tytułu, opróżnianie przy wyjściu z zatrzymaniem flipów RADV, moduł `native/pw_perf_hud.c` z testem hosta |
| fork **0108** | łatka Wine **1260**: przestrzeń adresowa podawana grze kończy się tam, gdzie tytuł może mapować — tylko z `PW_PS5_VIRTUAL_LIMIT=1` (§6) |
| fork **0109** | nieudane ukrycie nakładki przy adresie WWW jest ponawiane; pełnoekranowy obraz QR nigdy pod nakładką (§8) |
| fork **0110** | menu w grze na kursorze VideoOut dla VKD3D-Proton, Zink i GDI (§7) |
| RADV **0016** | wątek flipów trzyma łańcuch wymiany przy `PW_FPS_LIMIT` flipów na sekundę — co N-ty vblank, gdy liczba dzieli odświeżanie, inaczej zegarem (`wsi_common_videoout_limit.h`); `wsi_videoout_stop_flips` dla opróżniania przy wyjściu |

## 0. Kontrakt aplikacja ↔ runtime

Możliwość `hud` (bit 7, w `docker/runtime/runtime_manifest.py` od `.4`, dotąd nieogłaszana) obejmuje **oba** nowe klucze; bitów
32-bitowej maski już nie ma, więc limit klatek nie ma osobnego. Aplikacja zapisuje je tylko dla runtime'u z `hud` (parser `.36`
odrzuca nieznany klucz i nieznaną sekcję, profil by nie wystartował).

| Klucz | Wartości | Domyślnie | Znaczenie |
| --- | --- | --- | --- |
| `[display] fps_limit` | `1`–`240`, `off`, `0` | brak limitu | tytuł ustawia `PW_FPS_LIMIT=<n>`, chyba że ustawił go wiersz `[debug] env`; GDI: wątek gry czeka w `pw_wine_present` przed blokadą ujścia |
| `[hud] show` | `on`/`off` (`true`/`false`, `1`/`0`) | `off` | nakładka wydajności na kursorze 1 VideoOut |
| `[hud] corner` | `top_left`, `top_right`, `bottom_left`, `bottom_right` | `top_left` | róg obrazu gry (margines 1/24 wysokości) |
| `[hud] size` | `1`, `2` | `2` | `2` = powiększenie 2× wyświetlacza (128×128) |

Każdy klucz raz, sekcja `[hud]` raz (inaczej profil odrzucony). Aplikacja (`src/game_launch.c`): „Nakładka wydajności: Włączona” →
`[hud] show = on` z rogiem i rozmiarem z Ustawień oraz `show_fps = false`; „Rozszerzona” → HUD DXVK dla DXVK, `[hud]` dla innych
API; „Limit klatek” profilu albo Ustawień → `fps_limit` (40 tylko przy `refresh = 120`, inaczej brak wiersza i
`fps_limit_dropped`). Raport uruchomienia: `overlay` = 3 (nakładka z kursora), `fps_limit` (zapisana liczba).

Logi tytułu (same kody i liczby): `PW_WINE64 fps_limit=<n> from=profile|env`, `PW_WINE64 hud show=1 corner=<0-3> size=<1|2>
cpus=<n> cpu_temp=<0|1> soc_temp=<0|1>`, `PW_WINE64 hud draw on=vulkan|title rc=<n>` i `PW_WINE64 hud hide for=url rc=<n>`
(razem najwyżej 6), na końcu `PW_WINE64 hud summary show= draws= failed= cpus= cpu_temp= soc_temp= hide= gdi_limit= gdi_paced=
gdi_waited= gdi_late=` (`-1`: liczniki nieodczytane w ~50 ms). RADV: `wsi/videoout: frames limited to <n> a second: a flip every
<N> vblanks` albo `… by the clock`; przy wyjściu `wsi/videoout: the title is leaving: flips are no longer submitted` (raz).

**Wycofanie** na `.36`: aplikacja 1.4.2 działa (bez `hud` nie pisze nowych kluczy — „Limit klatek” znika z Opcji runtime, nakładka
wraca do licznika DXVK). Wycofanie aplikacji na 1.4.1 („Przywróć”): rekord profilu i `ui-prefs.bin` zostają w wersjach, które
1.4.1 czyta; limit i nakładka są w plikach obok (`<stem>.x.bin`, `ui-perf.bin`), których 1.4.1 nie otwiera
([PERF_OVERLAY.md](PERF_OVERLAY.md) §6).

## 1. Dlaczego

Licznik klatek aplikacji był HUD-em DXVK — tylko Direct3D 8–11. Gry na VKD3D-Proton (Direct3D 12), Zink (OpenGL) i GDI nie
miały nic, a limit klatek był możliwy tylko przez `dxgi.maxFrameRate` DXVK w wierszu `[debug] env`. Kursor 1 VideoOut
(rozpoznanie `docs/research/INGAME_OVERLAY.md` §1.3 wariant A, jak HUD PC5) składa wyświetlacz nad każdym obrazem, a wątek flipów
RADV jest jednym miejscem, przez które przechodzi każda klatka Vulkana.

## 2. Zachowanie

- Nakładka: siedem wierszy (FPS, MS, CPU, GPU, MEM, TCPU, TSOC), raz na sekundę; źródła i przypadki „—” w
  [PERF_OVERLAY.md](PERF_OVERLAY.md) §2. Kod QR adresu WWW (`[url]`) ma kursor pierwszy.
- Limit w RADV (`wsi_common_videoout_limit.h`): 30 przy 59,94 Hz co 2. vblank; 30/40/60 przy 119,88 Hz co 4./3./2.; 40 przy
  59,94 Hz zegarem co 25 ms; liczba ≥ odświeżania nic nie ogranicza. Wątek śpi do pół okresu przed właściwym vblankiem, czeka na
  niego i dopiero wtedy wysyła flip (bez trzymania blokady). Pierwszy flip też czeka na vblank (faza znana od startu); klatka
  spóźniona (po swoim vblanku) idzie od razu, a następna liczy się od vblanku, na którym ta się pokaże (faza ostatniego vblanku,
  na który czekano) — odstęp N vblanków od pierwszych klatek i po zacięciu. Sen w kawałkach po 2 ms. Klatki CPU
  (`wsi_videoout_show_tiled`) bez limitu.
- Wyjście: `pw_videoout_quiesce` w każdym odpytaniu woła `wsi_videoout_stop_flips` — od pierwszego wywołania wątek flipów nie
  wysyła żadnego flipu (porzuca prezentację), a dopóki trzyma prezentację między płotem a wysłaniem, odpowiedź to „oczekuje”.
  Zawieszenie „Zamykanie” z flipem wysłanym po opróżnieniu nie ma już okna, także przy limicie 1 kl./s.
- GDI: `pw_frame_limit_wait` — kadencja 1/fps s, spóźnienie krótsze niż odstęp jej nie psuje, dłuższa przerwa zaczyna od nowa;
  czeka w `pw_wine_present` ntdll przed blokadą ujścia (wywołanie zwrotne `pw_wine_set_present_pace`), więc wejście i pad tytułu
  nie stają. Starszy `ntdll.prx` bez eksportu: GDI bez limitu (`gdi_paced=0`).

## 3. Testy

Jeden przebieg (bez porównania powtarzalności), 2026-12-13:

| Test | Wynik |
| --- | --- |
| `tests.test_runtime37` (lock, łatki, nagłówek limitu i `pw_perf_hud.c` skompilowane z łatek z ASan/UBSan, dokumentacja) | zob. notatki weryfikacji (niepublikowane) |
| testy hosta forka `test_pw_perf_hud`, `test_pw_game_profile`, `test_pw_overlay`, `test_pw_url`, `test_pw_wine_sink` (z `test_present_pace`), `test_pw_videoout_quiesce` (clang-18 w obrazie Wine; w budowie tytułu i Wine) | OK |
| `tests.test_runtime_prospero` (render `[hud]`/`fps_limit`, parser forka je przyjmuje, przypięty odrzuca) | zob. weryfikacja |
| T5, 2026-12-14: `test_runtime*` (693; po poprawce locka `test_runtime3*` 71 OK), `tests.test_runtime37` 22 OK (z testem od zera), `test_game_launch` + `test_game_fixes` + `test_app_paths` 153 OK, testy aplikacji 263 + 71 OK, testy hosta forka `test_pw_overlay`, `test_pw_perf_hud`, `test_pw_url`, `test_pw_wine_vm` (ASan/UBSan) | OK |

## 4. Budowy

Każdy krok raz — jeden przebieg (bez porównania powtarzalności). Wiersze T4 (2026-12-13) zastąpiły przebiegi T5 (2026-12-14) niżej.

| Krok | Polecenie | Wynik |
| --- | --- | --- |
| tytuł | `python3 scripts/runtime_build.py title` | `eboot.bin` `d293d35431b4eb02657749ac1b86f71bc933d75b060a006b91e9f13c65cbfb3e`, build id `7ce1b915e8708e380f8cde3a5939610420418fdf` (106 łatek); `pw_child.elf` bez zmian (`d9f18517…`) |
| host w tytule | `python3 scripts/runtime_build.py title --in-title` | `pw.bin` `ac2f89a14fc6dfcb8ad8c556bd5c341c88ff116a5f20bdff7dafc444750bb2ce` |
| RADV | `python3 scripts/runtime_build.py radv --jobs 4` | rewizja `6de06ab30df6fe9a973f1943daf5026877baac7c` (16 łatek), archiwum `3650956fa6eafbed63ad64793b54970859ed7d33334a2d82d2f1b391b3320802` — wpisane do locka (`wine_ps5.radv`) |
| moduły Wine + `libvulkan.prx` | `python3 scripts/runtime_build.py wine-ps5 --jobs 6` | zmieniają się trzy moduły: `libvulkan.prx` `405f955cb9c326457926caae400eb9fbdf32802fafcc6274096bdbfaad9a440b` (24 724 556 B; było `7df928f1…`), `ntdll.prx` `aeb19007a24b337537bf17e3670ffcbf2ee127c4b12e558324d1bc038cc2bf6f` (879 106 B; było `024444ef…`), `ntdll.prx.elf` `7a5da9d06fdbb094c6ef13342592deb3cf55fe72f92f62408b87350b437cd668` (1 003 180 B; było `5398321…`) — stare w locku pod `previous_modules_sha256["0.2.0-ps5steam.36"]`; pozostałe 155 modułów jak w `.36` |
| T5: RADV | `python3 scripts/runtime_build.py radv --jobs 4` | rewizja `970a04786009dc7dc786d9adcab5b0561d905ed3` (16 łatek, 0016 poprawiona), archiwum `93decb3216ef97a6a9be36f51fcd2ef5a487b70754bd1286279a21e18449486b` |
| T5: moduły Wine | `python3 scripts/runtime_build.py wine-ps5 --jobs 6` (pełna przebudowa, seria 278 łatek `cf39b5a3…`, ~50 min) | `ntdll.prx` `e93c3eed7c61199c5848ffa528860dc83e68d4c1ab6c663929bde04c42f66e29` (880 066 B), `ntdll.prx.elf` `c15438fffb59c6db65949cd2de004a8ae81e56ca062e97bbf6c72afe67f78554` (1 003 228 B), `libvulkan.prx` `cfad37ce5d4403ab1d1ca298b2289fdf3f0b18fdbaf00bb7437a48506780a4f5` (24 724 572 B); 155 pozostałych i wszystkie PE jak w `.36` |
| T5: host w tytule | `python3 scripts/runtime_build.py title --in-title` | `pw.bin` `b905f39afaa42ea7374ac63833de61d16d899a1846ff1ae25468320efdcf646f` |
| T5: tytuł | `python3 scripts/runtime_build.py title` | `eboot.bin` `92e6c9b1589f9176a772034dc7d940d5d3593fc0f8b8f6c31d157709c691a936`, build id `8c7c1b5700428c73e3f75a98a8ab4a5db917a71c` (109 łatek); `pw_child.elf` bez zmian (`d9f18517…`) |
| T5: szablon | `python3 scripts/runtime_build.py template-overlay` | `ps5steam-template-0.2.0-ps5steam.37.zip` `bb84afe716cae6507e1840e67b8962c5b393954b1cf5848123b7f83c78ed5307` (1932 pliki, treść `.36`) |
| T5: pakiet in-title | `python3 scripts/runtime_build.py package --in-title` | `ps5pcgl-runtime-0.2.0-ps5steam.37.zip` `84edcac5e35868af87e5a424261093f6c6a9125564e7f34a12086bdfa71c54c5` (2480 plików) |
| T5: przypięcie | `python3 scripts/runtime_build.py pin --derivation … --changed …` | lock: `eboot.bin`, build id, `pw_child.elf`, szablon, `checks.runtime_0.2.0-ps5steam.37`; kopia locka `.toolchain/runtime/package/0.2.0-ps5steam.37-in-title/UPSTREAM-0.2.0-ps5steam.37.json` |
| T5: wydanie GitHub | `python3 scripts/runtime_build.py publish` | §9 |

Przypięcia `.36` do wycofania (w locku pod `previous`): `eboot.bin` `feea025702ec7f5e26d851fa09b0c1d96935dbb556b771778ba6aaa4080b1b0e`,
RADV `previous["0.2.0-ps5steam.36"]`: rewizja `4c20a72f082a48d82351f227ae9f3a0c2a094ca1`, archiwum
`546a024309ca241e2dab727b6a8f38dc688c346099fda5696c5ba75a39edac54` (15 łatek).

## 5. Próba na konsoli i wycofanie

Próby: notatki weryfikacji (niepublikowane), §2. Wycofanie na `.36` to aplikacja **1.4.2 / `afcae2269c66`** z jej hostem, nie sam
runtime: 1.4.3 przypina `.37` (`PS5PCGL_PRIVATE_RUNTIME_VERSION`, `RUNTIME_PIN_*`) i uruchamia `/app0/pw.bin` `.37`
(`2c256dbe…`); host `.36` (`pw.bin` `9a62f403c701…`) przychodzi z aplikacją 1.4.2.

1. Przywrócić 1.4.2 z kopii `dist/known-good/afcae2269c66/` (zrobić ją przed wgraniem 1.4.3; skill `app-change`, „Rollback”):
   pliki `package/` do `/data/homebrew/PPSA99587/` (razem z `pw.bin` `.36`), potem kopia do `.toolchain/deployed/PPSA99587/`.
2. Runtime `.36` zostaje na konsoli (`pw-0.2.0-ps5steam.36`, `runtime/template/0.2.0-ps5steam.36`; pobieranie `.37` ich nie
   dotyka). Tylko gdy jego pliki trzeba wgrać ponownie — zawsze z `--in-title` (pakiet `package/0.2.0-ps5steam.36-in-title`;
   skrypt kopiuje też jego `pw.bin` do `/data/homebrew/PPSA99587/pw.bin`, ten sam host co 1.4.2, więc nigdy przy aplikacji
   1.4.3):

```sh
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --in-title --lock .toolchain/runtime/package/0.2.0-ps5steam.36-in-title/UPSTREAM-0.2.0-ps5steam.36.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --in-title --lock .toolchain/runtime/package/0.2.0-ps5steam.36-in-title/UPSTREAM-0.2.0-ps5steam.36.json
```

3. Sprawdzić: Ustawienia pokazują runtime `0.2.0-ps5steam.36` jako gotowy; uruchomić jedną grę (start, gra, powrót do
   launchera) i przejrzeć `session-N.log`.

## 6. Wine 1260 na żądanie i reguła Death Stranding (T5, fork 0108)

Fork **0108** wnosi łatkę Wine **1260** (`dlls/ntdll/unix/virtual.c`, `system.c`, `unix_private.h`, wszystko pod
`__PROSPERO__`) i pomocnik `wine/ps5/memory/pw_wine_vm.h` (`PW_WINE_VM_KERNEL_TOP`, `pw_wine_vm_reported_limit`,
`pw_wine_vm_reported_region`) z testem hosta `reported_space()`. Zmienia się tylko strona Unix (`ntdll.prx`, `ntdll.prx.elf`);
moduły PE bez zmian. Rozpoznanie, przegląd i ryzyka: `.local/night/142/t6/NOTES.md` (nie publikowane).

- **Domyślnie wyłączona.** `PW_PS5_VIRTUAL_LIMIT=1` (dokładnie „1”) obniża raport: `HighestUserAddress` /
  `lpMaximumApplicationAddress` = `0xfbffffffff`, `GlobalMemoryStatusEx.ullTotalVirtual` ≈ 1008 GiB, wolny obszar w `VirtualQuery`
  kończy się na `0xfc00000000`, a region sterownika GPU `0x4000000000–0x8000000000` (gdy działa 1094) jest pokazywany jako
  `MEM_RESERVE`. Bez zmiennej — raport jak w `.36`, bajt w bajt; jedyna różnica to jedna linia logu przy odmowie stałej rezerwacji
  poza obszarem tytułu (`wine-ps5: a fixed reservation of … lies beyond the title's address space …`).
- **Znane ograniczenie (udokumentowane, nie poprawiane):** `NtQueryVirtualMemory(MemoryRegionInformation)` dalej opisuje tylko
  widoki — dla regionu GPU przy włączonej zmiennej nie zgadza się z `VirtualQuery` (`MemoryBasicInformation`), które pokazuje go
  jako zarezerwowany. Żadna znana gra tego nie czyta; poprawka wymagałaby zmiany `get_memory_region_info` i nowego przeglądu.
- **Aplikacja (1.4.3):** przepis gry w `src/game_launch.c` dla pliku startowego `DeathStranding.exe` (potwierdzony w logu Epic)
  dodaje wiersz env `PW_PS5_VIRTUAL_LIMIT=1` (bit `RECIPE_ENV` 512 w `runtime.stage 894`), chyba że profil sam ma
  `PW_PS5_VIRTUAL_LIMIT` (np. `=0` wyłącza). Ogólne `ds.exe` (Steam) nie jest dopasowywane. Starszy runtime ignoruje zmienną.
  [GAME_PROFILES.md](GAME_PROFILES.md) 2f.

## 7. Menu w grze na kursorze VideoOut (T5, fork 0110)

Menu Options + Create rysował dotąd tylko HUD DXVK (Direct3D 8–11); dla VKD3D-Proton (Direct3D 12), Zink (OpenGL) i GDI krótkie
naciśnięcie nic nie dawało. Teraz, gdy HUD DXVK nie czyta menu (brak odczytów od 2 s), tytuł pokazuje je na kursorze VideoOut jak
nakładkę wydajności: `libvulkan.prx` `pw_videoout_overlay` (miejsce środek, powiększenie 2× → 128×128) przy łańcuchu wymiany, a
dla gry GDI wyjście tytułu (`pw_videoout_ps5_overlay`, środek 1920×1080). Ta sama maszyna stanów (`native/pw_overlay.c`:
strony, akcje: wyjście z gry, statystyki, tryb kontrolera, mysz, klawiatura ekranowa; gra nie dostaje pada, gdy menu jest
otwarte); nowe `pw_overlay_cursor` daje 7 linii po 10 znaków (krótkie angielskie słowa, tylko wielkie litery: `EXIT GAME`,
`STATS`, `PAD:XINPUT`, `MOUSE:ON`, `KEYBOARD`, `CLOSE`; klawiatura: wpisany tekst, 4 rzędy klawiszy, `^ SP BK EN`), a
`pw_perf_hud_text` rysuje je czcionką 5×7 z paskiem zaznaczenia (nowe glify `, _ * ^`). Obraz jest rysowany tylko przy zmianie
linii; nieudane pokazanie/ukrycie (ograniczona blokada kursora) jest ponawiane co 250 ms. Kod QR adresu ma pierwszeństwo (menu
czeka), nakładka wydajności ustępuje na czas menu i wraca po zamknięciu. Log: `PW_WINE64 overlay cursor rc=` (błąd), na końcu
`overlay summary … cursor_shows= cursor_failed= cursor_hide=`. Słowa z profilu (`text_*`) zostają dla HUD DXVK.

**Niezrobione (A.2):** polski układ i znaki Unicode w klawiaturze ekranowej — wymaga nowego typu wejścia w ujściu
(`PW_WINE_INPUT_CHAR`), łatki Wine w sterowniku `win32u` (`KEYEVENTF_UNICODE`) i glifów (HUD DXVK ma tylko ASCII); przesunięte —
zrobione w `.38` ([RUNTIME_38.md](RUNTIME_38.md) §1).

## 8. Poprawki po weryfikacji T4 (fork 0109, RADV 0016)

- **RADV 0016 — odstęp po zacięciu z opóźnieniem budzenia.** Faza vblanku brana jest teraz 1/8 okresu przed powrotem
  oczekiwania na vblank: spóźniony flip wysłany tuż po prawdziwym vblanku (np. 10 µs), ale przed chwilą, w której oczekiwanie by
  wróciło (30 µs), liczy się od tego vblanku — wcześniej od poprzedniego i następny flip przychodził vblank za wcześnie (przy
  30 kl./s jeden vblank odstępu). Opóźnienie budzenia musi być < 1/8 okresu (1 ms przy 119,88 Hz); flip w ostatniej 1/8 przed
  vblankiem liczy się od niego (następny najwyżej vblank później, nigdy wcześniej). Symulacja w `tests.test_runtime37`: dla
  czterech par (fps, Hz) i 69 punktów lądowania w okresie żaden odstęp nie jest krótszy niż N vblanków (stara wersja nie przechodzi).
- **Fork 0109 — nieudane ukrycie HUD przy adresie WWW.** Nie zeruje już `hud_where`: ukrycie jest ponawiane co 250 ms, dopóki
  się nie uda (log `hud hide for=url again rc=`), pełnoekranowy obraz QR czeka, dopóki HUD jest na kursorze Vulkana, a QR na
  kursorze (ten sam kursor) zastępuje HUD. Na końcu `hud summary … hide_failed=`.

## 9. Wydanie GitHub z szablonem i przypięcie w aplikacji (T5)

`runtime_build.py publish` → `dist/release/runtime-0.2.0-ps5pcgl.37/` (nie wysłane; wysyła integrator). Od poprawki 1.4.2
(zgłoszenie #1) szablon prefiksu jest osobnym zasobem wydania. Wartości po zmianie nazwy (§11):

| Plik | Rozmiar | SHA-256 |
| --- | --- | --- |
| `ps5pcgl-runtime-0.2.0-ps5pcgl.37.zip` (bez `pw.bin`; 2491 wpisów, 2479 plików) | 374 064 715 B | `bf88a39f0f2602fb521b897473a2200904f93b1bb81e2d31ae38f33ec4f04ccd` |
| `ps5pcgl-template-0.2.0-ps5pcgl.37.zip` (1933 wpisy, 1932 pliki + `template.json`) | 136 932 447 B | `1f0c53d37a5ab0ed37bdc20ba88a58565c3ee4a0c34b2b6e758eb1444a061bbd` |
| `ps5pcgl-runtime.json` (manifest) | — | `6700ac59a97dccd6c00de74dce4abb880a135f7e668bc4e51d15dfdf29a26ba2` |
| `template.json` szablonu | — | `45e74d2e9b1eef8d203493be9831685a00dd48095c9588a2493b86ee1dac3962` |
| `pw.bin` (do zipu aplikacji) | — | `2c256dbee1a4eae17932082f0c06842a3f4017755ac73b61bff1a9da7018571f` |
| `SOURCES.txt` | — | `e19557004b885f8a4af93184ba67bd7d4d35d06ab814fac35a15bdd3e7cf1054` |
| `release.json` | — | `03537c973dfabd6b989e5c060a0e59dac8afa6a03b83aca428f9edc2e1b6df56` |

Aplikacja 1.4.3: `src/runtime_pin_data.h` (wygenerowany przez `publish`: zip, manifest, gbe, liczby wpisów, szablon — nazwa,
rozmiar, SHA-256, SHA-256 `template.json`, wpisy, pliki, rozmiar po rozpakowaniu) i `PS5PCGL_PRIVATE_RUNTIME_VERSION` w
`src/runtime_prospero.h` = `0.2.0-ps5pcgl.37`. **Przed wydaniem aplikacji 1.4.3 musi być opublikowane wydanie GitHub
`runtime-0.2.0-ps5pcgl.37` z oboma zasobami** (inaczej „Pobierz runtime” dostanie 404). Test od zera
(`tests.test_runtime37.Runtime37Package.test_from_scratch_on_the_host`): pusty katalog danych → `runtime_fetch` pobiera z lokalnego
fałszywego GitHuba prawdziwy zip runtime'u i szablonu → kontrola FULL OK → prefiks gry przygotowany z zainstalowanego szablonu.

## 10. Poprawki po przeglądzie (T5, 2026-12-14)

| Uwaga przeglądu | Poprawka |
| --- | --- |
| menu na kursorze bierze pada, zanim jest widoczne; Cross działa na zaznaczeniu, którego nie widać (wysoka) | `native/pw_overlay.c` (fork 0110): `pw_overlay_cursor_path` — gdy menu pokazuje tylko obraz na kursorze, otwiera się na `CLOSE` (nie `EXIT GAME`) i do pierwszego udanego rysunku (`pw_overlay_cursor_drawn`) pad zostaje w grze, nic nie jest wykonywane; Cross/Kwadrat/Trójkąt/R1 działają tylko na zaznaczeniu z ostatniego udanego rysunku i nigdy razem z ruchem; 4 nieudane rysunki z rzędu (~1 s) albo brak sposobu pokazania zamykają menu i oddają pada grze (`pw_overlay_cursor_failed`); log `overlay closed by=draw|hidden|url`, w podsumowaniu `cursor_refused= cursor_closes=`; test hosta `test_cursor_path` |
| przekazanie kursora adresowi WWW (średnia) | menu na kursorze zamyka się dla adresu, a jego obraz schodzi z kursora na obu wyjściach (Vulkan i GDI): `menu_where` zostaje, dopóki ukrycie się nie uda (ponawiane co 250 ms, `overlay cursor hide for=url rc=`) albo QR nie zastąpi obrazu na tym samym kursorze; pełnoekranowy obraz QR czeka (`menu_where != 2`); dopóki stary obraz widać, żadne naciśnięcie nie trafia do gry |
| `pw_videoout_overlay` traktuje odrzucone `sceVideoOutCursorDisable` jak sukces (średnia) | `wine/ps5/pw_vulkan_radv.c` (fork 0109, `libvulkan.prx`): wynik wyłączenia jest zwracany (`-2`), flaga `enabled` zostaje do potwierdzenia albo do nowego wyjścia (zapamiętany uchwyt); test hosta `tests/test_pw_videoout_overlay_hide.py` (funkcja wycięta z pliku, VideoOut z wstrzykniętą odmową, potem ponowienie) |
| „Automatycznie” nie włącza menu poza DXVK (P2) | `src/game_launch.c`: `[overlay] menu = on` dla „Automatycznie” także dla VKD3D-Proton, Zink i GDI na runtime'ach z możliwością `hud` (od `.37`, razem z menu na kursorze); „Wyłączona” i starsze runtime'y bez zmian; test `test_runtime_37_automatic_menu_for_every_api` |
| testy wymagają artefaktów i prywatnych notatek (P1/P2) | `tests.test_runtime37`: kontrole pakietu i `dist/release` pomijane bez artefaktów (`skipUnless`), kontrole źródeł zawsze; dokumenty nie linkują już prywatnych `*_VERIFICATION.md`, testy ich nie czytają |
| wydanie aplikacji przed wysłaniem zasobów runtime'u (wysoka, proces) | [RELEASE.md](RELEASE.md) „Wydanie runtime'u”, pkt 5: obowiązkowe `python3 scripts/release_check_runtime_assets.py` (pobiera oba przypięte zasoby z GitHuba przez HTTPS i porównuje rozmiar i SHA-256 z `src/runtime_pin_data.h`) przed publikacją aplikacji; nic nie zostało wysłane |

Przebudowy (jeden przebieg, każdy krok raz):

| Krok | Wynik |
| --- | --- |
| `wine-ps5 --jobs 6` | zmienia się tylko `libvulkan.prx` `02f944ea3f03256ee04abae6961526c3964c89ad41315d3c660a2d238f3429ae` (24 724 636 B; pierwszy przebieg T5 `cfad37ce…`) — wpisane do locka; `ntdll.prx`, `ntdll.prx.elf` i pozostałe moduły jak w pierwszym przebiegu |
| `title --in-title` | `pw.bin` `b2d1cb9b0c9956d86bac20905d26cdb8ff69f8b99d13bfec730ec0c35c449968` |
| `title` | `eboot.bin` `c761c50171a3ce5a44e7036011d2fa03c5903c148e888b6c452689e8eb3056f1`, build id `443099582f02ae40610994ea469f7ef83cdd9c11` (109 łatek) |
| `template-overlay` | nie powtarzany: treść i zip szablonu `.37` bez zmian (`bb84afe716cae6507e1840e67b8962c5b393954b1cf5848123b7f83c78ed5307`) |
| `package --in-title` | `ps5pcgl-runtime-0.2.0-ps5steam.37.zip` `071ce0bce0a0431740831dad0c420bd232fd4a617cf6346f91341676a64675a5` |
| `unpin` + `pin` | przypięcie `.37` przeniesione na nowy tytuł; kopia locka `.toolchain/runtime/package/0.2.0-ps5steam.37-in-title/UPSTREAM-0.2.0-ps5steam.37.json` |
| `publish` | zip runtime'u `4e0bdb33f76c0da99201355c47905958c1a7491bcfd1ec482f15eb13f19bca87` (374067768 B), zip szablonu `eb5108878727a377a1eff91f7f3686ff519f5f3db4eb2fa8baa4ff066865a17b` (136936309 B), `release.json` `3010cc74a0519e97c36fa1b9147d64db53e202b08d9e6745a567019826627f3f`; `src/runtime_pin_data.h` wygenerowany na nowo |

Łatki po poprawkach: 0109 `cf8355c3b1d5960a643a9240b50fcc3f59419cb7148d7c3376c7a5a5281e0a0e`, 0110 `c6ed0a85b95609545f3433c01cf33a2ae83cb55c96b7323d9402c0ff50008dfe` (0108 bez zmian). Tabela §4 opisuje pierwszy przebieg T5; obowiązują wartości z tej
sekcji (tabela §9 już po poprawkach).

### 10.1 Druga runda poprawek (weryfikacja, 2026-12-14)

| Uwaga weryfikacji | Poprawka |
| --- | --- |
| filtr „neutralnego pada” (0110) działał także bez widocznego adresu i zerował wejście, zanim przeczytało je żywe menu na kursorze — menu nie dało się przesuwać ani zamknąć (nowa regresja) | `native/wine64_main.c` (fork 0110): neutralny pad tylko gdy **jednocześnie** adres WWW jest widoczny i na ekranie zostaje stary obraz zamkniętego menu (`url_overlay.visible && menu_where`); poza tym menu zawsze czyta prawdziwego pada (blok menu działa tylko bez widocznego adresu) |
| zamknięcie QR ignorowało odmowę ukrycia (`-2`) i zerowało `cursor_shown` — QR mógł zostać na ekranie bez ponowienia | `native/wine64_main.c` (fork 0110): odmowa zostawia `cursor_shown`, ukrycie ponawiane co 250 ms (`hide_retry`, log `url cursor hide rc=`, w podsumowaniu `hide_failed=`), aż się uda, aż obraz HUD-u albo menu zajmie ten kursor, albo wyjście się zamknie |
| nieudana zmiana **obrazu** kursora Vulkan maskowana udanym ustawieniem pozycji — potwierdzenie wobec starego obrazu, fałszywie udane zastąpienie przez QR zwalniało `menu_where` | `wine/ps5/pw_vulkan_radv.c` (fork 0109, `libvulkan.prx`): odrzucone `sceVideoOutCursorEnable`/`SetImageAddress` daje `-3` niezależnie od pozycji; `shown` zapisywane dopiero po sukcesie (ten sam obraz jest wysyłany ponownie); w tytule kod „QR za duży na kursor” zmieniony z `-3` na `-10`, więc `-3` biblioteki nie jest już brany za pokazany, a odrzucony nowy obraz HUD-u zostawia `hud_where` (stary obraz dalej jest i dalej trzeba go ukryć); test hosta `test_pw_videoout_overlay_hide.py` rozszerzony (odmowa obrazu przy udanej pozycji, ponowienie, odmowa pierwszego Enable) |
| menu otwarte na HUD-zie DXVK, które przechodzi na kursor, przyjmowało Cross przed pierwszym rysunkiem na kursorze | `native/pw_overlay.c` (fork 0110): `pw_overlay_cursor_path` przy przejściu z HUD-u na kursor otwartego menu ustawia `unseen` — pad zostaje w grze, nic nie jest wykonywane do pierwszego udanego rysunku; test hosta w `test_cursor_path` |
| sprawdzenie zasobów runtime'u przed wydaniem aplikacji było ręczne | `scripts/native_app.py release` (stabilne i `--prerelease`) uruchamia `scripts/release_check_runtime_assets.py` przed budowaniem i bez kodu 0 nie tworzy zipu; `--skip-runtime-asset-check` tylko do testów ([RELEASE.md](RELEASE.md) pkt 5); testy w `tests.test_update.ReleaseZipTests` |
| dowiązanie `.toolchain` w drzewie roboczym | bez zmian: nieśledzone, integrator je pomija |

Przebudowy drugiej rundy (jeden przebieg, każdy krok raz; zastępują wartości z tabel §9 i §10 powyżej):

| Krok | Wynik |
| --- | --- |
| `wine-ps5 --jobs 8` | zmienia się tylko `libvulkan.prx`: `ce467d844d9c09f27c1e59991232030d6c7d17a64ae4bd060e03c6cfc629f846` (24724700 B; poprzednio `02f944ea…`) — wpisane do locka (`modules_sha256`, `modules_size`); pozostałe moduły zgodne z lockiem |
| `unpin` + `title --in-title` | `pw.bin` `2c256dbee1a4eae17932082f0c06842a3f4017755ac73b61bff1a9da7018571f` |
| `title` | `eboot.bin` `54c606a8defa111ac006259ecef12dfeae6af5bca3a8e9df8b234f004c81c818`, build id `218102cfc339afbc62f5dfb80031c619e660f3f7` (109 łatek), `pw_child.elf` bez zmian `d9f18517…` |
| `template-overlay` | nie powtarzany: zip szablonu bez zmian `bb84afe716cae6507e1840e67b8962c5b393954b1cf5848123b7f83c78ed5307` |
| `pin` | `.37` przypięty do nowego tytułu; kopia locka `.toolchain/runtime/package/0.2.0-ps5steam.37-in-title/UPSTREAM-0.2.0-ps5steam.37.json` |
| `package --in-title` | `ps5pcgl-runtime-0.2.0-ps5steam.37.zip` `d0454d5faf171f4ea42132f829d205439574461a0f544c82fb4178b14956e7e2` |
| `publish` | zip runtime'u `da53d293cb492dd09b891cdf814764e53be2b7dcd81034f1576d43209aadeb7c` (374069675 B), zip szablonu `eb5108878727a377a1eff91f7f3686ff519f5f3db4eb2fa8baa4ff066865a17b` (136936309 B, bez zmian), manifest `e8b0f97bf6ca6a7e6f7e243ceac8f9e7196231e1f34b41a8d7f538cb2c7d7d39`, `release.json` `1842ba2581496f2806d3c4505cd71b9c4bc29540af83e2236c8f884d0182a470`; `src/runtime_pin_data.h` wygenerowany na nowo |

Łatki po drugiej rundzie: 0109 `6a8f111ca0182376a07388fb8c7d2f315c3f6a1eb90735e3464f593ca7ded3eb`, 0110
`ff37eec34641047720634d5d5ac7c14e85e5185e4fedbfede4866288f76b3ec9` (0108 bez zmian). Nic nie zostało wysłane.

## 11. Publiczne nazwy `ps5pcgl` (2026-12-14)

Decyzja użytkownika 2026-12-14: od `.37` publiczne nazwy runtime'u mówią `ps5pcgl` ([REBRAND.md](REBRAND.md)). `.37` nie było
opublikowane, więc zmienia nazwę samo; `0.2.0-ps5steam.36` i starsze zostają, jak zostały opublikowane.

| Co | Było | Jest |
| --- | --- | --- |
| wersja | `0.2.0-ps5steam.37` | `0.2.0-ps5pcgl.37` |
| tag wydania | `runtime-0.2.0-ps5steam.37` | `runtime-0.2.0-ps5pcgl.37` |
| zasoby | `ps5pcgl-runtime-0.2.0-ps5steam.37.zip`, `ps5pcgl-template-0.2.0-ps5steam.37.zip`, `ps5steam-runtime.json` | `ps5pcgl-runtime-0.2.0-ps5pcgl.37.zip`, `ps5pcgl-template-0.2.0-ps5pcgl.37.zip`, `ps5pcgl-runtime.json` |
| manifest w `pw-<wersja>/` | `ps5steam-runtime.json` | `ps5pcgl-runtime.json` |
| zip szablonu z budowy (`template-build`) | `ps5steam-template-0.2.0-ps5steam.37.zip`, korzeń `ps5steam/` | `ps5pcgl-template-0.2.0-ps5pcgl.37.zip`, korzeń `ps5pcgl/` |
| katalogi na konsoli | `pw-0.2.0-ps5steam.37`, `runtime/template/0.2.0-ps5steam.37` | `pw-0.2.0-ps5pcgl.37`, `runtime/template/0.2.0-ps5pcgl.37` (też `.kept-pw-…`, `.old-template-…`) |

Tytuł i Wine nie zawierają wersji ani nazwy manifestu (tytuł bierze katalog z `runtime=` LoadExec): `eboot.bin`, `pw.bin`,
`pw_child.elf` i moduły Wine bez przebudowy, fork bez zmian. Przebiegi (jeden przebieg, każdy krok raz; zastępują wartości §10.1):

| Krok | Wynik |
| --- | --- |
| `unpin --version 0.2.0-ps5pcgl.37` | wersja w locku, `derivation_`/`files_` i `wine_ps5.checks.runtime_` pod nową nazwą; `previous` (`.36` i starsze) bez zmian |
| `title`, `title --in-title` | nie powtarzane: `eboot.bin` `54c606a8defa111ac006259ecef12dfeae6af5bca3a8e9df8b234f004c81c818`, build id `218102cfc339afbc62f5dfb80031c619e660f3f7`, `pw.bin` `2c256dbee1a4eae17932082f0c06842a3f4017755ac73b61bff1a9da7018571f` |
| `template-overlay` | `ps5pcgl-template-0.2.0-ps5pcgl.37.zip` `c819845ac1fcc016c90bb394e7c694072bb5facf84ab5e7d0dcab01303a23386` (1932 pliki, te same co w `bb84afe7…`; zmienia się tylko `version` w `template.json`) |
| `pin` | `.37` przypięty pod nową nazwą (ten sam tytuł, nowy szablon) |
| `package --in-title` | `ps5pcgl-runtime-0.2.0-ps5pcgl.37.zip` `d87860eb39f5528cf4e9af22ee047eacc0ed048f390f210b0fe01ef68a904108` (te same 2480 plików, manifest `ps5pcgl-runtime.json`); kopia locka `.toolchain/runtime/package/0.2.0-ps5pcgl.37-in-title/UPSTREAM-0.2.0-ps5pcgl.37.json` |
| `publish` | tabela §9; `src/runtime_pin_data.h` wygenerowany na nowo |

Aplikacja czyta oba manifesty (`RUNTIME_MANIFEST_NAME` `ps5pcgl-runtime.json`, potem `RUNTIME_MANIFEST_OLD_NAME`
`ps5steam-runtime.json`: PPSA99995 z `.33`, kopie `.kept-pw-0.2.0-ps5steam.36`) i dotyka tylko katalogów przypiętej wersji;
`runtime_deploy.py` rozpoznaje korzenie `ps5steam/`, `ps5pcgamelauncher/` i `ps5pcgl/`. Wycofanie na `.36`: §5 (aplikacja 1.4.2 z
hostem `.36`, nie sam runtime). Stare kopie `dist/release/runtime-0.2.0-ps5steam.37` usunięte (nigdy nie wysłane).

Poprawki po przeglądzie (2026-12-14): `runtime_check` liczy manifest tylko pod nazwą rodziny jego wersji (prywatnie: tylko
przypiętej); przy dwóch (PPSA99995 po samodzielnym `.37` → `.33`) wygrywa ten, którego pliki są na miejscu z rozmiarami,
najpierw nowszy. `runtime_deploy.py` po zweryfikowanym wgraniu samodzielnego runtime'u nadpisuje manifest drugiej rodziny w
PPSA99995 krótką notatką o wycofaniu (bez usuwania i zmiany nazw). Pin aplikacji niesie nazwę manifestu
(`RUNTIME_PIN_MANIFEST`): budowa przypięta do `.36` pobiera, sprawdza i naprawia z `ps5steam-runtime.json`. `unpin --version`
zmienia nazwę tylko nieopublikowanego `0.2.0-ps5steam.N` z N ≥ 37 i odmawia przy śladach wysyłki (`eboot.bin`, `pw.bin`
in-title, pliki `pw-<wersja>/` w `deploy-state`, tag wydania w `origin`). Pin, artefakty i sumy §9 bez zmian poza nową linią
`RUNTIME_PIN_MANIFEST` w `src/runtime_pin_data.h`.
