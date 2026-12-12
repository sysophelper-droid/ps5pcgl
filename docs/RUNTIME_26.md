# Runtime `0.2.0-ps5steam.26` — ntdll ładowany w procesie pomocniczym bez jądra (C39)

[English version](en/RUNTIME_26.md)

Stan: 2026-11-17 (**zbudowane, niewgrane**). Wcześniej: `0.2.0-ps5steam.25` ([RUNTIME_25.md](RUNTIME_25.md)). Zmieniają się
**`pw_child.elf`** (ładowacz programów uruchamianych przez grę), tytuł przez liczbę łatek forka i **nowy plik**
`win/wine/lib/wine/x86_64-unix/ntdll.prx.elf` (niepodpisany ELF ntdll, z którego budowa Wine podpisuje `ntdll.prx`). Seria Wine
(272 łatki), wszystkie dotychczasowe moduły Wine (także `ntdll.prx`), RADV, DXVK, VKD3D-Proton i szablon prefiksu (poza wersją
w `template.json`) są bajt w bajt jak w `.25`.

| Łatka | Co |
| --- | --- |
| fork **0096** | `pw_child.elf` mapuje `ntdll.prx.elf` sam (ładowacz przestrzeni użytkownika przeniesiony z PS5_MihawkOS `ee6f530`, GPL-3.0-or-later) i podaje wynik `pw_wine_start_load` jako jego `load_start`/`module_info`; `PW_CHILD_KERNEL_LOADER=1` zostawia ładowacz jądra |

## 1. Dlaczego

Próba na konsoli 2026-11-17 (runtime `.25`, Antstream Arcade z „Procesy pomocnicze” = `PW_CHILDREN=1`, elfldr na 9021), każde
dziecko (pid 897…902) tak samo:

```
PW_CHILD 897: pw_child e82c52d8: at 5: ntdll next, prefix 1
PW_CHILD 897: pw_child e82c52d8: at 102: ntdll step 1 (0)
PW_CHILD 897: pw_child e82c52d8: fault signal=11 addr=0x800484000 pc=0x800484000 at=102 module=none
```

Punkt 102 to wywołanie `sceKernelLoadStartModule(ntdll.prx)`: ładowacz modułów jądra zatrzymuje proces uruchomiony przez elfldr
wewnątrz ładowania naszego `ntdll.prx` (fałszywie podpisanego), choć tytuł ładuje ten sam plik bez kłopotu. PS5_MihawkOS opisuje
dokładnie to w `src/pw_prx_elf.h` (11.00, 12.40, 13.40, 13.59: błąd pagera w tekście `ntdll.prx`, errno 92) i dlatego każdy jego
proces pomocniczy mapuje niepodpisany ELF modułu sam.

## 2. Zachowanie

Przeniesione z PS5_MihawkOS `ee6f530` (Mihawk, GPL-3.0-or-later; pliki zachowują SPDX i mają linię „Ported from PS5_MihawkOS
ee6f530 <ścieżka> (GPL-3.0-or-later, Mihawk)”, `LICENSING.md` forka mówi, że tylko `pw_child.elf` je linkuje):

| Plik forka | Skąd | Co |
| --- | --- | --- |
| `src/pw_prx_elf.c/.h` | `src/pw_prx_elf.c/.h` | czysty rdzeń `pw_prx_elf_load` bez zmian: PT_LOAD przez wywołanie zwrotne, kopiowanie, RELA/JMPREL (RELATIVE, GLOB_DAT, JUMP_SLOT, 64), podział importu `NID#lib#mod`, ochrona po relokacji, deskryptor PRXDESC1 i `module_start`; dodane u nas (czyste, z kontrolą granic): zakres obrazu, tabela `SCE_IMPORT_LIB`, litera biblioteki, rekord `SceKernelModuleInfo`, plan ochrony stron, wybór ładowacza |
| `native/pw_prx_elf_ps5.c/.h` | `native/pw_prx_elf_ps5.c/.h` | odczyt `<ntdll.prx>.elf`, zakres z `sceKernelReserveVirtualRange` mapowany RW, importy, tekst do pamięci JIT (`jit_over`), dane tylko do odczytu; bez przeniesienia danych do pamięci bezpośredniej, tabeli eksportów i modułów sąsiednich |
| `tests/test_pw_prx_elf.c` | `tests/test_pw_prx_elf.c` | ich test + obraz dwusegmentowy jak `ntdll.prx.elf` (0xFE18, `NID#B#C`/`NID#A#B` przez tabelę importów, zmieniony bias odrzucony), rekord informacji o module czytany z powrotem, plan ochrony |

