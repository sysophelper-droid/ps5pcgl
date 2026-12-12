# Runtime `0.2.0-ps5steam.29` — pamięć bezpośrednia procesów pomocniczych (C39)

[English version](en/RUNTIME_29.md)

Stan: 2026-11-17 (**zbudowane, niewgrane**). Wcześniej: `0.2.0-ps5steam.28` ([RUNTIME_28.md](RUNTIME_28.md)). Zmieniają się
**`pw_child.elf`** (ładowacz programów uruchamianych przez grę), **`eboot.bin`** tytułu (rezerwa pamięci bezpośredniej przy
`PW_CHILDREN=1`) i z modułów Wine tylko **`ntdll.prx`** z **`ntdll.prx.elf`** (łatka Wine 1230; seria 273 łatki). Pozostałe
moduły Wine, RADV, DXVK, VKD3D-Proton i szablon prefiksu (poza wersją w `template.json`) są bajt w bajt jak w `.28`. **Żaden
nowy plik** nie trafia do pakietu (poza źródłem łatki 0099).

| Łatka | Co |
| --- | --- |
| fork **0099** | dziecko bierze pamięć bezpośrednią przez `sceKernelAllocateDirectMemoryForApp` (pula aplikacji) w granicach limitu od tytułu; tytuł przy `PW_CHILDREN=1` trzyma rezerwę (`PW_CHILDREN_DMEM_MIB`, domyślnie 1536 MiB) w plastrach i oddaje plaster przed każdym startem; linie `memory budget` dziecka i `children direct reserve` tytułu |
| Wine **1230** (w forku 0099) | w procesie pomocniczym `map_free_area` kończy szukanie od razu po odmowie pamięci i po 1024 odmowach adresu; tytuł szuka jak dotąd |

## 1. Dlaczego

Próba na konsoli 2026-11-17 (runtime `.28`, Antstream Arcade z „Procesy pomocnicze” = `PW_CHILDREN=1`; proces pomocniczy CEF
to program 32-bitowy, WoW64). Dziecko 1324: ntdll w przestrzeni użytkownika (115 importów libkernel przez kandydata 0x1), Wine
startuje i łączy się z serwerem, `wow64native.prx`, `win32u.prx`, `wowprospero.prx` w przestrzeni użytkownika ze statusem 0 i 0
nierozwiązanych. Potem:

```
wine-ps5: direct memory 12288 MiB, largest free block 0 MiB (status 0x8002000c)
wine-ps5: direct memory allocate refused: address 0, 52428800 bytes, protection 0, status 0x80020023, largest free block 0 MiB (refusal 1)
err:virtual:try_map_free_area mmap() error Cannot allocate memory, range 100000000-103200000, unix_prot 0x3.
err:virtual:anon_mmap_tryfixed reservation refused for 1000240000-1003440000, which no mapping holds (query 0)
```

i około 3800 kolejnych `reservation refused` co 0x10000 — proces żyje (`census running=2 processes=2`) i nic nie robi. Dzieci
1325–1327 kończą się od razu: tablica sterty (1,5 MiB) odmówiona (`heap stays in flexible memory`), potem
`map_fixed_area out of memory for 7ffe0000-7ffe1000` i `virtual_alloc_first_teb wine: failed to map the shared user data:
c0000017`.

Tytuł w tym samym czasie: `PW_WINE64 guard sample … direct_free_mib=11290` — **tytuł nie zabrał puli**. Przyczyna:
`sceKernelAllocateMainDirectMemory` w payloadzie uruchomionym przez elfldr bierze z partycji systemowej, która ma tam prawie zerowy
budżet (status `0x80020023`, EAGAIN). Pierwsze dziecko dostało z niej odrobinę (tablicę sterty, stronę próbną), kolejne nic — dlatego
strona danych współdzielonych użytkownika pod `0x7ffe0000` w dzieciach 1325–1327 to **ta sama przyczyna** (zatwierdzenie 16 KiB
pamięci bezpośredniej odmówione), nie osobny błąd. PS5_MihawkOS zmierzył to samo i bierze pamięć payloadu przez
`sceKernelAllocateDirectMemoryForApp` z puli działającej aplikacji (`ee6f530` `native/proton_payload_child.c`,
`payload_allocate_direct`; „MainDirectMemory selects the system partition in a budget-0 payload”). Przeniesiony jest pomysł, nie kod.

Pętla bez końca to osobna sprawa Wine: po odmowie pamięci (ENOMEM) `try_map_free_area` zwraca NULL, ale `map_free_area` idzie do
następnej luki między widokami — w obszar 512 GiB, który ntdll sam zarezerwował pod `0x1000000000`, gdzie każda próba rezerwacji
jest odmówiona („which no mapping holds” to własna rezerwacja Wine), i krokuje co 64 KiB przez 512 GiB.

