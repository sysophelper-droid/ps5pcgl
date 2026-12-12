# Runtime `0.2.0-ps5steam.31` — koniec procesów pomocniczych przed tytułem, sonda sekcji, spis v2, argumenty bez tekstu (C39)

[English version](en/RUNTIME_31.md)

Stan: 2026-11-18 (**zbudowane, niewgrane**). Wcześniej: `0.2.0-ps5steam.30` ([RUNTIME_30.md](RUNTIME_30.md)). Zmieniają się
**`eboot.bin`** tytułu (koniec procesów pomocniczych przed wyjściem, sonda sekcji, spis v2 i linie `idle`, maskowanie wartości
tajnych argumentów, argumenty gry tylko jako liczby), **`pw_child.elf`** (odpowiedź na sondę, czwarta linia `memory budget`)
i z modułów Wine **`ntdll.prx`** z **`ntdll.prx.elf`** oraz **`wineserver.prx`** (łatka Wine 1232; seria 275 łatek).
Pozostałe moduły Wine, RADV, DXVK, VKD3D-Proton i szablon prefiksu (poza wersją w `template.json`) są bajt w bajt jak w `.30`.
**Żaden nowy plik** nie trafia do pakietu (poza źródłem łatki 0101).

| Łatka | Co |
| --- | --- |
| fork **0101** | wszystkie gry: linia argumentów tylko z liczbami (`words=`, `dashed=`), wartości tajnych argumentów (`-AUTH_PASSWORD=` itd.) w każdej przekazywanej linii Wine i dziecka jako `***`; z `PW_CHILDREN=1`: każdy pid startu pamiętany do śmierci, przy każdym wyjściu tytułu STOP, SIGKILL i czekanie (najwyżej 2 s + 3 s) — także na dzieci, których wyjście już się skończyło; sonda `shm_open(SHM_ANON)` przy przekazaniu (ramki `PROBE`/`PROBED`); spis serwera v2 z liniami `census2` i `idle`; czwarta linia `memory budget` w dziecku |
| Wine **1232** (w forku 0101) | serwer: spis v2 (deskryptory i widoki sekcji, nieudane wysłania deskryptorów, duplikaty uchwytów, uchwyty odziedziczone, tabela procesów z ostatnim żądaniem), linie `inherited` i `not sent`; ntdll w procesie pomocniczym: liczniki sekcji, map i brakujących deskryptorów, linia `no descriptor came`, z czego wynikła gotowość natywnego WoW64; tytuł bez zmian |

## 1. Dlaczego

Próby na konsoli 2026-11-17/18 (runtime `.30`, Antstream Arcade z „Procesy pomocnicze” = `PW_CHILDREN=1`):

- **Dzieci przeżywały tytuł.** Dzieci kończyły się `PW_CHILDREN ended … how=output-closed … alive=1` — wyjście zamknięte, proces
  dalej działa — a zatrzymanie liczyło tylko programy z otwartym wyjściem i kanałem (`PW_CHILDREN stop running=1`, potem
  `PW_CHILDREN stopped killed=0 left=1`). Po sesjach zakończonych `session_end reason=close-timeout` konsola raz zawiesiła się
  przy następnym starcie launchera. PS5_MihawkOS opisuje panikę jądra (wyciek FMEM), gdy tytuł kończy się, a jego procesy
  pomocnicze dalej mapują jego sekcje `SHM_ANON` (`docs/history/2026-10-07/docs/WINDOWS_PROCESSES.md`). Sekcje anonimowe to
  obiekty `shm_open(SHM_ANON)` serwera (`server/mapping.c`), które proces pomocniczy dostaje przez `SCM_RIGHTS` na swoim
  gnieździe — są więc obiektami tytułu.
