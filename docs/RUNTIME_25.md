# Runtime `0.2.0-ps5steam.25` — diagnostyka ładowacza procesów pomocniczych (C39)

[English version](en/RUNTIME_25.md)

Stan: 2026-11-17 (**zbudowane, niewgrane**). Wcześniej: `0.2.0-ps5steam.24` ([RUNTIME_24.md](RUNTIME_24.md)). Zmieniają się
**tylko tytuł (`eboot.bin`) i `pw_child.elf`** — łatka diagnostyczna po stronie tytułu. Moduły Wine (seria 272 łatki), RADV, DXVK,
VKD3D-Proton i szablon prefiksu (poza wersją w `template.json`) są bajt w bajt jak w `.24`.

| Łatka | Co |
| --- | --- |
| fork **0095** | `pw_child.elf`: numerowane punkty kontrolne `at <n>: …` w drodze do Wine (z krokami `pw_wine_start_load` przez nowe, opcjonalne `PwWineStartOps.progress`) i jedna linia przy sygnale krytycznym, zanim Wine ma własne procedury obsługi; tytuł zapisuje swoje linie `PW_CHILDREN …` i przekazane linie dziecka także do logu sesji |

## 1. Dlaczego

Próba na konsoli 2026-11-17 (aplikacja 1.2.2, runtime `.24`, Antstream Arcade z „Procesy pomocnicze” = `PW_CHILDREN=1`, elfldr na
porcie 9021; ps5log tytułu przez `dev.conf`):

```
PW_CHILDREN ready loader_bytes=113472 max_running=4 supervisor=1
PW_CHILDREN hand-over sockets in folder 4 of 4
PW_CHILD 864: pw_child e82c52d8: pid 864 starts (game's)
PW_CHILDREN ended pid=864 program=e82c52d8 class=cef how=output-closed after_s=0 lines=1 dropped=0 alive=1
PW_CHILDREN start failed program=e82c52d8 class=cef step=ready errno=54 pid=864
```

Trzy takie same próby, każda ok. 0,7 s. elfldr, wysłanie, `accept`, `HELLO`, `HANDOVER` i `HELD` działają; potem `pw_child.elf`
kończy się bez słowa: nie przychodzi żadna z dalszych linii (`ntdll.prx did not load…`, `ntdll load status=…`, `failed at …`),
więc proces kończy sygnał gdzieś między `HELD` a końcem `pw_wine_start_load()` (pętla środowiska, `setenv`,
`sceKernelLoadStartModule` dla `ntdll.prx`, jego `module_start`, wyszukania symboli). Linie tytułu `PW_CHILDREN …` szły tylko do
ps5log, nie do `/data/prospero-win/logs/session-N.log` (tam było tylko „did not start as a process of its own (errno 54)” z Wine).

Kod ścieżki startu dziecka nie pokazuje jednej konkretnej przyczyny, którą dałoby się bezpiecznie poprawić bez dowodu (kandydaci:
załadowanie `ntdll.prx` ze ścieżki piaskownicy tytułu w procesie uruchomionym przez elfldr, `module_start` ntdll wymagający stanu,
który ma tylko tytuł, zabicie procesu przez jądro); stąd **sama diagnostyka** — kolejna próba wskaże krok.

## 2. Zachowanie

Nic nie zmienia się w tym, co robi ładowacz ani tytuł. Nowe linie (tylko liczby i stały tekst — nigdy ścieżki, nazwy ani wartości
środowiska), w logu jako `PW_CHILD <pid>: pw_child <skrót>: …`:

| Linia | Znaczenie |
| --- | --- |
| `at 1: fault report <n>, standard input <0\|1>` | obsługa sygnałów założona (`13` = sześć sygnałów na osobnym stosie); `/dev/null` jako wejście |
| `at 2: held, <n> environment entries` | po `HELD` i zamknięciu gniazda przekazania |
| `at 3: environment set, <k> of <n>` | środowisko od Wine ustawione |
| `at 4: server socket variables set` | `WINESERVERSOCKET`, `WINE_PS5_SERVER_FD`, `WINE_PS5_HEADLESS`, `PW_CHILD` |
| `at 5: ntdll next, prefix <0\|1>` | zaraz przed `pw_wine_start_load` |
| `at 1NN: ntdll step <s> (<v>)` / `… done, <wynik>` | w `pw_wine_start_load`: przed (`NN` = 2·s) i po (2·s+1) kroku: 1 `sceKernelLoadStartModule` (wynik = uchwyt), 2 `sceKernelGetModuleInfo`, 3 deskryptor (przed: liczba segmentów), 4 `__wine_main` znalezione, 5 `module_start` ntdll (wynik), 6 `pw_wine_dl_adopt` |
| `at 6: ntdll again after libc.prx (result <r>)` | druga próba po `libc.prx` tytułu |
| `at 7` … `at 11` | ntdll załadowany (segmenty, wynik `module_start`), wyszukania zaczepów, zaczepy ustawione, środowisko Wine, wątek Wine uruchomiony (dalej `READY`) |
| `fault signal=<n> addr=0x… pc=0x… at=<n> ntdll_segment=<i> offset=0x…` | sygnał krytyczny (SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGSYS) przed procedurami Wine; `module=none`, gdy `pc` jest poza segmentami ntdll (albo nie są jeszcze znane); potem `_exit(128+sygnał)` |

Ostatnia linia `at …` przed końcem wskazuje krok. Przy `SIGKILL` (nie da się go przechwycić) linii `fault` nie będzie — wtedy
odpowiedzią jest sama ostatnia linia `at`. Obsługa sygnałów działa do chwili, gdy Wine założy własne (w `__wine_main`).