## 2. Zachowanie

- **Reguły** (`wine/ps5/children/pw_children_dmem.h`, czyste, test hosta `test_pw_children_dmem`): `PW_CHILDREN_DMEM_MIB` — rezerwa
  w MiB (tylko cyfry; brak lub coś innego = 1536; `0` = tytuł nie trzyma rezerwy; inne wartości przycięte do 256–4096); plaster =
  rezerwa / `PW_CHILDREN_MAX` (domyślnie 4 → 384 MiB) w całych stronach 2 MiB, co najmniej 64 MiB; tytuł trzyma tyle plastrów, ile
  programów jeszcze może ruszyć; księgi dziecka (limit, rezerwacja przed wywołaniem jądra, rozliczenie po nim, zwolnienie nigdy
  poniżej zera).
- **Tytuł** (`native/pw_children_ps5.c`, **tylko przy `PW_CHILDREN=1`**: kod działa w `pw_children_ps5_start`): na starcie bierze
  plastry `sceKernelAllocateDirectMemory` i nigdy ich nie mapuje; tuż przed każdym startem programu (`pw_children_ps5_spawn` —
  teraz funkcja startu dla ntdll i dla pomocnika z profilu, C39 P4) oddaje jeden plaster do puli; plastry programów, które się
  skończyły, bierze z powrotem przy następnym starcie i przy spisie (`census`), a po nieudanym starcie od razu.
  `native/pw_children_run.c` wysyła plaster jako wartość ramki przekazania (`HANDOVER`) — to limit dziecka w MiB.
- **Dziecko** (`native/child/pw_child_dmem_ps5.c`, tylko w `pw_child.elf`): moduły mapowane przez ładowacz przestrzeni
  użytkownika dostają stąd zamiast z jądra cztery funkcje libkernel (po NID; `pw_prx_elf_ps5_set_override`, pytane po własnych
  podmianach ładowacza):

  | Funkcja (NID) | W dziecku |
  | --- | --- |
  | `sceKernelAllocateMainDirectMemory` (`B+vc2AO2Zrc`) | `sceKernelAllocateDirectMemoryForApp` po całej puli w granicach limitu; zwykłe wywołanie (partycja systemowa) tylko, gdy ForApp odmówi |
  | `sceKernelAvailableDirectMemorySize` (`C0f7TJcbfac`) | reszta limitu jako jeden blok (sterta ntdll i jej linie widzą budżet dziecka, nie pustą partycję) |
  | `sceKernelReleaseDirectMemory` (`MBuItvba6z8`) | jądro, potem księgi |
  | `sceKernelMapDirectMemory` (`L-Q3LEjIbgA`) | jądro; mapowanie z bitami GPU odmówione (MihawkOS: payload nigdy tak nie mapuje — zwolnienie przypiętej pamięci GPU zawiesza konsolę) |

  `pw_child.c` czyta limit z ramki przekazania (0 od starszego tytułu = domyślne 384 MiB), ustawia `WINE_PS5_HEAP_HEADROOM_MB=0`,
  chyba że środowisko gry ma tę zmienną (limit ogranicza stertę, a payload nie ma pamięci elastycznej na przelew), i wypisuje linie
  budżetu. Przy `PW_CHILD_KERNEL_LOADER=1` (ładowacz jądra) podmiany nie działają — jak w `.28`.
- **Wine 1230** (`dlls/ntdll/unix/virtual.c`, reguła `pw_children_free_area_stop` w `pw_children_rules.h`): w procesie
  pomocniczym (`WINE_PS5_SERVER_FD` ustawione) `map_free_area` kończy szukanie od razu, gdy odmówiono pamięci (inny adres nie ma
  więcej pamięci), i po 1024 odmówionych adresach w jednym szukaniu; `map_view` zwraca `STATUS_NO_MEMORY`, program widzi nieudaną
  alokację, a proces kończy się z błędem zamiast wisieć. Tytuł i proces bez roli: reguła zwraca 0 — szukanie jak dotąd.

**Gwarancja dla zwykłych gier (bez „Procesy pomocnicze”):** `pw_children_ps5_start` nie rusza, więc tytuł nie bierze rezerwy, nie
podmienia funkcji startu i nie wysyła ramek; zmiana w `pw_children_run.c` dotyczy tylko ramki do dziecka; Wine 1230 dla tytułu
zwraca „szukaj dalej” (test hosta dla ról `OFF` i `TITLE` przy każdej liczbie odmów i z odmową pamięci) i cały nowy kod Wine stoi
pod `#ifdef __PROSPERO__`. Gra z „Procesy pomocnicze” ma w puli 1536 MiB mniej (domyślnie), dopóki programy nie ruszą.