Jak dziecko ładuje teraz ntdll (`native/child/pw_child.c`):

1. Ścieżka: `boot.ntdll` (ten sam `ntdll.prx`, co dotąd) + `.elf` → `…/x86_64-unix/ntdll.prx.elf` (do 64 MiB, odczyt do pamięci).
2. Zakres obrazu (`0x314000` B dla ntdll) z `sceKernelReserveVirtualRange`, mapowany `MAP_FIXED` anonimowo RW (bez rezerwacji:
   `sceKernelMmap` w miejscu wybranym przez jądro).
3. Rdzeń kopiuje 5 segmentów i stosuje relokacje. Importy: `sceKernelGetModuleInfo` ntdll (NID `kUpgrXIrz7Q`) dostaje naszą
   funkcję, reszta — litera biblioteki → nazwa z tabeli `SCE_IMPORT_LIB` (ntdll: A = `libSceLibcInternal`, B = `libkernel`) →
   uchwyt z listy modułów procesu (`libkernel` awaryjnie 0x2001, `libSceLibcInternal` awaryjnie ładowany z
   `/system/common/lib/libSceLibcInternal.sprx`) → `sceKernelDlsym(uchwyt, NID)`, potem `kernel_dynlib_resolve` z SDK payloadów
   (tablica symboli jądra). Nierozwiązany import dostaje funkcję, która mówi o tym i kończy proces; ładowanie idzie dalej, żeby
   jedna próba policzyła wszystkie.
4. Ochrona stron (16 KiB; zapis wygrywa, potem wykonanie, inaczej odczyt): tekst kopiowany do pamięci JIT
   (`sceKernelJitCreateSharedMemory`, RX), gdy jej odmówiono — `kernel_mprotect` z SDK; dane tylko do odczytu `sceKernelMprotect`.
5. Uchwyt `0x7fe00001` wraca do `pw_wine_start_load`, który dalej działa jak przy jądrze: informacja o module (z obrazu, tekst
   jako sam execute — deskryptor jest w danych), deskryptor, `__wine_main`, `module_start` (konstruktory ntdll), `pw_wine_dl_adopt`.
   Ten sam `sceKernelGetModuleInfo` w ntdll obsługuje nasz uchwyt, a każdy inny przekazuje jądru, więc `dladdr` i adopcja ntdll
   działają bez zmian w Wine. `src/pw_wine_start.c` bez zmian; tytuł ładuje ntdll jak dotąd przez jądro.

Nowe linie (tylko liczby i stały tekst; liczniki importów liczą relokacje):

| Linia | Znaczenie |
| --- | --- |
| `at 5: ntdll next, prefix <0\|1>, user-space loader <0\|1>` | który ładowacz |
| `at 121: ntdll.prx.elf read, <n> bytes` | plik przeczytany |
| `at 122: <n> bytes mapped read-write, reserved <0\|1>` | zakres zmapowany |
| `at 123: relocated, status <s>, <n> segments, <n> libraries` | wynik `pw_prx_elf_load` (0 = OK) |
| `at 124: imports <a> by dlsym, <b> by the kernel's table, <c> ours, <d> unresolved` (+ `unresolved import <NID>`, do 4) | rozwiązywanie importów |
| `at 125: protections next, <n> runs` | plan ochrony |
| `at 126: text <j> by JIT memory, <k> by the kernel's mprotect, <f> refused; read-only data <r> refused` | ochrona |
| `at 127: ntdll mapped in user space, status 0` | gotowe; dalej `at 103: ntdll step 1 done, 2145386497` (uchwyt) i kroki 2–6 |

Linia `fault …` bierze segmenty obrazu, zanim `pw_wine_start` ma własne (`ntdll_segment=<i> offset=0x…` także w krokach 121–127).
Przełącznik `PW_CHILD_KERNEL_LOADER=1` (rodzina `PW_`): ścieżka jądra z `.25` (z ponowieniem po `libc.prx` tytułu) dla porównania.
Bez nowej możliwości (29 jak `.25`); aplikacja 1.2.2 działa z `.26` jak z `.25`.

## 3. Testy

- Test hosta forka `test_pw_prx_elf` (w budowie tytułu, clang-18; dołożony do pętli testów w `docker/runtime/build-title.sh`):
  ich przypadki (mapowanie z biasem i stałe, BSS, RELATIVE/GLOB_DAT/JUMP_SLOT/64, ochrona po relokacji, deskryptor,
  `module_start`, błędy typowane) + nasze (obraz dwusegmentowy 0xFE18, tabela importów, zmieniony bias, rekord informacji o
  module, plan ochrony, przełącznik). Dodatkowo pod gcc z ASan/UBSan w obrazie `ps5steam-runtime-wineps5:2` — OK.
