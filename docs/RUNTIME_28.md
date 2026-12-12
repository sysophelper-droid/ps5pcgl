# Runtime `0.2.0-ps5steam.28` — moduły Wine, które ntdll ładuje w procesie pomocniczym (C39)

[English version](en/RUNTIME_28.md)

Stan: 2026-11-17 (**zbudowane, niewgrane**). Wcześniej: `0.2.0-ps5steam.27` ([RUNTIME_27.md](RUNTIME_27.md)). Zmieniają się
**`pw_child.elf`** (ładowacz programów uruchamianych przez grę) i **`eboot.bin`** tytułu (tylko liczba łatek forka). Seria Wine
(272 łatki), wszystkie moduły Wine (także `ntdll.prx.elf`), RADV, DXVK, VKD3D-Proton i szablon prefiksu (poza wersją w
`template.json`) są bajt w bajt jak w `.27`. **Żaden nowy plik** nie trafia do pakietu (poza źródłem łatki 0098).

| Łatka | Co |
| --- | --- |
| fork **0098** | moduły Unix, które ntdll otwiera w dziecku (`wow64native`, `wowprospero`, `win32u`, `winevulkan`, …), mapuje ładowacz przestrzeni użytkownika zamiast jądra: z `<ścieżka>.elf`, a gdy go nie ma — z samego `.prx` (jawny kontener podpisu); importy między modułami Wine przez tabele eksportów NID; linie `at 130` … `at 136`; `at 120` podaje najniższy moduł (nośnik elfldr pod 0x400000) |

## 1. Dlaczego

Próba na konsoli 2026-11-17 (runtime `.27`, Antstream Arcade z „Procesy pomocnicze” = `PW_CHILDREN=1`; proces pomocniczy CEF
to program 32-bitowy, WoW64): ntdll ładuje się w przestrzeni użytkownika (`at 120`: kandydaci libkernel 0x1 i 0x2001; `at 124`:
183 przez tablicę jądra, 2 nasze, 0 nierozwiązanych; `at 127 … status 0`), kroki 1–6, haki, wątek Wine, „wine startup: …
server connected”, ładują się `ntdll.dll` i `wow64.dll` (strona PE). Potem:

```
trace:seh:handle_syscall_fault code=c0000005 addr=800484000 ip=800484000 ...
err:seh:handle_syscall_fault syscall fault 0xc0000005 at 800484000
Unloaded module wow64native.dll
err:wow:load_environment_cpu_dll wow64native.dll not loaded (c0000142); using the prefix's CPU
```

i to samo dla `wowprospero.dll` pod `0x800494000`, `err:wow:load_64bit_module failed to load dll c0000142`, koniec procesu.
Strona Unix tych bibliotek (`wow64native.prx`, `wowprospero.prx`) idzie przez `dlopen` ntdll, czyli `pw_wine_dl` i import
`sceKernelLoadStartModule` (NID `wzvqT4UqKX8`) z libkernel: ładowacz jądra mapuje fałszywie podpisany moduł, a jego tekst daje
błąd pagera — ten sam, który w `.25` zatrzymał samo ntdll.

Druga sprawa z tego logu: dziesiątki `err:virtual:anon_mmap_tryfixed reservation refused for 10000-68000000: 400000-454000 is
"executable"`. To nie jest `pw_child.elf` — jest niezależny od położenia (ET_DYN zlinkowany od 0) i elfldr mapuje go gdzie
indziej. Zakres `0x400000`–`0x584000` zajmuje nośnik, w którym elfldr uruchamia każdy payload (jego `eboot.bin`, który jądro
kładzie właśnie tam; PS5_MihawkOS `docs/IA32_DESIGN.md` zmierzył tę samą mapę: tekst `+0x54000` tylko do wykonania, dwa
segmenty tylko do odczytu, dane `+0x110000`). Nośnika nie da się przelinkować. Wine kładzie program relokowalny gdzie indziej
(MihawkOS: `0x110000`), a oddanie zakresu nośnika (MihawkOS `carrier_release`) psuło tam programy relokowalne (sterowniki
dźwięku i kontrolera 32-bit, `c0000135`) i bez dodatkowej łatki Wine (zamiana pamięci wykonywalnej w zwolnionym zakresie na
JIT) potrafiło zatrzymać proces na stałe. Dlatego `.28` zostawia nośnik i tylko pokazuje mapę (`at 120`); program ze stałą
bazą `0x400000` pozostaje poza zasięgiem dzieci.

## 2. Zachowanie