- **Proces renderujący stanął.** Pomocnik renderujący nie utworzył ani jednej sekcji i ok. 3,5 s po starcie przestał wysyłać
  żądania do serwera; spis `.30` liczył tylko żywe sekcje utworzone przez pomocników (`sections=`), a `shm=-1` znaczyło, że
  sysctl tytułu się nie udał (nie „niedostępne”). WoW64 natywny w pomocniku odmawia (`wow64native.dll did not start (c00000bb);
  using wowprospero.dll`) bez podania dlaczego.
- **Argumenty w logu.** Tytuł logował całą linię argumentów gry (`PW_WINE64 arguments words=N line=…`), dla gry Epic to
  jednorazowy kod wymiany (`-AUTH_PASSWORD`), `-epicusername` i `-epicuserid`. Aplikacja usuwa takie linie z logów po sesji
  (`src/game_launch.c`), ale log idzie też na żywo do hosta logów.

## 2. Zachowanie

- **Argumenty gry** (`native/wine64_main.c`, wszystkie gry): `PW_WINE64 arguments words=<n> dashed=<n>` (liczba słów i słów
  zaczynających się od `-`) i `PW_WINE64 arguments refused: bytes=<n>` — nigdy tekst. Każda linia wyjścia Wine logowana przez
  tytuł (`WINE …`) i każda linia wyjścia dziecka (`PW_CHILD <pid>: …`) przechodzi przez `native/pw_log_redact.h` (czyste, test
  hosta `test_pw_log_redact`): wartość argumentu `-NAME=VALUE`, `--NAME=VALUE` albo `/NAME=VALUE` (także `:`; NAME — nazwa, VALUE — wartość), którego
  nazwa zawiera `password`, `token`, `secret`, `auth_login`, `epicusername`, `epicuserid`, `epicovt`, kod wymiany/autoryzacji,
  `ticket`, `credential` albo klucz API, zamienia się na `***` (w cudzysłowie: cała). Nazwa zostaje. Wine z kanałem `+process`
  wypisuje linie `trace:process:CreateProcessInternalW … cmdline …` — też przechodzą przez maskowanie (kanał domyślnie
  wyłączony). Inne linie tytułu i dziecka (`PW_CHILDREN …`, `PW_HELPER …`, `wine-ps5: program %08x …`) nie mają tekstu
  argumentów ani środowiska — sprawdzone w kodzie.
- **Koniec dzieci przed tytułem** (`native/pw_children_run.c`, tylko `PW_CHILDREN=1`): każdy pid, który start dostał (po `HELLO`),
  jest pamiętany, aż nadzorca (co sekundę) zobaczy, że go nie ma — pid uznany za martwy nigdy nie dostaje sygnału (numer może
  dostać inny proces). `pw_children_run_stop` przy każdym wyjściu tytułu (wyjście Wine `wine-exit`, `close-timeout`, powrót do
  aplikacji, ekran główny, restart, koniec `main` — `done`): odmawia nowych startów (`PW_CHILDREN start refused … reason=title-ending`),
  wysyła STOP do każdego programu z otwartym kanałem sterowania, po `stop_ms` (2 s) SIGKILL do każdego pidu przebiegu, który
  dalej działa — także do tych, których wyjście i kanał już się skończyły — i czeka do 3 s, aż znikną, potem jedna linia
  `PW_CHILDREN stop before exit: killed=<n> waited_ms=<n> left=<n> reason=<r>`. Drugie zatrzymanie bez niczego do zrobienia milczy.
  Czy pid żyje (`native/pw_children_ps5.c`): `kern.proc.pid` (zombie — czeka na elfldr, nic nie mapuje — to „nie żyje”; `kill(pid, 0)`
  odpowiada dla zombie 0), gdy rekord ma rozmiar i pid tego SDK, inaczej `kill(pid, 0)`. Ścieżka awarii: obsługa wczesnego błędu
  tytułu (przed procedurami Wine) wysyła SIGKILL bez czekania (`pw_children_run_kill_now`, tylko `kill()`); awaria gry po
  starcie Wine kończy się przez `exit()` → `leave_game` → zatrzymanie jak wyżej.
