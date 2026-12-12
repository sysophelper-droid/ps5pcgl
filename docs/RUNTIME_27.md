# Runtime `0.2.0-ps5steam.27` — importy libkernel ntdll w procesie pomocniczym (C39)

[English version](en/RUNTIME_27.md)

Stan: 2026-11-17 (**zbudowane, niewgrane**). Wcześniej: `0.2.0-ps5steam.26` ([RUNTIME_26.md](RUNTIME_26.md)). Zmieniają się
**`pw_child.elf`** (ładowacz programów uruchamianych przez grę) i **`eboot.bin`** tytułu (liczba łatek forka oraz
dokończenie odczytu wyjścia dziecka przed zamknięciem strumienia). Seria Wine (272 łatki), wszystkie moduły Wine (także
`ntdll.prx.elf`), RADV, DXVK, VKD3D-Proton i szablon prefiksu (poza wersją w `template.json`) są bajt w bajt jak w `.26`.

| Łatka | Co |
| --- | --- |
| fork **0097** | importy libkernel ntdll próbowane po kolei w każdym kandydacie (każdy moduł `libkernel*` z listy, potem uchwyty 0x1 i 0x2001); linia `at 120` z kandydatami i druga linia `at 124` z liczbami; osobna funkcja na każdy nierozwiązany NID; tytuł czyta resztę wyjścia dziecka przed `shutdown` strumienia |

## 1. Dlaczego

Próba na konsoli 2026-11-17 (runtime `.26`, Antstream Arcade z „Procesy pomocnicze” = `PW_CHILDREN=1`), log dziecka:

```
at 121: ntdll.prx.elf read, 1002572 bytes
at 122: 3227648 bytes mapped read-write, reserved 1
at 123: relocated, status 0, 5 segments, 2 libraries
at 124: imports 0 by dlsym, 66 by the kernel's table, 2 ours, 117 unresolved
unresolved import mqQMh1zPPT8 / 7H0iTOciTLo / 9BcDykPmo1I / PfccT7qURYE
at 125: protections next, 6 runs
at 126: text 1 by JIT memory, 0 by the kernel's mprotect, 0 refused; read-only data 0 refused
at 127: ntdll ma
```

potem `PW_CHILDREN start failed … step=ready errno=54`. Wszystkie 66 importów `libSceLibcInternal` rozwiązała tablica symboli
jądra (`kernel_dynlib_resolve`), a wszystkie importy `libkernel` (119, z czego 2 nasze) zawiodły. `scan_modules` w
`native/pw_prx_elf_ps5.c` brał **tylko pierwszy** moduł, którego nazwa zaczyna się od `libkernel`, a 0x2001 tylko wtedy, gdy
żaden nie pasował. SDK payloadów (`rtld_sprx.c`) w procesie z elfldr szuka libkernel pod uchwytem **0x1**, a 0x2001 bierze
dopiero wtedy, gdy pod 0x1 nie ma `sceKernelDlsym`. `sceKernelDlsym` z NID-em nie rozwiązał niczego (0 przez dlsym).

Ucięta linia `at 127` to sprawa tytułu, nie dziecka: dziecko pisze linie do 400 B, tytuł czyta strumień po 1024 B. Najpewniej
po porażce startu tytuł zrobił `shutdown(SHUT_RDWR)`, a `soshutdown` FreeBSD czyści wtedy bufor odbiorczy. Przepadła reszta
linii i wszystko po niej, w tym linia funkcji nierozwiązanego importu (ta pisze do fd 1, który dociera do tytułu jak linie
`say`).

## 2. Zachowanie

- `src/pw_prx_elf.c/.h`: nowa czysta funkcja `pw_prx_elf_kernel_candidates(names, handles, count, fixed, fixed_count, out,
  capacity)`. Zwraca każdy moduł listy z nazwą `libkernel*` i uchwytem > 0 (w kolejności listy), potem uchwyty stałe. Każdy
  uchwyt pojawia się raz, najwyżej `PW_PRX_ELF_KERNEL_CANDIDATES` = 8 pozycji, a dla uchwytów stałych zawsze zostaje miejsce.