- `src/pw_prx_elf.c/.h` (czyste, testowane na hoście):
  - `pw_prx_elf_from_self`: `.prx` z budowy Wine to jawny kontener podpisu (magia `0xEEF51454`, żaden zapisany segment nie
    jest szyfrowany ani kompresowany). ELF wraca tak, jak podaje go `ps5-native-tool self --extract` (prx-foundation
    `tooling/native/self_container.cpp`): zapisane nagłówki ELF i programu, każdy zapisany segment pod przesunięciem swojego
    nagłówka programu, zera gdzie indziej (bez nagłówków sekcji i rekordów wersji — ładowacz ich nie czyta). Segment
    szyfrowany lub kompresowany (moduł sklepowy) → `ERR_UNSUPPORTED`, czyli jądro. Dzięki temu nie trzeba wysyłać kolejnych
    niepodpisanych ELF-ów: każdy moduł Unix pakietu, także `wow64native`, `libgnutls` i `secur32` z wydania prospero-win (nie
    z naszej budowy Wine), daje się przeczytać taki, jaki jest.
  - `pw_prx_elf_load` zapisuje tablicę symboli dynamicznych obrazu (rozmiar z `DT_SCE_SYMTABSZ`, inaczej `nchain` z
    `DT_HASH`, tylko gdy leży w obrazie); `pw_prx_elf_export(obraz, NID)` — adres zdefiniowanego symbolu `NID#lib#mod`, czyli
    tabela eksportów, z którą jądro dopasowuje import sąsiada.
  - `pw_prx_elf_names_library` (`libSceNet.sprx` to `libSceNet`, nie `libSceNetCtl`), `pw_prx_elf_routed` (moduł Wine:
    `/<katalog>/<nazwa>.prx` poza `/system/`; nigdy przy `PW_CHILD_KERNEL_LOADER=1`) i rejestr modułów (po ścieżce, nazwie
    biblioteki i uchwycie; ntdll zostaje przy `0x7fe00001`, kolejne dostają następne uchwyty, najwyżej 32; ta sama ścieżka to
    ten sam moduł i jedna referencja więcej).
- `native/pw_prx_elf_ps5.c/.h`: każdy moduł mapowany przez ten ładowacz dostaje od niego, zamiast od libkernel,
  `sceKernelLoadStartModule` (`wzvqT4UqKX8`), `sceKernelStopUnloadModule` (`QKd0qM58Qes`) i `sceKernelDlsym` (`LwG8g3niqwA`) —
  obok `sceKernelGetModuleInfo` (`kUpgrXIrz7Q`) z `.26`. Moduł Wine czytany jest z `<ścieżka>.elf`, gdy jest w pakiecie (ntdll),
  inaczej z samego kontenera; mapowany jak ntdll (zarezerwowany zakres, relokacje, tekst do pamięci JIT). Jego importy z modułu
  Wine, który ładowacz już trzyma (biblioteka `ntdll`, `win32u` z tabeli `SCE_IMPORT_LIB` modułu), idą przez tabelę eksportów
  tego modułu; sąsiad, z którego importuje, a którego jeszcze nie ma, ładuje się najpierw z tego samego katalogu (najwyżej 4
  poziomy). Importy libkernel jak w `.27`; innej biblioteki systemowej — po nazwach z listy modułów (lista czytana ponownie raz,
  gdy jej nie zna; **nigdy** nie ładowana tutaj: MihawkOS widział, jak ładowanie modułu systemowego w tym nośniku zatrzymało
  proces na stałe). `module_start` wywołuje `pw_wine_dl`, jak przy ładowaczu jądra. Biblioteka systemowa, brak pliku albo
  kontener nie do przeczytania → jądro. Wyładowanie zdejmuje referencję i zostawia mapowanie (kod może jeszcze wskazywać na
  moduł; ponowne załadowanie daje ten sam uchwyt). Informacja o module i `dlsym` odpowiadają dla uchwytów ładowacza z obrazu
  (eksport NID, potem nazwa z deskryptora), dla innych — jądro. Linia funkcji nierozwiązanego importu mówi teraz
  `pw_prx_elf: unresolved import <NID> of a Wine module was called`.
- `native/child/pw_child.c`: nowe linie (nazwy własnych modułów Wine i liczby, nic więcej).