- **Sonda sekcji** (`wine/ps5/children/pw_children_wire.h`: `PROBE` 13, `PROBED` 14): po `HELD` tytuł tworzy obiekt 64 KiB
  `shm_open(SHM_ANON)` + `ftruncate` (jak serwer sekcję), pisze wzorzec w pierwszą połowę, wysyła go jako prawo ramki i trzyma
  swój widok i deskryptor do odpowiedzi (deskryptor w drodze nie zostaje bez właściciela). Ładowacz (`native/child/pw_child.c`,
  w pętli ramek po `READY`) mapuje go `MAP_SHARED` RW, sprawdza wzorzec, pisze drugą połowę, odmapowuje, zamyka i odpowiada
  (`errno` mapy, wynik odczytu i zapisu); tytuł sprawdza drugą połowę przez swój widok. Jedna linia na program:
  `PW_CHILDREN shm probe pid=<p> map=<0|errno> read=<ok|bad|not-tried> write=<ok|bad|not-tried>`, bez odpowiedzi
  `… map=- read=not-tried write=not-tried (no answer: control-closed|start-failed)`. Nigdy nie kończy startu.
- **Spis v2** (Wine 1232, `wine/ps5/children/pw_children_budget.h`): tytuł ustawia `version=2` przed wywołaniem; serwer wypełnia
  pola v2 tylko wtedy (starszy tytuł zeruje strukturę i dostaje wersję 1 w swojej mniejszej strukturze). Po każdej linii
  `children census`: `PW_WINE64 children census2 why=<w> section_fds=<n> section_views=<n> fd_send_failed=<n> dup_handles=<n>
  inherited=<n> listed=<n>`; co ok. 2 s, gdy programy działają, i przy każdym spisie: `PW_CHILDREN idle pid=<p> threads=<t>
  last_request_s=<s> requests=<n>` — raz na program żywy w serwerze, z wątkami, bez żądania od ponad 5 s.
- **Liczniki pomocnika** (Wine 1232 w ntdll, `wine/ps5/pw_wine_dmem_ps5.c` `__wine_ps5_helper_note`, reguły
  `PW_CHILDREN_HELPER_*` w `pw_children_rules.h`): anonimowe `NtCreateSection` i odmowy, sekcje zmapowane przez
  `map_file_into_view` i odmowy `mmap` (pierwszy errno), deskryptory, które po `get_handle_fd` nie przyszły
  (`err:server:server_get_unix_fd helper process: no descriptor came for handle <h> type <t>`, pierwsze 8).
  `__wine_ps5_fallback_stats` podaje 10 liczb (było 4); ładowacz pisze czwartą linię budżetu.
- **WoW64 natywny w pomocniku** (Wine 1232, `signal_x86_64.c`, tylko diagnostyka): z czego wynikła gotowość
  (`wine-ps5: helper process: native WoW64 caps <c>: libkernel syscall <0|1>, sysarch <0|1>, cs …, ds …, xstate features …,
  signal xstate size …`) i co odczytał `wow64native` (`… wow64native asked for native caps (version 1): <c>, it needs 0x7`).
  Brak drugiej linii przy odmowie = `wow64native` nie znalazł eksportu ntdll.

**Gwarancja dla zwykłych gier (bez „Procesy pomocnicze”):** poza linią argumentów i maskowaniem wartości tajnych argumentów nic
się nie zmienia. Cały nowy kod tytułu dla dzieci działa w `pw_children_run`/`pw_children_ps5`, których
`pw_children_ps5_start` bez `PW_CHILDREN=1` nie uruchamia (`pw_children_ps5_stop`, `_idle`, `_kill_now` wracają od razu, gdy
nic nie wystartowało). W Wine 1232: reguły serwera pytają, czy proces ma inny natywny pid (tylko programy startowane przez
łatkę 1160), reguły ntdll — czy ten proces jest pomocnikiem (`pw_children_helper_counts`: tytuł i proces bez roli nic nie
liczą; test hosta dla wszystkich ról); żądanie tytułu kosztuje jedno sprawdzenie pola `ps5_remote`. Poza konsolą: wszystko pod
`__PROSPERO__`; `unifdef -U__PROSPERO__` dziesięciu plików Wine przed i po łatce 1232 daje identyczne `thread.c`, `thread.h`,
`mapping.c`, `request.c`, `sync.c`, `signal_x86_64.c`, `unix_private.h`, a w `handle.c`, `virtual.c`, `server.c` różnią się tylko
pusta linia i nawiasy klamrowe wokół tej samej instrukcji (sprawdzone 2026-11-18).

