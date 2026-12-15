# Runtime `0.2.0-ps5pcgl.38` — polskie litery w klawiaturze ekranowej, poprawka kodu QR, kandydat dla Death Stranding

[English version](en/RUNTIME_38.md)

Data: 2026-12-15 (noc 2026-12-14/15, zadania N3 i N4). Poprzednie wydanie: [RUNTIME_37.md](RUNTIME_37.md). Zmieniają się
tytuł (`eboot.bin`, host w tytule `pw.bin`), `ntdll.prx` / `ntdll.prx.elf` (nowy typ wejścia w ujściu, łatka Wine **1266**) i
`win32u.prx` (łatka Wine **1261**); `pw_child.elf`, RADV (`libvulkan.prx`), DXVK, VKD3D-Proton i zawartość prefiksu bez zmian
(szablon `.37` pod nową wersją). Bez nowej możliwości (bitu): klawiatura i kod QR są w tytule, a nowa zmienna Death Stranding
jest ignorowana przez starsze runtime'y. Aplikacja 1.4.4 przypina `.38`.

| Łatka | Co |
| --- | --- |
| fork **0111** | adres WWW zamknięty, zanim jego kod QR trafił na kursor, nie zostawia już na ekranie kodu poprzedniego adresu (§2) |
| fork **0112** | warstwa polska klawiatury ekranowej: ą ć ę ł ń ó ś ź ż (i wielkie) trafiają do gry jako znaki — nowy typ wejścia `PW_WINE_INPUT_CHAR`, łatka Wine **1261** (`KEYEVENTF_UNICODE`), glify czcionki kursora; strona klawiatury na kursorze VideoOut dla każdego renderera (§1) |
| fork **0114** | poprawki po przeglądzie krzyżowym: pad zostaje w menu przy przenoszeniu strony klawiatury między HUD-em DXVK a kursorem, obraz zainstalowany mimo odrzuconej pozycji jest ukrywany, starszy pełnoekranowy kod QR znika, wciśnięty spust nie trafia do gry przy zamykaniu, znak to jeden rekord ujścia (łatka Wine **1262**) (§6) |
| fork **0113** | łatka Wine **1266** (zadanie N4): na żądanie (`PW_PS5_HIGH_RESERVE_SHIFT=1`) stałe rezerwacje poza przestrzenią tytułu przesuwane o jedno przesunięcie — kandydat dla Death Stranding (§3) |

Numery: fork 0111–0112 to zadanie N3, 0113 to łatka zadania N4 (rezerwacja nocy 0115–0117 — `fork.py export` numeruje łatki
kolejno, więc dostała następny wolny numer; numer łatki Wine 1266 bez zmian).

## 0. Kontrakt aplikacja ↔ runtime

Bez nowych kluczy profilu i bez nowego bitu możliwości. Klawiatura ekranowa należy do menu w grze (`[overlay] menu = on`) i
działa z każdą aplikacją, która je włącza. Ujście `ntdll.prx` przyjmuje nowy typ wejścia 6 (`PW_WINE_INPUT_CHAR`; od fork 0114 jeden
rekord na znak — wartość skalarna Unicode, §6); tytuł `.38` z `ntdll.prx` `.37` dostałby odmowę (licznik, linia `overlay char refused`) — oba są w tym
samym wydaniu. Death Stranding: przepis aplikacji 1.4.4 (zadanie N4, `src/game_launch.c`) dodaje wiersz env
`PW_PS5_HIGH_RESERVE_SHIFT=1` obok `PW_PS5_VIRTUAL_LIMIT=1`; runtime `.37` i starsze go ignorują.

**Wycofanie** na `.37`: aplikacja 1.4.3 z hostem `.37` (§5). Aplikacja 1.4.4 przypina `.38` (`PS5PCGL_PRIVATE_RUNTIME_VERSION`,
`src/runtime_pin_data.h`) i uruchamia jego `pw.bin`.

## 1. Klawiatura ekranowa: warstwa polska i znaki Unicode (fork 0112, Wine 1261)