| Linia | Znaczenie |
| --- | --- |
| `at 120: lowest module <nazwa> 0x<s>-0x<e>, this loader's text 0x<a>` | najniżej zmapowany moduł listy (nośnik elfldr) i tekst ładowacza |
| `at 130: module <m> user-space next, <n> bytes from its .elf\|the container, depth <d>` | moduł idzie do ładowacza przestrzeni użytkownika |
| `at 131: module <m> user-space, status <s>, <n> segments, <n> libraries, handle 0x<h>` | wynik (0 = OK) i uchwyt |
| `at 131: module <m> imports <a> by Wine modules, <b> by dlsym, <c> by the kernel's table, <d> ours, <u> unresolved; text <j> by JIT memory, <k> by the kernel's mprotect, <f> refused; list again <r>` | importy i ochrona tekstu |
| `module <m>: unresolved import <NID>` (do 4) | nierozwiązane importy |
| `at 132: module <m> kernel (<powód>)` | do jądra: `not a Wine module`, `no file`, `not a plaintext container`, `no slot left` |
| `at 133: module <m> kernel, handle 0x<h>` | odpowiedź jądra |
| `at 134: module <m> needs <biblioteka>, loaded first` | sąsiad ładowany najpierw (potem jego `at 130`/`131`) |
| `at 135: module <m> again, handle 0x<h>, references <n>` | moduł już załadowany |
| `at 136: module <m> unload, handle 0x<h>, references <n>, kept mapped` | wyładowanie |
| `pw_prx_elf: unresolved import <NID> of a Wine module was called` | wywołany nierozwiązany import (proces kończy się) |

Linia `fault …` bez zmian; po starcie Wine błędy zgłasza Wine (`handle_syscall_fault` jak w `.27`). Przełącznik
`PW_CHILD_KERNEL_LOADER=1` dalej oznacza ładowacz jądra dla wszystkiego (wtedy żadna z tych podmian nie działa). Bez nowej
możliwości (29 jak `.27`); aplikacja 1.2.3 działa z `.28` jak z `.27`.

## 3. Testy

- Test hosta forka `test_pw_prx_elf` (w budowie tytułu, clang-18, `host_tests.log`: `prx elf passed: … plaintext container,
  export table, routing, registry`) z nowym `test_runtime28`: kontener wokół obrazu testowego odbudowany i załadowany, odmowy
  (pojemność, segment szyfrowany i kompresowany, brak kontenera, ucięcie, identyfikator poza nagłówkami), tabela eksportów
  (bez rozmiaru → brak tabeli, rozmiar poza obrazem → 0, symbol niezdefiniowany i prefiks NID-u nie pasują), nazwy bibliotek,
  reguła kierowania, rejestr do 32 modułów. Dodatkowo gcc z ASan/UBSan w obrazie `ps5steam-runtime-wineps5:2` — OK.
- `pw_child.elf` skompilowany z SDK payloadów v0.42 (`-Werror`) w budowie tytułu.
- `python3 scripts/fork.py check --wine`: 97 łatek, każda się nakłada (także po `upstream-patches/`).
- `tests/runtime28_modules_harness.c` (ASan/UBSan, clang na Macu, z `tests/test_runtime28.py`): rdzeń forka odbudowuje każdy z
  18 modułów Unix **spakowanego** `.28` z jego kontenera i ładuje go do pamięci hosta, ntdll pierwszy: wszystkie się ładują
  (5 segmentów, `module_start`), każdy import z `ntdll`/`win32u` rozwiązuje się przez tabelę eksportów (`wow64native` 5,
  `wowprospero` 13, `win32u` 91, `winevulkan` 8, nierozwiązanych 0); sam `winevulkan` ładuje najpierw `ntdll`, potem `win32u`;
  odbudowany ntdll równa się `ntdll.prx.elf` w nagłówkach, 5 PT_LOAD i PT_DYNAMIC.
- `tests/test_runtime28.py` (13 testów): zamek (wersja, przypięcia `.27` do wycofania, własne przypięcia, łatka 0098 bez
  możliwości, kolejność serii, Wine bez zmian i jedyny `.prx.elf` to ntdll), treść łatki (autor, pliki, rdzeń, kod konsoli z
  NID-ami liczonymi w Pythonie, linie dziecka, opis), dokumentacja, pakiet (kopia zamka, `pw_child.elf` w zipie, lista modułów
  Unix) i harness.
- Wyniki: wszystkie `tests/test_runtime*.py` — 567 OK (7 pominiętych); `tests.test_runtime_bump`, `tests.test_fork_tool`,
  `tests.test_runtime_deploy` — 59 OK; pełny `make test` nieuruchomiony.

## 4. Pakiet

Budowy: jeden przebieg (bez porównania powtarzalności) — `title`, `template-overlay` i `package` po razie. `wine-ps5` nie był
budowany (Wine bez zmian).