| Linia | Znaczenie |
| --- | --- |
| `PW_WINE64 arguments words=<n> dashed=<n>` | tytuł, każda gra: liczba argumentów (było: cała linia) |
| `PW_CHILDREN stop running=<n> alive=<n> reason=<r>` | tytuł: początek zatrzymania (działające programy, żywe pidy) |
| `PW_CHILDREN stop before exit: killed=<n> waited_ms=<n> left=<n> reason=<r>` | tytuł: koniec zatrzymania przed wyjściem (`left=0` — żaden pomocnik nie przeżył) |
| `PW_CHILDREN start refused program=<hash> class=<c> reason=title-ending` | tytuł: start po zatrzymaniu |
| `PW_CHILDREN shm probe pid=<p> map=<0\|errno> read=<ok\|bad\|not-tried> write=<ok\|bad\|not-tried>` | tytuł: sonda sekcji |
| `PW_WINE64 children census2 why=<w> section_fds=<n> section_views=<n> fd_send_failed=<n> dup_handles=<n> inherited=<n> listed=<n>` | tytuł: spis v2 |
| `PW_CHILDREN idle pid=<p> threads=<t> last_request_s=<s> requests=<n>` | tytuł: pomocnik bez żądań od ponad 5 s |
| `shm probe: map <e>, read <ok\|bad\|not-tried>, wrote <ok\|not-tried>` | dziecko: jego strona sondy |
| `memory budget: sections <n> asked, <n> refused; views <n> mapped, <n> refused (first errno <e>); descriptors <n> not received (<kiedy>)` | dziecko: czwarta linia budżetu (−1 = ntdll bez liczników) |
| `wine-ps5: program pid <p> inherited <m> handles` | serwer (Wine 1232): uchwyty pomocnika przy pierwszym wątku |
| `wine-ps5: a descriptor for program pid <p> not sent: sendmsg <r>, errno <e> (<k> failed)` | serwer (Wine 1232): pierwsze 8 |
| `err:server:server_get_unix_fd helper process: no descriptor came for handle <h> type <t>` | ntdll pomocnika (Wine 1232): pierwsze 8 |
| `wine-ps5: helper process: native WoW64 caps <c>: …` / `… wow64native asked for native caps …` | ntdll pomocnika (Wine 1232) |

Bez nowej możliwości (29 jak `.30`); aplikacja 1.2.6 działa z `.31` jak z `.30`.

## 3. Testy

- Testy hosta forka (clang na Macu z ASan/UBSan, clang-18 w obrazie `ps5steam-runtime-wineps5:2`, `test_pw_children_run` i
  `test_pw_log_redact` także gcc z ASan/UBSan w obrazie): nowy `test_pw_log_redact` (argumenty Epic, ślad `+process`, wartości w
  cudzysłowie, krótki bufor, każdy bajt na każdej pozycji), `test_pw_children_run` (sonda w obie strony, maskowanie w wyjściu
  dziecka, nowy `test_output_gone`: program z zamkniętym wyjściem, który dalej działa, zabity przy zatrzymaniu, `left=0`, brak
  startu po zatrzymaniu, drugie zatrzymanie milczy), `test_pw_children_wire` (`test_probe`: ramki i wzorzec),
  `test_pw_children_budget` (`test_census_v2`: układ v1 bez zmian, wersja na żądanie, czas bezczynności, tabela serwera),
  `test_pw_children_rules` (`test_helper_counters`: liczy tylko pomocnik) — OK; w budowie Wine także `test_pw_wine_dmem` i
  testy drzewa Wine — OK. `test_pw_log_redact` dopisany do testów hosta budowy tytułu; budowa Wine sprawdza napisy 1232 w
  `wineserver.prx` i `ntdll.prx`.