Decyzje użytkownika: klawisz przełącznika z napisem „ĄĘ” (warstwa jak AltGr) na stronie klawiatury; litery A C E L N O S X Z
dają ą ć ę ł ń ó ś ź ż (Shift: wielkie), pozostałe klawisze bez zmian; znaki trafiają do gry jako Unicode.

- **Stan klawiatury** (`native/pw_overlay.c`): nowy rząd pod Shift/Spacja/Backspace/Enter z jednym klawiszem „ĄĘ” (Cross go
  przełącza; skrót L2). Warstwa zostaje włączona do ponownego naciśnięcia; Shift jak dotąd działa na następną literę. Układ jak
  polski programisty: X → ź, Z → ż. Litery warstwy dają nową akcję `PW_OVERLAY_ACTION_CHAR` z punktem kodowym; zwykłe klawisze
  nadal `PW_OVERLAY_ACTION_KEY` (wirtualny klawisz, Shift wokół wielkiej litery). Warstwa należy do zaznaczenia, na którym
  działa naciśnięcie (reguła przeglądu `.37`): Cross po przełączeniu działa dopiero, gdy obraz pokazuje nową warstwę.
- **Do gry:** tytuł wysyła znak przez ujście `ntdll.prx` jako jeden rekord `PW_WINE_INPUT_CHAR` (6) z wartością skalarną
  (fork 0114, §6; w 0112 osobno każda jednostka UTF-16 w dół i w górę), a sterownik dzieli ją na jednostki UTF-16 (para
  zastępcza jako dwie). Łatka Wine **1261** (`dlls/win32u/ps5drv.c`,
  `ps5_ProcessEvents`) wysyła je jak `SendInput` z `KEYEVENTF_UNICODE` (`wVk` 0, `wScan` jednostka): serwer robi z tego
  `VK_PACKET`, a `TranslateMessage` — `WM_CHAR` z jednostką. Działa każdy znak, który klawiatura wytworzy; ścieżka ASCII bez
  zmian. Ujście odrzuca 0, surogaty i wartości powyżej U+10FFFF.
- **Obraz:** czcionka kursora 5×7 (`native/pw_perf_hud.c`) ma glify Ą Ć Ę Ł Ń Ó Ś Ź Ż (małe rysowane jak wielkie, jak ASCII);
  w tekście wpisanym i liniach kursora litera polska to jeden bajt `0x80 + i` (`PW_OVERLAY_PL_BYTE`; małe 0–8, wielkie 9–17).
  Przy włączonej warstwie rzędy pokazują polskie litery na miejscu swoich klawiszy, a rząd przełącznika „ĄĘ *”.
- **HUD DXVK (Direct3D 8–11):** jego czcionka ma tylko ASCII. Wybrana prostsza, odporna opcja zamiast łatki DXVK 0008 (nowe glify
  w atlasie SDF i przebudowa komponentów): **strona klawiatury idzie na kursor VideoOut dla każdego renderera**, gdy kursor
  jest (`libvulkan.prx` `pw_videoout_overlay`, a dla gry GDI wyjście tytułu) — HUD DXVK w tym czasie dostaje zamknięte menu
  (`pw_overlay_snapshot` jest pusty, gdy menu jest na kursorze), więc nic nie jest pokazywane dwa razy; inne strony menu zostają
  w HUD-zie DXVK. Wejście na stronę klawiatury przenosi obraz od razu w tym samym odczycie pada (bez okna, w którym pad trafiałby
  do gry). Bez kursora HUD DXVK dalej rysuje klawiaturę (polskie litery jako zwykłe).
- **Logi** (same liczby): w `PW_WINE64 overlay summary` nowe `chars=` (znaki z warstwy) i `layers=` (przełączenia); odmowa
  ujścia: `PW_WINE64 overlay char refused` (najwyżej tyle, co inne linie menu). Nic z wpisanego tekstu nie trafia do logu.