| Linia | Znaczenie |
| --- | --- |
| `PW_WINE64 children direct reserve <r> MiB: <k> slices of <s> MiB, held <h>, per program <s> MiB, status 0x<x>` | tytuł: rezerwa na starcie (`status` = ostatnia odmowa jądra, 0 = żadnej) |
| `PW_WINE64 children direct reserve gave <s> MiB to a start (started\|failed): held <h> of <k>, given <g>, taken back <t>` | plaster oddany przed startem |
| `PW_WINE64 children direct reserve <why>: held <h> of <k> slices of <s> MiB, running <n>, status 0x<x>` | plastry wzięte z powrotem (`before a start`, `after a failed start`, powód spisu) albo branie odmówione |
| `memory budget: flexible <x> MiB free, direct reserve <y> MiB, used <z> MiB, refusals <n> (<kiedy>)` | dziecko: `start`, `first refusal`, `failed`, `end` (pamięć elastyczna −1 = nieczytelna) |
| `memory budget: peak <p> MiB, <a> allocations, <r> releases, <c> over the cap, <g> GPU mappings refused (<kiedy>)` | dziecko: druga linia |
| `heap headroom 0 MiB` / `from the environment` | dziecko: zapas sterty ntdll |
| `err:virtual:map_free_area helper process: the search for <rozmiar> bytes ends after <n> refused addresses[, memory refused]` | Wine 1230: koniec szukania w procesie pomocniczym |

Bez nowej możliwości (29 jak `.28`); aplikacja 1.2.3 działa z `.29` jak z `.28`.

## 3. Testy

- Testy hosta forka (clang-18 w obrazie `ps5steam-runtime-wineps5:2` oraz gcc z ASan/UBSan): nowy `test_pw_children_dmem`
  (rezerwa ze zmiennej, plastry, cel, limit z ramki, rezerwacja/rozliczenie/zwolnienie), `test_pw_children_rules` z
  `test_free_area` (tytuł i proces bez roli nigdy nie przerywają; pomocnik przerywa po odmowie pamięci i po 1024 odmowach),
  `test_pw_children_run` (ramka przekazania niesie 384), `test_pw_children_budget`, `test_pw_prx_elf` — OK. `test_pw_children_dmem`
  dopisany do testów hosta budowy tytułu i Wine (`docker/runtime/build-title.sh`, `build-wine-ps5.sh`); budowa Wine sprawdza napis
  1230 w `ntdll.prx`.
- `virtual.o` z łatką 1230 skompilowany kompilatorem PS5 w kopii woluminu Wine bez ostrzeżeń; `fork.py check --wine`: 98 łatek,
  każda się nakłada (także po `upstream-patches/`).
- `tests/test_runtime29.py` (14 testów): zamek (wersja, przypięcia `.28` do wycofania, własne, seria Wine 273 z `.28` w
  `previous`, stare przypięcia `ntdll.prx`/`ntdll.prx.elf`), treść łatki (pliki, reguły, NID-y liczone w Pythonie, podmiany dziecka,
  rezerwa tytułu, Wine 1230 z kodem tylko pod `__PROSPERO__`, opis), testy hosta forka z ASan/UBSan clangiem na Macu,
  dokumentacja, pakiet (kopia zamka, `pw_child.elf`, `ntdll.prx` z napisem 1230).
- Wyniki: wszystkie `tests/test_runtime*.py` — 581 OK (7 pominiętych; starsze `test_runtime24`–`27` i `test_runtime_build` przeniesione na wzór „bieżące albo poprzednie” dla serii Wine); `tests.test_runtime_bump`, `tests.test_fork_tool`,
  `tests.test_runtime_deploy` — 59 OK; pełny `make test` nieuruchomiony.

## 4. Pakiet

Budowy: jeden przebieg (bez porównania powtarzalności) — `wine-ps5`, `title`, `template-overlay` i `package` po razie.