- `native/pw_prx_elf_ps5.c`: lista modułów czytana na początku ładowania. Uchwyty stałe to 0x1 (SDK) i 0x2001 (tytuł). Import
  biblioteki `libkernel*` idzie przez kandydatów po kolei (dla każdego `sceKernelDlsym`, potem `kernel_dynlib_resolve`), a
  licznik `by_candidate[i]` zapisuje, który kandydat go rozwiązał. Import innej biblioteki, której własny uchwyt nie
  odpowiedział (oraz nazwa bez biblioteki), też próbuje kandydatów, a gdy nie ma własnego uchwytu — `libSceLibcInternal`, jak
  dotąd. Importy `libSceLibcInternal` rozwiązują się tak samo jak w `.26`.
- Nierozwiązany import: każdy osobny NID dostaje własną funkcję (128 slotów, dalsze dzielą jedną bez NID-u). Wywołana pisze
  `pw_prx_elf: unresolved import <NID> of ntdll was called` i kończy proces (`_exit(3)`).
- `native/pw_children_run.c` (tytuł): przy porażce startu i przy zamknięciu gniazda sterującego `drain_output` daje czytnikowi
  wyjścia czas na dokończenie odczytu, zanim strumień zostanie zamknięty: kończy po 60 ms bez nowych bajtów, najdłużej po 500 ms.

Nowe i zmienione linie dziecka (tylko liczby i nazwy bibliotek systemowych, oczyszczone do `[A-Za-z0-9_.-]`):

| Linia | Znaczenie |
| --- | --- |
| `at 120: modules <n> (list <s>), libSceLibcInternal 0x<h>, <k> libkernel candidates` | lista modułów (`<s>` = wynik `sceKernelGetModuleList`) |
| `libkernel candidate <i>: <nazwa>, handle 0x<h>` (do 8; `(fixed)` dla 0x1/0x2001) | kandydaci w kolejności prób |
| `at 124: imports <a> by dlsym, <b> by the kernel's table, <c> ours, <d> unresolved` | jak w `.26` |
| `at 124: libkernel by candidate <n0> <n1> …; other libraries by a candidate <m>` | ile importów libkernel rozwiązał każdy kandydat |
| `pw_prx_elf: unresolved import <NID> of ntdll was called` | nierozwiązany import wywołany (proces kończy się) |

Bez nowej możliwości (29 jak `.26`); aplikacja 1.2.3 działa z `.27` jak z `.26`.

## 3. Testy

- Testy hosta forka (w budowie tytułu, clang-18, `host_tests.log`): `test_pw_prx_elf` + `test_kernel_candidates` (kolejność,
  pominięcie uchwytu 0 i powtórzeń, brak listy, miejsce dla uchwytów stałych, złe argumenty) — `prx elf passed: … libkernel
  candidates`. `test_pw_children_run` + tryb `MODE_DIES`: 41 linii, koniec przed READY, czytnik biorący 64 B co 5 ms i
  `stream_shutdown`, który jak FreeBSD wyrzuca nieprzeczytane bajty. Ostatnia linia jest w logu (`pw_children_run: ok`). Na
  starym `pw_children_run.c` ten przypadek pada (sprawdzone). Liczenie deskryptorów na końcu czeka 700 ms zamiast 50.
  Dodatkowo gcc z ASan/UBSan w obrazie `ps5steam-runtime-wineps5:2`: oba OK (`test_pw_children_run` 5 przebiegów).
- `pw_child.elf` skompilowany z SDK payloadów v0.42 (`-Werror`) w budowie tytułu.
- `python3 scripts/fork.py check --wine`: 96 łatek, każda się nakłada (także po `upstream-patches/`).
- `tests/runtime27_candidates_harness.c` (ASan/UBSan, clang na Macu, z `tests/test_runtime27.py`): wybór kandydatów na
  listach jak w procesie elfldr.
- `tests/test_runtime27.py` (14 testów): zamek (wersja, przypięcia `.26` do wycofania, własne przypięcia, łatka 0097 bez
  możliwości, kolejność serii, Wine bez zmian), treść łatki (autor, pliki, rdzeń, kod konsoli, linie, `drain_output`, opis),
  dokumentacja, pakiet (kopia zamka) i harness.
- Wyniki: wszystkie `tests/test_runtime*.py` — 554 OK (7 pominiętych); `tests.test_runtime_bump`, `tests.test_fork_tool`,
  `tests.test_runtime_deploy` — 59 OK; pełny `make test` nieuruchomiony.