- **Testy hosta** (ASan/UBSan): `test_pw_overlay` (`test_polish`: każda z 18 liter, Shift, inne klawisze jako klawisze, rzędy
  na kursorze, migawka DXVK zamknięta na kursorze, warstwa w zaznaczeniu, UTF-16 z parą zastępczą i odmowami, koniec tekstu),
  `test_pw_perf_hud` (`test_polish_glyphs`: każdy glif narysowany, różny od innych i od zwykłej litery, małe = wielkie, bajty
  zgodne z `pw_overlay.h`), `test_pw_wine_sink` (typ 6: przyjęte jednostki, odrzucone 0, > 0xFFFF, `down` > 1).

## 2. Kod QR adresu WWW: przypadek z weryfikacji `.37` (fork 0111)

Weryfikacja drugiej rundy `.37`: gdy drugi adres przyszedł, jego obraz kursora został odrzucony (`-3`, stary obraz zostaje) i
adres zamknięto przed ponowieniem, na kursorze zostawał kod QR **pierwszego** adresu — nowy adres zerował flagę, która żądała
ukrycia. `native/pw_url_overlay.[ch]` trzyma teraz stan kursora osobno (`pw_url_cursor_new/_step/_result/_lost`): `up` — na
kursorze jest nasz obraz (któregokolwiek adresu) i trzeba go ukryć; `done` — obraz tego adresu załatwiony. Nowy adres zeruje
tylko `done`, więc po zamknięciu stary obraz jest ukrywany (odmowa ukrycia ponawiana co 250 ms), także gdy nowy kod QR jest za
duży na kursor (stary byłby widoczny nad pełnoekranowym obrazem). Obraz HUD-u albo menu, który zajął kursor, albo zamknięte
wyjście kończą sprawę jak dotąd. Log: `PW_WINE64 url cursor hide rc= for=closed|large`. Test hosta `test_pw_url`
(`test_cursor_state`: dokładnie ten przypadek, ponowienie odmowy pokazania i ukrycia, za duży kod, utrata kursora).

## 3. Wine 1266 na żądanie: stałe rezerwacje poza przestrzenią tytułu przesuwane o jedno przesunięcie (Death Stranding, fork 0113)

Fork **0113** wnosi łatkę Wine **1266** (`dlls/ntdll/unix/virtual.c`, wszystko pod `__PROSPERO__`) i pomocniki
`pw_wine_vm_shift_from/_place/_wanted/_say` w `wine/ps5/memory/pw_wine_vm.h` z testem hosta `high_shift()`. Zmienia się tylko
strona Unix (`ntdll.prx`, `ntdll.prx.elf`). Rozpoznanie: zadanie N4 (notatki nocy, niepublikowane).

- **Dlaczego.** Próba 1.4.3 / `.37` z regułą `PW_PS5_VIRTUAL_LIMIT=1`: gra dalej pada po 0,4 s. Decima prosi o cztery stałe
  rezerwacje `MEM_RESERVE` obok siebie (256 MiB, 4 MiB, 256 MiB, 4 MiB) pod adresem ok. 5,6–7 TiB, innym w każdym uruchomieniu
  i niezależnym od zgłaszanej przestrzeni (1260 go nie przesunął). Konsola mapuje tylko poniżej ok. 1 TiB, więc `map_view`
  odmawia (`STATUS_CONFLICTING_ADDRESSES`), 1093 w trybie domyślnym przenosi tylko rezerwacje z `MEM_COMMIT`, a gra po
  odmowie wywołuje metodę obiektu NULL (`DeathStranding.exe+0x1862ef5`).
- **Domyślnie wyłączona.** `PW_PS5_HIGH_RESERVE_SHIFT=1` (dokładnie „1”, wersja v4 po dwóch przeglądach): stała rezerwacja,
  której zaokrąglony początek leży za limitem hosta i która tam została odrzucona — bez własnych granic adresów, bez
  placeholdera, bez `MEM_WRITE_WATCH` — jest przesuwana o jedno przesunięcie. Pierwsza wyznacza okno 64 GiB adresów (jej
  blok 4 GiB minus 8 GiB, nigdy poniżej limitu) i wolny obszar 64 GiB wyrównany do 4 GiB, szukany raz, od góry, w obszarach
  zarezerwowanych Wine **bez mapowania czegokolwiek** (obszar dotykający regionu GPU odpada); każda kolejna z okna trafia pod
  ten sam offset (`map_view` pod stałym adresem), więc sąsiednie rezerwacje zostają sąsiednie, a wyrównanie do 4 GiB się
  zachowuje. Zwracany jest przesunięty adres. Miejsce zajęte w międzyczasie albo inny błąd `map_view` — rezerwacja
  **odrzucona** z prawdziwym statusem, nigdy umieszczona gdzie indziej (1093 pomijany); nieudane szukanie obszaru — ta i
  każda następna przejmowana rezerwacja odrzucona. Rezerwacja spoza okna albo za duża na nie zostaje jak bez 1266 (decyduje
  1093). Bez zmiennej — bajt w bajt jak w `.37`.