- Wszystkie obiekty `dlls/ntdll/unix/*.o` i `server/*.o` z łatką 1232 skompilowane kompilatorem PS5 w kopii woluminu Wine bez
  nowych ostrzeżeń (pierwsza pełna budowa `wine-ps5` zatrzymała się na `uint64_t` w `unix_private.h` — deklaracja poprawiona na
  `unsigned int`, druga budowa przeszła; to nie było porównanie powtarzalności); `pw_wine_dmem_ps5.c` w kontekście Wine z `-Werror`;
  `wine64_main.c`, `pw_children_ps5.c`, `pw_children_run.c`, `pw_child.c` sprawdzone składniowo kompilatorem tytułu przed budową;
  `fork.py check --wine`: 100 łatek, każda się nakłada (także po `upstream-patches/`).
- `tests/test_runtime31.py` (14 testów): zamek, treść łatki (argumenty, zatrzymanie, sonda, spis v2, Wine 1232), testy hosta pod
  ASan/UBSan, dokumentacja, pakiet.
- Wyniki: wszystkie `tests/test_runtime*.py` — 609 OK (7 pominiętych); `tests.test_runtime_bump`, `tests.test_fork_tool`,
  `tests.test_runtime_deploy` — 59 OK; pełny `make test` nieuruchomiony.

## 4. Pakiet

Budowy: jeden przebieg (bez porównania powtarzalności) — `wine-ps5`, `title`, `template-overlay` i `package` po razie.

| Plik | SHA-256 | Uwagi |
| --- | --- | --- |
| `ps5steam-runtime-0.2.0-ps5steam.31.zip` | `b897fd76c08a1f11bd62a5b2f9ed822428a5b17f0d8b781077ceaec2e90adc9f` | 374 251 283 B, 2475 plików (+ źródło łatki 0101) |
| manifest `ps5steam-runtime.json` | `b56665848aa1af6ed96ea68e54d5a344f73849ad3aa4e496af483f8e23fd6bef` | 493 643 B, 29 możliwości, jak (`.30`) |
| `package.json` | `a50832fb8ceffdbea3e23ec1f8a298e668a16b89d64a8550551379f32bebfd2c` | 21 123 B |
| `eboot.bin` tytułu | `7ba9b53fed85db4c21abf9637e9994996a6476f8d940b689a526eacaec3ab7e8` | 327 119 B, fork 0001–0101, build id `156515ddf26794f77977a75e526f9822f7d71bd1` |
| `pw_child.elf` | `72a781c3f985d5f8d21f420ab2a030bbaed2d95a939af3f2d9824a522e52b3e2` | 205 776 B (`.30`: 205 656 B, `4e345cfe…`); przypięte jako `fork.child_loader_sha256` |
| `ntdll.prx` | `1966f6214fa3ab907d218167e3dcdd34a1dde5c6f284bf643918e0731245abb3` | 877 426 B (`.30`: 876 114 B, `e68f91f9…`); Wine 275 łatek, seria `f9a1dd6e9b0b65adb77218c443a2c320c9b0065670b881840dbb721a63c7aac3` |
| `ntdll.prx.elf` | `3370250306a70a19ccf3970af582f5698aaa4f5f739ca0306a1057041e6ef945` | 1 002 868 B (`.30`: 1 002 772 B, `61e56878…`) |
| `wineserver.prx` | `aa27f657d870d49adfd30a04ab5b2b81d946cd3b74758f8bd0d6ffea5930c3d6` | 800 123 B (`.30`: 797 643 B, `c00638d8…`); pozostałe 155 modułów Wine = `.30` |
| szablon `ps5steam-template-0.2.0-ps5steam.31.zip` | `78f148d36cbb87d8025f14011f7c07f68bb2834c492ac431a1dfc440c321b7c9` | 1932 plików, jak `.30` poza wersją |
| `template.json` | `bfe38df16c6d99f4dcd865d9ab3e1ae0e0c9ded55a94ced0f70e22d9057d4d3c` | 335 128 B |
| kopia zamka `UPSTREAM-0.2.0-ps5steam.31.json` (= `UPSTREAM.json`) | `d0fc61d35e9eaf70f4aafcf5b6be3c09fc6cf4061728b23b0c086eac90778275` | 283 994 B, w `.toolchain/runtime/package/0.2.0-ps5steam.31/` |