- `tests/runtime26_prx_elf_harness.c` (ASan/UBSan, clang na Macu, z `tests/test_runtime26.py`): rdzeń forka ładuje **spakowany**
  `ntdll.prx.elf` do pamięci hosta: 5 segmentów, deskryptor z 59 eksportami (`__wine_main`, `module_start`, `pw_wine_dl_adopt`,
  `__wine_ps5_set_spawn`, `__wine_ps5_set_thread_registry`), relokacje importów 66 × `libSceLibcInternal` + 119 × `libkernel`
  (w tym 2 × `sceKernelGetModuleInfo`), 0 nazw zwykłych, 6 przebiegów ochrony, rekord informacji o module odczytany z powrotem
  znajduje ten sam deskryptor.
- `pw_child.elf` skompilowany z SDK payloadów v0.42 (`-Werror`); `kernel_dynlib_resolve` i `kernel_mprotect` z `crt1.o` SDK.
- `python3 scripts/fork.py check --wine`: 95 łatek, każda się nakłada (także po `upstream-patches/`).
- `tests/test_runtime26.py` (15 testów): zamek (wersja, przypięcia `.25` do wycofania, łatka 0096 z pochodzeniem, kolejność serii,
  seria Wine 272 i moduły `.25` + nowy `ntdll.prx.elf` w `ship`/`added`), treść łatki (autor, pliki, licencje i linie „Ported
  from”, rdzeń, kod konsoli, NID `sceKernelGetModuleInfo` liczony w Pythonie, linie `at 121`–`127` bez `%s`, przełącznik), skrypty
  (`build-wine-ps5.sh`, `ship_name_ok`), dokumentacja, pakiet (ELF w zipie: 0xFE18, `PRXDESC1`, import `kUpgrXIrz7Q`) i harness.
- `tests/test_runtime_build.py`: `test_ship_names` i `test_build_pins` znają `x86_64-unix/ntdll.prx.elf` (dopisane, nic nie usunięte).
- Wyniki: wszystkie `tests/test_runtime*.py` — 540 OK (7 pominiętych); `tests.test_runtime_bump`, `tests.test_fork_tool`,
  `tests.test_runtime_deploy` — 59 OK; pełny `make test` nieuruchomiony.

## 4. Pakiet

| Plik | SHA-256 | Uwagi |
| --- | --- | --- |
| `ps5steam-runtime-0.2.0-ps5steam.26.zip` | `9a0116378bc78d1a745243314ceb36a02b5dafb3c62e6b44e7aa66531fbb55f7` | 374 098 485 B, 2470 plików (+ `ntdll.prx.elf`, źródło łatki 0096); dwa przebiegi identyczne |
| manifest `ps5steam-runtime.json` | `d8d54d7e86b638548be3fe319ea6ec940de11caa30b99f23e3f171c08633e076` | 491 841 B, 29 możliwości (jak `.25`) |
| `package.json` | `6d7dbe7035e0902f7f247683685b57ced4faefa7eded7718519699e888f6b871` | 21 123 B |
| `eboot.bin` tytułu | `5323c549f2b0b800c36cde106ed95d4d508218cb7fb489203d178778df2da8e7` | 308 495 B, fork 0001–0096, build id `d42fdea4e044192ad2c7d0b876aae8924ce65257`; dwie budowy identyczne |
| `pw_child.elf` | `57c31c4bc93b40d04d0b380fb5685b6f2cce1de73e7616917010293f17deb783` | 148 448 B (`.25`: 146 592 B, `3d8b3db81846d32930453f895378171d591cc1a7698248393bf36a855062d674`); dwie budowy identyczne; przypięte jako `fork.child_loader_sha256` |
| `x86_64-unix/ntdll.prx.elf` (nowy) | `ac0257b79fc4f06be7f7c555f9d54b7472fdd3100f653081b1026c6ae0ec090d` | 1 002 572 B, typ 0xFE18, 5 PT_LOAD (p_align 0x4000), PRXDESC1; `wine_ps5.ship`/`added`, `previous_modules_sha256[".25"]` = null |
| szablon `ps5steam-template-0.2.0-ps5steam.26.zip` | `9e3977cf32c189947ddff6e3a872d9c217faabe17cbebdf0c21b6561b1422c2a` | 136 971 101 B, 1932 pliki, jak `.25` poza wersją; dwa przebiegi identyczne |
| `template.json` | `04b940f304412d94b433b94e0cffbea4ad9f2efe586e1a8384ce59571f39bd0c` | 335 128 B |
| kopia zamka `UPSTREAM-0.2.0-ps5steam.26.json` (= `UPSTREAM.json`) | `6575cf7151c6dca5df099507e79c5df6c3d7ba7c3723ff0d01abd329d46a1303` | 271 906 B, w `.toolchain/runtime/package/0.2.0-ps5steam.26/` |