- **Logi** (adresy, rozmiary, status, liczby; bez nazw): linia startowa `fixed reservations beyond … are moved by one offset`,
  pierwsze przesunięcie z oknem i obszarem, licznik przy 2, 4 … 1024, raz: miejsce zajęte albo niemożliwe
  (`the moved place … is taken|could not be placed: refused, status …` z oknem i obszarem), brak obszaru (`no free span …`),
  commit bez mapowania w przesuniętym oknie pod adresem z prośby.
  `docker/runtime/build-wine-ps5.sh` sprawdza, że `ntdll.prx` ma napis `PW_PS5_HIGH_RESERVE_SHIFT`.
- **Aplikacja (1.4.4, zadanie N4):** przepis `DeathStranding.exe` dodaje drugi wiersz env `PW_PS5_HIGH_RESERVE_SHIFT=1` (obok
  `PW_PS5_VIRTUAL_LIMIT=1`; bit `RECIPE_ENV` 512); każdy wiersz osobno ustępuje wierszowi profilu (np. `=0` wyłącza tylko
  ten). Starszy runtime ignoruje zmienną. [GAME_PROFILES.md](GAME_PROFILES.md) 2f.
- **Ryzyko:** jeśli gra dalej liczy adresy od własnej bazy zamiast z wyniku `VirtualAlloc`, przesunięcie nie pomoże — log
  pokaże wtedy linię o commicie pod adresem z prośby albo błąd strony pod adresem 5–7 TiB. Obszar jest wolny tylko w chwili
  znalezienia: inne mapowanie (DLL, przydział od góry) może zająć przesunięte miejsce między rezerwacjami — wtedy ta
  rezerwacja głośno zawodzi (linia „is taken: refused”), nigdy nie trafia po cichu gdzie indziej (przyjęte ryzyko).

## 4. Budowy

Każdy krok raz, po wszystkich zmianach kodu — jeden przebieg (bez porównania powtarzalności):

