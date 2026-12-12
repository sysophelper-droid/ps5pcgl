# Runtime `0.2.0-ps5steam.33` — widok podąża za oknem Vulkana (mysz w Call of Juarez)

[English version](en/RUNTIME_33.md)

Data: 2026-11-18. Poprzednie wydanie: [RUNTIME_32.md](RUNTIME_32.md). Zmienia się `win32u.prx` i tytuł; `pw_child.elf`, RADV,
DXVK, VKD3D-Proton i zawartość prefiksu bez zmian. Bez nowej możliwości (aplikacja bez zmian; 1.2.10 działa z `.32` i `.33`).

| Łatka | Co |
| --- | --- |
| fork **0103** | dodaje łatkę Wine 1234 do serii |
| Wine **1234** (w forku 0103) | win32u (`ps5drv.c`): okno najwyższego poziomu, dla którego powstała powierzchnia Vulkana, jest zapamiętywane; `view_rect` daje jego widoczny prostokąt, gdy jest pokazane, a `move_cursor` bierze widok z `view_rect` zamiast z ostatniej klatki GDI |
| fork **0084** (zmieniona) | tylko wektory testów hosta (`tests/test_pw_netctl*.c`): adresy dokumentacyjne `192.0.2.x` i MAC `02:00:00:a1:b2:c3` zamiast prywatnych; kod tytułu ten sam, zmieniają się identyfikatory commitów serii i build id tytułu |

## 1. Dlaczego

Próba na konsoli (aplikacja 1.2.9, runtime `.32`): w Call of Juarez (GOG, DXVK, 1920×1080) kursor nie wychodził z lewego
górnego rogu, a obrót kamery myszą zatrzymywał się na krawędzi tego obszaru. Gra przed startem silnika pokazuje małe okno Javy;
to była ostatnia klatka GDI, zanim obraz przejął DXVK. Sterownik PS5 przelicza widok (obszar, w którym trzyma kursor — Wine
0670) tylko w `present_screen`, czyli dla klatek GDI, więc pod Vulkanem zostawał mały prostokąt okna Javy. „Widok: Cały pulpit
Wine” naprawiał to na konsoli; aplikacja 1.2.10 ustawia go dla `CoJ.exe` przepisem. `.33` naprawia przyczynę dla każdej gry
na Vulkanie (DXVK, VKD3D-Proton).

## 2. Zachowanie

- Utworzenie powierzchni Vulkana (`ps5_vulkan_surface_create`, powierzchnia płaszczyzny wyświetlacza) zapamiętuje okno
  najwyższego poziomu tej powierzchni (`NtUserGetAncestor(…, GA_ROOT)`).
- Od tej chwili `view_rect` zwraca widoczny prostokąt tego okna (przycięty do ekranu), dopóki okno jest pokazane; inaczej jak
  dotąd (okno trybu wyświetlania, obrys okien albo cały pulpit).
- `move_cursor` pod Vulkanem bierze widok z `view_rect` (klatki GDI go nie aktualizują).
- Gry GDI, tryby wyświetlania i gry bez pokazanego okna Vulkana — bez zmian. Poza konsolą nic się nie zmienia.

| Linia logu | Znaczenie |
| --- | --- |
| `wine-ps5: the shown view follows the Vulkan window` | raz na sesję: pierwsza powierzchnia Vulkana; od tej chwili widok i kursor podążają za jej oknem |

## 3. Testy

- `tests/test_runtime33.py`: zamek (wersja, piny `.32` do wycofania, łatka bez możliwości, kolejność serii, seria Wine 277 łatek,
  tylko `win32u.prx`), treść łatki 1234 (pliki, kod, jedyna usunięta linia `shown = view;`), dokumentacja, pakiet.
- `python3 scripts/fork.py check --wine`: 102 łatki forka, każda się nakłada (także po `upstream-patches/`).
- `tests.test_fork_tool`, `tests.test_runtime_build`: czubek serii = `eboot_build_id` (po przepięciu łatki 0084).
- Obiekt `dlls/win32u/ps5drv.o` skompilowany w kopii drzewa budowy bez ostrzeżeń; pełna budowa `wine-ps5`.

## 4. Pakiet

Każdy krok — `wine-ps5`, `title`, `template-overlay`, `package` — jeden przebieg (bez porównania powtarzalności).

| Plik | SHA-256 | Uwagi |
| --- | --- | --- |
| `ps5steam-runtime-0.2.0-ps5steam.33.zip` | `490e49f85c09d87cf61622fa37529f7539ac34a6f467b936da0abd0d01780a66` | 374 266 635 B, 2489 plików, 29 możliwości jak `.32` |
| manifest `ps5steam-runtime.json` | `d180f114c311dc70f5e99f6ada6fb9eb3ffcbf35c6de899b43262de4f2a1af55` | 494 362 B |
| `package.json` | `88ec879d4c1333bfbbfebc2c0d847ab66544e34e7074b874316f7b242b29f926` | 21 123 B |
| `eboot.bin` tytułu | `6ab4703105cd49717fa4001e2dbd122415b5a44835b9cab63596a17ef3ad092e` | 327 119 B, fork 0001–0103, build id `fe369c6cc385972d8c844a0ef11fedcc369ba1af` |
| `pw_child.elf` | `d9f18517206b0f2f171b02e47f34304c7dd79cd102379346d26476b08b7648a5` | bez zmian od `.32` |
| `win32u.prx` | `54706779602c8bb6007c31cbf2ab26cd333c5c80c7f74c6d2f656cc9031e8099` | 2 459 810 B (`.32`: `a0fc21d1…`); Wine 277 łatek, seria `fac272379087e2aa483e7ef12be7e57aeb04d8c75854365bfc5a23caf63eedae`; pozostałe moduły jak `.32` |
| szablon `ps5steam-template-0.2.0-ps5steam.33.zip` | `289e8120ed9a42f9e4f724f458334b5d95897f446368f92ee1950dcb16247a9d` | 136 971 102 B, 1932 plików, zawartość jak `.32` poza wersją |
| `template.json` | `faeb24f0d12b4e5dd306e1a745dbce1bbcaef625cbedbb3545d05472917e87ae` | 317 854 B |
| kopia zamka `UPSTREAM-0.2.0-ps5steam.33.json` | `4d29e37711ea2c0e42d536387974e8c2c35648f2284fec516e1ca305168b3959` | 288 751 B, w `.toolchain/runtime/package/0.2.0-ps5steam.33/` |

## 5. Próba na konsoli i wycofanie

1. Dowolna gra DXVK lub VKD3D-Proton: w `session-N.log` raz linia `wine-ps5: the shown view follows the Vulkan window`, kursor
   po całym ekranie gry. Najlepiej gra, która przed obrazem pokazuje małe okno (launcher) i ma „Widok: Okno gry”. Call of
   Juarez nie sprawdza sterownika, bo przepis 1.2.10 i tak daje mu cały pulpit.
2. Gra GDI (np. klasyk DirectDraw): kursor i obraz jak w `.32`, bez tej linii.

Wycofanie do `.32` przez zamek (aplikacja 1.2.10 działa z `.32` — te same bity możliwości):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5steam.32/UPSTREAM-0.2.0-ps5steam.32.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.32/UPSTREAM-0.2.0-ps5steam.32.json
```