Tytuł: linie `pw_children_ps5.c` (`PW_CHILDREN …`, `PW_CHILD <pid>: …`, spis `PW_WINE64 children census …`) idą przez
`pw_diagnostics_log` jak linie `wine64_main.c`, więc są w `session-N.log` bez `dev.conf` (i w ps5log jak dotąd).

Przełącznik: `PW_CHILDREN=1` (domyślnie wyłączony); bez niego nic się nie zmienia. Bez nowej możliwości (29 jak `.24`); aplikacja
1.2.2 działa z `.25` jak z `.24`.

## 3. Testy

- Testy hosta forka (w budowie tytułu, clang-18): nowy `test_pw_children_fault` (segment i przesunięcie, `module=none`, najdłuższa
  linia, za mały bufor) i rozszerzony `test_pw_wine_start` (kroki `progress` z wartościami, przerwanie przy błędzie) — oba dołożone
  do pętli testów w `docker/runtime/build-title.sh`; reszta pętli bez zmian, wszystko OK.
- `python3 scripts/fork.py check --wine`: 94 łatki, każda się nakłada (także po `upstream-patches/`).
- `tests/test_runtime25.py` (14 testów): zamek (wersja, przypięcia `.24` do wycofania, nowe `child_loader_sha256`, łatka 0095 bez
  możliwości, kolejność serii, Wine bez zmian), treść łatki (autor, pliki, punkty 1–11 bez `%s`, obsługa sygnałów tylko z
  `write(2)`, `progress`, logi do sesji), skrypt budowy tytułu, dokumentacja, pakiet.
- Wyniki: wszystkie `tests/test_runtime*.py` — 525 OK (8 pominiętych); `tests.test_runtime_bump`, `tests.test_fork_tool`,
  `tests.test_runtime_deploy` — 59 OK; pełny `make test` nieuruchomiony.

## 4. Pakiet

| Plik | SHA-256 | Uwagi |
| --- | --- | --- |
| `ps5steam-runtime-0.2.0-ps5steam.25.zip` | `6dff9a2288a920b2c1768ad57d9e5a43a294bd519fd7fdd45a39840f1790fe0c` | 373 684 754 B, 2468 plików (+ źródło łatki 0095); dwa przebiegi identyczne |
| manifest `ps5steam-runtime.json` | `dd2ba5a34054a432df24b2d9701af8ec8ed71f9ec3aee5d33035d0a902dea9b6` | 491 160 B, 29 możliwości (jak `.24`) |
| `package.json` | `7d6378af5ee1e8870227652dc0ac01fedc3044f96627bd9c1120863858281c26` | 21 004 B |
| `eboot.bin` tytułu | `28b4ba290c57a6fbc6969d5965710fdeb3d11a86a21e3e563a0a2cd1868baeae` | 308 495 B, fork 0001–0095, build id `c4adb07eed69719b01bb58ae2fd3b114239eed07`; dwie budowy identyczne |
| `pw_child.elf` | `3d8b3db81846d32930453f895378171d591cc1a7698248393bf36a855062d674` | 146 592 B (`.24`: 113 472 B, `63e3f2eda8850a403e0693cf030d64023353ff0f6d0af52313dac9b8e1d47d6b`); dwie budowy identyczne; przypięte jako `fork.child_loader_sha256` |
| szablon `ps5steam-template-0.2.0-ps5steam.25.zip` | `7327c153cd63c7648b8ef45834be1df3cdc1d5b6153f5a0f3125740ca5f366e9` | 136 971 101 B, 1932 pliki, jak `.24` poza wersją; dwa przebiegi identyczne |
| `template.json` | `0eb0d7dd018f67c9d56985082e8bc2ca97c52490babbc76aac3bbc6543625070` | 335 128 B |
| kopia zamka `UPSTREAM-0.2.0-ps5steam.25.json` (= `UPSTREAM.json`) | `e84272a090290195f992a077fcfc73830b93a9a87760edf962914246ba310d42` | 269 686 B, w `.toolchain/runtime/package/0.2.0-ps5steam.25/` |

`wine-ps5` nie był budowany (Wine bez zmian: seria 272 łatki `75af2dae516ed71491bf2fe3d8006966d7bb25a68b6fb3d02155665b9af7cd80`,
`ntdll.prx` `42d5b2ddf30801affbae15ee5ab16f11269baeecf125d36099e54d9d0513ced8` jak w `.24`). `runtime_build.py verify` OK. Folder do
ręcznego wgrania: `dist/console-upload-runtime25` (zmiana nazwy katalogu szablonu `.24` → `.25` + 5 plików: `eboot.bin`, źródło
łatki 0095, `pw_child.elf`, manifest, `template.json`; `upload.json`
`f0bd12506e4d7427e49441fbd773e44e8b36f766cc5c67e78a327f94a7964d30`).

## 5. Próba na konsoli

1. Antstream Arcade z „Procesy pomocnicze” włączonym (`PW_CHILDREN=1`), elfldr na 9021 (bez `dev.conf`): w `session-N.log` są teraz
   linie `PW_CHILDREN …` i `PW_CHILD <pid>: pw_child <skrót>: at <n>: …`. Ostatnia linia `at …` (i ewentualna `fault …`) wskazuje
   krok, na którym dziecko ginie; przy `ntdll_segment=<i> offset=0x…` przesunięcie da się odczytać w `ntdll.shared.elf` (jak przy
   `0x26027` w `.24`).
2. Dowolna gra bez „Procesy pomocnicze”: start i gra jak w `.24`.

Wycofanie do `.24` przez zamek (aplikacja 1.2.2 działa z `.24` — te same bity możliwości):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5steam.24/UPSTREAM-0.2.0-ps5steam.24.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.24/UPSTREAM-0.2.0-ps5steam.24.json
```