| Krok | Polecenie | Wynik |
| --- | --- | --- |
| bump | `python3 scripts/runtime_build.py bump` | `0.2.0-ps5pcgl.37` → `0.2.0-ps5pcgl.38`, łatki forka 0111–0113 (112 łatek); pochodzenie 0112 wpisane zdekodowane (temat z polskimi literami przyszedł jako `=?UTF-8?q?…`) |
| przegląd krzyżowy (2026-12-15) | ręcznie w locku: suma 0113 (łatka Wine 1266 w wersji v4 zadania N4), nowa 0114; `python3 scripts/runtime_build.py unpin` | 113 łatek; poniższe wiersze to jedyny ważny przebieg po wszystkich zmianach (pierwszy przebieg przed przeglądem zastąpiony) |
| moduły Wine | `python3 scripts/runtime_build.py wine-ps5 --jobs 6` (seria 281 łatek `401d003b9f38d498385f5253b294de108837205aae3967d4dffa308bd59c999e`) | zmieniają się trzy moduły: `ntdll.prx` `17c0ba00f85d82b18dbbd4f741effcbdd4265c7228ca1f358366984d491423b6` (883 346 B), `ntdll.prx.elf` `678f45eabe65eae4229e1f89ee0b5b83687cd51b4b62c991dbb9bd0f5478a929` (1 003 292 B), `win32u.prx` `4033ea1dfbdf581c5096806cfeb78c457034077e9662eaf24db870a1c503969d` (2 460 146 B); stare w locku pod `previous_modules_sha256["0.2.0-ps5pcgl.37"]`, seria `.37` (278, `cf39b5a3…`) pod `wine_series.previous`; pozostałe 155 modułów (także `libvulkan.prx`) jak w `.37`; testy hosta Wine OK, napis `PW_PS5_HIGH_RESERVE_SHIFT` w `ntdll.prx` |
| host w tytule | `python3 scripts/runtime_build.py title --in-title` | `pw.bin` `b45e44b99854b8ae5d83b3f5734f6b3ebd74e4d140b67c2264ae6f3e7e5abe79` |
| tytuł | `python3 scripts/runtime_build.py title` | `eboot.bin` `a0c88f9c43b473391dcab1b3f4559459a413d21ba7cb6ead1e33b27f1d30ddec`, build id `fcc041be66f707cba6abbbc4875e1eceb068789e` (113 łatek); `pw_child.elf` bez zmian (`d9f18517…`); testy hosta tytułu (`test_pw_overlay`, `test_pw_url`, `test_pw_perf_hud` i reszta) OK |
| szablon | `python3 scripts/runtime_build.py template-overlay` | `ps5pcgl-template-0.2.0-ps5pcgl.38.zip` `00d148e19228797b4bc39efb6eb0bc9bf4b174d6879673ddb01a2a9711cfb28a` (1932 pliki, te same co w `.37`; zmienia się tylko `version` w `template.json`) |
| przypięcie | `python3 scripts/runtime_build.py pin --derivation … --changed …` (przed i po pakiecie) | `eboot.bin`, build id, `pw_child.elf`, szablon, `checks.runtime_0.2.0-ps5pcgl.38`; kopia locka `.toolchain/runtime/package/0.2.0-ps5pcgl.38-in-title/UPSTREAM-0.2.0-ps5pcgl.38.json` (ręcznie, jak `.37`) |
| pakiet in-title | `python3 scripts/runtime_build.py package --in-title` | `ps5pcgl-runtime-0.2.0-ps5pcgl.38.zip` `9bd5bdda616f4222be5766bcb05c5a4344051924489117d844ad1c0487ddd04e` (2484 pliki) |
| wydanie (lokalnie) | `python3 scripts/runtime_build.py publish` | `dist/release/runtime-0.2.0-ps5pcgl.38/` (nie wysłane), tabela niżej; `src/runtime_pin_data.h` wygenerowany na nowo |
| sprawdzenie | `python3 scripts/runtime_build.py verify --locks-only` | OK |