`runtime_build.py verify` OK. Folder do ręcznego wgrania: `dist/console-upload-runtime31` (zmiana nazwy katalogu szablonu `.30` → `.31` + 8 plików: `eboot.bin`, `pw_child.elf`, `ntdll.prx`, `ntdll.prx.elf`, `wineserver.prx`, manifest, źródło łatki 0101, `template.json`; `upload.json` `6d0d78c2fd8f48d0cd2adbc6d79921215eb6fe86f5b7f859e187f15d19be08a1`).

## 5. Próba na konsoli i wycofanie

1. Antstream Arcade z „Procesy pomocnicze” (`PW_CHILDREN=1`), w grze chwila, potem zamknięcie (Options+Create, także do
   `close-timeout`). W `session-N.log`:
   - dla każdego dziecka `PW_CHILDREN shm probe pid=… map=0 read=ok write=ok` — pomocnik może używać pamięci dzielonej tytułu;
     `map=<errno>` albo `read=bad` = tu jest problem z sekcjami (porównać z `memory budget: sections … views …` dziecka);
   - `wine-ps5: program pid … inherited … handles` przy starcie każdego pomocnika;
   - `PW_WINE64 children census2 …` co ok. 10 s (`section_fds`, `section_views` > 0 = pomocnicy dostają sekcje),
     `fd_send_failed` > 0 i linie `a descriptor for program pid … not sent` = serwer nie mógł wysłać deskryptora;
   - `PW_CHILDREN idle pid=… last_request_s=…` = pomocnik przestał rozmawiać z serwerem (renderer z `.30`);
   - w dziecku czwarta linia `memory budget: sections …` i ewentualnie `no descriptor came`, `native WoW64 caps …`;
   - na końcu `PW_CHILDREN stop before exit: killed=… waited_ms=… left=0` — **`left=0` jest warunkiem**; `left>0` = pomocnik
     przeżył tytuł: nie uruchamiać ponownie launchera, zgłosić.
2. Po wyjściu z gry launcher startuje normalnie (bez zawieszenia, które było po `close-timeout`); potem druga sesja Antstream.
3. Dowolna gra Epic: w logu `PW_WINE64 arguments words=… dashed=…`, nigdzie `-AUTH_PASSWORD=` z wartością (najwyżej `=***`).
4. Dowolna gra bez „Procesy pomocnicze”: start i gra jak w `.30` (brak linii `PW_CHILDREN`).

**Co zostaje (poza zakresem `.31`):** dlaczego renderer staje (po tych liniach); `wow64native` w pomocniku dalej odmawia —
`.31` tylko mówi dlaczego; ścieżka awarii tytułu po starcie Wine zależy od `exit()`; pid, którego tytuł nie może zapytać
(`EPERM`), nie jest liczony do `left`; pamięć wykonywalna dla kodu PE w procesie z elfldr.

Wycofanie do `.30` przez zamek (aplikacja 1.2.6 działa z `.30` — te same bity możliwości):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5steam.30/UPSTREAM-0.2.0-ps5steam.30.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.30/UPSTREAM-0.2.0-ps5steam.30.json
```