| Plik | SHA-256 | Uwagi |
| --- | --- | --- |
| `ps5steam-runtime-0.2.0-ps5steam.29.zip` | `9e93e8749906c388f4a1f3e3100025c275d7019245f0b1c99dcc3b71c390c509` | 374 166 489 B, 2473 pliki (+ źródło łatki 0099) |
| manifest `ps5steam-runtime.json` | `e636e2bad46f5162799242a9a6e05f1d9febe9a6b91a5fc6e877c5ca2d8b62b6` | 492 921 B, 29 możliwości (jak `.28`) |
| `package.json` | `9ce4262977e024988f8d8f23fefbd01a6cfedb79cdf191b41451941237c61dec` | 21 123 B |
| `eboot.bin` tytułu | `468c7da1ca5dee8b465ef67ac318278fdb0f93cd67715a7ff11cab8dfaefd685` | 310 991 B, fork 0001–0099, build id `71c5ce94888d09616b077281347f6647d811e00d` |
| `pw_child.elf` | `66f0456bf1a232bd8c6ec6178713fd375cb97d1269447988edac9f71fef805c9` | 187 728 B (`.28`: 186 584 B, `d462c342…`); przypięte jako `fork.child_loader_sha256` |
| `ntdll.prx` | `4403f05c44b8a8ddcdeeea3e28d391e3bc9fe8b3ef8d7d238f0f5a2994896e5a` | 873 602 B (`.28`: 873 042 B, `42d5b2dd…`); Wine 273 łatki, seria `2321a1741c0252f86ec0bc4f6ca0363b573c7c390271d20a8dc3a98553697121` |
| `ntdll.prx.elf` | `730f61ff6eaec1bf02986f3234e16b465f0bd2f1eac8d707908ed44b6eaaef93` | 1 002 588 B (`.28`: 1 002 572 B, `ac0257b7…`); pozostałe 156 modułów Wine = `.28` |
| szablon `ps5steam-template-0.2.0-ps5steam.29.zip` | `b70086ba39d2ba1a970ccb984eacc4daa4d6d01000d4d4b5a5f0c42e34c7d2a3` | 1932 pliki, jak `.28` poza wersją |
| `template.json` | `b278459d3f57ad45cf9298304fcad08d68749e7c052777f03e3f7faa7db27ca4` | |
| kopia zamka `UPSTREAM-0.2.0-ps5steam.29.json` (= `UPSTREAM.json`) | `1722bd812d3f273bafbdafd71d4df24acf4121491d85919512803c3ced91d601` | 278 523 B, w `.toolchain/runtime/package/0.2.0-ps5steam.29/` |

`runtime_build.py verify` OK. Folder do ręcznego wgrania: `dist/console-upload-runtime29` (zmiana nazwy katalogu szablonu `.28` → `.29` + 7 plików: `eboot.bin`, `pw_child.elf`, `ntdll.prx`, `ntdll.prx.elf`, manifest, źródło łatki 0099, `template.json`; `upload.json` `9d8be05db139bfc21f8161189e973ea20bff5c2748c771574c7ae141a85ebcae`).

## 5. Próba na konsoli i wycofanie

1. Antstream Arcade z „Procesy pomocnicze” (`PW_CHILDREN=1`): w `session-N.log` linia tytułu `children direct reserve 1536 MiB: 4
   slices of 384 MiB, held 4` (status 0), przy każdym starcie `gave 384 MiB to a start`. W dziecku `memory budget: … direct reserve
   384 MiB, used 0 MiB, refusals 0 (start)` i `heap headroom 0 MiB`; dalej `wine-ps5: heap in direct memory`, **bez**
   `direct memory allocate refused … 0x80020023` i bez serii `reservation refused`. Kolejne dzieci (1325+) bez
   `out of memory for 7ffe0000`.
2. Do odczytu, gdy coś zawiedzie: `memory budget … (first refusal)` (ile `used` przy odmowie; `over the cap` > 0 = limit za mały →
   spróbować `PW_CHILDREN_DMEM_MIB=3072` w środowisku profilu), `GPU mappings refused` > 0, `direct reserve … status 0x…` w tytule
   (jądro odmówiło rezerwy), `helper process: the search … ends` (proces skończył się z braku pamięci zamiast wisieć).
3. Dowolna gra bez „Procesy pomocnicze”: start i gra jak w `.28` (brak linii `children direct reserve`).

**Co zostaje (poza zakresem `.29`):** pamięć wykonywalna dla kodu PE w procesie z elfldr (MihawkOS daje ntdll własne
`mmap`/`mprotect` przez JIT); między oddaniem plastra a alokacją dziecka gra może zająć tę pamięć (okno krótkie, nie zamknięte);
pamięć elastyczna payloadu (stosy wątków, sterta libc ładowacza) dalej poza rezerwą; program ze stałą bazą `0x400000` w dziecku.

Wycofanie do `.28` przez zamek (aplikacja 1.2.3 działa z `.28` — te same bity możliwości):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5steam.28/UPSTREAM-0.2.0-ps5steam.28.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.28/UPSTREAM-0.2.0-ps5steam.28.json
```