| Plik | Rozmiar | SHA-256 |
| --- | --- | --- |
| `ps5pcgl-runtime-0.2.0-ps5pcgl.38.zip` (bez `pw.bin`; 2495 wpisów zipu: 2483 pliki opisane w manifeście runtime'u + sam manifest + 11 plików `runtime/gbe/`) | 374 110 593 B | `786761af7006461e3b4ca444a2e2c39e4dd429db2b38d5d97d2526cbbe0c6194` |
| `ps5pcgl-template-0.2.0-ps5pcgl.38.zip` (1933 wpisy, 1932 pliki + `template.json`) | 136 932 446 B | `4271552a2157cf071f3bd05b5bd0a9405040c2cf8fd398b4b894d105952b39eb` |
| `ps5pcgl-runtime.json` (manifest) | 497 669 B | `d4456f3ef39e8740b76b95bf9a0ef00f2626f09456ae23eb9c518627a36f878a` |
| `template.json` szablonu | — | `53c48a3266f9e092ad56e96c7a05108617384dcd08d4f11becd330ad962e4bbc` |
| `pw.bin` (do zipu aplikacji) | 346 703 B | `b45e44b99854b8ae5d83b3f5734f6b3ebd74e4d140b67c2264ae6f3e7e5abe79` |
| `SOURCES.txt` | — | `a2c0625b6fa90db2e51ab513bc5e7d238b86ed1c35c9e9f22603537092132a32` |
| `release.json` | — | `26d6584763766a999d518d1a2af03602deccbdc9addd5621aeb844106e4c7d16` |

**Przed wydaniem aplikacji 1.4.4 musi być opublikowane wydanie GitHub `runtime-0.2.0-ps5pcgl.38` z 6 zasobami** (folder
wyżej bez `pw.bin`, który idzie do zipu aplikacji: oba zipy, `ps5pcgl-runtime.json`, `release.json`, `SHA256SUMS`, `SOURCES.txt`;
aplikacja przypina i pobiera dwa z nich — zip runtime'u i zip szablonu; `native_app.py release` odmawia bez `scripts/release_check_runtime_assets.py`). Łatki: 0111
`fe7470517c0617af59e40145f18ec2486acef0e73d02e43935872e462c451edb`, 0112 `2ee662cbbe31dca9198ee77469ab2a676066006dbb2a6e7cbcdc8306a41e53ba`, 0113 `94045dc26941d03edc558c9fc64bd4086939a31205d6190c2c9c866c9f1c5a48`; 0114 `8df0aa618953afc452de0b17706a961cfc6a80c64bebea85499cab0df83aff89`; Wine 1262 `3100cf1fb86d04a8a1137200de4bf83b508ac82b8919c10e62fb21231e619928`, 1261 `333126f0b0db57e254b7da593bfe54bc458789929f42b8ea3f38da2063ec88eb`, 1266
`476a3b51351dd1f386e620cff5d72c426776185b57b885ede95b12c6a7c17546`.

Przypięcia `.37` do wycofania (w locku pod `previous`): `eboot.bin` `54c606a8defa111ac006259ecef12dfeae6af5bca3a8e9df8b234f004c81c818`,
build id `218102cfc339afbc62f5dfb80031c619e660f3f7`, szablon `c819845ac1fcc016c90bb394e7c694072bb5facf84ab5e7d0dcab01303a23386`,
seria Wine 278 łatek `cf39b5a3…`.

## 5. Próba na konsoli i wycofanie

Próby (prywatne notatki weryfikacji, niepublikowane, §2): litery polskie w polu tekstowym gry Direct3D 11 (klawiatura na
kursorze nad HUD-em DXVK) i Direct3D 12 (VKD3D-Proton), Death Stranding z regułą (linie 1266 w logu), regresja menu i nakładki
(strony menu w HUD-zie DXVK, nakładka wydajności, kod QR adresu: drugi adres zamknięty od razu nie zostawia pierwszego).

Wycofanie na `.37` to aplikacja **1.4.3** z jej hostem, nie sam runtime: 1.4.4 przypina `.38` i uruchamia `/app0/pw.bin` `.38`.

1. Przywrócić 1.4.3 / `235d2eafa1fd` z **całego** zipu `dist/known-good/235d2eafa1fd/PPSA99587-1.4.3-test.zip` (folder
   `PPSA99587/` z hostem `.37` `pw.bin` `2c256dbe…`; sam `package/` go nie ma), potem `package/` i `manifest.json` do
   `.toolchain/deployed/PPSA99587/` (skill `app-change`, „Rollback”).
2. Runtime `.37` zostaje na konsoli (`pw-0.2.0-ps5pcgl.37`, `runtime/template/0.2.0-ps5pcgl.37`; pobieranie `.38` ich nie
   dotyka). Tylko gdy jego pliki trzeba wgrać ponownie — zawsze z `--in-title`:

```sh
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --in-title --lock .toolchain/runtime/package/0.2.0-ps5pcgl.37-in-title/UPSTREAM-0.2.0-ps5pcgl.37.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --in-title --lock .toolchain/runtime/package/0.2.0-ps5pcgl.37-in-title/UPSTREAM-0.2.0-ps5pcgl.37.json
```

3. Sprawdzić: Ustawienia pokazują runtime `0.2.0-ps5pcgl.37` jako gotowy; uruchomić jedną grę i przejrzeć `session-N.log`.

Aplikacja 1.4.3 na `.37` działa jak przed tą nocą (bez warstwy polskiej; Death Stranding bez 1266).

## 6. Poprawki po przeglądzie krzyżowym (fork 0114, Wine 1262)

Przegląd krzyżowy `.38` (werdykt „najpierw poprawić”) i poprawki:

| Uwaga | Poprawka |
| --- | --- |
| przeniesienie strony klawiatury z HUD-u DXVK na kursor oddawało pad grze, dopóki obraz nie był narysowany; Circle pokazywał stronę główną w HUD-zie DXVK, zanim klawiatura zeszła z kursora (wysoka) | `pw_overlay_cursor_move(o, on, elsewhere)`: w drodze na kursor (handoff) HUD DXVK dalej pokazuje stronę główną (zaznaczona Klawiatura), pad zostaje w menu, nic nie jest wykonywane do pierwszego udanego rysunku; 4 nieudane rysunki wracają do tej strony zamiast zamykać menu; w drodze z kursora (handback) HUD DXVK nic nie pokazuje i nic nie jest wykonywane, dopóki ukrycie się nie uda (`pw_overlay_cursor_hidden`); test hosta `test_handoff` |
| pokazanie, które wstawiło obraz, ale nie ustawiło pozycji (`-2` `libvulkan.prx`), nie było liczone jako obraz do ukrycia — QR i klawiatura mogły zostać po zamknięciu (średnia) | QR: `pw_url_cursor_result` liczy `-2` jako `up`; menu: `pw_overlay_cursor_installed` (`-2`, a na wyjściu tytułu włączony kursor) ustawia `menu_where` bez uznania obrazu za narysowany; nakładka wydajności tak samo; testy `test_pw_url`, `test_handoff` |
| pełnoekranowy obraz QR pierwszego adresu zostawał, gdy drugi adres zamknięto przed jego pierwszym obrazem (średnia, wcześniejsza) | nowy adres nie zeruje już `screen_shown` (osobny licznik `screen_counted`), więc zamknięcie wymazuje stary obraz |
| L2 trzymany przy zamykaniu menu: analogowy spust trafiał do gry w tickach zamknięcia; dotyk i ruch DualSense szły do gry przy otwartym menu (średnia) | `PwOverlayView` `zero_l2`/`zero_r2` (spust ukryty, dopóki jego przycisk jest wstrzymany, także po zamknięciu) i `still` (bez palców na touchpadzie, bez ruchu przy otwartym menu); test `test_handoff` |
| gra z surowym wejściem klawiatury `RIDEV_NOLEGACY` nie dostaje znaków Unicode (średnia) | **znane ograniczenie, bez poprawki:** serwer Wine nie robi surowego wejścia ze zdarzeń `KEYEVENTF_UNICODE` (jak Windows dla `VK_PACKET`), a `RIDEV_NOLEGACY` wyłącza `WM_CHAR`; w takiej grze polskie litery nie dojdą (ASCII działa przez klawisze wirtualne). Zwykłe pola tekstowe czytają `WM_CHAR` |
| znak dzielony na jednostki w osobnych rekordach: przy prawie pełnej kolejce mogło zginąć puszczenie klawisza, para zastępcza mogła się rozdzielić, różne wątki GUI wysyłały części (niska) | jeden rekord na znak: `PW_WINE_INPUT_CHAR` niesie wartość skalarną, łatka Wine **1262** wysyła wszystkie jednostki UTF-16 (każdą w dół i w górę) z wątku, który wziął rekord (`wine/ps5/input/pw_wine_char.h`, `pw_wine_char_events`, kopiowany do `dlls/win32u`); test `test_pw_wine_sink` |
| weryfikacja poprawek (niskie): handback mógł zamrozić menu, gdy HUD DXVK przestał czytać; adres WWW w trakcie handoff nie zamykał menu; powrót po nieudanych rysunkach działał „na ślepo” | handback kończy się po powrocie na kursor albo po rysunku; `pw_overlay_cursor_failed(o, 0)` zamyka menu także w handoff (bez liczenia `handoffs_failed`); powrót po nieudanych rysunkach jest `unseen`, dopóki tytuł nie przeniesie menu z powrotem do HUD-u DXVK; test `test_handoff` |