`wine-ps5` (zmieniony `docker/runtime/build-wine-ps5.sh`: kopiuje `ntdll.elf` jako `prx/ntdll.prx.elf`, sprawdza go i wpisuje do
`SHA256SUMS`) zbudowany dwa razy, oba z pełną przebudową: `SHA256SUMS` identyczne
(`6aa7d2ab4d49188e08ddfa53f2be39acc9c701e332ce75cbcee8fc277ce9a462`); bez wiersza `ntdll.prx.elf` to dokładnie `SHA256SUMS` `.24`/`.25`
(`1afe90ea9d125c1f634ace31ce506959a80a5fd24e2b1e3a3586305d0a67d8b3`), więc wszystkie moduły (w tym `ntdll.prx`
`42d5b2ddf30801affbae15ee5ab16f11269baeecf125d36099e54d9d0513ced8`) są bajt w bajt jak przypięte. `runtime_build.py verify` OK.
Folder do ręcznego wgrania: `dist/console-upload-runtime26` (zmiana nazwy katalogu szablonu `.25` → `.26` + 7 plików: `eboot.bin`,
`pw_child.elf`, manifest, źródło łatki 0096, `SOURCE.txt`, `template.json`, `ntdll.prx.elf`; `upload.json`
`def9339121c4f2f29b71ab74d2380958bc4cb5646f9a8e4aea3af4e5078f3fdf`).

## 5. Próba na konsoli i następny krok

1. Antstream Arcade z „Procesy pomocnicze” (`PW_CHILDREN=1`), elfldr na 9021: w `session-N.log` linie dziecka
   `at 5: … user-space loader 1`, potem `at 121` … `at 127` i dalej `at 103` … `at 113` (kroki `pw_wine_start_load`), `at 7` …
   `at 11`. Do odczytu: liczby w `at 124` (ile importów przez `sceKernelDlsym`, ile przez tablicę jądra, ile nierozwiązanych —
   wtedy także NID-y) i `at 126` (czy tekst wszedł do pamięci JIT, czy przez `kernel_mprotect`). Linia `fault …` z
   `ntdll_segment=<i> offset=0x…` da się odczytać w `ntdll.shared.elf`/`ntdll.prx.elf`.
2. Porównanie: ta sama próba z `PW_CHILD_KERNEL_LOADER=1` w profilu gry — oczekiwane zachowanie `.25` (`fault … at=102`).
3. Dowolna gra bez „Procesy pomocnicze”: start i gra jak w `.25` (tytuł ładuje ntdll jak dotąd).

**Następny krok (poza zakresem `.26`):** moduły, które ntdll w dziecku ładuje sam (`win32u.prx`, `libfreetype.prx`, `wineps5`,
`winevulkan`/`libvulkan`, …), nadal idą przez `sceKernelLoadStartModule` jądra (`pw_wine_dl`) i najpewniej zatrzymają się tak samo.
MihawkOS robi dla nich: (a) `pw_wine_dl_configure` z własnymi `load_start`/`module_info` (`pw_prx_elf_ps5_load_start` ładuje
`<ścieżka>.elf`, uchwyt = indeks obrazu), (b) tabela eksportów każdego załadowanego modułu z jego symboli `NID#…` (importy
`win32u` z ntdll), (c) pliki `.prx.elf` każdego modułu w pakiecie (`tools/stage-wine.py`: wszystkie `*.elf` poza `*.shared.elf`,
plus własne `win32u-helper`/`libvulkan-helper`), (d) dane modułów w pamięci bezpośredniej. U nas wystarczy w `resolve_import`
skierować import `sceKernelLoadStartModule` ntdll (NID `wzvqT4UqKX8`) do ładowacza przestrzeni użytkownika (bez eksportu
`pw_wine_dl_configure` w Wine) i dołożyć eksporty NID. Druga sprawa: pamięć wykonywalna dla kodu PE w procesie z elfldr —
MihawkOS daje ntdll własne `mmap`/`mprotect` przez JIT (`__wine_ps5_set_payload_memory`, łatki Wine), czego nasze Wine nie ma.

Wycofanie do `.25` przez zamek (aplikacja 1.2.2 działa z `.25` — te same bity możliwości; nowy `ntdll.prx.elf` zostaje, nieużywany):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5steam.25/UPSTREAM-0.2.0-ps5steam.25.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.25/UPSTREAM-0.2.0-ps5steam.25.json
```