## 4. Pakiet

Budowy: polecenie użytkownika „jeden przebieg (bez porównania powtarzalności)” przyszło, gdy `title`, `template-overlay` i
`package` miały już po dwa przebiegi. Oba przebiegi każdego kroku dały identyczne pliki (sumy niżej); nic nie powtarzano po
tym poleceniu.

| Plik | SHA-256 | Uwagi |
| --- | --- | --- |
| `ps5steam-runtime-0.2.0-ps5steam.27.zip` | `972f4fd2bdfc5518400ea3c4191150445ffaa6f0e7f7dabdbc266fa2dc340dc6` | 374 119 010 B, 2471 plików (+ źródło łatki 0097) |
| manifest `ps5steam-runtime.json` | `651acfe7558a12bea91f0df411c1df529ddf791aef63b10940dae0a5559c3df0` | 492 201 B, 29 możliwości (jak `.26`) |
| `package.json` | `49b97a0d47fc9d693748024aa46f563ddbb02101009fe80489ec42d39064c9fd` | 21 123 B |
| `eboot.bin` tytułu | `5d7522427b9dcb5b2e2a9866d7492539610642c7a57266b2a56d075f50b76353` | 308 943 B, fork 0001–0097, build id `3fe6e9ba135e4ce1331fccfbb774eceea884f9d6` |
| `pw_child.elf` | `6696274421a7393c08dabcdf866677f49eff22d9cac47cce1837cafcf2a4cc11` | 185 800 B (`.26`: 148 448 B, `57c31c4b…`); przypięte jako `fork.child_loader_sha256` |
| szablon `ps5steam-template-0.2.0-ps5steam.27.zip` | `d730babfb042cc72dd498fe24498fc41818bc0ed305fcea6ab78e8c48031abfa` | 136 971 101 B, 1932 pliki, jak `.26` poza wersją |
| `template.json` | `de696786237183580224f8c9f7cb7be30bb8456705c0364cf4ebbe866cb78b24` | 335 128 B |
| kopia zamka `UPSTREAM-0.2.0-ps5steam.27.json` (= `UPSTREAM.json`) | `d9f1a5bbe49ca4ed3ab51aca2172a81ca0464b07da93f75ad9b1c6fc8e21c87a` | 273 839 B, w `.toolchain/runtime/package/0.2.0-ps5steam.27/` |

`wine-ps5` nie był budowany (Wine bez zmian). `runtime_build.py verify` OK. Folder do ręcznego wgrania:
`dist/console-upload-runtime27` (zmiana nazwy katalogu szablonu `.26` → `.27` + 5 plików: `eboot.bin`, `pw_child.elf`,
manifest, źródło łatki 0097, `template.json`; `upload.json` `cbcdcb89ee667c3ff40b3674db0de53ecaca24629db126ec31a0900ad4918b4f`).

## 5. Próba na konsoli i wycofanie

1. Antstream Arcade z „Procesy pomocnicze” (`PW_CHILDREN=1`): w `session-N.log` linia `at 120` z listą kandydatów (nazwa
   i uchwyt), potem `at 121` … `at 127` w całości. Do odczytu: druga linia `at 124`, czyli który kandydat rozwiązał importy
   libkernel; jeśli wciąż są nierozwiązane, to NID-y (`unresolved import …`) i ewentualnie linia
   `pw_prx_elf: unresolved import <NID> of ntdll was called`. Dalej `at 103` … `at 113`, `at 7` … `at 11`.
2. Jeśli żaden kandydat nie rozwiąże importów libkernel: nazwy z `at 120` pokażą, czy libkernel procesu jest na liście i pod
   jakim uchwytem. Następny krok to wtedy przejrzenie wszystkich modułów listy albo własne kopiowanie tablicy symboli.
3. Dowolna gra bez „Procesy pomocnicze”: start i gra jak w `.26`.

Wycofanie do `.26` przez zamek (aplikacja 1.2.3 działa z `.26` — te same bity możliwości):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5steam.26/UPSTREAM-0.2.0-ps5steam.26.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.26/UPSTREAM-0.2.0-ps5steam.26.json
```