| Plik | SHA-256 | Uwagi |
| --- | --- | --- |
| `ps5steam-runtime-0.2.0-ps5steam.28.zip` | `72b2dcb0457bae43dde2a5891d728fcdf1c397401a9c6113be8ba6fad712b022` | 374 145 376 B, 2472 pliki (+ źródło łatki 0098) |
| manifest `ps5steam-runtime.json` | `92a0010030c5994955452237fa3bdad5c1720376f2d4699d142f646d0e89b46b` | 492 561 B, 29 możliwości (jak `.27`) |
| `package.json` | `f0bfa5ddca49aa7654301fec6381ffe303ed44e799c369bd5f186d2d5207143f` | 21 123 B |
| `eboot.bin` tytułu | `43e3cb9ea29d374ce428eab73ff7f44c18536b3fef207852b0d9cdcc3dc13e9a` | 308 943 B, fork 0001–0098, build id `f87cfe0d4e58adf92f9f8774ce3c2148db12bedb` |
| `pw_child.elf` | `d462c34290c3b163e70df3c4fd773f6359d0826fd07e1f3f15c6aac49a3ced96` | 186 584 B (`.27`: 185 800 B, `66962744…`); przypięte jako `fork.child_loader_sha256` |
| szablon `ps5steam-template-0.2.0-ps5steam.28.zip` | `ccd3680c834761acc1a09878eee66d4b3882f3adbf3d155c306192a97b9a093a` | 136 971 101 B, 1932 pliki, jak `.27` poza wersją |
| `template.json` | `f743a58da8c9c1cb415e7d9c517bb87989090422e7636f9577a1538df3ab1b16` | 335 128 B |
| kopia zamka `UPSTREAM-0.2.0-ps5steam.28.json` (= `UPSTREAM.json`) | `8a816a6f0d9d640ebbf4874984ab1bf0b9fa26f8f008d31ef6af279a42298aff` | 275 932 B, w `.toolchain/runtime/package/0.2.0-ps5steam.28/` |

`runtime_build.py verify` OK. Folder do ręcznego wgrania: `dist/console-upload-runtime28` (zmiana nazwy katalogu szablonu
`.27` → `.28` + 5 plików: `eboot.bin`, `pw_child.elf`, manifest, źródło łatki 0098, `template.json`; `upload.json`
`92e7f83c4705a4ed8c21ef18d6d7d88d219c7a16ada7c0bcb5d83387eef7ad95`).

## 5. Próba na konsoli i wycofanie

1. Antstream Arcade z „Procesy pomocnicze” (`PW_CHILDREN=1`): w `session-N.log` linie dziecka jak w `.27` (`at 120` … `at 127`,
   `at 103` … `at 113`, `at 7` … `at 11`) i nowa `at 120: lowest module …`. Po „wine startup” dla każdego modułu Unix, który
   otwiera ntdll: `at 130` i `at 131` (status 0, `unresolved` 0) — najpierw `wow64native.prx` i `wowprospero.prx`, potem
   `win32u.prx` i inne. Bez `handle_syscall_fault … at 800484000` i bez `wow64native.dll not loaded`.
2. Do odczytu, gdy coś zawiedzie: `at 131` z `status` ≠ 0 albo `unresolved` > 0 (wtedy `module <m>: unresolved import <NID>`),
   `at 132` (który moduł poszedł do jądra i dlaczego), `text … refused` (pamięć JIT). Linia `at 120: lowest module` powinna
   pokazać `eboot.bin 0x400000-0x584000` i tekst ładowacza wysoko; inne wartości oznaczają inną mapę niż u MihawkOS.
3. Dowolna gra bez „Procesy pomocnicze”: start i gra jak w `.27` (tytuł ładuje moduły przez jądro jak dotąd).

**Co zostaje (poza zakresem `.28`):** pamięć wykonywalna dla kodu PE w procesie z elfldr (MihawkOS daje ntdll własne
`mmap`/`mprotect` przez JIT — łatki Wine, których nasze Wine nie ma) — kolejna przeszkoda, jeśli WoW64 ruszy; program ze stałą
bazą `0x400000` w dziecku (wymaga oddania zakresu nośnika i zamiany pamięci wykonywalnej na JIT w Wine).

Wycofanie do `.27` przez zamek (aplikacja 1.2.3 działa z `.27` — te same bity możliwości):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5steam.27/UPSTREAM-0.2.0-ps5steam.27.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.27/UPSTREAM-0.2.0-ps5steam.27.json
```
